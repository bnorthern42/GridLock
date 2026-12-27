/**
 * @file test_search_everywhere_extensions.cpp
 * @brief Headless Red-Green TDD suite verifying SearchEverywhereEngine::scanWorkspaceFiles()
 *        extension coverage (built-in languages, assembly, HPC, build/config files, exact filenames),
 *        binary/ignored-dir exclusions, and dynamic ABI v2.2 plugin language registration/unloading.
 */

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/plugins/PluginLanguagePackStores.hpp"
#include "core/utils/SearchEverywhereEngine.hpp"

using gridlock::core::plugins::PluginLanguageMetadataSpec;
using gridlock::core::plugins::PluginLanguageMetadataStore;
using gridlock::core::utils::SearchEverywhereEngine;

namespace {

bool writeFile(const QString& path, const QByteArray& data = "// test\n") {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  return f.write(data) == data.size();
}

}  // namespace

class TestSearchEverywhereExtensions : public QObject {
  Q_OBJECT

 private slots:
  void testBuiltInLanguageAndConfigExtensionsIndexed() {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());

    const QStringList expectedFiles = {
        QStringLiteral("plugin.lua"),
        QStringLiteral("boot.nasm"),
        QStringLiteral("vec.s"),
        QStringLiteral("UPPER.S"),
        QStringLiteral("kernel.asm"),
        QStringLiteral("defs.inc"),
        QStringLiteral("lib.rs"),
        QStringLiteral("main.zig"),
        QStringLiteral("build.zig.zon"),
        QStringLiteral("app.odin"),
        QStringLiteral("extra.F90"),
        QStringLiteral("gpu.hip"),
        QStringLiteral("kernel.cl"),
        QStringLiteral("inline_helpers.inl"),
        QStringLiteral("rules.bzl"),
        QStringLiteral("job.sbatch"),
        QStringLiteral("notes.org"),
        QStringLiteral("changes.patch"),
        QStringLiteral("main.cpp"),
        QStringLiteral("notes.md"),
    };
    for (const QString& rel : expectedFiles) {
      QVERIFY2(writeFile(ws.filePath(rel)), qPrintable(rel));
    }

    const QStringList scanned = SearchEverywhereEngine::scanWorkspaceFiles(ws.path());
    for (const QString& rel : expectedFiles) {
      QVERIFY2(scanned.contains(rel),
               qPrintable(QStringLiteral("Expected SearchEverywhereEngine to index: %1").arg(rel)));
      QVERIFY2(SearchEverywhereEngine::scoreMatch(QFileInfo(rel).baseName(), rel) > 0,
               qPrintable(QStringLiteral("Expected fuzzy match for: %1").arg(rel)));
    }
  }

  void testExactFileNamesAndBinaryDirExclusions() {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());

    const QStringList expectedExactNames = {
        QStringLiteral("Makefile"),
        QStringLiteral("GNUmakefile"),
        QStringLiteral("BUILD"),
        QStringLiteral("WORKSPACE"),
    };
    for (const QString& name : expectedExactNames) {
      QVERIFY2(writeFile(ws.filePath(name)), qPrintable(name));
    }

    const QStringList excludedPaths = {
        QStringLiteral("a.o"),
        QStringLiteral("libfoo.so"),
        QStringLiteral("libbar.a"),
        QStringLiteral("app.elf"),
        QStringLiteral("prog.exe"),
        QStringLiteral("blob.bin"),
        QStringLiteral(".git/config.toml"),
        QStringLiteral("build/generated.cpp"),
        QStringLiteral("target/debug/out.rs"),
    };
    for (const QString& rel : excludedPaths) {
      QVERIFY2(writeFile(ws.filePath(rel), "\x7f""ELF\x02\x01"), qPrintable(rel));
    }

    const QStringList scanned = SearchEverywhereEngine::scanWorkspaceFiles(ws.path());
    for (const QString& name : expectedExactNames) {
      QVERIFY2(scanned.contains(name),
               qPrintable(QStringLiteral("Expected exact filename indexed: %1").arg(name)));
    }
    for (const QString& rel : excludedPaths) {
      QVERIFY2(!scanned.contains(rel),
               qPrintable(QStringLiteral("Expected excluded file NOT indexed: %1").arg(rel)));
    }
  }

  void testPluginLanguageMetadataDynamicAddAndUnload() {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    QVERIFY(writeFile(ws.filePath(QStringLiteral("demo.toy"))));
    QVERIFY(writeFile(ws.filePath(QStringLiteral("Toyfile"))));

    auto& store = PluginLanguageMetadataStore::instance();
    const auto cleanup = qScopeGuard([&store]() { (void)store.unregisterMetadata(QStringLiteral("toy_se_test")); });

    // Before registration, synthetic .toy and Toyfile are not indexed.
    const QStringList before = SearchEverywhereEngine::scanWorkspaceFiles(ws.path());
    QVERIFY(!before.contains(QStringLiteral("demo.toy")));
    QVERIFY(!before.contains(QStringLiteral("Toyfile")));

    PluginLanguageMetadataSpec spec;
    spec.languageId = QStringLiteral("toy_se_test");
    spec.displayName = QStringLiteral("ToyLang");
    spec.extensions = {QStringLiteral("toy")};
    spec.exactFileNames = {QStringLiteral("Toyfile")};
    QVERIFY(store.registerMetadata(std::move(spec)));

    const QStringList during = SearchEverywhereEngine::scanWorkspaceFiles(ws.path());
    QVERIFY(during.contains(QStringLiteral("demo.toy")));
    QVERIFY(during.contains(QStringLiteral("Toyfile")));

    QVERIFY(store.unregisterMetadata(QStringLiteral("toy_se_test")));
    const QStringList after = SearchEverywhereEngine::scanWorkspaceFiles(ws.path());
    QVERIFY(!after.contains(QStringLiteral("demo.toy")));
    QVERIFY(!after.contains(QStringLiteral("Toyfile")));
  }
};

QTEST_GUILESS_MAIN(TestSearchEverywhereExtensions)
#include "test_search_everywhere_extensions.moc"
