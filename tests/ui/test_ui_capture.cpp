/**
 * @file test_ui_capture.cpp
 * @brief Focused UI tests for ProjectExplorer fuzzy file search and MPI/Slurm environment safety.
 */

#include "test_ui.hpp"

#include <functional>

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLineEdit>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QTreeView>
#include <QtTest/QtTest>

#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../src/core/hpc/system/LocalSlurmBackend.hpp"
#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/ui/widgets/explorer/ProjectExplorerWidget.hpp"

void TestMainWindowUI::testProjectFilesFuzzySearch() {
    QTemporaryDir projDir;
    QVERIFY(projDir.isValid());
    auto touch = [&](const QString& relPath) -> QString {
        const QString absPath = QDir(projDir.path()).filePath(relPath);
        if (!QDir().mkpath(QFileInfo(absPath).absolutePath())) return QString();
        QFile f(absPath);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return QString();
        f.write("// fixture\n");
        f.close();
        return QFileInfo(absPath).absoluteFilePath();
    };

    const QString mwCpp = touch(QStringLiteral("src/ui/MainWindow.cpp"));
    const QString mwBuildCpp = touch(QStringLiteral("src/ui/MainWindowBuild.cpp"));
    const QString slurmCpp = touch(QStringLiteral("src/core/hpc/LocalSlurmBackend.cpp"));
    QVERIFY(!mwCpp.isEmpty() && !mwBuildCpp.isEmpty() && !slurmCpp.isEmpty());
    QVERIFY(!touch(QStringLiteral("docs/guide.md")).isEmpty());
    QVERIFY(!touch(QStringLiteral("builddir/MainWindow.cpp.o")).isEmpty());

    gridlock::ui::ProjectExplorerWidget explorer;
    explorer.resize(300, 520);
    explorer.setRootPath(projDir.path());
    explorer.show();
    QApplication::processEvents();

    auto* filterEdit = explorer.findChild<QLineEdit*>(QStringLiteral("explorerFilterEdit"));
    auto* tree = explorer.findChild<QTreeView*>();
    QVERIFY(filterEdit && tree && tree->model());

    auto collectVisibleNodes = [&](QStringList& outNames, QModelIndex* outMwIdx) {
        outNames.clear();
        std::function<void(const QModelIndex&)> walk = [&](const QModelIndex& parent) {
            const int rows = tree->model()->rowCount(parent);
            for (int r = 0; r < rows; ++r) {
                const QModelIndex idx = tree->model()->index(r, 0, parent);
                const QString name = idx.data().toString();
                outNames.append(name);
                if (outMwIdx && name == QLatin1String("MainWindow.cpp")) *outMwIdx = idx;
                walk(idx);
            }
        };
        walk(tree->rootIndex());
    };

    // 1. Substring search across unexpanded nested directories ("mainwindow").
    filterEdit->setText(QStringLiteral("mainwindow"));
    QApplication::processEvents();
    QStringList names;
    QModelIndex mwIdx;
    collectVisibleNodes(names, &mwIdx);
    QVERIFY2(names.contains(QStringLiteral("MainWindow.cpp")) && names.contains(QStringLiteral("MainWindowBuild.cpp")),
             qPrintable(names.join(QStringLiteral(", "))));
    QVERIFY2(!names.contains(QStringLiteral("docs")) && !names.contains(QStringLiteral("guide.md")) &&
             !names.contains(QStringLiteral("builddir")) && !names.contains(QStringLiteral("MainWindow.cpp.o")),
             qPrintable(names.join(QStringLiteral(", "))));
    QVERIFY(mwIdx.isValid() && mwIdx.parent().isValid() && mwIdx.parent().parent().isValid());
    QVERIFY2(tree->isExpanded(mwIdx.parent()) && tree->isExpanded(mwIdx.parent().parent()),
             "Matching ancestor folders (src -> ui) must auto-expand when filtering");

    // Double-clicking a filtered result emits fileDoubleClicked with the exact absolute path.
    QSignalSpy openSpy(&explorer, &gridlock::ui::ProjectExplorerWidget::fileDoubleClicked);
    emit tree->doubleClicked(mwIdx);
    QCOMPARE(openSpy.count(), 1);
    QCOMPARE(openSpy.takeFirst().at(0).toString(), mwCpp);

    // 2. Fuzzy subsequence queries ("mwbuild" and "slurmback").
    filterEdit->setText(QStringLiteral("mwbuild"));
    QApplication::processEvents();
    collectVisibleNodes(names, nullptr);
    QVERIFY2(names.contains(QStringLiteral("MainWindowBuild.cpp")) && !names.contains(QStringLiteral("MainWindow.cpp")) &&
             !names.contains(QStringLiteral("docs")) && !names.contains(QStringLiteral("builddir")),
             qPrintable(names.join(QStringLiteral(", "))));
    QVERIFY(QFileInfo::exists(mwBuildCpp));

    filterEdit->setText(QStringLiteral("slurmback"));
    QApplication::processEvents();
    collectVisibleNodes(names, nullptr);
    QVERIFY2(names.contains(QStringLiteral("LocalSlurmBackend.cpp")) && !names.contains(QStringLiteral("docs")),
             qPrintable(names.join(QStringLiteral(", "))));
    QVERIFY(QFileInfo::exists(slurmCpp));

    // 3. Clearing the filter restores the unexpanded root directory view.
    filterEdit->clear();
    QApplication::processEvents();
    const QModelIndex rootIdx = tree->rootIndex();
    QTRY_VERIFY_WITH_TIMEOUT(([&]() {
        QStringList rootKids;
        for (int r = 0; r < tree->model()->rowCount(rootIdx); ++r) {
            rootKids << tree->model()->index(r, 0, rootIdx).data().toString();
        }
        return rootKids.contains(QStringLiteral("src")) && rootKids.contains(QStringLiteral("docs"));
    })(), 3000);
    for (int r = 0; r < tree->model()->rowCount(rootIdx); ++r) {
        QVERIFY2(!tree->isExpanded(tree->model()->index(r, 0, rootIdx)),
                 "Clearing the filter bar must restore the collapsed root tree");
    }

    // 4. Consistent fuzzy subsequence matching on SYMBOLS tab ("mpinit" -> "MPI_Init").
    explorer.setSymbols({{QStringLiteral("MPI_Init"), 0x401050ULL, 16}, {QStringLiteral("compute_flux"), 0x401200ULL, 32}});
    explorer.setSymbolsMode(true);
    filterEdit->setText(QStringLiteral("mpinit"));
    QApplication::processEvents();
    QCOMPARE(explorer.symbolCount(), 1);
}

void TestMainWindowUI::testMpiLdLibraryPathAndSlurmDestructorCancel() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString fakeOmpiLib = tmpDir.filePath(QStringLiteral("ompi_lib"));
    const QString missingLib = tmpDir.filePath(QStringLiteral("missing_ompi"));
    QVERIFY(QDir().mkpath(fakeOmpiLib));
    const QStringList candidates = {missingLib, fakeOmpiLib};

    // 1. Preserve Spack / MPICH / Intel MPI environments and custom mpirun paths untouched.
    QProcessEnvironment spackEnv;
    spackEnv.insert(QStringLiteral("LD_LIBRARY_PATH"), QStringLiteral("/opt/spack/mpich/lib:/usr/local/lib"));
    QCOMPARE(gridlock::GdbRankCoordinator::resolveMpiLdLibraryPath(spackEnv, QStringLiteral("/usr/lib64/openmpi/bin/mpirun"), candidates),
             QStringLiteral("/opt/spack/mpich/lib:/usr/local/lib"));
    QProcessEnvironment intelEnv;
    intelEnv.insert(QStringLiteral("I_MPI_ROOT"), QStringLiteral("/opt/intel/oneapi/mpi/latest"));
    intelEnv.insert(QStringLiteral("LD_LIBRARY_PATH"), QStringLiteral("/custom/app/lib"));
    QCOMPARE(gridlock::GdbRankCoordinator::resolveMpiLdLibraryPath(intelEnv, QStringLiteral("/usr/lib64/openmpi/bin/mpirun"), candidates),
             QStringLiteral("/custom/app/lib"));
    QProcessEnvironment customBinEnv;
    customBinEnv.insert(QStringLiteral("LD_LIBRARY_PATH"), QStringLiteral("/custom/lib"));
    QCOMPARE(gridlock::GdbRankCoordinator::resolveMpiLdLibraryPath(customBinEnv, QStringLiteral("/opt/mpich/bin/mpiexec"), candidates),
             QStringLiteral("/custom/lib"));

    // 2. Append (never prepend) only existing system OpenMPI dirs when system OpenMPI is active.
    QCOMPARE(gridlock::GdbRankCoordinator::resolveMpiLdLibraryPath(customBinEnv, QStringLiteral("/usr/lib64/openmpi/bin/mpirun"), candidates),
             QStringLiteral("/custom/lib:") + fakeOmpiLib);
    QCOMPARE(gridlock::GdbRankCoordinator::resolveMpiLdLibraryPath(QProcessEnvironment(), QStringLiteral("/usr/lib/openmpi/bin/mpiexec"), candidates),
             fakeOmpiLib);

    // 3. LocalSlurmBackend destructor cancels an active job via detached scancel if cancelActiveJob() was not called.
    const QString scancelLog = tmpDir.filePath(QStringLiteral("dtor_scancel.log"));
    auto mkShim = [&](const QString& name, const QString& body) {
        QFile f(tmpDir.filePath(name));
        const bool ok = f.open(QIODevice::WriteOnly | QIODevice::Text) && f.write(body.toUtf8()) >= 0;
        f.close();
        return ok && QFile::setPermissions(tmpDir.filePath(name), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    };
    QVERIFY(mkShim(QStringLiteral("sbatch"), QStringLiteral("#!/bin/sh\necho \"99412\"\n")));
    QVERIFY(mkShim(QStringLiteral("squeue"), QStringLiteral("#!/bin/sh\necho \"PENDING\"\n")));
    QVERIFY(mkShim(QStringLiteral("scancel"), QStringLiteral("#!/bin/sh\necho \"$1\" > \"%1\"\n").arg(scancelLog)));
    const auto prevSlurm = gridlock::core::ConfigManager::instance().slurmSettings();
    auto testSlurm = prevSlurm;
    testSlurm.sbatchPath = tmpDir.filePath(QStringLiteral("sbatch"));
    testSlurm.squeuePath = tmpDir.filePath(QStringLiteral("squeue"));
    gridlock::core::ConfigManager::instance().saveSlurmSettings(testSlurm);
    {
        gridlock::core::LocalSlurmBackend backend;
        backend.setStagingDirectory(tmpDir.path());
        backend.setPollIntervalMs(60000);
        backend.submitDebugJob(QStringLiteral("#!/bin/bash\n#SBATCH --nodes=1\n#SBATCH --ntasks=1\n{BINARY}\n"), QStringLiteral("/bin/true"));
        QTRY_COMPARE_WITH_TIMEOUT(backend.activeJobId(), 99412, 3000);
    }
    gridlock::core::ConfigManager::instance().saveSlurmSettings(prevSlurm);
    QTRY_VERIFY_WITH_TIMEOUT(([&]() {
        QFile lf(scancelLog);
        return lf.open(QIODevice::ReadOnly | QIODevice::Text) && QString::fromUtf8(lf.readAll()).trimmed() == QStringLiteral("99412");
    })(), 3000);
}
