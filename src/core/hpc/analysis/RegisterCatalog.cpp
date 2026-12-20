/**
 * @file RegisterCatalog.cpp
 * @brief Dynamic multi-architecture register discovery, SIMD lane decoding, AVX-512 opmasks,
 *        and status register bitfield decoders (`RFLAGS`, `MXCSR`, `NZCV`, `FPCR`, `fcsr`).
 */

#include "RegisterCatalog.hpp"

#include <QRegularExpression>

#include <algorithm>
#include <bit>
#include <charconv>
#include <cstring>
#include <utility>

namespace gridlock::core::hpc {

namespace {

bool matchesPrefixDigits(const QString& lower, const QString& prefix, int maxIdx) {
  if (!lower.startsWith(prefix)) return false;
  const QString tail = lower.mid(prefix.size());
  if (tail.isEmpty()) return false;
  bool ok = false;
  const int idx = tail.toInt(&ok);
  return ok && idx >= 0 && idx <= maxIdx;
}

QByteArray hexStringToLittleEndianBytes(QString hexStr) {
  hexStr = hexStr.trimmed();
  if (hexStr.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) {
    hexStr = hexStr.mid(2);
  }
  if (hexStr.isEmpty()) return {};
  if ((hexStr.size() % 2) != 0) hexStr.prepend(QLatin1Char('0'));
  QByteArray bigEndian = QByteArray::fromHex(hexStr.toLatin1());
  std::reverse(bigEndian.begin(), bigEndian.end());
  return bigEndian;
}

}  // namespace

QVector<QString> RegisterCatalog::parseMiRegisterNames(const QString& miPayload) {
  QVector<QString> names;
  const int arrStart = miPayload.indexOf(QStringLiteral("register-names=["));
  if (arrStart < 0) return names;
  const int openIdx = miPayload.indexOf(QLatin1Char('['), arrStart);
  const int closeIdx = miPayload.indexOf(QLatin1Char(']'), openIdx + 1);
  if (openIdx < 0 || closeIdx <= openIdx) return names;
  const QString inner = miPayload.mid(openIdx + 1, closeIdx - openIdx - 1);
  static const QRegularExpression kQuotedRe(QStringLiteral("\"([^\"]*)\""));
  auto it = kQuotedRe.globalMatch(inner);
  while (it.hasNext()) {
    names.append(it.next().captured(1));
  }
  return names;
}

QList<std::pair<QString, QString>> RegisterCatalog::parseMiRegisterValues(
    const QString& miPayload,
    const QVector<QString>& regNames) {
  QList<std::pair<QString, QString>> out;
  static const QRegularExpression kPairRe(
      QStringLiteral(R"re(\{number="(\d+)",value="((?:[^"\\]|\\.)*)"\})re"));
  auto it = kPairRe.globalMatch(miPayload);
  while (it.hasNext()) {
    const auto m = it.next();
    const int idx = m.captured(1).toInt();
    QString val = m.captured(2);
    val.replace(QStringLiteral("\\\""), QStringLiteral("\""));
    QString name;
    if (idx >= 0 && idx < regNames.size() && !regNames[idx].trimmed().isEmpty()) {
      name = regNames[idx].trimmed();
    } else {
      name = QStringLiteral("r%1").arg(idx);
    }
    out.append({name, val});
  }
  return out;
}

QSet<QString> RegisterCatalog::parseMiChangedRegisters(const QString& miPayload,
                                                       const QVector<QString>& regNames) {
  QSet<QString> changed;
  const int arrStart = miPayload.indexOf(QStringLiteral("changed-registers=["));
  if (arrStart < 0) return changed;
  const int openIdx = miPayload.indexOf(QLatin1Char('['), arrStart);
  const int closeIdx = miPayload.indexOf(QLatin1Char(']'), openIdx + 1);
  if (openIdx < 0 || closeIdx <= openIdx) return changed;
  const QString inner = miPayload.mid(openIdx + 1, closeIdx - openIdx - 1);
  static const QRegularExpression kNumRe(QStringLiteral("\"(\\d+)\""));
  auto it = kNumRe.globalMatch(inner);
  while (it.hasNext()) {
    const int idx = it.next().captured(1).toInt();
    if (idx >= 0 && idx < regNames.size() && !regNames[idx].trimmed().isEmpty()) {
      changed.insert(regNames[idx].trimmed().toLower());
    } else {
      changed.insert(QStringLiteral("r%1").arg(idx));
    }
  }
  return changed;
}

CpuArch RegisterCatalog::detectArchitecture(const QVector<QString>& regNames) {
  bool hasX86_64 = false;
  bool hasX86_32 = false;
  bool hasX86Generic = false;
  bool hasArm64 = false;
  bool hasArm32Gpr = false;
  bool hasArmCpsr = false;
  bool hasRiscV = false;
  for (const QString& raw : regNames) {
    const QString r = raw.trimmed().toLower();
    if (r.isEmpty()) continue;
    if (r == QLatin1String("rax") || r == QLatin1String("rip") || r == QLatin1String("rsp") ||
        r == QLatin1String("rbp") || r == QLatin1String("rflags")) {
      hasX86_64 = true;
    } else if (r == QLatin1String("eax") || r == QLatin1String("eip") ||
               r == QLatin1String("esp") || r == QLatin1String("ebp")) {
      hasX86_32 = true;
    } else if (r == QLatin1String("eflags") || r.startsWith(QLatin1String("xmm")) ||
               r.startsWith(QLatin1String("ymm")) || r.startsWith(QLatin1String("zmm"))) {
      hasX86Generic = true;
    } else if (r == QLatin1String("nzcv") || r == QLatin1String("pstate") ||
               r == QLatin1String("fpcr") || r == QLatin1String("fpsr") ||
               r == QLatin1String("x29") || r == QLatin1String("x30") ||
               matchesPrefixDigits(r, QStringLiteral("x"), 28)) {
      hasArm64 = true;
    } else if (r == QLatin1String("cpsr")) {
      hasArmCpsr = true;
    } else if (r == QLatin1String("lr") || r == QLatin1String("fpscr") ||
               matchesPrefixDigits(r, QStringLiteral("r"), 7)) {
      hasArm32Gpr = true;
    } else if (r == QLatin1String("fcsr") || r == QLatin1String("ra") || r == QLatin1String("gp") ||
               r == QLatin1String("tp") || r == QLatin1String("a0") || r == QLatin1String("zero")) {
      hasRiscV = true;
    }
  }
  if (hasX86_64) return CpuArch::X86_64;
  if (hasX86_32) return CpuArch::X86_32;
  if (hasX86Generic) return CpuArch::X86_64;
  if (hasRiscV) return CpuArch::RiscV64;
  if (hasArm64) return CpuArch::AArch64;
  if (hasArm32Gpr) return CpuArch::Arm32;
  if (hasArmCpsr) return CpuArch::AArch64;
  return CpuArch::Unknown;
}

CpuArch RegisterCatalog::architectureFromElfMachine(uint16_t eMachine) noexcept {
  switch (eMachine) {
    case 62:  // EM_X86_64
      return CpuArch::X86_64;
    case 3:  // EM_386
      return CpuArch::X86_32;
    case 183:  // EM_AARCH64
      return CpuArch::AArch64;
    case 40:  // EM_ARM
      return CpuArch::Arm32;
    case 243:  // EM_RISCV
      return CpuArch::RiscV64;
    default:
      return CpuArch::Unknown;
  }
}

QString RegisterCatalog::stackPointerRegisterName(CpuArch arch) {
  switch (arch) {
    case CpuArch::X86_64:
      return QStringLiteral("$rsp");
    case CpuArch::X86_32:
      return QStringLiteral("$esp");
    case CpuArch::AArch64:
    case CpuArch::Arm32:
    case CpuArch::RiscV64:
    case CpuArch::Unknown:
      return QStringLiteral("$sp");
  }
  return QStringLiteral("$sp");
}

QString RegisterCatalog::architectureLabel(CpuArch arch) {
  switch (arch) {
    case CpuArch::X86_64:
      return QStringLiteral("x86-64");
    case CpuArch::X86_32:
      return QStringLiteral("i386");
    case CpuArch::AArch64:
      return QStringLiteral("AArch64");
    case CpuArch::Arm32:
      return QStringLiteral("ARM");
    case CpuArch::RiscV64:
      return QStringLiteral("RISC-V");
    case CpuArch::Unknown:
      break;
  }
  return QStringLiteral("Unknown");
}

bool RegisterCatalog::isMaskRegister(const QString& regName) {
  return matchesPrefixDigits(regName.trimmed().toLower(), QStringLiteral("k"), 7);
}

bool RegisterCatalog::isVectorRegister(const QString& regName, CpuArch arch) {
  const QString r = regName.trimmed().toLower();
  if (matchesPrefixDigits(r, QStringLiteral("xmm"), 31) ||
      matchesPrefixDigits(r, QStringLiteral("ymm"), 31) ||
      matchesPrefixDigits(r, QStringLiteral("zmm"), 31)) {
    return true;
  }
  if (matchesPrefixDigits(r, QStringLiteral("v"), 31) ||
      matchesPrefixDigits(r, QStringLiteral("q"), 31)) {
    return arch != CpuArch::X86_64 && arch != CpuArch::X86_32;
  }
  if (arch == CpuArch::AArch64 && matchesPrefixDigits(r, QStringLiteral("z"), 31)) {
    return true;
  }
  if (arch == CpuArch::Arm32 &&
      (matchesPrefixDigits(r, QStringLiteral("d"), 31) ||
       matchesPrefixDigits(r, QStringLiteral("s"), 31))) {
    return true;
  }
  return false;
}

bool RegisterCatalog::isStatusBitfieldRegister(const QString& regName) {
  const QString r = regName.trimmed().toLower();
  return r == QLatin1String("rflags") || r == QLatin1String("eflags") ||
         r == QLatin1String("mxcsr") || r == QLatin1String("cpsr") ||
         r == QLatin1String("nzcv") || r == QLatin1String("pstate") ||
         r == QLatin1String("fpcr") || r == QLatin1String("fpsr") ||
         r == QLatin1String("fcsr");
}

RegisterGroup RegisterCatalog::classifyRegisterGroup(const QString& regName, CpuArch arch) {
  const QString r = regName.trimmed().toLower();
  if (isMaskRegister(r)) return RegisterGroup::MaskRegisters;
  if (isVectorRegister(r, arch)) return RegisterGroup::SimdVector;
  if (matchesPrefixDigits(r, QStringLiteral("st"), 7) ||
      (arch == CpuArch::RiscV64 && matchesPrefixDigits(r, QStringLiteral("f"), 31)) ||
      (r.startsWith(QLatin1String("f")) && matchesPrefixDigits(r, QStringLiteral("ft"), 11)) ||
      matchesPrefixDigits(r, QStringLiteral("fa"), 7) ||
      matchesPrefixDigits(r, QStringLiteral("fs"), 11)) {
    return RegisterGroup::Fpu;
  }
  if (r == QLatin1String("rip") || r == QLatin1String("eip") || r == QLatin1String("pc") ||
      r == QLatin1String("rsp") || r == QLatin1String("esp") || r == QLatin1String("sp") ||
      r == QLatin1String("rbp") || r == QLatin1String("ebp") || r == QLatin1String("fp") ||
      r == QLatin1String("lr") || r == QLatin1String("ra") || r == QLatin1String("gp") ||
      r == QLatin1String("tp") || r == QLatin1String("x29") || r == QLatin1String("x30") ||
      (arch == CpuArch::Arm32 && (r == QLatin1String("r13") || r == QLatin1String("r14") || r == QLatin1String("r15")))) {
    return RegisterGroup::PointerAndFrame;
  }
  if (isStatusBitfieldRegister(r) || r == QLatin1String("fpsr") || r == QLatin1String("fpscr") ||
      r == QLatin1String("cs") ||
      r == QLatin1String("ss") || r == QLatin1String("ds") || r == QLatin1String("es") ||
      r == QLatin1String("fs") || r == QLatin1String("gs") || r == QLatin1String("fs_base") ||
      r == QLatin1String("gs_base") || r == QLatin1String("orig_rax") ||
      r.startsWith(QLatin1String("fctrl")) || r.startsWith(QLatin1String("fstat")) ||
      r.startsWith(QLatin1String("ftag")) || r.startsWith(QLatin1String("cr"))) {
    return RegisterGroup::StatusAndControl;
  }
  return RegisterGroup::GeneralPurpose;
}

QString RegisterCatalog::groupTitle(RegisterGroup group) {
  switch (group) {
    case RegisterGroup::GeneralPurpose:
      return QStringLiteral("General Purpose");
    case RegisterGroup::PointerAndFrame:
      return QStringLiteral("Pointer & Frame");
    case RegisterGroup::StatusAndControl:
      return QStringLiteral("Status & Control");
    case RegisterGroup::Fpu:
      return QStringLiteral("FPU");
    case RegisterGroup::SimdVector:
      return QStringLiteral("SIMD / Vector");
    case RegisterGroup::MaskRegisters:
      return QStringLiteral("Mask Registers");
  }
  return QStringLiteral("General Purpose");
}

int RegisterCatalog::expectedVectorByteWidth(const QString& regName) {
  const QString r = regName.trimmed().toLower();
  if (r.startsWith(QLatin1String("zmm"))) return 64;
  if (r.startsWith(QLatin1String("ymm"))) return 32;
  if (r.startsWith(QLatin1String("xmm")) || r.startsWith(QLatin1String("q")) ||
      r.startsWith(QLatin1String("v")) || matchesPrefixDigits(r, QStringLiteral("z"), 31)) {
    return 16;
  }
  return 8;
}

QByteArray RegisterCatalog::parseRegisterBytes(const QString& rawValue, int minByteWidth) {
  const QString trimmed = rawValue.trimmed();
  QByteArray bytes;

  // Handle GDB MI vector structs such as x86 `{v4_int32 = {...}, uint128 = 0x...}`
  // and AArch64 NEON `{d = {f = {...}, u = {...}}, b = {u = {0x..., ...}, s = {...}}, q = {u = {0x...}}}`.
  static const QRegularExpression kUint128Re(
      QStringLiteral(R"((?:uint128|u128)\s*=\s*(0x[0-9a-fA-F]+))"));
  static const QRegularExpression kArm64QuadRe(
      QStringLiteral(R"(\bq\s*=\s*\{\s*u\s*=\s*\{\s*(0x[0-9a-fA-F]+)\s*\})"));
  static const QRegularExpression kArm64ByteListRe(
      QStringLiteral(R"(\bb\s*=\s*\{\s*u\s*=\s*\{([^{}]+)\})"));
  static const QRegularExpression kByteListRe(
      QStringLiteral(R"((?:v\d+_int8|\bb)\s*=\s*\{([^{}]+)\})"));
  static const QRegularExpression kHexTokenRe(QStringLiteral(R"(0x[0-9a-fA-F]+)"));

  auto parseByteTokens = [&](const QString& csv) {
    const QStringList toks = csv.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString& tok : toks) {
      uint64_t parsedByte = 0;
      if (parseScalarValue(tok, &parsedByte)) {
        bytes.append(static_cast<char>(parsedByte & 0xFFULL));
      } else {
        bool ok = false;
        const int v = tok.trimmed().toInt(&ok, 0);
        if (ok) bytes.append(static_cast<char>(v & 0xFF));
      }
    }
  };

  if (const auto abm = kArm64ByteListRe.match(trimmed); abm.hasMatch()) {
    parseByteTokens(abm.captured(1));
  } else if (const auto bm = kByteListRe.match(trimmed); bm.hasMatch()) {
    parseByteTokens(bm.captured(1));
  } else if (const auto aqm = kArm64QuadRe.match(trimmed); aqm.hasMatch()) {
    bytes = hexStringToLittleEndianBytes(aqm.captured(1));
  } else if (const auto um = kUint128Re.match(trimmed); um.hasMatch()) {
    bytes = hexStringToLittleEndianBytes(um.captured(1));
  } else if (trimmed.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) {
    const QString firstTok = trimmed.section(QLatin1Char(' '), 0, 0);
    bytes = hexStringToLittleEndianBytes(firstTok);
  } else if (trimmed.contains(QLatin1Char('{'))) {
    // Fallback: parse space/comma-separated hex words in `{0x..., 0x...}`
    static const QRegularExpression kArm64Int64ListRe(
        QStringLiteral(R"(\bd\s*=\s*\{\s*u\s*=\s*\{([^{}]+)\})"));
    static const QRegularExpression kInt64ListRe(
        QStringLiteral(R"((?:v\d+_int64|\bd)\s*=\s*\{([^{}]+)\})"));
    const auto aqm64 = kArm64Int64ListRe.match(trimmed);
    const auto qm = aqm64.hasMatch() ? aqm64 : kInt64ListRe.match(trimmed);
    if (qm.hasMatch()) {
      for (const QString& tok : qm.captured(1).split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        uint64_t val = 0;
        if (parseScalarValue(tok, &val)) {
          char buf[8];
          std::memcpy(buf, &val, 8);
          bytes.append(buf, 8);
        }
      }
    } else {
      auto it = kHexTokenRe.globalMatch(trimmed);
      QString longestHex;
      while (it.hasNext()) {
        const QString h = it.next().captured(0);
        if (h.size() > longestHex.size()) longestHex = h;
      }
      if (!longestHex.isEmpty()) bytes = hexStringToLittleEndianBytes(longestHex);
    }
  } else {
    uint64_t decVal = 0;
    if (parseScalarValue(trimmed, &decVal)) {
      char buf[8];
      std::memcpy(buf, &decVal, 8);
      bytes.append(buf, 8);
    }
  }

  if (bytes.size() > 64) {
    bytes.truncate(64);
  }
  if (minByteWidth > 0 && bytes.size() < minByteWidth) {
    const int cappedWidth = (std::min)(minByteWidth, 64);
    if (bytes.size() < cappedWidth) {
      bytes.append(QByteArray(cappedWidth - bytes.size(), '\0'));
    }
  }
  return bytes;
}

QVector<SimdLaneValue> RegisterCatalog::decodeSimdLanes(
    const QByteArray& rawBytes,
    SimdLaneFormat format,
    const QVector<QString>& previousLaneStrings,
    std::optional<uint64_t> activeOpmask) {
  QVector<SimdLaneValue> lanes;
  if (rawBytes.isEmpty()) return lanes;

  const int laneBytes = [&]() {
    switch (format) {
      case SimdLaneFormat::Int8:
        return 1;
      case SimdLaneFormat::Int16:
        return 2;
      case SimdLaneFormat::Float32:
      case SimdLaneFormat::Int32:
        return 4;
      case SimdLaneFormat::Float64:
      case SimdLaneFormat::Int64:
      case SimdLaneFormat::Hex:
        return 8;
    }
    return 4;
  }();
  const int laneCount = (std::max)(1, static_cast<int>(rawBytes.size()) / laneBytes);
  lanes.reserve(laneCount);

  for (int i = 0; i < laneCount; ++i) {
    const int off = i * laneBytes;
    if (off + laneBytes > rawBytes.size()) break;

    SimdLaneValue lv;
    lv.laneIndex = i;
    lv.byteWidth = laneBytes;
    if (laneBytes == 1) {
      const uint8_t u8 = static_cast<uint8_t>(rawBytes.at(off));
      lv.rawBits = u8;
      lv.formatted = QStringLiteral("%1 (0x%2)")
                         .arg(static_cast<int>(static_cast<int8_t>(u8)))
                         .arg(u8, 2, 16, QLatin1Char('0'));
    } else if (laneBytes == 2) {
      uint16_t u16 = 0;
      std::memcpy(&u16, rawBytes.constData() + off, 2);
      lv.rawBits = u16;
      lv.formatted = QString::number(static_cast<int>(static_cast<int16_t>(u16)));
    } else if (laneBytes == 4) {
      uint32_t u32 = 0;
      std::memcpy(&u32, rawBytes.constData() + off, 4);
      lv.rawBits = u32;
      if (format == SimdLaneFormat::Float32) {
        const float f32 = std::bit_cast<float>(u32);
        lv.formatted = QString::number(static_cast<double>(f32), 'g', 7);
      } else {
        const int32_t i32 = std::bit_cast<int32_t>(u32);
        lv.formatted = QString::number(i32);
      }
    } else {
      uint64_t u64 = 0;
      std::memcpy(&u64, rawBytes.constData() + off, 8);
      lv.rawBits = u64;
      if (format == SimdLaneFormat::Float64) {
        const double f64 = std::bit_cast<double>(u64);
        lv.formatted = QString::number(f64, 'g', 12);
      } else if (format == SimdLaneFormat::Int64) {
        const int64_t i64 = std::bit_cast<int64_t>(u64);
        lv.formatted = QString::number(static_cast<qlonglong>(i64));
      } else {
        lv.formatted = QStringLiteral("0x%1").arg(u64, 16, 16, QLatin1Char('0'));
      }
    }

    if (i < previousLaneStrings.size() && previousLaneStrings[i] != lv.formatted) {
      lv.changed = true;
    }
    if (activeOpmask.has_value()) {
      lv.maskedActive = isMaskBitActive(*activeOpmask, i);
    }
    lanes.append(std::move(lv));
  }
  return lanes;
}

QString RegisterCatalog::laneFormatLabel(SimdLaneFormat format) {
  switch (format) {
    case SimdLaneFormat::Float32:
      return QStringLiteral("f32");
    case SimdLaneFormat::Float64:
      return QStringLiteral("f64");
    case SimdLaneFormat::Int32:
      return QStringLiteral("i32");
    case SimdLaneFormat::Int64:
      return QStringLiteral("i64");
    case SimdLaneFormat::Hex:
      return QStringLiteral("hex");
    case SimdLaneFormat::Int8:
      return QStringLiteral("i8");
    case SimdLaneFormat::Int16:
      return QStringLiteral("i16");
  }
  return QStringLiteral("f32");
}

bool RegisterCatalog::isMaskBitActive(uint64_t maskValue, int laneIndex) noexcept {
  if (laneIndex < 0 || laneIndex >= 64) return false;
  return ((maskValue >> static_cast<unsigned>(laneIndex)) & 1ULL) != 0ULL;
}

uint64_t RegisterCatalog::toggleMaskBit(uint64_t maskValue, int bitIndex) noexcept {
  if (bitIndex < 0 || bitIndex >= 64) return maskValue;
  return maskValue ^ (1ULL << static_cast<unsigned>(bitIndex));
}

bool RegisterCatalog::parseScalarValue(const QString& rawValue, uint64_t* outValue) {
  QString tok = rawValue.trimmed();
  if (tok.isEmpty()) return false;
  int splitIdx = -1;
  for (int i = 0; i < tok.size(); ++i) {
    if (tok[i].isSpace() || tok[i] == QLatin1Char('[') || tok[i] == QLatin1Char('<')) {
      splitIdx = i;
      break;
    }
  }
  if (splitIdx > 0) tok = tok.left(splitIdx);
  const QByteArray latin = tok.toLatin1();
  if (latin.isEmpty()) return false;

  const char* begin = latin.constData();
  const char* end = begin + latin.size();
  int base = 10;
  if (latin.size() > 2 && begin[0] == '0' && (begin[1] == 'x' || begin[1] == 'X')) {
    base = 16;
    begin += 2;
  }
  if (begin >= end) return false;

  uint64_t parsed = 0;
  const auto [ptr, ec] = std::from_chars(begin, end, parsed, base);
  if (ec != std::errc{} || ptr != end) return false;
  if (outValue) *outValue = parsed;
  return true;
}

QVector<StatusBitfield> RegisterCatalog::decodeRflags(uint64_t val) {
  struct FlagDef {
    const char* name;
    int bit;
    const char* desc;
  };
  static constexpr FlagDef kFlags[] = {
      {"CF", 0, "Carry Flag"},       {"PF", 2, "Parity Flag"},     {"AF", 4, "Auxiliary Carry"},
      {"ZF", 6, "Zero Flag"},        {"SF", 7, "Sign Flag"},       {"TF", 8, "Trap Flag"},
      {"IF", 9, "Interrupt Enable"}, {"DF", 10, "Direction Flag"}, {"OF", 11, "Overflow Flag"},
  };
  QVector<StatusBitfield> out;
  out.reserve(9);
  for (const auto& f : kFlags) {
    const bool set = ((val >> f.bit) & 1ULL) != 0ULL;
    out.append(StatusBitfield{QString::fromLatin1(f.name),
                              QStringLiteral("[%1]").arg(f.bit),
                              set ? QStringLiteral("1") : QStringLiteral("0"),
                              set,
                              QString::fromLatin1(f.desc)});
  }
  return out;
}

QVector<StatusBitfield> RegisterCatalog::decodeMxcsr(uint64_t val) {
  struct BitDef {
    const char* name;
    int bit;
    const char* desc;
  };
  static constexpr BitDef kBits[] = {
      {"IE", 0, "Invalid Operation Flag"},   {"DE", 1, "Denormal Flag"},
      {"ZE", 2, "Divide-by-Zero Flag"},      {"OE", 3, "Overflow Flag"},
      {"UE", 4, "Underflow Flag"},           {"PE", 5, "Precision Flag"},
      {"DAZ", 6, "Denormals Are Zeros"},     {"IM", 7, "Invalid Op Mask"},
      {"DM", 8, "Denormal Mask"},            {"ZM", 9, "Divide-by-Zero Mask"},
      {"OM", 10, "Overflow Mask"},           {"UM", 11, "Underflow Mask"},
      {"PM", 12, "Precision Mask"},
  };
  QVector<StatusBitfield> out;
  out.reserve(15);
  for (const auto& b : kBits) {
    const bool set = ((val >> b.bit) & 1ULL) != 0ULL;
    out.append(StatusBitfield{QString::fromLatin1(b.name),
                              QStringLiteral("[%1]").arg(b.bit),
                              set ? QStringLiteral("1") : QStringLiteral("0"),
                              set,
                              QString::fromLatin1(b.desc)});
  }
  const uint64_t rc = (val >> 13) & 0x3ULL;
  static const char* kRcNames[4] = {"RN (Nearest)", "RD (-Inf)", "RU (+Inf)", "RZ (Zero)"};
  out.append(StatusBitfield{QStringLiteral("RC"),
                            QStringLiteral("[14:13]"),
                            QString::fromLatin1(kRcNames[rc]),
                            rc != 0,
                            QStringLiteral("Rounding Control")});
  const bool ftz = ((val >> 15) & 1ULL) != 0ULL;
  out.append(StatusBitfield{QStringLiteral("FTZ"),
                            QStringLiteral("[15]"),
                            ftz ? QStringLiteral("1") : QStringLiteral("0"),
                            ftz,
                            QStringLiteral("Flush To Zero")});
  return out;
}

QVector<StatusBitfield> RegisterCatalog::decodeAArch64Nzcv(uint64_t val) {
  struct FlagDef {
    const char* name;
    int bit;
    const char* desc;
  };
  static constexpr FlagDef kFlags[] = {
      {"N", 31, "Negative"}, {"Z", 30, "Zero"}, {"C", 29, "Carry"}, {"V", 28, "Overflow"},
  };
  QVector<StatusBitfield> out;
  for (const auto& f : kFlags) {
    const bool set = ((val >> f.bit) & 1ULL) != 0ULL;
    out.append(StatusBitfield{QString::fromLatin1(f.name),
                              QStringLiteral("[%1]").arg(f.bit),
                              set ? QStringLiteral("1") : QStringLiteral("0"),
                              set,
                              QString::fromLatin1(f.desc)});
  }
  return out;
}

QVector<StatusBitfield> RegisterCatalog::decodeAArch64Fpcr(uint64_t val) {
  val &= 0xFFFFFFFFULL;
  QVector<StatusBitfield> out;
  const bool fz16 = ((val >> 19) & 1ULL) != 0ULL;
  out.append(StatusBitfield{QStringLiteral("FZ16"), QStringLiteral("[19]"),
                            fz16 ? QStringLiteral("1") : QStringLiteral("0"), fz16,
                            QStringLiteral("Flush-to-Zero (FP16)")});
  const uint64_t rmode = (val >> 22) & 0x3ULL;
  static const char* kRm[4] = {"RN (Nearest)", "RP (+Inf)", "RM (-Inf)", "RZ (Zero)"};
  out.append(StatusBitfield{QStringLiteral("RMode"), QStringLiteral("[23:22]"),
                            QString::fromLatin1(kRm[rmode]), rmode != 0,
                            QStringLiteral("Rounding Mode")});
  const bool fz = ((val >> 24) & 1ULL) != 0ULL;
  const bool dn = ((val >> 25) & 1ULL) != 0ULL;
  const bool ahp = ((val >> 26) & 1ULL) != 0ULL;
  out.append(StatusBitfield{QStringLiteral("FZ"), QStringLiteral("[24]"),
                            fz ? QStringLiteral("1") : QStringLiteral("0"), fz,
                            QStringLiteral("Flush-to-Zero")});
  out.append(StatusBitfield{QStringLiteral("DN"), QStringLiteral("[25]"),
                            dn ? QStringLiteral("1") : QStringLiteral("0"), dn,
                            QStringLiteral("Default NaN")});
  out.append(StatusBitfield{QStringLiteral("AHP"), QStringLiteral("[26]"),
                            ahp ? QStringLiteral("1") : QStringLiteral("0"), ahp,
                            QStringLiteral("Alternative Half-Precision")});
  return out;
}

QVector<StatusBitfield> RegisterCatalog::decodeAArch64Fpsr(uint64_t val) {
  val &= 0xFFFFFFFFULL;
  struct BitDef {
    const char* name;
    int bit;
    const char* desc;
  };
  static constexpr BitDef kBits[] = {
      {"IOC", 0, "Invalid Operation Cumulative Flag"},
      {"DZC", 1, "Divide-by-Zero Cumulative Flag"},
      {"OFC", 2, "Overflow Cumulative Flag"},
      {"UFC", 3, "Underflow Cumulative Flag"},
      {"IXC", 4, "Inexact Cumulative Flag"},
      {"IDC", 7, "Input Denormal Cumulative Flag"},
      {"QC", 27, "Cumulative Saturation Flag"},
  };
  QVector<StatusBitfield> out;
  out.reserve(7);
  for (const auto& b : kBits) {
    const bool set = ((val >> b.bit) & 1ULL) != 0ULL;
    out.append(StatusBitfield{QString::fromLatin1(b.name),
                              QStringLiteral("[%1]").arg(b.bit),
                              set ? QStringLiteral("1") : QStringLiteral("0"),
                              set,
                              QString::fromLatin1(b.desc)});
  }
  return out;
}

QVector<StatusBitfield> RegisterCatalog::decodeRiscVFcsr(uint64_t val) {
  struct BitDef {
    const char* name;
    int bit;
    const char* desc;
  };
  static constexpr BitDef kBits[] = {
      {"NX", 0, "Inexact"},        {"UF", 1, "Underflow"}, {"OF", 2, "Overflow"},
      {"DZ", 3, "Divide by Zero"}, {"NV", 4, "Invalid Operation"},
  };
  QVector<StatusBitfield> out;
  for (const auto& b : kBits) {
    const bool set = ((val >> b.bit) & 1ULL) != 0ULL;
    out.append(StatusBitfield{QString::fromLatin1(b.name),
                              QStringLiteral("[%1]").arg(b.bit),
                              set ? QStringLiteral("1") : QStringLiteral("0"),
                              set,
                              QString::fromLatin1(b.desc)});
  }
  const uint64_t frm = (val >> 5) & 0x7ULL;
  static const char* kFrm[8] = {"RNE", "RTZ", "RDN", "RUP", "RMM", "Reserved", "Reserved", "DYN"};
  out.append(StatusBitfield{QStringLiteral("FRM"), QStringLiteral("[7:5]"),
                            QString::fromLatin1(kFrm[frm]), frm != 0,
                            QStringLiteral("Floating-Point Rounding Mode")});
  return out;
}

QVector<StatusBitfield> RegisterCatalog::decodeStatusRegister(const QString& regName,
                                                              uint64_t val,
                                                              CpuArch) {
  const QString r = regName.trimmed().toLower();
  if (r == QLatin1String("rflags") || r == QLatin1String("eflags")) return decodeRflags(val);
  if (r == QLatin1String("mxcsr")) return decodeMxcsr(val);
  if (r == QLatin1String("cpsr") || r == QLatin1String("nzcv") || r == QLatin1String("pstate")) {
    return decodeAArch64Nzcv(val);
  }
  if (r == QLatin1String("fpcr")) return decodeAArch64Fpcr(val);
  if (r == QLatin1String("fpsr")) return decodeAArch64Fpsr(val);
  if (r == QLatin1String("fcsr")) return decodeRiscVFcsr(val);
  return {};
}

}  // namespace gridlock::core::hpc
