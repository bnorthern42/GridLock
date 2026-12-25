/**
 * @file TerminalDockWidget.cpp
 * @brief Implementation of the embedded terminal emulator dock widget.
 *
 * Implements shell initialization, monospace typography management, color scheme
 * bindings, and copy/paste/clear ergonomics using QTermWidget when HAVE_QTERMWIDGET6 == 1
 * or a built-in Qt6 QPlainTextEdit + QProcess fallback terminal when HAVE_QTERMWIDGET6 == 0.
 */

#include "TerminalDockWidget.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"

#include <QAction>
#include <QApplication>
#include <QChildEvent>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontInfo>
#include <QPointer>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMenu>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QCryptographicHash>
#include <QPalette>
#include <QSaveFile>
#include <QScrollBar>
#include <QSizePolicy>
#include <QStandardPaths>
#include <QTextCursor>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <csignal>
#if defined(HAVE_QTERMWIDGET6) && HAVE_QTERMWIDGET6
#include <qtermwidget.h>
#endif

namespace gridlock::ui {

namespace {

QVector<QColor> buildAnsi16FromThemePalette(const gridlock::core::managers::ThemeManager::ThemePalette& pal) {
    const QColor c0 = pal.isDark ? QColor(pal.headerHex).darker(115) : QColor(QStringLiteral("#1f2328"));
    const QColor c1(pal.errorHex);
    const QColor c2(pal.successHex);
    const QColor c3(pal.warningHex);
    const QColor c4(pal.accentHex);
    const QColor c5(pal.isDark ? QStringLiteral("#c678dd") : QStringLiteral("#7c3aed"));
    const QColor c6(pal.infoHex);
    const QColor c7 = pal.isDark ? QColor(pal.textHex) : QColor(pal.headerHex).darker(108);

    const auto intense = [&](const QColor& base) {
        return pal.isDark ? base.lighter(118) : base.darker(110);
    };
    return {
        c0, c1, c2, c3, c4, c5, c6, c7,
        QColor(pal.mutedTextHex),
        intense(c1),
        intense(c2),
        intense(c3),
        intense(c4),
        QColor(pal.isDark ? QStringLiteral("#d896ff") : QStringLiteral("#6d28d9")),
        intense(c6),
        QColor(pal.isDark ? pal.contrastLightTextHex : pal.contrastDarkTextHex),
    };
}

QString sanitizeTerminalThemeId(const QString& themeId) {
    QString safeTheme = themeId.trimmed().toLower();
    safeTheme.remove(QRegularExpression(QStringLiteral("[^a-z0-9_-]")));
    if (safeTheme.isEmpty()) safeTheme = QStringLiteral("gridlock_slate");
    return safeTheme;
}

#if defined(HAVE_QTERMWIDGET6) && HAVE_QTERMWIDGET6
QString writeDynamicKonsoleColorScheme(const QString& themeId,
                                       const gridlock::core::managers::ThemeManager::ThemePalette& pal,
                                       const QVector<QColor>& ansi16,
                                       QString* outSchemeFilePath) {
    const QString schemeDir =
        gridlock::core::ConfigManager::cacheDirectory() + QStringLiteral("/terminal_themes");
    QDir().mkpath(schemeDir);
    QTermWidget::addCustomColorSchemeDir(schemeDir);

    const QString safeTheme = sanitizeTerminalThemeId(themeId);

    QByteArray sigInput = (pal.canvasHex + QLatin1Char('|') + pal.textHex + QLatin1Char('|') +
                           pal.accentHex + QLatin1Char('|') + pal.headerHex + QLatin1Char('|') +
                           pal.borderHex)
                              .toUtf8();
    const QString hash8 = QString::fromLatin1(
        QCryptographicHash::hash(sigInput, QCryptographicHash::Sha256).toHex().left(8));
    const QString schemeName = QStringLiteral("GridLock_%1_%2").arg(safeTheme, hash8);
    const QString fileName = schemeName + QStringLiteral(".colorscheme");
    const QString filePath = schemeDir + QLatin1Char('/') + fileName;
    if (outSchemeFilePath) *outSchemeFilePath = filePath;

    if (!QFileInfo::exists(filePath) || QFileInfo(filePath).size() < 64) {
        auto rgb = [](const QColor& c) {
            return QStringLiteral("%1,%2,%3").arg(c.red()).arg(c.green()).arg(c.blue());
        };
        auto section = [&](const QString& name, const QColor& col, bool bold) {
            return QStringLiteral("[%1]\nBold=%2\nColor=%3\nTransparency=false\n\n")
                .arg(name, bold ? QStringLiteral("true") : QStringLiteral("false"), rgb(col));
        };
        const QColor bgCol(pal.canvasHex);
        const QColor fgCol(pal.textHex);
        QString content;
        content.reserve(1600);
        content += section(QStringLiteral("Background"), bgCol, false);
        content += section(QStringLiteral("BackgroundIntense"), bgCol, true);
        for (int i = 0; i < 8 && i < ansi16.size(); ++i) {
            content += section(QStringLiteral("Color%1").arg(i), ansi16[i], false);
            content += section(QStringLiteral("Color%1Intense").arg(i),
                               ansi16.value(i + 8, ansi16[i]), true);
        }
        content += section(QStringLiteral("Foreground"), fgCol, false);
        content += section(QStringLiteral("ForegroundIntense"), fgCol, true);
        content += QStringLiteral("[General]\nDescription=GridLock %1\nOpacity=1\n").arg(safeTheme);

        QSaveFile sf(filePath);
        if (sf.open(QIODevice::WriteOnly | QIODevice::Text)) {
            const QByteArray bytes = content.toUtf8();
            if (sf.write(bytes) == bytes.size()) {
                (void)sf.commit();
            }
        }
    }
    TerminalDockWidget::pruneStaleColorSchemes(schemeDir, safeTheme, fileName);
    return schemeName;
}
#endif

}  // namespace

void TerminalDockWidget::pruneStaleColorSchemes(const QString& schemeDir,
                                                const QString& themeId,
                                                const QString& keepFileName) {
    QDir dir(schemeDir);
    if (!dir.exists()) return;
    const QString prefix = QStringLiteral("GridLock_%1_").arg(sanitizeTerminalThemeId(themeId));
    const QStringList entries = dir.entryList(QStringList{prefix + QStringLiteral("*.colorscheme")}, QDir::Files);
    for (const QString& name : entries) {
        if (name != keepFileName) {
            QFile::remove(dir.filePath(name));
        }
    }
}

void TerminalDockWidget::setColorSchemeOverride(const QString& schemeOverride) {
    const QString trimmed = schemeOverride.trimmed();
    if (trimmed.compare(QStringLiteral("auto"), Qt::CaseInsensitive) == 0) {
        m_explicitColorScheme.clear();
    } else {
        m_explicitColorScheme = trimmed;
    }
    reloadStyle();
}

void TerminalDockWidget::setColorScheme(const QString& scheme) {
    const QString trimmed = scheme.trimmed();
    if (trimmed.isEmpty() || trimmed.compare(QStringLiteral("auto"), Qt::CaseInsensitive) == 0) {
        m_explicitColorScheme.clear();
        reloadStyle();
        return;
    }
    m_explicitColorScheme = trimmed;
    m_colorScheme = trimmed;
#if defined(HAVE_QTERMWIDGET6) && HAVE_QTERMWIDGET6
    if (m_termWidget) {
        m_termWidget->setColorScheme(trimmed);
        m_termWidget->update();
    }
#else
    if (m_fallbackView) {
        const auto pal = gridlock::core::managers::ThemeManager::activePalette();
        m_fallbackView->setStyleSheet(QStringLiteral(
            "QPlainTextEdit#fallbackTerminalView { background-color: %1; color: %2; border: none; padding: 4px; }")
                                          .arg(pal.canvasHex, pal.textHex));
    }
#endif
}

QString TerminalDockWidget::colorScheme() const { return m_colorScheme; }

void TerminalDockWidget::reloadStyle() {
    auto& tm = gridlock::core::managers::ThemeManager::instance();
    const auto pal = gridlock::core::managers::ThemeManager::activePalette();
    m_activeBgColor = QColor(pal.canvasHex);
    m_activeFgColor = QColor(pal.textHex);
    m_activeCursorColor = QColor(pal.accentHex);
    m_activeSelectionBgColor = QColor(pal.selectionBgHex);
    m_activeAnsiColors = buildAnsi16FromThemePalette(pal);

    const QString cfgOverride =
        gridlock::core::ConfigManager::instance().terminalSettings().colorSchemeOverride.trimmed();
    const QString effectiveOverride =
        !m_explicitColorScheme.isEmpty() ? m_explicitColorScheme : cfgOverride;

    QPalette widgetPal = palette();
    for (auto cg : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
        widgetPal.setColor(cg, QPalette::Base, m_activeBgColor);
        widgetPal.setColor(cg, QPalette::Window, m_activeBgColor);
        widgetPal.setColor(cg, QPalette::Text, m_activeFgColor);
        widgetPal.setColor(cg, QPalette::WindowText, m_activeFgColor);
        widgetPal.setColor(cg, QPalette::Highlight, m_activeSelectionBgColor);
        widgetPal.setColor(cg, QPalette::HighlightedText, QColor(pal.selectionTextHex));
    }
    setPalette(widgetPal);

    if (!effectiveOverride.isEmpty() &&
        effectiveOverride.compare(QStringLiteral("auto"), Qt::CaseInsensitive) != 0) {
        m_colorScheme = effectiveOverride;
#if defined(HAVE_QTERMWIDGET6) && HAVE_QTERMWIDGET6
        if (m_termWidget) {
            const QStringList avail = QTermWidget::availableColorSchemes();
            if (avail.contains(effectiveOverride) || QFileInfo::exists(effectiveOverride)) {
                m_termWidget->setColorScheme(effectiveOverride);
                m_termWidget->update();
                return;
            }
        }
#else
        return;
#endif
    }

#if defined(HAVE_QTERMWIDGET6) && HAVE_QTERMWIDGET6
    QString schemeFilePath;
    const QString dynScheme =
        writeDynamicKonsoleColorScheme(tm.activeThemeId(), pal, m_activeAnsiColors, &schemeFilePath);
    m_colorScheme = dynScheme;
    if (m_termWidget) {
        m_termWidget->setPalette(widgetPal);
        m_termWidget->setStyleSheet(QStringLiteral(
            "QTermWidget, QTermWidget QWidget { background-color: %1; color: %2; "
            "selection-background-color: %3; selection-color: %4; "
            "padding: 0px; margin: 0px; border: none; font-family: monospace; }")
                                        .arg(pal.canvasHex, pal.textHex, pal.selectionBgHex,
                                             pal.selectionTextHex));
        const QStringList availSchemes = QTermWidget::availableColorSchemes();
        if (availSchemes.contains(dynScheme)) {
            m_termWidget->setColorScheme(dynScheme);
        } else if (QFileInfo::exists(schemeFilePath)) {
            m_termWidget->setColorScheme(schemeFilePath);
        } else if (!availSchemes.isEmpty()) {
            m_termWidget->setColorScheme(availSchemes.first());
        }
        for (QWidget* child : m_termWidget->findChildren<QWidget*>()) {
            if (!child || child->isWindow() || qobject_cast<QMenu*>(child)) continue;
            child->setPalette(widgetPal);
            child->update();
        }
        m_termWidget->update();
    }
#else
    m_colorScheme = QStringLiteral("GridLock_%1").arg(tm.activeThemeId());
    if (m_fallbackView) {
        m_fallbackView->setPalette(widgetPal);
        m_fallbackView->setStyleSheet(QStringLiteral(
            "QPlainTextEdit#fallbackTerminalView { background-color: %1; color: %2; "
            "selection-background-color: %3; selection-color: %4; border: none; padding: 4px; }")
                                          .arg(pal.canvasHex, pal.textHex, pal.selectionBgHex,
                                               pal.selectionTextHex));
        m_fallbackView->update();
    }
#endif
}

}  // namespace gridlock::ui
