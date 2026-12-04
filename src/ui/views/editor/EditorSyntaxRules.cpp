/**
 * @file EditorSyntaxRules.cpp
 * @brief Implementation of theme-derived WCAG-checked syntax palettes and Fortran/Nix/JSON scanners.
 */

#include "EditorSyntaxRules.hpp"

#include <algorithm>
#include <cmath>

#include "../../../core/managers/ThemeManager.hpp"

namespace gridlock::ui {
namespace {

double relLuminance(const QColor& c) {
    auto lin = [](double v) { return (v <= 0.03928) ? (v / 12.92) : std::pow((v + 0.055) / 1.055, 2.4); };
    return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.7220 * lin(c.blueF()) * 0.1;
}

double wcagRelativeLuminance(const QColor& c) {
    auto lin = [](double v) { return (v <= 0.03928) ? (v / 12.92) : std::pow((v + 0.055) / 1.055, 2.4); };
    return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF());
}

double wcagContrastRatio(const QColor& a, const QColor& b) {
    const double la = wcagRelativeLuminance(a);
    const double lb = wcagRelativeLuminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

QColor ensureWcagContrast(QColor fg, const QColor& bg, double minRatio = 4.65) {
    (void)relLuminance;
    if (!fg.isValid() || !bg.isValid()) return fg;
    const bool bgIsDark = wcagRelativeLuminance(bg) < 0.25;
    for (int i = 0; i < 28 && wcagContrastRatio(fg, bg) < minRatio; ++i) {
        if (bgIsDark) {
            int h = 0, s = 0, l = 0;
            fg.getHsl(&h, &s, &l);
            fg = QColor::fromHsl(h, s, std::min(248, l + 10));
        } else {
            int h = 0, s = 0, l = 0;
            fg.getHsl(&h, &s, &l);
            fg = QColor::fromHsl(h, std::min(255, s + 6), std::max(14, l - 10));
        }
    }
    return fg;
}

QColor shiftHue(const QColor& base, int deltaDeg) {
    int h = 0, s = 0, l = 0;
    base.getHsl(&h, &s, &l);
    const int nextH = (h < 0) ? (deltaDeg % 360 + 360) % 360 : ((h + deltaDeg) % 360 + 360) % 360;
    return QColor::fromHsl(nextH, std::max(95, s), l);
}

QTextCharFormat makeFmt(const QColor& c, int weight = QFont::Normal, bool italic = false, bool underline = false) {
    QTextCharFormat fmt;
    fmt.setForeground(c);
    if (weight != QFont::Normal) fmt.setFontWeight(weight);
    if (italic) fmt.setFontItalic(true);
    if (underline) fmt.setFontUnderline(true);
    return fmt;
}

void highlightInterpolationsInRange(const QString& text,
                                    int start,
                                    int end,
                                    const QTextCharFormat& interpFmt,
                                    const SyntaxFormatFn& setFormat) {
    for (int i = start; i + 1 < end; ++i) {
        if (text.at(i) == QLatin1Char('$') && text.at(i + 1) == QLatin1Char('{')) {
            int depth = 1;
            int j = i + 2;
            while (j < end && depth > 0) {
                if (text.at(j) == QLatin1Char('{')) ++depth;
                else if (text.at(j) == QLatin1Char('}')) --depth;
                ++j;
            }
            setFormat(i, j - i, interpFmt);
            i = j - 1;
        }
    }
}

}  // namespace

SyntaxTokenPalette buildSyntaxTokenPaletteFromTheme() {
    const auto pal = core::managers::ThemeManager::activePalette();
    const QColor bg(pal.canvasHex);
    const QColor accent(pal.accentHex);
    const QColor info(pal.infoHex.isEmpty() ? pal.accentHex : pal.infoHex);
    const QColor success(pal.successHex.isEmpty() ? pal.accentHex : pal.successHex);
    const QColor warning(pal.warningHex.isEmpty() ? pal.accentHex : pal.warningHex);
    const QColor error(pal.errorHex.isEmpty() ? pal.accentHex : pal.errorHex);
    const QColor muted(pal.mutedTextHex.isEmpty() ? pal.textHex : pal.mutedTextHex);

    const QColor cKeyword   = ensureWcagContrast(shiftHue(accent, 95), bg);
    const QColor cType      = ensureWcagContrast(info, bg);
    const QColor cKey       = ensureWcagContrast(accent, bg);
    const QColor cIntrinsic = ensureWcagContrast(shiftHue(info, 65), bg);
    const QColor cString    = ensureWcagContrast(success, bg);
    const QColor cEscape    = ensureWcagContrast(error, bg);
    const QColor cNumber    = ensureWcagContrast(warning, bg);
    const QColor cDirective = ensureWcagContrast(error, bg);
    const QColor cComment   = ensureWcagContrast(muted, bg, 4.55);
    const QColor cOp        = ensureWcagContrast(shiftHue(warning, -25), bg);
    const QColor cPath      = ensureWcagContrast(info, bg);

    SyntaxTokenPalette out;
    out.keyword   = makeFmt(cKeyword, QFont::Bold);
    out.type      = makeFmt(cType, QFont::Bold);
    out.key       = makeFmt(cKey, QFont::Bold);
    out.intrinsic = makeFmt(cIntrinsic, QFont::Bold);
    out.string    = makeFmt(cString);
    out.escape    = makeFmt(cEscape, QFont::Bold);
    out.number    = makeFmt(cNumber);
    out.directive = makeFmt(cDirective, QFont::Bold);
    out.comment   = makeFmt(cComment, QFont::Normal, true);
    out.op        = makeFmt(cOp, QFont::Bold);
    out.path      = makeFmt(cPath, QFont::Normal, false, true);
    return out;
}

QVector<SyntaxHighlightRule> buildFortranSyntaxRules(const SyntaxTokenPalette& pal) {
    QVector<SyntaxHighlightRule> rules;
    const auto ci = QRegularExpression::CaseInsensitiveOption;

    // Fortran types and kind/attribute specifiers.
    rules.append({QRegularExpression(QStringLiteral(
        "\\b(?:integer|real|double\\s+precision|complex|logical|character|type|class|"
        "dimension|parameter|intent|in|out|inout|allocatable|pointer|target|optional|"
        "save|value|contiguous|pure|elemental|recursive|bind|kind|len)\\b"), ci), pal.type});

    // Fortran control-flow and program-unit keywords.
    rules.append({QRegularExpression(QStringLiteral(
        "\\b(?:program|module|submodule|subroutine|function|end|implicit|none|use|only|"
        "contains|interface|procedure|allocate|deallocate|nullify|do|concurrent|while|"
        "if|then|else|elseif|endif|select|case|default|where|elsewhere|forall|cycle|exit|"
        "return|stop|error\\s+stop|call|print|read|write|open|close|inquire|format|data|"
        "common|equivalence|namelist|associate|block|critical|sync|all|images|public|private|protected)\\b"), ci),
        pal.keyword});

    // MPI + common Fortran intrinsic procedures.
    rules.append({QRegularExpression(QStringLiteral(
        "\\b(?:mpi_[a-z0-9_]+|omp_[a-z0-9_]+|size|shape|lbound|ubound|allocated|associated|"
        "present|kind|selected_real_kind|selected_int_kind|abs|min|max|minval|maxval|sum|"
        "product|dot_product|matmul|transpose|reshape|pack|unpack|merge|any|all|count|"
        "sqrt|exp|log|sin|cos|tan|mod|modulo|floor|ceiling|nint|real|int|dble|cmplx|trim|len_trim|adjustl|adjustr)\\b"), ci),
        pal.intrinsic});

    // Fortran dot-delimited logical/relational operators and double-char relational operators.
    rules.append({QRegularExpression(QStringLiteral(
        "\\.(?:true|false|and|or|not|eqv|neqv|eq|ne|lt|le|gt|ge)\\.|==|/=|<=|>=|=>|::"), ci), pal.op});

    // Fortran numeric literals including d/e exponents and `_kind` suffixes (e.g., 1.0d-8, 42_int64, 3.14_wp).
    rules.append({QRegularExpression(QStringLiteral(
        "\\b(?:\\d+\\.\\d*(?:[deDE][+-]?\\d+)?|\\d+(?:[deDE][+-]?\\d+)|\\.\\d+(?:[deDE][+-]?\\d+)?|\\d+)(?:_[A-Za-z0-9_]+)?\\b")),
        pal.number});

    // Fortran single- and double-quoted string literals.
    rules.append({QRegularExpression(QStringLiteral("\"(?:\"\"|[^\"])*\"")), pal.string});
    rules.append({QRegularExpression(QStringLiteral("'(?:''|[^'])*'")), pal.string});
    return rules;
}

QVector<SyntaxHighlightRule> buildNixSyntaxRules(const SyntaxTokenPalette& pal) {
    QVector<SyntaxHighlightRule> rules;

    // Nix keywords.
    rules.append({QRegularExpression(QStringLiteral(
        "\\b(?:let|in|with|inherit|rec|if|then|else|assert|or)\\b")), pal.keyword});

    // Nix builtins, constants, and nixpkgs/stdenv staples.
    rules.append({QRegularExpression(QStringLiteral(
        "\\b(?:true|false|null|builtins|import|derivation|fetchFromGitHub|fetchurl|fetchgit|"
        "mkDerivation|mkShell|stdenv|lib|pkgs|callPackage|overrideAttrs|throw|abort|toString|baseNameOf|dirOf)\\b")),
        pal.intrinsic});

    // Attribute path segments (e.g. pkgs.meson, inputs.nixpkgs.url) and parameter keys.
    rules.append({QRegularExpression(QStringLiteral("\\b[A-Za-z_][A-Za-z0-9_-]*(?=\\s*(?:=|\\.))")), pal.key});

    // Nix relative/absolute paths, <nixpkgs> search paths, and URLs.
    rules.append({QRegularExpression(QStringLiteral("(?:\\.{1,2}/[A-Za-z0-9._+/~-]*|<[A-Za-z0-9._+/~-]+>|https?://[^\\s;\"'\\)]+)")),
        pal.path});

    // Numeric literals.
    rules.append({QRegularExpression(QStringLiteral("\\b[+-]?\\d+(?:\\.\\d+)?(?:[eE][+-]?\\d+)?\\b")), pal.number});
    return rules;
}

void highlightFortranSyntaxBlock(const QString& text,
                                 bool fixedForm,
                                 const QVector<SyntaxHighlightRule>& rules,
                                 const SyntaxTokenPalette& pal,
                                 const SyntaxFormatFn& setFormat) {
    // Fixed-form (.f/.for/.f77): column-1 'C', 'c', '*', or '!' starts a full-line comment (unless !$omp/!$acc).
    if (fixedForm && !text.isEmpty()) {
        const QChar c0 = text.at(0);
        if (c0 == QLatin1Char('C') || c0 == QLatin1Char('c') || c0 == QLatin1Char('*')) {
            if (text.size() >= 2 && text.at(1) == QLatin1Char('$')) {
                setFormat(0, text.size(), pal.directive);
            } else {
                setFormat(0, text.size(), pal.comment);
            }
            return;
        }
    }

    for (const SyntaxHighlightRule& rule : rules) {
        auto it = rule.pattern.globalMatch(text);
        while (it.hasNext()) {
            const auto m = it.next();
            setFormat(m.capturedStart(), m.capturedLength(), rule.format);
        }
    }

    // Quote-aware scan for `!$omp` / `!$acc` directives vs. `!` free-form comments.
    QChar quote;
    for (int i = 0; i < text.size(); ++i) {
        const QChar ch = text.at(i);
        if (!quote.isNull()) {
            if (ch == quote) {
                if (i + 1 < text.size() && text.at(i + 1) == quote) ++i;
                else quote = QChar();
            }
            continue;
        }
        if (ch == QLatin1Char('\'') || ch == QLatin1Char('"')) {
            quote = ch;
            continue;
        }
        if (ch == QLatin1Char('!')) {
            const bool isDirective = (i + 1 < text.size() && text.at(i + 1) == QLatin1Char('$'));
            setFormat(i, text.size() - i, isDirective ? pal.directive : pal.comment);
            break;
        }
    }
}

int highlightNixSyntaxBlock(const QString& text,
                            int prevSubState,
                            const QVector<SyntaxHighlightRule>& rules,
                            const SyntaxTokenPalette& pal,
                            const SyntaxFormatFn& setFormat) {
    for (const SyntaxHighlightRule& rule : rules) {
        auto it = rule.pattern.globalMatch(text);
        while (it.hasNext()) {
            const auto m = it.next();
            setFormat(m.capturedStart(), m.capturedLength(), rule.format);
        }
    }

    int state = prevSubState;  // 0 = normal, 1 = /* ... */, 2 = '' ... ''
    const int n = text.size();
    int i = 0;
    while (i < n) {
        if (state == 1) {
            const int end = text.indexOf(QStringLiteral("*/"), i);
            if (end < 0) {
                setFormat(i, n - i, pal.comment);
                return 1;
            }
            setFormat(i, end - i + 2, pal.comment);
            i = end + 2;
            state = 0;
            continue;
        }
        if (state == 2) {
            int j = i;
            int closePos = -1;
            while (j + 1 < n) {
                if (text.at(j) == QLatin1Char('\'') && text.at(j + 1) == QLatin1Char('\'')) {
                    // `'''` or `''$` are escapes inside Nix indented strings.
                    if (j + 2 < n && (text.at(j + 2) == QLatin1Char('\'') || text.at(j + 2) == QLatin1Char('$'))) {
                        j += 3;
                        continue;
                    }
                    closePos = j;
                    break;
                }
                ++j;
            }
            if (closePos < 0) {
                setFormat(i, n - i, pal.string);
                highlightInterpolationsInRange(text, i, n, pal.escape, setFormat);
                return 2;
            }
            setFormat(i, closePos - i + 2, pal.string);
            highlightInterpolationsInRange(text, i, closePos, pal.escape, setFormat);
            i = closePos + 2;
            state = 0;
            continue;
        }

        const QChar ch = text.at(i);
        const QChar next = (i + 1 < n) ? text.at(i + 1) : QChar();
        if (ch == QLatin1Char('#')) {
            setFormat(i, n - i, pal.comment);
            break;
        }
        if (ch == QLatin1Char('/') && next == QLatin1Char('*')) {
            state = 1;
            const int start = i;
            const int end = text.indexOf(QStringLiteral("*/"), i + 2);
            if (end < 0) {
                setFormat(start, n - start, pal.comment);
                return 1;
            }
            setFormat(start, end - start + 2, pal.comment);
            i = end + 2;
            state = 0;
            continue;
        }
        if (ch == QLatin1Char('\'') && next == QLatin1Char('\'')) {
            const int start = i;
            i += 2;
            state = 2;
            setFormat(start, 2, pal.string);
            continue;
        }
        if (ch == QLatin1Char('"')) {
            const int start = i;
            ++i;
            bool esc = false;
            while (i < n) {
                const QChar sc = text.at(i);
                if (esc) { esc = false; ++i; continue; }
                if (sc == QLatin1Char('\\')) { esc = true; ++i; continue; }
                if (sc == QLatin1Char('"')) { ++i; break; }
                ++i;
            }
            setFormat(start, i - start, pal.string);
            highlightInterpolationsInRange(text, start + 1, std::max(start + 1, i - 1), pal.escape, setFormat);
            continue;
        }
        ++i;
    }
    return state;
}

int highlightJsonSyntaxBlock(const QString& text,
                             int prevSubState,
                             bool allowComments,
                             const SyntaxTokenPalette& pal,
                             const SyntaxFormatFn& setFormat) {
    static const QRegularExpression kJsonConst(QStringLiteral("\\b(?:true|false|null)\\b"));
    static const QRegularExpression kJsonNum(QStringLiteral("(?<![A-Za-z0-9_])-?(?:0|[1-9]\\d*)(?:\\.\\d+)?(?:[eE][+-]?\\d+)?\\b"));
    static const QRegularExpression kJsonPunct(QStringLiteral("[\\{\\}\\[\\]:,]"));

    for (auto it = kJsonPunct.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        setFormat(m.capturedStart(), m.capturedLength(), pal.op);
    }
    for (auto it = kJsonConst.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        setFormat(m.capturedStart(), m.capturedLength(), pal.keyword);
    }
    for (auto it = kJsonNum.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        setFormat(m.capturedStart(), m.capturedLength(), pal.number);
    }

    int state = allowComments ? prevSubState : 0;
    const int n = text.size();
    int i = 0;
    while (i < n) {
        if (state == 1) {
            const int end = text.indexOf(QStringLiteral("*/"), i);
            if (end < 0) {
                setFormat(i, n - i, pal.comment);
                return 1;
            }
            setFormat(i, end - i + 2, pal.comment);
            i = end + 2;
            state = 0;
            continue;
        }

        const QChar ch = text.at(i);
        const QChar next = (i + 1 < n) ? text.at(i + 1) : QChar();
        if (allowComments && ch == QLatin1Char('/') && next == QLatin1Char('/')) {
            setFormat(i, n - i, pal.comment);
            break;
        }
        if (allowComments && ch == QLatin1Char('/') && next == QLatin1Char('*')) {
            const int start = i;
            const int end = text.indexOf(QStringLiteral("*/"), i + 2);
            if (end < 0) {
                setFormat(start, n - start, pal.comment);
                return 1;
            }
            setFormat(start, end - start + 2, pal.comment);
            i = end + 2;
            continue;
        }
        if (ch == QLatin1Char('"')) {
            const int start = i;
            ++i;
            bool esc = false;
            while (i < n) {
                const QChar sc = text.at(i);
                if (esc) { esc = false; ++i; continue; }
                if (sc == QLatin1Char('\\')) { esc = true; ++i; continue; }
                if (sc == QLatin1Char('"')) { ++i; break; }
                ++i;
            }
            const int end = i;
            int look = end;
            while (look < n && text.at(look).isSpace()) ++look;
            const bool isKey = (look < n && text.at(look) == QLatin1Char(':'));
            setFormat(start, end - start, isKey ? pal.key : pal.string);
            if (!isKey) {
                for (int k = start + 1; k + 1 < end; ++k) {
                    if (text.at(k) == QLatin1Char('\\')) {
                        const int escLen = (text.at(k + 1) == QLatin1Char('u') && k + 6 <= end) ? 6 : 2;
                        setFormat(k, std::min(escLen, end - k), pal.escape);
                        k += escLen - 1;
                    }
                }
            }
            continue;
        }
        ++i;
    }
    return state;
}

QVector<SyntaxHighlightRule> buildLuaSyntaxRules(const SyntaxTokenPalette& pal) {
    QVector<SyntaxHighlightRule> rules;
    rules.append({QRegularExpression(QStringLiteral(
        "\\b(?:and|break|do|else|elseif|end|false|for|function|goto|if|in|local|nil|not|or|repeat|return|then|true|until|while)\\b")),
                  pal.keyword});
    rules.append({QRegularExpression(QStringLiteral(
        "\\b(?:gl|require|pcall|xpcall|pairs|ipairs|tostring|tonumber|type|select|unpack|error|assert|string|table|math|os|io|package)\\b")),
                  pal.intrinsic});
    rules.append({QRegularExpression(QStringLiteral("\\b(?:0[xX][0-9A-Fa-f]+|\\d+(?:\\.\\d+)?(?:[eE][+-]?\\d+)?)\\b")),
                  pal.number});
    rules.append({QRegularExpression(QStringLiteral("\"(?:\\\\.|[^\"\\\\])*\"")), pal.string});
    rules.append({QRegularExpression(QStringLiteral("'(?:\\\\.|[^'\\\\])*'")), pal.string});
    rules.append({QRegularExpression(QStringLiteral("--(?!\\[\\[)[^\\n]*")), pal.comment});
    return rules;
}

int highlightLuaSyntaxBlock(const QString& text,
                            int prevSubState,
                            const QVector<SyntaxHighlightRule>& rules,
                            const SyntaxTokenPalette& pal,
                            const SyntaxFormatFn& setFormat) {
    for (const auto& r : rules) {
        auto it = r.pattern.globalMatch(text);
        while (it.hasNext()) {
            const auto m = it.next();
            setFormat(m.capturedStart(), m.capturedLength(), r.format);
        }
    }
    int state = (prevSubState == 1) ? 1 : 0;
    int pos = 0;
    if (state == 1) {
        const int closeIdx = text.indexOf(QStringLiteral("]]"), 0);
        if (closeIdx < 0) {
            setFormat(0, text.length(), pal.comment);
            return 1;
        }
        setFormat(0, closeIdx + 2, pal.comment);
        pos = closeIdx + 2;
        state = 0;
    }
    while (pos < text.length()) {
        const int openIdx = text.indexOf(QStringLiteral("--[["), pos);
        if (openIdx < 0) break;
        const int closeIdx = text.indexOf(QStringLiteral("]]"), openIdx + 4);
        if (closeIdx < 0) {
            setFormat(openIdx, text.length() - openIdx, pal.comment);
            return 1;
        }
        setFormat(openIdx, closeIdx - openIdx + 2, pal.comment);
        pos = closeIdx + 2;
    }
    return state;
}

}  // namespace gridlock::ui
