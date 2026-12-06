#include "InlineRankLensService.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <map>
#include <set>

namespace gridlock::services::editor {

namespace {

bool isKeyword(std::string_view word) {
  static constexpr std::array<std::string_view, 44> kKeywords = {
      "auto", "bool", "break", "case", "char", "class", "const", "constexpr", "continue",
      "default", "do", "double", "else", "end", "enum", "extern", "false", "float", "for",
      "if", "inline", "int", "integer", "long", "namespace", "nullptr", "private", "program",
      "protected", "public", "real", "return", "short", "signed", "size_t", "static", "std",
      "struct", "subroutine", "switch", "template", "true", "unsigned", "void",
  };
  return std::binary_search(kKeywords.begin(), kKeywords.end(), word);
}

}  // namespace

std::vector<std::string> InlineRankLensService::extractLocalIdentifiers(
    std::string_view line_text,
    size_t max_vars) {
  std::vector<std::string> out;
  if (line_text.empty() || max_vars == 0) return out;

  // Strip trailing line comment before scanning identifiers.
  if (const size_t cpos = line_text.find("//"); cpos != std::string_view::npos) {
    line_text = line_text.substr(0, cpos);
  }

  std::set<std::string> seen;
  const size_t n = line_text.size();
  size_t i = 0;
  while (i < n && out.size() < max_vars) {
    const unsigned char c = static_cast<unsigned char>(line_text[i]);
    if (c == '"' || c == '\'') {
      const char q = line_text[i++];
      while (i < n) {
        if (line_text[i] == '\\' && i + 1 < n) { i += 2; continue; }
        if (line_text[i++] == q) break;
      }
      continue;
    }
    if (std::isalpha(c) || c == '_') {
      const size_t start = i++;
      while (i < n && (std::isalnum(static_cast<unsigned char>(line_text[i])) || line_text[i] == '_')) {
        ++i;
      }
      const std::string_view word = line_text.substr(start, i - start);
      if (word.size() >= 1 && !isKeyword(word)) {
        // Skip direct function call names (`foo(...)`).
        size_t lk = i;
        while (lk < n && (line_text[lk] == ' ' || line_text[lk] == '\t')) ++lk;
        if (lk < n && line_text[lk] == '(') continue;
        std::string s(word);
        if (seen.insert(s).second) out.push_back(std::move(s));
      }
      continue;
    }
    ++i;
  }
  return out;
}

std::string InlineRankLensService::formatMultiRankSummary(
    const std::vector<RankVarSample>& samples) {
  if (samples.empty()) return {};

  // Preserve first-seen variable order while mapping rank -> (var -> value).
  std::vector<std::string> varOrder;
  std::set<std::string> varSeen;
  std::map<int, std::map<std::string, std::string>> byRank;
  for (const auto& s : samples) {
    if (s.var_name.empty() || s.value.empty()) continue;
    if (varSeen.insert(s.var_name).second) varOrder.push_back(s.var_name);
    byRank[s.rank][s.var_name] = s.value;
  }
  if (byRank.empty() || varOrder.empty()) return {};

  auto formatRankVars = [&](const std::map<std::string, std::string>& vars) -> std::string {
    std::string seg;
    for (const auto& name : varOrder) {
      const auto it = vars.find(name);
      if (it == vars.end()) continue;
      if (!seg.empty()) seg += ", ";
      seg += name + "=" + it->second;
    }
    return seg;
  };

  // Check if all sampled ranks share the exact same formatted variable summary.
  bool allIdentical = (byRank.size() >= 2);
  const std::string firstSummary = formatRankVars(byRank.begin()->second);
  for (const auto& [rank, vars] : byRank) {
    (void)rank;
    if (formatRankVars(vars) != firstSummary) {
      allIdentical = false;
      break;
    }
  }

  if (allIdentical) {
    return "// all: " + firstSummary;
  }

  std::string out = "// ";
  bool first = true;
  for (const auto& [rank, vars] : byRank) {
    const std::string seg = formatRankVars(vars);
    if (seg.empty()) continue;
    if (!first) out += " | ";
    out += "r" + std::to_string(rank) + ": " + seg;
    first = false;
  }
  return first ? std::string() : out;
}

void InlineRankLensService::applyLensesForStop(core::editor::BufferEngine& buffer,
                                               size_t zero_based_line,
                                               const std::vector<RankVarSample>& samples,
                                               std::string_view hl_color) const {
  clearLenses(buffer);
  if (!m_enabled || samples.empty()) return;
  const std::string summary = formatMultiRankSummary(samples);
  if (summary.empty()) return;
  (void)buffer.set_virtual_text(zero_based_line, summary, std::string(hl_color), kRankLensAnchorTag);
}

void InlineRankLensService::clearLenses(core::editor::BufferEngine& buffer) {
  buffer.clear_virtual_text(kRankLensAnchorTag);
}

}  // namespace gridlock::services::editor
