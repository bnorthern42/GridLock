/**
 * @file gridlock_pmpi_rma.c
 * @brief Thread-safe PMPI interceptors for MPI-3/4 One-Sided RMA windows/epochs/ops
 *        and persistent / MPI-4 partitioned requests.
 */

#define _GNU_SOURCE
#include "core/hpc/pmpi/gridlock_pmpi_internal.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

static uint32_t g_rma_op_write_idx = 0u;
static uint32_t g_win_seq = 0u;
static uint64_t g_persist_req_handles[GRIDLOCK_PMPI_MAX_PERSIST_REQ];

static uint64_t rma_now_ns(void) {
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0u;
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static gridlock_pmpi_win_entry_t* find_win_locked(gridlock_pmpi_rank_shm_t* shm, MPI_Win win) {
  if (!shm || win == MPI_WIN_NULL) return NULL;
  const uint64_t h = (uint64_t)(uintptr_t)win;
  const uint32_t limit = shm->win_count < GRIDLOCK_PMPI_MAX_WINDOWS
                             ? shm->win_count
                             : GRIDLOCK_PMPI_MAX_WINDOWS;
  for (uint32_t i = 0u; i < limit; ++i) {
    if (shm->windows[i].active == 1u && shm->windows[i].win_handle == h) {
      return &shm->windows[i];
    }
  }
  return NULL;
}

static void record_win_create(MPI_Win win, void* base, MPI_Aint size, int disp_unit,
                              MPI_Comm comm, uint32_t create_kind) {
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (!shm || win == MPI_WIN_NULL) return;
  const uint64_t handle = (uint64_t)(uintptr_t)win;

  gridlock_pmpi_lock();
  char comm_buf[32] = {0};
  gridlock_pmpi_format_comm_label_locked(comm, comm_buf, sizeof(comm_buf));
  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);

  int chosen = -1;
  const uint32_t high = shm->win_count < GRIDLOCK_PMPI_MAX_WINDOWS
                            ? shm->win_count
                            : GRIDLOCK_PMPI_MAX_WINDOWS;
  for (uint32_t i = 0u; i < high; ++i) {
    if (shm->windows[i].active == 0u ||
        (shm->windows[i].active == 1u && shm->windows[i].win_handle == handle)) {
      chosen = (int)i;
      break;
    }
  }
  if (chosen < 0 && shm->win_count < GRIDLOCK_PMPI_MAX_WINDOWS) {
    chosen = (int)shm->win_count++;
  }
  if (chosen >= 0) {
    gridlock_pmpi_win_entry_t* w = &shm->windows[chosen];
    memset(w, 0, sizeof(*w));
    w->active = 1u;
    w->create_kind = create_kind;
    w->epoch_kind = GRIDLOCK_PMPI_RMA_EPOCH_NONE;
    w->lock_target_rank = -1;
    w->win_handle = handle;
    w->base_addr = (uint64_t)(uintptr_t)base;
    w->size_bytes = size > 0 ? (uint64_t)size : 0u;
    w->disp_unit = disp_unit > 0 ? disp_unit : 1;
    gridlock_pmpi_copy_cstr(w->comm_utf8, sizeof(w->comm_utf8), comm_buf);
    snprintf(w->label_utf8, sizeof(w->label_utf8), "win#%u(%s)", ++g_win_seq, comm_buf);
  }

  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
  gridlock_pmpi_unlock();
}

static void mark_win_ops_flushed_locked(gridlock_pmpi_rank_shm_t* shm, uint64_t win_handle,
                                        int target_rank) {
  const uint32_t lim = shm->rma_op_count < GRIDLOCK_PMPI_MAX_RMA_OPS
                           ? shm->rma_op_count
                           : GRIDLOCK_PMPI_MAX_RMA_OPS;
  for (uint32_t i = 0u; i < lim; ++i) {
    gridlock_pmpi_rma_op_t* op = &shm->rma_ops[i];
    if (!op->active || op->win_handle != win_handle) continue;
    if (target_rank >= 0 && op->target_rank != target_rank) continue;
    op->flags |= GRIDLOCK_PMPI_RMA_OP_FLAG_FLUSHED;
  }
}

static void record_rma_op(uint32_t op_kind, int target_rank, MPI_Aint target_disp,
                          uint64_t bytes, MPI_Win win, void* ret_addr) {
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (!shm || win == MPI_WIN_NULL) return;

  uint64_t caller_pc = 0u;
  uint64_t elf_offset = 0u;
  char func_buf[64] = {0};
  char mod_buf[192] = {0};
  gridlock_pmpi_capture_caller_info(ret_addr, &caller_pc, &elf_offset,
                                    func_buf, sizeof(func_buf), mod_buf, sizeof(mod_buf));

  gridlock_pmpi_lock();
  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);

  gridlock_pmpi_win_entry_t* w = find_win_locked(shm, win);
  uint32_t epoch_kind = GRIDLOCK_PMPI_RMA_EPOCH_NONE;
  uint32_t epoch_seq = 0u;
  uint32_t op_flags = 0u;
  uint64_t disp_unit = 1u;
  char win_label[48] = {0};

  if (w) {
    epoch_kind = w->epoch_kind;
    epoch_seq = w->epoch_seq;
    disp_unit = w->disp_unit > 0 ? (uint64_t)w->disp_unit : 1u;
    gridlock_pmpi_copy_cstr(win_label, sizeof(win_label), w->label_utf8);
    const int in_access = (w->flags & GRIDLOCK_PMPI_WIN_FLAG_ACCESS_EPOCH) != 0u;
    const int lock_target_ok =
        (w->epoch_kind != GRIDLOCK_PMPI_RMA_EPOCH_LOCK) || (w->lock_target_rank == target_rank);
    if (!in_access || !lock_target_ok) {
      op_flags |= GRIDLOCK_PMPI_RMA_OP_FLAG_OUT_OF_EPOCH;
    } else if (w->epoch_kind == GRIDLOCK_PMPI_RMA_EPOCH_LOCK ||
               w->epoch_kind == GRIDLOCK_PMPI_RMA_EPOCH_LOCK_ALL) {
      w->unflushed_count += 1;
      w->flags |= GRIDLOCK_PMPI_WIN_FLAG_UNFLUSHED_OPS;
    }
  } else {
    op_flags |= GRIDLOCK_PMPI_RMA_OP_FLAG_OUT_OF_EPOCH;
    gridlock_pmpi_copy_cstr(win_label, sizeof(win_label), "unknown_win");
  }

  const uint32_t slot = g_rma_op_write_idx % GRIDLOCK_PMPI_MAX_RMA_OPS;
  ++g_rma_op_write_idx;
  if (shm->rma_op_count < GRIDLOCK_PMPI_MAX_RMA_OPS) {
    shm->rma_op_count += 1u;
  }
  gridlock_pmpi_rma_op_t* op = &shm->rma_ops[slot];
  memset(op, 0, sizeof(*op));
  op->active = 1u;
  op->op_kind = op_kind;
  op->epoch_kind = epoch_kind;
  op->epoch_seq = epoch_seq;
  op->flags = op_flags;
  op->origin_rank = (int32_t)g_gridlock_pmpi_rank;
  op->target_rank = (int32_t)target_rank;
  op->win_handle = (uint64_t)(uintptr_t)win;
  op->target_disp_bytes = target_disp > 0 ? (uint64_t)target_disp * disp_unit : 0u;
  op->bytes = bytes;
  op->timestamp_ns = rma_now_ns();
  op->caller_pc = caller_pc;
  op->elf_offset = elf_offset;
  gridlock_pmpi_copy_cstr(op->win_label_utf8, sizeof(op->win_label_utf8), win_label);
  gridlock_pmpi_copy_cstr(op->func_utf8, sizeof(op->func_utf8), func_buf);
  gridlock_pmpi_copy_cstr(op->module_utf8, sizeof(op->module_utf8), mod_buf);

  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
  gridlock_pmpi_unlock();
}

/* --- MPI-3 RMA Window Lifecycle --- */

int MPI_Win_create(void* base, MPI_Aint size, int disp_unit, MPI_Info info,
                   MPI_Comm comm, MPI_Win* win) {
  const int rc = PMPI_Win_create(base, size, disp_unit, info, comm, win);
  if (rc == MPI_SUCCESS && win && *win != MPI_WIN_NULL) {
    record_win_create(*win, base, size, disp_unit, comm, GRIDLOCK_PMPI_WIN_CREATE);
  }
  return rc;
}

int MPI_Win_allocate(MPI_Aint size, int disp_unit, MPI_Info info, MPI_Comm comm,
                     void* baseptr, MPI_Win* win) {
  const int rc = PMPI_Win_allocate(size, disp_unit, info, comm, baseptr, win);
  if (rc == MPI_SUCCESS && win && *win != MPI_WIN_NULL) {
    void* base = baseptr ? *(void**)baseptr : NULL;
    record_win_create(*win, base, size, disp_unit, comm, GRIDLOCK_PMPI_WIN_ALLOCATE);
  }
  return rc;
}

int MPI_Win_allocate_shared(MPI_Aint size, int disp_unit, MPI_Info info, MPI_Comm comm,
                            void* baseptr, MPI_Win* win) {
  const int rc = PMPI_Win_allocate_shared(size, disp_unit, info, comm, baseptr, win);
  if (rc == MPI_SUCCESS && win && *win != MPI_WIN_NULL) {
    void* base = baseptr ? *(void**)baseptr : NULL;
    record_win_create(*win, base, size, disp_unit, comm, GRIDLOCK_PMPI_WIN_ALLOCATE_SHARED);
  }
  return rc;
}

int MPI_Win_free(MPI_Win* win) {
  const MPI_Win prev = win ? *win : MPI_WIN_NULL;
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (shm && prev != MPI_WIN_NULL) {
    gridlock_pmpi_lock();
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
    gridlock_pmpi_win_entry_t* w = find_win_locked(shm, prev);
    if (w) {
      if ((w->flags & (GRIDLOCK_PMPI_WIN_FLAG_ACCESS_EPOCH |
                       GRIDLOCK_PMPI_WIN_FLAG_EXPOSURE_EPOCH |
                       GRIDLOCK_PMPI_WIN_FLAG_UNFLUSHED_OPS)) != 0u) {
        w->flags |= GRIDLOCK_PMPI_WIN_FLAG_FREED_IN_EPOCH;
      }
      w->active = 2u; /* freed */
    }
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
    gridlock_pmpi_unlock();
  }
  return PMPI_Win_free(win);
}

/* --- MPI-3 RMA Epoch Synchronization --- */

int MPI_Win_fence(int assert_flags, MPI_Win win) {
  const int rc = PMPI_Win_fence(assert_flags, win);
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (rc == MPI_SUCCESS && shm && win != MPI_WIN_NULL) {
    gridlock_pmpi_lock();
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
    gridlock_pmpi_win_entry_t* w = find_win_locked(shm, win);
    if (w) {
      mark_win_ops_flushed_locked(shm, w->win_handle, -1);
      w->unflushed_count = 0;
      w->flags &= ~GRIDLOCK_PMPI_WIN_FLAG_UNFLUSHED_OPS;
      w->lock_target_rank = -1;
      if ((assert_flags & MPI_MODE_NOSUCCEED) != 0) {
        w->epoch_kind = GRIDLOCK_PMPI_RMA_EPOCH_NONE;
        w->flags &= ~(GRIDLOCK_PMPI_WIN_FLAG_ACCESS_EPOCH | GRIDLOCK_PMPI_WIN_FLAG_EXPOSURE_EPOCH);
      } else {
        w->epoch_kind = GRIDLOCK_PMPI_RMA_EPOCH_FENCE;
        w->epoch_seq += 1u;
        w->flags |= (GRIDLOCK_PMPI_WIN_FLAG_ACCESS_EPOCH | GRIDLOCK_PMPI_WIN_FLAG_EXPOSURE_EPOCH);
      }
    }
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
    gridlock_pmpi_unlock();
  }
  return rc;
}

int MPI_Win_post(MPI_Group group, int assert_flags, MPI_Win win) {
  const int rc = PMPI_Win_post(group, assert_flags, win);
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (rc == MPI_SUCCESS && shm && win != MPI_WIN_NULL) {
    gridlock_pmpi_lock();
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
    gridlock_pmpi_win_entry_t* w = find_win_locked(shm, win);
    if (w) {
      w->epoch_kind = GRIDLOCK_PMPI_RMA_EPOCH_PSCW_EXPOSURE;
      w->epoch_seq += 1u;
      w->flags |= GRIDLOCK_PMPI_WIN_FLAG_EXPOSURE_EPOCH;
    }
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
    gridlock_pmpi_unlock();
  }
  return rc;
}

int MPI_Win_start(MPI_Group group, int assert_flags, MPI_Win win) {
  const int rc = PMPI_Win_start(group, assert_flags, win);
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (rc == MPI_SUCCESS && shm && win != MPI_WIN_NULL) {
    gridlock_pmpi_lock();
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
    gridlock_pmpi_win_entry_t* w = find_win_locked(shm, win);
    if (w) {
      w->epoch_kind = GRIDLOCK_PMPI_RMA_EPOCH_PSCW_ACCESS;
      w->epoch_seq += 1u;
      w->flags |= GRIDLOCK_PMPI_WIN_FLAG_ACCESS_EPOCH;
    }
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
    gridlock_pmpi_unlock();
  }
  return rc;
}

int MPI_Win_complete(MPI_Win win) {
  const int rc = PMPI_Win_complete(win);
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (rc == MPI_SUCCESS && shm && win != MPI_WIN_NULL) {
    gridlock_pmpi_lock();
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
    gridlock_pmpi_win_entry_t* w = find_win_locked(shm, win);
    if (w) {
      mark_win_ops_flushed_locked(shm, w->win_handle, -1);
      w->flags &= ~GRIDLOCK_PMPI_WIN_FLAG_ACCESS_EPOCH;
      if ((w->flags & GRIDLOCK_PMPI_WIN_FLAG_EXPOSURE_EPOCH) == 0u) {
        w->epoch_kind = GRIDLOCK_PMPI_RMA_EPOCH_NONE;
      }
    }
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
    gridlock_pmpi_unlock();
  }
  return rc;
}

int MPI_Win_wait(MPI_Win win) {
  const int rc = PMPI_Win_wait(win);
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (rc == MPI_SUCCESS && shm && win != MPI_WIN_NULL) {
    gridlock_pmpi_lock();
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
    gridlock_pmpi_win_entry_t* w = find_win_locked(shm, win);
    if (w) {
      w->flags &= ~GRIDLOCK_PMPI_WIN_FLAG_EXPOSURE_EPOCH;
      if ((w->flags & GRIDLOCK_PMPI_WIN_FLAG_ACCESS_EPOCH) == 0u) {
        w->epoch_kind = GRIDLOCK_PMPI_RMA_EPOCH_NONE;
      }
    }
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
    gridlock_pmpi_unlock();
  }
  return rc;
}

int MPI_Win_lock(int lock_type, int rank, int assert_flags, MPI_Win win) {
  const int rc = PMPI_Win_lock(lock_type, rank, assert_flags, win);
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (rc == MPI_SUCCESS && shm && win != MPI_WIN_NULL) {
    gridlock_pmpi_lock();
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
    gridlock_pmpi_win_entry_t* w = find_win_locked(shm, win);
    if (w) {
      w->epoch_kind = GRIDLOCK_PMPI_RMA_EPOCH_LOCK;
      w->epoch_seq += 1u;
      w->lock_target_rank = rank;
      w->flags |= GRIDLOCK_PMPI_WIN_FLAG_ACCESS_EPOCH;
      if (lock_type == MPI_LOCK_EXCLUSIVE) {
        w->flags |= GRIDLOCK_PMPI_WIN_FLAG_LOCK_EXCLUSIVE;
      } else {
        w->flags &= ~GRIDLOCK_PMPI_WIN_FLAG_LOCK_EXCLUSIVE;
      }
    }
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
    gridlock_pmpi_unlock();
  }
  return rc;
}

int MPI_Win_lock_all(int assert_flags, MPI_Win win) {
  const int rc = PMPI_Win_lock_all(assert_flags, win);
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (rc == MPI_SUCCESS && shm && win != MPI_WIN_NULL) {
    gridlock_pmpi_lock();
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
    gridlock_pmpi_win_entry_t* w = find_win_locked(shm, win);
    if (w) {
      w->epoch_kind = GRIDLOCK_PMPI_RMA_EPOCH_LOCK_ALL;
      w->epoch_seq += 1u;
      w->lock_target_rank = -1;
      w->flags |= GRIDLOCK_PMPI_WIN_FLAG_ACCESS_EPOCH;
      w->flags &= ~GRIDLOCK_PMPI_WIN_FLAG_LOCK_EXCLUSIVE;
    }
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
    gridlock_pmpi_unlock();
  }
  return rc;
}

int MPI_Win_unlock(int rank, MPI_Win win) {
  const int rc = PMPI_Win_unlock(rank, win);
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (rc == MPI_SUCCESS && shm && win != MPI_WIN_NULL) {
    gridlock_pmpi_lock();
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
    gridlock_pmpi_win_entry_t* w = find_win_locked(shm, win);
    if (w) {
      mark_win_ops_flushed_locked(shm, w->win_handle, rank);
      w->unflushed_count = 0;
      w->flags &= ~(GRIDLOCK_PMPI_WIN_FLAG_ACCESS_EPOCH |
                    GRIDLOCK_PMPI_WIN_FLAG_LOCK_EXCLUSIVE |
                    GRIDLOCK_PMPI_WIN_FLAG_UNFLUSHED_OPS);
      w->lock_target_rank = -1;
      w->epoch_kind = GRIDLOCK_PMPI_RMA_EPOCH_NONE;
    }
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
    gridlock_pmpi_unlock();
  }
  return rc;
}

int MPI_Win_unlock_all(MPI_Win win) {
  const int rc = PMPI_Win_unlock_all(win);
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (rc == MPI_SUCCESS && shm && win != MPI_WIN_NULL) {
    gridlock_pmpi_lock();
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
    gridlock_pmpi_win_entry_t* w = find_win_locked(shm, win);
    if (w) {
      mark_win_ops_flushed_locked(shm, w->win_handle, -1);
      w->unflushed_count = 0;
      w->flags &= ~(GRIDLOCK_PMPI_WIN_FLAG_ACCESS_EPOCH |
                    GRIDLOCK_PMPI_WIN_FLAG_LOCK_EXCLUSIVE |
                    GRIDLOCK_PMPI_WIN_FLAG_UNFLUSHED_OPS);
      w->lock_target_rank = -1;
      w->epoch_kind = GRIDLOCK_PMPI_RMA_EPOCH_NONE;
    }
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
    gridlock_pmpi_unlock();
  }
  return rc;
}

static void record_win_flush(MPI_Win win, int target_rank) {
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (!shm || win == MPI_WIN_NULL) return;
  gridlock_pmpi_lock();
  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
  gridlock_pmpi_win_entry_t* w = find_win_locked(shm, win);
  if (w) {
    mark_win_ops_flushed_locked(shm, w->win_handle, target_rank);
    w->unflushed_count = 0;
    w->flags &= ~GRIDLOCK_PMPI_WIN_FLAG_UNFLUSHED_OPS;
  }
  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
  gridlock_pmpi_unlock();
}

int MPI_Win_flush(int rank, MPI_Win win) {
  const int rc = PMPI_Win_flush(rank, win);
  if (rc == MPI_SUCCESS) record_win_flush(win, rank);
  return rc;
}

int MPI_Win_flush_all(MPI_Win win) {
  const int rc = PMPI_Win_flush_all(win);
  if (rc == MPI_SUCCESS) record_win_flush(win, -1);
  return rc;
}

int MPI_Win_flush_local(int rank, MPI_Win win) {
  const int rc = PMPI_Win_flush_local(rank, win);
  if (rc == MPI_SUCCESS) record_win_flush(win, rank);
  return rc;
}

int MPI_Win_flush_local_all(MPI_Win win) {
  const int rc = PMPI_Win_flush_local_all(win);
  if (rc == MPI_SUCCESS) record_win_flush(win, -1);
  return rc;
}

/* --- MPI-3 RMA Operations --- */

int MPI_Put(const void* origin_addr, int origin_count, MPI_Datatype origin_datatype,
            int target_rank, MPI_Aint target_disp, int target_count,
            MPI_Datatype target_datatype, MPI_Win win) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  const uint64_t bytes = gridlock_pmpi_compute_payload_bytes(target_count, target_datatype);
  record_rma_op(GRIDLOCK_PMPI_RMA_OP_PUT, target_rank, target_disp, bytes, win, ret_addr);
  return PMPI_Put(origin_addr, origin_count, origin_datatype, target_rank,
                  target_disp, target_count, target_datatype, win);
}

int MPI_Get(void* origin_addr, int origin_count, MPI_Datatype origin_datatype,
            int target_rank, MPI_Aint target_disp, int target_count,
            MPI_Datatype target_datatype, MPI_Win win) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  const uint64_t bytes = gridlock_pmpi_compute_payload_bytes(target_count, target_datatype);
  record_rma_op(GRIDLOCK_PMPI_RMA_OP_GET, target_rank, target_disp, bytes, win, ret_addr);
  return PMPI_Get(origin_addr, origin_count, origin_datatype, target_rank,
                  target_disp, target_count, target_datatype, win);
}

int MPI_Accumulate(const void* origin_addr, int origin_count, MPI_Datatype origin_datatype,
                   int target_rank, MPI_Aint target_disp, int target_count,
                   MPI_Datatype target_datatype, MPI_Op op, MPI_Win win) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  const uint64_t bytes = gridlock_pmpi_compute_payload_bytes(target_count, target_datatype);
  record_rma_op(GRIDLOCK_PMPI_RMA_OP_ACCUMULATE, target_rank, target_disp, bytes, win, ret_addr);
  return PMPI_Accumulate(origin_addr, origin_count, origin_datatype, target_rank,
                         target_disp, target_count, target_datatype, op, win);
}

int MPI_Compare_and_swap(const void* origin_addr, const void* compare_addr, void* result_addr,
                         MPI_Datatype datatype, int target_rank, MPI_Aint target_disp,
                         MPI_Win win) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  const uint64_t bytes = gridlock_pmpi_compute_payload_bytes(1, datatype);
  record_rma_op(GRIDLOCK_PMPI_RMA_OP_COMPARE_AND_SWAP, target_rank, target_disp,
                bytes, win, ret_addr);
  return PMPI_Compare_and_swap(origin_addr, compare_addr, result_addr, datatype,
                               target_rank, target_disp, win);
}

/* --- Persistent & MPI-4 Partitioned Requests --- */

static gridlock_pmpi_persist_req_t* find_persist_locked(gridlock_pmpi_rank_shm_t* shm,
                                                        uint64_t req_ptr) {
  if (!shm || req_ptr == 0u) return NULL;
  const uint32_t lim = shm->persist_req_count < GRIDLOCK_PMPI_MAX_PERSIST_REQ
                           ? shm->persist_req_count
                           : GRIDLOCK_PMPI_MAX_PERSIST_REQ;
  for (uint32_t i = 0u; i < lim; ++i) {
    if (shm->persist_reqs[i].state != GRIDLOCK_PMPI_PERSIST_STATE_EMPTY &&
        shm->persist_reqs[i].state != GRIDLOCK_PMPI_PERSIST_STATE_FREED &&
        shm->persist_reqs[i].request_ptr == req_ptr) {
      return &shm->persist_reqs[i];
    }
  }
  return NULL;
}

static void record_persist_init(uint32_t kind, int peer, int tag, int partitions,
                                uint64_t bytes, MPI_Comm comm, MPI_Request* request,
                                void* ret_addr) {
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (!shm || !request) return;
  const uint64_t req_ptr = (uint64_t)(uintptr_t)request;

  uint64_t caller_pc = 0u;
  uint64_t elf_offset = 0u;
  char func_buf[64] = {0};
  char mod_buf[192] = {0};
  gridlock_pmpi_capture_caller_info(ret_addr, &caller_pc, &elf_offset,
                                    func_buf, sizeof(func_buf), mod_buf, sizeof(mod_buf));

  gridlock_pmpi_lock();
  char comm_buf[32] = {0};
  gridlock_pmpi_format_comm_label_locked(comm, comm_buf, sizeof(comm_buf));
  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);

  int chosen = -1;
  const uint32_t lim = shm->persist_req_count < GRIDLOCK_PMPI_MAX_PERSIST_REQ
                           ? shm->persist_req_count
                           : GRIDLOCK_PMPI_MAX_PERSIST_REQ;
  for (uint32_t i = 0u; i < lim; ++i) {
    if (shm->persist_reqs[i].state == GRIDLOCK_PMPI_PERSIST_STATE_EMPTY ||
        shm->persist_reqs[i].state == GRIDLOCK_PMPI_PERSIST_STATE_FREED) {
      chosen = (int)i;
      break;
    }
  }
  if (chosen < 0 && shm->persist_req_count < GRIDLOCK_PMPI_MAX_PERSIST_REQ) {
    chosen = (int)shm->persist_req_count++;
  }
  if (chosen >= 0) {
    gridlock_pmpi_persist_req_t* p = &shm->persist_reqs[chosen];
    memset(p, 0, sizeof(*p));
    p->state = GRIDLOCK_PMPI_PERSIST_STATE_INACTIVE;
    p->kind = kind;
    p->rank = (int32_t)g_gridlock_pmpi_rank;
    p->peer = (int32_t)peer;
    p->tag = (int32_t)tag;
    p->partitions = (int32_t)partitions;
    p->request_ptr = req_ptr;
    p->bytes = bytes;
    p->caller_pc = caller_pc;
    p->elf_offset = elf_offset;
    gridlock_pmpi_copy_cstr(p->comm_utf8, sizeof(p->comm_utf8), comm_buf);
    gridlock_pmpi_copy_cstr(p->func_utf8, sizeof(p->func_utf8), func_buf);
    gridlock_pmpi_copy_cstr(p->module_utf8, sizeof(p->module_utf8), mod_buf);
    g_persist_req_handles[chosen] = (uint64_t)(uintptr_t)(*request);
  }

  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
  gridlock_pmpi_unlock();
}

static void record_persist_start_locked(gridlock_pmpi_rank_shm_t* shm, uint64_t req_ptr) {
  gridlock_pmpi_persist_req_t* p = find_persist_locked(shm, req_ptr);
  if (!p) return;
  if (p->state == GRIDLOCK_PMPI_PERSIST_STATE_ACTIVE) {
    p->flags |= GRIDLOCK_PMPI_PERSIST_FLAG_DOUBLE_START;
  } else {
    p->state = GRIDLOCK_PMPI_PERSIST_STATE_ACTIVE;
    p->pready_mask = 0u;
    p->pready_count = 0;
    p->parrived_count = 0;
  }
  p->start_count += 1u;
}

int MPI_Send_init(const void* buf, int count, MPI_Datatype datatype, int dest, int tag,
                  MPI_Comm comm, MPI_Request* request) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  const int rc = PMPI_Send_init(buf, count, datatype, dest, tag, comm, request);
  if (rc == MPI_SUCCESS && request) {
    const uint64_t bytes = gridlock_pmpi_compute_payload_bytes(count, datatype);
    record_persist_init(GRIDLOCK_PMPI_PERSIST_SEND, dest, tag, 0, bytes, comm, request, ret_addr);
  }
  return rc;
}

int MPI_Recv_init(void* buf, int count, MPI_Datatype datatype, int source, int tag,
                  MPI_Comm comm, MPI_Request* request) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  const int rc = PMPI_Recv_init(buf, count, datatype, source, tag, comm, request);
  if (rc == MPI_SUCCESS && request) {
    const uint64_t bytes = gridlock_pmpi_compute_payload_bytes(count, datatype);
    record_persist_init(GRIDLOCK_PMPI_PERSIST_RECV, source, tag, 0, bytes, comm, request, ret_addr);
  }
  return rc;
}

int MPI_Start(MPI_Request* request) {
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (shm && request) {
    gridlock_pmpi_lock();
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
    record_persist_start_locked(shm, (uint64_t)(uintptr_t)request);
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
    gridlock_pmpi_unlock();
  }
  return PMPI_Start(request);
}

int MPI_Startall(int count, MPI_Request array_of_requests[]) {
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (shm && array_of_requests && count > 0) {
    gridlock_pmpi_lock();
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
    for (int i = 0; i < count; ++i) {
      record_persist_start_locked(shm, (uint64_t)(uintptr_t)&array_of_requests[i]);
    }
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
    gridlock_pmpi_unlock();
  }
  return PMPI_Startall(count, array_of_requests);
}

int MPI_Request_free(MPI_Request* request) {
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (shm && request) {
    gridlock_pmpi_lock();
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
    gridlock_pmpi_persist_req_t* p = find_persist_locked(shm, (uint64_t)(uintptr_t)request);
    if (p) {
      if (p->state == GRIDLOCK_PMPI_PERSIST_STATE_ACTIVE) {
        p->flags |= GRIDLOCK_PMPI_PERSIST_FLAG_FREED_ACTIVE;
      }
      p->state = GRIDLOCK_PMPI_PERSIST_STATE_FREED;
    }
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
    gridlock_pmpi_unlock();
  }
  return PMPI_Request_free(request);
}

#if defined(MPI_VERSION) && (MPI_VERSION >= 4)
int MPI_Psend_init(const void* buf, int partitions, MPI_Count count, MPI_Datatype datatype,
                   int dest, int tag, MPI_Comm comm, MPI_Info info, MPI_Request* request) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  const int rc = PMPI_Psend_init(buf, partitions, count, datatype, dest, tag, comm, info, request);
  if (rc == MPI_SUCCESS && request) {
    const int c = (count > 0 && count < 1000000000) ? (int)count : 0;
    const uint64_t bytes = gridlock_pmpi_compute_payload_bytes(c, datatype) *
                           (uint64_t)(partitions > 0 ? partitions : 1);
    record_persist_init(GRIDLOCK_PMPI_PERSIST_PSEND, dest, tag, partitions, bytes,
                        comm, request, ret_addr);
  }
  return rc;
}

int MPI_Precv_init(void* buf, int partitions, MPI_Count count, MPI_Datatype datatype,
                   int source, int tag, MPI_Comm comm, MPI_Info info, MPI_Request* request) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  const int rc = PMPI_Precv_init(buf, partitions, count, datatype, source, tag, comm, info, request);
  if (rc == MPI_SUCCESS && request) {
    const int c = (count > 0 && count < 1000000000) ? (int)count : 0;
    const uint64_t bytes = gridlock_pmpi_compute_payload_bytes(c, datatype) *
                           (uint64_t)(partitions > 0 ? partitions : 1);
    record_persist_init(GRIDLOCK_PMPI_PERSIST_PRECV, source, tag, partitions, bytes,
                        comm, request, ret_addr);
  }
  return rc;
}

int MPI_Pready(int partition, MPI_Request request) {
  const int rc = PMPI_Pready(partition, request);
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (shm) {
    const uint64_t req_val = (uint64_t)(uintptr_t)request;
    gridlock_pmpi_lock();
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
    const uint32_t lim = shm->persist_req_count < GRIDLOCK_PMPI_MAX_PERSIST_REQ
                             ? shm->persist_req_count
                             : GRIDLOCK_PMPI_MAX_PERSIST_REQ;
    for (uint32_t i = 0u; i < lim; ++i) {
      gridlock_pmpi_persist_req_t* p = &shm->persist_reqs[i];
      if (p->kind == GRIDLOCK_PMPI_PERSIST_PSEND &&
          p->state == GRIDLOCK_PMPI_PERSIST_STATE_ACTIVE &&
          g_persist_req_handles[i] == req_val) {
        if (partition < 0 || partition >= p->partitions) {
          p->flags |= GRIDLOCK_PMPI_PERSIST_FLAG_PREADY_RANGE;
        } else {
          if (partition < 64) {
            const uint64_t bit = 1ull << (unsigned)partition;
            if ((p->pready_mask & bit) != 0u) {
              p->flags |= GRIDLOCK_PMPI_PERSIST_FLAG_PREADY_DUP;
            }
            p->pready_mask |= bit;
          }
          p->pready_count += 1;
        }
        break;
      }
    }
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
    gridlock_pmpi_unlock();
  }
  return rc;
}

int MPI_Parrived(MPI_Request request, int partition, int* flag) {
  const int rc = PMPI_Parrived(request, partition, flag);
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (rc == MPI_SUCCESS && shm && flag && *flag != 0) {
    const uint64_t req_val = (uint64_t)(uintptr_t)request;
    gridlock_pmpi_lock();
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
    const uint32_t lim = shm->persist_req_count < GRIDLOCK_PMPI_MAX_PERSIST_REQ
                             ? shm->persist_req_count
                             : GRIDLOCK_PMPI_MAX_PERSIST_REQ;
    for (uint32_t i = 0u; i < lim; ++i) {
      gridlock_pmpi_persist_req_t* p = &shm->persist_reqs[i];
      if (p->kind == GRIDLOCK_PMPI_PERSIST_PRECV &&
          p->state == GRIDLOCK_PMPI_PERSIST_STATE_ACTIVE &&
          g_persist_req_handles[i] == req_val) {
        p->parrived_count += 1;
        break;
      }
    }
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
    gridlock_pmpi_unlock();
  }
  return rc;
}
#endif /* MPI_VERSION >= 4 */

/* --- Lifecycle Hooks Called From gridlock_pmpi.c --- */

void gridlock_pmpi_on_request_completed_locked(gridlock_pmpi_rank_shm_t* shm, uint64_t req_ptr) {
  gridlock_pmpi_persist_req_t* p = find_persist_locked(shm, req_ptr);
  if (p && p->state == GRIDLOCK_PMPI_PERSIST_STATE_ACTIVE) {
    p->state = GRIDLOCK_PMPI_PERSIST_STATE_INACTIVE;
    p->pready_mask = 0u;
  }
}

void gridlock_pmpi_on_finalize_rma_locked(gridlock_pmpi_rank_shm_t* shm) {
  if (!shm) return;
  const uint32_t wlim = shm->win_count < GRIDLOCK_PMPI_MAX_WINDOWS
                            ? shm->win_count
                            : GRIDLOCK_PMPI_MAX_WINDOWS;
  for (uint32_t i = 0u; i < wlim; ++i) {
    if (shm->windows[i].active == 1u) {
      shm->windows[i].flags |= GRIDLOCK_PMPI_WIN_FLAG_LEAKED_AT_FINALIZE;
    }
  }
  const uint32_t plim = shm->persist_req_count < GRIDLOCK_PMPI_MAX_PERSIST_REQ
                            ? shm->persist_req_count
                            : GRIDLOCK_PMPI_MAX_PERSIST_REQ;
  for (uint32_t i = 0u; i < plim; ++i) {
    if (shm->persist_reqs[i].state == GRIDLOCK_PMPI_PERSIST_STATE_INACTIVE ||
        shm->persist_reqs[i].state == GRIDLOCK_PMPI_PERSIST_STATE_ACTIVE) {
      shm->persist_reqs[i].flags |= GRIDLOCK_PMPI_PERSIST_FLAG_UNFREED_FINALIZE;
    }
  }
}
