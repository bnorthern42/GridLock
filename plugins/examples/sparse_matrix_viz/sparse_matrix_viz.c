/*
 * sparse_matrix_viz.c - Reference Pure-C99 GridLock v2.0 Native Visualizer Plugin
 *
 * Compiles strictly under `-std=c99 -Wall -Wextra -Wpedantic -Werror` with zero
 * C++ or Qt headers. Demonstrates `dbg->register_type_visualizer`, `keymap->register_command`,
 * `buf->open_virtual`, `buf->set_lines`, `buf->set_extmark`, and tracked `core->alloc_bytes`.
 */

#include "gridlock/plugin_api.h"

#include <ctype.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct SparseMatrixSummary {
  char name[64];
  char type_name[96];
  int32_t rank;
  uint64_t rows;
  uint64_t cols;
  uint64_t nnz;
  double density_pct;
} SparseMatrixSummary;

typedef struct SparseVizState {
  const gridlock_host_api_t* host;
  gridlock_buf_id_t summary_buf_id;
  uint32_t extmark_ns;
  SparseMatrixSummary history[16];
  size_t history_count;
} SparseVizState;

static bool parse_named_u64(const char* raw, const char* key, uint64_t* out_val) {
  const char* p = raw;
  const size_t key_len = strlen(key);
  if (raw == NULL || key == NULL || out_val == NULL) return false;
  while (*p != '\0') {
    const char* hit = strstr(p, key);
    if (hit == NULL) return false;
    if (hit > raw && (isalnum((unsigned char)hit[-1]) || hit[-1] == '_')) {
      p = hit + 1;
      continue;
    }
    p = hit + key_len;
    while (*p == ' ' || *p == '\t') ++p;
    if (*p != '=' && *p != ':') continue;
    ++p;
    while (*p == ' ' || *p == '\t') ++p;
    if (!isdigit((unsigned char)*p)) continue;
    *out_val = (uint64_t)strtoull(p, NULL, 10);
    return true;
  }
  return false;
}

static void record_matrix_summary(SparseVizState* st,
                                  int32_t rank,
                                  const char* name,
                                  const char* type_name,
                                  uint64_t rows,
                                  uint64_t cols,
                                  uint64_t nnz,
                                  double density_pct) {
  size_t idx = 0u;
  if (st == NULL) return;
  for (idx = 0u; idx < st->history_count; ++idx) {
    if (st->history[idx].rank == rank &&
        strcmp(st->history[idx].name, name != NULL ? name : "") == 0) {
      break;
    }
  }
  if (idx == st->history_count) {
    if (st->history_count < 16u) {
      st->history_count += 1u;
    } else {
      idx = 15u;
    }
  }
  (void)snprintf(st->history[idx].name, sizeof(st->history[idx].name), "%s",
                 name != NULL ? name : "matrix");
  (void)snprintf(st->history[idx].type_name, sizeof(st->history[idx].type_name), "%s",
                 type_name != NULL ? type_name : "SparseMatrix");
  st->history[idx].rank = rank;
  st->history[idx].rows = rows;
  st->history[idx].cols = cols;
  st->history[idx].nnz = nnz;
  st->history[idx].density_pct = density_pct;
}

static GridLockStatus GRIDLOCK_CALL sparse_matrix_format(
    void* plugin_ctx,
    const gridlock_host_api_t* host,
    const gridlock_visualizer_input_t* input,
    gridlock_visualizer_output_t* output) {
  SparseVizState* st = (SparseVizState*)plugin_ctx;
  uint64_t rows = 0u;
  uint64_t cols = 0u;
  uint64_t nnz = 0u;
  double density_pct = 0.0;
  char summary[128];
  char rows_buf[32];
  char cols_buf[32];
  char nnz_buf[32];
  char dens_buf[64];
  (void)host;

  if (input == NULL || output == NULL || output->set_summary == NULL || output->add_child == NULL) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }

  if (!parse_named_u64(input->raw_value_utf8, "rows", &rows)) {
    (void)parse_named_u64(input->raw_value_utf8, "height", &rows);
  }
  if (!parse_named_u64(input->raw_value_utf8, "cols", &cols)) {
    if (!parse_named_u64(input->raw_value_utf8, "width", &cols)) {
      cols = rows;
    }
  }
  if (!parse_named_u64(input->raw_value_utf8, "nnz", &nnz)) {
    (void)parse_named_u64(input->raw_value_utf8, "nonzeros", &nnz);
  }
  if (rows > 0u && cols > 0u) {
    density_pct = (100.0 * (double)nnz) / ((double)rows * (double)cols);
    if (density_pct < 0.0) density_pct = 0.0;
    if (density_pct > 100.0) density_pct = 100.0;
  }

  (void)snprintf(summary, sizeof(summary), "%llu x %llu, nnz=%llu",
                 (unsigned long long)rows, (unsigned long long)cols, (unsigned long long)nnz);
  (void)snprintf(rows_buf, sizeof(rows_buf), "%llu", (unsigned long long)rows);
  (void)snprintf(cols_buf, sizeof(cols_buf), "%llu", (unsigned long long)cols);
  (void)snprintf(nnz_buf, sizeof(nnz_buf), "%llu", (unsigned long long)nnz);
  (void)snprintf(dens_buf, sizeof(dens_buf), "%.2f%%", density_pct);

  (void)output->set_summary(output->writer_ctx, summary);
  (void)output->add_child(output->writer_ctx, "rows", rows_buf, "uint64_t");
  (void)output->add_child(output->writer_ctx, "cols", cols_buf, "uint64_t");
  (void)output->add_child(output->writer_ctx, "nnz", nnz_buf, "uint64_t");
  (void)output->add_child(output->writer_ctx, "density", dens_buf, "double");

  record_matrix_summary(st, input->rank, input->name_utf8, input->type_utf8,
                        rows, cols, nnz, density_pct);
  return GRIDLOCK_OK;
}

static GridLockStatus GRIDLOCK_CALL cmd_open_matrix_summary(
    void* plugin_ctx,
    const char* command_id_utf8,
    const char* args_utf8) {
  SparseVizState* st = (SparseVizState*)plugin_ctx;
  char line_storage[20][640];
  const char* lines[20];
  size_t line_count = 0u;
  size_t i = 0u;
  gridlock_extmark_desc_t ext;
  uint32_t ext_id = 0u;
  (void)command_id_utf8;
  (void)args_utf8;

  if (st == NULL || st->host == NULL || st->host->buf == NULL) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }

  if (st->summary_buf_id == GRIDLOCK_INVALID_BUF_ID) {
    if (st->host->buf->open_virtual(
            st->host->host_ctx,
            "gridlock://matrix-summary",
            "Sparse Matrix Summary",
            GRIDLOCK_BUF_FLAG_READONLY | GRIDLOCK_BUF_FLAG_SCRATCH | GRIDLOCK_BUF_FLAG_FOCUS_TAB,
            &st->summary_buf_id) != GRIDLOCK_OK) {
      return GRIDLOCK_ERR_EVAL_FAILED;
    }
  }

  (void)snprintf(line_storage[line_count], sizeof(line_storage[0]),
                 "GridLock Sparse Matrix Visualizer Summary");
  lines[line_count] = line_storage[line_count];
  line_count += 1u;

  (void)snprintf(line_storage[line_count], sizeof(line_storage[0]),
                 "------------------------------------------------------------");
  lines[line_count] = line_storage[line_count];
  line_count += 1u;

  if (st->history_count == 0u) {
    (void)snprintf(line_storage[line_count], sizeof(line_storage[0]),
                   "(No sparse matrices inspected yet - pause on a SparseMatrix frame)");
    lines[line_count] = line_storage[line_count];
    line_count += 1u;
  } else {
    for (i = 0u; i < st->history_count && line_count < 20u; ++i) {
      const SparseMatrixSummary* m = &st->history[i];
      (void)snprintf(line_storage[line_count], sizeof(line_storage[0]),
                     "Rank %d | %s (%s): %llu x %llu, nnz=%llu (density=%.2f%%)",
                     (int)m->rank, m->name, m->type_name,
                     (unsigned long long)m->rows, (unsigned long long)m->cols,
                     (unsigned long long)m->nnz, m->density_pct);
      lines[line_count] = line_storage[line_count];
      line_count += 1u;
    }
  }

  (void)st->host->buf->set_lines(st->host->host_ctx, st->summary_buf_id, 0, -1, lines, line_count);

  if (st->extmark_ns == 0u) {
    (void)st->host->buf->create_namespace(st->host->host_ctx, "viz.sparse_matrix", &st->extmark_ns);
  }
  if (st->extmark_ns != 0u) {
    (void)st->host->buf->clear_namespace(st->host->host_ctx, st->summary_buf_id, st->extmark_ns);
    memset(&ext, 0, sizeof(ext));
    ext.struct_size = (uint32_t)sizeof(ext);
    ext.line = 1u;
    ext.col = 0u;
    ext.sign_text_utf8 = "MX";
    ext.sign_hl_token_utf8 = "accent";
    ext.virt_text_utf8 = "[C99 ABI v2.0]";
    ext.virt_text_hl_token_utf8 = "info";
    ext.virt_text_pos = GRIDLOCK_VIRT_TEXT_EOL;
    (void)st->host->buf->set_extmark(st->host->host_ctx, st->summary_buf_id, st->extmark_ns, &ext, &ext_id);
  }

  return GRIDLOCK_OK;
}

static void GRIDLOCK_CALL sparse_viz_shutdown(void* plugin_ctx, const gridlock_host_api_t* host) {
  if (plugin_ctx != NULL && host != NULL && host->core != NULL && host->core->free_bytes != NULL) {
    host->core->free_bytes(host->host_ctx, plugin_ctx);
  }
}

GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(
    const gridlock_host_api_t* host,
    gridlock_plugin_descriptor_t* out_desc) {
  SparseVizState* st = NULL;
  gridlock_type_visualizer_desc_t vis;
  gridlock_command_desc_t cmd;

  if (host == NULL || out_desc == NULL) return GRIDLOCK_ERR_INVALID_ARG;
  if (host->api_version != GRIDLOCK_PLUGIN_API_VERSION ||
      host->struct_size < (uint32_t)sizeof(gridlock_host_api_t) ||
      host->core == NULL || host->buf == NULL || host->keymap == NULL || host->dbg == NULL) {
    return GRIDLOCK_ERR_ABI_MISMATCH;
  }

  st = (SparseVizState*)host->core->alloc_bytes(host->host_ctx, sizeof(SparseVizState));
  if (st == NULL) return GRIDLOCK_ERR_MEMORY_READ_FAILED;
  memset(st, 0, sizeof(*st));
  st->host = host;

  memset(&vis, 0, sizeof(vis));
  vis.struct_size = (uint32_t)sizeof(vis);
  vis.visualizer_id_utf8 = "viz.sparse_matrix";
  vis.type_regex_utf8 = "(mfem::|Eigen::)?SparseMatrix|CSRMatrix";
  vis.priority = 20;
  vis.format_fn = &sparse_matrix_format;
  vis.plugin_ctx = st;
  (void)host->dbg->register_type_visualizer(host->host_ctx, &vis);

  memset(&cmd, 0, sizeof(cmd));
  cmd.struct_size = (uint32_t)sizeof(cmd);
  cmd.command_id_utf8 = "viz.matrix_summary";
  cmd.title_utf8 = "Matrix Viz: Open Sparse Matrix Summary";
  cmd.description_utf8 = "Open a read-only virtual buffer summarizing inspected sparse matrices.";
  cmd.callback = &cmd_open_matrix_summary;
  cmd.plugin_ctx = st;
  (void)host->keymap->register_command(host->host_ctx, &cmd);

  out_desc->api_version = GRIDLOCK_PLUGIN_API_VERSION;
  out_desc->struct_size = (uint32_t)sizeof(gridlock_plugin_descriptor_t);
  out_desc->reserved_flags = 0u;
  out_desc->plugin_id_utf8 = "org.gridlock.examples.sparse_matrix_viz";
  out_desc->plugin_name_utf8 = "Sparse Matrix & CSR Visualizer (C99 Reference)";
  out_desc->plugin_version_utf8 = "2.0.0";
  out_desc->description_utf8 =
      "Reference pure-C99 v2.0 plugin formatting SparseMatrix/CSRMatrix variables and summary buffers.";
  out_desc->plugin_ctx = st;
  out_desc->shutdown = &sparse_viz_shutdown;
  return GRIDLOCK_OK;
}
