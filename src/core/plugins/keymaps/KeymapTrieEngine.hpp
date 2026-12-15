/// @file KeymapTrieEngine.hpp
/// @brief Modal and Emacs/Vim multi-key chord trie (`gridlock_keymap_api_t`).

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

/// @brief Normalized single keystroke and modifier chord inside a multi-key sequence.
struct KeyChord {
  /// @brief Lowercased Unicode codepoint for ASCII letters/printable keys, or `Qt::Key` enum value for non-printable keys.
  int key = 0;
  /// @brief Modifier bitmask (`1` = Ctrl, `2` = Alt/Meta, `4` = Shift).
  /// @par Shift Encoding
  /// Set only for non-printable or Ctrl/Alt chords so shifted printable characters match by codepoint.
  uint32_t modifiers = 0u;

  /// @brief Strict weak ordering for `std::map` trie edge keys.
  /// @param other Right-hand chord operand.
  /// @returns True if `*this` orders before `other`.
  bool operator<(const KeyChord& other) const noexcept {
    if (key != other.key) return key < other.key;
    return modifiers < other.modifiers;
  }

  /// @brief Exact key and modifier equality comparison.
  /// @param other Right-hand chord operand.
  /// @returns True if both key and modifiers match.
  bool operator==(const KeyChord& other) const noexcept {
    return key == other.key && modifiers == other.modifiers;
  }
};

/// @brief Resolution state produced after feeding a keystroke into `KeymapTrieEngine`.
enum class KeyMatchDisposition : uint8_t {
  /// @brief The sequence matched no global or buffer-local binding; forward to Qt.
  NoMatch = 0,
  /// @brief The chord extended a valid prefix and awaits subsequent keystrokes.
  PendingPrefix = 1,
  /// @brief A leaf binding matched; `KeyMatchResult::commandId` and `args` are set.
  Matched = 2
};

/// @brief Result returned by `KeymapTrieEngine::feedKeyEvent()` and `feedKeyNotation()`.
struct KeyMatchResult {
  /// @brief Whether the keystroke matched, extended a prefix, or missed.
  KeyMatchDisposition disposition = KeyMatchDisposition::NoMatch;
  /// @brief Target command ID when `disposition == KeyMatchDisposition::Matched`.
  QString commandId;
  /// @brief Optional static argument string bound to the matched leaf.
  QString args;
  /// @brief Non-empty when the matched leaf directly triggers a snippet expansion.
  QString snippetPrefix;
};

/// @brief Exported summary of a plugin keymap leaf or chord group for `WhichKeyPopup` synchronization.
struct ExportedPluginChordEntry {
  int32_t mode = GRIDLOCK_KEYMAP_MODE_GLOBAL;
  QString lhs;
  QString commandId;
  QString args;
  QString snippetPrefix;
  QString description;
  QString groupLabel;
  bool isGroup = false;
};

/// @brief Evaluates Emacs (`C-c m r`) and Vim (`<leader>mr`) multi-key chord sequences across all `GRIDLOCK_KEYMAP_MODE_COUNT` editor modes.
/// @par Trie Shadowing & Thread Safety
/// Each editor mode owns an independent `TrieNode` tree storing both global (`bufferId == 0`) and
/// buffer-local (`bufferId > 0`) leaf bindings, with buffer-local entries shadowing global entries
/// at the same sequence. All trie mutations and prefix walks are serialized under `m_mutex`.
class KeymapTrieEngine : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  /// @brief Constructs the engine wired to `registry` for command execution and optional `autocmd` for `MODE_CHANGED` dispatch.
  /// @param registry Command catalog used to resolve matched bindings.
  /// @param autocmd Optional autocmd dispatcher for mode-change notifications.
  /// @param parent Optional Qt parent object.
  explicit KeymapTrieEngine(CommandRegistry* registry,
                            AutocmdDispatcher* autocmd = nullptr,
                            QObject* parent = nullptr);

  /// @brief Default virtual destructor.
  ~KeymapTrieEngine() override = default;

  /// @brief Returns the immutable C99 `gridlock_keymap_api_t` vtable pointer.
  /// @returns Pointer to the `gridlock_keymap_api_t` dispatch table.
  const gridlock_keymap_api_t* vtable() const noexcept { return &m_vtable; }

  /// @brief Prunes all keymap leaves owned by `numericPluginId` across every mode trie.
  /// @param numericPluginId Host-assigned numeric plugin identifier.
  /// @param pluginId Canonical UTF-8 plugin identifier string.
  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;

  /// @brief Clears all mode tries and resets any pending multi-key prefix.
  void clearAll() override;

  /// @brief Inserts or replaces a keymap binding described by `desc` into the mode trie for `ownerPluginId`.
  /// @param ownerPluginId Numeric plugin ID of the binding owner.
  /// @param pluginIdStr Canonical string ID of the binding owner.
  /// @param desc C99 keymap descriptor.
  /// @returns `GRIDLOCK_OK` on success, or an error status if `desc` is invalid.
  GridLockStatus setKeymap(uint32_t ownerPluginId,
                           const QString& pluginIdStr,
                           const gridlock_keymap_desc_t* desc);

  /// @brief Removes a keymap binding matching `(mode, lhs, bufferId)` owned by `ownerPluginId`.
  /// @param ownerPluginId Numeric plugin ID of the binding owner.
  /// @param mode Target `GridLockEditorMode` index.
  /// @param lhs Key notation sequence to remove.
  /// @param bufferId Buffer scope (`0` for global, `> 0` for buffer-local).
  /// @returns `GRIDLOCK_OK` on removal, or `GRIDLOCK_ERR_NOT_FOUND` if absent.
  GridLockStatus delKeymap(uint32_t ownerPluginId,
                           int32_t mode,
                           const QString& lhs,
                           uint64_t bufferId);

  /// @brief Updates the `<leader>` expansion sequence used when parsing future keymaps.
  /// @param leaderNotation Key notation string (for example `"<space>"` or `"\\"`).
  /// @returns `GRIDLOCK_OK` if `leaderNotation` parses cleanly.
  GridLockStatus setLeaderKey(const QString& leaderNotation);

  /// @brief Registers a `WhichKeyPopup` group label at `prefixLhs` in `mode`.
  GridLockStatus registerChordGroup(uint32_t ownerPluginId,
                                    const QString& pluginIdStr,
                                    int32_t mode,
                                    const QString& prefixLhs,
                                    const QString& groupLabel);

  /// @brief Binds multi-stroke chord `lhs` directly to expanding `snippetPrefix`.
  GridLockStatus setSnippetKeymap(uint32_t ownerPluginId,
                                  const QString& pluginIdStr,
                                  int32_t mode,
                                  const QString& lhs,
                                  const QString& snippetPrefix,
                                  const QString& description);

  /// @brief Returns all registered plugin chord leaves and chord groups for `WhichKeyPopup`.
  [[nodiscard]] QVector<ExportedPluginChordEntry> exportedPluginChords() const;

  /// @brief Returns the current `GridLockEditorMode` value.
  /// @returns Active editor mode enum value.
  int32_t editorMode() const;

  /// @brief Transitions the active editor mode, emitting `editorModeChanged()` and dispatching `GRIDLOCK_AUTOCMD_MODE_CHANGED` when the mode changes.
  /// @param mode Target `GridLockEditorMode` enum value.
  /// @param activeBufId Active buffer handle (`0` if none).
  /// @param activeUri Active file path or URI.
  void setEditorMode(int32_t mode, uint64_t activeBufId = 0u, const QString& activeUri = QString());

  /// @brief Clears any in-progress multi-key chord prefix without changing bindings.
  void resetPendingState();

  /// @brief Returns true if feeding `event` in `(activeMode, bufferId)` would match a binding or advance a pending prefix (side-effect free).
  /// @param activeMode Current editor mode index.
  /// @param bufferId Active buffer handle (`0` if none).
  /// @param event Qt key event to probe.
  /// @returns True if the key event would be intercepted.
  bool wouldInterceptKeyEvent(int32_t activeMode, uint64_t bufferId, const QKeyEvent* event) const;

  /// @brief Advances the mode trie state machine with Qt key `event` for `bufferId`.
  /// @param activeMode Current editor mode index.
  /// @param bufferId Active buffer handle (`0` if none).
  /// @param event Incoming Qt key event.
  /// @returns Match disposition and optional command payload.
  KeyMatchResult feedKeyEvent(int32_t activeMode, uint64_t bufferId, const QKeyEvent* event);

  /// @brief Advances the mode trie state machine using a single key notation token (for example `"C-c"`, `"<leader>"`, `"r"`).
  /// @param activeMode Current editor mode index.
  /// @param bufferId Active buffer handle (`0` if none).
  /// @param singleKeyNotation Single chord notation string.
  /// @returns Match disposition and optional command payload.
  KeyMatchResult feedKeyNotation(int32_t activeMode, uint64_t bufferId, const QString& singleKeyNotation);

  /// @brief Returns a formatted shortcut hint string for the first binding targeting `commandId`, or empty if unbound.
  /// @param commandId Target command identifier.
  /// @returns Human-readable shortcut hint string.
  QString shortcutHintForCommand(const QString& commandId) const;

  /// @brief Parses an Emacs/Vim chord notation string `lhs`, expanding `<leader>` to `leaderChords`.
  /// @param lhs Raw key sequence notation string.
  /// @param leaderChords Expanded chord sequence substituted for `<leader>`.
  /// @returns Parsed vector of normalized `KeyChord` steps.
  static QVector<KeyChord> parseKeySequence(const QString& lhs, const QVector<KeyChord>& leaderChords);

  /// @brief Converts a Qt `QKeyEvent` into a normalized `KeyChord`.
  /// @param event Source Qt key event.
  /// @param outChord Destination chord populated on success.
  /// @returns False for standalone modifier keypresses (`Shift`, `Ctrl`, `Alt`, `Meta`).
  static bool keyChordFromQtEvent(const QKeyEvent* event, KeyChord* outChord);

 signals:
  /// @brief Emitted when any keymap binding is added, removed, or pruned on unload.
  void keymapsChanged();

  /// @brief Emitted when `setEditorMode()` changes the active editor mode.
  /// @param newMode Updated `GridLockEditorMode` value.
  void editorModeChanged(int32_t newMode);

  /// @brief Emitted when a plugin toggles Vim modal editing via `keymap->set_vim_mode`.
  /// @param enabled True when Vim modal editing is active.
  void vimModeChanged(bool enabled);

 private:
  struct KeymapLeafBinding {
    bool valid = false;
    uint32_t ownerPluginId = 0u;
    QString pluginIdStr;
    QString lhsDisplay;
    QString commandId;
    QString args;
    QString snippetPrefix;
    QString description;
    bool silent = false;
    bool nowait = false;
  };

  struct TrieNode {
    std::map<KeyChord, std::unique_ptr<TrieNode>> children;
    std::map<uint64_t, KeymapLeafBinding> bindingsByBuffer;  ///< `0` = all buffers, `>0` = buffer-local.
    QString groupLabel;
    uint32_t groupOwnerPluginId = 0u;
    QString groupPluginIdStr;
    QString groupLhsDisplay;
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
  static GridLockStatus GRIDLOCK_CALL cbRegisterChordGroup(void* hostCtx,
                                                           int32_t mode,
                                                           const char* prefixLhsUtf8,
                                                           const char* groupLabelUtf8) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbSetSnippetKeymap(void* hostCtx,
                                                         int32_t mode,
                                                         const char* lhsUtf8,
                                                         const char* snippetPrefixUtf8,
                                                         const char* descUtf8) noexcept;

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
