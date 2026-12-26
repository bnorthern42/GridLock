/**
 * @file AsmRefactorProvider.cpp
 * @brief Implementation of dialect-aware AsmRefactorProvider composing LineCommentAction instances.
 */

#include "AsmRefactorProvider.hpp"
#include "AsmRefactorActions.hpp"
#include "LineCommentAction.hpp"

#include <QFileInfo>

#include <memory>
#include <utility>

namespace gridlock::core::refactor {

namespace {

bool containsAny(const QString& haystack, std::initializer_list<QLatin1StringView> needles) noexcept {
  for (const auto& needle : needles) {
    if (haystack.contains(needle)) {
      return true;
    }
  }
  return false;
}

bool isGasDialectToken(const QString& dialect) noexcept {
  return dialect == QLatin1String("gas") || dialect == QLatin1String("gnu") ||
         dialect == QLatin1String("att") || dialect == QLatin1String("at&t");
}

bool isAArch64Token(const QString& text) noexcept {
  return containsAny(text, {QLatin1StringView("aarch64"), QLatin1StringView("arm64")});
}

bool isArm32Token(const QString& text) noexcept {
  if (isAArch64Token(text)) return false;
  return text == QLatin1String("arm") ||
         containsAny(text, {QLatin1StringView("arm32"), QLatin1StringView("armv"),
                            QLatin1StringView("arm-"), QLatin1StringView("arm_"),
                            QLatin1StringView("thumb")});
}

bool isX86Token(const QString& text) noexcept {
  return containsAny(text, {QLatin1StringView("x86_64"), QLatin1StringView("x86-64"),
                            QLatin1StringView("amd64"), QLatin1StringView("x86"),
                            QLatin1StringView("i386"), QLatin1StringView("i486"),
                            QLatin1StringView("i586"), QLatin1StringView("i686")});
}

bool isGnuLikeTriple(const QString& triple) noexcept {
  return containsAny(triple, {QLatin1StringView("gnu"), QLatin1StringView("linux"),
                              QLatin1StringView("elf"), QLatin1StringView("musl"),
                              QLatin1StringView("bsd"), QLatin1StringView("darwin"),
                              QLatin1StringView("apple"), QLatin1StringView("mingw")});
}

LanguageContext effectiveLanguage(const RefactorContext& ctx) {
  LanguageContext lang = ctx.language;
  if (lang.dialect.trimmed().isEmpty() && !ctx.document.language.dialect.trimmed().isEmpty()) {
    lang.dialect = ctx.document.language.dialect;
  }
  if (lang.targetTriple.trimmed().isEmpty() &&
      !ctx.document.language.targetTriple.trimmed().isEmpty()) {
    lang.targetTriple = ctx.document.language.targetTriple;
  }
  if (lang.languageId.trimmed().isEmpty()) {
    lang.languageId = ctx.document.language.languageId;
  }
  return lang;
}

class AsmToggleCommentAction final : public IRefactorAction {
 public:
  AsmToggleCommentAction()
      : m_x86Gas(std::make_shared<LineCommentAction>(QByteArrayLiteral("#"))),
        m_x86NasmMasm(std::make_shared<LineCommentAction>(QByteArrayLiteral(";"))),
        m_arm32Gas(std::make_shared<LineCommentAction>(QByteArrayLiteral("@"))),
        m_aarch64Gas(std::make_shared<LineCommentAction>(QByteArrayLiteral("//"))) {}

  [[nodiscard]] ActionDescriptor descriptor() const override { return m_x86Gas->descriptor(); }

  [[nodiscard]] Availability availability(const RefactorContext& ctx) const override {
    const Availability base = LineCommentAction::validateSelectionContext(ctx);
    if (!base.isAvailable()) {
      return base;
    }
    const LanguageContext lang = effectiveLanguage(ctx);
    const AsmDialect dialect = AsmRefactorProvider::resolveDialect(lang, ctx.document.id.filePath);
    if (dialect == AsmDialect::Unknown) {
      return Availability{
          AvailabilityState::Ambiguous,
          QStringLiteral("Assembly comment prefix is ambiguous; specify an explicit dialect and "
                         "target architecture (x86/x86_64 GAS, NASM/MASM, ARM32 GAS, or AArch64 "
                         "GAS).")};
    }
    return Availability{AvailabilityState::Available, {}};
  }

  [[nodiscard]] PlanResult plan(const RefactorContext& ctx,
                                const ActionArguments& args,
                                std::stop_token stop = {}) const override {
    if (stop.stop_requested()) {
      return std::unexpected(RefactorError{RefactorErrorCode::Cancelled,
                                           QStringLiteral("Assembly comment toggle was cancelled.")});
    }
    const Availability avail = availability(ctx);
    if (!avail.isAvailable()) {
      RefactorErrorCode code = RefactorErrorCode::Unsupported;
      if (avail.state == AvailabilityState::InvalidSelection) {
        code = RefactorErrorCode::InvalidSelection;
      } else if (avail.state == AvailabilityState::Ambiguous) {
        code = RefactorErrorCode::SemanticConflict;
      }
      return std::unexpected(RefactorError{code, avail.reason});
    }

    const LanguageContext lang = effectiveLanguage(ctx);
    const AsmDialect dialect = AsmRefactorProvider::resolveDialect(lang, ctx.document.id.filePath);
    const LineCommentAction* delegate = delegateForDialect(dialect);
    if (!delegate) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::SemanticConflict,
          QStringLiteral("Assembly dialect could not be mapped to a comment action.")});
    }
    return delegate->plan(ctx, args, stop);
  }

 private:
  [[nodiscard]] const LineCommentAction* delegateForDialect(AsmDialect dialect) const noexcept {
    switch (dialect) {
      case AsmDialect::X86Gas:
        return m_x86Gas.get();
      case AsmDialect::X86NasmMasm:
        return m_x86NasmMasm.get();
      case AsmDialect::Arm32Gas:
        return m_arm32Gas.get();
      case AsmDialect::AArch64Gas:
        return m_aarch64Gas.get();
      case AsmDialect::Unknown:
        return nullptr;
    }
    return nullptr;
  }

  std::shared_ptr<const LineCommentAction> m_x86Gas;
  std::shared_ptr<const LineCommentAction> m_x86NasmMasm;
  std::shared_ptr<const LineCommentAction> m_arm32Gas;
  std::shared_ptr<const LineCommentAction> m_aarch64Gas;
};

}  // namespace

AsmRefactorProvider::AsmRefactorProvider() {
  m_actions.push_back(std::make_shared<AsmToggleCommentAction>());
  m_actions.push_back(createAsmBlockCommentAction());
  m_actions.push_back(createAsmRenameLabelAction());
  m_actions.push_back(createAsmExtractEquateAction());
}

QString AsmRefactorProvider::languageId() const { return QStringLiteral("asm"); }

QStringList AsmRefactorProvider::supportedExtensions() const {
  return {
      QStringLiteral(".s"),
      QStringLiteral(".S"),
      QStringLiteral(".asm"),
      QStringLiteral(".nasm"),
      QStringLiteral(".inc"),
  };
}

std::span<const std::shared_ptr<const IRefactorAction>> AsmRefactorProvider::actions() const {
  return m_actions;
}

AsmDialect AsmRefactorProvider::resolveDialect(const LanguageContext& lang, QStringView filePath) {
  const QString dialect = lang.dialect.trimmed().toLower();
  const QString triple = lang.targetTriple.trimmed().toLower();
  const QString suffix =
      filePath.trimmed().isEmpty() ? QString() : QFileInfo(filePath.toString()).suffix().toLower();

  // 1. Explicit NASM / MASM dialects (or unambiguous .nasm file when dialect is unset).
  if (containsAny(dialect,
                  {QLatin1StringView("nasm"), QLatin1StringView("masm"), QLatin1StringView("yasm")})) {
    return AsmDialect::X86NasmMasm;
  }
  if (dialect.isEmpty() && suffix == QLatin1String("nasm")) {
    return AsmDialect::X86NasmMasm;
  }

  // 2. Explicit AArch64 GAS (dialect or targetTriple).
  if (isAArch64Token(dialect)) {
    return AsmDialect::AArch64Gas;
  }
  if ((dialect.isEmpty() || isGasDialectToken(dialect)) && isAArch64Token(triple)) {
    return AsmDialect::AArch64Gas;
  }

  // 3. Explicit ARM32 GAS (dialect or targetTriple).
  if (isArm32Token(dialect)) {
    return AsmDialect::Arm32Gas;
  }
  if ((dialect.isEmpty() || isGasDialectToken(dialect)) && isArm32Token(triple)) {
    return AsmDialect::Arm32Gas;
  }

  // 4. Explicit x86 / x86_64 GAS (never ';' because ';' is a statement separator in GNU x86 as).
  const bool hasGasSyntaxInDialect =
      isGasDialectToken(dialect) ||
      containsAny(dialect, {QLatin1StringView("gas"), QLatin1StringView("gnu"),
                            QLatin1StringView("att"), QLatin1StringView("at&t")});
  if (hasGasSyntaxInDialect && (isX86Token(dialect) || isX86Token(triple))) {
    return AsmDialect::X86Gas;
  }
  if (dialect.isEmpty() && isX86Token(triple)) {
    if (triple.contains(QLatin1StringView("msvc"))) {
      return AsmDialect::X86NasmMasm;
    }
    if (isGnuLikeTriple(triple)) {
      return AsmDialect::X86Gas;
    }
  }

  return AsmDialect::Unknown;
}

std::optional<QByteArray> AsmRefactorProvider::commentPrefixForDialect(
    AsmDialect dialect) noexcept {
  switch (dialect) {
    case AsmDialect::X86Gas:
      return QByteArrayLiteral("#");
    case AsmDialect::X86NasmMasm:
      return QByteArrayLiteral(";");
    case AsmDialect::Arm32Gas:
      return QByteArrayLiteral("@");
    case AsmDialect::AArch64Gas:
      return QByteArrayLiteral("//");
    case AsmDialect::Unknown:
      return std::nullopt;
  }
  return std::nullopt;
}

}  // namespace gridlock::core::refactor
