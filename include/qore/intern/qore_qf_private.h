/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_qf_private.h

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

#ifndef _QORE_INTERN_QORE_QF_PRIVATE_H
#define _QORE_INTERN_QORE_QF_PRIVATE_H

#include "qore/intern/QC_Queue.h"
#include "qore/intern/QoreAllocFailure.h"
#ifdef HAVE_TERMIOS_H
#include "qore/intern/QC_TermIOS.h"
#endif

#include "qore/intern/QoreMarkerBoundary.h"
#include "qore/intern/StringReaderHelper.h"
#include "qore/intern/qore_string_private.h"
#include "qore/intern/ql_debug.h"
#include "qore/AbstractPollState.h"
#include "qore/intern/QorePollCompat.h"
#include "qore/intern/QoreForkHandlers.h"
#include <qore/QoreSandboxManager.h>
#include "qore/QoreSharedObject.h"

#include <algorithm>
#include <atomic>
#include <new>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <climits>
#include <cstring>
#include <string>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#if defined HAVE_POLL
#include <poll.h>
#elif defined HAVE_SYS_SELECT_H
#include <sys/select.h>
#elif (defined _WIN32 || defined __WIN32__) && ! defined __CYGWIN__
#define HAVE_SELECT 1
#else
#error no async I/O APIs available
#endif

#ifndef DEFAULT_FILE_BUFSIZE
#define DEFAULT_FILE_BUFSIZE 16384
#endif

//! Tracks the timeout of a synchronous file read with the monotonic clock
class qore_file_read_deadline {
public:
    DLLLOCAL qore_file_read_deadline(int timeout_ms)
            : timeout_ms(timeout_ms), deadline_us(timeout_ms >= 0
                ? q_get_monotonic_us() + static_cast<int64>(timeout_ms) * 1000 : 0) {
    }

    //! Returns true and sets the remaining poll timeout (-1 for none), or false if the deadline has expired.
    /** The poll is not bounded for cancellation: a cancellation request ends it at once (see
        qore_cancellable_poll()).
    */
    DLLLOCAL bool getPollTimeout(int& poll_timeout_ms) {
        if (timeout_ms < 0) {
            poll_timeout_ms = -1;
            return true;
        }

        // A zero timeout gets exactly one immediate readiness/read attempt.
        if (!timeout_ms) {
            if (!zero_poll_pending) {
                return false;
            }
            zero_poll_pending = false;
            poll_timeout_ms = 0;
            return true;
        }

        int64 remaining_us = deadline_us - q_get_monotonic_us();
        if (remaining_us <= 0) {
            return false;
        }

        int64 remaining_ms = (remaining_us + 999) / 1000;
        poll_timeout_ms = static_cast<int>(std::min<int64>(remaining_ms, INT_MAX));
        return true;
    }

    DLLLOCAL bool expired() const {
        if (timeout_ms < 0) {
            return false;
        }
        if (!timeout_ms) {
            return !zero_poll_pending;
        }
        return q_get_monotonic_us() >= deadline_us;
    }

    DLLLOCAL int getTimeout() const {
        return timeout_ms;
    }

private:
    int timeout_ms;
    int64 deadline_us;
    bool zero_poll_pending = true;
};

struct qore_qf_private;

//! gives the internal code access to the private implementation of a QoreFile without a change of the public header
/** The pointer is a protected member of QoreFile; a member pointer to it is taken in a class derived from QoreFile,
    which is never instantiated
*/
class QoreFilePrivateAccess : public QoreFile {
public:
    //! the type of the member pointer of the private implementation
    typedef qore_qf_private* QoreFile::* priv_member_t;

    //! returns the member pointer of the private implementation
    DLLLOCAL static priv_member_t privMember() {
        return &QoreFilePrivateAccess::priv;
    }

private:
    DLLLOCAL QoreFilePrivateAccess() = delete;
};

//! The record of an open file description that File objects share after File::redirect() (qore#8338)
/** File::redirect() is the only way that Qore code can make two File objects share an open file description; the
    files then share this record, so that a mark of the record reaches every File of the description, also a File that
    joined it before a standard stream did.  The mark tells that a standard stream (stdin, stdout, stderr, or a File
    whose descriptor is number 0, 1 or 2) shares or shared the description.

    The mark is never cleared while the record exists (fails closed): once a standard stream took part in a redirect
    with a File of the description, every File that keeps sharing the record stays refused by the standard-stream
    rule, also after the standard stream was redirected elsewhere and the description no longer is a standard
    stream's (ex: a capture File that a host redirected stdout onto and back).  Whether a description still refers to
    a standard stream cannot be decided reliably from the descriptors: another descriptor of the process (made by a
    module, a duplicate that the File tracking does not see, a child that shares it) can keep it a standard stream's.
    A File leaves the record, and with it the mark, only when its own descriptor is closed or replaced (close(),
    open(), a redirect onto another description) or when it is destroyed; the record is freed with its last File.

    The pointer of a File to its record is read and changed with the lock of the File held; the mark is atomic, as the
    Files of a description are locked independently
*/
class QoreFileDescriptionShare {
public:
    DLLLOCAL QoreFileDescriptionShare() = default;

    //! marks the description as one that a standard stream shares
    DLLLOCAL void setStandard() {
        standard.store(true, std::memory_order_release);
    }

    //! returns true if a standard stream shares or shared the description
    DLLLOCAL bool isStandard() const {
        return standard.load(std::memory_order_acquire);
    }

    DLLLOCAL void ref() {
        refs.fetch_add(1, std::memory_order_relaxed);
    }

    DLLLOCAL void deref() {
        if (refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            delete this;
        }
    }

private:
    std::atomic<bool> standard{false};
    std::atomic<int> refs{1};

    DLLLOCAL ~QoreFileDescriptionShare() = default;
};

//! a field of a File that a read reads or writes without the File's lock (qore#8413)
/** ReadOnlyFile::read() reads without the lock (see readString()) while close(), open() and redirect() change the
    descriptor with it, and a read of another thread can take the end of a named pipe (adoptFifoEndRead()).  The loads
    and stores are relaxed atomics, which compile to the plain loads and stores of the locked paths: a read that waits
    without the lock needs no ordering from them, as it learns of a close through the waiters' registry, whose lock
    orders the closer's stores before the waiter's check after its registration (see waitFifoReadable() and
    qore_fifo_descriptor_closed()); a value read meanwhile is a snapshot that the read checks again then
*/
template <typename T>
class QoreFileRelaxedField {
public:
    DLLLOCAL QoreFileRelaxedField(T v) : v(v) {
    }

    DLLLOCAL operator T() const {
        return v.load(std::memory_order_relaxed);
    }

    DLLLOCAL QoreFileRelaxedField& operator=(T n) {
        v.store(n, std::memory_order_relaxed);
        return *this;
    }

    QoreFileRelaxedField(const QoreFileRelaxedField&) = delete;
    QoreFileRelaxedField& operator=(const QoreFileRelaxedField&) = delete;

private:
    std::atomic<T> v;
};

//! Bytes read past a lone carriage return on a descriptor that cannot seek (#8914).
/** readData() can run without the File lock, and stdin and stdin_stream have separate File locks.
    Hold this lock only while changing the bytes, never while waiting for I/O.
*/
class QoreFileLookahead {
public:
    DLLLOCAL bool available() const {
        return pending.load(std::memory_order_relaxed);
    }

    DLLLOCAL void putBack(const char* data, size_t len) {
        AutoLocker al(m);
        bytes.insert(0, data, len);
        pending.store(true, std::memory_order_relaxed);
    }

    DLLLOCAL size_t take(void* dest, size_t limit) {
        if (!available() || !limit) {
            return 0;
        }
        AutoLocker al(m);
        size_t n = std::min(limit, bytes.size());
        memcpy(dest, bytes.data(), n);
        bytes.erase(0, n);
        pending.store(!bytes.empty(), std::memory_order_relaxed);
        return n;
    }

    DLLLOCAL void clear() {
        AutoLocker al(m);
        bytes.clear();
        pending.store(false, std::memory_order_relaxed);
    }

private:
    QoreThreadLock m;
    std::string bytes;
    std::atomic<bool> pending{false};
};

struct qore_qf_private {
    QoreFileLookahead local_lookahead;
    //! Set once at construction. The two standard input objects read from the same descriptor.
    QoreFileLookahead* lookahead = &local_lookahead;
    //! the descriptor; read without the lock by ReadOnlyFile::read() (see QoreFileRelaxedField)
    QoreFileRelaxedField<int> fd{-1};
    //! true if the file is open; read without the lock by ReadOnlyFile::read() (see QoreFileRelaxedField)
    QoreFileRelaxedField<bool> is_open{false};
    //! a file made from a descriptor (stdin, stdout, stderr, the ends of File::getPipe()), which cannot be reopened
    bool special_file = false;
    //! a special file that owns its descriptor (the ends of File::getPipe()): it is closed by close() and with the
    //! object, while the descriptors of the standard streams are never closed
    bool owned_special = false;
    //! the record of the open file description that the file shares with other File objects after
    //! File::redirect(), or nullptr if it shares none (qore#8338); protected by the lock
    QoreFileDescriptionShare* desc_share = nullptr;
    //! an unnamed file opened with openUnnamed() that has not been linked to a name yet (qore#8259)
    bool unnamed = false;
    //! true if a sandbox filesystem policy governed the creation of the unnamed file (qore#8259)
    bool unnamed_policy = false;
    //! the canonical path of the directory of the unnamed file, if a policy governed its creation (qore#8259)
    std::string unnamed_dir;
    const QoreEncoding* charset;
    //! what text read that is not valid in the encoding gives (the encoding_errors option; qore#6604)
    qore_encoding_errors_t encoding_errors = qore_encoding_errors_t::RAISE;
    std::string filename;
    //! the process's current directory that the file name derives from (a file opened with Dir::openFile() in a Dir
    //! object whose path derives from it), or empty (qore#7662)
    std::string cwd_base;
    mutable QoreThreadLock m;
    //! protects event_queue and event_arg for the registration walks (qore#7882)
    /** Taken only briefly, inside \c m when they are changed, and alone by getValuesForCheck(), which so reads them
        also while \c m is held across I/O (a read that blocks); no blocking call is made and no value is released
        while it is held, and the only lock taken with it held is the event queue's (by the visitor), which a queue
        holds only briefly.  The code that reads them with \c m held needs no other lock, as every
        change takes \c m too.
    */
    mutable QoreThreadLock event_m;
    Queue* event_queue = nullptr;
    //! argument for the event queue
    QoreValue event_arg{};
    //! if data should be included in file events
    bool event_data = false;
    bool in_non_block = false;
    //! true once data has been read from the descriptor opened: the start of the text of a file that is not a
    //! regular file is behind (see atTextStart())
    /** Set by every read of the descriptor (noteReadResult()), also by the reads made without the lock
        (ReadOnlyFile::read() through readData(), FileInputStream), so it is atomic; it guards no other data, so its
        accesses are relaxed.  Cleared with the lock held when the descriptor changes (open(), redirect())
    */
    mutable std::atomic<bool> data_read{false};
    //! true once data has been read from the descriptor since it was set, its text reset or a seek of the File
    //! (setPos(), the seeks that give bytes back): the position is known to be after the start of the text, which is
    //! then not checked again with a system call (see atTextStart(); qore#8779)
    /** Set by every read that returns data (noteReadResult()), also by the reads made without the lock, so it is
        atomic; it guards no other data, so its accesses are relaxed.  Cleared with the lock held by resetText() and
        by every seek of the File that can return to the start of the file (resetPosition()).  A change of the
        position made outside the File (a seek of its descriptor by other code or of the open file description that
        it shares with another descriptor) is seen at the next seek of the File.

        A read made without the lock (ReadOnlyFile::read(), FileInputStream) that a seek of the File to the start of
        the file overtakes (made between the system call of the read and its note here) sets it after the seek
        cleared it, so that the File is taken to be after the start at offset 0, and a byte order mark there is read
        as text, until the next seek or reset of the text.  In a generic Unicode encoding (\c "UTF-16", \c "UTF-32"),
        if no byte order was taken from a mark before (line_bom_enc: the racing read started after the start of the
        file, ex: after setPos() to another offset), the text is then also read in the big-endian byte order (see
        getTextEncoding()): after a little-endian mark, the mark and the text after it are read with the wrong byte
        order, which gives wrong characters in \c "UTF-16" and an \c INVALID-ENCODING exception in \c "UTF-32".
        The position of a File read and positioned in two threads
        at once is not defined anyway; the flag is not given a count of the seeks, which every read would pay for in
        every encoding, for this case
    */
    mutable std::atomic<bool> start_passed{false};
    //! true once a read of the descriptor, a named pipe on Darwin, has returned the end of the pipe
    /** select(2), the wait that reports the end of a named pipe on Darwin (see QorePollCompat.h), reports it only
        until a read has returned it, while read(2) returns the end again as long as the pipe has no writer; while
        this is set, a read with a wait therefore returns the end again unless the pipe has data at once (see
        readData()), a check for data reports the end at once, and the descriptor is recorded with
        qore_fifo_end_read_set(), so that the waits on it (Socket::poll(), the event loop, stream waits) report the end
        at once too.  The kernel's state is the pipe's: once any descriptor of the pipe has read the end, select(2)
        reports it on none of them, so a File takes the end that a read of another File of the pipe in this process has
        returned as its own (see adoptFifoEndRead() and qore_fifo_pipe_end_read(); qore#8413).  Cleared by a read that
        returns data, by a nonblocking read that finds a new writer, and with the descriptor (see clearFifoEndRead() and
        forgetFifoEndRead())
    */
    mutable QoreFileRelaxedField<bool> fifo_end_read{false};
#ifdef DARWIN
    //! whether read() waits for the descriptor to be readable before it reads it (qore#8008): QFRW_NAMED_PIPE (2) for
    //! a named pipe and QFRW_SOCKET (1) for a socket, which it does, 0 if not, -1 until the first read of the
    //! descriptor has found out (see needsReadWait())
    /** A blocking read(2) of a named pipe or a socket on Darwin can miss the end of the input and wait for ever: when
        the last writer closes while the read is about to sleep, soreceive() has dropped the socket lock to update the
        sender and rechecks only for data before it sleeps.  select(2) checks and registers under the lock that the
        close takes, so it sees the end (qore#7998).  Regular files, anonymous pipes and devices do not take this path
        and are read at once.  Reset whenever the descriptor changes (see resetReadWait())
    */
    mutable QoreFileRelaxedField<signed char> read_wait{-1};
    //! the sequence number taken when the descriptor was set (see qore_fifo_seq_set()): only an end that a read of
    //! another File of the pipe returned later is taken as this one's (see adoptFifoEndRead())
    mutable QoreFileRelaxedField<uint64_t> fifo_since{0};
#endif
    //! keeps the shift state of text in a stateful encoding between reads of characters; protected by the lock
    QoreStatefulTextDecoder decoder;
    //! the encoding of the byte order given by a byte order mark at the start of the file in an encoding without a
    //! byte order (ex: \c "UTF-16LE" for \c "UTF-16"), read by a line read or a read of text, or nullptr (qore#8689)
    /** Lines are read in it until the descriptor or the encoding of the file changes (see resetText()); protected by
        the lock
    */
    const QoreEncoding* line_bom_enc = nullptr;

    DLLLOCAL qore_qf_private(const QoreEncoding* cs) : charset(cs) {
    }

    //! sets the process's current directory that the name of the open file derives from (qore#7662)
    DLLLOCAL void setCwdBase(const std::string& base) {
        AutoLocker al(m);
        if (is_open) {
            cwd_base = base;
        }
    }

    //! returns the name of the file for the code running on the thread, or nullptr if no file is open
    /** A name that derives from the process's current directory (see setCwdBase()) is given relative to it to code
        that is not given host directories that it did not give itself (qore#7662)
    */
    DLLLOCAL QoreStringNode* getFileNameForCaller() const {
        AutoLocker al(m);
        if (filename.empty()) {
            return nullptr;
        }
        if (!cwd_base.empty() && qore_caller_no_host_dirs()) {
            return new QoreStringNode(qore_path_relative_to_base(filename.c_str(), cwd_base));
        }
        return new QoreStringNode(filename.c_str());
    }

    //! Returns the Qore values that the private data holds, for the value-aware registration checks (qore#7848)
    /** The event argument and the values in the event queue; the lock is only tried (Qore code runs with it held when
        an event argument is released), and nullptr is returned when it is busy or an allocation fails, so that the
        object is refused (fails closed)
    */
    DLLLOCAL QoreListNode* getValuesForCheck();

    //! returns the private implementation of the given file
    DLLLOCAL static qore_qf_private* get(QoreFile& f) {
        return f.*QoreFilePrivateAccess::privMember();
    }

    //! returns the private implementation of the given file
    DLLLOCAL static const qore_qf_private* get(const QoreFile& f) {
        return f.*QoreFilePrivateAccess::privMember();
    }

    //! returns true if the file is a regular file, in which bytes read can be given back with lseek(); the lock
    //! must be held
    /** lseek() also succeeds without an effect on some devices (ex: /dev/urandom)
    */
    DLLLOCAL bool isRegularFile() const {
        struct stat sbuf;
        return fd >= 0 && !fstat(fd, &sbuf) && S_ISREG(sbuf.st_mode);
    }

    //! returns true if the current position of the file is the start of its text; the lock must be held
    /** The start is the offset 0 of a regular file, and for any other file (ex: a pipe, a FIFO or stdin), the point
        before the first byte was read from the descriptor, by any read (qore#8686)
    */
    DLLLOCAL bool atTextStart() const {
        bool regular;
        return atTextStart(regular);
    }

    //! returns true if the current position of the file is the start of its text; the lock must be held
    /** No system call is made once a read has returned data (see start_passed)

        @param regular set to true if the file is a regular file when this returns true
    */
    DLLLOCAL bool atTextStart(bool& regular) const {
        if (start_passed.load(std::memory_order_relaxed)) {
            return false;
        }
        regular = isRegularFile();
        return regular ? !lseek(fd, 0, SEEK_CUR) : !data_read.load(std::memory_order_relaxed);
    }

    //! returns true if text in the encoding of the file can start with a byte order mark; the lock must be held
    /** The same as q_get_bom_max_len(charset) != 0, inline, as it is checked by every read of a character
    */
    DLLLOCAL bool canStartWithBom() const {
        if (charset == QCS_UTF16 || charset == QCS_UTF16BE || charset == QCS_UTF16LE) {
            return true;
        }
        const qore_encoding_private* ep = qore_encoding_private::get(*charset);
        return !ep->bom.empty() || !ep->swapped_bom.empty();
    }

    //! the seek of the File to \a pos (whence \a whence); the lock must be held
    /** The text at the new position is read from the initial shift state, and the position is no longer known to be
        after the start of the text (see start_passed)
    */
    DLLLOCAL off_t seek(off_t pos, int whence) {
        decoder.reset();
        start_passed.store(false, std::memory_order_relaxed);
        return lseek(fd, pos, whence);
    }

    //! returns the encoding of text read at the current position of the file; the lock must be held
    /** A byte order mark is resolved only at the start of a text: text in a generic Unicode encoding (ex:
        \c "UTF-16") read after the start of the file is in the byte order given by a byte order mark at the start
        (see line_bom_enc), else in the explicit big-endian encoding (ex: \c "UTF-16BE"), so that U+FEFF or U+FFFE
        at its start is a character and not a byte order mark (qore#8686).  The start is the
        offset 0 of a regular file, and for any other file (ex: a pipe), the point before its first byte was read.
    */
    DLLLOCAL const QoreEncoding* getTextEncoding() const {
        const qore_encoding_private* ep = qore_encoding_private::get(*charset);
        const QoreEncoding* frag = ep->getFragmentEncoding(charset);
        if (frag == charset || atTextStart()) {
            return charset;
        }
        // the byte order given by a byte order mark at the start of the file (qore#8689)
        return line_bom_enc ? line_bom_enc : frag;
    }

    //! returns the encoding of text read at the current position of the file, given whether it is the start of the
    //! text (see atTextStart()); the lock must be held
    DLLLOCAL const QoreEncoding* getTextEncoding(bool at_start) const {
        if (at_start) {
            return charset;
        }
        const qore_encoding_private* ep = qore_encoding_private::get(*charset);
        const QoreEncoding* frag = ep->getFragmentEncoding(charset);
        if (frag == charset) {
            return charset;
        }
        // the byte order given by a byte order mark at the start of the file (qore#8689)
        return line_bom_enc ? line_bom_enc : frag;
    }

    //! returns the encoding that an \c INVALID-ENCODING exception for text read in \a enc names, or nullptr for
    //! \a enc itself; the lock must be held
    /** Text in a generic Unicode encoding (ex: \c "UTF-16") without a byte order mark at the start of the file is
        named as declared, also when it is read after the start in the explicit big-endian encoding (ex:
        \c "UTF-16BE"; see getTextEncoding(); qore#8779)
    */
    DLLLOCAL const QoreEncoding* getMessageEncoding(const QoreEncoding* enc) const {
        if (enc == charset || line_bom_enc) {
            return nullptr;
        }
        return qore_encoding_private::get(*charset)->getFragmentEncoding(charset) == enc ? charset : nullptr;
    }

    //! tags text read in its scope with the encoding of text at the position where the read started; the lock must
    //! be held (see getTextEncoding())
    class TextEncodingTag {
    public:
        DLLLOCAL TextEncodingTag(const qore_qf_private& file, QoreString& str) : str(str), charset(file.charset),
                text_enc(file.getTextEncoding()) {
        }

        DLLLOCAL ~TextEncodingTag() {
            // text tagged otherwise (ex: ISO-8859-1 for text that is not valid with encoding_errors "latin1") is left
            if (text_enc != charset && str.getEncoding() == charset) {
                str.setEncoding(text_enc);
            }
        }

    private:
        QoreString& str;
        const QoreEncoding* charset;
        const QoreEncoding* text_enc;
    };

    //! sets what text read that is not valid in the encoding of the file gives (the encoding_errors option)
    DLLLOCAL void setEncodingErrors(qore_encoding_errors_t mode) {
        AutoLocker al(m);
        encoding_errors = mode;
    }

    //! returns what text read that is not valid in the encoding of the file gives (the encoding_errors option)
    DLLLOCAL qore_encoding_errors_t getEncodingErrors() const {
        AutoLocker al(m);
        return encoding_errors;
    }

    DLLLOCAL ~qore_qf_private() {
        close_intern();
        // a standard stream is never closed, so it may still hold its record
        dropDescriptionShare();

        // must be dereferenced and removed before deleting
        assert(!event_queue);
     }

    //! closes the file or, with @p detach, gives up its descriptor without closing it; call with the lock held
    /** Either way the object is left closed and without a descriptor (\c fd is -1), so it can never close a
        descriptor it no longer owns, and getFD() and getPollableDescriptor() return -1 as documented.  Special files
        (stdin, stdout, stderr) are never closed or detached.

        The close event is raised for a detach as well: it reports that the File object's channel is closed, which
        is true once the object has given up its descriptor, and listeners that pair each EVENT_FILE_OPENED with an
        EVENT_CHANNEL_CLOSED would otherwise see the file still open until the object is deleted.

        @param detach if true, the descriptor is not closed; the caller of detachFd() owns it

        @return 0 for success, -1 if the file is a special file, or the return value of close(2) if the descriptor
        was closed
    */
    DLLLOCAL int close_intern(bool detach = false) {
        filename.clear();
        unnamed = false;
        unnamed_policy = false;
        unnamed_dir.clear();
        cwd_base.clear();
        resetText();
        // a standard stream that the file does not own stays open
        forgetFifoEndRead(!(special_file && !owned_special));
        resetReadWait();

        int rc;
        if (is_open) {
            if (special_file && !owned_special) {
                rc = -1;
            } else {
                lookahead->clear();
                int old_fd = fd;
                rc = detach ? 0 : ::close(fd);
                is_open = false;
                fd = -1;
#ifdef DARWIN
                // a read waiting for the descriptor without the lock checks the file again (qore#8413)
                qore_fifo_descriptor_closed(old_fd);
#else
                (void)old_fd;
#endif
                dropDescriptionShare();
                do_close_event_unlocked();
            }
        } else {
            dropDescriptionShare();
            rc = 0;
        }
        return rc;
    }

    //! returns true if the file is one of the process-wide standard streams (stdin, stdout, stderr)
    /** They are the special files that do not own their descriptors (the system constructor of File makes them)
    */
    DLLLOCAL bool isStandardStream() const {
        return special_file && !owned_special;
    }

    //! returns true if the descriptor of the file shares the open file description of a standard stream (qore#8338);
    //! call with the lock held
    DLLLOCAL bool sharesStandardStream() const {
        return desc_share && desc_share->isStandard();
    }

    //! returns true if the object is a standard stream object or its own descriptor is a standard descriptor of the
    //! process (number 0, 1 or 2) (qore#8347); call with the lock held
    /** A descriptor numbered 0, 1 or 2 is a process standard stream whatever object holds it: the standard I/O objects,
        C stdio and the programs that the process starts use these numbers.  A File other than the standard I/O objects
        holds one when it was opened while the process had that standard descriptor closed (code that the
        standard-stream rule restricts never gets one from an open: openFd() and openUnnamed() move it above them)
    */
    DLLLOCAL bool hasStandardDescriptor() const {
        return isStandardStream() || (is_open && fd >= 0 && fd <= 2);
    }

    //! returns true if the descriptor of the file is or shares the open file description of a standard stream
    //! (qore#8338, qore#8347); call with the lock held
    DLLLOCAL bool refersToStandardStream() const {
        return hasStandardDescriptor() || sharesStandardStream();
    }

    //! moves a descriptor numbered 0, 1 or 2 that code restricted by the standard-stream rule received above the
    //! standard descriptors (qore#8347)
    /** A descriptor that the process gets while one of its standard descriptors is closed takes that number and would
        become the process's standard stream for every Program; for code that the rule of the standard I/O objects
        (qore_check_system_object_change()) restricts, the descriptor is duplicated above 2 (close-on-exec) and the
        original is closed.  Any other descriptor, and any descriptor of code that the rule allows, is returned as is.

        @param fd a descriptor that the caller owns

        @return the descriptor to use, or -1 if it could not be duplicated (errno is set; \a fd is closed)
    */
    DLLLOCAL static int moveFromStandardDescriptor(int fd);

    //! returns true if the rule of the standard I/O objects (qore_check_system_object_change()) restricts the caller
    //! (qore#8347)
    DLLLOCAL static bool callerRestrictedForStandardStreams();

    //! raises SHARED-OBJECT-ERROR for File::redirect() if the rule of the standard I/O objects restricts the caller
    //! (qore#8347)
    /** @return 0 if the redirect is allowed, -1 (with the exception raised) if not
    */
    DLLLOCAL static int checkStandardStreamRedirect(ExceptionSink* xsink);

    //! gives up the record of the shared open file description, if any; call with the lock held
    DLLLOCAL void dropDescriptionShare() {
        if (desc_share) {
            desc_share->deref();
            desc_share = nullptr;
        }
    }

    //! makes the descriptor of the file refer to the open file description of the given file with dup2()
    /** @param file the target of the redirect
        @param xsink for exceptions
        @param guard_standard if true, the standard-stream rule (qore_check_system_object_change()) is applied, with
        both files locked, to a file that is not a standard I/O object and whose own descriptor is a standard
        descriptor (number 0, 1 or 2) and to a target that is not a standard I/O object and is or shares a standard
        stream (qore#8338, qore#8347); File::redirect() checks the standard I/O objects themselves
        (with guard_standard, a redirect of a file onto itself is refused as the file would be refused as the target,
        by the standard-stream rule and by the ownership rule of \a self_obj and \a target_obj)
        @param self_obj if not null, the object of this file, which the calling code must own (qore#8356)
        @param target_obj if not null, the object of \a file, which the calling code must own (qore#8356)

        @return 0 for success, -1 for an error (an exception is raised)
    */
    DLLLOCAL int redirect(qore_qf_private& file, ExceptionSink* xsink, bool guard_standard = false,
            const QoreObject* self_obj = nullptr, const QoreObject* target_obj = nullptr) {
        // a redirect onto the object itself changes nothing, but it is refused as any other redirect of the object
        // would be, so that the answer of the guards does not depend on the target: the standard-stream rule
        // (qore#8347), then the ownership rule (qore#8356), in the order of a redirect onto another file
        if (&file == this) {
            if (!guard_standard) {
                assert(!self_obj && !target_obj);
                return 0;
            }
            AutoLocker al(m);
            if (!isStandardStream() && refersToStandardStream() && checkStandardStreamRedirect(xsink)) {
                return -1;
            }
            if ((self_obj && qore_check_caller_owns_object(*self_obj, "redirect", xsink))
                    || (target_obj && qore_check_caller_owns_object(*target_obj, "redirect a File to", xsink))) {
                return -1;
            }
            return 0;
        }

        // lock both files in address order, so that redirects between the same two files in opposite directions take
        // the locks in the same order and cannot deadlock (issue #6567)
        qore_qf_private* first = std::less<qore_qf_private*>()(this, &file) ? this : &file;
        qore_qf_private* second = first == this ? &file : this;
#ifdef DEBUG
        qore_dbg_file_redirect_lock_wait(first, true);
#endif
        AutoLocker al(first->m);
#ifdef DEBUG
        qore_dbg_file_redirect_lock_wait(first, false);
        qore_dbg_file_redirect_locked(first);
#endif
        AutoLocker al2(second->m);
        if (checkNonBlock(xsink) || file.checkNonBlock(xsink)) {
            return -1;
        }

        // the standard-stream rule is checked with both files locked, so that the answer holds for the dup2() below
        // and the two locks are taken only in address order (qore#8347)
        if (guard_standard && ((!isStandardStream() && hasStandardDescriptor())
                || (!file.isStandardStream() && file.refersToStandardStream()))
            && checkStandardStreamRedirect(xsink)) {
            return -1;
        }

        // the file made to refer to the other's descriptor is an object of the code that redirects it: sandboxed code
        // redirects only between files that its sandbox owns, so that a file that another owner lends it is neither
        // copied into a file of its own nor changed (qore#8356); after the standard-stream rule, whose refusal comes
        // first, and with both files locked, as that rule is
        if ((self_obj && qore_check_caller_owns_object(*self_obj, "redirect", xsink))
                || (target_obj && qore_check_caller_owns_object(*target_obj, "redirect a File to", xsink))) {
            return -1;
        }

        // flush any C stdio-buffered data to the current (old) target before
        // changing the underlying fd; this prevents data loss when redirecting
        // stdout/stderr to a different destination (e.g. pipe for output capture)
        if (fd == STDOUT_FILENO) {
            qore_stdio_flush(stdout);
        } else if (fd == STDERR_FILENO) {
            qore_stdio_flush(stderr);
        }

        // the record of the open file description that the file shares with the target after the redirect (qore#8338);
        // made before the descriptor changes, so that a failed allocation changes nothing
        if (!file.desc_share) {
            file.desc_share = new (std::nothrow) QoreFileDescriptionShare;
            if (!file.desc_share) {
                xsink->outOfMemory();
                return -1;
            }
        }

        // dup2() will close this file descriptor
        // the descriptor now refers to the other file
        forgetFifoEndRead(true);
        int rc;
#ifndef _Q_WINDOWS
        // a descriptor that is not a standard one stays close-on-exec, as the library opens its files, so that a
        // program that the process starts does not inherit it (dup2() clears the flag; qore#8641): with dup3() on
        // Linux, else within the close-on-exec window (qore#8844); a standard descriptor is inherited by design
        if (fd > STDERR_FILENO && file.fd != fd) {
            rc = qore_dup2_cloexec(file.fd, fd);
        } else {
            rc = dup2(file.fd, fd);
        }
#else
        rc = dup2(file.fd, fd);
#endif
        // the descriptor may refer to another kind of file now, also after an error (dup2() may have closed it)
        resetReadWait();
#ifdef DARWIN
        // a read waiting for the descriptor without the lock checks the file again (qore#8413)
        qore_fifo_descriptor_closed(fd);
#endif
        if (rc == -1) {
            xsink->raiseErrnoException("FILE-REDIRECT-ERROR", errno, "error in dup2()");
            return -1;
        }
        if (fd != file.fd) {
            lookahead->clear();
        }
        filename = file.filename;
        cwd_base = file.cwd_base;
        // the descriptor refers to the other file now, which is unnamed only if the other file is (qore#8259)
        unnamed = file.unnamed;
        unnamed_policy = file.unnamed_policy;
        unnamed_dir = file.unnamed_dir;
        // text from the new target starts in the initial shift state, and in the byte order of its start, which a
        // read of the new target then finds again (see atTextStart())
        data_read.store(false, std::memory_order_relaxed);
        resetText();

        // the file now shares the open file description of the target; when a standard stream is on either side (also a
        // File whose descriptor is number 0, 1 or 2: qore#8347), the description is a standard stream's for every File
        // that shares it
        if (hasStandardDescriptor() || file.hasStandardDescriptor()) {
            file.desc_share->setStandard();
        }
        if (desc_share != file.desc_share) {
            dropDescriptionShare();
            desc_share = file.desc_share;
            desc_share->ref();
        }

        return 0;
    }

    //! opens the file
    /** @param xsink a denial of the sandbox filesystem policy for the file actually opened is raised here; if
        nullptr, the open fails with errno EACCES

        @return 0 for OK, -1 for an error: errno is set, or an exception has been raised in xsink
    */
    DLLLOCAL int open_intern(const char* fn, int flags, int mode, const QoreEncoding* cs,
            ExceptionSink* xsink = nullptr) {
        close_intern();

        if (!flags)
            flags = O_RDONLY;

#ifdef _Q_WINDOWS
        // open files in binary mode by default on Windows
        if (!(flags & O_TEXT))
            flags |= O_BINARY;
#endif

        do_open_event_unlocked(fn, flags, mode, cs);

        fd = openFd(fn, flags, mode, xsink);
        if (fd < 0)
            return fd;

        do_opened_event_unlocked(fn, flags, mode, cs);

        filename = fn;
        if (cs)
            charset = cs;
        is_open = true;
        data_read.store(false, std::memory_order_relaxed);
        resetText();
        // takes a new, unique sequence number for the descriptor (fifo_since; see qore_fifo_seq_set()): this File
        // takes only an end of a named pipe whose read in another File returned after this point, or returned just
        // before it and noted its number after it (see qore_fifo_pipe_end_read_record(); qore#8413, qore#8473).  An
        // end whose number was noted between the open(2) above and this point is not taken: this File
        // then waits for the pipe as a File opened after the end does.  Taking the number before the open(2) would
        // not do: the open of a named pipe without O_NONBLOCK waits for a writer, and an end whose read returned
        // before that writer opened would then be taken although the pipe has a writer again, which would make the
        // reads return a false end
        resetReadWait();
        return 0;
    }

    //! checks the sandbox filesystem policy for opening a file with the given open() flags
    /** @return 0 if access is allowed, -1 if it is denied, in which case an exception has been raised
    */
    DLLLOCAL static int checkOpenAccess(const char* fn, int flags, ExceptionSink* xsink);

    //! opens a file descriptor (close-on-exec) for a name that the sandbox filesystem policy, if any, allowed
    /** With a policy, the file actually opened is checked too (q_check_opened_file_policy()), and O_TRUNC is applied
        only once it is allowed.  For code that the standard-stream rule restricts, the descriptor is never numbered 0,
        1 or 2 (moveFromStandardDescriptor(); qore#8347)

        @param xsink a denial is raised here; if nullptr, the open fails with errno EACCES

        @return the descriptor, or -1 for an error: errno is set, or an exception has been raised in xsink
    */
    DLLLOCAL static int openFd(const char* fn, int flags, int mode, ExceptionSink* xsink);

    //! opens a file descriptor as openFd() without moving it from a standard descriptor number
    DLLLOCAL static int openFdIntern(const char* fn, int flags, int mode, ExceptionSink* xsink);

#ifndef _Q_WINDOWS
    //! opens a file under a sandbox policy relative to its pinned path (qore#7518)
    /** @return the descriptor, -1 for an error of the open (errno is set), or -2 for a denial (an exception is raised
        in xsink if given, otherwise errno is EACCES)
    */
    DLLLOCAL static int openPinned(QoreSandboxManager& sm, const char* fn, int oflags, int mode, int access_mode,
            ExceptionSink* xsink);
#endif

    //! opens an unnamed file in a directory (Linux O_TMPFILE; qore#8259)
    /** The file has no name until linkUnnamed() gives it one; it disappears when it is closed without one.  The
        sandbox filesystem policy must allow creating (and writing, with O_RDWR also reading) in the directory, which
        is pinned against a concurrent change for the open

        @param dir the directory of the file
        @param flags O_WRONLY or O_RDWR
        @param mode the mode of the file, to which the umask is applied
        @param cs the encoding of the file, or nullptr to keep the current one
        @param xsink for exceptions: FILE-OPEN2-ERROR, UNNAMED-FILE-UNSUPPORTED or a denial of the policy

        @return 0 for OK, -1 if an exception has been raised
    */
    DLLLOCAL int openUnnamed(const char* dir, int flags, int mode, const QoreEncoding* cs, ExceptionSink* xsink);

    //! gives the unnamed file opened with openUnnamed() a name, which must not exist (qore#8259)
    /** The link is made atomically and never replaces an entry at the path (\c PATH-EXISTS-ERROR); the sandbox
        filesystem policy must allow creating and writing the path, whose directory is pinned against a concurrent
        change for the link

        @return 0 for OK, -1 if an exception has been raised
    */
    DLLLOCAL int linkUnnamed(const char* path, ExceptionSink* xsink);

    //! changes the mode of the open file (fchmod(); qore#8259)
    /** Under a sandbox filesystem policy, the file must have a name that the policy allows writing, and the file that
        the descriptor refers to must be one that the policy allows writing (q_check_opened_file_policy()), or it must
        be an unnamed file that the code could link (checkUnnamedPolicy()); a file without either (a standard stream,
        also one that another file was redirected to) is refused

        @return 0 for OK, -1 if an exception has been raised
    */
    DLLLOCAL int chmod(int mode, ExceptionSink* xsink);

    //! checks that the sandbox filesystem policy in force allows changing the attributes of the open file
    /** For File::chmod() and File::chown(), which change the file that the descriptor refers to (qore#8259): the file
        must have a name that the policy allows writing, and the file that the descriptor refers to must be one that
        the policy allows writing (q_check_opened_file_policy()), or it must be an unnamed file without a name, also
        none given through another object that shares its descriptor, that the code could link
        (checkUnnamedPolicy()); a file without either (a standard stream, also one that another file was
        redirected to) is refused.  Nothing is checked without a policy; must be called with the lock held

        @param what the action, for the message (ex: \c "change the mode of")

        @return 0 for OK, -1 if an exception has been raised
    */
    DLLLOCAL int checkAttributeChangePolicy(const char* what, ExceptionSink* xsink) const;

    //! checks that code governed by a sandbox filesystem policy may act on the unnamed file (qore#8259)
    /** The unnamed file must have been created by code that a policy governed, in a directory where the policy in
        force now allows creating and writing files; must be called with the lock held

        @param what the action, for the message (ex: \c "link the unnamed file to '/x'")

        @return 0 for OK, -1 if an exception has been raised
    */
    DLLLOCAL int checkUnnamedPolicy(QoreSandboxManager& smgr, const char* what, ExceptionSink* xsink) const;

    DLLLOCAL int open(const char* fn, int flags, int mode, const QoreEncoding* cs, ExceptionSink* xsink = nullptr) {
        if (!fn || special_file)
            return -1;

        AutoLocker al(m);
        return open_intern(fn, flags, mode, cs, xsink);
    }

    // returns -1 for exception
    DLLLOCAL int checkReadOpen(ExceptionSink* xsink) const {
        if (is_open) {
            return 0;
        }

        xsink->raiseException("FILE-READ-ERROR", "file has not been opened");
        return -1;
    }

    // returns -1 for exception
    DLLLOCAL int checkWriteOpen(ExceptionSink* xsink) const {
        if (is_open) {
            return 0;
        }

        xsink->raiseException("FILE-WRITE-ERROR", "file has not been opened");
        return -1;
    }

    // returns -1 for exception
    DLLLOCAL int checkOpen(ExceptionSink* xsink) const {
        if (is_open) {
            return 0;
        }

        xsink->raiseException("FILE-OPERATION-ERROR", "file has not been opened");
        return -1;
    }

    DLLLOCAL bool isOpen() const {
        return is_open;
    }

    DLLLOCAL bool isDataAvailable(int timeout_ms, ExceptionSink *xsink) const {
        AutoLocker al(m);
        if (checkNonBlock(xsink)) {
            return false;
        }

        if (checkReadOpen(xsink))
            return false;

        return isDataAvailableIntern(timeout_ms, "isDataAvailable", xsink);
    }

    // fd must be open or -1 is returned and a Qore-language exception is raised
    /* return values:
        -1: error
        0: timeout
        > 0: I/O can continue
        */
    DLLLOCAL int select(int timeout_ms, bool read, const char* mname, ExceptionSink* xsink) const {
        //printd(5, "select() to: %d read: %d mname: '%s'\n", timeout_ms, read, mname);
        if (checkOpen(xsink))
            return -1;

#if defined HAVE_POLL
        return poll_intern(timeout_ms, read, mname, xsink);
#elif defined HAVE_SELECT
        return select_intern(timeout_ms, read, mname, xsink);
#else
#error no async I/O operations supported
#endif
    }

#if defined HAVE_POLL
    DLLLOCAL int poll_intern(int timeout_ms, bool read, const char* mname, ExceptionSink* xsink) const {
#ifdef DARWIN
        // select(2) does not report the end of a named pipe again once a read has returned it, while a read returns
        // the end again at once (see fifo_end_read); also when the read was one of another File of the pipe
        if (read) {
            adoptFifoEndRead();
            if (fifo_end_read) {
                return 1;
            }
            // a wait for a named pipe ends when a read of another File of the pipe returns its end (qore#8413)
            if (timeout_ms && namedPipeRead()) {
                return waitFifoReadable(timeout_ms, mname, xsink);
            }
        }
#endif
#ifdef DEBUG
        if (timeout_ms) {
            if (read) {
                qore_dbg_file_read_wait(fd);
            } else {
                qore_dbg_fd_wait(fd);
            }
        }
#endif
        // the wait ends at once when the thread is cancelled or its Program is interrupted; EINTR is handled by
        // qore_cancellable_poll(), which also waits on a named pipe with select(2) on Darwin, where poll(2) misses
        // the end of the pipe (see QorePollCompat.h)
        pollfd fds = {fd, static_cast<short>(read ? POLLIN : POLLOUT), 0};
        int rc = qore_quiescent_cancellable_poll(&fds, 1, timeout_ms, xsink, read ? "file read" : "file write");
        if (rc == QORE_POLL_CANCELLED) {
            return -1;
        }
        if (rc < 0 && !*xsink)
            xsink->raiseException("FILE-SELECT-ERROR", "poll(2) returned an error in call to File::%s()", mname);
        else if (!rc && ((fds.revents & POLLHUP) || (fds.revents & (POLLERR|POLLNVAL))))
            rc = -1;

        return rc;
    }

#ifdef DARWIN
    //! poll_intern() returned because a read of another File of the named pipe returned its end, which this File has
    //! taken as its own (see adoptFifoEndRead())
    static constexpr int QF_POLL_FIFO_END = 2;

    //! waits for a named pipe or a socket to be readable, or for a read of another File of the named pipe to return
    //! its end (qore#8413)
    /** No wait reports the end of a named pipe that a read of another descriptor has returned, also when the wait had
        started before: the wait is registered (qore_fifo_wait_register()), and the recording of the end ends it.

        @return 1 if the descriptor is readable, ::QF_POLL_FIFO_END if the end of the pipe that another File read is
        now this one's, 0 for a timeout, -1 for an error or an exception
    */
    DLLLOCAL int waitFifoReadable(int timeout_ms, const char* mname, ExceptionSink* xsink) const {
        // ReadOnlyFile::read() waits without the File's lock, so the file can be closed meanwhile (fd is then -1):
        // the wait uses the descriptor that it started with, and the file is checked again after each registration
        // and each signal (a close signals the registered waits; see qore_fifo_descriptor_closed())
        const int wfd = fd;
        if (wfd < 0) {
            return raiseClosedWhileWaiting(mname, xsink);
        }
        int64 deadline_us = timeout_ms > 0 ? q_get_monotonic_us() + static_cast<int64>(timeout_ms) * 1000 : 0;
        while (true) {
            int notify_fd;
            int wrc = qore_fifo_wait_register(wfd, fifo_since, notify_fd);
            if (wrc == QORE_FIFO_WAIT_ERROR) {
                if (!is_open || fd != wfd) {
                    return raiseClosedWhileWaiting(mname, xsink);
                }
                xsink->raiseErrnoException("FILE-READ-ERROR", errno, "cannot wait for data in File::%s()", mname);
                return -1;
            }
            if (wrc == QORE_FIFO_WAIT_END) {
                adoptFifoEndRead();
                return fifo_end_read ? QF_POLL_FIFO_END : 1;
            }
            // the registration ends with the wait, also with an exception
            QoreFifoWaitHelper wait_helper(wrc == QORE_FIFO_WAIT_REGISTERED);
            // a close before the registration did not signal this wait; one after it does (both take the registry's
            // lock)
            if (!is_open || fd != wfd) {
                return raiseClosedWhileWaiting(mname, xsink);
            }
#ifdef DEBUG
            qore_dbg_file_read_wait(wfd);
#endif
            pollfd fds[2] = {{wfd, POLLIN, 0}, {notify_fd, POLLIN, 0}};
            int wait_ms = timeout_ms;
            if (timeout_ms > 0) {
                int64 remaining_us = deadline_us - q_get_monotonic_us();
                if (remaining_us <= 0) {
                    return 0;
                }
                wait_ms = static_cast<int>(std::min<int64>((remaining_us + 999) / 1000, INT_MAX));
            }
            int rc = qore_quiescent_cancellable_poll(fds, wrc == QORE_FIFO_WAIT_REGISTERED ? 2 : 1, wait_ms, xsink,
                "file read");
            if (rc == QORE_POLL_CANCELLED) {
                return -1;
            }
            if (rc < 0) {
                if (!*xsink) {
                    xsink->raiseException("FILE-SELECT-ERROR", "poll(2) returned an error in call to File::%s()",
                        mname);
                }
                return -1;
            }
            if (!rc) {
                return 0;
            }
            // signalled: the file was closed or its descriptor replaced, or a read of another File of the pipe has
            // returned its end
            if (!is_open || fd != wfd) {
                // the descriptor's number can belong to another file now
                return raiseClosedWhileWaiting(mname, xsink);
            }
            if (fds[0].revents) {
                return 1;
            }
            adoptFifoEndRead();
            if (fifo_end_read) {
                return QF_POLL_FIFO_END;
            }
            // the end's read did not return after this descriptor was set, a read of data has forgotten the end, or
            // the descriptor was replaced: wait again for the rest of the timeout
        }
    }

    //! raises the exception of a read whose file was closed while it waited; returns -1
    DLLLOCAL static int raiseClosedWhileWaiting(const char* mname, ExceptionSink* xsink) {
        xsink->raiseErrnoException("FILE-READ-ERROR", EBADF, "the file was closed while File::%s() waited for data",
            mname);
        return -1;
    }

    //! ends the wait registered with qore_fifo_wait_register(), if any, when it goes out of scope
    class QoreFifoWaitHelper {
    public:
        DLLLOCAL QoreFifoWaitHelper(bool registered) : registered(registered) {
        }

        DLLLOCAL ~QoreFifoWaitHelper() {
            if (registered) {
                qore_fifo_wait_unregister();
            }
        }

        QoreFifoWaitHelper(const QoreFifoWaitHelper&) = delete;
        QoreFifoWaitHelper& operator=(const QoreFifoWaitHelper&) = delete;

    private:
        bool registered;
    };
#endif
#elif defined HAVE_SELECT
    DLLLOCAL int select_intern(int timeout_ms, bool read, const char* mname, ExceptionSink* xsink) const {
#if (defined _WIN32 || defined __WIN32__) && ! defined __CYGWIN__
        // async I/O ignored on files on windows
        return 1;
#else
        // select is inherently broken since it can only handle descriptors < FD_SETSIZE, which is 1024 on Linux for example
        if (fd >= FD_SETSIZE) {
            if (xsink)
                xsink->raiseException("FILE-SELECT-ERROR", "fd is %d in call to File::%s() which is >= %d; contact "
                    "the Qore developers to implement an alternative to select() on this platform", fd, mname,
                    FD_SETSIZE);
            return -1;
        }
        int rc;
        int select_timeout_ms = timeout_ms;
        int64 deadline_us = timeout_ms >= 0
            ? q_get_monotonic_us() + static_cast<int64>(timeout_ms) * 1000 : 0;
        while (true) {
            // to be safe, we set the file descriptor arg after each EINTR (required on Linux for example)
            fd_set sfs;

            FD_ZERO(&sfs);
            FD_SET(fd, &sfs);

            struct timeval tv;
            tv.tv_sec  = select_timeout_ms / 1000;
            tv.tv_usec = (select_timeout_ms % 1000) * 1000;

            // a negative timeout means no timeout
            struct timeval* ptv = select_timeout_ms < 0 ? nullptr : &tv;
            rc = read ? ::select(fd + 1, &sfs, 0, 0, ptv) : ::select(fd + 1, 0, &sfs, 0, ptv);
            if (rc >= 0 || errno != EINTR) {
                break;
            }
            if (qore_check_cancel(xsink, read ? "file read" : "file write")) {
                return -1;
            }
            if (timeout_ms >= 0) {
                int64 remaining_us = deadline_us - q_get_monotonic_us();
                if (remaining_us <= 0) {
                    return 0;
                }
                select_timeout_ms = static_cast<int>((remaining_us + 999) / 1000);
            }
        }
        if (rc == -1) {
            rc = 0;
            if (!*xsink) {
                xsink->raiseException("FILE-SELECT-ERROR", "select(2) returned an error in call to File::%s()", mname);
            }
        }

        return rc;
#endif
    }
#endif

    // assumes lock is held and file is open
    DLLLOCAL bool isDataAvailableIntern(int timeout_ms, const char* mname, ExceptionSink *xsink) const {
        return lookahead->available() || select(timeout_ms, true, mname, xsink);
    }

#ifdef HAVE_TERMIOS_H
    DLLLOCAL int setTerminalAttributes(int action, QoreTermIOS* ios, ExceptionSink* xsink) const {
        AutoLocker al(m);
        if (checkNonBlock(xsink)) {
            return -1;
        }

        if (checkOpen(xsink))
            return -1;

        return ios->set(fd, action, xsink);
    }

    DLLLOCAL int getTerminalAttributes(QoreTermIOS* ios, ExceptionSink* xsink) const {
        AutoLocker al(m);
        if (checkNonBlock(xsink)) {
            return -1;
        }

        if (checkOpen(xsink))
            return -1;

        return ios->get(fd, xsink);
    }
#endif

    //! reads exactly @p bs bytes, unless the end of the file comes first; the lock must be held
    /** A pipe can return fewer bytes than requested: the read continues until all of them have been read.

        @return the number of bytes read (less than @p bs only at the end of the file), or -1 for an error or an
        exception (\c THREAD-CANCELLED or \c PROGRAM-INTERRUPTED while waiting for data; see read())
    */
    DLLLOCAL ssize_t readCheck(ExceptionSink* xsink, void* buf, size_t bs) const {
        if (checkNonBlock(xsink)) {
            return -1;
        }

        if (checkReadOpen(xsink)) {
            return -1;
        }

        char* p = static_cast<char*>(buf);
        size_t total = 0;
        while (total < bs) {
            ssize_t rc = read(p + total, bs - total, xsink);
            if (rc < 0) {
                return -1;
            }
            if (!rc) {
                break;
            }
            total += static_cast<size_t>(rc);
        }
        return static_cast<ssize_t>(total);
    }

    //! returns true if the error is that of a read or write of a nonblocking descriptor that would have waited
    DLLLOCAL static bool wouldBlock(int err) {
#if defined(EWOULDBLOCK) && EWOULDBLOCK != EAGAIN
        return err == EAGAIN || err == EWOULDBLOCK;
#else
        return err == EAGAIN;
#endif
    }

    //! reads up to @p bs bytes; the lock must be held
    /** Waits for data when the descriptor is nonblocking and has none (see qore_fd_wait_ready()): the file's reads
        are blocking, also when another holder of its open file description (an embedded runtime, a parent process)
        has set \c O_NONBLOCK on it.  On Darwin, a named pipe or a socket is read once it is readable (see
        read_wait), so that the read cannot miss the end of the input.

        @param buf the buffer for the data
        @param bs the size of the buffer
        @param xsink for the exception raised when the thread is cancelled or its Program is interrupted while waiting
        for data; if nullptr, the wait cannot be cancelled

        @return the number of bytes read, 0 at the end of the file, or -1 for an error, with \c errno set, or with
        an exception raised in @p xsink
    */
    DLLLOCAL ssize_t read(void* buf, size_t bs, ExceptionSink* xsink) const {
        // must be called with the lock held
        assert(m.trylock());

        // The original read already reported these bytes to the event queue.
        if (size_t n = lookahead->take(buf, bs)) {
            return n;
        }

#ifdef DARWIN
        // a named pipe or a socket is read once it is readable, so that the read sees the end of the input
        // (see read_wait)
        if (read_wait && needsReadWait() && bs) {
            int ready = waitReadable(xsink);
            if (ready <= 0) {
                return ready;
            }
        }
#endif

        ssize_t rc;
        uint64_t seq;
        while (true) {
            // the ends recorded before the read (see clearFifoEndRead())
            seq = fifoSeqBeforeRead();
#ifdef DEBUG
            qore_dbg_file_read_start(fd);
#endif
            rc = ::read(fd, buf, std::min(bs, QORE_FD_IO_MAX_SIZE));
            if (rc >= 0) {
                break;
            }
            // try again if we were interrupted by a signal
            if (errno == EINTR) {
                continue;
            }
            if (!wouldBlock(errno)) {
                break;
            }
#ifdef DEBUG
            qore_dbg_file_read_no_data(fd);
#endif
            // a nonblocking descriptor without data: a named pipe had a writer when it was read (see fifo_end_read)
            clearFifoEndRead(seq);
#ifdef DARWIN
            // a named pipe is waited for with the waits that a read of another File's end of the pipe ends, as no
            // wait reports that end (qore#8413)
            if (namedPipeRead()) {
                int ready = waitFifoRegistered(xsink);
                if (ready < 0) {
                    return -1;
                }
                if (!ready) {
                    // the end that a read of another File of the pipe returned
                    return 0;
                }
                continue;
            }
#endif
            int wait_rc = qore_fd_wait_ready(fd, true, xsink, "file read");
            if (wait_rc) {
                return -1;
            }
        }
        noteReadResult(rc, bs, seq);

        if (rc > 0) {
            do_read_event_unlocked(rc, rc, bs);
        }

        return rc;
    }

    //! returns the sequence number of the ends of named pipes and of the descriptors set so far; taken before a read of
    //! the descriptor (see clearFifoEndRead() and noteReadResult())
    DLLLOCAL static uint64_t fifoSeqBeforeRead() {
#ifdef DARWIN
        return qore_fifo_seq_now();
#else
        return 0;
#endif
    }

    //! records whether a read of @a limit bytes that returned @a rc read the end of a named pipe (see fifo_end_read)
    /** Called right after the read returned, as the end's number is noted first

        @param seq the value of fifoSeqBeforeRead() before the read, for the clear of an end that a read of data
        forgets (see clearFifoEndRead())
    */
    DLLLOCAL void noteReadResult(ssize_t rc, size_t limit, uint64_t seq) const {
        if (rc > 0) {
            // the start of the text of a file that is not a regular file is behind (see atTextStart()), and the
            // position of a regular file is after its start until the File seeks (see start_passed)
            data_read.store(true, std::memory_order_relaxed);
            start_passed.store(true, std::memory_order_relaxed);
        }
#ifdef DARWIN
        if (rc > 0) {
            clearFifoEndRead(seq);
        } else if (!rc && limit && namedPipeRead()) {
            // the number of the end, noted first: the Files whose descriptors were set before the read returned the end
            // take it, as they were open while the last writer was connected; those set later do not (qore#8473).  A
            // blocking read can wait in the kernel while a whole writer connects and closes, so the number noted before
            // the read cannot be used.  The window that remains is the time between the read's return and this load:
            // a File set then takes the end although it was opened after it
            uint64_t returned = qore_fifo_seq_now();
            if (!fifo_end_read) {
                fifo_end_read = true;
                qore_fifo_end_read_set(fd);
            }
#ifdef DEBUG
            qore_dbg_file_read_end(fd);
#endif
            // the read returned the end: the other Files of the pipe that were open take it (qore#8413).  Every read
            // that returns the end records it, also one of a File whose flag is still set from an earlier end: the
            // end of a later writer is a new one, which the other Files did not see, as a read of data since forgot
            // the earlier one.  The end is recorded with the number noted after the read returned, so that a File
            // whose descriptor was set later (a reader opened after a new writer) does not take it (qore#8473)
            qore_fifo_pipe_end_read_record(fd, returned);
        }
#else
        (void)rc;
        (void)limit;
        (void)seq;
#endif
    }

    //! forgets that a read returned the end of a named pipe (see fifo_end_read): a read returned data, or a
    //! nonblocking read found a writer
    /** The end that a read of another File of the pipe returned is forgotten too (see qore_fifo_pipe_end_read()), but
        only if it was recorded before the read: an end recorded during the read (the last writer closed after the
        read found no data, and another File read the end) stays, for this File's wait and the others

        @param seq the value of fifoSeqBeforeRead() before the read
    */
    DLLLOCAL void clearFifoEndRead(uint64_t seq) const {
#ifdef DARWIN
        // this File's own end: its read found the pipe with data or a writer, and an end recorded since is taken from
        // the pipe's record (see adoptFifoEndRead())
        if (fifo_end_read) {
            fifo_end_read = false;
            qore_fifo_end_read_clear(fd);
        }
        // only a named pipe is checked (see namedPipeRead()), so that the reads of other files do not pay for it
        if (namedPipeRead()) {
            qore_fifo_pipe_end_read_clear(fd, seq);
        }
#else
        (void)seq;
#endif
    }

    //! forgets that a read returned the end of a named pipe (see fifo_end_read); call before the descriptor is closed
    //! or replaced
    /** The pipe's end stays recorded for the other descriptors of the process that refer to the pipe (see
        qore_fifo_descriptor_closing())

        @param closes true if the descriptor is closed or replaced, false if it stays open
    */
    DLLLOCAL void forgetFifoEndRead(bool closes) const {
#ifdef DARWIN
        if (closes && is_open) {
            qore_fifo_descriptor_closing(fd);
        }
        if (fifo_end_read) {
            fifo_end_read = false;
            qore_fifo_end_read_clear(fd);
        }
#else
        (void)closes;
#endif
    }

    //! takes the end of the named pipe that a read of another File of the pipe in this process has returned as the
    //! end that a read of this one returned (see fifo_end_read and qore_fifo_pipe_end_read())
    /** No wait reports that end on this descriptor (qore#8413), while its read returns it at once
    */
    DLLLOCAL void adoptFifoEndRead() const {
#ifdef DARWIN
        // only a named pipe is checked (see namedPipeRead()), so that the reads of other files do not pay for it
        if (!fifo_end_read && namedPipeRead() && qore_fifo_pipe_end_read(fd, fifo_since)) {
            fifo_end_read = true;
            qore_fifo_end_read_set(fd);
        }
#endif
    }

    //! forgets whether read() waits for the descriptor (see read_wait); call when the descriptor changes
    DLLLOCAL void resetReadWait() const {
#ifdef DARWIN
        read_wait = -1;
        fifo_since = qore_fifo_seq_set();
#endif
    }

#ifdef DARWIN
    //! returns true if read() waits for the descriptor to be readable before it reads it (see read_wait); the lock
    //! must be held
    /** The kind of the descriptor is found out at the first read after it changed (see classifyReadWait()); read()
        checks the flag for zero first, so that a read of a regular file costs only that check
    */
    //! read_wait for a socket
    static constexpr signed char QFRW_SOCKET = 1;
    //! read_wait for a named pipe
    static constexpr signed char QFRW_NAMED_PIPE = 2;

    //! returns true if the descriptor is a named pipe (see read_wait, qore_fd_poll_misses_hangup()); the kind is found
    //! out once per descriptor
    DLLLOCAL bool namedPipeRead() const {
        return read_wait && needsReadWait() && read_wait == QFRW_NAMED_PIPE;
    }

    DLLLOCAL bool needsReadWait() const {
        if (read_wait < 0) {
            return classifyReadWait();
        }
        return read_wait > 0;
    }

    //! finds out with fstat(2) whether read() waits for the descriptor (see read_wait) and returns the result; the
    //! lock must be held
    /** Out of line, so that the reads of a regular file do not pay for it.  If fstat(2) fails, false is returned and
        the descriptor is checked again at the next read, whose error the read reports
    */
    DLLLOCAL __attribute__((noinline)) bool classifyReadWait() const;

    //! waits until a read of the descriptor, a named pipe or a socket, returns at once (see read_wait); the lock must
    //! be held
    /** Waits as readData() does: with select(2) for a named pipe, which reports its end, and with the thread's
        cancellation and its Program's interruption if @p xsink is given (see qore_fd_wait_ready()).  At the end of a
        named pipe that a read has returned (see fifo_end_read), the end is returned again unless the pipe has data at
        once, as readData() does; a nonblocking descriptor is then read at once, as the read tells the end from a new
        writer.

        @param xsink for the exception raised when the thread is cancelled or its Program is interrupted while waiting;
        if nullptr, the wait cannot be cancelled

        @return 1 if the descriptor can be read, 0 if the end of the pipe is returned again, -1 for an error, with
        \c errno set, or with an exception raised in @p xsink
    */
    DLLLOCAL __attribute__((noinline)) int waitReadable(ExceptionSink* xsink) const;

    //! waits until the descriptor, a named pipe or a socket, is readable, or until a read of another File of the
    //! named pipe returns its end (qore#8413); the lock must be held
    /** The wait of a named pipe is registered (qore_fifo_wait_register()), so that the recording of an end that
        another File's read returned ends it; a socket, or a pipe whose wait cannot be registered, is waited for with
        qore_fd_wait_ready()

        @param xsink for the exception raised when the thread is cancelled or its Program is interrupted while waiting;
        if nullptr, the wait cannot be cancelled

        @return 1 if the descriptor can be read, 0 if the end of the pipe that another File read is returned, -1 for an
        error, with \c errno set, or with an exception raised in @p xsink
    */
    DLLLOCAL __attribute__((noinline)) int waitFifoRegistered(ExceptionSink* xsink) const;
#endif

#ifdef DARWIN
    //! Returns 1 if a read with a wait at the end of a named pipe returns now, 0 if it returns the end, -1 for an error
    /** At the end that a read has returned (see fifo_end_read), the pipe is read if it has data at once, a new
        writer's; else the end is returned again.  A read would return the end without waiting while the pipe has no
        writer, but would wait for a new writer that has written nothing, which cannot be told apart without making the
        descriptor nonblocking, which its other holders would see (see FileStreamIo.h): the end is returned then too,
        and the new writer's data once the pipe has it.

        @return 1 if the pipe has data (it is read), 0 if the end is returned again, -1 with errno set for an error
    */
    DLLLOCAL int fifoEndReadReady() const {
        assert(fifo_end_read);
        int ready = qore_fd_readable_now(fd);
        return ready;
    }
#endif


    // A vanished writer can hold m in a forked child. Only the immutable standard File identity and its
    // descriptor are needed to refuse an inherited destination. All other writes still take the normal checks.
    DLLLOCAL bool inheritedOutput(size_t len, ExceptionSink* xsink) const {
        return isStandardStream() && qore_program_inherited_output(fd, len, xsink);
    }

    DLLLOCAL ssize_t writeCheck(const void* buf, size_t len, ExceptionSink* xsink) const {
        if (inheritedOutput(len, xsink)) {
            return 0;
        }
        AutoLocker al(m);
        if (checkNonBlock(xsink)) {
            return 0;
        }

        if (checkWriteOpen(xsink)) {
            return 0;
        }

        return write(buf, len, xsink);
    }

    //! writes all of the data; the lock must be held
    /** Waits for room when the descriptor is nonblocking and full (see qore_fd_wait_ready()): the file's writes are
        blocking, also when another holder of its open file description (an embedded runtime such as Node.js, a parent
        process) has set \c O_NONBLOCK on it.  A write that the descriptor takes only in part is continued with the
        rest of the data.

        @param buf the data
        @param len the size of the data
        @param xsink for the exceptions: \c FILE-WRITE-ERROR for an I/O error, \c THREAD-CANCELLED or
        \c PROGRAM-INTERRUPTED when the thread is cancelled or its Program is interrupted while the write waits for
        room; if nullptr, no exception is raised, and the wait cannot be cancelled

        @return the number of bytes written, or -1 for an error
    */
    DLLLOCAL ssize_t write(const void* buf, size_t len, ExceptionSink* xsink) const {
        // must be called with the lock held
        assert(m.trylock());

        if (isStandardStream() && qore_program_output(fd, buf, len, xsink)) {
            return *xsink ? -1 : static_cast<ssize_t>(len);
        }
        const char* ptr = static_cast<const char*>(buf);
        size_t remaining = len;
        size_t total_written = 0;

        while (remaining > 0) {
            // Check for cancellation or program interrupt
            if (xsink && qore_check_cancel(xsink, "file write")) {
                return -1;
            }

            ssize_t rc;
            while (true) {
                rc = ::write(fd, ptr, std::min(remaining, QORE_FD_IO_MAX_SIZE));
                // try again if we are interrupted by a signal
                if (rc >= 0 || errno != EINTR)
                    break;
            }

            if (rc > 0) {
                ptr += rc;
                remaining -= rc;
                total_written += rc;
                do_write_event_unlocked(rc, total_written, len);
            } else if (rc < 0) {
                int write_errno = errno;
                if (wouldBlock(write_errno)) {
                    // a nonblocking descriptor that is full: the write continues once there is room
                    int wait_rc = qore_fd_wait_ready(fd, false, xsink, "file write");
                    if (wait_rc == QORE_POLL_CANCELLED) {
                        return -1;
                    }
                    if (wait_rc) {
                        if (xsink) {
                            xsink->raiseErrnoException("FILE-WRITE-ERROR", errno, "failed waiting to write " QLLD
                                " byte%s to File", (int64)remaining, remaining == 1 ? "" : "s");
                        }
                        return -1;
                    }
                    continue;
                }
                if (xsink) {
                    xsink->raiseErrnoException("FILE-WRITE-ERROR", write_errno, "failed writing " QLLD
                        " byte%s to File", (int64)len, len == 1 ? "" : "s");
                }
                return rc;
            } else {
                // rc == 0, nothing written but no error
                break;
            }
        }

        return total_written;
    }

    //! reads one byte; the lock must be held
    /** @param xsink for the exception raised when the thread is cancelled or its Program is interrupted while waiting
        for data (see read()); if nullptr, the wait cannot be cancelled

        @return the byte, or -1 at the end of the file, for an error, or with an exception raised in @p xsink
    */
    DLLLOCAL int readChar(ExceptionSink* xsink) const {
        unsigned char ch = 0;
        if (read(&ch, 1, xsink) != 1)
            return -1;
        return (int)ch;
    }

    DLLLOCAL qore_offset_t readData(void* dest, size_t limit, qore_file_read_deadline& read_deadline,
            const char* mname, ExceptionSink* xsink, const char* timeout_error = "FILE-READ-TIMEOUT",
            bool readonly_context = true, bool* replayed = nullptr) {
        if (size_t n = lookahead->take(dest, limit)) {
            if (replayed) {
                *replayed = true;
            }
            return n;
        }
#ifndef _Q_WINDOWS
        // A nonblocking read before polling returns buffered data or EOF immediately and avoids platform-specific
        // cases where poll() does not report EOF on a FIFO with no writers. Blocking descriptors must poll first.
        int flags = fcntl(fd, F_GETFL, 0);
        if (flags >= 0 && (flags & O_NONBLOCK)) {
            while (true) {
                if (qore_check_cancel(xsink, "file read")) {
                    return -1;
                }
                if (read_deadline.getTimeout() > 0 && read_deadline.expired()) {
                    raiseReadTimeout(read_deadline, mname, timeout_error, readonly_context, xsink);
                    return -1;
                }

                // the ends recorded before the read (see clearFifoEndRead())
                uint64_t seq = fifoSeqBeforeRead();
                qore_offset_t rc = ::read(fd, dest, std::min(limit, QORE_FD_IO_MAX_SIZE));
                int read_errno = errno;
                if (rc >= 0) {
                    noteReadResult(rc, limit, seq);
                    return rc;
                }
                if (read_errno == EINTR) {
                    continue;
                }
                if (read_errno == EAGAIN
#ifdef EWOULDBLOCK
                        || read_errno == EWOULDBLOCK
#endif
                ) {
#ifdef DEBUG
                    qore_dbg_file_read_no_data(fd);
#endif
                    // the pipe has a writer again: the wait below reports its data and the end of the pipe
                    clearFifoEndRead(seq);
                    break;
                }

                if (readonly_context) {
                    xsink->raiseErrnoException("FILE-READ-ERROR", read_errno,
                        "error reading file in ReadOnlyFile::%s()", mname);
                } else {
                    xsink->raiseErrnoException("FILE-READ-ERROR", read_errno, "error reading file");
                }
                return -1;
            }
        }

#ifdef DARWIN
        // select(2) does not report the end of a named pipe again once a read has returned it (see fifo_end_read):
        // the end is returned again unless the pipe has data at once (a new writer's).  A read would return the end
        // without waiting while the pipe has no writer, but would wait for a new writer that has written nothing,
        // which cannot be told apart without making the descriptor nonblocking, which its other holders would see
        // (see FileStreamIo.h); the end is returned then too, and the new writer's data once select(2) reports it.
        // A nonblocking descriptor has been read above.  The end that a read of another File of the pipe has returned
        // is taken as this one's, as no wait reports it either (qore#8413)
        adoptFifoEndRead();
        if (fifo_end_read) {
            if (qore_check_cancel(xsink, "file read")) {
                return -1;
            }
            int ready = fifoEndReadReady();
            if (ready < 0) {
                xsink->raiseErrnoException("FILE-SELECT-ERROR", errno, "select(2) returned an error in call to "
                    "File::%s()", mname);
                return -1;
            }
            if (!ready) {
                return 0;
            }
        }
#endif
#endif

        while (true) {
            if (qore_check_cancel(xsink, "file read")) {
                return -1;
            }

            int poll_timeout_ms;
            if (!read_deadline.getPollTimeout(poll_timeout_ms)) {
                raiseReadTimeout(read_deadline, mname, timeout_error, readonly_context, xsink);
                return -1;
            }

            int ready = select(poll_timeout_ms, true, mname, xsink);
            if (*xsink) {
                return -1;
            }
            if (!ready) {
                if (read_deadline.expired()) {
                    raiseReadTimeout(read_deadline, mname, timeout_error, readonly_context, xsink);
                    return -1;
                }
                continue;
            }
#ifdef DARWIN
            if (ready == QF_POLL_FIFO_END) {
                // a read of another File of the pipe returned its end during the wait: the end is returned unless the
                // pipe has data at once, as at the end that this File's read returned (see above)
                int now = fifoEndReadReady();
                if (now < 0) {
                    xsink->raiseErrnoException("FILE-SELECT-ERROR", errno, "select(2) returned an error in call to "
                        "File::%s()", mname);
                    return -1;
                }
                if (!now) {
                    return 0;
                }
            }
#endif

            if (qore_check_cancel(xsink, "file read")) {
                return -1;
            }

#ifdef DEBUG
            qore_dbg_file_read_ready(fd);
#endif
            // the ends recorded before the read (see clearFifoEndRead())
            uint64_t seq = fifoSeqBeforeRead();
            qore_offset_t rc = ::read(fd, dest, std::min(limit, QORE_FD_IO_MAX_SIZE));
            int read_errno = errno;
            if (rc >= 0) {
                noteReadResult(rc, limit, seq);
                return rc;
            }

            if (read_errno == EINTR) {
                continue;
            }
            if (wouldBlock(read_errno)) {
                // the descriptor was reported readable, but another holder of the pipe took the data first, or the
                // descriptor was made nonblocking by another holder after the check above: the read waits again, for
                // the rest of the timeout.  A nonblocking read without data means that a named pipe has a writer, so
                // the end of the pipe that a read returned before is not reported at once any more (see
                // fifo_end_read), and the wait waits for data or for the end of the pipe
                clearFifoEndRead(seq);
                continue;
            }

            if (readonly_context) {
                xsink->raiseErrnoException("FILE-READ-ERROR", read_errno,
                    "error reading file in ReadOnlyFile::%s()", mname);
            } else {
                xsink->raiseErrnoException("FILE-READ-ERROR", read_errno, "error reading file");
            }
            return -1;
        }
    }

    DLLLOCAL qore_offset_t readData(void* dest, size_t limit, int timeout_ms, const char* mname,
            ExceptionSink* xsink, const char* timeout_error = "FILE-READ-TIMEOUT", bool readonly_context = true) {
        qore_file_read_deadline read_deadline(timeout_ms);
        return readData(dest, limit, read_deadline, mname, xsink, timeout_error, readonly_context);
    }

    DLLLOCAL QoreStringNode* readString(qore_offset_t size, int timeout_ms, const char* mname, ExceptionSink* xsink) {
        qore_file_read_deadline read_deadline(timeout_ms);
        f_read_t my_read = [this, &read_deadline, mname](void* dest, size_t limit, ExceptionSink* read_xsink) {
            return readData(dest, limit, read_deadline, mname, read_xsink);
        };
        // the encoding and the option are read with the lock held, as they are set with it
        const QoreEncoding* enc;
        // the encoding that an exception names (see getMessageEncoding())
        const QoreEncoding* name_enc;
        qore_encoding_errors_t mode;
        bool regular;
        bool at_start;
        // the encoding of the byte order of the text read at the start of the file
        const QoreEncoding* text_enc = nullptr;
        {
            AutoLocker al(m);
            // characters of text in a stateful encoding are read in the shift state left by the text read before
            // them; the lock serializes the use of the decoder
            if (useDecoder(size > 0)) {
                return decoder.readChars(charset, size, my_read, encoding_errors,
                    {"ReadOnlyFile", mname, "text read", 0}, xsink);
            }
            // text read after the start of the file is not the start of a text, which can start with a byte order
            // mark (qore#8686); a byte order mark is removed only at the start of the text, in every encoding that has
            // one; the start is checked once
            bool can_bom = canStartWithBom();
            bool text_start = can_bom && atTextStart();
            enc = getTextEncoding(text_start);
            name_enc = getMessageEncoding(enc);
            at_start = !can_bom || text_start;
            mode = encoding_errors;
            regular = isRegularFile();
        }
        // in a regular file, the bytes read after the characters returned are given back with lseek(); otherwise
        // they stay with the text returned
        std::string leftover;
        QoreStringNode* rv = q_read_string(xsink, size, enc, my_read, mode, "ReadOnlyFile", mname, &text_enc, at_start,
            regular ? &leftover : nullptr, name_enc);
        if (at_start && text_enc && text_enc != enc
                && !qore_encoding_private::get(*enc)->iconv_source_code.empty()) {
            // a byte order mark at the start of the file gives the byte order of the text read after it, as with
            // the lines (see getLineEncoding()); the encoding is checked as the lock was released
            AutoLocker al(m);
            if (is_open && charset == enc) {
                line_bom_enc = text_enc;
            }
        }
        if (!leftover.empty()) {
            // the lock is held, so that a concurrent close() cannot make it seek a descriptor reused by then
            AutoLocker al(m);
            if (is_open && lseek(fd, -static_cast<off_t>(leftover.size()), SEEK_CUR) <= 0) {
                // the position is no longer known to be after the start of the text (see start_passed)
                start_passed.store(false, std::memory_order_relaxed);
            }
        }
        return rv;
    }

    //! returns true if text is read with the decoder; the lock must be held
    /** @param char_read true for a read of a number of characters, which needs the decoder in a stateful encoding;
        other reads of text need it once the decoder has been used, as the text continues in its shift state, and
        when the text is checked (the encoding_errors option is not \c "keep"), as the decoder checks it
    */
    DLLLOCAL bool useDecoder(bool char_read) const {
        return qore_encoding_private::isStateful(charset)
            && (char_read || decoder.active() || encoding_errors != qore_encoding_errors_t::KEEP);
    }

    //! returns a function object that reads bytes from the file for the decoder; the lock must be held
    DLLLOCAL f_read_t getDecoderReadFunc() {
        return [this](void* dest, size_t limit, ExceptionSink* xsink) -> qore_offset_t {
            ssize_t rc = read(dest, limit, xsink);
            if (rc < 0) {
                // a wait for data that was cancelled has raised its exception
                if (!*xsink) {
                    xsink->raiseErrnoException("FILE-READ-ERROR", errno, "error reading file");
                }
                return -1;
            }
            return rc;
        };
    }

    //! reads a line with the decoder; the lock must be held
    /** @param eol the end-of-line marker in UTF-8, or empty for any of \c "\n", \c "\r", or \c "\r\n"

        @return 0 if data was read, -1 if no data was read (end of file) or an exception was raised
    */
    DLLLOCAL int readDecoderLine(const std::string& eol, QoreString& str, bool incl_eol, ExceptionSink* xsink) {
        // a terminal is not read past a carriage return
        SimpleRefHolder<QoreStringNode> line(decoder.readLine(charset, eol, !incl_eol, !isatty(fd),
            getDecoderReadFunc(), encoding_errors, {"ReadOnlyFile", "readLine", "line read", 0}, xsink));
        if (!line) {
            return -1;
        }
        // the line is in the encoding of the file, as \a str, or tagged ISO-8859-1 if it is not valid in it and the
        // encoding_errors option is "latin1"
        assert(line->getEncoding() == str.getEncoding() || line->getEncoding() == QCS_ISO_8859_1);
        str.concat(line->c_str(), line->size());
        if (line->getEncoding() != str.getEncoding()) {
            str.setEncoding(line->getEncoding());
        }
        return 0;
    }

    //! resets the state of the text read for a new descriptor or encoding; the lock must be held
    /** The decoder returns to the initial shift state, the byte order given by a byte order mark at the start of the
        file is dropped, and the position is no longer known to be after the start of the text (see start_passed)
    */
    DLLLOCAL void resetText() {
        decoder.reset();
        line_bom_enc = nullptr;
        start_passed.store(false, std::memory_order_relaxed);
    }

    //! returns the encoding that a line is read in; the lock must be held
    /** A line read at the start of a file in a Unicode encoding (UTF-16, UTF-32, ...) reads a byte order mark there,
        which is not part of the line; in an encoding without a byte order (\c "UTF-16", \c "UTF-32"), the mark gives
        the byte order of the line and of the lines read after it, as with File::read() and StreamReader::readLine()
        (qore#8689).  The start of the file is offset 0 of a regular file, and the start of the data read from another
        file (ex: a pipe, a FIFO or stdin), as with File::read() and File::getchar() (qore#8899); in another file, the
        bytes read in place of a mark are the start of the line, and are returned in \a first

        @param first receives the bytes read at the start of the data of a file that is not a regular file that are
        not a byte order mark (see readStreamStartEncoding()); at least 4 bytes
        @param first_len set to the number of bytes in \a first
        @param xsink for the exception raised when the read of the mark is cancelled or fails; may be nullptr

        @return the encoding, or nullptr if an exception was raised
    */
    DLLLOCAL const QoreEncoding* getLineEncoding(char* first, size_t& first_len, ExceptionSink* xsink) {
        first_len = 0;
        bool regular = false;
        if (!canStartWithBom() || !atTextStart(regular)) {
            return line_bom_enc ? line_bom_enc : charset;
        }
        return regular ? getRegularStartEncoding(xsink) : readStreamStartEncoding(first, first_len, xsink);
    }

    //! reads a byte order mark at the start of a regular file and returns the encoding of the text after it; the lock
    //! must be held
    /** The file is at offset 0, and its encoding can start with a byte order mark (see canStartWithBom()); in an
        encoding without a byte order, the mark gives the byte order of the text read after it (see line_bom_enc)

        @param xsink for the exception raised when the read of the mark is cancelled; may be nullptr

        @return the encoding, or nullptr if an exception was raised
    */
    DLLLOCAL const QoreEncoding* getRegularStartEncoding(ExceptionSink* xsink) {
        // the start of the file gives the byte order of the lines read in it
        line_bom_enc = nullptr;
        size_t max_bom = q_get_bom_max_len(charset);
        assert(max_bom && max_bom <= 4);
        char buf[4];
        size_t len = peekStart(buf, max_bom);
        size_t bom_len = 0;
        const QoreEncoding* bom_enc = q_get_start_bom(charset, buf, len, bom_len);
        if (!bom_enc) {
            return charset;
        }
        // the mark is read as the first bytes of the line are (with their read events), and is not part of the line
        char mark[4];
        size_t read_len = 0;
        while (read_len < bom_len) {
            ssize_t rc = read(mark + read_len, bom_len - read_len, xsink);
            if (rc <= 0) {
                if (xsink && *xsink) {
                    return nullptr;
                }
                // the file was truncated meanwhile: the bytes read are the line
                lseek(fd, 0, SEEK_SET);
                start_passed.store(false, std::memory_order_relaxed);
                return charset;
            }
            read_len += rc;
        }
        if (bom_enc != charset) {
            line_bom_enc = bom_enc;
        }
        return bom_enc;
    }

    //! reads the first bytes of the text of a file that is not a regular file (ex: a pipe or a FIFO), where a byte
    //! order mark gives the encoding of the text after it; the lock must be held
    /** The file is at the start of its text (see atTextStart()), and its encoding can start with a byte order mark (see
        canStartWithBom()).  As many bytes are read as the longest mark of the encoding has, which is not more than
        the code unit of the encoding, so that no byte after the first character is read; in an encoding without a
        byte order, the mark gives the byte order of the text read after it (see line_bom_enc), as with
        ReadOnlyFile::read() (qore#8779)

        @param first receives the bytes read that are not a byte order mark: the start of the first character; at
        least 4 bytes
        @param first_len set to the number of bytes in \a first
        @param xsink for the exception raised when the read is cancelled or fails; may be nullptr

        @return the encoding, or nullptr if an exception was raised
    */
    DLLLOCAL const QoreEncoding* readStreamStartEncoding(char* first, size_t& first_len, ExceptionSink* xsink) {
        size_t max_bom = q_get_bom_max_len(charset);
        assert(max_bom && max_bom <= 4 && max_bom <= static_cast<size_t>(charset->getMinCharWidth()));
        char buf[4];
        size_t len = 0;
        while (len < max_bom) {
            ssize_t rc = read(buf + len, max_bom - len, xsink);
            if (rc <= 0) {
                if (xsink && *xsink) {
                    return nullptr;
                }
                // the end of the text
                break;
            }
            len += rc;
        }
        size_t bom_len = 0;
        const QoreEncoding* bom_enc = len ? q_get_start_bom(charset, buf, len, bom_len) : nullptr;
        if (!bom_enc) {
            memcpy(first, buf, len);
            first_len = len;
            return charset;
        }
        first_len = len - bom_len;
        memcpy(first, buf + bom_len, first_len);
        if (bom_enc != charset) {
            line_bom_enc = bom_enc;
        }
        return bom_enc;
    }

    //! copies up to \a size bytes from the start of a regular file to \a buf without reading them; the lock must be
    //! held
    /** The position of the file does not change, and no read event is raised

        @return the number of bytes copied; 0 at the end of the file or for an error
    */
    DLLLOCAL size_t peekStart(char* buf, size_t size) const {
        size_t len = 0;
        while (len < size) {
#ifdef _Q_WINDOWS
            // the file is at offset 0 (see getLineEncoding()); it is returned there below
            ssize_t rc = ::read(fd, buf + len, size - len);
#else
            ssize_t rc = ::pread(fd, buf + len, size - len, static_cast<off_t>(len));
#endif
            if (rc < 0 && errno == EINTR) {
                continue;
            }
            if (rc <= 0) {
                break;
            }
            len += rc;
        }
#ifdef _Q_WINDOWS
        lseek(fd, 0, SEEK_SET);
#endif
        return len;
    }

    //! reads one character of text in a stateful encoding; the lock must be held
    DLLLOCAL QoreStringNode* readDecoderChar(ExceptionSink* xsink) {
        assert(qore_encoding_private::isStateful(charset));
        return decoder.readChars(charset, 1, getDecoderReadFunc(), encoding_errors,
            {"ReadOnlyFile", "getchar", "character read", 0}, xsink);
    }

    DLLLOCAL char* readBlock(qore_offset_t &size, int timeout_ms, const char* mname, ExceptionSink* xsink) {
        size_t bs = size > 0 && size < DEFAULT_FILE_BUFSIZE ? size : DEFAULT_FILE_BUFSIZE;
        size_t br = 0;
        char* buf = static_cast<char*>(malloc(sizeof(char) * bs));
        char* bbuf = nullptr;
        if (!buf) {
            qore_raise_allocation_failure(xsink, "the buffer for reading a file");
            return nullptr;
        }

        qore_file_read_deadline read_deadline(timeout_ms);

        while (true) {
            bool replayed = false;
            qore_offset_t rc = readData(buf, bs, read_deadline, mname, xsink, "FILE-READ-TIMEOUT", true, &replayed);
            //printd(5, "readBlock(fd: %d, buf: %p, bs: %d) rc: %d\n", fd, buf, bs, rc);
            if (rc <= 0)
                break;

            // enlarge bbuf (ensure buffer is 1 byte bigger than needed)
            char* new_bbuf;
#ifdef DEBUG
            // test hook: the memory cannot be allocated (dbg_fail_binary_reserve_over())
            if (qore_dbg_binary_reserve_must_fail(br + rc + 1)) {
                new_bbuf = nullptr;
            } else {
                new_bbuf = static_cast<char*>(realloc(bbuf, br + rc + 1));
            }
#else
            new_bbuf = static_cast<char*>(realloc(bbuf, br + rc + 1));
#endif
            if (!new_bbuf) {
                char context[64];
                snprintf(context, sizeof(context), "the data of a file after %zu bytes", br);
                qore_raise_allocation_failure(xsink, context);
                break;
            }
            bbuf = new_bbuf;
            // append buffer to bbuf
            memcpy(bbuf + br, buf, rc);
            br += rc;

            if (!replayed) {
                do_read_event_unlocked(rc, br, size);
            }

            if (size > 0) {
                if (size - br < bs)
                    bs = size - br;
                if (br >= (size_t)size)
                    break;
            }
        }
        free(buf);
        if (*xsink) {
            if (bbuf)
                free(bbuf);
            return nullptr;
        }
        size = br;
        return bbuf;
    }

    DLLLOCAL static void raiseReadTimeout(const qore_file_read_deadline& read_deadline, const char* mname,
            const char* timeout_error, bool readonly_context, ExceptionSink* xsink) {
        if (readonly_context) {
            xsink->raiseException(timeout_error, "timeout limit exceeded (%d ms) reading file block in "
                "ReadOnlyFile::%s()", read_deadline.getTimeout(), mname);
        } else {
            xsink->raiseException(timeout_error, "timeout limit exceeded (%d ms) reading file",
                read_deadline.getTimeout());
        }
    }

    DLLLOCAL QoreStringNode* readLine(bool incl_eol, ExceptionSink* xsink) {
        QoreStringNodeHolder str(new QoreStringNode(charset));

        int rc = readLine(**str, incl_eol, xsink);
        if (*xsink) {
            return nullptr;
        }

        if (rc == -2) {
            xsink->raiseException("FILE-READLINE-ERROR", "file has not been opened");
            return 0;
        }

        return rc == -1 ? 0 : str.release();
    }

    //! returns the bytes of a character in an encoding as they are in the middle of text in it
    /** Without the bytes that iconv writes at the start of text in a stateful encoding; empty if the character
        cannot be represented in the encoding
    */
    DLLLOCAL static std::string getCharBytes(const QoreEncoding* enc, unsigned cp) {
        QoreString s(enc);
        if (s.concatUnicode(cp)) {
            return std::string();
        }
        qore_string_private::get(s)->removeStatefulPrefix();
        return std::string(s.c_str(), s.size());
    }

    //! Restore the descriptor position where possible, or keep the bytes for the next read. The lock must be held.
    DLLLOCAL void returnAfterCr(const char* data, size_t len) {
        if (lseek(fd, -static_cast<off_t>(len), SEEK_CUR) < 0) {
            lookahead->putBack(data, len);
        }
    }

    //! ends a line that ends with a carriage return (see readUntilMarker()); the lock must be held
    /** A marker that follows the carriage return is part of the end of the line if the file is not a terminal; other
        bytes read to look for it are returned by the next read

        Always inlined: called by readUntilMarker() out of line, it made the compiler keep a frame pointer there and
        spill registers in the loop that reads each byte of a line (qore#8899)

        @param marker the end-of-line marker, in the encoding of the line
        @param cr_marker the carriage return, in the encoding of the line, which \a str ends with
        @param str the line read
        @param include_marker if false, the carriage return and a marker after it are removed from \a str
        @param tty true if the file is a terminal
        @param xsink for exceptions; may be nullptr
    */
    DLLLOCAL __attribute__((always_inline)) inline void endCrLine(const std::string& marker, const std::string& cr_marker, QoreString& str,
            bool include_marker, bool tty, ExceptionSink* xsink) {
        size_t cr_end = str.size();
        if (!tty) {
            std::string next;
            int ch;
            while (next.size() < marker.size() && (ch = readChar(xsink)) >= 0) {
                next.push_back(static_cast<char>(ch));
            }
            if (next == marker) {
                str.concat(next.data(), next.size());
            } else if (!next.empty()) {
                returnAfterCr(next.data(), next.size());
            }
        }
        if (!include_marker) {
            str.terminate(cr_end - cr_marker.size());
        }
    }

    //! reads until the given marker in the file's encoding is read at a character boundary; the lock must be held
    /** A marker is only found at a character boundary (see QoreMarkerBoundary): in an encoding with characters of a
        minimum width of more than one byte (UTF-16, UTF-32), and in a variable-width encoding whose characters can
        contain bytes that are other characters (Big5, Shift_JIS, GBK), as StreamReader::readLine() finds it

        @param enc the encoding of the line (see getLineEncoding())
        @param marker the marker, in \a enc
        @param str the string read
        @param include_marker if true, the marker is included in the string
        @param cr_marker if not empty, a carriage return in \a enc that also ends the line, followed
        or not by the marker
        @param terminated if supplied, set to true when the full marker is read, even if trimmed
        @param xsink for exceptions; may be nullptr

        @return 0 if data was read, -1 if no data was read (end of file) or an exception was raised

        @note the line read starts at the start of \a str, which can hold bytes already read (see
        readFirstUntilMarker())
    */
    DLLLOCAL int readUntilMarker(const QoreEncoding* enc, const std::string& marker, QoreString& str,
            bool include_marker, const std::string& cr_marker, ExceptionSink* xsink, bool* terminated = nullptr) {
        assert(!marker.empty());
        const bool tty = (bool)isatty(fd);
        // the line starts at a character boundary
        QoreMarkerBoundary boundary(enc, std::max(marker.size(), cr_marker.size()));
        // true if the string ends with the given marker at a character boundary
        auto ends_with = [&str, &boundary](const std::string& m) -> bool {
            return boundary.endsWith(str.c_str(), str.size(), m.data(), m.size());
        };
        int ch, rc = -1;
        int char_count = 0;
        while ((ch = readChar(xsink)) >= 0) {
            if (xsink && ++char_count >= 100) {
                char_count = 0;
                if (qore_check_cancel(xsink, "file readLine")) {
                    return -1;
                }
            }
            str.concat(static_cast<char>(ch));
            boundary.update(str.c_str(), str.size());
            rc = 0;
            if (ends_with(marker)) {
                if (terminated) {
                    *terminated = true;
                }
                if (!include_marker) {
                    str.terminate(str.size() - marker.size());
                }
                break;
            }
            if (ends_with(cr_marker)) {
                endCrLine(marker, cr_marker, str, include_marker, tty, xsink);
                break;
            }
        }
        return rc;
    }

    //! reads a line that starts with the bytes read at the start of the data in place of a byte order mark (see
    //! getLineEncoding()) until the given marker, as readUntilMarker() does; the lock must be held
    /** The bytes are kept apart from readUntilMarker(), which reads every line, so that a line read without them
        does not pay for them; this function is not inlined, as it is called only for the first line of the data of a
        file that is not a regular file, so that the code of the callers stays as it is without it

        @param enc the encoding of the line (see getLineEncoding())
        @param marker the marker, in \a enc
        @param str the string read
        @param include_marker if true, the marker is included in the string
        @param cr_marker if not empty, a carriage return in \a enc that also ends the line, followed
        or not by the marker
        @param first the bytes read at the start of the data, which start the line; not more than a code unit of
        \a enc, and so not more than a marker
        @param first_len the number of bytes in \a first; not 0
        @param xsink for exceptions; may be nullptr

        @return 0 (data was read), or -1 if an exception was raised
    */
    DLLLOCAL __attribute__((noinline, cold)) int readFirstUntilMarker(const QoreEncoding* enc, const std::string& marker, QoreString& str,
            bool include_marker, const std::string& cr_marker, const char* first, size_t first_len,
            ExceptionSink* xsink) {
        assert(first_len && first_len <= static_cast<size_t>(enc->getMinCharWidth()));
        assert(str.empty());
        str.concat(first, first_len);
        // the bytes can be a whole character (a line feed in UTF-16), which ends the line
        QoreMarkerBoundary boundary(enc, std::max(marker.size(), cr_marker.size()));
        boundary.update(str.c_str(), str.size());
        if (boundary.endsWith(str.c_str(), str.size(), marker.data(), marker.size())) {
            if (!include_marker) {
                str.terminate(str.size() - marker.size());
            }
            return 0;
        }
        if (boundary.endsWith(str.c_str(), str.size(), cr_marker.data(), cr_marker.size())) {
            endCrLine(marker, cr_marker, str, include_marker, (bool)isatty(fd), xsink);
            return 0;
        }
        // the rest of the line; readUntilMarker() follows the characters of the line from the start of str
        return readUntilMarker(enc, marker, str, include_marker, cr_marker, xsink) < 0 && xsink && *xsink ? -1 : 0;
    }

    //! reads until the given end-of-line marker, converted to the file's encoding, is read
    DLLLOCAL QoreStringNode* readUntilText(const QoreString& eol, bool incl_eol, ExceptionSink* xsink) {
        TempEncodingHelper teol(eol, charset, xsink);
        if (!teol) {
            return nullptr;
        }
        // the bytes that iconv writes at the start of text in a stateful encoding are not in the middle of the text
        teol.makeTemp();
        qore_string_private::get(const_cast<QoreString&>(**teol))->removeStatefulPrefix();
        if (!teol->size()) {
            return readLine(incl_eol, xsink);
        }
        std::string marker(teol->c_str(), teol->size());
        QoreStringNodeHolder str(new QoreStringNode(charset));
        int rc;
        {
            AutoLocker al(m);
            assert(!in_non_block);
            if (!is_open) {
                xsink->raiseException("FILE-READLINE-ERROR", "file has not been opened");
                return nullptr;
            }
            TextEncodingTag tag(*this, **str);
            if (useDecoder(false)) {
                TempEncodingHelper eol_utf8(eol, QCS_UTF8, xsink);
                if (!eol_utf8) {
                    return nullptr;
                }
                // the decoder checks the text
                rc = readDecoderLine(std::string(eol_utf8->c_str(), eol_utf8->size()), **str, incl_eol, xsink);
            } else {
                // a byte order mark at the start of the file is not part of the line, and can give its byte order
                char first[4];
                size_t first_len;
                const QoreEncoding* enc = getLineEncoding(first, first_len, xsink);
                if (!enc) {
                    return nullptr;
                }
                if (enc != charset) {
                    // the marker is converted to the byte order of the line
                    TempEncodingHelper benc_eol(eol, enc, xsink);
                    if (!benc_eol) {
                        return nullptr;
                    }
                    marker.assign(benc_eol->c_str(), benc_eol->size());
                    str->setEncoding(enc);
                }
                bool regular;
                bool terminated = false;
                bool first_utf8 = enc == QCS_UTF8 && atTextStart(regular);
                rc = first_len
                    ? readFirstUntilMarker(enc, marker, **str, incl_eol, std::string(), first, first_len, xsink)
                    : readUntilMarker(enc, marker, **str, incl_eol, std::string(), xsink, &terminated);
                if (!rc && first_utf8) {
                    q_remove_utf8_line_bom(**str);
                    if (str->empty() && !terminated) {
                        return nullptr;
                    }
                }
                if (!rc && !*xsink && q_check_read_text(**str, getMessageEncoding(str->getEncoding()),
                        encoding_errors, "ReadOnlyFile", "readLine", "line read", xsink)) {
                    return nullptr;
                }
            }
        }
        if (*xsink) {
            return nullptr;
        }
        return rc == -1 ? nullptr : str.release();
    }

    //! reads a line; the text read is checked with the encoding_errors option only if \a xsink is given
    DLLLOCAL int readLine(QoreString& str, bool incl_eol = true, ExceptionSink* xsink = nullptr) {
        str.clear();

        AutoLocker al(m);
        assert(!in_non_block);

        if (!is_open)
            return -2;

        TextEncodingTag tag(*this, str);
        bool regular;
        bool first_utf8 = charset == QCS_UTF8 && atTextStart(regular);
        bool terminated = false;
        int rc = readLineIntern(str, incl_eol, xsink, terminated);
        if (!rc && first_utf8) {
            q_remove_utf8_line_bom(str);
            if (str.empty() && !terminated) {
                return -1;
            }
        }
        if (xsink && !rc && !*xsink && !useDecoder(false)
            && q_check_read_text(str, getMessageEncoding(str.getEncoding()), encoding_errors, "ReadOnlyFile",
                "readLine", "line read", xsink)) {
            return -1;
        }
        return rc;
    }

    //! reads a line; the lock must be held
    DLLLOCAL int readLineIntern(QoreString& str, bool incl_eol, ExceptionSink* xsink, bool& terminated) {
        // text in a stateful encoding that continues the text read with the decoder is read with it, and also any
        // text in it that is checked; without an exception sink, text is not checked
        if (xsink ? useDecoder(false) : (qore_encoding_private::isStateful(charset) && decoder.active())) {
            if (xsink) {
                return readDecoderLine(std::string(), str, incl_eol, xsink);
            }
            ExceptionSink local_xsink;
            int rc = readDecoderLine(std::string(), str, incl_eol, &local_xsink);
            local_xsink.clear();
            return rc;
        }

        // a byte order mark at the start of the file is not part of the line, and can give its byte order
        char first[4];
        size_t first_len;
        const QoreEncoding* enc = getLineEncoding(first, first_len, xsink);
        if (!enc) {
            return -1;
        }
        if (enc != charset) {
            str.setEncoding(enc);
        }

        // the end-of-line characters are not single ASCII bytes in an encoding that is not ASCII-compatible
        // (UTF-16, EBCDIC); they are searched for in the encoding of the line
        if (!enc->isAsciiCompat()) {
            std::string lf = getCharBytes(enc, '\n');
            // an encoding that cannot represent a line feed is read byte by byte below
            if (!lf.empty()) {
                return first_len
                    ? readFirstUntilMarker(enc, lf, str, incl_eol, getCharBytes(enc, '\r'), first, first_len, xsink)
                    : readUntilMarker(enc, lf, str, incl_eol, getCharBytes(enc, '\r'), xsink);
            }
        }
        // bytes are read in place of a byte order mark only in an encoding whose mark is not longer than its code
        // unit (UTF-16, UTF-32), which is not ASCII-compatible and has a line feed
        assert(!first_len);

        bool tty = (bool)isatty(fd);

        int ch, rc = -1;
        int char_count = 0;
        const int check_interval = 100;  // Check cancel/interrupt every 100 characters

        while ((ch = readChar(xsink)) >= 0) {
            // Check for cancellation or program interrupt periodically
            if (xsink && ++char_count >= check_interval) {
                char_count = 0;
                if (qore_check_cancel(xsink, "file readLine")) {
                    return -1;
                }
            }

            str.concat((char)ch);
            if (rc == -1)
                rc = 0;

            if (ch == '\r') {
                // see if next byte is \n' if we're not connected to a terminal device
                if (!tty) {
                    ch = readChar(xsink);
                    if (ch >= 0) {
                        if (ch == '\n') {
                            if (incl_eol)
                                str.concat((char)ch);
                        } else {
                            char byte = static_cast<char>(ch);
                            returnAfterCr(&byte, 1);
                        }
                    }
                }
                terminated = true;
                if (!incl_eol)
                    str.terminate(str.strlen() - 1);
                break;
            }

            if (ch == '\n') {
                terminated = true;
                if (!incl_eol)
                    str.terminate(str.strlen() - 1);
                break;
            }
        }

        return rc;
    }

    DLLLOCAL int readUntil(char byte, QoreString& str, bool incl_byte = true, ExceptionSink* xsink = nullptr) {
        str.clear();

        AutoLocker al(m);
        assert(!in_non_block);

        if (!is_open)
            return -2;

        TextEncodingTag tag(*this, str);
        int ch, rc = -1;
        int char_count = 0;
        const int check_interval = 100;  // Check cancel/interrupt every 100 characters

        while ((ch = readChar(xsink)) >= 0) {
            // Check for cancellation or program interrupt periodically
            if (xsink && ++char_count >= check_interval) {
                char_count = 0;
                if (qore_check_cancel(xsink, "file readUntil")) {
                    return -1;
                }
            }

            char c = ch;
            str.concat(c);
            if (rc == -1)
                rc = 0;
            if (c == byte) {
                if (!incl_byte)
                    str.terminate(str.strlen() - 1);
                break;
            }
        }

        if (xsink && !rc && !*xsink
            && q_check_read_text(str, getMessageEncoding(str.getEncoding()), encoding_errors, "ReadOnlyFile",
                "readUntil", "text read", xsink)) {
            return -1;
        }
        return rc;
    }

    DLLLOCAL QoreStringNode* readUntil(const char* bytes, bool incl_bytes, ExceptionSink* xsink) {
        QoreStringNodeHolder str(new QoreStringNode(charset));

        int rc = readUntil(bytes, **str, incl_bytes, xsink);
        if (*xsink) {
            return nullptr;
        }

        if (rc == -2) {
            xsink->raiseException("FILE-READLINE-ERROR", "file has not been opened");
            return 0;
        }

        return rc == -1 ? 0 : str.release();
    }

    // not the most efficient search algorithm, restarts the search the byte after it fails for multi-byte patterns
    DLLLOCAL int readUntil(const char* bytes, QoreString& str, bool incl_bytes, ExceptionSink* xsink = nullptr) {
        if (!bytes[1])
            return readUntil(bytes[0], str, incl_bytes, xsink);

        str.clear();

        AutoLocker al(m);
        assert(!in_non_block);

        if (!is_open)
            return -2;

        TextEncodingTag tag(*this, str);
        // offset in bytes
        unsigned pos = 0;

        int ch, rc = -1;
        int char_count = 0;
        const int check_interval = 100;  // Check cancel/interrupt every 100 characters

        while ((ch = readChar(xsink)) >= 0) {
            // Check for cancellation or program interrupt periodically
            if (xsink && ++char_count >= check_interval) {
                char_count = 0;
                if (qore_check_cancel(xsink, "file readUntil")) {
                    return -1;
                }
            }

            char c = ch;
            str.concat(c);
            if (rc == -1)
                rc = 0;

            if (c == bytes[pos]) {
                ++pos;
                if (!bytes[pos]) {
                    if (!incl_bytes)
                        str.terminate(str.strlen() - pos);
                    break;
                }
            } else if (pos) {
                // bytes=aaac read=aaaac str=aaa pos=3
                //          ^         ^
                // restart search with characters already added to the string if more than 1 character was matched previously
                if (pos > 1) {
                unsigned ps = 1;
                while (ps < pos) {
                    if (!strncmp(str.getBuffer() + ps, bytes, pos - ps)) {
                        pos -= ps;
                        break;
                    }
                    ++ps;
                }
                if (pos == ps)
                    pos = 0;
                } else {
                    // restart search if failed
                    pos = 0;
                }
            }
        }

        if (xsink && !rc && !*xsink
            && q_check_read_text(str, getMessageEncoding(str.getEncoding()), encoding_errors, "ReadOnlyFile",
                "readUntil", "text read", xsink)) {
            return -1;
        }
        return rc;
    }

    DLLLOCAL bool isTty() const {
        AutoLocker al(m);
        assert(!in_non_block);

        if (!is_open)
            return false;

        return (bool)isatty(fd);
    }

    DLLLOCAL bool isForegroundTty() const {
        AutoLocker al(m);
        assert(!in_non_block);

        if (!is_open || !isatty(fd)) {
            return false;
        }
#ifdef _Q_WINDOWS
        // there are no process groups or job control
        return true;
#else
        // tcgetpgrp() fails if the terminal is not the controlling terminal of the process
        pid_t pgrp = tcgetpgrp(fd);
        return pgrp != -1 && pgrp == getpgrp();
#endif
    }

    DLLLOCAL int detachFd() {
        AutoLocker al(m);
        assert(!in_non_block);

        if (!is_open) {
            return -1;
        }

        // special files (stdout/stderr/stdin) are never closed, so they are not detached either: the object keeps its
        // descriptor and stays open
        if (isStandardStream()) {
            return fd;
        }
        // a descriptor that is or shares the open file description of a standard stream is not handed over for code
        // that the standard-stream rule restricts: the owner of a detached descriptor acts on it outside the checks of
        // the File (qore#8347); the object is left unchanged
        if (refersToStandardStream() && callerRestrictedForStandardStreams()) {
            return -1;
        }
        int rc = fd;
        // any other file (an end of File::getPipe() included) is left closed and without a descriptor, so it can never
        // close the descriptor the caller now owns, and a second call returns -1
        close_intern(true);
        return rc;
    }

    DLLLOCAL size_t getPos() const {
        AutoLocker al(m);
        assert(!in_non_block);

        if (!is_open)
            return -1;

        return lseek(fd, 0, SEEK_CUR);
    }

    DLLLOCAL QoreHashNode* getEvent(int event, int source = QORE_SOURCE_FILE) const {
        // held until it is returned: memory that cannot be allocated for a member (std::bad_alloc) frees it
        // (qore#8743)
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
        if (event_arg) {
            h->setKeyValue("arg", event_arg.refSelf(), nullptr);
        }

        h->setKeyValue("event", event, nullptr);
        h->setKeyValue("source", source, nullptr);
        h->setKeyValue("id", (int64)this, nullptr);

        return h.release();
    }

    //! Sets the event queue and its argument (\a q and \a arg referenced, taken over)
    /** @param parent the object of the file, if the caller marked \a arg and the queue for a registration
        (qore_registered_object_mark_store()) and must store them only if the object was not registered since; then
        \a was_registered is whether it was registered before that
        @return 0 if stored, 1 if \a parent was registered since the caller marked the values: nothing is stored or
        taken over, and the caller marks them again (qore#7882)
    */
    DLLLOCAL int setEventQueue(ExceptionSink* xsink, Queue* q, QoreValue arg, bool with_data,
            const QoreObject* parent = nullptr, bool was_registered = true) {
        Queue* old_queue = nullptr;
        QoreValue old_arg;
        {
            AutoLocker al(m);
            AutoLocker el(event_m);
            if (parent && !was_registered && qore_object_is_registered(parent)) {
                return 1;
            }
            old_queue = event_queue;
            old_arg = event_arg;
            event_queue = q;
            event_arg = arg;
            event_data = with_data;
        }
        // the values replaced are released with no lock held
        if (old_queue) {
            old_arg.discard(xsink);
            old_queue->deref(xsink);
        }
        return 0;
    }

    DLLLOCAL void cleanup(ExceptionSink* xsink) {
        Queue* old_queue = nullptr;
        QoreValue old_arg;
        {
            AutoLocker al(m);
            if (event_queue) {
                // close the file before the delete message is put on the queue
                // the file would be closed anyway in the destructor
                // the queue is released also when an event cannot be allocated (std::bad_alloc), which close_intern()
                // posts once the file is closed: this runs when the object is destroyed, which cannot fail with an
                // exception of C++, so the failure is raised in the sink instead (qore#8772)
                try {
                    close_intern();
                    event_queue->pushAndTakeRef(getEvent(QORE_EVENT_DELETED));
                } catch (const std::bad_alloc&) {
                    qore_raise_allocation_failure(xsink, "the events of the close and deletion of a file");
                }

                // remove the event queue and arg, which are released with no lock held
                AutoLocker el(event_m);
                old_queue = event_queue;
                old_arg = event_arg;
                event_arg.clear();
                event_queue = nullptr;
            }
        }
        if (old_queue) {
            old_arg.discard(xsink);
            old_queue->deref(xsink);
        }
    }

    DLLLOCAL void do_open_event_unlocked(const char* fn, int flags, int mode, const QoreEncoding* enc) const {
        if (event_queue) {
            ReferenceHolder<QoreHashNode> h(getEvent(QORE_EVENT_OPEN_FILE), nullptr);
            h->setKeyValue("filename", new QoreStringNode(fn), nullptr);
            h->setKeyValue("flags", flags, nullptr);
            h->setKeyValue("mode", mode, nullptr);
            h->setKeyValue("encoding", new QoreStringNode(enc->getCode()), nullptr);
            event_queue->pushAndTakeRef(h.release());
        }
    }

    DLLLOCAL void do_opened_event_unlocked(const char* fn, int flags, int mode, const QoreEncoding* enc) const {
        if (event_queue) {
            ReferenceHolder<QoreHashNode> h(getEvent(QORE_EVENT_FILE_OPENED), nullptr);
            h->setKeyValue("source", QORE_SOURCE_FILE, nullptr);
            h->setKeyValue("id", (int64)this, nullptr);
            h->setKeyValue("filename", new QoreStringNode(fn), nullptr);
            h->setKeyValue("flags", flags, nullptr);
            h->setKeyValue("mode", mode, nullptr);
            h->setKeyValue("encoding", new QoreStringNode(enc->getCode()), nullptr);
            event_queue->pushAndTakeRef(h.release());
        }
    }

    DLLLOCAL void do_close_event_unlocked() const {
        if (event_queue) {
            event_queue->pushAndTakeRef(getEvent(QORE_EVENT_CHANNEL_CLOSED));
        }
    }

    DLLLOCAL void do_read_event_unlocked(int64 bytes_read, int64 total_read, int64 bufsize) const {
        // post bytes read on event queue, if any
        if (event_queue) {
            postReadEvent(bytes_read, total_read, bufsize);
        }
    }

    //! posts a read event on the event queue, which is set (see do_read_event_unlocked())
    /** Not inlined: do_read_event_unlocked() is called for each read, also for each byte that readChar() reads, and
        only checks the event queue there; with the event inlined in each read, the compiler did not inline the check
        in readLineIntern() after a change to the code of another function of the line reads (qore#8899)
    */
    DLLLOCAL __attribute__((noinline)) void postReadEvent(int64 bytes_read, int64 total_read, int64 bufsize) const {
        assert(event_queue);
        ReferenceHolder<QoreHashNode> h(getEvent(QORE_EVENT_DATA_READ), nullptr);
        h->setKeyValue("read", bytes_read, nullptr);
        h->setKeyValue("total_read", total_read, nullptr);
        h->setKeyValue("total_to_read", bufsize, nullptr);
        event_queue->pushAndTakeRef(h.release());
    }

    DLLLOCAL void do_write_event_unlocked(int64 bytes_written, int64 total_written, int64 bufsize) const {
        // post bytes sent on event queue, if any
        if (event_queue) {
            ReferenceHolder<QoreHashNode> h(getEvent(QORE_EVENT_DATA_WRITTEN), nullptr);
            h->setKeyValue("written", bytes_written, nullptr);
            h->setKeyValue("total_written", total_written, nullptr);
            h->setKeyValue("total_to_write", bufsize, nullptr);
            event_queue->pushAndTakeRef(h.release());
        }
    }

    DLLLOCAL QoreListNode* stat(ExceptionSink* xsink) const {
        AutoLocker al(m);
        if (checkNonBlock(xsink)) {
            return nullptr;
        }

        if (checkReadOpen(xsink))
            return nullptr;

        struct stat sbuf;
        if (fstat(fd, &sbuf)) {
            xsink->raiseErrnoException("FILE-STAT-ERROR", errno, "fstat() call failed");
            return nullptr;
        }

        return stat_to_list(sbuf);
    }

    DLLLOCAL QoreHashNode* hstat(ExceptionSink* xsink) const {
        AutoLocker al(m);
        if (checkNonBlock(xsink)) {
            return nullptr;
        }

        if (checkReadOpen(xsink))
            return nullptr;

        struct stat sbuf;
        if (fstat(fd, &sbuf)) {
            xsink->raiseErrnoException("FILE-HSTAT-ERROR", errno, "fstat() call failed");
            return nullptr;
        }

        return stat_to_hash(sbuf);
    }

    DLLLOCAL bool hasAcl(ExceptionSink* xsink) const {
        AutoLocker al(m);
        if (checkNonBlock(xsink)) {
            return false;
        }

        if (checkReadOpen(xsink)) {
            return false;
        }

        bool has_acl = false;
        if (q_fd_has_acl(fd, has_acl)) {
            xsink->raiseErrnoException("FILE-ACL-ERROR", errno, "failed to check access control list");
            return false;
        }

        return has_acl;
    }

#ifdef Q_HAVE_STATVFS
    DLLLOCAL QoreHashNode* statvfs(ExceptionSink* xsink) const {
        AutoLocker al(m);
        if (checkNonBlock(xsink)) {
            return nullptr;
        }

        if (checkReadOpen(xsink))
            return nullptr;

        struct statvfs vfs;
#ifdef HAVE_SYS_STATVFS_H
        if (fstatvfs(fd, &vfs)) {
            xsink->raiseErrnoException("FILE-STATVFS-ERROR", errno, "fstatvfs() call failed");
            return nullptr;
        }
#else
        if (q_fstatvfs(filename.c_str(), &vfs)) {
            xsink->raiseErrnoException("FILE-STATVFS-ERROR", errno, "fstatvfs() call failed");
            return nullptr;
        }
#endif

        return statvfs_to_hash(vfs);
    }
#endif

    DLLLOCAL AbstractPollState* startRead(ExceptionSink* xsink, ssize_t bytes);

    //! Sets non-blocking I/O on the file descriptor
    DLLLOCAL int setNonBlockingIo(bool non_blocking, ExceptionSink* xsink);

    //! Throws an exception if the in_non_block flag is set or is not valid
    DLLLOCAL int checkNonBlock(ExceptionSink* xsink) const {
        // must be called with the lock held
        assert(m.trylock());

        if (in_non_block) {
            xsink->raiseException("FILE-NON-BLOCK-ERROR", "a non-blocking operation is currently in progress");
            return -1;
        }

        return 0;
    }

    //! Sets the in_non_block flag
    DLLLOCAL int setNonBlock(ExceptionSink* xsink, bool do_io = true) {
        // must be called with the lock held
        assert(m.trylock());

        if (!checkNonBlock(xsink) && (!do_io || !setNonBlockingIo(true, xsink))) {
            in_non_block = true;
            return 0;
        }
        return -1;
    }

    //! Clears the in_non_block flag
    DLLLOCAL void clearNonBlock(ExceptionSink* xsink) {
        // must be called with the lock held
        assert(m.trylock());

        if (in_non_block) {
            setNonBlockingIo(false, xsink);
            in_non_block = false;
        }
    }

    DLLLOCAL QoreObject* startPollRead(ExceptionSink* xsink, QoreObject* self, const char* path, int64 to_read);
};

//! the private data visitor of the File and ReadOnlyFile classes (qore#7848)
DLLLOCAL QoreListNode* qore_file_check_values(AbstractPrivateData* pd);

//! the private data visitor of the AbstractPollableIoObjectBase class: the values of a File, refused for any other
//! private data (qore#7848)
DLLLOCAL QoreListNode* qore_pollable_base_check_values(AbstractPrivateData* pd);

#endif
