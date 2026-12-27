#pragma once

/**
 * @file PluginIdeBridgeStores.hpp
 * @brief Lightweight QtCore-only shared registries bridging ABI v2.2 plugin formatters and
 *        file-tree icons from `gridlock_hpc` into `CodeFormatterService` and `FileIconProvider`
 *        without introducing circular library dependencies.
 */

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace gridlock::core::plugins {

/// @brief Mode for a plugin-contributed code formatter stored in `PluginFormatterStore`.
enum class PluginFormatterExecMode : uint8_t {
  InProcess = 0,
  HostExec = 1,
};

/// @brief Host-owned descriptor for a plugin-registered code formatter.
struct PluginFormatterSpec {
  QString id;
  QString languageId;
  QStringList extensions;
  int32_t priority = 0;
  PluginFormatterExecMode mode = PluginFormatterExecMode::HostExec;

  // Host-exec fields (always routed through IProcessRunner with WorkspaceTrustedRequired)
  QString program;
  QStringList args;
  bool useStdin = true;
  int timeoutMs = 5000;

  // In-process formatting callback (returns {ok, formattedText, errorMessage})
  struct InProcessResult {
    bool ok = false;
    QString formattedText;
    QString errorMessage;
  };
  std::function<InProcessResult(const QString& filePath,
                                const QString& utf8Source,
                                const QString& workspaceRoot)>
      inProcessFormat;
};

/// @brief Thread-safe QtCore bridge store for ABI v2.2 plugin formatters.
class PluginFormatterStore {
 public:
  static PluginFormatterStore& instance();

  bool registerFormatter(PluginFormatterSpec spec);
  bool unregisterFormatter(const QString& id);
  void clear();

  [[nodiscard]] std::optional<PluginFormatterSpec> findById(const QString& id) const;
  [[nodiscard]] std::optional<PluginFormatterSpec> findForFile(const QString& filePath) const;
  [[nodiscard]] std::vector<PluginFormatterSpec> allFormatters() const;

 private:
  PluginFormatterStore() = default;
  mutable std::mutex m_mutex;
  std::vector<PluginFormatterSpec> m_entries;
};

/// @brief Host-owned validated descriptor for a plugin-registered file-tree icon.
struct PluginFileIconSpec {
  QString id;
  QStringList exactFileNames;
  QStringList extensions;  ///< Normalized with leading `.` (supports compound suffixes like `.sub.toy`).
  int32_t priority = 0;
  bool caseSensitive = false;
  bool isSvg = false;
  QString badgeText;       ///< Validated 1..4 ASCII characters when `!isSvg`.
  uint32_t badgeBgRole = 0u;
  uint32_t badgeFgRole = 7u;
  QByteArray svgBytes;     ///< Validated static SVG UTF-8 payload (`<= 64 KiB`) when `isSvg`.
};

/// @brief Thread-safe QtCore bridge store for ABI v2.2 plugin file-tree icons.
///        Bumps an atomic generation counter on register/unregister so `FileIconProvider`
///        invalidates its `QIcon` cache immediately before `dlclose()`.
class PluginFileIconStore {
 public:
  static PluginFileIconStore& instance();

  bool registerIcon(PluginFileIconSpec spec);
  bool unregisterIcon(const QString& id);
  void clear();

  [[nodiscard]] uint64_t generation() const noexcept {
    return m_generation.load(std::memory_order_acquire);
  }
  [[nodiscard]] std::optional<PluginFileIconSpec> findById(const QString& id) const;
  [[nodiscard]] std::vector<PluginFileIconSpec> allIcons() const;

 private:
  PluginFileIconStore() = default;
  mutable std::mutex m_mutex;
  std::atomic<uint64_t> m_generation{0u};
  std::vector<PluginFileIconSpec> m_entries;
};

}  // namespace gridlock::core::plugins
