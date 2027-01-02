/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    HttpClientIdleCheck.h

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

#ifndef _QORE_INTERN_HTTPCLIENTIDLECHECK_H
#define _QORE_INTERN_HTTPCLIENTIDLECHECK_H

#include <qore/Qore.h>
#include <qore/QoreSocketObject.h>

#include "qore/intern/HttpClientProgress.h"
#include "qore/intern/QorePollCompat.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <memory>

//! Tells an idle stream from one whose data waits unread as the connection's I/O thread is late (qore#10349)
/** The time of the last data that was read says nothing about data that has arrived and was not read yet.  The code
    that checks a stream asks the connection's own thread for one more read pass, and that thread records when the
    socket had no more data: the stream is idle only if it had no data for the whole idle period before that time.

    A client poll operation has its own; the server's operations use that of their socket, which the sockets of an
    HTTP/3 listener's sessions share, as one thread reads them all (qore#10351).
*/
class HttpClientIdleCheck {
public:
    //! The answer of check()
    enum class Result {
        Active,   //!< the idle period has not elapsed since the last data
        Idle,     //!< the connection had no data to read for the idle period
        Unknown,  //!< a read pass was requested; the caller wakes the connection and checks again later
    };

    //! Returns the time when the socket was last seen without data; read before the time of the last data
    DLLLOCAL int64_t getEmptyUs() const {
        return empty_us.load(std::memory_order_acquire);
    }

    //! Checks a stream; can be called in any thread
    /** @param empty_time the value of getEmptyUs(), read before the time of the last data: data dispatched before the
        socket was seen empty is then always included in that
        @param last_us the monotonic time (microseconds) of the last activity
        @param idle_us the idle period in microseconds
        @param open false if the stream or its connection has ended, so that no more data can come: the clock decides
    */
    DLLLOCAL Result check(int64_t empty_time, int64_t last_us, int64_t idle_us, bool open) {
        if (q_get_monotonic_us() - last_us < idle_us) {
            return Result::Active;
        }
        if (!open || empty_time - last_us >= idle_us) {
            return Result::Idle;
        }
        requested.store(true, std::memory_order_release);
        return Result::Unknown;
    }

    //! Returns the answer as a value: true, false, or nothing for Result::Unknown
    DLLLOCAL static QoreValue getValue(Result r) {
        return r == Result::Unknown ? QoreValue() : QoreValue(r == Result::Idle);
    }

    //! Asks for a read pass, whose end \a waiter is told; can be called in any thread, which wakes the connection then
    DLLLOCAL void requestPass(const std::shared_ptr<HttpClientReadPassWaiter>& waiter) {
        waiters.add(waiter);
        requested.store(true, std::memory_order_release);
    }

    //! Records that the socket has no data to read if this was asked for; called in the I/O thread after a read pass
    /** The request stays if there is more to read: the pass that reads it answers the request.

        @param sock the socket of the connection
        @param poll_info the poll info that the pass returns; nullptr if the connection has ended
    */
    DLLLOCAL void finishReadPass(const QoreSocketObject& sock, const QoreHashNode* poll_info) {
        // the request and its waiters are taken before the socket is checked: one that comes during the check is
        // answered by the next pass
        if (!poll_info || !requested.load(std::memory_order_acquire)
            || !requested.exchange(false, std::memory_order_acq_rel)) {
            return;
        }
        HttpClientReadPassWaiters::List asked = waiters.take();
        // read before the socket is checked: data that comes after that is not counted as seen, however late this
        // thread is between the two
        int64_t now = q_get_monotonic_us();
        // a pass that runs again at once has left data in the operation
        QoreValue timeout = poll_info->getKeyValue("poll_timeout_ms");
        if ((!timeout.isNothing() && !timeout.getAsBigInt()) || hasData(sock)) {
            waiters.putBack(asked);
            requested.store(true, std::memory_order_release);
            return;
        }
        empty_us.store(now, std::memory_order_release);
        HttpClientReadPassWaiters::finish(asked);
    }

private:
    std::atomic<int64_t> empty_us{0};
    std::atomic<bool> requested{false};
    HttpClientReadPassWaiters waiters;

    //! Returns true if the socket has data to read, or if this cannot be said
    DLLLOCAL static bool hasData(const QoreSocketObject& sock) {
        if (sock.hasPendingData()) {
            return true;
        }
        // another thread can close the socket: its descriptor is not used again while it is held
        int fd = sock.getPollableDescriptor();
        std::shared_ptr<void> hold;
        if (fd < 0 || sock.holdPollableDescriptor(fd, hold)) {
            return true;
        }
        struct pollfd pfd = {fd, POLLIN, 0};
        int rc;
        do {
            rc = ::poll(&pfd, 1, 0);
        } while (rc < 0 && errno == EINTR);
        return rc != 0;
    }
};

#endif
