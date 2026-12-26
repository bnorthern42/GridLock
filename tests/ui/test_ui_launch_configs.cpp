/**
 * @file test_ui_launch_configs.cpp
 * @brief Headless QTest coverage for LaunchConfigDialog, env var editor, and Run without Debugger (Ctrl+F5).
 */

#include "test_ui.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeView>
#include <memory>

#include "core/execution_control/ActionPipeline.hpp"
#include "core/execution_control/EventPointRegistry.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/BreakpointManager.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/LaunchConfigManager.hpp"
#include "core/managers/ShortcutManager.hpp"
#include "core/models/VariableTreeModel.hpp"
#include "ui/dialogs/debugger/EventPointEditorDialog.hpp"
#include "ui/dialogs/project/EnvVarsEditorWidget.hpp"
#include "ui/dialogs/project/LaunchConfigDialog.hpp"
#include "ui/dialogs/project/ProjectSettingsDialog.hpp"
#include "ui/dialogs/project/ProjectWizard.hpp"
#include "ui/dialogs/search/CommandPaletteDialog.hpp"
#include "ui/docks/BuildDiagnosticsDockWidget.hpp"
#include "ui/docks/SymbolsDockWidget.hpp"
#include "ui/docks/VariablesDockWidget.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/disassembly/DisassemblyView.hpp"
#include "ui/views/memory/MemView.hpp"
#include "ui/views/mpi/ServerRackView.hpp"
#include "ui/widgets/mpi/DifferentialGrid.hpp"

void TestMainWindowUI::testLaunchConfigDialogEnvEditorAndRunWithoutDebugger() {
  QTemporaryDir wsDir;
  QVERIFY(wsDir.isValid());
  const QString srcPath = wsDir.filePath(QStringLiteral("env_echo.cpp"));
  const QString binPath = wsDir.filePath(QStringLiteral("env_echo"));
  {
    QFile f(srcPath);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write(
        "#include <cstdlib>\n"
        "#include <cstdio>\n"
        "int main(int argc, char** argv) {\n"
        "  const char* v = std::getenv(\"GRIDLOCK_RUN_TAG\");\n"
        "  std::printf(\"TAG=%s ARGC=%d\\n\", v ? v : \"NONE\", argc);\n"
        "  return 0;\n"
        "}\n");
  }

  auto& cfg = gridlock::core::ConfigManager::instance();
  const QString origWs = cfg.workspacePath();
  cfg.setWorkspace(wsDir.path());
  cfg.trustWorkspace(wsDir.path());

  auto& mw = gridlock::tests::acquireSharedMainWindow(1440, 900);
  mw.show();
  QApplication::processEvents();
  QVERIFY(mw.switchWorkspaceDirectory(wsDir.path()));
  QApplication::processEvents();

  // 0. Fresh workspace without explicit [[launch_config]] keeps compact #toolbarLaunchConfigSelector visible.
  if (auto* freshLcSel = mw.findChild<QComboBox*>(QStringLiteral("toolbarLaunchConfigSelector"))) {
    QVERIFY2(freshLcSel->isVisible() && freshLcSel->count() >= 2,
             "Fresh workspace must keep compact Config selector visible for one-click launch config creation");
  }

  // 1. ProjectSettingsDialog exposes Environment Variables editor and persists KEY=VALUE pairs.
  {
    gridlock::ui::ProjectSettingsDialog psDlg(&mw);
    auto* envTable = psDlg.findChild<QTableWidget*>(QStringLiteral("envVarsTable"));
    auto* addEnvBtn = psDlg.findChild<QPushButton*>(QStringLiteral("envVarsAddBtn"));
    QVERIFY(envTable != nullptr && addEnvBtn != nullptr);
    addEnvBtn->click();
    const int r = envTable->rowCount() - 1;
    QVERIFY(r >= 0);
    envTable->item(r, 0)->setText(QStringLiteral("PS_TEST_VAR"));
    envTable->item(r, 1)->setText(QStringLiteral("alpha=1"));
    psDlg.accept();
  }
  QVERIFY(QString::fromStdString(cfg.loadProjectSettings().environmentVariables)
              .contains(QStringLiteral("PS_TEST_VAR=alpha=1")));

  // 2. LaunchConfigDialog creates/edits named configs with env vars and syncs #toolbarLaunchConfigSelector.
  {
    gridlock::ui::LaunchConfigDialog lcDlg(wsDir.path(), &mw);
    auto* addCfgBtn = lcDlg.findChild<QPushButton*>(QStringLiteral("launchConfigAddBtn"));
    auto* nameEdit = lcDlg.findChild<QLineEdit*>(QStringLiteral("launchConfigNameEdit"));
    auto* targetCombo = lcDlg.findChild<QComboBox*>(QStringLiteral("launchConfigTargetCombo"));
    auto* argsEdit = lcDlg.findChild<QLineEdit*>(QStringLiteral("launchConfigArgsEdit"));
    auto* ranksSpin = lcDlg.findChild<QSpinBox*>(QStringLiteral("launchConfigRanksSpin"));
    auto* envTable = lcDlg.findChild<QTableWidget*>(QStringLiteral("envVarsTable"));
    auto* addEnvBtn = lcDlg.findChild<QPushButton*>(QStringLiteral("envVarsAddBtn"));
    QVERIFY(addCfgBtn && nameEdit && targetCombo && argsEdit && ranksSpin && envTable && addEnvBtn);

    addCfgBtn->click();
    nameEdit->setText(QStringLiteral("Direct Env Run"));
    targetCombo->setCurrentText(srcPath);
    argsEdit->setText(QStringLiteral("--fast --step"));
    ranksSpin->setValue(1);
    addEnvBtn->click();
    const int r = envTable->rowCount() - 1;
    envTable->item(r, 0)->setText(QStringLiteral("GRIDLOCK_RUN_TAG"));
    envTable->item(r, 1)->setText(QStringLiteral("HYDROGEN_42"));
    lcDlg.accept();
  }

  mw.refreshLaunchConfigSelector();
  auto* lcSelector = mw.findChild<QComboBox*>(QStringLiteral("toolbarLaunchConfigSelector"));
  QVERIFY(lcSelector != nullptr);
  const int directIdx = lcSelector->findText(QStringLiteral("Direct Env Run"));
  QVERIFY(directIdx >= 0);
  lcSelector->setCurrentIndex(directIdx);
  QApplication::processEvents();
  QCOMPARE(cfg.loadProjectSettings().mpiRanks, 1);
  QCOMPARE(cfg.loadProjectSettings().targetArguments, QStringLiteral("--fast --step"));

  // 3. Verify shortcut & Command Palette registration for Run without Debugger (Ctrl+F5).
  QCOMPARE(gridlock::core::ShortcutManager::instance().shortcutForAction(
               QStringLiteral("debug.run_without_debugger")),
           QKeySequence(Qt::CTRL | Qt::Key_F5));
  {
    gridlock::ui::CommandPaletteDialog cp(&mw);
    cp.populateFromMainWindow(&mw);
    cp.openWithPrefix(QStringLiteral(">Run without Debugger"));
    QVERIFY(cp.resultCount() > 0);
    cp.close();
  }

  // 4. Trigger Run without Debugger: compiles if needed, runs QProcess without GDB/DAP, streams stdout.
  QVERIFY(mw.ensureTargetBinaryCompiled());
  QVERIFY(QFileInfo::exists(binPath));
  QVERIFY(mw.runTargetWithoutDebuggerWorkflow());
  QVERIFY(!mw.isDebugSessionActive());

  auto* outputView = mw.findChild<QPlainTextEdit*>(QStringLiteral("programOutputView"));
  QVERIFY(outputView != nullptr);
  QTRY_VERIFY_WITH_TIMEOUT(
      outputView->toPlainText().contains(QStringLiteral("TAG=HYDROGEN_42")), 15000);
  QTRY_VERIFY_WITH_TIMEOUT(!mw.isNonDebugRunActive(), 10000);

  // 5. Local attach parity (LAYOUT-005): attachToRunningProcesses() switches to DEBUG and updates multi-rank chrome.
  {
    class StubAttachCoordinator final : public IBackendCoordinator {
     public:
      explicit StubAttachCoordinator(QObject* parent = nullptr) : IBackendCoordinator(parent) {}
      QString activeEngineName() const override { return QStringLiteral("gdb"); }
      void launchParallelSession(const QString&, int) override {}
      bool attachToProcess(qint64) override { attached = true; return true; }
      void stepInto(int) override {}
      void stepInstruction(int) override {}
      void stepOver(int) override {}
      void stepOut(int) override {}
      void continueExecution(int) override {}
      void pauseExecution(int) override {}
      void evaluateExpression(int, const QString&) override {}
      void readMemory(int, const QString&, int) override {}
      void terminateSession() override {}
      void setBreakpoint(const QString& f, int l, const QString&, int) override { bps.append(QStringLiteral("%1:%2").arg(f).arg(l)); }
      void removeBreakpoint(const QString&, int) override {}
      void clearBreakpoints() override {}
      QString currentBinaryPath() const override { return QString(); }
      void setSymbolicBreakpoint(const QString& s, const QString&, int, bool) override { symBps.append(s); }
      void setDataWatchpoint(const QString& e, WatchpointAccessMode, int) override { watchpoints.append(e); }
      void insertCatchpoint(const CatchpointSpec& cp) override { catchpoints.append(cp.filter); }
      int processCount() const override { return attached ? 2 : 0; }
      qint64 pidForRank(int) const override { return QCoreApplication::applicationPid(); }
      bool attached = false;
      QStringList bps, symBps, watchpoints, catchpoints;
    };

    auto& reg = gridlock::core::execution::EventPointRegistry::instance();
    auto& hist = gridlock::core::execution::HitHistoryStore::instance();
    reg.clear();
    hist.clear();

    gridlock::core::execution::EventPointSpec wpSpec;
    wpSpec.type = gridlock::core::execution::EventPointType::Watchpoint;
    wpSpec.watchExpression = QStringLiteral("g_counter");
    wpSpec.enabled = true;
    const uint64_t wpId = reg.addEventPoint(wpSpec);

    gridlock::core::execution::EventPointSpec cpSpec;
    cpSpec.type = gridlock::core::execution::EventPointType::Catchpoint;
    cpSpec.catchKind = gridlock::core::execution::CatchpointEventKind::CppThrow;
    cpSpec.catchFilter = QStringLiteral("std::runtime_error");
    cpSpec.enabled = true;
    const uint64_t cpId = reg.addEventPoint(cpSpec);

    gridlock::core::execution::EventPointSpec symSpec;
    symSpec.type = gridlock::core::execution::EventPointType::SymbolicBreakpoint;
    symSpec.symbol = QStringLiteral("compute_flux");
    symSpec.enabled = true;
    const uint64_t symId = reg.addEventPoint(symSpec);
    QVERIFY(wpId > 0 && cpId > 0 && symId > 0);

    mw.setWorkspacePerspective(QStringLiteral("Source"));
    QApplication::processEvents();
    StubAttachCoordinator stubCoord;
    mw.setCoordinator(&stubCoord);
    QProcess dummyProc;
    dummyProc.start(QStringLiteral("/bin/sleep"), {QStringLiteral("30")});
    const qint64 targetPid = dummyProc.waitForStarted(2000) ? dummyProc.processId() : QCoreApplication::applicationPid();
    QVERIFY(mw.attachToRunningProcesses({targetPid, targetPid}));
    QApplication::processEvents();
    if (dummyProc.state() != QProcess::NotRunning) {
      dummyProc.kill();
      dummyProc.waitForFinished(1000);
    }

    QCOMPARE(mw.workspacePerspective(), QStringLiteral("Debug"));
    auto* rackDock = mw.findChild<QDockWidget*>(QStringLiteral("ServerRackDock"));
    auto* scopeCombo = mw.findChild<QComboBox*>(QStringLiteral("toolbarExecutionScopeCombo"));
    QVERIFY(rackDock && rackDock->isVisible());
    QVERIFY(scopeCombo && scopeCombo->isVisible());
    QVERIFY2(stubCoord.watchpoints.contains(QStringLiteral("g_counter")),
             "Non-Timepoint Watchpoint must sync to coordinator on session start/attach");
    QVERIFY2(stubCoord.catchpoints.contains(QStringLiteral("std::runtime_error")),
             "Non-Timepoint Catchpoint must sync to coordinator on session start/attach");
    QVERIFY2(stubCoord.symBps.contains(QStringLiteral("compute_flux")),
             "Non-Timepoint SymbolicBreakpoint must sync to coordinator on session start/attach");

    // Live stop matching registered SymbolicBreakpoint increments hitCount and appends HitHistoryStore record exactly once.
    gridlock::RankState stopSt;
    stopSt.rankId = 0;
    stopSt.setExecutionState(gridlock::RankExecutionState::Stopped);
    stopSt.currentFunction = QStringLiteral("compute_flux");
    stopSt.registers[16] = QStringLiteral("0x00401200");
    emit stubCoord.rankStopped(0, 1, QStringLiteral("breakpoint-hit"), QString(), 0,
                               QStringLiteral("compute_flux"), 0x00401200ULL);
    mw.onRankStateChanged(0, stopSt);
    QApplication::processEvents();
    QCOMPARE(reg.eventPoint(symId)->hitCount, static_cast<uint64_t>(1));
    QCOMPARE(hist.recordsForEventPoint(symId).size(), 1);

    // EventPointEditorDialog::accept() bidirectionally syncs SymbolicBreakpoint into BreakpointManager.
    {
      gridlock::ui::EventPointEditorDialog epDlg(&reg, &stubCoord, &mw);
      epDlg.setEventType(gridlock::core::execution::EventPointType::SymbolicBreakpoint);
      epDlg.setTargetInputText(QStringLiteral("solver_step"));
      epDlg.accept();
      bool foundInBpMgr = false;
      for (const auto& bc : gridlock::core::BreakpointManager::instance().symbolicBreakpoints()) {
        if (bc.symbol == QStringLiteral("solver_step")) { foundInBpMgr = true; break; }
      }
      QVERIFY2(foundInBpMgr, "EventPointEditorDialog::accept() must sync SymbolicBreakpoint to BreakpointManager");
      (void)gridlock::core::BreakpointManager::instance().removeSymbolicBreakpoint(QStringLiteral("solver_step"));
    }

    mw.stopTargetWorkflow();
    mw.setCoordinator(nullptr);
    reg.clear();
    hist.clear();
  }

  // 6. Cross-pane inspection actions (LAYOUT-013 & LAYOUT-014): VariablesDockWidget DWARF pointer/struct actions,
  //    DifferentialGrid rank-focus emission, ServerRackView blade context actions, and SymbolsDockWidget routing.
  {
    auto* varsDockW = mw.variablesDockWidget();
    auto* varsTree = varsDockW ? varsDockW->findChild<QTreeView*>() : nullptr;
    auto* varModel = varsDockW ? varsDockW->findChild<gridlock::VariableTreeModel*>() : nullptr;
    QVERIFY(varsDockW && varsTree && varModel);
    auto mkVar = [](const char* n, const char* v, const char* t) {
      return QJsonObject{{QStringLiteral("name"), QLatin1String(n)},
                         {QStringLiteral("value"), QLatin1String(v)},
                         {QStringLiteral("type"), QLatin1String(t)}};
    };
    varModel->onLocalsUpdated(0, 0,
                              QJsonArray{mkVar("send_buf", "0x00404040", "double *"),
                                         mkVar("particle", "{x = 1.0}", "const struct Particle *")});
    QApplication::processEvents();
    QVERIFY(varsTree->model() && varsTree->model()->rowCount() >= 2);

    auto findRowByName = [&](const QString& targetName) -> QModelIndex {
      auto* m = varsTree->model();
      for (int r = 0; m && r < m->rowCount(); ++r) {
        const QModelIndex idx = m->index(r, 0);
        if (m->data(idx, Qt::DisplayRole).toString() == targetName) return idx;
      }
      return {};
    };
    const QModelIndex sendBufIdx = findRowByName(QStringLiteral("send_buf"));
    const QModelIndex particleIdx = findRowByName(QStringLiteral("particle"));
    QVERIFY2(sendBufIdx.isValid(), "send_buf row must be present in Variables tree");
    QVERIFY2(particleIdx.isValid(), "particle row must be present in Variables tree");

    QSignalSpy memSpy(varsDockW, &gridlock::VariablesDockWidget::openMemoryAtAddressRequested);
    QSignalSpy structSpy(varsDockW, &gridlock::VariablesDockWidget::inspectStructLayoutRequested);
    {
      std::unique_ptr<QMenu> m0(varsDockW->createContextMenuForIndex(sendBufIdx));
      QVERIFY(m0 != nullptr);
      QAction* jumpAct = m0->findChild<QAction*>(QStringLiteral("varJumpMemViewAction"));
      QVERIFY2(jumpAct != nullptr, "Standard DWARF pointer row must expose 'Jump in MemView'");
      jumpAct->trigger();
      QCOMPARE(memSpy.count(), 1);
      QCOMPARE(memSpy.first().first().toULongLong(), static_cast<qulonglong>(0x00404040ULL));
    }
    {
      std::unique_ptr<QMenu> m1(varsDockW->createContextMenuForIndex(particleIdx));
      QVERIFY(m1 != nullptr);
      QAction* layoutAct = m1->findChild<QAction*>(QStringLiteral("varInspectStructLayoutAction"));
      QVERIFY2(layoutAct != nullptr, "Standard DWARF struct/class row must expose 'Inspect Struct Layout...'");
      layoutAct->trigger();
      QCOMPARE(structSpy.count(), 1);
      QCOMPARE(structSpy.first().first().toString(), QStringLiteral("Particle"));
    }

    auto* diffGrid = mw.differentialGrid();
    QVERIFY(diffGrid != nullptr);
    diffGrid->addVariableColumn(QStringLiteral("rank"));
    diffGrid->updateVariableDisplay(0, QStringLiteral("rank"), QStringLiteral("0"));
    diffGrid->updateVariableDisplay(1, QStringLiteral("rank"), QStringLiteral("1"));
    QSignalSpy rankFocusSpy(diffGrid, &gridlock::ui::DifferentialGrid::rankFocusRequested);
    emit diffGrid->cellDoubleClicked(2, 1);
    QCOMPARE(rankFocusSpy.count(), 1);
    QCOMPARE(rankFocusSpy.first().first().toInt(), 1);

    auto* rackView = mw.serverRackView();
    QVERIFY(rackView != nullptr);
    rackView->setSessionIdle(4);
    std::unique_ptr<QMenu> rackMenu(rackView->createContextMenuForRank(1));
    QVERIFY(rackMenu != nullptr);
    QVERIFY(rackMenu->findChild<QAction*>(QStringLiteral("rankCtxPauseAction")) != nullptr);
    QVERIFY(rackMenu->findChild<QAction*>(QStringLiteral("rankCtxContinueAction")) != nullptr);
    QVERIFY(rackMenu->findChild<QAction*>(QStringLiteral("rankCtxIsolateScopeAction")) != nullptr);
    QVERIFY(rackMenu->findChild<QAction*>(QStringLiteral("rankCtxOpenMemAction")) != nullptr);

    auto* symDock = mw.symbolsDockWidget();
    QVERIFY(symDock != nullptr);
    symDock->seedDefaultSymbols();
    symDock->seedDefaultStrings();
    QVERIFY(symDock->activateString(QStringLiteral("MPI_COMM_WORLD")));
    if (auto* bottomTabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"))) {
      QVERIFY2(bottomTabs->currentWidget() && bottomTabs->currentWidget()->objectName() == QStringLiteral("MemViewDock"),
               "Activating a string in SymbolsDockWidget must surface MemView");
    }
  }

  // 7. Hardening Row #35: EnvVarsEditorWidget malformed syntax handling, ProjectWizardMpi topology/launcher
  //    switching & validation diagnostics, plus BuildDiagnosticsDockWidget missing-compiler & cancellation cleanup.
  {
    gridlock::ui::EnvVarsEditorWidget envEditor;
    auto* envTable = envEditor.findChild<QTableWidget*>(QStringLiteral("envVarsTable"));
    auto* addBtn = envEditor.findChild<QPushButton*>(QStringLiteral("envVarsAddBtn"));
    auto* removeBtn = envEditor.findChild<QPushButton*>(QStringLiteral("envVarsRemoveBtn"));
    auto* valLbl = envEditor.findChild<QLabel*>(QStringLiteral("envVarsValidationLabel"));
    QVERIFY(envTable && addBtn && removeBtn && valLbl);

    envEditor.setSerializedEnvironment(
        QStringLiteral("GOOD_A=1\nNO_EQUALS_TOKEN\n=EMPTY_KEY_VAL\n   =SPACE_KEY\nFLAGS=-O2 -DMODE=FAST\n\n"));
    const auto parsedMap = envEditor.environmentMap();
    QCOMPARE(parsedMap.value(QStringLiteral("GOOD_A")), QStringLiteral("1"));
    QCOMPARE(parsedMap.value(QStringLiteral("FLAGS")), QStringLiteral("-O2 -DMODE=FAST"));
    QVERIFY(!parsedMap.contains(QString()));
    QVERIFY(!parsedMap.contains(QStringLiteral("NO_EQUALS_TOKEN")));
    const QString serialized = envEditor.serializedEnvironment();
    QVERIFY(serialized.contains(QStringLiteral("GOOD_A=1")));
    QVERIFY(serialized.contains(QStringLiteral("FLAGS=-O2 -DMODE=FAST")));
    QVERIFY(!serialized.contains(QStringLiteral("=EMPTY_KEY_VAL")));

    // Interactive KEY=VALUE auto-split in column 0 vs malformed "=VALUE" validation banner.
    addBtn->click();
    const int splitRow = envTable->rowCount() - 1;
    envTable->item(splitRow, 0)->setText(QStringLiteral("AUTO_KEY=val=2"));
    QCOMPARE(envTable->item(splitRow, 0)->text(), QStringLiteral("AUTO_KEY"));
    QCOMPARE(envTable->item(splitRow, 1)->text(), QStringLiteral("val=2"));
    QVERIFY(valLbl->isHidden());

    addBtn->click();
    const int badRow = envTable->rowCount() - 1;
    envTable->item(badRow, 0)->setText(QStringLiteral("=orphan_val"));
    QVERIFY(!valLbl->isHidden());
    QVERIFY(valLbl->text().contains(QStringLiteral("cannot be empty"), Qt::CaseInsensitive));
    QVERIFY(!envEditor.environmentMap().contains(QStringLiteral("=orphan_val")));

    envTable->item(badRow, 0)->setText(QStringLiteral("RECOVERED_KEY"));
    QVERIFY(valLbl->isHidden());
    QVERIFY(envEditor.environmentMap().contains(QStringLiteral("RECOVERED_KEY")));

    envTable->selectRow(badRow);
    const int rowsBeforeRemove = envTable->rowCount();
    removeBtn->click();
    QCOMPARE(envTable->rowCount(), rowsBeforeRemove - 1);

    // ProjectWizard & ProjectWizardMpi: toolchain summary, topology drawer, launcher family switching & validation.
    gridlock::ui::dialogs::ProjectWizard wizard;
    auto* tcLabel = wizard.findChild<QLabel*>(QStringLiteral("wizardToolchainSummaryLabel"));
    auto* nameEdit = wizard.findChild<QLineEdit*>(QStringLiteral("wizardProjectNameEdit"));
    auto* familyCombo = wizard.findChild<QComboBox*>(QStringLiteral("wizardLauncherFamilyCombo"));
    auto* advToggle = wizard.findChild<QToolButton*>(QStringLiteral("wizardAdvancedMpiToggleBtn"));
    auto* advDrawer = wizard.findChild<QWidget*>(QStringLiteral("wizardAdvancedMpiDrawer"));
    auto* customArgsEdit = wizard.findChild<QLineEdit*>(QStringLiteral("wizardCustomMpiArgsEdit"));
    auto* previewEdit = wizard.findChild<QLineEdit*>(QStringLiteral("wizardCommandPreviewEdit"));
    auto* preset16Btn = wizard.findChild<QPushButton*>(QStringLiteral("wizardRankPreset_16"));
    auto* valBanner = wizard.findChild<QLabel*>(QStringLiteral("wizardWorkspaceValidationLabel"));
    auto* createBtn = wizard.findChild<QPushButton*>(QStringLiteral("wizardCreateProjectBtn"));
    QVERIFY(tcLabel && nameEdit && familyCombo && advToggle && advDrawer && customArgsEdit &&
            previewEdit && preset16Btn && valBanner && createBtn);
    QVERIFY(tcLabel->text().contains(QStringLiteral("Detected Host Toolchain")));

    QVERIFY(advDrawer->isHidden());
    advToggle->click();
    QVERIFY(!advDrawer->isHidden());
    advToggle->click();
    QVERIFY(advDrawer->isHidden());

    preset16Btn->click();
    QCOMPARE(wizard.ranks(), 16);
    QVERIFY(previewEdit->text().contains(QStringLiteral("16")));

    const int ompiIdx = familyCombo->findData(QStringLiteral("openmpi"));
    const int mpichIdx = familyCombo->findData(QStringLiteral("mpich"));
    const int customIdx = familyCombo->findData(QStringLiteral("custom"));
    QVERIFY(ompiIdx >= 0 && mpichIdx >= 0 && customIdx >= 0);

    familyCombo->setCurrentIndex(ompiIdx);
    const auto ompiBoxes = advDrawer->findChildren<QCheckBox*>();
    QVERIFY(ompiBoxes.size() >= 8);
    ompiBoxes[0]->setChecked(true);  // Bind to Core
    QVERIFY(wizard.mpiExtraFlags().contains(QStringLiteral("--bind-to core")));

    familyCombo->setCurrentIndex(mpichIdx);
    QVERIFY(ompiBoxes[0]->text().contains(QStringLiteral("-bind-to core")));
    QVERIFY(wizard.mpiExtraFlags().contains(QStringLiteral("-bind-to core")));

    familyCombo->setCurrentIndex(customIdx);
    QVERIFY(!ompiBoxes[0]->isEnabled());
    customArgsEdit->setText(QStringLiteral("--custom-rank-flag"));
    QCOMPARE(wizard.mpiExtraFlags(), QStringLiteral("--custom-rank-flag"));

    // Invalid empty name and missing target binary disable Create and surface validation banner.
    nameEdit->setText(QStringLiteral("   "));
    QVERIFY(!createBtn->isEnabled());
    QVERIFY(!valBanner->isHidden() && !valBanner->text().isEmpty());
    nameEdit->setText(QStringLiteral("hpc_solver"));
    wizard.setSelectedTemplate(gridlock::core::ProjectTemplateId::ExistingBinarySlurm);
    QVERIFY(!createBtn->isEnabled());
    QVERIFY(!valBanner->isHidden());

    // BuildDiagnosticsDockWidget: missing-compiler diagnostic feedback & build-cancellation cleanup safety.
    gridlock::ui::BuildDiagnosticsDockWidget buildDock;
    auto* cancelBtn = buildDock.findChild<QPushButton*>(QStringLiteral("buildDockCancelBtn"));
    auto* buildBtn = buildDock.findChild<QPushButton*>(QStringLiteral("buildDockBuildBtn"));
    auto* statusLbl = buildDock.findChild<QLabel*>(QStringLiteral("buildStatusLabel"));
    QVERIFY(cancelBtn && buildBtn && statusLbl);

    qRegisterMetaType<gridlock::core::BuildCommandSpec>("gridlock::core::BuildCommandSpec");
    QSignalSpy finSpy(&buildDock, &gridlock::ui::BuildDiagnosticsDockWidget::buildFinished);

    gridlock::core::BuildCommandSpec missingSpec;
    missingSpec.program = QStringLiteral("gridlock_missing_compiler_xyz_404");
    missingSpec.workingDirectory = wsDir.path();
    buildDock.startBuildCommand(missingSpec, QStringLiteral("Testing missing compiler..."));
    QTRY_VERIFY_WITH_TIMEOUT(finSpy.count() == 1, 3000);
    QCOMPARE(finSpy.at(0).at(0).toBool(), false);
    QVERIFY(!buildDock.isBuildRunning());
    QVERIFY(statusLbl->text().contains(QStringLiteral("Build Failed"), Qt::CaseInsensitive));

    // Active build cancellation cleans up subprocess cleanly and re-enables build buttons.
    finSpy.clear();
    gridlock::core::BuildCommandSpec longSpec;
    longSpec.program = QStringLiteral("/bin/sh");
    longSpec.arguments = {QStringLiteral("-c"), QStringLiteral("exec sleep 10")};
    longSpec.workingDirectory = wsDir.path();
    buildDock.startBuildCommand(longSpec, QStringLiteral("Long build..."));
    QVERIFY(buildDock.isBuildRunning());
    QVERIFY(cancelBtn->isEnabled());
    QVERIFY(!buildBtn->isEnabled());
    cancelBtn->click();
    QCOMPARE(finSpy.count(), 1);
    QCOMPARE(finSpy.at(0).at(0).toBool(), false);
    QVERIFY(!buildDock.isBuildRunning());
    QVERIFY(!cancelBtn->isEnabled());
    QVERIFY(buildBtn->isEnabled());
    QVERIFY(statusLbl->text().contains(QStringLiteral("Cancelled"), Qt::CaseInsensitive));

    // Destroying BuildDiagnosticsDockWidget mid-build terminates the child process cleanly.
    auto ephemeralBuild = std::make_unique<gridlock::ui::BuildDiagnosticsDockWidget>();
    ephemeralBuild->startBuildCommand(longSpec, QStringLiteral("Ephemeral build..."));
    QVERIFY(ephemeralBuild->isBuildRunning());
    ephemeralBuild.reset();
    QApplication::processEvents();
  }

  mw.hide();
  cfg.setWorkspace(origWs);
}
