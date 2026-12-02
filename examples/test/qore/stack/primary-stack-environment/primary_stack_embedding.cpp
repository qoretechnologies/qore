/* Copyright (c) 2026 Qore Technologies, s.r.o.
 * SPDX-License-Identifier: MIT
 */
// The fixture of primary-stack-embedding.qtest: initializes the library in a program in the ways that an embedding
// can, then runs unbounded recursion in the thread that initialized it (qore#8031).
//
// usage: primary-stack-embedding <ast|ir|jit|tiered> <case> [<KB>...]
//   deep <depth>               initializes the library <depth> KB of native frames below main()
//   exhausted <depth> <limit>  as deep, after lowering the stack size limit to <limit> KB: the stack can then not grow
//                              (the frames below the position are mapped beforehand, for the library's own use)
//   mapping-below <offset>     maps a page <offset> KB below the top of the stack first (Linux)
//   thread-storage <size> <hole>
//                              initializes the library in a thread whose stack is <size> KB of storage that the
//                              program provides, with <hole> KB that are not mapped right below it
//   saturate                   checks that q_thread_stack_remaining() gives 0 for a position past the stack limit
// prints "PAGE: <bytes>" (the page size), "DESCENT: <bytes>" (how far the native frames went down, for the cases that
// descend), "REMAINING: <bytes>" (q_thread_stack_remaining() when the library has
// initialized), "RESULT: <error> <depth>" (the error that stopped the recursion and the depth that it reached) or
// "PARSE: <error>", then "STATUS: done"
#include <qore/Qore.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/auxv.h>
#endif

namespace {
qore_exec_mode_t mode = QEM_AST;

const char* recursion_code = "%modern\n"
    "our int depth = 0;\n"
    "int sub r(int n) {\n"
    "    depth = n;\n"
    "    if (n == 10000000) {\n"
    "        throw \"RECURSION-DEPTH-ERROR\";\n"
    "    }\n"
    "    return r(n + 1) + 1;\n"
    "}\n"
    "string sub run() {\n"
    "    try {\n"
    "        r(1);\n"
    "    } catch (hash<ExceptionInfo> ex) {\n"
    "        return sprintf(\"%s %d\", ex.err, depth);\n"
    "    }\n"
    "    return sprintf(\"none %d\", depth);\n"
    "}\n";

//! the size of the frame of descend()
constexpr size_t FRAME_SIZE = 16 * 1024;

std::string describe(ExceptionSink& xsink) {
    QoreValue err = xsink.getExceptionErr();
    return err.getType() == NT_STRING ? err.get<const QoreStringNode>()->c_str() : "?";
}

//! parses the recursion in a new program and runs it, and prints the result
void run_recursion() {
    ExceptionSink xsink;
    QoreProgramHelper pgm(PO_MODERN | PO_NO_CHILD_PO_RESTRICTIONS, xsink);
    if (xsink) {
        std::printf("PARSE: %s\n", describe(xsink).c_str());
        xsink.clear();
        return;
    }
    pgm->setExecMode(mode, true);
    {
        ProgramRuntimeExternalParseContextHelper parse_context(*pgm);
        if (!parse_context) {
            std::printf("PARSE: cannot enter the parse context\n");
            return;
        }
        pgm->parse(recursion_code, "primary-stack-embedding", &xsink);
    }
    if (xsink) {
        std::printf("PARSE: %s\n", describe(xsink).c_str());
        xsink.clear();
        return;
    }
    ValueHolder rv(pgm->callFunction("run", nullptr, &xsink), &xsink);
    if (xsink) {
        std::printf("RESULT: %s 0\n", describe(xsink).c_str());
        xsink.clear();
        return;
    }
    std::printf("RESULT: %s\n", rv->getType() == NT_STRING ? rv->get<const QoreStringNode>()->c_str() : "?");
}

//! initializes the library in the calling thread, runs the recursion there and cleans the library up
void init_and_run() {
    qore_init(QL_MIT, "UTF-8", true, QLO_DISABLE_SIGNAL_HANDLING);
    std::printf("REMAINING: %zu\n", q_thread_stack_remaining());
    std::fflush(stdout);
    run_recursion();
    qore_cleanup();
}

//! descends n frames of FRAME_SIZE bytes, each of them written, then prints "DESCENT: <bytes>" (how far below the
//! first frame the last one is) and calls cb, if any
/** The buffer is passed to an empty asm statement after the recursive call, so that the whole frame exists and lives
    across the call: otherwise a compiler can keep only the elements that are written (clang on macOS gives each frame
    128 bytes), and the frames do not take the stack that the cases need
*/
__attribute__((noinline)) int descend(size_t n, void (*cb)(), size_t first = 0) {
    volatile char buf[FRAME_SIZE];
    size_t frame = reinterpret_cast<size_t>(__builtin_frame_address(0));
    if (!first) {
        first = frame;
    }
    // from the top of the frame down, as the stack grows
    for (size_t i = sizeof buf; i > 0; i -= 4096) {
        buf[i - 1] = static_cast<char>(n);
    }
    int rv;
    if (n) {
        rv = descend(n - 1, cb, first);
    } else {
        std::printf("DESCENT: %zu\n", first - frame);
        std::fflush(stdout);
        if (cb) {
            cb();
        }
        rv = 0;
    }
    __asm__ __volatile__("" : : "r"(buf) : "memory");
    return rv + buf[0];
}

size_t limit_kb = 0;

void lower_limit_and_run() {
    rlimit rl;
    if (getrlimit(RLIMIT_STACK, &rl)) {
        std::printf("ERROR: getrlimit(): %s\n", std::strerror(errno));
        return;
    }
    rl.rlim_cur = static_cast<rlim_t>(limit_kb) * 1024;
    if (setrlimit(RLIMIT_STACK, &rl)) {
        std::printf("ERROR: setrlimit(): %s\n", std::strerror(errno));
        return;
    }
    init_and_run();
}

void* thread_main(void*) {
    init_and_run();
    return nullptr;
}

size_t saturated = 1;

void check_saturated() {
    saturated = q_thread_stack_remaining();
}

#ifdef __linux__
//! returns the top of the main thread's stack: the end of the page of the program's file name (AT_EXECFN)
size_t stack_top() {
    const char* execfn = reinterpret_cast<const char*>(getauxval(AT_EXECFN));
    if (!execfn) {
        return 0;
    }
    size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    size_t end = reinterpret_cast<size_t>(execfn) + std::strlen(execfn) + 1 + sizeof(void*);
    return (end + page - 1) & ~(page - 1);
}
#endif
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fputs("usage: primary-stack-embedding <ast|ir|jit|tiered> <case> [<KB>...]\n", stderr);
        return 2;
    }
    if (!std::strcmp(argv[1], "ir")) {
        mode = QEM_IR;
    } else if (!std::strcmp(argv[1], "jit")) {
        mode = QEM_JIT;
    } else if (!std::strcmp(argv[1], "tiered")) {
        mode = QEM_TIERED;
    }
    std::string test_case = argv[2];
    // the native page size, which sets the kernel's default stack guard gap (256 pages)
    std::printf("PAGE: %ld\n", sysconf(_SC_PAGESIZE));
    auto kb_arg = [&](int i) -> size_t {
        return i < argc ? std::strtoul(argv[i], nullptr, 10) : 0;
    };
    if (test_case == "deep") {
        descend(kb_arg(3) * 1024 / FRAME_SIZE, init_and_run);
    } else if (test_case == "exhausted") {
        size_t frames = kb_arg(3) * 1024 / FRAME_SIZE;
        // maps 512 KB below the position where the library initializes, which the stack size limit set there would
        // not let the stack grow into: the library's initialization and its stack checks run there
        descend(frames + 512 * 1024 / FRAME_SIZE, nullptr);
        limit_kb = kb_arg(4);
        descend(frames, lower_limit_and_run);
    } else if (test_case == "mapping-below") {
#ifdef __linux__
        size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
        size_t top = stack_top();
        size_t addr = (top - kb_arg(3) * 1024) & ~(page - 1);
        void* p = top ? mmap(reinterpret_cast<void*>(addr), page, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS
            | MAP_FIXED_NOREPLACE, -1, 0) : MAP_FAILED;
        if (p == MAP_FAILED || reinterpret_cast<size_t>(p) != addr) {
            std::printf("SKIP: a page cannot be mapped at %zx below the stack top %zx\n", addr, top);
            return 0;
        }
        init_and_run();
        munmap(p, page);
#else
        std::printf("SKIP: Linux only\n");
        return 0;
#endif
    } else if (test_case == "thread-storage") {
        size_t size = kb_arg(3) * 1024;
        size_t hole = kb_arg(4) * 1024;
        void* region = mmap(nullptr, hole + size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (region == MAP_FAILED) {
            std::printf("ERROR: mmap(): %s\n", std::strerror(errno));
            return 1;
        }
        char* storage = static_cast<char*>(region) + hole;
        if (hole && munmap(region, hole)) {
            std::printf("ERROR: munmap(): %s\n", std::strerror(errno));
            return 1;
        }
        pthread_attr_t attr;
        pthread_t thread;
        int rc = pthread_attr_init(&attr);
        if (!rc) {
            rc = pthread_attr_setstack(&attr, storage, size);
            if (!rc) {
                rc = pthread_create(&thread, &attr, thread_main, nullptr);
            }
            pthread_attr_destroy(&attr);
        }
        if (!rc) {
            rc = pthread_join(thread, nullptr);
        }
        if (rc) {
            std::printf("ERROR: the thread could not be run: %s\n", std::strerror(rc));
            return 1;
        }
        munmap(storage, size);
    } else if (test_case == "saturate") {
        qore_init(QL_MIT, "UTF-8", true, QLO_DISABLE_SIGNAL_HANDLING);
        size_t remaining = q_thread_stack_remaining();
        std::printf("REMAINING: %zu\n", remaining);
        // past the limit by up to two frames (32 KB): within the stack guard, which is real stack
        descend(remaining / FRAME_SIZE + 1, check_saturated);
        std::printf("SATURATED: %zu\n", saturated);
        qore_cleanup();
    } else {
        std::fprintf(stderr, "unknown case '%s'\n", test_case.c_str());
        return 2;
    }
    std::printf("STATUS: done\n");
    return 0;
}
