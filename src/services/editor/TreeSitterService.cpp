/**
 * @file TreeSitterService.cpp
 * @brief Asynchronous background syntax highlighting service with cluster-safe lexical fallback.
 */

#include "TreeSitterService.hpp"

#include <QFont>
#include <QList>
#include <QMetaObject>
#include <QScrollBar>
#include <QTextCharFormat>
#include <QTextLayout>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gridlock::services::editor {

namespace {

[[nodiscard]] std::string to_ascii_lower(std::string_view sv) {
  std::string out(sv);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

[[nodiscard]] bool is_ident_start(char c) noexcept {
  const auto u = static_cast<unsigned char>(c);
  return std::isalpha(u) != 0 || c == '_' || u >= 0x80u;
}

[[nodiscard]] bool is_ident_char(char c) noexcept {
  const auto u = static_cast<unsigned char>(c);
  return std::isalnum(u) != 0 || c == '_' || u >= 0x80u;
}

template <size_t N>
[[nodiscard]] bool in_sorted(const std::array<std::string_view, N>& a, std::string_view w) noexcept {
  return std::binary_search(a.begin(), a.end(), w);
}

constexpr std::array<std::string_view, 51> kCppKeywords = {
    "alignas", "alignof", "auto", "break", "case", "catch", "class", "co_await", "co_return",
    "co_yield", "concept", "const", "consteval", "constexpr", "continue", "default", "delete",
    "do", "else", "enum", "explicit", "false", "for", "friend", "if", "inline", "namespace",
    "new", "noexcept", "nullptr", "override", "private", "protected", "public", "requires",
    "return", "sizeof", "static", "static_assert", "struct", "switch", "template", "this",
    "throw", "true", "try", "typedef", "typename", "using", "virtual", "while",
};
constexpr std::array<std::string_view, 18> kCTypes = {
    "MPI_Comm", "MPI_Datatype", "MPI_Request", "MPI_Status", "bool", "char", "double", "float",
    "int", "int32_t", "int64_t", "long", "ptrdiff_t", "short", "signed", "size_t", "unsigned", "void",
};
constexpr std::array<std::string_view, 22> kLuaKeywords = {
    "and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto", "if",
    "in", "local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while",
};
constexpr std::array<std::string_view, 19> kFortranKeywords = {
    "allocatable", "call", "contains", "do", "else", "elseif", "end", "function", "if",
    "implicit", "intent", "module", "none", "only", "program", "return", "subroutine", "then", "use",
};
constexpr std::array<std::string_view, 6> kFortranTypes = {
    "character", "complex", "double", "integer", "logical", "real",
};
constexpr std::array<std::string_view, 48> kAsmMnemonics = {
    "add",  "addq", "adr",  "adrp", "and",  "asr",  "b",    "bl",   "call", "cbnz", "cbz",  "cmp",
    "eor",  "imul", "int",  "je",   "jg",   "jge",  "jl",   "jle",  "jmp",  "jne",  "jnz",  "jz",
    "ldp",  "ldr",  "lea",  "leave","lsl",  "lsr",  "mov",  "movl", "movq", "mul",  "nop",  "or",
    "orr",  "pop",  "push", "ret",  "sar",  "shl",  "shr",  "stp",  "str",  "sub",  "svc",  "syscall",
};

[[nodiscard]] bool is_asm_register(std::string_view w) noexcept {
  if (!w.empty() && w[0] == '%') w.remove_prefix(1);
  if (w.size() < 2 || w.size() > 5) return false;
  const std::string low = to_ascii_lower(w);
  constexpr std::array<std::string_view, 22> kRegs = {
      "eax", "ebp", "ebx", "ecx", "edi", "edx", "eip", "esi", "esp", "fp",  "lr",
      "pc",  "rax", "rbp", "rbx", "rcx", "rdi", "rdx", "rip", "rsi", "rsp", "sp",
  };
  if (in_sorted(kRegs, low)) return true;
  if ((low[0] == 'r' || low[0] == 'x' || low[0] == 'w' || low[0] == 'v' || low[0] == 'q' ||
       low[0] == 'd' || low[0] == 's') &&
      std::isdigit(static_cast<unsigned char>(low[1])) != 0) {
    return true;
  }
  return low.starts_with("xmm") || low.starts_with("ymm") || low.starts_with("zmm");
}

void lex_line(std::string_view line,
              EditorLanguage lang,
              bool& in_block_comment,
              std::vector<HighlightSpan>& out) {
  out.clear();
  if (lang == EditorLanguage::PlainText || line.empty()) return;

  const size_t n = line.size();
  size_t i = 0;
  auto push = [&](size_t s, size_t len, TokenKind k) {
    if (len > 0) out.push_back(HighlightSpan{s, len, k});
  };
  auto consume_block = [&](size_t start, size_t body, std::string_view closer) -> bool {
    const size_t close = line.find(closer, body);
    if (close == std::string_view::npos) {
      push(start, n - start, TokenKind::Comment);
      in_block_comment = true;
      return true;
    }
    i = close + closer.size();
    push(start, i - start, TokenKind::Comment);
    in_block_comment = false;
    return false;
  };

  if (in_block_comment && consume_block(0, 0, lang == EditorLanguage::Lua ? "]]" : "*/")) return;

  while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
  if ((lang == EditorLanguage::C || lang == EditorLanguage::Cpp || lang == EditorLanguage::Assembly) &&
      i < n && line[i] == '#') {
    const size_t start = i++;
    while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
    const size_t word_start = i;
    while (i < n && is_ident_char(line[i])) ++i;
    const std::string_view dir = line.substr(word_start, i - word_start);
    const bool isAsmPreproc =
        (lang != EditorLanguage::Assembly) ||
        dir == "include" || dir == "define" || dir == "undef" || dir == "if" || dir == "ifdef" ||
        dir == "ifndef" || dir == "elif" || dir == "else" || dir == "endif" || dir == "pragma";
    if (isAsmPreproc) {
      push(start, i - start, TokenKind::Preprocessor);
      while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
      if (i < n && line[i] == '<') {
        const size_t ang = line.find('>', i + 1);
        if (ang != std::string_view::npos) {
          push(i, ang - i + 1, TokenKind::String);
          i = ang + 1;
        }
      }
    } else {
      push(start, n - start, TokenKind::Comment);
      return;
    }
  } else if (lang == EditorLanguage::Assembly && i < n && line[i] == '.') {
    const size_t start = i++;
    while (i < n && (is_ident_char(line[i]) || line[i] == '.')) ++i;
    push(start, i - start, TokenKind::Preprocessor);
  }

  const bool c_like_comments =
      (lang == EditorLanguage::C || lang == EditorLanguage::Cpp || lang == EditorLanguage::Assembly);
  while (i < n) {
    const char c = line[i];
    if (c == ' ' || c == '\t' || c == '\r') {
      ++i;
      continue;
    }
    if (c_like_comments && i + 1 < n && c == '/' && line[i + 1] == '/') {
      push(i, n - i, TokenKind::Comment);
      return;
    }
    if (c_like_comments && i + 1 < n && c == '/' && line[i + 1] == '*') {
      if (consume_block(i, i + 2, "*/")) return;
      continue;
    }
    if (lang == EditorLanguage::Fortran && c == '!') {
      push(i, n - i, TokenKind::Comment);
      return;
    }
    if (lang == EditorLanguage::Assembly && (c == ';' || c == '#')) {
      if (c == '#' && i + 1 < n && std::isdigit(static_cast<unsigned char>(line[i + 1])) != 0) {
        const size_t s = i++;
        while (i < n && (std::isalnum(static_cast<unsigned char>(line[i])) != 0 || line[i] == 'x'))
          ++i;
        push(s, i - s, TokenKind::Number);
        continue;
      }
      push(i, n - i, TokenKind::Comment);
      return;
    }
    if (lang == EditorLanguage::Lua && i + 1 < n && c == '-' && line[i + 1] == '-') {
      if (i + 3 < n && line[i + 2] == '[' && line[i + 3] == '[') {
        if (consume_block(i, i + 4, "]]")) return;
        continue;
      }
      push(i, n - i, TokenKind::Comment);
      return;
    }
    if (c == '"' || c == '\'') {
      const char q = c;
      const size_t s = i++;
      while (i < n) {
        if (line[i] == '\\' && i + 1 < n) {
          i += 2;
          continue;
        }
        if (line[i++] == q) break;
      }
      push(s, i - s, TokenKind::String);
      continue;
    }
    if (lang == EditorLanguage::Assembly && c == '%' && i + 1 < n && is_ident_char(line[i + 1])) {
      const size_t s = i++;
      while (i < n && is_ident_char(line[i])) ++i;
      push(s, i - s, TokenKind::Register);
      continue;
    }
    if (std::isdigit(static_cast<unsigned char>(c)) != 0 ||
        (lang == EditorLanguage::Assembly && c == '$' && i + 1 < n &&
         std::isdigit(static_cast<unsigned char>(line[i + 1])) != 0)) {
      const size_t s = i++;
      while (i < n && (std::isalnum(static_cast<unsigned char>(line[i])) != 0 || line[i] == '.' ||
                       line[i] == '\'' || line[i] == '_')) {
        ++i;
      }
      push(s, i - s, TokenKind::Number);
      continue;
    }
    if (is_ident_start(c)) {
      const size_t s = i++;
      while (i < n && is_ident_char(line[i])) ++i;
      const std::string_view w = line.substr(s, i - s);
      size_t lk = i;
      while (lk < n && (line[lk] == ' ' || line[lk] == '\t')) ++lk;
      const bool call = (lk < n && line[lk] == '(');
      if (lang == EditorLanguage::C || lang == EditorLanguage::Cpp) {
        if (in_sorted(kCppKeywords, w)) push(s, w.size(), TokenKind::Keyword);
        else if (in_sorted(kCTypes, w) || (w.size() > 2 && w.ends_with("_t")))
          push(s, w.size(), TokenKind::Type);
        else if (call) push(s, w.size(), TokenKind::Function);
      } else if (lang == EditorLanguage::Lua) {
        if (in_sorted(kLuaKeywords, w)) push(s, w.size(), TokenKind::Keyword);
        else if (call) push(s, w.size(), TokenKind::Function);
      } else if (lang == EditorLanguage::Fortran) {
        const std::string low = to_ascii_lower(w);
        if (in_sorted(kFortranKeywords, low)) push(s, w.size(), TokenKind::Keyword);
        else if (in_sorted(kFortranTypes, low)) push(s, w.size(), TokenKind::Type);
        else if (call) push(s, w.size(), TokenKind::Function);
      } else if (lang == EditorLanguage::Assembly) {
        const std::string low = to_ascii_lower(w);
        if (in_sorted(kAsmMnemonics, low)) push(s, w.size(), TokenKind::Keyword);
        else if (is_asm_register(w)) push(s, w.size(), TokenKind::Register);
      }
      continue;
    }
    if (std::string_view("+-*/=<>!&|^~:?").find(c) != std::string_view::npos)
      push(i, 1, TokenKind::Operator);
    ++i;
  }
}

[[nodiscard]] int utf8_to_u16(std::string_view utf8, size_t target_byte) noexcept {
  const size_t clamped = (std::min)(target_byte, utf8.size());
  size_t pos = 0;
  int u16 = 0;
  while (pos < utf8.size() && pos < clamped) {
    size_t next = 0;
    const uint32_t cp = core::editor::utf8::decode_next(utf8, pos, &next);
    if (next > clamped) break;
    u16 += (cp >= 0x10000u) ? 2 : 1;
    pos = next;
  }
  return u16;
}

}  // namespace

TreeSitterService::TreeSitterService(QObject* parent)
    : QObject(parent), m_worker([this](std::stop_token st) { worker_loop(st); }) {}

TreeSitterService::~TreeSitterService() {
  detach();
  m_worker.request_stop();
  m_cv.notify_all();
}

EditorLanguage TreeSitterService::detect_from_filename(std::string_view path) noexcept {
  const size_t slash = path.find_last_of("/\\");
  const std::string_view base = (slash == std::string_view::npos) ? path : path.substr(slash + 1);
  const size_t dot = base.rfind('.');
  if (dot == std::string_view::npos) return EditorLanguage::PlainText;
  const std::string_view ext = base.substr(dot);
  auto ieq = [&](std::string_view lit) noexcept {
    if (ext.size() != lit.size()) return false;
    for (size_t i = 0; i < ext.size(); ++i) {
      char c = ext[i];
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
      if (c != lit[i]) return false;
    }
    return true;
  };
  if (ieq(".c")) return EditorLanguage::C;
  if (ieq(".cpp") || ieq(".cxx") || ieq(".cc") || ieq(".c++") || ieq(".hpp") ||
      ieq(".hxx") || ieq(".hh") || ieq(".h") || ieq(".cu") || ieq(".cuh"))
    return EditorLanguage::Cpp;
  if (ieq(".f") || ieq(".for") || ieq(".f77") || ieq(".f90") || ieq(".f95") ||
      ieq(".f03") || ieq(".f08"))
    return EditorLanguage::Fortran;
  if (ieq(".lua")) return EditorLanguage::Lua;
  if (ieq(".s") || ieq(".asm") || ieq(".inc")) return EditorLanguage::Assembly;
  return EditorLanguage::PlainText;
}

void TreeSitterService::attach(core::editor::BufferEngine* buffer,
                               ui::editor::EditorViewport* viewport) {
  detach();
  m_buffer = buffer;
  m_viewport = viewport;
  m_appliedLineSpans.clear();
  m_sparseLineSpans.clear();
  if (m_viewport != nullptr && m_viewport->verticalScrollBar() != nullptr) {
    m_scrollConn = connect(m_viewport->verticalScrollBar(), &QScrollBar::valueChanged, this, [this]() {
      if (m_buffer != nullptr && m_largeFileMode.load(std::memory_order_acquire)) {
        enqueue_snapshot();
      }
    });
  }
  if (m_buffer != nullptr) {
    m_listenerId = m_buffer->add_change_listener(
        [this](const core::editor::BufferChangeEvent&) { enqueue_snapshot(); });
    enqueue_snapshot();
  }
}

void TreeSitterService::detach() {
  if (m_scrollConn) {
    QObject::disconnect(m_scrollConn);
    m_scrollConn = {};
  }
  if (m_buffer != nullptr && m_listenerId != 0) {
    (void)m_buffer->remove_change_listener(m_listenerId);
    m_listenerId = 0;
  }
  { std::scoped_lock lock(m_mutex); m_pendingJob.reset(); }
  m_buffer = nullptr;
  m_viewport = nullptr;
  m_appliedLineSpans.clear();
  m_sparseLineSpans.clear();
  m_largeFileMode.store(false, std::memory_order_release);
  m_lastAppliedRevision.store(UINT64_MAX, std::memory_order_release);
}

void TreeSitterService::set_large_file_threshold(size_t bytes) {
  if (m_largeFileThreshold == bytes) return;
  m_largeFileThreshold = bytes;
  if (m_buffer != nullptr) enqueue_snapshot();
}

void TreeSitterService::set_language(EditorLanguage language) {
  if (m_language == language) return;
  m_language = language;
  if (m_buffer != nullptr) enqueue_snapshot();
}

void TreeSitterService::set_syntax_palette(const SyntaxPalette& palette) {
  m_palette = palette;
  if (m_buffer != nullptr) enqueue_snapshot();
}

void TreeSitterService::rehighlight() {
  if (m_buffer != nullptr) enqueue_snapshot();
}

void TreeSitterService::set_worker_paused(bool paused) {
  {
    std::scoped_lock lock(m_mutex);
    m_workerPaused = paused;
  }
  if (!paused) m_cv.notify_one();
}

std::vector<HighlightSpan> TreeSitterService::spans_for_line(size_t line) const {
  if (m_largeFileMode.load(std::memory_order_acquire)) {
    const auto it = m_sparseLineSpans.find(line);
    return (it != m_sparseLineSpans.end()) ? it->second : std::vector<HighlightSpan>{};
  }
  return (line < m_appliedLineSpans.size()) ? m_appliedLineSpans[line] : std::vector<HighlightSpan>{};
}

void TreeSitterService::enqueue_snapshot() {
  if (m_buffer == nullptr) return;
  const uint64_t rev = m_buffer->revision();
  core::editor::PieceTable::Snapshot snap = m_buffer->snapshot();
  const size_t line_cnt = snap.line_count();
  const bool large = (snap.byte_length() >= m_largeFileThreshold);
  m_largeFileMode.store(large, std::memory_order_release);

  size_t winFirst = 0;
  size_t winLast = (line_cnt > 0) ? (line_cnt - 1) : 0;
  if (large && line_cnt > 0) {
    size_t visFirst = 0;
    size_t visLast = (std::min)(line_cnt - 1, size_t{200});
    if (m_viewport != nullptr) {
      visFirst = m_viewport->first_visible_line();
      visLast = (std::max)(visFirst + 120, m_viewport->last_visible_line());
    }
    winFirst = (visFirst > 64) ? (visFirst - 64) : 0;
    winLast = (std::min)(line_cnt - 1, visLast + 64);
  }

  const uint64_t req_seq = m_latestRequestSeq.fetch_add(1, std::memory_order_acq_rel) + 1;
  m_latestRequestedRevision.store(rev, std::memory_order_release);
  {
    std::scoped_lock lock(m_mutex);
    if (!m_pendingJob.has_value()) m_pendingJob.emplace();
    m_pendingJob->revision = rev;
    m_pendingJob->request_seq = req_seq;
    m_pendingJob->language = m_language;
    m_pendingJob->snapshot = std::move(snap);
    m_pendingJob->windowed = large;
    m_pendingJob->first_line = winFirst;
    m_pendingJob->last_line = winLast;
  }
  m_cv.notify_one();
}

void TreeSitterService::worker_loop(std::stop_token stop_token) {
  while (!stop_token.stop_requested()) {
    std::optional<ParseJob> job = std::nullopt;
    {
      std::unique_lock lock(m_mutex);
      m_cv.wait(lock, stop_token, [this]() { return !m_workerPaused && m_pendingJob.has_value(); });
      if (stop_token.stop_requested()) break;
      job = std::move(m_pendingJob);
      m_pendingJob.reset();
    }
    if (!job.has_value()) continue;

    const size_t line_cnt = job->snapshot.line_count();
    const size_t first_ln = (line_cnt > 0) ? (std::min)(job->first_line, line_cnt - 1) : 0;
    const size_t last_ln = (line_cnt > 0) ? (std::min)(job->last_line, line_cnt - 1) : 0;
    const size_t span_cnt = (line_cnt > 0 && last_ln >= first_ln) ? (last_ln - first_ln + 1) : 0;
    HighlightBatch batch = {job->revision, job->request_seq, job->language, first_ln, last_ln, {}};
    batch.line_spans.resize(span_cnt);
    bool in_block = false;
    for (size_t i = 0; i < span_cnt; ++i) {
      lex_line(job->snapshot.line_text(first_ln + i), job->language, in_block, batch.line_spans[i]);
    }

    m_completedParseCount.fetch_add(1, std::memory_order_relaxed);
    if (job->request_seq < m_latestRequestSeq.load(std::memory_order_acquire) ||
        job->revision < m_latestRequestedRevision.load(std::memory_order_acquire)) {
      continue;
    }

    QPointer<TreeSitterService> self(this);
    QMetaObject::invokeMethod(
        this,
        [self, b = std::move(batch)]() mutable {
          if (self != nullptr) self->apply_batch_on_ui_thread(std::move(b));
        },
        Qt::QueuedConnection);
  }
}

void TreeSitterService::apply_batch_on_ui_thread(HighlightBatch batch) {
  if (m_buffer == nullptr || batch.revision != m_buffer->revision() ||
      batch.language != m_language ||
      batch.request_seq < m_latestRequestSeq.load(std::memory_order_acquire)) {
    return;
  }
  const std::array<QColor, 9> colors = {
      m_palette.keyword,    m_palette.type,         m_palette.function,
      m_palette.string_lit, m_palette.number,       m_palette.comment,
      m_palette.preprocessor, m_palette.reg,        m_palette.op,
  };
  const bool large = m_largeFileMode.load(std::memory_order_acquire);
  const size_t docLineCount = m_buffer->line_count();
  if (large) {
    m_appliedLineSpans.clear();
    if (batch.revision != m_lastAppliedRevision.load(std::memory_order_acquire) ||
        m_sparseLineSpans.size() > 4096) {
      m_sparseLineSpans.clear();
    }
  } else {
    m_sparseLineSpans.clear();
    const size_t targetLines = (std::max)(docLineCount, batch.first_line + batch.line_spans.size());
    if (m_appliedLineSpans.size() != targetLines) {
      m_appliedLineSpans.resize(targetLines);
    }
  }
  for (size_t i = 0; i < batch.line_spans.size(); ++i) {
    const size_t ln = batch.first_line + i;
    if (large) {
      m_sparseLineSpans[ln] = batch.line_spans[i];
    } else {
      m_appliedLineSpans[ln] = batch.line_spans[i];
    }
    if (m_viewport != nullptr && ln < m_buffer->line_count()) {
      const std::string line_utf8 = m_buffer->line_text(ln);
      QList<QTextLayout::FormatRange> formats;
      formats.reserve(static_cast<qsizetype>(batch.line_spans[i].size()));
      for (const auto& sp : batch.line_spans[i]) {
        const int u16_s = utf8_to_u16(line_utf8, sp.byte_start);
        const int u16_e = utf8_to_u16(line_utf8, sp.byte_start + sp.byte_len);
        if (u16_e > u16_s) {
          QTextCharFormat fmt;
          fmt.setForeground(colors[static_cast<size_t>(sp.kind)]);
          if (sp.kind == TokenKind::Keyword) fmt.setFontWeight(QFont::DemiBold);
          formats.push_back(QTextLayout::FormatRange{u16_s, u16_e - u16_s, fmt});
        }
      }
      m_viewport->layout_cache().set_line_formats(ln, std::move(formats));
    }
  }
  if (m_viewport != nullptr) m_viewport->viewport()->update();
  m_lastAppliedRevision.store(batch.revision, std::memory_order_release);
  emit highlightBatchApplied(batch.revision, batch.first_line, batch.last_line);
}

}  // namespace gridlock::services::editor
