/**
 * @file TreeSitterService.hpp
 * @brief Asynchronous background syntax highlighting service consuming `PieceTable::Snapshot`
 *        revisions and pushing `QTextLayout::FormatRange` spans into `TextLayoutCache`.
 */

#pragma once

#include "core/editor/AstOutline.hpp"
#include "core/editor/BufferEngine.hpp"
#include "core/editor/PieceTable.hpp"
#include "core/editor/StickyScopeResolver.hpp"
#include "ui/editor/EditorViewport.hpp"

#include <QColor>
#include <QObject>
#include <QPointer>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace gridlock::services::editor {

using core::editor::AstByteRange;
using core::editor::AstSymbol;
using core::editor::AstSymbolKind;
using core::editor::StickyScopeHeader;
using core::editor::StickyScopeKind;
using core::editor::StickyScopeRange;
using core::editor::StickyScopeResolver;

/** @brief Supported source languages for incremental syntax highlighting. */
enum class EditorLanguage : uint8_t {
  PlainText = 0,
  C = 1,
  Cpp = 2,
  Fortran = 3,
  Lua = 4,
  Assembly = 5,
  Markdown = 6,
};

/** @brief Semantic/lexical highlight token categories. */
enum class TokenKind : uint8_t {
  Keyword = 0,
  Type = 1,
  Function = 2,
  String = 3,
  Number = 4,
  Comment = 5,
  Preprocessor = 6,
  Register = 7,
  Operator = 8,
};

/** @brief Optional typographic emphasis flags on a `HighlightSpan`. */
namespace HighlightStyle {
inline constexpr uint8_t None = 0u;
inline constexpr uint8_t Bold = 1u << 0;
inline constexpr uint8_t Italic = 1u << 1;
inline constexpr uint8_t Underline = 1u << 2;
inline constexpr uint8_t StrikeOut = 1u << 3;
}  // namespace HighlightStyle

/** @brief UTF-8 byte span `[byte_start, byte_start + byte_len)` within a single line. */
struct HighlightSpan {
  size_t byte_start = 0;
  size_t byte_len = 0;
  TokenKind kind = TokenKind::Keyword;
  uint8_t style_flags = HighlightStyle::None;

  constexpr bool operator==(const HighlightSpan&) const noexcept = default;
};

/** @brief Computed highlight batch for a snapshot `revision` across `[first_line, last_line]`. */
struct HighlightBatch {
  uint64_t revision = 0;
  uint64_t request_seq = 0;
  EditorLanguage language = EditorLanguage::PlainText;
  size_t first_line = 0;
  size_t last_line = 0;
  std::vector<std::vector<HighlightSpan>> line_spans;
};

/** @brief Color palette mapping each `TokenKind` to its foreground color. */
struct SyntaxPalette {
  QColor keyword = {0xC6, 0x78, 0xDD};
  QColor type = {0xE5, 0xC0, 0x7B};
  QColor function = {0x61, 0xAF, 0xEF};
  QColor string_lit = {0x98, 0xC3, 0x79};
  QColor number = {0xD1, 0x9A, 0x66};
  QColor comment = {0x5C, 0x63, 0x70};
  QColor preprocessor = {0x56, 0xB6, 0xC2};
  QColor reg = {0xE0, 0x6C, 0x75};
  QColor op = {0xAB, 0xB2, 0xBF};
};

/**
 * @class TreeSitterService
 * @brief Coalesces rapid `BufferEngine` edits onto a background `std::jthread` and delivers
 *        per-line `QTextLayout::FormatRange` spans back onto the Qt UI thread.
 */
class TreeSitterService : public QObject {
  Q_OBJECT

 public:
  explicit TreeSitterService(QObject* parent = nullptr);
  ~TreeSitterService() override;

  /** @brief Infers `EditorLanguage` from file path extension (`.cpp`, `.f90`, `.lua`, `.s`, `.md`, etc.). */
  [[nodiscard]] static EditorLanguage detect_from_filename(std::string_view path) noexcept;

  /** @brief Returns a human-readable display name for `lang` (e.g., `"C++"`, `"Markdown"`). */
  [[nodiscard]] static std::string_view language_display_name(EditorLanguage lang) noexcept;

  /** @brief Extracts document symbols (functions, methods, classes, structs, namespaces) with 0-based lines & UTF-8 byte spans. */
  [[nodiscard]] static std::vector<AstSymbol> extractSymbols(
      const core::editor::PieceTable& table,
      EditorLanguage language = EditorLanguage::Cpp) {
    (void)language;
    return core::editor::extract_ast_symbols(table);
  }

  /** @brief Returns strictly monotonically expanding enclosing AST byte ranges for `byte_offset`. */
  [[nodiscard]] static std::vector<AstByteRange> ancestorsAtByteOffset(
      const core::editor::PieceTable& table,
      size_t byte_offset,
      EditorLanguage language = EditorLanguage::Cpp) {
    (void)language;
    return core::editor::ast_ancestors_at_byte_offset(table, byte_offset);
  }

  /** @brief Extracts enclosing scope ranges (`namespace`, `class`, `struct`, `function`, `for`, `while`). */
  [[nodiscard]] static std::vector<StickyScopeRange> extractScopes(
      const core::editor::PieceTable& table,
      EditorLanguage language = EditorLanguage::Cpp) {
    (void)language;
    return core::editor::StickyScopeResolver::extract_scopes(table);
  }

  /** @brief Extracts AST, preprocessor (`#if`/`#endif`, `#region`), and multi-line comment fold spans. */
  [[nodiscard]] static std::vector<core::editor::FoldSpan> extractFoldSpans(
      const core::editor::PieceTable& table,
      EditorLanguage language = EditorLanguage::Cpp) {
    core::editor::FoldSourceLanguage fl = core::editor::FoldSourceLanguage::PlainText;
    if (language == EditorLanguage::C || language == EditorLanguage::Cpp) {
      fl = core::editor::FoldSourceLanguage::Cpp;
    } else if (language == EditorLanguage::Fortran) {
      fl = core::editor::FoldSourceLanguage::Fortran;
    }
    return core::editor::FoldRangeEngine::extract(table, fl);
  }

  /** @brief Convenience overload extracting fold spans from the currently attached `BufferEngine`. */
  [[nodiscard]] std::vector<core::editor::FoldSpan> extractFoldSpans() const {
    return m_buffer ? extractFoldSpans(m_buffer->piece_table(), m_language)
                    : std::vector<core::editor::FoldSpan>{};
  }

  /** @brief Convenience overload extracting symbols from the currently attached `BufferEngine`. */
  [[nodiscard]] std::vector<AstSymbol> extractSymbols() const {
    return m_buffer ? extractSymbols(m_buffer->piece_table(), m_language)
                    : std::vector<AstSymbol>{};
  }

  /** @brief Convenience overload returning enclosing AST byte ranges in the currently attached `BufferEngine`. */
  [[nodiscard]] std::vector<AstByteRange> ancestorsAtByteOffset(size_t byte_offset) const {
    return m_buffer ? ancestorsAtByteOffset(m_buffer->piece_table(), byte_offset, m_language)
                    : std::vector<AstByteRange>{};
  }

  /** @brief Attaches the service to `buffer` and `viewport` and schedules an initial highlight pass. */
  void attach(core::editor::BufferEngine* buffer, ui::editor::EditorViewport* viewport);
  void detach();

  /** @brief Sets the active language and triggers an asynchronous re-highlight. */
  void set_language(EditorLanguage language);
  [[nodiscard]] EditorLanguage language() const noexcept { return m_language; }

  /** @brief Updates syntax colors and triggers a re-highlight. */
  void set_syntax_palette(const SyntaxPalette& palette);
  [[nodiscard]] const SyntaxPalette& syntax_palette() const noexcept { return m_palette; }

  /** @brief Schedules an asynchronous re-highlight of the attached buffer even if language is unchanged. */
  void rehighlight();

  /** @brief Default byte threshold (2 MB) above which viewport-windowed lexical highlighting is used. */
  static constexpr size_t kDefaultLargeFileThresholdBytes = 2 * 1024 * 1024;

  /** @brief Configures the large-file byte threshold for viewport-windowed highlighting. */
  void set_large_file_threshold(size_t bytes);
  [[nodiscard]] size_t large_file_threshold() const noexcept { return m_largeFileThreshold; }

  /** @brief Returns true when the attached buffer exceeds `large_file_threshold()`. */
  [[nodiscard]] bool is_large_file_mode() const noexcept {
    return m_largeFileMode.load(std::memory_order_acquire);
  }

  /** @brief Pauses/resumes worker dequeuing so tests can deterministically batch rapid revisions. */
  void set_worker_paused(bool paused);

  /** @brief Returns the latest document revision applied on the UI thread (`UINT64_MAX` if none yet). */
  [[nodiscard]] uint64_t last_applied_revision() const noexcept { return m_lastAppliedRevision.load(); }

  /** @brief Returns the total number of background highlight passes executed on the worker thread. */
  [[nodiscard]] size_t completed_parse_count() const noexcept { return m_completedParseCount.load(); }

  /** @brief Returns the most recently applied `HighlightSpan`s for `line` (for inspection/tests). */
  [[nodiscard]] std::vector<HighlightSpan> spans_for_line(size_t line) const;

 signals:
  void highlightBatchApplied(uint64_t revision, size_t first_line, size_t last_line);

 private:
  struct ParseJob {
    uint64_t revision = 0;
    uint64_t request_seq = 0;
    EditorLanguage language = EditorLanguage::PlainText;
    core::editor::PieceTable::Snapshot snapshot;
    bool windowed = false;
    size_t first_line = 0;
    size_t last_line = 0;
  };

  void enqueue_snapshot();
  void worker_loop(std::stop_token stop_token);
  void apply_batch_on_ui_thread(HighlightBatch batch);

  core::editor::BufferEngine* m_buffer = nullptr;
  core::editor::BufferEngine::ChangeListenerId m_listenerId = 0;
  QPointer<ui::editor::EditorViewport> m_viewport;
  QMetaObject::Connection m_scrollConn;
  EditorLanguage m_language = EditorLanguage::PlainText;
  SyntaxPalette m_palette;
  size_t m_largeFileThreshold = kDefaultLargeFileThresholdBytes;
  std::atomic<bool> m_largeFileMode{false};

  std::mutex m_mutex;
  std::condition_variable_any m_cv;
  std::optional<ParseJob> m_pendingJob = std::nullopt;
  bool m_workerPaused = false;
  std::atomic<uint64_t> m_latestRequestSeq{0};
  std::atomic<uint64_t> m_latestRequestedRevision{0};
  std::atomic<uint64_t> m_lastAppliedRevision{UINT64_MAX};
  std::atomic<size_t> m_completedParseCount{0};
  std::vector<std::vector<HighlightSpan>> m_appliedLineSpans;
  std::unordered_map<size_t, std::vector<HighlightSpan>> m_sparseLineSpans;
  std::jthread m_worker;
};

}  // namespace gridlock::services::editor
