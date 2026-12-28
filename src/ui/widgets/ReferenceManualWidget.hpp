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
#include "../../core/docs/TldrProvider.hpp"
#include "../../core/process/IProcessRunner.hpp"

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
#include <memory>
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
    enum class LastDocKind { None, Symbol, EntryPath, ManPlainText, TldrPage };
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
    core::docs::TldrPage m_lastTldrPage;
    bool m_docsetsInitialized = false;

    /// Pairs of <Keyword, AbsoluteHTMLPath> for search results.
    QList<std::pair<QString, QString>> m_searchResults;
};

/**
 * @class ManPageViewerWidget
 * @brief Interactive UNIX man page and tldr command-examples viewer on native QTextBrowser.
 */
class ManPageViewerWidget : public QWidget {
    Q_OBJECT

public:
    enum class SourceKind { Man = 0, Tldr = 1 };

    explicit ManPageViewerWidget(QWidget* parent = nullptr);
    ~ManPageViewerWidget() override;

    /** @brief Looks up a command using the active man/tldr preference (or active inline source toggle). */
    void lookupCommand(const QString& rawQuery, const QString& section = QString());

    /** @brief Looks up a man page by topic and optional section (e.g., "printf", "3"). */
    void lookupManPage(const QString& rawTopic, const QString& section = QString());

    /** @brief Looks up a tldr page by command and optional platform ("auto", "linux", "common", ...). */
    void lookupTldrPage(const QString& rawCommand, const QString& platform = QString());

    /** @brief Switches the inline source toggle between `man` and `tldr`. */
    void setActiveSource(SourceKind source, bool reQueryIfNonEmpty = false);
    [[nodiscard]] SourceKind activeSource() const noexcept { return m_activeSource; }

    /** @brief Injects a custom `IProcessRunner` (primarily for deterministic MockProcessRunner tests). */
    void setProcessRunner(core::process::IProcessRunner* runner) noexcept { m_processRunner = runner; }

    /** @brief When true, skips host XDG/client tldr caches so tests stay hermetic. */
    void setSkipStandardTldrCachesForTesting(bool skip) noexcept { m_skipStandardTldrCaches = skip; }

    QPushButton* manSourceButton() const { return m_manSourceBtn; }
    QPushButton* tldrSourceButton() const { return m_tldrSourceBtn; }
    QComboBox* sectionSelector() const { return m_sectionCombo; }
    QComboBox* platformSelector() const { return m_platformCombo; }
    QLineEdit* searchEdit() const { return m_searchEdit; }
    QPushButton* searchButton() const { return m_searchBtn; }
    HtmlDocBrowser* docBrowser() const { return m_docBrowser; }

    Q_INVOKABLE void reloadStyle();

signals:
    void sourceModeChanged(SourceKind source);
    void exampleCommandCopied(const QString& command);

private slots:
    void performSearch();
    void onProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);

private:
    enum class FetchStage { Idle, HtmlAttempt, PlainFallback };

    void startManLookupInternal(const QString& topic,
                                const QString& section,
                                bool keepFallbackNotice);
    void startManProcess(FetchStage stage);
    void handleManProcessOutput(FetchStage stage,
                                bool started,
                                int exitCode,
                                QProcess::ExitStatus exitStatus,
                                const QString& stdoutText,
                                const QString& stderrText,
                                const QString& errorString);
    void startTldrLookupInternal(const QString& rawQuery, const QString& platformOverride);
    void stopProcess();
    void renderCurrentDocument(bool recordHistory);
    void updateSearchPlaceholder();
    static bool parseTopicAndSection(const QString& rawInput,
                                     const QString& selectedSection,
                                     QString* outTopic,
                                     QString* outSection);

    QPushButton* m_manSourceBtn = nullptr;
    QPushButton* m_tldrSourceBtn = nullptr;
    QComboBox* m_sectionCombo = nullptr;
    QComboBox* m_platformCombo = nullptr;
    QLineEdit* m_searchEdit = nullptr;
    QPushButton* m_searchBtn = nullptr;
    HtmlDocBrowser* m_docBrowser = nullptr;
    QTextBrowser* m_textBrowser = nullptr;
    QProcess* m_process = nullptr;
    core::process::IProcessRunner* m_processRunner = nullptr;
    std::shared_ptr<core::process::ProcessHandle> m_activeAsyncHandle;
    quint64 m_lookupSeq = 0;

    SourceKind m_activeSource = SourceKind::Man;
    bool m_skipStandardTldrCaches = false;
    FetchStage m_fetchStage = FetchStage::Idle;
    QString m_activeTopic;
    QString m_activeSection;
    QString m_lastRawHtml;
    QString m_lastPlainMan;
    QString m_lastBuiltInTopic;
    QString m_lastErrorHeading;
    QString m_lastErrorDetail;
    core::docs::TldrPage m_lastTldrPage;
    QString m_lastTldrNotFoundCmd;
    QString m_lastTldrNotFoundDetail;
    QString m_lastFallbackNotice;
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
