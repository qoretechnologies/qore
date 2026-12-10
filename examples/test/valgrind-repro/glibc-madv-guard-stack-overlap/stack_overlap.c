/* stack_overlap.c Copyright (C) 2026 Qore Technologies, s.r.o.

   Standalone C/pthreads reproduction (no Qore code, no sleeps) of the valgrind 3.26.0 + glibc 2.42+
   (Linux 6.13+) false positive reported in qore#8929, qore#8308, and qore#8062
   (https://bugs.kde.org/show_bug.cgi?id=514297).

   The outcome depends on valgrind's thread scheduling and mmap placement, so this program reproduces
   intermittently (most runs on a lightly loaded host and far less often under heavy load, roughly 1 in 4
   to 1 in 17 observed; run.sh retries up to ATTEMPTS=5 times by default).

   Mechanism:
   1. On Linux >= 6.13, glibc >= 2.42 installs pthread stack guard pages with madvise(MADV_GUARD_INSTALL)
      instead of mprotect(PROT_NONE).  Valgrind (up to at least 3.26.0) does not track MADV_GUARD_INSTALL,
      so adjacent thread stacks appear as one contiguous rw- mapping.
   2. When live thread C's stack is mapped directly above thread B's stack, valgrind registers C's stack
      range starting at B's bottom page B0.
   3. When B exits and is evicted from glibc's 40 MB thread stack cache (munmap), C stays alive with its
      stale registered stack start B0.
   4. When a later thread's stack is mapped below B0 shifted so its top page overlaps B0, exits into
      glibc's stack cache (valgrind marks its used frames unaddressable), and is reused by another thread
      while C was recently active, the reused thread's initial SP lies above B0 (inside C's stale registered
      range).  When its first function prologue (big_frame() here, AsyncIoControllerPriv::processCommands(),
      qore_object_private::customDeref() via AsyncIoControllerPriv::submit(), or TryStatement::execImpl() in
      Qore) moves %rsp below B0, valgrind misclassifies the SP move as a stack switch, skips marking the
      new frame addressable, and reports "Invalid read/write" in frame #0 on the thread's own stack.

   Workaround:
   Under test/cpp/valgrind-noguard.c (MADV_GUARD_INSTALL -> EINVAL, so glibc falls back to mprotect(PROT_NONE)),
   every thread stack is registered disjointly and valgrind reports 0 errors.  By contrast,
   --sim-hints=no-nptl-pthread-stackcache avoids cached-stack reuse in this small program, but does NOT
   prevent valgrind from merging thread-stack registrations and does NOT reliably prevent the false positive
   in Qore (see examples/test/valgrind.supp).
*/

#define _GNU_SOURCE
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static void checked_rc(int rc, const char* what) {
    if (rc != 0) {
        fprintf(stderr, "%s failed: %s\n", what, strerror(rc));
        exit(2);
    }
}

static void checked_create(pthread_t* t, void* (*fn)(void*), void* arg) {
    checked_rc(pthread_create(t, NULL, fn, arg), "pthread_create");
}

static void checked_join(pthread_t t) {
    checked_rc(pthread_join(t, NULL), "pthread_join");
}

typedef struct {
    pthread_mutex_t mtx;
    pthread_cond_t cv;
    int ready;
    int ping;
    int pong;
    int release;
} gate_t;

static void gate_init(gate_t* g) {
    checked_rc(pthread_mutex_init(&g->mtx, NULL), "pthread_mutex_init");
    checked_rc(pthread_cond_init(&g->cv, NULL), "pthread_cond_init");
    g->ready = 0;
    g->ping = 0;
    g->pong = 0;
    g->release = 0;
}

static void gate_destroy(gate_t* g) {
    checked_rc(pthread_cond_destroy(&g->cv), "pthread_cond_destroy");
    checked_rc(pthread_mutex_destroy(&g->mtx), "pthread_mutex_destroy");
}

__attribute__((noinline))
static void big_frame(int n) {
    volatile uint64_t buf[512]; /* 4 KB frame: crosses the 4 KB page boundary B0 */
    for (int i = 0; i < 512; ++i) {
        buf[i] = (uint64_t)(n + i);
    }
    (void)buf[0];
}

static void* gated_thread(void* arg) {
    gate_t* g = (gate_t*)arg;
    big_frame(1);
    pthread_mutex_lock(&g->mtx);
    g->ready = 1;
    pthread_cond_broadcast(&g->cv);
    while (!g->release) {
        if (g->ping != g->pong) {
            int p = g->ping;
            pthread_mutex_unlock(&g->mtx);
            big_frame(p);
            pthread_mutex_lock(&g->mtx);
            g->pong = p;
            pthread_cond_broadcast(&g->cv);
        } else {
            pthread_cond_wait(&g->cv, &g->mtx);
        }
    }
    pthread_mutex_unlock(&g->mtx);
    return NULL;
}

static void gate_wait_ready(gate_t* g) {
    pthread_mutex_lock(&g->mtx);
    while (!g->ready) {
        pthread_cond_wait(&g->cv, &g->mtx);
    }
    pthread_mutex_unlock(&g->mtx);
}

static void gate_ping(gate_t* g) {
    pthread_mutex_lock(&g->mtx);
    int p = ++g->ping;
    pthread_cond_broadcast(&g->cv);
    while (g->pong < p) {
        pthread_cond_wait(&g->cv, &g->mtx);
    }
    pthread_mutex_unlock(&g->mtx);
}

static void gate_release(gate_t* g) {
    pthread_mutex_lock(&g->mtx);
    g->release = 1;
    pthread_cond_broadcast(&g->cv);
    pthread_mutex_unlock(&g->mtx);
}

static void* worker(void* arg) {
    big_frame((int)(intptr_t)arg);
    return NULL;
}

int main(void) {
    /* Warm up the first thread so subsequent thread stacks are mapped contiguously */
    pthread_t warm;
    checked_create(&warm, worker, (void*)(intptr_t)0);
    checked_join(warm);

    /* Reserve a PROT_NONE placeholder directly below where tb and tc will be mapped */
    long page_sz = sysconf(_SC_PAGESIZE);
    if (page_sz <= 0) {
        perror("sysconf(_SC_PAGESIZE)");
        return 1;
    }
    const size_t page = (size_t)page_sz;
    const size_t stack_alloc = 8 * 1024 * 1024 + page;
    char* hole = mmap(NULL, stack_alloc, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (hole == MAP_FAILED) {
        perror("mmap");
        return 1;
    }

    /* Start tb0, tb, and tc in order so tc's stack sits directly above tb's stack;
       without MADV_GUARD_INSTALL tracking, valgrind registers tc starting at tb's bottom page B0. */
    gate_t g_b0, g_b, g_c;
    gate_init(&g_b0);
    gate_init(&g_b);
    gate_init(&g_c);

    pthread_t tb0, tb, tc;
    checked_create(&tb0, gated_thread, &g_b0);
    gate_wait_ready(&g_b0);
    checked_create(&tb, gated_thread, &g_b);
    gate_wait_ready(&g_b);
    checked_create(&tc, gated_thread, &g_c);
    gate_wait_ready(&g_c);

    /* End tb0 and tb, then overflow glibc's 40 MB thread stack cache so tb is munmap'd while tc stays alive */
    gate_release(&g_b0);
    gate_release(&g_b);
    checked_join(tb0);
    checked_join(tb);

    pthread_t flush[8];
    for (int i = 0; i < 8; ++i) {
        checked_create(&flush[i], worker, (void*)(intptr_t)i);
    }
    for (int i = 0; i < 8; ++i) {
        checked_join(flush[i]);
    }

    /* Unmap the placeholder starting at +2 pages so the next stack maps with its top page on B0
       (tc's stale registered stack start). */
    if (munmap(hole + 2 * page, stack_alloc - 2 * page) != 0) {
        perror("munmap");
        return 1;
    }

    /* Allocate, cache, and reuse the stack whose top page overlaps tc's stale start B0;
       ping tc before spawning each worker so valgrind's cached current_stack is tc. */
    for (int r = 0; r < 6; ++r) {
        pthread_t ws[8];
        for (int i = 0; i < 8; ++i) {
            gate_ping(&g_c);
            checked_create(&ws[i], worker, (void*)(intptr_t)(r * 8 + i));
        }
        for (int i = 0; i < 8; ++i) {
            checked_join(ws[i]);
        }
    }
    for (int i = 0; i < 16; ++i) {
        pthread_t w;
        gate_ping(&g_c);
        checked_create(&w, worker, (void*)(intptr_t)(100 + i));
        checked_join(w);
    }

    gate_release(&g_c);
    checked_join(tc);
    if (munmap(hole, 2 * page) != 0) {
        perror("munmap");
        return 1;
    }

    gate_destroy(&g_b0);
    gate_destroy(&g_b);
    gate_destroy(&g_c);
    return 0;
}
