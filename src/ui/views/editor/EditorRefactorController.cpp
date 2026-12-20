/**
 * @file EditorRefactorController.cpp
 * @brief Implementation of dynamic Refactor menu population, preview flow, and undoable apply.
 */

#include "EditorRefactorController.hpp"

#include "SourceCodeView.hpp"
#include "../../dialogs/RefactorPreviewDialog.hpp"
#include "../../editor/EditorViewport.hpp"
#include "../../../core/lsp/ClangdLspClient.hpp"
#include "../../../core/lsp/FortlsLspClient.hpp"
#include "../../../core/lsp/WorkspaceEditApplier.hpp"
#include "../../../core/refactor/languages/BuiltinRefactorProviders.hpp"
#include "../../../core/refactor/languages/LineCommentAction.hpp"

#include <QAction>
#include <QFile>
#include <QFileInfo>
#include <QInputDialog>
#include <QKeySequence>
#include <QMenu>
#include <QObject>
#include <QPointer>

#include <cstdint>

namespace gridlock::ui {

namespace {

using namespace gridlock::core::refactor;

DocumentId documentIdForView(const SourceCodeView* view) {
  if (!view) return {};
  const QString path = view->currentFile();
  const std::uint64_t bufId =
      (view->bufferId() != 0u)
          ? view->bufferId()
          : static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(&view->bufferEngine()));
  return DocumentId::fromBuffer(bufId, path);
}

LanguageContext resolveLanguageContext(const SourceCodeView* view,
                                       const RefactorRegistry& registry) {
  LanguageContext lang;
  if (!view) return lang;
  const QString path = view->currentFile().trimmed();
  if (!path.isEmpty()) {
    const QString ext = QFileInfo(path).suffix().trimmed().toLower();
    if (!ext.isEmpty()) {
      if (const ILanguageRefactorProvider* provider = registry.providerForExtension(ext)) {
        lang.languageId = provider->languageId();
      } else {
        lang.languageId = ext;
      }
      return lang;
    }
  }

  // Untitled buffer with no file path: map the editor's active syntax mode without duplicating
  // language rules inside menus.
  switch (view->languageMode()) {
    case SourceCodeView::LanguageMode::C:
      lang.languageId = QStringLiteral("c");
      break;
    case SourceCodeView::LanguageMode::Cpp:
      lang.languageId = QStringLiteral("cpp");
      break;
    case SourceCodeView::LanguageMode::Fortran:
      lang.languageId = QStringLiteral("fortran");
      break;
    case SourceCodeView::LanguageMode::Assembly:
      lang.languageId = QStringLiteral("asm");
      break;
    default:
      break;
  }
  return lang;
}

void syncLspAdapterForView(LspRefactorAdapter& adapter, const SourceCodeView* view) {
  if (!view) {
    adapter.setBackendAttached(false);
    return;
  }
  const QString path = view->currentFile();
  if (core::FortlsLspClient::isFortranFile(path)) {
    adapter.syncFromFortlsClient(&core::FortlsLspClient::instance());
  } else {
    adapter.syncFromClangdClient(&core::ClangdLspClient::instance());
  }
}

void syncViewportAfterMutation(SourceCodeView* view) {
  if (!view) return;
  if (auto* vp = view->editorViewport()) {
    if (vp->has_independent_selections()) {
      vp->pull_local_selections_from_engine();
    }
    if (vp->viewport()) vp->viewport()->update();
  }
}

RefactorValidator::SnapshotLookup buildSnapshotLookup(SourceCodeView* view) {
  const DocumentId primaryId = documentIdForView(view);
  return [view, primaryId](const DocumentId& requested) -> std::optional<DocumentSnapshot> {
    if (view && requested == primaryId) {
      return DocumentSnapshot::fromPieceTable(primaryId, view->bufferEngine());
    }
    if (!requested.filePath.isEmpty()) {
      if (auto* openEngine = core::WorkspaceEditApplier::registeredOpenBuffer(requested.filePath)) {
        return DocumentSnapshot::fromPieceTable(requested, *openEngine);
      }
      QFile f(requested.filePath);
      if (f.open(QIODevice::ReadOnly)) {
        const QByteArray bytes = f.readAll();
        return DocumentSnapshot::fromUtf8(
            requested, DocumentRevision::fromUtf8Bytes(bytes), bytes);
      }
    }
    return std::nullopt;
  };
}

void reportStatus(SourceCodeView* view, const QString& msg, QString* outStatusMessage) {
  if (outStatusMessage) *outStatusMessage = msg;
  if (view && !msg.isEmpty()) {
    emit view->timepointStatusMessage(msg);
  }
}

void triggerRenameWithPreview(SourceCodeView* view, QWidget* dialogParent) {
  if (!view || view->isReadOnly()) return;
  QWidget* host = dialogParent ? dialogParent : static_cast<QWidget*>(view);
  bool ok = false;
  const QString newName = QInputDialog::getText(
      host, QObject::tr("Rename Symbol"), QObject::tr("New symbol name:"), QLineEdit::Normal,
      view->selectedText().trimmed(), &ok);
  if (!ok || newName.trimmed().isEmpty()) return;

  const QString filePath = view->currentFile();
  const int line0 = view->cursorLineZeroBased();
  const int col0 = view->cursorColumnZeroBased();
  const QHash<QString, QString> updatedFiles =
      core::ClangdLspClient::instance().renameSymbol(
          filePath, view->toPlainText(), line0, col0, newName.trimmed());
  if (updatedFiles.isEmpty()) {
    reportStatus(view, QObject::tr("Rename returned no workspace edits."), nullptr);
    return;
  }

  RefactorPlan plan;
  plan.title = QObject::tr("Rename Symbol to '%1'").arg(newName.trimmed());
  plan.description = QObject::tr("Apply workspace-wide symbol rename across affected files.");
  plan.requiresPreview = true;

  const DocumentId primaryId = documentIdForView(view);
  const QString primaryCanon =
      (!filePath.isEmpty() && QFileInfo::exists(filePath))
          ? QFileInfo(filePath).canonicalFilePath()
          : QFileInfo(filePath).absoluteFilePath();

  for (auto it = updatedFiles.cbegin(); it != updatedFiles.cend(); ++it) {
    const QString targetPath = it.key();
    const QByteArray newBytes = it.value().toUtf8();
    DocumentEdit docEdit;
    const bool isPrimary = (!primaryCanon.isEmpty() && targetPath == primaryCanon);
    if (isPrimary) {
      docEdit.document = primaryId;
      docEdit.expectedRevision = DocumentRevision::fromVersion(view->bufferEngine().revision());
      const std::uint64_t oldLen = static_cast<std::uint64_t>(view->bufferEngine().byte_length());
      docEdit.edits.push_back(TextEdit{ByteRange{ByteOffset{0}, ByteOffset{oldLen}}, newBytes});
    } else if (auto* openEng = core::WorkspaceEditApplier::registeredOpenBuffer(targetPath)) {
      docEdit.document = DocumentId::fromPath(targetPath);
      docEdit.expectedRevision = DocumentRevision::fromVersion(openEng->revision());
      const std::uint64_t oldLen = static_cast<std::uint64_t>(openEng->byte_length());
      docEdit.edits.push_back(TextEdit{ByteRange{ByteOffset{0}, ByteOffset{oldLen}}, newBytes});
    } else {
      QFile f(targetPath);
      if (!f.open(QIODevice::ReadOnly)) continue;
      const QByteArray oldBytes = f.readAll();
      docEdit.document = DocumentId::fromPath(targetPath);
      docEdit.expectedRevision = DocumentRevision::fromUtf8Bytes(oldBytes);
      docEdit.edits.push_back(
          TextEdit{ByteRange{ByteOffset{0}, ByteOffset{static_cast<std::uint64_t>(oldBytes.size())}},
                   newBytes});
    }
    plan.documents.push_back(std::move(docEdit));
  }
  if (plan.documents.empty()) {
    reportStatus(view, QObject::tr("Rename produced no applicable file edits."), nullptr);
    return;
  }
  (void)EditorRefactorController::applyPlanWithOptionalPreview(plan, view, host);
}

}  // namespace

const RefactorRegistry& EditorRefactorController::sharedRegistry() {
  static const RefactorRegistry kRegistry = []() {
    RefactorRegistry reg;
    registerBuiltinRefactorProviders(reg);
    return reg;
  }();
  return kRegistry;
}

RefactorContext EditorRefactorController::buildContext(const SourceCodeView* view) {
  RefactorContext ctx;
  if (!view) return ctx;
  const RefactorRegistry& reg = sharedRegistry();
  const DocumentId docId = documentIdForView(view);
  ctx.language = resolveLanguageContext(view, reg);
  ctx.document = DocumentSnapshot::fromPieceTable(docId, view->bufferEngine(), ctx.language);
  const auto& sels =
      view->editorViewport() ? view->editorViewport()->active_selections() : view->bufferEngine().selections();
  const auto primary = sels.primary();
  ctx.selection = ByteRange{ByteOffset{static_cast<std::uint64_t>(primary.start_byte())},
                            ByteOffset{static_cast<std::uint64_t>(primary.end_byte())}};
  ctx.readOnly = view->isReadOnly();
  return ctx;
}

void EditorRefactorController::populateRefactorMenu(
    QMenu* targetMenu,
    SourceCodeView* view,
    QWidget* dialogParent,
    const LspRefactorAdapter* adapterOverride) {
  if (!targetMenu) return;
  targetMenu->clear();
  targetMenu->setToolTipsVisible(true);

  if (!view) {
    QAction* emptyAct = targetMenu->addAction(QObject::tr("No Active Source Editor"));
    emptyAct->setEnabled(false);
    emptyAct->setToolTip(QObject::tr("Open a source file to inspect available refactorings."));
    return;
  }

  const RefactorService service(sharedRegistry());
  const RefactorContext ctx = buildContext(view);
  const QPointer<SourceCodeView> guardedView(view);
  const QPointer<QWidget> guardedParent(dialogParent ? dialogParent : static_cast<QWidget*>(view));

  // 1. Dynamic provider actions from RefactorService (zero hardcoded language switches).
  const std::vector<ActionStatus> actions = service.listActions(ctx);
  if (!actions.empty()) {
    for (const ActionStatus& status : actions) {
      QAction* act = targetMenu->addAction(status.descriptor.title);
      act->setObjectName(QStringLiteral("refactorAction_") + status.descriptor.id);
      if (status.descriptor.id == LineCommentAction::kActionId) {
        act->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Slash));
      }
      act->setEnabled(status.availability.isAvailable());
      if (!status.availability.reason.isEmpty()) {
        act->setToolTip(status.availability.reason);
      }
      const QString actionId = status.descriptor.id;
      QObject::connect(act, &QAction::triggered, targetMenu, [guardedView, guardedParent, actionId]() {
        if (!guardedView) return;
        (void)EditorRefactorController::executeServiceAction(
            guardedView, actionId, NoArgs{}, guardedParent);
      });
    }
  } else {
    const Availability commentAvail = service.checkAvailability(ctx, LineCommentAction::kActionId);
    QAction* act = targetMenu->addAction(QObject::tr("Toggle Line Comment"));
    act->setObjectName(QStringLiteral("refactorAction_toggle_line_comment"));
    act->setEnabled(false);
    act->setToolTip(commentAvail.reason.isEmpty()
                        ? QObject::tr("No refactoring provider registered for this language.")
                        : commentAvail.reason);
  }

  // 2. Capability-gated LSP actions evaluated via LspRefactorAdapter.
  targetMenu->addSeparator();
  LspRefactorAdapter localAdapter;
  const LspRefactorAdapter* adapter = adapterOverride;
  if (!adapter) {
    syncLspAdapterForView(localAdapter, view);
    adapter = &localAdapter;
  }

  const Availability renameAvail = adapter->checkAvailability(LspRefactorOperation::Rename, ctx);
  QAction* renameAct = targetMenu->addAction(QObject::tr("Rename Symbol..."));
  renameAct->setObjectName(QStringLiteral("refactorAction_lsp_rename"));
  renameAct->setShortcut(QKeySequence(Qt::Key_F2));
  renameAct->setEnabled(renameAvail.isAvailable());
  if (!renameAvail.reason.isEmpty()) renameAct->setToolTip(renameAvail.reason);
  QObject::connect(renameAct, &QAction::triggered, targetMenu, [guardedView, guardedParent]() {
    if (!guardedView) return;
    triggerRenameWithPreview(guardedView, guardedParent);
  });

  const Availability fmtAvail =
      adapter->checkAvailability(LspRefactorOperation::RangeFormatting, ctx);
  QAction* fmtAct = targetMenu->addAction(QObject::tr("Format Selection"));
  fmtAct->setObjectName(QStringLiteral("refactorAction_lsp_format_selection"));
  fmtAct->setEnabled(fmtAvail.isAvailable());
  if (!fmtAvail.reason.isEmpty()) fmtAct->setToolTip(fmtAvail.reason);
  QObject::connect(fmtAct, &QAction::triggered, targetMenu, [guardedView]() {
    if (guardedView) guardedView->formatSelection();
  });
}

QMenu* EditorRefactorController::attachEditMenuRefactorSubmenu(
    QMenu* editMenu,
    std::function<SourceCodeView*()> activeViewProvider,
    QWidget* dialogParent) {
  if (!editMenu) return nullptr;
  QMenu* refactorSub = editMenu->addMenu(QObject::tr("&Refactor / Code Manipulation"));
  refactorSub->setObjectName(QStringLiteral("menuEditRefactor"));
  refactorSub->setToolTipsVisible(true);
  const QPointer<QWidget> guardedParent(dialogParent);
  QObject::connect(refactorSub, &QMenu::aboutToShow, refactorSub,
                   [refactorSub, provider = std::move(activeViewProvider), guardedParent]() {
                     SourceCodeView* sv = provider ? provider() : nullptr;
                     EditorRefactorController::populateRefactorMenu(refactorSub, sv, guardedParent);
                   });
  return refactorSub;
}

bool EditorRefactorController::executeServiceAction(SourceCodeView* view,
                                                    QStringView actionId,
                                                    const ActionArguments& args,
                                                    QWidget* dialogParent,
                                                    QString* outStatusMessage) {
  if (!view) return false;
  const RefactorService service(sharedRegistry());
  const RefactorContext ctx = buildContext(view);
  const PlanResult planned = service.planAction(ctx, actionId, args);
  if (!planned.has_value()) {
    reportStatus(view, planned.error().message, outStatusMessage);
    return false;
  }
  return applyPlanWithOptionalPreview(*planned, view, dialogParent, outStatusMessage);
}

bool EditorRefactorController::toggleLineComment(SourceCodeView* view, QString* outStatusMessage) {
  return executeServiceAction(view, LineCommentAction::kActionId, ToggleCommentArgs{}, view,
                              outStatusMessage);
}

bool EditorRefactorController::applyPlanWithOptionalPreview(const RefactorPlan& plan,
                                                            SourceCodeView* view,
                                                            QWidget* dialogParent,
                                                            QString* outStatusMessage) {
  if (!view) return false;
  const bool needsPreview =
      plan.requiresPreview || plan.documents.size() > 1 || !plan.diagnostics.empty();
  if (needsPreview) {
    QWidget* host = dialogParent ? dialogParent : static_cast<QWidget*>(view);
    RefactorPreviewDialog preview(plan, buildSnapshotLookup(view), host);
    if (preview.exec() != QDialog::Accepted) {
      reportStatus(view, QObject::tr("Refactoring cancelled."), outStatusMessage);
      return false;
    }
  }

  const DocumentId primaryId = documentIdForView(view);
  const auto lookup = [view, primaryId](
                          const DocumentId& requested) -> std::optional<TransactionBufferTarget> {
    if (requested == primaryId) {
      return TransactionBufferTarget{&view->bufferEngine(), primaryId};
    }
    return std::nullopt;
  };
  const auto applied = WorkspaceEditTransaction::apply(plan, lookup);
  if (!applied.has_value()) {
    reportStatus(view, applied.error().message, outStatusMessage);
    return false;
  }

  syncViewportAfterMutation(view);
  reportStatus(
      view,
      QObject::tr("Applied '%1' (%2 edit(s) across %3 file(s)).")
          .arg(plan.title.isEmpty() ? QObject::tr("Refactoring") : plan.title)
          .arg(applied->appliedEditCount)
          .arg(applied->modifiedDocuments.size()),
      outStatusMessage);
  return true;
}

}  // namespace gridlock::ui
