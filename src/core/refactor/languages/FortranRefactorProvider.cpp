/**
 * @file FortranRefactorProvider.cpp
 * @brief Implementation of FortranRefactorProvider with free-form LineCommentAction("!")
 *        composition and fixed-form column-1 comment preservation.
 */

#include "FortranRefactorProvider.hpp"
#include "LineCommentAction.hpp"

#include <QFileInfo>

#include <cstdint>
#include <utility>
#include <vector>

namespace gridlock::core::refactor {

namespace {

struct FixedLineSpan {
  std::uint64_t lineStart = 0;
  std::uint64_t contentEnd = 0;
  bool isBlank = true;
};

bool isAsciiSpaceOrTab(char ch) noexcept { return ch == ' ' || ch == '\t'; }

bool isFixedFormCommentMarker(char ch) noexcept {
  return ch == '!' || ch == 'C' || ch == 'c' || ch == '*';
}

std::uint64_t findLineStart(const QByteArray& bytes, std::uint64_t offset) noexcept {
  std::uint64_t pos = offset;
  while (pos > 0 && bytes.at(static_cast<qsizetype>(pos - 1)) != '\n') {
    --pos;
  }
  return pos;
}

std::uint64_t findLineContentEnd(const QByteArray& bytes, std::uint64_t lineStart) noexcept {
  const auto total = static_cast<std::uint64_t>(bytes.size());
  std::uint64_t pos = lineStart;
  while (pos < total && bytes.at(static_cast<qsizetype>(pos)) != '\n') {
    ++pos;
  }
  if (pos > lineStart && bytes.at(static_cast<qsizetype>(pos - 1)) == '\r') {
    --pos;
  }
  return pos;
}

std::vector<FixedLineSpan> collectLines(const QByteArray& bytes, const ByteRange& selection) {
  std::vector<FixedLineSpan> lines;
  const auto total = static_cast<std::uint64_t>(bytes.size());

  const std::uint64_t firstStart = findLineStart(bytes, selection.begin.value);
  std::uint64_t lastAnchor = selection.begin.value;
  if (!selection.isEmpty()) {
    lastAnchor = selection.end.value - 1;
    if (bytes.at(static_cast<qsizetype>(lastAnchor)) == '\n' && lastAnchor > selection.begin.value) {
      --lastAnchor;
    }
  }
  const std::uint64_t lastStart = findLineStart(bytes, lastAnchor);

  std::uint64_t cursor = firstStart;
  while (true) {
    const std::uint64_t contentEnd = findLineContentEnd(bytes, cursor);
    bool isBlank = true;
    for (std::uint64_t p = cursor; p < contentEnd; ++p) {
      if (!isAsciiSpaceOrTab(bytes.at(static_cast<qsizetype>(p)))) {
        isBlank = false;
        break;
      }
    }
    lines.push_back(FixedLineSpan{cursor, contentEnd, isBlank});

    if (cursor >= lastStart) {
      break;
    }
    std::uint64_t nextLine = contentEnd;
    if (nextLine < total && bytes.at(static_cast<qsizetype>(nextLine)) == '\r') {
      ++nextLine;
    }
    if (nextLine < total && bytes.at(static_cast<qsizetype>(nextLine)) == '\n') {
      ++nextLine;
    } else {
      break;
    }
    cursor = nextLine;
  }
  return lines;
}

LanguageContext effectiveLanguage(const RefactorContext& ctx) {
  LanguageContext lang = ctx.language;
  if (lang.dialect.trimmed().isEmpty() && !ctx.document.language.dialect.trimmed().isEmpty()) {
    lang.dialect = ctx.document.language.dialect;
  }
  if (lang.languageId.trimmed().isEmpty()) {
    lang.languageId = ctx.document.language.languageId;
  }
  return lang;
}

class FortranToggleCommentAction final : public IRefactorAction {
 public:
  explicit FortranToggleCommentAction(std::shared_ptr<const LineCommentAction> freeFormAction)
      : m_freeFormAction(std::move(freeFormAction)) {}

  [[nodiscard]] ActionDescriptor descriptor() const override {
    return m_freeFormAction->descriptor();
  }

  [[nodiscard]] Availability availability(const RefactorContext& ctx) const override {
    return m_freeFormAction->availability(ctx);
  }

  [[nodiscard]] PlanResult plan(const RefactorContext& ctx,
                                const ActionArguments& args,
                                std::stop_token stop = {}) const override {
    const LanguageContext lang = effectiveLanguage(ctx);
    if (!FortranRefactorProvider::isFixedForm(lang, ctx.document.id.filePath)) {
      return m_freeFormAction->plan(ctx, args, stop);
    }

    if (stop.stop_requested()) {
      return std::unexpected(RefactorError{RefactorErrorCode::Cancelled,
                                           QStringLiteral("Fortran comment toggle was cancelled.")});
    }
    if (!std::holds_alternative<NoArgs>(args) && !std::holds_alternative<ToggleCommentArgs>(args)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidArguments,
          QStringLiteral("Toggle line comment expects NoArgs or ToggleCommentArgs.")});
    }

    const Availability avail = LineCommentAction::validateSelectionContext(ctx);
    if (!avail.isAvailable()) {
      const RefactorErrorCode code = (avail.state == AvailabilityState::InvalidSelection)
                                         ? RefactorErrorCode::InvalidSelection
                                         : RefactorErrorCode::Unsupported;
      return std::unexpected(RefactorError{code, avail.reason});
    }

    const QByteArray bytes = ctx.document.materializeUtf8();
    const std::vector<FixedLineSpan> lines = collectLines(bytes, ctx.selection);
    if (lines.empty()) {
      return std::unexpected(RefactorError{RefactorErrorCode::InvalidSelection,
                                           QStringLiteral("No lines covered by selection.")});
    }

    bool anyNonBlank = false;
    bool allNonBlankCommented = true;
    for (const FixedLineSpan& line : lines) {
      if (line.isBlank) continue;
      anyNonBlank = true;
      const char col1 = bytes.at(static_cast<qsizetype>(line.lineStart));
      if (!isFixedFormCommentMarker(col1)) {
        allNonBlankCommented = false;
      }
    }

    std::vector<TextEdit> edits;
    edits.reserve(lines.size());

    if (anyNonBlank && allNonBlankCommented) {
      for (const FixedLineSpan& line : lines) {
        if (stop.stop_requested()) {
          return std::unexpected(RefactorError{
              RefactorErrorCode::Cancelled,
              QStringLiteral("Fortran comment toggle was cancelled.")});
        }
        if (line.isBlank) continue;
        const std::uint64_t lineLen = line.contentEnd - line.lineStart;
        // Replace column 1 marker with a space when columns 2+ exist so columns 2-72 never shift.
        const QByteArray replacement = (lineLen > 1) ? QByteArrayLiteral(" ") : QByteArray();
        edits.push_back(TextEdit{
            .range = ByteRange{ByteOffset{line.lineStart}, ByteOffset{line.lineStart + 1}},
            .replacementUtf8 = replacement,
        });
      }
    } else if (anyNonBlank) {
      for (const FixedLineSpan& line : lines) {
        if (stop.stop_requested()) {
          return std::unexpected(RefactorError{
              RefactorErrorCode::Cancelled,
              QStringLiteral("Fortran comment toggle was cancelled.")});
        }
        if (line.isBlank) continue;
        const std::uint64_t lineLen = line.contentEnd - line.lineStart;
        if (lineLen > 0 && bytes.at(static_cast<qsizetype>(line.lineStart)) == ' ') {
          // Replace leading column-1 space with '!' to keep columns 2-72 strictly unshifted.
          edits.push_back(TextEdit{
              .range = ByteRange{ByteOffset{line.lineStart}, ByteOffset{line.lineStart + 1}},
              .replacementUtf8 = QByteArrayLiteral("!"),
          });
        } else {
          // Column 1 holds a non-space (e.g., statement label digit): insert '!' without data loss.
          edits.push_back(TextEdit{
              .range = ByteRange{ByteOffset{line.lineStart}, ByteOffset{line.lineStart}},
              .replacementUtf8 = QByteArrayLiteral("!"),
          });
        }
      }
    } else {
      for (const FixedLineSpan& line : lines) {
        if (stop.stop_requested()) {
          return std::unexpected(RefactorError{
              RefactorErrorCode::Cancelled,
              QStringLiteral("Fortran comment toggle was cancelled.")});
        }
        edits.push_back(TextEdit{
            .range = ByteRange{ByteOffset{line.lineStart}, ByteOffset{line.lineStart}},
            .replacementUtf8 = QByteArrayLiteral("!"),
        });
      }
    }

    RefactorPlan plan;
    plan.title = QStringLiteral("Toggle Line Comment");
    plan.description = QStringLiteral("Toggle fixed-form column-1 Fortran comments across %1 line(s).")
                           .arg(edits.size());
    plan.requiresPreview = false;
    plan.documents.push_back(DocumentEdit{
        .document = ctx.document.id,
        .expectedRevision = ctx.document.revision,
        .edits = std::move(edits),
    });
    return plan;
  }

 private:
  std::shared_ptr<const LineCommentAction> m_freeFormAction;
};

}  // namespace

FortranRefactorProvider::FortranRefactorProvider() {
  auto freeFormAction = std::make_shared<LineCommentAction>(QByteArrayLiteral("!"));
  m_actions.push_back(std::make_shared<FortranToggleCommentAction>(std::move(freeFormAction)));
}

QString FortranRefactorProvider::languageId() const { return QStringLiteral("fortran"); }

QStringList FortranRefactorProvider::supportedExtensions() const {
  return {
      QStringLiteral(".f90"),
      QStringLiteral(".f95"),
      QStringLiteral(".f03"),
      QStringLiteral(".f08"),
      QStringLiteral(".F90"),
      QStringLiteral(".f"),
      QStringLiteral(".for"),
  };
}

std::span<const std::shared_ptr<const IRefactorAction>> FortranRefactorProvider::actions() const {
  return m_actions;
}

bool FortranRefactorProvider::isFixedForm(const LanguageContext& lang,
                                          QStringView filePath) noexcept {
  const QString dialect = lang.dialect.trimmed().toLower();
  if (dialect == QLatin1String("fixed") || dialect == QLatin1String("fixed-form") ||
      dialect == QLatin1String("f77")) {
    return true;
  }
  if (dialect == QLatin1String("free") || dialect == QLatin1String("free-form")) {
    return false;
  }
  if (!filePath.trimmed().isEmpty()) {
    const QString suffix = QFileInfo(filePath.toString()).suffix().toLower();
    if (suffix == QLatin1String("f") || suffix == QLatin1String("for")) {
      return true;
    }
  }
  return false;
}

}  // namespace gridlock::core::refactor
