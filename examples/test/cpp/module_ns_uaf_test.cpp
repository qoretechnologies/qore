// Deterministic native test for qore#8706 A1:
// Proves that after ns_pgm_module_lifetime is cached on a user-module class,
// QoreClass::findStaticMethod() from another thread takes runtime_ns_lock
// (so ~qore_root_ns_private() during qore_cleanup() sees the reader at hook
// point 9 and waits for it) instead of taking the unsound lock-free
// module-lifetime shortcut that leads to a use-after-free in lockRootOf(n).
// Also checks that an unknown native thread (!is_valid_qore_thread()) does
// not bypass the unknown-thread check.

#include <qore/Qore.h>

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>

extern "C" void qore_dbg_set_class_ns_hook(void (*hook)(const QoreClass*, int));
extern "C" void qore_dbg_set_root_ns_hook(void (*hook)(const QoreProgram*, int));

namespace {
std::mutex g_mtx;
std::condition_variable g_cv;
const QoreClass* g_target_cls = nullptr;
const QoreProgram* g_target_pgm = nullptr;
bool g_reader_at_point8 = false;
bool g_release_reader = false;
bool g_reader_done = false;
std::atomic<bool> g_saw_root_point9{false};
std::atomic<bool> g_saw_root_point8_while_held{false};
std::atomic<bool> g_armed{false};

void class_ns_hook(const QoreClass* cls, int point) {
    if (!g_armed.load(std::memory_order_acquire) || cls != g_target_cls || point != 8) {
        return;
    }
    std::unique_lock<std::mutex> lk(g_mtx);
    g_reader_at_point8 = true;
    g_cv.notify_all();
    g_cv.wait(lk, [] { return g_release_reader; });
}

void root_ns_hook(const QoreProgram* pgm, int point) {
    if (!g_armed.load(std::memory_order_acquire) || pgm != g_target_pgm) {
        return;
    }
    if (point == 9) {
        g_saw_root_point9.store(true, std::memory_order_release);
    } else if (point == 6) {
        if (g_saw_root_point9.load(std::memory_order_acquire)) {
            // A1 path: reader holds runtime_ns_lock; release it and wait for it to finish
            // findStaticMethod(), deref obj, and deregister before wrlock() and teardown continue.
            std::unique_lock<std::mutex> lk(g_mtx);
            g_release_reader = true;
            g_cv.notify_all();
            g_cv.wait(lk, [] { return g_reader_done; });
        }
    } else if (point == 8) {
        std::lock_guard<std::mutex> lk(g_mtx);
        if (g_reader_at_point8 && !g_release_reader) {
            // Base bug: ~qore_root_ns_private() acquired wrlock() while reader is paused
            // at point 8 holding n without runtime_ns_lock!
            g_saw_root_point8_while_held.store(true, std::memory_order_release);
        }
    }
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <DeclOwnerMod-dir>\n", argv[0]);
        return 2;
    }
    const char* mod_dir = argv[1];

    qore_init(QL_MIT, "UTF-8", false, QLO_DISABLE_SIGNAL_HANDLING);

    ExceptionSink xsink;
    QoreProgram* host = new QoreProgram(PO_NEW_STYLE);
    std::string code =
        "%modern\n"
        "%prepend-module-path \"";
    code += mod_dir;
    code +=
        "\"\n"
        "%requires DeclOwnerMod\n"
        "DeclOwnerMod::DeclOwnerModClass sub make_and_prime() {\n"
        "    DeclOwnerMod::DeclOwnerModClass o();\n"
        "    int x = o.m() + call_static_method(\"DeclOwnerMod::DeclOwnerModClass\", \"sm\", 1, 2);\n"
        "    if (x != 4) { throw \"ERR\", \"bad prime\"; }\n"
        "    return o;\n"
        "}\n";
    host->parse(code.c_str(), "module-ns-uaf-host", &xsink);
    if (xsink) {
        xsink.handleExceptions();
        return 2;
    }

    QoreValue rv = host->callFunction("make_and_prime", nullptr, &xsink);
    if (xsink || rv.getType() != NT_OBJECT) {
        xsink.handleExceptions();
        return 2;
    }
    QoreObject* obj = rv.get<QoreObject>();
    const QoreClass* cls = obj->getClass();
    const QoreProgram* mod_pgm = cls->getProgram();
    if (!cls || !mod_pgm) {
        fprintf(stderr, "FAIL: missing cls or mod_pgm\n");
        return 2;
    }

    // Sub-test 1: unknown native thread (!is_valid_qore_thread()) calling findStaticMethod()
    // must not dereference a Program-owned namespace or crash.
    const QoreMethod* unknown_m = nullptr;
    {
        std::thread raw_thr([cls, &unknown_m]() {
            unknown_m = cls->findStaticMethod("sm");
        });
        raw_thr.join();
    }
    printf("unknown_native_thread findStaticMethod=%s\n", unknown_m ? "found" : "null");

    // Done with host Program; keep obj (and thus cls) alive for the foreign reader.
    host->waitForTerminationAndDeref(&xsink);
    if (xsink) {
        xsink.handleExceptions();
        return 2;
    }

    // Sub-test 2: registered foreign thread enters findStaticMethod() and pauses at point 8
    // while main thread runs qore_cleanup() (which destroys DeclOwnerMod's RootNS in Phase 2).
    g_target_cls = cls;
    g_target_pgm = mod_pgm;
    qore_dbg_set_class_ns_hook(class_ns_hook);
    qore_dbg_set_root_ns_hook(root_ns_hook);
    g_armed.store(true, std::memory_order_release);

    const QoreMethod* foreign_m = nullptr;
    std::thread reader([cls, obj, &foreign_m]() {
        if (q_register_foreign_thread() != QFT_OK) {
            fprintf(stderr, "FAIL: q_register_foreign_thread\n");
            return;
        }
        foreign_m = cls->findStaticMethod("sm");
        ExceptionSink rxsink;
        obj->deref(&rxsink);
        rxsink.clear();
        q_deregister_foreign_thread();
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_reader_done = true;
            g_cv.notify_all();
        }
    });

    {
        std::unique_lock<std::mutex> lk(g_mtx);
        g_cv.wait(lk, [] { return g_reader_at_point8; });
    }

    // Run qore_cleanup(): triggers QMM.delUser() Phase 2 -> ~QoreUserModule() -> delete RootNS.
    qore_cleanup();

    // If base bug happened (saw_root_point9 == false), release reader now so it executes
    // lockRootOf(n) on the freed namespace (triggering valgrind Invalid read).
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        if (!g_release_reader) {
            g_release_reader = true;
            g_cv.notify_all();
        }
    }

    reader.join();
    g_armed.store(false, std::memory_order_release);
    qore_dbg_set_class_ns_hook(nullptr);
    qore_dbg_set_root_ns_hook(nullptr);

    bool p9 = g_saw_root_point9.load(std::memory_order_acquire);
    bool p8_held = g_saw_root_point8_while_held.load(std::memory_order_acquire);
    printf("saw_root_point9=%d saw_root_point8_while_held=%d foreign_m=%s\n",
           p9 ? 1 : 0, p8_held ? 1 : 0, foreign_m ? "found" : "null");
    if (!p9 || p8_held) {
        fprintf(stderr, "FAIL: reader was NOT protected by runtime_ns_lock during qore_cleanup()\n");
        return 1;
    }
    printf("PASS: reader held runtime_ns_lock through qore_cleanup() teardown\n");
    return 0;
}
