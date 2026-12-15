/**
 * @file gridlock_pmpi_replay.c
 * @brief Deterministic wildcard message record & replay engine for `libgridlock_pmpi.so`.
 *
 * Records resolved `(source_rank, tag, completed_index)` outcomes for `MPI_ANY_SOURCE`,
 * `MPI_ANY_TAG`, `MPI_Test`, `MPI_Waitany`, and `MPI_Waitsome` into
 * `<dir>/mpi_replay_rank_<r>.bin` when `GRIDLOCK_MPI_REPLAY_MODE=record`, and enforces
 * those exact outcomes deterministically when `GRIDLOCK_MPI_REPLAY_MODE=replay`.
 */

#define _GNU_SOURCE
#include "core/hpc/pmpi/GridlockPmpiReplay.h"
#include "core/hpc/pmpi/gridlock_pmpi_internal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

enum {
  REPLAY_MODE_OFF    = 0,
  REPLAY_MODE_RECORD = 1,
  REPLAY_MODE_REPLAY = 2
};

static int g_replay_mode = REPLAY_MODE_OFF;
static int g_replay_initialized = 0;
static int g_replay_rank = 0;
static int g_replay_world_size = 1;
static FILE* g_record_fp = NULL;
static GRIDLOCK_SHM_ALIGNAS(64) uint32_t g_record_seq = 0u;
static gridlock_mpi_replay_event_t* g_replay_events = NULL;
static uint32_t g_replay_count = 0u;
static GRIDLOCK_SHM_ALIGNAS(64) uint32_t g_replay_cursor = 0u;

static void ensure_dir_exists(const char* path) {
  if (!path || path[0] == '\0') return;
  (void)mkdir(path, 0755);
}

static void record_event_locked(uint32_t op_kind, int source_rank, int tag,
                                int completed_index, int batch_count, uint32_t flags) {
  if (g_replay_mode != REPLAY_MODE_RECORD || !g_record_fp) return;
  if (g_record_seq >= GRIDLOCK_MPI_REPLAY_MAX_EVENTS) return;
  gridlock_mpi_replay_event_t ev;
  memset(&ev, 0, sizeof(ev));
  ev.seq = g_record_seq++;
  ev.op_kind = op_kind;
  ev.source_rank = (int32_t)source_rank;
  ev.tag = (int32_t)tag;
  ev.completed_index = (int32_t)completed_index;
  ev.batch_count = batch_count > 0 ? (int32_t)batch_count : 1;
  ev.flags = flags;
  (void)fwrite(&ev, sizeof(ev), 1u, g_record_fp);
}

static int consume_replay_event_locked(uint32_t expected_op, gridlock_mpi_replay_event_t* out_ev) {
  if (__atomic_load_n(&g_replay_mode, __ATOMIC_ACQUIRE) != REPLAY_MODE_REPLAY ||
      !g_replay_events || !out_ev) {
    return 0;
  }
  if (g_replay_cursor >= g_replay_count) return 0;
  const gridlock_mpi_replay_event_t* cur = &g_replay_events[g_replay_cursor];
  if (cur->op_kind != expected_op) return 0;
  *out_ev = *cur;
  g_replay_cursor += 1u;
  return 1;
}

void gridlock_pmpi_replay_init(void) {
  gridlock_pmpi_lock();
  if (g_replay_initialized) {
    gridlock_pmpi_unlock();
    return;
  }
  g_replay_initialized = 1;

  const char* mode_env = getenv("GRIDLOCK_MPI_REPLAY_MODE");
  if (!mode_env || mode_env[0] == '\0') {
    g_replay_mode = REPLAY_MODE_OFF;
    gridlock_pmpi_unlock();
    return;
  }
  if (strcmp(mode_env, "record") == 0) {
    g_replay_mode = REPLAY_MODE_RECORD;
  } else if (strcmp(mode_env, "replay") == 0) {
    g_replay_mode = REPLAY_MODE_REPLAY;
  } else {
    g_replay_mode = REPLAY_MODE_OFF;
    gridlock_pmpi_unlock();
    return;
  }

  int rank = g_gridlock_pmpi_rank;
  int world_size = 1;
  int mpi_init = 0;
  if (PMPI_Initialized(&mpi_init) == MPI_SUCCESS && mpi_init) {
    (void)PMPI_Comm_rank(MPI_COMM_WORLD, &rank);
    (void)PMPI_Comm_size(MPI_COMM_WORLD, &world_size);
  }
  if (rank < 0 || rank >= (int)GRIDLOCK_PMPI_MAX_WORLD_RANKS) {
    g_replay_mode = REPLAY_MODE_OFF;
    gridlock_pmpi_unlock();
    return;
  }
  g_replay_rank = rank;
  g_replay_world_size = world_size > 0 ? world_size : 1;

  const char* dir_env = getenv("GRIDLOCK_MPI_REPLAY_DIR");
  const char* dir = (dir_env && dir_env[0] != '\0') ? dir_env : ".gridlock";
  char path[512];
  snprintf(path, sizeof(path), "%s/mpi_replay_rank_%d.bin", dir, rank);

  if (g_replay_mode == REPLAY_MODE_RECORD) {
    ensure_dir_exists(dir);
    g_record_fp = fopen(path, "wb");
    if (g_record_fp) {
      gridlock_mpi_replay_header_t hdr;
      memset(&hdr, 0, sizeof(hdr));
      hdr.magic = GRIDLOCK_MPI_REPLAY_MAGIC;
      hdr.version = GRIDLOCK_MPI_REPLAY_VERSION;
      hdr.rank = (int32_t)g_replay_rank;
      hdr.world_size = (int32_t)g_replay_world_size;
      hdr.event_count = 0u;
      (void)fwrite(&hdr, sizeof(hdr), 1u, g_record_fp);
      fflush(g_record_fp);
    } else {
      g_replay_mode = REPLAY_MODE_OFF;
    }
  } else if (g_replay_mode == REPLAY_MODE_REPLAY) {
    FILE* fp = fopen(path, "rb");
    if (fp) {
      gridlock_mpi_replay_header_t hdr;
      if (fread(&hdr, sizeof(hdr), 1u, fp) == 1u &&
          hdr.magic == GRIDLOCK_MPI_REPLAY_MAGIC &&
          hdr.version == GRIDLOCK_MPI_REPLAY_VERSION &&
          hdr.rank == (int32_t)g_replay_rank &&
          hdr.world_size >= 1 &&
          hdr.event_count <= GRIDLOCK_MPI_REPLAY_MAX_EVENTS) {
        if (hdr.event_count > 0u) {
          g_replay_events = (gridlock_mpi_replay_event_t*)calloc(
              hdr.event_count, sizeof(gridlock_mpi_replay_event_t));
          if (!g_replay_events) {
            __atomic_store_n(&g_replay_mode, REPLAY_MODE_OFF, __ATOMIC_RELEASE);
          } else {
            const size_t nread = fread(g_replay_events, sizeof(gridlock_mpi_replay_event_t),
                                       hdr.event_count, fp);
            if (nread != hdr.event_count) {
              free(g_replay_events);
              g_replay_events = NULL;
              g_replay_count = 0u;
              __atomic_store_n(&g_replay_mode, REPLAY_MODE_OFF, __ATOMIC_RELEASE);
            } else {
              g_replay_count = (uint32_t)nread;
              g_replay_cursor = 0u;
            }
          }
        }
      } else {
        __atomic_store_n(&g_replay_mode, REPLAY_MODE_OFF, __ATOMIC_RELEASE);
      }
      fclose(fp);
    } else {
      __atomic_store_n(&g_replay_mode, REPLAY_MODE_OFF, __ATOMIC_RELEASE);
    }
  }
  gridlock_pmpi_unlock();
}

void gridlock_pmpi_replay_finalize(void) {
  gridlock_pmpi_lock();
  if (__atomic_load_n(&g_replay_mode, __ATOMIC_ACQUIRE) == REPLAY_MODE_RECORD && g_record_fp) {
    gridlock_mpi_replay_header_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = GRIDLOCK_MPI_REPLAY_MAGIC;
    hdr.version = GRIDLOCK_MPI_REPLAY_VERSION;
    hdr.rank = (int32_t)g_replay_rank;
    hdr.world_size = (int32_t)g_replay_world_size;
    hdr.event_count = g_record_seq;
    if (fseek(g_record_fp, 0L, SEEK_SET) == 0) {
      (void)fwrite(&hdr, sizeof(hdr), 1u, g_record_fp);
    }
    fflush(g_record_fp);
    fclose(g_record_fp);
    g_record_fp = NULL;
  }
  if (g_replay_events) {
    free(g_replay_events);
    g_replay_events = NULL;
  }
  g_replay_count = 0u;
  g_replay_cursor = 0u;
  __atomic_store_n(&g_replay_mode, REPLAY_MODE_OFF, __ATOMIC_RELEASE);
  gridlock_pmpi_unlock();
}

int gridlock_pmpi_replay_is_active(void) {
  return __atomic_load_n(&g_replay_mode, __ATOMIC_ACQUIRE) != REPLAY_MODE_OFF;
}

void gridlock_pmpi_replay_before_recv(int* io_source, int* io_tag, int is_nonblocking) {
  if (!io_source || !io_tag) return;
  const int any_src = (*io_source == MPI_ANY_SOURCE);
  const int any_tag = (*io_tag == MPI_ANY_TAG);
  if (!any_src && !any_tag) return;
  if (__atomic_load_n(&g_replay_mode, __ATOMIC_ACQUIRE) != REPLAY_MODE_REPLAY) return;

  gridlock_pmpi_lock();
  gridlock_mpi_replay_event_t ev;
  const uint32_t op = is_nonblocking ? GRIDLOCK_MPI_REPLAY_OP_IRECV : GRIDLOCK_MPI_REPLAY_OP_RECV;
  if (consume_replay_event_locked(op, &ev)) {
    if (any_src && ev.source_rank >= 0 && ev.source_rank < g_replay_world_size) {
      *io_source = ev.source_rank;
    }
    if (any_tag && ev.tag >= 0) *io_tag = ev.tag;
  }
  gridlock_pmpi_unlock();
}

void gridlock_pmpi_replay_after_recv(int orig_source, int orig_tag, const MPI_Status* status,
                                     int is_nonblocking) {
  const int any_src = (orig_source == MPI_ANY_SOURCE);
  const int any_tag = (orig_tag == MPI_ANY_TAG);
  if (!any_src && !any_tag) return;
  if (__atomic_load_n(&g_replay_mode, __ATOMIC_ACQUIRE) != REPLAY_MODE_RECORD) return;

  const uint32_t flags = (any_src ? GRIDLOCK_MPI_REPLAY_FLAG_ANY_SOURCE : 0u) |
                         (any_tag ? GRIDLOCK_MPI_REPLAY_FLAG_ANY_TAG : 0u);
  const int resolved_src = status ? status->MPI_SOURCE : orig_source;
  const int resolved_tag = status ? status->MPI_TAG : orig_tag;

  gridlock_pmpi_lock();
  record_event_locked(is_nonblocking ? GRIDLOCK_MPI_REPLAY_OP_IRECV : GRIDLOCK_MPI_REPLAY_OP_RECV,
                      resolved_src, resolved_tag, -1, 1, flags);
  gridlock_pmpi_unlock();
}

int gridlock_pmpi_replay_test(MPI_Request* request, int* flag, MPI_Status* status) {
  if (__atomic_load_n(&g_replay_mode, __ATOMIC_ACQUIRE) == REPLAY_MODE_REPLAY) {
    gridlock_pmpi_lock();
    gridlock_mpi_replay_event_t ev;
    const int have_ev = consume_replay_event_locked(GRIDLOCK_MPI_REPLAY_OP_TEST, &ev);
    gridlock_pmpi_unlock();
    if (have_ev) {
      if (ev.completed_index == 0) {
        if (flag) *flag = 0;
        return MPI_SUCCESS;
      }
      const int rc = PMPI_Wait(request, status);
      if (flag) *flag = (rc == MPI_SUCCESS) ? 1 : 0;
      return rc;
    }
  }

  MPI_Status local_st;
  MPI_Status* use_st = (status == MPI_STATUS_IGNORE || !status) ? &local_st : status;
  const int rc = PMPI_Test(request, flag, use_st);
  if (rc == MPI_SUCCESS &&
      __atomic_load_n(&g_replay_mode, __ATOMIC_ACQUIRE) == REPLAY_MODE_RECORD && flag) {
    const int done = (*flag != 0) ? 1 : 0;
    const int src = done ? use_st->MPI_SOURCE : -1;
    const int tag = done ? use_st->MPI_TAG : -1;
    const uint32_t flags = done ? GRIDLOCK_MPI_REPLAY_FLAG_TEST_COMPLETED : 0u;
    gridlock_pmpi_lock();
    record_event_locked(GRIDLOCK_MPI_REPLAY_OP_TEST, src, tag, done, 1, flags);
    gridlock_pmpi_unlock();
  }
  return rc;
}

int MPI_Waitany(int count, MPI_Request array_of_requests[], int* indx, MPI_Status* status) {
  if (__atomic_load_n(&g_replay_mode, __ATOMIC_ACQUIRE) == REPLAY_MODE_REPLAY &&
      array_of_requests && count > 0) {
    gridlock_pmpi_lock();
    gridlock_mpi_replay_event_t ev;
    const int have_ev = consume_replay_event_locked(GRIDLOCK_MPI_REPLAY_OP_WAITANY, &ev);
    gridlock_pmpi_unlock();
    if (have_ev && ev.completed_index >= 0 && ev.completed_index < count &&
        array_of_requests[ev.completed_index] != MPI_REQUEST_NULL) {
      const int target_idx = ev.completed_index;
      const uint64_t req_ptr = (uint64_t)(uintptr_t)&array_of_requests[target_idx];
      const int rc = PMPI_Wait(&array_of_requests[target_idx], status);
      if (rc == MPI_SUCCESS) {
        if (indx) *indx = target_idx;
        gridlock_pmpi_complete_request_ptr(req_ptr);
      }
      return rc;
    }
  }

  MPI_Status local_st;
  MPI_Status* use_st = (status == MPI_STATUS_IGNORE || !status) ? &local_st : status;
  const int rc = PMPI_Waitany(count, array_of_requests, indx, use_st);
  if (rc == MPI_SUCCESS && indx && *indx >= 0 && *indx < count) {
    if (array_of_requests) {
      gridlock_pmpi_complete_request_ptr((uint64_t)(uintptr_t)&array_of_requests[*indx]);
    }
    if (__atomic_load_n(&g_replay_mode, __ATOMIC_ACQUIRE) == REPLAY_MODE_RECORD) {
      gridlock_pmpi_lock();
      record_event_locked(GRIDLOCK_MPI_REPLAY_OP_WAITANY, use_st->MPI_SOURCE, use_st->MPI_TAG,
                          *indx, 1, 0u);
      gridlock_pmpi_unlock();
    }
  }
  return rc;
}

int MPI_Waitsome(int incount, MPI_Request array_of_requests[], int* outcount,
                 int array_of_indices[], MPI_Status array_of_statuses[]) {
  if (__atomic_load_n(&g_replay_mode, __ATOMIC_ACQUIRE) == REPLAY_MODE_REPLAY &&
      array_of_requests && incount > 0 && outcount && array_of_indices) {
    gridlock_pmpi_lock();
    gridlock_mpi_replay_event_t first_ev;
    const int have_first = consume_replay_event_locked(GRIDLOCK_MPI_REPLAY_OP_WAITSOME, &first_ev);
    gridlock_pmpi_unlock();
    if (have_first && first_ev.batch_count > 0) {
      const int batch = first_ev.batch_count < incount ? first_ev.batch_count : incount;
      int completed = 0;
      for (int k = 0; k < batch; ++k) {
        gridlock_mpi_replay_event_t ev = first_ev;
        if (k > 0) {
          gridlock_pmpi_lock();
          const int ok = consume_replay_event_locked(GRIDLOCK_MPI_REPLAY_OP_WAITSOME, &ev);
          gridlock_pmpi_unlock();
          if (!ok) break;
        }
        if (ev.completed_index < 0 || ev.completed_index >= incount) continue;
        if (array_of_requests[ev.completed_index] == MPI_REQUEST_NULL) continue;
        MPI_Status* st_ptr =
            (array_of_statuses && array_of_statuses != MPI_STATUSES_IGNORE)
                ? &array_of_statuses[completed]
                : MPI_STATUS_IGNORE;
        const uint64_t req_ptr = (uint64_t)(uintptr_t)&array_of_requests[ev.completed_index];
        const int rc = PMPI_Wait(&array_of_requests[ev.completed_index], st_ptr);
        if (rc != MPI_SUCCESS) return rc;
        gridlock_pmpi_complete_request_ptr(req_ptr);
        array_of_indices[completed++] = ev.completed_index;
      }
      if (completed > 0) {
        *outcount = completed;
        return MPI_SUCCESS;
      }
    }
  }

  const int rc = PMPI_Waitsome(incount, array_of_requests, outcount,
                               array_of_indices, array_of_statuses);
  if (rc == MPI_SUCCESS && outcount && *outcount > 0 && array_of_indices) {
    const int n = *outcount;
    for (int k = 0; k < n; ++k) {
      const int idx = array_of_indices[k];
      if (array_of_requests && idx >= 0 && idx < incount) {
        gridlock_pmpi_complete_request_ptr((uint64_t)(uintptr_t)&array_of_requests[idx]);
      }
    }
    if (__atomic_load_n(&g_replay_mode, __ATOMIC_ACQUIRE) == REPLAY_MODE_RECORD) {
      gridlock_pmpi_lock();
      for (int k = 0; k < n; ++k) {
        const int idx = array_of_indices[k];
        int src = -1;
        int tag = -1;
        if (array_of_statuses && array_of_statuses != MPI_STATUSES_IGNORE) {
          src = array_of_statuses[k].MPI_SOURCE;
          tag = array_of_statuses[k].MPI_TAG;
        }
        record_event_locked(GRIDLOCK_MPI_REPLAY_OP_WAITSOME, src, tag, idx, n, 0u);
      }
      gridlock_pmpi_unlock();
    }
  }
  return rc;
}
