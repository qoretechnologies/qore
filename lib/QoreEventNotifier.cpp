/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreEventNotifier.cpp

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
#include "qore/intern/QoreEventNotifier.h"

#include <cassert>
#include <cerrno>
#include <unistd.h>
#include <fcntl.h>

#ifdef __linux__
#include <sys/eventfd.h>
#elif defined(DARWIN)
#include <sys/event.h>
#endif

namespace {
//! The descriptor that an event notifier is polled with; closed by its last reference
struct QoreEventNotifierFd {
    int fd;

    explicit QoreEventNotifierFd(int fd) : fd(fd) {
    }

    ~QoreEventNotifierFd() {
        ::close(fd);
    }
};
}

void QoreEventNotifier::initPollFdRef(int fd) {
    if (fd >= 0) {
        poll_fd_ref = std::make_shared<QoreEventNotifierFd>(fd);
    }
}

int QoreEventNotifier::holdPollableDescriptor(int fd, std::shared_ptr<void>& hold) const {
    std::lock_guard<std::mutex> lg(poll_fd_lock);
    if (fd < 0 || !poll_fd_ref || static_cast<QoreEventNotifierFd*>(poll_fd_ref.get())->fd != fd) {
        return -1;
    }
    hold = poll_fd_ref;
    return 0;
}

#ifdef DARWIN
// Initialize static counter for unique EVFILT_USER identifiers
// Start at 1 to avoid using 0 as an identifier
std::atomic<uintptr_t> QoreEventNotifier::next_ident{1};
#endif

#ifdef DEBUG
std::atomic<void (*)(QoreEventNotifier* notifier)> QoreEventNotifier::dbg_in_use_hook{nullptr};
std::atomic<void (*)(QoreEventNotifier* notifier)> QoreEventNotifier::dbg_close_wait_hook{nullptr};
#endif

#ifdef DEBUG
std::atomic<void (*)(int fd)> QoreEventNotifier::dbg_create_hook{nullptr};

//! Calls the debug hook of the creation of a notifier's descriptor, before the descriptor is set up
static void qore_event_notifier_dbg_created(int fd) {
    if (void (*hook)(int) = QoreEventNotifier::dbg_create_hook.load(std::memory_order_acquire)) {
        hook(fd);
    }
}
#endif

#if !defined(__linux__) && !defined(DARWIN)
//! Creates a non-blocking, close-on-exec pipe; returns 0 on success, -1 on error (exception raised)
/** The ends are close-on-exec from their creation where the system has \c pipe2() (qore#8568)
*/
static int qore_event_notifier_make_pipe(int (&fds)[2], ExceptionSink* xsink) {
    if (qore_pipe_cloexec(fds, true)) {
        xsink->raiseErrnoException("EVENT-NOTIFIER-ERROR", errno, "pipe() failed");
        return -1;
    }
#ifdef DEBUG
    qore_event_notifier_dbg_created(fds[0]);
#endif
    return 0;
}
#endif

QoreEventNotifier::QoreEventNotifier(ExceptionSink* xsink) {
#ifdef __linux__
    // Linux: use eventfd for efficient signaling
    // EFD_NONBLOCK: non-blocking reads
    // EFD_CLOEXEC: close on exec (security best practice)
    // never on a standard descriptor number (qore#8540)
    int nfd = qore_move_internal_descriptor(eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC));
    if (nfd < 0) {
        xsink->raiseErrnoException("EVENT-NOTIFIER-ERROR", errno, "eventfd() failed");
        return;
    }
#ifdef DEBUG
    qore_event_notifier_dbg_created(nfd);
#endif
    notify_fd.store(nfd, std::memory_order_release);
    initPollFdRef(nfd);
#elif defined(DARWIN)
    // macOS: allocate unique identifier for EVFILT_USER optimization
    // The actual kqueue binding happens later via bindToKqueue()
    user_ident = next_ident.fetch_add(1, std::memory_order_relaxed);
    // the notifier's own kqueue with an EVFILT_USER event, which is polled when the notifier is not bound to the
    // kqueue of an event loop: unlike the ends of a pipe, which macOS can only make close-on-exec after it has created
    // them, a kqueue is never inherited by the programs that another thread starts meanwhile (qore#8568)
    // never on a standard descriptor number (qore#8540)
    int kq = qore_move_internal_descriptor(kqueue());
    if (kq < 0) {
        xsink->raiseErrnoException("EVENT-NOTIFIER-ERROR", errno, "kqueue() failed");
        return;
    }
#ifdef DEBUG
    qore_event_notifier_dbg_created(kq);
#endif
    struct kevent ev;
    EV_SET(&ev, user_ident, EVFILT_USER, EV_ADD | EV_CLEAR, 0, 0, nullptr);
    struct timespec ts = {0, 0};
    if (fcntl(kq, F_SETFD, FD_CLOEXEC) < 0 || kevent(kq, &ev, 1, nullptr, 0, &ts) < 0) {
        int err = errno;
        ::close(kq);
        xsink->raiseErrnoException("EVENT-NOTIFIER-ERROR", err, "cannot set up the kqueue of the notifier");
        return;
    }
    own_kq.store(kq, std::memory_order_release);
    initPollFdRef(kq);
#else
    // a pipe on the other platforms
    int fds[2];
    if (qore_event_notifier_make_pipe(fds, xsink)) {
        return;
    }
    pipe_fd[0].store(fds[0], std::memory_order_release);
    pipe_fd[1].store(fds[1], std::memory_order_release);
    initPollFdRef(fds[0]);
#endif
}

QoreEventNotifier::~QoreEventNotifier() {
    closeFd();
}

bool QoreEventNotifier::beginUse() {
    uint32_t prev = use_state.fetch_add(1, std::memory_order_acq_rel);
    if (prev & CLOSED_BIT) {
        endUse();
        return false;
    }
    return true;
}

void QoreEventNotifier::endUse() {
    uint32_t prev = use_state.fetch_sub(1, std::memory_order_acq_rel);
    assert(prev & IN_USE_MASK);
    // wake closeFd() when the last call using the descriptor ends after it set the closed bit; the lock pairs the
    // notification with its wait, which checks the count with the lock held
    if ((prev & CLOSED_BIT) && (prev & IN_USE_MASK) == 1) {
        std::lock_guard<std::mutex> l(close_mutex);
        close_cond.notify_all();
    }
}

void QoreEventNotifier::closeFd() {
    // no call can start using the descriptor once the closed bit is set
    uint32_t prev = use_state.fetch_or(CLOSED_BIT, std::memory_order_acq_rel);
    if (prev & CLOSED_BIT) {
        return;
    }
    // wait for the calls that are using the descriptor: each one is a single non-blocking system call
    if (prev & IN_USE_MASK) {
#ifdef DEBUG
        if (void (*hook)(QoreEventNotifier*) = dbg_close_wait_hook.load(std::memory_order_acquire)) {
            hook(this);
        }
#endif
        std::unique_lock<std::mutex> l(close_mutex);
        close_cond.wait(l, [this]() {
            return !(use_state.load(std::memory_order_acquire) & IN_USE_MASK);
        });
    }

    // the descriptor the notifier is polled with is closed by its last reference: an async I/O event loop that has it
    // registered keeps it open until it has removed it (see holdPollableDescriptor())
    std::shared_ptr<void> polled;
    {
        std::lock_guard<std::mutex> lg(poll_fd_lock);
        polled = std::move(poll_fd_ref);
#ifdef __linux__
        notify_fd.store(-1, std::memory_order_release);
#elif defined(DARWIN)
        own_kq.store(-1, std::memory_order_release);
#else
        pipe_fd[0].store(-1, std::memory_order_release);
#endif
    }
    polled.reset();
    // Note (macOS): we don't need to explicitly remove the EVFILT_USER from the kqueue of an event loop as the
    // EventLoop will handle that, or it will be auto-cleaned if the kqueue is closed; notify() does nothing once the
    // notifier is closed.
#if !defined(__linux__) && !defined(DARWIN)
    int wfd = pipe_fd[1].exchange(-1, std::memory_order_acq_rel);
    if (wfd >= 0) {
        ::close(wfd);
    }
#endif
}

void QoreEventNotifier::notify() {
    // the descriptor stays open while the call uses it; nothing to do once the notifier is closed
    UseHelper uh(*this);
    if (!uh) {
        return;
    }
#ifdef DEBUG
    if (void (*hook)(QoreEventNotifier*) = dbg_in_use_hook.load(std::memory_order_acquire)) {
        hook(this);
    }
#endif
#ifdef __linux__
    int nfd = notify_fd.load(std::memory_order_acquire);
    if (nfd < 0) {
        return;
    }
    // eventfd: write a counter value (1) to signal
    // Multiple writes before read will accumulate
    uint64_t val = 1;
    // We ignore errors here - if the counter overflows (very unlikely),
    // it just means we've signaled many times, which is fine
    ssize_t rc;
    do {
        rc = ::write(nfd, &val, sizeof(val));
    } while (rc < 0 && errno == EINTR);
#else
#ifdef DARWIN
    // Load optimized first — the acquire pairs with the release store in
    // bindToKqueue(), guaranteeing that kq_fd is visible when optimized is
    // true.  Loading kq_fd before the synchronization point would allow ARM64
    // to return a stale value (-1), silently dropping the notification.
    if (optimized.load(std::memory_order_acquire)) {
        int kq = kq_fd.load(std::memory_order_relaxed);
        if (kq >= 0) {
            // Optimized path: trigger EVFILT_USER directly
            struct kevent ev;
            EV_SET(&ev, user_ident, EVFILT_USER, 0, NOTE_TRIGGER, 0, nullptr);
            int rv;
            do {
                rv = kevent(kq, &ev, 1, nullptr, 0, nullptr);
            } while (rv < 0 && errno == EINTR);
            if (rv >= 0) {
                return;
            }
            // kevent failed — fall through to the notifier's own kqueue below
        }
    }
    // the notifier's own kqueue (not optimized, kq_fd not valid, or kevent failed): trigger its EVFILT_USER event
    int okq = own_kq.load(std::memory_order_acquire);
    if (okq < 0) {
        return;
    }
    struct kevent oev;
    EV_SET(&oev, user_ident, EVFILT_USER, 0, NOTE_TRIGGER, 0, nullptr);
    int orv;
    do {
        orv = kevent(okq, &oev, 1, nullptr, 0, nullptr);
    } while (orv < 0 && errno == EINTR);
#else
    // pipe: write a byte to signal
    // If pipe is full, that's fine - there's already a pending notification
    int wfd = pipe_fd[1].load(std::memory_order_acquire);
    if (wfd < 0) {
        return;
    }
    char c = '.';
    ssize_t rc;
    do {
        rc = ::write(wfd, &c, 1);
    } while (rc < 0 && errno == EINTR);
    // Ignore EAGAIN - pipe is full, notification is already pending
#endif
#endif
}

void QoreEventNotifier::acknowledge(ExceptionSink* xsink) {
    // the descriptor stays open while the call uses it; nothing to do once the notifier is closed
    UseHelper uh(*this);
    if (!uh) {
        return;
    }
#ifdef DEBUG
    if (void (*hook)(QoreEventNotifier*) = dbg_in_use_hook.load(std::memory_order_acquire)) {
        hook(this);
    }
#endif
#ifdef __linux__
    int nfd = notify_fd.load(std::memory_order_acquire);
    if (nfd < 0) {
        return;
    }
    // eventfd: read the counter to acknowledge all pending notifications
    uint64_t val = 0;
    ssize_t rc;
    do {
        rc = ::read(nfd, &val, sizeof(val));
    } while (rc < 0 && errno == EINTR);

    // EAGAIN is fine - no pending notification (shouldn't happen if called after poll)
    if (rc < 0 && errno != EAGAIN) {
        xsink->raiseErrnoException("EVENT-NOTIFIER-ERROR", errno, "eventfd read failed");
    }
#else
#ifdef DARWIN
    if (optimized.load(std::memory_order_acquire)) {
        // Optimized path: EVFILT_USER with EV_CLEAR auto-resets
        // Nothing to do - the event is automatically acknowledged when returned from kevent()
        return;
    }
    int okq = own_kq.load(std::memory_order_acquire);
    if (okq < 0) {
        return;
    }
    // the notifier's own kqueue: receiving the EVFILT_USER event (EV_CLEAR) resets it
    struct kevent oev[4];
    struct timespec ts = {0, 0};
    while (true) {
        int orv = kevent(okq, nullptr, 0, oev, 4, &ts);
        if (orv < 0) {
            if (errno == EINTR) {
                continue;
            }
            xsink->raiseErrnoException("EVENT-NOTIFIER-ERROR", errno, "kevent() failed");
            break;
        }
        if (orv < 4) {
            break;
        }
    }
#else
    int rfd = pipe_fd[0].load(std::memory_order_acquire);
    if (rfd < 0) {
        return;
    }
    // pipe: drain all bytes from the read end
    char buf[64];
    ssize_t rc;
    while (true) {
        do {
            rc = ::read(rfd, buf, sizeof(buf));
        } while (rc < 0 && errno == EINTR);

        if (rc <= 0) {
            // EAGAIN means pipe is empty - we're done
            // rc == 0 means pipe write end was closed (shouldn't happen)
            if (rc < 0 && errno != EAGAIN) {
                xsink->raiseErrnoException("EVENT-NOTIFIER-ERROR", errno, "pipe read failed");
            }
            break;
        }
        // Continue draining if we got data
    }
#endif
#endif
}

#ifdef DARWIN
int QoreEventNotifier::bindToKqueue(int kqueue_fd, ExceptionSink* xsink) {
    if (optimized.load(std::memory_order_acquire)) {
        xsink->raiseException("EVENT-NOTIFIER-ERROR", "already bound to a kqueue");
        return -1;
    }

    // Register EVFILT_USER with kqueue
    // EV_ADD: add the event
    // EV_CLEAR: auto-reset after delivery (like edge-triggered, but for user events)
    struct kevent ev;
    EV_SET(&ev, user_ident, EVFILT_USER, EV_ADD | EV_CLEAR, 0, 0, this);

    struct timespec ts = {0, 0};
    if (kevent(kqueue_fd, &ev, 1, nullptr, 0, &ts) < 0) {
        xsink->raiseErrnoException("EVENT-NOTIFIER-ERROR", errno,
            "kevent() failed to register EVFILT_USER");
        return -1;
    }

    // Set kq_fd first, then set optimized - notify() checks optimized then kq_fd
    // Use release semantics to ensure the kq_fd write is visible before optimized
    kq_fd.store(kqueue_fd, std::memory_order_relaxed);
    optimized.store(true, std::memory_order_release);

    // Keep the notifier's own kqueue — notify() falls back to it if kevent() fails
    // (e.g. during unbindFromKqueue race) or if kq_fd is momentarily stale.

    return 0;
}

void QoreEventNotifier::unbindFromKqueue() {
    if (!optimized.load(std::memory_order_acquire)) {
        return;
    }

    // Set optimized to false first, then clear kq_fd - this ensures that
    // concurrent notify() calls will see optimized=false before kq_fd=-1
    // and fall back to the notifier's own kqueue
    optimized.store(false, std::memory_order_release);

    int old_kq = kq_fd.exchange(-1, std::memory_order_relaxed);

    // Remove EVFILT_USER from kqueue
    if (old_kq >= 0) {
        struct kevent ev;
        EV_SET(&ev, user_ident, EVFILT_USER, EV_DELETE, 0, 0, nullptr);

        struct timespec ts = {0, 0};
        // Ignore errors - the kqueue may have been closed already
        kevent(old_kq, &ev, 1, nullptr, 0, &ts);
    }

    // The notifier's own kqueue is kept open for the lifetime of the notifier,
    // so no recreation is needed here.
}
#endif
