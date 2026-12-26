/**
 * @file test_rust_refactor_engine.cpp
 * @brief Red-Green TDD unit tests for GridLock's AST-backed Rust refactoring engine:
 *        lexer/parser edge cases, shorthand struct rename, extract var/const/fn/method,
 *        inline var/fn, change signature, free fn <-> impl method, move to sibling module,
 *        organize use, visibility cycle, control-flow/idiom rewrites, rust-analyzer dedup,
 *        and live `rustc --edition=2021 --crate-type=lib` compilation verification.
 */

#include <QDir>
#include <QFile>
#include <QProcess>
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
#include "core/refactor/rust/RustCoreRefactors.hpp"
#include "core/refactor/rust/RustParser.hpp"
#include "core/refactor/rust/RustRefactorProvider.hpp"
#include "core/refactor/rust/RustStructuralRefactors.hpp"

using namespace gridlock::core;
using namespace gridlock::core::refactor;
using namespace gridlock::core::refactor::ast;
using namespace gridlock::core::refactor::rust;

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

bool externalToolchainTestsEnabled() {
  return qEnvironmentVariable("GRIDLOCK_TEST_EXTERNAL_TOOLCHAINS") == QLatin1String("1");
}

bool verifyCompilesWithRustc(const std::string& rustCode, QString* outDiag = nullptr) {
  if (!externalToolchainTestsEnabled()) {
    static bool sLogged = false;
    if (!sLogged) {
      sLogged = true;
      qInfo("[EXTERNAL TOOLCHAIN] Skipping live rustc checks (set GRIDLOCK_TEST_EXTERNAL_TOOLCHAINS=1 to enable).");
    }
    return true;
  }
  const QString rustc = QStandardPaths::findExecutable(QStringLiteral("rustc"));
  if (rustc.isEmpty()) return true;  // Skip cleanly if rustc absent.
  QTemporaryDir td;
  if (!td.isValid()) return false;
  const QString srcPath = td.filePath(QStringLiteral("lib.rs"));
  const QString outPath = td.filePath(QStringLiteral("libcheck.rlib"));
  QFile f(srcPath);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  f.write(rustCode.data(), static_cast<qint64>(rustCode.size()));
  f.close();

  QProcess p;
  p.start(rustc, {QStringLiteral("--edition=2021"), QStringLiteral("--crate-type=lib"),
                  QStringLiteral("-A"), QStringLiteral("warnings"),
                  QStringLiteral("-o"), outPath, srcPath});
  if (!p.waitForFinished(15000)) return false;
  if (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0) {
    if (outDiag) *outDiag = QString::fromUtf8(p.readAllStandardError());
    return false;
  }
  return true;
}

}  // namespace

class TestRustRefactorEngine : public QObject {
  Q_OBJECT

 private slots:
  void testRustLexerAndParserEdgeCases();
  void testRenameShorthandStructLifetimeRawIdentAndCrossFile();
  void testExtractVariableMultiOccurrenceAndExtractConstant();
  void testExtractFunctionGenericsAsyncResultMutAndPartialBorrow();
  void testInlineVariableAndInlineFunctionSafety();
  void testChangeSignatureAndFreeFnToImplMethod();
  void testMoveItemToSiblingModuleFile();
  void testOrganizeUsesVisibilityAndIdiomRewrites();
  void testLspSynergyDeduplicationAndProviderRegistry();
};

void TestRustRefactorEngine::testRustLexerAndParserEdgeCases() {
  const std::string src =
      "#![allow(dead_code)]\n"
      "/// Outer doc\n"
      "/* level1 /* level2 */ level1 */\n"
      "use std::collections::{HashMap, BTreeMap as Ordered};\n"
      "#[derive(Debug, Clone)]\n"
      "pub struct Holder<'a, T: Clone> where T: Copy {\n"
      "    pub data: &'a T,\n"
      "    pub count: i32,\n"
      "}\n"
      "pub async unsafe fn probe<'a, T: Clone>(h: &'a Holder<'a, T>, r#match: i32) -> Result<i32, &'static str> {\n"
      "    let raw = r##\"not #\" a /* comment */ 'a\"##;\n"
      "    let ch = 'x';\n"
      "    let esc = '\\n';\n"
      "    let v = vec![1, 2, 3];\n"
      "    let _ = (raw, ch, esc, v, h);\n"
      "    Ok(r#match)\n"
      "}\n";

  const RustParsedFile parsed = parseRustFile(src);
  QCOMPARE(parsed.uses.size(), std::size_t{1});
  QCOMPARE(parsed.structs.size(), std::size_t{1});
  QCOMPARE(parsed.structs[0].fields.size(), std::size_t{2});
  QCOMPARE(parsed.functions.size(), std::size_t{1});
  QVERIFY(parsed.functions[0].isAsync);
  QVERIFY(parsed.functions[0].isUnsafe);
  QCOMPARE(parsed.functions[0].params.size(), std::size_t{2});
  QCOMPARE(parsed.functions[0].params[1].name, std::string("r#match"));

  // Verify unclosed delimiter / malformed EOF does not crash or hang!
  const RustParsedFile malformed = parseRustFile("fn broken(x: i32 { let s = r##\"unterminated");
  QVERIFY(!malformed.arena.empty());
  QVERIFY(!malformed.arena.depthLimitHit());
}

void TestRustRefactorEngine::testRenameShorthandStructLifetimeRawIdentAndCrossFile() {
  const std::string src =
      "pub struct Point { pub x: i32, pub y: i32 }\n"
      "pub fn make_point(x: i32, y: i32) -> Point {\n"
      "    // x in comment\n"
      "    let s = r#\"x\"#;\n"
      "    let _ = s;\n"
      "    Point { x, y }\n"
      "}\n";
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/src/point.rs"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);

  const SyntaxSpan xParam = findSpan(src, "x", src.find("(x:"));
  QString err;
  const std::string out =
      applyOrFail(planRustRename(src, docId, rev, xParam, "coord_x"), src, docId, rev, &err);
  QVERIFY2(!out.empty(), qPrintable(err));
  QVERIFY(out.find("pub fn make_point(coord_x: i32, y: i32)") != std::string::npos);
  QVERIFY(out.find("Point { x: coord_x, y }") != std::string::npos);
  QVERIFY(out.find("// x in comment") != std::string::npos);
  QVERIFY(out.find("r#\"x\"#") != std::string::npos);
  QString rustcDiag;
  QVERIFY2(verifyCompilesWithRustc(out, &rustcDiag), qPrintable(rustcDiag));

  // Cross-file rename of `pub fn compute` updates sibling file `use` + call site!
  const std::string modSrc = "pub fn compute(v: i32) -> i32 { v + 1 }\n";
  const std::string userSrc = "use crate::math::compute;\npub fn caller() -> i32 { compute(5) }\n";
  const DocumentId modId = DocumentId::fromPath(QStringLiteral("/ws/src/math.rs"));
  const DocumentId userId = DocumentId::fromPath(QStringLiteral("/ws/src/lib.rs"));
  std::unordered_map<std::string, std::pair<std::string, DocumentRevision>> files;
  files["/ws/src/math.rs"] = {modSrc, rev};
  files["/ws/src/lib.rs"] = {userSrc, rev};

  const auto crossRes = planRustCrossFileRename(
      modSrc, modId, rev, findSpan(modSrc, "compute"), "evaluate",
      {{userId, rev, userSrc}});
  QVERIFY2(crossRes.has_value(), qPrintable(crossRes.has_value() ? QString() : crossRes.error().message));
  QVERIFY(crossRes->requiresPreview);
  const auto tx = crossRes->applyTransactional(files);
  QVERIFY2(tx.has_value(), qPrintable(tx.has_value() ? QString() : tx.error().message));
  QVERIFY(files["/ws/src/math.rs"].first.find("pub fn evaluate(v: i32)") != std::string::npos);
  QVERIFY(files["/ws/src/lib.rs"].first.find("use crate::math::evaluate;") != std::string::npos);
  QVERIFY(files["/ws/src/lib.rs"].first.find("evaluate(5)") != std::string::npos);
}

void TestRustRefactorEngine::testExtractVariableMultiOccurrenceAndExtractConstant() {
  const std::string src =
      "pub fn calc(a: i32, b: i32) -> i32 {\n"
      "    let x = (a + b) * 2;\n"
      "    let y = (a + b) + 3;\n"
      "    x + y\n"
      "}\n";
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/src/calc.rs"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);

  // Extract `(a + b)` replacing ALL identical safe occurrences in scope!
  QString err;
  const std::string outVar = applyOrFail(
      planRustExtractVariable(src, docId, rev, findSpan(src, "(a + b)"), "sum",
                              /*replaceAllOccurrences=*/true),
      src, docId, rev, &err);
  QVERIFY2(!outVar.empty(), qPrintable(err));
  QVERIFY(outVar.find("let sum = (a + b);") != std::string::npos);
  QVERIFY(outVar.find("let x = sum * 2;") != std::string::npos);
  QVERIFY(outVar.find("let y = sum + 3;") != std::string::npos);
  QString rustcDiag;
  QVERIFY2(verifyCompilesWithRustc(outVar, &rustcDiag), qPrintable(rustcDiag));

  // Extract compile-time constant `3.14` -> `const PI_APPROX: f64 = 3.14;`
  const std::string constSrc =
      "#![allow(dead_code)]\n"
      "use std::f64;\n"
      "pub fn area(r: f64) -> f64 {\n"
      "    3.14 * r * r\n"
      "}\n";
  const std::string outConst = applyOrFail(
      planRustExtractConstant(constSrc, docId, rev, findSpan(constSrc, "3.14"), "PI_APPROX"),
      constSrc, docId, rev, &err);
  QVERIFY2(!outConst.empty(), qPrintable(err));
  QVERIFY(outConst.find("const PI_APPROX: f64 = 3.14;") != std::string::npos);
  QVERIFY(outConst.find("PI_APPROX * r * r") != std::string::npos);
  // Must NOT insert above `#![allow(dead_code)]` or `use std::f64;`!
  QVERIFY(outConst.find("use std::f64;") < outConst.find("const PI_APPROX"));
  QVERIFY2(verifyCompilesWithRustc(outConst, &rustcDiag), qPrintable(rustcDiag));
}

void TestRustRefactorEngine::testExtractFunctionGenericsAsyncResultMutAndPartialBorrow() {
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/src/extract.rs"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  QString err;
  QString rustcDiag;

  // 1. Generics filtering + `&mut` mutation + tuple multi-output!
  const std::string genSrc =
      "pub fn process<T: Copy, U>(val: T, unused: U, factor: i32) -> (T, i32) {\n"
      "    let _ = unused;\n"
      "    let mut acc: i32 = 1;\n"
      "    acc += factor;\n"
      "    let copied: T = val;\n"
      "    let scaled: i32 = acc * 2;\n"
      "    (copied, scaled + acc)\n"
      "}\n";
  const std::size_t sStart = genSrc.find("    acc += factor;");
  const std::size_t sEnd = genSrc.find("    (copied, scaled + acc)");
  const auto fnRes = planRustExtractFunction(genSrc, docId, rev, SyntaxSpan{sStart, sEnd, 0, 0}, "step");
  QVERIFY2(fnRes.has_value(), qPrintable(fnRes.has_value() ? QString() : fnRes.error().message));
  const std::string outGen = applyOrFail(fnRes, genSrc, docId, rev, &err);
  QVERIFY2(!outGen.empty(), qPrintable(err));
  // Generic `T: Copy` kept; unused `U` filtered out! `acc` passed as `&mut i32`! Tuple `(T, i32)` returned!
  QVERIFY2(outGen.find("fn step<T: Copy>(") != std::string::npos, outGen.c_str());
  QVERIFY2(outGen.find(", U") == std::string::npos || outGen.find("fn step<T: Copy, U") == std::string::npos, outGen.c_str());
  QVERIFY2(outGen.find("&mut i32") != std::string::npos, outGen.c_str());
  QVERIFY2(outGen.find("let (copied, scaled) = step(") != std::string::npos, outGen.c_str());
  QVERIFY2(verifyCompilesWithRustc(outGen, &rustcDiag), qPrintable(rustcDiag + "\n" + QString::fromStdString(outGen)));

  // 2. `.await` propagation -> `async fn` and `?` propagation -> `Result<..., ...>`!
  const std::string asyncResSrc =
      "pub async fn fetch(x: Result<i32, &'static str>) -> Result<i32, &'static str> {\n"
      "    let v: i32 = x?;\n"
      "    let fut = async { v + 1 };\n"
      "    let out: i32 = fut.await;\n"
      "    Ok(out)\n"
      "}\n";
  const std::size_t aStart = asyncResSrc.find("    let v: i32 = x?;");
  const std::size_t aEnd = asyncResSrc.find("    Ok(out)");
  const std::string outAsync = applyOrFail(
      planRustExtractFunction(asyncResSrc, docId, rev, SyntaxSpan{aStart, aEnd, 0, 0}, "load_val"),
      asyncResSrc, docId, rev, &err);
  QVERIFY2(!outAsync.empty(), qPrintable(err));
  QVERIFY2(outAsync.find("async fn load_val(") != std::string::npos, outAsync.c_str());
  QVERIFY2(outAsync.find("-> Result<i32, &'static str>") != std::string::npos, outAsync.c_str());
  QVERIFY2(outAsync.find("load_val(x).await?") != std::string::npos, outAsync.c_str());
  QVERIFY2(verifyCompilesWithRustc(outAsync, &rustcDiag), qPrintable(rustcDiag + "\n" + QString::fromStdString(outAsync)));

  // 3. Partial-borrow warning when extracting `&mut self` method while `self` field is borrowed!
  const std::string methodSrc =
      "pub struct Counter { pub a: i32, pub b: i32 }\n"
      "impl Counter {\n"
      "    pub fn bump(&mut self) -> i32 {\n"
      "        let r: &i32 = &self.a;\n"
      "        self.b += 1;\n"
      "        *r + self.b\n"
      "    }\n"
      "}\n";
  const auto mRes = planRustExtractFunction(
      methodSrc, docId, rev, findSpan(methodSrc, "        self.b += 1;\n"), "inc_b");
  QVERIFY2(mRes.has_value(), qPrintable(mRes.has_value() ? QString() : mRes.error().message));
  QVERIFY(!mRes->warnings.empty());
  bool sawPartialBorrowWarn = false;
  for (const QString& w : mRes->warnings) {
    if (w.contains(QStringLiteral("self"), Qt::CaseInsensitive) &&
        w.contains(QStringLiteral("borrow"), Qt::CaseInsensitive)) {
      sawPartialBorrowWarn = true;
    }
  }
  QVERIFY(sawPartialBorrowWarn);
}

void TestRustRefactorEngine::testInlineVariableAndInlineFunctionSafety() {
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/src/inline.rs"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  QString err;
  QString rustcDiag;

  // 1. Inline variable wraps `a + b` in `(a + b) * 2`!
  const std::string varSrc =
      "pub fn compute(a: i32, b: i32) -> i32 {\n"
      "    let sum = a + b;\n"
      "    sum * 2\n"
      "}\n";
  const std::string outVar = applyOrFail(
      planRustInlineVariable(varSrc, docId, rev, findSpan(varSrc, "sum")),
      varSrc, docId, rev, &err);
  QVERIFY2(!outVar.empty(), qPrintable(err));
  QVERIFY2(outVar.find("let sum") == std::string::npos, outVar.c_str());
  QVERIFY2(outVar.find("(a + b) * 2") != std::string::npos, outVar.c_str());
  QVERIFY2(verifyCompilesWithRustc(outVar, &rustcDiag), qPrintable(rustcDiag));

  // 2. Side-effecting initializer used 2+ times is refused cleanly!
  const std::string sideFxVar =
      "fn next_id() -> i32 { 1 }\n"
      "pub fn bad() -> i32 {\n"
      "    let id = next_id();\n"
      "    id + id\n"
      "}\n";
  const auto refusedVar = planRustInlineVariable(sideFxVar, docId, rev, findSpan(sideFxVar, "id", 30));
  QVERIFY(!refusedVar.has_value());
  QCOMPARE(refusedVar.error().code, RefactorErrorCode::SemanticConflict);

  // 3. Inline function: emits temp binding for side_effect() used twice AND alpha-renames colliding `tmp`!
  const std::string fnSrc =
      "fn side_effect() -> i32 { 3 }\n"
      "fn double_plus(x: i32) -> i32 {\n"
      "    let tmp = x + x;\n"
      "    tmp + 1\n"
      "}\n"
      "pub fn caller() -> i32 {\n"
      "    let tmp = 10;\n"
      "    let r = double_plus(side_effect());\n"
      "    tmp + r\n"
      "}\n";
  const std::size_t callPos = fnSrc.find("double_plus(side_effect())");
  const auto inlFnRes = planRustInlineFunction(
      fnSrc, docId, rev, SyntaxSpan{callPos, callPos + 11, 0, 0});
  QVERIFY2(inlFnRes.has_value(), qPrintable(inlFnRes.has_value() ? QString() : inlFnRes.error().message));
  const std::string outFn = applyOrFail(inlFnRes, fnSrc, docId, rev, &err);
  QVERIFY2(!outFn.empty(), qPrintable(err));
  QVERIFY2(outFn.find("let x = side_effect();") != std::string::npos, outFn.c_str());
  QVERIFY2(outFn.find("let tmp_1 = x + x;") != std::string::npos, outFn.c_str());
  QVERIFY2(verifyCompilesWithRustc(outFn, &rustcDiag), qPrintable(rustcDiag + "\n" + QString::fromStdString(outFn)));
}

void TestRustRefactorEngine::testChangeSignatureAndFreeFnToImplMethod() {
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/src/sig.rs"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  QString err;
  QString rustcDiag;

  // 1. Change Signature: reorder params, add param with default value, remove param, toggle pub!
  const std::string sigSrc =
      "fn combine(a: i32, unused: i32, b: i32) -> i32 {\n"
      "    let _ = unused;\n"
      "    a * 10 + b\n"
      "}\n"
      "pub fn run() -> i32 {\n"
      "    combine(1, 99, 2)\n"
      "}\n";
  RustSignatureChange chg;
  chg.makePublic = true;
  chg.newParams = {
      RustParamSpec{2, "b", "i32", ""},          // moved from old index 2
      RustParamSpec{0, "first", "i32", ""},      // moved from old index 0 & renamed
      RustParamSpec{-1, "scale", "i32", "1"},    // newly added with default arg `1`
  };
  const auto sigRes = planRustChangeSignature(sigSrc, docId, rev, findSpan(sigSrc, "combine"), chg);
  QVERIFY2(sigRes.has_value(), qPrintable(sigRes.has_value() ? QString() : sigRes.error().message));
  QVERIFY(sigRes->requiresPreview);
  const std::string outSig = applyOrFail(sigRes, sigSrc, docId, rev, &err);
  QVERIFY2(outSig.find("pub fn combine(b: i32, first: i32, scale: i32)") != std::string::npos, outSig.c_str());
  QVERIFY2(outSig.find("combine(2, 1, 1)") != std::string::npos, outSig.c_str());
  QVERIFY2(outSig.find("first * 10 + b") != std::string::npos, outSig.c_str());

  // 2. Convert free fn `scale_vec(v: &Vec2, k: i32)` -> `impl Vec2 { pub fn scale_vec(&self, k: i32) }` + call site!
  const std::string freeSrc =
      "pub struct Vec2 { pub x: i32, pub y: i32 }\n"
      "pub fn scale_vec(v: &Vec2, k: i32) -> i32 {\n"
      "    v.x * k + v.y * k\n"
      "}\n"
      "pub fn demo() -> i32 {\n"
      "    let p = Vec2 { x: 2, y: 3 };\n"
      "    scale_vec(&p, 4)\n"
      "}\n";
  const std::string outMethod = applyOrFail(
      planRustConvertFnMethod(freeSrc, docId, rev, findSpan(freeSrc, "scale_vec")),
      freeSrc, docId, rev, &err);
  QVERIFY2(!outMethod.empty(), qPrintable(err));
  QVERIFY2(outMethod.find("impl Vec2 {") != std::string::npos, outMethod.c_str());
  QVERIFY2(outMethod.find("pub fn scale_vec(&self, k: i32)") != std::string::npos, outMethod.c_str());
  QVERIFY2(outMethod.find("p.scale_vec(4)") != std::string::npos, outMethod.c_str());
  QVERIFY2(verifyCompilesWithRustc(outMethod, &rustcDiag), qPrintable(rustcDiag + "\n" + QString::fromStdString(outMethod)));
}

void TestRustRefactorEngine::testMoveItemToSiblingModuleFile() {
  const std::string src =
      "fn helper(x: i32) -> i32 {\n"
      "    x + 1\n"
      "}\n"
      "pub fn main_entry() -> i32 {\n"
      "    helper(41)\n"
      "}\n";
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/src/lib.rs"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);

  const auto moveRes = planRustMoveItemToModule(
      src, docId, rev, findSpan(src, "helper"), QStringLiteral("helpers"));
  QVERIFY2(moveRes.has_value(), qPrintable(moveRes.has_value() ? QString() : moveRes.error().message));
  QVERIFY(moveRes->requiresPreview);

  std::unordered_map<std::string, std::pair<std::string, DocumentRevision>> files;
  files["/ws/src/lib.rs"] = {src, rev};
  const auto tx = moveRes->applyTransactional(files);
  QVERIFY2(tx.has_value(), qPrintable(tx.has_value() ? QString() : tx.error().message));
  QVERIFY(files.contains("/ws/src/helpers.rs"));
  QVERIFY(files["/ws/src/helpers.rs"].first.find("pub(crate) fn helper(x: i32)") != std::string::npos);
  QVERIFY(files["/ws/src/lib.rs"].first.find("mod helpers;") != std::string::npos);
  QVERIFY(files["/ws/src/lib.rs"].first.find("use helpers::helper;") != std::string::npos);
}

void TestRustRefactorEngine::testOrganizeUsesVisibilityAndIdiomRewrites() {
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/src/idioms.rs"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  QString err;
  QString rustcDiag;

  // 1. Organize `use` imports (group std / external / crate, merge shared prefixes, drop unused).
  const std::string useSrc =
      "use crate::alpha;\n"
      "use serde::Serialize;\n"
      "use std::collections::HashSet;\n"
      "use std::collections::HashMap;\n"
      "use std::io::UnusedType;\n"
      "pub fn f(a: HashMap<i32, i32>, b: HashSet<i32>, c: Serialize) -> i32 { let _ = (a, b, c, alpha); 0 }\n";
  const std::string outUse = applyOrFail(
      planRustOrganizeUses(useSrc, docId, rev), useSrc, docId, rev, &err);
  QVERIFY2(!outUse.empty(), qPrintable(err));
  QVERIFY2(outUse.find("use std::collections::{HashMap, HashSet};") != std::string::npos, outUse.c_str());
  QVERIFY2(outUse.find("UnusedType") == std::string::npos, outUse.c_str());
  QVERIFY(outUse.find("use std::") < outUse.find("use serde::"));
  QVERIFY(outUse.find("use serde::") < outUse.find("use crate::"));

  // 2. Cycle visibility: private -> pub(crate) -> pub(super) -> pub -> private.
  const std::string v0 = "fn ping() {}\n";
  const std::string v1 = applyOrFail(planRustCycleVisibility(v0, docId, rev, findSpan(v0, "ping")), v0, docId, rev, &err);
  QCOMPARE(v1, std::string("pub(crate) fn ping() {}\n"));
  const std::string v2 = applyOrFail(planRustCycleVisibility(v1, docId, rev, findSpan(v1, "ping")), v1, docId, rev, &err);
  QCOMPARE(v2, std::string("pub(super) fn ping() {}\n"));
  const std::string v3 = applyOrFail(planRustCycleVisibility(v2, docId, rev, findSpan(v2, "ping")), v2, docId, rev, &err);
  QCOMPARE(v3, std::string("pub fn ping() {}\n"));
  const std::string v4 = applyOrFail(planRustCycleVisibility(v3, docId, rev, findSpan(v3, "ping")), v3, docId, rev, &err);
  QCOMPARE(v4, std::string("fn ping() {}\n"));

  // 3. Invert `if` (comparison flip + branch swap) compiles cleanly with rustc!
  const std::string ifSrc =
      "pub fn choose(a: i32, b: i32) -> i32 {\n"
      "    if a < b {\n"
      "        1\n"
      "    } else {\n"
      "        2\n"
      "    }\n"
      "}\n";
  const std::string invIf = applyOrFail(
      planRustInvertIf(ifSrc, docId, rev, findSpan(ifSrc, "if a < b")), ifSrc, docId, rev, &err);
  QVERIFY2(invIf.find("if a >= b") != std::string::npos, invIf.c_str());
  QVERIFY2(invIf.find("2") < invIf.find("1"), invIf.c_str());
  QVERIFY2(verifyCompilesWithRustc(invIf, &rustcDiag), qPrintable(rustcDiag));

  // 4. Bidirectional `if let` <-> `match` AND `let x = match ...` -> `let Some(x) = ... else { ... }`!
  const std::string ifLetSrc =
      "pub fn unwrap_or_zero(opt: Option<i32>) -> i32 {\n"
      "    if let Some(v) = opt {\n"
      "        v\n"
      "    } else {\n"
      "        0\n"
      "    }\n"
      "}\n";
  const std::string asMatch = applyOrFail(
      planRustConvertIfLetMatch(ifLetSrc, docId, rev, findSpan(ifLetSrc, "if let")),
      ifLetSrc, docId, rev, &err);
  QVERIFY2(asMatch.find("match opt") != std::string::npos, asMatch.c_str());
  QVERIFY2(asMatch.find("Some(v) =>") != std::string::npos, asMatch.c_str());
  QVERIFY2(verifyCompilesWithRustc(asMatch, &rustcDiag), qPrintable(rustcDiag));

  const std::string backToIfLet = applyOrFail(
      planRustConvertIfLetMatch(asMatch, docId, rev, findSpan(asMatch, "match opt")),
      asMatch, docId, rev, &err);
  QVERIFY2(backToIfLet.find("if let Some(v) = opt") != std::string::npos, backToIfLet.c_str());
  QVERIFY2(verifyCompilesWithRustc(backToIfLet, &rustcDiag), qPrintable(rustcDiag));

  const std::string matchLetSrc =
      "pub fn must_get(opt: Option<i32>) -> i32 {\n"
      "    let x = match opt {\n"
      "        Some(v) => v,\n"
      "        None => return 0,\n"
      "    };\n"
      "    x + 1\n"
      "}\n";
  const std::string asLetElse = applyOrFail(
      planRustConvertMatchToLetElse(matchLetSrc, docId, rev, findSpan(matchLetSrc, "let x = match")),
      matchLetSrc, docId, rev, &err);
  QVERIFY2(asLetElse.find("let Some(x) = opt else { return 0; };") != std::string::npos, asLetElse.c_str());
  QVERIFY2(verifyCompilesWithRustc(asLetElse, &rustcDiag), qPrintable(rustcDiag));

  // 5. `.unwrap()` -> `?` in Result-returning fn!
  const std::string unwrapSrc =
      "pub fn parse(r: Result<i32, &'static str>) -> Result<i32, &'static str> {\n"
      "    let v = r.unwrap();\n"
      "    Ok(v + 1)\n"
      "}\n";
  const std::string asTry = applyOrFail(
      planRustUnwrapToQuestionMark(unwrapSrc, docId, rev, findSpan(unwrapSrc, ".unwrap()")),
      unwrapSrc, docId, rev, &err);
  QVERIFY2(asTry.find("let v = r?;") != std::string::npos, asTry.c_str());
  QVERIFY2(verifyCompilesWithRustc(asTry, &rustcDiag), qPrintable(rustcDiag));

  // 6. Fill missing struct fields!
  const std::string fillSrc =
      "pub struct Config { pub host: i32, pub port: i32, pub retries: i32 }\n"
      "pub fn make_cfg() -> Config {\n"
      "    Config { host: 1 }\n"
      "}\n";
  const std::string filled = applyOrFail(
      planRustFillStructFields(fillSrc, docId, rev, findSpan(fillSrc, "Config { host: 1 }")),
      fillSrc, docId, rev, &err);
  QVERIFY2(filled.find("port: todo!()") != std::string::npos, filled.c_str());
  QVERIFY2(filled.find("retries: todo!()") != std::string::npos, filled.c_str());
  QVERIFY2(verifyCompilesWithRustc(filled, &rustcDiag), qPrintable(rustcDiag));

  // 7. Toggle `#[derive(...)]` (add -> append -> remove), qualified path -> `use`, multiline list,
  //    wrap/unwrap, explicit `return`, and move item up/down!
  const std::string drv0 = "pub struct Node { pub id: i32 }\n";
  const std::string drv1 = applyOrFail(
      planRustToggleDerive(drv0, docId, rev, findSpan(drv0, "Node"), "Debug"), drv0, docId, rev, &err);
  QVERIFY2(drv1.find("#[derive(Debug)]") != std::string::npos, drv1.c_str());
  const std::string drv2 = applyOrFail(
      planRustToggleDerive(drv1, docId, rev, findSpan(drv1, "Node"), "Clone"), drv1, docId, rev, &err);
  QVERIFY2(drv2.find("#[derive(Debug, Clone)]") != std::string::npos, drv2.c_str());
  QVERIFY2(verifyCompilesWithRustc(drv2, &rustcDiag), qPrintable(rustcDiag));
  const std::string drv3 = applyOrFail(
      planRustToggleDerive(drv2, docId, rev, findSpan(drv2, "Node"), "Debug"), drv2, docId, rev, &err);
  QVERIFY2(drv3.find("#[derive(Clone)]") != std::string::npos, drv3.c_str());

  const std::string pathSrc = "pub fn make_map() -> std::collections::HashMap<i32, i32> { Default::default() }\n";
  const std::string pathOut = applyOrFail(
      planRustReplacePathWithUse(pathSrc, docId, rev, findSpan(pathSrc, "HashMap")), pathSrc, docId, rev, &err);
  QVERIFY2(pathOut.find("use std::collections::HashMap;") != std::string::npos, pathOut.c_str());
  QVERIFY2(pathOut.find("-> HashMap<i32, i32>") != std::string::npos, pathOut.c_str());
  QVERIFY2(verifyCompilesWithRustc(pathOut, &rustcDiag), qPrintable(rustcDiag));

  const std::string listSrc = "pub fn sum3(a: i32, b: i32, c: i32) -> i32 { a + b + c }\n";
  const std::string listMulti = applyOrFail(
      planRustToggleMultilineList(listSrc, docId, rev, findSpan(listSrc, "b: i32")), listSrc, docId, rev, &err);
  QVERIFY2(listMulti.find("\n    b: i32,") != std::string::npos, listMulti.c_str());
  const std::string listSingle = applyOrFail(
      planRustToggleMultilineList(listMulti, docId, rev, findSpan(listMulti, "b: i32")),
      listMulti, docId, rev, &err);
  QVERIFY2(listSingle.find("(a: i32, b: i32, c: i32)") != std::string::npos, listSingle.c_str());

  const std::string wrapSrc = "pub fn opt_v(x: i32) -> Option<i32> { x }\n";
  const std::string wrapped = applyOrFail(
      planRustWrapSelection(wrapSrc, docId, rev, findSpan(wrapSrc, "x", 35), "Some"),
      wrapSrc, docId, rev, &err);
  QVERIFY2(wrapped.find("Some(x)") != std::string::npos, wrapped.c_str());
  QVERIFY2(verifyCompilesWithRustc(wrapped, &rustcDiag), qPrintable(rustcDiag));
  const std::string unwrapped = applyOrFail(
      planRustUnwrapSelection(wrapped, docId, rev, findSpan(wrapped, "Some(x)")),
      wrapped, docId, rev, &err);
  QCOMPARE(unwrapped, wrapSrc);

  const std::string retSrc = "pub fn id(x: i32) -> i32 {\n    x + 1\n}\n";
  const std::string retExplicit = applyOrFail(
      planRustToggleExplicitReturn(retSrc, docId, rev, findSpan(retSrc, "x + 1")), retSrc, docId, rev, &err);
  QVERIFY2(retExplicit.find("return x + 1;") != std::string::npos, retExplicit.c_str());
  QVERIFY2(verifyCompilesWithRustc(retExplicit, &rustcDiag), qPrintable(rustcDiag));
  const std::string retTail = applyOrFail(
      planRustToggleExplicitReturn(retExplicit, docId, rev, findSpan(retExplicit, "return x + 1;")),
      retExplicit, docId, rev, &err);
  QCOMPARE(retTail, retSrc);

  const std::string moveItemsSrc = "fn first() -> i32 { 1 }\n\nfn second() -> i32 { 2 }\n";
  const std::string movedUp = applyOrFail(
      planRustMoveItemUpDown(moveItemsSrc, docId, rev, findSpan(moveItemsSrc, "second"), true),
      moveItemsSrc, docId, rev, &err);
  QVERIFY2(movedUp.find("fn second") < movedUp.find("fn first"), movedUp.c_str());
  QVERIFY2(verifyCompilesWithRustc(movedUp, &rustcDiag), qPrintable(rustcDiag));
}

void TestRustRefactorEngine::testLspSynergyDeduplicationAndProviderRegistry() {
  // 1. Verify BuiltinRefactorProviders registers the AST-backed RustRefactorProvider with all categories.
  RefactorRegistry reg;
  registerBuiltinRefactorProviders(reg);
  const ILanguageRefactorProvider* rustProv = reg.providerForLanguage(u"rust");
  QVERIFY(rustProv != nullptr);
  QVERIFY(rustProv->actions().size() >= 15);

  // 2. Verify deduplication when mock rust-analyzer returns overlapping Extract Function & Invert If!
  LspCodeActionItem raExtract;
  raExtract.title = QStringLiteral("Extract into function");
  raExtract.kind = QStringLiteral("refactor.extract");
  LspCodeActionItem raInvert;
  raInvert.title = QStringLiteral("Invert if expression");
  raInvert.kind = QStringLiteral("refactor.rewrite");

  const std::vector<ActionDescriptor> astActions = {
      ActionDescriptor{QStringLiteral("refactor.extract_function"),
                       QStringLiteral("Extract Function / Method..."), QStringLiteral("Extract")},
      ActionDescriptor{QStringLiteral("rust.invert_if"),
                       QStringLiteral("Invert `if` Condition"), QStringLiteral("Convert")},
      ActionDescriptor{QStringLiteral("rust.cycle_visibility"),
                       QStringLiteral("Cycle Visibility"), QStringLiteral("Convert")},
  };
  const auto merged =
      LspRefactorAdapter::mergeProviderActions({raExtract, raInvert}, astActions, rustProv);
  // Both LSP items kept tagged `[LSP]`; overlapping AST Extract & Invert If dropped; unique Cycle Visibility kept `[AST]`!
  QCOMPARE(merged.size(), 3);
  QVERIFY(merged[0].title.startsWith(QStringLiteral("[LSP] ")));
  QVERIFY(merged[1].title.startsWith(QStringLiteral("[LSP] ")));
  QCOMPARE(merged[2].title, QStringLiteral("[AST] Cycle Visibility"));
}

QTEST_MAIN(TestRustRefactorEngine)
#include "test_rust_refactor_engine.moc"
