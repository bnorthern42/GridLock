/// @file PluginPanelModel.hpp
/// @brief Zero-Qt-plugin `QAbstractItemModel` backing declarative `table`, `tree`, and `text` plugin panels.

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

/// @brief Host-owned row payload converted from a C99 `gridlock_panel_row_t`.
struct PluginPanelRowData {
  /// @brief Stable row identifier used to establish parent-child links in tree panels.
  QString rowId;
  /// @brief Optional parent `rowId` (empty places the row under the root node).
  QString parentRowId;
  /// @brief Ordered column display strings.
  QStringList cells;
  /// @brief Optional semantic `ThemePalette` foreground color token.
  QString colorToken;
  /// @brief Optional hover tooltip text for the row.
  QString tooltip;
};

/// @brief Hierarchical and tabular Qt item model populated from pure-C99 `gridlock_panel_row_t` arrays.
/// @par Architecture
/// Keeps Qt completely outside plugin binaries while supporting both flat tables and parent-linked
/// trees with live semantic color resolution through `ColorTokenResolver`.
class PluginPanelModel : public QAbstractItemModel {
  Q_OBJECT

 public:
  /// @brief Callback mapping a semantic color token (such as `"warning"` or `"accent"`) to an active `ThemePalette` `QColor`.
  using ColorTokenResolver = std::function<QColor(const QString&)>;

  /// @brief Constructs a panel model for presentation `kind` with column `headers`.
  /// @param kind Panel layout kind (`Table`, `Tree`, `Text`, etc.).
  /// @param headers Column header labels.
  /// @param parent Optional Qt parent object.
  explicit PluginPanelModel(GridLockPanelKind kind,
                            const QStringList& headers,
                            QObject* parent = nullptr);

  /// @brief Default virtual destructor.
  ~PluginPanelModel() override = default;

  /// @brief Returns the panel presentation kind (`Table`, `Tree`, `Text`, etc.).
  /// @returns Active `GridLockPanelKind` enum value.
  GridLockPanelKind panelKind() const noexcept { return m_kind; }

  /// @brief Returns the column header labels configured at panel creation.
  /// @returns Immutable reference to the header label list.
  const QStringList& headers() const noexcept { return m_headers; }

  /// @brief Installs a semantic `ColorTokenResolver` used for `Qt::ForegroundRole`.
  /// @param resolver Color lookup callback invoked during view painting.
  void setColorTokenResolver(ColorTokenResolver resolver);

  /// @brief Atomically replaces all model rows from `rows`, rebuilding the tree hierarchy under `beginResetModel()` / `endResetModel()`.
  /// @param rows Ordered list of row payloads to display.
  void replaceRows(const QVector<PluginPanelRowData>& rows);

  /// @brief Concatenates row text into a single newline-delimited string for `Text` panels and clipboard export.
  /// @returns Combined plain-text representation of all rows.
  QString plainText() const;

  /// @brief Returns the model index for `(row, column)` beneath `parent`.
  /// @param row Zero-based row index.
  /// @param column Zero-based column index.
  /// @param parent Parent model index.
  /// @returns Valid `QModelIndex` or an invalid index if out of range.
  QModelIndex index(int row, int column, const QModelIndex& parent = QModelIndex()) const override;

  /// @brief Returns the parent model index of `child`, or an invalid index for top-level rows.
  /// @param child Child model index.
  /// @returns Parent `QModelIndex`.
  QModelIndex parent(const QModelIndex& child) const override;

  /// @brief Returns the number of child rows beneath `parent`.
  /// @param parent Parent model index.
  /// @returns Child row count.
  int rowCount(const QModelIndex& parent = QModelIndex()) const override;

  /// @brief Returns the column count derived from `headers` (at least `1`).
  /// @param parent Parent model index (unused).
  /// @returns Column count.
  int columnCount(const QModelIndex& parent = QModelIndex()) const override;

  /// @brief Returns display text, foreground color, or tooltip data for `index` and `role`.
  /// @param index Target cell index.
  /// @param role Qt item data role.
  /// @returns Role-specific `QVariant` payload.
  QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;

  /// @brief Returns horizontal column headers for `Qt::DisplayRole`.
  /// @param section Zero-based column index.
  /// @param orientation Header orientation.
  /// @param role Qt item data role.
  /// @returns Header text `QVariant` for horizontal `Qt::DisplayRole`.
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
