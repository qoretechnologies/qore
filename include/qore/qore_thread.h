/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_thread.h

    POSIX thread library for Qore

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

#ifndef _QORE_QORE_THREAD_H
#define _QORE_QORE_THREAD_H

/** @file qore_thread.h
    Provides definitions relative to threading in Qore.
 */

#include <qore/common.h>

#include <cstdio>
#include <pthread.h>

#include <cstdint>
#include <functional>

class QoreProgram;
class AbstractQoreZoneInfo;
class ThreadCleanupNode;
class AbstractThreadResource;
struct QoreProgramLocation;
class AbstractStatement;
class QoreStackLocation;
class ExceptionSink;
class ResolvedCallReferenceNode;
class QoreHashNode;
class QoreListNode;
class QoreObject;
class QoreValue;
class QoreString;
class QoreStringNode;
class QoreClass;
class QoreSandboxManager;
class QoreCallerCodeMark;

//! pointer to a qore thread destructor function
typedef void (*qtdest_t)(void *);

//! pointer to a qore thread resource destructor function
typedef void (*qtrdest_t)(void *, ExceptionSink *);

//! pointer to a function that can be started with q_start_thread()
typedef void (*q_thread_t)(ExceptionSink* xsink, void* arg);

//! snapshot of the current runtime context (TLS-backed)
/** This structure provides a stable, read-only view of runtime context for
    binary modules. The values are populated from thread-local storage.

    @note Fields may be nullptr during initialization or parsing.
 */
struct QoreRuntimeContext {
    QoreProgram* pgm;
    const QoreProgramLocation* loc;
    const AbstractStatement* stmt;
    int64_t po;
    const QoreStackLocation* stack_loc;
    //! the implicit index (\c $#) of the thread
    /** The index of an element is set only while the per-element code of a foreach statement or operator that reads
        \c $# runs; inside per-element code that does not read it, including binary-module code called from it, this
        is the index of the enclosing code (qore#7270)
    */
    int element;
};

//! fills a QoreRuntimeContext snapshot from thread-local storage
/** @param rc output pointer for the runtime context snapshot

    @note QoreRuntimeContext::element is the implicit index (\c $#) of an element only while the per-element code of
    a foreach statement or operator that reads \c $# runs; inside per-element code that does not read it, including
    binary-module code called from it, it is the index of the enclosing code (qore#7270)
 */
DLLEXPORT void qore_get_runtime_context(QoreRuntimeContext* rc);

//! returns true if the current thread is a valid qore thread; it is not safe to call most Qore functions unless the thread is registered with Qore
/**
    @see
    - QoreForeignThreadHelper
    - q_register_foreign_thread()
    - q_deregister_foreign_thread()
 */
DLLEXPORT bool is_valid_qore_thread();

//! returns the current TID number
/** @since %Qore 0.9.6
*/
DLLEXPORT int q_gettid() noexcept;

//! returns the current QoreProgram
DLLEXPORT QoreProgram* getProgram();

//! returns the current local time zone, note that if 0 = UTC
DLLEXPORT const AbstractQoreZoneInfo* currentTZ();

//! save a resource against a thread for thread resource handling
/** @param atr a pointer to the thread resource to save
 */
DLLEXPORT void set_thread_resource(AbstractThreadResource* atr);

//! remove the resource from the thread resource list for the current thread
/** @param atr a pointer to the thread resource to remove
    @return 0 if successful (resource was found and removed), -1 if the resource was not found
 */
DLLEXPORT int remove_thread_resource(AbstractThreadResource* atr);

//! check if a thread resouce has been saved
/** @param atr thread resource id to check
    @return true if saved, false if not saved
*/
DLLEXPORT bool check_thread_resource(AbstractThreadResource* atr);

//! save a callable resource against a thread for thread resource handling
/** @param rcr a pointer to a callable node for thread resource handling
 *  @param arg an argument to use when calling the thread resource handler
 */
DLLEXPORT void set_thread_resource(const ResolvedCallReferenceNode* rcr, const QoreValue arg);

//! remove the callable resource from the thread resource list for the current thread
/** @param rcr a pointer to the thread resource to remove
    @param xsink any Qore-language exceptions raised when dereferencing the callable object will be saved here

    @return 0 if successful (resource was found and removed), -1 if the resource was not found
 */
DLLEXPORT int remove_thread_resource(const ResolvedCallReferenceNode* rcr, ExceptionSink* xsink);

//! Returns a CallStackInfo hash for the entry of the current thread's call stack at the given offset, if any
/** @param offset the offset of the entry in the call stack, as in the list that get_thread_call_stack() returns:
    \c 0 is the location of the current call, \c 1 (the default) that of the caller of the current function, and so
    on

    @return a CallStackInfo hash for the entry at \a offset, or nullptr if the call stack has no entry at that offset
    or if the current thread has no %Qore thread data (a thread that is not registered with %Qore); the caller owns
    the reference

    @note Before %Qore 3.0 (issue 7564), any offset other than \c 0, also the default, returned nullptr; a module
    that calls it with the default or another non-zero offset now gets a hash, which it must dereference
*/
DLLEXPORT QoreHashNode* qore_get_parent_caller_location(size_t offset = 1);

//! The Programs of a call stack entry that decide which code sees its call-site location (qore#9219, qore#9255)
/** Code with a restricted view of the process (sandboxed code, code acting for a tenant, code restricted with
    \c PO_NO_THREAD_INFO or \c PO_NO_EXTERNAL_INFO) sees the location only if both \a loc_caller_pid and
    \a loc_next_pid are visible to it; a redacted entry reports \a callee_pid as its \c programid only if that
    Program is visible.  0 is an unknown Program, which no restricted code sees (fails closed).

    A module that keeps a location from qore_get_parent_caller_location_pids() and gives it to Qore code later (ex:
    in a logging event that other code reads) gives it with qore_get_location_for_caller(), so that the code that
    reads it gets what it would get from get_thread_call_stack().

    @since %Qore 3.0
*/
struct QoreCallStackFramePids {
    //! the Program that compiled the code of the frame
    qore_program_id_t callee_pid = 0;
    //! the recorded Program of the call site
    qore_program_id_t loc_caller_pid = 0;
    //! the Program that compiled the code of the next outer frame, in which the call site is (or \a callee_pid for
    //! the outermost frame)
    qore_program_id_t loc_next_pid = 0;
};

//! Returns a CallStackInfo hash for an entry of the current thread's call stack and the Programs of the entry
/** As qore_get_parent_caller_location(), with the full location, which is for the module's own use: Qore code gets
    the location only through qore_get_location_for_caller() with \a pids

    @param offset the offset of the entry in the call stack, as in the list that get_thread_call_stack() returns:
    \c 0 is the location of the current call, \c 1 that of the caller of the current function, and so on
    @param pids set to the Programs of the entry; all 0 if there is no entry

    @return a CallStackInfo hash for the entry at \a offset, or nullptr if the call stack has no entry at that offset
    or if the current thread has no %Qore thread data; the caller owns the reference

    @since %Qore 3.0
*/
DLLEXPORT QoreHashNode* qore_get_parent_caller_location_pids(size_t offset, QoreCallStackFramePids& pids);

//! Returns a call-site location as the code running on the current thread sees it (qore#9255)
/** @param loc a CallStackInfo hash from qore_get_parent_caller_location_pids()
    @param pids the Programs that qore_get_parent_caller_location_pids() gave with \a loc

    @return a new reference to \a loc if the calling code sees the location, else a new CallStackInfo hash with the
    location redacted to \c <builtin>:-1 (keeping the function name and call type), as get_thread_call_stack() gives
    such an entry; nullptr if \a loc is nullptr or an exception was raised in \a xsink

    @throw ALLOCATION-ERROR memory could not be allocated

    @since %Qore 3.0
*/
DLLEXPORT QoreHashNode* qore_get_location_for_caller(const QoreHashNode* loc, const QoreCallStackFramePids& pids,
        ExceptionSink* xsink);

//! The view of the call-site locations of code that a module gives locations to later, in another code's context
/** Opaque; made with qore_location_receiver_view_capture() and freed with qore_location_receiver_view_delete().  A
    module that formats a location for Qore code while other code runs on the thread (ex: the builtin formatting of a
    logging event for an appender, which runs in the thread of the code that logs) captures the view of that Qore code
    when it registers, and gives the location with qore_get_location_for_receiver()

    @since %Qore 3.0
*/
struct QoreLocationReceiverView;

//! Returns the view of the call-site locations of the code running on the current thread (qore#9255)
/** @return the view, which the caller frees with qore_location_receiver_view_delete(), or nullptr if an exception
    was raised in \a xsink

    @throw ALLOCATION-ERROR memory could not be allocated

    @since %Qore 3.0
*/
DLLEXPORT QoreLocationReceiverView* qore_location_receiver_view_capture(ExceptionSink* xsink);

//! Frees a view returned by qore_location_receiver_view_capture(); \a view may be nullptr
/** @since %Qore 3.0
*/
DLLEXPORT void qore_location_receiver_view_delete(QoreLocationReceiverView* view);

//! Returns a view that gives a location only as both views see it
/** For an object that takes over the view of another one, as a copy does: the copy gives neither the code that makes it
    nor the code of the original more than each of them sees

    @param view the first view
    @param other the other view

    @return the view, which the caller frees with qore_location_receiver_view_delete(), or nullptr if an exception
    was raised in \a xsink

    @throw ALLOCATION-ERROR memory could not be allocated

    @since %Qore 3.0
*/
DLLEXPORT QoreLocationReceiverView* qore_location_receiver_view_combine(const QoreLocationReceiverView& view,
        const QoreLocationReceiverView& other, ExceptionSink* xsink);

//! Returns a call-site location as the code whose view is \a view sees it (qore#9255)
/** As qore_get_location_for_caller(), with the view of the code that \a view was captured for instead of the code
    running on the current thread

    @param loc a CallStackInfo hash from qore_get_parent_caller_location_pids()
    @param pids the Programs that qore_get_parent_caller_location_pids() gave with \a loc
    @param view the view of the code that receives the location

    @return a new reference to \a loc if the code sees the location, else a new CallStackInfo hash with the location
    redacted to \c <builtin>:-1 (keeping the function name and call type); nullptr if \a loc is nullptr or an
    exception was raised in \a xsink

    @throw ALLOCATION-ERROR memory could not be allocated

    @since %Qore 3.0
*/
DLLEXPORT QoreHashNode* qore_get_location_for_receiver(const QoreHashNode* loc, const QoreCallStackFramePids& pids,
        const QoreLocationReceiverView& view, ExceptionSink* xsink);

//! Returns a call-site location as both the code running on the current thread and the code whose view is \a view
//! see it (qore#9613)
/** For a module that runs Qore code on behalf of the code whose view is \a view (ex: a layout's format() method or
    a message parameter's callback that an appender's formatting calls): the code that runs reads the location for
    that code.  If the code that runs is restricted by a sandbox or a tenant (sandboxed code), it gets the location
    only if both views see it, and the file names only if either view is restricted from external information: such
    code gets what it would get from its own call stack, also while it formats for a receiver of the host.
    Otherwise (also for code restricted only by its parse options, such as \c PO_NO_EXTERNAL_INFO or
    \c PO_NO_THREAD_INFO, and the host's code that runs for it) it gets the location as \a view sees it (as
    qore_get_location_for_receiver() gives it), so code of the host that formats for a restricted receiver gets what
    that receiver would get.

    With \a mark, the mark that the module created before it ran the code (see QoreCallerCodeMark), only the code
    entered since the mark counts as the code that runs: the code below the mark, for which the module runs the code
    (ex: sandboxed code that logged the event, or that called host code that logged it), does not make the host's
    code that runs after the mark sandboxed code (QoreCallerCodeMark::sandboxedCodeEntered()); a method of an object
    or a call reference that has the provenance of sandboxed code, called after the mark, counts as sandboxed code
    (ex: a method of an event that the host's code logged while sandboxed code was on the stack).

    Without \a mark, the whole stack counts: also the sandboxed code below the code that runs, and for the file names
    also sandboxed code restricted from external information anywhere on the stack
    (QoreCallerCodeMark::stackMayReadExternalInfo()).  A value that the code that runs computes from the location is
    that code's own: a module that keeps such a value and gives it to other receivers (ex: the message of a logging
    event, which a message parameter's callback renders once for the first code that reads it and which every later
    reader then gets) reads the location for it without a mark, so that it carries nothing that sandboxed code on the
    stack may not read

    @param loc a CallStackInfo hash from qore_get_parent_caller_location_pids()
    @param pids the Programs that qore_get_parent_caller_location_pids() gave with \a loc
    @param view the view of the code that the running code reads the location for
    @param mark the mark of the code that runs for the code whose view is \a view, or nullptr: all the code on the
    thread's call stack counts (see above)

    @return a new reference to \a loc if both views see the location with its directories, else a new CallStackInfo
    hash with the location redacted to \c <builtin>:-1 (keeping the function name and call type) or with the file
    names only; nullptr if \a loc is nullptr or an exception was raised in \a xsink

    @throw ALLOCATION-ERROR memory could not be allocated

    @since %Qore 3.0
*/
DLLEXPORT QoreHashNode* qore_get_location_for_caller_and_receiver(const QoreHashNode* loc,
        const QoreCallStackFramePids& pids, const QoreLocationReceiverView& view, ExceptionSink* xsink,
        const QoreCallerCodeMark* mark = nullptr);

//! defined if qore_get_parent_caller_location_pids(), qore_get_location_for_caller() and the receiver views
//! (qore_location_receiver_view_capture(), qore_get_location_for_receiver()) are available (qore#9255)
#define _QORE_HAS_CALLER_LOCATION_VIEWS 1

//! defined if qore_get_location_for_caller_and_receiver() is available (qore#9613)
#define _QORE_HAS_CALLER_AND_RECEIVER_LOCATION_VIEW 1

//! defined if qore_location_receiver_view_combine() is available
#define _QORE_HAS_LOCATION_RECEIVER_VIEW_COMBINE 1

//! Gets the ID of the Program of the entry of the current thread's call stack at the given offset, if any
/** Gives only the Program ID of the entry that get_thread_call_stack() lists at \a offset (\c 0 is the location of
    the current call, \c 1 that of the caller of the current function, and so on), without building a CallStackInfo
    hash; nothing is allocated

    @param offset the offset of the entry in the call stack
    @param id set to the Program ID (a qore_program_id_t value) of the entry if it has one

    @return true if the call stack has an entry at \a offset with a Program, and \a id is set; false if not

    @since %Qore 3.0
*/
DLLEXPORT bool qore_get_caller_program_id(size_t offset, uint64_t& id);

#if 0
//! save a resource against a thread for thread resource handling using the thread resource id
/** by using the thread resource id, you can quickly check if the resource has already been saved for the thread
    @param trid thread resource id
    @param atr a pointer to the thread resource to save
    @see qore_get_trid()
    @see remove_thread_resource_id()
 */
DLLEXPORT void set_thread_resource_id(q_trid_t trid, AbstractThreadResource *atr);

//! remove the resource from the thread resource list for the current thread using the thread resource ID
/** @param trid thread resource id of the resource to remove, must have been set with set_thread_resource_id()
    @return 0 if successful (resource was found and removed), -1 if the resource was not found
    @see qore_get_trid()
    @see set_thread_resource_id()
 */
DLLEXPORT int remove_thread_resource_id(q_trid_t trid);

//! check if a thread resouce has been saved with the given resource id
/** @param trid thread resource id to check
    @return true if saved, false if not saved
*/
DLLEXPORT bool check_thread_resource_id(q_trid_t trid);
#endif

//! get a thread resource ID
DLLEXPORT q_trid_t qore_get_trid();

//! defined if ThreadCleanupList::remove() is available
/** @since %Qore 3.0 (qore#8090)
*/
#define QORE_HAS_THREAD_CLEANUP_REMOVE 1

//! list of functions to be run when a thread ends; required for some external libraries that require explicit cleanup when a thread terminates
/** A binary module adds its function with push() in its initialization function and removes it with remove() in its
    deletion function.

    The list can be changed while threads end and run its functions, also threads that q_deregister_foreign_thread()
    detaches, which can end at any time, also while qore_cleanup() deletes modules and while the process exits.  A
    thread that ends walks the list from its first entry, the most recently added one, to its last, following the link
    of each entry when it reaches it (it takes no snapshot of the list); it never waits for a change of the list, nor
    does a change wait for the threads that walk it.  For a walk that runs while the list changes:
    - an entry added meanwhile is added before the entries that the walk has reached: the walk does not run it;
    - an entry removed meanwhile runs at most once in that walk: the walk runs it if it reaches it (it had not passed
      it when the entry was removed, or it reaches it through another entry removed meanwhile, which keeps its link),
      after remove() has returned, and skips it otherwise; a function that is running when its entry is removed runs
      to its end.

    So a function and the argument given with it must stay valid after the entry has been removed, as long as a
    thread that was ending then can run it.  The library gives no way to wait for such a thread, so the function must
    only use what lives as long as the process (binary modules are never unloaded, so the function itself stays
    valid), and \a arg must stay valid as long as the process lives too; a function must tolerate running after the
    deletion function of its module has removed it.

    The functions run in the reverse order of their addition.  A function must not throw.

    @note this is a global object and not an attribute of a thread
 */
class ThreadCleanupList {
    friend class qore_thread_cleanup_list_ops;
public:
    DLLLOCAL ThreadCleanupList();
    DLLLOCAL ~ThreadCleanupList();

    //! adds a function to be run whenever a thread ends; must only be called in the module initialization function
    /** @param func the cleanup function to be run whenever a thread ends
        @param arg the argument to the function (can be 0)

        @see remove()
    */
    DLLEXPORT void push(qtdest_t func, void* arg);

    //! removes the function and argument that push() added; must only be called in the module deletion function
    /** Removes the most recently added entry with the given function and argument, without running the function.

        A thread that is ending while the entry is removed can still run the function, at most once, after this call
        has returned; see ThreadCleanupList.

        @param func the cleanup function given to push()
        @param arg the argument given to push()

        @return true if the entry was found and removed, false if not

        @since %Qore 3.0 (qore#8090); check for #QORE_HAS_THREAD_CLEANUP_REMOVE
    */
    DLLEXPORT bool remove(qtdest_t func, void* arg);

    //! removes the most recently added entry, whichever module added it; only in a module deletion function
    /** @param exec if true the cleanup function of the entry is run after it has been removed, if false it is not

        @deprecated use remove(), which removes the caller's own entry: binary modules are not deleted in the reverse
        order of their initialization, so the most recently added entry can belong to another module (qore#8090);
        does nothing if the list is empty
    */
    DLLEXPORT void pop(bool exec = true);
};

//! the interface to the thread cleanup list
DLLEXPORT extern ThreadCleanupList tclist;

//! defined if the process-end callbacks are available (qore_register_process_end_callback())
/** @since %Qore 3.0 (qore#7191)
*/
#define QORE_HAS_PROCESS_END_CALLBACKS 1

//! Why the process-end callbacks run; see qore_register_process_end_callback()
/** @since %Qore 3.0 (qore#7191)
*/
enum qore_process_end_e : int {
    //! qore_cleanup() starts its teardown: the script ended, or a host that embeds the library (also a JVM that
    //! loaded it) calls qore_cleanup(); the exit hooks have run and the %Qore threads have ended, and nothing has
    //! been torn down yet: all modules are loaded
    QPE_CLEANUP = 0,
    //! exit() with no other application thread running: the process ends with C exit(), without qore_cleanup();
    //! all modules are loaded
    QPE_EXIT = 1,
    //! the process ends with _Exit() at once: exit() on the signal handler thread, or while other threads run;
    //! nothing of the library or of any module runs after the callbacks
    QPE_QUICK_EXIT = 2,
};

//! A process-end callback; see qore_register_process_end_callback()
/** @param reason why the callback runs
    @param arg the argument given when the callback was registered
*/
typedef void (*qore_process_end_callback_t)(qore_process_end_e reason, void* arg);

//! Registers a callback that runs once when the process ends, for the cleanup of a binary module
/** The callbacks run once per process, at the first of these points that the process reaches, in the reverse order
    of their registration, on the thread that reached it, which holds no lock of the library while they run:
    - the start of qore_cleanup() (#QPE_CLEANUP): after the exit hooks and the wait for the %Qore threads, before
      the library or any module is torn down;
    - exit() with no other application thread running (#QPE_EXIT), before C exit(), as qore_cleanup() does not run
      then;
    - exit() on the signal handler thread or while other threads run (#QPE_QUICK_EXIT), before _Exit(), which runs
      nothing else: no qore_cleanup(), no atexit() handler and no module deletion.

    Not covered: the fatal ends of the process (an exception that cannot be handled, the end of a forked child that
    failed to exec, a signal that ends the process with its default action, \c SIGKILL), crashes, and C exit() or
    _exit() called directly.

    A callback:
    - must not throw (an exception is caught and ignored), run %Qore code, start threads, or call exit(),
      qore_cleanup() or this API (a call of exit() goes on with the end of the process without waiting, and a
      registration fails);
    - must end in a bounded time: a thread that reaches one of the points while the callbacks run on another thread
      waits for them at most 10 seconds, as exit() waits for the threads that are ending, and then goes on with its
      own end of the process;
    - for #QPE_QUICK_EXIT: other threads can still run and hold any lock, of the library or of the module, so it must
      not wait for a lock that another thread can hold (it can use a try-lock), and it should only do cleanup that it
      can do with its own data, such as removing files with system calls; it is not a signal handler (the signal
      handler thread of %Qore is an ordinary thread).

    The callbacks of a process do not run in a child process created with fork(), which can register its own.

    @param callback the callback
    @param arg the argument given to the callback

    @return the ID of the registration (positive), or -1 if the process has started to end

    @since %Qore 3.0 (qore#7191)
*/
DLLEXPORT int64_t qore_register_process_end_callback(qore_process_end_callback_t callback, void* arg);

//! Deregisters a process-end callback; it does not run afterwards
/** It never waits: no binary module is unloaded while the callbacks can run (modules are deleted after the
    #QPE_CLEANUP callbacks have returned, on the same thread, and the other reasons end the process), so it can be
    called with any lock held, also by the callback itself.

    @param id the ID that qore_register_process_end_callback() returned

    @return 0 if the callback was deregistered before it ran, 1 if it has run or is running on another thread, -1
    if the ID is not known

    @since %Qore 3.0 (qore#7191)
*/
DLLEXPORT int qore_deregister_process_end_callback(int64_t id);

/** @defgroup q_register_foreign_thread_rv Return Value Codes for q_register_foreign_thread()
 */
///@{
#define QFT_OK          0  //!< OK response when calling q_register_foreign_thread()
#define QFT_ERROR      -1  //!< error when calling q_register_foreign_thread()
#define QFT_REGISTERED -2  //!< thread already registered when calling q_register_foreign_thread()
///@}

//! registers the current thread as a Qore thread
/** call q_deregister_foreign_thread() when Qore functionality is no longer required; not calling
    q_deregister_foreign_thread() will cause a memory leak

    @return QFT_OK (0) if the thread was successfully registered, QFT_ERROR (-1) if an error occurred, or
    QFT_REGISTERED (-2) if it was already registered; see @ref q_register_foreign_thread_rv for more info

    @note from the moment \c exit() begins to end the process until it has decided how, and from then on if it runs the
    static destructors, the registration is refused with QFT_ERROR (since %Qore 3.0; qore#8294), and
    q_libqore_exiting() returns true then: a thread registered after the decision could run while the static
    destructors run; a thread that is registered before is counted, and \c exit() then ends the process with
    \c _Exit(), without running them, in which case registrations are accepted again

    @note at the end of the process, a foreign thread that is still in a call into the Program of the script is waited
    for at most 10 seconds after the script and the library's own threads have ended (see QoreProgramHelper); the
    Program and the library are then left as they are to the thread, which is not interrupted, and the process ends
    (since %Qore 3.0; before, the end of the process waited for the call forever: qore#6904)

    @see
    - QoreForeignThreadHelper
    - q_deregister_foreign_thread()
    - is_valid_qore_thread();

    @since
    - %Qore 0.8.7: introduced
    - %QOre 1.0.10: TIDs are reassigned if possible to supoport %Qore thread affinity in foreign language modules
 */
DLLEXPORT int q_register_foreign_thread();

//! deregisters the current thread as a foreign thread
/** @return 0 if the foreign thread was deregistered, -1 if it was not registered or was not a foreign thread

    @see
    - QoreForeignThreadHelper
    - q_register_foreign_thread()
    - is_valid_qore_thread();

    @since %Qore 0.8.7
 */
DLLEXPORT int q_deregister_foreign_thread();

//! reserves a thread ID for later registration and returns the TID reserved; use q_release_reserved_foreign_thread_id() to release the reservation
/** @return the TID reserved or -1 if an error occurred (thread table full, or the process is exiting and the calling
    thread is not registered or is the signal thread: see q_register_foreign_thread())

    @since %Qore 0.8.7
 */
DLLEXPORT int q_reserve_foreign_thread_id();

//! releases a TID reserved with q_reserve_foreign_thread_id()
/** @param tid the TID reserved with q_reserve_foreign_thread_id()

    @return 0 for OK, -1 for error (TID invalid or not reserved)

    @since %Qore 0.8.7
 */
DLLEXPORT int q_release_reserved_foreign_thread_id(int tid);

//! registers a foreign qore thread as a Qore thread with a reserved TID
/** @param tid the TID reserved with q_reserve_foreign_thread_id()

    @return 0 for OK, -1 for error (TID invalid or not reserved)

    @since %Qore 0.8.7
 */
DLLEXPORT int q_register_reserved_foreign_thread(int tid);

//! deregisters a foreign qore thread but retains the TID as reserved
/** @returns 0 for OK, -1 for error (TID invalid or not foreign)

    @since %Qore 0.8.7
 */
DLLEXPORT int q_deregister_reserved_foreign_thread();

//! q_start_thread() flag: the new thread does not inherit the sandbox of the code that starts it
/** A thread started with q_start_thread() is governed by the sandbox (@ref QoreSandboxManager) of the code that
    starts it, as the outermost caller of everything the thread runs: filesystem and network policy, program
    interrupts, cancellation scope and the sandbox thread limit (QoreSandboxManager::setMaxThreads()) apply to it as
    they apply to the starting code.  A thread can therefore never run with more privileges than the code that
    started it.

    Only a thread that runs work for many callers (a pool or an event loop shared by many Programs or sandboxes) may
    set this flag.  It must then capture the sandbox of each submitter with QoreSandboxCapture when the work is
    submitted and apply it with QoreSandboxCaptureHelper around that submitter's work; otherwise the work of a
    sandboxed caller would run with no sandbox at all.

    A thread started with this flag is not counted against the thread limit of the starting code's sandbox, and its
    start is not refused to code that the sandboxes of more than one isolation domain govern together
    (\c SANDBOX-ISOLATION-ERROR): the thread must keep nothing that governs code of the code that starts it.  A worker
    of a thread pool counts against the thread limits of the code that submitted the task that it was started for until
    it ends.

    @since %Qore 3.0
*/
static constexpr int QTF_NO_SANDBOX_INHERIT = (1 << 2);

//! starts a new thread with the given arguments, when the thread terminates, it deregisters itself
/** The new thread inherits the sandbox of the code that starts it; see @ref QTF_NO_SANDBOX_INHERIT.

    @param arg the argument to the function
    @param f the function to start in the new thread
    @param xsink any errors starting the new thread will be raised here and cause -1 to be returned

    @return the new TID or -1 if an error occurred

    @throw THREAD-CREATION-FAILURE the thread could not be created, or the sandbox governing the current thread has
    reached its thread limit (QoreSandboxManager::setMaxThreads())
    @throw MEMORY-ALLOCATION-ERROR the memory for the start of the thread could not be allocated

    @since %Qore 0.8.8
 */
int q_start_thread(ExceptionSink* xsink, q_thread_t f, void* arg = nullptr);

//! starts a new thread with a custom stack size and no Qore stack guard, when the thread terminates, it deregisters itself
/** The Qore stack guard is disabled for threads created with this overload, allowing the full
    stack size to be used. This is intended for lightweight C++ I/O threads that do not execute
    Qore-language code directly.

    @param xsink any errors starting the new thread will be raised here and cause -1 to be returned
    @param f the function to start in the new thread
    @param arg the argument to the function
    @param stack_size the stack size for the new thread in bytes
    @param flags optional thread flags (e.g. QTF_EXTERNAL_LIFECYCLE or @ref QTF_NO_SANDBOX_INHERIT);
    QTF_NO_STACK_GUARD is always set for custom-stack-size threads

    @return the new TID or -1 if an error occurred

    @throw THREAD-CREATION-FAILURE the thread could not be created, or the sandbox governing the current thread has
    reached its thread limit (QoreSandboxManager::setMaxThreads())
    @throw MEMORY-ALLOCATION-ERROR the memory for the start of the thread could not be allocated

    @note the new thread inherits the sandbox of the code that starts it unless @ref QTF_NO_SANDBOX_INHERIT is set

    @since %Qore 3.0
 */
int q_start_thread(ExceptionSink* xsink, q_thread_t f, void* arg, size_t stack_size, int flags = 0);

//! starts a new thread with lifecycle flags
/** Threads started with QTF_EXTERNAL_LIFECYCLE are counted in tp_thread_counter instead of
    thread_counter, so they don't block QoreProgramHelper shutdown. This is used for ThreadPool
    threads whose lifecycle is managed explicitly. The counter is released only after
    the native thread has been joined, including all native thread-local destructors.

    @param xsink any errors starting the new thread will be raised here and cause -1 to be returned
    @param f the function to start in the new thread
    @param arg the argument to the function
    @param flags thread flags (e.g. QTF_EXTERNAL_LIFECYCLE or @ref QTF_NO_SANDBOX_INHERIT)

    @return the new TID or -1 if an error occurred

    @throw THREAD-CREATION-FAILURE the thread could not be created, or the sandbox governing the current thread has
    reached its thread limit (QoreSandboxManager::setMaxThreads())
    @throw MEMORY-ALLOCATION-ERROR the memory for the start of the thread could not be allocated

    @note the new thread inherits the sandbox of the code that starts it unless @ref QTF_NO_SANDBOX_INHERIT is set

    @since %Qore 3.0
 */
DLLEXPORT int q_start_thread(ExceptionSink* xsink, q_thread_t f, void* arg, int flags);

//! Stops and joins the native cleanup worker for external-lifecycle threads
/** This function is intended for embedding runtimes whose process shutdown does not call
    qore_cleanup(). All QTF_EXTERNAL_LIFECYCLE threads must have completed first; callers can wait
    for tp_thread_counter to reach zero before calling this function. No new external-lifecycle threads
    may be started concurrently. Repeated calls are safe.

    @note Calling this function while an external-lifecycle thread is active terminates the process.

    @par Example:
    @code{.cpp}
    tp_thread_counter.waitForZero();
    qore_stop_external_thread_reaper();
    @endcode

    @since %Qore 3.0
 */
DLLEXPORT void qore_stop_external_thread_reaper();

//! use this class to temporarily register and deregister a foreign thread to allow Qore code to be executed and the Qore library to be used from threads not created by the Qore library
/** @since %Qore 0.8.7
 */
class QoreForeignThreadHelper {
public:
    //! registers the current thread as a foreign thread
    /** the thread will be deregistered with q_deregister_foreign_thread() in the destructor

        @since %Qore 1.0.10 TID are reassigned if possible in order to support %Qore thread affinity in language
        modules
    */
    DLLEXPORT QoreForeignThreadHelper();

    //! registers the current thread as a foreign thread
    /** The tid given must be already reserved with q_reserve_foreign_thread_id(); the thread will be deregistered
        with q_deregister_reserved_foreign_thread() in the destructor
    */
    DLLEXPORT explicit QoreForeignThreadHelper(int tid);

    //! deregisters the current thread
    /** deregistration is only performed if the original registration in the constructor was successful.
        In this case either q_deregister_foreign_thread() or q_reserve_foreign_thread_id() will be called, depending
        on the action taken in the constructor
    */
    DLLEXPORT ~QoreForeignThreadHelper();

    //! returns true if the object is valid, false if not
    DLLEXPORT operator bool() const;

protected:
    class qore_foreign_thread_priv* priv;

private:
    DLLLOCAL QoreForeignThreadHelper& operator=(const QoreForeignThreadHelper&) = delete;
    DLLLOCAL QoreForeignThreadHelper(const QoreForeignThreadHelper&) = delete;
    DLLLOCAL void* operator new(size_t) = delete;
};

typedef std::function<void(void*)> q_thread_local_destructor;

//! data structure for user thread-local data
/** @since %Qore 0.9.5
*/
struct q_user_tld {
    void* data;
    q_thread_local_destructor destructor;

    DLLLOCAL q_user_tld(void* data, q_thread_local_destructor destructor);
    DLLLOCAL q_user_tld(q_user_tld&& old) = default;
    DLLLOCAL q_user_tld(const q_user_tld& old) = default;
    DLLLOCAL q_user_tld& operator=(const q_user_tld& other) = default;
};

//! returns a unique ID to use with thread_local_data APIs
/** @since %Qore 0.9.5
*/
DLLEXPORT int q_get_unique_thread_local_data_key();

//! saves thread-local data
/** can only be called in a registered %Qore thread

    @note a destructor that is still registered when the thread ends runs when the thread's data is deleted, after
    the thread has left every Program and its Program data has been freed: it must release only native resources,
    not %Qore values whose release can run %Qore code (an object of a user class, a closure, or a container that
    holds one), as entering their Program then crashes the process; no thread-end hook runs early enough to release
    them, so a module that stores such values releases them itself while the thread still runs %Qore code, with
    q_remove_thread_local_data() or q_swap_thread_local_data() (a destructor that these or this function run for a
    replaced value runs in the caller's context, where it can) (qore#7024)

    @since %Qore 0.9.5
*/
DLLEXPORT void q_save_thread_local_data(int key, void* data, q_thread_local_destructor destructor = nullptr);

//! swaps thread-local data
/** can only be called in a registered %Qore thread

    @note the destructor is subject to the same constraint as that of q_save_thread_local_data()

    @since %Qore 0.9.5
*/
DLLEXPORT void* q_swap_thread_local_data(int key, void* new_data, q_thread_local_destructor destructor = nullptr, bool run_destructor = true);

//! returns thread-local data
/** @note can only be called in a registered %Qore thread

    @since %Qore 0.9.5
*/
DLLEXPORT void* q_get_thread_local_data(int key);

//! returns thread-local data
/** @param key the key used to save the data

    @return nullptr if the data was not found, otherwise a pointer to the data structure holding the data

    @note can only be called in a registered %Qore thread

    @since %Qore 0.9.5
*/
DLLEXPORT q_user_tld* q_get_thread_local_data_all(int key);

//! returns and removes thread-local data
/** @param key the key used to save the data
    @param data the data structure, if found (output variable)
    @param run_destructor if true then the destructor is run when the data is removed; if false, it is not

    @return -1 if the data was not found, 0 if found and returned

    @note can only be called in a registered %Qore thread

    @since %Qore 0.9.5
*/
DLLEXPORT int q_remove_thread_local_data(int key, q_user_tld& data, bool run_destructor = true);

/** @defgroup thread_cancel_api Thread Cancellation API
    Functions for cooperative per-thread cancellation.

    Thread cancellation allows one thread to request that another thread stop execution.
    The target thread receives a \c THREAD-CANCELLED exception at the next cancellation point
    (loop iteration, blocking wait, sleep, I/O operation).

    @since %Qore 3.0
*/
///@{

//! Checks for both thread cancellation and program interrupt
/** This is the primary cancellation check function. Call it at cancellation points in
    binary modules. It checks the per-thread cancellation flag first (cheap atomic load),
    then the program-level interrupt via the sandbox manager.

    @param xsink exception sink — receives \c THREAD-CANCELLED or \c PROGRAM-INTERRUPTED
    @param operation description of the operation being checked (for exception messages)

    @return true if cancelled/interrupted (exception raised), false otherwise

    @since %Qore 3.0
*/
DLLEXPORT bool qore_check_cancel(ExceptionSink* xsink, const char* operation = "operation");

//! Deprecated compatibility wrapper for binary modules built against older cooperative interrupt APIs
/** @deprecated use qore_check_cancel(ExceptionSink*, const char*) instead.
    This function is kept exported so existing binary modules continue to load
    with newer libqore builds. It delegates to qore_check_cancel(), so callers
    observe both thread cancellation and program interrupt checks.

    @param xsink exception sink for cancellation or interrupt exceptions
    @param operation description of the current operation for exception text
    @return true if cancelled/interrupted (exception raised), false otherwise
*/
DLLEXPORT bool qore_check_io_interrupt(ExceptionSink* xsink, const char* operation = "operation");

//! Requests cooperative cancellation of a specific thread
/** The target thread will receive a \c THREAD-CANCELLED exception at the next cancellation
    point.

    @par Scope
    A request issued from an unrestricted %Program — one with no sandbox manager governing it or
    any enclosing caller %Program — or from host code with no %Program context is unscoped and
    always applies; such a caller can already terminate the process outright.

    A request issued from a sandboxed %Program is scoped to that %Program: it is only honored if
    the target thread is executing in it or in a call that originated in it. This allows a
    %Program to cancel threads running its own code wherever they currently are — including
    inside child Programs it called into — while preventing it from reaching threads that never
    entered it.  The scoping %Program is the sandboxed %Program governing the call, which is not
    necessarily the %Program issuing the request: a request issued by unrestricted library or
    module code called from sandboxed code is scoped to the sandboxed caller.

    The scope is evaluated by the target thread at its next cancellation point, so a return
    value of 0 means the request was delivered, not that it was necessarily honored; an
    out-of-scope request is dropped by the target.

    @param tid the Qore thread ID to cancel
    @param reason optional reason string (will be included in the exception message)

    @return 0 if the request was delivered, -1 if the thread was not found or not active

    @since %Qore 3.0
*/
DLLEXPORT int qore_cancel_thread(int tid, const char* reason = nullptr);

//! Discards the pending external cancellation requests of the current thread
/** External requests are those made with @ref qore_cancel_thread() (\c cancel_thread() in %Qore code) and
    \c Program::cancelThread(): call this after catching a \c THREAD-CANCELLED exception if the thread should
    continue running (e.g., to complete cleanup operations without re-triggering at the next cancellation point).

    Called by host code, or by code of an unrestricted %Program, it discards every external request of the thread,
    also those of other requesters.  Called by code with a sandbox scope (code that a sandbox manager governs, or
    library or module code that such code called), it discards only the request scoped to that sandboxed %Program:
    the unscoped request and the requests of other Programs stay pending.

    The request of a cancellation scope (@ref qore_cancel_scope_enter()), a sandbox limit and a %Program interrupt
    are never discarded: to withdraw only your own request, make it through a cancellation scope and release the
    scope.

    @since %Qore 3.0
*/
DLLEXPORT void qore_clear_thread_cancel();

//! Returns true if cancellation has been requested for the current thread
/** Non-throwing check — allows code to detect cancellation without triggering an exception.

    True if an external request that applies to the thread (see @ref qore_cancel_thread()) is pending, or if one of
    the thread's active cancellation scopes has been requested (see @ref qore_cancel_scope_enter()); a sandbox limit
    or a %Program interrupt is not reported.

    @note this is an observation of the pending request and is therefore not affected by an active
    cancellation deferral (see @ref qore_push_cancel_deferral()); cleanup code can use it to detect
    that its caller was cancelled while the cleanup itself is protected

    @return true if cancellation has been requested

    @since %Qore 3.0
*/
DLLEXPORT bool qore_is_thread_cancel_requested();

//! Defined when the cancellation scope API (@ref qore_cancel_scope_enter()) is available
#define _QORE_HAS_CANCEL_SCOPE 1

//! A cancellation scope of a thread; an opaque handle (see @ref qore_cancel_scope_enter())
struct qore_cancel_scope;

//! Creates a cancellation scope for the current thread: a request against the code that the thread runs until the
//! scope is left
/** A scope bounds the code that its thread runs while it is active with a request of its own: its deadline, or
    @ref qore_cancel_scope_cancel() from any thread.  Once requested, \c THREAD-CANCELLED is raised at every
    cancellation point of the thread (outside a cancellation deferral) until the scope is left; the exception's
    \c arg is an untyped hash with the keys of a \c hash<ThreadCancelInfo> whose \c scope_id is the scope's ID (see
    @ref qore_cancel_scope_owns_exception()).  Leaving the scope withdraws only its own request: an external
    request, the request of another scope, a sandbox limit and a %Program interrupt stay pending.

    Scopes nest and may be left in any order.  The requests pending at a cancellation point are raised broadest
    first: a sandbox limit, an external request, a %Program interrupt, then the outermost requested scope.  A scope
    covers only the code of the thread that created it, not threads started inside it; a scope that outlives its
    thread or a pool task is released when it ends.

    Cancellation points and waits need no change for scopes: @ref qore_check_cancel(),
    @ref qore_cancellable_poll(), @ref QoreCancelWakeupHelper and \c QoreCondition::waitWithInterrupt() raise and
    wake for the request of a scope as for any other request.

    @param timeout_ms the deadline in milliseconds from now; 0 for a scope that is requested at once; a negative value
    for a scope without a deadline
    @param reason the reason given in the exception, or nullptr
    @param xsink for \c CANCELLATION-SCOPE-ERROR (the thread is not registered with %Qore, it already has 1024 active
    scopes, or the deadline cannot be scheduled) or \c SANDBOX-MEMORY-LIMIT (the memory of the scope exceeds the
    memory limit of the sandbox call that creates it); must not be nullptr

    A scope that the code of a sandboxed %Program creates is released when the call into that %Program returns; the
    reason and the ID of a scope are given only where the code of the %Program that created it runs.

    @return the scope, with one reference for the caller, or nullptr if an exception has been raised; leave it with
    @ref qore_cancel_scope_leave() (or use @ref QoreCancelScopeHelper)

    @since %Qore 3.0
*/
DLLEXPORT qore_cancel_scope* qore_cancel_scope_enter(int64 timeout_ms, const char* reason, ExceptionSink* xsink);

//! Leaves a cancellation scope: releases it and drops the caller's reference
/** Releases the scope (it delivers nothing from now on) and dereferences it.  Never throws, allocates nothing and
    is not a cancellation point, so it may be called while an exception is being raised, in destructors and in
    cleanup code.  Must be called by the thread that created the scope; called by another thread it releases the
    scope as well, which its thread then drops from its list at its next cancellation check.

    @param scope the scope; may be nullptr

    @since %Qore 3.0
*/
DLLEXPORT void qore_cancel_scope_leave(qore_cancel_scope* scope);

//! Requests a cancellation scope; may be called from any thread
/** A thread other than the owner must hold a reference to the scope for the call (@ref qore_cancel_scope_ref()),
    since the owner can leave the scope at any time; for the same reason, QoreCancelScopeHelper::cancel() may only be
    called by the owner

    @param scope the scope; may be nullptr
    @param reason the reason of the request, or nullptr for the scope's own reason

    @return true if this call made the request; false if the scope had already been requested (the first request
    wins: it alone sets the reason), or if it has been released

    @since %Qore 3.0
*/
DLLEXPORT bool qore_cancel_scope_cancel(qore_cancel_scope* scope, const char* reason = nullptr);

//! Adds a reference to a cancellation scope
/** @since %Qore 3.0
*/
DLLEXPORT void qore_cancel_scope_ref(qore_cancel_scope* scope);

//! Drops a reference to a cancellation scope; the last reference releases and frees it
/** @since %Qore 3.0
*/
DLLEXPORT void qore_cancel_scope_deref(qore_cancel_scope* scope);

//! Returns true once the cancellation scope has been requested (by its deadline or qore_cancel_scope_cancel())
/** @since %Qore 3.0
*/
DLLEXPORT bool qore_cancel_scope_is_requested(const qore_cancel_scope* scope);

//! Returns the process-unique ID of a cancellation scope, which is the \c scope_id of its \c THREAD-CANCELLED
//! exceptions, or 0 for nullptr
/** @since %Qore 3.0
*/
DLLEXPORT int64 qore_cancel_scope_get_id(const qore_cancel_scope* scope);

//! Returns true if the top exception of the sink is the \c THREAD-CANCELLED exception of the scope's own request
/** Code that handles its own deadline checks this before it handles the exception: any other exception, including
    a \c THREAD-CANCELLED exception for another request, is not its own and is passed on.

    @since %Qore 3.0
*/
DLLEXPORT bool qore_cancel_scope_owns_exception(const qore_cancel_scope* scope, const ExceptionSink& xsink);

//! Creates a cancellation scope for the lifetime of the object
/** Exception-safe RAII wrapper for @ref qore_cancel_scope_enter() / @ref qore_cancel_scope_leave().

    @code{.cpp}
// bounds the exchange to 5 s; a request of any other requester is passed on to the caller
{
    QoreCancelScopeHelper scope(5000, "broker exchange", xsink);
    if (*xsink) {
        return -1;
    }
    if (exchange(xsink)) {
        if (scope.ownsException(*xsink)) {
            // withdraw our own request first: until then every cancellation point raises it again
            scope.leave();
            xsink->clear();
            return xsink->raiseException("BROKER-TIMEOUT", "the broker did not answer in 5 s");
        }
        return -1;
    }
}
    @endcode

    @since %Qore 3.0
*/
class QoreCancelScopeHelper {
public:
    DLLLOCAL QoreCancelScopeHelper(int64 timeout_ms, const char* reason, ExceptionSink* xsink)
            : scope(qore_cancel_scope_enter(timeout_ms, reason, xsink)) {
    }

    DLLLOCAL ~QoreCancelScopeHelper() {
        leave();
    }

    //! Leaves the scope now; idempotent
    DLLLOCAL void leave() {
        if (scope) {
            qore_cancel_scope_leave(scope);
            scope = nullptr;
        }
    }

    //! Returns the scope, or nullptr if it could not be created or has been left
    DLLLOCAL qore_cancel_scope* get() const {
        return scope;
    }

    //! Requests the scope (see @ref qore_cancel_scope_cancel()); only for the owner thread
    DLLLOCAL bool cancel(const char* reason = nullptr) {
        return qore_cancel_scope_cancel(scope, reason);
    }

    //! Returns true if the top exception of the sink is the scope's own request (see
    //! @ref qore_cancel_scope_owns_exception())
    DLLLOCAL bool ownsException(const ExceptionSink& xsink) const {
        return qore_cancel_scope_owns_exception(scope, xsink);
    }

    DLLLOCAL QoreCancelScopeHelper(const QoreCancelScopeHelper&) = delete;
    DLLLOCAL QoreCancelScopeHelper& operator=(const QoreCancelScopeHelper&) = delete;

private:
    qore_cancel_scope* scope;
};

struct pollfd;

//! returned by qore_cancellable_poll() when an exception has been raised on the exception sink
/** Normally \c THREAD-CANCELLED or \c PROGRAM-INTERRUPTED; see qore_cancellable_poll()

    @since %Qore 3.0
*/
#define QORE_POLL_CANCELLED -2

//! Waits like poll(2) for events on the given descriptors or until the current thread is cancelled
/** The thread's cancellation wakeup channel is polled with the caller's descriptors, and a cancellation request
    (@ref qore_cancel_thread()) or program interrupt (\c SandboxManager::requestInterrupt()) signals it, so the wait
    ends as soon as one is made — also when it is made just before the wait starts — without any periodic timeout.
    Use this instead of polling with @ref QORE_IO_POLL_INTERVAL_MS slices.

    @param fds the descriptors to poll; their \c revents members are set when the call returns a positive value
    @param nfds the number of descriptors in \a fds; may be 0 for a cancellable sleep
    @param timeout_ms the timeout in milliseconds; negative for no timeout, 0 to check without waiting
    @param xsink the exception sink for the cancellation exception; must not be nullptr
    @param operation the operation named in the cancellation exception

    @return
    - > 0: the number of descriptors in \a fds with events
    - 0: the timeout expired
    - -1: poll(2) failed; \c errno is set and no exception has been raised (\c EINTR is handled internally: the wait
      resumes for the rest of the timeout)
    - @ref QORE_POLL_CANCELLED "QORE_POLL_CANCELLED": an exception has been raised: \c THREAD-CANCELLED, \c PROGRAM-INTERRUPTED, or
      \c THREAD-ERROR if the wakeup channel could not be created (for example because no descriptors are left)

    While cancellation is deferred (@ref qore_push_cancel_deferral()), and on a thread that is not registered with
    %Qore, nothing can be delivered and the call is a plain poll(2).  On platforms without poll(2) it returns -1
    with \c errno set to \c ENOSYS.

    @code{.cpp}
struct pollfd pfd = {sock, POLLIN, 0};
int rc = qore_cancellable_poll(&pfd, 1, timeout_ms, xsink, "reading the response");
if (rc == QORE_POLL_CANCELLED) {
    return -1;  // THREAD-CANCELLED or PROGRAM-INTERRUPTED raised
}
if (rc < 0) {
    return xsink->raiseErrnoException("MY-ERROR", errno, "poll() failed");
}
if (!rc) {
    return xsink->raiseException("MY-TIMEOUT", "timed out");
}
// read from sock
    @endcode

    @since %Qore 3.0
*/
DLLEXPORT int qore_cancellable_poll(struct pollfd* fds, unsigned nfds, int timeout_ms, ExceptionSink* xsink,
        const char* operation = "poll");

#ifndef _Q_WINDOWS
//! returned by qore_cancellable_openat() when an exception has been raised on the exception sink
/** @since %Qore 3.0
*/
#define QORE_OPEN_CANCELLED -2

//! Opens a file like openat(2); the wait for the partner of a named pipe ends when the current thread is cancelled
/** An open of a named pipe (FIFO) without \c O_NONBLOCK waits until another process or thread opens its other end.  A
    cancellation request (@ref qore_cancel_thread()), a program interrupt (\c SandboxManager::requestInterrupt()) or a
    sandbox limit ends this wait at once, also when it is made just before it starts; no file is created then.  Any
    other open is that of openat(2): a request that is pending does not refuse it.  A request that is made in the
    instant of such an open can end it with the exception if an exception sink is given; without one, the file is
    opened.

    @param dirfd the directory that a relative \a path starts from (ex: that of a pinned path), or \c AT_FDCWD
    @param path the file
    @param flags the flags of open(2); \c O_CLOEXEC is added
    @param mode the mode of a file created
    @param xsink the exception sink for the cancellation exception; with nullptr, a request makes the open of a
    named pipe fail with \c errno set to \c ECANCELED, and the next cancellation point of the thread raises the
    exception
    @param operation the operation named in the cancellation exception

    @return
    - >= 0: the descriptor
    - -1: the open failed; \c errno is set and no exception has been raised (\c EINTR is handled internally)
    - @ref QORE_OPEN_CANCELLED "QORE_OPEN_CANCELLED": an exception has been raised (\c THREAD-CANCELLED,
      \c PROGRAM-INTERRUPTED or that of the limit)

    The wait cannot be ended while cancellation is deferred (@ref qore_push_cancel_deferral()), on a thread that is not
    registered with %Qore, and in a process where the signal used for it is not available: if signal handling is
    disabled (@ref QLO_DISABLE_SIGNAL_HANDLING) and the application has not called
    @ref qore_enable_open_cancellation().

    @note \c EINTR can be reported by a network or FUSE file system after a file has been created; with \c O_CREAT and
    \c O_EXCL the call can then fail with \c EEXIST

    @since %Qore 3.0
*/
DLLEXPORT int qore_cancellable_openat(int dirfd, const char* path, int flags, int mode, ExceptionSink* xsink,
        const char* operation = "open");
#endif

//! Allows the library to use one signal to end a blocked open of a named pipe, if its signal handling is disabled
/** Only for applications that initialize the library with @ref QLO_DISABLE_SIGNAL_HANDLING: without this call, neither
    a cancellation nor a time limit ends the wait of a thread that opens a named pipe without a partner.  With signal
    handling enabled, the library does this itself.

    To be called once after \c qore_init().  A handler is set for one signal that has its default disposition: on Linux
    the first real-time signal from \c SIGRTMIN + 2 on, on other platforms \c SIGURG.  The signal is sent only to a
    thread that is opening a file; the thread's signal mask is only changed for the time of the open.  The handler is
    removed by \c qore_cleanup().

    @return true if the signal is available

    @since %Qore 3.0
*/
DLLEXPORT bool qore_enable_open_cancellation();

//! returned by qore_cancel_wakeup_register() when there is no wakeup descriptor to watch
/** The current thread is not registered with %Qore, so it cannot be cancelled, or the platform has no wakeup
    channel; the caller waits without the descriptor.

    @since %Qore 3.0
*/
#define QORE_CANCEL_WAKEUP_NONE -2

//! Registers the current thread's cancellation wakeup descriptor for a wait made by the caller's own event loop
/** For libraries with their own event loop (epoll, kqueue, select, a library-specific poll): the descriptor
    returned becomes readable when cancellation is requested for the thread or its %Program is interrupted, so
    the caller adds it to its wait, for readability only.

    Protocol:
    -# call this before the wait; it checks for a request after registering, so a request made at any point
       after this call wakes the wait, and one made before it is raised here
    -# add the descriptor to the wait for readability (\c POLLIN, \c EPOLLIN, \c EVFILT_READ, a select() read
       set); never read, write or close it
    -# when the descriptor is readable, call @ref qore_cancel_wakeup_check(): it raises the request and returns
       -1, or, if no request is to be delivered (it was out of the thread's scope and has been dropped, or a
       program interrupt was cleared), it returns 0 and the descriptor is no longer readable: continue waiting
    -# after the wait, whatever ended it, call @ref qore_cancel_wakeup_unregister() exactly once for each
       successful call to this function (use @ref QoreCancelWakeupHelper)

    Registrations nest on the same thread (the descriptor is the same), and @ref qore_cancellable_poll() can be
    called while one is active.  While cancellation is deferred the descriptor can become readable, but
    @ref qore_cancel_wakeup_check() then returns 0.

    In a child process created with \c fork() while a registration is active, the registration of the forking thread
    goes on with a wakeup channel of the child's own on the same descriptor number, which is readable once, so that
    the child checks; a request in one process never wakes the other.  An \c epoll set inherited from the parent
    still watches the parent's channel: a child that goes on waiting must create a set of its own.  If the channel
    cannot be created, the next call for the registration in the child tries again and raises \c THREAD-ERROR if that
    fails; until then no request wakes a wait on the descriptor, so a loop that goes on in the child must call
    @ref qore_cancel_wakeup_check() once after the \c fork().

    @param xsink the exception sink for the cancellation exception
    @param operation the operation named in the cancellation exception

    @return the descriptor to watch; @ref QORE_CANCEL_WAKEUP_NONE if there is none (do not call
    @ref qore_cancel_wakeup_unregister()); or -1 if an exception has been raised (\c THREAD-CANCELLED or
    \c PROGRAM-INTERRUPTED for a request made before the call, or \c THREAD-ERROR if the wakeup channel could not
    be created; do not call @ref qore_cancel_wakeup_unregister())

    @since %Qore 3.0
*/
DLLEXPORT int qore_cancel_wakeup_register(ExceptionSink* xsink, const char* operation = "wait");

//! Called when the descriptor from qore_cancel_wakeup_register() is readable
/** Clears the descriptor's readiness and then checks for a request, so a request made at any time is either
    raised here or makes the descriptor readable again.

    @param xsink the exception sink for the cancellation exception
    @param operation the operation named in the cancellation exception

    @return -1 if \c THREAD-CANCELLED or \c PROGRAM-INTERRUPTED has been raised, or \c THREAD-ERROR in a child
    process that has no wakeup channel of its own (end the wait), 0 if there is nothing to deliver (continue waiting)

    @since %Qore 3.0
*/
DLLEXPORT int qore_cancel_wakeup_check(ExceptionSink* xsink, const char* operation = "wait");

//! Ends a registration made with qore_cancel_wakeup_register()
/** After the outermost registration of the thread has ended, no request can make the descriptor readable, and it is
    left without pending readiness for the thread's next wait.

    @since %Qore 3.0
*/
DLLEXPORT void qore_cancel_wakeup_unregister();

//! Registers the current thread's cancellation wakeup descriptor for the lifetime of the object
/** Exception-safe RAII wrapper for @ref qore_cancel_wakeup_register() / @ref qore_cancel_wakeup_unregister().

    @code{.cpp}
QoreCancelWakeupHelper cwh(xsink, "waiting for the broker");
if (*xsink) {
    return -1;
}
// cwh.fd() is QORE_CANCEL_WAKEUP_NONE if there is nothing to watch
my_loop_add_read_watch(loop, cwh.fd());
while (true) {
    int fd = my_loop_wait(loop, timeout_ms);
    if (fd == cwh.fd()) {
        if (qore_cancel_wakeup_check(xsink, "waiting for the broker")) {
            return -1;
        }
        continue;
    }
    // handle the event
}
    @endcode

    @since %Qore 3.0
*/
class QoreCancelWakeupHelper {
public:
    DLLLOCAL QoreCancelWakeupHelper(ExceptionSink* xsink, const char* operation = "wait")
            : wake_fd(qore_cancel_wakeup_register(xsink, operation)) {
    }

    DLLLOCAL ~QoreCancelWakeupHelper() {
        if (wake_fd >= 0) {
            qore_cancel_wakeup_unregister();
        }
    }

    //! Returns the descriptor to watch for readability, QORE_CANCEL_WAKEUP_NONE, or -1 if an exception was raised
    DLLLOCAL int fd() const {
        return wake_fd;
    }

    DLLLOCAL QoreCancelWakeupHelper(const QoreCancelWakeupHelper&) = delete;
    DLLLOCAL QoreCancelWakeupHelper& operator=(const QoreCancelWakeupHelper&) = delete;

private:
    int wake_fd;
};

//! Makes the current thread quiescent for the retirement of types while it blocks in a wait made for the program
/** %Qore frees the class, hashdecl and enum declarations of a deleted Program only once every thread that runs %Qore
    code has passed a quiescent point after they were retired: a point where it holds nothing that it read from them.
    The blocking waits of %Qore's builtins (\c Queue::get(), \c Condition::wait(), \c sleep(), socket and file I/O, ...)
    are such points; a blocking wait of a binary module is one only if it is made with this helper.  A thread that
    blocks in a module's wait without it holds back the free of every declaration retired after it entered %Qore code
    for as long as it blocks: a server thread that waits for messages for the life of the process keeps them all.

    Make the helper around the blocking call itself (a \c poll(), a condition wait, a blocking receive), in the thread
    that waits, and destroy it when the call returns.  Between its construction and its destruction the thread must:
    - not dereference, discard or release any %Qore value: the last reference to an object runs its destructor, which
      can run %Qore code;
    - not check, convert or create a value of a non-builtin type (a class, hashdecl or enum of a Program, or a
      container type built on one, such as \c list<MyClass>);
    - make no %Qore call of any kind: no callback, call reference or method evaluation;
    - raise no exception: an exception is raised in the \c ExceptionSink after the helper's scope (see the example).
      (%Qore's own cancellable waits raise inside their scope only the exceptions of a fixed, reviewed set of calls: a
      thread cancellation, a program interrupt or sandbox limit, a failure to make the wakeup channel, and
      out-of-memory, built from builtin-typed values and running no %Qore code; a module's own exception code cannot be vouched for in the same way, so the rule for a module is the
      stricter one.)

    The predicate of a condition wait with a predicate (<tt>cv.wait(lock, pred)</tt>) runs inside the scope, so it must
    not touch %Qore data either.

    Values that the thread holds by reference stay valid: an object references its class, and a value of a container
    type references its type.  A \c const QoreTypeInfo*, \c const QoreClass* or \c const TypedHashDecl* that the
    thread read before the wait and uses after it must be kept by a value that it holds, by a reference to its
    Program, or by a QoreExternalTypeDeclRefs object.

    The helper:
    - is made on the stack only (it cannot be allocated with \c new), and is destroyed in the thread that made it;
    - can be nested, with itself and with %Qore's own waits: an inner helper changes nothing, and the outermost one ends
      the quiescence;
    - changes nothing in a thread that %Qore does not know, in a thread outside %Qore code (a registered foreign thread
      outside an entry) or in a frame that holds a type read at run time that must stay valid across the wait (such
      as a call with inferred type arguments): the wait is then not a quiescent point, which is safe;
    - must not span q_register_foreign_thread() or q_deregister_foreign_thread() (debug builds assert; a release
      build leaves such a scope without touching the thread data that the deregistration freed);
    - frees the retired declarations that it can when it is destroyed, under the same conditions as %Qore's own waits:
      with the locks that the waiting code holds; the free runs no %Qore or module code and takes only the locks of
      the type system;
    - leaves \c errno as the blocking call set it, so that it can be read after the scope.

    Debug builds of %Qore assert that no %Qore code is entered while the thread is in a quiescent wait.

    @par Example:
    @code{.cpp}
QoreCancelWakeupHelper cwh(xsink, "waiting for the broker");
if (*xsink) {
    return -1;
}
int rc;
{
    // a quiescent wait: the thread touches no Qore data until it returns
    QoreQuiescentWaitHelper qwh;
    rc = my_broker_poll(broker, cwh.fd(), timeout_ms);
}
// any exception is raised after the quiescent wait
if (rc == MY_BROKER_WAKEUP && qore_cancel_wakeup_check(xsink, "waiting for the broker")) {
    return -1;
}
    @endcode

    A module built with this helper needs a %Qore library that has it: modules are loaded with lazy symbol binding, so
    one built with @ref _QORE_HAS_QUIESCENT_WAIT_HELPER loads into an earlier library with the same module API, and
    with lazy binding the dynamic linker ends the whole process with a symbol lookup error at the first call of the
    helper's constructor (the load itself fails only with immediate binding, <tt>RTLD_NOW</tt> or <tt>-z now</tt>).

    @see _QORE_HAS_QUIESCENT_WAIT_HELPER

    @since %Qore 3.0
*/
class QoreQuiescentWaitHelper {
public:
    //! Makes the current thread quiescent until the helper is destroyed (see the class description)
    DLLEXPORT QoreQuiescentWaitHelper() noexcept;

    //! The helper is made on the stack only
    void* operator new(size_t) = delete;
    void* operator new[](size_t) = delete;

    //! Ends the quiescence and frees the retired declarations that can be freed
    DLLEXPORT ~QoreQuiescentWaitHelper() noexcept;

    QoreQuiescentWaitHelper(const QoreQuiescentWaitHelper&) = delete;
    QoreQuiescentWaitHelper& operator=(const QoreQuiescentWaitHelper&) = delete;

private:
    //! the state of the wait (internal)
    void* priv;
};

//! Defers cancellation and program-interrupt delivery on the current thread
/** Use this to run a short cleanup critical section — acquire a lock, release ownership, signal
    waiters, unlock — that must complete even though the thread has already been cancelled or its
    %Program has been interrupted.  Without it, the cleanup's own lock acquisition is a cancellation
    point and raises \c THREAD-CANCELLED before the ownership is released, so the ownership is
    leaked and later waiters block forever.

    While a deferral is active, @ref qore_check_cancel() reports "not cancelled" without altering
    the pending request: the flag, its reason, and its scope survive untouched, so the first
    cancellation point after the deferral ends raises the exception with the original diagnostics.
    This is what distinguishes deferral from qore_clear_thread_cancel(), which discards the request
    irrecoverably — a thread cannot re-cancel itself.

    Deferrals nest; each successful call must be matched by exactly one call to
    @ref qore_pop_cancel_deferral().  Use @ref QoreCancelDeferralHelper for exception safety.

    @warning the scope must be bounded and must not block on anything that can only be released by
    a thread that is itself waiting for this thread: a cancellation request cannot break a deadlock
    inside a deferral scope.  Never wrap remote I/O or an unbounded wait in a deferral.

    @return 0 if the deferral was pushed, -1 if the current thread has no thread data (in which case
    @ref qore_pop_cancel_deferral() must not be called)

    @since %Qore 3.0

    @see QoreCancelDeferralHelper
*/
DLLEXPORT int qore_push_cancel_deferral();

//! Pops a cancellation deferral pushed with @ref qore_push_cancel_deferral()
/** @since %Qore 3.0
*/
DLLEXPORT void qore_pop_cancel_deferral();

//! Returns true if a cancellation deferral pushed with @ref qore_push_cancel_deferral() is active on this thread
/** Allows blocking primitives to wait without registering for a cancellation wakeup, since no cancellation can be
    delivered while such a deferral is active.

    Only the explicit deferral is reported: not the deferral in effect while the destructor of a trusted class runs,
    in which a sandbox limit can still be delivered, so waits must stay registered for its wakeup.  Code of a
    sandboxed %Program never runs with a deferral active: entering it suspends the deferral until it returns.

    @since %Qore 3.0
*/
DLLEXPORT bool qore_is_cancel_deferred();

//! Defers cancellation delivery on the current thread for the lifetime of the object
/** Exception-safe RAII wrapper for @ref qore_push_cancel_deferral() /
    @ref qore_pop_cancel_deferral().

    @code{.cpp}
// release ownership even if this thread has already been cancelled
{
    QoreCancelDeferralHelper cdh;
    AutoLocker al(lck);
    owners.erase(id);
    cond.broadcast();
}
// the pending cancellation is raised again at the next cancellation point here
    @endcode

    @since %Qore 3.0
*/
class QoreCancelDeferralHelper {
public:
    DLLLOCAL QoreCancelDeferralHelper() : active(!qore_push_cancel_deferral()) {
    }

    DLLLOCAL ~QoreCancelDeferralHelper() {
        if (active) {
            qore_pop_cancel_deferral();
        }
    }

    DLLLOCAL QoreCancelDeferralHelper(const QoreCancelDeferralHelper&) = delete;
    DLLLOCAL QoreCancelDeferralHelper& operator=(const QoreCancelDeferralHelper&) = delete;

private:
    bool active;
};

///@}

#endif  // ifndef _QORE_THREAD_H
