/**
 * @file test_zig_refactor_engine.cpp
 * @brief Red-Green TDD unit tests for GridLock's AST-backed Zig refactoring engine:
 *        Zig lexer/parser edge cases, scope-aware rename (labels, @"...", skips // and \\),
 *        extract const/var/top-level const, extract fn/method (!T, *T, multi-out struct, defer warn),
 *        inline const/fn (labeled block value rewrite, side-effect temp bindings, alpha-rename),
 *        change signature, free fn <-> struct method, move to sibling .zig file, organize/prune
 *        @import, const <-> var, invert if (incl. payload capture refusal), if/else-if <-> switch,
 *        fill struct fields & enum switch prongs, catch unreachable <-> try, wrap/unwrap, test stub,
 *        multiline trailing-comma toggle, zero block-comment actions, zls dedup, and live
 *        `zig ast-check` + `zig test` verification.
 */

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <string>
#include <unordered_map>

#include "core/lsp/WorkspaceEditApplier.hpp"
#include "core/refactor/LspRefactorAdapter.hpp"
#include "core/refactor/RefactorService.hpp"
#include "core/refactor/RefactorValidator.hpp"
#include "core/refactor/languages/BuiltinRefactorProviders.hpp"
#include "core/refactor/zig/ZigCoreRefactors.hpp"
#include "core/refactor/zig/ZigParser.hpp"
#include "core/refactor/zig/ZigRefactorProvider.hpp"
#include "core/refactor/zig/ZigStructuralRefactors.hpp"

using namespace gridlock::core;
using namespace gridlock::core::refactor;
using namespace gridlock::core::refactor::ast;
using namespace gridlock::core::refactor::zig;

namespace {

SyntaxSpan findSpan(std::string_view src, std::string_view needle, std::size_t from = 0) {
  const std::size_t pos = src.find(needle, from);
  if (pos == std::string_view::npos) return {};
  return SyntaxSpan{static_cast<std::uint64_t>(pos),
                    static_cast<std::uint64_t>(pos + needle.size()), 0, 0};
}

std::string applyOrFail(const std::expected<PatchSet, RefactorError>& res,
                        std::string_view src,
                        const DocumentId& docId,
                        const DocumentRevision& rev,
                        QString* outErr = nullptr) {
  if (!res.has_value()) {
    if (outErr) *outErr = res.error().message;
    return {};
  }
  const auto applied = res->applyToString(src, docId, rev);
  if (!applied.has_value()) {
    if (outErr) *outErr = applied.error().message;
    return {};
  }
  return *applied;
}

QTemporaryDir& sharedZigCacheDir() {
  static QTemporaryDir sCache;
  return sCache;
}

bool externalToolchainTestsEnabled() {
  return qEnvironmentVariable("GRIDLOCK_TEST_EXTERNAL_TOOLCHAINS") == QLatin1String("1");
}

bool verifyZigAstCheck(const std::string& zigCode, QString* outDiag = nullptr) {
  if (!externalToolchainTestsEnabled()) {
    static bool sLogged = false;
    if (!sLogged) {
      sLogged = true;
      qInfo("[EXTERNAL TOOLCHAIN] Skipping live zig checks (set GRIDLOCK_TEST_EXTERNAL_TOOLCHAINS=1 to enable).");
    }
    return true;
  }
  const QString zig = QStandardPaths::findExecutable(QStringLiteral("zig"));
  if (zig.isEmpty()) return true;  // Skip cleanly if zig absent.
  QTemporaryDir td;
  if (!td.isValid()) return false;
  const QString srcPath = td.filePath(QStringLiteral("check.zig"));
  QFile f(srcPath);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  f.write(zigCode.data(), static_cast<qint64>(zigCode.size()));
  f.close();

  QProcess p;
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  auto& cacheDir = sharedZigCacheDir();
  env.insert(QStringLiteral("ZIG_GLOBAL_CACHE_DIR"), cacheDir.filePath(QStringLiteral("gcache")));
  env.insert(QStringLiteral("ZIG_LOCAL_CACHE_DIR"), cacheDir.filePath(QStringLiteral("lcache")));
  p.setProcessEnvironment(env);
  p.start(zig, {QStringLiteral("ast-check"), srcPath});
  if (!p.waitForFinished(15000)) return false;
  if (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0) {
    if (outDiag) *outDiag = QString::fromUtf8(p.readAllStandardError());
    return false;
  }
  return true;
}

bool verifyZigTestPasses(const std::string& zigCode, QString* outDiag = nullptr) {
  if (!externalToolchainTestsEnabled()) return true;
  const QString zig = QStandardPaths::findExecutable(QStringLiteral("zig"));
  if (zig.isEmpty()) return true;
  QTemporaryDir td;
  if (!td.isValid()) return false;
  const QString srcPath = td.filePath(QStringLiteral("unit.zig"));
  QFile f(srcPath);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  f.write(zigCode.data(), static_cast<qint64>(zigCode.size()));
  f.close();

  QProcess p;
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  auto& cacheDir = sharedZigCacheDir();
  env.insert(QStringLiteral("ZIG_GLOBAL_CACHE_DIR"), cacheDir.filePath(QStringLiteral("gcache")));
  env.insert(QStringLiteral("ZIG_LOCAL_CACHE_DIR"), cacheDir.filePath(QStringLiteral("lcache")));
  p.setProcessEnvironment(env);
  p.start(zig, {QStringLiteral("test"), srcPath});
  if (!p.waitForFinished(30000)) return false;
  if (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0) {
    if (outDiag) {
      *outDiag = QString::fromUtf8(p.readAllStandardError()) + QStringLiteral("\n") +
                 QString::fromUtf8(p.readAllStandardOutput());
    }
    return false;
  }
  return true;
}

}  // namespace

class TestZigRefactorEngine : public QObject {
  Q_OBJECT

 private slots:
  void testZigLexerAndParserEdgeCases();
  void testRenameSkipsCommentsMultilineQuotedIdentAndLabels();
  void testExtractConstVarAndTopLevelConstant();
  void testExtractFunctionErrorUnionMutPtrMethodMultiOutAndDeferWarn();
  void testInlineConstAndInlineFnLabeledBlockAndSafety();
  void testChangeSignatureAndConvertFnMethod();
  void testMoveDeclUpDownAndToSiblingFile();
  void testOrganizeImportsConstVarInvertIfAndSwitch();
  void testFillFieldsProngsCatchTryWrapTestStubAndMultiline();
  void testZeroBlockCommentsZlsDedupAndProviderRegistry();
};

void TestZigRefactorEngine::testZigLexerAndParserEdgeCases() {
  const std::string src =
      "//! Container doc comment\n"
      "const std = @import(\"std\");\n"
      "/// Struct doc comment\n"
      "pub const Vec2 = struct {\n"
      "    x: i32,\n"
      "    y: i32,\n"
      "    pub fn add(self: Vec2, other: Vec2) Vec2 {\n"
      "        return .{ .x = self.x + other.x, .y = self.y + other.y };\n"
      "    }\n"
      "};\n"
      "pub fn probe(comptime T: type, opt: ?i32) !i32 {\n"
      "    // line comment\n"
      "    const @\"type\" = 7;\n"
      "    const raw =\n"
      "        \\\\line one @\"type\" opt\n"
      "        \\\\line two\n"
      "    ;\n"
      "    _ = .{ T, raw };\n"
      "    const v = blk: {\n"
      "        if (opt) |val| {\n"
      "            break :blk val + @\"type\";\n"
      "        }\n"
      "        break :blk 0;\n"
      "    };\n"
      "    return v;\n"
      "}\n"
      "test \"probe works\" {\n"
      "    const res = try probe(i32, 3);\n"
      "    try std.testing.expectEqual(@as(i32, 10), res);\n"
      "}\n";

  const ZigParsedFile parsed = parseZigFile(src);
  QCOMPARE(parsed.imports.size(), std::size_t{1});
  QCOMPARE(parsed.imports[0].alias, std::string("std"));
  QCOMPARE(parsed.imports[0].targetPath, std::string("std"));
  QCOMPARE(parsed.containers.size(), std::size_t{1});
  QCOMPARE(parsed.containers[0].name, std::string("Vec2"));
  QCOMPARE(parsed.containers[0].fields.size(), std::size_t{2});
  QCOMPARE(parsed.functions.size(), std::size_t{2});
  QVERIFY(parsed.functions[0].isMethod);
  QVERIFY(parsed.functions[1].returnsErrorUnion);
  QVERIFY(parsed.functions[1].params[0].isComptime);
  QCOMPARE(parsed.tests.size(), std::size_t{1});

  // Unterminated string / malformed EOF does not crash or hit depth limits.
  const ZigParsedFile malformed = parseZigFile("pub fn broken(x: i32) { const s = \"unterminated");
  QVERIFY(!malformed.arena.empty());
  QVERIFY(!malformed.arena.depthLimitHit());

  // Zig has NO `/* */` block comments: `/` and `*` remain code tokens!
  const TokenStream noBlock = tokenizeWithTrivia("const x = a /* b */;", SyntaxLexProfile::zig());
  bool sawSlash = false;
  for (const auto& t : noBlock.tokens) {
    if (t.kind == TriviaTokenKind::Operator && t.text("const x = a /* b */;") == "/") sawSlash = true;
  }
  QVERIFY(sawSlash);
}

void TestZigRefactorEngine::testRenameSkipsCommentsMultilineQuotedIdentAndLabels() {
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/src/rename.zig"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  QString err;
  QString zigDiag;

  // 1. Local rename + quoted identifier `@"type"` + skip `//` and `\\` multiline strings.
  const std::string src =
      "pub fn calc(@\"type\": i32) i32 {\n"
      "    // @\"type\" in comment\n"
      "    const s =\n"
      "        \\\\@\"type\" in multiline\n"
      "    ;\n"
      "    _ = s;\n"
      "    return @\"type\" + 1;\n"
      "}\n";
  const std::string outQuoted = applyOrFail(
      planZigRename(src, docId, rev, findSpan(src, "@\"type\""), "kind_val"),
      src, docId, rev, &err);
  QVERIFY2(!outQuoted.empty(), qPrintable(err));
  QVERIFY2(outQuoted.find("pub fn calc(kind_val: i32) i32") != std::string::npos, outQuoted.c_str());
  QVERIFY2(outQuoted.find("// @\"type\" in comment") != std::string::npos, outQuoted.c_str());
  QVERIFY2(outQuoted.find("\\\\@\"type\" in multiline") != std::string::npos, outQuoted.c_str());
  QVERIFY2(outQuoted.find("return kind_val + 1;") != std::string::npos, outQuoted.c_str());
  QVERIFY2(verifyZigAstCheck(outQuoted, &zigDiag), qPrintable(zigDiag));

  // 2. Block label rename `blk:` -> `result_blk:` updates both label decl and `break :blk`.
  const std::string lblSrc =
      "pub fn compute(n: i32) i32 {\n"
      "    const v = blk: {\n"
      "        if (n > 0) break :blk n * 2;\n"
      "        break :blk 0;\n"
      "    };\n"
      "    return v;\n"
      "}\n";
  const std::string outLbl = applyOrFail(
      planZigRename(lblSrc, docId, rev, findSpan(lblSrc, "blk"), "res_blk"),
      lblSrc, docId, rev, &err);
  QVERIFY2(!outLbl.empty(), qPrintable(err));
  QVERIFY2(outLbl.find("res_blk: {") != std::string::npos, outLbl.c_str());
  QVERIFY2(outLbl.find("break :res_blk n * 2;") != std::string::npos, outLbl.c_str());
  QVERIFY2(outLbl.find("break :res_blk 0;") != std::string::npos, outLbl.c_str());
  QVERIFY2(verifyZigAstCheck(outLbl, &zigDiag), qPrintable(zigDiag));

  // 3. Cross-file rename updates sibling `.zig` importing the renamed `pub fn`.
  const std::string modSrc = "pub fn compute(v: i32) i32 {\n    return v + 1;\n}\n";
  const std::string userSrc =
      "const math = @import(\"math.zig\");\n"
      "pub fn run() i32 {\n"
      "    return math.compute(5);\n"
      "}\n";
  const DocumentId modId = DocumentId::fromPath(QStringLiteral("/ws/src/math.zig"));
  const DocumentId userId = DocumentId::fromPath(QStringLiteral("/ws/src/main.zig"));
  std::unordered_map<std::string, std::pair<std::string, DocumentRevision>> files;
  files["/ws/src/math.zig"] = {modSrc, rev};
  files["/ws/src/main.zig"] = {userSrc, rev};

  const auto crossRes = planZigCrossFileRename(
      modSrc, modId, rev, findSpan(modSrc, "compute"), "evaluate",
      {{userId, rev, userSrc}});
  QVERIFY2(crossRes.has_value(), qPrintable(crossRes.has_value() ? QString() : crossRes.error().message));
  QVERIFY(crossRes->requiresPreview);
  const auto tx = crossRes->applyTransactional(files);
  QVERIFY2(tx.has_value(), qPrintable(tx.has_value() ? QString() : tx.error().message));
  QVERIFY(files["/ws/src/math.zig"].first.find("pub fn evaluate(v: i32) i32") != std::string::npos);
  QVERIFY(files["/ws/src/main.zig"].first.find("math.evaluate(5)") != std::string::npos);
}

void TestZigRefactorEngine::testExtractConstVarAndTopLevelConstant() {
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/src/extract_var.zig"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  QString err;
  QString zigDiag;

  // 1. Multi-occurrence Extract `const`.
  const std::string src =
      "pub fn calc(a: i32, b: i32) i32 {\n"
      "    const x = (a + b) * 2;\n"
      "    const y = (a + b) + 3;\n"
      "    return x + y;\n"
      "}\n";
  const std::string outConst = applyOrFail(
      planZigExtractVariable(src, docId, rev, findSpan(src, "(a + b)"), "sum",
                             /*replaceAllOccurrences=*/true, /*forceMutable=*/false),
      src, docId, rev, &err);
  QVERIFY2(!outConst.empty(), qPrintable(err));
  QVERIFY2(outConst.find("const sum = (a + b);") != std::string::npos, outConst.c_str());
  QVERIFY2(outConst.find("const x = sum * 2;") != std::string::npos, outConst.c_str());
  QVERIFY2(outConst.find("const y = sum + 3;") != std::string::npos, outConst.c_str());
  QVERIFY2(verifyZigAstCheck(outConst, &zigDiag), qPrintable(zigDiag));

  // 2. Extract mutable `var` (verify `var acc = ...;` and `zig ast-check` once mutated).
  const std::string outVar = applyOrFail(
      planZigExtractVariable(src, docId, rev, findSpan(src, "(a + b)"), "acc",
                             /*replaceAllOccurrences=*/false, /*forceMutable=*/true),
      src, docId, rev, &err);
  QVERIFY2(outVar.find("var acc = (a + b);") != std::string::npos, outVar.c_str());
  std::string mutCheck = outVar;
  mutCheck.replace(mutCheck.find("const x = acc * 2;"), 18, "acc += 1;\n    const x = acc * 2;");
  QVERIFY2(verifyZigAstCheck(mutCheck, &zigDiag), qPrintable(zigDiag));

  // 3. Extract module-level constant strictly below `//!` doc comment and `@import` block.
  const std::string topSrc =
      "//! Math module\n"
      "const std = @import(\"std\");\n"
      "pub fn circle(r: f64) f64 {\n"
      "    _ = std;\n"
      "    return 3.14159 * r * r;\n"
      "}\n";
  const std::string outTop = applyOrFail(
      planZigExtractConstant(topSrc, docId, rev, findSpan(topSrc, "3.14159"), "pi_approx"),
      topSrc, docId, rev, &err);
  QVERIFY2(!outTop.empty(), qPrintable(err));
  QVERIFY2(outTop.find("const pi_approx = 3.14159;") != std::string::npos, outTop.c_str());
  QVERIFY(outTop.find("const std = @import") < outTop.find("const pi_approx"));
  QVERIFY2(verifyZigAstCheck(outTop, &zigDiag), qPrintable(zigDiag));
}

void TestZigRefactorEngine::testExtractFunctionErrorUnionMutPtrMethodMultiOutAndDeferWarn() {
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/src/extract_fn.zig"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  QString err;
  QString zigDiag;

  // 1. Mutated param -> `*i32` pointer + multi-output anonymous struct return!
  const std::string mutSrc =
      "const std = @import(\"std\");\n"
      "pub fn pipeline(factor: i32) i32 {\n"
      "    var acc: i32 = 2;\n"
      "    acc += factor;\n"
      "    const doubled: i32 = acc * 2;\n"
      "    const shifted: i32 = doubled + 1;\n"
      "    return acc + doubled + shifted;\n"
      "}\n"
      "test \"pipeline\" {\n"
      "    try std.testing.expectEqual(@as(i32, 26), pipeline(3));\n"
      "}\n";
  const std::size_t mStart = mutSrc.find("    acc += factor;");
  const std::size_t mEnd = mutSrc.find("    return acc + doubled + shifted;");
  const std::string outMut = applyOrFail(
      planZigExtractFunction(mutSrc, docId, rev, SyntaxSpan{mStart, mEnd, 0, 0}, "computeStep"),
      mutSrc, docId, rev, &err);
  QVERIFY2(!outMut.empty(), qPrintable(err));
  QVERIFY2(outMut.find("acc: *i32") != std::string::npos, outMut.c_str());
  QVERIFY2(outMut.find("struct {") != std::string::npos, outMut.c_str());
  QVERIFY2(outMut.find("&acc") != std::string::npos, outMut.c_str());
  QVERIFY2(verifyZigAstCheck(outMut, &zigDiag), qPrintable(zigDiag + "\n" + QString::fromStdString(outMut)));
  QVERIFY2(verifyZigTestPasses(outMut, &zigDiag), qPrintable(zigDiag + "\n" + QString::fromStdString(outMut)));

  // 2. `try` inside selection automatically produces `!i32` error-union return & `try helper(...)` call!
  const std::string trySrc =
      "const std = @import(\"std\");\n"
      "fn checkedAdd(a: i32, b: i32) !i32 {\n"
      "    if (a < 0) return error.Negative;\n"
      "    return a + b;\n"
      "}\n"
      "pub fn run(x: i32, y: i32) !i32 {\n"
      "    const s: i32 = try checkedAdd(x, y);\n"
      "    const out: i32 = s * 3;\n"
      "    return out;\n"
      "}\n"
      "test \"run\" {\n"
      "    try std.testing.expectEqual(@as(i32, 15), try run(2, 3));\n"
      "}\n";
  const std::size_t tStart = trySrc.find("    const s: i32 = try checkedAdd");
  const std::size_t tEnd = trySrc.find("    return out;");
  const std::string outTry = applyOrFail(
      planZigExtractFunction(trySrc, docId, rev, SyntaxSpan{tStart, tEnd, 0, 0}, "scaledSum"),
      trySrc, docId, rev, &err);
  QVERIFY2(!outTry.empty(), qPrintable(err));
  QVERIFY2(outTry.find("fn scaledSum(") != std::string::npos, outTry.c_str());
  QVERIFY2(outTry.find("!i32") != std::string::npos, outTry.c_str());
  QVERIFY2(outTry.find("try scaledSum(") != std::string::npos, outTry.c_str());
  QVERIFY2(verifyZigTestPasses(outTry, &zigDiag), qPrintable(zigDiag + "\n" + QString::fromStdString(outTry)));

  // 3. Method extraction inside container `struct` preserves `self: *Counter` and emits `self.bumpDelta(...)`!
  const std::string methSrc =
      "const std = @import(\"std\");\n"
      "pub const Counter = struct {\n"
      "    val: i32,\n"
      "    pub fn step(self: *Counter, delta: i32) i32 {\n"
      "        self.val += delta;\n"
      "        return self.val;\n"
      "    }\n"
      "};\n"
      "test \"counter\" {\n"
      "    var c = Counter{ .val = 4 };\n"
      "    try std.testing.expectEqual(@as(i32, 9), c.step(5));\n"
      "}\n";
  const std::string outMeth = applyOrFail(
      planZigExtractFunction(methSrc, docId, rev, findSpan(methSrc, "        self.val += delta;\n"), "bumpDelta"),
      methSrc, docId, rev, &err);
  QVERIFY2(!outMeth.empty(), qPrintable(err));
  QVERIFY2(outMeth.find("fn bumpDelta(self: *Counter, delta: i32) void") != std::string::npos, outMeth.c_str());
  QVERIFY2(outMeth.find("self.bumpDelta(delta);") != std::string::npos, outMeth.c_str());
  QVERIFY2(verifyZigTestPasses(outMeth, &zigDiag), qPrintable(zigDiag + "\n" + QString::fromStdString(outMeth)));

  // 4. `defer` split warning when selection splits a resource from its `defer` cleanup!
  const std::string deferSrc =
      "fn release(h: i32) void { _ = h; }\n"
      "pub fn work(seed: i32) i32 {\n"
      "    const handle: i32 = seed + 1;\n"
      "    defer release(handle);\n"
      "    const doubled: i32 = handle * 2;\n"
      "    return doubled;\n"
      "}\n";
  const std::size_t dStart = deferSrc.find("    const handle: i32");
  const std::size_t dEnd = deferSrc.find("    const doubled: i32");
  const auto dRes = planZigExtractFunction(deferSrc, docId, rev, SyntaxSpan{dStart, dEnd, 0, 0}, "initHandle");
  QVERIFY2(dRes.has_value(), qPrintable(dRes.has_value() ? QString() : dRes.error().message));
  QVERIFY(!dRes->warnings.empty());
  QVERIFY(dRes->requiresPreview);
}

void TestZigRefactorEngine::testInlineConstAndInlineFnLabeledBlockAndSafety() {
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/src/inline.zig"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  QString err;
  QString zigDiag;

  // 1. Inline `const` wraps `a + b` as `(a + b) * 2`.
  const std::string varSrc =
      "pub fn compute(a: i32, b: i32) i32 {\n"
      "    const sum = a + b;\n"
      "    return sum * 2;\n"
      "}\n";
  const std::string outVar = applyOrFail(
      planZigInlineVariable(varSrc, docId, rev, findSpan(varSrc, "sum")),
      varSrc, docId, rev, &err);
  QVERIFY2(!outVar.empty(), qPrintable(err));
  QVERIFY2(outVar.find("const sum") == std::string::npos, outVar.c_str());
  QVERIFY2(outVar.find("(a + b) * 2") != std::string::npos, outVar.c_str());
  QVERIFY2(verifyZigAstCheck(outVar, &zigDiag), qPrintable(zigDiag));

  // 2. Side-effecting initializer referenced 2+ times is refused cleanly.
  const std::string sideFx =
      "fn nextId() i32 { return 1; }\n"
      "pub fn bad() i32 {\n"
      "    const id = nextId();\n"
      "    return id + id;\n"
      "}\n";
  const auto refused = planZigInlineVariable(sideFx, docId, rev, findSpan(sideFx, "id", 30));
  QVERIFY(!refused.has_value());
  QCOMPARE(refused.error().code, RefactorErrorCode::SemanticConflict);

  // 3. Inline `fn`: multi-statement value-returning body wraps in labeled block `blk: { ... break :blk ...; }`,
  //    emits temp `const x = sideEffect();`, and alpha-renames colliding `tmp`!
  const std::string fnSrc =
      "const std = @import(\"std\");\n"
      "fn sideEffect() i32 { return 3; }\n"
      "fn doublePlus(x: i32) i32 {\n"
      "    const tmp = x + x;\n"
      "    return tmp + 1;\n"
      "}\n"
      "pub fn caller() i32 {\n"
      "    const tmp = 10;\n"
      "    const r = doublePlus(sideEffect());\n"
      "    return tmp + r;\n"
      "}\n"
      "test \"inline fn\" {\n"
      "    try std.testing.expectEqual(@as(i32, 17), caller());\n"
      "}\n";
  const std::size_t callPos = fnSrc.find("doublePlus(sideEffect())");
  const std::string outFn = applyOrFail(
      planZigInlineFunction(fnSrc, docId, rev, SyntaxSpan{callPos, callPos + 10, 0, 0}),
      fnSrc, docId, rev, &err);
  QVERIFY2(!outFn.empty(), qPrintable(err));
  QVERIFY2(outFn.find("const x = sideEffect();") != std::string::npos, outFn.c_str());
  QVERIFY2(outFn.find("const tmp_1 = x + x;") != std::string::npos, outFn.c_str());
  QVERIFY2(outFn.find("break :") != std::string::npos, outFn.c_str());
  QVERIFY2(verifyZigTestPasses(outFn, &zigDiag), qPrintable(zigDiag + "\n" + QString::fromStdString(outFn)));
}

void TestZigRefactorEngine::testChangeSignatureAndConvertFnMethod() {
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/src/sig.zig"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  QString err;
  QString zigDiag;

  // 1. Change Signature: reorder, rename, remove, add param with default arg, toggle `pub`, add `!`.
  const std::string sigSrc =
      "fn combine(a: i32, unused: i32, b: i32) i32 {\n"
      "    _ = unused;\n"
      "    return a * 10 + b;\n"
      "}\n"
      "pub fn run() i32 {\n"
      "    return combine(1, 99, 2);\n"
      "}\n";
  ZigSignatureChange chg;
  chg.makePublic = true;
  chg.newParams = {
      ZigParamSpec{2, "b", "i32", ""},
      ZigParamSpec{0, "first", "i32", ""},
      ZigParamSpec{-1, "scale", "i32", "1"},
  };
  const auto sigRes = planZigChangeSignature(sigSrc, docId, rev, findSpan(sigSrc, "combine"), chg);
  QVERIFY2(sigRes.has_value(), qPrintable(sigRes.has_value() ? QString() : sigRes.error().message));
  QVERIFY(sigRes->requiresPreview);
  const std::string outSig = applyOrFail(sigRes, sigSrc, docId, rev, &err);
  QVERIFY2(outSig.find("pub fn combine(b: i32, first: i32, scale: i32) i32") != std::string::npos, outSig.c_str());
  QVERIFY2(outSig.find("combine(2, 1, 1)") != std::string::npos, outSig.c_str());
  QVERIFY2(outSig.find("return first * 10 + b;") != std::string::npos, outSig.c_str());
  QVERIFY2(verifyZigAstCheck(outSig, &zigDiag), qPrintable(zigDiag));

  // 2. Convert free `fn scaleVec(v: *const Vec2, k: i32)` -> container method inside `const Vec2 = struct`.
  const std::string freeSrc =
      "const std = @import(\"std\");\n"
      "pub const Vec2 = struct {\n"
      "    x: i32,\n"
      "    y: i32,\n"
      "};\n"
      "pub fn scaleVec(v: *const Vec2, k: i32) i32 {\n"
      "    return v.x * k + v.y * k;\n"
      "}\n"
      "pub fn demo() i32 {\n"
      "    const p = Vec2{ .x = 2, .y = 3 };\n"
      "    return scaleVec(&p, 4);\n"
      "}\n"
      "test \"method\" {\n"
      "    try std.testing.expectEqual(@as(i32, 20), demo());\n"
      "}\n";
  const std::string outMethod = applyOrFail(
      planZigConvertFnMethod(freeSrc, docId, rev, findSpan(freeSrc, "scaleVec")),
      freeSrc, docId, rev, &err);
  QVERIFY2(!outMethod.empty(), qPrintable(err));
  QVERIFY2(outMethod.find("pub fn scaleVec(self: *const Vec2, k: i32) i32") != std::string::npos, outMethod.c_str());
  QVERIFY2(outMethod.find("p.scaleVec(4)") != std::string::npos, outMethod.c_str());
  QVERIFY2(verifyZigTestPasses(outMethod, &zigDiag), qPrintable(zigDiag + "\n" + QString::fromStdString(outMethod)));
}

void TestZigRefactorEngine::testMoveDeclUpDownAndToSiblingFile() {
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/src/root.zig"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  QString err;
  QString zigDiag;

  const std::string upSrc = "fn first() i32 {\n    return 1;\n}\n\nfn second() i32 {\n    return 2;\n}\n";
  const std::string movedUp = applyOrFail(
      planZigMoveDeclUpDown(upSrc, docId, rev, findSpan(upSrc, "second"), true),
      upSrc, docId, rev, &err);
  QVERIFY2(movedUp.find("fn second") < movedUp.find("fn first"), movedUp.c_str());
  QVERIFY2(verifyZigAstCheck(movedUp, &zigDiag), qPrintable(zigDiag));

  const std::string fileSrc =
      "fn helper(x: i32) i32 {\n"
      "    return x + 1;\n"
      "}\n"
      "pub fn entry() i32 {\n"
      "    return helper(41);\n"
      "}\n";
  const auto moveRes = planZigMoveDeclToFile(
      fileSrc, docId, rev, findSpan(fileSrc, "helper"), QStringLiteral("helpers"));
  QVERIFY2(moveRes.has_value(), qPrintable(moveRes.has_value() ? QString() : moveRes.error().message));
  QVERIFY(moveRes->requiresPreview);

  std::unordered_map<std::string, std::pair<std::string, DocumentRevision>> files;
  files["/ws/src/root.zig"] = {fileSrc, rev};
  const auto tx = moveRes->applyTransactional(files);
  QVERIFY2(tx.has_value(), qPrintable(tx.has_value() ? QString() : tx.error().message));
  QVERIFY(files.contains("/ws/src/helpers.zig"));
  QVERIFY(files["/ws/src/helpers.zig"].first.find("pub fn helper(x: i32) i32") != std::string::npos);
  QVERIFY(files["/ws/src/root.zig"].first.find("const helpers = @import(\"helpers.zig\");") != std::string::npos);
  QVERIFY(files["/ws/src/root.zig"].first.find("helpers.helper(41)") != std::string::npos);
  QVERIFY2(verifyZigAstCheck(files["/ws/src/helpers.zig"].first, &zigDiag), qPrintable(zigDiag));
  QVERIFY2(verifyZigAstCheck(files["/ws/src/root.zig"].first, &zigDiag), qPrintable(zigDiag));
}

void TestZigRefactorEngine::testOrganizeImportsConstVarInvertIfAndSwitch() {
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/src/control.zig"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  QString err;
  QString zigDiag;

  // 1. Organize & prune `@import`s (std -> builtin -> pkg -> relative; drops unused; keeps pub re-export!).
  const std::string impSrc =
      "const rel = @import(\"./local.zig\");\n"
      "const unused_pkg = @import(\"dead\");\n"
      "const builtin = @import(\"builtin\");\n"
      "pub const reexported = @import(\"reexport.zig\");\n"
      "const std = @import(\"std\");\n"
      "pub fn check() void { _ = .{ std, builtin, rel }; }\n";
  const std::string outImp = applyOrFail(
      planZigOrganizeImports(impSrc, docId, rev), impSrc, docId, rev, &err);
  QVERIFY2(!outImp.empty(), qPrintable(err));
  QVERIFY2(outImp.find("unused_pkg") == std::string::npos, outImp.c_str());
  QVERIFY2(outImp.find("pub const reexported") != std::string::npos, outImp.c_str());
  QVERIFY(outImp.find("@import(\"std\")") < outImp.find("@import(\"builtin\")"));
  QVERIFY(outImp.find("@import(\"builtin\")") < outImp.find("@import(\"./local.zig\")"));
  QVERIFY2(verifyZigAstCheck(outImp, &zigDiag), qPrintable(zigDiag));

  // 2. Toggle `const` <-> `var` (allows unmutated `var` -> `const`, refuses mutated `var` -> `const`).
  const std::string cvSrc = "pub fn f() i32 {\n    var x: i32 = 5;\n    return x;\n}\n";
  const std::string toConst = applyOrFail(
      planZigToggleConstVar(cvSrc, docId, rev, findSpan(cvSrc, "var x")), cvSrc, docId, rev, &err);
  QVERIFY2(toConst.find("const x: i32 = 5;") != std::string::npos, toConst.c_str());
  QVERIFY2(verifyZigAstCheck(toConst, &zigDiag), qPrintable(zigDiag));

  const std::string mutVarSrc = "pub fn f() i32 {\n    var x: i32 = 5;\n    x += 1;\n    return x;\n}\n";
  const auto refuseMut = planZigToggleConstVar(mutVarSrc, docId, rev, findSpan(mutVarSrc, "var x"));
  QVERIFY(!refuseMut.has_value());
  QCOMPARE(refuseMut.error().code, RefactorErrorCode::SemanticConflict);

  // 3. Invert `if` (comparison flip + De Morgan) AND refuse inverting payload capture `if (opt) |v|`!
  const std::string ifSrc =
      "pub fn pick(a: i32, b: i32) i32 {\n"
      "    if (a < b and b != 0) {\n"
      "        return 1;\n"
      "    } else {\n"
      "        return 2;\n"
      "    }\n"
      "}\n";
  const std::string invIf = applyOrFail(
      planZigInvertIf(ifSrc, docId, rev, findSpan(ifSrc, "if (a < b")), ifSrc, docId, rev, &err);
  QVERIFY2(invIf.find("if (a >= b or b == 0)") != std::string::npos, invIf.c_str());
  QVERIFY(invIf.find("return 2;") < invIf.find("return 1;"));
  QVERIFY2(verifyZigAstCheck(invIf, &zigDiag), qPrintable(zigDiag));

  const std::string capIf =
      "pub fn unwrap(opt: ?i32) i32 {\n"
      "    if (opt) |v| {\n"
      "        return v;\n"
      "    } else {\n"
      "        return 0;\n"
      "    }\n"
      "}\n";
  const auto capRefuse = planZigInvertIf(capIf, docId, rev, findSpan(capIf, "if (opt)"));
  QVERIFY(!capRefuse.has_value());
  QCOMPARE(capRefuse.error().code, RefactorErrorCode::SemanticConflict);

  // 4. Bidirectional `if`/`else if` chain <-> `switch`!
  const std::string chainSrc =
      "pub fn label(code: i32) i32 {\n"
      "    if (code == 1) {\n"
      "        return 10;\n"
      "    } else if (code == 2) {\n"
      "        return 20;\n"
      "    } else {\n"
      "        return 0;\n"
      "    }\n"
      "}\n";
  const std::string asSwitch = applyOrFail(
      planZigConvertIfSwitch(chainSrc, docId, rev, findSpan(chainSrc, "if (code == 1)")),
      chainSrc, docId, rev, &err);
  QVERIFY2(asSwitch.find("switch (code)") != std::string::npos, asSwitch.c_str());
  QVERIFY2(asSwitch.find("1 =>") != std::string::npos, asSwitch.c_str());
  QVERIFY2(asSwitch.find("else =>") != std::string::npos, asSwitch.c_str());
  QVERIFY2(verifyZigAstCheck(asSwitch, &zigDiag), qPrintable(zigDiag));

  const std::string backIf = applyOrFail(
      planZigConvertIfSwitch(asSwitch, docId, rev, findSpan(asSwitch, "switch (code)")),
      asSwitch, docId, rev, &err);
  QVERIFY2(backIf.find("if (code == 1)") != std::string::npos, backIf.c_str());
  QVERIFY2(backIf.find("else if (code == 2)") != std::string::npos, backIf.c_str());
  QVERIFY2(verifyZigAstCheck(backIf, &zigDiag), qPrintable(zigDiag));
}

void TestZigRefactorEngine::testFillFieldsProngsCatchTryWrapTestStubAndMultiline() {
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/src/idioms.zig"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  QString err;
  QString zigDiag;

  // 1. Fill missing struct fields & missing enum switch prongs!
  const std::string fillStructSrc =
      "const Cfg = struct { host: i32, port: i32, retries: i32 };\n"
      "pub fn make() Cfg {\n"
      "    return Cfg{ .host = 1 };\n"
      "}\n";
  const std::string filledStruct = applyOrFail(
      planZigFillMissingFieldsOrProngs(fillStructSrc, docId, rev, findSpan(fillStructSrc, "Cfg{ .host = 1 }")),
      fillStructSrc, docId, rev, &err);
  QVERIFY2(filledStruct.find(".port = undefined") != std::string::npos, filledStruct.c_str());
  QVERIFY2(filledStruct.find(".retries = undefined") != std::string::npos, filledStruct.c_str());
  QVERIFY2(verifyZigAstCheck(filledStruct, &zigDiag), qPrintable(zigDiag));

  const std::string fillEnumSrc =
      "const Color = enum { red, green, blue };\n"
      "pub fn code(c: Color) i32 {\n"
      "    return switch (c) {\n"
      "        .red => 1,\n"
      "    };\n"
      "}\n";
  const std::string filledEnum = applyOrFail(
      planZigFillMissingFieldsOrProngs(fillEnumSrc, docId, rev, findSpan(fillEnumSrc, "switch (c)")),
      fillEnumSrc, docId, rev, &err);
  QVERIFY2(filledEnum.find(".green => unreachable,") != std::string::npos, filledEnum.c_str());
  QVERIFY2(filledEnum.find(".blue => unreachable,") != std::string::npos, filledEnum.c_str());
  QVERIFY2(verifyZigAstCheck(filledEnum, &zigDiag), qPrintable(zigDiag));

  // 2. Bidirectional `catch unreachable` <-> `try`!
  const std::string catchSrc =
      "fn load() !i32 { return 7; }\n"
      "pub fn f() !i32 {\n"
      "    const v = load() catch unreachable;\n"
      "    return v;\n"
      "}\n";
  const std::string asTry = applyOrFail(
      planZigToggleCatchTry(catchSrc, docId, rev, findSpan(catchSrc, "load() catch unreachable")),
      catchSrc, docId, rev, &err);
  QVERIFY2(asTry.find("const v = try load();") != std::string::npos, asTry.c_str());
  QVERIFY2(verifyZigAstCheck(asTry, &zigDiag), qPrintable(zigDiag));
  const std::string backCatch = applyOrFail(
      planZigToggleCatchTry(asTry, docId, rev, findSpan(asTry, "try load()")),
      asTry, docId, rev, &err);
  QVERIFY2(backCatch.find("load() catch unreachable;") != std::string::npos, backCatch.c_str());
  QVERIFY2(verifyZigAstCheck(backCatch, &zigDiag), qPrintable(zigDiag));

  // 3. Wrap/Unwrap in `try` and `blk` + generate test stub + trailing-comma multiline toggle!
  const std::string stubSrc =
      "const std = @import(\"std\");\n"
      "pub fn square(x: i32) i32 {\n"
      "    return x * x;\n"
      "}\n";
  const std::string withStub = applyOrFail(
      planZigGenerateTestStub(stubSrc, docId, rev, findSpan(stubSrc, "square")),
      stubSrc, docId, rev, &err);
  QVERIFY2(withStub.find("test \"square\"") != std::string::npos, withStub.c_str());
  QVERIFY2(withStub.find("std.testing.expect") != std::string::npos, withStub.c_str());
  QVERIFY2(verifyZigAstCheck(withStub, &zigDiag), qPrintable(zigDiag));

  const std::string mlSrc = "pub fn sum3(a: i32, b: i32, c: i32) i32 {\n    return a + b + c;\n}\n";
  const std::string multi = applyOrFail(
      planZigToggleMultilineList(mlSrc, docId, rev, findSpan(mlSrc, "b: i32")),
      mlSrc, docId, rev, &err);
  QVERIFY2(multi.find("c: i32,") != std::string::npos, multi.c_str());  // Trailing comma for `zig fmt`!
  QVERIFY2(verifyZigAstCheck(multi, &zigDiag), qPrintable(zigDiag));
  const std::string single = applyOrFail(
      planZigToggleMultilineList(multi, docId, rev, findSpan(multi, "b: i32")),
      multi, docId, rev, &err);
  QVERIFY2(single.find("(a: i32, b: i32, c: i32)") != std::string::npos, single.c_str());
}

void TestZigRefactorEngine::testZeroBlockCommentsZlsDedupAndProviderRegistry() {
  RefactorRegistry reg;
  registerBuiltinRefactorProviders(reg);
  const ILanguageRefactorProvider* zigProv = reg.providerForLanguage(u"zig");
  QVERIFY(zigProv != nullptr);
  QVERIFY(zigProv->actions().size() >= 15);

  // Confirm ZERO `/* */` block-comment action is registered for Zig!
  for (const auto& act : zigProv->actions()) {
    QVERIFY(act->descriptor().id != QStringLiteral("refactor.toggle_block_comment"));
  }

  // Deduplicate cleanly against `zls` (`source.organizeImports` + `rename` keep `[LSP]`;
  // AST-only actions like Extract Function and Invert `if` remain tagged `[AST]`)!
  LspCodeActionItem zlsOrg;
  zlsOrg.title = QStringLiteral("Organize imports");
  zlsOrg.kind = QStringLiteral("source.organizeImports");
  LspCodeActionItem zlsFix;
  zlsFix.title = QStringLiteral("Fix all");
  zlsFix.kind = QStringLiteral("source.fixAll");

  const std::vector<ActionDescriptor> astActions = {
      ActionDescriptor{QStringLiteral("zig.organize_imports"),
                       QStringLiteral("Organize & Prune `@import`s"), QStringLiteral("Organize")},
      ActionDescriptor{QStringLiteral("refactor.extract_function"),
                       QStringLiteral("Extract Function / Method..."), QStringLiteral("Extract")},
      ActionDescriptor{QStringLiteral("zig.invert_if"),
                       QStringLiteral("Invert `if` Condition"), QStringLiteral("Convert")},
  };
  const auto merged =
      LspRefactorAdapter::mergeProviderActions({zlsOrg, zlsFix}, astActions, zigProv);
  QCOMPARE(merged.size(), 4);
  QVERIFY(merged[0].title.startsWith(QStringLiteral("[LSP] ")));
  QVERIFY(merged[1].title.startsWith(QStringLiteral("[LSP] ")));
  QCOMPARE(merged[2].title, QStringLiteral("[AST] Extract Function / Method..."));
  QCOMPARE(merged[3].title, QStringLiteral("[AST] Invert `if` Condition"));
}

QTEST_MAIN(TestZigRefactorEngine)
#include "test_zig_refactor_engine.moc"
