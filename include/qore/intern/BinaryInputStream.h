/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    BinaryInputStream.h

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

#ifndef _QORE_BINARYINPUTSTREAM_H
#define _QORE_BINARYINPUTSTREAM_H

#include <stdint.h>
#include "qore/InputStream.h"
#include "qore/intern/QoreInUseMark.h"

/**
 * @brief Private data for the Qore::BinaryInputStream class.
 */
class BinaryInputStream : public InputStream {
public:
    DLLLOCAL BinaryInputStream(const QoreValue& src) {
        assert(src);
        if (src.getType() == NT_STRING) {
            QoreStringNodeValueHelper str(src);
            this->src = str.getReferencedValue();
            ptr = str->c_str();
            len = str->size();
        } else {
            assert(src.getType() == NT_BINARY);
            const BinaryNode* bin = src.get<const BinaryNode>();
            this->src = bin->binRefSelf();
            ptr = bin->getPtr();
            len = bin->size();
        }
    }

    DLLLOCAL const char* getName() override {
        return "BinaryInputStream";
    }

    //! BinaryInputStream is memory-backed and read() never blocks; safe for I/O-thread-driven streaming
    DLLLOCAL bool isIoThreadSafe() const override { return true; }

    DLLLOCAL int64 read(void* ptr, int64 limit, ExceptionSink* xsink) override {
        assert(limit > 0);
        QoreInUseHelper call(mark, "STREAM-IN-USE-ERROR", getName(), xsink);
        if (!call) {
            return -1;
        }
        const size_t start = offset;
        if (start >= len) {
            return 0;
        }
        size_t count = QORE_MIN(len - start, static_cast<size_t>(limit));
        memcpy(ptr, static_cast<const uint8_t*>(this->ptr) + start, count);
        offset = start + count;
        return count;
    }

    DLLLOCAL int64 peek(ExceptionSink* xsink) override {
        QoreInUseHelper call(mark, "STREAM-IN-USE-ERROR", getName(), xsink);
        if (!call) {
            return -2;
        }
        const size_t start = offset;
        if (start >= len) { // No more data.
            return -1;
        }
        // the byte is returned as an unsigned value, so that 0xff is not taken for the end of the stream
        return static_cast<const unsigned char*>(ptr)[start];
    }

protected:
    //! held by each call that uses the position: other streams can read from this one, each in a thread of its own
    QoreInUseMark mark;

private:
    const void* ptr;
    size_t len;
    SimpleRefHolder<SimpleQoreNode> src;
    size_t offset = 0;                          //!< @invariant offset >= 0 && offset <= src->size()
};

#endif // _QORE_BINARYINPUTSTREAM_H
