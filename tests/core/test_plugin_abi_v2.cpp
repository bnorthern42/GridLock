/**
 * @file test_plugin_abi_v2.cpp
 * @brief Secondary ABI v2.0 tests: keymap trie chords, canvas panel commands, workspace trust,
 *        MCP plugin vtable/reserved slots, and v0.17 folding/inlay/snippet/split-pane hooks.
 */

#include <cstddef>
#include <cstdint>
#include <cstring>

#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/managers/ConfigManager.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/autocmds/AutocmdDispatcher.hpp"
#include "core/plugins/buffers/BufferExtensionStore.hpp"
#include "core/plugins/keymaps/CommandRegistry.hpp"
#include "core/plugins/keymaps/KeymapTrieEngine.hpp"
#include "core/plugins/ui_surfaces/DeclarativeUiRegistry.hpp"
#include "gridlock/plugin_api.h"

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
};

QTEST_MAIN(TestPluginAbiV2)
#include "test_plugin_abi_v2.moc"
