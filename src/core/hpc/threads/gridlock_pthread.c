/**
 * @file gridlock_pthread.c
 * @brief Lightweight LD_PRELOAD wrapper for 1:1 OS-thread lifecycle, mutex, and condvar tracing.
 *
 * Uses a thread-local reentrancy guard and atomic O_APPEND writes to the file specified by
 * GRIDLOCK_PTHREAD_TRACE_FILE. When that environment variable is unset, every hook is a
 * fast no-op with zero stdout/stderr output.
 */

#define _GNU_SOURCE
#include "GridlockPthreadTrace.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

typedef int (*fn_pthread_create_t)(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*);
typedef void (*fn_pthread_exit_t)(void*);
typedef int (*fn_pthread_join_t)(pthread_t, void**);
typedef int (*fn_pthread_detach_t)(pthread_t);
typedef int (*fn_pthread_mutex_lock_t)(pthread_mutex_t*);
typedef int (*fn_pthread_mutex_trylock_t)(pthread_mutex_t*);
typedef int (*fn_pthread_mutex_timedlock_t)(pthread_mutex_t*, const struct timespec*);
typedef int (*fn_pthread_mutex_unlock_t)(pthread_mutex_t*);
typedef int (*fn_pthread_cond_wait_t)(pthread_cond_t*, pthread_mutex_t*);
typedef int (*fn_pthread_cond_timedwait_t)(pthread_cond_t*, pthread_mutex_t*, const struct timespec*);
typedef int (*fn_pthread_cond_signal_t)(pthread_cond_t*);
typedef int (*fn_pthread_cond_broadcast_t)(pthread_cond_t*);

static fn_pthread_create_t real_pthread_create = NULL;
static fn_pthread_exit_t real_pthread_exit = NULL;
static fn_pthread_join_t real_pthread_join = NULL;
static fn_pthread_detach_t real_pthread_detach = NULL;
static fn_pthread_mutex_lock_t real_pthread_mutex_lock = NULL;
static fn_pthread_mutex_trylock_t real_pthread_mutex_trylock = NULL;
static fn_pthread_mutex_timedlock_t real_pthread_mutex_timedlock = NULL;
static fn_pthread_mutex_unlock_t real_pthread_mutex_unlock = NULL;
static fn_pthread_cond_wait_t real_pthread_cond_wait = NULL;
static fn_pthread_cond_timedwait_t real_pthread_cond_timedwait = NULL;
static fn_pthread_cond_signal_t real_pthread_cond_signal = NULL;
static fn_pthread_cond_broadcast_t real_pthread_cond_broadcast = NULL;

static int g_trace_fd = -1;
static int g_trace_init_done = 0;
static int g_rank_id = 0;

static __thread int t_in_hook = 0;

static long gl_gettid(void) {
#ifdef SYS_gettid
  return (long)syscall(SYS_gettid);
#else
  return (long)getpid();
#endif
}

static uint64_t gl_now_ns(void) {
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0ULL;
  return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void gl_load_sym(void* dst_fn_ptr, const char* name) {
  void* sym = dlsym(RTLD_NEXT, name);
  memcpy(dst_fn_ptr, &sym, sizeof(void*));
}

static void gl_resolve_symbols(void) {
  if (!real_pthread_create) gl_load_sym(&real_pthread_create, "pthread_create");
  if (!real_pthread_exit) gl_load_sym(&real_pthread_exit, "pthread_exit");
  if (!real_pthread_join) gl_load_sym(&real_pthread_join, "pthread_join");
  if (!real_pthread_detach) gl_load_sym(&real_pthread_detach, "pthread_detach");
  if (!real_pthread_mutex_lock) gl_load_sym(&real_pthread_mutex_lock, "pthread_mutex_lock");
  if (!real_pthread_mutex_trylock) gl_load_sym(&real_pthread_mutex_trylock, "pthread_mutex_trylock");
  if (!real_pthread_mutex_timedlock) gl_load_sym(&real_pthread_mutex_timedlock, "pthread_mutex_timedlock");
  if (!real_pthread_mutex_unlock) gl_load_sym(&real_pthread_mutex_unlock, "pthread_mutex_unlock");
  if (!real_pthread_cond_wait) gl_load_sym(&real_pthread_cond_wait, "pthread_cond_wait");
  if (!real_pthread_cond_timedwait) gl_load_sym(&real_pthread_cond_timedwait, "pthread_cond_timedwait");
  if (!real_pthread_cond_signal) gl_load_sym(&real_pthread_cond_signal, "pthread_cond_signal");
  if (!real_pthread_cond_broadcast) gl_load_sym(&real_pthread_cond_broadcast, "pthread_cond_broadcast");
}

static void gl_init_trace(void) {
  if (g_trace_init_done) return;
  t_in_hook = 1;
  gl_resolve_symbols();
  const char* path = getenv(GRIDLOCK_PTHREAD_TRACE_FILE_ENV);
  const char* rank_str = getenv(GRIDLOCK_PTHREAD_RANK_ENV);
  if (rank_str && rank_str[0] != '\0') {
    g_rank_id = atoi(rank_str);
    if (g_rank_id < 0) g_rank_id = 0;
  }
  if (path && path[0] != '\0') {
    g_trace_fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NONBLOCK, 0600);
  }
  g_trace_init_done = 1;
  t_in_hook = 0;
}

__attribute__((constructor)) static void gl_pthread_ctor(void) {
  gl_init_trace();
}

__attribute__((destructor)) static void gl_pthread_dtor(void) {
  if (g_trace_fd >= 0) {
    close(g_trace_fd);
    g_trace_fd = -1;
  }
}

static void gl_read_thread_name(char* buf, size_t len) {
  buf[0] = '-';
  buf[1] = '\0';
#if defined(__linux__)
  char tmp[32];
  memset(tmp, 0, sizeof(tmp));
  if (pthread_getname_np(pthread_self(), tmp, sizeof(tmp)) == 0 && tmp[0] != '\0') {
    size_t j = 0;
    for (size_t i = 0; tmp[i] != '\0' && j + 1 < len; ++i) {
      char c = tmp[i];
      if (c == '\n' || c == '\r' || c == '\t' || c == ' ') c = '_';
      buf[j++] = c;
    }
    buf[j] = '\0';
  }
#else
  (void)len;
#endif
}

static void gl_emit_event(int kind, uint64_t pt_id, long parent_tid, uint64_t obj_addr,
                          uint64_t aux_val, int ret_code) {
  if (g_trace_fd < 0) return;
  int saved_errno = errno;
  t_in_hook = 1;
  char tname[32];
  gl_read_thread_name(tname, sizeof(tname));
  char line[256];
  int n = snprintf(line, sizeof(line),
                   "E %llu %d %ld %d %llx %ld %llx %llu %d %s\n",
                   (unsigned long long)gl_now_ns(),
                   g_rank_id,
                   gl_gettid(),
                   kind,
                   (unsigned long long)pt_id,
                   parent_tid,
                   (unsigned long long)obj_addr,
                   (unsigned long long)aux_val,
                   ret_code,
                   tname);
  if (n > 0) {
    size_t to_write = (size_t)n < sizeof(line) ? (size_t)n : (sizeof(line) - 1);
    ssize_t ignored = write(g_trace_fd, line, to_write);
    (void)ignored;
  }
  t_in_hook = 0;
  errno = saved_errno;
}

typedef struct {
  void* (*start_routine)(void*);
  void* arg;
  long parent_tid;
} GlThreadTrampolineArg;

static void gl_thread_exit_cleanup(void* arg) {
  (void)arg;
  if (!t_in_hook && g_trace_fd >= 0) {
    gl_emit_event(GRIDLOCK_PT_THREAD_EXIT, (uint64_t)(uintptr_t)pthread_self(), 0, 0, 0, 0);
  }
}

static void* gl_thread_trampoline(void* raw) {
  GlThreadTrampolineArg copy;
  memcpy(&copy, raw, sizeof(copy));
  free(raw);

  if (g_trace_fd >= 0) {
    gl_emit_event(GRIDLOCK_PT_THREAD_START, (uint64_t)(uintptr_t)pthread_self(), copy.parent_tid, 0, 0, 0);
  }
  void* res = NULL;
  pthread_cleanup_push(gl_thread_exit_cleanup, NULL);
  res = copy.start_routine(copy.arg);
  pthread_cleanup_pop(1);
  return res;
}

int pthread_create(pthread_t* thread, const pthread_attr_t* attr, void* (*start_routine)(void*), void* arg) {
  if (!real_pthread_create) {
    t_in_hook = 1;
    gl_resolve_symbols();
    t_in_hook = 0;
  }
  if (!real_pthread_create) return ENOSYS;
  if (!g_trace_init_done) gl_init_trace();
  if (t_in_hook || g_trace_fd < 0) {
    return real_pthread_create(thread, attr, start_routine, arg);
  }

  t_in_hook = 1;
  GlThreadTrampolineArg* wrap = (GlThreadTrampolineArg*)malloc(sizeof(GlThreadTrampolineArg));
  t_in_hook = 0;
  if (!wrap) {
    return real_pthread_create(thread, attr, start_routine, arg);
  }
  const long parent_tid = gl_gettid();
  wrap->start_routine = start_routine;
  wrap->arg = arg;
  wrap->parent_tid = parent_tid;

  int rc = real_pthread_create(thread, attr, gl_thread_trampoline, wrap);
  if (rc != 0) {
    t_in_hook = 1;
    free(wrap);
    t_in_hook = 0;
    return rc;
  }
  uint64_t child_pt = (uint64_t)(uintptr_t)(*thread);
  gl_emit_event(GRIDLOCK_PT_THREAD_CREATE, child_pt, parent_tid, 0, 0, rc);
  return rc;
}

void pthread_exit(void* retval) {
  if (!real_pthread_exit) {
    t_in_hook = 1;
    gl_resolve_symbols();
    t_in_hook = 0;
  }
  if (!t_in_hook && g_trace_fd >= 0) {
    gl_emit_event(GRIDLOCK_PT_THREAD_EXIT, (uint64_t)(uintptr_t)pthread_self(), 0, 0, 0, 0);
  }
  real_pthread_exit(retval);
  __builtin_unreachable();
}

int pthread_join(pthread_t thread, void** retval) {
  if (!real_pthread_join) {
    t_in_hook = 1;
    gl_resolve_symbols();
    t_in_hook = 0;
  }
  if (!real_pthread_join) return ENOSYS;
  int rc = real_pthread_join(thread, retval);
  if (!t_in_hook && g_trace_fd >= 0) {
    gl_emit_event(GRIDLOCK_PT_THREAD_JOIN, (uint64_t)(uintptr_t)thread, 0, 0, 0, rc);
  }
  return rc;
}

int pthread_detach(pthread_t thread) {
  if (!real_pthread_detach) {
    t_in_hook = 1;
    gl_resolve_symbols();
    t_in_hook = 0;
  }
  if (!real_pthread_detach) return ENOSYS;
  int rc = real_pthread_detach(thread);
  if (!t_in_hook && g_trace_fd >= 0) {
    gl_emit_event(GRIDLOCK_PT_THREAD_DETACH, (uint64_t)(uintptr_t)thread, 0, 0, 0, rc);
  }
  return rc;
}

int pthread_mutex_lock(pthread_mutex_t* mutex) {
  if (!real_pthread_mutex_lock) {
    t_in_hook = 1;
    gl_resolve_symbols();
    t_in_hook = 0;
  }
  if (!real_pthread_mutex_lock) return ENOSYS;
  if (t_in_hook || g_trace_fd < 0) {
    return real_pthread_mutex_lock(mutex);
  }
  uint64_t addr = (uint64_t)(uintptr_t)mutex;
  uint64_t pt = (uint64_t)(uintptr_t)pthread_self();
  gl_emit_event(GRIDLOCK_PT_MUTEX_LOCK_ENTER, pt, 0, addr, 0, 0);
  uint64_t t0 = gl_now_ns();
  int rc = real_pthread_mutex_lock(mutex);
  uint64_t dt = gl_now_ns() - t0;
  gl_emit_event(GRIDLOCK_PT_MUTEX_LOCK_ACQ, pt, 0, addr, dt, rc);
  return rc;
}

int pthread_mutex_trylock(pthread_mutex_t* mutex) {
  if (!real_pthread_mutex_trylock) {
    t_in_hook = 1;
    gl_resolve_symbols();
    t_in_hook = 0;
  }
  if (!real_pthread_mutex_trylock) return ENOSYS;
  int rc = real_pthread_mutex_trylock(mutex);
  if (!t_in_hook && g_trace_fd >= 0) {
    gl_emit_event(GRIDLOCK_PT_MUTEX_TRYLOCK, (uint64_t)(uintptr_t)pthread_self(), 0,
                  (uint64_t)(uintptr_t)mutex, 0, rc);
  }
  return rc;
}

int pthread_mutex_timedlock(pthread_mutex_t* mutex, const struct timespec* abs_timeout) {
  if (!real_pthread_mutex_timedlock) {
    t_in_hook = 1;
    gl_resolve_symbols();
    t_in_hook = 0;
  }
  if (!real_pthread_mutex_timedlock) return ENOSYS;
  if (t_in_hook || g_trace_fd < 0) {
    return real_pthread_mutex_timedlock(mutex, abs_timeout);
  }
  uint64_t addr = (uint64_t)(uintptr_t)mutex;
  uint64_t pt = (uint64_t)(uintptr_t)pthread_self();
  gl_emit_event(GRIDLOCK_PT_MUTEX_LOCK_ENTER, pt, 0, addr, 0, 0);
  uint64_t t0 = gl_now_ns();
  int rc = real_pthread_mutex_timedlock(mutex, abs_timeout);
  uint64_t dt = gl_now_ns() - t0;
  gl_emit_event(GRIDLOCK_PT_MUTEX_LOCK_ACQ, pt, 0, addr, dt, rc);
  return rc;
}

int pthread_mutex_unlock(pthread_mutex_t* mutex) {
  if (!real_pthread_mutex_unlock) {
    t_in_hook = 1;
    gl_resolve_symbols();
    t_in_hook = 0;
  }
  if (!real_pthread_mutex_unlock) return ENOSYS;
  int rc = real_pthread_mutex_unlock(mutex);
  if (!t_in_hook && g_trace_fd >= 0) {
    gl_emit_event(GRIDLOCK_PT_MUTEX_UNLOCK, (uint64_t)(uintptr_t)pthread_self(), 0,
                  (uint64_t)(uintptr_t)mutex, 0, rc);
  }
  return rc;
}

int pthread_cond_wait(pthread_cond_t* cond, pthread_mutex_t* mutex) {
  if (!real_pthread_cond_wait) {
    t_in_hook = 1;
    gl_resolve_symbols();
    t_in_hook = 0;
  }
  if (!real_pthread_cond_wait) return ENOSYS;
  if (t_in_hook || g_trace_fd < 0) {
    return real_pthread_cond_wait(cond, mutex);
  }
  uint64_t caddr = (uint64_t)(uintptr_t)cond;
  uint64_t maddr = (uint64_t)(uintptr_t)mutex;
  uint64_t pt = (uint64_t)(uintptr_t)pthread_self();
  gl_emit_event(GRIDLOCK_PT_COND_WAIT_ENTER, pt, 0, caddr, maddr, 0);
  uint64_t t0 = gl_now_ns();
  int rc = real_pthread_cond_wait(cond, mutex);
  uint64_t dt = gl_now_ns() - t0;
  gl_emit_event(GRIDLOCK_PT_COND_WAIT_EXIT, pt, 0, caddr, dt, rc);
  return rc;
}

int pthread_cond_timedwait(pthread_cond_t* cond, pthread_mutex_t* mutex, const struct timespec* abstime) {
  if (!real_pthread_cond_timedwait) {
    t_in_hook = 1;
    gl_resolve_symbols();
    t_in_hook = 0;
  }
  if (!real_pthread_cond_timedwait) return ENOSYS;
  if (t_in_hook || g_trace_fd < 0) {
    return real_pthread_cond_timedwait(cond, mutex, abstime);
  }
  uint64_t caddr = (uint64_t)(uintptr_t)cond;
  uint64_t maddr = (uint64_t)(uintptr_t)mutex;
  uint64_t pt = (uint64_t)(uintptr_t)pthread_self();
  gl_emit_event(GRIDLOCK_PT_COND_WAIT_ENTER, pt, 0, caddr, maddr, 0);
  uint64_t t0 = gl_now_ns();
  int rc = real_pthread_cond_timedwait(cond, mutex, abstime);
  uint64_t dt = gl_now_ns() - t0;
  gl_emit_event(GRIDLOCK_PT_COND_WAIT_EXIT, pt, 0, caddr, dt, rc);
  return rc;
}

int pthread_cond_signal(pthread_cond_t* cond) {
  if (!real_pthread_cond_signal) {
    t_in_hook = 1;
    gl_resolve_symbols();
    t_in_hook = 0;
  }
  if (!real_pthread_cond_signal) return ENOSYS;
  int rc = real_pthread_cond_signal(cond);
  if (!t_in_hook && g_trace_fd >= 0) {
    gl_emit_event(GRIDLOCK_PT_COND_SIGNAL, (uint64_t)(uintptr_t)pthread_self(), 0,
                  (uint64_t)(uintptr_t)cond, 0, rc);
  }
  return rc;
}

int pthread_cond_broadcast(pthread_cond_t* cond) {
  if (!real_pthread_cond_broadcast) {
    t_in_hook = 1;
    gl_resolve_symbols();
    t_in_hook = 0;
  }
  if (!real_pthread_cond_broadcast) return ENOSYS;
  int rc = real_pthread_cond_broadcast(cond);
  if (!t_in_hook && g_trace_fd >= 0) {
    gl_emit_event(GRIDLOCK_PT_COND_BROADCAST, (uint64_t)(uintptr_t)pthread_self(), 0,
                  (uint64_t)(uintptr_t)cond, 0, rc);
  }
  return rc;
}
