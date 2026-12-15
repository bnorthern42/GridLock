/**
 * @file test_plugin_abi.cpp
 * @brief Substantive ABI v2.0 layout, vtable handshake, and Milestone 1 subsystem contract tests.
 */

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include <QtTest/QtTest>

#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/hpc/pmpi/GridlockPmpiReplay.h"
#include "core/hpc/pmpi/GridlockPmpiShm.h"
#include "core/managers/ConfigManager.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/autocmds/AutocmdDispatcher.hpp"
#include "core/plugins/buffers/BufferExtensionStore.hpp"
#include "core/plugins/core_api/CoreApiSubSystem.hpp"
#include "core/plugins/debugger/DebuggerExtensionRegistry.hpp"
#include "core/plugins/debugger/TypeVisualizerBridge.hpp"
#include "core/plugins/extras/MarksAndRegistersStore.hpp"
#include "core/plugins/extras/PluginDiagnosticsStore.hpp"
#include "core/plugins/keymaps/CommandRegistry.hpp"
#include "core/plugins/keymaps/KeymapTrieEngine.hpp"
#include "core/plugins/ui_surfaces/DeclarativeUiRegistry.hpp"
#include "core/plugins/ui_surfaces/PluginPanelModel.hpp"
#include "gridlock/plugin_api.h"

namespace {

static_assert(GRIDLOCK_PLUGIN_ABI_MAJOR == 2u);
static_assert(GRIDLOCK_PLUGIN_ABI_MINOR == 0u);
static_assert(GRIDLOCK_PLUGIN_API_VERSION == 0x00020000u);

static_assert(std::is_standard_layout_v<gridlock_host_api_t>);
static_assert(std::is_standard_layout_v<gridlock_plugin_descriptor_t>);
static_assert(std::is_standard_layout_v<gridlock_core_api_t>);
static_assert(std::is_standard_layout_v<gridlock_buf_api_t>);
static_assert(std::is_standard_layout_v<gridlock_keymap_api_t>);
static_assert(std::is_standard_layout_v<gridlock_autocmd_api_t>);
static_assert(std::is_standard_layout_v<gridlock_dbg_api_t>);
static_assert(std::is_standard_layout_v<gridlock_ui_api_t>);
static_assert(std::is_standard_layout_v<gridlock_marks_regs_api_t>);
static_assert(std::is_standard_layout_v<gridlock_diag_api_t>);
static_assert(std::is_standard_layout_v<gridlock_mcp_api_t>);
static_assert(std::is_standard_layout_v<gridlock_mcp_tool_spec_t>);
static_assert(std::is_standard_layout_v<gridlock_mcp_resource_spec_t>);

static_assert(sizeof(gridlock_host_api_t::_reserved) == 12u * sizeof(void*));
static_assert(sizeof(gridlock_plugin_descriptor_t::_reserved) == 12u * sizeof(void*));
static_assert(sizeof(gridlock_core_api_t::_reserved) == 12u * sizeof(void*));
static_assert(sizeof(gridlock_buf_api_t::_reserved) == 12u * sizeof(void*));
static_assert(sizeof(gridlock_keymap_api_t::_reserved) == 12u * sizeof(void*));
static_assert(sizeof(gridlock_autocmd_api_t::_reserved) == 12u * sizeof(void*));
static_assert(sizeof(gridlock_dbg_api_t::_reserved) == 12u * sizeof(void*));
static_assert(sizeof(gridlock_ui_api_t::_reserved) == 12u * sizeof(void*));
static_assert(sizeof(gridlock_marks_regs_api_t::_reserved) == 12u * sizeof(void*));
static_assert(sizeof(gridlock_diag_api_t::_reserved) == 12u * sizeof(void*));
static_assert(sizeof(gridlock_mcp_api_t::_reserved) == 12u * sizeof(void*));
static_assert(sizeof(gridlock_mcp_tool_spec_t::_reserved) == 12u * sizeof(void*));
static_assert(sizeof(gridlock_mcp_resource_spec_t::_reserved) == 12u * sizeof(void*));

static_assert(offsetof(gridlock_host_api_t, api_version) == 0u);
static_assert(offsetof(gridlock_host_api_t, struct_size) == 4u);
static_assert(offsetof(gridlock_plugin_descriptor_t, api_version) == 0u);
static_assert(offsetof(gridlock_plugin_descriptor_t, struct_size) == 4u);

#if defined(__LP64__)
#define GRIDLOCK_ABI_CHECK(T, ExpectedSize)                                     \
  static_assert(std::is_standard_layout_v<T>, #T " must be standard-layout");   \
  static_assert(std::is_trivially_copyable_v<T>, #T " must be trivially copy"); \
  static_assert(sizeof(T) == (ExpectedSize), #T " LP64 sizeof mismatch")

// 10 vtables (root + 9 sub-tables)
GRIDLOCK_ABI_CHECK(gridlock_host_api_t, 184u);
GRIDLOCK_ABI_CHECK(gridlock_core_api_t, 168u);
GRIDLOCK_ABI_CHECK(gridlock_buf_api_t, 288u);
GRIDLOCK_ABI_CHECK(gridlock_keymap_api_t, 200u);
GRIDLOCK_ABI_CHECK(gridlock_autocmd_api_t, 128u);
GRIDLOCK_ABI_CHECK(gridlock_dbg_api_t, 272u);
GRIDLOCK_ABI_CHECK(gridlock_ui_api_t, 272u);
GRIDLOCK_ABI_CHECK(gridlock_marks_regs_api_t, 144u);
GRIDLOCK_ABI_CHECK(gridlock_diag_api_t, 120u);
GRIDLOCK_ABI_CHECK(gridlock_mcp_api_t, 152u);

// 36 C99 Plugin ABI descriptor & record structs
GRIDLOCK_ABI_CHECK(gridlock_plugin_descriptor_t, 192u);
GRIDLOCK_ABI_CHECK(gridlock_extmark_desc_t, 64u);
GRIDLOCK_ABI_CHECK(gridlock_inlay_hint_desc_t, 48u);
GRIDLOCK_ABI_CHECK(gridlock_virt_chunk_t, 16u);
GRIDLOCK_ABI_CHECK(gridlock_virt_line_t, 16u);
GRIDLOCK_ABI_CHECK(gridlock_command_desc_t, 48u);
GRIDLOCK_ABI_CHECK(gridlock_keymap_desc_t, 56u);
GRIDLOCK_ABI_CHECK(gridlock_autocmd_event_t, 88u);
GRIDLOCK_ABI_CHECK(gridlock_autocmd_desc_t, 48u);
GRIDLOCK_ABI_CHECK(GridLockStopInfo, 64u);
GRIDLOCK_ABI_CHECK(GridLockVariableContext, 80u);
GRIDLOCK_ABI_CHECK(GridLockTypeInfo, 288u);
GRIDLOCK_ABI_CHECK(GridLockContiguousRange, 424u);
GRIDLOCK_ABI_CHECK(gridlock_visualizer_input_t, 48u);
GRIDLOCK_ABI_CHECK(gridlock_visualizer_output_t, 32u);
GRIDLOCK_ABI_CHECK(gridlock_type_visualizer_desc_t, 40u);
GRIDLOCK_ABI_CHECK(gridlock_rank_badge_desc_t, 32u);
GRIDLOCK_ABI_CHECK(gridlock_mpi_collective_info_t, 468u);
GRIDLOCK_ABI_CHECK(gridlock_mpi_queue_record_t, 728u);
GRIDLOCK_ABI_CHECK(gridlock_event_point_record_t, 672u);
GRIDLOCK_ABI_CHECK(gridlock_event_point_create_desc_t, 56u);
GRIDLOCK_ABI_CHECK(gridlock_timepoint_rank_stat_t, 48u);
GRIDLOCK_ABI_CHECK(gridlock_timepoint_record_t, 3544u);
GRIDLOCK_ABI_CHECK(gridlock_point_f_t, 8u);
GRIDLOCK_ABI_CHECK(gridlock_draw_cmd_t, 64u);
GRIDLOCK_ABI_CHECK(GridLockCommandSpec, 56u);
GRIDLOCK_ABI_CHECK(GridLockSurfaceContext, 80u);
GRIDLOCK_ABI_CHECK(GridLockThemeInfo, 212u);
GRIDLOCK_ABI_CHECK(gridlock_panel_desc_t, 56u);
GRIDLOCK_ABI_CHECK(gridlock_panel_row_t, 56u);
GRIDLOCK_ABI_CHECK(gridlock_popup_desc_t, 48u);
GRIDLOCK_ABI_CHECK(gridlock_status_segment_desc_t, 64u);
GRIDLOCK_ABI_CHECK(gridlock_prompt_desc_t, 40u);
GRIDLOCK_ABI_CHECK(gridlock_mark_info_t, 536u);
GRIDLOCK_ABI_CHECK(gridlock_diagnostic_item_t, 40u);
GRIDLOCK_ABI_CHECK(gridlock_mcp_tool_spec_t, 128u);
GRIDLOCK_ABI_CHECK(gridlock_mcp_resource_spec_t, 136u);

// 10 PMPI Shared-Memory & Deterministic Replay wire structs
GRIDLOCK_ABI_CHECK(gridlock_pmpi_slot_t, 472u);
GRIDLOCK_ABI_CHECK(gridlock_pmpi_dtype_entry_t, 272u);
GRIDLOCK_ABI_CHECK(gridlock_pmpi_coll_entry_t, 456u);
GRIDLOCK_ABI_CHECK(gridlock_pmpi_comm_entry_t, 1152u);
GRIDLOCK_ABI_CHECK(gridlock_pmpi_win_entry_t, 136u);
GRIDLOCK_ABI_CHECK(gridlock_pmpi_rma_op_t, 384u);
GRIDLOCK_ABI_CHECK(gridlock_pmpi_persist_req_t, 368u);
GRIDLOCK_ABI_CHECK(gridlock_pmpi_rank_shm_t, 219712u);
GRIDLOCK_ABI_CHECK(gridlock_mpi_replay_header_t, 24u);
GRIDLOCK_ABI_CHECK(gridlock_mpi_replay_event_t, 32u);

// Key offset invariants for reordered ABI v2.0 structs & PMPI SHM v5
static_assert(offsetof(gridlock_draw_cmd_t, points) == 48u);
static_assert(offsetof(gridlock_mcp_tool_spec_t, read_only) == 4u);
static_assert(offsetof(gridlock_mcp_tool_spec_t, name) == 8u);
static_assert(offsetof(gridlock_mcp_api_t, is_enabled) == 8u);
static_assert(offsetof(gridlock_core_api_t, alloc_bytes) == 8u);
static_assert(offsetof(gridlock_pmpi_rank_shm_t, seq) == 64u);
static_assert(offsetof(gridlock_pmpi_rank_shm_t, in_finalize) == 128u);
static_assert(offsetof(gridlock_pmpi_rank_shm_t, entries) == 192u);
static_assert(offsetof(gridlock_inlay_hint_desc_t, line_one_based) == 8u);
static_assert(offsetof(gridlock_inlay_hint_desc_t, label_utf8) == 24u);
static_assert(offsetof(gridlock_panel_desc_t, fa_icon_code) == 4u);
static_assert(offsetof(gridlock_command_desc_t, fa_icon_code) == 4u);
static_assert(offsetof(gridlock_status_segment_desc_t, fa_icon_code) == 56u);
static_assert(offsetof(gridlock_autocmd_event_t, pane_id) == 80u);
#undef GRIDLOCK_ABI_CHECK
#endif

}  // namespace

class TestPluginAbi : public QObject {
  Q_OBJECT

 private slots:
  void testMarksRegistersAndNamespacedDiagnostics() {
    gridlock::core::plugins::PluginHostBridge bridge;
    gridlock::core::plugins::PluginBindingContext ctx;
    ctx.bridge = &bridge;
    ctx.numericPluginId = 31u;
    ctx.pluginId = QStringLiteral("org.gridlock.test.extras");
    const gridlock_host_api_t api = bridge.makeHostApi(&ctx);
    ctx.boundApi = &api;

    // 1. Named register 'a' set/get + buffer-too-small probe + missing register + blackhole '_'.
    const char* payload = "MPI_Allreduce(send, recv, n, MPI_DOUBLE, MPI_SUM, comm);";
    QCOMPARE(api.marks_regs->set_register(api.host_ctx, 'a', payload), GRIDLOCK_OK);
    char smallBuf[8]{};
    size_t reqLen = 0u;
    QCOMPARE(api.marks_regs->get_register(api.host_ctx, 'a', smallBuf, sizeof(smallBuf), &reqLen),
             GRIDLOCK_ERR_BUFFER_TOO_SMALL);
    QCOMPARE(reqLen, std::strlen(payload));
    char regBuf[128]{};
    size_t regLen = 0u;
    QCOMPARE(api.marks_regs->get_register(api.host_ctx, 'a', regBuf, sizeof(regBuf), &regLen), GRIDLOCK_OK);
    QCOMPARE(QString::fromUtf8(regBuf), QString::fromUtf8(payload));
    QCOMPARE(api.marks_regs->get_register(api.host_ctx, 'z', regBuf, sizeof(regBuf), &regLen),
             GRIDLOCK_ERR_NOT_FOUND);
    QCOMPARE(api.marks_regs->set_register(api.host_ctx, '_', "discarded"), GRIDLOCK_OK);
    QCOMPARE(api.marks_regs->get_register(api.host_ctx, '_', regBuf, sizeof(regBuf), &regLen), GRIDLOCK_OK);
    QCOMPARE(regLen, static_cast<size_t>(0u));

    // 2. Cross-file mark 'M' bound to an open buffer at line 12, col 4.
    const uint64_t fileBufId =
        bridge.bufferStore()->registerOrUpdateFileBuffer(QStringLiteral("/tmp/mpi_solver.cpp"),
                                                         QStringLiteral("line1\nline2\n"));
    QCOMPARE(api.marks_regs->set_mark(api.host_ctx, 'M', fileBufId, 12u, 4u), GRIDLOCK_OK);
    gridlock_mark_info_t minfo{};
    minfo.struct_size = sizeof(minfo);
    QCOMPARE(api.marks_regs->get_mark(api.host_ctx, 'M', &minfo), GRIDLOCK_OK);
    QCOMPARE(minfo.mark_char, 'M');
    QCOMPARE(minfo.buffer_id, fileBufId);
    QCOMPARE(minfo.line, 12u);
    QCOMPARE(minfo.col, 4u);
    QCOMPARE(QString::fromUtf8(minfo.file_or_uri_utf8), QStringLiteral("/tmp/mpi_solver.cpp"));

    // 3. Namespaced plugin diagnostics (ns1 vs ns2) + clear_diagnostics + unload purge.
    uint32_t ns1 = 0u, ns2 = 0u;
    QCOMPARE(api.buf->create_namespace(api.host_ctx, "mpi.lint", &ns1), GRIDLOCK_OK);
    QCOMPARE(api.buf->create_namespace(api.host_ctx, "omp.lint", &ns2), GRIDLOCK_OK);

    gridlock_diagnostic_item_t d1{};
    d1.struct_size = sizeof(d1);
    d1.line = 8u;
    d1.col = 2u;
    d1.end_col = 20u;
    d1.severity = GRIDLOCK_DIAG_WARNING;
    d1.code_utf8 = "MPI001";
    d1.message_utf8 = "Unmatched MPI_Isend without MPI_Wait";
    QCOMPARE(api.diag->set_diagnostics(api.host_ctx, fileBufId, ns1, &d1, 1u), GRIDLOCK_OK);

    gridlock_diagnostic_item_t d2{};
    d2.struct_size = sizeof(d2);
    d2.line = 10u;
    d2.col = 0u;
    d2.end_col = 12u;
    d2.severity = GRIDLOCK_DIAG_ERROR;
    d2.code_utf8 = "OMP002";
    d2.message_utf8 = "Race on shared loop variable";
    QCOMPARE(api.diag->set_diagnostics(api.host_ctx, fileBufId, ns2, &d2, 1u), GRIDLOCK_OK);

    QCOMPARE(bridge.diagnosticsStore()->diagnosticsForBuffer(fileBufId).size(), 2);
    QCOMPARE(api.diag->clear_diagnostics(api.host_ctx, fileBufId, ns1), GRIDLOCK_OK);
    const auto rem = bridge.diagnosticsStore()->diagnosticsForBuffer(fileBufId);
    QCOMPARE(rem.size(), 1);
    QCOMPARE(rem.first().code, QStringLiteral("OMP002"));

    // Unloading plugin purges remaining plugin-owned marks, registers, and diagnostics.
    bridge.notifyPluginUnloading(ctx.numericPluginId, ctx.pluginId);
    QVERIFY(bridge.diagnosticsStore()->diagnosticsForBuffer(fileBufId).isEmpty());
    QCOMPARE(api.marks_regs->get_mark(api.host_ctx, 'M', &minfo), GRIDLOCK_ERR_NOT_FOUND);
    QCOMPARE(api.marks_regs->get_register(api.host_ctx, 'a', regBuf, sizeof(regBuf), &regLen),
             GRIDLOCK_ERR_NOT_FOUND);
  }

  void testDeclarativeUiPanelsPopupsStatusSegmentsAndPromptInput() {
    gridlock::core::plugins::PluginHostBridge bridge;
    gridlock::core::plugins::PluginBindingContext ctx;
    ctx.bridge = &bridge;
    ctx.numericPluginId = 21u;
    ctx.pluginId = QStringLiteral("org.gridlock.test.ui");
    const gridlock_host_api_t api = bridge.makeHostApi(&ctx);
    ctx.boundApi = &api;

    // 1. Table panel with 2 structured rows backed by QAbstractItemModel (PluginPanelModel).
    const char* cols[3] = {"Rank", "Collective", "Status"};
    gridlock_panel_desc_t pdesc{};
    pdesc.struct_size = sizeof(pdesc);
    pdesc.panel_key_utf8 = "mpi.collective_audit";
    pdesc.title_utf8 = "MPI Collective Audit";
    pdesc.kind = GRIDLOCK_PANEL_TABLE;
    pdesc.dock_area = GRIDLOCK_PANEL_DOCK_BOTTOM;
    pdesc.column_headers_utf8 = cols;
    pdesc.column_count = 3u;
    gridlock_panel_id_t panelId = GRIDLOCK_INVALID_PANEL_ID;
    QCOMPARE(api.ui->create_panel(api.host_ctx, &pdesc, &panelId), GRIDLOCK_OK);
    QVERIFY(panelId != GRIDLOCK_INVALID_PANEL_ID);

    const char* r0[3] = {"0", "MPI_Allreduce", "OK"};
    const char* r1[3] = {"1", "MPI_Allreduce", "STALLED"};
    gridlock_panel_row_t rows[2]{};
    rows[0].struct_size = sizeof(gridlock_panel_row_t);
    rows[0].row_id_utf8 = "r0";
    rows[0].cells_utf8 = r0;
    rows[0].cell_count = 3u;
    rows[0].color_token_utf8 = "success";
    rows[1].struct_size = sizeof(gridlock_panel_row_t);
    rows[1].row_id_utf8 = "r1";
    rows[1].cells_utf8 = r1;
    rows[1].cell_count = 3u;
    rows[1].color_token_utf8 = "warning";
    QCOMPARE(api.ui->update_panel_rows(api.host_ctx, panelId, rows, 2u), GRIDLOCK_OK);

    auto* model = bridge.uiRegistry()->panelModel(panelId);
    QVERIFY(model != nullptr);
    QCOMPARE(model->rowCount(), 2);
    QCOMPARE(model->columnCount(), 3);
    QCOMPARE(model->headerData(1, Qt::Horizontal, Qt::DisplayRole).toString(), QStringLiteral("Collective"));
    QCOMPARE(model->data(model->index(1, 2), Qt::DisplayRole).toString(), QStringLiteral("STALLED"));

    // 2. Tree panel with parent -> child hierarchy.
    gridlock_panel_desc_t tdesc{};
    tdesc.struct_size = sizeof(tdesc);
    tdesc.panel_key_utf8 = "mpi.comm_tree";
    tdesc.title_utf8 = "Communicators";
    tdesc.kind = GRIDLOCK_PANEL_TREE;
    tdesc.dock_area = GRIDLOCK_PANEL_DOCK_RIGHT;
    const char* tcols[2] = {"Comm", "Ranks"};
    tdesc.column_headers_utf8 = tcols;
    tdesc.column_count = 2u;
    gridlock_panel_id_t treeId = GRIDLOCK_INVALID_PANEL_ID;
    QCOMPARE(api.ui->create_panel(api.host_ctx, &tdesc, &treeId), GRIDLOCK_OK);
    const char* pCells[2] = {"MPI_COMM_WORLD", "4"};
    const char* cCells[2] = {"SubComm_0", "2"};
    gridlock_panel_row_t trows[2]{};
    trows[0].struct_size = sizeof(gridlock_panel_row_t);
    trows[0].row_id_utf8 = "world";
    trows[0].cells_utf8 = pCells;
    trows[0].cell_count = 2u;
    trows[1].struct_size = sizeof(gridlock_panel_row_t);
    trows[1].row_id_utf8 = "sub0";
    trows[1].parent_row_id_utf8 = "world";
    trows[1].cells_utf8 = cCells;
    trows[1].cell_count = 2u;
    QCOMPARE(api.ui->update_panel_rows(api.host_ctx, treeId, trows, 2u), GRIDLOCK_OK);
    auto* treeModel = bridge.uiRegistry()->panelModel(treeId);
    QVERIFY(treeModel != nullptr);
    QCOMPARE(treeModel->rowCount(), 1);
    const QModelIndex rootIdx = treeModel->index(0, 0);
    QCOMPARE(treeModel->rowCount(rootIdx), 1);
    QCOMPARE(treeModel->data(treeModel->index(0, 0, rootIdx), Qt::DisplayRole).toString(), QStringLiteral("SubComm_0"));

    // 3. Status segment, floating popup, and non-blocking prompt_input callback.
    gridlock_status_segment_desc_t seg{};
    seg.struct_size = sizeof(seg);
    seg.segment_id_utf8 = "mpi.audit";
    seg.text_utf8 = "2 collectives";
    seg.color_token_utf8 = "warning";
    QCOMPARE(api.ui->set_status_segment(api.host_ctx, &seg), GRIDLOCK_OK);
    const auto segOpt = bridge.uiRegistry()->statusSegment(QStringLiteral("mpi.audit"));
    QVERIFY(segOpt.has_value());
    QCOMPARE(segOpt->text, QStringLiteral("2 collectives"));

    gridlock_popup_desc_t pop{};
    pop.struct_size = sizeof(pop);
    pop.title_utf8 = "Popup";
    pop.body_utf8 = "Details";
    pop.anchor_buffer_id = 1u;
    pop.anchor_line = 2u;
    pop.width_px = 220u;
    pop.height_px = 80u;
    pop.border = true;
    gridlock_popup_id_t popId = GRIDLOCK_INVALID_POPUP_ID;
    QCOMPARE(api.ui->open_popup(api.host_ctx, &pop, &popId), GRIDLOCK_OK);
    QVERIFY(bridge.uiRegistry()->popupSpec(popId).has_value());

    struct PromptCapture {
      bool called = false;
      bool accepted = false;
      QString val;
    } pcap;
    uint64_t capturedPromptId = 0u;
    QObject::connect(bridge.uiRegistry(), &gridlock::core::plugins::DeclarativeUiRegistry::promptRequested,
                     &bridge, [&](uint64_t pid, const QString&, const QString&, const QString&, const QString&) {
                       capturedPromptId = pid;
                     });
    gridlock_prompt_desc_t pr{};
    pr.struct_size = sizeof(pr);
    pr.title_utf8 = "Filter";
    pr.label_utf8 = "Rank expression:";
    pr.default_value_utf8 = "rank == 1";
    QCOMPARE(api.ui->prompt_input(
                 api.host_ctx, &pr,
                 +[](void* ud, bool acc, const char* v) {
                   auto* c = static_cast<PromptCapture*>(ud);
                   c->called = true;
                   c->accepted = acc;
                   c->val = QString::fromUtf8(v ? v : "");
                 },
                 &pcap),
             GRIDLOCK_OK);
    QVERIFY(capturedPromptId != 0u);
    bridge.uiRegistry()->completePrompt(capturedPromptId, true, QStringLiteral("rank == 2"));
    QVERIFY(pcap.called && pcap.accepted);
    QCOMPARE(pcap.val, QStringLiteral("rank == 2"));

    // 4. Plugin unload sweeps all panels, popups, and status segments cleanly.
    bridge.notifyPluginUnloading(21u, ctx.pluginId);
    QVERIFY(bridge.uiRegistry()->panelModel(panelId) == nullptr);
    QVERIFY(bridge.uiRegistry()->panelModel(treeId) == nullptr);
    QVERIFY(!bridge.uiRegistry()->popupSpec(popId).has_value());
    QVERIFY(!bridge.uiRegistry()->statusSegment(QStringLiteral("mpi.audit")).has_value());
  }

  void testDebuggerSubsystemVisualizersBadgesMiAsyncAndAutocmds() {
    gridlock::GdbRankCoordinator coord;
    coord.initializeMockSession(4, false);
    coord.processGdbOutput(2, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",fullname=\"solver.cpp\",line=\"12\"}\n"));
    gridlock::core::plugins::PluginHostBridge bridge(&coord);
    bridge.setActiveRank(2);

    gridlock::core::plugins::PluginBindingContext ctx;
    ctx.bridge = &bridge;
    ctx.numericPluginId = 14u;
    ctx.pluginId = QStringLiteral("org.gridlock.test.dbg");
    const gridlock_host_api_t api = bridge.makeHostApi(&ctx);
    ctx.boundApi = &api;

    int32_t activeRk = -1, rkCount = -1;
    QCOMPARE(api.dbg->active_rank(api.host_ctx, &activeRk), GRIDLOCK_OK);
    QCOMPARE(activeRk, 2);
    QCOMPARE(api.dbg->rank_count(api.host_ctx, &rkCount), GRIDLOCK_OK);
    QCOMPARE(rkCount, 4);

    char stBuf[64] = {};
    size_t stLen = 0u;
    QCOMPARE(api.dbg->rank_state(api.host_ctx, 2, stBuf, sizeof(stBuf), &stLen), GRIDLOCK_OK);
    QCOMPARE(QString::fromUtf8(stBuf), QStringLiteral("stopped"));

    // Register type visualizer for mfem::SparseMatrix -> summary "nnz=42, rows=6" + 2 children.
    gridlock_type_visualizer_desc_t vis{};
    vis.struct_size = sizeof(vis);
    vis.visualizer_id_utf8 = "mfem.sparse";
    vis.type_regex_utf8 = "mfem::SparseMatrix";
    vis.priority = 10;
    vis.format_fn = +[](void*, const gridlock_host_api_t*, const gridlock_visualizer_input_t*,
                        gridlock_visualizer_output_t* out) -> GridLockStatus {
      out->set_summary(out->writer_ctx, "nnz=42, rows=6");
      out->add_child(out->writer_ctx, "nnz", "42", "int");
      out->add_child(out->writer_ctx, "rows", "6", "int");
      return GRIDLOCK_OK;
    };
    QCOMPARE(api.dbg->register_type_visualizer(api.host_ctx, &vis), GRIDLOCK_OK);
    const auto formatted = bridge.typeVisualizerBridge()->evaluate(
        0, QStringLiteral("A"), QStringLiteral("A"), QStringLiteral("mfem::SparseMatrix"), QStringLiteral("{...}"));
    QVERIFY(formatted.matched);
    QCOMPARE(formatted.summary, QStringLiteral("nnz=42, rows=6"));
    QCOMPARE(formatted.children.size(), 2);
    QCOMPARE(formatted.children.at(0).name, QStringLiteral("nnz"));
    QCOMPARE(formatted.children.at(0).value, QStringLiteral("42"));
    QCOMPARE(formatted.children.at(1).name, QStringLiteral("rows"));
    QCOMPARE(formatted.children.at(1).value, QStringLiteral("6"));

    // Rank 2 custom badge override ("SKEW", warning severity).
    gridlock_rank_badge_desc_t badge{};
    badge.struct_size = sizeof(badge);
    badge.rank = 2;
    badge.badge_text_utf8 = "SKEW";
    badge.tooltip_utf8 = "Rank 2 imbalance";
    badge.severity = GRIDLOCK_BADGE_WARNING;
    QCOMPARE(api.dbg->set_rank_badge(api.host_ctx, &badge), GRIDLOCK_OK);
    const auto optBadge = bridge.debuggerRegistry()->rankBadgeForRank(2);
    QVERIFY(optBadge.has_value());
    QCOMPARE(optBadge->badgeText, QStringLiteral("SKEW"));
    QCOMPARE(optBadge->severity, static_cast<GridLockBadgeSeverity>(GRIDLOCK_BADGE_WARNING));

    // Async MI command marshaled onto GUI thread via QMetaObject::invokeMethod.
    struct MiCapture {
      bool invoked = false;
      int32_t rank = -1;
      GridLockStatus status = GRIDLOCK_ERR_TIMEOUT;
      QString payload;
    } miCap;
    QCOMPARE(api.dbg->send_mi_async(
                 api.host_ctx, 2, "-data-evaluate-expression rank",
                 +[](void* ud, int32_t rk, GridLockStatus st, const char* pl) {
                   auto* c = static_cast<MiCapture*>(ud);
                   c->invoked = true;
                   c->rank = rk;
                   c->status = st;
                   c->payload = QString::fromUtf8(pl ? pl : "");
                 },
                 &miCap),
             GRIDLOCK_OK);
    QString sentCmd;
    QObject::connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb, &coord,
                     [&](int, const QString& cmd) { sentCmd = cmd; });
    QCoreApplication::processEvents();
    QVERIFY2(!sentCmd.isEmpty(), "send_mi_async must dispatch tokenized MI command via GUI thread");
    const QString tokPrefix = sentCmd.section(QLatin1Char('-'), 0, 0);
    emit coord.gdbOutputReceived(2, tokPrefix + QStringLiteral("^done,value=\"2\""));
    QTRY_VERIFY_WITH_TIMEOUT(miCap.invoked, 1000);
    QCOMPARE(miCap.rank, 2);
    QCOMPARE(miCap.status, GRIDLOCK_OK);
    QVERIFY(miCap.payload.contains(QStringLiteral("value=\"2\"")));

    // Debugger autocmds: vetoable DebugLaunchPre + DebugSessionStart + RankStopped + BreakpointHit + FinalizeDetected.
    struct DbgEvents {
      int32_t stoppedRank = -1;
      int32_t bpHitRank = -1;
      int32_t finalizeRank = -1;
      int32_t sessionRanks = 0;
    } evState;
    uint64_t hid = 0u;
    gridlock_autocmd_desc_t launchPre{};
    launchPre.struct_size = sizeof(gridlock_autocmd_desc_t);
    launchPre.event_kind = GRIDLOCK_AUTOCMD_DEBUG_LAUNCH_PRE;
    launchPre.priority = 10;
    launchPre.pattern_utf8 = "*veto_launch*";
    launchPre.group_utf8 = "dbg";
    launchPre.callback = +[](void*, const gridlock_autocmd_event_t* e) -> GridLockStatus {
      if (e->veto) *e->veto = true;
      return GRIDLOCK_OK;
    };
    gridlock_autocmd_desc_t sessStart{};
    sessStart.struct_size = sizeof(gridlock_autocmd_desc_t);
    sessStart.event_kind = GRIDLOCK_AUTOCMD_DEBUG_SESSION_START;
    sessStart.priority = 10;
    sessStart.pattern_utf8 = "*";
    sessStart.group_utf8 = "dbg";
    sessStart.callback = +[](void* p, const gridlock_autocmd_event_t* e) -> GridLockStatus {
      static_cast<DbgEvents*>(p)->sessionRanks = e->rank_count;
      return GRIDLOCK_OK;
    };
    sessStart.plugin_ctx = &evState;
    gridlock_autocmd_desc_t rkStop{};
    rkStop.struct_size = sizeof(gridlock_autocmd_desc_t);
    rkStop.event_kind = GRIDLOCK_AUTOCMD_RANK_STOPPED;
    rkStop.priority = 10;
    rkStop.pattern_utf8 = "*";
    rkStop.group_utf8 = "dbg";
    rkStop.callback = +[](void* p, const gridlock_autocmd_event_t* e) -> GridLockStatus {
      static_cast<DbgEvents*>(p)->stoppedRank = e->rank_id;
      return GRIDLOCK_OK;
    };
    rkStop.plugin_ctx = &evState;
    gridlock_autocmd_desc_t bpHit{};
    bpHit.struct_size = sizeof(gridlock_autocmd_desc_t);
    bpHit.event_kind = GRIDLOCK_AUTOCMD_BREAKPOINT_HIT;
    bpHit.priority = 10;
    bpHit.pattern_utf8 = "*";
    bpHit.group_utf8 = "dbg";
    bpHit.callback = +[](void* p, const gridlock_autocmd_event_t* e) -> GridLockStatus {
      static_cast<DbgEvents*>(p)->bpHitRank = e->rank_id;
      return GRIDLOCK_OK;
    };
    bpHit.plugin_ctx = &evState;
    gridlock_autocmd_desc_t finDet{};
    finDet.struct_size = sizeof(gridlock_autocmd_desc_t);
    finDet.event_kind = GRIDLOCK_AUTOCMD_FINALIZE_DETECTED;
    finDet.priority = 10;
    finDet.pattern_utf8 = "*";
    finDet.group_utf8 = "dbg";
    finDet.callback = +[](void* p, const gridlock_autocmd_event_t* e) -> GridLockStatus {
      static_cast<DbgEvents*>(p)->finalizeRank = e->rank_id;
      return GRIDLOCK_OK;
    };
    finDet.plugin_ctx = &evState;
    QCOMPARE(api.autocmd->subscribe(api.host_ctx, &launchPre, &hid), GRIDLOCK_OK);
    QCOMPARE(api.autocmd->subscribe(api.host_ctx, &sessStart, &hid), GRIDLOCK_OK);
    QCOMPARE(api.autocmd->subscribe(api.host_ctx, &rkStop, &hid), GRIDLOCK_OK);
    QCOMPARE(api.autocmd->subscribe(api.host_ctx, &bpHit, &hid), GRIDLOCK_OK);
    QCOMPARE(api.autocmd->subscribe(api.host_ctx, &finDet, &hid), GRIDLOCK_OK);

    QVERIFY(bridge.autocmdDispatcher()->dispatchDebugLaunchPre(QStringLiteral("/tmp/veto_launch_bin"), 4));
    QVERIFY(!bridge.autocmdDispatcher()->dispatchDebugLaunchPre(QStringLiteral("/tmp/normal_bin"), 4));
    bridge.autocmdDispatcher()->dispatchDebugSessionStart(QStringLiteral("/tmp/normal_bin"), 4);
    bridge.autocmdDispatcher()->dispatchRankStopped(2, QStringLiteral("solver.cpp"), 42u, QStringLiteral("breakpoint-hit"));
    bridge.autocmdDispatcher()->dispatchFinalizeDetected(3, QStringLiteral("solver.cpp"), 88u, QStringLiteral("MPI_Finalize"));
    QCOMPARE(evState.sessionRanks, 4);
    QCOMPARE(evState.stoppedRank, 2);
    QCOMPARE(evState.bpHitRank, 2);
    QCOMPARE(evState.finalizeRank, 3);

    // Unloading plugin 14 purges type visualizers, rank badges, and autocmds cleanly.
    bridge.notifyPluginUnloading(14u, ctx.pluginId);
    QVERIFY(!bridge.typeVisualizerBridge()->evaluate(
                0, QStringLiteral("A"), QStringLiteral("A"), QStringLiteral("mfem::SparseMatrix"), QStringLiteral("{...}")).matched);
    QVERIFY(!bridge.debuggerRegistry()->rankBadgeForRank(2).has_value());
    QVERIFY(!bridge.autocmdDispatcher()->dispatchDebugLaunchPre(QStringLiteral("/tmp/veto_launch_bin"), 4));
  }

  void testVirtualBufferSliceExtmarksAndNamespaceClear() {
    gridlock::core::plugins::PluginHostBridge bridge;
    gridlock::core::plugins::PluginBindingContext ctx;
    ctx.bridge = &bridge;
    ctx.numericPluginId = 7u;
    ctx.pluginId = QStringLiteral("org.gridlock.test.buf");
    const gridlock_host_api_t api = bridge.makeHostApi(&ctx);

    gridlock_buf_id_t bufId = GRIDLOCK_INVALID_BUF_ID;
    QCOMPARE(api.buf->open_virtual(api.host_ctx, "gridlock://mpi-status", "MPI Status",
                                   GRIDLOCK_BUF_FLAG_READONLY | GRIDLOCK_BUF_FLAG_SCRATCH, &bufId),
             GRIDLOCK_OK);
    QVERIFY(bufId != GRIDLOCK_INVALID_BUF_ID);

    const char* rows[3] = {"header", "rank 0: ok", "rank 1: stalled"};
    QCOMPARE(api.buf->set_lines(api.host_ctx, bufId, 0, -1, rows, 3u), GRIDLOCK_OK);

    uint32_t lineCount = 0u;
    QCOMPARE(api.buf->get_line_count(api.host_ctx, bufId, &lineCount), GRIDLOCK_OK);
    QCOMPARE(lineCount, 3u);

    char tiny[4] = {};
    size_t needed = 0u;
    QCOMPARE(api.buf->get_lines(api.host_ctx, bufId, 1, 3, tiny, sizeof(tiny), &needed),
             GRIDLOCK_ERR_BUFFER_TOO_SMALL);
    QVERIFY(needed > sizeof(tiny));

    QByteArray sliceBuf(static_cast<qsizetype>(needed + 1u), '\0');
    size_t written = 0u;
    QCOMPARE(api.buf->get_lines(api.host_ctx, bufId, 1, 3, sliceBuf.data(),
                                static_cast<size_t>(sliceBuf.size()), &written),
             GRIDLOCK_OK);
    QCOMPARE(QString::fromUtf8(sliceBuf.constData()), QStringLiteral("rank 0: ok\nrank 1: stalled"));

    QCOMPARE(api.buf->set_cursor(api.host_ctx, bufId, 3u, 8u), GRIDLOCK_OK);
    uint32_t curLine = 0u, curCol = 0u;
    QCOMPARE(api.buf->get_cursor(api.host_ctx, bufId, &curLine, &curCol), GRIDLOCK_OK);
    QCOMPARE(curLine, 3u);
    QCOMPARE(curCol, 8u);

    QCOMPARE(api.buf->set_selection(api.host_ctx, bufId, 2u, 0u, 2u, 6u), GRIDLOCK_OK);
    uint32_t sl = 0u, sc = 0u, el = 0u, ec = 0u;
    char selText[32] = {};
    size_t selLen = 0u;
    QCOMPARE(api.buf->get_selection(api.host_ctx, bufId, &sl, &sc, &el, &ec, selText, sizeof(selText), &selLen),
             GRIDLOCK_OK);
    QCOMPARE(QString::fromUtf8(selText), QStringLiteral("rank 0"));

    uint32_t nsId = 0u, extId = 0u;
    QCOMPARE(api.buf->create_namespace(api.host_ctx, "mpi.signs", &nsId), GRIDLOCK_OK);
    gridlock_extmark_desc_t ext{};
    ext.struct_size = sizeof(ext);
    ext.line = 3u;
    ext.sign_text_utf8 = ">>";
    ext.sign_hl_token_utf8 = "error";
    ext.virt_text_utf8 = "DEADLOCK";
    ext.virt_text_hl_token_utf8 = "error";
    ext.line_hl_token_utf8 = "error";
    QCOMPARE(api.buf->set_extmark(api.host_ctx, bufId, nsId, &ext, &extId), GRIDLOCK_OK);
    QCOMPARE(bridge.bufferStore()->extmarksInRange(bufId, 1u, 3u).size(), 1);

    QCOMPARE(api.buf->clear_namespace(api.host_ctx, bufId, nsId), GRIDLOCK_OK);
    QVERIFY(bridge.bufferStore()->extmarksInRange(bufId, 1u, 3u).isEmpty());
  }

  void testKeymapTrieChordsModesAndVetoableAutocmdPriority() {
    gridlock::core::plugins::PluginHostBridge bridge;
    gridlock::core::plugins::PluginBindingContext ctx;
    ctx.bridge = &bridge;
    ctx.numericPluginId = 9u;
    ctx.pluginId = QStringLiteral("org.gridlock.test.km_ac");
    const gridlock_host_api_t api = bridge.makeHostApi(&ctx);

    QStringList firedArgs;
    auto cmdCb = +[](void* pctx, const char*, const char* args) -> GridLockStatus {
      static_cast<QStringList*>(pctx)->append(QString::fromUtf8(args ? args : ""));
      return GRIDLOCK_OK;
    };
    gridlock_command_desc_t cmd{};
    cmd.struct_size = sizeof(cmd);
    cmd.command_id_utf8 = "mpi.inspect_ring";
    cmd.title_utf8 = "MPI: Inspect Ring";
    cmd.callback = cmdCb;
    cmd.plugin_ctx = &firedArgs;
    QCOMPARE(api.keymap->register_command(api.host_ctx, &cmd), GRIDLOCK_OK);

    gridlock_keymap_desc_t emacsKm{};
    emacsKm.struct_size = sizeof(gridlock_keymap_desc_t);
    emacsKm.mode = GRIDLOCK_KEYMAP_MODE_GLOBAL;
    emacsKm.lhs_utf8 = "C-c m r";
    emacsKm.command_id_utf8 = "mpi.inspect_ring";
    emacsKm.args_utf8 = "from_emacs";
    emacsKm.desc_utf8 = "Emacs";
    emacsKm.silent = true;
    gridlock_keymap_desc_t vimKm{};
    vimKm.struct_size = sizeof(gridlock_keymap_desc_t);
    vimKm.mode = GRIDLOCK_KEYMAP_MODE_NORMAL;
    vimKm.lhs_utf8 = "<leader>mr";
    vimKm.command_id_utf8 = "mpi.inspect_ring";
    vimKm.args_utf8 = "from_vim";
    vimKm.desc_utf8 = "Vim";
    vimKm.silent = true;
    QCOMPARE(api.keymap->set_keymap(api.host_ctx, &emacsKm), GRIDLOCK_OK);
    QCOMPARE(api.keymap->set_keymap(api.host_ctx, &vimKm), GRIDLOCK_OK);

    // Partial prefix must wait (PendingPrefix) without firing prematurely.
    auto* trie = bridge.keymapEngine();
    QCOMPARE(trie->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_INSERT, 0u, QStringLiteral("C-c")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::PendingPrefix);
    QCOMPARE(trie->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_INSERT, 0u, QStringLiteral("m")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::PendingPrefix);
    QVERIFY(firedArgs.isEmpty());
    const auto m1 = trie->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_INSERT, 0u, QStringLiteral("r"));
    QCOMPARE(m1.disposition, gridlock::core::plugins::KeyMatchDisposition::Matched);
    QCOMPARE(firedArgs, QStringList{QStringLiteral("from_emacs")});

    // <leader>mr must NOT match in Insert mode, and MUST match in Normal mode.
    QCOMPARE(trie->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_INSERT, 0u, QStringLiteral("<Space>")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::NoMatch);
    QCOMPARE(trie->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_NORMAL, 0u, QStringLiteral("<Space>")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::PendingPrefix);
    QCOMPARE(trie->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_NORMAL, 0u, QStringLiteral("m")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::PendingPrefix);
    QCOMPARE(trie->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_NORMAL, 0u, QStringLiteral("r")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::Matched);
    QCOMPARE(firedArgs, (QStringList{QStringLiteral("from_emacs"), QStringLiteral("from_vim")}));

    // Ordered & vetoable BufWritePre hooks (priority 10 runs before 50 and sets *veto = true).
    struct OrderState {
      QVector<int> priorities;
      bool p50SawVeto = false;
    } ord;
    gridlock_autocmd_desc_t h50{};
    h50.struct_size = sizeof(gridlock_autocmd_desc_t);
    h50.event_kind = GRIDLOCK_AUTOCMD_BUF_WRITE_PRE;
    h50.priority = 50;
    h50.pattern_utf8 = "*.cpp";
    h50.group_utf8 = "g";
    h50.callback = +[](void* p, const gridlock_autocmd_event_t* ev) -> GridLockStatus {
      auto* o = static_cast<OrderState*>(p);
      o->priorities.append(50);
      o->p50SawVeto = (ev->veto != nullptr && *ev->veto);
      return GRIDLOCK_OK;
    };
    h50.plugin_ctx = &ord;
    gridlock_autocmd_desc_t h10{};
    h10.struct_size = sizeof(gridlock_autocmd_desc_t);
    h10.event_kind = GRIDLOCK_AUTOCMD_BUF_WRITE_PRE;
    h10.priority = 10;
    h10.pattern_utf8 = "*.cpp";
    h10.group_utf8 = "g";
    h10.callback = +[](void* p, const gridlock_autocmd_event_t* ev) -> GridLockStatus {
      static_cast<OrderState*>(p)->priorities.append(10);
      if (ev->veto) *ev->veto = true;
      return GRIDLOCK_OK;
    };
    h10.plugin_ctx = &ord;
    uint64_t id1 = 0u, id2 = 0u;
    QCOMPARE(api.autocmd->subscribe(api.host_ctx, &h50, &id1), GRIDLOCK_OK);
    QCOMPARE(api.autocmd->subscribe(api.host_ctx, &h10, &id2), GRIDLOCK_OK);

    const bool vetoed = bridge.autocmdDispatcher()->dispatchBufferEvent(
        GRIDLOCK_AUTOCMD_BUF_WRITE_PRE, 1u, QStringLiteral("/ws/solver.cpp"), 1u, 0u, true);
    QVERIFY(vetoed);
    QCOMPARE(ord.priorities, (QVector<int>{10, 50}));
    QVERIFY(ord.p50SawVeto);

    // Subsystem unload sweep purges all state owned by plugin 9.
    bridge.notifyPluginUnloading(9u, ctx.pluginId);
    QVERIFY(bridge.commandRegistry()->commands().isEmpty());
    QVERIFY(!bridge.autocmdDispatcher()->dispatchBufferEvent(
        GRIDLOCK_AUTOCMD_BUF_WRITE_PRE, 1u, QStringLiteral("/ws/solver.cpp"), 1u, 0u, true));
  }

  void testCanvasPanelVectorHeatmapRgbaAndClick() {
    gridlock::core::plugins::PluginHostBridge bridge;
    gridlock::core::plugins::PluginBindingContext ctx;
    ctx.bridge = &bridge;
    ctx.numericPluginId = 14u;
    ctx.pluginId = QStringLiteral("org.test.canvas_abi");
    ctx.workspaceTrusted = true;
    const gridlock_host_api_t api = bridge.makeHostApi(&ctx);
    ctx.boundApi = &api;

    QVERIFY(api.ui != nullptr);
    QVERIFY2(api.ui->canvas_submit_commands != nullptr, "canvas_submit_commands must be populated");
    QVERIFY2(api.ui->canvas_blit_scalar_grid != nullptr, "canvas_blit_scalar_grid must be populated");
    QVERIFY2(api.ui->canvas_blit_rgba != nullptr, "canvas_blit_rgba must be populated");
    QVERIFY2(api.ui->canvas_set_click_handler != nullptr, "canvas_set_click_handler must be populated");

    gridlock_panel_desc_t desc{};
    desc.struct_size = static_cast<uint32_t>(sizeof(desc));
    desc.panel_key_utf8 = "abi.canvas";
    desc.title_utf8 = "ABI Canvas";
    desc.kind = GRIDLOCK_PANEL_CANVAS;
    desc.dock_area = GRIDLOCK_PANEL_DOCK_POPUP;
    gridlock_panel_id_t pid = GRIDLOCK_INVALID_PANEL_ID;
    QCOMPARE(api.ui->create_panel(api.host_ctx, &desc, &pid), GRIDLOCK_OK);
    QVERIFY(pid != GRIDLOCK_INVALID_PANEL_ID);

    gridlock_point_f_t pts[4]{{0.f, 0.f}, {1.f, 2.f}, {2.f, 1.f}, {3.f, 3.f}};
    gridlock_draw_cmd_t cmds[2]{};
    cmds[0].struct_size = static_cast<uint32_t>(sizeof(gridlock_draw_cmd_t));
    cmds[0].op = GRIDLOCK_DRAW_CLEAR;
    cmds[0].rgba_fill = 0x101216FFu;
    cmds[1].struct_size = static_cast<uint32_t>(sizeof(gridlock_draw_cmd_t));
    cmds[1].op = GRIDLOCK_DRAW_POLYLINE;
    cmds[1].rgba_stroke = 0x38BDF8FFu;
    cmds[1].stroke_width = 2.0f;
    cmds[1].points = pts;
    cmds[1].point_count = 4u;
    QCOMPARE(api.ui->canvas_submit_commands(api.host_ctx, pid, cmds, 2u), GRIDLOCK_OK);

    const float grid[4] = {0.0f, 0.33f, 0.66f, 1.0f};
    QCOMPARE(api.ui->canvas_blit_scalar_grid(api.host_ctx, pid, grid, 2u, 2u, 0.0f, 1.0f, GRIDLOCK_CMAP_VIRIDIS),
             GRIDLOCK_OK);

    const uint8_t rgba[16] = {
        255, 0, 0, 255,   0, 255, 0, 255,
        0, 0, 255, 255,   255, 255, 0, 255};
    QCOMPARE(api.ui->canvas_blit_rgba(api.host_ctx, pid, rgba, 2u, 2u), GRIDLOCK_OK);

    int clicks = 0;
    auto cb = +[](void* ud, gridlock_panel_id_t, float, float, int32_t, int32_t, int32_t) noexcept {
      ++(*static_cast<int*>(ud));
    };
    QCOMPARE(api.ui->canvas_set_click_handler(api.host_ctx, pid, cb, &clicks), GRIDLOCK_OK);

    bridge.notifyPluginUnloading(14u, ctx.pluginId);
    QVERIFY(!bridge.uiRegistry()->panelInfo(pid).has_value());
  }

  void testWorkspaceTrustDefaultsFalseWhenNoInitLua() {
    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());
    auto restoreWs = qScopeGuard([&]() { gridlock::core::ConfigManager::instance().setWorkspace(prevWs); });

    gridlock::core::plugins::PluginHostBridge bridge;
    gridlock::core::plugins::PluginBindingContext ctx;
    ctx.bridge = &bridge;
    ctx.pluginId = QStringLiteral("trust.probe");
    ctx.numericPluginId = 99u;
    ctx.workspaceTrusted = true;
    const gridlock_host_api_t api = bridge.makeHostApi(&ctx);
    ctx.boundApi = &api;

    bool trusted = true;
    QCOMPARE(api.core->is_workspace_trusted(api.host_ctx, &trusted), GRIDLOCK_OK);
    QVERIFY(!trusted);
  }

  void testMcpPluginAbiVtableAndReservedSlots() {
    gridlock::core::plugins::PluginHostBridge bridge;
    gridlock::core::plugins::PluginBindingContext ctx;
    ctx.bridge = &bridge;
    ctx.numericPluginId = 42u;
    ctx.pluginId = QStringLiteral("c99.abi_mcp_probe");
    const gridlock_host_api_t api = bridge.makeHostApi(&ctx);
    ctx.boundApi = &api;

    static_assert(GRIDLOCK_PLUGIN_API_VERSION == 0x00020000u,
                  "C99 Plugin ABI version must stay at v2.0 (0x00020000u)");
    static_assert(sizeof(gridlock_host_api_t::_reserved) / sizeof(void*) == 12u);
    static_assert(sizeof(gridlock_plugin_descriptor_t::_reserved) / sizeof(void*) == 12u);
    static_assert(sizeof(gridlock_core_api_t::_reserved) / sizeof(void*) == 12u);
    static_assert(sizeof(gridlock_buf_api_t::_reserved) / sizeof(void*) == 12u);
    static_assert(sizeof(gridlock_keymap_api_t::_reserved) / sizeof(void*) == 12u);
    static_assert(sizeof(gridlock_autocmd_api_t::_reserved) / sizeof(void*) == 12u);
    static_assert(sizeof(gridlock_dbg_api_t::_reserved) / sizeof(void*) == 12u);
    static_assert(sizeof(gridlock_ui_api_t::_reserved) / sizeof(void*) == 12u);
    static_assert(sizeof(gridlock_marks_regs_api_t::_reserved) / sizeof(void*) == 12u);
    static_assert(sizeof(gridlock_diag_api_t::_reserved) / sizeof(void*) == 12u);
    static_assert(sizeof(gridlock_mcp_api_t::_reserved) / sizeof(void*) == 12u);
    static_assert(sizeof(gridlock_mcp_tool_spec_t::_reserved) / sizeof(void*) == 12u);
    static_assert(sizeof(gridlock_mcp_resource_spec_t::_reserved) / sizeof(void*) == 12u);

    QCOMPARE(api.api_version, 0x00020000u);
    QCOMPARE(api.struct_size, static_cast<uint32_t>(sizeof(gridlock_host_api_t)));
    QVERIFY(api.core != nullptr);
    QVERIFY(api.buf != nullptr);
    QVERIFY(api.keymap != nullptr);
    QVERIFY(api.autocmd != nullptr);
    QVERIFY(api.dbg != nullptr);
    QVERIFY(api.ui != nullptr);
    QVERIFY(api.marks_regs != nullptr);
    QVERIFY(api.diag != nullptr);
    QVERIFY(api.mcp != nullptr);
    QCOMPARE(api.core->struct_size, static_cast<uint32_t>(sizeof(gridlock_core_api_t)));
    QCOMPARE(api.buf->struct_size, static_cast<uint32_t>(sizeof(gridlock_buf_api_t)));
    QCOMPARE(api.keymap->struct_size, static_cast<uint32_t>(sizeof(gridlock_keymap_api_t)));
    QCOMPARE(api.autocmd->struct_size, static_cast<uint32_t>(sizeof(gridlock_autocmd_api_t)));
    QCOMPARE(api.dbg->struct_size, static_cast<uint32_t>(sizeof(gridlock_dbg_api_t)));
    QCOMPARE(api.ui->struct_size, static_cast<uint32_t>(sizeof(gridlock_ui_api_t)));
    QCOMPARE(api.marks_regs->struct_size, static_cast<uint32_t>(sizeof(gridlock_marks_regs_api_t)));
    QCOMPARE(api.diag->struct_size, static_cast<uint32_t>(sizeof(gridlock_diag_api_t)));
    QCOMPARE(api.mcp->struct_size, static_cast<uint32_t>(sizeof(gridlock_mcp_api_t)));
    for (void* slot : api._reserved) QCOMPARE(slot, nullptr);
    for (void* slot : api.core->_reserved) QCOMPARE(slot, nullptr);
    for (void* slot : api.buf->_reserved) QCOMPARE(slot, nullptr);
    for (void* slot : api.keymap->_reserved) QCOMPARE(slot, nullptr);
    for (void* slot : api.autocmd->_reserved) QCOMPARE(slot, nullptr);
    for (void* slot : api.dbg->_reserved) QCOMPARE(slot, nullptr);
    for (void* slot : api.ui->_reserved) QCOMPARE(slot, nullptr);
    for (void* slot : api.marks_regs->_reserved) QCOMPARE(slot, nullptr);
    for (void* slot : api.diag->_reserved) QCOMPARE(slot, nullptr);
    for (void* slot : api.mcp->_reserved) QCOMPARE(slot, nullptr);

    gridlock::core::mcp::McpPluginBridge::ScopedActiveOwner scope(
        bridge.mcpBridge(), 42u, QStringLiteral("c99.abi_mcp_probe"), QStringLiteral("c99"));

    auto toolCb = +[](const char*, char* outBuf, size_t cap, size_t* outLen, void*) -> int {
      const char* json = "{\"ok\":true}";
      const size_t n = std::strlen(json);
      if (outLen) *outLen = n;
      if (n > cap) return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
      std::memcpy(outBuf, json, n + 1u);
      return GRIDLOCK_OK;
    };
    gridlock_mcp_tool_spec_t spec{};
    spec.struct_size = static_cast<uint32_t>(sizeof(spec));
    spec.name = "probe";
    spec.description = "ABI v2.0 MCP probe tool";
    spec.read_only = 1;
    QCOMPARE(api.mcp->register_tool(&spec, toolCb, nullptr), GRIDLOCK_OK);
    QVERIFY(bridge.mcpBridge()->hasPluginTool(QStringLiteral("plugin.c99.abi_mcp_probe.probe")));

    // Reject core-tool shadowing and invalid names.
    spec.name = "get_session_status";
    QCOMPARE(api.mcp->register_tool(&spec, toolCb, nullptr), GRIDLOCK_ERR_INVALID_ARG);
    spec.name = "../bad";
    QCOMPARE(api.mcp->register_tool(&spec, toolCb, nullptr), GRIDLOCK_ERR_INVALID_ARG);

    // Reject undersized struct_size.
    spec.name = "ok_name";
    spec.struct_size = 4u;
    QCOMPARE(api.mcp->register_tool(&spec, toolCb, nullptr), GRIDLOCK_ERR_ABI_MISMATCH);

    // Unload automatically removes all registered plugin MCP tools.
    bridge.notifyPluginUnloading(42u, ctx.pluginId);
    QVERIFY(!bridge.mcpBridge()->hasPluginTool(QStringLiteral("plugin.c99.abi_mcp_probe.probe")));
  }

  void testV017FoldingInlayHintsSnippetsSplitPanesAndFaIcons() {
    gridlock::core::plugins::PluginHostBridge bridge;
    gridlock::core::plugins::PluginBindingContext ctxA;
    ctxA.bridge = &bridge;
    ctxA.pluginId = QStringLiteral("p.a");
    ctxA.numericPluginId = 51u;
    ctxA.workspaceTrusted = true;
    gridlock::core::plugins::PluginBindingContext ctxB;
    ctxB.bridge = &bridge;
    ctxB.pluginId = QStringLiteral("p.b");
    ctxB.numericPluginId = 52u;
    ctxB.workspaceTrusted = true;
    const gridlock_host_api_t apiA = bridge.makeHostApi(&ctxA);
    const gridlock_host_api_t apiB = bridge.makeHostApi(&ctxB);
    ctxA.boundApi = &apiA;
    ctxB.boundApi = &apiB;

    const uint64_t bid = bridge.bufferStore()->registerOrUpdateFileBuffer(
        QStringLiteral("/tmp/v17_abi.cpp"), QStringLiteral("int x = 1;\nint y = 2;\n"));
    QCOMPARE(apiA.buf->set_fold_state(apiA.host_ctx, bid, 1u, 2u, true), GRIDLOCK_OK);
    QCOMPARE(apiA.buf->toggle_fold_at(apiA.host_ctx, bid, 1u), GRIDLOCK_OK);
    QCOMPARE(apiA.buf->insert_snippet(apiA.host_ctx, bid, 1u, 0u, "for ($1) { $0 }"), GRIDLOCK_OK);
    QCOMPARE(apiA.buf->format_buffer(apiA.host_ctx, bid, 1u, 2u), GRIDLOCK_OK);

    gridlock_inlay_hint_desc_t hA{sizeof(hA), GRIDLOCK_INLAY_HINT_TYPE, 1u, 5u, ": int", "type", 1u, 0u, {}};
    gridlock_inlay_hint_desc_t hB{sizeof(hB), GRIDLOCK_INLAY_HINT_PARAMETER, 2u, 4u, "n:", nullptr, 0u, 1u, {}};
    const uint64_t idA = apiA.buf->add_inlay_hint(apiA.host_ctx, bid, &hA);
    const uint64_t idB = apiB.buf->add_inlay_hint(apiB.host_ctx, bid, &hB);
    QVERIFY(idA != 0u && idB != 0u);
    QCOMPARE(bridge.bufferStore()->inlayHintsForBuffer(bid).size(), 2);
    QCOMPARE(apiA.buf->clear_inlay_hints(apiA.host_ctx, bid, 0u), GRIDLOCK_OK);
    QCOMPARE(bridge.bufferStore()->inlayHintsForBuffer(bid).size(), 1);
    bridge.notifyPluginUnloading(52u, ctxB.pluginId);
    QVERIFY(bridge.bufferStore()->inlayHintsForBuffer(bid).isEmpty());

    uint64_t focusedPane = 0u;
    gridlock_autocmd_desc_t ac{};
    ac.struct_size = sizeof(ac);
    ac.event_kind = GRIDLOCK_EVENT_PANE_FOCUS_CHANGED;
    ac.callback = +[](void* ud, const gridlock_autocmd_event_t* ev) -> GridLockStatus {
      *static_cast<uint64_t*>(ud) = ev->pane_id;
      return GRIDLOCK_OK;
    };
    ac.plugin_ctx = &focusedPane;
    uint64_t hid = 0u;
    QCOMPARE(apiA.autocmd->subscribe(apiA.host_ctx, &ac, &hid), GRIDLOCK_OK);
    const uint64_t p2 = apiA.ui->split_pane(apiA.host_ctx, GRIDLOCK_SPLIT_VERTICAL, "/tmp/v17_abi.cpp");
    QVERIFY(p2 > 1u);
    QCOMPARE(apiA.ui->get_active_pane_id(apiA.host_ctx), p2);
    QCOMPARE(focusedPane, p2);
    QCOMPARE(apiA.ui->focus_pane(apiA.host_ctx, 1u), GRIDLOCK_OK);
    QCOMPARE(focusedPane, 1u);
    QCOMPARE(apiA.ui->close_pane(apiA.host_ctx, p2), GRIDLOCK_OK);

    gridlock_panel_desc_t pd{}; pd.struct_size = sizeof(pd); pd.fa_icon_code = 0xf0e8u;
    pd.panel_key_utf8 = "fa.panel"; pd.title_utf8 = "FA";
    gridlock_panel_id_t pid = 0u;
    QCOMPARE(apiA.ui->create_panel(apiA.host_ctx, &pd, &pid), GRIDLOCK_OK);
    QCOMPARE(bridge.uiRegistry()->panelInfo(pid)->faIconCode, 0xf0e8u);
  }
};

#ifdef GRIDLOCK_PLUGIN_ABI_STANDALONE_MAIN
QTEST_MAIN(TestPluginAbi)
#endif
#include "test_plugin_abi.moc"
