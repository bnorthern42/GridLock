/**
 * @file BuiltinRefactorProviders.cpp
 * @brief Implementation of registerBuiltinRefactorProviders().
 */

#include "BuiltinRefactorProviders.hpp"
#include "../RefactorRegistry.hpp"
#include "AsmRefactorProvider.hpp"
#include "CRefactorProvider.hpp"
#include "CppRefactorProvider.hpp"
#include "FortranRefactorProvider.hpp"
#include "ShellRefactorProvider.hpp"
#include "../odin/OdinRefactorProvider.hpp"
#include "../rust/RustRefactorProvider.hpp"
#include "../zig/ZigRefactorProvider.hpp"
#include "../makefile/MakefileRefactorProvider.hpp"

#include <memory>

namespace gridlock::core::refactor {

void registerBuiltinRefactorProviders(RefactorRegistry& registry) {
  registry.registerProvider(std::make_unique<CRefactorProvider>());
  registry.registerProvider(std::make_unique<CppRefactorProvider>());
  registry.registerProvider(std::make_unique<FortranRefactorProvider>());
  registry.registerProvider(std::make_unique<AsmRefactorProvider>());
  registry.registerProvider(std::make_unique<odin::OdinRefactorProvider>());
  registry.registerProvider(std::make_unique<rust::RustRefactorProvider>());
  registry.registerProvider(std::make_unique<zig::ZigRefactorProvider>());
  registry.registerProvider(std::make_unique<ShellRefactorProvider>());
  registry.registerProvider(std::make_unique<makefile::MakefileRefactorProvider>());
}

}  // namespace gridlock::core::refactor
