/**
 * @file ThemeManager.hpp
 * @brief Global stylesheet, dark-slate workstation chrome, and UI typography manager.
 *
 * Coordinates QtAdvancedStylesheet (`qt_material` XML palettes) with GridLock's
 * high-density workstation QSS overlay so all docks, headers, splitters, and
 * compact 20px controls maintain uniform visual metrics across runtime theme changes.
 */

#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <optional>

#include <QColor>
#include <QDateTime>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QFontInfo>
#include <QList>
#include <QObject>
#include <QSettings>
#include <QStringList>
#include <QStringView>

#include "ConfigManager.hpp"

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

        /** @brief Computes WCAG 2.1 linearized sRGB relative luminance in [0.0, 1.0]. */
        static double wcagRelativeLuminance(const QColor& color) noexcept {
            if (!color.isValid()) return 0.0;
            auto linearize = [](double c) noexcept -> double {
                return (c <= 0.04045) ? (c / 12.92) : std::pow((c + 0.055) / 1.055, 2.4);
            };
            return 0.2126 * linearize(color.redF()) +
                   0.7152 * linearize(color.greenF()) +
                   0.0722 * linearize(color.blueF());
        }

        /** @brief Computes WCAG 2.1 contrast ratio (>= 1.0) between two colors. */
        static double wcagContrastRatio(const QColor& a, const QColor& b) noexcept {
            const double l1 = wcagRelativeLuminance(a);
            const double l2 = wcagRelativeLuminance(b);
            const double hi = (std::max)(l1, l2);
            const double lo = (std::min)(l1, l2);
            return (hi + 0.05) / (lo + 0.05);
        }

        /** @brief Returns a WCAG 2.1 >= 4.5:1 foreground hex for an arbitrary background hex. */
        QString contrastTextFor(const QString& bgHex) const {
            const QColor bg(bgHex);
            if (wcagRelativeLuminance(bg) > 0.179) {
                const QColor darkCandidate(contrastDarkTextHex);
                if (darkCandidate.isValid() && wcagContrastRatio(bg, darkCandidate) >= 4.5) {
                    return contrastDarkTextHex;
                }
                return QStringLiteral("#000000");
            }
            const QColor lightCandidate(contrastLightTextHex);
            if (lightCandidate.isValid() && wcagContrastRatio(bg, lightCandidate) >= 4.5) {
                return contrastLightTextHex;
            }
            return QStringLiteral("#ffffff");
        }
    };

    /** @brief Returns structured palette tokens for a given theme identifier. */
    static ThemePalette paletteForTheme(const QString& themeId);

    /** @brief Returns structured palette tokens for the currently active workstation theme. */
    static ThemePalette activePalette() { return paletteForTheme(instance().activeThemeId()); }

    /** @brief Returns the first installed proportional UI sans family (`Inter`, `Noto Sans`, `Cantarell`, `Ubuntu`, or system general font). */
    static QString defaultUiFontFamily() {
        static const QString s_defaultUi = []() {
            const QStringList preferredUiSans = {
                QStringLiteral("Inter"),
                QStringLiteral("Noto Sans"),
                QStringLiteral("Cantarell"),
                QStringLiteral("Ubuntu"),
                QStringLiteral("Adwaita Sans"),
                QStringLiteral("DejaVu Sans"),
                QStringLiteral("Liberation Sans"),
            };
            for (const QString& fam : preferredUiSans) {
                if (QFontDatabase::hasFamily(fam) && !QFontDatabase::isFixedPitch(fam)) {
                    return fam;
                }
            }
            const QFont sysGeneral = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
            if (!sysGeneral.family().trimmed().isEmpty() && !QFontInfo(sysGeneral).fixedPitch()) {
                return sysGeneral.family().trimmed();
            }
            return QStringLiteral("Sans Serif");
        }();
        return s_defaultUi;
    }

    /** @brief Invalidates cached INI typography values after settings or theme updates. */
    static void invalidateTypographyCache() noexcept {
        s_typographyEpoch.fetch_add(1, std::memory_order_relaxed);
    }

    /**
     * @brief Returns the active proportional UI sans font for workstation chrome, tables, trees, tabs, and toolbars.
     * @param pointSize Optional point-size override (`<= 0` uses the persisted `appearance/ui_font_size`, defaulting to `10pt`).
     */
    static QFont uiFont(qreal pointSize = -1.0) {
        const TypographySnapshot snap = currentTypographySnapshot();
        const qreal effPt = (pointSize > 0.0) ? pointSize : static_cast<qreal>(snap.uiSize);
        QFont font(snap.uiFamily);
        font.setPointSizeF(effPt);
        font.setStyleHint(QFont::SansSerif);
        return font;
    }

    /** @brief Returns a QSS `font-family` stack rooted at the active proportional UI sans font. */
    static QString uiFontCssStack() {
        const TypographySnapshot snap = currentTypographySnapshot();
        return buildCssFontStack(snap.uiFamily,
                                 {QStringLiteral("Inter"), QStringLiteral("Noto Sans"),
                                  QStringLiteral("Cantarell"), QStringLiteral("Ubuntu")},
                                 QStringLiteral("sans-serif"));
    }

    /**
     * @brief Returns the active fixed-pitch monospace font strictly for code, disassembly, hex, registers, terminals, and data cells.
     * @param pointSize Optional point-size override (`<= 0` uses the persisted `appearance/code_font_size`, defaulting to `10pt`).
     */
    static QFont codeFont(qreal pointSize = -1.0) {
        const TypographySnapshot snap = currentTypographySnapshot();
        const qreal effPt = (pointSize > 0.0) ? pointSize : static_cast<qreal>(snap.codeSize);
        QFont font(snap.codeFamily);
        font.setPointSizeF(effPt);
        font.setStyleHint(QFont::Monospace);
        font.setFixedPitch(true);
        if (!QFontInfo(font).fixedPitch()) {
            QFont fallback = QFontDatabase::systemFont(QFontDatabase::FixedFont);
            fallback.setPointSizeF(effPt);
            fallback.setStyleHint(QFont::Monospace);
            fallback.setFixedPitch(true);
            if (QFontInfo(fallback).fixedPitch()) return fallback;
            for (const QString& cand : {QStringLiteral("JetBrains Mono"), QStringLiteral("DejaVu Sans Mono"),
                                        QStringLiteral("Liberation Mono"), QStringLiteral("Noto Sans Mono"),
                                        QStringLiteral("Adwaita Mono")}) {
                QFont f(cand);
                f.setPointSizeF(effPt);
                f.setStyleHint(QFont::Monospace);
                f.setFixedPitch(true);
                if (QFontInfo(f).fixedPitch()) return f;
            }
        }
        return font;
    }

    /** @brief Returns a QSS `font-family` stack rooted at the active monospace code font. */
    static QString codeFontCssStack() {
        const TypographySnapshot snap = currentTypographySnapshot();
        return buildCssFontStack(snap.codeFamily,
                                 {QStringLiteral("JetBrains Mono"), QStringLiteral("Fira Code"),
                                  QStringLiteral("DejaVu Sans Mono")},
                                 QStringLiteral("monospace"));
    }

    /** @brief Returns the currently active compiled QSS stylesheet string. */
    QString currentStyleSheet() const { return m_currentStyleSheet; }

    /** @brief Returns the on-disk QSS cache file path for a given theme identifier. */
    QString cachedQssFilePath(const QString& themeId) const;

    /**
     * @brief Applies a theme by identifier, automatically deriving dark/light polarity from the theme.
     * @param themeName Curated theme identifier (e.g., "gridlock_slate", "daylight_light", "solarized_light", "catppuccin_latte").
     */
    void applyTheme(const QString& themeName, bool persist = true);

    enum class ThemePersistence : uint8_t { Persist = 0, Transient = 1 };

    /**
     * @brief Switches the active base theme and reapplies the high-density workstation QSS overlay.
     * @param themeName Name of the theme (with or without `.xml` suffix).
     * @param polarity Dark or Light palette polarity.
     * @param persistence Whether to persist the selected theme to QSettings and ConfigManager.
     */
    void setTheme(const QString& themeName, ThemePolarity polarity = ThemePolarity::Dark,
                  ThemePersistence persistence = ThemePersistence::Persist);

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
    struct TypographySnapshot {
        QString uiFamily;
        int uiSize = 10;
        QString codeFamily;
        int codeSize = 10;
    };

    static QString sanitizeCssFamilyToken(const QString& raw) {
        QString cleaned = raw.trimmed();
        cleaned.remove(QLatin1Char('\''));
        cleaned.remove(QLatin1Char('"'));
        cleaned.remove(QLatin1Char(';'));
        cleaned.remove(QLatin1Char('{'));
        cleaned.remove(QLatin1Char('}'));
        return cleaned.trimmed();
    }

    static QString buildCssFontStack(const QString& primary, const QStringList& fallbacks,
                                     const QString& genericFamily) {
        QStringList quoted;
        auto appendIfNew = [&](const QString& fam) {
            const QString clean = sanitizeCssFamilyToken(fam);
            if (clean.isEmpty()) return;
            const QString tok = QStringLiteral("'%1'").arg(clean);
            if (!quoted.contains(tok, Qt::CaseInsensitive)) quoted.append(tok);
        };
        appendIfNew(primary);
        for (const QString& fb : fallbacks) appendIfNew(fb);
        quoted.append(genericFamily);
        return quoted.join(QStringLiteral(", "));
    }

    static TypographySnapshot currentTypographySnapshot() {
        static QString s_cachedPath;
        static qint64 s_cachedMtimeMs = -1;
        static qint64 s_cachedSize = -1;
        static uint64_t s_cachedEpoch = 0;
        static TypographySnapshot s_cachedSnap;

        const QString path = gridlock::core::ConfigManager::debuggerSettingsPath();
        const QFileInfo fi(path);
        const qint64 mtimeMs = fi.exists() ? fi.lastModified().toMSecsSinceEpoch() : -1;
        const qint64 fsize = fi.exists() ? fi.size() : -1;
        const uint64_t epoch = s_typographyEpoch.load(std::memory_order_relaxed);
        if (s_cachedEpoch != epoch || s_cachedPath != path || s_cachedMtimeMs != mtimeMs || s_cachedSize != fsize) {
            QSettings s(path, QSettings::IniFormat);
            const QString rawUiFam = s.value(QStringLiteral("appearance/ui_font_family"), QString()).toString().trimmed();
            const int uiPt = std::clamp(s.value(QStringLiteral("appearance/ui_font_size"), 10).toInt(), 7, 32);
            const QString rawCodeFam = s.value(QStringLiteral("appearance/code_font_family"), QStringLiteral("JetBrains Mono")).toString().trimmed();
            const int codePt = std::clamp(s.value(QStringLiteral("appearance/code_font_size"), 10).toInt(), 7, 48);
            s_cachedSnap.uiFamily = rawUiFam.isEmpty() ? defaultUiFontFamily() : rawUiFam;
            s_cachedSnap.uiSize = uiPt;
            s_cachedSnap.codeFamily = rawCodeFam.isEmpty() ? QStringLiteral("JetBrains Mono") : rawCodeFam;
            s_cachedSnap.codeSize = codePt;
            s_cachedPath = path;
            s_cachedMtimeMs = mtimeMs;
            s_cachedSize = fsize;
            s_cachedEpoch = epoch;
        }
        return s_cachedSnap;
    }

    static inline std::atomic<uint64_t> s_typographyEpoch{1};

    ThemeManager();
    ~ThemeManager() override;

    std::unique_ptr<acss::QtAdvancedStylesheet> m_advancedStylesheet;
    bool m_darkMode = true;
    QString m_activeThemeId = QStringLiteral("gridlock_slate");
    QString m_currentStyleSheet;
};

} // namespace gridlock::core::managers

namespace gridlock::core {
using ThemeManager = managers::ThemeManager;
} // namespace gridlock::core
