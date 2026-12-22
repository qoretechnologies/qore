/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreEventLoop.h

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

#ifndef _QORE_QORE_EVENT_LOOP_H
#define _QORE_QORE_EVENT_LOOP_H

#include <qore/Qore.h>

#include <functional>
#include <memory>
#include <vector>
#include <functional>
#include <map>
#include <set>
#include <unordered_map>
#include <vector>

#include <sys/stat.h>

#ifdef DARWIN
#include <sys/event.h>
#elif defined(__linux__)
#include <sys/epoll.h>
#endif

#if defined(__linux__) && defined(HAVE_IO_URING)
#include "qore/intern/QoreIoUring.h"
#endif

#if defined HAVE_POLL
#include <poll.h>
#elif defined HAVE_SYS_SELECT_H
#include <sys/select.h>
#endif

//! Event flags for I/O operations
static constexpr int QORE_EV_READ  = (1 << 0);
static constexpr int QORE_EV_WRITE = (1 << 1);
static constexpr int QORE_EV_ERROR = (1 << 2);
static constexpr int QORE_EV_TIMER = (1 << 3);
//! io_uring completions are ready (Linux only)
static constexpr int QORE_EV_IOURING = (1 << 4);

//! Sentinel fd value for timer events in QoreEventInfo
static constexpr int QORE_TIMER_FD = -2;

//! Sentinel fd value for io_uring completion events
static constexpr int QORE_IOURING_FD = -3;

//! Event information returned from poll operations
struct QoreEventInfo {
    int fd;             //!< File descriptor (QORE_TIMER_FD for timer events)
    int events;         //!< Events that occurred (QORE_EV_READ, QORE_EV_WRITE, QORE_EV_ERROR, QORE_EV_TIMER)
    void* udata;        //!< User data of the registration the events are for
    int64_t timer_id;   //!< Timer ID (only valid when events & QORE_EV_TIMER)
    //! The key of the registration the events are for (see QoreEventLoop::addRegistration()); 0 for add()
    uint64_t key;

    QoreEventInfo() : fd(0), events(0), udata(nullptr), timer_id(0), key(0) {}
    QoreEventInfo(int fd, int events, void* udata, int64_t timer_id = 0, uint64_t key = 0)
        : fd(fd), events(events), udata(udata), timer_id(timer_id), key(key) {}
};

//! Persistent event loop abstraction
/**
    This class provides a persistent event loop using the most efficient
    mechanism available on each platform:
    - kqueue on macOS/BSD
    - epoll on Linux
    - poll() as fallback on other platforms

    Events are registered once and persist until explicitly removed, which
    allows proper detection of pending I/O operations (like pending connections
    on listener sockets) that may have occurred before registration.

    A descriptor can have several registrations, each with its own key, events
    and user data (see addRegistration()): the descriptor is polled for the
    union of their events, poll() reports each registration's events with its
    key and user data, and removing a registration polls the descriptor for the
    events of the others, removing it from the system only with the last one.
    add(), modify() and remove() manage the registration with key 0.

    A regular file cannot be waited for by the system (epoll refuses it, and
    kqueue reports one readable only before its end), and poll(2) reports it
    always ready.  The loop does not register one with the system: it reports
    it ready for its registered events once when it is registered, each time
    the events or registrations of the descriptor change, and each time
    rearmAlwaysReady() is called, as an edge-triggered descriptor would be
    reported (see always_ready_count).  A regular file that is closed, or whose
    number has been given to another file, is reported once with
    QORE_EV_ERROR and then dropped from the loop.  Another descriptor that the
    system refuses to wait for (a directory or a character device without
    polling, which poll(2) reports ready on Linux and invalid on macOS) is
    refused with an EVENT-LOOP-ERROR exception, as before.

    Usage:
    @code
    QoreEventLoop loop;
    loop.add(sock_fd, QORE_EV_READ, user_data);

    std::vector<QoreEventInfo> events;
    int count = loop.poll(events, timeout_ms);
    for (int i = 0; i < count; ++i) {
        // handle events[i]
    }

    loop.remove(sock_fd);
    @endcode
*/
class QoreEventLoop {
public:
    //! Creates a new event loop
    /** @param xsink exception sink for error reporting

        On error, an exception is raised and isValid() returns false.
    */
    DLLLOCAL QoreEventLoop(ExceptionSink* xsink);

    //! Destroys the event loop
    DLLLOCAL ~QoreEventLoop();

    //! Returns true if the event loop was created successfully
    DLLLOCAL bool isValid() const {
#if defined(DARWIN) || defined(__linux__)
        return event_fd >= 0;
#else
        return true;  // poll-based implementation is always valid
#endif
    }

    //! Adds a file descriptor to the event loop
    /** @param fd the file descriptor to add
        @param events events to monitor (QORE_EV_READ and/or QORE_EV_WRITE)
        @param udata user data pointer to associate with this fd
        @param xsink exception sink for error reporting

        @return 0 on success, -1 on error (exception raised)
    */
    DLLLOCAL int add(int fd, int events, void* udata, ExceptionSink* xsink);

    //! Modifies events for an existing file descriptor
    /** @param fd the file descriptor to modify
        @param events new events to monitor (QORE_EV_READ and/or QORE_EV_WRITE)
        @param xsink exception sink for error reporting

        @return 0 on success, -1 on error (exception raised)
    */
    DLLLOCAL int modify(int fd, int events, ExceptionSink* xsink);

    //! Removes a file descriptor from the event loop
    /** @param fd the file descriptor to remove
        @param xsink exception sink for error reporting

        @return 0 on success, -1 on error (exception raised)
    */
    DLLLOCAL int remove(int fd, ExceptionSink* xsink);

    //! Adds a registration of a descriptor, or changes the events and user data of an existing one
    /** The descriptor is polled for the union of the events of its registrations; poll() reports the events of each
        registration that it waits for, and errors to every registration, with the registration's key and user data.

        @param fd the file descriptor
        @param key the key of the registration, unique among the registrations of the descriptor
        @param events events to monitor (QORE_EV_READ and/or QORE_EV_WRITE)
        @param udata user data reported with the registration's events
        @param xsink exception sink for error reporting

        @return 0 on success, -1 on error (exception raised; the registration is not made)

        @par Example:
        @code{.cpp}
// a socket and an operation that also waits for the socket's descriptor
loop.addRegistration(fd, socket_key, QORE_EV_READ, socket_obj, xsink);
loop.addRegistration(fd, op_key, QORE_EV_WRITE, op_obj, xsink);
// the descriptor is polled for reading and writing; removing one registration keeps the other
loop.removeRegistration(fd, op_key, xsink);
        @endcode
    */
    DLLLOCAL int addRegistration(int fd, uint64_t key, int events, void* udata, ExceptionSink* xsink);

    //! Removes a registration of a descriptor
    /** The descriptor is then polled for the events of its other registrations, and removed from the system with the
        last one.  Removing a registration that does not exist does nothing.

        @return 0 on success, -1 on error (exception raised)
    */
    DLLLOCAL int removeRegistration(int fd, uint64_t key, ExceptionSink* xsink);

    //! Returns true if the descriptor has a registration with the given key
    DLLLOCAL bool hasRegistration(int fd, uint64_t key) const;

    //! Calls @p f with the key and the events of each registration of the descriptor
    DLLLOCAL void forEachRegistration(int fd, const std::function<void(uint64_t key, int events)>& f) const;

    //! Polls for events
    /** @param events vector to receive event information (will be resized as needed)
        @param timeout_ms timeout in milliseconds (-1 for infinite, 0 for non-blocking)
        @param xsink exception sink for error reporting

        @return number of ready fds (>= 0), or -1 on error (exception raised)
    */
    DLLLOCAL int poll(std::vector<QoreEventInfo>& events, int timeout_ms, ExceptionSink* xsink);

    //! Adds the system descriptors that become ready when poll() has events to report, except timers, to @p pfds
    /** For a loop that several threads use under a lock (see EventLoopPriv in QC_EventLoop.qpp): a thread waits for
        these descriptors with waitForDescriptors() without the lock, and then calls poll() without a wait and with the
        lock, so that the events are always those of the current registrations.  The descriptors are those at the
        time of the call: a regular file is not waited for, and a registration made later is only sure to be seen by a
        new call
    */
    DLLLOCAL void getWaitDescriptors(std::vector<struct pollfd>& pfds) const;

    //! Returns the time to the next timer in microseconds, 0 if it is due, or -1 if there is no timer
    DLLLOCAL int64_t getTimerWaitUs() const {
        return nextTimerWaitUs();
    }

    //! Waits until a descriptor is ready; uses no loop, so it needs no lock
    /** @param pfds the descriptors, whose \c revents are set
        @param wait_us the longest wait in microseconds, -1 for no limit

        @return the number of ready descriptors, 0 if the wait ended without one (also when a signal ended it early),
        or -1 for an error, with \c errno set
    */
    DLLLOCAL static int waitForDescriptors(std::vector<struct pollfd>& pfds, int64_t wait_us);

    //! Reports a registered regular file ready again at the next poll (see always_ready_count)
    /** The owner of a registration calls this when it waits for the file again after it has consumed its readiness,
        for example after it has read from it; does nothing for any other descriptor or one that is not registered
    */
    DLLLOCAL void rearmAlwaysReady(int fd);

    //! Returns true if a regular file is registered (see always_ready_count)
    /** A caller that has to look up the descriptor to give to rearmAlwaysReady() checks this first, so that a loop
        without regular files pays nothing for them
    */
    DLLLOCAL bool hasAlwaysReady() const {
        return always_ready_count != 0;
    }

    //! Adds a timer to the event loop
    /** @param deadline_us absolute deadline in microseconds: since the epoch (the system clock), or on the monotonic
        clock (q_get_monotonic_us()) if \a monotonic is true
        @param udata user data pointer to associate with this timer
        @param preset_id if > 0, use this ID instead of auto-allocating
        @param monotonic true if \a deadline_us is on the monotonic clock: a step of the system clock does not move
        the timer (a timer for an interval, see AsyncIoController::addTimerDelay())

        @return the timer ID
    */
    DLLLOCAL int64_t addTimer(int64_t deadline_us, void* udata, int64_t preset_id = 0, bool monotonic = false);

    //! Cancels a timer
    /** @param id the timer ID returned by addTimer()

        @return true if the timer was found and canceled, false if not found
    */
    DLLLOCAL bool cancelTimer(int64_t id);

    //! Returns the number of active timers
    DLLLOCAL size_t timerCount() const {
        return timer_set.size() + mono_timer_set.size();
    }

    //! Returns the number of registered event sources (fds + timers)
    DLLLOCAL size_t size() const {
#ifdef DARWIN
        return fd_map.size() + user_event_map.size() + timerCount();
#else
        return fd_map.size() + timerCount();
#endif
    }

    //! Returns true if no event sources are registered (no fds and no timers)
    DLLLOCAL bool empty() const {
#ifdef DARWIN
        return fd_map.empty() && user_event_map.empty() && timer_set.empty() && mono_timer_set.empty();
#else
        return fd_map.empty() && timer_set.empty() && mono_timer_set.empty();
#endif
    }

#if defined(__linux__) && defined(HAVE_IO_URING)
    //! Returns the io_uring instance (nullptr if unavailable)
    /** @since %Qore 3.0
    */
    DLLLOCAL QoreIoUring* getIoUring() { return io_uring_.get(); }
#endif

#if defined(DARWIN) || defined(__linux__)
    //! Returns the epoll or kqueue descriptor of the loop (tests; qore#8540)
    DLLLOCAL int getEventFd() const {
        return event_fd;
    }
#endif

#ifdef DARWIN
    //! Returns the kqueue file descriptor (macOS only)
    /** Used by QoreEventNotifier to bind for EVFILT_USER optimization.
    */
    DLLLOCAL int getKqueueFd() const {
        return event_fd;
    }

    //! Adds a user event (EVFILT_USER) to the event loop
    /** @param ident unique identifier for the user event
        @param udata user data pointer to associate with this event
        @param xsink exception sink for error reporting

        @return 0 on success, -1 on error (exception raised)
    */
    DLLLOCAL int addUserEvent(uintptr_t ident, void* udata, ExceptionSink* xsink);

    //! Removes a user event from the event loop
    /** @param ident unique identifier for the user event
        @param xsink exception sink for error reporting

        @return 0 on success, -1 on error (exception raised)
    */
    DLLLOCAL int removeUserEvent(uintptr_t ident, ExceptionSink* xsink);
#endif

#ifdef DEBUG
    //! Debug-only: sets a hook that add() and modify() call with the descriptor before they register it
    /** Lets a test close the descriptor's socket from another thread at the point where the descriptor is about to
        be registered with the system's event queue; see AsyncIoRegistrationCloseTest in the C++ unit tests.

        @param hook the hook, or an empty function to remove it; the loop must only be used by the calling thread
    */
    DLLLOCAL void dbgSetBeforeRegister(std::function<void(int)> hook) {
        dbg_before_register = std::move(hook);
    }

    //! Debug-only: sets a hook that add() and modify() call with the descriptor after the system's event queue has it
    /** Lets a test wait for the registration of a descriptor without polling the event queue; see
        AsyncIoDescriptorHoldTest in the C++ unit tests.

        @param hook the hook, or an empty function to remove it; set before the thread that uses the loop starts
    */
    DLLLOCAL void dbgSetAfterRegister(std::function<void(int)> hook) {
        dbg_after_register = std::move(hook);
    }

    //! Debug-only: sets a hook that remove() calls with a registered descriptor before it removes it
    /** Lets a test check that a descriptor is still open when the loop removes it; see AsyncIoDescriptorHoldTest in
        the C++ unit tests.

        @param hook the hook, or an empty function to remove it; set before the loop's thread starts, or by it
    */
    DLLLOCAL void dbgSetBeforeRemove(std::function<void(int)> hook) {
        dbg_before_remove = std::move(hook);
    }

    //! Debug-only: the storage of the buffer that poll() reads the system's events into; see poll_buf
    /** Lets a test check that a poll reuses the buffer instead of allocating one; see
        ut_event_loop_poll_buffer_reuse() in the C++ unit tests.
    */
    DLLLOCAL const void* dbgPollBufferData() const {
        return poll_buf.data();
    }

    //! Debug-only: the number of entries of the buffer that poll() reads the system's events into
    DLLLOCAL size_t dbgPollBufferSize() const {
        return poll_buf.size();
    }

    //! Debug-only: the number of registered regular files (see always_ready_count)
    DLLLOCAL size_t dbgAlwaysReadyCount() const {
        return always_ready_count;
    }

    //! Debug-only: the number of descriptors that the polls have looked at to report the armed always-ready ones
    /** See armed_fds: a poll looks at the descriptors armed since the previous poll, not at every registration
    */
    DLLLOCAL size_t dbgAlwaysReadyVisits() const {
        return dbg_always_ready_visits;
    }

    //! Debug-only: the number of entries in the list of armed always-ready descriptors (see armed_fds)
    DLLLOCAL size_t dbgArmedListSize() const {
        return armed_fds.size();
    }

    //! Debug-only: the number of registered regular files to report at the next poll (see armed_count)
    DLLLOCAL size_t dbgArmedCount() const {
        return armed_count;
    }

    //! Debug-only: the number of named pipes watched with select(2) (Darwin; always 0 on other platforms)
    DLLLOCAL size_t dbgFifoCount() const {
#ifdef DARWIN
        return fifo_count;
#else
        return 0;
#endif
    }

    //! Debug-only: true if the descriptor is registered as a regular file (see always_ready_count)
    DLLLOCAL bool dbgIsAlwaysReady(int fd) const {
        auto it = fd_map.find(fd);
        return it != fd_map.end() && it->second.always_ready;
    }

    //! Debug-only: the number of system events that matched no registration, in every loop of the process
    /** Such an event is left behind by a registration that was not removed from the system, which then wakes every
        poll at once (see kernelDeleteFilters())
    */
    DLLLOCAL static int64_t dbgUnmatchedKernelEvents();
#endif

private:
#ifdef DEBUG
    //! Debug-only: called with the descriptor before add() or modify() registers it; see dbgSetBeforeRegister()
    std::function<void(int)> dbg_before_register;
    //! Debug-only: called with the descriptor after add() or modify() registered it; see dbgSetAfterRegister()
    std::function<void(int)> dbg_after_register;
    //! Debug-only: called with a registered descriptor before remove() removes it; see dbgSetBeforeRemove()
    std::function<void(int)> dbg_before_remove;
#endif

    //! A registration of a descriptor; see addRegistration()
    struct Registration {
        int events;     //!< Registered events
        void* udata;    //!< User data
    };

    //! Internal fd info
    struct FdInfo {
        int events = 0;         //!< The events registered with the system: the union of the registrations' events
        void* udata = nullptr;  //!< User data given to the system (that of the first registration)
        //! The registrations of the descriptor, by key
        std::map<uint64_t, Registration> regs;
        //! A named pipe on Darwin, which is watched with select(2) instead of kqueue (see fifo_count); always false
        //! on other platforms
        bool fifo = false;
        //! A regular file, which is always ready and is not registered with the system (see always_ready_count)
        bool always_ready = false;
        //! An always-ready descriptor to report at the next poll (see armed_count)
        bool armed = false;
        //! The descriptor, which an armed always-ready descriptor is reported with (see armed_fds)
        int fd = -1;
        //! The identity of an always-ready descriptor's file, to find a close or a reuse of its number
        dev_t dev = 0;
        ino_t ino = 0;
    };

    //! How a registered descriptor is waited for
    enum class FdWait {
        Kernel,         //!< it is registered with the system (kqueue or epoll)
        Fifo,           //!< a named pipe on Darwin, watched with select(2) (see fifo_count)
        AlwaysReady,    //!< a regular file, always ready and not waited for (see always_ready_count)
    };

    //! Registers a descriptor that has no registration in the loop, and returns how it is waited for in @p wait
    /** For a regular file, @p st is set to its status
        @return 0 for success, -1 for error (exception raised)
    */
    DLLLOCAL int kernelAttach(int fd, int events, void* udata, FdWait& wait, struct stat& st, ExceptionSink* xsink);

    //! Records how the descriptor of @p info is waited for; a regular file gets its identity from @p st and is armed
    DLLLOCAL void setAttached(FdInfo& info, FdWait wait, const struct stat& st);

    //! Arms or disarms an always-ready descriptor, keeping @ref armed_count
    DLLLOCAL void setArmed(FdInfo& info, bool armed);

    //! Deletes the read and write filters of a descriptor from the kqueue, each in its own call (Darwin)
    /** kevent() with no event list stops at the first change that fails, so deleting the read filter of a descriptor
        registered only for writing (ENOENT) in the same call left its write filter registered, and a writable socket
        then woke every poll at once

        @return true if a filter was deleted, false if the kqueue had none (the descriptor was closed, and its number
        can belong to another file now)
    */
    DLLLOCAL bool kernelDeleteFilters(int fd);

    //! Gives the system the events of a registered descriptor again; @p events are the union of its registrations'
    /** @return 0 for success, -1 for error (exception raised)
    */
    DLLLOCAL int kernelUpdate(int fd, FdInfo& info, int events, ExceptionSink* xsink);

    //! Records how the descriptor of @p info is waited for, and keeps @ref fifo_count and @ref always_ready_count
    DLLLOCAL void setWait(FdInfo& info, FdWait wait);

    //! Registers the descriptor with the system; @p events are the union of its registrations' events
    /** @return 0 for success, 1 if the system cannot wait for the descriptor (epoll refuses it with EPERM; no exception
        is raised), -1 for error (exception raised)
    */
    DLLLOCAL int kernelAdd(int fd, int events, void* udata, ExceptionSink* xsink);

    //! Changes the events of a descriptor registered with the system (adds it if the system has dropped it)
    /** @return 0 for success, 1 if the system dropped the descriptor and its number belongs to a regular file now,
        whose status is set in @p st (the registration is moved to it), -1 for error (exception raised)
    */
    DLLLOCAL int kernelModify(int fd, int events, void* udata, struct stat& st, ExceptionSink* xsink);

    //! Adds an event for each armed always-ready descriptor to @p events and disarms it (see always_ready_count)
    /** A descriptor whose file was closed or replaced gets an error, and is added to @ref always_ready_drops
    */
    DLLLOCAL void addAlwaysReadyEvents(std::vector<QoreEventInfo>& events);

    //! Drops the always-ready descriptors whose close or replacement poll() has just reported
    DLLLOCAL void dropAlwaysReady();

    //! The always-ready descriptors to drop after the events of a poll have been expanded
    std::vector<int> always_ready_drops;

    //! Removes a descriptor from the system
    DLLLOCAL int kernelRemove(int fd, ExceptionSink* xsink);

    //! Replaces the events of each descriptor in @p events with the events of each of its registrations
    DLLLOCAL void expandRegistrations(std::vector<QoreEventInfo>& events);

    //! Scratch buffer for expandRegistrations()
    std::vector<QoreEventInfo> expand_buf;

    //! The buffer that poll() reads the system's events into, kept from one poll to the next
    /** A poll that allocated and cleared its buffer, and a hash table to combine the events of each descriptor, cost
        an idle I/O thread more than its wait (issue: qorus#820); the buffer is now only resized when the number of
        registrations needs a larger one, or is far smaller than it (see sizePollBuffer())
    */
#ifdef DARWIN
    std::vector<struct kevent> poll_buf;
    //! The events of the named pipes of a poll, kept from one poll to the next; see waitWithFifos()
    std::vector<QoreEventInfo> fifo_events_buf;
    //! The descriptors that waitWithFifos() waits for, kept from one poll to the next
    std::vector<struct pollfd> fifo_pfds_buf;
#elif defined(__linux__)
    std::vector<struct epoll_event> poll_buf;
#else
    std::vector<struct pollfd> poll_buf;
#endif

    //! The smallest size that @ref poll_buf is given or shrunk to
    static constexpr size_t POLL_BUF_MIN = 64;

    //! Sizes @ref poll_buf for @p needed entries: grows it when it is too small, and shrinks it when it is far larger
    /** @return 0 for success, -1 if memory cannot be allocated (exception raised)
    */
    DLLLOCAL int sizePollBuffer(size_t needed, ExceptionSink* xsink);

    //! Timer entry for the sorted timer set
    struct TimerEntry {
        int64_t deadline_us;    //!< Absolute deadline (usec since epoch, or on the monotonic clock in mono_timer_set)
        int64_t id;             //!< Unique timer ID
        void* udata;            //!< Caller-managed user data

        bool operator<(const TimerEntry& o) const {
            if (deadline_us != o.deadline_us) {
                return deadline_us < o.deadline_us;
            }
            return id < o.id;
        }
    };

    //! Sorted set of timers with deadlines on the system clock (ordered by deadline, then ID)
    std::set<TimerEntry> timer_set;

    //! Sorted set of timers with deadlines on the monotonic clock (ordered by deadline, then ID)
    /** Timers for an interval: a step of the system clock does not move them (see addTimer())
    */
    std::set<TimerEntry> mono_timer_set;

    //! A timer's entry and the set that holds it
    struct TimerRef {
        std::set<TimerEntry>::iterator it;
        bool monotonic;
    };

    //! Map of timer ID -> its entry in timer_set or mono_timer_set for O(log n) cancel
    std::unordered_map<int64_t, TimerRef> timer_id_map;

    //! Returns the time until the earliest timer is due in microseconds (0 if one is due), or -1 if there is none
    DLLLOCAL int64_t nextTimerWaitUs() const;

    //! Moves the expired timers of \a set (due at \a now_us on its clock) to \a events
    DLLLOCAL void collectExpiredTimers(std::set<TimerEntry>& set, int64_t now_us, std::vector<QoreEventInfo>& events);

    //! Next timer ID to allocate
    int64_t next_timer_id = 1;

    //! Map of fd -> info
    std::unordered_map<int, FdInfo> fd_map;

    //! the number of always-ready descriptors (regular files) in fd_map
    /** poll(2) reports a regular file always ready to read and to write, on Linux and on macOS: a read or a write of
        one does not wait for anything that the system could report.  epoll refuses to wait for one (EPERM), and kqueue
        reports one readable only before its end, so a wait for a regular file at its end, or for any regular file on
        Linux, lasted until its timeout.  A regular file is not registered with the system.  As its readiness never
        changes, it is reported like an edge-triggered descriptor: once when it is registered or its registrations or
        events change, and when its owner calls rearmAlwaysReady() after consuming its readiness (see armed_count);
        reporting it at every poll would make an owner that waits for it together with something else, without
        reading it, spin.
    */
    size_t always_ready_count = 0;

    //! the number of always-ready descriptors to report at the next poll; while there are any, poll() does not wait
    size_t armed_count = 0;

    //! the always-ready descriptors armed since the last poll, which poll() reports (see addAlwaysReadyEvents())
    /** A descriptor is added when it is armed; one that was disarmed or removed since is skipped by the poll, and one
        armed again after it was disarmed can be in the list more than once.  The poll reports the armed descriptors
        from this list instead of looking at every registration.  The list is emptied when no descriptor is armed.
    */
    std::vector<int> armed_fds;

    //! the number of descriptors that the polls have looked at to report the armed always-ready ones (see
    //! dbgAlwaysReadyVisits())
    size_t dbg_always_ready_visits = 0;

#ifdef DARWIN
    int event_fd = -1;  //!< kqueue file descriptor
    //! Map of user event ident -> udata (for EVFILT_USER)
    std::unordered_map<uintptr_t, void*> user_event_map;
    //! the number of named pipes in fd_map
    /** kqueue never reports the end of a named pipe whose writers have closed, nor the write end of one whose
        readers have closed (see QorePollCompat.h), so named pipes are not registered with kqueue; while there are
        any, poll() waits with select(2) for them and for the kqueue descriptor, which is readable when kqueue has
        events
    */
    size_t fifo_count = 0;

    //! Waits up to @p wait_us microseconds (-1 for no limit) for the kqueue and the named pipes
    /** @return the number of kqueue events in @ref poll_buf, or -1 on error (exception raised); the events of the
        named pipes are in @ref fifo_events_buf, and a named pipe found closed is dropped, as kqueue drops a closed
        descriptor
    */
    DLLLOCAL int waitWithFifos(int64_t wait_us, ExceptionSink* xsink);
#elif defined(__linux__)
    int event_fd = -1;  //!< epoll file descriptor
#if defined(HAVE_IO_URING)
    //! Optional io_uring for async file I/O (nullptr if unavailable)
    std::unique_ptr<QoreIoUring> io_uring_;
#endif
#endif

    //! Collect expired timers and append to events vector
    DLLLOCAL void collectExpiredTimers(std::vector<QoreEventInfo>& events);

    // Non-copyable
    QoreEventLoop(const QoreEventLoop&) = delete;
    QoreEventLoop& operator=(const QoreEventLoop&) = delete;
};

#endif // _QORE_QORE_EVENT_LOOP_H
