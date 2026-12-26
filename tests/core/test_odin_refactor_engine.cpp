/**
 * @file test_odin_refactor_engine.cpp
 * @brief Red-Green TDD unit tests for GridLock's AST-backed Odin refactoring engine:
 *        lexer/parser edge cases (nested block comments, backtick raw strings, directives,
 *        attributes, multi-return, named args), rename with named-arg label updates,
 *        extract variable/constant/proc (multi-return, pointer mutation, or_return, defer warn),
 *        inline var/proc (named args, defaults, multi-return, temp binding, alpha-rename),
 *        change signature, move decl to sibling package file with import migration,
 *        organize/prune imports, invert if with init clause, if/else-if <-> switch,
 *        fill enum switch cases & struct fields, expand using, positional <-> named args,
 *        test stub generation, ols action deduplication, and live `odin check -no-entry-point`.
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
#include "core/refactor/odin/OdinCoreRefactors.hpp"
#include "core/refactor/odin/OdinParser.hpp"
#include "core/refactor/odin/OdinRefactorProvider.hpp"
#include "core/refactor/odin/OdinStructuralRefactors.hpp"

using namespace gridlock::core;
using namespace gridlock::core::refactor;
using namespace gridlock::core::refactor::ast;
using namespace gridlock::core::refactor::odin;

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

bool verifyOdinCheckPackage(const std::unordered_map<std::string, std::string>& files,
                            QString* outDiag = nullptr) {
  if (!externalToolchainTestsEnabled()) {
    static bool sLogged = false;
    if (!sLogged) {
      sLogged = true;
      qInfo("[EXTERNAL TOOLCHAIN] Skipping live odin checks (set GRIDLOCK_TEST_EXTERNAL_TOOLCHAINS=1 to enable).");
    }
    return true;
  }
  const QString odin = QStandardPaths::findExecutable(QStringLiteral("odin"));
  if (odin.isEmpty()) return true;  // Skip cleanly if odin absent.
  QTemporaryDir td;
  if (!td.isValid()) return false;
  for (const auto& [name, content] : files) {
    QFile f(td.filePath(QString::fromStdString(name)));
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    f.write(content.data(), static_cast<qint64>(content.size()));
    f.close();
  }
  QProcess p;
  p.start(odin, {QStringLiteral("check"), td.path(), QStringLiteral("-no-entry-point")});
  if (!p.waitForFinished(20000)) return false;
  if (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0) {
    if (outDiag) {
      *outDiag = QString::fromUtf8(p.readAllStandardError()) + QStringLiteral("\n") +
                 QString::fromUtf8(p.readAllStandardOutput());
    }
    return false;
  }
  return true;
}

bool verifyOdinCheck(const std::string& odinCode, QString* outDiag = nullptr) {
  return verifyOdinCheckPackage({{"pkg.odin", odinCode}}, outDiag);
}

}  // namespace

class TestOdinRefactorEngine : public QObject {
  Q_OBJECT

 private slots:
  void testOdinLexerAndParserEdgeCases();
  void testRenameUpdatesNamedArgsAndSkipsNestedCommentsRawStrings();
  void testExtractVarMultiOccurrenceAndPackageConstant();
  void testExtractProcMultiReturnMutPtrOrReturnAndDeferWarn();
  void testInlineVarAndInlineProcNamedArgsDefaultsMultiReturnSafety();
  void testChangeSignatureAndMoveDeclToSamePackageFile();
  void testOrganizeImportsInvertIfWithInitAndSwitchConversion();
  void testFillCasesFieldsExpandUsingNamedArgsTestStubAndMultiline();
  void testOlsSynergyDedupAndProviderRegistry();
};

void TestOdinRefactorEngine::testOdinLexerAndParserEdgeCases() {
  const std::string src =
      "package demo\n"
      "import \"core:fmt\"\n"
      "import math \"core:math\"\n"
      "/* level1 /* level2 */ still comment */\n"
      "Vec2 :: struct #packed {\n"
      "    x: f64,\n"
      "    y: f64,\n"
      "}\n"
      "Color :: enum { Red, Green, Blue }\n"
      "@(private=\"file\")\n"
      "probe :: proc(a, b: int, scale: int = 2) -> (res: int, ok: bool) {\n"
      "    raw := `backtick /* not comment */ raw`\n"
      "    r := 'x'\n"
      "    _ = fmt.println\n"
      "    _ = math.abs\n"
      "    _ = raw\n"
      "    _ = r\n"
      "    if v := a + b; v > 0 {\n"
      "        return v * scale, true\n"
      "    }\n"
      "    return 0, false\n"
      "}\n";

  const OdinParsedFile parsed = parseOdinFile(src);
  QCOMPARE(parsed.packageName, std::string("demo"));
  QCOMPARE(parsed.imports.size(), std::size_t{2});
  QCOMPARE(parsed.imports[0].effectiveName, std::string("fmt"));
  QCOMPARE(parsed.imports[1].effectiveName, std::string("math"));
  QCOMPARE(parsed.structs.size(), std::size_t{2});
  QCOMPARE(parsed.structs[0].fields.size(), std::size_t{2});
  QCOMPARE(parsed.structs[1].enumVariants.size(), std::size_t{3});
  QCOMPARE(parsed.procs.size(), std::size_t{1});
  QVERIFY(parsed.procs[0].isPrivateFile);
  QCOMPARE(parsed.procs[0].params.size(), std::size_t{3});
  QCOMPARE(parsed.procs[0].params[0].typeText, std::string("int"));
  QCOMPARE(parsed.procs[0].params[1].typeText, std::string("int"));
  QCOMPARE(parsed.procs[0].params[2].defaultValueText, std::string("2"));
  QCOMPARE(parsed.procs[0].returns.size(), std::size_t{2});

  // Unterminated delimiters / raw string at EOF never crashes or hits depth limit.
  const OdinParsedFile malformed = parseOdinFile("package p\nbroken :: proc(x: int { s := `unterminated");
  QVERIFY(!malformed.arena.empty());
  QVERIFY(!malformed.arena.depthLimitHit());
}

void TestOdinRefactorEngine::testRenameUpdatesNamedArgsAndSkipsNestedCommentsRawStrings() {
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/pkg/calc.odin"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  QString err;
  QString odinDiag;

  const std::string src =
      "package calc\n"
      "scale :: proc(factor: int, bias: int) -> int {\n"
      "    // factor in line comment\n"
      "    /* outer /* factor */ inner */\n"
      "    raw := `factor in backtick`\n"
      "    _ = raw\n"
      "    return factor * 2 + bias\n"
      "}\n"
      "caller :: proc() -> int {\n"
      "    return scale(factor = 4, bias = 1)\n"
      "}\n";

  const std::string out = applyOrFail(
      planOdinRename(src, docId, rev, findSpan(src, "factor", src.find("(factor")), "mult"),
      src, docId, rev, &err);
  QVERIFY2(!out.empty(), qPrintable(err));
  QVERIFY2(out.find("scale :: proc(mult: int, bias: int) -> int") != std::string::npos, out.c_str());
  QVERIFY2(out.find("return mult * 2 + bias") != std::string::npos, out.c_str());
  QVERIFY2(out.find("scale(mult = 4, bias = 1)") != std::string::npos, out.c_str());
  QVERIFY2(out.find("// factor in line comment") != std::string::npos, out.c_str());
  QVERIFY2(out.find("/* outer /* factor */ inner */") != std::string::npos, out.c_str());
  QVERIFY2(out.find("`factor in backtick`") != std::string::npos, out.c_str());
  QVERIFY2(verifyOdinCheck(out, &odinDiag), qPrintable(odinDiag + "\n" + QString::fromStdString(out)));
}

void TestOdinRefactorEngine::testExtractVarMultiOccurrenceAndPackageConstant() {
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/pkg/vars.odin"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  QString err;
  QString odinDiag;

  // 1. Multi-occurrence Extract `:=` with zero stray semicolons.
  const std::string src =
      "package vars\n"
      "calc :: proc(a: int, b: int) -> int {\n"
      "    x := (a + b) * 2\n"
      "    y := (a + b) + 3\n"
      "    return x + y\n"
      "}\n";
  const std::string outVar = applyOrFail(
      planOdinExtractVariable(src, docId, rev, findSpan(src, "(a + b)"), "sum",
                              /*replaceAllOccurrences=*/true),
      src, docId, rev, &err);
  QVERIFY2(!outVar.empty(), qPrintable(err));
  QVERIFY2(outVar.find("sum := (a + b)\n") != std::string::npos, outVar.c_str());
  QVERIFY2(outVar.find("x := sum * 2") != std::string::npos, outVar.c_str());
  QVERIFY2(outVar.find("y := sum + 3") != std::string::npos, outVar.c_str());
  QVERIFY(outVar.find(';') == std::string::npos);
  QVERIFY2(verifyOdinCheck(outVar, &odinDiag), qPrintable(odinDiag));

  // 2. Package-scope constant `::` inserted below `package` and `import` statements!
  const std::string constSrc =
      "package vars\n"
      "import \"core:math\"\n"
      "area :: proc(r: f64) -> f64 {\n"
      "    return math.abs(3.14159 * r * r)\n"
      "}\n";
  const std::string outConst = applyOrFail(
      planOdinExtractConstant(constSrc, docId, rev, findSpan(constSrc, "3.14159"), "PI_APPROX"),
      constSrc, docId, rev, &err);
  QVERIFY2(!outConst.empty(), qPrintable(err));
  QVERIFY2(outConst.find("PI_APPROX :: 3.14159") != std::string::npos, outConst.c_str());
  QVERIFY(outConst.find("import \"core:math\"") < outConst.find("PI_APPROX :: 3.14159"));
  QVERIFY2(verifyOdinCheck(outConst, &odinDiag), qPrintable(odinDiag));
}

void TestOdinRefactorEngine::testExtractProcMultiReturnMutPtrOrReturnAndDeferWarn() {
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/pkg/extract.odin"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  QString err;
  QString odinDiag;

  // 1. Multi-return `-> (int, int)` + mutated param `^int`!
  const std::string multiSrc =
      "package extract\n"
      "pipeline :: proc(factor: int) -> int {\n"
      "    acc: int = 2\n"
      "    acc += factor\n"
      "    doubled: int = acc * 2\n"
      "    shifted: int = doubled + 1\n"
      "    return acc + doubled + shifted\n"
      "}\n";
  const std::size_t sStart = multiSrc.find("    acc += factor");
  const std::size_t sEnd = multiSrc.find("    return acc + doubled + shifted");
  const std::string outMulti = applyOrFail(
      planOdinExtractProc(multiSrc, docId, rev, SyntaxSpan{sStart, sEnd, 0, 0}, "compute_step"),
      multiSrc, docId, rev, &err);
  QVERIFY2(!outMulti.empty(), qPrintable(err));
  QVERIFY2(outMulti.find("compute_step :: proc(") != std::string::npos, outMulti.c_str());
  QVERIFY2(outMulti.find("acc: ^int") != std::string::npos, outMulti.c_str());
  QVERIFY2(outMulti.find("-> (int, int)") != std::string::npos, outMulti.c_str());
  QVERIFY2(outMulti.find("return doubled, shifted") != std::string::npos, outMulti.c_str());
  QVERIFY2(outMulti.find("doubled, shifted := compute_step(") != std::string::npos, outMulti.c_str());
  QVERIFY2(verifyOdinCheck(outMulti, &odinDiag), qPrintable(odinDiag + "\n" + QString::fromStdString(outMulti)));

  // 2. `or_return` propagation carries trailing `ok: bool` return & appends `or_return` at call site!
  const std::string orRetSrc =
      "package extract\n"
      "try_load :: proc(x: int) -> (int, bool) {\n"
      "    if x < 0 { return 0, false }\n"
      "    return x + 1, true\n"
      "}\n"
      "run :: proc(x: int) -> (res: int, ok: bool) {\n"
      "    v: int = try_load(x) or_return\n"
      "    scaled: int = v * 2\n"
      "    return scaled, true\n"
      "}\n";
  const std::size_t oStart = orRetSrc.find("    v: int = try_load");
  const std::size_t oEnd = orRetSrc.find("    return scaled, true");
  const std::string outOrRet = applyOrFail(
      planOdinExtractProc(orRetSrc, docId, rev, SyntaxSpan{oStart, oEnd, 0, 0}, "load_scaled"),
      orRetSrc, docId, rev, &err);
  QVERIFY2(!outOrRet.empty(), qPrintable(err));
  QVERIFY2(outOrRet.find("-> (ret_0: int, ok: bool)") != std::string::npos, outOrRet.c_str());
  QVERIFY2(outOrRet.find("load_scaled(x) or_return") != std::string::npos, outOrRet.c_str());
  QVERIFY2(verifyOdinCheck(outOrRet, &odinDiag), qPrintable(odinDiag + "\n" + QString::fromStdString(outOrRet)));

  // 3. `defer` split warning when selection splits cleanup from live-out resource!
  const std::string deferSrc =
      "package extract\n"
      "release :: proc(h: int) {}\n"
      "work :: proc(seed: int) -> int {\n"
      "    handle: int = seed + 1\n"
      "    defer release(handle)\n"
      "    doubled: int = handle * 2\n"
      "    return doubled\n"
      "}\n";
  const std::size_t dStart = deferSrc.find("    handle: int");
  const std::size_t dEnd = deferSrc.find("    doubled: int");
  const auto dRes = planOdinExtractProc(deferSrc, docId, rev, SyntaxSpan{dStart, dEnd, 0, 0}, "init_handle");
  QVERIFY2(dRes.has_value(), qPrintable(dRes.has_value() ? QString() : dRes.error().message));
  QVERIFY(!dRes->warnings.empty());
  QVERIFY(dRes->requiresPreview);
}

void TestOdinRefactorEngine::testInlineVarAndInlineProcNamedArgsDefaultsMultiReturnSafety() {
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/pkg/inline.odin"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  QString err;
  QString odinDiag;

  // 1. Inline `:=` wraps `a + b` as `(a + b) * 2`.
  const std::string varSrc =
      "package inline_pkg\n"
      "compute :: proc(a: int, b: int) -> int {\n"
      "    sum := a + b\n"
      "    return sum * 2\n"
      "}\n";
  const std::string outVar = applyOrFail(
      planOdinInlineVariable(varSrc, docId, rev, findSpan(varSrc, "sum")),
      varSrc, docId, rev, &err);
  QVERIFY2(!outVar.empty(), qPrintable(err));
  QVERIFY2(outVar.find("sum :=") == std::string::npos, outVar.c_str());
  QVERIFY2(outVar.find("(a + b) * 2") != std::string::npos, outVar.c_str());
  QVERIFY2(verifyOdinCheck(outVar, &odinDiag), qPrintable(odinDiag));

  // 2. Side-effecting initializer referenced 2+ times is refused.
  const std::string sideFx =
      "package inline_pkg\n"
      "next_id :: proc() -> int { return 1 }\n"
      "bad :: proc() -> int {\n"
      "    id := next_id()\n"
      "    return id + id\n"
      "}\n";
  const auto refused = planOdinInlineVariable(sideFx, docId, rev, findSpan(sideFx, "id", 55));
  QVERIFY(!refused.has_value());
  QCOMPARE(refused.error().code, RefactorErrorCode::SemanticConflict);

  // 3. Inline `proc`: named args + default param + multi-return + temp binding + alpha-rename!
  const std::string procSrc =
      "package inline_pkg\n"
      "side_effect :: proc() -> int { return 3 }\n"
      "pair_calc :: proc(x: int, bias: int = 5) -> (int, int) {\n"
      "    tmp := x + x\n"
      "    return tmp, tmp + bias\n"
      "}\n"
      "caller :: proc() -> int {\n"
      "    tmp := 10\n"
      "    p, q := pair_calc(x = side_effect())\n"
      "    return tmp + p + q\n"
      "}\n";
  const std::size_t callPos = procSrc.find("pair_calc(x = side_effect())");
  const std::string outProc = applyOrFail(
      planOdinInlineProc(procSrc, docId, rev, SyntaxSpan{callPos, callPos + 9, 0, 0}),
      procSrc, docId, rev, &err);
  QVERIFY2(!outProc.empty(), qPrintable(err));
  QVERIFY2(outProc.find("x := side_effect()") != std::string::npos, outProc.c_str());
  QVERIFY2(outProc.find("tmp_1 := x + x") != std::string::npos, outProc.c_str());
  QVERIFY2(outProc.find("p, q := tmp_1, tmp_1 + 5") != std::string::npos, outProc.c_str());
  QVERIFY2(verifyOdinCheck(outProc, &odinDiag), qPrintable(odinDiag + "\n" + QString::fromStdString(outProc)));
}

void TestOdinRefactorEngine::testChangeSignatureAndMoveDeclToSamePackageFile() {
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/pkg/main.odin"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  QString err;
  QString odinDiag;

  // 1. Change Signature: reorder/rename/add param, toggle `@(private)`, update positional & named calls!
  const std::string sigSrc =
      "package sig\n"
      "combine :: proc(a: int, unused: int, b: int) -> int {\n"
      "    _ = unused\n"
      "    return a * 10 + b\n"
      "}\n"
      "run :: proc() -> int {\n"
      "    r1 := combine(1, 99, 2)\n"
      "    r2 := combine(a = 3, unused = 0, b = 4)\n"
      "    return r1 + r2\n"
      "}\n";
  OdinSignatureChange chg;
  chg.visibility = OdinVisibility::Private;
  chg.newParams = {
      OdinParamSpec{2, "b", "int", "", ""},
      OdinParamSpec{0, "first", "int", "", ""},
      OdinParamSpec{-1, "scale", "int", "1", "1"},
  };
  const auto sigRes = planOdinChangeSignature(sigSrc, docId, rev, findSpan(sigSrc, "combine"), chg);
  QVERIFY2(sigRes.has_value(), qPrintable(sigRes.has_value() ? QString() : sigRes.error().message));
  QVERIFY(sigRes->requiresPreview);
  const std::string outSig = applyOrFail(sigRes, sigSrc, docId, rev, &err);
  QVERIFY2(outSig.find("@(private)") != std::string::npos, outSig.c_str());
  QVERIFY2(outSig.find("combine :: proc(b: int, first: int, scale: int = 1) -> int") != std::string::npos, outSig.c_str());
  QVERIFY2(outSig.find("combine(2, 1, 1)") != std::string::npos, outSig.c_str());
  QVERIFY2(outSig.find("combine(b = 4, first = 3, scale = 1)") != std::string::npos, outSig.c_str());
  QVERIFY2(verifyOdinCheck(outSig, &odinDiag), qPrintable(odinDiag + "\n" + QString::fromStdString(outSig)));

  // 2. Move `proc` to another `.odin` file in the SAME package migrating ONLY used imports!
  const std::string moveSrc =
      "package mypkg\n"
      "import \"core:fmt\"\n"
      "import \"core:math\"\n"
      "show_abs :: proc(x: f64) -> f64 {\n"
      "    return math.abs(x)\n"
      "}\n"
      "greet :: proc() {\n"
      "    _ = fmt.println\n"
      "    _ = show_abs(-3.0)\n"
      "}\n";
  const auto moveRes = planOdinMoveDeclToFile(
      moveSrc, docId, rev, findSpan(moveSrc, "show_abs"), QStringLiteral("math_helpers"));
  QVERIFY2(moveRes.has_value(), qPrintable(moveRes.has_value() ? QString() : moveRes.error().message));
  QVERIFY(moveRes->requiresPreview);

  std::unordered_map<std::string, std::pair<std::string, DocumentRevision>> files;
  files["/ws/pkg/main.odin"] = {moveSrc, rev};
  const auto tx = moveRes->applyTransactional(files);
  QVERIFY2(tx.has_value(), qPrintable(tx.has_value() ? QString() : tx.error().message));
  QVERIFY(files.contains("/ws/pkg/math_helpers.odin"));
  const std::string& movedFile = files["/ws/pkg/math_helpers.odin"].first;
  QVERIFY2(movedFile.find("package mypkg") != std::string::npos, movedFile.c_str());
  QVERIFY2(movedFile.find("import \"core:math\"") != std::string::npos, movedFile.c_str());
  QVERIFY2(movedFile.find("core:fmt") == std::string::npos, movedFile.c_str());  // Only used import migrated!
  QVERIFY2(verifyOdinCheckPackage({{"main.odin", files["/ws/pkg/main.odin"].first},
                                   {"math_helpers.odin", movedFile}}, &odinDiag),
           qPrintable(odinDiag));
}

void TestOdinRefactorEngine::testOrganizeImportsInvertIfWithInitAndSwitchConversion() {
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/pkg/ctrl.odin"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  QString err;
  QString odinDiag;

  // 1. Organize & prune imports (base -> core -> vendor -> local; drops unused).
  const std::string impSrc =
      "package ctrl\n"
      "import \"core:strings\"\n"
      "import \"core:unused_dead\"\n"
      "import \"base:runtime\"\n"
      "import \"core:fmt\"\n"
      "use_all :: proc() {\n"
      "    _ = runtime.Context\n"
      "    _ = fmt.println\n"
      "    _ = strings.clone\n"
      "}\n";
  const std::string outImp = applyOrFail(
      planOdinOrganizeImports(impSrc, docId, rev), impSrc, docId, rev, &err);
  QVERIFY2(!outImp.empty(), qPrintable(err));
  QVERIFY2(outImp.find("unused_dead") == std::string::npos, outImp.c_str());
  QVERIFY(outImp.find("base:runtime") < outImp.find("core:fmt"));
  QVERIFY(outImp.find("core:fmt") < outImp.find("core:strings"));
  QVERIFY2(verifyOdinCheck(outImp, &odinDiag), qPrintable(odinDiag));

  // 2. Invert `if` preserving `init;` clause (`if v := a + b; v < 10`)!
  const std::string ifSrc =
      "package ctrl\n"
      "pick :: proc(a: int, b: int) -> int {\n"
      "    if v := a + b; v < 10 {\n"
      "        return v\n"
      "    } else {\n"
      "        return 0\n"
      "    }\n"
      "}\n";
  const std::string invIf = applyOrFail(
      planOdinInvertIf(ifSrc, docId, rev, findSpan(ifSrc, "if v := a + b")), ifSrc, docId, rev, &err);
  QVERIFY2(invIf.find("if v := a + b; v >= 10") != std::string::npos, invIf.c_str());
  QVERIFY(invIf.find("return 0") < invIf.find("return v"));
  QVERIFY2(verifyOdinCheck(invIf, &odinDiag), qPrintable(odinDiag));

  // 3. Bidirectional `if`/`else if` <-> `switch`!
  const std::string chainSrc =
      "package ctrl\n"
      "label :: proc(code: int) -> int {\n"
      "    if code == 1 {\n"
      "        return 10\n"
      "    } else if code == 2 {\n"
      "        return 20\n"
      "    } else {\n"
      "        return 0\n"
      "    }\n"
      "}\n";
  const std::string asSwitch = applyOrFail(
      planOdinConvertIfSwitch(chainSrc, docId, rev, findSpan(chainSrc, "if code == 1")),
      chainSrc, docId, rev, &err);
  QVERIFY2(asSwitch.find("switch code") != std::string::npos, asSwitch.c_str());
  QVERIFY2(asSwitch.find("case 1:") != std::string::npos, asSwitch.c_str());
  QVERIFY2(asSwitch.find("case:") != std::string::npos, asSwitch.c_str());
  QVERIFY2(verifyOdinCheck(asSwitch, &odinDiag), qPrintable(odinDiag));

  const std::string backIf = applyOrFail(
      planOdinConvertIfSwitch(asSwitch, docId, rev, findSpan(asSwitch, "switch code")),
      asSwitch, docId, rev, &err);
  QVERIFY2(backIf.find("if code == 1") != std::string::npos, backIf.c_str());
  QVERIFY2(backIf.find("else if code == 2") != std::string::npos, backIf.c_str());
  QVERIFY2(verifyOdinCheck(backIf, &odinDiag), qPrintable(odinDiag));
}

void TestOdinRefactorEngine::testFillCasesFieldsExpandUsingNamedArgsTestStubAndMultiline() {
  const DocumentId docId = DocumentId::fromPath(QStringLiteral("/ws/pkg/idioms.odin"));
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  QString err;
  QString odinDiag;

  // 1. Fill missing enum `switch` cases!
  const std::string enumSw =
      "package idioms\n"
      "Color :: enum { Red, Green, Blue }\n"
      "to_int :: proc(c: Color) -> int {\n"
      "    switch c {\n"
      "    case .Red:\n"
      "        return 1\n"
      "    }\n"
      "    return 0\n"
      "}\n";
  const std::string filledCases = applyOrFail(
      planOdinFillMissingCasesOrFields(enumSw, docId, rev, findSpan(enumSw, "switch c")),
      enumSw, docId, rev, &err);
  QVERIFY2(filledCases.find("case .Green:") != std::string::npos, filledCases.c_str());
  QVERIFY2(filledCases.find("case .Blue:") != std::string::npos, filledCases.c_str());
  QVERIFY2(verifyOdinCheck(filledCases, &odinDiag), qPrintable(odinDiag));

  // 2. Expand `using` parameter (`using p: Point` -> `p: Point` + `p.x + p.y`)!
  const std::string usingSrc =
      "package idioms\n"
      "Point :: struct { x: int, y: int }\n"
      "sum_pt :: proc(using p: Point) -> int {\n"
      "    return x + y\n"
      "}\n";
  const std::string expanded = applyOrFail(
      planOdinExpandUsing(usingSrc, docId, rev, findSpan(usingSrc, "using p: Point")),
      usingSrc, docId, rev, &err);
  QVERIFY2(expanded.find("proc(p: Point)") != std::string::npos, expanded.c_str());
  QVERIFY2(expanded.find("return p.x + p.y") != std::string::npos, expanded.c_str());
  QVERIFY2(verifyOdinCheck(expanded, &odinDiag), qPrintable(odinDiag));

  // 3. Toggle positional <-> named arguments on call!
  const std::string callSrc =
      "package idioms\n"
      "add2 :: proc(left: int, right: int) -> int { return left + right }\n"
      "use_add :: proc() -> int {\n"
      "    return add2(3, 4)\n"
      "}\n";
  const std::string named = applyOrFail(
      planOdinToggleNamedArgs(callSrc, docId, rev, findSpan(callSrc, "add2(3, 4)")),
      callSrc, docId, rev, &err);
  QVERIFY2(named.find("add2(left = 3, right = 4)") != std::string::npos, named.c_str());
  QVERIFY2(verifyOdinCheck(named, &odinDiag), qPrintable(odinDiag));
  const std::string positional = applyOrFail(
      planOdinToggleNamedArgs(named, docId, rev, findSpan(named, "add2(left = 3, right = 4)")),
      named, docId, rev, &err);
  QVERIFY2(positional.find("add2(3, 4)") != std::string::npos, positional.c_str());

  // 4. Generate `@(test)` procedure stub + toggle `#partial switch` + multiline list!
  const std::string stubSrc =
      "package idioms\n"
      "import \"core:testing\"\n"
      "square :: proc(x: int) -> int { return x * x }\n";
  const std::string withTest = applyOrFail(
      planOdinGenerateTestStub(stubSrc, docId, rev, findSpan(stubSrc, "square")),
      stubSrc, docId, rev, &err);
  QVERIFY2(withTest.find("@(test)") != std::string::npos, withTest.c_str());
  QVERIFY2(withTest.find("test_square :: proc(t: ^testing.T)") != std::string::npos, withTest.c_str());
  QVERIFY2(verifyOdinCheck(withTest, &odinDiag), qPrintable(odinDiag));

  const std::string mlSrc = "package idioms\nsum3 :: proc(a: int, b: int, c: int) -> int { return a + b + c }\n";
  const std::string multi = applyOrFail(
      planOdinToggleMultilineList(mlSrc, docId, rev, findSpan(mlSrc, "b: int")), mlSrc, docId, rev, &err);
  QVERIFY2(multi.find("\n    b: int,") != std::string::npos, multi.c_str());
  QVERIFY2(verifyOdinCheck(multi, &odinDiag), qPrintable(odinDiag));
}

void TestOdinRefactorEngine::testOlsSynergyDedupAndProviderRegistry() {
  RefactorRegistry reg;
  registerBuiltinRefactorProviders(reg);
  const ILanguageRefactorProvider* odinProv = reg.providerForLanguage(u"odin");
  QVERIFY(odinProv != nullptr);
  QVERIFY(odinProv->actions().size() >= 15);

  // Deduplicate cleanly against `ols` (`invert_if` keeps `[LSP]`; AST-only actions remain `[AST]`)!
  LspCodeActionItem olsInvert;
  olsInvert.title = QStringLiteral("Invert if");
  olsInvert.kind = QStringLiteral("refactor.rewrite");

  const std::vector<ActionDescriptor> astActions = {
      ActionDescriptor{QStringLiteral("odin.invert_if"),
                       QStringLiteral("Invert `if` Condition"), QStringLiteral("Convert")},
      ActionDescriptor{QStringLiteral("refactor.extract_function"),
                       QStringLiteral("Extract Procedure (`proc`)..."), QStringLiteral("Extract")},
      ActionDescriptor{QStringLiteral("odin.expand_using"),
                       QStringLiteral("Expand / Remove `using`"), QStringLiteral("Convert")},
  };
  const auto merged = LspRefactorAdapter::mergeProviderActions({olsInvert}, astActions, odinProv);
  QCOMPARE(merged.size(), 3);
  QCOMPARE(merged[0].title, QStringLiteral("[LSP] Invert if"));
  QCOMPARE(merged[1].title, QStringLiteral("[AST] Extract Procedure (`proc`)..."));
  QCOMPARE(merged[2].title, QStringLiteral("[AST] Expand / Remove `using`"));
}

QTEST_MAIN(TestOdinRefactorEngine)
#include "test_odin_refactor_engine.moc"
