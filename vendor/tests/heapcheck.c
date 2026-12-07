// LD_PRELOAD allocator counter for the Logistics runtime (calloc/free only).
// Prints "HEAPCHECK alloc=<n> free=<m>" at process exit; any alloc != free
// (after the baseline of libc's own start-up allocations, measured with the
// same shim on an empty program) is a leak in the compiled program.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <pthread.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *(*real_calloc)(size_t, size_t);
static void (*real_free)(void *);
static void *(*real_malloc)(size_t);
static long n_calloc, n_malloc, n_free;
static long n_threads;   // informational: threads created via pthread_create
static int in_hook;
static int in_create;    // inside pthread_create: libc allocates its own
                         // thread bookkeeping; exclude it from the program's
                         // balance (glibc frees it whenever it pleases)
#define MAXTB 256
static void *tblocks[MAXTB];
static int n_tb;

// tiny bump allocator used only while dlsym resolves the real functions
static char boot[4096];
static size_t boot_used;

static void *boot_alloc(size_t n) {
  n = (n + 15) & ~(size_t)15;
  if (boot_used + n > sizeof boot) abort();
  void *p = boot + boot_used;
  boot_used += n;
  return p;
}

static void init(void) {
  if (!real_calloc) real_calloc = dlsym(RTLD_NEXT, "calloc");
  if (!real_free) real_free = dlsym(RTLD_NEXT, "free");
  if (!real_malloc) real_malloc = dlsym(RTLD_NEXT, "malloc");
}

static int is_boot(const void *p) {
  return (const char *)p >= boot && (const char *)p < boot + sizeof boot;
}

// optional leak inventory: HEAPCHECK_DETAIL=1 prints surviving blocks
#define MAXTRACK 4096
static void *tracked[MAXTRACK];
static size_t tsize[MAXTRACK];
static int n_tracked;

static void track(void *p, size_t n) {
  if (n_tracked < MAXTRACK) { tracked[n_tracked] = p; tsize[n_tracked] = n; n_tracked++; }
}

static void untrack(void *p) {
  for (int i = 0; i < n_tracked; i++) {
    if (tracked[i] == p) { tracked[i] = tracked[n_tracked-1]; tsize[i] = tsize[n_tracked-1]; n_tracked--; return; }
  }
}

void *calloc(size_t n, size_t s) {
  if (!real_calloc) {
    if (in_hook) return boot_alloc(n * s);
    in_hook = 1;
    init();
    in_hook = 0;
    if (!real_calloc) return boot_alloc(n * s);
  }
  void *p = real_calloc(n, s);
  if (in_create) {   // libc's own thread bookkeeping, not the program's
    if (n_tb < MAXTB) tblocks[n_tb++] = p;
    return p;
  }
  n_calloc++;
  track(p, n * s);
  return p;
}

void *malloc(size_t n) {
  if (!real_malloc) {
    if (in_hook) return boot_alloc(n);
    in_hook = 1;
    init();
    in_hook = 0;
    if (!real_malloc) return boot_alloc(n);
  }
  n_malloc++;
  void *p = real_malloc(n);
  track(p, n);
  return p;
}

static int is_thread_block(const void *p) {
  for (int i = 0; i < n_tb; i++) {
    if (tblocks[i] == p) { tblocks[i] = tblocks[n_tb-1]; n_tb--; return 1; }
  }
  return 0;
}

void free(void *p) {
  if (!p || is_boot(p)) return;
  if (!real_free) {
    in_hook = 1;
    init();
    in_hook = 0;
    if (!real_free) abort();
  }
  if (is_thread_block(p)) { real_free(p); return; }  // libc's, whenever it goes
  n_free++;
  untrack(p);
  real_free(p);
}

// libc allocates thread bookkeeping through the interposed calloc (one block
// per pthread_create here) and never frees it from the program's view. Count
// the threads and discount them in the report, so dispatch ALL programs are
// judged on their own allocations.
int pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg) {
  static int (*real_create)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
  if (!real_create) {
    in_hook = 1;
    real_create = (int (*)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *))dlsym(RTLD_NEXT, "pthread_create");
    in_hook = 0;
  }
  n_threads++;
  in_create = 1;
  int rc = real_create(t, a, fn, arg);
  in_create = 0;
  return rc;
}

__attribute__((destructor)) static void report(void) {
  fprintf(stderr, "HEAPCHECK calloc=%ld malloc=%ld free=%ld threads=%ld\n",
          n_calloc, n_malloc, n_free, n_threads);
  if (getenv("HEAPCHECK_DETAIL")) {
    for (int i = 0; i < n_tracked; i++) {
      unsigned char *b = (unsigned char *)tracked[i];
      fprintf(stderr, "  SURVIVOR %p size=%zu bytes0=%02x %02x %02x %02x %02x %02x\n",
              (void *)b, tsize[i], b[0], b[1], b[2], b[3], b[4], b[5]);
    }
  }
}
