/**
 * @file CodeDiagnosticsPanel.hpp
 * @brief Bottom dock widget aggregating live `clangd` and `fortls` diagnostics across open files.
 */

#pragma once

#include <QHash>
#include <QString>
#include <QVector>
#include <QWidget>

#include <functional>

#include "../../core/lsp/ClangdLspClient.hpp"

class QLineEdit;
class QPushButton;
class QShowEvent;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace gridlock::ui {

/**
 * @class CodeDiagnosticsPanel
 * @brief Live filterable LSP diagnostics tree (`All`, `Errors`, `Warnings`, `Info/Hints`)
 *        grouped by file with one-click source navigation and inline quick-fix dispatch.
 */
class CodeDiagnosticsPanel : public QWidget {
  Q_OBJECT

 public:
  enum class SeverityFilter : int {
    All = 0,
    Errors = 1,
    Warnings = 2,
    InfoAndHints = 3,
  };

  explicit CodeDiagnosticsPanel(QWidget* parent = nullptr);
  ~CodeDiagnosticsPanel() override = default;

  /// @brief Replaces all stored diagnostics for `filePath` pushed by `sourceName` (`"clangd"`/`"fortls"`).
  void setDiagnosticsForFile(const QString& sourceName,
                             const QString& filePath,
                             const QVector<core::LspDiagnostic>& diagnostics);

  /// @brief Replaces all plugin-provided file diagnostics (`diag->set_file_diagnostics`) without disturbing LSP entries.
  void setPluginDiagnostics(const QHash<QString, QVector<core::LspDiagnostic>>& byFile);

  /// @brief Removes all stored diagnostics associated with `filePath`.
  void clearDiagnosticsForFile(const QString& filePath);

  /// @brief Clears all stored diagnostics across all files and resets severity counters.
  void clearAll();

  /// @brief Focuses the instant search filter input box.
  void focusFilterInput();

  /// @brief Optional test/override resolver supplying candidate code actions during `fixAllVisibleDiagnostics()`.
  using FixAllActionResolverFn = std::function<QVector<core::LspCodeActionItem>(
      const QString& filePath,
      const QString& sourceText,
      const core::LspRange& range,
      const QVector<core::LspDiagnostic>& diagnostics)>;

  /// @brief Installs a custom code-action resolver for `Fix All` (pass empty function to restore default LSP lookup).
  void setFixAllActionResolver(FixAllActionResolverFn resolver);

  /// @brief Applies available preferred quick fixes across visible diagnostics in bottom-to-top order per file.
  /// @return Total number of quick fixes applied.
  int fixAllVisibleDiagnostics();

  /// @brief Re-applies active `ThemeManager` palette tokens and `QtAwesome` icons.
  Q_INVOKABLE void reloadStyle();

  [[nodiscard]] int errorCount() const noexcept { return m_errorCount; }
  [[nodiscard]] int warningCount() const noexcept { return m_warningCount; }
  [[nodiscard]] int infoHintCount() const noexcept { return m_infoHintCount; }
  [[nodiscard]] int totalCount() const noexcept {
    return m_errorCount + m_warningCount + m_infoHintCount;
  }
  [[nodiscard]] SeverityFilter severityFilter() const noexcept { return m_severityFilter; }
  [[nodiscard]] QTreeWidget* treeWidget() const noexcept { return m_tree; }
  [[nodiscard]] QPushButton* fixAllButton() const noexcept { return m_fixAllBtn; }
  [[nodiscard]] int visibleDiagnosticRowCount() const;

  void setSeverityFilter(SeverityFilter filter);

 signals:
  /// @brief Emitted when the user activates a diagnostic row to jump to `(filePath, line, col)`.
  void diagnosticActivated(const QString& filePath,
                           int lineOneBased,
                           int columnZeroBased,
                           int endColumnZeroBased);

  /// @brief Emitted when the user clicks the inline `Fix` action for a diagnostic row.
  void fixDiagnosticRequested(const QString& filePath,
                              int lineOneBased,
                              int columnZeroBased,
                              int endColumnZeroBased);

  /// @brief Emitted whenever aggregated diagnostic counts change.
  void countsChanged(int errorCount, int warningCount, int infoHintCount);

  /// @brief Emitted to surface concise batch quick-fix summaries in `MainWindow`'s status bar.
  void statusMessageRequested(const QString& message);

 protected:
  void showEvent(QShowEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  struct FileDiagEntry {
    QString sourceName;
    QString filePath;
    QVector<core::LspDiagnostic> diagnostics;
  };

  void setupUi();
  void rebuildTree();
  void recomputeCounts();
  void updateFilterButtonLabels();
  void emitActivationForItem(QTreeWidgetItem* item, bool requestFix);

  QHash<QString, FileDiagEntry> m_entriesByPath;
  QHash<QString, FileDiagEntry> m_pluginEntriesByPath;
  SeverityFilter m_severityFilter = SeverityFilter::All;
  QString m_filterText;

  QToolButton* m_allBtn = nullptr;
  QToolButton* m_errorsBtn = nullptr;
  QToolButton* m_warningsBtn = nullptr;
  QToolButton* m_infoBtn = nullptr;
  QLineEdit* m_filterEdit = nullptr;
  QPushButton* m_fixAllBtn = nullptr;
  QPushButton* m_collapseAllBtn = nullptr;
  QPushButton* m_clearBtn = nullptr;
  QTreeWidget* m_tree = nullptr;
  FixAllActionResolverFn m_fixAllResolver;

  int m_errorCount = 0;
  int m_warningCount = 0;
  int m_infoHintCount = 0;
  quint64 m_lastStyledThemeGen = 0;
};

}  // namespace gridlock::ui
