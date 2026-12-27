/**
 * @file test_open_source_file_filters.cpp
 * @brief Verifies shared SourceFileDialogFilters coverage (built-in languages, build/config files,
 *        dynamic ABI v2.2 plugin language registration/unload, zero duplicates, All Files (*))
 *        and end-to-end opening of non-C/C++ and arbitrary plain-text files in MainWindow.
 */
#include <QApplication>
#include <QFile>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/plugins/PluginLanguagePackStores.hpp"
#include "core/utils/SourceFileDialogFilters.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

namespace {

QStringList extractGlobsFromFilterEntry(const QString& entry) {
  const int l = static_cast<int>(entry.lastIndexOf(QLatin1Char('(')));
  const int r = static_cast<int>(entry.lastIndexOf(QLatin1Char(')')));
  if (l < 0 || r <= l) return {};
  return entry.mid(l + 1, r - l - 1).split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
}

}  // namespace

class TestOpenSourceFileFilters : public QObject {
  Q_OBJECT

 private slots:
  void testFilterCoverageDeduplicationAndFormatting() {
    const QString filter = gridlock::core::utils::SourceFileDialogFilters::buildOpenSourceFileFilter();
    QVERIFY(!filter.isEmpty());

    const QStringList entries = filter.split(QStringLiteral(";;"));
    QVERIFY2(entries.size() >= 10, qPrintable(QStringLiteral("Expected >= 10 filter groups, got %1").arg(entries.size())));

    // Every entry must be non-empty and properly parenthesized with zero empty glob slots.
    for (const QString& e : entries) {
      QCOMPARE(e, e.trimmed());
      QVERIFY(!e.isEmpty());
      const QStringList globs = extractGlobsFromFilterEntry(e);
      QVERIFY2(!globs.isEmpty(), qPrintable(QStringLiteral("Malformed filter entry: %1").arg(e)));
    }

    // First entry is All Supported Source Files; last entry is All Files (*).
    QVERIFY(entries.first().startsWith(QStringLiteral("All Supported Source Files (")));
    QCOMPARE(entries.last(), QStringLiteral("All Files (*)"));

    const QStringList allGlobs = extractGlobsFromFilterEntry(entries.first());
    QSet<QString> seen;
    for (const QString& g : allGlobs) {
      QVERIFY2(!seen.contains(g), qPrintable(QStringLiteral("Duplicate glob in All Supported Source Files: %1").arg(g)));
      seen.insert(g);
    }

    // Required built-in language and build/config globs.
    const QStringList required = {
        QStringLiteral("*.c"),
        QStringLiteral("*.cpp"),
        QStringLiteral("*.hpp"),
        QStringLiteral("*.f90"),
        QStringLiteral("*.F90"),
        QStringLiteral("*.s"),
        QStringLiteral("*.asm"),
        QStringLiteral("*.rs"),
        QStringLiteral("*.odin"),
        QStringLiteral("*.zig"),
        QStringLiteral("*.cu"),
        QStringLiteral("*.hip"),
        QStringLiteral("CMakeLists.txt"),
        QStringLiteral("Makefile"),
        QStringLiteral("fpm.toml"),
        QStringLiteral("Cargo.toml"),
        QStringLiteral("xmake.lua"),
        QStringLiteral("build.zig"),
    };
    for (const QString& req : required) {
      QVERIFY2(seen.contains(req), qPrintable(QStringLiteral("Missing required glob '%1' in All Supported Source Files").arg(req)));
    }
  }

  void testPluginLanguageDynamicInclusionAndUnload() {
    auto& store = gridlock::core::plugins::PluginLanguageMetadataStore::instance();
    gridlock::core::plugins::PluginLanguageMetadataSpec toy;
    toy.languageId = QStringLiteral("toylang_filter_test");
    toy.displayName = QStringLiteral("ToyLang");
    toy.extensions = {QStringLiteral("toy")};
    toy.exactFileNames = {QStringLiteral("Toyfile")};
    QVERIFY(store.registerMetadata(toy));

    auto cleanup = qScopeGuard([&]() { (void)store.unregisterMetadata(toy.languageId); });

    const QString withPlugin =
        gridlock::core::utils::SourceFileDialogFilters::buildOpenSourceFileFilter();
    const QStringList entriesWith = withPlugin.split(QStringLiteral(";;"));
    const QStringList allGlobsWith = extractGlobsFromFilterEntry(entriesWith.first());
    QVERIFY2(allGlobsWith.contains(QStringLiteral("*.toy")),
             "Plugin extension *.toy must appear in All Supported Source Files");
    QVERIFY2(allGlobsWith.contains(QStringLiteral("Toyfile")),
             "Plugin exact filename Toyfile must appear in All Supported Source Files");

    bool foundToyGroup = false;
    for (const QString& e : entriesWith) {
      if (e.startsWith(QStringLiteral("ToyLang ("))) {
        const QStringList g = extractGlobsFromFilterEntry(e);
        QVERIFY(g.contains(QStringLiteral("*.toy")));
        QVERIFY(g.contains(QStringLiteral("Toyfile")));
        foundToyGroup = true;
      }
    }
    QVERIFY2(foundToyGroup, "Plugin language must appear as its own per-language filter group");

    // Unregister -> must disappear cleanly from both All Supported Source Files and per-language filters.
    QVERIFY(store.unregisterMetadata(toy.languageId));
    const QString afterUnload =
        gridlock::core::utils::SourceFileDialogFilters::buildOpenSourceFileFilter();
    QVERIFY(!afterUnload.contains(QStringLiteral("*.toy")));
    QVERIFY(!afterUnload.contains(QStringLiteral("Toyfile")));
    QVERIFY(!afterUnload.contains(QStringLiteral("ToyLang (")));
  }

  void testNonCxxAndArbitraryTextFilesOpenCleanlyInEditor() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());

    struct SampleFile {
      QString name;
      QByteArray content;
    };
    const QVector<SampleFile> samples = {
        {QStringLiteral("kernel.f90"), "program hello\n  print *, 'hi'\nend program hello\n"},
        {QStringLiteral("main.rs"), "fn main() { println!(\"rust\"); }\n"},
        {QStringLiteral("app.odin"), "package main\nmain :: proc() {}\n"},
        {QStringLiteral("build.zig"), "const std = @import(\"std\");\n"},
        {QStringLiteral("script.py"), "def run():\n    return 42\n"},
        {QStringLiteral("notes.unknownext"), "plain text line 1\nplain text line 2\n"},
    };

    for (const auto& s : samples) {
      QFile f(wsDir.filePath(s.name));
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      QCOMPARE(f.write(s.content), s.content.size());
    }

    gridlock::ui::MainWindow mw;
    mw.show();
    QApplication::processEvents();
    (void)mw.switchWorkspaceDirectory(wsDir.path());

    auto* tabMgr = mw.editorTabManager();
    QVERIFY(tabMgr != nullptr);

    for (const auto& s : samples) {
      const QString fullPath = wsDir.filePath(s.name);
      mw.loadSourceFile(fullPath);
      QApplication::processEvents();
      auto* view = mw.sourceCodeView();
      QVERIFY2(view != nullptr, qPrintable(QStringLiteral("Failed to open %1").arg(s.name)));
      QCOMPARE(QFileInfo(view->currentFile()).fileName(), s.name);
      QCOMPARE(view->toPlainText(), QString::fromUtf8(s.content));
    }

    mw.close();
  }
};

QTEST_MAIN(TestOpenSourceFileFilters)
#include "test_open_source_file_filters.moc"
