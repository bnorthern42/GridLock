/**
 * @file CudaHipSyntaxOverlay.hpp
 * @brief Lightweight CUDA (`.cu`, `.cuh`) and HIP (`.hip`) syntax overlays layered directly
 *        on top of GridLock's base C++ `LexerLanguageSpec` without duplicating the C++ lexer.
 */

#pragma once

#include "TreeSitterLexer.hpp"

namespace gridlock::services::editor::detail {

/** @brief Builds the `"cuda"` `LexerLanguageSpec` by overlaying CUDA tokens onto @p baseCppSpec. */
[[nodiscard]] LexerLanguageSpec makeCudaOverlaySpec(const LexerLanguageSpec& baseCppSpec);

/** @brief Builds the `"hip"` `LexerLanguageSpec` by overlaying HIP tokens onto @p baseCppSpec. */
[[nodiscard]] LexerLanguageSpec makeHipOverlaySpec(const LexerLanguageSpec& baseCppSpec);

}  // namespace gridlock::services::editor::detail
