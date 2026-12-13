/**
 * @file AppearanceSettingsPage.hpp
 * @brief Declaration of the Appearance & Typography settings page widget.
 */

#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QSpinBox>
#include <QString>
#include <QVector>
#include <QWidget>

namespace gridlock::ui {

/**
 * @class AppearanceSettingsPage
 * @brief Configuration panel for theme selection, dark mode, font sizes, and icon styling.
 */
class AppearanceSettingsPage : public QWidget {
    Q_OBJECT

public:
    /// @brief Constructs the Appearance & Typography preferences page.
    explicit AppearanceSettingsPage(QWidget* parent = nullptr);

    /// @brief Returns the selected theme ID.
    QString selectedTheme() const;
    /// @brief Returns true if dark mode is checked.
    bool isDarkMode() const;
    /// @brief Returns the selected file-tree style token.
    QString fileTreeStyle() const;
    /// @brief Returns true if file-type icon colorization is enabled.
    bool colorizeIcons() const;
    /// @brief Returns the selected UI font family name.
    QString uiFontFamily() const;
    /// @brief Returns the selected UI font point size.
    int uiFontSize() const;
    /// @brief Returns the selected monospace code font family name.
    QString codeFontFamily() const;
    /// @brief Returns the selected monospace code font point size.
    int codeFontSize() const;
    /// @brief Returns the selected memory-map color scheme name.
    QString memoryMapColorScheme() const;
    /// @brief Returns true if reduced motion is enabled.
    bool reducedMotion() const;

    /// @brief Populates controls from `ConfigManager`.
    void loadFromSettings();
    /// @brief Updates theme preview swatches for `themeId`.
    void updateSwatchPreview(const QString& themeId);
    /// @brief Snapshots the current theme and font state for cancel/revert.
    void snapshotCurrentTheme();
    /// @brief Restores the snapshotted theme and font state on dialog cancel.
    void revertThemePreview();
    /// @brief Returns the theme ID active when the dialog opened.
    QString initialThemeId() const { return m_initialThemeId; }
    /// @brief Returns true if any appearance or font setting differs from the initial snapshot.
    bool hasAppearanceOrFontChanges() const;

private:
    QString m_initialThemeId;
    QString m_initialUiFontFamily;
    int m_initialUiFontSize = 10;
    QString m_initialCodeFontFamily;
    int m_initialCodeFontSize = 10;
    QComboBox* m_themeCombo = nullptr;
    QVector<QLabel*> m_swatchBoxes;
    QCheckBox* m_darkModeCheck = nullptr;
    QComboBox* m_fileTreeStyleCombo = nullptr;
    QCheckBox* m_colorizeIconsCheck = nullptr;
    QComboBox* m_uiFontFamilyCombo = nullptr;
    QSpinBox* m_uiFontSizeBox = nullptr;
    QComboBox* m_codeFontFamilyCombo = nullptr;
    QSpinBox* m_codeFontSizeBox = nullptr;
    QComboBox* m_memoryMapColorSchemeCombo = nullptr;
    QCheckBox* m_reducedMotionCheck = nullptr;
};

}  // namespace gridlock::ui
