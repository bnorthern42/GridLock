/**
 * @file MakefileCoreRefactors.cpp
 * @brief Core Makefile refactorings: Rename (variable/target/define), Extract Variable,
 *        Extract Function (define + $(call)), Extract Helper Target, Inline Variable,
 *        and Inline Define ($(call) expansion).
 */

#include "MakefileRefactors.hpp"
#include "MakefileParser.hpp"

#include <algorithm>
#include <set>
#include <string>
#include <vector>

namespace gridlock::core::refactor::makefile {

namespace {

using ast::ActionKind;
using ast::FileEdit;
using ast::SpanEdit;

std::string detectEol(std::string_view src) {
  return (src.find("\r\n") != std::string_view::npos) ? "\r\n" : "\n";
}

bool spanContains(SyntaxSpan outer, std::size_t pos) noexcept {
  return pos >= outer.start && pos <= outer.end;
}

bool spansOverlap(SyntaxSpan a, SyntaxSpan b) noexcept {
  return a.start < b.end && b.start < a.end;
}

std::string_view trimView(std::string_view sv) noexcept {
  while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) sv.remove_prefix(1);
  while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) {
    sv.remove_suffix(1);
  }
  return sv;
}

std::size_t lineStartOf(std::string_view src, std::size_t offset) noexcept {
  if (offset > src.size()) offset = src.size();
  const std::size_t nl = src.rfind('\n', (offset > 0) ? (offset - 1) : 0);
  return (nl == std::string_view::npos) ? 0u : (nl + 1u);
}

PatchSet makePatch(QString title,
                   QString desc,
                   ActionKind kind,
                   const DocumentId& docId,
                   const DocumentRevision& rev,
                   std::vector<SpanEdit> edits) {
  PatchSet ps;
  ps.title = std::move(title);
  ps.description = std::move(desc);
  ps.actionKind = kind;
  FileEdit fe;
  fe.document = docId;
  fe.expectedRevision = rev;
  fe.edits = std::move(edits);
  ps.fileEdits.push_back(std::move(fe));
  return ps;
}

void deduplicateAndSortEdits(std::vector<SpanEdit>& edits) {
  std::sort(edits.begin(), edits.end(), [](const SpanEdit& a, const SpanEdit& b) {
    if (a.span.start != b.span.start) return a.span.start < b.span.start;
    return a.span.end < b.span.end;
  });
  edits.erase(std::unique(edits.begin(), edits.end(), [](const SpanEdit& a, const SpanEdit& b) {
                return a.span.start == b.span.start && a.span.end == b.span.end;
              }),
              edits.end());
}

bool hasVariableNamed(const MakefileDocument& doc, std::string_view name) noexcept {
  for (const auto& v : doc.variables) {
    if (v.name == name) return true;
  }
  return false;
}

bool hasTargetNamed(const MakefileDocument& doc, std::string_view name) noexcept {
  for (const auto& r : doc.rules) {
    for (const auto& t : r.targets) {
      if (t.name == name) return true;
    }
  }
  return false;
}

std::string expandCallArgs(std::string_view body,
                           std::string_view macroName,
                           std::string_view src,
                           const std::vector<SyntaxSpan>& argSpans) {
  std::string out;
  out.reserve(body.size() + 32);
  for (std::size_t i = 0; i < body.size(); ++i) {
    if (body[i] == '$' && i + 3 < body.size() && (body[i + 1] == '(' || body[i + 1] == '{')) {
      const char closeCh = (body[i + 1] == '(') ? ')' : '}';
      std::size_t j = i + 2;
      while (j < body.size() && body[j] >= '0' && body[j] <= '9') ++j;
      if (j > i + 2 && j < body.size() && body[j] == closeCh) {
        const std::size_t idx = static_cast<std::size_t>(std::stoull(std::string(body.substr(i + 2, j - (i + 2)))));
        if (idx == 0) {
          out.append(macroName);
        } else if (idx <= argSpans.size()) {
          out.append(src.substr(argSpans[idx - 1].start, argSpans[idx - 1].end - argSpans[idx - 1].start));
        }
        i = j;
        continue;
      }
    }
    out.push_back(body[i]);
  }
  return out;
}

}  // namespace

std::expected<PatchSet, RefactorError> planMakefileRename(std::string_view src,
                                                          const DocumentId& docId,
                                                          const DocumentRevision& rev,
                                                          SyntaxSpan selection,
                                                          std::string_view newName) {
  const MakefileDocument doc = parseMakefile(src);
  const std::size_t pos = selection.start;

  // 1. Check if cursor is on a variable / `define` macro (declaration, ref, call, or export/undefine).
  std::string varName;
  for (const auto& v : doc.variables) {
    if (spanContains(v.nameSpan, pos)) {
      varName = v.name;
      break;
    }
  }
  if (varName.empty()) {
    for (const auto& ref : doc.varRefs) {
      if (spanContains(ref.nameSpan, pos) || spanContains(ref.fullSpan, pos)) {
        varName = ref.name;
        break;
      }
    }
  }
  if (varName.empty()) {
    for (std::size_t i = 0; i < doc.directiveVarRefs.size(); ++i) {
      if (spanContains(doc.directiveVarRefs[i], pos)) {
        varName = doc.directiveVarNames[i];
        break;
      }
    }
  }

  if (!varName.empty()) {
    if (!isValidMakeVarName(newName)) {
      return std::unexpected(RefactorError{RefactorErrorCode::InvalidArguments,
                                           QStringLiteral("Invalid GNU Make variable or macro name.")});
    }
    if (varName == newName) {
      return std::unexpected(RefactorError{RefactorErrorCode::InvalidArguments,
                                           QStringLiteral("New name matches the existing name.")});
    }
    if (hasVariableNamed(doc, newName)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::SemanticConflict,
          QStringLiteral("A Makefile variable or macro named '%1' already exists.")
              .arg(QString::fromUtf8(newName.data(), static_cast<qsizetype>(newName.size())))});
    }

    std::vector<SpanEdit> edits;
    for (const auto& v : doc.variables) {
      if (v.name == varName) edits.push_back(SpanEdit{v.nameSpan, std::string(newName)});
    }
    for (const auto& ref : doc.varRefs) {
      if (ref.name == varName) {
        // Single-char `$V` renamed to multi-char must expand to `$(NEW)`.
        if (ref.fullSpan.end - ref.fullSpan.start == 2 && newName.size() > 1) {
          edits.push_back(SpanEdit{ref.fullSpan, "$(" + std::string(newName) + ")"});
        } else {
          edits.push_back(SpanEdit{ref.nameSpan, std::string(newName)});
        }
      }
    }
    for (std::size_t i = 0; i < doc.directiveVarRefs.size(); ++i) {
      if (doc.directiveVarNames[i] == varName) {
        edits.push_back(SpanEdit{doc.directiveVarRefs[i], std::string(newName)});
      }
    }
    deduplicateAndSortEdits(edits);
    return makePatch(QStringLiteral("Rename Makefile Variable / Macro"),
                     QStringLiteral("Rename '%1' to '%2'")
                         .arg(QString::fromStdString(varName),
                              QString::fromUtf8(newName.data(), static_cast<qsizetype>(newName.size()))),
                     ActionKind::Rename, docId, rev, std::move(edits));
  }

  // 2. Check if cursor is on a rule target, prerequisite, or `.PHONY:` target.
  std::string targetName;
  for (const auto& r : doc.rules) {
    for (const auto& t : r.targets) {
      if (spanContains(t.span, pos)) { targetName = t.name; break; }
    }
    if (!targetName.empty()) break;
    for (const auto& p : r.prereqs) {
      if (spanContains(p.span, pos)) { targetName = p.name; break; }
    }
    if (!targetName.empty()) break;
  }
  if (targetName.empty()) {
    for (const auto& ph : doc.phonyRules) {
      for (const auto& t : ph.targets) {
        if (spanContains(t.span, pos)) { targetName = t.name; break; }
      }
      if (!targetName.empty()) break;
    }
  }

  if (targetName.empty()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place the cursor on a Makefile variable, macro, or target to rename.")});
  }
  if (isSpecialMakeTarget(targetName)) {
    return std::unexpected(RefactorError{RefactorErrorCode::SemanticConflict,
                                         QStringLiteral("Cannot rename built-in GNU Make target.")});
  }
  if (!isValidMakeTargetName(newName)) {
    return std::unexpected(RefactorError{RefactorErrorCode::InvalidArguments,
                                         QStringLiteral("Invalid GNU Make target name.")});
  }
  if (targetName == newName) {
    return std::unexpected(RefactorError{RefactorErrorCode::InvalidArguments,
                                         QStringLiteral("New target name matches the existing name.")});
  }
  if (hasTargetNamed(doc, newName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("A Makefile target named '%1' already exists.")
            .arg(QString::fromUtf8(newName.data(), static_cast<qsizetype>(newName.size())))});
  }

  std::vector<SpanEdit> edits;
  for (const auto& r : doc.rules) {
    for (const auto& t : r.targets) {
      if (t.name == targetName) edits.push_back(SpanEdit{t.span, std::string(newName)});
    }
    for (const auto& p : r.prereqs) {
      if (p.name == targetName) edits.push_back(SpanEdit{p.span, std::string(newName)});
    }
  }
  for (const auto& ph : doc.phonyRules) {
    for (const auto& t : ph.targets) {
      if (t.name == targetName) edits.push_back(SpanEdit{t.span, std::string(newName)});
    }
  }
  deduplicateAndSortEdits(edits);
  return makePatch(QStringLiteral("Rename Makefile Target"),
                   QStringLiteral("Rename target '%1' to '%2'")
                       .arg(QString::fromStdString(targetName),
                            QString::fromUtf8(newName.data(), static_cast<qsizetype>(newName.size()))),
                   ActionKind::Rename, docId, rev, std::move(edits));
}

std::expected<PatchSet, RefactorError> planMakefileExtractVariable(std::string_view src,
                                                                   const DocumentId& docId,
                                                                   const DocumentRevision& rev,
                                                                   SyntaxSpan selection,
                                                                   std::string_view varName) {
  if (selection.end <= selection.start || selection.end > src.size()) {
    return std::unexpected(RefactorError{RefactorErrorCode::InvalidSelection,
                                         QStringLiteral("Select a Makefile value or flag expression.")});
  }
  if (!isValidMakeVarName(varName)) {
    return std::unexpected(RefactorError{RefactorErrorCode::InvalidArguments,
                                         QStringLiteral("Invalid GNU Make variable name.")});
  }
  const MakefileDocument doc = parseMakefile(src);
  if (hasVariableNamed(doc, varName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("Variable '%1' already exists.")
            .arg(QString::fromUtf8(varName.data(), static_cast<qsizetype>(varName.size())))});
  }

  const std::string_view selected = trimView(src.substr(selection.start, selection.end - selection.start));
  if (selected.empty() || selected.find('\n') != std::string_view::npos) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Select a single-line expression for Extract Variable (use Extract Function for multi-line blocks).")});
  }

  std::size_t insertPos = lineStartOf(src, selection.start);
  if (const auto rIdx = doc.enclosingRuleIndex(selection.start); rIdx.has_value()) {
    insertPos = doc.rules[*rIdx].fullSpan.start;
  } else if (const auto vIdx = doc.variableAtOffset(selection.start); vIdx.has_value()) {
    insertPos = doc.variables[*vIdx].fullSpan.start;
  }

  const std::string eol = detectEol(src);
  std::string decl = std::string(varName) + " := " + std::string(selected) + eol;
  std::vector<SpanEdit> edits;
  edits.push_back(SpanEdit{SyntaxSpan{insertPos, insertPos, 0, 0}, std::move(decl)});
  edits.push_back(SpanEdit{selection, "$(" + std::string(varName) + ")"});
  return makePatch(QStringLiteral("Extract Makefile Variable"),
                   QStringLiteral("Extract selection into '%1'")
                       .arg(QString::fromUtf8(varName.data(), static_cast<qsizetype>(varName.size()))),
                   ActionKind::Extract, docId, rev, std::move(edits));
}

std::expected<PatchSet, RefactorError> planMakefileExtractDefine(std::string_view src,
                                                                 const DocumentId& docId,
                                                                 const DocumentRevision& rev,
                                                                 SyntaxSpan selection,
                                                                 std::string_view macroName) {
  if (selection.end <= selection.start || selection.end > src.size()) {
    return std::unexpected(RefactorError{RefactorErrorCode::InvalidSelection,
                                         QStringLiteral("Select recipe lines or an expression to extract.")});
  }
  if (!isValidMakeVarName(macroName)) {
    return std::unexpected(RefactorError{RefactorErrorCode::InvalidArguments,
                                         QStringLiteral("Invalid GNU Make define macro name.")});
  }
  const MakefileDocument doc = parseMakefile(src);
  if (hasVariableNamed(doc, macroName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("A variable or define macro named '%1' already exists.")
            .arg(QString::fromUtf8(macroName.data(), static_cast<qsizetype>(macroName.size())))});
  }

  std::string_view rawSel = src.substr(selection.start, selection.end - selection.start);
  if (trimView(rawSel).empty()) {
    return std::unexpected(RefactorError{RefactorErrorCode::InvalidSelection,
                                         QStringLiteral("Selection cannot be empty whitespace.")});
  }

  const std::string eol = detectEol(src);
  const auto rIdx = doc.enclosingRuleIndex(selection.start);
  const bool startsWithTab = !rawSel.empty() && rawSel[0] == '\t';
  const bool insideRecipe = rIdx.has_value() && selection.start >= doc.rules[*rIdx].headerSpan.end;

  std::string body(rawSel);
  while (!body.empty() && (body.back() == '\n' || body.back() == '\r')) body.pop_back();

  std::size_t insertPos = lineStartOf(src, selection.start);
  if (rIdx.has_value()) insertPos = doc.rules[*rIdx].fullSpan.start;
  else if (const auto vIdx = doc.variableAtOffset(selection.start); vIdx.has_value()) {
    insertPos = doc.variables[*vIdx].fullSpan.start;
  }

  std::string defineBlock =
      "define " + std::string(macroName) + eol + body + eol + "endef" + eol + eol;
  std::string replacement =
      (startsWithTab ? "\t" : "") + std::string("$(call ") + std::string(macroName) + ")";
  if (insideRecipe && !rawSel.empty() && rawSel.back() == '\n') replacement += eol;

  std::vector<SpanEdit> edits;
  edits.push_back(SpanEdit{SyntaxSpan{insertPos, insertPos, 0, 0}, std::move(defineBlock)});
  edits.push_back(SpanEdit{selection, std::move(replacement)});
  return makePatch(QStringLiteral("Extract Makefile Function (define)"),
                   QStringLiteral("Extract selection into define '%1' and $(call %1)")
                       .arg(QString::fromUtf8(macroName.data(), static_cast<qsizetype>(macroName.size()))),
                   ActionKind::Extract, docId, rev, std::move(edits));
}

std::expected<PatchSet, RefactorError> planMakefileExtractTarget(std::string_view src,
                                                                 const DocumentId& docId,
                                                                 const DocumentRevision& rev,
                                                                 SyntaxSpan selection,
                                                                 std::string_view targetName) {
  if (selection.end <= selection.start || selection.end > src.size()) {
    return std::unexpected(RefactorError{RefactorErrorCode::InvalidSelection,
                                         QStringLiteral("Select one or more recipe lines to extract.")});
  }
  if (!isValidMakeTargetName(targetName)) {
    return std::unexpected(RefactorError{RefactorErrorCode::InvalidArguments,
                                         QStringLiteral("Invalid GNU Make target name.")});
  }
  const MakefileDocument doc = parseMakefile(src);
  if (hasTargetNamed(doc, targetName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("Target '%1' already exists.")
            .arg(QString::fromUtf8(targetName.data(), static_cast<qsizetype>(targetName.size())))});
  }

  const auto rIdx = doc.enclosingRuleIndex(selection.start);
  if (!rIdx.has_value()) {
    return std::unexpected(RefactorError{RefactorErrorCode::InvalidSelection,
                                         QStringLiteral("Select recipe lines inside a Makefile rule.")});
  }
  const MakeRuleDecl& rule = doc.rules[*rIdx];
  std::vector<std::size_t> matchedRecipes;
  for (std::size_t i = 0; i < rule.recipes.size(); ++i) {
    if (spansOverlap(rule.recipes[i].fullLineSpan, selection)) matchedRecipes.push_back(i);
  }
  if (matchedRecipes.empty()) {
    return std::unexpected(RefactorError{RefactorErrorCode::InvalidSelection,
                                         QStringLiteral("Selection must cover at least one tab-indented recipe line.")});
  }

  const std::string eol = detectEol(src);
  const std::size_t remStart = rule.recipes[matchedRecipes.front()].fullLineSpan.start;
  const std::size_t remEnd = rule.recipes[matchedRecipes.back()].fullLineSpan.end;
  std::string extractedRecipes(src.substr(remStart, remEnd - remStart));
  if (extractedRecipes.empty() || extractedRecipes.back() != '\n') extractedRecipes += eol;

  std::string helperBlock = ".PHONY: " + std::string(targetName) + eol + std::string(targetName) +
                            ":" + eol + extractedRecipes + eol;

  // Find insertion point at the end of the rule's prerequisites (before trailing EOL / comment).
  std::size_t hdrEnd = rule.headerSpan.end;
  while (hdrEnd > rule.headerSpan.start &&
         (src[hdrEnd - 1] == '\n' || src[hdrEnd - 1] == '\r' || src[hdrEnd - 1] == ' ' ||
          src[hdrEnd - 1] == '\t')) {
    --hdrEnd;
  }

  std::vector<SpanEdit> edits;
  edits.push_back(SpanEdit{SyntaxSpan{rule.fullSpan.start, rule.fullSpan.start, 0, 0},
                           std::move(helperBlock)});
  edits.push_back(SpanEdit{SyntaxSpan{hdrEnd, hdrEnd, 0, 0}, " " + std::string(targetName)});
  edits.push_back(SpanEdit{SyntaxSpan{remStart, remEnd, 0, 0}, {}});
  return makePatch(QStringLiteral("Extract Helper Target"),
                   QStringLiteral("Extract recipe lines into .PHONY target '%1'")
                       .arg(QString::fromUtf8(targetName.data(), static_cast<qsizetype>(targetName.size()))),
                   ActionKind::Extract, docId, rev, std::move(edits));
}

std::expected<PatchSet, RefactorError> planMakefileInlineVariable(std::string_view src,
                                                                  const DocumentId& docId,
                                                                  const DocumentRevision& rev,
                                                                  SyntaxSpan selection) {
  const MakefileDocument doc = parseMakefile(src);
  const std::size_t pos = selection.start;
  std::string varName;
  for (const auto& v : doc.variables) {
    if (!v.isDefine && spanContains(v.nameSpan, pos)) { varName = v.name; break; }
  }
  if (varName.empty()) {
    for (const auto& ref : doc.varRefs) {
      if (!ref.isCallTarget && (spanContains(ref.nameSpan, pos) || spanContains(ref.fullSpan, pos))) {
        varName = ref.name;
        break;
      }
    }
  }
  if (varName.empty()) {
    return std::unexpected(RefactorError{RefactorErrorCode::InvalidSelection,
                                         QStringLiteral("Place cursor on a Makefile variable to inline.")});
  }

  std::vector<const MakeVarDecl*> decls;
  for (const auto& v : doc.variables) {
    if (v.name == varName) decls.push_back(&v);
  }
  if (decls.size() != 1) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("Cannot safely inline variable with zero or multiple assignments.")});
  }
  const MakeVarDecl& decl = *decls[0];
  if (decl.isDefine || decl.isTargetSpecific || decl.op == "+=" || decl.op == "?=" ||
      decl.op == "!=") {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("Cannot safely inline variable declared with '%1' or target-specific/define scope.")
            .arg(QString::fromStdString(decl.op))});
  }

  const std::string_view val = trimView(src.substr(decl.valueSpan.start, decl.valueSpan.end - decl.valueSpan.start));
  // Guard against direct self-reference.
  for (const auto& ref : doc.varRefs) {
    if (ref.name == varName && ref.fullSpan.start >= decl.valueSpan.start &&
        ref.fullSpan.end <= decl.valueSpan.end) {
      return std::unexpected(RefactorError{RefactorErrorCode::SemanticConflict,
                                           QStringLiteral("Cannot inline self-referencing variable.")});
    }
  }

  std::vector<SpanEdit> edits;
  edits.push_back(SpanEdit{decl.fullSpan, {}});
  for (const auto& ref : doc.varRefs) {
    if (ref.name == varName) edits.push_back(SpanEdit{ref.fullSpan, std::string(val)});
  }
  deduplicateAndSortEdits(edits);
  return makePatch(QStringLiteral("Inline Makefile Variable"),
                   QStringLiteral("Inline variable '%1'").arg(QString::fromStdString(varName)),
                   ActionKind::Inline, docId, rev, std::move(edits));
}

std::expected<PatchSet, RefactorError> planMakefileInlineDefine(std::string_view src,
                                                                const DocumentId& docId,
                                                                const DocumentRevision& rev,
                                                                SyntaxSpan selection) {
  const MakefileDocument doc = parseMakefile(src);
  const std::size_t pos = selection.start;

  // Case 1: Cursor on a specific `$(call MACRO,...)` site -> inline that single call site.
  for (const auto& cs : doc.callSites) {
    if (spanContains(cs.fullSpan, pos)) {
      const MakeVarDecl* def = nullptr;
      for (const auto& v : doc.variables) {
        if (v.isDefine && v.name == cs.funcName) { def = &v; break; }
      }
      if (!def) {
        return std::unexpected(RefactorError{RefactorErrorCode::SemanticConflict,
                                             QStringLiteral("Matching `define` block not found in this Makefile.")});
      }
      std::string_view body =
          src.substr(def->defineBodySpan.start, def->defineBodySpan.end - def->defineBodySpan.start);
      while (!body.empty() && (body.back() == '\n' || body.back() == '\r')) body.remove_suffix(1);
      if (cs.inRecipe && !body.empty() && body.front() == '\t') body.remove_prefix(1);
      std::string expanded = expandCallArgs(body, def->name, src, cs.argSpans);
      return makePatch(QStringLiteral("Inline Makefile Function Call"),
                       QStringLiteral("Inline $(call %1)").arg(QString::fromStdString(def->name)),
                       ActionKind::Inline, docId, rev,
                       {SpanEdit{cs.fullSpan, std::move(expanded)}});
    }
  }

  // Case 2: Cursor on `define MACRO` -> inline all `$(call MACRO,...)` sites and remove `define` block.
  const auto defIdx = doc.defineAtOffset(pos);
  if (!defIdx.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a `$(call ...)` site or `define` macro to inline.")});
  }
  const MakeVarDecl& def = doc.variables[*defIdx];
  std::string_view body =
      src.substr(def.defineBodySpan.start, def.defineBodySpan.end - def.defineBodySpan.start);
  while (!body.empty() && (body.back() == '\n' || body.back() == '\r')) body.remove_suffix(1);

  std::vector<SpanEdit> edits;
  edits.push_back(SpanEdit{def.fullSpan, {}});
  for (const auto& cs : doc.callSites) {
    if (cs.funcName != def.name) continue;
    std::string_view callBody = body;
    if (cs.inRecipe && !callBody.empty() && callBody.front() == '\t') callBody.remove_prefix(1);
    edits.push_back(SpanEdit{cs.fullSpan, expandCallArgs(callBody, def.name, src, cs.argSpans)});
  }
  deduplicateAndSortEdits(edits);
  return makePatch(QStringLiteral("Inline Makefile Function (define)"),
                   QStringLiteral("Inline define macro '%1'").arg(QString::fromStdString(def.name)),
                   ActionKind::Inline, docId, rev, std::move(edits));
}

}  // namespace gridlock::core::refactor::makefile
