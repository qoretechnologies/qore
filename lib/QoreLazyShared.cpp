/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
  QoreLazyShared.cpp

  Qore Programming Language

  Copyright (C) 2026 Qore Technologies, s.r.o.

  Permission is hereby granted, free of charge, to any person obtaining a
  copy of this software and associated documentation files (the "Software"),
  to deal in the Software without restriction, including without limitation
  the rights to use, copy, modify, merge, publish, distribute, sublicense,
  and/or sell copies of the Software, and to permit persons to whom the
  Software is furnished to do so, subject to the following conditions:

  The above copyright notice and this permission notice shall be included in
  all copies or substantial portions of the Software.

  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
  FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
  DEALINGS IN THE SOFTWARE.

  Note that the Qore library is released under a choice of three open-source
  licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
  information.
*/

#include <qore/Qore.h>
#include "qore/intern/QC_LazySharedValue.h"
#include "qore/intern/QoreObjectIntern.h"
#include "qore/intern/QoreSandboxProvenance.h"
#include "qore/intern/CallReferenceNode.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreWaitGraph.h"

#include <openssl/evp.h>

#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <vector>

namespace {
//! The wait-for graph of the waits for the values that other threads build and for the loads of modules that other
//! threads run (qore#7684, qore#8919)
/** A thread that waits records its edge here while it waits; a thread that would wait for a value whose builder
    waits, directly or through other builders or the threads that load modules, for the thread itself, or for a
    module load whose thread does so, raises an exception instead.

    One graph for both kinds of waits: a builder that waits for the load of a module whose initialization waits for
    the same value on another thread is a cycle that neither kind of wait sees alone.

    Its lock is a leaf lock: it is taken with the lock of a lazy shared value or with the module manager's lock held,
    and no other lock is taken with it held; its fork handler acquires it before fork(), and the child drops the
    edges of the parent's other threads, which do not exist in the child.
*/
class QoreWaitGraph {
public:
    //! Records the edge of \a tid, or returns -1 if it would close a cycle
    int add(int tid, const QoreLazySharedEntry* entry, int owner_tid, const void* key,
            std::vector<QoreWaitGraphHop>* cycle) {
        assert(entry || (owner_tid && key));
        std::lock_guard<std::mutex> al(m);
        if (cycle) {
            cycle->push_back(QoreWaitGraphHop{tid, entry != nullptr});
        }
        // the threads that the waits lead to; bounded by the number of waiting threads, as a walk that does not reach
        // a thread that does not wait (or \a tid) can only go round a cycle of the other threads' waits, which a
        // wait closing it would have raised instead of recording
        int cur = entry ? entry->builder_tid.load(std::memory_order_acquire) : owner_tid;
        for (size_t i = 0, e = edges.size() + 1; cur && i < e; ++i) {
            if (cur == tid) {
                if (cycle) {
                    cycle->push_back(QoreWaitGraphHop{tid, entry != nullptr});
                }
                return -1;
            }
            auto w = edges.find(cur);
            if (w == edges.end()) {
                break;
            }
            if (cycle) {
                cycle->push_back(QoreWaitGraphHop{cur, w->second.entry != nullptr});
            }
            cur = w->second.target();
        }
        if (cycle) {
            cycle->clear();
        }
        edges[tid] = Edge{entry, owner_tid, key};
#ifdef DEBUG
        if (entry) {
            cond.notify_all();
        }
#endif
        return 0;
    }

    //! The waits for the load with \a key wait for no thread any more
    void endThreadWaits(const void* key) {
        assert(key);
        std::lock_guard<std::mutex> al(m);
        // bounded by the number of waiting threads; no lock is taken and nothing is allocated
        for (auto& i : edges) {
            if (i.second.key == key) {
                i.second.owner_tid = 0;
            }
        }
    }

    //! Removes the edge of \a tid
    void remove(int tid) {
        std::lock_guard<std::mutex> al(m);
        edges.erase(tid);
    }

#ifdef DEBUG
    //! Waits until the thread waits for a value that another thread builds; returns false on timeout
    bool dbgWaitValueWaiting(int tid, int64 timeout_ms) {
        std::unique_lock<std::mutex> al(m);
        return cond.wait_for(al, std::chrono::milliseconds(timeout_ms), [this, tid]() {
            auto i = edges.find(tid);
            return i != edges.end() && i->second.entry;
        });
    }
#endif

private:
    //! the wait of one thread
    struct Edge {
        //! the entry of the value whose builder the thread waits for, or nullptr; not owned: the waiting thread holds
        //! a reference while its edge exists, so that releasing an edge never releases a value with the lock held
        const QoreLazySharedEntry* entry;
        //! the thread that loads the module that the thread waits for, if \a entry is nullptr, or 0 once that load
        //! has ended
        int owner_tid;
        //! the load that the thread waits for, if \a entry is nullptr
        const void* key;

        //! the thread that the waiting thread waits for now, or 0: the builder of a value changes when a build fails
        int target() const {
            return entry ? entry->builder_tid.load(std::memory_order_acquire) : owner_tid;
        }
    };

    //! the fork handler: the edges of the other threads of the parent are dropped in the child
    class ForkHandler : public QoreForkStdMutex {
    public:
        ForkHandler(QoreWaitGraph& g) : QoreForkStdMutex(g.m, QFLR_LEAF, "wait_graph", QFLM_ACQUIRE
#ifdef DEBUG
                , {&g.cond}
#endif
                ), g(g) {
        }

        void child() noexcept override {
            // the forking thread does not wait, and the other threads do not exist in the child; called with the
            // mutex held by this thread, and only this thread runs
            g.edges.clear();
            QoreForkStdMutex::child();
        }

    private:
        QoreWaitGraph& g;
    };

    std::mutex m;
#ifdef DEBUG
    //! signaled when a thread starts waiting for a value, for dbgWaitValueWaiting()
    std::condition_variable cond;
#endif
    //! the edge of each waiting thread
    std::map<int, Edge> edges;
    //! registered last, after the members that it refers to
    ForkHandler fork_handler{*this};
};

QoreWaitGraph& wait_graph() {
    // never destroyed: code run by static destructors and atexit handlers can still use it (qore#8424)
    static QoreWaitGraph& g = *new QoreWaitGraph;
    return g;
}

// created during static initialization, so that its fork handler is not registered while another registered lock is
// held (see design/fork-handlers.md)
[[maybe_unused]] QoreWaitGraph& wait_graph_init = wait_graph();
}

int qore_wait_graph_add_value_wait(int tid, const QoreLazySharedEntry* entry, std::vector<QoreWaitGraphHop>* cycle) {
    assert(entry);
    return wait_graph().add(tid, entry, 0, nullptr, cycle);
}

int qore_wait_graph_add_thread_wait(int tid, int owner_tid, const void* key, std::vector<QoreWaitGraphHop>* cycle) {
    assert(owner_tid);
    assert(key);
    return wait_graph().add(tid, nullptr, owner_tid, key, cycle);
}

void qore_wait_graph_end_thread_waits(const void* key) {
    wait_graph().endThreadWaits(key);
}

void qore_wait_graph_remove(int tid) {
    wait_graph().remove(tid);
}

#ifdef DEBUG
bool qore_wait_graph_dbg_wait_value_waiting(int tid, int64 timeout_ms) {
    return wait_graph().dbgWaitValueWaiting(tid, timeout_ms);
}

bool qore_lazy_shared_dbg_wait_waiting(int tid, int64 timeout_ms) {
    return qore_wait_graph_dbg_wait_value_waiting(tid, timeout_ms);
}
#endif

namespace {

//! Removes the wait of the current thread on every path out of the wait
class QoreLazySharedWaitHelper {
public:
    QoreLazySharedWaitHelper(int tid) : tid(tid) {
    }

    ~QoreLazySharedWaitHelper() {
        qore_wait_graph_remove(tid);
    }

private:
    int tid;
};

//! Returns 0 if the value that a builder returned can be published, or raises SHARED-INIT-ERROR and returns -1
/** The value is published as it is: an object or callable value in it (also in lists and hashes, and with \a deep in
    the members of objects and the values of closures) that sandboxed code created or that records the restrictions of
    the code that created it, or of a class of a sandboxed Program, is refused, so that no value that a tenant made
    becomes the value of every caller; a value nested too deeply or holding too many values to be checked is refused
    too (fails closed).  A provenance refusal keeps the origin clause; a limit refusal names the limit that the value
    exceeds, the limits of the check and a remedy for a lazy value (qore#8245)
*/
int lazy_shared_check_value(const QoreValue v, const char* what, bool deep, bool governed, ExceptionSink* xsink) {
    // the rule of the process-wide registrations of trusted (governed) code (qore#7745): no sandbox provenance, no
    // restrictions of the creating code, no code of a sandboxed Program; for a value that code which a sandbox
    // governs created, also no callback bound to an object or of a kind that the check does not know, as for a
    // registration of such code (qore#8245): every caller of get() reaches it; fails closed
    try {
        std::string desc;
        bool provenance_failure = false;
        bool bound_callback = false;
        bool sandboxed_capability = false;
        bool stopped = false;
        if (qore_sandbox_value_is_detached(v, desc, deep, "split the value into smaller values that are built "
                "separately, for example the entries of a LazySharedMap", &provenance_failure, governed,
                &bound_callback, &sandboxed_capability, &stopped)) {
            return 0;
        }
        if (sandboxed_capability) {
            xsink->raiseException("SHARED-INIT-ERROR", "the builder of %s that code which a sandbox governs created "
                "returned %s: a process-shared value is shared by the code of every Program in the process, and that "
                "Program's sandbox would govern every later caller; create the capability in code that no sandbox "
                "governs; it is not published", what, desc.c_str());
            return -1;
        }
        // the check was stopped at a checkpoint (a cancellation or an interrupt of the thread, or a limit of the
        // sandbox of the calling code): the value is not published, as for a value that is refused (qore#6947)
        if (stopped) {
            xsink->raiseException("SHARED-INIT-ERROR", "the check of the value that the builder of %s returned was "
                "stopped: %s; it is not published", what, desc.c_str());
            return -1;
        }
        if (bound_callback) {
            xsink->raiseException("SHARED-INIT-ERROR", "the builder of %s that code which a sandbox governs created "
                "returned %s: a process-shared value is shared by the code of every Program in the process, which "
                "would reach the object that it is bound to, or what a callback of a kind that the check does not "
                "know holds; return a function, a static method or a closure built in trusted code; it is not "
                "published", what, desc.c_str());
            return -1;
        }
        if (provenance_failure) {
            // desc names the offending value and the cause of its origin (qore_append_refused_origin()); the origin
            // clause keeps the rule of a lazy shared value that refuses it
            xsink->raiseException("SHARED-INIT-ERROR", "the builder of %s returned %s that code that a sandbox "
                "governs created, or that runs the code of a sandboxed Program; it is not published", what,
                desc.c_str());
        } else {
            // non-provenance refusal (a limit of the check, which applies whatever the limits of the calling code
            // are (qore#6947), a reference, unreadable/busy members, unwalkable private data): desc already names the
            // true cause, so do not append the sandbox origin clause
            xsink->raiseException("SHARED-INIT-ERROR", "the builder of %s returned %s; it is not published", what,
                desc.c_str());
        }
    } catch (std::bad_alloc&) {
        xsink->outOfMemory();
    }
    return -1;
}
}

QoreLazySharedBase::QoreLazySharedBase(const ResolvedCallReferenceNode* b, bool require_shared,
        ExceptionSink* xsink) {
    // a bound callback (a system-policy or trusted build capability) as the builder would run its rights for whoever
    // calls get(): refused in both modes; a capability of SandboxManager::createSystemThreadCall() is not refused in a
    // private object, whose builder is called as its holder could call it, and is refused in a process-shared one by
    // qore_create_trusted_build_call()
    if (qore_get_sandbox_bound_callback(b)) {
        xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "the builder of a lazy shared value must be a plain "
            "callback, not a bound callback or a capability");
        return;
    }
    // the mode is fixed here: process-shared if the creating code may create a trusted build of the builder (the
    // checks of SandboxManager::createTrustedBuildCall()), private otherwise: code that a trusted (governed) sandbox
    // governs creates a process-shared value (qore#7737)
    bool shared = !qore_caller_is_restricted();
    if (shared) {
        QoreSandboxContext* creation = qore_get_call_reference_provenance(b);
        if (creation) {
            shared = !qore_sandbox_context_is_restricted(creation);
            // a builder that code which a sandbox governs created runs under that provenance, whoever creates the
            // value: what it returns is checked in depth when it is published (qore#7838)
            if (creation->manager || creation->policy_manager || creation->provenance_manager
                    || creation->provenance_policy_manager || creation->origin_sandboxed
                    || creation->capturer_sandboxed) {
                deep_publish = true;
                // its sandboxes decide which objects the commit freezes, unless sandboxed code creates the value
                // (below; qore#8574): the reference is kept
                publisher_ctx = creation;
            } else {
                creation->deref();
            }
        }
        // and a builder whose code is the code of a sandboxed Program, which that Program's sandbox governs whoever
        // calls it (qore#7838); that sandbox decides which objects the commit freezes, as the builder's provenance
        // does above (qore#8574): a builder created in a detached call records none.  If no manager governs the
        // Program or its sandbox cannot be resolved, there is no publisher, and a commit that has to decide for a
        // detached object is refused (fails closed)
        if (!deep_publish) {
            const QoreProgram* code_pgm = qore_call_reference_code_program(b);
            // a call of the builder enters the Program that created it if this is sandboxed (qore#9709)
            if (!qore_program_is_sandboxed(code_pgm)) {
                code_pgm = qore_call_reference_creator_program(b);
            }
            if (qore_program_is_sandboxed(code_pgm)) {
                deep_publish = true;
                try {
                    publisher_ctx = qore_program_sandbox_context(code_pgm);
                } catch (std::bad_alloc&) {
                    // no publisher: fails closed (see above)
                }
            }
        }
    }
    if (shared) {
        QoreParseOptions po;
        bool code_restricted = false;
        int rc = qore_call_reference_code_parse_options(b, po, xsink, &code_restricted);
        if (*xsink) {
            return;
        }
        if (rc >= 0 && code_restricted) {
            shared = false;
        }
    }
    if (shared) {
        build_cap = qore_create_trusted_build_call(b, xsink);
        if (!build_cap) {
            return;
        }
        // code that a trusted (governed) sandbox governs: the build is detached from the sandboxes that govern it now,
        // so that what the builder creates (an object or a callback of library code) records none of them and can be
        // published (qore#7745); not for a sandbox with an isolation domain, whose domain would be lost: what its
        // builder creates keeps its provenance and is not published; fails closed (nothing is detached)
        if (!qore_caller_is_sandboxed()) {
            created_by_host = true;
        } else {
            // only the creator's own code sets the publication classes (qore#6945); with no Program, no code may
            created_by_sandboxed = true;
            if (QoreProgram* pgm = getProgram()) {
                creator_pgm_id = pgm->getProgramId();
            }
            // checked in depth when it is published, whether or not the build is detached (fails closed: also if
            // the sandbox cannot be resolved)
            deep_publish = true;
            // the sandboxes of the creating code decide which objects the commit freezes (qore#8574): those that the
            // build is detached from (below); none if it is not detached (nothing that it creates is published then),
            // not those of the builder's provenance
            if (publisher_ctx) {
                publisher_ctx->deref();
                publisher_ctx = nullptr;
            }
            try {
                std::string domain = qore_caller_isolation_domain();
                if (domain.empty()) {
                    QoreSandboxContext* ctx = new QoreSandboxContext(false);
                    bool domains = ctx->restricted;
                    for (const QoreSandboxManager* sm : {ctx->manager, ctx->policy_manager, ctx->provenance_manager,
                            ctx->provenance_policy_manager}) {
                        if (sm && !domains && (QoreSandboxComposition::foldIsolationDomain(sm, domain)
                                || !sm->trustsUncontrolledApis())) {
                            domains = true;
                        }
                    }
                    if (domains) {
                        ctx->deref();
                    } else {
                        detach_ctx = ctx;
                    }
                }
                if (detach_ctx) {
                    detach_ctx->ref();
                    publisher_ctx = detach_ctx;
                }
            } catch (std::bad_alloc&) {
                // nothing is detached: what the builder creates keeps its provenance and is not published
            }
        }
    } else if (require_shared) {
        xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "a process-shared lazy value is required, but the creating "
            "code is restricted or acts for restricted code, or the builder has restricted sandbox provenance or "
            "belongs to a restricted Program");
        return;
    }
    builder = b->refRefSelf();
    process_shared = (build_cap != nullptr);
    initialized = true;
}

void QoreLazySharedBase::attachScanHolder(QoreObject& self, qore_classid_t cid) {
    AutoLocker al(&l);
    assert(!scan_holder);
    self.addPrivateDataScan(cid);
    qore_object_private* obj = qore_object_private::get(self);
    obj->tRef();
    scan_holder = obj;
    scan_cid = cid;
    if (builder && AbstractScannablePrivateData::needsScan(QoreValue(builder))) {
        self.privateDataValueStored(QoreValue(builder));
    }
    if (build_cap && AbstractScannablePrivateData::needsScan(QoreValue(build_cap))) {
        self.privateDataValueStored(QoreValue(build_cap));
    }
}

void QoreLazySharedBase::detachScanHolder() {
    qore_object_private* old_holder = nullptr;
    {
        AutoLocker al(&l);
        if (scan_holder) {
            scan_holder->edgesRemoved();
            scan_holder->removePrivateDataScan(scan_cid);
            old_holder = scan_holder;
            scan_holder = nullptr;
            scan_cid = 0;
        }
    }
    if (old_holder) {
        old_holder->tDeref();
    }
}

bool QoreLazySharedBase::scanValues(QorePrivateDataScanner& scanner) {
    // try-lock only: never wait for a thread holding l (l is never held during a build, only briefly for state reads
    // and writes); if contended while a value is being stored, mark contended so the collector rescans after l unlocks
    if (l.trylock()) {
        scanner.contended();
        return false;
    }
    ON_BLOCK_EXIT_OBJ(l, &QoreThreadLock::unlock);
    if (builder && scanner.scan(QoreValue(builder))) {
        return true;
    }
    if (build_cap && scanner.scan(QoreValue(build_cap))) {
        return true;
    }
    return scanValuesLocked(scanner);
}

void QoreLazySharedBase::cleanup(ExceptionSink* xsink) {
    detachScanHolder();
    if (builder) {
        builder->deref(xsink);
        builder = nullptr;
    }
    if (build_cap) {
        build_cap->deref(xsink);
        build_cap = nullptr;
    }
    if (detach_ctx) {
        detach_ctx->deref();
        detach_ctx = nullptr;
    }
    if (publisher_ctx) {
        publisher_ctx->deref();
        publisher_ctx = nullptr;
    }
}

//! returns true for an exception that the state of the calling code can cause: its interrupts and limits, its waits
/** The errors of DataProviderActionCatalog::TransientFailures (qlib/DataProvider/DataProviderActionCatalog.qc), and
    those of an allocation or a thread, which can also be refused by a limit of the caller's sandbox
*/
static bool lazy_shared_failure_of_caller(const std::string& err) {
    static constexpr const char* errs[] = {
        "PROGRAM-INTERRUPTED", "THREAD-CANCELLED", "SANDBOX-TIMEOUT", "SANDBOX-MEMORY-LIMIT", "SANDBOX-ERROR",
        "STACK-LIMIT-EXCEEDED", "PARSE-STACK-LIMIT-EXCEEDED", "INVALID-FUNCTION-ACCESS", "SHARED-INIT-CYCLE",
        "CIRCULAR-MODULE-DEPENDENCY", "SANDBOX-REGISTRATION-BUSY", "OUT-OF-MEMORY", "MEMORY-ALLOCATION-ERROR",
        "THREAD-CREATION-FAILURE",
    };
    for (const char* e : errs) {
        if (err == e) {
            return true;
        }
    }
    return false;
}

//! removes the end of a text that is longer than the limit, but no part of a UTF-8 character
static void lazy_shared_cut_text(std::string& str, size_t max) {
    if (str.size() <= max) {
        return;
    }
    while (max && (static_cast<unsigned char>(str[max]) & 0xc0) == 0x80) {
        --max;
    }
    str.resize(max);
    str += "...";
    str.shrink_to_fit();
}

bool QoreLazySharedBase::getFailureKey(const std::string& key, std::string& rv) {
    if (key.size() <= MAX_FAILURE_KEY) {
        rv = key;
        return true;
    }
    // longer than any key that is kept as it is, so it can be the entry of no other key
    static constexpr const char hex[] = "0123456789abcdef";
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned md_len = 0;
    if (!EVP_Digest(key.data(), key.size(), md, &md_len, EVP_sha256(), nullptr)) {
        return false;
    }
    rv = "sha256:";
    for (unsigned i = 0; i < md_len; ++i) {
        rv += hex[md[i] >> 4];
        rv += hex[md[i] & 0xf];
    }
    return true;
}

void QoreLazySharedBase::removeFailure(const std::string& key) {
    if (failures.empty()) {
        return;
    }
    try {
        std::string fkey;
        if (getFailureKey(key, fkey)) {
            failures.erase(fkey);
        }
    } catch (std::bad_alloc&) {
        // the failure is only read for a value that is not built
    }
}

void QoreLazySharedBase::keepFailure(const std::string& key, ExceptionSink* xsink) {
    // no exception: the builder ended its thread
    const QoreValue err = xsink->getExceptionErr();
    const QoreValue desc = xsink->getExceptionDesc();
    // a short code or text can be stored in the value itself
    const QoreStringDataHelper e(err);
    if (!e) {
        return;
    }
    try {
        std::string err_str(e.c_str(), e.size());
        if (lazy_shared_failure_of_caller(err_str)) {
            return;
        }
        lazy_shared_cut_text(err_str, MAX_FAILURE_ERR);
        std::string desc_str;
        if (desc.getType() == NT_STRING) {
            QoreStringNodeValueHelper d(desc);
            TempEncodingHelper utf8(*d, QCS_UTF8, nullptr);
            if (utf8) {
                desc_str.assign(utf8->c_str(), utf8->size());
                lazy_shared_cut_text(desc_str, MAX_FAILURE_DESC);
            }
        }
        std::string fkey;
        if (!getFailureKey(key, fkey)) {
            return;
        }
        const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
        auto i = failures.find(fkey);
        if (i == failures.end()) {
            // the pause of these ended so long ago that the next failure of the key is a first one again
            for (auto j = failures.begin(), end = failures.end(); j != end;) {
                j = now - j->second.until >= MAX_PAUSE ? failures.erase(j) : std::next(j);
            }
            if (failures.size() >= MAX_FAILURES) {
                // the one whose pause ends first
                auto oldest = failures.begin();
                for (auto j = failures.begin(), end = failures.end(); j != end; ++j) {
                    if (j->second.until < oldest->second.until) {
                        oldest = j;
                    }
                }
                failures.erase(oldest);
            }
            i = failures.emplace(std::move(fkey), QoreLazySharedFailure()).first;
        }
        QoreLazySharedFailure& f = i->second;
        f.pause = f.pause.count() ? std::min(f.pause * 2, MAX_PAUSE) : MIN_PAUSE;
        f.until = now + f.pause;
        f.err.swap(err_str);
        f.desc.swap(desc_str);
    } catch (std::bad_alloc&) {
        // the failure is not kept: the next caller builds the value again
    }
}

bool QoreLazySharedBase::raiseKeptFailure(const std::string& key, ExceptionSink* xsink) const {
    if (failures.empty()) {
        return false;
    }
    std::string fkey;
    try {
        if (!getFailureKey(key, fkey)) {
            return false;
        }
    } catch (std::bad_alloc&) {
        return false;
    }
    auto i = failures.find(fkey);
    if (i == failures.end()) {
        return false;
    }
    const QoreLazySharedFailure& f = i->second;
    const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
    if (now >= f.until) {
        return false;
    }
    SimpleRefHolder<QoreStringNode> desc(new QoreStringNode(QCS_UTF8));
    desc->concat(f.desc.c_str(), f.desc.size());
    // neither when the build failed nor when the pause ends, which would tell when another caller asked for the value
    desc->sprintf("%sthe build failed before; for code that a sandbox governs it is tried again after a pause of at "
        "most %lld seconds", f.desc.empty() ? "" : "; ",
        static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(MAX_PAUSE).count()));
    xsink->raiseException(f.err.c_str(), desc.release());
    return true;
}

// process-wide registry getter (qore#8245)
int QoreLazySharedBase::getIntern(SafeLocker& sl, const std::shared_ptr<QoreLazySharedEntry>& entry,
        const QoreListNode* args, int64 timeout_ms, const char* what, QoreValue& rv,
        ResolvedCallReferenceNode*& released_builder, ResolvedCallReferenceNode*& released_build_cap,
        ExceptionSink* xsink) {
    int tid = q_gettid();
    const QoreProcessIdentity process = QoreProcessIdentity::current();
    QoreWaitDeadline deadline(timeout_ms);
    while (true) {
        if (entry->built) {
            rv = entry->value.refSelf();
            return 1;
        }
        int builder_tid = entry->builder_tid.load(std::memory_order_relaxed);
        // checked before the process: a builder that forked during its build is refused its own value in the child (a
        // thread of the child whose TID is that of a builder of the parent is refused too; every other thread of the
        // child builds the value again, as the process differs)
        if (builder_tid == tid) {
            xsink->raiseException("SHARED-INIT-ERROR", "%s is needed by its own builder", what);
            return -1;
        }
        // no build, or one of another process (a fork during a build): this thread builds the value
        if (!builder_tid || entry->builder_process != process) {
            // a build that failed is not started again at once for the code of a sandbox, which could otherwise have
            // library code build a value that cannot be built as often as it calls; the host always builds it
            // (qore#7002)
            if (process_shared && !failures.empty() && qore_caller_is_sandboxed()
                && raiseKeptFailure(entry->key, xsink)) {
                // the entry that a map made for this call is removed as after a failed build, unless a thread waits
                // for a build of the parent process, whose threads this process does not have
                buildFailed(entry);
                return -1;
            }
            break;
        }
        // the wait would close a cycle of waits, also through the waits for module loads (qore#8919): raised instead
        // of a deadlock
        int wrc;
        try {
            wrc = qore_wait_graph_add_value_wait(tid, entry.get());
        } catch (std::bad_alloc&) {
            xsink->outOfMemory();
            return -1;
        }
        if (wrc) {
            // a distinct code: which thread closes the cycle depends on the order of the threads, so the caller can
            // tell this error, which another order avoids, from the ones that repeat on every call (qore#7712)
            xsink->raiseException("SHARED-INIT-CYCLE", "%s cannot be waited for: its builder waits, directly or "
                "through other builders or threads loading modules, for this thread", what);
            return -1;
        }
        QoreLazySharedWaitHelper wh(tid);
        int rc;
        // a timeout of 0 or less is no limit
        if (!deadline.active()) {
            rc = cond.waitWithInterrupt(&l, xsink);
        } else {
            int64 wait_ms = deadline.remainingMs();
            rc = wait_ms ? cond.waitWithInterrupt(&l, wait_ms, xsink) : QORE_COND_RESULT_TIMEOUT;
        }
        if (rc == QORE_COND_RESULT_INTERRUPTED) {
            return -1;
        }
        if (rc == QORE_COND_RESULT_TIMEOUT) {
            xsink->raiseException("SHARED-INIT-TIMEOUT", "timed out after %lld ms waiting for %s to be built by "
                "another thread", timeout_ms, what);
            return -1;
        }
        // a build that failed (and, in a map, removed the entry): the caller looks the entry up again
        if (!entry->built && !entry->builder_tid.load(std::memory_order_relaxed)) {
            return 0;
        }
    }

    // this thread builds the value
    entry->builder_process = process;
    entry->builder_tid.store(tid, std::memory_order_release);
    // a process-shared value is built as trusted code: directly when the barrier of a trusted build would hide nothing
    // of the caller, otherwise behind it, so that what it creates never takes the sandbox or the restrictions of the
    // caller; a private value's builder runs as a call of the code that created the object, with its own provenance
    // and restrictions, whoever calls get(), and its value crosses no trust boundary.
    // Take our own reference under l so the running build stays valid even if the LazyShared object is destroyed
    // during the build, and release it outside l before re-acquiring l.
    ResolvedCallReferenceNode* call_raw = build_cap && !qore_trusted_build_hides_nothing() ? build_cap : builder;
    assert(call_raw);
    if (!call_raw) {
        entry->builder_tid.store(0, std::memory_order_release);
        buildFailed(entry);
        cond.broadcast();
        xsink->raiseException("SHARED-INIT-ERROR", "cannot build %s: builder has already been released", what);
        return -1;
    }
    call_raw->ref();
    sl.unlock();
    ValueHolder value(xsink);
    // an error that the state of the calling code causes is not kept for others: if that state stops a walk of the
    // builder or of the checks below, the error is that of a value that is refused
    const unsigned check_stops = qore_value_check_stops();
    {
        ReferenceHolder<ResolvedCallReferenceNode> call(call_raw, xsink);
        // the build of a value that code which a trusted (governed) sandbox governs created is detached from that
        // sandbox (qore#7745): the builder still runs governed by it (it runs its creator's code), but what it creates
        // does not record it
        std::unique_ptr<QoreSandboxDetachHelper> detach;
        if (detach_ctx) {
            try {
                detach.reset(new QoreSandboxDetachHelper(detach_ctx));
            } catch (std::bad_alloc&) {
                xsink->outOfMemory();
            }
        }
        if (!*xsink) {
            value = call->invoke(args, xsink);
        }
    }
    if (!*xsink && process_shared) {
        // a value that code which a sandbox governs created: also what the value holds, as for a process-wide
        // registration of such code (qore#7745)
        lazy_shared_check_value(*value, what, deep_publish, created_by_sandboxed, xsink);
        // the process-shared commit publishes the value: it is registered and the objects of the classes selected
        // are frozen before it is stored; a refusal stores nothing (qore#6945).  The classes are read without the
        // lock: they are set only while no build runs (see setPublicationClasses())
        if (!*xsink && !publication_cids.empty()) {
            qore_freeze_published_objects_intern(*value, publication_cids.data(), publication_cids.size(), true,
                deep_publish, publisher_ctx, false, xsink);
        }
    }
    // a value that is not published is released before the lock is taken again: no value is released, and so no
    // destructor runs, with the lock held, which the visitor of the registration walks takes (qore#7882)
    if (*xsink) {
        QoreValue unpublished = value.release();
        unpublished.discard(xsink);
    }
    sl.lock();
    const bool is_owner = entry->builder_tid.load(std::memory_order_relaxed) == tid
        && entry->builder_process == process;
    if (is_owner) {
        entry->builder_tid.store(0, std::memory_order_release);
    }
    if (entry->built) {
        // Another thread (for example, a second builder started in a child after fork()) already completed and
        // published this entry: keep the published value, never double-count or remove it, and release our redundant
        // value outside l before taking rv (so an exception from discarding redundant never leaks rv).
        QoreValue redundant = value.release();
        cond.broadcast();
        if (redundant) {
            sl.unlock();
            redundant.discard(xsink);
            sl.lock();
        }
        if (*xsink) {
            return -1;
        }
        rv = entry->value.refSelf();
        return 1;
    }
    if (*xsink) {
        // nothing is published: only the active builder removes the entry (a superseded post-fork builder failing
        // while a child thread is building the same entry must not erase the entry the child thread is building)
        if (process_shared && qore_value_check_stops() == check_stops) {
            keepFailure(entry->key, xsink);
        }
        if (is_owner) {
            buildFailed(entry);
        }
        cond.broadcast();
        return -1;
    }
    if (!isEntryActiveLocked(entry)) {
        // Another thread in a forked child failed and removed this entry from the map while we were still building:
        // return our value to this caller without storing it in the detached entry (which cleanup() would never see)
        cond.broadcast();
        rv = value.release();
        return 1;
    }
    entry->value = value.release();
    entry->built = true;
    if (scan_holder && AbstractScannablePrivateData::needsScan(entry->value)) {
        scan_holder->obj->privateDataValueStored(entry->value);
    }
    if (shouldReleaseBuilderLocked() && (builder || build_cap)) {
        if (scan_holder) {
            scan_holder->edgesRemoved();
        }
        released_builder = builder;
        builder = nullptr;
        released_build_cap = build_cap;
        build_cap = nullptr;
    }
    removeFailure(entry->key);
    cond.broadcast();
    rv = entry->value.refSelf();
    return 1;
}

int QoreLazySharedValue::setPublicationClasses(std::vector<qore_classid_t>& cids, ExceptionSink* xsink) {
    // the classes of a value that host code created are host code's choice: code that a sandbox governs could
    // otherwise turn the freeze of its objects off (qore#6945)
    if (created_by_host && qore_caller_is_sandboxed()) {
        xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "code that a sandbox governs cannot set the publication "
            "classes of a lazy shared value that code which no sandbox governs created");
        return -1;
    }
    // the classes of a value that code which a sandbox governs created are the choice of that code: the code of
    // another Program could otherwise set them first, which the creator's own call could then not change
    if (created_by_sandboxed) {
        QoreProgram* pgm = getProgram();
        if (!creator_pgm_id || !pgm || pgm->getProgramId() != creator_pgm_id) {
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "only the code of the Program that created a lazy "
                "shared value in a sandbox can set its publication classes");
            return -1;
        }
    }
    AutoLocker al(&l);
    // set once: a later call cannot change the classes that the creator chose (qore#6945)
    if (publication_set) {
        xsink->raiseException("LAZYSHAREDVALUE-PUBLICATION-ERROR", "the publication classes of a lazy shared value "
            "are already set; they are set only once");
        return -1;
    }
    // a build reads the classes without the lock
    if (entry->built || entry->builder_tid.load(std::memory_order_relaxed)) {
        xsink->raiseException("LAZYSHAREDVALUE-PUBLICATION-ERROR", "the publication classes of a lazy shared value "
            "must be set before its value is built");
        return -1;
    }
    publication_cids.swap(cids);
    publication_set = true;
    return 0;
}

QoreValue QoreLazySharedValue::getSlow(int64 timeout_ms, ExceptionSink* xsink) {
    ResolvedCallReferenceNode* released_builder = nullptr;
    ResolvedCallReferenceNode* released_build_cap = nullptr;
    ValueHolder rv_holder(xsink);
    {
        SafeLocker sl(&l);
        while (true) {
            QoreValue rv;
            int rc = getIntern(sl, entry, nullptr, timeout_ms, "a lazy shared value", rv,
                released_builder, released_build_cap, xsink);
            if (rc < 0) {
                return QoreValue();
            }
            if (rc > 0) {
                built.store(true, std::memory_order_release);
                rv_holder = rv;
                break;
            }
        }
    }
    // Release builder references outside l so any destructors run without l held
    if (released_build_cap) {
        released_build_cap->deref(xsink);
    }
    if (released_builder) {
        released_builder->deref(xsink);
    }
    return *xsink ? QoreValue() : rv_holder.release();
}

void QoreLazySharedValue::cleanup(ExceptionSink* xsink) {
    // no entry if its allocation failed in the constructor
    if (entry) {
        entry->value.discard(xsink);
        entry->value = QoreValue();
    }
    QoreLazySharedBase::cleanup(xsink);
}

// process-wide registry getter (qore#8245)
QoreValue QoreLazySharedMap::get(const QoreStringNode* key, int64 timeout_ms, ExceptionSink* xsink) {
    TempEncodingHelper k(key, QCS_UTF8, xsink);
    if (*xsink) {
        return QoreValue();
    }
    std::string kstr;
    try {
        kstr.assign(k->c_str(), k->size());
    } catch (std::bad_alloc&) {
        xsink->outOfMemory();
        return QoreValue();
    }
    QoreString what;
    what.sprintf("the lazy shared value of key '%s'", kstr.c_str());

    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
    // the builder gets the key in UTF-8, as it is compared
    args->push(new QoreStringNode(k->c_str(), k->size(), QCS_UTF8), xsink);

    ResolvedCallReferenceNode* released_builder = nullptr;
    ResolvedCallReferenceNode* released_build_cap = nullptr;
    ValueHolder rv_holder(xsink);
    {
        SafeLocker sl(&l);
        while (true) {
            std::shared_ptr<QoreLazySharedEntry> entry;
            auto i = entries.find(kstr);
            if (i != entries.end()) {
                entry = i->second;
            } else {
                if (max_size > 0 && static_cast<int64>(entries.size()) >= max_size) {
                    xsink->raiseException("SHARED-INIT-ERROR", "cannot build %s: the map already holds its maximum of "
                        "%lld values", what.c_str(), max_size);
                    return QoreValue();
                }
                try {
                    entry = std::make_shared<QoreLazySharedEntry>();
                    entry->key = kstr;
                    entries[kstr] = entry;
                } catch (std::bad_alloc&) {
                    xsink->outOfMemory();
                    return QoreValue();
                }
            }
            QoreValue rv;
            int rc = getIntern(sl, entry, *args, timeout_ms, what.c_str(), rv,
                released_builder, released_build_cap, xsink);
            if (rc < 0) {
                return QoreValue();
            }
            if (rc > 0) {
                rv_holder = rv;
                break;
            }
        }
    }
    // Release builder references outside l if max_size was reached
    if (released_build_cap) {
        released_build_cap->deref(xsink);
    }
    if (released_builder) {
        released_builder->deref(xsink);
    }
    return *xsink ? QoreValue() : rv_holder.release();
}

void QoreLazySharedMap::buildFailed(const std::shared_ptr<QoreLazySharedEntry>& entry) {
    // a key whose build fails leaves no entry, so that keys that callers give cannot make the map grow; removed by key,
    // and only if the entry is still the one of the key and is neither built nor actively being built by another thread
    // (e.g., after a fork or a kept-failure rejection while another thread builds)
    if (entry->built || entry->builder_tid.load(std::memory_order_relaxed) != 0) {
        return;
    }
    auto i = entries.find(entry->key);
    if (i != entries.end() && i->second == entry) {
        entries.erase(i);
    }
}

bool QoreLazySharedMap::isBuilt(const QoreStringNode* key, ExceptionSink* xsink) const {
    TempEncodingHelper k(key, QCS_UTF8, xsink);
    if (*xsink) {
        return false;
    }
    AutoLocker al(l);
    auto i = entries.find(std::string(k->c_str(), k->size()));
    return i != entries.end() && i->second->built;
}

int64 QoreLazySharedMap::size() const {
    AutoLocker al(l);
    return entries.size();
}

void QoreLazySharedMap::cleanup(ExceptionSink* xsink) {
    for (auto& i : entries) {
        i.second->value.discard(xsink);
        i.second->value = QoreValue();
    }
    entries.clear();
    QoreLazySharedBase::cleanup(xsink);
}

QoreListNode* QoreLazySharedBase::getValuesForCheck() const {
    // the lock is taken blocking also by a walk whose thread holds the lock of an object (an lvalue write of a
    // registered object, qore#7882): it is held only briefly, while no builder runs, no value is released and no lock of
    // an object is waited for (the builder runs, and a value that is not published is released, with it released)
    try {
        ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), nullptr);
        AutoLocker al(l);
        // the builder runs for whoever builds the value
        if (builder) {
            rv->push(builder->refSelf(), nullptr);
        }
        addValuesForCheck(**rv);
        return rv.release();
    } catch (std::bad_alloc&) {
        return nullptr;
    }
}

QoreListNode* qore_lazy_shared_check_values(AbstractPrivateData* pd) {
    return static_cast<QoreLazySharedBase*>(pd)->getValuesForCheck();
}
