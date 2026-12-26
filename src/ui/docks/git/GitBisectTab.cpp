/**
 * @file GitBisectTab.cpp
 * @brief Implementation of the dedicated Git Bisect tab.
 */

#include "GitBisectTab.hpp"
#include "core/git/GitCommandSafety.hpp"
#include "core/git/GitProcessTeardown.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QDir>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QSizePolicy>
#include <QTimer>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {

constexpr qsizetype kMaxBisectLogBytes = 512 * 1024;

void cancelLogProc(QPointer<QProcess>& proc) {
  core::git::cancelGitProcessAsync(proc.data());
  proc = nullptr;
}

}  // namespace

GitBisectTab::GitBisectTab(QWidget* parent)
    : QWidget(parent), m_powerOps(new core::git::GitPowerOpsService(this)) {
  setObjectName(QStringLiteral("GitBisectTab"));

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(4, 3, 4, 3);
  root->setSpacing(4);

  m_bisectBar = new QFrame(this);
  m_bisectBar->setObjectName(QStringLiteral("gitBisectBar"));
  m_bisectBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  auto* bisectLayout = new QHBoxLayout(m_bisectBar);
  bisectLayout->setContentsMargins(6, 3, 6, 3);
  bisectLayout->setSpacing(5);

  m_bisectStatusLabel = new QLabel(tr("Bisect inactive"), m_bisectBar);
  m_bisectStatusLabel->setObjectName(QStringLiteral("gitBisectStatusLabel"));
  m_bisectStatusLabel->setAccessibleName(tr("Git bisect status"));

  m_bisectStartBtn = new QPushButton(tr("Start Bisect"), m_bisectBar);
  m_bisectStartBtn->setObjectName(QStringLiteral("gitBisectStartBtn"));
  m_bisectStartBtn->setAccessibleName(tr("Start git bisect session"));

  m_bisectGoodBtn = new QPushButton(tr("Good"), m_bisectBar);
  m_bisectGoodBtn->setObjectName(QStringLiteral("gitBisectGoodBtn"));
  m_bisectGoodBtn->setAccessibleName(tr("Mark current commit good in bisect"));

  m_bisectBadBtn = new QPushButton(tr("Bad"), m_bisectBar);
  m_bisectBadBtn->setObjectName(QStringLiteral("gitBisectBadBtn"));
  m_bisectBadBtn->setAccessibleName(tr("Mark current commit bad in bisect"));

  m_bisectSkipBtn = new QPushButton(tr("Skip"), m_bisectBar);
  m_bisectSkipBtn->setObjectName(QStringLiteral("gitBisectSkipBtn"));
  m_bisectSkipBtn->setAccessibleName(tr("Skip current commit in bisect"));

  m_bisectResetBtn = new QPushButton(tr("Reset"), m_bisectBar);
  m_bisectResetBtn->setObjectName(QStringLiteral("gitBisectResetBtn"));
  m_bisectResetBtn->setAccessibleName(tr("Reset and end git bisect session"));

  m_refreshBtn = new QPushButton(tr("Refresh"), m_bisectBar);
  m_refreshBtn->setObjectName(QStringLiteral("gitBisectRefreshBtn"));
  m_refreshBtn->setAccessibleName(tr("Refresh git bisect status and log"));

  bisectLayout->addWidget(m_bisectStatusLabel, 1);
  bisectLayout->addWidget(m_bisectStartBtn);
  bisectLayout->addWidget(m_bisectGoodBtn);
  bisectLayout->addWidget(m_bisectBadBtn);
  bisectLayout->addWidget(m_bisectSkipBtn);
  bisectLayout->addWidget(m_bisectResetBtn);
  bisectLayout->addWidget(m_refreshBtn);
  root->addWidget(m_bisectBar);

  m_logView = new QPlainTextEdit(this);
  m_logView->setObjectName(QStringLiteral("gitBisectLogView"));
  m_logView->setAccessibleName(tr("Git bisect log and output"));
  m_logView->setReadOnly(true);
  m_logView->setPlaceholderText(
      tr("No active git bisect session. Click Start Bisect to begin narrowing down a regression."));
  root->addWidget(m_logView, 1);

  m_statusLabel = new QLabel(this);
  m_statusLabel->setObjectName(QStringLiteral("gitBisectStatusFooterLabel"));
  m_statusLabel->setAccessibleName(tr("Git bisect status message"));
  m_statusLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  root->addWidget(m_statusLabel);

  connect(m_bisectStartBtn, &QPushButton::clicked, this, [this]() {
    startBisectAt(QStringLiteral("HEAD"));
  });
  connect(m_bisectGoodBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_powerOps->bisectGood(m_repoRoot);
  });
  connect(m_bisectBadBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_powerOps->bisectBad(m_repoRoot);
  });
  connect(m_bisectSkipBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_powerOps->bisectSkip(m_repoRoot);
  });
  connect(m_bisectResetBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_powerOps->bisectReset(m_repoRoot);
  });
  connect(m_refreshBtn, &QPushButton::clicked, this, &GitBisectTab::refresh);

  connect(m_powerOps, &core::git::GitPowerOpsService::bisectUpdated, this,
          [this](quint64, const core::git::GitBisectState& state,
                 const core::git::GitOpResult& res) {
            if (res.op == QLatin1String("bisect-status")) m_bisectInFlight = false;
            updateBisectUi(state);
            if (!res.ok && !res.errorMessage.isEmpty()) {
              m_statusLabel->setText(res.errorMessage);
              emit statusMessage(res.errorMessage);
            } else if (!state.summary.isEmpty()) {
              m_statusLabel->setText(state.summary);
            }
            if (state.active) {
              refreshBisectLog();
            } else if (m_logView) {
              if (!res.stdoutText.trimmed().isEmpty()) {
                m_logView->setPlainText(res.stdoutText.trimmed());
              } else {
                m_logView->clear();
              }
            }
            if (res.ok && res.op != QLatin1String("bisect-status")) {
              emit bisectMutatedHistory();
            }
          });

  updateBisectUi(core::git::GitBisectState{});
  reloadStyle();
}

GitBisectTab::~GitBisectTab() {
  ++m_generation;
  m_logProc = nullptr;
  if (m_powerOps) m_powerOps->cancelAll();
  core::git::stopAndReapChildGitProcesses(this);
}

void GitBisectTab::setRepositoryRoot(const QString& repoRoot, bool loadNow) {
  ++m_generation;
  cancelLogProc(m_logProc);
  m_powerOps->cancelAll();
  m_refreshScheduled = false;
  m_bisectInFlight = false;
  m_repoRoot = repoRoot.trimmed();
  if (m_logView) m_logView->clear();
  if (m_statusLabel) m_statusLabel->clear();

  core::git::GitBisectState initialState;
  if (!m_repoRoot.isEmpty()) {
    const QFileInfo bisectLogInfo(QDir(m_repoRoot).filePath(QStringLiteral(".git/BISECT_LOG")));
    if (bisectLogInfo.exists()) {
      initialState.active = true;
    }
  }
  updateBisectUi(initialState);
  if (loadNow && !m_repoRoot.isEmpty()) scheduleRefresh();
}

void GitBisectTab::scheduleRefresh() {
  if (m_repoRoot.isEmpty() || m_refreshScheduled) return;
  m_refreshScheduled = true;
  const uint64_t gen = m_generation;
  QTimer::singleShot(0, this, [this, gen]() {
    m_refreshScheduled = false;
    if (gen != m_generation || m_repoRoot.isEmpty()) return;
    refresh();
  });
}

void GitBisectTab::refresh() {
  if (m_repoRoot.isEmpty() || m_bisectInFlight) return;
  m_bisectInFlight = true;
  m_powerOps->bisectStatus(m_repoRoot);
}

void GitBisectTab::startBisectAt(const QString& badCommit) {
  if (m_repoRoot.isEmpty()) return;
  const QString target = badCommit.trimmed().isEmpty() ? QStringLiteral("HEAD") : badCommit.trimmed();
  m_powerOps->bisectStart(m_repoRoot, target);
}

void GitBisectTab::refreshBisectLog() {
  cancelLogProc(m_logProc);
  if (m_repoRoot.isEmpty()) return;
  auto* proc = new QProcess(this);
  m_logProc = proc;
  const uint64_t gen = m_generation;
  proc->setWorkingDirectory(m_repoRoot);
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  core::git::applySafeGitEnvironment(env, true);
  proc->setProcessEnvironment(env);
  core::git::attachGitProcessTimeout(proc, 15000, [this, proc]() {
    if (m_logProc == proc) m_logProc = nullptr;
  });
  connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [this, proc, gen](int code, QProcess::ExitStatus st) {
            QByteArray raw = proc->readAllStandardOutput();
            if (raw.size() > kMaxBisectLogBytes) raw.truncate(kMaxBisectLogBytes);
            proc->deleteLater();
            if (m_logProc == proc) m_logProc = nullptr;
            if (gen != m_generation) return;
            if (st == QProcess::NormalExit && code == 0 && m_logView) {
              m_logView->setPlainText(QString::fromUtf8(raw).trimmed());
            }
          });
  connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError err) {
    if (err == QProcess::FailedToStart || proc->state() == QProcess::NotRunning) {
      if (m_logProc == proc) m_logProc = nullptr;
      proc->deleteLater();
    }
  });
  proc->start(QStringLiteral("git"),
              core::git::buildHardenedGitArgs({QStringLiteral("bisect"), QStringLiteral("log")}, false));
  proc->closeWriteChannel();
}

void GitBisectTab::updateBisectUi(const core::git::GitBisectState& state) {
  m_bisectState = state;
  const bool active = state.active;
  QString text;
  if (active) {
    text = tr("Bisect active");
    if (state.stepsRemaining >= 0) {
      text += tr(" (~%1 steps left)").arg(state.stepsRemaining);
    } else if (state.remainingCommits >= 0) {
      text += tr(" (%1 commits left)").arg(state.remainingCommits);
    }
    if (!state.currentHead.isEmpty()) {
      text += tr(" at %1").arg(state.currentHead.left(10));
    }
  } else {
    text = tr("Bisect inactive");
  }
  if (m_bisectStatusLabel) m_bisectStatusLabel->setText(text);
  const bool hasRepo = !m_repoRoot.isEmpty();
  if (m_bisectStartBtn) m_bisectStartBtn->setEnabled(hasRepo && !active);
  if (m_bisectGoodBtn) m_bisectGoodBtn->setEnabled(hasRepo && active);
  if (m_bisectBadBtn) m_bisectBadBtn->setEnabled(hasRepo && active);
  if (m_bisectSkipBtn) m_bisectSkipBtn->setEnabled(hasRepo && active);
  if (m_bisectResetBtn) m_bisectResetBtn->setEnabled(hasRepo && active);
  emit bisectStateChanged(active, text);
}

void GitBisectTab::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiF = core::ThemeManager::uiFont();
  const QFont codeF = core::ThemeManager::codeFont();
  if (m_logView) m_logView->setFont(codeF);
  if (m_statusLabel) m_statusLabel->setFont(uiF);
  setStyleSheet(QStringLiteral(
      "QFrame#gitBisectBar { background-color: %1; border: 1px solid %2; border-radius: 3px; }"
      "QLabel#gitBisectStatusLabel { color: %3; font-weight: 500; }"
      "QLabel#gitBisectStatusFooterLabel { color: %4; }")
                    .arg(pal.surfaceHex, pal.borderHex, pal.textHex, pal.mutedTextHex));
}

}  // namespace gridlock::ui
