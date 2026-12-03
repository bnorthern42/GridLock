/**
 * @file PluginPanelModel.hpp
 * @brief Zero-Qt-plugin `QAbstractItemModel` backing declarative `table`, `tree`, and `text` plugin panels.
 */

#pragma once

#include "gridlock/plugin_ui_api.h"

#include <functional>
#include <memory>
#include <vector>

#include <QAbstractItemModel>
#include <QColor>
#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core::plugins {

struct PluginPanelRowData {
  QString rowId;
  QString parentRowId;
  QStringList cells;
  QString colorToken;
  QString tooltip;
};

/**
 * @class PluginPanelModel
 * @brief Hierarchical and tabular Qt item model populated from pure-C99 `gridlock_panel_row_t` arrays.
 */
class PluginPanelModel : public QAbstractItemModel {
  Q_OBJECT

 public:
  using ColorTokenResolver = std::function<QColor(const QString&)>;

  explicit PluginPanelModel(GridLockPanelKind kind,
                            const QStringList& headers,
                            QObject* parent = nullptr);
  ~PluginPanelModel() override = default;

  GridLockPanelKind panelKind() const noexcept { return m_kind; }
  const QStringList& headers() const noexcept { return m_headers; }

  void setColorTokenResolver(ColorTokenResolver resolver);
  void replaceRows(const QVector<PluginPanelRowData>& rows);
  QString plainText() const;

  QModelIndex index(int row, int column, const QModelIndex& parent = QModelIndex()) const override;
  QModelIndex parent(const QModelIndex& child) const override;
  int rowCount(const QModelIndex& parent = QModelIndex()) const override;
  int columnCount(const QModelIndex& parent = QModelIndex()) const override;
  QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
  QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

 private:
  struct PanelNode {
    QString rowId;
    QStringList cells;
    QString colorToken;
    QString tooltip;
    PanelNode* parent = nullptr;
    std::vector<std::unique_ptr<PanelNode>> children;
  };

  PanelNode* nodeFromIndex(const QModelIndex& index) const;

  GridLockPanelKind m_kind = GRIDLOCK_PANEL_TABLE;
  QStringList m_headers;
  std::unique_ptr<PanelNode> m_root;
  ColorTokenResolver m_colorResolver;
};

}  // namespace gridlock::core::plugins
