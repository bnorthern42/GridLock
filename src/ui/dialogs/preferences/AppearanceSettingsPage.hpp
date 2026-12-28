/**
 * @file AppearanceSettingsPage.hpp
 * @brief Declaration of the Appearance & Typography settings page widget.
 */

#pragma once

#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QHash>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QString>
#include <QStringList>
#include <QToolButton>
#include <QVector>
#include <QWidget>

namespace gridlock::ui {

/**
 * @class AppearanceSettingsPage
 * @brief Configuration panel for theme selection, interactive palette swatch overrides,
 *        font sizes, and icon styling (staged until Apply / OK).
 */
class AppearanceSettingsPage : public QWidget {
    Q_OBJECT

public:
    /// @brief Constructs the Appearance & Typography preferences page.
    explicit AppearanceSettingsPage(QWidget* parent = nullptr);

    /// @brief Returns the staged selected theme ID.
    QString selectedTheme() const;
    /// @brief Returns true if the staged selected theme has dark polarity.
    bool isDarkMode() const;
    /// @brief Returns the selected file-tree style token.
    QString fileTreeStyle() const;
    /// @brief Returns true if file-type icon colorization is enabled.
    bool colorizeIcons() const;
    /// @brief Returns true if optional file and editor tab color highlighting is enabled.
    bool fileColorHighlightEnabled() const;
    /// @brief Returns true if ANSI color rendering is enabled for Build Raw Log output.
    bool colorizeBuildRawLog() const;
    /// @brief Returns true if semantic severity tinting is enabled in the Build Diagnostics table.
    bool colorizeBuildDiagnosticsTable() const;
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

    /// @brief Populates controls from `ConfigManager` without mutating `ThemeManager`.
    void loadFromSettings();
    /// @brief Updates the 5 interactive swatch buttons and Reset button for `themeId`.
    void updateSwatchPreview(const QString& themeId);
    /// @brief Snapshots the current committed theme, swatch overrides, and font state.
    void snapshotCurrentTheme();
    /// @brief Discards staged theme, swatch override, and font edits on Cancel / Escape.
    void revertThemePreview();
    /// @brief Persists staged custom palette swatch overrides across modified themes into `ConfigManager`.
    void commitStagedPaletteOverrides();
    /// @brief Returns the theme ID active when the dialog opened (or after last Apply).
    QString initialThemeId() const { return m_initialThemeId; }
    /// @brief Returns true if any staged theme, palette swatch, or font setting differs from the committed snapshot.
    bool hasAppearanceOrFontChanges() const;

    /// @brief Returns the 5 effective staged `#rrggbb` swatch colors (`Canvas`, `Header`, `Border`, `Accent`, `Text`) for the selected theme.
    [[nodiscard]] QStringList stagedSwatchColors() const;
    /// @brief Returns the 5 effective staged `#rrggbb` swatch colors for `themeId`.
    [[nodiscard]] QStringList stagedSwatchColorsForTheme(const QString& themeId) const;
    /// @brief Stages a custom color override for swatch `roleIndex` (`0..4`) on the currently selected theme.
    void setStagedSwatchColor(int roleIndex, const QColor& color);
    /// @brief Resets all 5 staged swatches for the currently selected theme back to its built-in defaults.
    void resetStagedSwatchesToDefault();
    /// @brief Returns true if the currently selected theme's staged swatches differ from its built-in defaults.
    [[nodiscard]] bool hasCustomStagedSwatches() const;

    /// @brief Exposes the 5 interactive palette swatch picker buttons (`Canvas`, `Header`, `Border`, `Accent`, `Text`).
    [[nodiscard]] const QVector<QToolButton*>& swatchButtons() const noexcept { return m_swatchButtons; }
    /// @brief Exposes the `Reset to Default` palette swatch button.
    [[nodiscard]] QPushButton* resetSwatchesButton() const noexcept { return m_resetSwatchesBtn; }
    /// @brief Exposes the `Import Theme...` button (Base16 YAML, Vim, Emacs).
    [[nodiscard]] QPushButton* importThemeButton() const noexcept { return m_importThemeBtn; }
    /// @brief Exposes the `Remove` button for user-imported global themes.
    [[nodiscard]] QPushButton* removeThemeButton() const noexcept { return m_removeThemeBtn; }
    /// @brief Exposes the inline import status/feedback label.
    [[nodiscard]] QLabel* importStatusLabel() const noexcept { return m_importStatusLabel; }

    /// @brief Rebuilds the theme dropdown from built-in and globally imported themes.
    void reloadThemeList(const QString& selectThemeId = QString());
    /// @brief Imports a Base16 YAML, Vim, or Emacs color scheme file globally and selects it.
    bool importThemeFile(const QString& filePath, bool showMessageOnError = true);
    /// @brief Deletes the currently selected globally imported theme and falls back to `gridlock_slate`.
    bool removeSelectedImportedTheme();

private:
    QStringList committedSwatchesForTheme(const QString& themeId) const;
    void openSwatchColorDialog(int roleIndex);
    void openImportThemeDialog();
    void updateImportedThemeControls(const QString& themeId);

    QString m_initialThemeId;
    QString m_initialUiFontFamily;
    int m_initialUiFontSize = 10;
    QString m_initialCodeFontFamily;
    int m_initialCodeFontSize = 10;
    QHash<QString, QStringList> m_stagedSwatchesByTheme;
    QComboBox* m_themeCombo = nullptr;
    QPushButton* m_importThemeBtn = nullptr;
    QPushButton* m_removeThemeBtn = nullptr;
    QLabel* m_importStatusLabel = nullptr;
    QVector<QToolButton*> m_swatchButtons;
    QPushButton* m_resetSwatchesBtn = nullptr;
    QCheckBox* m_darkModeCheck = nullptr;
    QComboBox* m_fileTreeStyleCombo = nullptr;
    QCheckBox* m_colorizeIconsCheck = nullptr;
    QCheckBox* m_fileColorHighlightCheck = nullptr;
    QCheckBox* m_colorizeBuildRawCheck = nullptr;
    QCheckBox* m_colorizeBuildTableCheck = nullptr;
    QComboBox* m_uiFontFamilyCombo = nullptr;
    QSpinBox* m_uiFontSizeBox = nullptr;
    QComboBox* m_codeFontFamilyCombo = nullptr;
    QSpinBox* m_codeFontSizeBox = nullptr;
    QComboBox* m_memoryMapColorSchemeCombo = nullptr;
    QCheckBox* m_reducedMotionCheck = nullptr;
};

}  // namespace gridlock::ui
