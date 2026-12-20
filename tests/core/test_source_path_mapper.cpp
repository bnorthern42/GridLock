/**
 * @file test_source_path_mapper.cpp
 * @brief Unit tests for DWARF source-path remapping, longest-prefix precedence,
 *        `[debugger.source_map]` TOML round-trip, and multi-rank GDB/MI `-gdb-set substitute-path`.
 */

#include <QDir>
#include <QFile>
#include <QFileInfo>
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

    // Empty path or empty rules return input unchanged.
    QCOMPARE(SourcePathMapper::remapPath(QString(), rules), QString());
    QCOMPARE(SourcePathMapper::remapPath(QStringLiteral("/tmp/spack-stage/a.cpp"), {}),
             QStringLiteral("/tmp/spack-stage/a.cpp"));

    // Rule order independence: longest prefix still wins when listed before shorter prefixes.
    const std::vector<SourceSubstitution> reversedRules = {
        {QStringLiteral("/tmp/spack-stage/mfem-4.9/linalg"), QStringLiteral("/home/dev/mfem-linalg-override")},
        {QStringLiteral("/tmp/spack-stage/mfem-4.9/"), QStringLiteral("/home/dev/mfem")},
        {QStringLiteral("/tmp/spack-stage"), QStringLiteral("/opt/src")},
        {QStringLiteral("/"), QStringLiteral("/sysroot")},
    };
    QCOMPARE(SourcePathMapper::remapPath(QStringLiteral("/tmp/spack-stage/mfem-4.9/linalg/cg.cpp"), reversedRules),
             QStringLiteral("/home/dev/mfem-linalg-override/cg.cpp"));
    QCOMPARE(SourcePathMapper::remapPath(QStringLiteral("/etc/config.h"), reversedRules),
             QStringLiteral("/sysroot/etc/config.h"));
  }

  void testTrailingSlashConsistencyAndSymlinkNormalization() {
    // Trailing slashes and surrounding whitespace are stripped while preserving root "/".
    QCOMPARE(SourcePathMapper::normalizePrefix(QStringLiteral("/")), QStringLiteral("/"));
    QCOMPARE(SourcePathMapper::normalizePrefix(QStringLiteral("///")), QStringLiteral("/"));
    QCOMPARE(SourcePathMapper::normalizePrefix(QStringLiteral("  /opt/build/src///  ")),
             QStringLiteral("/opt/build/src"));
    QCOMPARE(SourcePathMapper::normalizePrefix(QStringLiteral("   ")), QString());

    const std::vector<SourceSubstitution> slashRules = {
        {QStringLiteral("/build/app///"), QStringLiteral("/local/app///")},
        {QStringLiteral("/build/root-target/"), QStringLiteral("/")},
        {QStringLiteral("   "), QStringLiteral("/ignored")},
        {QStringLiteral("/ignored-empty-to"), QStringLiteral("   ")},
    };
    // Exact directory match with or without trailing slash produces identical normalized output.
    QCOMPARE(SourcePathMapper::remapPath(QStringLiteral("/build/app"), slashRules),
             QStringLiteral("/local/app"));
    QCOMPARE(SourcePathMapper::remapPath(QStringLiteral("/build/app/"), slashRules),
             QStringLiteral("/local/app"));
    QCOMPARE(SourcePathMapper::remapPath(QStringLiteral("/build/app/src/main.cpp"), slashRules),
             QStringLiteral("/local/app/src/main.cpp"));
    // Remapping to root "/" must not create a double leading slash.
    QCOMPARE(SourcePathMapper::remapPath(QStringLiteral("/build/root-target/include/vec.hpp"), slashRules),
             QStringLiteral("/include/vec.hpp"));

    // Symlink normalization: remapped paths targeting a local symlinked directory preserve
    // lexical consistency and resolve to the canonical target file on disk.
    QTemporaryDir tmpRoot;
    QVERIFY(tmpRoot.isValid());
    const QString realDir = tmpRoot.filePath(QStringLiteral("real_src"));
    QVERIFY(QDir().mkpath(realDir));
    const QString realFile = realDir + QStringLiteral("/solver.cpp");
    {
      QFile f(realFile);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("int solve() { return 0; }\n");
    }
    const QString linkDir = tmpRoot.filePath(QStringLiteral("link_src"));
    QVERIFY(QFile::link(realDir, linkDir));

    const std::vector<SourceSubstitution> symlinkToRules = {
        {QStringLiteral("/ci/build/src///"), linkDir + QStringLiteral("///")},
    };
    const QString mappedViaLink = SourcePathMapper::remapPath(
        QStringLiteral("/ci/build/src/solver.cpp"), symlinkToRules);
    QCOMPARE(mappedViaLink, linkDir + QStringLiteral("/solver.cpp"));
    QCOMPARE(QFileInfo(mappedViaLink).canonicalFilePath(), QFileInfo(realFile).canonicalFilePath());

    // Canonicalizing a symlinked DWARF prefix into a rule also remaps cleanly without trailing slash drift.
    const std::vector<SourceSubstitution> symlinkFromRules = {
        {linkDir + QStringLiteral("/"), QFileInfo(realDir).canonicalFilePath() + QStringLiteral("/")},
    };
    QCOMPARE(SourcePathMapper::remapPath(linkDir + QStringLiteral("/solver.cpp"), symlinkFromRules),
             QFileInfo(realFile).canonicalFilePath());
  }

  void testCaseSensitivityAndReverseMappingCollisions() {
    // POSIX DWARF paths are case-sensitive: mismatched case must not trigger a rule.
    const std::vector<SourceSubstitution> caseRules = {
        {QStringLiteral("/Build/Src"), QStringLiteral("/local/upper")},
        {QStringLiteral("/build/src"), QStringLiteral("/local/lower")},
    };
    QCOMPARE(SourcePathMapper::remapPath(QStringLiteral("/Build/Src/Main.cpp"), caseRules),
             QStringLiteral("/local/upper/Main.cpp"));
    QCOMPARE(SourcePathMapper::remapPath(QStringLiteral("/build/src/Main.cpp"), caseRules),
             QStringLiteral("/local/lower/Main.cpp"));
    QCOMPARE(SourcePathMapper::remapPath(QStringLiteral("/BUILD/SRC/Main.cpp"), caseRules),
             QStringLiteral("/BUILD/SRC/Main.cpp"));

    // Reverse-mapping collisions: two distinct build prefixes mapped to the same local directory.
    const std::vector<SourceSubstitution> forwardRules = {
        {QStringLiteral("/build/stage_a"), QStringLiteral("/home/dev/shared")},
        {QStringLiteral("/build/stage_b"), QStringLiteral("/home/dev/shared")},
        {QStringLiteral("/build/stage_b/sub"), QStringLiteral("/home/dev/shared/sub")},
    };
    QCOMPARE(SourcePathMapper::remapPath(QStringLiteral("/build/stage_a/a.cpp"), forwardRules),
             QStringLiteral("/home/dev/shared/a.cpp"));
    QCOMPARE(SourcePathMapper::remapPath(QStringLiteral("/build/stage_b/b.cpp"), forwardRules),
             QStringLiteral("/home/dev/shared/b.cpp"));

    // Invert rules; colliding identical "/home/dev/shared" keys resolve deterministically to the
    // first rule while the more specific "/home/dev/shared/sub" child rule wins via longest prefix.
    std::vector<SourceSubstitution> reverseRules;
    reverseRules.reserve(forwardRules.size());
    for (const auto& [from, to] : forwardRules) {
      reverseRules.emplace_back(to, from);
    }
    QCOMPARE(SourcePathMapper::remapPath(QStringLiteral("/home/dev/shared/common.cpp"), reverseRules),
             QStringLiteral("/build/stage_a/common.cpp"));
    QCOMPARE(SourcePathMapper::remapPath(QStringLiteral("/home/dev/shared/sub/child.cpp"), reverseRules),
             QStringLiteral("/build/stage_b/sub/child.cpp"));

    // GDB/MI command formatting rejects control-character injections and escapes quotes/backslashes.
    QVERIFY(SourcePathMapper::formatGdbSubstitutePathMi(QString(), QStringLiteral("/local")).isEmpty());
    QVERIFY(SourcePathMapper::formatGdbSubstitutePathMi(QStringLiteral("/build"), QString()).isEmpty());
    QVERIFY(SourcePathMapper::formatGdbSubstitutePathMi(QStringLiteral("/build\n-gdb-exit"), QStringLiteral("/local")).isEmpty());
    QVERIFY(SourcePathMapper::formatGdbSubstitutePathMi(QStringLiteral("/build"), QStringLiteral("/local\r-exec-run")).isEmpty());
    QVERIFY(SourcePathMapper::formatGdbSubstitutePathMi(
                QString::fromUtf8("/build\0evil", 11), QStringLiteral("/local"))
                .isEmpty());

    const QString escapedCmd = SourcePathMapper::formatGdbSubstitutePathMi(
        QStringLiteral("/build/\"quoted\"\\dir/"), QStringLiteral("/local/\"dest\"/"));
    QCOMPARE(escapedCmd,
             QStringLiteral("-gdb-set substitute-path \"/build/\\\"quoted\\\"\\\\dir\" \"/local/\\\"dest\\\"\"\n"));

    const QStringList batch = SourcePathMapper::buildGdbSubstitutePathCommands({
        {QStringLiteral("/bad\ninject"), QStringLiteral("/local")},
        {QStringLiteral("/good/from/"), QStringLiteral("/good/to/")},
        {QString(), QStringLiteral("/ignored")},
    });
    QCOMPARE(batch.size(), 1);
    QCOMPARE(batch.first(), QStringLiteral("-gdb-set substitute-path \"/good/from\" \"/good/to\"\n"));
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

int run_source_path_mapper(int argc, char** argv) {
  TestSourcePathMapper tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_source_path_mapper.moc"
