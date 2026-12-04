/**
 * @file AsmSyntaxRules.hpp
 * @brief Theme-aware x86/x86-64 (Intel & AT&T) and ARMv8/AArch64 assembly syntax rules.
 */

#pragma once

#include "EditorSyntaxRules.hpp"

#include <QString>
#include <QVector>

namespace gridlock::ui {

/**
 * @brief Compiles case-insensitive lexical rules for x86/x86-64 and ARMv8/AArch64 assembly
 *        using semantic formats derived from ThemeManager::activePalette().
 */
QVector<SyntaxHighlightRule> buildAsmSyntaxRules(const SyntaxTokenPalette& pal);

/**
 * @brief Highlights an assembly block (`.s`, `.S`, `.asm`, `.inc`) with quote/preprocessor-aware
 *        single-line comments (`//`, `;`, `#`) and stateful multi-line C-style block comments.
 * @return Next block substate (`0` = normal, `1` = inside multi-line block comment).
 */
int highlightAsmSyntaxBlock(const QString& text,
                            int prevSubState,
                            const QVector<SyntaxHighlightRule>& rules,
                            const SyntaxTokenPalette& pal,
                            const SyntaxFormatFn& setFormat);

}  // namespace gridlock::ui
