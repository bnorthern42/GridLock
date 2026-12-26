/**
 * @file WorkspaceEditApplier.cpp
 * @brief Implementation of `textDocument/codeAction` protocol helpers and transactional `WorkspaceEditApplier`.
 */

#include "WorkspaceEditApplier.hpp"
#include "../utils/ErrorLog.hpp"

#include "ClangdLspClient.hpp"
#include "FortlsLspClient.hpp"
#include "PolyglotLspClient.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace gridlock::core {

namespace {

struct ResolvedByteEdit {
  size_t startByte = 0;
  size_t endByte = 0;
  size_t originalIndex = 0;
  std::string replacementUtf8;
};

[[nodiscard]] bool resolveAndSortByteEdits(const editor::BufferEngine& engine,
                                           const QVector<LspTextEdit>& edits,
                                           std::vector<ResolvedByteEdit>* outSorted,
                                           QString* outError) {
  outSorted->clear();
  outSorted->reserve(static_cast<size_t>(edits.size()));
  for (qsizetype i = 0; i < edits.size(); ++i) {
    const LspTextEdit& te = edits.at(i);
    size_t s = WorkspaceEditApplier::lspPositionToByteOffset(engine, te.range.start);
    size_t e = WorkspaceEditApplier::lspPositionToByteOffset(engine, te.range.end);
    if (e < s) std::swap(s, e);
    outSorted->push_back(ResolvedByteEdit{
        .startByte = s,
        .endByte = e,
        .originalIndex = static_cast<size_t>(i),
        .replacementUtf8 = te.newText.toStdString(),
    });
  }

  std::stable_sort(outSorted->begin(), outSorted->end(),
                   [](const ResolvedByteEdit& a, const ResolvedByteEdit& b) {
                     if (a.startByte != b.startByte) return a.startByte < b.startByte;
                     if (a.endByte != b.endByte) return a.endByte < b.endByte;
                     return a.originalIndex < b.originalIndex;
                   });
  for (size_t i = 1; i < outSorted->size(); ++i) {
    if ((*outSorted)[i].startByte < (*outSorted)[i - 1].endByte) {
      if (outError) {
        *outError = QStringLiteral("WorkspaceEdit contains overlapping TextEdit ranges.");
      }
      return false;
    }
  }

  std::reverse(outSorted->begin(), outSorted->end());
  return true;
}

}  // namespace

size_t WorkspaceEditApplier::lspPositionToByteOffset(const editor::BufferEngine& engine,
                                                      LspPosition pos) {
  if (engine.line_count() == 0) return 0;
  if (pos.line < 0) return 0;
  const size_t zeroLine = static_cast<size_t>(pos.line);
  if (zeroLine >= engine.line_count()) {
    return engine.byte_length();
  }
  const editor::LineRange lr = engine.line_range(zeroLine);
  if (pos.character <= 0) return lr.start_byte;
  const std::string lineUtf8 = engine.line_text(zeroLine);
  const QString lineUtf16 =
      QString::fromUtf8(lineUtf8.data(), static_cast<qsizetype>(lineUtf8.size()));
  qsizetype clampedChar =
      std::clamp<qsizetype>(pos.character, 0, lineUtf16.size());
  if (clampedChar > 0 && clampedChar < lineUtf16.size() &&
      lineUtf16.at(clampedChar - 1).isHighSurrogate() &&
      lineUtf16.at(clampedChar).isLowSurrogate()) {
    --clampedChar;
  }
  const QByteArray prefixUtf8 = lineUtf16.left(clampedChar).toUtf8();
  return lr.start_byte + static_cast<size_t>(prefixUtf8.size());
}

LspPosition WorkspaceEditApplier::byteOffsetToLspPosition(const editor::BufferEngine& engine,
                                                          size_t byteOffset) {
  if (engine.line_count() == 0) return LspPosition{0, 0};
  const size_t clampedOffset = (std::min)(byteOffset, engine.byte_length());
  const auto pt = engine.offset_to_point(clampedOffset);
  const size_t lineIdx = (std::min)(pt.line, engine.line_count() - 1);
  const editor::LineRange lr = engine.line_range(lineIdx);
  const std::string lineUtf8 = engine.line_text(lineIdx);
  const size_t relBytes =
      (clampedOffset >= lr.start_byte) ? (std::min)(clampedOffset - lr.start_byte, lineUtf8.size()) : 0u;
  const QString prefixUtf16 =
      QString::fromUtf8(lineUtf8.data(), static_cast<qsizetype>(relBytes));
  return LspPosition{static_cast<int>(lineIdx), static_cast<int>(prefixUtf16.size())};
}

namespace {

[[nodiscard]] QString resolveCanonicalOrProjectedPath(const QString& rawInput, bool* outSymlinkEscaped = nullptr) {
  if (outSymlinkEscaped) *outSymlinkEscaped = false;
  const QString trimmed = rawInput.trimmed();
  if (trimmed.isEmpty()) return {};
  const QFileInfo rawInfo(trimmed);
  const QString absClean = QDir::cleanPath(rawInfo.absoluteFilePath());
  if (absClean.isEmpty()) return {};

  // Walk upward from the target until we find an existing filesystem node, collecting tail segments.
  QString probe = absClean;
  QStringList missingTail;
  for (int guard = 0; guard < 128; ++guard) {
    const QFileInfo probeInfo(probe);
    if (probeInfo.exists() || probeInfo.isSymLink()) {
      QString canon = probeInfo.canonicalFilePath();
      if (canon.isEmpty() && probeInfo.isSymLink()) {
        // Broken symlink: follow its link target relative to parent directory.
        const QString linkTarget = probeInfo.symLinkTarget();
        if (!linkTarget.isEmpty()) {
          canon = QDir::cleanPath(QFileInfo(linkTarget).absoluteFilePath());
        }
      }
      if (canon.isEmpty()) canon = QDir::cleanPath(probeInfo.absoluteFilePath());
      if (missingTail.isEmpty()) return canon;
      std::reverse(missingTail.begin(), missingTail.end());
      return QDir::cleanPath(canon + QLatin1Char('/') + missingTail.join(QLatin1Char('/')));
    }
    const QString parent = QFileInfo(probe).path();
    const QString leaf = QFileInfo(probe).fileName();
    if (parent.isEmpty() || parent == probe || leaf.isEmpty()) break;
    missingTail.append(leaf);
    probe = parent;
  }
  return absClean;
}

[[nodiscard]] bool isWithinCanonicalRoot(const QString& candidatePath, const QString& canonRoot) {
  if (candidatePath.isEmpty() || canonRoot.isEmpty()) return false;
  if (candidatePath == canonRoot) return true;
  const QString prefix = canonRoot.endsWith(QLatin1Char('/'))
                             ? canonRoot
                             : (canonRoot + QLatin1Char('/'));
  return candidatePath.startsWith(prefix);
}

[[nodiscard]] bool validateConfinement(const QString& rawPath,
                                       const QString& normPath,
                                       const WorkspaceEditApplier::ApplyOptions& options,
                                       QString* outError) {
  if (options.workspaceRoot.trimmed().isEmpty() || options.allowOutsideWorkspace) return true;
  const QString probe = !rawPath.trimmed().isEmpty() ? rawPath : normPath;
  if (!WorkspaceEditApplier::isPathConfinedToWorkspace(probe, options.workspaceRoot, outError)) {
    return false;
  }
  if (!normPath.trimmed().isEmpty() && normPath != probe) {
    if (!WorkspaceEditApplier::isPathConfinedToWorkspace(normPath, options.workspaceRoot, outError)) {
      return false;
    }
  }
  return true;
}

}  // namespace

bool WorkspaceEditApplier::isPathConfinedToWorkspace(const QString& targetPath,
                                                     const QString& workspaceRoot,
                                                     QString* outReason) {
  const QString cleanRootInput = workspaceRoot.trimmed();
  if (cleanRootInput.isEmpty()) return true;
  const QString cleanTargetInput = targetPath.trimmed();
  if (cleanTargetInput.isEmpty()) {
    if (outReason) *outReason = QStringLiteral("WorkspaceEdit target path is empty.");
    return false;
  }

  const QFileInfo rootInfo(cleanRootInput);
  const QString canonRoot =
      !rootInfo.canonicalFilePath().isEmpty()
          ? rootInfo.canonicalFilePath()
          : QDir::cleanPath(rootInfo.absoluteFilePath());

  // 1. Check cleaned lexical path against root to catch `..` traversal early.
  const QString lexicalAbs =
      QDir::isAbsolutePath(cleanTargetInput)
          ? QDir::cleanPath(cleanTargetInput)
          : QDir::cleanPath(canonRoot + QLatin1Char('/') + cleanTargetInput);
  const QString canonResolved = resolveCanonicalOrProjectedPath(lexicalAbs);

  // 2. Also verify every existing intermediate prefix along `lexicalAbs` does not symlink outside `canonRoot`.
  QString curCheck = lexicalAbs;
  for (int guard = 0; guard < 128; ++guard) {
    const QFileInfo fi(curCheck);
    if (fi.isSymLink()) {
      const QString resolvedLink = resolveCanonicalOrProjectedPath(curCheck);
      if (!isWithinCanonicalRoot(resolvedLink, canonRoot)) {
        if (outReason) {
          *outReason = QStringLiteral(
              "WorkspaceEdit rejected symlink escape '%1' pointing outside workspace root '%2'.")
              .arg(cleanTargetInput, canonRoot);
        }
        return false;
      }
    }
    const QString parent = fi.path();
    if (parent.isEmpty() || parent == curCheck) break;
    curCheck = parent;
  }

  if (!isWithinCanonicalRoot(canonResolved, canonRoot)) {
    if (outReason) {
      *outReason = QStringLiteral(
          "WorkspaceEdit rejected path '%1' outside workspace root '%2'.")
          .arg(cleanTargetInput, canonRoot);
    }
    return false;
  }
  return true;
}

WorkspaceEditApplier::ApplyResult WorkspaceEditApplier::apply(const LspWorkspaceEdit& workspaceEdit,
                                                              const BufferResolverFn& resolver) {
  return apply(workspaceEdit, resolver, ApplyOptions{});
}

WorkspaceEditApplier::ApplyResult WorkspaceEditApplier::apply(const LspWorkspaceEdit& workspaceEdit,
                                                              const BufferResolverFn& resolver,
                                                              const ApplyOptions& options) {
  ApplyResult result;
  if (workspaceEdit.isEmpty()) {
    result.success = true;
    return result;
  }

  // Fast path for pure text-edit WorkspaceEdits without resource operations (preserves exact
  // multi-batch coalescing and AnchorStore single-undo-group semantics while adding path confinement).
  if (!workspaceEdit.hasResourceOperations()) {
    struct StagedDocumentPlan {
      QString filePath;
      editor::BufferEngine* openEngine = nullptr;
      QVector<QVector<LspTextEdit>> editBatches;
      QByteArray originalDiskBytes;
      bool isOpenBuffer = false;
    };

    QVector<StagedDocumentPlan> plans;
    QHash<QString, int> planIndexByPath;

    for (const LspTextDocumentEdit& docEdit : workspaceEdit.documentEdits) {
      const QString path = docEdit.filePath.isEmpty()
                               ? lsp_code_action::normalizeUriOrPath(docEdit.uri)
                               : lsp_code_action::normalizeUriOrPath(docEdit.filePath);
      if (path.isEmpty()) {
        result.errorMessage = QStringLiteral("WorkspaceEdit contains an invalid or empty target URI.");
        glLogError("lsp", result.errorMessage, docEdit.uri);
        return result;
      }
      if (!validateConfinement(docEdit.rawFilePath, path, options, &result.errorMessage)) {
        glLogWarn("lsp", result.errorMessage, docEdit.uri);
        return result;
      }

      OpenBufferTarget openTarget{};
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

      int planIdx = planIndexByPath.value(path, -1);
      if (planIdx < 0) {
        StagedDocumentPlan plan;
        plan.filePath = path;
        plan.openEngine = openTarget.engine;
        plan.isOpenBuffer = (openTarget.engine != nullptr);
        if (!plan.isOpenBuffer) {
          QFile f(path);
          if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
            result.errorMessage =
                QStringLiteral("Target workspace file '%1' could not be opened for reading.")
                    .arg(path);
            glLogError("lsp", result.errorMessage, docEdit.uri);
            return result;
          }
          plan.originalDiskBytes = f.readAll();
        }
        planIdx = static_cast<int>(plans.size());
        planIndexByPath.insert(path, planIdx);
        plans.append(std::move(plan));
      }
      plans[planIdx].editBatches.append(docEdit.edits);
    }

    struct DiskCommitPayload {
      QString filePath;
      QByteArray updatedBytes;
      int editCount = 0;
    };
    QVector<DiskCommitPayload> stagedDiskCommits;

    for (const StagedDocumentPlan& plan : plans) {
      if (plan.isOpenBuffer) {
        editor::BufferEngine scratch(plan.openEngine->text());
        for (const QVector<LspTextEdit>& batch : plan.editBatches) {
          std::vector<ResolvedByteEdit> sorted;
          if (!resolveAndSortByteEdits(scratch, batch, &sorted, &result.errorMessage)) {
            glLogError("lsp", result.errorMessage, plan.filePath);
            return result;
          }
          for (const auto& re : sorted) {
            scratch.replace_range(re.startByte, re.endByte - re.startByte, re.replacementUtf8);
          }
        }
      } else {
        editor::BufferEngine diskScratch(
            std::string_view(plan.originalDiskBytes.constData(),
                             static_cast<size_t>(plan.originalDiskBytes.size())));
        int fileEditCount = 0;
        for (const QVector<LspTextEdit>& batch : plan.editBatches) {
          std::vector<ResolvedByteEdit> sorted;
          if (!resolveAndSortByteEdits(diskScratch, batch, &sorted, &result.errorMessage)) {
            glLogError("lsp", result.errorMessage, plan.filePath);
            return result;
          }
          for (const auto& re : sorted) {
            diskScratch.replace_range(re.startByte, re.endByte - re.startByte, re.replacementUtf8);
            ++fileEditCount;
          }
        }
        const std::string updatedUtf8 = diskScratch.text();
        stagedDiskCommits.append(DiskCommitPayload{
            .filePath = plan.filePath,
            .updatedBytes =
                QByteArray(updatedUtf8.data(), static_cast<qsizetype>(updatedUtf8.size())),
            .editCount = fileEditCount,
        });
      }
    }

    QVector<editor::BufferEngine*> committedOpenEngines;
    for (const StagedDocumentPlan& plan : plans) {
      if (!plan.isOpenBuffer || plan.openEngine == nullptr) continue;
      editor::BufferEngine* eng = plan.openEngine;
      eng->seal_undo_coalescing();
      eng->begin_undo_group();
      int bufEdits = 0;
      for (const QVector<LspTextEdit>& batch : plan.editBatches) {
        std::vector<ResolvedByteEdit> sorted;
        QString unusedErr;
        (void)resolveAndSortByteEdits(*eng, batch, &sorted, &unusedErr);
        for (const auto& re : sorted) {
          eng->replace_range(re.startByte, re.endByte - re.startByte, re.replacementUtf8);
          ++bufEdits;
        }
      }
      eng->end_undo_group();
      eng->seal_undo_coalescing();
      if (bufEdits > 0) {
        committedOpenEngines.append(eng);
        result.appliedEditCount += bufEdits;
        result.modifiedFiles.append(plan.filePath);
      }
    }

    QVector<std::pair<QString, QByteArray>> committedDiskBackups;
    for (const DiskCommitPayload& dc : stagedDiskCommits) {
      QByteArray backup;
      {
        QFile orig(dc.filePath);
        if (orig.open(QIODevice::ReadOnly)) backup = orig.readAll();
      }
      QSaveFile saveFile(dc.filePath);
      if (!saveFile.open(QIODevice::WriteOnly) ||
          saveFile.write(dc.updatedBytes) != dc.updatedBytes.size() || !saveFile.commit()) {
        result.errorMessage =
            QStringLiteral("Failed to write WorkspaceEdit changes to '%1'.").arg(dc.filePath);
        glLogError("lsp", result.errorMessage, saveFile.errorString());
        for (const auto& [prevPath, prevBytes] : committedDiskBackups) {
          QSaveFile rollbackFile(prevPath);
          if (rollbackFile.open(QIODevice::WriteOnly)) {
            rollbackFile.write(prevBytes);
            rollbackFile.commit();
          }
        }
        for (editor::BufferEngine* eng : committedOpenEngines) (void)eng->undo();
        result.modifiedFiles.clear();
        result.modifiedDiskFiles.clear();
        result.appliedEditCount = 0;
        return result;
      }
      committedDiskBackups.append({dc.filePath, std::move(backup)});
      result.appliedEditCount += dc.editCount;
      result.modifiedFiles.append(dc.filePath);
      result.modifiedDiskFiles.append(dc.filePath);
    }

    result.success = true;
    return result;
  }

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
    OpenBufferTarget openTarget{};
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

    OpenBufferTarget openTarget{};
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

namespace {

struct RegisteredBufferEntry {
  QString normalizedPath;
  editor::BufferEngine* engine = nullptr;
  WorkspaceEditApplier::VersionProviderFn versionProvider;
};

std::mutex& registeredBuffersMutex() {
  static std::mutex s_mutex;
  return s_mutex;
}

QVector<RegisteredBufferEntry>& registeredBuffersList() {
  static QVector<RegisteredBufferEntry> s_entries;
  return s_entries;
}

[[nodiscard]] std::optional<int> defaultOpenDocumentVersion(const QString& normPath) {
  if (normPath.isEmpty()) return std::nullopt;
  if (PolyglotLspClient::isSupportedFile(normPath)) {
    const int ver = PolyglotLspClient::instance().documentVersion(normPath);
    return (ver > 0) ? std::optional<int>(ver) : std::nullopt;
  }
  if (FortlsLspClient::isFortranFile(normPath)) {
    const int ver = FortlsLspClient::instance().documentVersion(normPath);
    return (ver > 0) ? std::optional<int>(ver) : std::nullopt;
  }
  const int ver = ClangdLspClient::instance().documentVersion(normPath);
  return (ver > 0) ? std::optional<int>(ver) : std::nullopt;
}

}  // namespace

void WorkspaceEditApplier::registerOpenBuffer(const QString& filePath,
                                              editor::BufferEngine* engine,
                                              VersionProviderFn versionProvider) {
  if (engine == nullptr) return;
  const QString norm = lsp_code_action::normalizeUriOrPath(filePath);
  std::lock_guard<std::mutex> lock(registeredBuffersMutex());
  auto& list = registeredBuffersList();
  list.erase(std::remove_if(list.begin(), list.end(),
                            [engine](const RegisteredBufferEntry& e) { return e.engine == engine; }),
             list.end());
  if (!norm.isEmpty()) {
    list.append(RegisteredBufferEntry{norm, engine, std::move(versionProvider)});
  }
}

void WorkspaceEditApplier::unregisterOpenBuffer(const editor::BufferEngine* engine) {
  if (engine == nullptr) return;
  std::lock_guard<std::mutex> lock(registeredBuffersMutex());
  auto& list = registeredBuffersList();
  list.erase(std::remove_if(list.begin(), list.end(),
                            [engine](const RegisteredBufferEntry& e) { return e.engine == engine; }),
             list.end());
}

editor::BufferEngine* WorkspaceEditApplier::registeredOpenBuffer(const QString& filePath) {
  const QString norm = lsp_code_action::normalizeUriOrPath(filePath);
  if (norm.isEmpty()) return nullptr;
  std::lock_guard<std::mutex> lock(registeredBuffersMutex());
  const auto& list = registeredBuffersList();
  for (int i = list.size() - 1; i >= 0; --i) {
    if (list.at(i).engine == nullptr) continue;
    if (list.at(i).normalizedPath == norm ||
        lsp_code_action::normalizeUriOrPath(list.at(i).normalizedPath) == norm) {
      return list.at(i).engine;
    }
  }
  return nullptr;
}

WorkspaceEditApplier::ApplyResult WorkspaceEditApplier::applyWithRegisteredBuffers(
    const LspWorkspaceEdit& workspaceEdit,
    const BufferResolverFn& extraResolver) {
  return applyWithRegisteredBuffers(workspaceEdit, extraResolver, ApplyOptions{});
}

WorkspaceEditApplier::ApplyResult WorkspaceEditApplier::applyWithRegisteredBuffers(
    const LspWorkspaceEdit& workspaceEdit,
    const BufferResolverFn& extraResolver,
    const ApplyOptions& options) {
  return apply(workspaceEdit,
               [&extraResolver](const QString& normPath) -> OpenBufferTarget {
                 if (extraResolver) {
                   const OpenBufferTarget t = extraResolver(normPath);
                   if (t.engine != nullptr) return t;
                 }
                 editor::BufferEngine* matchedEngine = nullptr;
                 VersionProviderFn verFn;
                 QStringList registeredKeys;
                 {
                   std::lock_guard<std::mutex> lock(registeredBuffersMutex());
                   const auto& list = registeredBuffersList();
                   registeredKeys.reserve(list.size());
                   for (const auto& entry : list) {
                     if (entry.engine != nullptr) registeredKeys.append(entry.normalizedPath);
                   }
                   for (int i = list.size() - 1; i >= 0; --i) {
                     if (list.at(i).engine == nullptr) continue;
                     if (list.at(i).normalizedPath == normPath ||
                         lsp_code_action::normalizeUriOrPath(list.at(i).normalizedPath) ==
                             normPath) {
                       matchedEngine = list.at(i).engine;
                       verFn = list.at(i).versionProvider;
                       break;
                     }
                   }
                 }
                 if (matchedEngine != nullptr) {
                   return OpenBufferTarget{
                       .engine = matchedEngine,
                       .documentVersion = verFn ? verFn() : defaultOpenDocumentVersion(normPath),
                   };
                 }
                 glLogWarn("lsp",
                           QStringLiteral("No registered open BufferEngine matched WorkspaceEdit target; falling back to disk"),
                           QStringLiteral("requested=%1 registered=[%2]")
                               .arg(normPath, registeredKeys.join(QStringLiteral(", "))));
                 return {nullptr, std::nullopt};
               },
               options);
}

}  // namespace gridlock::core
