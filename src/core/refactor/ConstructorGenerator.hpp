/**
 * @file ConstructorGenerator.hpp
 * @brief Generates C++ class/struct constructors with declaration-ordered member initializer
 *        lists and optional `explicit` specifiers as validated RefactorPlans.
 */

#pragma once

#include "RefactorAction.hpp"
#include "RefactorTypes.hpp"

#include <QString>

#include <cstdint>
#include <expected>
#include <optional>
#include <vector>

namespace gridlock::core::refactor {

/** @brief C++ member access visibility inside a class or struct. */
enum class AccessSpecifier : std::uint8_t {
  Public,
  Protected,
  Private,
};

/** @brief Parameter passing strategy for non-trivial member field types. */
enum class NonTrivialPassMode : std::uint8_t {
  ValueWithMove,   ///< Pass by value `T param` and initialize via `: field(std::move(param))`.
  ConstReference,  ///< Pass by `const T& param` and initialize via `: field(param)`.
};

/** @brief Parsed non-static, non-constexpr member field inside a C++ class or struct. */
struct ClassFieldInfo {
  QString type;
  QString name;
  AccessSpecifier access = AccessSpecifier::Private;
  bool hasDefaultInitializer = false;
  QString defaultInitializer;
  bool isReference = false;
  bool isConst = false;
  std::uint64_t declarationOffset = 0;
  int declarationIndex = 0;

  bool operator==(const ClassFieldInfo&) const noexcept = default;
};

/** @brief Parsed enclosing C++ class/struct context at a cursor offset. */
struct EnclosingClassContext {
  QString className;
  bool isStruct = false;
  std::uint64_t openBraceByte = 0;
  std::uint64_t closeBraceByte = 0;
  std::uint64_t defaultInsertByte = 0;
  bool needsPublicLabel = false;
  std::vector<ClassFieldInfo> fields;
};

/** @brief Options controlling generated constructor signature, passing style, and placement. */
struct ConstructorOptions {
  /** @brief Field names to include (empty with empty indices selects all parsed fields). */
  std::vector<QString> selectedFieldNames;
  /** @brief 0-based indices into EnclosingClassContext::fields to include. */
  std::vector<int> selectedFieldIndices;
  /** @brief Optional override for `explicit` (std::nullopt = true for 1-arg, false otherwise). */
  std::optional<bool> markExplicit;
  /** @brief Parameter strategy for non-trivial field types (default: pass-by-value + std::move). */
  NonTrivialPassMode nonTrivialPassMode = NonTrivialPassMode::ValueWithMove;
  /** @brief Optional UTF-8 byte offset inside the class body for inline insertion. */
  std::optional<std::uint64_t> insertOffset;
};

/**
 * @class ConstructorGenerator
 * @brief Stateless planner inspecting an enclosing C++ class/struct and producing a validated,
 *        CRLF/LF-preserving RefactorPlan inserting a constructor with a declaration-ordered
 *        member initializer list.
 */
class ConstructorGenerator final {
 public:
  /**
   * @brief Inspects the innermost `class` or `struct` enclosing @p cursorOffset and extracts
   *        its non-static, non-constexpr member fields in declaration order.
   */
  [[nodiscard]] static std::expected<EnclosingClassContext, RefactorError> inspectEnclosingClass(
      const DocumentSnapshot& snapshot,
      ByteOffset cursorOffset);

  /**
   * @brief Derives a clean parameter identifier from a member field name by stripping common
   *        prefixes/suffixes (`m_`, `s_`, leading/trailing `_`) without producing a keyword.
   */
  [[nodiscard]] static QString parameterNameForField(const QString& fieldName);

  /**
   * @brief Generates and preflight-validates a RefactorPlan inserting a C++ constructor into
   *        the enclosing class/struct at `ctx.selection.begin`.
   */
  [[nodiscard]] static PlanResult generate(const RefactorContext& ctx,
                                           const ConstructorOptions& options = {});
};

}  // namespace gridlock::core::refactor
