/**
 * @file CapstoneDecoder.hpp
 * @brief Optional RAII Capstone multi-architecture (x86_64 & AArch64) machine-code decoder.
 */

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

/** @brief Supported machine architectures for Capstone disassembly. */
enum class DisasmArchitecture {
    Unknown,
    X86_64,
    AArch64
};

/**
 * @struct DecodedInstruction
 * @brief Structured decoded machine instruction with branch classification and register access metadata.
 */
struct DecodedInstruction {
    uint64_t address = 0;         ///< Virtual address of this instruction.
    QByteArray bytes;             ///< Raw machine-code bytes for this instruction.
    QString mnemonic;             ///< Lowercase instruction mnemonic (e.g. "mov", "cbz", "ret").
    QString operands;             ///< Formatted operand string (Intel syntax on x86_64).
    uint64_t branchTarget = 0;    ///< Resolved direct branch/call target address, or 0 if indirect/none.
    bool isCall = false;          ///< True for direct or indirect call instructions (`call`, `bl`, `blr`).
    bool isJump = false;          ///< True for conditional or unconditional branch instructions.
    bool isConditionalJump = false; ///< True for conditional branches (`je`, `jg`, `cbz`, `b.eq`, etc.).
    bool isReturn = false;        ///< True for function return instructions (`ret`, `iret`, `eret`).
    QStringList regsRead;         ///< Deduplicated normalized register names read (explicit + implicit).
    QStringList regsWritten;      ///< Deduplicated normalized register names written (explicit + implicit).
};

/**
 * @class CapstoneDecoder
 * @brief RAII wrapper around a Capstone `csh` handle decoding raw x86_64 or AArch64 instruction bytes.
 *
 * When compiled with `GRIDLOCK_HAS_CAPSTONE == 0`, all methods remain link-safe and report
 * `isAvailable() == false`, allowing callers to fall back cleanly to `objdump`.
 */
class CapstoneDecoder {
public:
    explicit CapstoneDecoder(DisasmArchitecture arch = DisasmArchitecture::X86_64);
    ~CapstoneDecoder();

    CapstoneDecoder(const CapstoneDecoder&) = delete;
    CapstoneDecoder& operator=(const CapstoneDecoder&) = delete;
    CapstoneDecoder(CapstoneDecoder&& other) noexcept;
    CapstoneDecoder& operator=(CapstoneDecoder&& other) noexcept;

    /** @brief Returns true when GridLock was built with Capstone support enabled. */
    static bool isAvailable() noexcept;

    /** @brief Maps an ELF `e_machine` constant (`EM_X86_64`, `EM_AARCH64`) to DisasmArchitecture. */
    static DisasmArchitecture architectureFromElfMachine(uint16_t elfMachine) noexcept;

    /** @brief Returns true if the underlying Capstone handle is open and ready to decode. */
    bool isValid() const noexcept { return m_valid; }

    /** @brief Returns the configured target architecture for this decoder instance. */
    DisasmArchitecture architecture() const noexcept { return m_arch; }

    /**
     * @brief Decodes raw machine-code bytes starting at @p baseAddress into structured instructions.
     * @param rawBytes Machine-code byte buffer.
     * @param baseAddress Starting virtual address corresponding to byte 0 of @p rawBytes.
     * @param maxInstructions Optional upper bound on decoded instructions (`0` = decode full buffer).
     */
    QVector<DecodedInstruction> decode(const QByteArray& rawBytes,
                                       uint64_t baseAddress,
                                       size_t maxInstructions = 0) const;

    /** @brief Convenience one-shot helper creating a decoder for @p arch and decoding @p rawBytes. */
    static QVector<DecodedInstruction> decodeBytes(DisasmArchitecture arch,
                                                   const QByteArray& rawBytes,
                                                   uint64_t baseAddress,
                                                   size_t maxInstructions = 0);

private:
    void closeHandle() noexcept;

    DisasmArchitecture m_arch = DisasmArchitecture::Unknown;
    uintptr_t m_handle = 0;
    bool m_valid = false;
};

}  // namespace gridlock::core
