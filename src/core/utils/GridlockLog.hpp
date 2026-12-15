/**
 * @file GridlockLog.hpp
 * @brief Atomic threshold-filtered terminal logging backed by vendored `bnorthern42/Kitpp`.
 */

#pragma once

#include <kitpp/kitpp.hpp>

#include <QByteArray>
#include <QString>
#include <QStringView>

#include <atomic>
#include <mutex>
#include <optional>
#include <source_location>
#include <string>

namespace gridlock::core::log {

/// @brief Runtime severity threshold for `[gridlock][<subsystem>]` terminal output.
enum class LogLevel : int {
  Off = 0,
  Warn = 1,
  Info = 2,
  Trace = 3,
};

namespace detail {

[[nodiscard]] inline std::atomic<int>& activeLogLevelStorage() noexcept {
  static std::atomic<int> s_level{static_cast<int>(LogLevel::Warn)};
  return s_level;
}

[[nodiscard]] inline std::atomic<int>& runtimeOverrideStorage() noexcept {
  static std::atomic<int> s_override{-1};
  return s_override;
}

[[nodiscard]] inline std::mutex& logMutex() noexcept {
  static std::mutex s_mutex;
  return s_mutex;
}

[[nodiscard]] inline QString formatMessageBody(const char* subsystem,
                                               const QString& reason,
                                               const QString& payload,
                                               bool isError = false) {
  const char* sub = (subsystem != nullptr && subsystem[0] != '\0') ? subsystem : "core";
  const QString cleanReason =
      (isError && !reason.startsWith(QLatin1String("ERROR:")))
          ? (QStringLiteral("ERROR: ") + reason)
          : reason;
  if (payload.isEmpty()) {
    return QStringLiteral("[gridlock][%1] %2").arg(QLatin1String(sub), cleanReason);
  }
  return QStringLiteral("[gridlock][%1] %2 | payload=%3")
      .arg(QLatin1String(sub), cleanReason, payload);
}

inline void writeKitppLine(const char* levelTag,
                           rang::fg levelColor,
                           const char* subsystem,
                           const QString& reason,
                           const QString& payload,
                           const std::source_location loc,
                           bool isError = false) {
  const QByteArray msgUtf8 = formatMessageBody(subsystem, reason, payload, isError).toUtf8();
  const char* file = (loc.file_name() != nullptr) ? loc.file_name() : "<unknown>";
  const char* func = (loc.function_name() != nullptr) ? loc.function_name() : "<unknown>";
  std::lock_guard<std::mutex> lock(logMutex());
  kitpp::log::detail::log_impl(
      levelTag, levelColor,
      std::string_view(msgUtf8.constData(), static_cast<size_t>(msgUtf8.size())), file,
      static_cast<int>(loc.line()), func);
  std::clog.flush();
}

}  // namespace detail

[[nodiscard]] inline bool isLevelEnabled(LogLevel level) noexcept {
  if (level == LogLevel::Off) return false;
  const int threshold = detail::activeLogLevelStorage().load(std::memory_order_relaxed);
  return threshold > static_cast<int>(LogLevel::Off) && threshold >= static_cast<int>(level);
}

[[nodiscard]] inline LogLevel currentLogLevel() noexcept {
  const int raw = detail::activeLogLevelStorage().load(std::memory_order_relaxed);
  if (raw <= static_cast<int>(LogLevel::Off)) return LogLevel::Off;
  if (raw == static_cast<int>(LogLevel::Warn)) return LogLevel::Warn;
  if (raw == static_cast<int>(LogLevel::Info)) return LogLevel::Info;
  return LogLevel::Trace;
}

[[nodiscard]] inline QString logLevelToString(LogLevel level) {
  switch (level) {
    case LogLevel::Off:
      return QStringLiteral("off");
    case LogLevel::Warn:
      return QStringLiteral("warn");
    case LogLevel::Info:
      return QStringLiteral("info");
    case LogLevel::Trace:
      return QStringLiteral("trace");
  }
  return QStringLiteral("warn");
}

[[nodiscard]] inline std::optional<LogLevel> parseLogLevel(QStringView raw) noexcept {
  const QString token = raw.toString().trimmed().toLower();
  if (token == QLatin1String("off") || token == QLatin1String("silent") ||
      token == QLatin1String("none") || token == QLatin1String("0")) {
    return LogLevel::Off;
  }
  if (token == QLatin1String("warn") || token == QLatin1String("warning") ||
      token == QLatin1String("warnings") || token == QLatin1String("1")) {
    return LogLevel::Warn;
  }
  if (token == QLatin1String("info") || token == QLatin1String("operations") ||
      token == QLatin1String("2")) {
    return LogLevel::Info;
  }
  if (token == QLatin1String("trace") || token == QLatin1String("verbose") ||
      token == QLatin1String("debug") || token == QLatin1String("3")) {
    return LogLevel::Trace;
  }
  return std::nullopt;
}

inline void setLogLevel(LogLevel level) noexcept {
  const int clamped = (level < LogLevel::Off || level > LogLevel::Trace)
                          ? static_cast<int>(LogLevel::Warn)
                          : static_cast<int>(level);
  detail::activeLogLevelStorage().store(clamped, std::memory_order_relaxed);
}

inline bool setLogLevel(QStringView levelText) noexcept {
  if (const auto parsed = parseLogLevel(levelText); parsed.has_value()) {
    setLogLevel(*parsed);
    return true;
  }
  return false;
}

inline void setRuntimeLogLevelOverride(std::optional<LogLevel> level) noexcept {
  if (level.has_value()) {
    detail::runtimeOverrideStorage().store(static_cast<int>(*level), std::memory_order_relaxed);
    setLogLevel(*level);
  } else {
    detail::runtimeOverrideStorage().store(-1, std::memory_order_relaxed);
  }
}

[[nodiscard]] inline bool hasRuntimeLogLevelOverride() noexcept {
  return detail::runtimeOverrideStorage().load(std::memory_order_relaxed) >= 0;
}

inline void logError(const char* subsystem,
                     const QString& reason,
                     const QString& payload = QString(),
                     const std::source_location loc = std::source_location::current()) {
  if (!isLevelEnabled(LogLevel::Warn)) return;
  detail::writeKitppLine("[ERROR]  ", rang::fg::red, subsystem, reason, payload, loc, true);
}

inline void logWarn(const char* subsystem,
                    const QString& reason,
                    const QString& payload = QString(),
                    const std::source_location loc = std::source_location::current()) {
  if (!isLevelEnabled(LogLevel::Warn)) return;
  detail::writeKitppLine("[WARNING]", rang::fg::yellow, subsystem, reason, payload, loc);
}

inline void logInfo(const char* subsystem,
                    const QString& reason,
                    const QString& payload = QString(),
                    const std::source_location loc = std::source_location::current()) {
  if (!isLevelEnabled(LogLevel::Info)) return;
  detail::writeKitppLine("[INFO]   ", rang::fg::cyan, subsystem, reason, payload, loc);
}

inline void logTrace(const char* subsystem,
                     const QString& reason,
                     const QString& payload = QString(),
                     const std::source_location loc = std::source_location::current()) {
  if (!isLevelEnabled(LogLevel::Trace)) return;
  detail::writeKitppLine("[TRACE]  ", rang::fg::gray, subsystem, reason, payload, loc);
}

}  // namespace gridlock::core::log

#define glLogError(subsystem, reason, ...)                                    \
  do {                                                                        \
    if (::gridlock::core::log::isLevelEnabled(::gridlock::core::log::LogLevel::Warn)) { \
      ::gridlock::core::log::logError((subsystem), (reason) __VA_OPT__(, ) __VA_ARGS__); \
    }                                                                         \
  } while (false)

#define glLogWarn(subsystem, reason, ...)                                    \
  do {                                                                       \
    if (::gridlock::core::log::isLevelEnabled(::gridlock::core::log::LogLevel::Warn)) { \
      ::gridlock::core::log::logWarn((subsystem), (reason) __VA_OPT__(, ) __VA_ARGS__); \
    }                                                                        \
  } while (false)

#define glLogInfo(subsystem, reason, ...)                                    \
  do {                                                                       \
    if (::gridlock::core::log::isLevelEnabled(::gridlock::core::log::LogLevel::Info)) { \
      ::gridlock::core::log::logInfo((subsystem), (reason) __VA_OPT__(, ) __VA_ARGS__); \
    }                                                                        \
  } while (false)

#define glLogTrace(subsystem, reason, ...)                                    \
  do {                                                                        \
    if (::gridlock::core::log::isLevelEnabled(::gridlock::core::log::LogLevel::Trace)) { \
      ::gridlock::core::log::logTrace((subsystem), (reason) __VA_OPT__(, ) __VA_ARGS__); \
    }                                                                         \
  } while (false)
