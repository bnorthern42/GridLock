/**
 * @file ReferencesResultsWidget.hpp
 * @brief Docked bottom-panel widget displaying LSP `textDocument/references` matches grouped by file.
 */

#pragma once

#include <QHash>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include "../../core/lsp/ILspClient.hpp"

class QLabel;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace gridlock::core {
class LspClientRegistry;
}  // namespace gridlock::core

namespace gridlock::ui {

/**
 * @class ReferencesResultsWidget
 * @brief Theme-aware, AT-SPI2-accessible tree widget displaying LSP Find References results.
 *
 * Dispatches async `textDocument/references` queries through `LspClientRegistry` (never concrete
 * LSP clients), cancels superseded queries, filters stale request IDs, groups results by file
 * with 1-based `line:col` + plain-text code snippets, and emits `referenceActivated` on Enter
 * or double-click.
 */
class ReferencesResultsWidget : public QWidget {
  Q_OBJECT

 public:
  explicit ReferencesResultsWidget(QWidget* parent = nullptr);
  ~ReferencesResultsWidget() override;

  /// @brief Overrides the LSP registry (used by unit tests); pass nullptr to restore default.
  void setLspRegistry(core::LspClientRegistry* registry);
  [[nodiscard]] core::LspClientRegistry* effectiveLspRegistry() const;

  /**
   * @brief Starts an asynchronous `textDocument/references` query for the given file position.
   * @return Positive request ID on dispatch, or 0 if unsupported/unavailable.
   */
  int findReferences(const QString& filePath,
                     const QString& sourceText,
                     int zeroBasedLine,
                     int utf16Col,
                     const QString& symbolName = QString(),
                     bool includeDeclaration = true);

  /// @brief Cancels any currently pending LSP references query.
  void cancelPendingRequest();

  /// @brief Clears displayed results and resets the panel header to idle state.
  void clearResults();

  /// @brief Populates the tree directly with @p locations grouped by file.
  void populateLocations(const QString& symbolName,
                         const QVector<core::LspLocation>& locations);

  [[nodiscard]] int totalMatchCount() const noexcept { return m_totalMatches; }
  [[nodiscard]] int fileGroupCount() const noexcept { return m_fileGroups; }
  [[nodiscard]] int pendingRequestId() const noexcept { return m_pendingRequestId; }
  [[nodiscard]] QString activeSymbolName() const { return m_activeSymbolName; }
  [[nodiscard]] QString headerText() const;
  [[nodiscard]] QTreeWidget* resultsTree() const noexcept { return m_tree; }
  [[nodiscard]] QLabel* headerLabel() const noexcept { return m_headerLabel; }

  Q_INVOKABLE void reloadStyle();

 signals:
  void referenceActivated(const QString& filePath,
                          int oneBasedLine,
                          int zeroBasedColumn,
                          int endColumn);
  void statusMessageRequested(const QString& message, int timeoutMs = 4000);

 private:
  void bindRegistrySignals();
  void handleReferencesReady(int requestId,
                             const QString& filePath,
                             const QVector<gridlock::core::LspLocation>& locations,
                             const QString& errorMessage);
  void activateItem(QTreeWidgetItem* item);
  void setHeaderAndAccessibility(const QString& text);
  void showInfoRow(const QString& message);
  static QString resolveSnippetLine(const QString& absPath,
                                    int oneBasedLine,
                                    QHash<QString, QStringList>& fileLinesCache);

  QPointer<core::LspClientRegistry> m_lspRegistryOverride;
  QMetaObject::Connection m_registryConn;
  QLabel* m_headerLabel = nullptr;
  QToolButton* m_clearBtn = nullptr;
  QTreeWidget* m_tree = nullptr;

  int m_pendingRequestId = 0;
  QString m_pendingFilePath;
  QString m_activeSymbolName;
  int m_totalMatches = 0;
  int m_fileGroups = 0;
};

}  // namespace gridlock::ui
