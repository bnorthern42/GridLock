/**
 * @file test_html_doc_browser.cpp
 * @brief Unit tests for native QTextBrowser-based HtmlDocBrowser and ReferenceManualWidget.
 */

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QUrl>
#include <QtTest/QtTest>

#include "../../src/ui/widgets/HtmlDocBrowser.hpp"
#include "../../src/ui/widgets/ReferenceManualWidget.hpp"

using gridlock::ui::HtmlDocBrowser;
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

    void testReferenceManualWidgetConstructsCleanly() {
        ReferenceManualWidget ref;
        QVERIFY(ref.docsetViewer() != nullptr);
        QVERIFY(ref.manPageViewer() != nullptr);
        QVERIFY(ref.manPageViewer()->sectionSelector() != nullptr);
        QVERIFY(ref.manPageViewer()->sectionSelector()->count() >= 6);
        QVERIFY(ref.lookupSymbol(QStringLiteral("MPI_Init")));
    }
};

QTEST_MAIN(TestHtmlDocBrowser)
#include "test_html_doc_browser.moc"
