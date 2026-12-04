/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QorePollCompat.cpp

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
#include "qore/intern/QorePollCompat.h"

#ifdef HAVE_POLL

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <mutex>
#include <new>
#include <unordered_map>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef DARWIN
#include <libproc.h>
#include <sys/param.h>
#include <sys/proc_info.h>
#include <sys/select.h>
// select(2) takes descriptors at and above FD_SETSIZE only in its _DARWIN_C_SOURCE (or _DARWIN_UNLIMITED_SELECT)
// variant; the default one fails with EINVAL
#if !defined(_DARWIN_C_SOURCE) && !defined(_DARWIN_UNLIMITED_SELECT)
#error "libqore must be built with _DARWIN_C_SOURCE on Darwin (see cmake/QoreMacrosIntern.cmake)"
#endif
#endif

bool qore_fd_poll_misses_hangup(int fd) {
#ifdef DARWIN
    struct stat st;
    return fd >= 0 && !fstat(fd, &st) && qore_stat_poll_misses_hangup(st);
#else
    (void)fd;
    return false;
#endif
}

bool qore_stat_poll_misses_hangup(const struct stat& st) {
#ifdef DARWIN
    return S_ISFIFO(st.st_mode) && st.st_dev;
#else
    (void)st;
    return false;
#endif
}

bool qore_poll_needs_select(const struct pollfd* fds, nfds_t nfds) {
#ifdef DARWIN
    for (nfds_t i = 0; i < nfds; ++i) {
        if ((fds[i].events & (POLLIN | POLLRDNORM | POLLOUT | POLLWRNORM)) && qore_fd_poll_misses_hangup(fds[i].fd)) {
            return true;
        }
    }
#else
    (void)fds;
    (void)nfds;
#endif
    return false;
}

#ifdef DARWIN
#include "qore/intern/QoreForkHandlers.h"

namespace {
//! a named pipe whose end a read of its File has returned (see qore_fifo_end_read_set())
struct QoreFifoEndRead {
    dev_t dev;
    ino_t ino;
};

//! a named pipe, by its file and the time that it was made, so that a pipe made later with the same inode is not
//! taken for it
struct QoreFifoId {
    dev_t dev;
    ino_t ino;
    struct timespec birth;

    explicit QoreFifoId(const struct stat& st) : dev(st.st_dev), ino(st.st_ino), birth(st.st_birthtimespec) {
    }

    bool operator==(const QoreFifoId& other) const {
        return dev == other.dev && ino == other.ino && birth.tv_sec == other.birth.tv_sec
            && birth.tv_nsec == other.birth.tv_nsec;
    }
};

//! the named pipes whose end a read has returned, by descriptor, under the lock
std::mutex fifo_end_read_lock;
std::unordered_map<int, QoreFifoEndRead> fifo_end_read_fds;
//! the number of entries, read without the lock: a process that has none never takes the lock
std::atomic<size_t> fifo_end_read_count{0};
//! the named pipes whose end a read of any File has returned, and that no read has returned data from since, under
//! the lock (see qore_fifo_pipe_end_read())
std::vector<QoreFifoId> fifo_end_read_pipes;
//! the number of pipes, read without the lock: a process that has none never takes the lock
std::atomic<size_t> fifo_end_read_pipe_count{0};
// a leaf lock: its holders only update the map and call fstat(); a child created with fork() can use it (see
// QoreForkHandlers.h)
QoreForkStdMutex fifo_end_read_fork_handler(fifo_end_read_lock, QFLR_LEAF, "fifo_end_read");

//! returns the position of the pipe in fifo_end_read_pipes, or the end; the lock must be held
std::vector<QoreFifoId>::iterator qore_fifo_find_pipe(const QoreFifoId& id) {
    return std::find(fifo_end_read_pipes.begin(), fifo_end_read_pipes.end(), id);
}

//! removes the pipe from fifo_end_read_pipes; the lock must be held
void qore_fifo_erase_pipe(const QoreFifoId& id) {
    auto i = qore_fifo_find_pipe(id);
    if (i != fifo_end_read_pipes.end()) {
        fifo_end_read_pipes.erase(i);
        fifo_end_read_pipe_count.store(fifo_end_read_pipes.size(), std::memory_order_release);
    }
}

//! returns the status of the descriptor if it is a named pipe whose end may be recorded; false otherwise
bool qore_fifo_stat(int fd, struct stat& st) {
    return fd >= 0 && !fstat(fd, &st) && qore_stat_poll_misses_hangup(st);
}

//! returns true if a descriptor of the process other than @p fd refers to the pipe, or if that cannot be found out
bool qore_fifo_other_descriptor(int fd, const QoreFifoId& id) {
    pid_t pid = getpid();
    int size = proc_pidinfo(pid, PROC_PIDLISTFDS, 0, nullptr, 0);
    if (size <= 0) {
        return true;
    }
    std::vector<struct proc_fdinfo> fds;
    try {
        // room for descriptors opened meanwhile
        fds.resize(static_cast<size_t>(size) / sizeof(struct proc_fdinfo) + 16);
    } catch (std::bad_alloc&) {
        return true;
    }
    size = proc_pidinfo(pid, PROC_PIDLISTFDS, 0, fds.data(), static_cast<int>(fds.size() * sizeof(struct proc_fdinfo)));
    if (size <= 0) {
        return true;
    }
    size_t count = static_cast<size_t>(size) / sizeof(struct proc_fdinfo);
    for (size_t i = 0; i < count; ++i) {
        int other = fds[i].proc_fd;
        if (other == fd || fds[i].proc_fdtype != PROX_FDTYPE_VNODE) {
            continue;
        }
        struct stat st;
        if (!fstat(other, &st) && S_ISFIFO(st.st_mode) && QoreFifoId(st) == id) {
            return true;
        }
    }
    return false;
}
}

void qore_fifo_end_read_set(int fd) {
    struct stat st;
    if (fd < 0 || fstat(fd, &st)) {
        return;
    }
    std::lock_guard<std::mutex> lock(fifo_end_read_lock);
    try {
        fifo_end_read_fds[fd] = QoreFifoEndRead{st.st_dev, st.st_ino};
        fifo_end_read_count.store(fifo_end_read_fds.size(), std::memory_order_release);
        if (qore_stat_poll_misses_hangup(st)) {
            QoreFifoId id(st);
            if (qore_fifo_find_pipe(id) == fifo_end_read_pipes.end()) {
                fifo_end_read_pipes.push_back(id);
                fifo_end_read_pipe_count.store(fifo_end_read_pipes.size(), std::memory_order_release);
            }
        }
    } catch (std::bad_alloc&) {
        // the waits and the other readers then miss the end, as before; the File's own reads still see it
    }
}

void qore_fifo_end_read_clear(int fd) {
    if (!fifo_end_read_count.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lock(fifo_end_read_lock);
    fifo_end_read_fds.erase(fd);
    fifo_end_read_count.store(fifo_end_read_fds.size(), std::memory_order_release);
}

bool qore_fifo_pipe_end_read(int fd) {
    if (!fifo_end_read_pipe_count.load(std::memory_order_acquire)) {
        return false;
    }
    struct stat st;
    if (!qore_fifo_stat(fd, st)) {
        return false;
    }
    QoreFifoId id(st);
    std::lock_guard<std::mutex> lock(fifo_end_read_lock);
    return qore_fifo_find_pipe(id) != fifo_end_read_pipes.end();
}

void qore_fifo_pipe_end_read_clear(int fd) {
    if (!fifo_end_read_pipe_count.load(std::memory_order_acquire)) {
        return;
    }
    struct stat st;
    if (!qore_fifo_stat(fd, st)) {
        return;
    }
    QoreFifoId id(st);
    std::lock_guard<std::mutex> lock(fifo_end_read_lock);
    qore_fifo_erase_pipe(id);
}

void qore_fifo_descriptor_closing(int fd) {
    if (!fifo_end_read_pipe_count.load(std::memory_order_acquire)) {
        return;
    }
    struct stat st;
    if (!qore_fifo_stat(fd, st)) {
        return;
    }
    QoreFifoId id(st);
    {
        std::lock_guard<std::mutex> lock(fifo_end_read_lock);
        if (qore_fifo_find_pipe(id) == fifo_end_read_pipes.end()) {
            return;
        }
    }
    // the descriptors are listed without the lock; a pipe that another descriptor of the process still reads stays
    // recorded
    if (qore_fifo_other_descriptor(fd, id)) {
        return;
    }
    std::lock_guard<std::mutex> lock(fifo_end_read_lock);
    qore_fifo_erase_pipe(id);
}

//! marks the descriptors to be read whose end a read has returned; returns their number
static int qore_fifo_end_read_marks(const struct pollfd* fds, nfds_t nfds, std::vector<char>& marks) {
    if (!fifo_end_read_count.load(std::memory_order_acquire)) {
        return 0;
    }
    int count = 0;
    std::lock_guard<std::mutex> lock(fifo_end_read_lock);
    for (nfds_t i = 0; i < nfds; ++i) {
        if (fds[i].fd < 0 || !(fds[i].events & (POLLIN | POLLRDNORM))) {
            continue;
        }
        auto it = fifo_end_read_fds.find(fds[i].fd);
        if (it == fifo_end_read_fds.end()) {
            continue;
        }
        struct stat st;
        if (fstat(fds[i].fd, &st) || st.st_dev != it->second.dev || st.st_ino != it->second.ino) {
            // the descriptor was closed without the File, and its number may have been given to another one
            fifo_end_read_fds.erase(it);
            continue;
        }
        try {
            if (marks.empty()) {
                marks.resize(nfds);
            }
        } catch (std::bad_alloc&) {
            return count;
        }
        marks[i] = 1;
        ++count;
    }
    fifo_end_read_count.store(fifo_end_read_fds.size(), std::memory_order_release);
    return count;
}

static int qore_select_poll_intern(struct pollfd* fds, nfds_t nfds, int64_t timeout_us);

int qore_select_poll(struct pollfd* fds, nfds_t nfds, int timeout_ms) {
    return qore_select_poll_us(fds, nfds, timeout_ms < 0 ? -1 : static_cast<int64_t>(timeout_ms) * 1000);
}

int qore_select_poll_us(struct pollfd* fds, nfds_t nfds, int64_t timeout_us) {
    // the ends that a read has returned are readable at once; the other descriptors are reported as they are now
    std::vector<char> marks;
    int ends = qore_fifo_end_read_marks(fds, nfds, marks);
    int rc = qore_select_poll_intern(fds, nfds, ends ? 0 : timeout_us);
    if (!ends || rc < 0) {
        return rc;
    }
    int count = 0;
    for (nfds_t i = 0; i < nfds; ++i) {
        if (marks[i]) {
            fds[i].revents |= fds[i].events & (POLLIN | POLLRDNORM);
        }
        if (fds[i].revents) {
            ++count;
        }
    }
    return count;
}

int qore_fd_readable_now(int fd) {
    struct pollfd pfd = {fd, POLLIN, 0};
    int rc;
    while ((rc = qore_select_poll_intern(&pfd, 1, 0)) < 0 && errno == EINTR) {
    }
    if (rc < 0) {
        return -1;
    }
    if (rc && (pfd.revents & POLLNVAL)) {
        errno = EBADF;
        return -1;
    }
    return rc ? 1 : 0;
}

//! qore_select_poll_us() without the ends that reads have returned
static int qore_select_poll_intern(struct pollfd* fds, nfds_t nfds, int64_t timeout_us) {
    int maxfd = -1;
    for (nfds_t i = 0; i < nfds; ++i) {
        fds[i].revents = 0;
        if (fds[i].fd > maxfd) {
            maxfd = fds[i].fd;
        }
    }

    // the sets are sized for the highest descriptor instead of FD_SETSIZE
    size_t words = maxfd < 0 ? 0 : static_cast<size_t>((maxfd + NFDBITS) / NFDBITS);
    std::vector<fd_mask> rbits, wbits, xbits;
    try {
        rbits.resize(words);
        wbits.resize(words);
        xbits.resize(words);
    } catch (std::bad_alloc&) {
        errno = ENOMEM;
        return -1;
    }
    fd_set* rset = words ? reinterpret_cast<fd_set*>(rbits.data()) : nullptr;
    fd_set* wset = words ? reinterpret_cast<fd_set*>(wbits.data()) : nullptr;
    fd_set* xset = words ? reinterpret_cast<fd_set*>(xbits.data()) : nullptr;

    for (nfds_t i = 0; i < nfds; ++i) {
        int fd = fds[i].fd;
        if (fd < 0) {
            continue;
        }
        if (fds[i].events & (POLLIN | POLLRDNORM)) {
            FD_SET(fd, rset);
        }
        if (fds[i].events & (POLLOUT | POLLWRNORM)) {
            FD_SET(fd, wset);
        }
        if (fds[i].events & (POLLPRI | POLLRDBAND)) {
            FD_SET(fd, xset);
        }
    }

    struct timeval tv;
    struct timeval* ptv = nullptr;
    if (timeout_us >= 0) {
        tv.tv_sec = static_cast<time_t>(timeout_us / 1000000);
        tv.tv_usec = static_cast<suseconds_t>(timeout_us % 1000000);
        ptv = &tv;
    }

    int rc = select(maxfd + 1, rset, wset, xset, ptv);
    if (rc < 0) {
        if (errno != EBADF) {
            return -1;
        }
        // poll(2) reports a closed descriptor with POLLNVAL instead of failing
        int count = 0;
        for (nfds_t i = 0; i < nfds; ++i) {
            if (fds[i].fd >= 0 && fcntl(fds[i].fd, F_GETFD) < 0 && errno == EBADF) {
                fds[i].revents = POLLNVAL;
                ++count;
            }
        }
        if (!count) {
            errno = EBADF;
            return -1;
        }
        return count;
    }
    if (!rc) {
        return 0;
    }

    int count = 0;
    for (nfds_t i = 0; i < nfds; ++i) {
        int fd = fds[i].fd;
        if (fd < 0) {
            continue;
        }
        short revents = 0;
        if (FD_ISSET(fd, rset)) {
            revents |= fds[i].events & (POLLIN | POLLRDNORM);
        }
        if (FD_ISSET(fd, wset)) {
            revents |= fds[i].events & (POLLOUT | POLLWRNORM);
        }
        if (FD_ISSET(fd, xset)) {
            revents |= fds[i].events & (POLLPRI | POLLRDBAND);
        }
        fds[i].revents = revents;
        if (revents) {
            ++count;
        }
    }
    return count;
}
#endif

int qore_poll_compat(struct pollfd* fds, nfds_t nfds, int timeout_ms) {
#ifdef DARWIN
    if (qore_poll_needs_select(fds, nfds)) {
        return qore_select_poll(fds, nfds, timeout_ms);
    }
#endif
    return ::poll(fds, nfds, timeout_ms);
}

#endif
