/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QorePollStepRelease.h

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

#ifndef _QORE_INTERN_QOREPOLLSTEPRELEASE_H
#define _QORE_INTERN_QOREPOLLSTEPRELEASE_H

#include "qore/ExceptionSink.h"

#include <new>
#include <vector>

//! What becomes of an exception that is raised by the release of a reference that a step gives up
/** In a step of the controller, the ExceptionSink of the release decides this.  In a step for a waiting thread, the
    release comes later, when that ExceptionSink does not exist any more.
*/
enum class QorePollStepReleaseErrors {
    //! it is an exception of the step: the waiting thread raises it
    Raise,
    //! it is reported as an unhandled exception, and the step succeeds: the release has an ExceptionSink of its own
    Report,
    //! it is discarded
    Drop,
};

//! The references that a step gives up which the I/O thread makes for a thread that waits for it
/** The release of the last reference to an object runs its destructor, which can be code of the program.  It must not
    run on the I/O thread, which serves all connections, so the thread that called continuePoll() releases these
    references when it has the result of the step.

    @see qore_poll_step_release()
*/
class QorePollStepReleases {
public:
    DLLLOCAL QorePollStepReleases() = default;
    DLLLOCAL QorePollStepReleases(const QorePollStepReleases&) = delete;
    DLLLOCAL QorePollStepReleases& operator=(const QorePollStepReleases&) = delete;

    //! Releases what nobody has taken; the exceptions of destructors are reported as unhandled
    DLLLOCAL ~QorePollStepReleases() {
        if (!refs.empty()) {
            ExceptionSink xsink;
            release(&xsink);
        }
    }

    //! Takes a reference over; returns false, with the reference unchanged, if there is no memory for it
    template <class T>
    DLLLOCAL bool add(T* obj, QorePollStepReleaseErrors errors) noexcept {
        try {
            refs.push_back({obj, [](void* p, ExceptionSink* xsink) { static_cast<T*>(p)->deref(xsink); },
                errors});
        } catch (const std::bad_alloc&) {
            return false;
        }
        return true;
    }

    //! Releases the references on the current thread, in the order in which the step gave them up
    DLLLOCAL void release(ExceptionSink* xsink) {
        std::vector<Ref> taken;
        taken.swap(refs);
        for (const Ref& r : taken) {
            if (r.errors == QorePollStepReleaseErrors::Raise) {
                r.release(r.obj, xsink);
                continue;
            }
            // reports what it still has when it is destroyed
            ExceptionSink own_xsink;
            r.release(r.obj, &own_xsink);
            if (r.errors == QorePollStepReleaseErrors::Drop) {
                own_xsink.clear();
            }
        }
    }

private:
    struct Ref {
        void* obj;
        void (*release)(void* obj, ExceptionSink* xsink);
        QorePollStepReleaseErrors errors;
    };

    std::vector<Ref> refs;
};

//! The references of the step that the current thread makes for a waiting thread; nullptr in every other case
DLLLOCAL extern thread_local constinit QorePollStepReleases* qore_poll_step_releases;

//! Has the references that a step gives up in the current scope collected
class QorePollStepReleaseScope {
public:
    DLLLOCAL explicit QorePollStepReleaseScope(QorePollStepReleases& releases) : old(qore_poll_step_releases) {
        qore_poll_step_releases = &releases;
    }

    DLLLOCAL ~QorePollStepReleaseScope() {
        qore_poll_step_releases = old;
    }

    DLLLOCAL QorePollStepReleaseScope(const QorePollStepReleaseScope&) = delete;
    DLLLOCAL QorePollStepReleaseScope& operator=(const QorePollStepReleaseScope&) = delete;

private:
    QorePollStepReleases* old;
};

//! Releases a reference that a step of a poll operation gives up
/** In a step that the I/O thread makes for a waiting thread, the reference is kept for that thread; otherwise it is
    released at once.  To be used for every reference whose release can run a destructor of the program.

    @param obj the object whose reference is released
    @param xsink for the exceptions of a release at once
    @param errors what the caller does with the exceptions in \a xsink; the same is done with those of a later release
*/
template <class T>
DLLLOCAL void qore_poll_step_release(T* obj, ExceptionSink* xsink,
        QorePollStepReleaseErrors errors = QorePollStepReleaseErrors::Raise) {
    if (!qore_poll_step_releases || !qore_poll_step_releases->add(obj, errors)) {
        obj->deref(xsink);
    }
}

#endif
