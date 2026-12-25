/**
 * @file GitNotesTab.cpp
 * @brief Implementation of the Git Notes tab wired to async GitNotesService.
 */

#include "GitNotesTab.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../widgets/EmptyStateItemView.hpp"

#include <QComboBox>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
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

namespace gridlock::ui {

GitNotesTab::GitNotesTab(QWidget* parent)
    : QWidget(parent), m_service(new core::git::GitNotesService(this)) {
  setObjectName(QStringLiteral("GitNotesTab"));
  setupUi();
  reloadStyle();

  connect(m_service, &core::git::GitNotesService::refsListed, this,
          [this](quint64, const QStringList& refs, const core::git::GitNotesOpResult& res) {
            m_refsInFlight = false;
            if (!res.ok || !m_namespaceCombo) return;
            const QString cur = currentNamespace();
            QSignalBlocker guard(m_namespaceCombo);
            m_namespaceCombo->clear();
            m_namespaceCombo->addItem(QStringLiteral("commits"));
            for (const QString& fullRef : refs) {
              QString shortNs = fullRef;
              if (shortNs.startsWith(QStringLiteral("refs/notes/"))) {
                shortNs = shortNs.mid(11);
              }
              if (m_namespaceCombo->findText(shortNs) < 0) {
                m_namespaceCombo->addItem(shortNs);
              }
            }
            const int idx = m_namespaceCombo->findText(cur);
            if (idx >= 0) {
              m_namespaceCombo->setCurrentIndex(idx);
            } else if (!cur.isEmpty()) {
              m_namespaceCombo->setCurrentText(cur);
            }
          });

  connect(m_service, &core::git::GitNotesService::notesListed, this,
          [this](quint64, const QVector<core::git::GitNoteEntry>& entries,
                 const core::git::GitNotesOpResult& res) {
            m_listInFlight = false;
            if (!m_notesTable) return;
            m_notesTable->setRowCount(0);
            if (!res.ok) {
              setStatusText(res.errorMessage, true);
              return;
            }
            for (const auto& e : entries) {
              const int row = m_notesTable->rowCount();
              m_notesTable->insertRow(row);
              auto* commitItem = new QTableWidgetItem(e.objectHash.left(12));
              commitItem->setData(Qt::UserRole, e.objectHash);
              commitItem->setToolTip(e.objectHash);
              auto* blobItem = new QTableWidgetItem(e.noteBlobHash.left(12));
              blobItem->setToolTip(e.noteBlobHash);
              m_notesTable->setItem(row, 0, commitItem);
              m_notesTable->setItem(row, 1, blobItem);
            }
            setStatusText(tr("%1 note(s) in %2").arg(entries.size()).arg(res.ref));
          });

  connect(m_service, &core::git::GitNotesService::noteShown, this,
          [this](quint64, const QString& commitHash, const QString& text,
                 const core::git::GitNotesOpResult& res) {
            if (!m_noteEditor) return;
            if (res.ok) {
              m_noteEditor->setPlainText(text);
              setStatusText(tr("Loaded note for %1 (%2)").arg(commitHash.left(12), res.ref));
            } else if (res.notFound) {
              m_noteEditor->clear();
              setStatusText(tr("No note attached to %1 in %2").arg(commitHash.left(12), res.ref));
            } else {
              setStatusText(res.errorMessage, true);
            }
          });

  connect(m_service, &core::git::GitNotesService::noteModified, this,
          [this](quint64, const QString& op, const core::git::GitNotesOpResult& res) {
            if (!res.ok) {
              setStatusText(res.errorMessage, true);
              return;
            }
            setStatusText(tr("git notes %1 succeeded (%2)").arg(op, res.ref));
            refreshAll();
          });

  connect(m_service, &core::git::GitNotesService::notesSynced, this,
          [this](quint64, const QString& op, const core::git::GitNotesOpResult& res) {
            if (!res.ok) {
              const QString prefix = res.conflict ? tr("Conflict during %1: ").arg(op) : QString();
              setStatusText(prefix + res.errorMessage, true);
              return;
            }
            setStatusText(tr("git notes %1 completed (%2)").arg(op, res.ref));
            if (op == QLatin1String("fetch")) refreshAll();
          });
}

void GitNotesTab::setupUi() {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(4, 2, 4, 2);
  root->setSpacing(3);

  // Horizontal splitter: left = ref/sync bar + notes table, right = commit/edit bar + note editor.
  auto* splitter = new QSplitter(Qt::Horizontal, this);
  splitter->setObjectName(QStringLiteral("gitNotesSplitter"));
  splitter->setChildrenCollapsible(false);

  // --- Left pane: Namespace, Refresh, Remote Sync + Notes table ---
  auto* leftPane = new QWidget(splitter);
  auto* leftLay = new QVBoxLayout(leftPane);
  leftLay->setContentsMargins(0, 0, 0, 0);
  leftLay->setSpacing(3);

  m_listBar = new QWidget(leftPane);
  m_listBar->setObjectName(QStringLiteral("gitNotesListBar"));
  m_listBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  auto* listRow = new QHBoxLayout(m_listBar);
  listRow->setContentsMargins(0, 0, 0, 0);
  listRow->setSpacing(4);

  listRow->addWidget(new QLabel(tr("Ref:"), m_listBar));
  m_namespaceCombo = new QComboBox(m_listBar);
  m_namespaceCombo->setObjectName(QStringLiteral("gitNotesNamespaceCombo"));
  m_namespaceCombo->setEditable(true);
  m_namespaceCombo->addItem(QStringLiteral("commits"));
  m_namespaceCombo->setMinimumWidth(80);
  m_namespaceCombo->setAccessibleName(tr("Git notes namespace"));
  m_namespaceCombo->setToolTip(tr("Notes ref namespace (for example: commits, reviews, ci)"));
  connect(m_namespaceCombo, &QComboBox::currentTextChanged, this, [this](const QString&) {
    if (!m_repoRoot.isEmpty()) m_service->listNotes(m_repoRoot, currentNamespace());
  });
  listRow->addWidget(m_namespaceCombo);

  m_refreshBtn = new QPushButton(tr("Refresh"), m_listBar);
  m_refreshBtn->setObjectName(QStringLiteral("gitNotesRefreshBtn"));
  m_refreshBtn->setAccessibleName(tr("Refresh Git notes"));
  connect(m_refreshBtn, &QPushButton::clicked, this, &GitNotesTab::refreshAll);
  listRow->addWidget(m_refreshBtn);

  listRow->addWidget(new QLabel(tr("Remote:"), m_listBar));
  m_remoteEdit = new QLineEdit(QStringLiteral("origin"), m_listBar);
  m_remoteEdit->setObjectName(QStringLiteral("gitNotesRemoteEdit"));
  m_remoteEdit->setAccessibleName(tr("Git remote name for notes sync"));
  m_remoteEdit->setMinimumWidth(56);
  const QFontMetrics uiFm(core::ThemeManager::uiFont());
  m_remoteEdit->setMaximumWidth(
      (std::max)(88, uiFm.horizontalAdvance(QStringLiteral("origin-up")) + 20));
  listRow->addWidget(m_remoteEdit);

  m_fetchBtn = new QPushButton(tr("Fetch"), m_listBar);
  m_fetchBtn->setObjectName(QStringLiteral("gitNotesFetchBtn"));
  m_fetchBtn->setToolTip(tr("Fetch Git notes from remote"));
  m_fetchBtn->setAccessibleName(tr("Fetch Git notes from remote"));
  connect(m_fetchBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    m_service->fetchNotes(m_repoRoot, m_remoteEdit->text().trimmed(), currentNamespace());
  });
  listRow->addWidget(m_fetchBtn);

  m_pushBtn = new QPushButton(tr("Push"), m_listBar);
  m_pushBtn->setObjectName(QStringLiteral("gitNotesPushBtn"));
  m_pushBtn->setToolTip(tr("Push Git notes to remote"));
  m_pushBtn->setAccessibleName(tr("Push Git notes to remote"));
  connect(m_pushBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    m_service->pushNotes(m_repoRoot, m_remoteEdit->text().trimmed(), currentNamespace());
  });
  listRow->addWidget(m_pushBtn);

  m_statusLabel = new QLabel(tr("Ready"), m_listBar);
  m_statusLabel->setObjectName(QStringLiteral("gitNotesStatusLabel"));
  m_statusLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  m_statusLabel->setMinimumWidth(0);
  listRow->addWidget(m_statusLabel, 1);
  leftLay->addWidget(m_listBar);

  m_notesTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("No Git notes in this namespace. Enter a note and click Save Note."); },
      0, 2, leftPane);
  m_notesTable->setObjectName(QStringLiteral("gitNotesTable"));
  m_notesTable->setAccessibleName(tr("Git notes table"));
  m_notesTable->setHorizontalHeaderLabels({tr("Commit"), tr("Note Object")});
  m_notesTable->verticalHeader()->setVisible(false);
  m_notesTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_notesTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_notesTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_notesTable->setAlternatingRowColors(true);
  m_notesTable->horizontalHeader()->setStretchLastSection(true);
  connect(m_notesTable, &QTableWidget::cellActivated, this, [this](int row, int) {
    if (QTableWidgetItem* it = m_notesTable->item(row, 0)) {
      const QString fullHash = it->data(Qt::UserRole).toString();
      if (!fullHash.isEmpty()) focusCommitNote(fullHash);
    }
  });
  connect(m_notesTable, &QTableWidget::cellClicked, this, [this](int row, int) {
    if (QTableWidgetItem* it = m_notesTable->item(row, 0)) {
      const QString fullHash = it->data(Qt::UserRole).toString();
      if (!fullHash.isEmpty()) focusCommitNote(fullHash);
    }
  });
  leftLay->addWidget(m_notesTable, 1);

  // --- Right pane: Target commit + editing actions + Note editor ---
  auto* rightPane = new QWidget(splitter);
  auto* rightLay = new QVBoxLayout(rightPane);
  rightLay->setContentsMargins(0, 0, 0, 0);
  rightLay->setSpacing(3);

  m_editorBar = new QWidget(rightPane);
  m_editorBar->setObjectName(QStringLiteral("gitNotesEditorBar"));
  m_editorBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  auto* editRow = new QHBoxLayout(m_editorBar);
  editRow->setContentsMargins(0, 0, 0, 0);
  editRow->setSpacing(4);

  editRow->addWidget(new QLabel(tr("Commit:"), m_editorBar));
  m_commitEdit = new QLineEdit(QStringLiteral("HEAD"), m_editorBar);
  m_commitEdit->setObjectName(QStringLiteral("gitNotesCommitEdit"));
  m_commitEdit->setAccessibleName(tr("Target commit hash"));
  m_commitEdit->setPlaceholderText(tr("HEAD or commit hash"));
  m_commitEdit->setMinimumWidth(80);
  connect(m_commitEdit, &QLineEdit::returnPressed, this, [this]() {
    if (!m_repoRoot.isEmpty()) {
      m_service->showNote(m_repoRoot, m_commitEdit->text().trimmed(), currentNamespace());
    }
  });
  editRow->addWidget(m_commitEdit, 1);

  m_addSaveBtn = new QPushButton(tr("Save Note"), m_editorBar);
  m_addSaveBtn->setObjectName(QStringLiteral("gitNotesSaveBtn"));
  m_addSaveBtn->setAccessibleName(tr("Save Git note for target commit"));
  m_addSaveBtn->setToolTip(tr("Add or overwrite the note on the target commit (-f)"));
  connect(m_addSaveBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    m_service->addNote(m_repoRoot, m_commitEdit->text().trimmed(), m_noteEditor->toPlainText(),
                       true, currentNamespace());
  });
  editRow->addWidget(m_addSaveBtn);

  m_appendBtn = new QPushButton(tr("Append"), m_editorBar);
  m_appendBtn->setObjectName(QStringLiteral("gitNotesAppendBtn"));
  m_appendBtn->setAccessibleName(tr("Append text to target commit Git note"));
  m_appendBtn->setToolTip(tr("Append editor text as a new paragraph to the target commit note"));
  connect(m_appendBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    m_service->appendNote(m_repoRoot, m_commitEdit->text().trimmed(), m_noteEditor->toPlainText(),
                          currentNamespace());
  });
  editRow->addWidget(m_appendBtn);

  m_copyBtn = new QPushButton(tr("Copy To..."), m_editorBar);
  m_copyBtn->setObjectName(QStringLiteral("gitNotesCopyBtn"));
  m_copyBtn->setAccessibleName(tr("Copy Git note to another commit"));
  connect(m_copyBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    bool ok = false;
    const QString dest = QInputDialog::getText(
        this, tr("Copy Git Note"), tr("Destination commit hash or ref:"), QLineEdit::Normal,
        QStringLiteral("HEAD"), &ok);
    if (!ok || dest.trimmed().isEmpty()) return;
    m_service->copyNote(m_repoRoot, m_commitEdit->text().trimmed(), dest.trimmed(), true,
                        currentNamespace());
  });
  editRow->addWidget(m_copyBtn);

  m_removeBtn = new QPushButton(tr("Remove"), m_editorBar);
  m_removeBtn->setObjectName(QStringLiteral("gitNotesRemoveBtn"));
  m_removeBtn->setAccessibleName(tr("Remove Git note from target commit"));
  connect(m_removeBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    const QString target = m_commitEdit->text().trimmed();
    const auto ans = QMessageBox::warning(
        this, tr("Remove Git Note"),
        tr("Remove the note attached to '%1' in namespace '%2'?").arg(target, currentNamespace()),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (ans != QMessageBox::Yes) return;
    m_service->removeNote(m_repoRoot, target, currentNamespace());
  });
  editRow->addWidget(m_removeBtn);

  m_pruneBtn = new QPushButton(tr("Prune"), m_editorBar);
  m_pruneBtn->setObjectName(QStringLiteral("gitNotesPruneBtn"));
  m_pruneBtn->setAccessibleName(tr("Prune unreachable Git notes"));
  connect(m_pruneBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    const auto ans = QMessageBox::warning(
        this, tr("Prune Git Notes"),
        tr("Remove notes for unreachable/deleted objects in namespace '%1'?").arg(currentNamespace()),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (ans != QMessageBox::Yes) return;
    m_service->pruneNotes(m_repoRoot, currentNamespace());
  });
  editRow->addWidget(m_pruneBtn);
  rightLay->addWidget(m_editorBar);

  m_noteEditor = new QPlainTextEdit(rightPane);
  m_noteEditor->setObjectName(QStringLiteral("gitNotesEditor"));
  m_noteEditor->setPlaceholderText(tr("Enter or edit Git note content for the selected commit..."));
  m_noteEditor->setAccessibleName(tr("Git note message editor"));
  rightLay->addWidget(m_noteEditor, 1);

  splitter->addWidget(leftPane);
  splitter->addWidget(rightPane);
  splitter->setStretchFactor(0, 46);
  splitter->setStretchFactor(1, 54);
  root->addWidget(splitter, 1);
}

void GitNotesTab::setRepositoryRoot(const QString& repoRoot, bool loadNow) {
  ++m_generation;
  m_repoRoot = repoRoot.trimmed();
  m_service->cancelAll();
  m_refreshScheduled = false;
  m_refsInFlight = false;
  m_listInFlight = false;
  if (m_notesTable) m_notesTable->setRowCount(0);
  if (m_noteEditor) m_noteEditor->clear();
  if (m_repoRoot.isEmpty()) {
    setStatusText(tr("No Git repository open"));
    return;
  }
  if (loadNow) scheduleRefresh();
}

void GitNotesTab::scheduleRefresh() {
  if (m_repoRoot.isEmpty() || m_refreshScheduled) return;
  m_refreshScheduled = true;
  const uint64_t gen = m_generation;
  QTimer::singleShot(0, this, [this, gen]() {
    m_refreshScheduled = false;
    if (gen != m_generation || m_repoRoot.isEmpty()) return;
    refreshAll();
  });
}

void GitNotesTab::focusCommitNote(const QString& commitHash, const QString& ref) {
  if (!ref.trimmed().isEmpty() && m_namespaceCombo) {
    QSignalBlocker guard(m_namespaceCombo);
    QString shortNs = ref.trimmed();
    if (shortNs.startsWith(QStringLiteral("refs/notes/"))) shortNs = shortNs.mid(11);
    if (m_namespaceCombo->findText(shortNs) < 0) m_namespaceCombo->addItem(shortNs);
    m_namespaceCombo->setCurrentText(shortNs);
  }
  if (m_commitEdit && !commitHash.trimmed().isEmpty()) {
    m_commitEdit->setText(commitHash.trimmed());
  }
  if (!m_repoRoot.isEmpty() && !commitHash.trimmed().isEmpty()) {
    m_service->showNote(m_repoRoot, commitHash.trimmed(), currentNamespace());
  }
}

void GitNotesTab::refreshAll() {
  if (m_repoRoot.isEmpty()) return;
  if (!m_refsInFlight) {
    m_refsInFlight = true;
    m_service->listRefs(m_repoRoot);
  }
  if (!m_listInFlight) {
    m_listInFlight = true;
    m_service->listNotes(m_repoRoot, currentNamespace());
  }
  if (m_commitEdit && !m_commitEdit->text().trimmed().isEmpty()) {
    m_service->showNote(m_repoRoot, m_commitEdit->text().trimmed(), currentNamespace());
  }
}

QString GitNotesTab::currentNamespace() const {
  if (!m_namespaceCombo) return QStringLiteral("commits");
  const QString txt = m_namespaceCombo->currentText().trimmed();
  return txt.isEmpty() ? QStringLiteral("commits") : txt;
}

void GitNotesTab::setStatusText(const QString& text, bool isError) {
  if (!m_statusLabel) return;
  const auto pal = core::ThemeManager::activePalette();
  m_statusLabel->setText(text);
  m_statusLabel->setStyleSheet(QStringLiteral("QLabel#gitNotesStatusLabel { color: %1; }")
                                   .arg(isError ? pal.errorHex : pal.mutedTextHex));
}

void GitNotesTab::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiF = core::ThemeManager::uiFont();
  const QFont codeF = core::ThemeManager::codeFont();
  const int rowH = (std::max)(22, QFontMetrics(codeF).height() + 6);
  if (m_notesTable) {
    m_notesTable->setFont(codeF);
    m_notesTable->verticalHeader()->setDefaultSectionSize(rowH);
  }
  if (m_noteEditor) m_noteEditor->setFont(codeF);
  if (m_remoteEdit) {
    m_remoteEdit->setMaximumWidth(
        (std::max)(88, QFontMetrics(uiF).horizontalAdvance(QStringLiteral("origin-up")) + 20));
  }
  if (m_statusLabel) {
    m_statusLabel->setFont(uiF);
    m_statusLabel->setStyleSheet(
        QStringLiteral("QLabel#gitNotesStatusLabel { color: %1; }").arg(pal.mutedTextHex));
  }
}

}  // namespace gridlock::ui
