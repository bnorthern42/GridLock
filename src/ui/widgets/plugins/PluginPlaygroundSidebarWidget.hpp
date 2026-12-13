/**
 * @file PluginPlaygroundSidebarWidget.hpp
 * @brief Opt-in 4th left-sidebar tab (`PLAYGROUND`) for live Lua (`gl.*`) and C99 (`v2.0`)
 *        plugin template selection, reload/unload controls, external file loading, and output logs.
 */

#pragma once

#include <QString>
#include <QVector>
#include <QWidget>

class QCheckBox;
class QLabel;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QToolButton;

namespace gridlock::ui {

/// @brief Template metadata entry shown in the Plugin Playground sidebar.
struct PlaygroundTemplate {
  QString id;          ///< Unique template identifier.
  QString title;       ///< Human-readable template title.
  QString language;    ///< Template language (`"lua"` or `"c"`).
  QString virtualUri;  ///< Virtual buffer URI opened in `EditorTabManager`.
  QString sourceCode;  ///< Initial source code payload.
};

/**
 * @class PluginPlaygroundSidebarWidget
 * @brief Sidebar panel mounted under `FILES | SYMBOLS | STRINGS | PLAYGROUND` when `-Dplugin_playground=true`.
 */
class PluginPlaygroundSidebarWidget : public QWidget {
  Q_OBJECT

 public:
  /// @brief Constructs the Plugin Playground sidebar widget.
  explicit PluginPlaygroundSidebarWidget(QWidget* parent = nullptr);
  /// @brief Default virtual destructor.
  ~PluginPlaygroundSidebarWidget() override = default;

  /// @brief Returns the number of built-in starter templates.
  int templateCount() const { return static_cast<int>(m_templates.size()); }
  /// @brief Emits `openTemplateRequested` for template `index`.
  bool openTemplateByIndex(int index);
  /// @brief Returns the plain-text execution log contents.
  QString logText() const;
  /// @brief Returns true if auto-clear on reload is checked.
  bool isAutoClearOnReload() const;

  /// @brief Appends a log line (highlighting `[ERR]` lines when `isError` is true).
  void appendLog(const QString& text, bool isError = false);
  /// @brief Clears the execution output log.
  void clearExecutionLog();
  /// @brief Updates the active plugin badge status and label.
  void setActiveStatus(bool active, const QString& label);
  /// @brief Re-applies active `ThemeManager` colors.
  void reloadStyle();

 signals:
  /// @brief Emitted when a starter template is opened into an editor tab.
  void openTemplateRequested(const QString& virtualUri, const QString& title, const QString& sourceCode);
  /// @brief Emitted when the user loads an external Lua/C file from disk.
  void loadExternalFileRequested(const QString& filePath);
  /// @brief Emitted when the Reload button is clicked.
  void reloadActiveRequested();
  /// @brief Emitted when the Unload button is clicked.
  void unloadActiveRequested();
  /// @brief Emitted when the Save button is clicked.
  void saveActiveRequested();

 private:
  void seedTemplates();
  void setupUi();
  void onRunReloadClicked();
  void showLogContextMenu(const QPoint& pos);

  QVector<PlaygroundTemplate> m_templates;
  QListWidget* m_templateList = nullptr;
  QPushButton* m_openBtn = nullptr;
  QPushButton* m_reloadBtn = nullptr;
  QPushButton* m_unloadBtn = nullptr;
  QPushButton* m_loadExternalBtn = nullptr;
  QPushButton* m_saveFileBtn = nullptr;
  QToolButton* m_clearLogBtn = nullptr;
  QCheckBox* m_autoClearCheck = nullptr;
  QLabel* m_statusLabel = nullptr;
  QPlainTextEdit* m_logView = nullptr;
};

}  // namespace gridlock::ui
