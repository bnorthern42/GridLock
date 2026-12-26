/**
 * @file FloatingPointDiagnostics.cpp
 * @brief Implementation of hardware FP trap command generation, MXCSR/FPCR FTZ/DAZ
 *        flushing audits, faulting SIMD lane detection, and mixed-precision diagnostics.
 */

#include "FloatingPointDiagnostics.hpp"

#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <limits>

#include "../mpi/MpiLimits.hpp"

namespace gridlock::core::analyzers {

namespace {

// Linux glibc <fenv.h> bit positions on x86-64 vs AArch64.
constexpr uint32_t kX86FeInvalid = 0x01U;
constexpr uint32_t kX86FeDivByZero = 0x04U;
constexpr uint32_t kX86FeOverflow = 0x08U;
constexpr uint32_t kX86FeUnderflow = 0x10U;

constexpr uint32_t kArm64FeInvalid = 0x01U;
constexpr uint32_t kArm64FeDivByZero = 0x02U;
constexpr uint32_t kArm64FeOverflow = 0x04U;
constexpr uint32_t kArm64FeUnderflow = 0x08U;

// x86 / x86-64 SSE MXCSR exception mask bits (1 = masked, 0 = unmasked; DM=0x0100 left untouched).
constexpr uint32_t kX86MxcsrIm = 0x0080U;
constexpr uint32_t kX86MxcsrZm = 0x0200U;
constexpr uint32_t kX86MxcsrOm = 0x0400U;
constexpr uint32_t kX86MxcsrUm = 0x0800U;
constexpr uint32_t kX86MxcsrPm = 0x1000U;
constexpr uint32_t kX86MxcsrManagedMask =
    kX86MxcsrIm | kX86MxcsrZm | kX86MxcsrOm | kX86MxcsrUm | kX86MxcsrPm;  // 0x1e80

// x86 / x86-64 x87 FCTRL exception mask bits (1 = masked, 0 = unmasked; DM=0x02 left untouched).
constexpr uint32_t kX86FctrlIm = 0x01U;
constexpr uint32_t kX86FctrlZm = 0x04U;
constexpr uint32_t kX86FctrlOm = 0x08U;
constexpr uint32_t kX86FctrlUm = 0x10U;
constexpr uint32_t kX86FctrlPm = 0x20U;
constexpr uint32_t kX86FctrlManagedMask =
    kX86FctrlIm | kX86FctrlZm | kX86FctrlOm | kX86FctrlUm | kX86FctrlPm;  // 0x3d

// AArch64 FPCR exception trap enable bits (1 = trap enabled, 0 = untrapped; IDE=0x8000 left untouched).
constexpr uint32_t kArm64FpcrIoe = 0x0100U;
constexpr uint32_t kArm64FpcrDze = 0x0200U;
constexpr uint32_t kArm64FpcrOfe = 0x0400U;
constexpr uint32_t kArm64FpcrUfe = 0x0800U;
constexpr uint32_t kArm64FpcrIxe = 0x1000U;
constexpr uint32_t kArm64FpcrManagedMask =
    kArm64FpcrIoe | kArm64FpcrDze | kArm64FpcrOfe | kArm64FpcrUfe | kArm64FpcrIxe;  // 0x1f00

constexpr double kMinNormalDouble = 2.2250738585072014e-308;
constexpr double kMinNormalFloat = 1.1754943508222875e-38;
constexpr double kMinNormalFp16 = 6.103515625e-5;
constexpr double kMaxFiniteFp16 = 65504.0;
constexpr double kMaxFiniteFloat = 3.4028234663852886e+38;

[[nodiscard]] bool isFp16Type(const QString& lowerType) {
  return lowerType.contains(QLatin1String("fp16")) ||
         lowerType.contains(QLatin1String("float16")) ||
         lowerType.contains(QLatin1String("_float16")) ||
         lowerType.contains(QLatin1String("half"));
}

[[nodiscard]] bool isBf16Type(const QString& lowerType) {
  return lowerType.contains(QLatin1String("bf16")) ||
         lowerType.contains(QLatin1String("bfloat16"));
}

[[nodiscard]] bool isFloat32Type(const QString& lowerType) {
  if (isFp16Type(lowerType) || isBf16Type(lowerType)) return false;
  return lowerType == QLatin1String("float") ||
         lowerType.contains(QLatin1String("float32")) ||
         lowerType.contains(QLatin1String("f32")) ||
         lowerType.startsWith(QLatin1String("float ")) ||
         lowerType.endsWith(QLatin1String(" float")) ||
         lowerType.contains(QLatin1String("const float"));
}

[[nodiscard]] QString extractMiField(const QString& miOutput, const QString& key) {
  const QString pattern = QStringLiteral("%1=\"([^\"]+)\"").arg(QRegularExpression::escape(key));
  const QRegularExpression re(pattern);
  const QRegularExpressionMatch m = re.match(miOutput);
  return m.hasMatch() ? m.captured(1) : QString();
}

[[nodiscard]] bool isVectorRegisterName(const QString& regName, hpc::CpuArch arch) {
  const QString r = regName.trimmed().toLower();
  if (r.startsWith(QLatin1String("xmm")) || r.startsWith(QLatin1String("ymm")) ||
      r.startsWith(QLatin1String("zmm"))) {
    return true;
  }
  if (arch == hpc::CpuArch::AArch64 && r.size() >= 2 && r.at(0) == QLatin1Char('v')) {
    bool ok = false;
    const int idx = r.mid(1).toInt(&ok);
    return ok && idx >= 0 && idx <= 31;
  }
  return false;
}

[[nodiscard]] int countSignificantDigits(const QString& numToken) {
  QString mantissa = numToken.trimmed();
  const int eIdx = mantissa.indexOf(QLatin1Char('e'), 0, Qt::CaseInsensitive);
  if (eIdx >= 0) mantissa = mantissa.left(eIdx);
  if (mantissa.startsWith(QLatin1Char('-')) || mantissa.startsWith(QLatin1Char('+'))) {
    mantissa.remove(0, 1);
  }
  mantissa.remove(QLatin1Char('.'));
  while (mantissa.startsWith(QLatin1Char('0'))) {
    mantissa.remove(0, 1);
  }
  while (mantissa.endsWith(QLatin1Char('0'))) {
    mantissa.chop(1);
  }
  return mantissa.size();
}

}  // namespace

uint32_t FloatingPointDiagnostics::toGlibcFenvMask(uint32_t trapMask, hpc::CpuArch arch) noexcept {
  uint32_t out = 0U;
  const bool isArm = (arch == hpc::CpuArch::AArch64);
  if ((trapMask & kFpTrapInvalid) != 0U) out |= isArm ? kArm64FeInvalid : kX86FeInvalid;
  if ((trapMask & kFpTrapDivByZero) != 0U) out |= isArm ? kArm64FeDivByZero : kX86FeDivByZero;
  if ((trapMask & kFpTrapOverflow) != 0U) out |= isArm ? kArm64FeOverflow : kX86FeOverflow;
  if ((trapMask & kFpTrapUnderflow) != 0U) out |= isArm ? kArm64FeUnderflow : kX86FeUnderflow;
  return out;
}

QString FloatingPointDiagnostics::formatTrapMaskSummary(uint32_t trapMask) {
  QStringList parts;
  if ((trapMask & kFpTrapInvalid) != 0U) parts << QStringLiteral("FE_INVALID");
  if ((trapMask & kFpTrapDivByZero) != 0U) parts << QStringLiteral("FE_DIVBYZERO");
  if ((trapMask & kFpTrapOverflow) != 0U) parts << QStringLiteral("FE_OVERFLOW");
  if ((trapMask & kFpTrapUnderflow) != 0U) parts << QStringLiteral("FE_UNDERFLOW");
  return parts.isEmpty() ? QStringLiteral("None (masked)") : parts.join(QStringLiteral(" | "));
}

QStringList FloatingPointDiagnostics::buildGdbTrapCommands(uint32_t trapMask, hpc::CpuArch arch) {
  QStringList cmds;
  if (arch == hpc::CpuArch::X86_64 || arch == hpc::CpuArch::X86_32) {
    uint32_t mxcsrUnmask = 0U;
    uint32_t fctrlUnmask = 0U;
    if ((trapMask & kFpTrapInvalid) != 0U) {
      mxcsrUnmask |= kX86MxcsrIm;
      fctrlUnmask |= kX86FctrlIm;
    }
    if ((trapMask & kFpTrapDivByZero) != 0U) {
      mxcsrUnmask |= kX86MxcsrZm;
      fctrlUnmask |= kX86FctrlZm;
    }
    if ((trapMask & kFpTrapOverflow) != 0U) {
      mxcsrUnmask |= kX86MxcsrOm;
      fctrlUnmask |= kX86FctrlOm;
    }
    if ((trapMask & kFpTrapUnderflow) != 0U) {
      mxcsrUnmask |= kX86MxcsrUm;
      fctrlUnmask |= kX86FctrlUm;
    }
    if (mxcsrUnmask != 0U) {
      cmds << QStringLiteral("set $mxcsr = ($mxcsr | 0x%1) & ~0x%2")
                  .arg(kX86MxcsrManagedMask, 4, 16, QLatin1Char('0'))
                  .arg(mxcsrUnmask, 4, 16, QLatin1Char('0'));
      cmds << QStringLiteral("set $fctrl = ($fctrl | 0x%1) & ~0x%2")
                  .arg(kX86FctrlManagedMask, 2, 16, QLatin1Char('0'))
                  .arg(fctrlUnmask, 2, 16, QLatin1Char('0'));
    } else {
      cmds << QStringLiteral("set $mxcsr = ($mxcsr | 0x%1)")
                  .arg(kX86MxcsrManagedMask, 4, 16, QLatin1Char('0'));
      cmds << QStringLiteral("set $fctrl = ($fctrl | 0x%1)")
                  .arg(kX86FctrlManagedMask, 2, 16, QLatin1Char('0'));
    }
    return cmds;
  }

  if (arch == hpc::CpuArch::AArch64) {
    uint32_t fpcrEnable = 0U;
    if ((trapMask & kFpTrapInvalid) != 0U) fpcrEnable |= kArm64FpcrIoe;
    if ((trapMask & kFpTrapDivByZero) != 0U) fpcrEnable |= kArm64FpcrDze;
    if ((trapMask & kFpTrapOverflow) != 0U) fpcrEnable |= kArm64FpcrOfe;
    if ((trapMask & kFpTrapUnderflow) != 0U) fpcrEnable |= kArm64FpcrUfe;
    if (fpcrEnable != 0U) {
      cmds << QStringLiteral("set $fpcr = ($fpcr & ~0x%1) | 0x%2")
                  .arg(kArm64FpcrManagedMask, 4, 16, QLatin1Char('0'))
                  .arg(fpcrEnable, 4, 16, QLatin1Char('0'));
    } else {
      cmds << QStringLiteral("set $fpcr = ($fpcr & ~0x%1)")
                  .arg(kArm64FpcrManagedMask, 4, 16, QLatin1Char('0'));
    }
    return cmds;
  }

  // Unsupported or unknown architecture: never emit inferior fe*except dummy-frame calls.
  return cmds;
}

FtzDazStatus FloatingPointDiagnostics::decodeFtzDazStatus(uint64_t regVal,
                                                          hpc::CpuArch arch) noexcept {
  FtzDazStatus st;
  st.arch = arch;
  st.rawValue = regVal;

  if (arch == hpc::CpuArch::AArch64) {
    st.valid = true;
    st.fz16Enabled = ((regVal >> 19) & 1ULL) != 0ULL;
    st.ftzEnabled = ((regVal >> 24) & 1ULL) != 0ULL;  // FPCR.FZ
    st.defaultNan = ((regVal >> 25) & 1ULL) != 0ULL;  // FPCR.DN
    if (((regVal >> 8) & 1ULL) != 0ULL) st.activeTrapMask |= kFpTrapInvalid;    // IOE
    if (((regVal >> 9) & 1ULL) != 0ULL) st.activeTrapMask |= kFpTrapDivByZero;  // DZE
    if (((regVal >> 10) & 1ULL) != 0ULL) st.activeTrapMask |= kFpTrapOverflow;  // OFE
    if (((regVal >> 11) & 1ULL) != 0ULL) st.activeTrapMask |= kFpTrapUnderflow; // UFE
    return st;
  }

  if (arch == hpc::CpuArch::RiscV64 || arch == hpc::CpuArch::Arm32) {
    // MXCSR/FPCR FTZ/DAZ decoding is specific to x86-64/x86-32 (MXCSR) and AArch64 (FPCR).
    st.valid = false;
    return st;
  }

  // x86-64 / x86-32 / Unknown MXCSR layout.
  st.valid = true;
  st.invalidFlag = ((regVal >> 0) & 1ULL) != 0ULL;
  st.denormalFlag = ((regVal >> 1) & 1ULL) != 0ULL;
  st.divByZeroFlag = ((regVal >> 2) & 1ULL) != 0ULL;
  st.overflowFlag = ((regVal >> 3) & 1ULL) != 0ULL;
  st.underflowFlag = ((regVal >> 4) & 1ULL) != 0ULL;
  st.dazEnabled = ((regVal >> 6) & 1ULL) != 0ULL;   // MXCSR.DAZ
  st.ftzEnabled = ((regVal >> 15) & 1ULL) != 0ULL;  // MXCSR.FTZ

  // On x86-64 MXCSR, mask bits 7..11 are 1 when masked and 0 when unmasked (trapping).
  if (((regVal >> 7) & 1ULL) == 0ULL) st.activeTrapMask |= kFpTrapInvalid;     // !IM
  if (((regVal >> 9) & 1ULL) == 0ULL) st.activeTrapMask |= kFpTrapDivByZero;   // !ZM
  if (((regVal >> 10) & 1ULL) == 0ULL) st.activeTrapMask |= kFpTrapOverflow;   // !OM
  if (((regVal >> 11) & 1ULL) == 0ULL) st.activeTrapMask |= kFpTrapUnderflow;  // !UM
  return st;
}

FtzDazAuditReport FloatingPointDiagnostics::auditFtzDazAcrossContexts(
    std::span<const FtzDazContextSample> samples) {
  FtzDazAuditReport report;
  const std::size_t count =
      (std::min)(samples.size(), static_cast<std::size_t>(mpi::kMaxMpiRanks));
  if (count == 0) {
    report.summary = QStringLiteral("FTZ/DAZ: No MXCSR/FPCR samples");
    return report;
  }

  std::optional<FtzDazStatus> baseline = std::nullopt;
  QStringList flushLabels;
  QStringList cleanLabels;

  for (std::size_t i = 0; i < count; ++i) {
    const auto& sample = samples[i];
    if (!sample.status.valid) continue;
    ++report.sampleCount;
    if (!baseline.has_value()) {
      baseline = sample.status;
    }
    const QString label = sample.contextLabel.isEmpty()
                              ? QStringLiteral("Rank %1").arg(sample.rankId)
                              : sample.contextLabel;
    if (sample.status.anyFlushActive()) {
      ++report.flushEnabledCount;
      QStringList flags;
      if (sample.status.arch == hpc::CpuArch::AArch64) {
        if (sample.status.ftzEnabled) flags << QStringLiteral("FZ");
        if (sample.status.fz16Enabled) flags << QStringLiteral("FZ16");
      } else {
        if (sample.status.ftzEnabled) flags << QStringLiteral("FTZ");
        if (sample.status.dazEnabled) flags << QStringLiteral("DAZ");
      }
      flushLabels << QStringLiteral("%1 (%2)").arg(label, flags.join(QLatin1Char('+')));
    } else {
      cleanLabels << label;
    }
    if (baseline.has_value() && !baseline->sameFlushMode(sample.status)) {
      report.inconsistentAcrossContexts = true;
    }
  }

  if (report.sampleCount == 0) {
    report.summary = QStringLiteral("FTZ/DAZ: No valid MXCSR/FPCR samples");
    return report;
  }

  report.silentFlushActive = (report.flushEnabledCount > 0);
  if (report.inconsistentAcrossContexts) {
    const QString msg = QStringLiteral(
                            "Inconsistent subnormal flushing across %1 contexts: %2 flush-to-zero "
                            "active [%3] vs IEEE-754 [%4].")
                            .arg(report.sampleCount)
                            .arg(report.flushEnabledCount)
                            .arg(flushLabels.mid(0, 4).join(QStringLiteral(", ")),
                                 cleanLabels.mid(0, 4).join(QStringLiteral(", ")));
    report.warnings << msg;
    report.summary = QStringLiteral("FTZ/DAZ MISMATCH (%1/%2 active)")
                         .arg(report.flushEnabledCount)
                         .arg(report.sampleCount);
  } else if (report.silentFlushActive) {
    const QString msg = QStringLiteral(
                            "Silent subnormal flush-to-zero active on %1/%2 context(s): %3.")
                            .arg(report.flushEnabledCount)
                            .arg(report.sampleCount)
                            .arg(flushLabels.mid(0, 4).join(QStringLiteral(", ")));
    report.warnings << msg;
    report.summary = QStringLiteral("SILENT FLUSH ACTIVE: %1").arg(flushLabels.first());
  } else {
    report.summary =
        QStringLiteral("IEEE-754 Subnormals Preserved (FTZ=0, DAZ=0 across %1 context(s))")
            .arg(report.sampleCount);
  }

  return report;
}

QVector<SimdFaultLane> FloatingPointDiagnostics::findFaultingSimdLanes(
    const QList<std::pair<QString, QString>>& orderedRegs,
    hpc::CpuArch arch,
    hpc::SimdLaneFormat format) {
  QVector<SimdFaultLane> faults;
  const hpc::SimdLaneFormat evalFormat =
      (format == hpc::SimdLaneFormat::Float64) ? hpc::SimdLaneFormat::Float64
                                               : hpc::SimdLaneFormat::Float32;
  const QString typeStr =
      (evalFormat == hpc::SimdLaneFormat::Float64) ? QStringLiteral("double")
                                                   : QStringLiteral("float");

  for (const auto& [regName, regVal] : orderedRegs) {
    if (!isVectorRegisterName(regName, arch)) continue;
    const QString trimmedVal = regVal.trimmed();
    if (trimmedVal.isEmpty() || trimmedVal.startsWith(QLatin1Char('<'))) continue;
    const QByteArray bytes = hpc::RegisterCatalog::parseRegisterBytes(
        trimmedVal, hpc::RegisterCatalog::expectedVectorByteWidth(regName));
    const QVector<hpc::SimdLaneValue> lanes =
        hpc::RegisterCatalog::decodeSimdLanes(bytes, evalFormat);
    for (const auto& lane : lanes) {
      const FpValueKind kind = classifyFloatValue(typeStr, lane.formatted);
      if (kind == FpValueKind::NaN || kind == FpValueKind::PosInf ||
          kind == FpValueKind::NegInf || kind == FpValueKind::Subnormal) {
        faults.append(SimdFaultLane{regName, lane.formatted, lane.laneIndex, kind});
      }
    }
  }
  return faults;
}

SigfpeFaultReport FloatingPointDiagnostics::parseSigfpeStop(
    int rankId,
    const QString& miOutput,
    std::optional<uint64_t> statusRegVal,
    hpc::CpuArch arch,
    const QList<std::pair<QString, QString>>& orderedRegs,
    hpc::SimdLaneFormat laneFmt) {
  SigfpeFaultReport report;
  report.rankId = rankId;
  report.filePath = extractMiField(miOutput, QStringLiteral("fullname"));
  if (report.filePath.isEmpty()) {
    report.filePath = extractMiField(miOutput, QStringLiteral("file"));
  }
  report.lineNumber = extractMiField(miOutput, QStringLiteral("line")).toInt();
  report.functionName = extractMiField(miOutput, QStringLiteral("func"));
  report.addressHex = extractMiField(miOutput, QStringLiteral("addr"));
  if (statusRegVal.has_value()) {
    report.status = decodeFtzDazStatus(*statusRegVal, arch);
  }

  QStringList causes;
  if (report.status.valid) {
    if (report.status.invalidFlag) causes << QStringLiteral("FE_INVALID (IE)");
    if (report.status.divByZeroFlag) causes << QStringLiteral("FE_DIVBYZERO (ZE)");
    if (report.status.overflowFlag) causes << QStringLiteral("FE_OVERFLOW (OE)");
    if (report.status.underflowFlag) causes << QStringLiteral("FE_UNDERFLOW (UE)");
    if (report.status.denormalFlag) causes << QStringLiteral("DENORMAL (DE)");
  }
  report.exceptionSummary =
      causes.isEmpty() ? QStringLiteral("SIGFPE (Hardware FP Trap)")
                       : causes.join(QStringLiteral(", "));

  const QVector<SimdFaultLane> lanes = findFaultingSimdLanes(orderedRegs, arch, laneFmt);
  if (!lanes.isEmpty()) {
    // Prefer NaN / Inf lanes over subnormals when pinpointing the faulting lane.
    auto best = std::find_if(lanes.cbegin(), lanes.cend(), [](const SimdFaultLane& l) {
      return l.kind == FpValueKind::NaN || l.kind == FpValueKind::PosInf ||
             l.kind == FpValueKind::NegInf;
    });
    report.faultingLane = (best != lanes.cend()) ? *best : lanes.first();
  }
  return report;
}

bool FloatingPointDiagnostics::isFloatingPointType(const QString& typeStr) {
  const QString lower = typeStr.trimmed().toLower();
  if (lower.isEmpty()) return false;
  if (lower.contains(QLatin1Char('*')) || lower.contains(QLatin1Char('['))) return false;
  return lower.contains(QLatin1String("float")) || lower.contains(QLatin1String("double")) ||
         isFp16Type(lower) || isBf16Type(lower) || lower == QLatin1String("f32") ||
         lower == QLatin1String("f64");
}

bool FloatingPointDiagnostics::isLowPrecisionFloatType(const QString& typeStr) {
  const QString lower = typeStr.trimmed().toLower();
  if (lower.isEmpty()) return false;
  return isFloat32Type(lower) || isFp16Type(lower) || isBf16Type(lower);
}

FpValueKind FloatingPointDiagnostics::classifyFloatValue(const QString& typeStr,
                                                         const QString& valueStr) {
  const QString trimmed = valueStr.trimmed();
  if (trimmed.isEmpty()) return FpValueKind::NotFloat;

  const QString lowerVal = trimmed.toLower();
  if (lowerVal.startsWith(QLatin1String("nan")) || lowerVal.startsWith(QLatin1String("-nan")) ||
      lowerVal.startsWith(QLatin1String("+nan")) || lowerVal.contains(QLatin1String("snan")) ||
      lowerVal.contains(QLatin1String("qnan"))) {
    return FpValueKind::NaN;
  }
  if (lowerVal == QLatin1String("inf") || lowerVal == QLatin1String("+inf") ||
      lowerVal == QLatin1String("infinity") || lowerVal == QLatin1String("+infinity")) {
    return FpValueKind::PosInf;
  }
  if (lowerVal == QLatin1String("-inf") || lowerVal == QLatin1String("-infinity")) {
    return FpValueKind::NegInf;
  }

  // Only treat plain numeric literals as floats if the type is known float or value has decimal/exponent.
  const bool looksFloatLiteral =
      trimmed.contains(QLatin1Char('.')) || trimmed.contains(QLatin1Char('e'), Qt::CaseInsensitive);
  if (!typeStr.isEmpty() && !isFloatingPointType(typeStr)) {
    return FpValueKind::NotFloat;
  }
  if (typeStr.isEmpty() && !looksFloatLiteral) {
    return FpValueKind::NotFloat;
  }

  // Strip trailing C++ float suffix ('f'/'F') if present.
  QString numToken = trimmed.section(QLatin1Char(' '), 0, 0);
  if (numToken.endsWith(QLatin1Char('f'), Qt::CaseInsensitive)) {
    numToken.chop(1);
  }
  bool ok = false;
  const double v = numToken.toDouble(&ok);
  if (!ok) return FpValueKind::NotFloat;
  if (std::isnan(v)) return FpValueKind::NaN;
  if (std::isinf(v)) return std::signbit(v) ? FpValueKind::NegInf : FpValueKind::PosInf;
  if (v == 0.0) return FpValueKind::Zero;

  const double absV = std::fabs(v);
  const QString lowerType = typeStr.trimmed().toLower();
  if (isFp16Type(lowerType)) {
    return (absV < kMinNormalFp16) ? FpValueKind::Subnormal : FpValueKind::Normal;
  }
  if (isFloat32Type(lowerType) || isBf16Type(lowerType)) {
    return (absV < kMinNormalFloat) ? FpValueKind::Subnormal : FpValueKind::Normal;
  }
  return (absV < kMinNormalDouble) ? FpValueKind::Subnormal : FpValueKind::Normal;
}

std::optional<FpPrecisionDiagnostic> FloatingPointDiagnostics::analyzeVariableFpDiagnostic(
    const QString& name,
    const QString& typeStr,
    const QString& valueStr,
    const QString& previousValueStr) {
  const FpValueKind kind = classifyFloatValue(typeStr, valueStr);
  const FpValueKind prevKind = previousValueStr.isEmpty()
                                   ? FpValueKind::NotFloat
                                   : classifyFloatValue(typeStr, previousValueStr);
  const bool propagated = (prevKind == FpValueKind::Normal || prevKind == FpValueKind::Zero);

  if (kind == FpValueKind::NaN) {
    FpPrecisionDiagnostic diag;
    diag.severity = FpDiagSeverity::Critical;
    diag.valueKind = kind;
    diag.badge = QStringLiteral("[NaN]");
    diag.isPropagation = propagated;
    diag.message = propagated
                       ? QStringLiteral("NaN propagation on '%1' (was %2 -> %3)")
                             .arg(name, previousValueStr, valueStr)
                       : QStringLiteral("NaN detected in '%1' (%2)").arg(name, valueStr);
    return diag;
  }
  if (kind == FpValueKind::PosInf || kind == FpValueKind::NegInf) {
    FpPrecisionDiagnostic diag;
    diag.severity = FpDiagSeverity::Critical;
    diag.valueKind = kind;
    diag.badge = (kind == FpValueKind::PosInf) ? QStringLiteral("[+Inf]")
                                               : QStringLiteral("[-Inf]");
    diag.isPropagation = propagated;
    diag.message = propagated
                       ? QStringLiteral("Infinity overflow propagation on '%1' (was %2 -> %3)")
                             .arg(name, previousValueStr, valueStr)
                       : QStringLiteral("Infinity detected in '%1' (%2)").arg(name, valueStr);
    return diag;
  }
  if (kind == FpValueKind::Subnormal) {
    FpPrecisionDiagnostic diag;
    diag.severity = FpDiagSeverity::Warning;
    diag.valueKind = kind;
    diag.badge = QStringLiteral("[SUBNORMAL]");
    diag.isPropagation = propagated;
    diag.message = QStringLiteral("Subnormal (denormal) value in '%1' (%2, type %3): "
                                  "vulnerable to silent FTZ/DAZ flushing and microcode stalls")
                       .arg(name, valueStr, typeStr.isEmpty() ? QStringLiteral("fp") : typeStr);
    return diag;
  }

  // Flag reduced-precision saturation / truncation hotspots (FP16 / BF16 / float).
  if (kind == FpValueKind::Normal && isLowPrecisionFloatType(typeStr)) {
    const QString lowerType = typeStr.trimmed().toLower();
    QString numToken = valueStr.trimmed().section(QLatin1Char(' '), 0, 0);
    if (numToken.endsWith(QLatin1Char('f'), Qt::CaseInsensitive)) numToken.chop(1);
    bool ok = false;
    const double absV = std::fabs(numToken.toDouble(&ok));
    if (ok) {
      if (isFp16Type(lowerType) && absV > kMaxFiniteFp16 * 0.9) {
        FpPrecisionDiagnostic diag;
        diag.severity = FpDiagSeverity::Warning;
        diag.valueKind = kind;
        diag.badge = QStringLiteral("[FP16-RANGE]");
        diag.isNarrowingCast = true;
        diag.message = QStringLiteral("FP16 value '%1' (%2) is near half-precision overflow ceiling (65504)")
                           .arg(name, valueStr);
        return diag;
      }
      if (isBf16Type(lowerType) && countSignificantDigits(numToken) > 3) {
        FpPrecisionDiagnostic diag;
        diag.severity = FpDiagSeverity::Warning;
        diag.valueKind = kind;
        diag.badge = QStringLiteral("[BF16-TRUNC]");
        diag.isNarrowingCast = true;
        diag.message = QStringLiteral("BF16 variable '%1' (%2) has only 7 mantissa bits (~2-3 decimal digits)")
                           .arg(name, valueStr);
        return diag;
      }
      if (isFloat32Type(lowerType) && absV > kMaxFiniteFloat * 0.9) {
        FpPrecisionDiagnostic diag;
        diag.severity = FpDiagSeverity::Warning;
        diag.valueKind = kind;
        diag.badge = QStringLiteral("[FP32-RANGE]");
        diag.isNarrowingCast = true;
        diag.message = QStringLiteral("FP32 variable '%1' (%2) is near single-precision overflow ceiling")
                           .arg(name, valueStr);
        return diag;
      }
    }
  }

  return std::nullopt;
}

std::optional<FpPrecisionDiagnostic> FloatingPointDiagnostics::analyzeSourceLineMixedPrecision(
    const QString& sourceLine,
    int lineNumber) {
  const QString trimmed = sourceLine.trimmed();
  if (trimmed.isEmpty() || trimmed.startsWith(QLatin1String("//")) ||
      trimmed.startsWith(QLatin1String("/*"))) {
    return std::nullopt;
  }

  static const QRegularExpression kNarrowCastRe(
      QStringLiteral(R"(\bstatic_cast\s*<\s*(float|__fp16|_Float16|__bf16|bfloat16|half|std::float16_t|std::bfloat16_t)\s*>)"));
  if (const auto m = kNarrowCastRe.match(trimmed); m.hasMatch()) {
    FpPrecisionDiagnostic diag;
    diag.severity = FpDiagSeverity::Warning;
    diag.badge = QStringLiteral("[NARROWING]");
    diag.isNarrowingCast = true;
    diag.lineNumber = lineNumber;
    diag.message = QStringLiteral("Explicit narrowing cast to '%1' may truncate mantissa or underflow to subnormal/zero")
                       .arg(m.captured(1));
    return diag;
  }

  static const QRegularExpression kCStyleCastRe(
      QStringLiteral(R"(\(\s*(float|__fp16|_Float16|__bf16|bfloat16|half)\s*\)\s*[A-Za-z_(])"));
  if (const auto m = kCStyleCastRe.match(trimmed); m.hasMatch()) {
    FpPrecisionDiagnostic diag;
    diag.severity = FpDiagSeverity::Warning;
    diag.badge = QStringLiteral("[NARROWING]");
    diag.isNarrowingCast = true;
    diag.lineNumber = lineNumber;
    diag.message = QStringLiteral("C-style narrowing cast to '%1' may lose precision or saturate")
                       .arg(m.captured(1));
    return diag;
  }

  // Implicit narrowing assignment: `float x = <double-precision literal or math expression>`
  static const QRegularExpression kImplicitNarrowDeclRe(
      QStringLiteral(R"(\b(float|__fp16|_Float16|__bf16|bfloat16|half)\s+[A-Za-z_][A-Za-z0-9_]*\s*=\s*([^;]+);)"));
  if (const auto m = kImplicitNarrowDeclRe.match(trimmed); m.hasMatch()) {
    const QString targetType = m.captured(1);
    const QString rhs = m.captured(2).trimmed();
    // Flag double literal (has decimal/exponent without trailing 'f') or double math call (`double`, `std::sin`, etc.)
    static const QRegularExpression kDoubleLiteralRe(
        QStringLiteral(R"((?<![A-Za-z0-9_])[0-9]+\.[0-9]+([eE][+-]?[0-9]+)?(?![fFlL0-9A-Za-z_]))"));
    const bool hasDoubleLiteral = kDoubleLiteralRe.match(rhs).hasMatch();
    const bool hasDoubleHint = rhs.contains(QLatin1String("double")) ||
                               rhs.contains(QLatin1String("std::")) ||
                               rhs.contains(QLatin1String("fp64"));
    if (hasDoubleLiteral || hasDoubleHint || targetType != QLatin1String("float")) {
      FpPrecisionDiagnostic diag;
      diag.severity = FpDiagSeverity::Warning;
      diag.badge = QStringLiteral("[IMPLICIT-NARROW]");
      diag.isNarrowingCast = true;
      diag.lineNumber = lineNumber;
      diag.message = QStringLiteral("Implicit narrowing assignment into '%1' from higher-precision expression")
                         .arg(targetType);
      return diag;
    }
  }

  return std::nullopt;
}

}  // namespace gridlock::core::analyzers
