#pragma once

/**
 * @file SourceCodeView.hpp
 * @brief Source code editor widget backed by `BufferEngine`, `EditorViewport`, `EditorController`,
 *        `EditorGutter`, and `TreeSitterService`.
 */

#include <QColor>
#include <QHash>
#include <QMargins>
#include <QPoint>
#include <QPointF>
#include <QRect>
#include <QRectF>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTextOption>
#include <QVector>
#include <QWidget>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "../../../core/editor/BufferEngine.hpp"
#include "../../../core/editor/SnippetEngine.hpp"
#include "../../../core/git/GitGutterWorker.hpp"
#include "../../../core/lsp/ClangdLspClient.hpp"
#include "../../../core/lsp/LspInlayHintTypes.hpp"
#include "../../../core/lsp/LspSignatureHelpTypes.hpp"
#include "../../../core/lsp/WorkspaceEditApplier.hpp"
#include "../../../core/utils/SourceCodeFoldEngine.hpp"
#include "../../../core/utils/WorkspaceSecurityGuard.hpp"
#include "../../../services/editor/TreeSitterService.hpp"
#include "../../editor/EditorController.hpp"
#include "../../editor/EditorGutter.hpp"
#include "../../editor/EditorViewport.hpp"
#include "SourceCodeTypes.hpp"
#include "EventPointVisuals.hpp"
#include <utility>

class QContextMenuEvent;
class QEvent;
class QKeyEvent;
class QMenu;
class QMouseEvent;
class QPaintEvent;
class QPainter;
class QResizeEvent;
class QScrollBar;
class QTimer;
class QWheelEvent;

namespace gridlock::core::plugins {
class PluginHostBridge;
struct ExtmarkRecord;
struct PluginDiagnosticRecord;
}  // namespace gridlock::core::plugins

namespace gridlock::ui {

class InlineFindBar;
class LspCodeActionPopup;
class LspCompletionPopup;
class LspDiagnosticHoverCard;
class LspSignaturePopup;
class VimExCommandBar;

/// @class SourceCodeView
/// @brief Monospace source editor widget with multi-cursor editing, `AnchorStore` breakpoints,
///        MPI rank markers, background syntax highlighting, code folding, and debugger inspection.
///
/// @par Coordinate & Layout Invariants
/// Bridges 1-based UI/debugger line numbers with 0-based @ref core::editor::BufferEngine lines
/// and `AnchorStore` byte offsets. `LineNumberArea` reserves left viewport margins for breakpoint/timepoint
/// icons, fold chevrons, and MPI rank pills.
///
/// @par Threading & Lifetime
/// Owns or shares a `BufferEngine` (`m_sharedEngine`), forwarding syntax updates to `TreeSitterService`
/// and asynchronous git-diff/completion requests guarded by monotonic sequence tokens (`m_gitDiffSeq`,
/// `m_latestCompletionSeq`).
class SourceCodeView : public QWidget {
    Q_OBJECT

public:
    /// @brief Constructs a standalone `SourceCodeView` owning its own `BufferEngine`.
    explicit SourceCodeView(QWidget* parent = nullptr);
    /// @brief Constructs a `SourceCodeView` sharing `sharedEngine` across split panes.
    explicit SourceCodeView(std::shared_ptr<core::editor::BufferEngine> sharedEngine,
                            QWidget* parent = nullptr);
    /// @brief Unregisters `BufferEngine` listeners and tears down editor timers.
    ~SourceCodeView() override;

    /// @name Editor Engine Subsystems
    /// @{
    /// @brief Returns the active `BufferEngine`.
    [[nodiscard]] core::editor::BufferEngine& bufferEngine() noexcept { return m_engine; }
    /// @brief Returns the active `BufferEngine` (const overload).
    [[nodiscard]] const core::editor::BufferEngine& bufferEngine() const noexcept { return m_engine; }
    /// @brief Returns the shared `BufferEngine` handle, if constructed in shared mode.
    [[nodiscard]] std::shared_ptr<core::editor::BufferEngine> sharedBufferEngine() const noexcept {
        return m_sharedEngine;
    }
    /// @brief Returns the pixel-scrolling `EditorViewport`.
    [[nodiscard]] editor::EditorViewport* editorViewport() const noexcept { return m_editorViewport; }
    /// @brief Returns the keyboard/pointer `EditorController`.
    [[nodiscard]] editor::EditorController* editorController() const noexcept { return m_editorController; }
    /// @brief Returns the left gutter widget (`LineNumberArea`).
    [[nodiscard]] LineNumberArea* editorGutter() const noexcept { return m_lineNumberArea; }
    /// @brief Returns the Tree-sitter syntax highlighting service.
    [[nodiscard]] services::editor::TreeSitterService* treeSitterService() const noexcept { return m_treeSitter; }
    /// @}

    /// @name Document, Cursor, Viewport & Standard Editing Surface
    /// @{
    /// @brief Returns the full UTF-8 document text as a `QString`.
    [[nodiscard]] QString toPlainText() const;
    /// @brief Replaces the document text and resets undo history.
    void setPlainText(const QString& text);
    /// @brief Appends `text` to the end of the document.
    void appendPlainText(const QString& text);
    /// @brief Inserts `text` at all active cursors.
    void insertPlainText(const QString& text);

    /// @brief Returns true if the buffer is read-only.
    [[nodiscard]] bool isReadOnly() const noexcept { return m_readOnly; }
    /// @brief Toggles read-only mode.
    void setReadOnly(bool ro);

    /// @brief Returns true if the buffer has unsaved edits relative to `m_cleanUndoDepth`.
    [[nodiscard]] bool isModified() const noexcept { return m_isModified; }
    /// @brief Updates the modified state and emits `modificationStateChanged` on transitions.
    void setModified(bool modified);
    /// @brief Returns true when `undo()` is available.
    [[nodiscard]] bool isUndoAvailable() const noexcept { return m_engine.can_undo(); }
    /// @brief Returns true when `redo()` is available.
    [[nodiscard]] bool isRedoAvailable() const noexcept { return m_engine.can_redo(); }

    /// @brief Undoes the last edit transaction.
    void undo();
    /// @brief Redoes the last undone edit transaction.
    void redo();
    /// @brief Cuts selected text to the clipboard.
    void cut();
    /// @brief Copies selected text to the clipboard.
    void copy();
    /// @brief Pastes clipboard text at active cursors.
    void paste();
    /// @brief Selects the entire buffer.
    void selectAll();

    /// @brief Returns the number of 0-based lines in the buffer.
    [[nodiscard]] int blockCount() const noexcept;
    /// @brief Alias for `blockCount()`.
    [[nodiscard]] int lineCount() const noexcept { return blockCount(); }
    /// @brief Returns the text of 1-based `lineOneBased`.
    [[nodiscard]] QString lineText(int lineOneBased) const;
    /// @brief Returns true if 1-based `lineOneBased` is not hidden by a code fold.
    [[nodiscard]] bool isLineVisible(int lineOneBased) const;
    /// @brief Returns the 0-based line of the primary cursor.
    [[nodiscard]] int cursorLineZeroBased() const;
    /// @brief Returns the 0-based column of the primary cursor.
    [[nodiscard]] int cursorColumnZeroBased() const;
    /// @brief Returns the UTF-8 byte offset of the primary cursor.
    [[nodiscard]] size_t cursorByteOffset() const noexcept;
    /// @brief Moves the primary cursor to `byteOffset`.
    void setCursorByteOffset(size_t byteOffset);
    /// @brief Moves the primary cursor to 1-based `lineOneBased` and 0-based `colZeroBased`.
    void setCursorPosition(int lineOneBased, int colZeroBased = 0);
    /// @brief Sets an explicit selection span using 1-based lines and 0-based columns.
    void setSelectionRange(int startLineOneBased, int startColZeroBased,
                           int endLineOneBased, int endColZeroBased);
    /// @brief Returns the currently selected text.
    [[nodiscard]] QString selectedText() const;
    /// @brief Returns the viewport-local caret rectangle for the primary cursor.
    [[nodiscard]] QRect cursorRect() const;
    /// @brief Returns the viewport-local caret rectangle at the start of `lineOneBased`.
    [[nodiscard]] QRect lineCursorRect(int lineOneBased) const;
    /// @brief Returns the viewport-local top Y pixel coordinate of `lineOneBased`.
    [[nodiscard]] int lineTopY(int lineOneBased) const;
    /// @brief Scrolls the viewport minimally so the primary caret is visible below sticky headers.
    void ensureCursorVisible();
    /// @brief Centers the primary caret vertically in the viewport.
    void centerCursor();

    /// @brief Returns the underlying `EditorViewport` widget.
    [[nodiscard]] QWidget* viewport() const noexcept;
    /// @brief Returns the vertical scrollbar.
    [[nodiscard]] QScrollBar* verticalScrollBar() const noexcept;
    /// @brief Returns the horizontal scrollbar.
    [[nodiscard]] QScrollBar* horizontalScrollBar() const noexcept;
    /// @brief Returns the current viewport margins.
    [[nodiscard]] QMargins viewportMargins() const noexcept;
    /// @brief Alias for `viewportMargins()`.
    [[nodiscard]] QMargins getViewportMargins() const noexcept { return viewportMargins(); }

    /// @brief Line wrapping policy for `SourceCodeView`.
    enum LineWrapMode : int { NoWrap = 0, WidgetWidth = 1 };

    /// @brief Returns the active line wrap mode.
    [[nodiscard]] LineWrapMode lineWrapMode() const noexcept { return m_lineWrapMode; }
    /// @brief Sets the line wrap mode.
    void setLineWrapMode(LineWrapMode mode);
    /// @brief Returns the `QTextOption::WrapMode` used when wrapping is enabled.
    [[nodiscard]] QTextOption::WrapMode wordWrapMode() const noexcept { return m_wordWrapMode; }
    /// @brief Sets the `QTextOption::WrapMode`.
    void setWordWrapMode(QTextOption::WrapMode mode) noexcept { m_wordWrapMode = mode; }

    /// @brief Returns the active overlay highlight spans.
    [[nodiscard]] const QVector<SourceOverlaySpan>& overlaySpans() const noexcept { return m_overlaySpans; }
    /// @brief Builds the standard editing context menu at the current cursor.
    QMenu* createStandardContextMenu();
    /// @}

    /// @name Inline Search & Replace & Vim Ex Command Bar
    /// @{
    /// @brief Opens the inline find bar.
    void openFindBar();
    /// @brief Opens the inline find-and-replace bar.
    void openReplaceBar();
    /// @brief Closes the inline find bar and returns focus to the editor.
    void closeFindBar();
    /// @brief Returns the inline find bar widget.
    InlineFindBar* findBar() const { return m_findBar; }
    /// @brief Opens the Vim Ex command bar with optional `initialText`.
    void openExCommandBar(const QString& initialText = QString());
    /// @brief Closes the Vim Ex command bar.
    void closeExCommandBar();
    /// @brief Parses and executes a Vim Ex command string (`:w`, `:q`, `:%s/...`, line jumps).
    bool executeExCommand(const QString& rawCmd);
    /// @brief Formats the full active document asynchronously via `clang-format` / `fprettify`.
    void formatDocument();
    /// @brief Formats the active selection line range asynchronously via `clang-format` / `fprettify`.
    void formatSelection();
    /// @brief Returns the Vim Ex command bar widget.
    VimExCommandBar* exCommandBar() const noexcept { return m_exCommandBar; }
    /// @}

    /// @name File, Mode & Execution State
    /// @{
    /// @brief Loads `code` into the buffer and highlights 1-based `activeLine` if `>= 1`.
    void setSourceCode(const QString& code, int activeLine = -1);
    /// @brief Associates `filePath` with this view and updates language/git-diff state.
    void setCurrentFile(const QString& filePath);
    /// @brief Returns the current file path.
    QString currentFile() const { return m_currentFilePath; }

    /// @brief File size threshold (`512 KiB`) above which heavy LSP/folding features degrade gracefully.
    static constexpr qint64 kLargeFileThresholdBytes = 512 * 1024;
    /// @brief Returns true if `filePath` is a plain-text or data extension without C/C++ semantics.
    static bool isPlainDataFile(const QString& filePath);
    /// @brief Enables or disables large-file performance mode.
    void setLargeFileMode(bool enabled);
    /// @brief Returns true when large-file performance mode is active.
    bool isLargeFileMode() const { return m_largeFileMode; }

    /// @brief Highlights 1-based `lineNumber` as the active cursor line.
    void highlightCurrentLine(int lineNumber);
    /// @brief Sets and highlights the active debugger execution line (`lineOneBased`).
    void highlightExecutionLine(int lineOneBased);
    /// @brief Returns the 1-based debugger execution line, or `-1` if idle.
    int executionLine() const { return m_executionLine; }
    /// @brief Moves the cursor to `lineOneBased` and selects/centers it.
    void selectSourceLine(int lineOneBased);
    /// @}

    /// @name Gutter Geometry & Code Folding
    /// @{
    /// @brief Returns the pixel width of the breakpoint/timepoint icon lane.
    int gutterIconLaneWidth() const;
    /// @brief Returns the pixel width of the quick-fix lightbulb lane (`15px` when active, `0` otherwise).
    int gutterLightbulbLaneWidth() const;
    /// @brief Returns the pixel width of the fold-chevron lane (`14px`).
    int gutterFoldLaneWidth() const { return 14; }
    /// @brief Returns gutter event markers (breakpoints, timepoints, logpoints) for 1-based `lineOneBased`.
    [[nodiscard]] QVector<GutterEventMarker> gutterEventMarkersForLine(int lineOneBased) const;
    /// @brief Collects gutter event markers keyed by 1-based line across `[firstLineOneBased, lastLineOneBased]`.
    [[nodiscard]] QHash<int, QVector<GutterEventMarker>> gutterEventMarkersByLine(
        int firstLineOneBased, int lastLineOneBased) const;
    /// @brief Returns the maximum marker count present on any single line (used for lane width sizing).
    [[nodiscard]] int maxGutterMarkersOnAnyLine() const;
    /// @brief Builds an HTML/plain tooltip describing gutter markers on `lineOneBased`.
    [[nodiscard]] QString gutterTooltipForLine(int lineOneBased) const;
    /// @brief Builds a gutter tooltip for the line under pixel coordinate `y`.
    [[nodiscard]] QString gutterTooltipAtY(int y) const;
    /// @brief Recomputes foldable brace/scope regions from the current buffer.
    void refreshFoldRegions();
    /// @brief Returns the cached foldable code regions.
    QVector<core::utils::FoldRegion> foldRegions() const { return m_foldRegions; }
    /// @brief Returns true if `lineOneBased` starts a foldable region.
    bool isFoldableLine(int lineOneBased) const;
    /// @brief Returns true if `lineOneBased` is currently collapsed.
    bool isLineFolded(int lineOneBased) const;
    /// @brief Collapses the foldable region starting at or enclosing `lineOneBased` (optionally recursive).
    bool foldBlockAtLine(int lineOneBased, bool recursive = false);
    /// @brief Expands the foldable region starting at or enclosing `lineOneBased` (optionally recursive).
    bool unfoldBlockAtLine(int lineOneBased, bool recursive = false);
    /// @brief Toggles fold state at `lineOneBased` (optionally recursive).
    bool toggleFoldAtLine(int lineOneBased, bool recursive = false);
    /// @brief Collapses all foldable regions in the buffer.
    void foldAll();
    /// @brief Expands all collapsed regions in the buffer.
    void unfoldAll();
    /// @brief Expands any collapsed fold region enclosing `lineOneBased`.
    void unfoldEnclosingLine(int lineOneBased);
    /// @brief Updates the active debugger execution line and scrolls if needed.
    void setExecutionLine(int lineOneBased);
    /// @brief Navigates to 1-based `lineOneBased`, unfolding enclosing scopes if needed.
    void goToLine(int lineOneBased);
    /// @brief Computes total width in pixels of the left gutter widget.
    int lineNumberAreaWidth() const;
    /// @brief Returns the right viewport margin in pixels.
    int rightViewportMargin() const { return viewportMargins().right(); }
    /// @brief Returns false (unused right margin fill hook).
    bool hasRightMarginFill() const { return false; }
    /// @}

    /// @name AnchorStore-Backed Breakpoints & MPI Multi-Rank Execution
    /// @{
    using BreakpointVisualInfo = SourceBreakpointVisualInfo;
    /// @brief Returns the deterministic badge color assigned to `rankFilter` (`< 0` = all ranks).
    static QColor colorForRankBreakpoint(int rankFilter);

    /// @brief Replaces the active breakpoint line set with `bps`.
    void setBreakpoints(const QSet<int>& bps);
    /// @brief Synchronizes rich breakpoint metadata (conditions, ignore counts, enabled state) by 1-based line.
    void syncBreakpointMetadata(const QHash<int, BreakpointVisualInfo>& metaByLine);
    /// @brief Returns the cached breakpoint metadata map keyed by 1-based line.
    const QHash<int, BreakpointVisualInfo>& breakpointVisualInfoMap() const;
    /// @brief Returns the set of 1-based lines with active breakpoints.
    QSet<int> breakpoints() const;
    /// @brief Returns true if `lineOneBased` has a breakpoint.
    bool hasBreakpoint(int lineOneBased) const;
    /// @brief Toggles a breakpoint on 1-based `lineNum`.
    void toggleBreakpoint(int lineNum);
    /// @brief Installs a breakpoint on `lineOneBased` scoped to `rankFilter` with optional `condition`.
    void setRankBreakpoint(int lineOneBased, int rankFilter, const QString& condition = QString());
    /// @brief Installs or updates a conditional breakpoint on `lineOneBased`.
    void setConditionalBreakpoint(int lineOneBased, const QString& condition);
    /// @brief Configures condition, ignore count, and logpoint message on `lineOneBased`.
    void setBreakpointOptions(int lineOneBased, const QString& condition, int ignoreCount, const QString& logMessage);
    /// @brief Enables or disables the breakpoint at `lineOneBased`.
    void setBreakpointEnabled(int lineOneBased, bool enabled);
    /// @brief Returns true if the breakpoint at `lineOneBased` is enabled.
    bool isBreakpointEnabledForLine(int lineOneBased) const;
    /// @brief Installs a one-shot temporary breakpoint at `lineOneBased`.
    void setTemporaryBreakpoint(int lineOneBased, int rankFilter = -1, const QString& condition = QString());
    /// @brief Marks or unmarks the breakpoint at `lineOneBased` as temporary.
    void setBreakpointTemporary(int lineOneBased, bool temporary);
    /// @brief Returns true if the breakpoint at `lineOneBased` is temporary.
    bool isTemporaryBreakpointForLine(int lineOneBased) const;
    /// @brief Attaches debugger command lists to the breakpoint at `lineOneBased`.
    void setBreakpointCommands(int lineOneBased, const QStringList& commands);
    /// @brief Returns debugger command lists attached to `lineOneBased`.
    QStringList breakpointCommandsForLine(int lineOneBased) const;
    /// @brief Removes a breakpoint at `lineOneBased` without triggering UI prompts.
    void removeBreakpointQuietly(int lineOneBased, bool syncRegistry = true);
    bool setBreakpointQuietly(int lineOneBased, bool enabled, bool syncRegistry = true);
    bool relocateBreakpointQuietly(int fromLineOneBased, int toLineOneBased, bool syncRegistry = true);
    /// @brief Returns true if `lineOneBased` hosts a logpoint.
    bool isLogpointForLine(int lineOneBased) const;
    /// @brief Returns the ignore count configured on `lineOneBased`.
    int breakpointIgnoreCountForLine(int lineOneBased) const;
    /// @brief Returns the logpoint message configured on `lineOneBased`.
    QString breakpointLogMessageForLine(int lineOneBased) const;
    /// @brief Returns visual breakpoint metadata for `lineOneBased`.
    BreakpointVisualInfo breakpointInfoForLine(int lineOneBased) const;
    /// @brief Returns the gutter marker color for `lineOneBased`.
    QColor breakpointColorForLine(int lineOneBased) const;
    /// @brief Returns true if the breakpoint at `lineOneBased` requires a high-contrast outer outline.
    bool breakpointHasWhiteOutlineForLine(int lineOneBased) const;
    /// @brief Returns the rank filter (`-1` = all) for the breakpoint at `lineOneBased`.
    int breakpointRankFilterForLine(int lineOneBased) const;
    /// @brief Builds tooltip text describing the breakpoint at `lineOneBased`.
    QString breakpointTooltipForLine(int lineOneBased) const;
    /// @brief Sets the active focused MPI rank ID for gutter/ghost rendering.
    void setActiveFocusRank(int rankId);
    /// @brief Returns the active focused MPI rank ID.
    int activeFocusRank() const { return m_activeFocusRank; }
    /// @brief Sets the rank scope applied when creating timepoints from the gutter.
    void setTimepointRankScope(const core::execution::TriggerScope& scope);
    /// @brief Resets timepoint creation scope to all ranks.
    void clearTimepointRankScope();
    /// @brief Returns the active timepoint rank scope.
    [[nodiscard]] core::execution::TriggerScope activeTimepointRankScope() const;

    /// @brief Updates `m_executionLine` without altering rank pills.
    void setExecutionLineOnly(int lineOneBased);
    /// @brief Updates MPI rank execution locations rendered in the gutter.
    void set_rank_locations(std::vector<editor::RankLocation> ranks);
    /// @brief Clears all MPI rank execution locations.
    void clear_rank_locations();
    /// @brief Returns active MPI rank execution locations.
    [[nodiscard]] std::vector<editor::RankLocation> rank_locations() const;
    /// @}

    /// @name Inline Variable Ghost Values
    /// @{
    /// @brief Replaces inline ghost variable annotations with `varValues`.
    void setInlineVariableValues(const QHash<QString, QString>& varValues);
    /// @brief Inserts or updates a single inline ghost variable value.
    void mergeInlineVariableValue(const QString& key, const QString& val);
    /// @brief Clears all inline ghost variable values.
    void clearInlineVariableValues();
    /// @brief Formats the inline ghost value string for 1-based `oneBasedLine`.
    QString inlineGhostTextForLine(int oneBasedLine) const;
    /// @brief Returns the theme-aware foreground color for inline ghost values.
    static QColor inlineGhostTextColor();

    /// @brief Returns the condition string for the breakpoint at `lineOneBased`.
    QString breakpointCondition(int lineOneBased) const;
    /// @brief Returns the suspend-scope label (`"All"` / rank) for `lineOneBased`.
    QString breakpointSuspendScope(int lineOneBased) const;
    /// @brief Returns the 1-based gutter line currently under the mouse pointer.
    int hoveredGutterLine() const { return m_hoveredGutterLine; }
    /// @brief Updates the hovered 1-based gutter line.
    void setHoveredGutterLine(int lineOneBased);
    /// @brief Returns the primary `GutterMarkerState` at `lineOneBased`.
    GutterMarkerState gutterMarkerKindForLine(int lineOneBased) const;
    /// @brief Returns a human-readable marker state string for `lineOneBased`.
    QString gutterMarkerStateForLine(int lineOneBased) const;
    /// @}

    /// @name Editing, LSP, Diagnostics & Git Gutter
    /// @{
    /// @brief Returns the 1-based line number of the primary cursor.
    int currentLineNumber() const;
    /// @brief Toggles line comments across all selected lines.
    void toggleLineComment();
    /// @brief Returns fallback completion candidates for `lineOneBased` and `linePrefix`.
    QStringList editorCompletionsAtLine(int lineOneBased, const QString& linePrefix) const;
    /// @brief Opens the LSP/fallback completion popup anchored at the cursor.
    void triggerCompletionPopupAtCursor(const QString& linePrefix, int lineOneBased,
                                        bool manualTrigger = false);
    [[nodiscard]] bool isVimCommandOrNonInsertMode() const;
    void cancelPendingCompletionAndHide();
    /// @brief Saves buffer contents to `filePath` (or `m_currentFilePath` if empty).
    bool saveToFile(const QString& filePath = QString());
    /// @brief Returns the enclosing function/class scope breadcrumb for the primary cursor.
    QString currentScopeBreadcrumb() const;
    /// @brief Re-applies active `ThemeManager` colors and fonts across viewport, gutter, and overlays.
    Q_INVOKABLE void reloadStyle();

    using LanguageMode = services::editor::EditorLanguage;
    /// @brief Sets the syntax highlighting language mode.
    void setLanguageMode(LanguageMode mode);
    /// @brief Returns the active syntax highlighting language mode.
    LanguageMode languageMode() const { return m_languageMode; }
    /// @brief Enables or disables rainbow bracket coloring.
    void setRainbowBracketsEnabled(bool enabled) { m_rainbowBracketsEnabled = enabled; }
    /// @brief Returns true if rainbow bracket coloring is enabled.
    bool rainbowBracketsEnabled() const { return m_rainbowBracketsEnabled; }
    /// @brief Enables or disables data-document (JSON/TOML/YAML) highlighting.
    void setDataDocHighlightingEnabled(bool enabled);
    /// @brief Returns true if data-document highlighting is enabled.
    bool dataDocHighlightingEnabled() const { return m_dataDocHighlightingEnabled; }
    /// @brief Triggers full re-tokenization of the buffer.
    void rehighlightDocument();
    /// @brief Returns the active canvas background color from the theme palette.
    QColor activeCanvasBackgroundColor() const;

    /// @brief Paints gutter line numbers, breakpoints, rank badges, and fold chevrons.
    void lineNumberAreaPaintEvent(QPaintEvent* event);
    /// @brief Handles gutter mouse press events (breakpoint toggles, PC drag start, fold clicks).
    void lineNumberAreaMousePressEvent(QMouseEvent* event);
    /// @brief Handles gutter hover tracking and execution-PC drag previews.
    void lineNumberAreaMouseMoveEvent(QMouseEvent* event);
    void lineNumberAreaMouseReleaseEvent(QMouseEvent* event);
    void lineNumberAreaMouseDoubleClickEvent(QMouseEvent* event);
    int computeDynamicGutterWidth() const;
    int userGutterWidth() const;
    void setUserGutterWidth(int widthPx, bool persist = false);
    void resetUserGutterWidth(bool persist = false);
    bool isInGutterResizeHandle(int gutterX) const;
    bool relativeLineNumbers() const;
    void setRelativeLineNumbers(bool enabled);
    /// @brief Returns true while dragging the execution-PC arrow in the gutter.
    bool isDraggingExecutionPc() const { return m_draggingExecutionPc; }
    /// @brief Returns the 1-based target line under an active execution-PC drag.
    int dragTargetLine() const { return m_dragTargetLine; }
    /// @brief Clears gutter hover state when the pointer leaves the margin.
    void lineNumberAreaLeaveEvent(QEvent* event);

    /// @brief Result payload returned by the inline conditional-breakpoint popover.
    struct BreakpointPopoverResult {
        QString condition;              ///< Condition expression.
        QString suspendScope;           ///< Suspend scope (`"All"` or rank subset).
        int lineOneBased = 0;           ///< 1-based target source line.
        bool wasPreviouslySet = false;  ///< True if a breakpoint existed before opening the popover.
        bool accepted = false;          ///< True if the user confirmed changes.
        bool enabledChecked = true;     ///< Requested enabled state.
        bool removeRequested = false;   ///< True if the user clicked Remove.
    };

    /// @brief Returns true if a context menu should open at editor position `pos`.
    bool shouldOpenEditorContextMenuAt(const QPoint& pos) const;
    /// @brief Applies the accepted or removed state from `BreakpointPopoverResult`.
    void handleBreakpointPopoverResult(const BreakpointPopoverResult& result);

    /// @brief Replaces merged diagnostics and updates `AnchorStore` squiggle spans.
    void setDiagnostics(const QVector<core::utils::LspDiagnostic>& diagnostics);
    /// @brief Updates compiler/build diagnostics independently of LSP diagnostics.
    void setBuildDiagnostics(const QVector<core::utils::LspDiagnostic>& diagnostics);
    /// @brief Returns the active merged diagnostics list.
    QVector<core::utils::LspDiagnostic> diagnostics() const;
    /// @brief Requests go-to-definition at the primary cursor.
    bool triggerGoToDefinition();
    /// @brief Requests LSP Call Hierarchy at the primary cursor (`Ctrl+Alt+H`).
    void triggerCallHierarchyAtCursor();
    /// @brief Requests LSP Type Hierarchy at the primary cursor (`Shift+Alt+H`).
    void triggerTypeHierarchyAtCursor();
    /// @brief Requests and opens the LSP Quick Fix / Code Action popup at the primary cursor (`Alt+Enter` / Vim `ga`).
    bool triggerCodeActionsAtCursor();
    /// @brief Requests and opens the LSP Quick Fix / Code Action popup for 1-based `lineOneBased` near `globalPos`.
    bool triggerCodeActionsAtLine(int lineOneBased, const QPoint& globalPos = QPoint());
    /// @brief Requests LSP `refactor.*` code actions at the primary cursor/selection (`Ctrl+Shift+R`).
    bool triggerRefactorAtCursor();
    /// @brief Requests LSP `refactor.*` code actions for `range` and `diagnostics` near `globalPos`.
    bool triggerRefactorAtRange(const core::LspRange& range,
                                const QVector<core::utils::LspDiagnostic>& diagnostics = {},
                                const QPoint& globalPos = QPoint());
    /// @brief Shows the interactive diagnostic hover card (`Quick Fix...` / `Refactor...`) for `lineOneBased`.
    void showDiagnosticHoverCardAtLine(int lineOneBased, const QPoint& globalPos = QPoint());
    /// @brief Hides the diagnostic hover card if currently visible.
    void dismissDiagnosticHoverCard();
    /// @brief Applies `action` (direct `WorkspaceEdit`, deferred `codeAction/resolve`, or `workspace/executeCommand`).
    bool applyCodeAction(const core::LspCodeActionItem& action);
    /// @brief Returns true if 1-based `lineOneBased` currently displays a quick-fix lightbulb in the gutter.
    [[nodiscard]] bool hasCodeActionLightbulbAtLine(int lineOneBased, bool* isPreferredOut = nullptr) const;
    /// @brief Returns the global screen rectangle of the gutter lightbulb icon on 1-based `lineOneBased` (or null rect if absent).
    [[nodiscard]] QRect codeActionLightbulbGlobalRect(int lineOneBased) const;
    /// @brief Applies an accepted LSP completion item (prefix replacement + `additionalTextEdits`) in one atomic undo group.
    void acceptCompletionItem(const core::ClangdLspClient::LspCompletionItem& item);
    /// @brief Returns the active `LspCompletionPopup` instance (or `nullptr` before first invocation).
    [[nodiscard]] LspCompletionPopup* completionPopup() const noexcept { return m_completionPopup; }
    /// @brief Returns the active `LspCodeActionPopup` instance (or `nullptr` before first invocation).
    [[nodiscard]] LspCodeActionPopup* codeActionPopup() const noexcept { return m_codeActionPopup; }
    /// @brief Returns the active `LspDiagnosticHoverCard` instance (or `nullptr` before first invocation).
    [[nodiscard]] LspDiagnosticHoverCard* diagnosticHoverCard() const noexcept { return m_diagnosticHoverCard; }
    /// @brief Converts and applies LSP `InlayHint` annotations directly onto `EditorViewport` without altering `BufferEngine`.
    void setInlayHints(const QVector<core::LspInlayHint>& hints);
    /// @brief Applies decoded LSP semantic tokens onto `EditorViewport` (full document or scoped range).
    void setSemanticTokens(const QVector<core::LspSemanticToken>& tokens,
                           bool isRange = false,
                           const core::LspRange& range = {});
    /// @brief Applies `clangd` `textDocument/inactiveRegions` preprocessor dimming ranges onto `EditorViewport`.
    void setInactiveRegions(const QVector<core::LspRange>& regions);
    /// @brief Updates deterministic local `#if 0` dimming when `clangd` `inactiveRegions` have not yet arrived.
    void refreshLocalIfZeroDimmingFallback();
    /// @brief Dispatches a debounced `textDocument/inlayHint` query scoped to the visible viewport range (+ margin).
    void requestVisibleInlayHints();
    /// @brief Triggers LSP `textDocument/signatureHelp` at the primary cursor (`Ctrl+Shift+Space` or `(`, `,`, `<`).
    bool triggerSignatureHelpAtCursor(
        core::LspSignatureTriggerKind triggerKind = core::LspSignatureTriggerKind::Invoked,
        const QString& triggerChar = QString());
    /// @brief Hides the active `LspSignaturePopup` if visible and cancels any pending request.
    void dismissSignaturePopup();
    /// @brief Returns the active `LspSignaturePopup` instance (or `nullptr` before first invocation).
    [[nodiscard]] LspSignaturePopup* signaturePopup() const noexcept { return m_signaturePopup; }

    using GitLineState = SourceGitLineState;
    /// @brief Parses a unified git diff string into 1-based `GitLineState` entries.
    static QHash<int, GitLineState> parseUnifiedGitDiff(const QString& unifiedDiff);
    /// @brief Updates per-line git diff markers in the gutter.
    void setGitLineStates(const QHash<int, GitLineState>& states);
    /// @brief Returns the git diff state for 1-based `oneBasedLine`.
    GitLineState gitLineState(int oneBasedLine) const;
    /// @brief Returns the full map of 1-based lines to `GitLineState`.
    [[nodiscard]] QHash<int, GitLineState> gitLineStatesByLine() const;
    /// @brief Schedules an asynchronous git diff refresh for the active file.
    /// @brief Expands a registered `SnippetRegistry` template matching `snippetPrefix` at the cursor and enters `SnippetSession`.
    bool expandSnippetByPrefix(const QString& snippetPrefix);
    /// @brief Opens `LspCompletionPopup` seeded with snippets/completions at the cursor.
    void openSnippetCompletionPicker();
    /// @brief Evaluates whether `viewPos` hovers an enabled snippet prefix and shows `SnippetHoverCard` (yielding to diagnostic errors).
    bool previewSnippetHoverAtPos(const QPoint& viewPos, const QPoint& globalPos);
    void dismissSnippetHoverCard();
    [[nodiscard]] class SnippetHoverCard* snippetHoverCard() const noexcept { return m_snippetHoverCard; }
    [[nodiscard]] core::editor::SnippetSession& snippetSession() noexcept { return m_snippetSession; }
    Q_INVOKABLE void refreshGitDiffGutter();
    bool isGitBlameGutterEnabled() const noexcept { return m_gitBlameEnabled; }
    bool isGitBlameGutterVisible() const noexcept { return m_gitBlameEnabled; }
    void setGitBlameGutterEnabled(bool enabled);
    void setGitBlameByLine(QHash<int, core::git::GitBlameLine> blame);
    Q_INVOKABLE void toggleGitBlameGutter();
    Q_INVOKABLE void refreshGitBlameGutter();
    void showGitHunkPopoverAtLine(int lineOneBased);
    bool revertGitHunk(const core::git::GitDiffHunk& hunk);
    void setGitDiffHunks(QVector<core::git::GitDiffHunk> hunks) { m_gitDiffHunks = std::move(hunks); }
    [[nodiscard]] const QVector<core::git::GitDiffHunk>& gitDiffHunks() const noexcept { return m_gitDiffHunks; }
    [[nodiscard]] bool isCurrentFileInGitRepo() const noexcept { return m_fileInGitRepo; }
    [[nodiscard]] std::optional<core::git::GitDiffHunk> gitHunkAtLine(int lineOneBased) const;
    bool jumpToNextGitHunk();
    bool jumpToPreviousGitHunk();
    void showLineCommitDetails(int lineOneBased, const QPoint& globalPos);
    void copyLineCommitHash(int lineOneBased);
    void stageCurrentFileAsync();
    QMenu* populateGitContextSubmenu(QMenu* parentMenu, int lineOneBased, const QPoint& globalPos);
    core::git::GutterLaneGeometry gutterLaneGeometry() const;
    /// @brief Computes a unified diff between disk HEAD/working file and `bufferText`.
    static QString computeUnifiedGitDiffForBuffer(
        const QString& filePath, const QString& bufferText, bool isModified);

    /// @brief Renames the symbol at the primary cursor via LSP or local fallback.
    bool renameSymbolAtCursor(const QString& newName);
    /// @brief Extracts a C/C++ `struct` or `class` identifier declared on `lineText`.
    static QString detectStructOrClassAtLine(const QString& lineText);
    /// @brief Builds the editor context menu at `editorPos`.
    QMenu* createEditorContextMenuAt(const QPoint& editorPos);
    /// @brief Builds the breakpoint context menu for 1-based `lineOneBased`.
    QMenu* createBreakpointContextMenuAtLine(int lineOneBased, QWidget* menuParent = nullptr);
    /// @brief Builds the timepoint/logpoint submenu for `lineOneBased`.
    QMenu* createTimepointLogpointContextMenuAtLine(int lineOneBased, QWidget* menuParent = nullptr);
    /// @brief Builds the unified gutter eventpoint menu for `lineOneBased`.
    QMenu* createGutterTimepointOrLogpointMenuAtLine(int lineOneBased, QWidget* menuParent = nullptr);
    /// @brief Invokes a named context-menu action at `lineOneBased` (used by tests).
    bool triggerContextActionAtLine(int lineOneBased, const QString& actionSubstring);
    /// @brief Emits `openExecutionControlRequested` for `lineOneBased`.
    void openExecutionControlForLine(int lineOneBased);
    /// @brief Handles Ctrl+Click timepoint start/end pairing on `lineOneBased`.
    void handleTimepointGutterCtrlClick(int lineOneBased);
    /// @brief Stages a timepoint start marker at `lineOneBased`.
    void setTimepointStartAtLine(int lineOneBased);
    /// @brief Pairs a pending timepoint start with an end marker at `lineOneBased`.
    bool setTimepointEndAtLine(int lineOneBased);
    /// @brief Deletes timepoints or logpoints anchored on `lineOneBased`.
    bool clearTimepointOrLogpointAtLine(int lineOneBased);
    /// @brief Toggles enabled state for timepoints or logpoints on `lineOneBased`.
    bool toggleTimepointOrLogpointEnabledAtLine(int lineOneBased);
    /// @brief Opens the Execution Control logpoint editor for `lineOneBased`.
    void openLogpointEditorAtLine(int lineOneBased);
    /// @brief Returns the timepoint `EventPoint` ID at `lineOneBased`, or `0` if none.
    uint64_t timepointIdAtLine(int lineOneBased) const;
    /// @brief Returns true if `lineOneBased` carries a timepoint marker.
    bool hasTimepointAtLine(int lineOneBased) const;
    /// @brief Returns true if `lineOneBased` is the pending unpaired timepoint start line.
    bool isPendingTimepointStartLine(int lineOneBased) const;
    /// @brief Returns the 1-based pending timepoint start line, or `-1`.
    int pendingTimepointStartLine() const;
    /// @brief Returns true if a timepoint start marker is awaiting its end marker.
    bool hasAnyPendingTimepointStart() const;
    /// @brief Returns the short role badge (`"S"`, `"E"`, `"L"`) for `lineOneBased`.
    QString timepointRoleBadgeForLine(int lineOneBased) const;
    /// @brief Returns the accent color (`#10B981`) for timepoint gutter bubbles.
    static QColor timepointBubbleColor() noexcept { return QColor(QStringLiteral("#10B981")); }
    /// @}

    /// @name Plugin Hooks, Annotations & Host Bridge
    /// @{
    using PluginLineAnnotation = SourcePluginLineAnnotation;
    using EditorPluginMenuHook = gridlock::ui::EditorPluginMenuHook;
    using BreakpointPluginMenuHook = gridlock::ui::BreakpointPluginMenuHook;

    /// @brief Registers a plugin hook extending editor context menus.
    void setEditorPluginMenuHook(EditorPluginMenuHook hook) { m_editorPluginMenuHook = std::move(hook); }
    /// @brief Registers a plugin hook extending breakpoint context menus.
    void setBreakpointPluginMenuHook(BreakpointPluginMenuHook hook) { m_breakpointPluginMenuHook = std::move(hook); }
    /// @brief Inserts or updates a plugin gutter/line annotation.
    void upsertPluginAnnotation(const PluginLineAnnotation& annotation);
    /// @brief Removes plugin annotations matching `pluginId` and/or `idPrefix`.
    void clearPluginAnnotations(const QString& pluginId = QString(), const QString& idPrefix = QString());
    /// @brief Returns all active plugin line annotations.
    QVector<PluginLineAnnotation> pluginAnnotations() const { return m_pluginAnnotations; }
    /// @brief Returns plugin annotations attached to 1-based `lineOneBased`.
    QVector<PluginLineAnnotation> pluginAnnotationsForLine(int lineOneBased) const;

    /// @brief Binds this view to `bridge` for Lua/C99 plugin buffer synchronization.
    void setPluginHostBridge(gridlock::core::plugins::PluginHostBridge* bridge);
    /// @brief Returns the bound `PluginHostBridge`, or `nullptr`.
    gridlock::core::plugins::PluginHostBridge* pluginHostBridge() const noexcept { return m_pluginBridge; }
    /// @brief Assigns the plugin buffer ID (`bufId`).
    void setBufferId(uint64_t bufId);
    /// @brief Returns the plugin buffer ID.
    uint64_t bufferId() const noexcept { return m_bufferId; }
    /// @brief Returns the numeric editor mode exposed to plugins.
    int32_t editorMode() const noexcept { return m_editorMode; }
    /// @brief Updates the numeric editor mode.
    void setEditorMode(int32_t mode);
    /// @brief Enables or disables Vim modal input handling.
    void setVimModeEnabled(bool enabled);
    /// @brief Returns true when Vim modal input handling is enabled.
    [[nodiscard]] bool isVimModeEnabled() const noexcept;
    /// @brief Replaces buffer text from a plugin API call without echo loops.
    void applyPluginBufferText(const QString& fullText);
    /// @brief Returns plugin extmarks overlapping `[startLineOneBased, endLineOneBased]`.
    QVector<gridlock::core::plugins::ExtmarkRecord> extmarksInLineRange(int startLineOneBased,
                                                                        int endLineOneBased) const;
    /// @brief Returns plugin diagnostics on 1-based `lineOneBased`.
    QVector<gridlock::core::plugins::PluginDiagnosticRecord> pluginDiagnosticsForLine(int lineOneBased) const;

    /// @brief Returns the configured tab stop width in spaces.
    int tabWidth() const { return m_tabWidth; }
    /// @brief Sets the tab stop width in spaces.
    void setTabWidth(int spaces);
    /// @brief Synchronizes tab stop metrics onto `EditorViewport`.
    void updateTabStopDistance();
    /// @brief Returns true when an unmatched bracket exists near the primary cursor.
    bool hasUnmatchedBracketAtCursor() const { return m_hasUnmatchedBracket; }
    /// @}

signals:
    void textChanged();
    void cursorPositionChanged();
    void selectionChanged();
    void runTargetRequested();
    void continueRequested();
    void stepInstRequested();
    void toggleBreakpointRequested(const QString& location);
    void breakpointToggled(const QString& file, int line, bool isSet, const QString& condition = QString());
    void rankBreakpointChanged(const QString& file, int line, bool isSet, int rankFilter,
                               const QString& condition = QString());
    void breakpointOptionsChanged(const QString& file, int line, int ignoreCount, const QString& logMessage);
    void breakpointEnabledToggled(const QString& file, int line, bool enabled);
    void openExecutionControlRequested(const QString& file, int line);
    void openTimepointHitLogRequested(uint64_t eventPointId);
    void timepointStatusMessage(const QString& message);
    /// @brief Emitted by Vim `:A` (`0`), `:AV` (`1`), or `:AS` (`2`) to switch to companion header/source.
    void switchHeaderSourceRequested(int splitMode);
    void splitCommandRequested(Qt::Orientation orientation, const QString& filePath);
    void closeOtherPanesRequested();
    void switchSplitPaneFocusRequested();
    void jumpBackRequested();
    void jumpForwardRequested();
    void timepointPairCreated(uint64_t eventPointId, const QString& startFile, int startLine,
                              const QString& endFile, int endLine);
    void timepointRemoved(uint64_t eventPointId, const QString& file, int startLine, int endLine);
    void temporaryBreakpointInserted(const QString& file, int line, const QString& condition, int rankFilter);
    void breakpointCommandsChanged(const QString& file, int line, const QStringList& commands);
    void hoverVariableRequested(const QString& varName, const QPoint& globalPos);
    void hideHoverTooltip();
    void pinVariableRequested(const QString& varName);
    void sourceLineSelected(int lineOneBased);
    void modificationStateChanged(bool modified);
    void definitionJumpRequested(const QString& filePath, int oneBasedLine, int zeroBasedColumn);
    void callHierarchyRequested(const QString& filePath, const QString& sourceText, int zeroBasedLine,
                                int zeroBasedColumn);
    void typeHierarchyRequested(const QString& filePath, const QString& sourceText, int zeroBasedLine,
                                int zeroBasedColumn);
    void sendToCalculatorRequested(const QString& text);
    void graphExpressionRequested(const QString& expression);
    void graphStructTypeRequested(const QString& typeName);
    void runToCursorRequested(const QString& filePath, int lineOneBased);
    void jumpToLineRequested(const QString& filePath, int lineOneBased);
    void vimStateChanged();
    void closeViewRequested(bool forceDiscard);

protected:
    QPointF contentOffset() const;

    bool eventFilter(QObject* watched, QEvent* event) override;
    void resizeEvent(QResizeEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    bool event(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void changeEvent(QEvent* event) override;

public slots:
    void updateLineNumberAreaWidth(int newBlockCount = 0);

private slots:
    void updateLineNumberArea(const QRect& rect, int dy);
    void handleHoverTimeout();
    void highlightCurrentLine();
    void syncLspDocument();
    void onPluginEditorModeChanged(int32_t newMode);

private:
    struct AnchoredBreakpoint {
        core::editor::AnchorId anchorId = core::editor::kInvalidAnchorId;
        int requestedLineOneBased = 1;
        BreakpointVisualInfo info;
        QString suspendScope = QStringLiteral("All");
    };

    int resolvedBreakpointLine(const AnchoredBreakpoint& bp) const;
    AnchoredBreakpoint* findBreakpointMutable(int lineOneBased);
    const AnchoredBreakpoint* findBreakpointConst(int lineOneBased) const;
    void upsertAnchoredBreakpoint(int lineOneBased, const BreakpointVisualInfo& info, const QString& suspendScope);
    bool eraseAnchoredBreakpoint(int lineOneBased, bool syncRegistry = true);
    void rebindBreakpointsAfterLoad();

    void loadFullBufferText(const QString& text, bool markClean);
    void handleEngineChange(const core::editor::BufferChangeEvent& ev);
    void updateModifiedFlag(bool modified);
    void checkCursorAndSelectionSignals();
    void syncSubwidgetGeometry();
    void updateSyntaxServiceLanguage();
    bool handleShortcutOverrideKey(QKeyEvent* ke);
    bool interceptKeyBeforeController(QKeyEvent* event);
    void triggerPostKeyCompletion(const QString& typedText);
    void paintViewportOverlays(QPainter& painter, const QRect& clipRect);
    [[nodiscard]] QString wordUnderViewPos(const QPoint& viewPos,
                                           int* outLineOneBased = nullptr,
                                           int* outColUtf16 = nullptr) const;

    void ensureCompletionPopup();
    void ensureCodeActionPopup();
    void ensureDiagnosticHoverCard();
    void ensureSignaturePopup();
    void handleCodeActionsReady(quint64 seq,
                                const QString& filePath,
                                const QVector<core::LspCodeActionItem>& actions,
                                const QPoint& globalPos);
    void handleServerWorkspaceEditApplied(const QStringList& modifiedFiles,
                                          const QStringList& modifiedDiskFiles,
                                          bool success,
                                          const QString& errorMessage);
    void handlePostKeySignatureHelp(const QString& typedText);
    void updateSignaturePopupForCursorMove();
    void positionAndShowSignaturePopup(const core::LspSignatureHelp& help);
    void refreshCodeActionLightbulbsFromDiagnostics();
    void probeCodeActionsForDiagnosticLine(int lineOneBased,
                                           const QString& fullText,
                                           const QVector<core::utils::LspDiagnostic>& diags,
                                           int docVersion);
    void flushPendingLspSync();
    [[nodiscard]] QPoint anchorGlobalRightOfGutter(int lineOneBased, const QPoint& rawGlobalPos) const;
    void applyLspInlayHintsRange(const core::LspRange& range, const QVector<core::LspInlayHint>& hints);
    void syncDebuggerInlaySuppression();
    bool isInLightbulbLane(int gutterX) const;
    void syncCursorAndSelectionToPluginStore();
    void bindEngineToPluginStore();
    void unbindEngineFromPluginStore();
    int gutterLineAtY(int y, int* outTop = nullptr, int* outBottom = nullptr) const;
    void applyFoldVisibility();
    bool isInFoldLane(int gutterX) const;

    std::shared_ptr<core::editor::BufferEngine> m_sharedEngine;
    core::editor::BufferEngine& m_engine;
    core::editor::BufferEngine::ChangeListenerId m_engineListenerId = 0;
    editor::EditorViewport* m_editorViewport = nullptr;
    editor::EditorController* m_editorController = nullptr;
    LineNumberArea* m_lineNumberArea = nullptr;
    services::editor::TreeSitterService* m_treeSitter = nullptr;

    std::vector<AnchoredBreakpoint> m_anchoredBreakpoints;
    mutable QHash<int, BreakpointVisualInfo> m_cachedBreakpointMap;
    std::vector<editor::RankLocation> m_cachedRankLocations;
    QVector<SourceOverlaySpan> m_overlaySpans;
    QVector<std::pair<int, int>> m_hiddenFoldSpans;
    LineWrapMode m_lineWrapMode = NoWrap;
    QTextOption::WrapMode m_wordWrapMode = QTextOption::NoWrap;
    LanguageMode m_languageMode = LanguageMode::Cpp;
    bool m_rainbowBracketsEnabled = true;
    bool m_dataDocHighlightingEnabled = true;
    bool m_readOnly = false;
    bool m_isModified = false;
    bool m_largeFileMode = false;
    bool m_updatingFromLoad = false;
    bool m_forwardingPointerEvent = false;
    QKeyEvent* m_bubblingViewportKey = nullptr;
    size_t m_cleanUndoDepth = 0;
    size_t m_lastObservedUndoDepth = 0;
    size_t m_lastPrimaryActiveByte = 0;
    size_t m_lastPrimaryAnchorByte = 0;
    size_t m_lastSelectionCount = 1;
    QString m_pendingCompletionText;

    LspCompletionPopup* m_completionPopup = nullptr;
    LspCodeActionPopup* m_codeActionPopup = nullptr;
    LspDiagnosticHoverCard* m_diagnosticHoverCard = nullptr;
    LspSignaturePopup* m_signaturePopup = nullptr;
    InlineFindBar* m_findBar = nullptr;
    VimExCommandBar* m_exCommandBar = nullptr;
    QVector<core::editor::AnchorId> m_diagnosticAnchors;
    QVector<core::utils::LspDiagnostic> m_diagnostics;
    QVector<core::utils::LspDiagnostic> m_lspDiagnostics;
    QVector<core::utils::LspDiagnostic> m_buildDiagnostics;
    QVector<core::utils::BidiControlMatch> m_bidiMatches;
    QVector<PluginLineAnnotation> m_pluginAnnotations;
    QVector<core::utils::FoldRegion> m_foldRegions;
    QHash<int, int> m_foldRegionEndByStart;
    QSet<int> m_foldedStartLines;
    QTimer* m_foldRefreshTimer = nullptr;
    EditorPluginMenuHook m_editorPluginMenuHook;
    BreakpointPluginMenuHook m_breakpointPluginMenuHook;
    QHash<QString, QString> m_inlineVarValues;
    QString m_currentFilePath;
    QString m_lastHoveredWord;
    QTimer* m_hoverTimer = nullptr;
    QTimer* m_lspSyncTimer = nullptr;
    QTimer* m_gitDiffTimer = nullptr;
    QTimer* m_completionTimer = nullptr;
    QTimer* m_inlayHintTimer = nullptr;
    quint64 m_latestCompletionSeq = 0;
    quint64 m_latestCodeActionSeq = 0;
    struct ProbedLineCodeActions {
      int docVersion = -1;
      int totalActions = 0;
      int quickFixCount = 0;
      int refactorCount = 0;
      bool hasPreferred = false;
    };
    QHash<int, ProbedLineCodeActions> m_probedCodeActionsByZeroLine;
    QHash<quint64, int> m_pendingProbeZeroLineBySeq;
    quint64 m_latestInlayHintGen = 0;
    quint64 m_latestSignatureHelpGen = 0;
    quint64 m_latestSemanticTokensGen = 0;
    int m_pendingCodeResolveReqId = 0;
    int m_pendingExecuteCommandReqId = 0;
    bool m_latestCodeActionIsRefactorOnly = false;
    bool m_hasServerInactiveRegions = false;
    core::CallSiteContext m_activeCallSite{};
    std::atomic<quint64> m_gitDiffSeq{0};
    QPoint m_lastMousePos;
    QPoint m_lastGlobalMousePos;
    int m_executionLine = -1;
    int m_hoveredGutterLine = -1;
    int m_activeFocusRank = 0;
    bool m_hasActiveRankSelection = false;
    std::optional<core::execution::TriggerScope> m_timepointRankScope = std::nullopt;
    bool m_pcDragCandidate = false;
    bool m_draggingExecutionPc = false;
    bool m_hasUnmatchedBracket = false;
    int m_dragTargetLine = -1;
    int m_tabWidth = 4;
    QPoint m_pcDragPressPos;
    gridlock::core::plugins::PluginHostBridge* m_pluginBridge = nullptr;
    QMetaObject::Connection m_pluginBridgeDestroyedConn;
    QMetaObject::Connection m_pluginEditorModeConn;
    QMetaObject::Connection m_pluginVimModeConn;
    uint64_t m_bufferId = 0u;
    int32_t m_editorMode = 2;
    uint32_t m_lastPluginCursorLine = 0u;
    uint32_t m_lastPluginCursorCol = 0u;
    bool m_suppressPluginBufferSync = false;
    core::editor::SnippetSession m_snippetSession;
    bool m_gitBlameEnabled = false;
    bool m_fileInGitRepo = false;
    QHash<int, core::git::GitBlameLine> m_gitBlameByLine;
    QVector<core::git::GitDiffHunk> m_gitDiffHunks;
    QString m_hoveredBlameHash;
    std::atomic<quint64> m_gitBlameSeq{0};
    class GitBlameCommitCard* m_gitBlameCard = nullptr;
    class GitHunkPopover* m_gitHunkPopover = nullptr;
    class SnippetHoverCard* m_snippetHoverCard = nullptr;
    QTimer* m_snippetHoverTimer = nullptr;
    bool m_pendingCtrlW = false;
};

}  // namespace gridlock::ui
