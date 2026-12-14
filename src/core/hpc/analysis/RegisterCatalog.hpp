/// @file RegisterCatalog.hpp
/// @brief Multi-architecture dynamic GDB/MI register discovery (`x86-64`, `i386`, `AArch64`, `ARM`, `RISC-V`), category grouping, SIMD vector lane decoding, AVX-512 opmask evaluation, and status register bitfield decoding.

#pragma once

#include <QByteArray>
#include <QList>
#include <QSet>
#include <QString>
#include <QVector>

#include <cstdint>
#include <optional>
#include <utility>

namespace gridlock::core::hpc {

/// @brief CPU instruction-set family inferred from discovered register names or ELF `e_machine` headers.
enum class CpuArch : int {
  /// @brief Unrecognized or uninitialized architecture.
  Unknown = 0,
  /// @brief 64-bit x86 (`x86_64`).
  X86_64 = 1,
  /// @brief 64-bit ARM (`AArch64`).
  AArch64 = 2,
  /// @brief 64-bit RISC-V (`RV64`).
  RiscV64 = 3,
  /// @brief 32-bit x86 (`i386`).
  X86_32 = 4,
  /// @brief 32-bit ARM (`ARM`).
  Arm32 = 5,
};

/// @brief Collapsible register category displayed in the Register View tree.
enum class RegisterGroup : int {
  GeneralPurpose = 0,
  PointerAndFrame = 1,
  StatusAndControl = 2,
  Fpu = 3,
  SimdVector = 4,
  MaskRegisters = 5,
};

/// @brief Typed lane interpretation used when rendering SIMD vector registers.
enum class SimdLaneFormat : int {
  Float32 = 0,
  Float64 = 1,
  Int32 = 2,
  Int64 = 3,
  Hex = 4,
  Int8 = 5,
  Int16 = 6,
};

/// @brief Single decoded flag or bitfield within `RFLAGS`, `MXCSR`, `NZCV`/`PSTATE`, `FPCR`, `FPSR`, or `fcsr`.
struct StatusBitfield {
  /// @brief Architectural flag mnemonic (for example, `"ZF"`, `"FTZ"`, `"RC"`).
  QString name;
  /// @brief Bit index or inclusive range notation (for example, `"6"` or `"14:13"`).
  QString bitRange;
  /// @brief Formatted bitfield value (`"1"`, `"0"`, or rounding-mode text).
  QString valueText;
  /// @brief True when the flag is asserted or non-default.
  bool active = false;
  /// @brief Brief architectural description shown in tooltips.
  QString description;
};

/// @brief Decoded lane of a SIMD vector register with step-change diff and AVX-512 opmask activity state.
struct SimdLaneValue {
  /// @brief Zero-based little-endian lane index.
  int laneIndex = 0;
  /// @brief Formatted lane string in the selected `SimdLaneFormat`.
  QString formatted;
  /// @brief Raw little-endian lane bit pattern.
  uint64_t rawBits = 0;
  /// @brief Lane width in bytes (`4` or `8`).
  int byteWidth = 4;
  /// @brief True when this lane's formatted value changed since the previous stop.
  bool changed = false;
  /// @brief False when masked out (`0`) by an active AVX-512 `k0`-`k7` opmask.
  bool maskedActive = true;
};

/// @brief Stateless register catalog parsing GDB/MI register responses, decoding SIMD vector bytes across architectures, and expanding architectural status bitfields.
/// @par Vector Normalization
/// GDB's `-data-list-register-values` formats wide vector registers either as raw hex strings or
/// nested compound structs (`{uint128 = ..., v4_int32 = ...}` / `{v16_int8 = ...}`).
/// `parseRegisterBytes()` normalizes all of these forms into canonical little-endian byte arrays
/// padded to `minByteWidth`, allowing byte-accurate SIMD change detection and uniform lane decoding
/// across x86 XMM/YMM/ZMM, AArch64 NEON `v*`/`q*`, and RISC-V vector registers.
class RegisterCatalog {
 public:
  /// @brief Parses GDB/MI `-data-list-register-names` (`register-names=[...]`), preserving empty placeholder slots so register indices remain aligned.
  [[nodiscard]] static QVector<QString> parseMiRegisterNames(const QString& miPayload);

  /// @brief Parses GDB/MI `-data-list-register-values` using `regNames` to map numeric register indices to `(name, rawValue)` pairs.
  [[nodiscard]] static QList<std::pair<QString, QString>> parseMiRegisterValues(
      const QString& miPayload,
      const QVector<QString>& regNames);

  /// @brief Parses GDB/MI `-data-list-changed-registers` (`changed-registers=[...]`) into a set of modified register names.
  [[nodiscard]] static QSet<QString> parseMiChangedRegisters(const QString& miPayload,
                                                             const QVector<QString>& regNames);

  /// @brief Infers `CpuArch` from dynamically discovered register names.
  [[nodiscard]] static CpuArch detectArchitecture(const QVector<QString>& regNames);

  /// @brief Returns the native host CPU architecture (`AArch64` on `aarch64`, `X86_64` otherwise).
  [[nodiscard]] static constexpr CpuArch hostDefaultArchitecture() noexcept {
#if defined(__aarch64__)
    return CpuArch::AArch64;
#else
    return CpuArch::X86_64;
#endif
  }

  /// @brief Maps an ELF header `e_machine` constant (`EM_X86_64`, `EM_386`, `EM_AARCH64`, `EM_ARM`, `EM_RISCV`) to `CpuArch`.
  [[nodiscard]] static CpuArch architectureFromElfMachine(uint16_t eMachine) noexcept;

  /// @brief Returns the canonical GDB stack-pointer expression (`$rsp`, `$esp`, or `$sp`) for `arch`.
  [[nodiscard]] static QString stackPointerRegisterName(CpuArch arch);

  /// @brief Returns a human-readable ISA display label (`x86-64`, `i386`, `AArch64`, `ARM`, `RISC-V`, or `Unknown`).
  [[nodiscard]] static QString architectureLabel(CpuArch arch);

  /// @brief Classifies `regName` into one of the six `RegisterGroup` buckets.
  [[nodiscard]] static RegisterGroup classifyRegisterGroup(const QString& regName,
                                                           CpuArch arch = CpuArch::Unknown);

  /// @brief Returns the display heading for `group`.
  [[nodiscard]] static QString groupTitle(RegisterGroup group);

  /// @brief Returns true if `regName` is a SIMD vector register (`xmm*`, `ymm*`, `zmm*`, `v*`, or `q*`).
  [[nodiscard]] static bool isVectorRegister(const QString& regName,
                                             CpuArch arch = CpuArch::Unknown);

  /// @brief Returns true if `regName` is an AVX-512 opmask register (`k0` through `k7`).
  [[nodiscard]] static bool isMaskRegister(const QString& regName);

  /// @brief Returns true if `regName` supports decoded status bitfields (`rflags`, `eflags`, `mxcsr`, `nzcv`, `cpsr`, `pstate`, `fpcr`, `fpsr`, or `fcsr`).
  [[nodiscard]] static bool isStatusBitfieldRegister(const QString& regName);

  /// @brief Returns expected byte width for a vector register (`16` for XMM/V/Q, `32` for YMM, `64` for ZMM, or `0` for non-vectors).
  [[nodiscard]] static int expectedVectorByteWidth(const QString& regName);

  /// @brief Parses a hex string (`0x...`), GDB compound vector struct, or byte-array literal into canonical little-endian bytes, zero-padding to `minByteWidth`.
  [[nodiscard]] static QByteArray parseRegisterBytes(const QString& rawValue, int minByteWidth = 0);

  /// @brief Decodes little-endian `rawBytes` into typed lanes (`format`), flagging lanes differing from `previousLaneStrings` and applying optional AVX-512 `activeOpmask` lane predication.
  [[nodiscard]] static QVector<SimdLaneValue> decodeSimdLanes(
      const QByteArray& rawBytes,
      SimdLaneFormat format,
      const QVector<QString>& previousLaneStrings = {},
      std::optional<uint64_t> activeOpmask = std::nullopt);

  /// @brief Returns the short toolbar label (`f32`, `f64`, `i32`, `i64`, `hex`) for `format`.
  [[nodiscard]] static QString laneFormatLabel(SimdLaneFormat format);

  /// @brief Returns true when bit `laneIndex` is `1` in `maskValue`.
  [[nodiscard]] static bool isMaskBitActive(uint64_t maskValue, int laneIndex) noexcept;

  /// @brief Toggles bit `bitIndex` in `maskValue` and returns the updated opmask.
  [[nodiscard]] static uint64_t toggleMaskBit(uint64_t maskValue, int bitIndex) noexcept;

  /// @brief Parses a scalar 64-bit integer or hex register value into `outValue`.
  /// @param rawValue Raw GDB scalar register string.
  /// @param outValue Destination 64-bit unsigned integer pointer.
  /// @returns False when `rawValue` is non-scalar or malformed.
  [[nodiscard]] static bool parseScalarValue(const QString& rawValue, uint64_t* outValue);

  /// @brief Decodes x86 `RFLAGS`/`EFLAGS` status bits (`CF`, `PF`, `AF`, `ZF`, `SF`, `TF`, `IF`, `DF`, `OF`).
  [[nodiscard]] static QVector<StatusBitfield> decodeRflags(uint64_t val);

  /// @brief Decodes x86-64 `MXCSR` exception flags, masks, `DAZ`, rounding mode (`RC`), and flush-to-zero (`FTZ`).
  [[nodiscard]] static QVector<StatusBitfield> decodeMxcsr(uint64_t val);

  /// @brief Decodes AArch64 `NZCV` / `CPSR` condition flags (`N`, `Z`, `C`, `V`).
  [[nodiscard]] static QVector<StatusBitfield> decodeAArch64Nzcv(uint64_t val);

  /// @brief Decodes AArch64 `FPCR` rounding mode (`RMode`) and flush-to-zero (`FZ16`, `FZ`, `DN`, `AHP`) flags.
  [[nodiscard]] static QVector<StatusBitfield> decodeAArch64Fpcr(uint64_t val);

  /// @brief Decodes AArch64 `FPSR` cumulative exception (`IOC`, `DZC`, `OFC`, `UFC`, `IXC`, `IDC`) and saturation (`QC`) flags.
  [[nodiscard]] static QVector<StatusBitfield> decodeAArch64Fpsr(uint64_t val);

  /// @brief Decodes RISC-V `fcsr` accrued exception flags (`NX`, `UF`, `OF`, `DZ`, `NV`) and rounding mode (`FRM`).
  [[nodiscard]] static QVector<StatusBitfield> decodeRiscVFcsr(uint64_t val);

  /// @brief Dispatches status-register bitfield decoding by `regName` and `arch`.
  [[nodiscard]] static QVector<StatusBitfield> decodeStatusRegister(const QString& regName,
                                                                    uint64_t val,
                                                                    CpuArch arch = CpuArch::Unknown);
};

}  // namespace gridlock::core::hpc
