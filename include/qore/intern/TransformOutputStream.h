/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    TransformOutputStream.h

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

#ifndef _QORE_TRANSFORMOUTPUTSTREAM_H
#define _QORE_TRANSFORMOUTPUTSTREAM_H

#include "qore/OutputStream.h"
#include "qore/intern/QoreInUseMark.h"
#include "qore/intern/SharedTransform.h"

#include <memory>

class TransformOutputStream : public OutputStream {
public:
    DLLLOCAL TransformOutputStream(OutputStream* os, Transform* t)
            : os(os), t(t), bufsize(t->outputBufferSize()), closed(false) {
    }

    DLLLOCAL const char* getName() override {
        return "TransformOutputStream";
    }

    DLLLOCAL bool isIoThreadSafe() const override {
        return os->isIoThreadSafe() && !os->supportsNonBlockingIo();
    }

    DLLLOCAL bool isClosed() override {
        return closed;
    }

    DLLLOCAL void close(ExceptionSink* xsink) override {
        // the write() method of a stream written in Qore can call this object again
        QoreInUseHelper call(mark, "STREAM-IN-USE-ERROR", getName(), xsink);
        if (!call) {
            return;
        }
        if (isClosed()) {
            raiseClosed(xsink);
            return;
        }
        closeIntern(xsink);
    }

    DLLLOCAL void write(const void* ptr, int64 len, ExceptionSink* xsink) override {
        assert(len >= 0);
        QoreInUseHelper call(mark, "STREAM-IN-USE-ERROR", getName(), xsink);
        if (!call) {
            return;
        }
        if (isClosed()) {
            raiseClosed(xsink);
            return;
        }
        if (!len) {
            return;
        }
        const char *src = static_cast<const char*>(ptr);
        // the transform's output buffer size can be large, so the buffer is not on the stack
        std::unique_ptr<char[]> buf(new char[bufsize]);
        while (true) {
            std::pair<int64, int64> r = t.apply(src, len, buf.get(), bufsize, xsink);
            if (*xsink) {
                return;
            }
            if (r.second && writeOutput(buf.get(), r.second, xsink)) {
                return;
            }
            src += r.first;
            len -= r.first;
            // once all input is consumed, a full output buffer means that the transform can hold more output for
            // the input written; it is drained with empty input, so that a decompressor that expands its input
            // does not hold data back until the next write
            if (!len && r.second < static_cast<int64>(bufsize)) {
                break;
            }
        }
    }

    //! Returns the stream that this one writes to
    DLLLOCAL OutputStream* getTarget() {
        return *os;
    }

protected:
    //! close() of an object that is marked as in use
    DLLLOCAL virtual void closeIntern(ExceptionSink* xsink) {
        // the transform's output buffer size can be large, so the buffer is not on the stack
        std::unique_ptr<char[]> buf(new char[bufsize]);
        while (true) {
            std::pair<int64, int64> r = t.apply(nullptr, 0, buf.get(), bufsize, xsink);
            if (*xsink) {
                break;
            }
            if (!r.second) {
                break;
            }
            if (writeOutput(buf.get(), r.second, xsink)) {
                break;
            }
        }
        closed = true;
    }

private:
    //! writes to the stream; returns 0 for OK, -1 if an exception was raised
    DLLLOCAL int writeOutput(const char* ptr, int64 len, ExceptionSink* xsink) {
        // the stream belongs to the caller, too, who can have closed it
        if (os->isClosed()) {
            xsink->raiseException("OUTPUT-STREAM-CLOSED-ERROR", "the %s object that this %s object writes to has been "
                "already closed", os->getName(), getName());
            return -1;
        }
        os->write(ptr, len, xsink);
        return *xsink ? -1 : 0;
    }

    SimpleRefHolder<OutputStream> os;
    StreamTransform t;
    QoreInUseMark mark;
    size_t bufsize;
    bool closed;
};

#endif // _QORE_TRANSFORMOUTPUTSTREAM_H
