/**
 * @file DisassemblyView.hpp
 * @brief Interactive disassembly, control-flow graph, and decompiler view widget.
 *
 * Provides linear assembly browsing with branch flow arcs and bookmark gutter,
 * an interactive 2D Control Flow Graph (CFG) canvas with Manhattan edge routing,
 * MPI rank divergence indicators, and multi-language structured decompilation.
 */

#pragma once
#include <QCheckBox>
#include <QComboBox>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QHash>
#include <QLabel>
#include <QList>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QSplitter>
#include <QStackedWidget>
#include <QString>
#include <QStringList>
#include <QSyntaxHighlighter>
#include <QTextCursor>
#include <QTextDocument>
#include <QVector>
#include <QWidget>
#include <cstdint>
#include <map>

#include "../../../core/binary/CapstoneDecoder.hpp"

namespace gridlock::ui {

/**
 * @brief Represents a directed control-flow branch arc connecting two assembly lines.
 */
struct BranchArc {
    int fromLine = -1;       ///< 0-based source instruction line index.
    int toLine = -1;         ///< 0-based destination instruction line index.
    uint64_t fromAddr = 0;   ///< Originating instruction pointer address.
    uint64_t toAddr = 0;     ///< Target instruction pointer address.
    bool isConditional = false; ///< True if branch is conditional; false if unconditional.
};

/**
 * @brief Structured cross-reference record between two instruction addresses.
 */
struct XrefRecord {
    uint64_t fromAddress = 0;   ///< Calling or branching originating address.
    uint64_t toAddress = 0;     ///< Target destination address.
    QString type;               ///< Reference classification ("CALL", "JMP", "CJMP", "DATA").
    QString mnemonic;           ///< Instruction mnemonic (e.g. call, jmp, je, movsd).
    QString instructionText;    ///< Full disassembly instruction string.
    QString targetSymbol;       ///< Symbolic target or label annotation if resolved.
};

class XrefInspectorDialog;

/**
 * @brief Represents an isolated basic block of linear instructions for CFG analysis.
 */
struct DisasmBasicBlock {
    uint64_t startAddress = 0;  ///< Entry instruction pointer address.
    uint64_t endAddress = 0;    ///< Terminating instruction pointer address.
    QStringList lines;          ///< Raw formatted instruction text lines.
    QList<uint64_t> successors; ///< List of outgoing successor basic block addresses.
    uint64_t trueTarget = 0;    ///< Branch target address taken when condition evaluates true.
    uint64_t falseTarget = 0;   ///< Fallthrough branch target address.
};

/**
 * @brief Syntax highlighter for x86_64 and generic assembly listings.
 */
class AsmSyntaxHighlighter : public QSyntaxHighlighter {
    Q_OBJECT
public:
    explicit AsmSyntaxHighlighter(QTextDocument *parent = nullptr);
    void reloadRules();
protected:
    void highlightBlock(const QString &text) override;
private:
    struct HighlightingRule {
        QRegularExpression pattern;
        QTextCharFormat format;
    };
    QVector<HighlightingRule> highlightingRules;
};

class DisassemblyView;
class DisassemblyTextEdit;

/** @brief Left gutter widget painting branch flow arcs, breakpoints, PC markers, and user bookmarks. */
class BranchFlowGutter : public QWidget {
    Q_OBJECT
public:
    explicit BranchFlowGutter(DisassemblyTextEdit* editor, DisassemblyView* owner);
    QSize sizeHint() const override;
protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
private:
    DisassemblyTextEdit* m_editor = nullptr;
    DisassemblyView* m_owner = nullptr;
};

/** @brief Specialized text editor embedding the branch flow gutter and viewport margins. */
class DisassemblyTextEdit : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit DisassemblyTextEdit(DisassemblyView* owner, QWidget* parent = nullptr);
    int gutterWidth() const { return 52; }
    void updateGutter();
    void paintGutter(QPaintEvent* event);
    int rowAtGutterY(int y) const;
    QPoint gutterClickPointForRow(int row) const;
    void handleGutterClick(const QPoint& pos);
    void handleGutterHover(const QPoint& pos);
    BranchFlowGutter* gutterWidget() const noexcept { return m_gutter; }
protected:
    void resizeEvent(QResizeEvent* event) override;
private:
    DisassemblyView* m_owner = nullptr;
    BranchFlowGutter* m_gutter = nullptr;
};

/**
 * @brief Interactive hybrid assembly listing, CFG graph, and decompiler widget.
 */
class DisassemblyView : public QWidget {
    Q_OBJECT
public:
    explicit DisassemblyView(QWidget *parent = nullptr);
    ~DisassemblyView() override = default;

    /// Number of detected branch flow arcs.
    int branchArcCount() const { return m_branchArcs.size(); }
    /// Number of CFG edges connecting basic blocks.
    int cfgEdgeCount() const { return m_branchArcs.size(); }
    /// Number of partitioned basic blocks.
    int basicBlockCount() const { return m_basicBlocks.size(); }
    /// True if displaying the 2D CFG scene; false if linear assembly text.
    bool isGraphMode() const { return m_graphMode; }
    void setGraphMode(bool enabled);
    /// Toggles view mode between linear assembly and 2D CFG graph.
    void toggleViewMode();
    /// Seeks disassembly, graph, and decompiler views to an instruction address.
    bool seekToAddress(uint64_t address);
    /// Alias updating active PC highlight without resetting CFG mode.
    void setCurrentAddress(uint64_t address) { seekToAddress(address); }
    /// Returns the currently active 64-bit instruction pointer address.
    uint64_t currentAddress() const { return m_currentAddress; }

    /// Clears all disassembly, CFG, and decompiler state to idle empty state.
    void clear();
    /// Loads the built-in startup disassembly fixture (for preview fixtures and unit tests).
    void loadSampleDisassembly() { updateDisassembly(defaultStartupDisassembly()); }
    QString toPlainText() const;
    void setPlainText(const QString& text);
    void setInstructions(const QString& text) { updateDisassembly(text); }
    QTextDocument* document();
    const QTextDocument* document() const;
    QTextCursor textCursor() const;
    void setTextCursor(const QTextCursor& cursor);
    void centerCursor();

    /// Returns list of detected control flow branch arcs.
    const QVector<BranchArc>& branchArcs() const { return m_branchArcs; }
    /// Returns partitioned basic blocks.
    const QVector<DisasmBasicBlock>& basicBlocks() const { return m_basicBlocks; }
    /// Returns the active disassembly function symbol name (empty when none is loaded).
    [[nodiscard]] QString activeSymbol() const { return m_activeSymbol; }
    /// Maps 64-bit instruction address to linear line number.
    int lineForAddress(uint64_t address) const {
        const auto it = m_addrToLine.find(address);
        return (it != m_addrToLine.end()) ? it->second : -1;
    }
    /// Maps linear line number to 64-bit instruction address.
    uint64_t addressForLine(int line) const {
        const auto it = m_lineToAddr.find(line);
        return (it != m_lineToAddr.end()) ? it->second : 0ULL;
    }
    /// Returns callers jumping or branching to targetAddr.
    QVector<uint64_t> xrefsToAddress(uint64_t targetAddr) const;
    /// Returns incoming branch, call, and loop edges targeting targetAddr.
    QVector<XrefRecord> incomingXrefs(uint64_t targetAddr) const;
    /// Returns outgoing calls, branches, and data references from sourceAddr or function.
    QVector<XrefRecord> outgoingXrefs(uint64_t sourceAddr) const;
    /// Opens or refreshes the interactive Xref and call-graph inspector dialog.
    XrefInspectorDialog* openXrefInspector(uint64_t targetAddr);
    /// Returns currently generated decompiled source text.
    QString decompiledPseudocode() const { return m_decompiledPseudocode; }
    /// Checks whether standalone decompiler mode is enabled.
    bool isDecompilerMode() const { return m_decompilerMode; }
    /// Sets standalone decompiler mode active or inactive.
    void setDecompilerMode(bool enabled);

    /// Sets active decompiler target language ("C", "C++", "Pseudocode").
    void setDecompilerTargetLanguage(const QString& lang);
    /// Returns active decompiler target language.
    QString decompilerTargetLanguage() const { return m_targetLang; }
    /// Translates active function instructions into target language.
    QString decompileToLanguage(const QString& lang) const;
    /// Returns reconstructed high-level function signature.
    QString functionSignatureHeader() const { return m_functionSignature; }
    /// Re-decompiles and refreshes the decompiler view.
    void refreshDecompilerView();

    /// Updates the sub-header banner to prominently display the active stepping rank and current PC.
    void setActiveSteppingRank(int rank, uint64_t pc);
    /// Returns the sub-header banner label widget.
    QLabel* functionBannerLabel() noexcept { return m_functionBannerLabel; }
    const QLabel* functionBannerLabel() const noexcept { return m_functionBannerLabel; }

    /// Sets side-by-side CFG + Decompiler split mode.
    void setSplitGraphDecompilerMode(bool enabled);
    /// Checks whether side-by-side split mode is active.
    bool isSplitGraphDecompilerMode() const { return m_splitGraphDecompiler; }
    /// Notifies DisassemblyView whether the C++ SourceCodeView editor is currently visible alongside it.
    void setSourceEditorActive(bool sourceVisible);
    /// Controls whether toggling the decompiler pane also applies the default CFG/Linear mode.
    enum class DecompilerModePolicy : uint8_t { PreserveMode = 0, ApplyDefaultMode = 1 };
    /// Shows or collapses the pseudo-C decompiler pane (optionally applying default CFG/Linear mode).
    void setDecompilerPaneVisible(bool visible, DecompilerModePolicy modePolicy = DecompilerModePolicy::ApplyDefaultMode);
    /// Sets decompiler visibility policy when the source editor is shown alongside disassembly.
    void setDecompilerVisibleWhenSourceShown(bool visible);
    /// Returns true if the pseudo-C decompiler pane is currently visible inside DisassemblyView.
    bool isDecompilerVisible() const;

    /// Maps 1-based decompiler source line to assembly address.
    uint64_t decompilerLineToAddress(int lineNumber) const;
    /// Maps assembly address to 1-based decompiler line.
    int addressToDecompilerLine(uint64_t address) const;
    /// Returns currently active 1-based decompiler line.
    int currentDecompilerLine() const { return m_currentDecompilerLine; }
    /// Selects decompiler line and seeks matching assembly address.
    bool selectDecompilerLine(int lineNumber);
    /// Highlights token across disassembly and decompiler views.
    void highlightToken(const QString& token);
    /// Returns currently highlighted search token.
    QString highlightedToken() const { return m_highlightedToken; }

    /// Updates program counter locations for all active MPI ranks.
    void setRankAddresses(const QHash<int, uint64_t>& rankPcs);
    /// Returns list of MPI ranks currently within the given basic block.
    QVector<int> ranksAtBlock(uint64_t blockStartAddr) const;
    /// Sets the focused MPI rank ID.
    void setSelectedRank(int rankId);
    /// Returns the currently focused MPI rank ID.
    int selectedRank() const { return m_selectedRank; }

    /// Sets the list of MPI ranks participating in a detected deadlock wait-for cycle.
    void setDeadlockCycleRanks(const QVector<int>& cycleRanks);
    /// Returns the list of MPI ranks participating in a deadlock wait-for cycle.
    QVector<int> deadlockCycleRanks() const { return m_deadlockCycleRanks; }

    /// Validates space-separated hex bytes (e.g. "31 c0 90") or "nop [N]" without raw ASCII fallback.
    static bool validatePatchBytes(const QString& spec,
                                   QByteArray* outBytes = nullptr,
                                   int targetInstLen = 0,
                                   QString* outDiagnostic = nullptr);
    /// Returns the inferred machine-code byte length of the instruction at address (or 0 if unknown).
    int instructionByteLength(uint64_t address) const;
    /// Opens a validated hex/NOP patch input dialog for address instead of 1-click NOP clobbering.
    bool promptPatchInstructionDialog(uint64_t address);
    /// Applies live assembly instruction patch at instruction pointer address.
    bool patchInstruction(uint64_t address, const QString& newInstruction);
    /// Returns total number of actively patched assembly instructions.
    int patchedInstructionCount() const { return m_patchedInstructions.size(); }
    /// Returns true when one or more instruction patches are currently active.
    bool hasActivePatches() const noexcept { return !m_patchedInstructions.isEmpty(); }
    /// Reverts all actively applied instruction patches.
    void revertAllPatches();

    /// Sets visibility of the CFG minimap overlay.
    void setGraphMinimapVisible(bool visible);
    /// Checks whether the CFG minimap overlay is visible.
    bool isGraphMinimapVisible() const { return m_graphMinimapVisible; }
    /// Computes viewport coordinates for the CFG minimap overlay.
    QRect minimapRect() const;
    /// Anchors the CFG minimap toggle pill at the top-right corner of the CFG viewport above minimapRect().
    void repositionMinimapOverlay();

    /// Attaches user comment annotation to an instruction address.
    void setAddressComment(uint64_t address, const QString& comment);
    /// Retrieves user comment annotation for an instruction address.
    QString addressComment(uint64_t address) const;
    /// Toggles user bookmark at an instruction address.
    bool toggleBookmark(uint64_t address);
    /// Checks whether an address has an active user bookmark.
    bool isBookmarked(uint64_t address) const;
    /// Returns sorted list of all active user bookmark addresses.
    QVector<uint64_t> bookmarkedAddresses() const;

    /// Replaces the displayed set of exact instruction-address breakpoints in the disassembly gutter.
    void setBreakpointAddresses(const QSet<uint64_t>& addresses);
    /// Sets or clears the disassembly gutter breakpoint marker for exact instruction @p address.
    void setBreakpointAddress(uint64_t address, bool enabled);
    /// Toggles the disassembly gutter breakpoint marker at exact instruction @p address and emits `addressBreakpointToggled`.
    bool toggleBreakpointAtAddress(uint64_t address);
    /// Returns true if an instruction-address breakpoint marker is active at @p address.
    [[nodiscard]] bool hasBreakpointAtAddress(uint64_t address) const noexcept { return m_breakpointAddresses.contains(address); }
    /// Returns all active instruction-address breakpoint markers displayed in the disassembly gutter.
    [[nodiscard]] const QSet<uint64_t>& breakpointAddresses() const noexcept { return m_breakpointAddresses; }
    /// Resolves a gutter Y coordinate to its 0-based `QTextBlock` row index (or `-1` if outside text blocks).
    [[nodiscard]] int gutterRowAtY(int y) const;
    /// Resolves a gutter Y coordinate to its exact instruction address, returning `0` on non-instruction header/label rows.
    [[nodiscard]] uint64_t addressAtGutterY(int y) const;
    /// Returns the gutter click point (in `gutterWidget()` coordinates) targeting exact instruction @p address.
    [[nodiscard]] QPoint gutterClickPointForAddress(uint64_t address) const;
    /// Returns the linear disassembly gutter widget (for layout/hit-testing).
    [[nodiscard]] BranchFlowGutter* gutterWidget() const noexcept { return m_linearEdit ? m_linearEdit->gutterWidget() : nullptr; }

    /// Returns ordered list of cross-view context menu action labels for an instruction address.
    QStringList contextActionNamesForAddress(uint64_t address) const;
    /// Executes a named cross-view context menu action for the specified instruction address.
    bool triggerContextAction(uint64_t address, const QString& actionName);
    /// Returns the unclipped pixel width computed for the CFG basic block starting at blockStartAddr.
    int blockWidthForAddress(uint64_t blockStartAddr) const;
    /// Returns the address of the instruction immediately following currentAddr in the parsed listing.
    uint64_t nextInstructionAddress(uint64_t currentAddr) const;
    /// Checks whether the rendered CFG basic block containing addr displays an active instruction marker.
    bool activeCfgBlockContainsInstructionMarker(uint64_t addr) const;
    /// Returns the active point size of the linear assembly and decompiler font.
    int codeFontPointSize() const;
    /// Returns the 64-bit instruction address at the current linear cursor (falling back to currentAddress()).
    uint64_t selectedInstructionAddress() const {
        const auto it = m_lineToAddr.find(textCursor().blockNumber());
        return (it != m_lineToAddr.end()) ? it->second : m_currentAddress;
    }
    /// Returns total number of instruction context menus invoked on Linear, CFG, or Decompiler views.
    int contextMenuPopupCount() const { return m_contextMenuPopupCount; }
    /// Returns the 64-bit target instruction address of the most recently invoked context menu.
    uint64_t lastContextMenuAddress() const { return m_lastContextMenuAddress; }
    /// Attaches structured Capstone decoded instruction metadata for exact CFG and register tooltips.
    void setDecodedInstructions(const QVector<gridlock::core::DecodedInstruction>& instructions);
    /// Formats a compact register read/write summary (e.g. "R: rbp, rsp | W: rsp") for @p address.
    QString instructionRegisterSummary(uint64_t address) const;
    /// Formats a multi-line hover tooltip with instruction bytes, target, and register read/write sets.
    QString instructionTooltipText(uint64_t address) const;

signals:
    /// Emitted when an instruction address is selected by click or seek.
    void addressSelected(uint64_t address);
    /// Emitted when the user toggles a breakpoint directly on an instruction address in the disassembly gutter or menu.
    void addressBreakpointToggled(uint64_t address, bool isSet);
    /// Emitted when the user selects "Seek in Memory View" on an instruction address.
    void seekInMemoryViewRequested(uint64_t address);
    /// Emitted when an assembly instruction is patched.
    void instructionPatched(uint64_t address, const QByteArray& newBytes);
    /// Emitted when all DisassemblyView instruction patches are reverted.
    void patchesReverted();
    /// Emitted whenever active binary patch state changes (empty vs non-empty).
    void patchesChanged(bool hasPatches);
    /// Emitted when the user requests Reference Manual documentation for a symbol or mnemonic.
    void documentationRequested(const QString& symbol);
    /// Emitted when the user selects "Open Address in Programmer's Calculator" on an instruction row.
    void sendToCalculatorRequested(const QString& text);
    /// Emitted when the user clicks "Step Instruction (stepi)" in the Disassembly toolbar.
    void stepInstructionRequested();
    /// Emitted when the user clicks "Next Instruction (nexti)" in the Disassembly toolbar.
    void nextInstructionRequested();
    /// Emitted when the user selects "Run to Instruction Address" from the disassembly context menu.
    void runToAddressRequested(uint64_t address);
    /// Emitted when the user selects "Jump / Set PC to Address" from the disassembly context menu.
    void jumpToAddressRequested(uint64_t address);
    /// Emitted when the user clicks the compact close button on the disassembly header.
    void closeRequested();

public slots:
    /// Loads and analyzes new assembly code listing.
    void updateDisassembly(const QString& asmCode);
    /// Loads assembly text paired with structured Capstone decoded instructions.
    void updateDisassembly(const QString& asmCode,
                           const QVector<gridlock::core::DecodedInstruction>& decodedInstructions);
    /// Compatibility alias for updateDisassembly.
    void setDisassembly(const QString& asmCode) { updateDisassembly(asmCode); }
    /// Reloads appearance styling and fonts from configuration and ThemeManager.
    void reloadStyle();
    /// Returns the active canvas background QColor resolved from ThemeManager.
    QColor activeCanvasBackgroundColor() const;
    /// Returns the cumulative number of CFG scene rebuilds performed (diagnostic/test hook).
    int cfgRebuildCount() const { return m_cfgRebuildCount; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    friend class DisassemblyTextEdit;
    friend class BranchFlowGutter;

    /// Parses assembly instructions, branch flow arcs, and basic blocks.
    void parseDisassembly(const QString& asmCode);
    /// Schedules a coalesced CFG rebuild (skipping when hidden or unchanged).
    void scheduleCfgRebuild(bool force = false);
    /// Reconstructs 2D basic-block cards and orthogonal Manhattan edges in the CFG scene.
    void rebuildCfgScene();
    /// Synchronizes linear, CFG graph, and decompiler stacked pages and toggle state.
    void updateViewModeLayout();
    /// Synchronizes `#disasmModeBadge` label and fixed unclipped width for the active mode.
    void syncModeBadge();
    /// Highlights the active instruction row in the linear assembly listing.
    void highlightActiveInstruction();
    /// Highlights the mapped pseudocode line in the decompiler view.
    void highlightActiveDecompilerLine();
    /// Constructs and connects the embedded decompiler pane inside the splitter.
    void setupDecompilerUi(QSplitter* splitSplitter, const QFont& font);
    /// Re-anchors the CFG viewport horizontally and vertically to the active basic block.
    void alignCfgViewportToActiveBlock(bool forceLeftAnchor = false);
    /// Collects formatted instruction and function header lines for a CFG basic block.
    QStringList collectCfgBlockLines(int blockIndex, QStringList* outRawLines = nullptr) const;
    /// Normalizes a raw objdump/GDB disassembly line, separating template symbols from mnemonics.
    static QString normalizeDisassemblyLine(const QString& rawLine);
    /// Extracts address, optional symbol tag, mnemonic, and operands using balanced angle brackets.
    static bool splitDisassemblyLine(const QString& line, uint64_t* outAddr, QString* outSymbol,
                                     QString* outMnemonic, QString* outOperands);
    /// Elides overly long demangled symbols/operands in CFG cards while preserving full tooltips.
    static QString formatCfgDisplayLine(const QString& rawLine);
    QString applyUserCommentsToListing(const QString& rawCode) const;
    QString applyPatchesToListing(const QString& rawCode) const;
    void updateSelectedInstructionMetadata(uint64_t address);
    static QString defaultStartupDisassembly();

    QLabel* m_modeBadge = nullptr;
    QLabel* m_headerBadge = nullptr;
    QLabel* m_signatureLabel = nullptr;
    QLabel* m_functionBannerLabel = nullptr;
    QLabel* m_statsBadge = nullptr;
    QPushButton* m_stepiBtn = nullptr;
    QPushButton* m_nextiBtn = nullptr;
    QPushButton* m_modeToggleBtn = nullptr;
    QPushButton* m_minimapToggleBtn = nullptr;
    QPushButton* m_decompilerToggleBtn = nullptr;
    QPushButton* m_splitToggleBtn = nullptr;
    QPushButton* m_closeBtn = nullptr;
    QStackedWidget* m_stack = nullptr;
    QWidget* m_splitViewContainer = nullptr;
    QWidget* m_decompilerPage = nullptr;
    DisassemblyTextEdit* m_linearEdit = nullptr;
    QGraphicsView* m_cfgView = nullptr;
    QGraphicsScene* m_cfgScene = nullptr;
    QPlainTextEdit* m_decompilerEdit = nullptr;
    QCheckBox* m_autoRefreshCheck = nullptr;
    QPushButton* m_refreshDecompilerBtn = nullptr;
    QPushButton* m_revertPatchesBtn = nullptr;
    QComboBox* m_targetLangCombo = nullptr;
    AsmSyntaxHighlighter* m_highlighter = nullptr;

    QVector<BranchArc> m_branchArcs;
    QVector<DisasmBasicBlock> m_basicBlocks;
    std::map<uint64_t, int> m_addrToLine;
    std::map<int, uint64_t> m_lineToAddr;
    QHash<int, uint64_t> m_rankAddresses;
    mutable QHash<int, uint64_t> m_decompilerLineToAddr;
    mutable QHash<uint64_t, int> m_addrToDecompilerLine;
    QHash<uint64_t, QString> m_userComments;
    QHash<uint64_t, QString> m_patchedInstructions;
    QVector<int> m_deadlockCycleRanks;
    QSet<uint64_t> m_bookmarks;
    QSet<uint64_t> m_breakpointAddresses;
    QString m_baseDisassembly;
    uint64_t m_currentAddress = 0ULL;
    int m_selectedRank = 0;
    int m_currentDecompilerLine = -1;
    bool m_updatingDecompilerCursor = false;
    bool m_graphMode = false;
    bool m_decompilerMode = false;
    bool m_splitGraphDecompiler = false;
    bool m_sourceEditorActive = true;
    bool m_graphMinimapVisible = true;
    /// True after user wheel/drag/key scrolling until next seek or load.
    bool m_cfgUserScrolled = false;
    /// Reentrancy guard preventing programmatic scroll anchoring from flagging user scroll.
    bool m_aligningCfgViewport = false;
    /// Scene bounding box of the active or entry CFG basic block for camera tracking.
    QRectF m_activeCfgBlockRect;
    /// Scene Y center of the active instruction line inside the active CFG block.
    qreal m_activeCfgInstY = 0.0;
    QString m_activeSymbol;
    QString m_functionSignature;
    QString m_targetLang = QStringLiteral("C");
    QString m_decompiledPseudocode;
    QString m_highlightedToken;
    void execAddressContextMenu(uint64_t addr, const QPoint& globalPos, QMenu* baseMenu = nullptr);
    int m_contextMenuPopupCount = 0;
    uint64_t m_lastContextMenuAddress = 0;
    XrefInspectorDialog* m_xrefDialog = nullptr;
    QVector<XrefRecord> m_xrefs;
    QVector<gridlock::core::DecodedInstruction> m_decodedInstructions;
    QHash<uint64_t, gridlock::core::DecodedInstruction> m_decodedByAddr;
    QTimer* m_cfgRebuildTimer = nullptr;
    bool m_cfgRebuildPending = false;
    uint64_t m_lastCfgBuiltAddress = 0ULL;
    QHash<int, uint64_t> m_lastCfgBuiltRankPcs;
    int m_cfgRebuildCount = 0;
};

}  // namespace gridlock::ui

