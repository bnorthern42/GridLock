/**
 * @file OrgDocumentParser.hpp
 * @brief Linear-time, pure-core Org-mode document parser extracting document-local TODO
 *        keywords, hierarchical heading outlines, and heading/drawer/block fold ranges.
 *
 * Security invariant: purely static text analysis -- never executes `#+begin_src` blocks,
 * `#+TBLFM:` formulas, `shell:` links, or `elisp:` links.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::core::org {

/// @brief Document-local or default TODO workflow keyword lists.
struct OrgTodoKeywords {
  std::vector<std::string> active;
  std::vector<std::string> done;

  [[nodiscard]] bool isEmpty() const noexcept { return active.empty() && done.empty(); }
  [[nodiscard]] bool isActive(std::string_view word) const noexcept;
  [[nodiscard]] bool isDone(std::string_view word) const noexcept;
};

/// @brief Single parsed Org heading node with parent hierarchy and line/byte extents.
struct OrgHeading {
  size_t level = 1;       ///< Number of leading `*` characters (1-based).
  size_t startLine = 0;   ///< 0-based heading line.
  size_t endLine = 0;     ///< 0-based inclusive end line of heading subtree.
  size_t startByte = 0;   ///< UTF-8 byte offset of start of heading line.
  size_t endByte = 0;     ///< UTF-8 byte offset of end of heading subtree.
  int parentIndex = -1;   ///< Index into `OrgDocument::headings`, or `-1` for top-level.
  std::string todoKeyword;
  bool isDone = false;
  char priority = '\0';   ///< Priority letter (`A`..`Z`) from `[#A]`, or `'\0'`.
  std::string title;      ///< Clean display title without stars, TODO, priority, or trailing tags.
  std::vector<std::string> tags;

  /// @brief Formats a readable outline label (e.g. `"[TODO] [#A] Build Pipeline"`).
  [[nodiscard]] std::string formattedOutlineLabel() const;

  /// @brief Formats trailing tags for outline detail (e.g. `":hpc:mpi:"`, or empty).
  [[nodiscard]] std::string formattedTags() const;
};

/// @brief Semantic kind of foldable Org-mode region.
enum class OrgFoldKind : uint8_t {
  Heading = 0,
  Drawer = 1,
  Block = 2,
};

/// @brief Foldable 0-based inclusive line span within an Org document.
struct OrgFoldRange {
  size_t startLine = 0;
  size_t endLine = 0;
  size_t depth = 0;
  OrgFoldKind kind = OrgFoldKind::Heading;
  std::string label;
};

/// @brief Parsed Org-mode document AST summary (headings, TODO keywords, fold ranges).
struct OrgDocument {
  OrgTodoKeywords todoKeywords;
  std::vector<OrgHeading> headings;
  std::vector<OrgFoldRange> foldRanges;
};

/// @brief Returns the standard Org-mode defaults (`active = {"TODO"}`, `done = {"DONE"}`).
[[nodiscard]] OrgTodoKeywords defaultOrgTodoKeywords();

/// @brief Parses a `#+TODO:`, `#+SEQ_TODO:`, or `#+TYP_TODO:` directive line into @p out.
///        Returns true when the line is a valid TODO keyword directive.
bool parseOrgTodoKeywordLine(std::string_view line, OrgTodoKeywords& out);

/// @brief Parses a `#+begin_<type> [rest...]` directive (case-insensitive).
///        Populates lowercase @p outBlockType (e.g. `"src"`, `"quote"`, `"example"`, `"comment"`, `"verse"`).
bool parseOrgBlockBegin(std::string_view line,
                        std::string* outBlockType,
                        std::string_view* outArgs = nullptr);

/// @brief Parses a `#+end_<type>` directive (case-insensitive).
bool parseOrgBlockEnd(std::string_view line, std::string* outBlockType);

/// @brief Returns true if @p line is a standalone drawer opener `:NAME:` (not `:END:`).
bool parseOrgDrawerBegin(std::string_view line, std::string* outDrawerName = nullptr);

/// @brief Returns true if @p line is a standalone drawer closer `:END:` (case-insensitive).
bool isOrgDrawerEnd(std::string_view line) noexcept;

/// @brief Parses @p utf8Text in linear `O(N)` time into headings, TODO keywords, and fold ranges.
[[nodiscard]] OrgDocument parseOrgDocument(std::string_view utf8Text);

}  // namespace gridlock::core::org
