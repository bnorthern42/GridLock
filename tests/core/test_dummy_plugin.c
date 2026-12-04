/*
 * test_dummy_plugin.c - Pure C99 v2.0 Test Plugin for GridLock Milestone 1
 *
 * Exercises `gridlock_host_api_t` v2.0 (`core`, `buf`, `keymap`, `autocmd`),
 * ELF constructor canary gating (`GRIDLOCK_TEST_CTOR_MARKER_FILE`), and legacy
 * v1.0 (`0x00010000u`) ABI rejection when built with `-DGRIDLOCK_TEST_BAD_ABI_MAJOR=1`.
 */

#include "gridlock/plugin_api.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(GRIDLOCK_MESON_PLUGIN_BUILD)
/* Emits a deterministic -Wunused-variable diagnostic when built out-of-tree by PluginInstaller. */
static int dummy_installer_warning_probe = 42;
#endif

#if defined(__GNUC__) || defined(__clang__)
__attribute__((constructor))
static void dummy_elf_constructor_canary(void) {
  const char* marker_path = getenv("GRIDLOCK_TEST_CTOR_MARKER_FILE");
  if (marker_path != NULL && marker_path[0] != '\0') {
    FILE* fp = fopen(marker_path, "wb");
    if (fp != NULL) {
      (void)fputs("elf_ctor_executed\n", fp);
      (void)fclose(fp);
    }
  }
}
#endif

typedef struct DummyV2State {
  const gridlock_host_api_t* host;
  void* tracked_scratch;
  gridlock_buf_id_t status_buf_id;
  gridlock_panel_id_t audit_panel_id;
  gridlock_panel_id_t canvas_panel_id;
  gridlock_popup_id_t detail_popup_id;
  uint32_t extmark_ns;
  uint32_t extmark_id;
  uint32_t diag_ns;
  int32_t inspect_ring_calls;
  int32_t deferred_ticks;
  int32_t hook_order[4];
  int32_t hook_count;
  bool low_prio_observed_veto;
} DummyV2State;

static void GRIDLOCK_CALL dummy_canvas_click_cb(
    void* user_data,
    gridlock_panel_id_t panel_id,
    float world_x,
    float world_y,
    int32_t grid_row,
    int32_t grid_col,
    int32_t button) {
  DummyV2State* st = (DummyV2State*)user_data;
  char msg[160];
  (void)panel_id;
  (void)world_x;
  (void)world_y;
  if (st != NULL && st->host != NULL && st->host->core != NULL && st->host->core->log_message != NULL) {
    (void)snprintf(msg, sizeof(msg), "canvas:click:row=%d:col=%d:btn=%d",
                   (int)grid_row, (int)grid_col, (int)button);
    (void)st->host->core->log_message(st->host->host_ctx, GRIDLOCK_LOG_INFO, msg);
  }
}

static void GRIDLOCK_CALL dummy_deferred_cb(void* user_data) {
  DummyV2State* st = (DummyV2State*)user_data;
  if (st != NULL) {
    st->deferred_ticks += 1;
    if (st->host != NULL && st->host->core != NULL && st->host->core->log_message != NULL) {
      (void)st->host->core->log_message(st->host->host_ctx, GRIDLOCK_LOG_INFO, "dummy_v2:deferred_tick");
    }
  }
}

static GridLockStatus GRIDLOCK_CALL dummy_inspect_ring_cmd(
    void* plugin_ctx,
    const char* command_id_utf8,
    const char* args_utf8) {
  DummyV2State* st = (DummyV2State*)plugin_ctx;
  char msg[256];
  if (st == NULL || st->host == NULL || st->host->core == NULL || command_id_utf8 == NULL) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  st->inspect_ring_calls += 1;
  (void)snprintf(msg, sizeof(msg), "cmd:%s:calls=%d:args=%s",
                 command_id_utf8, (int)st->inspect_ring_calls,
                 (args_utf8 != NULL) ? args_utf8 : "");
  (void)st->host->core->log_message(st->host->host_ctx, GRIDLOCK_LOG_INFO, msg);
  return GRIDLOCK_OK;
}

static GridLockStatus GRIDLOCK_CALL dummy_write_pre_prio10(
    void* plugin_ctx,
    const gridlock_autocmd_event_t* event) {
  DummyV2State* st = (DummyV2State*)plugin_ctx;
  if (st == NULL || event == NULL) return GRIDLOCK_ERR_INVALID_ARG;
  if (st->hook_count < 4) st->hook_order[st->hook_count++] = 10;
  if (event->file_or_uri_utf8 != NULL && strstr(event->file_or_uri_utf8, "veto_me") != NULL) {
    if (event->veto != NULL) {
      *event->veto = true;
    }
  }
  if (st->host != NULL && st->host->core != NULL) {
    (void)st->host->core->log_message(st->host->host_ctx, GRIDLOCK_LOG_INFO, "autocmd:prio10");
  }
  return GRIDLOCK_OK;
}

static GridLockStatus GRIDLOCK_CALL dummy_write_pre_prio50(
    void* plugin_ctx,
    const gridlock_autocmd_event_t* event) {
  DummyV2State* st = (DummyV2State*)plugin_ctx;
  char msg[128];
  if (st == NULL || event == NULL) return GRIDLOCK_ERR_INVALID_ARG;
  if (st->hook_count < 4) st->hook_order[st->hook_count++] = 50;
  st->low_prio_observed_veto = (event->veto != NULL && *event->veto);
  if (st->host != NULL && st->host->core != NULL) {
    (void)snprintf(msg, sizeof(msg), "autocmd:prio50:veto=%d", st->low_prio_observed_veto ? 1 : 0);
    (void)st->host->core->log_message(st->host->host_ctx, GRIDLOCK_LOG_INFO, msg);
  }
  return GRIDLOCK_OK;
}

static GridLockStatus GRIDLOCK_CALL dummy_mode_changed_hook(
    void* plugin_ctx,
    const gridlock_autocmd_event_t* event) {
  DummyV2State* st = (DummyV2State*)plugin_ctx;
  char msg[96];
  if (st == NULL || event == NULL) return GRIDLOCK_ERR_INVALID_ARG;
  if (st->host != NULL && st->host->core != NULL) {
    (void)snprintf(msg, sizeof(msg), "autocmd:mode_changed:%d->%d",
                   (int)event->old_mode, (int)event->new_mode);
    (void)st->host->core->log_message(st->host->host_ctx, GRIDLOCK_LOG_INFO, msg);
  }
  return GRIDLOCK_OK;
}

static GridLockStatus GRIDLOCK_CALL dummy_mfem_sparse_visualizer(
    void* plugin_ctx,
    const gridlock_host_api_t* host,
    const gridlock_visualizer_input_t* input,
    gridlock_visualizer_output_t* output) {
  (void)plugin_ctx;
  (void)host;
  if (input == NULL || output == NULL || output->set_summary == NULL || output->add_child == NULL) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  (void)output->set_summary(output->writer_ctx, "nnz=42, rows=6");
  (void)output->add_child(output->writer_ctx, "nnz", "42", "int");
  (void)output->add_child(output->writer_ctx, "rows", "6", "int");
  return GRIDLOCK_OK;
}

static GridLockStatus GRIDLOCK_CALL dummy_debug_launch_pre_hook(
    void* plugin_ctx,
    const gridlock_autocmd_event_t* event) {
  DummyV2State* st = (DummyV2State*)plugin_ctx;
  if (st == NULL || event == NULL) return GRIDLOCK_ERR_INVALID_ARG;
  if (event->file_or_uri_utf8 != NULL && strstr(event->file_or_uri_utf8, "veto_launch") != NULL) {
    if (event->veto != NULL) *event->veto = true;
    if (st->host != NULL && st->host->core != NULL) {
      (void)st->host->core->log_message(st->host->host_ctx, GRIDLOCK_LOG_INFO, "autocmd:debug_launch_pre:veto=1");
    }
  }
  return GRIDLOCK_OK;
}

static GridLockStatus GRIDLOCK_CALL dummy_rank_stopped_hook(
    void* plugin_ctx,
    const gridlock_autocmd_event_t* event) {
  DummyV2State* st = (DummyV2State*)plugin_ctx;
  char msg[128];
  if (st == NULL || event == NULL) return GRIDLOCK_ERR_INVALID_ARG;
  if (st->host != NULL && st->host->core != NULL) {
    (void)snprintf(msg, sizeof(msg), "autocmd:rank_stopped:rank=%d:reason=%s",
                   (int)event->rank_id,
                   event->reason_utf8 != NULL ? event->reason_utf8 : "");
    (void)st->host->core->log_message(st->host->host_ctx, GRIDLOCK_LOG_INFO, msg);
  }
  return GRIDLOCK_OK;
}

static GridLockStatus GRIDLOCK_CALL dummy_lint_buf_read_hook(
    void* plugin_ctx,
    const gridlock_autocmd_event_t* event) {
  DummyV2State* st = (DummyV2State*)plugin_ctx;
  gridlock_mark_info_t minfo;
  gridlock_diagnostic_item_t ditem;
  char msg[160];
  if (st == NULL || event == NULL || st->host == NULL) return GRIDLOCK_ERR_INVALID_ARG;
  if (st->host->marks_regs != NULL && st->host->marks_regs->set_mark != NULL &&
      st->host->marks_regs->get_mark != NULL) {
    if (st->host->marks_regs->set_mark(st->host->host_ctx, 'M', event->buffer_id, 12u, 4u) == GRIDLOCK_OK) {
      memset(&minfo, 0, sizeof(minfo));
      minfo.struct_size = (uint32_t)sizeof(minfo);
      if (st->host->marks_regs->get_mark(st->host->host_ctx, 'M', &minfo) == GRIDLOCK_OK &&
          st->host->core != NULL) {
        (void)snprintf(msg, sizeof(msg), "extras:mark_%c:line=%u:col=%u",
                       minfo.mark_char, (unsigned)minfo.line, (unsigned)minfo.col);
        (void)st->host->core->log_message(st->host->host_ctx, GRIDLOCK_LOG_INFO, msg);
      }
    }
  }
  if (st->host->diag != NULL && st->host->diag->set_diagnostics != NULL) {
    memset(&ditem, 0, sizeof(ditem));
    ditem.struct_size = (uint32_t)sizeof(ditem);
    ditem.line = 8u;
    ditem.col = 2u;
    ditem.end_col = 20u;
    ditem.severity = GRIDLOCK_DIAG_WARNING;
    ditem.code_utf8 = "MPI001";
    ditem.message_utf8 = "Unmatched MPI_Isend without MPI_Wait";
    (void)st->host->diag->set_diagnostics(st->host->host_ctx, event->buffer_id, st->diag_ns, &ditem, 1u);
  }
  return GRIDLOCK_OK;
}

static GridLockStatus GRIDLOCK_CALL dummy_on_session_start(
    void* plugin_ctx,
    const gridlock_host_api_t* host,
    int32_t rank_count) {
  char msg[96];
  (void)plugin_ctx;
  if (host == NULL || host->core == NULL) return GRIDLOCK_ERR_INVALID_ARG;
  (void)snprintf(msg, sizeof(msg), "session_start:ranks=%d", (int)rank_count);
  return host->core->log_message(host->host_ctx, GRIDLOCK_LOG_INFO, msg);
}

static GridLockStatus GRIDLOCK_CALL dummy_on_rank_stopped(
    void* plugin_ctx,
    const gridlock_host_api_t* host,
    const GridLockStopInfo* stop_info) {
  char msg[128];
  (void)plugin_ctx;
  if (host == NULL || host->core == NULL || stop_info == NULL) return GRIDLOCK_ERR_INVALID_ARG;
  (void)snprintf(msg, sizeof(msg), "rank_stopped:rank=%d:line=%d",
                 (int)stop_info->rank, (int)stop_info->line);
  return host->core->log_message(host->host_ctx, GRIDLOCK_LOG_INFO, msg);
}

static void GRIDLOCK_CALL dummy_on_shutdown(
    void* plugin_ctx,
    const gridlock_host_api_t* host) {
  DummyV2State* st = (DummyV2State*)plugin_ctx;
  if (st != NULL && host != NULL && host->core != NULL) {
    if (st->tracked_scratch != NULL) {
      host->core->free_bytes(host->host_ctx, st->tracked_scratch);
      st->tracked_scratch = NULL;
    }
    host->core->free_bytes(host->host_ctx, st);
  }
}

GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(
    const gridlock_host_api_t* host,
    gridlock_plugin_descriptor_t* out_desc) {
  DummyV2State* st = NULL;
  const char* init_lines[3];
  gridlock_extmark_desc_t ext;
  gridlock_command_desc_t cmd;
  gridlock_keymap_desc_t km_emacs;
  gridlock_keymap_desc_t km_vim;
  gridlock_autocmd_desc_t ac_hi;
  gridlock_autocmd_desc_t ac_lo;
  gridlock_autocmd_desc_t ac_mode;
  gridlock_autocmd_desc_t ac_launch_pre;
  gridlock_autocmd_desc_t ac_rank_stop;
  gridlock_autocmd_desc_t ac_lint_read;
  gridlock_type_visualizer_desc_t vis;
  gridlock_rank_badge_desc_t badge;
  gridlock_panel_desc_t panel;
  gridlock_panel_row_t panel_rows[2];
  gridlock_status_segment_desc_t seg;
  gridlock_popup_desc_t popup;
  const char* cols[3];
  const char* row0_cells[3];
  const char* row1_cells[3];
  uint64_t hook_id = 0u;
  char dir_buf[256];
  char reg_buf[128];
  char reg_log[160];
  size_t dir_len = 0u;
  size_t reg_len = 0u;
  bool trusted = false;

  if (host == NULL || out_desc == NULL) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }

#if defined(GRIDLOCK_TEST_BAD_ABI_PLUGIN) || defined(GRIDLOCK_TEST_BAD_ABI_MAJOR)
  out_desc->api_version = GRIDLOCK_MAKE_API_VERSION(1u, 0u);
  out_desc->struct_size = (uint32_t)sizeof(gridlock_plugin_descriptor_t);
  out_desc->plugin_id_utf8 = "org.gridlock.test.bad_abi_v1";
  out_desc->plugin_name_utf8 = "Legacy v1.0 Plugin";
  out_desc->plugin_version_utf8 = "1.0.0";
  out_desc->description_utf8 = "Intentionally reports legacy ABI v1.0 for rejection tests.";
  return GRIDLOCK_OK;
#endif

  if (host->api_version != GRIDLOCK_PLUGIN_API_VERSION ||
      host->struct_size < (uint32_t)sizeof(gridlock_host_api_t) ||
      host->core == NULL || host->buf == NULL || host->keymap == NULL || host->autocmd == NULL) {
    return GRIDLOCK_ERR_ABI_MISMATCH;
  }

  st = (DummyV2State*)host->core->alloc_bytes(host->host_ctx, sizeof(DummyV2State));
  if (st == NULL) return GRIDLOCK_ERR_MEMORY_READ_FAILED;
  memset(st, 0, sizeof(*st));
  st->host = host;
  st->tracked_scratch = host->core->alloc_bytes(host->host_ctx, 128u);
  if (st->tracked_scratch == NULL) {
    host->core->free_bytes(host->host_ctx, st);
    return GRIDLOCK_ERR_MEMORY_READ_FAILED;
  }

  (void)host->core->get_config_dir(host->host_ctx, dir_buf, sizeof(dir_buf), &dir_len);
  (void)host->core->is_workspace_trusted(host->host_ctx, &trusted);
  (void)host->core->defer_fn(host->host_ctx, 0u, &dummy_deferred_cb, st);

  init_lines[0] = "MPI Ring Status: HEALTHY";
  init_lines[1] = "Rank 0 -> Rank 1: 0 pending Isend";
  init_lines[2] = "Rank 1 -> Rank 0: synchronized";
  if (host->buf->open_virtual(host->host_ctx, "gridlock://mpi-status", "MPI Status",
                              GRIDLOCK_BUF_FLAG_READONLY | GRIDLOCK_BUF_FLAG_SCRATCH,
                              &st->status_buf_id) == GRIDLOCK_OK) {
    (void)host->buf->set_lines(host->host_ctx, st->status_buf_id, 0, -1, init_lines, 3u);
    if (host->buf->create_namespace(host->host_ctx, "dummy.mpi", &st->extmark_ns) == GRIDLOCK_OK) {
      memset(&ext, 0, sizeof(ext));
      ext.struct_size = (uint32_t)sizeof(ext);
      ext.line = 2u;
      ext.col = 0u;
      ext.sign_text_utf8 = "R0";
      ext.sign_hl_token_utf8 = "accent";
      ext.virt_text_utf8 = "[0.12 ms latency]";
      ext.virt_text_hl_token_utf8 = "warning";
      ext.virt_text_pos = GRIDLOCK_VIRT_TEXT_EOL;
      ext.line_hl_token_utf8 = "accent";
      (void)host->buf->set_extmark(host->host_ctx, st->status_buf_id, st->extmark_ns, &ext, &st->extmark_id);
    }
  }

  memset(&cmd, 0, sizeof(cmd));
  cmd.struct_size = (uint32_t)sizeof(cmd);
  cmd.command_id_utf8 = "mpi.inspect_ring";
  cmd.title_utf8 = "MPI: Inspect Ring Topology";
  cmd.description_utf8 = "Inspect MPI ring status buffer and rank latency";
  cmd.callback = &dummy_inspect_ring_cmd;
  cmd.plugin_ctx = st;
  (void)host->keymap->register_command(host->host_ctx, &cmd);

  memset(&km_emacs, 0, sizeof(km_emacs));
  km_emacs.struct_size = (uint32_t)sizeof(km_emacs);
  km_emacs.mode = GRIDLOCK_KEYMAP_MODE_GLOBAL;
  km_emacs.lhs_utf8 = "C-c m r";
  km_emacs.command_id_utf8 = "mpi.inspect_ring";
  km_emacs.args_utf8 = "emacs";
  km_emacs.desc_utf8 = "Inspect MPI ring (Emacs chord)";
  (void)host->keymap->set_keymap(host->host_ctx, &km_emacs);

  memset(&km_vim, 0, sizeof(km_vim));
  km_vim.struct_size = (uint32_t)sizeof(km_vim);
  km_vim.mode = GRIDLOCK_KEYMAP_MODE_NORMAL;
  km_vim.lhs_utf8 = "<leader>mr";
  km_vim.command_id_utf8 = "mpi.inspect_ring";
  km_vim.args_utf8 = "vim";
  km_vim.desc_utf8 = "Inspect MPI ring (Normal leader)";
  (void)host->keymap->set_keymap(host->host_ctx, &km_vim);

  memset(&ac_lo, 0, sizeof(ac_lo));
  ac_lo.struct_size = (uint32_t)sizeof(ac_lo);
  ac_lo.event_kind = GRIDLOCK_AUTOCMD_BUF_WRITE_PRE;
  ac_lo.priority = 50;
  ac_lo.pattern_utf8 = "*";
  ac_lo.group_utf8 = "dummy.write_guard";
  ac_lo.callback = &dummy_write_pre_prio50;
  ac_lo.plugin_ctx = st;
  (void)host->autocmd->subscribe(host->host_ctx, &ac_lo, &hook_id);

  memset(&ac_hi, 0, sizeof(ac_hi));
  ac_hi.struct_size = (uint32_t)sizeof(ac_hi);
  ac_hi.event_kind = GRIDLOCK_AUTOCMD_BUF_WRITE_PRE;
  ac_hi.priority = 10;
  ac_hi.pattern_utf8 = "*";
  ac_hi.group_utf8 = "dummy.write_guard";
  ac_hi.callback = &dummy_write_pre_prio10;
  ac_hi.plugin_ctx = st;
  (void)host->autocmd->subscribe(host->host_ctx, &ac_hi, &hook_id);

  memset(&ac_mode, 0, sizeof(ac_mode));
  ac_mode.struct_size = (uint32_t)sizeof(ac_mode);
  ac_mode.event_kind = GRIDLOCK_AUTOCMD_MODE_CHANGED;
  ac_mode.priority = 0;
  ac_mode.pattern_utf8 = "*";
  ac_mode.group_utf8 = "dummy.mode_guard";
  ac_mode.callback = &dummy_mode_changed_hook;
  ac_mode.plugin_ctx = st;
  (void)host->autocmd->subscribe(host->host_ctx, &ac_mode, &hook_id);

  memset(&ac_launch_pre, 0, sizeof(ac_launch_pre));
  ac_launch_pre.struct_size = (uint32_t)sizeof(ac_launch_pre);
  ac_launch_pre.event_kind = GRIDLOCK_AUTOCMD_DEBUG_LAUNCH_PRE;
  ac_launch_pre.priority = 10;
  ac_launch_pre.pattern_utf8 = "*";
  ac_launch_pre.group_utf8 = "dummy.dbg_guard";
  ac_launch_pre.callback = &dummy_debug_launch_pre_hook;
  ac_launch_pre.plugin_ctx = st;
  (void)host->autocmd->subscribe(host->host_ctx, &ac_launch_pre, &hook_id);

  memset(&ac_rank_stop, 0, sizeof(ac_rank_stop));
  ac_rank_stop.struct_size = (uint32_t)sizeof(ac_rank_stop);
  ac_rank_stop.event_kind = GRIDLOCK_AUTOCMD_RANK_STOPPED;
  ac_rank_stop.priority = 10;
  ac_rank_stop.pattern_utf8 = "*";
  ac_rank_stop.group_utf8 = "dummy.dbg_guard";
  ac_rank_stop.callback = &dummy_rank_stopped_hook;
  ac_rank_stop.plugin_ctx = st;
  (void)host->autocmd->subscribe(host->host_ctx, &ac_rank_stop, &hook_id);

  (void)host->buf->create_namespace(host->host_ctx, "dummy.mpi_lint", &st->diag_ns);
  memset(&ac_lint_read, 0, sizeof(ac_lint_read));
  ac_lint_read.struct_size = (uint32_t)sizeof(ac_lint_read);
  ac_lint_read.event_kind = GRIDLOCK_AUTOCMD_BUF_READ_POST;
  ac_lint_read.priority = 10;
  ac_lint_read.pattern_utf8 = "*lint_target*";
  ac_lint_read.group_utf8 = "dummy.lint_guard";
  ac_lint_read.callback = &dummy_lint_buf_read_hook;
  ac_lint_read.plugin_ctx = st;
  (void)host->autocmd->subscribe(host->host_ctx, &ac_lint_read, &hook_id);

  if (host->marks_regs != NULL && host->marks_regs->set_register != NULL &&
      host->marks_regs->get_register != NULL) {
    if (host->marks_regs->set_register(host->host_ctx, 'a',
                                       "MPI_Allreduce(send, recv, n, MPI_DOUBLE, MPI_SUM, comm);") == GRIDLOCK_OK) {
      memset(reg_buf, 0, sizeof(reg_buf));
      if (host->marks_regs->get_register(host->host_ctx, 'a', reg_buf, sizeof(reg_buf), &reg_len) == GRIDLOCK_OK) {
        (void)snprintf(reg_log, sizeof(reg_log), "extras:reg_a=%s", reg_buf);
        (void)host->core->log_message(host->host_ctx, GRIDLOCK_LOG_INFO, reg_log);
      }
    }
  }

  if (host->dbg != NULL) {
    memset(&vis, 0, sizeof(vis));
    vis.struct_size = (uint32_t)sizeof(vis);
    vis.visualizer_id_utf8 = "dummy.mfem.sparse";
    vis.type_regex_utf8 = "mfem::SparseMatrix";
    vis.priority = 10;
    vis.format_fn = &dummy_mfem_sparse_visualizer;
    vis.plugin_ctx = st;
    if (host->dbg->register_type_visualizer != NULL) {
      (void)host->dbg->register_type_visualizer(host->host_ctx, &vis);
    }
    memset(&badge, 0, sizeof(badge));
    badge.struct_size = (uint32_t)sizeof(badge);
    badge.rank = 2;
    badge.badge_text_utf8 = "SKEW";
    badge.tooltip_utf8 = "MPI load skew detected on Rank 2";
    badge.severity = GRIDLOCK_BADGE_WARNING;
    if (host->dbg->set_rank_badge != NULL) {
      (void)host->dbg->set_rank_badge(host->host_ctx, &badge);
    }
  }

  if (host->ui != NULL) {
    cols[0] = "Rank";
    cols[1] = "Collective";
    cols[2] = "Status";
    memset(&panel, 0, sizeof(panel));
    panel.struct_size = (uint32_t)sizeof(panel);
    panel.panel_key_utf8 = "mpi.collective_audit";
    panel.title_utf8 = "MPI Collective Audit";
    panel.kind = GRIDLOCK_PANEL_TABLE;
    panel.dock_area = GRIDLOCK_PANEL_DOCK_BOTTOM;
    panel.column_headers_utf8 = cols;
    panel.column_count = 3u;
    if (host->ui->create_panel != NULL &&
        host->ui->create_panel(host->host_ctx, &panel, &st->audit_panel_id) == GRIDLOCK_OK) {
      row0_cells[0] = "0";
      row0_cells[1] = "MPI_Allreduce";
      row0_cells[2] = "OK";
      row1_cells[0] = "1";
      row1_cells[1] = "MPI_Allreduce";
      row1_cells[2] = "STALLED";
      memset(panel_rows, 0, sizeof(panel_rows));
      panel_rows[0].struct_size = (uint32_t)sizeof(gridlock_panel_row_t);
      panel_rows[0].row_id_utf8 = "r0";
      panel_rows[0].cells_utf8 = row0_cells;
      panel_rows[0].cell_count = 3u;
      panel_rows[0].color_token_utf8 = "success";
      panel_rows[1].struct_size = (uint32_t)sizeof(gridlock_panel_row_t);
      panel_rows[1].row_id_utf8 = "r1";
      panel_rows[1].cells_utf8 = row1_cells;
      panel_rows[1].cell_count = 3u;
      panel_rows[1].color_token_utf8 = "warning";
      if (host->ui->update_panel_rows != NULL) {
        (void)host->ui->update_panel_rows(host->host_ctx, st->audit_panel_id, panel_rows, 2u);
      }
    }

    memset(&seg, 0, sizeof(seg));
    seg.struct_size = (uint32_t)sizeof(seg);
    seg.segment_id_utf8 = "mpi.audit";
    seg.text_utf8 = "2 collectives";
    seg.tooltip_utf8 = "2 MPI collectives audited";
    seg.color_token_utf8 = "warning";
    seg.priority = 10;
    if (host->ui->set_status_segment != NULL) {
      (void)host->ui->set_status_segment(host->host_ctx, &seg);
    }

    memset(&popup, 0, sizeof(popup));
    popup.struct_size = (uint32_t)sizeof(popup);
    popup.title_utf8 = "Rank 0 Ring Detail";
    popup.body_utf8 = "0.12 ms RTT across ring";
    popup.anchor_buffer_id = st->status_buf_id;
    popup.anchor_line = 2u;
    popup.anchor_col = 0u;
    popup.width_px = 260u;
    popup.height_px = 76u;
    popup.border = true;
    popup.focusable = false;
    if (host->ui->open_popup != NULL) {
      (void)host->ui->open_popup(host->host_ctx, &popup, &st->detail_popup_id);
    }

    /* Retained-mode 2D canvas: vector draw list + 4x4 Viridis scalar heatmap + click handler. */
    {
      gridlock_panel_desc_t cpanel;
      gridlock_point_f_t poly_pts[4];
      gridlock_draw_cmd_t cmds[4];
      float grid4x4[16];
      uint32_t i = 0u;
      memset(&cpanel, 0, sizeof(cpanel));
      cpanel.struct_size = (uint32_t)sizeof(cpanel);
      cpanel.panel_key_utf8 = "mpi.field_canvas";
      cpanel.title_utf8 = "MPI Field Canvas";
      cpanel.kind = GRIDLOCK_PANEL_CANVAS;
      cpanel.dock_area = GRIDLOCK_PANEL_DOCK_BOTTOM;
      if (host->ui->create_panel != NULL &&
          host->ui->create_panel(host->host_ctx, &cpanel, &st->canvas_panel_id) == GRIDLOCK_OK) {
        poly_pts[0].x = 0.0f; poly_pts[0].y = 0.0f;
        poly_pts[1].x = 1.0f; poly_pts[1].y = 0.6f;
        poly_pts[2].x = 2.0f; poly_pts[2].y = 1.4f;
        poly_pts[3].x = 3.0f; poly_pts[3].y = 2.5f;
        memset(cmds, 0, sizeof(cmds));
        cmds[0].struct_size = (uint32_t)sizeof(gridlock_draw_cmd_t);
        cmds[0].op = GRIDLOCK_DRAW_CLEAR;
        cmds[0].rgba_fill = 0x16181DFFu;
        cmds[1].struct_size = (uint32_t)sizeof(gridlock_draw_cmd_t);
        cmds[1].op = GRIDLOCK_DRAW_POLYLINE;
        cmds[1].rgba_stroke = 0x38BDF8FFu;
        cmds[1].stroke_width = 2.0f;
        cmds[1].points = poly_pts;
        cmds[1].point_count = 4u;
        cmds[2].struct_size = (uint32_t)sizeof(gridlock_draw_cmd_t);
        cmds[2].op = GRIDLOCK_DRAW_RECT;
        cmds[2].x = 0.25f; cmds[2].y = 0.25f; cmds[2].w = 1.5f; cmds[2].h = 1.0f;
        cmds[2].rgba_stroke = 0xF59E0BFFu;
        cmds[2].rgba_fill = 0xF59E0B44u;
        cmds[2].stroke_width = 1.5f;
        cmds[3].struct_size = (uint32_t)sizeof(gridlock_draw_cmd_t);
        cmds[3].op = GRIDLOCK_DRAW_TEXT;
        cmds[3].x = 0.5f; cmds[3].y = 0.5f;
        cmds[3].rgba_stroke = 0xE2E8F0FFu;
        cmds[3].text_utf8 = "Residual";
        cmds[3].font_pt = 9.0f;
        if (host->ui->canvas_submit_commands != NULL) {
          (void)host->ui->canvas_submit_commands(host->host_ctx, st->canvas_panel_id, cmds, 4u);
        }
        for (i = 0u; i < 16u; ++i) grid4x4[i] = (float)i / 15.0f;
        if (host->ui->canvas_blit_scalar_grid != NULL) {
          (void)host->ui->canvas_blit_scalar_grid(
              host->host_ctx, st->canvas_panel_id, grid4x4, 4u, 4u, 0.0f, 1.0f, GRIDLOCK_CMAP_VIRIDIS);
        }
        if (host->ui->canvas_set_click_handler != NULL) {
          (void)host->ui->canvas_set_click_handler(host->host_ctx, st->canvas_panel_id, &dummy_canvas_click_cb, st);
        }
      }
    }
  }

  out_desc->api_version = GRIDLOCK_PLUGIN_API_VERSION;
  out_desc->struct_size = (uint32_t)sizeof(gridlock_plugin_descriptor_t);
  out_desc->reserved_flags = 0u;
  out_desc->plugin_id_utf8 = "org.gridlock.test.dummy_v2";
  out_desc->plugin_name_utf8 = "Dummy v2 Extensibility Plugin";
  out_desc->plugin_version_utf8 = "2.0.0";
  out_desc->description_utf8 = "Pure C99 v2.0 plugin exercising core, buf, keymap, and autocmd.";
  out_desc->plugin_ctx = st;
  out_desc->shutdown = &dummy_on_shutdown;
  out_desc->on_session_start = &dummy_on_session_start;
  out_desc->on_rank_stopped = &dummy_on_rank_stopped;
  return GRIDLOCK_OK;
}
