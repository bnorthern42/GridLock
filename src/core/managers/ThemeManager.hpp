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

// Light or dark polarity classification for workstation themes.
enum class ThemePolarity { Dark, Light };

// Built-in identifiers for GridLock's curated workstation theme catalog.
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

// Process-wide singleton managing application QSS themes, WCAG palettes, and typography.
// Coordinates `QtAdvancedStylesheet` XML palettes with GridLock's high-density
// workstation QSS overlay and broadcasts `themeModeChanged` on live switches.
// Mutating methods (`initialize`, `applyTheme`, `setTheme`, `setDarkMode`,
// `applyThemeAndFonts`) must run on the GUI thread. Typography reads (`uiFont`,
// `codeFont`) cache `QSettings` values keyed by `(path, mtime, size, epoch)`
// using an atomic `s_typographyEpoch` counter to avoid per-paint INI I/O.
class ThemeManager : public QObject {
    Q_OBJECT
public:
    // Returns the process-wide `ThemeManager` singleton instance.
    static ThemeManager& instance();

    // Loads persisted theme and font preferences and applies the global QSS to `qApp`.
    void initialize();

    // Returns the curated workstation theme identifiers (including high-contrast themes).
    QStringList availableThemeIds() const;

    // Alias returning `availableThemeIds()`.
    QStringList availableThemes() const { return availableThemeIds(); }

    // Summary catalog metadata for a registered workstation theme.
    struct ThemeMetadata {
        // Canonical serialized theme ID (e.g., `"tokyo_night"`).
        QString id;
        // Human-readable title displayed in Preferences and Command Palette.
        QString displayName;
        // Five `#RRGGBB` preview swatches: canvas, header, border, accent, text.
        QStringList swatches;
        // True when the theme has dark polarity.
        bool isDark = true;
    };

    // Returns structured catalog metadata for every selectable theme.
    QList<ThemeMetadata> availableThemeMetadata() const;

    // Returns true when `themeId` resolves to a light-polarity theme.
    static bool isLightTheme(const QString& themeId);

    // Resolves `ThemePolarity::Dark` or `ThemePolarity::Light` for `themeId`.
    static ThemePolarity polarityForTheme(QStringView themeId);

    // Parses a built-in theme ID string, or returns `std::nullopt` for custom themes.
    static std::optional<BuiltinThemeId> builtinThemeFromString(QStringView themeId) noexcept;

    // Returns the canonical serialized identifier string for `id`.
    static QString themeIdString(BuiltinThemeId id);

    // Returns the currently active theme identifier string.
    QString activeThemeId() const { return m_activeThemeId; }

    // Maps `themeId` to its human-readable display name without underscores.
    static QString themeDisplayName(const QString& themeId);

    // Returns 5 `#RRGGBB` swatch colors (canvas, header, border, accent, text) for `themeId`.
    static QStringList themeSwatchColors(const QString& themeId);

    // Semantic `#RRGGBB` color tokens for a workstation theme.
    // Tokens are normalized at construction so primary text, muted text, selection
    // text, and accent foregrounds satisfy WCAG 2.1 AA (`>= 4.5:1`) contrast
    // against their paired backgrounds across both dark and light polarities.
    struct ThemePalette {
        // Primary editor, table, and viewport background hex.
        QString canvasHex;
        // Toolbar, tab-bar, and dock header surface hex.
        QString headerHex;
        // Divider, splitter, and control border hex.
        QString borderHex;
        // Primary interactive accent and focus-ring hex.
        QString accentHex;
        // Primary body text foreground hex (`>= 4.5:1` on `canvasHex`).
        QString textHex;
        // Elevated card, button, and secondary chrome background hex.
        QString surfaceHex;
        // Text input and combo-box field background hex.
        QString inputHex;
        // Interactive hover fill hex.
        QString hoverHex;
        // Selected row or text highlight background hex.
        QString selectionBgHex;
        // Foreground text hex paired with `selectionBgHex`.
        QString selectionTextHex;
        // Secondary caption and placeholder foreground hex (`>= 4.5:1` on `canvasHex`).
        QString mutedTextHex;
        // Disabled button and input background hex.
        QString disabledBgHex;
        // Disabled control text foreground hex.
        QString disabledTextHex;
        // Semantic success foreground hex.
        QString successHex;
        // Subtle semantic success tint background hex.
        QString successBgHex;
        // Semantic warning foreground hex.
        QString warningHex;
        // Subtle semantic warning tint background hex.
        QString warningBgHex;
        // Semantic error foreground hex.
        QString errorHex;
        // Subtle semantic error tint background hex.
        QString errorBgHex;
        // Semantic informational foreground hex.
        QString infoHex;
        // Preferred dark ink candidate used by `contrastTextFor`.
        QString contrastDarkTextHex;
        // Preferred light ink candidate used by `contrastTextFor`.
        QString contrastLightTextHex;
        // Alternating table/tree row background hex.
        QString altRowHex;
        // High-contrast text hex guaranteed legible on `accentHex`.
        QString accentTextHex;
        // True when the palette represents a dark theme.
        bool isDark = true;

        // Computes WCAG 2.1 linearized sRGB relative luminance in `[0.0, 1.0]`.
        // Returns `0.0` for invalid `QColor` values.
        static double wcagRelativeLuminance(const QColor& color) noexcept {
            if (!color.isValid()) return 0.0;
            auto linearize = [](double c) noexcept -> double {
                return (c <= 0.04045) ? (c / 12.92) : std::pow((c + 0.055) / 1.055, 2.4);
            };
            return 0.2126 * linearize(color.redF()) +
                   0.7152 * linearize(color.greenF()) +
                   0.0722 * linearize(color.blueF());
        }

        // Computes the WCAG 2.1 contrast ratio (`[1.0, 21.0]`) between `a` and `b`.
        static double wcagContrastRatio(const QColor& a, const QColor& b) noexcept {
            const double l1 = wcagRelativeLuminance(a);
            const double l2 = wcagRelativeLuminance(b);
            const double hi = (std::max)(l1, l2);
            const double lo = (std::min)(l1, l2);
            return (hi + 0.05) / (lo + 0.05);
        }

        // Selects a foreground `#RRGGBB` achieving `>= 4.5:1` WCAG contrast on `bgHex`.
        // Prefers `contrastDarkTextHex` or `contrastLightTextHex` based on the
        // `0.179` relative luminance threshold, falling back to `#000000` or `#ffffff`.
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

    // Returns structured `ThemePalette` tokens for `themeId` (defaults to `gridlock_slate` if unknown).
    static ThemePalette paletteForTheme(const QString& themeId);

    // Returns `ThemePalette` tokens for the currently active workstation theme.
    static ThemePalette activePalette() { return paletteForTheme(instance().activeThemeId()); }

    // Resolves the first installed proportional sans-serif UI font family once per process.
    // Falls back from `Inter`/`Noto Sans`/`Cantarell`/`Ubuntu` to `QFontDatabase::GeneralFont`.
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

    // Bumps the atomic typography cache epoch so subsequent font lookups re-read INI settings.
    static void invalidateTypographyCache() noexcept {
        s_typographyEpoch.fetch_add(1, std::memory_order_relaxed);
    }

    // Returns the active proportional UI font for chrome, labels, trees, and toolbars.
    // Passing `pointSize <= 0` uses the clamped `appearance/ui_font_size` preference (default 10pt).
    static QFont uiFont(qreal pointSize = -1.0) {
        const TypographySnapshot snap = currentTypographySnapshot();
        const qreal effPt = (pointSize > 0.0) ? pointSize : static_cast<qreal>(snap.uiSize);
        QFont font(snap.uiFamily);
        font.setPointSizeF(effPt);
        font.setStyleHint(QFont::SansSerif);
        return font;
    }

    // Returns a sanitized QSS `font-family` fallback stack rooted at the active UI sans font.
    static QString uiFontCssStack() {
        const TypographySnapshot snap = currentTypographySnapshot();
        return buildCssFontStack(snap.uiFamily,
                                 {QStringLiteral("Inter"), QStringLiteral("Noto Sans"),
                                  QStringLiteral("Cantarell"), QStringLiteral("Ubuntu")},
                                 QStringLiteral("sans-serif"));
    }

    // Returns the active fixed-pitch monospace font for code, disassembly, hex, registers, and terminals.
    // Verifies `QFontInfo::fixedPitch()` and falls back to `QFontDatabase::FixedFont` or installed
    // monospace families when the configured family is missing on the host.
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

    // Returns a sanitized QSS `font-family` fallback stack rooted at the active monospace code font.
    static QString codeFontCssStack() {
        const TypographySnapshot snap = currentTypographySnapshot();
        return buildCssFontStack(snap.codeFamily,
                                 {QStringLiteral("JetBrains Mono"), QStringLiteral("Fira Code"),
                                  QStringLiteral("DejaVu Sans Mono")},
                                 QStringLiteral("monospace"));
    }

    // Returns the compiled QSS stylesheet most recently applied to `qApp`.
    QString currentStyleSheet() const { return m_currentStyleSheet; }

    // Returns the on-disk QSS cache path corresponding to `themeId`.
    QString cachedQssFilePath(const QString& themeId) const;

    // Applies `themeName`, inferring light/dark polarity automatically.
    // Pass `persist = false` for live Preferences or UI Showcase previews that revert on cancel.
    void applyTheme(const QString& themeName, bool persist = true);

    // Controls whether `setTheme` writes the chosen theme back to persistent storage.
    enum class ThemePersistence : uint8_t {
        // Persist selection to `QSettings` and `ConfigManager`.
        Persist = 0,
        // Apply in memory only without modifying disk settings (used for live previews).
        Transient = 1
    };

    // Switches the active theme to `themeName` with explicit `polarity` and `persistence`.
    // Recompiles the workstation QSS overlay, updates `QApplication::palette()`, and emits `themeModeChanged`.
    void setTheme(const QString& themeName, ThemePolarity polarity = ThemePolarity::Dark,
                  ThemePersistence persistence = ThemePersistence::Persist);

    // Re-reads theme and font preferences without clobbering workspace theme overrides, then updates `qApp`.
    void applyThemeAndFonts();

    // Persists active theme and typography preferences to `QSettings` and `ConfigManager`.
    void savePersistedTheme() const;

    // Restores the persisted theme from `ConfigManager`/`QSettings`, applies it, and returns its ID.
    QString loadPersistedTheme();

    // Returns true when the active workstation theme has dark polarity.
    bool isDarkMode() const { return m_darkMode; }

    // Switches between dark (`true`) and light (`false`) workstation polarity.
    void setDarkMode(bool dark);

signals:
    // Emitted on the GUI thread whenever the active theme or polarity updates.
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
