/**
 * @file KeyChordTrie.hpp
 * @brief Canonical multi-stroke `KeyStroke` normalization and prefix trie (`KeyChordTrie`)
 *        powering Emacs/Neovim-style key chords, snippet chords, and `WhatKeyPopup`.
 */

#pragma once

#include "../plugins/keymaps/KeymapTrieEngine.hpp"

#include <QKeyEvent>
#include <QString>
#include <QVector>

#include <cstdint>
#include <map>
#include <memory>

namespace gridlock::core::input {

struct KeyStroke {
  static constexpr uint32_t kModCtrl = 1u;
  static constexpr uint32_t kModAlt = 2u;
  static constexpr uint32_t kModShift = 4u;

  int key = 0;             ///< Unicode codepoint for printable ASCII, or `Qt::Key` for special keys.
  uint32_t modifiers = 0;  ///< Bitmask of `kModCtrl`, `kModAlt`, `kModShift`.

  bool operator<(const KeyStroke& o) const noexcept {
    if (modifiers != o.modifiers) return modifiers < o.modifiers;
    return key < o.key;
  }
  bool operator==(const KeyStroke& o) const noexcept = default;

  /// @brief Normalizes a `QKeyEvent` (stripping KeypadModifier & redundant printable Shift, keeping `Ctrl+I` != `Tab`).
  static bool fromQtKeyEvent(const QKeyEvent* event, KeyStroke* outStroke);

  /// @brief Parses a chord notation string (`"<leader> d b"`, `"Ctrl+K Ctrl+F"`, `"ctrl+x m"`).
  [[nodiscard]] static QVector<KeyStroke> parseSequence(
      const QString& notation,
      const QVector<KeyStroke>& leaderStrokes = {KeyStroke{Qt::Key_Space, 0u}});

  /// @brief Formats a human-readable keycap token (`"SPC"`, `"Ctrl+K"`, `"d"`, `"F"`).
  [[nodiscard]] QString toDisplayToken() const;
};

enum class KeyChordDisposition : uint8_t {
  NoMatch = 0,
  PendingPrefix = 1,
  MatchedLeaf = 2,
};

struct KeyChordLeaf {
  bool valid = false;
  bool isSnippet = false;
  bool leaderScoped = false;     ///< True when active only in Vim Normal/Visual mode.
  bool emacsScoped = false;      ///< True when active only in Emacs editing mode.
  bool suppressInEmacs = false;  ///< True when shadowed by standard Emacs editor bindings (e.g. `Ctrl+K`).
  QString commandId;
  QString args;
  QString snippetPrefix;
  QString title;
  QString category;
};

struct KeyChordChildEntry {
  KeyStroke stroke;
  QString keycap;
  QString label;
  QString category;
  QString commandId;
  QString snippetPrefix;
  bool isGroup = false;
  bool isSnippet = false;
};

struct KeyChordEvalResult {
  KeyChordDisposition disposition = KeyChordDisposition::NoMatch;
  QString breadcrumb;
  KeyChordLeaf leaf;
  QVector<KeyChordChildEntry> children;
};

class KeyChordTrie {
 public:
  KeyChordTrie();
  ~KeyChordTrie() = default;

  void clear();

  void setLeaderNotation(const QString& leaderNotation);
  [[nodiscard]] const QVector<KeyStroke>& leaderStrokes() const noexcept { return m_leaderStrokes; }

  void registerGroup(const QString& prefixNotation,
                     const QString& groupLabel,
                     bool leaderScoped = false,
                     bool emacsScoped = false);

  void bindCommand(const QString& chordNotation,
                   const QString& commandId,
                   const QString& title,
                   const QString& category = QString(),
                   const QString& args = QString(),
                   bool leaderScoped = false,
                   bool emacsScoped = false,
                   bool suppressInEmacs = false);

  void bindSnippet(const QString& chordNotation,
                   const QString& snippetPrefix,
                   const QString& title = QString(),
                   bool leaderScoped = true);

  /// @brief Seeds GridLock's default `<leader>` (`+Debug`, `+MPI`, `+Code`, `+Snippets`, `+Window`),
  ///        `Ctrl+K` chords, and user `snippets.toml` `chord = "..."` bindings.
  void populateDefaults(const QString& leaderNotation = QStringLiteral("Space"),
                        const QString& workspaceRoot = QString());

  /// @brief Synchronizes C99 and Lua plugin multi-stroke chords & groups into this trie.
  void importPluginChords(const QVector<plugins::ExportedPluginChordEntry>& entries);

  /// @brief Evaluates `seq` against the trie, enforcing `allowLeaderChords` and `allowEmacsChords` mode isolation.
  [[nodiscard]] KeyChordEvalResult evaluate(const QVector<KeyStroke>& seq,
                                            bool allowLeaderChords,
                                            bool allowEmacsChords = false) const;

  /// @brief Returns every bound leaf currently registered in the trie (deterministic key order).
  [[nodiscard]] QVector<KeyChordLeaf> allBoundLeaves() const;

  /// @brief Formats a breadcrumb string like `"SPC d -"` for `seq`.
  [[nodiscard]] static QString formatBreadcrumb(const QVector<KeyStroke>& seq);

 private:
  struct Node {
    std::map<KeyStroke, std::unique_ptr<Node>> children;
    QString groupLabel;
    bool groupLeaderScoped = false;
    bool groupEmacsScoped = false;
    KeyChordLeaf leaf;
  };

  [[nodiscard]] static bool subtreeHasAllowedLeaf(const Node& node,
                                                  bool allowLeaderChords,
                                                  bool allowEmacsChords);
  Node* ensurePath(const QVector<KeyStroke>& seq);
  [[nodiscard]] const Node* findPath(const QVector<KeyStroke>& seq) const;

  Node m_root;
  QVector<KeyStroke> m_leaderStrokes;
};

}  // namespace gridlock::core::input
