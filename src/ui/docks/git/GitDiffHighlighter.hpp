/**
 * @file GitDiffHighlighter.hpp
 * @brief Shared ThemeManager-driven QSyntaxHighlighter for unified diffs and merge conflict markers.
 */

#pragma once

#include <QSyntaxHighlighter>
#include <QTextCharFormat>
#include <cstdint>

class QTextDocument;

namespace gridlock::ui {

/** @brief Semantic line classification used by GitDiffHighlighter and unit tests. */
enum class GitDiffLineKind : uint8_t {
  Context,
  MetaHeader,
  FileHeader,
  HunkHeader,
  Added,
  Removed,
  ConflictOursMarker,
  ConflictBaseMarker,
  ConflictSepMarker,
  ConflictTheirsMarker,
  ConflictOursBody,
  ConflictBaseBody,
  ConflictTheirsBody,
};

/**
 * @class GitDiffHighlighter
 * @brief Unified syntax highlighter for diff headers, hunks, added/removed lines, and merge
 *        conflict regions across all Git diff and preview widgets.
 */
class GitDiffHighlighter final : public QSyntaxHighlighter {
  Q_OBJECT

 public:
  explicit GitDiffHighlighter(QTextDocument* parent = nullptr);
  ~GitDiffHighlighter() override = default;

  /** @brief Rebuilds cached QTextCharFormats from ThemeManager::activePalette() and rehighlights. */
  void reloadStyle();

  /** @brief Classifies a single line given the previous block's conflict state (0..3). */
  [[nodiscard]] static GitDiffLineKind classifyLine(const QString& text,
                                                    int prevBlockState = 0,
                                                    int* nextBlockState = nullptr);

  /** @brief Returns the active QTextCharFormat for @p kind under the current theme palette. */
  [[nodiscard]] QTextCharFormat formatForKind(GitDiffLineKind kind) const;

 protected:
  void highlightBlock(const QString& text) override;

 private:
  void rebuildFormats();

  QTextCharFormat m_metaFmt;
  QTextCharFormat m_fileHdrFmt;
  QTextCharFormat m_hunkFmt;
  QTextCharFormat m_addedFmt;
  QTextCharFormat m_removedFmt;
  QTextCharFormat m_oursMarkerFmt;
  QTextCharFormat m_baseMarkerFmt;
  QTextCharFormat m_sepMarkerFmt;
  QTextCharFormat m_theirsMarkerFmt;
  QTextCharFormat m_oursBodyFmt;
  QTextCharFormat m_baseBodyFmt;
  QTextCharFormat m_theirsBodyFmt;
};

}  // namespace gridlock::ui
