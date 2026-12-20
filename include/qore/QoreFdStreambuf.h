/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreFdStreambuf.h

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

#ifndef _QORE_FD_STREAMBUF_H
#define _QORE_FD_STREAMBUF_H

#include <qore/common.h>

#include <istream>
#include <ostream>
#include <streambuf>
#include <string>

#include <fcntl.h>
#include <sys/types.h>

//! Feature macro indicating that QoreFdStreambuf, QoreFdIStream, and QoreFdOStream are available (module API 2.4)
#define _QORE_HAS_FD_STREAMBUF 1

//! Descriptor-backed std::streambuf that opens files with O_CLOEXEC and moves descriptors off standard numbers 0-2
/** Binary modules that need C++ stream I/O (std::istream / std::ostream, std::getline, operator<<, etc.)
    should use @ref QoreFdIStream or @ref QoreFdOStream rather than std::ifstream / std::ofstream so that:
    - the opened descriptor always has FD_CLOEXEC set (POSIX), and
    - the descriptor is moved above 2 via q_move_from_standard_descriptor() whenever standard descriptor
      0, 1, or 2 was closed in the process (qore#8540, qore#8639).

    Limitations:
    - Single-direction only: QoreFdStreambuf::open() accepts only O_RDONLY or O_WRONLY (rejecting O_RDWR and
      invalid access modes with EINVAL); QoreFdIStream always opens with O_RDONLY, and QoreFdOStream::open()
      accepts only O_WRONLY (rejecting O_RDONLY, O_RDWR, and O_WRONLY | O_RDWR with EINVAL without creating or
      truncating the target).
    - Seeking is supported on read-only streams via lseek() (tellg() / seekg() return -1 on non-seekable
      descriptors such as pipes and FIFOs); output seeking is not supported (tellp() returns -1).
    - Non-copyable and non-movable.
    - The destructor calls close() (noexcept); write/flush errors during destruction are swallowed.
      Callers writing to a QoreFdOStream should call close() explicitly and check the stream state.
    - On Windows, files are opened in binary mode (_O_BINARY), so CRLF translation is not performed.

    @since %Qore 3.0 (additive in module API 2.4)
*/
class DLLEXPORT QoreFdStreambuf : public std::streambuf {
public:
    //! Creates a closed streambuf
    QoreFdStreambuf();

    //! Destroys the streambuf, flushing and closing any open descriptor (noexcept; errors swallowed)
    ~QoreFdStreambuf() override;

    QoreFdStreambuf(const QoreFdStreambuf&) = delete;
    QoreFdStreambuf& operator=(const QoreFdStreambuf&) = delete;
    QoreFdStreambuf(QoreFdStreambuf&&) = delete;
    QoreFdStreambuf& operator=(QoreFdStreambuf&&) = delete;

    //! Opens a file with O_CLOEXEC and moves the descriptor off 0-2 via q_move_from_standard_descriptor()
    /** @param path filesystem path to open (must not be nullptr)
        @param flags open(2) flags; must have access mode (flags & (O_RDONLY | O_WRONLY | O_RDWR)) equal to O_RDONLY or O_WRONLY
        (O_RDWR and invalid access modes are rejected with EINVAL); O_CLOEXEC (POSIX) and _O_BINARY (Windows)
        are added automatically
        @param mode file creation mode used when O_CREAT is set (default 0666)

        @return true on success, false on failure (getErrno() holds the errno)
    */
    bool open(const char* path, int flags, mode_t mode = 0666);

    //! Flushes any buffered output and closes the descriptor
    /** @return true on success (or if already closed), false if flushing or close() failed (getErrno() set)
    */
    bool close();

    //! Returns true if a descriptor is currently open
    bool is_open() const noexcept;

    //! Returns the underlying file descriptor, or -1 if closed
    int getFd() const noexcept;

    //! Returns the last errno captured from a failed open/read/write/close/seek, or 0
    /** A failed seek sets it too: a seek (or tellg()) on a pipe or FIFO leaves \c ESPIPE, and a seek to a negative
        position leaves \c EINVAL.  A seek that is refused without a system call (a closed or write stream, or a
        seek that does not ask for the input area) leaves it unchanged.  Only open() resets it; a successful read,
        write, seek or close does not.
    */
    int getErrno() const noexcept;

protected:
    int_type underflow() override;
    int_type overflow(int_type ch = traits_type::eof()) override;
    std::streamsize xsputn(const char* s, std::streamsize count) override;
    int sync() override;
    pos_type seekoff(off_type off, std::ios_base::seekdir dir,
        std::ios_base::openmode which = std::ios_base::in | std::ios_base::out) override;
    pos_type seekpos(pos_type pos,
        std::ios_base::openmode which = std::ios_base::in | std::ios_base::out) override;

private:
    struct Priv;
    Priv* priv;
};

//! Base-from-member helper holding the QoreFdStreambuf for QoreFdIStream and QoreFdOStream
/** QoreFdIStream and QoreFdOStream construct and destroy this base out-of-line inside libqore (external modules
    do not reference QoreFdStreamBase symbols directly). Marked @c DLLEXPORT to satisfy dll-interface base-class
    rules (e.g., MSVC C4275) for the exported QoreFdIStream and QoreFdOStream subclasses.
    Not intended for direct instantiation by external callers.

    @since %Qore 3.0 (additive in module API 2.4)
*/
struct DLLEXPORT QoreFdStreamBase {
    QoreFdStreambuf buf;

    QoreFdStreamBase();
    ~QoreFdStreamBase();

    QoreFdStreamBase(const QoreFdStreamBase&) = delete;
    QoreFdStreamBase& operator=(const QoreFdStreamBase&) = delete;
    QoreFdStreamBase(QoreFdStreamBase&&) = delete;
    QoreFdStreamBase& operator=(QoreFdStreamBase&&) = delete;
};

//! Input stream backed by QoreFdStreambuf (O_CLOEXEC + moved off standard descriptors 0-2)
/** Non-copyable and non-movable; seeking (tellg()/seekg()) is supported on seekable descriptors and returns -1 on
    non-seekable descriptors such as pipes and FIFOs.

    @since %Qore 3.0 (additive in module API 2.4)
*/
class DLLEXPORT QoreFdIStream : private QoreFdStreamBase, public std::istream {
public:
    //! Creates a closed input stream
    QoreFdIStream();

    //! Creates and opens an input stream for reading
    explicit QoreFdIStream(const char* path);

    //! Creates and opens an input stream for reading
    explicit QoreFdIStream(const std::string& path);

    //! Destroys the input stream, closing any open descriptor
    ~QoreFdIStream() override;

    QoreFdIStream(const QoreFdIStream&) = delete;
    QoreFdIStream& operator=(const QoreFdIStream&) = delete;
    QoreFdIStream(QoreFdIStream&&) = delete;
    QoreFdIStream& operator=(QoreFdIStream&&) = delete;

    //! Opens the file for reading; sets failbit on failure
    void open(const char* path);

    //! Opens the file for reading; sets failbit on failure
    void open(const std::string& path);

    //! Closes the stream; sets failbit if closing fails
    void close();

    //! Returns true if the stream is open
    bool is_open() const noexcept;

    //! Returns the underlying file descriptor, or -1 if closed
    int getFd() const noexcept;

    //! Returns the last errno captured on failure, or 0
    int getErrno() const noexcept;
};

//! Output stream backed by QoreFdStreambuf (O_CLOEXEC + moved off standard descriptors 0-2)
/** Non-copyable and non-movable; seeking is unsupported (tellp() returns -1).
    Call close() explicitly and check the stream state (<tt>if (!stream)</tt>) to detect flush/write errors.

    @since %Qore 3.0 (additive in module API 2.4)
*/
class DLLEXPORT QoreFdOStream : private QoreFdStreamBase, public std::ostream {
public:
    //! Creates a closed output stream
    QoreFdOStream();

    //! Creates and opens an output stream for writing (O_WRONLY | O_CREAT | O_TRUNC by default)
    explicit QoreFdOStream(const char* path, int flags = O_WRONLY | O_CREAT | O_TRUNC, mode_t mode = 0666);

    //! Creates and opens an output stream for writing (O_WRONLY | O_CREAT | O_TRUNC by default)
    explicit QoreFdOStream(const std::string& path, int flags = O_WRONLY | O_CREAT | O_TRUNC, mode_t mode = 0666);

    //! Destroys the output stream, flushing and closing any open descriptor
    ~QoreFdOStream() override;

    QoreFdOStream(const QoreFdOStream&) = delete;
    QoreFdOStream& operator=(const QoreFdOStream&) = delete;
    QoreFdOStream(QoreFdOStream&&) = delete;
    QoreFdOStream& operator=(QoreFdOStream&&) = delete;

    //! Opens the file for writing; sets failbit on failure (access mode must be O_WRONLY; others fail with EINVAL)
    void open(const char* path, int flags = O_WRONLY | O_CREAT | O_TRUNC, mode_t mode = 0666);

    //! Opens the file for writing; sets failbit on failure (access mode must be O_WRONLY; others fail with EINVAL)
    void open(const std::string& path, int flags = O_WRONLY | O_CREAT | O_TRUNC, mode_t mode = 0666);

    //! Flushes and closes the stream; sets failbit if flushing or closing fails
    void close();

    //! Returns true if the stream is open
    bool is_open() const noexcept;

    //! Returns the underlying file descriptor, or -1 if closed
    int getFd() const noexcept;

    //! Returns the last errno captured on failure, or 0
    int getErrno() const noexcept;
};

#endif // _QORE_FD_STREAMBUF_H
