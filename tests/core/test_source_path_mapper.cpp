/**
 * @file test_source_path_mapper.cpp
 * @brief Unit tests for DWARF source-path remapping, longest-prefix precedence,
 *        `[debugger.source_map]` TOML round-trip, and multi-rank GDB/MI `-gdb-set substitute-path`.
 */

#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/utils/SourcePathMapper.hpp"

using gridlock::core::utils::SourcePathMapper;
using gridlock::core::utils::SourceSubstitution;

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
}  // namespace

class TestSourcePathMapper : public QObject {
  Q_OBJECT

 private slots:
  void testPrefixRemappingAndLongestPrefixPrecedence() {
    const std::vector<SourceSubstitution> rules = {
        {QStringLiteral("/tmp/spack-stage"), QStringLiteral("/opt/src")},
        {QStringLiteral("/tmp/spack-stage/mfem-4.9/"), QStringLiteral("/home/dev/mfem")},
        {QStringLiteral("/tmp/spack-stage/mfem-4.9/linalg"), QStringLiteral("/home/dev/mfem-linalg-override")},
    };

    // Longest matching prefix wins.
    QCOMPARE(SourcePathMapper::remapPath(QStringLiteral("/tmp/spack-stage/mfem-4.9/linalg/solvers.cpp"), rules),
             QStringLiteral("/home/dev/mfem-linalg-override/solvers.cpp"));

    // Mid-length prefix matches sibling directory.
    QCOMPARE(SourcePathMapper::remapPath(QStringLiteral("/tmp/spack-stage/mfem-4.9/mesh/mesh.cpp"), rules),
             QStringLiteral("/home/dev/mfem/mesh/mesh.cpp"));

    // Path boundary safety: /tmp/spack-stage/mfem-4.90 must NOT match /tmp/spack-stage/mfem-4.9.
    QCOMPARE(SourcePathMapper::remapPath(QStringLiteral("/tmp/spack-stage/mfem-4.90/foo.cpp"), rules),
             QStringLiteral("/opt/src/mfem-4.90/foo.cpp"));

    // Unmatched path stays unchanged.
    QCOMPARE(SourcePathMapper::remapPath(QStringLiteral("/usr/include/stdio.h"), rules),
             QStringLiteral("/usr/include/stdio.h"));
  }

  void testGdbMiSubstitutePathFormatting() {
    QCOMPARE(SourcePathMapper::formatGdbSubstitutePathMi(
                 QStringLiteral("/tmp/spack-stage/mfem-4.9"),
                 QStringLiteral("/home/dev/mfem")).trimmed(),
             QStringLiteral("-gdb-set substitute-path \"/tmp/spack-stage/mfem-4.9\" \"/home/dev/mfem\""));

    // Injection / newline safety.
    QVERIFY(SourcePathMapper::formatGdbSubstitutePathMi(
                QStringLiteral("/tmp/a\n-exec-run"), QStringLiteral("/opt/b")).isEmpty());
    QVERIFY(SourcePathMapper::formatGdbSubstitutePathMi(QString(), QStringLiteral("/opt/b")).isEmpty());
  }

  void testTomlPersistenceAndMultiRankReplay() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());
    auto restoreWs = qScopeGuard([&]() { gridlock::core::ConfigManager::instance().setWorkspace(prevWs); });

    const std::vector<SourceSubstitution> rules = {
        {QStringLiteral("/tmp/spack-stage/mfem-4.9"), QStringLiteral("/home/dev/mfem")},
        {QStringLiteral("/build/hypre-2.31"), QStringLiteral("/home/dev/hypre")},
    };
    gridlock::core::ConfigManager::instance().saveSourceSubstitutions(rules);

    // Verify TOML section [debugger.source_map] is written in .gridlock/workspace.toml.
    QFile wf(QDir(wsDir.path()).filePath(QStringLiteral(".gridlock/workspace.toml")));
    QVERIFY(wf.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString tomlText = QString::fromUtf8(wf.readAll());
    QVERIFY2(tomlText.contains(QStringLiteral("[debugger.source_map]")), qPrintable(tomlText));

    // Verify round-trip load.
    const auto loaded = gridlock::core::ConfigManager::instance().sourceSubstitutions();
    QCOMPARE(loaded.size(), static_cast<size_t>(2));
    QCOMPARE(SourcePathMapper::remapPath(QStringLiteral("/tmp/spack-stage/mfem-4.9/linalg/solvers.cpp"), loaded),
             QStringLiteral("/home/dev/mfem/linalg/solvers.cpp"));

    // Verify multi-rank replay sends -gdb-set substitute-path to all ranks.
    gridlock::GdbRankCoordinator coord;
    QStringList rankCmds;
    connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb,
            [&](int rank, const QString& cmd) { rankCmds.append(QStringLiteral("R%1:%2").arg(rank).arg(cmd)); });
    coord.initializeMockSession(3);
    for (int r = 0; r < 3; ++r) {
      coord.processGdbOutput(
          r, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",func=\"main\",fullname=\"/tmp/app.cpp\",line=\"10\",args=[]}\n"));
    }
    rankCmds.clear();
    coord.syncSourceSubstitutionsToAllRanks();
    for (int r = 0; r < 3; ++r) {
      const QString exp1 = QStringLiteral("R%1:-gdb-set substitute-path \"/tmp/spack-stage/mfem-4.9\" \"/home/dev/mfem\"").arg(r);
      const QString exp2 = QStringLiteral("R%1:-gdb-set substitute-path \"/build/hypre-2.31\" \"/home/dev/hypre\"").arg(r);
      QVERIFY2(rankCmds.contains(exp1), qPrintable(rankCmds.join(" | ")));
      QVERIFY2(rankCmds.contains(exp2), qPrintable(rankCmds.join(" | ")));
    }
  }
};

QTEST_GUILESS_MAIN(TestSourcePathMapper)
#include "test_source_path_mapper.moc"
