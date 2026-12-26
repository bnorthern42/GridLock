/**
 * @file BlockCommentAction.hpp
 * @brief Reusable byte-offset block-comment toggle action.
 */

#pragma once

#include "../RefactorAction.hpp"

#include <QByteArray>
#include <QString>
#include <QStringView>

#include <stop_token>

namespace gridlock::core::refactor {

/**
 * @class BlockCommentAction
 * @brief Pure IRefactorAction toggling a paired block-comment delimiter around the active
 *        non-empty selection with optional nesting-depth awareness (e.g., Rust and Odin).
 */
class BlockCommentAction final : public IRefactorAction {
 public:
  static constexpr QStringView kActionId = u"refactor.toggle_block_comment";

  explicit BlockCommentAction(QByteArray openToken = QByteArrayLiteral("/*"),
                              QByteArray closeToken = QByteArrayLiteral("*/"),
                              bool supportsNesting = false,
                              QString title = QStringLiteral("Toggle Block Comment"));
  ~BlockCommentAction() override = default;

  [[nodiscard]] ActionDescriptor descriptor() const override;
  [[nodiscard]] Availability availability(const RefactorContext& ctx) const override;
  [[nodiscard]] PlanResult plan(const RefactorContext& ctx,
                                const ActionArguments& args,
                                std::stop_token stop = {}) const override;

 private:
  QByteArray m_openToken;
  QByteArray m_closeToken;
  bool m_supportsNesting = false;
  QString m_title;
};

}  // namespace gridlock::core::refactor
