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
#include <QItemSelectionModel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTimer>

#include <algorithm>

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

int selectedTableRow(const QTableWidget* table) {
  if (!table) return -1;
  const int cur = table->currentRow();
  if (cur >= 0 && cur < table->rowCount()) return cur;
  if (const QItemSelectionModel* sel = table->selectionModel()) {
    const auto rows = sel->selectedRows();
    if (!rows.isEmpty()) return rows.first().row();
  }
  return -1;
}

QString filePathAtTableRow(const QTableWidget* table, int row) {
  if (!table || row < 0 || row >= table->rowCount()) return QString();
  const QTableWidgetItem* it = table->item(row, 2);
  if (!it) return QString();
  const QString stored = it->data(Qt::UserRole).toString().trimmed();
  return stored.isEmpty() ? normalizePorcelainPath(it->text()) : stored;
}

struct FilesTableSelectionSnapshot {
  QString filePath;
  int row = -1;
  int col = 2;
  bool hadSelection = false;
  bool previewWasFileDiff = false;
  int previewScrollValue = 0;
  int hunkIndex = -1;
};

FilesTableSelectionSnapshot captureFilesTableSelection(const QTableWidget* filesTable,
                                                       const QPlainTextEdit* hunkPreview,
                                                       const QComboBox* hunkCombo,
                                                       bool previewIsFileDiff,
                                                       const QString& previewFilePath) {
  FilesTableSelectionSnapshot snap;
  snap.previewWasFileDiff = previewIsFileDiff;
  snap.row = selectedTableRow(filesTable);
  if (filesTable) {
    const int maxCol = (std::max)(0, filesTable->columnCount() - 1);
    const int curCol = filesTable->currentColumn();
    snap.col = (curCol >= 0) ? std::clamp(curCol, 0, maxCol) : (std::min)(2, maxCol);
    snap.filePath = filePathAtTableRow(filesTable, snap.row);
  }
  snap.hadSelection = (snap.row >= 0 && !snap.filePath.isEmpty());
  if (!snap.hadSelection && previewIsFileDiff && !previewFilePath.isEmpty()) {
    snap.filePath = previewFilePath;
    snap.row = 0;
    snap.hadSelection = true;
  }
  if (hunkPreview) {
    if (const QScrollBar* sb = hunkPreview->verticalScrollBar()) {
      snap.previewScrollValue = sb->value();
    }
  }
  if (hunkCombo) {
    snap.hunkIndex = hunkCombo->currentIndex();
  }
  return snap;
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
  m_previewSource = PreviewSource::None;
  clearFileDiffPreview();
  if (m_filesTable) {
    const QSignalBlocker tableBlocker(m_filesTable);
    std::optional<QSignalBlocker> selBlocker;
    if (auto* sel = m_filesTable->selectionModel()) selBlocker.emplace(sel);
    m_filesTable->setRowCount(0);
  }
  if (m_stashesTable) {
    const QSignalBlocker tableBlocker(m_stashesTable);
    std::optional<QSignalBlocker> selBlocker;
    if (auto* sel = m_stashesTable->selectionModel()) selBlocker.emplace(sel);
    m_stashesTable->setRowCount(0);
  }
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

void GitStagingTab::clearFileDiffPreview() {
  cancelProc(m_diffProc);
  m_currentHunks.clear();
  m_previewFilePath.clear();
  if (m_previewSource == PreviewSource::FileDiff) {
    m_previewSource = PreviewSource::None;
  }
  if (m_hunkCombo) {
    const QSignalBlocker comboBlocker(m_hunkCombo);
    m_hunkCombo->clear();
  }
  if (m_hunkPreview && m_previewSource != PreviewSource::StashPatch) {
    m_hunkPreview->clear();
  }
}

void GitStagingTab::refreshStatus() {
  runGitAsync(QStringLiteral("status"),
              {QStringLiteral("status"), QStringLiteral("--porcelain=v1")}, {},
              [this](bool ok, const QString& out, const QString& err) {
                if (!m_filesTable) return;
                const FilesTableSelectionSnapshot snap = captureFilesTableSelection(
                    m_filesTable, m_hunkPreview, m_hunkCombo,
                    m_previewSource == PreviewSource::FileDiff, m_previewFilePath);
                m_conflictCount = 0;
                int matchedRow = -1;
                int restoredRow = -1;
                {
                  const QSignalBlocker tableBlocker(m_filesTable);
                  QItemSelectionModel* selModel = m_filesTable->selectionModel();
                  std::optional<QSignalBlocker> selBlocker;
                  if (selModel) selBlocker.emplace(selModel);

                  m_filesTable->setRowCount(0);
                  if (ok) {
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
                        const QString tip =
                            tr("Unmerged conflict (%1%2). Right-click or click Resolve Conflict.")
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
                      if (snap.hadSelection && matchedRow < 0 && relPath == snap.filePath) {
                        matchedRow = row;
                      }
                    }
                    if (snap.hadSelection && m_filesTable->rowCount() > 0) {
                      restoredRow =
                          (matchedRow >= 0)
                              ? matchedRow
                              : std::clamp(snap.row, 0, m_filesTable->rowCount() - 1);
                      const QModelIndex idx = m_filesTable->model()->index(restoredRow, snap.col);
                      if (selModel && idx.isValid()) {
                        selModel->setCurrentIndex(
                            idx, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
                      } else {
                        m_filesTable->setCurrentCell(restoredRow, snap.col);
                        m_filesTable->selectRow(restoredRow);
                      }
                    }
                  }
                }
                m_filesTable->viewport()->update();
                if (restoredRow >= 0) {
                  if (QTableWidgetItem* it = m_filesTable->item(restoredRow, snap.col)) {
                    m_filesTable->scrollToItem(it, QAbstractItemView::EnsureVisible);
                  }
                }

                if (!ok) {
                  if (m_previewSource == PreviewSource::FileDiff) {
                    clearFileDiffPreview();
                  }
                  updateMergeBannerState();
                  setStatusText(err, true);
                  return;
                }

                if (m_previewSource != PreviewSource::StashPatch) {
                  if (matchedRow >= 0) {
                    const std::optional<int> preferredHunk =
                        (snap.previewWasFileDiff && m_previewFilePath == snap.filePath &&
                         snap.hunkIndex >= 0)
                            ? std::optional<int>(snap.hunkIndex)
                            : std::nullopt;
                    loadDiffForSelectedFile(m_showingCachedDiff, snap.previewScrollValue,
                                            preferredHunk);
                  } else if (snap.hadSelection && restoredRow >= 0) {
                    clearFileDiffPreview();
                    loadDiffForSelectedFile(m_showingCachedDiff);
                  } else if (snap.hadSelection || snap.previewWasFileDiff) {
                    clearFileDiffPreview();
                  }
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

void GitStagingTab::loadDiffForSelectedFile(bool cached,
                                            std::optional<int> preservedScroll,
                                            std::optional<int> preferredHunkIndex) {
  m_showingCachedDiff = cached;
  const QString path = selectedFilePath();
  if (m_repoRoot.isEmpty() || path.isEmpty()) {
    clearFileDiffPreview();
    return;
  }
  m_previewSource = PreviewSource::FileDiff;
  m_previewFilePath = path;

  QStringList args = {QStringLiteral("diff"), QStringLiteral("--no-color")};
  if (cached) args << QStringLiteral("--cached");
  args << QStringLiteral("--") << path;
  runGitAsync(QStringLiteral("diff"), args, {},
              [this, path, preservedScroll, preferredHunkIndex](
                  bool ok, const QString& out, const QString& err) {
                if (m_previewSource != PreviewSource::FileDiff) return;
                if (!ok) {
                  setStatusText(err, true);
                  return;
                }
                m_previewFilePath = path;
                m_currentHunks.clear();
                const auto hunks = splitPatchIntoHunks(out);
                int targetHunkIdx = -1;
                if (m_hunkCombo) {
                  const QSignalBlocker comboBlocker(m_hunkCombo);
                  m_hunkCombo->clear();
                  for (int i = 0; i < hunks.size(); ++i) {
                    m_currentHunks.append(ParsedPatchHunk{hunks[i].first, hunks[i].second});
                    m_hunkCombo->addItem(tr("Hunk %1: %2").arg(i + 1).arg(hunks[i].first));
                  }
                  if (!m_currentHunks.isEmpty()) {
                    targetHunkIdx = preferredHunkIndex.has_value()
                                        ? std::clamp(*preferredHunkIndex, 0,
                                                     static_cast<int>(m_currentHunks.size()) - 1)
                                        : 0;
                    m_hunkCombo->setCurrentIndex(targetHunkIdx);
                  }
                } else {
                  for (const auto& h : hunks) {
                    m_currentHunks.append(ParsedPatchHunk{h.first, h.second});
                  }
                  if (!m_currentHunks.isEmpty()) {
                    targetHunkIdx = preferredHunkIndex.has_value()
                                        ? std::clamp(*preferredHunkIndex, 0,
                                                     static_cast<int>(m_currentHunks.size()) - 1)
                                        : 0;
                  }
                }
                if (m_hunkPreview) {
                  const QString previewText =
                      (targetHunkIdx >= 0 && targetHunkIdx < m_currentHunks.size())
                          ? m_currentHunks[targetHunkIdx].fullPatch
                          : out;
                  m_hunkPreview->setPlainText(previewText);
                  if (preservedScroll.has_value()) {
                    if (QScrollBar* sb = m_hunkPreview->verticalScrollBar()) {
                      sb->setValue(std::clamp(*preservedScroll, sb->minimum(), sb->maximum()));
                    }
                  }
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
  return filePathAtTableRow(m_filesTable, selectedTableRow(m_filesTable));
}

bool GitStagingTab::selectedFileIsConflicted() const {
  const int row = selectedTableRow(m_filesTable);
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
