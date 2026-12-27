/**
 * @file ShellRefactorProvider.cpp
 * @brief Implementation of ShellRefactorProvider composing shared LineCommentAction("#").
 */

#include "ShellRefactorProvider.hpp"
#include "LineCommentAction.hpp"

namespace gridlock::core::refactor {

ShellRefactorProvider::ShellRefactorProvider() {
  m_actions.push_back(std::make_shared<LineCommentAction>(QByteArrayLiteral("#")));
}

QString ShellRefactorProvider::languageId() const { return QStringLiteral("shell"); }

QStringList ShellRefactorProvider::supportedExtensions() const {
  return {
      QStringLiteral(".sh"),      QStringLiteral(".bash"), QStringLiteral(".zsh"),
      QStringLiteral(".ksh"),     QStringLiteral(".dash"), QStringLiteral(".ash"),
      QStringLiteral(".mksh"),    QStringLiteral(".ebuild"), QStringLiteral(".install"),
      QStringLiteral(".fish"),    QStringLiteral(".csh"),  QStringLiteral(".tcsh"),
  };
}

std::span<const std::shared_ptr<const IRefactorAction>> ShellRefactorProvider::actions() const {
  return m_actions;
}

}  // namespace gridlock::core::refactor
