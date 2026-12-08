/**
 * @file VimRegisterBank.cpp
 * @brief Session-wide Vim yank/delete register and macro storage (`""`, `"0`, `"a`–`"z`, `"A`–`"Z`, `"+`, `"*`).
 */

#include "VimRegisterBank.hpp"

#include <QClipboard>
#include <QGuiApplication>
#include <QString>

#include <cctype>

namespace gridlock::ui::editor {

VimRegisterBank& VimRegisterBank::instance() {
  static VimRegisterBank s_bank;
  return s_bank;
}

void VimRegisterBank::clear() {
  m_unnamed = {};
  m_yankZero = {};
  m_named.clear();
  m_macros.clear();
  m_lastClipboardLinewise = false;
  m_lastClipboardShadow.clear();
}

void VimRegisterBank::store(char explicit_reg, std::string_view text, VimRegisterShape shape, VimRegisterOp op) {
  if (explicit_reg == '_') return;

  const bool linewise = (shape == VimRegisterShape::Linewise);
  const bool is_yank = (op == VimRegisterOp::Yank);
  const VimRegisterValue val{std::string(text), linewise};

  if (explicit_reg == '\0' || explicit_reg == '"') {
    m_unnamed = val;
    if (is_yank) m_yankZero = val;
    return;
  }

  if (explicit_reg == '0') {
    m_yankZero = val;
    m_unnamed = val;
    return;
  }

  if (explicit_reg >= 'a' && explicit_reg <= 'z') {
    m_named[explicit_reg] = val;
    m_unnamed = val;
    return;
  }

  if (explicit_reg >= 'A' && explicit_reg <= 'Z') {
    const char lower = static_cast<char>(std::tolower(static_cast<unsigned char>(explicit_reg)));
    auto& dst = m_named[lower];
    dst.text.append(val.text);
    dst.linewise = dst.linewise || linewise;
    m_unnamed = dst;
    return;
  }

  if (explicit_reg == '+' || explicit_reg == '*') {
    m_unnamed = val;
    m_lastClipboardLinewise = linewise;
    m_lastClipboardShadow = val.text;
    if (QClipboard* cb = QGuiApplication::clipboard()) {
      const QClipboard::Mode mode = (explicit_reg == '*' && cb->supportsSelection())
                                        ? QClipboard::Selection
                                        : QClipboard::Clipboard;
      cb->setText(QString::fromUtf8(val.text.data(), static_cast<qsizetype>(val.text.size())), mode);
      if (mode == QClipboard::Selection) {
        cb->setText(QString::fromUtf8(val.text.data(), static_cast<qsizetype>(val.text.size())),
                    QClipboard::Clipboard);
      }
    }
  }
}

VimRegisterValue VimRegisterBank::load(char reg_name) const {
  if (reg_name == '\0' || reg_name == '"') return m_unnamed;
  if (reg_name == '_') return {};
  if (reg_name == '0') return m_yankZero;
  if ((reg_name >= 'a' && reg_name <= 'z') || (reg_name >= 'A' && reg_name <= 'Z')) {
    const char lower = static_cast<char>(std::tolower(static_cast<unsigned char>(reg_name)));
    const auto it = m_named.find(lower);
    return (it != m_named.end()) ? it->second : VimRegisterValue{};
  }
  if (reg_name == '+' || reg_name == '*') {
    if (QClipboard* cb = QGuiApplication::clipboard()) {
      const QClipboard::Mode mode = (reg_name == '*' && cb->supportsSelection())
                                        ? QClipboard::Selection
                                        : QClipboard::Clipboard;
      QString qtxt = cb->text(mode);
      if (qtxt.isEmpty() && mode == QClipboard::Selection) {
        qtxt = cb->text(QClipboard::Clipboard);
      }
      std::string utf8 = qtxt.toStdString();
      const bool lw = (utf8 == m_lastClipboardShadow)
                          ? m_lastClipboardLinewise
                          : (!utf8.empty() && utf8.back() == '\n');
      return VimRegisterValue{std::move(utf8), lw};
    }
    return {m_lastClipboardShadow, m_lastClipboardLinewise};
  }
  return {};
}

void VimRegisterBank::store_macro(char reg_name, const std::vector<VimRecordedKey>& keys) {
  if (reg_name == '\0' || reg_name == '_') return;
  const bool append = (reg_name >= 'A' && reg_name <= 'Z');
  const char norm = static_cast<char>(std::tolower(static_cast<unsigned char>(reg_name)));
  auto& vec = m_macros[norm];
  if (!append) vec.clear();
  vec.insert(vec.end(), keys.begin(), keys.end());

  std::string repr;
  for (const auto& k : vec) {
    repr.append(k.text.empty() ? "<Key>" : k.text);
  }
  m_named[norm] = VimRegisterValue{std::move(repr), false};
}

std::vector<VimRecordedKey> VimRegisterBank::load_macro(char reg_name) const {
  if (reg_name == '\0' || reg_name == '_') return {};
  const char norm = static_cast<char>(std::tolower(static_cast<unsigned char>(reg_name)));
  const auto it = m_macros.find(norm);
  return (it != m_macros.end()) ? it->second : std::vector<VimRecordedKey>{};
}

}  // namespace gridlock::ui::editor
