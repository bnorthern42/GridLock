/*
 * lang_pack_template.c - Reference Pure-C99 GridLock ABI v2.2 Language-Pack Starter Plugin
 *
 * Compiles strictly under `-std=c99 -Wall -Wextra -Wpedantic -Werror` with zero C++,
 * Qt, or internal GridLock headers. Demonstrates all 8 ABI v2.2 (`0x00020002u`) language-pack
 * hooks for a synthetic `.toy` language (`ToyLang`) and `Toyfile` build manifest:
 *   1. Language metadata (identity, extensions, exact filenames, comments, indent, brackets)
 *   2. Syntax highlight, language injection & fold provider (`host->lang`)
 *   3. Document outline provider (`host->lang`)
 *   4. Refactor provider (`input_spec` + `canonical_intent` + byte-offset `RefactorPlan`)
 *   5. Declarative stdio LSP server profile (`toy-lsp`, `requires_workspace_trust = true`)
 *   6. In-process UTF-8 code formatter (`toy-fmt`)
 *   7. File-tree icon badge (`TOY`)
 *   8. Build-system provider (`toybuild`, argv-only `BuildCommandSpec`)
 *   9. Line-oriented compiler diagnostic parser (`toyc-diag`)
 */

#include "gridlock/plugin_api.h"

#include <ctype.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct ToyLangPackState {
  const gridlock_host_api_t* host;
  uint64_t metadata_handle;
  uint64_t highlight_handle;
  uint64_t outline_handle;
  uint64_t refactor_handle;
  uint64_t lsp_handle;
  uint64_t formatter_handle;
  uint64_t icon_handle;
  uint64_t build_handle;
  uint64_t diag_parser_handle;
} ToyLangPackState;

static bool is_ident_char(unsigned char ch) {
  return isalnum(ch) != 0 || ch == '_';
}

static bool match_keyword_at(const char* text, size_t len, size_t pos, const char* kw) {
  const size_t kw_len = strlen(kw);
  if (pos + kw_len > len) return false;
  if (pos > 0u && is_ident_char((unsigned char)text[pos - 1u])) return false;
  if (memcmp(text + pos, kw, kw_len) != 0) return false;
  if (pos + kw_len < len && is_ident_char((unsigned char)text[pos + kw_len])) return false;
  return true;
}

static bool has_suffix_ci(const char* s, size_t len, const char* suffix) {
  const size_t suf_len = strlen(suffix);
  size_t i = 0u;
  if (len < suf_len) return false;
  for (i = 0u; i < suf_len; ++i) {
    const unsigned char a = (unsigned char)s[len - suf_len + i];
    const unsigned char b = (unsigned char)suffix[i];
    if (tolower(a) != tolower(b)) return false;
  }
  return true;
}

/* ============================================================================
 * Hook 2: Highlight + Fold Provider (`host->lang->register_highlight_provider`)
 * ============================================================================ */

static GridLockStatus GRIDLOCK_CALL toy_provide_document_data(
    void* user_data,
    const gridlock_lang_doc_snapshot_t* doc,
    const gridlock_lang_document_sink_t* sink) {
  gridlock_highlight_span_t spans[256];
  size_t span_count = 0u;
  gridlock_fold_range_t folds[64];
  size_t fold_count = 0u;
  uint32_t open_lines[32];
  size_t brace_depth = 0u;
  uint32_t cur_line = 0u;
  size_t i = 0u;
  (void)user_data;

  if (doc == NULL || sink == NULL || doc->utf8_text == NULL) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }

  while (i < doc->byte_len) {
    const char ch = doc->utf8_text[i];
    if (ch == '\n') {
      cur_line += 1u;
      i += 1u;
      continue;
    }
    /* Single-line `//` comment */
    if (ch == '/' && i + 1u < doc->byte_len && doc->utf8_text[i + 1u] == '/') {
      const size_t start = i;
      while (i < doc->byte_len && doc->utf8_text[i] != '\n') i += 1u;
      if (span_count < 256u) {
        spans[span_count].start_byte = (uint32_t)start;
        spans[span_count].end_byte = (uint32_t)i;
        spans[span_count].token_kind = GRIDLOCK_SEM_COMMENT;
        spans[span_count].flags = GRIDLOCK_SPAN_FLAG_NONE;
        span_count += 1u;
      }
      continue;
    }
    /* Double-quoted string literal */
    if (ch == '"') {
      const size_t start = i;
      i += 1u;
      while (i < doc->byte_len && doc->utf8_text[i] != '\n') {
        if (doc->utf8_text[i] == '\\' && i + 1u < doc->byte_len) {
          i += 2u;
          continue;
        }
        if (doc->utf8_text[i] == '"') {
          i += 1u;
          break;
        }
        i += 1u;
      }
      if (span_count < 256u) {
        spans[span_count].start_byte = (uint32_t)start;
        spans[span_count].end_byte = (uint32_t)i;
        spans[span_count].token_kind = GRIDLOCK_SEM_STRING;
        spans[span_count].flags = GRIDLOCK_SPAN_FLAG_NONE;
        span_count += 1u;
      }
      continue;
    }
    /* Brace fold tracking */
    if (ch == '{') {
      if (brace_depth < 32u) open_lines[brace_depth] = cur_line;
      brace_depth += 1u;
      i += 1u;
      continue;
    }
    if (ch == '}') {
      if (brace_depth > 0u) {
        brace_depth -= 1u;
        if (brace_depth < 32u && cur_line > open_lines[brace_depth] && fold_count < 64u) {
          folds[fold_count].start_line = open_lines[brace_depth];
          folds[fold_count].end_line = cur_line;
          folds[fold_count].kind = GRIDLOCK_FOLD_BLOCK;
          folds[fold_count].flags = GRIDLOCK_FOLD_FLAG_NONE;
          fold_count += 1u;
        }
      }
      i += 1u;
      continue;
    }
    /* Keywords: `fn`, `let`, `return` */
    if (match_keyword_at(doc->utf8_text, doc->byte_len, i, "fn") ||
        match_keyword_at(doc->utf8_text, doc->byte_len, i, "let") ||
        match_keyword_at(doc->utf8_text, doc->byte_len, i, "return")) {
      const size_t start = i;
      while (i < doc->byte_len && is_ident_char((unsigned char)doc->utf8_text[i])) i += 1u;
      if (span_count < 256u) {
        spans[span_count].start_byte = (uint32_t)start;
        spans[span_count].end_byte = (uint32_t)i;
        spans[span_count].token_kind = GRIDLOCK_SEM_KEYWORD;
        spans[span_count].flags = GRIDLOCK_SPAN_FLAG_BOLD;
        span_count += 1u;
      }
      continue;
    }
    i += 1u;
  }

  if (span_count > 0u && sink->emit_spans != NULL) {
    const GridLockStatus st = sink->emit_spans(sink->sink_ctx, spans, span_count);
    if (st != GRIDLOCK_OK) return st;
  }
  if (fold_count > 0u && sink->emit_folds != NULL) {
    const GridLockStatus st = sink->emit_folds(sink->sink_ctx, folds, fold_count);
    if (st != GRIDLOCK_OK) return st;
  }
  return GRIDLOCK_OK;
}

/* ============================================================================
 * Hook 3: Outline Provider (`host->lang->register_outline_provider`)
 * ============================================================================ */

static GridLockStatus GRIDLOCK_CALL toy_provide_outline(
    void* user_data,
    const gridlock_lang_doc_snapshot_t* doc,
    const gridlock_lang_outline_sink_t* sink) {
  gridlock_outline_entry_t entries[64];
  char names[64][64];
  size_t count = 0u;
  uint32_t line_idx = 0u;
  size_t pos = 0u;
  (void)user_data;

  if (doc == NULL || sink == NULL || doc->utf8_text == NULL) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }

  while (pos < doc->byte_len && count < 64u) {
    size_t line_end = pos;
    size_t p = pos;
    while (line_end < doc->byte_len && doc->utf8_text[line_end] != '\n') line_end += 1u;
    while (p < line_end && (doc->utf8_text[p] == ' ' || doc->utf8_text[p] == '\t')) p += 1u;
    if (p + 3u <= line_end && memcmp(doc->utf8_text + p, "fn ", 3u) == 0) {
      size_t name_start = p + 3u;
      size_t name_end = 0u;
      size_t copy_len = 0u;
      while (name_start < line_end && doc->utf8_text[name_start] == ' ') name_start += 1u;
      name_end = name_start;
      while (name_end < line_end && is_ident_char((unsigned char)doc->utf8_text[name_end])) {
        name_end += 1u;
      }
      copy_len = name_end - name_start;
      if (copy_len > 0u) {
        if (copy_len >= sizeof(names[count])) copy_len = sizeof(names[count]) - 1u;
        memcpy(names[count], doc->utf8_text + name_start, copy_len);
        names[count][copy_len] = '\0';
        entries[count].parent_index = -1;
        entries[count].level = 0u;
        entries[count].kind = GRIDLOCK_OUTLINE_FUNCTION;
        entries[count].start_line = line_idx;
        entries[count].end_line = line_idx;
        entries[count].selection_line = line_idx;
        entries[count].label_utf8 = names[count];
        entries[count].detail_utf8 = "ToyLang fn";
        count += 1u;
      }
    }
    pos = (line_end < doc->byte_len) ? (line_end + 1u) : doc->byte_len;
    line_idx += 1u;
  }

  if (count > 0u && sink->emit_entries != NULL) {
    return sink->emit_entries(sink->sink_ctx, entries, count);
  }
  return GRIDLOCK_OK;
}

/* ============================================================================
 * Hook 4: Refactor Provider (`host->ide->register_refactor_provider`)
 * ============================================================================ */

static GridLockStatus GRIDLOCK_CALL toy_check_refactor_availability(
    void* user_data,
    const char* action_id_utf8,
    const gridlock_refactor_ctx_snapshot_t* ctx,
    uint32_t* out_availability,
    const gridlock_utf8_sink_t* out_reason_sink) {
  (void)user_data;
  if (action_id_utf8 == NULL || ctx == NULL || out_availability == NULL) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  if (ctx->read_only) {
    *out_availability = GRIDLOCK_REFACTOR_AVAIL_READ_ONLY;
    if (out_reason_sink != NULL && out_reason_sink->set_utf8 != NULL) {
      const char* msg = "Buffer is read-only.";
      (void)out_reason_sink->set_utf8(out_reason_sink->sink_ctx, msg, strlen(msg));
    }
    return GRIDLOCK_OK;
  }
  if (strcmp(action_id_utf8, "toy.insert_doc_header") == 0) {
    *out_availability = GRIDLOCK_REFACTOR_AVAIL_AVAILABLE;
    return GRIDLOCK_OK;
  }
  *out_availability = GRIDLOCK_REFACTOR_AVAIL_UNSUPPORTED;
  return GRIDLOCK_OK;
}

static GridLockStatus GRIDLOCK_CALL toy_plan_refactor_action(
    void* user_data,
    const char* action_id_utf8,
    const gridlock_refactor_ctx_snapshot_t* ctx,
    const gridlock_refactor_args_snapshot_t* args,
    const volatile bool* cancel_flag,
    const gridlock_refactor_plan_sink_t* plan_sink) {
  char header[192];
  const char* summary = "ToyLang module";
  size_t total_len = 0u;
  (void)user_data;

  if (action_id_utf8 == NULL || ctx == NULL || plan_sink == NULL || plan_sink->add_text_edit == NULL) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  if (cancel_flag != NULL && *cancel_flag) return GRIDLOCK_ERR_UNSUPPORTED;
  if (strcmp(action_id_utf8, "toy.insert_doc_header") != 0) {
    return GRIDLOCK_ERR_NOT_FOUND;
  }
  if (args != NULL && args->text_arg_utf8 != NULL && args->text_arg_utf8[0] != '\0') {
    summary = args->text_arg_utf8;
  }

  /* Build `// <summary>\n` safely without dynamic allocation. */
  header[0] = '/';
  header[1] = '/';
  header[2] = ' ';
  total_len = 3u;
  while (*summary != '\0' && total_len + 2u < sizeof(header)) {
    if (*summary == '\r' || *summary == '\n') {
      header[total_len++] = ' ';
    } else {
      header[total_len++] = *summary;
    }
    summary += 1;
  }
  header[total_len++] = '\n';
  header[total_len] = '\0';

  if (plan_sink->set_metadata != NULL) {
    (void)plan_sink->set_metadata(plan_sink->sink_ctx,
                                  "Insert ToyLang Doc Header",
                                  "Prepends a ToyLang single-line doc comment header.",
                                  false);
  }
  return plan_sink->add_text_edit(
      plan_sink->sink_ctx, ctx->file_path_utf8, 0u, 0u, header, total_len);
}

/* ============================================================================
 * Hook 6: In-Process Formatter (`host->ide->register_formatter`)
 * ============================================================================ */

static GridLockStatus GRIDLOCK_CALL toy_format_utf8(
    void* user_data,
    const char* file_path_utf8,
    const char* utf8_text,
    size_t byte_len,
    const char* workspace_root_utf8,
    const volatile bool* cancel_flag,
    const gridlock_utf8_sink_t* out_sink) {
  char* out_buf = NULL;
  size_t out_pos = 0u;
  size_t i = 0u;
  (void)user_data;
  (void)file_path_utf8;
  (void)workspace_root_utf8;

  if (utf8_text == NULL || out_sink == NULL || out_sink->set_utf8 == NULL) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  if (cancel_flag != NULL && *cancel_flag) return GRIDLOCK_ERR_UNSUPPORTED;

  out_buf = (char*)malloc(byte_len + 2u);
  if (out_buf == NULL) return GRIDLOCK_ERR_BUFFER_TOO_SMALL;

  while (i < byte_len) {
    size_t line_end = i;
    size_t trimmed_end = 0u;
    while (line_end < byte_len && utf8_text[line_end] != '\n') line_end += 1u;
    trimmed_end = line_end;
    while (trimmed_end > i &&
           (utf8_text[trimmed_end - 1u] == ' ' || utf8_text[trimmed_end - 1u] == '\t' ||
            utf8_text[trimmed_end - 1u] == '\r')) {
      trimmed_end -= 1u;
    }
    if (trimmed_end > i) {
      memcpy(out_buf + out_pos, utf8_text + i, trimmed_end - i);
      out_pos += trimmed_end - i;
    }
    if (line_end < byte_len && utf8_text[line_end] == '\n') {
      out_buf[out_pos++] = '\n';
      i = line_end + 1u;
    } else {
      i = line_end;
    }
  }
  if (out_pos > 0u && out_buf[out_pos - 1u] != '\n') {
    out_buf[out_pos++] = '\n';
  }
  out_buf[out_pos] = '\0';

  {
    const GridLockStatus st = out_sink->set_utf8(out_sink->sink_ctx, out_buf, out_pos);
    free(out_buf);
    return st;
  }
}

/* ============================================================================
 * Hook 8: Build-System Provider (`host->ide->register_build_provider`)
 * ============================================================================ */

static GridLockStatus GRIDLOCK_CALL toy_build_detect(
    void* user_data,
    const char* dir_utf8,
    void* snapshot_ctx,
    const gridlock_build_fs_ops_t* fs_ops,
    gridlock_build_detect_result_t* out_result) {
  (void)user_data;
  if (dir_utf8 == NULL || fs_ops == NULL || fs_ops->dir_has_file == NULL || out_result == NULL) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  out_result->matched = fs_ops->dir_has_file(snapshot_ctx, dir_utf8, "Toyfile");
  out_result->is_fallback = false;
  out_result->manifest_name_utf8 = out_result->matched ? "Toyfile" : "";
  return GRIDLOCK_OK;
}

static GridLockStatus GRIDLOCK_CALL toy_build_emit_steps(
    void* user_data,
    uint32_t action_kind,
    const gridlock_build_ctx_snapshot_t* ctx,
    const gridlock_build_cmd_sink_t* cmd_sink) {
  static const char* const kBuildArgs[] = {"build"};
  static const char* const kCleanArgs[] = {"clean"};
  static const char* const kTestArgs[] = {"test"};
  gridlock_build_cmd_t cmd;
  (void)user_data;

  if (ctx == NULL || cmd_sink == NULL || cmd_sink->emit_command == NULL) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  memset(&cmd, 0, sizeof(cmd));
  cmd.struct_size = (uint32_t)sizeof(cmd);
  cmd.program_utf8 = "toyc";
  cmd.working_dir_utf8 = ctx->project_root_utf8;
  if (action_kind == GRIDLOCK_BUILD_ACTION_CLEAN) {
    cmd.args_utf8 = kCleanArgs;
    cmd.arg_count = 1u;
    cmd.display_label_utf8 = "ToyBuild Clean";
  } else if (action_kind == GRIDLOCK_BUILD_ACTION_TEST) {
    cmd.args_utf8 = kTestArgs;
    cmd.arg_count = 1u;
    cmd.display_label_utf8 = "ToyBuild Test";
  } else {
    cmd.args_utf8 = kBuildArgs;
    cmd.arg_count = 1u;
    cmd.display_label_utf8 = "ToyBuild Build";
  }
  return cmd_sink->emit_command(cmd_sink->sink_ctx, &cmd);
}

/* ============================================================================
 * Hook 9: Diagnostic Parser (`host->ide->register_diagnostic_parser`)
 *
 * Parses `path:line:col: error[E01]: message` (and warning/note/info) when the
 * path ends with `.toy`, carries an explicit `[code]`, or begins with `toyc: `.
 * ============================================================================ */

static bool parse_positive_i32(const char* s, const char* end, int32_t* out_val) {
  int64_t acc = 0;
  const char* p = s;
  if (s >= end || out_val == NULL) return false;
  while (p < end) {
    if (!isdigit((unsigned char)*p)) return false;
    acc = acc * 10 + (int64_t)(*p - '0');
    if (acc > 2147483647LL) return false;
    p += 1;
  }
  *out_val = (int32_t)acc;
  return true;
}

static GridLockStatus GRIDLOCK_CALL toy_parse_diag_line(
    void* user_data,
    const char* line_utf8,
    size_t byte_len,
    const char* working_dir_utf8,
    const gridlock_diag_parse_sink_t* diag_sink,
    bool* out_matched) {
  const char* p = line_utf8;
  const char* end = line_utf8 + byte_len;
  bool has_toyc_prefix = false;
  const char* c1 = NULL;
  const char* c2 = NULL;
  const char* c3 = NULL;
  const char* sev_start = NULL;
  const char* sev_end = NULL;
  const char* code_start = NULL;
  const char* code_end = NULL;
  const char* msg_start = NULL;
  int32_t line_num = 0;
  int32_t col_num = 0;
  uint32_t severity = GRIDLOCK_DIAG_PARSER_ERROR;
  char path_buf[512];
  char code_buf[64];
  char msg_buf[1024];
  size_t path_len = 0u;
  size_t code_len = 0u;
  size_t msg_len = 0u;
  gridlock_parsed_diagnostic_t diag;
  (void)user_data;
  (void)working_dir_utf8;

  if (out_matched == NULL) return GRIDLOCK_ERR_INVALID_ARG;
  *out_matched = false;
  if (line_utf8 == NULL || diag_sink == NULL || diag_sink->emit_diagnostic == NULL) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }

  while (p < end && (*p == ' ' || *p == '\t')) p += 1;
  if ((size_t)(end - p) >= 6u && memcmp(p, "toyc: ", 6u) == 0) {
    has_toyc_prefix = true;
    p += 6u;
  }

  c1 = (const char*)memchr(p, ':', (size_t)(end - p));
  if (c1 == NULL || c1 == p) return GRIDLOCK_OK;
  c2 = (const char*)memchr(c1 + 1, ':', (size_t)(end - (c1 + 1)));
  if (c2 == NULL) return GRIDLOCK_OK;
  c3 = (const char*)memchr(c2 + 1, ':', (size_t)(end - (c2 + 1)));
  if (c3 == NULL) return GRIDLOCK_OK;

  if (!parse_positive_i32(c1 + 1, c2, &line_num) || !parse_positive_i32(c2 + 1, c3, &col_num)) {
    return GRIDLOCK_OK;
  }

  sev_start = c3 + 1;
  while (sev_start < end && (*sev_start == ' ' || *sev_start == '\t')) sev_start += 1;
  sev_end = sev_start;
  while (sev_end < end && isalpha((unsigned char)*sev_end)) sev_end += 1;
  if (sev_end == sev_start) return GRIDLOCK_OK;

  if ((size_t)(sev_end - sev_start) == 5u && memcmp(sev_start, "error", 5u) == 0) {
    severity = GRIDLOCK_DIAG_PARSER_ERROR;
  } else if ((size_t)(sev_end - sev_start) == 7u && memcmp(sev_start, "warning", 7u) == 0) {
    severity = GRIDLOCK_DIAG_PARSER_WARNING;
  } else if ((size_t)(sev_end - sev_start) == 4u && memcmp(sev_start, "note", 4u) == 0) {
    severity = GRIDLOCK_DIAG_PARSER_NOTE;
  } else if ((size_t)(sev_end - sev_start) == 4u && memcmp(sev_start, "info", 4u) == 0) {
    severity = GRIDLOCK_DIAG_PARSER_INFO;
  } else {
    return GRIDLOCK_OK;
  }

  msg_start = sev_end;
  if (msg_start < end && *msg_start == '[') {
    const char* rb = (const char*)memchr(msg_start + 1, ']', (size_t)(end - (msg_start + 1)));
    if (rb == NULL) return GRIDLOCK_OK;
    code_start = msg_start + 1;
    code_end = rb;
    msg_start = rb + 1;
  }
  if (msg_start >= end || *msg_start != ':') return GRIDLOCK_OK;
  msg_start += 1;
  while (msg_start < end && (*msg_start == ' ' || *msg_start == '\t')) msg_start += 1;
  if (msg_start >= end) return GRIDLOCK_OK;

  path_len = (size_t)(c1 - p);
  if (!has_toyc_prefix && code_start == NULL && !has_suffix_ci(p, path_len, ".toy")) {
    return GRIDLOCK_OK;
  }

  if (path_len >= sizeof(path_buf)) path_len = sizeof(path_buf) - 1u;
  memcpy(path_buf, p, path_len);
  path_buf[path_len] = '\0';

  code_buf[0] = '\0';
  if (code_start != NULL && code_end > code_start) {
    code_len = (size_t)(code_end - code_start);
    if (code_len >= sizeof(code_buf)) code_len = sizeof(code_buf) - 1u;
    memcpy(code_buf, code_start, code_len);
    code_buf[code_len] = '\0';
  }

  msg_len = (size_t)(end - msg_start);
  if (msg_len >= sizeof(msg_buf)) msg_len = sizeof(msg_buf) - 1u;
  memcpy(msg_buf, msg_start, msg_len);
  msg_buf[msg_len] = '\0';

  memset(&diag, 0, sizeof(diag));
  diag.struct_size = (uint32_t)sizeof(diag);
  diag.severity = severity;
  diag.line = line_num;
  diag.col = col_num;
  diag.file_path_utf8 = path_buf;
  diag.code_utf8 = code_buf;
  diag.message_utf8 = msg_buf;

  *out_matched = true;
  (void)diag_sink->emit_diagnostic(diag_sink->sink_ctx, &diag);
  return GRIDLOCK_OK;
}

/* ============================================================================
 * Plugin Shutdown & Init Entrypoint
 * ============================================================================ */

static void GRIDLOCK_CALL toy_lang_pack_shutdown(
    void* plugin_ctx,
    const gridlock_host_api_t* host) {
  ToyLangPackState* st = (ToyLangPackState*)plugin_ctx;
  const gridlock_host_api_t* active_host = (host != NULL) ? host : (st != NULL ? st->host : NULL);
  if (st == NULL) return;
  if (active_host != NULL && active_host->ide != NULL) {
    if (st->diag_parser_handle != GRIDLOCK_IDE_INVALID_HANDLE &&
        active_host->ide->unregister_diagnostic_parser != NULL) {
      (void)active_host->ide->unregister_diagnostic_parser(active_host->host_ctx,
                                                           st->diag_parser_handle);
    }
    if (st->build_handle != GRIDLOCK_IDE_INVALID_HANDLE &&
        active_host->ide->unregister_build_provider != NULL) {
      (void)active_host->ide->unregister_build_provider(active_host->host_ctx, st->build_handle);
    }
    if (st->icon_handle != GRIDLOCK_IDE_INVALID_HANDLE &&
        active_host->ide->unregister_file_icon != NULL) {
      (void)active_host->ide->unregister_file_icon(active_host->host_ctx, st->icon_handle);
    }
    if (st->formatter_handle != GRIDLOCK_IDE_INVALID_HANDLE &&
        active_host->ide->unregister_formatter != NULL) {
      (void)active_host->ide->unregister_formatter(active_host->host_ctx, st->formatter_handle);
    }
    if (st->lsp_handle != GRIDLOCK_IDE_INVALID_HANDLE &&
        active_host->ide->unregister_lsp_server_profile != NULL) {
      (void)active_host->ide->unregister_lsp_server_profile(active_host->host_ctx, st->lsp_handle);
    }
    if (st->refactor_handle != GRIDLOCK_IDE_INVALID_HANDLE &&
        active_host->ide->unregister_refactor_provider != NULL) {
      (void)active_host->ide->unregister_refactor_provider(active_host->host_ctx,
                                                           st->refactor_handle);
    }
    if (st->metadata_handle != GRIDLOCK_IDE_INVALID_HANDLE &&
        active_host->ide->unregister_language_metadata != NULL) {
      (void)active_host->ide->unregister_language_metadata(active_host->host_ctx,
                                                           st->metadata_handle);
    }
  }
  if (active_host != NULL && active_host->lang != NULL) {
    if (st->outline_handle != GRIDLOCK_LANG_INVALID_PROVIDER_ID &&
        active_host->lang->unregister_outline_provider != NULL) {
      (void)active_host->lang->unregister_outline_provider(active_host->host_ctx,
                                                           st->outline_handle);
    }
    if (st->highlight_handle != GRIDLOCK_LANG_INVALID_PROVIDER_ID &&
        active_host->lang->unregister_highlight_provider != NULL) {
      (void)active_host->lang->unregister_highlight_provider(active_host->host_ctx,
                                                             st->highlight_handle);
    }
  }
  if (active_host != NULL && active_host->core != NULL && active_host->core->free_bytes != NULL) {
    active_host->core->free_bytes(active_host->host_ctx, st);
  }
}

GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(
    const gridlock_host_api_t* host,
    gridlock_plugin_descriptor_t* out_desc) {
  static const char* const kToyExts[] = {"toy"};
  static const char* const kToyDotExts[] = {".toy"};
  static const char* const kToyLangIds[] = {"toy"};
  static const char* const kToyManifests[] = {"Toyfile"};
  static const char* const kToyIgnoredDirs[] = {".toy-build"};
  static const char* const kToyLspArgs[] = {"--stdio"};
  static const gridlock_bracket_pair_t kToyBrackets[] = {
      {"{", "}"},
      {"(", ")"},
      {"[", "]"},
  };
  ToyLangPackState* st = NULL;
  GridLockStatus rc = GRIDLOCK_OK;

  if (host == NULL || out_desc == NULL || host->core == NULL ||
      host->lang == NULL || host->ide == NULL) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  if (GRIDLOCK_API_VERSION_MAJOR(host->api_version) != GRIDLOCK_PLUGIN_ABI_MAJOR ||
      GRIDLOCK_API_VERSION_MINOR(host->api_version) < 2u ||
      host->ide->struct_size < (uint32_t)sizeof(gridlock_ide_api_t)) {
    return GRIDLOCK_ERR_ABI_MISMATCH;
  }

  st = (ToyLangPackState*)host->core->alloc_bytes(host->host_ctx, sizeof(ToyLangPackState));
  if (st == NULL) return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
  memset(st, 0, sizeof(*st));
  st->host = host;

  /* 1. Language Metadata / Identity */
  {
    gridlock_lang_metadata_desc_t meta;
    memset(&meta, 0, sizeof(meta));
    meta.struct_size = (uint32_t)sizeof(meta);
    meta.tab_width_hint = 2u;
    meta.use_spaces_hint = GRIDLOCK_LANG_USE_SPACES_SPACES;
    meta.language_id_utf8 = "toy";
    meta.display_name_utf8 = "ToyLang";
    meta.extensions_utf8 = kToyExts;
    meta.extension_count = 1u;
    meta.exact_filenames_utf8 = kToyManifests;
    meta.exact_filename_count = 1u;
    meta.line_comment_prefix_utf8 = "//";
    meta.block_comment_start_utf8 = "/*";
    meta.block_comment_end_utf8 = "*/";
    meta.bracket_pairs = kToyBrackets;
    meta.bracket_pair_count = 3u;
    rc = host->ide->register_language_metadata(host->host_ctx, &meta, &st->metadata_handle);
    if (rc != GRIDLOCK_OK) goto fail;
  }

  /* 2. Syntax Highlight & Fold Provider */
  {
    gridlock_lang_highlight_provider_desc_t hl;
    memset(&hl, 0, sizeof(hl));
    hl.struct_size = (uint32_t)sizeof(hl);
    hl.priority = 50;
    hl.provider_id_utf8 = "toy-highlight";
    hl.extensions_utf8 = kToyDotExts;
    hl.extension_count = 1u;
    hl.language_ids_utf8 = kToyLangIds;
    hl.language_id_count = 1u;
    hl.provide_document_data = toy_provide_document_data;
    rc = host->lang->register_highlight_provider(host->host_ctx, &hl, &st->highlight_handle);
    if (rc != GRIDLOCK_OK) goto fail;
  }

  /* 3. Outline Provider */
  {
    gridlock_lang_outline_provider_desc_t ol;
    memset(&ol, 0, sizeof(ol));
    ol.struct_size = (uint32_t)sizeof(ol);
    ol.priority = 50;
    ol.provider_id_utf8 = "toy-outline";
    ol.extensions_utf8 = kToyDotExts;
    ol.extension_count = 1u;
    ol.language_ids_utf8 = kToyLangIds;
    ol.language_id_count = 1u;
    ol.provide_outline = toy_provide_outline;
    rc = host->lang->register_outline_provider(host->host_ctx, &ol, &st->outline_handle);
    if (rc != GRIDLOCK_OK) goto fail;
  }

  /* 4. Refactor Provider */
  {
    gridlock_refactor_action_desc_t action;
    gridlock_refactor_provider_desc_t ref;
    memset(&action, 0, sizeof(action));
    action.struct_size = (uint32_t)sizeof(action);
    action.action_id_utf8 = "toy.insert_doc_header";
    action.title_utf8 = "Insert ToyLang Doc Header";
    action.category_utf8 = "Generate";
    action.canonical_intent_utf8 = "toy.document_symbol";
    action.requires_preview = false;
    action.supports_multi_file = false;
    action.input_spec.struct_size = (uint32_t)sizeof(action.input_spec);
    action.input_spec.kind = GRIDLOCK_REFACTOR_INPUT_CUSTOM_IDENTIFIER;
    action.input_spec.prompt_title_utf8 = "Insert ToyLang Doc Header";
    action.input_spec.prompt_label_utf8 = "Header summary:";
    action.input_spec.default_value_utf8 = "ToyLang module";
    action.input_spec.allow_empty = false;
    action.input_spec.seed_from_selection = false;

    memset(&ref, 0, sizeof(ref));
    ref.struct_size = (uint32_t)sizeof(ref);
    ref.priority = 50;
    ref.provider_id_utf8 = "toy-refactor";
    ref.language_id_utf8 = "toy";
    ref.extensions_utf8 = kToyExts;
    ref.extension_count = 1u;
    ref.actions = &action;
    ref.action_count = 1u;
    ref.check_availability = toy_check_refactor_availability;
    ref.plan_action = toy_plan_refactor_action;
    rc = host->ide->register_refactor_provider(host->host_ctx, &ref, &st->refactor_handle);
    if (rc != GRIDLOCK_OK) goto fail;
  }

  /* 5. Declarative Stdio LSP Server Profile */
  {
    const char* init_json = "{\"strict\":true}";
    gridlock_lsp_server_profile_desc_t lsp;
    memset(&lsp, 0, sizeof(lsp));
    lsp.struct_size = (uint32_t)sizeof(lsp);
    lsp.capability_flags = GRIDLOCK_LSP_CAP_HOVER | GRIDLOCK_LSP_CAP_REFERENCES |
                           GRIDLOCK_LSP_CAP_RENAME | GRIDLOCK_LSP_CAP_CODE_ACTION |
                           GRIDLOCK_LSP_CAP_FORMATTING;
    lsp.requires_workspace_trust = true;
    lsp.server_id_utf8 = "toy-lsp";
    lsp.language_id_utf8 = "toy";
    lsp.extensions_utf8 = kToyExts;
    lsp.extension_count = 1u;
    lsp.root_markers_utf8 = kToyManifests;
    lsp.root_marker_count = 1u;
    lsp.executable_utf8 = "toy-lsp";
    lsp.default_args_utf8 = kToyLspArgs;
    lsp.default_arg_count = 1u;
    lsp.init_options_json_utf8 = init_json;
    lsp.init_options_json_len = strlen(init_json);
    rc = host->ide->register_lsp_server_profile(host->host_ctx, &lsp, &st->lsp_handle);
    if (rc != GRIDLOCK_OK) goto fail;
  }

  /* 6. Code Formatter (safe in-process UTF-8 transform) */
  {
    gridlock_formatter_desc_t fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.struct_size = (uint32_t)sizeof(fmt);
    fmt.priority = 50;
    fmt.mode = GRIDLOCK_FORMATTER_MODE_IN_PROCESS;
    fmt.timeout_ms = 2000u;
    fmt.formatter_id_utf8 = "toy-fmt";
    fmt.language_id_utf8 = "toy";
    fmt.extensions_utf8 = kToyExts;
    fmt.extension_count = 1u;
    fmt.format_utf8 = toy_format_utf8;
    rc = host->ide->register_formatter(host->host_ctx, &fmt, &st->formatter_handle);
    if (rc != GRIDLOCK_OK) goto fail;
  }

  /* 7. File-Tree Icon (compact ASCII badge) */
  {
    gridlock_file_icon_desc_t icon;
    memset(&icon, 0, sizeof(icon));
    icon.struct_size = (uint32_t)sizeof(icon);
    icon.priority = 50;
    icon.payload_kind = GRIDLOCK_FILE_ICON_BADGE;
    icon.case_sensitive = false;
    icon.icon_id_utf8 = "toy-lang-icon";
    icon.exact_filenames_utf8 = kToyManifests;
    icon.exact_filename_count = 1u;
    icon.extensions_utf8 = kToyDotExts;
    icon.extension_count = 1u;
    icon.badge_text_utf8 = "TOY";
    icon.badge_bg_role = GRIDLOCK_ICON_COLOR_ACCENT;
    icon.badge_fg_role = GRIDLOCK_ICON_COLOR_INVERSE_TEXT;
    rc = host->ide->register_file_icon(host->host_ctx, &icon, &st->icon_handle);
    if (rc != GRIDLOCK_OK) goto fail;
  }

  /* 8. Build-System Provider (`Toyfile` -> argv-only `toyc`) */
  {
    gridlock_build_provider_desc_t bp;
    memset(&bp, 0, sizeof(bp));
    bp.struct_size = (uint32_t)sizeof(bp);
    bp.precedence = 55;
    bp.requires_workspace_trust = true;
    bp.supports_reconfigure = false;
    bp.is_project_build_system = true;
    bp.provider_id_utf8 = "toybuild";
    bp.display_name_utf8 = "ToyBuild";
    bp.manifest_markers_utf8 = kToyManifests;
    bp.manifest_marker_count = 1u;
    bp.ignored_build_dirs_utf8 = kToyIgnoredDirs;
    bp.ignored_build_dir_count = 1u;
    bp.detect = toy_build_detect;
    bp.emit_steps = toy_build_emit_steps;
    rc = host->ide->register_build_provider(host->host_ctx, &bp, &st->build_handle);
    if (rc != GRIDLOCK_OK) goto fail;
  }

  /* 9. Compiler / Tool Diagnostic Parser (`toyc-diag`) */
  {
    gridlock_diag_parser_desc_t dp;
    memset(&dp, 0, sizeof(dp));
    dp.struct_size = (uint32_t)sizeof(dp);
    dp.priority = 50;
    dp.parser_id_utf8 = "toyc-diag";
    dp.language_id_utf8 = "toy";
    dp.build_provider_id_utf8 = "toybuild";
    dp.parse_line = toy_parse_diag_line;
    rc = host->ide->register_diagnostic_parser(host->host_ctx, &dp, &st->diag_parser_handle);
    if (rc != GRIDLOCK_OK) goto fail;
  }

  memset(out_desc, 0, sizeof(*out_desc));
  out_desc->api_version = GRIDLOCK_PLUGIN_API_VERSION;
  out_desc->struct_size = (uint32_t)sizeof(*out_desc);
  out_desc->plugin_id_utf8 = "org.gridlock.examples.lang_pack_template";
  out_desc->plugin_name_utf8 = "ToyLang Language Pack Template";
  out_desc->plugin_version_utf8 = "0.1.0";
  out_desc->description_utf8 =
      "Reference pure-C99 ABI v2.2 language pack demonstrating metadata, syntax/folding/outline, "
      "refactoring, LSP profile, formatting, file-tree icon, build provider, and diagnostic parsing.";
  out_desc->plugin_ctx = st;
  out_desc->shutdown = toy_lang_pack_shutdown;
  return GRIDLOCK_OK;

fail:
  toy_lang_pack_shutdown(st, host);
  return rc;
}
