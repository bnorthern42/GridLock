/**
 * @file RegisterCatalog.hpp
 * @brief Multi-architecture dynamic GDB/MI register discovery (`x86-64`, `AArch64`, `RISC-V`),
 *        category grouping, SIMD vector lane decoding (`f32`/`f64`/`i32`/`i64`/`hex`),
 *        AVX-512 opmask lane masking (`k0`-`k7`), and decoded `RFLAGS`/`MXCSR`/`NZCV`/`FPCR`/`fcsr` bitfields.
 */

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

/** @brief CPU ISA family detected dynamically from discovered register names or ELF `e_machine`. */
enum class CpuArch : int {
  Unknown = 0,
  X86_64 = 1,
  AArch64 = 2,
  RiscV64 = 3,
  X86_32 = 4,
  Arm32 = 5,
};

/** @brief Collapsible category bucket displayed in the Register View tree. */
enum class RegisterGroup : int {
  GeneralPurpose = 0,
  PointerAndFrame = 1,
  StatusAndControl = 2,
  Fpu = 3,
  SimdVector = 4,
  MaskRegisters = 5,
};

/** @brief Typed SIMD vector lane rendering interpretation. */
enum class SimdLaneFormat : int {
  Float32 = 0,
  Float64 = 1,
  Int32 = 2,
  Int64 = 3,
  Hex = 4,
};

/** @brief One decoded flag/bitfield entry inside `RFLAGS`, `MXCSR`, `NZCV`, `FPCR`, or `fcsr`. */
struct StatusBitfield {
  QString name;
  QString bitRange;
  QString valueText;
  bool active = false;
  QString description;
};

/** @brief Decoded single lane of a SIMD vector register with step-diff & AVX-512 mask status. */
struct SimdLaneValue {
  int laneIndex = 0;
  QString formatted;
  uint64_t rawBits = 0;
  int byteWidth = 4;
  bool changed = false;
  bool maskedActive = true;
};

/** @brief Static helpers for dynamic register discovery, SIMD decoding, and status bitfields. */
class RegisterCatalog {
 public:
  /** @brief Parses GDB/MI `-data-list-register-names` payload (`register-names=[...]`). */
  [[nodiscard]] static QVector<QString> parseMiRegisterNames(const QString& miPayload);

  /** @brief Parses GDB/MI `-data-list-register-values` payload using `regNames` index mapping. */
  [[nodiscard]] static QList<std::pair<QString, QString>> parseMiRegisterValues(
      const QString& miPayload,
      const QVector<QString>& regNames);

  /** @brief Parses GDB/MI `-data-list-changed-registers` payload (`changed-registers=[...]`). */
  [[nodiscard]] static QSet<QString> parseMiChangedRegisters(const QString& miPayload,
                                                             const QVector<QString>& regNames);

  /** @brief Infers CPU architecture from dynamically discovered register names. */
  [[nodiscard]] static CpuArch detectArchitecture(const QVector<QString>& regNames);

  /** @brief Maps an ELF header `e_machine` value (`EM_X86_64`, `EM_386`, `EM_AARCH64`, `EM_ARM`, `EM_RISCV`) to `CpuArch`. */
  [[nodiscard]] static CpuArch architectureFromElfMachine(uint16_t eMachine) noexcept;

  /** @brief Returns the canonical GDB stack-pointer expression (`$rsp`, `$esp`, or `$sp`) for @p arch. */
  [[nodiscard]] static QString stackPointerRegisterName(CpuArch arch);

  /** @brief Human-readable architecture display string (`x86-64`, `i386`, `AArch64`, `ARM`, `RISC-V`, `Unknown`). */
  [[nodiscard]] static QString architectureLabel(CpuArch arch);

  /** @brief Classifies `regName` into one of the 6 collapsible Register View categories. */
  [[nodiscard]] static RegisterGroup classifyRegisterGroup(const QString& regName,
                                                           CpuArch arch = CpuArch::Unknown);

  /** @brief Human-readable title for a `RegisterGroup`. */
  [[nodiscard]] static QString groupTitle(RegisterGroup group);

  /** @brief Returns true if `regName` is a SIMD vector register (`xmm*`/`ymm*`/`zmm*`/`v*`/`q*`). */
  [[nodiscard]] static bool isVectorRegister(const QString& regName,
                                             CpuArch arch = CpuArch::Unknown);

  /** @brief Returns true if `regName` is an AVX-512 opmask register (`k0`-`k7`). */
  [[nodiscard]] static bool isMaskRegister(const QString& regName);

  /** @brief Returns true if `regName` has decoded status bitfields (`rflags`/`mxcsr`/`nzcv`/`fpcr`/`fcsr`). */
  [[nodiscard]] static bool isStatusBitfieldRegister(const QString& regName);

  /** @brief Returns expected byte width for a vector register (`16` XMM/V/Q, `32` YMM, `64` ZMM). */
  [[nodiscard]] static int expectedVectorByteWidth(const QString& regName);

  /**
   * @brief Parses a raw hex string (`0x...`), GDB vector struct (`{uint128 = 0x..., v4_int32 = ...}`),
   *        or byte array into canonical little-endian raw bytes.
   */
  [[nodiscard]] static QByteArray parseRegisterBytes(const QString& rawValue, int minByteWidth = 0);

  /** @brief Decodes raw little-endian vector bytes into typed lanes (`f32`, `f64`, `i32`, `i64`, `hex`). */
  [[nodiscard]] static QVector<SimdLaneValue> decodeSimdLanes(
      const QByteArray& rawBytes,
      SimdLaneFormat format,
      const QVector<QString>& previousLaneStrings = {},
      std::optional<uint64_t> activeOpmask = std::nullopt);

  /** @brief Short display label for a `SimdLaneFormat` (`f32`, `f64`, `i32`, `i64`, `hex`). */
  [[nodiscard]] static QString laneFormatLabel(SimdLaneFormat format);

  /** @brief Returns whether bit `laneIndex` is active (`1`) in an AVX-512 opmask value. */
  [[nodiscard]] static bool isMaskBitActive(uint64_t maskValue, int laneIndex) noexcept;

  /** @brief Toggles bit `bitIndex` in `maskValue` and returns the updated mask. */
  [[nodiscard]] static uint64_t toggleMaskBit(uint64_t maskValue, int bitIndex) noexcept;

  /** @brief Parses a scalar 64-bit integer/hex value from a register string. */
  [[nodiscard]] static bool parseScalarValue(const QString& rawValue, uint64_t* outValue);

  /** @brief Decodes x86-64 `RFLAGS` / `EFLAGS` status bits (`CF`, `PF`, `AF`, `ZF`, `SF`, `TF`, `IF`, `DF`, `OF`). */
  [[nodiscard]] static QVector<StatusBitfield> decodeRflags(uint64_t val);

  /** @brief Decodes x86-64 `MXCSR` exception flags, masks, `DAZ`, rounding mode (`RC`), and `FTZ`. */
  [[nodiscard]] static QVector<StatusBitfield> decodeMxcsr(uint64_t val);

  /** @brief Decodes AArch64 `NZCV` / `CPSR` condition flags (`N`, `Z`, `C`, `V`). */
  [[nodiscard]] static QVector<StatusBitfield> decodeAArch64Nzcv(uint64_t val);

  /** @brief Decodes AArch64 `FPCR` rounding mode (`RMode`) and flush-to-zero (`FZ`, `DN`, `AHP`) flags. */
  [[nodiscard]] static QVector<StatusBitfield> decodeAArch64Fpcr(uint64_t val);

  /** @brief Decodes RISC-V `fcsr` accrued exception flags (`NX`, `UF`, `OF`, `DZ`, `NV`) and `FRM`. */
  [[nodiscard]] static QVector<StatusBitfield> decodeRiscVFcsr(uint64_t val);

  /** @brief Dispatches status bitfield decoding by register name and architecture. */
  [[nodiscard]] static QVector<StatusBitfield> decodeStatusRegister(const QString& regName,
                                                                    uint64_t val,
                                                                    CpuArch arch = CpuArch::Unknown);
};

}  // namespace gridlock::core::hpc
