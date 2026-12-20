/**
 * @file ConstructorGenerator.cpp
 * @brief Implementation of C++ class/struct field parsing and constructor RefactorPlan generation.
 */

#include "ConstructorGenerator.hpp"
#include "ExtractRefactorSyntax.hpp"
#include "RefactorValidator.hpp"

#include <QByteArray>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <set>

namespace gridlock::core::refactor {

namespace {

using namespace extract_detail;

QString normalizeType(const QString& raw) {
  QString out;
  bool prevSpace = false;
  for (const QChar ch : raw.trimmed()) {
    if (ch.isSpace()) {
      if (!prevSpace && !out.isEmpty()) out += QLatin1Char(' ');
      prevSpace = true;
    } else {
      out += ch;
      prevSpace = false;
    }
  }
  out.replace(QStringLiteral(" :: "), QStringLiteral("::"));
  out.replace(QStringLiteral(" < "), QStringLiteral("<"));
  out.replace(QStringLiteral(" <"), QStringLiteral("<"));
  out.replace(QStringLiteral("< "), QStringLiteral("<"));
  out.replace(QStringLiteral(" >"), QStringLiteral(">"));
  out.replace(QStringLiteral(" *"), QStringLiteral("*"));
  out.replace(QStringLiteral(" &"), QStringLiteral("&"));
  return out.trimmed();
}

struct DetectedClassHeader {
  QString name;
  bool isStruct = false;
  int blockIdx = -1;
};

std::optional<DetectedClassHeader> detectClassAtBlock(const std::vector<Token>& toks,
                                                      const std::vector<BraceBlock>& blocks,
                                                      int blockIdx) {
  if (blockIdx < 0) return std::nullopt;
  const BraceBlock& b = blocks[static_cast<size_t>(blockIdx)];
  if (b.closeByte == 0) return std::nullopt;

  size_t scan = b.openTok;
  const size_t limit = (b.parent >= 0) ? blocks[static_cast<size_t>(b.parent)].openTok : 0;
  std::optional<size_t> kwPos;
  bool isStruct = false;
  while (scan > limit) {
    --scan;
    if (isNonCode(toks[scan])) continue;
    if (toks[scan].kind == TokKind::Symbol &&
        (toks[scan].text == QLatin1String(";") || toks[scan].text == QLatin1String("{") ||
         toks[scan].text == QLatin1String("}"))) {
      break;
    }
    if (toks[scan].kind == TokKind::Ident &&
        (toks[scan].text == QLatin1String("class") || toks[scan].text == QLatin1String("struct"))) {
      kwPos = scan;
      isStruct = (toks[scan].text == QLatin1String("struct"));
      break;
    }
  }
  if (!kwPos.has_value()) return std::nullopt;

  // Skip optional attributes / export macros between `class`/`struct` and the final name before
  // `:` or `final` or `{`.
  std::optional<size_t> nameTok;
  for (size_t i = *kwPos + 1; i < b.openTok; ++i) {
    if (isNonCode(toks[i])) continue;
    if (toks[i].kind == TokKind::Symbol && toks[i].text == QLatin1String(":")) break;
    if (toks[i].kind == TokKind::Ident) {
      if (toks[i].text == QLatin1String("final")) break;
      nameTok = i;
    }
  }
  if (!nameTok.has_value()) return std::nullopt;
  return DetectedClassHeader{toks[*nameTok].text, isStruct, blockIdx};
}

std::optional<ClassFieldInfo> parseClassMemberField(QByteArrayView src,
                                                    const std::vector<Token>& toks,
                                                    size_t stmtStart,
                                                    size_t stmtEnd,
                                                    AccessSpecifier access,
                                                    int declIndex) {
  size_t first = stmtStart;
  while (first < stmtEnd && isNonCode(toks[first])) ++first;
  if (first >= stmtEnd) return std::nullopt;

  // Reject statements containing static, constexpr, typedef, using, friend, virtual, enum, etc.
  int angle = 0;
  int paren = 0;
  int bracket = 0;
  size_t initTok = stmtEnd;
  for (size_t i = first; i < stmtEnd; ++i) {
    if (isNonCode(toks[i])) continue;
    if (toks[i].kind == TokKind::Ident) {
      const QString& w = toks[i].text;
      if (angle == 0 && paren == 0 && bracket == 0 &&
          (w == QLatin1String("static") || w == QLatin1String("constexpr") ||
           w == QLatin1String("constinit") || w == QLatin1String("consteval") ||
           w == QLatin1String("typedef") || w == QLatin1String("using") ||
           w == QLatin1String("friend") || w == QLatin1String("virtual") ||
           w == QLatin1String("inline") || w == QLatin1String("explicit") ||
           w == QLatin1String("enum") || w == QLatin1String("class") ||
           w == QLatin1String("struct") || w == QLatin1String("union") ||
           w == QLatin1String("template") || w == QLatin1String("operator"))) {
        return std::nullopt;
      }
    } else if (toks[i].kind == TokKind::Symbol) {
      const QString& s = toks[i].text;
      if (s == QLatin1String("<")) ++angle;
      else if (s == QLatin1String(">") && angle > 0) --angle;
      else if (s == QLatin1String("(")) {
        if (angle == 0 && paren == 0 && bracket == 0 && initTok == stmtEnd) {
          // Top-level `(` before any `=` or `{` indicates a method declaration.
          return std::nullopt;
        }
        ++paren;
      } else if (s == QLatin1String(")") && paren > 0) --paren;
      else if (s == QLatin1String("[")) ++bracket;
      else if (s == QLatin1String("]") && bracket > 0) --bracket;
      else if (angle == 0 && paren == 0 && bracket == 0 && initTok == stmtEnd &&
               (s == QLatin1String("=") || s == QLatin1String("{"))) {
        initTok = i;
        break;
      }
    }
  }

  // Locate the field name as the final identifier before `initTok` (skipping array `[...]` or
  // bitfield `: N` suffixes).
  size_t nameEnd = initTok;
  for (size_t i = first; i < initTok; ++i) {
    if (toks[i].kind == TokKind::Symbol && toks[i].text == QLatin1String(":")) {
      nameEnd = i;
      break;
    }
  }
  size_t scan = nameEnd;
  while (scan > first) {
    --scan;
    if (isNonCode(toks[scan])) continue;
    if (toks[scan].kind == TokKind::Symbol && toks[scan].text == QLatin1String("]")) {
      int b = 1;
      while (scan > first && b > 0) {
        --scan;
        if (toks[scan].kind == TokKind::Symbol) {
          if (toks[scan].text == QLatin1String("]")) ++b;
          else if (toks[scan].text == QLatin1String("[")) --b;
        }
      }
      continue;
    }
    break;
  }
  if (scan <= first || toks[scan].kind != TokKind::Ident) return std::nullopt;
  const QString fieldName = toks[scan].text;
  if (cppKeywords().contains(fieldName)) return std::nullopt;

  bool isConst = false;
  bool isRef = false;
  QStringList typeParts;
  for (size_t i = first; i < scan; ++i) {
    if (isNonCode(toks[i])) continue;
    const QString& t = toks[i].text;
    if (t == QLatin1String("mutable") || t == QLatin1String("volatile")) continue;
    if (t == QLatin1String("const") && i == first) {
      isConst = true;
    }
    if (t == QLatin1String("&")) {
      isRef = true;
    }
    typeParts.append(t);
  }
  const QString fieldType = normalizeType(typeParts.join(QLatin1Char(' ')));
  if (fieldType.isEmpty()) return std::nullopt;

  ClassFieldInfo info;
  info.type = fieldType;
  info.name = fieldName;
  info.access = access;
  info.isConst = isConst;
  info.isReference = isRef;
  info.declarationOffset = toks[first].begin;
  info.declarationIndex = declIndex;

  if (initTok < stmtEnd) {
    info.hasDefaultInitializer = true;
    const std::uint64_t valBegin =
        (toks[initTok].text == QLatin1String("=") && initTok + 1 < stmtEnd)
            ? toks[initTok + 1].begin
            : toks[initTok].begin;
    const std::uint64_t valEnd = toks[stmtEnd - 1].end;
    if (valEnd >= valBegin && valEnd <= static_cast<std::uint64_t>(src.size())) {
      info.defaultInitializer =
          QString::fromUtf8(src.data() + valBegin, static_cast<qsizetype>(valEnd - valBegin))
              .trimmed();
    }
  }
  return info;
}

QString stripOuterConst(const QString& type) {
  QString t = type.trimmed();
  if (t.startsWith(QStringLiteral("const "))) {
    return t.mid(6).trimmed();
  }
  return t;
}

std::uint64_t nextLineStartAfter(QByteArrayView src, std::uint64_t offset) noexcept {
  const std::uint64_t n = static_cast<std::uint64_t>(src.size());
  std::uint64_t pos = (std::min)(offset, n);
  while (pos < n && src[static_cast<qsizetype>(pos)] != '\n') ++pos;
  if (pos < n && src[static_cast<qsizetype>(pos)] == '\n') ++pos;
  return pos;
}

}  // namespace

QString ConstructorGenerator::parameterNameForField(const QString& fieldName) {
  QString s = fieldName.trimmed();
  if (s.startsWith(QStringLiteral("m_")) && s.size() > 2) {
    s = s.mid(2);
  } else if (s.startsWith(QStringLiteral("s_")) && s.size() > 2) {
    s = s.mid(2);
  }
  while (s.startsWith(QLatin1Char('_')) && s.size() > 1) s.remove(0, 1);
  while (s.endsWith(QLatin1Char('_')) && s.size() > 1) s.chop(1);
  if (s.isEmpty() || !isValidIdentifierName(s)) {
    return fieldName.trimmed();
  }
  return s;
}

std::expected<EnclosingClassContext, RefactorError> ConstructorGenerator::inspectEnclosingClass(
    const DocumentSnapshot& snapshot,
    ByteOffset cursorOffset) {
  const QByteArray src = snapshot.materializeUtf8();
  if (cursorOffset.value > static_cast<std::uint64_t>(src.size())) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidEdits,
        QStringLiteral("Cursor offset extends past the end of the document.")});
  }
  if (!RefactorValidator::isValidUtf8Boundary(src, cursorOffset.value)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidEdits,
        QStringLiteral("Cursor offset does not lie on a valid UTF-8 code-point boundary.")});
  }

  const std::vector<Token> toks = tokenize(src);
  const std::vector<BraceBlock> blocks = buildBraceTree(toks);

  const int curBlock = blockAtOffset(blocks, cursorOffset.value);
  std::optional<DetectedClassHeader> detected;
  for (int blk = curBlock; blk >= 0; blk = blocks[static_cast<size_t>(blk)].parent) {
    if (auto hdr = detectClassAtBlock(toks, blocks, blk); hdr.has_value()) {
      detected = std::move(*hdr);
      break;
    }
  }
  if (!detected.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidEdits,
        QStringLiteral("Cursor is not inside a C++ class or struct definition.")});
  }

  const BraceBlock& cb = blocks[static_cast<size_t>(detected->blockIdx)];
  EnclosingClassContext ctx;
  ctx.className = detected->name;
  ctx.isStruct = detected->isStruct;
  ctx.openBraceByte = cb.openByte;
  ctx.closeBraceByte = (cb.closeByte > 0) ? (cb.closeByte - 1) : 0;

  AccessSpecifier currentAccess =
      detected->isStruct ? AccessSpecifier::Public : AccessSpecifier::Private;
  std::optional<std::uint64_t> firstPublicInsertByte;
  if (detected->isStruct) {
    firstPublicInsertByte = nextLineStartAfter(src, cb.openByte);
  }

  size_t stmtStart = cb.openTok + 1;
  int depth = 0;
  int fieldIndex = 0;
  for (size_t i = cb.openTok + 1; i < cb.closeTok; ++i) {
    if (isNonCode(toks[i])) continue;
    if (toks[i].kind == TokKind::Symbol) {
      const QString& s = toks[i].text;
      if (s == QLatin1String("{")) {
        ++depth;
      } else if (s == QLatin1String("}")) {
        if (depth > 0) --depth;
        if (depth == 0) {
          // If closing brace is immediately followed by `;`, let the `;` branch parse default
          // brace-initialized fields like `std::string name_{"a"};`! Only reset `stmtStart` for
          // inline method definitions (not followed by `;` or preceded by `)`).
          const auto nxt = nextCodeTok(toks, i);
          const bool followedBySemi = nxt.has_value() && toks[*nxt].text == QLatin1String(";");
          bool looksLikeMethod = false;
          for (size_t k = stmtStart; k < i; ++k) {
            if (toks[k].kind == TokKind::Symbol && toks[k].text == QLatin1String("(")) {
              looksLikeMethod = true;
              break;
            }
            if (toks[k].kind == TokKind::Symbol &&
                (toks[k].text == QLatin1String("=") || toks[k].text == QLatin1String("{"))) {
              break;
            }
          }
          if (looksLikeMethod || !followedBySemi) {
            stmtStart = i + 1;
          }
        }
      } else if (depth == 0 && s == QLatin1String(":")) {
        const auto prev = prevCodeTok(toks, i);
        if (prev.has_value() && toks[*prev].kind == TokKind::Ident) {
          const QString& label = toks[*prev].text;
          if (label == QLatin1String("public")) {
            currentAccess = AccessSpecifier::Public;
            if (!firstPublicInsertByte.has_value()) {
              firstPublicInsertByte = nextLineStartAfter(src, toks[i].end);
            }
            stmtStart = i + 1;
          } else if (label == QLatin1String("protected")) {
            currentAccess = AccessSpecifier::Protected;
            stmtStart = i + 1;
          } else if (label == QLatin1String("private")) {
            currentAccess = AccessSpecifier::Private;
            stmtStart = i + 1;
          }
        }
      } else if (depth == 0 && s == QLatin1String(";")) {
        if (auto field = parseClassMemberField(src, toks, stmtStart, i, currentAccess, fieldIndex);
            field.has_value()) {
          ctx.fields.push_back(std::move(*field));
          ++fieldIndex;
        }
        stmtStart = i + 1;
      }
    }
  }

  if (firstPublicInsertByte.has_value()) {
    ctx.defaultInsertByte = *firstPublicInsertByte;
    ctx.needsPublicLabel = false;
  } else {
    ctx.defaultInsertByte = lineStartOffset(src, ctx.closeBraceByte);
    ctx.needsPublicLabel = !ctx.isStruct;
  }
  return ctx;
}

PlanResult ConstructorGenerator::generate(const RefactorContext& ctx,
                                          const ConstructorOptions& options) {
  if (ctx.readOnly) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::Unsupported,
        QStringLiteral("Document is read-only; constructor generation is unavailable.")});
  }

  auto classRes = inspectEnclosingClass(ctx.document, ctx.selection.begin);
  if (!classRes.has_value()) {
    return std::unexpected(std::move(classRes.error()));
  }
  const EnclosingClassContext& cls = *classRes;

  // Resolve selected fields strictly in class declaration order (preventing -Wreorder warnings).
  std::set<int> selectedIndices;
  if (options.selectedFieldNames.empty() && options.selectedFieldIndices.empty()) {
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

  const QByteArray src = ctx.document.materializeUtf8();
  const QByteArray eol = detectEol(src);

  std::uint64_t insertByte = cls.defaultInsertByte;
  bool emitPublicLabel = cls.needsPublicLabel;
  if (options.insertOffset.has_value()) {
    insertByte = *options.insertOffset;
    if (insertByte <= cls.openBraceByte || insertByte > cls.closeBraceByte ||
        !RefactorValidator::isValidUtf8Boundary(src, insertByte)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidEdits,
          QStringLiteral("Constructor insertion offset must lie inside the enclosing class body.")});
    }
    emitPublicLabel = false;
  }

  const QByteArray classIndent = leadingIndentAt(src, cls.closeBraceByte);
  const QByteArray memberIndent = classIndent + QByteArrayLiteral("  ");

  // Build parameter list & declaration-ordered initializer list.
  QStringList paramDecls;
  QStringList initList;
  QSet<QString> usedParamNames;

  for (int idx : selectedIndices) {
    const ClassFieldInfo& f = cls.fields[static_cast<size_t>(idx)];
    QString paramName = parameterNameForField(f.name);
    if (usedParamNames.contains(paramName)) {
      int suffix = 2;
      while (usedParamNames.contains(paramName + QString::number(suffix))) ++suffix;
      paramName += QString::number(suffix);
    }
    usedParamNames.insert(paramName);

    const QString bareType = stripOuterConst(f.type);
    if (f.isReference) {
      paramDecls.append(f.type + QLatin1Char(' ') + paramName);
      initList.append(QStringLiteral("%1(%2)").arg(f.name, paramName));
    } else if (isTrivialValueType(bareType)) {
      paramDecls.append(bareType + QLatin1Char(' ') + paramName);
      initList.append(QStringLiteral("%1(%2)").arg(f.name, paramName));
    } else if (options.nonTrivialPassMode == NonTrivialPassMode::ConstReference) {
      paramDecls.append(QStringLiteral("const ") + bareType + QStringLiteral("& ") + paramName);
      initList.append(QStringLiteral("%1(%2)").arg(f.name, paramName));
    } else {
      paramDecls.append(bareType + QLatin1Char(' ') + paramName);
      initList.append(QStringLiteral("%1(std::move(%2))").arg(f.name, paramName));
    }
  }

  const bool useExplicit = options.markExplicit.value_or(selectedIndices.size() == 1);
  QByteArray ctorText;
  if (emitPublicLabel) {
    ctorText += classIndent + QByteArrayLiteral(" public:") + eol;
  }
  ctorText += memberIndent;
  if (useExplicit) ctorText += QByteArrayLiteral("explicit ");
  ctorText += cls.className.toUtf8() + QByteArrayLiteral("(") +
              paramDecls.join(QStringLiteral(", ")).toUtf8() + QByteArrayLiteral(")");
  if (!initList.isEmpty()) {
    ctorText += eol + memberIndent + QByteArrayLiteral("    : ") +
                initList.join(QStringLiteral(", ")).toUtf8() + QByteArrayLiteral(" {}") + eol;
  } else {
    ctorText += QByteArrayLiteral(" = default;") + eol;
  }

  DocumentEdit docEdit;
  docEdit.document = ctx.document.id;
  docEdit.expectedRevision = ctx.document.revision;
  docEdit.edits.push_back(TextEdit{ByteRange{ByteOffset{insertByte}, ByteOffset{insertByte}}, ctorText});

  auto validated = RefactorValidator::validateDocumentEdit(docEdit, ctx.document);
  if (!validated.has_value()) {
    return std::unexpected(std::move(validated.error()));
  }
  docEdit.edits = std::move(*validated);

  RefactorPlan plan;
  plan.title = QStringLiteral("Generate Constructor for '%1'").arg(cls.className);
  plan.description =
      QStringLiteral("Generates a %1-argument constructor with declaration-ordered initializers.")
          .arg(selectedIndices.size());
  plan.documents.push_back(std::move(docEdit));
  plan.requiresPreview = true;
  return plan;
}

}  // namespace gridlock::core::refactor
