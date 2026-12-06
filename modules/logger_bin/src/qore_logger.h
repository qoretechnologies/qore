/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_logger.h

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

#ifndef _QORE_MODULE_LOGGER_QORE_LOGGER_H

#define _QORE_MODULE_LOGGER_QORE_LOGGER_H

#include "qore/Qore.h"

#ifndef HOSTNAMEBUFSIZE
#define HOSTNAMEBUFSIZE 512
#endif

//! Marks the values that a setter of a logger class stores in a member of \a self (or keeps) before the setter takes
//! its own lock, as qore_registered_object_mark_store() requires (qore#7882)
/** The member write that the setter makes with its lock held then finds only objects that are marked and read
    already: no walk waits for a lock, runs a destructor or calls Qore code with the lock of the logger class held,
    which that code can need (a destructor that logs, for one).  The setter calls mark() before it takes its lock and
    registeredMeanwhile() with the lock held: if a registration accepted \a self in between, it releases the lock and
    calls mark() again.  Each value is marked on its own, so that for code that a sandbox governs, which the call checks
    instead, an object value whose contents are still to be read is read first.
*/
class QoreLoggerStoreMark {
public:
    DLLLOCAL QoreLoggerStoreMark(const QoreObject* self) : self(self) {
    }

    //! marks \a v; returns -1 with an exception raised if it cannot be marked (the setter does not store it)
    DLLLOCAL int mark(const QoreValue v, ExceptionSink* xsink) {
        if (!started) {
            was_registered = qore_object_is_registered(self);
            started = true;
        }
        return qore_registered_object_mark_store(self, v, xsink);
    }

    //! marks the elements of \a l (the objects that a list member of \a self holds now, which the setter stores
    //! again); returns -1 with an exception raised if they cannot be marked
    DLLLOCAL int markElements(const QoreListNode* l, ExceptionSink* xsink) {
        if (!started) {
            was_registered = qore_object_is_registered(self);
            started = true;
        }
        if (l) {
            ConstListIterator i(l);
            while (i.next()) {
                if (qore_registered_object_mark_store(self, i.getValue(), xsink)) {
                    return -1;
                }
            }
        }
        return 0;
    }

    //! returns true if a registration accepted \a self since the first mark: the setter releases its lock and starts
    //! again; called with the lock held
    DLLLOCAL bool registeredMeanwhile() {
        bool rv = !was_registered && qore_object_is_registered(self);
        started = false;
        return rv;
    }

private:
    const QoreObject* self;
    bool was_registered = false;
    bool started = false;
};

#endif
