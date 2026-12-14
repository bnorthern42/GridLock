/**
 * @file CapstoneDecoder.cpp
 * @brief Optional RAII Capstone x86_64 and AArch64 machine-code decoder implementation.
 */

#include "CapstoneDecoder.hpp"

#include <elf.h>
#include <algorithm>
#include <memory>

#if GRIDLOCK_HAS_CAPSTONE
#include <capstone/capstone.h>
#endif

namespace gridlock::core {

namespace {

#if GRIDLOCK_HAS_CAPSTONE
struct CsInsnDeleter {
    void operator()(cs_insn* insn) const noexcept {
        if (insn) cs_free(insn, 1);
    }
};

void appendUniqueRegName(csh handle, DisasmArchitecture arch, uint16_t regId, QStringList& out) {
    if (regId == 0) return;
    const char* rawName = cs_reg_name(handle, regId);
    if (!rawName || rawName[0] == '\0') return;
    QString name = QString::fromLatin1(rawName).trimmed().toLower();
    if (arch == DisasmArchitecture::AArch64) {
        if (name == QLatin1String("fp")) name = QStringLiteral("x29");
        else if (name == QLatin1String("lr")) name = QStringLiteral("x30");
    }
    if (!name.isEmpty() && !out.contains(name)) out.append(name);
}

void classifyX86Instruction(csh handle, const cs_insn* insn, DecodedInstruction& out) {
    if (!insn) return;
    if (cs_insn_group(handle, insn, CS_GRP_CALL) ||
        insn->id == X86_INS_CALL || insn->id == X86_INS_LCALL) {
        out.isCall = true;
    }
    if (cs_insn_group(handle, insn, CS_GRP_RET) ||
        cs_insn_group(handle, insn, CS_GRP_IRET) ||
        insn->id == X86_INS_RET || insn->id == X86_INS_RETF || insn->id == X86_INS_RETFQ ||
        insn->id == X86_INS_IRET || insn->id == X86_INS_IRETD || insn->id == X86_INS_IRETQ) {
        out.isReturn = true;
    }
    if (!out.isCall && (cs_insn_group(handle, insn, CS_GRP_JUMP) ||
                        insn->id == X86_INS_JMP || insn->id == X86_INS_LJMP)) {
        out.isJump = true;
        out.isConditionalJump = (insn->id != X86_INS_JMP && insn->id != X86_INS_LJMP);
    }
    if ((out.isCall || out.isJump) && insn->detail) {
        const cs_x86& x86 = insn->detail->x86;
        for (uint8_t i = 0; i < x86.op_count; ++i) {
            if (x86.operands[i].type == X86_OP_IMM) {
                out.branchTarget = static_cast<uint64_t>(x86.operands[i].imm);
                break;
            }
        }
    }
}

void classifyArm64Instruction(csh handle, const cs_insn* insn, DecodedInstruction& out) {
    if (!insn) return;
    if (cs_insn_group(handle, insn, CS_GRP_CALL) ||
        insn->id == ARM64_INS_BL || insn->id == ARM64_INS_BLR
#if CS_API_MAJOR >= 5
        || insn->id == ARM64_INS_BLRAA || insn->id == ARM64_INS_BLRAAZ ||
        insn->id == ARM64_INS_BLRAB || insn->id == ARM64_INS_BLRABZ
#endif
    ) {
        out.isCall = true;
    }
    if (cs_insn_group(handle, insn, CS_GRP_RET) ||
        cs_insn_group(handle, insn, CS_GRP_IRET) ||
        insn->id == ARM64_INS_RET || insn->id == ARM64_INS_ERET
#if CS_API_MAJOR >= 5
        || insn->id == ARM64_INS_RETAA || insn->id == ARM64_INS_RETAB
#endif
    ) {
        out.isReturn = true;
    }
    if (!out.isCall && !out.isReturn) {
        if (insn->id == ARM64_INS_CBZ || insn->id == ARM64_INS_CBNZ ||
            insn->id == ARM64_INS_TBZ || insn->id == ARM64_INS_TBNZ) {
            out.isJump = true;
            out.isConditionalJump = true;
        } else if (insn->id == ARM64_INS_B) {
            out.isJump = true;
            const arm64_cc cc = insn->detail ? insn->detail->arm64.cc : ARM64_CC_INVALID;
            out.isConditionalJump = (cc != ARM64_CC_INVALID && cc != ARM64_CC_AL && cc != ARM64_CC_NV);
        } else if (insn->id == ARM64_INS_BR || cs_insn_group(handle, insn, CS_GRP_JUMP)
#if CS_API_MAJOR >= 5
                   || insn->id == ARM64_INS_BRAA || insn->id == ARM64_INS_BRAAZ ||
                   insn->id == ARM64_INS_BRAB || insn->id == ARM64_INS_BRABZ
#endif
        ) {
            out.isJump = true;
            out.isConditionalJump = false;
        }
    }
    if ((out.isCall || out.isJump) && insn->detail) {
        const cs_arm64& arm = insn->detail->arm64;
        for (uint8_t i = 0; i < arm.op_count; ++i) {
            if (arm.operands[i].type == ARM64_OP_IMM) {
                out.branchTarget = static_cast<uint64_t>(arm.operands[i].imm);
            }
        }
    }
}
#endif

}  // namespace

CapstoneDecoder::CapstoneDecoder(DisasmArchitecture arch) : m_arch(arch) {
#if GRIDLOCK_HAS_CAPSTONE
    cs_arch csArch = CS_ARCH_MAX;
    cs_mode csMode = CS_MODE_LITTLE_ENDIAN;
    if (arch == DisasmArchitecture::X86_64) {
        csArch = CS_ARCH_X86;
        csMode = CS_MODE_64;
    } else if (arch == DisasmArchitecture::AArch64) {
        csArch = CS_ARCH_ARM64;
        csMode = CS_MODE_ARM;
    } else {
        return;
    }

    csh handle = 0;
    if (cs_open(csArch, csMode, &handle) != CS_ERR_OK) return;
    if (cs_option(handle, CS_OPT_DETAIL, CS_OPT_ON) != CS_ERR_OK) {
        cs_close(&handle);
        return;
    }
    if (arch == DisasmArchitecture::X86_64 &&
        cs_option(handle, CS_OPT_SYNTAX, CS_OPT_SYNTAX_INTEL) != CS_ERR_OK) {
        cs_close(&handle);
        return;
    }
    m_handle = static_cast<uintptr_t>(handle);
    m_valid = true;
#endif
}

CapstoneDecoder::~CapstoneDecoder() { closeHandle(); }

CapstoneDecoder::CapstoneDecoder(CapstoneDecoder&& other) noexcept
    : m_arch(other.m_arch), m_handle(other.m_handle), m_valid(other.m_valid) {
    other.m_handle = 0;
    other.m_valid = false;
    other.m_arch = DisasmArchitecture::Unknown;
}

CapstoneDecoder& CapstoneDecoder::operator=(CapstoneDecoder&& other) noexcept {
    if (this != &other) {
        closeHandle();
        m_arch = other.m_arch;
        m_handle = other.m_handle;
        m_valid = other.m_valid;
        other.m_handle = 0;
        other.m_valid = false;
        other.m_arch = DisasmArchitecture::Unknown;
    }
    return *this;
}

void CapstoneDecoder::closeHandle() noexcept {
#if GRIDLOCK_HAS_CAPSTONE
    if (m_valid && m_handle != 0) {
        csh handle = static_cast<csh>(m_handle);
        cs_close(&handle);
    }
#endif
    m_handle = 0;
    m_valid = false;
}

bool CapstoneDecoder::isAvailable() noexcept {
    return GRIDLOCK_HAS_CAPSTONE != 0;
}

DisasmArchitecture CapstoneDecoder::architectureFromElfMachine(uint16_t elfMachine) noexcept {
    if (elfMachine == EM_X86_64) return DisasmArchitecture::X86_64;
    if (elfMachine == EM_AARCH64) return DisasmArchitecture::AArch64;
    return DisasmArchitecture::Unknown;
}

QVector<DecodedInstruction> CapstoneDecoder::decode(const QByteArray& rawBytes,
                                                    uint64_t baseAddress,
                                                    size_t maxInstructions) const {
    QVector<DecodedInstruction> result;
#if GRIDLOCK_HAS_CAPSTONE
    if (!m_valid || m_handle == 0 || rawBytes.isEmpty()) return result;

    const csh handle = static_cast<csh>(m_handle);
    std::unique_ptr<cs_insn, CsInsnDeleter> insn(cs_malloc(handle));
    if (!insn) return result;

    const uint8_t* codePtr = reinterpret_cast<const uint8_t*>(rawBytes.constData());
    size_t remaining = static_cast<size_t>(rawBytes.size());
    uint64_t addr = baseAddress;

    while (remaining > 0 && (maxInstructions == 0 || static_cast<size_t>(result.size()) < maxInstructions)) {
        if (cs_disasm_iter(handle, &codePtr, &remaining, &addr, insn.get())) {
            DecodedInstruction d;
            d.address = insn->address;
            d.bytes = QByteArray(reinterpret_cast<const char*>(insn->bytes), static_cast<qsizetype>(insn->size));
            d.mnemonic = QString::fromLatin1(insn->mnemonic).trimmed().toLower();
            d.operands = QString::fromLatin1(insn->op_str).trimmed();

            if (m_arch == DisasmArchitecture::X86_64) {
                classifyX86Instruction(handle, insn.get(), d);
            } else if (m_arch == DisasmArchitecture::AArch64) {
                classifyArm64Instruction(handle, insn.get(), d);
            }

            cs_regs regsRead = {};
            cs_regs regsWrite = {};
            uint8_t readCount = 0;
            uint8_t writeCount = 0;
            if (cs_regs_access(handle, insn.get(), regsRead, &readCount, regsWrite, &writeCount) == CS_ERR_OK) {
                for (uint8_t r = 0; r < readCount; ++r) appendUniqueRegName(handle, m_arch, regsRead[r], d.regsRead);
                for (uint8_t w = 0; w < writeCount; ++w) appendUniqueRegName(handle, m_arch, regsWrite[w], d.regsWritten);
            } else if (insn->detail) {
                for (uint8_t r = 0; r < insn->detail->regs_read_count; ++r) {
                    appendUniqueRegName(handle, m_arch, insn->detail->regs_read[r], d.regsRead);
                }
                for (uint8_t w = 0; w < insn->detail->regs_write_count; ++w) {
                    appendUniqueRegName(handle, m_arch, insn->detail->regs_write[w], d.regsWritten);
                }
            }
            if (m_arch == DisasmArchitecture::AArch64 && insn->detail && insn->detail->arm64.writeback) {
                const cs_arm64& arm = insn->detail->arm64;
                for (uint8_t i = 0; i < arm.op_count; ++i) {
                    if (arm.operands[i].type == ARM64_OP_MEM && arm.operands[i].mem.base != ARM64_REG_INVALID) {
                        appendUniqueRegName(handle, m_arch, static_cast<uint16_t>(arm.operands[i].mem.base), d.regsRead);
                        appendUniqueRegName(handle, m_arch, static_cast<uint16_t>(arm.operands[i].mem.base), d.regsWritten);
                    }
                }
            }
            result.append(std::move(d));
        } else {
            // Skip undecodable padding/data bytes cleanly instead of truncating the function.
            const size_t step = (m_arch == DisasmArchitecture::AArch64) ? std::min<size_t>(4, remaining) : 1;
            DecodedInstruction raw;
            raw.address = addr;
            raw.bytes = QByteArray(reinterpret_cast<const char*>(codePtr), static_cast<qsizetype>(step));
            raw.mnemonic = (step == 4) ? QStringLiteral(".word") : QStringLiteral(".byte");
            raw.operands = QStringLiteral("0x") + QString::fromLatin1(raw.bytes.toHex());
            result.append(std::move(raw));
            codePtr += step;
            remaining -= step;
            addr += step;
        }
    }
#else
    Q_UNUSED(rawBytes);
    Q_UNUSED(baseAddress);
    Q_UNUSED(maxInstructions);
#endif
    return result;
}

QVector<DecodedInstruction> CapstoneDecoder::decodeBytes(DisasmArchitecture arch,
                                                         const QByteArray& rawBytes,
                                                         uint64_t baseAddress,
                                                         size_t maxInstructions) {
    CapstoneDecoder decoder(arch);
    return decoder.decode(rawBytes, baseAddress, maxInstructions);
}

}  // namespace gridlock::core
