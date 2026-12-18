#pragma once

/**
 * @file ReferenceManualWidget.hpp
 * @brief Embedded reference manual and man page documentation browser.
 *
 * Implements ReferenceManualWidget, DocsetViewerWidget, and ManPageViewerWidget
 * on top of Qt's native QTextBrowser (via HtmlDocBrowser), providing offline
 * Dash/Zeal docset querying and Linux system man page rendering.
 */

#include "HtmlDocBrowser.hpp"

#include <QComboBox>
#include <QLineEdit>
#include <QListWidget>
#include <QProcess>
#include <QPushButton>
#include <QSplitter>
#include <QStackedWidget>
#include <QStringList>
#include <QTextBrowser>
#include <QTimer>
#include <QWidget>
#include <utility>

namespace gridlock::ui {

/**
 * @class DocsetViewerWidget
 * @brief Searchable viewer for offline HTML API docsets (MPI, C++, POSIX) using native QTextBrowser.
 */
class DocsetViewerWidget : public QWidget {
    Q_OBJECT

public:
    explicit DocsetViewerWidget(QWidget* parent = nullptr);
    ~DocsetViewerWidget() override;

    bool showSymbolDocumentation(const QString& rawSymbol);
    void refreshDocsets();
    QStringList loadedDocsetNames() const;

    QComboBox* docsetSelector() const { return m_docsetSelector; }
    QLineEdit* searchEdit() const { return m_searchEdit; }
    HtmlDocBrowser* docBrowser() const { return m_docBrowser; }

    void ensureDocsetsInitialized();
    bool isDocsetsInitialized() const { return m_docsetsInitialized; }

    Q_INVOKABLE void reloadStyle();

protected:
    void showEvent(QShowEvent* event) override;

private slots:
    void performSearch();
    void onResultClicked(int row);

private:
    enum class LastDocKind { None, Symbol, EntryPath, ManPlainText };
    void rerenderLastDocument();
    void stopManFallbackProcess();
    bool loadDocsetEntryPath(const QString& rawPath, const QString& title, bool recordHistory);

    QComboBox* m_docsetSelector = nullptr;
    QLineEdit* m_searchEdit = nullptr;
    QListWidget* m_resultsList = nullptr;
    HtmlDocBrowser* m_docBrowser = nullptr;
    QTextBrowser* m_textBrowser = nullptr;
    QTimer* m_searchDebounceTimer = nullptr;
    QProcess* m_manFallbackProc = nullptr;
    QString m_pendingManSymbol;
    LastDocKind m_lastDocKind = LastDocKind::None;
    QString m_lastSymbol;
    QString m_lastEntryPath;
    QString m_lastManPlainText;
    bool m_docsetsInitialized = false;

    /// Pairs of <Keyword, AbsoluteHTMLPath> for search results.
    QList<std::pair<QString, QString>> m_searchResults;
};

/**
 * @class ManPageViewerWidget
 * @brief Interactive UNIX man page viewer using native QTextBrowser HTML with plain-text fallback.
 */
class ManPageViewerWidget : public QWidget {
    Q_OBJECT

public:
    explicit ManPageViewerWidget(QWidget* parent = nullptr);
    ~ManPageViewerWidget() override;

    /** @brief Looks up a man page by topic and optional section (e.g., "printf", "3"). */
    void lookupManPage(const QString& rawTopic, const QString& section = QString());

    QComboBox* sectionSelector() const { return m_sectionCombo; }
    QLineEdit* searchEdit() const { return m_searchEdit; }
    QPushButton* searchButton() const { return m_searchBtn; }
    HtmlDocBrowser* docBrowser() const { return m_docBrowser; }

    Q_INVOKABLE void reloadStyle();

private slots:
    void performSearch();
    void onProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);

private:
    enum class FetchStage { Idle, HtmlAttempt, PlainFallback };

    void startManProcess(FetchStage stage);
    void stopProcess();
    void renderCurrentDocument(bool recordHistory);
    static bool parseTopicAndSection(const QString& rawInput,
                                     const QString& selectedSection,
                                     QString* outTopic,
                                     QString* outSection);

    QComboBox* m_sectionCombo = nullptr;
    QLineEdit* m_searchEdit = nullptr;
    QPushButton* m_searchBtn = nullptr;
    HtmlDocBrowser* m_docBrowser = nullptr;
    QTextBrowser* m_textBrowser = nullptr;
    QProcess* m_process = nullptr;

    FetchStage m_fetchStage = FetchStage::Idle;
    QString m_activeTopic;
    QString m_activeSection;
    QString m_lastRawHtml;
    QString m_lastPlainMan;
    QString m_lastBuiltInTopic;
    QString m_lastErrorHeading;
    QString m_lastErrorDetail;
};

/**
 * @class ReferenceManualWidget
 * @brief Unified single-header container housing docset API references and system manual pages.
 */
class ReferenceManualWidget : public QWidget {
    Q_OBJECT

public:
    explicit ReferenceManualWidget(QWidget* parent = nullptr);
    ~ReferenceManualWidget() override;

    bool lookupSymbol(const QString& rawSymbol);
    QStringList loadedDocsetNames() const;
    int headerBarHeight() const;

    void ensureDocsetsInitialized();
    bool isDocsetsInitialized() const { return m_docsetViewer && m_docsetViewer->isDocsetsInitialized(); }

    DocsetViewerWidget* docsetViewer() const { return m_docsetViewer; }
    ManPageViewerWidget* manPageViewer() const { return m_manPageViewer; }

    Q_INVOKABLE void reloadStyle();

protected:
    void showEvent(QShowEvent* event) override;

private:
    QWidget* m_headerBar = nullptr;
    QPushButton* m_docsetsModeBtn = nullptr;
    QPushButton* m_manPagesModeBtn = nullptr;
    QComboBox* m_quickTopicCombo = nullptr;
    QStackedWidget* m_stackedWidget = nullptr;
    DocsetViewerWidget* m_docsetViewer = nullptr;
    ManPageViewerWidget* m_manPageViewer = nullptr;
};

}  // namespace gridlock::ui
