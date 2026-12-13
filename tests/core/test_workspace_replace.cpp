/**
 * @file test_workspace_replace.cpp
 * @brief Headless core unit tests for WorkspaceReplaceEngine glob filtering, regex capture, and atomic QSaveFile writes.
 */

#include <QDir>
#include <QFile>
#include <QObject>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/utils/WorkspaceReplaceEngine.hpp"

using gridlock::core::utils::SearchMatchOptions;
using gridlock::core::utils::WorkspaceReplaceEngine;
using gridlock::core::utils::WorkspaceReplaceRequest;
using gridlock::core::utils::WorkspaceReplaceResult;

class TestWorkspaceReplace : public QObject {
  Q_OBJECT

 private slots:
  void testGlobFilteringRegexCaptureAndAtomicDryRun();
  void testStaleFileConflictAbortsWithoutCorruptingDisk();
};

namespace {

bool writeRawFile(const QString& path, const QByteArray& bytes) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  return f.write(bytes) == bytes.size();
}

QByteArray readRawFile(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return {};
  return f.readAll();
}

}  // namespace

void TestWorkspaceReplace::testGlobFilteringRegexCaptureAndAtomicDryRun() {
  QTemporaryDir wsDir;
  QVERIFY(wsDir.isValid());

  const QString cppPath = wsDir.filePath(QStringLiteral("src/solver.cpp"));
  const QString hppPath = wsDir.filePath(QStringLiteral("include/solver.hpp"));
  const QString buildPath = wsDir.filePath(QStringLiteral("build/generated.cpp"));
  const QString minJsPath = wsDir.filePath(QStringLiteral("web/bundle.min.js"));
  const QString binPath = wsDir.filePath(QStringLiteral("src/blob.cpp"));

  QVERIFY(writeRawFile(cppPath,
                       "int old_val = compute_item(42);\r\n"
                       "int old_val_extra = compute_item(7);\r\n"));
  QVERIFY(writeRawFile(hppPath,
                       "inline int compute_item(int x) { return x + 1; }\n"
                       "inline int old_val_helper() { return 0; }\n"));
  QVERIFY(writeRawFile(buildPath, "int old_val = compute_item(99);\n"));
  QVERIFY(writeRawFile(minJsPath, "var old_val = compute_item(11);\n"));
  QVERIFY(writeRawFile(binPath, QByteArray("int old_val = 0;\0BINARY_DATA", 27)));

  // 1. Glob filtering (*.cpp, *.hpp, !build/*, !*.min.js) + NUL-byte binary exclusion + Whole Word.
  WorkspaceReplaceRequest wwReq;
  wwReq.workspaceRoot = wsDir.path();
  wwReq.query = QStringLiteral("old_val");
  wwReq.replacement = QStringLiteral("new_val");
  wwReq.includeGlobs = QStringLiteral("*.cpp, *.hpp");
  wwReq.excludeGlobs = QStringLiteral("!build/*, !*.min.js");
  wwReq.options = SearchMatchOptions{true, true, false};

  const WorkspaceReplaceResult wwPreview = WorkspaceReplaceEngine::preview(wwReq);
  QVERIFY2(wwPreview.valid && wwPreview.errorString.isEmpty(), qPrintable(wwPreview.errorString));
  QCOMPARE(wwPreview.totalMatchCount, 1);
  QCOMPARE(wwPreview.files.size(), 1);
  QCOMPARE(wwPreview.files.first().relPath, QStringLiteral("src/solver.cpp"));
  QCOMPARE(wwPreview.files.first().matches.size(), 1);
  QCOMPARE(wwPreview.files.first().matches.first().lineNumber, 1);
  // Dry-run must not mutate disk.
  QVERIFY(readRawFile(cppPath).contains("int old_val = compute_item(42);"));

  // 2. Regex capture-group replacement ($1 and \1) with dry-run vs atomic QSaveFile apply + CRLF preservation.
  WorkspaceReplaceRequest rxReq;
  rxReq.workspaceRoot = wsDir.path();
  rxReq.query = QStringLiteral("compute_item\\((\\d+)\\)");
  rxReq.replacement = QStringLiteral("eval_node_$1(\\1)");
  rxReq.includeGlobs = QStringLiteral("*.cpp, *.hpp");
  rxReq.excludeGlobs = QStringLiteral("!build/*, !*.min.js");
  rxReq.options = SearchMatchOptions{true, false, true};

  const WorkspaceReplaceResult rxPreview = WorkspaceReplaceEngine::preview(rxReq);
  QVERIFY(rxPreview.valid);
  QCOMPARE(rxPreview.totalMatchCount, 2);
  QCOMPARE(rxPreview.files.size(), 1);
  QCOMPARE(rxPreview.files.first().matches.first().replacementPreview,
           QStringLiteral("eval_node_42(42)"));

  const WorkspaceReplaceResult rxApplied = WorkspaceReplaceEngine::apply(rxReq, rxPreview);
  QVERIFY(rxApplied.valid && rxApplied.replacedMatchCount == 2 && rxApplied.modifiedFiles.size() == 1);
  const QByteArray updatedCpp = readRawFile(cppPath);
  QCOMPARE(updatedCpp,
           QByteArray("int old_val = eval_node_42(42);\r\n"
                      "int old_val_extra = eval_node_7(7);\r\n"));
  // Excluded and binary files must remain untouched.
  QVERIFY(readRawFile(buildPath).contains("compute_item(99)"));
  QVERIFY(readRawFile(minJsPath).contains("compute_item(11)"));
  QVERIFY(readRawFile(binPath).contains('\0'));

  // 3. Invalid regex fails cleanly without touching disk.
  WorkspaceReplaceRequest badReq = rxReq;
  badReq.query = QStringLiteral("(unclosed_group");
  const WorkspaceReplaceResult badRes = WorkspaceReplaceEngine::preview(badReq);
  QVERIFY(!badRes.valid && !badRes.errorString.isEmpty());
}

void TestWorkspaceReplace::testStaleFileConflictAbortsWithoutCorruptingDisk() {
  QTemporaryDir wsDir;
  QVERIFY(wsDir.isValid());
  const QString path = wsDir.filePath(QStringLiteral("src/stale.cpp"));
  QVERIFY(writeRawFile(path, QByteArrayLiteral("int alpha = foo_old + 1;\n")));

  WorkspaceReplaceRequest req;
  req.workspaceRoot = wsDir.path();
  req.query = QStringLiteral("foo_old");
  req.replacement = QStringLiteral("foo_new");
  req.includeGlobs = QStringLiteral("*.cpp");
  req.options = SearchMatchOptions{true, false, false};

  const WorkspaceReplaceResult prev = WorkspaceReplaceEngine::preview(req);
  QVERIFY(prev.valid && prev.totalMatchCount == 1);

  // Modify the file on disk between preview() and apply() so the span no longer matches.
  const QByteArray modified = QByteArrayLiteral("int alpha = bar_changed + 1;\n");
  QVERIFY(writeRawFile(path, modified));

  const WorkspaceReplaceResult applied = WorkspaceReplaceEngine::apply(req, prev);
  QVERIFY(!applied.valid);
  QVERIFY(applied.errorString.contains(QStringLiteral("Stale file conflict")));
  QCOMPARE(readRawFile(path), modified);
}

QTEST_MAIN(TestWorkspaceReplace)
#include "test_workspace_replace.moc"
