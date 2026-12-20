/**
 * @file ReferenceManualWidget.cpp
 * @brief Implementation of DocsetViewerWidget and ReferenceManualWidget using native QTextBrowser.
 */

#include "ReferenceManualWidget.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/DocsetManager.hpp"
#include "../../core/managers/ThemeManager.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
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
               "<html><body><div style='color:%1;font-weight:600;margin-bottom:6px;'>%2</div>"
               "<div style='color:%3;'>Querying system manual pages in the background...</div>"
               "</body></html>")
        .arg(pal.accentHex, message.toHtmlEscaped(), pal.mutedTextHex);
}

struct BundledReferenceGuide {
    QString canonicalKey;
    QString displayTitle;
    QString filePath;
    QString fragment;
    QString html;
};

struct BundledGuideMeta {
    QLatin1StringView slug;
    QLatin1StringView fileName;
    QLatin1StringView fallbackTitle;
};

const QVector<BundledGuideMeta>& bundledGuideTable() {
    static const QVector<BundledGuideMeta> kTable = {
        {QLatin1StringView("cpp"), QLatin1StringView("CPP.md"), QLatin1StringView("C++ Reference")},
        {QLatin1StringView("c"), QLatin1StringView("C.md"), QLatin1StringView("C Reference")},
        {QLatin1StringView("fortran"), QLatin1StringView("Fortran.md"), QLatin1StringView("Fortran Reference")},
        {QLatin1StringView("gdb"), QLatin1StringView("GDB.md"), QLatin1StringView("GDB Reference & Cheat Sheet")},
        {QLatin1StringView("mpi"), QLatin1StringView("MPI.md"), QLatin1StringView("MPI Reference")},
        {QLatin1StringView("openmp"), QLatin1StringView("OpenMP.md"), QLatin1StringView("OpenMP Reference")},
        {QLatin1StringView("pthreads"), QLatin1StringView("Pthreads.md"), QLatin1StringView("POSIX Threads Reference")},
        {QLatin1StringView("slurm"), QLatin1StringView("Slurm.md"), QLatin1StringView("Slurm Workload Manager Reference")},
        {QLatin1StringView("asm-x86_64"), QLatin1StringView("ASM-x86_64.md"), QLatin1StringView("x86-64 Assembly Reference")},
        {QLatin1StringView("asm-armv8"), QLatin1StringView("ASM-ARMv8.md"), QLatin1StringView("ARMv8-A Assembly Reference")},
        {QLatin1StringView("readme"), QLatin1StringView("README.md"), QLatin1StringView("Reference Manual Index")},
    };
    return kTable;
}

QStringList bundledReferenceGuideTopics() {
    return {QStringLiteral("ref:cpp"),      QStringLiteral("ref:c"),          QStringLiteral("ref:fortran"),
            QStringLiteral("ref:gdb"),      QStringLiteral("ref:mpi"),        QStringLiteral("ref:openmp"),
            QStringLiteral("ref:pthreads"), QStringLiteral("ref:slurm"),      QStringLiteral("ref:asm-x86_64"),
            QStringLiteral("ref:asm-armv8")};
}

QString canonicalSlugForRefInput(const QString& rawSlug) {
    const QString s = rawSlug.trimmed().toLower();
    if (s == QLatin1String("c++") || s == QLatin1String("cxx")) return QStringLiteral("cpp");
    if (s == QLatin1String("index")) return QStringLiteral("readme");
    if (s == QLatin1String("x86_64") || s == QLatin1String("x86-64")) return QStringLiteral("asm-x86_64");
    if (s == QLatin1String("armv8") || s == QLatin1String("aarch64")) return QStringLiteral("asm-armv8");
    return s;
}

QString refKeyForMarkdownFileName(const QString& fileName) {
    for (const auto& meta : bundledGuideTable()) {
        if (fileName.compare(meta.fileName, Qt::CaseInsensitive) == 0) {
            return QStringLiteral("ref:") + QString(meta.slug);
        }
    }
    return QString();
}

QString extractMarkdownHeadingTitle(const QString& markdown, const QString& fallbackTitle) {
    const QStringList lines = markdown.split(QLatin1Char('\n'));
    for (const QString& rawLine : lines) {
        const QString line = rawLine.trimmed();
        if (line.startsWith(QStringLiteral("# "))) {
            const QString heading = line.mid(2).trimmed();
            if (!heading.isEmpty()) return heading;
        }
    }
    return fallbackTitle;
}

QString sanitizeMarkdownForQTextBrowser(QString markdown) {
    // Strip GitHub <picture>...</picture> dark/light wrappers that QTextDocument cannot parse cleanly.
    static const QRegularExpression kPictureRx(
        QStringLiteral("<picture\\b[^>]*>.*?</picture>"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    markdown.remove(kPictureRx);
    return markdown;
}

QString renderMarkdownToHtml(const QString& markdown) {
    QTextDocument mdDoc;
    mdDoc.setMarkdown(sanitizeMarkdownForQTextBrowser(markdown));
    return mdDoc.toHtml();
}

BundledReferenceGuide resolveBundledReferenceGuide(const QString& key) {
    BundledReferenceGuide out;
    if (!key.startsWith(QStringLiteral("ref:"), Qt::CaseInsensitive)) return out;

    QString slugPart = key.mid(4).trimmed();
    QString fragment;
    const int hashIdx = slugPart.indexOf(QLatin1Char('#'));
    if (hashIdx >= 0) {
        fragment = slugPart.mid(hashIdx + 1).trimmed();
        slugPart = slugPart.left(hashIdx).trimmed();
    }
    const QString slug = canonicalSlugForRefInput(slugPart);
    if (slug.isEmpty() || slug.contains(QLatin1Char('/')) || slug.contains(QStringLiteral(".."))) {
        return out;
    }

    QString expectedFileName = slug + QStringLiteral(".md");
    QString fallbackTitle = slug.toUpper() + QStringLiteral(" Reference");
    for (const auto& meta : bundledGuideTable()) {
        if (slug == meta.slug) {
            expectedFileName = QString(meta.fileName);
            fallbackTitle = QString(meta.fallbackTitle);
            break;
        }
    }

    QStringList roots;
    auto addRoot = [&roots](const QString& p) {
        const QString clean = QDir::cleanPath(p);
        if (!clean.isEmpty() && !roots.contains(clean)) roots.append(clean);
    };
    addRoot(QDir::currentPath() + QStringLiteral("/docs/reference"));
    QDir walkDir(QCoreApplication::applicationDirPath());
    for (int depth = 0; depth < 6; ++depth) {
        addRoot(walkDir.filePath(QStringLiteral("docs/reference")));
        addRoot(walkDir.filePath(QStringLiteral("share/gridlock/docs/reference")));
        if (!walkDir.cdUp()) break;
    }
    addRoot(QStringLiteral("/usr/share/gridlock/docs/reference"));
    addRoot(QStringLiteral("/usr/local/share/gridlock/docs/reference"));
    addRoot(QStringLiteral("/usr/share/doc/gridlock/reference"));

    QString resolvedPath;
    for (const QString& dirPath : roots) {
        const QDir dir(dirPath);
        if (!dir.exists()) continue;
        const QStringList mdFiles = dir.entryList({QStringLiteral("*.md")}, QDir::Files);
        for (const QString& entry : mdFiles) {
            if (entry.compare(expectedFileName, Qt::CaseInsensitive) == 0) {
                resolvedPath = dir.filePath(entry);
                break;
            }
        }
        if (!resolvedPath.isEmpty()) break;
    }

    // Fall back to the Qt resource bundle embedded inside the GridLock binary.
    if (resolvedPath.isEmpty()) {
        const QString qrcCandidate = QStringLiteral(":/reference/") + expectedFileName;
        if (QFile::exists(qrcCandidate)) {
            resolvedPath = qrcCandidate;
        }
    }
    if (resolvedPath.isEmpty()) return out;

    QFile f(resolvedPath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return out;
    const QString markdown = QString::fromUtf8(f.readAll());
    if (markdown.trimmed().isEmpty()) return out;

    out.canonicalKey = QStringLiteral("ref:") + slug;
    out.displayTitle = extractMarkdownHeadingTitle(markdown, fallbackTitle);
    out.filePath = resolvedPath;
    out.fragment = fragment;
    out.html = renderMarkdownToHtml(markdown);
    return out;
}

void splitDocsetPathAndFragment(const QString& rawPath, QString* outFilePath, QString* outFragment) {
    QString clean = rawPath;
    clean.remove(QRegularExpression(QStringLiteral("<[^>]+>")));
    QString frag;
    const int hashIdx = clean.indexOf(QLatin1Char('#'));
    if (hashIdx != -1) {
        frag = clean.mid(hashIdx + 1);
        clean = clean.left(hashIdx);
    }
    const int queryIdx = clean.indexOf(QLatin1Char('?'));
    if (queryIdx != -1) {
        clean = clean.left(queryIdx);
    }
    clean = QUrl::fromPercentEncoding(clean.toUtf8());
    if (outFilePath) *outFilePath = clean;
    if (outFragment) *outFragment = frag;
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
    m_docsetSelector->setAccessibleName(tr("Documentation bundle filter"));
    m_docsetSelector->setMinimumWidth(112);

    m_searchEdit = new QLineEdit(this);
    m_searchEdit->setObjectName(QStringLiteral("docsetSearchEdit"));
    m_searchEdit->setAccessibleName(tr("Search reference manual symbols"));
    m_searchEdit->setPlaceholderText(tr("Search Zeal / MPI / C / C++ symbols..."));
    m_searchEdit->setClearButtonEnabled(true);

    m_resultsList = new QListWidget(leftWidget);
    m_resultsList->setObjectName(QStringLiteral("docsetResultsList"));
    m_resultsList->setAccessibleName(tr("Reference manual search results"));
    m_resultsList->setFrameShape(QFrame::NoFrame);
    leftLayout->addWidget(m_resultsList, 1);

    m_docBrowser = new HtmlDocBrowser(splitter);
    m_textBrowser = m_docBrowser->browser();
    if (m_textBrowser) {
        m_textBrowser->setObjectName(QStringLiteral("docsetTextBrowser"));
    }
    reloadStyle();

    splitter->addWidget(leftWidget);
    splitter->addWidget(m_docBrowser);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 3);
    splitter->setSizes({260, 740});
    mainLayout->addWidget(splitter, 1);

    connect(m_docBrowser, &HtmlDocBrowser::localDocLinkActivated, this,
            [this](const QString& filePath, const QString& fragment) {
                const QFileInfo fi(filePath);
                if (fi.suffix().compare(QStringLiteral("md"), Qt::CaseInsensitive) == 0) {
                    const QString refKey = refKeyForMarkdownFileName(fi.fileName());
                    if (!refKey.isEmpty()) {
                        showSymbolDocumentation(fragment.isEmpty() ? refKey
                                                                   : (refKey + QLatin1Char('#') + fragment));
                        return;
                    }
                    QFile mdFile(filePath);
                    if (mdFile.exists() && mdFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
                        const QString md = QString::fromUtf8(mdFile.readAll());
                        m_docBrowser->setDocumentHtml(
                            renderMarkdownToHtml(md), filePath, fragment,
                            extractMarkdownHeadingTitle(md, fi.completeBaseName()), {}, true);
                        return;
                    }
                }
                const QString combined = fragment.isEmpty()
                                             ? filePath
                                             : (filePath + QLatin1Char('#') + fragment);
                if (!loadDocsetEntryPath(combined, fi.fileName(), true)) {
                    m_docBrowser->loadLocalHtmlFile(filePath, fragment, {}, true);
                }
            });
    connect(m_docBrowser, &HtmlDocBrowser::manCrossRefRequested, this,
            [this](const QString& topic, const QString&) {
                showSymbolDocumentation(topic);
            });
    connect(m_docBrowser, &HtmlDocBrowser::referenceGuideRequested, this,
            [this](const QString& refKey, const QString& fragment) {
                showSymbolDocumentation(fragment.isEmpty() ? refKey
                                                           : (refKey + QLatin1Char('#') + fragment));
            });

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
                        if (m_docBrowser) {
                            m_docBrowser->setDocumentHtml(
                                HtmlDocBrowser::formatPlainManToHtml(plain, sym),
                                QString(), QString(), sym, {}, true);
                        }
                        return;
                    }
                }
                if (!sym.isEmpty() && m_docBrowser) {
                    m_lastDocKind = LastDocKind::Symbol;
                    m_lastSymbol = sym;
                    m_docBrowser->setDocumentHtml(mgr.lookupGenericSymbolHtml(sym),
                                                  QString(), QString(), sym, {}, true);
                }
            });
    connect(m_manFallbackProc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
        if (err != QProcess::FailedToStart) return;
        const QString sym = m_pendingManSymbol;
        m_pendingManSymbol.clear();
        syncDocsetThemePalette();
        if (!sym.isEmpty() && m_docBrowser) {
            m_lastDocKind = LastDocKind::Symbol;
            m_lastSymbol = sym;
            m_docBrowser->setDocumentHtml(
                gridlock::core::DocsetManager::instance().lookupGenericSymbolHtml(sym),
                QString(), QString(), sym, {}, true);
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
    if (m_docBrowser) {
        m_docBrowser->reloadStyle();
    }
    rerenderLastDocument();
}

bool DocsetViewerWidget::loadDocsetEntryPath(const QString& rawPath,
                                             const QString& title,
                                             bool recordHistory) {
    if (!m_docBrowser) return false;
    QString cleanFilePath;
    QString fragment;
    splitDocsetPathAndFragment(rawPath, &cleanFilePath, &fragment);

    syncDocsetThemePalette();
    const QString htmlOutput = gridlock::core::DocsetManager::instance().entryHtmlForPath(rawPath);
    if (htmlOutput.isEmpty()) {
        return false;
    }
    m_lastDocKind = LastDocKind::EntryPath;
    m_lastEntryPath = rawPath;
    m_lastSymbol = title;
    m_docBrowser->setDocumentHtml(htmlOutput, cleanFilePath, fragment, title, {}, recordHistory);
    return true;
}

void DocsetViewerWidget::rerenderLastDocument() {
    if (!m_docBrowser || m_lastDocKind == LastDocKind::None) return;
    auto& mgr = gridlock::core::DocsetManager::instance();
    if (m_lastDocKind == LastDocKind::EntryPath && !m_lastEntryPath.isEmpty()) {
        loadDocsetEntryPath(m_lastEntryPath, m_lastSymbol, false);
    } else if (m_lastDocKind == LastDocKind::ManPlainText && !m_lastManPlainText.isEmpty()) {
        m_docBrowser->setDocumentHtml(
            HtmlDocBrowser::formatPlainManToHtml(m_lastManPlainText, m_lastSymbol),
            QString(), QString(), m_lastSymbol, {}, false);
    } else if (m_lastDocKind == LastDocKind::Symbol && !m_lastSymbol.isEmpty()) {
        const BundledReferenceGuide guide = resolveBundledReferenceGuide(m_lastSymbol);
        if (!guide.html.isEmpty()) {
            m_docBrowser->setDocumentHtml(guide.html, guide.filePath, guide.fragment,
                                          guide.displayTitle, {}, false);
        } else if (mgr.isX86Instruction(m_lastSymbol)) {
            m_docBrowser->setDocumentHtml(mgr.lookupX86InstructionHtml(m_lastSymbol),
                                          QString(), QString(), m_lastSymbol, {}, false);
        } else if (m_lastSymbol.startsWith(QStringLiteral("MPI_"), Qt::CaseInsensitive) ||
                   m_lastSymbol.compare(QStringLiteral("gdb-mi"), Qt::CaseInsensitive) == 0 ||
                   m_lastSymbol.compare(QStringLiteral("x86_64-abi"), Qt::CaseInsensitive) == 0) {
            m_docBrowser->setDocumentHtml(mgr.lookupBuiltInManualHtml(m_lastSymbol),
                                          QString(), QString(), m_lastSymbol, {}, false);
        } else {
            m_docBrowser->setDocumentHtml(mgr.lookupGenericSymbolHtml(m_lastSymbol),
                                          QString(), QString(), m_lastSymbol, {}, false);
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
    if (normalized.startsWith(QStringLiteral("ref:"), Qt::CaseInsensitive)) {
        const BundledReferenceGuide guide = resolveBundledReferenceGuide(normalized);
        if (!guide.html.isEmpty()) {
            m_lastDocKind = LastDocKind::Symbol;
            m_lastSymbol = guide.canonicalKey;
            if (m_docBrowser) {
                m_docBrowser->setDocumentHtml(guide.html, guide.filePath, guide.fragment,
                                              guide.displayTitle, {}, true);
            }
            m_resultsList->blockSignals(true);
            for (int i = 0; i < m_resultsList->count(); ++i) {
                if (m_resultsList->item(i)->text().compare(guide.canonicalKey, Qt::CaseInsensitive) == 0) {
                    m_resultsList->setCurrentRow(i);
                    break;
                }
            }
            m_resultsList->blockSignals(false);
            return true;
        }
        if (normalized.compare(QStringLiteral("ref:gdb"), Qt::CaseInsensitive) == 0) {
            const QString gdbHtml = mgr.lookupBuiltInManualHtml(QStringLiteral("gdb-mi"));
            if (!gdbHtml.isEmpty()) {
                m_lastDocKind = LastDocKind::Symbol;
                m_lastSymbol = QStringLiteral("gdb-mi");
                if (m_docBrowser) {
                    m_docBrowser->setDocumentHtml(gdbHtml, QString(), QString(),
                                                  tr("GDB Reference"), {}, true);
                }
                return true;
            }
        }
        if (m_docBrowser) {
            m_docBrowser->setErrorState(
                tr("Reference guide not found"),
                tr("Available offline guides: %1").arg(bundledReferenceGuideTopics().join(QStringLiteral(", "))));
        }
        return false;
    }

    const auto entry = mgr.findBestEntry(normalized);
    if (entry.isValid() && !entry.htmlContent.isEmpty()) {
        QString cleanPath;
        QString frag;
        splitDocsetPathAndFragment(entry.path, &cleanPath, &frag);
        m_lastDocKind = LastDocKind::EntryPath;
        m_lastEntryPath = entry.path;
        m_lastSymbol = normalized;
        if (m_docBrowser) {
            m_docBrowser->setDocumentHtml(entry.htmlContent, cleanPath, frag, entry.name, {}, true);
        }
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
            if (m_docBrowser) {
                m_docBrowser->setDocumentHtml(x86Html, QString(), QString(), normalized, {}, true);
            }
            return true;
        }
    }

    if (normalized.startsWith(QStringLiteral("MPI_"), Qt::CaseInsensitive) ||
        normalized.compare(QStringLiteral("gdb-mi"), Qt::CaseInsensitive) == 0 ||
        normalized.compare(QStringLiteral("x86_64-abi"), Qt::CaseInsensitive) == 0) {
        const QString html = mgr.lookupBuiltInManualHtml(normalized);
        if (!html.isEmpty()) {
            m_lastDocKind = LastDocKind::Symbol;
            m_lastSymbol = normalized;
            if (m_docBrowser) {
                m_docBrowser->setDocumentHtml(html, QString(), QString(), normalized, {}, true);
            }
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
        if (m_docBrowser) {
            m_docBrowser->setDocumentHtml(
                loadingPlaceholderHtml(tr("Loading man page for '%1'...").arg(normalized)),
                QString(), QString(), normalized, {}, false);
        }
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("MAN_KEEP_FORMATTING"), QStringLiteral("0"));
        m_manFallbackProc->setProcessEnvironment(env);
        m_manFallbackProc->start(QStringLiteral("man"),
                                 {QStringLiteral("-P"), QStringLiteral("cat"), QStringLiteral("--"), normalized});
        return true;
    }

    m_lastDocKind = LastDocKind::Symbol;
    m_lastSymbol = normalized;
    if (m_docBrowser) {
        m_docBrowser->setDocumentHtml(mgr.lookupGenericSymbolHtml(normalized),
                                      QString(), QString(), normalized, {}, true);
    }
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
                !resolveBundledReferenceGuide(guideTopic).html.isEmpty()) {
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

    if (!loadDocsetEntryPath(htmlPath, symbolName, true)) {
        if (m_docBrowser) {
            m_docBrowser->setErrorState(
                tr("Docset page unreadable"),
                tr("Could not open '%1' for symbol '%2'. Verify the docset bundle is intact.")
                    .arg(htmlPath, symbolName));
        }
    }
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
    m_docsetsModeBtn->setAccessibleName(tr("Show offline docsets and built-in guides"));
    m_docsetsModeBtn->setToolTip(tr("Browse offline Zeal/Dash docsets and built-in MPI/ABI cards"));
    m_docsetsModeBtn->setCheckable(true);
    m_docsetsModeBtn->setChecked(true);
    headerLayout->addWidget(m_docsetsModeBtn);

    m_manPagesModeBtn = new QPushButton(tr("MAN PAGES"), m_headerBar);
    m_manPagesModeBtn->setObjectName(QStringLiteral("refManPagesModeBtn"));
    m_manPagesModeBtn->setAccessibleName(tr("Show system man pages"));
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
    m_quickTopicCombo->setAccessibleName(tr("Quick reference topic selector"));
    m_quickTopicCombo->setToolTip(tr("Jump directly to a built-in MPI or ABI reference card"));
    m_quickTopicCombo->setMinimumWidth(132);
    m_quickTopicCombo->addItems({
        QStringLiteral("Quick Topic (F1): MPI_Init"), QStringLiteral("MPI_Send"),
        QStringLiteral("MPI_Recv"), QStringLiteral("MPI_Barrier"),
        QStringLiteral("MPI_Allreduce"), QStringLiteral("MPI_Finalize"),
        QStringLiteral("gdb-mi"), QStringLiteral("x86_64-abi"),
        QStringLiteral("ref:cpp"), QStringLiteral("ref:c"), QStringLiteral("ref:fortran"),
        QStringLiteral("ref:mpi"), QStringLiteral("ref:openmp"), QStringLiteral("ref:pthreads"),
        QStringLiteral("ref:slurm"), QStringLiteral("ref:asm-x86_64"), QStringLiteral("ref:asm-armv8"),
        QStringLiteral("ref:gdb")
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
    if (m_manPageViewer->sectionSelector()) {
        m_manPageViewer->sectionSelector()->setParent(m_headerBar);
        m_manPageViewer->sectionSelector()->setVisible(false);
        headerLayout->addWidget(m_manPageViewer->sectionSelector());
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
        if (m_manPageViewer && m_manPageViewer->sectionSelector()) m_manPageViewer->sectionSelector()->setVisible(!isDocsets);
        if (m_manPageViewer && m_manPageViewer->searchEdit()) m_manPageViewer->searchEdit()->setVisible(!isDocsets);
        if (m_manPageViewer && m_manPageViewer->searchButton()) m_manPageViewer->searchButton()->setVisible(!isDocsets);
        if (persist) {
            QSettings settings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
            settings.setValue("ui/reference_manual_tab", isDocsets ? 0 : 1);
        }
    };

    connect(m_docsetsModeBtn, &QPushButton::clicked, this, [setModeIndex]() { setModeIndex(0, true); });
    connect(m_manPagesModeBtn, &QPushButton::clicked, this, [setModeIndex]() { setModeIndex(1, true); });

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
            "#refManualHeaderBar QPushButton:focus { border: 1.5px solid %5; outline: none; }"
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
        if (m_manPageViewer->sectionSelector()) m_manPageViewer->sectionSelector()->setMinimumHeight(ctrlH);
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
