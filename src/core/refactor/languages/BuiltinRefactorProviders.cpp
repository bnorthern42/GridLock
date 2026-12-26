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
#include "PolyglotRefactorProvider.hpp"
#include "../rust/RustRefactorProvider.hpp"

#include <memory>

namespace gridlock::core::refactor {

void registerBuiltinRefactorProviders(RefactorRegistry& registry) {
  registry.registerProvider(std::make_unique<CRefactorProvider>());
  registry.registerProvider(std::make_unique<CppRefactorProvider>());
  registry.registerProvider(std::make_unique<FortranRefactorProvider>());
  registry.registerProvider(std::make_unique<AsmRefactorProvider>());
  registry.registerProvider(PolyglotRefactorProvider::createOdinProvider());
  registry.registerProvider(std::make_unique<rust::RustRefactorProvider>());
  registry.registerProvider(PolyglotRefactorProvider::createZigProvider());
}

}  // namespace gridlock::core::refactor
