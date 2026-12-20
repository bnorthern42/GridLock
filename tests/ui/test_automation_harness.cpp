/**
 * @file test_automation_harness.cpp
 * @brief Hermetic unit and offscreen UI tests for GridLockAutomationRunner and TestGenerator.
 */

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPlainTextEdit>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>

#ifdef __linux__
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "automation/GridLockAutomationRunner.hpp"
#include "automation/TestGenerator.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/widgets/mpi/MpiNetworkLogWidget.hpp"

namespace {

class ScopedEnvGuard {
 public:
  ScopedEnvGuard(const char* name, const QByteArray& value)
      : m_name(name), m_hadPrev(qEnvironmentVariableIsSet(name)), m_prev(qgetenv(name)) {
    qputenv(name, value);
  }
  ~ScopedEnvGuard() {
    if (m_hadPrev) qputenv(m_name, m_prev);
    else qunsetenv(m_name);
  }

 private:
  const char* m_name;
  bool m_hadPrev;
  QByteArray m_prev;
};

class ScopedCwdGuard {
 public:
  explicit ScopedCwdGuard(const QString& targetDir) : m_prev(QDir::currentPath()) {
    (void)QDir::setCurrent(targetDir);
  }
  ~ScopedCwdGuard() {
    (void)QDir::setCurrent(m_prev);
  }

 private:
  QString m_prev;
};

}  // namespace

class TestAutomationHarness : public QObject {
  Q_OBJECT

 private slots:
  void testTestGeneratorDeterministicOutputAndCompilerErrorPaths() {
#ifdef __linux__
    QTemporaryDir workDir;
    QTemporaryDir binDir;
    QVERIFY(workDir.isValid() && binDir.isValid());
    ScopedCwdGuard cwdGuard(workDir.path());

    const QString argsLog = workDir.filePath(QStringLiteral("mpicxx_args.txt"));
    const QString mockMpicxx = binDir.filePath(QStringLiteral("mpicxx"));
    {
      QFile f(mockMpicxx);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write(
          "#!/bin/sh\n"
          "printf '%s\\n' \"$@\" > \"${GRIDLOCK_MOCK_MPICXX_LOG}\"\n"
          "if [ \"${GRIDLOCK_MOCK_MPICXX_FAIL:-0}\" = \"1\" ]; then\n"
          "  printf 'mock compiler failure\\n' >&2\n"
          "  exit 1\n"
          "fi\n"
          "printf '#!/bin/sh\\nexit 0\\n' > mock_mpi_test_bin\n"
          "chmod +x mock_mpi_test_bin\n"
          "exit 0\n");
    }
    QVERIFY(QFile::setPermissions(mockMpicxx,
                                  QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));

    const QByteArray origPath = qgetenv("PATH");
    ScopedEnvGuard logEnv("GRIDLOCK_MOCK_MPICXX_LOG", argsLog.toUtf8());

    // 1. Success path: deterministic C++ MPI source emitted and compiled via mpicxx.
    {
      ScopedEnvGuard pathEnv("PATH", binDir.path().toUtf8() + ":" + origPath);
      ScopedEnvGuard failEnv("GRIDLOCK_MOCK_MPICXX_FAIL", "0");
      QVERIFY(gridlock::backend::generateAndCompileTestTarget());

      QFile src1(workDir.filePath(QStringLiteral("mock_mpi_test.cpp")));
      QVERIFY(src1.open(QIODevice::ReadOnly | QIODevice::Text));
      const QByteArray bytes1 = src1.readAll();
      QVERIFY(bytes1.contains("#include <mpi.h>"));
      QVERIFY(bytes1.contains("MPI_Init(&argc, &argv);"));
      QVERIFY(bytes1.contains("MPI_Comm_rank(MPI_COMM_WORLD, &rank);"));
      QVERIFY(bytes1.contains("MPI_Finalize();"));

      QFile argFile(argsLog);
      QVERIFY(argFile.open(QIODevice::ReadOnly | QIODevice::Text));
      const QStringList args = QString::fromUtf8(argFile.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
      QCOMPARE(args, QStringList({QStringLiteral("-g"), QStringLiteral("mock_mpi_test.cpp"),
                                  QStringLiteral("-o"), QStringLiteral("mock_mpi_test_bin")}));

      // Second invocation must produce byte-for-byte identical output.
      QVERIFY(gridlock::backend::generateAndCompileTestTarget());
      QFile src2(workDir.filePath(QStringLiteral("mock_mpi_test.cpp")));
      QVERIFY(src2.open(QIODevice::ReadOnly | QIODevice::Text));
      QCOMPARE(src2.readAll(), bytes1);
    }

    // 2. Compiler non-zero exit returns false cleanly.
    {
      ScopedEnvGuard pathEnv("PATH", binDir.path().toUtf8() + ":" + origPath);
      ScopedEnvGuard failEnv("GRIDLOCK_MOCK_MPICXX_FAIL", "1");
      QVERIFY(!gridlock::backend::generateAndCompileTestTarget());
    }

    // 3. Missing mpicxx on stripped PATH returns false cleanly without crashing.
    {
      QTemporaryDir emptyBin;
      QVERIFY(emptyBin.isValid());
      ScopedEnvGuard pathEnv("PATH", emptyBin.path().toUtf8());
      QVERIFY(!gridlock::backend::generateAndCompileTestTarget());
    }

    // 4. Unwritable CWD returns false cleanly without crashing.
    if (::geteuid() != 0) {
      QTemporaryDir roDir;
      QVERIFY(roDir.isValid());
      QCOMPARE(::chmod(roDir.path().toUtf8().constData(), 0555), 0);
      auto restorePerm = qScopeGuard([&]() { (void)::chmod(roDir.path().toUtf8().constData(), 0755); });
      ScopedCwdGuard roCwd(roDir.path());
      QVERIFY(!gridlock::backend::generateAndCompileTestTarget());
    }
#else
    QSKIP("Mock shell shim test requires Linux");
#endif
  }

  void testAutomationRunnerSteppedExecutionAndMalformedInputs() {
#ifdef __linux__
    QTemporaryDir cfgDir;
    QTemporaryDir workDir;
    QTemporaryDir binDir;
    QVERIFY(cfgDir.isValid() && workDir.isValid() && binDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    ScopedCwdGuard cwdGuard(workDir.path());

    // Create mock `ninja` shim that logs invocations and exits per GRIDLOCK_MOCK_NINJA_FAIL.
    const QString mockNinja = binDir.filePath(QStringLiteral("ninja"));
    {
      QFile f(mockNinja);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write(
          "#!/bin/sh\n"
          "if [ \"$3\" = \"mpi_mm_bin\" ] && [ \"${GRIDLOCK_MOCK_NINJA_FAIL:-0}\" = \"1\" ]; then\n"
          "  printf 'mock ninja build error\\n' >&2\n"
          "  exit 1\n"
          "fi\n"
          "printf 'mock ninja ok: %s\\n' \"$*\"\n"
          "exit 0\n");
    }
    QVERIFY(QFile::setPermissions(mockNinja,
                                  QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));

    const QByteArray origPath = qgetenv("PATH");
    ScopedEnvGuard pathEnv("PATH", binDir.path().toUtf8() + ":" + origPath);

    gridlock::ui::MainWindow mw;
    mw.resize(1280, 760);
    QApplication::processEvents();

    // 1. Missing tests/mpi_mm.c input: Step 1 logs missing-file error cleanly without crashing.
    {
      auto* runner = new gridlock::backend::GridLockAutomationRunner(&mw, &mw);
      runner->runNextStep();  // step 1
      QApplication::processEvents();
      if (auto* log = mw.networkLog()) {
        auto* logEdit = log->findChild<QPlainTextEdit*>();
        if (logEdit) {
          QVERIFY(logEdit->toPlainText().contains(QStringLiteral("tests/mpi_mm.c not found")));
        }
      }
      mw.setCoordinator(nullptr);
      delete runner;
    }

    // Seed minimal tests/mpi_mm.c inside isolated temporary CWD.
    QVERIFY(QDir(workDir.path()).mkpath(QStringLiteral("tests")));
    const QString mpiMmPath = workDir.filePath(QStringLiteral("tests/mpi_mm.c"));
    {
      QFile f(mpiMmPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("int main(void) {\n  int x = 1;\n  return x;\n}\n");
    }

    // 2. Failing mock ninja reports "Compilation failed!" cleanly.
    {
      ScopedEnvGuard failEnv("GRIDLOCK_MOCK_NINJA_FAIL", "1");
      auto* runner = new gridlock::backend::GridLockAutomationRunner(&mw, &mw);
      runner->runNextStep();  // step 1
      QApplication::processEvents();
      if (auto* log = mw.networkLog()) {
        auto* logEdit = log->findChild<QPlainTextEdit*>();
        if (logEdit) {
          QVERIFY(logEdit->toPlainText().contains(QStringLiteral("Compilation failed!")));
        }
      }
      mw.setCoordinator(nullptr);
      delete runner;
    }

    // 3. Full stepped execution (steps 1..5 + extra out-of-range tick + startTestSequence timer stop).
    {
      ScopedEnvGuard okEnv("GRIDLOCK_MOCK_NINJA_FAIL", "0");
      auto* runner = new gridlock::backend::GridLockAutomationRunner(&mw, &mw);
      runner->startTestSequence();
      runner->runNextStep();  // step 1: compile & load
      runner->runNextStep();  // step 2: startDebuggingSession (missing build/mpi_mm_bin degrades cleanly)
      runner->runNextStep();  // step 3: insertBreakpoint
      runner->runNextStep();  // step 4: runAll
      runner->runNextStep();  // step 5: stop timer
      runner->runNextStep();  // step 6: out-of-range safe no-op
      QApplication::processEvents();

      QVERIFY(QDir(workDir.filePath(QStringLiteral("build"))).exists());
      if (auto* log = mw.networkLog()) {
        auto* logEdit = log->findChild<QPlainTextEdit*>();
        if (logEdit) {
          QVERIFY(logEdit->toPlainText().contains(QStringLiteral("Compilation succeeded.")));
        }
      }

      // Trigger rankStateChanged with stopped line > 0 and running/line == 0 states via coordinator.
      auto* coord = dynamic_cast<gridlock::GdbRankCoordinator*>(mw.coordinator());
      QVERIFY(coord != nullptr);
      gridlock::RankState stopped;
      stopped.setExecutionState(gridlock::RankExecutionState::Stopped);
      stopped.currentLine = 2;
      emit coord->rankStateChanged(0, stopped);

      gridlock::RankState running;
      running.setExecutionState(gridlock::RankExecutionState::Running);
      running.currentLine = 0;
      emit coord->rankStateChanged(0, running);
      QApplication::processEvents();

      mw.setCoordinator(nullptr);
      delete runner;
    }
#else
    QSKIP("Mock shell shim test requires Linux");
#endif
  }
};

QTEST_MAIN(TestAutomationHarness)
#include "test_automation_harness.moc"
