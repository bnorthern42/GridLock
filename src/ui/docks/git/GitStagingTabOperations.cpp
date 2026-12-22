/**
 * @file GitStagingTabOperations.cpp
 * @brief Async Git process execution, status/diff loading, staging/commit actions, and conflict/context-menu workflows for GitStagingTab.
 */

#include "GitStagingTab.hpp"
#include "GitConflictResolverDialog.hpp"
#include "../../../core/git/GitConflictResolver.hpp"
#include "core/git/GitProcessTeardown.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTableWidget>
#include <QTimer>

namespace gridlock::ui {

namespace {

constexpr qsizetype kMaxDiffPreviewBytes = 1024 * 1024;

void cancelProc(QPointer<QProcess>& p) {
  core::git::cancelGitProcessAsync(p.data());
  p = nullptr;
}

QString normalizePorcelainPath(const QString& rawPath) {
  QString p = rawPath.trimmed();
  const int arrowIdx = p.indexOf(QStringLiteral(" -> "));
  if (arrowIdx >= 0) {
    p = p.mid(arrowIdx + 4).trimmed();
  }
  if (p.size() >= 2 && p.startsWith(QLatin1Char('"')) && p.endsWith(QLatin1Char('"'))) {
    p = p.mid(1, p.size() - 2);
  }
  return p;
}

QVector<QPair<QString, QString>> splitPatchIntoHunks(const QString& diffText) {
  QVector<QPair<QString, QString>> out;
  const QStringList lines = diffText.split(QLatin1Char('\n'));
  QStringList fileHeader;
  QStringList curHunk;
  QString curHeader;
  bool inHunks = false;

  auto flush = [&]() {
    if (!curHunk.isEmpty() && !fileHeader.isEmpty()) {
      QString patch = fileHeader.join(QLatin1Char('\n')) + QLatin1Char('\n') +
                      curHunk.join(QLatin1Char('\n')) + QLatin1Char('\n');
      out.append({curHeader, patch});
    }
    curHunk.clear();
    curHeader.clear();
  };

  for (const QString& ln : lines) {
    if (ln.startsWith(QStringLiteral("@@ "))) {
      flush();
      inHunks = true;
      curHeader = ln;
      curHunk << ln;
    } else if (!inHunks) {
      if (!ln.isEmpty()) fileHeader << ln;
    } else {
      curHunk << ln;
    }
  }
  flush();
  return out;
}

}  // namespace

void GitStagingTab::runGitAsync(const QString& op, const QStringList& args, const QByteArray& stdinData,
                                std::function<void(bool, const QString&, const QString&)> onDone,
                                QPointer<QProcess>* slot) {
  if (slot) cancelProc(*slot);
  auto* proc = new QProcess(this);
  if (slot) *slot = proc;
  const uint64_t gen = m_generation;
  proc->setWorkingDirectory(m_repoRoot);
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
  proc->setProcessEnvironment(env);
  connect(proc, &QProcess::started, proc, [proc, stdinData]() {
    if (!stdinData.isEmpty()) proc->write(stdinData);
    proc->closeWriteChannel();
  });
  connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [this, proc, op, gen, slot, cb = std::move(onDone)](int code, QProcess::ExitStatus status) {
            QByteArray rawOut = proc->readAllStandardOutput();
            if (rawOut.size() > kMaxDiffPreviewBytes) rawOut.truncate(kMaxDiffPreviewBytes);
            const QString out = QString::fromUtf8(rawOut);
            const QString err = QString::fromUtf8(proc->readAllStandardError()).trimmed();
            if (slot && *slot == proc) *slot = nullptr;
            proc->deleteLater();
            if (gen != m_generation) return;
            const bool ok = (status == QProcess::NormalExit && code == 0);
            if (cb) cb(ok, out, ok ? QString() : (err.isEmpty() ? QStringLiteral("git %1 failed").arg(op) : err));
          });
  connect(proc, &QProcess::errorOccurred, this,
          [this, proc, op, gen, slot](QProcess::ProcessError errCode) {
            const QString err = proc->errorString();
            if (errCode == QProcess::FailedToStart || proc->state() == QProcess::NotRunning) {
              if (slot && *slot == proc) *slot = nullptr;
              proc->deleteLater();
              if (gen == m_generation) {
                setStatusText(tr("Failed to start git %1: %2").arg(op, err), true);
              }
            }
          });
  proc->start(QStringLiteral("git"), args);
}

void GitStagingTab::setRepositoryRoot(const QString& repoRoot, bool loadNow) {
  ++m_generation;
  cancelProc(m_statusProc);
  cancelProc(m_diffProc);
  cancelProc(m_mutProc);
  m_repoRoot = repoRoot.trimmed();
  m_powerOps->cancelAll();
  m_refreshScheduled = false;
  m_stashListInFlight = false;
  m_conflictCount = 0;
  m_currentHunks.clear();
  if (m_filesTable) m_filesTable->setRowCount(0);
  if (m_stashesTable) m_stashesTable->setRowCount(0);
  if (m_hunkCombo) m_hunkCombo->clear();
  if (m_hunkPreview) m_hunkPreview->clear();
  updateMergeBannerState();
  if (m_repoRoot.isEmpty()) {
    setStatusText(tr("No Git repository open"));
    return;
  }
  if (loadNow) scheduleRefresh();
}

void GitStagingTab::scheduleRefresh() {
  if (m_repoRoot.isEmpty() || m_refreshScheduled) return;
  m_refreshScheduled = true;
  const uint64_t gen = m_generation;
  QTimer::singleShot(0, this, [this, gen]() {
    m_refreshScheduled = false;
    if (gen != m_generation || m_repoRoot.isEmpty()) return;
    refreshAll();
  });
}

void GitStagingTab::refreshAll() {
  if (m_repoRoot.isEmpty()) return;
  refreshStatus();
  if (!m_stashListInFlight) {
    m_stashListInFlight = true;
    m_powerOps->stashList(m_repoRoot);
  }
}

void GitStagingTab::refreshStatus() {
  runGitAsync(QStringLiteral("status"),
              {QStringLiteral("status"), QStringLiteral("--porcelain=v1")}, {},
              [this](bool ok, const QString& out, const QString& err) {
                if (!m_filesTable) return;
                m_filesTable->setRowCount(0);
                m_conflictCount = 0;
                if (!ok) {
                  updateMergeBannerState();
                  setStatusText(err, true);
                  return;
                }
                const auto pal = core::ThemeManager::activePalette();
                for (const QString& line : out.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                  if (line.size() < 4) continue;
                  const QString idxCol = line.mid(0, 1);
                  const QString wtCol = line.mid(1, 1);
                  const QString rawPath = line.mid(3).trimmed();
                  const QString relPath = normalizePorcelainPath(rawPath);
                  const bool conflicted =
                      core::git::GitConflictResolver::isConflictedPorcelainCode(idxCol + wtCol);
                  const int row = m_filesTable->rowCount();
                  m_filesTable->insertRow(row);
                  auto* idxItem = new QTableWidgetItem(idxCol);
                  auto* wtItem = new QTableWidgetItem(wtCol);
                  auto* pathItem = new QTableWidgetItem(
                      conflicted ? tr("[CONFLICT] %1").arg(rawPath) : rawPath);
                  pathItem->setData(Qt::UserRole, relPath);
                  pathItem->setData(Qt::UserRole + 1, conflicted);
                  if (conflicted) {
                    ++m_conflictCount;
                    const QColor errColor(pal.errorHex);
                    QFont boldF = m_filesTable->font();
                    boldF.setBold(true);
                    const QString tip = tr("Unmerged conflict (%1%2). Right-click or click Resolve Conflict.")
                                            .arg(idxCol, wtCol);
                    for (QTableWidgetItem* it : {idxItem, wtItem, pathItem}) {
                      it->setForeground(errColor);
                      it->setFont(boldF);
                      it->setToolTip(tip);
                    }
                  }
                  m_filesTable->setItem(row, 0, idxItem);
                  m_filesTable->setItem(row, 1, wtItem);
                  m_filesTable->setItem(row, 2, pathItem);
                }
                updateMergeBannerState();
                if (m_conflictCount > 0) {
                  setStatusText(
                      tr("%1 changed file(s) (%2 conflicted)")
                          .arg(m_filesTable->rowCount())
                          .arg(m_conflictCount),
                      true);
                } else {
                  setStatusText(tr("%1 changed file(s)").arg(m_filesTable->rowCount()));
                }
              },
              &m_statusProc);
}

void GitStagingTab::loadDiffForSelectedFile(bool cached) {
  m_showingCachedDiff = cached;
  const QString path = selectedFilePath();
  m_currentHunks.clear();
  if (m_hunkCombo) m_hunkCombo->clear();
  if (m_repoRoot.isEmpty() || path.isEmpty()) return;

  QStringList args = {QStringLiteral("diff"), QStringLiteral("--no-color")};
  if (cached) args << QStringLiteral("--cached");
  args << QStringLiteral("--") << path;
  runGitAsync(QStringLiteral("diff"), args, {}, [this](bool ok, const QString& out, const QString& err) {
    if (!ok) {
      setStatusText(err, true);
      return;
    }
    const auto hunks = splitPatchIntoHunks(out);
    for (int i = 0; i < hunks.size(); ++i) {
      m_currentHunks.append(ParsedPatchHunk{hunks[i].first, hunks[i].second});
      if (m_hunkCombo) {
        m_hunkCombo->addItem(tr("Hunk %1: %2").arg(i + 1).arg(hunks[i].first));
      }
    }
    if (m_hunkPreview) {
      m_hunkPreview->setPlainText(m_currentHunks.isEmpty() ? out : m_currentHunks.first().fullPatch);
    }
  },
  &m_diffProc);
}

void GitStagingTab::stageOrUnstageFile(const QString& relPath, bool unstage) {
  if (m_repoRoot.isEmpty() || relPath.isEmpty()) return;
  const QString op = unstage ? QStringLiteral("reset") : QStringLiteral("add");
  const QStringList args = unstage
                               ? QStringList{QStringLiteral("reset"), QStringLiteral("HEAD"),
                                             QStringLiteral("--"), relPath}
                               : QStringList{QStringLiteral("add"), QStringLiteral("--"), relPath};
  runGitAsync(op, args, {},
              [this](bool ok, const QString&, const QString& err) {
                if (!ok) setStatusText(err, true);
                else refreshAll();
              },
              &m_mutProc);
}

void GitStagingTab::stageOrUnstageSelectedHunk(bool unstage) {
  if (m_repoRoot.isEmpty() || !m_hunkCombo) return;
  const int idx = m_hunkCombo->currentIndex();
  if (idx < 0 || idx >= m_currentHunks.size()) return;
  QStringList args = {QStringLiteral("apply"), QStringLiteral("--cached"), QStringLiteral("--unidiff-zero")};
  if (unstage) args << QStringLiteral("-R");
  args << QStringLiteral("-");
  runGitAsync(unstage ? QStringLiteral("unstage-hunk") : QStringLiteral("stage-hunk"),
              args, m_currentHunks[idx].fullPatch.toUtf8(),
              [this, unstage](bool ok, const QString&, const QString& err) {
                if (!ok) {
                  setStatusText(err, true);
                  return;
                }
                setStatusText(unstage ? tr("Unstaged selected hunk") : tr("Staged selected hunk"));
                refreshAll();
                loadDiffForSelectedFile(m_showingCachedDiff);
              });
}

void GitStagingTab::onCommitClicked() {
  if (m_repoRoot.isEmpty()) return;
  const bool noVerify = m_noVerifyCheck && m_noVerifyCheck->isChecked();
  if (m_fixupCheck && m_fixupCheck->isChecked()) {
    const QString target = m_fixupTargetEdit ? m_fixupTargetEdit->text().trimmed() : QString();
    m_powerOps->commitFixup(m_repoRoot, target, noVerify);
    return;
  }
  const QString msg = m_commitMsgEdit ? m_commitMsgEdit->toPlainText() : QString();
  if (m_amendCheck && m_amendCheck->isChecked()) {
    m_powerOps->commitAmend(m_repoRoot, msg, msg.trimmed().isEmpty(), noVerify);
    return;
  }
  if (msg.trimmed().isEmpty()) {
    setStatusText(tr("Enter a commit message before committing."), true);
    return;
  }
  QStringList args = {QStringLiteral("commit"), QStringLiteral("-F"), QStringLiteral("-")};
  if (m_signoffCheck && m_signoffCheck->isChecked()) args << QStringLiteral("--signoff");
  if (noVerify) args << QStringLiteral("--no-verify");
  runGitAsync(QStringLiteral("commit"), args, msg.toUtf8(),
              [this](bool ok, const QString&, const QString& err) {
                if (!ok) {
                  setStatusText(err, true);
                  return;
                }
                if (m_commitMsgEdit) m_commitMsgEdit->clear();
                setStatusText(tr("Commit created"));
                refreshAll();
              });
}

QString GitStagingTab::selectedFilePath() const {
  if (!m_filesTable) return QString();
  const int row = m_filesTable->currentRow();
  if (row < 0) return QString();
  QTableWidgetItem* it = m_filesTable->item(row, 2);
  if (!it) return QString();
  const QString stored = it->data(Qt::UserRole).toString().trimmed();
  return stored.isEmpty() ? normalizePorcelainPath(it->text()) : stored;
}

bool GitStagingTab::selectedFileIsConflicted() const {
  if (!m_filesTable) return false;
  const int row = m_filesTable->currentRow();
  if (row < 0) return false;
  QTableWidgetItem* it = m_filesTable->item(row, 2);
  return it ? it->data(Qt::UserRole + 1).toBool() : false;
}

QString GitStagingTab::firstConflictedFilePath() const {
  if (!m_filesTable) return QString();
  for (int row = 0; row < m_filesTable->rowCount(); ++row) {
    if (QTableWidgetItem* it = m_filesTable->item(row, 2);
        it && it->data(Qt::UserRole + 1).toBool()) {
      const QString stored = it->data(Qt::UserRole).toString().trimmed();
      return stored.isEmpty() ? normalizePorcelainPath(it->text()) : stored;
    }
  }
  return QString();
}

void GitStagingTab::openSelectedFileInEditor() {
  const QString relPath = selectedFilePath();
  if (m_repoRoot.isEmpty() || relPath.isEmpty()) return;
  const QString absPath = QDir(m_repoRoot).filePath(relPath);
  if (!QFileInfo::exists(absPath)) {
    setStatusText(tr("File '%1' does not exist in the working tree.").arg(relPath), true);
    return;
  }
  emit openFileRequested(absPath);
}

void GitStagingTab::openConflictResolverForFile(const QString& relativeFilePath) {
  if (m_repoRoot.isEmpty() || relativeFilePath.trimmed().isEmpty()) return;
  const QPointer<GitStagingTab> self(this);
  GitConflictResolverDialog dlg(m_repoRoot, relativeFilePath.trimmed(), this);
  connect(&dlg, &GitConflictResolverDialog::openFileRequested, this,
          &GitStagingTab::openFileRequested);
  connect(&dlg, &GitConflictResolverDialog::fileResolvedAndStaged, this,
          [self](const QString& rel) {
            if (!self) return;
            self->setStatusText(tr("Resolved and staged '%1'.").arg(rel));
            self->refreshAll();
          });
  dlg.exec();
}

void GitStagingTab::showFilesContextMenu(const QPoint& pos) {
  if (!m_filesTable || m_repoRoot.isEmpty()) return;
  QTableWidgetItem* clicked = m_filesTable->itemAt(pos);
  if (!clicked) return;
  m_filesTable->setCurrentCell(clicked->row(), 2);

  const QString relPath = selectedFilePath();
  if (relPath.isEmpty()) return;
  const bool conflicted = selectedFileIsConflicted();
  const QString absPath = QDir(m_repoRoot).filePath(relPath);
  const bool existsOnDisk = QFileInfo::exists(absPath);

  QMenu menu(this);
  menu.setToolTipsVisible(true);
  QAction* openAct = menu.addAction(tr("Open in Editor"));
  openAct->setObjectName(QStringLiteral("gitStagingOpenInEditorAction"));
  if (existsOnDisk) {
    connect(openAct, &QAction::triggered, this, [this, absPath]() {
      emit openFileRequested(absPath);
    });
  } else {
    openAct->setEnabled(false);
    openAct->setToolTip(tr("File does not exist in the working tree."));
  }

  if (conflicted) {
    QAction* resolveAct = menu.addAction(tr("Resolve Conflicts..."));
    resolveAct->setObjectName(QStringLiteral("gitStagingResolveAction"));
    connect(resolveAct, &QAction::triggered, this,
            [this, relPath]() { openConflictResolverForFile(relPath); });
  }

  menu.addSeparator();
  menu.addAction(tr("Stage File"), this, [this, relPath]() { stageOrUnstageFile(relPath, false); });
  menu.addAction(tr("Unstage File"), this, [this, relPath]() { stageOrUnstageFile(relPath, true); });

  menu.exec(m_filesTable->viewport()->mapToGlobal(pos));
}

void GitStagingTab::onContinueMergeClicked() {
  if (m_repoRoot.isEmpty()) return;
  runGitAsync(QStringLiteral("merge-continue"),
              {QStringLiteral("-c"), QStringLiteral("core.editor=true"), QStringLiteral("merge"),
               QStringLiteral("--continue")},
              {},
              [this](bool ok, const QString&, const QString& err) {
                if (!ok) {
                  setStatusText(err, true);
                  return;
                }
                setStatusText(tr("Merge completed."));
                refreshAll();
              },
              &m_mutProc);
}

void GitStagingTab::onAbortMergeClicked() {
  if (m_repoRoot.isEmpty()) return;
  const auto ans = QMessageBox::warning(
      this, tr("Abort Merge"),
      tr("Abort the active merge and discard uncommitted merge state?"),
      QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
  if (ans != QMessageBox::Yes) return;
  runGitAsync(QStringLiteral("merge-abort"),
              {QStringLiteral("merge"), QStringLiteral("--abort")}, {},
              [this](bool ok, const QString&, const QString& err) {
                if (!ok) {
                  setStatusText(err, true);
                  return;
                }
                setStatusText(tr("Merge aborted."));
                refreshAll();
              },
              &m_mutProc);
}

}  // namespace gridlock::ui
