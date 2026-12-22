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
#include "../../../core/refactor/ComparisonOperatorGenerator.hpp"
#include "../../../core/refactor/ConstructorGenerator.hpp"
#include "../../../core/refactor/ExtractRefactorEngine.hpp"
#include "../../../core/refactor/HeaderSourceMover.hpp"
#include "../../../core/refactor/SpecialMembersGenerator.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>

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

}  // namespace gridlock::ui
