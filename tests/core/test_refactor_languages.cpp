/**
 * @file test_refactor_languages.cpp
 * @brief Headless unit tests for C, C++, Fortran (free/fixed), and dialect-aware Assembly
 *        composition-based refactoring providers.
 */

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QtTest/QtTest>

#include <concepts>
#include <stop_token>

#include "core/refactor/RefactorRegistry.hpp"
#include "core/refactor/RefactorService.hpp"
#include "core/refactor/RefactorValidator.hpp"
#include "core/refactor/languages/AsmRefactorProvider.hpp"
#include "core/refactor/languages/BuiltinRefactorProviders.hpp"
#include "core/refactor/languages/CRefactorProvider.hpp"
#include "core/refactor/languages/CppRefactorProvider.hpp"
#include "core/refactor/languages/FortranRefactorProvider.hpp"
#include "core/refactor/languages/LineCommentAction.hpp"
#include "core/refactor/languages/ScopedRefactorAction.hpp"
#include "core/refactor/odin/OdinRefactorProvider.hpp"
#include "core/refactor/rust/RustRefactorProvider.hpp"
#include "core/refactor/zig/ZigRefactorProvider.hpp"

using namespace gridlock::core::refactor;

static_assert(!std::derived_from<CppRefactorProvider, CRefactorProvider>,
              "CppRefactorProvider must compose shared actions instead of inheriting CRefactorProvider");
static_assert(!std::derived_from<CRefactorProvider, CppRefactorProvider>,
              "CRefactorProvider must remain independent from CppRefactorProvider");

namespace {

LanguageContext makeLang(const QString& languageId,
                         const QString& dialect = {},
                         const QString& targetTriple = {}) {
  LanguageContext lang;
  lang.languageId = languageId;
  lang.dialect = dialect;
  lang.targetTriple = targetTriple;
  return lang;
}

RefactorContext makeContext(const QString& path,
                            const QByteArray& utf8,
                            LanguageContext lang,
                            ByteRange selection,
                            bool readOnly = false) {
  const DocumentId id = DocumentId::fromPath(path);
  const DocumentRevision rev = DocumentRevision::fromVersion(1);
  DocumentSnapshot snap = DocumentSnapshot::fromUtf8(id, rev, utf8, lang);
  return RefactorContext{
      .document = std::move(snap),
      .language = std::move(lang),
      .selection = selection,
      .readOnly = readOnly,
  };
}

QByteArray applyToggle(const RefactorService& svc,
                       const QString& path,
                       const QByteArray& utf8,
                       LanguageContext lang,
                       ByteRange selection) {
  const RefactorContext ctx = makeContext(path, utf8, std::move(lang), selection);
  const auto plan = svc.planAction(ctx, LineCommentAction::kActionId, ToggleCommentArgs{});
  if (!plan.has_value()) {
    qWarning("applyToggle failed: %s", qPrintable(plan.error().message));
    return {};
  }
  const auto applied = RefactorValidator::applyDocumentEdit(plan->documents.front(), ctx.document);
  if (!applied.has_value()) {
    qWarning("applyDocumentEdit failed: %s", qPrintable(applied.error().message));
    return {};
  }
  return *applied;
}

}  // namespace

class TestRefactorLanguages final : public QObject {
  Q_OBJECT

 private slots:
  void testBuiltinProviderRegistrationAndUnregisteredLanguages() {
    RefactorRegistry registry;
    registerBuiltinRefactorProviders(registry);

    QCOMPARE(registry.registeredLanguages(),
             QStringList({QStringLiteral("c"), QStringLiteral("cpp"), QStringLiteral("fortran"),
                          QStringLiteral("asm"), QStringLiteral("odin"), QStringLiteral("rust"),
                          QStringLiteral("zig"), QStringLiteral("shell"),
                          QStringLiteral("makefile")}));

    QVERIFY(registry.providerForLanguage(u"c") != nullptr);
    QVERIFY(registry.providerForLanguage(u"cpp") != nullptr);
    QVERIFY(registry.providerForLanguage(u"fortran") != nullptr);
    QVERIFY(registry.providerForLanguage(u"asm") != nullptr);
    QVERIFY(registry.providerForLanguage(u"odin") != nullptr);
    QVERIFY(registry.providerForLanguage(u"rust") != nullptr);
    QVERIFY(registry.providerForLanguage(u"zig") != nullptr);
    QVERIFY(registry.providerForLanguage(u"shell") != nullptr);
    QVERIFY(registry.providerForLanguage(u"makefile") != nullptr);

    QCOMPARE(registry.providerForExtension(u".c")->languageId(), QStringLiteral("c"));
    QCOMPARE(registry.providerForExtension(u".h")->languageId(), QStringLiteral("c"));
    QCOMPARE(registry.providerForExtension(u".cpp")->languageId(), QStringLiteral("cpp"));
    QCOMPARE(registry.providerForExtension(u".hpp")->languageId(), QStringLiteral("cpp"));
    QCOMPARE(registry.providerForExtension(u".f90")->languageId(), QStringLiteral("fortran"));
    QCOMPARE(registry.providerForExtension(u".F90")->languageId(), QStringLiteral("fortran"));
    QCOMPARE(registry.providerForExtension(u".f")->languageId(), QStringLiteral("fortran"));
    QCOMPARE(registry.providerForExtension(u".for")->languageId(), QStringLiteral("fortran"));
    QCOMPARE(registry.providerForExtension(u".s")->languageId(), QStringLiteral("asm"));
    QCOMPARE(registry.providerForExtension(u".S")->languageId(), QStringLiteral("asm"));
    QCOMPARE(registry.providerForExtension(u".asm")->languageId(), QStringLiteral("asm"));
    QCOMPARE(registry.providerForExtension(u".nasm")->languageId(), QStringLiteral("asm"));
    QCOMPARE(registry.providerForExtension(u".odin")->languageId(), QStringLiteral("odin"));
    QCOMPARE(registry.providerForExtension(u".rs")->languageId(), QStringLiteral("rust"));
    QCOMPARE(registry.providerForExtension(u".zig")->languageId(), QStringLiteral("zig"));
    QCOMPARE(registry.providerForExtension(u".zon")->languageId(), QStringLiteral("zig"));
    QCOMPARE(registry.providerForExtension(u".sh")->languageId(), QStringLiteral("shell"));
    QCOMPARE(registry.providerForExtension(u".fish")->languageId(), QStringLiteral("shell"));
    QCOMPARE(registry.providerForExtension(u".csh")->languageId(), QStringLiteral("shell"));
    QCOMPARE(registry.providerForExtension(u".mk")->languageId(), QStringLiteral("makefile"));
    QCOMPARE(registry.providerForExtension(u".mak")->languageId(), QStringLiteral("makefile"));
    QCOMPARE(registry.providerForExtension(u".make")->languageId(), QStringLiteral("makefile"));

    // Zig exposes line comments, local rename, extract constant, and extract function (never block comment).
    const auto zigActions = registry.providerForLanguage(u"zig")->actions();
    QVERIFY(zigActions.size() >= std::size_t{4});
    for (const auto& act : zigActions) {
      QVERIFY(act->descriptor().id != QLatin1String("refactor.toggle_block_comment"));
    }

    // Unregistered languages must still return nullptr with zero core switch statements.
    QCOMPARE(registry.providerForLanguage(u"python"), nullptr);
    QCOMPARE(registry.providerForLanguage(u"toml"), nullptr);
    QCOMPARE(registry.providerForExtension(u".py"), nullptr);
    QCOMPARE(registry.providerForExtension(u".toml"), nullptr);
    QVERIFY((!std::derived_from<CppRefactorProvider, CRefactorProvider>));
  }

  void testOdinRustZigToggleCommentAndDocComments() {
    RefactorRegistry registry;
    registerBuiltinRefactorProviders(registry);
    RefactorService svc(registry);

    struct PolyCase {
      const char* langId;
      const char* path;
      QByteArray body;
      QByteArray expectedCommented;
    };
    const PolyCase cases[] = {
        {
            "odin",
            "/tmp/kernel.odin",
            QByteArrayLiteral("main :: proc() {\n  x := 1\n\n    y := x + 2\n}\n"),
            QByteArrayLiteral("main :: proc() {\n  // x := 1\n\n  //   y := x + 2\n}\n"),
        },
        {
            "rust",
            "/tmp/main.rs",
            QByteArrayLiteral("fn main() {\n  let x = 1;\n\n    let y = x + 2;\n}\n"),
            QByteArrayLiteral("fn main() {\n  // let x = 1;\n\n  //   let y = x + 2;\n}\n"),
        },
        {
            "zig",
            "/tmp/main.zig",
            QByteArrayLiteral("pub fn main() void {\n  const x = 1;\n\n    const y = x + 2;\n}\n"),
            QByteArrayLiteral("pub fn main() void {\n  // const x = 1;\n\n  //   const y = x + 2;\n}\n"),
        },
    };

    for (const PolyCase& tc : cases) {
      const LanguageContext lang = makeLang(QString::fromLatin1(tc.langId));
      const std::uint64_t selStart = static_cast<std::uint64_t>(tc.body.indexOf("  "));
      const std::uint64_t selEnd = static_cast<std::uint64_t>(tc.body.lastIndexOf('\n') - 1);
      const QByteArray commented =
          applyToggle(svc, QString::fromLatin1(tc.path), tc.body, lang,
                      ByteRange{ByteOffset{selStart}, ByteOffset{selEnd}});
      QCOMPARE(commented, tc.expectedCommented);

      const std::uint64_t uncommentEnd = static_cast<std::uint64_t>(commented.lastIndexOf('\n') - 1);
      const QByteArray roundTrip =
          applyToggle(svc, QString::fromLatin1(tc.path), commented, lang,
                      ByteRange{ByteOffset{selStart}, ByteOffset{uncommentEnd}});
      QCOMPARE(roundTrip, tc.body);
    }

    // Doc comments (`///`, `//!`) in mixed selection and toggled lines must never eat extra slashes.
    const LanguageContext rustLang = makeLang(QStringLiteral("rust"));
    const QByteArray docSrc = QByteArrayLiteral("//! module doc\n/// fn doc\nfn solve() {}\n");
    const QByteArray docCommented = applyToggle(
        svc, QStringLiteral("/tmp/doc.rs"), docSrc, rustLang,
        ByteRange{ByteOffset{0}, ByteOffset{static_cast<std::uint64_t>(docSrc.size())}});
    QCOMPARE(docCommented,
             QByteArrayLiteral("// //! module doc\n// /// fn doc\n// fn solve() {}\n"));
    const QByteArray docRoundTrip = applyToggle(
        svc, QStringLiteral("/tmp/doc.rs"), docCommented, rustLang,
        ByteRange{ByteOffset{0}, ByteOffset{static_cast<std::uint64_t>(docCommented.size())}});
    QCOMPARE(docRoundTrip, docSrc);
  }

  void testCAndCppToggleCommentAndIndentAlignment() {
    RefactorRegistry registry;
    registerBuiltinRefactorProviders(registry);
    RefactorService svc(registry);

    const QByteArray cSource = QByteArrayLiteral("int main(void) {\n  if (x) {\n    y = 1;\n  }\n}\n");
    const std::uint64_t selStart = static_cast<std::uint64_t>(cSource.indexOf("  if (x)"));
    const std::uint64_t selEnd = static_cast<std::uint64_t>(cSource.indexOf("}\n}\n") + 2);

    const LanguageContext cLang = makeLang(QStringLiteral("c"));
    const QByteArray cCommented =
        applyToggle(svc, QStringLiteral("/tmp/kernel.c"), cSource, cLang,
                    ByteRange{ByteOffset{selStart}, ByteOffset{selEnd}});
    QCOMPARE(cCommented,
             QByteArrayLiteral("int main(void) {\n  // if (x) {\n  //   y = 1;\n  // }\n}\n"));

    const std::uint64_t uncommentEnd = static_cast<std::uint64_t>(cCommented.indexOf("  // }\n") + 7);
    const QByteArray cRoundTrip =
        applyToggle(svc, QStringLiteral("/tmp/kernel.c"), cCommented, cLang,
                    ByteRange{ByteOffset{selStart}, ByteOffset{uncommentEnd}});
    QCOMPARE(cRoundTrip, cSource);

    // Independent C++ provider toggle.
    const QByteArray cppSource = QByteArrayLiteral("auto v = 42;\n");
    const LanguageContext cppLang = makeLang(QStringLiteral("cpp"));
    const QByteArray cppCommented =
        applyToggle(svc, QStringLiteral("/tmp/solver.cpp"), cppSource, cppLang,
                    ByteRange{ByteOffset{0}, ByteOffset{0}});
    QCOMPARE(cppCommented, QByteArrayLiteral("// auto v = 42;\n"));
    const QByteArray cppUncommented =
        applyToggle(svc, QStringLiteral("/tmp/solver.cpp"), cppCommented, cppLang,
                    ByteRange{ByteOffset{0}, ByteOffset{0}});
    QCOMPARE(cppUncommented, cppSource);
  }

  void testFortranFreeFormAndFixedFormColumnPreservation() {
    RefactorRegistry registry;
    registerBuiltinRefactorProviders(registry);
    RefactorService svc(registry);

    // Free-form Fortran (.f90) uses indentation-aligned '!'.
    const QByteArray freeSrc = QByteArrayLiteral("  real :: x\n  x = 1.0\n");
    const LanguageContext freeLang = makeLang(QStringLiteral("fortran"));
    const QByteArray freeCommented =
        applyToggle(svc, QStringLiteral("/tmp/stencil.f90"), freeSrc, freeLang,
                    ByteRange{ByteOffset{0}, ByteOffset{static_cast<std::uint64_t>(freeSrc.size())}});
    QCOMPARE(freeCommented, QByteArrayLiteral("  ! real :: x\n  ! x = 1.0\n"));
    const QByteArray freeRoundTrip =
        applyToggle(svc, QStringLiteral("/tmp/stencil.f90"), freeCommented, freeLang,
                    ByteRange{ByteOffset{0},
                              ByteOffset{static_cast<std::uint64_t>(freeCommented.size())}});
    QCOMPARE(freeRoundTrip, freeSrc);

    // Fixed-form Fortran (.f / dialect == "fixed"): column-1 '!' without shifting columns 2-72.
    const QByteArray fixedSrc =
        QByteArrayLiteral("      REAL :: A\n      A = 2.0\n");
    const LanguageContext fixedLang = makeLang(QStringLiteral("fortran"), QStringLiteral("fixed"));
    const QByteArray fixedCommented =
        applyToggle(svc, QStringLiteral("/tmp/legacy.f"), fixedSrc, fixedLang,
                    ByteRange{ByteOffset{0},
                              ByteOffset{static_cast<std::uint64_t>(fixedSrc.size())}});
    QCOMPARE(fixedCommented, QByteArrayLiteral("!     REAL :: A\n!     A = 2.0\n"));
    QCOMPARE(fixedCommented.size(), fixedSrc.size());
    // Column 7 (0-based index 6) must still hold 'R' and 'A'.
    QCOMPARE(fixedCommented.at(6), 'R');

    const QByteArray fixedUncommented =
        applyToggle(svc, QStringLiteral("/tmp/legacy.f"), fixedCommented, fixedLang,
                    ByteRange{ByteOffset{0},
                              ByteOffset{static_cast<std::uint64_t>(fixedCommented.size())}});
    QCOMPARE(fixedUncommented, fixedSrc);

    // Existing 'C' in column 1 must also uncomment in-place without shifting columns 2-72.
    const QByteArray legacyCComment = QByteArrayLiteral("C     COMPUTE NORM\n");
    const QByteArray legacyUncommented =
        applyToggle(svc, QStringLiteral("/tmp/legacy.for"), legacyCComment, fixedLang,
                    ByteRange{ByteOffset{0}, ByteOffset{0}});
    QCOMPARE(legacyUncommented, QByteArrayLiteral("      COMPUTE NORM\n"));
    QCOMPARE(legacyUncommented.size(), legacyCComment.size());
  }

  void testAssemblyDialectTableAndAmbiguousHandling() {
    RefactorRegistry registry;
    registerBuiltinRefactorProviders(registry);
    RefactorService svc(registry);

    // 1. x86 / x86_64 GAS -> '#' and NEVER ';'.
    const QByteArray gasLine = QByteArrayLiteral("  movq %rdi, %rax ; nop\n");
    const LanguageContext x86Gas =
        makeLang(QStringLiteral("asm"), QStringLiteral("gas"), QStringLiteral("x86_64-linux-gnu"));
    QCOMPARE(AsmRefactorProvider::resolveDialect(x86Gas, u"/tmp/k.s"), AsmDialect::X86Gas);
    QCOMPARE(AsmRefactorProvider::commentPrefixForDialect(AsmDialect::X86Gas),
             std::optional<QByteArray>(QByteArrayLiteral("#")));
    const QByteArray gasCommented =
        applyToggle(svc, QStringLiteral("/tmp/k.s"), gasLine, x86Gas,
                    ByteRange{ByteOffset{0}, ByteOffset{0}});
    QCOMPARE(gasCommented, QByteArrayLiteral("  # movq %rdi, %rax ; nop\n"));
    QVERIFY(!gasCommented.trimmed().startsWith(';'));
    const QByteArray gasUncommented =
        applyToggle(svc, QStringLiteral("/tmp/k.s"), gasCommented, x86Gas,
                    ByteRange{ByteOffset{0}, ByteOffset{0}});
    QCOMPARE(gasUncommented, gasLine);

    // 2. x86 / x86_64 NASM / MASM -> ';'.
    const QByteArray nasmLine = QByteArrayLiteral("  mov rax, rdi\n");
    const LanguageContext nasmLang =
        makeLang(QStringLiteral("asm"), QStringLiteral("nasm"), QStringLiteral("x86_64-linux-gnu"));
    QCOMPARE(AsmRefactorProvider::resolveDialect(nasmLang, u"/tmp/k.asm"), AsmDialect::X86NasmMasm);
    const QByteArray nasmCommented =
        applyToggle(svc, QStringLiteral("/tmp/k.asm"), nasmLine, nasmLang,
                    ByteRange{ByteOffset{0}, ByteOffset{0}});
    QCOMPARE(nasmCommented, QByteArrayLiteral("  ; mov rax, rdi\n"));

    const LanguageContext masmLang = makeLang(
        QStringLiteral("asm"), QStringLiteral("masm"), QStringLiteral("x86_64-pc-windows-msvc"));
    QCOMPARE(AsmRefactorProvider::resolveDialect(masmLang, u"/tmp/k.asm"), AsmDialect::X86NasmMasm);
    QCOMPARE(applyToggle(svc, QStringLiteral("/tmp/k.asm"), nasmLine, masmLang,
                         ByteRange{ByteOffset{0}, ByteOffset{0}}),
             QByteArrayLiteral("  ; mov rax, rdi\n"));

    // 3. ARM32 GAS -> '@'.
    const QByteArray arm32Line = QByteArrayLiteral("  add r0, r0, #1\n");
    const LanguageContext arm32Gas = makeLang(
        QStringLiteral("asm"), QStringLiteral("gas"), QStringLiteral("armv7-linux-gnueabihf"));
    QCOMPARE(AsmRefactorProvider::resolveDialect(arm32Gas, u"/tmp/k.S"), AsmDialect::Arm32Gas);
    QCOMPARE(applyToggle(svc, QStringLiteral("/tmp/k.S"), arm32Line, arm32Gas,
                         ByteRange{ByteOffset{0}, ByteOffset{0}}),
             QByteArrayLiteral("  @ add r0, r0, #1\n"));

    // 4. AArch64 GAS -> '//'.
    const QByteArray aarch64Line = QByteArrayLiteral("  add x0, x0, #1\n");
    const LanguageContext aarch64Gas =
        makeLang(QStringLiteral("asm"), QStringLiteral("gas"), QStringLiteral("aarch64-linux-gnu"));
    QCOMPARE(AsmRefactorProvider::resolveDialect(aarch64Gas, u"/tmp/k.S"), AsmDialect::AArch64Gas);
    QCOMPARE(applyToggle(svc, QStringLiteral("/tmp/k.S"), aarch64Line, aarch64Gas,
                         ByteRange{ByteOffset{0}, ByteOffset{0}}),
             QByteArrayLiteral("  // add x0, x0, #1\n"));

    // 5. Unknown / ambiguous dialect -> AvailabilityState::Ambiguous (never guesses).
    const LanguageContext unknownAsm = makeLang(QStringLiteral("asm"));
    const RefactorContext ambigCtx =
        makeContext(QStringLiteral("/tmp/mystery.s"), gasLine, unknownAsm,
                    ByteRange{ByteOffset{0}, ByteOffset{0}});
    const Availability ambigAvail = svc.checkAvailability(ambigCtx, LineCommentAction::kActionId);
    QCOMPARE(ambigAvail.state, AvailabilityState::Ambiguous);
    QVERIFY(!ambigAvail.reason.isEmpty());

    const auto ambigPlan =
        svc.planAction(ambigCtx, LineCommentAction::kActionId, ToggleCommentArgs{});
    QVERIFY(!ambigPlan.has_value());
    QCOMPARE(ambigPlan.error().code, RefactorErrorCode::SemanticConflict);

    // Bare "gas" without target architecture is also ambiguous.
    const LanguageContext bareGas = makeLang(QStringLiteral("asm"), QStringLiteral("gas"));
    QCOMPARE(AsmRefactorProvider::resolveDialect(bareGas, u"/tmp/k.s"), AsmDialect::Unknown);
  }

  void testUnicodeBeforeSelectionAndCrlfPreserved() {
    RefactorRegistry registry;
    registerBuiltinRefactorProviders(registry);
    RefactorService svc(registry);

    // Multi-byte UTF-8 header before selection + CRLF line endings.
    const QByteArray src =
        QByteArray("// header αβγ 日本語\r\n  int x = 1;\r\n  int y = 2;\r\n");
    const std::uint64_t selStart = static_cast<std::uint64_t>(src.indexOf("  int x"));
    const std::uint64_t selEnd = static_cast<std::uint64_t>(src.size());

    const LanguageContext cppLang = makeLang(QStringLiteral("cpp"));
    const QByteArray commented =
        applyToggle(svc, QStringLiteral("/tmp/crlf.cpp"), src, cppLang,
                    ByteRange{ByteOffset{selStart}, ByteOffset{selEnd}});
    const QByteArray expected =
        QByteArray("// header αβγ 日本語\r\n  // int x = 1;\r\n  // int y = 2;\r\n");
    QCOMPARE(commented, expected);

    const QByteArray roundTrip =
        applyToggle(svc, QStringLiteral("/tmp/crlf.cpp"), commented, cppLang,
                    ByteRange{ByteOffset{selStart},
                              ByteOffset{static_cast<std::uint64_t>(commented.size())}});
    QCOMPARE(roundTrip, src);
  }

  void testReadOnlyAndInvalidSelectionGuards() {
    RefactorRegistry registry;
    registerBuiltinRefactorProviders(registry);
    RefactorService svc(registry);

    const QByteArray utf8 = QByteArray("const char* s = \"α\";\n");
    const LanguageContext cLang = makeLang(QStringLiteral("c"));

    // Read-only returns AvailabilityState::ReadOnly.
    const RefactorContext roCtx = makeContext(QStringLiteral("/tmp/ro.c"), utf8, cLang,
                                              ByteRange{ByteOffset{0}, ByteOffset{0}}, true);
    QCOMPARE(svc.checkAvailability(roCtx, LineCommentAction::kActionId).state,
             AvailabilityState::ReadOnly);

    // Out-of-bounds offset returns AvailabilityState::InvalidSelection.
    const RefactorContext oobCtx =
        makeContext(QStringLiteral("/tmp/oob.c"), utf8, cLang,
                    ByteRange{ByteOffset{0},
                              ByteOffset{static_cast<std::uint64_t>(utf8.size() + 5)}});
    QCOMPARE(svc.checkAvailability(oobCtx, LineCommentAction::kActionId).state,
             AvailabilityState::InvalidSelection);

    // Mid-UTF-8 continuation byte offset returns AvailabilityState::InvalidSelection.
    const int alphaPos = utf8.indexOf("\xCE\xB1");
    QVERIFY(alphaPos > 0);
    const RefactorContext midUtf8Ctx =
        makeContext(QStringLiteral("/tmp/mid.c"), utf8, cLang,
                    ByteRange{ByteOffset{static_cast<std::uint64_t>(alphaPos + 1)},
                              ByteOffset{static_cast<std::uint64_t>(alphaPos + 1)}});
    QCOMPARE(svc.checkAvailability(midUtf8Ctx, LineCommentAction::kActionId).state,
             AvailabilityState::InvalidSelection);
  }

  void testRustZigOdinSafeRefactorsAndRefusals() {
    RefactorRegistry registry;
    registerBuiltinRefactorProviders(registry);
    RefactorService svc(registry);

    auto rangeOf = [](const QByteArray& src, const QByteArray& needle, qsizetype from = 0) -> ByteRange {
      const qsizetype pos = src.indexOf(needle, from);
      return ByteRange{ByteOffset{static_cast<std::uint64_t>(pos)},
                       ByteOffset{static_cast<std::uint64_t>(pos + needle.size())}};
    };
    auto applyAction = [&](const QString& path, const QByteArray& src, const QString& langId,
                           ByteRange sel, QStringView actionId,
                           const ActionArguments& args) -> std::expected<QByteArray, RefactorError> {
      const RefactorContext ctx = makeContext(path, src, makeLang(langId), sel);
      const auto plan = svc.planAction(ctx, actionId, args);
      if (!plan.has_value()) return std::unexpected(plan.error());
      return RefactorValidator::applyDocumentEdit(plan->documents.front(), ctx.document);
    };

    // 1. Rust: local rename skips //, nested /* /* */ */, "...", r#"..."#, 'a lifetime, and .field.
    {
      const QByteArray rs = QByteArrayLiteral(
          "fn run<'count>(count: i32, obj: S) -> i32 {\n"
          "  // count in line comment\n"
          "  /* outer /* count */ inner */\n"
          "  let s1 = \"count\";\n"
          "  let s2 = r#\"count\"#;\n"
          "  let r#type = count + obj.count;\n"
          "  r#type + count\n"
          "}\n");
      const auto renamed = applyAction(
          QStringLiteral("/tmp/k.rs"), rs, QStringLiteral("rust"),
          rangeOf(rs, QByteArrayLiteral("count"), rs.indexOf("(count")),
          u"refactor.rename_local", RenameArgs{QStringLiteral("total")});
      QVERIFY2(renamed.has_value(), qPrintable(renamed.has_value() ? QString() : renamed.error().message));
      QVERIFY(renamed->contains("fn run<'count>(total: i32, obj: S)"));
      QVERIFY(renamed->contains("// count in line comment"));
      QVERIFY(renamed->contains("/* outer /* count */ inner */"));
      QVERIFY(renamed->contains("\"count\""));
      QVERIFY(renamed->contains("r#\"count\"#"));
      QVERIFY(renamed->contains("let r#type = total + obj.count;"));
      QVERIFY(renamed->contains("r#type + total"));

      // Reject Rust keyword and scope collision.
      const auto kwErr = applyAction(
          QStringLiteral("/tmp/k.rs"), rs, QStringLiteral("rust"),
          rangeOf(rs, QByteArrayLiteral("count"), rs.indexOf("(count")),
          u"refactor.rename_local", RenameArgs{QStringLiteral("match")});
      QVERIFY(!kwErr.has_value());
      const auto colErr = applyAction(
          QStringLiteral("/tmp/k.rs"), rs, QStringLiteral("rust"),
          rangeOf(rs, QByteArrayLiteral("count"), rs.indexOf("(count")),
          u"refactor.rename_local", RenameArgs{QStringLiteral("s1")});
      QVERIFY(!colErr.has_value());
      QCOMPARE(colErr.error().code, RefactorErrorCode::SemanticConflict);

      // Rust Extract Local Variable (`let`) preserves indent; Block Comment wraps/unwraps.
      const QByteArray rsExpr = QByteArrayLiteral("fn f(a: i32) -> i32 {\n    return a * 2 + 1;\n}\n");
      const auto extVar = applyAction(
          QStringLiteral("/tmp/k.rs"), rsExpr, QStringLiteral("rust"),
          rangeOf(rsExpr, QByteArrayLiteral("a * 2 + 1")),
          u"refactor.extract_variable", ExtractVariableArgs{QStringLiteral("scaled")});
      QVERIFY2(extVar.has_value(), qPrintable(extVar.has_value() ? QString() : extVar.error().message));
      QCOMPARE(*extVar, QByteArrayLiteral("fn f(a: i32) -> i32 {\n    let scaled = a * 2 + 1;\n    return scaled;\n}\n"));

      const auto bcWrap = applyAction(
          QStringLiteral("/tmp/k.rs"), rsExpr, QStringLiteral("rust"),
          rangeOf(rsExpr, QByteArrayLiteral("a * 2 + 1")),
          u"refactor.toggle_block_comment", ToggleCommentArgs{});
      QVERIFY2(bcWrap.has_value(), qPrintable(bcWrap.has_value() ? QString() : bcWrap.error().message));
      QVERIFY(bcWrap->contains("/* a * 2 + 1 */"));
      const auto bcUnwrap = applyAction(
          QStringLiteral("/tmp/k.rs"), *bcWrap, QStringLiteral("rust"),
          rangeOf(*bcWrap, QByteArrayLiteral("/* a * 2 + 1 */")),
          u"refactor.toggle_block_comment", ToggleCommentArgs{});
      QVERIFY(bcUnwrap.has_value());
      QCOMPARE(*bcUnwrap, rsExpr);

      // Rust Extract Function succeeds when free vars have explicit types; refuses untyped locals.
      const QByteArray rsTyped = QByteArrayLiteral(
          "fn work(a: i32, b: i32) {\n"
          "    let sum: i32 = a + b;\n"
          "    println!(\"{}\", sum);\n"
          "}\n");
      const auto extFn = applyAction(
          QStringLiteral("/tmp/k.rs"), rsTyped, QStringLiteral("rust"),
          rangeOf(rsTyped, QByteArrayLiteral("    let sum: i32 = a + b;\n    println!(\"{}\", sum);\n")),
          u"refactor.extract_function", ExtractFunctionArgs{QStringLiteral("emit_sum")});
      QVERIFY2(extFn.has_value(), qPrintable(extFn.has_value() ? QString() : extFn.error().message));
      QVERIFY(extFn->contains("fn emit_sum(a: i32, b: i32) {"));
      QVERIFY(extFn->contains("    emit_sum(a, b);"));

      const QByteArray rsUntyped = QByteArrayLiteral(
          "fn work() {\n"
          "    let mystery = compute();\n"
          "    consume(mystery);\n"
          "}\n");
      const auto extRefuse = applyAction(
          QStringLiteral("/tmp/k.rs"), rsUntyped, QStringLiteral("rust"),
          rangeOf(rsUntyped, QByteArrayLiteral("    consume(mystery);\n")),
          u"refactor.extract_function", ExtractFunctionArgs{QStringLiteral("helper")});
      QVERIFY(!extRefuse.has_value());
      QCOMPARE(extRefuse.error().code, RefactorErrorCode::SemanticConflict);
    }

    // 2. Zig: local rename skips // and \\ multiline strings; Extract `const`; refuses untyped fn; no block comment.
    {
      const QByteArray zig = QByteArrayLiteral(
          "pub fn step_fn(step: i32) i32 {\n"
          "    // step in comment\n"
          "    const txt =\n"
          "        \\\\step in raw multiline\n"
          "    ;\n"
          "    _ = txt;\n"
          "    return step + 1;\n"
          "}\n");
      const auto zRen = applyAction(
          QStringLiteral("/tmp/k.zig"), zig, QStringLiteral("zig"),
          rangeOf(zig, QByteArrayLiteral("step"), zig.indexOf("(step")),
          u"refactor.rename_local", RenameArgs{QStringLiteral("delta")});
      QVERIFY2(zRen.has_value(), qPrintable(zRen.has_value() ? QString() : zRen.error().message));
      QVERIFY(zRen->contains("pub fn step_fn(delta: i32) i32"));
      QVERIFY(zRen->contains("// step in comment"));
      QVERIFY(zRen->contains("\\\\step in raw multiline"));
      QVERIFY(zRen->contains("return delta + 1;"));

      QVERIFY(!applyAction(QStringLiteral("/tmp/k.zig"), zig, QStringLiteral("zig"),
                           rangeOf(zig, QByteArrayLiteral("step"), zig.indexOf("(step")),
                           u"refactor.rename_local", RenameArgs{QStringLiteral("comptime")})
                   .has_value());

      const QByteArray zigExpr = QByteArrayLiteral("pub fn f(a: i32) i32 {\n    return a * 2 + 1;\n}\n");
      const auto zConst = applyAction(
          QStringLiteral("/tmp/k.zig"), zigExpr, QStringLiteral("zig"),
          rangeOf(zigExpr, QByteArrayLiteral("a * 2 + 1")),
          u"refactor.extract_variable", ExtractVariableArgs{QStringLiteral("scaled")});
      QVERIFY2(zConst.has_value(), qPrintable(zConst.has_value() ? QString() : zConst.error().message));
      QCOMPARE(*zConst, QByteArrayLiteral("pub fn f(a: i32) i32 {\n    const scaled = a * 2 + 1;\n    return scaled;\n}\n"));

      const RefactorContext zigBcCtx = makeContext(
          QStringLiteral("/tmp/k.zig"), zigExpr, makeLang(QStringLiteral("zig")),
          rangeOf(zigExpr, QByteArrayLiteral("a * 2 + 1")));
      QCOMPARE(svc.checkAvailability(zigBcCtx, u"refactor.toggle_block_comment").state,
               AvailabilityState::Unsupported);

      const QByteArray zigUntyped = QByteArrayLiteral(
          "pub fn work() void {\n"
          "    const v = compute();\n"
          "    use(v);\n"
          "}\n");
      const auto zRefuse = applyAction(
          QStringLiteral("/tmp/k.zig"), zigUntyped, QStringLiteral("zig"),
          rangeOf(zigUntyped, QByteArrayLiteral("    use(v);\n")),
          u"refactor.extract_function", ExtractFunctionArgs{QStringLiteral("helper")});
      QVERIFY(!zRefuse.has_value());
      QCOMPARE(zRefuse.error().code, RefactorErrorCode::SemanticConflict);
    }

    // 3. Odin: local rename skips //, nested /* /* */ */, and `raw`; Extract `:=` (no `;`); Extract `proc`.
    {
      const QByteArray odin = QByteArrayLiteral(
          "compute :: proc(step: int) -> int {\n"
          "    // step comment\n"
          "    /* outer /* step */ inner */\n"
          "    raw := `step raw`\n"
          "    _ = raw\n"
          "    return step * 2\n"
          "}\n");
      const auto oRen = applyAction(
          QStringLiteral("/tmp/k.odin"), odin, QStringLiteral("odin"),
          rangeOf(odin, QByteArrayLiteral("step"), odin.indexOf("(step")),
          u"refactor.rename_local", RenameArgs{QStringLiteral("delta")});
      QVERIFY2(oRen.has_value(), qPrintable(oRen.has_value() ? QString() : oRen.error().message));
      QVERIFY(oRen->contains("compute :: proc(delta: int) -> int"));
      QVERIFY(oRen->contains("// step comment"));
      QVERIFY(oRen->contains("/* outer /* step */ inner */"));
      QVERIFY(oRen->contains("`step raw`"));
      QVERIFY(oRen->contains("return delta * 2"));

      const QByteArray odinExpr = QByteArrayLiteral("f :: proc(a: int) -> int {\n    return a * 2 + 1\n}\n");
      const auto oVar = applyAction(
          QStringLiteral("/tmp/k.odin"), odinExpr, QStringLiteral("odin"),
          rangeOf(odinExpr, QByteArrayLiteral("a * 2 + 1")),
          u"refactor.extract_variable", ExtractVariableArgs{QStringLiteral("scaled")});
      QVERIFY2(oVar.has_value(), qPrintable(oVar.has_value() ? QString() : oVar.error().message));
      QCOMPARE(*oVar, QByteArrayLiteral("f :: proc(a: int) -> int {\n    scaled := a * 2 + 1\n    return scaled\n}\n"));
      QVERIFY(!oVar->contains(';'));

      const QByteArray odinProc = QByteArrayLiteral(
          "run :: proc(a, b: int, vals: []f64) {\n"
          "    log_step(a, b, vals)\n"
          "}\n");
      const auto oProc = applyAction(
          QStringLiteral("/tmp/k.odin"), odinProc, QStringLiteral("odin"),
          rangeOf(odinProc, QByteArrayLiteral("    log_step(a, b, vals)\n")),
          u"refactor.extract_function", ExtractFunctionArgs{QStringLiteral("emit_step")});
      QVERIFY2(oProc.has_value(), qPrintable(oProc.has_value() ? QString() : oProc.error().message));
      QVERIFY(oProc->contains("emit_step :: proc(a: int, b: int, vals: []f64) {"));
      QVERIFY(oProc->contains("    emit_step(a, b, vals)\n"));
    }
  }

  void testAsmLabelRenameEquateAndBlockCommentSafety() {
    RefactorRegistry registry;
    registerBuiltinRefactorProviders(registry);
    RefactorService svc(registry);

    auto rangeOf = [](const QByteArray& src, const QByteArray& needle, qsizetype from = 0) -> ByteRange {
      const qsizetype pos = src.indexOf(needle, from);
      return ByteRange{ByteOffset{static_cast<std::uint64_t>(pos)},
                       ByteOffset{static_cast<std::uint64_t>(pos + needle.size())}};
    };

    // 1. NASM local `.loop:` rename MUST stay inside enclosing global label block (`func_a:`),
    //    never touching `func_b:`'s `.loop:`, comments, or strings.
    const QByteArray nasm = QByteArrayLiteral(
        "section .text\n"
        "global func_a\n"
        "func_a:\n"
        ".loop:\n"
        "    dec rcx ; .loop comment\n"
        "    jne .loop\n"
        "    ret\n"
        "func_b:\n"
        ".loop:\n"
        "    dec rdx\n"
        "    jne .loop\n"
        "    ret\n"
        "section .data\n"
        "msg db \".loop\", 0\n");
    const LanguageContext nasmLang = makeLang(QStringLiteral("asm"), QStringLiteral("nasm"));
    const RefactorContext nasmRenCtx = makeContext(
        QStringLiteral("/tmp/k.nasm"), nasm, nasmLang,
        rangeOf(nasm, QByteArrayLiteral(".loop"), nasm.indexOf("func_a:")));
    const auto nasmRenPlan =
        svc.planAction(nasmRenCtx, u"refactor.rename_label", RenameArgs{QStringLiteral(".retry")});
    QVERIFY2(nasmRenPlan.has_value(),
             qPrintable(nasmRenPlan.has_value() ? QString() : nasmRenPlan.error().message));
    const auto nasmRenOut =
        RefactorValidator::applyDocumentEdit(nasmRenPlan->documents.front(), nasmRenCtx.document);
    QVERIFY(nasmRenOut.has_value());
    QVERIFY(nasmRenOut->contains("func_a:\n.retry:\n    dec rcx ; .loop comment\n    jne .retry\n"));
    QVERIFY(nasmRenOut->contains("func_b:\n.loop:\n    dec rdx\n    jne .loop\n"));
    QVERIFY(nasmRenOut->contains("msg db \".loop\", 0\n"));

    // Reject register/mnemonic collisions on label rename.
    const RefactorContext nasmGlobalCtx = makeContext(
        QStringLiteral("/tmp/k.nasm"), nasm, nasmLang,
        rangeOf(nasm, QByteArrayLiteral("func_a"), nasm.indexOf("func_a:")));
    QVERIFY(!svc.planAction(nasmGlobalCtx, u"refactor.rename_label", RenameArgs{QStringLiteral("rax")}).has_value());
    QVERIFY(!svc.planAction(nasmGlobalCtx, u"refactor.rename_label", RenameArgs{QStringLiteral("mov")}).has_value());
    QVERIFY(!svc.planAction(nasmGlobalCtx, u"refactor.rename_label", RenameArgs{QStringLiteral("func_b")}).has_value());

    // NASM Extract Equate emits `equ`; NASM block comment is Unsupported.
    const QByteArray nasmEqSrc = QByteArrayLiteral("section .text\n_start:\n    mov rax, 64\n");
    const RefactorContext nasmEqCtx = makeContext(
        QStringLiteral("/tmp/k.nasm"), nasmEqSrc, nasmLang,
        rangeOf(nasmEqSrc, QByteArrayLiteral("64")));
    const auto nasmEqPlan =
        svc.planAction(nasmEqCtx, u"refactor.extract_equate", ExtractVariableArgs{QStringLiteral("BUF_SIZE")});
    QVERIFY2(nasmEqPlan.has_value(),
             qPrintable(nasmEqPlan.has_value() ? QString() : nasmEqPlan.error().message));
    const auto nasmEqOut =
        RefactorValidator::applyDocumentEdit(nasmEqPlan->documents.front(), nasmEqCtx.document);
    QVERIFY(nasmEqOut.has_value());
    QVERIFY(nasmEqOut->contains("BUF_SIZE equ 64\n"));
    QVERIFY(nasmEqOut->contains("mov rax, BUF_SIZE\n"));
    QCOMPARE(svc.checkAvailability(nasmEqCtx, u"refactor.toggle_block_comment").state,
             AvailabilityState::Unsupported);

    // 2. GAS x86_64: label rename, `.equ` preserving `$` sigil, and `/* */` block comment.
    const QByteArray gasX86 = QByteArrayLiteral(
        ".text\n"
        ".globl entry\n"
        "entry:\n"
        "  movq $64, %rax # entry comment\n"
        "  jmp done\n"
        "done:\n"
        "  retq\n");
    const LanguageContext gasX86Lang =
        makeLang(QStringLiteral("asm"), QStringLiteral("gas"), QStringLiteral("x86_64-linux-gnu"));
    const RefactorContext gasRenCtx = makeContext(
        QStringLiteral("/tmp/k.s"), gasX86, gasX86Lang, rangeOf(gasX86, QByteArrayLiteral("done")));
    const auto gasRenPlan =
        svc.planAction(gasRenCtx, u"refactor.rename_label", RenameArgs{QStringLiteral("exit_ok")});
    QVERIFY2(gasRenPlan.has_value(),
             qPrintable(gasRenPlan.has_value() ? QString() : gasRenPlan.error().message));
    const auto gasRenOut =
        RefactorValidator::applyDocumentEdit(gasRenPlan->documents.front(), gasRenCtx.document);
    QVERIFY(gasRenOut.has_value());
    QVERIFY(gasRenOut->contains("jmp exit_ok\nexit_ok:\n"));

    const RefactorContext gasEqCtx = makeContext(
        QStringLiteral("/tmp/k.s"), gasX86, gasX86Lang, rangeOf(gasX86, QByteArrayLiteral("$64")));
    const auto gasEqPlan =
        svc.planAction(gasEqCtx, u"refactor.extract_equate", ExtractVariableArgs{QStringLiteral("BUF_SIZE")});
    QVERIFY2(gasEqPlan.has_value(),
             qPrintable(gasEqPlan.has_value() ? QString() : gasEqPlan.error().message));
    const auto gasEqOut =
        RefactorValidator::applyDocumentEdit(gasEqPlan->documents.front(), gasEqCtx.document);
    QVERIFY(gasEqOut.has_value());
    QVERIFY(gasEqOut->contains(".equ BUF_SIZE, 64\n"));
    QVERIFY(gasEqOut->contains("movq $BUF_SIZE, %rax"));

    QCOMPARE(svc.checkAvailability(gasEqCtx, u"refactor.toggle_block_comment").state,
             AvailabilityState::Available);

    // 3. Unknown / ambiguous `.s` refuses rename_label, extract_equate, and block_comment cleanly.
    const RefactorContext ambigCtx = makeContext(
        QStringLiteral("/tmp/unk.s"), gasX86, makeLang(QStringLiteral("asm")),
        rangeOf(gasX86, QByteArrayLiteral("done")));
    QCOMPARE(svc.checkAvailability(ambigCtx, u"refactor.rename_label").state,
             AvailabilityState::Ambiguous);
    QCOMPARE(svc.checkAvailability(ambigCtx, u"refactor.extract_equate").state,
             AvailabilityState::Ambiguous);
    QCOMPARE(svc.checkAvailability(ambigCtx, u"refactor.toggle_block_comment").state,
             AvailabilityState::Ambiguous);
  }

  void testScopedRefactorActionGuardsAndErrorCodeParity() {
    auto rangeOf = [](const QByteArray& src, const QByteArray& needle) -> ByteRange {
      const qsizetype pos = src.indexOf(needle);
      return ByteRange{ByteOffset{static_cast<std::uint64_t>(pos)},
                       ByteOffset{static_cast<std::uint64_t>(pos + needle.size())}};
    };
    Availability forcedAvail{AvailabilityState::Available, {}};
    int planCalls = 0;
    ActionDescriptor desc{QStringLiteral("demo.replace"), QStringLiteral("Demo Replace"),
                          QStringLiteral("Convert"), AnalysisRequirement::SyntaxTree, false};
    ScopedRefactorAction action(
        desc, QStringLiteral("demo"),
        [&](const RefactorContext& ctx) {
          if (!forcedAvail.isAvailable()) return forcedAvail;
          return ScopedRefactorAction::requireNonEmptySelection(ctx);
        },
        [&](std::string_view, const RefactorContext& ctx, const ActionArguments&,
            std::stop_token) -> PlanResult {
          ++planCalls;
          DocumentEdit de{ctx.document.id, ctx.document.revision,
                          {TextEdit{ctx.selection, QByteArrayLiteral("OK")}}};
          RefactorPlan plan;
          plan.title = QStringLiteral("Demo");
          plan.description = QStringLiteral("Demo");
          plan.documents.push_back(std::move(de));
          return plan;
        });

    const QByteArray src = QByteArrayLiteral("hello world\n");
    const ByteRange word = rangeOf(src, QByteArrayLiteral("hello"));

    // Read-only context -> ReadOnly availability & Unsupported error code.
    const RefactorContext roCtx = makeContext(QStringLiteral("/tmp/a.demo"), src,
                                              makeLang(QStringLiteral("demo")), word, true);
    QCOMPARE(action.availability(roCtx).state, AvailabilityState::ReadOnly);
    const auto roPlan = action.plan(roCtx, NoArgs{}, {});
    QVERIFY(!roPlan.has_value());
    QCOMPARE(roPlan.error().code, availabilityToErrorCode(AvailabilityState::ReadOnly));

    // Wrong language -> Unsupported.
    const RefactorContext otherCtx =
        makeContext(QStringLiteral("/tmp/a.cpp"), src, makeLang(QStringLiteral("cpp")), word);
    QCOMPARE(action.availability(otherCtx).state, AvailabilityState::Unsupported);
    const auto otherPlan = action.plan(otherCtx, NoArgs{}, {});
    QVERIFY(!otherPlan.has_value());
    QCOMPARE(otherPlan.error().code, RefactorErrorCode::Unsupported);

    // Empty selection when non-empty selection is required -> InvalidSelection.
    const RefactorContext emptySelCtx = makeContext(
        QStringLiteral("/tmp/a.demo"), src, makeLang(QStringLiteral("demo")),
        ByteRange{ByteOffset{0}, ByteOffset{0}});
    QCOMPARE(action.availability(emptySelCtx).state, AvailabilityState::InvalidSelection);
    const auto emptyPlan = action.plan(emptySelCtx, NoArgs{}, {});
    QVERIFY(!emptyPlan.has_value());
    QCOMPARE(emptyPlan.error().code, RefactorErrorCode::InvalidSelection);

    // Pre-cancelled stop_token -> Cancelled without invoking planFn.
    const RefactorContext okCtx =
        makeContext(QStringLiteral("/tmp/a.demo"), src, makeLang(QStringLiteral("demo")), word);
    std::stop_source stopSrc;
    stopSrc.request_stop();
    const auto cancelPlan = action.plan(okCtx, NoArgs{}, stopSrc.get_token());
    QVERIFY(!cancelPlan.has_value());
    QCOMPARE(cancelPlan.error().code, RefactorErrorCode::Cancelled);
    QCOMPARE(planCalls, 0);

    // Error-code mapping parity across all non-available AvailabilityState values.
    const Availability states[] = {
        Availability{AvailabilityState::Ambiguous, QStringLiteral("ambig")},
        Availability{AvailabilityState::Unsafe, QStringLiteral("unsafe")},
        Availability{AvailabilityState::MissingBackend, QStringLiteral("missing")},
        Availability{AvailabilityState::Indexing, QStringLiteral("indexing")},
        Availability{AvailabilityState::InvalidSelection, QStringLiteral("sel")},
    };
    for (const auto& av : states) {
      forcedAvail = av;
      const auto res = action.plan(okCtx, NoArgs{}, {});
      QVERIFY(!res.has_value());
      QCOMPARE(res.error().code, availabilityToErrorCode(av.state));
    }

    forcedAvail = Availability{AvailabilityState::Available, {}};
    const auto okPlan = action.plan(okCtx, NoArgs{}, {});
    QVERIFY(okPlan.has_value());
    QCOMPARE(planCalls, 1);
  }

  void testChangeSignatureRegistrationAndPlanEndToEnd() {
    auto rangeOf = [](const QByteArray& src, const QByteArray& needle) -> ByteRange {
      const qsizetype pos = src.indexOf(needle);
      return ByteRange{ByteOffset{static_cast<std::uint64_t>(pos)},
                       ByteOffset{static_cast<std::uint64_t>(pos + needle.size())}};
    };
    RefactorRegistry reg;
    registerBuiltinRefactorProviders(reg);
    RefactorService svc(reg);

    auto assertRegistered = [&](const RefactorContext& ctx, QStringView actionId) {
      const auto list = svc.listActions(ctx);
      bool found = false;
      for (const auto& st : list) {
        if (st.descriptor.id == actionId) {
          found = true;
          QCOMPARE(st.descriptor.inputSpec.kind, ActionInputKind::ChangeSignature);
          QVERIFY(st.descriptor.inputSpec.requiresPrompt());
        }
      }
      QVERIFY2(found, qPrintable(QString(actionId)));
    };

    // 1. Rust Change Signature via RefactorService.
    const QByteArray rsSrc = QByteArrayLiteral(
        "fn scale(a: i32, b: i32) -> i32 { a + b }\n"
        "fn caller() -> i32 { scale(1, 2) }\n");
    const RefactorContext rsCtx = makeContext(QStringLiteral("/tmp/sig.rs"), rsSrc,
                                              makeLang(QStringLiteral("rust")),
                                              rangeOf(rsSrc, QByteArrayLiteral("scale")));
    assertRegistered(rsCtx, rust::RustRefactorProvider::kChangeSignatureActionId);
    ChangeSignatureArgs rsArgs;
    rsArgs.newParams = {
        ChangeSignatureParamSpec{1, QStringLiteral("b"), QStringLiteral("i32"), {}, {}},
        ChangeSignatureParamSpec{0, QStringLiteral("a"), QStringLiteral("i32"), {}, {}},
        ChangeSignatureParamSpec{-1, QStringLiteral("c"), QStringLiteral("i32"), {}, QStringLiteral("0")},
    };
    const auto rsPlan =
        svc.planAction(rsCtx, rust::RustRefactorProvider::kChangeSignatureActionId, rsArgs);
    QVERIFY2(rsPlan.has_value(), qPrintable(rsPlan.has_value() ? QString() : rsPlan.error().message));
    const auto rsOut = RefactorValidator::applyDocumentEdit(rsPlan->documents.front(), rsCtx.document);
    QVERIFY(rsOut.has_value());
    QVERIFY2(rsOut->contains("fn scale(b: i32, a: i32, c: i32)"), rsOut->constData());
    QVERIFY2(rsOut->contains("scale(2, 1, 0)"), rsOut->constData());

    // 2. Zig Change Signature via RefactorService.
    const QByteArray zigSrc = QByteArrayLiteral(
        "fn scale(a: i32, b: i32) i32 { return a + b; }\n"
        "fn caller() i32 { return scale(1, 2); }\n");
    const RefactorContext zigCtx = makeContext(QStringLiteral("/tmp/sig.zig"), zigSrc,
                                               makeLang(QStringLiteral("zig")),
                                               rangeOf(zigSrc, QByteArrayLiteral("scale")));
    assertRegistered(zigCtx, zig::ZigRefactorProvider::kChangeSignatureActionId);
    const auto zigPlan =
        svc.planAction(zigCtx, zig::ZigRefactorProvider::kChangeSignatureActionId, rsArgs);
    QVERIFY2(zigPlan.has_value(),
             qPrintable(zigPlan.has_value() ? QString() : zigPlan.error().message));
    const auto zigOut = RefactorValidator::applyDocumentEdit(zigPlan->documents.front(), zigCtx.document);
    QVERIFY(zigOut.has_value());
    QVERIFY2(zigOut->contains("fn scale(b: i32, a: i32, c: i32)"), zigOut->constData());
    QVERIFY2(zigOut->contains("scale(2, 1, 0)"), zigOut->constData());

    // 3. Odin Change Signature via RefactorService.
    const QByteArray odinSrc = QByteArrayLiteral(
        "package demo\n"
        "scale :: proc(a: int, b: int) -> int { return a + b }\n"
        "caller :: proc() -> int { return scale(1, 2) }\n");
    const RefactorContext odinCtx = makeContext(QStringLiteral("/tmp/sig.odin"), odinSrc,
                                                makeLang(QStringLiteral("odin")),
                                                rangeOf(odinSrc, QByteArrayLiteral("scale")));
    assertRegistered(odinCtx, odin::OdinRefactorProvider::kChangeSignatureActionId);
    ChangeSignatureArgs odinArgs;
    odinArgs.newParams = {
        ChangeSignatureParamSpec{-2, QStringLiteral("b"), QStringLiteral("int"), {}, {}},
        ChangeSignatureParamSpec{-2, QStringLiteral("a"), QStringLiteral("int"), {}, {}},
        ChangeSignatureParamSpec{-1, QStringLiteral("c"), QStringLiteral("int"), {}, QStringLiteral("0")},
    };
    const auto odinPlan =
        svc.planAction(odinCtx, odin::OdinRefactorProvider::kChangeSignatureActionId, odinArgs);
    QVERIFY2(odinPlan.has_value(),
             qPrintable(odinPlan.has_value() ? QString() : odinPlan.error().message));
    const auto odinOut =
        RefactorValidator::applyDocumentEdit(odinPlan->documents.front(), odinCtx.document);
    QVERIFY(odinOut.has_value());
    QVERIFY2(odinOut->contains("scale :: proc(b: int, a: int, c: int)"), odinOut->constData());
    QVERIFY2(odinOut->contains("scale(2, 1, 0)"), odinOut->constData());
  }
};

QTEST_MAIN(TestRefactorLanguages)
#include "test_refactor_languages.moc"
