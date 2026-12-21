/**
 * @file EditorRefactorController.cpp
 * @brief Implementation of dynamic Refactor/Generate menus, Command Palette registration,
 *        interactive dialog orchestration, preview flow, and atomic undoable apply.
 */

#include "EditorRefactorController.hpp"

#include "SourceCodeView.hpp"
#include "../../dialogs/ExtractDialog.hpp"
#include "../../dialogs/FieldMethodPickerDialog.hpp"
#include "../../dialogs/RefactorPreviewDialog.hpp"
#include "../../dialogs/preferences/PreferencesRefactorPage.hpp"
#include "../../editor/EditorViewport.hpp"
#include "../../../core/lsp/ClangdLspClient.hpp"
#include "../../../core/lsp/FortlsLspClient.hpp"
#include "../../../core/lsp/WorkspaceEditApplier.hpp"
#include "../../../core/refactor/ComparisonOperatorGenerator.hpp"
#include "../../../core/refactor/ConstructorGenerator.hpp"
#include "../../../core/refactor/ExtractRefactorEngine.hpp"
#include "../../../core/refactor/HeaderSourceMover.hpp"
#include "../../../core/refactor/SpecialMembersGenerator.hpp"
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

bool isCppLanguage(const LanguageContext& lang) {
  return lang.languageId == QLatin1String("cpp");
}

bool isCOrCppLanguage(const LanguageContext& lang) {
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
      if (lang.languageId == QLatin1String("cpp")) {
        lang.standard = QStringLiteral("c++23");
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

std::optional<DocumentSnapshot> loadSnapshotForPath(const QString& filePath,
                                                    const LanguageContext& lang) {
  const QString clean = QDir::cleanPath(filePath.trimmed());
  if (clean.isEmpty()) return std::nullopt;
  const DocumentId id = DocumentId::fromPath(clean);
  if (auto* openEngine = core::WorkspaceEditApplier::registeredOpenBuffer(clean)) {
    return DocumentSnapshot::fromPieceTable(id, *openEngine, lang);
  }
  QFile f(clean);
  if (!f.open(QIODevice::ReadOnly)) return std::nullopt;
  const QByteArray bytes = f.readAll();
  return DocumentSnapshot::fromUtf8(id, DocumentRevision::fromUtf8Bytes(bytes), bytes, lang);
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

Availability checkExtractAvailability(const RefactorContext& ctx) {
  if (ctx.readOnly) {
    return Availability{AvailabilityState::ReadOnly,
                        QObject::tr("Document is read-only; Extract Function is unavailable.")};
  }
  if (!isCOrCppLanguage(ctx.language)) {
    return Availability{AvailabilityState::Unsupported,
                        QObject::tr("Extract Function / Method is supported for C and C++ files.")};
  }
  return ExtractRefactorEngine::checkAvailability(ctx, isCppLanguage(ctx.language));
}

Availability checkConstructorAvailability(const RefactorContext& ctx) {
  if (ctx.readOnly) {
    return Availability{AvailabilityState::ReadOnly,
                        QObject::tr("Document is read-only; Generate Constructor is unavailable.")};
  }
  if (!isCppLanguage(ctx.language)) {
    return Availability{AvailabilityState::Unsupported,
                        QObject::tr("Generate Constructor is supported for C++ classes and structs.")};
  }
  const auto cls = ConstructorGenerator::inspectEnclosingClass(ctx.document, ctx.selection.begin);
  if (!cls.has_value()) {
    return Availability{AvailabilityState::InvalidSelection, cls.error().message};
  }
  return Availability{AvailabilityState::Available, {}};
}

Availability checkSpecialMembersAvailability(const RefactorContext& ctx) {
  if (ctx.readOnly) {
    return Availability{
        AvailabilityState::ReadOnly,
        QObject::tr("Document is read-only; Generate Special Members is unavailable.")};
  }
  if (!isCppLanguage(ctx.language)) {
    return Availability{
        AvailabilityState::Unsupported,
        QObject::tr("Generate Special Members is supported for C++ classes and structs.")};
  }
  const auto existing =
      SpecialMembersGenerator::detectExisting(ctx.document, ctx.selection.begin);
  if (!existing.has_value()) {
    return Availability{AvailabilityState::InvalidSelection, existing.error().message};
  }
  if (existing->hasDestructor && existing->hasCopyConstructor && existing->hasCopyAssignment &&
      existing->hasMoveConstructor && existing->hasMoveAssignment) {
    return Availability{
        AvailabilityState::Unsafe,
        QObject::tr("All Rule of 5 special members are already declared in this type.")};
  }
  return Availability{AvailabilityState::Available, {}};
}

Availability checkComparisonAvailability(const RefactorContext& ctx) {
  if (ctx.readOnly) {
    return Availability{
        AvailabilityState::ReadOnly,
        QObject::tr("Document is read-only; Generate Comparison Operators is unavailable.")};
  }
  if (!isCppLanguage(ctx.language)) {
    return Availability{
        AvailabilityState::Unsupported,
        QObject::tr("Generate Comparison Operators is supported for C++ classes and structs.")};
  }
  const auto existing =
      ComparisonOperatorGenerator::detectExisting(ctx.document, ctx.selection.begin);
  if (!existing.has_value()) {
    return Availability{AvailabilityState::InvalidSelection, existing.error().message};
  }
  if (existing->hasEqual && existing->hasNotEqual && existing->hasSpaceship) {
    return Availability{
        AvailabilityState::Unsafe,
        QObject::tr("Comparison operators are already declared in this type.")};
  }
  return Availability{AvailabilityState::Available, {}};
}

Availability checkHeaderSourceMoveAvailability(const RefactorContext& ctx,
                                               const QString& currentFile,
                                               QString* outLabel) {
  if (outLabel) *outLabel = QObject::tr("Move Definition to Source / Header");
  if (ctx.readOnly) {
    return Availability{
        AvailabilityState::ReadOnly,
        QObject::tr("Document is read-only; moving definitions is unavailable.")};
  }
  if (!isCOrCppLanguage(ctx.language)) {
    return Availability{
        AvailabilityState::Unsupported,
        QObject::tr("Move Definition is supported for paired C/C++ header and source files.")};
  }
  const QString ext = QFileInfo(currentFile).suffix().trimmed().toLower();
  if (!isHeaderExtension(ext) && !isSourceExtension(ext)) {
    return Availability{
        AvailabilityState::Unsupported,
        QObject::tr("Open a saved C/C++ header or source file to move definitions.")};
  }
  if (outLabel) {
    *outLabel = isHeaderExtension(ext) ? QObject::tr("Move Definition to Source")
                                       : QObject::tr("Move Definition to Header");
  }
  const QString paired = EditorRefactorController::findPairedHeaderOrSource(currentFile);
  if (paired.isEmpty()) {
    return Availability{
        AvailabilityState::InvalidSelection,
        QObject::tr("No paired header/source file found for '%1'.")
            .arg(QFileInfo(currentFile).fileName())};
  }
  return Availability{AvailabilityState::Available, {}};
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

QString EditorRefactorController::findPairedHeaderOrSource(const QString& filePath) {
  const QString trimmed = filePath.trimmed();
  if (trimmed.isEmpty()) return {};
  const QFileInfo fi(trimmed);
  const QString ext = fi.suffix().trimmed().toLower();
  const QString base = fi.completeBaseName();
  if (base.isEmpty()) return {};

  QStringList candidateExts;
  if (isHeaderExtension(ext)) {
    candidateExts = {QStringLiteral("cpp"), QStringLiteral("cc"), QStringLiteral("cxx"),
                     QStringLiteral("c")};
  } else if (isSourceExtension(ext)) {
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
                 checkExtractAvailability(ctx), [guardedView, guardedParent]() {
                   if (guardedView) (void)runExtractFunction(guardedView, guardedParent);
                 });

  addGatedAction(QObject::tr("Generate &Constructor..."),
                 QStringLiteral("refactorAction_generate_constructor"),
                 checkConstructorAvailability(ctx), [guardedView, guardedParent]() {
                   if (guardedView) (void)runGenerateConstructor(guardedView, guardedParent);
                 });

  addGatedAction(QObject::tr("Generate &Special Members (Rule of 5)..."),
                 QStringLiteral("refactorAction_generate_special_members"),
                 checkSpecialMembersAvailability(ctx), [guardedView, guardedParent]() {
                   if (guardedView) (void)runGenerateSpecialMembers(guardedView, guardedParent);
                 });

  addGatedAction(QObject::tr("Generate C&omparison Operators..."),
                 QStringLiteral("refactorAction_generate_comparison"),
                 checkComparisonAvailability(ctx), [guardedView, guardedParent]() {
                   if (guardedView) (void)runGenerateComparisonOperators(guardedView, guardedParent);
                 });

  QString moveLabel;
  const Availability moveAvail =
      checkHeaderSourceMoveAvailability(ctx, view->currentFile(), &moveLabel);
  if (!moveLabel.contains(QLatin1Char('&'))) {
    moveLabel.prepend(QLatin1Char('&'));
  }
  addGatedAction(moveLabel, QStringLiteral("refactorAction_move_header_source"), moveAvail,
                 [guardedView, guardedParent]() {
                   if (guardedView) (void)runMoveHeaderSource(guardedView, guardedParent);
                 });

  // 2. Dynamic provider actions from RefactorService (Toggle Line Comment, etc.).
  targetMenu->addSeparator();
  const std::vector<ActionStatus> actions = service.listActions(ctx);
  bool addedServiceAction = false;
  for (const ActionStatus& status : actions) {
    if (status.descriptor.id == ExtractFunctionAction::kActionId) continue;
    QAction* act = targetMenu->addAction(status.descriptor.title);
    act->setObjectName(QStringLiteral("refactorAction_") + status.descriptor.id);
    if (status.descriptor.id == LineCommentAction::kActionId) {
      act->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Slash));
    }
    act->setEnabled(status.availability.isAvailable());
    if (!status.availability.reason.isEmpty()) act->setToolTip(status.availability.reason);
    const QString actionId = status.descriptor.id;
    QObject::connect(act, &QAction::triggered, targetMenu, [guardedView, guardedParent, actionId]() {
      if (!guardedView) return;
      (void)EditorRefactorController::executeServiceAction(
          guardedView, actionId, NoArgs{}, guardedParent);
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
      QObject::tr("&Rename Symbol..."), QStringLiteral("refactorAction_lsp_rename"), renameAvail,
      [guardedView, guardedParent]() {
        if (guardedView) triggerRenameWithPreview(guardedView, guardedParent);
      });
  renameAct->setShortcut(QKeySequence(Qt::Key_F2));

  const Availability fmtAvail =
      adapter->checkAvailability(LspRefactorOperation::RangeFormatting, ctx);
  addGatedAction(QObject::tr("&Format Selection"),
                 QStringLiteral("refactorAction_lsp_format_selection"), fmtAvail, [guardedView]() {
                   if (guardedView) guardedView->formatSelection();
                 });

  const Availability codeActAvail =
      adapter->checkAvailability(LspRefactorOperation::CodeAction, ctx);
  addGatedAction(QObject::tr("LSP Code &Actions..."),
                 QStringLiteral("refactorAction_lsp_code_actions"), codeActAvail, [guardedView]() {
                   if (guardedView) (void)guardedView->triggerCodeActionsAtCursor();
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
  };
}

bool EditorRefactorController::runExtractFunction(SourceCodeView* view,
                                                  QWidget* dialogParent,
                                                  QString* outStatusMessage) {
  if (!view) return false;
  const RefactorContext ctx = buildContext(view);
  const Availability avail = checkExtractAvailability(ctx);
  if (!avail.isAvailable()) {
    reportStatus(view, avail.reason, outStatusMessage);
    return false;
  }
  const bool isCpp = isCppLanguage(ctx.language);
  const auto analysis = ExtractRefactorEngine::analyze(ctx, {}, isCpp);
  if (!analysis.has_value()) {
    reportStatus(view, analysis.error().message, outStatusMessage);
    return false;
  }
  const RefactorPreferences prefs = RefactorPreferences::load();
  ExtractPlacement defaultPlacement = ExtractPlacement::Auto;
  if (prefs.extractDefaultPlacement == QLatin1String("free_function")) {
    defaultPlacement = ExtractPlacement::FreeFunction;
  } else if (prefs.extractDefaultPlacement == QLatin1String("inline_method")) {
    defaultPlacement = ExtractPlacement::InlineMethod;
  } else if (prefs.extractDefaultPlacement == QLatin1String("out_of_line_method")) {
    defaultPlacement = ExtractPlacement::OutOfLineMethod;
  }
  QWidget* host = dialogParent ? dialogParent : static_cast<QWidget*>(view);
  ExtractDialog dlg(*analysis, QStringLiteral("extracted"), defaultPlacement, host);
  if (dlg.exec() != QDialog::Accepted) {
    reportStatus(view, QObject::tr("Extract cancelled."), outStatusMessage);
    return false;
  }
  const PlanResult planned = ExtractRefactorEngine::planExtract(ctx, dlg.extractOptions(), isCpp);
  if (!planned.has_value()) {
    reportStatus(view, planned.error().message, outStatusMessage);
    return false;
  }
  return applyPlanWithOptionalPreview(*planned, view, host, outStatusMessage);
}

bool EditorRefactorController::runGenerateConstructor(SourceCodeView* view,
                                                      QWidget* dialogParent,
                                                      QString* outStatusMessage) {
  if (!view) return false;
  const RefactorContext ctx = buildContext(view);
  const Availability avail = checkConstructorAvailability(ctx);
  if (!avail.isAvailable()) {
    reportStatus(view, avail.reason, outStatusMessage);
    return false;
  }
  const auto cls = ConstructorGenerator::inspectEnclosingClass(ctx.document, ctx.selection.begin);
  if (!cls.has_value()) {
    reportStatus(view, cls.error().message, outStatusMessage);
    return false;
  }
  const RefactorPreferences prefs = RefactorPreferences::load();
  FieldMethodPickerConfig pickerCfg = FieldMethodPickerDialog::forConstructor(*cls);
  for (auto& opt : pickerCfg.options) {
    if (opt.id == QLatin1String("explicit")) {
      opt.checked = prefs.explicitSingleArgConstructor && (cls->fields.size() == 1);
    }
  }
  QWidget* host = dialogParent ? dialogParent : static_cast<QWidget*>(view);
  FieldMethodPickerDialog dlg(pickerCfg, host);
  if (dlg.exec() != QDialog::Accepted) {
    reportStatus(view, QObject::tr("Constructor generation cancelled."), outStatusMessage);
    return false;
  }
  ConstructorOptions opts;
  const QStringList chosen = dlg.selectedIds();
  if (chosen.isEmpty() && !cls->fields.empty()) {
    reportStatus(view, QObject::tr("Select at least one member field to generate a constructor."),
                 outStatusMessage);
    return false;
  }
  for (const QString& name : chosen) opts.selectedFieldNames.push_back(name);
  opts.markExplicit = dlg.isOptionChecked(QStringLiteral("explicit"));

  const PlanResult planned = ConstructorGenerator::generate(ctx, opts);
  if (!planned.has_value()) {
    reportStatus(view, planned.error().message, outStatusMessage);
    return false;
  }
  return applyPlanWithOptionalPreview(*planned, view, host, outStatusMessage);
}

bool EditorRefactorController::runGenerateSpecialMembers(SourceCodeView* view,
                                                         QWidget* dialogParent,
                                                         QString* outStatusMessage) {
  if (!view) return false;
  const RefactorContext ctx = buildContext(view);
  const Availability avail = checkSpecialMembersAvailability(ctx);
  if (!avail.isAvailable()) {
    reportStatus(view, avail.reason, outStatusMessage);
    return false;
  }
  const auto cls = ConstructorGenerator::inspectEnclosingClass(ctx.document, ctx.selection.begin);
  const auto existing =
      SpecialMembersGenerator::detectExisting(ctx.document, ctx.selection.begin);
  if (!cls.has_value() || !existing.has_value()) {
    reportStatus(view,
                 !cls.has_value() ? cls.error().message : existing.error().message,
                 outStatusMessage);
    return false;
  }
  const RefactorPreferences prefs = RefactorPreferences::load();
  FieldMethodPickerConfig pickerCfg =
      FieldMethodPickerDialog::forSpecialMembers(cls->className, *existing);
  if (prefs.defaultSpecialMembersMode == QLatin1String("delete")) {
    pickerCfg.defaultModeIndex = 1;
  } else if (prefs.defaultSpecialMembersMode == QLatin1String("stub")) {
    pickerCfg.defaultModeIndex = 2;
  } else {
    pickerCfg.defaultModeIndex = 0;
  }
  QWidget* host = dialogParent ? dialogParent : static_cast<QWidget*>(view);
  FieldMethodPickerDialog dlg(pickerCfg, host);
  if (dlg.exec() != QDialog::Accepted) {
    reportStatus(view, QObject::tr("Special members generation cancelled."), outStatusMessage);
    return false;
  }

  SpecialMembersOptions opts;
  for (const QString& id : dlg.selectedIds()) {
    if (id == QLatin1String("destructor")) opts.members.push_back(SpecialMemberKind::Destructor);
    else if (id == QLatin1String("copy_ctor")) opts.members.push_back(SpecialMemberKind::CopyConstructor);
    else if (id == QLatin1String("copy_assign")) opts.members.push_back(SpecialMemberKind::CopyAssignment);
    else if (id == QLatin1String("move_ctor")) opts.members.push_back(SpecialMemberKind::MoveConstructor);
    else if (id == QLatin1String("move_assign")) opts.members.push_back(SpecialMemberKind::MoveAssignment);
  }
  const QString modeId = dlg.selectedModeId();
  if (modeId == QLatin1String("delete")) opts.mode = SpecialMemberMode::Delete;
  else if (modeId == QLatin1String("stub")) opts.mode = SpecialMemberMode::Stub;
  else opts.mode = SpecialMemberMode::Default;
  opts.virtualDestructor = dlg.isOptionChecked(QStringLiteral("virtual_destructor"));
  opts.noexceptMoves = dlg.isOptionChecked(QStringLiteral("noexcept_moves"));

  const PlanResult planned = SpecialMembersGenerator::generate(ctx, opts);
  if (!planned.has_value()) {
    reportStatus(view, planned.error().message, outStatusMessage);
    return false;
  }
  return applyPlanWithOptionalPreview(*planned, view, host, outStatusMessage);
}

bool EditorRefactorController::runGenerateComparisonOperators(SourceCodeView* view,
                                                              QWidget* dialogParent,
                                                              QString* outStatusMessage) {
  if (!view) return false;
  const RefactorContext ctx = buildContext(view);
  const Availability avail = checkComparisonAvailability(ctx);
  if (!avail.isAvailable()) {
    reportStatus(view, avail.reason, outStatusMessage);
    return false;
  }
  const auto cls = ConstructorGenerator::inspectEnclosingClass(ctx.document, ctx.selection.begin);
  const auto existing =
      ComparisonOperatorGenerator::detectExisting(ctx.document, ctx.selection.begin);
  if (!cls.has_value() || !existing.has_value()) {
    reportStatus(view,
                 !cls.has_value() ? cls.error().message : existing.error().message,
                 outStatusMessage);
    return false;
  }
  const RefactorPreferences prefs = RefactorPreferences::load();
  const bool cpp20 =
      prefs.preferCpp20Spaceship && ComparisonOperatorGenerator::isCpp20OrLater(ctx.language.standard);
  QWidget* host = dialogParent ? dialogParent : static_cast<QWidget*>(view);
  FieldMethodPickerDialog dlg(
      FieldMethodPickerDialog::forComparisonOperators(*cls, *existing, cpp20), host);
  if (dlg.exec() != QDialog::Accepted) {
    reportStatus(view, QObject::tr("Comparison operator generation cancelled."), outStatusMessage);
    return false;
  }

  ComparisonOperatorOptions opts;
  if (dlg.isOptionChecked(QStringLiteral("spaceship"))) {
    opts.operators.push_back(ComparisonOperatorKind::Spaceship);
  }
  if (dlg.isOptionChecked(QStringLiteral("equal"))) {
    opts.operators.push_back(ComparisonOperatorKind::Equal);
  }
  if (dlg.isOptionChecked(QStringLiteral("not_equal"))) {
    opts.operators.push_back(ComparisonOperatorKind::NotEqual);
  }
  const QStringList chosenFields = dlg.selectedIds();
  if (!chosenFields.isEmpty() && static_cast<size_t>(chosenFields.size()) < cls->fields.size()) {
    for (const QString& fn : chosenFields) opts.selectedFieldNames.push_back(fn);
  }

  const PlanResult planned = ComparisonOperatorGenerator::generate(ctx, opts);
  if (!planned.has_value()) {
    reportStatus(view, planned.error().message, outStatusMessage);
    return false;
  }
  return applyPlanWithOptionalPreview(*planned, view, host, outStatusMessage);
}

bool EditorRefactorController::runMoveHeaderSource(SourceCodeView* view,
                                                   QWidget* dialogParent,
                                                   QString* outStatusMessage) {
  if (!view) return false;
  const RefactorContext ctx = buildContext(view);
  const Availability avail = checkHeaderSourceMoveAvailability(ctx, view->currentFile(), nullptr);
  if (!avail.isAvailable()) {
    reportStatus(view, avail.reason, outStatusMessage);
    return false;
  }

  const QString currentPath = view->currentFile();
  const QString pairedPath = findPairedHeaderOrSource(currentPath);
  const auto pairedSnap = loadSnapshotForPath(pairedPath, ctx.language);
  if (!pairedSnap.has_value()) {
    reportStatus(view, QObject::tr("Could not read paired file '%1'.").arg(pairedPath),
                 outStatusMessage);
    return false;
  }

  const QString ext = QFileInfo(currentPath).suffix().trimmed().toLower();
  const bool fromHeader = isHeaderExtension(ext);
  const PlanResult planned =
      fromHeader
          ? HeaderSourceMover::moveToSource(ctx.document, *pairedSnap, ctx.selection.begin,
                                            ctx.readOnly)
          : HeaderSourceMover::moveToHeader(*pairedSnap, ctx.document, ctx.selection.begin,
                                            ctx.readOnly);
  if (!planned.has_value()) {
    reportStatus(view, planned.error().message, outStatusMessage);
    return false;
  }
  QWidget* host = dialogParent ? dialogParent : static_cast<QWidget*>(view);
  return applyPlanWithOptionalPreview(*planned, view, host, outStatusMessage);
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
    if (!requested.filePath.isEmpty()) {
      if (auto* openEng = core::WorkspaceEditApplier::registeredOpenBuffer(requested.filePath)) {
        return TransactionBufferTarget{openEng, requested};
      }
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
