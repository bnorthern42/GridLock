/**
 * @file SourceCodeViewExCommands.cpp
 * @brief Vim `:ex` command parser and atomic `PieceTable` substitution executor for `SourceCodeView`.
 */

#include "SourceCodeView.hpp"

#include "../../../core/editor/VimMotionEngine.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../widgets/editor/VimExCommandBar.hpp"
#include "../../widgets/explorer/InlineFindBar.hpp"

#include <QMenu>
#include <QRegularExpression>

#include <algorithm>

namespace gridlock::ui {

namespace {

struct ParsedSubst {
  int startLineOneBased = 1;
  int endLineOneBased = 1;
  QString pattern;
  QString replacement;
  bool global = false;
  bool ignoreCase = false;
  bool valid = false;
};

[[nodiscard]] bool splitDelimited(const QString& src, int startPos, QChar delim,
                                  QString* outField, int* outNextPos) {
  QString acc;
  int i = startPos;
  while (i < src.size()) {
    if (src[i] == QLatin1Char('\\') && i + 1 < src.size() && src[i + 1] == delim) {
      acc += delim;
      i += 2;
      continue;
    }
    if (src[i] == delim) {
      *outField = acc;
      *outNextPos = i + 1;
      return true;
    }
    acc += src[i++];
  }
  *outField = acc;
  *outNextPos = i;
  return false;
}

[[nodiscard]] QString expandReplacementCaptures(const QString& templ,
                                                const QRegularExpressionMatch& m) {
  QString out;
  for (int i = 0; i < templ.size(); ++i) {
    if (templ[i] == QLatin1Char('\\') && i + 1 < templ.size()) {
      const QChar nxt = templ[i + 1];
      if (nxt == QLatin1Char('n')) { out += QLatin1Char('\n'); ++i; continue; }
      if (nxt == QLatin1Char('t')) { out += QLatin1Char('\t'); ++i; continue; }
      if (nxt == QLatin1Char('\\')) { out += QLatin1Char('\\'); ++i; continue; }
      if (nxt >= QLatin1Char('0') && nxt <= QLatin1Char('9')) {
        out += m.captured(nxt.unicode() - '0');
        ++i;
        continue;
      }
    }
    if (templ[i] == QLatin1Char('&')) {
      out += m.captured(0);
      continue;
    }
    out += templ[i];
  }
  return out;
}

[[nodiscard]] ParsedSubst parseSubstituteCommand(const QString& cmd,
                                                 int curLineOneBased,
                                                 int totalRealLines) {
  QString rest = cmd.trimmed();
  int startLn = curLineOneBased;
  int endLn = curLineOneBased;

  if (rest.startsWith(QLatin1Char('%'))) {
    startLn = 1;
    endLn = std::max(1, totalRealLines);
    rest = rest.mid(1).trimmed();
  } else if (rest.startsWith(QStringLiteral("'<,'>"))) {
    startLn = 1;
    endLn = std::max(1, totalRealLines);
    rest = rest.mid(5).trimmed();
  } else {
    static const QRegularExpression kRangeRe(QStringLiteral(R"(^(\d+)\s*,\s*(\d+|\$)\s*(.*)$)"));
    const auto rm = kRangeRe.match(rest);
    if (rm.hasMatch()) {
      startLn = std::max(1, rm.captured(1).toInt());
      endLn = (rm.captured(2) == QStringLiteral("$"))
                  ? std::max(1, totalRealLines)
                  : std::max(startLn, rm.captured(2).toInt());
      rest = rm.captured(3);
    }
  }

  if (rest.startsWith(QStringLiteral("substitute")) && rest.size() > 10 &&
      !rest[10].isLetterOrNumber()) {
    rest = rest.mid(10);
  } else if (rest.startsWith(QLatin1Char('s')) && rest.size() > 1 &&
             !rest[1].isLetterOrNumber()) {
    rest = rest.mid(1);
  } else {
    return {};
  }

  const QChar delim = rest[0];
  QString pat;
  QString rep;
  int posAfterPat = 0;
  if (!splitDelimited(rest, 1, delim, &pat, &posAfterPat) || pat.isEmpty()) return {};
  int posAfterRep = 0;
  const bool hadClosingDelim = splitDelimited(rest, posAfterPat, delim, &rep, &posAfterRep);
  const QString flags = hadClosingDelim ? rest.mid(posAfterRep).trimmed() : QString();

  ParsedSubst res;
  res.startLineOneBased = std::clamp(startLn, 1, std::max(1, totalRealLines));
  res.endLineOneBased = std::clamp(endLn, res.startLineOneBased, std::max(1, totalRealLines));
  res.pattern = pat;
  res.replacement = rep;
  res.global = flags.contains(QLatin1Char('g'));
  res.ignoreCase = flags.contains(QLatin1Char('i'));
  res.valid = true;
  return res;
}

}  // namespace

void SourceCodeView::openExCommandBar(const QString& initialText) {
  if (m_exCommandBar) m_exCommandBar->openAndFocus(initialText);
}

void SourceCodeView::closeExCommandBar() {
  if (m_exCommandBar) m_exCommandBar->closeBar();
}

bool SourceCodeView::executeExCommand(const QString& rawCmd) {
  QString cmd = rawCmd.trimmed();
  while (cmd.startsWith(QLatin1Char(':'))) cmd = cmd.mid(1).trimmed();
  if (cmd.isEmpty()) return false;

  const auto& pt = m_engine.piece_table();
  int realLines = static_cast<int>(std::max<size_t>(1, pt.line_count()));
  if (realLines >= 2 && pt.byte_length() > 0 && pt.byte_at(pt.byte_length() - 1) == '\n' &&
      pt.line_range(static_cast<size_t>(realLines - 1)).start_byte == pt.byte_length()) {
    --realLines;
  }

  // 1. Line jump (`:<N>` or `:$`)
  if (cmd == QStringLiteral("$")) {
    goToLine(realLines);
    return true;
  }
  bool isLineNumber = false;
  const int targetLine = cmd.toInt(&isLineNumber);
  if (isLineNumber && targetLine >= 0) {
    goToLine(std::clamp(targetLine, 1, realLines));
    if (isVimModeEnabled()) {
      m_engine.set_cursor(core::editor::VimMotionEngine::clamp_normal_cursor_on_line(
          m_engine.piece_table(), m_engine.selections().primary().active_byte));
    }
    return true;
  }

  // 2. `:noh` / `:nohlsearch`
  if (cmd == QStringLiteral("noh") || cmd == QStringLiteral("nohl") ||
      cmd == QStringLiteral("nohlsearch")) {
    closeFindBar();
    highlightCurrentLine();
    return true;
  }

  // 3. `:set vim` / `:set novim` / `:set vim!`
  if (cmd.startsWith(QStringLiteral("set "))) {
    const QString arg = cmd.mid(4).trimmed();
    if (arg == QStringLiteral("vim") || arg == QStringLiteral("novim") ||
        arg == QStringLiteral("vim!")) {
      const bool next = (arg == QStringLiteral("vim!")) ? !isVimModeEnabled()
                                                        : (arg == QStringLiteral("vim"));
      core::ConfigManager::instance().setVimModeEnabled(next);
      setVimModeEnabled(next);
      return true;
    }
    return false;
  }

  // 4. `:w`, `:q`, `:q!`, `:wq`, `:x`
  if (cmd == QStringLiteral("w") || cmd == QStringLiteral("write") ||
      cmd.startsWith(QStringLiteral("w ")) || cmd.startsWith(QStringLiteral("write "))) {
    if (m_readOnly) return false;
    const int sp = static_cast<int>(cmd.indexOf(QLatin1Char(' ')));
    const QString outPath = (sp > 0) ? cmd.mid(sp + 1).trimmed() : QString();
    return saveToFile(outPath);
  }
  if (cmd == QStringLiteral("q") || cmd == QStringLiteral("quit")) {
    if (isModified()) return false;
    emit closeViewRequested(false);
    if (!parentWidget()) close();
    return true;
  }
  if (cmd == QStringLiteral("q!") || cmd == QStringLiteral("quit!")) {
    emit closeViewRequested(true);
    if (!parentWidget()) close();
    return true;
  }
  if (cmd == QStringLiteral("wq") || cmd == QStringLiteral("x") || cmd == QStringLiteral("wq!")) {
    if (!m_readOnly && (!m_currentFilePath.isEmpty() || isModified())) {
      if (!m_currentFilePath.isEmpty() && !saveToFile()) return false;
    }
    emit closeViewRequested(cmd == QStringLiteral("wq!"));
    if (!parentWidget()) close();
    return true;
  }

  // 5. Substitute (`:s/pat/rep/[gi]`, `:%s/pat/rep/[gi]`, `:<a,b>s/pat/rep/[gi]`)
  if (!m_readOnly) {
    const ParsedSubst sub = parseSubstituteCommand(cmd, getCurrentLineNumber(), realLines);
    if (sub.valid) {
      QRegularExpression::PatternOptions opts = QRegularExpression::NoPatternOption;
      if (sub.ignoreCase) opts |= QRegularExpression::CaseInsensitiveOption;
      QRegularExpression re(sub.pattern, opts);
      if (!re.isValid()) {
        re = QRegularExpression(QRegularExpression::escape(sub.pattern), opts);
      }

      m_engine.begin_undo_group();
      bool changedAny = false;
      for (int ln1 = sub.endLineOneBased; ln1 >= sub.startLineOneBased; --ln1) {
        const size_t ln0 = static_cast<size_t>(ln1 - 1);
        const auto lr = m_engine.line_range(ln0);
        const std::string lineUtf8 = m_engine.slice(lr.start_byte, lr.content_end_byte - lr.start_byte);
        const QString qline = QString::fromUtf8(lineUtf8.data(), static_cast<qsizetype>(lineUtf8.size()));

        auto it = re.globalMatch(qline);
        if (!it.hasNext()) continue;

        QString rebuilt;
        qsizetype lastEnd = 0;
        bool replacedLine = false;
        while (it.hasNext()) {
          const QRegularExpressionMatch m = it.next();
          if (m.capturedStart() < lastEnd) continue;
          rebuilt += qline.mid(lastEnd, m.capturedStart() - lastEnd);
          rebuilt += expandReplacementCaptures(sub.replacement, m);
          lastEnd = m.capturedEnd();
          replacedLine = true;
          if (!sub.global) break;
        }
        if (replacedLine) {
          rebuilt += qline.mid(lastEnd);
          const QByteArray newUtf8 = rebuilt.toUtf8();
          m_engine.replace_range(lr.start_byte, lr.content_end_byte - lr.start_byte,
                                 std::string_view(newUtf8.constData(), static_cast<size_t>(newUtf8.size())));
          changedAny = true;
        }
      }
      m_engine.end_undo_group();
      m_engine.seal_undo_coalescing();
      if (isVimModeEnabled()) {
        m_engine.set_cursor(core::editor::VimMotionEngine::clamp_normal_cursor_on_line(
            m_engine.piece_table(), m_engine.selections().primary().active_byte));
      }
      if (m_editorViewport && m_editorViewport->viewport()) m_editorViewport->viewport()->update();
      return changedAny || true;
    }
  }

  return false;
}

void SourceCodeView::openExecutionControlForLine(int lineOneBased) {
  if (lineOneBased <= 0) return;
  if (!hasBreakpoint(lineOneBased)) toggleBreakpoint(lineOneBased);
  emit openExecutionControlRequested(m_currentFilePath, lineOneBased);
}

QMenu* SourceCodeView::createBreakpointContextMenuAtLine(int lineOneBased, QWidget* menuParent) {
  auto* gMenu = new QMenu(menuParent ? menuParent : this);
  if (lineOneBased <= 0) return gMenu;
  if (hasBreakpoint(lineOneBased)) {
    const bool en = isBreakpointEnabledForLine(lineOneBased);
    gMenu->addAction(en ? QStringLiteral("Disable Breakpoint") : QStringLiteral("Enable Breakpoint"),
                     this, [this, lineOneBased, en]() { setBreakpointEnabled(lineOneBased, !en); });
  }
  gMenu->addAction(tr("Insert Temporary Breakpoint (tbreak)"),
                   this, [this, lineOneBased]() { setTemporaryBreakpoint(lineOneBased, -1); });
  if (hasBreakpoint(lineOneBased)) {
    gMenu->addAction(tr("Remove Breakpoint"), this, [this, lineOneBased]() { toggleBreakpoint(lineOneBased); });
  }
  gMenu->addSeparator();
  gMenu->addAction(tr("Execution Control Center..."), this,
                   [this, lineOneBased]() { openExecutionControlForLine(lineOneBased); });
  if (m_breakpointPluginMenuHook) {
    m_breakpointPluginMenuHook(gMenu, m_currentFilePath, lineOneBased,
                               hasBreakpoint(lineOneBased) ? lineOneBased : -1);
  }
  return gMenu;
}

void SourceCodeView::handleBreakpointPopoverResult(int lineOneBased, bool wasPreviouslySet,
                                                   bool accepted, bool enabledChecked,
                                                   const QString& condition,
                                                   const QString& suspendScope) {
  handleBreakpointPopoverResult(lineOneBased, wasPreviouslySet, accepted, enabledChecked,
                                condition, suspendScope, !enabledChecked);
}

void SourceCodeView::handleBreakpointPopoverResult(int lineOneBased, bool wasPreviouslySet,
                                                   bool accepted, bool enabledChecked,
                                                   const QString& condition,
                                                   const QString& suspendScope,
                                                   bool removeRequested) {
  if (lineOneBased <= 0) return;
  if ((!accepted && !wasPreviouslySet) || (accepted && removeRequested)) {
    if (hasBreakpoint(lineOneBased)) {
      const int prevRank = breakpointRankFilterForLine(lineOneBased);
      (void)eraseAnchoredBreakpoint(lineOneBased);
      highlightCurrentLine();
      if (m_lineNumberArea) m_lineNumberArea->update();
      emit rankBreakpointChanged(m_currentFilePath, lineOneBased, false, prevRank, QString());
      emit breakpointToggled(m_currentFilePath, lineOneBased, false, QString());
    }
    return;
  }
  if (!accepted) return;
  const QString cleanScope = suspendScope.trimmed();
  int resolvedRank = breakpointRankFilterForLine(lineOneBased);
  if (cleanScope.compare(QStringLiteral("All"), Qt::CaseInsensitive) == 0) resolvedRank = -1;
  else if (cleanScope.compare(QStringLiteral("Rank"), Qt::CaseInsensitive) == 0) {
    resolvedRank = std::max(0, m_activeFocusRank);
  } else if (cleanScope.startsWith(QStringLiteral("Rank "), Qt::CaseInsensitive)) {
    bool ok = false;
    const int parsed = cleanScope.mid(5).trimmed().toInt(&ok);
    resolvedRank = ok ? std::max(0, parsed) : std::max(0, m_activeFocusRank);
  }
  setRankBreakpoint(lineOneBased, resolvedRank, condition.trimmed());
  if (cleanScope.compare(QStringLiteral("None"), Qt::CaseInsensitive) == 0) {
    if (AnchoredBreakpoint* bp = findBreakpointMutable(lineOneBased)) {
      bp->suspendScope = QStringLiteral("None");
    }
  }
  setBreakpointEnabled(lineOneBased, enabledChecked);
}

}  // namespace gridlock::ui
