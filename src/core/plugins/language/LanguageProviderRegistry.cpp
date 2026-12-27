/**
 * @file LanguageProviderRegistry.cpp
 * @brief Implementation of ABI v2.2 `gridlock_lang_api_t` with strict trust, bounds, cycle, and unload guards.
 */

#include "LanguageProviderRegistry.hpp"

#include "../PluginHostBridge.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <exception>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <QDebug>

namespace gridlock::core::plugins {

namespace {

[[nodiscard]] bool isUtf8ContinuationByte(unsigned char b) noexcept {
  return (b & 0xC0u) == 0x80u;
}

/// @brief Aligns `[start, end)` to valid UTF-8 codepoint boundaries within `text`.
[[nodiscard]] bool alignUtf8Span(std::string_view text, uint32_t& start, uint32_t& end) noexcept {
  const size_t n = text.size();
  if (n == 0u || start >= end || start >= n) return false;
  if (end > n) end = static_cast<uint32_t>(n);

  while (start > 0u && isUtf8ContinuationByte(static_cast<unsigned char>(text[start]))) {
    --start;
  }
  while (end < n && isUtf8ContinuationByte(static_cast<unsigned char>(text[end]))) {
    ++end;
  }
  if (end > n) end = static_cast<uint32_t>(n);
  return start < end;
}

[[nodiscard]] size_t countUtf8Lines(std::string_view text) noexcept {
  if (text.empty()) return 0u;
  size_t lines = 1u;
  for (char c : text) {
    if (c == '\n') ++lines;
  }
  return lines;
}

[[nodiscard]] core::editor::FoldSpanKind mapFoldKind(uint16_t rawKind) noexcept {
  switch (rawKind) {
    case GRIDLOCK_FOLD_HEADING: return core::editor::FoldSpanKind::Region;
    case GRIDLOCK_FOLD_BLOCK: return core::editor::FoldSpanKind::Block;
    case GRIDLOCK_FOLD_DRAWER: return core::editor::FoldSpanKind::Region;
    case GRIDLOCK_FOLD_COMMENT: return core::editor::FoldSpanKind::Comment;
    case GRIDLOCK_FOLD_TABLE: return core::editor::FoldSpanKind::Block;
    case GRIDLOCK_FOLD_REGION:
    default: return core::editor::FoldSpanKind::Region;
  }
}

[[nodiscard]] QString normalizeExtEntry(const char* raw) {
  if (raw == nullptr) return {};
  QString s = QString::fromUtf8(raw).trimmed().toLower();
  if (s.isEmpty()) return {};
  if (!s.startsWith(QLatin1Char('.'))) s.prepend(QLatin1Char('.'));
  if (s.size() <= 1) return {};
  return s;
}

[[nodiscard]] QString normalizeLangIdEntry(const char* raw) {
  if (raw == nullptr) return {};
  return QString::fromUtf8(raw).trimmed().toLower();
}

void invokeDestroySafe(gridlock_lang_user_data_destroy_fn_t fn, void* userData, const QString& id) noexcept {
  if (fn == nullptr) return;
  try {
    fn(userData);
  } catch (const std::exception& e) {
    qWarning() << "[LanguageProviderRegistry] Exception in destroy_user_data for" << id << ":" << e.what();
  } catch (...) {
    qWarning() << "[LanguageProviderRegistry] Unknown exception in destroy_user_data for" << id;
  }
}

struct DocumentSinkCollector {
  std::string_view text;
  size_t lineCount = 0u;
  PluginDocumentDataResult* out = nullptr;
  std::vector<core::editor::FoldSpan> rawFolds;
};

GridLockStatus GRIDLOCK_CALL sinkEmitSpans(void* sinkCtx,
                                           const gridlock_highlight_span_t* spans,
                                           size_t count) noexcept {
  auto* col = static_cast<DocumentSinkCollector*>(sinkCtx);
  if (col == nullptr || col->out == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
  if (count == 0u) return GRIDLOCK_OK;
  if (spans == nullptr) return GRIDLOCK_ERR_INVALID_ARG;

  constexpr uint16_t kKnownFlags = static_cast<uint16_t>(
      GRIDLOCK_SPAN_FLAG_BOLD | GRIDLOCK_SPAN_FLAG_ITALIC |
      GRIDLOCK_SPAN_FLAG_UNDERLINE | GRIDLOCK_SPAN_FLAG_STRIKE);
  try {
    for (size_t i = 0; i < count; ++i) {
      if (col->out->spans.size() >= GRIDLOCK_LANG_MAX_SPANS_PER_DOC) {
        col->out->spansTruncated = true;
        break;
      }
      uint32_t s = spans[i].start_byte;
      uint32_t e = spans[i].end_byte;
      if (!alignUtf8Span(col->text, s, e)) continue;
      const uint16_t kind = (spans[i].token_kind <= GRIDLOCK_SEM_DIAG_INFO)
                                ? spans[i].token_kind
                                : static_cast<uint16_t>(GRIDLOCK_SEM_PLAIN);
      const uint16_t flags = static_cast<uint16_t>(spans[i].flags & kKnownFlags);
      col->out->spans.push_back(PluginHighlightSpan{s, e, kind, flags});
    }
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL sinkEmitInjections(void* sinkCtx,
                                                const gridlock_injection_span_t* injections,
                                                size_t count) noexcept {
  auto* col = static_cast<DocumentSinkCollector*>(sinkCtx);
  if (col == nullptr || col->out == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
  if (count == 0u) return GRIDLOCK_OK;
  if (injections == nullptr) return GRIDLOCK_ERR_INVALID_ARG;

  try {
    for (size_t i = 0; i < count; ++i) {
      if (col->out->injections.size() >= GRIDLOCK_LANG_MAX_INJECTIONS_PER_DOC) {
        col->out->injectionsTruncated = true;
        break;
      }
      if (injections[i].lang_id_utf8 == nullptr || injections[i].lang_id_utf8[0] == '\0') continue;
      uint32_t s = injections[i].start_byte;
      uint32_t e = injections[i].end_byte;
      if (!alignUtf8Span(col->text, s, e)) continue;
      std::string lang(injections[i].lang_id_utf8);
      for (char& ch : lang) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
      }
      if (lang.empty()) continue;
      col->out->injections.push_back(PluginInjectionSpan{s, e, std::move(lang)});
    }
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL sinkEmitFolds(void* sinkCtx,
                                           const gridlock_fold_range_t* folds,
                                           size_t count) noexcept {
  auto* col = static_cast<DocumentSinkCollector*>(sinkCtx);
  if (col == nullptr || col->out == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
  if (count == 0u) return GRIDLOCK_OK;
  if (folds == nullptr) return GRIDLOCK_ERR_INVALID_ARG;

  try {
    for (size_t i = 0; i < count; ++i) {
      if (col->rawFolds.size() >= GRIDLOCK_LANG_MAX_FOLDS_PER_DOC) {
        col->out->foldsTruncated = true;
        break;
      }
      const uint32_t s = folds[i].start_line;
      const uint32_t e = folds[i].end_line;
      if (col->lineCount == 0u || s >= col->lineCount || e <= s || e >= col->lineCount) {
        continue;
      }
      col->rawFolds.push_back(core::editor::FoldSpan{
          .start_line = s,
          .end_line = e,
          .depth = 0u,
          .kind = mapFoldKind(folds[i].kind),
          .collapsed = (folds[i].flags & GRIDLOCK_FOLD_FLAG_DEFAULT_COLLAPSED) != 0u,
      });
    }
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

struct RawOutlineRecord {
  int32_t rawParentIndex = -1;
  uint16_t level = 0u;
  uint16_t kind = GRIDLOCK_OUTLINE_OTHER;
  uint32_t startLine = 0u;
  uint32_t endLine = 0u;
  uint32_t selectionLine = 0u;
  QString label;
  QString detail;
};

struct OutlineSinkCollector {
  size_t lineCount = 0u;
  bool* truncated = nullptr;
  std::vector<RawOutlineRecord> raw;
};

GridLockStatus GRIDLOCK_CALL sinkEmitOutlineEntries(void* sinkCtx,
                                                    const gridlock_outline_entry_t* entries,
                                                    size_t count) noexcept {
  auto* col = static_cast<OutlineSinkCollector*>(sinkCtx);
  if (col == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
  if (count == 0u) return GRIDLOCK_OK;
  if (entries == nullptr) return GRIDLOCK_ERR_INVALID_ARG;

  try {
    for (size_t i = 0; i < count; ++i) {
      if (col->raw.size() >= GRIDLOCK_LANG_MAX_OUTLINE_ENTRIES_PER_DOC) {
        if (col->truncated != nullptr) *col->truncated = true;
        break;
      }
      const auto& e = entries[i];
      RawOutlineRecord rec;
      rec.rawParentIndex = e.parent_index;
      rec.level = e.level;
      rec.kind = (e.kind <= GRIDLOCK_OUTLINE_OTHER)
                     ? e.kind
                     : static_cast<uint16_t>(GRIDLOCK_OUTLINE_OTHER);
      rec.startLine = e.start_line;
      rec.endLine = e.end_line;
      rec.selectionLine = e.selection_line;
      rec.label = (e.label_utf8 != nullptr) ? QString::fromUtf8(e.label_utf8).trimmed() : QString();
      rec.detail = (e.detail_utf8 != nullptr) ? QString::fromUtf8(e.detail_utf8).trimmed() : QString();
      col->raw.push_back(std::move(rec));
    }
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

/// @brief Validates outline entries: drops empty labels, past-EOF lines, out-of-range/forward/cyclic `parent_index`.
std::vector<PluginOutlineEntry> sanitizeOutlineRecords(const std::vector<RawOutlineRecord>& raw,
                                                       size_t lineCount) {
  std::vector<PluginOutlineEntry> out;
  if (raw.empty() || lineCount == 0u) return out;
  out.reserve(raw.size());

  const size_t n = raw.size();
  // Map raw index -> validated index in `out` (`-1` means rejected).
  std::vector<int32_t> rawToOut(n, -1);

  for (size_t i = 0; i < n; ++i) {
    const auto& r = raw[i];
    if (r.label.isEmpty() || r.startLine >= lineCount) continue;

    // Enforce strict parent bounds (`-1` or `< i`) and explicit cycle defense.
    if (r.rawParentIndex < -1 || r.rawParentIndex >= static_cast<int32_t>(i)) {
      continue;
    }
    int32_t mappedParent = -1;
    if (r.rawParentIndex >= 0) {
      // Explicit cycle / ancestor chain check (defends even if upstream invariants ever relax).
      bool chainOk = true;
      std::unordered_set<int32_t> visited;
      visited.insert(static_cast<int32_t>(i));
      int32_t cur = r.rawParentIndex;
      while (cur >= 0) {
        if (cur >= static_cast<int32_t>(n) || !visited.insert(cur).second) {
          chainOk = false;
          break;
        }
        cur = raw[static_cast<size_t>(cur)].rawParentIndex;
      }
      if (!chainOk) continue;
      mappedParent = rawToOut[static_cast<size_t>(r.rawParentIndex)];
      if (mappedParent < 0) continue;  // Parent was invalid/rejected.
    }

    const uint32_t maxLine = static_cast<uint32_t>(lineCount - 1u);
    const uint32_t startLn = r.startLine;
    const uint32_t endLn = (r.endLine < startLn)
                               ? startLn
                               : (std::min)(r.endLine, maxLine);
    const uint32_t selLn = (r.selectionLine >= startLn && r.selectionLine <= endLn)
                               ? r.selectionLine
                               : startLn;

    rawToOut[i] = static_cast<int32_t>(out.size());
    out.push_back(PluginOutlineEntry{
        .parentIndex = mappedParent,
        .level = r.level,
        .kind = r.kind,
        .startLine = startLn,
        .endLine = endLn,
        .selectionLine = selLn,
        .label = r.label,
        .detail = r.detail,
    });
  }
  return out;
}

void normalizeFoldSpans(std::vector<core::editor::FoldSpan>& spans) {
  if (spans.empty()) return;
  std::sort(spans.begin(), spans.end(),
            [](const core::editor::FoldSpan& a, const core::editor::FoldSpan& b) {
              if (a.start_line != b.start_line) return a.start_line < b.start_line;
              return a.end_line > b.end_line;
            });
  std::vector<core::editor::FoldSpan> deduped;
  deduped.reserve(spans.size());
  for (const auto& s : spans) {
    if (!deduped.empty() && deduped.back().start_line == s.start_line) continue;
    deduped.push_back(s);
  }
  std::vector<size_t> endStack;
  for (auto& s : deduped) {
    while (!endStack.empty() && endStack.back() < s.start_line) endStack.pop_back();
    s.depth = endStack.size();
    endStack.push_back(s.end_line);
  }
  spans = std::move(deduped);
}

LanguageProviderRegistry* resolveRegistry(void* hostCtx,
                                          PluginBindingContext** outCtx,
                                          bool requireTrusted) noexcept {
  auto* ctx = static_cast<PluginBindingContext*>(hostCtx);
  if (ctx == nullptr || ctx->bridge == nullptr ||
      ctx->shuttingDown.load(std::memory_order_acquire)) {
    return nullptr;
  }
  if (requireTrusted && !ctx->workspaceTrusted) {
    if (outCtx != nullptr) *outCtx = ctx;
    return nullptr;
  }
  if (outCtx != nullptr) *outCtx = ctx;
  return ctx->bridge->languageProviderRegistry();
}

}  // namespace

LanguageProviderRegistry::LanguageProviderRegistry(QObject* parent) : QObject(parent) {
  m_vtable.struct_size = static_cast<uint32_t>(sizeof(gridlock_lang_api_t));
  m_vtable.reserved_flags = 0u;
  m_vtable.register_highlight_provider = &LanguageProviderRegistry::cbRegisterHighlightProvider;
  m_vtable.unregister_highlight_provider = &LanguageProviderRegistry::cbUnregisterHighlightProvider;
  m_vtable.register_outline_provider = &LanguageProviderRegistry::cbRegisterOutlineProvider;
  m_vtable.unregister_outline_provider = &LanguageProviderRegistry::cbUnregisterOutlineProvider;
  m_vtable.notify_document_changed = &LanguageProviderRegistry::cbNotifyDocumentChanged;
}

LanguageProviderRegistry::~LanguageProviderRegistry() {
  clearAll();
}

QString LanguageProviderRegistry::extractNormalizedExtension(const QString& filePath) {
  const QString trimmed = filePath.trimmed();
  if (trimmed.isEmpty()) return {};
  const qsizetype slash = (std::max)(trimmed.lastIndexOf(QLatin1Char('/')),
                                     trimmed.lastIndexOf(QLatin1Char('\\')));
  const QString base = (slash >= 0) ? trimmed.mid(slash + 1) : trimmed;
  const qsizetype dot = base.lastIndexOf(QLatin1Char('.'));
  if (dot < 0 || dot + 1 >= base.size()) return {};
  return base.mid(dot).toLower();
}

bool LanguageProviderRegistry::matchesProvider(const QStringList& extensions,
                                               const QStringList& languageIds,
                                               const QString& normExt,
                                               const QString& normLangId) {
  if (!normExt.isEmpty() && extensions.contains(normExt)) return true;
  if (!normLangId.isEmpty() && languageIds.contains(normLangId)) return true;
  return false;
}

void LanguageProviderRegistry::onPluginUnloading(uint32_t numericPluginId, const QString&) {
  std::vector<HighlightProviderEntry> removedHighlights;
  std::vector<OutlineProviderEntry> removedOutlines;
  {
    std::scoped_lock lock(m_mutex);
    auto hIt = std::remove_if(m_highlightProviders.begin(), m_highlightProviders.end(),
                              [&](const HighlightProviderEntry& e) {
                                if (e.ownerPluginId == numericPluginId) {
                                  removedHighlights.push_back(e);
                                  return true;
                                }
                                return false;
                              });
    m_highlightProviders.erase(hIt, m_highlightProviders.end());

    auto oIt = std::remove_if(m_outlineProviders.begin(), m_outlineProviders.end(),
                              [&](const OutlineProviderEntry& e) {
                                if (e.ownerPluginId == numericPluginId) {
                                  removedOutlines.push_back(e);
                                  return true;
                                }
                                return false;
                              });
    m_outlineProviders.erase(oIt, m_outlineProviders.end());
  }

  for (const auto& h : removedHighlights) {
    invokeDestroySafe(h.destroyUserData, h.userData, h.providerId);
  }
  for (const auto& o : removedOutlines) {
    invokeDestroySafe(o.destroyUserData, o.userData, o.providerId);
  }
  if (!removedHighlights.empty() || !removedOutlines.empty()) {
    emit providersChanged(numericPluginId);
  }
}

void LanguageProviderRegistry::clearAll() {
  std::vector<HighlightProviderEntry> removedHighlights;
  std::vector<OutlineProviderEntry> removedOutlines;
  {
    std::scoped_lock lock(m_mutex);
    removedHighlights.swap(m_highlightProviders);
    removedOutlines.swap(m_outlineProviders);
  }
  for (const auto& h : removedHighlights) {
    invokeDestroySafe(h.destroyUserData, h.userData, h.providerId);
  }
  for (const auto& o : removedOutlines) {
    invokeDestroySafe(o.destroyUserData, o.userData, o.providerId);
  }
  if (!removedHighlights.empty() || !removedOutlines.empty()) {
    emit providersChanged(0u);
  }
}

bool LanguageProviderRegistry::hasHighlightProviderFor(const QString& filePath,
                                                       const QString& languageId) const {
  return !activeHighlightProviderId(filePath, languageId).isEmpty();
}

bool LanguageProviderRegistry::hasOutlineProviderFor(const QString& filePath,
                                                     const QString& languageId) const {
  return !activeOutlineProviderId(filePath, languageId).isEmpty();
}

QString LanguageProviderRegistry::activeHighlightProviderId(const QString& filePath,
                                                            const QString& languageId) const {
  const QString normExt = extractNormalizedExtension(filePath);
  QString normLang = languageId.trimmed().toLower();
  if (normLang.isEmpty()) {
    if (const auto meta = metadataForFile(filePath); meta.has_value()) normLang = meta->languageId;
  }
  std::scoped_lock lock(m_mutex);
  const HighlightProviderEntry* best = nullptr;
  for (const auto& p : m_highlightProviders) {
    if (!matchesProvider(p.extensions, p.languageIds, normExt, normLang)) continue;
    if (best == nullptr || p.priority > best->priority ||
        (p.priority == best->priority && p.handle < best->handle)) {
      best = &p;
    }
  }
  return best != nullptr ? best->providerId : QString();
}

QString LanguageProviderRegistry::activeOutlineProviderId(const QString& filePath,
                                                          const QString& languageId) const {
  const QString normExt = extractNormalizedExtension(filePath);
  QString normLang = languageId.trimmed().toLower();
  if (normLang.isEmpty()) {
    if (const auto meta = metadataForFile(filePath); meta.has_value()) normLang = meta->languageId;
  }
  std::scoped_lock lock(m_mutex);
  const OutlineProviderEntry* best = nullptr;
  for (const auto& p : m_outlineProviders) {
    if (!matchesProvider(p.extensions, p.languageIds, normExt, normLang)) continue;
    if (best == nullptr || p.priority > best->priority ||
        (p.priority == best->priority && p.handle < best->handle)) {
      best = &p;
    }
  }
  return best != nullptr ? best->providerId : QString();
}

PluginDocumentDataResult LanguageProviderRegistry::evaluateDocument(const QString& filePath,
                                                                    const QString& languageId,
                                                                    std::string_view utf8Text,
                                                                    uint64_t revision,
                                                                    size_t maxBytes) const {
  PluginDocumentDataResult result;
  result.revision = revision;

  const QString normExt = extractNormalizedExtension(filePath);
  QString normLang = languageId.trimmed().toLower();
  if (normLang.isEmpty()) {
    if (const auto meta = metadataForFile(filePath); meta.has_value()) normLang = meta->languageId;
  }

  HighlightProviderEntry chosen;
  {
    std::scoped_lock lock(m_mutex);
    const HighlightProviderEntry* best = nullptr;
    for (const auto& p : m_highlightProviders) {
      if (!matchesProvider(p.extensions, p.languageIds, normExt, normLang)) continue;
      if (best == nullptr || p.priority > best->priority ||
          (p.priority == best->priority && p.handle < best->handle)) {
        best = &p;
      }
    }
    if (best == nullptr || best->callback == nullptr) return result;
    chosen = *best;
  }

  result.matched = true;
  result.ownerPluginId = chosen.ownerPluginId;
  result.providerHandle = chosen.handle;
  result.providerId = chosen.providerId;

  const QByteArray pathUtf8 = filePath.toUtf8();
  const QByteArray langUtf8 = normLang.toUtf8();
  const std::string ownedText(utf8Text);

  gridlock_lang_doc_snapshot_t snap = {};
  snap.struct_size = static_cast<uint32_t>(sizeof(snap));
  snap.revision = revision;
  snap.file_path_utf8 = pathUtf8.constData();
  snap.language_id_utf8 = langUtf8.constData();
  snap.utf8_text = ownedText.c_str();
  snap.byte_len = ownedText.size();
  snap.max_bytes = maxBytes;

  DocumentSinkCollector collector;
  collector.text = ownedText;
  collector.lineCount = countUtf8Lines(ownedText);
  collector.out = &result;

  gridlock_lang_document_sink_t sink = {};
  sink.struct_size = static_cast<uint32_t>(sizeof(sink));
  sink.sink_ctx = &collector;
  sink.emit_spans = &sinkEmitSpans;
  sink.emit_injections = &sinkEmitInjections;
  sink.emit_folds = &sinkEmitFolds;

  GridLockStatus st = GRIDLOCK_ERR_UNSUPPORTED;
  try {
    st = chosen.callback(chosen.userData, &snap, &sink);
  } catch (const std::exception& e) {
    qWarning() << "[LanguageProviderRegistry] Exception in highlight provider" << chosen.providerId
               << ":" << e.what();
    result.spans.clear();
    result.injections.clear();
    result.folds.clear();
    return result;
  } catch (...) {
    qWarning() << "[LanguageProviderRegistry] Unknown exception in highlight provider" << chosen.providerId;
    result.spans.clear();
    result.injections.clear();
    result.folds.clear();
    return result;
  }

  if (st != GRIDLOCK_OK) {
    qWarning() << "[LanguageProviderRegistry] Highlight provider" << chosen.providerId
               << "returned error status" << st;
    result.spans.clear();
    result.injections.clear();
    result.folds.clear();
    return result;
  }

  normalizeFoldSpans(collector.rawFolds);
  result.folds = std::move(collector.rawFolds);
  result.ok = true;
  return result;
}

PluginOutlineResult LanguageProviderRegistry::evaluateOutline(const QString& filePath,
                                                              const QString& languageId,
                                                              std::string_view utf8Text,
                                                              uint64_t revision,
                                                              size_t maxBytes) const {
  PluginOutlineResult result;
  result.revision = revision;

  const QString normExt = extractNormalizedExtension(filePath);
  QString normLang = languageId.trimmed().toLower();
  if (normLang.isEmpty()) {
    if (const auto meta = metadataForFile(filePath); meta.has_value()) normLang = meta->languageId;
  }

  OutlineProviderEntry chosen;
  {
    std::scoped_lock lock(m_mutex);
    const OutlineProviderEntry* best = nullptr;
    for (const auto& p : m_outlineProviders) {
      if (!matchesProvider(p.extensions, p.languageIds, normExt, normLang)) continue;
      if (best == nullptr || p.priority > best->priority ||
          (p.priority == best->priority && p.handle < best->handle)) {
        best = &p;
      }
    }
    if (best == nullptr || best->callback == nullptr) return result;
    chosen = *best;
  }

  result.matched = true;
  result.ownerPluginId = chosen.ownerPluginId;
  result.providerHandle = chosen.handle;
  result.providerId = chosen.providerId;

  const QByteArray pathUtf8 = filePath.toUtf8();
  const QByteArray langUtf8 = normLang.toUtf8();
  const std::string ownedText(utf8Text);

  gridlock_lang_doc_snapshot_t snap = {};
  snap.struct_size = static_cast<uint32_t>(sizeof(snap));
  snap.revision = revision;
  snap.file_path_utf8 = pathUtf8.constData();
  snap.language_id_utf8 = langUtf8.constData();
  snap.utf8_text = ownedText.c_str();
  snap.byte_len = ownedText.size();
  snap.max_bytes = maxBytes;

  OutlineSinkCollector collector;
  collector.lineCount = countUtf8Lines(ownedText);
  collector.truncated = &result.truncated;

  gridlock_lang_outline_sink_t sink = {};
  sink.struct_size = static_cast<uint32_t>(sizeof(sink));
  sink.sink_ctx = &collector;
  sink.emit_entries = &sinkEmitOutlineEntries;

  GridLockStatus st = GRIDLOCK_ERR_UNSUPPORTED;
  try {
    st = chosen.callback(chosen.userData, &snap, &sink);
  } catch (const std::exception& e) {
    qWarning() << "[LanguageProviderRegistry] Exception in outline provider" << chosen.providerId
               << ":" << e.what();
    return result;
  } catch (...) {
    qWarning() << "[LanguageProviderRegistry] Unknown exception in outline provider" << chosen.providerId;
    return result;
  }

  if (st != GRIDLOCK_OK) {
    qWarning() << "[LanguageProviderRegistry] Outline provider" << chosen.providerId
               << "returned error status" << st;
    return result;
  }

  result.entries = sanitizeOutlineRecords(collector.raw, collector.lineCount);
  result.ok = true;
  return result;
}

size_t LanguageProviderRegistry::highlightProviderCount() const {
  std::scoped_lock lock(m_mutex);
  return m_highlightProviders.size();
}

size_t LanguageProviderRegistry::outlineProviderCount() const {
  std::scoped_lock lock(m_mutex);
  return m_outlineProviders.size();
}

QString LanguageProviderRegistry::outlineKindLabel(uint16_t kind) {
  switch (kind) {
    case GRIDLOCK_OUTLINE_HEADING: return QStringLiteral("Heading");
    case GRIDLOCK_OUTLINE_SECTION: return QStringLiteral("Section");
    case GRIDLOCK_OUTLINE_FUNCTION: return QStringLiteral("Function");
    case GRIDLOCK_OUTLINE_METHOD: return QStringLiteral("Method");
    case GRIDLOCK_OUTLINE_CLASS: return QStringLiteral("Class");
    case GRIDLOCK_OUTLINE_STRUCT: return QStringLiteral("Struct");
    case GRIDLOCK_OUTLINE_NAMESPACE: return QStringLiteral("Namespace");
    case GRIDLOCK_OUTLINE_FIELD: return QStringLiteral("Field");
    case GRIDLOCK_OUTLINE_BLOCK: return QStringLiteral("Block");
    case GRIDLOCK_OUTLINE_TABLE: return QStringLiteral("Table");
    case GRIDLOCK_OUTLINE_OTHER:
    default: return QStringLiteral("Symbol");
  }
}

GridLockStatus GRIDLOCK_CALL LanguageProviderRegistry::cbRegisterHighlightProvider(
    void* hostCtx,
    const gridlock_lang_highlight_provider_desc_t* desc,
    uint64_t* outHandle) noexcept {
  if (outHandle != nullptr) *outHandle = GRIDLOCK_LANG_INVALID_PROVIDER_ID;
  PluginBindingContext* ctx = nullptr;
  LanguageProviderRegistry* reg = resolveRegistry(hostCtx, &ctx, true);
  if (reg == nullptr) {
    return (ctx != nullptr && !ctx->workspaceTrusted) ? GRIDLOCK_ERR_PERMISSION_DENIED
                                                      : GRIDLOCK_ERR_INVALID_ARG;
  }
  if (desc == nullptr || outHandle == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
  if (desc->struct_size < static_cast<uint32_t>(sizeof(gridlock_lang_highlight_provider_desc_t))) {
    return GRIDLOCK_ERR_ABI_MISMATCH;
  }
  if (desc->provider_id_utf8 == nullptr || desc->provider_id_utf8[0] == '\0' ||
      desc->provide_document_data == nullptr) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  if ((desc->extension_count > 0u && desc->extensions_utf8 == nullptr) ||
      (desc->language_id_count > 0u && desc->language_ids_utf8 == nullptr)) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }

  try {
    QStringList exts;
    for (size_t i = 0; i < desc->extension_count; ++i) {
      const QString norm = normalizeExtEntry(desc->extensions_utf8[i]);
      if (!norm.isEmpty() && !exts.contains(norm)) exts.append(norm);
    }
    QStringList langs;
    for (size_t i = 0; i < desc->language_id_count; ++i) {
      const QString norm = normalizeLangIdEntry(desc->language_ids_utf8[i]);
      if (!norm.isEmpty() && !langs.contains(norm)) langs.append(norm);
    }
    if (exts.isEmpty() && langs.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;

    uint64_t assigned = GRIDLOCK_LANG_INVALID_PROVIDER_ID;
    {
      std::scoped_lock lock(reg->m_mutex);
      size_t ownedCount = 0u;
      for (const auto& p : reg->m_highlightProviders) {
        if (p.ownerPluginId == ctx->numericPluginId) ++ownedCount;
      }
      if (ownedCount >= GRIDLOCK_LANG_MAX_PROVIDERS_PER_PLUGIN) {
        return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
      }
      assigned = reg->m_nextHandle++;
      reg->m_highlightProviders.push_back(HighlightProviderEntry{
          .handle = assigned,
          .ownerPluginId = ctx->numericPluginId,
          .priority = desc->priority,
          .providerId = QString::fromUtf8(desc->provider_id_utf8).trimmed(),
          .extensions = std::move(exts),
          .languageIds = std::move(langs),
          .userData = desc->user_data,
          .callback = desc->provide_document_data,
          .destroyUserData = desc->destroy_user_data,
      });
    }
    *outHandle = assigned;
    emit reg->providersChanged(ctx->numericPluginId);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL LanguageProviderRegistry::cbUnregisterHighlightProvider(
    void* hostCtx,
    uint64_t providerHandle) noexcept {
  PluginBindingContext* ctx = nullptr;
  LanguageProviderRegistry* reg = resolveRegistry(hostCtx, &ctx, false);
  if (reg == nullptr || providerHandle == GRIDLOCK_LANG_INVALID_PROVIDER_ID) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  HighlightProviderEntry removed;
  bool found = false;
  {
    std::scoped_lock lock(reg->m_mutex);
    for (auto it = reg->m_highlightProviders.begin(); it != reg->m_highlightProviders.end(); ++it) {
      if (it->handle != providerHandle) continue;
      if (ctx->numericPluginId != 0u && it->ownerPluginId != ctx->numericPluginId) {
        return GRIDLOCK_ERR_PERMISSION_DENIED;
      }
      removed = std::move(*it);
      reg->m_highlightProviders.erase(it);
      found = true;
      break;
    }
  }
  if (!found) return GRIDLOCK_ERR_NOT_FOUND;
  invokeDestroySafe(removed.destroyUserData, removed.userData, removed.providerId);
  emit reg->providersChanged(removed.ownerPluginId);
  return GRIDLOCK_OK;
}

GridLockStatus GRIDLOCK_CALL LanguageProviderRegistry::cbRegisterOutlineProvider(
    void* hostCtx,
    const gridlock_lang_outline_provider_desc_t* desc,
    uint64_t* outHandle) noexcept {
  if (outHandle != nullptr) *outHandle = GRIDLOCK_LANG_INVALID_PROVIDER_ID;
  PluginBindingContext* ctx = nullptr;
  LanguageProviderRegistry* reg = resolveRegistry(hostCtx, &ctx, true);
  if (reg == nullptr) {
    return (ctx != nullptr && !ctx->workspaceTrusted) ? GRIDLOCK_ERR_PERMISSION_DENIED
                                                      : GRIDLOCK_ERR_INVALID_ARG;
  }
  if (desc == nullptr || outHandle == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
  if (desc->struct_size < static_cast<uint32_t>(sizeof(gridlock_lang_outline_provider_desc_t))) {
    return GRIDLOCK_ERR_ABI_MISMATCH;
  }
  if (desc->provider_id_utf8 == nullptr || desc->provider_id_utf8[0] == '\0' ||
      desc->provide_outline == nullptr) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  if ((desc->extension_count > 0u && desc->extensions_utf8 == nullptr) ||
      (desc->language_id_count > 0u && desc->language_ids_utf8 == nullptr)) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }

  try {
    QStringList exts;
    for (size_t i = 0; i < desc->extension_count; ++i) {
      const QString norm = normalizeExtEntry(desc->extensions_utf8[i]);
      if (!norm.isEmpty() && !exts.contains(norm)) exts.append(norm);
    }
    QStringList langs;
    for (size_t i = 0; i < desc->language_id_count; ++i) {
      const QString norm = normalizeLangIdEntry(desc->language_ids_utf8[i]);
      if (!norm.isEmpty() && !langs.contains(norm)) langs.append(norm);
    }
    if (exts.isEmpty() && langs.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;

    uint64_t assigned = GRIDLOCK_LANG_INVALID_PROVIDER_ID;
    {
      std::scoped_lock lock(reg->m_mutex);
      size_t ownedCount = 0u;
      for (const auto& p : reg->m_outlineProviders) {
        if (p.ownerPluginId == ctx->numericPluginId) ++ownedCount;
      }
      if (ownedCount >= GRIDLOCK_LANG_MAX_PROVIDERS_PER_PLUGIN) {
        return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
      }
      assigned = reg->m_nextHandle++;
      reg->m_outlineProviders.push_back(OutlineProviderEntry{
          .handle = assigned,
          .ownerPluginId = ctx->numericPluginId,
          .priority = desc->priority,
          .providerId = QString::fromUtf8(desc->provider_id_utf8).trimmed(),
          .extensions = std::move(exts),
          .languageIds = std::move(langs),
          .userData = desc->user_data,
          .callback = desc->provide_outline,
          .destroyUserData = desc->destroy_user_data,
      });
    }
    *outHandle = assigned;
    emit reg->providersChanged(ctx->numericPluginId);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL LanguageProviderRegistry::cbUnregisterOutlineProvider(
    void* hostCtx,
    uint64_t providerHandle) noexcept {
  PluginBindingContext* ctx = nullptr;
  LanguageProviderRegistry* reg = resolveRegistry(hostCtx, &ctx, false);
  if (reg == nullptr || providerHandle == GRIDLOCK_LANG_INVALID_PROVIDER_ID) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  OutlineProviderEntry removed;
  bool found = false;
  {
    std::scoped_lock lock(reg->m_mutex);
    for (auto it = reg->m_outlineProviders.begin(); it != reg->m_outlineProviders.end(); ++it) {
      if (it->handle != providerHandle) continue;
      if (ctx->numericPluginId != 0u && it->ownerPluginId != ctx->numericPluginId) {
        return GRIDLOCK_ERR_PERMISSION_DENIED;
      }
      removed = std::move(*it);
      reg->m_outlineProviders.erase(it);
      found = true;
      break;
    }
  }
  if (!found) return GRIDLOCK_ERR_NOT_FOUND;
  invokeDestroySafe(removed.destroyUserData, removed.userData, removed.providerId);
  emit reg->providersChanged(removed.ownerPluginId);
  return GRIDLOCK_OK;
}

GridLockStatus GRIDLOCK_CALL LanguageProviderRegistry::cbNotifyDocumentChanged(
    void* hostCtx,
    const char* filePathUtf8) noexcept {
  PluginBindingContext* ctx = nullptr;
  LanguageProviderRegistry* reg = resolveRegistry(hostCtx, &ctx, true);
  if (reg == nullptr) {
    return (ctx != nullptr && !ctx->workspaceTrusted) ? GRIDLOCK_ERR_PERMISSION_DENIED
                                                      : GRIDLOCK_ERR_INVALID_ARG;
  }
  try {
    const QString path = (filePathUtf8 != nullptr) ? QString::fromUtf8(filePathUtf8).trimmed() : QString();
    emit reg->documentRefreshRequested(path);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

}  // namespace gridlock::core::plugins
