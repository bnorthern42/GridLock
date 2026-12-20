/**
 * @file ComparisonOperatorGenerator.hpp
 * @brief Generates C++ equality (`operator==`, `operator!=`) and C++20+ three-way comparison
 *        (`operator<=>`) declarations/definitions as validated RefactorPlans.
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

/** @brief Individual C++ comparison operator kinds supported by the generator. */
enum class ComparisonOperatorKind : std::uint8_t {
  Equal,      ///< `operator==`
  NotEqual,   ///< `operator!=`
  Spaceship,  ///< C++20+ three-way `operator<=>`
};

/** @brief Summary of comparison operators already declared inside an enclosing class/struct. */
struct ExistingComparisonOperators {
  bool hasEqual = false;
  bool hasNotEqual = false;
  bool hasSpaceship = false;

  [[nodiscard]] constexpr bool contains(ComparisonOperatorKind kind) const noexcept {
    switch (kind) {
      case ComparisonOperatorKind::Equal:
        return hasEqual;
      case ComparisonOperatorKind::NotEqual:
        return hasNotEqual;
      case ComparisonOperatorKind::Spaceship:
        return hasSpaceship;
    }
    return false;
  }

  bool operator==(const ExistingComparisonOperators&) const noexcept = default;
};

/** @brief Configuration options controlling comparison operator generation. */
struct ComparisonOperatorOptions {
  /**
   * @brief Operators to emit. When empty, auto-selects by C++ standard:
   *        - C++20+ (without explicit field subset): `{Spaceship}`
   *        - C++20+ (with explicit field subset): `{Equal}`
   *        - Pre-C++20: `{Equal, NotEqual}`
   */
  std::vector<ComparisonOperatorKind> operators;
  /** @brief Field names to include in member-wise `operator==` (empty = all non-static fields). */
  std::vector<QString> selectedFieldNames;
  /** @brief 0-based indices into EnclosingClassContext::fields for member-wise `operator==`. */
  std::vector<int> selectedFieldIndices;
  /**
   * @brief Prefer `= default;` for C++20+ `operator==` when no explicit field subset is requested.
   *        Set to `false` to emit a member-wise `operator==` body even in C++20+.
   */
  bool preferDefaulted = true;
  /** @brief Skip operators already declared inside the enclosing class/struct. */
  bool skipExisting = true;
  /** @brief Optional override for C++20+ mode instead of inferring from `LanguageContext::standard`. */
  std::optional<bool> cpp20Override;
  /** @brief Optional UTF-8 byte offset inside the class body for inline insertion. */
  std::optional<std::uint64_t> insertOffset;
};

/**
 * @class ComparisonOperatorGenerator
 * @brief Stateless planner detecting existing `operator==`, `operator!=`, and `operator<=>`
 *        declarations inside an enclosing C++ class/struct and generating validated,
 *        standard-aware, CRLF/LF-preserving RefactorPlans.
 */
class ComparisonOperatorGenerator final {
 public:
  /**
   * @brief Returns true when @p standard denotes C++20 or newer (e.g. `c++20`, `c++23`, `gnu++20`,
   *        `c++2a`, `c++2b`, `c++latest`, `20`, `23`). Empty strings default to true.
   */
  [[nodiscard]] static bool isCpp20OrLater(const QString& standard) noexcept;

  /** @brief Detects already-declared comparison operators in the enclosing class/struct. */
  [[nodiscard]] static std::expected<ExistingComparisonOperators, RefactorError> detectExisting(
      const DocumentSnapshot& snapshot,
      ByteOffset cursorOffset);

  /** @brief Generates and preflight-validates a RefactorPlan inserting comparison operators. */
  [[nodiscard]] static PlanResult generate(const RefactorContext& ctx,
                                           const ComparisonOperatorOptions& options = {});
};

}  // namespace gridlock::core::refactor
