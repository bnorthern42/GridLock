/**
 * @file GitCommitGraphDelegate.cpp
 * @brief Implementation of custom QPainter multi-lane Git commit graph and ref pill rendering.
 */

#include "GitCommitGraphDelegate.hpp"

#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace gridlock::ui {

namespace {

QColor ensureLegibleOn(const QColor& raw, const QColor& bg, bool isDark) {
  if (core::ThemeManager::ThemePalette::wcagContrastRatio(raw, bg) >= 4.0) return raw;
  const QColor target = isDark ? QColor(255, 255, 255) : QColor(15, 23, 42);
  for (int step = 1; step <= 24; ++step) {
    const double t = static_cast<double>(step) / 24.0;
    const QColor cand = QColor::fromRgbF(
        raw.redF() * (1.0 - t) + target.redF() * t,
        raw.greenF() * (1.0 - t) + target.greenF() * t,
        raw.blueF() * (1.0 - t) + target.blueF() * t);
    if (core::ThemeManager::ThemePalette::wcagContrastRatio(cand, bg) >= 4.0) return cand;
  }
  return raw;
}

QColor compositeOver(const QColor& base, const QColor& overlay) {
  const double a = overlay.alphaF();
  const double inv = 1.0 - a;
  return QColor::fromRgbF(
      base.redF() * inv + overlay.redF() * a,
      base.greenF() * inv + overlay.greenF() * a,
      base.blueF() * inv + overlay.blueF() * a);
}

}  // namespace

GitCommitGraphDelegate::GitCommitGraphDelegate(const core::git::GitCommitGraphModel* model,
                                               QObject* parent)
    : QStyledItemDelegate(parent), m_model(model) {}

QVector<QColor> GitCommitGraphDelegate::lanePalette(const core::ThemeManager::ThemePalette& pal) {
  const QColor bg(pal.canvasHex);
  const QVector<QColor> base =
      pal.isDark
          ? QVector<QColor>{QColor(0x60, 0xa5, 0xfa), QColor(0x34, 0xd3, 0x99),
                            QColor(0xfb, 0xbf, 0x24), QColor(0xc0, 0x84, 0xfc),
                            QColor(0x2d, 0xd4, 0xbf), QColor(0xfb, 0x71, 0x85),
                            QColor(0xa3, 0xe6, 0x35), QColor(0xf9, 0x73, 0x16)}
          : QVector<QColor>{QColor(0x25, 0x63, 0xeb), QColor(0x05, 0x96, 0x69),
                            QColor(0xd9, 0x77, 0x06), QColor(0x7c, 0x3a, 0xed),
                            QColor(0x0d, 0x94, 0x88), QColor(0xe1, 0x1d, 0x48),
                            QColor(0x4d, 0x7c, 0x0f), QColor(0xc2, 0x41, 0x0c)};
  QVector<QColor> out;
  out.reserve(base.size());
  for (const QColor& c : base) {
    out.push_back(ensureLegibleOn(c, bg, pal.isDark));
  }
  return out;
}

int GitCommitGraphDelegate::preferredGraphWidth(int maxLanes) noexcept {
  const int clamped = std::clamp(maxLanes, 1, 14);
  const int headerMin = QFontMetrics(core::ThemeManager::uiFont()).horizontalAdvance(QStringLiteral("Graph")) + 24;
  return (std::max)(headerMin, 24 + clamped * laneSpacingPx());
}

QSize GitCommitGraphDelegate::sizeHint(const QStyleOptionViewItem& option,
                                       const QModelIndex& index) const {
  const int h = (std::max)(22, QFontMetrics(core::ThemeManager::uiFont()).height() + 6);
  if (index.column() == core::git::GitCommitGraphModel::ColGraph && m_model) {
    return QSize(preferredGraphWidth(m_model->maxLanes()), h);
  }
  QSize base = QStyledItemDelegate::sizeHint(option, index);
  base.setHeight(h);
  return base;
}

void GitCommitGraphDelegate::paint(QPainter* painter,
                                   const QStyleOptionViewItem& option,
                                   const QModelIndex& index) const {
  if (!painter || !m_model || !index.isValid()) {
    QStyledItemDelegate::paint(painter, option, index);
    return;
  }

  const auto* commit = m_model->commitAt(index.row());
  const auto* layout = m_model->layoutAt(index.row());
  if (!commit || !layout) {
    QStyledItemDelegate::paint(painter, option, index);
    return;
  }

  const auto pal = core::ThemeManager::activePalette();
  const bool selected = (option.state & QStyle::State_Selected) != 0;
  const bool hovered = (option.state & QStyle::State_MouseOver) != 0;

  QColor rowBg;
  if (selected) {
    QColor acc(pal.accentHex);
    acc.setAlpha(pal.isDark ? 68 : 48);
    rowBg = acc;
  } else if (hovered) {
    rowBg = QColor(pal.hoverHex);
  } else if (index.row() % 2 == 1) {
    rowBg = QColor(pal.surfaceHex);
  } else {
    rowBg = QColor(pal.canvasHex);
  }

  painter->save();
  painter->fillRect(option.rect, QColor(pal.canvasHex));
  painter->fillRect(option.rect, rowBg);

  const QColor textCol(pal.textHex);
  const QColor mutedCol(pal.mutedTextHex);
  const QRect textRect = option.rect.adjusted(6, 0, -6, 0);

  switch (index.column()) {
    case core::git::GitCommitGraphModel::ColSha: {
      QFont f = core::ThemeManager::codeFont();
      if (commit->isHead) f.setBold(true);
      painter->setFont(f);
      painter->setPen(commit->isHead ? QColor(pal.accentHex) : mutedCol);
      painter->drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, commit->shortSha);
      break;
    }
    case core::git::GitCommitGraphModel::ColGraph:
      paintGraphCell(painter, option.rect, *commit, *layout, pal,
                     selected ? compositeOver(QColor(pal.canvasHex), rowBg) : rowBg);
      break;
    case core::git::GitCommitGraphModel::ColMessage:
      paintMessageCell(painter, textRect, *commit, pal, selected);
      break;
    case core::git::GitCommitGraphModel::ColAuthor: {
      painter->setFont(core::ThemeManager::uiFont());
      painter->setPen(selected ? textCol : mutedCol);
      const QString elided =
          painter->fontMetrics().elidedText(commit->author, Qt::ElideRight, textRect.width());
      painter->drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, elided);
      break;
    }
    case core::git::GitCommitGraphModel::ColDate: {
      painter->setFont(core::ThemeManager::codeFont());
      painter->setPen(mutedCol);
      painter->drawText(textRect, Qt::AlignVCenter | Qt::AlignRight, commit->displayDate);
      break;
    }
    default:
      break;
  }
  painter->restore();
}

void GitCommitGraphDelegate::paintGraphCell(QPainter* painter,
                                            const QRect& rect,
                                            const core::git::GitCommitNode& commit,
                                            const core::git::GitGraphRowLayout& layout,
                                            const core::ThemeManager::ThemePalette& pal,
                                            const QColor& rowBg) const {
  const QVector<QColor> colors = lanePalette(pal);
  auto colorFor = [&](int colorIdx) -> QColor {
    if (colors.isEmpty()) return QColor(pal.accentHex);
    const int safe = colorIdx >= 0 ? (colorIdx % colors.size()) : 0;
    return colors.at(safe);
  };

  const double spacing = static_cast<double>(laneSpacingPx());
  const double baseX = static_cast<double>(rect.left()) + 10.0;
  const double topY = static_cast<double>(rect.top());
  const double midY = static_cast<double>(rect.top()) + static_cast<double>(rect.height()) * 0.5;
  const double botY = static_cast<double>(rect.bottom()) + 1.0;

  auto laneX = [&](int lane) -> double { return baseX + static_cast<double>(lane) * spacing; };

  painter->save();
  painter->setClipRect(rect);
  painter->setRenderHint(QPainter::Antialiasing, true);

  // 1. Incoming vertical rails from top edge to midpoint.
  for (const auto& [lane, cIdx] : layout.incomingLanes) {
    const double x = laneX(lane);
    QPen pen(colorFor(cIdx), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter->setPen(pen);
    painter->drawLine(QPointF(x, topY), QPointF(x, midY));
  }

  // 2. Converging top edges (duplicate branch tips merging into commitLane).
  for (const auto& edge : layout.topEdges) {
    const double x1 = laneX(edge.fromLane);
    const double x2 = laneX(edge.toLane);
    QPainterPath path(QPointF(x1, topY));
    path.cubicTo(QPointF(x1, (topY + midY) * 0.5), QPointF(x2, (topY + midY) * 0.5),
                 QPointF(x2, midY));
    QPen pen(colorFor(edge.colorIndex), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter->setPen(pen);
    painter->drawPath(path);
  }

  // 3. Outgoing edges from midpoint to bottom edge (straight rails and smooth Bezier curves).
  for (const auto& edge : layout.bottomEdges) {
    const double x1 = laneX(edge.fromLane);
    const double x2 = laneX(edge.toLane);
    QPen pen(colorFor(edge.colorIndex), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter->setPen(pen);
    if (edge.fromLane == edge.toLane) {
      painter->drawLine(QPointF(x1, midY), QPointF(x2, botY));
    } else {
      QPainterPath path(QPointF(x1, midY));
      const double ctrlY = (midY + botY) * 0.55;
      path.cubicTo(QPointF(x1, ctrlY), QPointF(x2, ctrlY), QPointF(x2, botY));
      painter->drawPath(path);
    }
  }

  // 4. Commit node dot (with accent halo ring on HEAD).
  const double cx = laneX(layout.commitLane);
  const QColor nodeCol = colorFor(layout.commitColorIndex);
  if (commit.isHead) {
    painter->setPen(QPen(nodeCol, 2.0));
    painter->setBrush(rowBg);
    painter->drawEllipse(QPointF(cx, midY), 5.6, 5.6);
    painter->setPen(Qt::NoPen);
    painter->setBrush(nodeCol);
    painter->drawEllipse(QPointF(cx, midY), 2.8, 2.8);
  } else {
    painter->setPen(QPen(rowBg, 1.5));
    painter->setBrush(nodeCol);
    painter->drawEllipse(QPointF(cx, midY), 4.0, 4.0);
  }

  painter->restore();
}

void GitCommitGraphDelegate::paintMessageCell(QPainter* painter,
                                              const QRect& rect,
                                              const core::git::GitCommitNode& commit,
                                              const core::ThemeManager::ThemePalette& pal,
                                              bool /*selected*/) const {
  QFont uiF = core::ThemeManager::uiFont();
  QFont badgeF = uiF;
  const qreal basePt = uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0;
  badgeF.setPointSizeF((std::max)(7.5, basePt - 1.0));
  badgeF.setWeight(QFont::Medium);

  const QFontMetrics badgeFm(badgeF);
  int x = rect.left();
  const int maxX = rect.right();
  const int pillH = (std::min)(rect.height() - 4, badgeFm.height() + 4);
  const int pillY = rect.top() + (rect.height() - pillH) / 2;

  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);

  for (const auto& badge : commit.decorations) {
    QString bgHex;
    QString prefix;
    switch (badge.kind) {
      case core::git::GitRefBadgeKind::Head:
        bgHex = pal.accentHex;
        break;
      case core::git::GitRefBadgeKind::LocalBranch:
        bgHex = badge.isHeadTarget ? pal.accentHex : pal.successHex;
        if (badge.isHeadTarget) prefix = QStringLiteral("* ");
        break;
      case core::git::GitRefBadgeKind::RemoteBranch:
        bgHex = pal.infoHex;
        break;
      case core::git::GitRefBadgeKind::Tag:
        bgHex = pal.warningHex;
        prefix = QStringLiteral("tag: ");
        break;
    }
    const QString text = prefix + badge.label;
    const int pillW = badgeFm.horizontalAdvance(text) + 12;
    if (x + pillW + 24 > maxX) break;

    const QRect pillRect(x, pillY, pillW, pillH);
    painter->setPen(Qt::NoPen);
    painter->setBrush(QColor(bgHex));
    painter->drawRoundedRect(pillRect, 4.0, 4.0);

    painter->setFont(badgeF);
    painter->setPen(QColor(pal.contrastTextFor(bgHex)));
    painter->drawText(pillRect, Qt::AlignCenter, text);
    x += pillW + 5;
  }

  if (commit.isHead) uiF.setBold(true);
  painter->setFont(uiF);
  painter->setPen(QColor(pal.textHex));
  const QRect subjRect(x, rect.top(), (std::max)(0, maxX - x), rect.height());
  const QString elided =
      painter->fontMetrics().elidedText(commit.subject, Qt::ElideRight, subjRect.width());
  painter->drawText(subjRect, Qt::AlignVCenter | Qt::AlignLeft, elided);
  painter->restore();
}

}  // namespace gridlock::ui
