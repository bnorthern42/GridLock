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

struct PlaygroundTemplate {
  QString id;
  QString title;
  QString language;  ///< "lua" or "c"
  QString virtualUri;
  QString sourceCode;
};

/**
 * @class PluginPlaygroundSidebarWidget
 * @brief Sidebar panel mounted under `FILES | SYMBOLS | STRINGS | PLAYGROUND` when `-Dplugin_playground=true`.
 */
class PluginPlaygroundSidebarWidget : public QWidget {
  Q_OBJECT

 public:
  explicit PluginPlaygroundSidebarWidget(QWidget* parent = nullptr);
  ~PluginPlaygroundSidebarWidget() override = default;

  int templateCount() const { return static_cast<int>(m_templates.size()); }
  bool openTemplateByIndex(int index);
  QString logText() const;
  bool isAutoClearOnReload() const;

  void appendLog(const QString& text, bool isError = false);
  void clearExecutionLog();
  void setActiveStatus(bool active, const QString& label);
  void reloadStyle();

 signals:
  void openTemplateRequested(const QString& virtualUri, const QString& title, const QString& sourceCode);
  void loadExternalFileRequested(const QString& filePath);
  void reloadActiveRequested();
  void unloadActiveRequested();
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
