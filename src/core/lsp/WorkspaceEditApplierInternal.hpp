/**
 * @file WorkspaceEditApplierInternal.hpp
 * @brief Internal helpers shared between `WorkspaceEditApplier.cpp` and `WorkspaceEditResourceOps.cpp`.
 */

#pragma once

#include "WorkspaceEditApplier.hpp"

#include <QString>
#include <QVector>

#include <cstddef>
#include <string>
#include <vector>

namespace gridlock::core::workspace_edit_detail {

struct ResolvedByteEdit {
  size_t startByte = 0;
  size_t endByte = 0;
  size_t originalIndex = 0;
  std::string replacementUtf8;
};

[[nodiscard]] bool resolveAndSortByteEdits(const editor::BufferEngine& engine,
                                           const QVector<LspTextEdit>& edits,
                                           std::vector<ResolvedByteEdit>* outSorted,
                                           QString* outError);

[[nodiscard]] bool validateConfinement(const QString& rawPath,
                                       const QString& normPath,
                                       const WorkspaceEditApplier::ApplyOptions& options,
                                       QString* outError);

[[nodiscard]] WorkspaceEditApplier::ApplyResult applyWithResourceOperations(
    const LspWorkspaceEdit& workspaceEdit,
    const WorkspaceEditApplier::BufferResolverFn& resolver,
    const WorkspaceEditApplier::ApplyOptions& options);

}  // namespace gridlock::core::workspace_edit_detail
