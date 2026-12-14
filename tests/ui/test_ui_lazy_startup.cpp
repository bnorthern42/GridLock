/**
 * @file test_ui_lazy_startup.cpp
 * @brief Offscreen UI regression tests for lazy dock interiors, lazy bottom-console tabs,
 *        lazy inner subviews, and deferred `dlopen()` probes (`libompd.so` / `libqsqlite.so`).
 */

#include "test_ui.hpp"

#include <QAction>
#include <QApplication>
#include <QDockWidget>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTemporaryDir>

#include "../../src/core/hpc/openmp/OmpdInspector.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/views/disassembly/DisassemblyView.hpp"
#include "../../src/ui/views/memory/MemView.hpp"
#include "../../src/ui/views/memory/MemoryProfilerWidget.hpp"
#include "../../src/ui/views/memory/RegisterView.hpp"
#include "../../src/ui/views/mpi/ServerRackView.hpp"
#include "../../src/ui/widgets/LazyWidgetHost.hpp"
#include "../../src/ui/widgets/OpenMpInspectorWidget.hpp"
#include "../../src/ui/widgets/ReferenceManualWidget.hpp"
#include "../../src/ui/widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../../src/ui/docks/SymbolsDockWidget.hpp"
#include "../../src/ui/docks/TerminalDockWidget.hpp"

void TestMainWindowUI::testLazyDocksBottomTabsAndDeferredDlopen() {
    using gridlock::core::hpc::OmpdInspector;
    using gridlock::ui::DisassemblyView;
    using gridlock::ui::MainWindow;
    using gridlock::ui::MemView;
    using gridlock::ui::MpiDiagnosticsWidget;
    using gridlock::ui::OpenMpInspectorWidget;
    using gridlock::ui::ReferenceManualWidget;
    using gridlock::ui::RegisterView;
    using gridlock::ui::ServerRackView;
    using gridlock::ui::SymbolsDockWidget;
    using gridlock::ui::TerminalDockWidget;

    // 1. OmpdInspector defers dlopen("libompd.so") until first probe() / inspection call.
    {
        OmpdInspector inspector(QStringLiteral("/nonexistent/lazy_test_libompd.so"));
        QVERIFY2(!inspector.isLibraryProbed(),
                 "OmpdInspector constructor must not eagerly probe/dlopen libompd.so");
        QVERIFY(!inspector.probe());
        QVERIFY2(inspector.isLibraryProbed(),
                 "OmpdInspector::probe() must mark library as probed");
        QVERIFY(!inspector.isOmpdLibraryAvailable());
    }

    // 2. MpiDiagnosticsWidget does not construct duplicate OpenMpInspectorWidget unless activated.
    {
        MpiDiagnosticsWidget diag;
        QVERIFY2(diag.openMpInspectorWidget() == nullptr,
                 "MpiDiagnosticsWidget must not eagerly construct embedded OpenMpInspectorWidget");
        diag.setActiveSubView(MpiDiagnosticsWidget::DiagnosticsSubView::OpenMpInspector);
        QVERIFY2(diag.openMpInspectorWidget() != nullptr,
                 "setActiveSubView(OpenMpInspector) must materialize embedded OpenMpInspectorWidget");
    }

    // 3. MemView defers MemoryProfilerWidget until LIBRARY MEMORY MAP is toggled.
    {
        MemView mv;
        QVERIFY2(mv.memoryProfiler() == nullptr,
                 "MemView must not eagerly construct MemoryProfilerWidget");
        auto* mapBtn = mv.findChild<QPushButton*>(QStringLiteral("memMapModeBtn"));
        QVERIFY(mapBtn != nullptr);
        mapBtn->click();
        QApplication::processEvents();
        QVERIFY2(mv.memoryProfiler() != nullptr && mv.isMemoryMapMode(),
                 "Clicking LIBRARY MEMORY MAP must materialize MemoryProfilerWidget");
    }

    // 4. Fresh MainWindow startup keeps hidden docks & inactive bottom tabs unmaterialized.
    QTemporaryDir cfgTmp;
    QVERIFY(cfgTmp.isValid());
    const QByteArray prevTestCfgEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    auto restoreCfgGuard = qScopeGuard([prevTestCfgEnv]() {
        if (prevTestCfgEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
        else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevTestCfgEnv);
    });
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());

    MainWindow mw;
    mw.resize(1440, 900);
    mw.show();
    QApplication::processEvents();

    // Hidden dock shells exist with exact objectNames for saveState()/restoreState(),
    // while their heavy interiors remain unmaterialized placeholders.
    const QStringList hiddenDockNames = {
        QStringLiteral("OpenMpInspectorDock"),
        QStringLiteral("ServerRackDock"),
        QStringLiteral("RegisterViewDock"),
        QStringLiteral("SymbolsDock"),
        QStringLiteral("PluginReportDock"),
        QStringLiteral("ExecutionControlDock"),
    };
    for (const QString& dockName : hiddenDockNames) {
        auto* dock = mw.findChild<QDockWidget*>(dockName);
        QVERIFY2(dock != nullptr, qPrintable(QStringLiteral("Missing dock shell: %1").arg(dockName)));
        QVERIFY2(!mw.isDockMaterialized(dockName),
                 qPrintable(QStringLiteral("Hidden dock %1 must remain unmaterialized at default startup").arg(dockName)));
    }
    QVERIFY2(!mw.isDisassemblyMaterialized(),
             "DisassemblyView must remain unmaterialized in default SourceOnly startup");
    QVERIFY(mw.findChild<OpenMpInspectorWidget*>() == nullptr);
    QVERIFY(mw.findChild<ServerRackView*>() == nullptr);
    QVERIFY(mw.findChild<RegisterView*>() == nullptr);
    QVERIFY(mw.findChild<SymbolsDockWidget*>() == nullptr);
    QVERIFY(mw.findChild<DisassemblyView*>() == nullptr);

    // Inactive bottom tabs remain unmaterialized placeholders until selected or accessed.
    const QStringList lazyTabNames = {
        QStringLiteral("TerminalDock"),
        QStringLiteral("ReferenceManualWidget"),
        QStringLiteral("MpiDiagnosticsWidget"),
        QStringLiteral("MemViewDock"),
        QStringLiteral("GdbConsoleWidget"),
        QStringLiteral("ExpressionEvaluatorDock"),
        QStringLiteral("FindInFilesDock"),
        QStringLiteral("HpcConsoleDock"),
    };
    for (const QString& tabName : lazyTabNames) {
        QVERIFY2(!mw.isBottomTabMaterialized(tabName),
                 qPrintable(QStringLiteral("Inactive bottom tab %1 must remain unmaterialized at startup").arg(tabName)));
    }
    QVERIFY(mw.findChild<TerminalDockWidget*>() == nullptr);
    QVERIFY(mw.findChild<ReferenceManualWidget*>() == nullptr);
    QVERIFY(mw.findChild<MpiDiagnosticsWidget*>() == nullptr);
    QVERIFY(mw.findChild<MemView*>() == nullptr);

    // Capture pre-materialization state blob, materialize hidden docks via user toggles,
    // verify saveState()/restoreState() round-trip and live signal wiring.
    const QByteArray initialState = mw.saveState();
    QVERIFY(!initialState.isEmpty());

    auto* ompDock = mw.findChild<QDockWidget*>(QStringLiteral("OpenMpInspectorDock"));
    QVERIFY(ompDock != nullptr);
    ompDock->toggleViewAction()->trigger();
    QApplication::processEvents();
    QVERIFY2(mw.isDockMaterialized(QStringLiteral("OpenMpInspectorDock")),
             "Showing OpenMpInspectorDock must materialize OpenMpInspectorWidget");
    QVERIFY(mw.findChild<OpenMpInspectorWidget*>() != nullptr);

    auto* regDock = mw.findChild<QDockWidget*>(QStringLiteral("RegisterViewDock"));
    auto* rackDock = mw.findChild<QDockWidget*>(QStringLiteral("ServerRackDock"));
    auto* symDock = mw.findChild<QDockWidget*>(QStringLiteral("SymbolsDock"));
    QVERIFY(regDock && rackDock && symDock);
    regDock->setVisible(true);
    rackDock->setVisible(true);
    symDock->setVisible(true);
    QApplication::processEvents();
    QVERIFY(mw.isDockMaterialized(QStringLiteral("RegisterViewDock")));
    QVERIFY(mw.isDockMaterialized(QStringLiteral("ServerRackDock")));
    QVERIFY(mw.isDockMaterialized(QStringLiteral("SymbolsDock")));
    QVERIFY(mw.findChild<RegisterView*>() != nullptr);
    QVERIFY(mw.findChild<ServerRackView*>() != nullptr);
    QVERIFY(mw.findChild<SymbolsDockWidget*>() != nullptr);

    // Save state with materialized docks visible, then restore initial state and re-restore visible state.
    const QByteArray materializedState = mw.saveState();
    QVERIFY(mw.restoreState(initialState));
    QApplication::processEvents();
    QVERIFY(ompDock->isHidden());
    QVERIFY(mw.restoreState(materializedState));
    QApplication::processEvents();
    QVERIFY(!ompDock->isHidden());

    // Selecting inactive bottom tabs materializes them in-place with intact signal connections.
    auto* bottomTabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
    QVERIFY(bottomTabs != nullptr);
    auto selectBottomTabByTargetName = [&](const QString& targetObj) -> QWidget* {
        for (int i = 0; i < bottomTabs->count(); ++i) {
            if (gridlock::ui::effectiveTabObjectName(bottomTabs->widget(i)) == targetObj) {
                bottomTabs->setTabVisible(i, true);
                bottomTabs->setCurrentIndex(i);
                QApplication::processEvents();
                return bottomTabs->widget(i);
            }
        }
        return nullptr;
    };

    QWidget* mpiPage = selectBottomTabByTargetName(QStringLiteral("MpiDiagnosticsWidget"));
    QVERIFY2(qobject_cast<MpiDiagnosticsWidget*>(mpiPage) != nullptr &&
             mw.isBottomTabMaterialized(QStringLiteral("MpiDiagnosticsWidget")),
             "Selecting MPI Diagnostics tab must materialize MpiDiagnosticsWidget");
    // Verify jumpToFrameRequested signal wiring on lazily materialized MpiDiagnosticsWidget.
    auto* mpiW = qobject_cast<MpiDiagnosticsWidget*>(mpiPage);
    emit mpiW->jumpToFrameRequested(3);
    QApplication::processEvents();
    QCOMPARE(mw.focusedRank(), 3);

    QWidget* refPage = selectBottomTabByTargetName(QStringLiteral("ReferenceManualWidget"));
    QVERIFY2(qobject_cast<ReferenceManualWidget*>(refPage) != nullptr &&
             mw.isBottomTabMaterialized(QStringLiteral("ReferenceManualWidget")),
             "Selecting Reference Manual tab must materialize ReferenceManualWidget");

    QWidget* termPage = selectBottomTabByTargetName(QStringLiteral("TerminalDock"));
    QVERIFY2(qobject_cast<TerminalDockWidget*>(termPage) != nullptr &&
             mw.isBottomTabMaterialized(QStringLiteral("TerminalDock")),
             "Selecting Terminal tab must materialize TerminalDockWidget");

    // Switching to non-SourceOnly mode materializes DisassemblyView cleanly.
    mw.setEditorViewMode(MainWindow::EditorViewMode::SplitSourceAsm);
    QApplication::processEvents();
    QVERIFY2(mw.isDisassemblyMaterialized() && mw.findChild<DisassemblyView*>() != nullptr,
             "Switching to SplitSourceAsm must materialize DisassemblyView");

    mw.close();
}
