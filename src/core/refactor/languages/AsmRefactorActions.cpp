/**
 * @file AsmRefactorActions.cpp
 * @brief Dialect-aware Assembly Rename Label, Extract Constant/Equate, and GAS Block Comment actions.
 */

#include "AsmRefactorActions.hpp"
#include "AsmRefactorProvider.hpp"
#include "BlockCommentAction.hpp"
#include "LineCommentAction.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace gridlock::core::refactor {

namespace {

[[nodiscard]] LanguageContext effectiveAsmLanguage(const RefactorContext& ctx) {
  LanguageContext lang = ctx.language;
  if (lang.dialect.trimmed().isEmpty() && !ctx.document.language.dialect.trimmed().isEmpty()) {
    lang.dialect = ctx.document.language.dialect;
  }
  if (lang.targetTriple.trimmed().isEmpty() &&
      !ctx.document.language.targetTriple.trimmed().isEmpty()) {
    lang.targetTriple = ctx.document.language.targetTriple;
  }
  if (lang.languageId.trimmed().isEmpty()) {
    lang.languageId = ctx.document.language.languageId;
  }
  return lang;
}

[[nodiscard]] std::string asciiLower(std::string_view sv) {
  std::string out(sv);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

template <size_t N>
[[nodiscard]] constexpr bool isSortedArr(const std::array<std::string_view, N>& a) noexcept {
  for (size_t i = 1; i < N; ++i) {
    if (!(a[i - 1] < a[i])) return false;
  }
  return true;
}

template <size_t N>
[[nodiscard]] bool inSortedArr(const std::array<std::string_view, N>& a, std::string_view w) noexcept {
  return std::binary_search(a.begin(), a.end(), w);
}

[[nodiscard]] bool isAsmSymStart(char c) noexcept {
  const auto u = static_cast<unsigned char>(c);
  return std::isalpha(u) != 0 || c == '_' || c == '.';
}

[[nodiscard]] bool isAsmSymChar(char c) noexcept {
  const auto u = static_cast<unsigned char>(c);
  return std::isalnum(u) != 0 || c == '_' || c == '.' || c == '$';
}

[[nodiscard]] bool isAsmRegisterWord(std::string_view low) noexcept {
  static constexpr std::array<std::string_view, 51> kRegs = {
      "ah",     "al",     "ax",     "bh",     "bl",     "bp",     "bpl",    "bx",     "ch",
      "cl",     "cs",     "cx",     "dh",     "di",     "dil",    "dl",     "ds",     "dx",
      "eax",    "ebp",    "ebx",    "ecx",    "edi",    "edx",    "eflags", "eip",    "es",
      "esi",    "esp",    "flags",  "fp",     "fs",     "gs",     "ip",     "lr",     "pc",
      "rax",    "rbp",    "rbx",    "rcx",    "rdi",    "rdx",    "rflags", "rip",    "rsi",
      "rsp",    "si",     "sil",    "sp",     "spl",    "ss",
  };
  static_assert(isSortedArr(kRegs), "kRegs must be sorted");
  if (inSortedArr(kRegs, low)) return true;
  if (low == "xzr" || low == "wzr" || low == "wsp") return true;
  if (low.size() >= 2 && low.size() <= 4 && low[0] == 'r') {
    std::string_view num = low.substr(1);
    if (!num.empty() && (num.back() == 'd' || num.back() == 'w' || num.back() == 'b')) {
      num.remove_suffix(1);
    }
    if ((num.size() == 1 && num[0] >= '0' && num[0] <= '9') ||
        (num.size() == 2 && num[0] == '1' && num[1] >= '0' && num[1] <= '5')) {
      return true;
    }
  }
  if ((low.size() == 2 || low.size() == 3) && (low[0] == 'x' || low[0] == 'w')) {
    if (low.size() == 2 && low[1] >= '0' && low[1] <= '9') return true;
    if (low.size() == 3 && ((low[1] == '1' || low[1] == '2') && low[2] >= '0' && low[2] <= '9')) return true;
    if (low.size() == 3 && low[1] == '3' && low[2] == '0') return true;
  }
  if (low.size() >= 4 && (low[0] == 'x' || low[0] == 'y' || low[0] == 'z') &&
      low[1] == 'm' && low[2] == 'm' && std::isdigit(static_cast<unsigned char>(low[3])) != 0) {
    return true;
  }
  if (low.size() == 3 && ((low[0] == 's' && low[1] == 't') || (low[0] == 'm' && low[1] == 'm') ||
                          (low[0] == 'd' && low[1] == 'r') || (low[0] == 'c' && low[1] == 'r')) &&
      std::isdigit(static_cast<unsigned char>(low[2])) != 0) {
    return true;
  }
  return false;
}

[[nodiscard]] bool isAsmReservedWord(std::string_view word) noexcept {
  const std::string low = asciiLower(word);
  if (isAsmRegisterWord(low)) return true;

  static constexpr std::array<std::string_view, 90> kReserved = {
      ".align",   ".arm",      ".asciz",   ".bss",     ".byte",    ".code32",  ".code64",
      ".data",    ".equ",      ".extern",  ".global",  ".globl",   ".long",    ".p2align",
      ".quad",    ".rodata",   ".section", ".size",    ".string",  ".syntax",  ".text",
      ".thumb",   ".type",     ".word",    "add",      "addl",     "addq",     "adr",
      "adrp",     "align",     "and",      "b",        "bits",     "bl",       "blr",
      "bx",       "byte",      "call",     "callq",    "cbnz",     "cbz",      "cmp",
      "cmpl",     "cmpq",      "db",       "dd",       "dec",      "default",  "dq",
      "dw",       "dword",     "equ",      "extern",   "global",   "imul",     "inc",
      "int",      "je",        "jg",       "jge",      "jl",       "jle",      "jmp",
      "jne",      "jnz",       "jz",       "ldp",      "ldr",      "lea",      "leaq",
      "leave",    "mov",       "movl",     "movq",     "mul",      "nop",      "or",
      "pop",      "popq",      "push",     "pushq",    "qword",    "resb",     "resd",
      "resq",     "resw",      "ret",      "retq",     "section",  "segment",
  };
  static_assert(isSortedArr(kReserved), "kReserved must be sorted");
  if (inSortedArr(kReserved, low)) return true;
  return low == "shl" || low == "shr" || low == "stp" || low == "str" || low == "sub" ||
         low == "subl" || low == "subq" || low == "svc" || low == "syscall" || low == "test" ||
         low == "times" || low == "word" || low == "xor" || low == "xorl" || low == "xorq";
}

struct AsmCodeTok {
  std::uint64_t begin = 0;
  std::uint64_t end = 0;
  std::size_t lineIndex = 0;
  bool isLabelDef = false;
  bool precededByPercent = false;
};

struct AsmLineInfo {
  std::uint64_t start = 0;
  std::uint64_t end = 0;
};

struct AsmScanResult {
  std::vector<AsmLineInfo> lines;
  std::vector<AsmCodeTok> tokens;
};

AsmScanResult scanAsmDocument(QByteArrayView utf8, AsmDialect dialect) {
  AsmScanResult res;
  const std::uint64_t n = static_cast<std::uint64_t>(utf8.size());
  const bool isNasm = (dialect == AsmDialect::X86NasmMasm);
  const bool allowBlock = !isNasm;

  bool inBlock = false;
  std::uint64_t pos = 0;
  std::size_t lineIdx = 0;
  while (pos <= n) {
    std::uint64_t lineEnd = pos;
    while (lineEnd < n && utf8[static_cast<qsizetype>(lineEnd)] != '\n') ++lineEnd;
    res.lines.push_back(AsmLineInfo{pos, lineEnd});

    std::uint64_t i = pos;
    while (i < lineEnd) {
      const char c = utf8[static_cast<qsizetype>(i)];
      if (inBlock) {
        if (c == '*' && i + 1 < lineEnd && utf8[static_cast<qsizetype>(i + 1)] == '/') {
          inBlock = false;
          i += 2;
          continue;
        }
        ++i;
        continue;
      }
      if (c == ' ' || c == '\t' || c == '\r') {
        ++i;
        continue;
      }
      if (allowBlock && c == '/' && i + 1 < lineEnd && utf8[static_cast<qsizetype>(i + 1)] == '*') {
        inBlock = true;
        i += 2;
        continue;
      }
      if (isNasm && c == ';') break;
      if (dialect == AsmDialect::X86Gas && c == '#') break;
      if (dialect == AsmDialect::AArch64Gas && c == '/' && i + 1 < lineEnd &&
          utf8[static_cast<qsizetype>(i + 1)] == '/') {
        break;
      }
      if (dialect == AsmDialect::Arm32Gas && c == '@') break;

      // String / char literals.
      if (c == '"' || c == '\'' || (isNasm && c == '`')) {
        const char q = c;
        ++i;
        while (i < lineEnd) {
          if (utf8[static_cast<qsizetype>(i)] == '\\' && i + 1 < lineEnd &&
              (q == '`' || !isNasm || utf8[static_cast<qsizetype>(i + 1)] == q)) {
            i += 2;
            continue;
          }
          if (utf8[static_cast<qsizetype>(i++)] == q) break;
        }
        continue;
      }

      if (isAsmSymStart(c)) {
        const bool afterPct = (i > pos && utf8[static_cast<qsizetype>(i - 1)] == '%');
        const std::uint64_t s = i++;
        while (i < lineEnd && isAsmSymChar(utf8[static_cast<qsizetype>(i)])) ++i;
        const bool isLbl = (i < lineEnd && utf8[static_cast<qsizetype>(i)] == ':');
        res.tokens.push_back(AsmCodeTok{s, i, lineIdx, isLbl, afterPct});
        continue;
      }
      ++i;
    }

    if (lineEnd >= n) break;
    pos = lineEnd + 1;
    ++lineIdx;
  }
  return res;
}

[[nodiscard]] std::string_view asmTokText(QByteArrayView utf8, const AsmCodeTok& t) noexcept {
  return std::string_view(utf8.data() + t.begin, static_cast<size_t>(t.end - t.begin));
}

[[nodiscard]] QByteArray detectAsmEol(QByteArrayView utf8) {
  for (qsizetype i = 0; i + 1 < utf8.size(); ++i) {
    if (utf8[i] == '\r' && utf8[i + 1] == '\n') return QByteArrayLiteral("\r\n");
    if (utf8[i] == '\n') return QByteArrayLiteral("\n");
  }
  return QByteArrayLiteral("\n");
}

class AsmToggleBlockCommentAction final : public IRefactorAction {
 public:
  AsmToggleBlockCommentAction()
      : m_gasBlock(std::make_shared<BlockCommentAction>(
            QByteArrayLiteral("/*"), QByteArrayLiteral("*/"), false)) {}

  [[nodiscard]] ActionDescriptor descriptor() const override { return m_gasBlock->descriptor(); }

  [[nodiscard]] Availability availability(const RefactorContext& ctx) const override {
    const Availability base = LineCommentAction::validateSelectionContext(ctx);
    if (!base.isAvailable()) return base;
    const AsmDialect dialect =
        AsmRefactorProvider::resolveDialect(effectiveAsmLanguage(ctx), ctx.document.id.filePath);
    if (dialect == AsmDialect::Unknown) {
      return Availability{AvailabilityState::Ambiguous,
                          QStringLiteral("Assembly dialect is ambiguous; block comment unavailable.")};
    }
    if (dialect == AsmDialect::X86NasmMasm) {
      return Availability{AvailabilityState::Unsupported,
                          QStringLiteral("NASM uses ';' line comments only; /* */ block comments are unsupported.")};
    }
    return m_gasBlock->availability(ctx);
  }

  [[nodiscard]] PlanResult plan(const RefactorContext& ctx,
                                const ActionArguments& args,
                                std::stop_token stop = {}) const override {
    const Availability avail = availability(ctx);
    if (!avail.isAvailable()) {
      const RefactorErrorCode code =
          (avail.state == AvailabilityState::Ambiguous)
              ? RefactorErrorCode::SemanticConflict
              : (avail.state == AvailabilityState::InvalidSelection ? RefactorErrorCode::InvalidSelection
                                                                    : RefactorErrorCode::Unsupported);
      return std::unexpected(RefactorError{code, avail.reason});
    }
    return m_gasBlock->plan(ctx, args, stop);
  }

 private:
  std::shared_ptr<const BlockCommentAction> m_gasBlock;
};

class AsmRenameLabelAction final : public IRefactorAction {
 public:
  [[nodiscard]] ActionDescriptor descriptor() const override {
    return ActionDescriptor{
        .id = kAsmRenameLabelActionId.toString(),
        .title = QStringLiteral("Rename Label..."),
        .category = QStringLiteral("Refactor"),
        .requirement = AnalysisRequirement::Text,
        .supportsMultiFile = false,
    };
  }

  [[nodiscard]] Availability availability(const RefactorContext& ctx) const override {
    const Availability base = LineCommentAction::validateSelectionContext(ctx);
    if (!base.isAvailable()) return base;
    const AsmDialect dialect =
        AsmRefactorProvider::resolveDialect(effectiveAsmLanguage(ctx), ctx.document.id.filePath);
    if (dialect == AsmDialect::Unknown) {
      return Availability{AvailabilityState::Ambiguous,
                          QStringLiteral("Assembly dialect is ambiguous; cannot safely rename labels.")};
    }
    const QByteArray bytes = ctx.document.materializeUtf8();
    const AsmScanResult scan = scanAsmDocument(bytes, dialect);
    for (const AsmCodeTok& tok : scan.tokens) {
      if (tok.precededByPercent) continue;
      const bool hit = ctx.selection.isEmpty()
                           ? (ctx.selection.begin.value >= tok.begin && ctx.selection.begin.value <= tok.end)
                           : (ctx.selection.begin.value >= tok.begin && ctx.selection.end.value <= tok.end);
      if (hit) {
        const std::string_view w = asmTokText(bytes, tok);
        if (!isAsmReservedWord(w)) return Availability{AvailabilityState::Available, {}};
      }
    }
    return Availability{AvailabilityState::InvalidSelection,
                        QStringLiteral("Place cursor on an assembly label definition or reference.")};
  }

  [[nodiscard]] PlanResult plan(const RefactorContext& ctx,
                                const ActionArguments& args,
                                std::stop_token stop = {}) const override {
    if (stop.stop_requested()) {
      return std::unexpected(RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Rename cancelled.")});
    }
    const auto* rArgs = std::get_if<RenameArgs>(&args);
    if (!rArgs) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidArguments, QStringLiteral("Rename Label requires RenameArgs.")});
    }
    const Availability avail = availability(ctx);
    if (!avail.isAvailable()) {
      const RefactorErrorCode code =
          (avail.state == AvailabilityState::Ambiguous) ? RefactorErrorCode::SemanticConflict
                                                        : RefactorErrorCode::InvalidSelection;
      return std::unexpected(RefactorError{code, avail.reason});
    }

    const AsmDialect dialect =
        AsmRefactorProvider::resolveDialect(effectiveAsmLanguage(ctx), ctx.document.id.filePath);
    const QByteArray bytes = ctx.document.materializeUtf8();
    const AsmScanResult scan = scanAsmDocument(bytes, dialect);

    std::optional<AsmCodeTok> targetTok;
    for (const AsmCodeTok& tok : scan.tokens) {
      if (tok.precededByPercent) continue;
      const bool hit = ctx.selection.isEmpty()
                           ? (ctx.selection.begin.value >= tok.begin && ctx.selection.begin.value <= tok.end)
                           : (ctx.selection.begin.value >= tok.begin && ctx.selection.end.value <= tok.end);
      if (hit) {
        targetTok = tok;
        break;
      }
    }
    if (!targetTok.has_value()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection, QStringLiteral("No label symbol at cursor.")});
    }

    const std::string oldName(asmTokText(bytes, *targetTok));
    const QByteArray newBytes = rArgs->newName.trimmed().toUtf8();
    const std::string_view newSv(newBytes.constData(), static_cast<size_t>(newBytes.size()));
    const bool isNasmLocal = (dialect == AsmDialect::X86NasmMasm && !oldName.empty() && oldName[0] == '.');

    if (newSv.empty() || !isAsmSymStart(newSv[0]) || isAsmReservedWord(newSv)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidArguments,
          QStringLiteral("'%1' is invalid or collides with an assembly register, mnemonic, or directive.")
              .arg(rArgs->newName)});
    }
    for (size_t i = 1; i < newSv.size(); ++i) {
      if (!isAsmSymChar(newSv[i])) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::InvalidArguments,
            QStringLiteral("'%1' contains invalid label characters.").arg(rArgs->newName)});
      }
    }
    if (isNasmLocal && (newSv[0] != '.' || newSv.size() < 2)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidArguments,
          QStringLiteral("NASM local labels must start with '.' (e.g. '.retry').")});
    }
    if (!isNasmLocal && dialect == AsmDialect::X86NasmMasm && newSv[0] == '.') {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidArguments,
          QStringLiteral("Cannot rename a global NASM label to a local '.label'.")});
    }
    if (oldName == newSv) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidArguments, QStringLiteral("New label name matches current name.")});
    }

    // Determine scope line range: for NASM local `.label`, strictly the enclosing global label block!
    std::size_t scopeStartLine = 0;
    std::size_t scopeEndLine = scan.lines.size();
    if (isNasmLocal) {
      for (const AsmCodeTok& tok : scan.tokens) {
        if (!tok.isLabelDef || tok.precededByPercent) continue;
        const std::string_view lbl = asmTokText(bytes, tok);
        if (lbl.empty() || lbl[0] == '.') continue;
        if (tok.lineIndex <= targetTok->lineIndex) {
          scopeStartLine = tok.lineIndex;
        } else if (tok.lineIndex > targetTok->lineIndex && tok.lineIndex < scopeEndLine) {
          scopeEndLine = tok.lineIndex;
        }
      }
    }

    bool sawDefinition = false;
    for (const AsmCodeTok& tok : scan.tokens) {
      if (tok.lineIndex < scopeStartLine || tok.lineIndex >= scopeEndLine) continue;
      if (tok.precededByPercent) continue;
      const std::string_view w = asmTokText(bytes, tok);
      if (tok.isLabelDef && w == oldName) sawDefinition = true;
      if (w == newSv) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::SemanticConflict,
            QStringLiteral("Label '%1' already exists in target scope.").arg(rArgs->newName)});
      }
    }
    if (!sawDefinition) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection,
          QStringLiteral("Symbol '%1' has no label definition in scope.").arg(QString::fromStdString(oldName))});
    }

    std::vector<TextEdit> edits;
    for (const AsmCodeTok& tok : scan.tokens) {
      if (tok.lineIndex < scopeStartLine || tok.lineIndex >= scopeEndLine) continue;
      if (tok.precededByPercent) continue;
      if (asmTokText(bytes, tok) == oldName) {
        edits.push_back(TextEdit{ByteRange{ByteOffset{tok.begin}, ByteOffset{tok.end}}, newBytes});
      }
    }

    RefactorPlan plan;
    plan.title = QStringLiteral("Rename Label '%1' to '%2'")
                     .arg(QString::fromStdString(oldName), rArgs->newName.trimmed());
    plan.description = isNasmLocal
                           ? QStringLiteral("Rename NASM local label across %1 occurrence(s) in enclosing block.")
                                 .arg(edits.size())
                           : QStringLiteral("Rename assembly label across %1 occurrence(s).").arg(edits.size());
    plan.requiresPreview = false;
    plan.documents.push_back(DocumentEdit{
        .document = ctx.document.id,
        .expectedRevision = ctx.document.revision,
        .edits = std::move(edits),
    });
    return plan;
  }
};

class AsmExtractEquateAction final : public IRefactorAction {
 public:
  [[nodiscard]] ActionDescriptor descriptor() const override {
    return ActionDescriptor{
        .id = kAsmExtractEquateActionId.toString(),
        .title = QStringLiteral("Extract Constant / Equate..."),
        .category = QStringLiteral("Refactor"),
        .requirement = AnalysisRequirement::Text,
        .supportsMultiFile = false,
    };
  }

  [[nodiscard]] Availability availability(const RefactorContext& ctx) const override {
    const Availability base = LineCommentAction::validateSelectionContext(ctx);
    if (!base.isAvailable()) return base;
    const AsmDialect dialect =
        AsmRefactorProvider::resolveDialect(effectiveAsmLanguage(ctx), ctx.document.id.filePath);
    if (dialect == AsmDialect::Unknown) {
      return Availability{AvailabilityState::Ambiguous,
                          QStringLiteral("Assembly dialect is ambiguous; cannot extract equate.")};
    }
    if (ctx.selection.isEmpty()) {
      return Availability{AvailabilityState::InvalidSelection,
                          QStringLiteral("Select a constant value on a single line to extract.")};
    }
    const QByteArray bytes = ctx.document.materializeUtf8();
    const QByteArray sel = bytes.mid(static_cast<qsizetype>(ctx.selection.begin.value),
                                     static_cast<qsizetype>(ctx.selection.length()));
    if (sel.trimmed().isEmpty() || sel.contains('\n') || sel.contains('\r')) {
      return Availability{AvailabilityState::InvalidSelection,
                          QStringLiteral("Equate selection must be a non-empty single-line constant.")};
    }
    return Availability{AvailabilityState::Available, {}};
  }

  [[nodiscard]] PlanResult plan(const RefactorContext& ctx,
                                const ActionArguments& args,
                                std::stop_token stop = {}) const override {
    if (stop.stop_requested()) {
      return std::unexpected(RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Extract cancelled.")});
    }
    QString constName = QStringLiteral("CONST_VAL");
    if (const auto* vArgs = std::get_if<ExtractVariableArgs>(&args)) {
      constName = vArgs->variableName.trimmed();
    } else if (!std::holds_alternative<NoArgs>(args)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidArguments,
          QStringLiteral("Extract Equate expects ExtractVariableArgs or NoArgs.")});
    }

    const Availability avail = availability(ctx);
    if (!avail.isAvailable()) {
      const RefactorErrorCode code =
          (avail.state == AvailabilityState::Ambiguous) ? RefactorErrorCode::SemanticConflict
                                                        : RefactorErrorCode::InvalidSelection;
      return std::unexpected(RefactorError{code, avail.reason});
    }

    const QByteArray nameBytes = constName.toUtf8();
    const std::string_view nameSv(nameBytes.constData(), static_cast<size_t>(nameBytes.size()));
    if (nameSv.empty() || nameSv[0] == '.' || !isAsmSymStart(nameSv[0]) || isAsmReservedWord(nameSv)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidArguments,
          QStringLiteral("'%1' is invalid or collides with an assembly register, mnemonic, or directive.")
              .arg(constName)});
    }
    for (size_t i = 1; i < nameSv.size(); ++i) {
      if (!isAsmSymChar(nameSv[i]) || nameSv[i] == '.') {
        return std::unexpected(RefactorError{
            RefactorErrorCode::InvalidArguments,
            QStringLiteral("'%1' contains invalid constant characters.").arg(constName)});
      }
    }

    const AsmDialect dialect =
        AsmRefactorProvider::resolveDialect(effectiveAsmLanguage(ctx), ctx.document.id.filePath);
    const QByteArray bytes = ctx.document.materializeUtf8();
    const AsmScanResult scan = scanAsmDocument(bytes, dialect);
    for (const AsmCodeTok& tok : scan.tokens) {
      if (!tok.precededByPercent && asmTokText(bytes, tok) == nameSv) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::SemanticConflict,
            QStringLiteral("Symbol '%1' already exists in file.").arg(constName)});
      }
    }

    std::uint64_t ts = ctx.selection.begin.value;
    std::uint64_t te = ctx.selection.end.value;
    while (ts < te && (bytes[static_cast<qsizetype>(ts)] == ' ' || bytes[static_cast<qsizetype>(ts)] == '\t')) ++ts;
    while (te > ts && (bytes[static_cast<qsizetype>(te - 1)] == ' ' || bytes[static_cast<qsizetype>(te - 1)] == '\t')) --te;

    QByteArray rawVal = bytes.mid(static_cast<qsizetype>(ts), static_cast<qsizetype>(te - ts));
    QByteArray replacement = nameBytes;
    if (dialect == AsmDialect::X86Gas && rawVal.startsWith('$') && rawVal.size() > 1) {
      rawVal = rawVal.mid(1);
      replacement = QByteArrayLiteral("$") + nameBytes;
    } else if ((dialect == AsmDialect::AArch64Gas || dialect == AsmDialect::Arm32Gas) &&
               rawVal.startsWith('#') && rawVal.size() > 1) {
      rawVal = rawVal.mid(1);
      replacement = QByteArrayLiteral("#") + nameBytes;
    }

    // Choose safe insertion offset: above nearest enclosing section/global label directive (never mid-instruction).
    std::uint64_t insertPos = 0;
    for (const AsmCodeTok& tok : scan.tokens) {
      if (tok.begin >= ts) break;
      const std::string low = asciiLower(asmTokText(bytes, tok));
      if (dialect == AsmDialect::X86NasmMasm) {
        if (low == "section" || low == "segment") {
          insertPos = scan.lines[tok.lineIndex].start;
        }
      } else {
        if (tok.isLabelDef || low == ".text" || low == ".section") {
          insertPos = scan.lines[tok.lineIndex].start;
        }
      }
    }

    const QByteArray eol = detectAsmEol(bytes);
    QByteArray defLine;
    if (dialect == AsmDialect::X86NasmMasm) {
      defLine = nameBytes + QByteArrayLiteral(" equ ") + rawVal + eol;
    } else {
      defLine = QByteArrayLiteral(".equ ") + nameBytes + QByteArrayLiteral(", ") + rawVal + eol;
    }

    std::vector<TextEdit> edits;
    edits.push_back(TextEdit{ByteRange{ByteOffset{insertPos}, ByteOffset{insertPos}}, defLine});
    edits.push_back(TextEdit{ByteRange{ByteOffset{ts}, ByteOffset{te}}, replacement});

    RefactorPlan plan;
    plan.title = QStringLiteral("Extract Constant '%1'").arg(constName);
    plan.description = QStringLiteral("Extract '%1' as %2 equate '%3'.")
                           .arg(QString::fromUtf8(rawVal),
                                dialect == AsmDialect::X86NasmMasm ? QStringLiteral("NASM") : QStringLiteral("GAS"),
                                constName);
    plan.requiresPreview = false;
    plan.documents.push_back(DocumentEdit{
        .document = ctx.document.id,
        .expectedRevision = ctx.document.revision,
        .edits = std::move(edits),
    });
    return plan;
  }
};

}  // namespace

std::shared_ptr<const IRefactorAction> createAsmBlockCommentAction() {
  return std::make_shared<AsmToggleBlockCommentAction>();
}

std::shared_ptr<const IRefactorAction> createAsmRenameLabelAction() {
  return std::make_shared<AsmRenameLabelAction>();
}

std::shared_ptr<const IRefactorAction> createAsmExtractEquateAction() {
  return std::make_shared<AsmExtractEquateAction>();
}

}  // namespace gridlock::core::refactor
