#include <QAction>
#include <QApplication>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QPushButton>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "ScopedEnvGuard.hpp"
#include "core/FileColorHighlightService.hpp"
#include "core/managers/ConfigManager.hpp"
#include "ui/utils/FileColorHighlightUi.hpp"
#include "ui/widgets/explorer/ProjectExplorerWidget.hpp"

namespace {

class ScopedCwdGuard {
public:
  explicit ScopedCwdGuard(const QString& targetDir) : m_prevDir(QDir::currentPath()) {
    m_changed = QDir::setCurrent(targetDir);
  }
  ~ScopedCwdGuard() {
    if (!m_prevDir.isEmpty()) {
      (void)QDir::setCurrent(m_prevDir);
    }
  }
  ScopedCwdGuard(const ScopedCwdGuard&) = delete;
  ScopedCwdGuard& operator=(const ScopedCwdGuard&) = delete;

  [[nodiscard]] bool changed() const noexcept { return m_changed; }

private:
  QString m_prevDir;
  bool m_changed = false;
};

bool writeTextFile(const QString& filePath, const QString& content) {
  const QFileInfo fi(filePath);
  if (!QDir().mkpath(fi.absolutePath())) return false;
  QFile f(filePath);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) return false;
  const QByteArray bytes = content.toUtf8();
  return f.write(bytes) == bytes.size();
}

QString canonicalCleanPath(const QString& path) {
  const QFileInfo fi(path);
  const QString resolved = fi.exists() && !fi.canonicalFilePath().isEmpty()
                               ? fi.canonicalFilePath()
                               : fi.absoluteFilePath();
  return QDir::cleanPath(QDir::fromNativeSeparators(resolved));
}

}  // namespace

class TestExplorerBuildRegAndHighlightRoot : public QObject {
  Q_OBJECT

private slots:
  void testInitialCwdHighlightRoot() {
    QTemporaryDir isolatedHome;
    QVERIFY(isolatedHome.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR", isolatedHome.path().toUtf8());
    const gridlock::ui_test::ScopedEnvGuard xdgCfgGuard("XDG_CONFIG_HOME", isolatedHome.filePath("cfg").toUtf8());
    const gridlock::ui_test::ScopedEnvGuard xdgStateGuard("XDG_STATE_HOME", isolatedHome.filePath("state").toUtf8());
    const gridlock::ui_test::ScopedEnvGuard xdgCacheGuard("XDG_CACHE_HOME", isolatedHome.filePath("cache").toUtf8());

    QTemporaryDir ws1;
    QTemporaryDir ws2;
    QVERIFY(ws1.isValid());
    QVERIFY(ws2.isValid());

    const QString mainCpp = ws1.filePath(QStringLiteral("src/main.cpp"));
    QVERIFY(writeTextFile(mainCpp, QStringLiteral("int main() { return 0; }\n")));

    auto& svc = gridlock::core::FileColorHighlightService::instance();
    const bool prevEnabled = svc.isEnabled();
    struct RestoreHighlightState {
      gridlock::core::FileColorHighlightService& svc;
      bool prevEnabled = false;
      ~RestoreHighlightState() {
        svc.setProjectRoot(QString());
        svc.setEnabled(prevEnabled, false);
      }
    } restoreState{svc, prevEnabled};

    svc.setProjectRoot(QString());
    svc.setEnabled(true, false);
    QVERIFY(svc.projectRoot().isEmpty());

    const ScopedCwdGuard cwdGuard(ws1.path());
    QVERIFY(cwdGuard.changed());

    gridlock::ui::ProjectExplorerWidget explorer;
    QCoreApplication::processEvents();

    const QString expectedWs1 = canonicalCleanPath(ws1.path());
    QCOMPARE(svc.projectRoot(), expectedWs1);
    QCOMPARE(svc.configFilePath(), QDir(expectedWs1).filePath(QStringLiteral(".gridlock/highlighted_files.json")));

    // Constructing the explorer must not eagerly create .gridlock/ or highlighted_files.json.
    QVERIFY(!QFileInfo::exists(QDir(expectedWs1).filePath(QStringLiteral(".gridlock"))));
    QVERIFY(!QFileInfo::exists(svc.configFilePath()));

    // Setting a highlight color persists relative keys into <cwd>/.gridlock/highlighted_files.json.
    svc.setColor(mainCpp, QColor(QStringLiteral("#E06C75")), true);
    QVERIFY(QFileInfo::exists(svc.configFilePath()));

    QFile jsonFile(svc.configFilePath());
    QVERIFY(jsonFile.open(QIODevice::ReadOnly));
    const QJsonDocument doc = QJsonDocument::fromJson(jsonFile.readAll());
    QVERIFY(doc.isObject());
    const QJsonObject colorsObj = doc.object().value(QStringLiteral("colors")).toObject();
    QVERIFY(colorsObj.contains(QStringLiteral("src/main.cpp")));
    QCOMPARE(colorsObj.size(), 1);

    // Manage dialog displays relative path and enables Open Config File.
    gridlock::ui::FileColorHighlightManageDialog manageDlg;
    auto* table = manageDlg.findChild<QTableWidget*>(QStringLiteral("highlightRulesTable"));
    QVERIFY(table != nullptr);
    QCOMPARE(table->rowCount(), 1);
    QCOMPARE(table->item(0, 0)->text(), QStringLiteral("src/main.cpp"));
    auto* openCfgBtn = manageDlg.findChild<QPushButton*>(QStringLiteral("highlightOpenConfigBtn"));
    QVERIFY(openCfgBtn != nullptr);
    QVERIFY(openCfgBtn->isEnabled());

    // Switching workspace via setRootPath updates FileColorHighlightService cleanly.
    explorer.setRootPath(ws2.path());
    const QString expectedWs2 = canonicalCleanPath(ws2.path());
    QCOMPARE(svc.projectRoot(), expectedWs2);
    QVERIFY(!QFileInfo::exists(QDir(expectedWs2).filePath(QStringLiteral(".gridlock"))));
    QVERIFY(QFileInfo::exists(QDir(expectedWs1).filePath(QStringLiteral(".gridlock/highlighted_files.json"))));

    // Constructing another explorer while an explicit valid project root is already set must not clobber it.
    gridlock::ui::ProjectExplorerWidget secondExplorer;
    QCoreApplication::processEvents();
    QCOMPARE(svc.projectRoot(), expectedWs2);
  }

  void testContextMenuRegisterInBuildFileCMakeAndMeson() {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    const QString cmakePath = ws.filePath(QStringLiteral("CMakeLists.txt"));
    const QString mainC = ws.filePath(QStringLiteral("main.c"));
    const QString newKernelC = ws.filePath(QStringLiteral("new_kernel.c"));
    const QString notesTxt = ws.filePath(QStringLiteral("notes.txt"));
    QVERIFY(writeTextFile(cmakePath, QStringLiteral("cmake_minimum_required(VERSION 3.20)\n"
                                                    "project(demo C)\n"
                                                    "add_executable(demo\n"
                                                    "  main.c\n"
                                                    ")\n")));
    QVERIFY(writeTextFile(mainC, QStringLiteral("int main(void) { return 0; }\n")));
    QVERIFY(writeTextFile(newKernelC, QStringLiteral("int kernel(void) { return 42; }\n")));
    QVERIFY(writeTextFile(notesTxt, QStringLiteral("hello\n")));

    gridlock::ui::ProjectExplorerWidget explorer;
    explorer.setRootPath(ws.path());
    QTRY_VERIFY_WITH_TIMEOUT(explorer.modelIndexForFilePath(newKernelC).isValid(), 3000);

    const QModelIndex kernelIdx = explorer.modelIndexForFilePath(newKernelC);
    QMenu menu;
    explorer.populateTreeContextMenu(&menu, kernelIdx);
    auto* regAct = menu.findChild<QAction*>(QStringLiteral("explorerActionRegisterInBuildFile"));
    QVERIFY2(regAct != nullptr, "Expected explorerActionRegisterInBuildFile in context menu for new_kernel.c");
    QVERIFY(regAct->isEnabled());

    regAct->trigger();
    QFile f1(cmakePath);
    QVERIFY(f1.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString afterFirst = QString::fromUtf8(f1.readAll());
    QCOMPARE(afterFirst.count(QStringLiteral("new_kernel.c")), 1);

    // Triggering again must be idempotent (zero duplicate entries).
    regAct->trigger();
    QFile f2(cmakePath);
    QVERIFY(f2.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString afterSecond = QString::fromUtf8(f2.readAll());
    QCOMPARE(afterSecond.count(QStringLiteral("new_kernel.c")), 1);

    // Non-source file must not expose the registration action.
    QTRY_VERIFY_WITH_TIMEOUT(explorer.modelIndexForFilePath(notesTxt).isValid(), 3000);
    QMenu notesMenu;
    explorer.populateTreeContextMenu(&notesMenu, explorer.modelIndexForFilePath(notesTxt));
    QVERIFY(notesMenu.findChild<QAction*>(QStringLiteral("explorerActionRegisterInBuildFile")) == nullptr);

    // Directory must not expose the registration action.
    const QString subDir = ws.filePath(QStringLiteral("sub"));
    QVERIFY(QDir().mkpath(subDir));
    QTRY_VERIFY_WITH_TIMEOUT(explorer.modelIndexForFilePath(subDir).isValid(), 3000);
    QMenu dirMenu;
    explorer.populateTreeContextMenu(&dirMenu, explorer.modelIndexForFilePath(subDir));
    QVERIFY(dirMenu.findChild<QAction*>(QStringLiteral("explorerActionRegisterInBuildFile")) == nullptr);

    // Workspace with no supported build file must not expose the registration action.
    QTemporaryDir noBuildWs;
    QVERIFY(noBuildWs.isValid());
    const QString soloC = noBuildWs.filePath(QStringLiteral("solo.c"));
    QVERIFY(writeTextFile(soloC, QStringLiteral("int solo(void) { return 0; }\n")));
    explorer.setRootPath(noBuildWs.path());
    QTRY_VERIFY_WITH_TIMEOUT(explorer.modelIndexForFilePath(soloC).isValid(), 3000);
    QMenu noBuildMenu;
    explorer.populateTreeContextMenu(&noBuildMenu, explorer.modelIndexForFilePath(soloC));
    QVERIFY(noBuildMenu.findChild<QAction*>(QStringLiteral("explorerActionRegisterInBuildFile")) == nullptr);

    // Meson workspace context menu registration + idempotence.
    QTemporaryDir mesonWs;
    QVERIFY(mesonWs.isValid());
    const QString mesonPath = mesonWs.filePath(QStringLiteral("meson.build"));
    const QString solverCpp = mesonWs.filePath(QStringLiteral("src/solver.cpp"));
    QVERIFY(writeTextFile(mesonPath, QStringLiteral("project('demo', 'cpp')\n"
                                                    "executable('demo',\n"
                                                    "  'src/main.cpp',\n"
                                                    ")\n")));
    QVERIFY(writeTextFile(solverCpp, QStringLiteral("int solve() { return 7; }\n")));
    explorer.setRootPath(mesonWs.path());
    QTRY_VERIFY_WITH_TIMEOUT(explorer.modelIndexForFilePath(solverCpp).isValid(), 3000);

    QSignalSpy registeredSpy(&explorer, &gridlock::ui::ProjectExplorerWidget::buildFileSourceRegistered);
    QMenu mesonMenu;
    explorer.populateTreeContextMenu(&mesonMenu, explorer.modelIndexForFilePath(solverCpp));
    auto* mesonAct = mesonMenu.findChild<QAction*>(QStringLiteral("explorerActionRegisterInBuildFile"));
    QVERIFY(mesonAct != nullptr);
    QVERIFY(mesonAct->isEnabled());
    mesonAct->trigger();
    QCOMPARE(registeredSpy.count(), 1);
    QCOMPARE(registeredSpy.first().at(1).toString(), QStringLiteral("src/solver.cpp"));

    mesonAct->trigger();
    QFile mf(mesonPath);
    QVERIFY(mf.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString mesonText = QString::fromUtf8(mf.readAll());
    QCOMPARE(mesonText.count(QStringLiteral("'src/solver.cpp',")), 1);

    // Multi-build-file workspace: nearest-first discovery + selector hook.
    QTemporaryDir multiWs;
    QVERIFY(multiWs.isValid());
    const QString rootCmake = multiWs.filePath(QStringLiteral("CMakeLists.txt"));
    const QString rootMeson = multiWs.filePath(QStringLiteral("meson.build"));
    const QString subCmake = multiWs.filePath(QStringLiteral("sub/CMakeLists.txt"));
    const QString subKernel = multiWs.filePath(QStringLiteral("sub/k.cpp"));
    QVERIFY(writeTextFile(rootCmake, QStringLiteral("add_executable(root\n  main.cpp\n)\n")));
    QVERIFY(writeTextFile(rootMeson, QStringLiteral("executable('root',\n  'main.cpp',\n)\n")));
    QVERIFY(writeTextFile(subCmake, QStringLiteral("add_library(sub\n  a.cpp\n)\n")));
    QVERIFY(writeTextFile(subKernel, QStringLiteral("int k() { return 1; }\n")));
    explorer.setRootPath(multiWs.path());
    const QStringList candidates = explorer.discoverCandidateBuildFiles(subKernel);
    QCOMPARE(candidates.size(), 3);
    QCOMPARE(candidates.at(0), canonicalCleanPath(subCmake));

    QStringList selectorSaw;
    explorer.setBuildFileSelector([&](const QStringList& opts, const QString&) {
      selectorSaw = opts;
      return canonicalCleanPath(rootMeson);
    });
    QTRY_VERIFY_WITH_TIMEOUT(explorer.modelIndexForFilePath(subKernel).isValid(), 3000);
    QMenu multiMenu;
    explorer.populateTreeContextMenu(&multiMenu, explorer.modelIndexForFilePath(subKernel));
    auto* multiAct = multiMenu.findChild<QAction*>(QStringLiteral("explorerActionRegisterInBuildFile"));
    QVERIFY(multiAct != nullptr);
    QVERIFY(multiAct->text().endsWith(QStringLiteral("...")));
    multiAct->trigger();
    QCOMPARE(selectorSaw.size(), 3);
    QFile rmFile(rootMeson);
    QVERIFY(rmFile.open(QIODevice::ReadOnly | QIODevice::Text));
    QVERIFY(QString::fromUtf8(rmFile.readAll()).contains(QStringLiteral("'sub/k.cpp',")));
  }

  void testInlineCreateRegisterPromptAcceptAndSkip() {
    QTemporaryDir isolatedHome;
    QVERIFY(isolatedHome.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR", isolatedHome.path().toUtf8());

    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    const QString cmakePath = ws.filePath(QStringLiteral("CMakeLists.txt"));
    QVERIFY(writeTextFile(cmakePath, QStringLiteral("cmake_minimum_required(VERSION 3.20)\n"
                                                    "project(demo C)\n"
                                                    "add_executable(demo\n"
                                                    "  main.c\n"
                                                    ")\n")));
    QVERIFY(writeTextFile(ws.filePath(QStringLiteral("main.c")), QStringLiteral("int main(void) { return 0; }\n")));

    // Confirm workspace is untrusted and remains untrusted throughout registration.
    QVERIFY(!gridlock::core::ConfigManager::instance().isWorkspaceTrusted(ws.path()));

    gridlock::ui::ProjectExplorerWidget explorer;
    explorer.resize(320, 420);
    explorer.show();
    explorer.setRootPath(ws.path());
    QCoreApplication::processEvents();

    QStringList promptedRelPaths;
    bool nextAccept = true;
    explorer.setBuildFileRegistrationPrompter([&](const QString& rel, const QString& bf) {
      Q_UNUSED(bf);
      promptedRelPaths.append(rel);
      return nextAccept;
    });

    // Accept path: creating new_kernel.c registers it in CMakeLists.txt.
    explorer.beginInlineCreate(ws.path(), gridlock::ui::ProjectExplorerWidget::InlineCreateKind::SourceFile,
                               QStringLiteral(".c"));
    QVERIFY(explorer.isInlineCreateActive());
    QLineEdit* edit1 = explorer.inlineCreateLineEdit();
    QVERIFY(edit1 != nullptr);
    edit1->setText(QStringLiteral("new_kernel.c"));
    QTest::keyClick(edit1, Qt::Key_Return);
    QCoreApplication::processEvents();

    QVERIFY(QFileInfo::exists(ws.filePath(QStringLiteral("new_kernel.c"))));
    QCOMPARE(promptedRelPaths, QStringList{QStringLiteral("new_kernel.c")});
    {
      QFile f(cmakePath);
      QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
      QCOMPARE(QString::fromUtf8(f.readAll()).count(QStringLiteral("new_kernel.c")), 1);
    }

    // Skip path: creating new_other.c writes the file to disk but leaves CMakeLists.txt untouched.
    nextAccept = false;
    explorer.beginInlineCreate(ws.path(), gridlock::ui::ProjectExplorerWidget::InlineCreateKind::SourceFile,
                               QStringLiteral(".c"));
    QLineEdit* edit2 = explorer.inlineCreateLineEdit();
    QVERIFY(edit2 != nullptr);
    edit2->setText(QStringLiteral("new_other.c"));
    QTest::keyClick(edit2, Qt::Key_Return);
    QCoreApplication::processEvents();

    QVERIFY(QFileInfo::exists(ws.filePath(QStringLiteral("new_other.c"))));
    QCOMPARE(promptedRelPaths, (QStringList{QStringLiteral("new_kernel.c"), QStringLiteral("new_other.c")}));
    {
      QFile f(cmakePath);
      QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
      QVERIFY(!QString::fromUtf8(f.readAll()).contains(QStringLiteral("new_other.c")));
    }

    // Non-source file creation must NOT prompt at all.
    nextAccept = true;
    explorer.beginInlineCreate(ws.path(), gridlock::ui::ProjectExplorerWidget::InlineCreateKind::SourceFile, QString());
    QLineEdit* edit3 = explorer.inlineCreateLineEdit();
    QVERIFY(edit3 != nullptr);
    edit3->setText(QStringLiteral("notes.txt"));
    QTest::keyClick(edit3, Qt::Key_Return);
    QCoreApplication::processEvents();

    QVERIFY(QFileInfo::exists(ws.filePath(QStringLiteral("notes.txt"))));
    QCOMPARE(promptedRelPaths.size(), 2);
    QVERIFY(!gridlock::core::ConfigManager::instance().isWorkspaceTrusted(ws.path()));
  }

  void testPathConfinementAndDirtyBuildFileGuard() {
    QTemporaryDir ws;
    QTemporaryDir outside;
    QVERIFY(ws.isValid());
    QVERIFY(outside.isValid());

    const QString cmakePath = ws.filePath(QStringLiteral("CMakeLists.txt"));
    const QString initialCmake = QStringLiteral("add_executable(demo\n  other_kernel.c\n)\n");
    QVERIFY(writeTextFile(cmakePath, initialCmake));
    const QString outsideFile = outside.filePath(QStringLiteral("secret.c"));
    QVERIFY(writeTextFile(outsideFile, QStringLiteral("int secret(void) { return 1; }\n")));

    gridlock::ui::ProjectExplorerWidget explorer;
    explorer.setRootPath(ws.path());

    QVERIFY(!explorer.registerSourceInBuildFile(cmakePath, QStringLiteral("../outside.c")));
    QVERIFY(!explorer.registerSourceInBuildFile(cmakePath, QStringLiteral("/etc/passwd")));
    QVERIFY(!explorer.registerSourceInBuildFile(cmakePath, QStringLiteral("sub/../../outside.c")));
    QVERIFY(!explorer.registerSourceInBuildFile(cmakePath, QStringLiteral("evil.c\nexecute_process(COMMAND id)")));

    const QString symlinkPath = ws.filePath(QStringLiteral("escape_link.c"));
    if (QFile::link(outsideFile, symlinkPath)) {
      QVERIFY(!explorer.registerSourceInBuildFile(cmakePath, QStringLiteral("escape_link.c")));
    }

    QFile checkFile(cmakePath);
    QVERIFY(checkFile.open(QIODevice::ReadOnly | QIODevice::Text));
    QCOMPARE(QString::fromUtf8(checkFile.readAll()), initialCmake);

    // Substring non-collision: other_kernel.c must not prevent registering kernel.c.
    QVERIFY(explorer.registerSourceInBuildFile(cmakePath, QStringLiteral("kernel.c")));
    QVERIFY(explorer.registerSourceInBuildFile(cmakePath, QStringLiteral("kernel.c")));
    QFile afterKernel(cmakePath);
    QVERIFY(afterKernel.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString content = QString::fromUtf8(afterKernel.readAll());
    QCOMPARE(content.count(QStringLiteral("  kernel.c\n")), 1);

    // Dirty open build-file tab protection: refuse overwrite on disk and emit clear Error feedback.
    QSignalSpy feedbackSpy(&explorer, &gridlock::ui::ProjectExplorerWidget::buildFileRegistrationFeedback);
    explorer.setBuildFileModifiedChecker([](const QString&) { return true; });
    QVERIFY(!explorer.registerSourceInBuildFile(cmakePath, QStringLiteral("dirty_guard.c")));
    QCOMPARE(feedbackSpy.count(), 1);
    QCOMPARE(feedbackSpy.first().at(0).toBool(), false);
    QVERIFY(feedbackSpy.first().at(1).toString().startsWith(QStringLiteral("Error:")));
    QFile afterDirty(cmakePath);
    QVERIFY(afterDirty.open(QIODevice::ReadOnly | QIODevice::Text));
    QVERIFY(!QString::fromUtf8(afterDirty.readAll()).contains(QStringLiteral("dirty_guard.c")));
  }
};

QTEST_MAIN(TestExplorerBuildRegAndHighlightRoot)
#include "test_explorer_build_reg_and_highlight_root.moc"
