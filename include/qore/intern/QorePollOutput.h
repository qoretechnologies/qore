/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QorePollOutput.h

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

#ifndef _QORE_INTERN_QOREPOLLOUTPUT_H
#define _QORE_INTERN_QOREPOLLOUTPUT_H

#include "qore/QoreThreadLock.h"
#include "qore/ReferenceHolder.h"

//! Protects what a poll operation gives to other threads: its output, and values that are larger than a machine word
/** getOutput(), goalReached() and getState() can be called in any thread while another one makes a step or an abort.
    The step keeps what it works on for itself; a value for the getters is exchanged with this lock held.

    The lock belongs to the address of the operation, as the layout of the exported operation classes cannot change;
    operations can share a lock.  Therefore nothing else is done while it is held: no other lock is taken, no value is
    released, and no other code runs; at most memory is allocated for a copy of a text.  It can be taken with the lock
    of a socket or of an operation held.  fork() waits for the holders (QFLR_POLL_OUTPUT in QoreForkHandlers.h).
*/
class QorePollOutputLocker {
public:
    //! @param op the operation
    DLLLOCAL explicit QorePollOutputLocker(const void* op) : al(getLock(op)) {
    }

    QorePollOutputLocker(const QorePollOutputLocker&) = delete;
    QorePollOutputLocker& operator=(const QorePollOutputLocker&) = delete;

private:
    AutoLocker al;

    DLLLOCAL static QoreThreadLock& getLock(const void* op);
};

//! Sets the value that a poll operation has for the getters, and releases the old one without the lock
/** @param op the operation
    @param holder what holds the value
    @param value the new value, whose reference is taken over, or nullptr
*/
template <typename T>
DLLLOCAL void qore_poll_output_set(const void* op, SimpleRefHolder<T>& holder, T* value) {
    SimpleRefHolder<T> old;
    QorePollOutputLocker ol(op);
    old = holder.swap(value);
}

//! Sets the value that a poll operation has for the getters, and releases the old one without the lock
/** @param op the operation
    @param holder what holds the value
    @param value the new value, whose reference is taken over, or nullptr
    @param xsink for exceptions when the old value is released
*/
template <typename T>
DLLLOCAL void qore_poll_output_set(const void* op, ReferenceHolder<T>& holder, T* value, ExceptionSink* xsink) {
    ReferenceHolder<T> old(xsink);
    QorePollOutputLocker ol(op);
    old = holder.swap(value);
}

//! Takes the value from a poll operation; the caller owns the reference
template <typename T>
DLLLOCAL T* qore_poll_output_take(const void* op, ReferenceHolder<T>& holder) {
    QorePollOutputLocker ol(op);
    return holder.release();
}

#endif // _QORE_INTERN_QOREPOLLOUTPUT_H
