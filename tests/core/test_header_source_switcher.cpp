/**
 * @file test_header_source_switcher.cpp
 * @brief Focused behavioral tests for `HeaderSourceSwitcher`, already-open tab focus, and Vim `:A`/`:AV`/`:AS`.
 */

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "services/editor/HeaderSourceSwitcher.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

using gridlock::services::editor::HeaderSourceSwitcher;

class TestHeaderSourceSwitcher : public QObject {
  Q_OBJECT

 private slots:
  void testSameDirectoryAndIncludeSrcMirrorResolution() {
    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());
    QDir root(wsDir.path());
    QVERIFY(root.mkpath(QStringLiteral("include/gridlock")));
    QVERIFY(root.mkpath(QStringLiteral("src/core")));
    QVERIFY(root.mkpath(QStringLiteral("same")));

    auto touch = [](const QString& path, const QByteArray& content) {
      QFile f(path);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write(content);
    };

    const QString sameHpp = root.filePath(QStringLiteral("same/widget.hpp"));
    const QString sameCpp = root.filePath(QStringLiteral("same/widget.cpp"));
    const QString sameH = root.filePath(QStringLiteral("same/math_util.h"));
    const QString sameC = root.filePath(QStringLiteral("same/math_util.c"));
    const QString incH = root.filePath(QStringLiteral("include/gridlock/foo.h"));
    const QString srcCpp = root.filePath(QStringLiteral("src/core/foo.cpp"));

    touch(sameHpp, "class Widget {};\n");
    touch(sameCpp, "#include \"widget.hpp\"\n");
    touch(sameH, "int add(int a, int b);\n");
    touch(sameC, "#include \"math_util.h\"\n");
    touch(incH, "void foo(void);\n");
    touch(srcCpp, "#include \"gridlock/foo.h\"\n");

    // Same-directory `.hpp` <-> `.cpp` and `.h` <-> `.c` pairing.
    QCOMPARE(HeaderSourceSwitcher::resolveCompanion(sameHpp, wsDir.path(), {}, false),
             QFileInfo(sameCpp).canonicalFilePath());
    QCOMPARE(HeaderSourceSwitcher::resolveCompanion(sameCpp, wsDir.path(), {}, false),
             QFileInfo(sameHpp).canonicalFilePath());
    QCOMPARE(HeaderSourceSwitcher::resolveCompanion(sameH, wsDir.path(), {}, false),
             QFileInfo(sameC).canonicalFilePath());
    QCOMPARE(HeaderSourceSwitcher::resolveCompanion(sameC, wsDir.path(), {}, false),
             QFileInfo(sameH).canonicalFilePath());

    // Mirrored `include/gridlock/foo.h` <-> `src/core/foo.cpp`.
    QCOMPARE(HeaderSourceSwitcher::resolveCompanion(incH, wsDir.path(), {}, false),
             QFileInfo(srcCpp).canonicalFilePath());
    QCOMPARE(HeaderSourceSwitcher::resolveCompanion(srcCpp, wsDir.path(), {}, false),
             QFileInfo(incH).canonicalFilePath());
  }

  void testAlreadyOpenTabFocusAndVimAlternateCommands() {
    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());
    QDir root(wsDir.path());
    const QString hdrPath = root.filePath(QStringLiteral("solver.hpp"));
    const QString srcPath = root.filePath(QStringLiteral("solver.cpp"));
    {
      QFile f1(hdrPath);
      QVERIFY(f1.open(QIODevice::WriteOnly));
      f1.write("struct Solver {};\n");
      QFile f2(srcPath);
      QVERIFY(f2.open(QIODevice::WriteOnly));
      f2.write("#include \"solver.hpp\"\n");
    }

    gridlock::ui::EditorTabManager tabs;
    tabs.resize(800, 480);
    auto* srcView = tabs.openFile(srcPath);
    auto* hdrView = tabs.openFile(hdrPath);
    QVERIFY(srcView != nullptr && hdrView != nullptr);
    QCOMPARE(tabs.count(), 2);

    // Focusing existing tab via switchHeaderSource must NOT duplicate tabs.
    QVERIFY(tabs.switchHeaderSource());
    QCOMPARE(tabs.count(), 2);
    QCOMPARE(QFileInfo(tabs.currentSourceCodeView()->currentFile()).canonicalFilePath(),
             QFileInfo(srcPath).canonicalFilePath());

    // Vim Ex `:A`, `:AV`, `:AS` dispatch cleanly.
    QSignalSpy altSpy(tabs.currentSourceCodeView(),
                      &gridlock::ui::SourceCodeView::switchHeaderSourceRequested);
    QVERIFY(tabs.currentSourceCodeView()->executeExCommand(QStringLiteral(":A")));
    QCOMPARE(altSpy.count(), 1);
    QCOMPARE(altSpy.at(0).at(0).toInt(), 0);
    QCOMPARE(QFileInfo(tabs.currentSourceCodeView()->currentFile()).canonicalFilePath(),
             QFileInfo(hdrPath).canonicalFilePath());

    QVERIFY(tabs.currentSourceCodeView()->executeExCommand(QStringLiteral(":AV")));
    QVERIFY(tabs.isSplitActive());
    QCOMPARE(tabs.splitOrientation(), Qt::Horizontal);

    QVERIFY(tabs.currentSourceCodeView()->executeExCommand(QStringLiteral(":AS")));
    QVERIFY(tabs.isSplitActive());
    QCOMPARE(tabs.splitOrientation(), Qt::Vertical);
  }
};

QTEST_MAIN(TestHeaderSourceSwitcher)
#include "test_header_source_switcher.moc"
