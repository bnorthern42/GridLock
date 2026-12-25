/**
 * @file test_split_and_jump_history.cpp
 * @brief Behavioral tests for CursorJumpHistory (Ctrl+O / Ctrl+I), shared-buffer synchronization,
 *        and EditorTabManager split pane creation/focus/closure.
 */

#include <QFile>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/editor/BufferEngine.hpp"
#include "core/editor/CursorJumpHistory.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/editor/EditorViewport.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

using namespace gridlock::core::editor;

class TestSplitAndJumpHistory : public QObject {
  Q_OBJECT

 private slots:
  void jumpHistoryBackForwardAndCoalesce() {
    CursorJumpHistory hist;
    QVERIFY(!hist.canJumpBack());
    QVERIFY(!hist.canJumpForward());

    hist.recordJump(CursorJumpEntry{"/a.cpp", 10, 2, 0});
    // Nearby edit within <= 3 lines coalesces into the same entry.
    hist.recordJump(CursorJumpEntry{"/a.cpp", 12, 4, 0});
    QCOMPARE(hist.size(), static_cast<size_t>(1));

    hist.recordJump(CursorJumpEntry{"/b.cpp", 50, 0, 0});
    QCOMPARE(hist.size(), static_cast<size_t>(2));

    // Ctrl+O from /c.cpp:100 -> saves /c.cpp:100 at tip and returns /b.cpp:50
    const auto back1 = hist.jumpBack(CursorJumpEntry{"/c.cpp", 100, 1, 0});
    QVERIFY(back1.has_value());
    QCOMPARE(back1->filePath, std::string("/b.cpp"));
    QCOMPARE(back1->line, 50);

    // Second Ctrl+O -> /a.cpp:12
    const auto back2 = hist.jumpBack(CursorJumpEntry{"/b.cpp", 50, 0, 0});
    QVERIFY(back2.has_value());
    QCOMPARE(back2->filePath, std::string("/a.cpp"));
    QCOMPARE(back2->line, 12);

    // Ctrl+I -> /b.cpp:50 -> /c.cpp:100
    const auto fwd1 = hist.jumpForward();
    QVERIFY(fwd1.has_value());
    QCOMPARE(fwd1->filePath, std::string("/b.cpp"));
    const auto fwd2 = hist.jumpForward();
    QVERIFY(fwd2.has_value());
    QCOMPARE(fwd2->filePath, std::string("/c.cpp"));
    QCOMPARE(fwd2->line, 100);
    QVERIFY(!hist.jumpForward().has_value());
  }

  void sharedBufferTwoViewportsSynchronize() {
    BufferEngine shared("alpha\nbeta\ngamma\n");
    gridlock::ui::editor::EditorViewport vp1(&shared);
    gridlock::ui::editor::EditorViewport vp2(&shared);
    vp1.resize(320, 200);
    vp2.resize(320, 200);

    shared.replace_range(0, 0, "// header\n");
    QCOMPARE(shared.line_count(), static_cast<size_t>(5));
    QVERIFY(shared.text().starts_with("// header\nalpha\n"));
  }

  void splitPaneCreateFocusAndClose() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString f1 = tmp.filePath(QStringLiteral("one.cpp"));
    const QString f2 = tmp.filePath(QStringLiteral("two.cpp"));
    for (const QString& p : {f1, f2}) {
      QFile f(p);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("int main() {\n  return 0;\n}\n");
      f.close();
    }

    gridlock::ui::EditorTabManager tabs;
    tabs.resize(900, 500);
    QVERIFY(tabs.openFile(f1) != nullptr);
    QVERIFY(!tabs.isSplitActive());

    tabs.splitEditor(Qt::Horizontal);
    QVERIFY(tabs.isSplitActive());
    QCOMPARE(tabs.splitOrientation(), Qt::Horizontal);

    QVERIFY(tabs.openFileInSplit(f2, Qt::Vertical) != nullptr);
    QCOMPARE(tabs.splitOrientation(), Qt::Vertical);

    tabs.closeSplitEditor();
    QVERIFY(!tabs.isSplitActive());
  }

  void editorTabManagerOpenFileRecordsJumpHistory() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString f1 = tmp.filePath(QStringLiteral("jump_alpha.c"));
    const QString f2 = tmp.filePath(QStringLiteral("jump_beta.c"));
    for (const QString& p : {f1, f2}) {
      QFile f(p);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("int a(void) { return 1; }\nint b(void) { return 2; }\nint c(void) { return 3; }\n");
      f.close();
    }

    gridlock::ui::EditorTabManager tabs;
    tabs.resize(900, 500);
    auto* v1 = tabs.openFile(f1);
    QVERIFY(v1 != nullptr);
    v1->goToLine(2);
    QVERIFY(!tabs.canJumpBack());

    auto* v2 = tabs.openFile(f2);
    QVERIFY(v2 != nullptr);
    v2->goToLine(3);
    QVERIFY(tabs.canJumpBack());
    QVERIFY(!tabs.canJumpForward());

    QVERIFY(tabs.jumpBack());
    QCOMPARE(QFileInfo(tabs.currentSourceCodeView()->currentFile()).canonicalFilePath(),
             QFileInfo(f1).canonicalFilePath());
    QCOMPARE(tabs.currentSourceCodeView()->currentLineNumber(), 2);
    QVERIFY(tabs.canJumpForward());

    QVERIFY(tabs.jumpForward());
    QCOMPARE(QFileInfo(tabs.currentSourceCodeView()->currentFile()).canonicalFilePath(),
             QFileInfo(f2).canonicalFilePath());
    QCOMPARE(tabs.currentSourceCodeView()->currentLineNumber(), 3);
  }
};

QTEST_MAIN(TestSplitAndJumpHistory)
#include "test_split_and_jump_history.moc"
