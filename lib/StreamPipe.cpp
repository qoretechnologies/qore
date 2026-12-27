/* indent-tabs-mode: nil -*- */
/*
    StreamPipe.cpp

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
#include <qore/Qore.h>
#include <qore/QoreSandboxManager.h>
#include "qore/intern/StreamPipe.h"
#ifdef DEBUG
#include "qore/intern/ql_debug.h"
#endif

#include <chrono>

StreamPipe::StreamPipe(bool syncClose, int64 timeout, int64 bufferSize)
        : buffer(bufferSize > 0 ? bufferSize : 4096), broken(false), outputClosed(false), closeFinished(!syncClose),
            size(bufferSize), count(0), readPtr(0), timeout(timeout) {
}

void StreamPipe::reportError(const QoreHashNode* ex) {
    SimpleRefHolder<QoreStringNode> err;
    SimpleRefHolder<QoreStringNode> desc;
    QoreValue err_val = ex->getKeyValue("err");
    QoreValue desc_val = ex->getKeyValue("desc");
    if (err_val.getType() == NT_STRING && desc_val.getType() == NT_STRING) {
        err = QoreStringNodeValueHelper(err_val).getReferencedValue();
        desc = QoreStringNodeValueHelper(desc_val).getReferencedValue();
    }

    AutoLocker lock(mutex);
    error = true;
    error_err = err.release();
    error_desc = desc.release();
    readCondVar.broadcast();
    writeCondVar.broadcast();
}

void StreamPipe::rethrow(ExceptionSink *xsink) {
    assert(error);
    if (error_err) {
        xsink->raiseException(error_err->c_str(), error_desc->stringRefSelf());
    } else {
        xsink->raiseException("PIPE-ERROR", "an unexpected error occurred during the background operation");
    }
}

PipeInputStream::~PipeInputStream() {
    printd(1, "PipeInputStream::~PipeInputStream()\n");
    AutoLocker lock(pipe->mutex);
    pipe->broken = true;
    pipe->writeCondVar.broadcast();
}

void PipeInputStream::finishClose() {
    AutoLocker lock(pipe->mutex);
    pipe->closeFinished = true;
    pipe->writeCondVar.broadcast();
}

int64 PipeInputStream::read(void *ptr, int64 limit, ExceptionSink *xsink) {
    assert(limit > 0);
    printd(1, "PipeInputStream::read()\n");
    AutoLocker lock(pipe->mutex);

    printd(1, "read - lock acquired, limit: " QLLD "\n", limit);
    while (true) {
        // Check for cancellation or program interrupt
        if (qore_check_cancel(xsink, "pipe read")) {
            return 0;
        }

        if (pipe->error) {
            pipe->rethrow(xsink);
            return 0;
        }
        if (pipe->broken) {
            xsink->raiseException("BROKEN-PIPE-ERROR", "one of the streams of the pipe has been destroyed");
            return 0;
        }

        printd(1, "read - count: " QLLD "\n", pipe->count);
        if (pipe->count > 0) {
            break;
        }

        if (pipe->outputClosed) {
            //no more data,return EOF
            return 0;
        }

        printd(1, "read - buffer empty, before wait\n");
        // a single wait for the pipe's timeout (none if negative): a cancellation request or program
        // interrupt wakes it at once, and the check at the top of the loop then raises it
#ifdef DEBUG
        // test hook: the reader waits for data (dbg_stream_pipe_wait_readers(), qore#8159)
        qore_dbg_stream_pipe_reader_waits(true);
#endif
        int rc = pipe->readCondVar.waitWithInterrupt(pipe->mutex, pipe->timeout);
#ifdef DEBUG
        qore_dbg_stream_pipe_reader_waits(false);
#endif
        printd(1, "read - buffer empty, after wait, rc: %d\n", rc);
        if (rc == QORE_COND_RESULT_TIMEOUT) {
            xsink->raiseException("TIMEOUT-ERROR", "operation timed out");
            return 0;
        }
    }

    return copyOut(ptr, limit);
}

int64 PipeInputStream::copyOut(void *ptr, int64 limit) {
    assert(pipe->count > 0);
    assert(limit > 0);
    uint8_t *dst = static_cast<uint8_t *>(ptr);
    while (pipe->count > 0 && limit > 0) {
        printd(1, "read - size: " QLLD ", count: " QLLD ", readPtr: " QLLD ", limit: " QLLD "\n", pipe->size,
            pipe->count, pipe->readPtr, limit);
        int64 willRead = QORE_MIN(limit, QORE_MIN(pipe->count, pipe->size - pipe->readPtr));
        printd(1, "read - copying %d bytes\n", (int)willRead);
        memcpy(dst, pipe->buffer.data() + pipe->readPtr, willRead);
        dst += willRead;
        pipe->count -= willRead;
        pipe->readPtr = (pipe->readPtr + willRead) % pipe->size;
        limit -= willRead;
    }
    printd(1, "read - wake up writer - size: " QLLD ", count: " QLLD ", readPtr: " QLLD ", limit: " QLLD "\n",
        pipe->size, pipe->count, pipe->readPtr, limit);
    pipe->writeCondVar.broadcast();
    printd(1, "read - done, releasing lock, returning " QLLD "\n", (int64)(dst - static_cast<uint8_t *>(ptr)));
    return dst - static_cast<uint8_t *>(ptr);
}

int64 PipeInputStream::readNonBlock(void *ptr, int64 limit, ExceptionSink *xsink) {
    return readWithTimeout(ptr, limit, 0, xsink);
}

int64 PipeInputStream::readWithTimeout(void *ptr, int64 limit, int64 timeout_ms, ExceptionSink *xsink) {
    // a negative timeout waits as read() does: forever, or for the pipe's own timeout
    if (timeout_ms < 0) {
        return read(ptr, limit, xsink);
    }
    assert(limit > 0);
    AutoLocker lock(pipe->mutex);

    // 0 does not wait; a positive timeout waits until this point at most, whatever the pipe's own timeout is (capped
    // at about 31 years, so that the clock's nanoseconds cannot overflow)
    std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
        + std::chrono::milliseconds(QORE_MIN(timeout_ms, (int64)1000000000000ll));
    while (true) {
        // Check for cancellation or program interrupt
        if (qore_check_cancel(xsink, "pipe read")) {
            return -1;
        }

        if (pipe->error) {
            pipe->rethrow(xsink);
            return -1;
        }
        if (pipe->broken) {
            xsink->raiseException("BROKEN-PIPE-ERROR", "one of the streams of the pipe has been destroyed");
            return -1;
        }

        if (pipe->count > 0) {
            return copyOut(ptr, limit);
        }

        // the end of the stream, or no data in time: no data (InputStream::readWithTimeout())
        if (pipe->outputClosed || !timeout_ms) {
            return 0;
        }
        // rounded up: a wait of less than a millisecond is still a wait, so that the read does not end before its
        // timeout
        std::chrono::steady_clock::duration left = deadline - std::chrono::steady_clock::now();
        if (left <= std::chrono::steady_clock::duration::zero()) {
            return 0;
        }
        int64 remaining = std::chrono::ceil<std::chrono::milliseconds>(left).count();

        // a cancellation request or program interrupt wakes the wait at once, and the check at the top of the loop
        // then raises it; a wake-up without data, and the end of the wait, are checked there too
#ifdef DEBUG
        // test hook: the reader waits for data (dbg_stream_pipe_wait_readers(), qore#8159)
        qore_dbg_stream_pipe_reader_waits(true);
#endif
        pipe->readCondVar.waitWithInterrupt(pipe->mutex, remaining);
#ifdef DEBUG
        qore_dbg_stream_pipe_reader_waits(false);
#endif
    }
}

int64 PipeInputStream::peek(ExceptionSink *xsink) {
    printd(1, "PipeInputStream::peek()\n");
    AutoLocker lock(pipe->mutex);

    printd(1, "peek - lock acquired\n");
    while (true) {
        // Check for cancellation or program interrupt
        if (qore_check_cancel(xsink, "pipe peek")) {
            return -2;
        }

        if (pipe->error) {
            pipe->rethrow(xsink);
            return -2;
        }
        if (pipe->broken) {
            xsink->raiseException("BROKEN-PIPE-ERROR", "one of the streams of the pipe has been destroyed");
            return -2;
        }

        printd(1, "peek - count: " QLLD "\n", pipe->count);
        if (pipe->count > 0) {
            break;
        }

        if (pipe->outputClosed) {
            return -1; // No more data.
        }

        printd(1, "peek - buffer empty, before wait\n");
        // a single wait for the pipe's timeout (none if negative): a cancellation request or program
        // interrupt wakes it at once, and the check at the top of the loop then raises it
        int rc = pipe->readCondVar.waitWithInterrupt(pipe->mutex, pipe->timeout);
        printd(1, "peek - buffer empty, after wait, rc: %d\n", rc);
        if (rc == QORE_COND_RESULT_TIMEOUT) {
            xsink->raiseException("TIMEOUT-ERROR", "operation timed out");
            return -2;
        }
    }

    return *(pipe->buffer.data() + pipe->readPtr);
}

PipeOutputStream::~PipeOutputStream() {
    printd(1, "PipeOutputStream::~PipeOutputStream()\n");
    AutoLocker lock(pipe->mutex);
    if (!pipe->outputClosed) {
        pipe->broken = true;
        pipe->readCondVar.broadcast();
    }
}

void PipeOutputStream::close(ExceptionSink* xsink) {
    printd(1, "PipeOutputStream::close()\n");
    AutoLocker lock(pipe->mutex);

    if (pipe->outputClosed) {
        xsink->raiseException("OUTPUT-STREAM-CLOSED-ERROR", "this PipeOutputStream object has been already closed");
        return;
    }
    pipe->outputClosed = true;
    pipe->readCondVar.broadcast();
    pipe->writeCondVar.broadcast();

    while (!pipe->closeFinished) {
        // Check for cancellation or program interrupt
        if (qore_check_cancel(xsink, "pipe close")) {
            return;
        }

        if (pipe->error) {
            pipe->rethrow(xsink);
            return;
        }

        // a single wait for the pipe's timeout (none if negative): a cancellation request or program
        // interrupt wakes it at once, and the check at the top of the loop then raises it
        int rc = pipe->writeCondVar.waitWithInterrupt(pipe->mutex, pipe->timeout);
        if (rc == QORE_COND_RESULT_TIMEOUT) {
            xsink->raiseException("TIMEOUT-ERROR", "operation timed out");
            return;
        }
    }
}

void PipeOutputStream::write(const void *ptr, int64 toWrite, ExceptionSink *xsink) {
    assert(toWrite >= 0);
    printd(1, "PipeOutputStream::write()\n");
    AutoLocker lock(pipe->mutex);

    printd(1, "write - lock acquired, toWrite: " QLLD "\n", toWrite);
    const uint8_t *src = static_cast<const uint8_t *>(ptr);
    while (toWrite > 0) {
        // Check for cancellation or program interrupt
        if (qore_check_cancel(xsink, "pipe write")) {
            return;
        }

        if (pipe->error) {
            pipe->rethrow(xsink);
            return;
        }
        if (pipe->outputClosed) {
            xsink->raiseException("OUTPUT-STREAM-CLOSED-ERROR", "this PipeOutputStream object has been already "
                "closed");
            return;
        }
        if (pipe->broken) {
            xsink->raiseException("BROKEN-PIPE-ERROR", "one of the streams of the pipe has been destroyed");
            return;
        }
        printd(1, "write - size: " QLLD ", count: " QLLD ", readPtr: " QLLD ", toWrite: " QLLD "\n", pipe->size,
            pipe->count, pipe->readPtr, toWrite);
        int64 canWrite = pipe->size - pipe->count;
        if (canWrite > 0) {
            int64 writePtr = (pipe->readPtr + pipe->count) % pipe->size;
            int64 willWrite = QORE_MIN(toWrite, QORE_MIN(canWrite, pipe->size - writePtr));
            printd(1, "write - copying %d bytes\n", (int)willWrite);
            memcpy(pipe->buffer.data() + writePtr, src, willWrite);
            src += willWrite;
            pipe->count += willWrite;
            toWrite -= willWrite;
            printd(1, "write - wake up reader - size: " QLLD ", count: " QLLD ", readPtr: " QLLD ", toWrite: " QLLD
                "\n", pipe->size, pipe->count, pipe->readPtr, toWrite);
            pipe->readCondVar.broadcast();
        } else {
            printd(1, "write - buffer full, before wait\n");
            // a single wait for the pipe's timeout (none if negative): a cancellation request or program
            // interrupt wakes it at once, and the check at the top of the loop then raises it
            int rc = pipe->writeCondVar.waitWithInterrupt(pipe->mutex, pipe->timeout);
            printd(1, "write - buffer full, after wait, rc: %d\n", rc);
            if (rc == QORE_COND_RESULT_TIMEOUT) {
                xsink->raiseException("TIMEOUT-ERROR", "operation timed out");
                return;
            }
        }
    }
    printd(1, "write - done, releasing lock\n");
}
