/**
 * @file KeyStroke.cpp
 * @brief Normalization, parsing, formatting, and comparison for arbitrary-depth KeyStroke/KeySequence.
 */

#include "KeyStroke.hpp"

#include <QRegularExpression>
#include <QStringList>

namespace gridlock::core::keybindings {
namespace {

struct NamedKeyEntry {
  const char* canonical;
  const char* display;
  int qtKey;
};

constexpr NamedKeyEntry kNamedKeys[] = {
    {"Space", "Space", Qt::Key_Space},
    {"Tab", "Tab", Qt::Key_Tab},
    {"Enter", "Enter", Qt::Key_Return},
    {"Esc", "Esc", Qt::Key_Escape},
    {"Backspace", "Backspace", Qt::Key_Backspace},
    {"Delete", "Del", Qt::Key_Delete},
    {"Insert", "Ins", Qt::Key_Insert},
    {"Home", "Home", Qt::Key_Home},
    {"End", "End", Qt::Key_End},
    {"PageUp", "PgUp", Qt::Key_PageUp},
    {"PageDown", "PgDn", Qt::Key_PageDown},
    {"Up", "Up", Qt::Key_Up},
    {"Down", "Down", Qt::Key_Down},
    {"Left", "Left", Qt::Key_Left},
    {"Right", "Right", Qt::Key_Right},
};

bool isModifierQtKey(int qtKey) noexcept {
  return qtKey == Qt::Key_Control || qtKey == Qt::Key_Shift || qtKey == Qt::Key_Alt ||
         qtKey == Qt::Key_AltGr || qtKey == Qt::Key_Meta || qtKey == Qt::Key_Super_L ||
         qtKey == Qt::Key_Super_R;
}

Qt::KeyboardModifiers modifierFlagForQtKey(int qtKey) noexcept {
  switch (qtKey) {
    case Qt::Key_Control: return Qt::ControlModifier;
    case Qt::Key_Shift: return Qt::ShiftModifier;
    case Qt::Key_Alt:
    case Qt::Key_AltGr: return Qt::AltModifier;
    case Qt::Key_Meta:
    case Qt::Key_Super_L:
    case Qt::Key_Super_R: return Qt::MetaModifier;
    default: return Qt::NoModifier;
  }
}

bool parseModifierToken(const QString& upper, Qt::KeyboardModifiers* outMod) {
  if (upper == QLatin1String("CTRL") || upper == QLatin1String("CONTROL")) {
    *outMod = Qt::ControlModifier;
    return true;
  }
  if (upper == QLatin1String("ALT")) {
    *outMod = Qt::AltModifier;
    return true;
  }
  if (upper == QLatin1String("SHIFT")) {
    *outMod = Qt::ShiftModifier;
    return true;
  }
  if (upper == QLatin1String("META") || upper == QLatin1String("SUPER") || upper == QLatin1String("CMD")) {
    *outMod = Qt::MetaModifier;
    return true;
  }
  return false;
}

bool parseSpecialKeyName(const QString& upper, int* outKey) {
  if (upper == QLatin1String("SPACE") || upper == QLatin1String("SPC")) {
    *outKey = Qt::Key_Space;
    return true;
  }
  if (upper == QLatin1String("TAB")) {
    *outKey = Qt::Key_Tab;
    return true;
  }
  if (upper == QLatin1String("ENTER") || upper == QLatin1String("RETURN") || upper == QLatin1String("CR")) {
    *outKey = Qt::Key_Return;
    return true;
  }
  if (upper == QLatin1String("ESC") || upper == QLatin1String("ESCAPE")) {
    *outKey = Qt::Key_Escape;
    return true;
  }
  if (upper == QLatin1String("BS") || upper == QLatin1String("BKSP") || upper == QLatin1String("BACKSPACE")) {
    *outKey = Qt::Key_Backspace;
    return true;
  }
  if (upper == QLatin1String("DEL") || upper == QLatin1String("DELETE")) {
    *outKey = Qt::Key_Delete;
    return true;
  }
  if (upper == QLatin1String("INS") || upper == QLatin1String("INSERT")) {
    *outKey = Qt::Key_Insert;
    return true;
  }
  if (upper == QLatin1String("PGUP") || upper == QLatin1String("PAGEUP")) {
    *outKey = Qt::Key_PageUp;
    return true;
  }
  if (upper == QLatin1String("PGDN") || upper == QLatin1String("PGDOWN") || upper == QLatin1String("PAGEDOWN")) {
    *outKey = Qt::Key_PageDown;
    return true;
  }
  for (const auto& entry : kNamedKeys) {
    if (upper == QString::fromLatin1(entry.canonical).toUpper()) {
      *outKey = entry.qtKey;
      return true;
    }
  }
  if (upper.size() >= 2 && upper.at(0) == QLatin1Char('F')) {
    bool okNum = false;
    const int fn = upper.mid(1).toInt(&okNum);
    if (okNum && fn >= 1 && fn <= 24) {
      *outKey = Qt::Key_F1 + (fn - 1);
      return true;
    }
  }
  return false;
}

QString formatModifierPrefix(Qt::KeyboardModifiers mods, bool trailingPlus) {
  QStringList parts;
  if (mods.testFlag(Qt::ControlModifier)) parts << QStringLiteral("Ctrl");
  if (mods.testFlag(Qt::AltModifier)) parts << QStringLiteral("Alt");
  if (mods.testFlag(Qt::ShiftModifier)) parts << QStringLiteral("Shift");
  if (mods.testFlag(Qt::MetaModifier)) parts << QStringLiteral("Meta");
  if (parts.isEmpty()) return {};
  return trailingPlus ? (parts.join(QLatin1Char('+')) + QLatin1Char('+')) : parts.join(QLatin1Char('+'));
}

bool isLetterQtKey(int key) noexcept {
  return key >= Qt::Key_A && key <= Qt::Key_Z;
}

int asciiPrintableToQtKey(char16_t ch) noexcept {
  if (ch >= u'a' && ch <= u'z') return Qt::Key_A + static_cast<int>(ch - u'a');
  if (ch >= u'A' && ch <= u'Z') return Qt::Key_A + static_cast<int>(ch - u'A');
  if (ch == u' ') return Qt::Key_Space;
  if (ch >= 0x21 && ch <= 0x7E) return static_cast<int>(ch);
  return Qt::Key_unknown;
}

}  // namespace

Qt::KeyboardModifiers KeyStroke::normalizeModifiers(Qt::KeyboardModifiers raw) noexcept {
  return raw & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);
}

bool KeyStroke::isValid() const noexcept {
  const auto mods = normalizeModifiers(modifiers);
  if (isModifierOnly) return mods != Qt::NoModifier;
  return key != 0 && key != Qt::Key_unknown;
}

bool KeyStroke::operator==(const KeyStroke& other) const noexcept {
  return isModifierOnly == other.isModifierOnly && key == other.key &&
         normalizeModifiers(modifiers) == normalizeModifiers(other.modifiers);
}

bool KeyStroke::operator<(const KeyStroke& other) const noexcept {
  if (isModifierOnly != other.isModifierOnly) return isModifierOnly > other.isModifierOnly;
  const uint32_t m1 = static_cast<uint32_t>(normalizeModifiers(modifiers).toInt());
  const uint32_t m2 = static_cast<uint32_t>(normalizeModifiers(other.modifiers).toInt());
  if (m1 != m2) return m1 < m2;
  return key < other.key;
}

KeyStroke KeyStroke::canonicalized(bool caseSensitive) const noexcept {
  KeyStroke out;
  out.isModifierOnly = isModifierOnly;
  out.modifiers = normalizeModifiers(modifiers);
  out.key = isModifierOnly ? static_cast<int>(Qt::Key_unknown) : key;
  if (!isModifierOnly && out.key == Qt::Key_Enter) out.key = Qt::Key_Return;
  if (!isModifierOnly && out.key == Qt::Key_Backtab) {
    out.key = Qt::Key_Tab;
    out.modifiers |= Qt::ShiftModifier;
  }
  if (!isModifierOnly && !caseSensitive && isLetterQtKey(out.key)) {
    // Fold unmodified `g` and Shift-only `G` (`Shift+G`) together when case-insensitive,
    // while keeping explicit Ctrl+Shift+B distinct from Ctrl+B.
    if (out.modifiers == Qt::ShiftModifier) {
      out.modifiers = Qt::NoModifier;
    }
  }
  return out;
}

bool KeyStroke::matches(const KeyStroke& other, bool caseSensitive) const noexcept {
  return canonicalized(caseSensitive) == other.canonicalized(caseSensitive);
}

QString KeyStroke::toPortableString() const {
  const auto mods = normalizeModifiers(modifiers);
  if (isModifierOnly) {
    return formatModifierPrefix(mods, false);
  }
  if (!isValid()) return {};

  const int normKey = (key == Qt::Key_Enter) ? static_cast<int>(Qt::Key_Return) : key;
  for (const auto& entry : kNamedKeys) {
    if (normKey == entry.qtKey) {
      return formatModifierPrefix(mods, true) + QString::fromLatin1(entry.canonical);
    }
  }
  if (normKey >= Qt::Key_F1 && normKey <= Qt::Key_F24) {
    return formatModifierPrefix(mods, true) + QStringLiteral("F%1").arg((normKey - Qt::Key_F1) + 1);
  }
  if (isLetterQtKey(normKey)) {
    const char upperCh = static_cast<char>('A' + (normKey - Qt::Key_A));
    const char lowerCh = static_cast<char>('a' + (normKey - Qt::Key_A));
    if (mods == Qt::NoModifier) {
      return QString(QLatin1Char(lowerCh));
    }
    return formatModifierPrefix(mods, true) + QString(QLatin1Char(upperCh));
  }
  if (normKey >= 0x21 && normKey <= 0x7E) {
    return formatModifierPrefix(mods, true) + QString(QChar(static_cast<char16_t>(normKey)));
  }
  return formatModifierPrefix(mods, true) + QStringLiteral("Key(%1)").arg(normKey);
}

QString KeyStroke::toDisplayString(bool caseSensitive) const {
  const auto mods = normalizeModifiers(modifiers);
  if (isModifierOnly) {
    return formatModifierPrefix(mods, false);
  }
  if (!isValid()) return {};

  const int normKey = (key == Qt::Key_Enter) ? static_cast<int>(Qt::Key_Return) : key;
  for (const auto& entry : kNamedKeys) {
    if (normKey == entry.qtKey) {
      return formatModifierPrefix(mods, true) + QString::fromLatin1(entry.display);
    }
  }
  if (normKey >= Qt::Key_F1 && normKey <= Qt::Key_F24) {
    return formatModifierPrefix(mods, true) + QStringLiteral("F%1").arg((normKey - Qt::Key_F1) + 1);
  }
  if (isLetterQtKey(normKey)) {
    const char upperCh = static_cast<char>('A' + (normKey - Qt::Key_A));
    const char lowerCh = static_cast<char>('a' + (normKey - Qt::Key_A));
    if (mods == Qt::NoModifier) {
      return QString(QLatin1Char(caseSensitive ? lowerCh : upperCh));
    }
    if (mods == Qt::ShiftModifier) {
      return caseSensitive ? (QStringLiteral("Shift+") + QChar::fromLatin1(upperCh))
                           : QString(QLatin1Char(upperCh));
    }
    return formatModifierPrefix(mods, true) + QString(QLatin1Char(upperCh));
  }
  if (normKey >= 0x21 && normKey <= 0x7E) {
    return formatModifierPrefix(mods, true) + QString(QChar(static_cast<char16_t>(normKey)));
  }
  return formatModifierPrefix(mods, true) + QStringLiteral("Key(%1)").arg(normKey);
}

KeyStroke KeyStroke::fromQtKeyEvent(const QKeyEvent* event, bool allowModifierOnly) {
  KeyStroke out;
  if (!event) return out;

  const int qtKey = event->key();
  Qt::KeyboardModifiers mods = normalizeModifiers(event->modifiers());
  if (isModifierQtKey(qtKey)) {
    if (!allowModifierOnly) return out;
    mods |= modifierFlagForQtKey(qtKey);
    if (mods == Qt::NoModifier) return out;
    out.key = Qt::Key_unknown;
    out.modifiers = mods;
    out.isModifierOnly = true;
    return out;
  }
  if (qtKey == 0 || qtKey == Qt::Key_unknown) return out;

  if (qtKey == Qt::Key_Backtab) {
    out.key = Qt::Key_Tab;
    out.modifiers = mods | Qt::ShiftModifier;
    return out;
  }
  if (qtKey == Qt::Key_Enter) {
    out.key = Qt::Key_Return;
    out.modifiers = mods;
    return out;
  }
  if (isLetterQtKey(qtKey)) {
    out.key = qtKey;
    out.modifiers = mods;
    return out;
  }

  // For shifted non-letter printable symbols without Ctrl/Alt/Meta (e.g., `?`, `:`, `+`),
  // prefer the resolved printable character and drop redundant ShiftModifier.
  const QString txt = event->text();
  if ((mods & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) == Qt::NoModifier &&
      txt.size() == 1 && txt.at(0).isPrint() && !txt.at(0).isLetter()) {
    const int chKey = asciiPrintableToQtKey(txt.at(0).unicode());
    if (chKey != Qt::Key_unknown) {
      out.key = chKey;
      out.modifiers = Qt::NoModifier;
      return out;
    }
  }

  out.key = qtKey;
  out.modifiers = mods;
  return out;
}

KeyStroke KeyStroke::fromPortableString(const QString& text, bool* ok) {
  if (ok) *ok = false;
  QString tok = text.trimmed();
  if (tok.isEmpty()) return {};
  if (tok.startsWith(QLatin1Char('<')) && tok.endsWith(QLatin1Char('>')) && tok.size() > 2) {
    tok = tok.mid(1, tok.size() - 2).trimmed();
  }

  // Handle literal `+` key or trailing `+` (e.g. `Ctrl++`).
  Qt::KeyboardModifiers mods = Qt::NoModifier;
  bool seenExplicitMod = false;

  // Support Emacs shorthand like `C-x`, `M-x`, `C-S-a`.
  while (tok.size() >= 3 && tok.at(1) == QLatin1Char('-')) {
    const QChar m = tok.at(0).toUpper();
    if (m == QLatin1Char('C')) mods |= Qt::ControlModifier;
    else if (m == QLatin1Char('A')) mods |= Qt::AltModifier;
    else if (m == QLatin1Char('M')) mods |= Qt::AltModifier;  // Emacs M- maps to Alt on Linux/X11/Wayland.
    else if (m == QLatin1Char('S')) mods |= Qt::ShiftModifier;
    else break;
    seenExplicitMod = true;
    tok = tok.mid(2);
  }

  if (tok == QLatin1String("+")) {
    KeyStroke ks{static_cast<int>(Qt::Key_Plus), mods, false};
    if (ok) *ok = true;
    return ks;
  }

  // Split on `+` while preserving a trailing literal `+` (e.g. `Ctrl++`).
  QStringList parts;
  int start = 0;
  for (int i = 0; i < tok.size(); ++i) {
    if (tok.at(i) == QLatin1Char('+')) {
      if (i > start) {
        parts.append(tok.mid(start, i - start).trimmed());
      } else if (i == tok.size() - 1) {
        parts.append(QStringLiteral("+"));
      }
      start = i + 1;
    }
  }
  if (start < tok.size()) {
    parts.append(tok.mid(start).trimmed());
  }
  if (parts.isEmpty()) return {};

  int idx = 0;
  while (idx < parts.size()) {
    Qt::KeyboardModifiers parsedMod = Qt::NoModifier;
    if (parseModifierToken(parts[idx].toUpper(), &parsedMod)) {
      mods |= parsedMod;
      seenExplicitMod = true;
      ++idx;
      continue;
    }
    break;
  }

  // Pure modifier-only stroke (e.g., `Ctrl+Alt` or `Ctrl+Shift`).
  if (idx == parts.size()) {
    if (!seenExplicitMod || mods == Qt::NoModifier) return {};
    KeyStroke ks{static_cast<int>(Qt::Key_unknown), mods, true};
    if (ok) *ok = true;
    return ks;
  }

  // Must have exactly one trailing non-modifier key token.
  if (idx + 1 != parts.size()) return {};
  const QString keyTok = parts[idx];

  int specialKey = Qt::Key_unknown;
  if (parseSpecialKeyName(keyTok.toUpper(), &specialKey)) {
    KeyStroke ks{specialKey, mods, false};
    if (ok) *ok = true;
    return ks;
  }

  if (keyTok.startsWith(QStringLiteral("Key("), Qt::CaseInsensitive) && keyTok.endsWith(QLatin1Char(')'))) {
    bool numOk = false;
    const int code = keyTok.mid(4, keyTok.size() - 5).toInt(&numOk);
    if (numOk && code > 0) {
      KeyStroke ks{code, mods, false};
      if (ok) *ok = true;
      return ks;
    }
    return {};
  }

  if (keyTok.size() == 1) {
    const char16_t ch = keyTok.at(0).unicode();
    if (QChar::isLetter(ch)) {
      const int qtKey = Qt::Key_A + static_cast<int>(QChar::toUpper(ch) - u'A');
      if (mods == Qt::NoModifier && QChar::isUpper(ch)) {
        mods |= Qt::ShiftModifier;
      }
      KeyStroke ks{qtKey, mods, false};
      if (ok) *ok = true;
      return ks;
    }
    const int qtKey = asciiPrintableToQtKey(ch);
    if (qtKey != Qt::Key_unknown) {
      if ((mods & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) == Qt::NoModifier) {
        mods = Qt::NoModifier;
      }
      KeyStroke ks{qtKey, mods, false};
      if (ok) *ok = true;
      return ks;
    }
  }
  return {};
}

KeySequence parseKeySequence(const QString& notation, const KeySequence& leaderFallback, bool* ok) {
  if (ok) *ok = false;
  const QString trimmed = notation.trimmed();
  if (trimmed.isEmpty()) return {};

  const KeySequence effLeader =
      leaderFallback.empty() ? KeySequence{KeyStroke{Qt::Key_Space, Qt::NoModifier, false}} : leaderFallback;

  QStringList tokens;
  if (trimmed.contains(QStringLiteral("->"))) {
    const QStringList raw = trimmed.split(QStringLiteral("->"), Qt::SkipEmptyParts);
    for (const QString& seg : raw) {
      const QString s = seg.trimmed();
      if (!s.isEmpty()) tokens.append(s);
    }
  } else if (trimmed.contains(QStringLiteral(", "))) {
    const QStringList raw = trimmed.split(QStringLiteral(", "), Qt::SkipEmptyParts);
    for (const QString& seg : raw) {
      const QString s = seg.trimmed();
      if (!s.isEmpty()) tokens.append(s);
    }
  } else {
    // Whitespace / `<...>` tokenization compatible with `<leader> d b` and `<leader>db`.
    int i = 0;
    const int n = static_cast<int>(trimmed.size());
    while (i < n) {
      while (i < n && trimmed.at(i).isSpace()) ++i;
      if (i >= n) break;
      if (trimmed.at(i) == QLatin1Char('<')) {
        const int closeIdx = trimmed.indexOf(QLatin1Char('>'), i + 1);
        if (closeIdx > i + 1) {
          tokens.append(trimmed.mid(i, closeIdx - i + 1));
          i = closeIdx + 1;
          continue;
        }
      }
      int end = i;
      while (end < n && !trimmed.at(end).isSpace() && trimmed.at(end) != QLatin1Char('<')) ++end;
      QString rawTok = trimmed.mid(i, end - i);
      if (rawTok.endsWith(QLatin1Char(',')) && rawTok.size() > 1) rawTok.chop(1);
      if (!rawTok.isEmpty()) tokens.append(rawTok);
      i = end;
    }
  }

  KeySequence seq;
  for (const QString& tok : tokens) {
    QString stripped = tok.trimmed();
    if (stripped.startsWith(QLatin1Char('<')) && stripped.endsWith(QLatin1Char('>')) && stripped.size() > 2) {
      stripped = stripped.mid(1, stripped.size() - 2).trimmed();
    }
    if (stripped.compare(QStringLiteral("leader"), Qt::CaseInsensitive) == 0) {
      seq.insert(seq.end(), effLeader.begin(), effLeader.end());
      continue;
    }
    bool tokOk = false;
    const KeyStroke ks = KeyStroke::fromPortableString(tok, &tokOk);
    if (tokOk && ks.isValid()) {
      seq.push_back(ks);
      continue;
    }
    // Fallback for compact multi-char Vim chords like `<leader>db` (only when purely alphanumeric).
    bool allSplitOk = !stripped.isEmpty();
    KeySequence splitSeq;
    for (int c = 0; c < stripped.size(); ++c) {
      bool chOk = false;
      const KeyStroke cks = KeyStroke::fromPortableString(stripped.mid(c, 1), &chOk);
      if (!chOk || !cks.isValid()) {
        allSplitOk = false;
        break;
      }
      splitSeq.push_back(cks);
    }
    if (!allSplitOk) return {};
    seq.insert(seq.end(), splitSeq.begin(), splitSeq.end());
  }

  if (seq.empty()) return {};
  if (ok) *ok = true;
  return seq;
}

KeySequence keySequenceFromQKeySequence(const QKeySequence& qtSeq) {
  KeySequence out;
  const int n = qtSeq.count();
  out.reserve(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i) {
    const QKeyCombination combo = qtSeq[i];
    const int k = static_cast<int>(combo.key());
    const Qt::KeyboardModifiers m = KeyStroke::normalizeModifiers(combo.keyboardModifiers());
    if (k == 0 || k == Qt::Key_unknown) continue;
    out.push_back(KeyStroke{k, m, false});
  }
  return out;
}

QString formatKeySequencePortable(const KeySequence& seq, const QString& separator) {
  QStringList parts;
  parts.reserve(static_cast<qsizetype>(seq.size()));
  for (const auto& ks : seq) parts.append(ks.toPortableString());
  return parts.join(separator);
}

QString formatKeySequenceDisplay(const KeySequence& seq, bool caseSensitive, const QString& separator) {
  QStringList parts;
  parts.reserve(static_cast<qsizetype>(seq.size()));
  for (const auto& ks : seq) parts.append(ks.toDisplayString(caseSensitive));
  return parts.join(separator);
}

bool keySequencesEqual(const KeySequence& a, const KeySequence& b, bool caseSensitive) noexcept {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (!a[i].matches(b[i], caseSensitive)) return false;
  }
  return true;
}

bool keySequenceStartsWith(const KeySequence& full,
                           const KeySequence& prefix,
                           bool caseSensitive) noexcept {
  if (prefix.empty() || prefix.size() > full.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    if (!full[i].matches(prefix[i], caseSensitive)) return false;
  }
  return true;
}

}  // namespace gridlock::core::keybindings
