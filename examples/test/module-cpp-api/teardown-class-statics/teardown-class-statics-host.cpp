/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    teardown-class-statics-host.cpp

    Host executable for qore#8518: registers an atexit() handler BEFORE dlopen()ing the probe library
    (which links libqore), so that at exit() libqore's __cxa_atexit static destructors run FIRST and
    the atexit() handler runs AFTER them.

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

typedef int (*probe_fn_t)();

static probe_fn_t g_check_at_exit = nullptr;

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
    printf("teardown-class-statics: all checks passed\n");
    fflush(stdout);
}

int main(int argc, char** argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <path-to-probe-shared-lib>\n", argv[0]);
        return 2;
    }

    // Register BEFORE dlopen() so LIFO exit ordering runs libqore's static destructors BEFORE run_atexit_probe().
    if (atexit(run_atexit_probe) != 0) {
        fprintf(stderr, "teardown-class-statics-host: atexit() failed\n");
        return 2;
    }

    void* handle = dlopen(argv[1], RTLD_NOW | RTLD_GLOBAL);
    if (!handle) {
        fprintf(stderr, "teardown-class-statics-host: dlopen(%s) failed: %s\n", argv[1], dlerror());
        _exit(2);
    }

    probe_fn_t probe_init = reinterpret_cast<probe_fn_t>(dlsym(handle, "teardown_class_statics_init"));
    g_check_at_exit = reinterpret_cast<probe_fn_t>(dlsym(handle, "teardown_class_statics_check"));
    if (!probe_init || !g_check_at_exit) {
        fprintf(stderr, "teardown-class-statics-host: dlsym failed: %s\n", dlerror());
        _exit(2);
    }

    int rc = probe_init();
    if (rc != 0) {
        fprintf(stderr, "teardown-class-statics-host: init failed with rc=%d\n", rc);
        _exit(rc);
    }

    // Normal return triggers exit(0): libqore's __cxa_atexit destructors run first, then run_atexit_probe().
    return 0;
}
