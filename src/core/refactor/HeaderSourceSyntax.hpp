/**
 * @file HeaderSourceSyntax.hpp
 * @brief Internal C/C++ function/method declaration and scope parsing helpers for HeaderSourceMover.
 */

#pragma once

#include "ExtractRefactorSyntax.hpp"

#include <QByteArray>
#include <QByteArrayView>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace gridlock::core::refactor::header_source_detail {

enum class ScopeKind : std::uint8_t {
  Global,
  Namespace,
  ClassOrStruct,
};

struct ScopeEntry {
  ScopeKind kind = ScopeKind::Global;
  QString name;
  int blockIdx = -1;
  bool isTemplate = false;
};

struct ParsedFunction {
  bool isDefinition = false;
  bool isTemplate = false;
  bool inClassTemplate = false;
  bool isConsteval = false;
  bool isPureOrDefaulted = false;
  bool hasInlineSpecifier = false;
  bool hasStaticSpecifier = false;
  bool hasConstexprSpecifier = false;
  bool isDestructor = false;
  bool isConstructor = false;
  bool isConstMethod = false;
  QString refQualifier;
  QStringList enclosingNamespaces;
  QStringList enclosingClasses;
  QStringList explicitQualifiers;
  QString unqualifiedName;
  QStringList normalizedParamTypes;

  size_t stmtStartTok = 0;
  size_t nameStartTok = 0;
  size_t openParenTok = 0;
  size_t closeParenTok = 0;
  size_t declEndTok = 0;  ///< Token before `{`, `:`, or `;`.
  std::optional<size_t> initColonTok;
  std::optional<size_t> inlineSpecTok;
  std::optional<int> bodyBlockIdx;

  std::uint64_t declStartByte = 0;
  std::uint64_t semiByte = 0;
  std::uint64_t bodyOpenByte = 0;
  std::uint64_t defEndByte = 0;
};

[[nodiscard]] bool isDeclOnlyLeadingSpec(const QString& w);
[[nodiscard]] bool isDeclOnlyTrailingSpec(const QString& w);
[[nodiscard]] bool isAtLineStart(QByteArrayView src, std::uint64_t offset) noexcept;

[[nodiscard]] QByteArray stripDefaultArgsFromParams(QByteArrayView src,
                                                    const std::vector<extract_detail::Token>& toks,
                                                    size_t openParen,
                                                    size_t closeParen);

void collectFunctionsInScope(QByteArrayView src,
                             const std::vector<extract_detail::Token>& toks,
                             const std::vector<extract_detail::BraceBlock>& blocks,
                             size_t rangeStartTok,
                             size_t rangeEndTok,
                             std::vector<ScopeEntry>& scopes,
                             std::vector<ParsedFunction>* outFns,
                             std::vector<std::pair<QStringList, int>>* outNamespaces);

}  // namespace gridlock::core::refactor::header_source_detail
