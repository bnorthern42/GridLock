/**
 * @file test_refactor_validator.cpp
 * @brief Headless unit tests for RefactorTypes, DocumentRevision optimistic concurrency,
 *        UTF-8 code-point boundary validation, deterministic edit sorting, CRLF preservation,
 *        and transactional zero-partial-mutation guarantees.
 */

#include "core/editor/BufferEngine.hpp"
#include "core/refactor/RefactorTypes.hpp"
#include "core/refactor/RefactorValidator.hpp"

#include <QByteArray>
#include <QString>
#include <QtTest/QtTest>

#include <cstdint>
#include <string_view>
#include <vector>

using namespace gridlock::core::refactor;

class TestRefactorValidator final : public QObject {
  Q_OBJECT

 private slots:
  void testUnicodeByteRangeReplacementPreservesCodePoints() {
    // Prefix contains 2-byte ('é' = C3 A9), 3-byte ('λ' = CE BB -> 2B, '中' = E4 B8 AD -> 3B),
    // and 4-byte emoji ('🚀' = F0 9F 9A 80).
    const QByteArray original = QByteArrayLiteral("// café 中文 🚀\nint old_name = 42;\n");
    const qsizetype targetPos = original.indexOf("old_name");
    QVERIFY(targetPos > 0);
    const std::uint64_t begin = static_cast<std::uint64_t>(targetPos);
    const std::uint64_t end = begin + 8u;

    const DocumentId docId = DocumentId::fromPath(QStringLiteral("/repo/src/unicode.cpp"));
    const DocumentRevision rev = DocumentRevision::fromVersion(3);
    const DocumentSnapshot snap = DocumentSnapshot::fromUtf8(docId, rev, original);

    DocumentEdit edit;
    edit.document = docId;
    edit.expectedRevision = rev;
    edit.edits.push_back(TextEdit{ByteRange{ByteOffset{begin}, ByteOffset{end}},
                                  QByteArrayLiteral("renamed_symbol")});

    const auto applied = RefactorValidator::applyDocumentEdit(edit, snap);
    QVERIFY2(applied.has_value(), qPrintable(applied.has_value() ? QString() : applied.error().message));
    QCOMPARE(*applied, QByteArrayLiteral("// café 中文 🚀\nint renamed_symbol = 42;\n"));

    // Verify PieceTable::Snapshot-backed DocumentSnapshot produces identical results.
    gridlock::core::editor::BufferEngine engine(
        std::string_view(original.constData(), static_cast<size_t>(original.size())));
    const DocumentSnapshot ptSnap = DocumentSnapshot::fromPieceTable(docId, engine);
    DocumentEdit ptEdit = edit;
    ptEdit.expectedRevision = DocumentRevision::fromVersion(engine.revision());
    const auto ptApplied = RefactorValidator::applyDocumentEdit(ptEdit, ptSnap);
    QVERIFY(ptApplied.has_value());
    QCOMPARE(*ptApplied, *applied);
  }

  void testMidCodePointByteRangeRejectedWithInvalidEdits() {
    // "🚀" occupies bytes [0, 4): lead byte F0 at 0, continuation bytes at 1, 2, 3.
    // "中" occupies bytes [4, 7): lead byte E4 at 4, continuation bytes at 5, 6.
    const QByteArray utf8 = QByteArrayLiteral("🚀中ok");
    QCOMPARE(utf8.size(), 9);
    QVERIFY(RefactorValidator::isValidUtf8Boundary(utf8, 0));
    QVERIFY(!RefactorValidator::isValidUtf8Boundary(utf8, 1));
    QVERIFY(!RefactorValidator::isValidUtf8Boundary(utf8, 2));
    QVERIFY(!RefactorValidator::isValidUtf8Boundary(utf8, 3));
    QVERIFY(RefactorValidator::isValidUtf8Boundary(utf8, 4));
    QVERIFY(!RefactorValidator::isValidUtf8Boundary(utf8, 5));
    QVERIFY(!RefactorValidator::isValidUtf8Boundary(utf8, 6));
    QVERIFY(RefactorValidator::isValidUtf8Boundary(utf8, 7));
    QVERIFY(RefactorValidator::isValidUtf8Boundary(utf8, 9));

    const DocumentId docId = DocumentId::fromPath(QStringLiteral("/repo/utf8.txt"));
    const DocumentRevision rev = DocumentRevision::fromUtf8Bytes(utf8);
    const DocumentSnapshot snap = DocumentSnapshot::fromUtf8(docId, rev, utf8);

    // Split inside 4-byte emoji (begin = 1).
    DocumentEdit badBegin;
    badBegin.document = docId;
    badBegin.expectedRevision = rev;
    badBegin.edits.push_back(TextEdit{ByteRange{ByteOffset{1}, ByteOffset{4}}, QByteArrayLiteral("x")});
    const auto res1 = RefactorValidator::validateDocumentEdit(badBegin, snap);
    QVERIFY(!res1.has_value());
    QCOMPARE(res1.error().code, RefactorErrorCode::InvalidEdits);

    // Split inside 3-byte CJK character (end = 6).
    DocumentEdit badEnd;
    badEnd.document = docId;
    badEnd.expectedRevision = rev;
    badEnd.edits.push_back(TextEdit{ByteRange{ByteOffset{4}, ByteOffset{6}}, QByteArrayLiteral("x")});
    const auto res2 = RefactorValidator::validateDocumentEdit(badEnd, snap);
    QVERIFY(!res2.has_value());
    QCOMPARE(res2.error().code, RefactorErrorCode::InvalidEdits);

    // Same check against PieceTable::Snapshot backing.
    gridlock::core::editor::BufferEngine engine(
        std::string_view(utf8.constData(), static_cast<size_t>(utf8.size())));
    const DocumentSnapshot ptSnap = DocumentSnapshot::fromPieceTable(docId, engine);
    badBegin.expectedRevision = ptSnap.revision;
    const auto res3 = RefactorValidator::validateDocumentEdit(badBegin, ptSnap);
    QVERIFY(!res3.has_value());
    QCOMPARE(res3.error().code, RefactorErrorCode::InvalidEdits);
  }

  void testStaleDocumentRevisionRejectedWithStaleSnapshot() {
    const QByteArray bytes = QByteArrayLiteral("int x = 1;\n");
    const DocumentId docId = DocumentId::fromBuffer(42, QStringLiteral("/repo/a.cpp"));
    const DocumentSnapshot snap = DocumentSnapshot::fromUtf8(
        docId, DocumentRevision::fromVersion(7), bytes);

    DocumentEdit staleVer;
    staleVer.document = docId;
    staleVer.expectedRevision = DocumentRevision::fromVersion(6);
    staleVer.edits.push_back(TextEdit{ByteRange{ByteOffset{4}, ByteOffset{5}}, QByteArrayLiteral("y")});
    const auto r1 = RefactorValidator::validateDocumentEdit(staleVer, snap);
    QVERIFY(!r1.has_value());
    QCOMPARE(r1.error().code, RefactorErrorCode::StaleSnapshot);

    // Hash mismatch rejected as StaleSnapshot.
    const DocumentSnapshot hashSnap = DocumentSnapshot::fromUtf8(
        docId, DocumentRevision::fromUtf8Bytes(bytes), bytes);
    DocumentEdit staleHash = staleVer;
    staleHash.expectedRevision = DocumentRevision::fromUtf8Bytes(QByteArrayLiteral("int x = 2;\n"));
    const auto r2 = RefactorValidator::validateDocumentEdit(staleHash, hashSnap);
    QVERIFY(!r2.has_value());
    QCOMPARE(r2.error().code, RefactorErrorCode::StaleSnapshot);

    // Empty revision token is never accepted.
    DocumentEdit emptyRev = staleVer;
    emptyRev.expectedRevision = DocumentRevision{};
    const auto r3 = RefactorValidator::validateDocumentEdit(emptyRev, snap);
    QVERIFY(!r3.has_value());
    QCOMPARE(r3.error().code, RefactorErrorCode::StaleSnapshot);
  }

  void testOverlappingAndInvalidRangesRejectedWhileAdjacentAllowed() {
    const QByteArray bytes = QByteArrayLiteral("abcdefghij");
    const DocumentId docId = DocumentId::fromPath(QStringLiteral("/repo/ranges.txt"));
    const DocumentRevision rev = DocumentRevision::fromVersion(1);
    const DocumentSnapshot snap = DocumentSnapshot::fromUtf8(docId, rev, bytes);

    // Partial overlap: [1, 5) and [4, 7).
    DocumentEdit overlap;
    overlap.document = docId;
    overlap.expectedRevision = rev;
    overlap.edits = {
        TextEdit{ByteRange{ByteOffset{4}, ByteOffset{7}}, QByteArrayLiteral("Y")},
        TextEdit{ByteRange{ByteOffset{1}, ByteOffset{5}}, QByteArrayLiteral("X")},
    };
    const auto rOverlap = RefactorValidator::validateDocumentEdit(overlap, snap);
    QVERIFY(!rOverlap.has_value());
    QCOMPARE(rOverlap.error().code, RefactorErrorCode::InvalidEdits);

    // Insertion strictly inside a replacement: [2, 6) and [4, 4).
    DocumentEdit insideInsert;
    insideInsert.document = docId;
    insideInsert.expectedRevision = rev;
    insideInsert.edits = {
        TextEdit{ByteRange{ByteOffset{2}, ByteOffset{6}}, QByteArrayLiteral("Z")},
        TextEdit{ByteRange{ByteOffset{4}, ByteOffset{4}}, QByteArrayLiteral("!")},
    };
    const auto rInside = RefactorValidator::validateDocumentEdit(insideInsert, snap);
    QVERIFY(!rInside.has_value());
    QCOMPARE(rInside.error().code, RefactorErrorCode::InvalidEdits);

    // Inverted range [6, 3) and out-of-bounds range [8, 12).
    DocumentEdit inverted{docId, rev, {TextEdit{ByteRange{ByteOffset{6}, ByteOffset{3}}, {}}}};
    QCOMPARE(RefactorValidator::validateDocumentEdit(inverted, snap).error().code,
             RefactorErrorCode::InvalidEdits);
    DocumentEdit oob{docId, rev, {TextEdit{ByteRange{ByteOffset{8}, ByteOffset{12}}, {}}}};
    QCOMPARE(RefactorValidator::validateDocumentEdit(oob, snap).error().code,
             RefactorErrorCode::InvalidEdits);

    // Adjacent ranges [2, 5) and [5, 8) supplied out-of-order apply cleanly.
    DocumentEdit adjacent;
    adjacent.document = docId;
    adjacent.expectedRevision = rev;
    adjacent.edits = {
        TextEdit{ByteRange{ByteOffset{5}, ByteOffset{8}}, QByteArrayLiteral("222")},
        TextEdit{ByteRange{ByteOffset{2}, ByteOffset{5}}, QByteArrayLiteral("111")},
    };
    const auto rAdj = RefactorValidator::applyDocumentEdit(adjacent, snap);
    QVERIFY(rAdj.has_value());
    QCOMPARE(*rAdj, QByteArrayLiteral("ab111222ij"));
  }

  void testMultipleInsertionsAtSameOffsetApplyDeterministically() {
    const QByteArray bytes = QByteArrayLiteral("int main() {}\n");
    const DocumentId docId = DocumentId::fromPath(QStringLiteral("/repo/main.cpp"));
    const DocumentRevision rev = DocumentRevision::fromVersion(2);
    const DocumentSnapshot snap = DocumentSnapshot::fromUtf8(docId, rev, bytes);

    DocumentEdit edit;
    edit.document = docId;
    edit.expectedRevision = rev;
    edit.edits = {
        TextEdit{ByteRange{ByteOffset{0}, ByteOffset{0}}, QByteArrayLiteral("#include <cstdio>\n")},
        TextEdit{ByteRange{ByteOffset{0}, ByteOffset{0}}, QByteArrayLiteral("#include <vector>\n")},
        TextEdit{ByteRange{ByteOffset{0}, ByteOffset{0}}, QByteArrayLiteral("// banner\n")},
        TextEdit{ByteRange{ByteOffset{12}, ByteOffset{12}}, QByteArrayLiteral(" return 0; ")},
    };

    const auto applied = RefactorValidator::applyDocumentEdit(edit, snap);
    QVERIFY(applied.has_value());
    QCOMPARE(*applied,
             QByteArrayLiteral("#include <cstdio>\n#include <vector>\n// banner\nint main() { return 0; }\n"));
  }

  void testCrlfLineEndingsPreservedVerbatim() {
    const QByteArray original = QByteArrayLiteral("int a = 1;\r\nint oldVal = 2;\r\nreturn oldVal;\r\n");
    const qsizetype p1 = original.indexOf("oldVal");
    const qsizetype p2 = original.indexOf("oldVal", p1 + 1);
    QVERIFY(p1 > 0 && p2 > p1);

    const DocumentId docId = DocumentId::fromPath(QStringLiteral("/repo/win.cpp"));
    const DocumentRevision rev = DocumentRevision::fromUtf8Bytes(original);
    const DocumentSnapshot snap = DocumentSnapshot::fromUtf8(docId, rev, original);

    DocumentEdit edit;
    edit.document = docId;
    edit.expectedRevision = rev;
    edit.edits = {
        TextEdit{ByteRange{ByteOffset{static_cast<std::uint64_t>(p2)},
                           ByteOffset{static_cast<std::uint64_t>(p2 + 6)}},
                 QByteArrayLiteral("newVal")},
        TextEdit{ByteRange{ByteOffset{static_cast<std::uint64_t>(p1)},
                           ByteOffset{static_cast<std::uint64_t>(p1 + 6)}},
                 QByteArrayLiteral("newVal")},
    };

    const auto applied = RefactorValidator::applyDocumentEdit(edit, snap);
    QVERIFY(applied.has_value());
    QCOMPARE(*applied, QByteArrayLiteral("int a = 1;\r\nint newVal = 2;\r\nreturn newVal;\r\n"));
  }

  void testTransactionalRoundTripAndPlanValidationZeroPartialMutation() {
    const QByteArray savedOriginal = QByteArrayLiteral("alpha beta gamma\n");
    QByteArray working = savedOriginal;
    const DocumentId docA = DocumentId::fromPath(QStringLiteral("/repo/a.cpp"));
    const DocumentId docB = DocumentId::fromPath(QStringLiteral("/repo/b.cpp"));
    const DocumentRevision revA = DocumentRevision::fromVersion(10);
    const DocumentRevision revB = DocumentRevision::fromVersion(4);

    // One valid edit + one overlapping edit in the same DocumentEdit -> fails with zero mutation.
    DocumentEdit badEdit;
    badEdit.document = docA;
    badEdit.expectedRevision = revA;
    badEdit.edits = {
        TextEdit{ByteRange{ByteOffset{0}, ByteOffset{5}}, QByteArrayLiteral("ALPHA")},
        TextEdit{ByteRange{ByteOffset{3}, ByteOffset{10}}, QByteArrayLiteral("BROKEN")},
    };
    const auto failRes =
        RefactorValidator::applyDocumentEditTransactional(badEdit, working, docA, revA);
    QVERIFY(!failRes.has_value());
    QCOMPARE(failRes.error().code, RefactorErrorCode::InvalidEdits);
    QCOMPARE(working, savedOriginal);

    // Multi-document plan validation rejects duplicate document entries and stale second doc.
    const DocumentSnapshot snapA = DocumentSnapshot::fromUtf8(docA, revA, savedOriginal);
    const DocumentSnapshot snapB =
        DocumentSnapshot::fromUtf8(docB, revB, QByteArrayLiteral("void f() {}\n"));

    RefactorPlan dupPlan;
    dupPlan.title = QStringLiteral("Duplicate target plan");
    dupPlan.documents = {
        DocumentEdit{docA, revA, {TextEdit{ByteRange{ByteOffset{0}, ByteOffset{5}}, QByteArrayLiteral("A")}}},
        DocumentEdit{docA, revA, {TextEdit{ByteRange{ByteOffset{6}, ByteOffset{10}}, QByteArrayLiteral("B")}}},
    };
    const auto dupRes = RefactorValidator::validatePlan(dupPlan, {snapA, snapB});
    QVERIFY(!dupRes.has_value());
    QCOMPARE(dupRes.error().code, RefactorErrorCode::InvalidEdits);

    RefactorPlan stalePlan;
    stalePlan.title = QStringLiteral("Multi-file rename");
    stalePlan.documents = {
        DocumentEdit{docA, revA, {TextEdit{ByteRange{ByteOffset{0}, ByteOffset{5}}, QByteArrayLiteral("ALPHA")}}},
        DocumentEdit{docB, DocumentRevision::fromVersion(3),
                     {TextEdit{ByteRange{ByteOffset{5}, ByteOffset{6}}, QByteArrayLiteral("g")}}},
    };
    const auto staleRes = RefactorValidator::validatePlan(stalePlan, {snapA, snapB});
    QVERIFY(!staleRes.has_value());
    QCOMPARE(staleRes.error().code, RefactorErrorCode::StaleSnapshot);

    // Valid multi-file PlanResult passes preflight cleanly and applies transactionally.
    stalePlan.documents[1].expectedRevision = revB;
    PlanResult planResult = stalePlan;
    QVERIFY(planResult.has_value());
    QVERIFY(RefactorValidator::validatePlan(*planResult, {snapA, snapB}).has_value());
    QVERIFY(RefactorValidator::applyDocumentEditTransactional(
                planResult->documents[0], working, docA, revA)
                .has_value());
    QCOMPARE(working, QByteArrayLiteral("ALPHA beta gamma\n"));

    Availability avail{AvailabilityState::Available, QStringLiteral("Ready")};
    QVERIFY(avail.isAvailable());
  }
};

QTEST_MAIN(TestRefactorValidator)
#include "test_refactor_validator.moc"
