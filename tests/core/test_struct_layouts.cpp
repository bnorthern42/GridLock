/**
 * @file test_struct_layouts.cpp
 * @brief Compile-time LP64 (`x86_64` & `aarch64`) memory-layout, alignment, and cache-line regression locks.
 */

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include <QtTest/QtTest>

#include "RankState.hpp"
#include "cli/BatchReportExporter.hpp"
#include "core/analyzers/FloatingPointDiagnostics.hpp"
#include "core/binary/CapstoneDecoder.hpp"
#include "core/binary/ElfBinaryInspector.hpp"
#include "core/editor/EditHistory.hpp"
#include "core/execution_control/EventPointRegistry.hpp"
#include "core/execution_control/EventPointTypes.hpp"
#include "core/execution_control/TimepointTracker.hpp"
#include "core/execution_control/TriggerEvaluator.hpp"
#include "core/hpc/IBackendCoordinator.hpp"
#include "core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "core/hpc/analysis/FortranArrayDescriptorResolver.hpp"
#include "core/hpc/analysis/MpiCollectiveAnalyzer.hpp"
#include "core/hpc/analysis/MpiQueueAnalyzer.hpp"
#include "core/hpc/analysis/SysVAmd64AbiDecoder.hpp"
#include "core/hpc/dwarf/DwarfStructLayoutAnalyzer.hpp"
#include "core/hpc/dwarf/LibdwDwarfReader.hpp"
#include "core/hpc/gdb/GdbMiParser.hpp"
#include "core/hpc/gdb/MpiLauncherCommandBuilder.hpp"
#include "core/hpc/openmp/LibgompFallbackInspector.hpp"
#include "core/hpc/openmp/OmpConcurrencyAnalyzer.hpp"
#include "core/hpc/openmp/OmpdInspector.hpp"
#include "core/hpc/openmp/ThreadAffinityProbe.hpp"
#include "core/hpc/pmpi/GridlockPmpiReplay.h"
#include "core/hpc/pmpi/GridlockPmpiShm.h"
#include "core/mcp/McpPluginBridge.hpp"
#include "core/models/VariableNode.hpp"
#include "core/mpi/MpiCollectiveValidator.hpp"
#include "core/mpi/MpiDatatypeRegistry.hpp"
#include "gridlock/plugin_api.h"
#include "ui/dialogs/search/CommandPaletteDialog.hpp"
#include "ui/editor/EditorGutter.hpp"
#include "ui/views/editor/EventPointVisuals.hpp"
#include "ui/views/editor/SourceCodeTypes.hpp"

#if defined(__LP64__)

// --- C99 Plugin ABI v2.2 & PMPI SHM v5 strict LP64 locks ---
static_assert(GRIDLOCK_PLUGIN_API_VERSION == 0x00020002u);
static_assert(GRIDLOCK_PMPI_SHM_VERSION == 5u);
static_assert(sizeof(gridlock_host_api_t) == 184u);
static_assert(offsetof(gridlock_host_api_t, mcp) == 80u);
static_assert(offsetof(gridlock_host_api_t, lang) == 88u);
static_assert(offsetof(gridlock_host_api_t, ide) == 96u);
static_assert(sizeof(gridlock_lang_api_t) == 128u);
static_assert(sizeof(gridlock_ide_api_t) == 120u);
static_assert(sizeof(gridlock_lang_metadata_desc_t) == 104u);
static_assert(sizeof(gridlock_parsed_diagnostic_t) == 40u);
static_assert(sizeof(gridlock_diag_parser_desc_t) == 56u);
static_assert(sizeof(gridlock_highlight_span_t) == 12u);
static_assert(sizeof(gridlock_injection_span_t) == 16u);
static_assert(sizeof(gridlock_fold_range_t) == 12u);
static_assert(sizeof(gridlock_outline_entry_t) == 40u);
static_assert(sizeof(gridlock_dbg_api_t) == 272u);
static_assert(sizeof(gridlock_diag_api_t) == 120u);
static_assert(sizeof(gridlock_ui_api_t) == 272u);
static_assert(offsetof(gridlock_dbg_api_t, query_timepoints) == 168u);
static_assert(offsetof(gridlock_dbg_api_t, register_launch_hook) == 176u);
static_assert(offsetof(gridlock_dbg_api_t, unregister_launch_hook) == 184u);
static_assert(offsetof(gridlock_dbg_api_t, focus_rank) == 192u);
static_assert(offsetof(gridlock_diag_api_t, clear_diagnostics) == 16u);
static_assert(offsetof(gridlock_diag_api_t, set_file_diagnostics) == 24u);
static_assert(offsetof(gridlock_diag_api_t, clear_file_diagnostics) == 32u);
static_assert(offsetof(gridlock_ui_api_t, close_pane) == 168u);
static_assert(offsetof(gridlock_ui_api_t, publish_profile_dataset) == 176u);
static_assert(offsetof(gridlock_ui_api_t, publish_profile_artifact) == 184u);
static_assert(sizeof(gridlock_draw_cmd_t) == 64u);
static_assert(sizeof(gridlock_mcp_tool_spec_t) == 128u);
static_assert(sizeof(gridlock_pmpi_comm_entry_t) == 1152u);
static_assert(offsetof(gridlock_pmpi_comm_entry_t, world_ranks) == 80u);
static_assert(offsetof(gridlock_pmpi_rank_shm_t, seq) == 64u);
static_assert(offsetof(gridlock_pmpi_rank_shm_t, in_finalize) == 128u);
static_assert(offsetof(gridlock_pmpi_rank_shm_t, entries) == 192u);
static_assert(sizeof(gridlock_pmpi_rank_shm_t) == 219712u);

// --- Hot-path C++ struct LP64 optimal-size locks ---
static_assert(sizeof(gridlock::ui::editor::RankLocation) == 16u);
static_assert(sizeof(gridlock::core::execution::EventPointSpec) <= 512u);
static_assert(sizeof(gridlock::core::execution::HitHistoryRecord) <= 216u);
static_assert(sizeof(gridlock::core::execution::EventAction) <= 120u);
static_assert(sizeof(gridlock::core::execution::TimepointHitEntry) <= 104u);
static_assert(sizeof(gridlock::core::execution::RankTimingStats) == 56u);
static_assert(sizeof(gridlock::core::execution::TriggerDecision) <= 40u);
static_assert(sizeof(gridlock::core::execution::EventPointFilter) <= 64u);
static_assert(sizeof(gridlock::core::hpc::GompThreadRecord) <= 216u);
static_assert(sizeof(gridlock::core::hpc::GompTeamStateRecord) <= 208u);
static_assert(sizeof(gridlock::core::hpc::GompTaskRecord) <= 200u);
static_assert(sizeof(gridlock::core::hpc::OmpThreadInfo) <= 176u);
static_assert(sizeof(gridlock::core::hpc::OmpTaskInfo) <= 192u);
static_assert(sizeof(gridlock::core::hpc::OmpTaskDependency) <= 48u);
static_assert(sizeof(gridlock::core::hpc::OmpIcvEntry) <= 88u);
static_assert(sizeof(gridlock::core::hpc::OmpLockRecord) <= 128u);
static_assert(sizeof(gridlock::core::hpc::ThreadAffinityInfo) <= 136u);
static_assert(sizeof(gridlock::core::hpc::StructFieldLayout) <= 104u);
static_assert(sizeof(gridlock::core::hpc::DwarfInlineFrame) <= 72u);
static_assert(sizeof(gridlock::core::hpc::FortranArrayDescriptor) <= 72u);
static_assert(sizeof(gridlock::core::ElfSymbolInfo) <= 72u);
static_assert(sizeof(gridlock::VariableNode) <= 232u);
static_assert(sizeof(gridlock::RankState) <= 224u);
static_assert(sizeof(::ThreadEntry) <= 112u);
static_assert(sizeof(::ResolvedBreakpointInfo) <= 80u);
static_assert(sizeof(::IBackendCoordinator::BreakpointExtraOptions) <= 56u);
static_assert(sizeof(::IBackendCoordinator::BreakpointSpec) <= 168u);
static_assert(sizeof(gridlock::core::MpiQueueEntry) <= 256u);
static_assert(sizeof(gridlock::core::MpiOpenRequestEntry) <= 192u);
static_assert(sizeof(gridlock::core::MpiQueueDiagnostic) <= 112u);
static_assert(sizeof(gridlock::core::RankCollectiveState) <= 120u);
static_assert(sizeof(gridlock::core::CollectiveAlignmentGroup) <= 176u);
static_assert(sizeof(gridlock::core::DeadlockInfo) <= 88u);
static_assert(sizeof(gridlock::core::mpi::MpiCollectiveCallRecord) <= 192u);
static_assert(sizeof(gridlock::core::mpi::MpiLateRankInfo) <= 112u);
static_assert(sizeof(gridlock::core::mpi::MpiDatatypeInfo) <= 120u);
static_assert(sizeof(gridlock::core::CapstoneDecoder) == 16u);
static_assert(sizeof(gridlock::ui::GutterEventMarker) <= 136u);
static_assert(sizeof(gridlock::ui::SourceBreakpointVisualInfo) <= 88u);
static_assert(sizeof(gridlock::ui::PaletteItem::Category) == 1u);
static_assert(sizeof(gridlock::ui::PaletteItem) <= 168u);
static_assert(alignof(gridlock::core::mcp::McpPluginBridge) >= 64u);

#endif  // defined(__LP64__)

class TestStructLayouts : public QObject {
  Q_OBJECT

 private slots:
  void testLp64LayoutGuardsCompiled() {
    QCOMPARE(GRIDLOCK_PLUGIN_API_VERSION, 0x00020002u);
    QCOMPARE(GRIDLOCK_PMPI_SHM_VERSION, 5u);
    QCOMPARE(sizeof(gridlock::ui::editor::RankLocation), static_cast<size_t>(16u));
    QCOMPARE(sizeof(gridlock_draw_cmd_t), static_cast<size_t>(64u));
  }
};

QTEST_MAIN(TestStructLayouts)
#include "test_struct_layouts.moc"
