#pragma once

/**
 * @file SourceCodeView.hpp
 * @brief Source code editor widget backed by `BufferEngine`, `EditorViewport`, `EditorController`,
 *        `EditorGutter`, and `TreeSitterService`.
 */

#include <QColor>
#include <QHash>
#include <QMap>
#include <QMargins>
#include <QPair>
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
#include "../../../core/lsp/ClangdLspClient.hpp"
#include "../../../core/utils/SourceCodeFoldEngine.hpp"
#include "../../../core/utils/WorkspaceSecurityGuard.hpp"
#include "../../../services/editor/TreeSitterService.hpp"
#include "../../editor/EditorController.hpp"
#include "../../editor/EditorGutter.hpp"
#include "../../editor/EditorViewport.hpp"
#include "SourceCodeTypes.hpp"
#include "EventPointVisuals.hpp"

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
class LspCompletionPopup;
class VimExCommandBar;

/**
 * @class SourceCodeView
 * @brief Monospace source editor widget with multi-cursor editing, `AnchorStore` breakpoints,
 *        MPI rank markers, background syntax highlighting, code folding, and debugger inspection.
 */
class SourceCodeView : public QWidget {
    Q_OBJECT

public:
    explicit SourceCodeView(QWidget* parent = nullptr);
    explicit SourceCodeView(std::shared_ptr<core::editor::BufferEngine> sharedEngine,
                            QWidget* parent = nullptr);
    ~SourceCodeView() override;

    // --- v0.14 Editor Engine Subsystems ---
    [[nodiscard]] core::editor::BufferEngine& bufferEngine() noexcept { return m_engine; }
    [[nodiscard]] const core::editor::BufferEngine& bufferEngine() const noexcept { return m_engine; }
    [[nodiscard]] std::shared_ptr<core::editor::BufferEngine> sharedBufferEngine() const noexcept {
        return m_sharedEngine;
    }
    [[nodiscard]] editor::EditorViewport* editorViewport() const noexcept { return m_editorViewport; }
    [[nodiscard]] editor::EditorController* editorController() const noexcept { return m_editorController; }
    [[nodiscard]] LineNumberArea* editorGutter() const noexcept { return m_lineNumberArea; }
    [[nodiscard]] services::editor::TreeSitterService* treeSitterService() const noexcept { return m_treeSitter; }

    // --- Document, Cursor, Viewport & Standard Editing Surface ---
    [[nodiscard]] QString toPlainText() const;
    [[nodiscard]] QString getPlainText() const { return toPlainText(); }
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

    enum LineWrapMode { NoWrap = 0, WidgetWidth = 1 };

    [[nodiscard]] LineWrapMode lineWrapMode() const noexcept { return m_lineWrapMode; }
    void setLineWrapMode(LineWrapMode mode);
    [[nodiscard]] QTextOption::WrapMode wordWrapMode() const noexcept { return m_wordWrapMode; }
    void setWordWrapMode(QTextOption::WrapMode mode) noexcept { m_wordWrapMode = mode; }

    [[nodiscard]] const QVector<SourceOverlaySpan>& overlaySpans() const noexcept { return m_overlaySpans; }
    QMenu* createStandardContextMenu();

    // --- Inline Search & Replace & Vim Ex Command Bar ---
    void openFindBar();
    void openReplaceBar();
    void closeFindBar();
    InlineFindBar* findBar() const { return m_findBar; }
    void openExCommandBar(const QString& initialText = QString());
    void closeExCommandBar();
    bool executeExCommand(const QString& rawCmd);
    VimExCommandBar* exCommandBar() const noexcept { return m_exCommandBar; }

    // --- File, Mode & Execution State ---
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

    // --- Gutter Geometry & Code Folding ---
    int gutterIconLaneWidth() const;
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
    bool foldBlockAtLine(int lineOneBased);
    bool unfoldBlockAtLine(int lineOneBased);
    bool toggleFoldAtLine(int lineOneBased);
    void foldAll();
    void unfoldAll();
    void unfoldEnclosingLine(int lineOneBased);
    void setExecutionLine(int lineOneBased);
    void goToLine(int lineOneBased);
    int lineNumberAreaWidth() const;
    int rightViewportMargin() const { return viewportMargins().right(); }
    bool hasRightMarginFill() const { return false; }

    // --- AnchorStore-Backed Breakpoints & MPI Multi-Rank Execution ---
    using BreakpointVisualInfo = SourceBreakpointVisualInfo;
    static QColor colorForRankBreakpoint(int rankFilter);

    void setBreakpoints(const QSet<int>& bps);
    void syncBreakpointMetadata(const QMap<int, BreakpointVisualInfo>& metaByLine);
    const QMap<int, BreakpointVisualInfo>& breakpointVisualInfoMap() const;
    QSet<int> breakpoints() const;
    bool hasBreakpoint(int lineOneBased) const;
    void toggleBreakpoint(int lineNum);
    void setRankBreakpoint(int lineOneBased, int rankFilter, const QString& condition = QString());
    void setConditionalBreakpoint(int lineOneBased, const QString& condition);
    void setBreakpointOptions(int lineOneBased, const QString& condition, int ignoreCount, const QString& logMessage);
    void setBreakpointEnabled(int lineOneBased, bool enabled);
    bool isBreakpointEnabledForLine(int lineOneBased) const;
    void setTemporaryBreakpoint(int lineOneBased, int rankFilter = -1, const QString& condition = QString());
    bool isTemporaryBreakpointForLine(int lineOneBased) const;
    void setBreakpointCommands(int lineOneBased, const QStringList& commands);
    QStringList breakpointCommandsForLine(int lineOneBased) const;
    void removeBreakpointQuietly(int lineOneBased, bool syncRegistry = true);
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

    // --- Inline Variable Ghost Values ---
    void setInlineVariableValues(const QMap<QString, QString>& varValues);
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

    // --- Editing, LSP, Diagnostics & Git Gutter ---
    int getCurrentLineNumber() const;
    void toggleLineComment();
    QStringList editorCompletionsAtLine(int lineOneBased, const QString& linePrefix) const;
    void triggerCompletionPopupAtCursor(const QString& linePrefix, int lineOneBased);
    bool saveToFile(const QString& filePath = QString());
    QString currentScopeBreadcrumb() const;
    Q_INVOKABLE void reloadStyle();

    using LanguageMode = services::editor::EditorLanguage;
    void setLanguageMode(LanguageMode mode);
    LanguageMode languageMode() const { return m_languageMode; }
    void setRainbowBracketsEnabled(bool enabled) { m_rainbowBracketsEnabled = enabled; }
    bool rainbowBracketsEnabled() const { return m_rainbowBracketsEnabled; }
    void setDataDocHighlightingEnabled(bool enabled);
    bool dataDocHighlightingEnabled() const { return m_dataDocHighlightingEnabled; }
    void rehighlightDocument();
    QColor activeCanvasBackgroundColor() const;

    void lineNumberAreaPaintEvent(QPaintEvent* event);
    void lineNumberAreaMousePressEvent(QMouseEvent* event);
    void lineNumberAreaMouseMoveEvent(QMouseEvent* event);
    void lineNumberAreaMouseReleaseEvent(QMouseEvent* event);
    bool isDraggingExecutionPc() const { return m_draggingExecutionPc; }
    int dragTargetLine() const { return m_dragTargetLine; }
    void lineNumberAreaLeaveEvent(QEvent* event);

    bool shouldOpenEditorContextMenuAt(const QPoint& pos) const;
    void handleBreakpointPopoverResult(int lineOneBased, bool wasPreviouslySet, bool accepted,
                                       bool enabledChecked, const QString& condition,
                                       const QString& suspendScope);
    void handleBreakpointPopoverResult(int lineOneBased, bool wasPreviouslySet, bool accepted,
                                       bool enabledChecked, const QString& condition,
                                       const QString& suspendScope, bool removeRequested);

    void setDiagnostics(const QVector<core::utils::LspDiagnostic>& diagnostics);
    void setBuildDiagnostics(const QVector<core::utils::LspDiagnostic>& diagnostics);
    QVector<core::utils::LspDiagnostic> diagnostics() const;
    bool triggerGoToDefinition();

    using GitLineState = SourceGitLineState;
    static QHash<int, GitLineState> parseUnifiedGitDiff(const QString& unifiedDiff);
    void setGitLineStates(const QHash<int, GitLineState>& states);
    GitLineState gitLineState(int oneBasedLine) const;
    [[nodiscard]] QHash<int, GitLineState> gitLineStatesByLine() const;
    Q_INVOKABLE void refreshGitDiffGutter();
    static QString computeUnifiedGitDiffForBuffer(
        const QString& filePath, const QString& bufferText, bool isModified);

    bool renameSymbolAtCursor(const QString& newName);
    static QString detectStructOrClassAtLine(const QString& lineText);
    QMenu* createEditorContextMenuAt(const QPoint& editorPos);
    QMenu* createBreakpointContextMenuAtLine(int lineOneBased, QWidget* menuParent = nullptr);
    QMenu* createTimepointLogpointContextMenuAtLine(int lineOneBased, QWidget* menuParent = nullptr);
    QMenu* createGutterTimepointOrLogpointMenuAtLine(int lineOneBased, QWidget* menuParent = nullptr);
    bool triggerContextActionAtLine(int lineOneBased, const QString& actionSubstring);
    void openExecutionControlForLine(int lineOneBased);
    void handleTimepointGutterCtrlClick(int lineOneBased);
    void setTimepointStartAtLine(int lineOneBased);
    bool setTimepointEndAtLine(int lineOneBased);
    bool clearTimepointOrLogpointAtLine(int lineOneBased);
    bool toggleTimepointOrLogpointEnabledAtLine(int lineOneBased);
    void openLogpointEditorAtLine(int lineOneBased);
    uint64_t timepointIdAtLine(int lineOneBased) const;
    bool hasTimepointAtLine(int lineOneBased) const;
    bool isPendingTimepointStartLine(int lineOneBased) const;
    int pendingTimepointStartLine() const;
    bool hasAnyPendingTimepointStart() const;
    QString timepointRoleBadgeForLine(int lineOneBased) const;
    static QColor timepointBubbleColor() noexcept { return QColor(QStringLiteral("#10B981")); }

    // --- Plugin Hooks, Annotations & Host Bridge ---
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
    void setBufferId(uint64_t bufId);
    uint64_t bufferId() const noexcept { return m_bufferId; }
    int32_t editorMode() const noexcept { return m_editorMode; }
    void setEditorMode(int32_t mode);
    void setVimModeEnabled(bool enabled);
    [[nodiscard]] bool isVimModeEnabled() const noexcept;
    void applyPluginBufferText(const QString& fullText);
    QVector<gridlock::core::plugins::ExtmarkRecord> extmarksInLineRange(int startLineOneBased,
                                                                        int endLineOneBased) const;
    QVector<gridlock::core::plugins::PluginDiagnosticRecord> pluginDiagnosticsForLine(int lineOneBased) const;

    int tabWidth() const { return m_tabWidth; }
    void setTabWidth(int spaces);
    void updateTabStopDistance();
    bool hasUnmatchedBracketAtCursor() const { return m_hasUnmatchedBracket; }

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
    mutable QMap<int, BreakpointVisualInfo> m_cachedBreakpointMap;
    std::vector<editor::RankLocation> m_cachedRankLocations;
    QVector<SourceOverlaySpan> m_overlaySpans;
    QVector<QPair<int, int>> m_hiddenFoldSpans;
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
    QMap<QString, QString> m_inlineVarValues;
    QString m_currentFilePath;
    QString m_lastHoveredWord;
    QTimer* m_hoverTimer = nullptr;
    QTimer* m_lspSyncTimer = nullptr;
    QTimer* m_gitDiffTimer = nullptr;
    QTimer* m_completionTimer = nullptr;
    quint64 m_latestCompletionSeq = 0;
    std::atomic<quint64> m_gitDiffSeq{0};
    QPoint m_lastMousePos;
    QPoint m_lastGlobalMousePos;
    int m_executionLine = -1;
    int m_hoveredGutterLine = -1;
    int m_activeFocusRank = 0;
    bool m_hasActiveRankSelection = false;
    std::optional<core::execution::TriggerScope> m_timepointRankScope;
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
};

}  // namespace gridlock::ui
