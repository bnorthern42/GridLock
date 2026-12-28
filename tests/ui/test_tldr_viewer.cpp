/**
 * @file test_tldr_viewer.cpp
 * @brief Verifies TldrProvider validation, cache lookup, placeholder/escape parsing, HTML escaping,
 *        MockProcessRunner CLI fallback, Preferences man/tldr mode switching & persistence,
 *        theme-aware re-rendering, Copy affordance, and accessible names.
 */

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QUrl>
#include <QtTest/QtTest>

#include <memory>

#include "core/docs/TldrProvider.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/process/MockProcessRunner.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"
#include "ui/widgets/ReferenceManualWidget.hpp"

using gridlock::core::ConfigManager;
using gridlock::core::ThemeManager;
using gridlock::core::docs::DocsManualProvider;
using gridlock::core::docs::TldrLookupOptions;
using gridlock::core::docs::TldrLookupResult;
using gridlock::core::docs::TldrProvider;
using gridlock::core::docs::TldrThemeColors;
using gridlock::core::process::MockProcessRunner;
using gridlock::core::process::ProcessRequest;
using gridlock::core::process::ProcessResult;
using gridlock::ui::ManPageViewerWidget;
using gridlock::ui::PreferencesDialog;
using gridlock::ui::ReferenceManualWidget;
using gridlock::ui_test::ScopedEnvGuard;

namespace {

void writeFile(const QString& path, const QByteArray& bytes) {
  QFileInfo fi(path);
  QDir().mkpath(fi.absolutePath());
  QFile f(path);
  QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
  QCOMPARE(f.write(bytes), bytes.size());
}

}  // namespace

class TestTldrViewer : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase() {
    m_tmpDir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_tmpDir->isValid());
    const QByteArray cfgPath = m_tmpDir->filePath(QStringLiteral("cfg")).toUtf8();
    const QByteArray statePath = m_tmpDir->filePath(QStringLiteral("state")).toUtf8();
    const QByteArray cachePath = m_tmpDir->filePath(QStringLiteral("cache")).toUtf8();
    m_cfgGuard = std::make_unique<ScopedEnvGuard>("GRIDLOCK_TEST_CONFIG_DIR", cfgPath);
    m_xdgCfgGuard = std::make_unique<ScopedEnvGuard>("XDG_CONFIG_HOME", cfgPath);
    m_xdgStateGuard = std::make_unique<ScopedEnvGuard>("XDG_STATE_HOME", statePath);
    m_xdgCacheGuard = std::make_unique<ScopedEnvGuard>("XDG_CACHE_HOME", cachePath);
    QVERIFY(ConfigManager::instance().configFilePath().startsWith(m_tmpDir->path()));
  }

  void cleanup() {
    auto& cfg = ConfigManager::instance();
    cfg.setDocsManualProvider(DocsManualProvider::Man);
    cfg.setTldrExecutablePath(QString());
    cfg.setTldrCacheDirectory(QString());
    ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
    QCoreApplication::processEvents();
  }

  void commandSanitizationRejectsUnsafeInputs() {
    QString norm;
    QVERIFY(!TldrProvider::validateAndNormalizeCommand(QString(), &norm));
    QVERIFY(!TldrProvider::validateAndNormalizeCommand(QStringLiteral("   "), &norm));
    QVERIFY(!TldrProvider::validateAndNormalizeCommand(QStringLiteral("../etc/passwd"), &norm));
    QVERIFY(!TldrProvider::validateAndNormalizeCommand(QStringLiteral("-h"), &norm));
    QVERIFY(!TldrProvider::validateAndNormalizeCommand(QStringLiteral("--version"), &norm));
    QVERIFY(!TldrProvider::validateAndNormalizeCommand(QStringLiteral("git --exec-path"), &norm));
    QVERIFY(!TldrProvider::validateAndNormalizeCommand(QStringLiteral("ls;id"), &norm));
    QVERIFY(!TldrProvider::validateAndNormalizeCommand(QStringLiteral("ls && whoami"), &norm));
    QVERIFY(!TldrProvider::validateAndNormalizeCommand(QStringLiteral("git\nstatus"), &norm));
    QVERIFY(!TldrProvider::validateAndNormalizeCommand(QStringLiteral("foo/bar"), &norm));
    QVERIFY(!TldrProvider::validateAndNormalizeCommand(QStringLiteral("foo\\bar"), &norm));
    QVERIFY(!TldrProvider::validateAndNormalizeCommand(QString(200, QLatin1Char('a')), &norm));

    QVERIFY(TldrProvider::validateAndNormalizeCommand(QStringLiteral("tar"), &norm));
    QCOMPARE(norm, QStringLiteral("tar"));
    QVERIFY(TldrProvider::validateAndNormalizeCommand(QStringLiteral("  git   commit  "), &norm));
    QCOMPARE(norm, QStringLiteral("git commit"));
    QVERIFY(TldrProvider::validateAndNormalizeCommand(QStringLiteral("g++"), &norm));
    QCOMPARE(norm, QStringLiteral("g++"));
  }

  void cacheLookupPriorityPlaceholdersAndHtmlEscaping() {
    QTemporaryDir cacheDir;
    QVERIFY(cacheDir.isValid());

    writeFile(cacheDir.filePath(QStringLiteral("pages/linux/tar.md")),
              "# tar\n\n"
              "> Archiving utility on Linux.\n"
              "> More information: <https://www.gnu.org/software/tar/>.\n\n"
              "- Create an archive from files:\n\n"
              "`tar cf {{target.tar}} {{file1}} {{file2}}`\n");
    writeFile(cacheDir.filePath(QStringLiteral("pages/common/tar.md")),
              "# tar\n\n> Common tar fallback.\n\n- List:\n\n`tar tf {{archive.tar}}`\n");
    writeFile(cacheDir.filePath(QStringLiteral("pages/common/jq.md")),
              "# jq\n\n> Command-line JSON processor.\n\n- Pretty print:\n\n`jq '.' {{file.json}}`\n");
    writeFile(cacheDir.filePath(QStringLiteral("pages/common/git-commit.md")),
              "# git commit\n\n> Record changes to the repository.\n\n"
              "- Apply nested brace stash and escaped braces:\n\n"
              "`git stash apply {{stash@{0}}} && echo \\{\\{foo\\}\\}`\n");
    writeFile(cacheDir.filePath(QStringLiteral("pages/common/xss-cmd.md")),
              "# <script>alert(1)</script>\n\n"
              "> Desc <img src=x onerror=alert(1)>\n\n"
              "- Run <b>evil</b>:\n\n"
              "`echo {{<script>x</script>}}`\n");

    TldrLookupOptions opts;
    opts.customCacheDir = cacheDir.path();
    opts.skipStandardCacheDirs = true;
    opts.platform = QStringLiteral("auto");

    // 1. Linux page takes priority over common on Linux.
    const auto tarRes = TldrProvider::lookupCachedPage(QStringLiteral("tar"), opts);
    QVERIFY(tarRes.found);
    QCOMPARE(tarRes.page.platform, TldrProvider::hostPlatform());
    QVERIFY(tarRes.page.descriptionLines.join(QLatin1Char(' ')).contains(QStringLiteral("Linux")));
    QCOMPARE(tarRes.page.examples.size(), 1);
    QCOMPARE(tarRes.page.examples.at(0).commandPlain, QStringLiteral("tar cf target.tar file1 file2"));
    QCOMPARE(tarRes.page.seeAlsoLinks.size(), 1);

    // 2. Falls back to pages/common/jq.md when absent in platform dir.
    const auto jqRes = TldrProvider::lookupCachedPage(QStringLiteral("jq"), opts);
    QVERIFY(jqRes.found);
    QCOMPARE(jqRes.page.platform, QStringLiteral("common"));
    QCOMPARE(jqRes.page.examples.at(0).commandPlain, QStringLiteral("jq '.' file.json"));

    // 3. Space-separated subcommand resolves hyphenated git-commit.md with nested braces & escaped braces.
    const auto gitRes = TldrProvider::lookupCachedPage(QStringLiteral("git commit"), opts);
    QVERIFY(gitRes.found);
    QCOMPARE(gitRes.page.examples.size(), 1);
    const auto& ex = gitRes.page.examples.at(0);
    QCOMPARE(ex.commandPlain, QStringLiteral("git stash apply stash@{0} && echo {{foo}}"));
    bool foundStashPlaceholder = false;
    bool foundLiteralBracesNonPlaceholder = false;
    for (const auto& seg : ex.segments) {
      if (seg.isPlaceholder && seg.text == QLatin1String("stash@{0}")) foundStashPlaceholder = true;
      if (!seg.isPlaceholder && seg.text.contains(QStringLiteral("{{foo}}"))) {
        foundLiteralBracesNonPlaceholder = true;
      }
    }
    QVERIFY2(foundStashPlaceholder, "Nested brace token stash@{0} must stay a single placeholder");
    QVERIFY2(foundLiteralBracesNonPlaceholder, "Escaped \\{\\{foo\\}\\} must render as literal non-placeholder {{foo}}");

    // 4. Untrusted HTML payloads are strictly escaped in rendered HTML.
    const auto xssRes = TldrProvider::lookupCachedPage(QStringLiteral("xss-cmd"), opts);
    QVERIFY(xssRes.found);
    const QString rendered = TldrProvider::renderTldrPageHtml(xssRes.page, TldrThemeColors{}, true);
    QVERIFY2(!rendered.contains(QStringLiteral("<script>"), Qt::CaseInsensitive),
             "Rendered tldr HTML must escape <script> tags");
    QVERIFY2(!rendered.contains(QStringLiteral("<img "), Qt::CaseInsensitive),
             "Rendered tldr HTML must escape <img> tags");
    QVERIFY(rendered.contains(QStringLiteral("&lt;script&gt;alert(1)&lt;/script&gt;")));
  }

  void cliFallbackUsesSafeArgvNoMarkdownFlagAndHandlesFailures() {
    MockProcessRunner mock;
    ProcessResult cliOk;
    cliOk.started = true;
    cliOk.exitCode = 0;
    cliOk.exitStatus = QProcess::NormalExit;
    cliOk.stdoutBytes = QByteArray(
        "\x1b[32mrsync\x1b[0m\n\n"
        "  Transfer files efficiently.\n\n"
        "  - Copy files recursively:\n"
        "    rsync -av {{src/}} {{dst/}}\n");
    mock.enqueueResult(cliOk);

    TldrLookupOptions opts;
    opts.skipStandardCacheDirs = true;
    opts.platform = QStringLiteral("osx");

    TldrLookupResult got;
    bool invoked = false;
    TldrProvider::lookupAsync(QStringLiteral("rsync"), opts, &mock,
                              [&](TldrLookupResult res) {
                                got = std::move(res);
                                invoked = true;
                              });
    QVERIFY(invoked);
    QVERIFY(got.found);
    QCOMPARE(got.page.examples.size(), 1);
    QCOMPARE(got.page.examples.at(0).commandPlain, QStringLiteral("rsync -av src/ dst/"));

    QCOMPARE(mock.recordedRequests().size(), 1);
    const ProcessRequest req = mock.recordedRequests().at(0);
    QCOMPARE(req.program, QStringLiteral("tldr"));
    QVERIFY(!req.program.contains(QStringLiteral("/bin/sh")));
    QVERIFY(!req.args.contains(QStringLiteral("-c")));
    QVERIFY(!req.args.contains(QStringLiteral("-m")));
    QVERIFY(!req.args.contains(QStringLiteral("--markdown")));
    QVERIFY(!req.args.contains(QStringLiteral("--raw")));
    QCOMPARE(req.args, (QStringList{QStringLiteral("--platform"), QStringLiteral("osx"), QStringLiteral("rsync")}));
    QCOMPARE(req.extraEnv.value(QStringLiteral("NO_COLOR")), QStringLiteral("1"));

    // Missing binary case.
    ProcessResult missing;
    missing.started = false;
    missing.errorString = QStringLiteral("Executable not found");
    mock.enqueueResult(missing);
    TldrLookupResult missingRes;
    TldrProvider::lookupAsync(QStringLiteral("rsync"), opts, &mock,
                              [&](TldrLookupResult res) { missingRes = std::move(res); });
    QVERIFY(!missingRes.found);
    QVERIFY(missingRes.binaryMissing);

    // Non-zero exit case.
    ProcessResult failed;
    failed.started = true;
    failed.exitCode = 1;
    failed.exitStatus = QProcess::NormalExit;
    failed.stderrBytes = QByteArray("Page not found");
    mock.enqueueResult(failed);
    TldrLookupResult failRes;
    TldrProvider::lookupAsync(QStringLiteral("rsync"), opts, &mock,
                              [&](TldrLookupResult res) { failRes = std::move(res); });
    QVERIFY(!failRes.found);
    QVERIFY(failRes.cliFailed);
    QVERIFY(failRes.errorMessage.contains(QStringLiteral("Page not found")));
  }

  void preferencesModesRoutingAndPersistence() {
    QTemporaryDir cacheDir;
    QVERIFY(cacheDir.isValid());
    writeFile(cacheDir.filePath(QStringLiteral("pages/common/fd.md")),
              "# fd\n\n> Simple, fast alternative to find.\n\n"
              "- Find files matching a pattern:\n\n"
              "`fd {{pattern}}`\n");

    // Configure via PreferencesDialog UI and verify persistence.
    {
      PreferencesDialog dlg;
      auto* providerCombo = dlg.findChild<QComboBox*>(QStringLiteral("docsManualProviderCombo"));
      auto* exeEdit = dlg.findChild<QLineEdit*>(QStringLiteral("tldrExecutableEdit"));
      auto* cacheEdit = dlg.findChild<QLineEdit*>(QStringLiteral("tldrCacheDirEdit"));
      QVERIFY(providerCombo != nullptr && exeEdit != nullptr && cacheEdit != nullptr);
      QVERIFY(!providerCombo->accessibleName().trimmed().isEmpty());
      QVERIFY(!exeEdit->accessibleName().trimmed().isEmpty());
      QVERIFY(!cacheEdit->accessibleName().trimmed().isEmpty());

      const int fallbackIdx = providerCombo->findData(QStringLiteral("tldr_fallback_man"));
      QVERIFY(fallbackIdx >= 0);
      providerCombo->setCurrentIndex(fallbackIdx);
      exeEdit->setText(QStringLiteral("/opt/bin/tldr-custom"));
      cacheEdit->setText(cacheDir.path());

      auto* box = dlg.findChild<QDialogButtonBox*>();
      QVERIFY(box != nullptr);
      box->button(QDialogButtonBox::Apply)->click();
      QCoreApplication::processEvents();
    }

    auto& cfg = ConfigManager::instance();
    QCOMPARE(cfg.docsManualProvider(), DocsManualProvider::TldrFallbackMan);
    QCOMPARE(cfg.tldrExecutablePath(), QStringLiteral("/opt/bin/tldr-custom"));
    QCOMPARE(cfg.tldrCacheDirectory(), cacheDir.path());

    const auto reloaded = cfg.reloadGlobalConfigStaged();
    QVERIFY(reloaded.ok);
    QCOMPARE(cfg.docsManualProvider(), DocsManualProvider::TldrFallbackMan);
    QCOMPARE(cfg.tldrExecutablePath(), QStringLiteral("/opt/bin/tldr-custom"));
    QCOMPARE(cfg.tldrCacheDirectory(), cacheDir.path());

    // Set up ManPageViewerWidget with MockProcessRunner (hermetic).
    ManPageViewerWidget viewer;
    MockProcessRunner mock;
    viewer.setProcessRunner(&mock);
    viewer.setSkipStandardTldrCachesForTesting(true);
    QTextBrowser* tb = viewer.docBrowser()->browser();
    QVERIFY(tb != nullptr);

    // Mode 1: tldr (fallback to man) - cache hit renders tldr without calling man or tldr CLI.
    viewer.lookupCommand(QStringLiteral("fd"));
    QCoreApplication::processEvents();
    QCOMPARE(mock.recordedRequests().size(), 0);
    QVERIFY(tb->toPlainText().contains(QStringLiteral("Simple, fast alternative to find")));
    QVERIFY(tb->toPlainText().contains(QStringLiteral("fd pattern")));

    // Mode 2: tldr (fallback to man) - miss in cache + CLI -> falls back to man with notice banner.
    mock.clearRecorded();
    mock.setHandler([](const ProcessRequest& req) {
      ProcessResult res;
      res.started = true;
      res.exitStatus = QProcess::NormalExit;
      if (req.program.contains(QStringLiteral("tldr"))) {
        res.exitCode = 1;
        res.stderrBytes = QByteArray("Not in tldr");
      } else if (req.program == QLatin1String("man")) {
        res.exitCode = 0;
        res.stdoutBytes = QByteArray("<html><body><h1>MYCMD(1)</h1><p>Full manual text.</p></body></html>");
      }
      return res;
    });
    viewer.lookupCommand(QStringLiteral("mycmd"));
    QCoreApplication::processEvents();
    QVERIFY(tb->toPlainText().contains(QStringLiteral("No tldr page for 'mycmd'; showing man page instead.")));
    QVERIFY(tb->toPlainText().contains(QStringLiteral("Full manual text.")));

    // Mode 3: tldr Only - miss shows honest not-found state and NEVER invokes `man`.
    cfg.setDocsManualProvider(DocsManualProvider::TldrOnly);
    mock.clearRecorded();
    viewer.lookupCommand(QStringLiteral("missingcmd"));
    QCoreApplication::processEvents();
    for (const auto& req : mock.recordedRequests()) {
      QVERIFY2(req.program != QLatin1String("man"),
               "tldr Only mode must never automatically invoke man");
    }
    QVERIFY(tb->toPlainText().contains(QStringLiteral("Page not found in tldr cache")));
    QVERIFY(tb->toPlainText().contains(QStringLiteral("tldr --update")));

    // Mode 4: man mode routes directly to `man` without calling `tldr`.
    cfg.setDocsManualProvider(DocsManualProvider::Man);
    mock.clearRecorded();
    viewer.lookupCommand(QStringLiteral("mycmd"));
    QCoreApplication::processEvents();
    QVERIFY(!mock.recordedRequests().isEmpty());
    QCOMPARE(mock.recordedRequests().at(0).program, QStringLiteral("man"));
    QVERIFY(tb->toPlainText().contains(QStringLiteral("Full manual text.")));
  }

  void viewerThemeCopyAndAccessibleControls() {
    QTemporaryDir cacheDir;
    QVERIFY(cacheDir.isValid());
    writeFile(cacheDir.filePath(QStringLiteral("pages/common/rg.md")),
              "# rg\n\n> Ripgrep recursive search.\n\n"
              "- Search recursively:\n\n"
              "`rg {{pattern}} {{path}}`\n");

    auto& cfg = ConfigManager::instance();
    cfg.setTldrCacheDirectory(cacheDir.path());
    cfg.setDocsManualProvider(DocsManualProvider::TldrFallbackMan);

    ReferenceManualWidget ref;
    QVERIFY(ref.manPageViewer() != nullptr);
    ref.manPageViewer()->setSkipStandardTldrCachesForTesting(true);

    // Check inline toggle & selector accessible names.
    for (const QString& objName : {QStringLiteral("refManPagesModeBtn"),
                                   QStringLiteral("manSourceModeBtn"),
                                   QStringLiteral("tldrSourceModeBtn")}) {
      auto* btn = ref.findChild<QPushButton*>(objName);
      QVERIFY2(btn != nullptr && !btn->accessibleName().trimmed().isEmpty(), qPrintable(objName));
    }
    auto* platCombo = ref.findChild<QComboBox*>(QStringLiteral("tldrPlatformCombo"));
    QVERIFY(platCombo != nullptr && !platCombo->accessibleName().trimmed().isEmpty());

    // Render in dark theme, then switch to light theme and confirm rendered HTML updates palette colors.
    ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
    ref.reloadStyle();
    ref.manPageViewer()->lookupTldrPage(QStringLiteral("rg"));
    QCoreApplication::processEvents();
    const QString darkHtml = ref.manPageViewer()->docBrowser()->browser()->toHtml();
    const QString darkCanvas = ThemeManager::activePalette().canvasHex;
    QVERIFY(darkHtml.contains(darkCanvas, Qt::CaseInsensitive));

    ThemeManager::instance().applyTheme(QStringLiteral("daylight_light"), false);
    ref.reloadStyle();
    QCoreApplication::processEvents();
    const QString lightHtml = ref.manPageViewer()->docBrowser()->browser()->toHtml();
    const QString lightCanvas = ThemeManager::activePalette().canvasHex;
    QVERIFY(lightCanvas.compare(darkCanvas, Qt::CaseInsensitive) != 0);
    QVERIFY(lightHtml.contains(lightCanvas, Qt::CaseInsensitive));
    QVERIFY(lightHtml.contains(QStringLiteral("tldr-copy:0")));
    QVERIFY(lightHtml.contains(QStringLiteral("tldr-open-man:rg")));

    // Clicking the [Copy] link copies the plain command to clipboard and emits signal.
    QSignalSpy copySpy(ref.manPageViewer(), &ManPageViewerWidget::exampleCommandCopied);
    emit ref.manPageViewer()->docBrowser()->browser()->anchorClicked(QUrl(QStringLiteral("tldr-copy:0")));
    QCoreApplication::processEvents();
    QCOMPARE(copySpy.count(), 1);
    QCOMPARE(copySpy.takeFirst().at(0).toString(), QStringLiteral("rg pattern path"));
    if (QClipboard* cb = QApplication::clipboard()) {
      QCOMPARE(cb->text(), QStringLiteral("rg pattern path"));
    }

    // Clicking "Open full man page" flips inline toggle to man and invokes man via MockProcessRunner.
    MockProcessRunner mock;
    ProcessResult manOk;
    manOk.started = true;
    manOk.exitCode = 0;
    manOk.exitStatus = QProcess::NormalExit;
    manOk.stdoutBytes = QByteArray("<html><body><h1>RG(1)</h1><p>Full ripgrep manual.</p></body></html>");
    mock.enqueueResult(manOk);
    ref.manPageViewer()->setProcessRunner(&mock);

    emit ref.manPageViewer()->docBrowser()->browser()->anchorClicked(QUrl(QStringLiteral("tldr-open-man:rg")));
    QCoreApplication::processEvents();
    QCOMPARE(ref.manPageViewer()->activeSource(), ManPageViewerWidget::SourceKind::Man);
    QVERIFY(ref.manPageViewer()->docBrowser()->browser()->toPlainText().contains(QStringLiteral("Full ripgrep manual.")));
  }

 private:
  std::unique_ptr<QTemporaryDir> m_tmpDir;
  std::unique_ptr<ScopedEnvGuard> m_cfgGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgCfgGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgStateGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgCacheGuard;
};

QTEST_MAIN(TestTldrViewer)
#include "test_tldr_viewer.moc"
