/**
 * @file KeyBindingManager.hpp
 * @brief Single-source-of-truth manager for hierarchical Which-Key keybindings,
 *        conflict detection, ambiguous-prefix policies, command catalog integration
 *        (`ShortcutManager` + plugin `CommandRegistry`), and `[which_key]` persistence.
 */

#pragma once

#include "KeyBindingSerializer.hpp"
#include "KeyBindingTrie.hpp"

#include <QObject>
#include <QPointer>
#include <QString>
#include <QVector>

#include <cstdint>
#include <functional>
#include <vector>

namespace gridlock::core::keybindings {

/// @brief Searchable command metadata exposed to Preferences -> Keybindings -> Which-Key.
struct CommandDescriptor {
  QString id;
  QString label;
  QString category;
  QString description;
  QString scope = QStringLiteral("Global");
  QString source;  ///< `"Built-in"` or plugin display name / ID.
  bool isPlugin = false;
};

/// @brief External single-key/chord shortcut entry checked for prefix collisions.
struct ExternalShortcutEntry {
  QString actionId;
  QString label;
  QString scope = QStringLiteral("Global");
  KeySequence sequence;
};

/// @brief Classification of a keybinding registration check.
enum class ConflictKind : uint8_t {
  Valid = 0,
  Duplicate = 1,
  AmbiguousPrefix = 2,
  ExistingShortcutConflict = 3,
  MultipleLeadersDisabled = 4,
  ModifierOnlyLeaderDisabled = 5,
  InvalidSequence = 6,
};

/// @brief Detailed diagnostic returned by `KeyBindingManager::checkConflict()`.
struct ConflictReport {
  ConflictKind kind = ConflictKind::Valid;
  QString message;
  QString conflictingNodeId;
  QString conflictingActionId;
  QString conflictingDisplayName;
  KeySequence conflictingSequence;

  [[nodiscard]] bool isValid() const noexcept { return kind == ConflictKind::Valid; }
};

/// @brief Outcome of registering a binding through an `AmbiguousPrefixPolicy`.
struct RegisterBindingResult {
  bool applied = false;
  ConflictReport conflict;
  KeyBindingNode* node = nullptr;
  KeyBindingNode* reassignedNode = nullptr;  ///< Populated when `ConvertToCategoryAndReassign` moved an existing action.
  QString message;
};

/// @brief Shared runtime & Preferences manager for GridLock's hierarchical keybindings.
class KeyBindingManager : public QObject {
  Q_OBJECT

 public:
  /// @brief Returns the process-wide `KeyBindingManager` singleton instance.
  static KeyBindingManager& instance();

  /// @brief Constructs an isolated manager (useful for unit tests without mutating global state).
  explicit KeyBindingManager(QObject* parent = nullptr);
  ~KeyBindingManager() override = default;

  /// @brief Attaches a live plugin command provider callback + QObject notifier (decouples core from plugins).
  void setPluginCommandSource(QObject* notifier,
                              std::function<QVector<CommandDescriptor>()> fetcher);

  /// @brief Attaches a `plugins::CommandRegistry` (or compatible QObject) so C99/Lua plugin commands appear live.
  template <typename RegistryT>
  void setPluginCommandRegistry(RegistryT* registry) {
    if (!registry) {
      setPluginCommandSource(nullptr, {});
      return;
    }
    QPointer<RegistryT> guard(registry);
    setPluginCommandSource(
        registry,
        [guard]() -> QVector<CommandDescriptor> {
          QVector<CommandDescriptor> out;
          if (!guard) return out;
          for (const auto& pc : guard->commands()) {
            if (pc.isSeparator || pc.commandId.trimmed().isEmpty()) continue;
            CommandDescriptor d;
            d.id = pc.commandId;
            d.label = pc.title.trimmed().isEmpty() ? pc.commandId : pc.title.trimmed();
            d.category = QStringLiteral("Plugins");
            d.description = pc.description;
            d.scope = QStringLiteral("Global");
            d.source = !pc.pluginDisplayName.trimmed().isEmpty()
                           ? pc.pluginDisplayName.trimmed()
                           : (!pc.pluginIdStr.trimmed().isEmpty() ? pc.pluginIdStr.trimmed()
                                                                  : QStringLiteral("Plugin"));
            d.isPlugin = true;
            out.append(std::move(d));
          }
          return out;
        });
    connect(registry, &RegistryT::commandsChanged, this, &KeyBindingManager::commandsChanged,
            Qt::UniqueConnection);
  }

  /// @brief Optional override list of external shortcuts (used by tests to simulate `ShortcutManager` entries).
  void setAdditionalExternalShortcuts(QVector<ExternalShortcutEntry> entries);

  /// @brief Builds GridLock's unified default trie matching every live `KeyChordTrie` binding
  ///        with zero duplicates and zero dead no-op chords.
  [[nodiscard]] static KeyBindingTrie buildDefaultTrie(
      const QString& leaderNotation = QStringLiteral("Space"),
      const QString& workspaceRoot = QString());

  /// @brief Returns a read-only reference to the live authoritative `KeyBindingTrie`.
  [[nodiscard]] const KeyBindingTrie& trie() const noexcept { return m_trie; }

  /// @brief Returns a deep clone of the live trie for staged editing in Preferences (discardable on Cancel).
  [[nodiscard]] KeyBindingTrie cloneTrie() const { return m_trie.clone(); }

  /// @brief Replaces the live trie (optionally persisting `keybindings.json` to disk) and emits `trieChanged()`.
  void setTrie(KeyBindingTrie newTrie, bool persist = false);

  /// @brief Resets the live trie to `buildDefaultTrie()` (optionally persisting) and emits `trieChanged()`.
  void resetToDefaults(const QString& leaderNotation = QStringLiteral("Space"),
                       const QString& workspaceRoot = QString(),
                       bool persist = false);

  /// @brief Returns the active `WhichKeyPreferences`.
  [[nodiscard]] const WhichKeyPreferences& preferences() const noexcept { return m_prefs; }

  /// @brief Updates preferences (clamped), optionally persists `[which_key]` to `config.toml`, and emits `preferencesChanged()`.
  void setPreferences(const WhichKeyPreferences& prefs, bool persist = false);

  /// @brief Loads `[which_key]` preferences and `keybindings.json` from `configDirOverride` (or active `ConfigManager` dir).
  bool loadFromDisk(const QString& configDirOverride = QString(), QString* outError = nullptr);

  /// @brief Saves `[which_key]` preferences to `config.toml` and hierarchy to `keybindings.json` atomically.
  bool saveToDisk(const QString& configDirOverride = QString(), QString* outError = nullptr) const;

  /// @brief Imports a hierarchy JSON file using safe bounds & command validation (does NOT mutate live state unless `applyToLive` is true).
  [[nodiscard]] KeyBindingImportResult importHierarchyFile(const QString& filePath,
                                                           bool applyToLive = false,
                                                           bool persist = false);

  /// @brief Exports the current trie (and preferences) to `filePath`.
  bool exportHierarchyFile(const QString& filePath,
                           bool includePreferences = true,
                           QString* outError = nullptr) const;

  /// @brief Returns all searchable commands from `ShortcutManager`, built-in chord commands, and C99/Lua plugins.
  [[nodiscard]] QVector<CommandDescriptor> availableCommands(const QString& searchFilter = QString()) const;

  /// @brief Returns true when `actionId` is registered in `ShortcutManager`, built-in chords, or plugins.
  [[nodiscard]] bool hasCommand(const QString& actionId) const;

  /// @brief Evaluates all 5 conflict cases + preference constraints for registering `seq` in `context`.
  [[nodiscard]] ConflictReport checkConflict(const KeySequence& seq,
                                             const QString& context = QStringLiteral("Global"),
                                             const QString& excludeNodeId = QString(),
                                             const KeyBindingTrie* trieOverride = nullptr,
                                             const WhichKeyPreferences* prefsOverride = nullptr) const;

  /// @brief Registers `spec` at `seq` using `policy` (defaults to `preferences().ambiguousPrefixPolicy`).
  ///        When `targetTrie` is nullptr, mutates the live trie and emits `trieChanged()` on success.
  RegisterBindingResult registerBindingWithPolicy(const KeySequence& seq,
                                                  const KeyBindingNode& spec,
                                                  AmbiguousPrefixPolicy policy,
                                                  KeyBindingTrie* targetTrie = nullptr,
                                                  const KeyStroke& reassignedChildStroke = KeyStroke{},
                                                  const WhichKeyPreferences* prefsOverride = nullptr);

 signals:
  void trieChanged();
  void preferencesChanged();
  void commandsChanged();

 private:
  [[nodiscard]] QVector<ExternalShortcutEntry> collectExternalShortcuts() const;
  [[nodiscard]] QString resolveConfigDir(const QString& overrideDir) const;

  KeyBindingTrie m_trie;
  WhichKeyPreferences m_prefs;
  QPointer<QObject> m_pluginNotifier;
  std::function<QVector<CommandDescriptor>()> m_pluginCommandFetcher;
  QVector<ExternalShortcutEntry> m_extraExternalShortcuts;
};

}  // namespace gridlock::core::keybindings
