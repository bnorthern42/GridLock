/**
 * @file ReferenceManualWidget.cpp
 * @brief Implementation of offline reference manual and documentation viewers.
 *
 * Implements DocsetViewerWidget for searching and rendering Dash/Zeal SQLite
 * docsets, ManPageViewerWidget for querying system man pages via HTML
 * conversion, and ReferenceManualWidget as a unified tabbed container with
 * persistent user preferences.
 */

#include "ReferenceManualWidget.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/DocsetManager.hpp"
#include "../../core/managers/ThemeManager.hpp"

#include <QColor>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPalette>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSignalBlocker>
#include <QTextDocument>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

namespace gridlock::ui {
namespace {

void syncDocsetThemePalette() {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    gridlock::core::DocsetThemePalette dpal;
    dpal.canvasHex = pal.canvasHex;
    dpal.surfaceHex = pal.surfaceHex;
    dpal.altRowHex = pal.altRowHex;
    dpal.borderHex = pal.borderHex;
    dpal.textHex = pal.textHex;
    dpal.mutedTextHex = pal.mutedTextHex;
    dpal.accentHex = pal.accentHex;
    dpal.infoHex = pal.infoHex;
    dpal.successHex = pal.successHex;
    dpal.warningHex = pal.warningHex;
    dpal.uiFontCss = gridlock::core::ThemeManager::uiFontCssStack();
    dpal.codeFontCss = gridlock::core::ThemeManager::codeFontCssStack();
    gridlock::core::DocsetManager::instance().setThemePalette(dpal);
}

QString loadingPlaceholderHtml(const QString& message) {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    return QStringLiteral(
               "<html><body style='background-color:%1;color:%2;font-family:%3;padding:16px 20px;'>"
               "<div style='color:%4;font-weight:600;margin-bottom:6px;'>%5</div>"
               "<div style='font-size:12px;'>Querying system manual pages in the background...</div>"
               "</body></html>")
        .arg(pal.canvasHex, pal.mutedTextHex, gridlock::core::ThemeManager::uiFontCssStack(),
             pal.accentHex, message.toHtmlEscaped());
}

QStringList bundledReferenceGuideTopics() {
    return {QStringLiteral("ref:cpp"),     QStringLiteral("ref:c"),          QStringLiteral("ref:fortran"),
            QStringLiteral("ref:gdb"),     QStringLiteral("ref:mpi"),        QStringLiteral("ref:openmp"),
            QStringLiteral("ref:pthreads"), QStringLiteral("ref:asm-x86_64"), QStringLiteral("ref:asm-armv8")};
}

QString resolveBundledReferenceGuideHtml(const QString& key) {
    if (!key.startsWith(QStringLiteral("ref:"), Qt::CaseInsensitive)) return QString();
    const QString slug = key.mid(4).trimmed().toLower();
    if (slug.isEmpty() || slug.contains(QLatin1Char('/')) || slug.contains(QStringLiteral(".."))) return QString();
    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList roots = {QDir::currentPath() + QStringLiteral("/docs/reference"),
                               appDir + QStringLiteral("/../docs/reference"),
                               appDir + QStringLiteral("/../share/gridlock/docs/reference"),
                               QStringLiteral("/usr/share/doc/gridlock/reference")};
    for (const QString& dir : roots) {
        QFile f(dir + QLatin1Char('/') + slug + QStringLiteral(".md"));
        if (!f.exists() || !f.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
        QTextDocument mdDoc;
        mdDoc.setMarkdown(QString::fromUtf8(f.readAll()));
        const auto pal = gridlock::core::ThemeManager::activePalette();
        const QString css = QStringLiteral(
            "<style>body{background-color:%1;color:%2;font-family:%7;padding:12px 16px;line-height:1.45;}"
            "h1,h2,h3,h4{color:%3;} a{color:%4;text-decoration:none;}"
            "pre,code{background-color:%5;color:%2;border:1px solid %6;font-family:%8;padding:4px 6px;}"
            "table,th,td{border:1px solid %6;border-collapse:collapse;padding:4px 8px;}</style>")
            .arg(pal.canvasHex, pal.textHex, pal.infoHex, pal.accentHex, pal.surfaceHex, pal.borderHex,
                 gridlock::core::ThemeManager::uiFontCssStack(), gridlock::core::ThemeManager::codeFontCssStack());
        QString html = mdDoc.toHtml();
        html.replace(QRegularExpression(QStringLiteral("<body[^>]*>"), QRegularExpression::CaseInsensitiveOption),
                     css + QStringLiteral("<body style='background-color:%1;color:%2;'>").arg(pal.canvasHex, pal.textHex));
        return html;
    }
    return QString();
}

}  // namespace

DocsetViewerWidget::DocsetViewerWidget(QWidget* parent) : QWidget(parent) {
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setContentsMargins(0, 0, 0, 0);
    splitter->setHandleWidth(1);

    auto* leftWidget = new QWidget(splitter);
    auto* leftLayout = new QVBoxLayout(leftWidget);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(0);

    m_docsetSelector = new QComboBox(this);
    m_docsetSelector->setObjectName(QStringLiteral("docsetBundleSelector"));
    m_docsetSelector->setMinimumWidth(112);

    m_searchEdit = new QLineEdit(this);
    m_searchEdit->setObjectName(QStringLiteral("docsetSearchEdit"));
    m_searchEdit->setPlaceholderText(tr("Search Zeal / MPI / C / C++ symbols..."));
    m_searchEdit->setClearButtonEnabled(true);

    m_resultsList = new QListWidget(leftWidget);
    m_resultsList->setObjectName(QStringLiteral("docsetResultsList"));
    m_resultsList->setFrameShape(QFrame::NoFrame);
    leftLayout->addWidget(m_resultsList, 1);

    m_textBrowser = new QTextBrowser(splitter);
    m_textBrowser->setObjectName(QStringLiteral("docsetTextBrowser"));
    m_textBrowser->setFrameShape(QFrame::NoFrame);
    m_textBrowser->setOpenExternalLinks(true);
    m_textBrowser->setReadOnly(true);
    reloadStyle();

    splitter->addWidget(leftWidget);
    splitter->addWidget(m_textBrowser);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 3);
    splitter->setSizes({260, 740});
    mainLayout->addWidget(splitter, 1);

    m_searchDebounceTimer = new QTimer(this);
    m_searchDebounceTimer->setSingleShot(true);
    m_searchDebounceTimer->setInterval(135);
    connect(m_searchDebounceTimer, &QTimer::timeout, this, &DocsetViewerWidget::performSearch);

    m_manFallbackProc = new QProcess(this);
    connect(m_manFallbackProc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this](int exitCode, QProcess::ExitStatus exitStatus) {
                const QString sym = m_pendingManSymbol;
                m_pendingManSymbol.clear();
                syncDocsetThemePalette();
                auto& mgr = gridlock::core::DocsetManager::instance();
                if (exitStatus == QProcess::NormalExit && exitCode == 0) {
                    const QString plain = QString::fromUtf8(m_manFallbackProc->readAllStandardOutput()).trimmed();
                    if (!plain.isEmpty()) {
                        m_lastDocKind = LastDocKind::ManPlainText;
                        m_lastSymbol = sym;
                        m_lastManPlainText = plain;
                        if (m_textBrowser) m_textBrowser->setHtml(mgr.formatSystemManPlainTextHtml(plain));
                        return;
                    }
                }
                if (!sym.isEmpty() && m_textBrowser) {
                    m_lastDocKind = LastDocKind::Symbol;
                    m_lastSymbol = sym;
                    m_textBrowser->setHtml(mgr.lookupGenericSymbolHtml(sym));
                }
            });
    connect(m_manFallbackProc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
        if (err != QProcess::FailedToStart) return;
        const QString sym = m_pendingManSymbol;
        m_pendingManSymbol.clear();
        syncDocsetThemePalette();
        if (!sym.isEmpty() && m_textBrowser) {
            m_lastDocKind = LastDocKind::Symbol;
            m_lastSymbol = sym;
            m_textBrowser->setHtml(gridlock::core::DocsetManager::instance().lookupGenericSymbolHtml(sym));
        }
    });

    connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString&) {
        if (m_searchDebounceTimer) m_searchDebounceTimer->start();
    });
    connect(m_searchEdit, &QLineEdit::returnPressed, this, &DocsetViewerWidget::performSearch);
    connect(m_docsetSelector, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        performSearch();
        if (m_resultsList && m_resultsList->count() > 0) {
            m_resultsList->setCurrentRow(0);
            onResultClicked(0);
        }
    });
    connect(m_resultsList, &QListWidget::currentRowChanged, this,
            &DocsetViewerWidget::onResultClicked);

    if (m_docsetSelector) {
        m_docsetSelector->blockSignals(true);
        m_docsetSelector->addItem(QStringLiteral("Built-in MPI/ABI"), QStringLiteral("Built-in MPI/ABI"));
        m_docsetSelector->blockSignals(false);
    }
}

DocsetViewerWidget::~DocsetViewerWidget() {
    stopManFallbackProcess();
}

void DocsetViewerWidget::stopManFallbackProcess() {
    m_pendingManSymbol.clear();
    if (!m_manFallbackProc) return;
    const QSignalBlocker sb(m_manFallbackProc);
    if (m_manFallbackProc->state() != QProcess::NotRunning) {
        m_manFallbackProc->kill();
        m_manFallbackProc->waitForFinished(300);
    }
}

void DocsetViewerWidget::reloadStyle() {
    syncDocsetThemePalette();
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QFont codeF = gridlock::core::ThemeManager::codeFont();
    const QString codeStack = gridlock::core::ThemeManager::codeFontCssStack();
    const QString codePt = QString::number(codeF.pointSizeF(), 'g', 4);
    const int rowH = (std::max)(20, QFontMetrics(codeF).height() + 6);
    if (m_resultsList) {
        m_resultsList->setStyleSheet(QStringLiteral(
            "QListWidget#docsetResultsList { background-color: %1; color: %2; border: none; "
            "border-right: 1px solid %3; font-family: %6; font-size: %7pt; }"
            "QListWidget#docsetResultsList::item { padding: 3px 8px; min-height: %8px; }"
            "QListWidget#docsetResultsList::item:selected { background-color: %4; color: %5; }")
                                         .arg(pal.headerHex, pal.textHex, pal.borderHex, pal.accentHex,
                                              pal.accentTextHex, codeStack, codePt)
                                         .arg(rowH));
    }
    if (m_textBrowser) {
        m_textBrowser->setStyleSheet(QStringLiteral(
            "QTextBrowser#docsetTextBrowser { background-color: %1; color: %2; border: none; }")
                                         .arg(pal.canvasHex, pal.textHex));
        QPalette qpal = m_textBrowser->palette();
        qpal.setColor(QPalette::Base, QColor(pal.canvasHex));
        qpal.setColor(QPalette::Text, QColor(pal.textHex));
        qpal.setColor(QPalette::Link, QColor(pal.accentHex));
        m_textBrowser->setPalette(qpal);
    }
    rerenderLastDocument();
}

void DocsetViewerWidget::rerenderLastDocument() {
    if (!m_textBrowser || m_lastDocKind == LastDocKind::None) return;
    auto& mgr = gridlock::core::DocsetManager::instance();
    if (m_lastDocKind == LastDocKind::EntryPath && !m_lastEntryPath.isEmpty()) {
        const QString html = mgr.entryHtmlForPath(m_lastEntryPath);
        if (!html.isEmpty()) m_textBrowser->setHtml(html);
    } else if (m_lastDocKind == LastDocKind::ManPlainText && !m_lastManPlainText.isEmpty()) {
        m_textBrowser->setHtml(mgr.formatSystemManPlainTextHtml(m_lastManPlainText));
    } else if (m_lastDocKind == LastDocKind::Symbol && !m_lastSymbol.isEmpty()) {
        const QString guideHtml = resolveBundledReferenceGuideHtml(m_lastSymbol);
        if (!guideHtml.isEmpty()) {
            m_textBrowser->setHtml(guideHtml);
        } else if (mgr.isX86Instruction(m_lastSymbol)) {
            m_textBrowser->setHtml(mgr.lookupX86InstructionHtml(m_lastSymbol));
        } else if (m_lastSymbol.startsWith(QStringLiteral("MPI_"), Qt::CaseInsensitive) ||
                   m_lastSymbol.compare(QStringLiteral("gdb-mi"), Qt::CaseInsensitive) == 0 ||
                   m_lastSymbol.compare(QStringLiteral("x86_64-abi"), Qt::CaseInsensitive) == 0) {
            m_textBrowser->setHtml(mgr.lookupBuiltInManualHtml(m_lastSymbol));
        } else {
            m_textBrowser->setHtml(mgr.lookupGenericSymbolHtml(m_lastSymbol));
        }
    }
}

void DocsetViewerWidget::ensureDocsetsInitialized() {
    if (m_docsetsInitialized) return;
    m_docsetsInitialized = true;
    refreshDocsets();
    if (m_textBrowser && m_textBrowser->toPlainText().trimmed().isEmpty()) {
        showSymbolDocumentation(QStringLiteral("MPI_Init"));
    }
}

void DocsetViewerWidget::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    ensureDocsetsInitialized();
}

void DocsetViewerWidget::refreshDocsets() {
    m_docsetsInitialized = true;
    auto& mgr = gridlock::core::DocsetManager::instance();
    if (mgr.loadedDocsetNames().isEmpty()) mgr.discoverAndLoadSystemDocsets();
    const QStringList zealNames = mgr.loadedDocsetNames();

    if (m_docsetSelector) {
        m_docsetSelector->blockSignals(true);
        m_docsetSelector->clear();
        m_docsetSelector->addItem(
            QStringLiteral("All Docsets (%1)").arg(zealNames.size() + 1),
            QStringLiteral("All Docsets"));
        for (const QString& dsName : zealNames) m_docsetSelector->addItem(dsName, dsName);
        m_docsetSelector->addItem(QStringLiteral("Built-in MPI/ABI"), QStringLiteral("Built-in MPI/ABI"));
        m_docsetSelector->blockSignals(false);
    }
    performSearch();
}

QStringList DocsetViewerWidget::loadedDocsetNames() const {
    const_cast<DocsetViewerWidget*>(this)->ensureDocsetsInitialized();
    QStringList names = gridlock::core::DocsetManager::instance().loadedDocsetNames();
    names.append(QStringLiteral("Built-in MPI/ABI"));
    return names;
}

bool DocsetViewerWidget::showSymbolDocumentation(const QString& rawSymbol) {
    if (!m_docsetsInitialized) {
        m_docsetsInitialized = true;
        refreshDocsets();
    }
    const QString normalized = gridlock::core::DocsetManager::normalizeSymbolName(rawSymbol);
    if (normalized.isEmpty()) return false;
    stopManFallbackProcess();
    syncDocsetThemePalette();

    auto& mgr = gridlock::core::DocsetManager::instance();
    const auto entry = mgr.findBestEntry(normalized);
    if (entry.isValid() && !entry.htmlContent.isEmpty()) {
        m_lastDocKind = LastDocKind::EntryPath;
        m_lastEntryPath = entry.path;
        m_lastSymbol = normalized;
        m_textBrowser->setHtml(entry.htmlContent);
        m_resultsList->blockSignals(true);
        for (int i = 0; i < m_resultsList->count(); ++i) {
            if (m_resultsList->item(i)->text().compare(entry.name, Qt::CaseInsensitive) == 0) {
                m_resultsList->setCurrentRow(i);
                break;
            }
        }
        m_resultsList->blockSignals(false);
        return true;
    }

    if (mgr.isX86Instruction(normalized)) {
        const QString x86Html = mgr.lookupX86InstructionHtml(normalized);
        if (!x86Html.isEmpty()) {
            m_lastDocKind = LastDocKind::Symbol;
            m_lastSymbol = normalized;
            m_textBrowser->setHtml(x86Html);
            return true;
        }
    }

    const QString guideHtml = resolveBundledReferenceGuideHtml(normalized);
    if (!guideHtml.isEmpty()) {
        m_lastDocKind = LastDocKind::Symbol;
        m_lastSymbol = normalized;
        m_textBrowser->setHtml(guideHtml);
        return true;
    }

    if (normalized.startsWith(QStringLiteral("MPI_"), Qt::CaseInsensitive) ||
        normalized.compare(QStringLiteral("gdb-mi"), Qt::CaseInsensitive) == 0 ||
        normalized.compare(QStringLiteral("x86_64-abi"), Qt::CaseInsensitive) == 0) {
        const QString html = mgr.lookupBuiltInManualHtml(normalized);
        if (!html.isEmpty()) {
            m_lastDocKind = LastDocKind::Symbol;
            m_lastSymbol = normalized;
            m_textBrowser->setHtml(html);
            m_resultsList->blockSignals(true);
            for (int i = 0; i < m_resultsList->count(); ++i) {
                if (m_resultsList->item(i)->text().compare(normalized, Qt::CaseInsensitive) == 0) {
                    m_resultsList->setCurrentRow(i);
                    break;
                }
            }
            m_resultsList->blockSignals(false);
            return true;
        }
    }

    // Async system man page lookup (never blocks GUI thread); falls back to generic symbol card on miss.
    if (m_manFallbackProc && !normalized.startsWith(QLatin1Char('-')) &&
        !normalized.contains(QLatin1Char('\n')) && !normalized.contains(QLatin1Char('\r'))) {
        m_pendingManSymbol = normalized;
        m_lastDocKind = LastDocKind::Symbol;
        m_lastSymbol = normalized;
        m_textBrowser->setHtml(loadingPlaceholderHtml(tr("Loading man page for '%1'...").arg(normalized)));
        m_manFallbackProc->start(QStringLiteral("man"),
                                 {QStringLiteral("-P"), QStringLiteral("cat"), QStringLiteral("--"), normalized});
        return true;
    }

    m_lastDocKind = LastDocKind::Symbol;
    m_lastSymbol = normalized;
    m_textBrowser->setHtml(mgr.lookupGenericSymbolHtml(normalized));
    return true;
}

void DocsetViewerWidget::performSearch() {
    const QString query = m_searchEdit ? m_searchEdit->text().trimmed() : QString();
    const QString docsetFilter =
        (m_docsetSelector && m_docsetSelector->currentIndex() >= 0)
            ? m_docsetSelector->currentData().toString()
            : QStringLiteral("All Docsets");

    m_resultsList->clear();
    m_searchResults.clear();

    auto& mgr = gridlock::core::DocsetManager::instance();
    const bool includeBuiltIn =
        docsetFilter.isEmpty() ||
        docsetFilter.startsWith(QStringLiteral("All Docsets"), Qt::CaseInsensitive) ||
        docsetFilter.compare(QStringLiteral("Built-in MPI/ABI"), Qt::CaseInsensitive) == 0;

    if (includeBuiltIn) {
        for (const QString& topic : mgr.builtInTopics()) {
            if (query.isEmpty() || topic.contains(query, Qt::CaseInsensitive)) {
                m_searchResults.append(std::make_pair(topic, QStringLiteral("builtin://") + topic));
            }
        }
        for (const QString& guideTopic : bundledReferenceGuideTopics()) {
            if ((query.isEmpty() || guideTopic.contains(query, Qt::CaseInsensitive)) &&
                !resolveBundledReferenceGuideHtml(guideTopic).isEmpty()) {
                m_searchResults.append(std::make_pair(guideTopic, QStringLiteral("builtin://") + guideTopic));
            }
        }
    }
    if (docsetFilter.compare(QStringLiteral("Built-in MPI/ABI"), Qt::CaseInsensitive) != 0) {
        for (const auto& entry : mgr.search(query, docsetFilter)) {
            if (!entry.second.startsWith(QStringLiteral("builtin://"))) m_searchResults.append(entry);
        }
    }
    for (const auto& result : m_searchResults) m_resultsList->addItem(result.first);
}

void DocsetViewerWidget::onResultClicked(int row) {
    if (row < 0 || row >= m_searchResults.size()) return;

    const QString symbolName = m_searchResults[row].first;
    const QString htmlPath = m_searchResults[row].second;

    if (htmlPath.startsWith(QStringLiteral("builtin://"))) {
        showSymbolDocumentation(symbolName);
        return;
    }

    QString anchorString;
    const int hashIdx = htmlPath.indexOf(QLatin1Char('#'));
    if (hashIdx != -1) anchorString = htmlPath.mid(hashIdx + 1);

    syncDocsetThemePalette();
    const QString htmlOutput = gridlock::core::DocsetManager::instance().entryHtmlForPath(htmlPath);
    if (htmlOutput.isEmpty()) {
        showSymbolDocumentation(symbolName);
        return;
    }

    QString cleanFilePath = htmlPath;
    cleanFilePath.remove(QRegularExpression(QStringLiteral("<[^>]+>")));
    if (hashIdx != -1) cleanFilePath = cleanFilePath.left(cleanFilePath.indexOf(QLatin1Char('#')));
    cleanFilePath = QUrl::fromPercentEncoding(cleanFilePath.toUtf8());
    const QFileInfo fileInfo(cleanFilePath);
    m_textBrowser->document()->setBaseUrl(QUrl::fromLocalFile(fileInfo.absolutePath() + QStringLiteral("/")));
    m_lastDocKind = LastDocKind::EntryPath;
    m_lastEntryPath = htmlPath;
    m_lastSymbol = symbolName;
    m_textBrowser->setHtml(htmlOutput);
    if (!anchorString.isEmpty()) m_textBrowser->scrollToAnchor(anchorString);
}

ManPageViewerWidget::ManPageViewerWidget(QWidget* parent)
    : QWidget(parent), m_process(new QProcess(this)) {
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    m_searchEdit = new QLineEdit(this);
    m_searchEdit->setObjectName(QStringLiteral("manPageSearchEdit"));
    m_searchEdit->setPlaceholderText(tr("Search Man Pages (e.g., MPI_Init, printf)..."));
    m_searchEdit->setToolTip(tr("Enter a command or function name and press Enter or click Search"));
    m_searchEdit->setClearButtonEnabled(true);

    m_searchBtn = new QPushButton(tr("Search"), this);
    m_searchBtn->setObjectName(QStringLiteral("manPageSearchBtn"));
    m_searchBtn->setToolTip(tr("Look up the entered system man page (Enter)"));

    m_textBrowser = new QTextBrowser(this);
    m_textBrowser->setObjectName(QStringLiteral("manPageTextBrowser"));
    m_textBrowser->setFrameShape(QFrame::NoFrame);
    m_textBrowser->setOpenExternalLinks(true);
    m_textBrowser->setReadOnly(true);
    m_lastBuiltInTopic = QStringLiteral("MPI_Init");
    reloadStyle();

    mainLayout->addWidget(m_textBrowser, 1);

    connect(m_searchEdit, &QLineEdit::returnPressed, this, &ManPageViewerWidget::performSearch);
    connect(m_searchBtn, &QPushButton::clicked, this, &ManPageViewerWidget::performSearch);
    connect(m_process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            &ManPageViewerWidget::onProcessFinished);
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
        if (err != QProcess::FailedToStart) return;
        syncDocsetThemePalette();
        const QString query = m_searchEdit ? m_searchEdit->text().trimmed() : QString();
        const QString fallbackHtml = gridlock::core::DocsetManager::instance().lookupBuiltInManualHtml(query);
        if (!fallbackHtml.isEmpty()) {
            m_lastRawHtml.clear();
            m_lastErrorHtmlBody.clear();
            m_lastBuiltInTopic = query;
            m_textBrowser->setHtml(fallbackHtml);
            return;
        }
        m_lastRawHtml.clear();
        m_lastBuiltInTopic.clear();
        m_lastErrorHtmlBody = QStringLiteral("<h2>Unable to start man utility.</h2><p>%1</p>")
                                  .arg(m_process->errorString().toHtmlEscaped());
        renderCurrentDocument();
    });
}

ManPageViewerWidget::~ManPageViewerWidget() {
    if (m_process) {
        m_process->blockSignals(true);
        m_process->disconnect(this);
        if (m_process->state() != QProcess::NotRunning) {
            m_process->kill();
            m_process->waitForFinished(500);
        }
    }
}

void ManPageViewerWidget::reloadStyle() {
    syncDocsetThemePalette();
    const auto pal = gridlock::core::ThemeManager::activePalette();
    if (m_textBrowser) {
        m_textBrowser->setStyleSheet(QStringLiteral(
            "QTextBrowser#manPageTextBrowser { background-color: %1; color: %2; border: none; }")
                                         .arg(pal.canvasHex, pal.textHex));
    }
    renderCurrentDocument();
}

void ManPageViewerWidget::renderCurrentDocument() {
    if (!m_textBrowser) return;
    const auto pal = gridlock::core::ThemeManager::activePalette();
    if (!m_lastRawHtml.isEmpty()) {
        const QString customCss = QStringLiteral(
            "<style>"
            "body { background-color: %1; color: %2; font-family: %7; padding: 12px 16px; }"
            "h1, h2, h3, h4 { color: %3; font-weight: bold; }"
            "a { color: %4; text-decoration: none; }"
            "pre, code, tt { background-color: %5; border-left: 3px solid %4; font-family: %8; padding: 6px; display: block; margin: 8px 0; white-space: pre-wrap; }"
            "b, strong { color: %6; }"
            "</style>")
                                      .arg(pal.canvasHex, pal.textHex, pal.infoHex, pal.accentHex,
                                           pal.headerHex, pal.warningHex,
                                           gridlock::core::ThemeManager::uiFontCssStack(),
                                           gridlock::core::ThemeManager::codeFontCssStack());
        QString styled = m_lastRawHtml;
        if (styled.contains(QStringLiteral("</head>"), Qt::CaseInsensitive)) {
            styled.replace(QRegularExpression(QStringLiteral("</head>"), QRegularExpression::CaseInsensitiveOption),
                           customCss + QStringLiteral("</head>"));
        } else {
            styled = customCss + styled;
        }
        m_textBrowser->setHtml(styled);
    } else if (!m_lastBuiltInTopic.isEmpty()) {
        syncDocsetThemePalette();
        m_textBrowser->setHtml(gridlock::core::DocsetManager::instance().lookupBuiltInManualHtml(m_lastBuiltInTopic));
    } else if (!m_lastErrorHtmlBody.isEmpty()) {
        m_textBrowser->setHtml(QStringLiteral("<div style='background-color: %1; color: %2; padding: 12px 16px;'>%3</div>")
                                   .arg(pal.canvasHex, pal.errorHex, m_lastErrorHtmlBody));
    }
}

void ManPageViewerWidget::performSearch() {
    const QString query = m_searchEdit ? m_searchEdit->text().trimmed() : QString();
    if (query.isEmpty()) return;
    bool invalidQuery = query.startsWith(QLatin1Char('-'));
    for (qsizetype i = 0; i < query.size(); ++i) {
        const char16_t u = query.at(i).unicode();
        if (u < 0x20u || u == 0x7Fu) { invalidQuery = true; break; }
    }
    if (invalidQuery) {
        m_lastRawHtml.clear();
        m_lastBuiltInTopic.clear();
        m_lastErrorHtmlBody = QStringLiteral("<h2>Invalid man page query.</h2>"
                                             "<p>Queries must not begin with '-' or contain control characters.</p>");
        renderCurrentDocument();
        return;
    }

    if (m_process->state() != QProcess::NotRunning) {
        const QSignalBlocker blocker(m_process);
        m_process->kill();
        m_process->waitForFinished(500);
    }

    if (m_textBrowser) {
        m_textBrowser->setHtml(loadingPlaceholderHtml(tr("Loading man page for '%1'...").arg(query)));
    }
    m_process->start(QStringLiteral("man"),
                     QStringList{QStringLiteral("-Thtml"), QStringLiteral("--"), query});
}

void ManPageViewerWidget::onProcessFinished(int exitCode, QProcess::ExitStatus exitStatus) {
    if (exitStatus == QProcess::CrashExit || exitCode != 0) {
        syncDocsetThemePalette();
        const QString query = m_searchEdit ? m_searchEdit->text().trimmed() : QString();
        const QString fallbackHtml = gridlock::core::DocsetManager::instance().lookupBuiltInManualHtml(query);
        if (!fallbackHtml.isEmpty()) {
            m_lastRawHtml.clear();
            m_lastErrorHtmlBody.clear();
            m_lastBuiltInTopic = query;
            m_textBrowser->setHtml(fallbackHtml);
            return;
        }
        m_lastRawHtml.clear();
        m_lastBuiltInTopic.clear();
        m_lastErrorHtmlBody = QStringLiteral("<h2>Error loading man page.</h2><p>%1</p>")
                                  .arg(QString::fromUtf8(m_process->readAllStandardError()).toHtmlEscaped());
        renderCurrentDocument();
        return;
    }

    m_lastBuiltInTopic.clear();
    m_lastErrorHtmlBody.clear();
    m_lastRawHtml = QString::fromUtf8(m_process->readAllStandardOutput());
    renderCurrentDocument();
}

ReferenceManualWidget::ReferenceManualWidget(QWidget* parent) : QWidget(parent) {
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    m_stackedWidget = new QStackedWidget(this);
    m_stackedWidget->setContentsMargins(0, 0, 0, 0);
    m_docsetViewer = new DocsetViewerWidget(m_stackedWidget);
    m_manPageViewer = new ManPageViewerWidget(m_stackedWidget);
    m_stackedWidget->addWidget(m_docsetViewer);
    m_stackedWidget->addWidget(m_manPageViewer);

    m_headerBar = new QWidget(this);
    m_headerBar->setObjectName(QStringLiteral("refManualHeaderBar"));

    auto* headerLayout = new QHBoxLayout(m_headerBar);
    headerLayout->setContentsMargins(6, 2, 6, 2);
    headerLayout->setSpacing(6);

    m_docsetsModeBtn = new QPushButton(tr("DOCSETS"), m_headerBar);
    m_docsetsModeBtn->setObjectName(QStringLiteral("refDocsetsModeBtn"));
    m_docsetsModeBtn->setToolTip(tr("Browse offline Zeal docsets and built-in MPI/ABI cards"));
    m_docsetsModeBtn->setCheckable(true);
    m_docsetsModeBtn->setChecked(true);
    headerLayout->addWidget(m_docsetsModeBtn);

    m_manPagesModeBtn = new QPushButton(tr("MAN PAGES"), m_headerBar);
    m_manPagesModeBtn->setObjectName(QStringLiteral("refManPagesModeBtn"));
    m_manPagesModeBtn->setToolTip(tr("Search local system man pages asynchronously"));
    m_manPagesModeBtn->setCheckable(true);
    m_manPagesModeBtn->setChecked(false);
    headerLayout->addWidget(m_manPagesModeBtn);

    if (m_docsetViewer->docsetSelector()) {
        m_docsetViewer->docsetSelector()->setParent(m_headerBar);
        headerLayout->addWidget(m_docsetViewer->docsetSelector());
    }

    m_quickTopicCombo = new QComboBox(m_headerBar);
    m_quickTopicCombo->setObjectName(QStringLiteral("refQuickTopicCombo"));
    m_quickTopicCombo->setToolTip(tr("Jump directly to a built-in MPI or ABI reference card"));
    m_quickTopicCombo->setMinimumWidth(132);
    m_quickTopicCombo->addItems({
        QStringLiteral("Quick Topic (F1): MPI_Init"), QStringLiteral("MPI_Send"),
        QStringLiteral("MPI_Recv"), QStringLiteral("MPI_Barrier"),
        QStringLiteral("MPI_Allreduce"), QStringLiteral("MPI_Finalize"),
        QStringLiteral("gdb-mi"), QStringLiteral("x86_64-abi"),
        QStringLiteral("ref:cpp"), QStringLiteral("ref:c"), QStringLiteral("ref:fortran"),
        QStringLiteral("ref:mpi"), QStringLiteral("ref:openmp"), QStringLiteral("ref:pthreads"),
        QStringLiteral("ref:asm-x86_64"), QStringLiteral("ref:asm-armv8"), QStringLiteral("ref:gdb")
    });
    connect(m_quickTopicCombo, QOverload<int>::of(&QComboBox::activated),
            this, [this](int idx) {
                if (!m_quickTopicCombo || idx < 0) return;
                QString topic = m_quickTopicCombo->itemText(idx);
                if (topic.startsWith(QStringLiteral("Quick Topic"), Qt::CaseInsensitive)) {
                    topic = topic.section(QLatin1Char(':'), 1).trimmed();
                }
                lookupSymbol(topic);
            });
    headerLayout->addWidget(m_quickTopicCombo);

    if (m_docsetViewer->searchEdit()) {
        m_docsetViewer->searchEdit()->setParent(m_headerBar);
        headerLayout->addWidget(m_docsetViewer->searchEdit(), 1);
    }
    if (m_manPageViewer->searchEdit()) {
        m_manPageViewer->searchEdit()->setParent(m_headerBar);
        m_manPageViewer->searchEdit()->setVisible(false);
        headerLayout->addWidget(m_manPageViewer->searchEdit(), 1);
    }
    if (m_manPageViewer->searchButton()) {
        m_manPageViewer->searchButton()->setParent(m_headerBar);
        m_manPageViewer->searchButton()->setVisible(false);
        headerLayout->addWidget(m_manPageViewer->searchButton());
    }

    mainLayout->addWidget(m_headerBar);
    mainLayout->addWidget(m_stackedWidget, 1);

    auto setModeIndex = [this](int index, bool persist) {
        const bool isDocsets = (index == 0);
        m_docsetsModeBtn->setChecked(isDocsets);
        m_manPagesModeBtn->setChecked(!isDocsets);
        m_stackedWidget->setCurrentIndex(isDocsets ? 0 : 1);
        if (m_docsetViewer && m_docsetViewer->docsetSelector()) m_docsetViewer->docsetSelector()->setVisible(isDocsets);
        if (m_docsetViewer && m_docsetViewer->searchEdit()) m_docsetViewer->searchEdit()->setVisible(isDocsets);
        if (m_manPageViewer && m_manPageViewer->searchEdit()) m_manPageViewer->searchEdit()->setVisible(!isDocsets);
        if (m_manPageViewer && m_manPageViewer->searchButton()) m_manPageViewer->searchButton()->setVisible(!isDocsets);
        if (persist) {
            QSettings settings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
            settings.setValue("ui/reference_manual_tab", isDocsets ? 0 : 1);
        }
    };

    connect(m_docsetsModeBtn, &QPushButton::clicked, this, [setModeIndex]() { setModeIndex(0, true); });
    connect(m_manPagesModeBtn, &QPushButton::clicked, this, [setModeIndex]() { setModeIndex(1, true); });

    // Restore last visited mode from persistent application settings without writing back on construction.
    QSettings settings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    const int savedIndex = settings.value("ui/reference_manual_tab", 0).toInt();
    setModeIndex(savedIndex == 1 ? 1 : 0, false);
    reloadStyle();
}

void ReferenceManualWidget::reloadStyle() {
    auto& tm = gridlock::core::ThemeManager::instance();
    const auto pal = tm.paletteForTheme(tm.activeThemeId());
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const int ctrlH = (std::max)(22, QFontMetrics(uiF).height() + 6);
    const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
    const QString uiPt = QString::number(uiF.pointSizeF(), 'g', 4);
    if (m_headerBar) {
        m_headerBar->setMinimumHeight(ctrlH + 4);
        m_headerBar->setStyleSheet(QStringLiteral(
            "#refManualHeaderBar { background-color: %1; border-bottom: 1px solid %2; font-family: %6; }"
            "#refManualHeaderBar QLabel { color: %3; font-family: %6; font-size: %7pt; font-weight: 600; }"
            "#refManualHeaderBar QPushButton { min-height: %8px; padding: 1px 8px; "
            "background-color: %4; color: %3; border: 1px solid %2; border-radius: 2px; "
            "font-family: %6; font-size: %7pt; font-weight: 600; }"
            "#refManualHeaderBar QPushButton:hover { background-color: %2; border: 1px solid %5; color: %3; }"
            "#refManualHeaderBar QPushButton:checked { background-color: %4; border: 1px solid %5; color: %5; }")
                                       .arg(pal.headerHex, pal.borderHex, pal.textHex, pal.canvasHex, pal.accentHex,
                                            uiStack, uiPt)
                                       .arg(ctrlH));
    }
    if (m_quickTopicCombo) m_quickTopicCombo->setMinimumHeight(ctrlH);
    if (m_docsetViewer) {
        if (m_docsetViewer->docsetSelector()) m_docsetViewer->docsetSelector()->setMinimumHeight(ctrlH);
        if (m_docsetViewer->searchEdit()) m_docsetViewer->searchEdit()->setMinimumHeight(ctrlH);
        m_docsetViewer->reloadStyle();
    }
    if (m_manPageViewer) {
        if (m_manPageViewer->searchEdit()) m_manPageViewer->searchEdit()->setMinimumHeight(ctrlH);
        if (m_manPageViewer->searchButton()) m_manPageViewer->searchButton()->setMinimumHeight(ctrlH);
        m_manPageViewer->reloadStyle();
    }
}

ReferenceManualWidget::~ReferenceManualWidget() = default;

bool ReferenceManualWidget::lookupSymbol(const QString& rawSymbol) {
    if (!m_docsetViewer) return false;
    if (m_stackedWidget && m_stackedWidget->currentIndex() != 0) m_docsetsModeBtn->click();
    return m_docsetViewer->showSymbolDocumentation(rawSymbol);
}

QStringList ReferenceManualWidget::loadedDocsetNames() const {
    return m_docsetViewer ? m_docsetViewer->loadedDocsetNames() : QStringList();
}

int ReferenceManualWidget::headerBarHeight() const {
    return m_headerBar ? m_headerBar->height() : 0;
}

void ReferenceManualWidget::ensureDocsetsInitialized() {
    if (m_docsetViewer) m_docsetViewer->ensureDocsetsInitialized();
}

void ReferenceManualWidget::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    ensureDocsetsInitialized();
}

}  // namespace gridlock::ui

