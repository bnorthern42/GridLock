/**
 * @file VariableFormatters.hpp
 * @brief Pure helper functions for VariableTreeModel expression paths, tooltips, and composite type detection.
 */

#pragma once

#include <QList>
#include <QString>

#include "VariableNode.hpp"

namespace gridlock::models {

/**
 * @brief Returns true when @p node holds a `{...}` aggregate value or backend child count.
 */
inline bool isCompositeVariableNode(const VariableNode* node) {
  if (!node) {
    return false;
  }
  if (node->numChildren > 0 || node->variablesReference > 0) {
    return true;
  }
  const QString trimmed = node->value.trimmed();
  return trimmed == QStringLiteral("{...}") ||
         trimmed.startsWith(QLatin1Char('{')) ||
         trimmed.contains(QStringLiteral("{...}")) ||
         (trimmed.startsWith(QLatin1Char('@')) &&
          trimmed.contains(QLatin1Char('{')));
}

/**
 * @brief Builds a GDB/C++-evaluable expression path by walking @p node ancestors to @p rootNode.
 */
inline QString buildNodeExpressionPath(const VariableNode* node,
                                       const VariableNode* rootNode) {
  if (!node || node == rootNode) {
    return QString();
  }
  QList<const VariableNode*> chain;
  for (const VariableNode* cur = node; cur && cur != rootNode;
       cur = cur->parent) {
    chain.prepend(cur);
  }
  QString expr;
  for (int i = 0; i < chain.size(); ++i) {
    const QString seg = chain[i]->name.trimmed();
    if (seg.isEmpty()) {
      continue;
    }
    if (i == 0 || expr.isEmpty()) {
      expr = seg;
    } else if (seg.startsWith(QLatin1Char('['))) {
      expr += seg;
    } else if (seg == QStringLiteral("*") + chain[i - 1]->name.trimmed()) {
      expr = QStringLiteral("*(") + expr + QLatin1Char(')');
    } else if (chain[i - 1]->type.trimmed().endsWith(QLatin1Char('*'))) {
      expr += QStringLiteral("->") + seg;
    } else {
      expr += QLatin1Char('.') + seg;
    }
  }
  return expr;
}

/**
 * @brief Returns true when a variable of @p type and @p value warrants a background `&symbol` address query.
 */
inline bool requiresAddressEvaluation(const QString& value,
                                      const QString& type) {
  return value == QLatin1String("{...}") ||
         type.contains(QStringLiteral("struct")) ||
         type.contains(QStringLiteral("class")) ||
         type.contains(QLatin1Char('*')) ||
         type == QLatin1String("MPI_Status") ||
         type.contains(QStringLiteral("MPI_"));
}

/**
 * @brief Formats the multi-line variable inspection tooltip with optional previous value delta.
 */
inline QString formatVariableTooltip(const QString& key, const QString& type,
                                     const QString& value, bool mutated,
                                     const QString& previousValue) {
  QString tip =
      QStringLiteral("%1 : %2\nValue: %3")
          .arg(key, type.isEmpty() ? QStringLiteral("<unknown>") : type, value);
  if (mutated) {
    tip += QStringLiteral("\nPrevious: %1").arg(previousValue);
  }
  return tip;
}

}  // namespace gridlock::models
