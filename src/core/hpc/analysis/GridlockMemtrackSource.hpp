/// @file GridlockMemtrackSource.hpp
/// @brief Embedded standalone C99/GNU C source for GridLock's lightweight `LD_PRELOAD` heap caller-attribution interposer (`>= 4 KB` allocations).

#pragma once

namespace gridlock::core {

/// @brief Returns the standalone C source compiled on demand into `/tmp/gridlock_memtrack_v2_<uid>.so` for live memory-profiler attribution.
/// @par Interposer Architecture
/// Hooks `malloc`, `calloc`, `realloc`, and `free` for allocations of at least 4096 bytes, captures
/// shallow caller backtraces via `_Unwind_Backtrace`, uses a static bootstrap arena during `dlsym`
/// initialization to avoid recursion, and periodically flushes per-caller live and peak byte
/// buckets to a sidecar telemetry file read by `ProcSmapsCollector`.
/// @returns NUL-terminated C99/GNU C source string.
inline const char* preloadTrackerCSource() {
  return R"C_SRC(
// Lightweight >=4 KB malloc/calloc/realloc/free caller-attribution preload library.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <unwind.h>
#define MIN_TRACK_BYTES 4096ULL
#define PTR_SLOTS 16384U
#define BUCKET_SLOTS 512U
#define TOMBSTONE ((uintptr_t)1U)
typedef struct { uintptr_t ptr; uint64_t size; uint32_t bucket; } PtrRec;
typedef struct { char module[192]; char symbol[128]; uint64_t live_bytes, peak_bytes, alloc_count; int used; } Bucket;
typedef struct { uintptr_t pcs[8]; int count; } TraceState;
static void* (*real_malloc)(size_t) = NULL;
static void* (*real_calloc)(size_t, size_t) = NULL;
static void* (*real_realloc)(void*, size_t) = NULL;
static void  (*real_free)(void*) = NULL;
static volatile int g_init_state = 0;
static _Alignas(16) unsigned char g_boot_buf[65536];
static _Alignas(64) size_t g_boot_off = 0;
static __thread int g_in_init = 0;
static __thread int g_in_hook = 0;
static _Alignas(64) pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static _Alignas(64) volatile uint32_t g_live_tracked = 0;
static _Alignas(64) uint32_t g_ptr_used = 0;
static uint64_t g_unsaved_delta = 0, g_last_flush_ms = 0;
static int g_ever_flushed = 0;
static PtrRec g_ptrs[PTR_SLOTS];
static Bucket g_buckets[BUCKET_SLOTS];
static int is_boot_ptr(const void* p) { const unsigned char* b = (const unsigned char*)p; return b >= g_boot_buf && b < (g_boot_buf + sizeof(g_boot_buf)); }
static void* boot_alloc(size_t sz) {
  if (sz > sizeof(g_boot_buf) - 32U) return NULL;
  size_t aligned = (sz + 15U) & ~((size_t)15U);
  size_t need = aligned + 16U;
  size_t cur = __atomic_load_n(&g_boot_off, __ATOMIC_RELAXED);
  for (;;) {
    if (cur > sizeof(g_boot_buf) || need > sizeof(g_boot_buf) - cur) return NULL;
    if (__atomic_compare_exchange_n(&g_boot_off, &cur, cur + need, 1, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
      ((size_t*)(g_boot_buf + cur))[0] = sz;
      void* out = (void*)(g_boot_buf + cur + 16U);
      memset(out, 0, sz);
      return out;
    }
  }
}
static void resolve_real_funcs(void) {
  if (__atomic_load_n(&g_init_state, __ATOMIC_ACQUIRE) == 2) return;
  int exp = 0;
  if (__atomic_compare_exchange_n(&g_init_state, &exp, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
    g_in_init = 1;
    *(void**)(&real_malloc) = dlsym(RTLD_NEXT, "malloc"); *(void**)(&real_calloc) = dlsym(RTLD_NEXT, "calloc");
    *(void**)(&real_realloc) = dlsym(RTLD_NEXT, "realloc"); *(void**)(&real_free) = dlsym(RTLD_NEXT, "free");
    g_in_init = 0;
    __atomic_store_n(&g_init_state, 2, __ATOMIC_RELEASE);
    return;
  }
  if (g_in_init) return;
  while (__atomic_load_n(&g_init_state, __ATOMIC_ACQUIRE) != 2) { sched_yield(); }
}
static _Unwind_Reason_Code unwind_cb(struct _Unwind_Context* ctx, void* arg) {
  TraceState* st = (TraceState*)arg; uintptr_t ip = _Unwind_GetIP(ctx);
  if (ip && st->count < 8) { st->pcs[st->count++] = ip; if (st->count >= 8) return _URC_END_OF_STACK; }
  return _URC_NO_REASON;
}
static int is_wrapper_lib(const char* f) {
  return !f || !f[0] || strstr(f, "gridlock_memtrack") || strstr(f, "libstdc++.so") || strstr(f, "libc.so") || strstr(f, "libgcc_s.so") || strstr(f, "ld-linux");
}
static void resolve_caller(char* mod_out, size_t mod_sz, char* sym_out, size_t sym_sz) {
  TraceState st; st.count = 0; _Unwind_Backtrace(unwind_cb, &st);
  const char *best_mod = "[heap]", *best_sym = NULL; uintptr_t best_off = 0U;
  for (int i = 1; i < st.count; ++i) {
    Dl_info info; uintptr_t call_pc = st.pcs[i] - 1U;
    if (dladdr((void*)call_pc, &info) && info.dli_fname && info.dli_fname[0]) {
      best_mod = info.dli_fname; best_sym = (info.dli_sname && info.dli_sname[0]) ? info.dli_sname : NULL;
      best_off = call_pc >= (uintptr_t)info.dli_fbase ? (call_pc - (uintptr_t)info.dli_fbase) : call_pc;
      if (!is_wrapper_lib(info.dli_fname)) break;
    }
  }
  snprintf(mod_out, mod_sz, "%s", best_mod);
  if (best_sym) snprintf(sym_out, sym_sz, "%s", best_sym);
  else snprintf(sym_out, sym_sz, "+0x%llx", (unsigned long long)best_off);
}
static void maybe_flush_locked(int force) {
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
  uint64_t now = (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
  if (!force && g_ever_flushed && g_unsaved_delta < 65536ULL && (now - g_last_flush_ms) < 35ULL) return;
  char dir_p[256], tmp_p[320], out_p[320]; int pid = (int)getpid();
  const char* env_dir = getenv("GRIDLOCK_MEMTRACK_DIR");
  const char* xdg_rt = getenv("XDG_RUNTIME_DIR");
  const char* home = getenv("HOME");
  if (env_dir && env_dir[0] == '/') snprintf(dir_p, sizeof(dir_p), "%s", env_dir);
  else if (xdg_rt && xdg_rt[0] == '/') snprintf(dir_p, sizeof(dir_p), "%s/gridlock_memtrack", xdg_rt);
  else if (home && home[0] == '/') snprintf(dir_p, sizeof(dir_p), "%s/.cache/gridlock_memtrack", home);
  else return;
  (void)mkdir(dir_p, 0700);
  struct stat dst;
  if (lstat(dir_p, &dst) != 0 || !S_ISDIR(dst.st_mode) || S_ISLNK(dst.st_mode) || dst.st_uid != geteuid()) return;
  snprintf(tmp_p, sizeof(tmp_p), "%s/gridlock_mem_%d.tsv.tmp", dir_p, pid);
  snprintf(out_p, sizeof(out_p), "%s/gridlock_mem_%d.tsv", dir_p, pid);
  (void)unlink(tmp_p);
  int fd = open(tmp_p, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
  if (fd < 0) return;
  FILE* fp = fdopen(fd, "w");
  if (!fp) { close(fd); (void)unlink(tmp_p); return; }
  for (uint32_t i = 0; i < BUCKET_SLOTS; ++i)
    if (g_buckets[i].used && (g_buckets[i].live_bytes > 0 || g_buckets[i].peak_bytes >= 65536ULL))
      fprintf(fp, "%s\t%s\t%llu\t%llu\t%llu\n", g_buckets[i].module, g_buckets[i].symbol,
              (unsigned long long)g_buckets[i].live_bytes, (unsigned long long)g_buckets[i].peak_bytes, (unsigned long long)g_buckets[i].alloc_count);
  fclose(fp); rename(tmp_p, out_p); g_unsaved_delta = 0; g_last_flush_ms = now; g_ever_flushed = 1;
}
static uint32_t find_or_create_bucket(const char* mod, const char* sym) {
  uint32_t h = 2166136261U;
  for (const char* p = mod; *p; ++p) h = (h ^ (unsigned char)(*p)) * 16777619U;
  for (const char* p = sym; *p; ++p) h = (h ^ (unsigned char)(*p)) * 16777619U;
  for (uint32_t s = 0; s < BUCKET_SLOTS; ++s) {
    uint32_t idx = (h + s) & (BUCKET_SLOTS - 1U);
    if (!g_buckets[idx].used) { g_buckets[idx].used = 1; snprintf(g_buckets[idx].module, sizeof(g_buckets[idx].module), "%s", mod); snprintf(g_buckets[idx].symbol, sizeof(g_buckets[idx].symbol), "%s", sym); return idx; }
    if (strcmp(g_buckets[idx].module, mod) == 0 && strcmp(g_buckets[idx].symbol, sym) == 0) return idx;
  }
  return 0U;
}
static uint32_t ptr_hash(uintptr_t p) { return (uint32_t)(((p >> 4) * 11400714819323198485ULL) >> 50); }
static void record_alloc(void* p, size_t sz) {
  if (!p || sz < MIN_TRACK_BYTES) return;
  g_in_hook = 1; char mod[192], sym[128]; resolve_caller(mod, sizeof(mod), sym, sizeof(sym));
  pthread_mutex_lock(&g_lock);
  if (g_ptr_used < (PTR_SLOTS * 3U) / 4U) {
    uint32_t b = find_or_create_bucket(mod, sym), h = ptr_hash((uintptr_t)p); int64_t tomb = -1;
    for (uint32_t s = 0; s < PTR_SLOTS; ++s) {
      uint32_t idx = (h + s) & (PTR_SLOTS - 1U);
      if (g_ptrs[idx].ptr == 0U) {
        uint32_t dst = (tomb >= 0) ? (uint32_t)tomb : idx; if (tomb < 0) ++g_ptr_used;
        g_ptrs[dst].ptr = (uintptr_t)p; g_ptrs[dst].size = sz; g_ptrs[dst].bucket = b;
        g_buckets[b].live_bytes += sz; g_buckets[b].alloc_count += 1U;
        if (g_buckets[b].live_bytes > g_buckets[b].peak_bytes) g_buckets[b].peak_bytes = g_buckets[b].live_bytes;
        __atomic_add_fetch(&g_live_tracked, 1U, __ATOMIC_RELAXED); g_unsaved_delta += sz; maybe_flush_locked(0); break;
      }
      if (g_ptrs[idx].ptr == TOMBSTONE && tomb < 0) tomb = (int64_t)idx;
    }
  }
  pthread_mutex_unlock(&g_lock); g_in_hook = 0;
}
static void record_free(void* p) {
  if (!p || __atomic_load_n(&g_live_tracked, __ATOMIC_RELAXED) == 0U) return;
  g_in_hook = 1; pthread_mutex_lock(&g_lock); uint32_t h = ptr_hash((uintptr_t)p);
  for (uint32_t s = 0; s < PTR_SLOTS; ++s) {
    uint32_t idx = (h + s) & (PTR_SLOTS - 1U);
    if (g_ptrs[idx].ptr == 0U) break;
    if (g_ptrs[idx].ptr == (uintptr_t)p) {
      uint32_t b = g_ptrs[idx].bucket; uint64_t sz = g_ptrs[idx].size;
      g_buckets[b].live_bytes = (g_buckets[b].live_bytes >= sz) ? (g_buckets[b].live_bytes - sz) : 0U;
      g_ptrs[idx].ptr = TOMBSTONE; g_ptrs[idx].size = 0U;
      __atomic_sub_fetch(&g_live_tracked, 1U, __ATOMIC_RELAXED); g_unsaved_delta += sz; maybe_flush_locked(0); break;
    }
  }
  pthread_mutex_unlock(&g_lock); g_in_hook = 0;
}
void* malloc(size_t sz) {
  if (g_in_init) return boot_alloc(sz);
  if (__atomic_load_n(&g_init_state, __ATOMIC_ACQUIRE) != 2) resolve_real_funcs();
  if (!real_malloc) return boot_alloc(sz);
  void* p = real_malloc(sz); if (!g_in_hook && sz >= MIN_TRACK_BYTES) record_alloc(p, sz); return p;
}
void* calloc(size_t n, size_t sz) {
  if (g_in_init) return boot_alloc(n * sz);
  if (__atomic_load_n(&g_init_state, __ATOMIC_ACQUIRE) != 2) resolve_real_funcs();
  if (!real_calloc) return boot_alloc(n * sz);
  void* p = real_calloc(n, sz); if (!g_in_hook && (uint64_t)n * (uint64_t)sz >= MIN_TRACK_BYTES) record_alloc(p, n * sz); return p;
}
void free(void* p) {
  if (!p || is_boot_ptr(p) || g_in_init) return;
  if (__atomic_load_n(&g_init_state, __ATOMIC_ACQUIRE) != 2) resolve_real_funcs();
  if (!real_free) return;
  if (!g_in_hook) record_free(p); real_free(p);
}
void* realloc(void* old_p, size_t new_sz) {
  if (g_in_init) {
    void* np = boot_alloc(new_sz);
    if (np && old_p && is_boot_ptr(old_p)) {
      size_t osz = ((const size_t*)((const unsigned char*)old_p - 16U))[0];
      memcpy(np, old_p, osz < new_sz ? osz : new_sz);
    }
    return np;
  }
  if (is_boot_ptr(old_p)) {
    resolve_real_funcs();
    void* np = real_malloc ? real_malloc(new_sz) : boot_alloc(new_sz);
    if (np && old_p) { size_t osz = ((const size_t*)((const unsigned char*)old_p - 16U))[0]; memcpy(np, old_p, osz < new_sz ? osz : new_sz); }
    return np;
  }
  if (__atomic_load_n(&g_init_state, __ATOMIC_ACQUIRE) != 2) resolve_real_funcs();
  if (!real_realloc) return boot_alloc(new_sz);
  if (!g_in_hook && old_p) record_free(old_p);
  void* np = real_realloc(old_p, new_sz); if (!g_in_hook && np && new_sz >= MIN_TRACK_BYTES) record_alloc(np, new_sz); return np;
}
__attribute__((destructor)) static void gridlock_memtrack_fini(void) {
  if (g_ever_flushed) { g_in_hook = 1; pthread_mutex_lock(&g_lock); maybe_flush_locked(1); pthread_mutex_unlock(&g_lock); g_in_hook = 0; }
}
)C_SRC";
}

}  // namespace gridlock::core
