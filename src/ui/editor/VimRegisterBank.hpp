/**
 * @file VimRegisterBank.hpp
 * @brief Session-wide Vim yank/delete register and macro storage (`""`, `"0`, `"a`–`"z`, `"A`–`"Z`, `"+`, `"*`).
 */

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gridlock::ui::editor {

/** @brief Stored UTF-8 payload and characterwise vs. linewise disposition for a Vim register. */
struct VimRegisterValue {
  std::string text;
  bool linewise = false;
};

/** @brief Recorded keystroke event for Vim `.` dot-repeat and `q`/`@` macros. */
struct VimRecordedKey {
  int key = 0;
  int modifiers = 0;
  std::string text;
};

/** @brief Characterwise vs. linewise register storage shape. */
enum class VimRegisterShape : uint8_t {
  Characterwise = 0,
  Linewise = 1,
};

/** @brief Whether a register write originated from a yank (`"0` updated) or a delete/change. */
enum class VimRegisterOp : uint8_t {
  Delete = 0,
  Yank = 1,
};

/**
 * @class VimRegisterBank
 * @brief Manages unnamed (`""`), yank (`"0`), named (`"a`–`"z` / `"A`–`"Z` append),
 *        black-hole (`"_`), system clipboard (`"+` / `"*`), and `q`/`@` macro registers.
 */
class VimRegisterBank {
 public:
  static VimRegisterBank& instance();

  void clear();

  /** @brief Records yanked or deleted text according to Vim register rules. */
  void store(char explicit_reg, std::string_view text, VimRegisterShape shape, VimRegisterOp op);

  /** @brief Reads the value of `reg_name` (`'\0'` or `'"'` reads unnamed `""`). */
  [[nodiscard]] VimRegisterValue load(char reg_name = '\0') const;

  /** @brief Stores (or appends for uppercase `'A'..'Z'`) recorded macro keystrokes into `reg_name`. */
  void store_macro(char reg_name, const std::vector<VimRecordedKey>& keys);

  /** @brief Retrieves recorded macro keystrokes for `reg_name`. */
  [[nodiscard]] std::vector<VimRecordedKey> load_macro(char reg_name) const;

 private:
  VimRegisterValue m_unnamed = {};
  VimRegisterValue m_yankZero = {};
  std::unordered_map<char, VimRegisterValue> m_named;
  std::unordered_map<char, std::vector<VimRecordedKey>> m_macros;
  bool m_lastClipboardLinewise = false;
  std::string m_lastClipboardShadow;
};

}  // namespace gridlock::ui::editor
