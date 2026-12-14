/**
 * @file test_ui_docks_dialogs.cpp
 * @brief Regression tests for StructLayoutDialog/MemView overlays, STAT merged parallel stack,
 *        and OpenMP inspector / ProjectWizard onboarding.
 */

#include "test_ui.hpp"

#include <cstring>
#include <QApplication>
#include <QCheckBox>
#include <QCompleter>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGraphicsView>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollArea>
#include <QSpinBox>
#include <QSplitter>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextLayout>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>

#include "core/hpc/dwarf/DwarfStructLayoutAnalyzer.hpp"
#include "core/mpi/MpiCommunicatorRegistry.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ShortcutManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/dialogs/calculator/ProgrammerCalculatorDialog.hpp"
#include "ui/dialogs/debugger/AttachProcessDialog.hpp"
#include "ui/dialogs/debugger/CheckpointDialog.hpp"
#include "ui/dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "ui/dialogs/debugger/EventPointEditorDialog.hpp"
#include "ui/dialogs/debugger/SignalCatchpointDialog.hpp"
#include "ui/dialogs/debugger/XrefInspectorDialog.hpp"
#include "ui/dialogs/graph/PointerGraphDialog.hpp"
#include "ui/dialogs/graph/PointerGraphNodeItem.hpp"
#include "ui/dialogs/memory/StructLayoutDialog.hpp"
#include "ui/dialogs/plotter/ArrayPlotDialog.hpp"
#include "ui/dialogs/preferences/KeybindingsSettingsPage.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"
#include "ui/dialogs/project/EnvVarsEditorWidget.hpp"
#include "ui/dialogs/project/LaunchConfigDialog.hpp"
#include "ui/dialogs/project/ProjectSettingsDialog.hpp"
#include "ui/dialogs/project/ProjectWizard.hpp"
#include "ui/dialogs/search/CommandPaletteDialog.hpp"
#include "ui/docks/CallStackDockWidget.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/mainwindow/MainWindowInternal.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/views/memory/MemView.hpp"
#include "ui/views/mpi/MpiCartesianGridWidget.hpp"
#include "ui/views/mpi/ServerRackView.hpp"
#include "ui/widgets/mpi/DifferentialGrid.hpp"
#include "ui/widgets/OpenMpInspectorWidget.hpp"
#include "ui/widgets/explorer/ProjectExplorerWidget.hpp"

void TestMainWindowUI::testStructLayoutInspectorAndMemViewOverlay() {
    using namespace gridlock::core::hpc;

    std::vector<StructFieldLayout> fields;
    StructFieldLayout f0; f0.name = QStringLiteral("tag"); f0.typeName = QStringLiteral("uint8_t");
    f0.byteOffset = 0; f0.byteSize = 1; f0.alignment = 1;
    StructFieldLayout f1; f1.name = QStringLiteral("energy"); f1.typeName = QStringLiteral("double");
    f1.byteOffset = 8; f1.byteSize = 8; f1.alignment = 8;
    StructFieldLayout f2; f2.name = QStringLiteral("payload"); f2.typeName = QStringLiteral("char[46]");
    f2.byteOffset = 16; f2.byteSize = 46; f2.alignment = 1;
    StructFieldLayout f3; f3.name = QStringLiteral("velocity"); f3.typeName = QStringLiteral("double");
    f3.byteOffset = 62; f3.byteSize = 8; f3.alignment = 2;  // Straddles 64-byte line 0/1
    fields = {f0, f1, f2, f3};

    const auto report = DwarfStructLayoutAnalyzer::analyzeFromFields(QStringLiteral("Particle"), fields, 72);
    QVERIFY(report.isValid());

    // 1. StructLayoutDialog renders cache-line dividers, padding holes, and greedy packed preview.
    gridlock::ui::StructLayoutDialog dlg;
    dlg.displayReport(report);
    auto* tbl = dlg.findChild<QTableWidget*>(QStringLiteral("structLayoutTable"));
    auto* preview = dlg.findChild<QPlainTextEdit*>(QStringLiteral("structLayoutPackedPreview"));
    QVERIFY(tbl && tbl->rowCount() >= 6);
    QVERIFY(preview != nullptr);

    bool sawLine0 = false;
    bool sawLine1 = false;
    bool sawStraddle = false;
    bool sawHole = false;
    for (int r = 0; r < tbl->rowCount(); ++r) {
        const QString col2 = tbl->item(r, 2) ? tbl->item(r, 2)->text() : QString();
        const QString col3 = tbl->item(r, 3) ? tbl->item(r, 3)->text() : QString();
        if (col2.contains(QStringLiteral("Cache Line 0 [0..63]"))) sawLine0 = true;
        if (col2.contains(QStringLiteral("Cache Line 1 [64..127]"))) sawLine1 = true;
        if (col2.contains(QStringLiteral("L0 -> L1"))) sawStraddle = true;
        if (col3.contains(QStringLiteral("/* XXX 7-byte hole */"))) sawHole = true;
    }
    QVERIFY2(sawLine0 && sawLine1, "Expected 64-byte cache-line boundary divider rows");
    QVERIFY2(sawStraddle, "Expected L0 -> L1 cache-line straddle indicator");
    QVERIFY2(sawHole, "Expected 7-byte compiler alignment padding hole row");
    QVERIFY2(preview->toPlainText().contains(QStringLiteral("struct Particle_packed")), qPrintable(preview->toPlainText()));

    // 2. MemView typed (StructType*)0x... overlay decodes live fields and padding holes into hex dump HTML.
    gridlock::ui::MemView memView;
    std::vector<StructFieldLayout> smallFields = {f0, f1};
    const auto smallReport = DwarfStructLayoutAnalyzer::analyzeFromFields(QStringLiteral("Particle"), smallFields, 16);
    memView.setStructLayoutResolver([smallReport](const QString& typeName) {
        return typeName == QStringLiteral("Particle") ? smallReport : StructLayoutReport{};
    });

    QByteArray memBytes(16, '\0');
    memBytes[0] = static_cast<char>(42);
    const double energyVal = 3.5;
    std::memcpy(memBytes.data() + 8, &energyVal, sizeof(double));
    memView.setMemoryData(QStringLiteral("0x00404000"), memBytes);

    QVERIFY(memView.applyTypedCastExpression(QStringLiteral("(Particle*)0x00404000")));
    QVERIFY(memView.hasTypedStructOverlay());
    const QString html = memView.renderedDumpHtml();
    QVERIFY2(html.contains(QStringLiteral("TYPED OVERLAY:")), qPrintable(html));
    QVERIFY2(html.contains(QStringLiteral("tag")), qPrintable(html));
    QVERIFY2(html.contains(QStringLiteral(">42<")), qPrintable(html));
    QVERIFY2(html.contains(QStringLiteral("energy")), qPrintable(html));
    QVERIFY2(html.contains(QStringLiteral(">3.5<")), qPrintable(html));
    QVERIFY2(html.contains(QStringLiteral("/* XXX 7-byte hole */")), qPrintable(html));

    memView.clearTypedStructOverlay();
    QVERIFY(!memView.hasTypedStructOverlay());
}

void TestMainWindowUI::testMergedParallelStackAndRankSubGroups() {
    auto mkFrame = [](int lvl, const QString& fn, const QString& file, int line, uint64_t addr) {
        StackFrameEntry f;
        f.level = lvl; f.function = fn; f.file = file; f.line = line; f.address = addr;
        return f;
    };

    gridlock::ui::CallStackDockWidget dock;
    const QVector<StackFrameEntry> barrierStack = {
        mkFrame(0, QStringLiteral("MPI_Barrier"), QStringLiteral("/tmp/sim.cpp"), 120, 0x401200ULL),
        mkFrame(1, QStringLiteral("main"), QStringLiteral("/tmp/sim.cpp"), 42, 0x401000ULL)
    };
    const QVector<StackFrameEntry> stragglerStack = {
        mkFrame(0, QStringLiteral("compute_flux"), QStringLiteral("/tmp/sim.cpp"), 88, 0x401100ULL),
        mkFrame(1, QStringLiteral("main"), QStringLiteral("/tmp/sim.cpp"), 42, 0x401000ULL)
    };
    dock.updateParallelRankStack(0, barrierStack);
    dock.updateParallelRankStack(1, barrierStack);
    dock.updateParallelRankStack(2, barrierStack);
    dock.updateParallelRankStack(3, stragglerStack);
    dock.setMergedMode(true);
    QVERIFY(dock.isMergedMode());

    QTreeWidget* tree = dock.mergedTreeWidget();
    QVERIFY(tree != nullptr);
    QCOMPARE(tree->topLevelItemCount(), 1);
    QTreeWidgetItem* mainItem = tree->topLevelItem(0);
    QCOMPARE(mainItem->text(0), QStringLiteral("main"));
    QCOMPARE(mainItem->text(1), QStringLiteral("Ranks 0-3 (4/4)"));
    QVERIFY(!mainItem->text(1).contains(QLatin1Char('#')));
    QCOMPARE(mainItem->childCount(), 2);
    QCOMPARE(mainItem->child(0)->text(0), QStringLiteral("MPI_Barrier"));
    QCOMPARE(mainItem->child(0)->text(1), QStringLiteral("Ranks 0-2 (3/4)"));
    QVERIFY(!mainItem->child(0)->text(1).contains(QLatin1Char('#')));
    QVERIFY2(mainItem->child(0)->toolTip(1).contains(QStringLiteral("Ranks: 0-2")), qPrintable(mainItem->child(0)->toolTip(1)));
    QCOMPARE(mainItem->child(1)->text(0), QStringLiteral("compute_flux"));
    QCOMPARE(mainItem->child(1)->text(1), QStringLiteral("Rank 3 (1/4)"));
    QVERIFY(!mainItem->child(1)->text(1).contains(QLatin1Char('#')));

    // Clicking a merged node emits mergedFrameActivated with representative rank & address.
    QSignalSpy navSpy(&dock, &gridlock::ui::CallStackDockWidget::mergedFrameActivated);
    emit tree->itemClicked(mainItem->child(1), 0);
    QCOMPARE(navSpy.count(), 1);
    const auto navArgs = navSpy.takeFirst();
    QCOMPARE(navArgs.at(0).toInt(), 3);
    QCOMPARE(navArgs.at(3).toInt(), 88);
    QCOMPARE(navArgs.at(4).toULongLong(), 0x401100ULL);

    // Mid-session rank exit removes straggler cleanly without crashing.
    dock.removeParallelRank(3);
    QCOMPARE(tree->topLevelItemCount(), 1);
    QCOMPARE(tree->topLevelItem(0)->text(1), QStringLiteral("Ranks 0-2 (3/3)"));

    // ServerRackView dynamic rank sub-group filtering.
    gridlock::ui::ServerRackView rack;
    rack.resetRanks(4);
    QCOMPARE(rack.visibleRankCount(), 4);
    rack.setRankSubsetFilter(QSet<int>{0, 2});
    QVERIFY(rack.hasRankSubsetFilter());
    QCOMPARE(rack.visibleRankCount(), 2);
    rack.clearRankSubsetFilter();
    QVERIFY(!rack.hasRankSubsetFilter());
    QCOMPARE(rack.visibleRankCount(), 4);
}

void TestMainWindowUI::testOpenMpInspectorAndCallStackCollapsing() {
    using namespace gridlock::core::hpc;

    // 1. OpenMpInspectorWidget renders Parallel Region -> Team -> Thread hierarchy, barriers, and task backtraces.
    const QByteArray mockOmpdJson = R"({
      "api_version": 201811,
      "status": "libompd active",
      "regions": [{
        "id": 1, "name": "stencil_omp._omp_fn.0", "location": "stencil_omp.f90:42",
        "teams": [{
          "team_id": 7, "parallel_level": 1,
          "threads": [
            {"debugger_tid": 1, "os_tid": 3001, "omp_thread_num": 0, "is_master": true, "barrier": "explicit barrier", "function": "stencil_omp._omp_fn.0", "file": "/src/stencil_omp.f90", "line": 58, "address": "0x401200"},
            {"debugger_tid": 2, "os_tid": 3002, "omp_thread_num": 1, "is_master": false, "barrier": "", "function": "stencil_omp._omp_fn.0", "file": "/src/stencil_omp.f90", "line": 51, "address": "0x401180"}
          ]
        }]
      }],
      "tasks": [{
        "task_id": 11, "parent_task_id": 3, "omp_thread_num": 1, "state": "suspended", "label": "omp task update_tile",
        "creation_backtrace": [
          {"function": "enqueue_tiles", "file": "/src/tiles.cpp", "line": 77, "address": "0x402400"}
        ]
      }]
    })";
    const auto snap = OmpdInspector::parseStructuredOmpdJson(mockOmpdJson, true);

    gridlock::ui::OpenMpInspectorWidget ompUi;
    ompUi.displaySnapshot(snap);
    QTreeWidget* regTree = ompUi.regionTreeWidget();
    QTreeWidget* taskTree = ompUi.taskTreeWidget();
    QVERIFY(regTree && taskTree);
    QCOMPARE(regTree->topLevelItemCount(), 1);
    QTreeWidgetItem* regItem = regTree->topLevelItem(0);
    QCOMPARE(regItem->childCount(), 1);
    QTreeWidgetItem* teamItem = regItem->child(0);
    QCOMPARE(teamItem->childCount(), 2);
    QVERIFY2(teamItem->child(0)->text(2).contains(QStringLiteral("BARRIER")), qPrintable(teamItem->child(0)->text(2)));

    QCOMPARE(taskTree->topLevelItemCount(), 1);
    QTreeWidgetItem* taskItem = taskTree->topLevelItem(0);
    QCOMPARE(taskItem->childCount(), 1);

    // Verify signals: Focus Team Thread, Task Creation Frame jump, and Sync Team Threads.
    QSignalSpy focusSpy(&ompUi, &gridlock::ui::OpenMpInspectorWidget::focusThreadRequested);
    QSignalSpy taskSpy(&ompUi, &gridlock::ui::OpenMpInspectorWidget::taskCreationFrameActivated);
    QSignalSpy syncSpy(&ompUi, &gridlock::ui::OpenMpInspectorWidget::syncTeamThreadsRequested);

    regTree->setCurrentItem(teamItem->child(1));
    auto* focusBtn = ompUi.findChild<QPushButton*>(QStringLiteral("openMpFocusThreadBtn"));
    auto* syncBtn = ompUi.findChild<QPushButton*>(QStringLiteral("openMpSyncTeamBtn"));
    QVERIFY(focusBtn && syncBtn);
    focusBtn->click();
    QCOMPARE(focusSpy.count(), 1);
    QCOMPARE(focusSpy.takeFirst().at(0).toInt(), 2);

    syncBtn->click();
    QCOMPARE(syncSpy.count(), 1);
    QCOMPARE(syncSpy.takeFirst().at(0).toULongLong(), 7ULL);

    emit taskTree->itemActivated(taskItem->child(0), 0);
    QCOMPARE(taskSpy.count(), 1);
    QCOMPARE(taskSpy.takeFirst().at(1).toInt(), 77);

    // 1b. Non-OpenMP MPI threads (e.g., PMIx/libevent helpers) must show a clean empty state, not Parallel Region #1.
    QVector<ThreadEntry> pureMpiThreads;
    ThreadEntry m1; m1.threadId = 1; m1.name = QStringLiteral("Thread 1 (LWP 5001)"); m1.isCurrent = true;
    m1.topFrameSummary = QStringLiteral("main at inspection_demo.cpp:14");
    ThreadEntry m2; m2.threadId = 2; m2.name = QStringLiteral("Thread 2 (LWP 5002)");
    m2.topFrameSummary = QStringLiteral("__syscall_cancel_arch");
    ThreadEntry m3; m3.threadId = 4; m3.name = QStringLiteral("Thread 4 (LWP 5004)");
    m3.topFrameSummary = QStringLiteral("__syscall_cancel_arch");
    pureMpiThreads = {m1, m2, m3};
    ompUi.updateFromDebuggerThreads(pureMpiThreads, {}, false, {QStringLiteral("/usr/lib64/libmpi.so.40")});
    QCOMPARE(regTree->topLevelItemCount(), 0);
    QCOMPARE(taskTree->topLevelItemCount(), 0);
    auto* statusBadge = ompUi.findChild<QLabel*>(QStringLiteral("openMpStatusBadge"));
    QVERIFY(statusBadge != nullptr);
    QVERIFY2(statusBadge->text().contains(QStringLiteral("No OpenMP runtime"), Qt::CaseInsensitive),
             qPrintable(statusBadge->text()));
    QVERIFY2(!statusBadge->text().contains(QStringLiteral("3 thread(s)")), qPrintable(statusBadge->text()));

    // 2. CallStackDockWidget Collapse OpenMP Runtime Frames toggle collapses & restores cleanly.
    auto mkFrame = [](int lvl, const QString& fn, const QString& file, int line, uint64_t addr) {
        StackFrameEntry f;
        f.level = lvl; f.function = fn; f.file = file; f.line = line; f.address = addr;
        return f;
    };
    gridlock::ui::CallStackDockWidget csDock;
    const QVector<StackFrameEntry> ompFrames = {
        mkFrame(0, QStringLiteral("stencil_omp._omp_fn.0"), QStringLiteral("/src/stencil_omp.f90"), 51, 0x401200ULL),
        mkFrame(1, QStringLiteral("GOMP_parallel"), QStringLiteral("parallel.c"), 170, 0x7f0100ULL),
        mkFrame(2, QStringLiteral("__kmp_fork_call"), QStringLiteral("kmp_runtime.cpp"), 210, 0x7f0200ULL),
        mkFrame(3, QStringLiteral("main"), QStringLiteral("/src/stencil_omp.f90"), 20, 0x401000ULL)
    };
    csDock.setStackFrames(ompFrames, 0);
    auto* tbl = csDock.findChild<QTableWidget*>(QStringLiteral("callStackTable"));
    QVERIFY(tbl != nullptr);
    QCOMPARE(tbl->rowCount(), 4);

    csDock.setCollapseOpenMpRuntimeFrames(true);
    QVERIFY(csDock.collapseOpenMpRuntimeFrames());
    QCOMPARE(tbl->rowCount(), 3);
    QVERIFY2(tbl->item(1, 1)->text().contains(QStringLiteral("2 OpenMP runtime frames collapsed")),
             qPrintable(tbl->item(1, 1)->text()));

    csDock.setCollapseOpenMpRuntimeFrames(false);
    QCOMPARE(tbl->rowCount(), 4);
    QCOMPARE(tbl->item(1, 1)->text(), QStringLiteral("GOMP_parallel"));

    // 3. Appearance -> Reduced Motion checkbox persists to ConfigManager::reducedMotion().
    gridlock::ui::PreferencesDialog prefsDlg;
    prefsDlg.show();
    QApplication::processEvents();
    auto* reducedCheck = prefsDlg.findChild<QCheckBox*>(QStringLiteral("reducedMotionCheck"));
    QVERIFY(reducedCheck != nullptr);
    auto& cfg = gridlock::core::ConfigManager::instance();
    const bool origReduced = cfg.reducedMotion();
    reducedCheck->setChecked(true);
    prefsDlg.apply();
    QVERIFY(cfg.reducedMotion());
    reducedCheck->setChecked(false);
    prefsDlg.apply();
    QVERIFY(!cfg.reducedMotion());
    cfg.setReducedMotion(origReduced);
    prefsDlg.close();

    // 4. discoverWorkspaceTargets recognizes Fortran .f90 and .F90 entry sources alongside C/C++ main().
    {
        QTemporaryDir fortWs;
        QVERIFY(fortWs.isValid());
        QVERIFY(QDir().mkpath(fortWs.filePath(QStringLiteral("src"))));
        const QString f90Lower = fortWs.filePath(QStringLiteral("src/stencil.f90"));
        const QString f90Upper = fortWs.filePath(QStringLiteral("src/helmholtz.F90"));
        for (const auto& [p, prog] : {std::pair{f90Lower, "stencil_prog"}, std::pair{f90Upper, "helmholtz_prog"}}) {
            QFile f(p);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write(QStringLiteral("program %1\n  implicit none\nend program %1\n").arg(QLatin1String(prog)).toUtf8());
        }
        QStringList elfs, srcs;
        gridlock::ui::discoverWorkspaceTargets(fortWs.path(), &elfs, &srcs);
        QCOMPARE(srcs.size(), 2);
    }

    // 5. Split-pane ProjectWizard template switching, live path synthesis, validation, Ctrl+Shift+N, and MainWindow onboarding.
    {
        QTemporaryDir baseProjectsDir;
        QVERIFY(baseProjectsDir.isValid());

        gridlock::ui::dialogs::ProjectWizard wiz;
        auto* baseEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardBaseLocationEdit"));
        auto* nameEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardProjectNameEdit"));
        auto* wsEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardWorkspaceDirEdit"));
        auto* createBtn = wiz.findChild<QPushButton*>(QStringLiteral("wizardCreateProjectBtn"));
        auto* previewEdit = wiz.findChild<QPlainTextEdit*>(QStringLiteral("wizardFilesPreviewEdit"));
        QVERIFY(baseEdit && nameEdit && wsEdit && createBtn && previewEdit);

        baseEdit->setText(baseProjectsDir.path());
        nameEdit->setText(QStringLiteral("Wave Solver 3D"));
        QCOMPARE(wsEdit->text(), baseProjectsDir.filePath(QStringLiteral("wave_solver_3d")));
        QVERIFY(createBtn->isEnabled());
        QVERIFY(previewEdit->toPlainText().contains(QStringLiteral("CMakeLists.txt")));

        wiz.setSelectedTemplate(gridlock::core::ProjectTemplateId::MpiFortran);
        wiz.setSelectedBuildSystem(gridlock::core::BuildSystemKind::Meson);
        QVERIFY(previewEdit->toPlainText().contains(QStringLiteral("src/main.f90")));
        QVERIFY(previewEdit->toPlainText().contains(QStringLiteral("meson.build")));

        // ExistingBinarySlurm disables Create Project until a real binary path is provided.
        wiz.setSelectedTemplate(gridlock::core::ProjectTemplateId::ExistingBinarySlurm);
        QVERIFY(!createBtn->isEnabled());

        auto& mw = gridlock::tests::acquireSharedMainWindow(1440, 900);
        mw.show();
        QApplication::processEvents();

        auto* newProjAct = mw.findChild<QAction*>(QStringLiteral("file.new_project"));
        QVERIFY(newProjAct != nullptr);
        QCOMPARE(newProjAct->shortcut(), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));
        QCOMPARE(gridlock::core::ShortcutManager::instance().shortcutForAction(QStringLiteral("file.new_project")),
                 QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));

        gridlock::ui::CommandPaletteDialog cp(&mw);
        cp.populateFromMainWindow(&mw);
        cp.openWithPrefix(QStringLiteral(">New Project"));
        QVERIFY(cp.resultCount() > 0);
        QCOMPARE(cp.resultItemAt(0).badge, QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N).toString(QKeySequence::NativeText));
        cp.close();

        QTimer::singleShot(0, [&baseProjectsDir]() {
            for (QWidget* top : QApplication::topLevelWidgets()) {
                if (auto* dlg = qobject_cast<gridlock::ui::dialogs::ProjectWizard*>(top)) {
                    dlg->findChild<QLineEdit*>(QStringLiteral("wizardBaseLocationEdit"))->setText(baseProjectsDir.path());
                    dlg->findChild<QLineEdit*>(QStringLiteral("wizardProjectNameEdit"))->setText(QStringLiteral("onboard_mpi"));
                    dlg->findChild<QSpinBox*>(QStringLiteral("wizardRanksSpin"))->setValue(6);
                    dlg->accept();
                }
            }
        });
        newProjAct->trigger();
        QApplication::processEvents();

        const QString expectedRoot = QFileInfo(baseProjectsDir.filePath(QStringLiteral("onboard_mpi"))).canonicalFilePath();
        QCOMPARE(mw.activeWorkspaceDirectory(), expectedRoot);
        QVERIFY(!mw.isDebugSessionActive());
        QVERIFY(mw.projectExplorerWidget() && mw.projectExplorerWidget()->rootPath() == expectedRoot);
        QVERIFY(mw.sourceCodeView() && mw.sourceCodeView()->currentFile().endsWith(QStringLiteral("/src/main.cpp")));
        QVERIFY(!mw.sourceCodeView()->breakpoints().isEmpty());
        mw.hide();
    }
}

void TestMainWindowUI::testStructLayoutDialogChromeCloseAndAutocomplete() {
    gridlock::ui::StructLayoutDialog dlg;
    dlg.show();
    QApplication::processEvents();

    // 1. Standard window chrome (never frameless) with title bar and close button hint.
    const Qt::WindowFlags flags = dlg.windowFlags();
    QVERIFY(!(flags & Qt::FramelessWindowHint));
    QVERIFY(flags & Qt::WindowTitleHint);
    QVERIFY(flags & Qt::WindowCloseButtonHint);
    QVERIFY(!dlg.windowTitle().trimmed().isEmpty());

    // 2. Explicit visible clickable Close button (#structLayoutCloseBtn).
    auto* closeBtn = dlg.findChild<QPushButton*>(QStringLiteral("structLayoutCloseBtn"));
    QVERIFY2(closeBtn != nullptr, "StructLayoutDialog must expose #structLayoutCloseBtn");
    QVERIFY(closeBtn->isVisible());

    // 3. Case-insensitive QCompleter type autocomplete on the Struct / Class input.
    auto* nameEdit = dlg.findChild<QLineEdit*>(QStringLiteral("structLayoutNameEdit"));
    QVERIFY(nameEdit != nullptr);
    dlg.setAvailableTypes({QStringLiteral("DeeplyNested"), QStringLiteral("Particle"),
                           QStringLiteral("HaloExchangeBuffer"), QStringLiteral("GridCell"),
                           QStringLiteral("Particle")});
    QCompleter* comp = nameEdit->completer();
    QVERIFY2(comp != nullptr, "Struct / Class QLineEdit must attach a QCompleter");
    QCOMPARE(comp->caseSensitivity(), Qt::CaseInsensitive);
    QCOMPARE(comp->filterMode(), Qt::MatchContains);

    comp->setCompletionPrefix(QStringLiteral("deep"));
    QCOMPARE(comp->completionCount(), 1);
    QCOMPARE(comp->currentCompletion(), QStringLiteral("DeeplyNested"));

    comp->setCompletionPrefix(QStringLiteral("Part"));
    QCOMPARE(comp->completionCount(), 1);
    QCOMPARE(comp->currentCompletion(), QStringLiteral("Particle"));

    // Selecting a completion populates the input cleanly.
    QMetaObject::invokeMethod(comp, "activated", Q_ARG(QString, QStringLiteral("HaloExchangeBuffer")));
    QApplication::processEvents();
    QCOMPARE(nameEdit->text(), QStringLiteral("HaloExchangeBuffer"));

    // Clicking Close dismisses the dialog cleanly.
    QTest::mouseClick(closeBtn, Qt::LeftButton);
    QApplication::processEvents();
    QVERIFY(!dlg.isVisible());

    // UX-083, UX-084, UX-085, UX-103 & UX-104: PreferencesDialog live theme preview, font-scaled sidebar/controls,
    // CompilerLogHighlighter live polarity refresh, and Docset Auto-Detect status label feedback.
    {
        auto& tm = gridlock::core::ThemeManager::instance();
        const QString origTheme = tm.activeThemeId();
        auto restoreTheme = qScopeGuard([&]() { tm.applyTheme(origTheme, false); });

        tm.applyTheme(QStringLiteral("gridlock_slate"), false);
        const auto lightPal = tm.paletteForTheme(QStringLiteral("daylight_light"));

        gridlock::ui::PreferencesDialog prefs;
        prefs.show();
        QApplication::processEvents();

        auto* catTree = prefs.findChild<QTreeWidget*>(QStringLiteral("preferencesCategoryTree"));
        auto* shellNotice = prefs.findChild<QLabel*>(QStringLiteral("terminalShellRestartNoticeLabel"));
        auto* conflictLbl = prefs.findChild<QLabel*>(QStringLiteral("keybindingsConflictLabel"));
        auto* slurmWarn = prefs.findChild<QLabel*>(QStringLiteral("slurmExperimentalWarningLabel"));
        auto* restartBanner = prefs.findChild<QFrame*>(QStringLiteral("pluginRestartBanner"));
        auto* compilerLog = prefs.findChild<QPlainTextEdit*>(QStringLiteral("pluginCompilerLogView"));
        auto* updateAllBtn = prefs.findChild<QPushButton*>(QStringLiteral("pluginUpdateAllBtn"));
        auto* keyTable = prefs.findChild<QTableWidget*>(QStringLiteral("keybindingsTable"));
        auto* detectZealBtn = prefs.findChild<QPushButton*>(QStringLiteral("docsetDetectZealBtn"));
        auto* detectStatus = prefs.findChild<QLabel*>(QStringLiteral("docsetDetectStatusLabel"));
        QVERIFY(catTree && shellNotice && conflictLbl && slurmWarn && restartBanner &&
                compilerLog && updateAllBtn && keyTable && detectZealBtn && detectStatus);

        // UX-083: Semantic role properties with no frozen inline stylesheets.
        QCOMPARE(shellNotice->property("role").toString(), QStringLiteral("warning"));
        QCOMPARE(conflictLbl->property("role").toString(), QStringLiteral("warning"));
        QCOMPARE(slurmWarn->property("role").toString(), QStringLiteral("error"));
        QVERIFY(shellNotice->styleSheet().isEmpty());
        QVERIFY(conflictLbl->styleSheet().isEmpty());
        QVERIFY(slurmWarn->styleSheet().isEmpty());
        QVERIFY(restartBanner->styleSheet().isEmpty());

        // UX-084: Font-scaled resizable sidebar with visible :focus border ring.
        QVERIFY(catTree->minimumWidth() < catTree->maximumWidth());
        QVERIFY(catTree->styleSheet().contains(QStringLiteral(":focus")));
        QVERIFY(!catTree->styleSheet().contains(QStringLiteral("outline: none")));

        // UX-103: Uncapped plugin primary button height and interactive/scaled shortcut column.
        QVERIFY(!updateAllBtn->styleSheet().contains(QStringLiteral("max-height: 26px")));
        QCOMPARE(keyTable->horizontalHeader()->sectionResizeMode(2), QHeaderView::Interactive);
        QVERIFY(keyTable->columnWidth(2) >= 200);

        // UX-085 & UX-083: Live theme preview updates dialog semantic QSS and CompilerLogHighlighter formats.
        compilerLog->setPlainText(QStringLiteral("==> Building plugin\nerror: failed symbol\nwarning: unused"));
        tm.applyTheme(QStringLiteral("daylight_light"), false);
        QApplication::processEvents();
        QVERIFY(prefs.styleSheet().contains(lightPal.mutedTextHex, Qt::CaseInsensitive));
        QVERIFY(prefs.styleSheet().contains(lightPal.warningHex, Qt::CaseInsensitive));
        QVERIFY(prefs.styleSheet().contains(lightPal.errorHex, Qt::CaseInsensitive));
        QVERIFY(prefs.styleSheet().contains(lightPal.warningBgHex, Qt::CaseInsensitive));

        const QTextBlock stepBlk = compilerLog->document()->findBlockByNumber(0);
        const QTextBlock errBlk = compilerLog->document()->findBlockByNumber(1);
        const QTextBlock warnBlk = compilerLog->document()->findBlockByNumber(2);
        QVERIFY(stepBlk.layout() && !stepBlk.layout()->formats().isEmpty());
        QVERIFY(errBlk.layout() && !errBlk.layout()->formats().isEmpty());
        QVERIFY(warnBlk.layout() && !warnBlk.layout()->formats().isEmpty());
        QCOMPARE(stepBlk.layout()->formats().first().format.foreground().color(), QColor(lightPal.infoHex));
        QCOMPARE(errBlk.layout()->formats().first().format.foreground().color(), QColor(lightPal.errorHex));
        QCOMPARE(warnBlk.layout()->formats().first().format.foreground().color(), QColor(lightPal.warningHex));

        // UX-104: Clicking Auto-Detect Zeal Docsets always surfaces visible status text.
        detectZealBtn->click();
        QApplication::processEvents();
        QVERIFY(!detectStatus->isHidden());
        QVERIFY(!detectStatus->text().trimmed().isEmpty());
        prefs.reject();
    }

    // UX-086, UX-087 & UX-105: ProjectSettingsDialog & LaunchConfigDialog QScrollArea + responsive sizing,
    // plus EnvVarsEditorWidget KEY=VALUE auto-split and Remove button gating.
    {
        QTemporaryDir wsDir;
        QVERIFY(wsDir.isValid());

        gridlock::ui::ProjectSettingsDialog psDlg;
        QVERIFY(psDlg.minimumWidth() <= 560 && psDlg.minimumHeight() <= 420);
        auto* psScroll = psDlg.findChild<QScrollArea*>(QStringLiteral("projectSettingsScrollArea"));
        auto* openCalcBtn = psDlg.findChild<QPushButton*>(QStringLiteral("openProgrammerCalculatorBtn"));
        auto* calcWidthCombo = psDlg.findChild<QComboBox*>(QStringLiteral("calcDefaultWidthCombo"));
        QVERIFY(psScroll && psScroll->widgetResizable() && openCalcBtn && calcWidthCombo);
        QVERIFY(!psDlg.styleSheet().contains(QStringLiteral("max-height: 24px")));
        psDlg.resize(560, 440);
        psDlg.show();
        QApplication::processEvents();
        QVERIFY2(openCalcBtn->geometry().top() >= calcWidthCombo->geometry().bottom() - 2,
                 "Programmer's Calculator launch button must sit on a second row so 560px widths do not overflow");
        psDlg.reject();

        gridlock::ui::LaunchConfigDialog lcDlg(wsDir.path());
        QVERIFY(lcDlg.minimumWidth() <= 680 && lcDlg.minimumHeight() <= 480);
        auto* lcScroll = lcDlg.findChild<QScrollArea*>(QStringLiteral("launchConfigFormScrollArea"));
        QVERIFY(lcScroll && lcScroll->widgetResizable());
        QVERIFY(!lcDlg.styleSheet().contains(QStringLiteral("max-height: 24px")));
        lcDlg.reject();

        gridlock::ui::EnvVarsEditorWidget envEd;
        auto* envTable = envEd.findChild<QTableWidget*>(QStringLiteral("envVarsTable"));
        auto* addBtn = envEd.findChild<QPushButton*>(QStringLiteral("envVarsAddBtn"));
        auto* removeBtn = envEd.findChild<QPushButton*>(QStringLiteral("envVarsRemoveBtn"));
        auto* valLbl = envEd.findChild<QLabel*>(QStringLiteral("envVarsValidationLabel"));
        QVERIFY(envTable && addBtn && removeBtn && valLbl);
        QVERIFY(!removeBtn->isEnabled());
        addBtn->click();
        QCOMPARE(envTable->rowCount(), 1);
        QVERIFY(removeBtn->isEnabled());
        envTable->item(0, 0)->setText(QStringLiteral("OMP_NUM_THREADS=8"));
        QCOMPARE(envTable->item(0, 0)->text(), QStringLiteral("OMP_NUM_THREADS"));
        QCOMPARE(envTable->item(0, 1)->text(), QStringLiteral("8"));
        QCOMPARE(envEd.environmentMap().value(QStringLiteral("OMP_NUM_THREADS")), QStringLiteral("8"));
        QVERIFY(valLbl->isHidden());

        envTable->item(0, 0)->setText(QStringLiteral("=bad_key"));
        QVERIFY(!valLbl->isHidden());
        removeBtn->click();
        QCOMPARE(envTable->rowCount(), 0);
        QVERIFY(!removeBtn->isEnabled());
    }

    // UX-090, UX-106, UX-107: XrefInspectorDialog theme-aware colors, keyboard activation, footer Close,
    // empty-state hints, and ConditionalBreakpointDialog "Default Staged" feedback + unconditional clamping.
    {
        auto& tm = gridlock::core::ThemeManager::instance();
        const QString savedTheme = tm.activeThemeId();
        auto restoreTheme = qScopeGuard([&tm, savedTheme]() { tm.applyTheme(savedTheme, false); });
        const auto lightPal = gridlock::core::ThemeManager::paletteForTheme(QStringLiteral("daylight_light"));

        gridlock::ui::XrefInspectorDialog xrefDlg;
        xrefDlg.show();
        QApplication::processEvents();

        auto* inTable = xrefDlg.findChild<QTableWidget*>(QStringLiteral("xrefIncomingTable"));
        auto* outTable = xrefDlg.findChild<QTableWidget*>(QStringLiteral("xrefOutgoingTable"));
        QVERIFY(inTable != nullptr && outTable != nullptr);
        QVERIFY(!inTable->property("emptyStateText").toString().isEmpty());
        QVERIFY(!outTable->property("emptyStateText").toString().isEmpty());

        auto* footerBox = xrefDlg.findChild<QDialogButtonBox*>(QStringLiteral("xrefInspectorFooterBox"));
        QVERIFY(footerBox != nullptr);
        QPushButton* closeBtn = footerBox->button(QDialogButtonBox::Close);
        QVERIFY(closeBtn != nullptr);

        QVector<gridlock::ui::XrefRecord> incoming;
        gridlock::ui::XrefRecord inRec;
        inRec.type = QStringLiteral("CALL");
        inRec.fromAddress = 0x401000;
        inRec.toAddress = 0x402000;
        inRec.instructionText = QStringLiteral("call 0x402000");
        incoming.append(inRec);

        QVector<gridlock::ui::XrefRecord> outgoing;
        gridlock::ui::XrefRecord outRec;
        outRec.type = QStringLiteral("JMP");
        outRec.fromAddress = 0x402000;
        outRec.toAddress = 0x403000;
        outRec.instructionText = QStringLiteral("jmp 0x403000");
        outgoing.append(outRec);

        xrefDlg.setXrefs(incoming, outgoing);
        tm.applyTheme(QStringLiteral("daylight_light"), false);
        QApplication::processEvents();
        QCOMPARE(inTable->item(0, 0)->foreground().color(), QColor(lightPal.warningHex));
        QCOMPARE(outTable->item(0, 0)->foreground().color(), QColor(lightPal.infoHex));

        QSignalSpy actSpy(&xrefDlg, &gridlock::ui::XrefInspectorDialog::addressActivated);
        emit inTable->cellActivated(0, 0);
        QCOMPARE(actSpy.count(), 1);
        QCOMPARE(actSpy.first().first().toULongLong(), uint64_t{0x401000});

        closeBtn->click();
        QCOMPARE(xrefDlg.result(), int(QDialog::Rejected));

        gridlock::ui::ConditionalBreakpointDialog bpDlg(QStringLiteral("rank == 0"));
        bpDlg.positionNearAnchor(QPoint(50000, 50000));
        if (QScreen* scr = QGuiApplication::primaryScreen(); scr && scr->availableGeometry().isValid()) {
            const QRect avail = scr->availableGeometry();
            QVERIFY(bpDlg.pos().x() <= avail.right());
            QVERIFY(bpDlg.pos().y() <= avail.bottom());
            QVERIFY(bpDlg.pos().x() >= avail.left());
            QVERIFY(bpDlg.pos().y() >= avail.top());
        }
        auto* makeDefBtn = bpDlg.findChild<QPushButton*>(QStringLiteral("makeDefaultScopeBtn"));
        QVERIFY(makeDefBtn != nullptr);
        makeDefBtn->click();
        QCOMPARE(makeDefBtn->text(), QStringLiteral("Default Staged"));
        QVERIFY(bpDlg.styleSheet().contains(gridlock::core::ThemeManager::codeFontCssStack()));
    }

    // UX-091, UX-092, UX-093, UX-116: Async /proc attach scan + empty state, idle CheckpointDialog
    // gating + themeModeChanged, SignalCatchpointDialog Enter submit + scroll area, and standardized QDialogButtonBox footers.
    {
        auto& tm = gridlock::core::ThemeManager::instance();
        const QString savedTheme = tm.activeThemeId();
        auto restoreTheme = qScopeGuard([&tm, savedTheme]() { tm.applyTheme(savedTheme, false); });
        const auto lightPal = gridlock::core::ThemeManager::paletteForTheme(QStringLiteral("daylight_light"));

        // UX-091: AttachProcessDialog async /proc scan, 0-match empty state, and Copy sysctl Fix feedback.
        QTemporaryDir fakeProc;
        QVERIFY(fakeProc.isValid());
        const QString fakeSysctl = fakeProc.filePath(QStringLiteral("ptrace_scope"));
        { QFile f(fakeSysctl); QVERIFY(f.open(QIODevice::WriteOnly)); f.write("1\n"); }
        gridlock::ui::AttachProcessDialog attachDlg(nullptr, fakeProc.path(), fakeSysctl);
        QTRY_VERIFY_WITH_TIMEOUT(!attachDlg.isScanningProcesses(), 3000);
        auto* attachTree = attachDlg.findChild<QTreeWidget*>(QStringLiteral("attachProcessTree"));
        auto* attachFilter = attachDlg.findChild<QLineEdit*>(QStringLiteral("attachProcessFilterEdit"));
        auto* attachBtn = attachDlg.findChild<QPushButton*>(QStringLiteral("attachSelectedBtn"));
        auto* copySysctlBtn = attachDlg.findChild<QPushButton*>(QStringLiteral("attachCopySysctlFixBtn"));
        QVERIFY(attachTree && attachFilter && attachBtn && copySysctlBtn);
        attachFilter->setText(QStringLiteral("__nomatch_xyz__"));
        QVERIFY(attachTree->property("emptyStateText").toString().contains(QStringLiteral("__nomatch_xyz__")));
        QVERIFY(!attachBtn->isEnabled() && !attachBtn->toolTip().isEmpty());
        copySysctlBtn->click();
        QCOMPARE(copySysctlBtn->text(), QStringLiteral("Copied!"));

        // UX-092 & UX-116: Idle CheckpointDialog disables Create, refreshes on themeModeChanged, and uses QDialogButtonBox.
        gridlock::ui::CheckpointDialog cpDlg(nullptr);
        auto* cpCreateBtn = cpDlg.findChild<QPushButton*>(QStringLiteral("createCheckpointBtn"));
        auto* cpFooterBox = cpDlg.findChild<QDialogButtonBox*>(QStringLiteral("checkpointFooterBox"));
        QVERIFY(cpCreateBtn && cpFooterBox && cpFooterBox->button(QDialogButtonBox::Close));
        QVERIFY(!cpCreateBtn->isEnabled() && !cpCreateBtn->toolTip().isEmpty());
        QVERIFY(!cpDlg.createCheckpointNow(false));
        QVERIFY(!cpDlg.checkpointTable()->property("emptyStateText").toString().isEmpty());
        tm.applyTheme(QStringLiteral("daylight_light"), false);
        QApplication::processEvents();
        QVERIFY(cpDlg.styleSheet().contains(lightPal.canvasHex, Qt::CaseInsensitive));

        // UX-093 & UX-116: SignalCatchpointDialog Enter adds catchpoint without closing, scrolls form, and uses QDialogButtonBox.
        gridlock::ui::SignalCatchpointDialog sigDlg(nullptr);
        auto* sigFooterBox = sigDlg.findChild<QDialogButtonBox*>(QStringLiteral("signalDialogFooterBox"));
        auto* sigCloseBtn = sigFooterBox ? sigFooterBox->button(QDialogButtonBox::Close) : nullptr;
        auto* catchScroll = sigDlg.findChild<QScrollArea*>(QStringLiteral("catchpointFormScrollArea"));
        auto* cppRegexEdit = sigDlg.findChild<QLineEdit*>(QStringLiteral("cppRegexEdit"));
        QVERIFY(sigFooterBox && sigCloseBtn && !sigCloseBtn->autoDefault() && catchScroll && catchScroll->widgetResizable() && cppRegexEdit);
        cppRegexEdit->setText(QStringLiteral("std::runtime_error"));
        emit cppRegexEdit->returnPressed();
        QCOMPARE(sigDlg.catchpoints().size(), 1);
        QVERIFY(sigDlg.styleSheet().contains(lightPal.canvasHex, Qt::CaseInsensitive));

        // UX-116: Remaining dialogs expose standardized QDialogButtonBox footers.
        gridlock::ui::PointerGraphDialog pgDlg(nullptr);
        auto* pgFooter = pgDlg.findChild<QDialogButtonBox*>(QStringLiteral("pointerGraphFooterBox"));
        QVERIFY(pgFooter && pgFooter->button(QDialogButtonBox::Close));

        gridlock::ui::ArrayPlotDialog apDlg(nullptr);
        auto* apFooter = apDlg.findChild<QDialogButtonBox*>(QStringLiteral("arrayPlotFooterBox"));
        QVERIFY(apFooter && apFooter->button(QDialogButtonBox::Close));

        gridlock::ui::ProgrammerCalculatorDialog calcDlg;
        auto* calcFooter = calcDlg.findChild<QDialogButtonBox*>(QStringLiteral("calcFooterBox"));
        QVERIFY(calcFooter && calcFooter->button(QDialogButtonBox::Close));

        gridlock::ui::EventPointEditorDialog epDlg;
        auto* epFooter = epDlg.findChild<QDialogButtonBox*>(QStringLiteral("eventPointFooterBox"));
        QVERIFY(epFooter && epFooter->button(QDialogButtonBox::Ok) && epFooter->button(QDialogButtonBox::Cancel));

        gridlock::ui::StructLayoutDialog slDlg;
        auto* slFooter = slDlg.findChild<QDialogButtonBox*>(QStringLiteral("structLayoutFooterBox"));
        QVERIFY(slFooter && slFooter->button(QDialogButtonBox::Close));

        // UX-094, UX-095, UX-108: PointerGraph keyboard navigation, ItemIsFocusable, themeModeChanged cache invalidation, export menu & empty state.
        auto* pgView = pgDlg.findChild<QGraphicsView*>(QStringLiteral("pointerGraphView"));
        auto* exportMenuBtn = pgDlg.findChild<QPushButton*>(QStringLiteral("pointerGraphExportMenuBtn"));
        QVERIFY(pgView && exportMenuBtn && exportMenuBtn->menu() && !pgView->property("emptyStateText").toString().isEmpty());
        pgDlg.pinRootExpression(QStringLiteral("head"));
        pgDlg.upsertStructNode(QStringLiteral("head"), QStringLiteral("Node"), QStringLiteral("0x1000"),
                               {{QStringLiteral("next"), QStringLiteral("0x2000"), QStringLiteral("Node*")}});
        pgDlg.upsertStructNode(QStringLiteral("nodeB"), QStringLiteral("Node"), QStringLiteral("0x2000"),
                               {{QStringLiteral("val"), QStringLiteral("42"), QStringLiteral("int")}});
        QVector<gridlock::ui::PointerGraphNodeItem*> graphNodes;
        for (QGraphicsItem* gi : pgView->scene()->items()) {
            if (auto* ni = dynamic_cast<gridlock::ui::PointerGraphNodeItem*>(gi)) {
                QVERIFY(ni->flags().testFlag(QGraphicsItem::ItemIsFocusable));
                graphNodes.append(ni);
            }
        }
        QCOMPARE(graphNodes.size(), 2);
        QTest::keyClick(pgView, Qt::Key_Tab);
        QGraphicsItem* firstFocus = pgView->scene()->focusItem();
        QVERIFY(firstFocus != nullptr);
        QTest::keyClick(pgView, Qt::Key_Tab);
        QVERIFY(pgView->scene()->focusItem() != nullptr && pgView->scene()->focusItem() != firstFocus);
        QTest::keyClick(pgView, Qt::Key_Plus, Qt::ControlModifier);
        QVERIFY(pgDlg.zoomFactor() > 1.05);
        QTest::keyClick(pgView, Qt::Key_0, Qt::ControlModifier);
        QVERIFY(std::abs(pgDlg.zoomFactor() - 1.0) < 0.01);
        tm.applyTheme(QStringLiteral("daylight_light"), false);
        QApplication::processEvents();
        QVERIFY(pgDlg.styleSheet().contains(lightPal.canvasHex, Qt::CaseInsensitive));
        QCOMPARE(pgView->scene()->backgroundBrush().color(), QColor(lightPal.canvasHex));
        QVERIFY(pgDlg.expressionCompleter()->popup()->styleSheet().contains(lightPal.surfaceHex, Qt::CaseInsensitive));

        // UX-111: StructLayoutDialog empty-input gating, vertical QSplitter (uncapped preview), and ThemePalette hole colors.
        auto* slInspectBtn = slDlg.findChild<QPushButton*>(QStringLiteral("structLayoutInspectBtn"));
        auto* slNameEdit = slDlg.findChild<QLineEdit*>(QStringLiteral("structLayoutNameEdit"));
        auto* slSplitter = slDlg.findChild<QSplitter*>(QStringLiteral("structLayoutSplitter"));
        auto* slPreview = slDlg.findChild<QPlainTextEdit*>(QStringLiteral("structLayoutPackedPreview"));
        auto* slTable = slDlg.findChild<QTableWidget*>(QStringLiteral("structLayoutTable"));
        QVERIFY(slInspectBtn && slNameEdit && slSplitter && slPreview && slTable);
        QVERIFY(!slInspectBtn->isEnabled() && !slInspectBtn->toolTip().isEmpty());
        QCOMPARE(slSplitter->orientation(), Qt::Vertical);
        QVERIFY(slPreview->maximumHeight() > 165);
        slNameEdit->setText(QStringLiteral("Particle"));
        QVERIFY(slInspectBtn->isEnabled());
        gridlock::core::hpc::StructLayoutReport rep;
        rep.structName = QStringLiteral("Particle"); rep.totalSize = 16; rep.naturalAlignment = 8; rep.totalPaddingBytes = 7; rep.cacheLineCount = 1; rep.packedSize = 9;
        decltype(rep.entries)::value_type hole;
        hole.name = QStringLiteral("<padding>"); hole.byteOffset = 1; hole.byteSize = 7; hole.isPaddingHole = true; hole.cacheLineStart = 0; hole.cacheLineEnd = 0;
        rep.entries.push_back(hole);
        slDlg.displayReport(rep);
        QVERIFY(slTable->rowCount() >= 2);
        QCOMPARE(slTable->item(1, 0)->foreground().color(), QColor(lightPal.warningHex));
    }
}

void TestMainWindowUI::testMpiCommunicatorFilterAndCartesianOverlay() {
    using namespace gridlock::core::mpi;

    // 1. Standalone 2D & 3D MpiCartesianGridWidget rendering, Z-slice switching, and cell-click selection.
    MpiCommunicatorInfo cart3d;
    cart3d.id = QStringLiteral("cart_2x2x2");
    cart3d.label = QStringLiteral("Cart 2x2x2 (8)");
    cart3d.op = MpiCommCreationOp::CartCreate;
    cart3d.worldRanks = {0, 1, 2, 3, 4, 5, 6, 7};
    cart3d.cart.ndims = 3;
    cart3d.cart.dims = {2, 2, 2};
    cart3d.cart.periods = {true, false, true};
    for (int r = 0; r < 8; ++r) {
        cart3d.subRankByWorldRank.insert(r, r);
        cart3d.cart.coordsByWorldRank.insert(r, {r / 4, (r / 2) % 2, r % 2});
    }

    gridlock::ui::MpiCartesianGridWidget cartWidget;
    cartWidget.resize(280, 140);
    cartWidget.show();
    cartWidget.setCommunicator(cart3d);
    QApplication::processEvents();
    QVERIFY(cartWidget.hasCartesianTopology());
    QVERIFY(!cartWidget.isHidden());
    QVERIFY(!cartWidget.zSliceSpinBox()->isHidden());
    QCOMPARE(cartWidget.zSliceSpinBox()->maximum(), 1);
    QCOMPARE(cartWidget.canvas()->renderedCellCount(), 4);
    QVERIFY(!cartWidget.grab().isNull());

    cartWidget.setZSlice(1);
    QApplication::processEvents();
    QCOMPARE(cartWidget.zSlice(), 1);

    QSignalSpy cartClickSpy(&cartWidget, &gridlock::ui::MpiCartesianGridWidget::rankSelected);
    // Click top-left cell of Z=1 slice -> coords (0,0,1) -> world rank 1.
    QTest::mouseClick(cartWidget.canvas(), Qt::LeftButton, Qt::NoModifier, QPoint(24, 24));
    QCOMPARE(cartClickSpy.size(), 1);
    QCOMPARE(cartClickSpy.takeFirst().at(0).toInt(), 1);

    // 2. CallStackDockWidget Merged-mode Communicator Filter narrows STAT prefix trie strictly to sub-comm ranks.
    gridlock::ui::CallStackDockWidget csDock;
    csDock.setMergedMode(true);
    auto mkFrame = [](int lvl, const QString& fn, const QString& file, int line, uint64_t addr) {
        StackFrameEntry f;
        f.level = lvl; f.function = fn; f.file = file; f.line = line; f.address = addr;
        return f;
    };
    for (int r = 0; r < 4; ++r) {
        csDock.updateParallelRankStack(
            r, {mkFrame(0, r < 2 ? QStringLiteral("halo_even") : QStringLiteral("halo_odd"),
                        QStringLiteral("/src/sim.cpp"), r < 2 ? 40 : 60, r < 2 ? 0x401000ULL : 0x402000ULL),
                mkFrame(1, QStringLiteral("main"), QStringLiteral("/src/sim.cpp"), 12, 0x400900ULL)});
    }

    MpiCommunicatorRegistry reg;
    QVERIFY(reg.ingestStructuredJson(R"JSON({
      "world_size": 4,
      "communicators": [
        {"id": "split_odd", "label": "Split[c=1] (2)", "op": "split", "color": 1, "world_ranks": [2, 3]},
        {"id": "cart_2x2", "label": "Cart 2x2 (4)", "op": "cart_create", "world_ranks": [0, 1, 2, 3],
         "cart": {"dims": [2, 2], "periods": [true, false]}}
      ]
    })JSON"));

    csDock.setCommunicators(reg.communicators());
    auto* csCombo = csDock.communicatorFilterCombo();
    QVERIFY(csCombo != nullptr);
    QVERIFY(!csCombo->isHidden());
    QCOMPARE(csDock.mergedTreeWidget()->topLevelItem(0)->childCount(), 2);

    const int oddIdx = csCombo->findData(QStringLiteral("split_odd"));
    QVERIFY(oddIdx >= 0);
    csCombo->setCurrentIndex(oddIdx);
    QApplication::processEvents();
    QTreeWidgetItem* rootAfterFilter = csDock.mergedTreeWidget()->topLevelItem(0);
    QVERIFY(rootAfterFilter != nullptr);
    QCOMPARE(rootAfterFilter->childCount(), 1);
    QCOMPARE(rootAfterFilter->child(0)->text(0), QStringLiteral("halo_odd"));
    QVERIFY2(rootAfterFilter->child(0)->text(1).contains(QStringLiteral("(2/2)")),
             qPrintable(rootAfterFilter->child(0)->text(1)));

    // 3. MainWindow synchronized Communicator Filter dropdowns in ServerRackView + DifferentialGrid + Cartesian overlay.
    auto& mw = gridlock::tests::acquireSharedMainWindow(1280, 800);
    auto* mwReg = mw.mpiCommunicatorRegistry();
    auto* rack = mw.serverRackView();
    auto* diffGrid = mw.differentialGrid();
    auto* rackCommCombo = mw.findChild<QComboBox*>(QStringLiteral("serverRackCommFilterCombo"));
    auto* watchCommCombo = mw.findChild<QComboBox*>(QStringLiteral("watchCommFilterCombo"));
    auto* rackCart = mw.serverRackCartesianGrid();
    QVERIFY(mwReg && rack && diffGrid && rackCommCombo && watchCommCombo && rackCart);

    rack->resetRanks(4);
    diffGrid->clearWatches();
    diffGrid->addVariableColumn(QStringLiteral("residual"));
    for (int r = 0; r < 4; ++r) {
        diffGrid->updateVariableDisplay(r, QStringLiteral("residual"), QString::number(r * 0.25));
    }
    QCOMPARE(rack->visibleRankCount(), 4);
    QCOMPARE(diffGrid->visibleRankRowCount(), 4);

    QVERIFY(mwReg->ingestStructuredJson(R"JSON({
      "world_size": 4,
      "communicators": [
        {"id": "split_odd", "label": "Split[c=1] (2)", "op": "split", "color": 1, "world_ranks": [2, 3]},
        {"id": "cart_2x2", "label": "Cart 2x2 (4)", "op": "cart_create", "world_ranks": [0, 1, 2, 3],
         "cart": {"dims": [2, 2], "periods": [true, false]}}
      ]
    })JSON"));
    QApplication::processEvents();

    // Selecting Split[c=1] in ServerRackView & DifferentialGrid narrows both to 2 ranks (2, 3) and hides Cartesian grid.
    const int rOdd = rackCommCombo->findData(QStringLiteral("split_odd"));
    const int wOdd = watchCommCombo->findData(QStringLiteral("split_odd"));
    QVERIFY(rOdd >= 0 && wOdd >= 0);
    rackCommCombo->setCurrentIndex(rOdd);
    watchCommCombo->setCurrentIndex(wOdd);
    QApplication::processEvents();
    QCOMPARE(rack->visibleRankCount(), 2);
    QCOMPARE(diffGrid->visibleRankRowCount(), 2);
    QVERIFY(rackCart->isHidden());

    // Selecting Cart 2x2 shows all 4 ranks and activates the compact 2D Cartesian grid overlay.
    const int rCart = rackCommCombo->findData(QStringLiteral("cart_2x2"));
    QVERIFY(rCart >= 0);
    rackCommCombo->setCurrentIndex(rCart);
    QApplication::processEvents();
    QCOMPARE(rack->visibleRankCount(), 4);
    QVERIFY(!rackCart->isHidden());
    QVERIFY(rackCart->hasCartesianTopology());

    // Cleanly reset filters back to MPI_COMM_WORLD for subsequent shared-MainWindow tests.
    mwReg->reset(4);
    QApplication::processEvents();
    QCOMPARE(rack->visibleRankCount(), 4);
    QCOMPARE(diffGrid->visibleRankRowCount(), 4);
    QVERIFY(rackCart->isHidden());
}
