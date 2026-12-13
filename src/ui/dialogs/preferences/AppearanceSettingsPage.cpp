/**
 * @file AppearanceSettingsPage.cpp
 * @brief Implementation of Appearance & Typography settings page widget.
 */

#include "AppearanceSettingsPage.hpp"
#include "PreferencesFormHelpers.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QColor>
#include <QFontMetrics>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QPalette>
#include <QSettings>

namespace gridlock::ui {

using prefs_detail::addFormNote;
using prefs_detail::createStandardPageForm;
using prefs_detail::discoverMonospaceFontFamilies;
using prefs_detail::discoverUiSansFontFamilies;

/**
 * @brief Constructs the visual appearance settings page.
 * @param parent Optional parent widget.
 */
AppearanceSettingsPage::AppearanceSettingsPage(QWidget* parent)
    : QWidget(parent) {
    auto* form = createStandardPageForm(this, tr("<b>Appearance & Typography</b>"));

    // Curated workstation theme selector displaying human-readable titles (zero underscores) for all 12 themes.
    m_themeCombo = new QComboBox(this);
    m_themeCombo->setObjectName(QStringLiteral("themeSelectorCombo"));
    const QStringList themeIds =
        gridlock::core::managers::ThemeManager::instance().availableThemeIds();
    for (const QString& id : themeIds) {
        m_themeCombo->addItem(
            gridlock::core::managers::ThemeManager::themeDisplayName(id), id);
    }
    m_themeCombo->setToolTip(
        tr("Select a curated workstation color scheme. Preview updates live; click Apply or OK to save."));
    form->addRow(tr("Color Theme:"), m_themeCombo);

    // Live 5-color swatch preview strip (Canvas, Header, Border, Accent, Text).
    auto* swatchRow = new QHBoxLayout();
    swatchRow->setSpacing(8);
    swatchRow->setContentsMargins(0, 2, 0, 2);
    const QStringList roles = {QStringLiteral("Canvas"), QStringLiteral("Header"),
                               QStringLiteral("Border"), QStringLiteral("Accent"),
                               QStringLiteral("Text")};
    for (int i = 0; i < 5; ++i) {
        auto* box = new QLabel(roles[i], this);
        box->setAlignment(Qt::AlignCenter);
        box->setFixedHeight(26);
        box->setMinimumWidth(82);
        m_swatchBoxes.append(box);
        swatchRow->addWidget(box);
    }
    swatchRow->addStretch(1);
    form->addRow(tr("Palette Swatches:"), swatchRow);

    m_memoryMapColorSchemeCombo = new QComboBox(this);
    m_memoryMapColorSchemeCombo->setObjectName(QStringLiteral("memoryMapColorSchemeCombo"));
    m_memoryMapColorSchemeCombo->addItem(tr("Category & Library Distinct"), QStringLiteral("Distinct"));
    m_memoryMapColorSchemeCombo->addItem(tr("Viridis Scientific"), QStringLiteral("Viridis"));
    m_memoryMapColorSchemeCombo->addItem(tr("Plasma Thermal"), QStringLiteral("Plasma"));
    m_memoryMapColorSchemeCombo->addItem(tr("Ocean Cool-Warm"), QStringLiteral("Ocean"));
    m_memoryMapColorSchemeCombo->addItem(tr("High-Contrast Accessible"), QStringLiteral("HighContrast"));
    m_memoryMapColorSchemeCombo->setToolTip(tr("Color palette used by Memory Profiler treemap and stacked bar."));
    form->addRow(tr("Memory Map Color Scheme:"), m_memoryMapColorSchemeCombo);

    // Keep internal polarity state synchronized automatically with the selected theme.
    m_darkModeCheck = new QCheckBox(this);
    m_darkModeCheck->setVisible(false);

    // File tree presentation density.
    m_fileTreeStyleCombo = new QComboBox(this);
    m_fileTreeStyleCombo->addItems({tr("Compact"), tr("Comfortable"), tr("Large")});
    form->addRow(tr("File Tree Style:"), m_fileTreeStyleCombo);

    // File icon colorization toggle.
    m_colorizeIconsCheck = new QCheckBox(tr("Enable Colorful File Icons"), this);
    form->addRow(QString(), m_colorizeIconsCheck);

    // UI Font Family and Size selectors populated with proportional UI sans fonts.
    m_uiFontFamilyCombo = new QComboBox(this);
    m_uiFontFamilyCombo->setObjectName(QStringLiteral("uiFontFamilyCombo"));
    m_uiFontFamilyCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_uiFontFamilyCombo->setMinimumContentsLength(20);
    m_uiFontFamilyCombo->addItems(discoverUiSansFontFamilies());
    form->addRow(tr("UI Font Family:"), m_uiFontFamilyCombo);

    m_uiFontSizeBox = new QSpinBox(this);
    m_uiFontSizeBox->setObjectName(QStringLiteral("uiFontSizeBox"));
    m_uiFontSizeBox->setRange(7, 32);
    form->addRow(tr("UI Font Size:"), m_uiFontSizeBox);

    // Code / Disassembly Font Family and Size selectors populated with 16+ monospace fonts.
    m_codeFontFamilyCombo = new QComboBox(this);
    m_codeFontFamilyCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_codeFontFamilyCombo->setMinimumContentsLength(20);
    m_codeFontFamilyCombo->addItems(discoverMonospaceFontFamilies());
    form->addRow(tr("Code Font Family:"), m_codeFontFamilyCombo);

    m_codeFontSizeBox = new QSpinBox(this);
    m_codeFontSizeBox->setRange(7, 48);
    form->addRow(tr("Code Font Size:"), m_codeFontSizeBox);

    m_reducedMotionCheck = new QCheckBox(
        tr("Reduce motion (disable smooth scrolling and fade transitions)"), this);
    m_reducedMotionCheck->setObjectName(QStringLiteral("reducedMotionCheck"));
    m_reducedMotionCheck->setToolTip(
        tr("Disables animated dock/tree transitions and UI fade effects so view updates snap immediately."));
    form->addRow(tr("Accessibility:"), m_reducedMotionCheck);

    addFormNote(this, form,
                tr("All color themes, UI fonts, and code/disassembly "
                   "typography scale live upon clicking Apply or OK."));

    // Populate initial state with signals blocked so opening the dialog does not mutate QSS.
    loadFromSettings();

    connect(m_themeCombo, &QComboBox::currentIndexChanged, this, [this](int idx) {
        if (idx < 0) return;
        const QString themeId = m_themeCombo->itemData(idx).toString();
        const bool isDark = gridlock::core::managers::ThemeManager::paletteForTheme(themeId).isDark;
        m_darkModeCheck->blockSignals(true);
        m_darkModeCheck->setChecked(isDark);
        m_darkModeCheck->blockSignals(false);
        gridlock::core::managers::ThemeManager::instance().applyTheme(themeId, false);
        updateSwatchPreview(themeId);
    });
}

void AppearanceSettingsPage::snapshotCurrentTheme() {
    const QString activeId = gridlock::core::managers::ThemeManager::instance().activeThemeId().trimmed();
    m_initialThemeId = activeId.isEmpty() ? selectedTheme() : activeId;
    m_initialUiFontFamily = uiFontFamily();
    m_initialUiFontSize = uiFontSize();
    m_initialCodeFontFamily = codeFontFamily();
    m_initialCodeFontSize = codeFontSize();
}

bool AppearanceSettingsPage::hasAppearanceOrFontChanges() const {
    return selectedTheme() != m_initialThemeId ||
           uiFontFamily() != m_initialUiFontFamily ||
           uiFontSize() != m_initialUiFontSize ||
           codeFontFamily() != m_initialCodeFontFamily ||
           codeFontSize() != m_initialCodeFontSize;
}

void AppearanceSettingsPage::revertThemePreview() {
    if (m_initialThemeId.isEmpty()) return;
    auto& tm = gridlock::core::managers::ThemeManager::instance();
    if (tm.activeThemeId() != m_initialThemeId) {
        tm.applyTheme(m_initialThemeId, false);
    }
    if (m_themeCombo) {
        m_themeCombo->blockSignals(true);
        const int idx = m_themeCombo->findData(m_initialThemeId);
        if (idx >= 0) m_themeCombo->setCurrentIndex(idx);
        m_themeCombo->blockSignals(false);
    }
    if (m_darkModeCheck) {
        m_darkModeCheck->blockSignals(true);
        m_darkModeCheck->setChecked(isDarkMode());
        m_darkModeCheck->blockSignals(false);
    }
    updateSwatchPreview(m_initialThemeId);
}

/**
 * @brief Updates the 5-swatch palette preview boxes (Canvas, Header, Border, Accent, Text)
 *        with clean role text, rounded pill styling, and hex code in tooltip.
 */
void AppearanceSettingsPage::updateSwatchPreview(const QString& themeId) {
    const auto pal = gridlock::core::managers::ThemeManager::paletteForTheme(themeId);
    const QStringList sw = gridlock::core::managers::ThemeManager::themeSwatchColors(themeId);
    const QStringList roles = {QStringLiteral("Canvas"), QStringLiteral("Header"),
                               QStringLiteral("Border"), QStringLiteral("Accent"),
                               QStringLiteral("Text")};
    for (int i = 0; i < m_swatchBoxes.size() && i < sw.size() && i < roles.size(); ++i) {
        const QColor bgColor(sw[i]);
        // Compute perceived luminance L = 0.299*R + 0.587*G + 0.114*B for WCAG contrast.
        const double lum = 0.299 * bgColor.red() + 0.587 * bgColor.green() + 0.114 * bgColor.blue();
        const QString fgHex = (lum >= 145.0) ? pal.contrastDarkTextHex : pal.contrastLightTextHex;
        const QString bdrHex = (lum >= 145.0) ? bgColor.darker(128).name() : bgColor.lighter(145).name();
        const QColor fgColor(fgHex);

        const QFont uiF = gridlock::core::ThemeManager::uiFont();
        const qreal chipPt = (std::max)(8.5, uiF.pointSizeF() - 0.5);
        QFont chipFont = uiF;
        chipFont.setPointSizeF(chipPt);
        chipFont.setWeight(QFont::DemiBold);
        const QFontMetrics chipFm(chipFont);
        const int chipH = (std::max)(26, chipFm.height() + 10);
        const int chipMinW = (std::max)(74, chipFm.horizontalAdvance(roles[i]) + 24);

        // Display ONLY clean role name inside the rounded pill chip, with hex in tooltip.
        m_swatchBoxes[i]->setText(roles[i]);
        m_swatchBoxes[i]->setMinimumHeight(chipH);
        m_swatchBoxes[i]->setMaximumHeight(QWIDGETSIZE_MAX);
        m_swatchBoxes[i]->setMinimumWidth(chipMinW);
        m_swatchBoxes[i]->setMaximumWidth(QWIDGETSIZE_MAX);
        m_swatchBoxes[i]->setStyleSheet(
            QStringLiteral("background-color: %1; color: %2; border: 1px solid %3; "
                           "border-radius: 6px; padding: 3px 10px; "
                           "font-size: %4pt; font-weight: 600;")
                .arg(sw[i], fgHex, bdrHex, QString::number(chipPt, 'g', 4)));
        QPalette swPal = m_swatchBoxes[i]->palette();
        for (auto grp : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
            swPal.setColor(grp, QPalette::WindowText, fgColor);
            swPal.setColor(grp, QPalette::Text, fgColor);
            swPal.setColor(grp, QPalette::ButtonText, fgColor);
            swPal.setColor(grp, QPalette::Window, bgColor);
            swPal.setColor(grp, QPalette::Base, bgColor);
        }
        m_swatchBoxes[i]->setPalette(swPal);
        m_swatchBoxes[i]->setToolTip(QStringLiteral("%1: %2").arg(roles[i], sw[i]));
    }
}

/** @brief Returns the active internal theme identifier selected in the combo box. */
QString AppearanceSettingsPage::selectedTheme() const {
    if (!m_themeCombo) return m_initialThemeId.isEmpty() ? QStringLiteral("gridlock_slate") : m_initialThemeId;
    const QString data = m_themeCombo->currentData().toString();
    return data.isEmpty() ? m_themeCombo->currentText() : data;
}
bool AppearanceSettingsPage::isDarkMode() const {
    if (!m_themeCombo) return m_darkModeCheck ? m_darkModeCheck->isChecked() : true;
    return gridlock::core::managers::ThemeManager::paletteForTheme(selectedTheme()).isDark;
}
QString AppearanceSettingsPage::fileTreeStyle() const { return m_fileTreeStyleCombo->currentText(); }
bool AppearanceSettingsPage::colorizeIcons() const { return m_colorizeIconsCheck->isChecked(); }
QString AppearanceSettingsPage::uiFontFamily() const { return m_uiFontFamilyCombo->currentText(); }
int AppearanceSettingsPage::uiFontSize() const { return m_uiFontSizeBox->value(); }
QString AppearanceSettingsPage::codeFontFamily() const { return m_codeFontFamilyCombo->currentText(); }
int AppearanceSettingsPage::codeFontSize() const { return m_codeFontSizeBox->value(); }
QString AppearanceSettingsPage::memoryMapColorScheme() const {
    return m_memoryMapColorSchemeCombo ? m_memoryMapColorSchemeCombo->currentData().toString()
                                       : QStringLiteral("Distinct");
}
bool AppearanceSettingsPage::reducedMotion() const {
    return m_reducedMotionCheck && m_reducedMotionCheck->isChecked();
}

/** @brief Loads persisted appearance preferences from user settings with signals blocked. */
void AppearanceSettingsPage::loadFromSettings() {
    // Query live active theme ID first (falling back to persisted INI QSettings), plus typography metrics.
    QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    const QString activeId = gridlock::core::managers::ThemeManager::instance().activeThemeId().trimmed();
    const QString theme = !activeId.isEmpty()
                              ? activeId
                              : s.value(QStringLiteral("appearance/theme"), QStringLiteral("gridlock_slate")).toString();
    const QVector<QWidget*> ctrls = {m_darkModeCheck, m_themeCombo, m_fileTreeStyleCombo, m_colorizeIconsCheck,
                                     m_uiFontFamilyCombo, m_uiFontSizeBox, m_codeFontFamilyCombo, m_codeFontSizeBox,
                                     m_memoryMapColorSchemeCombo, m_reducedMotionCheck};
    // Temporarily suppress change signals while populating initial form state.
    for (QWidget* w : ctrls) if (w) w->blockSignals(true);

    int idx = m_themeCombo->findData(theme);
    if (idx < 0) idx = m_themeCombo->findText(theme, Qt::MatchContains);
    if (idx >= 0) m_themeCombo->setCurrentIndex(idx);
    m_darkModeCheck->setChecked(isDarkMode());
    updateSwatchPreview(selectedTheme());

    if (m_memoryMapColorSchemeCombo) {
        const int schemeIdx = m_memoryMapColorSchemeCombo->findData(
            gridlock::core::ConfigManager::instance().memoryMapColorScheme());
        m_memoryMapColorSchemeCombo->setCurrentIndex(schemeIdx >= 0 ? schemeIdx : 0);
    }

    // Restore file tree density, icon colorization, and UI/Code font families and sizes.
    const int ftsIdx = m_fileTreeStyleCombo->findText(
        s.value(QStringLiteral("appearance/file_tree_style"), QStringLiteral("Comfortable")).toString());
    if (ftsIdx >= 0) m_fileTreeStyleCombo->setCurrentIndex(ftsIdx);
    m_colorizeIconsCheck->setChecked(s.value(QStringLiteral("appearance/colorize_icons"), true).toBool());

    const QString savedUiFam =
        s.value(QStringLiteral("appearance/ui_font_family"),
                gridlock::core::managers::ThemeManager::defaultUiFontFamily())
            .toString()
            .trimmed();
    int uiFamIdx = m_uiFontFamilyCombo->findText(savedUiFam, Qt::MatchFixedString);
    if (uiFamIdx < 0 && !savedUiFam.isEmpty()) {
        m_uiFontFamilyCombo->addItem(savedUiFam);
        uiFamIdx = m_uiFontFamilyCombo->count() - 1;
    }
    if (uiFamIdx >= 0) m_uiFontFamilyCombo->setCurrentIndex(uiFamIdx);
    m_uiFontSizeBox->setValue(s.value(QStringLiteral("appearance/ui_font_size"), 10).toInt());

    const QString savedCodeFam =
        s.value(QStringLiteral("appearance/code_font_family"), QStringLiteral("JetBrains Mono"))
            .toString()
            .trimmed();
    int codeFamIdx = m_codeFontFamilyCombo->findText(savedCodeFam, Qt::MatchFixedString);
    if (codeFamIdx < 0 && !savedCodeFam.isEmpty()) {
        m_codeFontFamilyCombo->addItem(savedCodeFam);
        codeFamIdx = m_codeFontFamilyCombo->count() - 1;
    }
    if (codeFamIdx >= 0) m_codeFontFamilyCombo->setCurrentIndex(codeFamIdx);
    m_codeFontSizeBox->setValue(s.value(QStringLiteral("appearance/code_font_size"), 10).toInt());

    if (m_reducedMotionCheck) {
        m_reducedMotionCheck->setChecked(gridlock::core::ConfigManager::instance().reducedMotion());
    }

    for (QWidget* w : ctrls) if (w) w->blockSignals(false);
    m_initialThemeId = theme;
    m_initialUiFontFamily = uiFontFamily();
    m_initialUiFontSize = uiFontSize();
    m_initialCodeFontFamily = codeFontFamily();
    m_initialCodeFontSize = codeFontSize();
}

}  // namespace gridlock::ui
