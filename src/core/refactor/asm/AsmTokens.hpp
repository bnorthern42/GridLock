/**
 * @file AsmTokens.hpp
 * @brief Dialect-aware trivia-preserving Assembly token and line structures for NASM,
 *        GAS x86-64 (AT&T and Intel noprefix), GAS AArch64, and GAS ARM32.
 */

#pragma once

#include "../ast/SyntaxSpan.hpp"
#include "../languages/AsmRefactorProvider.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace gridlock::core::refactor::asm_engine {

/** @brief Active assembly instruction syntax mode tracked per token and line. */
enum class AsmSyntaxMode : std::uint8_t {
  IntelNasm,
  GasAtt,
  GasIntelNoprefix,
  GasAArch64,
  GasArm32,
};

/** @brief Token categories preserved by the Assembly lexer across all four dialects. */
enum class AsmTokenKind : std::uint8_t {
  Identifier,
  Directive,
  Number,
  String,
  Char,
  Relocation,
  PreprocessorLine,
  OpaquePaste,
  MacroLocal,
  LocalLabel,
  NumericLabelRef,
  LocationCounter,
  ImmediatePrefix,
  Percent,
  Backslash,
  Colon,
  Comma,
  Semicolon,
  LParen,
  RParen,
  LBracket,
  RBracket,
  LBrace,
  RBrace,
  Bang,
  Equals,
  Plus,
  Minus,
  Star,
  Slash,
  Operator,
  Newline,
  Eof,
  Unknown,
};

/** @brief Single assembly token carrying exact UTF-8 spans, trivia indices, and active syntax mode. */
struct AsmToken {
  AsmTokenKind kind = AsmTokenKind::Unknown;
  ast::SyntaxSpan span;
  std::uint32_t leadingTriviaBegin = 0;
  std::uint32_t leadingTriviaEnd = 0;
  std::uint32_t trailingTriviaBegin = 0;
  std::uint32_t trailingTriviaEnd = 0;
  AsmSyntaxMode syntaxMode = AsmSyntaxMode::GasAtt;
  bool isOpaque = false;
  bool inMacroDef = false;

  [[nodiscard]] constexpr std::string_view text(std::string_view src) const noexcept {
    return span.slice(src);
  }
};

/** @brief Per-line metadata recorded by the lexer for formatting, CFG, and Opaque checks. */
struct AsmLineRecord {
  std::uint32_t lineIndex = 0;
  std::uint64_t start = 0;
  std::uint64_t end = 0;      ///< Excludes `\r` and `\n`.
  std::uint64_t eolEnd = 0;   ///< Includes `\r\n` or `\n` if present.
  AsmSyntaxMode syntaxMode = AsmSyntaxMode::GasAtt;
  std::uint32_t tokenBegin = 0;
  std::uint32_t tokenEnd = 0;
  std::optional<ast::SyntaxSpan> trailingCommentSpan;
  bool isOpaque = false;
  bool isPreprocessor = false;
  bool inMacroDef = false;
};

/** @brief Complete dialect-aware token and trivia stream for an assembly source buffer. */
struct AsmTokenStream {
  std::vector<AsmToken> tokens;
  std::vector<ast::TriviaPiece> trivia;
  std::vector<AsmLineRecord> lines;
  std::vector<std::uint64_t> lineStarts;
  AsmDialect dialect = AsmDialect::Unknown;
  bool isPreprocessed = false;
  bool hasUnterminatedConstruct = false;
  bool tokenLimitHit = false;
  std::size_t opaqueLineCount = 0;

  [[nodiscard]] std::pair<std::uint32_t, std::uint32_t> lineColAt(
      std::uint64_t byteOffset) const noexcept;
  [[nodiscard]] ast::SyntaxSpan spanFromBytes(std::uint64_t start,
                                              std::uint64_t end) const noexcept;
  [[nodiscard]] AsmSyntaxMode initialSyntaxMode() const noexcept;
};

/** @brief Returns the initial syntax mode implied by @p dialect. */
[[nodiscard]] AsmSyntaxMode defaultSyntaxModeForDialect(AsmDialect dialect) noexcept;

/**
 * @brief Tokenizes @p source using exact dialect comment, literal, preprocessor, relocation,
 *        and `.intel_syntax`/`.att_syntax` tracking rules with bounded iteration caps.
 */
[[nodiscard]] AsmTokenStream lexAssembly(std::string_view source,
                                         AsmDialect dialect,
                                         bool isPreprocessed = false);

}  // namespace gridlock::core::refactor::asm_engine
