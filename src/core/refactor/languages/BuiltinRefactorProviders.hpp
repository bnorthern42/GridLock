/**
 * @file BuiltinRefactorProviders.hpp
 * @brief Registers built-in C, C++, Fortran, and Assembly refactoring providers into a registry.
 */

#pragma once

namespace gridlock::core::refactor {

class RefactorRegistry;

/**
 * @brief Registers GridLock's built-in composition-based language refactoring providers
 *        (`c`, `cpp`, `fortran`, `asm`) into @p registry without embedding language switches
 *        inside RefactorRegistry itself.
 */
void registerBuiltinRefactorProviders(RefactorRegistry& registry);

}  // namespace gridlock::core::refactor
