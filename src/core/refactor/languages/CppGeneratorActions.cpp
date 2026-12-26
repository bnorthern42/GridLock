/**
 * @file CppGeneratorActions.cpp
 * @brief Implementation of pure `IRefactorAction` wrappers for C/C++ class generators and
 *        multi-document header/source definition moves.
 */

#include "CppGeneratorActions.hpp"

#include "../ComparisonOperatorGenerator.hpp"
#include "../ConstructorGenerator.hpp"
#include "../HeaderSourceMover.hpp"
#include "../SpecialMembersGenerator.hpp"
#include "ScopedRefactorAction.hpp"

#include <QFileInfo>

#include <utility>

namespace gridlock::core::refactor {

namespace {

[[nodiscard]] bool isHeaderExt(const QString& extLower) noexcept {
  return extLower == QLatin1String("hpp") || extLower == QLatin1String("h") ||
         extLower == QLatin1String("hh") || extLower == QLatin1String("hxx");
}

[[nodiscard]] bool isSourceExt(const QString& extLower) noexcept {
  return extLower == QLatin1String("cpp") || extLower == QLatin1String("cc") ||
         extLower == QLatin1String("cxx") || extLower == QLatin1String("c");
}

}  // namespace

std::shared_ptr<const IRefactorAction> makeGenerateConstructorAction() {
  ActionDescriptor desc;
  desc.id = StandardActionIds::kGenerateConstructorActionId.toString();
  desc.title = QStringLiteral("Generate &Constructor...");
  desc.category = QStringLiteral("Code Generation");
  desc.requirement = AnalysisRequirement::SyntaxTree;
  desc.supportsMultiFile = false;
  desc.inputSpec = ActionInputSpec{
      ActionInputKind::ConstructorPicker,
      QStringLiteral("Generate Constructor"),
      {},
      {},
      QStringLiteral("refactorGenerateConstructorDialog"),
  };
  desc.menuObjectName = QStringLiteral("refactorAction_generate_constructor");
  desc.accessibleName = QStringLiteral("Generate Constructor");

  return std::make_shared<ScopedRefactorAction>(
      std::move(desc), QStringLiteral("cpp"),
      [](const RefactorContext& ctx) -> Availability {
        const auto cls =
            ConstructorGenerator::inspectEnclosingClass(ctx.document, ctx.selection.begin);
        if (!cls.has_value()) {
          return Availability{AvailabilityState::InvalidSelection, cls.error().message};
        }
        return Availability{AvailabilityState::Available, {}};
      },
      [](std::string_view, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token stop) -> PlanResult {
        if (stop.stop_requested()) {
          return std::unexpected(
              RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Cancelled.")});
        }
        ConstructorOptions opts;
        if (const auto* ctorArgs = std::get_if<GenerateConstructorArgs>(&args)) {
          opts.selectedFieldNames = ctorArgs->selectedFieldNames;
          opts.markExplicit = ctorArgs->markExplicit;
        } else if (!std::holds_alternative<NoArgs>(args)) {
          return std::unexpected(RefactorError{
              RefactorErrorCode::InvalidArguments,
              QStringLiteral("Generate Constructor expects GenerateConstructorArgs or NoArgs.")});
        }
        PlanResult plan = ConstructorGenerator::generate(ctx, opts);
        if (stop.stop_requested()) {
          return std::unexpected(
              RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Cancelled.")});
        }
        return plan;
      });
}

std::shared_ptr<const IRefactorAction> makeGenerateSpecialMembersAction() {
  ActionDescriptor desc;
  desc.id = StandardActionIds::kGenerateSpecialMembersActionId.toString();
  desc.title = QStringLiteral("Generate &Special Members (Rule of 5)...");
  desc.category = QStringLiteral("Code Generation");
  desc.requirement = AnalysisRequirement::SyntaxTree;
  desc.supportsMultiFile = false;
  desc.inputSpec = ActionInputSpec{
      ActionInputKind::SpecialMembersPicker,
      QStringLiteral("Generate Special Members (Rule of 5)"),
      {},
      {},
      QStringLiteral("refactorGenerateSpecialMembersDialog"),
  };
  desc.menuObjectName = QStringLiteral("refactorAction_generate_special_members");
  desc.accessibleName = QStringLiteral("Generate Special Members (Rule of 5)");

  return std::make_shared<ScopedRefactorAction>(
      std::move(desc), QStringLiteral("cpp"),
      [](const RefactorContext& ctx) -> Availability {
        const auto existing =
            SpecialMembersGenerator::detectExisting(ctx.document, ctx.selection.begin);
        if (!existing.has_value()) {
          return Availability{AvailabilityState::InvalidSelection, existing.error().message};
        }
        if (existing->hasDestructor && existing->hasCopyConstructor && existing->hasCopyAssignment &&
            existing->hasMoveConstructor && existing->hasMoveAssignment) {
          return Availability{
              AvailabilityState::Unsafe,
              QStringLiteral("All Rule of 5 special members are already declared in this type.")};
        }
        return Availability{AvailabilityState::Available, {}};
      },
      [](std::string_view, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token stop) -> PlanResult {
        if (stop.stop_requested()) {
          return std::unexpected(
              RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Cancelled.")});
        }
        SpecialMembersOptions opts;
        if (const auto* smArgs = std::get_if<GenerateSpecialMembersArgs>(&args)) {
          for (const QString& id : smArgs->memberIds) {
            if (id == QLatin1String("destructor")) {
              opts.members.push_back(SpecialMemberKind::Destructor);
            } else if (id == QLatin1String("copy_ctor")) {
              opts.members.push_back(SpecialMemberKind::CopyConstructor);
            } else if (id == QLatin1String("copy_assign")) {
              opts.members.push_back(SpecialMemberKind::CopyAssignment);
            } else if (id == QLatin1String("move_ctor")) {
              opts.members.push_back(SpecialMemberKind::MoveConstructor);
            } else if (id == QLatin1String("move_assign")) {
              opts.members.push_back(SpecialMemberKind::MoveAssignment);
            }
          }
          if (smArgs->mode == QLatin1String("delete")) {
            opts.mode = SpecialMemberMode::Delete;
          } else if (smArgs->mode == QLatin1String("stub")) {
            opts.mode = SpecialMemberMode::Stub;
          } else {
            opts.mode = SpecialMemberMode::Default;
          }
          opts.virtualDestructor = smArgs->virtualDestructor;
          opts.noexceptMoves = smArgs->noexceptMoves;
        } else if (!std::holds_alternative<NoArgs>(args)) {
          return std::unexpected(RefactorError{
              RefactorErrorCode::InvalidArguments,
              QStringLiteral(
                  "Generate Special Members expects GenerateSpecialMembersArgs or NoArgs.")});
        }
        PlanResult plan = SpecialMembersGenerator::generate(ctx, opts);
        if (stop.stop_requested()) {
          return std::unexpected(
              RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Cancelled.")});
        }
        return plan;
      });
}

std::shared_ptr<const IRefactorAction> makeGenerateComparisonAction() {
  ActionDescriptor desc;
  desc.id = StandardActionIds::kGenerateComparisonActionId.toString();
  desc.title = QStringLiteral("Generate C&omparison Operators...");
  desc.category = QStringLiteral("Code Generation");
  desc.requirement = AnalysisRequirement::SyntaxTree;
  desc.supportsMultiFile = false;
  desc.inputSpec = ActionInputSpec{
      ActionInputKind::ComparisonPicker,
      QStringLiteral("Generate Comparison Operators"),
      {},
      {},
      QStringLiteral("refactorGenerateComparisonDialog"),
  };
  desc.menuObjectName = QStringLiteral("refactorAction_generate_comparison");
  desc.accessibleName = QStringLiteral("Generate Comparison Operators");

  return std::make_shared<ScopedRefactorAction>(
      std::move(desc), QStringLiteral("cpp"),
      [](const RefactorContext& ctx) -> Availability {
        const auto existing =
            ComparisonOperatorGenerator::detectExisting(ctx.document, ctx.selection.begin);
        if (!existing.has_value()) {
          return Availability{AvailabilityState::InvalidSelection, existing.error().message};
        }
        if (existing->hasEqual && existing->hasNotEqual && existing->hasSpaceship) {
          return Availability{
              AvailabilityState::Unsafe,
              QStringLiteral("Comparison operators are already declared in this type.")};
        }
        return Availability{AvailabilityState::Available, {}};
      },
      [](std::string_view, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token stop) -> PlanResult {
        if (stop.stop_requested()) {
          return std::unexpected(
              RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Cancelled.")});
        }
        ComparisonOperatorOptions opts;
        if (const auto* cmpArgs = std::get_if<GenerateComparisonArgs>(&args)) {
          for (const QString& op : cmpArgs->operatorIds) {
            if (op == QLatin1String("spaceship")) {
              opts.operators.push_back(ComparisonOperatorKind::Spaceship);
            } else if (op == QLatin1String("equal")) {
              opts.operators.push_back(ComparisonOperatorKind::Equal);
            } else if (op == QLatin1String("not_equal")) {
              opts.operators.push_back(ComparisonOperatorKind::NotEqual);
            }
          }
          opts.selectedFieldNames = cmpArgs->selectedFieldNames;
          opts.preferDefaulted = cmpArgs->preferDefaulted;
          opts.cpp20Override = cmpArgs->cpp20Override;
        } else if (!std::holds_alternative<NoArgs>(args)) {
          return std::unexpected(RefactorError{
              RefactorErrorCode::InvalidArguments,
              QStringLiteral(
                  "Generate Comparison Operators expects GenerateComparisonArgs or NoArgs.")});
        }
        PlanResult plan = ComparisonOperatorGenerator::generate(ctx, opts);
        if (stop.stop_requested()) {
          return std::unexpected(
              RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Cancelled.")});
        }
        return plan;
      });
}

std::shared_ptr<const IRefactorAction> makeMoveHeaderSourceAction(QString requiredLanguageId) {
  ActionDescriptor desc;
  desc.id = StandardActionIds::kMoveHeaderSourceActionId.toString();
  desc.title = QStringLiteral("&Move Definition to Source / Header");
  desc.category = QStringLiteral("Refactor");
  desc.requirement = AnalysisRequirement::SyntaxTree;
  desc.supportsMultiFile = true;
  desc.inputSpec = {};
  desc.menuObjectName = QStringLiteral("refactorAction_move_header_source");
  desc.accessibleName = QStringLiteral("Move Definition Between Header and Source");

  return std::make_shared<ScopedRefactorAction>(
      std::move(desc), std::move(requiredLanguageId),
      [](const RefactorContext& ctx) -> Availability {
        const QString currentPath = ctx.document.id.filePath;
        const QString ext = QFileInfo(currentPath).suffix().trimmed().toLower();
        if (!isHeaderExt(ext) && !isSourceExt(ext)) {
          return Availability{
              AvailabilityState::Unsupported,
              QStringLiteral("Open a saved C/C++ header or source file to move definitions.")};
        }
        if (!ctx.companionDocument.has_value()) {
          return Availability{
              AvailabilityState::InvalidSelection,
              QStringLiteral("No paired header/source file found for '%1'.")
                  .arg(QFileInfo(currentPath).fileName())};
        }
        return Availability{AvailabilityState::Available, {}};
      },
      [](std::string_view, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token stop) -> PlanResult {
        if (stop.stop_requested()) {
          return std::unexpected(
              RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Cancelled.")});
        }
        if (!std::holds_alternative<NoArgs>(args) &&
            !std::holds_alternative<CustomActionArgs>(args)) {
          return std::unexpected(RefactorError{
              RefactorErrorCode::InvalidArguments,
              QStringLiteral("Move Definition Between Header and Source expects NoArgs.")});
        }
        if (!ctx.companionDocument.has_value()) {
          return std::unexpected(RefactorError{
              RefactorErrorCode::InvalidSelection,
              QStringLiteral("No paired header/source snapshot supplied in RefactorContext.")});
        }
        const QString ext = QFileInfo(ctx.document.id.filePath).suffix().trimmed().toLower();
        const bool fromHeader = isHeaderExt(ext);
        PlanResult plan =
            fromHeader ? HeaderSourceMover::moveToSource(ctx.document, *ctx.companionDocument,
                                                         ctx.selection.begin, ctx.readOnly)
                       : HeaderSourceMover::moveToHeader(*ctx.companionDocument, ctx.document,
                                                         ctx.selection.begin, ctx.readOnly);
        if (stop.stop_requested()) {
          return std::unexpected(
              RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Cancelled.")});
        }
        return plan;
      },
      [](const RefactorContext& ctx) -> QString {
        const QString ext = QFileInfo(ctx.document.id.filePath).suffix().trimmed().toLower();
        if (isHeaderExt(ext)) return QStringLiteral("&Move Definition to Source");
        if (isSourceExt(ext)) return QStringLiteral("&Move Definition to Header");
        return QStringLiteral("&Move Definition to Source / Header");
      });
}

}  // namespace gridlock::core::refactor
