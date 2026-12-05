/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    teardown-class-statics-host.cpp

    Host executable for qore#8518: registers an atexit() handler BEFORE dlopen()ing the probe library
    (which links libqore), so that at exit() libqore's __cxa_atexit static destructors run FIRST and
    the atexit() handler runs AFTER them.

    Supports two modes:
      default (no flag): init -> check -> qore_cleanup() -> exit() -> atexit C++ checks (Valgrind leak-clean)
      --live:            init -> check (no qore_cleanup()) -> exit() -> atexit live-runtime checks -> _exit(0)

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef int (*probe_init_fn_t)(int live_mode);
typedef int (*probe_check_fn_t)();

static probe_check_fn_t g_check_at_exit = nullptr;
static int g_live_mode = 0;

static void run_atexit_probe() {
    if (!g_check_at_exit) {
        fprintf(stderr, "teardown-class-statics-host: probe_check_at_exit symbol not loaded\n");
        _exit(2);
    }
    int rc = g_check_at_exit();
    if (rc != 0) {
        fprintf(stderr, "teardown-class-statics-host: atexit check failed with rc=%d\n", rc);
        fflush(stderr);
        _exit(rc);
    }
    printf("teardown-class-statics: all checks passed (%s)\n", g_live_mode ? "live" : "after-cleanup");
    fflush(stdout);
    if (g_live_mode) {
        // qore_cleanup() was intentionally skipped so the runtime remained live after libqore's static
        // destructors; end without further exit handlers.
        _exit(0);
    }
}

int main(int argc, char** argv) {
    const char* probe_path = nullptr;
    if (argc == 2) {
        probe_path = argv[1];
    } else if (argc == 3 && strcmp(argv[1], "--live") == 0) {
        g_live_mode = 1;
        probe_path = argv[2];
    } else {
        fprintf(stderr, "usage: %s [--live] <path-to-probe-shared-lib>\n", argv[0]);
        return 2;
    }

    // Register BEFORE dlopen() so LIFO exit ordering runs libqore's static destructors BEFORE run_atexit_probe().
    if (atexit(run_atexit_probe) != 0) {
        fprintf(stderr, "teardown-class-statics-host: atexit() failed\n");
        return 2;
    }

    void* handle = dlopen(probe_path, RTLD_NOW | RTLD_GLOBAL);
    if (!handle) {
        fprintf(stderr, "teardown-class-statics-host: dlopen(%s) failed: %s\n", probe_path, dlerror());
        _exit(2);
    }

    probe_init_fn_t probe_init = reinterpret_cast<probe_init_fn_t>(dlsym(handle, "teardown_class_statics_init"));
    g_check_at_exit = reinterpret_cast<probe_check_fn_t>(dlsym(handle, "teardown_class_statics_check"));
    if (!probe_init || !g_check_at_exit) {
        fprintf(stderr, "teardown-class-statics-host: dlsym failed: %s\n", dlerror());
        _exit(2);
    }

    int rc = probe_init(g_live_mode);
    if (rc != 0) {
        fprintf(stderr, "teardown-class-statics-host: init failed with rc=%d\n", rc);
        _exit(rc);
    }

    // Normal return triggers exit(0): libqore's __cxa_atexit destructors run first, then run_atexit_probe().
    return 0;
}
