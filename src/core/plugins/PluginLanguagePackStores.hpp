#pragma once

/**
 * @file PluginLanguagePackStores.hpp
 * @brief Lightweight QtCore-only shared registries bridging ABI v2.2 plugin language metadata
 *        and compiler/tool diagnostic parsers from `gridlock_plugins` into `CompilerDiagnosticParser`,
 *        `SearchEverywhereEngine`, `LanguageProviderRegistry`, `ProjectLanguageDetector`, and
 *        `ProjectExplorerFiltering` without introducing circular library dependencies.
 */

#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <vector>

namespace gridlock::core::plugins {

/// @brief Host-owned validated descriptor for ABI v2.2 plugin language metadata.
struct PluginLanguageMetadataSpec {
  QString languageId;                           ///< Lowercase canonical language ID.
  QString displayName;                          ///< User-facing language label (e.g. `"ToyLang"`).
  QStringList extensions;                       ///< Normalized lowercase extensions without leading `.`.
  QStringList exactFileNames;                   ///< Exact filename matches (e.g. `"Toyfile"`).
  QString lineCommentPrefix;                    ///< Optional single-line comment token (e.g. `"//"`).
  QString blockCommentStart;                    ///< Optional block-comment opener (e.g. `"/*"`).
  QString blockCommentEnd;                      ///< Optional block-comment closer (e.g. `"*/"`).
  uint32_t tabWidthHint = 0u;                   ///< Optional tab width hint (`0` = host default).
  uint32_t useSpacesHint = 0u;                  ///< `0` unset, `1` tabs, `2` spaces.
  QVector<QPair<QString, QString>> bracketPairs;///< Optional bounded open/close delimiter pairs.
};

/// @brief Thread-safe QtCore bridge store for ABI v2.2 plugin language metadata.
class PluginLanguageMetadataStore {
 public:
  static PluginLanguageMetadataStore& instance();

  bool registerMetadata(PluginLanguageMetadataSpec spec);
  bool unregisterMetadata(const QString& languageId);
  void clear();

  [[nodiscard]] uint64_t generation() const noexcept {
    return m_generation.load(std::memory_order_acquire);
  }
  [[nodiscard]] std::optional<PluginLanguageMetadataSpec> findByLanguageId(
      const QString& languageId) const;
  [[nodiscard]] std::optional<PluginLanguageMetadataSpec> findForFile(
      const QString& filePathOrName) const;
  [[nodiscard]] std::vector<PluginLanguageMetadataSpec> allMetadata() const;
  [[nodiscard]] QStringList allExtensions() const;
  [[nodiscard]] QStringList allExactFileNames() const;
  [[nodiscard]] size_t count() const;

 private:
  PluginLanguageMetadataStore() = default;
  mutable std::mutex m_mutex;
  std::atomic<uint64_t> m_generation{0u};
  std::vector<PluginLanguageMetadataSpec> m_entries;
};

/// @brief Maximum total diagnostics retained per `CompilerDiagnosticParser` run (matches `GRIDLOCK_IDE_MAX_TOTAL_DIAGNOSTICS`).
inline constexpr size_t kMaxTotalParsedDiagnostics = 4096u;

/// @brief Severity classification produced by a plugin diagnostic parser.
enum class PluginDiagSeverity : uint8_t {
  Error = 0,
  Warning = 1,
  Note = 2,
  Info = 3,
};

/// @brief Validated host-owned diagnostic record emitted by a plugin diagnostic parser.
struct PluginParsedDiagnostic {
  QString filePath;
  int line = 0;
  int column = 0;
  PluginDiagSeverity severity = PluginDiagSeverity::Error;
  QString code;
  QString message;
};

/// @brief Host-owned descriptor for a plugin-registered line-oriented diagnostic parser.
struct PluginDiagnosticParserSpec {
  QString parserId;
  QString languageId;
  QString buildProviderId;
  int32_t priority = 0;
  /// @brief Returns true when the line matched (even if emitted diagnostics were rejected/filtered).
  std::function<bool(const QString& line,
                     const QString& workingDir,
                     QVector<PluginParsedDiagnostic>& outDiags)>
      parseLine;
};

/// @brief Thread-safe QtCore bridge store for ABI v2.2 plugin diagnostic parsers.
///
/// Uses `std::shared_mutex` so `unregisterParser()` / `clear()` blocks until any in-flight
/// `parseLine()` call finishes, guaranteeing zero callbacks execute after pre-`dlclose()` teardown.
class PluginDiagnosticParserStore {
 public:
  static PluginDiagnosticParserStore& instance();

  bool registerParser(PluginDiagnosticParserSpec spec);
  bool unregisterParser(const QString& parserId);
  void clear();

  [[nodiscard]] bool hasParser(const QString& parserId) const;
  [[nodiscard]] size_t parserCount() const;
  [[nodiscard]] bool parseLine(const QString& line,
                               const QString& workingDir,
                               QVector<PluginParsedDiagnostic>& outDiags) const;

 private:
  PluginDiagnosticParserStore() = default;
  mutable std::shared_mutex m_mutex;
  std::vector<PluginDiagnosticParserSpec> m_entries;
};

}  // namespace gridlock::core::plugins
