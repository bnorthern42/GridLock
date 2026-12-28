/**
 * @file KeyBindingSerializer.hpp
 * @brief TOML persistence for `[which_key]` preferences (with legacy `editor.what_key_delay_ms`
 *        migration) and bounded, schema-validated JSON import/export for `KeyBindingTrie`.
 */

#pragma once

#include "KeyBindingTrie.hpp"

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <functional>

namespace gridlock::core::keybindings {

/// @brief Outcome of importing a keybinding hierarchy from JSON.
struct KeyBindingImportResult {
  bool ok = false;
  QString errorMessage;
  QStringList warnings;
  KeyBindingTrie trie;
  bool hasPreferences = false;
  WhichKeyPreferences preferences;
};

/// @brief Stateless serializer for `[which_key]` TOML preferences and bounded JSON hierarchy files.
class KeyBindingSerializer {
 public:
  /// @brief Maximum accepted import payload size (`4 MiB`).
  static constexpr int64_t kMaxImportBytes = 4LL * 1024LL * 1024LL;

  /// @brief Maximum JSON tree nesting depth during untrusted import parsing (`128`).
  static constexpr int kMaxImportDepth = 128;

  /// @brief Current JSON export/import schema version.
  static constexpr int kSchemaVersion = 1;

  [[nodiscard]] static QString toString(KeyBindingNodeType type);
  [[nodiscard]] static bool parseNodeType(const QString& text, KeyBindingNodeType* out);

  [[nodiscard]] static QString toString(AmbiguousPrefixPolicy policy);
  [[nodiscard]] static AmbiguousPrefixPolicy parseAmbiguousPrefixPolicy(const QString& text);

  [[nodiscard]] static QString toString(InvalidKeyPolicy policy);
  [[nodiscard]] static InvalidKeyPolicy parseInvalidKeyPolicy(const QString& text);

  /// @brief Clamps numeric preference fields to safe ranges.
  [[nodiscard]] static WhichKeyPreferences clampPreferences(const WhichKeyPreferences& prefs) noexcept;

  /// @brief Loads all 15 `[which_key]` preferences + policies from `configTomlPath`.
  ///        Migrates customized `[editor].which_key_delay_ms` / `[editor].what_key_delay_ms` or
  ///        `legacyIniPath` (`editor/what_key_delay_ms`) into `popupDelayMs` when `[which_key].popup_delay_ms` is absent.
  static bool loadPreferencesFromToml(const QString& configTomlPath,
                                      WhichKeyPreferences* outPrefs,
                                      const QString& legacyIniPath = QString(),
                                      QString* outError = nullptr);

  /// @brief Atomically saves all `[which_key]` preferences into `configTomlPath`, preserving all other TOML tables.
  static bool savePreferencesToToml(const QString& configTomlPath,
                                    const WhichKeyPreferences& prefs,
                                    QString* outError = nullptr);

  /// @brief Serializes `trie` (and optionally `prefs`) into formatted UTF-8 JSON bytes.
  [[nodiscard]] static QByteArray exportToJsonBytes(const KeyBindingTrie& trie,
                                                    const WhichKeyPreferences* prefs = nullptr);

  /// @brief Atomically writes JSON export to `filePath`.
  static bool exportToJsonFile(const QString& filePath,
                               const KeyBindingTrie& trie,
                               const WhichKeyPreferences* prefs = nullptr,
                               QString* outError = nullptr);

  /// @brief Parses and validates JSON bytes into a `KeyBindingTrie`, preserving unknown action IDs
  ///        as disabled/unresolved with warnings instead of crashing.
  [[nodiscard]] static KeyBindingImportResult importFromJsonBytes(
      const QByteArray& bytes,
      const std::function<bool(const QString&)>& isKnownAction = {});

  /// @brief Loads and validates a JSON hierarchy file with bounded `kMaxImportBytes` size check.
  [[nodiscard]] static KeyBindingImportResult importFromJsonFile(
      const QString& filePath,
      const std::function<bool(const QString&)>& isKnownAction = {});
};

}  // namespace gridlock::core::keybindings
