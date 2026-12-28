/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    TransformInputStream.h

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

#ifndef _QORE_TRANSFORMINPUTSTREAM_H
#define _QORE_TRANSFORMINPUTSTREAM_H

#include <cassert>
#include "qore/InputStream.h"
#include "qore/intern/CheckedStreamRead.h"
#include "qore/intern/QoreInUseMark.h"
#include "qore/intern/SharedTransform.h"

class TransformInputStream : public InputStream {
public:
    DLLLOCAL TransformInputStream(InputStream *is, Transform *t) :
        is(is),
        t(t),
        inBufSize(t->inputBufferSize()),
        outBufSize(t->outputBufferSize()),
        buf(new char[inBufSize]),
        outBuf(new char[outBufSize]) {
    }

    DLLLOCAL ~TransformInputStream() {
        delete [] buf;
        delete [] outBuf;
    }

    DLLLOCAL const char *getName() override {
        return "TransformInputStream";
    }

    //! Returns the stream that is read
    DLLLOCAL const InputStream* getInputStream() const {
        return *is;
    }

    DLLLOCAL bool isIoThreadSafe() const override {
        return is->isIoThreadSafe() && !is->supportsNonBlockingIo();
    }

    DLLLOCAL int64 read(void *ptr, int64 limit, ExceptionSink *xsink) override {
        // the read() method of a stream written in Qore can call this object again
        QoreInUseHelper call(mark, "STREAM-IN-USE-ERROR", getName(), xsink);
        return call ? readIntern(ptr, limit, xsink) : 0;
    }

    DLLLOCAL int64 peek(ExceptionSink* xsink) override {
        QoreInUseHelper call(mark, "STREAM-IN-USE-ERROR", getName(), xsink);
        return call ? peekIntern(xsink) : -2;
    }

protected:
    //! peek() of an object that is marked as in use
    DLLLOCAL virtual int64 peekIntern(ExceptionSink* xsink) {
        // the byte is returned as an unsigned value, so that 0xff is not taken for the end of the stream
        if (outBufCount > 0) {
            return static_cast<unsigned char>(outBuf[outBufOffset]);
        }
        int64 rc = readIntern(outBuf, outBufSize, xsink);
        if (*xsink) {
            return -2;
        }
        if (rc == 0) {
            eof = true;
            return -1;
        }
        outBufOffset = 0;
        outBufCount = rc;
        return static_cast<unsigned char>(outBuf[0]);
    }

private:
    DLLLOCAL int64 readIntern(void* ptr, int64 limit, ExceptionSink* xsink) {
        if (outBufCount > 0) {
            return readFromBuffer(ptr, limit);
        }
        // true if the transform needs more input to make progress
        bool need_input = false;
        while (true) {
            // a full output buffer means that the transform can hold more output for the input it has consumed;
            // it is drained with empty input before more input is read, as reading can block
            if (drain && !bufCount) {
                drain = false;
                std::pair<int64, int64> r = t.apply(buf, 0, outBuf, outBufSize, xsink);
                if (*xsink) {
                    return 0;
                }
                if (r.second) {
                    drain = r.second == static_cast<int64>(outBufSize);
                    outBufCount = r.second;
                    return readFromBuffer(ptr, limit);
                }
            }
            // more input is read only when the transform has consumed the input it was given or needs more input
            // to make progress, as reading can block while the transform still has output for the input it has
            if (!eof && (!bufCount || need_input) && inBufSize - bufCount > 0) {
                need_input = false;
                // the new size is calculated from the one that the room was calculated from
                const size_t count = bufCount;
                size_t r = q_checked_stream_read(**is, buf + count, inBufSize - count, xsink);
                if (*xsink) {
                    return 0;
                }
                if (!r) {
                    eof = true;
                } else {
                    bufCount = count + r;
                }
            }

            assert(eof || bufCount > 0);
            // issue #3111: do not read directly into output buffer, transformations have a fixed output size;
            // read into the object's output buffer and then read this into ptr
            std::pair<int64, int64> r = t.apply(bufCount ? buf : nullptr, bufCount, outBuf, outBufSize, xsink);
            //printd(5, "TransformInputStream::read() ptr: %p limit: %lld xsink: %d buf: %p bufCount: %lu r: {%lld, %lld}\n", ptr, limit, (bool)*xsink, bufCount ? buf : nullptr, bufCount, r.first, r.second);
            if (*xsink) {
                return 0;
            }
            if (r.first) {
                bufCount -= r.first;
                memmove(buf, buf + r.first, bufCount);
            }
            if (r.second) {
                drain = r.second == static_cast<int64>(outBufSize);
                outBufCount = r.second;
                return readFromBuffer(ptr, limit);
            }
            if (!r.first) {
                //did not produce anything and did not read anything: more input is needed
                if (!eof && inBufSize - bufCount > 0) {
                    need_input = true;
                    continue;
                }
                assert(eof);
                assert(!bufCount);
                return 0;
            }
        }
    }

    SimpleRefHolder<InputStream> is;
    StreamTransform t;
    QoreInUseMark mark;
    size_t inBufSize; //!< Input buffer size.
    size_t outBufSize; //!< Output buffer size.
    size_t outBufOffset = 0; //!< Output buffer offset byte position
    char* buf; //!< Buffer with source data from input stream.
    char* outBuf; //!< Output buffer used for peeking.
    size_t bufCount = 0; //!< Actual count of bytes in the buffer.
    size_t outBufCount = 0; //!< Actual count of bytes in the out buffer.
    bool eof = false;
    //! True if the last output of the transform filled the output buffer, so it can hold more output
    bool drain = false;

    DLLLOCAL int64 readFromBuffer(void *ptr, int64 limit) {
        assert(outBufCount);
        int64 toCopy = QORE_MIN(static_cast<int64>(outBufCount), limit);
        // peek() reads into the output buffer itself, so the bytes are then already in place
        if (ptr != outBuf + outBufOffset) {
            memcpy(ptr, outBuf + outBufOffset, toCopy);
        }
        // shift out buffer
        outBufCount -= toCopy;
        if (!outBufCount) {
            outBufOffset = 0;
        } else {
            outBufOffset += toCopy;
        }
        return toCopy;
    }
};

#endif // _QORE_TRANSFORMINPUTSTREAM_H
