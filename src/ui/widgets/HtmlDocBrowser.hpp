#pragma once

/**
 * @file HtmlDocBrowser.hpp
 * @brief Native Qt6 Widgets HTML documentation browser built directly on QTextBrowser.
 *
 * Provides Back/Forward navigation history, relative docset link and #fragment anchor
 * resolution, external link handling, inline Ctrl+F find-in-page, Ctrl+/-/0 zoom,
 * ThemeManager-aware default document CSS, and man-page plain-text/cross-ref helpers.
 */

#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVector>
#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;
class QTextBrowser;

namespace gridlock::ui {

/**
 * @class HtmlDocBrowser
 * @brief Lightweight native QTextBrowser wrapper for Dash/Zeal docsets and Unix man pages.
 */
class HtmlDocBrowser : public QWidget {
    Q_OBJECT

public:
    struct HistoryEntry {
        QString html;
        QString filePath;
        QString fragment;
        QString title;
        QStringList searchPaths;
    };

    explicit HtmlDocBrowser(QWidget* parent = nullptr);
    ~HtmlDocBrowser() override = default;

    /** @brief Returns the underlying native QTextBrowser instance. */
    [[nodiscard]] QTextBrowser* browser() const noexcept { return m_browser; }

    /** @brief Displays raw HTML with optional base file path, fragment anchor, and search paths. */
    void setDocumentHtml(const QString& html,
                         const QString& filePath = QString(),
                         const QString& fragment = QString(),
                         const QString& title = QString(),
                         const QStringList& searchPaths = {},
                         bool recordHistory = true);

    /** @brief Loads a local HTML file directly into QTextBrowser, showing a clean error if unreadable. */
    bool loadLocalHtmlFile(const QString& filePath,
                           const QString& fragment = QString(),
                           const QStringList& extraSearchPaths = {},
                           bool recordHistory = true);

    /** @brief Displays a clean theme-aware error or empty-state card. */
    void setErrorState(const QString& heading, const QString& detail);

    /** @brief Updates the compact status label in the navigation bar (e.g. copy confirmation). */
    void showStatusMessage(const QString& text);

    /** @brief Navigates backward in the lightweight document history stack. */
    bool navigateBack();

    /** @brief Navigates forward in the lightweight document history stack. */
    bool navigateForward();

    [[nodiscard]] bool canGoBack() const noexcept { return m_historyIndex > 0; }
    [[nodiscard]] bool canGoForward() const noexcept {
        return m_historyIndex >= 0 && m_historyIndex + 1 < m_history.size();
    }
    [[nodiscard]] int historyCount() const noexcept { return static_cast<int>(m_history.size()); }
    [[nodiscard]] int historyIndex() const noexcept { return m_historyIndex; }

    /** @brief Shows and focuses the inline Ctrl+F find-in-page bar. */
    void openFindBar();
    /** @brief Hides the inline find-in-page bar and returns focus to the browser. */
    void closeFindBar();
    /** @brief Finds the next or previous occurrence of @p needle in the current document. */
    bool findInPage(const QString& needle, bool backward = false);

    /** @brief Adjusts document font zoom level (Ctrl+ / Ctrl- / Ctrl+0). */
    void zoomInView();
    void zoomOutView();
    void resetZoom();
    [[nodiscard]] int zoomLevel() const noexcept { return m_zoomLevel; }

    /** @brief Re-applies active ThemeManager chrome and QTextDocument default stylesheet. */
    Q_INVOKABLE void reloadStyle();

    /** @brief Builds the ThemeManager-aware Qt RichText default stylesheet string scaled by @p zoomScale. */
    [[nodiscard]] static QString buildDefaultDocumentCss(double zoomScale = 1.0);

    /**
     * @brief Scales explicit CSS `font-size` rules (`px`, `pt`, and absolute keywords) inside `<style>`
     *        blocks and tag `style="..."` attributes by @p zoomScale without modifying document prose.
     */
    [[nodiscard]] static QString scaleHtmlFontSizes(const QString& html,
                                                    double zoomScale,
                                                    double basePointSize = 10.0);

    /**
     * @brief Resolves a clicked docset link against @p currentFilePath.
     * @return True when the link targets a local file or in-page #fragment; false for external URLs.
     */
    static bool resolveRelativeDocLink(const QString& currentFilePath,
                                       const QUrl& href,
                                       QString* outFilePath,
                                       QString* outFragment);

    /** @brief Strips Unix nroff/man backspace overstrikes (bold and underline sequences). */
    [[nodiscard]] static QString stripBackspaceOverstrikes(const QString& rawText);

    /** @brief Converts plain-text name(section) man references into clickable man:// links. */
    [[nodiscard]] static QString linkifyManCrossRefsHtml(const QString& htmlText);

    /** @brief Escapes plain-text man output, strips overstrikes, linkifies cross-refs, and wraps in <pre>. */
    [[nodiscard]] static QString formatPlainManToHtml(const QString& rawText,
                                                      const QString& heading = QString());

    /** @brief Parses a man://topic/section URL into topic and optional section strings. */
    static bool parseManCrossRefUrl(const QUrl& url, QString* outTopic, QString* outSection);

    /** @brief Parses a ref:<slug>[#fragment] URL into canonical `ref:<slug>` and optional fragment. */
    static bool parseReferenceGuideUrl(const QUrl& url, QString* outRefKey, QString* outFragment);

signals:
    /** @brief Emitted when the user clicks a man://topic/section cross-reference link. */
    void manCrossRefRequested(const QString& topic, const QString& section);

    /** @brief Emitted when the user clicks a ref:<slug>[#fragment] bundled reference guide link. */
    void referenceGuideRequested(const QString& refKey, const QString& fragment);

    /** @brief Emitted when a local docset HTML link is clicked (so host can apply path checks if desired). */
    void localDocLinkActivated(const QString& filePath, const QString& fragment);

    /** @brief Emitted when the user clicks a `tldr-copy://<index>` button inside a rendered tldr page. */
    void tldrCopyRequested(int exampleIndex);

    /** @brief Emitted when the user clicks a `tldr-open-man://<command>` link inside a rendered tldr page. */
    void tldrOpenManRequested(const QString& command);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    [[nodiscard]] double currentZoomScale() const noexcept;
    void applyHistoryEntry(const HistoryEntry& entry, bool preserveScroll = false);
    void reRenderCurrentEntryForZoom();
    void updateNavigationControls();
    void handleAnchorClicked(const QUrl& url);

    QWidget* m_navBar = nullptr;
    QPushButton* m_backBtn = nullptr;
    QPushButton* m_forwardBtn = nullptr;
    QPushButton* m_findBtn = nullptr;
    QPushButton* m_zoomOutBtn = nullptr;
    QPushButton* m_zoomResetBtn = nullptr;
    QPushButton* m_zoomInBtn = nullptr;
    QLabel* m_statusLabel = nullptr;

    QWidget* m_findBar = nullptr;
    QLineEdit* m_findEdit = nullptr;
    QPushButton* m_findPrevBtn = nullptr;
    QPushButton* m_findNextBtn = nullptr;
    QPushButton* m_findCloseBtn = nullptr;
    QLabel* m_findStatusLabel = nullptr;

    QTextBrowser* m_browser = nullptr;
    QVector<HistoryEntry> m_history;
    HistoryEntry m_currentEntry;
    bool m_hasCurrentEntry = false;
    int m_historyIndex = -1;
    int m_zoomLevel = 0;
    QString m_currentFilePath;
};

}  // namespace gridlock::ui
