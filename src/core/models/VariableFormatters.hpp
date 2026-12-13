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
 * @brief Returns true when @p type denotes a (possibly cv-qualified) pointer type.
 */
inline bool isPointerTypeString(QString type) {
  type = type.trimmed();
  while (type.endsWith(QLatin1String("const")) ||
         type.endsWith(QLatin1String("volatile")) ||
         type.endsWith(QLatin1String("restrict")) ||
         type.endsWith(QLatin1String("__restrict")) ||
         type.endsWith(QLatin1String("__restrict__"))) {
    const qsizetype sp = type.lastIndexOf(QLatin1Char(' '));
    const qsizetype star = type.lastIndexOf(QLatin1Char('*'));
    const qsizetype cut = (std::max)(sp, star);
    if (cut < 0) {
      break;
    }
    type = type.left(cut + (star >= sp ? 1 : 0)).trimmed();
  }
  return type.endsWith(QLatin1Char('*')) && !type.endsWith(QStringLiteral("::*"));
}

/**
 * @brief Builds a GDB/C++-evaluable expression path by walking @p node ancestors to @p rootNode.
 */
inline QString buildNodeExpressionPath(const VariableNode* node,
                                       const VariableNode* rootNode) {
  if (!node || node == rootNode) {
    return QString();
  }
  if (!node->watchExpression.trimmed().isEmpty()) {
    return node->watchExpression.trimmed();
  }
  QList<const VariableNode*> chain;
  for (const VariableNode* cur = node; cur && cur != rootNode;
       cur = cur->parent) {
    chain.prepend(cur);
  }
  QString expr;
  const VariableNode* prevRealNode = nullptr;
  for (int i = 0; i < chain.size(); ++i) {
    const VariableNode* curNode = chain[i];
    const QString seg = curNode->name.trimmed();
    if (seg.isEmpty() || seg == QLatin1String("public") ||
        seg == QLatin1String("private") || seg == QLatin1String("protected")) {
      continue;
    }
    if (!prevRealNode || expr.isEmpty()) {
      expr = seg;
    } else if (seg.startsWith(QLatin1Char('['))) {
      if (expr.startsWith(QLatin1String("*(")) && expr.endsWith(QLatin1Char(')'))) {
        expr = QLatin1Char('(') + expr + QLatin1Char(')') + seg;
      } else {
        expr += seg;
      }
    } else if (seg == QStringLiteral("*") + prevRealNode->name.trimmed()) {
      expr = QStringLiteral("*(") + expr + QLatin1Char(')');
    } else if (isPointerTypeString(prevRealNode->type)) {
      expr += QStringLiteral("->") + seg;
    } else {
      expr += QLatin1Char('.') + seg;
    }
    prevRealNode = curNode;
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
