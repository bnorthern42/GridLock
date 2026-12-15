/**
 * @file GitGutterPopovers.cpp
 * @brief Rounded-corner floating popovers for Git Blame commit cards and Git Diff hunk revert.
 */

#include "GitGutterPopovers.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTimeZone>
#include <QVBoxLayout>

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

}  // namespace

GitBlameCommitCard::GitBlameCommitCard(QWidget* parent) : QFrame(parent) {
  setWindowFlags(Qt::Popup | Qt::FramelessWindowHint);
  setAttribute(Qt::WA_TranslucentBackground, true);
  setMinimumWidth(300);
  setMaximumWidth(460);

  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 10, 12, 10);
  layout->setSpacing(6);

  auto* header = new QHBoxLayout();
  m_hashLabel = new QLabel(this);
  QFont hf = m_hashLabel->font();
  hf.setBold(true);
  m_hashLabel->setFont(hf);

  m_copyBtn = new QPushButton(tr("Copy Commit Hash"), this);
  m_copyBtn->setCursor(Qt::PointingHandCursor);
  connect(m_copyBtn, &QPushButton::clicked, this, [this]() {
    if (auto* cb = QApplication::clipboard()) cb->setText(m_fullHash);
    hide();
  });

  header->addWidget(m_hashLabel, 1);
  header->addWidget(m_copyBtn, 0);
  layout->addLayout(header);

  m_authorLabel = new QLabel(this);
  m_authorLabel->setWordWrap(true);
  layout->addWidget(m_authorLabel);

  m_summaryLabel = new QLabel(this);
  m_summaryLabel->setWordWrap(true);
  layout->addWidget(m_summaryLabel);
}

void GitBlameCommitCard::showCommit(const core::git::GitBlameLine& info, const QPoint& globalPos) {
  m_fullHash = info.fullHash;
  const QString ts = info.authorTime > 0
                         ? QDateTime::fromSecsSinceEpoch(info.authorTime, QTimeZone::utc())
                               .toLocalTime()
                               .toString(QStringLiteral("yyyy-MM-dd HH:mm"))
                         : QStringLiteral("Unknown date");
  m_hashLabel->setText(QStringLiteral("Commit %1").arg(info.shortHash));
  m_authorLabel->setText(QStringLiteral("%1  •  %2").arg(info.author, ts));
  m_summaryLabel->setText(info.summary.isEmpty() ? tr("(no commit message)") : info.summary);
  adjustSize();
  move(globalPos);
  show();
}

void GitBlameCommitCard::paintEvent(QPaintEvent* event) {
  paintRoundedCard(this, event);
}

GitHunkPopover::GitHunkPopover(QWidget* parent) : QFrame(parent) {
  setWindowFlags(Qt::Popup | Qt::FramelessWindowHint);
  setAttribute(Qt::WA_TranslucentBackground, true);
  setMinimumWidth(360);
  setMaximumWidth(560);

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
  m_oldLinesView->setMaximumHeight(160);
  layout->addWidget(m_oldLinesView);
}

void GitHunkPopover::showHunk(const core::git::GitDiffHunk& hunk, const QPoint& globalPos) {
  m_hunk = hunk;
  const QString kindStr = hunk.kind == core::git::GitDiffKind::Added
                              ? tr("Added lines")
                              : hunk.kind == core::git::GitDiffKind::Deleted
                                    ? tr("Deleted lines (HEAD)")
                                    : tr("Modified lines (HEAD)");
  m_titleLabel->setText(QStringLiteral("%1 — line %2").arg(kindStr).arg(hunk.startLine));
  m_oldLinesView->setPlainText(
      hunk.oldLines.isEmpty() ? tr("(no previous lines in HEAD)")
                              : hunk.oldLines.join(QLatin1Char('\n')));
  m_copyBtn->setEnabled(!hunk.oldLines.isEmpty());
  adjustSize();
  move(globalPos);
  show();
}

void GitHunkPopover::paintEvent(QPaintEvent* event) {
  paintRoundedCard(this, event);
}

}  // namespace gridlock::ui
