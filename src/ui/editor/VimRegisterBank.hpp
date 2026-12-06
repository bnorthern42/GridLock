/**
 * @file VimRegisterBank.hpp
 * @brief Session-wide Vim yank/delete register storage (`""`, `"0`, `"a`–`"z`, `"A`–`"Z`, `"+`, `"*`).
 */

#pragma once

#include <string>
#include <string_view>
#include <unordered_map>

namespace gridlock::ui::editor {

/** @brief Stored UTF-8 payload and characterwise vs. linewise disposition for a Vim register. */
struct VimRegisterValue {
  std::string text;
  bool linewise = false;
};

/**
 * @class VimRegisterBank
 * @brief Manages unnamed (`""`), yank (`"0`), named (`"a`–`"z` / `"A`–`"Z` append),
 *        black-hole (`"_`), and system clipboard (`"+` / `"*`) registers.
 */
class VimRegisterBank {
 public:
  static VimRegisterBank& instance();

  void clear();

  /**
   * @brief Records yanked or deleted text according to Vim register rules.
   * @param explicit_reg `'\0'` or `'"'` when no `"<reg>` prefix was typed; otherwise `'0'`, `'a'..'z'`, `'A'..'Z'`, `'+'`, `'*'`, `'_'`.
   * @param text UTF-8 slice captured from the buffer.
   * @param linewise True for linewise operations (`dd`, `yy`, `Y`, `cc`, `V`), false for characterwise.
   * @param is_yank True for `y` / `yy` / `Y` (populates `"0` when unnamed), false for deletes/changes.
   */
  void store(char explicit_reg, std::string_view text, bool linewise, bool is_yank);

  /** @brief Reads the value of `reg_name` (`'\0'` or `'"'` reads unnamed `""`). */
  [[nodiscard]] VimRegisterValue load(char reg_name = '\0') const;

 private:
  VimRegisterValue m_unnamed{};
  VimRegisterValue m_yankZero{};
  std::unordered_map<char, VimRegisterValue> m_named;
  bool m_lastClipboardLinewise = false;
  std::string m_lastClipboardShadow;
};

}  // namespace gridlock::ui::editor
