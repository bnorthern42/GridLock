/**
 * @file ComparisonOperatorGenerator.cpp
 * @brief Implementation of C++ comparison operator detection and RefactorPlan generation.
 */

#include "ComparisonOperatorGenerator.hpp"
#include "ConstructorGenerator.hpp"
#include "ExtractRefactorSyntax.hpp"
#include "RefactorValidator.hpp"

#include <QByteArray>
#include <QStringList>

#include <algorithm>
#include <set>

namespace gridlock::core::refactor {

namespace {

using namespace extract_detail;

bool paramReferencesClass(const std::vector<Token>& toks,
                          size_t pf,
                          size_t pe,
                          const QString& className) {
  bool sawClassName = false;
  bool sawPtr = false;
  for (size_t k = pf; k < pe; ++k) {
    if (isNonCode(toks[k])) continue;
    if (toks[k].kind == TokKind::Symbol && toks[k].text == QLatin1String("=")) break;
    if (toks[k].kind == TokKind::Ident && toks[k].text == className) {
      sawClassName = true;
    } else if (toks[k].kind == TokKind::Symbol && toks[k].text == QLatin1String("*")) {
      sawPtr = true;
    }
  }
  return sawClassName && !sawPtr;
}

bool isSameClassComparisonParams(const std::vector<Token>& toks,
                                 size_t openParen,
                                 size_t closeParen,
                                 const QString& className,
                                 bool isFriend) {
  std::vector<std::pair<size_t, size_t>> paramRanges;
  int angle = 0;
  int paren = 0;
  size_t start = openParen + 1;
  for (size_t i = openParen + 1; i <= closeParen; ++i) {
    const bool atEnd = (i == closeParen);
    if (!atEnd && !isNonCode(toks[i]) && toks[i].kind == TokKind::Symbol) {
      if (toks[i].text == QLatin1String("<")) ++angle;
      else if (toks[i].text == QLatin1String(">") && angle > 0) --angle;
      else if (toks[i].text == QLatin1String("(")) ++paren;
      else if (toks[i].text == QLatin1String(")") && paren > 0) --paren;
    }
    if (atEnd || (angle == 0 && paren == 0 && toks[i].kind == TokKind::Symbol &&
                  toks[i].text == QLatin1String(","))) {
      size_t f = start;
      while (f < i && isNonCode(toks[f])) ++f;
      if (f < i) paramRanges.emplace_back(f, i);
      start = i + 1;
    }
  }

  if (isFriend) {
    return paramRanges.size() == 2 &&
           paramReferencesClass(toks, paramRanges[0].first, paramRanges[0].second, className) &&
           paramReferencesClass(toks, paramRanges[1].first, paramRanges[1].second, className);
  }
  return paramRanges.size() == 1 &&
         paramReferencesClass(toks, paramRanges[0].first, paramRanges[0].second, className);
}

void classifyComparisonSignature(const std::vector<Token>& toks,
                                 size_t sigStart,
                                 size_t openParen,
                                 size_t closeParen,
                                 const QString& className,
                                 ExistingComparisonOperators* out) {
  if (openParen <= sigStart || closeParen <= openParen) return;
  const auto opTok = prevCodeTok(toks, openParen);
  if (!opTok.has_value() || *opTok < sigStart || toks[*opTok].kind != TokKind::Symbol) return;

  const QString& opText = toks[*opTok].text;
  std::optional<ComparisonOperatorKind> kind;
  if (opText == QLatin1String("==")) {
    kind = ComparisonOperatorKind::Equal;
  } else if (opText == QLatin1String("!=")) {
    kind = ComparisonOperatorKind::NotEqual;
  } else if (opText == QLatin1String("<=>")) {
    kind = ComparisonOperatorKind::Spaceship;
  } else {
    return;
  }

  const auto kwTok = prevCodeTok(toks, *opTok);
  if (!kwTok.has_value() || *kwTok < sigStart || toks[*kwTok].kind != TokKind::Ident ||
      toks[*kwTok].text != QLatin1String("operator")) {
    return;
  }

  bool isFriend = false;
  for (size_t k = sigStart; k < *kwTok; ++k) {
    if (!isNonCode(toks[k]) && toks[k].kind == TokKind::Ident &&
        toks[k].text == QLatin1String("friend")) {
      isFriend = true;
      break;
    }
  }

  if (!isSameClassComparisonParams(toks, openParen, closeParen, className, isFriend)) return;

  switch (*kind) {
    case ComparisonOperatorKind::Equal:
      out->hasEqual = true;
      break;
    case ComparisonOperatorKind::NotEqual:
      out->hasNotEqual = true;
      break;
    case ComparisonOperatorKind::Spaceship:
      out->hasSpaceship = true;
      break;
  }
}

ExistingComparisonOperators scanExistingComparisonOperators(const std::vector<Token>& toks,
                                                            const std::vector<BraceBlock>& blocks,
                                                            const EnclosingClassContext& cls) {
  ExistingComparisonOperators existing;
  int classBlk = -1;
  for (int i = 0; i < static_cast<int>(blocks.size()); ++i) {
    if (blocks[static_cast<size_t>(i)].openByte == cls.openBraceByte) {
      classBlk = i;
      break;
    }
  }
  if (classBlk < 0) return existing;
  const BraceBlock& cb = blocks[static_cast<size_t>(classBlk)];

  size_t stmtStart = cb.openTok + 1;
  int braceDepth = 0;
  for (size_t i = cb.openTok + 1; i < cb.closeTok; ++i) {
    if (isNonCode(toks[i]) || toks[i].kind != TokKind::Symbol) continue;
    const QString& s = toks[i].text;
    if (s == QLatin1String("{")) {
      if (braceDepth == 0) {
        std::optional<size_t> openP, closeP;
        int pd = 0;
        for (size_t k = stmtStart; k < i; ++k) {
          if (toks[k].kind != TokKind::Symbol) continue;
          if (toks[k].text == QLatin1String("(")) {
            if (pd == 0 && !openP.has_value()) openP = k;
            ++pd;
          } else if (toks[k].text == QLatin1String(")")) {
            --pd;
            if (pd == 0 && openP.has_value() && !closeP.has_value()) closeP = k;
          }
        }
        if (openP.has_value() && closeP.has_value()) {
          classifyComparisonSignature(toks, stmtStart, *openP, *closeP, cls.className, &existing);
        }
      }
      ++braceDepth;
    } else if (s == QLatin1String("}")) {
      if (braceDepth > 0) --braceDepth;
      if (braceDepth == 0) stmtStart = i + 1;
    } else if (braceDepth == 0 && s == QLatin1String(":")) {
      const auto prev = prevCodeTok(toks, i);
      if (prev.has_value() && toks[*prev].kind == TokKind::Ident &&
          (toks[*prev].text == QLatin1String("public") ||
           toks[*prev].text == QLatin1String("protected") ||
           toks[*prev].text == QLatin1String("private"))) {
        stmtStart = i + 1;
      }
    } else if (braceDepth == 0 && s == QLatin1String(";")) {
      std::optional<size_t> openP, closeP;
      int pd = 0;
      for (size_t k = stmtStart; k < i; ++k) {
        if (toks[k].kind != TokKind::Symbol) continue;
        if (toks[k].text == QLatin1String("(")) {
          if (pd == 0 && !openP.has_value()) openP = k;
          ++pd;
        } else if (toks[k].text == QLatin1String(")")) {
          --pd;
          if (pd == 0 && openP.has_value() && !closeP.has_value()) closeP = k;
        }
      }
      if (openP.has_value() && closeP.has_value()) {
        classifyComparisonSignature(toks, stmtStart, *openP, *closeP, cls.className, &existing);
      }
      stmtStart = i + 1;
    }
  }
  return existing;
}

bool hasCompareInclude(const QByteArray& src) {
  qsizetype pos = 0;
  const qsizetype n = src.size();
  while (pos < n) {
    qsizetype lineEnd = src.indexOf('\n', pos);
    if (lineEnd < 0) lineEnd = n;
    QByteArray line = src.mid(pos, lineEnd - pos).trimmed();
    if (line.startsWith('#')) {
      line = line.mid(1).trimmed();
      if (line.startsWith("include")) {
        QByteArray rest = line.mid(7).trimmed();
        if (rest.startsWith("<compare>") || rest.startsWith("\"compare\"")) {
          return true;
        }
      }
    }
    pos = lineEnd + 1;
  }
  return false;
}

QByteArray emitOperator(ComparisonOperatorKind kind,
                        const EnclosingClassContext& cls,
                        const std::vector<ClassFieldInfo>& selectedFields,
                        bool emitDefaultedEqual,
                        const QByteArray& indent,
                        const QByteArray& eol) {
  const QByteArray name = cls.className.toUtf8();
  const QByteArray step = QByteArrayLiteral("  ");

  switch (kind) {
    case ComparisonOperatorKind::Spaceship:
      return indent + QByteArrayLiteral("auto operator<=>(const ") + name +
             QByteArrayLiteral("&) const = default;") + eol;

    case ComparisonOperatorKind::Equal:
      if (emitDefaultedEqual) {
        return indent + QByteArrayLiteral("bool operator==(const ") + name +
               QByteArrayLiteral("&) const = default;") + eol;
      }
      if (selectedFields.empty()) {
        return indent + QByteArrayLiteral("bool operator==(const ") + name +
               QByteArrayLiteral("&) const {") + eol + indent + step +
               QByteArrayLiteral("return true;") + eol + indent + QByteArrayLiteral("}") + eol;
      }
      {
        QByteArray out = indent + QByteArrayLiteral("bool operator==(const ") + name +
                         QByteArrayLiteral("& other) const {") + eol;
        out += indent + step + QByteArrayLiteral("return ");
        const QByteArray contIndent = indent + step + QByteArrayLiteral("       ");
        for (size_t i = 0; i < selectedFields.size(); ++i) {
          if (i > 0) out += QByteArrayLiteral(" &&") + eol + contIndent;
          const QByteArray fn = selectedFields[i].name.toUtf8();
          out += fn + QByteArrayLiteral(" == other.") + fn;
        }
        out += QByteArrayLiteral(";") + eol;
        out += indent + QByteArrayLiteral("}") + eol;
        return out;
      }

    case ComparisonOperatorKind::NotEqual:
      return indent + QByteArrayLiteral("bool operator!=(const ") + name +
             QByteArrayLiteral("& other) const { return !(*this == other); }") + eol;
  }
  return {};
}

}  // namespace

bool ComparisonOperatorGenerator::isCpp20OrLater(const QString& standard) noexcept {
  const QString s = standard.trimmed().toLower();
  if (s.isEmpty()) return true;
  if (s.contains(QLatin1String("latest"))) return true;
  if (s.contains(QLatin1String("2a")) || s.contains(QLatin1String("2b")) ||
      s.contains(QLatin1String("2c"))) {
    return true;
  }
  if (s.contains(QLatin1String("1z")) || s.contains(QLatin1String("1y")) ||
      s.contains(QLatin1String("0x"))) {
    return false;
  }

  // Extract trailing 2-digit standard year (e.g. c++20, gnu++23, c++17, c++98, 20, 17).
  int digits = 0;
  int value = 0;
  int factor = 1;
  for (qsizetype i = s.size(); i > 0; --i) {
    const QChar ch = s.at(i - 1);
    if (ch >= QLatin1Char('0') && ch <= QLatin1Char('9')) {
      value += (ch.unicode() - u'0') * factor;
      factor *= 10;
      ++digits;
      if (digits == 2) break;
    } else if (digits > 0) {
      break;
    }
  }
  if (digits == 2) {
    // 98 and 03 are pre-C++20; 11/14/17 are pre-C++20; 20..89 are C++20+.
    return value >= 20 && value < 90;
  }
  return true;
}

std::expected<ExistingComparisonOperators, RefactorError>
ComparisonOperatorGenerator::detectExisting(const DocumentSnapshot& snapshot,
                                            ByteOffset cursorOffset) {
  auto clsRes = ConstructorGenerator::inspectEnclosingClass(snapshot, cursorOffset);
  if (!clsRes.has_value()) {
    return std::unexpected(std::move(clsRes.error()));
  }
  const QByteArray src = snapshot.materializeUtf8();
  const std::vector<Token> toks = tokenize(src);
  const std::vector<BraceBlock> blocks = buildBraceTree(toks);
  return scanExistingComparisonOperators(toks, blocks, *clsRes);
}

PlanResult ComparisonOperatorGenerator::generate(const RefactorContext& ctx,
                                                 const ComparisonOperatorOptions& options) {
  if (ctx.readOnly) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::Unsupported,
        QStringLiteral("Document is read-only; comparison operator generation is unavailable.")});
  }

  auto clsRes = ConstructorGenerator::inspectEnclosingClass(ctx.document, ctx.selection.begin);
  if (!clsRes.has_value()) {
    return std::unexpected(std::move(clsRes.error()));
  }
  const EnclosingClassContext& cls = *clsRes;

  // Resolve selected fields strictly in class declaration order.
  const bool hasExplicitFieldSelection =
      !options.selectedFieldNames.empty() || !options.selectedFieldIndices.empty();
  std::set<int> selectedIndices;
  if (!hasExplicitFieldSelection) {
    for (int i = 0; i < static_cast<int>(cls.fields.size()); ++i) selectedIndices.insert(i);
  } else {
    for (int idx : options.selectedFieldIndices) {
      if (idx < 0 || idx >= static_cast<int>(cls.fields.size())) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::InvalidArguments,
            QStringLiteral("Field index %1 is out of range for '%2'.").arg(idx).arg(cls.className)});
      }
      selectedIndices.insert(idx);
    }
    for (const QString& reqName : options.selectedFieldNames) {
      const QString trimmed = reqName.trimmed();
      int foundIdx = -1;
      for (int i = 0; i < static_cast<int>(cls.fields.size()); ++i) {
        if (cls.fields[static_cast<size_t>(i)].name == trimmed) {
          foundIdx = i;
          break;
        }
      }
      if (foundIdx < 0) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::InvalidArguments,
            QStringLiteral("Field '%1' was not found in '%2'.").arg(trimmed, cls.className)});
      }
      selectedIndices.insert(foundIdx);
    }
  }
  std::vector<ClassFieldInfo> selectedFields;
  selectedFields.reserve(selectedIndices.size());
  for (int idx : selectedIndices) {
    selectedFields.push_back(cls.fields[static_cast<size_t>(idx)]);
  }

  const QString effectiveStd = !ctx.language.standard.trimmed().isEmpty()
                                   ? ctx.language.standard
                                   : ctx.document.language.standard;
  const bool cpp20 = options.cpp20Override.value_or(isCpp20OrLater(effectiveStd));

  const QByteArray src = ctx.document.materializeUtf8();
  const std::vector<Token> toks = tokenize(src);
  const std::vector<BraceBlock> blocks = buildBraceTree(toks);
  const ExistingComparisonOperators existing = scanExistingComparisonOperators(toks, blocks, cls);

  std::vector<ComparisonOperatorKind> requested = options.operators;
  if (requested.empty()) {
    if (cpp20 && !hasExplicitFieldSelection) {
      requested = {ComparisonOperatorKind::Spaceship};
    } else if (cpp20) {
      requested = {ComparisonOperatorKind::Equal};
    } else {
      requested = {ComparisonOperatorKind::Equal, ComparisonOperatorKind::NotEqual};
    }
  }

  std::vector<ComparisonOperatorKind> toEmit;
  std::set<ComparisonOperatorKind> seen;
  std::vector<QString> diagnostics;
  for (const ComparisonOperatorKind kind : requested) {
    if (!seen.insert(kind).second) continue;
    if (existing.contains(kind)) {
      if (options.skipExisting) continue;
      diagnostics.push_back(
          QStringLiteral("One or more selected comparison operators are already declared in '%1'.")
              .arg(cls.className));
    }
    toEmit.push_back(kind);
  }
  if (toEmit.empty()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("All requested comparison operators are already declared in '%1'.")
            .arg(cls.className)});
  }

  const bool emitsSpaceship = std::find(toEmit.begin(), toEmit.end(),
                                        ComparisonOperatorKind::Spaceship) != toEmit.end();
  if (emitsSpaceship) {
    if (!hasCompareInclude(src)) {
      diagnostics.push_back(
          QStringLiteral("Add '#include <compare>' to use defaulted 'operator<=>'."));
    }
    if (!cpp20) {
      diagnostics.push_back(
          QStringLiteral("Defaulted 'operator<=>' requires C++20 or later (current standard: '%1').")
              .arg(effectiveStd));
    }
    if (hasExplicitFieldSelection) {
      diagnostics.push_back(
          QStringLiteral("Defaulted 'operator<=>' compares all non-static members in declaration order."));
    }
  }

  std::uint64_t insertByte = cls.defaultInsertByte;
  bool emitPublicLabel = cls.needsPublicLabel;
  if (options.insertOffset.has_value()) {
    insertByte = *options.insertOffset;
    if (insertByte <= cls.openBraceByte || insertByte > cls.closeBraceByte ||
        !RefactorValidator::isValidUtf8Boundary(src, insertByte)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidEdits,
          QStringLiteral("Insertion offset must lie inside the enclosing class body.")});
    }
    emitPublicLabel = false;
  }

  const QByteArray eol = detectEol(src);
  const QByteArray classIndent = leadingIndentAt(src, cls.closeBraceByte);
  const QByteArray memberIndent = classIndent + QByteArrayLiteral("  ");
  const bool emitDefaultedEqual = cpp20 && options.preferDefaulted && !hasExplicitFieldSelection;

  QByteArray block;
  if (emitPublicLabel) {
    block += classIndent + QByteArrayLiteral(" public:") + eol;
  }
  for (const ComparisonOperatorKind kind : toEmit) {
    block += emitOperator(kind, cls, selectedFields, emitDefaultedEqual, memberIndent, eol);
  }

  DocumentEdit docEdit;
  docEdit.document = ctx.document.id;
  docEdit.expectedRevision = ctx.document.revision;
  docEdit.edits.push_back(TextEdit{ByteRange{ByteOffset{insertByte}, ByteOffset{insertByte}}, block});

  auto validated = RefactorValidator::validateDocumentEdit(docEdit, ctx.document);
  if (!validated.has_value()) {
    return std::unexpected(std::move(validated.error()));
  }
  docEdit.edits = std::move(*validated);

  RefactorPlan plan;
  plan.title = QStringLiteral("Generate Comparison Operators for '%1'").arg(cls.className);
  plan.description =
      QStringLiteral("Generates %1 comparison operator(s) inside '%2'.")
          .arg(toEmit.size())
          .arg(cls.className);
  plan.documents.push_back(std::move(docEdit));
  plan.diagnostics = std::move(diagnostics);
  plan.requiresPreview = true;
  return plan;
}

}  // namespace gridlock::core::refactor
