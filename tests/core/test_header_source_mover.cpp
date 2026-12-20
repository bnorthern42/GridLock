/**
 * @file test_header_source_mover.cpp
 * @brief Headless unit tests for HeaderSourceMover (.hpp <-> .cpp synchronized moves,
 *        qualifiers/default arguments, template rejection, stale snapshots, and CRLF).
 */

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QtTest/QtTest>

#include "core/refactor/HeaderSourceMover.hpp"
#include "core/refactor/RefactorValidator.hpp"

using namespace gridlock::core::refactor;

namespace {

DocumentSnapshot makeSnapshot(const QString& path, const QByteArray& utf8, std::uint64_t ver = 1) {
  LanguageContext lang;
  lang.languageId = QStringLiteral("cpp");
  lang.standard = QStringLiteral("c++23");
  return DocumentSnapshot::fromUtf8(DocumentId::fromPath(path),
                                    DocumentRevision::fromVersion(ver), utf8, lang);
}

}  // namespace

class TestHeaderSourceMover final : public QObject {
  Q_OBJECT

 private slots:
  void testMoveVirtualMethodWithDefaultArgHeaderToSourceAndBack();
  void testMoveInlineFreeFunctionAndExplicitCtorWithNamespace();
  void testRejectsTemplatesStaleSnapshotsAndReadOnly();
  void testPreservesCrlfAndValidatesMultiDocumentPlan();
};

void TestHeaderSourceMover::testMoveVirtualMethodWithDefaultArgHeaderToSourceAndBack() {
  const QByteArray headerSrc = QByteArrayLiteral(
      "#pragma once\n"
      "#include <string>\n"
      "\n"
      "class Widget {\n"
      " public:\n"
      "  virtual int compute(int scale = 2, const std::string& tag = \"ok\") const noexcept override {\n"
      "    return m_base * scale + static_cast<int>(tag.size());\n"
      "  }\n"
      "\n"
      " private:\n"
      "  int m_base = 1;\n"
      "};\n");
  const QByteArray sourceSrc = QByteArrayLiteral("#include \"Widget.hpp\"\n");

  const DocumentSnapshot headerSnap = makeSnapshot(QStringLiteral("/tmp/Widget.hpp"), headerSrc);
  const DocumentSnapshot sourceSnap = makeSnapshot(QStringLiteral("/tmp/Widget.cpp"), sourceSrc);

  // 1. Move `.hpp -> .cpp`.
  const auto cursor = static_cast<std::uint64_t>(headerSrc.indexOf("compute("));
  const PlanResult toSrcPlan =
      HeaderSourceMover::moveToSource(headerSnap, sourceSnap, ByteOffset{cursor});
  QVERIFY2(toSrcPlan.has_value(),
           qPrintable(toSrcPlan.has_value() ? QString() : toSrcPlan.error().message));
  QCOMPARE(toSrcPlan->documents.size(), size_t{2});
  QVERIFY(RefactorValidator::validatePlan(*toSrcPlan, {headerSnap, sourceSnap}).has_value());

  const auto newHeader =
      RefactorValidator::applyDocumentEdit(toSrcPlan->documents[0], headerSnap);
  const auto newSource =
      RefactorValidator::applyDocumentEdit(toSrcPlan->documents[1], sourceSnap);
  QVERIFY(newHeader.has_value());
  QVERIFY(newSource.has_value());

  // Header preserves `virtual`, default args, `const`, `noexcept`, `override`, and ends with `;`.
  QVERIFY(newHeader->contains(
      "  virtual int compute(int scale = 2, const std::string& tag = \"ok\") const noexcept override;\n"));
  QVERIFY(!newHeader->contains("m_base * scale"));

  // Source strips `virtual`, `override`, and default args, and qualifies `Widget::compute`.
  QVERIFY(newSource->contains(
      "int Widget::compute(int scale, const std::string& tag) const noexcept {\n"
      "  return m_base * scale + static_cast<int>(tag.size());\n"
      "}\n"));
  QVERIFY(!newSource->contains("virtual"));
  QVERIFY(!newSource->contains("override"));
  QVERIFY(!newSource->contains("= 2"));
  QVERIFY(!newSource->contains("= \"ok\""));

  // 2. Move back `.cpp -> .hpp` and confirm both files stay strictly synced.
  const DocumentSnapshot headerSnap2 =
      makeSnapshot(QStringLiteral("/tmp/Widget.hpp"), *newHeader, 2);
  const DocumentSnapshot sourceSnap2 =
      makeSnapshot(QStringLiteral("/tmp/Widget.cpp"), *newSource, 2);
  const auto srcCursor = static_cast<std::uint64_t>(newSource->indexOf("Widget::compute"));
  const PlanResult toHdrPlan =
      HeaderSourceMover::moveToHeader(headerSnap2, sourceSnap2, ByteOffset{srcCursor});
  QVERIFY2(toHdrPlan.has_value(),
           qPrintable(toHdrPlan.has_value() ? QString() : toHdrPlan.error().message));
  QVERIFY(RefactorValidator::validatePlan(*toHdrPlan, {headerSnap2, sourceSnap2}).has_value());

  const auto restoredHeader =
      RefactorValidator::applyDocumentEdit(toHdrPlan->documents[0], headerSnap2);
  const auto restoredSource =
      RefactorValidator::applyDocumentEdit(toHdrPlan->documents[1], sourceSnap2);
  QVERIFY(restoredHeader.has_value());
  QVERIFY(restoredSource.has_value());

  QCOMPARE(*restoredHeader, headerSrc);
  QCOMPARE(*restoredSource, sourceSrc);
}

void TestHeaderSourceMover::testMoveInlineFreeFunctionAndExplicitCtorWithNamespace() {
  const QByteArray headerSrc = QByteArrayLiteral(
      "#pragma once\n"
      "namespace app::math {\n"
      "inline int clampPositive(int v = 0) noexcept {\n"
      "  return v < 0 ? 0 : v;\n"
      "}\n"
      "\n"
      "class Meter {\n"
      " public:\n"
      "  explicit Meter(int start = 0) : m_val(start) {\n"
      "    m_val += 1;\n"
      "  }\n"
      " private:\n"
      "  int m_val = 0;\n"
      "};\n"
      "}  // namespace app::math\n");
  const QByteArray sourceSrc = QByteArrayLiteral(
      "#include \"Math.hpp\"\n"
      "\n"
      "namespace app::math {\n"
      "}  // namespace app::math\n");

  const DocumentSnapshot hSnap = makeSnapshot(QStringLiteral("/tmp/Math.hpp"), headerSrc);
  const DocumentSnapshot sSnap = makeSnapshot(QStringLiteral("/tmp/Math.cpp"), sourceSrc);

  // Move `inline` free function to `.cpp` inside matching namespace: redundant `inline` removed.
  const auto freeCursor = static_cast<std::uint64_t>(headerSrc.indexOf("clampPositive"));
  const PlanResult freePlan =
      HeaderSourceMover::moveToSource(hSnap, sSnap, ByteOffset{freeCursor});
  QVERIFY2(freePlan.has_value(),
           qPrintable(freePlan.has_value() ? QString() : freePlan.error().message));
  const auto hAfterFree = RefactorValidator::applyDocumentEdit(freePlan->documents[0], hSnap);
  const auto sAfterFree = RefactorValidator::applyDocumentEdit(freePlan->documents[1], sSnap);
  QVERIFY(hAfterFree.has_value() && sAfterFree.has_value());
  QVERIFY(hAfterFree->contains("int clampPositive(int v = 0) noexcept;\n"));
  QVERIFY(!hAfterFree->contains("inline int clampPositive"));
  QVERIFY(sAfterFree->contains("int clampPositive(int v) noexcept {\n"
                               "  return v < 0 ? 0 : v;\n"
                               "}\n"));
  QVERIFY(!sAfterFree->contains("inline"));

  // Move free function back `.cpp -> .hpp`: adds `inline` back to prevent ODR violations.
  const DocumentSnapshot hSnap2 = makeSnapshot(QStringLiteral("/tmp/Math.hpp"), *hAfterFree, 2);
  const DocumentSnapshot sSnap2 = makeSnapshot(QStringLiteral("/tmp/Math.cpp"), *sAfterFree, 2);
  const auto sFreeCursor = static_cast<std::uint64_t>(sAfterFree->indexOf("clampPositive"));
  const PlanResult backPlan =
      HeaderSourceMover::moveToHeader(hSnap2, sSnap2, ByteOffset{sFreeCursor});
  QVERIFY2(backPlan.has_value(),
           qPrintable(backPlan.has_value() ? QString() : backPlan.error().message));
  const auto hBack = RefactorValidator::applyDocumentEdit(backPlan->documents[0], hSnap2);
  QVERIFY(hBack.has_value());
  QVERIFY(hBack->contains("inline int clampPositive(int v = 0) noexcept {\n"));

  // Move `explicit` constructor with initializer list `.hpp -> .cpp`.
  const auto ctorCursor = static_cast<std::uint64_t>(headerSrc.indexOf("Meter(int start"));
  const PlanResult ctorPlan =
      HeaderSourceMover::moveToSource(hSnap, sSnap, ByteOffset{ctorCursor});
  QVERIFY2(ctorPlan.has_value(),
           qPrintable(ctorPlan.has_value() ? QString() : ctorPlan.error().message));
  const auto hAfterCtor = RefactorValidator::applyDocumentEdit(ctorPlan->documents[0], hSnap);
  const auto sAfterCtor = RefactorValidator::applyDocumentEdit(ctorPlan->documents[1], sSnap);
  QVERIFY(hAfterCtor.has_value() && sAfterCtor.has_value());
  QVERIFY(hAfterCtor->contains("  explicit Meter(int start = 0);\n"));
  QVERIFY(sAfterCtor->contains("Meter::Meter(int start) : m_val(start) {\n"
                               "  m_val += 1;\n"
                               "}\n"));
  QVERIFY(!sAfterCtor->contains("explicit"));
}

void TestHeaderSourceMover::testRejectsTemplatesStaleSnapshotsAndReadOnly() {
  const QByteArray sourceSrc = QByteArrayLiteral("#include \"Tpl.hpp\"\n");
  const DocumentSnapshot sourceSnap = makeSnapshot(QStringLiteral("/tmp/Tpl.cpp"), sourceSrc);

  // 1. Function template rejected with Unsupported.
  {
    const QByteArray tplFn = QByteArrayLiteral(
        "template <typename T>\n"
        "T addOne(T x) {\n"
        "  return x + 1;\n"
        "}\n");
    const DocumentSnapshot hSnap = makeSnapshot(QStringLiteral("/tmp/Tpl.hpp"), tplFn);
    const auto res = HeaderSourceMover::moveToSource(
        hSnap, sourceSnap, ByteOffset{static_cast<std::uint64_t>(tplFn.indexOf("addOne"))});
    QVERIFY(!res.has_value());
    QCOMPARE(res.error().code, RefactorErrorCode::Unsupported);
  }

  // 2. Method inside a class template rejected with Unsupported.
  {
    const QByteArray tplClass = QByteArrayLiteral(
        "template <typename T>\n"
        "class Box {\n"
        " public:\n"
        "  T get() const {\n"
        "    return m_value;\n"
        "  }\n"
        " private:\n"
        "  T m_value{};\n"
        "};\n");
    const DocumentSnapshot hSnap = makeSnapshot(QStringLiteral("/tmp/Tpl.hpp"), tplClass);
    const auto res = HeaderSourceMover::moveToSource(
        hSnap, sourceSnap, ByteOffset{static_cast<std::uint64_t>(tplClass.indexOf("get()"))});
    QVERIFY(!res.has_value());
    QCOMPARE(res.error().code, RefactorErrorCode::Unsupported);
  }

  // 3. Abbreviated C++20 `auto` parameter template rejected with Unsupported.
  {
    const QByteArray abbrev = QByteArrayLiteral("int twice(auto v) { return v * 2; }\n");
    const DocumentSnapshot hSnap = makeSnapshot(QStringLiteral("/tmp/Tpl.hpp"), abbrev);
    const auto res = HeaderSourceMover::moveToSource(
        hSnap, sourceSnap, ByteOffset{static_cast<std::uint64_t>(abbrev.indexOf("twice"))});
    QVERIFY(!res.has_value());
    QCOMPARE(res.error().code, RefactorErrorCode::Unsupported);
  }

  // 4. Stale snapshot rejected both at request time and during RefactorValidator::validatePlan.
  const QByteArray okHdr = QByteArrayLiteral("struct S { int f() { return 1; } };\n");
  const DocumentSnapshot hSnapV1 = makeSnapshot(QStringLiteral("/tmp/S.hpp"), okHdr, 1);
  const DocumentSnapshot hSnapV2 = makeSnapshot(QStringLiteral("/tmp/S.hpp"), okHdr, 2);
  const DocumentSnapshot sSnapV1 = makeSnapshot(QStringLiteral("/tmp/S.cpp"), sourceSrc, 1);

  HeaderSourceMoveRequest staleReq;
  staleReq.headerDocument = hSnapV2;
  staleReq.sourceDocument = sSnapV1;
  staleReq.direction = MoveDirection::HeaderToSource;
  staleReq.cursorOffset = ByteOffset{static_cast<std::uint64_t>(okHdr.indexOf("int f"))};
  staleReq.expectedHeaderRevision = DocumentRevision::fromVersion(1);
  const PlanResult staleRes = HeaderSourceMover::move(staleReq);
  QVERIFY(!staleRes.has_value());
  QCOMPARE(staleRes.error().code, RefactorErrorCode::StaleSnapshot);

  // Plan built on v1 fails RefactorValidator::validatePlan against v2 with StaleSnapshot.
  const PlanResult validV1 = HeaderSourceMover::moveToSource(
      hSnapV1, sSnapV1, ByteOffset{static_cast<std::uint64_t>(okHdr.indexOf("int f"))});
  QVERIFY(validV1.has_value());
  const auto recheck = RefactorValidator::validatePlan(*validV1, {hSnapV2, sSnapV1});
  QVERIFY(!recheck.has_value());
  QCOMPARE(recheck.error().code, RefactorErrorCode::StaleSnapshot);

  // 5. Read-only rejected with Unsupported.
  const PlanResult ro = HeaderSourceMover::moveToSource(
      hSnapV1, sSnapV1, ByteOffset{static_cast<std::uint64_t>(okHdr.indexOf("int f"))}, true);
  QVERIFY(!ro.has_value());
  QCOMPARE(ro.error().code, RefactorErrorCode::Unsupported);
}

void TestHeaderSourceMover::testPreservesCrlfAndValidatesMultiDocumentPlan() {
  const QByteArray headerCrlf = QByteArrayLiteral(
      "#pragma once\r\n"
      "class Pair {\r\n"
      " public:\r\n"
      "  int sum() const {\r\n"
      "    return m_a + m_b;\r\n"
      "  }\r\n"
      " private:\r\n"
      "  int m_a = 1;\r\n"
      "  int m_b = 2;\r\n"
      "};\r\n");
  const QByteArray sourceCrlf = QByteArrayLiteral("#include \"Pair.hpp\"\r\n");

  const DocumentSnapshot hSnap = makeSnapshot(QStringLiteral("/tmp/Pair.hpp"), headerCrlf);
  const DocumentSnapshot sSnap = makeSnapshot(QStringLiteral("/tmp/Pair.cpp"), sourceCrlf);

  const auto cursor = static_cast<std::uint64_t>(headerCrlf.indexOf("sum()"));
  const PlanResult plan = HeaderSourceMover::moveToSource(hSnap, sSnap, ByteOffset{cursor});
  QVERIFY2(plan.has_value(), qPrintable(plan.has_value() ? QString() : plan.error().message));
  QVERIFY(RefactorValidator::validatePlan(*plan, {hSnap, sSnap}).has_value());

  const auto hOut = RefactorValidator::applyDocumentEdit(plan->documents[0], hSnap);
  const auto sOut = RefactorValidator::applyDocumentEdit(plan->documents[1], sSnap);
  QVERIFY(hOut.has_value() && sOut.has_value());

  QVERIFY(hOut->contains("  int sum() const;\r\n"));
  QVERIFY(sOut->contains("int Pair::sum() const {\r\n"
                         "  return m_a + m_b;\r\n"
                         "}\r\n"));
  // Confirm zero stray bare LF introduced into CRLF files.
  QByteArray sNoCrlf = *sOut;
  sNoCrlf.replace("\r\n", "");
  QVERIFY(!sNoCrlf.contains('\n'));
}

QTEST_MAIN(TestHeaderSourceMover)
#include "test_header_source_mover.moc"
