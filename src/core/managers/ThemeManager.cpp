/**
 * @file ThemeManager.cpp
 * @brief Implementation of runtime QSS compilation, caching, and theme/typography application.
 */

#include "ThemeManager.hpp"

#include "../Version.hpp"
#include "ConfigManager.hpp"
#include "ThemePalettes.hpp"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QMap>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QWidget>

#include "QtAdvancedStylesheet.h"

namespace gridlock::core::managers {

ThemeManager& ThemeManager::instance() {
    static ThemeManager instance;
    return instance;
}

ThemeManager::ThemeManager()
    : m_advancedStylesheet(std::make_unique<acss::QtAdvancedStylesheet>()) {}

ThemeManager::~ThemeManager() = default;

void ThemeManager::initialize() {
    loadPersistedTheme();
}

QString ThemeManager::cachedQssFilePath(const QString& themeId) const {
    const QString acssDir = gridlock::core::ConfigManager::configDirectory() + QStringLiteral("/acss");
    QString safeId = themeId.trimmed();
    safeId.remove(QRegularExpression(QStringLiteral("[^A-Za-z0-9_-]")));
    if (safeId.isEmpty()) safeId = QStringLiteral("gridlock_slate");
    return acssDir + QStringLiteral("/%1-%2.qss").arg(safeId, gridlock::core::Version::getString());
}

QStringList ThemeManager::getAvailableThemes() const { return availableThemeIds(); }

void ThemeManager::applyTheme(const QString& themeName, bool persist) {
    const QString id = themeName.trimmed();
    const bool isLight = id.contains(QStringLiteral("light"), Qt::CaseInsensitive) ||
                         id.contains(QStringLiteral("latte"), Qt::CaseInsensitive);
    setTheme(id, !isLight, persist);
}

void ThemeManager::setTheme(const QString& themeName, bool isDark, bool persist) {
    if (themeName.trimmed().isEmpty()) return;
    m_activeThemeId = themeName.trimmed();
    const bool isLightTheme = m_activeThemeId.contains(QStringLiteral("light"), Qt::CaseInsensitive) ||
                              m_activeThemeId.contains(QStringLiteral("latte"), Qt::CaseInsensitive);
    m_darkMode = isDark && !isLightTheme;

    QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    const int uiFontSize = s.value(QStringLiteral("appearance/ui_font_size"), 11).toInt();
    const QString uiFontFamily = s.value(QStringLiteral("appearance/ui_font_family"), QString()).toString();
    const QString acssDir = gridlock::core::ConfigManager::configDirectory() + QStringLiteral("/acss");

    const QString acssTheme = m_darkMode ? QStringLiteral("dark_teal") : QStringLiteral("light_blue");
    const QString svgThemeDir = acssDir + QStringLiteral("/qt_material/") + acssTheme;
    const QString qssCacheFile = cachedQssFilePath(m_activeThemeId);
    const QString fontTag = QStringLiteral("/* gridlock-font:%1:%2:v3 */\n").arg(uiFontFamily.trimmed()).arg(uiFontSize);

    bool loadedFromDiskCache = false;
    if (QFileInfo::exists(qssCacheFile) && QFileInfo(qssCacheFile).size() > 0 && QDir(svgThemeDir).exists()) {
        QFile cf(qssCacheFile);
        if (cf.open(QIODevice::ReadOnly)) {
            const QString cached = QString::fromUtf8(cf.readAll());
            if (cached.startsWith(fontTag)) {
                m_currentStyleSheet = cached;
                loadedFromDiskCache = true;
            }
        }
    }

    if (!loadedFromDiskCache) {
        if (m_advancedStylesheet && m_advancedStylesheet->outputDirPath().isEmpty()) {
            m_advancedStylesheet->setStylesDirPath(QStringLiteral(":/styles"));
            m_advancedStylesheet->setOutputDirPath(acssDir);
            m_advancedStylesheet->setCurrentStyle(QStringLiteral("qt_material"));
        }
        static QMap<QString, QString> s_acssCache;
        QString baseAcss;
        if (m_advancedStylesheet) {
            const QString cacheKey = acssTheme + QLatin1Char(':') + QString::number(uiFontSize);
            if (s_acssCache.contains(cacheKey)) {
                baseAcss = s_acssCache.value(cacheKey);
            } else if (m_advancedStylesheet->themes().contains(acssTheme) ||
                       m_advancedStylesheet->themes().contains(acssTheme + ".xml")) {
                m_advancedStylesheet->setCurrentTheme(
                    m_advancedStylesheet->themes().contains(acssTheme + ".xml") ? acssTheme + ".xml" : acssTheme);
                m_advancedStylesheet->setThemeVariableValue("font_size", QString("%1pt").arg(uiFontSize));
                m_advancedStylesheet->updateStylesheet();
                baseAcss = m_advancedStylesheet->styleSheet();
                s_acssCache.insert(cacheKey, baseAcss);
            }
        }
        m_currentStyleSheet =
            fontTag + detail::buildDynamicWorkstationQss(baseAcss, m_darkMode, uiFontSize, uiFontFamily, m_activeThemeId);
        if (!m_currentStyleSheet.isEmpty()) {
            QDir().mkpath(acssDir);
            QSaveFile cf(qssCacheFile);
            if (cf.open(QIODevice::WriteOnly | QIODevice::Text)) {
                const QByteArray bytes = m_currentStyleSheet.toUtf8();
                if (cf.write(bytes) == bytes.size()) {
                    (void)cf.commit();
                }
            }
        }
    }

    const ThemePalette activePal = paletteForTheme(m_activeThemeId);
    detail::applyApplicationPalette(activePal);
    if (qApp) {
        const bool themeOrQssChanged = (qApp->property("gridlock_active_theme").toString() != m_activeThemeId) ||
                                       (qApp->styleSheet() != m_currentStyleSheet);
        qApp->setProperty("gridlock_active_theme", m_activeThemeId);
        qApp->setProperty("gridlock_dark_mode", m_darkMode);
        qApp->setProperty("gridlock_swatch_colors", themeSwatchColors(m_activeThemeId));
        if (themeOrQssChanged) {
            if (qApp->styleSheet() != m_currentStyleSheet) {
                qApp->setStyleSheet(m_currentStyleSheet);
            }
            detail::applyApplicationPalette(activePal);
            for (QWidget* w : QApplication::allWidgets()) {
                if (w && w->metaObject()->indexOfMethod("reloadStyle()") >= 0) {
                    QMetaObject::invokeMethod(w, "reloadStyle", Qt::DirectConnection);
                }
            }
        }
    }
    if (persist) savePersistedTheme();
    emit themeModeChanged(m_darkMode);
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
    QString themeId = gridlock::core::ConfigManager::instance().getThemeName();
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
        if (m_activeThemeId != themeId.trimmed() || m_currentStyleSheet.isEmpty()) {
            applyTheme(themeId, false);
        }
    }
    return m_activeThemeId;
}

void ThemeManager::setDarkMode(bool dark) {
    m_darkMode = dark;
    const bool currentlyLight = m_activeThemeId.contains(QStringLiteral("light"), Qt::CaseInsensitive) ||
                                m_activeThemeId.contains(QStringLiteral("latte"), Qt::CaseInsensitive);
    if (!dark && !currentlyLight) m_activeThemeId = QStringLiteral("daylight_light");
    else if (dark && currentlyLight) m_activeThemeId = QStringLiteral("gridlock_slate");
    setTheme(m_activeThemeId, dark);
}

void ThemeManager::applyThemeAndFonts() {
    QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    const QString savedTheme = s.value(QStringLiteral("appearance/theme"), QStringLiteral("gridlock_slate")).toString();
    const int uiFontSize = s.value(QStringLiteral("appearance/ui_font_size"), 11).toInt();
    const QString uiFontFamily = s.value(QStringLiteral("appearance/ui_font_family"), QString()).toString();
    applyTheme(savedTheme);
    if (qApp) {
        QFont appFont = qApp->font();
        if (!uiFontFamily.trimmed().isEmpty()) appFont.setFamily(uiFontFamily.trimmed());
        appFont.setPointSize(uiFontSize);
        qApp->setFont(appFont);
    }
}

}  // namespace gridlock::core::managers
