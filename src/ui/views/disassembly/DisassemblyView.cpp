/**
 * @file DisassemblyView.cpp
 * @brief Core DisassemblyView construction, BranchFlowGutter / DisassemblyTextEdit, and CfgGraphView.
 *
 * Implements the linear disassembly gutter/editor widgets, the interactive 2D
 * CfgGraphView canvas (hold-to-pan, trackpad scrolling, Space tap, and minimap),
 * and DisassemblyView's top toolbar, signature banner, and split container layout.
 */

#include "DisassemblyView.hpp"

#include <algorithm>
#include <cmath>

#include <QApplication>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QGraphicsItem>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QScrollBar>
#include <QShortcut>
#include <QShowEvent>
#include <QSplitter>
#include <QTextBlock>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>
#include <QWheelEvent>

#include "../../../core/managers/ThemeManager.hpp"

namespace gridlock::ui {

DisassemblyTextEdit::DisassemblyTextEdit(DisassemblyView* owner, QWidget* parent)
    : QPlainTextEdit(parent), m_owner(owner) {
    m_gutter = new BranchFlowGutter(this, owner);
    setViewportMargins(gutterWidth(), 0, 0, 0);
    connect(this, &QPlainTextEdit::blockCountChanged, this, [this](int) { setViewportMargins(gutterWidth(), 0, 0, 0); });
    connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect& rect, int dy) {
        if (dy != 0) m_gutter->scroll(0, dy);
        else m_gutter->update(0, rect.y(), m_gutter->width(), rect.height());
        if (rect.contains(viewport()->rect())) setViewportMargins(gutterWidth(), 0, 0, 0);
    });
}

void DisassemblyTextEdit::updateGutter() {
    setViewportMargins(gutterWidth(), 0, 0, 0);
    if (m_gutter) m_gutter->update();
}

int DisassemblyTextEdit::rowAtGutterY(int y) const {
    QTextBlock block = firstVisibleBlock();
    while (block.isValid()) {
        if (block.isVisible()) {
            const QRectF geom = blockBoundingGeometry(block).translated(contentOffset());
            if (geom.top() > height()) break;
            if (y >= static_cast<int>(std::floor(geom.top())) &&
                y < static_cast<int>(std::ceil(geom.bottom()))) {
                return block.blockNumber();
            }
        }
        block = block.next();
    }
    return -1;
}

QPoint DisassemblyTextEdit::gutterClickPointForRow(int row) const {
    if (row < 0 || !document()) return QPoint(-1, -1);
    const QTextBlock block = document()->findBlockByNumber(row);
    if (!block.isValid() || !block.isVisible()) return QPoint(-1, -1);
    const QRectF geom = blockBoundingGeometry(block).translated(contentOffset());
    return QPoint(gutterWidth() / 2, static_cast<int>(std::round(geom.center().y())));
}

void DisassemblyTextEdit::handleGutterClick(const QPoint& pos) {
    if (!m_owner) return;
    const int row = rowAtGutterY(pos.y());
    if (row < 0) return;
    const uint64_t addr = m_owner->addressForLine(row);
    // Ignore non-instruction banner, label, or section header rows cleanly.
    if (addr == 0ULL) return;
    (void)m_owner->toggleBreakpointAtAddress(addr);
}

void DisassemblyTextEdit::handleGutterHover(const QPoint& pos) {
    if (!m_owner || !m_gutter) return;
    const int row = rowAtGutterY(pos.y());
    const uint64_t addr = (row >= 0) ? m_owner->addressForLine(row) : 0ULL;
    m_gutter->setCursor(addr != 0ULL ? Qt::PointingHandCursor : Qt::ArrowCursor);
}

/** @brief Renders gutter background, line dividers, breakpoints, PC badges, bookmarks, and branch arcs. */
void DisassemblyTextEdit::paintGutter(QPaintEvent* event) {
    QPainter painter(m_gutter);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRect area = event->rect();
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QColor gutterBg = m_owner ? m_owner->activeCanvasBackgroundColor() : QColor(pal.canvasHex);
    painter.setPen(Qt::NoPen); painter.setBrush(gutterBg); painter.drawRect(area);
    painter.setPen(QPen(QColor(pal.borderHex), 1));
    painter.drawLine(m_gutter->width() - 1, area.top(), m_gutter->width() - 1, area.bottom());
    if (!m_owner) return;

    QHash<int, int> lineCenterY;
    QTextBlock firstVis = firstVisibleBlock();
    const int firstVisLine = firstVis.isValid() ? firstVis.blockNumber() : 0;
    const qreal firstTop = firstVis.isValid() ? blockBoundingGeometry(firstVis).translated(contentOffset()).top() : 0.0;
    qreal fallbackLineH = firstVis.isValid() ? blockBoundingRect(firstVis).height() : 0.0;
    if (fallbackLineH <= 0.0) fallbackLineH = fontMetrics().height();

    // Populate exact per-block centers for every visible block so headers/wrapping never cause drift.
    QTextBlock block = firstVis;
    while (block.isValid()) {
        const QRectF geom = blockBoundingGeometry(block).translated(contentOffset());
        if (geom.top() > area.bottom() + fallbackLineH) break;
        if (block.isVisible()) {
            lineCenterY.insert(block.blockNumber(), static_cast<int>(std::round(geom.center().y())));
        }
        block = block.next();
    }
    auto resolveCenterY = [&](int line) -> int {
        if (const auto it = lineCenterY.constFind(line); it != lineCenterY.cend()) return it.value();
        return static_cast<int>(std::round(firstTop + (line - firstVisLine) * fallbackLineH + fallbackLineH * 0.5));
    };

    const auto& arcs = m_owner->branchArcs();
    const int laneCount = (std::max)(1, static_cast<int>(arcs.size()));
    for (int idx = 0; idx < arcs.size(); ++idx) {
        const BranchArc& arc = arcs[idx];
        if (!lineCenterY.contains(arc.fromLine) && !lineCenterY.contains(arc.toLine)) continue;
        const int yFrom = resolveCenterY(arc.fromLine), yTo = resolveCenterY(arc.toLine);
        const int xRight = m_gutter->width() - 12;
        const int xLane = (std::max)(14, xRight - (6 + (idx % (std::min)(3, laneCount)) * 6));
        const bool isBackward = (yTo < yFrom);
        const QColor arcColor = !arc.isConditional ? QColor(pal.infoHex)
                              : (isBackward ? QColor(pal.errorHex) : QColor(pal.successHex));
        painter.setPen(QPen(arcColor, 1.4, Qt::SolidLine)); painter.setBrush(Qt::NoBrush);
        painter.drawLine(xRight, yFrom, xLane, yFrom);
        painter.drawLine(xLane, yFrom, xLane, yTo);
        painter.drawLine(xLane, yTo, xRight, yTo);
        painter.setPen(Qt::NoPen); painter.setBrush(arcColor);
        painter.drawEllipse(QPoint(xRight, yFrom), 2, 2);
        painter.drawPolygon(QPolygon({QPoint(xRight, yTo), QPoint(xRight - 5, yTo - 3), QPoint(xRight - 5, yTo + 3)}));
    }
    for (uint64_t bmAddr : m_owner->bookmarkedAddresses()) {
        const int bmLine = m_owner->lineForAddress(bmAddr);
        if (bmLine >= 0 && lineCenterY.contains(bmLine)) {
            const int cy = lineCenterY.value(bmLine);
            const QPolygon diamond({QPoint(7, cy - 5), QPoint(12, cy), QPoint(7, cy + 5), QPoint(2, cy)});
            const QColor bmCol(pal.warningHex);
            painter.setPen(QPen(bmCol.lighter(115), 0.9)); painter.setBrush(bmCol); painter.drawPolygon(diamond);
            painter.setPen(Qt::NoPen); painter.setBrush(gutterBg); painter.drawEllipse(QPoint(7, cy), 1, 1);
        }
    }
    // Paint exact instruction-address breakpoint markers aligned to the block's pixel center.
    for (uint64_t bpAddr : m_owner->breakpointAddresses()) {
        const int bpLine = m_owner->lineForAddress(bpAddr);
        if (bpLine >= 0 && lineCenterY.contains(bpLine)) {
            const int cy = lineCenterY.value(bpLine);
            const QColor bpCol(pal.errorHex);
            painter.setPen(QPen(pal.isDark ? bpCol.lighter(125) : bpCol.darker(125), 1.0));
            painter.setBrush(bpCol);
            painter.drawEllipse(QPointF(8.0, static_cast<qreal>(cy)), 4.5, 4.5);
        }
    }
    const int activeLine = m_owner->lineForAddress(m_owner->currentAddress());
    if (activeLine >= 0 && lineCenterY.contains(activeLine)) {
        const int cy = lineCenterY.value(activeLine);
        const QPolygon arrow({QPoint(m_gutter->width() - 10, cy - 4), QPoint(m_gutter->width() - 3, cy),
                              QPoint(m_gutter->width() - 10, cy + 4), QPoint(m_gutter->width() - 8, cy)});
        const QColor pcCol(pal.successHex);
        painter.setPen(QPen(pcCol.lighter(115), 0.9)); painter.setBrush(pcCol); painter.drawPolygon(arrow);
    }
}

void DisassemblyTextEdit::resizeEvent(QResizeEvent* event) {
    QPlainTextEdit::resizeEvent(event);
    const QRect cr = contentsRect();
    m_gutter->setGeometry(QRect(cr.left(), cr.top(), gutterWidth(), cr.height()));
}

BranchFlowGutter::BranchFlowGutter(DisassemblyTextEdit* editor, DisassemblyView* owner)
    : QWidget(editor), m_editor(editor), m_owner(owner) {
    setMouseTracking(true);
}
QSize BranchFlowGutter::sizeHint() const { return QSize(m_editor ? m_editor->gutterWidth() : 52, 0); }
void BranchFlowGutter::paintEvent(QPaintEvent* event) { if (m_editor) m_editor->paintGutter(event); }
void BranchFlowGutter::mousePressEvent(QMouseEvent* event) {
    if (event && event->button() == Qt::LeftButton && m_editor) {
        m_editor->handleGutterClick(event->pos());
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}
void BranchFlowGutter::mouseMoveEvent(QMouseEvent* event) {
    if (event && m_editor) m_editor->handleGutterHover(event->pos());
    QWidget::mouseMoveEvent(event);
}

void DisassemblyView::setBreakpointAddresses(const QSet<uint64_t>& addresses) {
    if (m_breakpointAddresses == addresses) return;
    m_breakpointAddresses = addresses;
    if (m_linearEdit) m_linearEdit->updateGutter();
}

void DisassemblyView::setBreakpointAddress(uint64_t address, bool enabled) {
    if (address == 0ULL) return;
    const bool changed = enabled ? !m_breakpointAddresses.contains(address) : m_breakpointAddresses.contains(address);
    if (!changed) return;
    if (enabled) m_breakpointAddresses.insert(address);
    else m_breakpointAddresses.remove(address);
    if (m_linearEdit) m_linearEdit->updateGutter();
}

bool DisassemblyView::toggleBreakpointAtAddress(uint64_t address) {
    if (address == 0ULL) return false;
    const bool nowSet = !m_breakpointAddresses.contains(address);
    if (nowSet) m_breakpointAddresses.insert(address);
    else m_breakpointAddresses.remove(address);
    if (m_linearEdit) m_linearEdit->updateGutter();
    emit addressBreakpointToggled(address, nowSet);
    return nowSet;
}

int DisassemblyView::gutterRowAtY(int y) const {
    return m_linearEdit ? m_linearEdit->rowAtGutterY(y) : -1;
}

uint64_t DisassemblyView::addressAtGutterY(int y) const {
    const int row = gutterRowAtY(y);
    return (row >= 0) ? addressForLine(row) : 0ULL;
}

QPoint DisassemblyView::gutterClickPointForAddress(uint64_t address) const {
    if (!m_linearEdit || address == 0ULL) return QPoint(-1, -1);
    const int row = lineForAddress(address);
    return (row >= 0) ? m_linearEdit->gutterClickPointForRow(row) : QPoint(-1, -1);
}

/** @brief Constructs the disassembly view, top toolbar, CFG scene, and split pane. */
DisassemblyView::DisassemblyView(QWidget* parent) : QWidget(parent) {
  setObjectName("DisassemblyView");
  auto* rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(0, 0, 0, 0);
  rootLayout->setSpacing(0);

  auto* headerWidget = new QWidget(this);
  headerWidget->setObjectName("cutterDisasmHeader");
  auto* headerLayout = new QHBoxLayout(headerWidget);
  headerLayout->setContentsMargins(4, 3, 4, 3);
  headerLayout->setSpacing(3);

  m_modeBadge = new QLabel(QStringLiteral("DISASM"), headerWidget);
  m_modeBadge->setObjectName(QStringLiteral("disasmModeBadge"));
  m_modeBadge->setAlignment(Qt::AlignCenter);
  m_modeBadge->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);

  m_headerBadge = new QLabel(tr("No binary loaded"), headerWidget);
  m_headerBadge->setObjectName("cutterDisasmBadge");
  m_headerBadge->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  m_headerBadge->setMinimumWidth(0);

  m_statsBadge = new QLabel(headerWidget);
  m_statsBadge->setObjectName("cutterDisasmStats");
  m_statsBadge->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  m_statsBadge->setMinimumWidth(0);

  auto makeHdrBtn = [&](const QString& label, const QString& objName, const QString& tip, bool checkable) {
    auto* btn = new QPushButton(label, headerWidget);
    btn->setObjectName(objName); btn->setCheckable(checkable); btn->setToolTip(tip);
    btn->setCursor(Qt::PointingHandCursor); btn->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
    return btn;
  };
  m_stepiBtn = makeHdrBtn(QStringLiteral("StepI"), QStringLiteral("disasmStepiBtn"), QStringLiteral("Step Instruction (stepi)"), false);
  m_nextiBtn = makeHdrBtn(QStringLiteral("NextI"), QStringLiteral("disasmNextiBtn"), QStringLiteral("Next Instruction (nexti) [Ctrl+Shift+F10]"), false);
  // Keep a hidden proxy button parented to DisassemblyView (outside #cutterDisasmHeader) for programmatic/legacy callers;
  // user-facing Revert All Patches lives in #menuEdit and the Disassembly context menu.
  m_revertPatchesBtn = new QPushButton(tr("Revert All Patches"), this);
  m_revertPatchesBtn->setObjectName(QStringLiteral("disasmRevertPatchesBtn"));
  m_revertPatchesBtn->setEnabled(false);
  m_revertPatchesBtn->hide();
  m_splitToggleBtn = makeHdrBtn(QStringLiteral("Split"), QStringLiteral("cutterSplitViewBtn"), QStringLiteral("Side-by-side CFG + Pseudo-C (Heuristic)"), true);
  m_modeToggleBtn = makeHdrBtn(tr("CFG (Space)"), QStringLiteral("cutterCfgToggleBtn"), tr("Toggle Linear / CFG Graph (Space)"), true);
  m_decompilerToggleBtn = makeHdrBtn(tr("Decompile"), QStringLiteral("cutterDecompilerBtn"), tr("Standalone Pseudo-C (Heuristic) View"), true);
  m_closeBtn = makeHdrBtn(QStringLiteral("\u00D7"), QStringLiteral("cutterDisasmCloseBtn"), tr("Close Disassembly Split (Ctrl+Alt+D)"), false);
  connect(m_stepiBtn, &QPushButton::clicked, this, &DisassemblyView::stepInstructionRequested);
  connect(m_nextiBtn, &QPushButton::clicked, this, &DisassemblyView::nextInstructionRequested);
  connect(m_revertPatchesBtn, &QPushButton::clicked, this, &DisassemblyView::revertAllPatches);
  connect(m_splitToggleBtn, &QPushButton::clicked, this, &DisassemblyView::setSplitGraphDecompilerMode);
  connect(m_modeToggleBtn, &QPushButton::clicked, this, &DisassemblyView::toggleViewMode);
  connect(m_decompilerToggleBtn, &QPushButton::clicked, this, &DisassemblyView::setDecompilerMode);
  connect(m_closeBtn, &QPushButton::clicked, this, &DisassemblyView::closeRequested);

  headerLayout->addWidget(m_modeBadge, 0);
  headerLayout->addWidget(m_headerBadge, 2); headerLayout->addWidget(m_statsBadge, 1);
  headerLayout->addWidget(m_stepiBtn, 0); headerLayout->addWidget(m_nextiBtn, 0);
  headerLayout->addWidget(m_splitToggleBtn, 0); headerLayout->addWidget(m_decompilerToggleBtn, 0);
  headerLayout->addWidget(m_modeToggleBtn, 0); headerLayout->addWidget(m_closeBtn, 0);
  rootLayout->addWidget(headerWidget);

  const auto sigPal = gridlock::core::ThemeManager::activePalette();
  auto* sigBar = new QWidget(this);
  sigBar->setObjectName("disasmSignatureBar");
  sigBar->setStyleSheet(QStringLiteral("background: %1; border-bottom: 1px solid %2;").arg(sigPal.canvasHex, sigPal.borderHex));
  auto* sigLayout = new QHBoxLayout(sigBar);
  sigLayout->setContentsMargins(8, 2, 8, 2);
  sigLayout->setSpacing(4);
  m_signatureLabel = new QLabel(m_functionSignature, sigBar);
  m_signatureLabel->setObjectName("disasmSignatureLabel");
  m_signatureLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  m_signatureLabel->setMinimumWidth(0);
  m_functionBannerLabel = m_signatureLabel;
  const QString sigColor = sigPal.isDark ? sigPal.warningHex : sigPal.textHex;
  const QFont sigCodeF = core::ThemeManager::codeFont();
  const QString sigPtStr = QString::number((std::max)(8.0, sigCodeF.pointSizeF() > 0.0 ? sigCodeF.pointSizeF() : 9.0), 'f', 1);
  m_signatureLabel->setStyleSheet(QStringLiteral("color: %1; font-family: %2; font-size: %3pt; font-weight: 600;")
                                      .arg(sigColor, core::ThemeManager::codeFontCssStack(), sigPtStr));
  sigLayout->addWidget(m_signatureLabel, 1);
  rootLayout->addWidget(sigBar);

  auto* splitSplitter = new QSplitter(Qt::Horizontal, this);
  splitSplitter->setObjectName("disasmSplitContainer");
  splitSplitter->setContentsMargins(0, 0, 0, 0);
  splitSplitter->setHandleWidth(4);
  splitSplitter->setChildrenCollapsible(false);
  splitSplitter->setOpaqueResize(true);
  m_splitViewContainer = splitSplitter;

  m_stack = new QStackedWidget(splitSplitter);
  m_stack->setContentsMargins(0, 0, 0, 0);

  m_linearEdit = new DisassemblyTextEdit(this, m_stack);
  m_linearEdit->setObjectName("cutterLinearDisasm");
  m_linearEdit->setReadOnly(true);
  m_linearEdit->setFrameShape(QFrame::NoFrame);
  m_linearEdit->setLineWrapMode(QPlainTextEdit::NoWrap);
  QFont f("JetBrains Mono"); f.setStyleHint(QFont::Monospace); f.setPointSize(10); m_linearEdit->setFont(f);
  m_highlighter = new AsmSyntaxHighlighter(m_linearEdit->document());
  m_linearEdit->setContextMenuPolicy(Qt::CustomContextMenu);
  if (m_linearEdit->viewport()) {
    m_linearEdit->viewport()->setMouseTracking(true);
    m_linearEdit->viewport()->installEventFilter(this);
  }
  connect(m_linearEdit, &QPlainTextEdit::cursorPositionChanged, this, [this]() {
    updateSelectedInstructionMetadata(selectedInstructionAddress());
  });
  connect(m_linearEdit, &QPlainTextEdit::customContextMenuRequested, this, [this](const QPoint& pos) {
    const int lineIdx = m_linearEdit->cursorForPosition(pos).blockNumber();
    const auto it = m_lineToAddr.find(lineIdx);
    execAddressContextMenu((it != m_lineToAddr.end()) ? it->second : m_currentAddress,
                           m_linearEdit->viewport()->mapToGlobal(pos),
                           m_linearEdit->createStandardContextMenu());
  });

  /** @brief Interactive CFG QGraphicsView with hold-to-pan, horizontal wheel/key navigation, and minimap. */
  class CfgGraphView : public QGraphicsView {
  public:
    explicit CfgGraphView(DisassemblyView* owner, QGraphicsScene* sc, QWidget* p = nullptr)
        : QGraphicsView(sc, p), m_owner(owner) {
      setFocusPolicy(Qt::StrongFocus);
    }

  protected:
    void setPanCursor(bool active) {
      const Qt::CursorShape shape = active ? Qt::ClosedHandCursor : Qt::ArrowCursor;
      setCursor(shape);
      if (viewport()) viewport()->setCursor(shape);
    }
    void endPan(bool releaseSpace = false) {
      m_panning = false; m_minimapDragging = false; m_leftCandidate = false; m_didPanDrag = false;
      if (releaseSpace) { m_spaceHeld = false; m_spacePanned = false; }
      setPanCursor(false);
    }
    void panToMinimapPos(const QPoint& vpPos) {
      if (!m_owner || !scene()) return;
      const QRect mm = m_owner->minimapRect();
      const QRect inner = mm.adjusted(4, 4, -4, -4);
      const QRectF scRect = scene()->sceneRect();
      if (inner.width() <= 0 || inner.height() <= 0 || scRect.width() <= 1.0 || scRect.height() <= 1.0) return;
      const qreal rx = std::clamp<qreal>((vpPos.x() - inner.left()) / static_cast<qreal>(inner.width()), 0.0, 1.0);
      const qreal ry = std::clamp<qreal>((vpPos.y() - inner.top()) / static_cast<qreal>(inner.height()), 0.0, 1.0);
      m_owner->m_cfgUserScrolled = true;
      centerOn(scRect.left() + rx * scRect.width(), scRect.top() + ry * scRect.height());
    }
    bool event(QEvent* e) override {
      if (e && e->type() == QEvent::ShortcutOverride && m_owner && m_owner->isGraphMode()) {
        if (static_cast<QKeyEvent*>(e)->key() == Qt::Key_Space) { e->accept(); return true; }
      }
      return QGraphicsView::event(e);
    }
    void mousePressEvent(QMouseEvent* e) override {
      m_didPanDrag = false; m_leftCandidate = false; m_minimapDragging = false;
      if (e->button() == Qt::LeftButton && m_owner && m_owner->isGraphMinimapVisible() &&
          m_owner->minimapRect().contains(e->pos())) {
        m_minimapDragging = true;
        setPanCursor(true);
        panToMinimapPos(e->pos());
        e->accept();
        return;
      }
      if (e->button() == Qt::MiddleButton || (e->button() == Qt::LeftButton && (m_spaceHeld || !itemAt(e->pos())))) {
        m_panning = true; m_lastPanPos = e->pos(); setPanCursor(true);
        if (m_spaceHeld) m_spacePanned = true;
        e->accept(); return;
      }
      if (e->button() == Qt::LeftButton) { m_leftCandidate = true; m_pressPos = e->pos(); m_lastPanPos = e->pos(); }
      QGraphicsView::mousePressEvent(e);
    }
    void mouseMoveEvent(QMouseEvent* e) override {
      if (m_minimapDragging && (e->buttons() & Qt::LeftButton)) {
        panToMinimapPos(e->pos());
        e->accept();
        return;
      }
      if (!m_panning && m_leftCandidate && (e->buttons() & Qt::LeftButton) &&
          (e->pos() - m_pressPos).manhattanLength() >= QApplication::startDragDistance()) {
        m_panning = true; m_didPanDrag = true; m_lastPanPos = e->pos(); setPanCursor(true);
      }
      if (m_panning) {
        const QPoint delta = e->pos() - m_lastPanPos; m_lastPanPos = e->pos();
        if (m_owner) m_owner->m_cfgUserScrolled = true;
        if (horizontalScrollBar()) horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta.x());
        if (verticalScrollBar()) verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
        e->accept(); return;
      }
      QGraphicsView::mouseMoveEvent(e);
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
      if (m_minimapDragging) { endPan(false); e->accept(); return; }
      const bool hadDrag = m_panning && (m_didPanDrag || e->button() == Qt::MiddleButton || m_spaceHeld);
      endPan(false);
      if (hadDrag) { e->accept(); return; }
      if (e->button() == Qt::LeftButton && m_owner) {
        if (QGraphicsItem* item = itemAt(e->pos())) {
          const QVariant v = item->data(Qt::UserRole);
          if (v.isValid() && v.toULongLong() != 0ULL) { m_owner->seekToAddress(v.toULongLong()); emit m_owner->addressSelected(v.toULongLong()); }
        }
      }
      QGraphicsView::mouseReleaseEvent(e);
    }
    void focusOutEvent(QFocusEvent* e) override { endPan(true); QGraphicsView::focusOutEvent(e); }
    void leaveEvent(QEvent* e) override { if (!m_panning) setPanCursor(false); QGraphicsView::leaveEvent(e); }
    bool viewportEvent(QEvent* e) override {
      if (e && e->type() == QEvent::Leave && !m_panning) setPanCursor(false);
      return QGraphicsView::viewportEvent(e);
    }
    void wheelEvent(QWheelEvent* e) override {
      if (m_owner) m_owner->m_cfgUserScrolled = true;
      const QPoint px = e->pixelDelta(), ang = e->angleDelta();
      const int dx = (px.x() != 0) ? px.x() : ((e->modifiers() & Qt::ShiftModifier) ? (px.y() != 0 ? px.y() : ang.y()) : ang.x());
      if (dx != 0 && horizontalScrollBar()) {
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - dx);
        if ((e->modifiers() & Qt::ShiftModifier) || (px.x() != 0 && px.y() == 0) || (ang.x() != 0 && ang.y() == 0)) { e->accept(); return; }
      }
      QGraphicsView::wheelEvent(e);
    }
    void keyPressEvent(QKeyEvent* e) override {
      if (e->key() == Qt::Key_Space && !e->isAutoRepeat() && m_owner && m_owner->isGraphMode()) { m_spaceHeld = true; m_spacePanned = false; e->accept(); return; }
      if (e->key() == Qt::Key_Left || e->key() == Qt::Key_Right) {
        if (m_owner) m_owner->m_cfgUserScrolled = true;
        if (horizontalScrollBar()) horizontalScrollBar()->setValue(horizontalScrollBar()->value() + ((e->key() == Qt::Key_Left) ? -48 : 48));
        e->accept(); return;
      }
      if (e->key() == Qt::Key_Home && m_owner) { m_owner->m_cfgUserScrolled = false; m_owner->alignCfgViewportToActiveBlock(true); e->accept(); return; }
      QGraphicsView::keyPressEvent(e);
    }
    void keyReleaseEvent(QKeyEvent* e) override {
      if (e->key() == Qt::Key_Space && !e->isAutoRepeat() && m_spaceHeld) {
        const bool didPan = m_spacePanned; m_spaceHeld = false; m_spacePanned = false;
        if (!m_panning) setPanCursor(false);
        if (!didPan && m_owner && m_owner->isGraphMode()) m_owner->toggleViewMode();
        e->accept(); return;
      }
      QGraphicsView::keyReleaseEvent(e);
    }
    void showEvent(QShowEvent* e) override {
      QGraphicsView::showEvent(e);
      if (m_owner) {
        m_owner->repositionMinimapOverlay();
        if (!m_owner->m_cfgUserScrolled) m_owner->alignCfgViewportToActiveBlock(false);
      }
    }
    void resizeEvent(QResizeEvent* e) override {
      QGraphicsView::resizeEvent(e);
      if (m_owner) {
        m_owner->repositionMinimapOverlay();
        if (!m_owner->m_cfgUserScrolled) m_owner->alignCfgViewportToActiveBlock(false);
      }
    }
    void drawForeground(QPainter* painter, const QRectF& /*rect*/) override {
      if (!m_owner || !m_owner->isGraphMinimapVisible() || !scene()) return;
      const QRectF scRect = scene()->sceneRect();
      if (scRect.width() <= 1.0 || scRect.height() <= 1.0) return;
      const auto pal = gridlock::core::ThemeManager::activePalette();
      painter->save();
      painter->resetTransform();
      const QRect mm = m_owner->minimapRect();
      painter->setRenderHint(QPainter::Antialiasing, true);
      QColor bgFill(pal.headerHex);
      bgFill.setAlpha(pal.isDark ? 228 : 238);
      painter->fillRect(mm, bgFill);
      painter->setPen(QPen(QColor(pal.borderHex), 1));
      painter->drawRect(mm.adjusted(0, 0, -1, -1));
      const QRect inner = mm.adjusted(4, 4, -4, -4);
      const qreal sx = inner.width() / scRect.width(), sy = inner.height() / scRect.height();
      const QColor idleFill(pal.isDark ? pal.hoverHex : pal.canvasHex);
      const QColor occFill = pal.isDark ? QColor(pal.successHex).darker(230) : QColor(pal.accentHex).lighter(170);
      for (QGraphicsItem* item : scene()->items()) {
        if (qAbs(item->zValue() - 1.0) >= 0.05) continue;
        const QRectF br = item->sceneBoundingRect();
        const QRectF miniRect(inner.left() + (br.left() - scRect.left()) * sx, inner.top() + (br.top() - scRect.top()) * sy,
                              (std::max)(4.0, br.width() * sx), (std::max)(3.0, br.height() * sy));
        const QVector<int> occ = m_owner->ranksAtBlock(item->data(Qt::UserRole).toULongLong());
        painter->fillRect(miniRect, occ.isEmpty() ? idleFill : occFill);
        painter->setPen(QPen(occ.isEmpty() ? QColor(pal.borderHex) : QColor(pal.successHex), 1));
        painter->drawRect(miniRect);
        if (!occ.isEmpty()) {
          painter->setBrush(occ.contains(0) ? QColor(pal.warningHex) : QColor(pal.successHex));
          painter->setPen(Qt::NoPen);
          painter->drawEllipse(miniRect.center(), 2.2, 2.2);
        }
      }
      const QRectF visScene = mapToScene(viewport()->rect()).boundingRect();
      const QRectF vpMini(inner.left() + (visScene.left() - scRect.left()) * sx, inner.top() + (visScene.top() - scRect.top()) * sy,
                          std::min<qreal>(inner.width(), visScene.width() * sx), std::min<qreal>(inner.height(), visScene.height() * sy));
      painter->setBrush(Qt::NoBrush);
      painter->setPen(QPen(QColor(pal.accentHex), 1.3));
      painter->drawRect(vpMini.intersected(QRectF(inner)));
      painter->restore();
    }

  private:
    DisassemblyView* m_owner = nullptr;
    bool m_panning = false, m_minimapDragging = false, m_leftCandidate = false, m_didPanDrag = false, m_spaceHeld = false, m_spacePanned = false;
    QPoint m_pressPos, m_lastPanPos;
  };

  m_cfgScene = new QGraphicsScene(this);
  m_cfgView = new CfgGraphView(this, m_cfgScene, m_stack);
  m_cfgView->setObjectName("cutterCfgGraphView"); m_cfgView->setFrameShape(QFrame::NoFrame);
  m_cfgView->setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
  m_cfgView->setDragMode(QGraphicsView::NoDrag); m_cfgView->setCursor(Qt::ArrowCursor);
  m_cfgView->setViewportUpdateMode(QGraphicsView::FullViewportUpdate);
  m_cfgView->setBackgroundBrush(QColor(0x16, 0x18, 0x1d)); m_cfgView->setMinimumWidth(180);
  if (m_cfgView->viewport()) { m_cfgView->viewport()->setCursor(Qt::ArrowCursor); m_cfgView->viewport()->installEventFilter(this); }
  m_minimapToggleBtn = new QPushButton(tr("Minimap"), m_cfgView->viewport());
  m_minimapToggleBtn->setObjectName(QStringLiteral("cutterMinimapToggleBtn"));
  m_minimapToggleBtn->setCheckable(true);
  m_minimapToggleBtn->setChecked(m_graphMinimapVisible);
  m_minimapToggleBtn->setToolTip(tr("Show/Hide CFG Minimap"));
  m_minimapToggleBtn->setCursor(Qt::PointingHandCursor);
  m_minimapToggleBtn->setFixedHeight(20);
  m_minimapToggleBtn->hide();
  connect(m_minimapToggleBtn, &QPushButton::toggled, this, &DisassemblyView::setGraphMinimapVisible);
  auto markUserScrolled = [this]() { if (!m_aligningCfgViewport) m_cfgUserScrolled = true; };
  if (m_cfgView->horizontalScrollBar()) connect(m_cfgView->horizontalScrollBar(), &QScrollBar::valueChanged, this, markUserScrolled);
  if (m_cfgView->verticalScrollBar()) connect(m_cfgView->verticalScrollBar(), &QScrollBar::valueChanged, this, markUserScrolled);
  m_stack->addWidget(m_linearEdit); m_stack->addWidget(m_cfgView); m_stack->setCurrentIndex(0);

  m_linearEdit->setPlaceholderText(tr("No disassembly loaded. Open a binary or pause a debug session to inspect instructions."));
  setupDecompilerUi(splitSplitter, f);
  rootLayout->addWidget(splitSplitter, 1);

  auto* linearSpaceShortcut = new QShortcut(QKeySequence(Qt::Key_Space), m_linearEdit);
  linearSpaceShortcut->setContext(Qt::WidgetWithChildrenShortcut);
  connect(linearSpaceShortcut, &QShortcut::activated, this, &DisassemblyView::toggleViewMode);
  auto* cfgSpaceShortcut = new QShortcut(QKeySequence(Qt::Key_Space), m_cfgView);
  cfgSpaceShortcut->setContext(Qt::WidgetShortcut);
  connect(cfgSpaceShortcut, &QShortcut::activated, this, &DisassemblyView::toggleViewMode);
  if (m_cfgView->viewport()) {
    auto* cfgVpSpaceShortcut = new QShortcut(QKeySequence(Qt::Key_Space), m_cfgView->viewport());
    cfgVpSpaceShortcut->setContext(Qt::WidgetShortcut);
    connect(cfgVpSpaceShortcut, &QShortcut::activated, this, &DisassemblyView::toggleViewMode);
  }

  auto* xShortcut = new QShortcut(QKeySequence(Qt::Key_X), this);
  xShortcut->setContext(Qt::WidgetWithChildrenShortcut);
  connect(xShortcut, &QShortcut::activated, this, [this]() { openXrefInspector(m_currentAddress); });

  auto* patchShortcut = new QShortcut(QKeySequence(Qt::ALT | Qt::Key_P), this);
  patchShortcut->setContext(Qt::WidgetWithChildrenShortcut);
  connect(patchShortcut, &QShortcut::activated, this, [this]() { promptPatchInstructionDialog(selectedInstructionAddress()); });

  m_cfgRebuildTimer = new QTimer(this);
  m_cfgRebuildTimer->setSingleShot(true);
  m_cfgRebuildTimer->setInterval(16);
  connect(m_cfgRebuildTimer, &QTimer::timeout, this, [this]() {
    if (!m_cfgRebuildPending) return;
    if (!m_graphMode) { m_cfgRebuildPending = false; return; }
    if (!isVisible()) return;
    rebuildCfgScene();
  });

  installEventFilter(this);
  reloadStyle();
  connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeChanged,
          this, [this](const QString&) {
            gridlock::core::ThemeManager::syncOrDeferTheme(
                this, [this]() { reloadStyle(); });
          });
  clear();
}

void DisassemblyView::scheduleCfgRebuild(bool force) {
  if (!m_graphMode) return;
  if (!force && !m_cfgRebuildPending &&
      m_currentAddress == m_lastCfgBuiltAddress &&
      m_rankAddresses == m_lastCfgBuiltRankPcs) {
    return;
  }
  m_cfgRebuildPending = true;
  if (!isVisible()) return;
  if (m_cfgRebuildTimer) m_cfgRebuildTimer->start();
  else rebuildCfgScene();
}

void DisassemblyView::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  if (m_cfgRebuildPending && m_graphMode) {
    rebuildCfgScene();
  }
}

QString DisassemblyView::defaultStartupDisassembly() {
  return QStringLiteral(
      "0x00401120 <main+0>:  endbr64                 ; MPI_Init prologue\n"
      "0x00401124 <main+4>:  push  rbp\n"
      "0x00401125 <main+5>:  mov   rbp, rsp\n"
      "0x00401128 <main+8>:  sub   rsp, 0x90         ; DeeplyNested data[3]\n"
      "0x0040112f <main+15>: lea   rdi, [rbp-0x88]   ; &argc\n"
      "0x00401136 <main+22>: lea   rsi, [rbp-0x90]   ; &argv\n"
      "0x0040113d <main+29>: call  0x00401050        ; <MPI_Init@plt>\n"
      "0x00401142 <main+34>: mov   dword [rbp-0x4], 0x0\n"
      "0x00401149 <main+41>: cmp   dword [rbp-0x4], 0x2\n"
      "0x0040114d <main+45>: jg    0x00401178        ; exit rank init loop\n"
      "0x0040114f <main+47>: mov   eax, dword [rbp-0x4]\n"
      "0x00401152 <main+50>: cmp   eax, 0x0\n"
      "0x00401155 <main+53>: je    0x00401168        ; branch if rank == 0\n"
      "0x00401157 <main+55>: movsd xmm0, qword [rip+0xea9]\n"
      "0x0040115f <main+63>: add   dword [rbp-0x4], 0x1\n"
      "0x00401163 <main+67>: jmp   0x00401149        ; loop back -> 0x401149\n"
      "0x00401168 <main+72>: xor   eax, eax          ; rank 0 coordinator\n"
      "0x0040116a <main+74>: add   dword [rbp-0x4], 0x1\n"
      "0x0040116e <main+78>: jmp   0x00401149        ; rejoin loop header\n"
      "0x00401178 <main+88>: call  0x00401060        ; <MPI_Finalize@plt>\n"
      "0x0040117d <main+93>: mov   eax, 0x0\n"
      "0x00401182 <main+98>: leave\n"
      "0x00401183 <main+99>: ret");
}

void DisassemblyView::alignCfgViewportToActiveBlock(bool forceLeftAnchor) {
  if (!m_cfgView || !m_cfgScene || m_activeCfgBlockRect.isNull()) return;
  const QWidget* vp = m_cfgView->viewport();
  const int vpW = vp ? vp->width() : m_cfgView->width();
  const int vpH = vp ? vp->height() : m_cfgView->height();
  if (vpW <= 0 || vpH <= 0) return;
  const bool anchorLeft = forceLeftAnchor || (m_activeCfgBlockRect.width() > static_cast<qreal>(vpW - 48));
  const qreal targetCenterX = anchorLeft ? (m_activeCfgBlockRect.left() - 24.0 + static_cast<qreal>(vpW) * 0.5)
                                         : m_activeCfgBlockRect.center().x();
  qreal targetCenterY = m_activeCfgBlockRect.center().y();
  if (m_activeCfgInstY >= 0.0 && m_activeCfgBlockRect.height() > static_cast<qreal>(vpH - 32)) {
    targetCenterY = std::clamp(m_activeCfgInstY, m_activeCfgBlockRect.top() + static_cast<qreal>(vpH) * 0.35, m_activeCfgBlockRect.bottom());
  }
  m_aligningCfgViewport = true;
  m_cfgView->centerOn(targetCenterX, targetCenterY);
  m_aligningCfgViewport = false;
}

void DisassemblyView::setDecodedInstructions(const QVector<gridlock::core::DecodedInstruction>& instructions) {
  m_decodedInstructions = instructions;
  m_decodedByAddr.clear();
  m_decodedByAddr.reserve(instructions.size());
  for (const auto& insn : instructions) m_decodedByAddr.insert(insn.address, insn);
}

QString DisassemblyView::instructionRegisterSummary(uint64_t address) const {
  const auto it = m_decodedByAddr.constFind(address);
  if (it == m_decodedByAddr.cend()) return {};
  QStringList parts;
  if (!it->regsRead.isEmpty()) parts.append(QStringLiteral("R: %1").arg(it->regsRead.join(QStringLiteral(", "))));
  if (!it->regsWritten.isEmpty()) parts.append(QStringLiteral("W: %1").arg(it->regsWritten.join(QStringLiteral(", "))));
  return parts.join(QStringLiteral(" | "));
}

QString DisassemblyView::instructionTooltipText(uint64_t address) const {
  const auto it = m_decodedByAddr.constFind(address);
  if (it == m_decodedByAddr.cend()) return {};
  const auto& insn = *it;
  QStringList lines;
  const QString body = insn.operands.isEmpty() ? insn.mnemonic : (insn.mnemonic + QLatin1Char(' ') + insn.operands);
  lines.append(QStringLiteral("0x%1  %2  (%3 B)")
                   .arg(insn.address, 8, 16, QChar('0'))
                   .arg(body)
                   .arg(insn.bytes.size()));
  if (!insn.regsRead.isEmpty()) lines.append(tr("Reads: %1").arg(insn.regsRead.join(QStringLiteral(", "))));
  if (!insn.regsWritten.isEmpty()) lines.append(tr("Writes: %1").arg(insn.regsWritten.join(QStringLiteral(", "))));
  if (insn.branchTarget != 0ULL) {
    lines.append(tr("Target: 0x%1").arg(insn.branchTarget, 8, 16, QChar('0')));
  }
  return lines.join(QLatin1Char('\n'));
}

void DisassemblyView::updateSelectedInstructionMetadata(uint64_t address) {
  const QString regSummary = instructionRegisterSummary(address);
  const QString baseHeaderTip = m_activeSymbol.isEmpty()
                                    ? QString()
                                    : tr("%1 @ 0x%2").arg(m_activeSymbol).arg(address, 6, 16, QChar('0'));
  if (m_headerBadge) {
    m_headerBadge->setToolTip(regSummary.isEmpty() ? baseHeaderTip
                                                   : (baseHeaderTip + QStringLiteral("\n") + regSummary));
  }
  if (m_statsBadge) {
    m_statsBadge->setToolTip(regSummary);
  }
}

}  // namespace gridlock::ui
