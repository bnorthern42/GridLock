/**
 * @file OrgAstOutlineProvider.cpp
 * @brief `ILanguageAstOutlineProvider` implementation for Org-mode (`.org`, `.org_archive`)
 *        backed by `core::org::parseOrgDocument` (outline symbols, sticky scopes, fold spans).
 */

#include "LanguageAstOutlineProvider.hpp"
#include "core/org/OrgDocumentParser.hpp"

#include <memory>

namespace gridlock::services::editor {

namespace {

using core::editor::AstSymbol;
using core::editor::AstSymbolKind;
using core::editor::FoldSpan;
using core::editor::FoldSpanKind;
using core::editor::PieceTable;
using core::editor::StickyScopeKind;
using core::editor::StickyScopeRange;
using core::org::OrgDocument;
using core::org::OrgFoldKind;
using core::org::parseOrgDocument;

AstSymbolKind symbolKindForHeadingLevel(size_t level) noexcept {
  if (level <= 1) return AstSymbolKind::Namespace;
  if (level == 2) return AstSymbolKind::Class;
  return AstSymbolKind::Function;
}

class OrgOutlineProvider final : public ILanguageAstOutlineProvider {
 public:
  std::vector<std::string_view> languageIds() const override {
    return {"org", "org_archive"};
  }

  std::vector<AstSymbol> extractSymbols(const PieceTable& /*table*/,
                                        std::string_view utf8Text,
                                        std::string_view /*languageId*/,
                                        std::string_view /*filePath*/) const override {
    const OrgDocument doc = parseOrgDocument(utf8Text);
    std::vector<AstSymbol> out;
    out.reserve(doc.headings.size());
    for (const auto& h : doc.headings) {
      out.push_back(AstSymbol{h.formattedOutlineLabel(),
                              symbolKindForHeadingLevel(h.level),
                              h.startLine,
                              h.startByte,
                              h.endByte});
    }
    return out;
  }

  std::vector<StickyScopeRange> extractScopes(const PieceTable& /*table*/,
                                              std::string_view utf8Text,
                                              std::string_view /*languageId*/,
                                              std::string_view /*filePath*/) const override {
    const OrgDocument doc = parseOrgDocument(utf8Text);
    std::vector<StickyScopeRange> out;
    out.reserve(doc.headings.size());
    for (const auto& h : doc.headings) {
      if (h.endLine > h.startLine) {
        const StickyScopeKind kind =
            (h.level <= 1) ? StickyScopeKind::Namespace
                           : ((h.level == 2) ? StickyScopeKind::Class : StickyScopeKind::Function);
        out.push_back(StickyScopeRange{kind, h.startLine, h.endLine, h.formattedOutlineLabel()});
      }
    }
    return out;
  }

  std::vector<FoldSpan> extractFoldSpans(const PieceTable& /*table*/,
                                         std::string_view utf8Text,
                                         std::string_view /*languageId*/,
                                         std::string_view /*filePath*/) const override {
    const OrgDocument doc = parseOrgDocument(utf8Text);
    std::vector<FoldSpan> out;
    out.reserve(doc.foldRanges.size());
    for (const auto& fr : doc.foldRanges) {
      if (fr.endLine <= fr.startLine) continue;
      FoldSpanKind kind = FoldSpanKind::Region;
      if (fr.kind == OrgFoldKind::Drawer) kind = FoldSpanKind::Comment;
      out.push_back(FoldSpan{fr.startLine, fr.endLine, fr.depth, kind, false});
    }
    return out;
  }
};

}  // namespace

std::shared_ptr<const ILanguageAstOutlineProvider> makeOrgAstOutlineProvider() {
  return std::make_shared<OrgOutlineProvider>();
}

}  // namespace gridlock::services::editor
