/**
 * @file AsmDialectProfile.cpp
 * @brief Singleton factory dispatch (`IAsmDialectProfile::forDialect`), default reserved-word
 *        checks, and shared instruction-operand register effect helpers.
 */

#include "AsmDialectProfile.hpp"

#include <algorithm>
#include <array>

namespace gridlock::core::refactor::asm_engine {

namespace detail {

std::string profileAsciiLower(std::string_view sv) {
  std::string out(sv);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

std::string joinRegNames(const std::vector<std::string>& v, std::string_view sep) {
  if (v.empty()) return "none";
  std::string out;
  for (std::size_t i = 0; i < v.size(); ++i) {
    if (i > 0) out += sep;
    out += v[i];
  }
  return out;
}

void recordBranchTarget(const AsmOperand& op, InstrEffect& eff) {
  if (op.isNumericBranchTarget) {
    eff.hasNumericBranchTarget = true;
    eff.numericTargetId = op.numericTargetId;
    eff.numericTargetForward = op.numericForward;
  } else if (!op.symbolName.empty()) {
    eff.directBranchTarget = op.symbolName;
  } else if (op.kind == AsmOperandKind::Register || op.kind == AsmOperandKind::Memory) {
    eff.isIndirectBranch = true;
  }
}

void addOperandReadRegs(const AsmOperand& op,
                        const IAsmDialectProfile& profile,
                        InstrEffect& eff,
                        CanonRegId spId,
                        CanonRegId zeroRegId) {
  if (op.kind == AsmOperandKind::Register) {
    if (const auto r = profile.lookupRegister(op.regName)) {
      if (r->canonId != zeroRegId) eff.readRegs.set(r->canonId);
      if (r->canonId == spId) eff.touchesStackPointer = true;
    }
  } else if (op.kind == AsmOperandKind::Memory) {
    if (!op.memBaseReg.empty()) {
      if (const auto r = profile.lookupRegister(op.memBaseReg)) {
        eff.readRegs.set(r->canonId);
        if (r->canonId == spId) {
          eff.usesStackRelativeMem = true;
          eff.touchesStackPointer = true;
        }
        if (op.hasPreIndexWriteback || op.hasPostIndexWriteback) {
          eff.writeRegs.set(r->canonId);
          if (r->canonId == spId) eff.touchesStackPointer = true;
        }
      }
    }
    if (!op.memIndexReg.empty()) {
      if (const auto r = profile.lookupRegister(op.memIndexReg)) {
        eff.readRegs.set(r->canonId);
        if (r->canonId == spId) eff.usesStackRelativeMem = true;
      }
    }
  } else if (op.kind == AsmOperandKind::RegList) {
    for (const std::string& rn : op.regListRegs) {
      if (const auto r = profile.lookupRegister(rn)) {
        eff.readRegs.set(r->canonId);
        if (r->canonId == spId) eff.touchesStackPointer = true;
      }
    }
  }
}

void addOperandWriteReg(const AsmOperand& op,
                        const IAsmDialectProfile& profile,
                        bool alsoReadsDst,
                        bool partialSubRegPreservesUpper,
                        InstrEffect& eff,
                        CanonRegId spId,
                        CanonRegId zeroRegId) {
  if (op.kind == AsmOperandKind::Register) {
    if (const auto r = profile.lookupRegister(op.regName)) {
      if (r->canonId == zeroRegId) return;
      eff.writeRegs.set(r->canonId);
      const bool partialPreserve =
          partialSubRegPreservesUpper &&
          (r->width == RegWidth::Bits8Low || r->width == RegWidth::Bits8High ||
           r->width == RegWidth::Bits16);
      if (alsoReadsDst || partialPreserve) eff.readRegs.set(r->canonId);
      if (r->canonId == spId) eff.touchesStackPointer = true;
    }
  } else if (op.kind == AsmOperandKind::Memory) {
    addOperandReadRegs(op, profile, eff, spId, zeroRegId);
  }
}

}  // namespace detail

bool IAsmDialectProfile::isKnownRegisterToken(std::string_view name) const {
  return lookupRegister(name).has_value();
}

bool IAsmDialectProfile::isReservedIdentifier(std::string_view word) const {
  if (lookupRegister(word).has_value()) return true;
  const std::string low = detail::profileAsciiLower(word);
  if (invertBranchMnemonic(low).has_value()) return true;
  static constexpr std::array<std::string_view, 92> kReserved = {
      ".align",  ".arm",    ".asciz",  ".att_syntax", ".balign", ".bss",    ".byte",   ".data",
      ".endm",   ".equ",    ".extern", ".global",     ".globl",  ".hword",  ".include", ".intel_syntax",
      ".long",   ".macro",  ".p2align", ".quad",      ".rodata", ".section", ".set",   ".short",
      ".size",   ".space",  ".string", ".syntax",     ".text",   ".thumb",  ".type",   ".word",
      ".zero",   "add",     "addl",    "addq",        "adr",     "adrp",    "align",   "and",
      "b",       "bits",    "bl",      "blr",         "blx",     "br",      "bx",      "byte",
      "call",    "callq",   "cmp",     "cmpl",        "cmpq",    "cpuid",   "db",      "dd",
      "dec",     "default", "div",     "dq",          "dw",      "dword",   "equ",     "extern",
      "global",  "imul",    "inc",     "jmp",         "ldp",     "ldr",     "lea",     "leaq",
      "leave",   "mov",     "movl",    "movq",        "mul",     "nop",     "or",      "pop",
      "popq",    "push",    "pushq",   "qword",       "ret",     "retq",    "section", "stp",
      "str",     "sub",     "syscall", "xor",
  };
  return std::binary_search(kReserved.begin(), kReserved.end(), std::string_view(low)) ||
         low == "subq" || low == "subl" || low == "test" || low == "testq" || low == "xorq" ||
         low == "xorl" || low == "shl" || low == "shr" || low == "svc" || low == "resb" ||
         low == "resw" || low == "resd" || low == "resq" || low == "times" || low == "word" ||
         low == "segment";
}

const IAsmDialectProfile* IAsmDialectProfile::forDialect(AsmDialect dialect) noexcept {
  switch (dialect) {
    case AsmDialect::X86NasmMasm:
      return &detail::nasmX86Profile();
    case AsmDialect::X86Gas:
      return &detail::gasX86Profile();
    case AsmDialect::AArch64Gas:
      return &detail::gasAArch64Profile();
    case AsmDialect::Arm32Gas:
      return &detail::gasArm32Profile();
    case AsmDialect::Unknown:
      return nullptr;
  }
  return nullptr;
}

}  // namespace gridlock::core::refactor::asm_engine
