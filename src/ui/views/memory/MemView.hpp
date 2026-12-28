/**
 * @file MemView.hpp
 * @brief Memory hex dump and differential inspection view widget.
 *
 * Provides synchronized hexadecimal and ASCII memory dumps, address seeking,
 * MPI rank memory diff overlays with changed-byte highlighting, and binary/matrix export.
 */

#pragma once
#include <QByteArray>
#include <QHash>
#include <QMetaObject>
#include <QPointer>
#include <QString>
#include <QWidget>
#include <cstdint>
#include <functional>
#include "../../../core/hpc/dwarf/DwarfStructLayoutAnalyzer.hpp"
#include "../../../core/hpc/memory/MemoryDiffer.hpp"
#include "../../widgets/IDetachablePane.hpp"
#include "MemoryRankDiffCoordinator.hpp"

class QLineEdit;
class QSpinBox;
class QPushButton;
class QTabWidget;
class QTextEdit;
class QComboBox;
class QLabel;
class QStackedWidget;
class QTextCursor;
class QToolButton;

namespace gridlock::ui {

class DetachablePaneHost;
class MemoryProfilerWidget;

/**
 * @brief Workstation memory inspector displaying hex dumps, cross-rank diffs, and library treemaps.
 */
class MemView : public QWidget, public IDetachablePane {
    Q_OBJECT
public:
    /// Resolves a hex literal or register/symbol expression (e.g. `$rsp`) for a given MPI rank.
    using RankAddressResolver = std::function<uint64_t(int rank, const QString& expr, bool* okOut)>;
    /// Reads `length` raw bytes at `address` from `rank` (`process_vm_readv` + GDB/DAP fallback).
    using RankBytesFetcher = std::function<QByteArray(int rank, uint64_t address, int length)>;
    /// Queries the live OS child PID for `rank` (`0` when no active target rank is running).
    using RankPidGetter = std::function<qint64(int rank)>;
    /// Resolves a DWARF struct layout report for `(StructType*)0x...` typed memory overlays.
    using StructLayoutResolver = std::function<gridlock::core::hpc::StructLayoutReport(const QString& typeName)>;

    explicit MemView(QWidget* parent = nullptr);
    ~MemView() override;

    /// Sets callback used to resolve `(StructType*)0x...` cast expressions into DWARF struct layouts.
    void setStructLayoutResolver(StructLayoutResolver resolver) { m_structResolver = std::move(resolver); }
    /// Applies a typed struct overlay at @p baseAddress onto the rendered hex/ASCII dump.
    void setTypedStructOverlay(const gridlock::core::hpc::StructLayoutReport& layout, uint64_t baseAddress);
    /// Clears any active typed struct overlay.
    void clearTypedStructOverlay();
    /// Parses a `(StructType*)0x...` expression, resolves its layout, seeks to the address, and renders the overlay.
    bool applyTypedCastExpression(const QString& expr);
    /// Returns true when a valid typed struct overlay is currently active.
    bool hasTypedStructOverlay() const { return m_hasTypedOverlay && m_typedOverlay.isValid(); }
    /// Returns the currently rendered HTML inside the hex dump viewport.
    QString renderedDumpHtml() const;

    /// Binds live rank address resolution, `process_vm_readv` / debugger byte reads, and PID lookup.
    void setLiveMemoryCallbacks(RankAddressResolver resolver,
                                RankBytesFetcher fetcher,
                                RankPidGetter pidGetter = {});

    /// Synchronizes active rank/PID context with `MemoryProfilerWidget` and refreshes when visible.
    void notifyRankStoppedOrSelected(int rank, qint64 pid, int rankCount);
    /// Synchronizes MemView's inspected rank to global focused @p rank unless `Pin Rank` is enabled.
    void setFocusedRank(int rank, int rankCount = -1);
    /// Returns the 0-based MPI rank currently targeted by MemView.
    int focusedRank() const;
    /// Returns true when `Pin Rank` is toggled on (suppresses automatic global focused-rank updates).
    bool isRankPinned() const;
    /// Toggles `Pin Rank` mode on or off.
    void setRankPinned(bool pinned);
    /// Returns true when the `LIBRARY MEMORY MAP` view is currently selected.
    bool isMemoryMapMode() const;
    /// Returns the embedded visual library and heap memory profiler widget (nullptr until LIBRARY MEMORY MAP is opened or ensureMemoryProfiler() is called).
    MemoryProfilerWidget* memoryProfiler() const { return m_profilerWidget; }
    /// Materializes and returns the embedded visual library and heap memory profiler widget on demand.
    MemoryProfilerWidget* ensureMemoryProfiler();

    /// Updates the toolbar source badge label (`IDLE (NO BINARY)`, `STATIC ELF (READ-ONLY)`, `LIVE RANK ...`).
    void setSourceModeLabel(const QString& label);
    /// Clears hex dump viewport, buffers, patches, profiler state, and resets source badge to `IDLE (NO BINARY)`.
    void clear();

    /// Loads raw hex string data starting at beginAddress.
    void setMemoryData(qint64 beginAddress, const QString& hexContents);
    /// Loads binary byte array data at formatted address.
    void setMemoryData(const QString& address, const QByteArray& data);
    /// Highlights memory differences between two MPI ranks.
    void displayMemoryDiff(const gridlock::core::hpc::CompareResult& result, void* remoteAddr);
    /// Renders a multi-rank or multi-thread comparison batch into per-target tabs inside MemView.
    void displayTabbedMemoryDiff(const MemoryDiffBatchResult& batch);
    /// Switches MemView into the tabbed Rank Diff view and focuses the address/expression input.
    void openRankDiffMode();
    /// Returns true when the tabbed Rank Diff view is currently active.
    [[nodiscard]] bool isRankDiffMode() const;
    /// Returns the embedded QTabWidget hosting per-rank/per-thread diff tabs.
    [[nodiscard]] QTabWidget* diffTabWidget() const noexcept { return m_diffTabWidget; }

    /// Seeks memory dump viewport to 64-bit target address.
    bool seekToAddress(uint64_t address);
    /// Returns true when the user has explicitly pinned a memory watch address or pinned the rank.
    [[nodiscard]] bool hasPinnedWatchAddress() const noexcept { return m_hasUserPinnedWatch || isRankPinned(); }
    /// Marks or clears whether the current memory address was explicitly pinned by the user.
    void setPinnedWatchAddress(bool pinned) noexcept { m_hasUserPinnedWatch = pinned; }
    /// Synchronizes MemView to the stack pointer (@p spAddress or @p regExpr such as `$rsp`/`$sp`) when no watch address is pinned.
    bool syncStackPointerIfUnpinned(uint64_t spAddress, const QString& regExpr = QString());
    /// Configures typed GDB `x/FMT` view (`x/16gx`, `x/16wx`, `x/16fx`, `x/8gf`, `x/32bx`) and seeks to @p address.
    bool applyExamineFormat(uint64_t address, const QString& xFormat);
    /// Returns the most recently applied `x/FMT` specifier (empty if default raw hex).
    [[nodiscard]] QString activeExamineFormat() const { return m_activeExamineFormat; }
    /// Returns active 64-bit base memory address.
    uint64_t currentBaseAddress() const { return m_currentBaseAddress; }
    /// Returns number of modified bytes detected in the current view.
    int changedByteCount() const { return m_changedByteCount; }
    /// Applies live byte patches at specified virtual memory address.
    bool patchBytes(uint64_t address, const QByteArray& newBytes);
    /// Returns total number of actively patched bytes.
    int patchedByteCount() const { return m_patchedBytes.size(); }
    /// Reverts all actively applied live byte patches and restores baseline memory.
    void revertAllPatches();
    /// Cached semantic colors resolved once per theme change from ThemeManager::activePalette().
    struct ThemeColors {
        QColor canvasBg;
        QColor headerBg;
        QColor headerFg;
        QColor addressFg;
        QColor hexByteFg;
        QColor zeroByteFg;
        QColor asciiFg;
        QColor changedDiffFg;
        QColor patchedFg;
        QColor diffBadgeBg;
        QColor diffBadgeFg;
        QColor overlayBannerFg;
        QColor overlayFieldFg;
        QColor overlayTypeFg;
        QColor overlayValueFg;
        QColor overlayPaddingFg;
        QColor placeholderFg;
        QColor sourceLiveFg;
        QColor sourceStaticFg;
        QColor sourceIdleFg;
    };

    /// Returns the active canvas background QColor resolved from ThemeManager.
    QColor activeCanvasBackgroundColor() const;
    /// Returns the active non-zero hex byte text QColor resolved from ThemeManager.
    QColor activeHexTextColor() const;
    /// Returns all cached semantic ThemeManager colors resolved for MemView.
    [[nodiscard]] const ThemeColors& resolvedThemeColors() const noexcept { return m_themeColors; }
    /// Reloads hex dump viewport and control header styles from ThemeManager.
    Q_INVOKABLE void reloadStyle();

    // --- IDetachablePane contract ---
    [[nodiscard]] QString paneId() const override { return QStringLiteral("memory.view"); }
    [[nodiscard]] QString paneTitle() const override { return tr("Memory View"); }
    [[nodiscard]] QSize preferredFloatingSize() const override { return QSize(1120, 720); }
    void onDetachedChanged(bool detached) override { m_isPoppedOut = detached; }
    void onThemeChanged() override { reloadStyle(); }

    /// Binds an external DetachablePaneHost (e.g. MainWindow BottomConsoleTabs slot).
    void setDetachablePaneHost(DetachablePaneHost* host);
    [[nodiscard]] DetachablePaneHost* detachablePaneHost() const noexcept;
    /// Toggles floating window mode for MemView via DetachablePaneHost.
    void setPoppedOut(bool poppedOut);
    /// Returns true when MemView is currently detached into its floating window.
    bool isPoppedOut() const { return m_isPoppedOut; }
    /// Resolves the 0-based byte offset in m_lastRawData corresponding to a QTextCursor inside the hex dump.
    int byteOffsetAtCursor(const QTextCursor& cursor) const;
    /// Resolves the 0-based byte offset in m_lastRawData under viewport coordinate @p pos.
    int byteOffsetAtPosition(const QPoint& pos) const;
    /// Formats the 64-bit (or 32-bit fallback) little-endian word starting at @p byteOffset as "0x...".
    QString wordHexAtByteOffset(int byteOffset, int* outBitWidth = nullptr) const;

protected:
    /// Synchronizes theme styling when the view becomes visible after a theme change.
    void showEvent(QShowEvent* event) override;

signals:
    /// Emitted when bytes are patched at target memory address.
    void bytesPatched(uint64_t address, const QByteArray& newBytes);
    /// Emitted when user initiates a manual memory read.
    void requestMemory(const QString& address, int length);
    /// Emitted when user requests cross-rank memory difference comparison.
    void requestMemoryDiff(int baseRank, int targetRank, const QString& address, int length);
    /// Emitted when user requests an asynchronous tabbed rank or thread memory comparison.
    void requestTabbedMemoryDiff(const gridlock::ui::MemoryDiffRequest& request);
    /// Emitted when user selects "Open Address / Word in Programmer's Calculator" from the hex dump context menu.
    void sendToCalculatorRequested(const QString& text);
    /// Emitted when the user changes MemView's Base rank while unpinned.
    void rankSelected(int rank);

private slots:
    void onReadClicked();
    void onExportMatrixClicked();
    void onDiffClicked();

private:
    QString formatHexDump(qint64 startAddress, const QString& hexData);
    QString formatHexDumpHtml(uint64_t startAddress, const QByteArray& currentData, const QByteArray& prevData);
    QString formatDiffTabHtml(const MemoryDiffTargetEntry& baseline,
                              const MemoryDiffTargetEntry& target,
                              int* diffCountOut) const;
    void rerenderTabbedDiff();
    void ensureDiffEmptyStateTab();
    void setHexControlsVisible(bool visible);
    void refreshThemeColorCache();
    DetachablePaneHost* ensureStandalonePaneHost();
    static uint64_t parseHexAddress(const QString& address, bool* okOut = nullptr);

    QWidget* m_contentContainer = nullptr;
    QWidget* m_headerBar = nullptr;
    QPointer<DetachablePaneHost> m_paneHost;
    QMetaObject::Connection m_standalonePopOutConn;
    QLineEdit* m_addressEdit = nullptr;
    QSpinBox* m_lengthBox = nullptr;
    QPushButton* m_readBtn = nullptr;
    QPushButton* m_exportBtn = nullptr;
    QComboBox* m_typeBox = nullptr;
    QComboBox* m_diffScopeCombo = nullptr;
    QSpinBox* m_baselineRankBox = nullptr;
    QSpinBox* m_targetRankBox = nullptr;
    QLineEdit* m_diffTargetsEdit = nullptr;
    QPushButton* m_pinRankBtn = nullptr;
    QPushButton* m_diffBtn = nullptr;
    QPushButton* m_hexModeBtn = nullptr;
    QPushButton* m_mapModeBtn = nullptr;
    QPushButton* m_diffModeBtn = nullptr;
    QToolButton* m_popOutBtn = nullptr;
    QLabel* m_sourceBadge = nullptr;
    QList<QWidget*> m_hexOnlyWidgets;
    QStackedWidget* m_viewStack = nullptr;
    QTextEdit* m_dumpEdit = nullptr;
    QTabWidget* m_diffTabWidget = nullptr;
    MemoryDiffBatchResult m_lastDiffBatch;
    bool m_hasDiffBatch = false;
    QWidget* m_profilerPlaceholder = nullptr;
    MemoryProfilerWidget* m_profilerWidget = nullptr;
    int m_lastProfilerRankCount = 1;
    int m_lastProfilerRank = 0;

    QByteArray m_lastRawData;
    QByteArray m_previousRawData;
    QByteArray m_lastDiffBaselineData;
    QByteArray m_unpatchedRawData;
    QHash<uint64_t, char> m_patchedBytes;
    ThemeColors m_themeColors;
    uint64_t m_currentBaseAddress = 0ULL;
    uint64_t m_previousBaseAddress = 0ULL;
    int m_changedByteCount = 0;
    int m_focusedRank = 0;
    bool m_hasDiffBaseline = false;
    bool m_isPoppedOut = false;
    bool m_hasUserPinnedWatch = false;
    QString m_lastStyledThemeId;
    QString m_activeExamineFormat;
    RankAddressResolver m_addressResolver = {};
    RankBytesFetcher m_bytesFetcher = {};
    RankPidGetter m_pidGetter = {};
    StructLayoutResolver m_structResolver = {};
    gridlock::core::hpc::StructLayoutReport m_typedOverlay = {};
    uint64_t m_typedOverlayBaseAddress = 0ULL;
    bool m_hasTypedOverlay = false;
};

}  // namespace gridlock::ui
