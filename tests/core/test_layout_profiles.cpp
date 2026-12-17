#include <QTemporaryDir>
#include <QtTest>

#include "core/managers/ConfigManager.hpp"

using namespace gridlock::core;

class TestLayoutProfiles : public QObject {
  Q_OBJECT

 private slots:
  void testDefaultSeedingAndCrud();
  void testTomlRoundTripPersistence();
};

void TestLayoutProfiles::testDefaultSeedingAndCrud() {
  QTemporaryDir tmpDir;
  QVERIFY(tmpDir.isValid());
  ConfigManager::setConfigDirectoryOverride(tmpDir.path());
  auto& cfg = ConfigManager::instance();
  cfg.loadConfig();

  const auto defaults = cfg.layoutProfiles();
  QCOMPARE(defaults.size(), 3);
  QCOMPARE(defaults.at(0).id, QStringLiteral("source"));
  QCOMPARE(defaults.at(0).name, QStringLiteral("Source"));
  QVERIFY(defaults.at(0).isBuiltIn);
  QCOMPARE(defaults.at(1).id, QStringLiteral("debug"));
  QCOMPARE(defaults.at(1).name, QStringLiteral("Debug"));
  QVERIFY(defaults.at(1).isBuiltIn);
  QCOMPARE(defaults.at(2).id, QStringLiteral("binary"));
  QCOMPARE(defaults.at(2).name, QStringLiteral("Binary"));
  QVERIFY(defaults.at(2).isBuiltIn);
  QCOMPARE(cfg.activeLayoutProfileId(), QStringLiteral("source"));

  // Built-in profiles cannot be deleted.
  QVERIFY(!cfg.deleteLayoutProfile(QStringLiteral("source")));
  QVERIFY(!cfg.deleteLayoutProfile(QStringLiteral("debug")));
  QVERIFY(!cfg.deleteLayoutProfile(QStringLiteral("binary")));

  // Add custom profile; reject empty or duplicate names.
  QVERIFY(cfg.addLayoutProfile(QStringLiteral("   ")).isEmpty());
  QVERIFY(cfg.addLayoutProfile(QStringLiteral("Source")).isEmpty());
  const QString customId = cfg.addLayoutProfile(
      QStringLiteral("MPI Profiling"), QStringLiteral("U1RBVEVfMQ=="),
      {QStringLiteral("MPI Diagnostics"), QStringLiteral("Caliper Report")});
  QVERIFY(!customId.isEmpty());
  QVERIFY(cfg.addLayoutProfile(QStringLiteral("mpi profiling")).isEmpty());

  // Rename custom profile; reject empty or duplicate rename.
  QVERIFY(!cfg.renameLayoutProfile(customId, QStringLiteral("")));
  QVERIFY(!cfg.renameLayoutProfile(customId, QStringLiteral("Debug")));
  QVERIFY(cfg.renameLayoutProfile(customId, QStringLiteral("HPC Trace")));

  // Activate custom profile, then delete it and verify fallback to "source".
  QVERIFY(cfg.setActiveLayoutProfile(customId));
  QCOMPARE(cfg.activeLayoutProfileId(), customId);
  QVERIFY(cfg.deleteLayoutProfile(customId));
  QCOMPARE(cfg.activeLayoutProfileId(), QStringLiteral("source"));

  // Resetting built-ins restores factory names/states.
  QVERIFY(cfg.renameLayoutProfile(QStringLiteral("source"), QStringLiteral("Coding")));
  cfg.resetBuiltInLayoutProfiles();
  QCOMPARE(cfg.layoutProfiles().at(0).name, QStringLiteral("Source"));

  ConfigManager::setConfigDirectoryOverride(QString());
}

void TestLayoutProfiles::testTomlRoundTripPersistence() {
  QTemporaryDir tmpDir;
  QVERIFY(tmpDir.isValid());
  ConfigManager::setConfigDirectoryOverride(tmpDir.path());
  auto& cfg = ConfigManager::instance();
  cfg.loadConfig();

  const QString id = cfg.addLayoutProfile(
      QStringLiteral("Kernel Lab"), QStringLiteral("QUJDRA=="),
      {QStringLiteral("Disassembly / CFG"), QStringLiteral("Memory View")});
  QVERIFY(!id.isEmpty());
  QVERIFY(cfg.setActiveLayoutProfile(id));

  // Reload from disk and verify custom profile + active selection survived.
  cfg.loadConfig();
  QCOMPARE(cfg.activeLayoutProfileId(), id);
  const auto reloaded = cfg.layoutProfiles();
  bool found = false;
  for (const auto& p : reloaded) {
    if (p.id == id) {
      found = true;
      QCOMPARE(p.name, QStringLiteral("Kernel Lab"));
      QVERIFY(!p.isBuiltIn);
      QCOMPARE(p.windowStateBase64, QStringLiteral("QUJDRA=="));
      QCOMPARE(p.visibleDocks.size(), 2);
    }
  }
  QVERIFY(found);

  ConfigManager::setConfigDirectoryOverride(QString());
}

QTEST_MAIN(TestLayoutProfiles)
#include "test_layout_profiles.moc"
