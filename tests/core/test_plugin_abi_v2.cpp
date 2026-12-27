/**
 * @file test_plugin_abi_v2.cpp
 * @brief Secondary ABI v2.0 tests: keymap trie chords, canvas panel commands, workspace trust,
 *        MCP plugin vtable/reserved slots, and v0.17 folding/inlay/snippet/split-pane hooks.
 */

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>

#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>

#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/autocmds/AutocmdDispatcher.hpp"
#include "core/plugins/buffers/BufferExtensionStore.hpp"
#include "core/plugins/keymaps/CommandRegistry.hpp"
#include "core/plugins/keymaps/KeymapTrieEngine.hpp"
#include "core/plugins/ui_surfaces/DeclarativeUiRegistry.hpp"
#include "gridlock/plugin_api.h"
#include "gridlock/plugin_cpp_helpers.hpp"

class TestPluginAbiV2 : public QObject {
  Q_OBJECT

 private slots:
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

    auto* trie = bridge.keymapEngine();
    QCOMPARE(trie->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_INSERT, 0u, QStringLiteral("C-c")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::PendingPrefix);
    QCOMPARE(trie->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_INSERT, 0u, QStringLiteral("m")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::PendingPrefix);
    QVERIFY(firedArgs.isEmpty());
    const auto m1 = trie->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_INSERT, 0u, QStringLiteral("r"));
    QCOMPARE(m1.disposition, gridlock::core::plugins::KeyMatchDisposition::Matched);
    QCOMPARE(firedArgs, QStringList{QStringLiteral("from_emacs")});

    QCOMPARE(trie->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_INSERT, 0u, QStringLiteral("<Space>")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::NoMatch);
    QCOMPARE(trie->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_NORMAL, 0u, QStringLiteral("<Space>")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::PendingPrefix);
    QCOMPARE(trie->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_NORMAL, 0u, QStringLiteral("m")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::PendingPrefix);
    QCOMPARE(trie->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_NORMAL, 0u, QStringLiteral("r")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::Matched);
    QCOMPARE(firedArgs, (QStringList{QStringLiteral("from_emacs"), QStringLiteral("from_vim")}));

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

    static_assert(GRIDLOCK_PLUGIN_API_VERSION == 0x00020002u,
                  "C99 Plugin ABI version must be v2.2 (0x00020002u)");
    static_assert(sizeof(gridlock_host_api_t::_reserved) / sizeof(void*) == 10u);
    static_assert(sizeof(gridlock_plugin_descriptor_t::_reserved) / sizeof(void*) == 12u);
    static_assert(sizeof(gridlock_core_api_t::_reserved) / sizeof(void*) == 12u);
    static_assert(sizeof(gridlock_buf_api_t::_reserved) / sizeof(void*) == 12u);
    static_assert(sizeof(gridlock_keymap_api_t::_reserved) / sizeof(void*) == 12u);
    static_assert(sizeof(gridlock_autocmd_api_t::_reserved) / sizeof(void*) == 12u);
    static_assert(sizeof(gridlock_dbg_api_t::_reserved) / sizeof(void*) == 9u);
    static_assert(sizeof(gridlock_ui_api_t::_reserved) / sizeof(void*) == 10u);
    static_assert(sizeof(gridlock_marks_regs_api_t::_reserved) / sizeof(void*) == 12u);
    static_assert(sizeof(gridlock_diag_api_t::_reserved) / sizeof(void*) == 10u);
    static_assert(sizeof(gridlock_mcp_api_t::_reserved) / sizeof(void*) == 12u);
    static_assert(sizeof(gridlock_mcp_tool_spec_t::_reserved) / sizeof(void*) == 12u);
    static_assert(sizeof(gridlock_mcp_resource_spec_t::_reserved) / sizeof(void*) == 12u);

    QCOMPARE(api.api_version, 0x00020002u);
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
    QVERIFY(api.lang != nullptr);
    QCOMPARE(api.lang->struct_size, static_cast<uint32_t>(sizeof(gridlock_lang_api_t)));
    QVERIFY(api.ide != nullptr);
    QCOMPARE(api.ide->struct_size, static_cast<uint32_t>(sizeof(gridlock_ide_api_t)));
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

    spec.name = "get_session_status";
    QCOMPARE(api.mcp->register_tool(&spec, toolCb, nullptr), GRIDLOCK_ERR_INVALID_ARG);
    spec.name = "../bad";
    QCOMPARE(api.mcp->register_tool(&spec, toolCb, nullptr), GRIDLOCK_ERR_INVALID_ARG);

    spec.name = "ok_name";
    spec.struct_size = 4u;
    QCOMPARE(api.mcp->register_tool(&spec, toolCb, nullptr), GRIDLOCK_ERR_ABI_MISMATCH);

    bridge.notifyPluginUnloading(42u, ctx.pluginId);
    QVERIFY(!bridge.mcpBridge()->hasPluginTool(QStringLiteral("plugin.c99.abi_mcp_probe.probe")));
  }

  void testV017FoldingInlayHintsSnippetsSplitPanesAndFaIcons() {
    gridlock::core::plugins::PluginHostBridge bridge;
    gridlock::core::plugins::PluginBindingContext ctxA, ctxB;
    ctxA.bridge = &bridge; ctxA.pluginId = QStringLiteral("p.a"); ctxA.numericPluginId = 51u; ctxA.workspaceTrusted = true;
    ctxB.bridge = &bridge; ctxB.pluginId = QStringLiteral("p.b"); ctxB.numericPluginId = 52u; ctxB.workspaceTrusted = true;
    const gridlock_host_api_t apiA = bridge.makeHostApi(&ctxA), apiB = bridge.makeHostApi(&ctxB);
    ctxA.boundApi = &apiA; ctxB.boundApi = &apiB;
    const uint64_t bid = bridge.bufferStore()->registerOrUpdateFileBuffer(
        QStringLiteral("/tmp/v17_abi.cpp"), QStringLiteral("int x = 1;\nint y = 2;\n"));
    QCOMPARE(apiA.buf->set_fold_state(apiA.host_ctx, bid, 1u, 2u, true), GRIDLOCK_OK);
    QCOMPARE(apiA.buf->toggle_fold_at(apiA.host_ctx, bid, 1u), GRIDLOCK_OK);
    QCOMPARE(apiA.buf->insert_snippet(apiA.host_ctx, bid, 1u, 0u, "for ($1) { $0 }"), GRIDLOCK_OK);
    QCOMPARE(apiA.buf->format_buffer(apiA.host_ctx, bid, 1u, 2u), GRIDLOCK_OK);
    gridlock_inlay_hint_desc_t hA{sizeof(hA), GRIDLOCK_INLAY_HINT_TYPE, 1u, 5u, ": int", "type", 1u, 0u, {}};
    gridlock_inlay_hint_desc_t hB{sizeof(hB), GRIDLOCK_INLAY_HINT_PARAMETER, 2u, 4u, "n:", nullptr, 0u, 1u, {}};
    const uint64_t idA = apiA.buf->add_inlay_hint(apiA.host_ctx, bid, &hA), idB = apiB.buf->add_inlay_hint(apiB.host_ctx, bid, &hB);
    QVERIFY(idA != 0u && idB != 0u);
    QCOMPARE(bridge.bufferStore()->inlayHintsForBuffer(bid).size(), 2);
    QCOMPARE(apiA.buf->clear_inlay_hints(apiA.host_ctx, bid, 0u), GRIDLOCK_OK);
    QCOMPARE(bridge.bufferStore()->inlayHintsForBuffer(bid).size(), 1);
    bridge.notifyPluginUnloading(52u, ctxB.pluginId);
    QVERIFY(bridge.bufferStore()->inlayHintsForBuffer(bid).isEmpty());
    uint64_t focusedPane = 0u; uint64_t hid = 0u;
    gridlock_autocmd_desc_t ac{}; ac.struct_size = sizeof(ac); ac.event_kind = GRIDLOCK_EVENT_PANE_FOCUS_CHANGED;
    ac.plugin_ctx = &focusedPane;
    ac.callback = +[](void* ud, const gridlock_autocmd_event_t* ev) -> GridLockStatus { *static_cast<uint64_t*>(ud) = ev->pane_id; return GRIDLOCK_OK; };
    QCOMPARE(apiA.autocmd->subscribe(apiA.host_ctx, &ac, &hid), GRIDLOCK_OK);
    const uint64_t p2 = apiA.ui->split_pane(apiA.host_ctx, GRIDLOCK_SPLIT_VERTICAL, "/tmp/v17_abi.cpp");
    QVERIFY(p2 > 1u); QCOMPARE(apiA.ui->get_active_pane_id(apiA.host_ctx), p2); QCOMPARE(focusedPane, p2);
    QCOMPARE(apiA.ui->focus_pane(apiA.host_ctx, 1u), GRIDLOCK_OK); QCOMPARE(focusedPane, 1u);
    QCOMPARE(apiA.ui->close_pane(apiA.host_ctx, p2), GRIDLOCK_OK);
    gridlock_panel_desc_t pd{}; pd.struct_size = sizeof(pd); pd.fa_icon_code = 0xf0e8u;
    pd.panel_key_utf8 = "fa.panel"; pd.title_utf8 = "FA";
    gridlock_panel_id_t pid = 0u;
    QCOMPARE(apiA.ui->create_panel(apiA.host_ctx, &pd, &pid), GRIDLOCK_OK);
    QCOMPARE(bridge.uiRegistry()->panelInfo(pid)->faIconCode, 0xf0e8u);
  }

  void testAbiV21LaunchHooksFocusRankFileDiagnosticsAndProfilePush() {
    gridlock::core::plugins::PluginHostBridge bridge;
    gridlock::core::plugins::PluginBindingContext ctxA, ctxB;
    ctxA.bridge = &bridge; ctxA.pluginId = QStringLiteral("tool.caliper"); ctxA.numericPluginId = 71u; ctxA.workspaceTrusted = true;
    ctxB.bridge = &bridge; ctxB.pluginId = QStringLiteral("tool.darshan"); ctxB.numericPluginId = 72u; ctxB.workspaceTrusted = true;
    const gridlock_host_api_t apiA = bridge.makeHostApi(&ctxA);
    const gridlock_host_api_t apiB = bridge.makeHostApi(&ctxB);
    ctxA.boundApi = &apiA;
    ctxB.boundApi = &apiB;

    // 1. Launch hooks: priority ordering, LD_PRELOAD composition, sanitization, and unload cleanup.
    QVERIFY(apiA.dbg->register_launch_hook != nullptr);
    QVERIFY(apiA.dbg->unregister_launch_hook != nullptr);
    QVERIFY(apiA.dbg->focus_rank != nullptr);

    QStringList execOrder;
    struct HookState {
      QStringList* order;
      const char* tag;
      const char* preloadSo;
      bool testInvalidCalls;
      GridLockStatus badKeySt = GRIDLOCK_OK;
      GridLockStatus badNewlineValSt = GRIDLOCK_OK;
      GridLockStatus badNewlineArgSt = GRIDLOCK_OK;
    };
    HookState stHigh{&execOrder, "second", "/opt/darshan/libdarshan.so", true};
    HookState stLow{&execOrder, "first", "/opt/caliper/libcaliper.so", false};

    auto hookFn = +[](void* ud, const gridlock_host_api_t*, gridlock_launch_mutation_ctx_t* lc) -> GridLockStatus {
      auto* s = static_cast<HookState*>(ud);
      s->order->append(QString::fromUtf8(s->tag));
      (void)lc->append_path_env(lc->writer_ctx, "LD_PRELOAD", s->preloadSo, ':');
      (void)lc->set_env(lc->writer_ctx, "TOOL_FIRST_WINS", s->tag, /*overwrite=*/0);
      (void)lc->set_env(lc->writer_ctx, "TOOL_LAST_WINS", s->tag, /*overwrite=*/1);
      (void)lc->prepend_wrapper_arg(lc->writer_ctx, s->tag);
      (void)lc->append_target_arg(lc->writer_ctx, s->tag);
      if (s->testInvalidCalls) {
        s->badKeySt = lc->set_env(lc->writer_ctx, "BAD=KEY", "v", 1);
        s->badNewlineValSt = lc->set_env(lc->writer_ctx, "GOOD_KEY", "line1\nline2", 1);
        s->badNewlineArgSt = lc->prepend_wrapper_arg(lc->writer_ctx, "bad\rarg");
      }
      return GRIDLOCK_OK;
    };

    // Bad struct_size & null callback rejected.
    gridlock_launch_hook_desc_t badDesc{};
    badDesc.struct_size = 4u;
    QCOMPARE(apiA.dbg->register_launch_hook(apiA.host_ctx, &badDesc), GRIDLOCK_ERR_ABI_MISMATCH);
    badDesc.struct_size = static_cast<uint32_t>(sizeof(badDesc));
    badDesc.hook_id_utf8 = "bad";
    QCOMPARE(apiA.dbg->register_launch_hook(apiA.host_ctx, &badDesc), GRIDLOCK_ERR_INVALID_ARG);

    // Register higher priority (50) first, lower priority (10) second -> priority 10 must run first.
    gridlock_launch_hook_desc_t dB{static_cast<uint32_t>(sizeof(gridlock_launch_hook_desc_t)), 50, "darshan.hook", hookFn, &stHigh};
    gridlock_launch_hook_desc_t dA{static_cast<uint32_t>(sizeof(gridlock_launch_hook_desc_t)), 10, "caliper.hook", hookFn, &stLow};
    QCOMPARE(apiB.dbg->register_launch_hook(apiB.host_ctx, &dB), GRIDLOCK_OK);
    QCOMPARE(apiA.dbg->register_launch_hook(apiA.host_ctx, &dA), GRIDLOCK_OK);
    QCOMPARE(bridge.debuggerRegistry()->launchHookCount(), size_t{2});

    QProcessEnvironment env;
    env.insert(QStringLiteral("LD_PRELOAD"), QStringLiteral("/usr/lib/libexisting.so"));
    QStringList wrapperArgs, targetArgs;
    bridge.debuggerRegistry()->runLaunchHooks(
        QStringLiteral("/tmp/app"), QStringLiteral("/tmp"), 4, GRIDLOCK_LAUNCH_FLAG_MPI,
        env, wrapperArgs, targetArgs);

    QCOMPARE(execOrder, QStringList({QStringLiteral("first"), QStringLiteral("second")}));
    QCOMPARE(env.value(QStringLiteral("LD_PRELOAD")),
             QStringLiteral("/usr/lib/libexisting.so:/opt/caliper/libcaliper.so:/opt/darshan/libdarshan.so"));
    QCOMPARE(env.value(QStringLiteral("TOOL_FIRST_WINS")), QStringLiteral("first"));
    QCOMPARE(env.value(QStringLiteral("TOOL_LAST_WINS")), QStringLiteral("second"));
    QCOMPARE(wrapperArgs, QStringList({QStringLiteral("second"), QStringLiteral("first")}));
    QCOMPARE(targetArgs, QStringList({QStringLiteral("first"), QStringLiteral("second")}));
    QCOMPARE(stHigh.badKeySt, GRIDLOCK_ERR_INVALID_ARG);
    QCOMPARE(stHigh.badNewlineValSt, GRIDLOCK_ERR_INVALID_ARG);
    QCOMPARE(stHigh.badNewlineArgSt, GRIDLOCK_ERR_INVALID_ARG);
    QVERIFY(!env.contains(QStringLiteral("GOOD_KEY")));

    QCOMPARE(apiA.dbg->unregister_launch_hook(apiA.host_ctx, "caliper.hook"), GRIDLOCK_OK);
    QCOMPARE(apiA.dbg->unregister_launch_hook(apiA.host_ctx, "caliper.hook"), GRIDLOCK_ERR_NOT_FOUND);
    QCOMPARE(bridge.debuggerRegistry()->launchHookCount(), size_t{1});
    bridge.notifyPluginUnloading(72u, ctxB.pluginId);
    QCOMPARE(bridge.debuggerRegistry()->launchHookCount(), size_t{0});

    // 2. focus_rank valid and out-of-range checks.
    QCOMPARE(apiA.dbg->focus_rank(apiA.host_ctx, 0, -1), GRIDLOCK_ERR_INVALID_ARG);  // No active ranks yet.
    bridge.debuggerRegistry()->setHeadlessRankCount(4);
    int32_t focusedRank = -1;
    int32_t focusedFrame = -99;
    bridge.debuggerRegistry()->setFocusRankHandler([&](int32_t r, int32_t f) -> GridLockStatus {
      focusedRank = r;
      focusedFrame = f;
      return GRIDLOCK_OK;
    });
    QCOMPARE(apiA.dbg->focus_rank(apiA.host_ctx, -1, 0), GRIDLOCK_ERR_INVALID_ARG);
    QCOMPARE(apiA.dbg->focus_rank(apiA.host_ctx, 4, 0), GRIDLOCK_ERR_INVALID_ARG);
    QCOMPARE(apiA.dbg->focus_rank(apiA.host_ctx, 2, 1), GRIDLOCK_OK);
    QCOMPARE(focusedRank, 2);
    QCOMPARE(focusedFrame, 1);
    QCOMPARE(bridge.activeRank(), 2);

    // 3. File diagnostics for unopened files + unload cleanup.
    QVERIFY(apiA.diag->set_file_diagnostics != nullptr);
    QVERIFY(apiA.diag->clear_file_diagnostics != nullptr);
    gridlock_file_diagnostic_item_t badFd{};
    badFd.struct_size = 4u;
    QCOMPARE(apiA.diag->set_file_diagnostics(apiA.host_ctx, "archer", &badFd, 1u), GRIDLOCK_ERR_ABI_MISMATCH);
    QCOMPARE(apiA.diag->set_file_diagnostics(apiA.host_ctx, nullptr, &badFd, 0u), GRIDLOCK_ERR_INVALID_ARG);

    gridlock_file_diagnostic_item_t fdItems[2]{};
    fdItems[0].struct_size = static_cast<uint32_t>(sizeof(gridlock_file_diagnostic_item_t));
    fdItems[0].line = 42u;
    fdItems[0].col = 5u;
    fdItems[0].end_col = 18u;
    fdItems[0].severity = GRIDLOCK_DIAG_ERROR;
    fdItems[0].rank = 1;
    fdItems[0].file_utf8 = "/tmp/unopened_solver.cpp";
    fdItems[0].code_utf8 = "ARCHER-RACE";
    fdItems[0].message_utf8 = "Data race on shared flux array";
    fdItems[1] = fdItems[0];
    fdItems[1].line = 50u;
    fdItems[1].severity = GRIDLOCK_DIAG_WARNING;
    fdItems[1].rank = -1;
    fdItems[1].message_utf8 = "Potential false sharing";

    QCOMPARE(apiA.diag->set_file_diagnostics(apiA.host_ctx, "archer", fdItems, 2u), GRIDLOCK_OK);
    QCOMPARE(bridge.diagnosticsStore()->allFileDiagnostics().size(), 2);
    QCOMPARE(bridge.diagnosticsStore()->fileDiagnosticsForPath(QStringLiteral("/tmp/unopened_solver.cpp")).size(), 2);
    QCOMPARE(bridge.diagnosticsStore()->allFileDiagnostics().at(0).rank, 1);
    QCOMPARE(bridge.diagnosticsStore()->allFileDiagnostics().at(0).col, 4u);  // 1-based -> 0-based

    QCOMPARE(apiA.diag->clear_file_diagnostics(apiA.host_ctx, "archer"), GRIDLOCK_OK);
    QVERIFY(bridge.diagnosticsStore()->allFileDiagnostics().isEmpty());

    QCOMPARE(apiA.diag->set_file_diagnostics(apiA.host_ctx, "must", fdItems, 1u), GRIDLOCK_OK);
    QCOMPARE(bridge.diagnosticsStore()->allFileDiagnostics().size(), 1);
    bridge.notifyPluginUnloading(71u, ctxA.pluginId);
    QVERIFY(bridge.diagnosticsStore()->allFileDiagnostics().isEmpty());

    // 4. Profile dataset (primary + comparison) and profile artifact push.
    QVERIFY(apiB.ui->publish_profile_dataset != nullptr);
    QVERIFY(apiB.ui->publish_profile_artifact != nullptr);

    gridlock_profile_kv_t spanAttrs[1]{{"mpi.bytes", "4096"}};
    gridlock_profile_kv_t runMeta[1]{{"ranks", "4"}};
    gridlock_profile_span_t spans[2]{};
    spans[0].struct_size = static_cast<uint32_t>(sizeof(gridlock_profile_span_t));
    spans[0].depth = 0;
    spans[0].rank = -1;
    spans[0].path_utf8 = "main";
    spans[0].inclusive_ms = 120.0;
    spans[0].exclusive_ms = 20.0;
    spans[0].call_count = 1u;
    spans[1].struct_size = static_cast<uint32_t>(sizeof(gridlock_profile_span_t));
    spans[1].depth = 1;
    spans[1].rank = 0;
    spans[1].line = 88;
    spans[1].path_utf8 = "main/MPI_Allreduce";
    spans[1].file_utf8 = "/tmp/solver.cpp";
    spans[1].inclusive_ms = 100.0;
    spans[1].exclusive_ms = 100.0;
    spans[1].call_count = 10u;
    spans[1].attrs = spanAttrs;
    spans[1].attr_count = 1u;

    gridlock_profile_dataset_desc_t dsDesc{};
    dsDesc.struct_size = 8u;
    QCOMPARE(apiB.ui->publish_profile_dataset(apiB.host_ctx, &dsDesc), GRIDLOCK_ERR_ABI_MISMATCH);
    dsDesc.struct_size = static_cast<uint32_t>(sizeof(dsDesc));
    QCOMPARE(apiB.ui->publish_profile_dataset(apiB.host_ctx, &dsDesc), GRIDLOCK_ERR_INVALID_ARG);
    dsDesc.provider_id_utf8 = "caliper";
    dsDesc.label_utf8 = "Baseline Run";
    dsDesc.spans = spans;
    dsDesc.span_count = 2u;
    dsDesc.metadata = runMeta;
    dsDesc.metadata_count = 1u;

    QSignalSpy dsSpy(bridge.uiRegistry(), &gridlock::core::plugins::DeclarativeUiRegistry::profileDatasetPublished);
    QCOMPARE(apiB.ui->publish_profile_dataset(apiB.host_ctx, &dsDesc), GRIDLOCK_OK);
    QCOMPARE(dsSpy.count(), 1);
    const auto lastDs = bridge.uiRegistry()->lastProfileDataset();
    QVERIFY(lastDs.has_value());
    QCOMPARE(lastDs->providerId, QStringLiteral("caliper"));
    QCOMPARE(lastDs->appendComparison, false);
    QCOMPARE(lastDs->spans.size(), 2);
    QCOMPARE(lastDs->spans[1].name, QStringLiteral("MPI_Allreduce"));
    QCOMPARE(lastDs->spans[1].attributes.value(QStringLiteral("mpi.bytes")), QStringLiteral("4096"));
    QCOMPARE(lastDs->totalDurationMs, 120.0);

    dsDesc.append_comparison = 1;
    dsDesc.label_utf8 = "Optimized Run";
    QCOMPARE(apiB.ui->publish_profile_dataset(apiB.host_ctx, &dsDesc), GRIDLOCK_OK);
    QCOMPARE(dsSpy.count(), 2);
    QCOMPARE(bridge.uiRegistry()->lastProfileDataset()->appendComparison, true);

    gridlock_profile_artifact_desc_t artDesc{};
    artDesc.struct_size = 4u;
    QCOMPARE(apiB.ui->publish_profile_artifact(apiB.host_ctx, &artDesc), GRIDLOCK_ERR_ABI_MISMATCH);
    artDesc.struct_size = static_cast<uint32_t>(sizeof(artDesc));
    artDesc.provider_id_utf8 = "darshan";
    artDesc.format_utf8 = "darshan";
    artDesc.artifact_path_utf8 = "/tmp/bad\npath.darshan";
    QCOMPARE(apiB.ui->publish_profile_artifact(apiB.host_ctx, &artDesc), GRIDLOCK_ERR_INVALID_ARG);
    artDesc.artifact_path_utf8 = "/tmp/run_01.darshan";
    artDesc.label_utf8 = "Run 01 I/O";
    QSignalSpy artSpy(bridge.uiRegistry(), &gridlock::core::plugins::DeclarativeUiRegistry::profileArtifactPublished);
    QCOMPARE(apiB.ui->publish_profile_artifact(apiB.host_ctx, &artDesc), GRIDLOCK_OK);
    QCOMPARE(artSpy.count(), 1);
    QCOMPARE(bridge.uiRegistry()->publishedProfileArtifacts().size(), 1);
    QCOMPARE(bridge.uiRegistry()->publishedProfileArtifacts().first().format, QStringLiteral("darshan"));
  }

  void testDbgApiFiveFilledSlotsAndCpp23Wrapper() {
    namespace gp = gridlock::plugin;
    static_assert(gp::kAbiVersion == 0x00020002u);

    gridlock::GdbRankCoordinator coord;
    coord.initializeMockSession(1);
    coord.processGdbOutput(
        0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",func=\"main\",fullname=\"/tmp/app.cpp\",line=\"10\",args=[]}\n"));

    QStringList sentCmds;
    QObject::connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb,
                     this, [&](int rank, const QString& rawCmd) {
      sentCmds.append(rawCmd.trimmed());
      const QString cmd = rawCmd.trimmed();
      const qsizetype dash = cmd.indexOf(QLatin1Char('-'));
      if (dash <= 0) return;
      const QString tok = cmd.left(dash);
      const QString body = cmd.mid(dash);
      QString reply;
      if (body.startsWith(QLatin1String("-data-read-memory-bytes"))) {
        reply = QStringLiteral("%1^done,memory=[{begin=\"0x1000\",offset=\"0x0\",end=\"0x1004\",contents=\"deadbeef\"}]\n").arg(tok);
      } else if (body.startsWith(QLatin1String("-data-write-memory-bytes"))) {
        reply = QStringLiteral("%1^done\n").arg(tok);
      } else if (body.startsWith(QLatin1String("-var-create"))) {
        reply = QStringLiteral("%1^done,name=\"var_tmp_1\",numchild=\"0\",type=\"std::vector<double>\"\n").arg(tok);
      } else if (body.startsWith(QLatin1String("-var-delete"))) {
        reply = QStringLiteral("%1^done,ndeleted=\"1\"\n").arg(tok);
      } else if (body.contains(QLatin1String("sizeof(vec)"))) {
        reply = QStringLiteral("%1^done,value=\"24\"\n").arg(tok);
      } else if (body.contains(QLatin1String("_M_start))")) && body.contains(QLatin1String("sizeof"))) {
        reply = QStringLiteral("%1^done,value=\"8\"\n").arg(tok);
      } else if (body.contains(QLatin1String("_M_start"))) {
        reply = QStringLiteral("%1^done,value=\"0x2000\"\n").arg(tok);
      } else if (body.contains(QLatin1String("_M_finish"))) {
        reply = QStringLiteral("%1^done,value=\"0x2020\"\n").arg(tok);
      } else {
        reply = QStringLiteral("%1^error,msg=\"unexpected command\"\n").arg(tok);
      }
      QTimer::singleShot(0, &coord, [&coord, rank, reply]() {
        coord.processGdbOutput(rank, reply);
      });
    });

    gridlock::core::plugins::PluginHostBridge bridge(&coord);
    gridlock::core::plugins::PluginBindingContext ctx;
    ctx.bridge = &bridge;
    ctx.numericPluginId = 77u;
    ctx.pluginId = QStringLiteral("org.gridlock.test.dbg_slots");
    ctx.workspaceTrusted = true;
    const gridlock_host_api_t api = bridge.makeHostApi(&ctx);
    ctx.boundApi = &api;

    // 1. All 5 previously nullptr slots in gridlock_dbg_api_t are populated.
    QVERIFY(api.dbg != nullptr);
    QVERIFY(api.dbg->read_memory != nullptr);
    QVERIFY(api.dbg->write_memory != nullptr);
    QVERIFY(api.dbg->query_type_info != nullptr);
    QVERIFY(api.dbg->resolve_contiguous_range != nullptr);
    QVERIFY(api.dbg->register_variable_action != nullptr);

    // 2. C++23 wrapper ABI validation accepts v2.1 and rejects legacy v1.0.
    QCOMPARE(gp::validateHostAbi(&api), GRIDLOCK_OK);
    gridlock_host_api_t legacyV1 = api;
    legacyV1.api_version = GRIDLOCK_MAKE_API_VERSION(1u, 0u);
    QCOMPARE(gp::validateHostAbi(&legacyV1), GRIDLOCK_ERR_ABI_MISMATCH);

    gridlock_plugin_descriptor_t desc{};
    QCOMPARE(gp::initPluginDescriptorHeader(&desc), GRIDLOCK_OK);
    QCOMPARE(desc.api_version, GRIDLOCK_PLUGIN_API_VERSION);
    QCOMPARE(desc.struct_size, static_cast<uint32_t>(sizeof(desc)));
    QCOMPARE(gp::catchToStatus([]() -> GridLockStatus { throw std::runtime_error("boom"); }),
             GRIDLOCK_ERR_UNSUPPORTED);

    // 3. Invalid arguments are rejected safely without crashing.
    size_t ioCount = 99u;
    QCOMPARE(api.dbg->read_memory(api.host_ctx, -1, 0x1000u, nullptr, 4u, &ioCount),
             GRIDLOCK_ERR_INVALID_ARG);
    QCOMPARE(api.dbg->write_memory(api.host_ctx, 0, 0x1000u, nullptr, 4u, &ioCount),
             GRIDLOCK_ERR_INVALID_ARG);
    GridLockTypeInfo badTi{};
    badTi.struct_size = 4u;
    QCOMPARE(api.dbg->query_type_info(api.host_ctx, 0, "vec", &badTi), GRIDLOCK_ERR_ABI_MISMATCH);
    GridLockContiguousRange badRng{};
    badRng.struct_size = 4u;
    QCOMPARE(api.dbg->resolve_contiguous_range(api.host_ctx, 0, "vec", &badRng),
             GRIDLOCK_ERR_ABI_MISMATCH);
    QCOMPARE(api.dbg->register_variable_action(api.host_ctx, "a", "lbl", "[invalid(", nullptr, nullptr),
             GRIDLOCK_ERR_INVALID_ARG);

    // 4. Live read_memory & write_memory through HostView + untrusted-workspace write guard.
    gp::HostView host(&api);
    std::array<std::byte, 4> rx{};
    const auto rd = host.readBytes(0, 0x1000u, rx);
    QVERIFY2(rd.has_value(), "read_memory must succeed on stopped mock rank");
    QCOMPARE(*rd, static_cast<size_t>(4u));
    QCOMPARE(static_cast<unsigned>(rx[0]), 0xDEu);
    QCOMPARE(static_cast<unsigned>(rx[1]), 0xADu);
    QCOMPARE(static_cast<unsigned>(rx[2]), 0xBEu);
    QCOMPARE(static_cast<unsigned>(rx[3]), 0xEFu);

    const std::array<std::byte, 4> tx = {
        std::byte{0xCA}, std::byte{0xFE}, std::byte{0xBA}, std::byte{0xBE}};
    const auto wr = host.writeBytes(0, 0x1000u, tx);
    QVERIFY2(wr.has_value(), "write_memory must succeed in trusted workspace");
    QCOMPARE(*wr, static_cast<size_t>(4u));
    QVERIFY(sentCmds.back().contains(QStringLiteral("-data-write-memory-bytes 0x1000 \"cafebabe\"")));

    ctx.workspaceTrusted = false;
    const auto wrBlocked = host.writeBytes(0, 0x1000u, tx);
    QVERIFY(!wrBlocked.has_value());
    QCOMPARE(wrBlocked.error(), GRIDLOCK_ERR_PERMISSION_DENIED);
    ctx.workspaceTrusted = true;

    // 5. query_type_info & resolve_contiguous_range zero-inferior-call resolution.
    const auto ti = host.queryTypeInfo(0, "vec");
    QVERIFY2(ti.has_value(), "query_type_info must resolve vector type");
    QCOMPARE(QString::fromUtf8(ti->type_name_utf8), QStringLiteral("std::vector<double>"));
    QCOMPARE(ti->byte_size, static_cast<uint64_t>(24u));
    QCOMPARE(ti->is_pointer, 0);
    QCOMPARE(ti->is_contiguous_container, 1);

    const auto rng = host.resolveContiguousRange(0, "vec");
    QVERIFY2(rng.has_value(), "resolve_contiguous_range must resolve std::vector<double>");
    QCOMPARE(rng->data_address, static_cast<uint64_t>(0x2000u));
    QCOMPARE(rng->element_count, static_cast<uint64_t>(4u));
    QCOMPARE(rng->element_size, static_cast<uint64_t>(8u));
    QCOMPARE(QString::fromUtf8(rng->element_type_utf8), QStringLiteral("double"));
    QCOMPARE(QString::fromUtf8(rng->container_type_utf8), QStringLiteral("std::vector<double>"));

    // 6. register_variable_action wires into PluginHostBridge & cleans up on plugin unload.
    int invokedCount = 0;
    auto varCb = +[](void* pctx, const gridlock_host_api_t* h, const GridLockVariableContext* vc) -> GridLockStatus {
      if (!pctx || !h || !vc || !vc->expression_utf8) return GRIDLOCK_ERR_INVALID_ARG;
      ++(*static_cast<int*>(pctx));
      return GRIDLOCK_OK;
    };
    QCOMPARE(gp::registerVariableAction(&api, "mesh.dump", "Dump Mesh", ".*Mesh.*", varCb, &invokedCount),
             GRIDLOCK_OK);
    QCOMPARE(bridge.variableActions().size(), 1);
    QCOMPARE(bridge.matchingVariableActions(QStringLiteral("FemMesh")).size(), 1);
    QVERIFY(bridge.matchingVariableActions(QStringLiteral("double")).isEmpty());

    GridLockVariableContext vctx{};
    vctx.struct_size = static_cast<uint32_t>(sizeof(vctx));
    vctx.rank = 0;
    vctx.expression_utf8 = "mesh";
    QCOMPARE(bridge.invokeVariableAction(QStringLiteral("mesh.dump"), vctx), GRIDLOCK_OK);
    QCOMPARE(invokedCount, 1);

    // Host allocator helpers cleanly allocate and release without leaks.
    auto* pod = gp::hostNew<uint64_t>(&api, 0x12345678u);
    QVERIFY(pod != nullptr);
    QCOMPARE(*pod, static_cast<uint64_t>(0x12345678u));
    gp::hostDelete(&api, pod);

    bridge.notifyPluginUnloading(77u, ctx.pluginId);
    QVERIFY(bridge.variableActions().isEmpty());
  }
};

QTEST_MAIN(TestPluginAbiV2)
#include "test_plugin_abi_v2.moc"
