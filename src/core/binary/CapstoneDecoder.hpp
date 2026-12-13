// Optional RAII Capstone multi-architecture (`x86_64` and `AArch64`)
// machine-code decoder.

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

// Supported CPU instruction-set architectures for Capstone decoding.
enum class DisasmArchitecture {
    // Unsupported or uninitialized architecture.
    Unknown,
    // 64-bit x86 (`EM_X86_64`) decoded in Intel operand syntax.
    X86_64,
    // 64-bit ARM (`EM_AARCH64`).
    AArch64
};

// Structured decoded machine instruction with control-flow classification and
// explicit/implicit register read/write metadata.
struct DecodedInstruction {
    // Virtual address of this instruction.
    uint64_t address = 0;
    // Raw machine-code encoding bytes.
    QByteArray bytes;
    // Lowercase instruction mnemonic (for example `"mov"`, `"cbz"`, `"ret"`).
    QString mnemonic;
    // Formatted operand string (Intel syntax on `x86_64`).
    QString operands;
    // Resolved direct branch or call target virtual address (`0` if indirect or
    // non-branching).
    uint64_t branchTarget = 0;
    // True for direct or indirect call instructions (`call`, `bl`, `blr`).
    bool isCall = false;
    // True for conditional or unconditional branch instructions.
    bool isJump = false;
    // True for conditional branches (`je`, `jg`, `cbz`, `b.eq`, etc.).
    bool isConditionalJump = false;
    // True for function return instructions (`ret`, `iret`, `eret`).
    bool isReturn = false;
    // Deduplicated normalized register names read (explicit and implicit).
    QStringList regsRead;
    // Deduplicated normalized register names written (explicit and implicit).
    QStringList regsWritten;
};

// RAII wrapper around a Capstone `csh` handle decoding raw `x86_64` or
// `AArch64` machine-code bytes.
//
// Move-only to guarantee deterministic `cs_close()` ownership. When built with
// `GRIDLOCK_HAS_CAPSTONE == 0`, all methods remain link-safe and report
// `isAvailable() == false` so callers fall back cleanly to `objdump`.
class CapstoneDecoder {
public:
    // Opens a Capstone decode handle for `arch` with detail mode enabled.
    explicit CapstoneDecoder(DisasmArchitecture arch = DisasmArchitecture::X86_64);
    // Closes the underlying Capstone handle if open.
    ~CapstoneDecoder();

    CapstoneDecoder(const CapstoneDecoder&) = delete;
    CapstoneDecoder& operator=(const CapstoneDecoder&) = delete;
    // Transfers ownership of the Capstone handle from `other`.
    CapstoneDecoder(CapstoneDecoder&& other) noexcept;
    // Transfers ownership of the Capstone handle from `other`, closing any
    // previously held handle.
    CapstoneDecoder& operator=(CapstoneDecoder&& other) noexcept;

    // Returns true when GridLock was compiled with Capstone support enabled.
    static bool isAvailable() noexcept;

    // Maps an ELF `e_machine` constant (`EM_X86_64`, `EM_AARCH64`) to
    // `DisasmArchitecture`.
    static DisasmArchitecture architectureFromElfMachine(uint16_t elfMachine) noexcept;

    // Returns true when the underlying Capstone handle is open and ready.
    bool isValid() const noexcept { return m_valid; }

    // Returns the target architecture configured for this decoder.
    DisasmArchitecture architecture() const noexcept { return m_arch; }

    // Decodes `rawBytes` starting at virtual `baseAddress`, stopping after
    // `maxInstructions` when non-zero (`0` decodes the entire buffer).
    QVector<DecodedInstruction> decode(const QByteArray& rawBytes,
                                       uint64_t baseAddress,
                                       size_t maxInstructions = 0) const;

    // One-shot helper constructing a decoder for `arch` and decoding `rawBytes`.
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
