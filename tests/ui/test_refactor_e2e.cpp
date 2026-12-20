/**
 * @file test_refactor_e2e.cpp
 * @brief End-to-end headless integration tests for the full GridLock refactoring suite
 *        (ExtractRefactorEngine, ConstructorGenerator, SpecialMembersGenerator,
 *        ComparisonOperatorGenerator, HeaderSourceMover, WorkspaceEditTransaction undo/redo,
 *        and Dark/Light smoke checks for FieldMethodPickerDialog, ExtractDialog, and
 *        RefactorPreviewDialog).
 */

#include <QByteArray>
#include <QComboBox>
#include <QFile>
#include <QLineEdit>
#include <QListWidget>
#include <QObject>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/lsp/WorkspaceEditApplier.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/refactor/ComparisonOperatorGenerator.hpp"
#include "core/refactor/ConstructorGenerator.hpp"
#include "core/refactor/ExtractRefactorEngine.hpp"
#include "core/refactor/HeaderSourceMover.hpp"
#include "core/refactor/RefactorValidator.hpp"
#include "core/refactor/SpecialMembersGenerator.hpp"
#include "core/refactor/WorkspaceEditTransaction.hpp"
#include "ui/dialogs/ExtractDialog.hpp"
#include "ui/dialogs/FieldMethodPickerDialog.hpp"
#include "ui/dialogs/RefactorPreviewDialog.hpp"
#include "ui/views/editor/EditorRefactorController.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

using namespace gridlock::core::managers;
using namespace gridlock::core::refactor;
using namespace gridlock::ui;

namespace {

void verifyNoUnreplacedArgs(const QString& text) {
  static const QRegularExpression kUnreplaced(QStringLiteral("%[0-9]+"));
  QVERIFY2(!kUnreplaced.match(text).hasMatch(), qPrintable(text.left(240)));
}

}  // namespace

class TestRefactorE2E final : public QObject {
  Q_OBJECT

 private slots:
  void testEndToEndExtractConstructorSpecialMembersComparisonUndoRedo();
  void testEndToEndHeaderSourceRoundTripAndStaleRevisionAbort();
  void testRefactorDialogsDarkAndLightThemeSmoke();
};

void TestRefactorE2E::testEndToEndExtractConstructorSpecialMembersComparisonUndoRedo() {
  QTemporaryDir tmpDir;
  QVERIFY(tmpDir.isValid());
  const QString hdrPath = tmpDir.filePath(QStringLiteral("Rect.hpp"));

  const QString original = QStringLiteral(
      "#pragma once\n"
      "#include <compare>\n"
      "class Rect {\n"
      " public:\n"
      "  int perimeter(int scale) const {\n"
      "    int sum = m_width + m_height;\n"
      "    return sum * 2 * scale;\n"
      "  }\n"
      " private:\n"
      "  int m_width = 1;\n"
      "  int m_height = 2;\n"
      "};\n");

  SourceCodeView view;
  view.resize(760, 360);
  view.setCurrentFile(hdrPath);
  view.setSourceCode(original);

  // 1. Extract Function / Method -> ExtractDialog -> plan -> apply -> single undo & redo.
  {
    view.setSelectionRange(6, 4, 6, 33);  // `int sum = m_width + m_height;`
    const RefactorContext ctx = EditorRefactorController::buildContext(&view);
    const auto analysis = ExtractRefactorEngine::analyze(ctx, {}, true);
    QVERIFY2(analysis.has_value(),
             qPrintable(analysis.has_value() ? QString() : analysis.error().message));

    ExtractDialog dlg(*analysis, QStringLiteral("halfPerimeter"));
    QVERIFY(dlg.isNameValid());
    const PlanResult plan = ExtractRefactorEngine::planExtract(ctx, dlg.extractOptions(), true);
    QVERIFY2(plan.has_value(), qPrintable(plan.has_value() ? QString() : plan.error().message));
    QVERIFY(EditorRefactorController::applyPlanWithOptionalPreview(*plan, &view, nullptr, nullptr,
                                                                   false));
    const QString extractedText = view.toPlainText();
    QVERIFY(extractedText.contains(QStringLiteral("halfPerimeter(")));
    QVERIFY(extractedText != original);

    view.undo();
    QCOMPARE(view.toPlainText(), original);
    view.redo();
    QCOMPARE(view.toPlainText(), extractedText);
    view.undo();
    QCOMPARE(view.toPlainText(), original);
  }

  // 2. Constructor Generator -> FieldMethodPickerDialog -> declaration-ordered init list -> undo.
  {
    view.setCursorPosition(10, 4);  // inside `class Rect`
    const RefactorContext ctx = EditorRefactorController::buildContext(&view);
    const auto cls = ConstructorGenerator::inspectEnclosingClass(ctx.document, ctx.selection.begin);
    QVERIFY(cls.has_value());

    FieldMethodPickerDialog picker(FieldMethodPickerDialog::forConstructor(*cls));
    ConstructorOptions opts;
    for (const QString& id : picker.selectedIds()) opts.selectedFieldNames.push_back(id);
    opts.markExplicit = picker.isOptionChecked(QStringLiteral("explicit"));

    const PlanResult plan = ConstructorGenerator::generate(ctx, opts);
    QVERIFY2(plan.has_value(), qPrintable(plan.has_value() ? QString() : plan.error().message));
    QVERIFY(EditorRefactorController::applyPlanWithOptionalPreview(*plan, &view, nullptr, nullptr,
                                                                   false));
    const QString after = view.toPlainText();
    QVERIFY(after.contains(QStringLiteral("Rect(int width, int height)")));
    QVERIFY(after.contains(QStringLiteral(": m_width(width), m_height(height)")));

    view.undo();
    QCOMPARE(view.toPlainText(), original);
  }

  // 3. Rule of 5 Special Members (Default, Delete, Stub) -> apply -> single undo each.
  for (const SpecialMemberMode mode :
       {SpecialMemberMode::Default, SpecialMemberMode::Delete, SpecialMemberMode::Stub}) {
    view.setCursorPosition(10, 4);
    const RefactorContext ctx = EditorRefactorController::buildContext(&view);
    SpecialMembersOptions opts;
    opts.mode = mode;
    const PlanResult plan = SpecialMembersGenerator::generate(ctx, opts);
    QVERIFY2(plan.has_value(), qPrintable(plan.has_value() ? QString() : plan.error().message));
    QVERIFY(EditorRefactorController::applyPlanWithOptionalPreview(*plan, &view, nullptr, nullptr,
                                                                   false));
    const QString after = view.toPlainText();
    if (mode == SpecialMemberMode::Default) {
      QVERIFY(after.contains(QStringLiteral("~Rect() = default;")));
      QVERIFY(after.contains(QStringLiteral("Rect(Rect&&) noexcept = default;")));
    } else if (mode == SpecialMemberMode::Delete) {
      QVERIFY(after.contains(QStringLiteral("~Rect() = delete;")));
    } else {
      QVERIFY(after.contains(QStringLiteral("return *this;")));
    }

    view.undo();
    QCOMPARE(view.toPlainText(), original);
  }

  // 4. Comparison Operators (C++23 defaulted `<=>` and pre-C++20 member-wise `==`/`!=`) -> undo.
  {
    view.setCursorPosition(10, 4);
    RefactorContext ctx23 = EditorRefactorController::buildContext(&view);
    ctx23.language.standard = QStringLiteral("c++23");
    const PlanResult plan23 = ComparisonOperatorGenerator::generate(ctx23);
    QVERIFY2(plan23.has_value(),
             qPrintable(plan23.has_value() ? QString() : plan23.error().message));
    QVERIFY(EditorRefactorController::applyPlanWithOptionalPreview(*plan23, &view, nullptr, nullptr,
                                                                   false));
    QVERIFY(view.toPlainText().contains(QStringLiteral("auto operator<=>(const Rect&) const = default;")));
    view.undo();
    QCOMPARE(view.toPlainText(), original);

    RefactorContext ctx17 = EditorRefactorController::buildContext(&view);
    ctx17.language.standard = QStringLiteral("c++17");
    const PlanResult plan17 = ComparisonOperatorGenerator::generate(ctx17);
    QVERIFY2(plan17.has_value(),
             qPrintable(plan17.has_value() ? QString() : plan17.error().message));
    QVERIFY(EditorRefactorController::applyPlanWithOptionalPreview(*plan17, &view, nullptr, nullptr,
                                                                   false));
    const QString after17 = view.toPlainText();
    QVERIFY(after17.contains(QStringLiteral("m_width == other.m_width")));
    QVERIFY(after17.contains(QStringLiteral("bool operator!=(const Rect& other) const")));
    view.undo();
    QCOMPARE(view.toPlainText(), original);
  }
}

void TestRefactorE2E::testEndToEndHeaderSourceRoundTripAndStaleRevisionAbort() {
  QTemporaryDir tmpDir;
  QVERIFY(tmpDir.isValid());
  const QString hdrPath = tmpDir.filePath(QStringLiteral("Shape.hpp"));
  const QString srcPath = tmpDir.filePath(QStringLiteral("Shape.cpp"));

  const QString hdrOrig = QStringLiteral(
      "#pragma once\n"
      "class Shape {\n"
      " public:\n"
      "  virtual double area(double scale = 1.0) const noexcept override {\n"
      "    return m_area * scale;\n"
      "  }\n"
      " private:\n"
      "  double m_area = 4.0;\n"
      "};\n");
  const QString srcOrig = QStringLiteral("#include \"Shape.hpp\"\n");

  SourceCodeView hdrView;
  hdrView.setCurrentFile(hdrPath);
  hdrView.setSourceCode(hdrOrig);
  SourceCodeView srcView;
  srcView.setCurrentFile(srcPath);
  srcView.setSourceCode(srcOrig);

  gridlock::core::WorkspaceEditApplier::registerOpenBuffer(hdrPath, &hdrView.bufferEngine());
  gridlock::core::WorkspaceEditApplier::registerOpenBuffer(srcPath, &srcView.bufferEngine());
  auto unreg = qScopeGuard([&]() {
    gridlock::core::WorkspaceEditApplier::unregisterOpenBuffer(&hdrView.bufferEngine());
    gridlock::core::WorkspaceEditApplier::unregisterOpenBuffer(&srcView.bufferEngine());
  });

  // 1. Move `.hpp -> .cpp` via HeaderSourceMover and verify preview + synced apply.
  const auto areaOffset = static_cast<std::uint64_t>(hdrOrig.toUtf8().indexOf("area("));
  const RefactorContext hCtx = EditorRefactorController::buildContext(&hdrView);
  const DocumentSnapshot sSnap = DocumentSnapshot::fromPieceTable(
      DocumentId::fromPath(srcPath), srcView.bufferEngine(), hCtx.language);
  const PlanResult toSrc =
      HeaderSourceMover::moveToSource(hCtx.document, sSnap, ByteOffset{areaOffset});
  QVERIFY2(toSrc.has_value(), qPrintable(toSrc.has_value() ? QString() : toSrc.error().message));

  // Verify RefactorPreviewDialog renders both affected files cleanly.
  const RefactorValidator::SnapshotLookup previewLookup =
      [&](const DocumentId& id) -> std::optional<DocumentSnapshot> {
    if (id == hCtx.document.id) return hCtx.document;
    if (id == sSnap.id) return sSnap;
    return std::nullopt;
  };
  RefactorPreviewDialog previewDlg(*toSrc, previewLookup);
  QCOMPARE(previewDlg.affectedFileCount(), 2);

  QVERIFY(EditorRefactorController::applyPlanWithOptionalPreview(*toSrc, &hdrView, nullptr, nullptr,
                                                                 false));
  QVERIFY(hdrView.toPlainText().contains(
      QStringLiteral("  virtual double area(double scale = 1.0) const noexcept override;\n")));
  QVERIFY(srcView.toPlainText().contains(
      QStringLiteral("double Shape::area(double scale) const noexcept {\n")));

  // 2. Move back `.cpp -> .hpp` and confirm both files return to original content verbatim.
  const auto srcOffset =
      static_cast<std::uint64_t>(srcView.toPlainText().toUtf8().indexOf("Shape::area"));
  const RefactorContext hCtx2 = EditorRefactorController::buildContext(&hdrView);
  const RefactorContext sCtx2 = EditorRefactorController::buildContext(&srcView);
  const PlanResult toHdr =
      HeaderSourceMover::moveToHeader(hCtx2.document, sCtx2.document, ByteOffset{srcOffset});
  QVERIFY2(toHdr.has_value(), qPrintable(toHdr.has_value() ? QString() : toHdr.error().message));
  QVERIFY(EditorRefactorController::applyPlanWithOptionalPreview(*toHdr, &srcView, nullptr, nullptr,
                                                                 false));
  QCOMPARE(hdrView.toPlainText(), hdrOrig);
  QCOMPARE(srcView.toPlainText(), srcOrig);

  // 3. Stale revision aborts with zero partial mutation to either buffer.
  const RefactorContext hCtx3 = EditorRefactorController::buildContext(&hdrView);
  const DocumentSnapshot sSnap3 = DocumentSnapshot::fromPieceTable(
      DocumentId::fromPath(srcPath), srcView.bufferEngine(), hCtx3.language);
  const PlanResult stalePlan =
      HeaderSourceMover::moveToSource(hCtx3.document, sSnap3, ByteOffset{areaOffset});
  QVERIFY(stalePlan.has_value());

  hdrView.bufferEngine().replace_range(0, 0, "// mutated\n");
  const QString mutatedHdr = hdrView.toPlainText();
  const QString untouchedSrc = srcView.toPlainText();
  QVERIFY(!EditorRefactorController::applyPlanWithOptionalPreview(*stalePlan, &hdrView, nullptr,
                                                                  nullptr, false));
  QCOMPARE(hdrView.toPlainText(), mutatedHdr);
  QCOMPARE(srcView.toPlainText(), untouchedSrc);
}

void TestRefactorE2E::testRefactorDialogsDarkAndLightThemeSmoke() {
  const bool origDark = ThemeManager::instance().isDarkMode();
  auto restoreMode = qScopeGuard([origDark]() { ThemeManager::instance().setDarkMode(origDark); });

  EnclosingClassContext cls;
  cls.className = QStringLiteral("Vector3");
  ClassFieldInfo f;
  f.type = QStringLiteral("double");
  f.name = QStringLiteral("x");
  cls.fields = {f};

  ExtractAnalysis analysis;
  analysis.isMethod = true;
  analysis.enclosingClassName = QStringLiteral("Vector3");
  analysis.returnType = QStringLiteral("double");

  RefactorPlan samplePlan;
  samplePlan.title = QStringLiteral("Smoke Preview");
  samplePlan.requiresPreview = true;

  FieldMethodPickerDialog picker(FieldMethodPickerDialog::forConstructor(cls));
  ExtractDialog extractDlg(analysis, QStringLiteral("lengthSq"));
  RefactorPreviewDialog previewDlg(samplePlan, {});

  picker.show();
  extractDlg.show();
  previewDlg.show();
  QCoreApplication::processEvents();

  // Verify non-zero geometry and accessible names.
  QVERIFY(picker.width() > 0 && picker.height() > 0);
  QVERIFY(extractDlg.width() > 0 && extractDlg.height() > 0);
  QVERIFY(previewDlg.width() > 0 && previewDlg.height() > 0);
  QVERIFY(!picker.acceptButton()->accessibleName().isEmpty());
  QVERIFY(!picker.selectAllButton()->accessibleName().isEmpty());
  QVERIFY(!extractDlg.nameEdit()->accessibleName().isEmpty());
  QVERIFY(!extractDlg.acceptButton()->accessibleName().isEmpty());
  QVERIFY(!previewDlg.applyButton()->accessibleName().isEmpty());

  ThemeManager::instance().setDarkMode(true);
  QCoreApplication::processEvents();
  const QString pickerDark = picker.styleSheet();
  const QString extractDark = extractDlg.styleSheet();
  const QString previewDark = previewDlg.styleSheet();
  const QString previewHtmlDark = previewDlg.diffPreviewHtml();
  verifyNoUnreplacedArgs(pickerDark);
  verifyNoUnreplacedArgs(extractDark);
  verifyNoUnreplacedArgs(previewDark);
  verifyNoUnreplacedArgs(previewHtmlDark);

  ThemeManager::instance().setDarkMode(false);
  QCoreApplication::processEvents();
  const QString pickerLight = picker.styleSheet();
  const QString extractLight = extractDlg.styleSheet();
  const QString previewLight = previewDlg.styleSheet();
  const QString previewHtmlLight = previewDlg.diffPreviewHtml();
  verifyNoUnreplacedArgs(pickerLight);
  verifyNoUnreplacedArgs(extractLight);
  verifyNoUnreplacedArgs(previewLight);
  verifyNoUnreplacedArgs(previewHtmlLight);

  QVERIFY(pickerDark != pickerLight);
  QVERIFY(extractDark != extractLight);
  QVERIFY(previewDark != previewLight);
  QVERIFY(previewHtmlDark != previewHtmlLight);
  QVERIFY(previewDark.contains(QStringLiteral(":focus")));
  QVERIFY(previewLight.contains(QStringLiteral(":focus")));
}

QTEST_MAIN(TestRefactorE2E)
#include "test_refactor_e2e.moc"
