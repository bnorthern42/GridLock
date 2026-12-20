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

#include "core/refactor/RefactorRegistry.hpp"
#include "core/refactor/RefactorService.hpp"
#include "core/refactor/RefactorValidator.hpp"
#include "core/refactor/languages/AsmRefactorProvider.hpp"
#include "core/refactor/languages/BuiltinRefactorProviders.hpp"
#include "core/refactor/languages/CRefactorProvider.hpp"
#include "core/refactor/languages/CppRefactorProvider.hpp"
#include "core/refactor/languages/FortranRefactorProvider.hpp"
#include "core/refactor/languages/LineCommentAction.hpp"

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
                          QStringLiteral("asm")}));

    QVERIFY(registry.providerForLanguage(u"c") != nullptr);
    QVERIFY(registry.providerForLanguage(u"cpp") != nullptr);
    QVERIFY(registry.providerForLanguage(u"fortran") != nullptr);
    QVERIFY(registry.providerForLanguage(u"asm") != nullptr);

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

    // Future languages must remain unregistered with zero core switch statements.
    QCOMPARE(registry.providerForLanguage(u"zig"), nullptr);
    QCOMPARE(registry.providerForLanguage(u"odin"), nullptr);
    QCOMPARE(registry.providerForLanguage(u"rust"), nullptr);
    QCOMPARE(registry.providerForExtension(u".zig"), nullptr);
    QCOMPARE(registry.providerForExtension(u".odin"), nullptr);
    QCOMPARE(registry.providerForExtension(u".rs"), nullptr);
    QVERIFY((!std::derived_from<CppRefactorProvider, CRefactorProvider>));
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
};

QTEST_MAIN(TestRefactorLanguages)
#include "test_refactor_languages.moc"
