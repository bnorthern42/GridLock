/**
 * @file WorkspaceEditApplier.cpp
 * @brief Implementation of `textDocument/codeAction` protocol helpers and transactional `WorkspaceEditApplier`.
 */

#include "WorkspaceEditApplier.hpp"
#include "../utils/ErrorLog.hpp"

#include "ClangdLspClient.hpp"
#include "FortlsLspClient.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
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

WorkspaceEditApplier::ApplyResult WorkspaceEditApplier::apply(const LspWorkspaceEdit& workspaceEdit,
                                                              const BufferResolverFn& resolver) {
  ApplyResult result;
  if (workspaceEdit.isEmpty()) {
    result.success = true;
    return result;
  }

  // Coalesce multiple TextDocumentEdit blocks targeting the same canonical file path in sequence,
  // while checking version guards before mutating anything.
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

  // Pre-validate every open buffer batch and compute updated disk payloads in temporary BufferEngines
  // before committing a single mutation to open buffers or disk.
  struct DiskCommitPayload {
    QString filePath;
    QByteArray updatedBytes;
    int editCount = 0;
  };
  QVector<DiskCommitPayload> stagedDiskCommits;

  for (const StagedDocumentPlan& plan : plans) {
    if (plan.isOpenBuffer) {
      // Simulate on a scratch BufferEngine if there are multiple sequential batches, or validate directly.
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

  // Phase 1: Commit open BufferEngine transactions inside single compound undo groups.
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

  // Phase 2: Commit unopened disk files atomically via QSaveFile; roll back on error.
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
      for (editor::BufferEngine* eng : committedOpenEngines) {
        (void)eng->undo();
      }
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
               });
}

}  // namespace gridlock::core
