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
  explicit CollectiveAlignmentWidget(QWidget* parent = nullptr);
  ~CollectiveAlignmentWidget() override = default;

  void updateGroups(const QVector<gridlock::core::CollectiveAlignmentGroup>& groups,
                    bool hasMismatch);
  void clearMatrix();

  int groupRowCount() const;
  QTableWidget* tableWidget() const noexcept { return m_table; }
  QLabel* summaryLabel() const noexcept { return m_summaryLabel; }

  Q_INVOKABLE void reloadStyle();

 signals:
  void jumpToCallerRequested(int representativeRank, const QString& filePath, int line);

 private:
  QLabel* m_summaryLabel = nullptr;
  QTableWidget* m_table = nullptr;
  QVector<gridlock::core::CollectiveAlignmentGroup> m_cachedGroups;
  bool m_hasMismatch = false;
};

}  // namespace gridlock::ui
