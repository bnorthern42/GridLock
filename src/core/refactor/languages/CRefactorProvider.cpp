/**
 * @file CRefactorProvider.cpp
 * @brief Implementation of CRefactorProvider composing shared LineCommentAction("//").
 */

#include "CRefactorProvider.hpp"
#include "../ExtractRefactorEngine.hpp"
#include "CppGeneratorActions.hpp"
#include "LineCommentAction.hpp"

namespace gridlock::core::refactor {

CRefactorProvider::CRefactorProvider() {
  m_actions.push_back(std::make_shared<ExtractFunctionAction>(false, ExtractPlacement::FreeFunction));
  m_actions.push_back(makeMoveHeaderSourceAction(QStringLiteral("c")));
  m_actions.push_back(std::make_shared<LineCommentAction>(QByteArrayLiteral("//")));
}

QString CRefactorProvider::languageId() const { return QStringLiteral("c"); }

QStringList CRefactorProvider::supportedExtensions() const {
  return {QStringLiteral(".c"), QStringLiteral(".h")};
}

std::span<const std::shared_ptr<const IRefactorAction>> CRefactorProvider::actions() const {
  return m_actions;
}

}  // namespace gridlock::core::refactor
