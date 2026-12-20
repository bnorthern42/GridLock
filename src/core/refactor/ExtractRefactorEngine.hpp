/**
 * @file ExtractRefactorEngine.hpp
 * @brief Composable Extract Function / Extract Method analysis and RefactorPlan generator
 *        with parameter passing and return-type inference for C and C++.
 */

#pragma once

#include "RefactorAction.hpp"
#include "RefactorTypes.hpp"

#include <QString>
#include <QStringView>

#include <cstdint>
#include <expected>
#include <stop_token>
#include <vector>

namespace gridlock::core::refactor {

/** @brief Target placement mode for extracted functions or class/struct methods. */
enum class ExtractPlacement : std::uint8_t {
  Auto,            ///< Free function outside classes; inline/out-of-line matching enclosing method.
  FreeFunction,    ///< Insert free function immediately above the enclosing function.
  InlineMethod,    ///< Insert inline method definition inside the enclosing class/struct body.
  OutOfLineMethod, ///< Insert declaration in class/struct body and out-of-line definition.
};

/** @brief Configuration options passed to ExtractRefactorEngine. */
struct ExtractOptions {
  QString functionName;
  ExtractPlacement placement = ExtractPlacement::Auto;
};

/** @brief Single inferred parameter for an extracted function or method. */
struct InferredParameter {
  QString name;
  QString baseType;
  QString signatureType;
  bool mutated = false;
  bool passedByPointer = false;

  bool operator==(const InferredParameter&) const noexcept = default;
};

/** @brief Structured inference result computed before generating RefactorPlan TextEdits. */
struct ExtractAnalysis {
  bool isMethod = false;
  bool isConstMethod = false;
  QString enclosingClassName;
  QString enclosingFunctionReturnType;
  QString returnType = QStringLiteral("void");
  QString returnVariableName;
  QString returnVariableDeclaredType;
  bool returnVariableDeclaredInSelection = false;
  bool propagatesReturnStatement = false;
  std::vector<InferredParameter> parameters;
};

/**
 * @class ExtractRefactorEngine
 * @brief Stateless planner analyzing a UTF-8 byte selection inside a C/C++ DocumentSnapshot
 *        and producing a validated, CRLF/LF-preserving RefactorPlan.
 */
class ExtractRefactorEngine final {
 public:
  /** @brief Validates selection bounds, UTF-8 boundaries, balance, and enclosing function scope. */
  [[nodiscard]] static Availability checkAvailability(const RefactorContext& ctx,
                                                      bool isCpp = true);

  /** @brief Infers parameters, mutability, return type, and class/method context for @p ctx. */
  [[nodiscard]] static std::expected<ExtractAnalysis, RefactorError> analyze(
      const RefactorContext& ctx,
      const ExtractOptions& options = {},
      bool isCpp = true);

  /** @brief Computes and preflight-validates a RefactorPlan for Extract Function / Method. */
  [[nodiscard]] static PlanResult planExtract(const RefactorContext& ctx,
                                              const ExtractOptions& options,
                                              bool isCpp = true,
                                              std::stop_token stop = {});
};

/**
 * @class ExtractFunctionAction
 * @brief IRefactorAction wrapper exposing ExtractRefactorEngine through RefactorService.
 */
class ExtractFunctionAction final : public IRefactorAction {
 public:
  static constexpr QStringView kActionId = u"refactor.extract_function";

  explicit ExtractFunctionAction(bool isCpp = true,
                                 ExtractPlacement defaultPlacement = ExtractPlacement::Auto);
  ~ExtractFunctionAction() override = default;

  [[nodiscard]] ActionDescriptor descriptor() const override;
  [[nodiscard]] Availability availability(const RefactorContext& ctx) const override;
  [[nodiscard]] PlanResult plan(const RefactorContext& ctx,
                                const ActionArguments& args,
                                std::stop_token stop = {}) const override;

 private:
  bool m_isCpp = true;
  ExtractPlacement m_defaultPlacement = ExtractPlacement::Auto;
};

}  // namespace gridlock::core::refactor
