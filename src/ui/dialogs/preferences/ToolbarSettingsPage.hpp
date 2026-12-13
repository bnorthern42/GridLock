/**
 * @file ToolbarSettingsPage.hpp
 * @brief KDE KEditToolBar-inspired dual-pane toolbar layout, spacer/separator insertion,
 *        and hidden-control restoration page for PreferencesDialog.
 */

#pragma once

#include "../../../core/managers/ThemeManager.hpp"

#include <QStringList>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLineEdit;
class QListWidget;
class QPushButton;

namespace gridlock::ui {

/**
 * @class ToolbarSettingsPage
 * @brief Settings page configuring `#MainToolbar` control ordering, spacers, separators, and visibility.
 */
class ToolbarSettingsPage : public QWidget {
    Q_OBJECT

public:
    explicit ToolbarSettingsPage(QWidget* parent = nullptr);

    /** @brief Reloads the staged list widget from `ConfigManager::instance().toolbarLayout()`. */
    void loadFromSettings();

    /** @brief Returns the ordered `#MainToolbar` token list currently staged in the list widget. */
    QStringList pendingToolbarLayout() const;

    /** @brief Commits `pendingToolbarLayout()` and Execution & Stepping button preferences to `ConfigManager`. */
    void applySettings();

    /** @brief Reverts any live-previewed Execution & Stepping toolbar style changes when PreferencesDialog is cancelled. */
    void revertExecutionToolbarPreview();

    /** @brief Returns whether action names are staged to show on Execution & Stepping buttons. */
    bool showExecutionButtonLabels() const;

    /** @brief Returns the staged Execution & Stepping button size preset (`"compact"`, `"standard"`, or `"large"`). */
    QString executionButtonSize() const;

    /** @brief Synchronizes `#toolbarLayoutList` and `#toolbarAvailableList` palettes and stylesheets with @p pal. */
    void syncThemeChrome(const gridlock::core::managers::ThemeManager::ThemePalette& pal);

    /** @brief Returns the internal `#toolbarLayoutList` (Current Toolbar) widget. */
    QListWidget* layoutListWidget() const { return m_toolbarLayoutList; }

    /** @brief Returns the internal `#toolbarAvailableList` (Available Actions) widget. */
    QListWidget* availableListWidget() const { return m_toolbarAvailableList; }

    /** @brief Returns true when @p tok is a real singleton control rather than a spacer/separator sentinel. */
    static bool isRealControlToken(const QString& tok);

    /** @brief Returns the number of real singleton controls currently staged in `#toolbarLayoutList`. */
    int realControlCount() const;

    /** @brief Returns true if removing @p row from `#toolbarLayoutList` leaves at least one real control. */
    bool canRemoveRow(int row) const;

private:
    static QString labelForToken(const QString& tok);
    void refreshHiddenCombo();
    void updateButtonStates();
    void populateList(const QStringList& tokens);
    void insertToken(const QString& tok);

    QCheckBox* m_showExecLabelsCheck = nullptr;
    QComboBox* m_execButtonSizeCombo = nullptr;
    bool m_origShowExecLabels = false;
    QString m_origExecButtonSize = QStringLiteral("standard");
    bool m_loadingExecControls = false;
    QLineEdit* m_availableFilterEdit = nullptr;
    QListWidget* m_toolbarAvailableList = nullptr;
    QListWidget* m_toolbarLayoutList = nullptr;
    QComboBox* m_toolbarHiddenCombo = nullptr;
    QPushButton* m_toolbarAddActionBtn = nullptr;
    QPushButton* m_toolbarAddHiddenBtn = nullptr;
    QPushButton* m_toolbarRemoveBtn = nullptr;
    QPushButton* m_toolbarMoveUpBtn = nullptr;
    QPushButton* m_toolbarMoveDownBtn = nullptr;
};

}  // namespace gridlock::ui
