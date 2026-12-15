/**
 * @file ErrorLog.hpp
 * @brief Lightweight structured terminal error/warning logging helpers (`[gridlock][<subsystem>]`).
 */

#pragma once

#include <QDebug>
#include <QString>

#include <source_location>

namespace gridlock::core::log {

/// @brief Formats `[gridlock][<subsystem>] <function>:<line> - <reason> | payload=<context>`.
[[nodiscard]] inline QString formatLogLine(const char* subsystem,
                                           const QString& reason,
                                           const QString& payload,
                                           const std::source_location loc) {
  const char* sub = (subsystem != nullptr && subsystem[0] != '\0') ? subsystem : "core";
  const char* fn = (loc.function_name() != nullptr) ? loc.function_name() : "<unknown>";
  if (payload.isEmpty()) {
    return QStringLiteral("[gridlock][%1] %2:%3 - %4")
        .arg(QLatin1String(sub), QLatin1String(fn))
        .arg(loc.line())
        .arg(reason);
  }
  return QStringLiteral("[gridlock][%1] %2:%3 - %4 | payload=%5")
      .arg(QLatin1String(sub), QLatin1String(fn))
      .arg(loc.line())
      .arg(reason, payload);
}

inline void logWarn(const char* subsystem,
                    const QString& reason,
                    const QString& payload = QString(),
                    const std::source_location loc = std::source_location::current()) {
  qWarning().noquote() << formatLogLine(subsystem, reason, payload, loc);
}

inline void logError(const char* subsystem,
                     const QString& reason,
                     const QString& payload = QString(),
                     const std::source_location loc = std::source_location::current()) {
  qWarning().noquote() << formatLogLine(subsystem, QStringLiteral("ERROR: ") + reason, payload, loc);
}

}  // namespace gridlock::core::log

#define glLogWarn(subsystem, reason, ...) \
  ::gridlock::core::log::logWarn((subsystem), (reason) __VA_OPT__(, ) __VA_ARGS__)

#define glLogError(subsystem, reason, ...) \
  ::gridlock::core::log::logError((subsystem), (reason) __VA_OPT__(, ) __VA_ARGS__)
