/**
 * @file HtmlDocBrowser.cpp
 * @brief Native Qt6 Widgets QTextBrowser HTML reader for docsets and Unix man pages.
 */

#include "HtmlDocBrowser.hpp"

#include "../../core/managers/ThemeManager.hpp"

#include <QColor>
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QPalette>
#include <QPushButton>
#include <QRegularExpression>
#include <QShortcut>
#include <QTextBrowser>
#include <QTextDocument>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

constexpr qint64 kMaxLocalHtmlBytes = 4 * 1024 * 1024;
constexpr int kMaxHistoryEntries = 64;
constexpr int kMinZoomLevel = -5;
constexpr int kMaxZoomLevel = 8;

QString stripInlineScripts(QString html) {
    static const QRegularExpression kScriptRx(
        QStringLiteral("<script[^>]*>.*?</script>"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    html.remove(kScriptRx);
    return html;
}

QStringList buildSearchPathsForFile(const QString& filePath, const QStringList& extraPaths) {
    QStringList paths;
    if (!filePath.isEmpty()) {
        const QFileInfo fi(filePath);
        const QString dir = fi.absolutePath();
        if (!dir.isEmpty()) paths.append(dir);
        // Include parent Documents/ directory when inside a .docset bundle so relative assets resolve.
        const int docsIdx = dir.indexOf(QStringLiteral("/Contents/Resources/Documents"));
        if (docsIdx >= 0) {
            const QString docsRoot = dir.left(docsIdx + 28);
            if (!paths.contains(docsRoot)) paths.append(docsRoot);
        }
    }
    for (const QString& p : extraPaths) {
        if (!p.isEmpty() && !paths.contains(p)) paths.append(p);
    }
    return paths;
}

}  // namespace

HtmlDocBrowser::HtmlDocBrowser(QWidget* parent) : QWidget(parent) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Compact navigation & zoom bar.
    m_navBar = new QWidget(this);
    m_navBar->setObjectName(QStringLiteral("htmlDocNavBar"));
    auto* navLayout = new QHBoxLayout(m_navBar);
    navLayout->setContentsMargins(6, 2, 6, 2);
    navLayout->setSpacing(4);

    m_backBtn = new QPushButton(tr("Back"), m_navBar);
    m_backBtn->setObjectName(QStringLiteral("htmlDocBackBtn"));
    m_backBtn->setAccessibleName(tr("Navigate back in documentation history"));
    m_backBtn->setToolTip(tr("Navigate back in documentation history (Alt+Left)"));
    m_backBtn->setEnabled(false);

    m_forwardBtn = new QPushButton(tr("Forward"), m_navBar);
    m_forwardBtn->setObjectName(QStringLiteral("htmlDocForwardBtn"));
    m_forwardBtn->setAccessibleName(tr("Navigate forward in documentation history"));
    m_forwardBtn->setToolTip(tr("Navigate forward in documentation history (Alt+Right)"));
    m_forwardBtn->setEnabled(false);

    m_findBtn = new QPushButton(tr("Find"), m_navBar);
    m_findBtn->setObjectName(QStringLiteral("htmlDocFindBtn"));
    m_findBtn->setAccessibleName(tr("Find in documentation page"));
    m_findBtn->setToolTip(tr("Find text in current page (Ctrl+F)"));

    m_zoomOutBtn = new QPushButton(QStringLiteral("A-"), m_navBar);
    m_zoomOutBtn->setObjectName(QStringLiteral("htmlDocZoomOutBtn"));
    m_zoomOutBtn->setAccessibleName(tr("Zoom out documentation"));
    m_zoomOutBtn->setToolTip(tr("Zoom out (Ctrl+-)"));

    m_zoomResetBtn = new QPushButton(QStringLiteral("100%"), m_navBar);
    m_zoomResetBtn->setObjectName(QStringLiteral("htmlDocZoomResetBtn"));
    m_zoomResetBtn->setAccessibleName(tr("Reset documentation zoom"));
    m_zoomResetBtn->setToolTip(tr("Reset zoom (Ctrl+0)"));

    m_zoomInBtn = new QPushButton(QStringLiteral("A+"), m_navBar);
    m_zoomInBtn->setObjectName(QStringLiteral("htmlDocZoomInBtn"));
    m_zoomInBtn->setAccessibleName(tr("Zoom in documentation"));
    m_zoomInBtn->setToolTip(tr("Zoom in (Ctrl++)"));

    m_statusLabel = new QLabel(m_navBar);
    m_statusLabel->setObjectName(QStringLiteral("htmlDocStatusLabel"));

    navLayout->addWidget(m_backBtn);
    navLayout->addWidget(m_forwardBtn);
    navLayout->addWidget(m_findBtn);
    navLayout->addSpacing(6);
    navLayout->addWidget(m_zoomOutBtn);
    navLayout->addWidget(m_zoomResetBtn);
    navLayout->addWidget(m_zoomInBtn);
    navLayout->addSpacing(8);
    navLayout->addWidget(m_statusLabel, 1);
    root->addWidget(m_navBar);

    // Inline Ctrl+F find bar (hidden by default).
    m_findBar = new QWidget(this);
    m_findBar->setObjectName(QStringLiteral("htmlDocFindBar"));
    m_findBar->setVisible(false);
    auto* findLayout = new QHBoxLayout(m_findBar);
    findLayout->setContentsMargins(6, 3, 6, 3);
    findLayout->setSpacing(4);

    m_findEdit = new QLineEdit(m_findBar);
    m_findEdit->setObjectName(QStringLiteral("htmlDocFindEdit"));
    m_findEdit->setAccessibleName(tr("Find text in documentation"));
    m_findEdit->setPlaceholderText(tr("Find in page..."));
    m_findEdit->setClearButtonEnabled(true);

    m_findPrevBtn = new QPushButton(tr("Prev"), m_findBar);
    m_findPrevBtn->setObjectName(QStringLiteral("htmlDocFindPrevBtn"));
    m_findPrevBtn->setAccessibleName(tr("Find previous match"));
    m_findNextBtn = new QPushButton(tr("Next"), m_findBar);
    m_findNextBtn->setObjectName(QStringLiteral("htmlDocFindNextBtn"));
    m_findNextBtn->setAccessibleName(tr("Find next match"));
    m_findCloseBtn = new QPushButton(QStringLiteral("x"), m_findBar);
    m_findCloseBtn->setObjectName(QStringLiteral("htmlDocFindCloseBtn"));
    m_findCloseBtn->setAccessibleName(tr("Close find bar"));
    m_findCloseBtn->setToolTip(tr("Close find bar (Esc)"));
    m_findStatusLabel = new QLabel(m_findBar);
    m_findStatusLabel->setObjectName(QStringLiteral("htmlDocFindStatusLabel"));

    findLayout->addWidget(m_findEdit, 1);
    findLayout->addWidget(m_findPrevBtn);
    findLayout->addWidget(m_findNextBtn);
    findLayout->addWidget(m_findStatusLabel);
    findLayout->addWidget(m_findCloseBtn);
    root->addWidget(m_findBar);

    // Native Qt6 QTextBrowser with explicit anchor routing.
    m_browser = new QTextBrowser(this);
    m_browser->setObjectName(QStringLiteral("htmlDocTextBrowser"));
    m_browser->setFrameShape(QFrame::NoFrame);
    m_browser->setReadOnly(true);
    m_browser->setOpenLinks(false);
    m_browser->setOpenExternalLinks(false);
    root->addWidget(m_browser, 1);

    connect(m_backBtn, &QPushButton::clicked, this, [this]() { navigateBack(); });
    connect(m_forwardBtn, &QPushButton::clicked, this, [this]() { navigateForward(); });
    connect(m_findBtn, &QPushButton::clicked, this, &HtmlDocBrowser::openFindBar);
    connect(m_zoomOutBtn, &QPushButton::clicked, this, &HtmlDocBrowser::zoomOutView);
    connect(m_zoomResetBtn, &QPushButton::clicked, this, &HtmlDocBrowser::resetZoom);
    connect(m_zoomInBtn, &QPushButton::clicked, this, &HtmlDocBrowser::zoomInView);

    connect(m_findEdit, &QLineEdit::returnPressed, this, [this]() {
        findInPage(m_findEdit->text(), false);
    });
    connect(m_findNextBtn, &QPushButton::clicked, this, [this]() {
        findInPage(m_findEdit->text(), false);
    });
    connect(m_findPrevBtn, &QPushButton::clicked, this, [this]() {
        findInPage(m_findEdit->text(), true);
    });
    connect(m_findCloseBtn, &QPushButton::clicked, this, &HtmlDocBrowser::closeFindBar);

    connect(m_browser, &QTextBrowser::anchorClicked, this, &HtmlDocBrowser::handleAnchorClicked);
    connect(m_browser, QOverload<const QUrl&>::of(&QTextBrowser::highlighted), this,
            [this](const QUrl& url) {
                if (!m_statusLabel) return;
                if (url.isEmpty()) {
                    const QString title = (m_historyIndex >= 0 && m_historyIndex < m_history.size())
                                              ? m_history[m_historyIndex].title
                                              : QString();
                    m_statusLabel->setText(title);
                } else {
                    m_statusLabel->setText(url.toString());
                }
            });

    // Widget-scoped shortcuts for Zoom. Ctrl+F, Esc, and Alt+Left/Right are handled in eventFilter
    // via ShortcutOverride + KeyPress so they never trigger Qt ambiguous-shortcut collisions with
    // MainWindow's window-scoped Find in View (Ctrl+F) or Navigate Back/Forward (Alt+Left/Right) actions.
    auto addShortcut = [this](const QKeySequence& seq, auto&& fn) {
        auto* sc = new QShortcut(seq, this);
        sc->setContext(Qt::WidgetWithChildrenShortcut);
        connect(sc, &QShortcut::activated, this, std::forward<decltype(fn)>(fn));
    };
    addShortcut(QKeySequence::ZoomIn, [this]() { zoomInView(); });
    addShortcut(QKeySequence(Qt::CTRL | Qt::Key_Equal), [this]() { zoomInView(); });
    addShortcut(QKeySequence::ZoomOut, [this]() { zoomOutView(); });
    addShortcut(QKeySequence(Qt::CTRL | Qt::Key_0), [this]() { resetZoom(); });

    installEventFilter(this);
    for (QWidget* child : findChildren<QWidget*>()) {
        if (child) child->installEventFilter(this);
    }

    reloadStyle();
}

bool HtmlDocBrowser::eventFilter(QObject* watched, QEvent* event) {
    if (event && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
        auto* ke = static_cast<QKeyEvent*>(event);
        const auto mods =
            ke->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
        const bool isFind = (mods == Qt::ControlModifier && ke->key() == Qt::Key_F) || ke->matches(QKeySequence::Find);
        const bool isBack = (mods == Qt::AltModifier && ke->key() == Qt::Key_Left);
        const bool isForward = (mods == Qt::AltModifier && ke->key() == Qt::Key_Right);
        const bool isCloseFind =
            (mods == Qt::NoModifier && ke->key() == Qt::Key_Escape && m_findBar && m_findBar->isVisible());

        if (isFind || isBack || isForward || isCloseFind) {
            if (event->type() == QEvent::ShortcutOverride) {
                ke->accept();
                return true;
            }
            if (isFind) {
                openFindBar();
            } else if (isBack) {
                (void)navigateBack();
            } else if (isForward) {
                (void)navigateForward();
            } else if (isCloseFind) {
                closeFindBar();
            }
            ke->accept();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

QString HtmlDocBrowser::buildDefaultDocumentCss() {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QString uiFont = gridlock::core::ThemeManager::uiFontCssStack();
    const QString codeFont = gridlock::core::ThemeManager::codeFontCssStack();
    return QStringLiteral(
               "body { background-color: %1; color: %2; font-family: %7; margin: 12px 16px; }"
               "h1, h2, h3, h4 { color: %3; font-weight: 600; margin-top: 12px; margin-bottom: 6px; }"
               "p, li, dd { color: %2; }"
               "dt, b, strong { color: %6; }"
               "a { color: %4; text-decoration: none; }"
               "code, tt { background-color: %5; color: %2; font-family: %8; }"
               "pre { background-color: %5; color: %2; font-family: %8; padding: 8px; "
               "border: 1px solid %9; white-space: pre-wrap; }"
               "table { border-collapse: collapse; margin: 8px 0; }"
               "th, td { border: 1px solid %9; padding: 4px 8px; }"
               "th { background-color: %5; color: %3; }")
        .arg(pal.canvasHex, pal.textHex, pal.infoHex, pal.accentHex, pal.surfaceHex, pal.warningHex,
             uiFont, codeFont, pal.borderHex);
}

void HtmlDocBrowser::reloadStyle() {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const int btnH = (std::max)(20, QFontMetrics(uiF).height() + 4);
    const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
    const QString uiPt = QString::number(uiF.pointSizeF(), 'g', 4);

    const QString barCss = QStringLiteral(
                               "QWidget#htmlDocNavBar, QWidget#htmlDocFindBar { background-color: %1; "
                               "border-bottom: 1px solid %2; font-family: %6; }"
                               "QWidget#htmlDocNavBar QPushButton, QWidget#htmlDocFindBar QPushButton { min-height: %8px; padding: 1px 7px; background-color: %4; "
                               "color: %3; border: 1px solid %2; border-radius: 2px; font-family: %6; font-size: %7pt; }"
                               "QWidget#htmlDocNavBar QPushButton:hover, QWidget#htmlDocFindBar QPushButton:hover { background-color: %10; border-color: %5; }"
                               "QWidget#htmlDocNavBar QPushButton:pressed, QWidget#htmlDocFindBar QPushButton:pressed { background-color: %2; border-color: %5; }"
                               "QWidget#htmlDocNavBar QPushButton:focus, QWidget#htmlDocFindBar QPushButton:focus { border: 1.5px solid %5; outline: none; }"
                               "QWidget#htmlDocNavBar QPushButton:disabled, QWidget#htmlDocFindBar QPushButton:disabled { background-color: %11; color: %12; border-color: %2; }"
                               "QWidget#htmlDocNavBar QLabel, QWidget#htmlDocFindBar QLabel { color: %9; font-family: %6; font-size: %7pt; }")
                               .arg(pal.headerHex, pal.borderHex, pal.textHex, pal.canvasHex,
                                    pal.accentHex, uiStack, uiPt)
                               .arg(btnH)
                               .arg(pal.mutedTextHex, pal.hoverHex, pal.disabledBgHex, pal.disabledTextHex);
    if (m_navBar) m_navBar->setStyleSheet(barCss);
    if (m_findBar) m_findBar->setStyleSheet(barCss);

    if (m_browser) {
        m_browser->setStyleSheet(QStringLiteral(
            "QTextBrowser { background-color: %1; color: %2; border: none; }")
                                     .arg(pal.canvasHex, pal.textHex));
        QPalette qpal = m_browser->palette();
        qpal.setColor(QPalette::Base, QColor(pal.canvasHex));
        qpal.setColor(QPalette::Text, QColor(pal.textHex));
        qpal.setColor(QPalette::Link, QColor(pal.accentHex));
        m_browser->setPalette(qpal);
        if (m_browser->document()) {
            m_browser->document()->setDefaultStyleSheet(buildDefaultDocumentCss());
        }
    }
}

void HtmlDocBrowser::setDocumentHtml(const QString& html,
                                     const QString& filePath,
                                     const QString& fragment,
                                     const QString& title,
                                     const QStringList& searchPaths,
                                     bool recordHistory) {
    HistoryEntry entry;
    entry.html = stripInlineScripts(html);
    entry.filePath = filePath;
    entry.fragment = fragment;
    entry.title = title;
    entry.searchPaths = buildSearchPathsForFile(filePath, searchPaths);

    if (recordHistory) {
        if (m_historyIndex + 1 < m_history.size()) {
            m_history.resize(m_historyIndex + 1);
        }
        m_history.append(entry);
        if (m_history.size() > kMaxHistoryEntries) {
            m_history.removeFirst();
        }
        m_historyIndex = static_cast<int>(m_history.size()) - 1;
    }

    applyHistoryEntry(entry);
    updateNavigationControls();
}

bool HtmlDocBrowser::loadLocalHtmlFile(const QString& filePath,
                                       const QString& fragment,
                                       const QStringList& extraSearchPaths,
                                       bool recordHistory) {
    const QFileInfo fi(filePath);
    if (!fi.exists() || !fi.isFile() || !fi.isReadable()) {
        setErrorState(tr("Documentation file not found"),
                      tr("Could not read '%1'.").arg(filePath));
        return false;
    }
    QFile f(fi.canonicalFilePath());
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        setErrorState(tr("Unable to open documentation file"),
                      tr("Failed to open '%1': %2").arg(filePath, f.errorString()));
        return false;
    }
    const QString html = QString::fromUtf8(f.read(kMaxLocalHtmlBytes));
    setDocumentHtml(html, fi.canonicalFilePath(), fragment, fi.fileName(), extraSearchPaths,
                    recordHistory);
    return true;
}

void HtmlDocBrowser::setErrorState(const QString& heading, const QString& detail) {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QString html =
        QStringLiteral("<html><body><h3 style='color:%1;'>%2</h3><p style='color:%3;'>%4</p></body></html>")
            .arg(pal.warningHex, heading.toHtmlEscaped(), pal.mutedTextHex, detail.toHtmlEscaped());
    setDocumentHtml(html, QString(), QString(), heading, {}, false);
}

void HtmlDocBrowser::applyHistoryEntry(const HistoryEntry& entry) {
    if (!m_browser) return;
    m_currentFilePath = entry.filePath;
    m_browser->setSearchPaths(entry.searchPaths);
    if (m_browser->document()) {
        m_browser->document()->setDefaultStyleSheet(buildDefaultDocumentCss());
        if (!entry.filePath.isEmpty()) {
            const QFileInfo fi(entry.filePath);
            m_browser->document()->setBaseUrl(
                QUrl::fromLocalFile(fi.absolutePath() + QLatin1Char('/')));
        } else {
            m_browser->document()->setBaseUrl(QUrl());
        }
    }
    m_browser->setHtml(entry.html);
    if (!entry.fragment.isEmpty()) {
        m_browser->scrollToAnchor(entry.fragment);
    }
    if (m_statusLabel) {
        m_statusLabel->setText(entry.title);
    }
}

void HtmlDocBrowser::updateNavigationControls() {
    if (m_backBtn) m_backBtn->setEnabled(canGoBack());
    if (m_forwardBtn) m_forwardBtn->setEnabled(canGoForward());
    if (m_zoomResetBtn) {
        const int pct = 100 + m_zoomLevel * 10;
        m_zoomResetBtn->setText(QStringLiteral("%1%").arg(pct));
    }
}

bool HtmlDocBrowser::navigateBack() {
    if (!canGoBack()) return false;
    --m_historyIndex;
    applyHistoryEntry(m_history[m_historyIndex]);
    updateNavigationControls();
    return true;
}

bool HtmlDocBrowser::navigateForward() {
    if (!canGoForward()) return false;
    ++m_historyIndex;
    applyHistoryEntry(m_history[m_historyIndex]);
    updateNavigationControls();
    return true;
}

void HtmlDocBrowser::openFindBar() {
    if (!m_findBar || !m_findEdit) return;
    m_findBar->setVisible(true);
    m_findEdit->setFocus();
    m_findEdit->selectAll();
}

void HtmlDocBrowser::closeFindBar() {
    if (m_findBar) m_findBar->setVisible(false);
    if (m_findStatusLabel) m_findStatusLabel->clear();
    if (m_browser) m_browser->setFocus();
}

bool HtmlDocBrowser::findInPage(const QString& needle, bool backward) {
    if (!m_browser || needle.isEmpty()) return false;
    const QTextDocument::FindFlags flags = backward ? QTextDocument::FindBackward : QTextDocument::FindFlags();
    bool found = m_browser->find(needle, flags);
    if (!found) {
        // Wrap around to start or end of document.
        QTextCursor cur = m_browser->textCursor();
        cur.movePosition(backward ? QTextCursor::End : QTextCursor::Start);
        m_browser->setTextCursor(cur);
        found = m_browser->find(needle, flags);
    }
    if (m_findStatusLabel) {
        m_findStatusLabel->setText(found ? QString() : tr("No match"));
    }
    return found;
}

void HtmlDocBrowser::zoomInView() {
    if (!m_browser || m_zoomLevel >= kMaxZoomLevel) return;
    m_browser->zoomIn(1);
    ++m_zoomLevel;
    updateNavigationControls();
}

void HtmlDocBrowser::zoomOutView() {
    if (!m_browser || m_zoomLevel <= kMinZoomLevel) return;
    m_browser->zoomOut(1);
    --m_zoomLevel;
    updateNavigationControls();
}

void HtmlDocBrowser::resetZoom() {
    if (!m_browser || m_zoomLevel == 0) return;
    if (m_zoomLevel > 0) {
        m_browser->zoomOut(m_zoomLevel);
    } else {
        m_browser->zoomIn(-m_zoomLevel);
    }
    m_zoomLevel = 0;
    updateNavigationControls();
}

void HtmlDocBrowser::handleAnchorClicked(const QUrl& url) {
    if (!url.isValid()) return;

    // 1. Man page cross-reference (man://printf/3).
    QString manTopic;
    QString manSection;
    if (parseManCrossRefUrl(url, &manTopic, &manSection)) {
        emit manCrossRefRequested(manTopic, manSection);
        return;
    }

    // 1b. Bundled reference guide link (ref:gdb, ref:cpp#section).
    QString refKey;
    QString refFragment;
    if (parseReferenceGuideUrl(url, &refKey, &refFragment)) {
        emit referenceGuideRequested(refKey, refFragment);
        return;
    }

    // 2. External HTTP(S) links open in system browser.
    const QString scheme = url.scheme().toLower();
    if (scheme == QStringLiteral("http") || scheme == QStringLiteral("https")) {
        QDesktopServices::openUrl(url);
        return;
    }

    // 3. Pure #fragment anchor inside the current document.
    if (scheme.isEmpty() && url.path().isEmpty() && url.hasFragment()) {
        if (m_browser) m_browser->scrollToAnchor(url.fragment());
        return;
    }

    // 4. Relative or local file docset link.
    QString targetFile;
    QString targetFragment;
    if (resolveRelativeDocLink(m_currentFilePath, url, &targetFile, &targetFragment)) {
        if (targetFile.isEmpty() && !targetFragment.isEmpty()) {
            if (m_browser) m_browser->scrollToAnchor(targetFragment);
            return;
        }
        if (!targetFile.isEmpty()) {
            if (receivers(SIGNAL(localDocLinkActivated(QString, QString))) > 0) {
                emit localDocLinkActivated(targetFile, targetFragment);
            } else {
                loadLocalHtmlFile(targetFile, targetFragment);
            }
        }
    }
}

bool HtmlDocBrowser::resolveRelativeDocLink(const QString& currentFilePath,
                                            const QUrl& href,
                                            QString* outFilePath,
                                            QString* outFragment) {
    if (outFilePath) outFilePath->clear();
    if (outFragment) outFragment->clear();
    if (!href.isValid()) return false;

    const QString scheme = href.scheme().toLower();
    if (!scheme.isEmpty() && scheme != QStringLiteral("file")) {
        return false;
    }

    const QString fragment = href.fragment();
    if (outFragment) *outFragment = fragment;

    if (scheme.isEmpty() && href.path().isEmpty()) {
        return !fragment.isEmpty();
    }

    if (scheme == QStringLiteral("file")) {
        const QString local = QDir::cleanPath(href.toLocalFile());
        if (outFilePath) *outFilePath = local;
        return !local.isEmpty();
    }

    const QString relPath = QUrl::fromPercentEncoding(href.path().toUtf8());
    if (relPath.isEmpty()) return !fragment.isEmpty();

    if (QDir::isAbsolutePath(relPath)) {
        if (outFilePath) *outFilePath = QDir::cleanPath(relPath);
        return true;
    }

    if (currentFilePath.isEmpty()) return false;
    const QFileInfo baseInfo(currentFilePath);
    const QString resolved = QDir::cleanPath(QDir(baseInfo.absolutePath()).filePath(relPath));
    if (outFilePath) *outFilePath = resolved;
    return true;
}

QString HtmlDocBrowser::stripBackspaceOverstrikes(const QString& rawText) {
    QString out;
    out.reserve(rawText.size());
    for (qsizetype i = 0; i < rawText.size(); ++i) {
        const QChar ch = rawText.at(i);
        if (ch == QLatin1Char('\b')) {
            if (!out.isEmpty()) out.chop(1);
        } else {
            out.append(ch);
        }
    }
    return out;
}

QString HtmlDocBrowser::linkifyManCrossRefsHtml(const QString& htmlText) {
    // Match name(section) like printf(3), pthread_create(3p), open(2), signal(7) outside HTML tags.
    static const QRegularExpression kManRefRx(
        QStringLiteral("\\b([A-Za-z_][A-Za-z0-9_.+-]{1,47})\\(([1-9][A-Za-z]{0,2})\\)"));

    QString out;
    out.reserve(htmlText.size() + 256);
    bool inTag = false;
    bool inAnchor = false;
    qsizetype textStart = 0;

    auto flushText = [&](qsizetype endPos) {
        if (endPos <= textStart) return;
        const QString segment = htmlText.mid(textStart, endPos - textStart);
        if (inAnchor) {
            out.append(segment);
            return;
        }
        qsizetype last = 0;
        auto it = kManRefRx.globalMatch(segment);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            out.append(segment.mid(last, m.capturedStart() - last));
            const QString topic = m.captured(1);
            const QString section = m.captured(2);
            out.append(QStringLiteral("<a href=\"man://%1/%2\">%1(%2)</a>")
                           .arg(topic.toHtmlEscaped(), section.toHtmlEscaped()));
            last = m.capturedEnd();
        }
        out.append(segment.mid(last));
    };

    for (qsizetype i = 0; i < htmlText.size(); ++i) {
        const QChar ch = htmlText.at(i);
        if (!inTag && ch == QLatin1Char('<')) {
            flushText(i);
            inTag = true;
            textStart = i;
        } else if (inTag && ch == QLatin1Char('>')) {
            const QString tag = htmlText.mid(textStart, i - textStart + 1);
            const QString lower = tag.toLower();
            if (lower.startsWith(QStringLiteral("<a ")) || lower == QStringLiteral("<a>")) {
                inAnchor = true;
            } else if (lower.startsWith(QStringLiteral("</a"))) {
                inAnchor = false;
            }
            out.append(tag);
            inTag = false;
            textStart = i + 1;
        }
    }
    if (!inTag) {
        flushText(htmlText.size());
    } else {
        out.append(htmlText.mid(textStart));
    }
    return out;
}

QString HtmlDocBrowser::formatPlainManToHtml(const QString& rawText, const QString& heading) {
    const QString cleaned = stripBackspaceOverstrikes(rawText);
    const QString escaped = cleaned.toHtmlEscaped();
    const QString linked = linkifyManCrossRefsHtml(escaped);
    QString headerHtml;
    if (!heading.trimmed().isEmpty()) {
        headerHtml = QStringLiteral("<h2>%1</h2>").arg(heading.trimmed().toHtmlEscaped());
    }
    return QStringLiteral("<html><body>%1<pre>%2</pre></body></html>").arg(headerHtml, linked);
}

bool HtmlDocBrowser::parseManCrossRefUrl(const QUrl& url, QString* outTopic, QString* outSection) {
    if (outTopic) outTopic->clear();
    if (outSection) outSection->clear();
    if (!url.isValid() || url.scheme().compare(QStringLiteral("man"), Qt::CaseInsensitive) != 0) {
        return false;
    }
    QString topic = url.host().trimmed();
    QString section = url.path().trimmed();
    while (section.startsWith(QLatin1Char('/'))) section.remove(0, 1);
    if (topic.isEmpty() && !section.isEmpty()) {
        const QStringList parts = section.split(QLatin1Char('/'), Qt::SkipEmptyParts);
        if (!parts.isEmpty()) topic = parts[0];
        section = (parts.size() > 1) ? parts[1] : QString();
    }
    if (topic.isEmpty()) return false;
    if (outTopic) *outTopic = topic;
    if (outSection) *outSection = section;
    return true;
}

bool HtmlDocBrowser::parseReferenceGuideUrl(const QUrl& url,
                                            QString* outRefKey,
                                            QString* outFragment) {
    if (outRefKey) outRefKey->clear();
    if (outFragment) outFragment->clear();
    if (!url.isValid() || url.scheme().compare(QStringLiteral("ref"), Qt::CaseInsensitive) != 0) {
        return false;
    }
    QString slug = url.host().trimmed();
    const QString pathPart = url.path().trimmed();
    if (slug.isEmpty()) {
        slug = pathPart;
        while (slug.startsWith(QLatin1Char('/'))) slug.remove(0, 1);
    }
    slug = slug.trimmed().toLower();
    if (slug.isEmpty() || slug.contains(QLatin1Char('/')) || slug.contains(QStringLiteral(".."))) {
        return false;
    }
    if (outRefKey) *outRefKey = QStringLiteral("ref:") + slug;
    if (outFragment) *outFragment = url.fragment().trimmed();
    return true;
}

}  // namespace gridlock::ui
