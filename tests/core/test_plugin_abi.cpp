/**
 * @file test_plugin_abi.cpp
 * @brief Substantive ABI v2.0 layout, vtable handshake, and Milestone 1 subsystem contract tests.
 */

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include <QtTest/QtTest>

#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/autocmds/AutocmdDispatcher.hpp"
#include "core/plugins/buffers/BufferExtensionStore.hpp"
#include "core/plugins/core_api/CoreApiSubSystem.hpp"
#include "core/plugins/keymaps/CommandRegistry.hpp"
#include "core/plugins/keymaps/KeymapTrieEngine.hpp"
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

static_assert(offsetof(gridlock_host_api_t, api_version) == 0u);
static_assert(offsetof(gridlock_host_api_t, struct_size) == 4u);
static_assert(offsetof(gridlock_plugin_descriptor_t, api_version) == 0u);
static_assert(offsetof(gridlock_plugin_descriptor_t, struct_size) == 4u);

}  // namespace

class TestPluginAbi : public QObject {
  Q_OBJECT

 private slots:
  void testV2HostVtableAndMilestone1NullSubtables() {
    gridlock::core::plugins::PluginHostBridge bridge;
    gridlock::core::plugins::PluginBindingContext ctx;
    ctx.bridge = &bridge;
    ctx.numericPluginId = 1u;
    ctx.pluginId = QStringLiteral("org.gridlock.test.abi");

    const gridlock_host_api_t api = bridge.makeHostApi(&ctx);
    QCOMPARE(api.api_version, static_cast<uint32_t>(GRIDLOCK_PLUGIN_API_VERSION));
    QCOMPARE(api.struct_size, static_cast<uint32_t>(sizeof(gridlock_host_api_t)));
    QCOMPARE(api.host_ctx, static_cast<void*>(&ctx));

    // Milestone 1 active sub-tables must be populated with valid struct_size headers.
    QVERIFY(api.core != nullptr);
    QCOMPARE(api.core->struct_size, static_cast<uint32_t>(sizeof(gridlock_core_api_t)));
    QVERIFY(api.buf != nullptr);
    QCOMPARE(api.buf->struct_size, static_cast<uint32_t>(sizeof(gridlock_buf_api_t)));
    QVERIFY(api.keymap != nullptr);
    QCOMPARE(api.keymap->struct_size, static_cast<uint32_t>(sizeof(gridlock_keymap_api_t)));
    QVERIFY(api.autocmd != nullptr);
    QCOMPARE(api.autocmd->struct_size, static_cast<uint32_t>(sizeof(gridlock_autocmd_api_t)));

    // Milestone 2 sub-table pointers MUST be NULL in Milestone 1.
    QVERIFY(api.dbg == nullptr);
    QVERIFY(api.ui == nullptr);
    QVERIFY(api.marks_regs == nullptr);
    QVERIFY(api.diag == nullptr);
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

    gridlock_keymap_desc_t emacsKm{sizeof(gridlock_keymap_desc_t), GRIDLOCK_KEYMAP_MODE_GLOBAL,
                                   "C-c m r", "mpi.inspect_ring", "from_emacs", "Emacs", 0u, true, false};
    gridlock_keymap_desc_t vimKm{sizeof(gridlock_keymap_desc_t), GRIDLOCK_KEYMAP_MODE_NORMAL,
                                 "<leader>mr", "mpi.inspect_ring", "from_vim", "Vim", 0u, true, false};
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
    gridlock_autocmd_desc_t h50{sizeof(gridlock_autocmd_desc_t), GRIDLOCK_AUTOCMD_BUF_WRITE_PRE, 50, "*.cpp", "g", false,
                                +[](void* p, const gridlock_autocmd_event_t* ev) -> GridLockStatus {
                                  auto* o = static_cast<OrderState*>(p);
                                  o->priorities.append(50);
                                  o->p50SawVeto = (ev->veto != nullptr && *ev->veto);
                                  return GRIDLOCK_OK;
                                }, &ord};
    gridlock_autocmd_desc_t h10{sizeof(gridlock_autocmd_desc_t), GRIDLOCK_AUTOCMD_BUF_WRITE_PRE, 10, "*.cpp", "g", false,
                                +[](void* p, const gridlock_autocmd_event_t* ev) -> GridLockStatus {
                                  static_cast<OrderState*>(p)->priorities.append(10);
                                  if (ev->veto) *ev->veto = true;
                                  return GRIDLOCK_OK;
                                }, &ord};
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
};

#ifdef GRIDLOCK_PLUGIN_ABI_STANDALONE_MAIN
QTEST_MAIN(TestPluginAbi)
#endif
#include "test_plugin_abi.moc"
