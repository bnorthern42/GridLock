// Zero-Qt-plugin `QAbstractItemModel` backing declarative `table`, `tree`, and
// `text` plugin panels.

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

// Host-owned row payload converted from a C99 `gridlock_panel_row_t`.
struct PluginPanelRowData {
  // Stable row identifier used to establish parent-child links in tree panels.
  QString rowId;
  // Optional parent `rowId` (empty places the row under the root node).
  QString parentRowId;
  // Ordered column display strings.
  QStringList cells;
  // Optional semantic `ThemePalette` foreground color token.
  QString colorToken;
  // Optional hover tooltip text for the row.
  QString tooltip;
};

// Hierarchical and tabular Qt item model populated from pure-C99
// `gridlock_panel_row_t` arrays.
//
// Keeps Qt completely outside plugin binaries while supporting both flat tables
// and parent-linked trees with live semantic color resolution through
// `ColorTokenResolver`.
class PluginPanelModel : public QAbstractItemModel {
  Q_OBJECT

 public:
  // Callback mapping a semantic color token (such as `"warning"` or `"accent"`)
  // to an active `ThemePalette` `QColor`.
  using ColorTokenResolver = std::function<QColor(const QString&)>;

  // Constructs a panel model for presentation `kind` with column `headers`.
  explicit PluginPanelModel(GridLockPanelKind kind,
                            const QStringList& headers,
                            QObject* parent = nullptr);

  // Default virtual destructor.
  ~PluginPanelModel() override = default;

  // Returns the panel presentation kind (`Table`, `Tree`, `Text`, etc.).
  GridLockPanelKind panelKind() const noexcept { return m_kind; }

  // Returns the column header labels configured at panel creation.
  const QStringList& headers() const noexcept { return m_headers; }

  // Installs a semantic `ColorTokenResolver` used for `Qt::ForegroundRole`.
  void setColorTokenResolver(ColorTokenResolver resolver);

  // Atomically replaces all model rows from `rows`, rebuilding the tree
  // hierarchy under `beginResetModel()` / `endResetModel()`.
  void replaceRows(const QVector<PluginPanelRowData>& rows);

  // Concatenates row text into a single newline-delimited string for `Text`
  // panels and clipboard export.
  QString plainText() const;

  // Returns the model index for `(row, column)` beneath `parent`.
  QModelIndex index(int row, int column, const QModelIndex& parent = QModelIndex()) const override;
  // Returns the parent model index of `child`, or an invalid index for top-level
  // rows.
  QModelIndex parent(const QModelIndex& child) const override;
  // Returns the number of child rows beneath `parent`.
  int rowCount(const QModelIndex& parent = QModelIndex()) const override;
  // Returns the column count derived from `headers` (at least `1`).
  int columnCount(const QModelIndex& parent = QModelIndex()) const override;
  // Returns display text, foreground color, or tooltip data for `index` and
  // `role`.
  QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
  // Returns horizontal column headers for `Qt::DisplayRole`.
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
