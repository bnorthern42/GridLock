/**
 * @file test_html_doc_browser.cpp
 * @brief Unit tests for native QTextBrowser-based HtmlDocBrowser and ReferenceManualWidget.
 */

#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QScopeGuard>
#include <QShortcut>
#include <QSignalSpy>
#ifdef GRIDLOCK_HAS_QT_SQL
#include <QSqlDatabase>
#include <QSqlQuery>
#endif
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QUrl>
#include <QtTest/QtTest>

#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/managers/DocsetManager.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/widgets/HtmlDocBrowser.hpp"
#include "../../src/ui/widgets/ReferenceManualWidget.hpp"

using gridlock::ui::HtmlDocBrowser;
using gridlock::ui::ManPageViewerWidget;
using gridlock::ui::ReferenceManualWidget;

class TestHtmlDocBrowser : public QObject {
    Q_OBJECT

private slots:
    void testRelativeLinkAndFragmentResolution() {
        QString file;
        QString frag;

        // Pure in-page #fragment anchor.
        QVERIFY(HtmlDocBrowser::resolveRelativeDocLink(
            QStringLiteral("/opt/docsets/C.docset/Contents/Resources/Documents/io/printf.html"),
            QUrl(QStringLiteral("#return-value")), &file, &frag));
        QVERIFY(file.isEmpty());
        QCOMPARE(frag, QStringLiteral("return-value"));

        // Relative sibling/parent docset link with #fragment.
        QVERIFY(HtmlDocBrowser::resolveRelativeDocLink(
            QStringLiteral("/opt/docsets/C.docset/Contents/Resources/Documents/io/printf.html"),
            QUrl(QStringLiteral("../string/strlen.html#Notes")), &file, &frag));
        QCOMPARE(file, QStringLiteral("/opt/docsets/C.docset/Contents/Resources/Documents/string/strlen.html"));
        QCOMPARE(frag, QStringLiteral("Notes"));

        // External HTTP(S) URLs must return false so the browser routes them externally.
        QVERIFY(!HtmlDocBrowser::resolveRelativeDocLink(
            QStringLiteral("/opt/docsets/C.docset/Contents/Resources/Documents/io/printf.html"),
            QUrl(QStringLiteral("https://en.cppreference.com/w/c/io/fprintf")), &file, &frag));
    }

    void testManOverstrikeStrippingAndEscaping() {
        const QString overstruck =
            QStringLiteral("N\bNA\bAM\bME\bE\n  p\bpr\bri\bin\bnt\btf\bf - _\bf_\bo_\br_\bm_\ba_\bt <stdio.h> & printf(3)");
        const QString stripped = HtmlDocBrowser::stripBackspaceOverstrikes(overstruck);
        QVERIFY(stripped.contains(QStringLiteral("NAME")));
        QVERIFY(stripped.contains(QStringLiteral("printf - format <stdio.h> & printf(3)")));
        QVERIFY(!stripped.contains(QLatin1Char('\b')));

        const QString html = HtmlDocBrowser::formatPlainManToHtml(overstruck, QStringLiteral("printf(3)"));
        QVERIFY(html.contains(QStringLiteral("&lt;stdio.h&gt;")));
        QVERIFY(html.contains(QStringLiteral("&amp;")));
        QVERIFY(html.contains(QStringLiteral("<pre>")));
        QVERIFY(html.contains(QStringLiteral("href=\"man://printf/3\"")));
    }

    void testManCrossRefLinkifyingAndParsing() {
        const QString input =
            QStringLiteral("<p>See pthread_create(3p), open(2), and <a href=\"man://dup/2\">dup(2)</a>.</p>");
        const QString linked = HtmlDocBrowser::linkifyManCrossRefsHtml(input);
        QVERIFY(linked.contains(QStringLiteral("<a href=\"man://pthread_create/3p\">pthread_create(3p)</a>")));
        QVERIFY(linked.contains(QStringLiteral("<a href=\"man://open/2\">open(2)</a>")));
        // Existing anchor should not be double-wrapped.
        QVERIFY(!linked.contains(QStringLiteral("<a href=\"man://dup/2\"><a")));

        QString topic;
        QString section;
        QVERIFY(HtmlDocBrowser::parseManCrossRefUrl(
            QUrl(QStringLiteral("man://pthread_create/3p")), &topic, &section));
        QCOMPARE(topic, QStringLiteral("pthread_create"));
        QCOMPARE(section, QStringLiteral("3p"));

        QVERIFY(!HtmlDocBrowser::parseManCrossRefUrl(
            QUrl(QStringLiteral("https://example.org/printf/3")), &topic, &section));
    }

    void testHtmlNavigationHistoryFindAndZoom() {
        HtmlDocBrowser viewer;
        QVERIFY(!viewer.canGoBack());
        QVERIFY(!viewer.canGoForward());

        viewer.setDocumentHtml(QStringLiteral("<html><body><h1>Page One</h1><p>Alpha token</p></body></html>"),
                               QString(), QString(), QStringLiteral("Page One"));
        QCOMPARE(viewer.historyCount(), 1);
        QVERIFY(!viewer.canGoBack());
        QVERIFY(viewer.browser()->toPlainText().contains(QStringLiteral("Alpha token")));

        viewer.setDocumentHtml(QStringLiteral("<html><body><h1>Page Two</h1><p>Beta token</p></body></html>"),
                               QString(), QString(), QStringLiteral("Page Two"));
        QCOMPARE(viewer.historyCount(), 2);
        QVERIFY(viewer.canGoBack());
        QVERIFY(!viewer.canGoForward());
        QVERIFY(viewer.findInPage(QStringLiteral("Beta")));
        QVERIFY(!viewer.findInPage(QStringLiteral("NonExistentNeedle")));

        QVERIFY(viewer.navigateBack());
        QVERIFY(!viewer.canGoBack());
        QVERIFY(viewer.canGoForward());
        QVERIFY(viewer.browser()->toPlainText().contains(QStringLiteral("Alpha token")));

        QVERIFY(viewer.navigateForward());
        QVERIFY(viewer.canGoBack());
        QVERIFY(!viewer.canGoForward());
        QVERIFY(viewer.browser()->toPlainText().contains(QStringLiteral("Beta token")));

        // Zoom in, out, and reset.
        QCOMPARE(viewer.zoomLevel(), 0);
        viewer.zoomInView();
        viewer.zoomInView();
        QCOMPARE(viewer.zoomLevel(), 2);
        viewer.zoomOutView();
        QCOMPARE(viewer.zoomLevel(), 1);
        viewer.resetZoom();
        QCOMPARE(viewer.zoomLevel(), 0);
    }

    void testLocalHtmlFileLoadAndMissingErrorState() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString pagePath = QDir(dir.path()).filePath(QStringLiteral("sample.html"));
        {
            QFile f(pagePath);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write("<html><body><h1>Sample</h1><p>Loaded locally</p></body></html>");
        }

        HtmlDocBrowser viewer;
        QVERIFY(viewer.loadLocalHtmlFile(pagePath));
        QVERIFY(viewer.browser()->toPlainText().contains(QStringLiteral("Loaded locally")));

        QVERIFY(!viewer.loadLocalHtmlFile(QDir(dir.path()).filePath(QStringLiteral("missing.html"))));
        QVERIFY(viewer.browser()->toPlainText().contains(QStringLiteral("Documentation file not found")));
    }

    void testReferenceManualWidgetTabsBuiltInGuidesAndAnchors() {
        QTemporaryDir cfgDir;
        QVERIFY(cfgDir.isValid());
        const bool hadPrevCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
        const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
        qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
        auto restoreCfg = qScopeGuard([hadPrevCfg, prevCfg]() {
            if (hadPrevCfg) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
            else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
        });

        ReferenceManualWidget ref;
        QVERIFY(ref.docsetViewer() != nullptr);
        QVERIFY(ref.manPageViewer() != nullptr);
        QVERIFY(ref.manPageViewer()->sectionSelector() != nullptr);
        QVERIFY(ref.manPageViewer()->sectionSelector()->count() >= 6);

        ref.ensureDocsetsInitialized();
        QVERIFY(ref.isDocsetsInitialized());

        // Verify built-in manual topics and bundled Slurm reference are registered and render non-empty content.
        auto* quickCombo = ref.findChild<QComboBox*>(QStringLiteral("refQuickTopicCombo"));
        auto* resultsList = ref.findChild<QListWidget*>(QStringLiteral("docsetResultsList"));
        QVERIFY(quickCombo != nullptr && resultsList != nullptr);
        QVERIFY(quickCombo->findText(QStringLiteral("ref:slurm")) >= 0);
        QVERIFY(resultsList->count() >= 8);

        QVERIFY(ref.lookupSymbol(QStringLiteral("MPI_Init")));
        const QString mpiText = ref.docsetViewer()->docBrowser()->browser()->toPlainText();
        QVERIFY(!mpiText.trimmed().isEmpty());
        QVERIFY(mpiText.contains(QStringLiteral("MPI_Init")));

        QVERIFY(ref.lookupSymbol(QStringLiteral("ref:slurm")));
        const QString slurmText = ref.docsetViewer()->docBrowser()->browser()->toPlainText();
        QVERIFY2(!slurmText.trimmed().isEmpty(), "Bundled ref:slurm guide must render non-empty text");
        QVERIFY2(slurmText.contains(QStringLiteral("sbatch"), Qt::CaseInsensitive) ||
                     slurmText.contains(QStringLiteral("slurm"), Qt::CaseInsensitive),
                 qPrintable(slurmText.left(200)));

        QVERIFY(ref.lookupSymbol(QStringLiteral("x86_64-abi")));
        QVERIFY(!ref.docsetViewer()->docBrowser()->browser()->toPlainText().trimmed().isEmpty());

        // Mode tab switching between DOCSETS and MAN PAGES renders non-empty content and toggles active pane.
        auto* docsetsBtn = ref.findChild<QPushButton*>(QStringLiteral("refDocsetsModeBtn"));
        auto* manPagesBtn = ref.findChild<QPushButton*>(QStringLiteral("refManPagesModeBtn"));
        auto* stack = ref.findChild<QStackedWidget*>();
        QVERIFY(docsetsBtn != nullptr && manPagesBtn != nullptr && stack != nullptr);

        manPagesBtn->click();
        QCOMPARE(stack->currentIndex(), 1);
        QVERIFY(manPagesBtn->isChecked() && !docsetsBtn->isChecked());
        QVERIFY(!ref.manPageViewer()->docBrowser()->browser()->toPlainText().trimmed().isEmpty());

        docsetsBtn->click();
        QCOMPARE(stack->currentIndex(), 0);
        QVERIFY(docsetsBtn->isChecked() && !manPagesBtn->isChecked());
        QVERIFY(!ref.docsetViewer()->docBrowser()->browser()->toPlainText().trimmed().isEmpty());

        // In-page #anchor navigation and relative local link activation in HtmlDocBrowser.
        HtmlDocBrowser* browser = ref.docsetViewer()->docBrowser();
        const QString anchorHtml = QStringLiteral(
            "<html><body>"
            "<a href=\"#target-sec\">Jump</a>"
            "<p>Top paragraph</p>"
            "<h2 id=\"target-sec\"><a name=\"target-sec\">Target Section</a></h2>"
            "<p>Anchor destination content</p>"
            "</body></html>");
        const QString fakeBase = QStringLiteral("/opt/docsets/Test.docset/Contents/Resources/Documents/index.html");
        browser->setDocumentHtml(anchorHtml, fakeBase, QString(), QStringLiteral("Anchor Test"));

        QSignalSpy localLinkSpy(browser, &HtmlDocBrowser::localDocLinkActivated);
        QSignalSpy manLinkSpy(browser, &HtmlDocBrowser::manCrossRefRequested);
        emit browser->browser()->anchorClicked(QUrl(QStringLiteral("#target-sec")));
        QCOMPARE(localLinkSpy.count(), 0);  // pure in-page #anchor handled directly without file reload

        emit browser->browser()->anchorClicked(QUrl(QStringLiteral("sub/other.html#details")));
        QCOMPARE(localLinkSpy.count(), 1);
        const QList<QVariant> linkArgs = localLinkSpy.takeFirst();
        QCOMPARE(linkArgs.at(0).toString(),
                 QStringLiteral("/opt/docsets/Test.docset/Contents/Resources/Documents/sub/other.html"));
        QCOMPARE(linkArgs.at(1).toString(), QStringLiteral("details"));

        emit browser->browser()->anchorClicked(QUrl(QStringLiteral("man://printf/3")));
        QCOMPARE(manLinkSpy.count(), 1);
        QCOMPARE(manLinkSpy.takeFirst().at(0).toString(), QStringLiteral("printf"));

        QSignalSpy refLinkSpy(browser, &HtmlDocBrowser::referenceGuideRequested);
        emit browser->browser()->anchorClicked(QUrl(QStringLiteral("ref:gdb#breakpoints")));
        QCOMPARE(refLinkSpy.count(), 1);
        const QList<QVariant> refArgs = refLinkSpy.takeFirst();
        QCOMPARE(refArgs.at(0).toString(), QStringLiteral("ref:gdb"));
        QCOMPARE(refArgs.at(1).toString(), QStringLiteral("breakpoints"));
    }

    void testRefGdbAndAllBundledReferenceGuidesResolveCleanly() {
        // Switch working directory to an isolated temp folder to prove bundled QRC guides resolve
        // even when launched outside the repository root.
        QTemporaryDir isolatedCwd;
        QVERIFY(isolatedCwd.isValid());
        const QString origCwd = QDir::currentPath();
        QVERIFY(QDir::setCurrent(isolatedCwd.path()));
        auto restoreCwd = qScopeGuard([&origCwd]() { QDir::setCurrent(origCwd); });

        ReferenceManualWidget ref;
        ref.ensureDocsetsInitialized();
        HtmlDocBrowser* browser = ref.docsetViewer()->docBrowser();
        QVERIFY(browser != nullptr && browser->browser() != nullptr);
        auto* statusLbl = browser->findChild<QLabel*>(QStringLiteral("htmlDocStatusLabel"));
        QVERIFY(statusLbl != nullptr);

        // 1. ref:gdb resolves cleanly with clean heading title and zero raw <picture> or ref:gdb status leak.
        QVERIFY(ref.lookupSymbol(QStringLiteral("ref:gdb")));
        const QString gdbText = browser->browser()->toPlainText();
        QVERIFY2(!gdbText.trimmed().isEmpty(), "ref:gdb must render non-empty GDB reference content");
        QVERIFY(gdbText.contains(QStringLiteral("GDB"), Qt::CaseInsensitive));
        QVERIFY(gdbText.contains(QStringLiteral("backtrace"), Qt::CaseInsensitive));
        QVERIFY(!gdbText.contains(QStringLiteral("<picture"), Qt::CaseInsensitive));
        QVERIFY(!statusLbl->text().contains(QStringLiteral("ref:gdb"), Qt::CaseInsensitive));
        QVERIFY(statusLbl->text().contains(QStringLiteral("GDB"), Qt::CaseInsensitive));

        // 2. Clicking a companion relative .md link inside GDB guide navigates to the rendered target guide.
        emit browser->browser()->anchorClicked(QUrl(QStringLiteral("CPP.md")));
        const QString cppText = browser->browser()->toPlainText();
        QVERIFY(!cppText.trimmed().isEmpty());
        QVERIFY(!cppText.contains(QStringLiteral("```")));
        QVERIFY(!statusLbl->text().contains(QStringLiteral("ref:cpp"), Qt::CaseInsensitive));

        // 3. Clicking a direct ref:gdb anchor inside HtmlDocBrowser navigates back to GDB guide.
        emit browser->browser()->anchorClicked(QUrl(QStringLiteral("ref:gdb")));
        QVERIFY(browser->browser()->toPlainText().contains(QStringLiteral("backtrace"), Qt::CaseInsensitive));

        // 4. Every bundled ref:* target resolves to non-empty content.
        const QStringList allRefs = {
            QStringLiteral("ref:cpp"),        QStringLiteral("ref:c"),
            QStringLiteral("ref:fortran"),    QStringLiteral("ref:gdb"),
            QStringLiteral("ref:mpi"),        QStringLiteral("ref:openmp"),
            QStringLiteral("ref:pthreads"),   QStringLiteral("ref:slurm"),
            QStringLiteral("ref:asm-x86_64"), QStringLiteral("ref:asm-armv8"),
            QStringLiteral("ref:readme"),
        };
        for (const QString& key : allRefs) {
            QVERIFY2(ref.lookupSymbol(key), qPrintable(key));
            QVERIFY2(!browser->browser()->toPlainText().trimmed().isEmpty(), qPrintable(key));
            QVERIFY2(!statusLbl->text().startsWith(QStringLiteral("ref:"), Qt::CaseInsensitive),
                     qPrintable(key + QLatin1String(" -> ") + statusLbl->text()));
        }

        // 5. Unknown ref: key fails cleanly with an error card rather than running `man ref:...`.
        QVERIFY(!ref.lookupSymbol(QStringLiteral("ref:does-not-exist")));
        QVERIFY(browser->browser()->toPlainText().contains(QStringLiteral("Reference guide not found")));

        // 6. Accessibility names on glyph/abbreviated controls in HtmlDocBrowser & ReferenceManualWidget.
        for (const QString& btnName : {QStringLiteral("htmlDocZoomOutBtn"),
                                       QStringLiteral("htmlDocZoomResetBtn"),
                                       QStringLiteral("htmlDocZoomInBtn"),
                                       QStringLiteral("htmlDocFindCloseBtn"),
                                       QStringLiteral("refDocsetsModeBtn"),
                                       QStringLiteral("refManPagesModeBtn")}) {
            auto* btn = ref.findChild<QPushButton*>(btnName);
            QVERIFY2(btn != nullptr && !btn->accessibleName().trimmed().isEmpty(), qPrintable(btnName));
        }
    }

    void testManPageViewerMissingManBinaryFallback() {
        QTemporaryDir emptyPathDir;
        QVERIFY(emptyPathDir.isValid());
        const bool hadPrevPath = qEnvironmentVariableIsSet("PATH");
        const QByteArray prevPath = qgetenv("PATH");
        qputenv("PATH", emptyPathDir.path().toUtf8());
        auto restorePath = qScopeGuard([hadPrevPath, prevPath]() {
            if (hadPrevPath) qputenv("PATH", prevPath);
            else qunsetenv("PATH");
        });

        ManPageViewerWidget viewer;
        QTextBrowser* tb = viewer.docBrowser()->browser();
        QVERIFY(tb != nullptr);

        // 1. Invalid leading-dash query is rejected synchronously before launching `man`.
        viewer.lookupManPage(QStringLiteral("-rf"));
        QVERIFY(tb->toPlainText().contains(QStringLiteral("Invalid man page query")));

        // 2. Built-in MPI topic falls back cleanly to offline built-in manual when `man` binary is absent.
        viewer.lookupManPage(QStringLiteral("MPI_Send"));
        QTRY_VERIFY_WITH_TIMEOUT(tb->toPlainText().contains(QStringLiteral("MPI_Send")) &&
                                     tb->toPlainText().contains(QStringLiteral("MPI-3.1 Point-to-Point")),
                                 3000);

        // 3. Arbitrary non-built-in topic falls back cleanly to the offline generic symbol card.
        viewer.lookupManPage(QStringLiteral("nonexistent_hardening_topic_xyz"));
        QTRY_VERIFY_WITH_TIMEOUT(tb->toPlainText().contains(QStringLiteral("nonexistent_hardening_topic_xyz")) &&
                                     tb->toPlainText().contains(QStringLiteral("ELF64 / C & POSIX Symbol Reference")),
                                 3000);

        // 4. Token that normalizes to empty has no offline card and renders the clean FailedToStart error state.
        viewer.lookupManPage(QStringLiteral("<>"));
        QTRY_VERIFY_WITH_TIMEOUT(tb->toPlainText().contains(QStringLiteral("Unable to start man utility")),
                                 3000);
    }

    void testDocsetManagerRejectsCorruptedSqliteBundles() {
        QTemporaryDir dsRoot;
        QVERIFY(dsRoot.isValid());

        auto makeBundleDir = [&](const QString& name) {
            const QString resDir = dsRoot.filePath(name + QStringLiteral(".docset/Contents/Resources"));
            QDir().mkpath(resDir + QStringLiteral("/Documents"));
            return resDir;
        };

        // 1. Corrupt random-bytes SQLite file.
        {
            const QString res = makeBundleDir(QStringLiteral("Corrupt"));
            QFile f(res + QStringLiteral("/docSet.dsidx"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("NOT_A_VALID_SQLITE_DATABASE_HEADER\x00\xff\xfe\xfd\x01\x02\x03", 41);
        }

        // 2. Truncated SQLite magic header.
        {
            const QString res = makeBundleDir(QStringLiteral("Truncated"));
            QFile f(res + QStringLiteral("/docSet.dsidx"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("SQLite format 3\0CORRUPT", 23);
        }

        // 3. Bundle missing docSet.dsidx entirely.
        (void)makeBundleDir(QStringLiteral("MissingDb"));

        // 4. Empty 0-byte docSet.dsidx file (no schema tables).
        {
            const QString res = makeBundleDir(QStringLiteral("EmptySchema"));
            QFile f(res + QStringLiteral("/docSet.dsidx"));
            QVERIFY(f.open(QIODevice::WriteOnly));
        }

#ifdef GRIDLOCK_HAS_QT_SQL
        // 5. Valid SQLite docset bundle alongside corrupted ones.
        {
            const QString res = makeBundleDir(QStringLiteral("Good"));
            QFile html(res + QStringLiteral("/Documents/good_fn.html"));
            QVERIFY(html.open(QIODevice::WriteOnly | QIODevice::Text));
            html.write("<html><body><h1>good_fn</h1><p>Valid docset entry</p></body></html>");

            const QString dbPath = res + QStringLiteral("/docSet.dsidx");
            {
                QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("test_good_ds"));
                db.setDatabaseName(dbPath);
                QVERIFY(db.open());
                QSqlQuery q(db);
                QVERIFY(q.exec(QStringLiteral("CREATE TABLE searchIndex(id INTEGER PRIMARY KEY, name TEXT, type TEXT, path TEXT);")));
                QVERIFY(q.exec(QStringLiteral("INSERT INTO searchIndex(name, type, path) VALUES ('good_fn', 'Function', 'good_fn.html');")));
                db.close();
            }
            QSqlDatabase::removeDatabase(QStringLiteral("test_good_ds"));
        }
#endif

        auto& dm = gridlock::core::DocsetManager::instance();
        const QString prevDir = dm.docsetDirectory();
        auto restoreDir = qScopeGuard([&]() { dm.setDocsetDirectory(prevDir); });

        dm.setDocsetDirectory(dsRoot.path());
        const QStringList loaded = dm.loadedDocsetNames();
        QVERIFY(!loaded.contains(QStringLiteral("Corrupt")));
        QVERIFY(!loaded.contains(QStringLiteral("Truncated")));
        QVERIFY(!loaded.contains(QStringLiteral("MissingDb")));

        // Searching must never crash even with an empty-schema bundle present.
        const auto missingSearch = dm.search(QStringLiteral("nonexistent_symbol"));
        QVERIFY(missingSearch.isEmpty());

#ifdef GRIDLOCK_HAS_QT_SQL
        QVERIFY(loaded.contains(QStringLiteral("Good")));
        const auto goodSearch = dm.search(QStringLiteral("good_fn"), QStringLiteral("Good"));
        QCOMPARE(goodSearch.size(), 1);
        QCOMPARE(goodSearch.first().first, QStringLiteral("good_fn"));
        QVERIFY(dm.entryHtmlForPath(goodSearch.first().second).contains(QStringLiteral("Valid docset entry")));
#endif
    }

    void testCtrlFAndAltNavInsideMainWindowNoAmbiguity() {
        QTemporaryDir cfgDir;
        QVERIFY(cfgDir.isValid());
        const QByteArray prevCfgEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
        qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
        auto restoreCfgEnv = qScopeGuard([prevCfgEnv]() {
            if (prevCfgEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
            else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfgEnv);
            gridlock::core::ConfigManager::instance().setConfigDirectoryOverride(QString());
        });
        gridlock::core::ConfigManager::instance().setConfigDirectoryOverride(cfgDir.path());

        static QStringList capturedWarnings;
        capturedWarnings.clear();
        const QtMessageHandler prevHandler = qInstallMessageHandler(
            [](QtMsgType type, const QMessageLogContext&, const QString& msg) {
                if (type == QtWarningMsg || type == QtCriticalMsg) {
                    capturedWarnings.append(msg);
                }
            });
        auto restoreHandler = qScopeGuard([&]() { qInstallMessageHandler(prevHandler); });

        // 1. Standalone HtmlDocBrowser: Ctrl+F, Esc, and Alt+Left/Alt+Right work without MainWindow.
        {
            HtmlDocBrowser standalone;
            standalone.resize(640, 400);
            standalone.show();
            standalone.setDocumentHtml(QStringLiteral("<h1>Page 1</h1>"), QString(), QString(), QStringLiteral("P1"));
            standalone.setDocumentHtml(QStringLiteral("<h1>Page 2</h1>"), QString(), QString(), QStringLiteral("P2"));
            standalone.browser()->setFocus();
            QApplication::processEvents();

            auto* findBar = standalone.findChild<QWidget*>(QStringLiteral("htmlDocFindBar"));
            QVERIFY(findBar != nullptr);
            QVERIFY(!findBar->isVisible());

            QTest::keyClick(standalone.browser(), Qt::Key_F, Qt::ControlModifier);
            QApplication::processEvents();
            QVERIFY2(findBar->isVisible(), "Standalone HtmlDocBrowser Ctrl+F must open inline find bar");

            QTest::keyClick(standalone.findChild<QLineEdit*>(QStringLiteral("htmlDocFindEdit")), Qt::Key_Escape);
            QApplication::processEvents();
            QVERIFY(!findBar->isVisible());

            QTest::keyClick(standalone.browser(), Qt::Key_Left, Qt::AltModifier);
            QApplication::processEvents();
            QCOMPARE(standalone.historyIndex(), 0);
            QTest::keyClick(standalone.browser(), Qt::Key_Right, Qt::AltModifier);
            QApplication::processEvents();
            QCOMPARE(standalone.historyIndex(), 1);
        }

        // 2. Hosted inside MainWindow: zero QShortcut ambiguity with MainWindow's Ctrl+F / Alt+Left / Alt+Right,
        //    and Ctrl+F / Edit->Find in View route to HtmlDocBrowser's find bar.
        gridlock::ui::MainWindow mw;
        mw.show();
        auto* hosted = new HtmlDocBrowser(&mw);
        hosted->resize(600, 360);
        hosted->show();
        hosted->setDocumentHtml(QStringLiteral("<h1>Doc 1</h1><p>needle</p>"), QString(), QString(), QStringLiteral("D1"));
        hosted->setDocumentHtml(QStringLiteral("<h1>Doc 2</h1><p>needle</p>"), QString(), QString(), QStringLiteral("D2"));

        // Ensure HtmlDocBrowser does not register a QShortcut colliding with MainWindow's Ctrl+F / Alt+Left / Alt+Right.
        for (auto* sc : hosted->findChildren<QShortcut*>()) {
            QVERIFY2(sc->key() != QKeySequence(Qt::CTRL | Qt::Key_F),
                     "HtmlDocBrowser must not register a Ctrl+F QShortcut that collides with MainWindow actionFindInView");
            QVERIFY2(sc->key() != QKeySequence(Qt::ALT | Qt::Key_Left),
                     "HtmlDocBrowser must not register an Alt+Left QShortcut that collides with MainWindow navBackAct");
            QVERIFY2(sc->key() != QKeySequence(Qt::ALT | Qt::Key_Right),
                     "HtmlDocBrowser must not register an Alt+Right QShortcut that collides with MainWindow navFwdAct");
        }

        auto* hostedFindBar = hosted->findChild<QWidget*>(QStringLiteral("htmlDocFindBar"));
        QVERIFY(hostedFindBar != nullptr);
        QVERIFY(!hostedFindBar->isVisible());

        hosted->browser()->setFocus();
        QApplication::processEvents();
        QTest::keyClick(hosted->browser(), Qt::Key_F, Qt::ControlModifier);
        QApplication::processEvents();
        QVERIFY2(hostedFindBar->isVisible(),
                 "Ctrl+F with focus in HtmlDocBrowser inside MainWindow must open HtmlDocBrowser find bar");

        hosted->closeFindBar();
        QVERIFY(!hostedFindBar->isVisible());
        hosted->browser()->setFocus();
        QApplication::processEvents();
        QVERIFY(mw.triggerEditMenuAction(QStringLiteral("Find in View")));
        QVERIFY2(hostedFindBar->isVisible(),
                 "Edit -> Find in View with focus in HtmlDocBrowser must open HtmlDocBrowser find bar");

        hosted->closeFindBar();
        hosted->browser()->setFocus();
        QApplication::processEvents();
        QTest::keyClick(hosted->browser(), Qt::Key_Left, Qt::AltModifier);
        QApplication::processEvents();
        QCOMPARE(hosted->historyIndex(), 0);
        QTest::keyClick(hosted->browser(), Qt::Key_Right, Qt::AltModifier);
        QApplication::processEvents();
        QCOMPARE(hosted->historyIndex(), 1);

        for (const QString& w : capturedWarnings) {
            QVERIFY2(!w.contains(QStringLiteral("Ambiguous shortcut overload"), Qt::CaseInsensitive),
                     qPrintable(QStringLiteral("Unexpected ambiguous shortcut warning: %1").arg(w)));
        }
    }

    void testZoomVisuallyScalesRenderedFontsAndPixels() {
        auto measureLineHeight = [](HtmlDocBrowser& view) -> int {
            QApplication::processEvents();
            QTextBrowser* tb = view.browser();
            if (!tb || !tb->document()) return 0;
            tb->document()->setTextWidth(tb->viewport()->width());
            QTextCursor cur(tb->document());
            cur.movePosition(QTextCursor::Start);
            // Advance to first non-empty block so we measure actual rendered text height.
            while (!cur.atEnd() && cur.block().text().trimmed().isEmpty()) {
                if (!cur.movePosition(QTextCursor::NextBlock)) break;
            }
            return tb->cursorRect(cur).height();
        };

        // Case 1: Markdown via QTextDocument::toHtml() (ref:slurm path with inline font-size).
        QTextDocument mdDoc;
        mdDoc.setMarkdown(QStringLiteral("# SLURM Guide\n\nRun `sbatch job.sbatch` on the cluster.\n"));
        const QString mdHtml = mdDoc.toHtml();

        // Case 2: Built-in / Docset HTML with explicit <style> font-size: 12px (MPI_Init path).
        const QString docsetHtml = QStringLiteral(
            "<html><head><style>"
            "body, p { font-size: 12px; line-height: 1.45; }"
            "pre { font-size: 11px; }"
            "</style></head><body>"
            "<h1>MPI_Init</h1><p>Initialize the MPI execution environment.</p>"
            "<pre>/* literal prose: font-size: 12px must remain intact */</pre>"
            "</body></html>");

        // Case 3: Plain man page HTML via formatPlainManToHtml (printf manpage path).
        const QString manHtml = HtmlDocBrowser::formatPlainManToHtml(
            QStringLiteral("PRINTF(3)\n\nNAME\n  printf - formatted output conversion\n"),
            QStringLiteral("printf(3)"));

        const QList<std::pair<QString, QString>> cases = {
            {QStringLiteral("markdown_ref"), mdHtml},
            {QStringLiteral("docset_12px"), docsetHtml},
            {QStringLiteral("plain_man"), manHtml},
        };

        for (const auto& [label, html] : cases) {
            HtmlDocBrowser view;
            view.resize(640, 400);
            view.show();
            view.setDocumentHtml(html, QString(), QString(), label);
            QApplication::processEvents();

            const int baseH = measureLineHeight(view);
            const QImage baseImg = view.browser()->viewport()->grab().toImage();
            QVERIFY2(baseH > 0, qPrintable(label));

            // Zoom in 4 steps (140%) and confirm rendered text height AND viewport pixels change.
            for (int i = 0; i < 4; ++i) view.zoomInView();
            QCOMPARE(view.zoomLevel(), 4);
            const int zoomedH = measureLineHeight(view);
            const QImage zoomedImg = view.browser()->viewport()->grab().toImage();
            QVERIFY2(zoomedH > baseH,
                     qPrintable(QStringLiteral("%1: expected zoomed height > base (base=%2, zoomed=%3)")
                                    .arg(label).arg(baseH).arg(zoomedH)));
            QVERIFY2(zoomedImg != baseImg,
                     qPrintable(QStringLiteral("%1: expected viewport pixels to change on zoomIn").arg(label)));

            // Literal prose text inside <pre> must never be rewritten by zoom scaling.
            if (label == QLatin1String("docset_12px")) {
                QVERIFY(view.browser()->toPlainText().contains(QStringLiteral("font-size: 12px")));
            }

            // Reset back to 100% restores base line height.
            view.resetZoom();
            QCOMPARE(view.zoomLevel(), 0);
            const int resetH = measureLineHeight(view);
            QCOMPARE(resetH, baseH);

            // Zoom out 3 steps (70%) shrinks rendered text height below base.
            for (int i = 0; i < 3; ++i) view.zoomOutView();
            QCOMPARE(view.zoomLevel(), -3);
            const int smallH = measureLineHeight(view);
            QVERIFY2(smallH < baseH,
                     qPrintable(QStringLiteral("%1: expected zoomed-out height < base (base=%2, small=%3)")
                                    .arg(label).arg(baseH).arg(smallH)));
        }
    }
};

QTEST_MAIN(TestHtmlDocBrowser)
#include "test_html_doc_browser.moc"
