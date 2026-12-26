#pragma once

/**
 * @file FloatingPointDiagnostics.hpp
 * @brief Hardware FP trap controls (direct `MXCSR`/`FCTRL`/`FPCR` register masks),
 *        FTZ/DAZ subnormal flushing audits, faulting SIMD lane detection, and
 *        mixed-precision / NaN / Inf / subnormal diagnostics.
 */

#include <QList>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <optional>
#include <span>
#include <utility>

#include "../hpc/analysis/RegisterCatalog.hpp"

namespace gridlock::core::analyzers {

/// @brief Portable hardware floating-point exception trap flags.
enum FpTrapFlag : uint32_t {
  kFpTrapNone = 0U,
  kFpTrapInvalid = 1U << 0,     ///< FE_INVALID (0/0, inf-inf, sqrt(-1), sNaN)
  kFpTrapDivByZero = 1U << 1,   ///< FE_DIVBYZERO (finite / 0)
  kFpTrapOverflow = 1U << 2,    ///< FE_OVERFLOW (exponent overflow to Inf)
  kFpTrapUnderflow = 1U << 3,   ///< FE_UNDERFLOW (subnormal / flush to 0)
};

/// @brief Classification of a floating-point scalar or SIMD lane value.
enum class FpValueKind {
  NotFloat,
  Zero,
  Normal,
  Subnormal,
  PosInf,
  NegInf,
  NaN,
};

/// @brief Severity of a floating-point or mixed-precision diagnostic.
enum class FpDiagSeverity {
  Info,
  Warning,
  Critical,
};

/// @brief Decoded FTZ/DAZ and exception status from `MXCSR` (x86-64) or `FPCR` (ARMv8-A).
struct FtzDazStatus {
  hpc::CpuArch arch = hpc::CpuArch::Unknown;
  uint64_t rawValue = 0ULL;
  bool valid = false;

  // Subnormal / denormal flushing modes
  bool ftzEnabled = false;       ///< x86-64 MXCSR[15] (FTZ) or ARMv8-A FPCR[24] (FZ)
  bool dazEnabled = false;       ///< x86-64 MXCSR[6] (DAZ)
  bool fz16Enabled = false;      ///< ARMv8-A FPCR[19] (FZ16)
  bool defaultNan = false;       ///< ARMv8-A FPCR[25] (DN)

  // Sticky exception flags (x86-64 MXCSR[0..4])
  bool invalidFlag = false;      ///< IE (bit 0)
  bool denormalFlag = false;     ///< DE (bit 1)
  bool divByZeroFlag = false;    ///< ZE (bit 2)
  bool overflowFlag = false;     ///< OE (bit 3)
  bool underflowFlag = false;    ///< UE (bit 4)

  // Active hardware trap enable bits (derived from MXCSR unmasked bits or FPCR trap enables)
  uint32_t activeTrapMask = kFpTrapNone;

  [[nodiscard]] bool anyFlushActive() const noexcept {
    return ftzEnabled || dazEnabled || fz16Enabled;
  }

  [[nodiscard]] bool sameFlushMode(const FtzDazStatus& other) const noexcept {
    return ftzEnabled == other.ftzEnabled && dazEnabled == other.dazEnabled &&
           fz16Enabled == other.fz16Enabled;
  }
};

/// @brief Per-rank or per-thread FTZ/DAZ register sample for cross-context consistency auditing.
struct FtzDazContextSample {
  int rankId = 0;
  QString contextLabel;  ///< e.g. "Rank 0" or "Rank 0 / OMP T2"
  FtzDazStatus status;
};

/// @brief Aggregated FTZ/DAZ audit result across up to 256 single-host ranks/threads.
struct FtzDazAuditReport {
  bool silentFlushActive = false;
  bool inconsistentAcrossContexts = false;
  int sampleCount = 0;
  int flushEnabledCount = 0;
  QString summary;
  QStringList warnings;
};

/// @brief Faulting SIMD vector lane identified during a `SIGFPE` stop or register scan.
struct SimdFaultLane {
  QString registerName;
  QString formattedValue;
  int laneIndex = -1;
  FpValueKind kind = FpValueKind::Normal;
};

/// @brief Decoded `SIGFPE` stop event with source location, exception cause, and faulting SIMD lane.
struct SigfpeFaultReport {
  QString filePath;
  QString functionName;
  QString addressHex;
  QString exceptionSummary;
  std::optional<SimdFaultLane> faultingLane = std::nullopt;
  FtzDazStatus status;
  int rankId = 0;
  int lineNumber = 0;
};

/// @brief Diagnostic attached to a variable, watch cell, or source line for FP / mixed-precision issues.
struct FpPrecisionDiagnostic {
  FpDiagSeverity severity = FpDiagSeverity::Info;
  FpValueKind valueKind = FpValueKind::Normal;
  QString badge;       ///< Compact badge such as "[NaN]", "[+Inf]", "[SUBNORMAL]", "[NARROWING]"
  QString message;     ///< Detailed human-readable explanation
  bool isPropagation = false;
  bool isNarrowingCast = false;
  int lineNumber = 0;
};

/**
 * @class FloatingPointDiagnostics
 * @brief Stateless analyzer for hardware FP exception traps, FTZ/DAZ register audits,
 *        faulting SIMD lane detection, and mixed-precision truncation hotspots.
 */
class FloatingPointDiagnostics {
 public:
  /// @brief Maps portable `FpTrapFlag` bits to Linux glibc `<fenv.h>` bitmasks for @p arch.
  [[nodiscard]] static uint32_t toGlibcFenvMask(uint32_t trapMask, hpc::CpuArch arch) noexcept;

  /// @brief Formats a human-readable summary of enabled `FpTrapFlag` bits.
  [[nodiscard]] static QString formatTrapMaskSummary(uint32_t trapMask);

  /// @brief Generates direct GDB register read-modify-write commands (`$mxcsr`/`$fctrl` on x86, `$fpcr` on AArch64) to configure @p trapMask.
  [[nodiscard]] static QStringList buildGdbTrapCommands(uint32_t trapMask, hpc::CpuArch arch);

  /// @brief Decodes `MXCSR` (x86-64) or `FPCR` (ARMv8-A) FTZ/DAZ and exception status bits.
  [[nodiscard]] static FtzDazStatus decodeFtzDazStatus(uint64_t regVal, hpc::CpuArch arch) noexcept;

  /// @brief Audits FTZ/DAZ status across single-host ranks/threads (bounded to `<= 256` contexts).
  [[nodiscard]] static FtzDazAuditReport auditFtzDazAcrossContexts(
      std::span<const FtzDazContextSample> samples);

  /// @brief Scans vector registers (`xmm`/`ymm`/`zmm`, `v0`-`v31`) for NaN, Inf, or subnormal lanes.
  [[nodiscard]] static QVector<SimdFaultLane> findFaultingSimdLanes(
      const QList<std::pair<QString, QString>>& orderedRegs,
      hpc::CpuArch arch,
      hpc::SimdLaneFormat format = hpc::SimdLaneFormat::Float32);

  /// @brief Parses a GDB/MI `SIGFPE` stop record and correlates status register flags + faulting SIMD lane.
  [[nodiscard]] static SigfpeFaultReport parseSigfpeStop(
      int rankId,
      const QString& miOutput,
      std::optional<uint64_t> statusRegVal,
      hpc::CpuArch arch,
      const QList<std::pair<QString, QString>>& orderedRegs = {},
      hpc::SimdLaneFormat laneFmt = hpc::SimdLaneFormat::Float32);

  /// @brief Returns true if @p typeStr names a floating-point scalar type (`float`, `double`, `fp16`, `bf16`, etc.).
  [[nodiscard]] static bool isFloatingPointType(const QString& typeStr);

  /// @brief Returns true if @p typeStr is a reduced-precision FP type (`float`, `FP16`, `BF16`, `half`).
  [[nodiscard]] static bool isLowPrecisionFloatType(const QString& typeStr);

  /// @brief Classifies a scalar or lane text representation as `NaN`, `PosInf`, `NegInf`, `Subnormal`, `Zero`, or `Normal`.
  [[nodiscard]] static FpValueKind classifyFloatValue(const QString& typeStr, const QString& valueStr);

  /// @brief Evaluates a variable or watch cell for NaN/Inf/subnormal propagation and precision truncation.
  [[nodiscard]] static std::optional<FpPrecisionDiagnostic> analyzeVariableFpDiagnostic(
      const QString& name,
      const QString& typeStr,
      const QString& valueStr,
      const QString& previousValueStr = QString());

  /// @brief Detects narrowing assignments and implicit `double -> float` / `FP32 -> BF16/FP16` casts on a source line.
  [[nodiscard]] static std::optional<FpPrecisionDiagnostic> analyzeSourceLineMixedPrecision(
      const QString& sourceLine,
      int lineNumber = 0);
};

}  // namespace gridlock::core::analyzers
