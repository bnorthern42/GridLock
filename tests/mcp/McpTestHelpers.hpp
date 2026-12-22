/**
 * @file McpTestHelpers.hpp
 * @brief Shared JSON-RPC 2.0 request builder for `tests/mcp/` test suites.
 */

#pragma once

#include <QJsonObject>
#include <QString>

namespace gridlock::mcp_test {

inline QJsonObject makeReq(int id, const QString& method, const QJsonObject& params = {}) {
  QJsonObject o{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                {QStringLiteral("id"), id},
                {QStringLiteral("method"), method}};
  if (!params.isEmpty()) o[QStringLiteral("params")] = params;
  return o;
}

}  // namespace gridlock::mcp_test
