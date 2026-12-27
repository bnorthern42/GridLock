/**
 * @file SourceCodeViewGitMenu.cpp
 * @brief Context-aware right-click `Git` submenu, async single-line blame inspection,
 *        commit hash clipboard copy, hunk navigation, and async file staging for `SourceCodeView`.
 */

#include "SourceCodeView.hpp"

#include <algorithm>
#include <cmath>

#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ShortcutManager.hpp"

#include "GitGutterPopovers.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QtAwesome.h>

#include <QClipboard>
#include <QCoreApplication>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMainWindow>
#include <QMenu>
#include <QPointer>
#include <QStatusBar>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>

namespace gridlock::ui {

namespace {

void postEditorStatusMessage(QWidget* widget, const QString& message, int timeoutMs = 3000) {
  if (!widget || message.isEmpty()) return;
  if (auto* mw = qobject_cast<QMainWindow*>(widget->window())) {
    if (QStatusBar* sb = mw->statusBar()) {
      sb->showMessage(message, timeoutMs);
    }
  }
}

}  // namespace

std::optional<core::git::GitDiffHunk> SourceCodeView::gitHunkAtLine(int lineOneBased) const {
  if (lineOneBased <= 0) return std::nullopt;
  for (const auto& h : m_gitDiffHunks) {
    const int startLine = (std::max)(1, h.startLine);
    const int endLine = startLine + (std::max)(1, h.lineCount) - 1;
    if (lineOneBased >= startLine && lineOneBased <= endLine) {
      return h;
    }
  }
  return std::nullopt;
}

bool SourceCodeView::jumpToNextGitHunk() {
  if (m_gitDiffHunks.isEmpty()) return false;
  const int curLine = currentLineNumber();
  int targetLine = -1;
  for (const auto& h : m_gitDiffHunks) {
    const int ln = (std::max)(1, h.startLine);
    if (ln > curLine) {
      targetLine = ln;
      break;
    }
  }
  if (targetLine < 0) targetLine = (std::max)(1, m_gitDiffHunks.first().startLine);
  setCursorPosition(targetLine, 0);
  centerCursor();
  return true;
}

bool SourceCodeView::jumpToPreviousGitHunk() {
  if (m_gitDiffHunks.isEmpty()) return false;
  const int curLine = currentLineNumber();
  int targetLine = -1;
  for (int i = static_cast<int>(m_gitDiffHunks.size()) - 1; i >= 0; --i) {
    const int ln = (std::max)(1, m_gitDiffHunks[i].startLine);
    if (ln < curLine) {
      targetLine = ln;
      break;
    }
  }
  if (targetLine < 0) targetLine = (std::max)(1, m_gitDiffHunks.last().startLine);
  setCursorPosition(targetLine, 0);
  centerCursor();
  return true;
}

void SourceCodeView::showLineCommitDetails(int lineOneBased, const QPoint& globalPos) {
  if (lineOneBased <= 0 || m_currentFilePath.isEmpty()) return;
  auto presentCard = [this, globalPos](const core::git::GitBlameLine& info) {
    if (!m_gitBlameCard) m_gitBlameCard = new GitBlameCommitCard(this);
    m_gitBlameCard->showCommit(info, globalPos);
  };

  if (const auto bit = m_gitBlameByLine.constFind(lineOneBased); bit != m_gitBlameByLine.constEnd()) {
    presentCard(*bit);
    return;
  }

  const QString filePath = m_currentFilePath;
  QPointer<SourceCodeView> self(this);
  (void)QtConcurrent::run([self, filePath, lineOneBased, globalPos]() {
    const auto info = core::git::GitGutterWorker::runGitBlameLineSync(filePath, lineOneBased);
    if (QCoreApplication* app = QCoreApplication::instance()) {
      QMetaObject::invokeMethod(
          app,
          [self, lineOneBased, globalPos, info]() {
            if (!self) return;
            if (!info.has_value()) {
              postEditorStatusMessage(self, tr("No Git commit metadata for line %1.").arg(lineOneBased));
              return;
            }
            self->m_gitBlameByLine.insert(lineOneBased, *info);
            if (!self->m_gitBlameCard) self->m_gitBlameCard = new GitBlameCommitCard(self);
            self->m_gitBlameCard->showCommit(*info, globalPos);
          },
          Qt::QueuedConnection);
    }
  });
}

void SourceCodeView::copyLineCommitHash(int lineOneBased) {
  if (lineOneBased <= 0 || m_currentFilePath.isEmpty()) return;
  auto applyCopy = [this](const core::git::GitBlameLine& info) {
    if (QClipboard* cb = QGuiApplication::clipboard()) {
      cb->setText(info.fullHash.isEmpty() ? info.shortHash : info.fullHash);
    }
    const QString shortSha = info.shortHash.isEmpty() ? info.fullHash.left(7) : info.shortHash;
    postEditorStatusMessage(this, tr("Copied commit %1").arg(shortSha));
  };

  if (const auto bit = m_gitBlameByLine.constFind(lineOneBased); bit != m_gitBlameByLine.constEnd()) {
    applyCopy(*bit);
    return;
  }

  const QString filePath = m_currentFilePath;
  QPointer<SourceCodeView> self(this);
  (void)QtConcurrent::run([self, filePath, lineOneBased]() {
    const auto info = core::git::GitGutterWorker::runGitBlameLineSync(filePath, lineOneBased);
    if (QCoreApplication* app = QCoreApplication::instance()) {
      QMetaObject::invokeMethod(
          app,
          [self, lineOneBased, info]() {
            if (!self) return;
            if (!info.has_value()) {
              postEditorStatusMessage(self, tr("No Git commit hash for line %1.").arg(lineOneBased));
              return;
            }
            self->m_gitBlameByLine.insert(lineOneBased, *info);
            if (QClipboard* cb = QGuiApplication::clipboard()) {
              cb->setText(info->fullHash.isEmpty() ? info->shortHash : info->fullHash);
            }
            const QString shortSha =
                info->shortHash.isEmpty() ? info->fullHash.left(7) : info->shortHash;
            postEditorStatusMessage(self, tr("Copied commit %1").arg(shortSha));
          },
          Qt::QueuedConnection);
    }
  });
}

void SourceCodeView::stageCurrentFileAsync() {
  if (!m_fileInGitRepo || m_currentFilePath.isEmpty()) return;
  const QString filePath = m_currentFilePath;
  QPointer<SourceCodeView> self(this);
  (void)QtConcurrent::run([self, filePath]() {
    QString err;
    const bool ok = core::git::GitGutterWorker::stageFileSync(filePath, &err);
    if (QCoreApplication* app = QCoreApplication::instance()) {
      QMetaObject::invokeMethod(
          app,
          [self, filePath, ok, err]() {
            if (!self) return;
            if (ok) {
              self->refreshGitDiffGutter();
              postEditorStatusMessage(
                  self, tr("Staged %1").arg(QFileInfo(filePath).fileName()));
            } else {
              postEditorStatusMessage(
                  self, tr("git add failed: %1").arg(err.isEmpty() ? tr("unknown error") : err),
                  4000);
            }
          },
          Qt::QueuedConnection);
    }
  });
}

QMenu* SourceCodeView::populateGitContextSubmenu(QMenu* parentMenu,
                                                 int lineOneBased,
                                                 const QPoint& globalPos) {
  if (!parentMenu) return nullptr;
  const auto pal = core::managers::ThemeManager::activePalette();
  const QColor iconColor(pal.textHex);

  QMenu* gitMenu = parentMenu->addMenu(
      core::managers::ThemeManager::faIcon(fa::fa_code_branch, iconColor), tr("Git"));
  gitMenu->setObjectName(QStringLiteral("editorGitSubmenu"));

  const bool inRepo = m_fileInGitRepo && !m_currentFilePath.trimmed().isEmpty();
  const auto hunkOpt = inRepo ? gitHunkAtLine(lineOneBased) : std::nullopt;
  const bool hasAnyHunks = inRepo && !m_gitDiffHunks.isEmpty();

  if (!inRepo) {
    QAction* notInRepoAct = gitMenu->addAction(tr("Not in a Git repository"));
    notInRepoAct->setObjectName(QStringLiteral("actionGitNotInRepo"));
    notInRepoAct->setEnabled(false);
    gitMenu->addSeparator();
  }

  QAction* blameAct = gitMenu->addAction(QString(), this, &SourceCodeView::toggleGitBlameGutter);
  blameAct->setObjectName(QStringLiteral("actionGitShowBlame"));
  blameAct->setCheckable(false);
  blameAct->setShortcutContext(Qt::WidgetShortcut);
  blameAct->setEnabled(inRepo);
  auto syncBlameAction = [this, blameAct, iconColor]() {
    const bool visible = isGitBlameGutterVisible();
    blameAct->setText(visible ? tr("Hide Git Blame") : tr("Show Git Blame"));
    blameAct->setIcon(core::managers::ThemeManager::faIcon(
        visible ? fa::fa_eye_slash : fa::fa_eye, iconColor));
    const auto& sm = core::ShortcutManager::instance();
    const QKeySequence blameSeq = sm.hasAction(QStringLiteral("git.toggle_blame"))
                                      ? sm.shortcutForAction(QStringLiteral("git.toggle_blame"))
                                      : QKeySequence(Qt::ALT | Qt::Key_B);
    blameAct->setShortcut(blameSeq);
  };
  syncBlameAction();
  connect(gitMenu, &QMenu::aboutToShow, this, syncBlameAction);

  gitMenu->addSeparator();

  QAction* showHunkAct = gitMenu->addAction(
      core::managers::ThemeManager::faIcon(fa::fa_code_compare, iconColor), tr("Show Hunk Diff"),
      this, [this, lineOneBased]() { showGitHunkPopoverAtLine(lineOneBased); });
  showHunkAct->setObjectName(QStringLiteral("actionGitShowHunkDiff"));
  showHunkAct->setShortcut(QKeySequence(Qt::ALT | Qt::Key_G));
  showHunkAct->setEnabled(hunkOpt.has_value());

  QAction* revertHunkAct = gitMenu->addAction(
      core::managers::ThemeManager::faIcon(fa::fa_rotate_left, iconColor), tr("Revert Hunk"),
      this, [this, hunkOpt]() {
        if (hunkOpt.has_value()) (void)revertGitHunk(*hunkOpt);
      });
  revertHunkAct->setObjectName(QStringLiteral("actionGitRevertHunk"));
  revertHunkAct->setEnabled(hunkOpt.has_value() && !m_readOnly);

  QAction* nextChangeAct = gitMenu->addAction(
      core::managers::ThemeManager::faIcon(fa::fa_arrow_down, iconColor),
      tr("Next Change\t]c"), this, [this]() { (void)jumpToNextGitHunk(); });
  nextChangeAct->setObjectName(QStringLiteral("actionGitNextChange"));
  nextChangeAct->setEnabled(hasAnyHunks);

  QAction* prevChangeAct = gitMenu->addAction(
      core::managers::ThemeManager::faIcon(fa::fa_arrow_up, iconColor),
      tr("Previous Change\t[c"), this, [this]() { (void)jumpToPreviousGitHunk(); });
  prevChangeAct->setObjectName(QStringLiteral("actionGitPrevChange"));
  prevChangeAct->setEnabled(hasAnyHunks);

  gitMenu->addSeparator();

  QAction* lineCommitAct = gitMenu->addAction(
      core::managers::ThemeManager::faIcon(fa::fa_circle_info, iconColor),
      tr("Show Line Commit Details"), this,
      [this, lineOneBased, globalPos]() { showLineCommitDetails(lineOneBased, globalPos); });
  lineCommitAct->setObjectName(QStringLiteral("actionGitShowLineCommit"));
  lineCommitAct->setEnabled(inRepo);

  QAction* copyHashAct = gitMenu->addAction(
      core::managers::ThemeManager::faIcon(fa::fa_copy, iconColor), tr("Copy Line Commit Hash"),
      this, [this, lineOneBased]() { copyLineCommitHash(lineOneBased); });
  copyHashAct->setObjectName(QStringLiteral("actionGitCopyCommitHash"));
  copyHashAct->setEnabled(inRepo);

  gitMenu->addSeparator();

  QAction* stageFileAct = gitMenu->addAction(
      core::managers::ThemeManager::faIcon(fa::fa_plus, iconColor), tr("Stage Current File"),
      this, [this]() { stageCurrentFileAsync(); });
  stageFileAct->setObjectName(QStringLiteral("actionGitStageFile"));
  stageFileAct->setEnabled(inRepo);

  return gitMenu;
}

int SourceCodeView::userGutterWidth() const {
  return m_lineNumberArea ? m_lineNumberArea->userGutterWidth() : 0;
}

void SourceCodeView::setUserGutterWidth(int widthPx, bool persist) {
  if (!m_lineNumberArea) return;
  const int floorW = computeDynamicGutterWidth();
  const int editorW = (width() > 0) ? width() : 960;
  const int maxW = (std::max)(floorW, (std::min)(420, static_cast<int>(std::floor(editorW * 0.45))));
  const int clamped = (widthPx <= 0) ? 0 : std::clamp(widthPx, floorW, maxW);
  m_lineNumberArea->setUserGutterWidth(clamped);
  if (persist) core::ConfigManager::instance().setUserGutterWidthPx(clamped);
  updateLineNumberAreaWidth(0);
  m_lineNumberArea->updateGeometry();
  m_lineNumberArea->update();
  if (viewport()) viewport()->update();
}

void SourceCodeView::resetUserGutterWidth(bool persist) { setUserGutterWidth(0, persist); }

bool SourceCodeView::isInGutterResizeHandle(int gutterX) const {
  return gutterX >= (lineNumberAreaWidth() - 6);
}

bool SourceCodeView::relativeLineNumbers() const {
  return m_lineNumberArea && m_lineNumberArea->relativeLineNumbers();
}

void SourceCodeView::setRelativeLineNumbers(bool enabled) {
  if (!m_lineNumberArea || m_lineNumberArea->relativeLineNumbers() == enabled) return;
  m_lineNumberArea->setRelativeLineNumbers(enabled);
  m_lineNumberArea->update();
}

int SourceCodeView::lineNumberAreaWidth() const {
  const int floorW = computeDynamicGutterWidth();
  const int userW = m_lineNumberArea ? m_lineNumberArea->userGutterWidth() : 0;
  if (userW <= 0) return floorW;
  const int editorW = (width() > 0) ? width() : 960;
  const int maxW = (std::max)(floorW, (std::min)(420, static_cast<int>(std::floor(editorW * 0.45))));
  return std::clamp((std::max)(floorW, userW), floorW, maxW);
}

bool SourceCodeView::isInFoldLane(int gutterX) const {
  if (isInGutterResizeHandle(gutterX)) return false;
  const auto lanes = gutterLaneGeometry();
  return gutterX >= lanes.foldLeft && gutterX < lanes.diffLeft;
}

}  // namespace gridlock::ui
