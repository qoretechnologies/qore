/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    ProgramThreadHub.cpp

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
#include "qore/intern/ProgramThreadHub.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/QoreException.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/QoreValueExceptionOps.h"
#include "qore/intern/QoreThreadList.h"
#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/qore_program_private.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <utility>
#ifdef DEBUG
#include <condition_variable>
#include <mutex>
#endif

const TypedHashDecl* hashdeclProgramThreadEventOptions = nullptr;
const TypedHashDecl* hashdeclProgramThreadInfo = nullptr;
const TypedHashDecl* hashdeclProgramThreadSubscription = nullptr;
const TypedHashDecl* hashdeclProgramThreadEvent = nullptr;

namespace {
//! the last background thread ID handed out
std::atomic<int64> program_thread_id_counter{0};

//! the last subscription ID handed out; subscription IDs are unique in the process
std::atomic<int64> program_thread_sub_id_counter{0};

//! returns the current wall-clock time in microseconds since the epoch
int64 pth_epoch_us() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

//! returns a date in the given time zone for a wall-clock time in microseconds since the epoch
DateTimeNode* pth_make_date(const AbstractQoreZoneInfo* zone, int64 us) {
    int64 secs = us / 1000000;
    int64 rem = us % 1000000;
    if (rem < 0) {
        rem += 1000000;
        --secs;
    }
    return DateTimeNode::makeAbsolute(zone, secs, static_cast<int>(rem));
}
}

const char* program_thread_outcome_name(ProgramThreadOutcome outcome) {
    switch (outcome) {
        case ProgramThreadOutcome::COMPLETED: return "COMPLETED";
        case ProgramThreadOutcome::EXCEPTION: return "EXCEPTION";
        case ProgramThreadOutcome::CANCELLED: return "CANCELLED";
        case ProgramThreadOutcome::INTERRUPTED: return "INTERRUPTED";
        case ProgramThreadOutcome::EXITED: return "EXITED";
        case ProgramThreadOutcome::START_FAILED: return "START_FAILED";
    }
    assert(false);
    return "EXCEPTION";
}

ProgramThreadOutcome program_thread_get_outcome(const ExceptionSink& xsink, bool entered) {
    if (!entered) {
        return ProgramThreadOutcome::START_FAILED;
    }
    // the first exception is the one that ended the thread's code; any others were raised while it propagated
    ExceptionSink& sink = const_cast<ExceptionSink&>(xsink);
    QoreException* e = qore_exception_sink_ops(sink).getException();
    if (!e) {
        return xsink.isThreadExit() ? ProgramThreadOutcome::EXITED : ProgramThreadOutcome::COMPLETED;
    }
    // the error code can be an inline short string, which has no node (issue #7038)
    QoreStringDataHelper err(sink.getExceptionErr());
    if (err == "THREAD-CANCELLED") {
        return ProgramThreadOutcome::CANCELLED;
    }
    // the Program was interrupted, or a sandbox ended the thread for reaching a limit
    if (err == "PROGRAM-INTERRUPTED" || err == "SANDBOX-TIMEOUT" || err == "SANDBOX-MEMORY-LIMIT") {
        return ProgramThreadOutcome::INTERRUPTED;
    }
    return ProgramThreadOutcome::EXCEPTION;
}

int64 program_thread_new_id() {
    return program_thread_id_counter.fetch_add(1, std::memory_order_relaxed) + 1;
}

int64 program_thread_count_exceptions(ExceptionSink& xsink) {
    int64 rv = 0;
    for (QoreException* e = qore_exception_sink_ops(xsink).getException(); e; e = e->next) {
        ++rv;
    }
    return rv;
}

//! returns the hash<ExceptionInfo> of a lifecycle event for an exception, as the code with \a view sees it
/** @throw std::bad_alloc if memory cannot be allocated
*/
static QoreHashNode* pth_event_error_hash(const QoreException& e, const QoreReceiverLocationView& view) {
    // the values can hold the last references to objects: the argument given to restricted code can have copies of
    // lists and hashes whose owner has replaced an object meanwhile; an exception of its destructor is reported
    ExceptionSink xsink;
    ReferenceHolder<QoreHashNode> h(e.makeExceptionObjectWithoutChainForReceiver(view), &xsink);
    for (const char* key : {"err", "desc", "arg"}) {
        // an opaque reference to an object needs no garbage-collection scan, but holds the object as well
        if (qore_return_release_observable(h->getKeyValue(key))) {
            h->setKeyValue(key, QoreValue(), &xsink);
        }
    }
    return h.release();
}

void ProgramThreadHub::makeEventError(ExceptionSink& xsink, int64 index, ProgramThreadEventError& rv) const {
    assert(rv.empty());
    QoreException* e = qore_exception_sink_ops(xsink).getException();
    for (int64 i = 0; e && i < index; ++i) {
        e = e->next;
    }
    if (!e) {
        return;
    }
    // the views of the subscriptions that take FINISHED events; the exception is converted without the hub's lock,
    // a leaf lock, as the conversion looks up Programs
    std::vector<std::shared_ptr<const QoreReceiverLocationView>> views;
    {
        AutoLocker al(lck);
        for (const Subscription& sub : subs) {
            if (sub.events & QORE_PTE_FINISHED) {
                // set when it subscribed, always
                assert(sub.view);
                views.push_back(sub.view);
            }
        }
    }
    rv.by_view.reserve(views.size());
    for (auto& v : views) {
        // once for each distinct view: subscriptions that see the same locations share the hash
        QoreHashNode* h = nullptr;
        for (const auto& i : rv.by_view) {
            if (*i.first == *v) {
                h = i.second->hashRefSelf();
                break;
            }
        }
        if (!h) {
            h = pth_event_error_hash(*e, *v);
        }
        // no allocation: the capacity is reserved
        rv.by_view.emplace_back(std::move(v), h);
    }
    // a subscription made from now on sees no location of any code, and no host path in the text of trusted code
    // (fails closed)
    rv.fallback = pth_event_error_hash(*e, QoreReceiverLocationView::unknownReceiver());
}

ProgramThreadHub::ProgramThreadHub(qore_program_id_t pgm_id) : pgm_id(pgm_id) {
}

std::mutex& ProgramThreadHub::recordLock() const {
    return qore_program_private_base::recordLock(this);
}

ProgramThreadHub::~ProgramThreadHub() {
    // a hub is deleted when the Program and every thread that published to it have released it; a Program that was
    // never closed (released without being torn down) still has its subscriptions
    if (!subs.empty()) {
        ExceptionSink xsink;
        releaseQueues(subs, &xsink);
        xsink.handleExceptions();
    }
}

void ProgramThreadHub::deref() {
    if (refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        delete this;
    }
}

void ProgramThreadHub::releaseQueues(sub_list_t& released, ExceptionSink* xsink) {
    for (Subscription& sub : released) {
        sub.queue->deref(xsink);
    }
    released.clear();
}

QoreHashNode* ProgramThreadHub::makeThreadEvent(const char* event, const ThreadRecord& rec) const {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclProgramThreadEvent, nullptr), nullptr);
    qore_hash_private* ph = qore_hash_private::get(**h);
    ph->setKeyValueIntern("program_id", static_cast<int64>(pgm_id));
    ph->setKeyValueIntern("event", new QoreStringNode(event));
    ph->setKeyValueIntern("tid", static_cast<int64>(rec.tid));
    ph->setKeyValueIntern("thread_id", rec.id.thread_id);
    ph->setKeyValueIntern("parent_tid", static_cast<int64>(rec.id.parent_tid));
    ph->setKeyValueIntern("parent_thread_id", rec.id.parent_thread_id);
    ph->setKeyValueIntern("name", new QoreStringNode(rec.name));
    ph->setKeyValueIntern("start", pth_make_date(rec.zone, rec.start_epoch_us));
    return h.release();
}

void ProgramThreadHub::publishIntern(int64 event_bit, QoreHashNode* event, uint64_t gen,
        const ProgramThreadEventError* error, const ProgramThreadEventError* cleanup_error) {
    qore_hash_private* ph = qore_hash_private::get(*event);
    ph->setKeyValueIntern("seq", ++seq);
    for (Subscription& sub : subs) {
        if (!(sub.events & event_bit)) {
            continue;
        }
        if (event_bit == QORE_PTE_ACTIVITY) {
            // the subscription's snapshot already has this state
            if (gen <= sub.activity_gen) {
                continue;
            }
            sub.activity_gen = gen;
        }
        // held until it is pushed: memory that cannot be allocated for a member (std::bad_alloc) frees it (qore#8772)
        ReferenceHolder<QoreHashNode> h(event->copy(), nullptr);
        qore_hash_private::get(**h)->setKeyValueIntern("subscription_id", sub.id);
        // the errors as the subscriber sees them (qore#9255)
        if (error && !error->empty()) {
            qore_hash_private::get(**h)->setKeyValueIntern("error", error->get(sub.view.get())->hashRefSelf());
        }
        if (cleanup_error && !cleanup_error->empty()) {
            qore_hash_private::get(**h)->setKeyValueIntern("cleanup_error",
                cleanup_error->get(sub.view.get())->hashRefSelf());
        }
        // the queue has no maximum size, so this never blocks; it takes the reference, and releases it if the queue
        // is in an error state, which runs no Qore code, as the event refers to no objects or code
        sub.queue->pushAndTakeRef(h.release());
    }
}

void ProgramThreadHub::publishClosedIntern(sub_list_t& released) {
    assert(closed && !close_published && threads.empty());
    QORE_DBG_RECORD_CHANGE(QPRS_HUB_CLOSING, dbg_pgm);
    // set only once the subscriptions have been removed: the child of a fork() made before closes the hub itself (see
    // forkChild())
    // the hub is closed also when the event cannot be built (std::bad_alloc), which is rethrown then (qore#8772)
    try {
        if (!subs.empty()) {
            ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclProgramThreadEvent, nullptr), nullptr);
            qore_hash_private* ph = qore_hash_private::get(**h);
            ph->setKeyValueIntern("program_id", static_cast<int64>(pgm_id));
            ph->setKeyValueIntern("event", new QoreStringNode("CLOSED"));
            ph->setKeyValueIntern("running", static_cast<int64>(0));
            publishIntern(QORE_PTE_CLOSED, *h);
        }
    } catch (const std::bad_alloc&) {
        removeSubscriptionsIntern(released);
        close_published = true;
        throw;
    }
    removeSubscriptionsIntern(released);
    close_published = true;
}

void ProgramThreadHub::removeSubscriptionsIntern(sub_list_t& released) {
    // only the interest of the subscriptions removed: a subscription being made has added its interest, and removes
    // it when it finds the hub closed
    int removed = 0;
    for (const Subscription& sub : subs) {
        if (sub.events & QORE_PTE_ACTIVITY) {
            ++removed;
        }
    }
    {
        std::lock_guard<std::mutex> rl(recordLock());
        released.swap(subs);
    }
    if (removed) {
        activity_subs.fetch_sub(removed, std::memory_order_seq_cst);
    }
}

void ProgramThreadHub::threadStarted(int tid, const ProgramThreadIdentity& id) {
    ThreadRecord rec;
    rec.tid = tid;
    rec.id = id;
#ifdef QORE_HAVE_THREAD_NAME
    {
        QoreString name;
        q_get_thread_name(name);
        rec.name = name.c_str();
    }
#endif
    // the time zone of the Program that the thread runs in, which the thread's dates use
    rec.zone = currentTZ();
    rec.start_epoch_us = pth_epoch_us();
    rec.start_mono_us = q_clock_getmicros_monotonic();

    // built before the lock and released after it
    ReferenceHolder<QoreHashNode> event(makeThreadEvent("STARTED", rec), nullptr);
    // the entry is allocated before the locks as well
    thread_map_t entry;
    entry.insert(thread_map_t::value_type(id.thread_id, std::move(rec)));

    AutoLocker al(lck);
    assert(threads.find(id.thread_id) == threads.end());
    entry.begin()->second.start_order = ++start_counter;
    {
        std::lock_guard<std::mutex> rl(recordLock());
        QORE_DBG_RECORD_CHANGE(QPRS_HUB_THREAD_STARTED, dbg_pgm);
        threads.insert(entry.extract(entry.begin()));
    }
    qore_hash_private::get(**event)->setKeyValueIntern("running", static_cast<int64>(threads.size()));
    publishIntern(QORE_PTE_STARTED, *event);
}

void ProgramThreadHub::cancelRequested(int64 thread_id, uint64_t gen, const char* reason) {
    ReferenceHolder<QoreHashNode> event(nullptr);
    // the entry is allocated before the locks
    std::set<uint64_t> entry{gen};
    {
        AutoLocker al(lck);
        thread_map_t::iterator i = threads.find(thread_id);
        // the thread has already published FINISHED
        if (i == threads.end()) {
            return;
        }
        // the claim has been published by the canceller or by the thread
        if (i->second.cancel_gens.find(gen) != i->second.cancel_gens.end()) {
            return;
        }
        i->second.cancel_requested = true;
        event = makeThreadEvent("CANCEL_REQUESTED", i->second);
        qore_hash_private* ph = qore_hash_private::get(**event);
        ph->setKeyValueIntern("running", static_cast<int64>(threads.size()));
        if (reason) {
            ph->setKeyValueIntern("cancel_reason", new QoreStringNode(reason));
        }
        QORE_DBG_RECORD_CHANGE(QPRS_HUB_CANCEL_PUBLISHING, dbg_pgm);
        publishIntern(QORE_PTE_CANCEL_REQUESTED, *event);
        // recorded only once it has been published: the child of a fork() made before by the thread itself publishes the
        // claim when the code of the thread ends; a subscription can get the event twice then, but never not at all
        std::lock_guard<std::mutex> rl(recordLock());
        QORE_DBG_RECORD_CHANGE(QPRS_HUB_THREAD_CANCELLED, dbg_pgm);
        i->second.cancel_gens.insert(entry.extract(entry.begin()));
    }
}

void ProgramThreadHub::cancelClaimReleased(int64 thread_id, uint64_t gen) {
    AutoLocker al(lck);
    thread_map_t::iterator i = threads.find(thread_id);
    if (i != threads.end()) {
        std::lock_guard<std::mutex> rl(recordLock());
        i->second.cancel_gens.erase(gen);
    }
}

#ifdef DEBUG
int64 ProgramThreadHub::getCancelGenerationCount(int64 thread_id) const {
    AutoLocker al(lck);
    thread_map_t::const_iterator i = threads.find(thread_id);
    return i == threads.end() ? -1 : static_cast<int64>(i->second.cancel_gens.size());
}
#endif

#ifdef DEBUG
namespace {
//! the allocation failure armed for the next call of ProgramThreadHub::threadFinished() (qore#8772)
struct QoreDbgThreadFinishedFailure {
    std::mutex m;
    std::condition_variable cv;
    //! the allocation that fails; 0: none
    int64 n = 0;
    //! the kind of allocation counted, as for dbg_fail_allocation()
    int64 kind = 0;
    //! the number of armed calls that have returned
    int64 done = 0;
    //! the error of the last armed call, or empty if it raised none
    std::string error;
};

QoreDbgThreadFinishedFailure& qore_dbg_thread_finished_failure() {
    // not destroyed: threads can end while static objects are destroyed
    static QoreDbgThreadFinishedFailure* f = new QoreDbgThreadFinishedFailure;
    return *f;
}

//! arms the failure for the call of ProgramThreadHub::threadFinished() in its scope, if one is armed, in the ending
//! thread, and disarms it and counts the call when the call returns
class QoreDbgThreadFinishedScope {
public:
    QoreDbgThreadFinishedScope() {
        QoreDbgThreadFinishedFailure& f = qore_dbg_thread_finished_failure();
        int64 n;
        int64 kind;
        {
            std::lock_guard<std::mutex> lg(f.m);
            n = f.n;
            kind = f.kind;
            f.n = 0;
        }
        if (!n) {
            return;
        }
        {
            std::lock_guard<std::mutex> lg(f.m);
            f.error.clear();
        }
        armed = true;
        if (kind < 0) {
            qore_dbg_fail_hash_member(n);
        } else {
            qore_dbg_fail_allocation(n, static_cast<size_t>(kind));
        }
    }

    ~QoreDbgThreadFinishedScope() {
        if (!armed) {
            return;
        }
        qore_dbg_fail_hash_member(0);
        qore_dbg_fail_allocation(0, 0);
        QoreDbgThreadFinishedFailure& f = qore_dbg_thread_finished_failure();
        std::lock_guard<std::mutex> lg(f.m);
        ++f.done;
        f.cv.notify_all();
    }

    //! records the error of an armed call instead of letting the caller report it; returns true if it was recorded
    bool record(ExceptionSink& xsink) {
        if (!armed || !xsink) {
            return false;
        }
        QoreStringValueHelper err(xsink.getExceptionErr());
        {
            QoreDbgThreadFinishedFailure& f = qore_dbg_thread_finished_failure();
            std::lock_guard<std::mutex> lg(f.m);
            f.error = err->c_str();
        }
        xsink.clear();
        return true;
    }

    QoreDbgThreadFinishedScope(const QoreDbgThreadFinishedScope&) = delete;
    QoreDbgThreadFinishedScope& operator=(const QoreDbgThreadFinishedScope&) = delete;

private:
    bool armed = false;
};
}

int64 qore_dbg_fail_next_thread_finished(int64 n, int64 kind) {
    QoreDbgThreadFinishedFailure& f = qore_dbg_thread_finished_failure();
    std::lock_guard<std::mutex> lg(f.m);
    f.n = n > 0 ? n : 0;
    f.kind = kind;
    return f.done;
}

bool qore_dbg_wait_thread_finished(int64 done, int64 timeout_ms) {
    QoreDbgThreadFinishedFailure& f = qore_dbg_thread_finished_failure();
    std::unique_lock<std::mutex> ul(f.m);
    return f.cv.wait_for(ul, std::chrono::milliseconds(timeout_ms), [&f, done] () { return f.done > done; });
}

std::string qore_dbg_thread_finished_error() {
    QoreDbgThreadFinishedFailure& f = qore_dbg_thread_finished_failure();
    std::lock_guard<std::mutex> lg(f.m);
    return f.error;
}
#endif

void ProgramThreadHub::threadFinished(int64 thread_id, ProgramThreadOutcome outcome,
        const ProgramThreadEventError& error, int64 exception_count, const ProgramThreadEventError& cleanup_error) {
#ifdef DEBUG
    QoreDbgThreadFinishedScope dbg_scope;
#endif
    int64 end_epoch_us = pth_epoch_us();
    int64 end_mono_us = q_clock_getmicros_monotonic();
    // the thread is removed, and the hub closed, also when an event cannot be built (std::bad_alloc); the failure is
    // then reported as the thread's own exceptions are (qore#8772)
    bool event_failed = false;
    // the thread's current name, or empty if it has none, when the event has the name that the thread had when it
    // started; a name that cannot be read (std::bad_alloc) fails the event
    std::string name;
#ifdef QORE_HAVE_THREAD_NAME
    try {
        QoreString thread_name;
        q_get_thread_name(thread_name);
        name = thread_name.c_str();
    } catch (const std::bad_alloc&) {
        event_failed = true;
    }
#endif

    ReferenceHolder<QoreHashNode> event(nullptr);
    sub_list_t released;
    // the record of the thread, freed after the locks
    thread_map_t::node_type ended;
    {
        AutoLocker al(lck);
        thread_map_t::iterator i = threads.find(thread_id);
        assert(i != threads.end());
        if (i == threads.end()) {
            return;
        }
        const AbstractQoreZoneInfo* zone = i->second.zone;
        int64 duration_us = end_mono_us - i->second.start_mono_us;
        if (!event_failed) {
            try {
                if (!name.empty()) {
                    std::lock_guard<std::mutex> rl(recordLock());
                    i->second.name.swap(name);
                }
                event = makeThreadEvent("FINISHED", i->second);
            } catch (const std::bad_alloc&) {
                event_failed = true;
            }
        }
        {
            std::lock_guard<std::mutex> rl(recordLock());
            QORE_DBG_RECORD_CHANGE(QPRS_HUB_THREAD_ENDED, dbg_pgm);
            ended = threads.extract(i);
        }

        if (event) {
            try {
                qore_hash_private* ph = qore_hash_private::get(**event);
                ph->setKeyValueIntern("running", static_cast<int64>(threads.size()));
                ph->setKeyValueIntern("end", pth_make_date(zone, end_epoch_us));
                ph->setKeyValueIntern("duration_us", duration_us < 0 ? 0 : duration_us);
                ph->setKeyValueIntern("outcome", new QoreStringNode(program_thread_outcome_name(outcome)));
                ph->setKeyValueIntern("exception_count", exception_count);
                // each subscription's copy gets the errors as it sees them (qore#9255)
                publishIntern(QORE_PTE_FINISHED, *event, 0, &error, &cleanup_error);
            } catch (const std::bad_alloc&) {
                event_failed = true;
            }
        }

        // the last thread of a Program being destroyed closes the hub
        if (closed && !close_published && threads.empty()) {
            try {
                publishClosedIntern(released);
            } catch (const std::bad_alloc&) {
                event_failed = true;
            }
        }
    }
    if (!released.empty() || event_failed) {
        ExceptionSink xsink;
        if (event_failed) {
            qore_raise_allocation_failure(&xsink, "an event of a Program's threads");
        }
        releaseQueues(released, &xsink);
#ifdef DEBUG
        // a call armed by a test records its error for the test instead of reporting it (qore#8772)
        if (dbg_scope.record(xsink)) {
            return;
        }
#endif
        // releasing a queue can run the destructors of values that its consumer pushed to it; their exceptions are
        // reported as the thread's own exceptions are, and do not affect the Program
        xsink.handleExceptions();
    }
}

void ProgramThreadHub::activityChanged(uint64_t gen, bool idle) {
    ReferenceHolder<QoreHashNode> event(nullptr);
    {
        AutoLocker al(lck);
        // a later transition has already been published: this one arrived out of order
        if (gen <= activity_gen) {
            return;
        }
        activity_gen = gen;
        activity_idle = idle;
        if (subs.empty()) {
            return;
        }
        event = new QoreHashNode(hashdeclProgramThreadEvent, nullptr);
        qore_hash_private* ph = qore_hash_private::get(**event);
        ph->setKeyValueIntern("program_id", static_cast<int64>(pgm_id));
        ph->setKeyValueIntern("event", new QoreStringNode("ACTIVITY"));
        ph->setKeyValueIntern("running", static_cast<int64>(threads.size()));
        ph->setKeyValueIntern("idle", idle);
        publishIntern(QORE_PTE_ACTIVITY, *event, gen);
    }
}

void ProgramThreadHub::addActivityInterest() {
    activity_subs.fetch_add(1, std::memory_order_seq_cst);
}

void ProgramThreadHub::removeActivityInterest() {
    int prev = activity_subs.fetch_sub(1, std::memory_order_seq_cst);
    assert(prev > 0);
    (void)prev;
}

QoreHashNode* ProgramThreadHub::subscribe(Queue* queue, int64 events, uint64_t gen, bool idle,
        ExceptionSink* xsink) {
    // the activity interest was added by the caller before it read the activity state
    bool activity = events & QORE_PTE_ACTIVITY;
    if (queue->getMax() != -1) {
        xsink->raiseException("PROGRAM-THREAD-EVENT-ERROR", "the Queue object passed has a maximum size of " QLLD
            " entr%s; a Queue object with no maximum size is required, so that publishing an event never blocks",
            static_cast<int64>(queue->getMax()), queue->getMax() == 1 ? "y" : "ies");
        if (activity) {
            removeActivityInterest();
        }
        queue->deref(xsink);
        return nullptr;
    }

    // the view of the subscribing code, for which the errors of its events are made (qore#9255)
    std::shared_ptr<const QoreReceiverLocationView> view;
    try {
        auto v = std::make_shared<QoreReceiverLocationView>();
        v->capture();
        view = std::move(v);
    } catch (const std::bad_alloc&) {
        qore_raise_allocation_failure(xsink, "Program::subscribeThreadEvents()");
        if (activity) {
            removeActivityInterest();
        }
        queue->deref(xsink);
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclProgramThreadSubscription, nullptr), xsink);
    ReferenceHolder<QoreListNode> l(new QoreListNode(hashdeclProgramThreadInfo->getTypeInfo()), xsink);

    {
        AutoLocker al(lck);
        if (!closed) {
            // the activity state read by the caller can be newer than the last one published, whose transition is
            // then published later: the subscription records it, so that it is not delivered the transition that
            // its snapshot already has, while the other subscriptions are
            uint64_t sub_gen = activity_gen;
            if (gen > activity_gen) {
                sub_gen = gen;
            } else {
                idle = activity_idle;
            }

            int64 id = program_thread_sub_id_counter.fetch_add(1, std::memory_order_relaxed) + 1;
            {
                std::lock_guard<std::mutex> rl(recordLock());
                QORE_DBG_RECORD_CHANGE(QPRS_HUB_SUBSCRIBED, dbg_pgm);
                subs.push_back(Subscription{id, queue, events, sub_gen, std::move(view)});
            }

            // in the order the threads started: thread IDs are given by the starting threads, which can start
            // them in another order
            std::vector<const ThreadRecord*> ordered;
            ordered.reserve(threads.size());
            for (auto& i : threads) {
                ordered.push_back(&i.second);
            }
            std::sort(ordered.begin(), ordered.end(), [](const ThreadRecord* a, const ThreadRecord* b) {
                return a->start_order < b->start_order;
            });
            for (const ThreadRecord* recp : ordered) {
                const ThreadRecord& rec = *recp;
                ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclProgramThreadInfo, nullptr), nullptr);
                qore_hash_private* ph = qore_hash_private::get(**h);
                ph->setKeyValueIntern("tid", static_cast<int64>(rec.tid));
                ph->setKeyValueIntern("thread_id", rec.id.thread_id);
                ph->setKeyValueIntern("parent_tid", static_cast<int64>(rec.id.parent_tid));
                ph->setKeyValueIntern("parent_thread_id", rec.id.parent_thread_id);
                ph->setKeyValueIntern("name", new QoreStringNode(rec.name));
                ph->setKeyValueIntern("start", pth_make_date(rec.zone, rec.start_epoch_us));
                ph->setKeyValueIntern("cancel_requested", rec.cancel_requested);
                l->push(h.release(), nullptr);
            }

            qore_hash_private* ph = qore_hash_private::get(**rv);
            ph->setKeyValueIntern("id", id);
            ph->setKeyValueIntern("program_id", static_cast<int64>(pgm_id));
            ph->setKeyValueIntern("seq", seq);
            ph->setKeyValueIntern("idle", idle);
            ph->setKeyValueIntern("threads", l.release());
            return rv.release();
        }
    }

    xsink->raiseException("PROGRAM-THREAD-EVENT-ERROR", "the Program is being destroyed; its threads can no longer "
        "be observed");
    if (activity) {
        removeActivityInterest();
    }
    queue->deref(xsink);
    return nullptr;
}

bool ProgramThreadHub::unsubscribe(int64 id, ExceptionSink* xsink) {
    sub_list_t released;
    {
        AutoLocker al(lck);
        for (sub_list_t::iterator i = subs.begin(), e = subs.end(); i != e; ++i) {
            if (i->id == id) {
                if (i->events & QORE_PTE_ACTIVITY) {
                    removeActivityInterest();
                    QORE_DBG_RECORD_CHANGE(QPRS_HUB_INTEREST_REMOVED, dbg_pgm);
                }
                released.push_back(*i);
                std::lock_guard<std::mutex> rl(recordLock());
                QORE_DBG_RECORD_CHANGE(QPRS_HUB_UNSUBSCRIBED, dbg_pgm);
                subs.erase(i);
                break;
            }
        }
    }
    if (released.empty()) {
        return false;
    }
    releaseQueues(released, xsink);
    return true;
}

void ProgramThreadHub::close(ExceptionSink* xsink) {
    sub_list_t released;
    bool event_failed = false;
    {
        AutoLocker al(lck);
        if (closed) {
            return;
        }
        closed = true;
        // threads that have left the Program but have not published FINISHED yet close the hub when the last one
        // has
        if (threads.empty()) {
            try {
                publishClosedIntern(released);
            } catch (const std::bad_alloc&) {
                // the hub is closed; the event could not be built (qore#8772)
                event_failed = true;
            }
        }
    }
    releaseQueues(released, xsink);
    if (event_failed) {
        qore_raise_allocation_failure(xsink, "the CLOSED event of a Program's threads");
    }
}

size_t ProgramThreadHub::getRunningCount() const {
    AutoLocker al(lck);
    return threads.size();
}

void ProgramThreadHub::forkChild(int tid, uint64_t gen, bool idle) {
    // the lock may have been held by a thread of the parent; the records are consistent, as fork() waited for every
    // change of them in progress (see recordLock())
    lck.reinitAfterFork();
    int dropped = 0;
    for (thread_map_t::iterator i = threads.begin(); i != threads.end();) {
        if (i->second.tid == tid) {
            ++i;
            continue;
        }
        i = threads.erase(i);
        ++dropped;
    }
    // each thread held a reference to the hub; the Program holds one as well, so the hub is not deleted here
    if (dropped) {
        int prev = refs.fetch_sub(dropped, std::memory_order_acq_rel);
        assert(prev > dropped);
        (void)prev;
    }
    activity_gen = gen;
    activity_idle = idle;
    // a thread of the parent that was making or removing a subscription could have changed the interest without the
    // subscriptions, or the other way round; the child has the interest of the subscriptions that it has
    int activity = 0;
    for (const Subscription& sub : subs) {
        if (sub.events & QORE_PTE_ACTIVITY) {
            ++activity;
        }
    }
    activity_subs.store(activity, std::memory_order_seq_cst);

    // a Program being destroyed whose remaining threads did not exist in the child is closed now, also if a thread of
    // the parent was closing it and had not finished: a subscription can get CLOSED twice then, but never not at all
    sub_list_t released;
    bool event_failed = false;
    if (closed && !close_published && threads.empty()) {
        try {
            publishClosedIntern(released);
        } catch (const std::bad_alloc&) {
            // the hub is closed; the event could not be built (qore#8772)
            event_failed = true;
        }
    }
    if (!released.empty() || event_failed) {
        ExceptionSink xsink;
        if (event_failed) {
            qore_raise_allocation_failure(&xsink, "the CLOSED event of a Program's threads");
        }
        releaseQueues(released, &xsink);
        xsink.handleExceptions();
    }
}
