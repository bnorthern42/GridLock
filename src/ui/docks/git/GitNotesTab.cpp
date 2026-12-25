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
  root->setContentsMargins(6, 6, 6, 6);
  root->setSpacing(6);

  // Row 1: namespace selector, target commit, and refresh.
  auto* row1 = new QHBoxLayout();
  row1->setContentsMargins(0, 0, 0, 0);
  row1->setSpacing(6);

  row1->addWidget(new QLabel(tr("Namespace:"), this));
  m_namespaceCombo = new QComboBox(this);
  m_namespaceCombo->setObjectName(QStringLiteral("gitNotesNamespaceCombo"));
  m_namespaceCombo->setEditable(true);
  m_namespaceCombo->addItem(QStringLiteral("commits"));
  m_namespaceCombo->setAccessibleName(tr("Git notes namespace"));
  m_namespaceCombo->setToolTip(tr("Notes ref namespace (for example: commits, reviews, ci)"));
  connect(m_namespaceCombo, &QComboBox::currentTextChanged, this, [this](const QString&) {
    if (!m_repoRoot.isEmpty()) m_service->listNotes(m_repoRoot, currentNamespace());
  });
  row1->addWidget(m_namespaceCombo);

  row1->addWidget(new QLabel(tr("Commit:"), this));
  m_commitEdit = new QLineEdit(QStringLiteral("HEAD"), this);
  m_commitEdit->setObjectName(QStringLiteral("gitNotesCommitEdit"));
  m_commitEdit->setAccessibleName(tr("Target commit hash"));
  m_commitEdit->setPlaceholderText(tr("HEAD or commit hash"));
  connect(m_commitEdit, &QLineEdit::returnPressed, this, [this]() {
    if (!m_repoRoot.isEmpty()) {
      m_service->showNote(m_repoRoot, m_commitEdit->text().trimmed(), currentNamespace());
    }
  });
  row1->addWidget(m_commitEdit, 1);

  m_refreshBtn = new QPushButton(tr("Refresh"), this);
  m_refreshBtn->setObjectName(QStringLiteral("gitNotesRefreshBtn"));
  m_refreshBtn->setAccessibleName(tr("Refresh Git notes"));
  connect(m_refreshBtn, &QPushButton::clicked, this, &GitNotesTab::refreshAll);
  row1->addWidget(m_refreshBtn);
  root->addLayout(row1);

  // Row 2a: note editing actions; Row 2b: remote sync.
  auto* row2 = new QHBoxLayout();
  row2->setContentsMargins(0, 0, 0, 0);
  row2->setSpacing(5);

  m_addSaveBtn = new QPushButton(tr("Save Note"), this);
  m_addSaveBtn->setObjectName(QStringLiteral("gitNotesSaveBtn"));
  m_addSaveBtn->setAccessibleName(tr("Save Git note for target commit"));
  m_addSaveBtn->setToolTip(tr("Add or overwrite the note on the target commit (-f)"));
  connect(m_addSaveBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    m_service->addNote(m_repoRoot, m_commitEdit->text().trimmed(), m_noteEditor->toPlainText(),
                       true, currentNamespace());
  });
  row2->addWidget(m_addSaveBtn);

  m_appendBtn = new QPushButton(tr("Append"), this);
  m_appendBtn->setObjectName(QStringLiteral("gitNotesAppendBtn"));
  m_appendBtn->setAccessibleName(tr("Append text to target commit Git note"));
  m_appendBtn->setToolTip(tr("Append editor text as a new paragraph to the target commit note"));
  connect(m_appendBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    m_service->appendNote(m_repoRoot, m_commitEdit->text().trimmed(), m_noteEditor->toPlainText(),
                          currentNamespace());
  });
  row2->addWidget(m_appendBtn);

  m_copyBtn = new QPushButton(tr("Copy To..."), this);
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
  row2->addWidget(m_copyBtn);

  m_removeBtn = new QPushButton(tr("Remove"), this);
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
  row2->addWidget(m_removeBtn);

  m_pruneBtn = new QPushButton(tr("Prune"), this);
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
  row2->addWidget(m_pruneBtn);
  row2->addStretch(1);
  root->addLayout(row2);

  auto* remoteRow = new QHBoxLayout();
  remoteRow->setContentsMargins(0, 0, 0, 0);
  remoteRow->setSpacing(5);
  remoteRow->addWidget(new QLabel(tr("Remote:"), this));

  m_remoteEdit = new QLineEdit(QStringLiteral("origin"), this);
  m_remoteEdit->setObjectName(QStringLiteral("gitNotesRemoteEdit"));
  m_remoteEdit->setAccessibleName(tr("Git remote name for notes sync"));
  const QFontMetrics uiFm(core::ThemeManager::uiFont());
  m_remoteEdit->setMaximumWidth(
      (std::max)(120, uiFm.horizontalAdvance(QStringLiteral("upstream-origin")) + 24));
  remoteRow->addWidget(m_remoteEdit);

  m_fetchBtn = new QPushButton(tr("Fetch Notes"), this);
  m_fetchBtn->setObjectName(QStringLiteral("gitNotesFetchBtn"));
  m_fetchBtn->setAccessibleName(tr("Fetch Git notes from remote"));
  connect(m_fetchBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    m_service->fetchNotes(m_repoRoot, m_remoteEdit->text().trimmed(), currentNamespace());
  });
  remoteRow->addWidget(m_fetchBtn);

  m_pushBtn = new QPushButton(tr("Push Notes"), this);
  m_pushBtn->setObjectName(QStringLiteral("gitNotesPushBtn"));
  m_pushBtn->setAccessibleName(tr("Push Git notes to remote"));
  connect(m_pushBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    m_service->pushNotes(m_repoRoot, m_remoteEdit->text().trimmed(), currentNamespace());
  });
  remoteRow->addWidget(m_pushBtn);
  remoteRow->addStretch(1);
  root->addLayout(remoteRow);

  // Main splitter: notes list on left, note editor on right.
  auto* splitter = new QSplitter(Qt::Horizontal, this);
  m_notesTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("No Git notes in this namespace. Enter a note and click Save Note."); },
      0, 2, splitter);
  m_notesTable->setObjectName(QStringLiteral("gitNotesTable"));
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

  m_noteEditor = new QPlainTextEdit(splitter);
  m_noteEditor->setObjectName(QStringLiteral("gitNotesEditor"));
  m_noteEditor->setPlaceholderText(tr("Enter or edit Git note content for the selected commit..."));
  m_noteEditor->setAccessibleName(tr("Git note message editor"));

  splitter->addWidget(m_notesTable);
  splitter->addWidget(m_noteEditor);
  splitter->setStretchFactor(0, 2);
  splitter->setStretchFactor(1, 3);
  root->addWidget(splitter, 1);

  m_statusLabel = new QLabel(tr("Ready"), this);
  m_statusLabel->setObjectName(QStringLiteral("gitNotesStatusLabel"));
  m_statusLabel->setWordWrap(true);
  root->addWidget(m_statusLabel);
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
        (std::max)(120, QFontMetrics(uiF).horizontalAdvance(QStringLiteral("upstream-origin")) + 24));
  }
  if (m_statusLabel) {
    m_statusLabel->setFont(uiF);
    m_statusLabel->setStyleSheet(
        QStringLiteral("QLabel#gitNotesStatusLabel { color: %1; }").arg(pal.mutedTextHex));
  }
}

}  // namespace gridlock::ui
