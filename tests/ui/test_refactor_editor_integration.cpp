/**
 * @file test_refactor_editor_integration.cpp
 * @brief Headless unit and UI tests for WorkspaceEditTransaction, RefactorPreviewDialog,
 *        and EditorRefactorController menu/editor integration.
 */

#include <QAction>
#include <QFile>
#include <QMenu>
#include <QPushButton>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

#include "core/editor/BufferEngine.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/refactor/LspRefactorAdapter.hpp"
#include "core/refactor/RefactorService.hpp"
#include "core/refactor/WorkspaceEditTransaction.hpp"
#include "core/refactor/languages/LineCommentAction.hpp"
#include "ui/dialogs/RefactorPreviewDialog.hpp"
#include "ui/views/editor/EditorRefactorController.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

using namespace gridlock::core::editor;
using namespace gridlock::core::managers;
using namespace gridlock::core::refactor;
using namespace gridlock::ui;

class TestRefactorEditorIntegration : public QObject {
  Q_OBJECT

 private slots:
  void testTransactionAppliesMultiEditAsSingleUndoStep();
  void testTransactionAbortsOnStaleRevisionWithZeroMutation();
  void testRefactorPreviewDialogThemeRefreshAndDiagnosticsFocus();
  void testDynamicEditorRefactorMenusAndAvailability();
};

void TestRefactorEditorIntegration::testTransactionAppliesMultiEditAsSingleUndoStep() {
  BufferEngine engine;
  const std::string original = "int a = 1;\nint b = 2;\nint c = 3;\n";
  engine.load_text(original);

  const DocumentId docId = DocumentId::fromBuffer(42, QStringLiteral("/tmp/demo.cpp"));
  RefactorContext ctx;
  ctx.language.languageId = QStringLiteral("cpp");
  ctx.document = DocumentSnapshot::fromPieceTable(docId, engine, ctx.language);
  ctx.selection = ByteRange{ByteOffset{0}, ByteOffset{static_cast<std::uint64_t>(original.size() - 1)}};

  const RefactorService service(EditorRefactorController::sharedRegistry());
  const PlanResult planned = service.planAction(ctx, LineCommentAction::kActionId, ToggleCommentArgs{});
  QVERIFY2(planned.has_value(), qPrintable(planned.has_value() ? QString() : planned.error().message));
  QCOMPARE(planned->documents.size(), size_t{1});
  QCOMPARE(planned->documents[0].edits.size(), size_t{3});

  const auto applied = WorkspaceEditTransaction::applyToBuffer(*planned, docId, engine);
  QVERIFY2(applied.has_value(), qPrintable(applied.has_value() ? QString() : applied.error().message));
  QCOMPARE(applied->appliedEditCount, 3);
  QCOMPARE(engine.text(), std::string("// int a = 1;\n// int b = 2;\n// int c = 3;\n"));

  // Single undo() must restore the original bytes verbatim.
  QVERIFY(engine.can_undo());
  QVERIFY(engine.undo());
  QCOMPARE(engine.text(), original);
}

void TestRefactorEditorIntegration::testTransactionAbortsOnStaleRevisionWithZeroMutation() {
  BufferEngine engine;
  const std::string original = "int alpha = 1;\nint beta = 2;\n";
  engine.load_text(original);

  const DocumentId docId = DocumentId::fromBuffer(99, QStringLiteral("/tmp/stale.cpp"));
  RefactorContext ctx;
  ctx.language.languageId = QStringLiteral("cpp");
  ctx.document = DocumentSnapshot::fromPieceTable(docId, engine, ctx.language);
  ctx.selection = ByteRange{ByteOffset{0}, ByteOffset{14}};

  const RefactorService service(EditorRefactorController::sharedRegistry());
  const PlanResult planned = service.planAction(ctx, LineCommentAction::kActionId, ToggleCommentArgs{});
  QVERIFY(planned.has_value());

  // Mutate the buffer after planning so its live revision advances.
  engine.replace_range(0, 0, "/* edited */\n");
  const std::string mutated = engine.text();

  const auto applied = WorkspaceEditTransaction::applyToBuffer(*planned, docId, engine);
  QVERIFY(!applied.has_value());
  QCOMPARE(applied.error().code, RefactorErrorCode::StaleSnapshot);
  QCOMPARE(engine.text(), mutated);
}

void TestRefactorEditorIntegration::testRefactorPreviewDialogThemeRefreshAndDiagnosticsFocus() {
  const QString origTheme = ThemeManager::instance().activeThemeId();
  auto restoreTheme = qScopeGuard([&]() { ThemeManager::instance().setTheme(origTheme); });
  ThemeManager::instance().setTheme(QStringLiteral("dark"));

  const QByteArray aBefore = "int old_name = 1;\nreturn old_name;\n";
  const QByteArray bBefore = "extern int old_name;\n";
  const DocumentId idA = DocumentId::fromPath(QStringLiteral("/tmp/a.cpp"));
  const DocumentId idB = DocumentId::fromPath(QStringLiteral("/tmp/b.hpp"));
  const DocumentSnapshot snapA =
      DocumentSnapshot::fromUtf8(idA, DocumentRevision::fromUtf8Bytes(aBefore), aBefore);
  const DocumentSnapshot snapB =
      DocumentSnapshot::fromUtf8(idB, DocumentRevision::fromUtf8Bytes(bBefore), bBefore);

  RefactorPlan plan;
  plan.title = QStringLiteral("Rename 'old_name' to 'new_name'");
  plan.description = QStringLiteral("Updates symbol references across 2 files.");
  plan.requiresPreview = true;
  plan.diagnostics = {QStringLiteral("Symbol appears in macro expansion; verify manually.")};

  DocumentEdit editA;
  editA.document = idA;
  editA.expectedRevision = snapA.revision;
  editA.edits.push_back(TextEdit{ByteRange{ByteOffset{4}, ByteOffset{12}}, QByteArrayLiteral("new_name")});
  editA.edits.push_back(TextEdit{ByteRange{ByteOffset{25}, ByteOffset{33}}, QByteArrayLiteral("new_name")});

  DocumentEdit editB;
  editB.document = idB;
  editB.expectedRevision = snapB.revision;
  editB.edits.push_back(TextEdit{ByteRange{ByteOffset{11}, ByteOffset{19}}, QByteArrayLiteral("new_name")});

  plan.documents = {editA, editB};

  const RefactorValidator::SnapshotLookup lookup =
      [&](const DocumentId& id) -> std::optional<DocumentSnapshot> {
    if (id == idA) return snapA;
    if (id == idB) return snapB;
    return std::nullopt;
  };

  const QRegularExpression unreplacedArgRe(QStringLiteral("%[0-9]+"));
  RefactorPreviewDialog dlg(plan, lookup);
  QCOMPARE(dlg.affectedFileCount(), 2);
  QVERIFY(dlg.hasDiagnosticsWarning());
  QVERIFY(dlg.applyButton() != nullptr);
  QVERIFY(dlg.cancelButton() != nullptr);
  QVERIFY(!dlg.applyButton()->accessibleName().isEmpty());
  QVERIFY(!dlg.cancelButton()->accessibleName().isEmpty());
  QVERIFY(dlg.cancelButton()->isDefault());

  const QString darkHtml = dlg.diffPreviewHtml();
  QVERIFY(dlg.diffPreviewText().contains(QStringLiteral("-int old_name = 1;")));
  QVERIFY(dlg.diffPreviewText().contains(QStringLiteral("+int new_name = 1;")));
  QVERIFY(!unreplacedArgRe.match(darkHtml).hasMatch());
  QVERIFY(!unreplacedArgRe.match(dlg.styleSheet()).hasMatch());

  ThemeManager::instance().setTheme(QStringLiteral("light"));
  QCoreApplication::processEvents();
  const QString lightHtml = dlg.diffPreviewHtml();
  QVERIFY(darkHtml != lightHtml);
  QVERIFY(!unreplacedArgRe.match(lightHtml).hasMatch());
  QVERIFY(!unreplacedArgRe.match(dlg.styleSheet()).hasMatch());

  // Without diagnostics, Apply is the default button.
  plan.diagnostics.clear();
  RefactorPreviewDialog cleanDlg(plan, lookup);
  QVERIFY(!cleanDlg.hasDiagnosticsWarning());
  QVERIFY(cleanDlg.applyButton()->isDefault());
}

void TestRefactorEditorIntegration::testDynamicEditorRefactorMenusAndAvailability() {
  SourceCodeView view;
  view.resize(720, 320);

  auto findAction = [](QMenu& m, const QString& objName) -> QAction* {
    for (QAction* a : m.actions()) {
      if (a && a->objectName() == objName) return a;
    }
    return nullptr;
  };

  // 1. C++ file: Toggle Line Comment enabled and applies as one undoable step.
  view.setCurrentFile(QStringLiteral("/tmp/sample.cpp"));
  view.setSourceCode(QStringLiteral("int x = 1;\nint y = 2;\n"));
  view.setSelectionRange(1, 0, 2, 10);
  QMenu cppMenu;
  EditorRefactorController::populateRefactorMenu(&cppMenu, &view);
  QAction* commentAct = findAction(cppMenu, QStringLiteral("refactorAction_refactor.toggle_line_comment"));
  QVERIFY(commentAct != nullptr);
  QVERIFY(commentAct->isEnabled());
  commentAct->trigger();
  QCOMPARE(view.toPlainText(), QStringLiteral("// int x = 1;\n// int y = 2;\n"));
  view.undo();
  QCOMPARE(view.toPlainText(), QStringLiteral("int x = 1;\nint y = 2;\n"));

  // 2. Fortran file: Toggle Line Comment uses Fortran `! ` prefix.
  view.setCurrentFile(QStringLiteral("/tmp/kernel.f90"));
  view.setSourceCode(QStringLiteral("integer :: n\n"));
  view.setCursorPosition(1, 0);
  view.toggleLineComment();
  QCOMPARE(view.toPlainText(), QStringLiteral("! integer :: n\n"));
  view.undo();
  QCOMPARE(view.toPlainText(), QStringLiteral("integer :: n\n"));

  // 3. Read-only buffer: disabled with exact ReadOnly reason tooltip.
  view.setReadOnly(true);
  QMenu roMenu;
  EditorRefactorController::populateRefactorMenu(&roMenu, &view);
  QAction* roAct = findAction(roMenu, QStringLiteral("refactorAction_refactor.toggle_line_comment"));
  QVERIFY(roAct != nullptr);
  QVERIFY(!roAct->isEnabled());
  QVERIFY(roAct->toolTip().contains(QStringLiteral("read-only"), Qt::CaseInsensitive));
  view.setReadOnly(false);

  // 4. Unregistered languages (.zig, .odin, .rs): disabled with exact Unsupported reason tooltip.
  for (const QString& ext : {QStringLiteral("zig"), QStringLiteral("odin"), QStringLiteral("rs")}) {
    view.setCurrentFile(QStringLiteral("/tmp/demo.") + ext);
    view.setSourceCode(QStringLiteral("fn main() {}\n"));
    QMenu menu;
    EditorRefactorController::populateRefactorMenu(&menu, &view);
    QAction* act = findAction(menu, QStringLiteral("refactorAction_toggle_line_comment"));
    QVERIFY(act != nullptr);
    QVERIFY(!act->isEnabled());
    QVERIFY(act->toolTip().contains(ext, Qt::CaseInsensitive));
  }

  // 5. Ambiguous assembly (.s without dialect): disabled with Ambiguous reason tooltip.
  view.setCurrentFile(QStringLiteral("/tmp/entry.s"));
  view.setSourceCode(QStringLiteral("mov eax, ebx\n"));
  QMenu asmMenu;
  EditorRefactorController::populateRefactorMenu(&asmMenu, &view);
  QAction* asmAct = findAction(asmMenu, QStringLiteral("refactorAction_refactor.toggle_line_comment"));
  QVERIFY(asmAct != nullptr);
  QVERIFY(!asmAct->isEnabled());
  QVERIFY(!asmAct->toolTip().isEmpty());

  // 6. LSP-backed actions: disabled when unattached, enabled when adapter advertises capabilities.
  view.setCurrentFile(QStringLiteral("/tmp/sample.cpp"));
  view.setSourceCode(QStringLiteral("int value = 1;\n"));
  view.setSelectionRange(1, 0, 1, 14);
  LspRefactorAdapter adapter;
  adapter.setBackendAttached(false);
  QMenu offlineMenu;
  EditorRefactorController::populateRefactorMenu(&offlineMenu, &view, nullptr, &adapter);
  QAction* renameOff = findAction(offlineMenu, QStringLiteral("refactorAction_lsp_rename"));
  QAction* fmtOff = findAction(offlineMenu, QStringLiteral("refactorAction_lsp_format_selection"));
  QVERIFY(renameOff && !renameOff->isEnabled() && !renameOff->toolTip().isEmpty());
  QVERIFY(fmtOff && !fmtOff->isEnabled() && !fmtOff->toolTip().isEmpty());

  LspServerCapabilities caps;
  caps.initialized = true;
  caps.renameProvider = true;
  caps.documentRangeFormattingProvider = true;
  adapter.setBackendAttached(true);
  adapter.setServerCapabilities(caps);
  QMenu onlineMenu;
  EditorRefactorController::populateRefactorMenu(&onlineMenu, &view, nullptr, &adapter);
  QAction* renameOn = findAction(onlineMenu, QStringLiteral("refactorAction_lsp_rename"));
  QAction* fmtOn = findAction(onlineMenu, QStringLiteral("refactorAction_lsp_format_selection"));
  QVERIFY(renameOn && renameOn->isEnabled());
  QVERIFY(fmtOn && fmtOn->isEnabled());

  // 7. Edit-menu dynamic submenu refreshes cleanly on aboutToShow.
  QMenu editMenu;
  QMenu* sub = EditorRefactorController::attachEditMenuRefactorSubmenu(
      &editMenu, [&view]() { return &view; }, &view);
  QVERIFY(sub != nullptr);
  emit sub->aboutToShow();
  QVERIFY(!sub->actions().isEmpty());
}

QTEST_MAIN(TestRefactorEditorIntegration)
#include "test_refactor_editor_integration.moc"
