/**
 * @file plugin_lang_api.h
 * @brief GridLock Plugin ABI v2.2 generic language highlight, injection, fold, and outline hooks.
 *
 * Pure C99 ABI header with zero C++ or GUI framework dependencies.
 *
 * @par Binary Compatibility (ABI v2.2)
 * Added as a backward-compatible minor extension (`0x00020002u`) via
 * `gridlock_host_api_t::lang` (replacing slot 0 of `_reserved[12]`, keeping
 * `sizeof(gridlock_host_api_t)` unchanged). Plugins targeting ABI v2.2 must verify:
 * - `GRIDLOCK_API_VERSION_MAJOR(host->api_version) == 2u`
 * - `GRIDLOCK_API_VERSION_MINOR(host->api_version) >= 2u`
 * - `host->struct_size >= offsetof(gridlock_host_api_t, lang) + sizeof(host->lang)`
 * - `host->lang != NULL && host->lang->struct_size >= sizeof(gridlock_lang_api_t)`
 *
 * @par Coordinate & Ownership Contract
 * - Byte offsets (`start_byte`, `end_byte`) are 0-based UTF-8 byte offsets into
 *   `snapshot->utf8_text` forming half-open intervals `[start_byte, end_byte)`.
 * - Fold and outline line indices (`start_line`, `end_line`, `selection_line`) are
 *   0-based inclusive line numbers (matching GridLock's `FoldSpan` and `AstSymbol`).
 * - Plugins emit data through host-provided sink callbacks (`emit_spans`, `emit_injections`,
 *   `emit_folds`, `emit_entries`). The host copies all strings and arrays immediately inside
 *   the sink call, preventing cross-allocator `free()` mismatches across shared-library
 *   boundaries.
 * - Optional `destroy_user_data` callbacks are invoked on explicit unregistration and
 *   automatically during plugin unload prior to `dlclose()`.
 */

#ifndef GRIDLOCK_PLUGIN_LANG_API_H
#define GRIDLOCK_PLUGIN_LANG_API_H

#include "plugin_core_api.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Sentinel handle returned on failed provider registration.
#define GRIDLOCK_LANG_INVALID_PROVIDER_ID ((uint64_t)0u)

/// @brief Maximum semantic highlight spans retained per document evaluation.
#define GRIDLOCK_LANG_MAX_SPANS_PER_DOC 65536u
/// @brief Maximum nested language-injection ranges retained per document evaluation.
#define GRIDLOCK_LANG_MAX_INJECTIONS_PER_DOC 4096u
/// @brief Maximum fold ranges retained per document evaluation.
#define GRIDLOCK_LANG_MAX_FOLDS_PER_DOC 16384u
/// @brief Maximum outline entries retained per document evaluation.
#define GRIDLOCK_LANG_MAX_OUTLINE_ENTRIES_PER_DOC 8192u
/// @brief Maximum concurrent highlight or outline providers registered per plugin.
#define GRIDLOCK_LANG_MAX_PROVIDERS_PER_PLUGIN 32u

/// @brief Generic, theme-mapped semantic token classes for plugin highlight spans.
///
/// The host maps every value to active dark/light workstation palette colors meeting
/// WCAG AA contrast without requiring hardcoded hex colors inside plugins.
enum gridlock_semantic_token_e {
  GRIDLOCK_SEM_PLAIN = 0u,
  GRIDLOCK_SEM_COMMENT = 1u,
  GRIDLOCK_SEM_DOC_COMMENT = 2u,
  GRIDLOCK_SEM_KEYWORD = 3u,
  GRIDLOCK_SEM_DIRECTIVE = 4u,
  GRIDLOCK_SEM_TYPE = 5u,
  GRIDLOCK_SEM_FUNCTION = 6u,
  GRIDLOCK_SEM_VARIABLE = 7u,
  GRIDLOCK_SEM_CONSTANT = 8u,
  GRIDLOCK_SEM_NUMBER = 9u,
  GRIDLOCK_SEM_STRING = 10u,
  GRIDLOCK_SEM_VERBATIM = 11u,
  GRIDLOCK_SEM_OPERATOR = 12u,
  GRIDLOCK_SEM_PUNCTUATION = 13u,
  GRIDLOCK_SEM_HEADING_1 = 14u,
  GRIDLOCK_SEM_HEADING_2 = 15u,
  GRIDLOCK_SEM_HEADING_3 = 16u,
  GRIDLOCK_SEM_HEADING_4 = 17u,
  GRIDLOCK_SEM_HEADING_5 = 18u,
  GRIDLOCK_SEM_HEADING_6 = 19u,
  GRIDLOCK_SEM_EMPHASIS_BOLD = 20u,
  GRIDLOCK_SEM_EMPHASIS_ITALIC = 21u,
  GRIDLOCK_SEM_EMPHASIS_UNDERLINE = 22u,
  GRIDLOCK_SEM_EMPHASIS_STRIKE = 23u,
  GRIDLOCK_SEM_LINK = 24u,
  GRIDLOCK_SEM_TIMESTAMP = 25u,
  GRIDLOCK_SEM_TAG = 26u,
  GRIDLOCK_SEM_PROPERTY_KEY = 27u,
  GRIDLOCK_SEM_TABLE_BORDER = 28u,
  GRIDLOCK_SEM_DIAG_ERROR = 29u,
  GRIDLOCK_SEM_DIAG_WARN = 30u,
  GRIDLOCK_SEM_DIAG_INFO = 31u
};

/// @brief Optional typographic emphasis bitmask combined with @ref gridlock_semantic_token_e.
enum gridlock_span_style_flags_e {
  GRIDLOCK_SPAN_FLAG_NONE = 0u,
  GRIDLOCK_SPAN_FLAG_BOLD = (1u << 0),
  GRIDLOCK_SPAN_FLAG_ITALIC = (1u << 1),
  GRIDLOCK_SPAN_FLAG_UNDERLINE = (1u << 2),
  GRIDLOCK_SPAN_FLAG_STRIKE = (1u << 3)
};

/// @brief Syntactic category for a plugin-contributed foldable line range.
enum gridlock_fold_kind_e {
  GRIDLOCK_FOLD_REGION = 0u,
  GRIDLOCK_FOLD_HEADING = 1u,
  GRIDLOCK_FOLD_BLOCK = 2u,
  GRIDLOCK_FOLD_DRAWER = 3u,
  GRIDLOCK_FOLD_COMMENT = 4u,
  GRIDLOCK_FOLD_TABLE = 5u
};

/// @brief Optional behavior bitmask for @ref gridlock_fold_range_t.
enum gridlock_fold_flags_e {
  GRIDLOCK_FOLD_FLAG_NONE = 0u,
  /// @brief Hint that the fold may start collapsed when initial document folding runs.
  GRIDLOCK_FOLD_FLAG_DEFAULT_COLLAPSED = (1u << 0)
};

/// @brief Generic structural category for entries surfaced in GridLock's AST Outline.
enum gridlock_outline_kind_e {
  GRIDLOCK_OUTLINE_HEADING = 0u,
  GRIDLOCK_OUTLINE_SECTION = 1u,
  GRIDLOCK_OUTLINE_FUNCTION = 2u,
  GRIDLOCK_OUTLINE_METHOD = 3u,
  GRIDLOCK_OUTLINE_CLASS = 4u,
  GRIDLOCK_OUTLINE_STRUCT = 5u,
  GRIDLOCK_OUTLINE_NAMESPACE = 6u,
  GRIDLOCK_OUTLINE_FIELD = 7u,
  GRIDLOCK_OUTLINE_BLOCK = 8u,
  GRIDLOCK_OUTLINE_TABLE = 9u,
  GRIDLOCK_OUTLINE_OTHER = 10u
};

/// @brief Read-only UTF-8 document snapshot passed into language provider callbacks.
typedef struct gridlock_lang_doc_snapshot_s {
  /// @brief Byte size of @ref gridlock_lang_doc_snapshot_t populated by the host.
  uint32_t struct_size;
  /// @brief Reserved bitmask (`0` in ABI v2.2).
  uint32_t reserved_flags;
  /// @brief Monotonic buffer revision corresponding to `utf8_text`.
  uint64_t revision;
  /// @brief NUL-terminated UTF-8 file path or virtual buffer URI (never `NULL`).
  const char* file_path_utf8;
  /// @brief Optional host language identifier hint such as `"plaintext"` (never `NULL`).
  const char* language_id_utf8;
  /// @brief Read-only NUL-terminated UTF-8 document contents (valid only during callback).
  const char* utf8_text;
  /// @brief Byte length of `utf8_text` excluding the trailing NUL terminator.
  size_t byte_len;
  /// @brief Host-configured maximum byte horizon (`0` means full document snapshot).
  size_t max_bytes;
  /// @brief Zero-initialized trailing reserved slots for ABI v2.x forward compatibility.
  void* _reserved[4];
} gridlock_lang_doc_snapshot_t;

/// @brief Single half-open UTF-8 byte highlight span `[start_byte, end_byte)`.
typedef struct gridlock_highlight_span_s {
  /// @brief 0-based inclusive UTF-8 byte offset within `snapshot->utf8_text`.
  uint32_t start_byte;
  /// @brief 0-based exclusive UTF-8 byte offset within `snapshot->utf8_text` (`> start_byte`).
  uint32_t end_byte;
  /// @brief Semantic token class (@ref gridlock_semantic_token_e).
  uint16_t token_kind;
  /// @brief Optional style bitmask (@ref gridlock_span_style_flags_e).
  uint16_t flags;
} gridlock_highlight_span_t;

/// @brief Embedded language-injection span `[start_byte, end_byte)` delegated to host lexers.
typedef struct gridlock_injection_span_s {
  /// @brief 0-based inclusive UTF-8 byte offset of embedded code within `snapshot->utf8_text`.
  uint32_t start_byte;
  /// @brief 0-based exclusive UTF-8 byte offset of embedded code (`> start_byte`).
  uint32_t end_byte;
  /// @brief NUL-terminated UTF-8 embedded language ID or alias (for example `"cpp"`, `"python"`, `"rust"`).
  const char* lang_id_utf8;
} gridlock_injection_span_t;

/// @brief 0-based inclusive foldable line range `[start_line, end_line]` (`end_line > start_line`).
typedef struct gridlock_fold_range_s {
  /// @brief 0-based header line that remains visible when collapsed.
  uint32_t start_line;
  /// @brief 0-based last line hidden when collapsed (`end_line > start_line`).
  uint32_t end_line;
  /// @brief Fold category (@ref gridlock_fold_kind_e).
  uint16_t kind;
  /// @brief Optional fold flags (@ref gridlock_fold_flags_e).
  uint16_t flags;
} gridlock_fold_range_t;

/// @brief Single hierarchical outline entry emitted into GridLock's AST Outline.
///
/// Line coordinates are 0-based inclusive. `parent_index` must be `-1` for top-level
/// nodes or strictly `< current_entry_index` to reference a previously emitted ancestor.
typedef struct gridlock_outline_entry_s {
  /// @brief 0-based index of parent entry in the emitted sequence, or `-1` for top-level entries.
  int32_t parent_index;
  /// @brief 0-based nesting depth or heading level hint (e.g. `1..6` for headings).
  uint16_t level;
  /// @brief Structural category (@ref gridlock_outline_kind_e).
  uint16_t kind;
  /// @brief 0-based inclusive starting line of the symbol/section.
  uint32_t start_line;
  /// @brief 0-based inclusive ending line of the symbol/section (`>= start_line`).
  uint32_t end_line;
  /// @brief 0-based preferred click-to-jump line (falls back to `start_line` if out of range).
  uint32_t selection_line;
  /// @brief Explicit alignment padding (`0`).
  uint32_t _pad0;
  /// @brief Required NUL-terminated UTF-8 display label shown in the outline tree.
  const char* label_utf8;
  /// @brief Optional NUL-terminated UTF-8 secondary detail or signature (`NULL` to omit).
  const char* detail_utf8;
} gridlock_outline_entry_t;

/// @brief Host-provided sink receiving highlight spans, injections, and fold ranges.
typedef struct gridlock_lang_document_sink_s {
  /// @brief Byte size of @ref gridlock_lang_document_sink_t populated by the host.
  uint32_t struct_size;
  /// @brief Reserved bitmask (`0` in ABI v2.2).
  uint32_t reserved_flags;
  /// @brief Opaque host sink handle forwarded to every sink callback.
  void* sink_ctx;
  /// @brief Appends `count` semantic highlight spans; host copies and validates bounds immediately.
  GridLockStatus (GRIDLOCK_CALL *emit_spans)(
      void* sink_ctx,
      const gridlock_highlight_span_t* spans,
      size_t count);
  /// @brief Appends `count` embedded-language injection ranges; host copies strings immediately.
  GridLockStatus (GRIDLOCK_CALL *emit_injections)(
      void* sink_ctx,
      const gridlock_injection_span_t* injections,
      size_t count);
  /// @brief Appends `count` 0-based inclusive fold ranges; host validates bounds immediately.
  GridLockStatus (GRIDLOCK_CALL *emit_folds)(
      void* sink_ctx,
      const gridlock_fold_range_t* folds,
      size_t count);
  /// @brief Zero-initialized trailing reserved slots for ABI v2.x forward compatibility.
  void* _reserved[6];
} gridlock_lang_document_sink_t;

/// @brief Host-provided sink receiving hierarchical document outline entries.
typedef struct gridlock_lang_outline_sink_s {
  /// @brief Byte size of @ref gridlock_lang_outline_sink_t populated by the host.
  uint32_t struct_size;
  /// @brief Reserved bitmask (`0` in ABI v2.2).
  uint32_t reserved_flags;
  /// @brief Opaque host sink handle forwarded to `emit_entries`.
  void* sink_ctx;
  /// @brief Appends `count` outline entries; host copies strings and validates parent links immediately.
  GridLockStatus (GRIDLOCK_CALL *emit_entries)(
      void* sink_ctx,
      const gridlock_outline_entry_t* entries,
      size_t count);
  /// @brief Zero-initialized trailing reserved slots for ABI v2.x forward compatibility.
  void* _reserved[6];
} gridlock_lang_outline_sink_t;

/// @brief Callback invoked on the GUI thread (debounced, never in `paintEvent`) to compute spans, injections, and folds.
typedef GridLockStatus (GRIDLOCK_CALL *gridlock_provide_document_data_fn_t)(
    void* user_data,
    const gridlock_lang_doc_snapshot_t* snapshot,
    const gridlock_lang_document_sink_t* sink);

/// @brief Callback invoked on the GUI thread (debounced) to compute document outline entries.
typedef GridLockStatus (GRIDLOCK_CALL *gridlock_provide_outline_fn_t)(
    void* user_data,
    const gridlock_lang_doc_snapshot_t* snapshot,
    const gridlock_lang_outline_sink_t* sink);

/// @brief Optional cleanup callback releasing plugin-owned `user_data` upon unregistration or unload.
typedef void (GRIDLOCK_CALL *gridlock_lang_user_data_destroy_fn_t)(void* user_data);

/// @brief Registration descriptor for a semantic highlight, language-injection, and fold provider.
typedef struct gridlock_lang_highlight_provider_desc_s {
  /// @brief Caller-filled `sizeof(gridlock_lang_highlight_provider_desc_t)`.
  uint32_t struct_size;
  /// @brief Signed selection priority; higher values take precedence when multiple providers match.
  int32_t priority;
  /// @brief Stable non-empty UTF-8 identifier unique within the plugin (for example `"org.highlight"`).
  const char* provider_id_utf8;
  /// @brief Optional array of UTF-8 file extensions (for example `".org"`); host copies on registration.
  const char* const* extensions_utf8;
  /// @brief Number of entries in `extensions_utf8`.
  size_t extension_count;
  /// @brief Optional array of UTF-8 language IDs (for example `"org"`); host copies on registration.
  const char* const* language_ids_utf8;
  /// @brief Number of entries in `language_ids_utf8`.
  size_t language_id_count;
  /// @brief Opaque plugin-owned context forwarded to `provide_document_data` and `destroy_user_data`.
  void* user_data;
  /// @brief Required document analysis callback emitting spans, injections, and/or folds.
  gridlock_provide_document_data_fn_t provide_document_data;
  /// @brief Optional teardown callback invoked before provider removal or plugin unload.
  gridlock_lang_user_data_destroy_fn_t destroy_user_data;
  /// @brief Zero-initialized trailing reserved slots for ABI v2.x forward compatibility.
  void* _reserved[6];
} gridlock_lang_highlight_provider_desc_t;

/// @brief Registration descriptor for a structured document outline provider.
typedef struct gridlock_lang_outline_provider_desc_s {
  /// @brief Caller-filled `sizeof(gridlock_lang_outline_provider_desc_t)`.
  uint32_t struct_size;
  /// @brief Signed selection priority; higher values take precedence when multiple providers match.
  int32_t priority;
  /// @brief Stable non-empty UTF-8 identifier unique within the plugin (for example `"org.outline"`).
  const char* provider_id_utf8;
  /// @brief Optional array of UTF-8 file extensions (for example `".org"`); host copies on registration.
  const char* const* extensions_utf8;
  /// @brief Number of entries in `extensions_utf8`.
  size_t extension_count;
  /// @brief Optional array of UTF-8 language IDs; host copies on registration.
  const char* const* language_ids_utf8;
  /// @brief Number of entries in `language_ids_utf8`.
  size_t language_id_count;
  /// @brief Opaque plugin-owned context forwarded to `provide_outline` and `destroy_user_data`.
  void* user_data;
  /// @brief Required callback emitting validated outline entries into GridLock's AST Outline.
  gridlock_provide_outline_fn_t provide_outline;
  /// @brief Optional teardown callback invoked before provider removal or plugin unload.
  gridlock_lang_user_data_destroy_fn_t destroy_user_data;
  /// @brief Zero-initialized trailing reserved slots for ABI v2.x forward compatibility.
  void* _reserved[6];
} gridlock_lang_outline_provider_desc_t;

/// @brief Host language-extension sub-table exposed via @ref gridlock_host_api_t::lang (ABI v2.2).
///
/// Only trusted/pinned native plugins may register providers; all registrations owned by a
/// plugin are revoked and any cached editor spans/folds/outline are cleared prior to `dlclose()`.
typedef struct gridlock_lang_api_s {
  /// @brief Byte size of @ref gridlock_lang_api_t populated by the host.
  uint32_t struct_size;
  /// @brief Reserved bitmask (`0` in ABI v2.2); ensures 8-byte alignment for function pointers.
  uint32_t reserved_flags;
  /// @brief Registers a semantic highlight, injection, and fold provider; writes non-zero handle to `out_provider_handle`.
  GridLockStatus (GRIDLOCK_CALL *register_highlight_provider)(
      void* host_ctx,
      const gridlock_lang_highlight_provider_desc_t* desc,
      uint64_t* out_provider_handle);
  /// @brief Unregisters a highlight provider previously returned by `register_highlight_provider`.
  GridLockStatus (GRIDLOCK_CALL *unregister_highlight_provider)(
      void* host_ctx,
      uint64_t provider_handle);
  /// @brief Registers a document outline provider; writes non-zero handle to `out_provider_handle`.
  GridLockStatus (GRIDLOCK_CALL *register_outline_provider)(
      void* host_ctx,
      const gridlock_lang_outline_provider_desc_t* desc,
      uint64_t* out_provider_handle);
  /// @brief Unregisters an outline provider previously returned by `register_outline_provider`.
  GridLockStatus (GRIDLOCK_CALL *unregister_outline_provider)(
      void* host_ctx,
      uint64_t provider_handle);
  /// @brief Requests debounced re-evaluation for `file_path_utf8` (`NULL` refreshes all matching open buffers).
  GridLockStatus (GRIDLOCK_CALL *notify_document_changed)(
      void* host_ctx,
      const char* file_path_utf8);
  /// @brief Zero-initialized trailing reserved slots for ABI v2.x forward compatibility.
  void* _reserved[10];
} gridlock_lang_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_LANG_API_H */
