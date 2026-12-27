/**
 * @file WorkspaceEditResourceOps.cpp
 * @brief Transactional ordered resource-operation (`CreateFile` / `RenameFile` / `DeleteFile`)
 *        and interleaved `TextDocumentEdit` applier with virtual preflight and rollback journal.
 */

#include "WorkspaceEditApplierInternal.hpp"
#include "../utils/ErrorLog.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSaveFile>

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gridlock::core::workspace_edit_detail {

WorkspaceEditApplier::ApplyResult applyWithResourceOperations(
    const LspWorkspaceEdit& workspaceEdit,
    const WorkspaceEditApplier::BufferResolverFn& resolver,
    const WorkspaceEditApplier::ApplyOptions& options) {
  WorkspaceEditApplier::ApplyResult result;

  // Ordered transactional path for WorkspaceEdits containing CreateFile / RenameFile / DeleteFile.
  QVector<LspDocumentChangeStep> steps = workspaceEdit.orderedSteps;
  if (steps.isEmpty()) {
    for (int i = 0; i < workspaceEdit.resourceOperations.size(); ++i) {
      steps.append(LspDocumentChangeStep{true, i});
    }
    for (int i = 0; i < workspaceEdit.documentEdits.size(); ++i) {
      steps.append(LspDocumentChangeStep{false, i});
    }
  }

  struct VirtualEntry {
    bool exists = false;
    bool isDir = false;
    editor::BufferEngine* openEngine = nullptr;
    QByteArray bytes;
  };
  QHash<QString, VirtualEntry> vfs;

  auto loadVirtual = [&](const QString& path) -> VirtualEntry& {
    auto it = vfs.find(path);
    if (it != vfs.end()) return it.value();
    VirtualEntry e;
    WorkspaceEditApplier::OpenBufferTarget openTarget{};
    if (resolver) openTarget = resolver(path);
    if (openTarget.engine != nullptr) {
      e.exists = true;
      e.openEngine = openTarget.engine;
      const std::string t = openTarget.engine->text();
      e.bytes = QByteArray(t.data(), static_cast<qsizetype>(t.size()));
    } else {
      const QFileInfo fi(path);
      if (fi.exists()) {
        e.exists = true;
        e.isDir = fi.isDir();
        if (!e.isDir) {
          QFile f(path);
          if (f.open(QIODevice::ReadOnly)) e.bytes = f.readAll();
        }
      }
    }
    return vfs.insert(path, std::move(e)).value();
  };

  struct PlannedAction {
    enum class Type : uint8_t { CreateFile, RenameFile, DeleteFile, EditOpenBuffer, WriteDiskFile };
    Type type = Type::CreateFile;
    QString path;
    QString newPath;
    bool overwrite = false;
    bool recursive = false;
    editor::BufferEngine* openEngine = nullptr;
    QVector<LspTextEdit> openEdits;
    QByteArray newDiskBytes;
    int editCount = 0;
  };
  QVector<PlannedAction> plannedActions;

  // Phase 0: Preflight validation & virtual simulation across all ordered steps.
  for (const LspDocumentChangeStep& step : steps) {
    if (step.isResourceOp) {
      if (step.index < 0 || step.index >= workspaceEdit.resourceOperations.size()) continue;
      const LspResourceOperation& op = workspaceEdit.resourceOperations.at(step.index);
      const QString path = !op.filePath.isEmpty()
                               ? op.filePath
                               : lsp_code_action::normalizeUriOrPath(op.uri);
      if (path.isEmpty() || !validateConfinement(op.rawFilePath, path, options, &result.errorMessage)) {
        if (result.errorMessage.isEmpty()) {
          result.errorMessage = QStringLiteral("WorkspaceEdit resource operation has empty path.");
        }
        glLogWarn("lsp", result.errorMessage, op.uri);
        return result;
      }

      if (op.kind == LspResourceOpKind::Create) {
        VirtualEntry& ve = loadVirtual(path);
        if (ve.exists) {
          if (op.ignoreIfExists && !op.overwrite) continue;
          if (!op.overwrite) {
            result.errorMessage =
                QStringLiteral("CreateFile target '%1' already exists.").arg(path);
            return result;
          }
        }
        ve.exists = true;
        ve.isDir = false;
        ve.openEngine = nullptr;
        ve.bytes.clear();
        PlannedAction act;
        act.type = PlannedAction::Type::CreateFile;
        act.path = path;
        act.overwrite = op.overwrite;
        plannedActions.append(std::move(act));
      } else if (op.kind == LspResourceOpKind::Rename) {
        const QString newPath = !op.newFilePath.isEmpty()
                                    ? op.newFilePath
                                    : lsp_code_action::normalizeUriOrPath(op.newUri);
        if (newPath.isEmpty() ||
            !validateConfinement(op.rawNewFilePath, newPath, options, &result.errorMessage)) {
          if (result.errorMessage.isEmpty()) {
            result.errorMessage = QStringLiteral("RenameFile destination path is empty.");
          }
          glLogWarn("lsp", result.errorMessage, op.newUri);
          return result;
        }
        VirtualEntry& src = loadVirtual(path);
        if (!src.exists) {
          result.errorMessage =
              QStringLiteral("RenameFile source '%1' does not exist.").arg(path);
          return result;
        }
        VirtualEntry& dst = loadVirtual(newPath);
        if (dst.exists) {
          if (op.ignoreIfExists && !op.overwrite) continue;
          if (!op.overwrite) {
            result.errorMessage =
                QStringLiteral("RenameFile target '%1' already exists.").arg(newPath);
            return result;
          }
        }
        const VirtualEntry moved = src;
        src.exists = false;
        src.openEngine = nullptr;
        src.bytes.clear();
        dst = moved;
        dst.openEngine = nullptr;
        PlannedAction act;
        act.type = PlannedAction::Type::RenameFile;
        act.path = path;
        act.newPath = newPath;
        act.overwrite = op.overwrite;
        plannedActions.append(std::move(act));
      } else {
        VirtualEntry& ve = loadVirtual(path);
        if (!ve.exists) {
          if (op.ignoreIfNotExists) continue;
          result.errorMessage =
              QStringLiteral("DeleteFile target '%1' does not exist.").arg(path);
          return result;
        }
        if (ve.isDir && !op.recursive) {
          result.errorMessage =
              QStringLiteral("DeleteFile refused to remove directory '%1' without recursive=true.").arg(path);
          return result;
        }
        ve.exists = false;
        ve.isDir = false;
        ve.openEngine = nullptr;
        ve.bytes.clear();
        PlannedAction act;
        act.type = PlannedAction::Type::DeleteFile;
        act.path = path;
        act.recursive = op.recursive;
        plannedActions.append(std::move(act));
      }
      continue;
    }

    if (step.index < 0 || step.index >= workspaceEdit.documentEdits.size()) continue;
    const LspTextDocumentEdit& docEdit = workspaceEdit.documentEdits.at(step.index);
    const QString path = !docEdit.filePath.isEmpty()
                             ? docEdit.filePath
                             : lsp_code_action::normalizeUriOrPath(docEdit.uri);
    if (path.isEmpty() || !validateConfinement(docEdit.rawFilePath, path, options, &result.errorMessage)) {
      if (result.errorMessage.isEmpty()) {
        result.errorMessage = QStringLiteral("WorkspaceEdit contains an invalid or empty target URI.");
      }
      glLogWarn("lsp", result.errorMessage, docEdit.uri);
      return result;
    }

    WorkspaceEditApplier::OpenBufferTarget openTarget{};
    if (resolver) openTarget = resolver(path);
    if (docEdit.expectedVersion.has_value() && openTarget.engine != nullptr &&
        openTarget.documentVersion.has_value() &&
        *docEdit.expectedVersion != *openTarget.documentVersion) {
      result.errorMessage =
          QStringLiteral("Version mismatch for '%1': WorkspaceEdit expects v%2, buffer is at v%3.")
              .arg(QFileInfo(path).fileName())
              .arg(*docEdit.expectedVersion)
              .arg(*openTarget.documentVersion);
      glLogError("lsp", result.errorMessage, path);
      return result;
    }

    VirtualEntry& ve = loadVirtual(path);
    if (!ve.exists || ve.isDir) {
      result.errorMessage =
          QStringLiteral("Target workspace file '%1' could not be opened for reading.").arg(path);
      return result;
    }

    editor::BufferEngine scratch(
        std::string_view(ve.bytes.constData(), static_cast<size_t>(ve.bytes.size())));
    std::vector<ResolvedByteEdit> sorted;
    if (!resolveAndSortByteEdits(scratch, docEdit.edits, &sorted, &result.errorMessage)) {
      glLogError("lsp", result.errorMessage, path);
      return result;
    }
    for (const auto& re : sorted) {
      scratch.replace_range(re.startByte, re.endByte - re.startByte, re.replacementUtf8);
    }
    const std::string updatedUtf8 = scratch.text();
    ve.bytes = QByteArray(updatedUtf8.data(), static_cast<qsizetype>(updatedUtf8.size()));

    if (ve.openEngine != nullptr) {
      PlannedAction act;
      act.type = PlannedAction::Type::EditOpenBuffer;
      act.path = path;
      act.openEngine = ve.openEngine;
      act.openEdits = docEdit.edits;
      act.editCount = static_cast<int>(sorted.size());
      plannedActions.append(std::move(act));
    } else {
      PlannedAction act;
      act.type = PlannedAction::Type::WriteDiskFile;
      act.path = path;
      act.newDiskBytes = ve.bytes;
      act.editCount = static_cast<int>(sorted.size());
      plannedActions.append(std::move(act));
    }
  }

  // Phase 1: Execute planned actions atomically with reverse-order rollback journal.
  struct RollbackOp {
    enum class Kind : uint8_t { RemoveFile, RestoreFile, RenameBack, UndoBuffer };
    Kind kind = Kind::RemoveFile;
    QString path;
    QString altPath;
    QByteArray prevBytes;
    editor::BufferEngine* engine = nullptr;
  };
  QVector<RollbackOp> journal;

  auto rollbackAll = [&]() {
    for (int i = journal.size() - 1; i >= 0; --i) {
      const auto& rb = journal.at(i);
      if (rb.kind == RollbackOp::Kind::UndoBuffer && rb.engine != nullptr) {
        (void)rb.engine->undo();
      } else if (rb.kind == RollbackOp::Kind::RemoveFile) {
        QFile::remove(rb.path);
      } else if (rb.kind == RollbackOp::Kind::RestoreFile) {
        QDir().mkpath(QFileInfo(rb.path).absolutePath());
        QSaveFile sf(rb.path);
        if (sf.open(QIODevice::WriteOnly)) {
          sf.write(rb.prevBytes);
          sf.commit();
        }
      } else if (rb.kind == RollbackOp::Kind::RenameBack) {
        QDir().mkpath(QFileInfo(rb.altPath).absolutePath());
        QFile::rename(rb.path, rb.altPath);
      }
    }
    result.modifiedFiles.clear();
    result.modifiedDiskFiles.clear();
    result.createdFiles.clear();
    result.renamedFiles.clear();
    result.deletedFiles.clear();
    result.appliedEditCount = 0;
  };

  for (const PlannedAction& act : plannedActions) {
    if (act.type == PlannedAction::Type::CreateFile) {
      const bool existed = QFileInfo::exists(act.path);
      QByteArray prev;
      if (existed) {
        QFile orig(act.path);
        if (orig.open(QIODevice::ReadOnly)) prev = orig.readAll();
      }
      QDir().mkpath(QFileInfo(act.path).absolutePath());
      QSaveFile sf(act.path);
      if (!sf.open(QIODevice::WriteOnly) || !sf.commit()) {
        result.errorMessage = QStringLiteral("Failed to create file '%1'.").arg(act.path);
        rollbackAll();
        return result;
      }
      journal.append(existed ? RollbackOp{RollbackOp::Kind::RestoreFile, act.path, {}, prev, nullptr}
                             : RollbackOp{RollbackOp::Kind::RemoveFile, act.path, {}, {}, nullptr});
      result.createdFiles.append(act.path);
      if (!result.modifiedDiskFiles.contains(act.path)) result.modifiedDiskFiles.append(act.path);
    } else if (act.type == PlannedAction::Type::RenameFile) {
      if (QFileInfo::exists(act.newPath) && act.overwrite) {
        QByteArray prevDst;
        QFile origDst(act.newPath);
        if (origDst.open(QIODevice::ReadOnly)) prevDst = origDst.readAll();
        if (!QFile::remove(act.newPath)) {
          result.errorMessage =
              QStringLiteral("Failed to replace existing rename target '%1'.").arg(act.newPath);
          rollbackAll();
          return result;
        }
        journal.append(RollbackOp{RollbackOp::Kind::RestoreFile, act.newPath, {}, prevDst, nullptr});
      }
      QDir().mkpath(QFileInfo(act.newPath).absolutePath());
      if (!QFile::rename(act.path, act.newPath)) {
        result.errorMessage =
            QStringLiteral("Failed to rename '%1' to '%2'.").arg(act.path, act.newPath);
        rollbackAll();
        return result;
      }
      journal.append(RollbackOp{RollbackOp::Kind::RenameBack, act.newPath, act.path, {}, nullptr});
      result.renamedFiles.append(act.newPath);
      if (!result.modifiedDiskFiles.contains(act.newPath)) result.modifiedDiskFiles.append(act.newPath);
    } else if (act.type == PlannedAction::Type::DeleteFile) {
      const QFileInfo fi(act.path);
      if (fi.isDir()) {
        if (!QDir(act.path).removeRecursively()) {
          result.errorMessage = QStringLiteral("Failed to delete directory '%1'.").arg(act.path);
          rollbackAll();
          return result;
        }
      } else {
        QByteArray prev;
        QFile orig(act.path);
        if (orig.open(QIODevice::ReadOnly)) prev = orig.readAll();
        if (!QFile::remove(act.path)) {
          result.errorMessage = QStringLiteral("Failed to delete file '%1'.").arg(act.path);
          rollbackAll();
          return result;
        }
        journal.append(RollbackOp{RollbackOp::Kind::RestoreFile, act.path, {}, prev, nullptr});
      }
      result.deletedFiles.append(act.path);
    } else if (act.type == PlannedAction::Type::EditOpenBuffer && act.openEngine != nullptr) {
      editor::BufferEngine* eng = act.openEngine;
      eng->seal_undo_coalescing();
      eng->begin_undo_group();
      std::vector<ResolvedByteEdit> sorted;
      QString unusedErr;
      (void)resolveAndSortByteEdits(*eng, act.openEdits, &sorted, &unusedErr);
      for (const auto& re : sorted) {
        eng->replace_range(re.startByte, re.endByte - re.startByte, re.replacementUtf8);
      }
      eng->end_undo_group();
      eng->seal_undo_coalescing();
      journal.append(RollbackOp{RollbackOp::Kind::UndoBuffer, act.path, {}, {}, eng});
      result.appliedEditCount += act.editCount;
      if (!result.modifiedFiles.contains(act.path)) result.modifiedFiles.append(act.path);
    } else if (act.type == PlannedAction::Type::WriteDiskFile) {
      QByteArray prev;
      const bool existed = QFileInfo::exists(act.path);
      if (existed) {
        QFile orig(act.path);
        if (orig.open(QIODevice::ReadOnly)) prev = orig.readAll();
      }
      QSaveFile sf(act.path);
      if (!sf.open(QIODevice::WriteOnly) ||
          sf.write(act.newDiskBytes) != act.newDiskBytes.size() || !sf.commit()) {
        result.errorMessage =
            QStringLiteral("Failed to write WorkspaceEdit changes to '%1'.").arg(act.path);
        rollbackAll();
        return result;
      }
      journal.append(existed ? RollbackOp{RollbackOp::Kind::RestoreFile, act.path, {}, prev, nullptr}
                             : RollbackOp{RollbackOp::Kind::RemoveFile, act.path, {}, {}, nullptr});
      result.appliedEditCount += act.editCount;
      if (!result.modifiedFiles.contains(act.path)) result.modifiedFiles.append(act.path);
      if (!result.modifiedDiskFiles.contains(act.path)) result.modifiedDiskFiles.append(act.path);
    }
  }

  result.success = true;
  return result;
}

}  // namespace gridlock::core::workspace_edit_detail
