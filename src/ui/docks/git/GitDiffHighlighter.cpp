/**
 * @file GitDiffHighlighter.cpp
 * @brief Implementation of the shared ThemeManager-backed Git diff and conflict highlighter.
 */

#include "GitDiffHighlighter.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <QColor>
#include <QTextDocument>

namespace gridlock::ui {

namespace {

constexpr int kStateNormal = 0;
constexpr int kStateInOurs = 1;
constexpr int kStateInBase = 2;
constexpr int kStateInTheirs = 3;

QColor alphaTint(const QString& hex, int alpha) {
  QColor c(hex);
  c.setAlpha(alpha);
  return c;
}

}  // namespace

GitDiffHighlighter::GitDiffHighlighter(QTextDocument* parent) : QSyntaxHighlighter(parent) {
  rebuildFormats();
  auto& tm = core::ThemeManager::instance();
  connect(&tm, &core::ThemeManager::themeChanged, this, [this](const QString&) { reloadStyle(); });
  connect(&tm, &core::ThemeManager::themeModeChanged, this, [this](bool) { reloadStyle(); });
}

void GitDiffHighlighter::reloadStyle() {
  rebuildFormats();
  rehighlight();
}

void GitDiffHighlighter::rebuildFormats() {
  const auto pal = core::ThemeManager::activePalette();
  const bool dark = pal.isDark;

  m_metaFmt = QTextCharFormat();
  m_metaFmt.setForeground(QColor(pal.mutedTextHex));
  m_metaFmt.setBackground(QColor(pal.surfaceHex));
  m_metaFmt.setFontWeight(QFont::DemiBold);

  m_fileHdrFmt = QTextCharFormat();
  m_fileHdrFmt.setForeground(QColor(pal.accentHex));
  m_fileHdrFmt.setBackground(QColor(pal.surfaceHex));
  m_fileHdrFmt.setFontWeight(QFont::Bold);

  m_hunkFmt = QTextCharFormat();
  m_hunkFmt.setForeground(QColor(pal.infoHex));
  m_hunkFmt.setBackground(alphaTint(pal.infoHex, dark ? 44 : 28));
  m_hunkFmt.setFontWeight(QFont::Bold);

  m_addedFmt = QTextCharFormat();
  m_addedFmt.setForeground(QColor(pal.successHex));
  m_addedFmt.setBackground(alphaTint(pal.successHex, dark ? 42 : 28));

  m_removedFmt = QTextCharFormat();
  m_removedFmt.setForeground(QColor(pal.errorHex));
  m_removedFmt.setBackground(alphaTint(pal.errorHex, dark ? 46 : 28));

  m_oursMarkerFmt = QTextCharFormat();
  m_oursMarkerFmt.setForeground(QColor(pal.contrastTextFor(pal.successHex)));
  m_oursMarkerFmt.setBackground(QColor(pal.successHex));
  m_oursMarkerFmt.setFontWeight(QFont::Bold);

  m_baseMarkerFmt = QTextCharFormat();
  m_baseMarkerFmt.setForeground(QColor(pal.textHex));
  m_baseMarkerFmt.setBackground(QColor(pal.surfaceHex));
  m_baseMarkerFmt.setFontWeight(QFont::Bold);

  m_sepMarkerFmt = QTextCharFormat();
  m_sepMarkerFmt.setForeground(QColor(pal.contrastTextFor(pal.warningHex)));
  m_sepMarkerFmt.setBackground(QColor(pal.warningHex));
  m_sepMarkerFmt.setFontWeight(QFont::Bold);

  m_theirsMarkerFmt = QTextCharFormat();
  m_theirsMarkerFmt.setForeground(QColor(pal.contrastTextFor(pal.infoHex)));
  m_theirsMarkerFmt.setBackground(QColor(pal.infoHex));
  m_theirsMarkerFmt.setFontWeight(QFont::Bold);

  m_oursBodyFmt = QTextCharFormat();
  m_oursBodyFmt.setBackground(alphaTint(pal.successHex, dark ? 34 : 22));

  m_baseBodyFmt = QTextCharFormat();
  m_baseBodyFmt.setBackground(alphaTint(pal.mutedTextHex, dark ? 30 : 20));

  m_theirsBodyFmt = QTextCharFormat();
  m_theirsBodyFmt.setBackground(alphaTint(pal.infoHex, dark ? 34 : 22));
}

GitDiffLineKind GitDiffHighlighter::classifyLine(const QString& text,
                                                 int prevBlockState,
                                                 int* nextBlockState) {
  const int prev = prevBlockState < 0 ? kStateNormal : prevBlockState;
  auto setState = [&](int st) {
    if (nextBlockState) *nextBlockState = st;
  };

  if (text.startsWith(QStringLiteral("<<<<<<<"))) {
    setState(kStateInOurs);
    return GitDiffLineKind::ConflictOursMarker;
  }
  if (text.startsWith(QStringLiteral("|||||||")) && prev == kStateInOurs) {
    setState(kStateInBase);
    return GitDiffLineKind::ConflictBaseMarker;
  }
  if ((text == QStringLiteral("=======") ||
       (text.startsWith(QStringLiteral("=======")) && text.trimmed() == QStringLiteral("======="))) &&
      (prev == kStateInOurs || prev == kStateInBase)) {
    setState(kStateInTheirs);
    return GitDiffLineKind::ConflictSepMarker;
  }
  if (text.startsWith(QStringLiteral(">>>>>>>")) && prev == kStateInTheirs) {
    setState(kStateNormal);
    return GitDiffLineKind::ConflictTheirsMarker;
  }

  if (prev == kStateInOurs) {
    setState(kStateInOurs);
    return GitDiffLineKind::ConflictOursBody;
  }
  if (prev == kStateInBase) {
    setState(kStateInBase);
    return GitDiffLineKind::ConflictBaseBody;
  }
  if (prev == kStateInTheirs) {
    setState(kStateInTheirs);
    return GitDiffLineKind::ConflictTheirsBody;
  }

  setState(kStateNormal);
  if (text.startsWith(QStringLiteral("diff --git ")) ||
      text.startsWith(QStringLiteral("index ")) ||
      text.startsWith(QStringLiteral("old mode ")) ||
      text.startsWith(QStringLiteral("new mode ")) ||
      text.startsWith(QStringLiteral("new file mode ")) ||
      text.startsWith(QStringLiteral("deleted file mode ")) ||
      text.startsWith(QStringLiteral("rename from ")) ||
      text.startsWith(QStringLiteral("rename to ")) ||
      text.startsWith(QStringLiteral("Binary files "))) {
    return GitDiffLineKind::MetaHeader;
  }
  if (text.startsWith(QStringLiteral("+++ ")) || text.startsWith(QStringLiteral("--- "))) {
    return GitDiffLineKind::FileHeader;
  }
  if (text.startsWith(QStringLiteral("@@ "))) {
    return GitDiffLineKind::HunkHeader;
  }
  if (text.startsWith(QLatin1Char('+'))) {
    return GitDiffLineKind::Added;
  }
  if (text.startsWith(QLatin1Char('-'))) {
    return GitDiffLineKind::Removed;
  }
  return GitDiffLineKind::Context;
}

QTextCharFormat GitDiffHighlighter::formatForKind(GitDiffLineKind kind) const {
  switch (kind) {
    case GitDiffLineKind::MetaHeader:
      return m_metaFmt;
    case GitDiffLineKind::FileHeader:
      return m_fileHdrFmt;
    case GitDiffLineKind::HunkHeader:
      return m_hunkFmt;
    case GitDiffLineKind::Added:
      return m_addedFmt;
    case GitDiffLineKind::Removed:
      return m_removedFmt;
    case GitDiffLineKind::ConflictOursMarker:
      return m_oursMarkerFmt;
    case GitDiffLineKind::ConflictBaseMarker:
      return m_baseMarkerFmt;
    case GitDiffLineKind::ConflictSepMarker:
      return m_sepMarkerFmt;
    case GitDiffLineKind::ConflictTheirsMarker:
      return m_theirsMarkerFmt;
    case GitDiffLineKind::ConflictOursBody:
      return m_oursBodyFmt;
    case GitDiffLineKind::ConflictBaseBody:
      return m_baseBodyFmt;
    case GitDiffLineKind::ConflictTheirsBody:
      return m_theirsBodyFmt;
    case GitDiffLineKind::Context:
    default:
      return QTextCharFormat();
  }
}

void GitDiffHighlighter::highlightBlock(const QString& text) {
  int nextState = kStateNormal;
  const GitDiffLineKind kind = classifyLine(text, previousBlockState(), &nextState);
  setCurrentBlockState(nextState);
  if (kind == GitDiffLineKind::Context || text.isEmpty()) return;
  setFormat(0, static_cast<int>(text.size()), formatForKind(kind));
}

}  // namespace gridlock::ui
