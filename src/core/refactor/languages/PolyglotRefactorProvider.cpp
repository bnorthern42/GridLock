/**
 * @file PolyglotRefactorProvider.cpp
 * @brief Safe lexical refactoring actions for Rust (`.rs`), Zig (`.zig`), and Odin (`.odin`):
 *        local/buffer rename, extract variable/constant, conservative typed extract function/proc,
 *        and block comments (Rust & Odin only; Zig uses `//` line comments only).
 */

#include "PolyglotRefactorProvider.hpp"
#include "BlockCommentAction.hpp"
#include "LineCommentAction.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace gridlock::core::refactor {

namespace {

[[nodiscard]] std::string_view slice(QByteArrayView utf8, const LexToken& t) noexcept {
  return std::string_view(utf8.data() + t.begin, static_cast<size_t>(t.end - t.begin));
}

[[nodiscard]] bool isMemberOrPathTail(QByteArrayView utf8,
                                      const std::vector<LexToken>& tokens,
                                      size_t idx,
                                      PolyglotLexMode mode) noexcept {
  if (idx == 0) return false;
  const LexToken& prev = tokens[idx - 1];
  if (prev.kind != LexTokenKind::Punct) return false;
  const std::string_view p = slice(utf8, prev);
  if (p == ".") return true;
  if (mode == PolyglotLexMode::Rust && p == "::") return true;
  return false;
}

[[nodiscard]] bool isRustMacroOrPathPrefix(QByteArrayView utf8,
                                           const std::vector<LexToken>& tokens,
                                           size_t idx,
                                           PolyglotLexMode mode) noexcept {
  if (idx + 1 >= tokens.size()) return false;
  const LexToken& next = tokens[idx + 1];
  if (next.kind != LexTokenKind::Punct) return false;
  const std::string_view n = slice(utf8, next);
  if (mode == PolyglotLexMode::Rust && (n == "!" || n == "::")) return true;
  return false;
}

[[nodiscard]] QString languageServerHint(PolyglotLexMode mode) {
  switch (mode) {
    case PolyglotLexMode::Rust: return QStringLiteral("rust-analyzer");
    case PolyglotLexMode::Zig: return QStringLiteral("zls");
    case PolyglotLexMode::Odin: return QStringLiteral("ols");
  }
  return QStringLiteral("an LSP server");
}

[[nodiscard]] QString trimAscii(std::string_view sv) {
  size_t s = 0;
  size_t e = sv.size();
  while (s < e && (sv[s] == ' ' || sv[s] == '\t' || sv[s] == '\r' || sv[s] == '\n')) ++s;
  while (e > s && (sv[e - 1] == ' ' || sv[e - 1] == '\t' || sv[e - 1] == '\r' || sv[e - 1] == '\n')) --e;
  return QString::fromUtf8(sv.data() + s, static_cast<qsizetype>(e - s));
}

// Parses explicit `name: Type` (and Odin grouped `a, b: Type`) parameter lists inside `(...)`.
void collectTypedParams(QByteArrayView utf8,
                        std::uint64_t paramOpenParen,
                        std::uint64_t paramCloseParen,
                        PolyglotLexMode mode,
                        std::unordered_map<std::string, QString>& typedVars) {
  if (paramCloseParen <= paramOpenParen + 1) return;
  const std::string_view raw(utf8.data() + paramOpenParen + 1,
                             static_cast<size_t>(paramCloseParen - paramOpenParen - 2));

  // Split top-level comma chunks (respecting nested (), [], {}, <>).
  std::vector<std::string_view> parts;
  int p = 0, b = 0, c = 0, a = 0;
  size_t start = 0;
  for (size_t i = 0; i < raw.size(); ++i) {
    const char ch = raw[i];
    if (ch == '(') ++p;
    else if (ch == ')') --p;
    else if (ch == '[') ++b;
    else if (ch == ']') --b;
    else if (ch == '{') ++c;
    else if (ch == '}') --c;
    else if (ch == '<') ++a;
    else if (ch == '>') { if (a > 0) --a; }
    else if (ch == ',' && p == 0 && b == 0 && c == 0 && a == 0) {
      parts.push_back(raw.substr(start, i - start));
      start = i + 1;
    }
  }
  if (start < raw.size()) parts.push_back(raw.substr(start));

  std::vector<std::string> pendingOdinNames;
  for (std::string_view chunk : parts) {
    const QString trimmed = trimAscii(chunk);
    if (trimmed.isEmpty()) continue;
    const QByteArray cBytes = trimmed.toUtf8();
    const qsizetype colon = cBytes.indexOf(':');
    if (colon < 0) {
      if (mode == PolyglotLexMode::Odin) {
        QString nm = trimmed;
        if (nm.startsWith(QLatin1String("using "))) nm = nm.mid(6).trimmed();
        if (isValidPolyglotIdentifier(nm, mode)) pendingOdinNames.push_back(nm.toStdString());
      }
      continue;
    }
    QString lhs = QString::fromUtf8(cBytes.left(colon)).trimmed();
    QString rhs = QString::fromUtf8(cBytes.mid(colon + 1)).trimmed();
    // Strip default value (`= ...`) if present.
    if (const qsizetype eq = rhs.indexOf(QLatin1Char('=')); eq >= 0) {
      rhs = rhs.left(eq).trimmed();
    }
    if (mode == PolyglotLexMode::Rust && lhs.startsWith(QLatin1String("mut "))) {
      lhs = lhs.mid(4).trimmed();
    }
    if (mode == PolyglotLexMode::Odin && lhs.startsWith(QLatin1String("using "))) {
      lhs = lhs.mid(6).trimmed();
    }
    if (rhs.isEmpty()) {
      pendingOdinNames.clear();
      continue;
    }
    if (isValidPolyglotIdentifier(lhs, mode)) {
      for (const std::string& prevName : pendingOdinNames) {
        typedVars[prevName] = rhs;
      }
      pendingOdinNames.clear();
      typedVars[lhs.toStdString()] = rhs;
    } else {
      pendingOdinNames.clear();
    }
  }
}

// Collects explicit local declarations `let [mut] x: T = ...`, `const/var x: T = ...`, `x: T = ...`
// appearing inside `[rangeStart, rangeEnd)`.
void collectExplicitTypedLocals(QByteArrayView utf8,
                                const std::vector<LexToken>& tokens,
                                std::uint64_t rangeStart,
                                std::uint64_t rangeEnd,
                                PolyglotLexMode mode,
                                std::unordered_map<std::string, QString>& typedVars,
                                std::unordered_set<std::string>& declaredNames) {
  for (size_t i = 0; i < tokens.size(); ++i) {
    if (tokens[i].begin < rangeStart || tokens[i].end > rangeEnd) continue;
    if (tokens[i].kind != LexTokenKind::Identifier) continue;
    const std::string_view w = slice(utf8, tokens[i]);

    size_t nameIdx = SIZE_MAX;
    if (mode == PolyglotLexMode::Rust && w == "let") {
      size_t j = i + 1;
      if (j < tokens.size() && slice(utf8, tokens[j]) == "mut") ++j;
      if (j < tokens.size() && tokens[j].kind == LexTokenKind::Identifier && tokens[j].end <= rangeEnd) {
        nameIdx = j;
      }
    } else if (mode == PolyglotLexMode::Zig && (w == "const" || w == "var")) {
      if (i + 1 < tokens.size() && tokens[i + 1].kind == LexTokenKind::Identifier &&
          tokens[i + 1].end <= rangeEnd) {
        nameIdx = i + 1;
      }
    } else if (mode == PolyglotLexMode::Odin && !isPolyglotKeyword(w, mode)) {
      if (i + 1 < tokens.size() && tokens[i + 1].kind == LexTokenKind::Punct &&
          tokens[i + 1].end <= rangeEnd) {
        const std::string_view p = slice(utf8, tokens[i + 1]);
        if (p == ":=" || p == ":") {
          nameIdx = i;
        }
      }
    }

    if (nameIdx == SIZE_MAX) continue;
    const std::string varName(slice(utf8, tokens[nameIdx]));
    declaredNames.insert(varName);

    // Check for explicit `: Type` immediately after `nameIdx`.
    if (nameIdx + 1 < tokens.size() && tokens[nameIdx + 1].kind == LexTokenKind::Punct &&
        slice(utf8, tokens[nameIdx + 1]) == ":") {
      const std::uint64_t typeStart = tokens[nameIdx + 1].end;
      std::uint64_t typeEnd = typeStart;
      int depth = 0;
      for (size_t k = nameIdx + 2; k < tokens.size() && tokens[k].end <= rangeEnd; ++k) {
        const std::string_view sv = slice(utf8, tokens[k]);
        if (tokens[k].kind == LexTokenKind::Punct) {
          if (sv == "(" || sv == "[" || sv == "{" || sv == "<") ++depth;
          else if (sv == ")" || sv == "]" || sv == "}" || sv == ">") { if (depth > 0) --depth; }
          else if (depth == 0 && (sv == "=" || sv == ";")) break;
        }
        // In Odin, newline ends `x: Type` declaration without `=`.
        if (mode == PolyglotLexMode::Odin && depth == 0 && k > nameIdx + 2) {
          const QByteArrayView gap(utf8.data() + tokens[k - 1].end,
                                   static_cast<qsizetype>(tokens[k].begin - tokens[k - 1].end));
          if (gap.contains('\n')) break;
        }
        typeEnd = tokens[k].end;
      }
      if (typeEnd > typeStart) {
        const QString ty = trimAscii(std::string_view(utf8.data() + typeStart,
                                                      static_cast<size_t>(typeEnd - typeStart)));
        if (!ty.isEmpty()) typedVars[varName] = ty;
      }
    }
  }
}

class PolyglotRenameLocalAction final : public IRefactorAction {
 public:
  explicit PolyglotRenameLocalAction(PolyglotLexMode mode) : m_mode(mode) {}

  [[nodiscard]] ActionDescriptor descriptor() const override {
    return ActionDescriptor{
        .id = PolyglotRefactorProvider::kRenameLocalActionId.toString(),
        .title = QStringLiteral("Rename Local Symbol..."),
        .category = QStringLiteral("Refactor"),
        .requirement = AnalysisRequirement::Text,
        .supportsMultiFile = false,
    };
  }

  [[nodiscard]] Availability availability(const RefactorContext& ctx) const override {
    const Availability base = LineCommentAction::validateSelectionContext(ctx);
    if (!base.isAvailable()) return base;
    const QByteArray bytes = ctx.document.materializeUtf8();
    const auto tokens = tokenizePolyglotCode(bytes, m_mode);
    const auto tokIdx = findIdentifierTokenAtSelection(tokens, ctx.selection);
    if (!tokIdx.has_value()) {
      return Availability{AvailabilityState::InvalidSelection,
                          QStringLiteral("Place cursor on an identifier outside comments and strings.")};
    }
    const std::string_view w = slice(bytes, tokens[*tokIdx]);
    if (isPolyglotKeyword(w, m_mode)) {
      return Availability{AvailabilityState::InvalidSelection,
                          QStringLiteral("Cannot rename reserved language keyword '%1'.")
                              .arg(QString::fromUtf8(w.data(), static_cast<qsizetype>(w.size())))};
    }
    return Availability{AvailabilityState::Available, {}};
  }

  [[nodiscard]] PlanResult plan(const RefactorContext& ctx,
                                const ActionArguments& args,
                                std::stop_token stop = {}) const override {
    if (stop.stop_requested()) {
      return std::unexpected(RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Rename cancelled.")});
    }
    const auto* renameArgs = std::get_if<RenameArgs>(&args);
    if (!renameArgs) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidArguments, QStringLiteral("Rename requires RenameArgs.")});
    }
    const QString newName = renameArgs->newName.trimmed();
    if (!isValidPolyglotIdentifier(newName, m_mode)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidArguments,
          QStringLiteral("'%1' is not a valid non-keyword identifier.").arg(newName)});
    }

    const Availability avail = availability(ctx);
    if (!avail.isAvailable()) {
      return std::unexpected(RefactorError{RefactorErrorCode::InvalidSelection, avail.reason});
    }

    const QByteArray bytes = ctx.document.materializeUtf8();
    const auto tokens = tokenizePolyglotCode(bytes, m_mode);
    const auto tokIdx = findIdentifierTokenAtSelection(tokens, ctx.selection);
    if (!tokIdx.has_value()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection, QStringLiteral("No identifier found at selection.")});
    }
    const std::string targetName(slice(bytes, tokens[*tokIdx]));
    const QByteArray newBytes = newName.toUtf8();
    if (targetName == std::string_view(newBytes.constData(), static_cast<size_t>(newBytes.size()))) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidArguments, QStringLiteral("New symbol name matches current name.")});
    }

    const auto scope = findEnclosingFuncScope(bytes, tokens, tokens[*tokIdx].begin, m_mode);
    const std::uint64_t scopeStart = scope ? scope->paramOpenParen : 0u;
    const std::uint64_t scopeEnd = scope ? scope->bodyCloseBrace : static_cast<std::uint64_t>(bytes.size());

    // Refuse collisions / shadowing inside target scope.
    for (size_t i = 0; i < tokens.size(); ++i) {
      const LexToken& t = tokens[i];
      if (t.begin < scopeStart || t.end > scopeEnd) continue;
      if (t.kind != LexTokenKind::Identifier) continue;
      if (isMemberOrPathTail(bytes, tokens, i, m_mode)) continue;
      if (slice(bytes, t) == std::string_view(newBytes.constData(), static_cast<size_t>(newBytes.size()))) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::SemanticConflict,
            QStringLiteral("Identifier '%1' already exists in target scope and would collide or shadow.")
                .arg(newName)});
      }
    }

    std::vector<TextEdit> edits;
    for (size_t i = 0; i < tokens.size(); ++i) {
      if (stop.stop_requested()) {
        return std::unexpected(RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Rename cancelled.")});
      }
      const LexToken& t = tokens[i];
      if (t.begin < scopeStart || t.end > scopeEnd) continue;
      if (t.kind != LexTokenKind::Identifier) continue;
      if (isMemberOrPathTail(bytes, tokens, i, m_mode)) continue;
      if (isRustMacroOrPathPrefix(bytes, tokens, i, m_mode)) continue;
      if (slice(bytes, t) == targetName) {
        edits.push_back(TextEdit{ByteRange{ByteOffset{t.begin}, ByteOffset{t.end}}, newBytes});
      }
    }
    if (edits.empty()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection, QStringLiteral("No renameable occurrences found in scope.")});
    }

    RefactorPlan plan;
    plan.title = QStringLiteral("Rename '%1' to '%2'")
                     .arg(QString::fromStdString(targetName), newName);
    plan.description = scope
                           ? QStringLiteral("Rename %1 occurrence(s) in enclosing function scope.").arg(edits.size())
                           : QStringLiteral("Rename %1 occurrence(s) in file buffer scope (lexical).").arg(edits.size());
    plan.requiresPreview = false;
    plan.documents.push_back(DocumentEdit{
        .document = ctx.document.id,
        .expectedRevision = ctx.document.revision,
        .edits = std::move(edits),
    });
    return plan;
  }

 private:
  PolyglotLexMode m_mode;
};

class PolyglotExtractVariableAction final : public IRefactorAction {
 public:
  explicit PolyglotExtractVariableAction(PolyglotLexMode mode) : m_mode(mode) {}

  [[nodiscard]] ActionDescriptor descriptor() const override {
    const QString title = (m_mode == PolyglotLexMode::Zig)
                              ? QStringLiteral("Extract Constant...")
                              : QStringLiteral("Extract Local Variable...");
    return ActionDescriptor{
        .id = PolyglotRefactorProvider::kExtractVariableActionId.toString(),
        .title = title,
        .category = QStringLiteral("Refactor"),
        .requirement = AnalysisRequirement::Text,
        .supportsMultiFile = false,
    };
  }

  [[nodiscard]] Availability availability(const RefactorContext& ctx) const override {
    const Availability base = LineCommentAction::validateSelectionContext(ctx);
    if (!base.isAvailable()) return base;
    if (ctx.selection.isEmpty()) {
      return Availability{AvailabilityState::InvalidSelection,
                          QStringLiteral("Select a balanced expression to extract.")};
    }
    const QByteArray bytes = ctx.document.materializeUtf8();
    const auto tokens = tokenizePolyglotCode(bytes, m_mode);
    if (!isBalancedExpressionSelection(bytes, tokens, ctx.selection)) {
      return Availability{AvailabilityState::InvalidSelection,
                          QStringLiteral("Selection must be a balanced expression without top-level ';'.")};
    }
    return Availability{AvailabilityState::Available, {}};
  }

  [[nodiscard]] PlanResult plan(const RefactorContext& ctx,
                                const ActionArguments& args,
                                std::stop_token stop = {}) const override {
    if (stop.stop_requested()) {
      return std::unexpected(RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Extract cancelled.")});
    }
    QString varName = QStringLiteral("extracted");
    if (const auto* vArgs = std::get_if<ExtractVariableArgs>(&args)) {
      varName = vArgs->variableName.trimmed();
    } else if (!std::holds_alternative<NoArgs>(args)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidArguments,
          QStringLiteral("Extract variable expects ExtractVariableArgs or NoArgs.")});
    }
    if (!isValidPolyglotIdentifier(varName, m_mode)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidArguments,
          QStringLiteral("'%1' is not a valid non-keyword identifier.").arg(varName)});
    }

    const Availability avail = availability(ctx);
    if (!avail.isAvailable()) {
      return std::unexpected(RefactorError{RefactorErrorCode::InvalidSelection, avail.reason});
    }

    const QByteArray bytes = ctx.document.materializeUtf8();
    const auto tokens = tokenizePolyglotCode(bytes, m_mode);
    const QByteArray varBytes = varName.toUtf8();

    // Check for collision in enclosing function scope if inside one.
    if (const auto scope = findEnclosingFuncScope(bytes, tokens, ctx.selection.begin.value, m_mode)) {
      for (const LexToken& t : tokens) {
        if (t.begin < scope->paramOpenParen || t.end > scope->bodyCloseBrace) continue;
        if (t.kind == LexTokenKind::Identifier &&
            slice(bytes, t) == std::string_view(varBytes.constData(), static_cast<size_t>(varBytes.size()))) {
          return std::unexpected(RefactorError{
              RefactorErrorCode::SemanticConflict,
              QStringLiteral("Variable '%1' already exists in enclosing scope.").arg(varName)});
        }
      }
    }

    std::uint64_t ts = ctx.selection.begin.value;
    std::uint64_t te = ctx.selection.end.value;
    while (ts < te && (bytes[static_cast<qsizetype>(ts)] == ' ' || bytes[static_cast<qsizetype>(ts)] == '\t')) ++ts;
    while (te > ts && (bytes[static_cast<qsizetype>(te - 1)] == ' ' || bytes[static_cast<qsizetype>(te - 1)] == '\t')) --te;

    const QByteArray exprBytes = bytes.mid(static_cast<qsizetype>(ts), static_cast<qsizetype>(te - ts));
    const std::uint64_t lineStart = polyglotLineStartAt(bytes, ts);
    const QByteArray indent = polyglotLineIndentAt(bytes, ts);
    const QByteArray eol = detectPolyglotEol(bytes);

    QByteArray declLine = indent;
    if (m_mode == PolyglotLexMode::Rust) {
      declLine.append("let ").append(varBytes).append(" = ").append(exprBytes).append(';').append(eol);
    } else if (m_mode == PolyglotLexMode::Zig) {
      declLine.append("const ").append(varBytes).append(" = ").append(exprBytes).append(';').append(eol);
    } else {
      declLine.append(varBytes).append(" := ").append(exprBytes).append(eol);
    }

    std::vector<TextEdit> edits;
    edits.push_back(TextEdit{ByteRange{ByteOffset{lineStart}, ByteOffset{lineStart}}, declLine});
    edits.push_back(TextEdit{ByteRange{ByteOffset{ts}, ByteOffset{te}}, varBytes});

    RefactorPlan plan;
    plan.title = (m_mode == PolyglotLexMode::Zig)
                     ? QStringLiteral("Extract Constant '%1'").arg(varName)
                     : QStringLiteral("Extract Local Variable '%1'").arg(varName);
    plan.description = QStringLiteral("Extract selected expression into '%1'.").arg(varName);
    plan.requiresPreview = false;
    plan.documents.push_back(DocumentEdit{
        .document = ctx.document.id,
        .expectedRevision = ctx.document.revision,
        .edits = std::move(edits),
    });
    return plan;
  }

 private:
  PolyglotLexMode m_mode;
};

class PolyglotExtractFunctionAction final : public IRefactorAction {
 public:
  explicit PolyglotExtractFunctionAction(PolyglotLexMode mode) : m_mode(mode) {}

  [[nodiscard]] ActionDescriptor descriptor() const override {
    const QString title = (m_mode == PolyglotLexMode::Odin)
                              ? QStringLiteral("Extract Procedure...")
                              : QStringLiteral("Extract Function...");
    return ActionDescriptor{
        .id = PolyglotRefactorProvider::kExtractFunctionActionId.toString(),
        .title = title,
        .category = QStringLiteral("Refactor"),
        .requirement = AnalysisRequirement::Text,
        .supportsMultiFile = false,
    };
  }

  [[nodiscard]] Availability availability(const RefactorContext& ctx) const override {
    const Availability base = LineCommentAction::validateSelectionContext(ctx);
    if (!base.isAvailable()) return base;
    if (ctx.selection.isEmpty()) {
      return Availability{AvailabilityState::InvalidSelection,
                          QStringLiteral("Select statements inside a function or procedure to extract.")};
    }
    const QByteArray bytes = ctx.document.materializeUtf8();
    const auto tokens = tokenizePolyglotCode(bytes, m_mode);
    const auto scope = findEnclosingFuncScope(bytes, tokens, ctx.selection.begin.value, m_mode);
    if (!scope.has_value() || ctx.selection.begin.value <= scope->bodyOpenBrace ||
        ctx.selection.end.value >= scope->bodyCloseBrace) {
      return Availability{AvailabilityState::InvalidSelection,
                          QStringLiteral("Selection must lie inside a single enclosing function body.")};
    }
    return Availability{AvailabilityState::Available, {}};
  }

  [[nodiscard]] PlanResult plan(const RefactorContext& ctx,
                                const ActionArguments& args,
                                std::stop_token stop = {}) const override {
    if (stop.stop_requested()) {
      return std::unexpected(RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Extract cancelled.")});
    }
    QString fnName = QStringLiteral("extracted");
    if (const auto* fArgs = std::get_if<ExtractFunctionArgs>(&args)) {
      fnName = fArgs->functionName.trimmed();
    } else if (!std::holds_alternative<NoArgs>(args)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidArguments,
          QStringLiteral("Extract function expects ExtractFunctionArgs or NoArgs.")});
    }
    if (!isValidPolyglotIdentifier(fnName, m_mode)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidArguments,
          QStringLiteral("'%1' is not a valid non-keyword function name.").arg(fnName)});
    }

    const Availability avail = availability(ctx);
    if (!avail.isAvailable()) {
      return std::unexpected(RefactorError{RefactorErrorCode::InvalidSelection, avail.reason});
    }

    const QByteArray bytes = ctx.document.materializeUtf8();
    const auto tokens = tokenizePolyglotCode(bytes, m_mode);
    const auto scope = findEnclosingFuncScope(bytes, tokens, ctx.selection.begin.value, m_mode);
    if (!scope.has_value()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection, QStringLiteral("No enclosing function body found.")});
    }

    const std::uint64_t selS = ctx.selection.begin.value;
    const std::uint64_t selE = ctx.selection.end.value;

    // Verify balanced delimiters and reject unsafe early-exit control flow in selection.
    int paren = 0, brack = 0, brace = 0;
    for (const LexToken& t : tokens) {
      if (t.end <= selS || t.begin >= selE) continue;
      if (t.begin < selS || t.end > selE) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::InvalidSelection, QStringLiteral("Selection cuts across a token boundary.")});
      }
      const std::string_view sv = slice(bytes, t);
      if (t.kind == LexTokenKind::Punct) {
        if (sv == "(") ++paren;
        else if (sv == ")") --paren;
        else if (sv == "[") ++brack;
        else if (sv == "]") --brack;
        else if (sv == "{") ++brace;
        else if (sv == "}") --brace;
        if (paren < 0 || brack < 0 || brace < 0) {
          return std::unexpected(RefactorError{
              RefactorErrorCode::InvalidEdits, QStringLiteral("Selection has unbalanced delimiters.")});
        }
      } else if (t.kind == LexTokenKind::Identifier && brace == 0 &&
                 (sv == "return" || sv == "break" || sv == "continue")) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::SemanticConflict,
            QStringLiteral("Cannot extract selection containing '%1' without semantic control-flow analysis.")
                .arg(QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size())))});
      }
    }
    if (paren != 0 || brack != 0 || brace != 0) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidEdits, QStringLiteral("Selection has unbalanced delimiters.")});
    }

    // Collect explicit types in enclosing function signature + prior statements, and local decls in selection.
    std::unordered_map<std::string, QString> typedVars;
    std::unordered_set<std::string> outerDeclared;
    collectTypedParams(bytes, scope->paramOpenParen, scope->paramCloseParen, m_mode, typedVars);
    for (const auto& [k, _] : typedVars) outerDeclared.insert(k);
    collectExplicitTypedLocals(bytes, tokens, scope->bodyOpenBrace + 1, selS, m_mode, typedVars, outerDeclared);

    std::unordered_map<std::string, QString> selTyped;
    std::unordered_set<std::string> selDeclared;
    collectExplicitTypedLocals(bytes, tokens, selS, selE, m_mode, selTyped, selDeclared);

    // Refuse if a selection-local variable is used after the selection (requires return analysis).
    for (size_t i = 0; i < tokens.size(); ++i) {
      const LexToken& t = tokens[i];
      if (t.begin < selE || t.end > scope->bodyCloseBrace) continue;
      if (t.kind != LexTokenKind::Identifier || isMemberOrPathTail(bytes, tokens, i, m_mode)) continue;
      const std::string name(slice(bytes, t));
      if (selDeclared.contains(name)) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::SemanticConflict,
            QStringLiteral("Variable '%1' is declared in selection and referenced later; semantic return analysis required.")
                .arg(QString::fromStdString(name))});
      }
    }

    // Collect free identifiers referenced inside selection, skipping type annotations & call targets.
    std::vector<std::string> freeVars;
    std::unordered_set<std::string> seenFree;
    bool inTypeAnnot = false;
    int typeDepth = 0;
    for (size_t i = 0; i < tokens.size(); ++i) {
      const LexToken& t = tokens[i];
      if (t.begin < selS || t.end > selE) continue;
      const std::string_view sv = slice(bytes, t);
      if (inTypeAnnot) {
        if (t.kind == LexTokenKind::Punct) {
          if (sv == "(" || sv == "[" || sv == "{" || sv == "<") ++typeDepth;
          else if (sv == ")" || sv == "]" || sv == "}" || sv == ">") { if (typeDepth > 0) --typeDepth; }
          else if (typeDepth == 0 && (sv == "=" || sv == ";")) inTypeAnnot = false;
        }
        if (m_mode == PolyglotLexMode::Odin && typeDepth == 0 && i > 0) {
          const QByteArrayView gap(bytes.constData() + tokens[i - 1].end,
                                   static_cast<qsizetype>(t.begin - tokens[i - 1].end));
          if (gap.contains('\n')) inTypeAnnot = false;
        }
        if (inTypeAnnot) continue;
      }
      if (t.kind == LexTokenKind::Punct && sv == ":" && i > 0 &&
          tokens[i - 1].kind == LexTokenKind::Identifier &&
          selDeclared.contains(std::string(slice(bytes, tokens[i - 1])))) {
        inTypeAnnot = true;
        typeDepth = 0;
        continue;
      }
      if (t.kind != LexTokenKind::Identifier) continue;
      if (isPolyglotKeyword(sv, m_mode)) continue;
      if (isMemberOrPathTail(bytes, tokens, i, m_mode)) continue;
      if (isRustMacroOrPathPrefix(bytes, tokens, i, m_mode)) continue;
      // Skip function call targets `foo(...)`.
      if (i + 1 < tokens.size() && tokens[i + 1].kind == LexTokenKind::Punct &&
          slice(bytes, tokens[i + 1]) == "(") {
        continue;
      }
      const std::string name(sv);
      if (selDeclared.contains(name)) continue;

      // Refuse outer-variable mutation without semantic borrow/pointer analysis.
      if (i + 1 < tokens.size() && tokens[i + 1].kind == LexTokenKind::Punct) {
        const std::string_view op = slice(bytes, tokens[i + 1]);
        if (op == "=" || op == "+=" || op == "-=" || op == "*=" || op == "/=" || op == "%=") {
          return std::unexpected(RefactorError{
              RefactorErrorCode::SemanticConflict,
              QStringLiteral("Cannot extract selection that mutates outer variable '%1' without %2.")
                  .arg(QString::fromStdString(name), languageServerHint(m_mode))});
        }
      }

      if (!typedVars.contains(name)) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::SemanticConflict,
            QStringLiteral("Cannot extract function safely: free variable '%1' lacks an explicit type annotation (requires %2).")
                .arg(QString::fromStdString(name), languageServerHint(m_mode))});
      }
      if (seenFree.insert(name).second) {
        freeVars.push_back(name);
      }
    }

    const QByteArray eol = detectPolyglotEol(bytes);
    const QByteArray callIndent = polyglotLineIndentAt(bytes, selS);
    const QByteArray fnIndent = polyglotLineIndentAt(bytes, scope->declStart);
    const QByteArray selText = bytes.mid(static_cast<qsizetype>(selS), static_cast<qsizetype>(selE - selS));

    QByteArray paramList;
    QByteArray argList;
    for (size_t i = 0; i < freeVars.size(); ++i) {
      if (i > 0) {
        paramList.append(", ");
        argList.append(", ");
      }
      const QByteArray pName(freeVars[i].data(), static_cast<qsizetype>(freeVars[i].size()));
      paramList.append(pName).append(": ").append(typedVars[freeVars[i]].toUtf8());
      argList.append(pName);
    }

    QByteArray fnDef = fnIndent;
    const QByteArray fnBytes = fnName.toUtf8();
    if (m_mode == PolyglotLexMode::Rust) {
      fnDef.append("fn ").append(fnBytes).append('(').append(paramList).append(") {").append(eol);
    } else if (m_mode == PolyglotLexMode::Zig) {
      fnDef.append("fn ").append(fnBytes).append('(').append(paramList).append(") void {").append(eol);
    } else {
      fnDef.append(fnBytes).append(" :: proc(").append(paramList).append(") {").append(eol);
    }
    fnDef.append(selText);
    if (!selText.endsWith('\n')) fnDef.append(eol);
    fnDef.append(fnIndent).append('}').append(eol).append(eol);

    QByteArray callStmt = callIndent;
    callStmt.append(fnBytes).append('(').append(argList).append(')');
    if (m_mode != PolyglotLexMode::Odin) callStmt.append(';');
    if (selText.endsWith('\n')) callStmt.append(eol);

    std::vector<TextEdit> edits;
    edits.push_back(TextEdit{ByteRange{ByteOffset{scope->declStart}, ByteOffset{scope->declStart}}, fnDef});
    edits.push_back(TextEdit{ByteRange{ByteOffset{selS}, ByteOffset{selE}}, callStmt});

    RefactorPlan plan;
    plan.title = (m_mode == PolyglotLexMode::Odin)
                     ? QStringLiteral("Extract Procedure '%1'").arg(fnName)
                     : QStringLiteral("Extract Function '%1'").arg(fnName);
    plan.description = QStringLiteral("Extract selection into '%1' using explicit scope types.").arg(fnName);
    plan.requiresPreview = false;
    plan.documents.push_back(DocumentEdit{
        .document = ctx.document.id,
        .expectedRevision = ctx.document.revision,
        .edits = std::move(edits),
    });
    return plan;
  }

 private:
  PolyglotLexMode m_mode;
};

}  // namespace

PolyglotRefactorProvider::PolyglotRefactorProvider(PolyglotLexMode mode,
                                                   QString languageId,
                                                   QStringList extensions)
    : m_languageId(std::move(languageId)),
      m_extensions(std::move(extensions)) {
  m_actions.push_back(std::make_shared<LineCommentAction>(QByteArrayLiteral("//")));
  if (mode != PolyglotLexMode::Zig) {
    m_actions.push_back(
        std::make_shared<BlockCommentAction>(QByteArrayLiteral("/*"), QByteArrayLiteral("*/"), true));
  }
  m_actions.push_back(std::make_shared<PolyglotRenameLocalAction>(mode));
  m_actions.push_back(std::make_shared<PolyglotExtractVariableAction>(mode));
  m_actions.push_back(std::make_shared<PolyglotExtractFunctionAction>(mode));
}

QString PolyglotRefactorProvider::languageId() const { return m_languageId; }

QStringList PolyglotRefactorProvider::supportedExtensions() const { return m_extensions; }

std::span<const std::shared_ptr<const IRefactorAction>> PolyglotRefactorProvider::actions() const {
  return m_actions;
}

std::unique_ptr<ILanguageRefactorProvider> PolyglotRefactorProvider::createRustProvider() {
  return std::make_unique<PolyglotRefactorProvider>(
      PolyglotLexMode::Rust, QStringLiteral("rust"), QStringList{QStringLiteral(".rs")});
}

std::unique_ptr<ILanguageRefactorProvider> PolyglotRefactorProvider::createZigProvider() {
  return std::make_unique<PolyglotRefactorProvider>(
      PolyglotLexMode::Zig, QStringLiteral("zig"),
      QStringList{QStringLiteral(".zig"), QStringLiteral(".zon")});
}

std::unique_ptr<ILanguageRefactorProvider> PolyglotRefactorProvider::createOdinProvider() {
  return std::make_unique<PolyglotRefactorProvider>(
      PolyglotLexMode::Odin, QStringLiteral("odin"), QStringList{QStringLiteral(".odin")});
}

}  // namespace gridlock::core::refactor
