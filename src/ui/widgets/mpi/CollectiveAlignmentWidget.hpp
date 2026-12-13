/**
 * @file CollectiveAlignmentWidget.hpp
 * @brief Displays the MPI Collective Alignment Matrix `(Caller Location, MPI Collective, Rank Set, Status)`
 *        and highlights divergent/mismatched rank groups in amber/crimson.
 */

#pragma once

#include <QLabel>
#include <QTableWidget>
#include <QVector>
#include <QWidget>

#include "../../../core/hpc/analysis/MpiCollectiveAnalyzer.hpp"

namespace gridlock::ui {

/**
 * @class CollectiveAlignmentWidget
 * @brief Compact 4-column table grouping MPI ranks by caller location and collective symbol.
 */
class CollectiveAlignmentWidget : public QWidget {
  Q_OBJECT

 public:
  /// @brief Constructs the Collective Alignment Matrix widget.
  explicit CollectiveAlignmentWidget(QWidget* parent = nullptr);
  /// @brief Default virtual destructor.
  ~CollectiveAlignmentWidget() override = default;

  /// @brief Populates the 4-column matrix with `groups` and highlights mismatched collectives.
  void updateGroups(const QVector<gridlock::core::CollectiveAlignmentGroup>& groups,
                    bool hasMismatch);
  /// @brief Clears all group rows and resets summary status to idle.
  void clearMatrix();

  /// @brief Returns the number of displayed collective group rows.
  int groupRowCount() const;
  /// @brief Returns the underlying `QTableWidget`.
  QTableWidget* tableWidget() const noexcept { return m_table; }
  /// @brief Returns the top summary status label.
  QLabel* summaryLabel() const noexcept { return m_summaryLabel; }

  /// @brief Re-applies active `ThemeManager` colors to cells and status banners.
  Q_INVOKABLE void reloadStyle();

 signals:
  /// @brief Emitted when the user activates a row to inspect `filePath:line` on `representativeRank`.
  void jumpToCallerRequested(int representativeRank, const QString& filePath, int line);

 private:
  QLabel* m_summaryLabel = nullptr;
  QTableWidget* m_table = nullptr;
  QVector<gridlock::core::CollectiveAlignmentGroup> m_cachedGroups;
  bool m_hasMismatch = false;
};

}  // namespace gridlock::ui
