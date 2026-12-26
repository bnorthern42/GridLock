/**
 * @file TreeSitterService.cpp
 * @brief Asynchronous background syntax highlighting service with cluster-safe lexical fallback.
 */

#include "TreeSitterService.hpp"

#include "core/managers/ConfigManager.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QLibrary>
#include <QList>
#include <QLoggingCategory>
#include <QMetaObject>
#include <QScrollBar>
#include <QTextCharFormat>
#include <QTextLayout>

#if defined(GRIDLOCK_HAS_TREESITTER) && GRIDLOCK_HAS_TREESITTER
#include <tree_sitter/api.h>
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gridlock::services::editor {

namespace detail {

void lex_snapshot_range(const core::editor::PieceTable::Snapshot& snapshot,
                        EditorLanguage language,
                        size_t first_ln,
                        size_t span_cnt,
                        std::vector<std::vector<HighlightSpan>>& line_spans);

}  // namespace detail

namespace {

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

[[nodiscard]] QString normalize_dir_key(const QString& path) {
  const QString trimmed = path.trimmed();
  if (trimmed.isEmpty()) return {};
  const QFileInfo fi(trimmed);
  const QString canonical = fi.canonicalFilePath();
  QString clean = QDir::cleanPath(canonical.isEmpty() ? fi.absoluteFilePath() : canonical);
  while (clean.size() > 1 && clean.endsWith(QLatin1Char('/'))) clean.chop(1);
  return clean;
}

[[nodiscard]] bool is_path_inside_root(const QString& candidateClean, const QString& rootClean) {
  if (candidateClean.isEmpty() || rootClean.isEmpty()) return false;
  if (candidateClean == rootClean) return true;
  if (rootClean == QLatin1String("/")) return candidateClean.startsWith(QLatin1Char('/'));
  return candidateClean.startsWith(rootClean + QLatin1Char('/'));
}

#if defined(GRIDLOCK_HAS_TREESITTER) && GRIDLOCK_HAS_TREESITTER
[[nodiscard]] std::optional<TokenKind> map_ts_capture_to_token_kind(std::string_view captureName) noexcept {
  auto starts = [&](std::string_view prefix) noexcept {
    return captureName == prefix ||
           (captureName.size() > prefix.size() &&
            captureName.substr(0, prefix.size()) == prefix &&
            captureName[prefix.size()] == '.');
  };
  if (starts("comment")) return TokenKind::Comment;
  if (starts("string") || starts("character") || starts("escape")) return TokenKind::String;
  if (starts("number") || starts("float") || starts("boolean") || starts("constant.builtin")) {
    return TokenKind::Number;
  }
  if (starts("keyword") || starts("conditional") || starts("repeat") ||
      starts("include") || starts("storageclass")) {
    return TokenKind::Keyword;
  }
  if (starts("type") || starts("constructor")) return TokenKind::Type;
  if (starts("function") || starts("method")) return TokenKind::Function;
  if (starts("preproc") || starts("attribute") || starts("macro") || starts("constant.macro")) {
    return TokenKind::Preprocessor;
  }
  if (starts("operator") || starts("punctuation")) return TokenKind::Operator;
  return std::nullopt;
}

struct CachedTsGrammar {
  std::unique_ptr<QLibrary> library;
  const TSLanguage* language = nullptr;
};

[[nodiscard]] const TSLanguage* load_treesitter_language(const QString& grammarPath,
                                                         std::string_view langId) {
  static std::mutex cacheMu;
  static std::unordered_map<std::string, CachedTsGrammar> cache;

  const std::string key = grammarPath.toStdString() + "|" + std::string(langId);
  std::scoped_lock lock(cacheMu);
  if (const auto it = cache.find(key); it != cache.end()) {
    return it->second.language;
  }

  auto lib = std::make_unique<QLibrary>(grammarPath);
  if (!lib->load()) {
    qWarning() << "TreeSitterService: failed to load grammar" << grammarPath << ":" << lib->errorString();
    cache.emplace(key, CachedTsGrammar{nullptr, nullptr});
    return nullptr;
  }

  using TsLangFn = const TSLanguage* (*)();
  const std::string symName = "tree_sitter_" + std::string(langId);
  auto fn = reinterpret_cast<TsLangFn>(lib->resolve(symName.c_str()));
  if (fn == nullptr) {
    qWarning() << "TreeSitterService: grammar" << grammarPath
               << "missing entry point" << QString::fromStdString(symName);
    lib->unload();
    cache.emplace(key, CachedTsGrammar{nullptr, nullptr});
    return nullptr;
  }

  const TSLanguage* lang = fn();
  if (lang == nullptr) {
    lib->unload();
    cache.emplace(key, CachedTsGrammar{nullptr, nullptr});
    return nullptr;
  }

  cache.emplace(key, CachedTsGrammar{std::move(lib), lang});
  return lang;
}

[[nodiscard]] bool highlight_snapshot_with_treesitter(
    const core::editor::PieceTable::Snapshot& snapshot,
    EditorLanguage language,
    const core::TreeSitterConfig& cfg,
    size_t first_ln,
    size_t span_cnt,
    std::vector<std::vector<HighlightSpan>>& line_spans) {
  if (span_cnt == 0) return true;
  const QString grammarPath = TreeSitterService::resolve_grammar_path(language, cfg);
  if (grammarPath.isEmpty()) return false;

  const QString queryPath = TreeSitterService::resolve_highlights_query_path(language, cfg);
  if (queryPath.isEmpty()) return false;

  QFile qf(queryPath);
  if (!qf.open(QIODevice::ReadOnly)) return false;
  const QByteArray queryBytes = qf.readAll();
  if (queryBytes.isEmpty()) return false;

  const TSLanguage* tsLang = load_treesitter_language(grammarPath, TreeSitterService::language_id(language));
  if (tsLang == nullptr) return false;

  const std::string fullText = snapshot.slice(0, snapshot.byte_length());
  if (fullText.size() > static_cast<size_t>(UINT32_MAX)) return false;

  TSParser* parser = ts_parser_new();
  if (parser == nullptr) return false;
  struct ParserGuard { TSParser* p; ~ParserGuard() { if (p) ts_parser_delete(p); } } pGuard{parser};

  if (!ts_parser_set_language(parser, tsLang)) return false;
  TSTree* tree = ts_parser_parse_string(parser, nullptr, fullText.data(), static_cast<uint32_t>(fullText.size()));
  if (tree == nullptr) return false;
  struct TreeGuard { TSTree* t; ~TreeGuard() { if (t) ts_tree_delete(t); } } tGuard{tree};

  uint32_t errOffset = 0;
  TSQueryError errType = TSQueryErrorNone;
  TSQuery* query = ts_query_new(tsLang, queryBytes.constData(), static_cast<uint32_t>(queryBytes.size()),
                                &errOffset, &errType);
  if (query == nullptr) {
    qWarning() << "TreeSitterService: invalid highlights query" << queryPath
               << "at offset" << errOffset << "err" << static_cast<int>(errType);
    return false;
  }
  struct QueryGuard { TSQuery* q; ~QueryGuard() { if (q) ts_query_delete(q); } } qGuard{query};

  TSQueryCursor* cursor = ts_query_cursor_new();
  if (cursor == nullptr) return false;
  struct CursorGuard { TSQueryCursor* c; ~CursorGuard() { if (c) ts_query_cursor_delete(c); } } cGuard{cursor};

  // Precompute UTF-8 byte start offsets for lines in [first_ln, first_ln + span_cnt).
  std::vector<size_t> lineStarts(span_cnt, 0);
  std::vector<size_t> lineLens(span_cnt, 0);
  for (size_t i = 0; i < span_cnt; ++i) {
    const auto range = snapshot.line_range(first_ln + i);
    lineStarts[i] = range.start_byte;
    lineLens[i] = (range.content_end_byte >= range.start_byte)
                      ? (range.content_end_byte - range.start_byte)
                      : 0;
  }
  const uint32_t winStartByte = static_cast<uint32_t>(lineStarts.front());
  const uint32_t winEndByte = static_cast<uint32_t>(lineStarts.back() + lineLens.back());
  ts_query_cursor_set_byte_range(cursor, winStartByte, winEndByte);
  ts_query_cursor_exec(cursor, query, ts_tree_root_node(tree));

  TSQueryMatch match;
  uint32_t captureIdx = 0;
  while (ts_query_cursor_next_capture(cursor, &match, &captureIdx)) {
    const TSQueryCapture& cap = match.captures[captureIdx];
    uint32_t nameLen = 0;
    const char* namePtr = ts_query_capture_name_for_id(query, cap.index, &nameLen);
    if (namePtr == nullptr || nameLen == 0) continue;
    const auto tokKind = map_ts_capture_to_token_kind(std::string_view(namePtr, nameLen));
    if (!tokKind.has_value()) continue;

    const size_t nodeStart = ts_node_start_byte(cap.node);
    const size_t nodeEnd = ts_node_end_byte(cap.node);
    if (nodeEnd <= nodeStart || nodeEnd <= winStartByte || nodeStart >= winEndByte) continue;

    // Locate first overlapping line via upper_bound.
    auto it = std::upper_bound(lineStarts.begin(), lineStarts.end(), nodeStart);
    size_t idx = (it == lineStarts.begin()) ? 0 : static_cast<size_t>((it - lineStarts.begin()) - 1);
    for (; idx < span_cnt; ++idx) {
      const size_t ls = lineStarts[idx];
      const size_t le = ls + lineLens[idx];
      if (ls >= nodeEnd) break;
      const size_t segStart = (std::max)(nodeStart, ls);
      const size_t segEnd = (std::min)(nodeEnd, le);
      if (segEnd > segStart) {
        line_spans[idx].push_back(HighlightSpan{segStart - ls, segEnd - segStart, *tokKind, HighlightStyle::None});
      }
    }
  }
  for (auto& spans : line_spans) {
    std::sort(spans.begin(), spans.end(), [](const HighlightSpan& a, const HighlightSpan& b) {
      return a.byte_start < b.byte_start;
    });
  }
  return true;
}
#endif

}  // namespace

TreeSitterService::TreeSitterService(QObject* parent)
    : QObject(parent),
      m_tsConfig(core::ConfigManager::instance().treeSitterConfig()),
      m_worker([this](std::stop_token st) { worker_loop(st); }) {
  core::ConfigManager::instance().registerTreeSitterConfigListener(
      this, [this](const core::TreeSitterConfig& cfg) { set_treesitter_config(cfg); });
}

TreeSitterService::~TreeSitterService() {
  detach();
  m_worker.request_stop();
  m_cv.notify_all();
}

std::string_view TreeSitterService::language_id(EditorLanguage lang) noexcept {
  switch (lang) {
    case EditorLanguage::C: return "c";
    case EditorLanguage::Cpp: return "cpp";
    case EditorLanguage::Fortran: return "fortran";
    case EditorLanguage::Lua: return "lua";
    case EditorLanguage::Assembly: return "assembly";
    case EditorLanguage::Nasm: return "nasm";
    case EditorLanguage::Markdown: return "markdown";
    case EditorLanguage::Odin: return "odin";
    case EditorLanguage::Zig: return "zig";
    case EditorLanguage::Rust: return "rust";
    case EditorLanguage::Toml: return "toml";
    case EditorLanguage::Yaml: return "yaml";
    case EditorLanguage::Csv: return "csv";
    case EditorLanguage::PlainText:
    default: return "plaintext";
  }
}

EditorLanguage TreeSitterService::language_from_id(std::string_view id) noexcept {
  auto ieq = [&](std::string_view lit) noexcept {
    if (id.size() != lit.size()) return false;
    for (size_t i = 0; i < id.size(); ++i) {
      char c = id[i];
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
      if (c != lit[i]) return false;
    }
    return true;
  };
  if (ieq("c")) return EditorLanguage::C;
  if (ieq("cpp") || ieq("c++")) return EditorLanguage::Cpp;
  if (ieq("fortran")) return EditorLanguage::Fortran;
  if (ieq("lua")) return EditorLanguage::Lua;
  if (ieq("assembly") || ieq("asm")) return EditorLanguage::Assembly;
  if (ieq("nasm")) return EditorLanguage::Nasm;
  if (ieq("markdown") || ieq("md")) return EditorLanguage::Markdown;
  if (ieq("odin")) return EditorLanguage::Odin;
  if (ieq("zig")) return EditorLanguage::Zig;
  if (ieq("rust") || ieq("rs")) return EditorLanguage::Rust;
  if (ieq("toml")) return EditorLanguage::Toml;
  if (ieq("yaml") || ieq("yml")) return EditorLanguage::Yaml;
  if (ieq("csv") || ieq("tsv")) return EditorLanguage::Csv;
  return EditorLanguage::PlainText;
}

EditorLanguage TreeSitterService::detect_from_filename(std::string_view path,
                                                       const core::TreeSitterConfig* cfg) noexcept {
  if (cfg != nullptr && !cfg->languageOverrides.isEmpty()) {
    const QString mapped = cfg->languageIdForPath(QString::fromUtf8(path.data(), static_cast<qsizetype>(path.size())));
    if (!mapped.isEmpty()) {
      const EditorLanguage resolved = language_from_id(mapped.toStdString());
      if (resolved != EditorLanguage::PlainText) return resolved;
    }
  }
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
  if (ieq(".nasm")) return EditorLanguage::Nasm;
  if (ieq(".md") || ieq(".markdown") || ieq(".mdx") || ieq(".mkd")) return EditorLanguage::Markdown;
  if (ieq(".odin")) return EditorLanguage::Odin;
  if (ieq(".zig") || ieq(".zon")) return EditorLanguage::Zig;
  if (ieq(".rs")) return EditorLanguage::Rust;
  if (ieq(".toml")) return EditorLanguage::Toml;
  if (ieq(".yaml") || ieq(".yml")) return EditorLanguage::Yaml;
  if (ieq(".csv") || ieq(".tsv")) return EditorLanguage::Csv;
  return EditorLanguage::PlainText;
}

std::string_view TreeSitterService::language_display_name(EditorLanguage lang) noexcept {
  switch (lang) {
    case EditorLanguage::C: return "C";
    case EditorLanguage::Cpp: return "C++";
    case EditorLanguage::Fortran: return "Fortran";
    case EditorLanguage::Lua: return "Lua";
    case EditorLanguage::Assembly: return "Assembly";
    case EditorLanguage::Nasm: return "NASM";
    case EditorLanguage::Markdown: return "Markdown";
    case EditorLanguage::Odin: return "Odin";
    case EditorLanguage::Zig: return "Zig";
    case EditorLanguage::Rust: return "Rust";
    case EditorLanguage::Toml: return "TOML";
    case EditorLanguage::Yaml: return "YAML";
    case EditorLanguage::Csv: return "CSV / TSV";
    case EditorLanguage::PlainText:
    default: return "Plain Text";
  }
}

std::string_view TreeSitterService::backend_name(TreeSitterBackend backend) noexcept {
  switch (backend) {
    case TreeSitterBackend::TreeSitter: return "TreeSitter";
    case TreeSitterBackend::Plain: return "Plain";
    case TreeSitterBackend::BuiltInLexer:
    default: return "BuiltInLexer";
  }
}

bool TreeSitterService::is_grammar_path_trusted(const QString& grammarPath,
                                                const QString& workspaceRoot,
                                                bool workspaceTrusted) noexcept {
  const QString trimmed = grammarPath.trimmed();
  if (trimmed.isEmpty()) return false;
  if (workspaceTrusted || workspaceRoot.trimmed().isEmpty()) return true;

  const QString wsClean = normalize_dir_key(workspaceRoot);
  if (wsClean.isEmpty()) return true;

  const QFileInfo fi(trimmed);
  const QString absClean = QDir::cleanPath(fi.absoluteFilePath());
  const QString canon = fi.canonicalFilePath();
  const QString canonClean = canon.isEmpty() ? absClean : QDir::cleanPath(canon);
  if (is_path_inside_root(absClean, wsClean) || is_path_inside_root(canonClean, wsClean)) {
    return false;
  }
  return true;
}

QString TreeSitterService::resolve_grammar_path(EditorLanguage lang,
                                                const core::TreeSitterConfig& cfg,
                                                const QString& workspaceRoot,
                                                std::optional<bool> workspaceTrustedOverride) {
  if (lang == EditorLanguage::PlainText) return {};
  const std::string_view lid = language_id(lang);
  const QString qid = QString::fromLatin1(lid.data(), static_cast<qsizetype>(lid.size()));
  const auto lc = cfg.effectiveLanguageConfig(qid);

  const QString effectiveWsRoot = workspaceRoot.trimmed().isEmpty()
                                      ? core::ConfigManager::instance().workspacePath()
                                      : workspaceRoot.trimmed();
  const bool effectiveTrusted = workspaceTrustedOverride.has_value()
                                    ? *workspaceTrustedOverride
                                    : (effectiveWsRoot.isEmpty() ||
                                       core::ConfigManager::instance().isWorkspaceTrusted(effectiveWsRoot));

  auto acceptCandidate = [&](const QString& rawCandidate) -> QString {
    const QString trimmed = rawCandidate.trimmed();
    if (trimmed.isEmpty()) return {};
    const QFileInfo fi(trimmed);
    if (!fi.exists() || !fi.isFile()) return {};
    if (!is_grammar_path_trusted(trimmed, effectiveWsRoot, effectiveTrusted)) {
      qWarning() << "TreeSitterService: refusing to load grammar shared library from untrusted workspace:"
                 << trimmed;
      return {};
    }
    const QString canon = fi.canonicalFilePath();
    return canon.isEmpty() ? fi.absoluteFilePath() : canon;
  };

  if (!lc.grammarPath.isEmpty()) {
    return acceptCandidate(lc.grammarPath);
  }

  const QStringList candidateNames = {
      QStringLiteral("libtree-sitter-%1.so").arg(qid),
      QStringLiteral("tree-sitter-%1.so").arg(qid),
      QStringLiteral("%1.so").arg(qid),
      QStringLiteral("libtree-sitter-%1.dylib").arg(qid),
      QStringLiteral("libtree-sitter-%1.dll").arg(qid),
  };
  for (const QString& dirPath : cfg.grammarDirs) {
    const QString trimmedDir = dirPath.trimmed();
    if (trimmedDir.isEmpty()) continue;
    const QDir dir(trimmedDir);
    if (!dir.exists()) continue;
    for (const QString& name : candidateNames) {
      if (const QString resolved = acceptCandidate(dir.filePath(name)); !resolved.isEmpty()) {
        return resolved;
      }
    }
    const QStringList versioned = dir.entryList(
        {QStringLiteral("libtree-sitter-%1.so.*").arg(qid)}, QDir::Files, QDir::Name);
    for (const QString& name : versioned) {
      if (const QString resolved = acceptCandidate(dir.filePath(name)); !resolved.isEmpty()) {
        return resolved;
      }
    }
  }
  return {};
}

QString TreeSitterService::resolve_highlights_query_path(EditorLanguage lang,
                                                         const core::TreeSitterConfig& cfg) {
  if (lang == EditorLanguage::PlainText) return {};
  const std::string_view lid = language_id(lang);
  const QString qid = QString::fromLatin1(lid.data(), static_cast<qsizetype>(lid.size()));
  const auto lc = cfg.effectiveLanguageConfig(qid);

  auto tryFile = [](const QString& p) -> QString {
    const QFileInfo fi(p);
    return (fi.exists() && fi.isFile()) ? fi.absoluteFilePath() : QString();
  };

  if (!lc.queryDir.isEmpty()) {
    const QDir qd(lc.queryDir);
    if (const QString p = tryFile(qd.filePath(QStringLiteral("highlights.scm"))); !p.isEmpty()) return p;
    if (const QString p = tryFile(qd.filePath(qid + QStringLiteral("/highlights.scm"))); !p.isEmpty()) return p;
  }
  for (const QString& dirPath : cfg.grammarDirs) {
    if (dirPath.trimmed().isEmpty()) continue;
    const QDir dir(dirPath.trimmed());
    if (const QString p = tryFile(dir.filePath(QStringLiteral("queries/%1/highlights.scm").arg(qid))); !p.isEmpty()) {
      return p;
    }
    if (const QString p = tryFile(dir.filePath(QStringLiteral("%1/highlights.scm").arg(qid))); !p.isEmpty()) {
      return p;
    }
  }
  return {};
}

bool TreeSitterService::is_grammar_available(EditorLanguage lang,
                                             const core::TreeSitterConfig& cfg) noexcept {
#if defined(GRIDLOCK_HAS_TREESITTER) && GRIDLOCK_HAS_TREESITTER
  if (lang == EditorLanguage::PlainText) return false;
  try {
    return !resolve_grammar_path(lang, cfg).isEmpty() &&
           !resolve_highlights_query_path(lang, cfg).isEmpty();
  } catch (...) {
    return false;
  }
#else
  (void)lang;
  (void)cfg;
  return false;
#endif
}

std::vector<core::editor::FoldSpan> TreeSitterService::extractFoldSpans() const {
  if (!m_buffer) return {};
  const std::string_view lid = language_id(m_language);
  const QString qid = QString::fromLatin1(lid.data(), static_cast<qsizetype>(lid.size()));
  if (!m_tsConfig.effectiveFoldsEnabled(qid) ||
      m_tsConfig.exceedsMaxFileSize(m_buffer->piece_table().byte_length())) {
    return {};
  }
  return extractFoldSpans(m_buffer->piece_table(), m_language);
}

void TreeSitterService::attach(core::editor::BufferEngine* buffer,
                               ui::editor::EditorViewport* viewport) {
  detach();
  m_buffer = buffer;
  m_viewport = viewport;
  m_appliedLineSpans.clear();
  m_sparseLineSpans.clear();
  if (m_viewport != nullptr) {
    m_viewport->set_prefer_lsp_semantic(m_tsConfig.preferLspSemantic);
    const QPointer<TreeSitterService> selfGuard(this);
    m_viewport->set_sticky_scope_extractor(
        [selfGuard](const core::editor::PieceTable& pt) {
          return selfGuard ? TreeSitterService::extractScopes(pt, selfGuard->m_language)
                           : core::editor::StickyScopeResolver::extract_scopes(pt);
        });
  }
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
  if (m_viewport != nullptr) {
    m_viewport->set_sticky_scope_extractor({});
  }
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
  if (m_viewport != nullptr) {
    const QPointer<TreeSitterService> selfGuard(this);
    m_viewport->set_sticky_scope_extractor(
        [selfGuard](const core::editor::PieceTable& pt) {
          return selfGuard ? TreeSitterService::extractScopes(pt, selfGuard->m_language)
                           : core::editor::StickyScopeResolver::extract_scopes(pt);
        });
  }
  if (m_buffer != nullptr) enqueue_snapshot();
}

void TreeSitterService::set_syntax_palette(const SyntaxPalette& palette) {
  m_palette = palette;
  if (m_buffer != nullptr) enqueue_snapshot();
}

void TreeSitterService::set_treesitter_config(const core::TreeSitterConfig& cfg) {
  m_tsConfig = cfg;
  if (m_viewport != nullptr) {
    m_viewport->set_prefer_lsp_semantic(m_tsConfig.preferLspSemantic);
    const QPointer<TreeSitterService> selfGuard(this);
    m_viewport->set_sticky_scope_extractor(
        [selfGuard](const core::editor::PieceTable& pt) {
          return selfGuard ? TreeSitterService::extractScopes(pt, selfGuard->m_language)
                           : core::editor::StickyScopeResolver::extract_scopes(pt);
        });
  }
  if (m_buffer != nullptr) enqueue_snapshot();
}

void TreeSitterService::rehighlight() {
  if (m_buffer != nullptr && !m_externalProviderActive.load(std::memory_order_acquire)) {
    enqueue_snapshot();
  }
}

void TreeSitterService::set_external_provider_active(bool active) {
  const bool prev = m_externalProviderActive.exchange(active, std::memory_order_acq_rel);
  if (prev == active) return;
  if (active) {
    m_latestRequestSeq.fetch_add(1, std::memory_order_acq_rel);
    std::scoped_lock lock(m_mutex);
    m_pendingJob.reset();
  } else if (m_buffer != nullptr) {
    enqueue_snapshot();
  }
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
  if (m_buffer == nullptr || m_externalProviderActive.load(std::memory_order_acquire)) return;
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
    m_pendingJob->ts_config = m_tsConfig;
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
    const std::string_view lid = language_id(job->language);
    const QString qid = QString::fromLatin1(lid.data(), static_cast<qsizetype>(lid.size()));
    const bool grammarAvail = is_grammar_available(job->language, job->ts_config);
    core::TreeSitterHighlightMode mode =
        (job->language == EditorLanguage::PlainText)
            ? core::TreeSitterHighlightMode::Plain
            : job->ts_config.resolveHighlightMode(qid, job->snapshot.byte_length(), grammarAvail);
    TreeSitterBackend usedBackend = TreeSitterBackend::Plain;

    HighlightBatch batch = {
        job->revision, job->request_seq, job->language, mode, usedBackend, first_ln, last_ln, {}};
    batch.line_spans.resize(span_cnt);
    if (mode == core::TreeSitterHighlightMode::TreeSitter) {
#if defined(GRIDLOCK_HAS_TREESITTER) && GRIDLOCK_HAS_TREESITTER
      if (highlight_snapshot_with_treesitter(job->snapshot, job->language, job->ts_config,
                                             first_ln, span_cnt, batch.line_spans)) {
        usedBackend = TreeSitterBackend::TreeSitter;
      } else {
        for (auto& ls : batch.line_spans) ls.clear();
        const bool fallbackToLexer =
            core::TreeSitterConfig::normalizeOnMissingGrammar(job->ts_config.onMissingGrammar) !=
            QLatin1String("plain");
        if (fallbackToLexer) {
          mode = core::TreeSitterHighlightMode::LexicalFallback;
          detail::lex_snapshot_range(job->snapshot, job->language, first_ln, span_cnt, batch.line_spans);
          usedBackend = TreeSitterBackend::BuiltInLexer;
        } else {
          mode = core::TreeSitterHighlightMode::Plain;
          usedBackend = TreeSitterBackend::Plain;
        }
      }
#else
      mode = (core::TreeSitterConfig::normalizeOnMissingGrammar(job->ts_config.onMissingGrammar) ==
              QLatin1String("plain"))
                 ? core::TreeSitterHighlightMode::Plain
                 : core::TreeSitterHighlightMode::LexicalFallback;
      if (mode == core::TreeSitterHighlightMode::LexicalFallback) {
        detail::lex_snapshot_range(job->snapshot, job->language, first_ln, span_cnt, batch.line_spans);
        usedBackend = TreeSitterBackend::BuiltInLexer;
      }
#endif
    } else if (mode == core::TreeSitterHighlightMode::LexicalFallback) {
      detail::lex_snapshot_range(job->snapshot, job->language, first_ln, span_cnt, batch.line_spans);
      usedBackend = TreeSitterBackend::BuiltInLexer;
    }
    batch.highlight_mode = mode;
    batch.backend = usedBackend;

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
  if (m_buffer == nullptr || m_externalProviderActive.load(std::memory_order_acquire) ||
      batch.revision != m_buffer->revision() ||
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
          if (sp.style_flags & HighlightStyle::Bold) {
            fmt.setFontWeight(QFont::Bold);
          } else if (sp.kind == TokenKind::Keyword) {
            fmt.setFontWeight(QFont::DemiBold);
          }
          if (sp.style_flags & HighlightStyle::Italic) fmt.setFontItalic(true);
          if (sp.style_flags & HighlightStyle::Underline) fmt.setFontUnderline(true);
          if (sp.style_flags & HighlightStyle::StrikeOut) fmt.setFontStrikeOut(true);
          formats.push_back(QTextLayout::FormatRange{u16_s, u16_e - u16_s, fmt});
        }
      }
      m_viewport->layout_cache().set_line_formats(ln, std::move(formats));
    }
  }
  if (m_viewport != nullptr) m_viewport->viewport()->update();
  m_lastHighlightMode.store(static_cast<uint8_t>(batch.highlight_mode), std::memory_order_release);
  m_lastBackend.store(static_cast<uint8_t>(batch.backend), std::memory_order_release);
  m_lastAppliedRevision.store(batch.revision, std::memory_order_release);
  emit highlightBatchApplied(batch.revision, batch.first_line, batch.last_line);
}

}  // namespace gridlock::services::editor
