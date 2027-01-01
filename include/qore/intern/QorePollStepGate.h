/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QorePollStepGate.h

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

#ifndef _QORE_INTERN_QOREPOLLSTEPGATE_H
#define _QORE_INTERN_QOREPOLLSTEPGATE_H

#include "qore/SocketPollOperationBase.h"

//! Keeps the steps and the aborts of a poll operation apart that has no claim on a socket of its own
/** An operation that runs other operations, or works on a stream, has this as a second base class; its steps and aborts
    are then made one at a time by qore_socket_poll_op_continue() and qore_socket_poll_op_abort(), as those of the
    operations that claim a socket: a step is refused while another thread makes one, and an abort that comes while a
    step runs is made by the thread of the step when the step ends.

    Once an abort has been made, the operation itself answers the steps that follow.

    The state is protected with the lock of the operation's output (QorePollOutputLocker).
*/
class QorePollStepGate {
public:
    //! A change of the operation that is not a step, such as a new command; no step or abort is made meanwhile
    class Change {
    public:
        //! Raises an exception if a step or an abort of the operation is made by another thread
        DLLLOCAL Change(QorePollStepGate& gate, SocketPollOperationBase& op, ExceptionSink* xsink);

        //! Makes an abort that came meanwhile, and raises SOCKET-POLL-OPERATION-ENDED then
        DLLLOCAL ~Change();

        Change(const Change&) = delete;
        Change& operator=(const Change&) = delete;

        //! Returns true if the operation can be changed
        DLLLOCAL explicit operator bool() const {
            return admitted;
        }

    private:
        QorePollStepGate& gate;
        SocketPollOperationBase& op;
        ExceptionSink* xsink;
        bool admitted;
    };

    //! Begins a step; returns 0, or raises an exception and returns a QORE_POLL_BEGIN_* value
    DLLLOCAL int beginStep(ExceptionSink* xsink);

    //! Returns -1 and raises SOCKET-POLL-OPERATION-ENDED if an abort waits for the step
    DLLLOCAL int checkEnded(ExceptionSink* xsink);

    //! Ends a step; returns QORE_POLL_STEP_ABORT if the caller has to make an abort, otherwise 0
    DLLLOCAL int endStep(bool error);

    //! Asks for an abort; returns a QORE_POLL_ABORT_* value
    DLLLOCAL int requestAbort();

    //! Ends an abort
    DLLLOCAL void finishAbort();

protected:
    DLLLOCAL QorePollStepGate() = default;
    DLLLOCAL ~QorePollStepGate() = default;

private:
    //! true while a step runs
    bool gate_step_active = false;
    //! true from the request for an abort until it has been made
    bool gate_abort_pending = false;
};

#endif // _QORE_INTERN_QOREPOLLSTEPGATE_H
