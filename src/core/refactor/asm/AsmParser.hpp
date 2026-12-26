/**
 * @file AsmParser.hpp
 * @brief Structured Assembly AST into Prompt 657 `ast::AstArena` plus typed IR for sections,
 *        labels (global, NASM `.local`, `%%macro`, GAS `.L*`, numeric `0:`..`9:`), directives,
 *        macros, data definitions, structured operands, and routine boundaries.
 */

#pragma once

#include "../ast/AstArena.hpp"
#include "AsmTokens.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::core::refactor::asm_engine {

enum class AsmLabelKind : std::uint8_t {
  Global,
  NasmLocal,
  NasmMacroLocal,
  GasDotL,
  GasNumeric,
};

enum class AsmDirectiveKind : std::uint8_t {
  Section,
  Global,
  Extern,
  Type,
  Size,
  Align,
  Equ,
  Set,
  Define,
  Assign,
  Include,
  Syntax,
  ArchCpuBits,
  Data,
  Preprocessor,
  MacroBegin,
  MacroEnd,
  Other,
};

enum class AsmOperandKind : std::uint8_t {
  Register,
  Immediate,
  SymbolRef,
  Memory,
  RegList,
  LiteralPool,
  Expression,
  Unknown,
};

enum class AsmStatementKind : std::uint8_t {
  Label,
  Directive,
  Data,
  Instruction,
  Preprocessor,
  Opaque,
  Empty,
};

enum class AsmSymbolRole : std::uint8_t {
  LabelDef,
  DirectiveSym,
  OperandSym,
  MemorySym,
  RelocSym,
  NumericRef,
  MacroLocal,
  EquateDef,
  DataExprSym,
};

struct AsmSection {
  std::string name;
  bool isCode = true;
  bool isReadOnlyData = false;
  std::uint32_t startLine = 0;
  std::uint32_t endLine = 0;
  ast::SyntaxSpan span;
  ast::NodeId nodeId = ast::kInvalidNodeId;
};

struct AsmLabelDef {
  AsmLabelKind kind = AsmLabelKind::Global;
  std::string name;
  std::string parentLabelName;
  std::string fullQualifiedName;
  int numericId = -1;
  std::int32_t macroIndex = -1;
  std::size_t sectionIndex = 0;
  std::uint32_t lineIndex = 0;
  std::size_t stmtIndex = 0;
  ast::SyntaxSpan span;
  ast::SyntaxSpan nameSpan;
  ast::NodeId nodeId = ast::kInvalidNodeId;
  bool isOpaque = false;
};

struct AsmDirective {
  AsmDirectiveKind kind = AsmDirectiveKind::Other;
  std::string keyword;
  std::string symbolName;
  ast::SyntaxSpan symbolSpan;
  std::string valueText;
  ast::SyntaxSpan valueSpan;
  std::vector<std::string> args;
  std::size_t sectionIndex = 0;
  std::uint32_t lineIndex = 0;
  std::size_t stmtIndex = 0;
  ast::SyntaxSpan span;
  ast::NodeId nodeId = ast::kInvalidNodeId;
  bool isOpaque = false;
  bool isMutableEquate = false;
};

struct AsmMacroDef {
  std::string name;
  ast::SyntaxSpan nameSpan;
  std::vector<std::string> paramNames;
  int nasmParamCount = -1;
  std::uint32_t startLine = 0;
  std::uint32_t endLine = 0;
  ast::SyntaxSpan headerSpan;
  ast::SyntaxSpan bodySpan;
  ast::SyntaxSpan fullSpan;
  ast::NodeId nodeId = ast::kInvalidNodeId;
  bool isNasm = false;
  bool hasDynamicPaste = false;
  bool hasControlFlow = false;
  bool isClosed = true;
};

struct AsmDataItem {
  std::string text;
  ast::SyntaxSpan span;
  bool isString = false;
  std::optional<std::int64_t> intValue;
};

struct AsmDataDef {
  std::string labelName;
  std::string directive;
  ast::SyntaxSpan directiveSpan;
  std::uint32_t widthBytes = 0;
  bool isString = false;
  bool isSpaceReserve = false;
  std::vector<AsmDataItem> items;
  std::size_t sectionIndex = 0;
  std::uint32_t lineIndex = 0;
  std::size_t stmtIndex = 0;
  ast::SyntaxSpan span;
  ast::NodeId nodeId = ast::kInvalidNodeId;
};

struct AsmSymbolRefSpan {
  std::string name;
  ast::SyntaxSpan span;
  bool isQualifiedNasmLocal = false;
};

struct AsmOperand {
  AsmOperandKind kind = AsmOperandKind::Unknown;
  std::string rawText;
  ast::SyntaxSpan span;

  std::string regName;
  ast::SyntaxSpan regSpan;
  bool hasPercentPrefix = false;

  std::optional<std::int64_t> immValue;
  bool hasImmPrefix = false;

  std::string symbolName;
  ast::SyntaxSpan symbolSpan;
  std::string relocPrefix;
  std::string relocSuffix;

  bool isNumericBranchTarget = false;
  int numericTargetId = -1;
  bool numericForward = true;

  std::string memBaseReg;
  ast::SyntaxSpan memBaseSpan;
  std::string memIndexReg;
  ast::SyntaxSpan memIndexSpan;
  int memScale = 1;
  std::string memDisp;
  std::string memSizeHint;
  bool isRipOrPcRelative = false;
  bool hasPreIndexWriteback = false;
  bool hasPostIndexWriteback = false;

  std::vector<std::string> regListRegs;
  std::vector<AsmSymbolRefSpan> extraSymbols;
};

struct AsmInstruction {
  std::string mnemonic;
  std::string baseMnemonic;
  char attSuffix = '\0';
  std::string condSuffix;
  bool setsFlags = false;
  AsmSyntaxMode syntaxMode = AsmSyntaxMode::GasAtt;
  std::vector<AsmOperand> operands;
  std::size_t sectionIndex = 0;
  std::uint32_t lineIndex = 0;
  std::size_t stmtIndex = 0;
  ast::SyntaxSpan span;
  ast::SyntaxSpan mnemonicSpan;
  ast::NodeId nodeId = ast::kInvalidNodeId;
  bool isOpaque = false;
  std::int32_t inMacroIndex = -1;
};

struct AsmStatement {
  AsmStatementKind kind = AsmStatementKind::Empty;
  std::size_t detailIndex = 0;
  std::uint32_t lineIndex = 0;
  std::size_t sectionIndex = 0;
  ast::SyntaxSpan span;
  bool isOpaque = false;
  std::int32_t inMacroIndex = -1;
};

struct AsmRoutine {
  std::string name;
  std::size_t labelIndex = 0;
  std::uint32_t startLine = 0;
  std::uint32_t endLine = 0;
  std::size_t stmtBegin = 0;
  std::size_t stmtEnd = 0;
  std::size_t sectionIndex = 0;
  ast::NodeId nodeId = ast::kInvalidNodeId;
  bool isGlobal = false;
  bool hasTypeFunction = false;
  bool hasSizeDirective = false;
  std::uint32_t sizeLine = 0;
  bool hasOpaqueRegion = false;
};

struct AsmSymbolOccurrence {
  AsmSymbolRole role = AsmSymbolRole::OperandSym;
  std::string name;
  std::string parentLabelName;
  ast::SyntaxSpan span;
  std::uint32_t lineIndex = 0;
  std::size_t sectionIndex = 0;
  std::int32_t macroIndex = -1;
  int numericId = -1;
  bool numericForward = true;
  bool isQualifiedNasmLocal = false;
  bool isOpaque = false;
};

struct AsmProgram {
  ast::AstArena arena;
  AsmTokenStream stream;
  AsmDialect dialect = AsmDialect::Unknown;
  bool isPreprocessed = false;
  std::vector<AsmSection> sections;
  std::vector<AsmLabelDef> labels;
  std::vector<AsmDirective> directives;
  std::vector<AsmMacroDef> macros;
  std::vector<AsmDataDef> dataDefs;
  std::vector<AsmInstruction> instructions;
  std::vector<AsmStatement> statements;
  std::vector<AsmRoutine> routines;
  std::vector<AsmSymbolOccurrence> occurrences;

  [[nodiscard]] std::optional<std::size_t> routineAtLine(std::uint32_t line) const noexcept;
  [[nodiscard]] bool hasOpaqueInLines(std::uint32_t startLine, std::uint32_t endLine) const noexcept;
};

/** @brief Parses integer literals (decimal, `0x`, `0b`, `0o`, NASM `...h`). */
[[nodiscard]] std::optional<std::int64_t> parseAsmIntLiteral(std::string_view text) noexcept;

/** @brief Parses an Assembly document into an `ast::AstArena` + typed `AsmProgram`. */
[[nodiscard]] AsmProgram parseAsm(std::string_view source,
                                  AsmDialect dialect,
                                  bool isPreprocessed = false);

}  // namespace gridlock::core::refactor::asm_engine
