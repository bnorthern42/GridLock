#pragma once

#include "core/editor/BufferEngine.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::services::editor {

/**
 * @struct RankVarSample
 * @brief Evaluated expression/variable value for a single MPI rank at a stopped frame.
 */
struct RankVarSample {
  int rank = 0;
  std::string var_name;
  std::string value;
};

/**
 * @class InlineRankLensService
 * @brief Formats and attaches live multi-rank variable summaries as `AnchorStore`
 *        end-of-line virtual text without mutating `PieceTable` bytes.
 */
class InlineRankLensService {
 public:
  static constexpr uint64_t kRankLensAnchorTag = 0x52414E4B4C454E53ULL;  // "RANKLENS"

  [[nodiscard]] bool isEnabled() const noexcept { return m_enabled; }
  void setEnabled(bool enabled) noexcept { m_enabled = enabled; }

  /**
   * @brief Extracts candidate local variable identifiers from a C/C++/Fortran source line,
   *        skipping keywords and literals.
   */
  [[nodiscard]] static std::vector<std::string> extractLocalIdentifiers(
      std::string_view line_text,
      size_t max_vars = 4);

  /**
   * @brief Formats a concise multi-rank inline lens string:
   *        - Identical across ranks -> `// all: iter=14, norm=3.2e-9`
   *        - Divergent across ranks -> `// r0: iter=14, norm=3.2e-9 | r3: iter=14, norm=3.4e-9`
   */
  [[nodiscard]] static std::string formatMultiRankSummary(
      const std::vector<RankVarSample>& samples);

  /**
   * @brief Replaces any previous rank-lens virtual text on `buffer` with the formatted
   *        multi-rank summary anchored to `zero_based_line`.
   */
  void applyLensesForStop(core::editor::BufferEngine& buffer,
                          size_t zero_based_line,
                          const std::vector<RankVarSample>& samples,
                          std::string_view hl_color = "#7aa2f7") const;

  /** @brief Clears all rank-lens virtual text anchors from `buffer`. */
  static void clearLenses(core::editor::BufferEngine& buffer);

 private:
  bool m_enabled = true;
};

}  // namespace gridlock::services::editor
