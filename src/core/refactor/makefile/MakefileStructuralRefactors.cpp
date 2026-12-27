/**
 * @file MakefileStructuralRefactors.cpp
 * @brief Structural Makefile refactorings: Convert assignment flavor (= <-> :=), Invert
 *        conditionals (ifeq/ifneq/ifdef/ifndef), Sync .PHONY, Convert explicit rule to
 *        pattern rule (% + $@/$<), and Organize .PHONY & includes.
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

bool isTokenBoundary(char c) noexcept {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ';' || c == '"' || c == '\'' ||
         c == '=' || c == '(' || c == ')' || c == ',';
}

std::string replaceExactToken(std::string_view text,
                              std::string_view from,
                              std::string_view to) {
  if (from.empty()) return std::string(text);
  std::string out;
  out.reserve(text.size());
  std::size_t pos = 0;
  while (pos < text.size()) {
    const std::size_t hit = text.find(from, pos);
    if (hit == std::string_view::npos) {
      out.append(text.substr(pos));
      break;
    }
    const bool leftOk = (hit == 0) || isTokenBoundary(text[hit - 1]);
    const bool rightOk =
        (hit + from.size() == text.size()) || isTokenBoundary(text[hit + from.size()]);
    if (leftOk && rightOk) {
      out.append(text.substr(pos, hit - pos));
      out.append(to);
      pos = hit + from.size();
    } else {
      out.append(text.substr(pos, hit - pos + 1));
      pos = hit + 1;
    }
  }
  return out;
}

}  // namespace

std::expected<PatchSet, RefactorError> planMakefileConvertAssignmentFlavor(
    std::string_view src,
    const DocumentId& docId,
    const DocumentRevision& rev,
    SyntaxSpan selection) {
  const MakefileDocument doc = parseMakefile(src);
  const auto vIdx = doc.variableAtOffset(selection.start);
  if (!vIdx.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a Makefile variable assignment (= or :=).")});
  }
  const MakeVarDecl& v = doc.variables[*vIdx];
  if (v.isDefine || v.opSpan.end <= v.opSpan.start) {
    return std::unexpected(RefactorError{RefactorErrorCode::Unsupported,
                                         QStringLiteral("Assignment flavor toggle requires = or :=.")});
  }
  std::string nextOp;
  if (v.op == "=") {
    nextOp = ":=";
  } else if (v.op == ":=" || v.op == "::=" || v.op == ":::=") {
    nextOp = "=";
  } else {
    return std::unexpected(RefactorError{
        RefactorErrorCode::Unsupported,
        QStringLiteral("Only '=' and ':=' / '::=' assignment flavors can be toggled directly.")});
  }
  return makePatch(QStringLiteral("Convert Assignment Flavor"),
                   QStringLiteral("Convert '%1' from %2 to %3")
                       .arg(QString::fromStdString(v.name), QString::fromStdString(v.op),
                            QString::fromStdString(nextOp)),
                   ActionKind::Convert, docId, rev, {SpanEdit{v.opSpan, std::move(nextOp)}});
}

std::expected<PatchSet, RefactorError> planMakefileInvertConditional(std::string_view src,
                                                                     const DocumentId& docId,
                                                                     const DocumentRevision& rev,
                                                                     SyntaxSpan selection) {
  const MakefileDocument doc = parseMakefile(src);
  const auto cIdx = doc.conditionalAtOffset(selection.start);
  if (!cIdx.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor inside an ifeq/ifneq/ifdef/ifndef conditional block.")});
  }
  const MakeConditionalBlock& cb = doc.conditionals[*cIdx];
  if (!cb.elseBodySpan.has_value() || cb.hasElseIf) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::Unsupported,
        QStringLiteral("Invert Conditional requires a simple if/else/endif block without chained else-if.")});
  }

  std::string flipped;
  if (cb.op == "ifeq") flipped = "ifneq";
  else if (cb.op == "ifneq") flipped = "ifeq";
  else if (cb.op == "ifdef") flipped = "ifndef";
  else if (cb.op == "ifndef") flipped = "ifdef";
  else {
    return std::unexpected(RefactorError{RefactorErrorCode::Unsupported,
                                         QStringLiteral("Unsupported conditional directive.")});
  }

  std::string thenBody(src.substr(cb.thenBodySpan.start, cb.thenBodySpan.end - cb.thenBodySpan.start));
  std::string elseBody(src.substr(cb.elseBodySpan->start, cb.elseBodySpan->end - cb.elseBodySpan->start));

  std::vector<SpanEdit> edits;
  edits.push_back(SpanEdit{cb.opSpan, std::move(flipped)});
  edits.push_back(SpanEdit{cb.thenBodySpan, std::move(elseBody)});
  edits.push_back(SpanEdit{*cb.elseBodySpan, std::move(thenBody)});
  return makePatch(QStringLiteral("Invert Makefile Conditional"),
                   QStringLiteral("Invert %1 conditional and swap branches").arg(QString::fromStdString(cb.op)),
                   ActionKind::Convert, docId, rev, std::move(edits));
}

std::expected<PatchSet, RefactorError> planMakefileSyncPhony(std::string_view src,
                                                             const DocumentId& docId,
                                                             const DocumentRevision& rev,
                                                             SyntaxSpan selection) {
  const MakefileDocument doc = parseMakefile(src);
  const auto rIdx = doc.enclosingRuleIndex(selection.start);
  if (!rIdx.has_value()) {
    return std::unexpected(RefactorError{RefactorErrorCode::InvalidSelection,
                                         QStringLiteral("Place cursor on a Makefile rule target.")});
  }
  const MakeRuleDecl& rule = doc.rules[*rIdx];
  std::string targetName;
  for (const auto& t : rule.targets) {
    if (selection.start >= t.span.start && selection.start <= t.span.end) {
      targetName = t.name;
      break;
    }
  }
  if (targetName.empty() && !rule.targets.empty()) targetName = rule.targets.front().name;
  if (!isValidMakeTargetName(targetName) || targetName.find('%') != std::string::npos) {
    return std::unexpected(RefactorError{RefactorErrorCode::Unsupported,
                                         QStringLiteral("Cannot add a special or pattern target to .PHONY.")});
  }

  for (const auto& ph : doc.phonyRules) {
    for (const auto& t : ph.targets) {
      if (t.name == targetName) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::SemanticConflict,
            QStringLiteral("Target '%1' is already declared in .PHONY.")
                .arg(QString::fromStdString(targetName))});
      }
    }
  }

  const std::string eol = detectEol(src);
  if (!doc.phonyRules.empty()) {
    const MakePhonyRule& ph = doc.phonyRules.front();
    std::size_t ins = ph.listSpan.end;
    while (ins > ph.listSpan.start && (src[ins - 1] == ' ' || src[ins - 1] == '\t')) --ins;
    return makePatch(QStringLiteral("Add Target to .PHONY"),
                     QStringLiteral("Add '%1' to .PHONY").arg(QString::fromStdString(targetName)),
                     ActionKind::Generate, docId, rev,
                     {SpanEdit{SyntaxSpan{ins, ins, 0, 0}, " " + targetName}});
  }

  std::string line = ".PHONY: " + targetName + eol;
  return makePatch(QStringLiteral("Add Target to .PHONY"),
                   QStringLiteral("Declare .PHONY: %1").arg(QString::fromStdString(targetName)),
                   ActionKind::Generate, docId, rev,
                   {SpanEdit{SyntaxSpan{rule.fullSpan.start, rule.fullSpan.start, 0, 0},
                             std::move(line)}});
}

std::expected<PatchSet, RefactorError> planMakefileConvertToPatternRule(
    std::string_view src,
    const DocumentId& docId,
    const DocumentRevision& rev,
    SyntaxSpan selection) {
  const MakefileDocument doc = parseMakefile(src);
  const auto rIdx = doc.enclosingRuleIndex(selection.start);
  if (!rIdx.has_value()) {
    return std::unexpected(RefactorError{RefactorErrorCode::InvalidSelection,
                                         QStringLiteral("Place cursor on an explicit Makefile rule.")});
  }
  const MakeRuleDecl& rule = doc.rules[*rIdx];
  if (rule.targets.size() != 1 || rule.prereqs.size() != 1 || rule.targets[0].isPattern ||
      rule.targets[0].isSpecial || rule.prereqs[0].isPattern) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::Unsupported,
        QStringLiteral("Convert to Pattern Rule requires a single explicit target and single prerequisite sharing a stem (e.g. foo.o: foo.c).")});
  }

  const std::string& tgt = rule.targets[0].name;
  const std::string& pre = rule.prereqs[0].name;
  const std::size_t tgtDot = tgt.rfind('.');
  const std::size_t preDot = pre.rfind('.');
  if (tgtDot == std::string::npos || preDot == std::string::npos || tgtDot == 0 || preDot == 0 ||
      tgt.substr(0, tgtDot) != pre.substr(0, preDot)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::Unsupported,
        QStringLiteral("Target '%1' and prerequisite '%2' do not share a common filename stem.")
            .arg(QString::fromStdString(tgt), QString::fromStdString(pre))});
  }

  std::vector<SpanEdit> edits;
  edits.push_back(SpanEdit{rule.targets[0].span, "%" + tgt.substr(tgtDot)});
  edits.push_back(SpanEdit{rule.prereqs[0].span, "%" + pre.substr(preDot)});
  for (const auto& rec : rule.recipes) {
    const std::string_view body = src.substr(rec.bodySpan.start, rec.bodySpan.end - rec.bodySpan.start);
    std::string updated = replaceExactToken(body, pre, "$<");
    updated = replaceExactToken(updated, tgt, "$@");
    if (updated != body) edits.push_back(SpanEdit{rec.bodySpan, std::move(updated)});
  }

  return makePatch(QStringLiteral("Convert to Pattern Rule"),
                   QStringLiteral("Convert '%1: %2' to pattern rule").arg(QString::fromStdString(tgt),
                                                                          QString::fromStdString(pre)),
                   ActionKind::Convert, docId, rev, std::move(edits));
}

std::expected<PatchSet, RefactorError> planMakefileOrganize(std::string_view src,
                                                            const DocumentId& docId,
                                                            const DocumentRevision& rev) {
  const MakefileDocument doc = parseMakefile(src);
  const std::string eol = detectEol(src);
  std::vector<SpanEdit> edits;

  // 1. Sort & deduplicate contiguous `include` blocks.
  std::size_t idx = 0;
  while (idx < doc.includes.size()) {
    std::size_t endIdx = idx;
    while (endIdx + 1 < doc.includes.size() &&
           doc.includes[endIdx + 1].line == doc.includes[endIdx].line + 1) {
      ++endIdx;
    }
    if (endIdx > idx) {
      std::vector<std::string> uniqueLines;
      for (std::size_t k = idx; k <= endIdx; ++k) uniqueLines.push_back(doc.includes[k].trimmedText);
      std::sort(uniqueLines.begin(), uniqueLines.end());
      uniqueLines.erase(std::unique(uniqueLines.begin(), uniqueLines.end()), uniqueLines.end());

      std::string replacement;
      for (const auto& l : uniqueLines) replacement += l + eol;
      const SyntaxSpan blockSpan{doc.includes[idx].fullLineSpan.start,
                                 doc.includes[endIdx].fullLineSpan.end, 0, 0};
      if (src.substr(blockSpan.start, blockSpan.end - blockSpan.start) != replacement) {
        edits.push_back(SpanEdit{blockSpan, std::move(replacement)});
      }
    }
    idx = endIdx + 1;
  }

  // 2. Sort & deduplicate targets inside each `.PHONY:` rule.
  for (const auto& ph : doc.phonyRules) {
    if (ph.targets.empty()) continue;
    std::vector<std::string> names;
    names.reserve(ph.targets.size());
    for (const auto& t : ph.targets) names.push_back(t.name);
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());

    std::string replacement;
    for (const auto& n : names) replacement += " " + n;
    if (src.substr(ph.listSpan.start, ph.listSpan.end - ph.listSpan.start) != replacement) {
      edits.push_back(SpanEdit{ph.listSpan, std::move(replacement)});
    }
  }

  if (edits.empty()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::Unsupported,
        QStringLiteral("Makefile .PHONY targets and include blocks are already organized.")});
  }
  return makePatch(QStringLiteral("Organize .PHONY & Includes"),
                   QStringLiteral("Sort and deduplicate Makefile .PHONY lists and include blocks"),
                   ActionKind::Organize, docId, rev, std::move(edits));
}

}  // namespace gridlock::core::refactor::makefile
