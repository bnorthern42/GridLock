/**
 * @file EditorRefactorActions.cpp
 * @brief Interactive C/C++ refactor and code-generation workflows and availability checks for `EditorRefactorController`.
 */

#include "EditorRefactorController.hpp"

#include "SourceCodeView.hpp"
#include "../../dialogs/ExtractDialog.hpp"
#include "../../dialogs/FieldMethodPickerDialog.hpp"
#include "../../dialogs/preferences/PreferencesRefactorPage.hpp"
#include "../../../core/lsp/WorkspaceEditApplier.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/project/PolyglotBuildDetector.hpp"
#include "../../../core/refactor/ComparisonOperatorGenerator.hpp"
#include "../../../core/refactor/ConstructorGenerator.hpp"
#include "../../../core/refactor/ExtractRefactorEngine.hpp"
#include "../../../core/refactor/HeaderSourceMover.hpp"
#include "../../../core/refactor/SpecialMembersGenerator.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QSysInfo>

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::ui {

namespace editor_refactor_detail {
bool isCppLanguage(const core::refactor::LanguageContext& lang);
bool isCOrCppLanguage(const core::refactor::LanguageContext& lang);
bool isHeaderExtension(const QString& extLower);
bool isSourceExtension(const QString& extLower);
void reportStatus(SourceCodeView* view, const QString& msg, QString* outStatusMessage);
}  // namespace editor_refactor_detail

namespace {

using namespace gridlock::core::refactor;

std::optional<DocumentSnapshot> loadSnapshotForPath(const QString& filePath,
                                                    const LanguageContext& lang) {
  const QString clean = QDir::cleanPath(filePath.trimmed());
  if (clean.isEmpty()) return std::nullopt;
  const DocumentId id = DocumentId::fromPath(clean);
  if (auto* openEngine = core::WorkspaceEditApplier::registeredOpenBuffer(clean)) {
    return DocumentSnapshot::fromPieceTable(id, *openEngine, lang);
  }
  QFile f(clean);
  if (!f.open(QIODevice::ReadOnly)) return std::nullopt;
  const QByteArray bytes = f.readAll();
  return DocumentSnapshot::fromUtf8(id, DocumentRevision::fromUtf8Bytes(bytes), bytes, lang);
}

}  // namespace

namespace editor_refactor_detail {

using namespace gridlock::core::refactor;

Availability checkExtractAvailability(const RefactorContext& ctx) {
  if (ctx.readOnly) {
    return Availability{AvailabilityState::ReadOnly,
                        QObject::tr("Document is read-only; Extract Function is unavailable.")};
  }
  if (!isCOrCppLanguage(ctx.language)) {
    return Availability{AvailabilityState::Unsupported,
                        QObject::tr("Extract Function / Method is supported for C and C++ files.")};
  }
  return ExtractRefactorEngine::checkAvailability(ctx, isCppLanguage(ctx.language));
}

Availability checkConstructorAvailability(const RefactorContext& ctx) {
  if (ctx.readOnly) {
    return Availability{AvailabilityState::ReadOnly,
                        QObject::tr("Document is read-only; Generate Constructor is unavailable.")};
  }
  if (!isCppLanguage(ctx.language)) {
    return Availability{AvailabilityState::Unsupported,
                        QObject::tr("Generate Constructor is supported for C++ classes and structs.")};
  }
  const auto cls = ConstructorGenerator::inspectEnclosingClass(ctx.document, ctx.selection.begin);
  if (!cls.has_value()) {
    return Availability{AvailabilityState::InvalidSelection, cls.error().message};
  }
  return Availability{AvailabilityState::Available, {}};
}

Availability checkSpecialMembersAvailability(const RefactorContext& ctx) {
  if (ctx.readOnly) {
    return Availability{
        AvailabilityState::ReadOnly,
        QObject::tr("Document is read-only; Generate Special Members is unavailable.")};
  }
  if (!isCppLanguage(ctx.language)) {
    return Availability{
        AvailabilityState::Unsupported,
        QObject::tr("Generate Special Members is supported for C++ classes and structs.")};
  }
  const auto existing =
      SpecialMembersGenerator::detectExisting(ctx.document, ctx.selection.begin);
  if (!existing.has_value()) {
    return Availability{AvailabilityState::InvalidSelection, existing.error().message};
  }
  if (existing->hasDestructor && existing->hasCopyConstructor && existing->hasCopyAssignment &&
      existing->hasMoveConstructor && existing->hasMoveAssignment) {
    return Availability{
        AvailabilityState::Unsafe,
        QObject::tr("All Rule of 5 special members are already declared in this type.")};
  }
  return Availability{AvailabilityState::Available, {}};
}

Availability checkComparisonAvailability(const RefactorContext& ctx) {
  if (ctx.readOnly) {
    return Availability{
        AvailabilityState::ReadOnly,
        QObject::tr("Document is read-only; Generate Comparison Operators is unavailable.")};
  }
  if (!isCppLanguage(ctx.language)) {
    return Availability{
        AvailabilityState::Unsupported,
        QObject::tr("Generate Comparison Operators is supported for C++ classes and structs.")};
  }
  const auto existing =
      ComparisonOperatorGenerator::detectExisting(ctx.document, ctx.selection.begin);
  if (!existing.has_value()) {
    return Availability{AvailabilityState::InvalidSelection, existing.error().message};
  }
  if (existing->hasEqual && existing->hasNotEqual && existing->hasSpaceship) {
    return Availability{
        AvailabilityState::Unsafe,
        QObject::tr("Comparison operators are already declared in this type.")};
  }
  return Availability{AvailabilityState::Available, {}};
}

Availability checkHeaderSourceMoveAvailability(const RefactorContext& ctx,
                                               const QString& currentFile,
                                               QString* outLabel) {
  if (outLabel) *outLabel = QObject::tr("Move Definition to Source / Header");
  if (ctx.readOnly) {
    return Availability{
        AvailabilityState::ReadOnly,
        QObject::tr("Document is read-only; moving definitions is unavailable.")};
  }
  if (!isCOrCppLanguage(ctx.language)) {
    return Availability{
        AvailabilityState::Unsupported,
        QObject::tr("Move Definition is supported for paired C/C++ header and source files.")};
  }
  const QString ext = QFileInfo(currentFile).suffix().trimmed().toLower();
  if (!isHeaderExtension(ext) && !isSourceExtension(ext)) {
    return Availability{
        AvailabilityState::Unsupported,
        QObject::tr("Open a saved C/C++ header or source file to move definitions.")};
  }
  if (outLabel) {
    *outLabel = isHeaderExtension(ext) ? QObject::tr("Move Definition to Source")
                                       : QObject::tr("Move Definition to Header");
  }
  const QString paired = EditorRefactorController::findPairedHeaderOrSource(currentFile);
  if (paired.isEmpty()) {
    return Availability{
        AvailabilityState::InvalidSelection,
        QObject::tr("No paired header/source file found for '%1'.")
            .arg(QFileInfo(currentFile).fileName())};
  }
  return Availability{AvailabilityState::Available, {}};
}

}  // namespace editor_refactor_detail

bool EditorRefactorController::runExtractFunction(SourceCodeView* view,
                                                  QWidget* dialogParent,
                                                  QString* outStatusMessage) {
  using namespace gridlock::core::refactor;
  if (!view) return false;
  const RefactorContext ctx = buildContext(view);
  const Availability avail = editor_refactor_detail::checkExtractAvailability(ctx);
  if (!avail.isAvailable()) {
    editor_refactor_detail::reportStatus(view, avail.reason, outStatusMessage);
    return false;
  }
  const bool isCpp = editor_refactor_detail::isCppLanguage(ctx.language);
  const auto analysis = ExtractRefactorEngine::analyze(ctx, {}, isCpp);
  if (!analysis.has_value()) {
    editor_refactor_detail::reportStatus(view, analysis.error().message, outStatusMessage);
    return false;
  }
  const RefactorPreferences prefs = RefactorPreferences::load();
  ExtractPlacement defaultPlacement = ExtractPlacement::Auto;
  if (prefs.extractDefaultPlacement == QLatin1String("free_function")) {
    defaultPlacement = ExtractPlacement::FreeFunction;
  } else if (prefs.extractDefaultPlacement == QLatin1String("inline_method")) {
    defaultPlacement = ExtractPlacement::InlineMethod;
  } else if (prefs.extractDefaultPlacement == QLatin1String("out_of_line_method")) {
    defaultPlacement = ExtractPlacement::OutOfLineMethod;
  }
  QWidget* host = dialogParent ? dialogParent : static_cast<QWidget*>(view);
  ExtractDialog dlg(*analysis, QStringLiteral("extracted"), defaultPlacement, host);
  if (dlg.exec() != QDialog::Accepted) {
    editor_refactor_detail::reportStatus(view, QObject::tr("Extract cancelled."), outStatusMessage);
    return false;
  }
  const PlanResult planned = ExtractRefactorEngine::planExtract(ctx, dlg.extractOptions(), isCpp);
  if (!planned.has_value()) {
    editor_refactor_detail::reportStatus(view, planned.error().message, outStatusMessage);
    return false;
  }
  return applyPlanWithOptionalPreview(*planned, view, host, outStatusMessage);
}

bool EditorRefactorController::runGenerateConstructor(SourceCodeView* view,
                                                      QWidget* dialogParent,
                                                      QString* outStatusMessage) {
  using namespace gridlock::core::refactor;
  if (!view) return false;
  const RefactorContext ctx = buildContext(view);
  const Availability avail = editor_refactor_detail::checkConstructorAvailability(ctx);
  if (!avail.isAvailable()) {
    editor_refactor_detail::reportStatus(view, avail.reason, outStatusMessage);
    return false;
  }
  const auto cls = ConstructorGenerator::inspectEnclosingClass(ctx.document, ctx.selection.begin);
  if (!cls.has_value()) {
    editor_refactor_detail::reportStatus(view, cls.error().message, outStatusMessage);
    return false;
  }
  const RefactorPreferences prefs = RefactorPreferences::load();
  FieldMethodPickerConfig pickerCfg = FieldMethodPickerDialog::forConstructor(*cls);
  for (auto& opt : pickerCfg.options) {
    if (opt.id == QLatin1String("explicit")) {
      opt.checked = prefs.explicitSingleArgConstructor && (cls->fields.size() == 1);
    }
  }
  QWidget* host = dialogParent ? dialogParent : static_cast<QWidget*>(view);
  FieldMethodPickerDialog dlg(pickerCfg, host);
  if (dlg.exec() != QDialog::Accepted) {
    editor_refactor_detail::reportStatus(view, QObject::tr("Constructor generation cancelled."),
                                         outStatusMessage);
    return false;
  }
  ConstructorOptions opts;
  const QStringList chosen = dlg.selectedIds();
  if (chosen.isEmpty() && !cls->fields.empty()) {
    editor_refactor_detail::reportStatus(
        view, QObject::tr("Select at least one member field to generate a constructor."),
        outStatusMessage);
    return false;
  }
  for (const QString& name : chosen) opts.selectedFieldNames.push_back(name);
  opts.markExplicit = dlg.isOptionChecked(QStringLiteral("explicit"));

  const PlanResult planned = ConstructorGenerator::generate(ctx, opts);
  if (!planned.has_value()) {
    editor_refactor_detail::reportStatus(view, planned.error().message, outStatusMessage);
    return false;
  }
  return applyPlanWithOptionalPreview(*planned, view, host, outStatusMessage);
}

bool EditorRefactorController::runGenerateSpecialMembers(SourceCodeView* view,
                                                         QWidget* dialogParent,
                                                         QString* outStatusMessage) {
  using namespace gridlock::core::refactor;
  if (!view) return false;
  const RefactorContext ctx = buildContext(view);
  const Availability avail = editor_refactor_detail::checkSpecialMembersAvailability(ctx);
  if (!avail.isAvailable()) {
    editor_refactor_detail::reportStatus(view, avail.reason, outStatusMessage);
    return false;
  }
  const auto cls = ConstructorGenerator::inspectEnclosingClass(ctx.document, ctx.selection.begin);
  const auto existing =
      SpecialMembersGenerator::detectExisting(ctx.document, ctx.selection.begin);
  if (!cls.has_value() || !existing.has_value()) {
    editor_refactor_detail::reportStatus(
        view, !cls.has_value() ? cls.error().message : existing.error().message, outStatusMessage);
    return false;
  }
  const RefactorPreferences prefs = RefactorPreferences::load();
  FieldMethodPickerConfig pickerCfg =
      FieldMethodPickerDialog::forSpecialMembers(cls->className, *existing);
  if (prefs.defaultSpecialMembersMode == QLatin1String("delete")) {
    pickerCfg.defaultModeIndex = 1;
  } else if (prefs.defaultSpecialMembersMode == QLatin1String("stub")) {
    pickerCfg.defaultModeIndex = 2;
  } else {
    pickerCfg.defaultModeIndex = 0;
  }
  QWidget* host = dialogParent ? dialogParent : static_cast<QWidget*>(view);
  FieldMethodPickerDialog dlg(pickerCfg, host);
  if (dlg.exec() != QDialog::Accepted) {
    editor_refactor_detail::reportStatus(view, QObject::tr("Special members generation cancelled."),
                                         outStatusMessage);
    return false;
  }

  SpecialMembersOptions opts;
  for (const QString& id : dlg.selectedIds()) {
    if (id == QLatin1String("destructor")) opts.members.push_back(SpecialMemberKind::Destructor);
    else if (id == QLatin1String("copy_ctor")) opts.members.push_back(SpecialMemberKind::CopyConstructor);
    else if (id == QLatin1String("copy_assign")) opts.members.push_back(SpecialMemberKind::CopyAssignment);
    else if (id == QLatin1String("move_ctor")) opts.members.push_back(SpecialMemberKind::MoveConstructor);
    else if (id == QLatin1String("move_assign")) opts.members.push_back(SpecialMemberKind::MoveAssignment);
  }
  const QString modeId = dlg.selectedModeId();
  if (modeId == QLatin1String("delete")) opts.mode = SpecialMemberMode::Delete;
  else if (modeId == QLatin1String("stub")) opts.mode = SpecialMemberMode::Stub;
  else opts.mode = SpecialMemberMode::Default;
  opts.virtualDestructor = dlg.isOptionChecked(QStringLiteral("virtual_destructor"));
  opts.noexceptMoves = dlg.isOptionChecked(QStringLiteral("noexcept_moves"));

  const PlanResult planned = SpecialMembersGenerator::generate(ctx, opts);
  if (!planned.has_value()) {
    editor_refactor_detail::reportStatus(view, planned.error().message, outStatusMessage);
    return false;
  }
  return applyPlanWithOptionalPreview(*planned, view, host, outStatusMessage);
}

bool EditorRefactorController::runGenerateComparisonOperators(SourceCodeView* view,
                                                              QWidget* dialogParent,
                                                              QString* outStatusMessage) {
  using namespace gridlock::core::refactor;
  if (!view) return false;
  const RefactorContext ctx = buildContext(view);
  const Availability avail = editor_refactor_detail::checkComparisonAvailability(ctx);
  if (!avail.isAvailable()) {
    editor_refactor_detail::reportStatus(view, avail.reason, outStatusMessage);
    return false;
  }
  const auto cls = ConstructorGenerator::inspectEnclosingClass(ctx.document, ctx.selection.begin);
  const auto existing =
      ComparisonOperatorGenerator::detectExisting(ctx.document, ctx.selection.begin);
  if (!cls.has_value() || !existing.has_value()) {
    editor_refactor_detail::reportStatus(
        view, !cls.has_value() ? cls.error().message : existing.error().message, outStatusMessage);
    return false;
  }
  const RefactorPreferences prefs = RefactorPreferences::load();
  const bool cpp20 =
      prefs.preferCpp20Spaceship && ComparisonOperatorGenerator::isCpp20OrLater(ctx.language.standard);
  QWidget* host = dialogParent ? dialogParent : static_cast<QWidget*>(view);
  FieldMethodPickerDialog dlg(
      FieldMethodPickerDialog::forComparisonOperators(*cls, *existing, cpp20), host);
  if (dlg.exec() != QDialog::Accepted) {
    editor_refactor_detail::reportStatus(
        view, QObject::tr("Comparison operator generation cancelled."), outStatusMessage);
    return false;
  }

  ComparisonOperatorOptions opts;
  if (dlg.isOptionChecked(QStringLiteral("spaceship"))) {
    opts.operators.push_back(ComparisonOperatorKind::Spaceship);
  }
  if (dlg.isOptionChecked(QStringLiteral("equal"))) {
    opts.operators.push_back(ComparisonOperatorKind::Equal);
  }
  if (dlg.isOptionChecked(QStringLiteral("not_equal"))) {
    opts.operators.push_back(ComparisonOperatorKind::NotEqual);
  }
  const QStringList chosenFields = dlg.selectedIds();
  if (!chosenFields.isEmpty() && static_cast<size_t>(chosenFields.size()) < cls->fields.size()) {
    for (const QString& fn : chosenFields) opts.selectedFieldNames.push_back(fn);
  }

  const PlanResult planned = ComparisonOperatorGenerator::generate(ctx, opts);
  if (!planned.has_value()) {
    editor_refactor_detail::reportStatus(view, planned.error().message, outStatusMessage);
    return false;
  }
  return applyPlanWithOptionalPreview(*planned, view, host, outStatusMessage);
}

bool EditorRefactorController::runMoveHeaderSource(SourceCodeView* view,
                                                   QWidget* dialogParent,
                                                   QString* outStatusMessage) {
  using namespace gridlock::core::refactor;
  if (!view) return false;
  const RefactorContext ctx = buildContext(view);
  const Availability avail =
      editor_refactor_detail::checkHeaderSourceMoveAvailability(ctx, view->currentFile(), nullptr);
  if (!avail.isAvailable()) {
    editor_refactor_detail::reportStatus(view, avail.reason, outStatusMessage);
    return false;
  }

  const QString currentPath = view->currentFile();
  const QString pairedPath = findPairedHeaderOrSource(currentPath);
  const auto pairedSnap = loadSnapshotForPath(pairedPath, ctx.language);
  if (!pairedSnap.has_value()) {
    editor_refactor_detail::reportStatus(
        view, QObject::tr("Could not read paired file '%1'.").arg(pairedPath), outStatusMessage);
    return false;
  }

  const QString ext = QFileInfo(currentPath).suffix().trimmed().toLower();
  const bool fromHeader = editor_refactor_detail::isHeaderExtension(ext);
  const PlanResult planned =
      fromHeader
          ? HeaderSourceMover::moveToSource(ctx.document, *pairedSnap, ctx.selection.begin,
                                            ctx.readOnly)
          : HeaderSourceMover::moveToHeader(*pairedSnap, ctx.document, ctx.selection.begin,
                                            ctx.readOnly);
  if (!planned.has_value()) {
    editor_refactor_detail::reportStatus(view, planned.error().message, outStatusMessage);
    return false;
  }
  QWidget* host = dialogParent ? dialogParent : static_cast<QWidget*>(view);
  return applyPlanWithOptionalPreview(*planned, view, host, outStatusMessage);
}

namespace {

struct AsmBufferSignals {
  bool nasm = false;
  bool x86Gas = false;
  bool aarch64Gas = false;
  bool arm32Gas = false;
  bool genericGas = false;
  bool bareIntelX86 = false;

  [[nodiscard]] int distinctDialects() const noexcept {
    return (nasm ? 1 : 0) + (x86Gas ? 1 : 0) + (aarch64Gas ? 1 : 0) + (arm32Gas ? 1 : 0);
  }
};

[[nodiscard]] std::string asciiLower(std::string_view sv) {
  std::string out(sv);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

template <size_t N>
[[nodiscard]] bool inSortedTable(const std::array<std::string_view, N>& table,
                                 std::string_view word) noexcept {
  return std::binary_search(table.begin(), table.end(), word);
}

[[nodiscard]] bool isAsmTokenChar(char c) noexcept {
  const auto u = static_cast<unsigned char>(c);
  return std::isalnum(u) != 0 || c == '_' || c == '.' || c == '%';
}

[[nodiscard]] bool isX86AttReg(std::string_view tok) noexcept {
  if (tok.size() < 3 || tok[0] != '%') return false;
  const std::string_view r = tok.substr(1);
  static constexpr std::array<std::string_view, 40> kRegs = {
      "ah",  "al",  "ax",  "bh",  "bl",  "bp",  "bpl", "bx",  "ch",  "cl",
      "cs",  "cx",  "dh",  "di",  "dil", "dl",  "ds",  "dx",  "eax", "ebp",
      "ebx", "ecx", "edi", "edx", "eip", "es",  "esi", "esp", "fs",  "gs",
      "rax", "rbp", "rbx", "rcx", "rdi", "rdx", "rip", "rsi", "rsp", "ss",
  };
  if (inSortedTable(kRegs, r)) return true;
  if (r[0] == 'r' && r.size() >= 2 && r.size() <= 4) {
    std::string_view num = r.substr(1);
    if (!num.empty() && (num.back() == 'd' || num.back() == 'w' || num.back() == 'b')) {
      num.remove_suffix(1);
    }
    if ((num.size() == 1 && (num[0] == '8' || num[0] == '9')) ||
        (num.size() == 2 && num[0] == '1' && num[1] >= '0' && num[1] <= '5')) {
      return true;
    }
  }
  return (r.starts_with("xmm") || r.starts_with("ymm") || r.starts_with("zmm")) &&
         r.size() >= 4 && std::isdigit(static_cast<unsigned char>(r[3])) != 0;
}

[[nodiscard]] bool isBareIntelX86Reg(std::string_view r) noexcept {
  static constexpr std::array<std::string_view, 20> kRegs = {
      "eax", "ebp", "ebx", "ecx", "edi", "edx", "eip", "esi", "esp", "rax",
      "rbp", "rbx", "rcx", "rdi", "rdx", "rip", "rsi", "rsp", "xmm0", "ymm0",
  };
  return inSortedTable(kRegs, r);
}

[[nodiscard]] bool isAArch64Reg(std::string_view r) noexcept {
  if (r == "xzr" || r == "wzr" || r == "wsp") return true;
  if (r.size() < 2 || r.size() > 3 || (r[0] != 'x' && r[0] != 'w')) return false;
  if (r.size() == 2) return r[1] >= '0' && r[1] <= '9';
  if (r[1] == '1' || r[1] == '2') return r[2] >= '0' && r[2] <= '9';
  return r[1] == '3' && r[2] == '0';
}

[[nodiscard]] bool isArm32Reg(std::string_view r) noexcept {
  return r.size() == 2 && r[0] == 'r' && r[1] >= '0' && r[1] <= '7';
}

void scanAsmLineTokens(std::string_view rawLine, bool& inBlockComment, AsmBufferSignals& sig) {
  static constexpr std::array<std::string_view, 15> kNasmPreproc = {
      "%assign", "%define", "%endif", "%endmacro", "%endrep", "%idefine", "%if", "%ifdef",
      "%ifndef", "%imacro", "%include", "%macro", "%rep", "%use", "%xdefine",
  };
  static constexpr std::array<std::string_view, 15> kNasmDirectives = {
      "bits", "default", "extern", "global", "incbin", "resb", "resd", "resq",
      "resw", "section", "segment", "times", "use16", "use32", "use64",
  };
  static constexpr std::array<std::string_view, 32> kAttMnemonics = {
      "addl", "addq", "andl", "andq", "callq", "cltq", "cmpl", "cmpq",
      "cqto", "decl", "decq", "imull", "imulq", "incl", "incq", "jmpq",
      "leal", "leaq", "leaveq", "movabsq", "movb", "movl", "movq", "movslq",
      "movzbl", "movzbq", "orl", "orq", "popl", "popq", "pushl", "pushq",
  };
  static constexpr std::array<std::string_view, 8> kAttMnemonicsTail = {
      "retq", "salq", "sarq", "shlq", "shrq", "subl", "subq", "xorq",
  };
  static constexpr std::array<std::string_view, 16> kAArch64Mnemonics = {
      "adrp", "blr", "cbnz", "cbz", "csel", "cset", "eret", "ldar",
      "ldp", "ldxr", "madd", "msub", "stp", "stlr", "tbnz", "tbz",
  };
  static constexpr std::array<std::string_view, 18> kGenericGasDirectives = {
      ".align", ".asciz", ".balign", ".bss", ".byte", ".cfi_endproc", ".cfi_startproc", ".data",
      ".global", ".globl", ".long", ".p2align", ".quad", ".rodata", ".section", ".size",
      ".string", ".text",
  };

  std::string cleaned;
  cleaned.reserve(rawLine.size());
  bool inQuote = false;
  char quoteCh = '\0';
  for (size_t i = 0; i < rawLine.size(); ++i) {
    const char c = rawLine[i];
    if (inBlockComment) {
      if (c == '*' && i + 1 < rawLine.size() && rawLine[i + 1] == '/') {
        inBlockComment = false;
        ++i;
      }
      continue;
    }
    if (inQuote) {
      if (c == '\\' && i + 1 < rawLine.size()) {
        ++i;
      } else if (c == quoteCh) {
        inQuote = false;
      }
      continue;
    }
    if (c == '/' && i + 1 < rawLine.size() && rawLine[i + 1] == '*') {
      inBlockComment = true;
      ++i;
      continue;
    }
    if (c == '/' && i + 1 < rawLine.size() && rawLine[i + 1] == '/') {
      break;
    }
    if (c == '"' || c == '\'') {
      inQuote = true;
      quoteCh = c;
      cleaned.push_back(' ');
      continue;
    }
    cleaned.push_back(c);
  }

  size_t pos = 0;
  while (pos < cleaned.size() && (cleaned[pos] == ' ' || cleaned[pos] == '\t' || cleaned[pos] == '\r')) {
    ++pos;
  }
  if (pos >= cleaned.size()) return;
  if (cleaned[pos] == '#' || cleaned[pos] == ';' || cleaned[pos] == '@') return;

  struct Tok {
    std::string low;
    bool isLabel = false;
  };
  std::vector<Tok> toks;
  bool hasBraceList = false;
  for (size_t i = pos; i < cleaned.size();) {
    const char c = cleaned[i];
    if (c == '{' || c == '}') hasBraceList = true;
    if (isAsmTokenChar(c)) {
      const size_t s = i++;
      while (i < cleaned.size() && isAsmTokenChar(cleaned[i])) ++i;
      const bool isLbl = (i < cleaned.size() && cleaned[i] == ':');
      toks.push_back(Tok{asciiLower(std::string_view(cleaned).substr(s, i - s)), isLbl});
      continue;
    }
    ++i;
  }
  if (toks.empty()) return;

  size_t stmtIdx = 0;
  if (toks[0].isLabel) {
    stmtIdx = 1;
    if (stmtIdx >= toks.size()) return;
  }
  const std::string& head = toks[stmtIdx].low;

  if (inSortedTable(kNasmPreproc, head)) {
    sig.nasm = true;
    return;
  }
  if (head == ".code64" || head == ".code32" || head == ".code16" ||
      head == ".intel_syntax" || head == ".att_syntax") {
    sig.x86Gas = true;
    sig.genericGas = true;
    return;
  }
  if (head == ".syntax" || head == ".thumb" || head == ".thumb_func" || head == ".arm" ||
      head == ".eabi_attribute" || head == ".fpu") {
    sig.arm32Gas = true;
    sig.genericGas = true;
    return;
  }
  if (head == ".arch" && stmtIdx + 1 < toks.size()) {
    sig.genericGas = true;
    const std::string& archVal = toks[stmtIdx + 1].low;
    if (archVal.starts_with("armv8") || archVal.starts_with("armv9") || archVal.starts_with("aarch64")) {
      sig.aarch64Gas = true;
    } else if (archVal.starts_with("armv") || archVal == "arm") {
      sig.arm32Gas = true;
    }
    return;
  }
  if (inSortedTable(kGenericGasDirectives, head)) {
    sig.genericGas = true;
    return;
  }
  if (inSortedTable(kNasmDirectives, head)) {
    if (head == "section" || head == "segment") {
      if (stmtIdx + 1 < toks.size() && toks[stmtIdx + 1].low.starts_with('.')) sig.nasm = true;
    } else if (head == "default") {
      if (stmtIdx + 1 < toks.size() && (toks[stmtIdx + 1].low == "rel" || toks[stmtIdx + 1].low == "abs")) {
        sig.nasm = true;
      }
    } else {
      sig.nasm = true;
    }
    return;
  }

  if (inSortedTable(kAttMnemonics, head) || inSortedTable(kAttMnemonicsTail, head)) {
    sig.x86Gas = true;
  }
  if (inSortedTable(kAArch64Mnemonics, head)) {
    sig.aarch64Gas = true;
  }
  if (head == "blx" || head == "ldmia" || head == "stmia" || head == "ldmfd" || head == "stmfd" ||
      (head == "bx" && stmtIdx + 1 < toks.size() && toks[stmtIdx + 1].low == "lr")) {
    sig.arm32Gas = true;
  }
  if ((head == "push" || head == "pop") && hasBraceList) {
    sig.arm32Gas = true;
  }

  for (size_t k = stmtIdx + 1; k < toks.size(); ++k) {
    if (toks[k].isLabel) continue;
    const std::string& t = toks[k].low;
    if (isX86AttReg(t)) {
      sig.x86Gas = true;
    } else if (isAArch64Reg(t)) {
      sig.aarch64Gas = true;
    } else if (isArm32Reg(t)) {
      sig.arm32Gas = true;
    } else if (isBareIntelX86Reg(t)) {
      sig.bareIntelX86 = true;
    }
  }
}

[[nodiscard]] AsmBufferSignals scanAssemblyBufferSignals(const core::editor::BufferEngine& engine) {
  constexpr size_t kMaxLines = 256u;
  constexpr size_t kMaxBytes = 16384u;
  const size_t lineCount = (std::min)(engine.line_count(), kMaxLines);

  AsmBufferSignals sig;
  bool inBlock = false;
  size_t totalBytes = 0;
  for (size_t ln = 0; ln < lineCount && totalBytes < kMaxBytes; ++ln) {
    const std::string line = engine.line_text(ln);
    totalBytes += line.size() + 1u;
    scanAsmLineTokens(line, inBlock, sig);
  }
  if (sig.distinctDialects() > 0 || sig.bareIntelX86) {
    return sig;
  }

  // Pass 2: if no uncommented arch-specific markers were found (e.g. uncommenting a commented `.s`
  // buffer whose only uncommented lines are `.globl`/labels), strip one leading comment token
  // (`//`, `#`, `@`, `;`) and re-scan so uncomment preserves dialect.
  AsmBufferSignals commentedSig;
  bool inCommentBlock = false;
  totalBytes = 0;
  for (size_t ln = 0; ln < lineCount && totalBytes < kMaxBytes; ++ln) {
    const std::string line = engine.line_text(ln);
    totalBytes += line.size() + 1u;
    std::string_view sv(line);
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) sv.remove_prefix(1);
    if (sv.starts_with("//")) {
      sv.remove_prefix(2);
    } else if (!sv.empty() && (sv.front() == '#' || sv.front() == '@' || sv.front() == ';')) {
      sv.remove_prefix(1);
    } else {
      continue;
    }
    scanAsmLineTokens(sv, inCommentBlock, commentedSig);
  }
  if (commentedSig.distinctDialects() > 0) {
    commentedSig.genericGas = commentedSig.genericGas || sig.genericGas;
    return commentedSig;
  }
  return sig;
}

[[nodiscard]] QString workspaceAssemblyTargetTriple(const QString& filePath) {
  const QString wsRoot = core::ConfigManager::instance().workspacePath().trimmed();
  if (wsRoot.isEmpty() || filePath.trimmed().isEmpty()) return {};
  const QString cleanWs = QDir::cleanPath(QFileInfo(wsRoot).absoluteFilePath());
  const QString cleanFile = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());
  if (!cleanFile.startsWith(cleanWs + QLatin1Char('/')) && cleanFile != cleanWs) {
    return {};
  }
  if (QFileInfo::exists(QDir(cleanWs).filePath(QStringLiteral(".gridlock/settings.toml")))) {
    const auto poly = core::PolyglotBuildDetector::loadWorkspaceSettings(cleanWs);
    if (!poly.zigTargetTriple.trimmed().isEmpty()) return poly.zigTargetTriple.trimmed();
    if (!poly.cargoTargetTriple.trimmed().isEmpty()) return poly.cargoTargetTriple.trimmed();
  }
  const QString gdbPath =
      QString::fromStdString(core::ConfigManager::instance().projectSettings().customGdbPath).toLower();
  if (gdbPath.contains(QLatin1String("aarch64")) || gdbPath.contains(QLatin1String("arm64"))) {
    return QStringLiteral("aarch64-linux-gnu");
  }
  if (gdbPath.contains(QLatin1String("arm-")) || gdbPath.contains(QLatin1String("armv"))) {
    return QStringLiteral("armv7-linux-gnueabihf");
  }
  return {};
}

[[nodiscard]] QString hostGasTargetTriple() {
  const QString arch = QSysInfo::currentCpuArchitecture().trimmed().toLower();
  if (arch == QLatin1String("x86_64") || arch == QLatin1String("amd64")) {
    return QStringLiteral("x86_64-linux-gnu");
  }
  if (arch == QLatin1String("arm64") || arch == QLatin1String("aarch64")) {
    return QStringLiteral("aarch64-linux-gnu");
  }
  if (arch == QLatin1String("arm")) {
    return QStringLiteral("armv7-linux-gnueabihf");
  }
  if (arch == QLatin1String("i386") || arch == QLatin1String("i686")) {
    return QStringLiteral("i686-linux-gnu");
  }
  return {};
}

}  // namespace

namespace editor_refactor_detail {

void resolveAssemblyDialectAndTriple(const SourceCodeView* view,
                                     const QString& path,
                                     const QString& rawSuffix,
                                     core::refactor::LanguageContext& lang) {
  const QString extLower = rawSuffix.toLower();
  if (rawSuffix == QLatin1String("S")) {
    lang.preprocessed = true;
  }

  // Priority 1: explicit `.nasm` extension or Nasm editor language mode.
  if (extLower == QLatin1String("nasm") ||
      (view && view->languageMode() == SourceCodeView::LanguageMode::Nasm)) {
    lang.dialect = QStringLiteral("nasm");
    return;
  }

  // Priority 3 (evaluated before workspace/host fallback so contradictory buffers stay Ambiguous).
  const AsmBufferSignals sig =
      view ? scanAssemblyBufferSignals(view->bufferEngine()) : AsmBufferSignals{};
  const int distinct = sig.distinctDialects();
  if (distinct > 1) {
    return;
  }
  if (distinct == 1) {
    if (sig.nasm) {
      lang.dialect = QStringLiteral("nasm");
    } else if (sig.aarch64Gas) {
      lang.dialect = QStringLiteral("gas");
      lang.targetTriple = QStringLiteral("aarch64-linux-gnu");
    } else if (sig.arm32Gas) {
      lang.dialect = QStringLiteral("gas");
      lang.targetTriple = QStringLiteral("armv7-linux-gnueabihf");
    } else if (sig.x86Gas) {
      lang.dialect = QStringLiteral("gas");
      lang.targetTriple = QStringLiteral("x86_64-linux-gnu");
    }
    return;
  }

  // Priority 2: active workspace build/target triple metadata (when file belongs to workspace).
  const QString wsTriple = workspaceAssemblyTargetTriple(path);
  if (!wsTriple.isEmpty()) {
    lang.dialect = QStringLiteral("gas");
    lang.targetTriple = wsTriple;
    return;
  }

  // Bare Intel x86 syntax without `.intel_syntax` or NASM directives stays Ambiguous.
  if (sig.bareIntelX86 && !sig.genericGas) {
    return;
  }

  // Priority 4: host-architecture GAS triple fallback for plain `.s` / `.S` files.
  if (extLower == QLatin1String("s")) {
    const QString hostTriple = hostGasTargetTriple();
    if (!hostTriple.isEmpty()) {
      lang.dialect = QStringLiteral("gas");
      lang.targetTriple = hostTriple;
    }
  }
}

}  // namespace editor_refactor_detail

}  // namespace gridlock::ui
