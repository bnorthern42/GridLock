/**
 * @file LineCommentAction.hpp
 * @brief Reusable byte-offset line-comment toggling action parameterized by comment prefix.
 */

#pragma once

#include "../RefactorAction.hpp"

#include <QByteArray>
#include <QString>
#include <QStringView>

#include <stop_token>

namespace gridlock::core::refactor {

/**
 * @class LineCommentAction
 * @brief Pure IRefactorAction toggling an explicit line-comment prefix across selected lines
 *        while preserving indentation alignment, UTF-8 boundaries, and LF/CRLF line endings.
 */
class LineCommentAction final : public IRefactorAction {
 public:
  static constexpr QStringView kActionId = u"refactor.toggle_line_comment";

  explicit LineCommentAction(QByteArray commentPrefix,
                             bool insertSpaceAfterPrefix = true,
                             QString title = QStringLiteral("Toggle Line Comment"));
  ~LineCommentAction() override = default;

  [[nodiscard]] const QByteArray& commentPrefix() const noexcept { return m_commentPrefix; }
  [[nodiscard]] bool insertSpaceAfterPrefix() const noexcept { return m_insertSpaceAfterPrefix; }

  [[nodiscard]] ActionDescriptor descriptor() const override;
  [[nodiscard]] Availability availability(const RefactorContext& ctx) const override;
  [[nodiscard]] PlanResult plan(const RefactorContext& ctx,
                                const ActionArguments& args,
                                std::stop_token stop = {}) const override;

  /**
   * @brief Validates read-only state and UTF-8 selection bounds shared across comment actions.
   */
  [[nodiscard]] static Availability validateSelectionContext(const RefactorContext& ctx);

 private:
  QByteArray m_commentPrefix;
  bool m_insertSpaceAfterPrefix = true;
  QString m_title;
};

}  // namespace gridlock::core::refactor
