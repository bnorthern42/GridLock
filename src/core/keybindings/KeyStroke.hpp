/**
 * @file KeyStroke.hpp
 * @brief Arbitrary-depth keystroke and key-sequence primitives replacing QKeySequence's 4-key limit.
 *
 * Supports single keys, modifier chords, modifier-only leaders (e.g., Ctrl+Alt),
 * case-sensitive vs case-insensitive letter matching, portable serialization, and
 * human-readable keycap formatting.
 */

#pragma once

#include <QKeyEvent>
#include <QKeySequence>
#include <QString>
#include <Qt>

#include <vector>

namespace gridlock::core::keybindings {

/// @brief Single normalized keyboard stroke (regular key with modifiers or modifier-only leader).
struct KeyStroke {
  int key = Qt::Key_unknown;                          ///< Qt::Key enum value, or Qt::Key_unknown for modifier-only.
  Qt::KeyboardModifiers modifiers = Qt::NoModifier;   ///< Normalized Ctrl | Alt | Shift | Meta bitmask.
  bool isModifierOnly = false;                        ///< True for modifier-only leader strokes (e.g., Ctrl+Alt).

  /// @brief Returns true when this stroke represents either a non-empty modifier chord or a valid Qt key.
  [[nodiscard]] bool isValid() const noexcept;

  /// @brief Exact structural equality (case-sensitive).
  [[nodiscard]] bool operator==(const KeyStroke& other) const noexcept;

  /// @brief Strict weak ordering for deterministic sorting and lookup.
  [[nodiscard]] bool operator<(const KeyStroke& other) const noexcept;

  /// @brief Compares two strokes honoring `caseSensitive` for letter keys (`g` vs `G` / `Shift+G`).
  [[nodiscard]] bool matches(const KeyStroke& other, bool caseSensitive = true) const noexcept;

  /// @brief Returns a canonicalized stroke suitable for comparison under `caseSensitive`.
  [[nodiscard]] KeyStroke canonicalized(bool caseSensitive = true) const noexcept;

  /// @brief Portable round-trip string form (e.g. `Ctrl+Alt`, `Shift+B`, `Space`, `F5`, `g`).
  [[nodiscard]] QString toPortableString() const;

  /// @brief Human-readable keycap form for Which-Key popups and breadcrumbs.
  [[nodiscard]] QString toDisplayString(bool caseSensitive = true) const;

  /// @brief Strips platform/keypad noise and retains Ctrl, Alt, Shift, and Meta modifiers.
  [[nodiscard]] static Qt::KeyboardModifiers normalizeModifiers(Qt::KeyboardModifiers raw) noexcept;

  /// @brief Extracts a normalized `KeyStroke` from a `QKeyEvent`.
  /// When `allowModifierOnly` is true, modifier key presses yield `isModifierOnly = true` strokes.
  [[nodiscard]] static KeyStroke fromQtKeyEvent(const QKeyEvent* event, bool allowModifierOnly = false);

  /// @brief Parses a single portable or shorthand token (`Ctrl+Alt`, `Shift+B`, `C-x`, `Space`, `F5`, `G`, `g`).
  [[nodiscard]] static KeyStroke fromPortableString(const QString& text, bool* ok = nullptr);
};

/// @brief Arbitrary-depth ordered sequence of `KeyStroke` entries (no 4-key cap).
using KeySequence = std::vector<KeyStroke>;

/// @brief Strict weak ordering functor respecting `caseSensitive` comparison semantics.
struct KeyStrokeLess {
  bool caseSensitive = true;
  [[nodiscard]] bool operator()(const KeyStroke& a, const KeyStroke& b) const noexcept {
    return a.canonicalized(caseSensitive) < b.canonicalized(caseSensitive);
  }
};

/// @brief Parses an arbitrary-depth sequence string (`"Ctrl+Alt -> D -> Shift+B -> T"`,
///        `"<leader> d b"`, `"Ctrl+K, Ctrl+C"`, `"Space -> Space -> F"`).
[[nodiscard]] KeySequence parseKeySequence(const QString& notation,
                                           const KeySequence& leaderFallback = {},
                                           bool* ok = nullptr);

/// @brief Converts a legacy Qt `QKeySequence` (up to 4 keys) into a `KeySequence`.
[[nodiscard]] KeySequence keySequenceFromQKeySequence(const QKeySequence& qtSeq);

/// @brief Formats `seq` into portable `" -> "`-delimited notation.
[[nodiscard]] QString formatKeySequencePortable(const KeySequence& seq,
                                                const QString& separator = QStringLiteral(" -> "));

/// @brief Formats `seq` into human-readable keycap notation.
[[nodiscard]] QString formatKeySequenceDisplay(const KeySequence& seq,
                                               bool caseSensitive = true,
                                               const QString& separator = QStringLiteral(" -> "));

/// @brief Compares two `KeySequence` values element-by-element using `caseSensitive`.
[[nodiscard]] bool keySequencesEqual(const KeySequence& a,
                                     const KeySequence& b,
                                     bool caseSensitive = true) noexcept;

/// @brief Returns true if `prefix` is a non-empty strict or equal prefix of `full`.
[[nodiscard]] bool keySequenceStartsWith(const KeySequence& full,
                                         const KeySequence& prefix,
                                         bool caseSensitive = true) noexcept;

}  // namespace gridlock::core::keybindings
