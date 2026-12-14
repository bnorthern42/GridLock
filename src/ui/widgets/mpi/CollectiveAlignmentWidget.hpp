/**
 * @file CollectiveAlignmentWidget.hpp
 * @brief Displays the MPI Collective Alignment Matrix `(Caller Location, MPI Collective, Rank Set, Status)`,
 *        cross-rank collective semantic validation findings (`MPI_Op`, datatype, count, `root`, `MPI_IN_PLACE`,
 *        non-blocking ordering), and a `"Jump to Late Rank"` skew/straggler action.
 */

#pragma once

#include "core/hpc/analysis/MpiCollectiveAnalyzer.hpp"
#include "core/mpi/MpiCollectiveValidator.hpp"

#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QTableWidget>
#include <QVector>
#include <QWidget>

#include <optional>

namespace gridlock::ui {

/**
 * @class CollectiveAlignmentWidget
 * @brief Compact 4-column table grouping MPI ranks by caller location and collective symbol,
 *        paired with semantic mismatch diagnostics and a `"Jump to Late Rank"` action.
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

  /// @brief Updates semantic validation findings and late-rank arrival skew metadata.
  void updateSemanticValidation(
      const QVector<gridlock::core::mpi::MpiCollectiveSemanticFinding>& findings,
      const std::optional<gridlock::core::mpi::MpiLateRankInfo>& lateRank);

  /// @brief Clears all group rows, semantic findings, and late-rank state.
  void clearMatrix();

  /// @brief Returns the number of displayed collective group rows.
  int groupRowCount() const;
  /// @brief Returns the number of semantic validation / skew findings displayed.
  int semanticFindingCount() const;
  /// @brief Returns the currently targeted late/straggler rank ID, or `-1` if none.
  int lateRankId() const noexcept;
  /// @brief Returns the underlying `QTableWidget`.
  QTableWidget* tableWidget() const noexcept { return m_table; }
  /// @brief Returns the top summary status label.
  QLabel* summaryLabel() const noexcept { return m_summaryLabel; }
  /// @brief Returns the `"Jump to Late Rank"` action button.
  QPushButton* jumpToLateRankButton() const noexcept { return m_jumpLateRankBtn; }
  /// @brief Returns the semantic validation findings list widget.
  QListWidget* semanticFindingsList() const noexcept { return m_semanticList; }

  /// @brief Re-applies active `ThemeManager` colors to cells, banners, and semantic findings.
  Q_INVOKABLE void reloadStyle();

 signals:
  /// @brief Emitted when the user activates a row or late-rank jump to inspect `filePath:line` on `representativeRank`.
  void jumpToCallerRequested(int representativeRank, const QString& filePath, int line);
  /// @brief Emitted when the user triggers `"Jump to Late Rank"` for arrival skew or straggler focus.
  void jumpToLateRankRequested(int lateRank, const QString& filePath, int line);

 private:
  void refreshSummaryAndLateButton();
  std::optional<gridlock::core::mpi::MpiLateRankInfo> effectiveLateRank() const;

  QWidget* m_banner = nullptr;
  QLabel* m_summaryLabel = nullptr;
  QPushButton* m_jumpLateRankBtn = nullptr;
  QTableWidget* m_table = nullptr;
  QListWidget* m_semanticList = nullptr;
  QVector<gridlock::core::CollectiveAlignmentGroup> m_cachedGroups;
  QVector<gridlock::core::mpi::MpiCollectiveSemanticFinding> m_semanticFindings;
  std::optional<gridlock::core::mpi::MpiLateRankInfo> m_lateRank = std::nullopt;
  bool m_hasMismatch = false;
};

}  // namespace gridlock::ui
