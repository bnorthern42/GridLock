// Modal and Emacs/Vim multi-key chord trie (`gridlock_keymap_api_t`).

#pragma once

#include "../IPluginSubsystem.hpp"
#include "CommandRegistry.hpp"
#include "gridlock/plugin_keymap_api.h"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

#include <QKeyEvent>
#include <QObject>
#include <QString>
#include <QVector>

namespace gridlock::core::plugins {

class AutocmdDispatcher;

// Normalized single keystroke and modifier chord inside a multi-key sequence.
struct KeyChord {
  // Lowercased Unicode codepoint for ASCII letters/printable keys, or `Qt::Key`
  // enum value for non-printable keys.
  int key = 0;
  // Modifier bitmask: `1` = Ctrl, `2` = Alt/Meta, `4` = Shift (set only for
  // non-printable or Ctrl/Alt chords so shifted printable characters match by
  // codepoint).
  uint32_t modifiers = 0u;

  // Strict weak ordering for `std::map` trie edge keys.
  bool operator<(const KeyChord& other) const noexcept {
    if (key != other.key) return key < other.key;
    return modifiers < other.modifiers;
  }

  // Exact key and modifier equality comparison.
  bool operator==(const KeyChord& other) const noexcept {
    return key == other.key && modifiers == other.modifiers;
  }
};

// Resolution state produced after feeding a keystroke into `KeymapTrieEngine`.
enum class KeyMatchDisposition : uint8_t {
  // The sequence matched no global or buffer-local binding; forward to Qt.
  NoMatch = 0,
  // The chord extended a valid prefix and awaits subsequent keystrokes.
  PendingPrefix = 1,
  // A leaf binding matched; `KeyMatchResult::commandId` and `args` are set.
  Matched = 2
};

// Result returned by `KeymapTrieEngine::feedKeyEvent()` and
// `feedKeyNotation()`.
struct KeyMatchResult {
  // Whether the keystroke matched, extended a prefix, or missed.
  KeyMatchDisposition disposition = KeyMatchDisposition::NoMatch;
  // Target command ID when `disposition == KeyMatchDisposition::Matched`.
  QString commandId;
  // Optional static argument string bound to the matched leaf.
  QString args;
};

// Evaluates Emacs (`C-c m r`) and Vim (`<leader>mr`) multi-key chord sequences
// across all `GRIDLOCK_KEYMAP_MODE_COUNT` editor modes.
//
// Each editor mode owns an independent `TrieNode` tree storing both global
// (`bufferId == 0`) and buffer-local (`bufferId > 0`) leaf bindings, with
// buffer-local entries shadowing global entries at the same sequence. All trie
// mutations and prefix walks are serialized under `m_mutex`.
class KeymapTrieEngine : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  // Constructs the engine wired to `registry` for command execution and
  // optional `autocmd` for `MODE_CHANGED` dispatch.
  explicit KeymapTrieEngine(CommandRegistry* registry,
                            AutocmdDispatcher* autocmd = nullptr,
                            QObject* parent = nullptr);

  // Default virtual destructor.
  ~KeymapTrieEngine() override = default;

  // Returns the immutable C99 `gridlock_keymap_api_t` vtable pointer.
  const gridlock_keymap_api_t* vtable() const noexcept { return &m_vtable; }

  // Prunes all keymap leaves owned by `numericPluginId` across every mode trie.
  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;

  // Clears all mode tries and resets any pending multi-key prefix.
  void clearAll() override;

  // Inserts or replaces a keymap binding described by `desc` into the mode trie
  // for `ownerPluginId`.
  GridLockStatus setKeymap(uint32_t ownerPluginId,
                           const QString& pluginIdStr,
                           const gridlock_keymap_desc_t* desc);

  // Removes a keymap binding matching `(mode, lhs, bufferId)` owned by
  // `ownerPluginId`.
  GridLockStatus delKeymap(uint32_t ownerPluginId,
                           int32_t mode,
                           const QString& lhs,
                           uint64_t bufferId);

  // Updates the `<leader>` expansion sequence used when parsing future keymaps.
  GridLockStatus setLeaderKey(const QString& leaderNotation);

  // Returns the current `GridLockEditorMode` value.
  int32_t editorMode() const;

  // Transitions the active editor mode, emitting `editorModeChanged()` and
  // dispatching `GRIDLOCK_AUTOCMD_MODE_CHANGED` when the mode changes.
  void setEditorMode(int32_t mode, uint64_t activeBufId = 0u, const QString& activeUri = QString());

  // Clears any in-progress multi-key chord prefix without changing bindings.
  void resetPendingState();

  // Returns true if feeding `event` in `(activeMode, bufferId)` would match a
  // binding or advance a pending prefix (side-effect free).
  bool wouldInterceptKeyEvent(int32_t activeMode, uint64_t bufferId, const QKeyEvent* event) const;

  // Advances the mode trie state machine with Qt key `event` for `bufferId`.
  KeyMatchResult feedKeyEvent(int32_t activeMode, uint64_t bufferId, const QKeyEvent* event);

  // Advances the mode trie state machine using a single key notation token
  // (for example `"C-c"`, `"<leader>"`, `"r"`).
  KeyMatchResult feedKeyNotation(int32_t activeMode, uint64_t bufferId, const QString& singleKeyNotation);

  // Returns a formatted shortcut hint string for the first binding targeting
  // `commandId`, or empty if unbound.
  QString shortcutHintForCommand(const QString& commandId) const;

  // Parses an Emacs/Vim chord notation string `lhs`, expanding `<leader>` to
  // `leaderChords`.
  static QVector<KeyChord> parseKeySequence(const QString& lhs, const QVector<KeyChord>& leaderChords);

  // Converts a Qt `QKeyEvent` into a normalized `KeyChord`; returns false for
  // standalone modifier keypresses (`Shift`, `Ctrl`, `Alt`, `Meta`).
  static bool keyChordFromQtEvent(const QKeyEvent* event, KeyChord* outChord);

 signals:
  // Emitted when any keymap binding is added, removed, or pruned on unload.
  void keymapsChanged();
  // Emitted when `setEditorMode()` changes the active editor mode.
  void editorModeChanged(int32_t newMode);
  // Emitted when a plugin toggles Vim modal editing via `keymap->set_vim_mode`.
  void vimModeChanged(bool enabled);

 private:
  struct KeymapLeafBinding {
    bool valid = false;
    uint32_t ownerPluginId = 0u;
    QString pluginIdStr;
    QString lhsDisplay;
    QString commandId;
    QString args;
    QString description;
    bool silent = false;
    bool nowait = false;
  };

  struct TrieNode {
    std::map<KeyChord, std::unique_ptr<TrieNode>> children;
    std::map<uint64_t, KeymapLeafBinding> bindingsByBuffer;  ///< `0` = all buffers, `>0` = buffer-local.
  };

  static bool prunePluginFromNode(TrieNode& node, uint32_t numericPluginId, const QString& pluginId);
  static const TrieNode* walkSequence(const TrieNode& root, const std::vector<KeyChord>& seq);
  static const KeymapLeafBinding* resolveBindingAt(const TrieNode& node, uint64_t bufferId);
  static bool subtreeHasApplicableBinding(const TrieNode& node, uint64_t bufferId);

  KeyMatchResult advanceChord(int32_t activeMode, uint64_t bufferId, const KeyChord& chord);

  static GridLockStatus GRIDLOCK_CALL cbRegisterCommand(void* hostCtx,
                                                        const gridlock_command_desc_t* desc) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbUnregisterCommand(void* hostCtx,
                                                          const char* commandIdUtf8) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbInvokeCommand(void* hostCtx,
                                                      const char* commandIdUtf8,
                                                      const char* argsUtf8) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbSetKeymap(void* hostCtx,
                                                  const gridlock_keymap_desc_t* desc) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbDelKeymap(void* hostCtx,
                                                  int32_t mode,
                                                  const char* lhsUtf8,
                                                  uint64_t bufferId) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbSetLeaderKey(void* hostCtx, const char* leaderUtf8) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbGetEditorMode(void* hostCtx, int32_t* outMode) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbSetEditorMode(void* hostCtx, int32_t mode) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbGetVimMode(void* hostCtx, bool* outEnabled) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbSetVimMode(void* hostCtx, bool enabled) noexcept;

  gridlock_keymap_api_t m_vtable = {};
  CommandRegistry* m_registry = nullptr;
  AutocmdDispatcher* m_autocmd = nullptr;
  mutable std::mutex m_mutex;
  std::array<TrieNode, GRIDLOCK_KEYMAP_MODE_COUNT> m_modeTries;
  QVector<KeyChord> m_leaderChords;
  std::vector<KeyChord> m_pendingPrefix;
  int32_t m_editorMode = GRIDLOCK_KEYMAP_MODE_INSERT;
};

}  // namespace gridlock::core::plugins
