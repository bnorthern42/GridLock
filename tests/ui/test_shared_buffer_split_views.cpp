/**
 * @file test_shared_buffer_split_views.cpp
 * @brief Offscreen Qt6 tests for true split views sharing a single `std::shared_ptr<BufferEngine>`:
 *        live cross-pane edits, atomic `AnchorStore` shifting, independent scroll offsets &
 *        `SelectionSet` cursors, and shared `EditHistory` Undo/Redo.
 */

#include "core/editor/BufferEngine.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

#include <QScrollBar>
#include <QtTest/QtTest>

#include <memory>

using gridlock::core::editor::AnchorCategory;
using gridlock::core::editor::BufferEngine;
using gridlock::core::editor::Gravity;
using gridlock::ui::SourceCodeView;

class TestSharedBufferSplitViews : public QObject {
  Q_OBJECT

 private slots:
  void testSharedBufferEditsAnchorsIndependentCursorsScrollAndUndo() {
    std::string initial;
    for (int i = 0; i < 60; ++i) {
      initial += "int line_" + std::to_string(i) + " = " + std::to_string(i) + ";\n";
    }
    auto sharedEngine = std::make_shared<BufferEngine>(initial);

    SourceCodeView paneA(sharedEngine);
    SourceCodeView paneB(sharedEngine);
    paneA.resize(640, 200);
    paneB.resize(640, 200);
    paneA.show();
    paneB.show();

    QCOMPARE(paneA.sharedBufferEngine().get(), sharedEngine.get());
    QCOMPARE(paneB.sharedBufferEngine().get(), sharedEngine.get());
    QCOMPARE(&paneA.bufferEngine(), &paneB.bufferEngine());

    // Place an AnchorStore marker on line 10 (0-based).
    const size_t line10Start = sharedEngine->line_range(10).start_byte;
    const auto anchorId = sharedEngine->create_anchor(
        line10Start, Gravity::Right, AnchorCategory::Breakpoint, 42);
    QCOMPARE(sharedEngine->offset_to_point(*sharedEngine->anchor_offset(anchorId)).line, size_t{10});

    // Set independent scroll positions and independent cursors in Pane A and Pane B.
    paneA.editorViewport()->verticalScrollBar()->setValue(0);
    paneB.editorViewport()->verticalScrollBar()->setValue(240);
    const int scrollA = paneA.editorViewport()->verticalScrollBar()->value();
    const int scrollB = paneB.editorViewport()->verticalScrollBar()->value();
    QVERIFY(scrollB > scrollA);

    paneA.setCursorByteOffset(0);
    const size_t line20Start = sharedEngine->line_range(20).start_byte;
    paneB.setCursorByteOffset(line20Start);

    QCOMPARE(paneA.cursorByteOffset(), size_t{0});
    QCOMPARE(paneB.cursorByteOffset(), line20Start);

    // Edit in Pane A (insert 2 lines at top) -> Pane B sees updated text immediately,
    // AnchorStore marker shifts from line 10 -> line 12, Pane B's cursor shifts cleanly,
    // and Pane B's scroll position remains independent of Pane A!
    const QString inserted = QStringLiteral("// added 1\n// added 2\n");
    const size_t insBytes = static_cast<size_t>(inserted.toUtf8().size());
    paneA.insertPlainText(inserted);

    QCOMPARE(paneB.lineText(1), QStringLiteral("// added 1"));
    QCOMPARE(paneB.lineText(2), QStringLiteral("// added 2"));
    QCOMPARE(paneA.toPlainText(), paneB.toPlainText());

    const auto shiftedOff = sharedEngine->anchor_offset(anchorId);
    QVERIFY(shiftedOff.has_value());
    QCOMPARE(sharedEngine->offset_to_point(*shiftedOff).line, size_t{12});

    // Pane A cursor moved to end of insertion; Pane B cursor shifted by +insBytes (independent!).
    QCOMPARE(paneA.cursorByteOffset(), insBytes);
    QCOMPARE(paneB.cursorByteOffset(), line20Start + insBytes);
    QCOMPARE(paneB.editorViewport()->verticalScrollBar()->value(), scrollB);

    // Undo in Pane B reverts the shared EditHistory and restores AnchorStore back to line 10!
    paneB.undo();
    QCOMPARE(paneA.lineText(1), QStringLiteral("int line_0 = 0;"));
    QCOMPARE(paneB.lineText(1), QStringLiteral("int line_0 = 0;"));
    QCOMPARE(sharedEngine->offset_to_point(*sharedEngine->anchor_offset(anchorId)).line, size_t{10});
  }
};

QTEST_MAIN(TestSharedBufferSplitViews)
#include "test_shared_buffer_split_views.moc"
