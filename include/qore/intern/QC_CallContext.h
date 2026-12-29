/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_CallContext.h

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_CLASS_CALLCONTEXT_H

#define _QORE_CLASS_CALLCONTEXT_H

#include <qore/AbstractPrivateData.h>
#include <qore/QoreSandboxManager.h>
#include "qore/intern/QoreLibIntern.h"
#include "qore/intern/qore_thread_intern.h"

#include <optional>

DLLEXPORT extern qore_classid_t CID_CALLCONTEXT;
DLLLOCAL extern QoreClass* QC_CALLCONTEXT;
DLLLOCAL QoreClass* initCallContextClass(QoreNamespace& ns);

#ifdef DEBUG
//! Makes the given application of a call context that follows in the current thread fail with std::bad_alloc before
//! it checks anything (QoreCallContextScope); 0 disarms it.  For the tests of the exception safety of the scope
//! (qore#8158)
DLLLOCAL void qore_dbg_fail_call_context_apply(int64 n);
#endif

//! The context of a call, captured so that work that a worker thread runs for the call runs in it (qore#6245)
/** It captures what a thread pool task captures (see ThreadTask): the sandbox that governs the thread, the run-time
    parse options with the application that the code runs for and its restrictions, and the caller Program, and also
    the Program that the capturing code runs in.  It is immutable and reference-counted.

    It is the private data of the CallContext class of the language (get_call_context(), with_call_context()) and
    the capture of the public QoreCallContext class (qore#8158): both capture and apply a context only through this
    class and QoreCallContextScope, so that they cannot differ.
*/
class qore_call_context_private : public AbstractPrivateData {
public:
    //! captures the context of the current call
    DLLLOCAL qore_call_context_private();

    //! returns true if the captured context has restrictions or a sandbox
    DLLLOCAL bool restricted() const {
        return has_restrictions || sandbox.isSandboxed();
    }

    //! returns true if the options restrict a functional domain of the code that runs with them
    /** Positive options grant access and are no restrictions: a context without them only removes grants
    */
    DLLLOCAL static bool hasRestrictions(const QoreThreadRuntimeParseOptions& o);

    //! returns the ID of the application Program that the captured code ran for, or 0 if none
    DLLLOCAL qore_program_id_t getApplicationId() const {
        return runtime_po.override.app_pgm_id;
    }

    //! returns the remaining time in microseconds of the tightest captured wall or CPU time limit, or -1 if none
    DLLLOCAL int64 timeLimitRemainingUs() const {
        return sandbox.timeLimitRemainingUs();
    }

    //! runs the code with its arguments in the captured context on the current thread and returns its value
    /** The context is applied with QoreCallContextScope in \a mode, then the code is checked as code that a
        MODULE_OWNED builtin runs for its caller in another thread, and runs; the previous context is restored when the
        code returns or raises an exception

        @param code the code to run
        @param args its arguments
        @param mode see QoreCallContextScope::Mode
        @param name the name of the API for the messages of the code checks
        @param xsink for the exceptions
    */
    DLLLOCAL QoreValue run(const ResolvedCallReferenceNode* code, const QoreListNode* args, int mode,
            const char* name, ExceptionSink* xsink) const;

protected:
    DLLLOCAL virtual ~qore_call_context_private();

private:
    //! the sandbox that governed the capturing thread
    const QoreSandboxCapture sandbox;
    //! the run-time parse options of the capturing code, with the application that it ran for
    const QoreThreadRuntimeParseOptions runtime_po;
    //! the caller Program of the capturing code
    const QoreCallerProgramCapture caller;
    //! the Program that the capturing code ran in, with a dependency reference; compared by identity only
    QoreProgram* pgm;
    //! the ID of \a pgm, or 0 if none; to find it in the registry of Programs (QoreCallContextScope::EnterProgram)
    const qore_program_id_t pgm_id;
    //! true if the capturing code had restrictions (see hasRestrictions())
    const bool has_restrictions;

    //! returns true if this context's restrictions include all of \a cur's, and it grants nothing that \a cur does
    //! not grant; \a allow_started_by_app permits a non-zero application on a thread without one that was started
    //! by that same application (qore#9827)
    DLLLOCAL bool coversRestrictionsOf(const QoreThreadRuntimeParseOptions& cur,
            bool allow_started_by_app = false) const;

    friend class QoreCallContextScope;
};

//! Applies a captured call context to the current thread while the object exists (qore#6245, qore#8158)
/** The one implementation of the checks and of the installation of a context: with_call_context() and
    qore_call_context_private::run() use it in SameProgram mode, QoreCallContextHelper and QoreCallContext::run() of
    the C++ API in EnterProgram mode.  See design/call-context.md.

    It holds a reference to the context, and restores everything that it installed in the reverse order when it is
    destroyed, which must be on the thread that created it, in the reverse order of creation of nested scopes: both
    are checked, also in release builds, and a violation (by the code of a binary module that uses
    QoreCallContextHelper) ends the process with a message, as restoring then would corrupt the state of a thread.
*/
class QoreCallContextScope {
public:
    //! how the Program that the context was captured in is treated
    enum Mode : int {
        //! the current Program must be the one that the context was captured in, else CALL-CONTEXT-ERROR
        //! (with_call_context(): a CallContext object is not a capability of another Program)
        SameProgram = 0,
        //! the Program that the context was captured in is entered for the time that the context is applied, if the
        //! thread does not run in it; CALL-CONTEXT-ERROR if it no longer exists (the C++ API: a binary module has no
        //! Program of its own, so its worker thread never runs in the Program of the call)
        EnterProgram = 1,
    };

    //! checks the context and applies it; on failure, active() returns false and the exception is in \a xsink
    /** @param ctx the context; the scope takes a reference to it
        @param mode see Mode
        @param xsink for the exceptions, and for the release of the Program references that the scope holds; must
        remain valid until the scope is destroyed
    */
    DLLLOCAL QoreCallContextScope(const qore_call_context_private& ctx, Mode mode, ExceptionSink* xsink);

    //! restores the context in effect before
    DLLLOCAL ~QoreCallContextScope();

    //! returns true if the context was applied
    DLLLOCAL bool active() const {
        return is_active;
    }

    DLLLOCAL QoreCallContextScope(const QoreCallContextScope&) = delete;
    DLLLOCAL QoreCallContextScope& operator=(const QoreCallContextScope&) = delete;

private:
    //! the nesting level of the scope on its thread, held RAII-style: counted when the member is constructed, before
    //! apply() runs, and uncounted when it is destroyed, also when the constructor of the scope ends with a C++
    //! exception (whose destructor then does not run)
    struct ScopeDepth {
        //! the nesting level of the scope
        const unsigned depth;
        DLLLOCAL ScopeDepth();
        DLLLOCAL ~ScopeDepth();
        DLLLOCAL ScopeDepth(const ScopeDepth&) = delete;
        DLLLOCAL ScopeDepth& operator=(const ScopeDepth&) = delete;
    };

    //! the thread that created the scope; checked in the destructor, also in release builds
    const int tid;
    //! the nesting level of the scope on its thread; checked in the destructor, also in release builds
    const ScopeDepth scope_depth;
    //! the context, referenced; released last
    SimpleRefHolder<qore_call_context_private> ctx;
    //! the application of the context, referenced while the context is applied
    ReferenceHolder<QoreProgram> app;
    //! the Program of the context, referenced while it is entered (EnterProgram)
    ReferenceHolder<QoreProgram> ctx_pgm;
    //! marks the call that the context is applied in, whose sandboxes can interrupt the work as well; destroyed after
    //! the installed captures
    std::optional<QoreCallBoundary> boundary;
    //! the installed captures, in ThreadTask::run()'s order; destroyed in the reverse order
    std::optional<QoreThreadRuntimeParseOptionsHelper> po_helper;
    ProgramThreadCountContextHelper pch;
    std::optional<QoreSandboxCaptureHelper> sandbox_helper;
    std::optional<QoreCallerProgramScope> caller_scope;
    //! true if the context was applied
    bool is_active = false;

    //! checks the context and installs it; returns 0 if applied, -1 with an exception in xsink if refused
    DLLLOCAL int apply(Mode mode, ExceptionSink* xsink);
};

#endif // _QORE_CLASS_CALLCONTEXT_H
