/**
 * @file ThemeManager.hpp
 * @brief Global stylesheet, dark-slate workstation chrome, and UI typography manager.
 *
 * Coordinates QtAdvancedStylesheet (`qt_material` XML palettes) with GridLock's
 * high-density workstation QSS overlay so all docks, headers, splitters, and
 * compact 20px controls maintain uniform visual metrics across runtime theme changes.
 */

#pragma once

#include <memory>
#include <optional>

#include <QColor>
#include <QList>
#include <QObject>
#include <QStringList>
#include <QStringView>

namespace acss {
class QtAdvancedStylesheet;
} // namespace acss

namespace gridlock::core::managers {

/** @brief Polarity classification for workstation themes. */
enum class ThemePolarity { Dark, Light };

/** @brief Identifiers for GridLock's 19 built-in workstation themes. */
enum class BuiltinThemeId {
    GridlockSlate,
    GridlockObsidian,
    GridlockCobalt,
    TokyoNight,
    Dracula,
    NordDark,
    OneDarkPro,
    CatppuccinMocha,
    GruvboxDark,
    MonokaiPro,
    SolarizedDark,
    HighContrastDark,
    TerminalAmber,
    DaylightLight,
    SolarizedLight,
    GitHubLight,
    CatppuccinLatte,
    PaperNord,
    HighContrastLight,
};

/**
 * @brief Singleton manager controlling application-wide QSS themes and font sizing.
 */
class ThemeManager : public QObject {
    Q_OBJECT
public:
    /** @brief Returns the process-wide ThemeManager singleton instance. */
    static ThemeManager& instance();

    /** @brief Loads the persisted theme and font size from QSettings and applies the global QSS. */
    void initialize();

    /** @brief Returns the list of available QtAdvancedStylesheet theme names. */
    QStringList getAvailableThemes() const;

    /** @brief Returns the 19 curated GridLock workstation theme identifiers (13 dark, 6 light). */
    QStringList availableThemeIds() const;

    /** @brief Alias returning the 19 curated GridLock workstation theme identifiers. */
    QStringList availableThemes() const { return availableThemeIds(); }

    /**
     * @struct ThemeMetadata
     * @brief Summary metadata for a registered workstation theme.
     */
    struct ThemeMetadata {
        QString id;
        QString displayName;
        QStringList swatches;
        bool isDark = true;
    };

    /** @brief Returns structured metadata for all registered workstation themes. */
    QList<ThemeMetadata> availableThemeMetadata() const;

    /** @brief Returns true when the given theme identifier corresponds to a light theme. */
    static bool isLightTheme(const QString& themeId);

    /** @brief Resolves the ThemePolarity (Dark or Light) for a theme identifier. */
    static ThemePolarity polarityForTheme(QStringView themeId);

    /** @brief Parses a built-in theme identifier string, or std::nullopt for custom user themes. */
    static std::optional<BuiltinThemeId> builtinThemeFromString(QStringView themeId) noexcept;

    /** @brief Returns the canonical serialized ID string for a BuiltinThemeId. */
    static QString themeIdString(BuiltinThemeId id);

    /** @brief Returns the currently active theme identifier string. */
    QString activeThemeId() const { return m_activeThemeId; }

    /** @brief Maps a theme identifier to its human-readable display title (zero underscores). */
    static QString themeDisplayName(const QString& themeId);

    /** @brief Returns 5 hex swatch colors (canvas, header, border, accent, text) for a theme ID. */
    static QStringList themeSwatchColors(const QString& themeId);

    /**
     * @struct ThemePalette
     * @brief Structured color palette tokens for a workstation theme.
     */
    struct ThemePalette {
        QString canvasHex;
        QString headerHex;
        QString borderHex;
        QString accentHex;
        QString textHex;
        QString surfaceHex;
        QString inputHex;
        QString hoverHex;
        QString selectionBgHex;
        QString selectionTextHex;
        QString mutedTextHex;
        QString disabledBgHex;
        QString disabledTextHex;
        QString successHex;
        QString successBgHex;
        QString warningHex;
        QString warningBgHex;
        QString errorHex;
        QString errorBgHex;
        QString infoHex;
        QString contrastDarkTextHex;
        QString contrastLightTextHex;
        QString altRowHex;
        QString accentTextHex;
        bool isDark = true;

        /** @brief Returns a high-contrast foreground hex for an arbitrary background hex. */
        QString contrastTextFor(const QString& bgHex) const {
            return (QColor(bgHex).lightness() < 165) ? contrastLightTextHex : contrastDarkTextHex;
        }
    };

    /** @brief Returns structured palette tokens for a given theme identifier. */
    static ThemePalette paletteForTheme(const QString& themeId);

    /** @brief Returns structured palette tokens for the currently active workstation theme. */
    static ThemePalette activePalette() { return paletteForTheme(instance().activeThemeId()); }

    /** @brief Returns the currently active compiled QSS stylesheet string. */
    QString currentStyleSheet() const { return m_currentStyleSheet; }

    /** @brief Returns the on-disk QSS cache file path for a given theme identifier. */
    QString cachedQssFilePath(const QString& themeId) const;

    /**
     * @brief Applies a theme by identifier, automatically deriving dark/light polarity from the theme.
     * @param themeName Curated theme identifier (e.g., "gridlock_slate", "daylight_light", "solarized_light", "catppuccin_latte").
     */
    void applyTheme(const QString& themeName, bool persist = true);

    /**
     * @brief Switches the active base theme and reapplies the high-density workstation QSS overlay.
     * @param themeName Name of the theme (with or without `.xml` suffix).
     * @param isDark True if the selected theme uses a dark palette.
     * @param persist True to persist the selected theme to QSettings and ConfigManager.
     */
    void setTheme(const QString& themeName, bool isDark = true, bool persist = true);

    /** @brief Re-reads theme and font preferences from QSettings and updates qApp immediately. */
    void applyThemeAndFonts();

    /** @brief Saves active theme and typography preferences to QSettings and ConfigManager. */
    void savePersistedTheme() const;

    /** @brief Restores active theme from ConfigManager and QSettings, applies it, and returns the theme ID. */
    QString loadPersistedTheme();

    /** @brief Returns true when the active workstation theme uses a dark palette. */
    bool isDarkMode() const { return m_darkMode; }

    /** @brief Switches between dark-slate (`true`) and high-contrast light (`false`) workstation palettes. */
    void setDarkMode(bool dark);

signals:
    /** @brief Emitted whenever the dark/light workstation palette mode changes. */
    void themeModeChanged(bool isDark);

private:
    ThemeManager();
    ~ThemeManager() override;

    std::unique_ptr<acss::QtAdvancedStylesheet> m_advancedStylesheet;
    bool m_darkMode{true};
    QString m_activeThemeId{QStringLiteral("gridlock_slate")};
    QString m_currentStyleSheet;
};

} // namespace gridlock::core::managers

namespace gridlock::core {
using ThemeManager = managers::ThemeManager;
} // namespace gridlock::core
