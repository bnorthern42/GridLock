/**
 * @file ThemeImporterParsers.cpp
 * @brief Base16 YAML, Vim colorscheme, and Emacs theme format parsers for `ThemeImporter`.
 */

#include "ThemeImporter.hpp"

#include <algorithm>

#include <QHash>
#include <QRegularExpression>
#include <QSet>

namespace gridlock::core::managers {

namespace theme_importer_detail {
QString normalizeHexColor(QString raw);
QString cleanDisplayName(QString name, const QString& fallbackName);
void finalizeThemePalette(ImportedTheme& theme, QString canvas, QString header, QString border,
                          QString accent, QString text, QStringList& warnings);
}  // namespace theme_importer_detail

namespace {

QString stripElispComments(const QString& content) {
    QString out;
    out.reserve(content.size());
    bool inString = false;
    bool escaped = false;
    bool inComment = false;
    for (QChar ch : content) {
        if (inComment) {
            if (ch == QLatin1Char('\n')) {
                inComment = false;
                out.append(ch);
            }
            continue;
        }
        if (inString) {
            out.append(ch);
            if (escaped) {
                escaped = false;
            } else if (ch == QLatin1Char('\\')) {
                escaped = true;
            } else if (ch == QLatin1Char('"')) {
                inString = false;
            }
            continue;
        }
        if (ch == QLatin1Char('"')) {
            inString = true;
            out.append(ch);
        } else if (ch == QLatin1Char(';')) {
            inComment = true;
        } else {
            out.append(ch);
        }
    }
    return out;
}

}  // namespace

ThemeImportResult ThemeImporter::parseBase16Yaml(const QString& content,
                                                 const QString& fallbackName) {
    ThemeImportResult res;
    if (content.trimmed().isEmpty()) {
        res.error = QStringLiteral("Base16 YAML file is empty.");
        return res;
    }

    QString schemeName;
    QString author;
    QHash<QString, QString> bases;
    static const QRegularExpression kYamlLine(
        QStringLiteral("^\\s*([A-Za-z0-9_-]+)\\s*:\\s*(.+?)\\s*$"));
    static const QRegularExpression kBaseKey(QStringLiteral("^base0[0-9a-f]$"));

    const QStringList lines = content.split(QLatin1Char('\n'));
    for (QString line : lines) {
        if (line.trimmed().isEmpty() || line.trimmed().startsWith(QLatin1Char('#'))) continue;
        const auto m = kYamlLine.match(line);
        if (!m.hasMatch()) continue;
        const QString key = m.captured(1).trimmed().toLower();
        QString val = m.captured(2).trimmed();

        // Strip trailing inline YAML comment outside quotes.
        if (val.startsWith(QLatin1Char('"')) || val.startsWith(QLatin1Char('\''))) {
            const QChar quote = val[0];
            const qsizetype endQ = val.indexOf(quote, 1);
            if (endQ > 0) val = val.mid(1, endQ - 1).trimmed();
        } else {
            const qsizetype hashPos = val.indexOf(QStringLiteral(" #"));
            if (hashPos >= 0) val = val.left(hashPos).trimmed();
        }

        if (key == QLatin1String("scheme") || key == QLatin1String("name")) {
            schemeName = val;
        } else if (key == QLatin1String("author")) {
            author = val;
        } else if (kBaseKey.match(key).hasMatch()) {
            const QString hex = theme_importer_detail::normalizeHexColor(val);
            if (!hex.isEmpty()) {
                bases.insert(key, hex);
            } else {
                res.warnings.append(
                    QStringLiteral("Ignored invalid hex color for %1: %2").arg(key, val));
            }
        }
    }

    if (!bases.contains(QStringLiteral("base00")) && !bases.contains(QStringLiteral("base05"))) {
        res.error = QStringLiteral(
            "Base16 YAML must define at least base00 (background) or base05 (foreground).");
        return res;
    }

    res.theme.displayName = theme_importer_detail::cleanDisplayName(schemeName, fallbackName);
    res.theme.id = slugifyThemeId(res.theme.displayName);
    res.theme.author = author;
    res.theme.sourceFormat = QStringLiteral("base16");
    res.theme.selectionBgHex = bases.value(QStringLiteral("base02"));
    res.theme.errorHex = bases.value(QStringLiteral("base08"));

    res.theme.syntax.comment = bases.value(QStringLiteral("base03"));
    res.theme.syntax.keyword = bases.value(QStringLiteral("base0e"));
    res.theme.syntax.type = bases.value(QStringLiteral("base0a"));
    res.theme.syntax.function = bases.value(QStringLiteral("base0d"));
    res.theme.syntax.stringLit = bases.value(QStringLiteral("base0b"));
    res.theme.syntax.number = bases.value(QStringLiteral("base09"));
    res.theme.syntax.preprocessor = bases.value(QStringLiteral("base0c"));
    res.theme.syntax.reg = bases.value(QStringLiteral("base08"));
    res.theme.syntax.op = bases.value(QStringLiteral("base05"));

    QString accent = bases.value(QStringLiteral("base0d"));
    if (accent.isEmpty()) accent = bases.value(QStringLiteral("base0e"));
    if (accent.isEmpty()) accent = bases.value(QStringLiteral("base0c"));

    theme_importer_detail::finalizeThemePalette(res.theme, bases.value(QStringLiteral("base00")),
                                                bases.value(QStringLiteral("base01")),
                                                bases.value(QStringLiteral("base02")), accent,
                                                bases.value(QStringLiteral("base05")), res.warnings);
    res.ok = true;
    return res;
}

ThemeImportResult ThemeImporter::parseVimColorScheme(const QString& content,
                                                     const QString& fallbackName) {
    ThemeImportResult res;
    if (content.trimmed().isEmpty()) {
        res.error = QStringLiteral("Vim colorscheme file is empty.");
        return res;
    }

    QString schemeName;
    static const QRegularExpression kColorsName(
        QStringLiteral("g:colors_name\\s*=\\s*['\"]([^'\"]+)['\"]"));
    if (const auto nm = kColorsName.match(content); nm.hasMatch()) {
        schemeName = nm.captured(1).trimmed();
    }

    // Join Vim line continuations (`\n   \`).
    QString normalized = content;
    normalized.replace(QRegularExpression(QStringLiteral("\\r?\\n\\s*\\\\")), QStringLiteral(" "));

    static const QRegularExpression kHiCmd(
        QStringLiteral("^\\s*(?:hi|highlight)!?\\s+([A-Za-z0-9_@.-]+)\\s+(.+)$"));
    static const QRegularExpression kGuiFg(QStringLiteral("\\bguifg=([^\\s]+)"));
    static const QRegularExpression kGuiBg(QStringLiteral("\\bguibg=([^\\s]+)"));

    QString canvas, header, border, accent, text;
    QString fallbackHeader, fallbackAccent;
    QSet<QString> unmappedSet;
    int validColorCount = 0;

    const QStringList lines = normalized.split(QLatin1Char('\n'));
    for (const QString& rawLine : lines) {
        const QString line = rawLine.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('"'))) continue;
        const auto m = kHiCmd.match(line);
        if (!m.hasMatch()) continue;

        const QString group = m.captured(1).trimmed();
        const QString groupLower = group.toLower();
        if (groupLower == QLatin1String("link") || groupLower == QLatin1String("clear") ||
            groupLower == QLatin1String("default")) {
            continue;
        }

        const QString attrs = m.captured(2);
        const auto fgMatch = kGuiFg.match(attrs);
        const auto bgMatch = kGuiBg.match(attrs);
        const QString fg = fgMatch.hasMatch()
                               ? theme_importer_detail::normalizeHexColor(fgMatch.captured(1))
                               : QString();
        const QString bg = bgMatch.hasMatch()
                               ? theme_importer_detail::normalizeHexColor(bgMatch.captured(1))
                               : QString();
        if (fg.isEmpty() && bg.isEmpty()) continue;
        ++validColorCount;

        auto setSyn = [](QString& dst, const QString& val, bool prefer) {
            if (!val.isEmpty() && (prefer || dst.isEmpty())) dst = val;
        };
        if (groupLower == QLatin1String("normal")) {
            if (!bg.isEmpty()) canvas = bg;
            if (!fg.isEmpty()) text = fg;
        } else if (groupLower == QLatin1String("comment")) {
            setSyn(res.theme.syntax.comment, fg, true);
        } else if (groupLower == QLatin1String("keyword") || groupLower == QLatin1String("statement") ||
                   groupLower == QLatin1String("conditional") || groupLower == QLatin1String("repeat")) {
            setSyn(res.theme.syntax.keyword, fg, groupLower == QLatin1String("keyword"));
        } else if (groupLower == QLatin1String("type") || groupLower == QLatin1String("storageclass") ||
                   groupLower == QLatin1String("structure")) {
            setSyn(res.theme.syntax.type, fg, groupLower == QLatin1String("type"));
        } else if (groupLower == QLatin1String("string") || groupLower == QLatin1String("character")) {
            setSyn(res.theme.syntax.stringLit, fg, groupLower == QLatin1String("string"));
        } else if (groupLower == QLatin1String("number") || groupLower == QLatin1String("float") ||
                   groupLower == QLatin1String("constant") || groupLower == QLatin1String("boolean")) {
            setSyn(res.theme.syntax.number, fg, groupLower == QLatin1String("number"));
        } else if (groupLower == QLatin1String("function")) {
            setSyn(res.theme.syntax.function, fg, true);
            setSyn(accent, fg, false);
        } else if (groupLower == QLatin1String("identifier")) {
            setSyn(res.theme.syntax.reg, fg, false);
            setSyn(fallbackAccent, fg, false);
        } else if (groupLower == QLatin1String("preproc") || groupLower == QLatin1String("include") ||
                   groupLower == QLatin1String("define") || groupLower == QLatin1String("macro")) {
            setSyn(res.theme.syntax.preprocessor, fg, groupLower == QLatin1String("preproc"));
        } else if (groupLower == QLatin1String("statusline")) {
            setSyn(header, bg, true);
            setSyn(fallbackAccent, fg, false);
        } else if (groupLower == QLatin1String("pmenu") || groupLower == QLatin1String("linenr")) {
            setSyn(fallbackHeader, bg, false);
            if (groupLower == QLatin1String("linenr")) setSyn(res.theme.syntax.comment, fg, false);
        } else if (groupLower == QLatin1String("cursorline")) {
            setSyn(border, bg, false);
            setSyn(fallbackHeader, bg, false);
        } else if (groupLower == QLatin1String("visual")) {
            setSyn(res.theme.selectionBgHex, bg, true);
        } else if (groupLower == QLatin1String("search")) {
            setSyn(fallbackAccent, !bg.isEmpty() ? bg : fg, false);
        } else if (groupLower == QLatin1String("errormsg") || groupLower == QLatin1String("error")) {
            setSyn(res.theme.errorHex, !fg.isEmpty() ? fg : bg, true);
            setSyn(res.theme.syntax.reg, res.theme.errorHex, false);
        } else {
            unmappedSet.insert(group);
        }
    }

    if (validColorCount == 0 || (canvas.isEmpty() && text.isEmpty() && validColorCount < 2)) {
        res.error = QStringLiteral(
            "No usable Vim highlight guifg/guibg color definitions were found.");
        return res;
    }

    if (header.isEmpty()) header = fallbackHeader;
    if (accent.isEmpty()) accent = fallbackAccent;
    if (!text.isEmpty() && res.theme.syntax.op.isEmpty()) res.theme.syntax.op = text;

    res.unmappedGroups = unmappedSet.values();
    std::sort(res.unmappedGroups.begin(), res.unmappedGroups.end());

    res.theme.displayName = theme_importer_detail::cleanDisplayName(schemeName, fallbackName);
    res.theme.id = slugifyThemeId(res.theme.displayName);
    res.theme.sourceFormat = QStringLiteral("vim");
    theme_importer_detail::finalizeThemePalette(res.theme, canvas, header, border, accent, text,
                                                res.warnings);
    res.ok = true;
    return res;
}

ThemeImportResult ThemeImporter::parseEmacsTheme(const QString& content,
                                                 const QString& fallbackName) {
    ThemeImportResult res;
    if (content.trimmed().isEmpty()) {
        res.error = QStringLiteral("Emacs theme file is empty.");
        return res;
    }

    const QString stripped = stripElispComments(content);

    QString schemeName;
    static const QRegularExpression kDefTheme(
        QStringLiteral("\\(deftheme\\s+([A-Za-z0-9_+.-]+)"));
    if (const auto dm = kDefTheme.match(stripped); dm.hasMatch()) {
        schemeName = dm.captured(1).trimmed();
    }

    // Collect simple `(var "#rrggbb")` bindings from `(let ...)` / `(let* ...)`.
    QHash<QString, QString> letVars;
    static const QRegularExpression kLetBinding(
        QStringLiteral("\\(\\s*([A-Za-z0-9_+.-]+)\\s+\"(#[0-9A-Fa-f]{3,6})\"\\s*\\)"));
    auto letIt = kLetBinding.globalMatch(stripped);
    while (letIt.hasNext()) {
        const auto m = letIt.next();
        const QString hex = theme_importer_detail::normalizeHexColor(m.captured(2));
        if (!hex.isEmpty()) {
            letVars.insert(m.captured(1).trimmed(), hex);
        }
    }

    auto resolveElispColor = [&](QString token) -> QString {
        token = token.trimmed();
        while (token.startsWith(QLatin1Char(',')) || token.startsWith(QLatin1Char('\''))) {
            token.remove(0, 1);
            token = token.trimmed();
        }
        if (token.startsWith(QLatin1Char('"'))) {
            return theme_importer_detail::normalizeHexColor(token);
        }
        if (const auto it = letVars.constFind(token); it != letVars.constEnd()) {
            return it.value();
        }
        return theme_importer_detail::normalizeHexColor(token);
    };

    // Locate `custom-theme-set-faces` region if present, else scan full stripped text.
    const qsizetype facesPos = stripped.indexOf(QStringLiteral("custom-theme-set-faces"));
    const QString faceRegion = (facesPos >= 0) ? stripped.mid(facesPos) : stripped;

    // Extract face specifications with balanced parentheses so all Emacs display specs
    // (`((t (:foreground ...)))`, `((,class (:foreground ...)))`, `((t :foreground ...))`,
    // and nested `(((class color) ...) (:foreground ...))`) are parsed cleanly.
    static const QRegularExpression kFaceHead(
        QStringLiteral("['`]?\\(\\s*([A-Za-z0-9_+.-]+)\\s+\\("));
    static const QRegularExpression kFgProp(
        QStringLiteral(":foreground\\s+(\"[^\"]+\"|[,']?[A-Za-z0-9_+.#-]+)"));
    static const QRegularExpression kBgProp(
        QStringLiteral(":background\\s+(\"[^\"]+\"|[,']?[A-Za-z0-9_+.#-]+)"));

    QString canvas, header, border, accent, text;
    QString fallbackHeader, fallbackAccent;
    QSet<QString> unmappedSet;
    int validColorCount = 0;

    qsizetype pos = 0;
    while (pos < faceRegion.size()) {
        const auto fm = kFaceHead.match(faceRegion, pos);
        if (!fm.hasMatch()) break;
        const QString face = fm.captured(1).trimmed();
        const QString faceLower = face.toLower();
        // Skip enclosing Lisp forms rather than face names.
        if (faceLower == QLatin1String("custom-theme-set-faces") ||
            faceLower == QLatin1String("let") || faceLower == QLatin1String("let*") ||
            faceLower == QLatin1String("deftheme") || faceLower == QLatin1String("class")) {
            pos = fm.capturedEnd(1);
            continue;
        }

        // Walk balanced parentheses from the opening `(` of `(face-name ...)`
        qsizetype openIdx = faceRegion.indexOf(QLatin1Char('('), fm.capturedStart());
        int depth = 0;
        bool inStr = false;
        bool esc = false;
        qsizetype endIdx = openIdx;
        for (qsizetype i = openIdx; i < faceRegion.size(); ++i) {
            const QChar ch = faceRegion[i];
            if (inStr) {
                if (esc) esc = false;
                else if (ch == QLatin1Char('\\')) esc = true;
                else if (ch == QLatin1Char('"')) inStr = false;
                continue;
            }
            if (ch == QLatin1Char('"')) inStr = true;
            else if (ch == QLatin1Char('(')) ++depth;
            else if (ch == QLatin1Char(')')) {
                --depth;
                if (depth == 0) {
                    endIdx = i;
                    break;
                }
            }
        }
        if (endIdx <= openIdx) {
            pos = fm.capturedEnd();
            continue;
        }
        const QString props = faceRegion.mid(fm.capturedEnd() - 1, endIdx - (fm.capturedEnd() - 1) + 1);
        pos = endIdx + 1;

        const auto fgMatch = kFgProp.match(props);
        const auto bgMatch = kBgProp.match(props);
        const QString fg = fgMatch.hasMatch() ? resolveElispColor(fgMatch.captured(1)) : QString();
        const QString bg = bgMatch.hasMatch() ? resolveElispColor(bgMatch.captured(1)) : QString();
        if (fg.isEmpty() && bg.isEmpty()) continue;
        ++validColorCount;

        if (faceLower == QLatin1String("default")) {
            if (!bg.isEmpty()) canvas = bg;
            if (!fg.isEmpty()) text = fg;
        } else if (faceLower == QLatin1String("font-lock-comment-face")) {
            if (!fg.isEmpty()) res.theme.syntax.comment = fg;
        } else if (faceLower == QLatin1String("font-lock-keyword-face")) {
            if (!fg.isEmpty()) res.theme.syntax.keyword = fg;
        } else if (faceLower == QLatin1String("font-lock-type-face")) {
            if (!fg.isEmpty()) res.theme.syntax.type = fg;
        } else if (faceLower == QLatin1String("font-lock-string-face")) {
            if (!fg.isEmpty()) res.theme.syntax.stringLit = fg;
        } else if (faceLower == QLatin1String("font-lock-constant-face")) {
            if (!fg.isEmpty()) res.theme.syntax.number = fg;
        } else if (faceLower == QLatin1String("font-lock-function-name-face")) {
            if (!fg.isEmpty()) {
                res.theme.syntax.function = fg;
                if (accent.isEmpty()) accent = fg;
            }
        } else if (faceLower == QLatin1String("font-lock-variable-name-face")) {
            if (!fg.isEmpty()) {
                res.theme.syntax.reg = fg;
                if (fallbackAccent.isEmpty()) fallbackAccent = fg;
            }
        } else if (faceLower == QLatin1String("font-lock-preprocessor-face") ||
                   faceLower == QLatin1String("font-lock-builtin-face")) {
            if (!fg.isEmpty() && (faceLower == QLatin1String("font-lock-preprocessor-face") ||
                                  res.theme.syntax.preprocessor.isEmpty())) {
                res.theme.syntax.preprocessor = fg;
            }
        } else if (faceLower == QLatin1String("font-lock-warning-face") ||
                   faceLower == QLatin1String("error")) {
            if (!fg.isEmpty()) res.theme.errorHex = fg;
        } else if (faceLower == QLatin1String("region")) {
            if (!bg.isEmpty()) res.theme.selectionBgHex = bg;
        } else if (faceLower == QLatin1String("highlight") ||
                   faceLower == QLatin1String("hl-line")) {
            if (!bg.isEmpty()) {
                if (border.isEmpty()) border = bg;
                if (fallbackHeader.isEmpty()) fallbackHeader = bg;
            }
        } else if (faceLower == QLatin1String("line-number")) {
            if (!bg.isEmpty() && fallbackHeader.isEmpty()) fallbackHeader = bg;
            if (!fg.isEmpty() && res.theme.syntax.comment.isEmpty()) {
                res.theme.syntax.comment = fg;
            }
        } else if (faceLower == QLatin1String("mode-line")) {
            if (!bg.isEmpty()) header = bg;
            if (!fg.isEmpty() && fallbackAccent.isEmpty()) fallbackAccent = fg;
        } else {
            unmappedSet.insert(face);
        }
    }

    if (validColorCount == 0 || (canvas.isEmpty() && text.isEmpty() && validColorCount < 2)) {
        res.error = QStringLiteral(
            "No usable Emacs custom-theme-set-faces color definitions were found.");
        return res;
    }

    if (header.isEmpty()) header = fallbackHeader;
    if (accent.isEmpty()) accent = fallbackAccent;
    if (!text.isEmpty() && res.theme.syntax.op.isEmpty()) res.theme.syntax.op = text;

    res.unmappedGroups = unmappedSet.values();
    std::sort(res.unmappedGroups.begin(), res.unmappedGroups.end());

    res.theme.displayName = theme_importer_detail::cleanDisplayName(schemeName, fallbackName);
    res.theme.id = slugifyThemeId(res.theme.displayName);
    res.theme.sourceFormat = QStringLiteral("emacs");
    theme_importer_detail::finalizeThemePalette(res.theme, canvas, header, border, accent, text,
                                                res.warnings);
    res.ok = true;
    return res;
}

}  // namespace gridlock::core::managers
