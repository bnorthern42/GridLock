#pragma once

/**
 * @file SourceCodeView.hpp
 * @brief Source code editor widget backed by `BufferEngine`, `EditorViewport`, `EditorController`,
 *        `EditorGutter`, and `TreeSitterService`.
 */

#include <QColor>
#include <QHash>
#include <QIcon>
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
#include "../../../core/plugins/language/LanguageProviderRegistry.hpp"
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

namespace gridlock::core {
class LspClientRegistry;
}  // namespace gridlock::core

namespace gridlock::core::plugins {
class PluginHostBridge;
struct ExtmarkRecord;
struct PluginDiagnosticRecord;
}  // namespace gridlock::core::plugins

namespace gridlock::core::org {
struct OrgEditPlan;
}  // namespace gridlock::core::org

namespace gridlock::ui {

class InlineFindBar;
class LspCodeActionPopup;
class LspCompletionPopup;
class LspDiagnosticHoverCard;
class LspSignaturePopup;
class LspSymbolHoverCard;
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
    [[nodiscard]] core::editor::BufferEngine& bufferEngine() noexcept { return m_engine; }
    [[nodiscard]] const core::editor::BufferEngine& bufferEngine() const noexcept { return m_engine; }
    [[nodiscard]] std::shared_ptr<core::editor::BufferEngine> sharedBufferEngine() const noexcept {
        return m_sharedEngine;
    }
    [[nodiscard]] editor::EditorViewport* editorViewport() const noexcept { return m_editorViewport; }
    [[nodiscard]] editor::EditorController* editorController() const noexcept { return m_editorController; }
    [[nodiscard]] LineNumberArea* editorGutter() const noexcept { return m_lineNumberArea; }
    [[nodiscard]] class CodeMinimapWidget* minimapWidget() const noexcept { return m_minimap; }
    [[nodiscard]] bool isMinimapVisible() const noexcept;
    [[nodiscard]] int minimapWidthPx() const noexcept;
    [[nodiscard]] Qt::ScrollBarPolicy effectiveVerticalScrollBarPolicy() const noexcept;
    void syncMinimapVisibility();
    [[nodiscard]] services::editor::TreeSitterService* treeSitterService() const noexcept { return m_treeSitter; }
    /// @}

    /// @name Document, Cursor, Viewport & Standard Editing Surface
    /// @{
    [[nodiscard]] QString toPlainText() const;
    void setPlainText(const QString& text);
    void appendPlainText(const QString& text);
    void insertPlainText(const QString& text);

    [[nodiscard]] bool isReadOnly() const noexcept { return m_readOnly; }
    void setReadOnly(bool ro);

    [[nodiscard]] bool isModified() const noexcept { return m_isModified; }
    void setModified(bool modified);
    [[nodiscard]] bool isUndoAvailable() const noexcept { return m_engine.can_undo(); }
    [[nodiscard]] bool isRedoAvailable() const noexcept { return m_engine.can_redo(); }

    void undo();
    void redo();
    void cut();
    void copy();
    void paste();
    void selectAll();

    [[nodiscard]] int blockCount() const noexcept;
    [[nodiscard]] int lineCount() const noexcept { return blockCount(); }
    [[nodiscard]] QString lineText(int lineOneBased) const;
    [[nodiscard]] bool isLineVisible(int lineOneBased) const;
    [[nodiscard]] int cursorLineZeroBased() const;
    [[nodiscard]] int cursorColumnZeroBased() const;
    [[nodiscard]] size_t cursorByteOffset() const noexcept;
    void setCursorByteOffset(size_t byteOffset);
    void setCursorPosition(int lineOneBased, int colZeroBased = 0);
    void setSelectionRange(int startLineOneBased, int startColZeroBased,
                           int endLineOneBased, int endColZeroBased);
    [[nodiscard]] QString selectedText() const;
    [[nodiscard]] QRect cursorRect() const;
    [[nodiscard]] QRect lineCursorRect(int lineOneBased) const;
    [[nodiscard]] int lineTopY(int lineOneBased) const;
    void ensureCursorVisible();
    void centerCursor();

    [[nodiscard]] QWidget* viewport() const noexcept;
    [[nodiscard]] QScrollBar* verticalScrollBar() const noexcept;
    [[nodiscard]] QScrollBar* horizontalScrollBar() const noexcept;
    [[nodiscard]] QMargins viewportMargins() const noexcept;
    [[nodiscard]] QMargins getViewportMargins() const noexcept { return viewportMargins(); }

    enum LineWrapMode : int { NoWrap = 0, WidgetWidth = 1 };

    [[nodiscard]] LineWrapMode lineWrapMode() const noexcept { return m_lineWrapMode; }
    void setLineWrapMode(LineWrapMode mode);
    [[nodiscard]] QTextOption::WrapMode wordWrapMode() const noexcept { return m_wordWrapMode; }
    void setWordWrapMode(QTextOption::WrapMode mode) noexcept { m_wordWrapMode = mode; }

    [[nodiscard]] const QVector<SourceOverlaySpan>& overlaySpans() const noexcept { return m_overlaySpans; }
    QMenu* createStandardContextMenu();
    /// @}

    /// @name Inline Search & Replace & Vim Ex Command Bar
    /// @{
    void openFindBar();
    void openReplaceBar();
    void closeFindBar();
    InlineFindBar* findBar() const { return m_findBar; }
    void openExCommandBar(const QString& initialText = QString());
    void closeExCommandBar();
    bool executeExCommand(const QString& rawCmd);
    void formatDocument();
    void formatSelection();
    VimExCommandBar* exCommandBar() const noexcept { return m_exCommandBar; }
    /// @}

    /// @name File, Mode & Execution State
    /// @{
    void setSourceCode(const QString& code, int activeLine = -1);
    void setCurrentFile(const QString& filePath);
    QString currentFile() const { return m_currentFilePath; }

    static constexpr qint64 kLargeFileThresholdBytes = 512 * 1024;
    static bool isPlainDataFile(const QString& filePath);
    void setLargeFileMode(bool enabled);
    bool isLargeFileMode() const { return m_largeFileMode; }

    void highlightCurrentLine(int lineNumber);
    void highlightExecutionLine(int lineOneBased);
    int executionLine() const { return m_executionLine; }
    void selectSourceLine(int lineOneBased);
    /// @}

    /// @name Gutter Geometry & Code Folding
    /// @{
    int gutterIconLaneWidth() const;
    int gutterLightbulbLaneWidth() const;
    int gutterFoldLaneWidth() const { return 14; }
    [[nodiscard]] QVector<GutterEventMarker> gutterEventMarkersForLine(int lineOneBased) const;
    [[nodiscard]] QHash<int, QVector<GutterEventMarker>> gutterEventMarkersByLine(
        int firstLineOneBased, int lastLineOneBased) const;
    [[nodiscard]] int maxGutterMarkersOnAnyLine() const;
    [[nodiscard]] QString gutterTooltipForLine(int lineOneBased) const;
    [[nodiscard]] QString gutterTooltipAtY(int y) const;
    void refreshFoldRegions();
    QVector<core::utils::FoldRegion> foldRegions() const { return m_foldRegions; }
    bool isFoldableLine(int lineOneBased) const;
    bool isLineFolded(int lineOneBased) const;
    bool foldBlockAtLine(int lineOneBased, bool recursive = false);
    bool unfoldBlockAtLine(int lineOneBased, bool recursive = false);
    bool toggleFoldAtLine(int lineOneBased, bool recursive = false);
    void foldAll();
    void unfoldAll();
    void unfoldEnclosingLine(int lineOneBased);
    void setExecutionLine(int lineOneBased);
    void goToLine(int lineOneBased);
    int lineNumberAreaWidth() const;
    int rightViewportMargin() const { return viewportMargins().right(); }
    bool hasRightMarginFill() const { return false; }
    /// @}

    /// @name AnchorStore-Backed Breakpoints & MPI Multi-Rank Execution
    /// @{
    using BreakpointVisualInfo = SourceBreakpointVisualInfo;
    static QColor colorForRankBreakpoint(int rankFilter);

    void setBreakpoints(const QSet<int>& bps);
    void syncBreakpointMetadata(const QHash<int, BreakpointVisualInfo>& metaByLine);
    const QHash<int, BreakpointVisualInfo>& breakpointVisualInfoMap() const;
    QSet<int> breakpoints() const;
    bool hasBreakpoint(int lineOneBased) const;
    void toggleBreakpoint(int lineNum);
    void setRankBreakpoint(int lineOneBased, int rankFilter, const QString& condition = QString());
    void setConditionalBreakpoint(int lineOneBased, const QString& condition);
    void setBreakpointOptions(int lineOneBased, const QString& condition, int ignoreCount, const QString& logMessage);
    void setBreakpointEnabled(int lineOneBased, bool enabled);
    bool isBreakpointEnabledForLine(int lineOneBased) const;
    void setTemporaryBreakpoint(int lineOneBased, int rankFilter = -1, const QString& condition = QString());
    void setBreakpointTemporary(int lineOneBased, bool temporary);
    bool isTemporaryBreakpointForLine(int lineOneBased) const;
    void setBreakpointCommands(int lineOneBased, const QStringList& commands);
    QStringList breakpointCommandsForLine(int lineOneBased) const;
    void removeBreakpointQuietly(int lineOneBased, bool syncRegistry = true);
    bool setBreakpointQuietly(int lineOneBased, bool enabled, bool syncRegistry = true);
    bool relocateBreakpointQuietly(int fromLineOneBased, int toLineOneBased, bool syncRegistry = true);
    bool isLogpointForLine(int lineOneBased) const;
    int breakpointIgnoreCountForLine(int lineOneBased) const;
    QString breakpointLogMessageForLine(int lineOneBased) const;
    BreakpointVisualInfo breakpointInfoForLine(int lineOneBased) const;
    QColor breakpointColorForLine(int lineOneBased) const;
    bool breakpointHasWhiteOutlineForLine(int lineOneBased) const;
    int breakpointRankFilterForLine(int lineOneBased) const;
    QString breakpointTooltipForLine(int lineOneBased) const;
    void setActiveFocusRank(int rankId);
    int activeFocusRank() const { return m_activeFocusRank; }
    void setTimepointRankScope(const core::execution::TriggerScope& scope);
    void clearTimepointRankScope();
    [[nodiscard]] core::execution::TriggerScope activeTimepointRankScope() const;

    void setExecutionLineOnly(int lineOneBased);
    void set_rank_locations(std::vector<editor::RankLocation> ranks);
    void clear_rank_locations();
    [[nodiscard]] std::vector<editor::RankLocation> rank_locations() const;
    /// @}

    /// @name Inline Variable Ghost Values
    /// @{
    void setInlineVariableValues(const QHash<QString, QString>& varValues);
    void mergeInlineVariableValue(const QString& key, const QString& val);
    void clearInlineVariableValues();
    QString inlineGhostTextForLine(int oneBasedLine) const;
    static QColor inlineGhostTextColor();

    QString breakpointCondition(int lineOneBased) const;
    QString breakpointSuspendScope(int lineOneBased) const;
    int hoveredGutterLine() const { return m_hoveredGutterLine; }
    void setHoveredGutterLine(int lineOneBased);
    GutterMarkerState gutterMarkerKindForLine(int lineOneBased) const;
    QString gutterMarkerStateForLine(int lineOneBased) const;
    /// @}

    /// @name Editing, LSP, Diagnostics & Git Gutter
    /// @{
    int currentLineNumber() const;
    void toggleLineComment();
    QStringList editorCompletionsAtLine(int lineOneBased, const QString& linePrefix) const;
    void triggerCompletionPopupAtCursor(const QString& linePrefix, int lineOneBased,
                                        bool manualTrigger = false);
    [[nodiscard]] static bool isMemberAccessCompletionPrefix(const QString& beforeIdent,
                                                             bool isFortran = false);
    [[nodiscard]] static bool shouldAutoTriggerCompletion(const QString& linePrefix,
                                                          int minChars,
                                                          bool isFortran = false);
    [[nodiscard]] bool isVimCommandOrNonInsertMode() const;
    void cancelPendingCompletionAndHide();
    bool saveToFile(const QString& filePath = QString());
    QString currentScopeBreadcrumb() const;
    Q_INVOKABLE void reloadStyle();

    using LanguageMode = services::editor::EditorLanguage;
    void setLanguageMode(LanguageMode mode);
    LanguageMode languageMode() const { return m_languageMode; }
    void setRainbowBracketsEnabled(bool enabled);
    bool rainbowBracketsEnabled() const { return m_rainbowBracketsEnabled; }
    void setDataDocHighlightingEnabled(bool enabled);
    bool dataDocHighlightingEnabled() const { return m_dataDocHighlightingEnabled; }
    void setShowWhitespaceEnabled(bool enabled);
    bool showWhitespaceEnabled() const { return m_showWhitespaceEnabled; }
    void rehighlightDocument();
    QColor activeCanvasBackgroundColor() const;

    void lineNumberAreaPaintEvent(QPaintEvent* event);
    void lineNumberAreaMousePressEvent(QMouseEvent* event);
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
    bool isDraggingExecutionPc() const { return m_draggingExecutionPc; }
    int dragTargetLine() const { return m_dragTargetLine; }
    void lineNumberAreaLeaveEvent(QEvent* event);

    using BreakpointPopoverResult = SourceBreakpointPopoverResult;

    bool shouldOpenEditorContextMenuAt(const QPoint& pos) const;
    void handleBreakpointPopoverResult(const BreakpointPopoverResult& result);

    /// @brief Replaces merged diagnostics and updates `AnchorStore` squiggle spans.
    void setDiagnostics(const QVector<core::utils::LspDiagnostic>& diagnostics);
    /// @brief Updates compiler/build diagnostics independently of LSP diagnostics.
    void setBuildDiagnostics(const QVector<core::utils::LspDiagnostic>& diagnostics);
    /// @brief Returns the active merged diagnostics list.
    QVector<core::utils::LspDiagnostic> diagnostics() const;
    /// @brief Requests go-to-definition at the primary cursor.
    bool triggerGoToDefinition();
    /// @brief Requests LSP `textDocument/references` at the primary cursor (`Shift+F12`).
    bool triggerFindReferencesAtCursor();
    /// @brief Requests LSP `textDocument/references` at 1-based @p oneBasedLine and 0-based @p zeroBasedCol.
    bool triggerFindReferencesAtPosition(int oneBasedLine,
                                         int zeroBasedCol,
                                         const QString& symbolHint = QString());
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
    /// @brief Requests LSP `source.organizeImports` code actions for the active buffer.
    bool triggerOrganizeImports();
    /// @brief Requests LSP `source.fixAll` code actions for the active buffer.
    bool triggerFixAll();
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
    /// @brief Returns the active `LspSymbolHoverCard` instance (or `nullptr` before first invocation).
    [[nodiscard]] LspSymbolHoverCard* symbolHoverCard() const noexcept { return m_symbolHoverCard; }
    /// @brief Hides the active `LspSymbolHoverCard` and cancels any in-flight symbol hover request.
    void dismissSymbolHoverCard();
    /// @brief Dispatches an async LSP symbol hover request at 1-based @p lineOneBased and UTF-16 @p colUtf16.
    bool requestLspSymbolHoverAtPos(int lineOneBased, int colUtf16, const QPoint& globalPos = QPoint());
    /// @brief Dispatches LSP symbol hover at the most recently hovered editor position (used for debugger fallback).
    bool requestLspSymbolHoverAtLastPos(const QPoint& globalPos = QPoint());
    /// @brief Evaluates the full hover priority pipeline (diagnostic -> debugger -> LSP symbol) at @p viewPos.
    bool triggerHoverAtViewPos(const QPoint& viewPos, const QPoint& globalPos = QPoint());
    /// @brief Installs a callback querying whether an active paused debug session owns variable hover.
    void setDebugHoverActiveQuery(std::function<bool()> query);
    /// @brief Explicitly overrides debugger-hover priority (useful for unit tests).
    void setDebugHoverActive(bool active);
    /// @brief Returns true when debugger variable hover has priority over LSP symbol hover.
    [[nodiscard]] bool isDebugHoverActive() const;
    /// @brief Overrides the `LspClientRegistry` used by this editor view (defaults to `LspClientRegistry::instance()`).
    void setLspRegistry(core::LspClientRegistry* registry);
    /// @brief Returns the active `LspClientRegistry` bound to this editor view.
    [[nodiscard]] core::LspClientRegistry* effectiveLspRegistry() const;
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

    /// @name Interactive Org-Mode Actions
    /// @{
    [[nodiscard]] bool isOrgBuffer() const noexcept;
    Q_INVOKABLE bool orgCycleTodo(bool forward = true);
    Q_INVOKABLE bool orgToggleCheckbox();
    Q_INVOKABLE bool orgAlignTable();
    Q_INVOKABLE bool orgOpenLinkAtCursor();
    bool orgOpenLinkAtPosition(int oneBasedLine, int zeroBasedByteCol);
    Q_INVOKABLE bool orgJumpHeading(bool forward = true);
    Q_INVOKABLE bool orgToggleFoldAtCursor();
    QMenu* populateOrgContextSubmenu(QMenu* parentMenu, int clickedLineOneBased, int clickedColZeroBased);
    /// @}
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
    /// @brief Opens the conditional breakpoint editor dialog for `lineOneBased` without pre-toggling.
    void openConditionalBreakpointDialogAtLine(int lineOneBased);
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

    void setEditorPluginMenuHook(EditorPluginMenuHook hook) { m_editorPluginMenuHook = std::move(hook); }
    void setBreakpointPluginMenuHook(BreakpointPluginMenuHook hook) { m_breakpointPluginMenuHook = std::move(hook); }
    void upsertPluginAnnotation(const PluginLineAnnotation& annotation);
    void clearPluginAnnotations(const QString& pluginId = QString(), const QString& idPrefix = QString());
    QVector<PluginLineAnnotation> pluginAnnotations() const { return m_pluginAnnotations; }
    QVector<PluginLineAnnotation> pluginAnnotationsForLine(int lineOneBased) const;

    void setPluginHostBridge(gridlock::core::plugins::PluginHostBridge* bridge);
    gridlock::core::plugins::PluginHostBridge* pluginHostBridge() const noexcept { return m_pluginBridge; }
    [[nodiscard]] bool hasPluginHighlightProviderActive() const noexcept { return m_hasPluginHighlightResult; }
    [[nodiscard]] bool hasPluginOutlineEntries() const noexcept { return !m_pluginOutlineEntries.empty(); }
    [[nodiscard]] const std::vector<core::plugins::PluginOutlineEntry>& pluginOutlineEntries() const noexcept {
        return m_pluginOutlineEntries;
    }
    void refreshPluginLanguageProvidersNow();
    bool applyPluginDocumentData(const core::plugins::PluginDocumentDataResult& result);
    bool applyPluginOutlineResult(const core::plugins::PluginOutlineResult& result);
    void clearPluginLanguageProviderState();
    void setBufferId(uint64_t bufId);
    uint64_t bufferId() const noexcept { return m_bufferId; }
    int32_t editorMode() const noexcept { return m_editorMode; }
    void setEditorMode(int32_t mode);
    void setVimModeEnabled(bool enabled);
    [[nodiscard]] bool isVimModeEnabled() const noexcept;
    void setEmacsModeEnabled(bool enabled);
    [[nodiscard]] bool isEmacsModeEnabled() const noexcept;
    void setupEmacsHostCallbacks();
    void applyPluginBufferText(const QString& fullText);
    QVector<gridlock::core::plugins::ExtmarkRecord> extmarksInLineRange(int startLineOneBased,
                                                                        int endLineOneBased) const;
    QVector<gridlock::core::plugins::PluginDiagnosticRecord> pluginDiagnosticsForLine(int lineOneBased) const;

    int tabWidth() const { return m_tabWidth; }
    void setTabWidth(int spaces);
    void updateTabStopDistance();
    bool hasUnmatchedBracketAtCursor() const { return m_hasUnmatchedBracket; }
    /// @}

    /** @brief Installs predicates querying whether cross-file jump back/forward history is available. */
    void setJumpHistoryQuery(std::function<bool()> canJumpBack, std::function<bool()> canJumpForward) {
        m_canJumpBackQuery = std::move(canJumpBack);
        m_canJumpForwardQuery = std::move(canJumpForward);
    }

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
    void pluginOutlineChanged(uint64_t revision);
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
    void findReferencesRequested(const QString& filePath, const QString& sourceText, int zeroBasedLine,
                                 int utf16Col, const QString& symbolName);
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
    void hideEvent(QHideEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;

public slots:
    void updateLineNumberAreaWidth(int newBlockCount = 0);

private slots:
    void updateLineNumberArea(const QRect& rect, int dy);
    void handleHoverTimeout();
    void highlightCurrentLine();
    void syncLspDocument();
    void onPluginEditorModeChanged(int32_t newMode);

private:
    using AnchoredBreakpoint = SourceAnchoredBreakpoint;
    using ProbedLineCodeActions = SourceProbedLineCodeActions;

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
    [[nodiscard]] bool computeGlobalCursorPopupAnchor(QPoint* outBelowGlobal,
                                                      int* outAnchorHeight) const;
    void presentCompletionPopup(
        const QVector<core::ClangdLspClient::LspCompletionItem>& items);
    void updateCompletionPopupForCursorMove();
    void ensureCodeActionPopup();
    void ensureDiagnosticHoverCard();
    void ensureSymbolHoverCard();
    void cancelPendingSymbolHover();
    void handleSymbolHoverReady(int requestId,
                                const QString& filePath,
                                const QString& markdown,
                                const QPoint& globalPos);
    void ensureSignaturePopup();
    void bindLspRegistrySignals();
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
    void schedulePluginLanguageRefresh();
    void reapplyPluginLanguageTheme();
    void onPluginLanguageProvidersChanged(uint32_t affectedPluginId);
    bool applyOrgEditPlan(const core::org::OrgEditPlan& plan);

    std::shared_ptr<core::editor::BufferEngine> m_sharedEngine;
    core::editor::BufferEngine& m_engine;
    core::editor::BufferEngine::ChangeListenerId m_engineListenerId = 0;
    editor::EditorViewport* m_editorViewport = nullptr;
    editor::EditorController* m_editorController = nullptr;
    LineNumberArea* m_lineNumberArea = nullptr;
    class CodeMinimapWidget* m_minimap = nullptr;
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
    bool m_showWhitespaceEnabled = false;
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
    LspSymbolHoverCard* m_symbolHoverCard = nullptr;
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
    QString m_lastGpuSkipHintPath;
    QString m_lastHoveredWord;
    QTimer* m_hoverTimer = nullptr;
    QTimer* m_lspSyncTimer = nullptr;
    QTimer* m_gitDiffTimer = nullptr;
    QTimer* m_completionTimer = nullptr;
    QTimer* m_inlayHintTimer = nullptr;
    quint64 m_latestCompletionSeq = 0;
    QVector<core::ClangdLspClient::LspCompletionItem> m_latestLocalCompletionItems;
    int m_completionPopupLine = -1;
    int m_completionPopupIdentStartCol = 0;
    bool m_completionPopupManualOrMember = false;
    bool m_inSyncCompletionDispatch = false;
    quint64 m_latestCodeActionSeq = 0;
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
    int m_lastHoverLine = -1;
    int m_lastHoverCol = -1;
    struct PendingSymbolHover {
        int requestId = 0;
        QString filePath;
        uint64_t documentRevision = 0;
        int lineZeroBased = -1;
        int colUtf16 = -1;
        QPoint globalPos;
    };
    PendingSymbolHover m_pendingSymbolHover;
    std::function<bool()> m_debugHoverActiveQuery;
    std::optional<bool> m_debugHoverActiveOverride;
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
    QMetaObject::Connection m_pluginLangProvidersConn;
    QMetaObject::Connection m_pluginLangDocRefreshConn;
    core::LspClientRegistry* m_lspRegistry = nullptr;
    QVector<QMetaObject::Connection> m_lspRegistryConns;
    QTimer* m_pluginLangTimer = nullptr;
    bool m_hasPluginHighlightResult = false;
    core::plugins::PluginDocumentDataResult m_pluginHighlightResult;
    std::vector<core::plugins::PluginOutlineEntry> m_pluginOutlineEntries;
    uint32_t m_pluginOutlineOwnerPluginId = 0u;
    uint64_t m_pluginOutlineRevision = 0u;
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
    std::function<bool()> m_canJumpBackQuery;
    std::function<bool()> m_canJumpForwardQuery;
    struct FoldChevronIconCache {
        uint64_t generation = 0;
        QIcon rightAccent;
        QIcon downAccent;
        QIcon downMuted;
    };
    mutable FoldChevronIconCache m_foldChevronCache;
};

}  // namespace gridlock::ui
