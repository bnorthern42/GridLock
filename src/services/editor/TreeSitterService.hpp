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
#include "core/managers/TreeSitterConfig.hpp"
#include "services/editor/LanguageAstOutlineProvider.hpp"
#include "ui/editor/EditorViewport.hpp"

#include <QColor>
#include <QObject>
#include <QPointer>

#include <algorithm>
#include <atomic>
#include <cmath>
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
  Odin = 7,
  Zig = 8,
  Rust = 9,
  Toml = 10,
  Yaml = 11,
  Csv = 12,
  Nasm = 13,
  ShellPosix = 14,
  Fish = 15,
  Csh = 16,
  Makefile = 17,
  Cuda = 18,
  Hip = 19,
  Org = 20,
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

/** @brief Active syntax-highlighting backend reported honestly by `TreeSitterService`. */
enum class TreeSitterBackend : uint8_t {
  BuiltInLexer = 0,
  TreeSitter = 1,
  Plain = 2,
};

/** @brief Computed highlight batch for a snapshot `revision` across `[first_line, last_line]`. */
struct HighlightBatch {
  uint64_t revision = 0;
  uint64_t request_seq = 0;
  EditorLanguage language = EditorLanguage::PlainText;
  core::TreeSitterHighlightMode highlight_mode = core::TreeSitterHighlightMode::LexicalFallback;
  TreeSitterBackend backend = TreeSitterBackend::BuiltInLexer;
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
  QColor comment = {0x8B, 0x94, 0x9E};
  QColor preprocessor = {0x56, 0xB6, 0xC2};
  QColor reg = {0xE0, 0x6C, 0x75};
  QColor op = {0xAB, 0xB2, 0xBF};

  /** @brief Returns a theme-matched syntax palette whose foreground tokens meet WCAG AA contrast on @p canvas. */
  static SyntaxPalette forTheme(const QString& themeId, bool isDark, const QColor& canvas,
                                const QColor& text, const QColor& accent, const QColor& muted) {
    auto relLum = [](const QColor& c) noexcept -> double {
      auto lin = [](double v) noexcept -> double {
        return (v <= 0.04045) ? (v / 12.92) : std::pow((v + 0.055) / 1.055, 2.4);
      };
      return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF());
    };
    auto contrast = [&](const QColor& a, const QColor& b) noexcept -> double {
      const double l1 = relLum(a), l2 = relLum(b);
      return ((std::max)(l1, l2) + 0.05) / ((std::min)(l1, l2) + 0.05);
    };
    auto ensureContrast = [&](QColor fg, double minRatio) -> QColor {
      if (!fg.isValid() || !canvas.isValid()) return text;
      for (int i = 0; i < 24 && contrast(fg, canvas) < minRatio; ++i) {
        fg = isDark ? fg.lighter(110) : fg.darker(110);
      }
      return (contrast(fg, canvas) >= minRatio) ? fg : text;
    };

    SyntaxPalette syn;
    if (!isDark) {
      if (themeId == QLatin1String("solarized_light"))
        syn = {QColor("#859900"), QColor("#b58900"), QColor("#268bd2"), QColor("#2aa198"),
               QColor("#d33682"), QColor("#586e75"), QColor("#cb4b16"), QColor("#dc322f"), text};
      else if (themeId == QLatin1String("catppuccin_latte"))
        syn = {QColor("#8839ef"), QColor("#df8e1d"), QColor("#1e66f5"), QColor("#40a02b"),
               QColor("#fe640b"), QColor("#6c6f85"), QColor("#ea76cb"), QColor("#d20f39"), text};
      else if (themeId == QLatin1String("one_light"))
        syn = {QColor("#a626a4"), QColor("#c18401"), QColor("#4078f2"), QColor("#50a14f"),
               QColor("#986801"), QColor("#696c77"), QColor("#0184bc"), QColor("#e45649"), text};
      else if (themeId == QLatin1String("bluloco_light"))
        syn = {QColor("#0098dd"), QColor("#df631c"), QColor("#23974a"), QColor("#c5a332"),
               QColor("#ce33c0"), QColor("#6b7280"), QColor("#7a82da"), QColor("#d52753"), text};
      else if (themeId == QLatin1String("paper_nord"))
        syn = {QColor("#5e81ac"), QColor("#4c566a"), QColor("#2e5f8a"), QColor("#4f7d47"),
               QColor("#8f4f85"), QColor("#5e677a"), QColor("#b45309"), QColor("#bf616a"), text};
      else if (themeId == QLatin1String("github_light"))
        syn = {QColor("#cf222e"), QColor("#953800"), QColor("#0550ae"), QColor("#116329"),
               QColor("#8250df"), QColor("#57606a"), QColor("#0a3069"), QColor("#9a6700"), text};
      else if (themeId == QLatin1String("adwaita_light"))
        syn = {QColor("#813d9c"), QColor("#a34700"), QColor("#1c71d8"), QColor("#26a269"),
               QColor("#c64600"), QColor("#5e5c64"), QColor("#1a5fb4"), QColor("#c01c28"), text};
      else if (themeId == QLatin1String("high_contrast_light"))
        syn = {QColor("#5b21b6"), QColor("#92400e"), QColor("#0044aa"), QColor("#065f46"),
               QColor("#9a3412"), QColor("#374151"), QColor("#0e7490"), QColor("#991b1b"), text};
      else
        syn = {QColor("#7c3aed"), QColor("#b45309"), accent, QColor("#15803d"),
               QColor("#c2410c"), muted, QColor("#0e7490"), QColor("#be123c"), text};
    } else {
      syn.op = text;
      if (accent.isValid()) syn.function = accent;
    }

    syn.keyword = ensureContrast(syn.keyword, 4.5);
    syn.type = ensureContrast(syn.type, 4.5);
    syn.function = ensureContrast(syn.function, 4.5);
    syn.string_lit = ensureContrast(syn.string_lit, 4.5);
    syn.number = ensureContrast(syn.number, 4.5);
    syn.comment = ensureContrast(syn.comment, 4.5);
    syn.preprocessor = ensureContrast(syn.preprocessor, 4.5);
    syn.reg = ensureContrast(syn.reg, 4.5);
    return syn;
  }

  /** @brief Applies optional `#rrggbb` overrides (e.g. from an imported theme) and enforces WCAG AA contrast. */
  void applyOptionalHexOverrides(const QString& kw, const QString& ty, const QString& fn,
                                 const QString& str, const QString& num, const QString& cmt,
                                 const QString& pp, const QString& rg, const QString& opHex,
                                 bool isDark, const QColor& canvas, const QColor& text) {
    auto relLum = [](const QColor& c) noexcept -> double {
      auto lin = [](double v) noexcept -> double {
        return (v <= 0.04045) ? (v / 12.92) : std::pow((v + 0.055) / 1.055, 2.4);
      };
      return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF());
    };
    auto contrast = [&](const QColor& a, const QColor& b) noexcept -> double {
      const double l1 = relLum(a), l2 = relLum(b);
      return ((std::max)(l1, l2) + 0.05) / ((std::min)(l1, l2) + 0.05);
    };
    auto applyOne = [&](QColor& dst, const QString& hex) {
      if (hex.isEmpty()) return;
      QColor c(hex);
      if (!c.isValid()) return;
      if (canvas.isValid()) {
        for (int i = 0; i < 24 && contrast(c, canvas) < 4.5; ++i) {
          c = isDark ? c.lighter(110) : c.darker(110);
        }
        if (contrast(c, canvas) < 4.5 && text.isValid()) c = text;
      }
      dst = c;
    };
    applyOne(keyword, kw);
    applyOne(type, ty);
    applyOne(function, fn);
    applyOne(string_lit, str);
    applyOne(number, num);
    applyOne(comment, cmt);
    applyOne(preprocessor, pp);
    applyOne(reg, rg);
    applyOne(op, opHex);
  }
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

  /** @brief Infers `EditorLanguage` from file path extension (using optional user `[treesitter.languages]` overrides first). */
  [[nodiscard]] static EditorLanguage detect_from_filename(std::string_view path,
                                                           const core::TreeSitterConfig* cfg = nullptr) noexcept;

  /** @brief Infers `EditorLanguage` from a script's first-line shebang (e.g., `#!/usr/bin/env bash`). */
  [[nodiscard]] static EditorLanguage detect_from_shebang(std::string_view firstLine) noexcept;

  /** @brief Infers `EditorLanguage` from filename/overrides first, falling back to first-line shebang. */
  [[nodiscard]] static EditorLanguage detect_from_filename_and_shebang(
      std::string_view path,
      std::string_view firstLine,
      const core::TreeSitterConfig* cfg = nullptr) noexcept;

  /** @brief Returns the canonical lowercase config language ID for `lang` (e.g., `"cpp"`, `"odin"`, `"zig"`, `"rust"`). */
  [[nodiscard]] static std::string_view language_id(EditorLanguage lang) noexcept;

  /** @brief Maps a canonical language ID (e.g., `"odin"`, `"zig"`, `"rust"`, `"cpp"`) to `EditorLanguage`. */
  [[nodiscard]] static EditorLanguage language_from_id(std::string_view id) noexcept;

  /** @brief Returns a human-readable display name for `lang` (e.g., `"C++"`, `"Odin"`, `"Zig"`, `"Rust"`). */
  [[nodiscard]] static std::string_view language_display_name(EditorLanguage lang) noexcept;

  /** @brief Returns true for config/doc formats gated by `editor.highlighting.data_doc` (TOML, YAML, Markdown, Org, CSV/TSV). */
  [[nodiscard]] static constexpr bool is_data_doc_language(EditorLanguage lang) noexcept {
    return lang == EditorLanguage::Markdown || lang == EditorLanguage::Org ||
           lang == EditorLanguage::Toml || lang == EditorLanguage::Yaml ||
           lang == EditorLanguage::Csv;
  }

  /** @brief Returns true when this binary was compiled with `<tree_sitter/api.h>` (`GRIDLOCK_HAS_TREESITTER=1`). */
  [[nodiscard]] static constexpr bool compiled_with_treesitter() noexcept {
#if defined(GRIDLOCK_HAS_TREESITTER) && GRIDLOCK_HAS_TREESITTER
    return true;
#else
    return false;
#endif
  }

  /** @brief Returns a stable diagnostic name for @p backend (`"BuiltInLexer"`, `"TreeSitter"`, `"Plain"`). */
  [[nodiscard]] static std::string_view backend_name(TreeSitterBackend backend) noexcept;

  /**
   * @brief Returns true if loading a grammar shared library from @p grammarPath is permitted.
   *
   * Refuses any path (or symlink target) located inside @p workspaceRoot when @p workspaceTrusted is false.
   */
  [[nodiscard]] static bool is_grammar_path_trusted(const QString& grammarPath,
                                                    const QString& workspaceRoot,
                                                    bool workspaceTrusted) noexcept;

  /**
   * @brief Resolves a trusted grammar shared library (`.so`/`.dylib`/`.dll`) for @p lang from @p cfg.
   *
   * Checks per-language `grammar_path` first, then `[treesitter].grammar_dirs`. Returns empty if no
   * file exists or if the candidate resides inside an untrusted workspace.
   */
  [[nodiscard]] static QString resolve_grammar_path(
      EditorLanguage lang,
      const core::TreeSitterConfig& cfg,
      const QString& workspaceRoot = QString(),
      std::optional<bool> workspaceTrustedOverride = std::nullopt);

  /** @brief Resolves a `highlights.scm` query file for @p lang from per-language `query_dir` or `grammar_dirs`. */
  [[nodiscard]] static QString resolve_highlights_query_path(EditorLanguage lang,
                                                             const core::TreeSitterConfig& cfg);

  /** @brief Returns true when this build has Tree-sitter compiled in and a trusted grammar is available for @p lang. */
  [[nodiscard]] static bool is_grammar_available(EditorLanguage lang,
                                                 const core::TreeSitterConfig& cfg) noexcept;

  /** @brief Extracts document symbols with 0-based lines and UTF-8 byte spans via `LanguageAstOutlineRegistry`. */
  [[nodiscard]] static std::vector<AstSymbol> extractSymbols(
      const core::editor::PieceTable& table,
      EditorLanguage language = EditorLanguage::Cpp,
      std::string_view filePath = {});

  /** @brief Returns strictly monotonically expanding enclosing AST byte ranges for `byte_offset`. */
  [[nodiscard]] static std::vector<AstByteRange> ancestorsAtByteOffset(
      const core::editor::PieceTable& table,
      size_t byte_offset,
      EditorLanguage language = EditorLanguage::Cpp,
      std::string_view filePath = {});

  /** @brief Extracts enclosing scope ranges (`namespace`, `class`, `struct`, `function`, `for`, `while`). */
  [[nodiscard]] static std::vector<StickyScopeRange> extractScopes(
      const core::editor::PieceTable& table,
      EditorLanguage language = EditorLanguage::Cpp,
      std::string_view filePath = {});

  /** @brief Extracts AST, preprocessor, comment, and registered provider fold spans. */
  [[nodiscard]] static std::vector<core::editor::FoldSpan> extractFoldSpans(
      const core::editor::PieceTable& table,
      EditorLanguage language = EditorLanguage::Cpp,
      std::string_view filePath = {});

  /** @brief Convenience overload extracting fold spans from the currently attached `BufferEngine`. */
  [[nodiscard]] std::vector<core::editor::FoldSpan> extractFoldSpans() const;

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

  /** @brief Applies a `[treesitter]` configuration snapshot, updates viewport semantic precedence, and re-highlights. */
  void set_treesitter_config(const core::TreeSitterConfig& cfg);
  [[nodiscard]] const core::TreeSitterConfig& treesitter_config() const noexcept { return m_tsConfig; }

  /** @brief Returns the effective `TreeSitterHighlightMode` applied by the most recent batch. */
  [[nodiscard]] core::TreeSitterHighlightMode last_highlight_mode() const noexcept {
    return static_cast<core::TreeSitterHighlightMode>(m_lastHighlightMode.load(std::memory_order_acquire));
  }

  /** @brief Returns the syntax backend actually used by the most recent highlight batch. */
  [[nodiscard]] TreeSitterBackend active_backend() const noexcept {
    return static_cast<TreeSitterBackend>(m_lastBackend.load(std::memory_order_acquire));
  }

  /** @brief Returns the diagnostic name of `active_backend()`. */
  [[nodiscard]] std::string_view active_backend_name() const noexcept {
    return backend_name(active_backend());
  }

  /** @brief Schedules an asynchronous re-highlight of the attached buffer even if language is unchanged. */
  void rehighlight();

  /** @brief Yields/restores `TextLayoutCache` base format ownership when an ABI v2.2 plugin highlight provider is active. */
  void set_external_provider_active(bool active);
  [[nodiscard]] bool is_external_provider_active() const noexcept {
    return m_externalProviderActive.load(std::memory_order_acquire);
  }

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
    core::TreeSitterConfig ts_config;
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
  core::TreeSitterConfig m_tsConfig;
  size_t m_largeFileThreshold = kDefaultLargeFileThresholdBytes;
  std::atomic<bool> m_largeFileMode{false};
  std::atomic<bool> m_externalProviderActive{false};
  std::atomic<uint8_t> m_lastHighlightMode{static_cast<uint8_t>(core::TreeSitterHighlightMode::LexicalFallback)};
  std::atomic<uint8_t> m_lastBackend{static_cast<uint8_t>(TreeSitterBackend::BuiltInLexer)};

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
