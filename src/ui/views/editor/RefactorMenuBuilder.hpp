/**
 * @file RefactorMenuBuilder.hpp
 * @brief Shared, metadata-driven builder that organizes Refactor menus into compact 1-level submenus.
 */

#pragma once

#include <QIcon>
#include <QKeySequence>
#include <QMenu>
#include <QString>
#include <QStringView>
#include <QVector>

#include <functional>

class QAction;
class QWidget;

namespace gridlock::ui {

/** @brief Normalized category bucket metadata resolved from an action's descriptor/intent. */
struct RefactorMenuBucketInfo {
  QString key;
  QString displayTitle;
  QString submenuObjectName;
  int sortOrder = 200;
};

/** @brief View-model entry for one refactoring action rendered into a QMenu. */
struct RefactorMenuItem {
  QString id;
  QString title;
  QString category;
  QString canonicalIntent;
  QString objectName;
  QString accessibleName;
  QString toolTip;
  QKeySequence shortcut;
  Qt::ShortcutContext shortcutContext = Qt::WindowShortcut;
  QIcon icon;
  bool enabled = true;
  bool isPrimary = false;
  int primaryOrder = 100;
  bool isLsp = false;
  std::function<void()> onTrigger;
};

/** @brief Tuning knobs for shared Refactor menu layout and shortcut registration. */
struct RefactorMenuOptions {
  static constexpr int kDefaultFlatThreshold = 8;
  static constexpr int kDefaultMaxTopLevelItems = 12;

  int flatThreshold = kDefaultFlatThreshold;
  int maxTopLevelItems = kDefaultMaxTopLevelItems;
  bool keepDisabledItems = true;
  QWidget* shortcutHost = nullptr;
};

/** @brief Diagnostic summary returned by `RefactorMenuBuilder::buildMenu()`. */
struct RefactorMenuBuildStats {
  int totalRenderedActions = 0;
  int topLevelItemCount = 0;
  int submenuCount = 0;
  int maxNestingDepth = 0;
  bool keptFlat = false;
};

/**
 * @class RefactorMenuBuilder
 * @brief Single shared menu builder for editor context and menu-bar Refactor menus.
 *
 * Keeps short menus flat (`<= flatThreshold`), groups longer menus into deterministic
 * 1-level-deep category submenus without empty or single-item submenus, deduplicates
 * `[LSP]`/`[AST]` entries sharing a canonical intent, and keeps submenu shortcuts
 * triggerable on `shortcutHost` before a submenu is opened.
 */
class RefactorMenuBuilder {
 public:
  /** @brief Maps raw provider/plugin/LSP category metadata onto a canonical submenu bucket. */
  [[nodiscard]] static RefactorMenuBucketInfo canonicalizeCategory(
      QStringView rawCategory,
      QStringView actionId = {},
      QStringView title = {});

  /** @brief Populates @p targetMenu from @p items using @p options and returns layout statistics. */
  static RefactorMenuBuildStats buildMenu(QMenu* targetMenu,
                                          const QVector<RefactorMenuItem>& items,
                                          const RefactorMenuOptions& options = {});

  /** @brief Finds a leaf `QAction` by `objectName` across top-level items and 1-level submenus. */
  [[nodiscard]] static QAction* findActionRecursive(const QMenu* menu, QStringView objectName);

  /** @brief Collects all non-separator, non-submenu leaf `QAction`s reachable from @p menu. */
  [[nodiscard]] static QVector<QAction*> collectLeafActions(const QMenu* menu);

  /** @brief Returns the maximum submenu nesting depth reachable under @p menu (`0` if flat). */
  [[nodiscard]] static int measureMaxNestingDepth(const QMenu* menu);
};

}  // namespace gridlock::ui
