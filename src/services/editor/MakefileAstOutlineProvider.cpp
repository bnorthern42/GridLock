/**
 * @file MakefileAstOutlineProvider.cpp
 * @brief `ILanguageAstOutlineProvider` implementation for Makefiles / GNU Make using
 *        `MakefileParser` (outline symbols, sticky scopes, selection ancestors, and fold spans).
 */

#include "LanguageAstOutlineProvider.hpp"
#include "../../core/refactor/makefile/MakefileParser.hpp"

#include <algorithm>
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
using core::refactor::makefile::MakefileDocument;
using core::refactor::makefile::parseMakefile;

class MakefileOutlineProvider final : public ILanguageAstOutlineProvider {
 public:
  std::vector<std::string_view> languageIds() const override {
    return {"makefile", "make"};
  }

  std::vector<AstSymbol> extractSymbols(const PieceTable& /*table*/,
                                        std::string_view utf8Text,
                                        std::string_view /*languageId*/,
                                        std::string_view /*filePath*/) const override {
    const MakefileDocument doc = parseMakefile(utf8Text);
    std::vector<AstSymbol> out;
    out.reserve(doc.variables.size() + doc.rules.size());

    for (const auto& v : doc.variables) {
      if (v.name.empty()) continue;
      const AstSymbolKind kind = v.isDefine ? AstSymbolKind::Function : AstSymbolKind::Namespace;
      out.push_back(AstSymbol{v.name, kind, v.startLine, v.fullSpan.start, v.fullSpan.end});
    }
    for (const auto& r : doc.rules) {
      for (const auto& t : r.targets) {
        if (t.name.empty() || t.isSpecial) continue;
        out.push_back(
            AstSymbol{t.name, AstSymbolKind::Function, r.startLine, r.fullSpan.start, r.fullSpan.end});
      }
    }
    std::sort(out.begin(), out.end(), [](const AstSymbol& a, const AstSymbol& b) {
      return a.start_byte < b.start_byte;
    });
    return out;
  }

  std::vector<StickyScopeRange> extractScopes(const PieceTable& /*table*/,
                                              std::string_view utf8Text,
                                              std::string_view /*languageId*/,
                                              std::string_view /*filePath*/) const override {
    const MakefileDocument doc = parseMakefile(utf8Text);
    std::vector<StickyScopeRange> out;
    for (const auto& v : doc.variables) {
      if (v.isDefine && v.endLine > v.startLine) {
        out.push_back(
            StickyScopeRange{StickyScopeKind::Function, v.startLine, v.endLine, "define " + v.name});
      }
    }
    for (const auto& r : doc.rules) {
      if (r.endLine > r.startLine && !r.targets.empty()) {
        out.push_back(StickyScopeRange{StickyScopeKind::Function, r.startLine, r.endLine,
                                       r.targets.front().name + ":"});
      }
    }
    for (const auto& cb : doc.conditionals) {
      if (cb.endLine > cb.startLine) {
        out.push_back(
            StickyScopeRange{StickyScopeKind::Namespace, cb.startLine, cb.endLine, cb.op});
      }
    }
    return out;
  }

  std::vector<FoldSpan> extractFoldSpans(const PieceTable& /*table*/,
                                         std::string_view utf8Text,
                                         std::string_view /*languageId*/,
                                         std::string_view /*filePath*/) const override {
    const MakefileDocument doc = parseMakefile(utf8Text);
    std::vector<FoldSpan> out;
    for (const auto& v : doc.variables) {
      if (v.isDefine && v.endLine > v.startLine) {
        out.push_back(FoldSpan{v.startLine, v.endLine, 0u, FoldSpanKind::Region, false});
      }
    }
    for (const auto& r : doc.rules) {
      if (r.endLine > r.startLine) {
        out.push_back(FoldSpan{r.startLine, r.endLine, 0u, FoldSpanKind::Function, false});
      }
    }
    for (const auto& cb : doc.conditionals) {
      if (cb.endLine > cb.startLine) {
        out.push_back(FoldSpan{cb.startLine, cb.endLine, 0u, FoldSpanKind::Preprocessor, false});
      }
    }
    std::sort(out.begin(), out.end(), [](const FoldSpan& a, const FoldSpan& b) {
      if (a.start_line != b.start_line) return a.start_line < b.start_line;
      return a.end_line > b.end_line;
    });
    return out;
  }
};

}  // namespace

std::shared_ptr<const ILanguageAstOutlineProvider> makeMakefileAstOutlineProvider() {
  return std::make_shared<MakefileOutlineProvider>();
}

}  // namespace gridlock::services::editor
