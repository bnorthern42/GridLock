/**
 * @file TreeSitterLexer.hpp
 * @brief Declarative lexer-language registry (`LexerLanguageSpec`, `LexerLanguageRegistry`)
 *        and cluster-safe lexical tokenizers backing `TreeSitterService` and embedded
 *        ABI v2.2 language injections.
 */

#pragma once

#include "TreeSitterService.hpp"

#include <QString>
#include <QStringList>
#include <QStringView>

#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::services::editor {

/** @brief Active multi-line quote state for shell lexers. */
enum class ShellQuoteMode : uint8_t {
  None = 0,
  Single = 1,
  Double = 2,
  AnsiC = 3,
  LocaleDouble = 4,
};

/** @brief Active multi-line block/drawer mode for Org-mode lexing. */
enum class OrgBlockMode : uint8_t {
  None = 0,
  Src = 1,
  Quote = 2,
  Example = 3,
  Comment = 4,
  Drawer = 5,
};

struct LexerLanguageSpec;

/** @brief Per-pass mutable multi-line lexer state carried across consecutive lines. */
struct LexerLineState {
  bool inBlockComment = false;
  bool inFence = false;
  char fenceChar = '`';
  size_t fenceLen = 0;
  bool inHtmlComment = false;
  ShellQuoteMode shellQuote = ShellQuoteMode::None;
  bool shellInHeredoc = false;
  bool shellHeredocStripTabs = false;
  bool shellHeredocExpand = false;
  std::string shellHeredocDelim;
  bool makeInDefine = false;
  bool makeInRule = false;
  bool makeContinuation = false;
  bool makeContinuationRecipe = false;
  int cudaLaunchDepth = 0;
  OrgBlockMode orgBlockMode = OrgBlockMode::None;
  std::string orgBlockName;
  std::shared_ptr<const LexerLanguageSpec> orgSrcSpec;
  std::shared_ptr<LexerLineState> orgSrcState;
  bool orgHasCustomTodo = false;
  std::vector<std::string> orgTodoActive;
  std::vector<std::string> orgTodoDone;
};

/** @brief Optional custom line-tokenizer hook for bespoke dialects (NASM, Markdown, TOML, YAML, CSV). */
using CustomLineTokenizer = std::function<void(std::string_view line,
                                               size_t lineIndex,
                                               LexerLineState& state,
                                               std::vector<HighlightSpan>& out)>;

/**
 * @struct LexerLanguageSpec
 * @brief Declarative lexical specification registered in `LexerLanguageRegistry`.
 *
 * New languages can register extensions, aliases, comment/string/preprocessor rules, and
 * keyword/type/register tables (or an optional custom line tokenizer) without editing any
 * core switch statement.
 */
struct LexerLanguageSpec {
  QString languageId;            ///< Canonical lowercase ID (e.g., `"cpp"`, `"rust"`, `"nasm"`, `"toy"`).
  QString displayName;           ///< Human-readable display name (e.g., `"C++"`, `"NASM"`).
  QStringList aliases;           ///< Case-insensitive aliases for injections & config (e.g., `"c++"`, `"rs"`, `"f90"`).
  QStringList extensions;        ///< Extensions with or without leading `.` (supports compound suffixes like `.zig.zon`).
  QStringList exactFileNames;    ///< Optional exact filenames (e.g., `"CMakeLists.txt"`).
  EditorLanguage editorLanguage = EditorLanguage::PlainText;
  bool isDataDoc = false;        ///< True for data/doc formats gated by `editor.highlighting.data_doc`.

  // Declarative rules consumed by the generic cluster-safe line lexer:
  QStringList lineCommentPrefixes;     ///< Single-line comment starters (e.g., `{"//"}`, `{"!"}`, `{"#"}`).
  QString blockCommentOpen;            ///< Optional block-comment opener (e.g., `"/*"`, `"--[["`).
  QString blockCommentClose;           ///< Optional block-comment closer (e.g., `"*/"`, `"]]"`).
  bool cHashPreprocessor = false;      ///< Line-leading `#directive` + optional `<header>` string.
  bool asmConditionalHashPreproc = false;  ///< `#include`/`#define` as preproc; other `#...` as comment.
  bool asmDotDirective = false;        ///< Line-leading `.directive` as Preprocessor.
  bool asmHashImmediate = false;       ///< `#<digit>` as Number before `#` line comments.
  bool asmPercentRegister = false;     ///< `%reg` as Register.
  bool asmDollarImmediate = false;     ///< `$<digit>` as Number.
  bool zigBuiltinAt = false;           ///< `@ident` as Preprocessor.
  bool odinDirectiveHash = false;      ///< `#ident` as Preprocessor.
  bool rustAttributeHash = false;      ///< `#[...]` / `#![...]` as Preprocessor.
  bool pythonDecoratorAt = false;      ///< `@ident.sub` as Preprocessor.
  bool shellDollarVar = false;         ///< `$VAR` / `${VAR}` as Register.
  bool jsonKeyStrings = false;         ///< `"key":` strings highlighted as Function.
  bool highlightCallIdentifiers = true;  ///< Highlight `ident(` as Function.
  bool suffixUnderscoreTType = false;  ///< Highlight `*_t` as Type (C/C++).
  bool cudaLaunchChevrons = false;     ///< Highlight balanced `<<<` / `>>>` launch delimiters (CUDA/HIP).
  bool caseInsensitiveWords = false;   ///< Case-insensitive keyword/type/register matching.
  bool singleQuotedStrings = true;
  bool doubleQuotedStrings = true;
  bool backtickRawStrings = false;
  QString operatorChars = QStringLiteral("+-*/=<>!&|^~:?");

  // Word tables (automatically normalized and sorted on registration):
  std::vector<std::string> keywords;
  std::vector<std::string> types;
  std::vector<std::string> directives;
  std::vector<std::string> functions;
  std::vector<std::string> registers;
  std::function<bool(std::string_view)> customRegisterPredicate;

  // Optional custom tokenizer callback for bespoke multi-line/dialect formats:
  CustomLineTokenizer customLineTokenizer;
};

/**
 * @class LexerLanguageRegistry
 * @brief Thread-safe declarative registry mapping language IDs, aliases, exact filenames, and
 *        extensions to `LexerLanguageSpec` definitions.
 *
 * Layered cleanly beneath ABI v2.2 `LanguageProviderRegistry` without duplicating plugin hooks.
 */
class LexerLanguageRegistry final {
 public:
  /** @brief Returns the process-wide singleton registry with built-in languages lazily populated. */
  static LexerLanguageRegistry& instance();

  /** @brief Idempotently ensures all built-in GridLock lexer languages are registered. */
  static void registerBuiltInLexerLanguages();

  /** @brief Registers or replaces a language spec by `spec.languageId` (thread-safe). */
  bool registerLanguage(LexerLanguageSpec spec);

  /** @brief Unregisters a language spec by `languageId` (thread-safe). */
  bool unregisterLanguage(QStringView id);

  /** @brief Looks up a spec by canonical lowercase `languageId`, or `nullptr`. */
  [[nodiscard]] std::shared_ptr<const LexerLanguageSpec> findById(QStringView id) const;

  /** @brief Looks up a spec by extension (e.g., `".rs"`, `"rs"`, `"build.zig.zon"`), or `nullptr`. */
  [[nodiscard]] std::shared_ptr<const LexerLanguageSpec> findByExtension(QStringView extOrPath) const;

  /** @brief Looks up a spec by canonical ID or alias (e.g., `"c++"` -> `"cpp"`, `"rs"` -> `"rust"`). */
  [[nodiscard]] std::shared_ptr<const LexerLanguageSpec> findByAlias(QStringView alias) const;

  /** @brief Looks up a spec matching legacy `EditorLanguage`, or `nullptr`. */
  [[nodiscard]] std::shared_ptr<const LexerLanguageSpec> findByEditorLanguage(
      EditorLanguage lang) const;

  /** @brief Detects a spec from a file path/name (exact filename > longest compound extension > single extension). */
  [[nodiscard]] std::shared_ptr<const LexerLanguageSpec> detectLanguage(
      QStringView pathOrFileName) const;

  /** @brief Detects a spec from a first-line `#!` shebang (e.g., `#!/usr/bin/env bash`), or `nullptr`. */
  [[nodiscard]] std::shared_ptr<const LexerLanguageSpec> detectLanguageFromShebang(
      std::string_view firstLine) const;

  /** @brief Detects a spec from filename first, falling back to first-line shebang if unresolved. */
  [[nodiscard]] std::shared_ptr<const LexerLanguageSpec> detectLanguage(
      QStringView pathOrFileName,
      std::string_view firstLine) const;

  /** @brief Returns all registered canonical language IDs in registration order. */
  [[nodiscard]] QStringList registeredLanguages() const;

 private:
  LexerLanguageRegistry() = default;

  struct Entry {
    std::shared_ptr<const LexerLanguageSpec> spec;
    uint64_t order = 0;
  };

  void ensureBuiltInsLocked();
  void upsertLocked(LexerLanguageSpec spec);

  mutable std::mutex m_mutex;
  bool m_builtInsRegistered = false;
  uint64_t m_nextOrder = 1;
  std::vector<Entry> m_entries;
};

namespace detail {

void lex_nasm_line(std::string_view line, std::vector<HighlightSpan>& out);
void lex_shell_posix_line(std::string_view line,
                          size_t line_idx,
                          LexerLineState& state,
                          std::vector<HighlightSpan>& out);
void lex_shell_fish_line(std::string_view line,
                         size_t line_idx,
                         LexerLineState& state,
                         std::vector<HighlightSpan>& out);
void lex_shell_csh_line(std::string_view line,
                        size_t line_idx,
                        LexerLineState& state,
                        std::vector<HighlightSpan>& out);
void lex_makefile_line(std::string_view line,
                       size_t line_idx,
                       LexerLineState& state,
                       std::vector<HighlightSpan>& out);
void lex_markdown_line(std::string_view line, LexerLineState& state, std::vector<HighlightSpan>& out);
void prepare_org_lexer_state(const core::editor::PieceTable::Snapshot& snapshot,
                             size_t targetFirstLine,
                             LexerLineState& state);
void lex_org_line(std::string_view line,
                  size_t line_idx,
                  LexerLineState& state,
                  std::vector<HighlightSpan>& out);
void lex_toml_line(std::string_view line, std::vector<HighlightSpan>& out);
void lex_yaml_line(std::string_view line, std::vector<HighlightSpan>& out);
void lex_csv_line(std::string_view line, size_t line_idx, std::vector<HighlightSpan>& out);

/** @brief Tokenizes a single UTF-8 line using declarative rules or custom tokenizer on @p spec. */
void lex_line_with_spec(std::string_view line,
                        size_t line_idx,
                        const LexerLanguageSpec& spec,
                        LexerLineState& state,
                        std::vector<HighlightSpan>& out);

/** @brief Tokenizes `[first_ln, first_ln + span_cnt)` from @p snapshot using @p language. */
void lex_snapshot_range(const core::editor::PieceTable::Snapshot& snapshot,
                        EditorLanguage language,
                        size_t first_ln,
                        size_t span_cnt,
                        std::vector<std::vector<HighlightSpan>>& line_spans);

/** @brief Tokenizes a multi-line UTF-8 snippet using @p spec. */
void lex_snippet_for_spec(std::string_view snippet_utf8,
                          const LexerLanguageSpec& spec,
                          std::vector<std::vector<HighlightSpan>>& line_spans);

/** @brief Tokenizes a multi-line UTF-8 snippet resolving @p lang_or_alias via `LexerLanguageRegistry`. */
void lex_snippet_for_alias(std::string_view snippet_utf8,
                           std::string_view lang_or_alias,
                           std::vector<std::vector<HighlightSpan>>& line_spans);

/** @brief Tokenizes a multi-line UTF-8 snippet for legacy `EditorLanguage`. */
void lex_snippet_for_language(std::string_view snippet_utf8,
                              EditorLanguage language,
                              std::vector<std::vector<HighlightSpan>>& line_spans);

}  // namespace detail

}  // namespace gridlock::services::editor
