/**
 * @file EditorRefactorController.cpp
 * @brief Dynamic Refactor/Generate menu wiring, Command Palette registration, LSP rename,
 *        service actions, preview flow, and atomic undoable apply for `EditorRefactorController`.
 */

#include "EditorRefactorController.hpp"

#include "SourceCodeView.hpp"
#include "../../dialogs/RefactorPreviewDialog.hpp"
#include "../../dialogs/preferences/PreferencesRefactorPage.hpp"
#include "../../editor/EditorViewport.hpp"
#include "../../../core/lsp/ClangdLspClient.hpp"
#include "../../../core/lsp/FortlsLspClient.hpp"
#include "../../../core/lsp/PolyglotLspClient.hpp"
#include "../../../core/lsp/WorkspaceEditApplier.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/refactor/ExtractRefactorEngine.hpp"
#include "../../../core/refactor/ast/PatchSet.hpp"
#include "../../../core/refactor/languages/BuiltinRefactorProviders.hpp"
#include "../../../core/refactor/languages/LineCommentAction.hpp"

#include <QAction>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QInputDialog>
#include <QKeySequence>
#include <QMenu>
#include <QObject>
#include <QPointer>

#include <cstdint>

namespace gridlock::ui {

namespace editor_refactor_detail {
bool isCppLanguage(const core::refactor::LanguageContext& lang) {
  return lang.languageId == QLatin1String("cpp");
}

bool isCOrCppLanguage(const core::refactor::LanguageContext& lang) {
  return lang.languageId == QLatin1String("cpp") || lang.languageId == QLatin1String("c");
}

bool isHeaderExtension(const QString& extLower) {
  return extLower == QLatin1String("hpp") || extLower == QLatin1String("h") ||
         extLower == QLatin1String("hh") || extLower == QLatin1String("hxx");
}

bool isSourceExtension(const QString& extLower) {
  return extLower == QLatin1String("cpp") || extLower == QLatin1String("cc") ||
         extLower == QLatin1String("cxx") || extLower == QLatin1String("c");
}

void reportStatus(SourceCodeView* view, const QString& msg, QString* outStatusMessage) {
  if (outStatusMessage) *outStatusMessage = msg;
  if (view && !msg.isEmpty()) {
    emit view->timepointStatusMessage(msg);
  }
}

core::refactor::Availability checkExtractAvailability(const core::refactor::RefactorContext& ctx);
core::refactor::Availability checkConstructorAvailability(const core::refactor::RefactorContext& ctx);
core::refactor::Availability checkSpecialMembersAvailability(
    const core::refactor::RefactorContext& ctx);
core::refactor::Availability checkComparisonAvailability(const core::refactor::RefactorContext& ctx);
core::refactor::Availability checkHeaderSourceMoveAvailability(
    const core::refactor::RefactorContext& ctx,
    const QString& currentFile,
    QString* outLabel);
void resolveAssemblyDialectAndTriple(const SourceCodeView* view,
                                     const QString& path,
                                     const QString& rawSuffix,
                                     core::refactor::LanguageContext& lang);
}  // namespace editor_refactor_detail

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
    const QString rawSuffix = QFileInfo(path).suffix().trimmed();
    const QString ext = rawSuffix.toLower();
    if (!ext.isEmpty()) {
      if (const ILanguageRefactorProvider* provider = registry.providerForExtension(ext)) {
        lang.languageId = provider->languageId();
      } else {
        lang.languageId = ext;
      }
      if (lang.languageId == QLatin1String("cpp")) {
        lang.standard = QStringLiteral("c++23");
      } else if (lang.languageId == QLatin1String("asm")) {
        editor_refactor_detail::resolveAssemblyDialectAndTriple(view, path, rawSuffix, lang);
      }
      return lang;
    }
  }

  switch (view->languageMode()) {
    case SourceCodeView::LanguageMode::C:
      lang.languageId = QStringLiteral("c");
      break;
    case SourceCodeView::LanguageMode::Cpp:
      lang.languageId = QStringLiteral("cpp");
      lang.standard = QStringLiteral("c++23");
      break;
    case SourceCodeView::LanguageMode::Fortran:
      lang.languageId = QStringLiteral("fortran");
      break;
    case SourceCodeView::LanguageMode::Assembly:
      lang.languageId = QStringLiteral("asm");
      editor_refactor_detail::resolveAssemblyDialectAndTriple(view, path, QString(), lang);
      break;
    case SourceCodeView::LanguageMode::Nasm:
      lang.languageId = QStringLiteral("asm");
      lang.dialect = QStringLiteral("nasm");
      break;
    case SourceCodeView::LanguageMode::Odin:
      lang.languageId = QStringLiteral("odin");
      break;
    case SourceCodeView::LanguageMode::Rust:
      lang.languageId = QStringLiteral("rust");
      break;
    case SourceCodeView::LanguageMode::Zig:
      lang.languageId = QStringLiteral("zig");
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
  if (core::PolyglotLspClient::isSupportedFile(path)) {
    adapter.syncFromPolyglotClient(&core::PolyglotLspClient::instance(), path);
  } else if (core::FortlsLspClient::isFortranFile(path)) {
    adapter.syncFromFortlsClient(&core::FortlsLspClient::instance());
  } else if (core::ClangdLspClient::isSupportedFile(path)) {
    adapter.syncFromClangdClient(&core::ClangdLspClient::instance());
  } else {
    adapter.setBackendAttached(false);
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

void triggerRenameWithPreview(SourceCodeView* view, QWidget* dialogParent) {
  if (!view || view->isReadOnly()) return;
  QWidget* host = dialogParent ? dialogParent : static_cast<QWidget*>(view);
  const QString filePath = view->currentFile();
  const int line0 = view->cursorLineZeroBased();
  const int col0 = view->cursorColumnZeroBased();
  const QString srcText = view->toPlainText();

  QString initialName = view->selectedText().trimmed();
  const bool isPolyglot = core::PolyglotLspClient::isSupportedFile(filePath);
  if (isPolyglot) {
    const auto prep = core::PolyglotLspClient::instance().prepareRenameSync(filePath, srcText, line0, col0);
    if (!prep.canRename) {
      editor_refactor_detail::reportStatus(
          view,
          prep.errorMessage.isEmpty()
              ? QObject::tr("Symbol at cursor cannot be renamed.")
              : QObject::tr("Cannot rename symbol: %1").arg(prep.errorMessage),
          nullptr);
      return;
    }
    if (!prep.placeholder.trimmed().isEmpty()) {
      initialName = prep.placeholder.trimmed();
    }
  }

  bool ok = false;
  const QString newName = QInputDialog::getText(
      host, QObject::tr("Rename Symbol"), QObject::tr("New symbol name:"), QLineEdit::Normal,
      initialName, &ok);
  if (!ok || newName.trimmed().isEmpty()) return;

  if (isPolyglot) {
    QString renameErr;
    const core::LspWorkspaceEdit wsEdit = core::PolyglotLspClient::instance().renameSymbolSync(
        filePath, srcText, line0, col0, newName.trimmed(), 5000, &renameErr);
    if (!renameErr.isEmpty() || wsEdit.isEmpty()) {
      editor_refactor_detail::reportStatus(
          view,
          renameErr.isEmpty() ? QObject::tr("Rename returned no workspace edits.") : renameErr,
          nullptr);
      return;
    }
    const auto planRes = LspRefactorAdapter::translateWorkspaceEdit(
        wsEdit.toJson(), LspPositionEncoding::Utf16, buildSnapshotLookup(view),
        QObject::tr("Rename Symbol to '%1'").arg(newName.trimmed()),
        QObject::tr("Apply workspace-wide symbol rename across affected files."));
    if (planRes.has_value()) {
      RefactorPreviewDialog preview(*planRes, buildSnapshotLookup(view), host);
      if (preview.exec() != QDialog::Accepted) {
        editor_refactor_detail::reportStatus(view, QObject::tr("Rename cancelled."), nullptr);
        return;
      }
    }
    const auto kind = core::PolyglotLspClient::serverKindForFile(filePath);
    QString wsRoot = core::PolyglotLspClient::instance().activeWorkspaceRoot(kind);
    if (wsRoot.isEmpty()) wsRoot = core::ConfigManager::instance().workspacePath();
    const QString selfNorm = core::lsp_code_action::normalizeUriOrPath(filePath);
    const auto applyRes = core::WorkspaceEditApplier::applyWithRegisteredBuffers(
        wsEdit,
        [view, &selfNorm](const QString& targetNorm) -> core::WorkspaceEditApplier::OpenBufferTarget {
          if (!selfNorm.isEmpty() && targetNorm == selfNorm) {
            const int v = core::PolyglotLspClient::instance().documentVersion(targetNorm);
            return {&view->bufferEngine(), (v > 0) ? std::optional<int>(v) : std::nullopt};
          }
          return {nullptr, std::nullopt};
        },
        core::WorkspaceEditApplier::ApplyOptions{wsRoot, false});
    if (!applyRes.success) {
      editor_refactor_detail::reportStatus(view, applyRes.errorMessage, nullptr);
      return;
    }
    syncViewportAfterMutation(view);
    editor_refactor_detail::reportStatus(
        view,
        QObject::tr("Renamed symbol to '%1' (%2 edit(s) across %3 file(s)).")
            .arg(newName.trimmed())
            .arg(applyRes.appliedEditCount)
            .arg(applyRes.modifiedFiles.size()),
        nullptr);
    return;
  }

  const QHash<QString, QString> updatedFiles =
      core::ClangdLspClient::instance().renameSymbol(
          filePath, srcText, line0, col0, newName.trimmed());
  if (updatedFiles.isEmpty()) {
    editor_refactor_detail::reportStatus(view, QObject::tr("Rename returned no workspace edits."),
                                         nullptr);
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
    editor_refactor_detail::reportStatus(view, QObject::tr("Rename produced no applicable file edits."),
                                         nullptr);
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

QString EditorRefactorController::findPairedHeaderOrSource(const QString& filePath) {
  const QString trimmed = filePath.trimmed();
  if (trimmed.isEmpty()) return {};
  const QFileInfo fi(trimmed);
  const QString ext = fi.suffix().trimmed().toLower();
  const QString base = fi.completeBaseName();
  if (base.isEmpty()) return {};

  QStringList candidateExts;
  if (editor_refactor_detail::isHeaderExtension(ext)) {
    candidateExts = {QStringLiteral("cpp"), QStringLiteral("cc"), QStringLiteral("cxx"),
                     QStringLiteral("c")};
  } else if (editor_refactor_detail::isSourceExtension(ext)) {
    candidateExts = {QStringLiteral("hpp"), QStringLiteral("h"), QStringLiteral("hh"),
                     QStringLiteral("hxx")};
  } else {
    return {};
  }

  QStringList searchDirs;
  const QString ownDir = fi.absolutePath();
  searchDirs.append(ownDir);
  if (ownDir.contains(QStringLiteral("/include/"))) {
    QString mirrored = ownDir;
    mirrored.replace(QStringLiteral("/include/"), QStringLiteral("/src/"));
    searchDirs.append(mirrored);
  } else if (ownDir.contains(QStringLiteral("/src/"))) {
    QString mirrored = ownDir;
    mirrored.replace(QStringLiteral("/src/"), QStringLiteral("/include/"));
    searchDirs.append(mirrored);
  }

  for (const QString& dir : searchDirs) {
    for (const QString& candExt : candidateExts) {
      const QString candPath = QDir::cleanPath(dir + QLatin1Char('/') + base + QLatin1Char('.') + candExt);
      if (core::WorkspaceEditApplier::registeredOpenBuffer(candPath) != nullptr ||
          QFileInfo::exists(candPath)) {
        return candPath;
      }
    }
  }
  return {};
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

  auto addGatedAction = [&](const QString& title, const QString& objName, const Availability& avail,
                            std::function<void()> handler) {
    QAction* act = targetMenu->addAction(title);
    act->setObjectName(objName);
    act->setEnabled(avail.isAvailable());
    if (!avail.reason.isEmpty()) act->setToolTip(avail.reason);
    QObject::connect(act, &QAction::triggered, targetMenu, std::move(handler));
    return act;
  };

  // 1. Local C/C++ Refactor & Generate engines.
  addGatedAction(QObject::tr("&Extract Function / Method..."),
                 QStringLiteral("refactorAction_extract_function"),
                 editor_refactor_detail::checkExtractAvailability(ctx), [guardedView, guardedParent]() {
                   if (guardedView) (void)runExtractFunction(guardedView, guardedParent);
                 });

  addGatedAction(QObject::tr("Generate &Constructor..."),
                 QStringLiteral("refactorAction_generate_constructor"),
                 editor_refactor_detail::checkConstructorAvailability(ctx),
                 [guardedView, guardedParent]() {
                   if (guardedView) (void)runGenerateConstructor(guardedView, guardedParent);
                 });

  addGatedAction(QObject::tr("Generate &Special Members (Rule of 5)..."),
                 QStringLiteral("refactorAction_generate_special_members"),
                 editor_refactor_detail::checkSpecialMembersAvailability(ctx),
                 [guardedView, guardedParent]() {
                   if (guardedView) (void)runGenerateSpecialMembers(guardedView, guardedParent);
                 });

  addGatedAction(QObject::tr("Generate C&omparison Operators..."),
                 QStringLiteral("refactorAction_generate_comparison"),
                 editor_refactor_detail::checkComparisonAvailability(ctx),
                 [guardedView, guardedParent]() {
                   if (guardedView) (void)runGenerateComparisonOperators(guardedView, guardedParent);
                 });

  QString moveLabel;
  const Availability moveAvail = editor_refactor_detail::checkHeaderSourceMoveAvailability(
      ctx, view->currentFile(), &moveLabel);
  if (!moveLabel.contains(QLatin1Char('&'))) {
    moveLabel.prepend(QLatin1Char('&'));
  }
  addGatedAction(moveLabel, QStringLiteral("refactorAction_move_header_source"), moveAvail,
                 [guardedView, guardedParent]() {
                   if (guardedView) (void)runMoveHeaderSource(guardedView, guardedParent);
                 });

  // 2. Dynamic provider actions from RefactorService (Toggle Line Comment, Polyglot/ASM refactors).
  //    Group by structured AST ActionKind categories (Extract/Inline/Change Signature/Move/Organize/
  //    Convert/Generate/Rename) when present, leaving existing C/C++/Fortran/ASM menus unchanged.
  targetMenu->addSeparator();
  const std::vector<ActionStatus> actions = service.listActions(ctx);
  bool addedServiceAction = false;
  const bool isCOrCpp = editor_refactor_detail::isCOrCppLanguage(ctx.language);
  bool hasStructuredCategories = false;
  for (const ActionStatus& status : actions) {
    if (core::refactor::ast::isStructuredActionCategory(status.descriptor.category)) {
      hasStructuredCategories = true;
      break;
    }
  }
  QString lastSectionCategory;
  for (const ActionStatus& status : actions) {
    if (isCOrCpp && status.descriptor.id == ExtractFunctionAction::kActionId) continue;
    if (hasStructuredCategories && !status.descriptor.category.isEmpty() &&
        status.descriptor.category != lastSectionCategory) {
      targetMenu->addSection(status.descriptor.category);
      lastSectionCategory = status.descriptor.category;
    }
    QAction* act = targetMenu->addAction(status.descriptor.title);
    act->setObjectName(QStringLiteral("refactorAction_") + status.descriptor.id);
    if (status.descriptor.id == LineCommentAction::kActionId) {
      act->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Slash));
    }
    act->setEnabled(status.availability.isAvailable());
    if (!status.availability.reason.isEmpty()) act->setToolTip(status.availability.reason);
    const QString actionId = status.descriptor.id;
    QObject::connect(act, &QAction::triggered, targetMenu,
                     [guardedView, guardedParent, actionId]() {
      if (!guardedView) return;
      QWidget* host = guardedParent ? guardedParent.data() : static_cast<QWidget*>(guardedView.data());
      (void)EditorRefactorController::runServiceActionWithPrompt(guardedView, actionId, host);
    });
    addedServiceAction = true;
  }
  if (!addedServiceAction) {
    const Availability commentAvail = service.checkAvailability(ctx, LineCommentAction::kActionId);
    QAction* act = targetMenu->addAction(QObject::tr("Toggle Line Comment"));
    act->setObjectName(QStringLiteral("refactorAction_toggle_line_comment"));
    act->setEnabled(false);
    act->setToolTip(commentAvail.reason.isEmpty()
                        ? QObject::tr("No refactoring provider registered for this language.")
                        : commentAvail.reason);
  }

  // 3. Capability-gated LSP actions evaluated via LspRefactorAdapter.
  targetMenu->addSeparator();
  LspRefactorAdapter localAdapter;
  const LspRefactorAdapter* adapter = adapterOverride;
  if (!adapter) {
    syncLspAdapterForView(localAdapter, view);
    adapter = &localAdapter;
  }

  const Availability renameAvail = adapter->checkAvailability(LspRefactorOperation::Rename, ctx);
  QAction* renameAct = addGatedAction(
      QObject::tr("[LSP] &Rename Symbol..."), QStringLiteral("refactorAction_lsp_rename"), renameAvail,
      [guardedView, guardedParent]() {
        if (guardedView) triggerRenameWithPreview(guardedView, guardedParent);
      });
  renameAct->setShortcut(QKeySequence(Qt::Key_F2));

  const Availability fmtAvail =
      adapter->checkAvailability(LspRefactorOperation::RangeFormatting, ctx);
  addGatedAction(QObject::tr("[LSP] &Format Selection"),
                 QStringLiteral("refactorAction_lsp_format_selection"), fmtAvail, [guardedView]() {
                   if (guardedView) guardedView->formatSelection();
                 });

  const Availability codeActAvail =
      adapter->checkAvailability(LspRefactorOperation::CodeAction, ctx);
  addGatedAction(QObject::tr("[LSP] Code &Actions..."),
                 QStringLiteral("refactorAction_lsp_code_actions"), codeActAvail, [guardedView]() {
                   if (guardedView) (void)guardedView->triggerCodeActionsAtCursor();
                 });
  addGatedAction(QObject::tr("[LSP] Organize &Imports"),
                 QStringLiteral("refactorAction_lsp_organize_imports"), codeActAvail, [guardedView]() {
                   if (guardedView) (void)guardedView->triggerOrganizeImports();
                 });
  addGatedAction(QObject::tr("[LSP] Fix &All"),
                 QStringLiteral("refactorAction_lsp_fix_all"), codeActAvail, [guardedView]() {
                   if (guardedView) (void)guardedView->triggerFixAll();
                 });
}

QMenu* EditorRefactorController::attachEditMenuRefactorSubmenu(
    QMenu* editMenu,
    std::function<SourceCodeView*()> activeViewProvider,
    QWidget* dialogParent) {
  if (!editMenu) return nullptr;
  QMenu* refactorSub = editMenu->addMenu(QObject::tr("&Refactor / Generate"));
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

QVector<RefactorCommandEntry> EditorRefactorController::commandPaletteEntries(
    std::function<SourceCodeView*()> activeViewProvider,
    QWidget* dialogParent) {
  const QPointer<QWidget> guardedParent(dialogParent);
  auto wrap = [activeViewProvider, guardedParent](bool (*fn)(SourceCodeView*, QWidget*, QString*)) {
    return [activeViewProvider, guardedParent, fn]() {
      SourceCodeView* sv = activeViewProvider ? activeViewProvider() : nullptr;
      if (!sv) return;
      (void)fn(sv, guardedParent ? guardedParent.data() : static_cast<QWidget*>(sv), nullptr);
    };
  };
  return {
      RefactorCommandEntry{
          QObject::tr("Refactor: Extract Function / Method"),
          QObject::tr("Extract selected C/C++ statements into a new function or class method"),
          {},
          wrap(&EditorRefactorController::runExtractFunction),
      },
      RefactorCommandEntry{
          QObject::tr("Generate: Constructor"),
          QObject::tr("Generate a C++ constructor with declaration-ordered member initializer list"),
          {},
          wrap(&EditorRefactorController::runGenerateConstructor),
      },
      RefactorCommandEntry{
          QObject::tr("Generate: Rule of 5 Special Members"),
          QObject::tr("Generate C++ destructor and copy/move constructors and assignment operators"),
          {},
          wrap(&EditorRefactorController::runGenerateSpecialMembers),
      },
      RefactorCommandEntry{
          QObject::tr("Generate: Comparison Operators"),
          QObject::tr("Generate C++ operator== / operator!= or C++20 defaulted operator<=>"),
          {},
          wrap(&EditorRefactorController::runGenerateComparisonOperators),
      },
      RefactorCommandEntry{
          QObject::tr("Refactor: Move Definition Between Header and Source"),
          QObject::tr("Move a C/C++ function or method definition between paired .hpp and .cpp files"),
          {},
          wrap(&EditorRefactorController::runMoveHeaderSource),
      },
      RefactorCommandEntry{
          QObject::tr("Refactor: Code Actions..."),
          QObject::tr("Open LSP Code Actions & Quick Fixes at cursor or selection"),
          QStringLiteral("Alt+Enter"),
          [activeViewProvider]() {
            if (SourceCodeView* sv = activeViewProvider ? activeViewProvider() : nullptr) {
              (void)sv->triggerCodeActionsAtCursor();
            }
          },
      },
      RefactorCommandEntry{
          QObject::tr("Refactor: Rename Symbol"),
          QObject::tr("Rename symbol across workspace via active LSP server with diff preview"),
          QStringLiteral("F2"),
          [activeViewProvider, guardedParent]() {
            if (SourceCodeView* sv = activeViewProvider ? activeViewProvider() : nullptr) {
              triggerRenameWithPreview(sv, guardedParent ? guardedParent.data() : static_cast<QWidget*>(sv));
            }
          },
      },
      RefactorCommandEntry{
          QObject::tr("Refactor: Organize Imports"),
          QObject::tr("Run LSP source.organizeImports for the active document"),
          {},
          [activeViewProvider]() {
            if (SourceCodeView* sv = activeViewProvider ? activeViewProvider() : nullptr) {
              (void)sv->triggerOrganizeImports();
            }
          },
      },
      RefactorCommandEntry{
          QObject::tr("Refactor: Fix All"),
          QObject::tr("Run LSP source.fixAll code actions for the active document"),
          {},
          [activeViewProvider]() {
            if (SourceCodeView* sv = activeViewProvider ? activeViewProvider() : nullptr) {
              (void)sv->triggerFixAll();
            }
          },
      },
      RefactorCommandEntry{
          QObject::tr("Format Document"),
          QObject::tr("Format active document via trust-gated formatter (clang-format, fprettify, rustfmt, zig fmt, odinfmt)"),
          QStringLiteral("Ctrl+Shift+I"),
          [activeViewProvider]() {
            if (SourceCodeView* sv = activeViewProvider ? activeViewProvider() : nullptr) {
              sv->formatDocument();
            }
          },
      },
  };
}

std::optional<ActionArguments> EditorRefactorController::buildArgumentsFromInput(
    const ActionInputSpec& spec,
    const QString& rawInput) {
  if (!spec.requiresPrompt()) {
    return ActionArguments{NoArgs{}};
  }
  const QString val = rawInput.trimmed();
  if (val.isEmpty() && !spec.allowEmpty) {
    return std::nullopt;
  }
  switch (spec.kind) {
    case ActionInputKind::None:
      return ActionArguments{NoArgs{}};
    case ActionInputKind::RenameSymbol:
      return ActionArguments{RenameArgs{val}};
    case ActionInputKind::ExtractVariable:
      return ActionArguments{ExtractVariableArgs{val}};
    case ActionInputKind::ExtractFunction:
      return ActionArguments{ExtractFunctionArgs{val}};
    case ActionInputKind::CustomIdentifier:
    case ActionInputKind::TargetFilePath:
      return ActionArguments{CustomActionArgs{val}};
    case ActionInputKind::ChangeSignature: {
      ChangeSignatureArgs sigArgs;
      if (!val.isEmpty()) {
        for (const QString& rawPart : val.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
          const QString chunk = rawPart.trimmed();
          if (chunk.isEmpty()) continue;
          const qsizetype colon = chunk.indexOf(QLatin1Char(':'));
          if (colon <= 0) return std::nullopt;
          ChangeSignatureParamSpec param;
          param.originalIndex = -2;
          param.name = chunk.left(colon).trimmed();
          QString rhs = chunk.mid(colon + 1).trimmed();
          if (const qsizetype eq = rhs.indexOf(QLatin1Char('=')); eq >= 0) {
            param.defaultCallArg = rhs.mid(eq + 1).trimmed();
            param.defaultValueText = param.defaultCallArg;
            rhs = rhs.left(eq).trimmed();
          }
          param.typeText = rhs;
          if (param.name.isEmpty() || param.typeText.isEmpty()) return std::nullopt;
          sigArgs.newParams.push_back(std::move(param));
        }
      }
      return ActionArguments{std::move(sigArgs)};
    }
  }
  return std::nullopt;
}

std::optional<ActionArguments> EditorRefactorController::promptArgumentsForDescriptor(
    const ActionDescriptor& desc,
    const SourceCodeView* view,
    QWidget* dialogParent) {
  if (!desc.inputSpec.requiresPrompt()) {
    return ActionArguments{NoArgs{}};
  }
  QWidget* host = dialogParent ? dialogParent : const_cast<SourceCodeView*>(view);
  const ActionInputSpec& spec = desc.inputSpec;
  const QString title = spec.promptTitle.trimmed().isEmpty() ? desc.title : spec.promptTitle;
  const QString label = spec.promptLabel.trimmed().isEmpty()
                            ? QObject::tr("Value:")
                            : spec.promptLabel;
  const QString objName = spec.dialogObjectName.trimmed().isEmpty()
                              ? QStringLiteral("refactorInputPromptDialog")
                              : spec.dialogObjectName;
  QString initial = spec.defaultValue;
  if (spec.seedFromSelection && view) {
    const QString sel = view->selectedText().trimmed();
    if (!sel.isEmpty()) initial = sel;
  }

  QInputDialog dlg(host);
  dlg.setObjectName(objName);
  dlg.setAccessibleName(title);
  dlg.setWindowTitle(title);
  dlg.setLabelText(label);
  dlg.setTextValue(initial);
  if (dlg.exec() != QDialog::Accepted) {
    return std::nullopt;
  }
  return buildArgumentsFromInput(spec, dlg.textValue());
}

bool EditorRefactorController::runServiceActionWithPrompt(
    SourceCodeView* view,
    QStringView actionId,
    QWidget* dialogParent,
    QString* outStatusMessage,
    const RefactorRegistry* registryOverride) {
  if (!view) return false;
  const RefactorRegistry& reg = registryOverride ? *registryOverride : sharedRegistry();
  const RefactorService service(reg);
  const RefactorContext ctx = buildContext(view);
  const std::vector<ActionStatus> statuses = service.listActions(ctx);
  for (const ActionStatus& st : statuses) {
    if (st.descriptor.id != actionId) continue;
    const auto args = promptArgumentsForDescriptor(st.descriptor, view, dialogParent);
    if (!args.has_value()) {
      editor_refactor_detail::reportStatus(view, QObject::tr("Refactoring cancelled."),
                                           outStatusMessage);
      return false;
    }
    return executeServiceAction(view, actionId, *args, dialogParent, outStatusMessage, &reg);
  }
  return executeServiceAction(view, actionId, NoArgs{}, dialogParent, outStatusMessage, &reg);
}

QVector<core::LspCodeActionItem> EditorRefactorController::mergeLiveLspAndAstActions(
    const SourceCodeView* view,
    const QVector<core::LspCodeActionItem>& lspActions,
    const RefactorRegistry* registryOverride) {
  if (!view) {
    return LspRefactorAdapter::mergeProviderActions(lspActions, {}, nullptr);
  }
  const RefactorRegistry& reg = registryOverride ? *registryOverride : sharedRegistry();
  const RefactorContext ctx = buildContext(view);
  const ILanguageRefactorProvider* provider =
      reg.providerForContext(ctx.language, ctx.document.id.filePath);
  std::vector<ActionDescriptor> astDescs;
  if (provider != nullptr) {
    const RefactorService service(reg);
    for (const ActionStatus& st : service.listActions(ctx)) {
      if (!st.availability.isAvailable()) continue;
      if (st.descriptor.requirement != AnalysisRequirement::SyntaxTree) continue;
      if (!core::refactor::ast::isStructuredActionCategory(st.descriptor.category)) continue;
      astDescs.push_back(st.descriptor);
    }
  }
  return LspRefactorAdapter::mergeProviderActions(lspActions, astDescs, provider);
}

bool EditorRefactorController::executeServiceAction(SourceCodeView* view,
                                                    QStringView actionId,
                                                    const ActionArguments& args,
                                                    QWidget* dialogParent,
                                                    QString* outStatusMessage,
                                                    const RefactorRegistry* registryOverride) {
  if (!view) return false;
  const RefactorRegistry& reg = registryOverride ? *registryOverride : sharedRegistry();
  const RefactorService service(reg);
  const RefactorContext ctx = buildContext(view);
  const PlanResult planned = service.planAction(ctx, actionId, args);
  if (!planned.has_value()) {
    editor_refactor_detail::reportStatus(view, planned.error().message, outStatusMessage);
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
                                                            QString* outStatusMessage,
                                                            bool allowPreviewDialog) {
  if (!view) return false;
  const bool alwaysPreview = RefactorPreferences::load().alwaysShowPreview;
  const bool needsPreview =
      allowPreviewDialog &&
      (alwaysPreview || plan.requiresPreview || plan.documents.size() > 1 ||
       !plan.diagnostics.empty());
  if (needsPreview) {
    QWidget* host = dialogParent ? dialogParent : static_cast<QWidget*>(view);
    RefactorPreviewDialog preview(plan, buildSnapshotLookup(view), host);
    if (preview.exec() != QDialog::Accepted) {
      editor_refactor_detail::reportStatus(view, QObject::tr("Refactoring cancelled."),
                                           outStatusMessage);
      return false;
    }
  }

  const DocumentId primaryId = documentIdForView(view);
  const auto lookup = [view, primaryId](
                          const DocumentId& requested) -> std::optional<TransactionBufferTarget> {
    if (requested == primaryId) {
      return TransactionBufferTarget{&view->bufferEngine(), primaryId};
    }
    if (!requested.filePath.isEmpty()) {
      if (auto* openEng = core::WorkspaceEditApplier::registeredOpenBuffer(requested.filePath)) {
        return TransactionBufferTarget{openEng, requested};
      }
    }
    return std::nullopt;
  };
  const auto applied = WorkspaceEditTransaction::apply(plan, lookup);
  if (!applied.has_value()) {
    editor_refactor_detail::reportStatus(view, applied.error().message, outStatusMessage);
    return false;
  }

  syncViewportAfterMutation(view);
  editor_refactor_detail::reportStatus(
      view,
      QObject::tr("Applied '%1' (%2 edit(s) across %3 file(s)).")
          .arg(plan.title.isEmpty() ? QObject::tr("Refactoring") : plan.title)
          .arg(applied->appliedEditCount)
          .arg(applied->modifiedDocuments.size()),
      outStatusMessage);
  return true;
}

}  // namespace gridlock::ui
