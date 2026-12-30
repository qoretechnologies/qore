/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    StringInputStream.h

    Qore Programming Language

    Copyright (C) 2016 - 2024 Qore Technologies, s.r.o.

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

#ifndef _QORE_STRINGINPUTSTREAM_H
#define _QORE_STRINGINPUTSTREAM_H

#include <stdint.h>
#include "qore/InputStream.h"
#include "qore/intern/QoreInUseMark.h"

/**
 * @brief Private data for the Qore::StringInputStream class.
 */
class StringInputStream : public InputStream {
public:
    DLLLOCAL StringInputStream(const QoreStringNode *str) : src(str->stringRefSelf()) {
    }

    DLLLOCAL const char *getName() override {
        return "StringInputStream";
    }

    //! StringInputStream is memory-backed and read() never blocks; safe for I/O-thread-driven streaming
    DLLLOCAL bool isIoThreadSafe() const override { return true; }

    DLLLOCAL int64 read(void *ptr, int64 limit, ExceptionSink *xsink) override {
        assert(limit > 0);
        QoreInUseHelper call(mark, "STREAM-IN-USE-ERROR", getName(), xsink);
        if (!call) {
            return -1;
        }
        const size_t start = offset;
        if (start >= src->size()) {
            return 0;
        }
        size_t count = QORE_MIN(src->size() - start, static_cast<size_t>(limit));
        memcpy(ptr, src->getBuffer() + start, count);
        offset = start + count;
        return count;
    }

    DLLLOCAL int64 peek(ExceptionSink* xsink) override {
        QoreInUseHelper call(mark, "STREAM-IN-USE-ERROR", getName(), xsink);
        if (!call) {
            return -2;
        }
        const size_t start = offset;
        if (start >= src->size()) { // No more data.
            return -1;
        }
        // the byte is returned as an unsigned value, so that 0xff is not taken for the end of the stream
        return static_cast<unsigned char>(src->getBuffer()[start]);
    }

    DLLLOCAL const QoreEncoding* getEncoding() const {
        return src->getEncoding();
    }

protected:
    //! held by each call that uses the position: other streams can read from this one, each in a thread of its own
    QoreInUseMark mark;

private:
    SimpleRefHolder<QoreStringNode> src;
    size_t offset = 0;                          //!< @invariant offset >= 0 && offset <= src->size()
};

#endif // _QORE_STRINGINPUTSTREAM_H
