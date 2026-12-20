/**
 * @file test_git_notes_service.cpp
 * @brief Headless unit tests for async GitNotesService against temporary Git repositories.
 */

#include "../../src/core/git/GitNotesService.hpp"

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>

using namespace gridlock::core::git;

namespace {

bool runGitSync(const QString& workDir, const QStringList& args, QString* stdoutOut = nullptr) {
  QProcess proc;
  proc.setWorkingDirectory(workDir);
  proc.start(QStringLiteral("git"), args);
  if (!proc.waitForFinished(10000)) return false;
  if (stdoutOut) *stdoutOut = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
  return proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0;
}

bool waitForSpy(QSignalSpy& spy, int expectedCount = 1, int timeoutMs = 10000) {
  if (spy.count() >= expectedCount) return true;
  QEventLoop loop;
  QTimer timer;
  timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  timer.start(timeoutMs);
  while (spy.count() < expectedCount && timer.isActive()) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
  }
  return spy.count() >= expectedCount;
}

bool createRepoWithTwoCommits(const QString& repoDir, QString& commit1Out, QString& commit2Out) {
  if (!runGitSync(repoDir, {QStringLiteral("init")})) return false;
  if (!runGitSync(repoDir, {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("test@gridlock.local")})) return false;
  if (!runGitSync(repoDir, {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("GridLock Tester")})) return false;
  if (!runGitSync(repoDir, {QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")})) return false;

  auto writeAndCommit = [&](const QString& fileName, const QString& body, const QString& msg, QString& hashOut) {
    QFile f(QDir(repoDir).filePath(fileName));
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    f.write(body.toUtf8());
    f.close();
    if (!runGitSync(repoDir, {QStringLiteral("add"), fileName})) return false;
    if (!runGitSync(repoDir, {QStringLiteral("commit"), QStringLiteral("-m"), msg})) return false;
    return runGitSync(repoDir, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}, &hashOut) && !hashOut.isEmpty();
  };

  return writeAndCommit(QStringLiteral("a.txt"), QStringLiteral("first\n"), QStringLiteral("Initial commit"), commit1Out) &&
         writeAndCommit(QStringLiteral("b.txt"), QStringLiteral("second\n"), QStringLiteral("Second commit"), commit2Out);
}

}  // namespace

class TestGitNotesService final : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase() {
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
      QSKIP("git executable not found on PATH");
    }
    qRegisterMetaType<GitNoteEntry>("GitNoteEntry");
    qRegisterMetaType<QVector<GitNoteEntry>>("QVector<GitNoteEntry>");
    qRegisterMetaType<GitNotesOpResult>("GitNotesOpResult");
  }

  void testRefAndTokenValidation() {
    QCOMPARE(GitNotesService::normalizeNotesRef(QString()), QStringLiteral("refs/notes/commits"));
    QCOMPARE(GitNotesService::normalizeNotesRef(QStringLiteral("commits")), QStringLiteral("refs/notes/commits"));
    QCOMPARE(GitNotesService::normalizeNotesRef(QStringLiteral("reviews")), QStringLiteral("refs/notes/reviews"));
    QCOMPARE(GitNotesService::normalizeNotesRef(QStringLiteral("refs/notes/ci/bench")), QStringLiteral("refs/notes/ci/bench"));
    QVERIFY(GitNotesService::normalizeNotesRef(QStringLiteral("--bad")).isEmpty());
    QVERIFY(GitNotesService::normalizeNotesRef(QStringLiteral("refs/heads/main")).isEmpty());
    QVERIFY(GitNotesService::normalizeNotesRef(QStringLiteral("bad..ref")).isEmpty());
    QVERIFY(GitNotesService::normalizeNotesRef(QStringLiteral("has space")).isEmpty());

    QVERIFY(GitNotesService::isValidObjectToken(QStringLiteral("HEAD")));
    QVERIFY(GitNotesService::isValidObjectToken(QStringLiteral("0123456789abcdef")));
    QVERIFY(!GitNotesService::isValidObjectToken(QStringLiteral("--exec=evil")));
    QVERIFY(!GitNotesService::isValidObjectToken(QStringLiteral("abc def")));

    QVERIFY(GitNotesService::isValidRemoteName(QStringLiteral("origin")));
    QVERIFY(!GitNotesService::isValidRemoteName(QStringLiteral("--upload-pack=evil")));
  }

  void testAddShowAppendCopyRemovePruneAndCustomNamespaces() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    QString c1, c2;
    QVERIFY(createRepoWithTwoCommits(tmpDir.path(), c1, c2));

    GitNotesService svc;
    QSignalSpy modSpy(&svc, &GitNotesService::noteModified);
    QSignalSpy showSpy(&svc, &GitNotesService::noteShown);
    QSignalSpy listSpy(&svc, &GitNotesService::notesListed);
    QSignalSpy refSpy(&svc, &GitNotesService::refResolved);
    QSignalSpy refsSpy(&svc, &GitNotesService::refsListed);

    // 1. Add note with spaces and shell metacharacters (must not be shell-expanded).
    const QString trickyMsg =
        QStringLiteral("Note with spaces \"quotes\" 'single' $(echo PWNED) `id` ; $HOME | & > <");
    svc.addNote(tmpDir.path(), c1, trickyMsg, false);
    QVERIFY(waitForSpy(modSpy, 1));
    QVERIFY2(modSpy.last().at(2).value<GitNotesOpResult>().ok,
             qPrintable(modSpy.last().at(2).value<GitNotesOpResult>().errorMessage));

    // 2. Show note and confirm literal preservation.
    svc.showNote(tmpDir.path(), c1);
    QVERIFY(waitForSpy(showSpy, 1));
    QVERIFY(showSpy.last().at(3).value<GitNotesOpResult>().ok);
    QCOMPARE(showSpy.last().at(2).toString().trimmed(), trickyMsg);

    // 3. Adding again without force must fail with conflict == true.
    svc.addNote(tmpDir.path(), c1, QStringLiteral("overwrite attempt"), false);
    QVERIFY(waitForSpy(modSpy, 2));
    const auto dupRes = modSpy.last().at(2).value<GitNotesOpResult>();
    QVERIFY(!dupRes.ok);
    QVERIFY(dupRes.conflict);

    // 4. Append note.
    svc.appendNote(tmpDir.path(), c1, QStringLiteral("Second paragraph line"));
    QVERIFY(waitForSpy(modSpy, 3));
    QVERIFY(modSpy.last().at(2).value<GitNotesOpResult>().ok);

    svc.showNote(tmpDir.path(), c1);
    QVERIFY(waitForSpy(showSpy, 2));
    const QString appendedText = showSpy.last().at(2).toString();
    QVERIFY(appendedText.contains(trickyMsg));
    QVERIFY(appendedText.contains(QStringLiteral("Second paragraph line")));

    // 5. Custom namespace (--ref=reviews), getRef, and listRefs.
    svc.addNote(tmpDir.path(), c1, QStringLiteral("LGTM from reviewer"), false, QStringLiteral("reviews"));
    QVERIFY(waitForSpy(modSpy, 4));
    QVERIFY(modSpy.last().at(2).value<GitNotesOpResult>().ok);

    svc.getRef(tmpDir.path(), QStringLiteral("reviews"));
    QVERIFY(waitForSpy(refSpy, 1));
    QVERIFY(refSpy.last().at(2).value<GitNotesOpResult>().ok);
    QCOMPARE(refSpy.last().at(1).toString(), QStringLiteral("refs/notes/reviews"));

    svc.listRefs(tmpDir.path());
    QVERIFY(waitForSpy(refsSpy, 1));
    QVERIFY(refsSpy.last().at(2).value<GitNotesOpResult>().ok);
    const QStringList allRefs = refsSpy.last().at(1).toStringList();
    QVERIFY(allRefs.contains(QStringLiteral("refs/notes/commits")));
    QVERIFY(allRefs.contains(QStringLiteral("refs/notes/reviews")));

    // 6. List notes in reviews namespace.
    svc.listNotes(tmpDir.path(), QStringLiteral("reviews"));
    QVERIFY(waitForSpy(listSpy, 1));
    const auto entries = listSpy.last().at(1).value<QVector<GitNoteEntry>>();
    QCOMPARE(entries.size(), 1);
    QCOMPARE(entries[0].objectHash, c1);

    // 7. Copy note from c1 -> c2 in reviews namespace.
    svc.copyNote(tmpDir.path(), c1, c2, false, QStringLiteral("reviews"));
    QVERIFY(waitForSpy(modSpy, 5));
    QVERIFY(modSpy.last().at(2).value<GitNotesOpResult>().ok);

    svc.showNote(tmpDir.path(), c2, QStringLiteral("reviews"));
    QVERIFY(waitForSpy(showSpy, 3));
    QVERIFY(showSpy.last().at(3).value<GitNotesOpResult>().ok);
    QCOMPARE(showSpy.last().at(2).toString().trimmed(), QStringLiteral("LGTM from reviewer"));

    // 8. Remove note on c2 -> subsequent show reports notFound == true.
    svc.removeNote(tmpDir.path(), c2, QStringLiteral("reviews"));
    QVERIFY(waitForSpy(modSpy, 6));
    QVERIFY(modSpy.last().at(2).value<GitNotesOpResult>().ok);

    svc.showNote(tmpDir.path(), c2, QStringLiteral("reviews"));
    QVERIFY(waitForSpy(showSpy, 4));
    const auto goneRes = showSpy.last().at(3).value<GitNotesOpResult>();
    QVERIFY(!goneRes.ok);
    QVERIFY(goneRes.notFound);

    // 9. Prune notes succeeds cleanly.
    svc.pruneNotes(tmpDir.path(), QStringLiteral("reviews"));
    QVERIFY(waitForSpy(modSpy, 7));
    QVERIFY(modSpy.last().at(2).value<GitNotesOpResult>().ok);
  }

  void testFetchPushAndConflictReporting() {
    QTemporaryDir bareDir;
    QTemporaryDir repoADir;
    QTemporaryDir repoBDir;
    QVERIFY(bareDir.isValid() && repoADir.isValid() && repoBDir.isValid());
    QVERIFY(runGitSync(bareDir.path(), {QStringLiteral("init"), QStringLiteral("--bare")}));

    QString c1, c2;
    QVERIFY(createRepoWithTwoCommits(repoADir.path(), c1, c2));
    QVERIFY(runGitSync(repoADir.path(), {QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("origin"), bareDir.path()}));
    QVERIFY(runGitSync(repoADir.path(), {QStringLiteral("push"), QStringLiteral("origin"), QStringLiteral("HEAD")}));

    QVERIFY(runGitSync(repoBDir.path(), {QStringLiteral("clone"), bareDir.path(), QStringLiteral(".")}));
    QVERIFY(runGitSync(repoBDir.path(), {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("b@gridlock.local")}));
    QVERIFY(runGitSync(repoBDir.path(), {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Tester B")}));
    QVERIFY(runGitSync(repoBDir.path(), {QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")}));

    GitNotesService svc;
    QSignalSpy modSpy(&svc, &GitNotesService::noteModified);
    QSignalSpy syncSpy(&svc, &GitNotesService::notesSynced);
    QSignalSpy showSpy(&svc, &GitNotesService::noteShown);

    // Repo A adds a note in `reviews` and pushes to origin.
    svc.addNote(repoADir.path(), c1, QStringLiteral("Review note from A"), false, QStringLiteral("reviews"));
    QVERIFY(waitForSpy(modSpy, 1));
    QVERIFY(modSpy.last().at(2).value<GitNotesOpResult>().ok);

    svc.pushNotes(repoADir.path(), QStringLiteral("origin"), QStringLiteral("reviews"));
    QVERIFY(waitForSpy(syncSpy, 1));
    QVERIFY2(syncSpy.last().at(2).value<GitNotesOpResult>().ok,
             qPrintable(syncSpy.last().at(2).value<GitNotesOpResult>().errorMessage));

    // Repo B fetches `reviews` notes and reads the note from A.
    svc.fetchNotes(repoBDir.path(), QStringLiteral("origin"), QStringLiteral("reviews"));
    QVERIFY(waitForSpy(syncSpy, 2));
    QVERIFY2(syncSpy.last().at(2).value<GitNotesOpResult>().ok,
             qPrintable(syncSpy.last().at(2).value<GitNotesOpResult>().errorMessage));

    svc.showNote(repoBDir.path(), c1, QStringLiteral("reviews"));
    QVERIFY(waitForSpy(showSpy, 1));
    QCOMPARE(showSpy.last().at(2).toString().trimmed(), QStringLiteral("Review note from A"));

    // Diverge notes on A vs B: A updates & pushes; B makes a different local note on the old base and pushes -> conflict.
    svc.addNote(repoADir.path(), c2, QStringLiteral("Note on c2 from A"), false, QStringLiteral("reviews"));
    QVERIFY(waitForSpy(modSpy, 2));
    svc.pushNotes(repoADir.path(), QStringLiteral("origin"), QStringLiteral("reviews"));
    QVERIFY(waitForSpy(syncSpy, 3));
    QVERIFY(syncSpy.last().at(2).value<GitNotesOpResult>().ok);

    svc.addNote(repoBDir.path(), c2, QStringLiteral("Conflicting note on c2 from B"), false, QStringLiteral("reviews"));
    QVERIFY(waitForSpy(modSpy, 3));
    svc.pushNotes(repoBDir.path(), QStringLiteral("origin"), QStringLiteral("reviews"));
    QVERIFY(waitForSpy(syncSpy, 4));
    const auto pushFail = syncSpy.last().at(2).value<GitNotesOpResult>();
    QVERIFY(!pushFail.ok);
    QVERIFY2(pushFail.conflict, qPrintable(pushFail.errorMessage));
  }
};

QTEST_MAIN(TestGitNotesService)
#include "test_git_notes_service.moc"
