/**
 * @file test_structural_ast_refactor_core.cpp
 * @brief Red-Green TDD unit tests for GridLock's shared structural AST refactoring core:
 *        SyntaxSpan & trivia-preserving tokenizer, flat AstArena with depth cap,
 *        ScopeGraph & selection dataflow analysis, InlineSafetyAnalyzer,
 *        PatchSet validation/rollback/RefactorPlan conversion, precedence parenthesizer,
 *        fresh-name generator, and block re-indenter.
 */

#include <QtTest>

#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/refactor/RefactorValidator.hpp"
#include "core/refactor/ast/AstArena.hpp"
#include "core/refactor/ast/CodeFormatHelpers.hpp"
#include "core/refactor/ast/InlineSafetyAnalyzer.hpp"
#include "core/refactor/ast/PatchSet.hpp"
#include "core/refactor/ast/ScopeGraph.hpp"
#include "core/refactor/ast/SyntaxSpan.hpp"
#include "core/refactor/odin/OdinParser.hpp"
#include "core/refactor/rust/RustParser.hpp"
#include "core/refactor/zig/ZigParser.hpp"

using namespace gridlock::core::refactor;
using namespace gridlock::core::refactor::ast;

namespace {

SyntaxSpan spanOf(std::string_view src, std::string_view needle, std::size_t fromPos = 0) {
  const std::size_t pos = src.find(needle, fromPos);
  if (pos == std::string_view::npos) return {};
  return SyntaxSpan{static_cast<std::uint64_t>(pos),
                    static_cast<std::uint64_t>(pos + needle.size()), 0, 0};
}

}  // namespace

class TestStructuralAstRefactorCore : public QObject {
  Q_OBJECT

 private slots:
  void testSyntaxSpanTriviaLexerDelimitersAndStyleDetection();
  void testPatchSetValidationCrlfUtf8RollbackAndPlanConversion();
  void testPrecedenceParenthesizer();
  void testScopeGraphAndSelectionFlowAnalysis();
  void testInlineSafetyAnalyzer();
  void testFreshNameGeneratorReindenterAndArenaDepthCap();
  void testOperatorSpanLifetimeAfterTemporarySourceDestroyed();
  void testCapabilitySyntaxLexProfileAndScopeGraphPlanLocalRename();
};

void TestStructuralAstRefactorCore::testSyntaxSpanTriviaLexerDelimitersAndStyleDetection() {
  // 1. Rust profile: doc comments, nested block comments, raw strings, lifetimes, balanced delimiters.
  const std::string rustSrc =
      "/// doc heading\r\n"
      "/* outer /* nested */ comment */\r\n"
      "fn foo<'a>(s: &'a str) -> usize {\r\n"
      "    let raw = r#\"/* not a comment } */\"#;\r\n"
      "    let ch = '}';\r\n"
      "    raw.len()\r\n"
      "}\r\n";

  QCOMPARE(detectLineEnding(rustSrc), std::string_view("\r\n"));
  const IndentationStyle rustIndent = detectIndentation(rustSrc);
  QVERIFY(!rustIndent.useTabs);
  QCOMPARE(rustIndent.width, std::uint32_t{4});

  const TokenStream stream = tokenizeWithTrivia(rustSrc, rust::rustLexProfile());
  QVERIFY(!stream.tokens.empty());

  // First code token (`fn`) carries leading doc comment + nested block comment trivia.
  const auto& fnTok = stream.tokens.front();
  QCOMPARE(fnTok.text(rustSrc), std::string_view("fn"));
  bool sawDoc = false;
  bool sawNestedBlock = false;
  for (std::uint32_t ti = fnTok.leadingTriviaBegin; ti < fnTok.leadingTriviaEnd; ++ti) {
    if (stream.trivia[ti].kind == TriviaKind::DocComment) sawDoc = true;
    if (stream.trivia[ti].kind == TriviaKind::BlockComment) sawNestedBlock = true;
  }
  QVERIFY(sawDoc);
  QVERIFY(sawNestedBlock);

  // Locate `{` of `fn foo` and verify balanced delimiter skips `}` inside raw string and char literal.
  std::size_t openBraceIdx = stream.tokens.size();
  bool sawLifetime = false;
  bool sawRawString = false;
  for (std::size_t i = 0; i < stream.tokens.size(); ++i) {
    if (stream.tokens[i].kind == TriviaTokenKind::Lifetime &&
        stream.tokens[i].text(rustSrc) == "'a") {
      sawLifetime = true;
    }
    if (stream.tokens[i].kind == TriviaTokenKind::RawString) {
      sawRawString = true;
    }
    if (openBraceIdx == stream.tokens.size() && stream.tokens[i].kind == TriviaTokenKind::LBrace) {
      openBraceIdx = i;
    }
  }
  QVERIFY(sawLifetime);
  QVERIFY(sawRawString);
  QVERIFY(openBraceIdx < stream.tokens.size());
  const auto closeBraceIdx = findMatchingDelimiter(stream, openBraceIdx);
  QVERIFY(closeBraceIdx.has_value());
  QCOMPARE(stream.tokens[*closeBraceIdx].kind, TriviaTokenKind::RBrace);
  // Closing brace must be the very last non-EOF token in the file!
  QCOMPARE(*closeBraceIdx + 2, stream.tokens.size());

  // 2. Tab indentation & LF detection (Odin/Zig style).
  const std::string tabSrc =
      "package main\n"
      "main :: proc() {\n"
      "\tx := `raw } string`\n"
      "\treturn\n"
      "}\n";
  QCOMPARE(detectLineEnding(tabSrc), std::string_view("\n"));
  const IndentationStyle tabIndent = detectIndentation(tabSrc);
  QVERIFY(tabIndent.useTabs);
  const TokenStream odinStream = tokenizeWithTrivia(tabSrc, odin::odinLexProfile());
  bool sawOdinRaw = false;
  for (const auto& t : odinStream.tokens) {
    if (t.kind == TriviaTokenKind::RawString) sawOdinRaw = true;
  }
  QVERIFY(sawOdinRaw);
}

void TestStructuralAstRefactorCore::testPatchSetValidationCrlfUtf8RollbackAndPlanConversion() {
  const std::string crlfUtf8 =
      "let caf\xC3\xA9 = \"\xF0\x9F\x9A\x80\";\r\n"
      "let alpha = 1;\r\n"
      "let beta = alpha + 2;\r\n";
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/src/main.rs"));
  const DocumentRevision rev = DocumentRevision::fromVersion(7);

  // 1. Multi-edit reverse-offset application preserving CRLF and multibyte UTF-8.
  PatchSet goodPatch;
  goodPatch.title = QStringLiteral("Rename alpha -> gamma");
  goodPatch.actionKind = ActionKind::Rename;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = docId;
  fe.expectedRevision = rev;
  const std::size_t firstAlpha = crlfUtf8.find("alpha");
  const std::size_t secondAlpha = crlfUtf8.find("alpha", firstAlpha + 5);
  QVERIFY(firstAlpha != std::string::npos && secondAlpha != std::string::npos);
  // Intentionally supply out-of-order to verify deterministic reverse-offset sorting.
  fe.edits.push_back(SpanEdit{SyntaxSpan{firstAlpha, firstAlpha + 5, 1, 4}, "gamma"});
  fe.edits.push_back(SpanEdit{SyntaxSpan{secondAlpha, secondAlpha + 5, 2, 11}, "gamma"});
  goodPatch.fileEdits.push_back(fe);

  const auto applied = goodPatch.applyToString(crlfUtf8, docId, rev);
  QVERIFY2(applied.has_value(), qPrintable(applied.has_value() ? QString() : applied.error().message));
  const std::string expected =
      "let caf\xC3\xA9 = \"\xF0\x9F\x9A\x80\";\r\n"
      "let gamma = 1;\r\n"
      "let beta = gamma + 2;\r\n";
  QCOMPARE(*applied, expected);

  // Verify RefactorPlan conversion passes GridLock's existing RefactorValidator!
  const RefactorPlan plan = goodPatch.toRefactorPlan();
  const DocumentSnapshot snap =
      DocumentSnapshot::fromUtf8(docId, rev, QByteArray(crlfUtf8.data(), static_cast<qsizetype>(crlfUtf8.size())));
  const auto valRes = RefactorValidator::validatePlan(plan, {snap});
  QVERIFY2(valRes.has_value(), qPrintable(valRes.has_value() ? QString() : valRes.error().message));

  // 2. Overlap rejection.
  {
    PatchSet overlapPatch;
    FileEdit bad = fe;
    bad.edits = {
        SpanEdit{SyntaxSpan{0, 10, 0, 0}, "X"},
        SpanEdit{SyntaxSpan{5, 15, 0, 5}, "Y"},
    };
    overlapPatch.fileEdits.push_back(bad);
    const auto r = overlapPatch.applyToString(crlfUtf8, docId, rev);
    QVERIFY(!r.has_value());
    QCOMPARE(r.error().code, RefactorErrorCode::InvalidEdits);
  }

  // 3. Out-of-bounds rejection.
  {
    PatchSet oobPatch;
    FileEdit bad = fe;
    bad.edits = {SpanEdit{SyntaxSpan{0, crlfUtf8.size() + 5, 0, 0}, "X"}};
    oobPatch.fileEdits.push_back(bad);
    const auto r = oobPatch.applyToString(crlfUtf8, docId, rev);
    QVERIFY(!r.has_value());
    QCOMPARE(r.error().code, RefactorErrorCode::InvalidEdits);
  }

  // 4. Mid-UTF-8 multibyte boundary rejection (byte inside 2-byte 'é' at index 8).
  {
    PatchSet utf8BadPatch;
    FileEdit bad = fe;
    bad.edits = {SpanEdit{SyntaxSpan{8, 10, 0, 8}, "e"}};
    utf8BadPatch.fileEdits.push_back(bad);
    const auto r = utf8BadPatch.applyToString(crlfUtf8, docId, rev);
    QVERIFY(!r.has_value());
    QCOMPARE(r.error().code, RefactorErrorCode::InvalidEdits);
  }

  // 5. Stale revision rejection.
  {
    const auto stale = goodPatch.applyToString(crlfUtf8, docId, DocumentRevision::fromVersion(99));
    QVERIFY(!stale.has_value());
    QCOMPARE(stale.error().code, RefactorErrorCode::StaleSnapshot);
  }

  // 6. Transactional multi-file apply & atomic rollback on second-file failure!
  {
    std::unordered_map<std::string, std::pair<std::string, DocumentRevision>> files;
    files["/ws/src/main.rs"] = {crlfUtf8, rev};
    files["/ws/src/lib.rs"] = {"pub fn old() {}\n", DocumentRevision::fromVersion(2)};

    PatchSet failingMulti;
    failingMulti.fileEdits.push_back(fe);  // valid edit on main.rs
    FileEdit staleLib;
    staleLib.kind = FileEditKind::Modify;
    staleLib.document = DocumentId::fromPath(QStringLiteral("/ws/src/lib.rs"));
    staleLib.expectedRevision = DocumentRevision::fromVersion(1);  // stale!
    staleLib.edits.push_back(SpanEdit{SyntaxSpan{7, 10, 0, 7}, "new_fn"});
    failingMulti.fileEdits.push_back(staleLib);

    const auto txFail = failingMulti.applyTransactional(files);
    QVERIFY(!txFail.has_value());
    // Atomic rollback: main.rs MUST remain completely unmodified!
    QCOMPARE(files["/ws/src/main.rs"].first, crlfUtf8);
    QCOMPARE(files["/ws/src/lib.rs"].first, std::string("pub fn old() {}\n"));

    // Now test CreateFile + MoveFile + DeleteFile transactional success.
    PatchSet fileOpsPatch;
    fileOpsPatch.actionKind = ActionKind::Move;
    FileEdit createOp;
    createOp.kind = FileEditKind::CreateFile;
    createOp.document = DocumentId::fromPath(QStringLiteral("/ws/src/new_mod.rs"));
    createOp.initialContentUtf8 = QByteArray("pub fn created() {}\n");
    FileEdit moveOp;
    moveOp.kind = FileEditKind::MoveFile;
    moveOp.document = DocumentId::fromPath(QStringLiteral("/ws/src/lib.rs"));
    moveOp.newPath = QStringLiteral("/ws/src/renamed_lib.rs");
    fileOpsPatch.fileEdits.push_back(createOp);
    fileOpsPatch.fileEdits.push_back(moveOp);

    const auto txOk = fileOpsPatch.applyTransactional(files);
    QVERIFY2(txOk.has_value(), qPrintable(txOk.has_value() ? QString() : txOk.error().message));
    QVERIFY(files.contains("/ws/src/new_mod.rs"));
    QCOMPARE(files["/ws/src/new_mod.rs"].first, std::string("pub fn created() {}\n"));
    QVERIFY(!files.contains("/ws/src/lib.rs"));
    QVERIFY(files.contains("/ws/src/renamed_lib.rs"));
  }
}

void TestStructuralAstRefactorCore::testPrecedenceParenthesizer() {
  // a + b substituted into _ * 2 -> (a + b)
  QCOMPARE(parenthesizeExpression("a + b", ExprPrecedence::Additive, ExprPrecedence::Multiplicative,
                                  ParentSlot::LeftOperand),
           std::string("(a + b)"));

  // a * b substituted into _ + 2 -> a * b (no redundant parens)
  QCOMPARE(parenthesizeExpression("a * b", ExprPrecedence::Multiplicative, ExprPrecedence::Additive,
                                  ParentSlot::LeftOperand),
           std::string("a * b"));

  // Non-associative RHS: x - (a - b) needs parens, whereas (a + b) + c does not.
  QCOMPARE(parenthesizeExpression("a - b", ExprPrecedence::Additive, ExprPrecedence::Additive,
                                  ParentSlot::RightOperand, /*isOuterAssociative=*/false),
           std::string("(a - b)"));
  QCOMPARE(parenthesizeExpression("a + b", ExprPrecedence::Additive, ExprPrecedence::Additive,
                                  ParentSlot::LeftOperand, /*isOuterAssociative=*/true),
           std::string("a + b"));

  // Unary and member-base edge cases.
  QCOMPARE(parenthesizeExpression("a + b", ExprPrecedence::Additive, ExprPrecedence::Unary,
                                  ParentSlot::UnaryOperand),
           std::string("(a + b)"));
  QCOMPARE(parenthesizeExpression("-x", ExprPrecedence::Unary, ExprPrecedence::PostfixMember,
                                  ParentSlot::MemberBase),
           std::string("(-x)"));
  QCOMPARE(parenthesizeExpression("foo()", ExprPrecedence::PostfixMember,
                                  ExprPrecedence::PostfixMember, ParentSlot::MemberBase),
           std::string("foo()"));

  // Already balanced outer parens must NOT be double-wrapped.
  QCOMPARE(parenthesizeExpression("(a + b)", ExprPrecedence::Additive,
                                  ExprPrecedence::Multiplicative, ParentSlot::LeftOperand),
           std::string("(a + b)"));
}

void TestStructuralAstRefactorCore::testScopeGraphAndSelectionFlowAnalysis() {
  // Synthetic function exercising:
  // - external read input `scale` (param)
  // - external mutated input `acc` (mut local outside selection, compound-assigned inside selection)
  // - shadowed variable `shadow` (declared outside AND redeclared inside selection -> NOT an external input!)
  // - member field access `cfg.bias` -> `cfg` is an input, `bias` is NOT a free variable!
  // - live-out variable `result` (declared inside selection, read + reassigned after selection)
  // - internal-only local `tmp` (declared & used only inside selection)
  // - inner loop `break` (contained inside selection -> NOT an external exit!)
  // - external `return` and error propagation `?` (crossing selection boundary -> ARE controlFlowExits!)
  const std::string src =
      "fn compute(scale: i32, cfg: Config) -> Result<i32, Err> {\n"
      "    let mut acc: i32 = 0;\n"
      "    let shadow: i32 = 9;\n"
      "    // --- SELECTION BEGIN ---\n"
      "    let shadow = 1;\n"
      "    let tmp = shadow + scale + cfg.bias;\n"
      "    acc += tmp;\n"
      "    let mut result: i32 = acc?;\n"
      "    for i in 0..3 { break; }\n"
      "    if result < 0 { return Err(e); }\n"
      "    // --- SELECTION END ---\n"
      "    result = result + 1;\n"
      "    Ok(result)\n"
      "}\n";

  AstArena arena(src);
  const NodeId modId = arena.addNode(AstNodeKind::Module, SyntaxSpan{0, src.size(), 0, 0});
  const NodeId fnId = arena.addNode(AstNodeKind::FnDecl, SyntaxSpan{0, src.size(), 0, 0}, modId);
  arena.nodeMut(fnId).nameSpan = spanOf(src, "compute");

  // Parameters: `scale: i32`, `cfg: Config`
  const NodeId pScale = arena.addNode(AstNodeKind::Param, spanOf(src, "scale: i32"), fnId);
  arena.nodeMut(pScale).nameSpan = spanOf(src, "scale");
  arena.nodeMut(pScale).typeSpan = spanOf(src, "i32", pScale ? arena.node(pScale).span.start : 0);

  const NodeId pCfg = arena.addNode(AstNodeKind::Param, spanOf(src, "cfg: Config"), fnId);
  arena.nodeMut(pCfg).nameSpan = spanOf(src, "cfg");
  arena.nodeMut(pCfg).typeSpan = spanOf(src, "Config");

  const std::size_t bodyOpen = src.find('{');
  const NodeId fnBody =
      arena.addNode(AstNodeKind::Block, SyntaxSpan{bodyOpen, src.size() - 1, 0, 0}, fnId);

  // Outer declarations: `acc` (mut), `shadow`
  const NodeId declAcc = arena.addNode(AstNodeKind::VarDecl, spanOf(src, "let mut acc: i32 = 0;"), fnBody);
  arena.nodeMut(declAcc).nameSpan = spanOf(src, "acc");
  arena.nodeMut(declAcc).typeSpan = spanOf(src, "i32", arena.node(declAcc).span.start);
  arena.nodeMut(declAcc).flags = AstNodeFlags::IsMutable;

  const NodeId declOuterShadow =
      arena.addNode(AstNodeKind::VarDecl, spanOf(src, "let shadow: i32 = 9;"), fnBody);
  arena.nodeMut(declOuterShadow).nameSpan = spanOf(src, "shadow");
  arena.nodeMut(declOuterShadow).typeSpan = spanOf(src, "i32", arena.node(declOuterShadow).span.start);

  const std::size_t selStart = src.find("let shadow = 1;");
  const std::size_t selEnd = src.find("    // --- SELECTION END ---");
  const SyntaxSpan selSpan{selStart, selEnd, 4, 4};

  // Inner shadowed `let shadow = 1;`
  const NodeId declInnerShadow =
      arena.addNode(AstNodeKind::VarDecl, spanOf(src, "let shadow = 1;"), fnBody);
  arena.nodeMut(declInnerShadow).nameSpan = spanOf(src, "shadow", selStart);

  // `let tmp = shadow + scale + cfg.bias;`
  const NodeId declTmp =
      arena.addNode(AstNodeKind::VarDecl, spanOf(src, "let tmp = shadow + scale + cfg.bias;"), fnBody);
  arena.nodeMut(declTmp).nameSpan = spanOf(src, "tmp", selStart);
  const std::size_t tmpLine = arena.node(declTmp).span.start;
  (void)arena.addNode(AstNodeKind::IdentExpr, spanOf(src, "shadow", tmpLine), declTmp);
  (void)arena.addNode(AstNodeKind::IdentExpr, spanOf(src, "scale", tmpLine), declTmp);
  const NodeId memExpr = arena.addNode(AstNodeKind::MemberExpr, spanOf(src, "cfg.bias", tmpLine), declTmp);
  (void)arena.addNode(AstNodeKind::IdentExpr, spanOf(src, "cfg", tmpLine), memExpr);
  (void)arena.addNode(AstNodeKind::IdentExpr, spanOf(src, "bias", tmpLine), memExpr);  // member field!

  // `acc += tmp;`
  const NodeId assignAcc = arena.addNode(AstNodeKind::AssignExpr, spanOf(src, "acc += tmp;"), fnBody);
  arena.nodeMut(assignAcc).flags = AstNodeFlags::IsCompoundAssign;
  const std::size_t assignPos = arena.node(assignAcc).span.start;
  (void)arena.addNode(AstNodeKind::IdentExpr, spanOf(src, "acc", assignPos), assignAcc);
  (void)arena.addNode(AstNodeKind::IdentExpr, spanOf(src, "tmp", assignPos), assignAcc);

  // `let mut result: i32 = acc?;`
  const NodeId declResult =
      arena.addNode(AstNodeKind::VarDecl, spanOf(src, "let mut result: i32 = acc?;"), fnBody);
  arena.nodeMut(declResult).nameSpan = spanOf(src, "result", selStart);
  arena.nodeMut(declResult).typeSpan = spanOf(src, "i32", arena.node(declResult).span.start);
  arena.nodeMut(declResult).flags = AstNodeFlags::IsMutable;
  const NodeId errProp =
      arena.addNode(AstNodeKind::ErrorPropagationExpr, spanOf(src, "acc?", arena.node(declResult).span.start), declResult);
  arena.nodeMut(errProp).flags = AstNodeFlags::HasErrorPropagation;
  arena.nodeMut(errProp).operatorSpan = spanOf(src, "?", arena.node(errProp).span.start);
  (void)arena.addNode(AstNodeKind::IdentExpr, spanOf(src, "acc", arena.node(errProp).span.start), errProp);

  // Inner loop `for i in 0..3 { break; }` completely inside selection
  const NodeId innerFor = arena.addNode(AstNodeKind::ForStmt, spanOf(src, "for i in 0..3 { break; }"), fnBody);
  const NodeId innerBreak = arena.addNode(AstNodeKind::BreakStmt, spanOf(src, "break;", arena.node(innerFor).span.start), innerFor);
  (void)innerBreak;

  // `if result < 0 { return Err(e); }`
  const NodeId ifStmt = arena.addNode(AstNodeKind::IfStmt, spanOf(src, "if result < 0 { return Err(e); }"), fnBody);
  (void)arena.addNode(AstNodeKind::IdentExpr, spanOf(src, "result", arena.node(ifStmt).span.start), ifStmt);
  (void)arena.addNode(AstNodeKind::ReturnStmt, spanOf(src, "return Err(e);", arena.node(ifStmt).span.start), ifStmt);

  // After selection: `result = result + 1;` and `Ok(result)`
  const NodeId afterAssign = arena.addNode(AstNodeKind::AssignExpr, spanOf(src, "result = result + 1;"), fnBody);
  const std::size_t afterPos = arena.node(afterAssign).span.start;
  (void)arena.addNode(AstNodeKind::IdentExpr, spanOf(src, "result", afterPos), afterAssign);
  (void)arena.addNode(AstNodeKind::IdentExpr, spanOf(src, "result", afterPos + 7), afterAssign);
  const NodeId okCall = arena.addNode(AstNodeKind::CallExpr, spanOf(src, "Ok(result)"), fnBody);
  (void)arena.addNode(AstNodeKind::IdentExpr, spanOf(src, "result", arena.node(okCall).span.start), okCall);

  const ScopeGraph sg = ScopeGraph::build(arena, modId);
  const SelectionFlowAnalysis flow = sg.analyzeSelectionFlow(arena, selSpan);

  // Check inputs: must include `scale`, `cfg`, `acc`; must NOT include `shadow`, `bias`, `tmp`, `result`!
  std::vector<std::string> inputNames;
  for (const auto& b : flow.inputs) inputNames.push_back(b.name);
  QCOMPARE(inputNames, (std::vector<std::string>{"scale", "cfg", "acc"}));

  // Check mutatedInputs: `acc` was compound-assigned inside selection!
  std::vector<std::string> mutatedNames;
  for (const auto& b : flow.mutatedInputs) mutatedNames.push_back(b.name);
  QCOMPARE(mutatedNames, (std::vector<std::string>{"acc"}));

  // Check live-out outputs: `result` declared inside selection and both read & reassigned after!
  QCOMPARE(flow.outputs.size(), std::size_t{1});
  QCOMPARE(flow.outputs[0].symbol.name, std::string("result"));
  QVERIFY(flow.outputs[0].readAfter);
  QVERIFY(flow.outputs[0].reassignedAfter);

  // Check internal-only locals: `shadow` and `tmp` did not escape!
  std::vector<std::string> internalNames;
  for (const auto& b : flow.internalLocals) internalNames.push_back(b.name);
  QVERIFY(std::find(internalNames.begin(), internalNames.end(), "tmp") != internalNames.end());
  QVERIFY(std::find(internalNames.begin(), internalNames.end(), "shadow") != internalNames.end());

  // Check controlFlowExits: ErrorPropagation (`?`) and Return MUST be reported; inner loop `break` MUST NOT!
  bool sawReturn = false;
  bool sawErrProp = false;
  bool sawBreak = false;
  std::string errPropDetail;
  for (const auto& ex : flow.controlFlowExits) {
    if (ex.kind == ControlFlowExitKind::Return) sawReturn = true;
    if (ex.kind == ControlFlowExitKind::ErrorPropagation) {
      sawErrProp = true;
      errPropDetail = ex.detail;
    }
    if (ex.kind == ControlFlowExitKind::Break) sawBreak = true;
  }
  QVERIFY(sawReturn);
  QVERIFY(sawErrProp);
  QCOMPARE(errPropDetail, std::string("error propagation '?' exits selection"));
  QVERIFY(!sawBreak);
}

void TestStructuralAstRefactorCore::testInlineSafetyAnalyzer() {
  const std::string src =
      "fn helper(x: i32) -> i32 {\n"
      "    defer cleanup();\n"
      "    let tmp = x + x;\n"
      "    if tmp > 0 { return tmp; }\n"
      "    return tmp + outer_v;\n"
      "}\n"
      "fn caller() {\n"
      "    let tmp = 99;\n"
      "    let v = helper(side_fx());\n"
      "    let p = helper(42);\n"
      "}\n";

  AstArena arena(src);
  const NodeId modId = arena.addNode(AstNodeKind::Module, SyntaxSpan{0, src.size(), 0, 0});

  // Callee `helper(x)`
  const NodeId helperFn = arena.addNode(AstNodeKind::FnDecl, spanOf(src, "fn helper"), modId);
  arena.nodeMut(helperFn).nameSpan = spanOf(src, "helper");
  const NodeId paramX = arena.addNode(AstNodeKind::Param, spanOf(src, "x: i32"), helperFn);
  arena.nodeMut(paramX).nameSpan = spanOf(src, "x");
  const std::size_t hOpen = src.find('{');
  const std::size_t hClose = src.find("}\nfn caller");
  const NodeId helperBody =
      arena.addNode(AstNodeKind::Block, SyntaxSpan{hOpen, hClose + 1, 0, 0}, helperFn);

  const NodeId deferNode = arena.addNode(AstNodeKind::DeferStmt, spanOf(src, "defer cleanup();"), helperBody);
  const NodeId tmpDecl = arena.addNode(AstNodeKind::VarDecl, spanOf(src, "let tmp = x + x;"), helperBody);
  arena.nodeMut(tmpDecl).nameSpan = spanOf(src, "tmp", hOpen);
  const std::size_t x1Pos = src.find("x + x");
  (void)arena.addNode(AstNodeKind::IdentExpr, SyntaxSpan{x1Pos, x1Pos + 1, 2, 14}, tmpDecl);
  (void)arena.addNode(AstNodeKind::IdentExpr, SyntaxSpan{x1Pos + 4, x1Pos + 5, 2, 18}, tmpDecl);
  (void)arena.addNode(AstNodeKind::ReturnStmt, spanOf(src, "return tmp;"), helperBody);
  (void)arena.addNode(AstNodeKind::ReturnStmt, spanOf(src, "return tmp + outer_v;"), helperBody);
  (void)deferNode;

  // Caller `caller()` with colliding `let tmp = 99;`
  const std::size_t cStart = src.find("fn caller()");
  const NodeId callerFn = arena.addNode(AstNodeKind::FnDecl, SyntaxSpan{cStart, src.size(), 6, 0}, modId);
  const std::size_t cOpen = src.find('{', cStart);
  const NodeId callerBody =
      arena.addNode(AstNodeKind::Block, SyntaxSpan{cOpen, src.size() - 1, 6, 12}, callerFn);
  const NodeId callerTmp = arena.addNode(AstNodeKind::VarDecl, spanOf(src, "let tmp = 99;", cStart), callerBody);
  arena.nodeMut(callerTmp).nameSpan = spanOf(src, "tmp", cStart);

  const NodeId sideFxArg = arena.addNode(AstNodeKind::CallExpr, spanOf(src, "side_fx()", cStart), callerBody);
  const NodeId pureArg = arena.addNode(AstNodeKind::Literal, spanOf(src, "42", cStart), callerBody);

  const ScopeGraph sg = ScopeGraph::build(arena, modId);
  const ScopeId callerScope = sg.scopeForNode(callerBody);
  QVERIFY(callerScope != kInvalidScopeId);

  // 1. Pure literal arg used twice in a tiny single-expression body -> safe, no temp binding needed!
  {
    AstArena pureArena("fn sq(x: i32) -> i32 { x + x }\nfn main() { sq(42); }\n");
    const std::string_view psrc = pureArena.source();
    const NodeId m = pureArena.addNode(AstNodeKind::Module, SyntaxSpan{0, psrc.size(), 0, 0});
    const NodeId f = pureArena.addNode(AstNodeKind::FnDecl, spanOf(psrc, "fn sq(x: i32) -> i32 { x + x }"), m);
    const NodeId px = pureArena.addNode(AstNodeKind::Param, spanOf(psrc, "x: i32"), f);
    pureArena.nodeMut(px).nameSpan = spanOf(psrc, "x");
    const NodeId fb = pureArena.addNode(AstNodeKind::Block, spanOf(psrc, "{ x + x }"), f);
    const std::size_t bx = psrc.find("x + x");
    (void)pureArena.addNode(AstNodeKind::IdentExpr, SyntaxSpan{bx, bx + 1, 0, 23}, fb);
    (void)pureArena.addNode(AstNodeKind::IdentExpr, SyntaxSpan{bx + 4, bx + 5, 0, 27}, fb);
    const NodeId mainB = pureArena.addNode(AstNodeKind::Block, spanOf(psrc, "{ sq(42); }"), m);
    const NodeId lit = pureArena.addNode(AstNodeKind::Literal, spanOf(psrc, "42"), mainB);
    const ScopeGraph psg = ScopeGraph::build(pureArena, m);

    InlineSafetyRequest req;
    req.arena = &pureArena;
    req.scopeGraph = &psg;
    req.bodyOrInitializerNode = fb;
    req.targetUseSiteNode = lit;
    req.targetScope = psg.scopeForNode(mainB);
    req.paramNodes = {px};
    req.argNodes = {lit};
    const InlineSafetyResult res = analyzeInlineSafety(req);
    QVERIFY(res.canInlineDirectly);
    QVERIFY(!res.requiresTempBindings);
    QVERIFY(res.alphaRenames.empty());
    QVERIFY(res.warnings.empty());
  }

  // 2. Side-effecting call arg used twice + colliding `tmp` + `defer` + multiple returns!
  {
    InlineSafetyRequest req;
    req.arena = &arena;
    req.scopeGraph = &sg;
    req.bodyOrInitializerNode = helperBody;
    req.targetUseSiteNode = sideFxArg;
    req.targetScope = callerScope;
    req.paramNodes = {paramX};
    req.argNodes = {sideFxArg};
    const InlineSafetyResult res = analyzeInlineSafety(req);

    QVERIFY(!res.canInlineDirectly);
    QVERIFY(res.requiresTempBindings);
    QCOMPARE(res.tempBindingParamIndices, (std::vector<std::size_t>{0}));

    // Colliding local `tmp` inside callee triggers deterministic alpha-rename -> `tmp_1`!
    QCOMPARE(res.alphaRenames.size(), std::size_t{1});
    QCOMPARE(res.alphaRenames[0].originalName, std::string("tmp"));
    QCOMPARE(res.alphaRenames[0].renamedName, std::string("tmp_1"));

    // Defer scope shift and multiple returns both flagged with clear risks & warnings!
    const auto hasRisk = [&](InlineRiskKind k) {
      return std::find(res.risks.begin(), res.risks.end(), k) != res.risks.end();
    };
    QVERIFY(hasRisk(InlineRiskKind::MultiUseSideEffectArg));
    QVERIFY(hasRisk(InlineRiskKind::NameCapture));
    QVERIFY(hasRisk(InlineRiskKind::DeferOrDropScopeShift));
    QVERIFY(hasRisk(InlineRiskKind::MultipleReturns));
    QVERIFY(!res.warnings.empty());
  }
  (void)pureArg;
}

void TestStructuralAstRefactorCore::testFreshNameGeneratorReindenterAndArenaDepthCap() {
  // 1. Fresh-name generator skips keywords and occupied names.
  const std::unordered_set<std::string> occupied{"helper", "helper_1", "match"};
  const std::vector<std::string_view> keywords{"fn", "let", "match", "defer", "return"};
  QCOMPARE(generateFreshName("helper", occupied, keywords), std::string("helper_2"));
  QCOMPARE(generateFreshName("match", occupied, keywords), std::string("match_1"));
  QCOMPARE(generateFreshName("fresh", occupied, keywords), std::string("fresh"));

  // 2. Block re-indenter preserves relative nesting for spaces and tabs and preserves CRLF.
  const std::string spacedBlock =
      "        if cond {\n"
      "            do_work();\n"
      "\n"
      "        }\n";
  const IndentationStyle fourSpaces{false, 4};
  QCOMPARE(reindentBlock(spacedBlock, "    ", fourSpaces, "\n"),
           std::string("    if cond {\n        do_work();\n\n    }\n"));

  const IndentationStyle tabStyle{true, 4};
  QCOMPARE(reindentBlock(spacedBlock, "\t", tabStyle, "\r\n"),
           std::string("\tif cond {\r\n\t\tdo_work();\r\n\r\n\t}\r\n"));

  // 3. Arena depth cap prevents stack overflow on deeply nested malformed AST (depth 5000).
  AstArena deepArena("{{{{...}}}}");
  NodeId cur = deepArena.addNode(AstNodeKind::Module, SyntaxSpan{0, 11, 0, 0});
  for (int i = 0; i < 5000; ++i) {
    const NodeId next = deepArena.addNode(AstNodeKind::Block, SyntaxSpan{0, 11, 0, 0}, cur);
    if (next == kInvalidNodeId) break;
    cur = next;
  }
  QVERIFY(deepArena.depthLimitHit());
  QVERIFY(deepArena.nodeCount() <= AstArena::kDefaultMaxDepth + 2);

  // Iterative ScopeGraph::build & walkPreOrder terminate cleanly without recursion or crash.
  std::size_t visited = 0;
  deepArena.walkPreOrder(0, [&](const AstNode&) { ++visited; });
  QCOMPARE(visited, deepArena.nodeCount());
  const ScopeGraph deepSg = ScopeGraph::build(deepArena, 0);
  QVERIFY(deepSg.scopeCount() > 0);
}

void TestStructuralAstRefactorCore::testOperatorSpanLifetimeAfterTemporarySourceDestroyed() {
  // 1. Rust: parse from heap-allocated temporary buffer, clobber & destroy it, then move result.
  {
    auto buf = std::make_unique<std::string>(
        "fn compute(mut acc: i32, delta: i32) -> Result<i32, i32> {\n"
        "    let r = &mut acc;\n"
        "    acc += delta;\n"
        "    let out = check(acc)?;\n"
        "    Ok(out)\n"
        "}\n");
    rust::RustParsedFile parsed = rust::parseRustFile(*buf);
    std::fill(buf->begin(), buf->end(), 'Z');
    buf.reset();
    rust::RustParsedFile moved = std::move(parsed);

    bool sawAssign = false;
    bool sawMutBorrow = false;
    bool sawErrProp = false;
    moved.arena.walkPreOrder(moved.moduleNode, [&](const AstNode& n) {
      if (n.kind == AstNodeKind::AssignExpr) {
        sawAssign = true;
        QCOMPARE(std::string(moved.arena.textOf(n.operatorSpan)), std::string("+="));
      } else if (n.kind == AstNodeKind::UnaryExpr) {
        sawMutBorrow = true;
        QCOMPARE(std::string(moved.arena.textOf(n.operatorSpan)), std::string("&mut"));
      } else if (n.kind == AstNodeKind::ErrorPropagationExpr) {
        sawErrProp = true;
        QCOMPARE(std::string(moved.arena.textOf(n.operatorSpan)), std::string("?"));
      }
    });
    QVERIFY(sawAssign);
    QVERIFY(sawMutBorrow);
    QVERIFY(sawErrProp);

    const std::string_view ownedSrc = moved.arena.source();
    const SyntaxSpan sel =
        spanOf(ownedSrc, "let r = &mut acc;\n    acc += delta;\n    let out = check(acc)?;");
    const ScopeGraph rebuilt = ScopeGraph::build(moved.arena, moved.moduleNode);
    const SelectionFlowAnalysis flow = rebuilt.analyzeSelectionFlow(moved.arena, sel, rust::rustKeywords());
    QVERIFY(!flow.mutatedInputs.empty());
    QCOMPARE(flow.mutatedInputs[0].name, std::string("acc"));
    bool sawExit = false;
    for (const auto& ex : flow.controlFlowExits) {
      if (ex.kind == ControlFlowExitKind::ErrorPropagation) {
        sawExit = true;
        QCOMPARE(ex.detail, std::string("error propagation '?' exits selection"));
      }
    }
    QVERIFY(sawExit);
  }

  // 2. Zig: parse from heap-allocated temporary buffer, clobber & destroy it, then move result.
  {
    auto buf = std::make_unique<std::string>(
        "fn compute(acc_in: i32, delta: i32) !i32 {\n"
        "    var acc: i32 = acc_in;\n"
        "    const ptr = &acc;\n"
        "    acc += delta;\n"
        "    const out = try check(acc);\n"
        "    return out;\n"
        "}\n");
    zig::ZigParsedFile parsed = zig::parseZigFile(*buf);
    std::fill(buf->begin(), buf->end(), 'Z');
    buf.reset();
    zig::ZigParsedFile moved = std::move(parsed);

    bool sawAssign = false;
    bool sawAddrOf = false;
    bool sawTry = false;
    moved.arena.walkPreOrder(moved.moduleNode, [&](const AstNode& n) {
      if (n.kind == AstNodeKind::AssignExpr) {
        sawAssign = true;
        QCOMPARE(std::string(moved.arena.textOf(n.operatorSpan)), std::string("+="));
      } else if (n.kind == AstNodeKind::UnaryExpr) {
        sawAddrOf = true;
        QCOMPARE(std::string(moved.arena.textOf(n.operatorSpan)), std::string("&"));
      } else if (n.kind == AstNodeKind::ErrorPropagationExpr) {
        sawTry = true;
        QCOMPARE(std::string(moved.arena.textOf(n.operatorSpan)), std::string("try"));
      }
    });
    QVERIFY(sawAssign);
    QVERIFY(sawAddrOf);
    QVERIFY(sawTry);

    const std::string_view ownedSrc = moved.arena.source();
    const SyntaxSpan sel =
        spanOf(ownedSrc, "const ptr = &acc;\n    acc += delta;\n    const out = try check(acc);");
    const ScopeGraph rebuilt = ScopeGraph::build(moved.arena, moved.moduleNode);
    const SelectionFlowAnalysis flow = rebuilt.analyzeSelectionFlow(moved.arena, sel, zig::zigKeywords());
    QVERIFY(!flow.mutatedInputs.empty());
    QCOMPARE(flow.mutatedInputs[0].name, std::string("acc"));
    bool sawExit = false;
    for (const auto& ex : flow.controlFlowExits) {
      if (ex.kind == ControlFlowExitKind::ErrorPropagation) {
        sawExit = true;
        QCOMPARE(ex.detail, std::string("error propagation 'try' exits selection"));
      }
    }
    QVERIFY(sawExit);
  }

  // 3. Odin: parse from heap-allocated temporary buffer, clobber & destroy it, then move result.
  {
    auto buf = std::make_unique<std::string>(
        "package demo\n"
        "compute :: proc(acc_in: int, delta: int) -> (int, bool) {\n"
        "    acc := acc_in\n"
        "    ptr := &acc\n"
        "    acc += delta\n"
        "    out := check(acc) or_return\n"
        "    return out, true\n"
        "}\n");
    odin::OdinParsedFile parsed = odin::parseOdinFile(*buf);
    std::fill(buf->begin(), buf->end(), 'Z');
    buf.reset();
    odin::OdinParsedFile moved = std::move(parsed);

    bool sawAssign = false;
    bool sawAddrOf = false;
    bool sawOrReturn = false;
    moved.arena.walkPreOrder(moved.moduleNode, [&](const AstNode& n) {
      if (n.kind == AstNodeKind::AssignExpr) {
        sawAssign = true;
        QCOMPARE(std::string(moved.arena.textOf(n.operatorSpan)), std::string("+="));
      } else if (n.kind == AstNodeKind::UnaryExpr) {
        sawAddrOf = true;
        QCOMPARE(std::string(moved.arena.textOf(n.operatorSpan)), std::string("&"));
      } else if (n.kind == AstNodeKind::ErrorPropagationExpr) {
        sawOrReturn = true;
        QCOMPARE(std::string(moved.arena.textOf(n.operatorSpan)), std::string("or_return"));
      }
    });
    QVERIFY(sawAssign);
    QVERIFY(sawAddrOf);
    QVERIFY(sawOrReturn);

    const std::string_view ownedSrc = moved.arena.source();
    const SyntaxSpan sel =
        spanOf(ownedSrc, "ptr := &acc\n    acc += delta\n    out := check(acc) or_return");
    const ScopeGraph rebuilt = ScopeGraph::build(moved.arena, moved.moduleNode);
    const SelectionFlowAnalysis flow = rebuilt.analyzeSelectionFlow(moved.arena, sel, odin::odinKeywords());
    QVERIFY(!flow.mutatedInputs.empty());
    QCOMPARE(flow.mutatedInputs[0].name, std::string("acc"));
    bool sawExit = false;
    for (const auto& ex : flow.controlFlowExits) {
      if (ex.kind == ControlFlowExitKind::ErrorPropagation) {
        sawExit = true;
        QCOMPARE(ex.detail, std::string("error propagation 'or_return' exits selection"));
      }
    }
    QVERIFY(sawExit);
  }
}

void TestStructuralAstRefactorCore::testCapabilitySyntaxLexProfileAndScopeGraphPlanLocalRename() {
  // 1. Verify composable capability SyntaxLexProfile without language presets.
  SyntaxLexProfile customProfile;
  customProfile.blockComments = BlockCommentStyle::None;
  customProfile.rawStrings = RawStringStyle::LinePrefixBackslash;
  customProfile.singleQuotes = SingleQuoteRole::CharOrLifetimeTick;
  customProfile.atIdentifiers = AtIdentifierStyle::QuotedOrBuiltin;
  customProfile.rawHashIdentifiers = true;

  const std::string synthSrc =
      "const s = \\\\line one }\n"
      "const q = @\"quoted id\" + @intrinsic('tag, r#match) /* not comment */\n";
  const TokenStream ts = tokenizeWithTrivia(synthSrc, customProfile);
  bool sawRaw = false;
  bool sawQuoted = false;
  bool sawBuiltin = false;
  bool sawLifetime = false;
  bool sawRawIdent = false;
  bool sawSlash = false;
  for (const auto& t : ts.tokens) {
    if (t.kind == TriviaTokenKind::RawString) sawRaw = true;
    if (t.kind == TriviaTokenKind::Identifier && t.text(synthSrc) == "@\"quoted id\"") sawQuoted = true;
    if (t.kind == TriviaTokenKind::Builtin && t.text(synthSrc) == "@intrinsic") sawBuiltin = true;
    if (t.kind == TriviaTokenKind::Lifetime && t.text(synthSrc) == "'tag") sawLifetime = true;
    if (t.kind == TriviaTokenKind::Identifier && t.text(synthSrc) == "r#match") sawRawIdent = true;
    if (t.kind == TriviaTokenKind::Operator && t.text(synthSrc) == "/") sawSlash = true;
  }
  QVERIFY(sawRaw);
  QVERIFY(sawQuoted);
  QVERIFY(sawBuiltin);
  QVERIFY(sawLifetime);
  QVERIFY(sawRawIdent);
  QVERIFY(sawSlash);  // BlockCommentStyle::None leaves `/*` as operators rather than trivia.

  // 2. Verify ScopeGraph::planLocalRename collision, keyword guard, and custom site formatter.
  const std::string rsCode =
      "fn calc(val: i32, taken: i32) -> i32 {\n"
      "    let out = val + taken;\n"
      "    out + val\n"
      "}\n";
  const rust::RustParsedFile parsed = rust::parseRustFile(rsCode);
  QVERIFY(!parsed.functions.empty());
  const SyntaxSpan valDeclSpan = spanOf(rsCode, "val");

  // Keyword callback rejection.
  const auto kwRes = parsed.scopeGraph.planLocalRename(LocalRenameOptions{
      .targetSpan = valDeclSpan,
      .newName = "fn",
      .collisionScopeSpan = parsed.functions[0].fullSpan,
      .enclosingContainerName = parsed.functions[0].name,
      .isReservedKeywordFn = &rust::isRustKeyword,
      .formatReferenceReplacementFn = {},
  });
  QVERIFY(!kwRes.has_value());
  QCOMPARE(kwRes.error().code, RefactorErrorCode::InvalidArguments);

  // Scope collision rejection (`taken` already declared in `calc`).
  const auto colRes = parsed.scopeGraph.planLocalRename(LocalRenameOptions{
      .targetSpan = valDeclSpan,
      .newName = "taken",
      .collisionScopeSpan = parsed.functions[0].fullSpan,
      .enclosingContainerName = parsed.functions[0].name,
      .isReservedKeywordFn = &rust::isRustKeyword,
      .formatReferenceReplacementFn = {},
  });
  QVERIFY(!colRes.has_value());
  QCOMPARE(colRes.error().code, RefactorErrorCode::SemanticConflict);

  // Custom reference formatter updates references while keeping declaration verbatim.
  const auto okRes = parsed.scopeGraph.planLocalRename(LocalRenameOptions{
      .targetSpan = valDeclSpan,
      .newName = "delta",
      .collisionScopeSpan = parsed.functions[0].fullSpan,
      .enclosingContainerName = parsed.functions[0].name,
      .isReservedKeywordFn = &rust::isRustKeyword,
      .formatReferenceReplacementFn =
          [](const SymbolReference&, std::string_view oldNm, std::string_view newNm) {
            return std::string(oldNm) + "_" + std::string(newNm);
          },
  });
  QVERIFY(okRes.has_value() && okRes->has_value());
  QCOMPARE((*okRes)->edits.size(), std::size_t{3});
  QCOMPARE((*okRes)->edits[0].replacementUtf8, std::string("delta"));
  QCOMPARE((*okRes)->edits[1].replacementUtf8, std::string("val_delta"));
  QCOMPARE((*okRes)->edits[2].replacementUtf8, std::string("val_delta"));

  // 3. PatchSet::validate delegates file-operation validation to RefactorValidator::validatePlan.
  PatchSet badCreate;
  FileEdit emptyCreate;
  emptyCreate.kind = FileEditKind::CreateFile;
  badCreate.fileEdits.push_back(emptyCreate);
  const auto valBad = badCreate.validate({});
  QVERIFY(!valBad.has_value());
  QCOMPARE(valBad.error().code, RefactorErrorCode::InvalidEdits);
}

QTEST_MAIN(TestStructuralAstRefactorCore)
#include "test_structural_ast_refactor_core.moc"
