/**
 * @file ManPageViewerWidget.cpp
 * @brief Native QTextBrowser Unix man page and tldr command-examples viewer with
 *        man -Thtml, plain-text fallback, local tldr cache + async CLI fallback,
 *        section/platform selectors, clickable cross-references, and example copy.
 */

#include "ReferenceManualWidget.hpp"

#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/DocsetManager.hpp"
#include "../../core/managers/ThemeManager.hpp"

#include <QApplication>
#include <QClipboard>
#include <QPointer>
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

core::docs::TldrThemeColors activeTldrThemeColors() {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    core::docs::TldrThemeColors c;
    c.canvasHex = pal.canvasHex;
    c.surfaceHex = pal.surfaceHex;
    c.altRowHex = pal.altRowHex;
    c.borderHex = pal.borderHex;
    c.textHex = pal.textHex;
    c.mutedTextHex = pal.mutedTextHex;
    c.accentHex = pal.accentHex;
    c.warningHex = pal.warningHex;
    c.successHex = pal.successHex;
    c.uiFontCss = gridlock::core::ThemeManager::uiFontCssStack();
    c.codeFontCss = gridlock::core::ThemeManager::codeFontCssStack();
    c.isDark = pal.isDark;
    return c;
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

    m_manSourceBtn = new QPushButton(tr("man"), this);
    m_manSourceBtn->setObjectName(QStringLiteral("manSourceModeBtn"));
    m_manSourceBtn->setAccessibleName(tr("Show system man page"));
    m_manSourceBtn->setToolTip(tr("Query traditional system man pages"));
    m_manSourceBtn->setCheckable(true);

    m_tldrSourceBtn = new QPushButton(tr("tldr"), this);
    m_tldrSourceBtn->setObjectName(QStringLiteral("tldrSourceModeBtn"));
    m_tldrSourceBtn->setAccessibleName(tr("Show tldr command examples"));
    m_tldrSourceBtn->setToolTip(tr("Query concise tldr command examples"));
    m_tldrSourceBtn->setCheckable(true);

    m_sectionCombo = new QComboBox(this);
    m_sectionCombo->setObjectName(QStringLiteral("manPageSectionCombo"));
    m_sectionCombo->setAccessibleName(tr("Man page section filter"));
    m_sectionCombo->setToolTip(tr("Filter man page lookup by section"));
    m_sectionCombo->addItem(tr("All Sections"), QString());
    m_sectionCombo->addItem(QStringLiteral("1 - Commands"), QStringLiteral("1"));
    m_sectionCombo->addItem(QStringLiteral("2 - Syscalls"), QStringLiteral("2"));
    m_sectionCombo->addItem(QStringLiteral("3 - Library"), QStringLiteral("3"));
    m_sectionCombo->addItem(QStringLiteral("3p - POSIX"), QStringLiteral("3p"));
    m_sectionCombo->addItem(QStringLiteral("5 - Formats"), QStringLiteral("5"));
    m_sectionCombo->addItem(QStringLiteral("7 - Overview"), QStringLiteral("7"));
    m_sectionCombo->addItem(QStringLiteral("8 - Admin"), QStringLiteral("8"));

    m_platformCombo = new QComboBox(this);
    m_platformCombo->setObjectName(QStringLiteral("tldrPlatformCombo"));
    m_platformCombo->setAccessibleName(tr("tldr platform filter"));
    m_platformCombo->setToolTip(tr("Select platform for tldr command examples (Auto checks host OS then common)"));
    m_platformCombo->addItem(tr("Auto (%1)").arg(core::docs::TldrProvider::hostPlatform()),
                             QStringLiteral("auto"));
    for (const QString& plat : core::docs::TldrProvider::supportedPlatforms()) {
        if (plat == QLatin1String("auto")) continue;
        m_platformCombo->addItem(plat, plat);
    }

    m_searchEdit = new QLineEdit(this);
    m_searchEdit->setObjectName(QStringLiteral("manPageSearchEdit"));
    m_searchEdit->setAccessibleName(tr("Command or manual topic search"));
    m_searchEdit->setToolTip(tr("Enter a command, function, or topic(section) and press Enter"));
    m_searchEdit->setClearButtonEnabled(true);

    m_searchBtn = new QPushButton(tr("Search"), this);
    m_searchBtn->setObjectName(QStringLiteral("manPageSearchBtn"));
    m_searchBtn->setAccessibleName(tr("Search command documentation"));
    m_searchBtn->setToolTip(tr("Look up the entered command or manual page (Enter)"));

    m_docBrowser = new HtmlDocBrowser(this);
    m_textBrowser = m_docBrowser->browser();
    if (m_textBrowser) {
        m_textBrowser->setObjectName(QStringLiteral("manPageTextBrowser"));
    }
    mainLayout->addWidget(m_docBrowser, 1);

    const auto initialProv = core::ConfigManager::instance().docsManualProvider();
    m_activeSource = (initialProv == core::docs::DocsManualProvider::Man)
                         ? SourceKind::Man
                         : SourceKind::Tldr;
    m_manSourceBtn->setChecked(m_activeSource == SourceKind::Man);
    m_tldrSourceBtn->setChecked(m_activeSource == SourceKind::Tldr);
    updateSearchPlaceholder();

    m_lastBuiltInTopic = QStringLiteral("MPI_Init");
    reloadStyle();

    connect(m_manSourceBtn, &QPushButton::clicked, this, [this]() {
        setActiveSource(SourceKind::Man, /*reQueryIfNonEmpty=*/true);
    });
    connect(m_tldrSourceBtn, &QPushButton::clicked, this, [this]() {
        setActiveSource(SourceKind::Tldr, /*reQueryIfNonEmpty=*/true);
    });
    core::ConfigManager::instance().registerDocsManualProviderListener(
        this, [this](core::docs::DocsManualProvider prov) {
            setActiveSource(prov == core::docs::DocsManualProvider::Man
                                ? SourceKind::Man
                                : SourceKind::Tldr,
                            /*reQueryIfNonEmpty=*/false);
        });

    connect(m_docBrowser, &HtmlDocBrowser::manCrossRefRequested, this,
            [this](const QString& topic, const QString& section) {
                lookupManPage(topic, section);
            });
    connect(m_docBrowser, &HtmlDocBrowser::tldrOpenManRequested, this,
            [this](const QString& command) {
                lookupManPage(command, QString());
            });
    connect(m_docBrowser, &HtmlDocBrowser::tldrCopyRequested, this,
            [this](int exampleIndex) {
                if (exampleIndex < 0 || exampleIndex >= m_lastTldrPage.examples.size()) return;
                const QString cmd = m_lastTldrPage.examples.at(exampleIndex).commandPlain;
                if (QClipboard* cb = QApplication::clipboard()) {
                    cb->setText(cmd);
                }
                if (m_docBrowser) {
                    m_docBrowser->showStatusMessage(tr("Copied: %1").arg(cmd));
                }
                emit exampleCommandCopied(cmd);
            });

    connect(m_searchEdit, &QLineEdit::returnPressed, this, &ManPageViewerWidget::performSearch);
    connect(m_searchBtn, &QPushButton::clicked, this, &ManPageViewerWidget::performSearch);
    connect(m_sectionCombo, QOverload<int>::of(&QComboBox::activated), this, [this](int) {
        if (m_activeSource == SourceKind::Man && m_searchEdit && !m_searchEdit->text().trimmed().isEmpty()) {
            performSearch();
        }
    });
    connect(m_platformCombo, QOverload<int>::of(&QComboBox::activated), this, [this](int) {
        if (m_activeSource == SourceKind::Tldr && m_searchEdit && !m_searchEdit->text().trimmed().isEmpty()) {
            performSearch();
        }
    });
    connect(m_process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            &ManPageViewerWidget::onProcessFinished);
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
        if (err != QProcess::FailedToStart) return;
        handleManProcessOutput(m_fetchStage, /*started=*/false, -1, QProcess::CrashExit,
                               QString(), QString(), m_process->errorString());
    });
}

ManPageViewerWidget::~ManPageViewerWidget() {
    stopProcess();
}

void ManPageViewerWidget::setActiveSource(SourceKind source, bool reQueryIfNonEmpty) {
    const bool changed = (m_activeSource != source);
    m_activeSource = source;
    if (m_manSourceBtn) {
        const QSignalBlocker sb(m_manSourceBtn);
        m_manSourceBtn->setChecked(source == SourceKind::Man);
    }
    if (m_tldrSourceBtn) {
        const QSignalBlocker sb(m_tldrSourceBtn);
        m_tldrSourceBtn->setChecked(source == SourceKind::Tldr);
    }
    updateSearchPlaceholder();
    if (changed) emit sourceModeChanged(source);
    if (reQueryIfNonEmpty && m_searchEdit && !m_searchEdit->text().trimmed().isEmpty()) {
        performSearch();
    }
}

void ManPageViewerWidget::updateSearchPlaceholder() {
    if (!m_searchEdit) return;
    if (m_activeSource == SourceKind::Tldr) {
        m_searchEdit->setPlaceholderText(tr("Search tldr examples (e.g., tar, git commit, rsync)..."));
    } else {
        m_searchEdit->setPlaceholderText(tr("Search Man Pages (e.g., printf(3), MPI_Init, 2 open)..."));
    }
}

void ManPageViewerWidget::stopProcess() {
    ++m_lookupSeq;
    m_fetchStage = FetchStage::Idle;
    if (m_activeAsyncHandle) {
        m_activeAsyncHandle->cancel();
        m_activeAsyncHandle.reset();
    }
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

    static const QRegularExpression kParenRx(
        QStringLiteral("^([A-Za-z_][A-Za-z0-9_.+-]*)\\(([1-9][A-Za-z]{0,2})\\)$"));
    if (const auto m = kParenRx.match(trimmed); m.hasMatch()) {
        if (outTopic) *outTopic = m.captured(1);
        if (outSection) *outSection = m.captured(2);
        return true;
    }

    static const QRegularExpression kSpaceSectionRx(
        QStringLiteral("^([1-9][A-Za-z]{0,2})\\s+([A-Za-z0-9_.+-]+)$"));
    if (const auto m = kSpaceSectionRx.match(trimmed); m.hasMatch()) {
        if (outSection) *outSection = m.captured(1);
        if (outTopic) *outTopic = m.captured(2);
        return true;
    }

    if (outTopic) *outTopic = trimmed;
    if (outSection) *outSection = selectedSection.trimmed();
    return true;
}

void ManPageViewerWidget::lookupCommand(const QString& rawQuery, const QString& section) {
    const auto prov = core::ConfigManager::instance().docsManualProvider();
    if (prov == core::docs::DocsManualProvider::Man) {
        lookupManPage(rawQuery, section);
    } else {
        lookupTldrPage(rawQuery, QString());
    }
}

void ManPageViewerWidget::lookupManPage(const QString& rawTopic, const QString& section) {
    setActiveSource(SourceKind::Man, /*reQueryIfNonEmpty=*/false);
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

void ManPageViewerWidget::lookupTldrPage(const QString& rawCommand, const QString& platform) {
    setActiveSource(SourceKind::Tldr, /*reQueryIfNonEmpty=*/false);
    if (m_searchEdit) {
        const QSignalBlocker sb(m_searchEdit);
        m_searchEdit->setText(rawCommand.trimmed());
    }
    if (m_platformCombo && !platform.trimmed().isEmpty()) {
        const int idx = m_platformCombo->findData(core::docs::TldrProvider::normalizePlatform(platform));
        if (idx >= 0) {
            const QSignalBlocker sb(m_platformCombo);
            m_platformCombo->setCurrentIndex(idx);
        }
    }
    performSearch();
}

void ManPageViewerWidget::performSearch() {
    const QString rawQuery = m_searchEdit ? m_searchEdit->text().trimmed() : QString();
    if (rawQuery.isEmpty()) return;

    if (m_activeSource == SourceKind::Tldr) {
        const QString plat = (m_platformCombo && m_platformCombo->currentIndex() >= 0)
                                 ? m_platformCombo->currentData().toString()
                                 : QStringLiteral("auto");
        startTldrLookupInternal(rawQuery, plat);
        return;
    }

    const QString comboSection =
        (m_sectionCombo && m_sectionCombo->currentIndex() >= 0)
            ? m_sectionCombo->currentData().toString()
            : QString();

    QString topic;
    QString section;
    if (!parseTopicAndSection(rawQuery, comboSection, &topic, &section)) return;
    startManLookupInternal(topic, section, /*keepFallbackNotice=*/false);
}

void ManPageViewerWidget::startTldrLookupInternal(const QString& rawQuery,
                                                  const QString& platformOverride) {
    stopProcess();
    const quint64 seq = m_lookupSeq;

    core::docs::TldrLookupOptions opts;
    opts.platform = platformOverride.trimmed().isEmpty()
                        ? QStringLiteral("auto")
                        : core::docs::TldrProvider::normalizePlatform(platformOverride);
    opts.customCacheDir = core::ConfigManager::instance().tldrCacheDirectory();
    opts.customExecutable = core::ConfigManager::instance().tldrExecutablePath();
    opts.skipStandardCacheDirs = m_skipStandardTldrCaches;

    const auto providerPref = core::ConfigManager::instance().docsManualProvider();
    const bool allowManFallback = (providerPref != core::docs::DocsManualProvider::TldrOnly);

    if (m_docBrowser) {
        const auto pal = gridlock::core::ThemeManager::activePalette();
        m_docBrowser->setDocumentHtml(
            QStringLiteral("<html><body><div style='color:%1;font-weight:600;'>Loading tldr examples for '%2'...</div></body></html>")
                .arg(pal.accentHex, rawQuery.toHtmlEscaped()),
            QString(), QString(), rawQuery, {}, false);
    }

    const QPointer<ManPageViewerWidget> guard(this);
    auto settled = std::make_shared<bool>(false);
    auto handle = core::docs::TldrProvider::lookupAsync(
        rawQuery, opts, m_processRunner,
        [guard, seq, allowManFallback, settled](core::docs::TldrLookupResult res) {
            *settled = true;
            if (!guard || seq != guard->m_lookupSeq) return;
            guard->m_activeAsyncHandle.reset();

            if (res.invalidQuery) {
                guard->m_lastRawHtml.clear();
                guard->m_lastPlainMan.clear();
                guard->m_lastBuiltInTopic.clear();
                guard->m_lastTldrPage = {};
                guard->m_lastTldrNotFoundCmd.clear();
                guard->m_lastTldrNotFoundDetail.clear();
                guard->m_lastFallbackNotice.clear();
                guard->m_lastErrorHeading = tr("Invalid command query");
                guard->m_lastErrorDetail = res.errorMessage;
                guard->renderCurrentDocument(false);
                return;
            }

            if (res.found && res.page.isValid()) {
                guard->m_activeTopic = res.normalizedCommand;
                guard->m_activeSection.clear();
                guard->m_lastRawHtml.clear();
                guard->m_lastPlainMan.clear();
                guard->m_lastBuiltInTopic.clear();
                guard->m_lastErrorHeading.clear();
                guard->m_lastErrorDetail.clear();
                guard->m_lastTldrNotFoundCmd.clear();
                guard->m_lastTldrNotFoundDetail.clear();
                guard->m_lastFallbackNotice.clear();
                guard->m_lastTldrPage = std::move(res.page);
                guard->renderCurrentDocument(true);
                return;
            }

            if (allowManFallback) {
                guard->m_lastTldrPage = {};
                guard->m_lastTldrNotFoundCmd.clear();
                guard->m_lastTldrNotFoundDetail.clear();
                guard->m_lastFallbackNotice =
                    tr("No tldr page for '%1'; showing man page instead.").arg(res.normalizedCommand);
                const QString manTopic =
                    res.normalizedCommand.contains(QLatin1Char(' '))
                        ? QString(res.normalizedCommand).replace(QLatin1Char(' '), QLatin1Char('-'))
                        : res.normalizedCommand;
                guard->startManLookupInternal(manTopic, QString(), /*keepFallbackNotice=*/true);
                return;
            }

            guard->m_activeTopic = res.normalizedCommand;
            guard->m_activeSection.clear();
            guard->m_lastRawHtml.clear();
            guard->m_lastPlainMan.clear();
            guard->m_lastBuiltInTopic.clear();
            guard->m_lastErrorHeading.clear();
            guard->m_lastErrorDetail.clear();
            guard->m_lastFallbackNotice.clear();
            guard->m_lastTldrPage = {};
            guard->m_lastTldrNotFoundCmd = res.normalizedCommand;
            guard->m_lastTldrNotFoundDetail = res.errorMessage;
            guard->renderCurrentDocument(false);
        });
    if (!*settled && m_lookupSeq == seq) {
        m_activeAsyncHandle = std::move(handle);
    }
}

void ManPageViewerWidget::startManLookupInternal(const QString& topic,
                                                 const QString& section,
                                                 bool keepFallbackNotice) {
    if (!isValidManToken(topic) || (!section.isEmpty() && !isValidManToken(section))) {
        m_lastRawHtml.clear();
        m_lastPlainMan.clear();
        m_lastBuiltInTopic.clear();
        m_lastTldrPage = {};
        m_lastTldrNotFoundCmd.clear();
        m_lastTldrNotFoundDetail.clear();
        m_lastFallbackNotice.clear();
        m_lastErrorHeading = tr("Invalid man page query");
        m_lastErrorDetail = tr("Queries must not begin with '-' or contain control characters.");
        renderCurrentDocument(false);
        return;
    }

    stopProcess();
    m_activeTopic = topic;
    m_activeSection = section;
    if (!keepFallbackNotice) m_lastFallbackNotice.clear();
    m_lastTldrPage = {};
    m_lastTldrNotFoundCmd.clear();
    m_lastTldrNotFoundDetail.clear();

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
    m_fetchStage = stage;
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

    if (m_processRunner) {
        core::process::ProcessRequest req;
        req.program = QStringLiteral("man");
        req.args = args;
        req.extraEnv.insert(QStringLiteral("MAN_KEEP_FORMATTING"), QStringLiteral("0"));
        req.extraEnv.insert(QStringLiteral("COLUMNS"), QStringLiteral("100"));
        req.trustPolicy = core::process::ProcessTrustPolicy::SystemToolReadOnly;
        req.localePolicy = core::process::ProcessLocalePolicy::MachineParseUtf8;
        req.timeoutMs = 8000;
        const quint64 seq = m_lookupSeq;
        const QPointer<ManPageViewerWidget> guard(this);
        auto settled = std::make_shared<bool>(false);
        auto handle = m_processRunner->runAsync(
            req, [guard, seq, stage, settled](core::process::ProcessResult res) {
                *settled = true;
                if (!guard || seq != guard->m_lookupSeq) return;
                guard->m_activeAsyncHandle.reset();
                guard->handleManProcessOutput(stage, res.started, res.exitCode, res.exitStatus,
                                              QString::fromUtf8(res.stdoutBytes),
                                              QString::fromUtf8(res.stderrBytes),
                                              res.errorString);
            });
        if (!*settled && m_lookupSeq == seq) {
            m_activeAsyncHandle = std::move(handle);
        }
        return;
    }

    if (!m_process) return;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("MAN_KEEP_FORMATTING"), QStringLiteral("0"));
    env.insert(QStringLiteral("COLUMNS"), QStringLiteral("100"));
    m_process->setProcessEnvironment(env);
    m_process->start(QStringLiteral("man"), args);
}

void ManPageViewerWidget::onProcessFinished(int exitCode, QProcess::ExitStatus exitStatus) {
    const QString stdoutText = QString::fromUtf8(m_process->readAllStandardOutput());
    const QString stderrText = QString::fromUtf8(m_process->readAllStandardError());
    handleManProcessOutput(m_fetchStage, /*started=*/true, exitCode, exitStatus,
                           stdoutText, stderrText, m_process->errorString());
}

void ManPageViewerWidget::handleManProcessOutput(FetchStage stage,
                                                 bool started,
                                                 int exitCode,
                                                 QProcess::ExitStatus exitStatus,
                                                 const QString& stdoutText,
                                                 const QString& stderrText,
                                                 const QString& errorString) {
    if (!started) {
        m_fetchStage = FetchStage::Idle;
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
        m_lastErrorDetail = errorString;
        renderCurrentDocument(false);
        return;
    }

    if (stage == FetchStage::HtmlAttempt) {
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
    const auto colors = activeTldrThemeColors();
    const QString title = m_activeSection.isEmpty()
                              ? m_activeTopic
                              : QStringLiteral("%1(%2)").arg(m_activeTopic, m_activeSection);

    if (m_lastTldrPage.isValid()) {
        const QString html = core::docs::TldrProvider::renderTldrPageHtml(
            m_lastTldrPage, colors, /*showOpenManLink=*/true);
        m_docBrowser->setDocumentHtml(html, QString(), QString(),
                                      m_lastTldrPage.title, {}, recordHistory);
        return;
    }
    if (!m_lastTldrNotFoundCmd.isEmpty()) {
        const QString html = core::docs::TldrProvider::renderTldrNotFoundHtml(
            m_lastTldrNotFoundCmd, m_lastTldrNotFoundDetail, colors, /*showOpenManLink=*/true);
        m_docBrowser->setDocumentHtml(html, QString(), QString(),
                                      m_lastTldrNotFoundCmd, {}, false);
        return;
    }

    if (!m_lastRawHtml.isEmpty()) {
        QString linked = HtmlDocBrowser::linkifyManCrossRefsHtml(m_lastRawHtml);
        if (!m_lastFallbackNotice.isEmpty()) {
            linked = core::docs::TldrProvider::prependFallbackNoticeHtml(
                linked, m_lastFallbackNotice, colors);
        }
        m_docBrowser->setDocumentHtml(linked, QString(), QString(), title, {}, recordHistory);
    } else if (!m_lastPlainMan.isEmpty()) {
        QString html = HtmlDocBrowser::formatPlainManToHtml(m_lastPlainMan, title);
        if (!m_lastFallbackNotice.isEmpty()) {
            html = core::docs::TldrProvider::prependFallbackNoticeHtml(
                html, m_lastFallbackNotice, colors);
        }
        m_docBrowser->setDocumentHtml(html, QString(), QString(), title, {}, recordHistory);
    } else if (!m_lastBuiltInTopic.isEmpty()) {
        syncManThemePalette();
        QString html =
            gridlock::core::DocsetManager::instance().lookupBuiltInManualHtml(m_lastBuiltInTopic);
        if (!m_lastFallbackNotice.isEmpty()) {
            html = core::docs::TldrProvider::prependFallbackNoticeHtml(
                html, m_lastFallbackNotice, colors);
        }
        m_docBrowser->setDocumentHtml(html, QString(), QString(), m_lastBuiltInTopic, {}, recordHistory);
    } else if (!m_lastErrorHeading.isEmpty()) {
        m_docBrowser->setErrorState(m_lastErrorHeading, m_lastErrorDetail);
    }
}

}  // namespace gridlock::ui
