/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file HttpStreamConsumeHook.h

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
*/

#ifndef _QORE_INTERN_HTTPSTREAMCONSUMEHOOK_H
#define _QORE_INTERN_HTTPSTREAMCONSUMEHOOK_H

#include "qore/intern/QoreConsumeHook.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef DEBUG
// see ql_debug.h
DLLLOCAL void qore_dbg_ws_advance_budget_waited();
#endif

//! Returns the number of the process among those that fork() made of each other; see QoreForkHandlers.h
DLLLOCAL unsigned qore_fork_get_generation();

//! Notes the process in which the accounting of stream data was made
/** The connection whose data is accounted is that of the process that made it.  In a child process created with fork(),
    a thread of the parent that was in the accounting does not exist, so its mutex may never be free and its data can be
    half changed: each function that takes the mutex returns before that if the accounting is inherited
*/
class HttpStreamAccountingProcess {
public:
    //! Returns true if a process that this one descends from made the object
    DLLLOCAL bool isInherited() const {
        return fork_generation != qore_fork_get_generation();
    }

private:
    const unsigned fork_generation = qore_fork_get_generation();
};

//! Returns the size of the response body data that a value delivered for a client stream carries
/** The values are the hashes that the client's poll operations deliver (a partial response with a \c body key, or
    the final response); anything else carries no body data.  Takes no lock.
*/
DLLLOCAL size_t qore_http_stream_value_body_size(const QoreValue& v);

//! Wakes the async I/O controller thread that serves the socket with the given hash, if it still exists
/** Can be called in every thread, also in the step of an operation: the wake is only queued.  Without memory to queue
    it, the thread runs all of its operations again (AsyncIoControllerPriv::wakeSocket()), so that no wake is lost.
*/
DLLLOCAL void qore_http_stream_wake_socket(const std::string& sock_hash) noexcept;

//! Has the async I/O controller run the operations of all sockets again, if it exists; needs no memory
/** For a caller that has no memory for the hash of its socket
*/
DLLLOCAL void qore_http_stream_wake_all_sockets() noexcept;

//! A wake of a socket that is noted with a lock held and made after the lock is released; nothing here throws
class HttpStreamPendingWake {
public:
    //! Notes the socket with the given I/O identity hash; without memory for the hash, all sockets are woken
    DLLLOCAL void set(const std::string& sock_hash) noexcept {
        try {
            hash = sock_hash;
        } catch (const std::bad_alloc&) {
            all = true;
        }
    }

    //! Makes the wake, if a socket was noted
    DLLLOCAL void wake() const noexcept {
        if (all) {
            qore_http_stream_wake_all_sockets();
        } else {
            // does nothing without a hash
            qore_http_stream_wake_socket(hash);
        }
    }

private:
    std::string hash;
    bool all = false;
};

#ifdef DEBUG
//! Adds bytes reported as consumed after their session was gone to the debug accounting
DLLLOCAL void qore_http_stream_credit_orphaned(size_t bytes);
#endif

//! Wakes the I/O thread of a connection when a stream queue that was full has room again (issue #5859)
/** The I/O thread drains a stream into a registered queue without waiting: when a bounded queue is full, the data
    stays in the stream, and this listener has the I/O thread drain it again once the queue has room.
*/
class HttpStreamQueueRoomListener : public QoreQueueRoomListener {
public:
    /** @param route_key the socket's I/O identity hash, to wake the I/O thread with
        @param room if set, set before the wake-up, for a drain that can be skipped and is repeated when it is set
    */
    DLLLOCAL HttpStreamQueueRoomListener(std::string route_key, std::shared_ptr<std::atomic<bool>> room = nullptr)
            : route_key(std::move(route_key)), room(std::move(room)) {
    }

    //! Never throws
    DLLLOCAL void roomAvailable() override {
        if (room) {
            room->store(true, std::memory_order_seq_cst);
        }
        qore_http_stream_wake_socket(route_key);
    }

private:
    std::string route_key;
    std::shared_ptr<std::atomic<bool>> room;
};

//! Defers the wake-ups that stream credit asks for while a session's lock is held on this thread
/** A grant of stream credit wakes the I/O thread of the socket (qore_http_stream_wake_socket()), which takes the
    controller's locks; that must not happen with a session's lock held.  An HTTP/3 server feeds the WebSocket frame
    state of a stream with its lock held, so the grants that the feed makes are deferred: while a deferral is active
    on the thread, a wake-up is recorded instead.  When the I/O thread itself feeds the data of a socket, it sends what
    the socket's sessions have to send after the packet is read, so the wake-ups of that socket are dropped; the others
    (of another connection whose queue a value released here belongs to, for example) are made when the deferral ends,
    which must be after the session's locks are released.  Deferrals nest; only the outermost one wakes, and its socket
    is the one whose wake-ups are dropped.
*/
class HttpStreamWakeDeferral {
public:
    //! @param own_hash the I/O identity hash of the socket whose poll cycle runs on this thread, which sends what its
    //! sessions have to send when the cycle returns, so that it needs no wake-up; nullptr if there is none; it must
    //! outlive the deferral (nothing is allocated here: a deferral is made in callbacks that must not throw)
    //! @param in_callback true for a deferral made in a callback of the transport, with the session's lock held: if it
    //! is the outermost one, it cannot wake when it ends, and the wake-ups of other sockets are dropped as well (inside
    //! a poll cycle, the cycle's deferral is the outer one, and wakes them after its locks)
    DLLLOCAL explicit HttpStreamWakeDeferral(const std::string* own_hash = nullptr, bool in_callback = false);
    //! Wakes the recorded sockets, if this is the outermost deferral; never throws
    DLLLOCAL ~HttpStreamWakeDeferral();

    //! Records a wake-up if a deferral is active on the thread
    /** Without memory to record it, all sockets are woken when the deferral ends.

        @return True if it was recorded (or dropped), False if the caller must wake the socket itself
    */
    DLLLOCAL static bool defer(const std::string& sock_hash) noexcept;

private:
    bool outer;
};

//! Bounds the credit that the WebSocket streams of one server connection advance for messages in progress
/** A message can be larger than its stream's flow-control window, so the data of a message in progress is credited
    before the handler takes the message (QoreConsumeHook::progress()).  Each stream of a connection can have such a
    message, so the advance is bounded for the connection as a whole: a message advances only while the sum of the
    advances still to be repaid is below the budget (twice the largest message limit of the connection's streams), but
    the oldest message in progress of the connection always advances, up to its message limit, also above the
    budget, so it can always be completed.  The others wait; when the oldest one is complete, or its stream ends, the
    next oldest takes its place, and the waiting messages are asked again.

    The budget has a leaf mutex: a client calls it with no lock of its own held, and it calls its clients only after
    releasing its mutex.

    Nothing allocates memory after a client was added (addClient(), when its hook is made): request(), endMessage(),
    release() and endClient() are called from code that must not throw (the hook's consumed(), closeItem(),
    endStream() and destructor), so the list of messages in progress has room for every client that was added, and
    the waiting clients are asked again one at a time, only if any wait.

    In a child process created with fork(), an inherited budget grants nothing.  A session that the child goes on with
    makes a new one for the streams of the child (Http2Session::getWebSocketAdvanceBudget(), for example).
*/
class HttpStreamAdvanceBudget : private HttpStreamAccountingProcess {
public:
    using HttpStreamAccountingProcess::isInherited;

    //! A message in progress that can wait for the budget
    class Client {
    public:
        virtual ~Client() = default;
        //! The budget may have room now: the client asks again for the advance it is waiting for; never throws
        virtual void retryAdvance() = 0;
    };

    //! @param limit the message limit that the budget is twice of, until a larger one is given
    DLLLOCAL explicit HttpStreamAdvanceBudget(size_t limit) : budget(limit * 2) {
    }

    //! The messages in progress of an inherited budget can be half changed: they stay allocated
    DLLLOCAL ~HttpStreamAdvanceBudget() {
        if (isInherited()) {
            new (&in_progress) std::vector<Entry>();
        }
    }

    HttpStreamAdvanceBudget(const HttpStreamAdvanceBudget&) = delete;
    HttpStreamAdvanceBudget& operator=(const HttpStreamAdvanceBudget&) = delete;

    //! Raises the budget for a stream whose message limit is larger
    DLLLOCAL void noteLimit(size_t limit);

    //! Makes room for a client's message in progress; called when the client is made, before any other call for it
    /** @throw std::bad_alloc
    */
    DLLLOCAL void addClient();

    //! Asks for an advance for the message in progress of a client
    /** The client's first request makes it a message in progress of the connection, in the order of the requests.
        @return True if the advance is granted, False if the client must wait (it is then called with
        retryAdvance() when there may be room), or if the budget is inherited, whose connection is given no credit
    */
    DLLLOCAL bool request(const std::shared_ptr<Client>& client, size_t bytes);

    //! The message of a client is complete: the next oldest message, if any, may advance above the budget
    DLLLOCAL void endMessage(const Client* client);

    //! Advance repaid by consumed data, or released with a message whose stream ended
    DLLLOCAL void release(size_t bytes);

    //! Releases what a client still holds and ends its message, if any; called when its stream ends
    DLLLOCAL void endClient(const Client* client, size_t bytes);

    //! The client is destroyed: what it still holds is released (endClient()), and its room may be used by another
    DLLLOCAL void removeClient(const Client* client, size_t bytes);

    //! Returns the advance still to be repaid
    DLLLOCAL size_t getAdvanced() const {
        if (isInherited()) {
            return 0;
        }
        std::lock_guard<std::mutex> lg(m);
        return advanced;
    }

private:
    //! a message in progress
    struct Entry {
        //! the address of its client, by which it is found also when the weak reference has expired
        const Client* client;
        //! the client, which is asked again when there may be room
        std::weak_ptr<Client> ref;
        //! set while the client waits for the budget
        bool waiting = false;
        //! set when the waiting client is to be asked again (retry())
        bool ask = false;

        DLLLOCAL Entry(const Client* client, std::weak_ptr<Client> ref) : client(client), ref(std::move(ref)) {
        }
    };

    mutable std::mutex m;
    size_t budget;
    size_t advanced = 0;
    //! messages in progress, oldest first; it has room for every client added (addClient())
    std::vector<Entry> in_progress;
    //! the clients added and not yet removed
    size_t clients = 0;
    //! the messages in progress that wait for the budget
    size_t waiting = 0;

    //! Marks the waiting clients to be asked again; returns true if there are any; called with the lock held
    DLLLOCAL bool markWaitingLocked();
    //! Removes a client from the list; called with the lock held
    DLLLOCAL bool removeLocked(const Client* client);
    //! Asks the marked clients again, one at a time; called without the lock; never throws
    DLLLOCAL void retry();
};

//! Grants the stream credit of the data that the application consumes from an HTTP/2 or HTTP/3 stream
/** Installed on the Channel or Queue that delivers a streaming response (issue #5820), and on the WebSocket frame
    state of a server stream, whose messages the handler takes from a Queue (the transport takes a stream's data only
    as fast as the handler takes its messages).  It holds a weak reference to the session, so a Channel that outlives
    its session reports nothing; it wakes the controller by the socket's hash instead of a reference to the socket.
    See QoreConsumeHook for the lock order.

    In a child process created with fork(), an inherited hook does nothing: the credit of the stream is granted by the
    parent for the data that the parent consumes, and the session's lock is not taken.

    The hook of a server stream has the advance budget of its connection (HttpStreamAdvanceBudget), which bounds the
    credit that the connection's streams advance for messages in progress; the budget is taken after the hook's own
    mutex and calls the hook (retryAdvance()) with no lock held.

    @tparam Session Http2Session or QuicSession, with a creditConsumedStreamData(stream_id, bytes) method that returns
    the number of bytes credited
*/
template <class Session, typename StreamId>
class HttpStreamConsumeHook : public QoreConsumeHook, public HttpStreamAdvanceBudget::Client,
        public std::enable_shared_from_this<HttpStreamConsumeHook<Session, StreamId>>,
        private HttpStreamAccountingProcess {
public:
    DLLLOCAL HttpStreamConsumeHook(std::weak_ptr<Session> session, StreamId stream_id, std::string sock_hash,
            std::shared_ptr<HttpStreamAdvanceBudget> budget = nullptr)
            : session(std::move(session)), stream_id(stream_id), sock_hash(std::move(sock_hash)),
            budget(std::move(budget)) {
        if (this->budget) {
            this->budget->addClient();
        }
    }

    //! Gives back the advance that is still to be repaid
    DLLLOCAL ~HttpStreamConsumeHook() override {
        if (budget) {
            budget->removeClient(this, closed_advance + open_advance);
        }
    }

    DLLLOCAL size_t measure(const QoreValue& v) const override {
        return qore_http_stream_value_body_size(v);
    }

    //! Never throws: it is called from destructors and after locks are released
    /** The data consumed first repays the credit advanced for items that are complete (see progress()); when they are
        repaid, the data of the item in progress is credited in advance, if the budget of the connection allows it.
    */
    DLLLOCAL void consumed(size_t bytes) override {
        if (isInherited()) {
            return;
        }
        size_t credit;
        size_t repay;
        {
            std::lock_guard<std::mutex> lg(m);
            repay = std::min(bytes, closed_advance);
            closed_advance -= repay;
            credit = bytes - repay;
            if (!closed_advance && open_pending) {
                // asks the budget again also if it waited for it: retryAdvance() does nothing while an advance is
                // still to be repaid
                budget_wait = false;
                credit += advanceLocked(open_pending);
            }
        }
        if (repay && budget) {
            budget->release(repay);
        }
        grant(credit);
    }

    //! The data of the item in progress is credited at once while no credit advanced for a complete item is still
    //! to be repaid and the budget of the connection allows it, and otherwise when both do
    /** The advance is repaid by the data consumed next (that of any item, or data that makes no item), not
        necessarily by the item it was granted for.  So the data that the application holds without granting its
        credit is bounded by the stream's window plus about one advanced item (which is bounded by the maximum event
        or message size), and an item larger than the window does not stall its stream.  On a server connection, the
        advances of all of its streams are bounded by its budget, except that of its oldest message in progress.
    */
    DLLLOCAL void progress(size_t bytes) override {
        if (isInherited()) {
            return;
        }
        size_t credit = 0;
        {
            std::lock_guard<std::mutex> lg(m);
            if (closed_advance || budget_wait) {
                open_pending += bytes;
            } else {
                open_pending += bytes;
                credit = advanceLocked(open_pending);
            }
        }
        grant(credit);
    }

    DLLLOCAL void closeItem() override {
        if (isInherited()) {
            return;
        }
        {
            std::lock_guard<std::mutex> lg(m);
            // the data of the item is reported again when it is consumed; what was not credited in advance is credited
            // then, and what was is taken back
            closed_advance += open_advance;
            open_advance = 0;
            open_pending = 0;
            budget_wait = false;
        }
        if (budget) {
            budget->endMessage(this);
        }
    }

    //! The stream has ended: the item in progress is never completed, so its advance is given back to the budget
    DLLLOCAL void endStream() override {
        if (isInherited()) {
            return;
        }
        size_t bytes;
        {
            std::lock_guard<std::mutex> lg(m);
            bytes = open_advance;
            open_advance = 0;
            open_pending = 0;
            budget_wait = false;
        }
        if (budget) {
            budget->endClient(this, bytes);
        }
    }

    //! Never throws
    DLLLOCAL void retryAdvance() override {
        if (isInherited()) {
            return;
        }
        size_t credit = 0;
        {
            std::lock_guard<std::mutex> lg(m);
            if (!budget_wait || closed_advance || !open_pending) {
                return;
            }
            budget_wait = false;
            credit = advanceLocked(open_pending);
        }
        grant(credit);
    }

private:
    //! credit advanced for complete items and not yet repaid by consumed data
    size_t closed_advance = 0;
    //! credit advanced for the item in progress
    size_t open_advance = 0;
    //! data of the item in progress waiting for the credit advanced before it to be repaid, or for the budget
    size_t open_pending = 0;
    //! set while the item in progress waits for the budget of the connection
    bool budget_wait = false;
    //! a mutex that only the budget's is taken under
    std::mutex m;

    //! Advances the data of the item in progress if the budget allows it; returns the credit to grant
    /** Called with the mutex held; the budget's mutex is a leaf, and the budget calls no client in request().
    */
    DLLLOCAL size_t advanceLocked(size_t& pending) {
        if (budget && !budget->request(this->shared_from_this(), pending)) {
#ifdef DEBUG
            if (!budget_wait) {
                qore_dbg_ws_advance_budget_waited();
            }
#endif
            budget_wait = true;
            return 0;
        }
        size_t rv = pending;
        open_advance += pending;
        pending = 0;
        return rv;
    }

    //! Never throws
    DLLLOCAL void grant(size_t bytes) {
        if (!bytes) {
            return;
        }
        try {
            std::shared_ptr<Session> s = session.lock();
            if (!s) {
#ifdef DEBUG
                qore_http_stream_credit_orphaned(bytes);
#endif
                return;
            }
            // the I/O thread sends the WINDOW_UPDATE / MAX_STREAM_DATA; it is woken unless a session's lock is held
            // on this thread (HttpStreamWakeDeferral)
            if (s->creditConsumedStreamData(stream_id, bytes) && !HttpStreamWakeDeferral::defer(sock_hash)) {
                qore_http_stream_wake_socket(sock_hash);
            }
        } catch (...) {
            // the credit is lost; the stream's peer stalls at its window instead of the process ending
            assert(false);
        }
    }

    std::weak_ptr<Session> session;
    StreamId stream_id;
    std::string sock_hash;
    std::shared_ptr<HttpStreamAdvanceBudget> budget;
};

//! Reports the response data that the events or messages taken from a Queue were parsed from (issue #5820)
/** The SSE parser (SseAction) and the WebSocket decoder (WebSocketStreamFrameState) turn a stream's data into events
    or messages that the application takes from a Queue: the parser records the data that each item was made from,
    with the hook of the item's stream (record()), before it pushes the item, and the Queue reports the item's data
    to that stream when the application takes the item, or when the item is dropped with the Queue.  One hook serves
    every stream whose items are pushed to the same Queue (see QoreQueue::getItemConsumeHook()).

    measure() moves the entries of the items taken into a list of the calling thread, and consumed(), which the
    Queue calls on the same thread after its lock is released, reports them to their streams.  The item sizes are
    kept under a leaf mutex, which no other lock is taken under.

    In a child process created with fork(), an inherited hook does nothing; a stream of the child that pushes to an
    inherited Queue gets a hook of the child (see qore_queue_private::getItemConsumeHook()).
*/
class QueueItemConsumeHook : public QoreConsumeHook, private HttpStreamAccountingProcess {
public:
    using HttpStreamAccountingProcess::isInherited;

    DLLLOCAL QueueItemConsumeHook() = default;

    //! The items of an inherited hook can be half changed: they stay allocated
    DLLLOCAL ~QueueItemConsumeHook() override {
        if (isInherited()) {
            new (&sizes) decltype(sizes)();
        }
    }

    QueueItemConsumeHook(const QueueItemConsumeHook&) = delete;
    QueueItemConsumeHook& operator=(const QueueItemConsumeHook&) = delete;

    //! Records the data that an item was made from, for the given stream; called before the item is pushed
    DLLLOCAL void record(const void* item, const std::shared_ptr<QoreConsumeHook>& stream_hook, size_t bytes);

    //! Forgets an item that was not pushed
    DLLLOCAL void forget(const void* item);

    DLLLOCAL size_t measure(const QoreValue& v) const override;

    //! Reports the data of the items that measure() took on this thread to their streams
    DLLLOCAL void consumed(size_t bytes) override;

private:
    mutable std::mutex m;
    mutable std::unordered_map<const void*, std::pair<std::shared_ptr<QoreConsumeHook>, size_t>> sizes;
};

class AbstractAsyncAction;

//! Installs a consume hook on a client streaming action; returns false if the action takes none
DLLLOCAL bool qore_http_action_set_consume_hook(AbstractAsyncAction* action,
        const std::shared_ptr<QoreConsumeHook>& hook);

//! Bounds unread streaming response body bytes on an HTTP/1.1 client connection
/** Tracks bytes delivered by the I/O thread to the streaming action and bytes consumed by the reader via
    @ref Http1StreamConsumeHook.  Once unread bytes reach @ref HIGH_WATER, the HTTP/1.1 poll operation stops
    reading from the socket (letting TCP flow control apply backpressure) without busy-looping; once the reader
    drains unread bytes below @ref LOW_WATER, the consume hook wakes the I/O thread to resume reading.

    In a child process created with fork(), the inherited accounting does nothing: the parent's I/O thread reads the
    connection, as fast as the parent's reader takes the data.
*/
class Http1RecvBackpressure : private HttpStreamAccountingProcess {
public:
    //! Pause socket reads once unread buffered bytes reach 1 MiB (matching HTTP/2's initial stream window)
    static constexpr size_t HIGH_WATER = 1024 * 1024;
    //! Resume socket reads once unread buffered bytes drop below 512 KiB
    static constexpr size_t LOW_WATER = 512 * 1024;

    DLLLOCAL explicit Http1RecvBackpressure(std::string sock_hash)
            : sock_hash(std::move(sock_hash)) {
    }

    //! Records bytes delivered to the streaming action on the I/O thread (called before action->execute())
    DLLLOCAL void onDelivered(size_t bytes) {
        if (isInherited()) {
            return;
        }
        std::lock_guard<std::mutex> lg(m);
        unread_bytes += bytes;
    }

    //! Checks whether socket reads should pause; called on the I/O thread before advancing a body receive state
    DLLLOCAL bool checkPause() {
        if (isInherited()) {
            return false;
        }
        std::lock_guard<std::mutex> lg(m);
        if (deactivated) {
            return false;
        }
        if (unread_bytes >= HIGH_WATER) {
            paused = true;
            return true;
        }
        paused = false;
        return false;
    }

    //! Returns true while socket reads are paused for backpressure
    DLLLOCAL bool isPaused() const {
        if (isInherited()) {
            return false;
        }
        std::lock_guard<std::mutex> lg(m);
        return paused && !deactivated;
    }

    //! Deactivates wake-ups when the stream completes, cancels, or fails
    DLLLOCAL void deactivate() {
        if (isInherited()) {
            return;
        }
        std::lock_guard<std::mutex> lg(m);
        deactivated = true;
        paused = false;
    }

    //! Reports bytes consumed by the reader; wakes the I/O thread when unread bytes drop below LOW_WATER
    /** Note: when installSseState() is called with an initial body already taken from the channel, those bytes are
        reported once more when the parser emits their event; unread_bytes clamps at 0 without stalling.
    */
    DLLLOCAL void onConsumed(size_t bytes) {
        if (isInherited()) {
            return;
        }
        bool wake = false;
        {
            std::lock_guard<std::mutex> lg(m);
            size_t repay = std::min(bytes, closed_advance);
            closed_advance -= repay;
            size_t net = bytes - repay;
            unread_bytes = (net >= unread_bytes) ? 0 : (unread_bytes - net);
            if (!closed_advance && open_pending) {
                open_advance += open_pending;
                unread_bytes = (open_pending >= unread_bytes) ? 0 : (unread_bytes - open_pending);
                open_pending = 0;
            }
            if (paused && !deactivated && unread_bytes < LOW_WATER) {
                paused = false;
                wake = true;
            }
        }
        if (wake) {
            wakeIo();
        }
    }

    //! Reports bytes parsed into an in-progress SSE/event-stream item so items larger than HIGH_WATER do not stall
    DLLLOCAL void onProgress(size_t bytes) {
        if (isInherited()) {
            return;
        }
        bool wake = false;
        {
            std::lock_guard<std::mutex> lg(m);
            open_pending += bytes;
            if (!closed_advance) {
                open_advance += open_pending;
                unread_bytes = (open_pending >= unread_bytes) ? 0 : (unread_bytes - open_pending);
                open_pending = 0;
                if (paused && !deactivated && unread_bytes < LOW_WATER) {
                    paused = false;
                    wake = true;
                }
            }
        }
        if (wake) {
            wakeIo();
        }
    }

    DLLLOCAL void onCloseItem() {
        if (isInherited()) {
            return;
        }
        std::lock_guard<std::mutex> lg(m);
        closed_advance += open_advance;
        open_advance = 0;
        open_pending = 0;
    }

    DLLLOCAL void onEndStream() {
        if (isInherited()) {
            return;
        }
        std::lock_guard<std::mutex> lg(m);
        open_advance = 0;
        open_pending = 0;
    }

private:
    DLLLOCAL void wakeIo() {
        try {
            if (!HttpStreamWakeDeferral::defer(sock_hash)) {
                qore_http_stream_wake_socket(sock_hash);
            }
        } catch (...) {
            // Restore paused so a subsequent consumption retries the wake; never throw from consume hooks
            std::lock_guard<std::mutex> lg(m);
            if (!deactivated) {
                paused = true;
            }
        }
    }

    mutable std::mutex m;
    std::string sock_hash;
    size_t unread_bytes = 0;
    size_t closed_advance = 0;
    size_t open_advance = 0;
    size_t open_pending = 0;
    bool paused = false;
    bool deactivated = false;
};

//! Consume hook for HTTP/1.1 streaming responses; reports consumed body bytes to @ref Http1RecvBackpressure
class Http1StreamConsumeHook : public QoreConsumeHook {
public:
    DLLLOCAL explicit Http1StreamConsumeHook(std::weak_ptr<Http1RecvBackpressure> bp)
            : bp(std::move(bp)) {
    }

    DLLLOCAL size_t measure(const QoreValue& v) const override {
        return qore_http_stream_value_body_size(v);
    }

    DLLLOCAL void consumed(size_t bytes) override {
        if (!bytes) {
            return;
        }
        if (std::shared_ptr<Http1RecvBackpressure> p = bp.lock()) {
            p->onConsumed(bytes);
        }
    }

    DLLLOCAL void progress(size_t bytes) override {
        if (!bytes) {
            return;
        }
        if (std::shared_ptr<Http1RecvBackpressure> p = bp.lock()) {
            p->onProgress(bytes);
        }
    }

    DLLLOCAL void closeItem() override {
        if (std::shared_ptr<Http1RecvBackpressure> p = bp.lock()) {
            p->onCloseItem();
        }
    }

    DLLLOCAL void endStream() override {
        if (std::shared_ptr<Http1RecvBackpressure> p = bp.lock()) {
            p->onEndStream();
        }
    }

private:
    std::weak_ptr<Http1RecvBackpressure> bp;
};

#endif
