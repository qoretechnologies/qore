/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
  FileOutputStream.h

  Qore Programming Language

  Copyright (C) 2016 - 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_FILEOUTPUTSTREAM_H
#define _QORE_FILEOUTPUTSTREAM_H

#include <stdint.h>
#include <cerrno>
#include <climits>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include "qore/OutputStream.h"
#include "qore/intern/FileStreamIo.h"
#include "qore/intern/QoreInUseMark.h"
#include "qore/intern/QoreIoClassesOps.h"

/**
 * @brief Private data for the Qore::FileOutputStream class.
 */
class FileOutputStream : public OutputStream {

public:
   DLLLOCAL FileOutputStream(const QoreStringNode *fileName, bool append, int mode, const QoreEncoding* encoding, ExceptionSink *xsink) {
      TempEncodingHelper npath(fileName, QCS_DEFAULT, xsink);
      // a path with a NUL character would be cut at the NUL character by the operating system
      if (*xsink || q_check_path(**npath, "FILE-OPEN2-ERROR", xsink)) {
         return;
      }
      f.open2(xsink, npath->getBuffer(), O_WRONLY | (append ? O_APPEND : O_TRUNC) | O_CREAT, mode, encoding);
   }

   DLLLOCAL FileOutputStream(const QoreStringNode *fileName, int flags, int mode, const QoreEncoding* encoding,
         ExceptionSink *xsink) {
      TempEncodingHelper npath(fileName, QCS_DEFAULT, xsink);
      if (*xsink || q_check_path(**npath, "FILE-OPEN2-ERROR", xsink)) {
         return;
      }
      f.open2(xsink, npath->getBuffer(), flags, mode, encoding);
   }

   DLLLOCAL FileOutputStream(int fd) : standard_fd(fd) {
      qore_file_ops(f).makeSpecial(fd);
   }

   DLLLOCAL const char *getName() override {
      return "FileOutputStream";
   }

   DLLLOCAL bool isClosed() override {
      return !f.isOpen();
   }

   //! returns the descriptor of the file, or -1 if it is not open
   DLLLOCAL int getFD() const {
      return f.getFD();
   }

   DLLLOCAL void close(ExceptionSink* xsink) override {
      QoreInUseMark standard;
      QoreInUseHelper call(standard_fd < 0 ? mark : standard, "STREAM-IN-USE-ERROR", getName(), xsink);
      if (!call) {
         return;
      }
      if (isClosed()) {
         raiseClosed(xsink);
         return;
      }
      int rc = f.close();
      if (rc) {
         xsink->raiseException("FILE-CLOSE-ERROR", "Error %d closing file", rc);
      }
   }

   DLLLOCAL void write(const void *ptr, int64 count, ExceptionSink *xsink) override {
      QoreInUseMark standard;
      QoreInUseHelper call(standard_fd < 0 ? mark : standard, "STREAM-IN-USE-ERROR", getName(), xsink);
      if (!call) {
         return;
      }
      if (isClosed()) {
         raiseClosed(xsink);
         return;
      }
      assert(count >= 0);
      // a write that has raised an exception (an I/O error, or the thread cancelled while it waited for room)
      // reports it alone; the number of bytes written is 64-bit, as a write can be of 2 GiB or more
      int64 written = f.write(ptr, static_cast<size_t>(count), xsink);
      if (written != count && !*xsink) {
         xsink->raiseException("FILE-WRITE-ERROR", "Error writing to file");
      }
   }

   DLLLOCAL const QoreEncoding* getEncoding() const { return f.getEncoding(); }

   DLLLOCAL bool supportsNonBlockingIo() const override { return true; }

   DLLLOCAL int getPollableDescriptor() const override { return f.isOpen() ? f.getFD() : -1; }

   //! Writes what can be written without waiting, without changing the descriptor's flags
   /** The descriptor's file status flags belong to its file description, which other holders can share (an
       inherited standard output, a duplicated descriptor, a child process), so O_NONBLOCK is never turned on for the
       write: a pipe, a FIFO or a terminal is written in chunks that a write after write readiness accepts without
       waiting, a socket with MSG_DONTWAIT, and a file or a descriptor that is already nonblocking directly (see
       FileStreamIo.h).

       @note The stream must not share a pipe with another concurrent writer: room that the other writer takes
       between the check and the write makes the write wait for the reader, also on the async I/O thread.
   */
   DLLLOCAL int64 writeNonBlock(const void* ptr, int64 count, ExceptionSink* xsink) override {
      QoreInUseMark standard;
      QoreInUseHelper call(standard_fd < 0 ? mark : standard, "STREAM-IN-USE-ERROR", getName(), xsink);
      if (!call) {
         return -1;
      }
      if (standard_fd >= 0 && qore_program_output(standard_fd, ptr, static_cast<size_t>(count), xsink)) {
         return *xsink ? -1 : count;
      }
      int fd = f.isOpen() ? f.getFD() : -1;
      if (fd < 0) {
         xsink->raiseException("FILE-WRITE-ERROR", "file is not open");
         return -1;
      }
      int err;
      ssize_t rc = qore_file_stream_write_now(fd, ptr, static_cast<size_t>(count), err);
      if (rc < 0) {
         xsink->raiseException("FILE-WRITE-ERROR", "write failed: %s", strerror(err));
         return -1;
      }
      return rc;
   }

   //! Writes with a timeout; a reading end that has closed is reported with OUTPUT-STREAM-ERROR on every platform
   /** A negative timeout writes with write(), whose errors are the stream's own (FILE-WRITE-ERROR).  Otherwise the
       wait is that of OutputStream::writeWithTimeout(), and a pipe whose reading end has closed gives
       OUTPUT-STREAM-ERROR whether the wait reports it (POLLERR, as on Linux) or only the write (EPIPE, as on macOS,
       where poll(2) and select(2) report such a pipe as writable); other write errors are FILE-WRITE-ERROR.
   */
   DLLLOCAL int64 writeWithTimeout(const void* ptr, int64 count, int64 timeout_ms, ExceptionSink* xsink) override {
      if (timeout_ms < 0) {
         return OutputStream::writeWithTimeout(ptr, count, timeout_ms, xsink);
      }
      QoreInUseMark standard;
      QoreInUseHelper call(standard_fd < 0 ? mark : standard, "STREAM-IN-USE-ERROR", getName(), xsink);
      if (!call) {
         return -1;
      }
      if (standard_fd >= 0 && qore_program_output(standard_fd, ptr, static_cast<size_t>(count), xsink)) {
         return *xsink ? -1 : count;
      }
      int fd = f.isOpen() ? f.getFD() : -1;
      if (fd < 0) {
         xsink->raiseException("FILE-WRITE-ERROR", "file is not open");
         return -1;
      }
      // the wait ends at once when the thread is cancelled or its Program is interrupted, as in
      // OutputStream::writeWithTimeout()
      struct pollfd pfd = {fd, POLLOUT, 0};
      int rv = qore_quiescent_cancellable_poll(&pfd, 1,
          timeout_ms > INT_MAX ? INT_MAX : static_cast<int>(timeout_ms), xsink,
         "stream write");
      if (rv == QORE_POLL_CANCELLED) {
         return -1;
      }
      if (rv < 0) {
         xsink->raiseException("OUTPUT-STREAM-ERROR", "poll() failed: %s", strerror(errno));
         return -1;
      }
      if (!rv) {
         return 0;
      }
      if (pfd.revents & POLLNVAL) {
         xsink->raiseException("OUTPUT-STREAM-ERROR", "poll() returned error condition");
         return -1;
      }
      if (pfd.revents & (POLLERR | POLLHUP)) {
         raiseReaderClosed(xsink);
         return -1;
      }
      int err;
      ssize_t rc = qore_file_stream_write_now(fd, ptr, static_cast<size_t>(count), err);
      if (rc < 0) {
         if (err == EPIPE) {
            raiseReaderClosed(xsink);
         } else {
            xsink->raiseException("FILE-WRITE-ERROR", "write failed: %s", strerror(err));
         }
         return -1;
      }
      return rc;
   }

protected:
   //! held by each call that uses the descriptor, so that it is not closed, and given to another file, during a write
   /** Not by a call of a standard stream, which has a mark of its own: the descriptor of such a stream is never closed,
       and the stream is one for the whole process, where writes from different threads are ordinary use
   */
   QoreInUseMark mark;

private:
   // Only the standard stream constructor sets this, even if an ordinary file is opened on descriptor 1 or 2.
   const int standard_fd = -1;
   QoreFile f;

   //! raises OUTPUT-STREAM-ERROR for a reading end that has closed
   DLLLOCAL void raiseReaderClosed(ExceptionSink* xsink) const {
      xsink->raiseException("OUTPUT-STREAM-ERROR", "the stream's reading end has closed: %s", strerror(EPIPE));
   }
};

#endif // _QORE_FILEOUTPUTSTREAM_H
