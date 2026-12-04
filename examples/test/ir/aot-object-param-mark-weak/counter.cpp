// Copyright 2026 Qore Technologies, s.r.o.
//
// A preloaded library of AOTObjectParamMarkWeak.qtest (qore#8337): it counts the calls that an executable made by
// qcc makes through its procedure linkage table to the two functions that mark the object of an object parameter on
// a fast entry, and writes the counts to the file named by QORE_TEST_COUNTER_OUT when the process ends.  Built with
// WITH_MARK it also defines qore_rt_object_param_mark(), which calls the library's; built without it, it leaves the
// symbol to the library, which may not have it.

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <atomic>

static std::atomic<unsigned long> marks{0};
static std::atomic<unsigned long> replaces{0};

namespace {
struct Report {
    ~Report() {
        const char* path = getenv("QORE_TEST_COUNTER_OUT");
        if (!path) {
            return;
        }
        FILE* fp = fopen(path, "w");
        if (!fp) {
            return;
        }
        fprintf(fp, "marks=%lu replaces=%lu\n", marks.load(), replaces.load());
        fclose(fp);
    }
};
static Report report;
}

extern "C" {

#ifdef WITH_MARK
void qore_rt_object_param_mark(uint64_t value) {
    typedef void (*fn_t)(uint64_t);
    static fn_t next = reinterpret_cast<fn_t>(dlsym(RTLD_NEXT, "qore_rt_object_param_mark"));
    ++marks;
    if (next) {
        next(value);
    }
}
#endif

void qore_rt_object_slot_replace(uint64_t old_value, uint64_t value, void* xsink) {
    typedef void (*fn_t)(uint64_t, uint64_t, void*);
    static fn_t next = reinterpret_cast<fn_t>(dlsym(RTLD_NEXT, "qore_rt_object_slot_replace"));
    ++replaces;
    if (next) {
        next(old_value, value, xsink);
    }
}

}
