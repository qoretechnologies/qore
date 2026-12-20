/* Copyright (C) 2026 Qore Technologies, s.r.o.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
// qore#8902: QoreProgram::deref() without an exception sink releases the last reference of a Program without clearing
// it; the namespaces of such a Program (and the declarations in them, whose getProgram() and getProgramDepRef() read
// the Program through their namespace) refer to it, so the Program must stay allocated while they exist.  A Program
// that is cleared destroys its namespaces first and is then destroyed with its last dependency reference.
//
// A thread that enters a Program (a parse, a call) records it with a dependency reference until the thread ends or
// the Program is cleared (ThreadProgramData::saveProgram()): the Programs are therefore parsed in a thread that ends
// before they are released, so that only what the cases check can keep them allocated.
#include <qore/Qore.h>

#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <exception>
#include <future>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>

static unsigned checks = 0;

static void require(bool valid, const std::string& message) {
    ++checks;
    if (!valid) {
        throw std::runtime_error(message);
    }
}

//! releases a dependency reference to a Program when it goes out of scope
class ProgramDepRefHolder {
public:
    explicit ProgramDepRefHolder(QoreProgram* p) : pgm(p) {
    }

    ~ProgramDepRefHolder() {
        if (pgm) {
            pgm->depDeref();
        }
    }

    ProgramDepRefHolder(const ProgramDepRefHolder&) = delete;
    ProgramDepRefHolder& operator=(const ProgramDepRefHolder&) = delete;

    QoreProgram* operator*() const {
        return pgm;
    }

private:
    QoreProgram* pgm;
};

//! tells if a Program has been destroyed, with the debug builtin dbg_is_live_program() (debug builds only)
/** The check reads only the registry of all Program objects, never the Program itself, so it shows a Program that
    was freed while a declaration still refers to it without reading freed memory
*/
class LiveProgramMonitor {
public:
    explicit LiveProgramMonitor(ExceptionSink& xsink) : pgm(QoreParseOptions(PO_NEW_STYLE), xsink) {
        available = pgm->existsFunction("dbg_is_live_program");
    }

    //! returns true if the Program has not been destroyed, nothing if this is not a debug build
    std::optional<bool> isLive(qore_program_id_t id) {
        if (!available) {
            return std::nullopt;
        }
        ExceptionSink xsink;
        ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), &xsink);
        args->push(static_cast<int64>(id), &xsink);
        ValueHolder rv(pgm->callFunction("dbg_is_live_program", *args, &xsink), &xsink);
        if (xsink) {
            xsink.clear();
            throw std::runtime_error("dbg_is_live_program() raised an exception");
        }
        return rv->getAsBool();
    }

    bool isAvailable() const {
        return available;
    }

private:
    QoreProgramHelper pgm;
    bool available = false;
};

static LiveProgramMonitor* monitor = nullptr;

static void requireLive(qore_program_id_t id, bool expected, const std::string& message) {
    std::optional<bool> live = monitor->isLive(id);
    if (live) {
        require(*live == expected, message);
    }
}

//! parses code in a Program in the calling thread; returns false if the parse fails
static bool parseCode(QoreProgram* pgm, const char* code) {
    ExceptionSink xsink;
    pgm->parse(code, "program-deref-no-sink", &xsink);
    bool ok = !xsink;
    xsink.clear();
    return ok;
}

//! deletes a Program whose setup failed, and throws
[[noreturn]] static void failSetup(QoreProgram* pgm, const std::string& message) {
    ExceptionSink xsink;
    pgm->waitForTerminationAndDeref(&xsink);
    xsink.clear();
    throw std::runtime_error(message);
}

//! a thread of the library, which records the Programs that it enters until it ends; the function is called with
//! false if the thread could not be registered with the library, in which case it must not use it
class QoreThread {
public:
    template <typename F>
    explicit QoreThread(F f) : t([f]() {
        QoreForeignThreadHelper fth;
        f(static_cast<bool>(fth));
    }) {
    }

    ~QoreThread() {
        join();
    }

    void join() {
        if (t.joinable()) {
            t.join();
        }
    }

private:
    std::thread t;
};

//! creates a Program and parses the given code in it, if any, in a thread that has ended when this returns
static QoreProgram* newProgram(const char* code) {
    QoreProgram* pgm = new QoreProgram(QoreParseOptions(PO_NEW_STYLE));
    if (code) {
        bool ok = false;
        {
            QoreThread t([pgm, code, &ok](bool registered) {
                ok = registered && parseCode(pgm, code);
            });
        }
        if (!ok) {
            failSetup(pgm, std::string("cannot parse: ") + code);
        }
    }
    return pgm;
}

//! the Program left the registry with its last reference
static void requireUnregistered(qore_program_id_t id, const std::string& what) {
    // resolveProgramId() takes no reference
    require(!QoreProgram::resolveProgramId(id),
        what + ": the Program is still registered after its last reference was released");
}

//! returns true if the declaration has no Program to retain; a reference taken by mistake is released
static bool noProgramDepRef(const TypedHashDecl* hd) {
    ProgramDepRefHolder dep(hd->getProgramDepRef());
    return !*dep;
}

//! the declaration's Program is the given one, and the Program can be retained and read through it
static void requireDeclProgram(const TypedHashDecl* hd, QoreProgram* pgm, const std::string& what) {
    require(hd->getProgram() == pgm, what + ": getProgram() does not return the declaring Program");
    ProgramDepRefHolder dep(hd->getProgramDepRef());
    require(*dep == pgm, what + ": getProgramDepRef() does not return the declaring Program");
    // reads the Program object: an invalid read if it had been freed
    require((*dep)->getParseOptions().hasAny(QoreParseOptions(PO_NEW_STYLE)),
        what + ": the Program's parse options were lost");
}

//! releases the last reference of a never-cleared Program with deref() and checks it and its declaration
static void releaseUncleared(QoreProgram* pgm, const TypedHashDecl* hd, const QoreNamespace* ns,
        const std::string& what) {
    qore_program_id_t id = pgm->getProgramId();
    require(pgm->reference_count() == 1, what + ": the Program has more than one reference");
    pgm->deref();
    requireUnregistered(id, what);
    // checked first, without reading the Program: on failure the Program has been freed
    requireLive(id, true, what + ": the Program was freed while its namespaces refer to it");
    if (ns) {
        require(ns->getProgram() == pgm, what + ": the namespace no longer refers to its Program");
    }
    if (hd) {
        requireDeclProgram(hd, pgm, what);
    }
    // the dependency reference taken and released above does not release the Program either
    requireLive(id, true, what + ": releasing a dependency reference freed the Program");
}

static void hashdeclOnly() {
    QoreProgram* pgm = newProgram("hashdecl H { int a = 1; }");
    const QoreNamespace* ns = nullptr;
    const TypedHashDecl* hd = pgm->findHashDecl("H", ns);
    require(hd && ns && hd->getProgram() == pgm, "hashdecl-only: the hashdecl was not found in its Program");
    releaseUncleared(pgm, hd, ns, "hashdecl-only");
}

static void constantOnly() {
    QoreProgram* pgm = newProgram("const C = 1;");
    const QoreNamespace* ns = nullptr;
    require(pgm->findNamespaceConstant("C", ns) && ns && ns->getProgram() == pgm,
        "constant-only: the constant was not found in its Program");
    // the Program's copy of a builtin hashdecl belongs to it as well
    const QoreNamespace* sns = nullptr;
    const TypedHashDecl* hd = pgm->findHashDecl("Qore::StatInfo", sns);
    require(hd && hd->getProgram() == pgm, "constant-only: the Program has no copy of Qore::StatInfo");
    releaseUncleared(pgm, hd, ns, "constant-only");
}

static void namespaceOnly() {
    QoreProgram* pgm = newProgram("namespace N {}");
    const QoreNamespace* ns = pgm->getRootNS()->findLocalNamespace("N");
    require(ns && ns->getProgram() == pgm, "namespace-only: the namespace was not found in its Program");
    releaseUncleared(pgm, nullptr, ns, "namespace-only");
}

static void classAndHashdecl() {
    // the class holds a dependency reference of its own; the namespaces keep the Program allocated as well
    QoreProgram* pgm = newProgram("class K { int f() { return 1; } } hashdecl H { int a = 1; }");
    const QoreNamespace* ns = nullptr;
    const TypedHashDecl* hd = pgm->findHashDecl("H", ns);
    require(hd && ns, "class and hashdecl: the hashdecl was not found in its Program");
    releaseUncleared(pgm, hd, ns, "class and hashdecl");
}

static void emptyProgram() {
    // nothing parsed: the Program's namespaces are copies of the system namespace, with its builtin declarations
    QoreProgram* pgm = newProgram(nullptr);
    const QoreNamespace* ns = nullptr;
    const TypedHashDecl* hd = pgm->findHashDecl("Qore::StatInfo", ns);
    require(hd && ns && hd->getProgram() == pgm, "empty Program: the Program has no copy of Qore::StatInfo");
    releaseUncleared(pgm, hd, ns, "empty Program");
}

static void depRefAcrossRelease() {
    // a dependency reference taken through the declaration before the release, and released after it
    QoreProgram* pgm = newProgram("hashdecl H { int a = 1; }");
    qore_program_id_t id = pgm->getProgramId();
    const QoreNamespace* ns = nullptr;
    const TypedHashDecl* hd = pgm->findHashDecl("H", ns);
    require(hd, "dependency reference across the release: the hashdecl was not found");
    {
        ProgramDepRefHolder dep(hd->getProgramDepRef());
        require(*dep == pgm, "dependency reference across the release: wrong Program");
        pgm->deref();
        requireUnregistered(id, "dependency reference across the release");
    }
    // the namespaces still refer to it after the caller's dependency reference is released
    requireLive(id, true, "dependency reference across the release: the Program was freed with the caller's "
        "dependency reference while its namespaces refer to it");
    requireDeclProgram(hd, pgm, "dependency reference across the release");
}

static void threadEndsAfterRelease() {
    // the thread that parsed the Program still records it when its last reference is released, and ends afterwards:
    // the release of the thread's dependency reference does not free the Program while its namespaces refer to it
    QoreProgram* pgm = new QoreProgram(QoreParseOptions(PO_NEW_STYLE));
    qore_program_id_t id = pgm->getProgramId();
    std::promise<bool> parsed;
    std::future<bool> parsed_f = parsed.get_future();
    std::promise<void> released;
    std::shared_future<void> released_f = released.get_future().share();
    std::unique_ptr<QoreThread> t(new QoreThread([pgm, &parsed, released_f](bool registered) {
        parsed.set_value(registered && parseCode(pgm, "hashdecl H { int a = 1; }"));
        // the thread keeps its record of the Program until it ends
        released_f.wait();
    }));
    if (!parsed_f.get()) {
        released.set_value();
        t.reset();
        failSetup(pgm, "thread ends after the release: cannot parse");
    }
    const QoreNamespace* ns = nullptr;
    const TypedHashDecl* hd = pgm->findHashDecl("H", ns);
    if (!hd) {
        released.set_value();
        t.reset();
        failSetup(pgm, "thread ends after the release: the hashdecl was not found");
    }
    pgm->deref();
    // the thread's record still holds the Program; then the thread ends (before any check, which can throw)
    released.set_value();
    t.reset();
    requireUnregistered(id, "thread ends after the release");
    requireLive(id, true, "thread ends after the release: the end of the thread that recorded the Program freed it "
        "while its namespaces refer to it");
    require(ns->getProgram() == pgm, "thread ends after the release: the namespace no longer refers to its Program");
    requireDeclProgram(hd, pgm, "thread ends after the release");
}

static void enumOnly() {
    // QoreEnumDecl::getProgram() reads the Program through the enum's namespace, as TypedHashDecl::getProgram() does
    QoreProgram* pgm = newProgram("enum E : int { A = 1, B = 2 }");
    qore_program_id_t id = pgm->getProgramId();
    const QoreNamespace* ns = nullptr;
    const QoreEnumDecl* ed = pgm->findEnum("E", ns);
    require(ed && ns && ed->getProgram() == pgm, "enum-only: the enum was not found in its Program");
    releaseUncleared(pgm, nullptr, ns, "enum-only");
    require(ed->getProgram() == pgm, "enum-only: getProgram() does not return the declaring Program");
    // reads the Program object: an invalid read if it had been freed
    require(ed->getProgram()->getParseOptions().hasAny(QoreParseOptions(PO_NEW_STYLE)),
        "enum-only: the Program's parse options were lost");
    require(ed->findMember("B") && ed->findMember("B")->getValue().getAsBigInt() == 2,
        "enum-only: the enum lost a member");
    requireLive(id, true, "enum-only: the Program was freed");
}

//! creates a child Program without a Program object (debug builds only), or returns nullptr
static QoreProgram* newChildProgram(QoreProgram* parent) {
    typedef QoreProgram* (*new_child_t)(QoreProgram*, int64);
    new_child_t new_child = reinterpret_cast<new_child_t>(dlsym(RTLD_DEFAULT, "qore_dbg_new_child_program"));
    return new_child ? new_child(parent, PO_NEW_STYLE) : nullptr;
}

static bool child_skipped = false;

static void childProgram() {
    // a child Program, created with a parent (whose namespaces it copies) and released without being cleared
    QoreProgram* parent = newProgram("public hashdecl P { int p = 1; }");
    qore_program_id_t parent_id = parent->getProgramId();
    QoreProgram* child = newChildProgram(parent);
    if (!child) {
        // not a debug build: the hook that creates a child Program without a Program object is not exported
        child_skipped = true;
        ExceptionSink xsink;
        parent->waitForTerminationAndDeref(&xsink);
        require(!xsink, "child Program: the deletion of the parent raised an exception");
        return;
    }
    bool ok = false;
    {
        QoreThread t([child, &ok](bool registered) {
            ok = registered && parseCode(child, "hashdecl H { int a = 1; }");
        });
    }
    if (!ok) {
        ExceptionSink xsink;
        parent->waitForTerminationAndDeref(&xsink);
        xsink.clear();
        failSetup(child, "child Program: cannot parse");
    }
    const QoreNamespace* ns = nullptr;
    const TypedHashDecl* hd = child->findHashDecl("H", ns);
    // the child's copy of the parent's hashdecl belongs to the child
    const QoreNamespace* pns = nullptr;
    const TypedHashDecl* inherited = child->findHashDecl("P", pns);
    require(hd && ns && inherited && inherited->getProgram() == child,
        "child Program: the hashdecls were not found in the child");
    releaseUncleared(child, hd, ns, "child Program");
    requireDeclProgram(inherited, child, "child Program: inherited hashdecl");
    // the parent is deleted (cleared) while its child, which is never cleared, still exists
    ExceptionSink xsink;
    parent->waitForTerminationAndDeref(&xsink);
    require(!xsink, "child Program: the deletion of the parent raised an exception");
    requireUnregistered(parent_id, "child Program: parent");
    requireDeclProgram(hd, child, "child Program after the deletion of its parent");
}

//! the Program that holds itself until qore_cleanup() clears it (see heldAtCleanup()); not read after qore_cleanup()
static QoreProgram* held_pgm = nullptr;
//! the ID of held_pgm
static qore_program_id_t held_id = 0;
//! set when the cleanup callback runs for held_pgm, as it is cleared
static bool held_cleaned = false;

static void heldCleanupCallback(QoreProgram* pgm) {
    if (pgm == held_pgm) {
        held_cleaned = true;
    }
}

static void heldAtCleanup() {
    // a Program that holds the only reference to itself (a Program object in its own global variable) is cleared by
    // qore_cleanup() (clearRemainingPrograms()), and the release of its last reference then destroys it: both are
    // checked in main() after qore_cleanup(); the destruction runs ~qore_program_private(), which asserts in a debug
    // build that the namespaces are gone
    QoreProgram* pgm = newProgram("our auto self_pgm; hashdecl H { int a = 1; } sub set(auto v) { self_pgm = v; }");
    ExceptionSink xsink;
    {
        // the object takes the reference
        pgm->ref();
        ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), &xsink);
        args->push(new QoreObject(QC_PROGRAM, pgm, pgm), &xsink);
        ValueHolder rv(pgm->callFunction("set", *args, &xsink), &xsink);
    }
    if (xsink) {
        xsink.clear();
        // if set() raised before it stored the Program object, the object was destroyed when args left scope above,
        // and its destructor cleared the Program and released the object's reference; if it was stored, qore_cleanup()
        // clears the Program and releases it; either way only the owner's reference is left to release here
        pgm->deref();
        throw std::runtime_error("held at cleanup: cannot store the Program object");
    }
    held_pgm = pgm;
    held_id = pgm->getProgramId();
    qore_register_program_cleanup_callback(heldCleanupCallback);
    // the owner's reference; the Program object holds the other one
    pgm->deref();
    require(QoreProgram::resolveProgramId(pgm->getProgramId()) == pgm,
        "held at cleanup: the Program left the registry with a reference");
}

//! holds a hash of a hashdecl, which keeps the declaration after its Program is cleared
static std::unique_ptr<ValueHolder> makeRetainedHash(QoreProgram* pgm, const TypedHashDecl*& hd,
        ExceptionSink& xsink) {
    std::unique_ptr<ValueHolder> v(new ValueHolder(pgm->callFunction("make", nullptr, &xsink), &xsink));
    require(!xsink && (*v)->getType() == NT_HASH, "cannot create a hash of the hashdecl");
    hd = (*v)->get<const QoreHashNode>()->getHashDecl();
    require(hd && hd->getProgram() == pgm, "the hash does not have the Program's hashdecl");
    return v;
}

static const char* retained_code = "hashdecl H { int a = 1; } hash<H> sub make() { return <H>{}; }";

static void clearedProgram() {
    // no regression: a Program cleared with its last reference destroys its namespaces and is then destroyed
    ExceptionSink xsink;
    QoreProgram* pgm = newProgram(retained_code);
    qore_program_id_t id = pgm->getProgramId();
    const TypedHashDecl* hd = nullptr;
    std::unique_ptr<ValueHolder> v = makeRetainedHash(pgm, hd, xsink);
    pgm->waitForTerminationAndDeref(&xsink);
    require(!xsink, "cleared Program: the deletion raised an exception");
    requireUnregistered(id, "cleared Program");
    requireLive(id, false, "cleared Program: the Program was not destroyed");
    require(!hd->getProgram() && !hd->getNamespace(), "cleared Program: the hashdecl kept its namespace");
    require(noProgramDepRef(hd), "cleared Program: getProgramDepRef() returned a Program");
    v.reset();
    require(!xsink, "cleared Program: releasing the hash raised an exception");
}

static void clearedThenReleasedNoSink() {
    // a Program that is cleared while another reference is held is destroyed when that last reference is released
    // with deref() without an exception sink
    ExceptionSink xsink;
    QoreProgram* pgm = newProgram(retained_code);
    qore_program_id_t id = pgm->getProgramId();
    const TypedHashDecl* hd = nullptr;
    std::unique_ptr<ValueHolder> v = makeRetainedHash(pgm, hd, xsink);
    pgm->ref();
    pgm->waitForTerminationAndDeref(&xsink);
    require(!xsink, "cleared, then released without a sink: the deletion raised an exception");
    requireLive(id, true, "cleared, then released without a sink: the Program was destroyed with a reference");
    require(!hd->getProgram() && noProgramDepRef(hd),
        "cleared, then released without a sink: the hashdecl kept its namespace");
    pgm->deref();
    requireUnregistered(id, "cleared, then released without a sink");
    requireLive(id, false, "cleared, then released without a sink: the Program was not destroyed");
    v.reset();
    require(!xsink, "cleared, then released without a sink: releasing the hash raised an exception");
}

static void notLastReference() {
    // deref() without a sink that does not release the last reference changes nothing; the owner then deletes the
    // Program, which is cleared and destroyed
    ExceptionSink xsink;
    QoreProgram* pgm = newProgram(retained_code);
    qore_program_id_t id = pgm->getProgramId();
    const TypedHashDecl* hd = nullptr;
    std::unique_ptr<ValueHolder> v = makeRetainedHash(pgm, hd, xsink);
    pgm->ref();
    pgm->deref();
    // resolveProgramId() takes no reference
    require(QoreProgram::resolveProgramId(id) == pgm, "not the last reference: the Program left the registry");
    require(hd->getProgram() == pgm, "not the last reference: the hashdecl lost its Program");
    pgm->waitForTerminationAndDeref(&xsink);
    require(!xsink, "not the last reference: the deletion raised an exception");
    requireLive(id, false, "not the last reference: the Program was not destroyed by its deletion");
    require(!hd->getProgram() && noProgramDepRef(hd), "not the last reference: the hashdecl kept its namespace");
    v.reset();
    require(!xsink, "not the last reference: releasing the hash raised an exception");
}

static const struct {
    const char* name;
    void (*run)();
} cases[] = {
    {"hashdecl-only", hashdeclOnly},
    {"constant-only", constantOnly},
    {"namespace-only", namespaceOnly},
    {"class-and-hashdecl", classAndHashdecl},
    {"empty", emptyProgram},
    {"dep-ref-across-release", depRefAcrossRelease},
    {"thread-ends-after-release", threadEndsAfterRelease},
    {"cleared", clearedProgram},
    {"cleared-then-released-no-sink", clearedThenReleasedNoSink},
    {"not-last-reference", notLastReference},
    {"enum-only", enumOnly},
    {"child", childProgram},
    // last: the Program is cleared by qore_cleanup()
    {"held-at-cleanup", heldAtCleanup},
};

//! runs all cases, or only the case named by the argument
int main(int argc, char** argv) {
    const char* only = argc > 1 ? argv[1] : nullptr;
    qore_init(QL_MIT, "UTF-8", false, QLO_DISABLE_SIGNAL_HANDLING);
    int status = 0;
    bool checked_live = false;
    try {
        ExceptionSink xsink;
        LiveProgramMonitor m(xsink);
        require(!xsink, "cannot create the monitor Program");
        monitor = &m;
        checked_live = m.isAvailable();
        bool found = false;
        for (const auto& c : cases) {
            if (!only || !strcmp(only, c.name)) {
                found = true;
                c.run();
            }
        }
        require(found, std::string("unknown case: ") + (only ? only : ""));
        monitor = nullptr;
    } catch (const std::exception& error) {
        monitor = nullptr;
        std::fprintf(stderr, "FAIL after %u checks: %s\n", checks, error.what());
        status = 1;
    }
    // the Programs released without being cleared stay allocated with their namespaces until the process ends; the
    // Program that holds itself is cleared and destroyed here
    qore_cleanup();
    if (!status && held_pgm) {
        ++checks;
        if (!held_cleaned) {
            std::fprintf(stderr, "FAIL after %u checks: held at cleanup: qore_cleanup() did not clear the Program\n",
                checks);
            status = 1;
        } else if (checked_live) {
            // reads the registry of live Programs, not the Program (debug builds only)
            typedef bool (*is_live_t)(qore_program_id_t);
            is_live_t is_live = reinterpret_cast<is_live_t>(dlsym(RTLD_DEFAULT, "qore_dbg_is_live_program"));
            ++checks;
            if (!is_live || is_live(held_id)) {
                std::fprintf(stderr, "FAIL after %u checks: held at cleanup: %s\n", checks, is_live
                    ? "qore_cleanup() did not destroy the Program" : "the debug hook qore_dbg_is_live_program() is "
                    "missing");
                status = 1;
            }
        }
    }
    if (!status) {
        std::printf("PASS: %u checks of Programs released without an exception sink%s%s\n", checks,
            checked_live ? "" : " (not a debug build: the Program destruction checks were skipped)",
            child_skipped ? " (the child Program case was skipped: no debug hook)" : "");
    }
    return status;
}
