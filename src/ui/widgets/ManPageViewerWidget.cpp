/**
 * @file ManPageViewerWidget.cpp
 * @brief Native QTextBrowser Unix man page viewer with man -Thtml, plain-text fallback,
 *        section selection, and clickable name(section) cross-references.
 */

#include "ReferenceManualWidget.hpp"

#include "../../core/managers/DocsetManager.hpp"
#include "../../core/managers/ThemeManager.hpp"

#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {

void syncManThemePalette() {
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

bool isValidManToken(const QString& token) {
    if (token.isEmpty() || token.startsWith(QLatin1Char('-'))) return false;
    for (qsizetype i = 0; i < token.size(); ++i) {
        const char16_t u = token.at(i).unicode();
        if (u < 0x20u || u == 0x7Fu) return false;
    }
    return true;
}

}  // namespace

ManPageViewerWidget::ManPageViewerWidget(QWidget* parent)
    : QWidget(parent), m_process(new QProcess(this)) {
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    m_sectionCombo = new QComboBox(this);
    m_sectionCombo->setObjectName(QStringLiteral("manPageSectionCombo"));
    m_sectionCombo->setToolTip(tr("Filter man page lookup by section"));
    m_sectionCombo->addItem(tr("All Sections"), QString());
    m_sectionCombo->addItem(QStringLiteral("1 - Commands"), QStringLiteral("1"));
    m_sectionCombo->addItem(QStringLiteral("2 - Syscalls"), QStringLiteral("2"));
    m_sectionCombo->addItem(QStringLiteral("3 - Library"), QStringLiteral("3"));
    m_sectionCombo->addItem(QStringLiteral("3p - POSIX"), QStringLiteral("3p"));
    m_sectionCombo->addItem(QStringLiteral("5 - Formats"), QStringLiteral("5"));
    m_sectionCombo->addItem(QStringLiteral("7 - Overview"), QStringLiteral("7"));
    m_sectionCombo->addItem(QStringLiteral("8 - Admin"), QStringLiteral("8"));

    m_searchEdit = new QLineEdit(this);
    m_searchEdit->setObjectName(QStringLiteral("manPageSearchEdit"));
    m_searchEdit->setPlaceholderText(tr("Search Man Pages (e.g., printf(3), MPI_Init, 2 open)..."));
    m_searchEdit->setToolTip(tr("Enter a command, function, or topic(section) and press Enter"));
    m_searchEdit->setClearButtonEnabled(true);

    m_searchBtn = new QPushButton(tr("Search"), this);
    m_searchBtn->setObjectName(QStringLiteral("manPageSearchBtn"));
    m_searchBtn->setToolTip(tr("Look up the entered system man page (Enter)"));

    m_docBrowser = new HtmlDocBrowser(this);
    m_textBrowser = m_docBrowser->browser();
    if (m_textBrowser) {
        m_textBrowser->setObjectName(QStringLiteral("manPageTextBrowser"));
    }
    mainLayout->addWidget(m_docBrowser, 1);

    m_lastBuiltInTopic = QStringLiteral("MPI_Init");
    reloadStyle();

    connect(m_docBrowser, &HtmlDocBrowser::manCrossRefRequested, this,
            [this](const QString& topic, const QString& section) {
                lookupManPage(topic, section);
            });
    connect(m_searchEdit, &QLineEdit::returnPressed, this, &ManPageViewerWidget::performSearch);
    connect(m_searchBtn, &QPushButton::clicked, this, &ManPageViewerWidget::performSearch);
    connect(m_sectionCombo, QOverload<int>::of(&QComboBox::activated), this, [this](int) {
        if (m_searchEdit && !m_searchEdit->text().trimmed().isEmpty()) {
            performSearch();
        }
    });
    connect(m_process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            &ManPageViewerWidget::onProcessFinished);
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
        if (err != QProcess::FailedToStart) return;
        syncManThemePalette();
        const QString fallbackHtml =
            gridlock::core::DocsetManager::instance().lookupBuiltInManualHtml(m_activeTopic);
        if (!fallbackHtml.isEmpty()) {
            m_lastRawHtml.clear();
            m_lastPlainMan.clear();
            m_lastErrorHeading.clear();
            m_lastErrorDetail.clear();
            m_lastBuiltInTopic = m_activeTopic;
            renderCurrentDocument(true);
            return;
        }
        m_lastRawHtml.clear();
        m_lastPlainMan.clear();
        m_lastBuiltInTopic.clear();
        m_lastErrorHeading = tr("Unable to start man utility");
        m_lastErrorDetail = m_process->errorString();
        renderCurrentDocument(false);
    });
}

ManPageViewerWidget::~ManPageViewerWidget() {
    stopProcess();
}

void ManPageViewerWidget::stopProcess() {
    m_fetchStage = FetchStage::Idle;
    if (!m_process) return;
    const QSignalBlocker sb(m_process);
    if (m_process->state() != QProcess::NotRunning) {
        m_process->kill();
        m_process->waitForFinished(500);
    }
}

void ManPageViewerWidget::reloadStyle() {
    syncManThemePalette();
    if (m_docBrowser) {
        m_docBrowser->reloadStyle();
    }
    renderCurrentDocument(false);
}

bool ManPageViewerWidget::parseTopicAndSection(const QString& rawInput,
                                               const QString& selectedSection,
                                               QString* outTopic,
                                               QString* outSection) {
    const QString trimmed = rawInput.trimmed();
    if (trimmed.isEmpty()) return false;

    // 1. Handle "printf(3)" or "pthread_create(3p)" form.
    static const QRegularExpression kParenRx(
        QStringLiteral("^([A-Za-z_][A-Za-z0-9_.+-]*)\\(([1-9][A-Za-z]{0,2})\\)$"));
    if (const auto m = kParenRx.match(trimmed); m.hasMatch()) {
        if (outTopic) *outTopic = m.captured(1);
        if (outSection) *outSection = m.captured(2);
        return true;
    }

    // 2. Handle "3 printf" or "3p pthread_create" form.
    static const QRegularExpression kSpaceSectionRx(
        QStringLiteral("^([1-9][A-Za-z]{0,2})\\s+([A-Za-z0-9_.+-]+)$"));
    if (const auto m = kSpaceSectionRx.match(trimmed); m.hasMatch()) {
        if (outSection) *outSection = m.captured(1);
        if (outTopic) *outTopic = m.captured(2);
        return true;
    }

    // 3. Plain topic with optional combo-box section.
    if (outTopic) *outTopic = trimmed;
    if (outSection) *outSection = selectedSection.trimmed();
    return true;
}

void ManPageViewerWidget::lookupManPage(const QString& rawTopic, const QString& section) {
    if (m_searchEdit) {
        const QString display = section.isEmpty()
                                    ? rawTopic.trimmed()
                                    : QStringLiteral("%1(%2)").arg(rawTopic.trimmed(), section.trimmed());
        const QSignalBlocker sb(m_searchEdit);
        m_searchEdit->setText(display);
    }
    if (m_sectionCombo && !section.isEmpty()) {
        const int idx = m_sectionCombo->findData(section.trimmed());
        if (idx >= 0) {
            const QSignalBlocker sb(m_sectionCombo);
            m_sectionCombo->setCurrentIndex(idx);
        }
    }
    performSearch();
}

void ManPageViewerWidget::performSearch() {
    const QString rawQuery = m_searchEdit ? m_searchEdit->text().trimmed() : QString();
    const QString comboSection =
        (m_sectionCombo && m_sectionCombo->currentIndex() >= 0)
            ? m_sectionCombo->currentData().toString()
            : QString();

    QString topic;
    QString section;
    if (!parseTopicAndSection(rawQuery, comboSection, &topic, &section)) return;

    if (!isValidManToken(topic) || (!section.isEmpty() && !isValidManToken(section))) {
        m_lastRawHtml.clear();
        m_lastPlainMan.clear();
        m_lastBuiltInTopic.clear();
        m_lastErrorHeading = tr("Invalid man page query");
        m_lastErrorDetail = tr("Queries must not begin with '-' or contain control characters.");
        renderCurrentDocument(false);
        return;
    }

    stopProcess();
    m_activeTopic = topic;
    m_activeSection = section;

    if (m_docBrowser) {
        const QString label = section.isEmpty() ? topic : QStringLiteral("%1(%2)").arg(topic, section);
        const auto pal = gridlock::core::ThemeManager::activePalette();
        m_docBrowser->setDocumentHtml(
            QStringLiteral("<html><body><div style='color:%1;font-weight:600;'>Loading man page for '%2'...</div></body></html>")
                .arg(pal.accentHex, label.toHtmlEscaped()),
            QString(), QString(), label, {}, false);
    }
    startManProcess(FetchStage::HtmlAttempt);
}

void ManPageViewerWidget::startManProcess(FetchStage stage) {
    if (!m_process) return;
    m_fetchStage = stage;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("MAN_KEEP_FORMATTING"), QStringLiteral("0"));
    env.insert(QStringLiteral("COLUMNS"), QStringLiteral("100"));
    m_process->setProcessEnvironment(env);

    QStringList args;
    if (stage == FetchStage::HtmlAttempt) {
        args << QStringLiteral("-Thtml");
    } else {
        args << QStringLiteral("-P") << QStringLiteral("cat");
    }
    args << QStringLiteral("--");
    if (!m_activeSection.isEmpty()) {
        args << m_activeSection;
    }
    args << m_activeTopic;
    m_process->start(QStringLiteral("man"), args);
}

void ManPageViewerWidget::onProcessFinished(int exitCode, QProcess::ExitStatus exitStatus) {
    const QString stdoutText = QString::fromUtf8(m_process->readAllStandardOutput());
    const QString stderrText = QString::fromUtf8(m_process->readAllStandardError());

    if (m_fetchStage == FetchStage::HtmlAttempt) {
        const bool looksLikeHtml =
            exitStatus == QProcess::NormalExit && exitCode == 0 &&
            !stdoutText.trimmed().isEmpty() &&
            (stdoutText.contains(QStringLiteral("<html"), Qt::CaseInsensitive) ||
             stdoutText.contains(QStringLiteral("<body"), Qt::CaseInsensitive) ||
             stdoutText.contains(QStringLiteral("<p"), Qt::CaseInsensitive));
        if (looksLikeHtml) {
            m_fetchStage = FetchStage::Idle;
            m_lastPlainMan.clear();
            m_lastBuiltInTopic.clear();
            m_lastErrorHeading.clear();
            m_lastErrorDetail.clear();
            m_lastRawHtml = stdoutText;
            renderCurrentDocument(true);
            return;
        }
        // Gracefully fall back to plain-text man when -Thtml / grohtml is unavailable.
        startManProcess(FetchStage::PlainFallback);
        return;
    }

    m_fetchStage = FetchStage::Idle;
    if (exitStatus == QProcess::NormalExit && exitCode == 0 && !stdoutText.trimmed().isEmpty()) {
        m_lastRawHtml.clear();
        m_lastBuiltInTopic.clear();
        m_lastErrorHeading.clear();
        m_lastErrorDetail.clear();
        m_lastPlainMan = stdoutText;
        renderCurrentDocument(true);
        return;
    }

    // Fall back to built-in offline manual card if available.
    syncManThemePalette();
    const QString fallbackHtml =
        gridlock::core::DocsetManager::instance().lookupBuiltInManualHtml(m_activeTopic);
    if (!fallbackHtml.isEmpty()) {
        m_lastRawHtml.clear();
        m_lastPlainMan.clear();
        m_lastErrorHeading.clear();
        m_lastErrorDetail.clear();
        m_lastBuiltInTopic = m_activeTopic;
        renderCurrentDocument(true);
        return;
    }

    m_lastRawHtml.clear();
    m_lastPlainMan.clear();
    m_lastBuiltInTopic.clear();
    m_lastErrorHeading = tr("Man page not found");
    m_lastErrorDetail = stderrText.trimmed().isEmpty()
                            ? tr("No manual entry for '%1'.").arg(m_activeTopic)
                            : stderrText.trimmed();
    renderCurrentDocument(false);
}

void ManPageViewerWidget::renderCurrentDocument(bool recordHistory) {
    if (!m_docBrowser) return;
    const QString title = m_activeSection.isEmpty()
                              ? m_activeTopic
                              : QStringLiteral("%1(%2)").arg(m_activeTopic, m_activeSection);
    if (!m_lastRawHtml.isEmpty()) {
        const QString linked = HtmlDocBrowser::linkifyManCrossRefsHtml(m_lastRawHtml);
        m_docBrowser->setDocumentHtml(linked, QString(), QString(), title, {}, recordHistory);
    } else if (!m_lastPlainMan.isEmpty()) {
        const QString html = HtmlDocBrowser::formatPlainManToHtml(m_lastPlainMan, title);
        m_docBrowser->setDocumentHtml(html, QString(), QString(), title, {}, recordHistory);
    } else if (!m_lastBuiltInTopic.isEmpty()) {
        syncManThemePalette();
        const QString html =
            gridlock::core::DocsetManager::instance().lookupBuiltInManualHtml(m_lastBuiltInTopic);
        m_docBrowser->setDocumentHtml(html, QString(), QString(), m_lastBuiltInTopic, {}, recordHistory);
    } else if (!m_lastErrorHeading.isEmpty()) {
        m_docBrowser->setErrorState(m_lastErrorHeading, m_lastErrorDetail);
    }
}

}  // namespace gridlock::ui
