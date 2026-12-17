/// @file test_meson_root_discovery.cpp
/// @brief Focused unit test for BuildProfileManager::findMesonProjectRoot().

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include "../../src/core/project/BuildProfileManager.hpp"

class TestMesonRootDiscovery : public QObject {
  Q_OBJECT

 private slots:
  void testWalksUpFromNestedSubdirToProjectRoot() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    const QString rootPath = QDir::cleanPath(tmpDir.path());
    const QString subPath = QDir::cleanPath(tmpDir.filePath(QStringLiteral("sub")));
    QVERIFY(QDir().mkpath(subPath));

    {
      QFile rootMeson(rootPath + QStringLiteral("/meson.build"));
      QVERIFY(rootMeson.open(QIODevice::WriteOnly | QIODevice::Text));
      rootMeson.write("# Top-level comment\n\nproject('demo', 'cpp')\nsubdir('sub')\n");
    }
    {
      QFile subMeson(subPath + QStringLiteral("/meson.build"));
      QVERIFY(subMeson.open(QIODevice::WriteOnly | QIODevice::Text));
      subMeson.write("# Nested target only\nexecutable('demo_sub', 'main.cpp')\n");
    }
    const QString subSrc = subPath + QStringLiteral("/main.cpp");
    {
      QFile src(subSrc);
      QVERIFY(src.open(QIODevice::WriteOnly | QIODevice::Text));
      src.write("int main() { return 0; }\n");
    }

    QCOMPARE(gridlock::core::BuildProfileManager::findMesonProjectRoot(subPath), rootPath);
    QCOMPARE(gridlock::core::BuildProfileManager::findMesonProjectRoot(subSrc), rootPath);
    QCOMPARE(gridlock::core::BuildProfileManager::resolveProjectRoot(subSrc, subPath), rootPath);
  }
};

QTEST_MAIN(TestMesonRootDiscovery)
#include "test_meson_root_discovery.moc"
