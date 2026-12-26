/**
 * @file RustImportsAndVisibility.cpp
 * @brief AST-backed Rust `use` import organizer, qualified path import extraction,
 *        visibility cycling, `#[derive(...)]` toggling, and multi-line/single-line list toggling.
 */

#include "RustStructuralRefactors.hpp"

#include "../ast/CodeFormatHelpers.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <unordered_set>

namespace gridlock::core::refactor::rust {

using namespace gridlock::core::refactor::ast;

namespace {

[[nodiscard]] std::string_view trimSv(std::string_view s) noexcept {
  while (!s.empty() &&
         (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
    s.remove_prefix(1);
  }
  while (!s.empty() &&
         (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
    s.remove_suffix(1);
  }
  return s;
}

[[nodiscard]] std::string lineIndentAt(std::string_view src, std::uint64_t off) {
  std::uint64_t ls = (off <= src.size()) ? off : src.size();
  while (ls > 0 && src[ls - 1] != '\n') --ls;
  std::uint64_t p = ls;
  while (p < src.size() && (src[p] == ' ' || src[p] == '\t')) ++p;
  return std::string(src.substr(ls, p - ls));
}

[[nodiscard]] int classifyRustUseGroup(std::string_view path) noexcept {
  if (path.starts_with("std::") || path.starts_with("core::") || path.starts_with("alloc::") ||
      path == "std" || path == "core" || path == "alloc") {
    return 0;  // std / core / alloc
  }
  if (path.starts_with("crate::") || path.starts_with("super::") || path.starts_with("self::")) {
    return 2;  // local crate / super / self
  }
  return 1;  // external crates
}

void expandUseTree(std::string_view raw,
                   std::string_view prefix,
                   std::vector<std::string>& outLeafPaths) {
  const std::string_view s = trimSv(raw);
  if (s.empty()) return;
  const std::size_t lb = s.find('{');
  if (lb == std::string_view::npos) {
    outLeafPaths.push_back(prefix.empty() ? std::string(s)
                                          : (std::string(prefix) + "::" + std::string(s)));
    return;
  }
  const std::size_t rb = s.rfind('}');
  if (rb == std::string_view::npos || rb <= lb) return;
  std::string_view head = trimSv(s.substr(0, lb));
  while (head.ends_with(':')) head.remove_suffix(1);
  const std::string nextPrefix =
      prefix.empty() ? std::string(head)
                     : (head.empty() ? std::string(prefix)
                                     : (std::string(prefix) + "::" + std::string(head)));
  const std::string_view inner = s.substr(lb + 1, rb - lb - 1);
  int depth = 0;
  std::size_t start = 0;
  for (std::size_t i = 0; i < inner.size(); ++i) {
    if (inner[i] == '{') ++depth;
    else if (inner[i] == '}' && depth > 0) --depth;
    else if (inner[i] == ',' && depth == 0) {
      expandUseTree(inner.substr(start, i - start), nextPrefix, outLeafPaths);
      start = i + 1;
    }
  }
  expandUseTree(inner.substr(start), nextPrefix, outLeafPaths);
}

[[nodiscard]] std::string importedBindingName(std::string_view leafPath) {
  const std::size_t asPos = leafPath.find(" as ");
  if (asPos != std::string_view::npos) {
    return std::string(trimSv(leafPath.substr(asPos + 4)));
  }
  const std::size_t sep = leafPath.rfind("::");
  return std::string(trimSv(sep == std::string_view::npos ? leafPath : leafPath.substr(sep + 2)));
}

}  // namespace

std::expected<PatchSet, RefactorError> planRustOrganizeUses(std::string_view sourceUtf8,
                                                            const DocumentId& documentId,
                                                            const DocumentRevision& revision) {
  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  std::vector<const RustUseInfo*> privateUses;
  for (const auto& u : parsed.uses) {
    if (!u.isPub) privateUses.push_back(&u);
  }
  if (privateUses.empty()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("No private top-level `use` statements found to organize.")});
  }

  std::unordered_set<std::string> usedIdents;
  for (const auto& t : parsed.tokens.tokens) {
    if (t.kind != TriviaTokenKind::Identifier) continue;
    bool insideUse = false;
    for (const auto& u : parsed.uses) {
      if (u.span.contains(t.span)) {
        insideUse = true;
        break;
      }
    }
    if (!insideUse) usedIdents.emplace(t.text(sourceUtf8));
  }

  std::map<int, std::map<std::string, std::set<std::string>>> grouped;
  std::map<int, std::set<std::string>> standaloneByGroup;

  for (const RustUseInfo* u : privateUses) {
    std::vector<std::string> leaves;
    expandUseTree(u->rawPath, "", leaves);
    for (const std::string& leaf : leaves) {
      const std::string binding = importedBindingName(leaf);
      const bool isGlobOrUnderscore = (binding == "*" || binding == "_" || binding == "self");
      if (!isGlobOrUnderscore && !usedIdents.contains(binding)) continue;

      const int grp = classifyRustUseGroup(leaf);
      const std::size_t lastSep = leaf.rfind("::");
      if (lastSep != std::string::npos && !isGlobOrUnderscore) {
        const std::string pfx = leaf.substr(0, lastSep);
        const std::string tail = leaf.substr(lastSep + 2);
        grouped[grp][pfx].insert(tail);
      } else {
        standaloneByGroup[grp].insert(leaf);
      }
    }
  }

  const std::string_view eol = detectLineEnding(sourceUtf8);
  std::string organized;
  bool firstGroup = true;
  for (int grp : {0, 1, 2}) {
    std::vector<std::string> lines;
    for (const auto& s : standaloneByGroup[grp]) lines.push_back("use " + s + ";");
    for (const auto& [pfx, names] : grouped[grp]) {
      if (names.size() == 1) {
        lines.push_back("use " + pfx + "::" + *names.begin() + ";");
      } else {
        std::string line = "use " + pfx + "::{";
        bool first = true;
        for (const auto& nm : names) {
          if (!first) line += ", ";
          first = false;
          line += nm;
        }
        line += "};";
        lines.push_back(std::move(line));
      }
    }
    std::sort(lines.begin(), lines.end());
    if (lines.empty()) continue;
    if (!firstGroup) organized.append(eol);
    firstGroup = false;
    for (const auto& ln : lines) {
      organized += ln;
      organized.append(eol);
    }
  }

  const std::uint64_t blockStart = privateUses.front()->span.start;
  std::uint64_t blockEnd = privateUses.back()->span.end;
  while (blockEnd < sourceUtf8.size() && (sourceUtf8[blockEnd] == '\r' || sourceUtf8[blockEnd] == '\n')) {
    ++blockEnd;
  }

  PatchSet patch;
  patch.title = QStringLiteral("Organize `use` Imports");
  patch.actionKind = ActionKind::Organize;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{SyntaxSpan{blockStart, blockEnd, 0, 0}, std::move(organized)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planRustReplacePathWithUse(std::string_view sourceUtf8,
                                                                  const DocumentId& documentId,
                                                                  const DocumentRevision& revision,
                                                                  const SyntaxSpan& selection) {
  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  const auto& toks = parsed.tokens.tokens;
  std::optional<std::size_t> hit;
  for (std::size_t i = 0; i < toks.size(); ++i) {
    if (toks[i].kind == TriviaTokenKind::Eof) break;
    const bool matches = selection.isEmpty()
                             ? (toks[i].span.start <= selection.start && selection.start <= toks[i].span.end)
                             : (toks[i].span.start <= selection.start && selection.end <= toks[i].span.end);
    if (!matches) continue;
    if (toks[i].kind == TriviaTokenKind::Identifier) {
      hit = i;
      break;
    }
    if (!hit.has_value()) hit = i;
  }
  if (!hit.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a qualified Rust path (e.g. std::collections::HashMap).")});
  }
  std::size_t s = *hit;
  std::size_t e = *hit;
  while (s >= 2 && toks[s - 1].kind == TriviaTokenKind::Operator && toks[s - 1].text(sourceUtf8) == "::" &&
         toks[s - 2].kind == TriviaTokenKind::Identifier) {
    s -= 2;
  }
  while (e + 2 < toks.size() && toks[e + 1].kind == TriviaTokenKind::Operator &&
         toks[e + 1].text(sourceUtf8) == "::" && toks[e + 2].kind == TriviaTokenKind::Identifier) {
    e += 2;
  }
  if (s == e) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Selected identifier is not a `::`-qualified path.")});
  }
  const SyntaxSpan pathSpan = parsed.tokens.spanFromBytes(toks[s].span.start, toks[e].span.end);
  const std::string fullPath(pathSpan.slice(sourceUtf8));
  const std::string shortName(toks[e].text(sourceUtf8));
  const std::string_view eol = detectLineEnding(sourceUtf8);

  PatchSet patch;
  patch.title = QStringLiteral("Import '%1' with `use`").arg(QString::fromStdString(shortName));
  patch.actionKind = ActionKind::Organize;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;

  const std::string useStmt = "use " + fullPath + ";";
  if (sourceUtf8.find(useStmt) == std::string_view::npos) {
    const std::uint64_t insAt = parsed.moduleItemInsertionOffset();
    fe.edits.push_back(SpanEdit{SyntaxSpan{insAt, insAt, 0, 0}, useStmt + std::string(eol)});
  }
  fe.edits.push_back(SpanEdit{pathSpan, shortName});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planRustCycleVisibility(std::string_view sourceUtf8,
                                                               const DocumentId& documentId,
                                                               const DocumentRevision& revision,
                                                               const SyntaxSpan& selection) {
  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  SyntaxSpan visSpan;
  SyntaxSpan insertAnchor;
  bool found = false;

  if (const auto fnIdx = parsed.enclosingFunctionIndex(selection.start)) {
    const auto& fn = parsed.functions[*fnIdx];
    visSpan = fn.visSpan;
    const std::uint64_t base = fn.attrsSpan.isEmpty() ? fn.fullSpan.start : fn.attrsSpan.end;
    std::uint64_t p = base;
    while (p < sourceUtf8.size() && (sourceUtf8[p] == ' ' || sourceUtf8[p] == '\t' ||
                                     sourceUtf8[p] == '\r' || sourceUtf8[p] == '\n')) {
      ++p;
    }
    insertAnchor = SyntaxSpan{p, p, 0, 0};
    found = true;
  } else if (const auto itemIdx = parsed.itemIndexAtOffset(selection.start)) {
    const auto& item = parsed.items[*itemIdx];
    if (item.kind == AstNodeKind::ImplOrBlock) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection,
          QStringLiteral("`impl` blocks do not carry visibility modifiers in Rust.")});
    }
    visSpan = item.visSpan;
    insertAnchor = SyntaxSpan{item.keywordSpan.start, item.keywordSpan.start, 0, 0};
    found = true;
  }
  if (!found) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a Rust item or method to cycle visibility.")});
  }

  PatchSet patch;
  patch.title = QStringLiteral("Cycle Visibility");
  patch.actionKind = ActionKind::Convert;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;

  if (visSpan.isEmpty()) {
    fe.edits.push_back(SpanEdit{insertAnchor, "pub(crate) "});
  } else {
    const std::string_view curVis = trimSv(visSpan.slice(sourceUtf8));
    if (curVis == "pub(crate)") {
      fe.edits.push_back(SpanEdit{visSpan, "pub(super)"});
    } else if (curVis == "pub(super)") {
      fe.edits.push_back(SpanEdit{visSpan, "pub"});
    } else {
      std::uint64_t delEnd = visSpan.end;
      while (delEnd < sourceUtf8.size() && sourceUtf8[delEnd] == ' ') ++delEnd;
      fe.edits.push_back(SpanEdit{SyntaxSpan{visSpan.start, delEnd, 0, 0}, ""});
    }
  }
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planRustToggleDerive(std::string_view sourceUtf8,
                                                            const DocumentId& documentId,
                                                            const DocumentRevision& revision,
                                                            const SyntaxSpan& selection,
                                                            std::string_view deriveTrait) {
  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  const auto itemIdx = parsed.itemIndexAtOffset(selection.start);
  if (!itemIdx.has_value() ||
      (parsed.items[*itemIdx].kind != AstNodeKind::StructDecl &&
       parsed.items[*itemIdx].kind != AstNodeKind::EnumDecl)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a `struct` or `enum` to toggle `#[derive(...)]`.")});
  }
  const auto& item = parsed.items[*itemIdx];
  const std::string_view eol = detectLineEnding(sourceUtf8);
  const std::string indent = lineIndentAt(sourceUtf8, item.fullSpan.start);

  PatchSet patch;
  patch.title = QStringLiteral("Toggle `#[derive(%1)]`")
                    .arg(QString::fromUtf8(deriveTrait.data(), static_cast<qsizetype>(deriveTrait.size())));
  patch.actionKind = ActionKind::Generate;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;

  // Check if the item already carries a `#[derive(...)]` attribute in `item.attrsSpan`.
  if (!item.attrsSpan.isEmpty()) {
    const std::string_view attrs = item.attrsSpan.slice(sourceUtf8);
    const std::size_t derivePos = attrs.find("#[derive(");
    if (derivePos != std::string_view::npos) {
      const std::size_t listStart = derivePos + 9;
      const std::size_t listEnd = attrs.find(")]", listStart);
      if (listEnd != std::string_view::npos) {
        const std::string_view listSlice = attrs.substr(listStart, listEnd - listStart);
        std::vector<std::string> traits;
        std::size_t p = 0;
        bool alreadyPresent = false;
        while (p <= listSlice.size()) {
          const std::size_t comma = listSlice.find(',', p);
          const std::string_view chunk = trimSv(
              comma == std::string_view::npos ? listSlice.substr(p) : listSlice.substr(p, comma - p));
          if (!chunk.empty()) {
            if (chunk == deriveTrait) {
              alreadyPresent = true;
            } else {
              traits.emplace_back(chunk);
            }
          }
          if (comma == std::string_view::npos) break;
          p = comma + 1;
        }
        const std::uint64_t attrAbsStart = item.attrsSpan.start + derivePos;
        const std::uint64_t attrAbsEnd = item.attrsSpan.start + listEnd + 2;
        if (alreadyPresent && traits.empty()) {
          // Remove the whole `#[derive(...)]` line cleanly.
          std::uint64_t lineS = attrAbsStart;
          while (lineS > 0 && (sourceUtf8[lineS - 1] == ' ' || sourceUtf8[lineS - 1] == '\t')) --lineS;
          std::uint64_t lineE = attrAbsEnd;
          while (lineE < sourceUtf8.size() && (sourceUtf8[lineE] == '\r' || sourceUtf8[lineE] == '\n')) {
            ++lineE;
            if (sourceUtf8[lineE - 1] == '\n') break;
          }
          fe.edits.push_back(SpanEdit{SyntaxSpan{lineS, lineE, 0, 0}, ""});
        } else {
          if (!alreadyPresent) traits.emplace_back(deriveTrait);
          std::string updated = "#[derive(";
          for (std::size_t i = 0; i < traits.size(); ++i) {
            if (i > 0) updated += ", ";
            updated += traits[i];
          }
          updated += ")]";
          fe.edits.push_back(SpanEdit{SyntaxSpan{attrAbsStart, attrAbsEnd, 0, 0}, std::move(updated)});
        }
        patch.fileEdits.push_back(std::move(fe));
        return patch;
      }
    }
  }

  const std::string attrLine = indent + "#[derive(" + std::string(deriveTrait) + ")]" + std::string(eol);
  fe.edits.push_back(SpanEdit{SyntaxSpan{item.fullSpan.start, item.fullSpan.start, 0, 0}, attrLine});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planRustToggleMultilineList(std::string_view sourceUtf8,
                                                                   const DocumentId& documentId,
                                                                   const DocumentRevision& revision,
                                                                   const SyntaxSpan& selection) {
  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  const auto& toks = parsed.tokens.tokens;
  std::optional<std::size_t> openParen;
  std::optional<std::size_t> closeParen;
  for (std::size_t i = 0; i < toks.size(); ++i) {
    if (toks[i].kind != TriviaTokenKind::LParen) continue;
    const auto cl = findMatchingDelimiter(parsed.tokens, i);
    if (!cl.has_value()) continue;
    const SyntaxSpan span = parsed.tokens.spanFromBytes(toks[i].span.start, toks[*cl].span.end);
    if (span.contains(selection.start)) {
      openParen = i;
      closeParen = *cl;
    }
  }
  if (!openParen.has_value() || !closeParen.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor inside a parenthesized parameter or argument list.")});
  }
  const SyntaxSpan span =
      parsed.tokens.spanFromBytes(toks[*openParen].span.start, toks[*closeParen].span.end);
  const std::string_view raw = span.slice(sourceUtf8);
  const std::string_view inner =
      (raw.size() >= 2) ? trimSv(raw.substr(1, raw.size() - 2)) : std::string_view{};
  const std::string_view eol = detectLineEnding(sourceUtf8);
  const std::string indent = lineIndentAt(sourceUtf8, span.start);
  const std::string itemIndent = indent + detectIndentation(sourceUtf8).unit();

  std::vector<std::string> items;
  int p = 0, b = 0, br = 0, a = 0;
  std::size_t start = 0;
  for (std::size_t i = 0; i < inner.size(); ++i) {
    const char c = inner[i];
    if (c == '(') ++p;
    else if (c == ')' && p > 0) --p;
    else if (c == '[') ++b;
    else if (c == ']' && b > 0) --b;
    else if (c == '{') ++br;
    else if (c == '}' && br > 0) --br;
    else if (c == '<') ++a;
    else if (c == '>' && a > 0) --a;
    else if (c == ',' && p == 0 && b == 0 && br == 0 && a == 0) {
      const auto ch = trimSv(inner.substr(start, i - start));
      if (!ch.empty()) items.emplace_back(ch);
      start = i + 1;
    }
  }
  if (const auto tail = trimSv(inner.substr(start)); !tail.empty()) items.emplace_back(tail);

  std::string out;
  if (raw.find('\n') != std::string_view::npos) {
    out = "(";
    for (std::size_t i = 0; i < items.size(); ++i) {
      if (i > 0) out += ", ";
      out += items[i];
    }
    out += ")";
  } else {
    out = "(" + std::string(eol);
    for (const auto& it : items) {
      out += itemIndent + it + "," + std::string(eol);
    }
    out += indent + ")";
  }

  PatchSet patch;
  patch.title = QStringLiteral("Toggle Multi-Line / Single-Line List");
  patch.actionKind = ActionKind::Convert;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{span, std::move(out)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

}  // namespace gridlock::core::refactor::rust
