/**
 * @file test_extract_refactor_engine.cpp
 * @brief Headless unit tests for ExtractRefactorEngine (free functions, class/struct methods,
 *        parameter/return-type inference, invalid selection rejection, UTF-8/CRLF, and undo).
 */

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QtTest/QtTest>

#include "core/editor/BufferEngine.hpp"
#include "core/refactor/ExtractRefactorEngine.hpp"
#include "core/refactor/RefactorRegistry.hpp"
#include "core/refactor/RefactorService.hpp"
#include "core/refactor/RefactorValidator.hpp"
#include "core/refactor/WorkspaceEditTransaction.hpp"
#include "core/refactor/languages/BuiltinRefactorProviders.hpp"

using namespace gridlock::core::editor;
using namespace gridlock::core::refactor;

namespace {

RefactorContext makeContext(const QString& path,
                            const QByteArray& utf8,
                            const QString& langId,
                            ByteRange selection,
                            bool readOnly = false) {
  LanguageContext lang;
  lang.languageId = langId;
  const DocumentId id = DocumentId::fromPath(path);
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  return RefactorContext{
      .document = DocumentSnapshot::fromUtf8(id, rev, utf8, lang),
      .language = lang,
      .selection = selection,
      .readOnly = readOnly,
  };
}

ByteRange rangeOf(const QByteArray& src, const QByteArray& needle) {
  const qsizetype pos = src.indexOf(needle);
  Q_ASSERT(pos >= 0);
  return ByteRange{ByteOffset{static_cast<std::uint64_t>(pos)},
                   ByteOffset{static_cast<std::uint64_t>(pos + needle.size())}};
}

}  // namespace

class TestExtractRefactorEngine final : public QObject {
  Q_OBJECT

 private slots:
  void testFreeFunctionReadOnlyAndMutatedParameters();
  void testReturnTypeInferenceLiveOutVoidAndDirectReturn();
  void testClassMethodExtractionInlineAndOutOfLineNoRedundantMemberParams();
  void testInvalidSelectionsUtf8AndCrlfPreservation();
  void testRefactorServiceAndSingleUndoTransactionIntegration();
};

void TestExtractRefactorEngine::testFreeFunctionReadOnlyAndMutatedParameters() {
  const QByteArray src = QByteArrayLiteral(
      "void process(const std::string& label, int factor, int& outCount) {\n"
      "  int localTmp = factor * 2;\n"
      "  outCount += static_cast<int>(label.size()) + localTmp;\n"
      "}\n");
  const QByteArray sel = QByteArrayLiteral(
      "  int localTmp = factor * 2;\n"
      "  outCount += static_cast<int>(label.size()) + localTmp;\n");

  const RefactorContext ctx =
      makeContext(QStringLiteral("/tmp/proc.cpp"), src, QStringLiteral("cpp"), rangeOf(src, sel));
  ExtractOptions opts;
  opts.functionName = QStringLiteral("accumulateLabel");

  const auto analysis = ExtractRefactorEngine::analyze(ctx, opts, true);
  QVERIFY2(analysis.has_value(), qPrintable(analysis.has_value() ? QString() : analysis.error().message));
  QCOMPARE(analysis->isMethod, false);
  QCOMPARE(analysis->returnType, QStringLiteral("void"));
  QCOMPARE(analysis->parameters.size(), size_t{3});
  // `factor` (trivial read-only) -> `int`; `outCount` (enclosing ref mutated) -> `int&`;
  // `label` (non-trivial read-only) -> `const std::string&`.
  QCOMPARE(analysis->parameters[0].name, QStringLiteral("factor"));
  QCOMPARE(analysis->parameters[0].signatureType, QStringLiteral("int"));
  QCOMPARE(analysis->parameters[0].mutated, false);
  QCOMPARE(analysis->parameters[1].name, QStringLiteral("outCount"));
  QCOMPARE(analysis->parameters[1].signatureType, QStringLiteral("int&"));
  QCOMPARE(analysis->parameters[1].mutated, true);
  QCOMPARE(analysis->parameters[2].name, QStringLiteral("label"));
  QCOMPARE(analysis->parameters[2].signatureType, QStringLiteral("const std::string&"));
  QCOMPARE(analysis->parameters[2].mutated, false);

  const PlanResult plan = ExtractRefactorEngine::planExtract(ctx, opts, true);
  QVERIFY2(plan.has_value(), qPrintable(plan.has_value() ? QString() : plan.error().message));
  QVERIFY(plan->requiresPreview);
  const auto applied = RefactorValidator::applyDocumentEdit(plan->documents.front(), ctx.document);
  QVERIFY(applied.has_value());
  QVERIFY(applied->contains(
      "void accumulateLabel(int factor, int& outCount, const std::string& label) {\n"));
  QVERIFY(applied->contains("  accumulateLabel(factor, outCount, label);\n"));

  // C mode passes mutated outer variables via pointer (`int*`) and rewrites call/body uses.
  const QByteArray cSrc = QByteArrayLiteral(
      "void bump(int step, int* unused) {\n"
      "  int a = 0;\n"
      "  int b = 0;\n"
      "  a += step;\n"
      "  b += step;\n"
      "}\n");
  const QByteArray cSel = QByteArrayLiteral("  a += step;\n  b += step;\n");
  const RefactorContext cCtx =
      makeContext(QStringLiteral("/tmp/bump.c"), cSrc, QStringLiteral("c"), rangeOf(cSrc, cSel));
  ExtractOptions cOpts;
  cOpts.functionName = QStringLiteral("bumpBoth");
  const PlanResult cPlan = ExtractRefactorEngine::planExtract(cCtx, cOpts, false);
  QVERIFY2(cPlan.has_value(), qPrintable(cPlan.has_value() ? QString() : cPlan.error().message));
  const auto cApplied = RefactorValidator::applyDocumentEdit(cPlan->documents.front(), cCtx.document);
  QVERIFY(cApplied.has_value());
  QVERIFY(cApplied->contains("void bumpBoth(int* a, int step, int* b) {\n"));
  QVERIFY(cApplied->contains("  bumpBoth(&a, step, &b);\n"));
  QVERIFY(cApplied->contains("  (*a) += step;\n"));
}

void TestExtractRefactorEngine::testReturnTypeInferenceLiveOutVoidAndDirectReturn() {
  // 1. Single live-out variable declared inside selection -> returns type and declares at call site.
  {
    const QByteArray src = QByteArrayLiteral(
        "int run(int x, int y) {\n"
        "  int sum = x + y;\n"
        "  return sum * 2;\n"
        "}\n");
    const QByteArray sel = QByteArrayLiteral("  int sum = x + y;\n");
    const RefactorContext ctx =
        makeContext(QStringLiteral("/tmp/r1.cpp"), src, QStringLiteral("cpp"), rangeOf(src, sel));
    const PlanResult plan =
        ExtractRefactorEngine::planExtract(ctx, ExtractOptions{QStringLiteral("computeSum")}, true);
    QVERIFY(plan.has_value());
    const auto applied = RefactorValidator::applyDocumentEdit(plan->documents.front(), ctx.document);
    QVERIFY(applied.has_value());
    QVERIFY(applied->contains("int computeSum(int x, int y) {\n"));
    QVERIFY(applied->contains("  return sum;\n"));
    QVERIFY(applied->contains("  int sum = computeSum(x, y);\n"));
  }

  // 2. Single modified live-out variable declared before selection -> returns type and assigns.
  {
    const QByteArray src = QByteArrayLiteral(
        "int run(int x, int y) {\n"
        "  int total = 0;\n"
        "  total = x * y;\n"
        "  return total;\n"
        "}\n");
    const QByteArray sel = QByteArrayLiteral("  total = x * y;\n");
    const RefactorContext ctx =
        makeContext(QStringLiteral("/tmp/r2.cpp"), src, QStringLiteral("cpp"), rangeOf(src, sel));
    const PlanResult plan = ExtractRefactorEngine::planExtract(
        ctx, ExtractOptions{QStringLiteral("computeTotal")}, true);
    QVERIFY(plan.has_value());
    const auto applied = RefactorValidator::applyDocumentEdit(plan->documents.front(), ctx.document);
    QVERIFY(applied.has_value());
    QVERIFY(applied->contains("int computeTotal(int x, int y) {\n"));
    QVERIFY(applied->contains("  return total;\n"));
    QVERIFY(applied->contains("  total = computeTotal(x, y);\n"));
  }

  // 3. Direct `return <expr>;` propagates enclosing function return type.
  {
    const QByteArray src = QByteArrayLiteral(
        "double ratio(double num, double den) {\n"
        "  return num / den;\n"
        "}\n");
    const QByteArray sel = QByteArrayLiteral("  return num / den;\n");
    const RefactorContext ctx =
        makeContext(QStringLiteral("/tmp/r3.cpp"), src, QStringLiteral("cpp"), rangeOf(src, sel));
    const PlanResult plan = ExtractRefactorEngine::planExtract(
        ctx, ExtractOptions{QStringLiteral("computeRatio")}, true);
    QVERIFY(plan.has_value());
    const auto applied = RefactorValidator::applyDocumentEdit(plan->documents.front(), ctx.document);
    QVERIFY(applied.has_value());
    QVERIFY(applied->contains("double computeRatio(double num, double den) {\n"));
    QVERIFY(applied->contains("  return computeRatio(num, den);\n"));
  }

  // 4. Side-effect-only selection -> void return type.
  {
    const QByteArray src = QByteArrayLiteral(
        "void logStep(int step) {\n"
        "  sink(step);\n"
        "}\n");
    const QByteArray sel = QByteArrayLiteral("  sink(step);\n");
    const RefactorContext ctx =
        makeContext(QStringLiteral("/tmp/r4.cpp"), src, QStringLiteral("cpp"), rangeOf(src, sel));
    const PlanResult plan =
        ExtractRefactorEngine::planExtract(ctx, ExtractOptions{QStringLiteral("emitLog")}, true);
    QVERIFY(plan.has_value());
    const auto applied = RefactorValidator::applyDocumentEdit(plan->documents.front(), ctx.document);
    QVERIFY(applied.has_value());
    QVERIFY(applied->contains("void emitLog(int step) {\n"));
    QVERIFY(applied->contains("  emitLog(step);\n"));
  }
}

void TestExtractRefactorEngine::testClassMethodExtractionInlineAndOutOfLineNoRedundantMemberParams() {
  // 1. Inline const method accessing member fields (`m_scale`, `this->m_bias`) -> zero member params.
  {
    const QByteArray src = QByteArrayLiteral(
        "class Solver {\n"
        " public:\n"
        "  double evaluate(double x) const {\n"
        "    double scaled = x * m_scale + this->m_bias;\n"
        "    return scaled;\n"
        "  }\n"
        " private:\n"
        "  double m_scale = 2.0;\n"
        "  double m_bias = 1.0;\n"
        "};\n");
    const QByteArray sel = QByteArrayLiteral("    double scaled = x * m_scale + this->m_bias;\n");
    const RefactorContext ctx =
        makeContext(QStringLiteral("/tmp/solver.hpp"), src, QStringLiteral("cpp"), rangeOf(src, sel));
    ExtractOptions opts{QStringLiteral("scaleValue"), ExtractPlacement::InlineMethod};
    const auto analysis = ExtractRefactorEngine::analyze(ctx, opts, true);
    QVERIFY(analysis.has_value());
    QVERIFY(analysis->isMethod);
    QVERIFY(analysis->isConstMethod);
    QCOMPARE(analysis->enclosingClassName, QStringLiteral("Solver"));
    QCOMPARE(analysis->parameters.size(), size_t{1});
    QCOMPARE(analysis->parameters[0].name, QStringLiteral("x"));

    const PlanResult plan = ExtractRefactorEngine::planExtract(ctx, opts, true);
    QVERIFY(plan.has_value());
    const auto applied = RefactorValidator::applyDocumentEdit(plan->documents.front(), ctx.document);
    QVERIFY(applied.has_value());
    QVERIFY(applied->contains("  double scaleValue(double x) const {\n"));
    QVERIFY(applied->contains("    double scaled = scaleValue(x);\n"));
    QVERIFY(!applied->contains("scaleValue(x,"));
    QVERIFY(!applied->contains("double m_scale)"));
    QVERIFY(!applied->contains("double m_bias)"));
  }

  // 2. Out-of-line method: inserts declaration in class body and qualified definition above method.
  {
    const QByteArray src = QByteArrayLiteral(
        "class Grid {\n"
        " public:\n"
        "  void advance(int dt);\n"
        " private:\n"
        "  int m_tick = 0;\n"
        "};\n\n"
        "void Grid::advance(int dt) {\n"
        "  m_tick += dt;\n"
        "}\n");
    const QByteArray sel = QByteArrayLiteral("  m_tick += dt;\n");
    const RefactorContext ctx =
        makeContext(QStringLiteral("/tmp/grid.cpp"), src, QStringLiteral("cpp"), rangeOf(src, sel));
    ExtractOptions opts{QStringLiteral("applyTick"), ExtractPlacement::Auto};
    const PlanResult plan = ExtractRefactorEngine::planExtract(ctx, opts, true);
    QVERIFY2(plan.has_value(), qPrintable(plan.has_value() ? QString() : plan.error().message));
    const auto applied = RefactorValidator::applyDocumentEdit(plan->documents.front(), ctx.document);
    QVERIFY(applied.has_value());
    QVERIFY(applied->contains("  void applyTick(int dt);\n};"));
    QVERIFY(applied->contains("void Grid::applyTick(int dt) {\n"));
    QVERIFY(applied->contains("  applyTick(dt);\n"));
  }
}

void TestExtractRefactorEngine::testInvalidSelectionsUtf8AndCrlfPreservation() {
  const QByteArray base = QByteArrayLiteral("int f(int x) {\n  if (x > 0) {\n    return x;\n  }\n  return 0;\n}\n");

  // Empty selection rejected.
  QCOMPARE(ExtractRefactorEngine::checkAvailability(
               makeContext(QStringLiteral("/tmp/a.cpp"), base, QStringLiteral("cpp"),
                           ByteRange{ByteOffset{15}, ByteOffset{15}}))
               .state,
           AvailabilityState::InvalidSelection);

  // Inverted selection rejected.
  QCOMPARE(ExtractRefactorEngine::checkAvailability(
               makeContext(QStringLiteral("/tmp/a.cpp"), base, QStringLiteral("cpp"),
                           ByteRange{ByteOffset{30}, ByteOffset{20}}))
               .state,
           AvailabilityState::InvalidSelection);

  // Unbalanced brace slice rejected.
  const QByteArray unbal = QByteArrayLiteral("  if (x > 0) {\n    return x;\n");
  const auto unbalPlan = ExtractRefactorEngine::planExtract(
      makeContext(QStringLiteral("/tmp/a.cpp"), base, QStringLiteral("cpp"), rangeOf(base, unbal)),
      ExtractOptions{QStringLiteral("badSlice")}, true);
  QVERIFY(!unbalPlan.has_value());
  QCOMPARE(unbalPlan.error().code, RefactorErrorCode::InvalidEdits);

  // Invalid identifier name rejected.
  const QByteArray goodSel = QByteArrayLiteral("  return 0;\n");
  const auto badName = ExtractRefactorEngine::planExtract(
      makeContext(QStringLiteral("/tmp/a.cpp"), base, QStringLiteral("cpp"), rangeOf(base, goodSel)),
      ExtractOptions{QStringLiteral("class")}, true);
  QVERIFY(!badName.has_value());
  QCOMPARE(badName.error().code, RefactorErrorCode::InvalidArguments);

  // Mid-UTF-8 byte boundary rejected; valid UTF-8 + CRLF preserved verbatim.
  const QByteArray crlfUtf8 = QByteArrayLiteral(
      "int f(int x) {\r\n"
      "  // \xCE\xB1-step\r\n"
      "  int y = x + 1;\r\n"
      "  return y;\r\n"
      "}\r\n");
  const qsizetype alphaPos = crlfUtf8.indexOf("\xCE\xB1");
  QVERIFY(alphaPos > 0);
  QCOMPARE(ExtractRefactorEngine::checkAvailability(
               makeContext(QStringLiteral("/tmp/u.cpp"), crlfUtf8, QStringLiteral("cpp"),
                           ByteRange{ByteOffset{static_cast<std::uint64_t>(alphaPos + 1)},
                                     ByteOffset{static_cast<std::uint64_t>(alphaPos + 6)}}))
               .state,
           AvailabilityState::InvalidSelection);

  const QByteArray crlfSel = QByteArrayLiteral("  // \xCE\xB1-step\r\n  int y = x + 1;\r\n");
  const RefactorContext crlfCtx = makeContext(
      QStringLiteral("/tmp/u.cpp"), crlfUtf8, QStringLiteral("cpp"), rangeOf(crlfUtf8, crlfSel));
  const PlanResult crlfPlan = ExtractRefactorEngine::planExtract(
      crlfCtx, ExtractOptions{QStringLiteral("stepAlpha")}, true);
  QVERIFY2(crlfPlan.has_value(), qPrintable(crlfPlan.has_value() ? QString() : crlfPlan.error().message));
  const auto crlfApplied =
      RefactorValidator::applyDocumentEdit(crlfPlan->documents.front(), crlfCtx.document);
  QVERIFY(crlfApplied.has_value());
  QVERIFY(crlfApplied->contains("\r\n"));
  QVERIFY(!crlfApplied->contains("\n\n"));
  QVERIFY(crlfApplied->contains("// \xCE\xB1-step\r\n"));
}

void TestExtractRefactorEngine::testRefactorServiceAndSingleUndoTransactionIntegration() {
  RefactorRegistry registry;
  registerBuiltinRefactorProviders(registry);
  const RefactorService svc(registry);

  BufferEngine engine;
  const std::string original = "int calc(int a, int b) {\n  int res = a + b;\n  return res;\n}\n";
  engine.load_text(original);

  const DocumentId docId = DocumentId::fromBuffer(77, QStringLiteral("/tmp/calc.cpp"));
  LanguageContext lang;
  lang.languageId = QStringLiteral("cpp");
  const QByteArray origBytes(original.data(), static_cast<qsizetype>(original.size()));
  RefactorContext ctx{
      .document = DocumentSnapshot::fromPieceTable(docId, engine, lang),
      .language = lang,
      .selection = rangeOf(origBytes, QByteArrayLiteral("  int res = a + b;\n")),
      .readOnly = false,
  };

  QVERIFY(svc.checkAvailability(ctx, ExtractFunctionAction::kActionId).isAvailable());
  const PlanResult planned =
      svc.planAction(ctx, ExtractFunctionAction::kActionId,
                     ExtractFunctionArgs{QStringLiteral("addPair")});
  QVERIFY2(planned.has_value(), qPrintable(planned.has_value() ? QString() : planned.error().message));

  const auto tx = WorkspaceEditTransaction::applyToBuffer(*planned, docId, engine);
  QVERIFY2(tx.has_value(), qPrintable(tx.has_value() ? QString() : tx.error().message));
  QVERIFY(engine.text().find("int addPair(int a, int b)") != std::string::npos);
  QVERIFY(engine.text().find("int res = addPair(a, b);") != std::string::npos);

  QVERIFY(engine.undo());
  QCOMPARE(engine.text(), original);
}

QTEST_MAIN(TestExtractRefactorEngine)
#include "test_extract_refactor_engine.moc"
