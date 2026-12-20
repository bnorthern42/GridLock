/**
 * @file SpecialMembersGenerator.hpp
 * @brief Generates C++ Rule of 5 special member functions (destructor, copy/move constructors,
 *        copy/move assignment operators) as `= default`, `= delete`, or member-wise stubs.
 */

#pragma once

#include "RefactorAction.hpp"
#include "RefactorTypes.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <vector>

namespace gridlock::core::refactor {

/** @brief Individual C++ Rule of 5 special member function kinds. */
enum class SpecialMemberKind : std::uint8_t {
  Destructor,
  CopyConstructor,
  CopyAssignment,
  MoveConstructor,
  MoveAssignment,
};

/** @brief Code generation style for emitted special member declarations/definitions. */
enum class SpecialMemberMode : std::uint8_t {
  Default,  ///< Emit `= default;` (with `noexcept` on move operations).
  Delete,   ///< Emit `= delete;`.
  Stub,     ///< Emit member-wise stub definitions (`return *this;` on assignment operators).
};

/** @brief Summary of special member functions already declared inside an enclosing class/struct. */
struct ExistingSpecialMembers {
  bool hasDestructor = false;
  bool hasCopyConstructor = false;
  bool hasCopyAssignment = false;
  bool hasMoveConstructor = false;
  bool hasMoveAssignment = false;

  [[nodiscard]] constexpr bool contains(SpecialMemberKind kind) const noexcept {
    switch (kind) {
      case SpecialMemberKind::Destructor:
        return hasDestructor;
      case SpecialMemberKind::CopyConstructor:
        return hasCopyConstructor;
      case SpecialMemberKind::CopyAssignment:
        return hasCopyAssignment;
      case SpecialMemberKind::MoveConstructor:
        return hasMoveConstructor;
      case SpecialMemberKind::MoveAssignment:
        return hasMoveAssignment;
    }
    return false;
  }

  bool operator==(const ExistingSpecialMembers&) const noexcept = default;
};

/** @brief Configuration options controlling Rule of 5 generation. */
struct SpecialMembersOptions {
  /** @brief Members to generate (empty defaults to full Rule of 5 preset). */
  std::vector<SpecialMemberKind> members;
  SpecialMemberMode mode = SpecialMemberMode::Default;
  bool virtualDestructor = false;
  bool noexceptMoves = true;
  bool skipExisting = true;
  std::optional<std::uint64_t> insertOffset;

  [[nodiscard]] static std::vector<SpecialMemberKind> ruleOfFive() {
    return {
        SpecialMemberKind::Destructor,
        SpecialMemberKind::CopyConstructor,
        SpecialMemberKind::CopyAssignment,
        SpecialMemberKind::MoveConstructor,
        SpecialMemberKind::MoveAssignment,
    };
  }
};

/**
 * @class SpecialMembersGenerator
 * @brief Stateless planner detecting existing special member declarations inside an enclosing
 *        C++ class/struct and generating validated, CRLF/LF-preserving RefactorPlans.
 */
class SpecialMembersGenerator final {
 public:
  /** @brief Detects already-declared Rule of 5 special members in the enclosing class/struct. */
  [[nodiscard]] static std::expected<ExistingSpecialMembers, RefactorError> detectExisting(
      const DocumentSnapshot& snapshot,
      ByteOffset cursorOffset);

  /** @brief Generates and preflight-validates a RefactorPlan inserting requested special members. */
  [[nodiscard]] static PlanResult generate(const RefactorContext& ctx,
                                           const SpecialMembersOptions& options = {});
};

}  // namespace gridlock::core::refactor
