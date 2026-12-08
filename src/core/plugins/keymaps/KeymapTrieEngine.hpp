/**
 * @file KeymapTrieEngine.hpp
 * @brief Modal and Emacs/Vim multi-key chord trie (`gridlock_keymap_api_t`).
 */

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

/** @brief Normalized single keystroke + modifier chord inside a multi-key sequence. */
struct KeyChord {
  int key = 0;               ///< Lowercased Unicode codepoint for ASCII letters/printable, or `Qt::Key`.
  uint32_t modifiers = 0u;   ///< Bitmask: 1=Ctrl, 2=Alt/Meta, 4=Shift (only for non-printable/Ctrl/Alt chords).

  bool operator<(const KeyChord& other) const noexcept {
    if (key != other.key) return key < other.key;
    return modifiers < other.modifiers;
  }
  bool operator==(const KeyChord& other) const noexcept {
    return key == other.key && modifiers == other.modifiers;
  }
};

enum class KeyMatchDisposition : uint8_t {
  NoMatch = 0,
  PendingPrefix = 1,
  Matched = 2
};

struct KeyMatchResult {
  KeyMatchDisposition disposition = KeyMatchDisposition::NoMatch;
  QString commandId;
  QString args;
};

/**
 * @class KeymapTrieEngine
 * @brief Evaluates Emacs (`C-c m r`) and Vim (`<leader>mr`) chord sequences across 5 editor modes.
 */
class KeymapTrieEngine : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  explicit KeymapTrieEngine(CommandRegistry* registry,
                            AutocmdDispatcher* autocmd = nullptr,
                            QObject* parent = nullptr);
  ~KeymapTrieEngine() override = default;

  const gridlock_keymap_api_t* vtable() const noexcept { return &m_vtable; }

  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;
  void clearAll() override;

  GridLockStatus setKeymap(uint32_t ownerPluginId,
                           const QString& pluginIdStr,
                           const gridlock_keymap_desc_t* desc);
  GridLockStatus delKeymap(uint32_t ownerPluginId,
                           int32_t mode,
                           const QString& lhs,
                           uint64_t bufferId);
  GridLockStatus setLeaderKey(const QString& leaderNotation);

  int32_t editorMode() const;
  void setEditorMode(int32_t mode, uint64_t activeBufId = 0u, const QString& activeUri = QString());
  void resetPendingState();

  bool wouldInterceptKeyEvent(int32_t activeMode, uint64_t bufferId, const QKeyEvent* event) const;
  KeyMatchResult feedKeyEvent(int32_t activeMode, uint64_t bufferId, const QKeyEvent* event);
  KeyMatchResult feedKeyNotation(int32_t activeMode, uint64_t bufferId, const QString& singleKeyNotation);

  QString shortcutHintForCommand(const QString& commandId) const;

  static QVector<KeyChord> parseKeySequence(const QString& lhs, const QVector<KeyChord>& leaderChords);
  static bool keyChordFromQtEvent(const QKeyEvent* event, KeyChord* outChord);

 signals:
  void keymapsChanged();
  void editorModeChanged(int32_t newMode);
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
