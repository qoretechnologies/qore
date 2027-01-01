/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    StringOutputStream.h

    Qore Programming Language

    Copyright (C) 2016 - 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation strings (the "Software"),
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

#ifndef _QORE_STRINGOUTPUTSTREAM_H
#define _QORE_STRINGOUTPUTSTREAM_H

#include <stdint.h>
#include <atomic>
#include "qore/OutputStream.h"
#include "qore/intern/QoreInUseMark.h"
#include "qore/intern/QoreSandboxMemory.h"

/**
 * @brief Private data for the Qore::StringOutputStream class.
 */
class StringOutputStream : public OutputStream {

public:
    DLLLOCAL StringOutputStream() : StringOutputStream(QCS_DEFAULT) {
    }

    DLLLOCAL StringOutputStream(const QoreEncoding* e) : enc(e), buf(new QoreStringNode(e)) {
    }

    DLLLOCAL const char* getName() override {
        return "StringOutputStream";
    }

    //! StringOutputStream is memory-backed and write() never blocks; safe for I/O-thread-driven streaming
    DLLLOCAL bool isIoThreadSafe() const override { return true; }

    DLLLOCAL bool isClosed() override {
        return closed;
    }

    DLLLOCAL void close(ExceptionSink* xsink) override {
        QoreInUseHelper call(mark, "STREAM-IN-USE-ERROR", getName(), xsink);
        if (!call) {
            return;
        }
        if (isClosed()) {
            raiseClosed(xsink);
            return;
        }
        closed = true;
        buf = 0;
    }

    DLLLOCAL void write(const void* ptr, int64 count, ExceptionSink* xsink) override {
        QoreInUseHelper call(mark, "STREAM-IN-USE-ERROR", getName(), xsink);
        if (!call) {
            return;
        }
        if (isClosed()) {
            raiseClosed(xsink);
            return;
        }
        assert(count >= 0);
        buf->concat((const char*)ptr, count);
    }

    DLLLOCAL const QoreEncoding* getEncoding() const {
        return enc;
    }

    DLLLOCAL bool hasData(ExceptionSink* xsink) {
        if (!check(xsink)) {
            return false;
        }
        QoreInUseHelper call(mark, "STREAM-IN-USE-ERROR", getName(), xsink);
        if (!call) {
            return false;
        }
        return !closed && !buf->empty();
    }

    DLLLOCAL QoreStringNode* getData(ExceptionSink* xsink) {
        if (!check(xsink)) {
            return nullptr;
        }
        QoreInUseHelper call(mark, "STREAM-IN-USE-ERROR", getName(), xsink);
        if (!call) {
            return nullptr;
        }
        // asked again with the mark: another call can have closed the stream since then
        if (isClosed()) {
            raiseClosed(xsink);
            return nullptr;
        }
        // the new buffer comes first: if there is no memory for it, the stream keeps its data and can be used
        QoreStringNode* ret = buf.swap(new QoreStringNode(enc));
        // an I/O thread that wrote to the stream has no call to charge (qore#10368)
        qore_sb_adopted(QoreValue(ret));
        return ret;
    }

    //! Charges the data to the current thread's sandbox call; see qore_sb_adopt_stream()
    DLLLOCAL void adoptData() {
        ExceptionSink xsink;
        QoreInUseHelper call(mark, "STREAM-IN-USE-ERROR", getName(), &xsink);
        if (!call) {
            // another call uses the buffer: the data is charged when it is taken
            xsink.clear();
            return;
        }
        if (buf) {
            qore_sb_adopted(QoreValue(*buf));
        }
    }

protected:
    //! held by each call that uses the buffer: other streams can write to this one, each in a thread of its own
    QoreInUseMark mark;

private:
    //! asked without the mark by streams that write to this one, also while getData() replaces the buffer
    std::atomic<bool> closed {false};
    const QoreEncoding* enc;
    SimpleRefHolder<QoreStringNode> buf;
};

#endif // _QORE_STRINGOUTPUTSTREAM_H
