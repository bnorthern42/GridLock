/**
 * @file EditorSyntaxRules.hpp
 * @brief Theme-derived token palettes and rule/scanner builders for Fortran, Nix, and JSON/JSONC.
 */

#pragma once

#include <functional>

#include <QColor>
#include <QRegularExpression>
#include <QString>
#include <QTextCharFormat>
#include <QVector>

namespace gridlock::ui {

struct SyntaxHighlightRule {
    QRegularExpression pattern;
    QTextCharFormat format;
};

/** @brief Semantic syntax token formats derived 100% from ThemeManager::activePalette() with WCAG contrast. */
struct SyntaxTokenPalette {
    QTextCharFormat keyword;
    QTextCharFormat type;
    QTextCharFormat key;
    QTextCharFormat intrinsic;
    QTextCharFormat string;
    QTextCharFormat escape;
    QTextCharFormat number;
    QTextCharFormat directive;
    QTextCharFormat comment;
    QTextCharFormat op;
    QTextCharFormat path;
};

using SyntaxFormatFn = std::function<void(int start, int count, const QTextCharFormat& fmt)>;

/** @brief Derives WCAG-AA-compliant semantic formats from the currently active ThemeManager palette. */
SyntaxTokenPalette buildSyntaxTokenPaletteFromTheme();

/** @brief Compiles case-insensitive Fortran 77/90/95/2003/2008/2018 lexical rules. */
QVector<SyntaxHighlightRule> buildFortranSyntaxRules(const SyntaxTokenPalette& pal);

/** @brief Compiles Nix expression lexical rules (keywords, builtins, paths, numbers, attr-paths). */
QVector<SyntaxHighlightRule> buildNixSyntaxRules(const SyntaxTokenPalette& pal);

/** @brief Highlights a Fortran block (fixed-form column-1 comments, !$omp/!$acc directives, ! comments). */
void highlightFortranSyntaxBlock(const QString& text,
                                 bool fixedForm,
                                 const QVector<SyntaxHighlightRule>& rules,
                                 const SyntaxTokenPalette& pal,
                                 const SyntaxFormatFn& setFormat);

/**
 * @brief Highlights a Nix block with multi-line state (`0` = normal, `1` = block comment, `2` = `''...''` string).
 * @return Next block substate to store in QSyntaxHighlighter.
 */
int highlightNixSyntaxBlock(const QString& text,
                            int prevSubState,
                            const QVector<SyntaxHighlightRule>& rules,
                            const SyntaxTokenPalette& pal,
                            const SyntaxFormatFn& setFormat);

/**
 * @brief Highlights a JSON or JSONC block (distinguishing object keys from string values, escapes, numbers,
 *        constants, punctuation, and optional JSONC `//` and multi-line block comments).
 * @return Next block substate (`0` = normal, `1` = inside JSONC block comment).
 */
int highlightJsonSyntaxBlock(const QString& text,
                             int prevSubState,
                             bool allowComments,
                             const SyntaxTokenPalette& pal,
                             const SyntaxFormatFn& setFormat);

/** @brief Compiles Lua 5.1/5.4 lexical rules (keywords, builtins, numbers, strings, `--` comments). */
QVector<SyntaxHighlightRule> buildLuaSyntaxRules(const SyntaxTokenPalette& pal);

/** @brief Highlights a Lua block with multi-line `--[[ ... ]]` block comment support. */
int highlightLuaSyntaxBlock(const QString& text,
                            int prevSubState,
                            const QVector<SyntaxHighlightRule>& rules,
                            const SyntaxTokenPalette& pal,
                            const SyntaxFormatFn& setFormat);

}  // namespace gridlock::ui
