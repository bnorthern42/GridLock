/**
 * @file MpiCartesianGridWidget.hpp
 * @brief Compact 2D/3D Cartesian topology grid overlay for `MPI_Cart_create` communicators.
 */

#pragma once

#include <optional>

#include <QHash>
#include <QRectF>
#include <QString>
#include <QVector>
#include <QWidget>

#include "../../../core/mpi/MpiCommunicatorRegistry.hpp"

class QLabel;
class QSpinBox;

namespace gridlock::ui {

/**
 * @class MpiCartesianGridCanvas
 * @brief Theme-aware `QPainter` 2D/3D-slice grid rendering `MPI_Cart_create` coordinates, world ranks, and periodicity cues.
 */
class MpiCartesianGridCanvas : public QWidget {
    Q_OBJECT

public:
    explicit MpiCartesianGridCanvas(QWidget* parent = nullptr);
    ~MpiCartesianGridCanvas() override = default;

    void setCommunicator(const std::optional<gridlock::core::mpi::MpiCommunicatorInfo>& comm);
    void setZSlice(int zSlice);
    void setSelectedWorldRank(int worldRank);
    void setRankStateStrings(const QHash<int, QString>& stateByWorldRank);
    void refreshLayout();

    int renderedCellCount() const { return m_cells.size(); }
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void rankSelected(int worldRank);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    struct CellHit {
        int worldRank = -1;
        int subRank = -1;
        int coord0 = 0;
        int coord1 = 0;
        int coord2 = 0;
        QRectF rect;
    };

    void recomputeCellRects();

    std::optional<gridlock::core::mpi::MpiCommunicatorInfo> m_comm = std::nullopt;
    int m_zSlice = 0;
    int m_selectedWorldRank = -1;
    QHash<int, QString> m_stateByWorldRank;
    QVector<CellHit> m_cells;
};

/**
 * @class MpiCartesianGridWidget
 * @brief Compact Cartesian topology panel pairing a header (shape + optional 3D Z-slice selector) with `MpiCartesianGridCanvas`.
 */
class MpiCartesianGridWidget : public QWidget {
    Q_OBJECT

public:
    explicit MpiCartesianGridWidget(QWidget* parent = nullptr);
    ~MpiCartesianGridWidget() override = default;

    /** @brief Binds an `MPI_Cart_create` communicator (hides gracefully if non-Cartesian or empty). */
    void setCommunicator(const std::optional<gridlock::core::mpi::MpiCommunicatorInfo>& comm);

    /** @brief Updates highlighted world rank inside the grid. */
    void setSelectedWorldRank(int worldRank);

    /** @brief Updates per-world-rank execution state tokens (`"running"`, `"stopped"`, `"deadlock"`, etc.). */
    void setRankStateStrings(const QHash<int, QString>& stateByWorldRank);

    /** @brief Selects the displayed 3D Z-slice (`0 .. dims[2]-1`). */
    void setZSlice(int zSlice);

    /** @brief Returns the active 3D Z-slice index. */
    int zSlice() const { return m_zSlice; }

    /** @brief Returns true when a valid 1D–3D Cartesian communicator is bound. */
    bool hasCartesianTopology() const { return m_comm.has_value() && m_comm->cart.isValid(); }

    /** @brief Returns the painted grid canvas widget (`#cartGridCanvas`). */
    MpiCartesianGridCanvas* canvas() const { return m_canvas; }

    /** @brief Returns the 3D Z-slice spinbox (`#cartGridSliceSpin`). */
    QSpinBox* zSliceSpinBox() const { return m_sliceSpin; }

    /** @brief Returns the header title label (`#cartGridTitleLabel`). */
    QLabel* titleLabel() const { return m_titleLabel; }

    /** @brief Re-applies active `ThemeManager` styling and font-scaled heights. */
    Q_INVOKABLE void reloadStyle();

signals:
    /** @brief Emitted when the user clicks a Cartesian coordinate cell. */
    void rankSelected(int worldRank);

private:
    std::optional<gridlock::core::mpi::MpiCommunicatorInfo> m_comm = std::nullopt;
    int m_zSlice = 0;

    QWidget* m_headerBar = nullptr;
    QLabel* m_titleLabel = nullptr;
    QLabel* m_sliceLabel = nullptr;
    QSpinBox* m_sliceSpin = nullptr;
    MpiCartesianGridCanvas* m_canvas = nullptr;
};

}  // namespace gridlock::ui
