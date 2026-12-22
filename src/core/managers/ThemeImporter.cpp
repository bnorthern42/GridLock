/**
 * @file ThemeImporter.cpp
 * @brief Palette finalization, format detection, file import, and global TOML persistence/caching for `ThemeImporter`.
 */

#include "ThemeImporter.hpp"

#include "ConfigManager.hpp"
#include "ThemeManager.hpp"

#include <mutex>

#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTextStream>

namespace gridlock::core::managers {

namespace {

std::mutex& cacheMutex() {
    static std::mutex m;
    return m;
}

struct ThemeDirCache {
    QString dirPath;
    bool loaded = false;
    QList<ImportedTheme> themes;
};

ThemeDirCache& dirCache() {
    static ThemeDirCache c;
    return c;
}

QString normalizeHexColor(QString raw) {
    raw = raw.trimmed();
    if (raw.size() >= 2 &&
        ((raw.startsWith(QLatin1Char('"')) && raw.endsWith(QLatin1Char('"'))) ||
         (raw.startsWith(QLatin1Char('\'')) && raw.endsWith(QLatin1Char('\''))))) {
        raw = raw.mid(1, raw.size() - 2).trimmed();
    }
    if (raw.isEmpty()) return {};
    const QString lower = raw.toLower();
    if (lower == QLatin1String("none") || lower == QLatin1String("bg") ||
        lower == QLatin1String("fg") || lower == QLatin1String("unspecified") ||
        lower == QLatin1String("nil") || lower == QLatin1String("default")) {
        return {};
    }
    static const QRegularExpression kBareHex6(QStringLiteral("^[0-9a-fA-F]{6}$"));
    static const QRegularExpression kBareHex3(QStringLiteral("^[0-9a-fA-F]{3}$"));
    if (kBareHex6.match(raw).hasMatch() || kBareHex3.match(raw).hasMatch()) {
        raw.prepend(QLatin1Char('#'));
    }
    const QColor c(raw);
    if (!c.isValid()) return {};
    return c.name(QColor::HexRgb).toLower();
}

QString ensureContrastHex(const QString& fgHex, const QString& bgAHex, const QString& bgBHex,
                          double minRatio, bool towardLight) {
    const QColor fg(fgHex);
    const QColor bgA(bgAHex);
    const QColor bgB(bgBHex);
    if (!fg.isValid() || !bgA.isValid() || !bgB.isValid()) {
        return towardLight ? QStringLiteral("#ffffff") : QStringLiteral("#16181d");
    }
    auto ok = [&](const QColor& c) noexcept {
        return ThemeManager::ThemePalette::wcagContrastRatio(c, bgA) >= minRatio &&
               ThemeManager::ThemePalette::wcagContrastRatio(c, bgB) >= minRatio;
    };
    if (ok(fg)) return fg.name(QColor::HexRgb).toLower();
    const QColor target = towardLight ? QColor(0xff, 0xff, 0xff) : QColor(0x00, 0x00, 0x00);
    for (int step = 1; step <= 32; ++step) {
        const double t = static_cast<double>(step) / 32.0;
        const QColor cand = QColor::fromRgbF(
            fg.redF() * (1.0 - t) + target.redF() * t,
            fg.greenF() * (1.0 - t) + target.greenF() * t,
            fg.blueF() * (1.0 - t) + target.blueF() * t);
        if (ok(cand)) return cand.name(QColor::HexRgb).toLower();
    }
    return target.name(QColor::HexRgb).toLower();
}

QString blendColorHex(const QColor& a, const QColor& b, double t) {
    return QColor::fromRgbF(
               a.redF() * (1.0 - t) + b.redF() * t,
               a.greenF() * (1.0 - t) + b.greenF() * t,
               a.blueF() * (1.0 - t) + b.blueF() * t)
        .name(QColor::HexRgb)
        .toLower();
}

QString cleanDisplayName(QString name, const QString& fallbackName) {
    name = name.trimmed();
    if (name.endsWith(QStringLiteral("-theme"), Qt::CaseInsensitive)) {
        name.chop(6);
    }
    if (name.isEmpty()) {
        name = fallbackName.trimmed();
        if (name.endsWith(QStringLiteral("-theme"), Qt::CaseInsensitive)) {
            name.chop(6);
        }
    }
    if (name.isEmpty()) name = QStringLiteral("Custom Theme");
    name.replace(QLatin1Char('_'), QLatin1Char(' '));
    name.replace(QLatin1Char('-'), QLatin1Char(' '));
    static const QRegularExpression kMultiSpace(QStringLiteral("\\s+"));
    name.replace(kMultiSpace, QStringLiteral(" "));
    name = name.trimmed();
    // Title-case only if the name is all lowercase.
    if (name == name.toLower()) {
        QStringList parts = name.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        for (QString& part : parts) {
            if (!part.isEmpty()) part[0] = part[0].toUpper();
        }
        name = parts.join(QLatin1Char(' '));
    }
    return name;
}

void finalizeThemePalette(ImportedTheme& theme, QString canvas, QString header, QString border,
                          QString accent, QString text, QStringList& warnings) {
    if (canvas.isEmpty()) {
        const bool textIsLight =
            !text.isEmpty() && ThemeManager::ThemePalette::wcagRelativeLuminance(QColor(text)) > 0.35;
        canvas = textIsLight ? QStringLiteral("#16181d") : QStringLiteral("#f6f8fa");
        warnings.append(QStringLiteral("No canvas background color found; derived default %1.")
                            .arg(canvas));
    }

    const QColor canvasCol(canvas);
    theme.isDark = ThemeManager::ThemePalette::wcagRelativeLuminance(canvasCol) <= 0.179;

    if (text.isEmpty()) {
        text = theme.isDark ? QStringLiteral("#d7dae0") : QStringLiteral("#1f2328");
        warnings.append(QStringLiteral("No foreground text color found; derived default %1.")
                            .arg(text));
    }

    if (header.isEmpty() || header == canvas) {
        header = theme.isDark ? blendColorHex(canvasCol, QColor(0xff, 0xff, 0xff), 0.07)
                              : blendColorHex(canvasCol, QColor(0x00, 0x00, 0x00), 0.05);
    }

    const QColor headerCol(header);
    if (border.isEmpty() || border == header || border == canvas) {
        border = theme.isDark ? blendColorHex(headerCol, QColor(0xff, 0xff, 0xff), 0.12)
                              : blendColorHex(headerCol, QColor(0x00, 0x00, 0x00), 0.12);
    }

    if (accent.isEmpty()) {
        if (!theme.syntax.function.isEmpty()) {
            accent = theme.syntax.function;
        } else if (!theme.syntax.keyword.isEmpty()) {
            accent = theme.syntax.keyword;
        } else if (!theme.syntax.preprocessor.isEmpty()) {
            accent = theme.syntax.preprocessor;
        } else {
            accent = theme.isDark ? QStringLiteral("#528bff") : QStringLiteral("#0969da");
            warnings.append(QStringLiteral("No accent color found; derived default %1.")
                                .arg(accent));
        }
    }

    const QString adjustedText = ensureContrastHex(text, canvas, header, 4.5, theme.isDark);
    if (adjustedText != text) {
        warnings.append(
            QStringLiteral("Adjusted text color from %1 to %2 to meet WCAG >= 4.5 contrast.")
                .arg(text, adjustedText));
        text = adjustedText;
    }

    theme.swatches = {canvas, header, border, accent, text};
}

QString escapeTomlString(QString s) {
    s.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    s.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    s.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
    s.replace(QLatin1Char('\r'), QString());
    return s;
}

QString unescapeTomlString(QString s) {
    s = s.trimmed();
    if (s.size() >= 2 && s.startsWith(QLatin1Char('"')) && s.endsWith(QLatin1Char('"'))) {
        s = s.mid(1, s.size() - 2);
    }
    s.replace(QStringLiteral("\\\""), QStringLiteral("\""));
    s.replace(QStringLiteral("\\\\"), QStringLiteral("\\"));
    return s;
}

std::optional<ImportedTheme> readThemeTomlFile(const QString& filePath) {
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return std::nullopt;

    ImportedTheme theme;
    QString canvas, header, border, accent, text;
    QString section;
    QTextStream in(&f);
    while (!in.atEnd()) {
        QString line = in.readLine().trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) continue;
        if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
            section = line.mid(1, line.size() - 2).trimmed().toLower();
            continue;
        }
        const qsizetype eq = line.indexOf(QLatin1Char('='));
        if (eq <= 0) continue;
        const QString key = line.left(eq).trimmed().toLower();
        const QString rawVal = line.mid(eq + 1).trimmed();

        if (section.isEmpty() || section == QLatin1String("theme")) {
            if (key == QLatin1String("id")) {
                theme.id = unescapeTomlString(rawVal).trimmed().toLower();
            } else if (key == QLatin1String("display_name")) {
                theme.displayName = unescapeTomlString(rawVal);
            } else if (key == QLatin1String("author")) {
                theme.author = unescapeTomlString(rawVal);
            } else if (key == QLatin1String("source_format")) {
                theme.sourceFormat = unescapeTomlString(rawVal).toLower();
            } else if (key == QLatin1String("is_dark")) {
                theme.isDark = (rawVal.toLower() == QLatin1String("true"));
            } else if (key == QLatin1String("selection_bg")) {
                theme.selectionBgHex = normalizeHexColor(unescapeTomlString(rawVal));
            } else if (key == QLatin1String("error")) {
                theme.errorHex = normalizeHexColor(unescapeTomlString(rawVal));
            }
        } else if (section == QLatin1String("swatches")) {
            const QString hex = normalizeHexColor(unescapeTomlString(rawVal));
            if (key == QLatin1String("canvas")) canvas = hex;
            else if (key == QLatin1String("header")) header = hex;
            else if (key == QLatin1String("border")) border = hex;
            else if (key == QLatin1String("accent")) accent = hex;
            else if (key == QLatin1String("text")) text = hex;
        } else if (section == QLatin1String("syntax")) {
            const QString hex = normalizeHexColor(unescapeTomlString(rawVal));
            if (key == QLatin1String("keyword")) theme.syntax.keyword = hex;
            else if (key == QLatin1String("type")) theme.syntax.type = hex;
            else if (key == QLatin1String("function")) theme.syntax.function = hex;
            else if (key == QLatin1String("string")) theme.syntax.stringLit = hex;
            else if (key == QLatin1String("number")) theme.syntax.number = hex;
            else if (key == QLatin1String("comment")) theme.syntax.comment = hex;
            else if (key == QLatin1String("preprocessor")) theme.syntax.preprocessor = hex;
            else if (key == QLatin1String("register")) theme.syntax.reg = hex;
            else if (key == QLatin1String("operator")) theme.syntax.op = hex;
        }
    }

    if (!ThemeImporter::isImportedThemeId(theme.id) || canvas.isEmpty() || header.isEmpty() ||
        border.isEmpty() || accent.isEmpty() || text.isEmpty()) {
        return std::nullopt;
    }
    if (theme.displayName.isEmpty()) {
        theme.displayName = cleanDisplayName(theme.id.mid(9), QStringLiteral("Custom Theme"));
    }
    theme.swatches = {canvas, header, border, accent, text};
    return theme;
}

}  // namespace

namespace theme_importer_detail {

QString normalizeHexColor(QString raw) { return managers::normalizeHexColor(std::move(raw)); }

QString cleanDisplayName(QString name, const QString& fallbackName) {
    return managers::cleanDisplayName(std::move(name), fallbackName);
}

void finalizeThemePalette(ImportedTheme& theme, QString canvas, QString header, QString border,
                          QString accent, QString text, QStringList& warnings) {
    managers::finalizeThemePalette(theme, std::move(canvas), std::move(header), std::move(border),
                                   std::move(accent), std::move(text), warnings);
}

}  // namespace theme_importer_detail

QString ThemeImporter::globalThemesDirectory() {
    return ConfigManager::configDirectory() + QStringLiteral("/themes");
}

bool ThemeImporter::isImportedThemeId(const QString& themeId) noexcept {
    return themeId.trimmed().toLower().startsWith(QLatin1String("imported_"));
}

QString ThemeImporter::slugifyThemeId(const QString& rawName) {
    QString slug;
    slug.reserve(rawName.size() + 12);
    bool prevUnderscore = false;
    for (QChar ch : rawName.trimmed().toLower()) {
        if (ch.isLetterOrNumber()) {
            slug.append(ch);
            prevUnderscore = false;
        } else if (!prevUnderscore && !slug.isEmpty()) {
            slug.append(QLatin1Char('_'));
            prevUnderscore = true;
        }
    }
    while (slug.endsWith(QLatin1Char('_'))) slug.chop(1);
    if (slug.startsWith(QLatin1String("imported_"))) {
        slug = slug.mid(9);
    }
    if (slug.isEmpty()) slug = QStringLiteral("custom_theme");
    return QStringLiteral("imported_") + slug;
}

ThemeSourceFormat ThemeImporter::detectFormat(const QString& filePath, const QString& content) {
    const QString ext = QFileInfo(filePath).suffix().toLower();
    if (ext == QLatin1String("yaml") || ext == QLatin1String("yml")) {
        return ThemeSourceFormat::Base16Yaml;
    }
    if (ext == QLatin1String("vim")) {
        return ThemeSourceFormat::VimColorScheme;
    }
    if (ext == QLatin1String("el")) {
        return ThemeSourceFormat::EmacsTheme;
    }
    if (content.contains(QStringLiteral("base00:")) && content.contains(QStringLiteral("base05:"))) {
        return ThemeSourceFormat::Base16Yaml;
    }
    if (content.contains(QStringLiteral("custom-theme-set-faces")) ||
        content.contains(QStringLiteral("(deftheme "))) {
        return ThemeSourceFormat::EmacsTheme;
    }
    if (content.contains(QStringLiteral("guifg=")) || content.contains(QStringLiteral("guibg="))) {
        return ThemeSourceFormat::VimColorScheme;
    }
    return ThemeSourceFormat::Unknown;
}

ThemeImportResult ThemeImporter::importFromFile(const QString& filePath) {
    ThemeImportResult res;
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        res.error = QStringLiteral("Could not open color scheme file: %1").arg(filePath);
        return res;
    }
    const QByteArray rawBytes = f.read(4 * 1024 * 1024);  // 4 MiB safety cap
    const QString content = QString::fromUtf8(rawBytes);
    const QString fallbackName = QFileInfo(filePath).completeBaseName();

    switch (detectFormat(filePath, content)) {
        case ThemeSourceFormat::Base16Yaml:
            res = parseBase16Yaml(content, fallbackName);
            break;
        case ThemeSourceFormat::VimColorScheme:
            res = parseVimColorScheme(content, fallbackName);
            break;
        case ThemeSourceFormat::EmacsTheme:
            res = parseEmacsTheme(content, fallbackName);
            break;
        case ThemeSourceFormat::Unknown:
            res.error = QStringLiteral(
                "Unsupported color scheme format. Supported files: Base16 YAML (*.yaml, *.yml), "
                "Vim (*.vim), and Emacs (*-theme.el).");
            return res;
    }

    if (!res.ok) return res;

    QString saveErr;
    if (!saveGlobalTheme(res.theme, &res.savedPath, &saveErr)) {
        res.ok = false;
        res.error = saveErr.isEmpty()
                        ? QStringLiteral("Failed to save imported theme globally.")
                        : saveErr;
    }
    return res;
}

bool ThemeImporter::saveGlobalTheme(const ImportedTheme& theme, QString* savedPathOut,
                                    QString* errorOut) {
    if (!isImportedThemeId(theme.id) || theme.swatches.size() < 5) {
        if (errorOut) *errorOut = QStringLiteral("Invalid imported theme definition.");
        return false;
    }

    const QString dirPath = globalThemesDirectory();
    if (!QDir().mkpath(dirPath)) {
        if (errorOut) {
            *errorOut = QStringLiteral("Could not create global themes directory: %1").arg(dirPath);
        }
        return false;
    }

    const QString filePath = dirPath + QLatin1Char('/') + theme.id + QStringLiteral(".toml");
    QSaveFile sf(filePath);
    if (!sf.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (errorOut) *errorOut = QStringLiteral("Could not write theme file: %1").arg(filePath);
        return false;
    }

    QTextStream out(&sf);
    out << "# GridLock globally imported color scheme\n";
    out << "[theme]\n";
    out << "id = \"" << escapeTomlString(theme.id) << "\"\n";
    out << "display_name = \"" << escapeTomlString(theme.displayName) << "\"\n";
    if (!theme.author.isEmpty()) {
        out << "author = \"" << escapeTomlString(theme.author) << "\"\n";
    }
    out << "source_format = \"" << escapeTomlString(theme.sourceFormat) << "\"\n";
    out << "is_dark = " << (theme.isDark ? "true" : "false") << "\n";
    if (!theme.selectionBgHex.isEmpty()) {
        out << "selection_bg = \"" << escapeTomlString(theme.selectionBgHex) << "\"\n";
    }
    if (!theme.errorHex.isEmpty()) {
        out << "error = \"" << escapeTomlString(theme.errorHex) << "\"\n";
    }
    out << "\n[swatches]\n";
    out << "canvas = \"" << escapeTomlString(theme.swatches[0]) << "\"\n";
    out << "header = \"" << escapeTomlString(theme.swatches[1]) << "\"\n";
    out << "border = \"" << escapeTomlString(theme.swatches[2]) << "\"\n";
    out << "accent = \"" << escapeTomlString(theme.swatches[3]) << "\"\n";
    out << "text = \"" << escapeTomlString(theme.swatches[4]) << "\"\n";

    if (theme.syntax.hasAny()) {
        out << "\n[syntax]\n";
        auto writeOpt = [&](const char* k, const QString& v) {
            if (!v.isEmpty()) out << k << " = \"" << escapeTomlString(v) << "\"\n";
        };
        writeOpt("keyword", theme.syntax.keyword);
        writeOpt("type", theme.syntax.type);
        writeOpt("function", theme.syntax.function);
        writeOpt("string", theme.syntax.stringLit);
        writeOpt("number", theme.syntax.number);
        writeOpt("comment", theme.syntax.comment);
        writeOpt("preprocessor", theme.syntax.preprocessor);
        writeOpt("register", theme.syntax.reg);
        writeOpt("operator", theme.syntax.op);
    }

    if (!sf.commit()) {
        if (errorOut) *errorOut = QStringLiteral("Failed to commit theme file: %1").arg(filePath);
        return false;
    }

    invalidateCache();
    if (savedPathOut) *savedPathOut = filePath;
    return true;
}

QList<ImportedTheme> ThemeImporter::loadGlobalThemes() {
    const QString dirPath = globalThemesDirectory();
    std::lock_guard<std::mutex> lock(cacheMutex());
    auto& cache = dirCache();
    if (cache.loaded && cache.dirPath == dirPath) {
        return cache.themes;
    }

    QList<ImportedTheme> loaded;
    QDir dir(dirPath);
    if (dir.exists()) {
        const QStringList files =
            dir.entryList({QStringLiteral("*.toml")}, QDir::Files, QDir::Name);
        for (const QString& fname : files) {
            if (auto t = readThemeTomlFile(dir.absoluteFilePath(fname)); t.has_value()) {
                loaded.append(std::move(*t));
            }
        }
    }

    cache.dirPath = dirPath;
    cache.loaded = true;
    cache.themes = loaded;
    return loaded;
}

std::optional<ImportedTheme> ThemeImporter::findGlobalTheme(const QString& themeId) {
    const QString id = themeId.trimmed().toLower();
    if (!isImportedThemeId(id)) return std::nullopt;
    const QList<ImportedTheme> themes = loadGlobalThemes();
    for (const auto& t : themes) {
        if (t.id == id) return t;
    }
    return std::nullopt;
}

bool ThemeImporter::removeGlobalTheme(const QString& themeId) {
    const QString id = themeId.trimmed().toLower();
    if (!isImportedThemeId(id)) return false;
    const QString filePath = globalThemesDirectory() + QLatin1Char('/') + id + QStringLiteral(".toml");
    const bool removed = QFile::remove(filePath);
    invalidateCache();
    return removed;
}

void ThemeImporter::invalidateCache() {
    std::lock_guard<std::mutex> lock(cacheMutex());
    auto& cache = dirCache();
    cache.loaded = false;
    cache.themes.clear();
}

}  // namespace gridlock::core::managers
