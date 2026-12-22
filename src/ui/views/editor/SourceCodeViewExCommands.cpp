/**
 * @file SourceCodeViewExCommands.cpp
 * @brief Vim `:ex` command parser, atomic `PieceTable` substitution executor, and Emacs mode callbacks for `SourceCodeView`.
 */

#include "SourceCodeView.hpp"

#include "../../../core/editor/VimMotionEngine.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/plugins/PluginHostBridge.hpp"
#include "../../widgets/editor/VimExCommandBar.hpp"
#include "../../widgets/explorer/InlineFindBar.hpp"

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
