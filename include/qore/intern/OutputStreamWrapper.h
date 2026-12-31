/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    OutputStreamWrapper.h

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

#ifndef _QORE_OUTPUTSTREAMWRAPPER_H
#define _QORE_OUTPUTSTREAMWRAPPER_H

#include "qore/OutputStream.h"
#include "qore/intern/RSet.h"

/**
 * @brief Implements the private data for all subclasses of Qore::OutputStream implemented in the Qore language.
 */
class OutputStreamWrapper : public OutputStream {

public:
    /**
     * @brief Constructor.
     * @param self the QoreObject this private data is associated with
     */
    OutputStreamWrapper(QoreObject* self) : self(self) {
        self->tRef();
    }

    DLLLOCAL virtual ~OutputStreamWrapper() {
        self->tDeref();
    }

    OutputStreamWrapper(const OutputStreamWrapper&) = delete;
    OutputStreamWrapper& operator=(const OutputStreamWrapper&) = delete;

    DLLLOCAL virtual void close(ExceptionSink* xsink) override {
        // a builtin class can close its stream in its destructor: see RObject::DestructorCodeHelper
        RObject::DestructorCodeHelper dch;
        self->evalMethod("close", 0, xsink);
    }

    DLLLOCAL virtual void write(const void* ptr, int64 count, ExceptionSink* xsink) override {
        assert(count >= 0);

        SimpleRefHolder<BinaryNode> buf(new BinaryNode);
        if (buf->preallocate(count, xsink)) {
            return;
        }
        memcpy(const_cast<void *>(buf->getPtr()), ptr, count);

        ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
        args->push(buf.release(), xsink);
        // a builtin class can write the rest of its data in its destructor: see RObject::DestructorCodeHelper
        RObject::DestructorCodeHelper dch;
        self->evalMethod("write", *args, xsink);
    }

    DLLLOCAL bool isClosed() override {
        return false;
    }

    DLLLOCAL virtual const char* getName() override {
        return "OutputStreamWrapper";
    }

private:
    //! The QoreObject this private data is associated with; a weak reference
    /** Code that keeps the private data can call it after the object was deleted: the object then still exists as an
        object that raises OBJECT-ALREADY-DELETED for each call.  The object owns the private data, so that a strong
        reference here would be a cycle.
    */
    QoreObject* self;
};

#endif // _QORE_OUTPUTSTREAMWRAPPER_H
