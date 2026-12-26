/**
 * @file GitConflictResolverDialog.cpp
 * @brief Implementation of GitConflictResolverDialog for interactive merge conflict resolution.
 */

#include "GitConflictResolverDialog.hpp"
#include "GitDiffHighlighter.hpp"
#include "../../../core/git/GitCommandSafety.hpp"
#include "../../../core/git/GitProcessTeardown.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QScreen>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextEdit>
#include <QTextFormat>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

constexpr qint64 kMaxConflictFileBytes = 4 * 1024 * 1024;

}  // namespace

GitConflictResolverDialog::GitConflictResolverDialog(const QString& repoRoot,
                                                     const QString& relativeFilePath,
                                                     QWidget* parent)
    : QDialog(parent),
      m_repoRoot(repoRoot.trimmed()),
      m_relPath(relativeFilePath.trimmed()),
      m_absPath(m_repoRoot.isEmpty() ? m_relPath : QDir(m_repoRoot).filePath(m_relPath)) {
  setObjectName(QStringLiteral("GitConflictResolverDialog"));
  setWindowTitle(tr("Resolve Merge Conflicts - %1").arg(m_relPath));

  if (QScreen* scr = screen()) {
    const QRect avail = scr->availableGeometry();
    resize((std::min)(900, avail.width() * 4 / 5), (std::min)(660, avail.height() * 4 / 5));
  } else {
    resize(820, 600);
  }

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(10, 10, 10, 10);
  root->setSpacing(6);

  // Header row: file path, conflict counter, Prev/Next
  auto* hdrRow = new QHBoxLayout();
  hdrRow->setSpacing(6);
  m_fileLabel = new QLabel(m_relPath, this);
  m_fileLabel->setObjectName(QStringLiteral("gitConflictFileLabel"));
  m_fileLabel->setAccessibleName(tr("Conflicted file path"));
  m_fileLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);

  m_counterLabel = new QLabel(tr("0 conflicts"), this);
  m_counterLabel->setObjectName(QStringLiteral("gitConflictCounterLabel"));
  m_counterLabel->setAccessibleName(tr("Remaining conflict counter"));

  m_prevBtn = new QPushButton(tr("Previous Conflict"), this);
  m_prevBtn->setObjectName(QStringLiteral("gitConflictPrevBtn"));
  m_prevBtn->setAccessibleName(tr("Jump to previous conflict block"));
  connect(m_prevBtn, &QPushButton::clicked, this, [this]() { navigateConflict(-1); });

  m_nextBtn = new QPushButton(tr("Next Conflict"), this);
  m_nextBtn->setObjectName(QStringLiteral("gitConflictNextBtn"));
  m_nextBtn->setAccessibleName(tr("Jump to next conflict block"));
  connect(m_nextBtn, &QPushButton::clicked, this, [this]() { navigateConflict(1); });

  hdrRow->addWidget(m_fileLabel, 1);
  hdrRow->addWidget(m_counterLabel);
  hdrRow->addWidget(m_prevBtn);
  hdrRow->addWidget(m_nextBtn);
  root->addLayout(hdrRow);

  // Per-hunk resolution row
  auto* hunkRow = new QHBoxLayout();
  hunkRow->setSpacing(6);
  hunkRow->addWidget(new QLabel(tr("Current Hunk:"), this));

  m_oursBtn = new QPushButton(tr("Accept Ours"), this);
  m_oursBtn->setObjectName(QStringLiteral("gitConflictAcceptOursBtn"));
  m_oursBtn->setAccessibleName(tr("Accept current branch changes for this conflict block"));
  connect(m_oursBtn, &QPushButton::clicked, this,
          [this]() { applyChoiceToCurrent(core::git::ConflictChoice::AcceptOurs); });

  m_theirsBtn = new QPushButton(tr("Accept Theirs"), this);
  m_theirsBtn->setObjectName(QStringLiteral("gitConflictAcceptTheirsBtn"));
  m_theirsBtn->setAccessibleName(tr("Accept incoming branch changes for this conflict block"));
  connect(m_theirsBtn, &QPushButton::clicked, this,
          [this]() { applyChoiceToCurrent(core::git::ConflictChoice::AcceptTheirs); });

  m_bothBtn = new QPushButton(tr("Accept Both"), this);
  m_bothBtn->setObjectName(QStringLiteral("gitConflictAcceptBothBtn"));
  m_bothBtn->setAccessibleName(tr("Keep both ours and theirs changes for this conflict block"));
  connect(m_bothBtn, &QPushButton::clicked, this,
          [this]() { applyChoiceToCurrent(core::git::ConflictChoice::AcceptBoth); });

  hunkRow->addWidget(m_oursBtn);
  hunkRow->addWidget(m_theirsBtn);
  hunkRow->addWidget(m_bothBtn);
  hunkRow->addStretch(1);
  root->addLayout(hunkRow);

  // Per-file bulk resolution row
  auto* fileRow = new QHBoxLayout();
  fileRow->setSpacing(6);
  fileRow->addWidget(new QLabel(tr("Entire File:"), this));

  m_allOursBtn = new QPushButton(tr("Accept All Ours"), this);
  m_allOursBtn->setObjectName(QStringLiteral("gitConflictAllOursBtn"));
  m_allOursBtn->setAccessibleName(tr("Accept ours for all conflicts in this file"));
  connect(m_allOursBtn, &QPushButton::clicked, this,
          [this]() { applyChoiceToAll(core::git::ConflictChoice::AcceptOurs); });

  m_allTheirsBtn = new QPushButton(tr("Accept All Theirs"), this);
  m_allTheirsBtn->setObjectName(QStringLiteral("gitConflictAllTheirsBtn"));
  m_allTheirsBtn->setAccessibleName(tr("Accept theirs for all conflicts in this file"));
  connect(m_allTheirsBtn, &QPushButton::clicked, this,
          [this]() { applyChoiceToAll(core::git::ConflictChoice::AcceptTheirs); });

  m_allBothBtn = new QPushButton(tr("Accept All Both"), this);
  m_allBothBtn->setObjectName(QStringLiteral("gitConflictAllBothBtn"));
  m_allBothBtn->setAccessibleName(tr("Keep both sides for all conflicts in this file"));
  connect(m_allBothBtn, &QPushButton::clicked, this,
          [this]() { applyChoiceToAll(core::git::ConflictChoice::AcceptBoth); });

  fileRow->addWidget(m_allOursBtn);
  fileRow->addWidget(m_allTheirsBtn);
  fileRow->addWidget(m_allBothBtn);
  fileRow->addStretch(1);
  root->addLayout(fileRow);

  // Highlighted conflict editor (read-only preview or edit in main editor)
  m_editorView = new QPlainTextEdit(this);
  m_editorView->setObjectName(QStringLiteral("gitConflictEditorView"));
  m_editorView->setReadOnly(true);
  m_editorView->setLineWrapMode(QPlainTextEdit::NoWrap);
  m_editorView->setAccessibleName(tr("Merge conflict preview with highlighted markers"));
  m_highlighter = new GitDiffHighlighter(m_editorView->document());
  root->addWidget(m_editorView, 1);

  // Footer actions row
  auto* actRow = new QHBoxLayout();
  actRow->setSpacing(6);

  m_openEditorBtn = new QPushButton(tr("Open in Editor"), this);
  m_openEditorBtn->setObjectName(QStringLiteral("gitConflictOpenEditorBtn"));
  m_openEditorBtn->setAccessibleName(tr("Open conflicted file in main editor for manual edits"));
  connect(m_openEditorBtn, &QPushButton::clicked, this, [this]() {
    if (!m_absPath.isEmpty()) emit openFileRequested(m_absPath);
  });

  m_reloadBtn = new QPushButton(tr("Reload from Disk"), this);
  m_reloadBtn->setObjectName(QStringLiteral("gitConflictReloadBtn"));
  m_reloadBtn->setAccessibleName(tr("Reload file contents from disk"));
  connect(m_reloadBtn, &QPushButton::clicked, this, &GitConflictResolverDialog::reloadFromDisk);

  m_stageBtn = new QPushButton(tr("Mark Resolved && Stage"), this);
  m_stageBtn->setObjectName(QStringLiteral("gitConflictMarkResolvedBtn"));
  m_stageBtn->setAccessibleName(tr("Stage resolved file with git add"));
  connect(m_stageBtn, &QPushButton::clicked, this, &GitConflictResolverDialog::onMarkResolvedAndStage);

  actRow->addWidget(m_openEditorBtn);
  actRow->addWidget(m_reloadBtn);
  actRow->addStretch(1);
  actRow->addWidget(m_stageBtn);
  root->addLayout(actRow);

  m_statusLabel = new QLabel(tr("Review conflict blocks or open the file in the editor."), this);
  m_statusLabel->setObjectName(QStringLiteral("gitConflictStatusLabel"));
  m_statusLabel->setAccessibleName(tr("Conflict resolver status message"));
  m_statusLabel->setWordWrap(true);
  root->addWidget(m_statusLabel);

  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
  buttons->setObjectName(QStringLiteral("gitConflictButtonBox"));
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  root->addWidget(buttons);

  reloadStyle();
  auto& tm = core::ThemeManager::instance();
  connect(&tm, &core::ThemeManager::themeChanged, this, [this](const QString&) { reloadStyle(); });
  connect(&tm, &core::ThemeManager::themeModeChanged, this, [this](bool) { reloadStyle(); });

  reloadFromDisk();
}

GitConflictResolverDialog::~GitConflictResolverDialog() {
  ++m_stageGeneration;
  m_stageProc = nullptr;
  core::git::stopAndReapChildGitProcesses(this);
}

void GitConflictResolverDialog::reloadFromDisk() {
  const QFileInfo fi(m_absPath);
  if (fi.exists() && fi.size() > kMaxConflictFileBytes) {
    m_editorView->clear();
    m_conflicts.clear();
    m_currentIndex = -1;
    setStatusMessage(tr("'%1' exceeds 4 MiB preview limit. Click Open in Editor to resolve manually.")
                         .arg(m_relPath),
                     true);
    refreshConflictState();
    return;
  }
  QFile f(m_absPath);
  if (!f.open(QIODevice::ReadOnly)) {
    m_editorView->clear();
    m_conflicts.clear();
    m_currentIndex = -1;
    setStatusMessage(tr("Could not read '%1': %2").arg(m_relPath, f.errorString()), true);
    refreshConflictState();
    return;
  }
  const QString content = QString::fromUtf8(f.read(kMaxConflictFileBytes));
  m_editorView->setPlainText(content);
  setStatusMessage(tr("Loaded '%1' from disk.").arg(m_relPath), false);
  refreshConflictState();
}

void GitConflictResolverDialog::refreshConflictState() {
  const QString text = m_editorView ? m_editorView->toPlainText() : QString();
  m_conflicts = core::git::GitConflictResolver::parseConflicts(text);
  const int total = static_cast<int>(m_conflicts.size());
  if (total == 0) {
    m_currentIndex = -1;
    m_counterLabel->setText(tr("All conflicts resolved"));
    updateActiveConflictHighlight();
  } else {
    if (m_currentIndex < 0 || m_currentIndex >= total) m_currentIndex = 0;
    m_counterLabel->setText(tr("Conflict %1 / %2").arg(m_currentIndex + 1).arg(total));
    scrollToConflict(m_currentIndex);
  }

  const bool hasConflicts = total > 0;
  const bool multiConflicts = total > 1;
  const bool fileExists = !m_absPath.isEmpty() && QFileInfo::exists(m_absPath);
  const bool canStage = !m_repoRoot.isEmpty() && !m_relPath.isEmpty();

  m_prevBtn->setEnabled(multiConflicts);
  m_prevBtn->setToolTip(multiConflicts ? tr("Jump to previous conflict block")
                                       : tr("Multiple conflicts are required to jump between blocks."));
  m_nextBtn->setEnabled(multiConflicts);
  m_nextBtn->setToolTip(multiConflicts ? tr("Jump to next conflict block")
                                       : tr("Multiple conflicts are required to jump between blocks."));

  const QString noConflictsTip = tr("No unresolved conflict blocks remain.");
  m_oursBtn->setEnabled(hasConflicts);
  m_oursBtn->setToolTip(hasConflicts ? tr("Keep current branch changes for the active conflict block") : noConflictsTip);
  m_theirsBtn->setEnabled(hasConflicts);
  m_theirsBtn->setToolTip(hasConflicts ? tr("Keep incoming branch changes for the active conflict block") : noConflictsTip);
  m_bothBtn->setEnabled(hasConflicts);
  m_bothBtn->setToolTip(hasConflicts ? tr("Keep both sides for the active conflict block") : noConflictsTip);
  m_allOursBtn->setEnabled(hasConflicts);
  m_allOursBtn->setToolTip(hasConflicts ? tr("Accept current branch changes for every conflict in this file") : noConflictsTip);
  m_allTheirsBtn->setEnabled(hasConflicts);
  m_allTheirsBtn->setToolTip(hasConflicts ? tr("Accept incoming branch changes for every conflict in this file") : noConflictsTip);
  m_allBothBtn->setEnabled(hasConflicts);
  m_allBothBtn->setToolTip(hasConflicts ? tr("Keep both sides for every conflict in this file") : noConflictsTip);

  m_openEditorBtn->setEnabled(fileExists);
  m_openEditorBtn->setToolTip(fileExists ? tr("Open file in the main editor for manual edits")
                                         : tr("Conflicted file does not exist on disk."));
  m_stageBtn->setEnabled(canStage);
  m_stageBtn->setToolTip(canStage ? tr("Save and stage this file with git add")
                                  : tr("Open a Git repository to stage resolved files."));
  updateDynamicLabelColors();
}

void GitConflictResolverDialog::navigateConflict(int delta) {
  const int total = static_cast<int>(m_conflicts.size());
  if (total <= 0) return;
  m_currentIndex = (m_currentIndex + delta + total) % total;
  m_counterLabel->setText(tr("Conflict %1 / %2").arg(m_currentIndex + 1).arg(total));
  scrollToConflict(m_currentIndex);
}

void GitConflictResolverDialog::scrollToConflict(int index) {
  if (!m_editorView || index < 0 || index >= m_conflicts.size()) return;
  const QTextBlock block = m_editorView->document()->findBlockByNumber(m_conflicts.at(index).startLine);
  if (!block.isValid()) return;
  QTextCursor cur(block);
  m_editorView->setTextCursor(cur);
  m_editorView->centerCursor();
  updateActiveConflictHighlight();
}

void GitConflictResolverDialog::updateActiveConflictHighlight() {
  if (!m_editorView) return;
  if (m_currentIndex < 0 || m_currentIndex >= m_conflicts.size()) {
    m_editorView->setExtraSelections({});
    return;
  }
  const auto pal = core::ThemeManager::activePalette();
  QColor activeBand(pal.accentHex);
  activeBand.setAlpha(pal.isDark ? 42 : 28);
  const auto& blk = m_conflicts.at(m_currentIndex);
  QList<QTextEdit::ExtraSelection> sels;
  for (int ln = blk.startLine; ln <= blk.endLine; ++ln) {
    const QTextBlock tb = m_editorView->document()->findBlockByNumber(ln);
    if (!tb.isValid()) continue;
    QTextEdit::ExtraSelection sel;
    sel.cursor = QTextCursor(tb);
    sel.format.setProperty(QTextFormat::FullWidthSelection, true);
    sel.format.setBackground(activeBand);
    sels.append(sel);
  }
  m_editorView->setExtraSelections(sels);
}

void GitConflictResolverDialog::setStatusMessage(const QString& text, bool isError) {
  m_statusIsError = isError;
  if (m_statusLabel) m_statusLabel->setText(text);
  updateDynamicLabelColors();
}

void GitConflictResolverDialog::updateDynamicLabelColors() {
  const auto pal = core::ThemeManager::activePalette();
  if (m_counterLabel) {
    const QString counterHex = m_conflicts.isEmpty() ? pal.successHex : pal.warningHex;
    m_counterLabel->setStyleSheet(
        QStringLiteral("QLabel#gitConflictCounterLabel { color: %1; font-weight: 700; }")
            .arg(counterHex));
  }
  if (m_statusLabel) {
    m_statusLabel->setStyleSheet(
        QStringLiteral("QLabel#gitConflictStatusLabel { color: %1; }")
            .arg(m_statusIsError ? pal.errorHex : pal.mutedTextHex));
  }
}

void GitConflictResolverDialog::applyChoiceToCurrent(core::git::ConflictChoice choice) {
  if (!m_editorView || m_currentIndex < 0 || m_currentIndex >= m_conflicts.size()) return;
  const QString updated = core::git::GitConflictResolver::resolveConflictAt(
      m_editorView->toPlainText(), m_currentIndex, choice);
  QString err;
  if (!core::git::GitConflictResolver::writeResolvedFile(m_absPath, updated, &err)) {
    setStatusMessage(tr("Failed to save '%1': %2").arg(m_relPath, err), true);
    return;
  }
  m_editorView->setPlainText(updated);
  setStatusMessage(tr("Applied resolution to conflict hunk and saved file."), false);
  refreshConflictState();
}

void GitConflictResolverDialog::applyChoiceToAll(core::git::ConflictChoice choice) {
  if (!m_editorView || m_conflicts.isEmpty()) return;
  const QString updated = core::git::GitConflictResolver::resolveAllConflicts(
      m_editorView->toPlainText(), choice);
  QString err;
  if (!core::git::GitConflictResolver::writeResolvedFile(m_absPath, updated, &err)) {
    setStatusMessage(tr("Failed to save '%1': %2").arg(m_relPath, err), true);
    return;
  }
  m_editorView->setPlainText(updated);
  setStatusMessage(tr("Resolved all conflicts in '%1' and saved file.").arg(m_relPath), false);
  refreshConflictState();
}

void GitConflictResolverDialog::onMarkResolvedAndStage() {
  if (m_repoRoot.isEmpty() || m_relPath.isEmpty() || m_stageProc != nullptr) return;
  const QString currentText = m_editorView ? m_editorView->toPlainText() : QString();
  if (core::git::GitConflictResolver::hasConflictMarkers(currentText)) {
    const auto ans = QMessageBox::warning(
        this, tr("Conflict Markers Remain"),
        tr("'%1' still contains unresolved Git conflict markers.\n\nStage this file anyway?")
            .arg(m_relPath),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (ans != QMessageBox::Yes) return;
  }

  ++m_stageGeneration;
  const uint64_t gen = m_stageGeneration;
  auto* proc = new QProcess(this);
  m_stageProc = proc;
  if (m_stageBtn) m_stageBtn->setEnabled(false);
  proc->setWorkingDirectory(m_repoRoot);
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  core::git::applySafeGitEnvironment(env, true);
  proc->setProcessEnvironment(env);
  core::git::attachGitProcessTimeout(proc, 15000, [this, proc, gen]() {
    if (m_stageProc == proc) m_stageProc = nullptr;
    if (gen != m_stageGeneration) return;
    if (m_stageBtn) m_stageBtn->setEnabled(true);
    setStatusMessage(tr("git add timed out for '%1'.").arg(m_relPath), true);
  });

  connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [this, proc, gen](int code, QProcess::ExitStatus st) {
            const QString err = QString::fromUtf8(proc->readAllStandardError()).trimmed();
            if (m_stageProc == proc) m_stageProc = nullptr;
            proc->deleteLater();
            if (gen != m_stageGeneration) return;
            if (st == QProcess::NormalExit && code == 0) {
              setStatusMessage(tr("Marked '%1' as resolved and staged.").arg(m_relPath), false);
              emit fileResolvedAndStaged(m_relPath);
              accept();
            } else {
              if (m_stageBtn) m_stageBtn->setEnabled(true);
              setStatusMessage(tr("Failed to stage '%1': %2").arg(m_relPath, err), true);
            }
          });
  connect(proc, &QProcess::errorOccurred, this,
          [this, proc, gen](QProcess::ProcessError errCode) {
            const QString err = proc->errorString();
            if (errCode == QProcess::FailedToStart || proc->state() == QProcess::NotRunning) {
              if (m_stageProc == proc) m_stageProc = nullptr;
              proc->deleteLater();
            }
            if (gen != m_stageGeneration) return;
            if (m_stageBtn) m_stageBtn->setEnabled(true);
            setStatusMessage(tr("Failed to start git add: %1").arg(err), true);
          });
  proc->start(QStringLiteral("git"),
              core::git::buildHardenedGitArgs(
                  {QStringLiteral("add"), QStringLiteral("--"), m_relPath}, false));
  proc->closeWriteChannel();
}

void GitConflictResolverDialog::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiF = core::ThemeManager::uiFont();
  const QFont codeF = core::ThemeManager::codeFont();
  const QString uiStack = core::ThemeManager::uiFontCssStack();
  const QString codeStack = core::ThemeManager::codeFontCssStack();
  const qreal baseUiPt = uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0;
  const qreal baseCodePt = codeF.pointSizeF() > 0.0 ? codeF.pointSizeF() : 9.0;
  const QString uiPt = QString::number((std::max)(8.0, baseUiPt), 'f', 1);
  const QString codePt = QString::number((std::max)(8.0, baseCodePt), 'f', 1);
  const int ctrlH = (std::max)(22, QFontMetrics(uiF).height() + 6);

  if (m_editorView) m_editorView->setFont(codeF);
  if (m_highlighter) m_highlighter->reloadStyle();

  setStyleSheet(QStringLiteral(
      "QDialog#GitConflictResolverDialog { background-color: %1; color: %2; font-family: %7; font-size: %9pt; }"
      "QDialog#GitConflictResolverDialog > QPushButton, "
      "QDialogButtonBox#gitConflictButtonBox QPushButton { background-color: %3; color: %2; border: 1px solid %4; "
      "  border-radius: 3px; padding: 2px 9px; min-height: %11px; font-family: %7; font-size: %9pt; font-weight: 600; }"
      "QDialog#GitConflictResolverDialog > QPushButton:hover, "
      "QDialogButtonBox#gitConflictButtonBox QPushButton:hover { background-color: %5; border-color: %6; }"
      "QDialog#GitConflictResolverDialog > QPushButton:pressed, "
      "QDialogButtonBox#gitConflictButtonBox QPushButton:pressed { background-color: %4; border-color: %6; }"
      "QDialog#GitConflictResolverDialog > QPushButton:focus, "
      "QDialogButtonBox#gitConflictButtonBox QPushButton:focus { border: 1.5px solid %6; outline: none; }"
      "QDialog#GitConflictResolverDialog > QPushButton:disabled, "
      "QDialogButtonBox#gitConflictButtonBox QPushButton:disabled { background-color: %12; color: %13; border-color: %4; }"
      "QPlainTextEdit#gitConflictEditorView { background-color: %14; color: %2; border: 1px solid %4; "
      "  border-radius: 3px; font-family: %8; font-size: %10pt; }"
      "QPlainTextEdit#gitConflictEditorView:focus { border: 1.5px solid %6; }"
      "QLabel#gitConflictFileLabel { color: %2; font-weight: 700; }")
                    .arg(pal.canvasHex, pal.textHex, pal.surfaceHex, pal.borderHex,
                         pal.hoverHex, pal.accentHex, uiStack, codeStack, uiPt)
                    .arg(codePt)
                    .arg(ctrlH)
                    .arg(pal.disabledBgHex, pal.disabledTextHex, pal.inputHex));
  updateDynamicLabelColors();
  updateActiveConflictHighlight();
}

}  // namespace gridlock::ui
