/**
 * @file CppRefactorProvider.cpp
 * @brief Implementation of CppRefactorProvider composing shared LineCommentAction("//").
 */

#include "CppRefactorProvider.hpp"
#include "../ExtractRefactorEngine.hpp"
#include "LineCommentAction.hpp"

namespace gridlock::core::refactor {

CppRefactorProvider::CppRefactorProvider() {
  m_actions.push_back(std::make_shared<LineCommentAction>(QByteArrayLiteral("//")));
  m_actions.push_back(std::make_shared<ExtractFunctionAction>(true));
}

QString CppRefactorProvider::languageId() const { return QStringLiteral("cpp"); }

QStringList CppRefactorProvider::supportedExtensions() const {
  return {
      QStringLiteral(".cpp"),
      QStringLiteral(".cc"),
      QStringLiteral(".cxx"),
      QStringLiteral(".hpp"),
      QStringLiteral(".hh"),
      QStringLiteral(".hxx"),
  };
}

std::span<const std::shared_ptr<const IRefactorAction>> CppRefactorProvider::actions() const {
  return m_actions;
}

}  // namespace gridlock::core::refactor
