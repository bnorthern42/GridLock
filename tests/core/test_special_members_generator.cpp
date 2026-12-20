/**
 * @file test_special_members_generator.cpp
 * @brief Headless unit tests for SpecialMembersGenerator (Rule of 5 in Default/Delete/Stub modes,
 *        virtual destructor, noexcept moves, existing-member deduplication, CRLF, and errors).
 */

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QtTest/QtTest>

#include "core/editor/BufferEngine.hpp"
#include "core/refactor/RefactorValidator.hpp"
#include "core/refactor/SpecialMembersGenerator.hpp"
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

class TestSpecialMembersGenerator final : public QObject {
  Q_OBJECT

 private slots:
  void testRuleOfFiveDefaultDeleteAndStubModes();
  void testVirtualDestructorAndNoexceptMoves();
  void testSkipsAlreadyDeclaredSpecialMembers();
  void testIndentationCrlfAndInvalidContextErrors();
};

void TestSpecialMembersGenerator::testRuleOfFiveDefaultDeleteAndStubModes() {
  const QByteArray src = QByteArrayLiteral(
      "class Buffer {\n"
      " public:\n"
      "  Buffer() = default;\n"
      " private:\n"
      "  std::string m_name;\n"
      "  int m_size = 0;\n"
      "};\n");
  const auto cursor = static_cast<std::uint64_t>(src.indexOf("std::string m_name"));
  const RefactorContext ctx = makeContext(QStringLiteral("/tmp/buf.hpp"), src, cursor);

  // 1. Default mode (full Rule of 5 with noexcept moves).
  {
    SpecialMembersOptions opts;
    opts.mode = SpecialMemberMode::Default;
    const PlanResult plan = SpecialMembersGenerator::generate(ctx, opts);
    QVERIFY2(plan.has_value(), qPrintable(plan.has_value() ? QString() : plan.error().message));
    const auto applied = RefactorValidator::applyDocumentEdit(plan->documents.front(), ctx.document);
    QVERIFY(applied.has_value());
    QVERIFY(applied->contains("  ~Buffer() = default;\n"));
    QVERIFY(applied->contains("  Buffer(const Buffer&) = default;\n"));
    QVERIFY(applied->contains("  Buffer& operator=(const Buffer&) = default;\n"));
    QVERIFY(applied->contains("  Buffer(Buffer&&) noexcept = default;\n"));
    QVERIFY(applied->contains("  Buffer& operator=(Buffer&&) noexcept = default;\n"));
  }

  // 2. Delete mode (full Rule of 5).
  {
    SpecialMembersOptions opts;
    opts.mode = SpecialMemberMode::Delete;
    const PlanResult plan = SpecialMembersGenerator::generate(ctx, opts);
    QVERIFY(plan.has_value());
    const auto applied = RefactorValidator::applyDocumentEdit(plan->documents.front(), ctx.document);
    QVERIFY(applied.has_value());
    QVERIFY(applied->contains("  ~Buffer() = delete;\n"));
    QVERIFY(applied->contains("  Buffer(const Buffer&) = delete;\n"));
    QVERIFY(applied->contains("  Buffer& operator=(const Buffer&) = delete;\n"));
    QVERIFY(applied->contains("  Buffer(Buffer&&) = delete;\n"));
    QVERIFY(applied->contains("  Buffer& operator=(Buffer&&) = delete;\n"));
  }

  // 3. Stub mode (member-wise copy/move + return *this; on assignments).
  {
    SpecialMembersOptions opts;
    opts.mode = SpecialMemberMode::Stub;
    const PlanResult plan = SpecialMembersGenerator::generate(ctx, opts);
    QVERIFY(plan.has_value());
    const auto applied = RefactorValidator::applyDocumentEdit(plan->documents.front(), ctx.document);
    QVERIFY(applied.has_value());
    QVERIFY(applied->contains("  ~Buffer() {}\n"));
    QVERIFY(applied->contains("  Buffer(const Buffer& other)\n"
                              "      : m_name(other.m_name), m_size(other.m_size) {}\n"));
    QVERIFY(applied->contains("  Buffer& operator=(const Buffer& other) {\n"
                              "    if (this != &other) {\n"
                              "      m_name = other.m_name;\n"
                              "      m_size = other.m_size;\n"
                              "    }\n"
                              "    return *this;\n"
                              "  }\n"));
    QVERIFY(applied->contains("  Buffer(Buffer&& other) noexcept\n"
                              "      : m_name(std::move(other.m_name)), m_size(other.m_size) {}\n"));
    QVERIFY(applied->contains("      m_name = std::move(other.m_name);\n"));
    QVERIFY(applied->contains("      m_size = other.m_size;\n"));
  }
}

void TestSpecialMembersGenerator::testVirtualDestructorAndNoexceptMoves() {
  const QByteArray src = QByteArrayLiteral(
      "class Interface {\n"
      " public:\n"
      "  virtual void run() = 0;\n"
      "};\n");
  const auto cursor = static_cast<std::uint64_t>(src.indexOf("virtual void run"));
  const RefactorContext ctx = makeContext(QStringLiteral("/tmp/iface.hpp"), src, cursor);

  SpecialMembersOptions opts;
  opts.mode = SpecialMemberMode::Default;
  opts.virtualDestructor = true;
  opts.noexceptMoves = true;
  opts.members = {SpecialMemberKind::Destructor, SpecialMemberKind::MoveConstructor,
                  SpecialMemberKind::MoveAssignment};

  const PlanResult plan = SpecialMembersGenerator::generate(ctx, opts);
  QVERIFY(plan.has_value());
  const auto applied = RefactorValidator::applyDocumentEdit(plan->documents.front(), ctx.document);
  QVERIFY(applied.has_value());
  QVERIFY(applied->contains("  virtual ~Interface() = default;\n"));
  QVERIFY(applied->contains("  Interface(Interface&&) noexcept = default;\n"));
  QVERIFY(applied->contains("  Interface& operator=(Interface&&) noexcept = default;\n"));
  QVERIFY(!applied->contains("const Interface&"));
}

void TestSpecialMembersGenerator::testSkipsAlreadyDeclaredSpecialMembers() {
  const QByteArray src = QByteArrayLiteral(
      "class Handle {\n"
      " public:\n"
      "  ~Handle() { close(); }\n"
      "  Handle(const Handle&) = delete;\n"
      "  Handle& operator=(const Handle&) = delete;\n"
      " private:\n"
      "  int m_fd = -1;\n"
      "};\n");
  const auto cursor = static_cast<std::uint64_t>(src.indexOf("int m_fd"));
  const RefactorContext ctx = makeContext(QStringLiteral("/tmp/handle.hpp"), src, cursor);

  const auto existing = SpecialMembersGenerator::detectExisting(ctx.document, ctx.selection.begin);
  QVERIFY(existing.has_value());
  QVERIFY(existing->hasDestructor);
  QVERIFY(existing->hasCopyConstructor);
  QVERIFY(existing->hasCopyAssignment);
  QVERIFY(!existing->hasMoveConstructor);
  QVERIFY(!existing->hasMoveAssignment);

  // Request full Rule of 5 -> only missing move ctor and move assign should be emitted.
  const PlanResult plan = SpecialMembersGenerator::generate(ctx);
  QVERIFY2(plan.has_value(), qPrintable(plan.has_value() ? QString() : plan.error().message));
  const auto applied = RefactorValidator::applyDocumentEdit(plan->documents.front(), ctx.document);
  QVERIFY(applied.has_value());
  QCOMPARE(applied->count("~Handle("), 1);
  QCOMPARE(applied->count("Handle(const Handle&)"), 1);
  QCOMPARE(applied->count("operator=(const Handle&)"), 1);
  QVERIFY(applied->contains("  Handle(Handle&&) noexcept = default;\n"));
  QVERIFY(applied->contains("  Handle& operator=(Handle&&) noexcept = default;\n"));

  // Requesting only already-declared members returns SemanticConflict.
  SpecialMembersOptions dupOpts;
  dupOpts.members = {SpecialMemberKind::Destructor, SpecialMemberKind::CopyConstructor};
  const PlanResult dupPlan = SpecialMembersGenerator::generate(ctx, dupOpts);
  QVERIFY(!dupPlan.has_value());
  QCOMPARE(dupPlan.error().code, RefactorErrorCode::SemanticConflict);
}

void TestSpecialMembersGenerator::testIndentationCrlfAndInvalidContextErrors() {
  const QByteArray crlfSrc = QByteArrayLiteral(
      "  struct Packet {\r\n"
      "    int seq = 0;\r\n"
      "  };\r\n");
  const auto cursor = static_cast<std::uint64_t>(crlfSrc.indexOf("int seq"));
  const RefactorContext ctx = makeContext(QStringLiteral("/tmp/pkt.hpp"), crlfSrc, cursor);

  const PlanResult plan = SpecialMembersGenerator::generate(ctx);
  QVERIFY(plan.has_value());
  const auto applied = RefactorValidator::applyDocumentEdit(plan->documents.front(), ctx.document);
  QVERIFY(applied.has_value());
  QVERIFY(applied->contains("    ~Packet() = default;\r\n"));
  QVERIFY(applied->contains("    Packet(Packet&&) noexcept = default;\r\n"));

  // Outside any class/struct returns InvalidEdits.
  const QByteArray nonClass = QByteArrayLiteral("int main() { return 0; }\n");
  const PlanResult bad =
      SpecialMembersGenerator::generate(makeContext(QStringLiteral("/tmp/m.cpp"), nonClass, 12));
  QVERIFY(!bad.has_value());
  QCOMPARE(bad.error().code, RefactorErrorCode::InvalidEdits);

  // Read-only returns Unsupported.
  const PlanResult ro = SpecialMembersGenerator::generate(
      makeContext(QStringLiteral("/tmp/pkt.hpp"), crlfSrc, cursor, true));
  QVERIFY(!ro.has_value());
  QCOMPARE(ro.error().code, RefactorErrorCode::Unsupported);

  // Single-step undo through WorkspaceEditTransaction.
  BufferEngine engine;
  const std::string original = "struct Tag { int id; };\n";
  engine.load_text(original);
  const DocumentId docId = DocumentId::fromBuffer(88, QStringLiteral("/tmp/tag.hpp"));
  LanguageContext lang;
  lang.languageId = QStringLiteral("cpp");
  RefactorContext txCtx{
      .document = DocumentSnapshot::fromPieceTable(docId, engine, lang),
      .language = lang,
      .selection = ByteRange{ByteOffset{13}, ByteOffset{13}},
      .readOnly = false,
  };
  const PlanResult txPlan = SpecialMembersGenerator::generate(txCtx);
  QVERIFY(txPlan.has_value());
  const auto tx = WorkspaceEditTransaction::applyToBuffer(*txPlan, docId, engine);
  QVERIFY(tx.has_value());
  QVERIFY(engine.undo());
  QCOMPARE(engine.text(), original);
}

QTEST_MAIN(TestSpecialMembersGenerator)
#include "test_special_members_generator.moc"
