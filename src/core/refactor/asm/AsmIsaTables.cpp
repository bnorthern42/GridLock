/**
 * @file AsmIsaTables.cpp
 * @brief Public Assembly ISA/ABI facades delegating polymorphically to `IAsmDialectProfile`.
 */

#include "AsmDialectProfile.hpp"
#include "AsmIsaTables.hpp"

namespace gridlock::core::refactor::asm_engine {

std::optional<RegInfo> lookupRegister(std::string_view name, AsmDialect dialect) {
  const IAsmDialectProfile* profile = IAsmDialectProfile::forDialect(dialect);
  return profile ? profile->lookupRegister(name) : std::nullopt;
}

std::string canonicalRegisterName(CanonRegId id, AsmDialect dialect) {
  const IAsmDialectProfile* profile = IAsmDialectProfile::forDialect(dialect);
  return profile ? profile->canonicalRegisterName(id) : ("reg" + std::to_string(id));
}

std::optional<std::string> registerNameForWidth(CanonRegId id, RegWidth width, AsmDialect dialect) {
  const IAsmDialectProfile* profile = IAsmDialectProfile::forDialect(dialect);
  return profile ? profile->registerNameForWidth(id, width) : std::nullopt;
}

std::vector<std::string> formatRegisterSet(const RegBitSet& set, AsmDialect dialect) {
  std::vector<std::string> out;
  const IAsmDialectProfile* profile = IAsmDialectProfile::forDialect(dialect);
  for (CanonRegId id = 0; id < 128u; ++id) {
    if (set.test(id)) {
      out.push_back(profile ? profile->canonicalRegisterName(id) : ("reg" + std::to_string(id)));
    }
  }
  return out;
}

AsmAbiProfile abiProfileFor(AsmDialect dialect) {
  const IAsmDialectProfile* profile = IAsmDialectProfile::forDialect(dialect);
  return profile ? profile->abiProfile() : AsmAbiProfile{};
}

std::optional<std::string> invertBranchMnemonic(std::string_view mnemonic, AsmDialect dialect) {
  const IAsmDialectProfile* profile = IAsmDialectProfile::forDialect(dialect);
  return profile ? profile->invertBranchMnemonic(mnemonic) : std::nullopt;
}

InstrEffect analyzeInstructionEffect(const AsmInstruction& ins, AsmDialect dialect) {
  const IAsmDialectProfile* profile = IAsmDialectProfile::forDialect(dialect);
  if (profile) return profile->analyzeInstructionEffect(ins);
  InstrEffect eff;
  eff.isUnknownOpcode = true;
  eff.flagEffects = FlagEffectBits::MayReadWriteFlags | FlagEffectBits::MayClobberUnknown;
  return eff;
}

bool isAsmReservedIdentifier(std::string_view word, AsmDialect dialect) {
  const IAsmDialectProfile* profile = IAsmDialectProfile::forDialect(dialect);
  return profile ? profile->isReservedIdentifier(word) : false;
}

}  // namespace gridlock::core::refactor::asm_engine
