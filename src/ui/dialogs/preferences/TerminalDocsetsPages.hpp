/**
 * @file TerminalDocsetsPages.hpp
 * @brief Declarations of DocsetSettingsPage and TerminalSettingsPage widgets.
 */

#pragma once

#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QString>
#include <QTableWidget>
#include <QWidget>

namespace gridlock::ui {

/**
 * @class DocsetSettingsPage
 * @brief Configuration panel for Dash/Zeal offline API docset storage and discovery.
 */
class DocsetSettingsPage : public QWidget {
    Q_OBJECT

public:
    /// @brief Constructs the Docsets preferences page.
    explicit DocsetSettingsPage(QWidget* parent = nullptr);

    /// @brief Returns the configured offline docsets directory path.
    QString docsetDirectory() const;
    /// @brief Populates controls and docset table from `ConfigManager`.
    void loadFromSettings();
    /// @brief Rescans the configured docsets directory and refreshes the table.
    void refreshTable();
    /// @brief Persists docset directory and auto-detected entries to `ConfigManager`.
    void applySettings();

private slots:
    void onAutoDetect();

private:
    void previewDirectory(const QString& dirPath);

    QLineEdit* m_dirEdit = nullptr;
    QTableWidget* m_table = nullptr;
    QPushButton* m_autoDetectBtn = nullptr;
    QLabel* m_detectStatusLabel = nullptr;
    bool m_pendingAutoDetectZeal = false;
};

/**
 * @class TerminalSettingsPage
 * @brief Configuration panel for embedded shell path, font family, and font size.
 */
class TerminalSettingsPage : public QWidget {
    Q_OBJECT

public:
    /// @brief Constructs the Terminal preferences page.
    explicit TerminalSettingsPage(QWidget* parent = nullptr);

    /// @brief Returns the configured login/shell executable path.
    QString shellPath() const;
    /// @brief Returns the configured terminal monospace font family.
    QString fontFamily() const;
    /// @brief Returns the configured terminal font point size.
    int fontSize() const;
    /// @brief Returns the optional explicit terminal color scheme override (empty follows ThemeManager).
    QString colorSchemeOverride() const;
    /// @brief Shows or hides the shell-restart notice banner.
    void setShellRestartNoticeVisible(bool visible);
    /// @brief Returns the shell-restart notice banner text.
    QString shellRestartNoticeText() const;

    /// @brief Populates controls from `ConfigManager`.
    void loadFromSettings();

private:
    QLineEdit* m_shellPathEdit = nullptr;
    QLabel* m_shellRestartNoticeLabel = nullptr;
    QComboBox* m_fontFamilyCombo = nullptr;
    QSpinBox* m_fontSizeBox = nullptr;
    QComboBox* m_colorSchemeCombo = nullptr;
};

}  // namespace gridlock::ui
