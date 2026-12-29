/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    InputStreamWrapper.h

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

#ifndef _QORE_INPUTSTREAMWRAPPER_H
#define _QORE_INPUTSTREAMWRAPPER_H

#include "qore/InputStream.h"

/**
 * @brief Implements the private data for all subclasses of Qore::InputStream implemented in the Qore language.
 */
class InputStreamWrapper : public InputStream {

public:
    /**
     * @brief Constructor.
     * @param self the QoreObject this private data is associated with
    */
    InputStreamWrapper(QoreObject* self) : self(self) {
        self->tRef();
    }

    DLLLOCAL virtual ~InputStreamWrapper() {
        self->tDeref();
    }

    InputStreamWrapper(const InputStreamWrapper&) = delete;
    InputStreamWrapper& operator=(const InputStreamWrapper&) = delete;

    DLLLOCAL virtual int64 read(void* ptr, int64 limit, ExceptionSink* xsink) override {
        assert(limit > 0);
        ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
        args->push(limit, xsink);
        ValueHolder bufHolder(self->evalMethod("read", *args, xsink), xsink);
        if (!bufHolder) {
            return 0;
        }
        BinaryNode *buf = bufHolder->get<BinaryNode>();
        size_t count = buf->size();
        if (count == 0) {
            xsink->raiseException("INPUT-STREAM-ERROR",
                "%s::read() returned an empty binary; NOTHING should be used to indicate the end of the stream",
                self->getClassName());
            return 0;
        }
        if (count > static_cast<size_t>(limit)) {
            xsink->raiseException("INPUT-STREAM-ERROR",
                "%s::read() returned %lu bytes which is more than the specified limit of %lu",
                self->getClassName(), count, static_cast<size_t>(limit));
            return 0;
        }
        memcpy(ptr, buf->getPtr(), count);
        return count;
    }

    DLLLOCAL virtual int64 peek(ExceptionSink *xsink) override {
        ValueHolder resHolder(self->evalMethod("peek", nullptr, xsink), xsink);
        if (*xsink) {
            return -2;
        }
        // the method can return any number, and -2 is only returned together with an exception
        int64 rc = resHolder->getAsBigInt();
        if (rc < -1 || rc > 255) {
            xsink->raiseException("INPUT-STREAM-ERROR", "%s::peek() returned " QLLD "; expecting a value from 0 to "
                "255, or -1 at the end of the stream", getName(), rc);
            return -2;
        }
        return rc;
    }

    /**
        * @brief Returns the name of the class.
        * @return the name of the class
        */
    DLLLOCAL virtual const char* getName() override {
        return "InputStreamWrapper";
    }

private:
    //! The QoreObject this private data is associated with; a weak reference
    /** Code that keeps the private data can call it after the object was deleted: the object then still exists as an
        object that raises OBJECT-ALREADY-DELETED for each call.  The object owns the private data, so that a strong
        reference here would be a cycle.
    */
    QoreObject* self;
};

#endif // _QORE_INPUTSTREAMWRAPPER_H
