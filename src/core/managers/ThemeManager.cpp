/**
 * @file ThemeManager.cpp
 * @brief Implementation of runtime QSS compilation, caching, and theme/typography application.
 */

#include "ThemeManager.hpp"

#include "../Version.hpp"
#include "../../ui/style/WorkstationProxyStyle.hpp"
#include "ConfigManager.hpp"
#include "ThemePalettes.hpp"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QHash>
#include <QMainWindow>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QTimer>
#include <QWidget>

#include "QtAdvancedStylesheet.h"

namespace gridlock::core::managers {

namespace {

bool allReferencedSvgsExist(const QString& acssMaterialDir, const QString& qssText) {
    if (!QDir(acssMaterialDir + QStringLiteral("/primary")).exists() ||
        !QDir(acssMaterialDir + QStringLiteral("/disabled")).exists()) {
        return false;
    }
    static const QRegularExpression kIconUrlRe(
        QStringLiteral(R"re(icon:/([^)"'\s;]+\.svg))re"));
    QSet<QString> checked;
    auto it = kIconUrlRe.globalMatch(qssText);
    while (it.hasNext()) {
        const QString relPath = it.next().captured(1);
        if (relPath.startsWith(QLatin1Char('/')) || relPath.contains(QStringLiteral(".."))) {
            return false;
        }
        if (checked.contains(relPath)) continue;
        checked.insert(relPath);
        if (!QFileInfo::exists(acssMaterialDir + QLatin1Char('/') + relPath)) {
            return false;
        }
    }
    return !checked.isEmpty() ||
           QFileInfo::exists(acssMaterialDir + QStringLiteral("/primary/close.svg"));
}

}  // namespace

ThemeManager& ThemeManager::instance() {
    static ThemeManager instance;
    return instance;
}

ThemeManager::ThemeManager()
    : m_advancedStylesheet(std::make_unique<acss::QtAdvancedStylesheet>()) {}

ThemeManager::~ThemeManager() = default;

void ThemeManager::initialize() {
    gridlock::ui::WorkstationProxyStyle::ensureInstalled();
    loadPersistedTheme();
}

QString ThemeManager::cachedQssFilePath(const QString& themeId) const {
    const QString acssDir = gridlock::core::ConfigManager::configDirectory() + QStringLiteral("/acss");
    QString safeId = themeId.trimmed();
    safeId.remove(QRegularExpression(QStringLiteral("[^A-Za-z0-9_-]")));
    if (safeId.isEmpty()) safeId = QStringLiteral("gridlock_slate");
    return acssDir + QStringLiteral("/%1-%2.qss").arg(safeId, gridlock::core::Version::string());
}


void ThemeManager::applyTheme(const QString& themeName, bool persist) {
    const QString id = themeName.trimmed();
    setTheme(id, isLightTheme(id) ? ThemePolarity::Light : ThemePolarity::Dark,
             persist ? ThemePersistence::Persist : ThemePersistence::Transient);
}

void ThemeManager::clearInMemoryStyleCache() {
    m_compiledQssCache.clear();
    m_acssCache.clear();
    m_currentStyleSheet.clear();
    m_lastThemeLoadedFromCache = false;
    m_lastThemeLoadedFromDiskCache = false;
}

void ThemeManager::setTheme(const QString& themeName, ThemePolarity polarity, ThemePersistence persistence) {
    if (themeName.trimmed().isEmpty()) return;
    gridlock::ui::WorkstationProxyStyle::ensureInstalled();
    invalidateTypographyCache();
    m_activeThemeId = themeName.trimmed();
    m_darkMode = (polarity == ThemePolarity::Dark) && !isLightTheme(m_activeThemeId);

    const QFont activeUiFont = uiFont();
    const QFont activeCodeFont = codeFont();
    const int uiFontSize = qRound(activeUiFont.pointSizeF() > 0.0 ? activeUiFont.pointSizeF() : 10.0);
    const QString uiFontFamily = activeUiFont.family().trimmed();
    const QString uiStack = uiFontCssStack();
    const QString codeStack = codeFontCssStack();
    const QString acssDir = gridlock::core::ConfigManager::configDirectory() + QStringLiteral("/acss");

    const QString acssTheme = m_darkMode ? QStringLiteral("dark_teal") : QStringLiteral("light_blue");
    const QString acssMaterialDir = acssDir + QStringLiteral("/qt_material");
    const QString qssCacheFile = cachedQssFilePath(m_activeThemeId);
    const QString fontTag = QStringLiteral("/* gridlock-font:%1:%2:%3:%4:%5:v16.1 */\n")
                                .arg(uiFontFamily)
                                .arg(uiFontSize)
                                .arg(activeCodeFont.family().trimmed())
                                .arg(qRound(activeCodeFont.pointSizeF() > 0.0 ? activeCodeFont.pointSizeF() : 10.0))
                                .arg(gridlock::core::Version::string());

    const QString compiledKey =
        acssDir + QLatin1Char('|') + fontTag + m_activeThemeId + (m_darkMode ? QLatin1String(":1") : QLatin1String(":0"));

    bool loadedFromMemoryOrDisk = false;
    m_lastThemeLoadedFromCache = false;
    m_lastThemeLoadedFromDiskCache = false;
    if (const auto memIt = m_compiledQssCache.constFind(compiledKey);
        memIt != m_compiledQssCache.constEnd() && allReferencedSvgsExist(acssMaterialDir, memIt.value())) {
        m_currentStyleSheet = memIt.value();
        loadedFromMemoryOrDisk = true;
        m_lastThemeLoadedFromCache = true;
    } else if (QFileInfo::exists(qssCacheFile) && QFileInfo(qssCacheFile).size() > 0) {
        QFile cf(qssCacheFile);
        if (cf.open(QIODevice::ReadOnly)) {
            const QString cached = QString::fromUtf8(cf.readAll());
            if (cached.startsWith(fontTag) && allReferencedSvgsExist(acssMaterialDir, cached)) {
                m_currentStyleSheet = cached;
                m_compiledQssCache.insert(compiledKey, cached);
                loadedFromMemoryOrDisk = true;
                m_lastThemeLoadedFromCache = true;
                m_lastThemeLoadedFromDiskCache = true;
            }
        }
    }

    if (!loadedFromMemoryOrDisk) {
        if (m_advancedStylesheet && m_advancedStylesheet->outputDirPath() != acssDir) {
            m_advancedStylesheet->setStylesDirPath(QStringLiteral(":/styles"));
            m_advancedStylesheet->setOutputDirPath(acssDir);
            m_advancedStylesheet->setCurrentStyle(QStringLiteral("qt_material"));
        }
        QString baseAcss;
        if (m_advancedStylesheet) {
            const QString cacheKey = acssDir + QLatin1Char('|') + acssTheme + QLatin1Char(':') + QString::number(uiFontSize);
            if (m_acssCache.contains(cacheKey) && allReferencedSvgsExist(acssMaterialDir, m_acssCache.value(cacheKey))) {
                baseAcss = m_acssCache.value(cacheKey);
            } else if (m_advancedStylesheet->themes().contains(acssTheme) ||
                       m_advancedStylesheet->themes().contains(acssTheme + ".xml")) {
                m_advancedStylesheet->setCurrentTheme(
                    m_advancedStylesheet->themes().contains(acssTheme + ".xml") ? acssTheme + ".xml" : acssTheme);
                m_advancedStylesheet->setThemeVariableValue("font_size", QString("%1pt").arg(uiFontSize));
                m_advancedStylesheet->updateStylesheet();
                baseAcss = m_advancedStylesheet->styleSheet();
                m_acssCache.insert(cacheKey, baseAcss);
            }
        }
        m_currentStyleSheet =
            fontTag + detail::buildDynamicWorkstationQss(baseAcss, m_darkMode, uiFontSize, uiStack, codeStack, m_activeThemeId);
        if (!m_currentStyleSheet.isEmpty()) {
            m_compiledQssCache.insert(compiledKey, m_currentStyleSheet);
        }
    }

    if (!m_currentStyleSheet.isEmpty() && (!loadedFromMemoryOrDisk || !QFileInfo::exists(qssCacheFile))) {
        QDir().mkpath(acssDir);
        QSaveFile cf(qssCacheFile);
        if (cf.open(QIODevice::WriteOnly | QIODevice::Text)) {
            const QByteArray bytes = m_currentStyleSheet.toUtf8();
            if (cf.write(bytes) == bytes.size()) {
                (void)cf.commit();
            }
        }
    }

    // Register Qt's "icon:" resource search path before applying QSS so url(icon:/primary|disabled/*.svg)
    // resolves under <acssDir>/qt_material instead of <cwd>/icon:/... on warm cache hits.
    QDir::setSearchPaths(QStringLiteral("icon"), {acssMaterialDir});

    const ThemePalette activePal = paletteForTheme(m_activeThemeId);
    const auto sameUiFont = [](const QFont& a, const QFont& b) {
        return a.family() == b.family() &&
               qFuzzyCompare(a.pointSizeF() > 0.0 ? a.pointSizeF() : 10.0,
                             b.pointSizeF() > 0.0 ? b.pointSizeF() : 10.0) &&
               a.weight() == b.weight();
    };
    bool shouldEmitThemeChanged = true;
    if (qApp) {
        const bool themeOrQssChanged = (qApp->property("gridlock_active_theme").toString() != m_activeThemeId) ||
                                       (qApp->styleSheet() != m_currentStyleSheet);
        const bool fontNeedsSync = !sameUiFont(qApp->font(), activeUiFont);
        shouldEmitThemeChanged = themeOrQssChanged || fontNeedsSync;
        qApp->setProperty("gridlock_active_theme", m_activeThemeId);
        qApp->setProperty("gridlock_dark_mode", m_darkMode);
        qApp->setProperty("gridlock_swatch_colors", themeSwatchColors(m_activeThemeId));
        if (fontNeedsSync) {
            QGuiApplication::setFont(activeUiFont);
            qApp->setFont(activeUiFont);
        }
        if (themeOrQssChanged) {
            detail::applyApplicationPalette(activePal);
            if (qApp->styleSheet() != m_currentStyleSheet) {
                qApp->setStyleSheet(m_currentStyleSheet);
            }
            if (!sameUiFont(qApp->font(), activeUiFont)) {
                QGuiApplication::setFont(activeUiFont);
                qApp->setFont(activeUiFont);
            }
            for (QWidget* w : QApplication::allWidgets()) {
                if (!w || w->metaObject()->indexOfMethod("reloadStyle()") < 0) continue;
                // Skip MainWindow and its child docks/views here: MainWindow::propagateThemeToAllWidgets()
                // runs once via themeModeChanged below and refreshes its entire dock/view hierarchy cleanly.
                if (qobject_cast<QMainWindow*>(w) || qobject_cast<QMainWindow*>(w->window())) continue;
                QMetaObject::invokeMethod(w, "reloadStyle", Qt::DirectConnection);
            }
            static uint64_t s_fontApplySeq = 0;
            const uint64_t seq = ++s_fontApplySeq;
            QTimer::singleShot(0, this, [seq, activeUiFont, sameUiFont]() {
                if (qApp && s_fontApplySeq == seq && !sameUiFont(qApp->font(), activeUiFont)) {
                    QGuiApplication::setFont(activeUiFont);
                    qApp->setFont(activeUiFont);
                }
            });
        }
    } else {
        detail::applyApplicationPalette(activePal);
    }
    if (persistence == ThemePersistence::Persist) savePersistedTheme();
    if (shouldEmitThemeChanged) {
        emit themeModeChanged(m_darkMode);
    }
}

void ThemeManager::savePersistedTheme() const {
    if (m_activeThemeId.trimmed().isEmpty()) return;
    const QString id = m_activeThemeId.trimmed();
    QSettings ws(gridlock::core::ConfigManager::workstationSettingsPath(), QSettings::IniFormat);
    ws.setValue(QStringLiteral("appearance/theme_id"), id);
    ws.setValue(QStringLiteral("appearance/theme"), id);
    ws.setValue(QStringLiteral("appearance/dark_mode"), m_darkMode);

    QSettings ds(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    ds.setValue(QStringLiteral("appearance/theme_id"), id);
    ds.setValue(QStringLiteral("appearance/theme"), id);
    ds.setValue(QStringLiteral("appearance/dark_mode"), m_darkMode);

    gridlock::core::ConfigManager::instance().setThemeName(id);
}

QString ThemeManager::loadPersistedTheme() {
    QString themeId = gridlock::core::ConfigManager::instance().themeName();
    if (themeId.trimmed().isEmpty()) {
        QSettings ws(gridlock::core::ConfigManager::workstationSettingsPath(), QSettings::IniFormat);
        QString sVal = ws.value(QStringLiteral("appearance/theme_id")).toString();
        if (!sVal.trimmed().isEmpty()) {
            themeId = sVal;
        } else {
            QSettings ds(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
            sVal = ds.value(QStringLiteral("appearance/theme_id"),
                            ds.value(QStringLiteral("appearance/theme"), QStringLiteral("gridlock_slate"))).toString();
            if (!sVal.trimmed().isEmpty()) themeId = sVal;
        }
    }
    if (!themeId.trimmed().isEmpty()) {
        const QString acssMaterialDir =
            gridlock::core::ConfigManager::configDirectory() + QStringLiteral("/acss/qt_material");
        if (m_activeThemeId != themeId.trimmed() || m_currentStyleSheet.isEmpty() ||
            QDir::searchPaths(QStringLiteral("icon")) != QStringList{acssMaterialDir}) {
            applyTheme(themeId, false);
        }
    }
    return m_activeThemeId;
}

void ThemeManager::setDarkMode(bool dark) {
    m_darkMode = dark;
    const ThemePolarity targetPolarity = dark ? ThemePolarity::Dark : ThemePolarity::Light;
    if (polarityForTheme(m_activeThemeId) != targetPolarity) {
        m_activeThemeId = themeIdString(dark ? BuiltinThemeId::GridlockSlate : BuiltinThemeId::DaylightLight);
    }
    setTheme(m_activeThemeId, targetPolarity);
}

ThemePolarity ThemeManager::polarityForTheme(QStringView themeId) {
    return isLightTheme(themeId.toString()) ? ThemePolarity::Light : ThemePolarity::Dark;
}

std::optional<BuiltinThemeId> ThemeManager::builtinThemeFromString(QStringView themeId) noexcept {
    if (themeId == u"gridlock_slate") return BuiltinThemeId::GridlockSlate;
    if (themeId == u"gridlock_obsidian") return BuiltinThemeId::GridlockObsidian;
    if (themeId == u"gridlock_cobalt") return BuiltinThemeId::GridlockCobalt;
    if (themeId == u"tokyo_night") return BuiltinThemeId::TokyoNight;
    if (themeId == u"dracula") return BuiltinThemeId::Dracula;
    if (themeId == u"nord_dark") return BuiltinThemeId::NordDark;
    if (themeId == u"one_dark_pro") return BuiltinThemeId::OneDarkPro;
    if (themeId == u"catppuccin_mocha") return BuiltinThemeId::CatppuccinMocha;
    if (themeId == u"gruvbox_dark") return BuiltinThemeId::GruvboxDark;
    if (themeId == u"monokai_pro") return BuiltinThemeId::MonokaiPro;
    if (themeId == u"solarized_dark") return BuiltinThemeId::SolarizedDark;
    if (themeId == u"high_contrast_dark") return BuiltinThemeId::HighContrastDark;
    if (themeId == u"terminal_amber") return BuiltinThemeId::TerminalAmber;
    if (themeId == u"daylight_light") return BuiltinThemeId::DaylightLight;
    if (themeId == u"solarized_light") return BuiltinThemeId::SolarizedLight;
    if (themeId == u"github_light") return BuiltinThemeId::GitHubLight;
    if (themeId == u"catppuccin_latte") return BuiltinThemeId::CatppuccinLatte;
    if (themeId == u"paper_nord") return BuiltinThemeId::PaperNord;
    if (themeId == u"high_contrast_light") return BuiltinThemeId::HighContrastLight;
    return std::nullopt;
}

QString ThemeManager::themeIdString(BuiltinThemeId id) {
    switch (id) {
        case BuiltinThemeId::GridlockSlate:     return QStringLiteral("gridlock_slate");
        case BuiltinThemeId::GridlockObsidian:  return QStringLiteral("gridlock_obsidian");
        case BuiltinThemeId::GridlockCobalt:    return QStringLiteral("gridlock_cobalt");
        case BuiltinThemeId::TokyoNight:        return QStringLiteral("tokyo_night");
        case BuiltinThemeId::Dracula:           return QStringLiteral("dracula");
        case BuiltinThemeId::NordDark:          return QStringLiteral("nord_dark");
        case BuiltinThemeId::OneDarkPro:        return QStringLiteral("one_dark_pro");
        case BuiltinThemeId::CatppuccinMocha:   return QStringLiteral("catppuccin_mocha");
        case BuiltinThemeId::GruvboxDark:       return QStringLiteral("gruvbox_dark");
        case BuiltinThemeId::MonokaiPro:        return QStringLiteral("monokai_pro");
        case BuiltinThemeId::SolarizedDark:     return QStringLiteral("solarized_dark");
        case BuiltinThemeId::HighContrastDark:  return QStringLiteral("high_contrast_dark");
        case BuiltinThemeId::TerminalAmber:     return QStringLiteral("terminal_amber");
        case BuiltinThemeId::DaylightLight:     return QStringLiteral("daylight_light");
        case BuiltinThemeId::SolarizedLight:    return QStringLiteral("solarized_light");
        case BuiltinThemeId::GitHubLight:       return QStringLiteral("github_light");
        case BuiltinThemeId::CatppuccinLatte:   return QStringLiteral("catppuccin_latte");
        case BuiltinThemeId::PaperNord:         return QStringLiteral("paper_nord");
        case BuiltinThemeId::HighContrastLight: return QStringLiteral("high_contrast_light");
    }
    return QStringLiteral("gridlock_slate");
}

void ThemeManager::applyThemeAndFonts() {
    invalidateTypographyCache();
    QString resolvedTheme = gridlock::core::ConfigManager::instance().themeName().trimmed();
    if (resolvedTheme.isEmpty()) resolvedTheme = m_activeThemeId.trimmed();
    if (resolvedTheme.isEmpty()) resolvedTheme = QStringLiteral("gridlock_slate");
    applyTheme(resolvedTheme, /*persist=*/false);
    if (qApp) {
        const QFont f = uiFont();
        if (qApp->font().family() != f.family() ||
            !qFuzzyCompare(qApp->font().pointSizeF() > 0.0 ? qApp->font().pointSizeF() : 10.0,
                           f.pointSizeF() > 0.0 ? f.pointSizeF() : 10.0) ||
            qApp->font().weight() != f.weight()) {
            QGuiApplication::setFont(f);
            qApp->setFont(f);
        }
    }
}

}  // namespace gridlock::core::managers
