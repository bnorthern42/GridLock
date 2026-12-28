/**
 * @file LanguageAstOutlineProviders.cpp
 * @brief Built-in `ILanguageAstOutlineProvider` adapters for C/C++/Fortran, Rust, Zig, Odin,
 *        and Assembly, `LanguageAstOutlineRegistry`, and `TreeSitterService` static outline/fold dispatch.
 */

#include "LanguageAstOutlineProvider.hpp"
#include "TreeSitterService.hpp"

#include "core/refactor/asm/AsmParser.hpp"
#include "core/refactor/odin/OdinParser.hpp"
#include "core/refactor/rust/RustParser.hpp"
#include "core/refactor/zig/ZigParser.hpp"

#include <algorithm>
#include <cctype>
#include <set>
#include <utility>

namespace gridlock::services::editor {

namespace {

using core::editor::AstByteRange;
using core::editor::AstSymbol;
using core::editor::AstSymbolKind;
using core::editor::FoldRangeEngine;
using core::editor::FoldSourceLanguage;
using core::editor::FoldSpan;
using core::editor::FoldSpanKind;
using core::editor::PieceTable;
using core::editor::StickyScopeKind;
using core::editor::StickyScopeRange;
using core::editor::StickyScopeResolver;
using core::refactor::AsmDialect;
using core::refactor::ast::AstArena;
using core::refactor::ast::AstNode;
using core::refactor::ast::AstNodeKind;
using core::refactor::ast::NodeId;
using core::refactor::ast::SyntaxSpan;

constexpr size_t kMaxOutlineParseBytes = 2u * 1024u * 1024u;
constexpr size_t kMaxFoldDepth = 64u;
constexpr size_t kMaxAncestorDepth = 128u;
constexpr size_t kMaxFoldSpans = 65536u;

[[nodiscard]] std::string toLowerAscii(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
  return out;
}

[[nodiscard]] size_t clampByte(size_t off, size_t maxBytes) noexcept {
  return (std::min)(off, maxBytes);
}

[[nodiscard]] size_t byteToLine0(const PieceTable& table, size_t byteOff) noexcept {
  if (table.line_count() == 0u) return 0u;
  const size_t ln = table.offset_to_point(clampByte(byteOff, table.byte_length())).line;
  return (std::min)(ln, table.line_count() - 1u);
}

[[nodiscard]] size_t spanEndLine0(const PieceTable& table, SyntaxSpan span) noexcept {
  if (table.line_count() == 0u) return 0u;
  const size_t endOff = clampByte(static_cast<size_t>(span.end), table.byte_length());
  if (endOff == 0u) return 0u;
  const size_t probe = (endOff > static_cast<size_t>(span.start)) ? (endOff - 1u) : endOff;
  return byteToLine0(table, probe);
}

[[nodiscard]] bool isIdentByte(unsigned char c) noexcept {
  return std::isalnum(c) != 0 || c == '_';
}

void pushMonotonicRange(std::vector<AstByteRange>& chain,
                        size_t start,
                        size_t end,
                        std::string_view kind,
                        size_t totalBytes) {
  if (chain.size() >= kMaxAncestorDepth) return;
  const size_t s = clampByte(start, totalBytes);
  const size_t e = clampByte(end, totalBytes);
  if (e <= s) return;
  if (!chain.empty()) {
    const auto& prev = chain.back();
    if (s > prev.start_byte || e < prev.end_byte || (s == prev.start_byte && e == prev.end_byte)) return;
  }
  chain.push_back(AstByteRange{s, e, std::string(kind)});
}

void pushIdentAncestor(std::vector<AstByteRange>& chain,
                       std::string_view utf8Text,
                       size_t pos,
                       size_t total) {
  if (utf8Text.empty()) return;
  size_t probe = (pos < utf8Text.size()) ? pos : (utf8Text.size() - 1u);
  if (!isIdentByte(static_cast<unsigned char>(utf8Text[probe])) && probe > 0u &&
      isIdentByte(static_cast<unsigned char>(utf8Text[probe - 1u]))) {
    --probe;
  }
  if (!isIdentByte(static_cast<unsigned char>(utf8Text[probe]))) return;
  size_t s = probe;
  while (s > 0u && isIdentByte(static_cast<unsigned char>(utf8Text[s - 1u]))) --s;
  size_t e = probe + 1u;
  while (e < utf8Text.size() && isIdentByte(static_cast<unsigned char>(utf8Text[e]))) ++e;
  pushMonotonicRange(chain, s, e, "identifier", total);
}

void pushSymbol(std::vector<AstSymbol>& out,
                const PieceTable& table,
                std::string name,
                AstSymbolKind kind,
                SyntaxSpan nameSpan,
                SyntaxSpan fullSpan) {
  if (name.empty()) return;
  const size_t ln = byteToLine0(
      table, static_cast<size_t>(!nameSpan.isEmpty() ? nameSpan.start : fullSpan.start));
  out.push_back(AstSymbol{std::move(name), kind, ln, static_cast<size_t>(fullSpan.start),
                          static_cast<size_t>(fullSpan.end)});
}

void pushScope(std::vector<StickyScopeRange>& scopes,
               const PieceTable& table,
               StickyScopeKind kind,
               SyntaxSpan span,
               std::string_view nodeKind) {
  scopes.push_back(StickyScopeRange{
      kind, byteToLine0(table, static_cast<size_t>(span.start)), spanEndLine0(table, span),
      std::string(nodeKind)});
}

void pushFold(std::vector<FoldSpan>& spans,
              const PieceTable& table,
              SyntaxSpan span,
              FoldSpanKind kind) {
  spans.push_back(FoldSpan{byteToLine0(table, static_cast<size_t>(span.start)),
                           spanEndLine0(table, span), 0u, kind, false});
}

[[nodiscard]] std::string_view arenaNodeKindName(AstNodeKind kind) noexcept {
  switch (kind) {
    case AstNodeKind::Module: return "module";
    case AstNodeKind::Import: return "import";
    case AstNodeKind::FnDecl: return "function_definition";
    case AstNodeKind::Param: return "parameter";
    case AstNodeKind::StructDecl: return "struct_specifier";
    case AstNodeKind::EnumDecl: return "enum_specifier";
    case AstNodeKind::Field: return "field_declaration";
    case AstNodeKind::ImplOrBlock: return "impl_item";
    case AstNodeKind::VarDecl: return "var_declaration";
    case AstNodeKind::ConstDecl: return "const_declaration";
    case AstNodeKind::Block: return "compound_statement";
    case AstNodeKind::IfStmt: return "if_statement";
    case AstNodeKind::SwitchMatchStmt: return "match_statement";
    case AstNodeKind::ForStmt: return "for_statement";
    case AstNodeKind::WhileStmt: return "while_statement";
    case AstNodeKind::ReturnStmt: return "return_statement";
    case AstNodeKind::CallExpr: return "call_expression";
    case AstNodeKind::MemberExpr: return "member_expression";
    case AstNodeKind::AssignExpr: return "assignment_expression";
    case AstNodeKind::IdentExpr: return "identifier";
    case AstNodeKind::UnaryExpr: return "unary_expression";
    case AstNodeKind::BinaryExpr: return "binary_expression";
    case AstNodeKind::Literal: return "literal";
    default: return "syntax_node";
  }
}

[[nodiscard]] std::vector<AstByteRange> ancestorsFromArena(const PieceTable& table,
                                                           std::string_view utf8Text,
                                                           const AstArena& arena,
                                                           NodeId rootNode,
                                                           size_t byteOffset) {
  std::vector<AstByteRange> chain;
  const size_t total = table.byte_length();
  if (total == 0u) return chain;
  const size_t pos = clampByte(byteOffset, total);
  pushIdentAncestor(chain, utf8Text, pos, total);

  if (!arena.empty() && arena.isValid(rootNode)) {
    const size_t qStart = (pos < total) ? pos : (total - 1u);
    const SyntaxSpan qSpan{static_cast<uint64_t>(qStart),
                           static_cast<uint64_t>((std::min)(qStart + 1u, total)), 0u, 0u};
    NodeId cur = arena.findDeepestContaining(qSpan, rootNode);
    for (size_t hops = 0u; arena.isValid(cur) && hops < kMaxAncestorDepth; ++hops) {
      const AstNode& n = arena.node(cur);
      if (n.span.end > n.span.start) {
        pushMonotonicRange(chain, static_cast<size_t>(n.span.start),
                           static_cast<size_t>(n.span.end), arenaNodeKindName(n.kind), total);
      }
      if (n.parent == cur) break;
      cur = n.parent;
    }
  }
  pushMonotonicRange(chain, 0u, total, "translation_unit", total);
  return chain;
}

void collectArenaControlFoldsAndScopes(const PieceTable& table,
                                       const AstArena& arena,
                                       NodeId rootNode,
                                       std::vector<FoldSpan>* folds,
                                       std::vector<StickyScopeRange>* scopes) {
  if (arena.empty() || !arena.isValid(rootNode)) return;
  arena.walkPreOrder(rootNode, [&](const AstNode& n) {
    if (n.span.end <= n.span.start) return;
    const size_t startLn = byteToLine0(table, static_cast<size_t>(n.span.start));
    const size_t endLn = spanEndLine0(table, n.span);
    if (endLn <= startLn) return;

    if (folds != nullptr && folds->size() < kMaxFoldSpans) {
      if (n.kind == AstNodeKind::IfStmt || n.kind == AstNodeKind::SwitchMatchStmt ||
          n.kind == AstNodeKind::ForStmt || n.kind == AstNodeKind::WhileStmt) {
        folds->push_back(FoldSpan{startLn, endLn, 0u, FoldSpanKind::ControlFlow, false});
      } else if (n.kind == AstNodeKind::Block) {
        folds->push_back(FoldSpan{startLn, endLn, 0u, FoldSpanKind::Block, false});
      }
    }
    if (scopes != nullptr) {
      if (n.kind == AstNodeKind::ForStmt) {
        scopes->push_back(StickyScopeRange{StickyScopeKind::ForLoop, startLn, endLn, "for_statement"});
      } else if (n.kind == AstNodeKind::WhileStmt) {
        scopes->push_back(StickyScopeRange{StickyScopeKind::WhileLoop, startLn, endLn, "while_statement"});
      }
    }
  });
}

[[nodiscard]] std::vector<FoldSpan> finalizeFoldSpans(std::vector<FoldSpan> raw, size_t lineCount) {
  if (raw.empty() || lineCount < 2u) return {};
  const size_t maxLine = lineCount - 1u;
  std::vector<FoldSpan> valid;
  valid.reserve(raw.size());
  for (auto& s : raw) {
    if (s.start_line >= maxLine) continue;
    s.end_line = (std::min)(s.end_line, maxLine);
    if (s.end_line <= s.start_line) continue;
    valid.push_back(s);
    if (valid.size() >= kMaxFoldSpans) break;
  }
  std::sort(valid.begin(), valid.end(), [](const FoldSpan& a, const FoldSpan& b) {
    if (a.start_line != b.start_line) return a.start_line < b.start_line;
    if (a.end_line != b.end_line) return a.end_line > b.end_line;
    return static_cast<int>(a.kind) < static_cast<int>(b.kind);
  });
  std::vector<FoldSpan> deduped;
  deduped.reserve(valid.size());
  for (const auto& s : valid) {
    if (!deduped.empty() && deduped.back().start_line == s.start_line) continue;
    deduped.push_back(s);
  }
  std::vector<size_t> activeEnds;
  activeEnds.reserve(16u);
  for (auto& s : deduped) {
    while (!activeEnds.empty() && s.start_line > activeEnds.back()) activeEnds.pop_back();
    s.depth = (std::min)(activeEnds.size(), kMaxFoldDepth);
    activeEnds.push_back(s.end_line);
  }
  return deduped;
}

[[nodiscard]] std::vector<StickyScopeRange> finalizeScopes(std::vector<StickyScopeRange> raw,
                                                           size_t lineCount) {
  if (raw.empty() || lineCount < 2u) return {};
  const size_t maxLine = lineCount - 1u;
  std::vector<StickyScopeRange> valid;
  valid.reserve(raw.size());
  for (auto& sc : raw) {
    if (sc.start_line >= maxLine) continue;
    sc.end_line = (std::min)(sc.end_line, maxLine);
    if (sc.end_line <= sc.start_line) continue;
    valid.push_back(std::move(sc));
  }
  std::sort(valid.begin(), valid.end(), [](const StickyScopeRange& a, const StickyScopeRange& b) {
    if (a.start_line != b.start_line) return a.start_line < b.start_line;
    return a.end_line > b.end_line;
  });
  valid.erase(std::unique(valid.begin(), valid.end(),
                          [](const StickyScopeRange& a, const StickyScopeRange& b) {
                            return a.start_line == b.start_line && a.end_line == b.end_line;
                          }),
              valid.end());
  return valid;
}

void sortAndDedupeSymbols(std::vector<AstSymbol>& syms, size_t totalBytes, size_t lineCount) {
  if (syms.empty()) return;
  for (auto& s : syms) {
    s.start_byte = clampByte(s.start_byte, totalBytes);
    s.end_byte = (std::max)(s.start_byte, clampByte(s.end_byte, totalBytes));
    s.line = (lineCount > 0u) ? (std::min)(s.line, lineCount - 1u) : 0u;
  }
  std::sort(syms.begin(), syms.end(), [](const AstSymbol& a, const AstSymbol& b) {
    if (a.start_byte != b.start_byte) return a.start_byte < b.start_byte;
    if (a.line != b.line) return a.line < b.line;
    return a.name < b.name;
  });
  syms.erase(std::unique(syms.begin(), syms.end(),
                         [](const AstSymbol& a, const AstSymbol& b) {
                           return a.name == b.name && a.line == b.line &&
                                  a.start_byte == b.start_byte;
                         }),
             syms.end());
}

// ---------------------------------------------------------------------------
// 1. Built-in C / C++ / Fortran Provider
// ---------------------------------------------------------------------------
class CppFortranOutlineProvider final : public ILanguageAstOutlineProvider {
 public:
  std::vector<std::string_view> languageIds() const override {
    return {"c", "cpp", "c++", "fortran", "cuda", "hip"};
  }
  std::vector<AstSymbol> extractSymbols(const PieceTable& table, std::string_view,
                                        std::string_view, std::string_view) const override {
    return core::editor::extract_ast_symbols(table);
  }
  std::vector<StickyScopeRange> extractScopes(const PieceTable& table, std::string_view,
                                              std::string_view, std::string_view) const override {
    return StickyScopeResolver::extract_scopes(table);
  }
  std::vector<FoldSpan> extractFoldSpans(const PieceTable& table, std::string_view,
                                         std::string_view languageId,
                                         std::string_view) const override {
    const FoldSourceLanguage fl = (toLowerAscii(languageId) == "fortran")
                                      ? FoldSourceLanguage::Fortran
                                      : FoldSourceLanguage::Cpp;
    return FoldRangeEngine::extract(table, fl);
  }
  std::vector<AstByteRange> ancestorsAtByteOffset(const PieceTable& table, std::string_view,
                                                  size_t byteOffset, std::string_view,
                                                  std::string_view) const override {
    return core::editor::ast_ancestors_at_byte_offset(table, byteOffset);
  }
};

// ---------------------------------------------------------------------------
// 2. Rust Provider (`RustParser`)
// ---------------------------------------------------------------------------
class RustOutlineProvider final : public ILanguageAstOutlineProvider {
 public:
  std::vector<std::string_view> languageIds() const override { return {"rust", "rs"}; }

  std::vector<AstSymbol> extractSymbols(const PieceTable& table, std::string_view utf8Text,
                                        std::string_view, std::string_view) const override {
    if (utf8Text.empty() || utf8Text.size() > kMaxOutlineParseBytes) return {};
    const auto parsed = core::refactor::rust::parseRustFile(utf8Text);
    std::vector<AstSymbol> out;
    for (const auto& fn : parsed.functions) {
      pushSymbol(out, table, fn.name,
                 fn.isMethod ? AstSymbolKind::Method : AstSymbolKind::Function, fn.nameSpan,
                 fn.fullSpan);
    }
    for (const auto& st : parsed.structs) {
      pushSymbol(out, table, st.name, AstSymbolKind::Struct, st.nameSpan, st.fullSpan);
    }
    for (const auto& imp : parsed.impls) {
      std::string label = imp.traitName.empty()
                              ? ("impl " + imp.targetTypeName)
                              : ("impl " + imp.traitName + " for " + imp.targetTypeName);
      if (label != "impl ") {
        pushSymbol(out, table, std::move(label), AstSymbolKind::Class, {}, imp.fullSpan);
      }
    }
    for (const auto& item : parsed.items) {
      const std::string_view kw = item.keywordSpan.slice(utf8Text);
      if (kw == "fn" || kw == "struct" || kw == "impl" || kw == "use") continue;
      AstSymbolKind kind = AstSymbolKind::Struct;
      if (kw == "mod") kind = AstSymbolKind::Namespace;
      else if (kw == "trait") kind = AstSymbolKind::Class;
      else if (kw != "enum" && kw != "const" && kw != "static" && kw != "type") continue;
      pushSymbol(out, table, item.name, kind, item.nameSpan, item.fullSpan);
    }
    sortAndDedupeSymbols(out, table.byte_length(), table.line_count());
    return out;
  }

  std::vector<StickyScopeRange> extractScopes(const PieceTable& table, std::string_view utf8Text,
                                              std::string_view, std::string_view) const override {
    if (utf8Text.empty() || utf8Text.size() > kMaxOutlineParseBytes) return {};
    const auto parsed = core::refactor::rust::parseRustFile(utf8Text);
    std::vector<StickyScopeRange> scopes;
    for (const auto& fn : parsed.functions) pushScope(scopes, table, StickyScopeKind::Function, fn.fullSpan, "function_definition");
    for (const auto& st : parsed.structs) pushScope(scopes, table, StickyScopeKind::Struct, st.fullSpan, "struct_specifier");
    for (const auto& imp : parsed.impls) pushScope(scopes, table, StickyScopeKind::Class, imp.fullSpan, "impl_item");
    for (const auto& item : parsed.items) {
      const std::string_view kw = item.keywordSpan.slice(utf8Text);
      if (kw == "mod") pushScope(scopes, table, StickyScopeKind::Namespace, item.fullSpan, "mod_item");
      else if (kw == "trait") pushScope(scopes, table, StickyScopeKind::Class, item.fullSpan, "trait_item");
      else if (kw == "enum") pushScope(scopes, table, StickyScopeKind::Struct, item.fullSpan, "enum_item");
    }
    collectArenaControlFoldsAndScopes(table, parsed.arena, parsed.moduleNode, nullptr, &scopes);
    return finalizeScopes(std::move(scopes), table.line_count());
  }

  std::vector<FoldSpan> extractFoldSpans(const PieceTable& table, std::string_view utf8Text,
                                         std::string_view, std::string_view) const override {
    if (utf8Text.empty() || utf8Text.size() > kMaxOutlineParseBytes) return {};
    const auto parsed = core::refactor::rust::parseRustFile(utf8Text);
    std::vector<FoldSpan> spans;
    for (const auto& fn : parsed.functions) pushFold(spans, table, fn.fullSpan, FoldSpanKind::Function);
    for (const auto& st : parsed.structs) pushFold(spans, table, st.fullSpan, FoldSpanKind::ClassOrStruct);
    for (const auto& imp : parsed.impls) pushFold(spans, table, imp.fullSpan, FoldSpanKind::ClassOrStruct);
    for (const auto& item : parsed.items) {
      const std::string_view kw = item.keywordSpan.slice(utf8Text);
      if (kw == "mod") pushFold(spans, table, item.fullSpan, FoldSpanKind::Namespace);
      else if (kw == "trait" || kw == "enum") pushFold(spans, table, item.fullSpan, FoldSpanKind::ClassOrStruct);
    }
    collectArenaControlFoldsAndScopes(table, parsed.arena, parsed.moduleNode, &spans, nullptr);
    return finalizeFoldSpans(std::move(spans), table.line_count());
  }

  std::vector<AstByteRange> ancestorsAtByteOffset(const PieceTable& table, std::string_view utf8Text,
                                                  size_t byteOffset, std::string_view,
                                                  std::string_view) const override {
    if (utf8Text.empty() || utf8Text.size() > kMaxOutlineParseBytes) return {};
    const auto parsed = core::refactor::rust::parseRustFile(utf8Text);
    return ancestorsFromArena(table, utf8Text, parsed.arena, parsed.moduleNode, byteOffset);
  }
};

// ---------------------------------------------------------------------------
// 3. Zig Provider (`ZigParser`)
// ---------------------------------------------------------------------------
class ZigOutlineProvider final : public ILanguageAstOutlineProvider {
 public:
  std::vector<std::string_view> languageIds() const override { return {"zig", "zon"}; }

  std::vector<AstSymbol> extractSymbols(const PieceTable& table, std::string_view utf8Text,
                                        std::string_view, std::string_view) const override {
    if (utf8Text.empty() || utf8Text.size() > kMaxOutlineParseBytes) return {};
    const auto parsed = core::refactor::zig::parseZigFile(utf8Text);
    std::vector<AstSymbol> out;
    std::set<std::pair<std::string, size_t>> seenContainers;
    for (const auto& fn : parsed.functions) {
      pushSymbol(out, table, fn.name,
                 fn.isMethod ? AstSymbolKind::Method : AstSymbolKind::Function, fn.nameSpan,
                 fn.fullSpan);
    }
    for (const auto& c : parsed.containers) {
      const size_t ln = byteToLine0(
          table, static_cast<size_t>(!c.nameSpan.isEmpty() ? c.nameSpan.start : c.fullSpan.start));
      seenContainers.insert({c.name, ln});
      pushSymbol(out, table, c.name, AstSymbolKind::Struct, c.nameSpan, c.fullSpan);
    }
    for (const auto& t : parsed.tests) {
      const std::string label = t.name.empty() ? std::string("test") : ("test " + t.name);
      pushSymbol(out, table, label, AstSymbolKind::Function, {}, t.fullSpan);
    }
    for (const auto& d : parsed.decls) {
      if (d.kind != AstNodeKind::ConstDecl && d.kind != AstNodeKind::VarDecl) continue;
      const size_t ln = byteToLine0(
          table, static_cast<size_t>(!d.nameSpan.isEmpty() ? d.nameSpan.start : d.fullSpan.start));
      if (seenContainers.count({d.name, ln}) > 0u) continue;
      pushSymbol(out, table, d.name, AstSymbolKind::Struct, d.nameSpan, d.fullSpan);
    }
    sortAndDedupeSymbols(out, table.byte_length(), table.line_count());
    return out;
  }

  std::vector<StickyScopeRange> extractScopes(const PieceTable& table, std::string_view utf8Text,
                                              std::string_view, std::string_view) const override {
    if (utf8Text.empty() || utf8Text.size() > kMaxOutlineParseBytes) return {};
    const auto parsed = core::refactor::zig::parseZigFile(utf8Text);
    std::vector<StickyScopeRange> scopes;
    for (const auto& c : parsed.containers) pushScope(scopes, table, StickyScopeKind::Struct, c.fullSpan, "struct_specifier");
    for (const auto& fn : parsed.functions) pushScope(scopes, table, StickyScopeKind::Function, fn.fullSpan, "function_definition");
    for (const auto& t : parsed.tests) pushScope(scopes, table, StickyScopeKind::Function, t.fullSpan, "test_declaration");
    collectArenaControlFoldsAndScopes(table, parsed.arena, parsed.moduleNode, nullptr, &scopes);
    return finalizeScopes(std::move(scopes), table.line_count());
  }

  std::vector<FoldSpan> extractFoldSpans(const PieceTable& table, std::string_view utf8Text,
                                         std::string_view, std::string_view) const override {
    if (utf8Text.empty() || utf8Text.size() > kMaxOutlineParseBytes) return {};
    const auto parsed = core::refactor::zig::parseZigFile(utf8Text);
    std::vector<FoldSpan> spans;
    for (const auto& c : parsed.containers) pushFold(spans, table, c.fullSpan, FoldSpanKind::ClassOrStruct);
    for (const auto& fn : parsed.functions) pushFold(spans, table, fn.fullSpan, FoldSpanKind::Function);
    for (const auto& t : parsed.tests) pushFold(spans, table, t.fullSpan, FoldSpanKind::Function);
    collectArenaControlFoldsAndScopes(table, parsed.arena, parsed.moduleNode, &spans, nullptr);
    return finalizeFoldSpans(std::move(spans), table.line_count());
  }

  std::vector<AstByteRange> ancestorsAtByteOffset(const PieceTable& table, std::string_view utf8Text,
                                                  size_t byteOffset, std::string_view,
                                                  std::string_view) const override {
    if (utf8Text.empty() || utf8Text.size() > kMaxOutlineParseBytes) return {};
    const auto parsed = core::refactor::zig::parseZigFile(utf8Text);
    return ancestorsFromArena(table, utf8Text, parsed.arena, parsed.moduleNode, byteOffset);
  }
};

// ---------------------------------------------------------------------------
// 4. Odin Provider (`OdinParser`)
// ---------------------------------------------------------------------------
class OdinOutlineProvider final : public ILanguageAstOutlineProvider {
 public:
  std::vector<std::string_view> languageIds() const override { return {"odin"}; }

  std::vector<AstSymbol> extractSymbols(const PieceTable& table, std::string_view utf8Text,
                                        std::string_view, std::string_view) const override {
    if (utf8Text.empty() || utf8Text.size() > kMaxOutlineParseBytes) return {};
    const auto parsed = core::refactor::odin::parseOdinFile(utf8Text);
    std::vector<AstSymbol> out;
    std::set<std::pair<std::string, size_t>> seen;
    if (!parsed.packageName.empty() && !parsed.packageSpan.isEmpty()) {
      pushSymbol(out, table, parsed.packageName, AstSymbolKind::Namespace, {}, parsed.packageSpan);
    }
    for (const auto& p : parsed.procs) {
      const size_t ln = byteToLine0(
          table, static_cast<size_t>(!p.nameSpan.isEmpty() ? p.nameSpan.start : p.fullSpan.start));
      seen.insert({p.name, ln});
      pushSymbol(out, table, p.name, AstSymbolKind::Function, p.nameSpan, p.fullSpan);
    }
    for (const auto& ty : parsed.structs) {
      const size_t ln = byteToLine0(
          table, static_cast<size_t>(!ty.nameSpan.isEmpty() ? ty.nameSpan.start : ty.fullSpan.start));
      seen.insert({ty.name, ln});
      pushSymbol(out, table, ty.name, AstSymbolKind::Struct, ty.nameSpan, ty.fullSpan);
    }
    for (const auto& d : parsed.decls) {
      const size_t ln = byteToLine0(
          table, static_cast<size_t>(!d.nameSpan.isEmpty() ? d.nameSpan.start : d.fullSpan.start));
      if (seen.count({d.name, ln}) > 0u) continue;
      pushSymbol(out, table, d.name, AstSymbolKind::Struct, d.nameSpan, d.fullSpan);
    }
    sortAndDedupeSymbols(out, table.byte_length(), table.line_count());
    return out;
  }

  std::vector<StickyScopeRange> extractScopes(const PieceTable& table, std::string_view utf8Text,
                                              std::string_view, std::string_view) const override {
    if (utf8Text.empty() || utf8Text.size() > kMaxOutlineParseBytes) return {};
    const auto parsed = core::refactor::odin::parseOdinFile(utf8Text);
    std::vector<StickyScopeRange> scopes;
    for (const auto& p : parsed.procs) pushScope(scopes, table, StickyScopeKind::Function, p.fullSpan, "proc_declaration");
    for (const auto& ty : parsed.structs) pushScope(scopes, table, StickyScopeKind::Struct, ty.fullSpan, "type_declaration");
    collectArenaControlFoldsAndScopes(table, parsed.arena, parsed.moduleNode, nullptr, &scopes);
    return finalizeScopes(std::move(scopes), table.line_count());
  }

  std::vector<FoldSpan> extractFoldSpans(const PieceTable& table, std::string_view utf8Text,
                                         std::string_view, std::string_view) const override {
    if (utf8Text.empty() || utf8Text.size() > kMaxOutlineParseBytes) return {};
    const auto parsed = core::refactor::odin::parseOdinFile(utf8Text);
    std::vector<FoldSpan> spans;
    for (const auto& p : parsed.procs) pushFold(spans, table, p.fullSpan, FoldSpanKind::Function);
    for (const auto& ty : parsed.structs) pushFold(spans, table, ty.fullSpan, FoldSpanKind::ClassOrStruct);
    collectArenaControlFoldsAndScopes(table, parsed.arena, parsed.moduleNode, &spans, nullptr);
    return finalizeFoldSpans(std::move(spans), table.line_count());
  }

  std::vector<AstByteRange> ancestorsAtByteOffset(const PieceTable& table, std::string_view utf8Text,
                                                  size_t byteOffset, std::string_view,
                                                  std::string_view) const override {
    if (utf8Text.empty() || utf8Text.size() > kMaxOutlineParseBytes) return {};
    const auto parsed = core::refactor::odin::parseOdinFile(utf8Text);
    return ancestorsFromArena(table, utf8Text, parsed.arena, parsed.moduleNode, byteOffset);
  }
};

// ---------------------------------------------------------------------------
// 5. Assembly Provider (`AsmParser` for NASM + GAS x86-64/AArch64/ARM32)
// ---------------------------------------------------------------------------
class AsmOutlineProvider final : public ILanguageAstOutlineProvider {
 public:
  std::vector<std::string_view> languageIds() const override {
    return {"assembly", "asm", "nasm"};
  }

  static AsmDialect inferDialect(std::string_view languageId, std::string_view utf8Text) noexcept {
    if (toLowerAscii(languageId) == "nasm") return AsmDialect::X86NasmMasm;
    if (utf8Text.find("%macro") != std::string_view::npos ||
        utf8Text.find("section .text") != std::string_view::npos ||
        utf8Text.find("bits 64") != std::string_view::npos ||
        utf8Text.find("default rel") != std::string_view::npos) {
      return AsmDialect::X86NasmMasm;
    }
    if (utf8Text.find(".syntax unified") != std::string_view::npos ||
        utf8Text.find(".thumb") != std::string_view::npos) {
      return AsmDialect::Arm32Gas;
    }
    if (utf8Text.find("x29") != std::string_view::npos ||
        utf8Text.find("x30") != std::string_view::npos ||
        utf8Text.find(":lo12:") != std::string_view::npos) {
      return AsmDialect::AArch64Gas;
    }
    return AsmDialect::X86Gas;
  }

  static std::pair<size_t, size_t> lineSpanBytes(const PieceTable& table, size_t startLine,
                                                 size_t endLine) noexcept {
    if (table.line_count() == 0u) return {0u, 0u};
    const size_t sLn = (std::min)(startLine, table.line_count() - 1u);
    const size_t eLn = (std::min)((std::max)(sLn, endLine), table.line_count() - 1u);
    return {table.line_range(sLn).start_byte, table.line_range(eLn).end_byte};
  }

  std::vector<AstSymbol> extractSymbols(const PieceTable& table, std::string_view utf8Text,
                                        std::string_view languageId,
                                        std::string_view) const override {
    if (utf8Text.empty() || utf8Text.size() > kMaxOutlineParseBytes) return {};
    const auto prog = core::refactor::asm_engine::parseAsm(utf8Text, inferDialect(languageId, utf8Text));
    std::vector<AstSymbol> out;
    std::set<std::pair<std::string, size_t>> seenLabels;

    for (const auto& sec : prog.sections) {
      if (sec.name.empty() || sec.span.isEmpty()) continue;
      const auto [sb, eb] = lineSpanBytes(table, sec.startLine, sec.endLine);
      out.push_back(AstSymbol{sec.name, AstSymbolKind::Namespace, sec.startLine, sb, eb});
    }
    for (const auto& r : prog.routines) {
      if (r.name.empty()) continue;
      seenLabels.insert({r.name, static_cast<size_t>(r.startLine)});
      const auto [sb, eb] = lineSpanBytes(table, r.startLine, r.endLine);
      out.push_back(AstSymbol{r.name, AstSymbolKind::Function, r.startLine, sb, eb});
    }
    for (const auto& lbl : prog.labels) {
      if (lbl.kind != core::refactor::asm_engine::AsmLabelKind::Global || lbl.name.empty()) continue;
      if (seenLabels.count({lbl.name, static_cast<size_t>(lbl.lineIndex)}) > 0u) continue;
      out.push_back(AstSymbol{lbl.name, AstSymbolKind::Function, lbl.lineIndex,
                              static_cast<size_t>(lbl.span.start),
                              static_cast<size_t>(lbl.span.end)});
    }
    for (const auto& mac : prog.macros) {
      if (mac.name.empty()) continue;
      const auto [sb, eb] = lineSpanBytes(table, mac.startLine, mac.endLine);
      out.push_back(AstSymbol{mac.name, AstSymbolKind::Function, mac.startLine, sb, eb});
    }
    sortAndDedupeSymbols(out, table.byte_length(), table.line_count());
    return out;
  }

  std::vector<StickyScopeRange> extractScopes(const PieceTable& table, std::string_view utf8Text,
                                              std::string_view languageId,
                                              std::string_view) const override {
    if (utf8Text.empty() || utf8Text.size() > kMaxOutlineParseBytes) return {};
    const auto prog = core::refactor::asm_engine::parseAsm(utf8Text, inferDialect(languageId, utf8Text));
    std::vector<StickyScopeRange> scopes;
    for (const auto& sec : prog.sections) {
      if (!sec.name.empty() && !sec.span.isEmpty()) {
        scopes.push_back(StickyScopeRange{StickyScopeKind::Namespace, sec.startLine, sec.endLine, "section"});
      }
    }
    for (const auto& r : prog.routines) scopes.push_back(StickyScopeRange{StickyScopeKind::Function, r.startLine, r.endLine, "asm_routine"});
    for (const auto& mac : prog.macros) scopes.push_back(StickyScopeRange{StickyScopeKind::Function, mac.startLine, mac.endLine, "asm_macro"});
    return finalizeScopes(std::move(scopes), table.line_count());
  }

  std::vector<FoldSpan> extractFoldSpans(const PieceTable& table, std::string_view utf8Text,
                                         std::string_view languageId,
                                         std::string_view) const override {
    if (utf8Text.empty() || utf8Text.size() > kMaxOutlineParseBytes) return {};
    const auto prog = core::refactor::asm_engine::parseAsm(utf8Text, inferDialect(languageId, utf8Text));
    std::vector<FoldSpan> spans;
    for (const auto& r : prog.routines) {
      if (r.endLine > r.startLine) spans.push_back(FoldSpan{r.startLine, r.endLine, 0u, FoldSpanKind::Function, false});
    }
    for (const auto& mac : prog.macros) {
      if (mac.endLine > mac.startLine) spans.push_back(FoldSpan{mac.startLine, mac.endLine, 0u, FoldSpanKind::Region, false});
    }
    for (const auto& sec : prog.sections) {
      if (!sec.span.isEmpty() && sec.endLine > sec.startLine) {
        spans.push_back(FoldSpan{sec.startLine, sec.endLine, 0u, FoldSpanKind::Namespace, false});
      }
    }
    return finalizeFoldSpans(std::move(spans), table.line_count());
  }

  std::vector<AstByteRange> ancestorsAtByteOffset(const PieceTable& table, std::string_view utf8Text,
                                                  size_t byteOffset, std::string_view languageId,
                                                  std::string_view) const override {
    std::vector<AstByteRange> chain;
    const size_t total = table.byte_length();
    if (total == 0u || utf8Text.size() > kMaxOutlineParseBytes) return chain;
    const size_t pos = clampByte(byteOffset, total);
    const size_t line0 = byteToLine0(table, pos);
    pushIdentAncestor(chain, utf8Text, pos, total);

    const auto lr = table.line_range(line0);
    pushMonotonicRange(chain, lr.start_byte, lr.content_end_byte, "asm_statement", total);

    const auto prog = core::refactor::asm_engine::parseAsm(utf8Text, inferDialect(languageId, utf8Text));
    if (const auto rIdx = prog.routineAtLine(static_cast<uint32_t>(line0)); rIdx.has_value()) {
      const auto& r = prog.routines[*rIdx];
      const auto [sb, eb] = lineSpanBytes(table, r.startLine, r.endLine);
      pushMonotonicRange(chain, sb, eb, "asm_routine", total);
    }
    for (const auto& mac : prog.macros) {
      if (line0 >= mac.startLine && line0 <= mac.endLine) {
        const auto [sb, eb] = lineSpanBytes(table, mac.startLine, mac.endLine);
        pushMonotonicRange(chain, sb, eb, "asm_macro", total);
        break;
      }
    }
    for (const auto& sec : prog.sections) {
      if (!sec.span.isEmpty() && line0 >= sec.startLine && line0 <= sec.endLine) {
        const auto [sb, eb] = lineSpanBytes(table, sec.startLine, sec.endLine);
        pushMonotonicRange(chain, sb, eb, "section", total);
        break;
      }
    }
    pushMonotonicRange(chain, 0u, total, "translation_unit", total);
    return chain;
  }
};

}  // namespace

bool ILanguageAstOutlineProvider::matches(std::string_view,
                                          std::string_view languageId) const {
  const std::string needle = toLowerAscii(languageId);
  if (needle.empty()) return false;
  for (const std::string_view id : languageIds()) {
    if (toLowerAscii(id) == needle) return true;
  }
  return false;
}

std::vector<AstByteRange> ILanguageAstOutlineProvider::ancestorsAtByteOffset(
    const PieceTable& table,
    std::string_view utf8Text,
    size_t byteOffset,
    std::string_view languageId,
    std::string_view filePath) const {
  std::vector<AstByteRange> chain;
  const size_t total = table.byte_length();
  if (total == 0u) return chain;
  const size_t pos = clampByte(byteOffset, total);
  pushIdentAncestor(chain, utf8Text, pos, total);

  std::vector<AstSymbol> syms = extractSymbols(table, utf8Text, languageId, filePath);
  std::vector<const AstSymbol*> enclosing;
  for (const auto& s : syms) {
    if (s.end_byte > s.start_byte && pos >= s.start_byte && pos <= s.end_byte) {
      enclosing.push_back(&s);
    }
  }
  std::sort(enclosing.begin(), enclosing.end(), [](const AstSymbol* a, const AstSymbol* b) {
    return (a->end_byte - a->start_byte) < (b->end_byte - b->start_byte);
  });
  for (const AstSymbol* s : enclosing) {
    pushMonotonicRange(chain, s->start_byte, s->end_byte, "symbol", total);
  }
  pushMonotonicRange(chain, 0u, total, "translation_unit", total);
  return chain;
}

LanguageAstOutlineRegistry& LanguageAstOutlineRegistry::instance() {
  static LanguageAstOutlineRegistry reg;
  return reg;
}

LanguageAstOutlineRegistry::LanguageAstOutlineRegistry() { registerBuiltinProviders(); }

void LanguageAstOutlineRegistry::registerBuiltinProviders() {
  extern std::shared_ptr<const ILanguageAstOutlineProvider> makeMakefileAstOutlineProvider();
  extern std::shared_ptr<const ILanguageAstOutlineProvider> makeOrgAstOutlineProvider();
  m_providers.push_back(std::make_shared<CppFortranOutlineProvider>());
  m_providers.push_back(std::make_shared<RustOutlineProvider>());
  m_providers.push_back(std::make_shared<ZigOutlineProvider>());
  m_providers.push_back(std::make_shared<OdinOutlineProvider>());
  m_providers.push_back(std::make_shared<AsmOutlineProvider>());
  m_providers.push_back(makeMakefileAstOutlineProvider());
  m_providers.push_back(makeOrgAstOutlineProvider());
}

void LanguageAstOutlineRegistry::registerProvider(
    std::shared_ptr<const ILanguageAstOutlineProvider> provider) {
  if (!provider) return;
  std::scoped_lock lock(m_mutex);
  m_providers.push_back(std::move(provider));
}

void LanguageAstOutlineRegistry::unregisterProvider(const ILanguageAstOutlineProvider* provider) {
  if (!provider) return;
  std::scoped_lock lock(m_mutex);
  m_providers.erase(
      std::remove_if(m_providers.begin(), m_providers.end(),
                     [provider](const auto& p) { return p.get() == provider; }),
      m_providers.end());
}

std::shared_ptr<const ILanguageAstOutlineProvider> LanguageAstOutlineRegistry::providerFor(
    std::string_view filePath,
    std::string_view languageId) const {
  if (filePath.empty() && languageId.empty()) return nullptr;
  std::scoped_lock lock(m_mutex);
  for (auto it = m_providers.rbegin(); it != m_providers.rend(); ++it) {
    if (*it && (*it)->matches(filePath, languageId)) return *it;
  }
  return nullptr;
}

std::shared_ptr<const ILanguageAstOutlineProvider> LanguageAstOutlineRegistry::providerForLanguageId(
    std::string_view languageId) const {
  return providerFor({}, languageId);
}

bool LanguageAstOutlineRegistry::hasProviderForLanguageId(std::string_view languageId) const {
  return providerForLanguageId(languageId) != nullptr;
}

// ---------------------------------------------------------------------------
// TreeSitterService Static Outline / Scope / Ancestor / Fold Dispatch
// ---------------------------------------------------------------------------

std::vector<AstSymbol> TreeSitterService::extractSymbols(const PieceTable& table,
                                                         EditorLanguage language,
                                                         std::string_view filePath) {
  const std::string_view langId = language_id(language);
  const auto provider = LanguageAstOutlineRegistry::instance().providerFor(filePath, langId);
  if (!provider) return {};
  const std::string utf8 = (filePath.empty() &&
                            (language == EditorLanguage::C || language == EditorLanguage::Cpp ||
                             language == EditorLanguage::Fortran))
                               ? std::string()
                               : table.text();
  return provider->extractSymbols(table, utf8, langId, filePath);
}

std::vector<AstByteRange> TreeSitterService::ancestorsAtByteOffset(const PieceTable& table,
                                                                   size_t byte_offset,
                                                                   EditorLanguage language,
                                                                   std::string_view filePath) {
  const std::string_view langId = language_id(language);
  const auto provider = LanguageAstOutlineRegistry::instance().providerFor(filePath, langId);
  if (!provider) return core::editor::ast_ancestors_at_byte_offset(table, byte_offset);
  const std::string utf8 = (filePath.empty() &&
                            (language == EditorLanguage::C || language == EditorLanguage::Cpp ||
                             language == EditorLanguage::Fortran))
                               ? std::string()
                               : table.text();
  return provider->ancestorsAtByteOffset(table, utf8, byte_offset, langId, filePath);
}

std::vector<StickyScopeRange> TreeSitterService::extractScopes(const PieceTable& table,
                                                               EditorLanguage language,
                                                               std::string_view filePath) {
  const std::string_view langId = language_id(language);
  const auto provider = LanguageAstOutlineRegistry::instance().providerFor(filePath, langId);
  if (!provider) return {};
  const std::string utf8 = (filePath.empty() &&
                            (language == EditorLanguage::C || language == EditorLanguage::Cpp ||
                             language == EditorLanguage::Fortran))
                               ? std::string()
                               : table.text();
  return provider->extractScopes(table, utf8, langId, filePath);
}

std::vector<FoldSpan> TreeSitterService::extractFoldSpans(const PieceTable& table,
                                                          EditorLanguage language,
                                                          std::string_view filePath) {
  const std::string_view langId = language_id(language);
  const auto provider = LanguageAstOutlineRegistry::instance().providerFor(filePath, langId);
  if (!provider) return {};
  const std::string utf8 = (filePath.empty() &&
                            (language == EditorLanguage::C || language == EditorLanguage::Cpp ||
                             language == EditorLanguage::Fortran))
                               ? std::string()
                               : table.text();
  return provider->extractFoldSpans(table, utf8, langId, filePath);
}

}  // namespace gridlock::services::editor
