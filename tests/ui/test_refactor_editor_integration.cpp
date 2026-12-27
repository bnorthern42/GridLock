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
#include "core/lsp/WorkspaceEditApplier.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/project/ToolchainProjectDetector.hpp"
#include "core/refactor/ComparisonOperatorGenerator.hpp"
#include "core/refactor/ConstructorGenerator.hpp"
#include "core/refactor/ExtractRefactorEngine.hpp"
#include "core/refactor/HeaderSourceMover.hpp"
#include "core/refactor/LspRefactorAdapter.hpp"
#include "core/refactor/RefactorService.hpp"
#include "core/refactor/SpecialMembersGenerator.hpp"
#include "core/refactor/WorkspaceEditTransaction.hpp"
#include "core/refactor/languages/LineCommentAction.hpp"
#include "core/refactor/languages/ScopedRefactorAction.hpp"
#include "core/refactor/rust/RustRefactorProvider.hpp"
#include "ui/dialogs/RefactorPreviewDialog.hpp"
#include "ui/dialogs/search/CommandPaletteDialog.hpp"
#include "ui/views/editor/EditorRefactorController.hpp"
#include "ui/views/editor/RefactorMenuBuilder.hpp"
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
  void testTransactionRejectsDuplicateTargetsAndRollsBackDiskFiles();
  void testRefactorPreviewDialogThemeRefreshAndDiagnosticsFocus();
  void testDynamicEditorRefactorMenusAndAvailability();
  void testPolyglotAndAssemblyToggleCommentEndToEnd();
  void testPolyglotAndAsmRefactorsUndoAndCParityEndToEnd();
  void testRefactorGenerateSubmenuAtomicUndoAndCommandPalette();
  void testDeclarativeActionInputSpecAndLiveLspAstMerge();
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

void TestRefactorEditorIntegration::testTransactionRejectsDuplicateTargetsAndRollsBackDiskFiles() {
  // 1. Duplicate DocumentEdit targeting the same open BufferEngine is rejected cleanly.
  BufferEngine engine;
  const std::string original = "int v = 1;\n";
  engine.load_text(original);
  const DocumentId docId = DocumentId::fromBuffer(123, QStringLiteral("/tmp/dup.cpp"));
  const DocumentRevision rev = DocumentRevision::fromVersion(engine.revision());

  DocumentEdit e1;
  e1.document = docId;
  e1.expectedRevision = rev;
  e1.edits.push_back(TextEdit{ByteRange{ByteOffset{8}, ByteOffset{9}}, QByteArrayLiteral("2")});

  RefactorPlan dupPlan;
  dupPlan.title = QStringLiteral("Duplicate target test");
  dupPlan.documents = {e1, e1};
  const auto dupRes = WorkspaceEditTransaction::applyToBuffer(dupPlan, docId, engine);
  QVERIFY(!dupRes.has_value());
  QCOMPARE(dupRes.error().code, RefactorErrorCode::InvalidEdits);
  QCOMPARE(engine.text(), original);

  // 2. Duplicate disk path in one plan is rejected cleanly without touching disk.
  QTemporaryDir tmpDir;
  QVERIFY(tmpDir.isValid());
  const QString fileA = tmpDir.filePath(QStringLiteral("a.cpp"));
  const QByteArray origA = QByteArrayLiteral("int a = 1;\n");
  {
    QFile f(fileA);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(origA);
  }
  DocumentEdit diskEditA;
  diskEditA.document = DocumentId::fromPath(fileA);
  diskEditA.expectedRevision = DocumentRevision::fromUtf8Bytes(origA);
  diskEditA.edits.push_back(
      TextEdit{ByteRange{ByteOffset{8}, ByteOffset{9}}, QByteArrayLiteral("9")});

  RefactorPlan dupDiskPlan;
  dupDiskPlan.documents = {diskEditA, diskEditA};
  const auto dupDiskRes = WorkspaceEditTransaction::apply(dupDiskPlan);
  QVERIFY(!dupDiskRes.has_value());
  QCOMPARE(dupDiskRes.error().code, RefactorErrorCode::InvalidEdits);
  {
    QFile f(fileA);
    QVERIFY(f.open(QIODevice::ReadOnly));
    QCOMPARE(f.readAll(), origA);
  }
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
    return RefactorMenuBuilder::findActionRecursive(&m, objName);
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

  // 4. Polyglot languages (.zig, .odin, .rs): Toggle Line Comment enabled; unregistered (.py) disabled.
  for (const QString& ext : {QStringLiteral("zig"), QStringLiteral("odin"), QStringLiteral("rs")}) {
    view.setCurrentFile(QStringLiteral("/tmp/demo.") + ext);
    view.setSourceCode(QStringLiteral("fn main() {}\n"));
    QMenu menu;
    EditorRefactorController::populateRefactorMenu(&menu, &view);
    QAction* act = findAction(menu, QStringLiteral("refactorAction_refactor.toggle_line_comment"));
    QVERIFY2(act != nullptr && act->isEnabled(), qPrintable(ext));
  }
  {
    view.setCurrentFile(QStringLiteral("/tmp/script.py"));
    view.setSourceCode(QStringLiteral("print('hi')\n"));
    QMenu menu;
    EditorRefactorController::populateRefactorMenu(&menu, &view);
    QAction* act = findAction(menu, QStringLiteral("refactorAction_toggle_line_comment"));
    QVERIFY(act != nullptr);
    QVERIFY(!act->isEnabled());
    QVERIFY(act->toolTip().contains(QStringLiteral("py"), Qt::CaseInsensitive));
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

  // 7. Dynamic Refactor menu refreshes cleanly on aboutToShow via populateRefactorMenu.
  QMenu dynamicRefactorMenu;
  QObject::connect(&dynamicRefactorMenu, &QMenu::aboutToShow, &dynamicRefactorMenu,
                   [&dynamicRefactorMenu, &view]() {
                     EditorRefactorController::populateRefactorMenu(&dynamicRefactorMenu, &view, &view);
                   });
  emit dynamicRefactorMenu.aboutToShow();
  QVERIFY(!dynamicRefactorMenu.actions().isEmpty());
}

void TestRefactorEditorIntegration::testPolyglotAndAssemblyToggleCommentEndToEnd() {
  QTemporaryDir cfgDir;
  QTemporaryDir wsDir;
  QVERIFY(cfgDir.isValid() && wsDir.isValid());
  const bool hadPrevCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
  const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
  auto& cfg = gridlock::core::ConfigManager::instance();
  const QString prevWs = cfg.workspacePath();
  auto restoreEnv = qScopeGuard([&]() {
    cfg.setWorkspace(prevWs);
    if (hadPrevCfg) {
      qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
    } else {
      qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    }
    cfg.loadConfig();
  });
  cfg.loadConfig();

  SourceCodeView view;
  view.resize(720, 320);

  // 1. Odin, Rust, and Zig: comment -> uncomment round-trip + single-step undo via EditorRefactorController.
  struct PolyglotSpec {
    QString filename;
    QString code;
    QString commented;
  };
  const std::vector<PolyglotSpec> polySpecs = {
      {
          QStringLiteral("kernel.odin"),
          QStringLiteral("  a := 1\n\n    b := 2\n"),
          QStringLiteral("  // a := 1\n\n  //   b := 2\n"),
      },
      {
          QStringLiteral("main.rs"),
          QStringLiteral("  let a = 1;\n\n    let b = 2;\n"),
          QStringLiteral("  // let a = 1;\n\n  //   let b = 2;\n"),
      },
      {
          QStringLiteral("main.zig"),
          QStringLiteral("  const a = 1;\n\n    const b = 2;\n"),
          QStringLiteral("  // const a = 1;\n\n  //   const b = 2;\n"),
      },
  };
  for (const auto& spec : polySpecs) {
    view.setCurrentFile(wsDir.filePath(spec.filename));
    view.setSourceCode(spec.code);
    view.setSelectionRange(1, 0, 3, 12);
    QVERIFY2(EditorRefactorController::toggleLineComment(&view), qPrintable(spec.filename));
    QCOMPARE(view.toPlainText(), spec.commented);

    // Single undo step restores original lines verbatim.
    view.undo();
    QCOMPARE(view.toPlainText(), spec.code);

    // Re-comment then toggle again to verify clean uncomment round-trip.
    view.setSelectionRange(1, 0, 3, 12);
    QVERIFY(EditorRefactorController::toggleLineComment(&view));
    QCOMPARE(view.toPlainText(), spec.commented);
    view.setSelectionRange(1, 0, 3, 15);
    QVERIFY(EditorRefactorController::toggleLineComment(&view));
    QCOMPARE(view.toPlainText(), spec.code);
  }

  // 2. x86_64 GAS `.s` (AT&T syntax): toggles `# `, uncomments `#foo` without space, single-step undo.
  {
    const QString x86Gas = QStringLiteral(".globl main\nmain:\n  movq %rdi, %rax\n  retq\n");
    view.setCurrentFile(wsDir.filePath(QStringLiteral("x86_kernel.s")));
    view.setSourceCode(x86Gas);
    view.setCursorPosition(3, 2);
    QVERIFY(EditorRefactorController::toggleLineComment(&view));
    QCOMPARE(view.toPlainText(), QStringLiteral(".globl main\nmain:\n  # movq %rdi, %rax\n  retq\n"));
    view.undo();
    QCOMPARE(view.toPlainText(), x86Gas);

    // Uncomment both `# foo` and `#foo` cleanly.
    view.setSourceCode(QStringLiteral(".globl main\n  #movq %rdi, %rax\n"));
    view.setCursorPosition(2, 2);
    QVERIFY(EditorRefactorController::toggleLineComment(&view));
    QCOMPARE(view.toPlainText(), QStringLiteral(".globl main\n  movq %rdi, %rax\n"));
  }

  // 3. AArch64 GAS `.s`: toggles `// ` and uncomments even on a 1-line buffer on x86_64 hosts.
  {
    const QString arm64Single = QStringLiteral("  stp x29, x30, [sp, #-16]!\n");
    view.setCurrentFile(wsDir.filePath(QStringLiteral("arm64_entry.s")));
    view.setSourceCode(arm64Single);
    view.setCursorPosition(1, 2);
    QVERIFY(EditorRefactorController::toggleLineComment(&view));
    QCOMPARE(view.toPlainText(), QStringLiteral("  // stp x29, x30, [sp, #-16]!\n"));
    // Second toggle must still recognize AArch64 inside the commented line and uncomment `// `.
    view.setCursorPosition(1, 2);
    QVERIFY(EditorRefactorController::toggleLineComment(&view));
    QCOMPARE(view.toPlainText(), arm64Single);
  }

  // 4. ARM32 GAS `.s`: toggles `@ ` and uncomments cleanly.
  {
    const QString arm32Code = QStringLiteral(".syntax unified\n.thumb\n  add r0, r0, #1\n  bx lr\n");
    view.setCurrentFile(wsDir.filePath(QStringLiteral("arm32_entry.s")));
    view.setSourceCode(arm32Code);
    view.setCursorPosition(3, 2);
    QVERIFY(EditorRefactorController::toggleLineComment(&view));
    QCOMPARE(view.toPlainText(), QStringLiteral(".syntax unified\n.thumb\n  @ add r0, r0, #1\n  bx lr\n"));
    view.setCursorPosition(3, 2);
    QVERIFY(EditorRefactorController::toggleLineComment(&view));
    QCOMPARE(view.toPlainText(), arm32Code);
  }

  // 5. Uppercase preprocessed `.S` resolves dialect-matching prefix (`#` x86_64, `//` AArch64).
  {
    const QString ppX86 = QStringLiteral("#include <asm/unistd.h>\n.globl f\nf:\n  movl $0, %eax\n");
    view.setCurrentFile(wsDir.filePath(QStringLiteral("syscall.S")));
    view.setSourceCode(ppX86);
    const RefactorContext ctx = EditorRefactorController::buildContext(&view);
    QVERIFY(ctx.language.preprocessed);
    view.setCursorPosition(4, 2);
    QVERIFY(EditorRefactorController::toggleLineComment(&view));
    QCOMPARE(view.toPlainText(),
             QStringLiteral("#include <asm/unistd.h>\n.globl f\nf:\n  # movl $0, %eax\n"));

    const QString ppArm64 = QStringLiteral("#define INC 1\n.globl f\nf:\n  add x0, x0, #INC\n");
    view.setCurrentFile(wsDir.filePath(QStringLiteral("syscall_arm64.S")));
    view.setSourceCode(ppArm64);
    view.setCursorPosition(4, 2);
    QVERIFY(EditorRefactorController::toggleLineComment(&view));
    QCOMPARE(view.toPlainText(),
             QStringLiteral("#define INC 1\n.globl f\nf:\n  // add x0, x0, #INC\n"));
  }

  // 6. `.nasm` continues toggling `; `.
  {
    const QString nasmCode = QStringLiteral("section .text\nglobal _start\n  mov rax, 0x10\n");
    view.setCurrentFile(wsDir.filePath(QStringLiteral("kernel.nasm")));
    view.setSourceCode(nasmCode);
    view.setCursorPosition(3, 2);
    QVERIFY(EditorRefactorController::toggleLineComment(&view));
    QCOMPARE(view.toPlainText(),
             QStringLiteral("section .text\nglobal _start\n  ; mov rax, 0x10\n"));
    view.setCursorPosition(3, 2);
    QVERIFY(EditorRefactorController::toggleLineComment(&view));
    QCOMPARE(view.toPlainText(), nasmCode);
  }

  // 7. Conflicting / ambiguous `.s` (mixing x86 AT&T `%rax` and AArch64 `stp x29, x30`) refuses mutation.
  {
    const QString conflict = QStringLiteral("  movq %rax, %rbx\n  stp x29, x30, [sp, #-16]!\n");
    view.setCurrentFile(wsDir.filePath(QStringLiteral("conflict.s")));
    view.setSourceCode(conflict);
    view.setCursorPosition(1, 2);
    QString status;
    QVERIFY(!EditorRefactorController::toggleLineComment(&view, &status));
    QVERIFY(!status.isEmpty());
    QCOMPARE(view.toPlainText(), conflict);

    QMenu menu;
    EditorRefactorController::populateRefactorMenu(&menu, &view);
    QAction* act = RefactorMenuBuilder::findActionRecursive(
        &menu, u"refactorAction_refactor.toggle_line_comment");
    QVERIFY(act != nullptr);
    QVERIFY(!act->isEnabled());
    QVERIFY(!act->toolTip().isEmpty());
  }

  // 8. Priority 2 workspace target triple resolves arch-neutral GAS `.s` without host assumptions.
  {
    cfg.setWorkspace(wsDir.path());
    gridlock::core::ToolchainWorkspaceSettings wsSettings;
    wsSettings.zigTargetTriple = QStringLiteral("aarch64-linux-gnu");
    QVERIFY(gridlock::core::ToolchainProjectDetector::saveWorkspaceSettings(wsDir.path(), wsSettings));

    const QString neutralGas = QStringLiteral(".text\n.globl boot\nboot:\n  nop\n");
    view.setCurrentFile(wsDir.filePath(QStringLiteral("boot.s")));
    view.setSourceCode(neutralGas);
    view.setCursorPosition(4, 2);
    QVERIFY(EditorRefactorController::toggleLineComment(&view));
    QCOMPARE(view.toPlainText(), QStringLiteral(".text\n.globl boot\nboot:\n  // nop\n"));
  }
}

void TestRefactorEditorIntegration::testPolyglotAndAsmRefactorsUndoAndCParityEndToEnd() {
  QTemporaryDir wsDir;
  QVERIFY(wsDir.isValid());
  SourceCodeView view;
  view.resize(720, 320);

  // 1. Rust Extract Local Variable (`let`) + Rename Local -> single-step undo restores verbatim.
  {
    const QString rsOrig = QStringLiteral("fn f(a: i32) -> i32 {\n    return a * 2 + 1;\n}\n");
    view.setCurrentFile(wsDir.filePath(QStringLiteral("lib.rs")));
    view.setSourceCode(rsOrig);
    view.setSelectionRange(2, 11, 2, 20);  // `a * 2 + 1`
    QVERIFY(EditorRefactorController::executeServiceAction(
        &view, u"refactor.extract_variable", ExtractVariableArgs{QStringLiteral("scaled")}, &view));
    QCOMPARE(view.toPlainText(),
             QStringLiteral("fn f(a: i32) -> i32 {\n    let scaled = a * 2 + 1;\n    return scaled;\n}\n"));
    view.undo();
    QCOMPARE(view.toPlainText(), rsOrig);
  }

  // 2. Zig Extract Constant (`const`) -> single-step undo; menu omits Block Comment.
  {
    const QString zigOrig = QStringLiteral("pub fn f(a: i32) i32 {\n    return a * 2 + 1;\n}\n");
    view.setCurrentFile(wsDir.filePath(QStringLiteral("main.zig")));
    view.setSourceCode(zigOrig);
    view.setSelectionRange(2, 11, 2, 20);
    QMenu zigMenu;
    EditorRefactorController::populateRefactorMenu(&zigMenu, &view);
    QVERIFY(RefactorMenuBuilder::findActionRecursive(
                &zigMenu, u"refactorAction_refactor.toggle_block_comment") == nullptr);
    QVERIFY(EditorRefactorController::executeServiceAction(
        &view, u"refactor.extract_variable", ExtractVariableArgs{QStringLiteral("scaled")}, &view));
    QCOMPARE(view.toPlainText(),
             QStringLiteral("pub fn f(a: i32) i32 {\n    const scaled = a * 2 + 1;\n    return scaled;\n}\n"));
    view.undo();
    QCOMPARE(view.toPlainText(), zigOrig);
  }

  // 3. Odin Extract `:=` (no semicolon) -> single-step undo.
  {
    const QString odinOrig = QStringLiteral("f :: proc(a: int) -> int {\n    return a * 2 + 1\n}\n");
    view.setCurrentFile(wsDir.filePath(QStringLiteral("main.odin")));
    view.setSourceCode(odinOrig);
    view.setSelectionRange(2, 11, 2, 20);
    QVERIFY(EditorRefactorController::executeServiceAction(
        &view, u"refactor.extract_variable", ExtractVariableArgs{QStringLiteral("scaled")}, &view));
    QCOMPARE(view.toPlainText(),
             QStringLiteral("f :: proc(a: int) -> int {\n    scaled := a * 2 + 1\n    return scaled\n}\n"));
    view.undo();
    QCOMPARE(view.toPlainText(), odinOrig);
  }

  // 4. ASM GAS `.s`: Rename Label + Extract Equate via resolved dialect + single-step undo;
  //    conflicting `.s` refuses cleanly with zero mutation.
  {
    const QString gasOrig = QStringLiteral(
        ".text\n.globl run\nrun:\n  movq $32, %rax\n  jmp done\ndone:\n  retq\n");
    view.setCurrentFile(wsDir.filePath(QStringLiteral("kernel.s")));
    view.setSourceCode(gasOrig);
    view.setSelectionRange(5, 6, 5, 10);  // `done`
    QVERIFY(EditorRefactorController::executeServiceAction(
        &view, u"refactor.rename_label", RenameArgs{QStringLiteral("finish")}, &view));
    QVERIFY(view.toPlainText().contains(QStringLiteral("jmp finish\nfinish:\n")));
    view.undo();
    QCOMPARE(view.toPlainText(), gasOrig);

    const QString conflict = QStringLiteral("  movq %rax, %rbx\n  stp x29, x30, [sp, #-16]!\n");
    view.setCurrentFile(wsDir.filePath(QStringLiteral("mixed.s")));
    view.setSourceCode(conflict);
    view.setCursorPosition(1, 2);
    QVERIFY(!EditorRefactorController::executeServiceAction(
        &view, u"refactor.rename_label", RenameArgs{QStringLiteral("ok")}, &view));
    QCOMPARE(view.toPlainText(), conflict);
  }

  // 5. Pure C parity: Toggle Comment + Extract Function (Prompt 652 for-loop + #include + const) + undo.
  {
    const QString cOrig = QStringLiteral(
        "#include \"c_calc.h\"\n"
        "\n"
        "int sum_vals(const int *vals, int count) {\n"
        "    int total = 0;\n"
        "    for (int i = 0; i < count; ++i) {\n"
        "        total += vals[i];\n"
        "    }\n"
        "    return total;\n"
        "}\n");
    view.setCurrentFile(wsDir.filePath(QStringLiteral("c_calc.c")));
    view.setSourceCode(cOrig);
    view.setCursorPosition(4, 4);
    QVERIFY(EditorRefactorController::toggleLineComment(&view));
    QVERIFY(view.toPlainText().contains(QStringLiteral("    // int total = 0;\n")));
    view.undo();
    QCOMPARE(view.toPlainText(), cOrig);

    view.setSelectionRange(5, 0, 7, 5);
    const RefactorContext cCtx = EditorRefactorController::buildContext(&view);
    const RefactorService cSvc(EditorRefactorController::sharedRegistry());
    const PlanResult cPlan = cSvc.planAction(
        cCtx, ExtractFunctionAction::kActionId, ExtractFunctionArgs{QStringLiteral("acc_vals")});
    QVERIFY2(cPlan.has_value(), qPrintable(cPlan.has_value() ? QString() : cPlan.error().message));
    QVERIFY(EditorRefactorController::applyPlanWithOptionalPreview(*cPlan, &view, nullptr, nullptr,
                                                                   false));
    const QString extracted = view.toPlainText();
    QVERIFY(extracted.indexOf(QStringLiteral("#include \"c_calc.h\"")) <
            extracted.indexOf(QStringLiteral("int acc_vals(")));
    QVERIFY(extracted.contains(QStringLiteral("const int* vals")));
    QVERIFY(extracted.contains(QStringLiteral("int count")));
    view.undo();
    QCOMPARE(view.toPlainText(), cOrig);

    // Verify LSP C rename + code-action availability parity when clangd reports capabilities.
    LspRefactorAdapter cAdapter;
    LspServerCapabilities cCaps;
    cCaps.initialized = true;
    cCaps.renameProvider = true;
    cCaps.codeActionProvider = true;
    cAdapter.setBackendAttached(true);
    cAdapter.setServerCapabilities(cCaps);
    QVERIFY(cAdapter.checkAvailability(LspRefactorOperation::Rename, cCtx).isAvailable());
    QVERIFY(cAdapter.checkAvailability(LspRefactorOperation::CodeAction, cCtx).isAvailable());
  }
}

void TestRefactorEditorIntegration::testRefactorGenerateSubmenuAtomicUndoAndCommandPalette() {
  QTemporaryDir tmpDir;
  QVERIFY(tmpDir.isValid());
  const QString hdrPath = tmpDir.filePath(QStringLiteral("Box.hpp"));
  const QString srcPath = tmpDir.filePath(QStringLiteral("Box.cpp"));

  const QString hdrContent = QStringLiteral(
      "#pragma once\n"
      "class Box {\n"
      " public:\n"
      "  int area(int scale = 1) const {\n"
      "    int prod = m_w * m_h;\n"
      "    return prod * scale;\n"
      "  }\n"
      " private:\n"
      "  int m_w = 2;\n"
      "  int m_h = 3;\n"
      "};\n");
  const QString srcContent = QStringLiteral("#include \"Box.hpp\"\n");

  {
    QFile hf(hdrPath);
    QVERIFY(hf.open(QIODevice::WriteOnly));
    hf.write(hdrContent.toUtf8());
    QFile sf(srcPath);
    QVERIFY(sf.open(QIODevice::WriteOnly));
    sf.write(srcContent.toUtf8());
  }

  auto findAction = [](QMenu& m, const QString& objName) -> QAction* {
    return RefactorMenuBuilder::findActionRecursive(&m, objName);
  };

  SourceCodeView hdrView;
  hdrView.resize(720, 320);
  hdrView.setCurrentFile(hdrPath);
  hdrView.setSourceCode(hdrContent);
  // Select `int prod = m_w * m_h;` on line 5 inside `Box::area`.
  hdrView.setSelectionRange(5, 4, 5, 25);

  // 1. C++ header with paired `.cpp`: all 5 Refactor/Generate entries present and enabled.
  QMenu cppMenu;
  EditorRefactorController::populateRefactorMenu(&cppMenu, &hdrView);
  QAction* extractAct = findAction(cppMenu, QStringLiteral("refactorAction_extract_function"));
  QAction* ctorAct = findAction(cppMenu, QStringLiteral("refactorAction_generate_constructor"));
  QAction* smAct = findAction(cppMenu, QStringLiteral("refactorAction_generate_special_members"));
  QAction* cmpAct = findAction(cppMenu, QStringLiteral("refactorAction_generate_comparison"));
  QAction* moveAct = findAction(cppMenu, QStringLiteral("refactorAction_move_header_source"));
  QVERIFY(extractAct && extractAct->isEnabled());
  QVERIFY(ctorAct && ctorAct->isEnabled());
  QVERIFY(smAct && smAct->isEnabled());
  QVERIFY(cmpAct && cmpAct->isEnabled());
  QVERIFY(moveAct && moveAct->isEnabled());

  // Read-only disables all 5 with explicit read-only tooltips.
  hdrView.setReadOnly(true);
  QMenu roMenu;
  EditorRefactorController::populateRefactorMenu(&roMenu, &hdrView);
  for (const QString& id : {QStringLiteral("refactorAction_extract_function"),
                            QStringLiteral("refactorAction_generate_constructor"),
                            QStringLiteral("refactorAction_generate_special_members"),
                            QStringLiteral("refactorAction_generate_comparison"),
                            QStringLiteral("refactorAction_move_header_source")}) {
    QAction* a = findAction(roMenu, id);
    QVERIFY2(a != nullptr && !a->isEnabled() &&
                 a->toolTip().contains(QStringLiteral("read-only"), Qt::CaseInsensitive),
             qPrintable(id));
  }
  hdrView.setReadOnly(false);

  // Non-C/C++ language (.zig) uses ZigRefactorProvider without leaking C++ class generators.
  SourceCodeView zigView;
  zigView.setCurrentFile(tmpDir.filePath(QStringLiteral("sample.zig")));
  zigView.setSourceCode(QStringLiteral("pub fn main() void {}\n"));
  QMenu zigMenu;
  EditorRefactorController::populateRefactorMenu(&zigMenu, &zigView);
  for (const QString& id : {QStringLiteral("refactorAction_generate_constructor"),
                            QStringLiteral("refactorAction_generate_special_members"),
                            QStringLiteral("refactorAction_generate_comparison"),
                            QStringLiteral("refactorAction_move_header_source")}) {
    QVERIFY2(findAction(zigMenu, id) == nullptr, qPrintable(id));
  }
  QAction* zigComment =
      findAction(zigMenu, QStringLiteral("refactorAction_refactor.toggle_line_comment"));
  QVERIFY(zigComment != nullptr && zigComment->isEnabled());

  // 2. Generator + multi-file HeaderSourceMover apply via WorkspaceEditTransaction with 1-step undo.
  const RefactorContext ctorCtx = EditorRefactorController::buildContext(&hdrView);
  const PlanResult ctorPlan = ConstructorGenerator::generate(ctorCtx);
  QVERIFY2(ctorPlan.has_value(), qPrintable(ctorPlan.has_value() ? QString() : ctorPlan.error().message));
  QVERIFY(EditorRefactorController::applyPlanWithOptionalPreview(*ctorPlan, &hdrView, nullptr,
                                                                 nullptr, false));
  QVERIFY(hdrView.toPlainText().contains(QStringLiteral("Box(int w, int h)")));
  hdrView.undo();
  QCOMPARE(hdrView.toPlainText(), hdrContent);

  // Multi-file `.hpp -> .cpp` move with both buffers open reverts cleanly in each buffer via 1 undo.
  SourceCodeView srcView;
  srcView.setCurrentFile(srcPath);
  srcView.setSourceCode(srcContent);
  gridlock::core::WorkspaceEditApplier::registerOpenBuffer(srcPath, &srcView.bufferEngine());
  auto unreg = qScopeGuard([&]() {
    gridlock::core::WorkspaceEditApplier::unregisterOpenBuffer(&srcView.bufferEngine());
  });

  const auto areaPos = static_cast<std::uint64_t>(hdrContent.toUtf8().indexOf("area("));
  const RefactorContext moveCtx = EditorRefactorController::buildContext(&hdrView);
  const DocumentSnapshot srcSnap =
      DocumentSnapshot::fromPieceTable(DocumentId::fromPath(srcPath), srcView.bufferEngine(),
                                       moveCtx.language);
  const PlanResult movePlan =
      HeaderSourceMover::moveToSource(moveCtx.document, srcSnap, ByteOffset{areaPos});
  QVERIFY2(movePlan.has_value(), qPrintable(movePlan.has_value() ? QString() : movePlan.error().message));
  QVERIFY(EditorRefactorController::applyPlanWithOptionalPreview(*movePlan, &hdrView, nullptr,
                                                                 nullptr, false));
  QVERIFY(hdrView.toPlainText().contains(QStringLiteral("  int area(int scale = 1) const;\n")));
  QVERIFY(srcView.toPlainText().contains(QStringLiteral("int Box::area(int scale) const {")));
  hdrView.undo();
  srcView.undo();
  QCOMPARE(hdrView.toPlainText(), hdrContent);
  QCOMPARE(srcView.toPlainText(), srcContent);

  // 3. Command Palette entries are registered, mount cleanly, and invoke safely offscreen.
  const QVector<RefactorCommandEntry> entries =
      EditorRefactorController::commandPaletteEntries([&zigView]() { return &zigView; }, &zigView);
  QCOMPARE(entries.size(), 10);
  QStringList titles;
  QVector<PaletteItem> paletteItems;
  for (const auto& entry : entries) {
    titles.append(entry.title);
    paletteItems.append(PaletteItem{PaletteItem::Category::Action, entry.title, entry.subtitle,
                                    entry.shortcutBadge, entry.callback});
  }
  QVERIFY(titles.contains(QStringLiteral("Refactor: Extract Function / Method")));
  QVERIFY(titles.contains(QStringLiteral("Generate: Constructor")));
  QVERIFY(titles.contains(QStringLiteral("Generate: Rule of 5 Special Members")));
  QVERIFY(titles.contains(QStringLiteral("Generate: Comparison Operators")));
  QVERIFY(titles.contains(QStringLiteral("Refactor: Move Definition Between Header and Source")));
  QVERIFY(titles.contains(QStringLiteral("Refactor: Code Actions...")));
  QVERIFY(titles.contains(QStringLiteral("Refactor: Rename Symbol")));
  QVERIFY(titles.contains(QStringLiteral("Refactor: Organize Imports")));
  QVERIFY(titles.contains(QStringLiteral("Refactor: Fix All")));
  QVERIFY(titles.contains(QStringLiteral("Format Document")));

  CommandPaletteDialog palette;
  palette.setItems(paletteItems);
  // Invoking each callback on an unsupported file reports status cleanly without crashing or blocking.
  for (const auto& entry : entries) {
    QVERIFY(static_cast<bool>(entry.callback));
    entry.callback();
  }
}

void TestRefactorEditorIntegration::testDeclarativeActionInputSpecAndLiveLspAstMerge() {
  // 1. Synthetic language provider with declarative ActionInputSpec works without touching EditorRefactorController.
  class FakeToyLanguageProvider final : public ILanguageRefactorProvider {
   public:
    FakeToyLanguageProvider() {
      ActionDescriptor desc;
      desc.id = QStringLiteral("toy.custom_op");
      desc.title = QStringLiteral("Toy Custom Replace...");
      desc.category = QStringLiteral("Convert");
      desc.requirement = AnalysisRequirement::SyntaxTree;
      desc.inputSpec = ActionInputSpec{ActionInputKind::CustomIdentifier,
                                       QStringLiteral("Toy Custom Replace"),
                                       QStringLiteral("Replacement token:"),
                                       QStringLiteral("toy_val"),
                                       QStringLiteral("toyCustomPrompt")};
      m_actions.push_back(std::make_shared<ScopedRefactorAction>(
          desc, QStringLiteral("toy"),
          [](const RefactorContext& ctx) {
            return ScopedRefactorAction::requireNonEmptySelection(ctx);
          },
          [](std::string_view, const RefactorContext& ctx, const ActionArguments& args,
             std::stop_token) -> PlanResult {
            const auto* c = std::get_if<CustomActionArgs>(&args);
            if (!c || c->payload.isEmpty()) {
              return std::unexpected(
                  RefactorError{RefactorErrorCode::InvalidArguments, QStringLiteral("Missing payload")});
            }
            DocumentEdit de{ctx.document.id, ctx.document.revision,
                            {TextEdit{ctx.selection, c->payload.toUtf8()}}};
            RefactorPlan plan;
            plan.title = QStringLiteral("Toy Replace");
            plan.description = QStringLiteral("Toy");
            plan.requiresPreview = false;
            plan.documents.push_back(std::move(de));
            return plan;
          }));
    }
    [[nodiscard]] QString languageId() const override { return QStringLiteral("toy"); }
    [[nodiscard]] QStringList supportedExtensions() const override {
      return {QStringLiteral("toy")};
    }
    [[nodiscard]] std::span<const std::shared_ptr<const IRefactorAction>> actions() const override {
      return m_actions;
    }

   private:
    std::vector<std::shared_ptr<const IRefactorAction>> m_actions;
  };

  RefactorRegistry toyReg;
  QVERIFY(toyReg.registerProvider(std::make_unique<FakeToyLanguageProvider>()));
  const ILanguageRefactorProvider* toyProv = toyReg.providerForLanguage(u"toy");
  QVERIFY(toyProv != nullptr && !toyProv->actions().empty());
  const ActionDescriptor toyDesc = toyProv->actions().front()->descriptor();

  // Verify declarative input -> ActionArguments conversion (CustomIdentifier, empty reject, ChangeSignature).
  const auto builtArgs =
      EditorRefactorController::buildArgumentsFromInput(toyDesc.inputSpec, QStringLiteral("  custom_val  "));
  QVERIFY(builtArgs.has_value());
  QCOMPARE(std::get<CustomActionArgs>(*builtArgs).payload, QStringLiteral("custom_val"));
  QVERIFY(!EditorRefactorController::buildArgumentsFromInput(toyDesc.inputSpec, QStringLiteral("   ")).has_value());

  ActionInputSpec sigSpec{ActionInputKind::ChangeSignature, QStringLiteral("Change Sig"),
                          QStringLiteral("Params:"), {}, QStringLiteral("sigDlg"), true};
  const auto sigBuilt = EditorRefactorController::buildArgumentsFromInput(
      sigSpec, QStringLiteral("b: i32, a: i32, c: i32 = 0"));
  QVERIFY(sigBuilt.has_value());
  const auto& sigArgs = std::get<ChangeSignatureArgs>(*sigBuilt);
  QCOMPARE(sigArgs.newParams.size(), 3u);
  QCOMPARE(sigArgs.newParams[0].originalIndex, -2);
  QCOMPARE(sigArgs.newParams[0].name, QStringLiteral("b"));
  QCOMPARE(sigArgs.newParams[2].defaultCallArg, QStringLiteral("0"));

  // Execute synthetic toy action via EditorRefactorController with zero controller special-casing.
  SourceCodeView toyView;
  toyView.setCurrentFile(QStringLiteral("/tmp/demo.toy"));
  toyView.setSourceCode(QStringLiteral("let x = OLD;\n"));
  toyView.setSelectionRange(1, 8, 1, 11);
  QVERIFY(EditorRefactorController::executeServiceAction(&toyView, u"toy.custom_op", *builtArgs,
                                                         nullptr, nullptr, &toyReg));
  QCOMPARE(toyView.toPlainText(), QStringLiteral("let x = custom_val;\n"));
  toyView.undo();
  QCOMPARE(toyView.toPlainText(), QStringLiteral("let x = OLD;\n"));

  // 2. Live [LSP] + [AST] merge on a Rust view drops overlapping Invert If and executes [AST] action.
  SourceCodeView rsView;
  rsView.setCurrentFile(QStringLiteral("/tmp/live_merge.rs"));
  const QString rsOrig = QStringLiteral("fn helper(ok: bool) -> i32 {\n    if ok { 1 } else { 2 }\n}\n");
  rsView.setSourceCode(rsOrig);
  rsView.setCursorPosition(2, 5);

  gridlock::core::LspCodeActionItem raInvert;
  raInvert.title = QStringLiteral("Invert if expression");
  raInvert.kind = QStringLiteral("refactor.rewrite");
  const auto merged = EditorRefactorController::mergeLiveLspAndAstActions(&rsView, {raInvert});
  bool hasLspInvert = false;
  bool hasAstInvert = false;
  std::optional<gridlock::core::LspCodeActionItem> cycleItem;
  for (const auto& item : merged) {
    if (item.title == QStringLiteral("[LSP] Invert if expression")) hasLspInvert = true;
    if (item.title.startsWith(QStringLiteral("[AST] ")) &&
        item.commandId == QStringLiteral("rust.invert_if")) {
      hasAstInvert = true;
    }
    if (item.commandId == rust::RustRefactorProvider::kCycleVisibilityActionId) {
      cycleItem = item;
    }
  }
  QVERIFY(hasLspInvert);
  QVERIFY(!hasAstInvert);
  QVERIFY(cycleItem.has_value());
  QVERIFY(cycleItem->title.startsWith(QStringLiteral("[AST] ")));

  // Clicking the merged [AST] item executes through SourceCodeView::applyCodeAction with 1-step undo.
  rsView.setCursorPosition(1, 3);
  QVERIFY(rsView.applyCodeAction(*cycleItem));
  QVERIFY2(rsView.toPlainText().startsWith(QStringLiteral("pub(crate) fn helper")),
           qPrintable(rsView.toPlainText()));
  rsView.undo();
  QCOMPARE(rsView.toPlainText(), rsOrig);
}

QTEST_MAIN(TestRefactorEditorIntegration)
#include "test_refactor_editor_integration.moc"
