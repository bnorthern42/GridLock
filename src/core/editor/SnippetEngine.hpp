/**
 * @file SnippetEngine.hpp
 * @brief TextMate/LSP snippet parser (`$1`, `${1:default}`, `${2|a,b|}`, `$0`, `\$`),
 *        indentation alignment, and active tab-stop `SnippetSession` with mirrored placeholders.
 */

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "BufferEngine.hpp"

namespace gridlock::core::editor {

struct SnippetSpan {
  size_t start = 0;  ///< Byte offset relative to snippet insertion point (or absolute in session).
  size_t end = 0;
};

struct SnippetTabStop {
  int index = 0;  ///< 1..N for active stops, 0 for final cursor exit.
  std::vector<SnippetSpan> spans;
  std::vector<std::string> choices;
};

struct ParsedSnippet {
  std::string expandedText;
  std::vector<SnippetTabStop> tabStops;  ///< Ordered 1, 2, ..., N, 0.
};

class SnippetEngine {
 public:
  /// @brief Parses a TextMate/LSP snippet body and aligns continuation lines to `baseIndent`.
  [[nodiscard]] static ParsedSnippet parse(std::string_view snippetBody,
                                           std::string_view baseIndent = {});
};

/**
 * @class SnippetSession
 * @brief Tracks an active snippet expansion inside a `BufferEngine` with `Tab`/`Shift+Tab`
 *        navigation and live mirrored placeholder synchronization.
 */
class SnippetSession {
 public:
  SnippetSession() = default;

  /// @brief Expands `snippetBody` replacing `[replaceStartByte, replaceEndByte)` in `engine`
  ///        within one atomic undo group and selects the first tab-stop.
  bool start(BufferEngine& engine,
             size_t replaceStartByte,
             size_t replaceEndByte,
             std::string_view snippetBody,
             std::string_view baseIndent = {});

  [[nodiscard]] bool isActive() const noexcept { return m_active; }
  [[nodiscard]] int activeTabStopIndex() const noexcept;
  [[nodiscard]] size_t sessionStartByte() const noexcept { return m_sessionStartByte; }
  [[nodiscard]] size_t sessionEndByte() const noexcept { return m_sessionEndByte; }
  [[nodiscard]] std::vector<SnippetSpan> activeHighlightSpans() const;

  /// @brief Replaces the active primary placeholder text and mirrors the edit to all sibling spans.
  bool editActivePlaceholder(BufferEngine& engine, std::string_view newText);

  /// @brief Updates tracked UTF-8 byte spans for a single half-open buffer edit `[startByte, oldEndByte) -> [startByte, newEndByte)`.
  void applyBufferEdit(size_t startByte, size_t oldEndByte, size_t newEndByte) noexcept;

  /// @brief Updates tracked UTF-8 byte spans from a `BufferChangeEvent` emitted by `BufferEngine`.
  void applyBufferChange(const BufferChangeEvent& ev) noexcept;

  /// @brief Advances to the next tab-stop (`Tab`). Ends session upon reaching `$0`.
  bool advanceTabStop(BufferEngine& engine);

  /// @brief Steps back to the previous tab-stop (`Shift+Tab`).
  bool previousTabStop(BufferEngine& engine);

  /// @brief Cancels the active session (`Escape` or click outside snippet bounds).
  void cancel() noexcept { m_active = false; }

  /// @brief Cancels the session if `byteOffset` lies outside `[sessionStartByte, sessionEndByte]`.
  void cancelIfOutside(size_t byteOffset) noexcept;

 private:
  void selectCurrentTabStop(BufferEngine& engine);
  void shiftSpansAfter(size_t editEndByte, ptrdiff_t delta);

  bool m_active = false;
  bool m_applyingInternalEdit = false;
  size_t m_sessionStartByte = 0;
  size_t m_sessionEndByte = 0;
  size_t m_currentStopPos = 0;
  std::vector<SnippetTabStop> m_stops;  ///< Absolute byte offsets in `BufferEngine`.
};

}  // namespace gridlock::core::editor
