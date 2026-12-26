/**
 * @file BuiltinRefactorProviders.hpp
 * @brief Registers built-in C, C++, Fortran, Assembly, Odin, Rust, and Zig refactoring providers.
 */

#pragma once

namespace gridlock::core::refactor {

class RefactorRegistry;

/**
 * @brief Registers GridLock's built-in composition-based language refactoring providers
 *        (`c`, `cpp`, `fortran`, `asm`, `odin`, `rust`, `zig`) into @p registry without
 *        embedding language switches inside RefactorRegistry itself.
 */
void registerBuiltinRefactorProviders(RefactorRegistry& registry);

}  // namespace gridlock::core::refactor
