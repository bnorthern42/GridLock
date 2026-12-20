/**
 * @file GridlockPthreadTrace.h
 * @brief Shared C99/C++ wire-format constants for libgridlock_pthread LD_PRELOAD tracing.
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Environment variable specifying the append-only trace file path. */
#define GRIDLOCK_PTHREAD_TRACE_FILE_ENV "GRIDLOCK_PTHREAD_TRACE_FILE"

/** @brief Optional environment variable providing the MPI rank index (defaults to 0). */
#define GRIDLOCK_PTHREAD_RANK_ENV "GRIDLOCK_PTHREAD_RANK"

/** @brief Event kind tags emitted on each trace line. */
enum GridlockPthreadEventKind {
  GRIDLOCK_PT_THREAD_CREATE = 1,
  GRIDLOCK_PT_THREAD_START = 2,
  GRIDLOCK_PT_THREAD_EXIT = 3,
  GRIDLOCK_PT_THREAD_JOIN = 4,
  GRIDLOCK_PT_THREAD_DETACH = 5,
  GRIDLOCK_PT_MUTEX_LOCK_ENTER = 10,
  GRIDLOCK_PT_MUTEX_LOCK_ACQ = 11,
  GRIDLOCK_PT_MUTEX_TRYLOCK = 12,
  GRIDLOCK_PT_MUTEX_UNLOCK = 13,
  GRIDLOCK_PT_COND_WAIT_ENTER = 20,
  GRIDLOCK_PT_COND_WAIT_EXIT = 21,
  GRIDLOCK_PT_COND_SIGNAL = 22,
  GRIDLOCK_PT_COND_BROADCAST = 23
};

#ifdef __cplusplus
}
#endif
