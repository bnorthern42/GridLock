/**
 * @file MakefileParser.hpp
 * @brief Zero-regex structural AST parser for GNU Make / Makefile documents.
 */

#pragma once

#include "../ast/SyntaxSpan.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::core::refactor::makefile {

using ast::SyntaxSpan;

struct MakeVarDecl {
  std::string name;
  SyntaxSpan nameSpan;
  std::string op;  // "=", ":=", "::=", ":::=", "?=", "+=", "!=" (or empty for plain `define`)
  SyntaxSpan opSpan;
  SyntaxSpan valueSpan;
  SyntaxSpan fullSpan;      // Full line(s), including trailing newline if present, or full define..endef
  SyntaxSpan defineBodySpan;
  bool isDefine = false;
  bool isTargetSpecific = false;
  std::size_t startLine = 0;
  std::size_t endLine = 0;
};

struct MakeTargetRef {
  std::string name;
  SyntaxSpan span;
  bool isPattern = false;
  bool isSpecial = false;
  bool isOrderOnly = false;
};

struct MakeRecipeLine {
  SyntaxSpan fullLineSpan;  // Including leading `\t` and line ending
  SyntaxSpan bodySpan;      // After leading `\t` (excluding line ending)
  std::size_t line = 0;
};

struct MakeRuleDecl {
  std::vector<MakeTargetRef> targets;
  SyntaxSpan colonSpan;
  std::vector<MakeTargetRef> prereqs;
  SyntaxSpan headerSpan;
  SyntaxSpan fullSpan;  // Header + all recipe lines
  std::vector<MakeRecipeLine> recipes;
  bool isStaticPattern = false;
  std::size_t startLine = 0;
  std::size_t endLine = 0;
};

struct MakeVarRef {
  std::string name;
  SyntaxSpan nameSpan;
  SyntaxSpan fullSpan;  // `$(VAR)` / `${VAR}` / `$V`
  bool isCallTarget = false;
  bool inRecipe = false;
  bool inDefine = false;
};

struct MakeCallSite {
  std::string funcName;
  SyntaxSpan funcNameSpan;
  SyntaxSpan fullSpan;
  std::vector<SyntaxSpan> argSpans;
  bool inRecipe = false;
};

struct MakeConditionalBlock {
  std::string op;  // "ifeq", "ifneq", "ifdef", "ifndef"
  SyntaxSpan opSpan;
  SyntaxSpan headerSpan;
  SyntaxSpan thenBodySpan;
  std::optional<SyntaxSpan> elseLineSpan;
  std::optional<SyntaxSpan> elseBodySpan;
  SyntaxSpan endifLineSpan;
  SyntaxSpan fullSpan;
  std::size_t startLine = 0;
  std::size_t endLine = 0;
  bool hasElseIf = false;
};

struct MakePhonyRule {
  SyntaxSpan fullLineSpan;
  SyntaxSpan listSpan;  // Span after `.PHONY:` up to comment/EOL
  std::vector<MakeTargetRef> targets;
  std::size_t line = 0;
};

struct MakeIncludeLine {
  std::string directive;  // "include", "-include", "sinclude"
  SyntaxSpan fullLineSpan;
  std::string trimmedText;
  std::size_t line = 0;
};

struct MakefileDocument {
  std::vector<MakeVarDecl> variables;
  std::vector<MakeRuleDecl> rules;
  std::vector<MakeVarRef> varRefs;
  std::vector<MakeCallSite> callSites;
  std::vector<MakeConditionalBlock> conditionals;
  std::vector<MakePhonyRule> phonyRules;
  std::vector<MakeIncludeLine> includes;
  std::vector<SyntaxSpan> directiveVarRefs;  // `export VAR`, `unexport VAR`, `undefine VAR`
  std::vector<std::string> directiveVarNames;

  [[nodiscard]] std::optional<std::size_t> enclosingRuleIndex(std::size_t byteOffset) const noexcept;
  [[nodiscard]] std::optional<std::size_t> variableAtOffset(std::size_t byteOffset) const noexcept;
  [[nodiscard]] std::optional<std::size_t> defineAtOffset(std::size_t byteOffset) const noexcept;
  [[nodiscard]] std::optional<std::size_t> conditionalAtOffset(std::size_t byteOffset) const noexcept;
};

/** @brief Parses @p sourceUtf8 into a zero-regex structural `MakefileDocument`. */
[[nodiscard]] MakefileDocument parseMakefile(std::string_view sourceUtf8);

/** @brief Returns true if @p name is a valid GNU Make variable or target identifier. */
[[nodiscard]] bool isValidMakeVarName(std::string_view name) noexcept;
[[nodiscard]] bool isValidMakeTargetName(std::string_view name) noexcept;
[[nodiscard]] bool isSpecialMakeTarget(std::string_view name) noexcept;

}  // namespace gridlock::core::refactor::makefile
