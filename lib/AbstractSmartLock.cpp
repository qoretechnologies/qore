/*
    AbstractSmartLock.cpp

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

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
#include "qore/intern/QoreNeverDestroyed.h"
#include <qore/AbstractSmartLock.h>
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/VLock.h"
#ifdef DEBUG
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/QoreThreadList.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/ql_debug.h"

#include <sys/wait.h>
#include <unistd.h>

#include <condition_variable>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <unordered_map>

namespace {
//! debug builds only: where the Qore code that holds a smart lock exclusively took it
/** The file name is copied: the location belongs to the Program of the code that took the lock, which can be deleted
    while the lock is still held
*/
struct qore_smart_lock_site {
    std::string file;
    int line = 0;
    //! the Programs of the frame that took the lock, which decide which code the error names the site to (qore#9255)
    QoreCallStackFramePids pids;
};

//! debug builds only: the site of each smart lock that is held exclusively, which the error of a lock deleted while
//! another thread holds it names
struct qore_smart_lock_site_table {
    std::unordered_map<const AbstractSmartLock*, qore_smart_lock_site> sites;
    //! the table abandoned before this one in a child process created with fork() (see
    //! QoreSmartLockSitesForkHandler), which this one keeps reachable
    qore_smart_lock_site_table* abandoned = nullptr;
};

//! the table of the sites
/** Allocated under qore_smart_lock_sites_lock when the first site is recorded and never freed, as code run by static
    destructors and atexit handlers can still take and release locks; if it cannot be allocated, no site is recorded.
*/
qore_smart_lock_site_table* qore_smart_lock_sites = nullptr;

//! the last table that a child process created with fork() abandoned, with the tables abandoned before it (by the
//! processes that it descends from); kept reachable, not freed, as they can be inconsistent
qore_smart_lock_site_table* qore_smart_lock_sites_abandoned = nullptr;

//! a std::mutex that is never destroyed: code run by static destructors and atexit handlers can still take and
//! release locks (the destructor of std::mutex destroys the mutex with libc++); it is constant-initialized
union qore_smart_lock_sites_mutex {
    std::mutex m;

    constexpr qore_smart_lock_sites_mutex() : m() {
    }

    ~qore_smart_lock_sites_mutex() {
    }
};

//! the lock of qore_smart_lock_sites, which every exclusive grab and release of a smart lock takes in a debug build
constinit qore_smart_lock_sites_mutex qore_smart_lock_sites_lock;

//! the fork handler of qore_smart_lock_sites_lock (QFLM_RESET)
/** The lock is not acquired before fork(): it is taken with the smart lock's own lock held, so a thread that waited
    for it across fork() would hold that lock at the moment of fork(), and a child that used the smart lock would wait
    for it forever.  In the child, a lock that is free was free at the moment of fork(): the table is consistent and
    kept, with the sites of the locks that the forking thread holds and of those that the parent's other threads held
    (a LOCK-ERROR in the child still names where they were taken).  A lock that is held was held by a thread that
    does not exist in the child, which could have been changing the table: the lock is created again, and the table
    is abandoned (kept reachable in qore_smart_lock_sites_abandoned); the child records the sites of the locks it
    takes from then on.
*/
class QoreSmartLockSitesForkHandler : public QoreForkStdMutex {
public:
    QoreSmartLockSitesForkHandler() : QoreForkStdMutex(qore_smart_lock_sites_lock.m, QFLR_SMART_LOCK_SITES,
            "dbg_smart_lock_sites", QFLM_RESET) {
    }

    void child() noexcept override {
        // a free lock needs nothing of QoreForkStdMutex::child(): in QFLM_RESET mode with no conditions, it only
        // creates the lock again
        if (qore_smart_lock_sites_lock.m.try_lock()) {
            qore_smart_lock_sites_lock.m.unlock();
            return;
        }
        QoreForkStdMutex::child();
        if (qore_smart_lock_sites) {
            qore_smart_lock_sites->abandoned = qore_smart_lock_sites_abandoned;
            qore_smart_lock_sites_abandoned = qore_smart_lock_sites;
            qore_smart_lock_sites = nullptr;
        }
    }
};

// never destroyed, like the lock that it handles (qore#8458)
QoreNeverDestroyed<QoreSmartLockSitesForkHandler> qore_smart_lock_sites_fork_handler;

//! records the site of a lock taken exclusively; no site is recorded if memory cannot be allocated
void qore_smart_lock_site_set(const AbstractSmartLock* l, const QoreStackLocation* w) {
    const QoreProgramLocation* loc = w ? &w->getLocation() : nullptr;
    std::lock_guard<std::mutex> guard(qore_smart_lock_sites_lock.m);
    if (!qore_smart_lock_sites) {
        qore_smart_lock_sites = new (std::nothrow) qore_smart_lock_site_table;
        if (!qore_smart_lock_sites) {
            return;
        }
    }
    try {
        qore_smart_lock_site& site = qore_smart_lock_sites->sites[l];
        const char* file = loc ? loc->getFile() : nullptr;
        site.file = file ? file : "<unknown>";
        site.line = loc ? loc->start_line : 0;
        site.pids = w ? qore_get_call_stack_frame_pids(w) : QoreCallStackFramePids();
    } catch (std::bad_alloc&) {
        qore_smart_lock_sites->sites.erase(l);
    }
}

//! removes the site of a lock that is released or deleted
void qore_smart_lock_site_clear(const AbstractSmartLock* l) {
    std::lock_guard<std::mutex> guard(qore_smart_lock_sites_lock.m);
    if (qore_smart_lock_sites) {
        qore_smart_lock_sites->sites.erase(l);
    }
}

//! returns true if a site is recorded for the lock
bool qore_smart_lock_site_has(const AbstractSmartLock* l) {
    std::lock_guard<std::mutex> guard(qore_smart_lock_sites_lock.m);
    return qore_smart_lock_sites && qore_smart_lock_sites->sites.find(l) != qore_smart_lock_sites->sites.end();
}

//! raises the error of a lock deleted while another thread holds it, with the site where it was taken if recorded
/** The exception is raised after the table's mutex is released
*/
void qore_smart_lock_site_raise(const AbstractSmartLock* l, ExceptionSink* xsink, int mtid, int tid) {
    qore_smart_lock_site site;
    bool found = false;
    {
        std::lock_guard<std::mutex> guard(qore_smart_lock_sites_lock.m);
        if (qore_smart_lock_sites) {
            auto i = qore_smart_lock_sites->sites.find(l);
            if (i != qore_smart_lock_sites->sites.end()) {
                try {
                    site = i->second;
                    found = true;
                } catch (std::bad_alloc&) {
                }
            }
        }
    }
    // the site is in the code that took the lock: it is named only to code that sees that location, as in its call
    // stack (qore#9255); an unknown site (no frame) is named to code that sees every location only
    if (found) {
        try {
            QoreCallStackLocationView view;
            found = !view.isRestricted() || view.keepLocation(site.pids);
        } catch (std::bad_alloc&) {
            found = false;
        }
    }
    if (!found) {
        xsink->raiseException("LOCK-ERROR", "TID %d deleted %s object while TID %d was holding the lock", mtid,
            l->getName(), tid);
        return;
    }
    // the file as the deleting code's call stack names it: its name only for code restricted from external
    // information (qore#7507)
    std::string file;
    try {
        file = qore_caller_msg_path(site.file.c_str());
    } catch (std::bad_alloc&) {
        xsink->raiseException("LOCK-ERROR", "TID %d deleted %s object while TID %d was holding the lock", mtid,
            l->getName(), tid);
        return;
    }
    xsink->raiseException("LOCK-ERROR", "TID %d deleted %s object while TID %d was holding the lock (taken at %s:%d)",
        mtid, l->getName(), tid, file.c_str(), site.line);
}
}

// documented in ql_debug.h
int qore_dbg_ut_fork_smart_lock_sites() {
    // only a key: no lock is used
    static char key_storage;
    const AbstractSmartLock* key = reinterpret_cast<const AbstractSmartLock*>(&key_storage);
    qore_smart_lock_site_set(key, nullptr);
    if (!qore_smart_lock_site_has(key)) {
        return 256;
    }
    // no other thread holds the table's lock: the child keeps the table, with the sites recorded in the parent
    {
        QoreUtForkPipe fpipe;
        pid_t pid = fork();
        if (!pid) {
            fpipe.childExit(qore_smart_lock_site_has(key) && !qore_smart_lock_sites_abandoned ? 0 : 1);
        }
        if (pid < 0) {
            return 128;
        }
        if (fpipe.waitChild(pid)) {
            return 512;
        }
    }
    // another thread holds the table's lock across fork(), as a thread that records a site at that moment does
    std::mutex m;
    std::condition_variable cv;
    bool held = false;
    bool release = false;
    std::thread holder([&]() {
        std::lock_guard<std::mutex> table_guard(qore_smart_lock_sites_lock.m);
        std::unique_lock<std::mutex> ul(m);
        held = true;
        cv.notify_all();
        cv.wait(ul, [&] { return release; });
    });
    {
        std::unique_lock<std::mutex> ul(m);
        cv.wait(ul, [&] { return held; });
    }
    // fork() does not wait for the holder (the prepare handler does not take the lock)
    QoreUtForkPipe fpipe;
    pid_t pid = fork();
    if (!pid) {
        int crc = 0;
        // the lock is free in the child
        if (!qore_smart_lock_sites_lock.m.try_lock()) {
            fpipe.childExit(2);
        }
        qore_smart_lock_sites_lock.m.unlock();
        // the table is abandoned: the site recorded in the parent is gone, and the table stays reachable
        if (qore_smart_lock_site_has(key)) {
            crc |= 4;
        }
        if (!qore_smart_lock_sites_abandoned) {
            crc |= 1;
        }
        // and the child records sites again
        qore_smart_lock_site_set(key, nullptr);
        if (!qore_smart_lock_site_has(key)) {
            crc |= 8;
        }
        fpipe.childExit(crc);
    }
    {
        std::lock_guard<std::mutex> lg(m);
        release = true;
        cv.notify_all();
    }
    holder.join();
    int rc = 0;
    if (pid < 0) {
        rc = 16;
    } else {
        int status = fpipe.waitChild(pid);
        rc = status >= 0 ? status : 32;
    }
    // the parent's table is unchanged
    if (!qore_smart_lock_site_has(key)) {
        rc |= 64;
    }
    qore_smart_lock_site_clear(key);
    return rc;
}
#endif

int AbstractSmartLock::cleanupImpl() {
    if (tid == q_gettid()) {
        release_and_signal();
        return -1;
    }
    return 0;
}

void AbstractSmartLock::cleanup(ExceptionSink *xsink) {
    AutoLocker al(&asl_lock);
    // in case the object was deleted in another thread, the thread resource can still be in this thread, but is no
    // longer managing a lock; only throw an exception if the lock is still held by this thread
    if (!cleanupImpl()) {
        return;
    }
    xsink->raiseException("LOCK-ERROR", "TID %d terminated while holding a %s lock; the lock will be automatically " \
        "released", q_gettid(), getName());
}

void AbstractSmartLock::mark_and_push(int mtid, VLock *nvl) {
    nvl->push(this);

    tid = mtid;
    vl = nvl;
#ifdef DEBUG
    // the location of the innermost frame of the call stack, as get_thread_call_stack() gives it: the call that takes
    // the lock, in the Program of the code that makes it; the runtime statement and location do not give it in every
    // execution mode
    const QoreStackLocation* stack_loc = get_runtime_stack_location();
    qore_smart_lock_site_set(this, stack_loc);
#endif
}

bool qore_smart_lock_ops::hasVanishedWaiters() const {
    return qore_condition_ops::isStaleImpl(&l->asl_cond);
}

bool qore_smart_lock_ops::dropVanishedWaiters() {
    if (!hasVanishedWaiters()) [[likely]] {
        return false;
    }
    l->waiting = 0;
    // the conditions can be deleted ones of the parent: they are not used
    l->cmap.clear();
    qore_condition_ops::renewImpl(&l->asl_cond);
    return true;
}

int qore_smart_lock_ops::getWaiting() const {
    AutoLocker al(&l->asl_lock);
    return hasVanishedWaiters() ? 0 : l->waiting;
}

int qore_smart_lock_ops::getConditionWaiting(QoreCondition* cond) const {
    AutoLocker al(&l->asl_lock);
    if (hasVanishedWaiters()) {
        return 0;
    }
    cond_map_t::const_iterator i = l->cmap.find(cond);
    return i != l->cmap.end() ? i->second : 0;
}

void AbstractSmartLock::signalAllImpl() {
    if (waiting && !qore_smart_lock_ops(this).dropVanishedWaiters()) {
        asl_cond.broadcast();
    }
}

void AbstractSmartLock::signalImpl() {
    if (waiting && !qore_smart_lock_ops(this).dropVanishedWaiters()) {
        asl_cond.signal();
    }
}

void AbstractSmartLock::release_and_signal() {
    vl->pop(this);
#ifdef DEBUG
    qore_smart_lock_site_clear(this);
#endif

    if (tid >= 0)
        tid = Lock_Unlocked;
    vl = 0;
    signalImpl();
}

void AbstractSmartLock::grab_intern(int mtid, VLock *nvl) {
    printd(5, "AbstractSmartLock::grab_intern() (%s) this: %p grabbed lock (nvl: %p)\n", getName(), this, nvl);
    mark_and_push(mtid, nvl);
    set_thread_resource(this);
}

void AbstractSmartLock::release_intern() {
    remove_thread_resource(this);
    release_and_signal();
}

void AbstractSmartLock::destructorImpl(ExceptionSink* xsink) {
}

void AbstractSmartLock::destructor(ExceptionSink* xsink) {
    AutoLocker al(&asl_lock);
    destructorImpl(xsink);
    if (tid >= 0) {
        // in a child process created with fork(), a thread of the parent that held the lock then does not exist: no code
        // that needs the lock is cut short by its end, and nothing could release the lock before
        bool vanished = vl->isVanished();
        vl->pop(this);

        int mtid = q_gettid();
        if (vanished) {
            // no error
        } else if (mtid == tid) {
            xsink->raiseException("LOCK-ERROR", "TID %d deleted %s object while holding the lock", mtid, getName());
            remove_thread_resource(this);
        } else {
#ifdef DEBUG
            qore_smart_lock_site_raise(this, xsink, mtid, tid);
#else
            xsink->raiseException("LOCK-ERROR", "TID %d deleted %s object while TID %d was holding the lock", mtid,
                getName(), tid);
#endif
        }

        signalAllImpl();
    }
    tid = Lock_Deleted;
#ifdef DEBUG
    qore_smart_lock_site_clear(this);
#endif
}

// grab return values:
//    0   = grabbed the lock
//    > 0 = acquired the lock recursively (was already acquired by this thread)
//    < 0 = error occured (deadlock or timeout)
/*
int AbstractSmartLock::grabIntern(ExceptionSink *xsink) {
int mtid = q_gettid();
AutoLocker al(&asl_lock);
return grabInternImpl(mtid);
}
*/

int AbstractSmartLock::grab(ExceptionSink *xsink, int64 timeout_ms) {
    int mtid = q_gettid();

    VLock *nvl = getVLock();
    AutoLocker al(&asl_lock);
    int rc = grabImpl(mtid, nvl, xsink, timeout_ms);
    if (!rc)
        grab_intern(mtid, nvl);
    return rc;
}

int AbstractSmartLock::tryGrab() {
    int mtid = q_gettid();
    VLock *nvl = getVLock();
    AutoLocker al(&asl_lock);
    int rc = tryGrabImpl(mtid, nvl);
    if (!rc)
        grab_intern(mtid, nvl);
    return rc;
}

int AbstractSmartLock::release() {
    AutoLocker al(&asl_lock);
    int rc = releaseImpl();
    if (!rc)
        release_and_signal();
    return rc;
}

int AbstractSmartLock::release(ExceptionSink *xsink) {
    AutoLocker al(&asl_lock);
    int rc = releaseImpl(xsink);
    if (!rc)
        release_intern();
    return rc;
}

int AbstractSmartLock::externWaitImpl(int mtid, QoreCondition *cond, ExceptionSink *xsink, int64 timeout_ms) {
    xsink->raiseException("WAIT-ERROR", "cannot wait on %s objects", getName());
    return -1;
}

int AbstractSmartLock::extern_wait(QoreCondition *cond, ExceptionSink *xsink, int64 timeout_ms) {
    AutoLocker al(&asl_lock);
    return externWaitImpl(q_gettid(), cond, xsink, timeout_ms);
}

int AbstractSmartLock::verify_wait_unlocked(int mtid, ExceptionSink *xsink) {
    if (tid == mtid && !qore_smart_lock_ops(this).heldByVanishedNamesake(mtid)) {
        return 0;
    }
    if (tid < 0)
        xsink->raiseException("WAIT-ERROR", "wait() called with unlocked %s argument", getName());
    else
        xsink->raiseException("WAIT-ERROR", "TID %d called wait() with %s lock argument held by TID %d", mtid,
            getName(), tid);
    return -1;
}
