/*
    QoreProgramHelper.cpp

    QoreProgramHelper QoreObject Definition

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

#include <qore/Qore.h>
#include "qore/intern/qore_program_private.h"
#include "qore/intern/qore_aot_deps.h"
#include "qore/intern/QoreProgramObjectLockOps.h"

//! Creates a Program with the given options, or raises OPTION-ERROR if they have %modern and a compatibility option
//! that it does not allow (issue #5682)
/** The caller checks the exception before it parses or runs any code in the Program; the Program created then has
    none of the conflicting options
*/
static QoreProgram* qore_new_checked_program(const QoreParseOptions& parse_options, ExceptionSink& xsink) {
    std::string error;
    if (!qore_check_modern_parse_options(parse_options, error)) {
        static const char prefix[] = "PARSE-OPTION-ERROR: ";
        const char* desc = error.c_str();
        if (!error.compare(0, sizeof(prefix) - 1, prefix)) {
            desc += sizeof(prefix) - 1;
        }
        xsink.raiseException("OPTION-ERROR", "QoreProgramHelper: %s", desc);
        return new QoreProgram(parse_options & ~qore_program_private_base::modernIncompatibleOptions());
    }
    return new QoreProgram(parse_options);
}

//! creates the QoreProgram object: DEPRECATED: use QoreProgramHelper(int64, ExceptionSink&) instead
QoreProgramHelper::QoreProgramHelper(ExceptionSink& xs) : pgm(new QoreProgram), xsink(xs) {
}

//! creates the QoreProgram object and sets the parse options
QoreProgramHelper::QoreProgramHelper(const QoreParseOptions& parse_options, ExceptionSink& xs)
        : pgm(qore_new_checked_program(parse_options, xs)), xsink(xs) {
}

//! waits until all background threads in the Qore library have terminated and until the QoreProgram object is done executing and then dereferences the object
/** The reference is released with QoreProgram::waitForTerminationAndDeref(), which clears the Program; the
    QoreProgram object is deleted once nothing else depends on it (see QoreProgram::deref())
 */
QoreProgramHelper::~QoreProgramHelper() {
    // a thread that cannot register any more, as exit() has begun, leaves the Program as it is, and does not touch the
    // library's state, which libc exit() can destroy (qore#8294)
    if (q_thread_refused_at_exit()) {
        return;
    }
    // a pending thread cancellation or program interrupt on the main thread must not abort process-end teardown
    // (exit hooks, thread drain, and main Program cleanup); the request stays pending, sandbox limits remain
    // active, and child Program deletion (which does not use QoreProgramHelper) stays interruptible.  For a foreign
    // thread not yet registered before QoreForeignThreadHelper runs below, thread_data is null so this helper is a
    // no-op, which is harmless because a freshly registered foreign thread has no pending cancellation request
    // (qore#10197)
    QoreProcessEndCancelDeferralHelper cdh;

    // the exit hooks can stop threads that would otherwise run forever
    qore_run_exit_hooks(nullptr);

    // waits for all background threads to execute; process-end teardown cannot be interrupted, as in qore_cleanup()
    qore_counter_ops(thread_counter).waitForZero();

    // issue #4228: ensure we are running in a qore thread
    QoreForeignThreadHelper qfth;
    if (!qfth && !is_valid_qore_thread()) {
        // the registration was refused, as exit() has begun (qore#8294): the Program cannot be entered, and is left
        // as it is, as the process is ending
        return;
    }

    // the end of the process waits for the foreign threads that run in the Program at most as long as exit() waits
    // for the threads that are ending, and then leaves the Program as it is to them: a call of a thread of another
    // runtime that never returns made it wait forever (qore#6904)
    if (pgm) {
        qore_program_private::get(*pgm)->setProcessEndForeignWait(qore_process_end_foreign_wait_ms());
    }

    // waits for the current Program to terminate
    pgm->waitForTerminationAndDeref(&xsink);
}

//! returns the QoreProgram object being managed
QoreProgram* QoreProgramHelper::operator->() {
    return pgm;
}

//! returns the QoreProgram object being managed
QoreProgram* QoreProgramHelper::operator*() {
    return pgm;
}
