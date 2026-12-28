/**
 * @file AppearanceSettingsPage.cpp
 * @brief Implementation of Appearance & Typography settings page widget with staged
 *        Apply/OK theme selection and interactive 5-swatch palette color pickers.
 */

#include "AppearanceSettingsPage.hpp"
#include "PreferencesFormHelpers.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeImporter.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QColor>
#include <QColorDialog>
#include <QFileDialog>
#include <QFontMetrics>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QPalette>
#include <QSettings>

#include <algorithm>

namespace gridlock::ui {

using prefs_detail::addFormNote;
using prefs_detail::createStandardPageForm;
using prefs_detail::discoverMonospaceFontFamilies;
using prefs_detail::discoverUiSansFontFamilies;

namespace {

const QStringList& swatchRoleLabels() {
    static const QStringList kRoles = {
        QStringLiteral("Canvas"), QStringLiteral("Header"), QStringLiteral("Border"),
        QStringLiteral("Accent"), QStringLiteral("Text"),
    };
    return kRoles;
}

const QStringList& swatchObjectNames() {
    static const QStringList kNames = {
        QStringLiteral("swatchBtn_canvas"), QStringLiteral("swatchBtn_header"),
        QStringLiteral("swatchBtn_border"), QStringLiteral("swatchBtn_accent"),
        QStringLiteral("swatchBtn_text"),
    };
    return kNames;
}

[[nodiscard]] QStringList normalizeFiveSwatches(const QStringList& candidate,
                                                const QStringList& fallback) {
    QStringList out = fallback;
    while (out.size() < 5) out.append(QStringLiteral("#16181d"));
    for (int i = 0; i < 5 && i < candidate.size(); ++i) {
        const QColor c(candidate[i].trimmed());
        if (c.isValid()) out[i] = c.name(QColor::HexRgb).toLower();
    }
    return out;
}

}  // namespace

AppearanceSettingsPage::AppearanceSettingsPage(QWidget* parent)
    : QWidget(parent) {
    auto* form = createStandardPageForm(this, tr("<b>Appearance & Typography</b>"));

    auto* themeRow = new QHBoxLayout();
    themeRow->setSpacing(6);
    themeRow->setContentsMargins(0, 0, 0, 0);

    m_themeCombo = new QComboBox(this);
    m_themeCombo->setObjectName(QStringLiteral("themeSelectorCombo"));
    m_themeCombo->setToolTip(
        tr("Select a workstation color scheme. Staged changes take effect when clicking Apply or OK."));
    themeRow->addWidget(m_themeCombo, 1);

    m_importThemeBtn = new QPushButton(tr("Import Theme..."), this);
    m_importThemeBtn->setObjectName(QStringLiteral("importThemeBtn"));
    m_importThemeBtn->setCursor(Qt::PointingHandCursor);
    m_importThemeBtn->setToolTip(
        tr("Experimental: statically import a Base16 YAML (*.yaml, *.yml), Vim (*.vim), or "
           "Emacs (*-theme.el) color scheme into your global GridLock config directory "
           "(writes theme file immediately; not reverted by Cancel)."));
    connect(m_importThemeBtn, &QPushButton::clicked, this,
            &AppearanceSettingsPage::openImportThemeDialog);
    themeRow->addWidget(m_importThemeBtn);

    m_removeThemeBtn = new QPushButton(tr("Remove"), this);
    m_removeThemeBtn->setObjectName(QStringLiteral("removeImportedThemeBtn"));
    m_removeThemeBtn->setCursor(Qt::PointingHandCursor);
    m_removeThemeBtn->setEnabled(false);
    m_removeThemeBtn->setToolTip(
        tr("Delete the selected user-imported global theme from your GridLock config directory "
           "(takes effect immediately; not reverted by Cancel)."));
    connect(m_removeThemeBtn, &QPushButton::clicked, this, [this]() {
        removeSelectedImportedTheme();
    });
    themeRow->addWidget(m_removeThemeBtn);

    form->addRow(tr("Color Theme:"), themeRow);

    m_importStatusLabel = new QLabel(
        tr("Experimental: Import or Remove modifies global theme files immediately; selecting a theme applies on Apply or OK."),
        this);
    m_importStatusLabel->setObjectName(QStringLiteral("themeImportStatusLabel"));
    m_importStatusLabel->setWordWrap(true);
    m_importStatusLabel->setProperty("role", QStringLiteral("note"));
    form->addRow(QString(), m_importStatusLabel);

    reloadThemeList();

    // Interactive 5-color swatch picker strip (Canvas, Header, Border, Accent, Text) + Reset to Default.
    auto* swatchRow = new QHBoxLayout();
    swatchRow->setSpacing(8);
    swatchRow->setContentsMargins(0, 2, 0, 2);
    const QStringList& roles = swatchRoleLabels();
    const QStringList& objNames = swatchObjectNames();
    for (int i = 0; i < 5; ++i) {
        auto* btn = new QToolButton(this);
        btn->setObjectName(objNames[i]);
        btn->setText(roles[i]);
        btn->setToolButtonStyle(Qt::ToolButtonTextOnly);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setMinimumHeight(26);
        btn->setMinimumWidth(78);
        connect(btn, &QToolButton::clicked, this, [this, i]() { openSwatchColorDialog(i); });
        m_swatchButtons.append(btn);
        swatchRow->addWidget(btn);
    }

    m_resetSwatchesBtn = new QPushButton(tr("Reset to Default"), this);
    m_resetSwatchesBtn->setObjectName(QStringLiteral("resetPaletteSwatchesBtn"));
    m_resetSwatchesBtn->setCursor(Qt::PointingHandCursor);
    m_resetSwatchesBtn->setToolTip(
        tr("Reset customized Canvas, Header, Border, Accent, and Text colors back to this theme's built-in defaults."));
    connect(m_resetSwatchesBtn, &QPushButton::clicked, this,
            &AppearanceSettingsPage::resetStagedSwatchesToDefault);
    swatchRow->addWidget(m_resetSwatchesBtn);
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

    m_darkModeCheck = new QCheckBox(this);
    m_darkModeCheck->setVisible(false);

    m_fileTreeStyleCombo = new QComboBox(this);
    m_fileTreeStyleCombo->addItems({tr("Compact"), tr("Comfortable"), tr("Large")});
    form->addRow(tr("File Tree Style:"), m_fileTreeStyleCombo);

    m_colorizeIconsCheck = new QCheckBox(tr("Enable Colorful File Icons"), this);
    form->addRow(QString(), m_colorizeIconsCheck);

    m_fileColorHighlightCheck = new QCheckBox(tr("Enable file and tab color highlighting"), this);
    m_fileColorHighlightCheck->setObjectName(QStringLiteral("fileColorHighlightCheck"));
    m_fileColorHighlightCheck->setAccessibleName(tr("Enable file and tab color highlighting"));
    m_fileColorHighlightCheck->setToolTip(
        tr("Allow per-project color tinting for files and folders in the Project Explorer and editor tabs."));
    form->addRow(QString(), m_fileColorHighlightCheck);

    m_colorizeBuildRawCheck = new QCheckBox(tr("Colorize Build Raw Log (ANSI colors)"), this);
    m_colorizeBuildRawCheck->setObjectName(QStringLiteral("prefsColorizeBuildRawCheck"));
    m_colorizeBuildRawCheck->setAccessibleName(tr("Colorize Build Raw Log"));
    m_colorizeBuildRawCheck->setToolTip(
        tr("Render compiler ANSI SGR escape sequences using contrast-safe theme colors in the Build Raw Log pane. "
           "When unchecked, ANSI escape sequences are stripped and plain text is shown."));
    form->addRow(tr("Build Output Colors:"), m_colorizeBuildRawCheck);

    m_colorizeBuildTableCheck = new QCheckBox(tr("Colorize Build Diagnostics Table (severity indicators)"), this);
    m_colorizeBuildTableCheck->setObjectName(QStringLiteral("prefsColorizeBuildTableCheck"));
    m_colorizeBuildTableCheck->setAccessibleName(tr("Colorize Build Diagnostics Table"));
    m_colorizeBuildTableCheck->setToolTip(
        tr("Tint Error, Warning, and Note severity badges in the Build Diagnostics table using active theme colors. "
           "Severity icons and text labels remain visible even when unchecked."));
    form->addRow(QString(), m_colorizeBuildTableCheck);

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
                tr("Theme selections, custom palette swatch colors, UI fonts, and code/disassembly "
                   "typography are staged without live-preview lag and take effect when clicking Apply or OK."));

    loadFromSettings();

    // Update only local staged polarity and swatch chips while browsing themes (zero global QSS recomputation).
    connect(m_themeCombo, &QComboBox::currentIndexChanged, this, [this](int idx) {
        if (idx < 0) return;
        const QString themeId = m_themeCombo->itemData(idx).toString();
        const bool isDark = !gridlock::core::managers::ThemeManager::isLightTheme(themeId);
        m_darkModeCheck->blockSignals(true);
        m_darkModeCheck->setChecked(isDark);
        m_darkModeCheck->blockSignals(false);
        updateSwatchPreview(themeId);
        updateImportedThemeControls(themeId);
    });
}

void AppearanceSettingsPage::reloadThemeList(const QString& selectThemeId) {
    if (!m_themeCombo) return;
    const QString targetId = selectThemeId.trimmed().isEmpty() ? selectedTheme() : selectThemeId.trimmed();
    gridlock::core::managers::ThemeImporter::invalidateCache();
    m_themeCombo->blockSignals(true);
    m_themeCombo->clear();
    const QStringList themeIds =
        gridlock::core::managers::ThemeManager::instance().availableThemeIds();
    for (const QString& id : themeIds) {
        const QString label = gridlock::core::managers::ThemeManager::themeDisplayName(id);
        const QString display = gridlock::core::managers::ThemeImporter::isImportedThemeId(id)
                                    ? tr("%1 (Imported)").arg(label)
                                    : label;
        m_themeCombo->addItem(display, id);
    }
    int idx = m_themeCombo->findData(targetId);
    if (idx < 0) idx = m_themeCombo->findData(QStringLiteral("gridlock_slate"));
    if (idx < 0 && m_themeCombo->count() > 0) idx = 0;
    if (idx >= 0) m_themeCombo->setCurrentIndex(idx);
    m_themeCombo->blockSignals(false);
    updateImportedThemeControls(selectedTheme());
}

void AppearanceSettingsPage::updateImportedThemeControls(const QString& themeId) {
    if (!m_removeThemeBtn) return;
    const bool isImported =
        gridlock::core::managers::ThemeImporter::isImportedThemeId(themeId);
    m_removeThemeBtn->setEnabled(isImported);
}

void AppearanceSettingsPage::openImportThemeDialog() {
    const QString filePath = QFileDialog::getOpenFileName(
        this,
        tr("Import Color Scheme (Experimental)"),
        QString(),
        tr("Color Schemes (*.yaml *.yml *.vim *.el);;"
           "Base16 YAML (*.yaml *.yml);;"
           "Vim Colorschemes (*.vim);;"
           "Emacs Themes (*.el);;"
           "All Files (*)"));
    if (filePath.isEmpty()) return;
    importThemeFile(filePath, true);
}

bool AppearanceSettingsPage::importThemeFile(const QString& filePath, bool showMessageOnError) {
    const auto res = gridlock::core::managers::ThemeImporter::importFromFile(filePath);
    if (!res.ok) {
        if (m_importStatusLabel) {
            m_importStatusLabel->setText(tr("Import failed: %1").arg(res.error));
        }
        if (showMessageOnError) {
            QMessageBox::warning(this, tr("Color Scheme Import Failed"), res.error);
        }
        return false;
    }

    reloadThemeList(res.theme.id);
    const bool isDark = !gridlock::core::managers::ThemeManager::isLightTheme(res.theme.id);
    if (m_darkModeCheck) {
        m_darkModeCheck->blockSignals(true);
        m_darkModeCheck->setChecked(isDark);
        m_darkModeCheck->blockSignals(false);
    }
    updateSwatchPreview(res.theme.id);
    updateImportedThemeControls(res.theme.id);

    if (m_importStatusLabel) {
        QString summary = tr("Imported \"%1\" (%2, %3) globally. Click Apply or OK to activate.")
                              .arg(res.theme.displayName, res.theme.sourceFormat,
                                   res.theme.isDark ? tr("dark") : tr("light"));
        if (!res.unmappedGroups.isEmpty()) {
            const int total = res.unmappedGroups.size();
            const QStringList preview = res.unmappedGroups.mid(0, 5);
            summary += tr(" Skipped %1 unmapped group(s): %2%3.")
                           .arg(total)
                           .arg(preview.join(QStringLiteral(", ")),
                                total > 5 ? QStringLiteral(", ...") : QString());
        }
        if (!res.warnings.isEmpty()) {
            summary += QStringLiteral(" ") + res.warnings.first();
        }
        m_importStatusLabel->setText(summary);
    }
    return true;
}

bool AppearanceSettingsPage::removeSelectedImportedTheme() {
    const QString id = selectedTheme().trimmed().toLower();
    if (!gridlock::core::managers::ThemeImporter::isImportedThemeId(id)) {
        return false;
    }
    const QString displayName = gridlock::core::managers::ThemeManager::themeDisplayName(id);
    if (!gridlock::core::managers::ThemeImporter::removeGlobalTheme(id)) {
        return false;
    }
    gridlock::core::ConfigManager::instance().clearCustomThemeSwatchOverrides(id);
    m_stagedSwatchesByTheme.remove(id);

    auto& tm = gridlock::core::managers::ThemeManager::instance();
    const QString fallbackId = QStringLiteral("gridlock_slate");
    if (tm.activeThemeId().compare(id, Qt::CaseInsensitive) == 0) {
        tm.applyTheme(fallbackId, true);
        m_initialThemeId = fallbackId;
    } else if (m_initialThemeId.compare(id, Qt::CaseInsensitive) == 0) {
        m_initialThemeId = fallbackId;
    }

    reloadThemeList(fallbackId);
    updateSwatchPreview(fallbackId);
    updateImportedThemeControls(fallbackId);
    if (m_importStatusLabel) {
        m_importStatusLabel->setText(
            tr("Removed globally imported theme \"%1\".").arg(displayName));
    }
    return true;
}

QStringList AppearanceSettingsPage::committedSwatchesForTheme(const QString& themeId) const {
    const QString id = themeId.trimmed().toLower();
    const QStringList defaults =
        gridlock::core::managers::ThemeManager::defaultThemeSwatchColors(id);
    return normalizeFiveSwatches(
        gridlock::core::managers::ThemeManager::themeSwatchColors(id), defaults);
}

QStringList AppearanceSettingsPage::stagedSwatchColorsForTheme(const QString& themeId) const {
    const QString id = themeId.trimmed().toLower();
    const auto it = m_stagedSwatchesByTheme.constFind(id);
    if (it != m_stagedSwatchesByTheme.constEnd()) {
        return it.value();
    }
    return committedSwatchesForTheme(id);
}

QStringList AppearanceSettingsPage::stagedSwatchColors() const {
    return stagedSwatchColorsForTheme(selectedTheme());
}

void AppearanceSettingsPage::setStagedSwatchColor(int roleIndex, const QColor& color) {
    if (roleIndex < 0 || roleIndex >= 5 || !color.isValid()) return;
    const QString id = selectedTheme().trimmed().toLower();
    if (id.isEmpty()) return;
    QStringList current = stagedSwatchColorsForTheme(id);
    current[roleIndex] = color.name(QColor::HexRgb).toLower();
    m_stagedSwatchesByTheme.insert(id, current);
    updateSwatchPreview(id);
}

void AppearanceSettingsPage::resetStagedSwatchesToDefault() {
    const QString id = selectedTheme().trimmed().toLower();
    if (id.isEmpty()) return;
    const QStringList defaults = normalizeFiveSwatches(
        gridlock::core::managers::ThemeManager::defaultThemeSwatchColors(id), {});
    m_stagedSwatchesByTheme.insert(id, defaults);
    updateSwatchPreview(id);
}

bool AppearanceSettingsPage::hasCustomStagedSwatches() const {
    const QString id = selectedTheme().trimmed().toLower();
    const QStringList defaults = normalizeFiveSwatches(
        gridlock::core::managers::ThemeManager::defaultThemeSwatchColors(id), {});
    return stagedSwatchColorsForTheme(id) != defaults;
}

void AppearanceSettingsPage::openSwatchColorDialog(int roleIndex) {
    if (roleIndex < 0 || roleIndex >= 5) return;
    const QStringList sw = stagedSwatchColors();
    const QColor initial(sw.value(roleIndex, QStringLiteral("#16181d")));
    const QString roleName = swatchRoleLabels().value(roleIndex, tr("Palette"));
    const QColor chosen = QColorDialog::getColor(
        initial, this, tr("Select %1 Swatch Color").arg(roleName));
    if (chosen.isValid()) {
        setStagedSwatchColor(roleIndex, chosen);
    }
}

void AppearanceSettingsPage::commitStagedPaletteOverrides() {
    auto& cfg = gridlock::core::ConfigManager::instance();
    for (auto it = m_stagedSwatchesByTheme.constBegin();
         it != m_stagedSwatchesByTheme.constEnd(); ++it) {
        const QString id = it.key();
        const QStringList defaults = normalizeFiveSwatches(
            gridlock::core::managers::ThemeManager::defaultThemeSwatchColors(id), {});
        const QStringList staged = normalizeFiveSwatches(it.value(), defaults);
        if (staged == defaults) {
            cfg.clearCustomThemeSwatchOverrides(id);
        } else {
            QStringList overrides = {QString(), QString(), QString(), QString(), QString()};
            for (int i = 0; i < 5; ++i) {
                if (staged[i].compare(defaults[i], Qt::CaseInsensitive) != 0) {
                    overrides[i] = staged[i];
                }
            }
            cfg.setCustomThemeSwatchOverrides(id, overrides);
        }
    }
    m_stagedSwatchesByTheme.clear();
    updateSwatchPreview(selectedTheme());
}

void AppearanceSettingsPage::snapshotCurrentTheme() {
    const QString activeId = gridlock::core::managers::ThemeManager::instance().activeThemeId().trimmed();
    m_initialThemeId = activeId.isEmpty() ? selectedTheme() : activeId;
    m_initialUiFontFamily = uiFontFamily();
    m_initialUiFontSize = uiFontSize();
    m_initialCodeFontFamily = codeFontFamily();
    m_initialCodeFontSize = codeFontSize();
    m_stagedSwatchesByTheme.clear();
    updateSwatchPreview(selectedTheme());
}

bool AppearanceSettingsPage::hasAppearanceOrFontChanges() const {
    for (auto it = m_stagedSwatchesByTheme.constBegin();
         it != m_stagedSwatchesByTheme.constEnd(); ++it) {
        if (it.value() != committedSwatchesForTheme(it.key())) {
            return true;
        }
    }
    return selectedTheme() != m_initialThemeId ||
           uiFontFamily() != m_initialUiFontFamily ||
           uiFontSize() != m_initialUiFontSize ||
           codeFontFamily() != m_initialCodeFontFamily ||
           codeFontSize() != m_initialCodeFontSize;
}

void AppearanceSettingsPage::revertThemePreview() {
    m_stagedSwatchesByTheme.clear();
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

void AppearanceSettingsPage::updateSwatchPreview(const QString& themeId) {
    const QString id = themeId.trimmed().isEmpty() ? selectedTheme() : themeId.trimmed();
    const auto basePal = gridlock::core::managers::ThemeManager::paletteForTheme(id);
    const QStringList sw = stagedSwatchColorsForTheme(id);
    const QStringList defaults = normalizeFiveSwatches(
        gridlock::core::managers::ThemeManager::defaultThemeSwatchColors(id), sw);
    const QStringList& roles = swatchRoleLabels();
    const QStringList& objNames = swatchObjectNames();

    for (int i = 0; i < m_swatchButtons.size() && i < sw.size() && i < roles.size(); ++i) {
        const QColor bgColor(sw[i]);
        const double lum = 0.299 * bgColor.red() + 0.587 * bgColor.green() + 0.114 * bgColor.blue();
        const QString fgHex = (lum >= 145.0) ? basePal.contrastDarkTextHex : basePal.contrastLightTextHex;
        const QString bdrHex = (lum >= 145.0) ? bgColor.darker(128).name() : bgColor.lighter(145).name();
        const QString hoverBdrHex = sw.value(3, bdrHex);
        const QColor fgColor(fgHex);

        const QFont uiF = gridlock::core::ThemeManager::uiFont();
        const qreal chipPt = (std::max)(8.5, uiF.pointSizeF() - 0.5);
        QFont chipFont = uiF;
        chipFont.setPointSizeF(chipPt);
        chipFont.setWeight(QFont::DemiBold);
        const QFontMetrics chipFm(chipFont);
        const int chipH = (std::max)(26, chipFm.height() + 10);
        const int chipMinW = (std::max)(74, chipFm.horizontalAdvance(roles[i]) + 24);
        const bool isCustom = (sw[i].compare(defaults.value(i), Qt::CaseInsensitive) != 0);

        m_swatchButtons[i]->setText(roles[i]);
        m_swatchButtons[i]->setMinimumHeight(chipH);
        m_swatchButtons[i]->setMaximumHeight(QWIDGETSIZE_MAX);
        m_swatchButtons[i]->setMinimumWidth(chipMinW);
        m_swatchButtons[i]->setMaximumWidth(QWIDGETSIZE_MAX);
        m_swatchButtons[i]->setStyleSheet(
            QStringLiteral("QToolButton#%1 { background-color: %2; color: %3; border: %4px solid %5; "
                           "border-radius: 6px; padding: 3px 10px; "
                           "font-size: %6pt; font-weight: 600; }"
                           "QToolButton#%1:hover { border: 1.5px solid %7; background-color: %2; color: %3; }")
                .arg(objNames[i], sw[i], fgHex, isCustom ? QStringLiteral("1.5") : QStringLiteral("1"),
                     bdrHex, QString::number(chipPt, 'g', 4), hoverBdrHex));
        QPalette swPal = m_swatchButtons[i]->palette();
        for (auto grp : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
            swPal.setColor(grp, QPalette::WindowText, fgColor);
            swPal.setColor(grp, QPalette::Text, fgColor);
            swPal.setColor(grp, QPalette::ButtonText, fgColor);
            swPal.setColor(grp, QPalette::Button, bgColor);
            swPal.setColor(grp, QPalette::Window, bgColor);
            swPal.setColor(grp, QPalette::Base, bgColor);
        }
        m_swatchButtons[i]->setPalette(swPal);
        m_swatchButtons[i]->setToolTip(
            isCustom
                ? tr("%1: %2 (custom; default %3) — click to pick color").arg(roles[i], sw[i], defaults.value(i))
                : tr("%1: %2 — click to pick color").arg(roles[i], sw[i]));
    }
    if (m_resetSwatchesBtn) {
        m_resetSwatchesBtn->setEnabled(sw != defaults);
    }
}

QString AppearanceSettingsPage::selectedTheme() const {
    if (!m_themeCombo) return m_initialThemeId.isEmpty() ? QStringLiteral("gridlock_slate") : m_initialThemeId;
    const QString data = m_themeCombo->currentData().toString();
    return data.isEmpty() ? m_themeCombo->currentText() : data;
}
bool AppearanceSettingsPage::isDarkMode() const {
    if (!m_themeCombo) return m_darkModeCheck ? m_darkModeCheck->isChecked() : true;
    return !gridlock::core::managers::ThemeManager::isLightTheme(selectedTheme());
}
QString AppearanceSettingsPage::fileTreeStyle() const { return m_fileTreeStyleCombo->currentText(); }
bool AppearanceSettingsPage::colorizeIcons() const { return m_colorizeIconsCheck->isChecked(); }
bool AppearanceSettingsPage::fileColorHighlightEnabled() const {
    return m_fileColorHighlightCheck && m_fileColorHighlightCheck->isChecked();
}
bool AppearanceSettingsPage::colorizeBuildRawLog() const {
    return m_colorizeBuildRawCheck ? m_colorizeBuildRawCheck->isChecked() : true;
}
bool AppearanceSettingsPage::colorizeBuildDiagnosticsTable() const {
    return m_colorizeBuildTableCheck ? m_colorizeBuildTableCheck->isChecked() : true;
}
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

void AppearanceSettingsPage::loadFromSettings() {
    m_stagedSwatchesByTheme.clear();
    QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    const QString activeId = gridlock::core::managers::ThemeManager::instance().activeThemeId().trimmed();
    const QString theme = !activeId.isEmpty()
                              ? activeId
                              : s.value(QStringLiteral("appearance/theme"), QStringLiteral("gridlock_slate")).toString();
    const QVector<QWidget*> ctrls = {m_darkModeCheck, m_themeCombo, m_fileTreeStyleCombo, m_colorizeIconsCheck,
                                     m_fileColorHighlightCheck, m_colorizeBuildRawCheck, m_colorizeBuildTableCheck,
                                     m_uiFontFamilyCombo, m_uiFontSizeBox,
                                     m_codeFontFamilyCombo, m_codeFontSizeBox, m_memoryMapColorSchemeCombo,
                                     m_reducedMotionCheck};
    for (QWidget* w : ctrls) if (w) w->blockSignals(true);

    reloadThemeList(theme);
    int idx = m_themeCombo->findData(theme);
    if (idx < 0) idx = m_themeCombo->findText(theme, Qt::MatchContains);
    if (idx >= 0) m_themeCombo->setCurrentIndex(idx);
    m_darkModeCheck->setChecked(isDarkMode());
    updateSwatchPreview(selectedTheme());
    updateImportedThemeControls(selectedTheme());

    if (m_memoryMapColorSchemeCombo) {
        const int schemeIdx = m_memoryMapColorSchemeCombo->findData(
            gridlock::core::ConfigManager::instance().memoryMapColorScheme());
        m_memoryMapColorSchemeCombo->setCurrentIndex(schemeIdx >= 0 ? schemeIdx : 0);
    }

    const int ftsIdx = m_fileTreeStyleCombo->findText(
        s.value(QStringLiteral("appearance/file_tree_style"), QStringLiteral("Comfortable")).toString());
    if (ftsIdx >= 0) m_fileTreeStyleCombo->setCurrentIndex(ftsIdx);
    m_colorizeIconsCheck->setChecked(s.value(QStringLiteral("appearance/colorize_icons"), true).toBool());
    if (m_fileColorHighlightCheck) {
        m_fileColorHighlightCheck->setChecked(
            s.value(QStringLiteral("appearance/file_color_highlight"), false).toBool());
    }
    if (m_colorizeBuildRawCheck) {
        m_colorizeBuildRawCheck->setChecked(
            gridlock::core::ConfigManager::instance().colorizeBuildRawLog());
    }
    if (m_colorizeBuildTableCheck) {
        m_colorizeBuildTableCheck->setChecked(
            gridlock::core::ConfigManager::instance().colorizeBuildDiagnosticsTable());
    }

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
    m_codeFontSizeBox->setValue(s.value(QStringLiteral("appearance/code_font_size"), 11).toInt());
    if (m_reducedMotionCheck) {
        m_reducedMotionCheck->setChecked(gridlock::core::ConfigManager::instance().reducedMotion());
    }

    for (QWidget* w : ctrls) if (w) w->blockSignals(false);
    snapshotCurrentTheme();
}

}  // namespace gridlock::ui
