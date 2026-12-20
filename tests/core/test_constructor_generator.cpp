/**
 * @file test_constructor_generator.cpp
 * @brief Headless unit tests for ConstructorGenerator (explicit specifier, declaration-order
 *        member initializers, prefix stripping, static exclusion, CRLF, and error handling).
 */

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QtTest/QtTest>

#include "core/editor/BufferEngine.hpp"
#include "core/refactor/ConstructorGenerator.hpp"
#include "core/refactor/RefactorValidator.hpp"
#include "core/refactor/WorkspaceEditTransaction.hpp"

using namespace gridlock::core::editor;
using namespace gridlock::core::refactor;

namespace {

RefactorContext makeContext(const QString& path,
                            const QByteArray& utf8,
                            std::uint64_t cursorByte,
                            bool readOnly = false) {
  LanguageContext lang;
  lang.languageId = QStringLiteral("cpp");
  const DocumentId id = DocumentId::fromPath(path);
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  return RefactorContext{
      .document = DocumentSnapshot::fromUtf8(id, rev, utf8, lang),
      .language = lang,
      .selection = ByteRange{ByteOffset{cursorByte}, ByteOffset{cursorByte}},
      .readOnly = readOnly,
  };
}

}  // namespace

class TestConstructorGenerator final : public QObject {
  Q_OBJECT

 private slots:
  void testSingleFieldExplicitOnAndOff();
  void testMultiFieldDeclarationOrderRegardlessOfSelectionOrder();
  void testPrefixStrippingStaticExclusionAndCrlfPreservation();
  void testInvalidCursorContextAndUndoableApply();
};

void TestConstructorGenerator::testSingleFieldExplicitOnAndOff() {
  const QByteArray src = QByteArrayLiteral(
      "class Widget {\n"
      " public:\n"
      "  int id() const { return m_id; }\n"
      " private:\n"
      "  int m_id = 0;\n"
      "};\n");
  const auto cursor = static_cast<std::uint64_t>(src.indexOf("int m_id"));
  const RefactorContext ctx = makeContext(QStringLiteral("/tmp/widget.hpp"), src, cursor);

  // Default for single-argument constructor is `explicit`.
  const PlanResult defaultPlan = ConstructorGenerator::generate(ctx);
  QVERIFY2(defaultPlan.has_value(),
           qPrintable(defaultPlan.has_value() ? QString() : defaultPlan.error().message));
  const auto defaultApplied =
      RefactorValidator::applyDocumentEdit(defaultPlan->documents.front(), ctx.document);
  QVERIFY(defaultApplied.has_value());
  QVERIFY(defaultApplied->contains("  explicit Widget(int id)\n      : m_id(id) {}\n"));

  // Configurable `explicit` off.
  ConstructorOptions nonExplicitOpts;
  nonExplicitOpts.markExplicit = false;
  const PlanResult nonExplicitPlan = ConstructorGenerator::generate(ctx, nonExplicitOpts);
  QVERIFY(nonExplicitPlan.has_value());
  const auto nonExplicitApplied =
      RefactorValidator::applyDocumentEdit(nonExplicitPlan->documents.front(), ctx.document);
  QVERIFY(nonExplicitApplied.has_value());
  QVERIFY(nonExplicitApplied->contains("  Widget(int id)\n      : m_id(id) {}\n"));
  QVERIFY(!nonExplicitApplied->contains("explicit Widget"));
}

void TestConstructorGenerator::testMultiFieldDeclarationOrderRegardlessOfSelectionOrder() {
  const QByteArray src = QByteArrayLiteral(
      "class Particle {\n"
      " public:\n"
      "  void step();\n"
      " private:\n"
      "  std::string m_name;\n"
      "  double mass_ = 1.0;\n"
      "  int _rank;\n"
      "};\n");
  const auto cursor = static_cast<std::uint64_t>(src.indexOf("double mass_"));
  const RefactorContext ctx = makeContext(QStringLiteral("/tmp/particle.hpp"), src, cursor);

  // Select fields intentionally out of declaration order (`_rank`, `m_name`, `mass_`).
  ConstructorOptions opts;
  opts.selectedFieldNames = {QStringLiteral("_rank"), QStringLiteral("m_name"),
                             QStringLiteral("mass_")};
  opts.nonTrivialPassMode = NonTrivialPassMode::ValueWithMove;
  const PlanResult plan = ConstructorGenerator::generate(ctx, opts);
  QVERIFY2(plan.has_value(), qPrintable(plan.has_value() ? QString() : plan.error().message));
  const auto applied = RefactorValidator::applyDocumentEdit(plan->documents.front(), ctx.document);
  QVERIFY(applied.has_value());
  // Must emit in strict declaration order (`m_name`, `mass_`, `_rank`) to avoid -Wreorder.
  QVERIFY(applied->contains("  Particle(std::string name, double mass, int rank)\n"
                            "      : m_name(std::move(name)), mass_(mass), _rank(rank) {}\n"));

  // Also test ConstReference passing mode for non-trivial types with explicit forced true.
  opts.nonTrivialPassMode = NonTrivialPassMode::ConstReference;
  opts.markExplicit = true;
  const PlanResult crefPlan = ConstructorGenerator::generate(ctx, opts);
  QVERIFY(crefPlan.has_value());
  const auto crefApplied =
      RefactorValidator::applyDocumentEdit(crefPlan->documents.front(), ctx.document);
  QVERIFY(crefApplied.has_value());
  QVERIFY(crefApplied->contains(
      "  explicit Particle(const std::string& name, double mass, int rank)\n"
      "      : m_name(name), mass_(mass), _rank(rank) {}\n"));
}

void TestConstructorGenerator::testPrefixStrippingStaticExclusionAndCrlfPreservation() {
  QCOMPARE(ConstructorGenerator::parameterNameForField(QStringLiteral("m_foo")),
           QStringLiteral("foo"));
  QCOMPARE(ConstructorGenerator::parameterNameForField(QStringLiteral("bar_")),
           QStringLiteral("bar"));
  QCOMPARE(ConstructorGenerator::parameterNameForField(QStringLiteral("_baz")),
           QStringLiteral("baz"));
  QCOMPARE(ConstructorGenerator::parameterNameForField(QStringLiteral("m_class")),
           QStringLiteral("m_class"));  // Never strip into a C++ keyword.

  const QByteArray crlfSrc = QByteArrayLiteral(
      "  struct MeshConfig {\r\n"
      "    static int s_instances;\r\n"
      "    static constexpr int kMaxDims = 3;\r\n"
      "    constexpr double kTol = 1e-9;\r\n"
      "    int m_nx = 64;\r\n"
      "    std::string label_{\"grid\"};\r\n"
      "    void validate() const;\r\n"
      "  };\r\n");
  const auto cursor = static_cast<std::uint64_t>(crlfSrc.indexOf("int m_nx"));
  const RefactorContext ctx = makeContext(QStringLiteral("/tmp/mesh.hpp"), crlfSrc, cursor);

  const auto inspected = ConstructorGenerator::inspectEnclosingClass(ctx.document, ctx.selection.begin);
  QVERIFY2(inspected.has_value(),
           qPrintable(inspected.has_value() ? QString() : inspected.error().message));
  QCOMPARE(inspected->className, QStringLiteral("MeshConfig"));
  QCOMPARE(inspected->isStruct, true);
  QCOMPARE(inspected->fields.size(), size_t{2});
  QCOMPARE(inspected->fields[0].name, QStringLiteral("m_nx"));
  QCOMPARE(inspected->fields[0].hasDefaultInitializer, true);
  QCOMPARE(inspected->fields[1].name, QStringLiteral("label_"));
  QCOMPARE(inspected->fields[1].hasDefaultInitializer, true);

  const PlanResult plan = ConstructorGenerator::generate(ctx);
  QVERIFY(plan.has_value());
  const auto applied = RefactorValidator::applyDocumentEdit(plan->documents.front(), ctx.document);
  QVERIFY(applied.has_value());
  QVERIFY(applied->contains(
      "    MeshConfig(int nx, std::string label)\r\n"
      "        : m_nx(nx), label_(std::move(label)) {}\r\n"));
  QVERIFY(!applied->contains("s_instances("));
  QVERIFY(!applied->contains("kMaxDims("));
  QVERIFY(!applied->contains("kTol("));
  // Ensure CRLF was preserved everywhere we inserted.
  const qsizetype ctorIdx = applied->indexOf("MeshConfig(");
  QVERIFY(ctorIdx >= 0);
  const QByteArray ctorChunk = applied->mid(ctorIdx, 100);
  QVERIFY(ctorChunk.contains("\r\n"));
}

void TestConstructorGenerator::testInvalidCursorContextAndUndoableApply() {
  const QByteArray freeFnSrc = QByteArrayLiteral("int main() { return 0; }\n");
  const RefactorContext badCtx = makeContext(QStringLiteral("/tmp/main.cpp"), freeFnSrc, 14);
  const PlanResult badPlan = ConstructorGenerator::generate(badCtx);
  QVERIFY(!badPlan.has_value());
  QCOMPARE(badPlan.error().code, RefactorErrorCode::InvalidEdits);

  // Unknown field name rejected cleanly.
  const QByteArray clsSrc = QByteArrayLiteral("class Box {\n  int m_w;\n};\n");
  const RefactorContext clsCtx = makeContext(QStringLiteral("/tmp/box.hpp"), clsSrc, 14);
  ConstructorOptions badFieldOpts;
  badFieldOpts.selectedFieldNames = {QStringLiteral("m_nonexistent")};
  const PlanResult badField = ConstructorGenerator::generate(clsCtx, badFieldOpts);
  QVERIFY(!badField.has_value());
  QCOMPARE(badField.error().code, RefactorErrorCode::InvalidArguments);

  // Transaction apply + single undo restores original buffer verbatim.
  BufferEngine engine;
  const std::string original = "class Box {\n  int m_w;\n};\n";
  engine.load_text(original);
  const DocumentId docId = DocumentId::fromBuffer(55, QStringLiteral("/tmp/box.hpp"));
  LanguageContext lang;
  lang.languageId = QStringLiteral("cpp");
  RefactorContext txCtx{
      .document = DocumentSnapshot::fromPieceTable(docId, engine, lang),
      .language = lang,
      .selection = ByteRange{ByteOffset{14}, ByteOffset{14}},
      .readOnly = false,
  };
  const PlanResult plan = ConstructorGenerator::generate(txCtx);
  QVERIFY(plan.has_value());
  const auto tx = WorkspaceEditTransaction::applyToBuffer(*plan, docId, engine);
  QVERIFY(tx.has_value());
  QVERIFY(engine.text().find("explicit Box(int w)") != std::string::npos);
  QVERIFY(engine.undo());
  QCOMPARE(engine.text(), original);
}

QTEST_MAIN(TestConstructorGenerator)
#include "test_constructor_generator.moc"
