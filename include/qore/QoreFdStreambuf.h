/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreFdStreambuf.h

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

#ifndef _QORE_FD_STREAMBUF_H
#define _QORE_FD_STREAMBUF_H

/** @file QoreFdStreambuf.h
    Provides a descriptor-backed @c std::streambuf and convenience @c std::istream / @c std::ostream
    wrappers that open files with @c O_CLOEXEC and move their descriptor off standard descriptor
    numbers 0, 1 and 2 via q_move_from_standard_descriptor().
*/

#include <qore/QoreLib.h>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <istream>
#include <ostream>
#include <streambuf>
#include <sys/stat.h>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

//! A buffered @c std::streambuf backed by a file descriptor moved off standard descriptor numbers 0, 1 and 2
/** Binary modules that need C++ stream I/O (such as @c std::getline() or formatted @c std::ostream output)
    can use this class (or the @ref QoreFdIStream and @ref QoreFdOStream convenience wrappers) instead of
    @c std::ifstream / @c std::ofstream so that a file opened while a standard descriptor of the process is
    closed never takes descriptor number 0, 1 or 2 (see q_move_from_standard_descriptor()).

    The descriptor is opened with @c O_CLOEXEC on POSIX platforms and closed automatically on destruction.

    @since %Qore 3.0
*/
class QoreFdStreambuf : public std::streambuf {
public:
    //! Default buffer size in bytes for input and output buffering
    static constexpr size_t BufSize = 8192;

    //! Number of putback characters preserved in the input buffer
    static constexpr size_t PutbackSize = 8;

    //! Constructs a closed stream buffer
    QoreFdStreambuf() noexcept {
        resetBuffers();
    }

    //! Adopts an already-open file descriptor, moving it off standard descriptor numbers 0-2
    /** @param raw_fd a file descriptor owned by the caller (or -1 for a closed buffer); if \a raw_fd is 0, 1 or 2
        it is moved with q_move_from_standard_descriptor().  If the move fails, \a raw_fd is closed, the buffer
        remains closed, and getErrno() returns the error number.
    */
    explicit QoreFdStreambuf(int raw_fd) noexcept {
        resetBuffers();
        if (raw_fd >= 0) {
            fd = q_move_from_standard_descriptor(raw_fd);
            if (fd < 0) {
                last_errno = errno;
            }
        }
    }

    QoreFdStreambuf(const QoreFdStreambuf&) = delete;
    QoreFdStreambuf& operator=(const QoreFdStreambuf&) = delete;

    //! Flushes any buffered output and closes the owned descriptor if open
    ~QoreFdStreambuf() override {
        close();
    }

    //! Opens a file with @c O_CLOEXEC and moves the descriptor off standard descriptor numbers 0-2
    /** @param path filesystem path to open
        @param flags @c open() flags (such as @c O_RDONLY or @c O_WRONLY | @c O_CREAT | @c O_TRUNC); @c O_CLOEXEC
        is added automatically on POSIX platforms
        @param mode file creation mode used when @c O_CREAT is in \a flags (default @c 0666)

        @return @c true on success, @c false on error (with @c errno and getErrno() set and no descriptor leaked)
    */
    bool open(const char* path, int flags, int mode = 0666) noexcept {
        close();
        last_errno = 0;
        if (!path) {
            last_errno = EINVAL;
            errno = EINVAL;
            return false;
        }
#ifdef O_CLOEXEC
        flags |= O_CLOEXEC;
#endif
#ifdef _WIN32
        flags |= _O_BINARY;
        int new_fd = ::_open(path, flags, mode);
#else
        int new_fd;
        do {
            new_fd = ::open(path, flags, static_cast<mode_t>(mode));
        } while (new_fd < 0 && errno == EINTR);
#endif
        if (new_fd < 0) {
            last_errno = errno;
            return false;
        }
        fd = q_move_from_standard_descriptor(new_fd);
        if (fd < 0) {
            last_errno = errno;
            return false;
        }
        resetBuffers();
        return true;
    }

    //! Returns @c true if the stream buffer currently owns an open file descriptor
    bool is_open() const noexcept {
        return fd >= 0;
    }

    //! Returns the owned file descriptor, or -1 if closed
    int getFd() const noexcept {
        return fd;
    }

    //! Returns the @c errno value recorded by the most recent failed operation (or 0)
    int getErrno() const noexcept {
        return last_errno;
    }

    //! Flushes buffered output and closes the owned descriptor
    /** @return @c true if flushing and closing succeeded (or the buffer was already closed), @c false on error
    */
    bool close() noexcept {
        if (fd < 0) {
            return true;
        }
        bool ok = flushOutput();
        int flush_err = ok ? 0 : last_errno;
        int close_rc;
#ifdef _WIN32
        close_rc = ::_close(fd);
#else
        do {
            close_rc = ::close(fd);
        } while (close_rc < 0 && errno == EINTR);
#endif
        fd = -1;
        resetBuffers();
        if (close_rc < 0) {
            if (ok) {
                last_errno = errno;
            }
            ok = false;
        } else if (!ok) {
            last_errno = flush_err;
            errno = flush_err;
        }
        return ok;
    }

protected:
    int_type underflow() override {
        if (gptr() < egptr()) {
            return traits_type::to_int_type(*gptr());
        }
        if (fd < 0) {
            return traits_type::eof();
        }
        size_t n_putback = static_cast<size_t>(gptr() - eback());
        if (n_putback > PutbackSize) {
            n_putback = PutbackSize;
        }
        if (n_putback > 0) {
            std::memmove(in_buf + (PutbackSize - n_putback), gptr() - n_putback, n_putback);
        }
#ifdef _WIN32
        int n = ::_read(fd, in_buf + PutbackSize, static_cast<unsigned int>(BufSize));
#else
        ssize_t n;
        do {
            n = ::read(fd, in_buf + PutbackSize, BufSize);
        } while (n < 0 && errno == EINTR);
#endif
        if (n <= 0) {
            if (n < 0) {
                last_errno = errno;
            }
            return traits_type::eof();
        }
        setg(in_buf + (PutbackSize - n_putback), in_buf + PutbackSize, in_buf + PutbackSize + n);
        return traits_type::to_int_type(*gptr());
    }

    int_type overflow(int_type ch) override {
        if (fd < 0) {
            return traits_type::eof();
        }
        if (!flushOutput()) {
            return traits_type::eof();
        }
        if (!traits_type::eq_int_type(ch, traits_type::eof())) {
            *pptr() = traits_type::to_char_type(ch);
            pbump(1);
        }
        return traits_type::not_eof(ch);
    }

    std::streamsize xsputn(const char* s, std::streamsize count) override {
        if (fd < 0 || count <= 0) {
            return 0;
        }
        std::streamsize avail = epptr() - pptr();
        if (count <= avail) {
            std::memcpy(pptr(), s, static_cast<size_t>(count));
            pbump(static_cast<int>(count));
            return count;
        }
        if (!flushOutput()) {
            return 0;
        }
        if (static_cast<size_t>(count) >= BufSize) {
            return writeAll(s, static_cast<size_t>(count)) ? count : 0;
        }
        std::memcpy(pptr(), s, static_cast<size_t>(count));
        pbump(static_cast<int>(count));
        return count;
    }

    int sync() override {
        if (fd < 0) {
            return 0;
        }
        return flushOutput() ? 0 : -1;
    }

private:
    int fd = -1;
    int last_errno = 0;
    char in_buf[PutbackSize + BufSize];
    char out_buf[BufSize];

    void resetBuffers() noexcept {
        setg(in_buf + PutbackSize, in_buf + PutbackSize, in_buf + PutbackSize);
        setp(out_buf, out_buf + BufSize);
    }

    bool writeAll(const char* data, size_t len) noexcept {
        size_t written = 0;
        while (written < len) {
#ifdef _WIN32
            int n = ::_write(fd, data + written, static_cast<unsigned int>(len - written));
#else
            ssize_t n;
            do {
                n = ::write(fd, data + written, len - written);
            } while (n < 0 && errno == EINTR);
#endif
            if (n < 0) {
                last_errno = errno;
                return false;
            }
            if (n == 0) {
                last_errno = EIO;
                errno = EIO;
                return false;
            }
            written += static_cast<size_t>(n);
        }
        return true;
    }

    bool flushOutput() noexcept {
        std::ptrdiff_t n = pptr() - pbase();
        if (n > 0) {
            if (!writeAll(pbase(), static_cast<size_t>(n))) {
                return false;
            }
            setp(out_buf, out_buf + BufSize);
        }
        return true;
    }
};

//! Input stream backed by a @ref QoreFdStreambuf
/** Opens files with @c O_RDONLY | @c O_CLOEXEC and moves the descriptor off standard descriptor numbers 0-2.

    @since %Qore 3.0
*/
class QoreFdIStream : public std::istream {
public:
    //! Opens \a path for reading
    explicit QoreFdIStream(const char* path, int extra_flags = 0) : std::istream(nullptr) {
        init(&buf);
        if (!buf.open(path, O_RDONLY | extra_flags)) {
            setstate(std::ios::failbit);
        }
    }

    QoreFdIStream(const QoreFdIStream&) = delete;
    QoreFdIStream& operator=(const QoreFdIStream&) = delete;

    //! Returns @c true if the underlying file descriptor is open
    bool is_open() const noexcept {
        return buf.is_open();
    }

    //! Returns the owned file descriptor, or -1 if closed
    int getFd() const noexcept {
        return buf.getFd();
    }

    //! Returns the @c errno value recorded by the most recent failed operation (or 0)
    int getErrno() const noexcept {
        return buf.getErrno();
    }

    //! Closes the underlying file descriptor
    void close() {
        if (!buf.close()) {
            setstate(std::ios::failbit);
        }
    }

private:
    QoreFdStreambuf buf;
};

//! Output stream backed by a @ref QoreFdStreambuf
/** Opens files with @c O_WRONLY | @c O_CREAT | @c O_TRUNC | @c O_CLOEXEC and moves the descriptor off
    standard descriptor numbers 0-2.

    @since %Qore 3.0
*/
class QoreFdOStream : public std::ostream {
public:
    //! Opens \a path for writing
    explicit QoreFdOStream(const char* path, int flags = O_WRONLY | O_CREAT | O_TRUNC, int mode = 0666)
            : std::ostream(nullptr) {
        init(&buf);
        if (!buf.open(path, flags, mode)) {
            setstate(std::ios::failbit);
        }
    }

    QoreFdOStream(const QoreFdOStream&) = delete;
    QoreFdOStream& operator=(const QoreFdOStream&) = delete;

    //! Returns @c true if the underlying file descriptor is open
    bool is_open() const noexcept {
        return buf.is_open();
    }

    //! Returns the owned file descriptor, or -1 if closed
    int getFd() const noexcept {
        return buf.getFd();
    }

    //! Returns the @c errno value recorded by the most recent failed operation (or 0)
    int getErrno() const noexcept {
        return buf.getErrno();
    }

    //! Flushes buffered output and closes the underlying file descriptor
    void close() {
        if (!buf.close()) {
            setstate(std::ios::failbit);
        }
    }

private:
    QoreFdStreambuf buf;
};

#endif // _QORE_FD_STREAMBUF_H
