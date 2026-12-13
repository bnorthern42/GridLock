/**
 * @file MainWindowDocCaptureHelpers.hpp
 * @brief Native Qt6/QPainter HiDPI compositing, spotlight-aura, and zoomed-crop helpers for documentation capture.
 */

#pragma once

#include <algorithm>
#include <cmath>

#include <QColor>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QRect>
#include <QRectF>
#include <QString>
#include <QWidget>

#include "../views/editor/SourceCodeView.hpp"

namespace gridlock::ui::doc_capture {

inline void clearAllEditorDiagnostics(QWidget* root) {
  if (!root) return;
  for (auto* sv : root->findChildren<SourceCodeView*>()) {
    sv->setDiagnostics({});
    sv->setBuildDiagnostics({});
  }
}

inline QRect widgetRectInWindow(QWidget* widget, QWidget* window, int pad = 6) {
  if (!widget || !window) return {};
  const QPoint topLeft = widget->mapTo(window, QPoint(0, 0));
  QRect r(topLeft, widget->size());
  r = r.adjusted(-pad, -pad, pad, pad);
  return r.intersected(window->rect());
}

inline void paintGlowingAura(QPainter& p, const QRectF& rect, const QColor& accent, bool isDark, qreal radius = 10.0) {
  p.save();
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setBrush(Qt::NoBrush);

  const QColor glow = isDark ? accent.lighter(118) : accent;
  struct Ring { qreal width; int alpha; };
  const Ring rings[] = {
      {18.0, isDark ? 24 : 20},
      {11.0, isDark ? 52 : 42},
      {6.0, isDark ? 105 : 88},
      {2.5, 238},
  };
  for (const auto& ring : rings) {
    QColor c = glow;
    c.setAlpha(ring.alpha);
    p.setPen(QPen(c, ring.width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawRoundedRect(rect, radius, radius);
  }
  QPen rimPen(QColor(255, 255, 255, isDark ? 72 : 145), 1.0);
  p.setPen(rimPen);
  p.drawRoundedRect(rect.adjusted(1.0, 1.0, -1.0, -1.0), std::max(1.0, radius - 1.0), std::max(1.0, radius - 1.0));
  p.restore();
}

inline QPixmap renderSpotlightOverlay(const QPixmap& fullWindow, const QRect& targetLogicalRect,
                                      const QColor& accent, bool isDark) {
  if (fullWindow.isNull() || !targetLogicalRect.isValid()) return fullWindow;
  QPixmap out = fullWindow;
  const QSizeF logicalSize = out.deviceIndependentSize();
  const QRectF bounds(QPointF(0.0, 0.0), logicalSize);
  const QRectF hi = QRectF(targetLogicalRect).intersected(bounds.adjusted(4.0, 4.0, -4.0, -4.0));
  if (hi.width() < 8.0 || hi.height() < 8.0) return out;

  QPainter p(&out);
  p.setRenderHint(QPainter::Antialiasing, true);
  QPainterPath mask;
  mask.setFillRule(Qt::OddEvenFill);
  mask.addRect(bounds);
  mask.addRoundedRect(hi, 10.0, 10.0);
  p.fillPath(mask, isDark ? QColor(8, 12, 20, 146) : QColor(20, 28, 42, 102));
  paintGlowingAura(p, hi, accent, isDark, 10.0);
  p.end();
  return out;
}

inline QPixmap renderZoomedCrop(const QPixmap& fullWindow, const QRect& targetLogicalRect,
                                const QColor& accent, bool isDark,
                                int padX = 56, int padY = 44, int minPhysicalW = 1600, bool withAura = true) {
  if (fullWindow.isNull() || !targetLogicalRect.isValid()) return fullWindow;
  const qreal dpr = fullWindow.devicePixelRatio() > 0.0 ? fullWindow.devicePixelRatio() : 1.0;
  const QSizeF logicalSize = fullWindow.deviceIndependentSize();
  const int winW = static_cast<int>(std::round(logicalSize.width()));
  const int winH = static_cast<int>(std::round(logicalSize.height()));

  QPixmap src = withAura ? renderSpotlightOverlay(fullWindow, targetLogicalRect, accent, isDark) : fullWindow;

  QRect crop = targetLogicalRect.adjusted(-padX, -padY, padX, padY);
  const int minLogicalW = std::min(winW, static_cast<int>(std::ceil(static_cast<qreal>(minPhysicalW) / dpr)));
  if (crop.width() < minLogicalW) {
    const int grow = (minLogicalW - crop.width() + 1) / 2;
    crop.adjust(-grow, 0, grow, 0);
  }
  const int minLogicalH = std::min(winH, std::max(crop.height(), (crop.width() * 9) / 20));
  if (crop.height() < minLogicalH) {
    const int grow = (minLogicalH - crop.height() + 1) / 2;
    crop.adjust(0, -grow, 0, grow);
  }
  if (crop.left() < 0) crop.translate(-crop.left(), 0);
  if (crop.top() < 0) crop.translate(0, -crop.top());
  if (crop.right() >= winW) crop.translate(winW - 1 - crop.right(), 0);
  if (crop.bottom() >= winH) crop.translate(0, winH - 1 - crop.bottom());
  crop = crop.intersected(QRect(0, 0, winW, winH));

  const QRect physRect(
      std::clamp(static_cast<int>(std::round(crop.x() * dpr)), 0, fullWindow.width() - 1),
      std::clamp(static_cast<int>(std::round(crop.y() * dpr)), 0, fullWindow.height() - 1),
      std::clamp(static_cast<int>(std::round(crop.width() * dpr)), 1, fullWindow.width()),
      std::clamp(static_cast<int>(std::round(crop.height() * dpr)), 1, fullWindow.height()));
  QPixmap cropped = src.copy(physRect.intersected(fullWindow.rect()));
  cropped.setDevicePixelRatio(dpr);
  if (cropped.width() < minPhysicalW && cropped.width() > 0) {
    const int targetH = static_cast<int>(std::round(
        static_cast<double>(cropped.height()) * static_cast<double>(minPhysicalW) / cropped.width()));
    cropped = cropped.scaled(minPhysicalW, std::max(1, targetH), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    cropped.setDevicePixelRatio(dpr);
  }
  return cropped;
}

inline QPixmap compositeDialogSpotlight(const QPixmap& fullWindow, const QPixmap& dlgPix,
                                        const QColor& accent, bool isDark,
                                        const QPoint& logicalPos) {
  if (fullWindow.isNull() || dlgPix.isNull()) return fullWindow;
  QPixmap out = fullWindow;
  const QSizeF winLog = out.deviceIndependentSize();
  const QSizeF dlgLog = dlgPix.deviceIndependentSize();
  const qreal dx = std::clamp(static_cast<qreal>(logicalPos.x()), 12.0, std::max(12.0, winLog.width() - dlgLog.width() - 12.0));
  const qreal dy = std::clamp(static_cast<qreal>(logicalPos.y()), 12.0, std::max(12.0, winLog.height() - dlgLog.height() - 12.0));
  const QRectF dlgRect(dx, dy, dlgLog.width(), dlgLog.height());

  QPainter p(&out);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.fillRect(QRectF(QPointF(0.0, 0.0), winLog), isDark ? QColor(8, 12, 20, 142) : QColor(20, 28, 42, 92));
  for (int i = 4; i >= 1; --i) {
    p.fillRect(dlgRect.adjusted(-i * 2.0, i * 2.5, i * 2.0, i * 4.0), QColor(0, 0, 0, isDark ? 26 : 16));
  }
  paintGlowingAura(p, dlgRect.adjusted(-2.0, -2.0, 2.0, 2.0), accent, isDark, 8.0);
  p.drawPixmap(QPointF(dx, dy), dlgPix);
  p.end();
  return out;
}

inline QPixmap compositeCenteredDialogSpotlight(const QPixmap& fullWindow, const QPixmap& dlgPix,
                                                const QColor& accent, bool isDark, int topOffset = -1) {
  const QSizeF winLog = fullWindow.deviceIndependentSize();
  const QSizeF dlgLog = dlgPix.deviceIndependentSize();
  const int dx = static_cast<int>(std::round((winLog.width() - dlgLog.width()) * 0.5));
  const int dy = topOffset >= 0 ? topOffset : static_cast<int>(std::round((winLog.height() - dlgLog.height()) * 0.5));
  return compositeDialogSpotlight(fullWindow, dlgPix, accent, isDark, QPoint(dx, dy));
}

inline QPixmap frameStandaloneDialogHiDpi(const QPixmap& dlgPix, const QColor& canvasBg,
                                          const QColor& accent, bool isDark, int minPhysicalW = 1520) {
  if (dlgPix.isNull()) return dlgPix;
  const qreal dpr = dlgPix.devicePixelRatio() > 0.0 ? dlgPix.devicePixelRatio() : 1.0;
  const QSizeF dlgLog = dlgPix.deviceIndependentSize();
  const qreal padX = std::max(28.0, (static_cast<qreal>(minPhysicalW) / dpr - dlgLog.width()) * 0.5);
  const qreal padY = 28.0;
  const int outPhysW = std::max(minPhysicalW, static_cast<int>(std::round((dlgLog.width() + padX * 2.0) * dpr)));
  const int outPhysH = static_cast<int>(std::round((dlgLog.height() + padY * 2.0) * dpr));

  QPixmap out(outPhysW, outPhysH);
  out.setDevicePixelRatio(dpr);
  const QSizeF outLog = out.deviceIndependentSize();
  out.fill(isDark ? canvasBg.darker(122) : canvasBg.darker(106));

  const qreal dx = (outLog.width() - dlgLog.width()) * 0.5;
  const qreal dy = (outLog.height() - dlgLog.height()) * 0.5;
  const QRectF dlgRect(dx, dy, dlgLog.width(), dlgLog.height());

  QPainter p(&out);
  p.setRenderHint(QPainter::Antialiasing, true);
  for (int i = 4; i >= 1; --i) {
    p.fillRect(dlgRect.adjusted(-i * 1.5, i * 2.0, i * 1.5, i * 3.5), QColor(0, 0, 0, isDark ? 28 : 16));
  }
  paintGlowingAura(p, dlgRect.adjusted(-1.5, -1.5, 1.5, 1.5), accent, isDark, 7.0);
  p.drawPixmap(QPointF(dx, dy), dlgPix);
  p.end();
  return out;
}

inline QString sampleMpiRingDisassembly() {
  return QStringLiteral(
      "0x00401120 <main+0>:    endbr64\n"
      "0x00401124 <main+4>:    push  rbp\n"
      "0x00401125 <main+5>:    mov   rbp, rsp\n"
      "0x00401128 <main+8>:    sub   rsp, 0x80         ; send_buf, recv_buf, rank, size\n"
      "0x0040112f <main+15>:   lea   rdi, [rbp-0x74]   ; &argc\n"
      "0x00401133 <main+19>:   lea   rsi, [rbp-0x80]   ; &argv\n"
      "0x00401137 <main+23>:   call  0x00401040        ; <MPI_Init@plt>\n"
      "0x0040113c <main+28>:   lea   rsi, [rbp-0x04]   ; &rank\n"
      "0x00401140 <main+32>:   mov   edi, 0x44000000   ; MPI_COMM_WORLD\n"
      "0x00401145 <main+37>:   call  0x00401050        ; <MPI_Comm_rank@plt>\n"
      "0x0040114a <main+42>:   lea   rsi, [rbp-0x08]   ; &size\n"
      "0x0040114e <main+46>:   mov   edi, 0x44000000   ; MPI_COMM_WORLD\n"
      "0x00401153 <main+51>:   call  0x00401060        ; <MPI_Comm_size@plt>\n"
      "0x00401158 <main+56>:   mov   eax, dword [rbp-0x04]\n"
      "0x0040115b <main+59>:   cmp   eax, 0x0          ; rank == 0 ?\n"
      "0x0040115e <main+62>:   je    0x00401178        ; coordinator ring send\n"
      "0x00401160 <main+64>:   mov   ecx, dword [rbp-0x0c] ; next_rank = (rank + 1) % size\n"
      "0x00401163 <main+67>:   mov   r8d, 0x64         ; tag = 100\n"
      "0x00401169 <main+73>:   call  0x00401070        ; <MPI_Send@plt>\n"
      "0x0040116e <main+78>:   call  0x00401080        ; <MPI_Recv@plt>\n"
      "0x00401173 <main+83>:   jmp   0x0040118a        ; rejoin finalize\n"
      "0x00401178 <main+88>:   mov   ecx, 0x1          ; rank 0 -> next_rank 1\n"
      "0x0040117d <main+93>:   mov   r8d, 0x64         ; tag = 100\n"
      "0x00401183 <main+99>:   call  0x00401070        ; <MPI_Send@plt>\n"
      "0x00401188 <main+104>:  call  0x00401080        ; <MPI_Recv@plt>\n"
      "0x0040118a <main+106>:  call  0x00401090        ; <MPI_Finalize@plt>\n"
      "0x0040118f <main+111>:  xor   eax, eax\n"
      "0x00401191 <main+113>:  leave\n"
      "0x00401192 <main+114>:  ret");
}

}  // namespace gridlock::ui::doc_capture
