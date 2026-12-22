/**
 * @file ThemeManager.hpp
 * @brief Global stylesheet, WCAG 2.1 AA palette normalization, and UI typography manager.
 *
 * Coordinates `QtAdvancedStylesheet` (`qt_material` XML palettes) with GridLock's
 * high-density workstation QSS overlay so docks, headers, splitters, and controls
 * maintain uniform visual metrics and WCAG AA contrast across runtime theme changes.
 */

#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

#include <QColor>
#include <QDateTime>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QFontInfo>
#include <QIcon>
#include <QList>
#include <QObject>
#include <QSettings>
#include <QStringList>
#include <QStringView>

#include "ConfigManager.hpp"

class QWidget;

namespace acss {
class QtAdvancedStylesheet;
} // namespace acss

namespace gridlock::core::managers {

/// @brief Light or dark polarity classification for workstation themes.
enum class ThemePolarity { Dark, Light };

/// @brief Built-in identifiers for GridLock's curated workstation theme catalog.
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

/// @brief Process-wide singleton managing application QSS themes, WCAG palettes, and typography.
///
/// @par Threading & Cache Invariants
/// Coordinates `QtAdvancedStylesheet` XML palettes with GridLock's high-density workstation
/// QSS overlay and broadcasts @ref themeModeChanged on live switches. Mutating methods
/// (`initialize`, `applyTheme`, `setTheme`, `setDarkMode`, `applyThemeAndFonts`) must run
/// on the GUI thread. Typography reads (`uiFont`, `codeFont`) cache `QSettings` values
/// keyed by `(path, mtime, size, epoch)` using an atomic `s_typographyEpoch` counter to
/// avoid per-paint INI I/O.
class ThemeManager : public QObject {
    Q_OBJECT
public:
    /// @brief Returns the process-wide @ref ThemeManager singleton instance.
    static ThemeManager& instance();

    /// @brief Loads persisted theme and font preferences and applies the global QSS to `qApp`.
    void initialize();

    /// @brief Ensures Qt's `"icon:"` search path points to an existing, populated `acss/qt_material` directory.
    void ensureIconSearchPath();

    /// @brief Returns the curated workstation theme identifiers (including high-contrast themes).
    QStringList availableThemeIds() const;

    /// @brief Alias returning @ref availableThemeIds().
    QStringList availableThemes() const { return availableThemeIds(); }

    /// @brief Summary catalog metadata for a registered workstation theme.
    struct ThemeMetadata {
        /// @brief Canonical serialized theme ID (for example, `"tokyo_night"`).
        QString id;
        /// @brief Human-readable title displayed in Preferences and Command Palette.
        QString displayName;
        /// @brief Five `#RRGGBB` preview swatches: canvas, header, border, accent, text.
        QStringList swatches;
        /// @brief True when the theme has dark polarity.
        bool isDark = true;
    };

    /// @brief Returns structured catalog metadata for every selectable theme.
    QList<ThemeMetadata> availableThemeMetadata() const;

    /// @brief Returns true when @p themeId resolves to a light-polarity theme.
    static bool isLightTheme(const QString& themeId);

    /// @brief Resolves @ref ThemePolarity::Dark or @ref ThemePolarity::Light for @p themeId.
    static ThemePolarity polarityForTheme(QStringView themeId);

    /// @brief Parses a built-in theme ID string, or returns `std::nullopt` for custom themes.
    static std::optional<BuiltinThemeId> builtinThemeFromString(QStringView themeId) noexcept;

    /// @brief Returns the canonical serialized identifier string for @p id.
    static QString themeIdString(BuiltinThemeId id);

    /// @brief Returns the currently active theme identifier string.
    QString activeThemeId() const { return m_activeThemeId; }

    /// @brief Returns true if the most recent `setTheme()` reused an in-memory or on-disk cached QSS bundle.
    bool lastThemeLoadedFromCache() const noexcept { return m_lastThemeLoadedFromCache; }

    /// @brief Returns true if the most recent `setTheme()` loaded directly from the on-disk `.qss` cache without regenerating SVGs.
    bool lastThemeLoadedFromDiskCache() const noexcept { return m_lastThemeLoadedFromDiskCache; }

    /// @brief Clears in-memory compiled QSS caches (forcing the next `setTheme()` to check the on-disk cache).
    void clearInMemoryStyleCache();

    /// @brief Maps @p themeId to its human-readable display name without underscores.
    static QString themeDisplayName(const QString& themeId);

    /// @brief Returns the immutable built-in 5 `#RRGGBB` catalog swatches (canvas, header, border, accent, text) for @p themeId.
    static QStringList defaultThemeSwatchColors(const QString& themeId);

    /// @brief Returns the effective 5 `#RRGGBB` swatch colors (merging any user custom palette overrides) for @p themeId.
    static QStringList themeSwatchColors(const QString& themeId);

    /// @brief Semantic token and modifier color tokens for LSP semantic highlighting & `#ifdef` dimming.
    struct SemanticTokenPalette {
        QColor deducedType;
        QColor virtualMethod;
        QColor readonlySymbol;
        QColor mutableRefUnderline;
        QColor namespaceColor;
        QColor typeColor;
        QColor typeParamColor;
        QColor functionColor;
        QColor parameterColor;
        QColor propertyColor;
        QColor enumMemberColor;
        QColor macroColor;
        int inactiveAlpha = 115;  ///< ~45% opacity (115 / 255) for inactive preprocessor regions.
    };

    /// @brief Returns WCAG-balanced LSP semantic token colors for dark (`true`) or light (`false`) themes.
    static SemanticTokenPalette semanticTokenPaletteForPolarity(bool isDark) noexcept {
        if (isDark) {
            return SemanticTokenPalette{
                .deducedType = QColor(0x7D, 0xCF, 0xFF),
                .virtualMethod = QColor(0x7A, 0xA2, 0xF7),
                .readonlySymbol = QColor(0x4F, 0xC1, 0xFF),
                .mutableRefUnderline = QColor(0xF5, 0x9E, 0x0B),
                .namespaceColor = QColor(0x56, 0xB6, 0xC2),
                .typeColor = QColor(0xE5, 0xC0, 0x7B),
                .typeParamColor = QColor(0xF0, 0xC6, 0x74),
                .functionColor = QColor(0x61, 0xAF, 0xEF),
                .parameterColor = QColor(0xD4, 0xBF, 0xA8),
                .propertyColor = QColor(0x9C, 0xDC, 0xFE),
                .enumMemberColor = QColor(0x4F, 0xC1, 0xFF),
                .macroColor = QColor(0x56, 0xB6, 0xC2),
                .inactiveAlpha = 115,
            };
        }
        return SemanticTokenPalette{
            .deducedType = QColor(0x03, 0x69, 0xA1),
            .virtualMethod = QColor(0x1E, 0x40, 0xAF),
            .readonlySymbol = QColor(0x02, 0x84, 0xC7),
            .mutableRefUnderline = QColor(0xD9, 0x77, 0x06),
            .namespaceColor = QColor(0x0F, 0x76, 0x6E),
            .typeColor = QColor(0xB4, 0x53, 0x09),
            .typeParamColor = QColor(0x92, 0x40, 0x0E),
            .functionColor = QColor(0x1D, 0x4E, 0xD8),
            .parameterColor = QColor(0x33, 0x41, 0x55),
            .propertyColor = QColor(0x03, 0x69, 0xA1),
            .enumMemberColor = QColor(0x02, 0x84, 0xC7),
            .macroColor = QColor(0x0E, 0x74, 0x90),
            .inactiveAlpha = 115,
        };
    }

    /// @brief Semantic `#RRGGBB` color tokens for a workstation theme.
    ///
    /// @par WCAG 2.1 AA Contrast Guarantees
    /// Tokens are normalized at construction so primary text, muted text, selection text,
    /// and accent foregrounds satisfy `>= 4.5:1` contrast against their paired backgrounds
    /// across both dark and light polarities.
    struct ThemePalette {
        /// @brief Primary editor, table, and viewport background hex.
        QString canvasHex;
        /// @brief Toolbar, tab-bar, and dock header surface hex.
        QString headerHex;
        /// @brief Divider, splitter, and control border hex.
        QString borderHex;
        /// @brief Primary interactive accent and focus-ring hex.
        QString accentHex;
        /// @brief Primary body text foreground hex (`>= 4.5:1` on `canvasHex`).
        QString textHex;
        /// @brief Elevated card, button, and secondary chrome background hex.
        QString surfaceHex;
        /// @brief Text input and combo-box field background hex.
        QString inputHex;
        /// @brief Interactive hover fill hex.
        QString hoverHex;
        /// @brief Selected row or text highlight background hex.
        QString selectionBgHex;
        /// @brief Foreground text hex paired with `selectionBgHex`.
        QString selectionTextHex;
        /// @brief Secondary caption and placeholder foreground hex (`>= 4.5:1` on `canvasHex`).
        QString mutedTextHex;
        /// @brief Disabled button and input background hex.
        QString disabledBgHex;
        /// @brief Disabled control text foreground hex.
        QString disabledTextHex;
        /// @brief Semantic success foreground hex.
        QString successHex;
        /// @brief Subtle semantic success tint background hex.
        QString successBgHex;
        /// @brief Semantic warning foreground hex.
        QString warningHex;
        /// @brief Subtle semantic warning tint background hex.
        QString warningBgHex;
        /// @brief Semantic error foreground hex.
        QString errorHex;
        /// @brief Subtle semantic error tint background hex.
        QString errorBgHex;
        /// @brief Semantic informational foreground hex.
        QString infoHex;
        /// @brief Preferred dark ink candidate used by `contrastTextFor()`.
        QString contrastDarkTextHex;
        /// @brief Preferred light ink candidate used by `contrastTextFor()`.
        QString contrastLightTextHex;
        /// @brief Alternating table/tree row background hex.
        QString altRowHex;
        /// @brief High-contrast text hex guaranteed legible on `accentHex`.
        QString accentTextHex;
        /// @brief True when the palette represents a dark theme.
        bool isDark = true;

        /// @brief Computes WCAG 2.1 linearized sRGB relative luminance in `[0.0, 1.0]`.
        /// @param color Color to evaluate.
        /// @returns Relative luminance in `[0.0, 1.0]`, or `0.0` for invalid colors.
        static double wcagRelativeLuminance(const QColor& color) noexcept {
            if (!color.isValid()) return 0.0;
            auto linearize = [](double c) noexcept -> double {
                return (c <= 0.04045) ? (c / 12.92) : std::pow((c + 0.055) / 1.055, 2.4);
            };
            return 0.2126 * linearize(color.redF()) +
                   0.7152 * linearize(color.greenF()) +
                   0.0722 * linearize(color.blueF());
        }

        /// @brief Computes the WCAG 2.1 contrast ratio (`[1.0, 21.0]`) between @p a and @p b.
        static double wcagContrastRatio(const QColor& a, const QColor& b) noexcept {
            const double l1 = wcagRelativeLuminance(a);
            const double l2 = wcagRelativeLuminance(b);
            const double hi = (std::max)(l1, l2);
            const double lo = (std::min)(l1, l2);
            return (hi + 0.05) / (lo + 0.05);
        }

        /// @brief Selects a foreground `#RRGGBB` achieving `>= 4.5:1` WCAG contrast on @p bgHex.
        ///
        /// Prefers `contrastDarkTextHex` or `contrastLightTextHex` based on the `0.179`
        /// relative luminance threshold, falling back to `#000000` or `#ffffff`.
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

    /// @brief Returns structured @ref ThemePalette tokens for @p themeId (defaults to `gridlock_slate` if unknown).
    static ThemePalette paletteForTheme(const QString& themeId);

    /// @brief Returns @ref ThemePalette tokens for the currently active workstation theme.
    static ThemePalette activePalette() { return paletteForTheme(instance().activeThemeId()); }

    /// @brief Returns a theme-aware Font Awesome 7 vector icon (`fa::fa_solid` / `fa::fa_regular` / `fa::fa_brands`).
    ///
    /// Uses a custom `QIconEngine` that resolves `ThemeManager::activePalette()` dynamically at
    /// paint time so Dark/Light theme switches re-tint icons immediately without rebuilding widgets.
    static QIcon faIcon(int style, int character, const QColor& overrideColor = {});

    /// @brief Convenience overload defaulting to `fa::fa_solid` (`0`).
    static QIcon faIcon(int character, const QColor& overrideColor = {});

    /// @brief Returns a unified theme-aware Font Awesome 7 icon for a canonical IDE role key
    ///        (e.g., `"run"`, `"pause"`, `"step_over"`, `"stop"`, `"zen_mode"`, `"folder"`, `"file_cpp"`).
    static QIcon iconForRole(QStringView role, const QColor& overrideColor = {});

    /// @brief Returns true if the Font Awesome 7 font resources loaded cleanly.
    static bool isQtAwesomeReady();

    /// @brief Resolves the first installed proportional sans-serif UI font family once per process.
    ///
    /// Falls back from `Inter`/`Noto Sans`/`Cantarell`/`Ubuntu` to `QFontDatabase::GeneralFont`.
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

    /// @brief Bumps the atomic typography cache epoch so subsequent font lookups re-read INI settings.
    static void invalidateTypographyCache() noexcept {
        s_typographyEpoch.fetch_add(1, std::memory_order_relaxed);
    }

    /// @brief Returns the active proportional UI font for chrome, labels, trees, and toolbars.
    /// @param pointSize Explicit point size override, or `<= 0` for `appearance/ui_font_size` (default `10pt`).
    static QFont uiFont(qreal pointSize = -1.0) {
        const TypographySnapshot snap = currentTypographySnapshot();
        const qreal effPt = (pointSize > 0.0) ? pointSize : static_cast<qreal>(snap.uiSize);
        QFont font(snap.uiFamily);
        font.setPointSizeF(effPt);
        font.setStyleHint(QFont::SansSerif);
        return font;
    }

    /// @brief Returns a sanitized QSS `font-family` fallback stack rooted at the active UI sans font.
    static QString uiFontCssStack() {
        const TypographySnapshot snap = currentTypographySnapshot();
        return buildCssFontStack(snap.uiFamily,
                                 {QStringLiteral("Inter"), QStringLiteral("Noto Sans"),
                                  QStringLiteral("Cantarell"), QStringLiteral("Ubuntu")},
                                 QStringLiteral("sans-serif"));
    }

    /// @brief Returns the active fixed-pitch monospace font for code, disassembly, hex, registers, and terminals.
    ///
    /// Verifies `QFontInfo::fixedPitch()` and falls back to `QFontDatabase::FixedFont` or
    /// installed monospace families when the configured family is missing on the host.
    /// @param pointSize Explicit point size override, or `<= 0` for `appearance/code_font_size`.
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

    /// @brief Returns a sanitized QSS `font-family` fallback stack rooted at the active monospace code font.
    static QString codeFontCssStack() {
        const TypographySnapshot snap = currentTypographySnapshot();
        return buildCssFontStack(snap.codeFamily,
                                 {QStringLiteral("JetBrains Mono"), QStringLiteral("Fira Code"),
                                  QStringLiteral("DejaVu Sans Mono")},
                                 QStringLiteral("monospace"));
    }

    /// @brief Returns the compiled QSS stylesheet most recently applied to `qApp`.
    QString currentStyleSheet() const { return m_currentStyleSheet; }

    /// @brief Returns the on-disk QSS cache path corresponding to @p themeId.
    QString cachedQssFilePath(const QString& themeId) const;

    /// @brief Applies @p themeName, inferring light/dark polarity automatically.
    /// @param themeName Canonical theme ID.
    /// @param persist Set false for live Preferences or UI Showcase previews that revert on cancel.
    void applyTheme(const QString& themeName, bool persist = true);

    /// @brief Controls whether @ref setTheme() writes the chosen theme back to persistent storage.
    enum class ThemePersistence : uint8_t {
        /// @brief Persist selection to `QSettings` and @ref ConfigManager.
        Persist = 0,
        /// @brief Apply in memory only without modifying disk settings (used for live previews).
        Transient = 1
    };

    /// @brief Switches the active theme to @p themeName with explicit @p polarity and @p persistence.
    ///
    /// Recompiles the workstation QSS overlay, updates `QApplication::palette()`, and emits
    /// @ref themeModeChanged.
    void setTheme(const QString& themeName, ThemePolarity polarity = ThemePolarity::Dark,
                  ThemePersistence persistence = ThemePersistence::Persist);

    /// @brief Re-reads theme and font preferences without clobbering workspace overrides, then updates `qApp`.
    void applyThemeAndFonts();

    /// @brief Persists active theme and typography preferences to `QSettings` and @ref ConfigManager.
    void savePersistedTheme() const;

    /// @brief Restores the persisted theme from @ref ConfigManager/`QSettings`, applies it, and returns its ID.
    QString loadPersistedTheme();

    /// @brief Returns true when the active workstation theme has dark polarity.
    bool isDarkMode() const { return m_darkMode; }

    /// @brief Switches between dark (`true`) and light (`false`) workstation polarity.
    void setDarkMode(bool dark);

    /// @brief Monotonic generation counter incremented whenever `setTheme()` commits a theme, swatch, or font change.
    [[nodiscard]] uint64_t themeGeneration() const noexcept { return m_themeGeneration; }

    /// @brief Returns true if `widget` has not yet synced to the current `themeGeneration()`.
    [[nodiscard]] static bool needsThemeSync(const QWidget* widget);

    /// @brief Records `themeGeneration()` on `widget` (`gridlock_applied_theme_gen` property).
    static void markThemeSynced(QWidget* widget);

    /// @brief Installs a lightweight `LazyThemeSyncFilter` on `widget` (`QEvent::Show`) invoking `syncFn` when dirty.
    static void installLazyThemeSync(QWidget* widget, std::function<void()> syncFn);

    /// @brief Syncs `widget` immediately if `widget->isVisible()`, or defers via `installLazyThemeSync` until shown.
    static void syncOrDeferTheme(QWidget* widget, std::function<void()> syncFn);

signals:
    /// @brief Emitted on the GUI thread whenever the active theme or polarity updates.
    void themeModeChanged(bool isDark);
    /// @brief Emitted on the GUI thread whenever the active theme ID, custom palette swatches, or fonts update.
    void themeChanged(const QString& themeId);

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
    QHash<QString, QString> m_compiledQssCache;
    QHash<QString, QString> m_acssCache;
    uint64_t m_themeGeneration = 1;
    bool m_lastThemeLoadedFromCache = false;
    bool m_lastThemeLoadedFromDiskCache = false;
};

} // namespace gridlock::core::managers

namespace gridlock::core {
using ThemeManager = managers::ThemeManager;
} // namespace gridlock::core
