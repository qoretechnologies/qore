/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreCallContext.h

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

#ifndef _QORE_QORECALLCONTEXT_H
#define _QORE_QORECALLCONTEXT_H

/** @file QoreCallContext.h
    Defines QoreCallContext and QoreCallContextHelper, which carry the context of a call to the thread that runs work
    for it (qore#8158)
*/

#include <qore/common.h>
#include <qore/QoreValue.h>

#include <cstddef>

class ExceptionSink;
class QoreListNode;
class ResolvedCallReferenceNode;
class qore_call_context_private;
class QoreCallContextScope;

//! defined if QoreCallContext and QoreCallContextHelper are available (qore#8158)
#define _QORE_HAS_CALL_CONTEXT 1

//! The context of a call, captured so that work that another thread runs for the call runs in it
/** The C++ counterpart of the @ref Qore::CallContext "CallContext" class of the %Qore language
    (@ref Qore::get_call_context() "get_call_context()"): a binary module that hands the work of its callers to a
    long-lived worker thread of its own captures the context in the call that submits the work, keeps it with the
    work, and applies it on the worker with QoreCallContextHelper (or runs a callback in it with run()).  The work then
    runs for the application of the call, under the restrictions and the sandbox of the call, with the caller of the
    call as its caller, instead of for no application under the restrictions of the worker thread.

    The capture is the one that @ref Qore::get_call_context() "get_call_context()" makes, with the same
    implementation: the sandbox that governs the call (as QoreSandboxCapture captures it), the run-time parse options
    of the calling code with its restrictions and the application that it runs for, the caller %Program of the calling
    code, and the %Program that the calling code runs in.

    <b>Lifetime and threads:</b> the object holds references to everything that it captured, so it can be kept as
    long as needed, also after the call has returned.  It is immutable: copies share the same capture (a reference
    count), and copies can be made, applied and released concurrently on any threads that %Qore knows.  A
    moved-from object is empty (isValid() returns false), as is one created with QoreCallContext(std::nullptr_t): an
    empty context cannot be applied (fails closed).  The capture holds the application by its ID and the %Program
    that it was captured in by a dependency reference only: neither is kept from being deleted by it, and applying
    the context after either was deleted fails.

    The thread that captures a context or applies it must be a %Qore thread or a foreign thread registered with
    %Qore (QoreForeignThreadHelper): on any other thread the capture is empty, and a context is not applied, without an
    exception, as an exception cannot be raised there (QoreCallContextHelper::operator bool() returns false, and run()
    runs nothing and returns no value).  The last copy of a capture must be released on a thread that %Qore knows, as
    releasing it can release the last references to Programs: the library ends the process with a message if it
    finds the last copy released on another thread.  A context kept in a global or static object of a module must
    therefore be released in the module's delete function, not by a static destructor, which can run after %Qore has
    released the data of the thread.

    Capturing grants nothing; it can be done in any call, also in a call of restricted code.

    @par Example
    A module whose worker thread runs the jobs that its callers submit:
    @code{.cpp}
#include <qore/Qore.h>
#include <qore/QoreCallContext.h>

struct Job {
    QoreCallContext ctx;    // captured in the submitting call
    std::string data;
};

// a builtin function of the module: runs in the caller's thread
static void submit_job(const std::string& data) {
    std::lock_guard<std::mutex> lock(queue_lock);
    jobs.push_back(Job{QoreCallContext(), data});
    queue_cond.notify_one();
}

// the module's worker thread (a foreign thread)
static void worker() {
    QoreForeignThreadHelper qfth;
    if (!qfth) {
        return;
    }
    while (Job* job = next_job()) {
        ExceptionSink xsink;
        {
            // the job runs in the context of the call that submitted it; restored at the end of the block
            QoreCallContextHelper cch(job->ctx, &xsink);
            if (cch) {
                process(job->data, &xsink);
            }
        }
        // the exceptions of the job (or the refusal of its context) are reported to the submitter
        report_result(*job, xsink);
    }
}
    @endcode

    @see
    - QoreCallContextHelper
    - QoreSandboxCapture, which carries only the sandbox
    - @ref sandbox_call_context in the language reference

    @since %Qore 3.0
*/
class QoreCallContext {
public:
    //! Captures the context of the current call
    /** On a thread that is neither a %Qore thread nor a registered foreign thread, the object is empty
    */
    DLLEXPORT QoreCallContext();

    //! Creates an empty object, which captures nothing (for a member that is assigned a capture later)
    /** An empty object cannot be applied (fails closed); see isValid()
    */
    DLLEXPORT explicit QoreCallContext(std::nullptr_t) noexcept;

    //! Makes another reference to the same capture (immutable; it captures nothing on the current thread)
    DLLEXPORT QoreCallContext(const QoreCallContext& old);

    //! Takes the capture of another object, which is empty after the call
    DLLEXPORT QoreCallContext(QoreCallContext&& old) noexcept;

    //! Releases the capture
    DLLEXPORT ~QoreCallContext();

    //! Makes this object another reference to the capture of the other one
    DLLEXPORT QoreCallContext& operator=(const QoreCallContext& other);

    //! Takes the capture of the other object, which is empty after the call
    DLLEXPORT QoreCallContext& operator=(QoreCallContext&& other) noexcept;

    //! Returns true if the object holds a capture; false if it is empty (created empty, moved from, or made on a
    //! thread that %Qore does not know)
    DLLEXPORT bool isValid() const;

    //! Returns true if the captured call had restrictions or a sandbox, or if the object is empty
    /** As @ref Qore::CallContext::restricted() "CallContext::restricted()": positive parse options and the tag of
        module Programs (\c PO_IN_MODULE) are not restrictions.  An empty object counts as restricted, so that it is
        never mistaken for the context of a trusted call
    */
    DLLEXPORT bool restricted() const;

    //! Returns the ID of the application %Program that the captured call ran for, or 0 if none (or if empty)
    /** For logging and diagnostics, as @ref Qore::CallContext::applicationId() "CallContext::applicationId()"
    */
    DLLEXPORT qore_program_id_t getApplicationId() const;

    //! Returns the remaining time in microseconds of the tightest captured wall-time or CPU-time limit, or -1 if none
    /** As @ref Qore::CallContext::timeLimitRemainingUs() "CallContext::timeLimitRemainingUs()": returns 0 if any
        captured time limit has expired or could not be enforced, or if the object is empty (fails closed).
        Memory-only and stack-only limits and CPU-time limits for each period are no such time limits.
    */
    DLLEXPORT int64 timeLimitRemainingUs() const;

    //! Runs a callback with its arguments in the captured context on the current thread and returns its value
    /** The C++ counterpart of @ref Qore::with_call_context() "with_call_context()": the context is applied as by
        QoreCallContextHelper (with its checks), the callback is then checked as code that a module runs for its
        caller in another thread (the callback of a restricted submitter does not run with the privileges of the
        module, and in particular it is refused if the context does not allow thread control), and it runs with its
        arguments.  The previous context of the thread is restored when the callback returns or raises an exception.

        Use it to run a callback that a caller submitted; to run the module's own C++ code in the context, use
        QoreCallContextHelper.

        @param code the callback; must not be null
        @param args the arguments of the callback, or nullptr for none
        @param xsink for the exceptions of the checks and of the callback

        @return the value that the callback returns, which the caller owns (release it with QoreValue::discard()), or
        no value if the context was refused or the callback raised an exception

        @throw CALL-CONTEXT-ERROR the object is empty, or \a code is null, or see QoreCallContextHelper
        @throw PERMISSION-DENIED see QoreCallContextHelper
        @throw INVALID-FUNCTION-ACCESS (or another exception of the checks of the callback) if the callback may not run
        in the context
    */
    [[nodiscard]] DLLEXPORT QoreValue run(const ResolvedCallReferenceNode* code, const QoreListNode* args,
            ExceptionSink* xsink) const;

private:
    qore_call_context_private* priv;

    friend class QoreCallContextHelper;
};

//! Applies a captured call context to the current thread while the object exists
/** The constructor checks the context and applies it; the destructor restores the context that the thread had
    before, also when the code in between raises an exception (a %Qore exception in an ExceptionSink or a C++
    exception that unwinds the stack).

    <b>Always check the object with its bool operator after constructing it, and keep it in a named variable for the
    whole scope of the work.</b>  If it is false, the context was refused and nothing was applied: code that runs
    after it anyway runs with the worker thread's own privileges, not under the restrictions of the call.  A helper
    that is not given a name is a temporary, which applies the context and restores the previous one at once: the
    class and its constructor are marked \c [[nodiscard]], so that compilers warn about such a temporary.  A refusal
    raises an exception in the ExceptionSink, except on a thread that %Qore does not know, and except when entering
    the %Program of the context fails while the sink already holds an exception, in which case no other exception is
    added.

    The context is applied as @ref Qore::with_call_context() "with_call_context()" applies it, with the same
    implementation and the same rules, which fail closed (every refusal applies nothing):
    - on a thread that is not known to %Qore, nothing is applied, without an exception (none can be raised there);
    - an empty context is refused with \c CALL-CONTEXT-ERROR;
    - the %Program that the context was captured in: if the current thread runs in that %Program, the context is
      applied there, as by @ref Qore::with_call_context() "with_call_context()".  If the thread runs in another
      %Program, or, as a foreign thread, in none, code that has restrictions, a sandbox or an application of its own
      is refused with \c CALL-CONTEXT-ERROR, as by @ref Qore::with_call_context() "with_call_context()"; a trusted
      worker thread (one without them) enters that %Program instead for the time that the context is applied, as a
      thread pool task enters the %Program of its submitter, and the context is refused with \c CALL-CONTEXT-ERROR
      if that %Program no longer exists or is being deleted (or if the context was captured in no %Program).  This is
      the one difference from @ref Qore::with_call_context() "with_call_context()", which refuses a context of another
      %Program to any code: a binary module has no %Program of its own, so its worker thread never runs in the
      %Program of the call.  A thread whose current %Program is that of the context, but which has not entered it
      (for example under a QoreProgramContextHelper), enters it too;
    - if the running code has restrictions, a sandbox or an application of its own, the context must have the same
      sandbox and application and all of its restrictions, else \c PERMISSION-DENIED: a context never removes a
      restriction, or replaces a sandbox or an application of the running code.  A thread without them (the trusted
      worker thread of a module) can apply any context, which only adds restrictions, a sandbox and an application;
    - the application of the context must still exist, else \c CALL-CONTEXT-ERROR; it is kept from being deleted
      while the context is applied.

    The run-time parse options, the sandbox and the caller %Program of the context are then installed in the order in
    which a thread pool task installs them, and restored in the reverse order by the destructor.

    Helpers nest: an inner helper is checked against the context that the outer one applied, and restores it.  They
    must be destroyed in the reverse order of their construction, on the thread that constructed them: the library
    checks both, also in release builds, and ends the process with a message on the standard error stream if a
    helper is destroyed on another thread or out of order, as restoring the context then would corrupt the state of
    a thread.  Applying a
    context on the thread that captured it, in the same call, is allowed and changes nothing that the call could do.

    Threads that the code starts while the context is applied keep its restrictions and sandbox, but not its
    application, as for any thread that code starts.

    The helper holds a reference to the capture, so the QoreCallContext object can be released while the helper
    exists; the ExceptionSink must remain valid until the helper is destroyed.

    @par Example
    @code{.cpp}
// on the module's worker thread: job->ctx was captured in the call that submitted the job
ExceptionSink xsink;
{
    QoreCallContextHelper cch(job->ctx, &xsink);
    if (!cch) {
        // refused: CALL-CONTEXT-ERROR or PERMISSION-DENIED in xsink
        return;
    }
    // the job runs for the application of the submitting call, under its restrictions and sandbox
    process(job, &xsink);
}
// the worker's own context is restored here
    @endcode

    @since %Qore 3.0
*/
class [[nodiscard]] QoreCallContextHelper {
public:
    //! Checks the context and applies it to the current thread
    /** @param ctx the context to apply; the helper takes its own reference to the capture
        @param xsink for the exception if the context is refused, and for the release of the references that the
        helper holds; must remain valid until the helper is destroyed
    */
    [[nodiscard]] DLLEXPORT QoreCallContextHelper(const QoreCallContext& ctx, ExceptionSink* xsink);

    //! Restores the context that the thread had before the constructor
    DLLEXPORT ~QoreCallContextHelper();

    //! Returns true if the context was applied; false if it was refused: the work must not run then
    /** See the class description for the cases in which a refusal raises no exception of its own
    */
    DLLEXPORT explicit operator bool() const;

private:
    QoreCallContextScope* priv;

    QoreCallContextHelper(const QoreCallContextHelper&) = delete;
    QoreCallContextHelper& operator=(const QoreCallContextHelper&) = delete;
    void* operator new(size_t) = delete;
};

#endif // _QORE_QORECALLCONTEXT_H
