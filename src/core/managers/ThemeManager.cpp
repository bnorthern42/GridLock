/**
 * @file ThemeManager.cpp
 * @brief Implementation of runtime QSS compilation, caching, and theme/typography application.
 */

#include "ThemeManager.hpp"

#include "QtAwesome.h"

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
#include <QIconEngine>
#include <QMainWindow>
#include <QPainter>
#include <QPixmap>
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

QString sanitizeHex6(const QString& hex, const QString& fallbackHex6) {
    const QColor c(hex.trimmed());
    QString h = c.isValid() ? c.name(QColor::HexRgb).toLower() : fallbackHex6;
    h.remove(QLatin1Char('#'));
    return h.size() == 6 ? h : fallbackHex6;
}

void writeChevronSvgIfMissing(const QString& filePath, const QString& strokeHex6, bool isUp) {
    if (QFileInfo::exists(filePath) && QFileInfo(filePath).size() > 32) return;
    const QString pathD = isUp ? QStringLiteral("M2.5 7.75 L6 4.25 L9.5 7.75")
                               : QStringLiteral("M2.5 4.25 L6 7.75 L9.5 4.25");
    const QByteArray svg = QStringLiteral(
                               "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"12\" height=\"12\" viewBox=\"0 0 12 12\">\n"
                               "  <path d=\"%1\" fill=\"none\" stroke=\"#%2\" stroke-width=\"1.75\" "
                               "stroke-linecap=\"round\" stroke-linejoin=\"round\"/>\n"
                               "</svg>\n")
                               .arg(pathD, strokeHex6)
                               .toUtf8();
    QSaveFile sf(filePath);
    if (sf.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (sf.write(svg) == svg.size()) {
            (void)sf.commit();
        }
    }
}

}  // namespace

QString ThemeManager::arrowControlsQssSnippet(const ThemePalette& pal) {
    const QString acssMaterialDir =
        gridlock::core::ConfigManager::configDirectory() + QStringLiteral("/acss/qt_material");
    const QString arrowDir = acssMaterialDir + QStringLiteral("/gridlock");
    QDir().mkpath(arrowDir);
    if (QDir::searchPaths(QStringLiteral("icon")) != QStringList{acssMaterialDir}) {
        QDir::setSearchPaths(QStringLiteral("icon"), {acssMaterialDir});
    }

    const QString normHex = sanitizeHex6(pal.mutedTextHex, pal.isDark ? QStringLiteral("94a3b8") : QStringLiteral("57606a"));
    const QString accHex = sanitizeHex6(pal.accentHex, pal.isDark ? QStringLiteral("528bff") : QStringLiteral("0969da"));
    const QString disHex = sanitizeHex6(pal.disabledTextHex, pal.isDark ? QStringLiteral("5c6370") : QStringLiteral("8c959f"));

    writeChevronSvgIfMissing(arrowDir + QStringLiteral("/arrow_down_%1.svg").arg(normHex), normHex, false);
    writeChevronSvgIfMissing(arrowDir + QStringLiteral("/arrow_down_%1.svg").arg(accHex), accHex, false);
    writeChevronSvgIfMissing(arrowDir + QStringLiteral("/arrow_down_%1.svg").arg(disHex), disHex, false);
    writeChevronSvgIfMissing(arrowDir + QStringLiteral("/arrow_up_%1.svg").arg(normHex), normHex, true);
    writeChevronSvgIfMissing(arrowDir + QStringLiteral("/arrow_up_%1.svg").arg(accHex), accHex, true);
    writeChevronSvgIfMissing(arrowDir + QStringLiteral("/arrow_up_%1.svg").arg(disHex), disHex, true);

    return QStringLiteral(
               "\nQComboBox::drop-down { subcontrol-origin: padding; subcontrol-position: top right; width: 20px; border: none; background: transparent; }\n"
               "QComboBox::down-arrow { image: url(icon:/gridlock/arrow_down_%1.svg); width: 11px; height: 11px; margin-right: 4px; border: none; }\n"
               "QComboBox::down-arrow:hover, QComboBox::down-arrow:focus, QComboBox::down-arrow:on, "
               "QComboBox:hover::down-arrow, QComboBox:focus::down-arrow { image: url(icon:/gridlock/arrow_down_%2.svg); }\n"
               "QComboBox::down-arrow:disabled, QComboBox:disabled::down-arrow { image: url(icon:/gridlock/arrow_down_%3.svg); }\n"
               "QSpinBox::up-arrow, QDoubleSpinBox::up-arrow, QAbstractSpinBox::up-arrow { image: url(icon:/gridlock/arrow_up_%1.svg); width: 9px; height: 9px; border: none; }\n"
               "QSpinBox::up-arrow:hover, QDoubleSpinBox::up-arrow:hover, QAbstractSpinBox::up-arrow:hover, "
               "QSpinBox:focus::up-arrow, QDoubleSpinBox:focus::up-arrow { image: url(icon:/gridlock/arrow_up_%2.svg); }\n"
               "QSpinBox::up-arrow:disabled, QSpinBox::up-arrow:off, QDoubleSpinBox::up-arrow:disabled, QDoubleSpinBox::up-arrow:off, "
               "QAbstractSpinBox::up-arrow:disabled, QAbstractSpinBox::up-arrow:off { image: url(icon:/gridlock/arrow_up_%3.svg); }\n"
               "QSpinBox::down-arrow, QDoubleSpinBox::down-arrow, QAbstractSpinBox::down-arrow { image: url(icon:/gridlock/arrow_down_%1.svg); width: 9px; height: 9px; border: none; }\n"
               "QSpinBox::down-arrow:hover, QDoubleSpinBox::down-arrow:hover, QAbstractSpinBox::down-arrow:hover, "
               "QSpinBox:focus::down-arrow, QDoubleSpinBox:focus::down-arrow { image: url(icon:/gridlock/arrow_down_%2.svg); }\n"
               "QSpinBox::down-arrow:disabled, QSpinBox::down-arrow:off, QDoubleSpinBox::down-arrow:disabled, QDoubleSpinBox::down-arrow:off, "
               "QAbstractSpinBox::down-arrow:disabled, QAbstractSpinBox::down-arrow:off { image: url(icon:/gridlock/arrow_down_%3.svg); }\n"
               "QToolButton::menu-arrow, QToolBar QToolButton::menu-arrow { image: url(icon:/gridlock/arrow_down_%1.svg); width: 9px; height: 9px; }\n"
               "QToolButton::menu-arrow:hover, QToolBar QToolButton::menu-arrow:hover { image: url(icon:/gridlock/arrow_down_%2.svg); }\n"
               "QToolButton::menu-arrow:disabled, QToolBar QToolButton::menu-arrow:disabled { image: url(icon:/gridlock/arrow_down_%3.svg); }\n")
        .arg(normHex, accHex, disHex);
}

namespace {

fa::QtAwesome& sharedQtAwesome() {
    static fa::QtAwesome s_instance;
    static const bool s_initialized = []() { return s_instance.initFontAwesome(); }();
    (void)s_initialized;
    return s_instance;
}

class ThemeAwareFaIconEngine final : public QIconEngine {
public:
    ThemeAwareFaIconEngine(int style, int character, QColor overrideColor)
        : m_style(style), m_character(character), m_overrideColor(std::move(overrideColor)) {}

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State state) override {
        Q_UNUSED(state);
        if (!painter || rect.isEmpty()) return;

        const ThemeManager::ThemePalette pal = ThemeManager::activePalette();
        QColor color;
        if (mode == QIcon::Disabled) {
            color = QColor(pal.disabledTextHex);
        } else if (m_overrideColor.isValid()) {
            color = m_overrideColor;
        } else if (mode == QIcon::Selected) {
            color = QColor(pal.selectionTextHex);
        } else if (mode == QIcon::Active) {
            color = QColor(pal.accentHex);
        } else {
            color = QColor(pal.textHex);
        }

        const int side = (std::max)(1, (std::min)(rect.width(), rect.height()));
        QFont font = sharedQtAwesome().font(m_style, side);
        font.setPixelSize((std::max)(1, qRound(static_cast<qreal>(side) * 0.84)));

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setRenderHint(QPainter::TextAntialiasing, true);
        painter->setFont(font);
        painter->setPen(color);
        const char32_t cp = static_cast<char32_t>(m_character);
        painter->drawText(rect, Qt::AlignCenter, QString::fromUcs4(&cp, 1));
        painter->restore();
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override {
        return scaledPixmap(size, mode, state, 1.0);
    }

    QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State state, qreal scale) override {
        if (size.isEmpty()) return QPixmap();
        const qreal dpr = (scale > 0.0) ? scale : 1.0;
        const QSize pxSize(qRound(size.width() * dpr), qRound(size.height() * dpr));
        QPixmap pm(pxSize);
        pm.setDevicePixelRatio(dpr);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        paint(&p, QRect(QPoint(0, 0), size), mode, state);
        return pm;
    }

    QIconEngine* clone() const override {
        return new ThemeAwareFaIconEngine(m_style, m_character, m_overrideColor);
    }

    QString key() const override {
        return QStringLiteral("GridLockThemeAwareFaIconEngine");
    }

private:
    int m_style = fa::fa_solid;
    int m_character = 0;
    QColor m_overrideColor;
};

struct RoleIconEntry {
    QStringView role;
    int style;
    int character;
};

}  // namespace

QIcon ThemeManager::faIcon(int style, int character, const QColor& overrideColor) {
    (void)sharedQtAwesome();
    return QIcon(new ThemeAwareFaIconEngine(style, character, overrideColor));
}

QIcon ThemeManager::faIcon(int character, const QColor& overrideColor) {
    return faIcon(fa::fa_solid, character, overrideColor);
}

bool ThemeManager::isQtAwesomeReady() {
    const auto& qa = sharedQtAwesome();
    return !qa.fontName(fa::fa_solid).isEmpty() && !qa.fontName(fa::fa_regular).isEmpty();
}

QIcon ThemeManager::iconForRole(QStringView role, const QColor& overrideColor) {
    static constexpr RoleIconEntry kRoles[] = {
        // Execution & Debugger Toolbar
        {u"run",                fa::fa_solid,   fa::fa_play},
        {u"running",            fa::fa_solid,   fa::fa_play},
        {u"continue",           fa::fa_solid,   fa::fa_forward_step},
        {u"pause",              fa::fa_solid,   fa::fa_pause},
        {u"pause_all",          fa::fa_solid,   fa::fa_pause},
        {u"step_over",          fa::fa_solid,   fa::fa_share},
        {u"step_into",          fa::fa_solid,   fa::fa_arrow_down},
        {u"step_out",           fa::fa_solid,   fa::fa_arrow_up},
        {u"run_to_cursor",      fa::fa_solid,   fa::fa_location_crosshairs},
        {u"restart",            fa::fa_solid,   fa::fa_rotate_right},
        {u"stop",               fa::fa_solid,   fa::fa_stop},
        {u"record",             fa::fa_solid,   fa::fa_circle_dot},
        {u"step_back",          fa::fa_solid,   fa::fa_backward_step},
        {u"reverse_continue",   fa::fa_solid,   fa::fa_backward},
        {u"search",             fa::fa_solid,   fa::fa_magnifying_glass},
        {u"zen_mode",           fa::fa_solid,   fa::fa_expand},
        {u"build",              fa::fa_solid,   fa::fa_hammer},
        {u"lightbulb",          fa::fa_solid,   fa::fa_lightbulb},
        {u"lightbulb_subtle",   fa::fa_regular, fa::fa_lightbulb},
        {u"quickfix",           fa::fa_solid,   fa::fa_lightbulb},
        {u"refactor",           fa::fa_solid,   fa::fa_screwdriver_wrench},
        {u"source_action",      fa::fa_solid,   fa::fa_file_import},
        // Window Chrome
        {u"win_minimize",       fa::fa_solid,   fa::fa_minus},
        {u"win_maximize",       fa::fa_regular, fa::fa_square},
        {u"win_restore",        fa::fa_regular, fa::fa_window_restore},
        {u"win_close",          fa::fa_solid,   fa::fa_xmark},
        // Editor Tabs
        {u"tab_close",          fa::fa_solid,   fa::fa_xmark},
        {u"tab_pin",            fa::fa_solid,   fa::fa_thumbtack},
        {u"tab_dirty",          fa::fa_solid,   fa::fa_circle},
        // Docks & Panels
        {u"project_files",      fa::fa_solid,   fa::fa_folder_tree},
        {u"variables",          fa::fa_solid,   fa::fa_cubes},
        {u"call_stack",         fa::fa_solid,   fa::fa_layer_group},
        {u"breakpoints",        fa::fa_solid,   fa::fa_circle_dot},
        {u"terminal",           fa::fa_solid,   fa::fa_terminal},
        {u"build_output",       fa::fa_solid,   fa::fa_hammer},
        {u"gdb_console",        fa::fa_solid,   fa::fa_code},
        {u"expression_eval",    fa::fa_solid,   fa::fa_calculator},
        {u"find_in_files",      fa::fa_solid,   fa::fa_magnifying_glass},
        {u"reference_manual",   fa::fa_solid,   fa::fa_book},
        {u"spack_manager",      fa::fa_solid,   fa::fa_boxes_stacked},
        {u"disassembly",        fa::fa_solid,   fa::fa_microchip},
        {u"memory_view",        fa::fa_solid,   fa::fa_memory},
        {u"registers",          fa::fa_solid,   fa::fa_table_cells},
        {u"active_panels",      fa::fa_solid,   fa::fa_table_columns},
        {u"reset_layout",       fa::fa_solid,   fa::fa_arrows_rotate},
        // Project Explorer Files & Folders
        {u"folder",             fa::fa_solid,   fa::fa_folder},
        {u"folder_open",        fa::fa_solid,   fa::fa_folder_open},
        {u"folder_src",         fa::fa_solid,   fa::fa_folder_open},
        {u"file_cpp",           fa::fa_solid,   fa::fa_file_code},
        {u"file_header",        fa::fa_regular, fa::fa_file_code},
        {u"file_fortran",       fa::fa_solid,   fa::fa_square_root_variable},
        {u"file_python",        fa::fa_brands,  fa::fa_python},
        {u"file_build",         fa::fa_solid,   fa::fa_gears},
        {u"file_script",        fa::fa_solid,   fa::fa_terminal},
        {u"file_doc",           fa::fa_regular, fa::fa_file_lines},
        {u"file_data",          fa::fa_solid,   fa::fa_database},
        {u"file_binary",        fa::fa_solid,   fa::fa_cube},
        {u"file_generic",       fa::fa_regular, fa::fa_file},
        // Preferences Categories
        {u"pref_appearance",    fa::fa_solid,   fa::fa_palette},
        {u"pref_editor",        fa::fa_solid,   fa::fa_pen_to_square},
        {u"pref_keybindings",   fa::fa_solid,   fa::fa_keyboard},
        {u"pref_debugger",      fa::fa_solid,   fa::fa_bug},
        {u"pref_hpc",           fa::fa_solid,   fa::fa_server},
        {u"pref_terminal",      fa::fa_solid,   fa::fa_terminal},
        {u"pref_docsets",       fa::fa_solid,   fa::fa_book_open},
        {u"pref_toolbar",       fa::fa_solid,   fa::fa_sliders},
        {u"pref_docks",         fa::fa_solid,   fa::fa_table_columns},
        {u"pref_plugins",       fa::fa_solid,   fa::fa_plug},
    };
    for (const auto& entry : kRoles) {
        if (entry.role == role) {
            return faIcon(entry.style, entry.character, overrideColor);
        }
    }
    return faIcon(fa::fa_solid, fa::fa_circle_question, overrideColor);
}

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
    const QStringList activeSwatches = themeSwatchColors(m_activeThemeId);
    const ThemePalette activePal = paletteForTheme(m_activeThemeId);
    (void)arrowControlsQssSnippet(activePal);
    const QString qssCacheFile = cachedQssFilePath(m_activeThemeId);
    const QString fontTag = QStringLiteral("/* gridlock-font:%1:%2:%3:%4:%5:%6:v17.0 */\n")
                                .arg(uiFontFamily)
                                .arg(uiFontSize)
                                .arg(activeCodeFont.family().trimmed())
                                .arg(qRound(activeCodeFont.pointSizeF() > 0.0 ? activeCodeFont.pointSizeF() : 10.0))
                                .arg(activeSwatches.join(QLatin1Char(',')))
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

    const auto sameUiFont = [](const QFont& a, const QFont& b) {
        return a.family() == b.family() &&
               qFuzzyCompare(a.pointSizeF() > 0.0 ? a.pointSizeF() : 10.0,
                             b.pointSizeF() > 0.0 ? b.pointSizeF() : 10.0) &&
               a.weight() == b.weight();
    };
    bool shouldEmitThemeChanged = true;
    if (qApp) {
        const bool swatchesChanged = (qApp->property("gridlock_swatch_colors").toStringList() != activeSwatches);
        const bool themeOrQssChanged = (qApp->property("gridlock_active_theme").toString() != m_activeThemeId) ||
                                       swatchesChanged ||
                                       (qApp->styleSheet() != m_currentStyleSheet);
        const bool fontNeedsSync = !sameUiFont(qApp->font(), activeUiFont);
        shouldEmitThemeChanged = themeOrQssChanged || fontNeedsSync;
        qApp->setProperty("gridlock_active_theme", m_activeThemeId);
        qApp->setProperty("gridlock_dark_mode", m_darkMode);
        qApp->setProperty("gridlock_swatch_colors", activeSwatches);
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
        emit themeChanged(m_activeThemeId);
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
