/**
 * @file ThemeImporter.hpp
 * @brief Experimental static importer for Base16 YAML, Vim (.vim), and Emacs (*-theme.el) color schemes.
 *
 * Parses color tokens statically without invoking external interpreters or YAML/Lisp runtimes,
 * auto-derives missing workstation surfaces with WCAG >= 4.5 contrast checks, and persists
 * imported themes globally under `<ConfigManager::configDirectory()>/themes/`.
 */

#pragma once

#include <optional>

#include <QList>
#include <QString>
#include <QStringList>

namespace gridlock::core::managers {

/// @brief Detected source format for an imported color scheme file.
enum class ThemeSourceFormat {
    Unknown,
    Base16Yaml,
    VimColorScheme,
    EmacsTheme,
};

/// @brief Optional syntax highlight token overrides extracted from an imported color scheme.
struct ImportedSyntaxColors {
    QString keyword;
    QString type;
    QString function;
    QString stringLit;
    QString number;
    QString comment;
    QString preprocessor;
    QString reg;
    QString op;

    bool hasAny() const noexcept {
        return !keyword.isEmpty() || !type.isEmpty() || !function.isEmpty() ||
               !stringLit.isEmpty() || !number.isEmpty() || !comment.isEmpty() ||
               !preprocessor.isEmpty() || !reg.isEmpty() || !op.isEmpty();
    }
};

/// @brief Persisted user-imported global color scheme definition.
struct ImportedTheme {
    /// @brief Canonical global theme identifier, always prefixed with `"imported_"`.
    QString id;
    /// @brief Human-readable display name shown in Preferences -> Appearance.
    QString displayName;
    /// @brief Optional author metadata (e.g. from Base16 YAML).
    QString author;
    /// @brief Source format tag (`"base16"`, `"vim"`, or `"emacs"`).
    QString sourceFormat;
    /// @brief True when canvas luminance classifies the theme as dark polarity.
    bool isDark = true;
    /// @brief Five `#rrggbb` swatches: canvas, header, border, accent, text.
    QStringList swatches;
    /// @brief Optional selection background override (`#rrggbb`).
    QString selectionBgHex;
    /// @brief Optional error foreground override (`#rrggbb`).
    QString errorHex;
    /// @brief Optional syntax highlight token overrides.
    ImportedSyntaxColors syntax;
};

/// @brief Outcome of parsing and optionally persisting an external color scheme.
struct ThemeImportResult {
    bool ok = false;
    ImportedTheme theme;
    QString savedPath;
    QString error;
    QStringList warnings;
    QStringList unmappedGroups;
};

/// @brief Static color scheme importer and global `<configDir>/themes/` catalog storage.
class ThemeImporter {
public:
    /// @brief Returns the user-wide directory storing imported themes (`<configDir>/themes`).
    static QString globalThemesDirectory();

    /// @brief Returns true when @p themeId refers to a user-imported global theme (`imported_*`).
    static bool isImportedThemeId(const QString& themeId) noexcept;

    /// @brief Converts a raw scheme name into a safe canonical `"imported_<slug>"` identifier.
    static QString slugifyThemeId(const QString& rawName);

    /// @brief Detects whether @p filePath / @p content is Base16 YAML, Vim, or Emacs.
    static ThemeSourceFormat detectFormat(const QString& filePath, const QString& content);

    /// @brief Statically parses a Base16 YAML color scheme (`base00`..`base0F`).
    static ThemeImportResult parseBase16Yaml(const QString& content, const QString& fallbackName);

    /// @brief Statically parses Vim `hi`/`highlight` `guifg`/`guibg` rules without Vimscript execution.
    static ThemeImportResult parseVimColorScheme(const QString& content, const QString& fallbackName);

    /// @brief Statically parses Emacs `*-theme.el` `(let ...)` hex bindings and `custom-theme-set-faces`.
    static ThemeImportResult parseEmacsTheme(const QString& content, const QString& fallbackName);

    /// @brief Detects format, parses @p filePath, and saves the theme globally in `<configDir>/themes/`.
    static ThemeImportResult importFromFile(const QString& filePath);

    /// @brief Persists @p theme to `<globalThemesDirectory()>/<id>.toml` atomically.
    static bool saveGlobalTheme(const ImportedTheme& theme, QString* savedPathOut = nullptr,
                                QString* errorOut = nullptr);

    /// @brief Loads all valid globally imported themes from `<globalThemesDirectory()>`.
    static QList<ImportedTheme> loadGlobalThemes();

    /// @brief Looks up a single globally imported theme by its canonical @p themeId.
    static std::optional<ImportedTheme> findGlobalTheme(const QString& themeId);

    /// @brief Deletes a globally imported theme file from `<globalThemesDirectory()>`.
    static bool removeGlobalTheme(const QString& themeId);

    /// @brief Clears any cached global theme listing so the next query re-reads disk.
    static void invalidateCache();

    /// @brief Applies any imported syntax color overrides for @p themeId onto a `SyntaxPalette`.
    template <typename SyntaxPaletteT, typename ColorT>
    static void applyGlobalSyntaxOverrides(const QString& themeId, SyntaxPaletteT& syn,
                                           bool isDark, const ColorT& canvas, const ColorT& text) {
        const auto imp = findGlobalTheme(themeId);
        if (!imp.has_value() || !imp->syntax.hasAny()) return;
        syn.applyOptionalHexOverrides(imp->syntax.keyword, imp->syntax.type, imp->syntax.function,
                                      imp->syntax.stringLit, imp->syntax.number, imp->syntax.comment,
                                      imp->syntax.preprocessor, imp->syntax.reg, imp->syntax.op,
                                      isDark, canvas, text);
    }
};

}  // namespace gridlock::core::managers
