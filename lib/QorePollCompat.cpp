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
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QorePollCompat.h"

#ifdef HAVE_POLL

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <utility>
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

//! a named pipe whose end a read has returned (see qore_fifo_pipe_end_read())
struct QoreFifoPipeEnd {
    QoreFifoId id;
    //! the highest sequence number noted right after a read had returned the pipe's end (see fifo_seq): a descriptor
    //! set later, which has a higher number, does not take the end (qore#8473)
    uint64_t returned;
    //! the sequence number of the recording of the last end: a read that started later does not forget it
    uint64_t recorded;
};

//! a thread waiting for a named pipe to be readable (see qore_fifo_wait_register())
struct QoreFifoWaiter {
    QoreFifoId id;
    //! the descriptor waited for
    int fd;
    //! the write end of the thread's notification pipe
    int notify_fd;
};

//! signals a thread's notification pipe; a full pipe has been signalled already
void qore_fifo_notify(int notify_fd) {
    char c = 0;
    while (::write(notify_fd, &c, 1) < 0 && errno == EINTR) {
    }
}

// the lock and the registries are allocated at their first use and never freed: there is no order of static
// initialization to depend on, and the destructor of a thread's notification pipe (QoreFifoNotifyPipe), which takes
// the lock, can run during the destruction of static objects at the exit of the process

//! the lock of the registries below
std::mutex& fifo_end_read_lock() {
    static std::mutex* p = new std::mutex;
    return *p;
}
//! the named pipes whose end a read has returned, by descriptor, under the lock
std::unordered_map<int, QoreFifoEndRead>& fifo_end_read_fds() {
    static std::unordered_map<int, QoreFifoEndRead>* p = new std::unordered_map<int, QoreFifoEndRead>;
    return *p;
}
//! the number of entries, read without the lock: a process that has none never takes the lock
std::atomic<size_t> fifo_end_read_count{0};
//! the named pipes whose end a read of any File has returned, and that no read has returned data from since, under
//! the lock (see qore_fifo_pipe_end_read())
std::vector<QoreFifoPipeEnd>& fifo_end_read_pipes() {
    static std::vector<QoreFifoPipeEnd>* p = new std::vector<QoreFifoPipeEnd>;
    return *p;
}
//! the number of pipes, read without the lock: a process that has none never takes the lock
std::atomic<size_t> fifo_end_read_pipe_count{0};
//! the threads waiting for named pipes, under the lock
std::vector<QoreFifoWaiter>& fifo_waiters() {
    static std::vector<QoreFifoWaiter>* p = new std::vector<QoreFifoWaiter>;
    return *p;
}
//! the notification pipes of the threads (read end, write end), under the lock, so that a child created with fork()
//! closes those of the threads that it does not have (see QoreFifoForkHandler)
std::vector<std::pair<int, int>>& fifo_notify_pipes() {
    static std::vector<std::pair<int, int>>* p = new std::vector<std::pair<int, int>>;
    return *p;
}
//! the sequence of the ends recorded and of the descriptors set: an end whose number, noted right after its read
//! returned, is not lower than a descriptor's number was noted after the descriptor was set
std::atomic<uint64_t> fifo_seq{0};
//! the notification pipe of the thread, made at its first wait on a named pipe and closed when the thread ends
struct QoreFifoNotifyPipe {
    int read_fd = -1;
    int write_fd = -1;
    //! the fork generation of the process that made the pipe (see qore_fork_get_generation()): in a child created
    //! with fork(), the fork handler has closed the pipe without touching this thread-local object (a first access
    //! to it could allocate there), so a pipe of an earlier generation is not used or closed again
    unsigned generation = 0;

    //! returns true if the pipe was made in this process
    bool isOwn() const {
        return read_fd >= 0 && generation == qore_fork_get_generation();
    }

    ~QoreFifoNotifyPipe() {
        reset(true);
    }

    //! closes the pipe; @p forget also removes it from fifo_notify_pipes(), which takes the lock
    void reset(bool forget) noexcept {
        if (!isOwn()) {
            // none, or one that a child's fork handler has closed: its numbers can belong to other files now
            read_fd = -1;
            write_fd = -1;
            return;
        }
        if (forget) {
            std::lock_guard<std::mutex> lock(fifo_end_read_lock());
            std::vector<std::pair<int, int>>& pipes = fifo_notify_pipes();
            auto i = std::find(pipes.begin(), pipes.end(), std::make_pair(read_fd, write_fd));
            if (i != pipes.end()) {
                pipes.erase(i);
            }
        }
        ::close(read_fd);
        ::close(write_fd);
        read_fd = -1;
        write_fd = -1;
    }

    //! returns true if the pipe is there, making it if needed
    bool get() {
        if (isOwn()) {
            return true;
        }
        // none, or one that a child's fork handler has closed (see generation)
        read_fd = -1;
        write_fd = -1;
        int fds[2];
        // close-on-exec atomically where the system has pipe2() (q_pipe_cloexec(), qore#8641)
        if (q_pipe_cloexec(fds)) {
            return false;
        }
        for (int i = 0; i < 2; ++i) {
            int fl = fcntl(fds[i], F_GETFL);
            if (fl == -1 || fcntl(fds[i], F_SETFL, fl | O_NONBLOCK) == -1 || fcntl(fds[i], F_SETFD, FD_CLOEXEC) == -1) {
                ::close(fds[0]);
                ::close(fds[1]);
                return false;
            }
        }
        {
            std::lock_guard<std::mutex> lock(fifo_end_read_lock());
            try {
                fifo_notify_pipes().emplace_back(fds[0], fds[1]);
            } catch (std::bad_alloc&) {
                ::close(fds[0]);
                ::close(fds[1]);
                return false;
            }
        }
        read_fd = fds[0];
        write_fd = fds[1];
        generation = qore_fork_get_generation();
        return true;
    }

    //! empties the pipe
    void drain() {
        char buf[64];
        while (::read(read_fd, buf, sizeof buf) > 0) {
        }
    }
};

thread_local QoreFifoNotifyPipe fifo_notify_pipe;

//! the fork handler of the lock, which also cleans up the waits in a child created with fork()
/** The child has only the thread that called fork(): the waiters and the notification pipes of the other threads
    are gone, and the forking thread's pipe is shared with the parent's thread, whose signal it could take.  So the
    child forgets the waiters and closes every notification pipe, and the forking thread makes a new one at its next
    wait (its pipe is from an earlier fork generation then; see QoreFifoNotifyPipe).
    A leaf lock: its holders only update the registries and call fstat()
*/
class QoreFifoForkHandler : public QoreForkStdMutex {
public:
    QoreFifoForkHandler() : QoreForkStdMutex(fifo_end_read_lock(), QFLR_LEAF, "fifo_end_read") {
        // the registries that child() uses are made here, so that child() allocates nothing
        fifo_waiters();
        fifo_notify_pipes();
    }

    void child() noexcept override {
        QoreForkStdMutex::child();
        // the child has a single thread: the registries are used without the lock; nothing is allocated
        fifo_waiters().clear();
        for (const std::pair<int, int>& p : fifo_notify_pipes()) {
            ::close(p.first);
            ::close(p.second);
        }
        fifo_notify_pipes().clear();
        // the forking thread's own pipe is among those closed; its thread-local object is not touched here, as a
        // first access to it could allocate: its fork generation makes it make a new one (see QoreFifoNotifyPipe)
    }
};

// never destroyed, like the lock that it handles (qore#8458)
QoreNeverDestroyed<QoreFifoForkHandler> fifo_end_read_fork_handler;


//! returns the record of the pipe in fifo_end_read_pipes(), or the end; the lock must be held
std::vector<QoreFifoPipeEnd>::iterator qore_fifo_find_pipe(const QoreFifoId& id) {
    return std::find_if(fifo_end_read_pipes().begin(), fifo_end_read_pipes().end(),
        [&id] (const QoreFifoPipeEnd& p) { return p.id == id; });
}

//! removes the pipe from fifo_end_read_pipes(); the lock must be held
void qore_fifo_erase_pipe(const QoreFifoId& id) {
    auto i = qore_fifo_find_pipe(id);
    if (i != fifo_end_read_pipes().end()) {
        fifo_end_read_pipes().erase(i);
        fifo_end_read_pipe_count.store(fifo_end_read_pipes().size(), std::memory_order_release);
    }
}

//! returns true if the pipe's end was returned by a read after the descriptor with the given sequence number was set
//! (see qore_fifo_seq_set()); the lock must be held
bool qore_fifo_end_since(const QoreFifoId& id, uint64_t since) {
    auto i = qore_fifo_find_pipe(id);
    return i != fifo_end_read_pipes().end() && i->returned >= since;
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

uint64_t qore_fifo_seq_now() {
    return fifo_seq.load(std::memory_order_acquire);
}

uint64_t qore_fifo_seq_set() {
    return fifo_seq.fetch_add(1, std::memory_order_acq_rel) + 1;
}

void qore_fifo_end_read_set(int fd) {
    struct stat st;
    if (fd < 0 || fstat(fd, &st)) {
        return;
    }
    std::lock_guard<std::mutex> lock(fifo_end_read_lock());
    try {
        fifo_end_read_fds()[fd] = QoreFifoEndRead{st.st_dev, st.st_ino};
    } catch (std::bad_alloc&) {
        // the waits then miss the end, as before; the File's own reads still see it
        return;
    }
    fifo_end_read_count.store(fifo_end_read_fds().size(), std::memory_order_release);
}

void qore_fifo_pipe_end_read_record(int fd, uint64_t returned) {
    struct stat st;
    if (!qore_fifo_stat(fd, st)) {
        return;
    }
    QoreFifoId id(st);
    std::lock_guard<std::mutex> lock(fifo_end_read_lock());
    uint64_t recorded = fifo_seq.fetch_add(1, std::memory_order_acq_rel) + 1;
    auto i = qore_fifo_find_pipe(id);
    if (i == fifo_end_read_pipes().end()) {
        try {
            fifo_end_read_pipes().push_back(QoreFifoPipeEnd{id, returned, recorded});
        } catch (std::bad_alloc&) {
            // the other readers then miss the end, as before
            return;
        }
        fifo_end_read_pipe_count.store(fifo_end_read_pipes().size(), std::memory_order_release);
    } else {
        // the latest end: an earlier read's end that is recorded later does not make it older
        i->returned = std::max(i->returned, returned);
        i->recorded = recorded;
    }
    // the threads waiting for the pipe check it again: no wait reports the end that this read has returned
    for (const QoreFifoWaiter& w : fifo_waiters()) {
        if (w.id == id) {
            qore_fifo_notify(w.notify_fd);
        }
    }
}

void qore_fifo_end_read_clear(int fd) {
    if (!fifo_end_read_count.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lock(fifo_end_read_lock());
    fifo_end_read_fds().erase(fd);
    fifo_end_read_count.store(fifo_end_read_fds().size(), std::memory_order_release);
}

bool qore_fifo_pipe_end_read(int fd, uint64_t since) {
    if (!fifo_end_read_pipe_count.load(std::memory_order_acquire)) {
        return false;
    }
    struct stat st;
    if (!qore_fifo_stat(fd, st)) {
        return false;
    }
    QoreFifoId id(st);
    std::lock_guard<std::mutex> lock(fifo_end_read_lock());
    return qore_fifo_end_since(id, since);
}

void qore_fifo_pipe_end_read_clear(int fd, uint64_t seq) {
    if (!fifo_end_read_pipe_count.load(std::memory_order_acquire)) {
        return;
    }
    struct stat st;
    if (!qore_fifo_stat(fd, st)) {
        return;
    }
    QoreFifoId id(st);
    std::lock_guard<std::mutex> lock(fifo_end_read_lock());
    // an end recorded after the read started stays: the read found data or a writer before the last writer closed
    // and another File read the end
    auto i = qore_fifo_find_pipe(id);
    if (i != fifo_end_read_pipes().end() && i->recorded <= seq) {
        qore_fifo_erase_pipe(id);
    }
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
        std::lock_guard<std::mutex> lock(fifo_end_read_lock());
        if (qore_fifo_find_pipe(id) == fifo_end_read_pipes().end()) {
            return;
        }
    }
    // the descriptors are listed without the lock; a pipe that another descriptor of the process still reads stays
    // recorded
    if (qore_fifo_other_descriptor(fd, id)) {
        return;
    }
    std::lock_guard<std::mutex> lock(fifo_end_read_lock());
    qore_fifo_erase_pipe(id);
}

void qore_fifo_descriptor_closed(int fd) {
    // always under the lock, which a waiter takes to register before it checks its file again: either the waiter
    // sees the close, or this sees the waiter (closes are rare)
    std::lock_guard<std::mutex> lock(fifo_end_read_lock());
    // a waiter of another file that has been given the same number meanwhile checks its file again, and waits again
    for (const QoreFifoWaiter& w : fifo_waiters()) {
        if (w.fd == fd) {
            qore_fifo_notify(w.notify_fd);
        }
    }
}

int qore_fifo_wait_register(int fd, uint64_t since, int& notify_fd) {
    notify_fd = -1;
    struct stat st;
    if (fd < 0) {
        errno = EBADF;
        return QORE_FIFO_WAIT_ERROR;
    }
    if (fstat(fd, &st)) {
        return QORE_FIFO_WAIT_ERROR;
    }
    if (!qore_stat_poll_misses_hangup(st)) {
        return QORE_FIFO_WAIT_PLAIN;
    }
    if (!fifo_notify_pipe.get()) {
        return QORE_FIFO_WAIT_PLAIN;
    }
    QoreFifoId id(st);
    std::lock_guard<std::mutex> lock(fifo_end_read_lock());
    // checked under the lock that the recording of an end takes, so that an end is either seen here or signalled
    if (qore_fifo_end_since(id, since)) {
        return QORE_FIFO_WAIT_END;
    }
    try {
        fifo_waiters().push_back(QoreFifoWaiter{id, fd, fifo_notify_pipe.write_fd});
    } catch (std::bad_alloc&) {
        return QORE_FIFO_WAIT_PLAIN;
    }
    notify_fd = fifo_notify_pipe.read_fd;
    return QORE_FIFO_WAIT_REGISTERED;
}

void qore_fifo_wait_unregister() {
    {
        std::lock_guard<std::mutex> lock(fifo_end_read_lock());
        int wfd = fifo_notify_pipe.write_fd;
        auto i = std::find_if(fifo_waiters().begin(), fifo_waiters().end(),
            [wfd] (const QoreFifoWaiter& w) { return w.notify_fd == wfd; });
        if (i != fifo_waiters().end()) {
            fifo_waiters().erase(i);
        }
    }
    // nothing signals the pipe any more: it is empty for the next wait
    fifo_notify_pipe.drain();
}

//! marks the descriptors to be read whose end a read has returned; returns their number
static int qore_fifo_end_read_marks(const struct pollfd* fds, nfds_t nfds, std::vector<char>& marks) {
    if (!fifo_end_read_count.load(std::memory_order_acquire)) {
        return 0;
    }
    int count = 0;
    std::lock_guard<std::mutex> lock(fifo_end_read_lock());
    for (nfds_t i = 0; i < nfds; ++i) {
        if (fds[i].fd < 0 || !(fds[i].events & (POLLIN | POLLRDNORM))) {
            continue;
        }
        auto it = fifo_end_read_fds().find(fds[i].fd);
        if (it == fifo_end_read_fds().end()) {
            continue;
        }
        struct stat st;
        if (fstat(fds[i].fd, &st) || st.st_dev != it->second.dev || st.st_ino != it->second.ino) {
            // the descriptor was closed without the File, and its number may have been given to another one
            fifo_end_read_fds().erase(it);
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
    fifo_end_read_count.store(fifo_end_read_fds().size(), std::memory_order_release);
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
