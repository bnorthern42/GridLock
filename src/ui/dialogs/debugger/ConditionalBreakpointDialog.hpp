/**
 * @file ConditionalBreakpointDialog.hpp
 * @brief Cursor-anchored breakpoint configuration popover with rank suspend scope and predicate presets.
 *
 * Provides a frameless dark-slate callout popover anchored directly beneath a source gutter
 * breakpoint marker. Supports toggling breakpoint enablement, selecting multi-rank vs.
 * single-rank suspension scope, and applying MPI-aware boolean condition presets.
 */

#pragma once

#include <QDialog>
#include <QPoint>
#include <QString>
#include <QStringList>

#include <QTreeWidget>
#include <QVector>
#include "../../../core/lsp/ClangdLspClient.hpp"
#include "../../../core/managers/ConfigManager.hpp"

class QCheckBox;
class QComboBox;
class QContextMenuEvent;
class QFrame;
class QKeyEvent;
class QLabel;
class QLineEdit;
class QPaintEvent;
class QPlainTextEdit;
class QPushButton;
class QRadioButton;
class QShowEvent;
class QSpinBox;
class QTimer;
class QToolButton;
class QTreeWidgetItem;
class QHideEvent;
class QMoveEvent;

namespace gridlock::ui {

class LspCompletionPreviewDrawer;

/**
 * @class LspCompletionPopup
 * @brief Floating LSP completion card with kind badge, symbol label, type signature, and an
 *        attached JetBrains/VSCode-style side-by-side snippet & documentation preview drawer.
 */
class LspCompletionPopup : public QTreeWidget {
    Q_OBJECT
public:
    explicit LspCompletionPopup(QWidget* parent = nullptr);
    ~LspCompletionPopup() override;

    void setItems(const QVector<core::ClangdLspClient::LspCompletionItem>& items);
    void setFortranContext(bool isFortran) noexcept { m_isFortranContext = isFortran; }
    int preferredPopupWidth() const { return m_preferredWidth; }
    void positionBelow(const QPoint& globalTopLeft, int preferredWidth = 0, int anchorHeight = 26);
    QRect clampGeometryToScreen(const QPoint& globalTopLeft, int preferredWidth,
                                const QRect& availGeometry, int anchorHeight = 26) const;
    bool selectCurrent();
    void selectNext();
    void selectPrevious();

    [[nodiscard]] bool isPreviewDrawerEnabled() const noexcept { return m_previewDrawerEnabled; }
    [[nodiscard]] core::ConfigManager::CompletionPreviewMode completionPreviewMode() const noexcept {
        return m_previewMode;
    }
    void setCompletionPreviewMode(core::ConfigManager::CompletionPreviewMode mode,
                                  bool persist = false);
    [[nodiscard]] bool canShowPopup() const;
    void setVisible(bool visible) override;
    void setPreviewDrawerEnabled(bool enabled, bool persist = true);
    void togglePreviewDrawer();
    [[nodiscard]] QWidget* previewDrawerWidget() const noexcept;
    [[nodiscard]] QToolButton* previewDrawerToggleButton() const noexcept { return m_drawerToggleBtn; }
    [[nodiscard]] QString previewDrawerTitleText() const;
    [[nodiscard]] QString previewDrawerMetaText() const;
    [[nodiscard]] QString previewDrawerBodyText() const;
    [[nodiscard]] QString previewDrawerBodyHtml() const;
    void applyResolvedDocumentation(int itemIndex, const QString& documentation,
                                    const QString& detail = QString());

    Q_INVOKABLE void reloadStyle();

signals:
    void itemChosen(const QString& insertText);
    void completionAccepted(const gridlock::core::ClangdLspClient::LspCompletionItem& item);

protected:
    void paintEvent(QPaintEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void moveEvent(QMoveEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void bindTransientParent(QWidget* popupWidget) const;
    [[nodiscard]] bool shouldShowPreviewDrawer() const;
    void showPreviewDrawerIfReady();
    void scheduleHoverDrawerHide();
    void updateColumnWidths();
    void updatePreviewForIndex(int index);
    void syncPreviewDrawerGeometry();
    void requestDeferredResolveForCurrent();

    QVector<core::ClangdLspClient::LspCompletionItem> m_items;
    LspCompletionPreviewDrawer* m_previewDrawer = nullptr;
    QToolButton* m_drawerToggleBtn = nullptr;
    QTimer* m_resolveTimer = nullptr;
    QTimer* m_hoverHideTimer = nullptr;
    QRect m_lastClampedRect;
    core::ConfigManager::CompletionPreviewMode m_previewMode =
        core::ConfigManager::CompletionPreviewMode::Always;
    int m_activePreviewIndex = -1;
    int m_pendingResolveReqId = 0;
    int m_pendingResolveIndex = -1;
    int m_preferredWidth = 360;
    int m_maxDetailWidth = 0;
    bool m_previewDrawerEnabled = true;
    bool m_manualDrawerOverride = false;
    bool m_infoBtnHovered = false;
    bool m_itemHovered = false;
    bool m_drawerHovered = false;
    bool m_isFortranContext = false;
    bool m_hasExplicitPosition = false;
    bool m_flippedAboveCursor = false;
    bool m_inShowTransition = false;
};

/**
 * @class ConditionalBreakpointDialog
 * @brief Cursor-anchored callout popover for configuring line breakpoint state, rank scope, and conditions.
 */
class ConditionalBreakpointDialog : public QDialog {
    Q_OBJECT

public:
    /**
     * @brief Constructs the anchored breakpoint popover with an optional initial condition expression.
     * @param currentCondition Pre-existing predicate expression if editing, or empty for unconditional.
     * @param parent Optional parent widget.
     */
    explicit ConditionalBreakpointDialog(const QString& currentCondition = QString(),
                                         QWidget* parent = nullptr);
    ~ConditionalBreakpointDialog() override;

    /**
     * @brief Populates the popover header with the 1-based source line number and code preview snippet.
     * @param lineOneBased 1-based source line number where the breakpoint resides.
     * @param sourceSnippet Optional source statement snippet displayed in the elided title banner.
     */
    void setTargetLineContext(int lineOneBased, const QString& sourceSnippet = QString());

    /**
     * @brief Provides full source document context for virtual-buffer `clangd` LSP expression completion.
     * @param filePath Path to the source file being edited.
     * @param fullSourceText Complete text of the active source document.
     * @param lineOneBased 1-based line number of the conditional breakpoint.
     */
    void setSourceDocumentContext(const QString& filePath,
                                  const QString& fullSourceText,
                                  int lineOneBased);

    /**
     * @brief Queries ClangdLspClient for member or variable completions matching expr at the breakpoint line.
     * @param expr Partial C/C++ condition expression (e.g., "data[i]." or "send_buf.").
     * @return Ordered list of completion candidates.
     */
    QStringList completionsForExpression(const QString& expr) const;

    /**
     * @brief Appends or replaces the trailing member/identifier token in the condition input with completionLabel.
     * @param completionLabel Selected completion member or variable label (e.g., "coords").
     */
    void applyCompletionItem(const QString& completionLabel);

    /**
     * @brief Returns the formatted title summary banner (e.g., "Line 34 breakpoint — MPI_Send(...)").
     * @return Header summary text string.
     */
    QString targetLineSummaryText() const;

    /**
     * @brief Indicates whether the breakpoint remains enabled when closing the popover.
     * @return True if enabled and not marked for removal; false otherwise.
     */
    bool isBreakpointEnabled() const;

    /**
     * @brief Sets the enabled checkbox state for the breakpoint.
     * @param enabled True to keep breakpoint active; false to disable/remove.
     */
    void setBreakpointEnabled(bool enabled);

    /**
     * @brief Indicates whether the user explicitly clicked Remove Breakpoint (F9).
     * @return True if explicit removal was requested.
     */
    bool isRemoveRequested() const { return m_removeRequested; }

    /** @brief Returns true when the user clicked "Execution Control Center..." in the popover. */
    bool isOpenExecutionControlRequested() const noexcept { return m_openExecutionControlRequested; }
    QPushButton* executionControlCenterButton() const noexcept { return m_openExecCenterBtn; }

    /**
     * @brief Returns the active suspension scope ("All", "Rank", or "None").
     * @return Suspension scope identifier string.
     */
    QString suspendScope() const;

    /**
     * @brief Configures the radio selection for suspension scope ("All" or "Rank").
     * @param scope Scope identifier ("All" or "Rank").
     */
    void setSuspendScope(const QString& scope);

    /**
     * @brief Populates the condition input field with a quick-preset C/C++ MPI predicate expression.
     * @param expr Boolean predicate expression (e.g., "rank == 0").
     */
    void applyQuickPreset(const QString& expr);

    /**
     * @brief Retrieves the trimmed predicate condition string entered by the user.
     * @return Trimmed C/C++ boolean expression string.
     */
    QString condition() const;

    /**
     * @brief Alias accessor returning the trimmed predicate condition string.
     * @return Trimmed C/C++ boolean expression string.
     */

    /** @brief Returns configured pass/ignore hit count (`0` = stop immediately). */
    int ignoreCount() const;
    /** @brief Sets the pass/ignore hit count spinbox value. */
    void setIgnoreCount(int count);
    /** @brief Returns true when Non-Suspending Logpoint mode is checked with a non-empty message. */
    bool isLogpoint() const;
    /** @brief Returns the trimmed Logpoint trace message (empty when Logpoint mode is disabled). */
    QString logMessage() const;
    /** @brief Populates the Logpoint checkbox and message field. */
    void setLogMessage(const QString& message);
    /** @brief Returns true when Temporary (one-shot tbreak) mode is checked. */
    bool isTemporary() const;
    /** @brief Updates the Temporary (one-shot tbreak) checkbox state. */
    void setTemporary(bool temporary);
    /** @brief Returns non-empty GDB command lines entered for `commands ... end`. */
    QStringList commands() const;
    /** @brief Populates the multi-line GDB hit commands editor. */
    void setCommands(const QStringList& commands);

    /** @brief Returns the active OpenMP thread predicate (`tid == K`), or `-1` when disabled. */
    int ompThreadFilter() const noexcept;
    /** @brief Enables (`tid >= 0`) or disables (`tid < 0`) the OpenMP thread predicate filter. */
    void setOmpThreadFilter(int tid);
    /** @brief Returns `condition()` combined with `omp_get_thread_num() == K` when the OpenMP thread filter is enabled. */
    QString effectiveCondition() const;

    /**
     * @brief Positions the popover directly beneath a global gutter icon coordinate, clamped to screen bounds.
     * @param globalAnchorPos Global screen point at the bottom-center of the gutter breakpoint marker.
     */
    void positionNearAnchor(const QPoint& globalAnchorPos);

    /**
     * @brief Anchors the popover at globalAnchorPos and displays it immediately.
     * @param globalAnchorPos Global screen coordinate of the clicked breakpoint marker.
     */
    void showAtGlobalPos(const QPoint& globalAnchorPos);

    /** @brief Commits staged breakpoint enabled state and default suspend scope before closing. */
    void accept() override;

    /** @brief Re-applies active ThemeManager palette colors to the popover and completion popup. */
    Q_INVOKABLE void reloadStyle();

signals:
    /** @brief Emitted on dialog acceptance when the Enabled checkbox changed non-destructively. */
    void breakpointEnabledToggled(const QString& filePath, int lineOneBased, bool enabled);
    /** @brief Emitted when the user triggers Remove Breakpoint (button click or F9). */
    void removeBreakpointRequested();
    /** @brief Emitted when the user clicks "Execution Control Center..." inside the popover. */
    void openExecutionControlRequested();

protected:
    /**
     * @brief Renders the antialiased rounded dark-slate popover surface and top upward callout triangle.
     * @param event Paint event descriptor.
     */
    void paintEvent(QPaintEvent* event) override;

    /**
     * @brief Re-applies explicit cursor-anchored coordinates on show so window managers do not re-center.
     * @param event Show event descriptor.
     */
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

    /**
     * @brief Handles F9 remove-breakpoint and Escape cancellation regardless of focused child control.
     * @param event Key event descriptor.
     */
    void keyPressEvent(QKeyEvent* event) override;

    /**
     * @brief Claims F9 ShortcutOverride before parent window shortcuts and dismisses modeless popover on outside deactivation.
     * @param event Incoming Qt event.
     */
    bool event(QEvent* event) override;

    /**
     * @brief Consumes context menu events inside the popup so right-clicks never bubble to parent views.
     * @param event Context menu event descriptor.
     */
    void contextMenuEvent(QContextMenuEvent* event) override;

    /**
     * @brief Intercepts F9 and arrow/enter/tab keys from child editors to navigate LSP popup or trigger removal.
     */
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void triggerRemoveBreakpoint();
    [[nodiscard]] bool hasFocusInsideDialogOrOwnedPopup() const;
    QLabel* m_titleLabel = nullptr;          ///< Header label displaying "Line <N> breakpoint".
    QFrame* m_divider = nullptr;             ///< Horizontal divider beneath popover title.
    QCheckBox* m_enabledCheck = nullptr;     ///< Toggle checkbox enabling or non-destructively disabling the breakpoint.
    QCheckBox* m_temporaryCheck = nullptr;   ///< Toggle checkbox marking a one-shot temporary (`tbreak`) breakpoint.
    QCheckBox* m_suspendCheck = nullptr;     ///< Toggle checkbox controlling execution suspension.
    QRadioButton* m_suspendAllRadio = nullptr;   ///< Radio option suspending all MPI ranks.
    QRadioButton* m_suspendRankRadio = nullptr;  ///< Radio option suspending only the active rank/thread.
    QPushButton* m_makeDefaultBtn = nullptr; ///< Button persisting chosen suspend scope as default.
    QLineEdit* m_conditionEdit = nullptr;    ///< Single-line C/C++ boolean predicate input box.
    QCheckBox* m_ompTidCheck = nullptr;      ///< Toggle enabling OpenMP thread predicate (`tid == K`).
    QSpinBox* m_ompTidSpin = nullptr;        ///< Target OpenMP thread index `K` (`0..255`).
    QSpinBox* m_ignoreCountSpin = nullptr;   ///< Hit pass/ignore count spinbox (0 = stop immediately).
    QCheckBox* m_logpointCheck = nullptr;    ///< Toggle enabling Non-Suspending Logpoint mode.
    QLineEdit* m_logMessageEdit = nullptr;   ///< Trace expression message for non-suspending Logpoints.
    QPlainTextEdit* m_commandsEdit = nullptr;///< Multi-line GDB `commands ... end` editor executed on breakpoint hit.
    LspCompletionPopup* m_completionPopup = nullptr; ///< Sleek floating IntelliSense completion card.
    QTimer* m_completionDebounceTimer = nullptr;     ///< 100 ms debounce timer driving async LSP completion.
    quint64 m_activeCompletionSeq = 0;               ///< Sequence ID of in-flight async completion request.
    QString m_pendingCompletionExpr;                 ///< Latest condition text queued for debounced completion.
    QVector<core::ClangdLspClient::LspCompletionItem> m_localCompletionItems; ///< Fast structural fallback items.
    QComboBox* m_presetCombo = nullptr;      ///< Dropdown selector offering common MPI rank/loop presets.
    QPushButton* m_removeBtn = nullptr;      ///< Left-aligned button removing the breakpoint (F9).
    QPushButton* m_openExecCenterBtn = nullptr; ///< Launcher button opening Execution Control Center.
    QPushButton* m_cancelBtn = nullptr;      ///< Secondary button canceling popover changes cleanly.
    QPushButton* m_doneBtn = nullptr;        ///< Primary right-aligned confirmation button ("Done").
    QString m_sourceFilePath;                ///< Active file path for virtual-buffer LSP completion.
    QString m_fullSourceText;                ///< Full editor document text for virtual-buffer splicing.
    int m_targetLine = -1;                   ///< 1-based line number associated with this popover.
    int m_caretCenterX = 22;                 ///< Horizontal center offset (px) of top callout triangle.
    bool m_removeRequested = false;          ///< Latched true when Remove Breakpoint (F9) is clicked.
    bool m_openExecutionControlRequested = false; ///< Latched true when Execution Control Center... is clicked.
    bool m_initialEnabled = true;            ///< Initial enabled state captured before user edits.
    bool m_saveDefaultScopeOnAccept = false; ///< True when "Make Default" was clicked and awaits accept().
    QString m_pendingDefaultSuspendScope;    ///< Staged suspend scope persisted to QSettings on accept().
    bool m_hasExplicitAnchor = false;        ///< True once positionNearAnchor() has computed screen coords.
    bool m_appFilterInstalled = false;       ///< True while qApp event filter is active during visible lifetime.
    QPoint m_anchoredGlobalPos;              ///< Cached global top-left coordinate for anchored display.
};

}  // namespace gridlock::ui
