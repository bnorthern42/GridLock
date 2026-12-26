/**
 * @file GitCommitInspectorWidget.cpp
 * @brief Implementation of GitDiffCodeView and split GitCommitInspectorWidget.
 */

#include "GitCommitInspectorWidget.hpp"
#include "DetachablePaneHost.hpp"
#include "GitDiffHighlighter.hpp"
#include "core/git/GitCommandSafety.hpp"
#include "core/git/GitProcessTeardown.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../widgets/EmptyStateItemView.hpp"

#include <QAbstractItemView>
#include <QDir>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMenu>
#include <QPaintEvent>
#include <QPainter>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QSizePolicy>
#include <QSpinBox>
#include <QSplitter>
#include <QTextBlock>
#include <QTextOption>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

constexpr qsizetype kMaxDiffBytes = 2 * 1024 * 1024;

class DiffGutterArea final : public QWidget {
 public:
  explicit DiffGutterArea(GitDiffCodeView* view) : QWidget(view), m_view(view) {}
  [[nodiscard]] QSize sizeHint() const override { return QSize(m_view->gutterWidth(), 0); }

 protected:
  void paintEvent(QPaintEvent* event) override { m_view->paintGutterEvent(event); }

 private:
  GitDiffCodeView* m_view = nullptr;
};

void stopProcess(QPointer<QProcess>& proc) {
  core::git::cancelGitProcessAsync(proc.data());
  proc = nullptr;
}

QProcessEnvironment gitEnv() {
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  core::git::applySafeGitEnvironment(env, true);
  return env;
}

QColor statusBadgeColor(QChar status, const core::ThemeManager::ThemePalette& pal) {
  switch (status.toLatin1()) {
    case 'A':
      return QColor(pal.successHex);
    case 'D':
      return QColor(pal.errorHex);
    case 'R':
    case 'C':
      return QColor(pal.infoHex);
    default:
      return QColor(pal.warningHex);
  }
}

int statusBadgeBoxPx() {
  return (std::max)(16, QFontMetrics(core::ThemeManager::uiFont()).height());
}

QIcon makeStatusBadgeIcon(QChar status, const core::ThemeManager::ThemePalette& pal, int boxPx = 0) {
  const int box = boxPx > 0 ? boxPx : statusBadgeBoxPx();
  QPixmap px(box * 2, box * 2);
  px.setDevicePixelRatio(2.0);
  px.fill(Qt::transparent);
  QPainter p(&px);
  p.setRenderHint(QPainter::Antialiasing, true);
  const QColor bg = statusBadgeColor(status, pal);
  const QRectF r(1.0, 1.0, static_cast<qreal>(box - 2), static_cast<qreal>(box - 2));
  p.setPen(Qt::NoPen);
  p.setBrush(bg);
  p.drawRoundedRect(r, 3.0, 3.0);
  QFont f = core::ThemeManager::codeFont();
  const qreal basePt = f.pointSizeF() > 0.0 ? f.pointSizeF() : 9.0;
  f.setPointSizeF((std::max)(7.5, basePt - 1.5));
  f.setBold(true);
  p.setFont(f);
  p.setPen(QColor(pal.contrastTextFor(bg.name())));
  p.drawText(r, Qt::AlignCenter, QString(status));
  return QIcon(px);
}

}  // namespace

// ---------------------------------------------------------------------------
// GitDiffCodeView
// ---------------------------------------------------------------------------

GitDiffCodeView::GitDiffCodeView(QWidget* parent) : QPlainTextEdit(parent) {
  setObjectName(QStringLiteral("gitCommitDiffView"));
  setReadOnly(true);
  setLineWrapMode(QPlainTextEdit::NoWrap);
  setAccessibleName(tr("Commit unified diff viewer"));
  m_gutter = new DiffGutterArea(this);
  m_highlighter = new GitDiffHighlighter(document());
  m_highlighter->setPaintDiffBackgrounds(false);

  connect(this, &QPlainTextEdit::blockCountChanged, this,
          [this](int) { updateGutterWidth(); });
  connect(this, &QPlainTextEdit::updateRequest, this, &GitDiffCodeView::updateGutterRegion);

  reloadStyle();
}

void GitDiffCodeView::setUnifiedDiff(const QString& diffText) {
  m_lineNumbers.clear();
  const QStringList lines = diffText.split(QLatin1Char('\n'));
  m_lineNumbers.reserve(lines.size());

  static const QRegularExpression kHunkRe(
      QStringLiteral(R"(^@@ -(\d+)(?:,\d+)? \+(\d+)(?:,\d+)? @@)"));

  int oldLn = 0;
  int newLn = 0;
  bool inHunk = false;

  for (const QString& line : lines) {
    DiffLineNumbers info;
    if (line.startsWith(QStringLiteral("@@"))) {
      info.kind = QLatin1Char('@');
      const auto m = kHunkRe.match(line);
      if (m.hasMatch()) {
        oldLn = m.captured(1).toInt();
        newLn = m.captured(2).toInt();
        inHunk = true;
      }
    } else if (line.startsWith(QStringLiteral("diff --git ")) ||
               line.startsWith(QStringLiteral("index ")) ||
               line.startsWith(QStringLiteral("--- ")) ||
               line.startsWith(QStringLiteral("+++ "))) {
      info.kind = QLatin1Char('h');
      inHunk = false;
    } else if (inHunk && line.startsWith(QLatin1Char('+'))) {
      info.kind = QLatin1Char('+');
      info.newLine = newLn++;
    } else if (inHunk && line.startsWith(QLatin1Char('-'))) {
      info.kind = QLatin1Char('-');
      info.oldLine = oldLn++;
    } else if (inHunk) {
      info.kind = QLatin1Char(' ');
      info.oldLine = oldLn++;
      info.newLine = newLn++;
    } else {
      info.kind = QLatin1Char('h');
    }
    m_lineNumbers.push_back(info);
  }

  setPlainText(diffText);
  updateGutterWidth();
  applyDiffHighlighting();
  if (m_gutter) m_gutter->update();
}

void GitDiffCodeView::setSoftWrapEnabled(bool enabled) {
  setLineWrapMode(enabled ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
}

void GitDiffCodeView::setShowWhitespace(bool enabled) {
  QTextOption opt = document()->defaultTextOption();
  if (enabled) {
    opt.setFlags(opt.flags() | QTextOption::ShowTabsAndSpaces);
  } else {
    opt.setFlags(opt.flags() & ~QTextOption::ShowTabsAndSpaces);
  }
  document()->setDefaultTextOption(opt);
}

int GitDiffCodeView::gutterWidth() const {
  const int charW = QFontMetrics(font()).horizontalAdvance(QLatin1Char('9'));
  return 16 + charW * 10;  // 4 digits old + separator + 4 digits new + padding
}

void GitDiffCodeView::updateGutterWidth() { setViewportMargins(gutterWidth(), 0, 0, 0); }

void GitDiffCodeView::updateGutterRegion(const QRect& rect, int dy) {
  if (!m_gutter) return;
  if (dy != 0) {
    m_gutter->scroll(0, dy);
  } else {
    m_gutter->update(0, rect.y(), m_gutter->width(), rect.height());
  }
  if (rect.contains(viewport()->rect())) updateGutterWidth();
}

void GitDiffCodeView::resizeEvent(QResizeEvent* event) {
  QPlainTextEdit::resizeEvent(event);
  if (m_gutter) {
    const QRect cr = contentsRect();
    m_gutter->setGeometry(QRect(cr.left(), cr.top(), gutterWidth(), cr.height()));
  }
}

void GitDiffCodeView::paintGutterEvent(QPaintEvent* event) {
  if (!m_gutter) return;
  const auto pal = core::ThemeManager::activePalette();
  QPainter p(m_gutter);
  p.fillRect(event->rect(), QColor(pal.headerHex));
  p.setPen(QColor(pal.borderHex));
  p.drawLine(m_gutter->width() - 1, event->rect().top(), m_gutter->width() - 1,
             event->rect().bottom());

  p.setFont(font());
  const int halfW = (m_gutter->width() - 8) / 2;
  const int lineH = fontMetrics().height();

  // Subtle internal divider separating old and new line-number columns.
  QColor midDiv(pal.borderHex);
  midDiv.setAlpha(120);
  p.setPen(midDiv);
  p.drawLine(halfW + 3, event->rect().top(), halfW + 3, event->rect().bottom());

  QTextBlock block = firstVisibleBlock();
  int blockNumber = block.blockNumber();
  int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
  int bottom = top + qRound(blockBoundingRect(block).height());

  while (block.isValid() && top <= event->rect().bottom()) {
    if (block.isVisible() && bottom >= event->rect().top() &&
        blockNumber >= 0 && blockNumber < m_lineNumbers.size()) {
      const auto& ln = m_lineNumbers.at(blockNumber);
      p.setPen(QColor(pal.mutedTextHex));
      if (ln.oldLine > 0) {
        p.drawText(2, top, halfW - 2, lineH, Qt::AlignRight | Qt::AlignVCenter,
                   QString::number(ln.oldLine));
      }
      if (ln.newLine > 0) {
        p.drawText(halfW + 4, top, halfW - 2, lineH, Qt::AlignRight | Qt::AlignVCenter,
                   QString::number(ln.newLine));
      }
    }
    block = block.next();
    top = bottom;
    bottom = top + qRound(blockBoundingRect(block).height());
    ++blockNumber;
  }
}

void GitDiffCodeView::applyDiffHighlighting() {
  const auto pal = core::ThemeManager::activePalette();
  QColor addBg(pal.successHex);
  addBg.setAlpha(pal.isDark ? 48 : 34);
  QColor delBg(pal.errorHex);
  delBg.setAlpha(pal.isDark ? 52 : 34);
  QColor hunkBg(pal.infoHex);
  hunkBg.setAlpha(pal.isDark ? 46 : 30);
  QColor hdrBg(pal.surfaceHex);

  QList<QTextEdit::ExtraSelection> sels;
  QTextBlock block = document()->begin();
  int idx = 0;
  while (block.isValid() && idx < m_lineNumbers.size()) {
    const QChar kind = m_lineNumbers.at(idx).kind;
    if (kind == QLatin1Char('+') || kind == QLatin1Char('-') || kind == QLatin1Char('@') ||
        kind == QLatin1Char('h')) {
      QTextEdit::ExtraSelection sel;
      sel.cursor = QTextCursor(block);
      sel.format.setProperty(QTextFormat::FullWidthSelection, true);
      if (kind == QLatin1Char('+')) {
        sel.format.setBackground(addBg);
      } else if (kind == QLatin1Char('-')) {
        sel.format.setBackground(delBg);
      } else if (kind == QLatin1Char('@')) {
        sel.format.setBackground(hunkBg);
      } else {
        sel.format.setBackground(hdrBg);
      }
      sels.append(sel);
    }
    block = block.next();
    ++idx;
  }
  setExtraSelections(sels);
}

void GitDiffCodeView::reloadStyle() {
  setFont(core::ThemeManager::codeFont());
  if (m_highlighter) m_highlighter->reloadStyle();
  updateGutterWidth();
  applyDiffHighlighting();
  if (m_gutter) m_gutter->update();
}

// ---------------------------------------------------------------------------
// GitCommitInspectorWidget
// ---------------------------------------------------------------------------

QVector<GitCommitFileChange> GitCommitInspectorWidget::parseNameStatusOutput(
    const QString& stdoutText) {
  QVector<GitCommitFileChange> out;
  for (const QString& raw : stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    const QStringList cols = raw.split(QLatin1Char('\t'));
    if (cols.size() < 2) continue;
    GitCommitFileChange ch;
    const QString st = cols[0].trimmed();
    ch.status = st.isEmpty() ? QLatin1Char('M') : st.at(0);
    if ((ch.status == QLatin1Char('R') || ch.status == QLatin1Char('C')) && cols.size() >= 3) {
      ch.oldPath = cols[1].trimmed();
      ch.path = cols[2].trimmed();
    } else {
      ch.path = cols[1].trimmed();
    }
    if (!ch.path.isEmpty()) out.push_back(std::move(ch));
  }
  return out;
}

GitCommitInspectorWidget::GitCommitInspectorWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("GitCommitInspectorWidget"));

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(2);

  // Single compact summary + diff-controls bar:
  // [Left Pop Out] "Commit <sha>: <subject>" | Context: [3] [Wrap] [Whitespace] [Info]
  m_summaryBar = new QFrame(this);
  m_summaryBar->setObjectName(QStringLiteral("gitCommitSummaryBar"));
  m_summaryBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  m_summaryBar->setFocusPolicy(Qt::ClickFocus);
  m_summaryBar->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_summaryBar, &QFrame::customContextMenuRequested, this, [this](const QPoint& pos) {
    if (m_summaryBar) emit moveMenuRequested(m_summaryBar->mapToGlobal(pos));
  });
  auto* sumLay = new QHBoxLayout(m_summaryBar);
  sumLay->setContentsMargins(3, 0, 3, 0);
  sumLay->setSpacing(4);

  m_popOutBtn = DetachablePaneHost::createPopOutToolButton(
      m_summaryBar, QStringLiteral("gitInspectorPopOutBtn"), tr("Commit Diff Inspector"));

  m_summaryLabel = new QLabel(tr("Select a commit to inspect changed files and diffs."), m_summaryBar);
  m_summaryLabel->setObjectName(QStringLiteral("gitCommitSummaryLabel"));
  m_summaryLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  m_summaryLabel->setMinimumWidth(0);
  m_summaryLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  m_summaryLabel->setAccessibleName(tr("Selected commit summary"));

  auto* diffBarWidget = new QWidget(m_summaryBar);
  diffBarWidget->setObjectName(QStringLiteral("gitDiffControlsBar"));
  diffBarWidget->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  auto* diffBar = new QHBoxLayout(diffBarWidget);
  diffBar->setContentsMargins(0, 0, 0, 0);
  diffBar->setSpacing(4);
  diffBar->addWidget(new QLabel(tr("Context:"), diffBarWidget));
  m_contextSpin = new QSpinBox(diffBarWidget);
  m_contextSpin->setObjectName(QStringLiteral("gitDiffContextSpin"));
  m_contextSpin->setRange(0, 20);
  m_contextSpin->setValue(3);
  m_contextSpin->setAccessibleName(tr("Diff context line count"));
  connect(m_contextSpin, qOverload<int>(&QSpinBox::valueChanged), this, [this](int) {
    if (!m_currentSha.isEmpty()) fetchDiffForFile(m_selectedFile);
  });

  m_wrapBtn = new QPushButton(tr("Wrap"), diffBarWidget);
  m_wrapBtn->setObjectName(QStringLiteral("gitDiffWrapToggleBtn"));
  m_wrapBtn->setCheckable(true);
  m_wrapBtn->setAccessibleName(tr("Toggle soft word wrap in diff viewer"));
  connect(m_wrapBtn, &QPushButton::toggled, this,
          [this](bool on) { m_diffView->setSoftWrapEnabled(on); });

  m_wsBtn = new QPushButton(tr("Whitespace"), diffBarWidget);
  m_wsBtn->setObjectName(QStringLiteral("gitDiffWhitespaceToggleBtn"));
  m_wsBtn->setCheckable(true);
  m_wsBtn->setAccessibleName(tr("Toggle visible whitespace characters in diff viewer"));
  connect(m_wsBtn, &QPushButton::toggled, this,
          [this](bool on) { m_diffView->setShowWhitespace(on); });

  diffBar->addWidget(m_contextSpin);
  diffBar->addWidget(m_wrapBtn);
  diffBar->addWidget(m_wsBtn);

  m_infoToggleBtn = new QPushButton(tr("Info"), m_summaryBar);
  m_infoToggleBtn->setObjectName(QStringLiteral("gitCommitInfoToggleBtn"));
  m_infoToggleBtn->setCheckable(true);
  m_infoToggleBtn->setAccessibleName(tr("Toggle full commit metadata and notes"));
  connect(m_infoToggleBtn, &QPushButton::toggled, this, [this](bool on) {
    if (m_metadataPane) m_metadataPane->setVisible(on);
  });

  sumLay->addWidget(m_popOutBtn);
  sumLay->addWidget(m_summaryLabel, 1);
  sumLay->addWidget(diffBarWidget);
  sumLay->addWidget(m_infoToggleBtn);
  root->addWidget(m_summaryBar);

  m_metadataPane = new QPlainTextEdit(this);
  m_metadataPane->setObjectName(QStringLiteral("gitCommitMetadataPane"));
  m_metadataPane->setReadOnly(true);
  m_metadataPane->setVisible(false);
  m_metadataPane->setMaximumHeight(
      (std::max)(110, QFontMetrics(core::ThemeManager::codeFont()).lineSpacing() * 7 + 16));
  m_metadataPane->setAccessibleName(tr("Full commit metadata and notes"));
  root->addWidget(m_metadataPane);

  // Horizontal splitter: left changed files, right diff viewer
  auto* split = new QSplitter(Qt::Horizontal, this);
  split->setObjectName(QStringLiteral("gitCommitInspectorSplitter"));
  split->setChildrenCollapsible(false);

  auto* leftPane = new QWidget(split);
  auto* leftLay = new QVBoxLayout(leftPane);
  leftLay->setContentsMargins(0, 0, 0, 0);
  leftLay->setSpacing(3);

  m_changesCountLabel = new QLabel(tr("0 changes:"), leftPane);
  m_changesCountLabel->setObjectName(QStringLiteral("gitCommitChangesCountLabel"));
  m_changesCountLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  leftLay->addWidget(m_changesCountLabel);

  m_filesList = new EmptyStateItemView<QListWidget>(
      []() { return QObject::tr("No changed files."); }, leftPane);
  m_filesList->setObjectName(QStringLiteral("gitCommitFilesList"));
  m_filesList->setSelectionMode(QAbstractItemView::SingleSelection);
  m_filesList->setContextMenuPolicy(Qt::CustomContextMenu);
  const int initBadgePx = statusBadgeBoxPx();
  m_filesList->setIconSize(QSize(initBadgePx, initBadgePx));
  m_filesList->setAccessibleName(tr("Changed files in selected commit"));
  connect(m_filesList, &QListWidget::currentRowChanged, this, [this](int row) {
    if (row < 0 || m_currentSha.isEmpty()) return;
    if (row == 0) {
      m_selectedFile.clear();
      fetchDiffForFile(QString());
    } else if (row - 1 < m_changes.size()) {
      m_selectedFile = m_changes.at(row - 1).path;
      fetchDiffForFile(m_selectedFile);
    }
  });
  connect(m_filesList, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
    if (item && m_filesList) openChangedFileAtRow(m_filesList->row(item));
  });
  connect(m_filesList, &QListWidget::customContextMenuRequested, this,
          &GitCommitInspectorWidget::showFilesContextMenu);
  leftLay->addWidget(m_filesList, 1);

  auto* rightPane = new QWidget(split);
  auto* rightLay = new QVBoxLayout(rightPane);
  rightLay->setContentsMargins(0, 0, 0, 0);
  rightLay->setSpacing(0);

  m_diffView = new GitDiffCodeView(rightPane);
  rightLay->addWidget(m_diffView, 1);

  split->addWidget(leftPane);
  split->addWidget(rightPane);
  split->setStretchFactor(0, 28);
  split->setStretchFactor(1, 72);
  root->addWidget(split, 1);

  reloadStyle();
}

GitCommitInspectorWidget::~GitCommitInspectorWidget() {
  ++m_generation;
  m_metaProc = nullptr;
  m_filesProc = nullptr;
  m_diffProc = nullptr;
  core::git::stopAndReapChildGitProcesses(this);
}

void GitCommitInspectorWidget::cancelAllProcesses() {
  stopProcess(m_metaProc);
  stopProcess(m_filesProc);
  stopProcess(m_diffProc);
}

QString GitCommitInspectorWidget::resolveWorkingTreeFilePath(int row, bool* isDeletedOut) const {
  if (isDeletedOut) *isDeletedOut = false;
  if (m_repoRoot.isEmpty() || row <= 0 || (row - 1) >= m_changes.size()) return {};
  const auto& ch = m_changes.at(row - 1);
  if (ch.status == QLatin1Char('D')) {
    if (isDeletedOut) *isDeletedOut = true;
    return {};
  }
  const QString absPath = QDir(m_repoRoot).filePath(ch.path);
  if (!QFileInfo::exists(absPath)) {
    if (isDeletedOut) *isDeletedOut = true;
    return {};
  }
  return absPath;
}

void GitCommitInspectorWidget::openChangedFileAtRow(int row) {
  bool isDeleted = false;
  const QString absPath = resolveWorkingTreeFilePath(row, &isDeleted);
  if (!absPath.isEmpty() && !isDeleted) {
    emit openFileRequested(absPath);
  }
}

void GitCommitInspectorWidget::showFilesContextMenu(const QPoint& pos) {
  if (!m_filesList) return;
  QListWidgetItem* item = m_filesList->itemAt(pos);
  if (!item) return;
  const int row = m_filesList->row(item);
  if (row <= 0 || (row - 1) >= m_changes.size()) return;
  m_filesList->setCurrentRow(row);

  bool isDeleted = false;
  const QString absPath = resolveWorkingTreeFilePath(row, &isDeleted);

  QMenu menu(this);
  menu.setToolTipsVisible(true);
  QAction* openAct = menu.addAction(tr("Open in Editor"));
  openAct->setObjectName(QStringLiteral("gitCommitInspectorOpenInEditorAction"));
  if (!absPath.isEmpty() && !isDeleted) {
    connect(openAct, &QAction::triggered, this, [this, absPath]() {
      emit openFileRequested(absPath);
    });
  } else {
    openAct->setEnabled(false);
    openAct->setToolTip(tr("File was deleted or does not exist in the working tree."));
  }
  menu.exec(m_filesList->viewport()->mapToGlobal(pos));
}

void GitCommitInspectorWidget::clear() {
  ++m_generation;
  cancelAllProcesses();
  m_repoRoot.clear();
  m_currentSha.clear();
  m_selectedFile.clear();
  m_changes.clear();
  m_summaryLabel->setText(tr("Select a commit to inspect changed files and diffs."));
  m_metadataPane->clear();
  m_changesCountLabel->setText(tr("0 changes:"));
  m_filesList->clear();
  m_diffView->setUnifiedDiff(QString());
}

void GitCommitInspectorWidget::inspectCommit(const QString& repoRoot,
                                             const QString& fullSha,
                                             const QString& shortSha,
                                             const QString& subject) {
  ++m_generation;
  cancelAllProcesses();
  m_repoRoot = repoRoot.trimmed();
  m_currentSha = fullSha.trimmed();
  m_selectedFile.clear();
  m_changes.clear();
  m_filesList->clear();
  m_diffView->setUnifiedDiff(QString());

  if (m_repoRoot.isEmpty() || !core::git::isValidGitRefOrSha(m_currentSha)) {
    clear();
    return;
  }

  m_summaryLabel->setText(tr("Commit %1: %2").arg(shortSha, subject));
  fetchCommitMetadata();
  fetchChangedFiles();
  fetchDiffForFile(QString());
}

void GitCommitInspectorWidget::fetchCommitMetadata() {
  const uint64_t gen = m_generation;
  auto* proc = new QProcess(this);
  m_metaProc = proc;
  proc->setWorkingDirectory(m_repoRoot);
  proc->setProcessEnvironment(gitEnv());
  core::git::attachGitProcessTimeout(proc, 15000, [this, proc]() {
    if (m_metaProc == proc) m_metaProc = nullptr;
  });
  connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [this, proc, gen](int code, QProcess::ExitStatus st) {
            const QByteArray raw = proc->readAllStandardOutput();
            proc->deleteLater();
            if (m_metaProc == proc) m_metaProc = nullptr;
            if (gen != m_generation) return;
            if (st == QProcess::NormalExit && code == 0) {
              m_metadataPane->setPlainText(QString::fromUtf8(raw).trimmed());
            }
          });
  connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError errCode) {
    if (errCode == QProcess::FailedToStart || proc->state() == QProcess::NotRunning) {
      if (m_metaProc == proc) m_metaProc = nullptr;
      proc->deleteLater();
    }
  });
  proc->start(
      QStringLiteral("git"),
      core::git::buildHardenedGitArgs(
          {QStringLiteral("show"), QStringLiteral("--no-patch"), QStringLiteral("--show-notes"),
           QStringLiteral("--format=Commit:    %H%nParents:   %P%nAuthor:    %an <%ae> (%ai)%nCommitter: %cn <%ce> (%ci)%n%n%B%nNotes:%n%N"),
           m_currentSha, QStringLiteral("--")},
          false));
  proc->closeWriteChannel();
}

void GitCommitInspectorWidget::fetchChangedFiles() {
  const uint64_t gen = m_generation;
  auto* proc = new QProcess(this);
  m_filesProc = proc;
  proc->setWorkingDirectory(m_repoRoot);
  proc->setProcessEnvironment(gitEnv());
  core::git::attachGitProcessTimeout(proc, 15000, [this, proc]() {
    if (m_filesProc == proc) m_filesProc = nullptr;
  });
  connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [this, proc, gen](int code, QProcess::ExitStatus st) {
            const QByteArray raw = proc->readAllStandardOutput();
            proc->deleteLater();
            if (m_filesProc == proc) m_filesProc = nullptr;
            if (gen != m_generation || st != QProcess::NormalExit || code != 0) return;

            m_changes = parseNameStatusOutput(QString::fromUtf8(raw));
            m_changesCountLabel->setText(
                m_changes.size() == 1 ? tr("1 change:") : tr("%1 changes:").arg(m_changes.size()));
            const auto pal = core::ThemeManager::activePalette();
            m_filesList->blockSignals(true);
            m_filesList->clear();
            auto* allItem = new QListWidgetItem(tr("All changed files (%1)").arg(m_changes.size()));
            m_filesList->addItem(allItem);
            for (const auto& ch : m_changes) {
              const QString label = ch.oldPath.isEmpty()
                                        ? ch.path
                                        : QStringLiteral("%1 -> %2").arg(ch.oldPath, ch.path);
              auto* item = new QListWidgetItem(makeStatusBadgeIcon(ch.status, pal), label);
              m_filesList->addItem(item);
            }
            m_filesList->setCurrentRow(0);
            m_filesList->blockSignals(false);
          });
  connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError errCode) {
    if (errCode == QProcess::FailedToStart || proc->state() == QProcess::NotRunning) {
      if (m_filesProc == proc) m_filesProc = nullptr;
      proc->deleteLater();
    }
  });
  proc->start(QStringLiteral("git"),
              core::git::buildHardenedGitArgs(
                  {QStringLiteral("diff-tree"), QStringLiteral("--no-commit-id"),
                   QStringLiteral("--name-status"), QStringLiteral("-r"), QStringLiteral("--root"),
                   QStringLiteral("-M"), m_currentSha, QStringLiteral("--")},
                  false));
  proc->closeWriteChannel();
}

void GitCommitInspectorWidget::fetchDiffForFile(const QString& filePath) {
  stopProcess(m_diffProc);
  if (m_repoRoot.isEmpty() || !core::git::isValidGitRefOrSha(m_currentSha)) return;

  const uint64_t gen = m_generation;
  auto* proc = new QProcess(this);
  m_diffProc = proc;
  proc->setWorkingDirectory(m_repoRoot);
  proc->setProcessEnvironment(gitEnv());
  core::git::attachGitProcessTimeout(proc, 15000, [this, proc]() {
    if (m_diffProc == proc) m_diffProc = nullptr;
  });
  connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [this, proc, gen](int code, QProcess::ExitStatus st) {
            QByteArray raw = proc->readAllStandardOutput();
            if (raw.size() > kMaxDiffBytes) raw.truncate(kMaxDiffBytes);
            proc->deleteLater();
            if (m_diffProc == proc) m_diffProc = nullptr;
            if (gen != m_generation) return;
            if (st == QProcess::NormalExit && code == 0) {
              m_diffView->setUnifiedDiff(QString::fromUtf8(raw));
            } else {
              m_diffView->setUnifiedDiff(tr("(Unable to load diff for selected commit.)"));
            }
          });
  connect(proc, &QProcess::errorOccurred, this, [this, proc, gen](QProcess::ProcessError errCode) {
    if (errCode == QProcess::FailedToStart || proc->state() == QProcess::NotRunning) {
      if (m_diffProc == proc) m_diffProc = nullptr;
      proc->deleteLater();
      if (gen == m_generation && m_diffView) {
        m_diffView->setUnifiedDiff(tr("(Unable to start git for diff.)"));
      }
    }
  });
  QStringList args = {QStringLiteral("show"),
                      QStringLiteral("--no-color"),
                      QStringLiteral("--format="),
                      QStringLiteral("-U%1").arg(m_contextSpin ? m_contextSpin->value() : 3)};
  args.append(core::git::gitReadOnlyDiffFlags());
  args << m_currentSha << QStringLiteral("--");
  if (!filePath.trimmed().isEmpty()) {
    args << filePath.trimmed();
  }
  proc->start(QStringLiteral("git"), core::git::buildHardenedGitArgs(args, false));
  proc->closeWriteChannel();
}

void GitCommitInspectorWidget::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont codeF = core::ThemeManager::codeFont();
  const int badgePx = statusBadgeBoxPx();
  if (m_metadataPane) {
    m_metadataPane->setFont(codeF);
    m_metadataPane->setMaximumHeight((std::max)(110, QFontMetrics(codeF).lineSpacing() * 7 + 16));
  }
  if (m_filesList) {
    m_filesList->setIconSize(QSize(badgePx, badgePx));
    for (int i = 0; i < m_changes.size() && (i + 1) < m_filesList->count(); ++i) {
      if (QListWidgetItem* item = m_filesList->item(i + 1)) {
        item->setIcon(makeStatusBadgeIcon(m_changes.at(i).status, pal, badgePx));
      }
    }
  }
  if (m_diffView) m_diffView->reloadStyle();

  setStyleSheet(QStringLiteral(
      "QFrame#gitCommitSummaryBar { background-color: %1; border: none; border-bottom: 1px solid %2; }"
      "QLabel#gitCommitSummaryLabel { color: %3; font-weight: 500; }"
      "QLabel#gitCommitChangesCountLabel { color: %4; font-weight: 500; }"
      "QListWidget#gitCommitFilesList { background-color: %5; color: %3; border: 1px solid %2; }"
      "QPlainTextEdit#gitCommitMetadataPane { background-color: %5; color: %3; border: 1px solid %2; }"
      "QPlainTextEdit#gitCommitDiffView { background-color: %5; color: %3; border: 1px solid %2; padding: 0px; }")
                    .arg(pal.headerHex, pal.borderHex, pal.textHex, pal.mutedTextHex, pal.canvasHex));
}

}  // namespace gridlock::ui
