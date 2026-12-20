/**
 * @file CheckpointDialog.cpp
 * @brief Implementation of the Copy-on-Write Fork Checkpoints manager and `/proc/[pid]/fd` + `/proc/[pid]/maps` safety inspector.
 */

#include <QGuiApplication>
#include <QScreen>
#include "CheckpointDialog.hpp"
#include "../../../core/mpi/MpiLimits.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeySequence>
#include <QMessageBox>
#include <QRegularExpression>
#include <QShortcut>
#include <QTextStream>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include "../../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../widgets/EmptyStateItemView.hpp"
#include <algorithm>

namespace gridlock::ui {

namespace {

/** @brief Reads the raw POSIX symlink target of @p path without Qt path canonicalization. */
QString readRawSymlinkTarget(const QString& path) {
  char buf[4096];
  const QByteArray native = QFile::encodeName(path);
  const ssize_t n = ::readlink(native.constData(), buf, sizeof(buf) - 1);
  if (n > 0) {
    buf[n] = '\0';
    return QString::fromUtf8(buf, static_cast<int>(n));
  }
  return QFileInfo(path).symLinkTarget();
}

/** @brief Checks `<procRoot>/<pid>/fdinfo/<fd>` flags field for `O_WRONLY` or `O_RDWR` open mode. */
bool isFdOpenedWritable(const QString& fdInfoPath) {
  QFile f(fdInfoPath);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
  while (!f.atEnd()) {
    const QString ln = QString::fromUtf8(f.readLine()).trimmed();
    if (ln.startsWith(QStringLiteral("flags:"))) {
      bool ok = false;
      const unsigned int flags = ln.mid(6).trimmed().toUInt(&ok, 8);
      if (ok) {
        const unsigned int accMode = flags & static_cast<unsigned int>(O_ACCMODE);
        return accMode == static_cast<unsigned int>(O_WRONLY) || accMode == static_cast<unsigned int>(O_RDWR);
      }
    }
  }
  return false;
}

}  // namespace

CheckpointSafetyReport inspectProcessCheckpointSafety(qint64 pid, const QString& procRoot) {
  CheckpointSafetyReport report;
  report.pid = pid;
  if (pid <= 0) {
    report.level = SafetyLevel::NotEvaluated;
    report.badgeText = QStringLiteral("Not Evaluated");
    report.summary = QStringLiteral(
        "No live rank PID attached; Per-Rank Process Checkpoint safety scan has not been evaluated yet.");
    return report;
  }

  const QString pidDir = QDir(procRoot).filePath(QString::number(pid));
  if (!QDir(pidDir).exists()) {
    report.level = SafetyLevel::NotEvaluated;
    report.badgeText = QStringLiteral("Not Evaluated");
    report.summary = QStringLiteral(
        "Process directory %1 is unavailable; Per-Rank Process Checkpoint safety scan could not be evaluated.")
                         .arg(pidDir);
    return report;
  }
  const QString fdDirPath = QDir(pidDir).filePath(QStringLiteral("fd"));
  const QString fdInfoDirPath = QDir(pidDir).filePath(QStringLiteral("fdinfo"));
  const QString mapsPath = QDir(pidDir).filePath(QStringLiteral("maps"));

  auto addBlocker = [&](const QString& entry) {
    if (!report.blockers.contains(entry)) {
      report.blockers.append(entry);
      report.details.append(QStringLiteral("[UNSAFE] %1").arg(entry));
    }
  };
  auto addWarning = [&](const QString& entry) {
    if (!report.warnings.contains(entry)) {
      report.warnings.append(entry);
      report.details.append(QStringLiteral("[WARN] %1").arg(entry));
    }
  };

  // 1. Scan `<procRoot>/<pid>/fd` symlink targets for RDMA/GPU device nodes, IPC sockets/pipes, and writable files.
  bool fdReadable = false;
  const QByteArray fdNativePath = QFile::encodeName(fdDirPath);
  if (DIR* fdStream = ::opendir(fdNativePath.constData()); fdStream != nullptr) {
    fdReadable = true;
    ::closedir(fdStream);
    const QDir fdDir(fdDirPath);
    const QFileInfoList entries = fdDir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System, QDir::Name);
    for (const QFileInfo& fi : entries) {
      const QString fdName = fi.fileName();
      const QString target = readRawSymlinkTarget(fi.filePath());
      if (target.isEmpty()) continue;

      if (target.contains(QStringLiteral("/dev/infiniband/")) || target.contains(QStringLiteral("uverbs")) ||
          target.contains(QStringLiteral("/dev/nvidia")) || target.contains(QStringLiteral("/dev/kfd")) ||
          target.contains(QStringLiteral("/dev/dri/"))) {
        addBlocker(QStringLiteral("fd/%1 -> %2 (RDMA / GPU device handle)").arg(fdName, target));
      } else if (target.startsWith(QStringLiteral("socket:[")) || target.startsWith(QStringLiteral("pipe:[")) ||
                 target.startsWith(QStringLiteral("anon_inode:[eventfd")) || target.startsWith(QStringLiteral("anon_inode:[epoll")) ||
                 target.startsWith(QStringLiteral("/dev/shm/"))) {
        addWarning(QStringLiteral("fd/%1 -> %2").arg(fdName, target));
      } else if (!target.startsWith(QStringLiteral("/dev/pts/")) && target != QStringLiteral("/dev/null") &&
                 target != QStringLiteral("/dev/zero") && target != QStringLiteral("/dev/tty") &&
                 isFdOpenedWritable(QDir(fdInfoDirPath).filePath(fdName))) {
        addWarning(QStringLiteral("fd/%1 -> %2 (writable file descriptor)").arg(fdName, target));
      }
    }
  }

  // 2. Scan `<procRoot>/<pid>/maps` for shared-memory IPC, RDMA fabric, and GPU driver VMAs.
  bool mapsReadable = false;
  QFile mapsFile(mapsPath);
  if (mapsFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
    mapsReadable = true;
    QTextStream ts(&mapsFile);
    static const QRegularExpression wsRe(QStringLiteral("\\s+"));
    while (!ts.atEnd()) {
      const QString line = ts.readLine().trimmed();
      if (line.isEmpty()) continue;
      const QStringList parts = line.split(wsRe, Qt::SkipEmptyParts);
      if (parts.size() < 2) continue;
      const QString perms = parts.at(1);
      const QString path = (parts.size() >= 6) ? parts.mid(5).join(QLatin1Char(' ')) : QString();
      const bool isSharedWrite = perms.contains(QLatin1Char('s')) && perms.contains(QLatin1Char('w'));

      if (path.contains(QStringLiteral("/dev/infiniband/")) || path.contains(QStringLiteral("uverbs")) ||
          path.contains(QStringLiteral("mlx5")) || path.contains(QStringLiteral("/dev/nvidia")) ||
          path.contains(QStringLiteral("/dev/kfd")) || path.contains(QStringLiteral("/dev/dri/"))) {
        addBlocker(QStringLiteral("maps (%1) -> %2 (RDMA / GPU VMA)").arg(perms, path));
      } else if (path.contains(QStringLiteral("/dev/shm/")) || path.contains(QStringLiteral("SYSV")) ||
                 path.contains(QStringLiteral("psm"), Qt::CaseInsensitive) ||
                 path.contains(QStringLiteral("ucx"), Qt::CaseInsensitive) ||
                 isSharedWrite) {
        const QString desc = path.isEmpty() ? QStringLiteral("[anonymous shared mapping]") : path;
        addWarning(QStringLiteral("maps (%1) -> %2").arg(perms, desc));
      }
    }
  }

  if (!report.blockers.isEmpty()) {
    report.level = SafetyLevel::BlockedOrUnsafe;
    report.badgeText = QStringLiteral("UNSAFE: RDMA / GPU Device Mapping Detected");
    report.summary = QStringLiteral(
        "PID %1 holds %2 RDMA/GPU device mapping(s). Forking a checkpoint can trigger EFAULT or driver faults.")
        .arg(pid).arg(report.blockers.size());
  } else if (!fdReadable || !mapsReadable) {
    QStringList unreadable;
    if (!fdReadable) unreadable.append(fdDirPath);
    if (!mapsReadable) unreadable.append(mapsPath);
    report.level = SafetyLevel::NotEvaluated;
    report.badgeText = QStringLiteral("Not Evaluated");
    report.summary = QStringLiteral(
        "PID %1 could not be fully inspected (unreadable: %2); checkpoint safety is Not Evaluated.")
        .arg(pid).arg(unreadable.join(QStringLiteral(", ")));
  } else if (!report.warnings.isEmpty()) {
    report.level = SafetyLevel::Warning;
    report.badgeText = QStringLiteral("WARNING: Active Sockets / Pipes / SHM");
    report.summary = QStringLiteral(
        "PID %1 holds %2 IPC socket/pipe/SHM handle(s) (typical for OpenMPI/MPICH). Safe for local single-rank forks if collective barriers are not crossed.")
        .arg(pid).arg(report.warnings.size());
  } else {
    report.level = SafetyLevel::Safe;
    report.badgeText = QStringLiteral("SAFE");
    report.summary = QStringLiteral("PID %1 has no external sockets, shared-memory IPC, RDMA verbs, or GPU device mappings.").arg(pid);
  }
  return report;
}

CheckpointDialog::CheckpointDialog(IBackendCoordinator* coordinator, QWidget* parent)
    : QDialog(parent) {
  setObjectName(QStringLiteral("CheckpointDialog"));
  setWindowTitle(tr("Process Checkpoints (Copy-on-Write)"));
  setWindowFlags(windowFlags() | Qt::Window);
  setModal(false);
  int minW = 780, minH = 480, targetW = 880, targetH = 560;
  if (const QScreen* scr = parent ? parent->screen() : QGuiApplication::primaryScreen()) {
    const QRect avail = scr->availableGeometry();
    if (avail.width() > 0 && avail.height() > 0) {
      const int maxW = (std::max)(480, avail.width() - 40);
      const int maxH = (std::max)(340, avail.height() - 40);
      minW = (std::min)(minW, maxW); minH = (std::min)(minH, maxH);
      targetW = (std::min)(targetW, maxW); targetH = (std::min)(targetH, maxH);
    }
  }
  setMinimumSize(minW, minH);
  resize(targetW, targetH);

  setupUi();
  reloadStyle();
  setCoordinator(coordinator);
  connect(&core::ThemeManager::instance(), &core::ThemeManager::themeModeChanged,
          this, [this](bool) { reloadStyle(); });
}

void CheckpointDialog::setupUi() {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(12, 10, 12, 12);
  root->setSpacing(8);

  // Header bar with rank selector and refresh button.
  auto* header = new QHBoxLayout();
  auto* title = new QLabel(tr("COPY-ON-WRITE PROCESS CHECKPOINTS"), this);
  title->setObjectName(QStringLiteral("checkpointDialogTitleLabel"));

  auto* rankLbl = new QLabel(tr("Rank:"), this);
  m_rankSpin = new QSpinBox(this);
  m_rankSpin->setObjectName(QStringLiteral("checkpointRankSpin"));
  m_rankSpin->setRange(0, gridlock::core::mpi::kMaxMpiRanks - 1);
  m_rankSpin->setValue(0);
  connect(m_rankSpin, qOverload<int>(&QSpinBox::valueChanged), this, [this](int r) { setFocusedRank(r); });

  m_refreshBtn = new QPushButton(tr("Rescan && Refresh"), this);
  m_refreshBtn->setObjectName(QStringLiteral("checkpointRefreshBtn"));
  m_refreshBtn->setAutoDefault(false);
  connect(m_refreshBtn, &QPushButton::clicked, this, [this]() {
    refreshSafetyScan();
    if (m_coordinator) m_coordinator->requestCheckpoints(m_focusedRank);
  });

  header->addWidget(title);
  header->addStretch();
  header->addWidget(rankLbl);
  header->addWidget(m_rankSpin);
  header->addWidget(m_refreshBtn);
  root->addLayout(header);

  // Pre-checkpoint `/proc/[pid]/fd` & `/proc/[pid]/maps` safety status banner + collapsible diagnostics.
  m_safetyBanner = new QWidget(this);
  m_safetyBanner->setObjectName(QStringLiteral("checkpointSafetyBanner"));
  auto* bannerVBox = new QVBoxLayout(m_safetyBanner);
  bannerVBox->setContentsMargins(10, 8, 10, 8);
  bannerVBox->setSpacing(6);

  auto* bannerTop = new QHBoxLayout();
  m_safetyBadgeLabel = new QLabel(tr("SAFE"), m_safetyBanner);
  m_safetyBadgeLabel->setObjectName(QStringLiteral("checkpointSafetyBadgeLabel"));
  m_safetySummaryLabel = new QLabel(tr("Ready to inspect target rank /proc handles."), m_safetyBanner);
  m_safetySummaryLabel->setObjectName(QStringLiteral("checkpointSafetySummaryLabel"));
  m_safetySummaryLabel->setWordWrap(true);

  m_diagToggleBtn = new QPushButton(tr("Show /proc Details"), m_safetyBanner);
  m_diagToggleBtn->setObjectName(QStringLiteral("checkpointDiagnosticsToggleBtn"));
  m_diagToggleBtn->setAutoDefault(false);
  m_diagToggleBtn->setCheckable(true);
  connect(m_diagToggleBtn, &QPushButton::toggled, this, [this](bool expanded) {
    if (m_diagText) m_diagText->setVisible(expanded);
    m_diagToggleBtn->setText(expanded ? QStringLiteral("Hide /proc Details") : QStringLiteral("Show /proc Details"));
  });

  bannerTop->addWidget(m_safetyBadgeLabel);
  bannerTop->addWidget(m_safetySummaryLabel, 1);
  bannerTop->addWidget(m_diagToggleBtn);
  bannerVBox->addLayout(bannerTop);

  m_diagText = new QPlainTextEdit(m_safetyBanner);
  m_diagText->setObjectName(QStringLiteral("checkpointDiagnosticsView"));
  m_diagText->setReadOnly(true);
  m_diagText->setMaximumHeight(110);
  m_diagText->setVisible(false);
  bannerVBox->addWidget(m_diagText);
  root->addWidget(m_safetyBanner);

  // Snapshot creation bar: optional note + Create CoW Checkpoint button (`Ctrl+Shift+K`).
  auto* createRow = new QHBoxLayout();
  m_noteEdit = new QLineEdit(this);
  m_noteEdit->setObjectName(QStringLiteral("checkpointNoteEdit"));
  m_noteEdit->setPlaceholderText(tr("Optional note (e.g., before halo exchange iter 42)..."));
  m_noteEdit->setClearButtonEnabled(true);
  connect(m_noteEdit, &QLineEdit::returnPressed, this, [this]() {
    if (m_createBtn && m_createBtn->isEnabled()) createCheckpointNow(false);
  });

  m_createBtn = new QPushButton(tr("Create CoW Checkpoint (Ctrl+Shift+K)"), this);
  m_createBtn->setObjectName(QStringLiteral("createCheckpointBtn"));
  m_createBtn->setAutoDefault(false);
  m_createBtn->setCursor(Qt::PointingHandCursor);
  connect(m_createBtn, &QPushButton::clicked, this, [this]() { createCheckpointNow(false); });

  auto* createShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_K), this);
  createShortcut->setContext(Qt::WidgetWithChildrenShortcut);
  connect(createShortcut, &QShortcut::activated, this, [this]() {
    if (m_createBtn && m_createBtn->isEnabled()) createCheckpointNow(false);
  });

  createRow->addWidget(m_noteEdit, 1);
  createRow->addWidget(m_createBtn);
  root->addLayout(createRow);

  // Checkpoint history table (`ID`, `Rank`, `Fork PID`, `Location`, `Created`, `Note`, `Restore`, `Delete`).
  m_checkpointTable = new EmptyStateItemView<QTableWidget>(
      [this]() {
        return hasActiveSession()
                   ? tr("No checkpoints recorded for Rank %1 yet. Click Create CoW Checkpoint above to capture one.")
                         .arg(m_focusedRank)
                   : tr("No active debugging session. Start or attach to a target to record CoW checkpoints.");
      },
      0, 8, this);
  m_checkpointTable->setObjectName(QStringLiteral("checkpointTable"));
  m_checkpointTable->setHorizontalHeaderLabels({
      QStringLiteral("ID"), QStringLiteral("Rank"), QStringLiteral("Fork PID"),
      QStringLiteral("Location"), QStringLiteral("Created"), QStringLiteral("Note"),
      QStringLiteral("Restore"), QStringLiteral("Delete")});
  m_checkpointTable->verticalHeader()->setVisible(false);
  m_checkpointTable->setWordWrap(false);
  m_checkpointTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_checkpointTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_checkpointTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
  m_checkpointTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
  m_checkpointTable->setColumnWidth(0, 42);
  m_checkpointTable->setColumnWidth(1, 52);
  m_checkpointTable->setColumnWidth(2, 76);
  m_checkpointTable->setColumnWidth(4, 92);
  m_checkpointTable->setColumnWidth(5, 210);
  m_checkpointTable->setColumnWidth(6, 98);
  m_checkpointTable->setColumnWidth(7, 82);
  root->addWidget(m_checkpointTable, 1);

  // Standardized footer dismissal bar
  m_buttonBox = new QDialogButtonBox(QDialogButtonBox::Close, this);
  m_buttonBox->setObjectName(QStringLiteral("checkpointFooterBox"));
  m_closeBtn = m_buttonBox->button(QDialogButtonBox::Close);
  if (m_closeBtn) {
    m_closeBtn->setObjectName(QStringLiteral("checkpointCloseBtn"));
    m_closeBtn->setAutoDefault(false);
  }
  connect(m_buttonBox, &QDialogButtonBox::rejected, this, &QDialog::close);
  root->addWidget(m_buttonBox);
}

bool CheckpointDialog::hasActiveSession() const {
  return m_coordinator != nullptr && (m_coordinator->processCount() > 0 || activeRankPid() > 0);
}

void CheckpointDialog::syncSessionActionState() {
  const bool active = hasActiveSession();
  if (m_createBtn) {
    m_createBtn->setEnabled(active);
    m_createBtn->setToolTip(
        active ? tr("Create a copy-on-write fork checkpoint on Rank %1 (Ctrl+Shift+K)").arg(m_focusedRank)
               : tr("Start or attach to an active debugging session to create a CoW checkpoint."));
  }
  if (auto* emptyTbl = dynamic_cast<EmptyStateItemView<QTableWidget>*>(m_checkpointTable)) {
    emptyTbl->syncEmptyStateProperty();
  }
  if (m_checkpointTable && m_checkpointTable->viewport()) m_checkpointTable->viewport()->update();
}

void CheckpointDialog::setCoordinator(IBackendCoordinator* coordinator) {
  if (m_coordinator == coordinator) {
    if (!coordinator && !m_checkpoints.isEmpty()) {
      m_checkpoints.clear();
      rebuildCheckpointTable();
    }
    syncSessionActionState();
    refreshSafetyScan();
    return;
  }
  if (m_coordinator) disconnect(m_coordinator, nullptr, this, nullptr);
  m_coordinator = coordinator;
  m_checkpoints.clear();
  rebuildCheckpointTable();
  if (m_coordinator) {
    connect(m_coordinator, &IBackendCoordinator::checkpointsReady,
            this, &CheckpointDialog::onCheckpointsReady, Qt::UniqueConnection);
    connect(m_coordinator, &IBackendCoordinator::rankStopped,
            this, &CheckpointDialog::syncSessionActionState, Qt::UniqueConnection);
    connect(m_coordinator, &IBackendCoordinator::sessionErrorOccurred,
            this, &CheckpointDialog::syncSessionActionState, Qt::UniqueConnection);
    if (auto* gdb = dynamic_cast<gridlock::GdbRankCoordinator*>(m_coordinator.data())) {
      m_checkpoints = gdb->checkpointsForRank(m_focusedRank);
      rebuildCheckpointTable();
    }
    m_coordinator->requestCheckpoints(m_focusedRank);
  }
  syncSessionActionState();
  refreshSafetyScan();
}

void CheckpointDialog::setFocusedRank(int rank) {
  m_focusedRank = (std::max)(0, rank);
  if (m_rankSpin && m_rankSpin->value() != m_focusedRank) {
    m_rankSpin->blockSignals(true);
    m_rankSpin->setValue(m_focusedRank);
    m_rankSpin->blockSignals(false);
  }
  syncSessionActionState();
  refreshSafetyScan();
  if (auto* gdb = dynamic_cast<gridlock::GdbRankCoordinator*>(m_coordinator.data())) {
    m_checkpoints = gdb->checkpointsForRank(m_focusedRank);
  } else {
    m_checkpoints.clear();
  }
  rebuildCheckpointTable();
  if (m_coordinator) m_coordinator->requestCheckpoints(m_focusedRank);
}

void CheckpointDialog::setProcRootForTesting(const QString& procRoot) {
  m_procRoot = procRoot.trimmed().isEmpty() ? QStringLiteral("/proc") : procRoot;
  refreshSafetyScan();
}

qint64 CheckpointDialog::activeRankPid() const {
  if (!m_coordinator) return 0;
  return m_coordinator->pidForRank(m_focusedRank);
}

CheckpointSafetyReport CheckpointDialog::refreshSafetyScan() {
  const qint64 pid = activeRankPid();
  const uint64_t gen = ++m_scanGeneration;
  if (pid <= 0) {
    m_scanInFlight = false;
    m_lastReport = inspectProcessCheckpointSafety(0, m_procRoot);
    applySafetyReportToBanner(m_lastReport);
    return m_lastReport;
  }
  m_scanInFlight = true;
  CheckpointSafetyReport pending;
  pending.pid = pid;
  pending.level = SafetyLevel::NotEvaluated;
  pending.badgeText = tr("Scanning...");
  pending.summary = tr("Inspecting /proc/%1/fd and /proc/%1/maps...").arg(pid);
  applySafetyReportToBanner(pending);

  const QString procRoot = m_procRoot;
  auto* watcher = new QFutureWatcher<CheckpointSafetyReport>();
  connect(watcher, &QFutureWatcherBase::finished, watcher, &QObject::deleteLater);
  connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, gen]() {
    if (gen != m_scanGeneration) return;
    m_scanInFlight = false;
    m_lastReport = watcher->result();
    applySafetyReportToBanner(m_lastReport);
    if (m_pendingCreateAfterScan) {
      const bool bypass = m_pendingCreateBypassConfirm;
      m_pendingCreateAfterScan = false;
      m_pendingCreateBypassConfirm = false;
      (void)createCheckpointNow(bypass);
    }
  });
  watcher->setFuture(QtConcurrent::run([pid, procRoot]() {
    return inspectProcessCheckpointSafety(pid, procRoot);
  }));
  return m_lastReport;
}

void CheckpointDialog::applySafetyReportToBanner(const CheckpointSafetyReport& report) {
  if (!m_safetyBadgeLabel || !m_safetySummaryLabel || !m_diagText) return;
  m_safetyBadgeLabel->setText(report.badgeText);
  m_safetySummaryLabel->setText(report.summary);

  const auto pal = core::ThemeManager::activePalette();
  QString borderCol = pal.successHex;
  if (report.level == SafetyLevel::NotEvaluated) {
    borderCol = pal.mutedTextHex;
  } else if (report.level == SafetyLevel::Warning) {
    borderCol = pal.warningHex;
  } else if (report.level == SafetyLevel::BlockedOrUnsafe) {
    borderCol = pal.errorHex;
  }
  const QString badgeBg = (report.level == SafetyLevel::NotEvaluated)
                              ? pal.surfaceHex
                              : QColor(borderCol).darker(pal.isDark ? 135 : 105).name();
  m_safetyBadgeLabel->setStyleSheet(QStringLiteral(
      "background-color: %1; color: %2; font-weight: 700; padding: 3px 8px; border-radius: 4px;")
          .arg(badgeBg, pal.contrastTextFor(badgeBg)));
  if (m_safetyBanner) {
    m_safetyBanner->setStyleSheet(QStringLiteral(
        "QWidget#checkpointSafetyBanner { border: 1px solid %1; border-radius: 6px; }").arg(borderCol));
  }
  if (report.level == SafetyLevel::NotEvaluated) {
    m_diagText->setPlainText(report.summary);
  } else if (report.details.isEmpty()) {
    m_diagText->setPlainText(QStringLiteral("No hazardous /proc/%1/fd or /proc/%1/maps entries detected.").arg(report.pid));
  } else {
    m_diagText->setPlainText(report.details.join(QLatin1Char('\n')));
  }
}

bool CheckpointDialog::createCheckpointNow(bool bypassConfirm) {
  if (!hasActiveSession()) {
    syncSessionActionState();
    return false;
  }
  const qint64 pid = activeRankPid();
  if (m_scanInFlight || (pid > 0 && m_lastReport.pid != pid)) {
    m_pendingCreateAfterScan = true;
    m_pendingCreateBypassConfirm = bypassConfirm;
    if (!m_scanInFlight) {
      (void)refreshSafetyScan();
    }
    return false;
  }
  const CheckpointSafetyReport report = m_lastReport;
  const QPointer<CheckpointDialog> self(this);
  if (!bypassConfirm && !property("gl_bypass_confirm").toBool() && report.level != SafetyLevel::Safe) {
    const QString detailPreview = report.details.mid(0, 8).join(QLatin1Char('\n'));
    const QString prompt = QStringLiteral("%1\n\n%2\n\nProceed with GDB copy-on-write fork checkpoint on Rank %3?")
                               .arg(report.summary, detailPreview)
                               .arg(m_focusedRank);
    if (QMessageBox::warning(this, tr("Checkpoint Safety Confirmation"), prompt,
                             QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) {
      return false;
    }
  }
  if (!self || !m_coordinator) return false;
  const QString note = m_noteEdit ? m_noteEdit->text().trimmed() : QString();
  m_coordinator->createCheckpoint(m_focusedRank, note);
  if (m_noteEdit) m_noteEdit->clear();
  return true;
}

bool CheckpointDialog::restoreCheckpointWithConfirm(int rank, int checkpointId, bool bypassConfirm) {
  if (!m_coordinator) return false;
  const QPointer<CheckpointDialog> self(this);
  if (!bypassConfirm && !property("gl_bypass_confirm").toBool()) {
    const auto ans = QMessageBox::warning(
        this, tr("Restore Process Checkpoint"),
        tr("Restore Checkpoint #%1 (restart %1) on Rank %2?\n\n"
           "Current execution state on Rank %2 will be discarded, and rewinding across an MPI collective may desynchronize peer ranks.")
            .arg(checkpointId)
            .arg(rank),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (ans != QMessageBox::Yes) return false;
  }
  if (!self || !m_coordinator) return false;
  m_coordinator->restoreCheckpoint(rank, checkpointId);
  return true;
}

bool CheckpointDialog::deleteCheckpointWithConfirm(int rank, int checkpointId, bool bypassConfirm) {
  if (!m_coordinator || checkpointId <= 0) return false;
  const QPointer<CheckpointDialog> self(this);
  if (!bypassConfirm && !property("gl_bypass_confirm").toBool()) {
    const auto ans = QMessageBox::warning(
        this, tr("Delete Process Checkpoint"),
        tr("Permanently delete Checkpoint #%1 on Rank %2?\n\n"
           "This copy-on-write fork snapshot cannot be recovered once deleted.")
            .arg(checkpointId)
            .arg(rank),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (ans != QMessageBox::Yes) return false;
  }
  if (!self || !m_coordinator) return false;
  m_coordinator->deleteCheckpoint(rank, checkpointId);
  return true;
}

void CheckpointDialog::onCheckpointsReady(int rank, const QVector<ProcessCheckpoint>& checkpoints) {
  if (rank != m_focusedRank) return;
  m_checkpoints = checkpoints;
  rebuildCheckpointTable();
}

void CheckpointDialog::rebuildCheckpointTable() {
  if (!m_checkpointTable) return;
  m_checkpointTable->setRowCount(0);
  for (const auto& cp : m_checkpoints) {
    const int row = m_checkpointTable->rowCount();
    m_checkpointTable->insertRow(row);
    m_checkpointTable->setItem(row, 0, new QTableWidgetItem(QString::number(cp.id)));
    m_checkpointTable->setItem(row, 1, new QTableWidgetItem(QString::number(cp.rank)));
    m_checkpointTable->setItem(row, 2, new QTableWidgetItem(QString::number(cp.forkPid)));
    m_checkpointTable->setItem(row, 3, new QTableWidgetItem(cp.location));
    m_checkpointTable->setItem(row, 4, new QTableWidgetItem(cp.timestamp));
    m_checkpointTable->setItem(row, 5, new QTableWidgetItem(cp.note));

    auto* restoreBtn = new QPushButton(tr("Restore"), m_checkpointTable);
    restoreBtn->setObjectName(QStringLiteral("checkpointRestoreBtn_%1").arg(cp.id));
    restoreBtn->setToolTip(tr("Restore checkpoint %1 (restart %1) on Rank %2").arg(cp.id).arg(cp.rank));
    restoreBtn->setCursor(Qt::PointingHandCursor);
    connect(restoreBtn, &QPushButton::clicked, this, [this, r = cp.rank, cid = cp.id]() {
      restoreCheckpointWithConfirm(r, cid, false);
    });
    m_checkpointTable->setCellWidget(row, 6, restoreBtn);

    auto* delBtn = new QPushButton(tr("Delete"), m_checkpointTable);
    delBtn->setObjectName(QStringLiteral("checkpointDeleteBtn_%1").arg(cp.id));
    delBtn->setCursor(Qt::PointingHandCursor);
    delBtn->setEnabled(cp.id > 0);
    connect(delBtn, &QPushButton::clicked, this, [this, r = cp.rank, cid = cp.id]() {
      deleteCheckpointWithConfirm(r, cid, false);
    });
    m_checkpointTable->setCellWidget(row, 7, delBtn);
  }
  if (auto* emptyTbl = dynamic_cast<EmptyStateItemView<QTableWidget>*>(m_checkpointTable)) {
    emptyTbl->syncEmptyStateProperty();
  }
  if (m_checkpointTable->viewport()) m_checkpointTable->viewport()->update();
}

void CheckpointDialog::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiF = core::ThemeManager::uiFont();
  const double uiPt = uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0;
  const int ctrlMinH = (std::max)(24, QFontMetrics(uiF).height() + 8);
  setStyleSheet(QStringLiteral(
                    "QDialog#CheckpointDialog { background-color: %1; color: %2; }\n"
                    "QLabel#checkpointDialogTitleLabel { font-weight: 700; font-size: %9pt; color: %3; }\n"
                    "QTableWidget#checkpointTable { background-color: %4; alternate-background-color: %11; color: %2; "
                    "gridline-color: %5; border: 1px solid %5; }\n"
                    "QTableWidget#checkpointTable QHeaderView::section { background-color: %4; color: %2; padding: 4px 6px; border: 1px solid %5; }\n"
                    "QDialog#CheckpointDialog > QWidget QLineEdit, QDialog#CheckpointDialog > QWidget QSpinBox, "
                    "QDialog#CheckpointDialog > QWidget QPlainTextEdit, QDialog#CheckpointDialog > QLineEdit, "
                    "QDialog#CheckpointDialog > QSpinBox, QDialog#CheckpointDialog > QPlainTextEdit { "
                    "background-color: %4; color: %2; border: 1px solid %5; border-radius: 4px; padding: 3px 6px; min-height: %10px; }\n"
                    "QDialog#CheckpointDialog > QWidget QPushButton, QDialog#CheckpointDialog > QPushButton { "
                    "background-color: %4; color: %2; border: 1px solid %5; border-radius: 4px; padding: 4px 10px; min-height: %10px; }\n"
                    "QDialog#CheckpointDialog > QWidget QPushButton:hover, QDialog#CheckpointDialog > QWidget QPushButton:focus, "
                    "QDialog#CheckpointDialog > QPushButton:hover, QDialog#CheckpointDialog > QPushButton:focus { border-color: %3; }\n"
                    "QDialog#CheckpointDialog > QWidget QPushButton:disabled, QDialog#CheckpointDialog > QPushButton:disabled { background-color: %7; color: %8; border: 1px solid %5; }\n"
                    "QPushButton#createCheckpointBtn { background-color: %3; color: %6; font-weight: 700; border: none; }\n"
                    "QPushButton#createCheckpointBtn:disabled { background-color: %7; color: %8; border: 1px solid %5; }\n")
                    .arg(pal.canvasHex, pal.textHex, pal.accentHex, pal.headerHex, pal.borderHex,
                         pal.accentTextHex, pal.disabledBgHex, pal.disabledTextHex,
                         QString::number(uiPt + 1.0, 'f', 1), QString::number(ctrlMinH), pal.altRowHex));
  applySafetyReportToBanner(m_lastReport);
  if (m_checkpointTable && m_checkpointTable->viewport()) m_checkpointTable->viewport()->update();
}

}  // namespace gridlock::ui
