#pragma once

/**
 * @file RegisterViewFlowLayout.hpp
 * @brief Lightweight wrapping QLayout used by RegisterView toolbars and section headers
 *        so controls wrap cleanly onto compact rows at narrow dock widths (320px-480px)
 *        and large OS/UI font sizes without inflating minimumSizeHint().width().
 */

#include <QLayout>
#include <QLayoutItem>
#include <QList>
#include <QRect>
#include <QSize>
#include <QStyle>
#include <QWidget>
#include <algorithm>

namespace gridlock::ui::detail {

class CompactFlowLayout final : public QLayout {
 public:
  explicit CompactFlowLayout(QWidget* parent, int margin = -1, int hSpacing = 6, int vSpacing = 4)
      : QLayout(parent), m_hSpace(hSpacing), m_vSpace(vSpacing) {
    if (margin >= 0) setContentsMargins(margin, margin, margin, margin);
  }

  explicit CompactFlowLayout(int margin = -1, int hSpacing = 6, int vSpacing = 4)
      : m_hSpace(hSpacing), m_vSpace(vSpacing) {
    if (margin >= 0) setContentsMargins(margin, margin, margin, margin);
  }

  ~CompactFlowLayout() override {
    while (QLayoutItem* item = takeAt(0)) delete item;
  }

  void addItem(QLayoutItem* item) override { m_items.append(item); }

  int horizontalSpacing() const { return m_hSpace >= 0 ? m_hSpace : smartSpacing(QStyle::PM_LayoutHorizontalSpacing); }
  int verticalSpacing() const { return m_vSpace >= 0 ? m_vSpace : smartSpacing(QStyle::PM_LayoutVerticalSpacing); }

  Qt::Orientations expandingDirections() const override { return {}; }
  bool hasHeightForWidth() const override { return true; }

  int heightForWidth(int width) const override { return doLayout(QRect(0, 0, width, 0), true); }

  int count() const override { return static_cast<int>(m_items.size()); }

  QLayoutItem* itemAt(int index) const override {
    return (index >= 0 && index < m_items.size()) ? m_items.at(index) : nullptr;
  }

  QLayoutItem* takeAt(int index) override {
    if (index >= 0 && index < m_items.size()) return m_items.takeAt(index);
    return nullptr;
  }

  QSize minimumSize() const override {
    QSize size(0, 0);
    for (const QLayoutItem* item : m_items) {
      if (!item || isItemHidden(item)) continue;
      const QSize minSz = item->minimumSize();
      const QSize hintSz = item->sizeHint();
      const int itemMinW = minSz.width() > 0 ? minSz.width() : hintSz.width();
      const int itemMinH = (std::max)(minSz.height(), hintSz.height());
      size.setWidth((std::max)(size.width(), itemMinW));
      size.setHeight((std::max)(size.height(), itemMinH));
    }
    const QMargins m = contentsMargins();
    size += QSize(m.left() + m.right(), m.top() + m.bottom());
    return size;
  }

  QSize sizeHint() const override {
    int totalW = 0;
    int maxH = 0;
    int visibleCount = 0;
    const int spaceX = (std::max)(0, horizontalSpacing());
    for (const QLayoutItem* item : m_items) {
      if (!item || isItemHidden(item)) continue;
      const QSize hint = item->sizeHint();
      if (visibleCount > 0) totalW += spaceX;
      totalW += hint.width();
      maxH = (std::max)(maxH, hint.height());
      ++visibleCount;
    }
    const QMargins m = contentsMargins();
    return QSize(totalW + m.left() + m.right(), maxH + m.top() + m.bottom());
  }

  void setGeometry(const QRect& rect) override {
    QLayout::setGeometry(rect);
    (void)doLayout(rect, false);
  }

 private:
  struct RowPlacement {
    QLayoutItem* item = nullptr;
    int x = 0;
    int w = 0;
    int h = 0;
  };

  static bool isItemHidden(const QLayoutItem* item) {
    if (!item) return true;
    if (const QWidget* w = item->widget()) return w->isHidden();
    return item->isEmpty();
  }

  int doLayout(const QRect& rect, bool testOnly) const {
    int left = 0, top = 0, right = 0, bottom = 0;
    getContentsMargins(&left, &top, &right, &bottom);
    const QRect effectiveRect = rect.adjusted(+left, +top, -right, -bottom);
    const int availW = (std::max)(1, effectiveRect.width());
    const int spaceX = (std::max)(0, horizontalSpacing());
    const int spaceY = (std::max)(0, verticalSpacing());

    int x = effectiveRect.x();
    int y = effectiveRect.y();
    int lineHeight = 0;
    QList<RowPlacement> rowItems;

    auto flushRow = [&]() {
      if (!testOnly) {
        for (const RowPlacement& rp : rowItems) {
          const int yOffset = (std::max)(0, (lineHeight - rp.h) / 2);
          rp.item->setGeometry(QRect(rp.x, y + yOffset, rp.w, rp.h));
        }
      }
      rowItems.clear();
    };

    for (QLayoutItem* item : m_items) {
      if (!item || isItemHidden(item)) continue;
      const QSize hint = item->sizeHint();
      const int itemW = (std::min)((std::max)(1, hint.width()), availW);
      const int itemH = item->hasHeightForWidth() ? (std::max)(1, item->heightForWidth(itemW))
                                                  : (std::max)(1, hint.height());

      if (!rowItems.isEmpty() && x + itemW > effectiveRect.right() + 1) {
        flushRow();
        x = effectiveRect.x();
        y += lineHeight + spaceY;
        lineHeight = 0;
      }

      rowItems.append(RowPlacement{item, x, itemW, itemH});
      x += itemW + spaceX;
      lineHeight = (std::max)(lineHeight, itemH);
    }

    flushRow();
    return y + lineHeight - rect.y() + bottom;
  }

  int smartSpacing(QStyle::PixelMetric pm) const {
    QObject* p = parent();
    if (!p) return -1;
    if (p->isWidgetType()) {
      auto* pw = static_cast<QWidget*>(p);
      return pw->style()->pixelMetric(pm, nullptr, pw);
    }
    return static_cast<QLayout*>(p)->spacing();
  }

  QList<QLayoutItem*> m_items;
  int m_hSpace = 6;
  int m_vSpace = 4;
};

}  // namespace gridlock::ui::detail
