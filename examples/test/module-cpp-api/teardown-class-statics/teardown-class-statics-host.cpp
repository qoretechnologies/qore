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
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

typedef int (*probe_fn_t)();

static constexpr unsigned kDefaultTimeoutSecs = 30;
static constexpr unsigned kMaxTimeoutSecs = 600;
static constexpr int kTimeoutExitCode = 124;

static probe_fn_t g_check_at_exit = nullptr;

static void on_alarm(int) {
    static const char msg[] = "teardown-class-statics-host: timed out during teardown probe\n";
    ssize_t ignored = write(STDERR_FILENO, msg, sizeof(msg) - 1);
    (void)ignored;
    _exit(kTimeoutExitCode);
}

static void run_atexit_probe() {
    if (!g_check_at_exit) {
        fprintf(stderr, "teardown-class-statics-host: probe_check_at_exit symbol not loaded\n");
        _exit(2);
    }
    int rc = g_check_at_exit();
    alarm(0);
    if (rc != 0) {
        fprintf(stderr, "teardown-class-statics-host: atexit check failed with rc=%d\n", rc);
        fflush(stderr);
        _exit(rc);
    }
    printf("teardown-class-statics: all checks passed\n");
    fflush(stdout);
}

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        fprintf(stderr, "usage: %s <path-to-probe-shared-lib> [timeout-secs]\n", argv[0]);
        return 2;
    }

    unsigned timeout_secs = kDefaultTimeoutSecs;
    if (argc == 3) {
        errno = 0;
        char* end = nullptr;
        long val = strtol(argv[2], &end, 10);
        if (errno != 0 || end == argv[2] || *end != '\0' || val < 1 || val > static_cast<long>(kMaxTimeoutSecs)) {
            fprintf(stderr, "teardown-class-statics-host: invalid timeout '%s' (expected 1-%u)\n",
                argv[2], kMaxTimeoutSecs);
            return 2;
        }
        timeout_secs = static_cast<unsigned>(val);
    }

    // Bound execution with SIGALRM so a deadlock during teardown (e.g. destroyed mutex) fails promptly.
    struct sigaction sa{};
    sa.sa_handler = on_alarm;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(SIGALRM, &sa, nullptr) != 0) {
        fprintf(stderr, "teardown-class-statics-host: sigaction(SIGALRM) failed\n");
        return 2;
    }
    alarm(timeout_secs);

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
