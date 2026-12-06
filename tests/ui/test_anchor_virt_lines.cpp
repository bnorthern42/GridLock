/**
 * @file test_anchor_virt_lines.cpp
 * @brief Unit, offscreen viewport/gutter, C99 ABI v2.0, and LuaJIT `gl.marks` tests for `virt_lines`.
 */

#include "core/editor/AnchorStore.hpp"
#include "core/editor/BufferEngine.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/buffers/BufferExtensionStore.hpp"
#include "gridlock/plugin_api.h"
#include "ui/editor/EditorGutter.hpp"
#include "ui/editor/EditorViewport.hpp"

#include <QImage>
#include <QLibrary>
#include <QPainter>
#include <QScrollBar>
#include <QtTest/QtTest>

#include <cmath>
#include <string>
#include <vector>

using gridlock::core::editor::AnchorId;
using gridlock::core::editor::BufferEngine;
using gridlock::core::editor::VirtualLine;
using gridlock::core::editor::VirtualTextChunk;
using gridlock::core::plugins::BufferExtensionStore;
using gridlock::core::plugins::PluginBindingContext;
using gridlock::core::plugins::PluginHostBridge;
using gridlock::ui::editor::EditorGutter;
using gridlock::ui::editor::EditorViewport;

class TestAnchorVirtLines : public QObject {
  Q_OBJECT

 private slots:
  void testAnchorStoreStorageAndShiftWithoutMutatingPieceTable() {
    BufferEngine engine("line0\nline1\nline2\nline3\nline4\n");
    const size_t initialLines = engine.line_count();
    const size_t initialBytes = engine.byte_length();
    const size_t line2StartBefore = engine.line_range(2).start_byte;

    std::vector<VirtualLine> block = {
        {{"  for (int i = 0; i < n; ++i) {", "Keyword"}},
        {{"    sum += ", "Comment"}, {"a[i];", "Identifier"}},
        {{"  }", "Keyword"}},
    };
    const AnchorId aid = engine.set_virtual_lines(2, block, 42);
    QVERIFY(aid != 0);

    // PieceTable line count and byte offsets must remain completely untouched.
    QCOMPARE(engine.line_count(), initialLines);
    QCOMPARE(engine.byte_length(), initialBytes);
    QCOMPARE(engine.line_range(2).start_byte, line2StartBefore);

    QCOMPARE(engine.anchors().total_virtual_lines(), static_cast<size_t>(3));
    QVERIFY(engine.anchors().has_virtual_lines());
    QCOMPARE(engine.total_visual_rows(), initialLines + 3);
    QCOMPARE(engine.virtual_lines_on_line(2).size(), static_cast<size_t>(3));

    // Insert 2 real lines above line 2 -> anchor + virt_lines must shift cleanly to line 4.
    engine.replace_range(0, 0, "insertedA\ninsertedB\n");
    QCOMPARE(engine.line_count(), initialLines + 2);
    const auto resolved = engine.anchor_offset(aid);
    QVERIFY(resolved.has_value());
    QCOMPARE(engine.offset_to_point(*resolved).line, static_cast<size_t>(4));
    QCOMPARE(engine.virtual_lines_on_line(2).size(), static_cast<size_t>(0));
    QCOMPARE(engine.virtual_lines_on_line(4).size(), static_cast<size_t>(3));
    QCOMPARE(engine.anchors().total_virtual_lines(), static_cast<size_t>(3));

    // Delete 1 real line above line 4 -> anchor + virt_lines must shift back to line 3.
    const size_t firstLineLen = engine.line_range(0).full_length();
    engine.replace_range(0, firstLineLen, "");
    QCOMPARE(engine.line_count(), initialLines + 1);
    const auto resolvedAfterDel = engine.anchor_offset(aid);
    QVERIFY(resolvedAfterDel.has_value());
    QCOMPARE(engine.offset_to_point(*resolvedAfterDel).line, static_cast<size_t>(3));
    QCOMPARE(engine.virtual_lines_on_line(3).size(), static_cast<size_t>(3));

    // Removing the anchor clears total_virtual_lines back to 0.
    QVERIFY(engine.remove_anchor(aid));
    QCOMPARE(engine.anchors().total_virtual_lines(), static_cast<size_t>(0));
    QVERIFY(!engine.anchors().has_virtual_lines());
    QCOMPARE(engine.total_visual_rows(), engine.line_count());
  }

  void testViewportVisualRowLayoutScrollbarAndUnnumberedGutter() {
    std::string doc;
    for (int i = 0; i < 30; ++i) {
      doc += "int var_" + std::to_string(i) + " = " + std::to_string(i) + ";\n";
    }
    BufferEngine engine(doc);
    EditorViewport viewport(&engine);
    EditorGutter gutter(&viewport, &engine);
    viewport.resize(640, 200);
    viewport.show();
    QVERIFY(QTest::qWaitForWindowExposed(&viewport));

    const int baselineMaxScroll = viewport.verticalScrollBar()->maximum();
    const QRect line5RectBefore = viewport.byte_to_cursor_rect(engine.line_range(5).start_byte);
    const QPoint bp5Before = gutter.breakpoint_click_point(5);

    // Attach 3 virtual lines below real line 2.
    std::vector<VirtualLine> ghost = {
        {{"  // ghost line 1", "Comment"}},
        {{"  return ", "Keyword"}, {"42;", "Number"}},
        {{"  // ghost line 3", "Comment"}},
    };
    const AnchorId aid = engine.set_virtual_lines(2, ghost);
    QVERIFY(aid != 0);
    viewport.refresh_virtual_layout();
    gutter.update();

    // Visual row mapping: lines <= 2 unchanged; lines > 2 shifted down by 3 visual rows.
    QCOMPARE(viewport.buffer_line_to_visual_row(0), static_cast<size_t>(0));
    QCOMPARE(viewport.buffer_line_to_visual_row(2), static_cast<size_t>(2));
    QCOMPARE(viewport.buffer_line_to_visual_row(3), static_cast<size_t>(6));
    QCOMPARE(viewport.buffer_line_to_visual_row(5), static_cast<size_t>(8));
    QCOMPARE(viewport.total_visual_rows(), engine.line_count() + 3);

    // Reverse mapping identifies virtual rows 3, 4, 5 as virtual children of real line 2.
    bool isVirt = false;
    size_t vIdx = 99;
    QCOMPARE(viewport.visual_row_to_buffer_line(2, &isVirt, &vIdx), static_cast<size_t>(2));
    QVERIFY(!isVirt);
    QCOMPARE(viewport.visual_row_to_buffer_line(3, &isVirt, &vIdx), static_cast<size_t>(2));
    QVERIFY(isVirt);
    QCOMPARE(vIdx, static_cast<size_t>(0));
    QCOMPARE(viewport.visual_row_to_buffer_line(5, &isVirt, &vIdx), static_cast<size_t>(2));
    QVERIFY(isVirt);
    QCOMPARE(vIdx, static_cast<size_t>(2));
    QCOMPARE(viewport.visual_row_to_buffer_line(6, &isVirt, &vIdx), static_cast<size_t>(3));
    QVERIFY(!isVirt);

    // Rendered Y-position of line 5 shifts down by exactly 3 * line_height.
    const qreal lineH = viewport.layout_cache().line_height();
    const QRect line5RectAfter = viewport.byte_to_cursor_rect(engine.line_range(5).start_byte);
    QCOMPARE(line5RectAfter.y() - line5RectBefore.y(), static_cast<int>(std::round(3.0 * lineH)));

    // Scrollbar range expands by ~3 * line_height.
    const int expandedMaxScroll = viewport.verticalScrollBar()->maximum();
    QVERIFY2(expandedMaxScroll >= baselineMaxScroll + static_cast<int>(std::floor(3.0 * lineH)) - 1,
             "Vertical scrollbar maximum must expand to cover virt_lines height");

    // Gutter breakpoint click point for line 5 shifts by the exact same 3 visual rows.
    const QPoint bp5After = gutter.breakpoint_click_point(5);
    QCOMPARE(bp5After.y() - bp5Before.y(), static_cast<int>(std::round(3.0 * lineH)));

    // Clicking the gutter on a virtual row (visual row 4 -> inside virt_lines of line 2) must NOT toggle a breakpoint.
    const QPoint virtRowClick(8, static_cast<int>(std::round(viewport.top_padding_px() + 4.5 * lineH)));
    QTest::mouseClick(&gutter, Qt::LeftButton, Qt::NoModifier, virtRowClick);
    QVERIFY(!gutter.has_breakpoint(2));
    QVERIFY(!gutter.has_breakpoint(3));

    // Clicking the gutter on real line 3 (visual row 6) toggles breakpoint on real line 3.
    QTest::mouseClick(&gutter, Qt::LeftButton, Qt::NoModifier, gutter.breakpoint_click_point(3));
    QVERIFY(gutter.has_breakpoint(3));

    // Offscreen paint of both viewport and gutter must succeed cleanly without crash.
    QImage vpImg(viewport.size(), QImage::Format_ARGB32);
    viewport.render(&vpImg);
    QImage gutterImg(gutter.size(), QImage::Format_ARGB32);
    gutter.render(&gutterImg);
  }

  void testC99AbiAndLuaMarksVirtLinesRoundTrip() {
    PluginHostBridge bridge;
    BufferExtensionStore* store = bridge.bufferStore();
    QVERIFY(store != nullptr);

    BufferEngine engine("int main() {\n  return 0;\n}\n");
    const uint64_t bufId =
        store->registerOrUpdateFileBuffer(QStringLiteral("/tmp/virt_lines_test.cpp"),
                                          QString::fromStdString(engine.text()));
    store->bindBufferEngine(bufId, &engine);
    store->setActiveBufferId(bufId);

    PluginBindingContext ctx;
    ctx.bridge = &bridge;
    ctx.numericPluginId = 0x564c0001u;
    ctx.pluginId = QStringLiteral("org.gridlock.test.virtlines");
    ctx.workspaceTrusted = true;
    gridlock_host_api_t hostApi = bridge.makeHostApi(&ctx);
    ctx.boundApi = &hostApi;

    // 1. Direct C99 Plugin ABI v2.0 round-trip (`set_extmark` + `set_extmark_virt_lines` + `get_extmark_virt_lines`).
    QVERIFY(hostApi.buf != nullptr);
    QVERIFY(hostApi.buf->set_extmark_virt_lines != nullptr);
    QVERIFY(hostApi.buf->get_extmark_virt_lines != nullptr);

    uint32_t nsId = 0u;
    QCOMPARE(hostApi.buf->create_namespace(hostApi.host_ctx, "c99.virt", &nsId), GRIDLOCK_OK);
    QVERIFY(nsId != 0u);

    gridlock_extmark_desc_t desc{};
    desc.struct_size = static_cast<uint32_t>(sizeof(desc));
    desc.line = 1u;
    desc.col = 0u;
    desc.virt_text_utf8 = "// ghost";
    desc.virt_text_hl_token_utf8 = "Comment";
    uint32_t extId = 0u;
    QCOMPARE(hostApi.buf->set_extmark(hostApi.host_ctx, bufId, nsId, &desc, &extId), GRIDLOCK_OK);
    QVERIFY(extId != 0u);

    gridlock_virt_chunk_t row0Chunks[2] = {
        {"  for (int i = 0; ", "Keyword"},
        {"i < n; ++i) {", "Comment"},
    };
    gridlock_virt_chunk_t row1Chunks[1] = {{"  }", "Keyword"}};
    gridlock_virt_line_t cLines[2] = {
        {row0Chunks, 2},
        {row1Chunks, 1},
    };
    QCOMPARE(hostApi.buf->set_extmark_virt_lines(hostApi.host_ctx, bufId, nsId, extId, cLines, 2),
             GRIDLOCK_OK);
    QCOMPARE(engine.anchors().total_virtual_lines(), static_cast<size_t>(2));
    QCOMPARE(engine.total_visual_rows(), engine.line_count() + 2);

    char jsonBuf[512]{};
    size_t outLen = 0u;
    QCOMPARE(hostApi.buf->get_extmark_virt_lines(hostApi.host_ctx, bufId, nsId, extId, jsonBuf,
                                                 sizeof(jsonBuf), &outLen),
             GRIDLOCK_OK);
    const QString jsonStr = QString::fromUtf8(jsonBuf, static_cast<qsizetype>(outLen));
    QVERIFY(jsonStr.contains(QStringLiteral("for (int i = 0; ")));
    QVERIFY(jsonStr.contains(QStringLiteral("Keyword")));

    QCOMPARE(hostApi.buf->del_extmark(hostApi.host_ctx, bufId, nsId, extId), GRIDLOCK_OK);
    QCOMPARE(engine.anchors().total_virtual_lines(), static_cast<size_t>(0));

    // 2. LuaJIT `gl.marks.set` / `gl.marks.get` / `gl.marks.del` / `gl.marks.clear` round-trip.
#ifdef GRIDLOCK_LUA_PLUGIN_SO
    QLibrary luaLib(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO));
    QVERIFY2(luaLib.load(), qPrintable(luaLib.errorString()));
    using EvalFn = GridLockStatus (*)(const gridlock_host_api_t*, const char*, const char*, char*, size_t);
    using UnloadFn = void (*)();
    auto evalFn = reinterpret_cast<EvalFn>(luaLib.resolve("gridlock_lua_playground_eval"));
    auto unloadFn = reinterpret_cast<UnloadFn>(luaLib.resolve("gridlock_lua_playground_unload"));
    QVERIFY(evalFn != nullptr && unloadFn != nullptr);

    char errBuf[512]{};
    const std::string luaSetScript =
        "local bid = " + std::to_string(bufId) + "\n"
        "local id = gl.marks.set(bid, 2, 0, {\n"
        "  virt_text = ' // inline',\n"
        "  virt_text_hl = 'Comment',\n"
        "  virt_lines = {\n"
        "    { { '  for (int i = 0; i < n; ++i) {', 'Comment' } },\n"
        "    { { '    acc += ', 'Comment' }, { 'vals[i];', 'Identifier' } },\n"
        "    { { '  }', 'Comment' } },\n"
        "  },\n"
        "})\n"
        "assert(type(id) == 'number' and id > 0, 'gl.marks.set must return extmark id')\n"
        "local got = gl.marks.get(bid, id)\n"
        "assert(got ~= nil and #got.virt_lines == 3, 'gl.marks.get must return 3 virt_lines')\n"
        "assert(got.virt_lines[2][2][1] == 'vals[i];' and got.virt_lines[2][2][2] == 'Identifier')\n";

    QCOMPARE(GRIDLOCK_PLUGIN_ABI_MAJOR, 2u);
    QCOMPARE(GRIDLOCK_PLUGIN_ABI_MINOR, 0u);

    const GridLockStatus setSt =
        evalFn(&hostApi, luaSetScript.c_str(), "virt_lines_lua.lua", errBuf, sizeof(errBuf));
    QVERIFY2(setSt == GRIDLOCK_OK, errBuf);
    QCOMPARE(engine.anchors().total_virtual_lines(), static_cast<size_t>(3));
    QCOMPARE(engine.virtual_lines_on_line(1).size(), static_cast<size_t>(3));
    QCOMPARE(engine.line_count(), static_cast<size_t>(4));  // PieceTable unchanged!

    // Clear via gl.marks.clear(buf) -> zero leaked anchors/virt_lines.
    const std::string luaClearScript =
        "assert(gl.marks.clear(" + std::to_string(bufId) + ") == true)\n";
    QCOMPARE(evalFn(&hostApi, luaClearScript.c_str(), "virt_lines_clear.lua", errBuf, sizeof(errBuf)),
             GRIDLOCK_OK);
    QCOMPARE(engine.anchors().total_virtual_lines(), static_cast<size_t>(0));
    QCOMPARE(engine.total_visual_rows(), engine.line_count());

    unloadFn();
    bridge.notifyPluginUnloading(ctx.numericPluginId, ctx.pluginId);
#endif

    store->unbindBufferEngine(bufId, &engine);
  }
};

int run_anchor_virt_lines(int argc, char** argv) {
  TestAnchorVirtLines tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_anchor_virt_lines.moc"
