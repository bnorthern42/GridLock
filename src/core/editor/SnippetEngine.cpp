/**
 * @file SnippetEngine.cpp
 * @brief Implementation of `SnippetEngine` and `SnippetSession`.
 */

#include "SnippetEngine.hpp"

#include <algorithm>
#include <cctype>
#include <map>
#include <utility>

namespace gridlock::core::editor {

namespace {

[[nodiscard]] bool parseDigits(std::string_view sv, size_t& pos, int& outNum) {
  const size_t start = pos;
  int val = 0;
  while (pos < sv.size() && std::isdigit(static_cast<unsigned char>(sv[pos]))) {
    val = val * 10 + (sv[pos] - '0');
    ++pos;
  }
  if (pos == start) return false;
  outNum = val;
  return true;
}

[[nodiscard]] std::vector<std::string> splitChoices(std::string_view raw) {
  std::vector<std::string> out;
  std::string cur;
  for (size_t i = 0; i < raw.size(); ++i) {
    if (raw[i] == '\\' && i + 1 < raw.size()) {
      cur.push_back(raw[++i]);
    } else if (raw[i] == ',') {
      out.push_back(std::move(cur));
      cur.clear();
    } else {
      cur.push_back(raw[i]);
    }
  }
  out.push_back(std::move(cur));
  return out;
}

}  // namespace

ParsedSnippet SnippetEngine::parse(std::string_view snippetBody, std::string_view baseIndent) {
  ParsedSnippet out;
  std::map<int, SnippetTabStop> byIndex;

  auto appendTextWithIndent = [&](std::string_view chunk) {
    for (char c : chunk) {
      out.expandedText.push_back(c);
      if (c == '\n' && !baseIndent.empty()) {
        out.expandedText.append(baseIndent);
      }
    }
  };

  size_t i = 0;
  while (i < snippetBody.size()) {
    const char c = snippetBody[i];
    if (c == '\\' && i + 1 < snippetBody.size()) {
      const char next = snippetBody[i + 1];
      if (next == '$' || next == '}' || next == '\\') {
        out.expandedText.push_back(next);
        i += 2;
        continue;
      }
    }
    if (c == '$' && i + 1 < snippetBody.size()) {
      if (std::isdigit(static_cast<unsigned char>(snippetBody[i + 1]))) {
        size_t p = i + 1;
        int idx = 0;
        if (parseDigits(snippetBody, p, idx)) {
          const size_t posByte = out.expandedText.size();
          auto& stop = byIndex[idx];
          stop.index = idx;
          stop.spans.push_back(SnippetSpan{posByte, posByte});
          i = p;
          continue;
        }
      } else if (snippetBody[i + 1] == '{') {
        size_t p = i + 2;
        int idx = 0;
        if (parseDigits(snippetBody, p, idx) && p < snippetBody.size()) {
          if (snippetBody[p] == '}') {
            const size_t posByte = out.expandedText.size();
            auto& stop = byIndex[idx];
            stop.index = idx;
            stop.spans.push_back(SnippetSpan{posByte, posByte});
            i = p + 1;
            continue;
          }
          if (snippetBody[p] == ':') {
            ++p;
            const size_t defStart = p;
            int depth = 1;
            while (p < snippetBody.size() && depth > 0) {
              if (snippetBody[p] == '\\' && p + 1 < snippetBody.size()) {
                p += 2;
                continue;
              }
              if (snippetBody[p] == '{') ++depth;
              else if (snippetBody[p] == '}') --depth;
              if (depth > 0) ++p;
            }
            if (depth == 0) {
              const std::string_view defSv = snippetBody.substr(defStart, p - defStart);
              const size_t startByte = out.expandedText.size();
              appendTextWithIndent(defSv);
              const size_t endByte = out.expandedText.size();
              auto& stop = byIndex[idx];
              stop.index = idx;
              stop.spans.push_back(SnippetSpan{startByte, endByte});
              i = p + 1;
              continue;
            }
          } else if (snippetBody[p] == '|') {
            const size_t choiceEnd = snippetBody.find("|}", p + 1);
            if (choiceEnd != std::string_view::npos) {
              const auto choices = splitChoices(snippetBody.substr(p + 1, choiceEnd - (p + 1)));
              const std::string firstChoice = choices.empty() ? std::string() : choices.front();
              const size_t startByte = out.expandedText.size();
              appendTextWithIndent(firstChoice);
              const size_t endByte = out.expandedText.size();
              auto& stop = byIndex[idx];
              stop.index = idx;
              stop.spans.push_back(SnippetSpan{startByte, endByte});
              stop.choices = choices;
              i = choiceEnd + 2;
              continue;
            }
          }
        }
      }
    }
    out.expandedText.push_back(c);
    if (c == '\n' && !baseIndent.empty()) {
      out.expandedText.append(baseIndent);
    }
    ++i;
  }

  // Propagate default text from primary `${N:default}` span to bare `$N` mirrors.
  for (auto& [idx, stop] : byIndex) {
    if (idx == 0 || stop.spans.size() < 2) continue;
    std::string primaryDefault;
    for (const auto& sp : stop.spans) {
      if (sp.end > sp.start) {
        primaryDefault = out.expandedText.substr(sp.start, sp.end - sp.start);
        break;
      }
    }
    if (primaryDefault.empty()) continue;
    // Apply right-to-left so earlier offsets stay valid.
    std::vector<size_t> emptyIndices;
    for (size_t s = 0; s < stop.spans.size(); ++s) {
      if (stop.spans[s].start == stop.spans[s].end) emptyIndices.push_back(s);
    }
    std::sort(emptyIndices.begin(), emptyIndices.end(), [&](size_t a, size_t b) {
      return stop.spans[a].start > stop.spans[b].start;
    });
    for (size_t sIdx : emptyIndices) {
      const size_t insPos = stop.spans[sIdx].start;
      out.expandedText.insert(insPos, primaryDefault);
      const size_t delta = primaryDefault.size();
      for (auto& [otherIdx, otherStop] : byIndex) {
        (void)otherIdx;
        for (auto& sp : otherStop.spans) {
          if (&sp == &stop.spans[sIdx]) {
            sp.end = insPos + delta;
          } else {
            if (sp.start > insPos || (sp.start == insPos && sp.end > insPos)) {
              sp.start += delta;
              sp.end += delta;
            } else if (sp.end > insPos) {
              sp.end += delta;
            }
          }
        }
      }
    }
  }

  // Order tab-stops: 1, 2, ..., N, then 0 (appending 0 at end if omitted).
  for (auto& [idx, stop] : byIndex) {
    if (idx > 0) out.tabStops.push_back(std::move(stop));
  }
  if (auto it0 = byIndex.find(0); it0 != byIndex.end()) {
    out.tabStops.push_back(std::move(it0->second));
  } else {
    const size_t endPos = out.expandedText.size();
    out.tabStops.push_back(SnippetTabStop{0, {SnippetSpan{endPos, endPos}}, {}});
  }
  return out;
}

bool SnippetSession::start(BufferEngine& engine,
                           size_t replaceStartByte,
                           size_t replaceEndByte,
                           std::string_view snippetBody,
                           std::string_view baseIndent) {
  ParsedSnippet parsed = SnippetEngine::parse(snippetBody, baseIndent);
  if (replaceEndByte < replaceStartByte) replaceEndByte = replaceStartByte;

  {
    struct InternalEditGuard {
      bool& flag;
      ~InternalEditGuard() { flag = false; }
    } internalGuard{m_applyingInternalEdit};
    m_applyingInternalEdit = true;
    BufferEngine::ScopedUndoGroup undoGroup(engine, /*breakPriorCoalesce=*/true);
    engine.replace_range(replaceStartByte, replaceEndByte - replaceStartByte, parsed.expandedText);
  }

  m_sessionStartByte = replaceStartByte;
  m_sessionEndByte = replaceStartByte + parsed.expandedText.size();
  m_stops = std::move(parsed.tabStops);
  for (auto& stop : m_stops) {
    for (auto& sp : stop.spans) {
      sp.start += replaceStartByte;
      sp.end += replaceStartByte;
    }
  }
  m_currentStopPos = 0;
  m_active = !m_stops.empty();
  if (m_active) {
    selectCurrentTabStop(engine);
    if (m_stops[m_currentStopPos].index == 0) {
      m_active = false;
    }
  }
  return true;
}

int SnippetSession::activeTabStopIndex() const noexcept {
  if (!m_active || m_currentStopPos >= m_stops.size()) return -1;
  return m_stops[m_currentStopPos].index;
}

std::vector<SnippetSpan> SnippetSession::activeHighlightSpans() const {
  if (!m_active || m_currentStopPos >= m_stops.size()) return {};
  return m_stops[m_currentStopPos].spans;
}

void SnippetSession::shiftSpansAfter(size_t editEndByte, ptrdiff_t delta) {
  if (delta == 0) return;
  auto applyDelta = [delta](size_t& v) {
    const ptrdiff_t next = static_cast<ptrdiff_t>(v) + delta;
    v = (next > 0) ? static_cast<size_t>(next) : 0u;
  };
  if (m_sessionEndByte >= editEndByte) applyDelta(m_sessionEndByte);
  for (auto& stop : m_stops) {
    for (auto& sp : stop.spans) {
      if (sp.start >= editEndByte) applyDelta(sp.start);
      if (sp.end >= editEndByte) applyDelta(sp.end);
    }
  }
}

bool SnippetSession::editActivePlaceholder(BufferEngine& engine, std::string_view newText) {
  if (!m_active || m_currentStopPos >= m_stops.size()) return false;
  auto& stop = m_stops[m_currentStopPos];
  if (stop.spans.empty()) return false;

  // Apply edits right-to-left across all mirrored spans of the active tab-stop inside one undo group.
  std::vector<size_t> order(stop.spans.size());
  for (size_t i = 0; i < order.size(); ++i) order[i] = i;
  std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
    return stop.spans[a].start > stop.spans[b].start;
  });

  struct InternalEditGuard {
    bool& flag;
    ~InternalEditGuard() { flag = false; }
  } internalGuard{m_applyingInternalEdit};
  m_applyingInternalEdit = true;

  BufferEngine::ScopedUndoGroup undoGroup(engine, /*breakPriorCoalesce=*/false);
  for (size_t idx : order) {
    const size_t s = stop.spans[idx].start;
    const size_t e = stop.spans[idx].end;
    const ptrdiff_t delta = static_cast<ptrdiff_t>(newText.size()) - static_cast<ptrdiff_t>(e - s);
    engine.replace_range(s, e - s, newText);
    stop.spans[idx].end = s + newText.size();
    shiftSpansAfter(e, delta);
    // Keep this span's own end exact if shiftSpansAfter touched it.
    stop.spans[idx].end = s + newText.size();
  }
  selectCurrentTabStop(engine);
  return true;
}

void SnippetSession::applyBufferEdit(size_t startByte, size_t oldEndByte, size_t newEndByte) noexcept {
  if (!m_active || m_applyingInternalEdit) return;
  if (oldEndByte < startByte) oldEndByte = startByte;
  if (newEndByte < startByte) newEndByte = startByte;
  if (startByte < m_sessionStartByte || oldEndByte > m_sessionEndByte) {
    m_active = false;
    return;
  }

  SnippetSpan* activeSp =
      (m_currentStopPos < m_stops.size() && !m_stops[m_currentStopPos].spans.empty())
          ? &m_stops[m_currentStopPos].spans.front()
          : nullptr;
  const bool insideActive =
      (activeSp != nullptr && startByte >= activeSp->start && oldEndByte <= activeSp->end);

  // Full-session replacement (e.g., undoing the snippet expansion itself) cancels cleanly.
  if (startByte <= m_sessionStartByte && oldEndByte >= m_sessionEndByte && !insideActive) {
    m_active = false;
    return;
  }

  const ptrdiff_t delta = static_cast<ptrdiff_t>(newEndByte) - static_cast<ptrdiff_t>(oldEndByte);
  if (delta == 0 && oldEndByte == startByte) return;

  const ptrdiff_t nextSessionEnd = static_cast<ptrdiff_t>(m_sessionEndByte) + delta;
  if (nextSessionEnd < static_cast<ptrdiff_t>(m_sessionStartByte)) {
    m_active = false;
    return;
  }
  m_sessionEndByte = static_cast<size_t>(nextSessionEnd);

  auto clampPos = [&](size_t pos, bool rightGravity) noexcept -> size_t {
    if (pos < startByte) return pos;
    if (pos == startByte) {
      return (rightGravity && oldEndByte == startByte) ? newEndByte : pos;
    }
    if (pos >= oldEndByte) {
      const ptrdiff_t shifted = static_cast<ptrdiff_t>(pos) + delta;
      return shifted > 0 ? static_cast<size_t>(shifted) : 0u;
    }
    return startByte;
  };

  for (auto& stop : m_stops) {
    for (auto& sp : stop.spans) {
      if (&sp == activeSp && insideActive) {
        const ptrdiff_t nextEnd = static_cast<ptrdiff_t>(sp.end) + delta;
        sp.end = (nextEnd > static_cast<ptrdiff_t>(sp.start)) ? static_cast<size_t>(nextEnd) : sp.start;
      } else if (sp.start >= oldEndByte) {
        const ptrdiff_t ns = static_cast<ptrdiff_t>(sp.start) + delta;
        const ptrdiff_t ne = static_cast<ptrdiff_t>(sp.end) + delta;
        sp.start = ns > 0 ? static_cast<size_t>(ns) : 0u;
        sp.end = (ne > static_cast<ptrdiff_t>(sp.start)) ? static_cast<size_t>(ne) : sp.start;
      } else if (sp.end <= startByte) {
        // Strictly before edit: unchanged.
      } else {
        const size_t ns = clampPos(sp.start, /*rightGravity=*/false);
        const size_t ne = clampPos(sp.end, /*rightGravity=*/true);
        sp.start = ns;
        sp.end = (ne >= ns) ? ne : ns;
      }
    }
  }
}

void SnippetSession::applyBufferChange(const BufferChangeEvent& ev) noexcept {
  if (!m_active || m_applyingInternalEdit) return;
  for (const BufferEditDelta& d : ev.deltas) {
    applyBufferEdit(d.start_byte, d.old_end_byte, d.new_end_byte);
    if (!m_active) return;
  }
}

bool SnippetSession::advanceTabStop(BufferEngine& engine) {
  if (!m_active || m_stops.empty()) return false;
  if (m_currentStopPos + 1 >= m_stops.size()) {
    m_active = false;
    return false;
  }
  ++m_currentStopPos;
  selectCurrentTabStop(engine);
  if (m_stops[m_currentStopPos].index == 0) {
    m_active = false;
  }
  return true;
}

bool SnippetSession::previousTabStop(BufferEngine& engine) {
  if (!m_active || m_stops.empty() || m_currentStopPos == 0) return false;
  --m_currentStopPos;
  selectCurrentTabStop(engine);
  return true;
}

void SnippetSession::cancelIfOutside(size_t byteOffset) noexcept {
  if (!m_active) return;
  if (byteOffset < m_sessionStartByte || byteOffset > m_sessionEndByte) {
    m_active = false;
  }
}

void SnippetSession::selectCurrentTabStop(BufferEngine& engine) {
  if (m_currentStopPos >= m_stops.size() || m_stops[m_currentStopPos].spans.empty()) return;
  const auto& sp = m_stops[m_currentStopPos].spans.front();
  const size_t docLen = engine.byte_length();
  engine.set_selection(SelectionRange{(std::min)(sp.start, docLen), (std::min)(sp.end, docLen)});
}

}  // namespace gridlock::core::editor
