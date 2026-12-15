/// @file CapstoneDecoder.hpp
/// @brief Optional RAII Capstone multi-architecture (`x86_64` and `AArch64`) machine-code decoder.

#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>
#include <cstddef>
#include <cstdint>

#ifndef GRIDLOCK_HAS_CAPSTONE
#define GRIDLOCK_HAS_CAPSTONE 0
#endif

namespace gridlock::core {

/// @brief Supported CPU instruction-set architectures for Capstone decoding.
enum class DisasmArchitecture {
    /// @brief Unsupported or uninitialized architecture.
    Unknown,
    /// @brief 64-bit x86 (`EM_X86_64`) decoded in Intel operand syntax.
    X86_64,
    /// @brief 64-bit ARM (`EM_AARCH64`).
    AArch64
};

/// @brief Structured decoded machine instruction with control-flow classification and register read/write metadata.
struct DecodedInstruction {
    /// @brief Virtual address of this instruction.
    uint64_t address = 0;
    /// @brief Raw machine-code encoding bytes.
    QByteArray bytes;
    /// @brief Lowercase instruction mnemonic (for example `"mov"`, `"cbz"`, `"ret"`).
    QString mnemonic;
    /// @brief Formatted operand string (Intel syntax on `x86_64`).
    QString operands;
    /// @brief Resolved direct branch or call target virtual address (`0` if indirect or non-branching).
    uint64_t branchTarget = 0;
    /// @brief True for direct or indirect call instructions (`call`, `bl`, `blr`).
    bool isCall = false;
    /// @brief True for conditional or unconditional branch instructions.
    bool isJump = false;
    /// @brief True for conditional branches (`je`, `jg`, `cbz`, `b.eq`, etc.).
    bool isConditionalJump = false;
    /// @brief True for function return instructions (`ret`, `iret`, `eret`).
    bool isReturn = false;
    /// @brief Deduplicated normalized register names read (explicit and implicit).
    QStringList regsRead;
    /// @brief Deduplicated normalized register names written (explicit and implicit).
    QStringList regsWritten;
};

/// @brief RAII wrapper around a Capstone `csh` handle decoding raw `x86_64` or `AArch64` machine-code bytes.
/// @par Threading & Lifetime
/// Move-only to guarantee deterministic `cs_close()` ownership. When built with
/// `GRIDLOCK_HAS_CAPSTONE == 0`, all methods remain link-safe and report `isAvailable() == false`
/// so callers fall back cleanly to `objdump`.
class CapstoneDecoder {
public:
    /// @brief Returns the native host disassembly architecture (`AArch64` on `aarch64`, `X86_64` otherwise).
    static constexpr DisasmArchitecture hostDefaultArchitecture() noexcept {
#if defined(__aarch64__)
        return DisasmArchitecture::AArch64;
#else
        return DisasmArchitecture::X86_64;
#endif
    }

    /// @brief Opens a Capstone decode handle for `arch` with detail mode enabled.
    /// @param arch Target CPU instruction-set architecture (defaults to native host architecture).
    explicit CapstoneDecoder(DisasmArchitecture arch = hostDefaultArchitecture());

    /// @brief Closes the underlying Capstone handle if open.
    ~CapstoneDecoder();

    CapstoneDecoder(const CapstoneDecoder&) = delete;
    CapstoneDecoder& operator=(const CapstoneDecoder&) = delete;

    /// @brief Transfers ownership of the Capstone handle from `other`.
    CapstoneDecoder(CapstoneDecoder&& other) noexcept;

    /// @brief Transfers ownership of the Capstone handle from `other`, closing any previously held handle.
    CapstoneDecoder& operator=(CapstoneDecoder&& other) noexcept;

    /// @brief Returns true when GridLock was compiled with Capstone support enabled.
    static bool isAvailable() noexcept;

    /// @brief Maps an ELF `e_machine` constant (`EM_X86_64`, `EM_AARCH64`) to `DisasmArchitecture`.
    /// @param elfMachine ELF header `e_machine` value.
    /// @returns Corresponding `DisasmArchitecture`, or `DisasmArchitecture::Unknown`.
    static DisasmArchitecture architectureFromElfMachine(uint16_t elfMachine) noexcept;

    /// @brief Returns true when the underlying Capstone handle is open and ready.
    bool isValid() const noexcept { return m_valid; }

    /// @brief Returns the target architecture configured for this decoder.
    DisasmArchitecture architecture() const noexcept { return m_arch; }

    /// @brief Decodes `rawBytes` starting at virtual `baseAddress`, stopping after `maxInstructions` when non-zero.
    /// @param rawBytes Raw machine-code bytes to decode.
    /// @param baseAddress Starting virtual address assigned to the first instruction.
    /// @param maxInstructions Maximum instructions to decode (`0` decodes the entire buffer).
    /// @returns Vector of decoded instructions with control-flow and register metadata.
    QVector<DecodedInstruction> decode(const QByteArray& rawBytes,
                                       uint64_t baseAddress,
                                       size_t maxInstructions = 0) const;

    /// @brief One-shot helper constructing a decoder for `arch` and decoding `rawBytes`.
    /// @param arch Target CPU instruction-set architecture.
    /// @param rawBytes Raw machine-code bytes to decode.
    /// @param baseAddress Starting virtual address assigned to the first instruction.
    /// @param maxInstructions Maximum instructions to decode (`0` decodes the entire buffer).
    /// @returns Vector of decoded instructions.
    static QVector<DecodedInstruction> decodeBytes(DisasmArchitecture arch,
                                                   const QByteArray& rawBytes,
                                                   uint64_t baseAddress,
                                                   size_t maxInstructions = 0);

private:
    void closeHandle() noexcept;

    uintptr_t m_handle = 0;
    DisasmArchitecture m_arch = DisasmArchitecture::Unknown;
    bool m_valid = false;
};

}  // namespace gridlock::core
