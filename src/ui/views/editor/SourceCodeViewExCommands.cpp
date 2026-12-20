/**
 * @file SourceCodeViewExCommands.cpp
 * @brief Vim `:ex` command parser and atomic `PieceTable` substitution executor for `SourceCodeView`.
 */

#include "SourceCodeView.hpp"

#include "../../../core/editor/VimMotionEngine.hpp"
#include "../../../core/execution_control/EventPointRegistry.hpp"
#include "../../../core/execution_control/TimepointTracker.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/plugins/PluginHostBridge.hpp"
#include "../../dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "../../widgets/editor/VimExCommandBar.hpp"
#include "../../widgets/explorer/InlineFindBar.hpp"

#include <QFileInfo>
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

[[nodiscard]] bool splitDelimited(const QString& src, int startPos, char16_t delim,
                                  QString* outField, int* outNextPos) {
  QString acc;
  int i = startPos;
  while (i < src.size()) {
    if (src[i] == QLatin1Char('\\') && i + 1 < src.size() && src[i + 1].unicode() == delim) {
      acc += QChar(delim); i += 2; continue;
    }
    if (src[i].unicode() == delim) { *outField = acc; *outNextPos = i + 1; return true; }
    acc += src[i++];
  }
  *outField = acc; *outNextPos = i;
  return false;
}

[[nodiscard]] QString expandReplacementCaptures(const QString& templ,
                                                const QRegularExpressionMatch& m) {
  QString out;
  for (int i = 0; i < templ.size(); ++i) {
    if (templ[i] == QLatin1Char('\\') && i + 1 < templ.size()) {
      const char16_t nxt = templ[i + 1].unicode();
      if (nxt == u'n') { out += QLatin1Char('\n'); ++i; continue; }
      if (nxt == u't') { out += QLatin1Char('\t'); ++i; continue; }
      if (nxt == u'\\') { out += QLatin1Char('\\'); ++i; continue; }
      if (nxt >= u'0' && nxt <= u'9') { out += m.captured(static_cast<int>(nxt - u'0')); ++i; continue; }
    }
    if (templ[i] == QLatin1Char('&')) { out += m.captured(0); continue; }
    out += templ[i];
  }
  return out;
}

[[nodiscard]] ParsedSubst parseSubstituteCommand(const QString& cmd, int curLineOneBased,
                                                 int totalRealLines, int visualStartLineOneBased,
                                                 int visualEndLineOneBased) {
  QString rest = cmd.trimmed();
  int startLn = curLineOneBased, endLn = curLineOneBased;
  if (rest.startsWith(QLatin1Char('%'))) {
    startLn = 1; endLn = (std::max)(1, totalRealLines); rest = rest.mid(1).trimmed();
  } else if (rest.startsWith(QStringLiteral("'<,'>"))) {
    const bool hasMarks = (visualStartLineOneBased > 0 && visualEndLineOneBased >= visualStartLineOneBased);
    startLn = hasMarks ? visualStartLineOneBased : 1;
    endLn = hasMarks ? visualEndLineOneBased : (std::max)(1, totalRealLines);
    rest = rest.mid(5).trimmed();
  } else {
    static const QRegularExpression kRangeRe(QStringLiteral(R"(^(\d+)\s*,\s*(\d+|\$)\s*(.*)$)"));
    if (const auto rm = kRangeRe.match(rest); rm.hasMatch()) {
      startLn = (std::max)(1, rm.captured(1).toInt());
      endLn = (rm.captured(2) == QStringLiteral("$")) ? (std::max)(1, totalRealLines)
                                                      : (std::max)(startLn, rm.captured(2).toInt());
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

  const char16_t delim = rest[0].unicode();
  QString pat;
  QString rep;
  int posAfterPat = 0;
  if (!splitDelimited(rest, 1, delim, &pat, &posAfterPat) || pat.isEmpty()) return {};
  int posAfterRep = 0;
  const bool hadClosingDelim = splitDelimited(rest, posAfterPat, delim, &rep, &posAfterRep);
  const QString flags = hadClosingDelim ? rest.mid(posAfterRep).trimmed() : QString();

  ParsedSubst res;
  res.startLineOneBased = std::clamp(startLn, 1, (std::max)(1, totalRealLines));
  res.endLineOneBased = std::clamp(endLn, res.startLineOneBased, (std::max)(1, totalRealLines));
  res.pattern = pat;
  res.replacement = rep;
  res.global = flags.contains(QLatin1Char('g'));
  res.ignoreCase = flags.contains(QLatin1Char('i'));
  res.valid = true;
  return res;
}

}  // namespace

void SourceCodeView::openExCommandBar(const QString& initialText) {
  cancelPendingCompletionAndHide();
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
      setCursorByteOffset(core::editor::VimMotionEngine::clamp_normal_cursor_on_line(
          m_engine.piece_table(), cursorByteOffset()));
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

  // 2b. `:Format` / `:format` / `:fmt` / `=`
  if (cmd.compare(QStringLiteral("format"), Qt::CaseInsensitive) == 0 ||
      cmd.compare(QStringLiteral("fmt"), Qt::CaseInsensitive) == 0) {
    formatDocument();
    return true;
  }
  if (cmd == QStringLiteral("=")) {
    formatSelection();
    return true;
  }

  // 2c. `:A` / `:AV` / `:AS` Header/Source alternate switching
  if (cmd.compare(QStringLiteral("a"), Qt::CaseInsensitive) == 0) {
    emit switchHeaderSourceRequested(0);
    return true;
  }
  if (cmd.compare(QStringLiteral("av"), Qt::CaseInsensitive) == 0) {
    emit switchHeaderSourceRequested(1);
    return true;
  }
  if (cmd.compare(QStringLiteral("as"), Qt::CaseInsensitive) == 0) {
    emit switchHeaderSourceRequested(2);
    return true;
  }

  // 2d. `:vsp [file]` / `:vsplit [file]`, `:sp [file]` / `:split [file]`, `:only` / `:on`
  if (cmd == QStringLiteral("vsp") || cmd == QStringLiteral("vsplit") ||
      cmd.startsWith(QStringLiteral("vsp ")) || cmd.startsWith(QStringLiteral("vsplit "))) {
    const int spIdx = cmd.indexOf(QLatin1Char(' '));
    const QString target = (spIdx > 0) ? cmd.mid(spIdx + 1).trimmed() : QString();
    emit splitCommandRequested(Qt::Horizontal, target);
    return true;
  }
  if (cmd == QStringLiteral("sp") || cmd == QStringLiteral("split") ||
      cmd.startsWith(QStringLiteral("sp ")) || cmd.startsWith(QStringLiteral("split "))) {
    const int spIdx = cmd.indexOf(QLatin1Char(' '));
    const QString target = (spIdx > 0) ? cmd.mid(spIdx + 1).trimmed() : QString();
    emit splitCommandRequested(Qt::Vertical, target);
    return true;
  }
  if (cmd == QStringLiteral("only") || cmd == QStringLiteral("on")) {
    emit closeOtherPanesRequested();
    return true;
  }

  // 3. `:set` / `:setlocal` options (`vim`, `relativenumber`/`rnu`, `number`/`nu`, compound args)
  if (cmd.startsWith(QStringLiteral("set ")) || cmd.startsWith(QStringLiteral("setlocal ")) ||
      cmd.startsWith(QStringLiteral("setl "))) {
    const int spIdx = static_cast<int>(cmd.indexOf(QLatin1Char(' ')));
    const QStringList tokens =
        cmd.mid(spIdx + 1).trimmed().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    if (tokens.isEmpty()) return false;
    auto isSupportedSetToken = [](const QString& tok) -> bool {
      return tok == QStringLiteral("vim") || tok == QStringLiteral("novim") ||
             tok == QStringLiteral("vim!") || tok == QStringLiteral("invvim") ||
             tok == QStringLiteral("vim?") ||
             tok == QStringLiteral("relativenumber") || tok == QStringLiteral("rnu") ||
             tok == QStringLiteral("norelativenumber") || tok == QStringLiteral("nornu") ||
             tok == QStringLiteral("relativenumber!") || tok == QStringLiteral("rnu!") ||
             tok == QStringLiteral("invrelativenumber") || tok == QStringLiteral("invrnu") ||
             tok == QStringLiteral("relativenumber?") || tok == QStringLiteral("rnu?") ||
             tok == QStringLiteral("number") || tok == QStringLiteral("nu") ||
             tok == QStringLiteral("number?") || tok == QStringLiteral("nu?");
    };
    for (const QString& tok : tokens) {
      if (!isSupportedSetToken(tok)) return false;
    }
    QStringList feedback;
    for (const QString& tok : tokens) {
      if (tok == QStringLiteral("vim") || tok == QStringLiteral("novim") ||
          tok == QStringLiteral("vim!") || tok == QStringLiteral("invvim")) {
        const bool next = (tok == QStringLiteral("vim!") || tok == QStringLiteral("invvim"))
                              ? !isVimModeEnabled()
                              : (tok == QStringLiteral("vim"));
        core::ConfigManager::instance().setVimModeEnabled(next);
        setVimModeEnabled(next);
      } else if (tok == QStringLiteral("vim?")) {
        feedback.append(isVimModeEnabled() ? QStringLiteral("vim") : QStringLiteral("novim"));
      } else if (tok == QStringLiteral("relativenumber") || tok == QStringLiteral("rnu") ||
                 tok == QStringLiteral("norelativenumber") || tok == QStringLiteral("nornu") ||
                 tok == QStringLiteral("relativenumber!") || tok == QStringLiteral("rnu!") ||
                 tok == QStringLiteral("invrelativenumber") || tok == QStringLiteral("invrnu")) {
        const bool isToggle = (tok == QStringLiteral("relativenumber!") || tok == QStringLiteral("rnu!") ||
                               tok == QStringLiteral("invrelativenumber") || tok == QStringLiteral("invrnu"));
        const bool next = isToggle ? !relativeLineNumbers()
                                   : (tok == QStringLiteral("relativenumber") || tok == QStringLiteral("rnu"));
        core::ConfigManager::instance().setRelativeLineNumbersEnabled(next);
        setRelativeLineNumbers(next);
      } else if (tok == QStringLiteral("relativenumber?") || tok == QStringLiteral("rnu?")) {
        feedback.append(relativeLineNumbers() ? QStringLiteral("relativenumber")
                                              : QStringLiteral("norelativenumber"));
      } else if (tok == QStringLiteral("number?") || tok == QStringLiteral("nu?")) {
        feedback.append(QStringLiteral("number"));
      }
    }
    if (!feedback.isEmpty() && m_exCommandBar) {
      m_exCommandBar->showInfo(feedback.join(QStringLiteral("  ")));
    }
    return true;
  }

  // 3b. `:fold`, `:foldopen[!]` / `:foldo[!]`, `:foldclose[!]` / `:foldc[!]` (with optional `%`)
  if (cmd == QStringLiteral("fold") || cmd == QStringLiteral("foldclose") ||
      cmd == QStringLiteral("foldc")) {
    (void)foldBlockAtLine(currentLineNumber(), false);
    return true;
  }
  if (cmd == QStringLiteral("foldclose!") || cmd == QStringLiteral("foldc!")) {
    (void)foldBlockAtLine(currentLineNumber(), true);
    return true;
  }
  if (cmd == QStringLiteral("%foldclose") || cmd == QStringLiteral("%foldclose!") ||
      cmd == QStringLiteral("%foldc") || cmd == QStringLiteral("%foldc!")) {
    foldAll();
    return true;
  }
  if (cmd == QStringLiteral("foldopen") || cmd == QStringLiteral("foldo")) {
    (void)unfoldBlockAtLine(currentLineNumber(), false);
    return true;
  }
  if (cmd == QStringLiteral("foldopen!") || cmd == QStringLiteral("foldo!")) {
    (void)unfoldBlockAtLine(currentLineNumber(), true);
    return true;
  }
  if (cmd == QStringLiteral("%foldopen") || cmd == QStringLiteral("%foldopen!") ||
      cmd == QStringLiteral("%foldo") || cmd == QStringLiteral("%foldo!")) {
    unfoldAll();
    return true;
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
    if (isModified() && (m_readOnly || m_currentFilePath.isEmpty())) {
      return false;
    }
    if (!m_readOnly && !m_currentFilePath.isEmpty()) {
      if ((cmd != QStringLiteral("x") || isModified()) && !saveToFile()) return false;
    }
    emit closeViewRequested(cmd == QStringLiteral("wq!"));
    if (!parentWidget()) close();
    return true;
  }

  // 5. Substitute (`:s/pat/rep/[gi]`, `:%s/pat/rep/[gi]`, `:<a,b>s/pat/rep/[gi]`)
  if (!m_readOnly) {
    auto [visStart, visEnd] = m_editorController
                                  ? m_editorController->vim_handler().last_visual_line_range()
                                  : std::pair<int, int>{0, 0};
    if (visStart <= 0 || visEnd < visStart) {
      const auto& sels = m_editorViewport ? m_editorViewport->active_selections() : m_engine.selections();
      if (!sels.primary().is_caret()) {
        const size_t sLn = m_engine.offset_to_point(sels.primary().start_byte()).line;
        size_t eProbe = sels.primary().end_byte();
        if (eProbe > sels.primary().start_byte() && eProbe <= pt.byte_length() && pt.byte_at(eProbe - 1) == '\n') {
          --eProbe;
        }
        const size_t eLn = m_engine.offset_to_point(eProbe).line;
        visStart = static_cast<int>((std::min)(sLn, eLn)) + 1;
        visEnd = static_cast<int>((std::max)(sLn, eLn)) + 1;
      }
    }
    const ParsedSubst sub = parseSubstituteCommand(cmd, currentLineNumber(), realLines, visStart, visEnd);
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
        setCursorByteOffset(core::editor::VimMotionEngine::clamp_normal_cursor_on_line(
            m_engine.piece_table(), cursorByteOffset()));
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

namespace {
bool timepointFileMatches(const QString& specFile, const QString& viewFile) {
  const QString effView = viewFile.trimmed().isEmpty() ? QStringLiteral("<buffer>") : viewFile.trimmed();
  const QString effSpec = specFile.trimmed().isEmpty() ? QStringLiteral("<buffer>") : specFile.trimmed();
  if (effSpec == effView) return true;
  if (effView == QStringLiteral("<buffer>") || effSpec == QStringLiteral("<buffer>")) return false;
  const QFileInfo fiSpec(effSpec);
  const QFileInfo fiView(effView);
  if (fiSpec.absoluteFilePath() == fiView.absoluteFilePath()) return true;
  return !fiSpec.fileName().isEmpty() && fiSpec.fileName() == fiView.fileName() &&
         (!effSpec.contains(QLatin1Char('/')) || !effView.contains(QLatin1Char('/')));
}
}  // namespace

QHash<int, QVector<GutterEventMarker>> SourceCodeView::gutterEventMarkersByLine(
    int firstLineOneBased, int lastLineOneBased) const {
  QHash<int, QVector<GutterEventMarker>> byLine;
  if (lastLineOneBased <= 0 || firstLineOneBased > lastLineOneBased) return byLine;
  const int lo = (std::max)(1, firstLineOneBased);
  const auto& reg = core::execution::EventPointRegistry::instance();
  QSet<int> linesWithRegistryBpOrTrace;

  for (const auto& ep : reg.allEventPoints()) {
    if (ep.type == core::execution::EventPointType::Timepoint) {
      if (ep.line >= lo && ep.line <= lastLineOneBased && timepointFileMatches(ep.file, m_currentFilePath)) {
        GutterEventMarker m;
        m.eventPointId = ep.id; m.displayCode = ep.displayCode; m.type = ep.type;
        m.scope = ep.effectiveStartScope(); m.enabled = ep.enabled; m.badgeText = QStringLiteral("T0");
        m.tooltipLine = QStringLiteral("%1 (T0) %2").arg(ep.displayCode, ep.effectiveTargetLabel());
        byLine[ep.line].append(std::move(m));
      }
      const QString endF = ep.endFile.trimmed().isEmpty() ? ep.file : ep.endFile;
      if (ep.endLine >= lo && ep.endLine <= lastLineOneBased && timepointFileMatches(endF, m_currentFilePath)) {
        GutterEventMarker m;
        m.eventPointId = ep.id; m.displayCode = ep.displayCode; m.type = ep.type;
        m.scope = ep.effectiveEndScope(); m.enabled = ep.enabled; m.badgeText = QStringLiteral("T1");
        m.tooltipLine = QStringLiteral("%1 (T1) %2").arg(ep.displayCode, ep.effectiveTargetLabel());
        byLine[ep.endLine].append(std::move(m));
      }
      continue;
    }
    if (ep.line >= lo && ep.line <= lastLineOneBased && timepointFileMatches(ep.file, m_currentFilePath)) {
      GutterEventMarker m;
      m.eventPointId = ep.id; m.displayCode = ep.displayCode; m.type = ep.type;
      m.scope = ep.scope; m.enabled = ep.enabled; m.conditionalDot = !ep.condition.trimmed().isEmpty();
      if (ep.type == core::execution::EventPointType::SourceBreakpoint ||
          ep.type == core::execution::EventPointType::Tracepoint) {
        linesWithRegistryBpOrTrace.insert(ep.line);
        if (isTemporaryBreakpointForLine(ep.line)) { m.dashedBorder = true; m.badgeText = QStringLiteral("T"); }
      }
      m.tooltipLine = QStringLiteral("%1 [%2] %3%4")
                          .arg(ep.displayCode, ep.scope.toDisplayString(), ep.effectiveTargetLabel(),
                               ep.condition.trimmed().isEmpty()
                                   ? QString()
                                   : QStringLiteral(" if (%1)").arg(ep.condition.trimmed()));
      byLine[ep.line].append(std::move(m));
    }
  }

  if (const auto& pending = core::execution::TimepointTracker::instance().pendingStart();
      pending.has_value() && pending->line >= lo && pending->line <= lastLineOneBased &&
      timepointFileMatches(pending->file, m_currentFilePath)) {
    GutterEventMarker m;
    m.displayCode = QStringLiteral("TM-pending"); m.type = core::execution::EventPointType::Timepoint;
    m.scope = pending->rankScope; m.enabled = true; m.dashedBorder = true; m.badgeText = QStringLiteral("T0");
    m.tooltipLine = QStringLiteral("Armed T0 (%1) — Ctrl+Click another line to set T1")
                        .arg(core::execution::EventPointSpec::formatScopePrefix(pending->rankScope));
    byLine[pending->line].append(std::move(m));
  }

  for (const auto& bp : m_anchoredBreakpoints) {
    const int ln = resolvedBreakpointLine(bp);
    if (ln < lo || ln > lastLineOneBased || linesWithRegistryBpOrTrace.contains(ln)) continue;
    GutterEventMarker m;
    m.type = !bp.info.logMessage.trimmed().isEmpty() ? core::execution::EventPointType::Tracepoint
                                                     : core::execution::EventPointType::SourceBreakpoint;
    m.scope = core::execution::TriggerScope::fromLegacyRankFilter(bp.info.rankFilter);
    m.enabled = bp.info.enabled; m.dashedBorder = bp.info.temporary;
    m.conditionalDot = !bp.info.condition.trimmed().isEmpty();
    if (bp.info.temporary) m.badgeText = QStringLiteral("T");
    m.tooltipLine = breakpointTooltipForLine(ln);
    byLine[ln].append(std::move(m));
  }
  return byLine;
}

QVector<GutterEventMarker> SourceCodeView::gutterEventMarkersForLine(int lineOneBased) const {
  return (lineOneBased > 0) ? gutterEventMarkersByLine(lineOneBased, lineOneBased).value(lineOneBased)
                            : QVector<GutterEventMarker>{};
}

int SourceCodeView::maxGutterMarkersOnAnyLine() const {
  QHash<int, int> countsByLine;
  QSet<int> linesWithRegistryBp;
  const auto& reg = core::execution::EventPointRegistry::instance();
  for (const auto& ep : reg.allEventPoints()) {
    if (ep.type == core::execution::EventPointType::Timepoint) {
      if (ep.line > 0 && timepointFileMatches(ep.file, m_currentFilePath)) {
        countsByLine[ep.line] += 1;
      }
      const QString endF = ep.endFile.trimmed().isEmpty() ? ep.file : ep.endFile;
      if (ep.endLine > 0 && timepointFileMatches(endF, m_currentFilePath)) {
        countsByLine[ep.endLine] += 1;
      }
      continue;
    }
    if (ep.line > 0 && timepointFileMatches(ep.file, m_currentFilePath)) {
      countsByLine[ep.line] += 1;
      if (ep.type == core::execution::EventPointType::SourceBreakpoint ||
          ep.type == core::execution::EventPointType::Tracepoint) {
        linesWithRegistryBp.insert(ep.line);
      }
    }
  }
  if (const auto& pending = core::execution::TimepointTracker::instance().pendingStart();
      pending.has_value() && pending->line > 0 &&
      timepointFileMatches(pending->file, m_currentFilePath)) {
    countsByLine[pending->line] += 1;
  }
  for (const auto& bp : m_anchoredBreakpoints) {
    const int ln = resolvedBreakpointLine(bp);
    if (ln > 0 && !linesWithRegistryBp.contains(ln)) {
      countsByLine[ln] += 1;
    }
  }
  int peak = 1;
  for (auto it = countsByLine.constBegin(); it != countsByLine.constEnd(); ++it) {
    peak = (std::max)(peak, it.value());
  }
  return peak;
}

QString SourceCodeView::gutterTooltipForLine(int lineOneBased) const {
  return buildGutterMultiMarkerTooltip(lineOneBased, gutterEventMarkersForLine(lineOneBased));
}

bool SourceCodeView::isPendingTimepointStartLine(int lineOneBased) const {
  if (lineOneBased <= 0) return false;
  const auto& pending = core::execution::TimepointTracker::instance().pendingStart();
  return pending.has_value() && pending->line == lineOneBased &&
         timepointFileMatches(pending->file, m_currentFilePath);
}

int SourceCodeView::pendingTimepointStartLine() const {
  const auto& pending = core::execution::TimepointTracker::instance().pendingStart();
  if (pending.has_value() && timepointFileMatches(pending->file, m_currentFilePath)) {
    return pending->line;
  }
  return -1;
}

bool SourceCodeView::hasAnyPendingTimepointStart() const {
  return core::execution::TimepointTracker::instance().pendingStart().has_value();
}

uint64_t SourceCodeView::timepointIdAtLine(int lineOneBased) const {
  if (lineOneBased <= 0) return 0;
  const auto& reg = core::execution::EventPointRegistry::instance();
  for (const auto& ep : reg.allEventPoints()) {
    if (ep.type != core::execution::EventPointType::Timepoint) continue;
    if (ep.line == lineOneBased && timepointFileMatches(ep.file, m_currentFilePath)) {
      return ep.id;
    }
    const QString endF = ep.endFile.trimmed().isEmpty() ? ep.file : ep.endFile;
    if (ep.endLine == lineOneBased && timepointFileMatches(endF, m_currentFilePath)) {
      return ep.id;
    }
  }
  return 0;
}

QString SourceCodeView::timepointRoleBadgeForLine(int lineOneBased) const {
  if (lineOneBased <= 0) return QString();
  if (isPendingTimepointStartLine(lineOneBased)) return QStringLiteral("T0");
  const auto& reg = core::execution::EventPointRegistry::instance();
  for (const auto& ep : reg.allEventPoints()) {
    if (ep.type != core::execution::EventPointType::Timepoint) continue;
    if (ep.line == lineOneBased && timepointFileMatches(ep.file, m_currentFilePath)) {
      return QStringLiteral("T0");
    }
    const QString endF = ep.endFile.trimmed().isEmpty() ? ep.file : ep.endFile;
    if (ep.endLine == lineOneBased && timepointFileMatches(endF, m_currentFilePath)) {
      return QStringLiteral("T1");
    }
  }
  return QString();
}

bool SourceCodeView::hasTimepointAtLine(int lineOneBased) const {
  return !timepointRoleBadgeForLine(lineOneBased).isEmpty();
}

void SourceCodeView::setTimepointStartAtLine(int lineOneBased) {
  if (lineOneBased <= 0) return;
  const QString effFile =
      m_currentFilePath.trimmed().isEmpty() ? QStringLiteral("<buffer>") : m_currentFilePath.trimmed();
  const QString shortFile =
      (effFile == QStringLiteral("<buffer>")) ? effFile : QFileInfo(effFile).fileName();
  const auto rankScope = activeTimepointRankScope();
  core::execution::TimepointTracker::instance().setPendingStart(
      core::execution::PendingTimepointStart{effFile, lineOneBased, rankScope});
  syncSubwidgetGeometry();
  if (m_lineNumberArea) m_lineNumberArea->update();
  emit timepointStatusMessage(
      QStringLiteral("Timepoint T0 set at %1 \u2022 %2:%3 \u2014 Ctrl+Click or Ctrl+Right-Click another line to set T1")
          .arg(core::execution::EventPointSpec::formatScopePrefix(rankScope), shortFile)
          .arg(lineOneBased));
}

bool SourceCodeView::setTimepointEndAtLine(int lineOneBased) {
  if (lineOneBased <= 0) return false;
  auto& tracker = core::execution::TimepointTracker::instance();
  const auto pending = tracker.pendingStart();
  if (!pending.has_value() || !pending->isValid()) return false;

  const QString effFile =
      m_currentFilePath.trimmed().isEmpty() ? QStringLiteral("<buffer>") : m_currentFilePath.trimmed();
  const auto endScope = activeTimepointRankScope();
  const bool sameEndpoint =
      timepointFileMatches(pending->file, effFile) && pending->line == lineOneBased &&
      pending->rankScope.toDisplayString() == endScope.toDisplayString();
  if (sameEndpoint) return false;

  tracker.clearPendingStart();
  const QString shortEnd =
      (effFile == QStringLiteral("<buffer>")) ? effFile : QFileInfo(effFile).fileName();

  core::execution::EventPointSpec spec;
  spec.type = core::execution::EventPointType::Timepoint;
  spec.file = pending->file;
  spec.line = pending->line;
  spec.startScope = pending->rankScope;
  spec.endFile = effFile;
  spec.endLine = lineOneBased;
  spec.endScope = endScope;
  spec.scope = (pending->rankScope.toDisplayString() == endScope.toDisplayString())
                   ? pending->rankScope
                   : core::execution::TriggerScope::allRanks();
  spec.enabled = true;
  spec.showInlineLens = true;
  spec.groupName = QStringLiteral("Timepoints");
  spec.endTarget = QStringLiteral("%1:%2").arg(shortEnd).arg(lineOneBased);
  auto& reg = core::execution::EventPointRegistry::instance();
  const uint64_t id = reg.addEventPoint(spec);
  syncSubwidgetGeometry();
  if (m_lineNumberArea) m_lineNumberArea->update();
  emit timepointPairCreated(id, pending->file, pending->line, effFile, lineOneBased);
  emit timepointStatusMessage(
      QStringLiteral("Timepoint pair T0 -> T1 set at %1").arg(spec.effectiveTargetLabel()));
  return id != 0;
}

bool SourceCodeView::clearTimepointOrLogpointAtLine(int lineOneBased) {
  if (lineOneBased <= 0) return false;
  bool changed = false;
  const QString effFile =
      m_currentFilePath.trimmed().isEmpty() ? QStringLiteral("<buffer>") : m_currentFilePath.trimmed();
  const QString shortFile =
      (effFile == QStringLiteral("<buffer>")) ? effFile : QFileInfo(effFile).fileName();

  if (isPendingTimepointStartLine(lineOneBased)) {
    core::execution::TimepointTracker::instance().clearPendingStart();
    changed = true;
    emit timepointStatusMessage(
        QStringLiteral("Timepoint T0 cleared at %1:%2").arg(shortFile).arg(lineOneBased));
  }
  if (const uint64_t tpId = timepointIdAtLine(lineOneBased); tpId != 0) {
    auto& reg = core::execution::EventPointRegistry::instance();
    if (const auto ep = reg.eventPoint(tpId)) {
      const QString removedFile = ep->file;
      const int startLn = ep->line;
      const int endLn = ep->endLine;
      const QString label = ep->effectiveTargetLabel();
      (void)reg.removeEventPoint(tpId);
      core::execution::TimepointTracker::instance().resetStats(tpId);
      core::execution::TimepointTracker::clearInlineLenses(m_engine);
      changed = true;
      emit timepointRemoved(tpId, removedFile, startLn, endLn);
      emit timepointStatusMessage(QStringLiteral("Timepoint pair removed (%1)").arg(label));
    }
  }
  if (isLogpointForLine(lineOneBased)) {
    toggleBreakpoint(lineOneBased);
    changed = true;
  }
  if (changed) {
    syncSubwidgetGeometry();
    if (m_lineNumberArea) m_lineNumberArea->update();
  }
  return changed;
}

bool SourceCodeView::toggleTimepointOrLogpointEnabledAtLine(int lineOneBased) {
  if (lineOneBased <= 0) return false;
  if (const uint64_t tpId = timepointIdAtLine(lineOneBased); tpId != 0) {
    auto& reg = core::execution::EventPointRegistry::instance();
    if (const auto ep = reg.eventPoint(tpId)) {
      const bool ok = reg.setEventPointEnabled(tpId, !ep->enabled);
      if (m_lineNumberArea) m_lineNumberArea->update();
      return ok;
    }
  }
  if (hasBreakpoint(lineOneBased)) {
    setBreakpointEnabled(lineOneBased, !isBreakpointEnabledForLine(lineOneBased));
    return true;
  }
  return false;
}

void SourceCodeView::openLogpointEditorAtLine(int lineOneBased) {
  if (lineOneBased <= 0) return;
  const bool wasPreviouslySet = hasBreakpoint(lineOneBased);
  const BreakpointVisualInfo curMeta = breakpointInfoForLine(lineOneBased);
  ConditionalBreakpointDialog dlg(breakpointCondition(lineOneBased), this);
  dlg.setTargetLineContext(lineOneBased, lineText(lineOneBased).trimmed());
  dlg.setSourceDocumentContext(m_currentFilePath, toPlainText(), lineOneBased);
  dlg.setBreakpointEnabled(wasPreviouslySet ? curMeta.enabled : true);
  dlg.setTemporary(curMeta.temporary);
  dlg.setCommands(curMeta.commands);
  dlg.setSuspendScope(wasPreviouslySet ? breakpointSuspendScope(lineOneBased) : QStringLiteral("None"));
  dlg.setIgnoreCount(curMeta.ignoreCount);
  dlg.setLogMessage(curMeta.logMessage.isEmpty() ? QStringLiteral("rank={rank} line=%1").arg(lineOneBased)
                                                 : curMeta.logMessage);
  if (dlg.exec() != QDialog::Accepted) return;
  if (dlg.isRemoveRequested()) {
    if (wasPreviouslySet) toggleBreakpoint(lineOneBased);
    return;
  }
  if (!wasPreviouslySet) toggleBreakpoint(lineOneBased);
  handleBreakpointPopoverResult(BreakpointPopoverResult{
      .condition = dlg.condition(),
      .suspendScope = dlg.suspendScope(),
      .lineOneBased = lineOneBased,
      .wasPreviouslySet = true,
      .accepted = true,
      .enabledChecked = dlg.isBreakpointEnabled(),
      .removeRequested = false});
  setBreakpointOptions(lineOneBased, dlg.condition(), dlg.ignoreCount(), dlg.logMessage());
  setBreakpointCommands(lineOneBased, dlg.commands());
  if (dlg.isOpenExecutionControlRequested()) openExecutionControlForLine(lineOneBased);
  if (m_lineNumberArea) m_lineNumberArea->update();
}

void SourceCodeView::handleTimepointGutterCtrlClick(int lineOneBased) {
  if (lineOneBased <= 0) return;
  if (isPendingTimepointStartLine(lineOneBased) || timepointIdAtLine(lineOneBased) != 0) {
    (void)clearTimepointOrLogpointAtLine(lineOneBased);
    return;
  }
  if (!hasAnyPendingTimepointStart()) {
    setTimepointStartAtLine(lineOneBased);
    return;
  }
  (void)setTimepointEndAtLine(lineOneBased);
}

QMenu* SourceCodeView::createTimepointLogpointContextMenuAtLine(int lineOneBased,
                                                                QWidget* menuParent) {
  auto* menu = new QMenu(menuParent ? menuParent : this);
  if (lineOneBased <= 0) return menu;

  menu->addAction(tr("Set Timepoint Start (T0) Here"), this,
                  [this, lineOneBased]() { setTimepointStartAtLine(lineOneBased); });

  const auto& pending = core::execution::TimepointTracker::instance().pendingStart();
  const bool canSetEnd =
      pending.has_value() && pending->isValid() &&
      !(timepointFileMatches(pending->file, m_currentFilePath) && pending->line == lineOneBased &&
        pending->rankScope.toDisplayString() == activeTimepointRankScope().toDisplayString());
  QAction* setEndAct = menu->addAction(tr("Set Timepoint End (T1) Here"), this,
                                       [this, lineOneBased]() { (void)setTimepointEndAtLine(lineOneBased); });
  setEndAct->setEnabled(canSetEnd);

  menu->addAction(tr("Add / Edit Logpoint Message Here..."), this,
                  [this, lineOneBased]() { openLogpointEditorAtLine(lineOneBased); });

  menu->addSeparator();
  const uint64_t tpId = timepointIdAtLine(lineOneBased);
  menu->addAction(tr("Open Timing Metrics & Hit Log"), this,
                  [this, tpId]() { emit openTimepointHitLogRequested(tpId); });

  QAction* clearAct = menu->addAction(tr("Clear Timepoint / Logpoint"), this,
                                      [this, lineOneBased]() { (void)clearTimepointOrLogpointAtLine(lineOneBased); });
  clearAct->setEnabled(hasTimepointAtLine(lineOneBased) || isLogpointForLine(lineOneBased));
  menu->addSeparator();
  (void)populateGitContextSubmenu(menu, lineOneBased, QCursor::pos());
  return menu;
}

QMenu* SourceCodeView::createGutterTimepointOrLogpointMenuAtLine(int lineOneBased,
                                                                 QWidget* menuParent) {
  auto* menu = new QMenu(menuParent ? menuParent : this);
  if (lineOneBased <= 0) return menu;

  const uint64_t tpId = timepointIdAtLine(lineOneBased);
  const bool isLog = isLogpointForLine(lineOneBased);
  bool currentlyEnabled = true;
  if (tpId != 0) {
    if (const auto ep = core::execution::EventPointRegistry::instance().eventPoint(tpId)) {
      currentlyEnabled = ep->enabled;
    }
  } else if (hasBreakpoint(lineOneBased)) {
    currentlyEnabled = isBreakpointEnabledForLine(lineOneBased);
  }

  menu->addAction(tr("Edit in Execution Control Center..."), this,
                  [this, lineOneBased]() { openExecutionControlForLine(lineOneBased); });
  menu->addAction(tr("Open Timing / Hit Log"), this,
                  [this, tpId]() { emit openTimepointHitLogRequested(tpId); });
  if (isLog) {
    menu->addAction(tr("Edit Logpoint Message..."), this,
                    [this, lineOneBased]() { openLogpointEditorAtLine(lineOneBased); });
  }
  QAction* toggleAct = menu->addAction(
      currentlyEnabled ? tr("Toggle Enabled (Disable)") : tr("Toggle Enabled (Enable)"), this,
      [this, lineOneBased]() { (void)toggleTimepointOrLogpointEnabledAtLine(lineOneBased); });
  toggleAct->setEnabled(tpId != 0 || hasBreakpoint(lineOneBased));

  menu->addSeparator();
  menu->addAction(tr("Remove Timepoint / Logpoint"), this,
                  [this, lineOneBased]() { (void)clearTimepointOrLogpointAtLine(lineOneBased); });
  menu->addSeparator();
  (void)populateGitContextSubmenu(menu, lineOneBased, QCursor::pos());
  return menu;
}

QMenu* SourceCodeView::createBreakpointContextMenuAtLine(int lineOneBased, QWidget* menuParent) {
  auto* gMenu = new QMenu(menuParent ? menuParent : this);
  if (lineOneBased <= 0) return gMenu;
  if (hasBreakpoint(lineOneBased)) {
    const bool en = isBreakpointEnabledForLine(lineOneBased);
    gMenu->addAction(en ? QStringLiteral("Disable Breakpoint") : QStringLiteral("Enable Breakpoint"),
                     this, [this, lineOneBased, en]() { setBreakpointEnabled(lineOneBased, !en); });
  }
  gMenu->addAction(hasBreakpoint(lineOneBased) ? tr("Edit Breakpoint / Condition...")
                                               : tr("Add Conditional Breakpoint..."),
                   this, [this, lineOneBased]() { openConditionalBreakpointDialogAtLine(lineOneBased); });
  gMenu->addAction(tr("Insert Temporary Breakpoint (tbreak)"),
                   this, [this, lineOneBased]() { setTemporaryBreakpoint(lineOneBased, -1); });
  if (hasBreakpoint(lineOneBased)) {
    gMenu->addAction(tr("Remove Breakpoint"), this, [this, lineOneBased]() { toggleBreakpoint(lineOneBased); });
  }
  gMenu->addSeparator();
  gMenu->addAction(tr("Execution Control Center..."), this,
                   [this, lineOneBased]() { openExecutionControlForLine(lineOneBased); });
  gMenu->addSeparator();
  (void)populateGitContextSubmenu(gMenu, lineOneBased, QCursor::pos());
  if (m_breakpointPluginMenuHook) {
    m_breakpointPluginMenuHook(gMenu, m_currentFilePath, lineOneBased,
                               hasBreakpoint(lineOneBased) ? lineOneBased : -1);
  }
  return gMenu;
}

void SourceCodeView::handleBreakpointPopoverResult(const BreakpointPopoverResult& result) {
  const int lineOneBased = result.lineOneBased;
  if (lineOneBased <= 0) return;
  if ((!result.accepted && !result.wasPreviouslySet) || (result.accepted && result.removeRequested)) {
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
  if (!result.accepted) return;
  const QString cleanScope = result.suspendScope.trimmed();
  int resolvedRank = breakpointRankFilterForLine(lineOneBased);
  if (cleanScope.compare(QStringLiteral("All"), Qt::CaseInsensitive) == 0) resolvedRank = -1;
  else if (cleanScope.compare(QStringLiteral("Rank"), Qt::CaseInsensitive) == 0) {
    resolvedRank = (std::max)(0, m_activeFocusRank);
  } else if (cleanScope.startsWith(QStringLiteral("Rank "), Qt::CaseInsensitive)) {
    bool ok = false;
    const int parsed = cleanScope.mid(5).trimmed().toInt(&ok);
    resolvedRank = ok ? (std::max)(0, parsed) : (std::max)(0, m_activeFocusRank);
  }
  setRankBreakpoint(lineOneBased, resolvedRank, result.condition.trimmed());
  if (cleanScope.compare(QStringLiteral("None"), Qt::CaseInsensitive) == 0) {
    if (AnchoredBreakpoint* bp = findBreakpointMutable(lineOneBased)) {
      bp->suspendScope = QStringLiteral("None");
    }
  }
  setBreakpointEnabled(lineOneBased, result.enabledChecked);
}

void SourceCodeView::setEmacsModeEnabled(bool enabled) {
  if (!m_editorController) return;
  m_editorController->set_emacs_mode_enabled(enabled);
  if (enabled) setEditorMode(GRIDLOCK_KEYMAP_MODE_INSERT);
  emit vimStateChanged();
}

bool SourceCodeView::isEmacsModeEnabled() const noexcept {
  return m_editorController != nullptr && m_editorController->is_emacs_mode_enabled();
}

void SourceCodeView::setupEmacsHostCallbacks() {
  if (!m_editorController) return;
  editor::EmacsHostCallbacks cb;
  cb.requestSearch = [this](bool forward) {
    if (m_findBar && m_findBar->isVisible() && !m_findBar->searchText().isEmpty()) {
      if (forward) (void)m_findBar->findNext();
      else (void)m_findBar->findPrevious();
    } else {
      openFindBar();
    }
  };
  cb.requestQuit = [this]() {
    if (m_findBar && m_findBar->isVisible()) closeFindBar();
    cancelPendingCompletionAndHide();
  };
  cb.requestSaveBuffer = [this]() { (void)saveToFile(); };
  m_editorController->emacs_handler().set_host_callbacks(std::move(cb));
}

}  // namespace gridlock::ui
