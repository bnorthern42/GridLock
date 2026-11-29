/**
 * @file ToolbarSettingsPage.hpp
 * @brief Toolbar layout, spacer/separator insertion, and hidden-control restoration page for PreferencesDialog.
 */

#pragma once

#include "../../../core/managers/ThemeManager.hpp"

#include <QStringList>
#include <QWidget>

class QComboBox;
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

    /** @brief Commits `pendingToolbarLayout()` to `ConfigManager::instance().setToolbarLayout(...)`. */
    void applySettings() const;

    /** @brief Synchronizes `#toolbarLayoutList` palette and stylesheet with @p pal. */
    void syncThemeChrome(const gridlock::core::managers::ThemeManager::ThemePalette& pal);

    /** @brief Returns the internal `#toolbarLayoutList` widget. */
    QListWidget* layoutListWidget() const { return m_toolbarLayoutList; }

private:
    static QString labelForToken(const QString& tok);
    void refreshHiddenCombo();
    void populateList(const QStringList& tokens);
    void insertToken(const QString& tok);

    QListWidget* m_toolbarLayoutList = nullptr;
    QComboBox* m_toolbarHiddenCombo = nullptr;
    QPushButton* m_toolbarAddHiddenBtn = nullptr;
};

}  // namespace gridlock::ui
