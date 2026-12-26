/**
 * @file ExtractRefactorSyntax.hpp
 * @brief Internal C/C++ lexical, brace-scope, and enclosing-function/class syntax helpers
 *        supporting ExtractRefactorEngine.
 */

#pragma once

#include "RefactorTypes.hpp"

#include <QByteArray>
#include <QByteArrayView>
#include <QSet>
#include <QString>

#include <cstdint>
#include <optional>
#include <vector>

namespace gridlock::core::refactor::extract_detail {

enum class TokKind : std::uint8_t {
  Ident,
  Number,
  String,
  Comment,
  Symbol,
};

struct Token {
  TokKind kind = TokKind::Symbol;
  std::uint64_t begin = 0;
  std::uint64_t end = 0;
  QString text;
};

struct BraceBlock {
  std::uint64_t openByte = 0;
  std::uint64_t closeByte = 0;
  size_t openTok = 0;
  size_t closeTok = 0;
  int parent = -1;
};

struct VarDecl {
  QString name;
  QString baseType;
  bool isDeclaredConst = false;
  bool isPtr = false;
  bool isEnclosingRefParam = false;
  bool isEnclosingPtrParam = false;
  std::uint64_t declOffset = 0;
  int scopeBlock = -1;
};

struct EnclosingClassInfo {
  QString name;
  int blockIdx = -1;
  std::uint64_t closeBraceByte = 0;
  std::uint64_t afterSemicolonByte = 0;
  QSet<QString> memberNames;
};

struct EnclosingFuncInfo {
  int blockIdx = -1;
  std::uint64_t declStartByte = 0;
  std::uint64_t bodyOpenByte = 0;
  std::uint64_t bodyCloseByte = 0;
  size_t paramOpenTok = 0;
  size_t paramCloseTok = 0;
  QString returnType = QStringLiteral("void");
  QString qualifiedClassName;
  bool isConstMethod = false;
  bool isInlineInClass = false;
  EnclosingClassInfo classInfo;
};

[[nodiscard]] const QSet<QString>& cppKeywords();
[[nodiscard]] bool isValidIdentifierName(const QString& name);
[[nodiscard]] bool isTrivialValueType(const QString& rawType);
[[nodiscard]] bool isNonCode(const Token& t) noexcept;
[[nodiscard]] std::optional<size_t> prevCodeTok(const std::vector<Token>& toks, size_t idx) noexcept;
[[nodiscard]] std::optional<size_t> nextCodeTok(const std::vector<Token>& toks, size_t idx) noexcept;

[[nodiscard]] std::vector<Token> tokenize(QByteArrayView src);
[[nodiscard]] std::vector<BraceBlock> buildBraceTree(const std::vector<Token>& toks);
[[nodiscard]] bool isBlockAncestor(const std::vector<BraceBlock>& blocks,
                                   int ancestor,
                                   int descendant) noexcept;
[[nodiscard]] int blockAtOffset(const std::vector<BraceBlock>& blocks,
                                std::uint64_t offset) noexcept;

[[nodiscard]] std::uint64_t lineStartOffset(QByteArrayView src, std::uint64_t offset) noexcept;
[[nodiscard]] QByteArray leadingIndentAt(QByteArrayView src, std::uint64_t offset);
[[nodiscard]] QByteArray detectEol(QByteArrayView src);

[[nodiscard]] std::optional<EnclosingFuncInfo> findEnclosingFunction(
    QByteArrayView src,
    const std::vector<Token>& toks,
    const std::vector<BraceBlock>& blocks,
    ByteRange selection);

void collectFunctionParams(const std::vector<Token>& toks,
                           const EnclosingFuncInfo& fn,
                           std::vector<VarDecl>* outVars,
                           bool isCpp = true);

void collectLocalDeclsInRange(const std::vector<Token>& toks,
                              const std::vector<BraceBlock>& blocks,
                              std::uint64_t rangeBegin,
                              std::uint64_t rangeEnd,
                              int requiredVisibleAtBlock,
                              std::vector<VarDecl>* outVars,
                              bool isCpp = true);

}  // namespace gridlock::core::refactor::extract_detail
