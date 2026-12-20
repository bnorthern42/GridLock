/**
 * @file test_comparison_operator_generator.cpp
 * @brief Headless unit tests for ComparisonOperatorGenerator (C++20/23 defaulted `operator<=>`
 *        and `operator==`, pre-C++20 member-wise `operator==`/`operator!=`, duplicate skipping,
 *        indentation, CRLF preservation, and invalid-context rejection).
 */

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QtTest/QtTest>

#include "core/editor/BufferEngine.hpp"
#include "core/refactor/ComparisonOperatorGenerator.hpp"
#include "core/refactor/RefactorValidator.hpp"
#include "core/refactor/WorkspaceEditTransaction.hpp"

using namespace gridlock::core::editor;
using namespace gridlock::core::refactor;

namespace {

RefactorContext makeContext(const QString& path,
                            const QByteArray& utf8,
                            std::uint64_t cursorByte,
                            const QString& standard = QStringLiteral("c++23"),
                            bool readOnly = false) {
  LanguageContext lang;
  lang.languageId = QStringLiteral("cpp");
  lang.standard = standard;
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

class TestComparisonOperatorGenerator final : public QObject {
  Q_OBJECT

 private slots:
  void testCpp20AndCpp23DefaultedSpaceshipAndEquality();
  void testPreCpp20MemberWiseEqualityAndInequality();
  void testSkipsAlreadyDeclaredOperatorsAndRejectsInvalidContexts();
  void testIndentationCrlfAndUndoTransaction();
};

void TestComparisonOperatorGenerator::testCpp20AndCpp23DefaultedSpaceshipAndEquality() {
  QVERIFY(ComparisonOperatorGenerator::isCpp20OrLater(QStringLiteral("c++20")));
  QVERIFY(ComparisonOperatorGenerator::isCpp20OrLater(QStringLiteral("c++23")));
  QVERIFY(ComparisonOperatorGenerator::isCpp20OrLater(QStringLiteral("gnu++20")));
  QVERIFY(ComparisonOperatorGenerator::isCpp20OrLater(QStringLiteral("c++2a")));
  QVERIFY(!ComparisonOperatorGenerator::isCpp20OrLater(QStringLiteral("c++17")));
  QVERIFY(!ComparisonOperatorGenerator::isCpp20OrLater(QStringLiteral("c++14")));
  QVERIFY(!ComparisonOperatorGenerator::isCpp20OrLater(QStringLiteral("c++11")));
  QVERIFY(!ComparisonOperatorGenerator::isCpp20OrLater(QStringLiteral("c++98")));

  // 1. C++20 default emits `operator<=>` and notes missing `#include <compare>`.
  const QByteArray noIncludeSrc = QByteArrayLiteral(
      "struct Point {\n"
      "  int x = 0;\n"
      "  int y = 0;\n"
      "};\n");
  const auto cursor = static_cast<std::uint64_t>(noIncludeSrc.indexOf("int x"));
  const RefactorContext ctx20 =
      makeContext(QStringLiteral("/tmp/point.hpp"), noIncludeSrc, cursor, QStringLiteral("c++20"));

  const PlanResult plan20 = ComparisonOperatorGenerator::generate(ctx20);
  QVERIFY2(plan20.has_value(), qPrintable(plan20.has_value() ? QString() : plan20.error().message));
  const auto applied20 =
      RefactorValidator::applyDocumentEdit(plan20->documents.front(), ctx20.document);
  QVERIFY(applied20.has_value());
  QVERIFY(applied20->contains("  auto operator<=>(const Point&) const = default;\n"));
  QVERIFY(!plan20->diagnostics.empty());
  QVERIFY(plan20->diagnostics.front().contains(QStringLiteral("<compare>")));

  // 2. C++23 with `#include <compare>` and both `==` and `<=>` emits both without missing-include note.
  const QByteArray withIncludeSrc = QByteArrayLiteral(
      "#include <compare>\n"
      "class Key {\n"
      " public:\n"
      "  Key() = default;\n"
      " private:\n"
      "  int m_id = 0;\n"
      "};\n");
  const auto keyCursor = static_cast<std::uint64_t>(withIncludeSrc.indexOf("int m_id"));
  const RefactorContext ctx23 = makeContext(QStringLiteral("/tmp/key.hpp"), withIncludeSrc,
                                            keyCursor, QStringLiteral("c++23"));

  ComparisonOperatorOptions bothOpts;
  bothOpts.operators = {ComparisonOperatorKind::Equal, ComparisonOperatorKind::Spaceship};
  const PlanResult plan23 = ComparisonOperatorGenerator::generate(ctx23, bothOpts);
  QVERIFY2(plan23.has_value(), qPrintable(plan23.has_value() ? QString() : plan23.error().message));
  const auto applied23 =
      RefactorValidator::applyDocumentEdit(plan23->documents.front(), ctx23.document);
  QVERIFY(applied23.has_value());
  QVERIFY(applied23->contains("  bool operator==(const Key&) const = default;\n"));
  QVERIFY(applied23->contains("  auto operator<=>(const Key&) const = default;\n"));
  QVERIFY(plan23->diagnostics.empty());
}

void TestComparisonOperatorGenerator::testPreCpp20MemberWiseEqualityAndInequality() {
  const QByteArray src = QByteArrayLiteral(
      "class Record {\n"
      " public:\n"
      "  static int s_count;\n"
      "  constexpr static int kVersion = 1;\n"
      " private:\n"
      "  int m_id = 0;\n"
      "  std::string m_label;\n"
      "  double m_score = 0.0;\n"
      "};\n");
  const auto cursor = static_cast<std::uint64_t>(src.indexOf("std::string m_label"));
  const RefactorContext ctx17 =
      makeContext(QStringLiteral("/tmp/rec.hpp"), src, cursor, QStringLiteral("c++17"));

  // Default pre-C++20: all non-static fields in declaration order + operator!=.
  {
    const PlanResult plan = ComparisonOperatorGenerator::generate(ctx17);
    QVERIFY2(plan.has_value(), qPrintable(plan.has_value() ? QString() : plan.error().message));
    const auto applied =
        RefactorValidator::applyDocumentEdit(plan->documents.front(), ctx17.document);
    QVERIFY(applied.has_value());
    QVERIFY(applied->contains("  bool operator==(const Record& other) const {\n"
                              "    return m_id == other.m_id &&\n"
                              "           m_label == other.m_label &&\n"
                              "           m_score == other.m_score;\n"
                              "  }\n"));
    QVERIFY(applied->contains(
        "  bool operator!=(const Record& other) const { return !(*this == other); }\n"));
    QVERIFY(!applied->contains("s_count == other.s_count"));
    QVERIFY(!applied->contains("kVersion == other.kVersion"));
  }

  // Selected subset of fields in declaration order (even if passed reversed).
  {
    ComparisonOperatorOptions subsetOpts;
    subsetOpts.selectedFieldNames = {QStringLiteral("m_score"), QStringLiteral("m_id")};
    const PlanResult plan = ComparisonOperatorGenerator::generate(ctx17, subsetOpts);
    QVERIFY2(plan.has_value(), qPrintable(plan.has_value() ? QString() : plan.error().message));
    const auto applied =
        RefactorValidator::applyDocumentEdit(plan->documents.front(), ctx17.document);
    QVERIFY(applied.has_value());
    QVERIFY(applied->contains("    return m_id == other.m_id &&\n"
                              "           m_score == other.m_score;\n"));
    QVERIFY(!applied->contains("m_label == other.m_label"));
  }

  // Unknown field name returns InvalidArguments.
  {
    ComparisonOperatorOptions badOpts;
    badOpts.selectedFieldNames = {QStringLiteral("m_missing")};
    const PlanResult bad = ComparisonOperatorGenerator::generate(ctx17, badOpts);
    QVERIFY(!bad.has_value());
    QCOMPARE(bad.error().code, RefactorErrorCode::InvalidArguments);
  }
}

void TestComparisonOperatorGenerator::testSkipsAlreadyDeclaredOperatorsAndRejectsInvalidContexts() {
  const QByteArray src = QByteArrayLiteral(
      "class Metric {\n"
      " public:\n"
      "  bool operator==(int raw) const { return m_val == raw; }\n"
      "  bool operator==(const Metric& other) const { return m_val == other.m_val; }\n"
      " private:\n"
      "  int m_val = 0;\n"
      "};\n");
  const auto cursor = static_cast<std::uint64_t>(src.indexOf("int m_val"));
  const RefactorContext ctx17 =
      makeContext(QStringLiteral("/tmp/metric.hpp"), src, cursor, QStringLiteral("c++17"));

  const auto existing =
      ComparisonOperatorGenerator::detectExisting(ctx17.document, ctx17.selection.begin);
  QVERIFY(existing.has_value());
  QVERIFY(existing->hasEqual);
  QVERIFY(!existing->hasNotEqual);
  QVERIFY(!existing->hasSpaceship);

  // Pre-C++20 default skips existing `operator==` and emits only `operator!=`.
  const PlanResult plan = ComparisonOperatorGenerator::generate(ctx17);
  QVERIFY2(plan.has_value(), qPrintable(plan.has_value() ? QString() : plan.error().message));
  const auto applied =
      RefactorValidator::applyDocumentEdit(plan->documents.front(), ctx17.document);
  QVERIFY(applied.has_value());
  QCOMPARE(applied->count("operator==(const Metric&"), 1);
  QVERIFY(applied->contains(
      "  bool operator!=(const Metric& other) const { return !(*this == other); }\n"));

  // Hidden-friend `operator<=>` is detected as existing too.
  const QByteArray friendSrc = QByteArrayLiteral(
      "#include <compare>\n"
      "struct Node {\n"
      "  int id = 0;\n"
      "  friend auto operator<=>(const Node&, const Node&) = default;\n"
      "};\n");
  const auto friendCursor = static_cast<std::uint64_t>(friendSrc.indexOf("int id"));
  const RefactorContext friendCtx = makeContext(QStringLiteral("/tmp/node.hpp"), friendSrc,
                                                friendCursor, QStringLiteral("c++20"));
  const auto friendExisting =
      ComparisonOperatorGenerator::detectExisting(friendCtx.document, friendCtx.selection.begin);
  QVERIFY(friendExisting.has_value());
  QVERIFY(friendExisting->hasSpaceship);

  // Requesting only already-declared `operator<=>` returns SemanticConflict.
  const PlanResult dupPlan = ComparisonOperatorGenerator::generate(friendCtx);
  QVERIFY(!dupPlan.has_value());
  QCOMPARE(dupPlan.error().code, RefactorErrorCode::SemanticConflict);

  // Outside any class/struct returns InvalidEdits.
  const QByteArray nonClass = QByteArrayLiteral("int main() { return 0; }\n");
  const PlanResult bad = ComparisonOperatorGenerator::generate(
      makeContext(QStringLiteral("/tmp/m.cpp"), nonClass, 12, QStringLiteral("c++20")));
  QVERIFY(!bad.has_value());
  QCOMPARE(bad.error().code, RefactorErrorCode::InvalidEdits);

  // Read-only context returns Unsupported.
  const PlanResult ro = ComparisonOperatorGenerator::generate(
      makeContext(QStringLiteral("/tmp/metric.hpp"), src, cursor, QStringLiteral("c++17"), true));
  QVERIFY(!ro.has_value());
  QCOMPARE(ro.error().code, RefactorErrorCode::Unsupported);
}

void TestComparisonOperatorGenerator::testIndentationCrlfAndUndoTransaction() {
  const QByteArray crlfSrc = QByteArrayLiteral(
      "  struct Coord {\r\n"
      "    int row = 0;\r\n"
      "    int col = 0;\r\n"
      "  };\r\n");
  const auto cursor = static_cast<std::uint64_t>(crlfSrc.indexOf("int row"));
  const RefactorContext ctx =
      makeContext(QStringLiteral("/tmp/coord.hpp"), crlfSrc, cursor, QStringLiteral("c++17"));

  const PlanResult plan = ComparisonOperatorGenerator::generate(ctx);
  QVERIFY2(plan.has_value(), qPrintable(plan.has_value() ? QString() : plan.error().message));
  const auto applied = RefactorValidator::applyDocumentEdit(plan->documents.front(), ctx.document);
  QVERIFY(applied.has_value());
  QVERIFY(applied->contains("    bool operator==(const Coord& other) const {\r\n"
                            "      return row == other.row &&\r\n"
                            "             col == other.col;\r\n"
                            "    }\r\n"));
  QVERIFY(applied->contains(
      "    bool operator!=(const Coord& other) const { return !(*this == other); }\r\n"));

  // Single-step undo through WorkspaceEditTransaction.
  BufferEngine engine;
  const std::string original = "#include <compare>\nstruct Cell { int x; };\n";
  engine.load_text(original);
  const DocumentId docId = DocumentId::fromBuffer(91, QStringLiteral("/tmp/cell.hpp"));
  LanguageContext lang;
  lang.languageId = QStringLiteral("cpp");
  lang.standard = QStringLiteral("c++23");
  RefactorContext txCtx{
      .document = DocumentSnapshot::fromPieceTable(docId, engine, lang),
      .language = lang,
      .selection = ByteRange{ByteOffset{34}, ByteOffset{34}},
      .readOnly = false,
  };
  const PlanResult txPlan = ComparisonOperatorGenerator::generate(txCtx);
  QVERIFY(txPlan.has_value());
  const auto tx = WorkspaceEditTransaction::applyToBuffer(*txPlan, docId, engine);
  QVERIFY(tx.has_value());
  QVERIFY(engine.undo());
  QCOMPARE(engine.text(), original);
}

QTEST_MAIN(TestComparisonOperatorGenerator)
#include "test_comparison_operator_generator.moc"
