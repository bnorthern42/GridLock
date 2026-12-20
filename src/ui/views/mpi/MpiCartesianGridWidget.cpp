/**
 * @file MpiCartesianGridWidget.cpp
 * @brief Implementation of the compact 2D/3D Cartesian topology grid overlay for `MPI_Cart_create`.
 */

#include "MpiCartesianGridWidget.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <algorithm>
#include <utility>

#include <QColor>
#include <QFont>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {

QColor statusAccentForRank(const QString& state, const gridlock::core::ThemeManager::ThemePalette& pal) {
    const QString s = state.trimmed().toLower();
    if (s.contains(QStringLiteral("deadlock")) || s.contains(QStringLiteral("diverg")) ||
        s.contains(QStringLiteral("error")) || s.contains(QStringLiteral("crash"))) {
        return QColor(pal.errorHex);
    }
    if (s.contains(QStringLiteral("stop")) || s.contains(QStringLiteral("pause")) ||
        s.contains(QStringLiteral("break")) || s.contains(QStringLiteral("wait"))) {
        return QColor(pal.warningHex);
    }
    if (s.contains(QStringLiteral("run"))) {
        return QColor(pal.successHex);
    }
    return QColor(pal.mutedTextHex);
}

}  // namespace

// -----------------------------------------------------------------------------
// MpiCartesianGridCanvas
// -----------------------------------------------------------------------------

MpiCartesianGridCanvas::MpiCartesianGridCanvas(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("cartGridCanvas"));
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

QSize MpiCartesianGridCanvas::sizeHint() const {
    const QFontMetrics fm(gridlock::core::ThemeManager::codeFont());
    return QSize(240, (std::max)(88, fm.height() * 5 + 24));
}

QSize MpiCartesianGridCanvas::minimumSizeHint() const {
    const QFontMetrics fm(gridlock::core::ThemeManager::codeFont());
    return QSize(140, (std::max)(64, fm.height() * 3 + 20));
}

void MpiCartesianGridCanvas::setCommunicator(
    const std::optional<gridlock::core::mpi::MpiCommunicatorInfo>& comm) {
    const bool sameComm = m_comm.has_value() && comm.has_value() && m_comm->id == comm->id;
    m_comm = comm;
    if (sameComm && m_comm->cart.isValid() && m_comm->cart.ndims >= 3 && m_comm->cart.dims.at(2) > 0) {
        m_zSlice = (std::clamp)(m_zSlice, 0, m_comm->cart.dims.at(2) - 1);
    } else {
        m_zSlice = 0;
    }
    recomputeCellRects();
    update();
}

void MpiCartesianGridCanvas::setZSlice(int zSlice) {
    if (m_zSlice == zSlice) return;
    m_zSlice = zSlice;
    recomputeCellRects();
    update();
}

void MpiCartesianGridCanvas::setSelectedWorldRank(int worldRank) {
    if (m_selectedWorldRank == worldRank) return;
    m_selectedWorldRank = worldRank;
    update();
}

void MpiCartesianGridCanvas::setRankStateStrings(const QHash<int, QString>& stateByWorldRank) {
    m_stateByWorldRank = stateByWorldRank;
    update();
}

void MpiCartesianGridCanvas::refreshLayout() {
    recomputeCellRects();
    update();
}

void MpiCartesianGridCanvas::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    recomputeCellRects();
}

void MpiCartesianGridCanvas::recomputeCellRects() {
    m_cells.clear();
    if (!m_comm.has_value() || !m_comm->cart.isValid()) return;

    const auto& cart = m_comm->cart;
    const int rows = (std::clamp)(cart.dims.at(0), 1, gridlock::core::mpi::kMaxSingleHostMpiRanks);
    const int cols = (cart.ndims >= 2)
                         ? (std::clamp)(cart.dims.at(1), 1, gridlock::core::mpi::kMaxSingleHostMpiRanks)
                         : 1;
    if (rows > gridlock::core::mpi::kMaxSingleHostMpiRanks / cols) return;
    const int zMax = (cart.ndims >= 3) ? (std::max)(1, cart.dims.at(2)) : 1;
    const int z = (std::clamp)(m_zSlice, 0, zMax - 1);

    // Pre-index (r, c) -> worldRank for the active Z-slice in O(ranks) instead of scanning per cell.
    QVector<int> rankGrid(rows * cols, -1);
    for (auto it = cart.coordsByWorldRank.constBegin(); it != cart.coordsByWorldRank.constEnd(); ++it) {
        const QVector<int>& coords = it.value();
        if (coords.size() < cart.ndims) continue;
        const int r = coords.at(0);
        const int c = (cart.ndims >= 2) ? coords.at(1) : 0;
        const int cz = (cart.ndims >= 3) ? coords.at(2) : 0;
        if (cz == z && r >= 0 && r < rows && c >= 0 && c < cols) {
            rankGrid[r * cols + c] = it.key();
        }
    }

    const int viewW = (width() > 0) ? width() : sizeHint().width();
    const int viewH = (height() > 0) ? height() : sizeHint().height();
    const double pad = (viewW < 64 || viewH < 48) ? 2.0 : 8.0;
    const double rawW = (std::max)(1.0, static_cast<double>(viewW) - 2.0 * pad);
    const double rawH = (std::max)(1.0, static_cast<double>(viewH) - 2.0 * pad);
    const double gapX = (cols > 1 && rawW > static_cast<double>(cols) * 14.0) ? 4.0
                        : (cols > 1 && rawW > static_cast<double>(cols) * 6.0 ? 1.0 : 0.0);
    const double gapY = (rows > 1 && rawH > static_cast<double>(rows) * 14.0) ? 4.0
                        : (rows > 1 && rawH > static_cast<double>(rows) * 6.0 ? 1.0 : 0.0);
    const double availW = (std::max)(1.0, rawW - gapX * static_cast<double>(cols - 1));
    const double availH = (std::max)(1.0, rawH - gapY * static_cast<double>(rows - 1));
    const double cellW = availW / static_cast<double>(cols);
    const double cellH = availH / static_cast<double>(rows);

    m_cells.reserve(rows * cols);
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            const int worldRank = rankGrid.at(r * cols + c);
            const int subRank = (worldRank >= 0) ? m_comm->subRankForWorldRank(worldRank) : -1;
            const double x = pad + static_cast<double>(c) * (cellW + gapX);
            const double y = pad + static_cast<double>(r) * (cellH + gapY);
            m_cells.append(CellHit{worldRank, subRank, r, c, z, QRectF(x, y, cellW, cellH)});
        }
    }
}

void MpiCartesianGridCanvas::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const auto pal = gridlock::core::ThemeManager::activePalette();
    p.fillRect(rect(), QColor(pal.canvasHex));

    if (!m_comm.has_value() || !m_comm->cart.isValid()) {
        p.setPen(QColor(pal.mutedTextHex));
        p.drawText(rect(), Qt::AlignCenter, tr("Non-Cartesian communicator"));
        return;
    }

    const auto& cart = m_comm->cart;
    const bool periodicRows = (!cart.periods.isEmpty() && cart.periods.at(0));
    const bool periodicCols = (cart.periods.size() >= 2 && cart.periods.at(1));

    // Subtle dashed periodic torus frame along wrapped axes.
    if (periodicRows || periodicCols) {
        QPen wrapPen(QColor(pal.accentHex), 1.0, Qt::DashLine);
        p.setPen(wrapPen);
        const QRectF frame = QRectF(rect()).adjusted(3.0, 3.0, -3.0, -3.0);
        if (periodicRows) {
            p.drawLine(frame.topLeft(), frame.topRight());
            p.drawLine(frame.bottomLeft(), frame.bottomRight());
        }
        if (periodicCols) {
            p.drawLine(frame.topLeft(), frame.bottomLeft());
            p.drawLine(frame.topRight(), frame.bottomRight());
        }
    }

    QFont codeF = gridlock::core::ThemeManager::codeFont();
    codeF.setPointSizeF((std::max)(7.5, codeF.pointSizeF() - 1.0));
    p.setFont(codeF);
    const QFontMetrics fm(codeF);

    const QColor cellFill(pal.headerHex);
    const QColor borderCol(pal.borderHex);
    const QColor textCol(pal.textHex);
    const QColor mutedCol(pal.mutedTextHex);
    const QColor accentCol(pal.accentHex);

    for (const auto& cell : std::as_const(m_cells)) {
        const bool selected = (cell.worldRank >= 0 && cell.worldRank == m_selectedWorldRank);
        const QColor stCol = (cell.worldRank >= 0)
                                 ? statusAccentForRank(m_stateByWorldRank.value(cell.worldRank), pal)
                                 : borderCol;
        p.setBrush(cellFill);
        p.setPen(QPen(selected ? accentCol : stCol, selected ? 2.0 : 1.1));
        p.drawRoundedRect(cell.rect, 3.0, 3.0);

        const int innerW = static_cast<int>(cell.rect.width()) - 6;
        if (innerW < 8 || cell.rect.height() < fm.height()) {
            continue;
        }
        if (cell.worldRank < 0) {
            p.setPen(mutedCol);
            p.drawText(cell.rect, Qt::AlignCenter, QStringLiteral("-"));
            continue;
        }

        const QString rankText = (cell.subRank >= 0 && cell.subRank != cell.worldRank)
                                     ? QStringLiteral("r%1 (W%2)").arg(cell.subRank).arg(cell.worldRank)
                                     : QStringLiteral("W%1").arg(cell.worldRank);
        if (cell.rect.height() >= fm.height() * 2 + 4) {
            const QString coordText =
                (cart.ndims == 3)
                    ? QStringLiteral("(%1,%2,%3)").arg(cell.coord0).arg(cell.coord1).arg(cell.coord2)
                    : (cart.ndims == 2
                           ? QStringLiteral("(%1,%2)").arg(cell.coord0).arg(cell.coord1)
                           : QStringLiteral("(%1)").arg(cell.coord0));
            const QRectF topR(cell.rect.left() + 3.0, cell.rect.top() + 1.0, innerW, cell.rect.height() * 0.52);
            const QRectF botR(cell.rect.left() + 3.0, cell.rect.top() + cell.rect.height() * 0.48,
                              innerW, cell.rect.height() * 0.48);
            p.setPen(textCol);
            p.drawText(topR, Qt::AlignCenter, fm.elidedText(rankText, Qt::ElideRight, innerW));
            p.setPen(mutedCol);
            p.drawText(botR, Qt::AlignCenter, fm.elidedText(coordText, Qt::ElideRight, innerW));
        } else {
            p.setPen(textCol);
            p.drawText(cell.rect.adjusted(2, 0, -2, 0), Qt::AlignCenter,
                       fm.elidedText(rankText, Qt::ElideRight, innerW));
        }
    }
    if (hasFocus()) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(accentCol, 2.0));
        p.drawRect(rect().adjusted(1, 1, -1, -1));
    }
}

void MpiCartesianGridCanvas::keyPressEvent(QKeyEvent* event) {
    if (!event || m_cells.isEmpty()) {
        QWidget::keyPressEvent(event);
        return;
    }
    QVector<int> validRanks;
    validRanks.reserve(m_cells.size());
    for (const auto& cell : std::as_const(m_cells)) {
        if (cell.worldRank >= 0) validRanks.append(cell.worldRank);
    }
    if (validRanks.isEmpty()) {
        QWidget::keyPressEvent(event);
        return;
    }
    const int curIdx = validRanks.indexOf(m_selectedWorldRank);
    switch (event->key()) {
        case Qt::Key_Right:
        case Qt::Key_Down: {
            const int nextIdx = (curIdx < 0) ? 0 : (curIdx + 1) % validRanks.size();
            m_selectedWorldRank = validRanks.at(nextIdx);
            update();
            event->accept();
            return;
        }
        case Qt::Key_Left:
        case Qt::Key_Up: {
            const int prevIdx = (curIdx <= 0) ? (validRanks.size() - 1) : (curIdx - 1);
            m_selectedWorldRank = validRanks.at(prevIdx);
            update();
            event->accept();
            return;
        }
        case Qt::Key_Return:
        case Qt::Key_Enter:
        case Qt::Key_Space:
            if (m_selectedWorldRank >= 0) {
                emit rankSelected(m_selectedWorldRank);
                event->accept();
                return;
            }
            break;
        case Qt::Key_Escape:
            m_selectedWorldRank = -1;
            update();
            event->accept();
            return;
        default:
            break;
    }
    QWidget::keyPressEvent(event);
}

void MpiCartesianGridCanvas::mousePressEvent(QMouseEvent* event) {
    if (event && event->button() == Qt::LeftButton) {
        const QPointF pt = event->position();
        for (const auto& cell : std::as_const(m_cells)) {
            if (cell.worldRank >= 0 && cell.rect.contains(pt)) {
                setSelectedWorldRank(cell.worldRank);
                emit rankSelected(cell.worldRank);
                event->accept();
                return;
            }
        }
    }
    QWidget::mousePressEvent(event);
}

// -----------------------------------------------------------------------------
// MpiCartesianGridWidget
// -----------------------------------------------------------------------------

MpiCartesianGridWidget::MpiCartesianGridWidget(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("mpiCartesianGridWidget"));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_headerBar = new QWidget(this);
    m_headerBar->setObjectName(QStringLiteral("cartGridHeaderBar"));
    auto* hdrLay = new QHBoxLayout(m_headerBar);
    hdrLay->setContentsMargins(6, 2, 6, 2);
    hdrLay->setSpacing(6);

    m_titleLabel = new QLabel(tr("CARTESIAN TOPOLOGY"), m_headerBar);
    m_titleLabel->setObjectName(QStringLiteral("cartGridTitleLabel"));
    m_sliceLabel = new QLabel(tr("Z:"), m_headerBar);
    m_sliceLabel->setObjectName(QStringLiteral("cartGridSliceLabel"));
    m_sliceSpin = new QSpinBox(m_headerBar);
    m_sliceSpin->setObjectName(QStringLiteral("cartGridSliceSpin"));
    m_sliceSpin->setRange(0, 0);
    m_sliceSpin->setToolTip(tr("Select Z-plane slice for 3D MPI_Cart_create topologies"));
    m_sliceLabel->setVisible(false);
    m_sliceSpin->setVisible(false);

    hdrLay->addWidget(m_titleLabel, 1);
    hdrLay->addWidget(m_sliceLabel);
    hdrLay->addWidget(m_sliceSpin);
    root->addWidget(m_headerBar);

    m_canvas = new MpiCartesianGridCanvas(this);
    root->addWidget(m_canvas, 1);

    connect(m_sliceSpin, &QSpinBox::valueChanged, this, &MpiCartesianGridWidget::setZSlice, Qt::UniqueConnection);
    connect(m_canvas, &MpiCartesianGridCanvas::rankSelected, this,
            &MpiCartesianGridWidget::rankSelected, Qt::UniqueConnection);

    reloadStyle();
    setVisible(false);
}

void MpiCartesianGridWidget::setCommunicator(
    const std::optional<gridlock::core::mpi::MpiCommunicatorInfo>& comm) {
    const bool sameComm = m_comm.has_value() && comm.has_value() && m_comm->id == comm->id;
    m_comm = comm;
    const bool validCart = m_comm.has_value() && m_comm->cart.isValid();
    if (m_titleLabel) {
        m_titleLabel->setText(
            validCart ? QStringLiteral("CARTESIAN %1").arg(m_comm->cart.summaryText())
                      : tr("CARTESIAN TOPOLOGY"));
    }
    const bool is3D = validCart && m_comm->cart.ndims >= 3 && m_comm->cart.dims.at(2) > 1;
    const int maxZ = is3D ? (m_comm->cart.dims.at(2) - 1) : 0;
    m_zSlice = (sameComm && is3D) ? (std::clamp)(m_zSlice, 0, maxZ) : 0;
    if (m_sliceLabel) m_sliceLabel->setVisible(is3D);
    if (m_sliceSpin) {
        const QSignalBlocker sb(m_sliceSpin);
        m_sliceSpin->setRange(0, maxZ);
        m_sliceSpin->setValue(m_zSlice);
        m_sliceSpin->setVisible(is3D);
    }
    if (m_canvas) {
        m_canvas->setCommunicator(m_comm);
        if (m_zSlice > 0) m_canvas->setZSlice(m_zSlice);
    }
    setVisible(validCart);
}

void MpiCartesianGridWidget::setSelectedWorldRank(int worldRank) {
    if (m_canvas) m_canvas->setSelectedWorldRank(worldRank);
}

void MpiCartesianGridWidget::setRankStateStrings(const QHash<int, QString>& stateByWorldRank) {
    if (m_canvas) m_canvas->setRankStateStrings(stateByWorldRank);
}

void MpiCartesianGridWidget::setZSlice(int zSlice) {
    const int zMax = (m_comm.has_value() && m_comm->cart.isValid() && m_comm->cart.ndims >= 3)
                         ? (std::max)(0, m_comm->cart.dims.at(2) - 1)
                         : 0;
    m_zSlice = (std::clamp)(zSlice, 0, zMax);
    if (m_sliceSpin && m_sliceSpin->value() != m_zSlice) {
        const QSignalBlocker sb(m_sliceSpin);
        m_sliceSpin->setValue(m_zSlice);
    }
    if (m_canvas) m_canvas->setZSlice(m_zSlice);
}

void MpiCartesianGridWidget::reloadStyle() {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const QFontMetrics uiFm(uiF);
    const int ctrlH = (std::max)(20, uiFm.height() + 4);
    const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
    const QString uiPt = QString::number(uiF.pointSizeF(), 'g', 4);
    if (m_headerBar) m_headerBar->setMinimumHeight(ctrlH + 2);
    if (m_sliceSpin) m_sliceSpin->setMinimumHeight(ctrlH);
    setMaximumHeight((std::max)(140, ctrlH * 6 + 24));

    setStyleSheet(QStringLiteral(
        "#cartGridHeaderBar { background-color: %1; border-top: 1px solid %2; border-bottom: 1px solid %2; font-family: %5; } "
        "#cartGridTitleLabel, #cartGridSliceLabel { color: %3; font-family: %5; font-size: %6pt; font-weight: 700; background: transparent; } "
        "QSpinBox#cartGridSliceSpin { background-color: %4; color: %3; border: 1px solid %2; border-radius: 3px; padding: 1px 4px; font-family: %5; font-size: %6pt; }")
        .arg(pal.headerHex)
        .arg(pal.borderHex)
        .arg(pal.textHex)
        .arg(pal.canvasHex)
        .arg(uiStack)
        .arg(uiPt));
    if (m_canvas) m_canvas->refreshLayout();
}

}  // namespace gridlock::ui
