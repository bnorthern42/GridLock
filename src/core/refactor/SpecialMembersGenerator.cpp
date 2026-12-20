/**
 * @file SpecialMembersGenerator.cpp
 * @brief Implementation of Rule of 5 detection and RefactorPlan generation.
 */

#include "SpecialMembersGenerator.hpp"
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

enum class ParamRefKind : std::uint8_t {
  None,
  LValueRef,
  RValueRef,
  ByValueClass,
};

struct ParsedParamSummary {
  int totalParams = 0;
  int requiredParams = 0;
  ParamRefKind firstParamKind = ParamRefKind::None;
};

ParsedParamSummary inspectSingleClassParamList(const std::vector<Token>& toks,
                                               size_t openParen,
                                               size_t closeParen,
                                               const QString& className) {
  ParsedParamSummary summary;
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

  // Handle `(void)` as 0 parameters.
  if (paramRanges.size() == 1) {
    const auto [pf, pe] = paramRanges[0];
    size_t codeCount = 0;
    bool isVoid = false;
    for (size_t k = pf; k < pe; ++k) {
      if (isNonCode(toks[k])) continue;
      ++codeCount;
      if (toks[k].kind == TokKind::Ident && toks[k].text == QLatin1String("void")) isVoid = true;
    }
    if (codeCount == 1 && isVoid) return summary;
  }

  summary.totalParams = static_cast<int>(paramRanges.size());
  for (size_t idx = 0; idx < paramRanges.size(); ++idx) {
    const auto [pf, pe] = paramRanges[idx];
    bool hasDefault = false;
    for (size_t k = pf; k < pe; ++k) {
      if (!isNonCode(toks[k]) && toks[k].kind == TokKind::Symbol &&
          toks[k].text == QLatin1String("=")) {
        hasDefault = true;
        break;
      }
    }
    if (!hasDefault) ++summary.requiredParams;

    if (idx == 0) {
      bool sawClassName = false;
      bool sawLRef = false;
      bool sawRRef = false;
      bool sawPtr = false;
      for (size_t k = pf; k < pe; ++k) {
        if (isNonCode(toks[k])) continue;
        if (toks[k].kind == TokKind::Symbol && toks[k].text == QLatin1String("=")) break;
        if (toks[k].kind == TokKind::Ident && toks[k].text == className) {
          sawClassName = true;
        } else if (toks[k].kind == TokKind::Symbol) {
          if (toks[k].text == QLatin1String("&&")) sawRRef = true;
          else if (toks[k].text == QLatin1String("&")) sawLRef = true;
          else if (toks[k].text == QLatin1String("*")) sawPtr = true;
        }
      }
      if (sawClassName && !sawPtr) {
        if (sawRRef) summary.firstParamKind = ParamRefKind::RValueRef;
        else if (sawLRef) summary.firstParamKind = ParamRefKind::LValueRef;
        else summary.firstParamKind = ParamRefKind::ByValueClass;
      }
    }
  }
  return summary;
}

void classifyMemberSignature(const std::vector<Token>& toks,
                             size_t sigStart,
                             size_t openParen,
                             size_t closeParen,
                             const QString& className,
                             ExistingSpecialMembers* out) {
  if (openParen <= sigStart || closeParen <= openParen) return;
  const auto nameTok = prevCodeTok(toks, openParen);
  if (!nameTok.has_value() || *nameTok < sigStart) return;

  const ParsedParamSummary params =
      inspectSingleClassParamList(toks, openParen, closeParen, className);

  // 1. Destructor: `~ ClassName ()`
  if (toks[*nameTok].kind == TokKind::Ident && toks[*nameTok].text == className) {
    const auto beforeName = prevCodeTok(toks, *nameTok);
    if (beforeName.has_value() && *beforeName >= sigStart &&
        toks[*beforeName].kind == TokKind::Symbol && toks[*beforeName].text == QLatin1String("~")) {
      if (params.totalParams == 0) out->hasDestructor = true;
      return;
    }
    // 2. Copy or move constructor: `ClassName(const ClassName&)` / `ClassName(ClassName&&)`
    if (params.requiredParams <= 1 && params.totalParams >= 1) {
      if (params.firstParamKind == ParamRefKind::LValueRef) out->hasCopyConstructor = true;
      else if (params.firstParamKind == ParamRefKind::RValueRef) out->hasMoveConstructor = true;
    }
    return;
  }

  // 3. Copy or move assignment: `operator = (const ClassName&)` / `operator = (ClassName&&)`
  if (toks[*nameTok].kind == TokKind::Symbol && toks[*nameTok].text == QLatin1String("=")) {
    const auto beforeEq = prevCodeTok(toks, *nameTok);
    if (beforeEq.has_value() && *beforeEq >= sigStart && toks[*beforeEq].kind == TokKind::Ident &&
        toks[*beforeEq].text == QLatin1String("operator")) {
      if (params.totalParams == 1) {
        if (params.firstParamKind == ParamRefKind::LValueRef ||
            params.firstParamKind == ParamRefKind::ByValueClass) {
          out->hasCopyAssignment = true;
        } else if (params.firstParamKind == ParamRefKind::RValueRef) {
          out->hasMoveAssignment = true;
        }
      }
    }
  }
}

ExistingSpecialMembers scanExistingSpecialMembers(const std::vector<Token>& toks,
                                                  const std::vector<BraceBlock>& blocks,
                                                  const EnclosingClassContext& cls) {
  ExistingSpecialMembers existing;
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
    if (isNonCode(toks[i])) continue;
    if (toks[i].kind != TokKind::Symbol) continue;
    const QString& s = toks[i].text;
    if (s == QLatin1String("{")) {
      if (braceDepth == 0) {
        // Check if this `{` opens an inline special-member body (`Foo(...) { ... }`).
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
          classifyMemberSignature(toks, stmtStart, *openP, *closeP, cls.className, &existing);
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
        classifyMemberSignature(toks, stmtStart, *openP, *closeP, cls.className, &existing);
      }
      stmtStart = i + 1;
    }
  }
  return existing;
}

QByteArray emitMember(SpecialMemberKind kind,
                      const EnclosingClassContext& cls,
                      const SpecialMembersOptions& opts,
                      const QByteArray& indent,
                      const QByteArray& eol) {
  const QByteArray name = cls.className.toUtf8();
  const QByteArray step = QByteArrayLiteral("  ");
  const QByteArray virtPrefix = opts.virtualDestructor ? QByteArrayLiteral("virtual ") : QByteArray();
  const QByteArray noexSuffix =
      (opts.noexceptMoves && opts.mode != SpecialMemberMode::Delete)
          ? QByteArrayLiteral(" noexcept")
          : QByteArray();

  if (opts.mode == SpecialMemberMode::Default || opts.mode == SpecialMemberMode::Delete) {
    const QByteArray tail = (opts.mode == SpecialMemberMode::Default)
                                ? QByteArrayLiteral(" = default;")
                                : QByteArrayLiteral(" = delete;");
    switch (kind) {
      case SpecialMemberKind::Destructor:
        return indent + virtPrefix + QByteArrayLiteral("~") + name + QByteArrayLiteral("()") + tail + eol;
      case SpecialMemberKind::CopyConstructor:
        return indent + name + QByteArrayLiteral("(const ") + name + QByteArrayLiteral("&)") + tail + eol;
      case SpecialMemberKind::CopyAssignment:
        return indent + name + QByteArrayLiteral("& operator=(const ") + name +
               QByteArrayLiteral("&)") + tail + eol;
      case SpecialMemberKind::MoveConstructor:
        return indent + name + QByteArrayLiteral("(") + name + QByteArrayLiteral("&&)") +
               noexSuffix + tail + eol;
      case SpecialMemberKind::MoveAssignment:
        return indent + name + QByteArrayLiteral("& operator=(") + name + QByteArrayLiteral("&&)") +
               noexSuffix + tail + eol;
    }
  }

  // Stub mode: emit clean member-wise bodies (with `return *this;` on assignment operators).
  switch (kind) {
    case SpecialMemberKind::Destructor:
      return indent + virtPrefix + QByteArrayLiteral("~") + name + QByteArrayLiteral("() {}") + eol;
    case SpecialMemberKind::CopyConstructor: {
      QStringList inits;
      for (const auto& f : cls.fields) {
        inits.append(QStringLiteral("%1(other.%1)").arg(f.name));
      }
      QByteArray out = indent + name + QByteArrayLiteral("(const ") + name +
                       QByteArrayLiteral("& other)");
      if (!inits.isEmpty()) {
        out += eol + indent + QByteArrayLiteral("    : ") +
               inits.join(QStringLiteral(", ")).toUtf8() + QByteArrayLiteral(" {}") + eol;
      } else {
        out += QByteArrayLiteral(" {}") + eol;
      }
      return out;
    }
    case SpecialMemberKind::CopyAssignment: {
      QByteArray out = indent + name + QByteArrayLiteral("& operator=(const ") + name +
                       QByteArrayLiteral("& other) {") + eol;
      out += indent + step + QByteArrayLiteral("if (this != &other) {") + eol;
      for (const auto& f : cls.fields) {
        if (f.isConst || f.isReference) continue;
        out += indent + step + step + f.name.toUtf8() + QByteArrayLiteral(" = other.") +
               f.name.toUtf8() + QByteArrayLiteral(";") + eol;
      }
      out += indent + step + QByteArrayLiteral("}") + eol;
      out += indent + step + QByteArrayLiteral("return *this;") + eol;
      out += indent + QByteArrayLiteral("}") + eol;
      return out;
    }
    case SpecialMemberKind::MoveConstructor: {
      QStringList inits;
      for (const auto& f : cls.fields) {
        const bool useMove = !f.isReference && !isTrivialValueType(f.type);
        inits.append(useMove ? QStringLiteral("%1(std::move(other.%1))").arg(f.name)
                             : QStringLiteral("%1(other.%1)").arg(f.name));
      }
      QByteArray out = indent + name + QByteArrayLiteral("(") + name +
                       QByteArrayLiteral("&& other)") + noexSuffix;
      if (!inits.isEmpty()) {
        out += eol + indent + QByteArrayLiteral("    : ") +
               inits.join(QStringLiteral(", ")).toUtf8() + QByteArrayLiteral(" {}") + eol;
      } else {
        out += QByteArrayLiteral(" {}") + eol;
      }
      return out;
    }
    case SpecialMemberKind::MoveAssignment: {
      QByteArray out = indent + name + QByteArrayLiteral("& operator=(") + name +
                       QByteArrayLiteral("&& other)") + noexSuffix + QByteArrayLiteral(" {") + eol;
      out += indent + step + QByteArrayLiteral("if (this != &other) {") + eol;
      for (const auto& f : cls.fields) {
        if (f.isConst || f.isReference) continue;
        const bool useMove = !isTrivialValueType(f.type);
        out += indent + step + step + f.name.toUtf8() +
               (useMove ? QByteArrayLiteral(" = std::move(other.")
                        : QByteArrayLiteral(" = other.")) +
               f.name.toUtf8() +
               (useMove ? QByteArrayLiteral(");") : QByteArrayLiteral(";")) + eol;
      }
      out += indent + step + QByteArrayLiteral("}") + eol;
      out += indent + step + QByteArrayLiteral("return *this;") + eol;
      out += indent + QByteArrayLiteral("}") + eol;
      return out;
    }
  }
  return {};
}

}  // namespace

std::expected<ExistingSpecialMembers, RefactorError> SpecialMembersGenerator::detectExisting(
    const DocumentSnapshot& snapshot,
    ByteOffset cursorOffset) {
  auto clsRes = ConstructorGenerator::inspectEnclosingClass(snapshot, cursorOffset);
  if (!clsRes.has_value()) {
    return std::unexpected(std::move(clsRes.error()));
  }
  const QByteArray src = snapshot.materializeUtf8();
  const std::vector<Token> toks = tokenize(src);
  const std::vector<BraceBlock> blocks = buildBraceTree(toks);
  return scanExistingSpecialMembers(toks, blocks, *clsRes);
}

PlanResult SpecialMembersGenerator::generate(const RefactorContext& ctx,
                                             const SpecialMembersOptions& options) {
  if (ctx.readOnly) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::Unsupported,
        QStringLiteral("Document is read-only; special member generation is unavailable.")});
  }

  auto clsRes = ConstructorGenerator::inspectEnclosingClass(ctx.document, ctx.selection.begin);
  if (!clsRes.has_value()) {
    return std::unexpected(std::move(clsRes.error()));
  }
  const EnclosingClassContext& cls = *clsRes;

  const QByteArray src = ctx.document.materializeUtf8();
  const std::vector<Token> toks = tokenize(src);
  const std::vector<BraceBlock> blocks = buildBraceTree(toks);
  const ExistingSpecialMembers existing = scanExistingSpecialMembers(toks, blocks, cls);

  const std::vector<SpecialMemberKind> requested =
      options.members.empty() ? SpecialMembersOptions::ruleOfFive() : options.members;

  std::vector<SpecialMemberKind> toEmit;
  std::set<SpecialMemberKind> seen;
  std::vector<QString> diagnostics;
  for (const SpecialMemberKind kind : requested) {
    if (!seen.insert(kind).second) continue;
    if (existing.contains(kind)) {
      if (options.skipExisting) continue;
      diagnostics.push_back(
          QStringLiteral("One or more selected special members are already declared in '%1'.")
              .arg(cls.className));
    }
    toEmit.push_back(kind);
  }
  if (toEmit.empty()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("All requested special member functions are already declared in '%1'.")
            .arg(cls.className)});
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

  QByteArray block;
  if (emitPublicLabel) {
    block += classIndent + QByteArrayLiteral(" public:") + eol;
  }
  for (const SpecialMemberKind kind : toEmit) {
    block += emitMember(kind, cls, options, memberIndent, eol);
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
  plan.title = QStringLiteral("Generate Special Members for '%1'").arg(cls.className);
  plan.description =
      QStringLiteral("Generates %1 Rule of 5 special member declaration(s) inside '%2'.")
          .arg(toEmit.size())
          .arg(cls.className);
  plan.documents.push_back(std::move(docEdit));
  plan.diagnostics = std::move(diagnostics);
  plan.requiresPreview = true;
  return plan;
}

}  // namespace gridlock::core::refactor
