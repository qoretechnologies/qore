/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreFdStreambuf.cpp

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
#include <qore/QoreFdStreambuf.h>
#include "qore/intern/QoreOpenFlags.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <memory>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

struct QoreFdStreambuf::Priv {
    static constexpr size_t PutbackSize = 8;
    static constexpr size_t BufferSize = 8192;

    int fd = -1;
    int last_errno = 0;
    bool writable = false;
    std::unique_ptr<char[]> in_buf;
    std::unique_ptr<char[]> out_buf;

    bool writeAll(const char* data, size_t len, size_t* written_out = nullptr) {
        size_t total = 0;
        while (total < len) {
#ifdef _WIN32
            int chunk = static_cast<int>(std::min<size_t>(len - total, 0x7fffffff));
            int n = ::_write(fd, data + total, chunk);
#else
            ssize_t n = ::write(fd, data + total, len - total);
#endif
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                last_errno = errno;
                if (written_out) {
                    *written_out = total;
                }
                return false;
            }
            if (n == 0) {
                last_errno = EIO;
                if (written_out) {
                    *written_out = total;
                }
                return false;
            }
            total += static_cast<size_t>(n);
        }
        if (written_out) {
            *written_out = total;
        }
        return true;
    }
};

QoreFdStreambuf::QoreFdStreambuf() : priv(new Priv()) {
    setg(nullptr, nullptr, nullptr);
    setp(nullptr, nullptr);
}

QoreFdStreambuf::~QoreFdStreambuf() {
    close();
    delete priv;
}

bool QoreFdStreambuf::open(const char* path, int flags, mode_t mode) {
    close();
    priv->last_errno = 0;
    if (!path || !*path) {
        priv->last_errno = EINVAL;
        errno = EINVAL;
        return false;
    }

    int acc = flags & QORE_OPEN_ACCESS_MODE;
    if (acc != O_RDONLY && acc != O_WRONLY) {
        // single-direction stream: accept only O_RDONLY or O_WRONLY (reject O_RDWR and invalid access modes such as
        // O_WRONLY | O_RDWR) before open(2) so nothing is created or truncated
        priv->last_errno = EINVAL;
        errno = EINVAL;
        return false;
    }

#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
#ifdef _WIN32
    flags |= _O_BINARY;
#endif

    int new_fd;
#ifdef _WIN32
    do {
        new_fd = ::_open(path, flags, static_cast<int>(mode));
    } while (new_fd < 0 && errno == EINTR);
#else
    // a request that ends the wait for the partner of a named pipe is reported as ECANCELED here; the exception is
    // raised by the caller's next cancellation point
    new_fd = qore_cancellable_openat(AT_FDCWD, path, flags, static_cast<int>(mode), nullptr);
#endif

    if (new_fd < 0) {
        priv->last_errno = errno;
        return false;
    }

    new_fd = q_move_from_standard_descriptor(new_fd);
    if (new_fd < 0) {
        priv->last_errno = errno;
        return false;
    }

    priv->fd = new_fd;
    priv->writable = (acc == O_WRONLY);
    if (priv->writable) {
        if (!priv->out_buf) {
            priv->out_buf.reset(new char[Priv::BufferSize]);
        }
        setg(nullptr, nullptr, nullptr);
        setp(priv->out_buf.get(), priv->out_buf.get() + Priv::BufferSize);
    } else {
        if (!priv->in_buf) {
            priv->in_buf.reset(new char[Priv::PutbackSize + Priv::BufferSize]);
        }
        char* base = priv->in_buf.get() + Priv::PutbackSize;
        setg(base, base, base);
        setp(nullptr, nullptr);
    }
    return true;
}

bool QoreFdStreambuf::close() {
    if (priv->fd < 0) {
        return true;
    }
    bool ok = true;
    if (priv->writable && sync() != 0) {
        ok = false;
    }
    int fd_to_close = priv->fd;
    priv->fd = -1;
    priv->writable = false;
    setg(nullptr, nullptr, nullptr);
    setp(nullptr, nullptr);

    // Call close() once: on Linux (and POSIX in practice) the descriptor is already released on EINTR,
    // so retrying close() in a multithreaded process could close another thread's newly allocated descriptor.
#ifdef _WIN32
    int rc = ::_close(fd_to_close);
#else
    int rc = ::close(fd_to_close);
#endif
    if (rc < 0 && errno != EINTR) {
        if (ok) {
            priv->last_errno = errno;
        }
        ok = false;
    }
    return ok;
}

bool QoreFdStreambuf::is_open() const noexcept {
    return priv->fd >= 0;
}

int QoreFdStreambuf::getFd() const noexcept {
    return priv->fd;
}

int QoreFdStreambuf::getErrno() const noexcept {
    return priv->last_errno;
}

QoreFdStreambuf::int_type QoreFdStreambuf::underflow() {
    if (priv->fd < 0 || priv->writable) {
        return traits_type::eof();
    }
    if (gptr() < egptr()) {
        return traits_type::to_int_type(*gptr());
    }

    char* buf = priv->in_buf.get();
    size_t putback = static_cast<size_t>(gptr() - eback());
    if (putback > Priv::PutbackSize) {
        putback = Priv::PutbackSize;
    }
    if (putback > 0) {
        std::memmove(buf + (Priv::PutbackSize - putback), gptr() - putback, putback);
    }

    ssize_t n;
    do {
#ifdef _WIN32
        n = ::_read(priv->fd, buf + Priv::PutbackSize, static_cast<unsigned int>(Priv::BufferSize));
#else
        n = ::read(priv->fd, buf + Priv::PutbackSize, Priv::BufferSize);
#endif
    } while (n < 0 && errno == EINTR);

    if (n <= 0) {
        if (n < 0) {
            priv->last_errno = errno;
        }
        return traits_type::eof();
    }

    setg(buf + (Priv::PutbackSize - putback), buf + Priv::PutbackSize, buf + Priv::PutbackSize + n);
    return traits_type::to_int_type(*gptr());
}

QoreFdStreambuf::int_type QoreFdStreambuf::overflow(int_type ch) {
    if (priv->fd < 0 || !priv->writable) {
        return traits_type::eof();
    }
    if (pptr() > pbase()) {
        if (!priv->writeAll(pbase(), static_cast<size_t>(pptr() - pbase()))) {
            return traits_type::eof();
        }
        setp(priv->out_buf.get(), priv->out_buf.get() + Priv::BufferSize);
    }
    if (!traits_type::eq_int_type(ch, traits_type::eof())) {
        *pptr() = traits_type::to_char_type(ch);
        pbump(1);
    }
    return traits_type::not_eof(ch);
}

std::streamsize QoreFdStreambuf::xsputn(const char* s, std::streamsize count) {
    if (priv->fd < 0 || !priv->writable || count <= 0) {
        return 0;
    }
    size_t avail = static_cast<size_t>(epptr() - pptr());
    if (static_cast<size_t>(count) <= avail) {
        std::memcpy(pptr(), s, static_cast<size_t>(count));
        pbump(static_cast<int>(count));
        return count;
    }
    // flush buffered bytes first, then write large payload directly
    if (pptr() > pbase()) {
        if (!priv->writeAll(pbase(), static_cast<size_t>(pptr() - pbase()))) {
            return 0;
        }
        setp(priv->out_buf.get(), priv->out_buf.get() + Priv::BufferSize);
    }
    if (static_cast<size_t>(count) >= Priv::BufferSize) {
        size_t written = 0;
        priv->writeAll(s, static_cast<size_t>(count), &written);
        return static_cast<std::streamsize>(written);
    }
    std::memcpy(pptr(), s, static_cast<size_t>(count));
    pbump(static_cast<int>(count));
    return count;
}

int QoreFdStreambuf::sync() {
    if (priv->fd < 0 || !priv->writable) {
        return 0;
    }
    if (pptr() > pbase()) {
        if (!priv->writeAll(pbase(), static_cast<size_t>(pptr() - pbase()))) {
            return -1;
        }
        setp(priv->out_buf.get(), priv->out_buf.get() + Priv::BufferSize);
    }
    return 0;
}

QoreFdStreambuf::pos_type QoreFdStreambuf::seekoff(off_type off, std::ios_base::seekdir dir,
        std::ios_base::openmode which) {
    if (priv->fd < 0 || priv->writable || !(which & std::ios_base::in)) {
        return pos_type(off_type(-1));
    }
    int whence;
    if (dir == std::ios_base::beg) {
        whence = SEEK_SET;
    } else if (dir == std::ios_base::cur) {
        whence = SEEK_CUR;
    } else if (dir == std::ios_base::end) {
        whence = SEEK_END;
    } else {
        return pos_type(off_type(-1));
    }

    off_type unread = static_cast<off_type>(egptr() - gptr());
    if (whence == SEEK_CUR && off == 0) {
#ifdef _WIN32
        __int64 os_pos = ::_lseeki64(priv->fd, 0, SEEK_CUR);
#else
        off_t os_pos = ::lseek(priv->fd, 0, SEEK_CUR);
#endif
        if (os_pos < 0) {
            priv->last_errno = errno;
            return pos_type(off_type(-1));
        }
        return pos_type(static_cast<off_type>(os_pos) - unread);
    }

    off_type target = off;
    if (whence == SEEK_CUR) {
        target -= unread;
    }
#ifdef _WIN32
    __int64 new_pos = ::_lseeki64(priv->fd, static_cast<__int64>(target), whence);
#else
    off_t new_pos = ::lseek(priv->fd, static_cast<off_t>(target), whence);
#endif
    if (new_pos < 0) {
        priv->last_errno = errno;
        return pos_type(off_type(-1));
    }
    char* base = priv->in_buf.get() + Priv::PutbackSize;
    setg(base, base, base);
    return pos_type(static_cast<off_type>(new_pos));
}

QoreFdStreambuf::pos_type QoreFdStreambuf::seekpos(pos_type pos, std::ios_base::openmode which) {
    return seekoff(off_type(pos), std::ios_base::beg, which);
}

QoreFdStreamBase::QoreFdStreamBase() = default;
QoreFdStreamBase::~QoreFdStreamBase() = default;

QoreFdIStream::QoreFdIStream() : QoreFdStreamBase(), std::istream(&buf) {
}

QoreFdIStream::QoreFdIStream(const char* path) : QoreFdStreamBase(), std::istream(&buf) {
    open(path);
}

QoreFdIStream::QoreFdIStream(const std::string& path) : QoreFdStreamBase(), std::istream(&buf) {
    open(path.c_str());
}

QoreFdIStream::~QoreFdIStream() = default;

void QoreFdIStream::open(const char* path) {
    if (buf.open(path, O_RDONLY)) {
        clear();
    } else {
        setstate(std::ios_base::failbit);
    }
}

void QoreFdIStream::open(const std::string& path) {
    open(path.c_str());
}

void QoreFdIStream::close() {
    if (!buf.close()) {
        setstate(std::ios_base::failbit);
    }
}

bool QoreFdIStream::is_open() const noexcept {
    return buf.is_open();
}

int QoreFdIStream::getFd() const noexcept {
    return buf.getFd();
}

int QoreFdIStream::getErrno() const noexcept {
    return buf.getErrno();
}

QoreFdOStream::QoreFdOStream() : QoreFdStreamBase(), std::ostream(&buf) {
}

QoreFdOStream::QoreFdOStream(const char* path, int flags, mode_t mode) : QoreFdStreamBase(), std::ostream(&buf) {
    open(path, flags, mode);
}

QoreFdOStream::QoreFdOStream(const std::string& path, int flags, mode_t mode) : QoreFdStreamBase(), std::ostream(&buf) {
    open(path.c_str(), flags, mode);
}

QoreFdOStream::~QoreFdOStream() = default;

void QoreFdOStream::open(const char* path, int flags, mode_t mode) {
    if ((flags & QORE_OPEN_ACCESS_MODE) != O_WRONLY) {
        // refuse any access mode other than O_WRONLY (e.g. O_RDONLY, O_RDWR, O_WRONLY|O_RDWR) before ::open() so
        // O_CREAT|O_TRUNC cannot create or truncate the target
        buf.open(path, (flags & ~QORE_OPEN_ACCESS_MODE) | O_RDWR, mode);
        setstate(std::ios_base::failbit);
        return;
    }
    if (buf.open(path, flags, mode)) {
        clear();
    } else {
        setstate(std::ios_base::failbit);
    }
}

void QoreFdOStream::open(const std::string& path, int flags, mode_t mode) {
    open(path.c_str(), flags, mode);
}

void QoreFdOStream::close() {
    if (!buf.close()) {
        setstate(std::ios_base::failbit);
    }
}

bool QoreFdOStream::is_open() const noexcept {
    return buf.is_open();
}

int QoreFdOStream::getFd() const noexcept {
    return buf.getFd();
}

int QoreFdOStream::getErrno() const noexcept {
    return buf.getErrno();
}
