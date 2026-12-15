/**
 * @file TerminalSessionContainer.hpp
 * @brief Multi-tab terminal session container hosting concurrent TerminalDockWidget PTY instances.
 *
 * Wraps a closable, movable QTabWidget (`#terminalTabWidget`) with a corner `+` button
 * (`#terminalNewTabBtn`), tab context-menu actions (New, Rename, Close, Close Other Tabs),
 * double-click tab renaming, and full TerminalDockWidget API forwarding to the active tab.
 */

#pragma once

#include "TerminalDockWidget.hpp"

#include <QFont>
#include <QString>
#include <QStringList>

class QMenu;
class QResizeEvent;
class QShowEvent;
class QTabWidget;
class QToolButton;

namespace gridlock::ui {

/**
 * @class TerminalSessionContainer
 * @brief Multi-tab container managing independent TerminalDockWidget sessions in the bottom dock.
 */
class TerminalSessionContainer : public TerminalDockWidget {
    Q_OBJECT

public:
    /**
     * @brief Constructs the multi-tab terminal container with one default deferred "Terminal 1" tab.
     * @param parent Optional parent widget.
     */
    explicit TerminalSessionContainer(QWidget* parent = nullptr);

    /** @brief Shuts down and reaps all open terminal session PTYs cleanly on destruction. */
    ~TerminalSessionContainer() override;

    /** @brief Returns the currently selected TerminalDockWidget session, or nullptr if none exists. */
    TerminalDockWidget* activeTerminal();
    const TerminalDockWidget* activeTerminal() const;

    /** @brief Returns the TerminalDockWidget at tab @p index, or nullptr if out of bounds. */
    TerminalDockWidget* sessionAt(int index);
    const TerminalDockWidget* sessionAt(int index) const;

    /** @brief Returns the number of currently open terminal tabs. */
    int sessionCount() const;

    /**
     * @brief Creates a new independent terminal tab, inherits active cwd/font/theme, and focuses it.
     * @param title Optional custom tab label (defaults to "Terminal N").
     * @return Pointer to the newly created TerminalDockWidget.
     */
    TerminalDockWidget* createSession(const QString& title = QString());

    /**
     * @brief Closes and destroys the terminal tab at @p index, reaping its child PTY process.
     *
     * When the last remaining tab is closed, resets numbering and creates a fresh "Terminal 1"
     * session so the terminal dock is never left empty.
     */
    void closeSession(int index);

    /** @brief Closes all terminal tabs except @p keepIndex. */
    void closeOtherSessions(int keepIndex);

    /**
     * @brief Renames the terminal tab at @p index to @p title (ignoring empty/whitespace-only names).
     * @return True if the tab label was updated; false if index is invalid or title is blank.
     */
    bool renameSession(int index, const QString& title);

    /** @brief Opens a modal QInputDialog to rename the tab at @p index. */
    void promptRenameSession(int index);

    /** @brief Builds the tab-bar context menu (New Tab, Rename Tab..., Close Tab, Close Other Tabs). */
    QMenu* createTabContextMenu(int tabIndex, QWidget* parent = nullptr);

    /// @name TerminalDockWidget forwarding overrides (routed to active tab or broadcast across sessions)
    /// @{
    void setTerminalFont(const QString& family, int pointSize) override;
    void setColorScheme(const QString& scheme) override;
    void setColorSchemeOverride(const QString& schemeOverride) override;
    [[nodiscard]] QString colorSchemeOverride() const override;
    QString colorScheme() const override;
    Q_INVOKABLE void reloadStyle() override;
    [[nodiscard]] QColor activeBackgroundColor() const override;
    [[nodiscard]] QColor activeForegroundColor() const override;
    [[nodiscard]] QColor activeCursorColor() const override;
    [[nodiscard]] QColor activeSelectionBackgroundColor() const override;
    [[nodiscard]] QVector<QColor> activeAnsiPalette() const override;
    void setScrollbackLines(int lines) override;
    int scrollbackLines() const override;
    void setShellProgram(const QString& shellPath) override;
    QString shellProgram() const override;
    void setEnvironment(const QStringList& env) override;
    QStringList environment() const override;
    void sendCommand(const QString& command) override;
    QString lastSentCommand() const override;
    void setWorkingDirectory(const QString& dirPath) override;
    QString workingDirectory() const override;
    bool areAllChildWidgetsFixedPitch() const override;
    void ensureShellStarted() override;
    bool isShellStarted() const override;
    int shellPid() const override;
    void shutdownTerminalSession() override;
    void clearTerminal() override;
    bool lastClearSentFormFeed() const override;
    QMenu* createContextMenu(QWidget* parent = nullptr) override;
    /// @}

protected:
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    TerminalDockWidget* createSessionInternal(const QString& title, bool focusAndStartIfVisible);
    void syncTabBarGeometry();
    void enforceChromeFixedPitch();

    QTabWidget* m_tabWidget = nullptr;
    QToolButton* m_newTabBtn = nullptr;
    QString m_sharedWorkingDir;
    QString m_sharedFontFamily;
    int m_sharedFontSize = 10;
    QString m_sharedColorScheme;
    int m_sharedScrollback = 1000;
    QStringList m_sharedEnvironment;
    QString m_sharedShellProgram;
    int m_nextSessionNumber = 1;
    bool m_enforcingChromeFont = false;
};

}  // namespace gridlock::ui
