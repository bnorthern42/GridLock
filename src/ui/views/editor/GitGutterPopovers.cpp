/**
 * @file GitGutterPopovers.cpp
 * @brief Rounded-corner floating popovers for Git Blame commit cards and Git Diff hunk revert.
 */

#include "GitGutterPopovers.hpp"

#include "../../../core/git/GitNotesService.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QTimeZone>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

void paintRoundedCard(QWidget* w, QPaintEvent*) {
  const auto pal = core::managers::ThemeManager::activePalette();
  QPainter p(w);
  p.setRenderHint(QPainter::Antialiasing, true);
  QPainterPath path;
  path.addRoundedRect(w->rect().adjusted(1, 1, -1, -1), 8.0, 8.0);
  p.fillPath(path, QColor(pal.surfaceHex));
  p.setPen(QPen(QColor(pal.borderHex), 1.0));
  p.drawPath(path);
}

void clampPopoverToScreen(QWidget* popup, const QPoint& desiredPos) {
  if (!popup) return;
  popup->adjustSize();
  const QScreen* scr = QGuiApplication::screenAt(desiredPos);
  if (!scr) scr = QGuiApplication::primaryScreen();
  QPoint targetPos = desiredPos;
  if (scr) {
    const QRect avail = scr->availableGeometry();
    if (avail.width() > 0 && avail.height() > 0) {
      const QSize clampedSz((std::min)(popup->width(), (std::max)(200, avail.width() - 16)),
                            (std::min)(popup->height(), (std::max)(100, avail.height() - 16)));
      if (clampedSz != popup->size()) popup->resize(clampedSz);
      const int maxX = (std::max)(avail.left(), avail.right() - popup->width() + 1);
      const int maxY = (std::max)(avail.top(), avail.bottom() - popup->height() + 1);
      targetPos.setX(std::clamp(desiredPos.x(), avail.left(), maxX));
      targetPos.setY(std::clamp(desiredPos.y(), avail.top(), maxY));
    }
  }
  popup->move(targetPos);
}

}  // namespace

GitBlameCommitCard::GitBlameCommitCard(QWidget* parent) : QFrame(parent) {
  setWindowFlags(Qt::Popup | Qt::FramelessWindowHint);
  setAttribute(Qt::WA_TranslucentBackground, true);
  const QFontMetrics uiFm(core::managers::ThemeManager::uiFont());
  const int charW = (std::max)(7, uiFm.horizontalAdvance(QLatin1Char('0')));
  int maxW = (std::max)(420, charW * 58);
  if (QScreen* scr = QGuiApplication::primaryScreen()) {
    maxW = (std::min)(maxW, (std::max)(340, scr->availableGeometry().width() - 40));
  }
  setMinimumWidth((std::min)(maxW, (std::max)(280, charW * 38)));
  setMaximumWidth(maxW);

  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 10, 12, 10);
  layout->setSpacing(6);

  auto* header = new QHBoxLayout();
  m_hashLabel = new QLabel(this);
  QFont hf = m_hashLabel->font();
  hf.setBold(true);
  m_hashLabel->setFont(hf);

  m_noteBadgeBtn = new QPushButton(tr("Note"), this);
  m_noteBadgeBtn->setObjectName(QStringLiteral("gitBlameNoteBadgeBtn"));
  m_noteBadgeBtn->setCursor(Qt::PointingHandCursor);
  m_noteBadgeBtn->setAccessibleName(tr("Open Git note for this commit"));
  m_noteBadgeBtn->setVisible(false);
  connect(m_noteBadgeBtn, &QPushButton::clicked, this, [this]() {
    const QString hash = m_fullHash;
    hide();
    if (!hash.isEmpty()) emit openCommitNoteRequested(hash);
  });

  m_copyBtn = new QPushButton(tr("Copy Commit Hash"), this);
  m_copyBtn->setCursor(Qt::PointingHandCursor);
  connect(m_copyBtn, &QPushButton::clicked, this, [this]() {
    if (auto* cb = QApplication::clipboard()) cb->setText(m_fullHash);
    hide();
  });

  header->addWidget(m_hashLabel, 1);
  header->addWidget(m_noteBadgeBtn, 0);
  header->addWidget(m_copyBtn, 0);
  layout->addLayout(header);

  m_authorLabel = new QLabel(this);
  m_authorLabel->setWordWrap(true);
  layout->addWidget(m_authorLabel);

  m_summaryLabel = new QLabel(this);
  m_summaryLabel->setWordWrap(true);
  layout->addWidget(m_summaryLabel);

  m_notesService = new core::git::GitNotesService(this);
  connect(m_notesService, &core::git::GitNotesService::noteShown, this,
          [this](quint64, const QString& commitHash, const QString& noteText,
                 const core::git::GitNotesOpResult& res) {
            if (commitHash != m_fullHash) return;
            setCommitNotePreview(res.ok ? noteText : QString());
          });
}

void GitBlameCommitCard::setCommitNotePreview(const QString& noteText) {
  if (!m_noteBadgeBtn) return;
  const QString clean = noteText.trimmed();
  if (clean.isEmpty()) {
    m_noteBadgeBtn->setVisible(false);
    m_noteBadgeBtn->setToolTip(QString());
    return;
  }
  const auto pal = core::managers::ThemeManager::activePalette();
  const QFont uiF = core::managers::ThemeManager::uiFont();
  const QString ptStr = QString::number((std::max)(8.0, (uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0) - 0.5), 'f', 1);
  m_noteBadgeBtn->setStyleSheet(QStringLiteral(
      "QPushButton#gitBlameNoteBadgeBtn { background-color: %1; color: %2; border: 1px solid %1; "
      "  border-radius: 3px; padding: 1px 6px; font-size: %3pt; font-weight: 700; }"
      "QPushButton#gitBlameNoteBadgeBtn:focus { border: 1.5px solid %4; outline: none; }")
                                    .arg(pal.accentHex, pal.contrastTextFor(pal.accentHex), ptStr, pal.textHex));
  const QString preview = clean.size() > 240 ? (clean.left(240) + QStringLiteral("...")) : clean;
  m_noteBadgeBtn->setToolTip(tr("Git Note (click to open in Notes tab):\n%1").arg(preview));
  m_noteBadgeBtn->setVisible(true);
}

void GitBlameCommitCard::showCommit(const core::git::GitBlameLine& info, const QPoint& globalPos,
                                    const QString& repoRoot) {
  m_fullHash = info.fullHash;
  setCommitNotePreview(QString());
  if (m_notesService) {
    m_notesService->cancelAll();
    if (!repoRoot.trimmed().isEmpty() && !m_fullHash.isEmpty()) {
      m_notesService->showNote(repoRoot.trimmed(), m_fullHash);
    }
  }
  const QString ts = info.authorTime > 0
                         ? QDateTime::fromSecsSinceEpoch(info.authorTime, QTimeZone::utc())
                               .toLocalTime()
                               .toString(QStringLiteral("yyyy-MM-dd HH:mm"))
                         : QStringLiteral("Unknown date");
  m_hashLabel->setText(QStringLiteral("Commit %1").arg(info.shortHash));
  m_authorLabel->setText(QStringLiteral("%1  •  %2").arg(info.author, ts));
  m_summaryLabel->setText(info.summary.isEmpty() ? tr("(no commit message)") : info.summary);
  clampPopoverToScreen(this, globalPos);
  show();
}

void GitBlameCommitCard::paintEvent(QPaintEvent* event) {
  paintRoundedCard(this, event);
}

GitHunkPopover::GitHunkPopover(QWidget* parent) : QFrame(parent) {
  setWindowFlags(Qt::Popup | Qt::FramelessWindowHint);
  setAttribute(Qt::WA_TranslucentBackground, true);
  const QFontMetrics uiFm(core::managers::ThemeManager::uiFont());
  const QFontMetrics codeFm(core::managers::ThemeManager::codeFont());
  const int charW = (std::max)(7, uiFm.horizontalAdvance(QLatin1Char('0')));
  int maxW = (std::max)(520, charW * 70);
  int maxOldH = (std::max)(140, codeFm.lineSpacing() * 9 + 16);
  if (QScreen* scr = QGuiApplication::primaryScreen()) {
    const QRect avail = scr->availableGeometry();
    maxW = (std::min)(maxW, (std::max)(380, avail.width() - 40));
    maxOldH = (std::min)(maxOldH, (std::max)(140, avail.height() / 3));
  }
  setMinimumWidth((std::min)(maxW, (std::max)(340, charW * 45)));
  setMaximumWidth(maxW);

  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 10, 12, 10);
  layout->setSpacing(6);

  auto* header = new QHBoxLayout();
  m_titleLabel = new QLabel(this);
  QFont tf = m_titleLabel->font();
  tf.setBold(true);
  m_titleLabel->setFont(tf);

  m_copyBtn = new QPushButton(tr("Copy Old Lines"), this);
  m_copyBtn->setCursor(Qt::PointingHandCursor);
  connect(m_copyBtn, &QPushButton::clicked, this, [this]() {
    if (auto* cb = QApplication::clipboard()) cb->setText(m_hunk.oldLines.join(QLatin1Char('\n')));
    hide();
  });

  m_revertBtn = new QPushButton(tr("Revert Hunk"), this);
  m_revertBtn->setCursor(Qt::PointingHandCursor);
  connect(m_revertBtn, &QPushButton::clicked, this, [this]() {
    const auto hunkCopy = m_hunk;
    hide();
    emit revertRequested(hunkCopy);
  });

  header->addWidget(m_titleLabel, 1);
  header->addWidget(m_copyBtn, 0);
  header->addWidget(m_revertBtn, 0);
  layout->addLayout(header);

  m_oldLinesView = new QPlainTextEdit(this);
  m_oldLinesView->setReadOnly(true);
  m_oldLinesView->setMaximumHeight(maxOldH);
  layout->addWidget(m_oldLinesView);
}

void GitHunkPopover::showHunk(const core::git::GitDiffHunk& hunk, const QPoint& globalPos) {
  m_hunk = hunk;
  const QString kindStr = hunk.kind == core::git::GitDiffKind::Added
                              ? tr("Added lines")
                              : hunk.kind == core::git::GitDiffKind::Deleted
                                    ? tr("Deleted lines (HEAD)")
                                    : tr("Modified lines (HEAD)");
  m_titleLabel->setText(QStringLiteral("%1 - line %2").arg(kindStr).arg(hunk.startLine));
  m_oldLinesView->setPlainText(
      hunk.oldLines.isEmpty() ? tr("(no previous lines in HEAD)")
                              : hunk.oldLines.join(QLatin1Char('\n')));
  m_copyBtn->setEnabled(!hunk.oldLines.isEmpty());
  clampPopoverToScreen(this, globalPos);
  show();
}

void GitHunkPopover::paintEvent(QPaintEvent* event) {
  paintRoundedCard(this, event);
}

}  // namespace gridlock::ui
