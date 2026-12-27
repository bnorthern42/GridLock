/**
 * @file RefactorMenuBuilder.cpp
 * @brief Implementation of metadata-driven 1-level category submenu grouping for Refactor menus.
 */

#include "RefactorMenuBuilder.hpp"

#include <QAction>
#include <QHash>
#include <QRegularExpression>
#include <QWidget>

#include <algorithm>
#include <map>

namespace gridlock::ui {

namespace {

QString stripMnemonic(const QString& text) {
  QString clean = text;
  clean.remove(QLatin1Char('&'));
  return clean;
}

QString sanitizeObjectSlug(QStringView raw) {
  QString slug = raw.toString().trimmed();
  slug.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9]+")), QStringLiteral("_"));
  slug.remove(QRegularExpression(QStringLiteral("^_+|_+$")));
  if (slug.isEmpty()) slug = QStringLiteral("Custom");
  return slug;
}

bool widgetHasShortcut(const QWidget* host, const QKeySequence& seq) {
  if (!host || seq.isEmpty()) return false;
  for (const QAction* existing : host->actions()) {
    if (existing && existing->isEnabled() && existing->shortcut() == seq) return true;
  }
  if (const QWidget* win = host->window(); win && win != host) {
    for (const QAction* existing : win->findChildren<QAction*>()) {
      if (existing && existing->isEnabled() && existing->shortcut() == seq) return true;
    }
  }
  return false;
}

QAction* createActionInMenu(QMenu* menu,
                            const RefactorMenuItem& item,
                            QWidget* shortcutHost) {
  QAction* act = menu->addAction(item.icon, item.title);
  if (!item.objectName.isEmpty()) {
    act->setObjectName(item.objectName);
  }
  const QString accessible =
      item.accessibleName.isEmpty() ? stripMnemonic(item.title) : item.accessibleName;
  act->setProperty("accessibleName", accessible);
  act->setEnabled(item.enabled);
  if (!item.toolTip.isEmpty()) {
    act->setToolTip(item.toolTip);
  }
  if (!item.shortcut.isEmpty()) {
    act->setShortcut(item.shortcut);
    act->setShortcutContext(item.shortcutContext);
    if (shortcutHost && !widgetHasShortcut(shortcutHost, item.shortcut)) {
      act->setShortcutContext(Qt::WidgetWithChildrenShortcut);
      shortcutHost->addAction(act);
    }
  }
  if (item.onTrigger) {
    QObject::connect(act, &QAction::triggered, menu, item.onTrigger);
  }
  return act;
}

QVector<RefactorMenuItem> deduplicateByIntent(const QVector<RefactorMenuItem>& items) {
  // Record intents that have an available (enabled) LSP action so redundant AST actions are hidden.
  QHash<QString, bool> enabledLspIntents;
  for (const RefactorMenuItem& item : items) {
    const QString intent = item.canonicalIntent.trimmed().toLower();
    if (!intent.isEmpty() && item.isLsp && item.enabled) {
      enabledLspIntents.insert(intent, true);
    }
  }

  QVector<RefactorMenuItem> out;
  out.reserve(items.size());
  QHash<QString, bool> seenLspIntent;
  QHash<QString, bool> seenAstIntent;
  QHash<QString, bool> seenIds;

  for (const RefactorMenuItem& item : items) {
    if (!item.id.isEmpty() && seenIds.contains(item.id)) continue;
    const QString intent = item.canonicalIntent.trimmed().toLower();
    if (!intent.isEmpty()) {
      if (!item.isLsp && enabledLspIntents.contains(intent)) {
        continue;
      }
      if (item.isLsp) {
        if (seenLspIntent.contains(intent)) continue;
        seenLspIntent.insert(intent, true);
      } else {
        if (seenAstIntent.contains(intent)) continue;
        seenAstIntent.insert(intent, true);
      }
    }
    if (!item.id.isEmpty()) seenIds.insert(item.id, true);
    out.push_back(item);
  }
  return out;
}

bool compareMenuItemOrder(const RefactorMenuItem& a, const RefactorMenuItem& b) {
  const QString ta = stripMnemonic(a.title).toLower();
  const QString tb = stripMnemonic(b.title).toLower();
  if (ta != tb) return ta < tb;
  if (a.id != b.id) return a.id < b.id;
  return a.objectName < b.objectName;
}

struct GroupedBucket {
  RefactorMenuBucketInfo info;
  QVector<RefactorMenuItem> items;
};

int measureDepthRecursive(const QMenu* menu, int depth) {
  if (!menu) return depth;
  int maxDepth = depth;
  for (QAction* act : menu->actions()) {
    if (!act || act->isSeparator()) continue;
    if (QMenu* sub = act->menu()) {
      maxDepth = (std::max)(maxDepth, measureDepthRecursive(sub, depth + 1));
    }
  }
  return maxDepth;
}

void collectLeavesRecursive(const QMenu* menu, QVector<QAction*>& out) {
  if (!menu) return;
  for (QAction* act : menu->actions()) {
    if (!act || act->isSeparator()) continue;
    if (QMenu* sub = act->menu()) {
      collectLeavesRecursive(sub, out);
    } else {
      out.push_back(act);
    }
  }
}

}  // namespace

RefactorMenuBucketInfo RefactorMenuBuilder::canonicalizeCategory(
    QStringView rawCategory,
    QStringView actionId,
    QStringView title) {
  const QString trimmed = rawCategory.toString().trimmed();
  const QString lower = trimmed.toLower();
  const QString idLower = actionId.toString().trimmed().toLower();
  const QString titleLower = stripMnemonic(title.toString()).trimmed().toLower();

  auto matchesAny = [](const QString& value, std::initializer_list<QLatin1StringView> needles) {
    for (QLatin1StringView needle : needles) {
      if (value == needle) return true;
    }
    return false;
  };

  if (matchesAny(lower, {QLatin1StringView("rename")})) {
    return {QStringLiteral("rename"), QStringLiteral("Rename"),
            QStringLiteral("refactorSubmenuRename"), 5};
  }
  if (matchesAny(lower, {QLatin1StringView("extract"), QLatin1StringView("extraction")}) ||
      ((lower.isEmpty() || lower == QLatin1String("refactor")) &&
       (idLower.contains(QLatin1String("extract")) || titleLower.startsWith(QLatin1String("extract "))))) {
    return {QStringLiteral("extract"), QStringLiteral("Extract"),
            QStringLiteral("refactorSubmenuExtract"), 10};
  }
  if (matchesAny(lower, {QLatin1StringView("inline"), QLatin1StringView("inlining")}) ||
      ((lower.isEmpty() || lower == QLatin1String("refactor")) &&
       (idLower.contains(QLatin1String("inline")) || titleLower.startsWith(QLatin1String("inline "))))) {
    return {QStringLiteral("inline"), QStringLiteral("Inline"),
            QStringLiteral("refactorSubmenuInline"), 20};
  }
  if (matchesAny(lower, {QLatin1StringView("signature"), QLatin1StringView("change signature")})) {
    return {QStringLiteral("signature"), QStringLiteral("Change Signature"),
            QStringLiteral("refactorSubmenuSignature"), 30};
  }
  if (matchesAny(lower, {QLatin1StringView("move")}) ||
      ((lower.isEmpty() || lower == QLatin1String("refactor")) &&
       (idLower.contains(QLatin1String("move")) || titleLower.startsWith(QLatin1String("move "))))) {
    return {QStringLiteral("move"), QStringLiteral("Move"),
            QStringLiteral("refactorSubmenuMove"), 40};
  }
  if (matchesAny(lower, {QLatin1StringView("generate"), QLatin1StringView("code generation"),
                         QLatin1StringView("generation")})) {
    return {QStringLiteral("generate"), QStringLiteral("Generate"),
            QStringLiteral("refactorSubmenuGenerate"), 50};
  }
  if (matchesAny(lower, {QLatin1StringView("convert"), QLatin1StringView("transform"),
                         QLatin1StringView("convert / transform"), QLatin1StringView("rewrite")})) {
    return {QStringLiteral("convert"), QStringLiteral("Convert"),
            QStringLiteral("refactorSubmenuConvert"), 60};
  }
  if (matchesAny(lower, {QLatin1StringView("organize"), QLatin1StringView("imports"),
                         QLatin1StringView("includes"), QLatin1StringView("imports / includes"),
                         QLatin1StringView("imports & organize"), QLatin1StringView("format"),
                         QLatin1StringView("formatting")})) {
    return {QStringLiteral("imports_organize"), QStringLiteral("Imports & Organize"),
            QStringLiteral("refactorSubmenuImportsOrganize"), 70};
  }
  if (matchesAny(lower, {QLatin1StringView("source"), QLatin1StringView("comments"),
                         QLatin1StringView("source & comments")})) {
    return {QStringLiteral("source"), QStringLiteral("Source & Comments"),
            QStringLiteral("refactorSubmenuSource"), 80};
  }
  if (matchesAny(lower, {QLatin1StringView("hpc"), QLatin1StringView("simd"),
                         QLatin1StringView("assembly"), QLatin1StringView("hpc / simd / assembly")})) {
    return {QStringLiteral("hpc_simd_asm"), QStringLiteral("HPC / SIMD / Assembly"),
            QStringLiteral("refactorSubmenuHpcSimdAsm"), 85};
  }
  if (matchesAny(lower, {QLatin1StringView("lsp"), QLatin1StringView("language server")})) {
    return {QStringLiteral("lsp"), QStringLiteral("Language Server"),
            QStringLiteral("refactorSubmenuLsp"), 90};
  }
  if (!trimmed.isEmpty() && lower != QLatin1String("refactor") && lower != QLatin1String("other") &&
      lower != QLatin1String("more")) {
    const QString slug = sanitizeObjectSlug(trimmed);
    return {QStringLiteral("custom:") + lower, trimmed,
            QStringLiteral("refactorSubmenuCustom_") + slug, 100};
  }
  return {QStringLiteral("other"), QStringLiteral("Other"),
          QStringLiteral("refactorSubmenuOther"), 200};
}

RefactorMenuBuildStats RefactorMenuBuilder::buildMenu(QMenu* targetMenu,
                                                      const QVector<RefactorMenuItem>& rawItems,
                                                      const RefactorMenuOptions& options) {
  RefactorMenuBuildStats stats;
  if (!targetMenu) return stats;
  targetMenu->clear();
  targetMenu->setToolTipsVisible(true);

  QVector<RefactorMenuItem> filtered;
  filtered.reserve(rawItems.size());
  for (const RefactorMenuItem& item : rawItems) {
    if (!options.keepDisabledItems && !item.enabled) continue;
    filtered.push_back(item);
  }
  const QVector<RefactorMenuItem> items = deduplicateByIntent(filtered);
  if (items.isEmpty()) return stats;

  const int flatThreshold = (std::max)(1, options.flatThreshold);
  const int maxTopLevel = (std::max)(4, options.maxTopLevelItems);

  // Small menus remain flat so users do not navigate unnecessary submenus.
  if (items.size() <= flatThreshold) {
    QVector<RefactorMenuItem> localItems;
    QVector<RefactorMenuItem> lspItems;
    for (const RefactorMenuItem& item : items) {
      if (item.isLsp) lspItems.push_back(item);
      else localItems.push_back(item);
    }
    auto sortFlat = [](QVector<RefactorMenuItem>& vec) {
      std::stable_sort(vec.begin(), vec.end(), [](const RefactorMenuItem& a, const RefactorMenuItem& b) {
        if (a.isPrimary != b.isPrimary) return a.isPrimary > b.isPrimary;
        if (a.primaryOrder != b.primaryOrder) return a.primaryOrder < b.primaryOrder;
        return compareMenuItemOrder(a, b);
      });
    };
    sortFlat(localItems);
    sortFlat(lspItems);
    for (const RefactorMenuItem& item : localItems) {
      createActionInMenu(targetMenu, item, options.shortcutHost);
      ++stats.totalRenderedActions;
      ++stats.topLevelItemCount;
    }
    if (!localItems.isEmpty() && !lspItems.isEmpty()) {
      targetMenu->addSeparator();
    }
    for (const RefactorMenuItem& item : lspItems) {
      createActionInMenu(targetMenu, item, options.shortcutHost);
      ++stats.totalRenderedActions;
      ++stats.topLevelItemCount;
    }
    stats.keptFlat = true;
    stats.maxNestingDepth = 0;
    return stats;
  }

  // Partition into top-level primary actions and canonical category buckets.
  QVector<RefactorMenuItem> primaryItems;
  QHash<QString, int> bucketIndex;
  QVector<GroupedBucket> buckets;

  for (const RefactorMenuItem& item : items) {
    if (item.isPrimary) {
      primaryItems.push_back(item);
      continue;
    }
    const RefactorMenuBucketInfo info =
        canonicalizeCategory(item.category, item.id, item.title);
    const int idx = bucketIndex.value(info.key, -1);
    if (idx >= 0) {
      buckets[idx].items.push_back(item);
    } else {
      bucketIndex.insert(info.key, static_cast<int>(buckets.size()));
      buckets.push_back(GroupedBucket{info, {item}});
    }
  }

  std::stable_sort(primaryItems.begin(), primaryItems.end(),
                   [](const RefactorMenuItem& a, const RefactorMenuItem& b) {
                     if (a.primaryOrder != b.primaryOrder) return a.primaryOrder < b.primaryOrder;
                     return compareMenuItemOrder(a, b);
                   });

  QVector<GroupedBucket> multiBuckets;
  QVector<GroupedBucket> singletonBuckets;
  for (GroupedBucket& b : buckets) {
    if (b.items.isEmpty()) continue;
    std::stable_sort(b.items.begin(), b.items.end(), compareMenuItemOrder);
    if (b.items.size() >= 2) {
      multiBuckets.push_back(std::move(b));
    } else {
      singletonBuckets.push_back(std::move(b));
    }
  }

  auto bucketOrder = [](const GroupedBucket& a, const GroupedBucket& b) {
    if (a.info.sortOrder != b.info.sortOrder) return a.info.sortOrder < b.info.sortOrder;
    const QString ta = a.info.displayTitle.toLower();
    const QString tb = b.info.displayTitle.toLower();
    if (ta != tb) return ta < tb;
    return a.info.key < b.info.key;
  };
  std::stable_sort(multiBuckets.begin(), multiBuckets.end(), bucketOrder);
  std::stable_sort(singletonBuckets.begin(), singletonBuckets.end(), bucketOrder);

  // Decide which singletons promote to top level vs fold into a single "More" overflow submenu.
  QVector<RefactorMenuItem> promotedSingletons;
  QVector<RefactorMenuItem> overflowSingletons;
  const int fixedTopLevel = static_cast<int>(primaryItems.size() + multiBuckets.size());
  const int totalWithSingletons = fixedTopLevel + static_cast<int>(singletonBuckets.size());

  if (totalWithSingletons <= maxTopLevel) {
    for (const GroupedBucket& sb : singletonBuckets) {
      promotedSingletons.push_back(sb.items.first());
    }
  } else {
    // Keep at least 2 items in "More" so we never produce a single-item overflow submenu.
    int directSlots = (std::max)(0, maxTopLevel - fixedTopLevel - 1);
    const int remainingForMore = static_cast<int>(singletonBuckets.size()) - directSlots;
    if (remainingForMore == 1 && directSlots > 0) {
      --directSlots;
    }
    for (int i = 0; i < singletonBuckets.size(); ++i) {
      if (i < directSlots) {
        promotedSingletons.push_back(singletonBuckets[i].items.first());
      } else {
        overflowSingletons.push_back(singletonBuckets[i].items.first());
      }
    }
    std::stable_sort(overflowSingletons.begin(), overflowSingletons.end(), compareMenuItemOrder);
  }

  // 1. Primary top-level actions.
  for (const RefactorMenuItem& item : primaryItems) {
    createActionInMenu(targetMenu, item, options.shortcutHost);
    ++stats.totalRenderedActions;
    ++stats.topLevelItemCount;
  }

  const bool hasLowerGroup =
      !multiBuckets.isEmpty() || !promotedSingletons.isEmpty() || !overflowSingletons.isEmpty();
  if (!primaryItems.isEmpty() && hasLowerGroup) {
    targetMenu->addSeparator();
  }

  // 2. Multi-item category submenus (strictly 1 level deep).
  for (const GroupedBucket& b : multiBuckets) {
    QMenu* sub = targetMenu->addMenu(b.info.displayTitle);
    sub->setObjectName(b.info.submenuObjectName);
    sub->setToolTipsVisible(true);
    for (const RefactorMenuItem& item : b.items) {
      createActionInMenu(sub, item, options.shortcutHost);
      ++stats.totalRenderedActions;
    }
    ++stats.submenuCount;
    ++stats.topLevelItemCount;
  }

  // 3. Promoted singletons and optional overflow "More" submenu.
  if (!multiBuckets.isEmpty() && (!promotedSingletons.isEmpty() || !overflowSingletons.isEmpty())) {
    targetMenu->addSeparator();
  }
  for (const RefactorMenuItem& item : promotedSingletons) {
    createActionInMenu(targetMenu, item, options.shortcutHost);
    ++stats.totalRenderedActions;
    ++stats.topLevelItemCount;
  }
  if (overflowSingletons.size() >= 2) {
    QMenu* moreSub = targetMenu->addMenu(QObject::tr("More"));
    moreSub->setObjectName(QStringLiteral("refactorSubmenuMore"));
    moreSub->setToolTipsVisible(true);
    for (const RefactorMenuItem& item : overflowSingletons) {
      createActionInMenu(moreSub, item, options.shortcutHost);
      ++stats.totalRenderedActions;
    }
    ++stats.submenuCount;
    ++stats.topLevelItemCount;
  } else if (overflowSingletons.size() == 1) {
    createActionInMenu(targetMenu, overflowSingletons.first(), options.shortcutHost);
    ++stats.totalRenderedActions;
    ++stats.topLevelItemCount;
  }

  stats.maxNestingDepth = measureMaxNestingDepth(targetMenu);
  return stats;
}

QAction* RefactorMenuBuilder::findActionRecursive(const QMenu* menu, QStringView objectName) {
  if (!menu || objectName.isEmpty()) return nullptr;
  for (QAction* act : menu->actions()) {
    if (!act || act->isSeparator()) continue;
    if (act->objectName() == objectName) return act;
    if (QMenu* sub = act->menu()) {
      if (QAction* hit = findActionRecursive(sub, objectName)) return hit;
    }
  }
  return nullptr;
}

QVector<QAction*> RefactorMenuBuilder::collectLeafActions(const QMenu* menu) {
  QVector<QAction*> out;
  collectLeavesRecursive(menu, out);
  return out;
}

int RefactorMenuBuilder::measureMaxNestingDepth(const QMenu* menu) {
  return measureDepthRecursive(menu, 0);
}

}  // namespace gridlock::ui
