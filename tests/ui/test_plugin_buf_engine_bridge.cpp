/**
 * @file test_plugin_buf_engine_bridge.cpp
 * @brief Offscreen Qt6 tests verifying direct `BufferEngine` and `AnchorStore` binding for
 *        Plugin ABI v2.0 (`gl.buf`, `gl.marks`, extmarks, and `PluginDiagnosticsStore`).
 */

#include "core/plugins/PluginHostBridge.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

#include <QPixmap>
#include <QtTest/QtTest>

#include <cstring>

namespace {

using gridlock::core::plugins::PluginHostBridge;
using gridlock::ui::SourceCodeView;

class PluginBufEngineBridgeTests : public QObject {
  Q_OBJECT

 private slots:
  void testDirectPluginBufReadsAndEditsMutateBufferEngine() {
    PluginHostBridge bridge;
    SourceCodeView view;
    view.resize(680, 380);
    view.setCurrentFile(QStringLiteral("/tmp/plugin_direct.cpp"));
    view.setSourceCode(QStringLiteral(
        "int a = 1;\n"
        "int b = 2;\n"
        "int c = 3;\n"
        "int d = 4;\n"));
    view.show();

    const uint64_t bufId =
        bridge.bufferStore()->registerOrUpdateFileBuffer(view.currentFile(), view.toPlainText());
    view.setBufferId(bufId);
    view.setPluginHostBridge(&bridge);

    const gridlock_host_api_t* api = bridge.hostApi();
    QVERIFY(api != nullptr && api->buf != nullptr);

    uint32_t count = 0u;
    QCOMPARE(api->buf->get_line_count(api->host_ctx, bufId, &count), GRIDLOCK_OK);
    QCOMPARE(count, 5u);  // 4 lines + trailing newline line

    const uint64_t revBefore = view.bufferEngine().revision();
    const char* repl[2] = {"int b = 20;", "int b2 = 21;"};
    QCOMPARE(api->buf->set_lines(api->host_ctx, bufId, 1, 2, repl, 2u), GRIDLOCK_OK);

    // Must mutate BufferEngine directly (without requiring EditorTabManager text reload).
    QVERIFY2(view.bufferEngine().revision() > revBefore,
             "gl.buf.set_lines must mutate the bound BufferEngine directly");
    QVERIFY(view.toPlainText().contains(QStringLiteral("int b = 20;\nint b2 = 21;\n")));

    char lineBuf[256]{};
    size_t outLen = 0u;
    QCOMPARE(api->buf->get_lines(api->host_ctx, bufId, 1, 3, lineBuf, sizeof(lineBuf), &outLen),
             GRIDLOCK_OK);
    QCOMPARE(QString::fromUtf8(lineBuf), QStringLiteral("int b = 20;\nint b2 = 21;"));

    // Cursor & selection directly update BufferEngine::selections().
    QCOMPARE(api->buf->set_cursor(api->host_ctx, bufId, 3u, 4u), GRIDLOCK_OK);
    const auto curPt = view.bufferEngine().offset_to_point(
        view.bufferEngine().selections().primary().active_byte);
    QCOMPARE(curPt.line, size_t{2});
    QCOMPARE(curPt.column, size_t{4});

    uint32_t outLine = 0u, outCol = 0u;
    QCOMPARE(api->buf->get_cursor(api->host_ctx, bufId, &outLine, &outCol), GRIDLOCK_OK);
    QCOMPARE(outLine, 3u);
    QCOMPARE(outCol, 4u);

    QCOMPARE(api->buf->set_selection(api->host_ctx, bufId, 2u, 4u, 2u, 10u), GRIDLOCK_OK);
    char selBuf[128]{};
    uint32_t sl = 0u, sc = 0u, el = 0u, ec = 0u;
    QCOMPARE(api->buf->get_selection(api->host_ctx, bufId, &sl, &sc, &el, &ec,
                                     selBuf, sizeof(selBuf), &outLen),
             GRIDLOCK_OK);
    QCOMPARE(sl, 2u);
    QCOMPARE(sc, 4u);
    QCOMPARE(el, 2u);
    QCOMPARE(ec, 10u);
    QCOMPARE(QString::fromUtf8(selBuf), QStringLiteral("b = 20"));

    const QPixmap shot = view.grab();
    QVERIFY(!shot.isNull());
  }

  void testExtmarksMarksAndDiagnosticsShiftAcrossEditsAndUndoRedo() {
    PluginHostBridge bridge;
    SourceCodeView view;
    view.resize(680, 380);
    view.setCurrentFile(QStringLiteral("/tmp/plugin_anchors.cpp"));
    QString code;
    for (int i = 1; i <= 10; ++i) {
      code += QStringLiteral("int var_%1 = %1;\n").arg(i);
    }
    view.setSourceCode(code);
    view.show();

    const uint64_t bufId =
        bridge.bufferStore()->registerOrUpdateFileBuffer(view.currentFile(), view.toPlainText());
    view.setBufferId(bufId);
    view.setPluginHostBridge(&bridge);

    const gridlock_host_api_t* api = bridge.hostApi();
    uint32_t nsId = 0u;
    QCOMPARE(api->buf->create_namespace(api->host_ctx, "anchor_test", &nsId), GRIDLOCK_OK);
    QVERIFY(nsId != 0u);

    // 1. Extmark on line 5, col 4.
    gridlock_extmark_desc_t desc{};
    desc.struct_size = static_cast<uint32_t>(sizeof(gridlock_extmark_desc_t));
    desc.line = 5u;
    desc.col = 4u;
    desc.sign_text_utf8 = "!";
    desc.virt_text_utf8 = "hot";
    uint32_t extId = 0u;
    QCOMPARE(api->buf->set_extmark(api->host_ctx, bufId, nsId, &desc, &extId), GRIDLOCK_OK);

    // 2. Named mark 'm' on line 6, col 2.
    QCOMPARE(api->marks_regs->set_mark(api->host_ctx, 'm', bufId, 6u, 2u), GRIDLOCK_OK);

    // 3. Plugin diagnostic on line 7, col 4..9.
    gridlock_diagnostic_item_t diag{};
    diag.struct_size = static_cast<uint32_t>(sizeof(gridlock_diagnostic_item_t));
    diag.line = 7u;
    diag.col = 4u;
    diag.end_col = 9u;
    diag.severity = GRIDLOCK_DIAG_WARNING;
    diag.code_utf8 = "MPI001";
    diag.message_utf8 = "rank mismatch";
    QCOMPARE(api->diag->set_diagnostics(api->host_ctx, bufId, nsId, &diag, 1u), GRIDLOCK_OK);

    // Insert 3 lines at the start of line 2 (above lines 5, 6, 7).
    const size_t line2Start = view.bufferEngine().line_range(1).start_byte;
    view.bufferEngine().set_cursor(line2Start);
    view.bufferEngine().insert_text("// ins 1\n// ins 2\n// ins 3\n");

    // Verify all three shifted by +3 lines via AnchorStore.
    const auto extAt8 = bridge.bufferStore()->extmarksInRange(bufId, 8u, 8u);
    QCOMPARE(extAt8.size(), 1);
    QCOMPARE(extAt8.first().line, 8u);
    QCOMPARE(extAt8.first().col, 4u);
    QVERIFY(bridge.bufferStore()->extmarksInRange(bufId, 5u, 5u).isEmpty());

    gridlock_mark_info_t markInfo{};
    markInfo.struct_size = static_cast<uint32_t>(sizeof(gridlock_mark_info_t));
    QCOMPARE(api->marks_regs->get_mark(api->host_ctx, 'm', &markInfo), GRIDLOCK_OK);
    QCOMPARE(markInfo.line, 9u);
    QCOMPARE(markInfo.col, 2u);

    const auto diagsAt10 = bridge.diagnosticsStore()->diagnosticsForBufferLine(bufId, 10u);
    QCOMPARE(diagsAt10.size(), 1);
    QCOMPARE(diagsAt10.first().line, 10u);
    QCOMPARE(diagsAt10.first().col, 4u);
    QCOMPARE(diagsAt10.first().endCol, 9u);
    QVERIFY(bridge.diagnosticsStore()->diagnosticsForBufferLine(bufId, 7u).isEmpty());

    // Undo restores original lines (5, 6, 7).
    QVERIFY(view.bufferEngine().undo());
    QCOMPARE(bridge.bufferStore()->extmarksInRange(bufId, 5u, 5u).size(), 1);
    QCOMPARE(api->marks_regs->get_mark(api->host_ctx, 'm', &markInfo), GRIDLOCK_OK);
    QCOMPARE(markInfo.line, 6u);
    QCOMPARE(bridge.diagnosticsStore()->diagnosticsForBufferLine(bufId, 7u).size(), 1);

    // Redo re-applies +3 shift (8, 9, 10).
    QVERIFY(view.bufferEngine().redo());
    QCOMPARE(bridge.bufferStore()->extmarksInRange(bufId, 8u, 8u).size(), 1);
    QCOMPARE(api->marks_regs->get_mark(api->host_ctx, 'm', &markInfo), GRIDLOCK_OK);
    QCOMPARE(markInfo.line, 9u);
    QCOMPARE(bridge.diagnosticsStore()->diagnosticsForBufferLine(bufId, 10u).size(), 1);
  }

  void testMultiByteUtf8BufAndMarksExactByteOffsets() {
    PluginHostBridge bridge;
    SourceCodeView view;
    view.resize(680, 380);
    view.setCurrentFile(QStringLiteral("/tmp/utf8_physics.cpp"));
    // Each Greek symbol (φ, μ, Ω) is 2 UTF-8 bytes (vs 1 UTF-16 code unit).
    const std::string initialUtf8 =
        "// φ = flux, μ = viscosity, Ω = domain\n"
        "double val = 1.0; // φ_0\n"
        "return val;\n";
    view.setSourceCode(QString::fromUtf8(initialUtf8.data(), static_cast<qsizetype>(initialUtf8.size())));
    view.show();

    const uint64_t bufId =
        bridge.bufferStore()->registerOrUpdateFileBuffer(view.currentFile(), view.toPlainText());
    view.setBufferId(bufId);
    view.setPluginHostBridge(&bridge);

    const gridlock_host_api_t* api = bridge.hostApi();
    QVERIFY(api != nullptr && api->buf != nullptr && api->marks_regs != nullptr);

    // 1. Direct UTF-8 line slice without QString UTF-16 round-trip.
    const std::string directSlice = bridge.bufferStore()->linesSliceUtf8(bufId, 0, 2);
    QCOMPARE(directSlice,
             std::string("// φ = flux, μ = viscosity, Ω = domain\ndouble val = 1.0; // φ_0"));

    // 2. gl.buf.get_lines returns exact UTF-8 bytes.
    char lineBuf[256]{};
    size_t outLen = 0u;
    QCOMPARE(api->buf->get_lines(api->host_ctx, bufId, 0, 1, lineBuf, sizeof(lineBuf), &outLen),
             GRIDLOCK_OK);
    QCOMPARE(std::string(lineBuf, outLen), std::string("// φ = flux, μ = viscosity, Ω = domain"));

    // 3. Place extmark and named mark AFTER the 2-byte UTF-8 'φ' on line 1 (0-based line 0):
    //    "// φ = " is 9 UTF-8 bytes ("// " = 3, "φ" = 2, " = " = 4), so "flux" starts at byte col 9.
    uint32_t nsId = 0u;
    QCOMPARE(api->buf->create_namespace(api->host_ctx, "utf8_marks", &nsId), GRIDLOCK_OK);
    gridlock_extmark_desc_t desc{};
    desc.struct_size = static_cast<uint32_t>(sizeof(gridlock_extmark_desc_t));
    desc.line = 1u;
    desc.col = 9u;  // UTF-8 byte column of 'f' in "flux"
    desc.virt_text_utf8 = "φ-mark";
    uint32_t extId = 0u;
    QCOMPARE(api->buf->set_extmark(api->host_ctx, bufId, nsId, &desc, &extId), GRIDLOCK_OK);
    QCOMPARE(api->marks_regs->set_mark(api->host_ctx, 'u', bufId, 2u, 21u), GRIDLOCK_OK);  // byte col of 'φ' in "// φ_0"

    // 4. Select "φ" on line 1 using exact UTF-8 byte columns [3, 5) and verify get_selection.
    QCOMPARE(api->buf->set_selection(api->host_ctx, bufId, 1u, 3u, 1u, 5u), GRIDLOCK_OK);
    char selBuf[64]{};
    uint32_t sl = 0u, sc = 0u, el = 0u, ec = 0u;
    QCOMPARE(api->buf->get_selection(api->host_ctx, bufId, &sl, &sc, &el, &ec,
                                     selBuf, sizeof(selBuf), &outLen),
             GRIDLOCK_OK);
    QCOMPARE(sl, 1u);
    QCOMPARE(sc, 3u);
    QCOMPARE(el, 1u);
    QCOMPARE(ec, 5u);
    QCOMPARE(std::string(selBuf, outLen), std::string("φ"));

    // 5. Insert multi-byte UTF-8 prefix "/* Δ */ " (9 UTF-8 bytes: "/* " = 3, "Δ" = 2, " */ " = 4)
    //    at byte 0 of line 0 -> extmark at col 9 must shift to exact UTF-8 byte col 18!
    view.bufferEngine().set_cursor(0);
    view.bufferEngine().insert_text("/* Δ */ ");
    const auto extAfter = bridge.bufferStore()->extmarksInRange(bufId, 1u, 1u);
    QCOMPARE(extAfter.size(), 1);
    QCOMPARE(extAfter.first().line, 1u);
    QCOMPARE(extAfter.first().col, 18u);

    // 6. Insert a new UTF-8 line above line 2 via gl.buf.set_lines([1,1)) -> named mark 'u' shifts to line 3, col 21.
    const char* repl[1] = {"// μ_new"};
    QCOMPARE(api->buf->set_lines(api->host_ctx, bufId, 1, 1, repl, 1u), GRIDLOCK_OK);
    gridlock_mark_info_t markInfo{};
    markInfo.struct_size = static_cast<uint32_t>(sizeof(gridlock_mark_info_t));
    QCOMPARE(api->marks_regs->get_mark(api->host_ctx, 'u', &markInfo), GRIDLOCK_OK);
    QCOMPARE(markInfo.line, 3u);
    QCOMPARE(markInfo.col, 21u);

    // 7. Delete extmark and verify removal.
    QCOMPARE(api->buf->del_extmark(api->host_ctx, bufId, nsId, extId), GRIDLOCK_OK);
    QVERIFY(bridge.bufferStore()->extmarksInRange(bufId, 1u, 1u).isEmpty());
  }

  void testTrailingLineDeletionLeavesNoPhantomEmptyLine() {
    PluginHostBridge bridge;
    SourceCodeView view;
    view.setPlainText(QStringLiteral("alpha\nbeta\ngamma"));
    const uint64_t bufId =
        bridge.bufferStore()->registerOrUpdateFileBuffer(QStringLiteral("trailing_del.cpp"),
                                                         view.toPlainText());
    view.setBufferId(bufId);
    view.setPluginHostBridge(&bridge);
    QVERIFY(bufId != GRIDLOCK_INVALID_BUF_ID);

    const gridlock_host_api_t* api = bridge.hostApi();
    QVERIFY(api && api->buf);
    // Delete lines [1, 3) ("beta" and "gamma") -> buffer must become "alpha" (1 line, no trailing newline).
    QCOMPARE(api->buf->set_lines(api->host_ctx, bufId, 1, 3, nullptr, 0u), GRIDLOCK_OK);
    QCOMPARE(view.toPlainText(), QStringLiteral("alpha"));
    QCOMPARE(view.bufferEngine().line_count(), size_t{1});
  }
};

}  // namespace

QTEST_MAIN(PluginBufEngineBridgeTests)
#include "test_plugin_buf_engine_bridge.moc"
