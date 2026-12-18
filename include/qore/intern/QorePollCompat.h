/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QorePollCompat.h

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

#ifndef _QORE_INTERN_QOREPOLLCOMPAT_H
#define _QORE_INTERN_QOREPOLLCOMPAT_H

#ifdef _QORE_LIB_INTERN
#include "qore/intern/config.h"
#endif

/** @file QorePollCompat.h

    Readiness waits on descriptors that can be named pipes (FIFOs).

    On Darwin, poll(2) and kqueue never report the end of a named pipe whose writers have all closed (no POLLIN, no
    POLLHUP, no EV_EOF), nor the write end of one whose readers have all closed, while read(2) returns 0 and write(2)
    fails with EPIPE; select(2) reports both.  Anonymous pipes, sockets and terminals are not affected.  A wait that
    can include a named pipe therefore uses select(2) on Darwin, without the FD_SETSIZE limit (libqore is built with
    _DARWIN_C_SOURCE on Darwin, which selects the select(2) variant without it); everywhere else, and for every other
    kind of descriptor, it is poll(2).
*/

#ifdef HAVE_POLL
#include <poll.h>
#include <sys/stat.h>
#include <cstdint>

//! Returns true if the descriptor is a named pipe on a platform where poll(2) and kqueue miss its hang-up (Darwin)
/** A named pipe and an anonymous pipe are both S_IFIFO; on Darwin, an anonymous pipe has no device (st_dev == 0),
    and a named pipe has the device of its file system, also once it has been unlinked.  Were an anonymous pipe
    reported here, its wait would only use select(2), which handles it the same way.

    Always false on other platforms.
*/
DLLLOCAL bool qore_fd_poll_misses_hangup(int fd);

//! Returns true if the descriptor with the given status is one that qore_fd_poll_misses_hangup() reports
/** For a caller that has the status of the descriptor already; always false on other platforms than Darwin
*/
DLLLOCAL bool qore_stat_poll_misses_hangup(const struct stat& st);

//! Returns true if a wait on these descriptors must use qore_select_poll() (see qore_fd_poll_misses_hangup())
DLLLOCAL bool qore_poll_needs_select(const struct pollfd* fds, nfds_t nfds);

#ifdef DARWIN
//! Waits like poll(2), with select(2) and without the FD_SETSIZE limit (Darwin only)
/** Reports POLLIN for read readiness (data or the end of the input), POLLOUT for write readiness (also when the
    readers have closed, so that the write fails with EPIPE) and POLLPRI for exceptional conditions, each only when
    requested; a closed descriptor is reported with POLLNVAL, as poll(2) does.  Negative descriptors are ignored.

    select(2) reports the end of a named pipe only until a read has returned it (see qore_fifo_end_read_set()): a
    descriptor whose end a read of its File has returned is reported readable at once, with the others as they are
    then, without waiting.

    @param fds the descriptors and their requested events; \c revents is set for each
    @param nfds the number of descriptors
    @param timeout_ms the timeout in milliseconds; negative for none

    @return the number of descriptors with events, 0 on timeout, or -1 with errno set (EINTR when interrupted by a
    signal; ENOMEM when the descriptor sets cannot be allocated)
*/
DLLLOCAL int qore_select_poll(struct pollfd* fds, nfds_t nfds, int timeout_ms);

//! qore_select_poll() with a timeout in microseconds; negative for none (Darwin only)
DLLLOCAL int qore_select_poll_us(struct pollfd* fds, nfds_t nfds, int64_t timeout_us);

//! Records that a read of the descriptor, a named pipe of a File, returned the end of the pipe (Darwin only)
/** select(2) reports the end of a named pipe only until a read has returned it: the kernel clears the pipe's end
    condition when read(2) returns 0, so that a new writer can connect, while read(2) returns 0 again without waiting
    as long as the pipe has no writer.  The waits on the descriptor (qore_select_poll() and the event loop) then report
    it readable at once, as a wait on Linux reports the hang-up, until qore_fifo_end_read_clear() is called for it: a
    File clears it when a read returns data, and when it closes or changes its descriptor.  The descriptor's device and
    inode are recorded, so that another descriptor that is given the same number is not taken for it.

    The registry is process-wide, under a leaf lock with a fork handler; a process that never reads the end of a named
    pipe through a File never takes the lock.
*/
DLLLOCAL void qore_fifo_end_read_set(int fd);

//! Forgets that a read returned the end of the descriptor (see qore_fifo_end_read_set()) (Darwin only)
DLLLOCAL void qore_fifo_end_read_clear(int fd);

//! Records that a read(2) of the descriptor returned the end of its named pipe (Darwin only)
/** Called only for a read that returned 0, not when a File takes the end that another File read (see
    qore_fifo_pipe_end_read()), and the threads waiting for the pipe are signalled (see qore_fifo_wait_register()).
    A File that takes an end records its descriptor only (qore_fifo_end_read_set()), so that the end keeps the numbers
    of the read that returned it.

    The end keeps two sequence numbers.  The number noted right after the read returned (@p returned): only a
    descriptor set before then takes the end (see qore_fifo_seq_set()), as it was open while the last writer was
    connected; a writer can open the pipe between the read's return and the recording, and a reader opened after that
    writer must wait for it (qore#8473).  The number noted before the read started cannot be used, as a blocking read
    can wait in the kernel while a whole writer connects and closes, and a File opened meanwhile must take the end.
    The window that remains is the time between the read's return and the load of the number: a File set then takes
    the end although it was opened after it.  And a new number taken when the end is recorded: a read that started
    before then does not forget the end (see qore_fifo_pipe_end_read_clear()).

    @param fd the descriptor
    @param returned the value of qore_fifo_seq_now() right after the read returned the end
*/
DLLLOCAL void qore_fifo_pipe_end_read_record(int fd, uint64_t returned);

//! Returns true if a read of a File in this process has returned the end of the descriptor's named pipe, and no
//! read has returned data from the pipe since (Darwin only)
/** The kernel's state of the end of a named pipe is the pipe's, not the descriptor's: once a read of any of its
    descriptors has returned the end, select(2) reports it on none of them, while read(2) of each of them returns 0
    at once as long as the pipe has no writer (qore#8413).  qore_fifo_pipe_end_read_record() therefore records the pipe
    (its device, inode and creation time) when a read returns its end, and a File whose own reads have not returned the
    end takes the end that another File has read as its own (see qore_qf_private::fifo_end_read): its reads and waits
    return the end then unless the pipe has data at once.

    A probe of the pipe with a nonblocking read cannot be used instead: on Darwin, a read of a named pipe that returns
    nothing, also a nonblocking read that fails with EAGAIN, clears the pipe's end, and the end of a writer that
    closes the pipe during that read is lost for every reader.  So the end that a reader in another process has read
    is not seen.

    Only an end whose read returned after the descriptor was set is taken (see qore_fifo_seq_set()): a descriptor
    opened after the read returned the end, while a new writer may be connected, waits for that writer (qore#8473); the
    time between the read's return and the load of the end's number is the exception (see
    qore_fifo_pipe_end_read_record()).  A descriptor set before the read returned the end, but whose File did not read
    it, takes it, also after a new writer has opened the pipe, as long as the pipe has no data: the same trade-off that
    the File whose read returned the end makes for its own descriptor (qore#8008).

    The pipes are recorded until a read returns data from the pipe (qore_fifo_pipe_end_read_clear()), or until no
    descriptor of the process refers to the pipe any more (qore_fifo_descriptor_closing()).  A record can outlive the
    process's use of the pipe when the last descriptor is closed without a File (a standard stream that a File does
    not own, a descriptor closed by other code); such a record is harmless, as no descriptor of a later pipe matches
    its device, inode and creation time, and there is at most one per pipe.

    @param fd the descriptor
    @param since the sequence number taken when the descriptor was set (see qore_fifo_seq_set())
*/
DLLLOCAL bool qore_fifo_pipe_end_read(int fd, uint64_t since);

//! Forgets that a read returned the end of the descriptor's named pipe (see qore_fifo_pipe_end_read()) (Darwin only)
/** Called when a read of the pipe returns data, or a nonblocking read finds that it has a writer.  Only an end
    recorded before that read started is forgotten: one recorded since (the last writer closed after the read, and
    another File read the end) stays, for the reader's own wait and for the other Files of the pipe

    @param fd the descriptor
    @param seq the value of qore_fifo_seq_now() before the read
*/
DLLLOCAL void qore_fifo_pipe_end_read_clear(int fd, uint64_t seq);

//! Returns the current sequence number of the ends of named pipes and of the descriptors set (Darwin only)
/** A read notes it before it starts (one atomic load), so that an end recorded later is not forgotten by the read (see
    qore_fifo_pipe_end_read_clear()); a read that returns the end notes it again right after it returned, and the end
    is recorded with that number (see qore_fifo_pipe_end_read_record())
*/
DLLLOCAL uint64_t qore_fifo_seq_now();

//! Takes a new sequence number for a descriptor that a File sets (Darwin only)
/** The number is higher than that noted after any read that returned before, and not higher than that noted after
    any read that returns later (see qore_fifo_seq_now()): the File takes an end that a read returned after the
    descriptor was set, but not one that a read returned before (qore#8473)
*/
DLLLOCAL uint64_t qore_fifo_seq_set();

//! qore_fifo_wait_register(): the descriptor is not a named pipe, or the wait cannot be registered; wait as before
#define QORE_FIFO_WAIT_PLAIN 0
//! qore_fifo_wait_register(): the wait is registered; wait for @p notify_fd as well, and unregister after the wait
#define QORE_FIFO_WAIT_REGISTERED 1
//! qore_fifo_wait_register(): the read of the pipe's end returned after the descriptor was set; do not wait
#define QORE_FIFO_WAIT_END 2
//! qore_fifo_wait_register(): the descriptor's status cannot be read (errno is set): it was closed, for example
#define QORE_FIFO_WAIT_ERROR -1

//! Registers the current thread's wait for a named pipe to be readable (Darwin only)
/** No wait on a descriptor of a named pipe reports the end that a read of another descriptor has returned, also when
    the wait had started before (qore#8413): a thread that waits registers, and the recording of an end of the pipe
    (qore_fifo_end_read_set()) makes the thread's notification descriptor readable, so that the wait ends and the
    reader takes the end (see qore_fifo_pipe_end_read()).  The check for an end and the registration are made under
    the lock that the recording takes, so that an end is either found here or signalled.

    @param fd the descriptor
    @param since the sequence number taken when the descriptor was set (see qore_fifo_seq_set())
    @param notify_fd set to the descriptor to wait for as well when ::QORE_FIFO_WAIT_REGISTERED is returned; it
    belongs to the thread and must not be closed

    @return ::QORE_FIFO_WAIT_PLAIN, ::QORE_FIFO_WAIT_REGISTERED (call qore_fifo_wait_unregister() after the wait),
    ::QORE_FIFO_WAIT_END, or ::QORE_FIFO_WAIT_ERROR with errno set
*/
DLLLOCAL int qore_fifo_wait_register(int fd, uint64_t since, int& notify_fd);

//! Ends the current thread's wait registered with qore_fifo_wait_register() (Darwin only)
DLLLOCAL void qore_fifo_wait_unregister();

//! Called after a File has closed or replaced the descriptor (Darwin only)
/** Signals the threads waiting for the descriptor (see qore_fifo_wait_register()), so that they check their file
    again: a wait for a closed descriptor does not end by itself, and the descriptor's number can be given to another
    file meanwhile (also to the notification kqueue that a thread makes at its first wait).  A waiter of another file
    that has been given the number meanwhile checks its file and waits again.

    In a child created with fork() without exec, the registry of the waiters is emptied; the notification kqueues are
    not inherited (qore#8595): the child has only the thread that called fork(), which makes a new one at its next
    wait
*/
DLLLOCAL void qore_fifo_descriptor_closed(int fd);

//! Called before a File closes the descriptor or replaces it (Darwin only)
/** Forgets the end of the descriptor's named pipe (see qore_fifo_pipe_end_read()) if no other descriptor of the
    process refers to the pipe; the descriptors of the process are listed only when the pipe is recorded
*/
DLLLOCAL void qore_fifo_descriptor_closing(int fd);

//! Returns 1 if the descriptor is readable now, 0 if not, -1 with errno set for an error (Darwin only)
/** A check with select(2) and no timeout that does not report the ends recorded with qore_fifo_end_read_set(): a
    File whose read returned the end of a named pipe uses it to tell a new writer's data from the end
*/
DLLLOCAL int qore_fd_readable_now(int fd);
#endif

//! poll(2), or qore_select_poll() when a descriptor is a named pipe on Darwin (see qore_fd_poll_misses_hangup())
DLLLOCAL int qore_poll_compat(struct pollfd* fds, nfds_t nfds, int timeout_ms);
#endif

#endif
