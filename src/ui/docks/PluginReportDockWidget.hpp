/**
 * @file PluginReportDockWidget.hpp
 * @brief Host-owned dockable report viewer rendering plugin Markdown, key-value, and JSON tree panels.
 *
 * Hosts a closable `QTabWidget` (`#pluginReportTabWidget`) inside a zero-margin container so
 * C99 plugins can publish rich diagnostics without linking any GUI toolkit symbols.
 */

#pragma once

#include "../../core/plugins/PluginUiModels.hpp"

#include <QDockWidget>
#include <QHash>
#include <QPointer>
#include <QString>
#include <QTabWidget>
#include <QWidget>
#include <utility>

class QTableWidget;
class QTreeWidget;

namespace gridlock::ui {

/**
 * @class PluginReportDockWidget
 * @brief Tabbed workstation dock rendering `GRIDLOCK_REPORT_MARKDOWN`, `KEY_VALUE_TABLE`, and `JSON_TREE` views.
 */
class PluginReportDockWidget : public QDockWidget {
  Q_OBJECT

 public:
  /**
   * @brief Constructs the `PluginReportDockWidget` with zero-margin chrome and closable report tabs.
   * @param parent Optional owning `MainWindow`.
   */
  explicit PluginReportDockWidget(QWidget* parent = nullptr);

  /** @brief Virtual destructor. */
  ~PluginReportDockWidget() override = default;

  /**
   * @brief Inserts or updates a declarative report tab for @p panel, showing and raising the dock.
   * @param panel Validated report specification emitted by `PluginHostBridge::reportViewPublished`.
   */
  void upsertPanel(const gridlock::core::plugins::PluginReportPanel& panel);

  /**
   * @brief Closes and deletes a single report panel owned by @p pluginId.
   * @param pluginId Owning plugin identifier.
   * @param panelId Panel identifier registered via `publish_report_view`.
   */
  void removePanel(const QString& pluginId, const QString& panelId);

  /**
   * @brief Purges all report tabs belonging to @p pluginId (or all plugins when empty).
   * @param pluginId Owning plugin identifier, or empty string to clear all tabs.
   */
  void removePanelsForPlugin(const QString& pluginId);

  /** @brief Returns true once the internal report container and tab widget have been materialized. */
  [[nodiscard]] bool isUiBuilt() const noexcept { return m_uiBuilt; }

  /** @brief Returns the number of currently open report tabs. */
  int panelCount() const { return m_tabWidget ? m_tabWidget->count() : 0; }

  /** @brief Returns the internal `QTabWidget` hosting report pages (materializing UI on demand). */
  QTabWidget* tabWidget() const {
    ensureUiBuilt();
    return m_tabWidget;
  }

  /** @brief Looks up the rendered widget (`QTextBrowser`, `QTableWidget`, or `QTreeWidget`) for @p panelId. */
  QWidget* panelWidget(const QString& panelId) const;

  /** @brief Returns the page widget for @p pluginId and @p panelId, or `nullptr`. */
  QWidget* panelWidget(const QString& pluginId, const QString& panelId) const;

  /** @brief Reapplies active `ThemeManager` palette styling across the tab bar and report views. */
  Q_INVOKABLE void reloadStyle();

 signals:
  /** @brief Emitted when the user clicks the close button on a report tab. */
  void panelClosedByUser(const QString& pluginId, const QString& panelId);

 protected:
  void showEvent(QShowEvent* event) override;

 private slots:
  /** @brief Handles user tab close clicks on `#pluginReportTabWidget`. */
  void onTabCloseRequested(int index);

 private:
  void ensureUiBuilt() const;
  void buildUi();

  struct PanelEntry {
    QString pluginId;
    QString panelId;
    GridLockReportFormat format = GRIDLOCK_REPORT_MARKDOWN;
    QPointer<QWidget> page;
  };

  static QString compositePanelKey(const QString& pluginId, const QString& panelId) {
    return pluginId + QLatin1Char('\x1F') + panelId;
  }

  static QWidget* buildMarkdownPage(const QString& content, QWidget* parent);
  static QWidget* buildKeyValuePage(const QString& content, QWidget* parent);
  static QWidget* buildJsonTreePage(const QString& content, QWidget* parent);
  static void populateKeyValueTable(QTableWidget* table, const QString& content);
  static void populateJsonTree(QTreeWidget* tree, const QString& content);

  mutable bool m_uiBuilt = false;
  QWidget* m_container = nullptr;
  QTabWidget* m_tabWidget = nullptr;
  QHash<QString, PanelEntry> m_panelsById;
};

}  // namespace gridlock::ui
