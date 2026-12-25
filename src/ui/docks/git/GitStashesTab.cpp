/**
 * @file GitStashesTab.cpp
 * @brief Implementation of the dedicated Git Stashes tab.
 */

#include "GitStashesTab.hpp"
#include "GitDiffHighlighter.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../widgets/EmptyStateItemView.hpp"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSplitter>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <optional>

namespace gridlock::ui {

namespace {

constexpr qsizetype kMaxStashPatchPreviewBytes = 1024 * 1024;

bool isMutatingStashOp(const QString& op) {
  return op == QLatin1String("stash-push") || op == QLatin1String("stash-apply") ||
         op == QLatin1String("stash-pop") || op == QLatin1String("stash-drop") ||
         op == QLatin1String("stash-branch");
}

}  // namespace

GitStashesTab::GitStashesTab(QWidget* parent)
    : QWidget(parent), m_powerOps(new core::git::GitPowerOpsService(this)) {
  setObjectName(QStringLiteral("GitStashesTab"));
  setupUi();
  reloadStyle();

  connect(m_powerOps, &core::git::GitPowerOpsService::stashesListed, this,
          [this](quint64, const QVector<core::git::GitStashEntry>& entries,
                 const core::git::GitOpResult& res) {
            m_stashListInFlight = false;
            if (!m_stashesTable) return;

            QString prevSelector;
            int prevRow = m_stashesTable->currentRow();
            const int prevCol = std::clamp(
                m_stashesTable->currentColumn(), 0,
                (std::max)(0, m_stashesTable->columnCount() - 1));
            if (prevRow < 0 && m_stashesTable->selectionModel()) {
              const auto selected = m_stashesTable->selectionModel()->selectedRows();
              if (!selected.isEmpty()) prevRow = selected.first().row();
            }
            if (prevRow >= 0 && prevRow < m_stashesTable->rowCount()) {
              if (QTableWidgetItem* it = m_stashesTable->item(prevRow, 0)) {
                prevSelector = it->text().trimmed();
              }
            }
            const bool hadSelection = (prevRow >= 0 && !prevSelector.isEmpty());

            int matchedRow = -1;
            {
              const QSignalBlocker tableBlocker(m_stashesTable);
              QItemSelectionModel* selModel = m_stashesTable->selectionModel();
              std::optional<QSignalBlocker> selBlocker;
              if (selModel) selBlocker.emplace(selModel);

              m_stashesTable->setRowCount(0);
              if (res.ok) {
                for (const auto& s : entries) {
                  const int row = m_stashesTable->rowCount();
                  m_stashesTable->insertRow(row);
                  m_stashesTable->setItem(row, 0, new QTableWidgetItem(s.selector));
                  m_stashesTable->setItem(row, 1, new QTableWidgetItem(s.branch));
                  m_stashesTable->setItem(row, 2, new QTableWidgetItem(s.summary));
                  m_stashesTable->setItem(row, 3, new QTableWidgetItem(s.dateIso));
                  if (hadSelection && matchedRow < 0 && s.selector.trimmed() == prevSelector) {
                    matchedRow = row;
                  }
                }
                if (hadSelection && m_stashesTable->rowCount() > 0) {
                  const int targetRow =
                      (matchedRow >= 0)
                          ? matchedRow
                          : std::clamp(prevRow, 0, m_stashesTable->rowCount() - 1);
                  const QModelIndex idx = m_stashesTable->model()->index(targetRow, prevCol);
                  if (selModel && idx.isValid()) {
                    selModel->setCurrentIndex(
                        idx, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
                  } else {
                    m_stashesTable->setCurrentCell(targetRow, prevCol);
                    m_stashesTable->selectRow(targetRow);
                  }
                }
              }
            }
            m_stashesTable->viewport()->update();
            if (!res.ok) {
              setStatusText(res.errorMessage, true);
              return;
            }
            if (m_stashesTable->rowCount() == 0 && m_patchPreview) {
              m_patchPreview->clear();
            }
            setStatusText(tr("%1 stash(es)").arg(m_stashesTable->rowCount()));
          });

  connect(m_powerOps, &core::git::GitPowerOpsService::stashPatchReady, this,
          [this](quint64, const QString&, const QString& patch, const core::git::GitOpResult& res) {
            if (!res.ok) {
              setStatusText(res.errorMessage, true);
              return;
            }
            if (m_patchPreview) {
              m_patchPreview->setPlainText(patch.left(kMaxStashPatchPreviewBytes));
            }
          });

  connect(m_powerOps, &core::git::GitPowerOpsService::operationFinished, this,
          [this](quint64, const QString& op, const core::git::GitOpResult& res) {
            if (!isMutatingStashOp(op)) return;
            if (!res.ok) {
              setStatusText(res.errorMessage, true);
              return;
            }
            setStatusText(tr("git %1 succeeded").arg(op));
            if (op == QLatin1String("stash-push") && m_stashMsgEdit) {
              m_stashMsgEdit->clear();
            }
            scheduleRefresh();
            emit stashMutationCompleted();
          });
}

GitStashesTab::~GitStashesTab() {
  ++m_generation;
  if (m_powerOps) m_powerOps->cancelAll();
}

void GitStashesTab::setupUi() {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(4, 3, 4, 3);
  root->setSpacing(4);

  auto* split = new QSplitter(Qt::Horizontal, this);
  split->setObjectName(QStringLiteral("gitStashesSplitter"));
  split->setChildrenCollapsible(false);

  // Left pane: stash creation strip, actions strip, and stashes table.
  auto* leftPane = new QWidget(split);
  auto* leftLay = new QVBoxLayout(leftPane);
  leftLay->setContentsMargins(0, 0, 0, 0);
  leftLay->setSpacing(4);

  m_createBar = new QWidget(leftPane);
  m_createBar->setObjectName(QStringLiteral("gitStashCreateBar"));
  m_createBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  auto* stashCreateRow = new QHBoxLayout(m_createBar);
  stashCreateRow->setContentsMargins(0, 0, 0, 0);
  stashCreateRow->setSpacing(4);

  m_stashMsgEdit = new QLineEdit(m_createBar);
  m_stashMsgEdit->setObjectName(QStringLiteral("gitStashMessageEdit"));
  m_stashMsgEdit->setPlaceholderText(tr("Optional stash message..."));
  m_stashMsgEdit->setAccessibleName(tr("Stash message"));

  m_stashUntrackedCheck = new QCheckBox(tr("Untracked"), m_createBar);
  m_stashUntrackedCheck->setObjectName(QStringLiteral("gitStashUntrackedCheck"));
  m_stashUntrackedCheck->setAccessibleName(tr("Include untracked files in stash"));

  m_stashKeepIndexCheck = new QCheckBox(tr("Keep Index"), m_createBar);
  m_stashKeepIndexCheck->setObjectName(QStringLiteral("gitStashKeepIndexCheck"));
  m_stashKeepIndexCheck->setAccessibleName(tr("Keep staged index changes when stashing"));

  m_stashPushBtn = new QPushButton(tr("Push Stash"), m_createBar);
  m_stashPushBtn->setObjectName(QStringLiteral("gitStashPushBtn"));
  m_stashPushBtn->setAccessibleName(tr("Save current changes to a new Git stash"));
  connect(m_stashPushBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    m_powerOps->stashPush(m_repoRoot, m_stashMsgEdit->text().trimmed(),
                          m_stashUntrackedCheck->isChecked(), m_stashKeepIndexCheck->isChecked());
  });

  stashCreateRow->addWidget(new QLabel(tr("Stash:"), m_createBar));
  stashCreateRow->addWidget(m_stashMsgEdit, 1);
  stashCreateRow->addWidget(m_stashUntrackedCheck);
  stashCreateRow->addWidget(m_stashKeepIndexCheck);
  stashCreateRow->addWidget(m_stashPushBtn);
  leftLay->addWidget(m_createBar);

  m_actionsBar = new QWidget(leftPane);
  m_actionsBar->setObjectName(QStringLiteral("gitStashActionsBar"));
  m_actionsBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  auto* stashActionsRow = new QHBoxLayout(m_actionsBar);
  stashActionsRow->setContentsMargins(0, 0, 0, 0);
  stashActionsRow->setSpacing(4);

  m_stashApplyBtn = new QPushButton(tr("Apply"), m_actionsBar);
  m_stashApplyBtn->setObjectName(QStringLiteral("gitStashApplyBtn"));
  m_stashApplyBtn->setAccessibleName(tr("Apply selected Git stash"));
  connect(m_stashApplyBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_powerOps->stashApply(m_repoRoot, selectedStashSelector());
  });

  m_stashPopBtn = new QPushButton(tr("Pop"), m_actionsBar);
  m_stashPopBtn->setObjectName(QStringLiteral("gitStashPopBtn"));
  m_stashPopBtn->setAccessibleName(tr("Apply and remove selected Git stash"));
  connect(m_stashPopBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_powerOps->stashPop(m_repoRoot, selectedStashSelector());
  });

  m_stashDropBtn = new QPushButton(tr("Drop"), m_actionsBar);
  m_stashDropBtn->setObjectName(QStringLiteral("gitStashDropBtn"));
  m_stashDropBtn->setAccessibleName(tr("Permanently drop selected Git stash"));
  connect(m_stashDropBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    const QString sel = selectedStashSelector();
    const auto ans = QMessageBox::warning(
        this, tr("Drop Stash"), tr("Permanently drop stash '%1'?").arg(sel),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (ans == QMessageBox::Yes) m_powerOps->stashDrop(m_repoRoot, sel);
  });

  m_stashBranchBtn = new QPushButton(tr("Branch..."), m_actionsBar);
  m_stashBranchBtn->setObjectName(QStringLiteral("gitStashBranchBtn"));
  m_stashBranchBtn->setAccessibleName(tr("Create a new branch from selected Git stash"));
  connect(m_stashBranchBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    bool ok = false;
    const QString br = QInputDialog::getText(
        this, tr("Branch from Stash"), tr("New branch name:"), QLineEdit::Normal, QString(), &ok);
    if (ok && !br.trimmed().isEmpty()) {
      m_powerOps->stashBranch(m_repoRoot, br.trimmed(), selectedStashSelector());
    }
  });

  m_refreshBtn = new QPushButton(tr("Refresh"), m_actionsBar);
  m_refreshBtn->setObjectName(QStringLiteral("gitStashRefreshBtn"));
  m_refreshBtn->setAccessibleName(tr("Refresh Git stashes list"));
  connect(m_refreshBtn, &QPushButton::clicked, this, &GitStashesTab::refresh);

  stashActionsRow->addWidget(m_stashApplyBtn);
  stashActionsRow->addWidget(m_stashPopBtn);
  stashActionsRow->addWidget(m_stashDropBtn);
  stashActionsRow->addWidget(m_stashBranchBtn);
  stashActionsRow->addStretch(1);
  stashActionsRow->addWidget(m_refreshBtn);
  leftLay->addWidget(m_actionsBar);

  m_stashesTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("No stashes saved."); }, 0, 4, leftPane);
  m_stashesTable->setObjectName(QStringLiteral("gitStashesTable"));
  m_stashesTable->setAccessibleName(tr("Git stashes table"));
  m_stashesTable->setHorizontalHeaderLabels({tr("Stash"), tr("Branch"), tr("Summary"), tr("Date")});
  m_stashesTable->verticalHeader()->setVisible(false);
  m_stashesTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_stashesTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_stashesTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_stashesTable->setAlternatingRowColors(true);
  m_stashesTable->horizontalHeader()->setStretchLastSection(true);
  connect(m_stashesTable, &QTableWidget::cellClicked, this, [this](int, int) {
    if (!m_repoRoot.isEmpty()) m_powerOps->stashShowPatch(m_repoRoot, selectedStashSelector());
  });
  leftLay->addWidget(m_stashesTable, 1);

  // Right pane: stash patch preview.
  auto* rightPane = new QWidget(split);
  auto* rightLay = new QVBoxLayout(rightPane);
  rightLay->setContentsMargins(0, 0, 0, 0);
  rightLay->setSpacing(4);

  auto* previewHdr = new QLabel(tr("Stash Patch"), rightPane);
  previewHdr->setObjectName(QStringLiteral("gitStashPreviewLabel"));
  previewHdr->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  rightLay->addWidget(previewHdr);

  m_patchPreview = new QPlainTextEdit(rightPane);
  m_patchPreview->setObjectName(QStringLiteral("gitStashPatchPreviewEdit"));
  m_patchPreview->setAccessibleName(tr("Selected stash patch preview"));
  m_patchPreview->setReadOnly(true);
  m_patchPreview->setPlaceholderText(tr("Select a stash entry to inspect its patch..."));
  m_diffHighlighter = new GitDiffHighlighter(m_patchPreview->document());
  rightLay->addWidget(m_patchPreview, 1);

  split->addWidget(leftPane);
  split->addWidget(rightPane);
  split->setStretchFactor(0, 52);
  split->setStretchFactor(1, 48);
  root->addWidget(split, 1);

  m_statusLabel = new QLabel(tr("Ready"), this);
  m_statusLabel->setObjectName(QStringLiteral("gitStashesStatusLabel"));
  m_statusLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  m_statusLabel->setWordWrap(true);
  root->addWidget(m_statusLabel);
}

void GitStashesTab::setRepositoryRoot(const QString& repoRoot, bool loadNow) {
  ++m_generation;
  m_powerOps->cancelAll();
  m_refreshScheduled = false;
  m_stashListInFlight = false;
  m_repoRoot = repoRoot.trimmed();
  if (m_stashesTable) {
    const QSignalBlocker tableBlocker(m_stashesTable);
    std::optional<QSignalBlocker> selBlocker;
    if (auto* sel = m_stashesTable->selectionModel()) selBlocker.emplace(sel);
    m_stashesTable->setRowCount(0);
  }
  if (m_patchPreview) m_patchPreview->clear();
  if (m_repoRoot.isEmpty()) {
    setStatusText(tr("No Git repository open"));
    return;
  }
  if (loadNow) scheduleRefresh();
}

void GitStashesTab::scheduleRefresh() {
  if (m_repoRoot.isEmpty() || m_refreshScheduled) return;
  m_refreshScheduled = true;
  const uint64_t gen = m_generation;
  QTimer::singleShot(0, this, [this, gen]() {
    m_refreshScheduled = false;
    if (gen != m_generation || m_repoRoot.isEmpty()) return;
    refresh();
  });
}

void GitStashesTab::refresh() {
  if (m_repoRoot.isEmpty() || m_stashListInFlight) return;
  m_stashListInFlight = true;
  m_powerOps->stashList(m_repoRoot);
}

QString GitStashesTab::selectedStashSelector() const {
  if (!m_stashesTable) return QStringLiteral("stash@{0}");
  const int row = m_stashesTable->currentRow();
  if (row >= 0) {
    if (QTableWidgetItem* it = m_stashesTable->item(row, 0); it && !it->text().trimmed().isEmpty()) {
      return it->text().trimmed();
    }
  }
  return QStringLiteral("stash@{0}");
}

void GitStashesTab::setStatusText(const QString& text, bool isError) {
  m_statusIsError = isError;
  if (!m_statusLabel) return;
  const auto pal = core::ThemeManager::activePalette();
  m_statusLabel->setText(text);
  m_statusLabel->setStyleSheet(QStringLiteral("QLabel#gitStashesStatusLabel { color: %1; }")
                                   .arg(isError ? pal.errorHex : pal.mutedTextHex));
}

void GitStashesTab::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiF = core::ThemeManager::uiFont();
  const QFont codeF = core::ThemeManager::codeFont();
  const int rowH = (std::max)(22, QFontMetrics(codeF).height() + 6);
  if (m_stashesTable) {
    m_stashesTable->setFont(codeF);
    m_stashesTable->verticalHeader()->setDefaultSectionSize(rowH);
  }
  if (m_patchPreview) m_patchPreview->setFont(codeF);
  if (m_diffHighlighter) m_diffHighlighter->reloadStyle();
  if (m_statusLabel) {
    m_statusLabel->setFont(uiF);
    m_statusLabel->setStyleSheet(
        QStringLiteral("QLabel#gitStashesStatusLabel { color: %1; }")
            .arg(m_statusIsError ? pal.errorHex : pal.mutedTextHex));
  }
  setStyleSheet(QStringLiteral("QLabel#gitStashPreviewLabel { color: %1; font-weight: 500; }")
                    .arg(pal.mutedTextHex));
}

}  // namespace gridlock::ui
