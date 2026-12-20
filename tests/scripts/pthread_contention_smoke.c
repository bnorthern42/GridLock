/**
 * @file pthread_contention_smoke.c
 * @brief Synthetic pthread helper binary for LD_PRELOAD contention & condvar smoke testing.
 */

#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <time.h>

static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static int g_ready = 0;

static void sleep_ms(long ms) {
  struct timespec ts;
  ts.tv_sec = ms / 1000;
  ts.tv_nsec = (ms % 1000) * 1000000L;
  nanosleep(&ts, NULL);
}

static void* worker_holder(void* arg) {
  (void)arg;
#ifdef __linux__
  pthread_setname_np(pthread_self(), "gl_holder");
#endif
  pthread_mutex_lock(&g_mtx);
  sleep_ms(12);
  g_ready = 1;
  pthread_cond_signal(&g_cv);
  pthread_mutex_unlock(&g_mtx);
  return NULL;
}

static void* worker_waiter(void* arg) {
  (void)arg;
#ifdef __linux__
  pthread_setname_np(pthread_self(), "gl_waiter");
#endif
  sleep_ms(2);
  pthread_mutex_lock(&g_mtx);
  while (!g_ready) {
    pthread_cond_wait(&g_cv, &g_mtx);
  }
  pthread_mutex_unlock(&g_mtx);
  return NULL;
}

int main(void) {
  pthread_t t1, t2;
  if (pthread_create(&t1, NULL, worker_holder, NULL) != 0) return 1;
  if (pthread_create(&t2, NULL, worker_waiter, NULL) != 0) return 2;
  pthread_join(t1, NULL);
  pthread_join(t2, NULL);
  return 0;
}
