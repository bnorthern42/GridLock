/**
 * @file HpcConsoleWidget.cpp
 * @brief Construction, host package-manager discovery, and local/repository query execution for HpcConsoleWidget.
 *
 * Implements the upgraded multi-backend Package Manager workstation UI, host
 * executable discovery (`spack`, `pacman`, `dnf`, `apt`, `zypper`, `rpm`, `dpkg-query`, `eb`),
 * cached local package queries, and synchronous/asynchronous two-stage repository searches.
 */

#include "HpcConsoleWidget.hpp"

#include <algorithm>

#include <QAbstractItemView>
#include <QColor>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QProcess>
#include <QSizePolicy>
#include <QStandardPaths>
#include <QVBoxLayout>

#include "../../../core/managers/ThemeManager.hpp"

namespace gridlock::ui {

namespace {

bool isSafePackageSearchQuery(const QString& q) {
    if (q.isEmpty() || q.startsWith(QLatin1Char('-'))) return false;
    for (const QChar ch : q) {
        if (ch.unicode() < 0x20 || ch.unicode() == 0x7f) return false;
    }
    return true;
}

void resolveLocalQueryCommand(const QString& backend, const QString& q,
                              QString* outProg, QString* outParseTag, QStringList* outArgs) {
    const QString pm = backend.trimmed().toLower();
    *outParseTag = pm;
    if ((pm == QLatin1String("dnf") || pm == QLatin1String("rpm") || pm == QLatin1String("zypper")) &&
        !QStandardPaths::findExecutable(QStringLiteral("rpm")).isEmpty()) {
        *outProg = QStringLiteral("rpm");
        *outParseTag = QStringLiteral("rpm");
        *outArgs = {QStringLiteral("-qa"), QStringLiteral("--nosignature"), QStringLiteral("--nodigest"),
                    QStringLiteral("--qf"),
                    QStringLiteral("%{NAME}|%{VERSION}-%{RELEASE}|%{ARCH}|installed|Installed|%{SUMMARY}\n")};
    } else if ((pm == QLatin1String("apt") || pm == QLatin1String("dpkg")) &&
               !QStandardPaths::findExecutable(QStringLiteral("dpkg-query")).isEmpty()) {
        *outProg = QStringLiteral("dpkg-query");
        *outParseTag = QStringLiteral("dpkg");
        *outArgs = {QStringLiteral("-W"),
                    QStringLiteral("-f=${Package}|${Version}|${Architecture}|installed|Installed|${binary:Summary}\n")};
    } else if (pm == QLatin1String("pacman") && !QStandardPaths::findExecutable(QStringLiteral("pacman")).isEmpty()) {
        if (!q.isEmpty() && !isSafePackageSearchQuery(q)) return;
        *outProg = QStringLiteral("pacman");
        *outParseTag = QStringLiteral("pacman");
        *outArgs = q.isEmpty() ? QStringList{QStringLiteral("-Qs")}
                               : QStringList{QStringLiteral("-Qs"), QStringLiteral("--"), q};
    }
}

void resolveRepoSearchCommand(const QString& pm, const QString& q, QString* outProg, QStringList* outArgs) {
    if (!isSafePackageSearchQuery(q)) return;
    if (pm == QLatin1String("dnf") && !QStandardPaths::findExecutable(QStringLiteral("dnf")).isEmpty()) {
        *outProg = QStringLiteral("dnf"); *outArgs = {QStringLiteral("-C"), QStringLiteral("--quiet"), QStringLiteral("search"), QStringLiteral("--"), q};
    } else if (pm == QLatin1String("pacman") && !QStandardPaths::findExecutable(QStringLiteral("pacman")).isEmpty()) {
        *outProg = QStringLiteral("pacman"); *outArgs = {QStringLiteral("-Ss"), QStringLiteral("--"), q};
    } else if (pm == QLatin1String("apt") && !QStandardPaths::findExecutable(QStringLiteral("apt-cache")).isEmpty()) {
        *outProg = QStringLiteral("apt-cache"); *outArgs = {QStringLiteral("search"), QStringLiteral("--"), q};
    } else if (pm == QLatin1String("zypper") && !QStandardPaths::findExecutable(QStringLiteral("zypper")).isEmpty()) {
        *outProg = QStringLiteral("zypper"); *outArgs = {QStringLiteral("--non-interactive"), QStringLiteral("se"), QStringLiteral("-s"), QStringLiteral("--"), q};
    } else if (pm == QLatin1String("spack") && !QStandardPaths::findExecutable(QStringLiteral("spack")).isEmpty()) {
        *outProg = QStringLiteral("spack"); *outArgs = {QStringLiteral("list"), QStringLiteral("-d"), QStringLiteral("--"), q};
    }
}

QVector<PackageRecord> filterLocalRecords(const QVector<PackageRecord>& allLocal,
                                          const QString& prog, const QStringList& args,
                                          const QString& q, QString* outRawLog) {
    QVector<PackageRecord> matched;
    QString rawBuilder = QStringLiteral("$ %1 %2\n").arg(prog, args.join(QLatin1Char(' ')));
    for (const auto& rec : allLocal) {
        if (!q.isEmpty() && !rec.name.contains(q, Qt::CaseInsensitive) &&
            !rec.description.contains(q, Qt::CaseInsensitive)) {
            continue;
        }
        matched.append(rec);
        rawBuilder += QStringLiteral("%1|%2|%3|%4|%5|%6\n")
                          .arg(rec.name, rec.version, rec.arch, rec.repository, rec.status, rec.description);
        if (q.isEmpty() && matched.size() >= 12) break;
    }
    if (outRawLog) *outRawLog = rawBuilder;
    return matched;
}

}  // namespace

/** @brief Constructs the multi-backend Package Manager workstation widget. */
HpcConsoleWidget::HpcConsoleWidget(gridlock::core::HpcBackend* backend, QWidget* parent)
    : SpackManager(backend, parent) {
    const QStringList availableBackends = detectAvailablePackageManagers();
    m_detectedBackend = availableBackends.isEmpty() ? QStringLiteral("rpm") : availableBackends.first();

    m_searchEdit = findChild<QLineEdit*>();
    m_outputArea = findChild<QPlainTextEdit*>();
    for (QPushButton* b : findChildren<QPushButton*>()) {
        if (b->text().contains(QStringLiteral("Refresh"), Qt::CaseInsensitive)) m_refreshBtn = b;
        else if (b->text().contains(QStringLiteral("Clear"), Qt::CaseInsensitive)) m_clearBtn = b;
    }
    m_countLabel = findChild<QLabel*>(QStringLiteral("status"));

    auto* rootVBox = qobject_cast<QVBoxLayout*>(layout());
    QHBoxLayout* topBar = (rootVBox && rootVBox->count() > 0 && rootVBox->itemAt(0)->layout())
                              ? qobject_cast<QHBoxLayout*>(rootVBox->itemAt(0)->layout())
                              : nullptr;

    m_backendCombo = new QComboBox(this);
    m_backendCombo->setObjectName(QStringLiteral("packageBackendCombo"));
    m_backendCombo->setMinimumWidth(120);
    m_backendCombo->addItem(QStringLiteral("Auto (%1)").arg(m_detectedBackend), QStringLiteral("auto"));
    for (const QString& pm : {QStringLiteral("spack"), QStringLiteral("pacman"), QStringLiteral("dnf"),
                              QStringLiteral("apt"), QStringLiteral("zypper"), QStringLiteral("rpm")}) {
        m_backendCombo->addItem(pm, pm);
    }
    m_backendCombo->setToolTip(tr("Select active HPC or system package manager backend."));

    m_statusFilterCombo = new QComboBox(this);
    m_statusFilterCombo->setObjectName(QStringLiteral("packageStatusFilterCombo"));
    m_statusFilterCombo->setMinimumWidth(136);
    m_statusFilterCombo->setToolTip(tr("Filter package catalog by installation status."));
    m_statusFilterCombo->addItem(tr("All Packages"));
    m_statusFilterCombo->addItem(tr("Installed Only"));
    m_statusFilterCombo->addItem(tr("Available Only"));

    connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeModeChanged,
            this, [this](bool) { reloadStyle(); });

    if (m_searchEdit) {
        m_searchEdit->disconnect(this);
        m_searchEdit->setObjectName(QStringLiteral("packageSearchInput"));
        m_searchEdit->setMinimumWidth(140);
        m_searchEdit->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        m_searchEdit->setPlaceholderText(tr("Search HPC & system packages (e.g. openmpi, gdb, hypre, fftw, cmake)..."));
        m_searchEdit->setToolTip(tr("Enter a package name or keyword and press Enter or click Search"));
    }

    m_searchSubmitBtn = new QPushButton(tr("Search"), this);
    m_searchSubmitBtn->setObjectName(QStringLiteral("packageSearchSubmitBtn"));
    m_searchSubmitBtn->setToolTip(tr("Execute package search (Enter)"));

    auto makeModeBtn = [&](const QString& text, const QString& objName, const QString& tip,
                           PackageViewMode mode, bool checked) {
        auto* btn = new QPushButton(text, this);
        btn->setObjectName(objName);
        btn->setToolTip(tip);
        btn->setCheckable(true);
        btn->setChecked(checked);
        connect(btn, &QPushButton::clicked, this, [this, mode]() { setViewMode(mode); });
        return btn;
    };
    m_tableModeBtn = makeModeBtn(tr("Table"), QStringLiteral("pmTableViewBtn"),
                                 tr("Display structured package columns"), PackageViewMode::Table, true);
    m_listModeBtn = makeModeBtn(tr("List"), QStringLiteral("pmListViewBtn"),
                                tr("Display formatted HTML package cards"), PackageViewMode::List, false);
    m_rawModeBtn = makeModeBtn(tr("Raw"), QStringLiteral("pmRawViewBtn"),
                               tr("Display raw package manager CLI output"), PackageViewMode::Raw, false);

    if (m_refreshBtn) {
        m_refreshBtn->disconnect(this);
        m_refreshBtn->setEnabled(true);
        m_refreshBtn->setText(tr("Refresh"));
        m_refreshBtn->setMinimumWidth(0);
        m_refreshBtn->setToolTip(tr("Re-query packages from the active package manager"));
    }
    if (m_clearBtn) {
        m_clearBtn->disconnect(this);
        m_clearBtn->setMinimumWidth(0);
        m_clearBtn->setToolTip(tr("Cancel any active search and clear package results"));
    }

    // Two-row responsive toolbar: Row 1 = Search + Actions; Row 2 = Backend + Filter + View Mode + Count.
    if (topBar && rootVBox) {
        if (m_searchEdit) topBar->removeWidget(m_searchEdit);
        if (m_refreshBtn) topBar->removeWidget(m_refreshBtn);
        if (m_clearBtn) topBar->removeWidget(m_clearBtn);
        if (m_countLabel) topBar->removeWidget(m_countLabel);
        QLayoutItem* oldItem = rootVBox->takeAt(0);
        delete oldItem;

        m_toolbarRow1 = new QWidget(this);
        m_toolbarRow1->setObjectName(QStringLiteral("hpcToolbarRow1"));
        auto* row1Layout = new QHBoxLayout(m_toolbarRow1);
        row1Layout->setContentsMargins(0, 0, 0, 0);
        row1Layout->setSpacing(6);
        if (m_searchEdit) {
            m_searchEdit->setParent(m_toolbarRow1);
            row1Layout->addWidget(m_searchEdit, 1);
        }
        m_searchSubmitBtn->setParent(m_toolbarRow1);
        row1Layout->addWidget(m_searchSubmitBtn);
        if (m_refreshBtn) {
            m_refreshBtn->setParent(m_toolbarRow1);
            row1Layout->addWidget(m_refreshBtn);
        }
        if (m_clearBtn) {
            m_clearBtn->setParent(m_toolbarRow1);
            row1Layout->addWidget(m_clearBtn);
        }

        m_toolbarRow2 = new QWidget(this);
        m_toolbarRow2->setObjectName(QStringLiteral("hpcToolbarRow2"));
        auto* row2Layout = new QHBoxLayout(m_toolbarRow2);
        row2Layout->setContentsMargins(0, 0, 0, 0);
        row2Layout->setSpacing(6);
        auto* backendLbl = new QLabel(tr("Backend:"), m_toolbarRow2);
        m_backendCombo->setParent(m_toolbarRow2);
        m_statusFilterCombo->setParent(m_toolbarRow2);
        m_tableModeBtn->setParent(m_toolbarRow2);
        m_listModeBtn->setParent(m_toolbarRow2);
        m_rawModeBtn->setParent(m_toolbarRow2);
        row2Layout->addWidget(backendLbl);
        row2Layout->addWidget(m_backendCombo);
        row2Layout->addWidget(m_statusFilterCombo);
        row2Layout->addStretch(1);
        row2Layout->addWidget(m_tableModeBtn);
        row2Layout->addWidget(m_listModeBtn);
        row2Layout->addWidget(m_rawModeBtn);
        if (m_countLabel) {
            m_countLabel->setParent(m_toolbarRow2);
            row2Layout->addWidget(m_countLabel);
        }

        rootVBox->insertWidget(0, m_toolbarRow1);
        rootVBox->insertWidget(1, m_toolbarRow2);
    }

    m_viewStack = new QStackedWidget(this);
    m_viewStack->setObjectName(QStringLiteral("packageManagerViewStack"));
    m_viewStack->setContentsMargins(0, 0, 0, 0);

    m_packageTable = new QTableWidget(0, 6, m_viewStack);
    m_packageTable->setObjectName(QStringLiteral("packageManagerTable"));
    m_packageTable->setFrameShape(QFrame::NoFrame);
    m_packageTable->setAlternatingRowColors(true);
    m_packageTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_packageTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_packageTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_packageTable->verticalHeader()->setVisible(false);
    m_packageTable->setHorizontalHeaderLabels(
        {tr("STATUS"), tr("PACKAGE"), tr("VERSION"), tr("ARCH"), tr("REPO / PM"), tr("SUMMARY / DESCRIPTION")});
    if (QHeaderView* hdr = m_packageTable->horizontalHeader()) {
        hdr->setVisible(true); hdr->setMinimumSectionSize(48); hdr->setStretchLastSection(true);
        m_packageTable->setColumnWidth(0, 108); m_packageTable->setColumnWidth(1, 155);
        m_packageTable->setColumnWidth(2, 110); m_packageTable->setColumnWidth(3, 82); m_packageTable->setColumnWidth(4, 96);
    }
    m_viewStack->addWidget(m_packageTable);

    m_listBrowser = new QTextBrowser(m_viewStack);
    m_listBrowser->setObjectName(QStringLiteral("packageManagerListBrowser"));
    m_listBrowser->setFrameShape(QFrame::NoFrame);
    m_listBrowser->setOpenExternalLinks(false);
    m_viewStack->addWidget(m_listBrowser);

    if (!m_outputArea) { m_outputArea = new QPlainTextEdit(m_viewStack); m_outputArea->setReadOnly(true); }
    m_outputArea->setFrameShape(QFrame::NoFrame);
    m_viewStack->addWidget(m_outputArea);

    if (rootVBox) rootVBox->addWidget(m_viewStack, 1);

    m_localSearchProcess = new QProcess(this);
    m_searchProcess = new QProcess(this);

    if (m_searchEdit) {
        connect(m_searchEdit, &QLineEdit::returnPressed, this, [this]() {
            executePackageSearch(m_searchEdit->text());
        });
    }
    if (m_searchSubmitBtn) {
        connect(m_searchSubmitBtn, &QPushButton::clicked, this, [this]() {
            if (m_searchInProgress) {
                cancelActiveSearch();
            } else {
                executePackageSearch(m_searchEdit ? m_searchEdit->text() : QString());
            }
        });
    }
    connect(m_backendCombo, &QComboBox::currentIndexChanged, this, [this](int) {
        executePackageSearch(m_searchEdit ? m_searchEdit->text() : QString());
    });
    connect(m_statusFilterCombo, &QComboBox::currentIndexChanged, this, [this](int) { refreshFilteredViews(); });
    if (m_refreshBtn) {
        connect(m_refreshBtn, &QPushButton::clicked, this, [this]() {
            executePackageSearch(m_searchEdit ? m_searchEdit->text() : QString());
        });
    }
    if (m_clearBtn) {
        connect(m_clearBtn, &QPushButton::clicked, this, [this]() {
            cancelActiveSearch();
            if (m_searchEdit) m_searchEdit->clear();
            m_allRecords.clear();
            m_lastRawOutput.clear();
            m_packageTable->setRowCount(0);
            m_listBrowser->clear();
            if (m_outputArea) m_outputArea->clear();
            m_visibleCount = 0;
            if (m_countLabel) m_countLabel->setText(tr("0 packages"));
        });
    }

    if (m_countLabel) m_countLabel->setText(tr("0 packages"));
    setViewMode(PackageViewMode::Table);
    reloadStyle();
}

/** @brief Detects all installed HPC and system package managers in priority order. */
QStringList HpcConsoleWidget::detectAvailablePackageManagers() {
    static QStringList s_detected;
    if (!s_detected.isEmpty()) return s_detected;
    struct Candidate { const char* binary; const char* id; };
    static const Candidate kCandidates[] = {
        {"spack", "spack"}, {"pacman", "pacman"}, {"dnf", "dnf"},
        {"apt-cache", "apt"}, {"apt", "apt"}, {"zypper", "zypper"},
        {"rpm", "rpm"}, {"dpkg-query", "dpkg"}, {"eb", "eb"},
    };
    for (const auto& cand : kCandidates) {
        if (!QStandardPaths::findExecutable(QString::fromLatin1(cand.binary)).isEmpty()) {
            const QString id = QString::fromLatin1(cand.id);
            if (!s_detected.contains(id)) s_detected.append(id);
        }
    }
    if (s_detected.isEmpty()) s_detected.append(QStringLiteral("rpm"));
    return s_detected;
}

QString HpcConsoleWidget::activePackageManagerBackend() const {
    if (!m_backendCombo) return m_detectedBackend.isEmpty() ? QStringLiteral("rpm") : m_detectedBackend;
    const QString data = m_backendCombo->currentData().toString();
    if (data.isEmpty() || data == QLatin1String("auto")) {
        return m_detectedBackend.isEmpty() ? QStringLiteral("rpm") : m_detectedBackend;
    }
    return data;
}

void HpcConsoleWidget::setPackageManagerBackend(const QString& backend) {
    if (!m_backendCombo) return;
    const QString norm = backend.trimmed().toLower();
    const int idx = m_backendCombo->findData(norm);
    if (idx >= 0) m_backendCombo->setCurrentIndex(idx);
    else {
        m_detectedBackend = norm;
        m_backendCombo->setItemText(0, QStringLiteral("Auto (%1)").arg(m_detectedBackend));
    }
}

namespace {
QString g_cachedLocalProg;
QVector<PackageRecord> g_cachedLocalRecords;
}  // namespace

/** @brief Queries the local installed package database (`rpm -qa`, `dpkg-query -W`, `pacman -Qs`). */
QVector<PackageRecord> HpcConsoleWidget::queryLocalInstalledPackages(
    const QString& backend, const QString& filterQuery, QString* outRawLog) const {
    const QString q = filterQuery.trimmed();
    QString prog, parseTag; QStringList args;
    resolveLocalQueryCommand(backend, q, &prog, &parseTag, &args);
    if (prog.isEmpty()) return {};

    QVector<PackageRecord> allLocal;
    if (prog != QLatin1String("pacman") && g_cachedLocalProg == prog && !g_cachedLocalRecords.isEmpty()) {
        allLocal = g_cachedLocalRecords;
    } else {
        QProcess proc; proc.start(prog, args);
        if (proc.waitForFinished(2500) && proc.exitStatus() == QProcess::NormalExit) {
            allLocal = parsePackageManagerOutput(parseTag, QString::fromUtf8(proc.readAllStandardOutput()));
            std::sort(allLocal.begin(), allLocal.end(), [](const PackageRecord& a, const PackageRecord& b) {
                return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
            });
            if (prog != QLatin1String("pacman") && !allLocal.isEmpty()) { g_cachedLocalProg = prog; g_cachedLocalRecords = allLocal; }
        }
    }
    return filterLocalRecords(allLocal, prog, args, q, outRawLog);
}

void HpcConsoleWidget::setSearchBusy(bool busy) {
    m_searchInProgress = busy;
    if (m_searchSubmitBtn) {
        m_searchSubmitBtn->setText(busy ? tr("Cancel") : tr("Search"));
        m_searchSubmitBtn->setToolTip(busy ? tr("Cancel the active package search")
                                           : tr("Execute package search (Enter)"));
    }
    if (m_countLabel) {
        if (busy) {
            m_countLabel->setText(tr("Searching..."));
        } else {
            m_countLabel->setText(tr("%1 packages").arg(m_visibleCount));
        }
    }
}

void HpcConsoleWidget::cancelActiveSearch() {
    ++m_searchGeneration;
    for (QProcess* proc : {m_localSearchProcess, m_searchProcess}) {
        if (proc && proc->state() != QProcess::NotRunning) {
            proc->disconnect(this);
            proc->kill();
            proc->waitForFinished(300);
        }
    }
    if (m_searchInProgress) {
        setSearchBusy(false);
        if (m_countLabel) {
            m_countLabel->setText(m_visibleCount > 0 ? tr("%1 packages (cancelled)").arg(m_visibleCount)
                                                     : tr("Search cancelled"));
        }
    }
}

void HpcConsoleWidget::startAsyncRepoSearch(quint64 generation, const QString& pm, const QString& query,
                                            const QVector<PackageRecord>& localMatches, const QString& rawLocal) {
    const int statusMode = m_statusFilterCombo ? m_statusFilterCombo->currentIndex() : 0;
    if (query.isEmpty() || statusMode == 1 || !m_searchProcess) {
        setSearchBusy(false);
        return;
    }
    QString prog; QStringList args;
    resolveRepoSearchCommand(pm, query, &prog, &args);
    if (prog.isEmpty()) {
        setSearchBusy(false);
        return;
    }
    if (m_searchProcess->state() != QProcess::NotRunning) {
        m_searchProcess->disconnect(this);
        m_searchProcess->kill();
        m_searchProcess->waitForFinished(300);
    }
    m_searchProcess->disconnect();
    setSearchBusy(true);
    if (m_outputArea && m_outputArea->toPlainText().trimmed().isEmpty()) {
        m_lastRawOutput = QStringLiteral("$ %1 %2\nSearching repository packages...\n")
                              .arg(prog, args.join(QLatin1Char(' ')));
        m_outputArea->setPlainText(m_lastRawOutput);
    }

    auto settled = std::make_shared<bool>(false);
    connect(m_searchProcess, &QProcess::errorOccurred, this,
            [this, generation, settled, prog](QProcess::ProcessError err) {
                if (*settled || err != QProcess::FailedToStart || generation != m_searchGeneration) return;
                *settled = true;
                setSearchBusy(false);
                if (m_outputArea) {
                    m_outputArea->appendPlainText(QStringLiteral("Failed to start '%1': %2")
                                                      .arg(prog, m_searchProcess->errorString()));
                }
            });
    connect(m_searchProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this, generation, settled, pm, localMatches, rawLocal, prog, args](int, QProcess::ExitStatus) {
                if (*settled || generation != m_searchGeneration) return;
                *settled = true;
                const QString rawRepo = QString::fromUtf8(m_searchProcess->readAllStandardOutput());
                const QVector<PackageRecord> repoMatches = parsePackageManagerOutput(pm, rawRepo);
                const QVector<PackageRecord> merged = mergePackageRecords(localMatches, repoMatches);
                const QString combined = rawLocal + QStringLiteral("\n$ %1 %2\n").arg(prog, args.join(QLatin1Char(' '))) + rawRepo;
                setSearchBusy(false);
                displayPackageRecords(merged, combined);
            });
    m_searchProcess->start(prog, args);
}

void HpcConsoleWidget::ensurePackagesLoaded() {
    if (m_packagesLoaded) return;
    m_packagesLoaded = true;
    executePackageSearch(QString());
}

void HpcConsoleWidget::showEvent(QShowEvent* event) {
    SpackManager::showEvent(event);
    ensurePackagesLoaded();
}

QVector<PackageRecord> HpcConsoleWidget::mergePackageRecords(
    const QVector<PackageRecord>& installed, const QVector<PackageRecord>& repoRecords) {
    QVector<PackageRecord> merged = installed;
    for (const auto& repoRec : repoRecords) {
        bool exists = false;
        for (auto& instRec : merged) {
            if (instRec.name.compare(repoRec.name, Qt::CaseInsensitive) == 0 &&
                (instRec.arch.compare(repoRec.arch, Qt::CaseInsensitive) == 0 ||
                 instRec.arch.isEmpty() || repoRec.arch.isEmpty())) {
                if (instRec.description.isEmpty() && !repoRec.description.isEmpty()) instRec.description = repoRec.description;
                exists = true;
                break;
            }
        }
        if (!exists) merged.append(repoRec);
    }
    return merged;
}

int HpcConsoleWidget::searchPackagesSynchronously(const QString& query, std::chrono::milliseconds timeout) {
    m_packagesLoaded = true;
    const QString pm = activePackageManagerBackend(), q = query.trimmed();
    if (m_searchEdit && m_searchEdit->text() != q) {
        m_searchEdit->blockSignals(true); m_searchEdit->setText(q); m_searchEdit->blockSignals(false);
    }
    QString rawLocal;
    const QVector<PackageRecord> localMatches = queryLocalInstalledPackages(pm, q, &rawLocal);
    const int statusMode = m_statusFilterCombo ? m_statusFilterCombo->currentIndex() : 0;
    if (q.isEmpty() || statusMode == 1) {
        displayPackageRecords(localMatches, rawLocal);
        return visiblePackageCount();
    }
    QString prog; QStringList args;
    resolveRepoSearchCommand(pm, q, &prog, &args);
    QVector<PackageRecord> repoMatches; QString rawRepo;
    if (!prog.isEmpty()) {
        QProcess proc; proc.start(prog, args);
        if (!proc.waitForFinished(static_cast<int>(timeout / std::chrono::milliseconds(1))) && proc.state() != QProcess::NotRunning) {
            proc.kill(); proc.waitForFinished(500);
        }
        rawRepo = QString::fromUtf8(proc.readAllStandardOutput());
        repoMatches = parsePackageManagerOutput(pm, rawRepo);
    }
    const QVector<PackageRecord> merged = mergePackageRecords(localMatches, repoMatches);
    const QString combinedRaw = rawLocal + (rawRepo.isEmpty() ? QString() : (QStringLiteral("\n$ %1 %2\n").arg(prog, args.join(QLatin1Char(' '))) + rawRepo));
    displayPackageRecords(merged, combinedRaw);
    return visiblePackageCount();
}

void HpcConsoleWidget::executePackageSearch(const QString& query) {
    m_packagesLoaded = true;
    const QString pm = activePackageManagerBackend();
    const QString q = query.trimmed();
    const quint64 generation = ++m_searchGeneration;

    for (QProcess* proc : {m_localSearchProcess, m_searchProcess}) {
        if (proc && proc->state() != QProcess::NotRunning) {
            proc->disconnect(this);
            proc->kill();
            proc->waitForFinished(300);
        }
    }

    QString prog, parseTag; QStringList args;
    resolveLocalQueryCommand(pm, q, &prog, &parseTag, &args);
    if (prog.isEmpty()) {
        displayPackageRecords({}, QString());
        startAsyncRepoSearch(generation, pm, q, {}, QString());
        return;
    }

    if (prog != QLatin1String("pacman") && g_cachedLocalProg == prog && !g_cachedLocalRecords.isEmpty()) {
        QString rawLocal;
        const QVector<PackageRecord> localMatches = filterLocalRecords(g_cachedLocalRecords, prog, args, q, &rawLocal);
        displayPackageRecords(localMatches, rawLocal);
        startAsyncRepoSearch(generation, pm, q, localMatches, rawLocal);
        return;
    }

    if (!m_localSearchProcess) return;
    m_localSearchProcess->disconnect();
    setSearchBusy(true);
    const QString pendingRaw = QStringLiteral("$ %1 %2\nSearching packages...\n").arg(prog, args.join(QLatin1Char(' ')));
    m_lastRawOutput = pendingRaw;
    if (m_outputArea) m_outputArea->setPlainText(pendingRaw);
    if (m_allRecords.isEmpty()) {
        displayPackageRecords({{QStringLiteral("Searching packages..."), QStringLiteral("..."),
                                QStringLiteral("host"), pm, QStringLiteral("Installed"),
                                QStringLiteral("Querying local package database in background...")}},
                              pendingRaw);
    }

    auto settled = std::make_shared<bool>(false);
    connect(m_localSearchProcess, &QProcess::errorOccurred, this,
            [this, generation, settled, pm, q, prog](QProcess::ProcessError err) {
                if (*settled || err != QProcess::FailedToStart || generation != m_searchGeneration) return;
                *settled = true;
                const QString errRaw = QStringLiteral("Failed to launch '%1': %2\n")
                                           .arg(prog, m_localSearchProcess->errorString());
                displayPackageRecords({}, errRaw);
                startAsyncRepoSearch(generation, pm, q, {}, errRaw);
            });
    connect(m_localSearchProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this, generation, settled, pm, q, prog, parseTag, args](int, QProcess::ExitStatus status) {
                if (*settled || generation != m_searchGeneration) return;
                *settled = true;
                QVector<PackageRecord> localMatches;
                QString rawLocal = QStringLiteral("$ %1 %2\n").arg(prog, args.join(QLatin1Char(' ')));
                if (status == QProcess::NormalExit) {
                    QVector<PackageRecord> allLocal =
                        parsePackageManagerOutput(parseTag, QString::fromUtf8(m_localSearchProcess->readAllStandardOutput()));
                    std::sort(allLocal.begin(), allLocal.end(), [](const PackageRecord& a, const PackageRecord& b) {
                        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
                    });
                    if (prog != QLatin1String("pacman") && !allLocal.isEmpty()) {
                        g_cachedLocalProg = prog;
                        g_cachedLocalRecords = allLocal;
                    }
                    localMatches = filterLocalRecords(allLocal, prog, args, q, &rawLocal);
                }
                displayPackageRecords(localMatches, rawLocal);
                startAsyncRepoSearch(generation, pm, q, localMatches, rawLocal);
            });
    m_localSearchProcess->start(prog, args);
}

HpcConsoleWidget::~HpcConsoleWidget() {
    for (QProcess* proc : findChildren<QProcess*>()) {
        if (proc && proc->state() != QProcess::NotRunning) {
            proc->disconnect(this); proc->kill(); proc->waitForFinished(500);
        }
    }
}

}  // namespace gridlock::ui
