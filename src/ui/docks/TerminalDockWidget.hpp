/**
 * @file TerminalDockWidget.hpp
 * @brief Embedded VT100 / truecolor terminal emulator dock widget wrapping QTermWidget.
 *
 * Provides a native Linux shell terminal instance embedded into the bottom dock
 * zone with customizable monospace typography, color schemes, scrollback buffers,
 * and environment variable overrides.
 */

#pragma once

#include <QColor>
#include <QElapsedTimer>
#include <QFont>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

class QMenu;
#if defined(HAVE_QTERMWIDGET6) && HAVE_QTERMWIDGET6
class QTermWidget;
#else
class QPlainTextEdit;
class QProcess;
#endif

namespace gridlock::ui {

/**
 * @class TerminalDockWidget
 * @brief Embedded terminal emulator interface wrapping QTermWidget.
 */
class TerminalDockWidget : public QWidget {
    Q_OBJECT

public:
    /**
     * @brief Constructs the terminal dock, initializes shell program, and applies themes.
     * @param title Dock window title string.
     * @param parent Optional parent widget.
     */
    explicit TerminalDockWidget(const QString& title, QWidget* parent = nullptr);
    /// Disconnects QTermWidget signals before destruction so shell exit cannot hit a dying dock.
    ~TerminalDockWidget() override;

    /**
     * @brief Sets the terminal emulator font family and point size.
     * @param family Monospace font family name (e.g. "JetBrains Mono").
     * @param pointSize Font size in points.
     */
    virtual void setTerminalFont(const QString& family, int pointSize);

    /**
     * @brief Configures terminal font family and point size with strict monospace validation.
     * @param family Desired font family name.
     * @param pointSize Font size in points.
     */
    void setCustomFont(const QString& family, int pointSize);

    /**
     * @brief Retrieves the active terminal emulator font.
     * @return Current QFont instance.
     */
    QFont terminalFont() const;

    /**
     * @brief Retrieves the active validated monospace terminal font.
     * @return Validated fixed-pitch QFont instance.
     */
    QFont activeTerminalFont() const;

    /**
     * @brief Sets the active QTermWidget color scheme.
     * @param scheme Color scheme name (e.g. "DarkPastels").
     */
    virtual void setColorScheme(const QString& scheme);

    /**
     * @brief Retrieves the current color scheme name.
     * @return Color scheme identifier string.
     */
    virtual QString colorScheme() const;

    /** @brief Prunes stale hashed colorscheme files for @p themeId inside @p schemeDir, keeping @p keepFileName. */
    static void pruneStaleColorSchemes(const QString& schemeDir, const QString& themeId, const QString& keepFileName);

    /**
     * @brief Sets an explicit terminal color scheme override (pass empty or `"auto"` to follow `ThemeManager`).
     */
    virtual void setColorSchemeOverride(const QString& schemeOverride);
    [[nodiscard]] virtual QString colorSchemeOverride() const { return m_explicitColorScheme; }

    /**
     * @brief Re-applies active ThemeManager palette colors (background, foreground, cursor, selection, 16-color ANSI) to the terminal.
     */
    Q_INVOKABLE virtual void reloadStyle();

    /** @brief Active terminal background color synced with `ThemeManager` (or explicit scheme override). */
    [[nodiscard]] virtual QColor activeBackgroundColor() const { return m_activeBgColor; }
    /** @brief Active terminal foreground text color synced with `ThemeManager`. */
    [[nodiscard]] virtual QColor activeForegroundColor() const { return m_activeFgColor; }
    /** @brief Active terminal cursor color synced with `ThemeManager`. */
    [[nodiscard]] virtual QColor activeCursorColor() const { return m_activeCursorColor; }
    /** @brief Active terminal selection background color synced with `ThemeManager`. */
    [[nodiscard]] virtual QColor activeSelectionBackgroundColor() const { return m_activeSelectionBgColor; }
    /** @brief Active 16-color ANSI palette (`0..7` normal, `8..15` intense) synced with `ThemeManager`. */
    [[nodiscard]] virtual QVector<QColor> activeAnsiPalette() const { return m_activeAnsiColors; }

    /**
     * @brief Configures maximum scrollback buffer history size in lines.
     * @param lines Number of historical output lines to retain.
     */
    virtual void setScrollbackLines(int lines);

    /**
     * @brief Retrieves the active scrollback history buffer size.
     * @return Line count capacity.
     */
    virtual int scrollbackLines() const;

    /**
     * @brief Resolves a user-configured shell name or path (e.g. "zsh", "/usr/bin/zsh")
     *        to a verified executable path, falling back to `$SHELL`, bash, then `/bin/sh`.
     */
    [[nodiscard]] static QString resolveShellExecutable(const QString& preferredShell);

    /**
     * @brief Updates the configured shell executable for unstarted sessions.
     */
    virtual void setShellProgram(const QString& shellPath);

    /**
     * @brief Returns the resolved shell executable path configured for this terminal.
     */
    [[nodiscard]] virtual QString shellProgram() const { return m_shellProgram; }

    /**
     * @brief Injects custom environment variables into the terminal shell process.
     * @param env List of "KEY=VALUE" environment definitions.
     */
    virtual void setEnvironment(const QStringList& env);

    /**
     * @brief Retrieves the environment variables configured for the terminal.
     * @return List of environment variable strings.
     */
    virtual QStringList environment() const;

    /**
     * @brief Dispatches a shell command to the embedded QTermWidget session and appends a newline.
     * @param command Shell command string to execute in the terminal.
     */
    virtual void sendCommand(const QString& command);

    /**
     * @brief Retrieves the last command sent to the embedded terminal session.
     * @return Trimmed command string most recently sent via sendCommand().
     */
    virtual QString lastSentCommand() const { return m_lastSentCommand; }

    /**
     * @brief Updates the terminal working directory and cd's the live shell PTY when running.
     * @param dirPath Target directory (or file path whose parent directory will be used).
     */
    virtual void setWorkingDirectory(const QString& dirPath);

    /**
     * @brief Returns the canonical working directory currently tracked by the terminal dock.
     * @return Canonical working directory path.
     */
    virtual QString workingDirectory() const { return m_currentWorkingDir; }

    /**
     * @brief Verifies that QTermWidget and all internal display child widgets retain a fixed-pitch font.
     * @return True if every child widget inside TerminalDockWidget reports fixed-pitch typography.
     */
    virtual bool areAllChildWidgetsFixedPitch() const;

    /**
     * @brief Lazily starts the underlying interactive shell PTY if it has not been launched yet.
     */
    virtual void ensureShellStarted();

    /**
     * @brief Returns true once the underlying shell PTY has been started.
     */
    virtual bool isShellStarted() const { return m_shellStarted; }

    /**
     * @brief Returns the active PTY shell OS PID, or 0 if no shell process is running.
     */
    virtual int shellPid() const;

    /** @brief Gracefully exits and reaps the embedded PTY shell process (SIGTERM -> SIGKILL + QProcess::waitForFinished)
     *         so QTermWidget::Session::close() never logs 'did not die with SIGHUP'. */
    virtual void shutdownTerminalSession();

    /** @brief Returns true when the embedded terminal currently has non-empty selected text. */
    bool hasSelection() const;
    /** @brief Copies currently selected terminal text to the system clipboard. */
    void copySelection();
    /** @brief Pastes current system clipboard text into the embedded terminal PTY. */
    void pasteFromClipboard();
    /** @brief Selects all visible and scrollback text in the embedded terminal. */
    void selectAllText();
    /** @brief Clears the embedded terminal screen/scrollback, sends Ctrl+L (`\x0c`) to redraw the active shell prompt, and restores focus. */
    virtual void clearTerminal();
    /** @brief Builds a themed right-click context menu with Copy, Paste, Select All, and Clear Terminal. */
    virtual QMenu* createContextMenu(QWidget* parent = nullptr);
    /** @brief Returns the most recent text pasted into the terminal via pasteFromClipboard(). */
    QString lastPastedText() const { return m_lastPastedText; }
    /** @brief Returns true if the most recent clearTerminal() call wrote `\x0c` to an active PTY shell. */
    virtual bool lastClearSentFormFeed() const { return m_lastClearSentFormFeed; }

protected:
    /** @brief Protected container-mode constructor skipping direct PTY creation for multi-tab wrappers. */
    explicit TerminalDockWidget(QWidget* parent, bool containerMode);

    /** @brief Lazily launches the interactive shell PTY when the Terminal tab is first shown. */
    void showEvent(QShowEvent* event) override;

    /** @brief Intercepts keyboard copy/paste shortcuts, ShortcutOverride, ContextMenu, and font/geometry events. */
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    /** @brief Re-applies validated monospace typography and full-width geometry across QTermWidget and its children. */
    void enforceMonospaceOnChildren();
    /** @brief Displays the themed right-click terminal context menu at @p globalPos. */
    void showTerminalContextMenu(const QPoint& globalPos);
    /** @brief Applies resolved `m_shellProgram` and `SHELL=` environment to the underlying backend. */
    void applyShellProgramToBackend();

#if defined(HAVE_QTERMWIDGET6) && HAVE_QTERMWIDGET6
    QTermWidget* m_termWidget{nullptr};    ///< Underlying QTermWidget instance.
#else
    void appendFallbackOutput(const QByteArray& rawBytes);
    void startFallbackShell();
    QPlainTextEdit* m_fallbackView{nullptr}; ///< Built-in Qt6 fallback terminal view.
    QProcess* m_fallbackShell{nullptr};      ///< Built-in Qt6 fallback shell process.
    int m_inputStartPos = 0;                  ///< Document cursor offset where editable user input begins.
#endif
    QString m_shellProgram;                  ///< Resolved shell executable path for this session.
    bool m_explicitShellOverride = false;    ///< True when setShellProgram() explicitly pinned a shell path.
    QFont m_requestedFont;                 ///< User-configured terminal font setting.
    QFont m_activeFont;                    ///< Active validated monospace font.
    QString m_colorScheme;                 ///< Active color scheme name.
    QString m_explicitColorScheme;         ///< Non-empty when pinned to an explicit terminal color scheme override.
    QColor m_activeBgColor;                ///< Active terminal canvas background color.
    QColor m_activeFgColor;                ///< Active terminal primary text foreground color.
    QColor m_activeCursorColor;            ///< Active terminal cursor highlight color.
    QColor m_activeSelectionBgColor;       ///< Active terminal selection fill color.
    QVector<QColor> m_activeAnsiColors;    ///< Active 16-entry ANSI terminal color table.
    QStringList m_environment;             ///< Shell process environment array.
    QString m_lastSentCommand;             ///< Most recent shell command sent via sendCommand().
    QString m_lastPastedText;              ///< Most recent clipboard payload pasted into the terminal.
    QString m_currentWorkingDir;           ///< Canonical active working directory for the shell PTY.
    bool m_applyingFontGuard = false;       ///< Reentrancy guard preventing recursive FontChange loops.
    bool m_showingContextMenu = false;      ///< Reentrancy guard preventing duplicate nested right-click popups.
    bool m_shellStarted = false;            ///< True once m_termWidget->startShellProgram() has been invoked.
    bool m_shutdownDone = false;            ///< Guards shutdownTerminalSession() against double-reap during teardown.
    bool m_pendingCdSync = false;           ///< Ensures active working directory is synced before the next shell command.
    bool m_lastClearSentFormFeed = false;   ///< True when the most recent clearTerminal() wrote `\x0c` to an active PTY.
    int m_scrollbackLines = 1000;           ///< Configured scrollback buffer capacity in lines.
    QElapsedTimer m_shellStartTimer;       ///< Tracks elapsed time since startShellProgram() for initial PTY readiness.
};

}  // namespace gridlock::ui
