/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
  ql_debug.h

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

#ifndef QORE_LIB_DEBUG_H

#define QORE_LIB_DEBUG_H

#include "qore/QoreThreadLock.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <map>
#include <vector>
#ifndef _Q_WINDOWS
#include <sys/types.h>
#endif

class ResolvedCallReferenceNode;
class ExceptionSink;

DLLLOCAL void init_debug_functions(QoreNamespace& qns);

//! Holds the lock that protects the error or another value recorded by a poll operation, for a read of it
/** In debug builds, a read that finds the lock taken calls the "error-read" hold point
    (QoreDbgHttpHoldPoint::ErrorRead), or "value-read" (QoreDbgHttpHoldPoint::ValueRead) for another value, before
    it waits for the lock: a test that holds the thread recording it in its critical section ("error-record" or
    "value-record") is then released only by a read that waits for it (issue #6428); the hold points can be armed
    for one operation, which is identified by its Qore object
*/
class QoreRecordedValueReadLocker {
public:
    //! takes the lock
    /** @param lck the lock
        @param target the Qore object of the operation, which identifies it for the hold points
        @param value false for a read of the error, true for a read of another value
    */
    DLLLOCAL QoreRecordedValueReadLocker(QoreThreadLock& lck, const void* target, bool value = false);

    DLLLOCAL ~QoreRecordedValueReadLocker() {
        lck.unlock();
    }

private:
    QoreThreadLock& lck;
};

class AbstractQoreFunctionVariant;
class AbstractSmartLock;
class QoreProgram;

#ifdef DEBUG
//! a QCF_NO_DOMAIN_THROW violation aborts the process (the default)
#define QORE_FLAG_VIOLATION_ABORT   0
//! a QCF_NO_DOMAIN_THROW violation is only counted
/** Tests select this so that they can drive a deliberately-lying variant and assert that the check
    fired, instead of having the process abort out from under them.
 */
#define QORE_FLAG_VIOLATION_RECORD  1

//! selects how a detected code flag violation is reported
/** The mode and the counter are both process-global, not per-thread: a test that switches to
    QORE_FLAG_VIOLATION_RECORD suppresses the abort for every thread for as long as it is set, and a
    violation on any thread moves the same counter.  That is a deliberate trade for testability -
    the check runs in ~CodeEvaluationHelper(), which has no natural place to hang per-thread state -
    so a caller that reads the counter as a delta should not have other threads running code under
    test at the same time.
 */
DLLLOCAL void qore_set_flag_violation_mode(int mode);

//! returns the number of code flag violations detected since process start
DLLLOCAL int64 qore_get_flag_violations();

//! reports a variant that raised an exception after declaring QCF_NO_DOMAIN_THROW (from ~CodeEvaluationHelper() and
//! ~QoreBuiltinCallFrame())
DLLLOCAL void qore_report_flag_violation(const AbstractQoreFunctionVariant* variant, ExceptionSink* xsink,
        const char* name);

//! returns the number of the calls of builtin pseudo-methods without arguments made without CodeEvaluationHelper
//! (NormalMethodFunction::evalPseudoMethodNoArgs(), qore#7936)
DLLLOCAL int64 qore_dbg_pseudo_no_args_calls();

//! returns whether NormalMethodFunction::initPseudoNoArgsCall() marks each method of builtin classes made for the
//! check, by method name (qore#7936)
DLLLOCAL QoreHashNode* qore_dbg_pseudo_no_args_eligibility();

//! calls the pseudo-method \a method of \a v without arguments with a call site, the mark of a call reference's call
//! and \a caller as the Program of a callback's caller pending, by the ordinary path if \a ordinary, in the \a state
//! of the thread: \c "" (none), \c "closed-stack" (the stack closed), \c "pending-exception" (an exception raised
//! before the call), \c "pending-entry" (a Program entry of a dynamic method lookup of \a caller pending) or
//! \c "foreign-call-ref" (the call reference's call marked as one that library code makes for a reference that other
//! code created, inside an outer foreign call reference frame) or \c "foreign-closed-stack" (both the mark and the
//! closed stack); returns which of them the call took, whether it took the path without CodeEvaluationHelper,
//! whether it entered a foreign call reference frame and restored the previous one, its value and the error in the
//! sink after the call (qore#7936)
DLLLOCAL QoreHashNode* qore_dbg_pseudo_no_args_handoffs(const QoreValue v, const char* method, bool ordinary,
        const char* state, const QoreProgram* caller, ExceptionSink* xsink);

//! returns the number of foreign call reference frames that the thread entered
//! (qore_enter_foreign_call_reference_frame(), qore#9135, qore#9172)
DLLLOCAL int64 qore_dbg_foreign_call_reference_frames();

//! returns the thread's current foreign call reference frame
DLLLOCAL const QoreStackLocation* qore_dbg_foreign_call_reference_frame();

#ifdef QORE_MANAGE_STACK
//! closes the stack of the thread: its next stack check fails; returns the limit for qore_dbg_restore_stack()
DLLLOCAL size_t qore_dbg_close_stack();
//! restores the stack limit that qore_dbg_close_stack() returned
DLLLOCAL void qore_dbg_restore_stack(size_t limit);
//! returns the number of bytes from the start of the thread's stack to the stack limit in force, or 0 without one
DLLLOCAL size_t qore_dbg_stack_limit();
#endif

//! called by ConstantEntry::setRuntimeValue() at the point where a thread copying the entry can run
//! concurrently with the store; set by dbg_hold_constant_store()
typedef void (*qore_dbg_constant_store_hook_t)(const char* name);
DLLLOCAL extern std::atomic<qore_dbg_constant_store_hook_t> qore_dbg_constant_store_hook;

//! called by Http2Session::cleanupStreamInputStreams() and QuicSession::cleanupStreamInputStreams()
//! after detaching stream_input_streams_ and before releasing recorded TID ownership (qore#9115);
//! set by dbg_hold_stream_cleanup()
typedef void (*qore_dbg_stream_cleanup_hold_hook_t)(const char* kind);
DLLLOCAL extern std::atomic<qore_dbg_stream_cleanup_hold_hook_t> qore_dbg_stream_cleanup_hold_hook;

//! called by qore_object_private::customDeref() when a dereference of an object that has a collection decision to
//! make has taken its count, before it decides; called with no lock held; set by dbg_hold_deref_decide()
typedef void (*qore_dbg_deref_decide_hook_t)(const char* class_name);
DLLLOCAL extern std::atomic<qore_dbg_deref_decide_hook_t> qore_dbg_deref_decide_hook;

//! called by qore_object_private::customDeref() when a dereference that has a collection decision to make holds the
//! object's rsection, before it reads the object's recursive set; called with the rsection held; set by
//! dbg_hold_deref_rsection()
typedef void (*qore_dbg_deref_rsection_hook_t)(const char* class_name);
DLLLOCAL extern std::atomic<qore_dbg_deref_rsection_hook_t> qore_dbg_deref_rsection_hook;

//! called by qore_object_private::customDeref() when a dereference has marked the object as being destroyed and
//! released the object's lock, before the dereference completes and deletes the object; called with no lock held;
//! set by dbg_hold_deref_marked()
typedef void (*qore_dbg_deref_marked_hook_t)(const char* class_name);
DLLLOCAL extern std::atomic<qore_dbg_deref_marked_hook_t> qore_dbg_deref_marked_hook;

//! called by qore_object_private::customDeref() when the dereference that marked the object as being destroyed has
//! completed (RObject::derefDone()), before the deletion starts; called with no lock held; set by
//! dbg_hold_deref_delete()
typedef void (*qore_dbg_deref_delete_hook_t)(const char* class_name);
DLLLOCAL extern std::atomic<qore_dbg_deref_delete_hook_t> qore_dbg_deref_delete_hook;

//! called by qore_object_private::customDeref() when a dereference has released the last reference to the object
//! and has no collection to decide, before it takes the object's lock to delete it or hand its deletion off; called
//! with no lock held; set by dbg_hold_deref_last()
typedef void (*qore_dbg_deref_last_hook_t)(const char* class_name);
DLLLOCAL extern std::atomic<qore_dbg_deref_last_hook_t> qore_dbg_deref_last_hook;

//! called by the Program methods that take over their own object (Program::loadApplyToUserModule() and the related
//! methods) at \a phase 0, after the call setup and before the private data is removed from the object, and at
//! \a phase 1, once it is removed and before the module is loaded, and by qore_take_module_container() at \a phase 2,
//! after the binding of the arguments and before the private data is taken from the object; called with no lock
//! held; set by dbg_hold_program_take_over()
typedef void (*qore_dbg_program_take_over_hook_t)(QoreObject& obj, int phase);
DLLLOCAL extern std::atomic<qore_dbg_program_take_over_hook_t> qore_dbg_program_take_over_hook;

//! called by QoreListNode::derefImpl() and QoreHashNode::derefImpl() when the free of a list or hash that has weak
//! holders starts, before its entries are freed; called with no lock held; \a type_name is "list" or "hash"; set by
//! dbg_hold_container_free() (qore#7198)
typedef void (*qore_dbg_container_free_hook_t)(const char* type_name);
DLLLOCAL extern std::atomic<qore_dbg_container_free_hook_t> qore_dbg_container_free_hook;

//! called by WeakHashReferenceNode::lock() with the reference that it took to the hash, before the caller reads it, so
//! that this reference can become the last one; called with no lock held; \a type_name is "hash"; set by
//! dbg_hold_weak_hash_read()
typedef void (*qore_dbg_weak_hash_read_hook_t)(const char* type_name);
DLLLOCAL extern std::atomic<qore_dbg_weak_hash_read_hook_t> qore_dbg_weak_hash_read_hook;

//! called by LValueHelper::pinWeakSource() with the lvalue locked when the source of a weak assignment, a list or a
//! hash, is about to be copied (\a type_name "list" or "hash"), or when it was found designated by weak references
//! made from a variable, before the weak reference to it is made ("designated list" or "designated hash", also by
//! qore_ir_unique_container() for a local variable that keeps its IR storage), or when it was found held by the
//! variable alone, before it is pinned ("unique list" or "unique hash") and before it is marked as designated
//! ("designating list" or "designating hash", by
//! qore_weak_source_close() and qore_weak_source_designate_copy()); set by dbg_hold_weak_source_copy() (qore#9615)
typedef void (*qore_dbg_weak_source_copy_hook_t)(const char* type_name);
DLLLOCAL extern std::atomic<qore_dbg_weak_source_copy_hook_t> qore_dbg_weak_source_copy_hook;

//! called with the lock of the changes through weak references held by a change that the owner of a registered
//! container makes in place ("member", LValueHelper::lockMemberChange()), and by any removal with the lock held after
//! it read the reference count of the container ("list" or "hash"); also called without the lock before a container of a
//! registered graph is copied for a change through a weak reference ("copy"); set by dbg_hold_locked_change()
DLLLOCAL extern std::atomic<qore_dbg_weak_source_copy_hook_t> qore_dbg_locked_change_hook;

class qore_hash_private;
//! called by qore_hash_private::dbgReleaseStep() at each step of the release of a hash (at the start of
//! qore_hash_private::freeMembers() and of each qore_hash_private::freeNextMember() call), while the hash is marked as
//! being released; set by dbg_hash_access_during_release() (qore#7569)
typedef void (*qore_dbg_hash_release_step_hook_t)(qore_hash_private* h);
DLLLOCAL extern std::atomic<qore_dbg_hash_release_step_hook_t> qore_dbg_hash_release_step_hook;

//! called by qore_hash_private::dbgAccess() at each access to the members of a hash; set by dbg_watch_container()
typedef void (*qore_dbg_hash_access_hook_t)(const qore_hash_private* h);
DLLLOCAL extern std::atomic<qore_dbg_hash_access_hook_t> qore_dbg_hash_access_hook;

//! called by qore_object_private::customDeref() when a dereference has decided to collect the object as part of a
//! recursive set, before it takes the object's lock to start deleting it; set by dbg_hold_deref_collect()
typedef void (*qore_dbg_deref_collect_hook_t)(const char* class_name);
DLLLOCAL extern std::atomic<qore_dbg_deref_collect_hook_t> qore_dbg_deref_collect_hook;

//! called by RObject::derefDone() when a thread starts waiting for other threads' dereferences of the object to
//! finish; called with the object's rlck held, so it must not block; set by dbg_deref_wait_notify(); the name is
//! that of RObject::dbgHookName(): an object's class name, or a closure-bound variable's own name
typedef void (*qore_dbg_deref_wait_hook_t)(const char* name);
DLLLOCAL extern std::atomic<qore_dbg_deref_wait_hook_t> qore_dbg_deref_wait_hook;

//! called right before a read or write of a descriptor waits for it: by qore_fd_wait_ready() after a read or write
//! returned EAGAIN (a File, or standard output or standard error written by print(), printf() or an unhandled
//! exception), and by the waits of a File for data with a timeout other than 0; called in the waiting thread, which
//! can hold the File's lock, so it must not block; set by dbg_fd_wait_notify()
typedef void (*qore_dbg_fd_wait_hook_t)(int fd);
DLLLOCAL extern std::atomic<qore_dbg_fd_wait_hook_t> qore_dbg_fd_wait_hook;

//! called by qore_dbg_file_read_wait(), qore_dbg_file_read_no_data() and qore_dbg_file_read_end() only: right before
//! a read of a File waits for its descriptor (after a wait for a named pipe has been registered on Darwin; see
//! qore_fifo_wait_register()), right after a read of a nonblocking descriptor found no data, and right after a read
//! of a named pipe returned the end, before the end is recorded, not by the other waits that qore_dbg_fd_wait()
//! reports; it can block the waiting thread, which can hold the File's lock; set by dbg_hold_fd_wait()
DLLLOCAL extern std::atomic<qore_dbg_fd_wait_hook_t> qore_dbg_fd_wait_hold_hook;

//! called by qore_dbg_file_read_start(): right before a read of lines, characters or binary integers of a File reads
//! its descriptor, after it noted the sequence of the ends of named pipes; it can block the reading thread, which holds
//! the File's lock; set by dbg_hold_file_read_start()
DLLLOCAL extern std::atomic<qore_dbg_fd_wait_hook_t> qore_dbg_file_read_start_hook;

//! called by a read of a File that waited for its descriptor and found it readable, right before the read, with the
//! File's lock held; set by dbg_hold_file_read_ready()
typedef void (*qore_dbg_file_read_ready_hook_t)(int fd);
DLLLOCAL extern std::atomic<qore_dbg_file_read_ready_hook_t> qore_dbg_file_read_ready_hook;

//! called by is_writable() right after it opened the file that it checks, or the probe file that it creates in the
//! directory that it checks, before it closes the descriptor; it can block the calling thread; set by
//! dbg_hold_is_writable_probe() (qore#8701)
DLLLOCAL extern std::atomic<qore_dbg_fd_wait_hook_t> qore_dbg_is_writable_probe_hook;

//! called by ClosureVarValue::deref() when a dereference of a closure-bound variable that has a collection decision
//! to make has taken its count, before it decides; called with no lock held; set by dbg_hold_closure_var_deref()
//! called by an LValueHelper whose lvalue was reached through a reference and holds an integer, before it releases
//! the lvalue's locks and leaves the Programs of the references
/** see dbg_hold_reference_lvalue(): a test holds the thread there, after it assigned the value through the reference
*/
typedef void (*qore_dbg_reference_lvalue_hook_t)(int64 value);
DLLLOCAL extern std::atomic<qore_dbg_reference_lvalue_hook_t> qore_dbg_reference_lvalue_hook;

//! called once a thread that runs code of another Program holds a Program for a call of its code, before the code
//! runs: by ProgramThreadCountContextHelper::set() once the thread is counted in the Program, and by
//! QoreNativeCallProgramPin::pin(); also by QoreReceiverCallerCreationScope once it holds the Program whose code
//! created a method reference, for the object that a builtin method creates; called with no lock held; set by
//! dbg_hold_program_entry()
typedef void (*qore_dbg_program_entry_hook_t)(QoreProgram* pgm);
DLLLOCAL extern std::atomic<qore_dbg_program_entry_hook_t> qore_dbg_program_entry_hook;

//! called by QoreProgramLookupEntry::enter() once a dynamic method lookup has entered a Program with its thread count,
//! before the lookup; called with no lock held; raises no exception; set by dbg_delete_program_at_lookup_entry(),
//! which deletes the Program there, so that the thread's release of the entry completes the deletion (qore#8207)
typedef void (*qore_dbg_lookup_entry_hook_t)(QoreProgram* pgm);
DLLLOCAL extern std::atomic<qore_dbg_lookup_entry_hook_t> qore_dbg_lookup_entry_hook;

//! called right before a thread takes a counted entry into another Program (ProgramThreadCountContextHelper::
//! setOtherProgram() before pp->incThreadCount(), and QoreNativeCallProgramPin::pinOther() before
//! pp->enterWithoutContext()); called with no lock held; set by dbg_hold_program_entry_before_count() (qore#8252)
DLLLOCAL extern std::atomic<qore_dbg_program_entry_hook_t> qore_dbg_program_entry_before_count_hook;

//! called by qore_program_private::fastEnter() once a thread has published the record of a fast entry into a Program,
//! before it checks whether new fast entries are closed; called with no lock held; set by
//! dbg_hold_fast_program_entry()
DLLLOCAL extern std::atomic<qore_dbg_program_entry_hook_t> qore_dbg_fast_entry_publish_hook;

//! makes the current thread take the locked entry into Programs (true) or the fast entry again (false); see
//! dbg_fast_program_entries()
DLLLOCAL void qore_dbg_set_fast_program_entries_disabled(bool disabled);

//! returns the number of entries of the current thread into Programs that took the locked path; see
//! dbg_program_locked_entries()
DLLLOCAL int64 qore_dbg_program_locked_entries();

//! called by the fast paths of native code that call a closure when they read the signature of the closure's code
//! (closureDirectArgsNeedNoBinding() in JITRuntime.cpp), with the Program of the code; set by dbg_hold_program_entry()
typedef void (*qore_dbg_program_code_read_hook_t)(const QoreProgram* pgm);
DLLLOCAL extern std::atomic<qore_dbg_program_code_read_hook_t> qore_dbg_program_code_read_hook;

//! called by qore_stop_module_uncounted_entries() when it waits for a thread to leave the Programs of the modules
//! that it entered without their thread counts; called with no lock held; set by
//! dbg_stop_module_uncounted_entries_async()
typedef void (*qore_dbg_module_uncounted_stop_wait_hook_t)();
DLLLOCAL extern std::atomic<qore_dbg_module_uncounted_stop_wait_hook_t> qore_dbg_module_uncounted_stop_wait_hook;

//! called by qore_removed_object_needs_scan() after it has compared the sets of a removed object and of the object
//! that it was removed from, before it reads the set; set by dbg_hold_removed_object_scan() (#6792)
typedef void (*qore_dbg_removed_object_scan_hook_t)();
DLLLOCAL extern std::atomic<qore_dbg_removed_object_scan_hook_t> qore_dbg_removed_object_scan_hook;

typedef void (*qore_dbg_closure_var_decide_hook_t)(const char* name);
DLLLOCAL extern std::atomic<qore_dbg_closure_var_decide_hook_t> qore_dbg_closure_var_decide_hook;

//! called by ClosureVarValue::revokeFrameReference() when the frame that created a closure-bound variable that holds an
//! object releases it, before it releases its own reference to the object; called with no lock held; set by
//! dbg_hold_closure_var_release() and dbg_closure_stack_release()
typedef void (*qore_dbg_closure_var_release_hook_t)(const char* name);
DLLLOCAL extern std::atomic<qore_dbg_closure_var_release_hook_t> qore_dbg_closure_var_release_hook;

//! the ways to release the entry of a variable of a closure variable stack; see qore_dbg_closure_stack_release()
enum qore_dbg_closure_stack_release_t {
    //! ThreadClosureVariableStack::uninstantiate()
    QDCSR_UNINSTANTIATE = 0,
    //! ThreadClosureVariableStack::popFrameBoundary() with a variable left above the boundary
    QDCSR_POP_FRAME_BOUNDARY = 1,
    //! ThreadClosureVariableStack::del()
    QDCSR_DEL = 2,
};

//! Releases a variable holding an object on a closure variable stack of its own; see dbg_closure_stack_release()
/** @return the number of the \a below variables that were on the stack with their values after the release (after
    del(), \a below if the stack was empty), or -1 if an exception was raised
*/
DLLLOCAL int64 qore_dbg_closure_stack_release(const ResolvedCallReferenceNode& maker,
        qore_dbg_closure_stack_release_t how, int64 below, ExceptionSink* xsink);

//! called in UserClosureVariant::evalClosure() before the call of a closure created in a method takes a reference
//! to its object (qore#7555)
typedef void (*qore_dbg_closure_call_hook_t)(const char* class_name);
DLLLOCAL extern std::atomic<qore_dbg_closure_call_hook_t> qore_dbg_closure_call_hook;

//! called by ClosureVarValue::deref() when a dereference collects a closure-bound variable with its recursive set;
//! set by dbg_count_closure_var_collections()
typedef void (*qore_dbg_closure_var_collect_hook_t)(const char* name);
DLLLOCAL extern std::atomic<qore_dbg_closure_var_collect_hook_t> qore_dbg_closure_var_collect_hook;
//! called in ClosureVarValue::deref() after a dereference has decided and claimed the collection of a closure-bound
//! variable, with no lock held, before it checks for references taken since and releases the value (qore#7546)
DLLLOCAL extern std::atomic<qore_dbg_closure_var_collect_hook_t> qore_dbg_closure_var_collect_decided_hook;
//! called in ClosureVarValue::deref() after a dereference has checked the collection of a closure-bound variable and
//! taken its value, with no lock held, before the deletion releases the value (qore#7556)
DLLLOCAL extern std::atomic<qore_dbg_closure_var_collect_hook_t> qore_dbg_closure_var_collected_hook;

//! returns true if the staged response data of the given HTTP/3 stream is held back from the transport, as when its
//! client grants no flow-control credit; set by dbg_quic_hold_stream_data()
DLLLOCAL bool qore_dbg_quic_stream_data_held(int64_t session_id, int64_t stream_id);
//! returns true if the stream held with dbg_quic_hold_stream_data() is held also after its body has ended (qore#7653)
DLLLOCAL bool qore_dbg_quic_stream_end_held();

//! releases the stream held with dbg_quic_hold_stream_data(..., True) if it is a stream of the session
/** Called by Socket::flushQuicPendingData() on the I/O thread of the session's socket before it writes, so that the
    flush, and not the server's poll operation, writes the data that was held (qore#7414)
*/
DLLLOCAL void qore_dbg_quic_flush_releases_held(int64_t session_id);

//! set by dbg_http2_fail_next_submit(): the next request submitted on an HTTP/2 client session fails as when the
//! session has no stream ID left (NGHTTP2_ERR_STREAM_ID_NOT_AVAILABLE; qore#7443)
DLLLOCAL extern std::atomic<bool> qore_dbg_h2_fail_next_submit;

//! set by dbg_file_unnamed_mode(): how File::openUnnamed() and File::linkUnnamed() behave, for tests (qore#8259)
/** - 0: normally
    - 1: File::linkUnnamed() links with the /proc/self/fd fallback, as when linkat(AT_EMPTY_PATH) needs a privilege
    - 2: File::openUnnamed() fails as on a file system without unnamed files (EOPNOTSUPP)
    - 3: File::linkUnnamed() fails as when linkat(AT_EMPTY_PATH) needs a privilege and /proc is not available
*/
DLLLOCAL extern std::atomic<int> qore_dbg_file_unnamed_mode;

//! armed by dbg_fs_swap_on_open(): replaces a symbolic link before the next open of it that the sandbox filesystem
//! policy checked, between the check of its name and the open (qore#7498)
/** @param fn the name being opened; the link is replaced only if it is the name given to dbg_fs_swap_on_open()
*/
DLLLOCAL void qore_dbg_fs_swap_on_open(const char* fn);

//! returns the answer to the question if a file is on procfs, as dbg_fs_procfs_mode() sets it (qore#9106)
/** @param answer the real answer
    @param by_name true for the check of a name before the object is opened or pinned
*/
DLLLOCAL int qore_dbg_procfs_answer(int answer, bool by_name);

//! Debug-only test hook: a reader of a StreamPipe input stream starts (\a start) or ends a wait for data (qore#8159)
/** Called with the pipe's mutex held, right before the wait releases it and right after it took it again: a writer
    that dbg_stream_pipe_wait_readers() released takes the mutex only once the reader waits
*/
DLLLOCAL void qore_dbg_stream_pipe_reader_waits(bool start);

//! the stateless resets that the QUIC listeners of the process sent and that its QUIC clients received (qore#6931);
//! see dbg_quic_stateless_reset_counts()
DLLLOCAL extern std::atomic<int64_t> qore_dbg_quic_stateless_resets_sent;

DLLLOCAL extern std::atomic<int64_t> qore_dbg_quic_stateless_resets_received;

//! see dbg_quic_read_ends()
DLLLOCAL extern std::atomic<int64_t> qore_dbg_quic_read_ends_reset;
//! see dbg_quic_read_ends()
DLLLOCAL extern std::atomic<int64_t> qore_dbg_quic_read_ends_close;

//! Adds to the bytes that bounded CONNECT stream Queues had no room for (negative to remove them; issue #5877)
/** Tells the Queue that dbg_quic_connect_queue_watch() gave, once, when the bytes reach its threshold
*/
DLLLOCAL void qore_dbg_quic_connect_queue_pending_add(int64_t delta);

//! Tells the Queue that dbg_quic_client_stream_blocked_watch() gave, once, that a QUIC client's stream has no
//! flow-control credit for its data (issue #5877)
DLLLOCAL void qore_dbg_quic_client_stream_blocked(int64_t stream_id);

//! the responses that the HTTP/3 servers of the process were given for streams that had closed before them, and
//! did not send (qore#7803); see dbg_quic_responses_on_closed_streams()
DLLLOCAL extern std::atomic<int64_t> qore_dbg_quic_responses_on_closed_streams;

//! the Retry packets that the QUIC servers of the process sent; see dbg_quic_server_retry_counts()
DLLLOCAL extern std::atomic<int64_t> qore_dbg_quic_server_retries_sent;

//! the connections that the QUIC servers of the process dropped because a client Initial did not start the
//! ClientHello although the client had returned a valid Retry token; see dbg_quic_server_retry_counts()
DLLLOCAL extern std::atomic<int64_t> qore_dbg_quic_server_validated_drops;

//! the number of threads waiting in dbg_quic_wait_idle(); a QUIC session wakes them only while it is not 0
DLLLOCAL extern std::atomic<int> qore_dbg_quic_idle_waiters;

//! wakes the threads waiting in dbg_quic_wait_idle(); called by a QUIC session when it has read packets, which can
//! acknowledge the data that it has in flight (issue #7354)
/** Takes only the lock of the waiters, so that a session can call it with its own lock held
*/
DLLLOCAL void qore_dbg_quic_notify_idle_waiters();

//! the number of threads waiting in dbg_quic_wait_stream_written(); a QUIC session wakes them only while it is not 0
DLLLOCAL extern std::atomic<int> qore_dbg_quic_written_waiters;

//! wakes the threads waiting in dbg_quic_wait_stream_written(); called by a QUIC session when ngtcp2 has written
//! content of a handler-pushed response body (qore#9650)
/** Takes only the lock of the waiters, so that a session can call it with its own lock held
*/
DLLLOCAL void qore_dbg_quic_notify_written_waiters();

class QuicSession;

//! records a QUIC session, so that dbg_quic_wait_idle() can find it by its ID (issue #7354), and
//! dbg_quic_wait_all_idle() can wait for it (qore#7452)
/** Only a weak reference is kept; the record is removed by qore_dbg_quic_unregister_session() when the session is
    destroyed.  A session that cannot be recorded works all the same.
*/
DLLLOCAL void qore_dbg_quic_register_session(const std::shared_ptr<QuicSession>& session) noexcept;

//! removes the record of a QUIC session made by qore_dbg_quic_register_session(), if any
DLLLOCAL void qore_dbg_quic_unregister_session(int64_t session_id) noexcept;

//! counts a client datagram dropped by the QORE_QUIC_TEST_DROP_CLIENT_DATAGRAMS test hook and wakes the threads waiting
//! in dbg_quic_wait_dropped_client_datagrams() (qore#7452)
DLLLOCAL void qore_dbg_quic_note_dropped_client_datagram();

//! Returns True if dbg_io_uring_defer_completions() leaves the io_uring completions that a poll of an I/O thread
//! reports to the drain at the end of the thread's iteration (qore#7435)
DLLLOCAL bool qore_dbg_io_uring_completions_deferred();

//! Returns True if dbg_http2_hold_stream_data() holds the buffered data of this HTTP/2 stream back
DLLLOCAL bool qore_dbg_h2_stream_data_held(int32_t stream_id);

//! Returns True if dbg_http2_hold_stream_reset() holds the RST_STREAM of this HTTP/2 stream back (qore#7532)
DLLLOCAL bool qore_dbg_h2_stream_reset_held(int32_t stream_id);

//! Ends the hold of dbg_http2_hold_stream_reset() on this HTTP/2 stream; returns True if it held the stream
/** Called when the application reads the stream's progress count (Socket::getHttp2StreamTakenBytes()), after it is
    read; the caller then wakes the socket's I/O thread, which sends the RST_STREAM
*/
DLLLOCAL bool qore_dbg_h2_stream_reset_release(int32_t stream_id);

//! Returns the number of objects in the async I/O controller's registry of submitted poll operations without a C++
//! poll operation (those implemented in Qore)
DLLLOCAL size_t qore_dbg_registered_qore_ops();

//! Returns True if dbg_http3_client_hide_error() makes the HTTP/3 client poll operations report no error
DLLLOCAL bool qore_dbg_h3_client_error_hidden();

//! Returns True once after dbg_http3_client_inject_bodiless_items() armed it: the HTTP/3 client poll operation that
//! calls it dispatches two items without data, status or end before the next body data of a streamed response
//! (qore#8179)
DLLLOCAL bool qore_dbg_h3_client_take_bodiless_items();

//! Returns True once after dbg_http3_client_inject_error_before_end() armed it: the HTTP/3 client poll operation that
//! calls it gives the next body data of a streamed response that does not end it a stream reset without the end of
//! the stream (qore#8527)
DLLLOCAL bool qore_dbg_h3_client_take_error_before_end();

//! Called by the HTTP/3 client poll operation once it handled the output that took the injection of
//! dbg_http3_client_inject_error_before_end(): decrements its Counter, if any (qore#8527)
DLLLOCAL void qore_dbg_h3_client_error_before_end_handled();

//! Counts a call of Socket::isHttp2() made off the I/O thread that queried the TLS state with a poll operation, as no
//! negotiation result was recorded (qore#7223); read with dbg_is_http2_poll_count()
DLLLOCAL void qore_dbg_note_is_http2_poll();

//! Returns true once for each of the RST_STREAM submissions of an ended HTTP/2 response body that
//! dbg_h2_fail_rst_submits() makes fail (qore#7280)
DLLLOCAL bool qore_dbg_h2_take_rst_submit_failure();

//! Sets the offset of the clock of the send-rate and stall bounds of HTTP/2 connections from the monotonic clock in
//! milliseconds; see Http2Session::sendRateNowMs() (qore#9520)
DLLLOCAL void qore_dbg_set_http2_send_rate_clock_offset(int64 offset_ms);

//! Returns the number of checks of the bounds of HTTP/2 connections done in the process so far (qore#9520)
DLLLOCAL int64 qore_dbg_http2_bound_checks();

//! Waits until the checks of the bounds of HTTP/2 connections done in the process reach the given count; false if the
//! wait timed out (qore#9520)
DLLLOCAL bool qore_dbg_wait_http2_bound_checks(int64 count, int64 timeout_ms);

//! Returns the bytes of progress that dbg_quic_simulate_stream_progress() adds to the acknowledged byte count of a
//! stream for this read of the count (0 when no progress is simulated for the stream)
DLLLOCAL int64_t qore_dbg_quic_simulated_stream_progress(int64_t stream_id);

//! Returns the progress that dbg_http_ws_simulate_send_progress() simulates for a send of an HTTP/1.1 WebSocket
//! server connection after the given time of waiting that its minimum rate window has charged to the peer, in
//! milliseconds, or -1 when none is simulated
DLLLOCAL int64_t qore_dbg_ws_simulated_send_progress(int64_t waited_ms);
//! the accounting of the stream credit that the HTTP/2 and HTTP/3 clients defer until the application consumes the
//! data (issue #5820), for dbg_http_stream_credit_stats(): after every stream has ended, deferred == credited +
//! settled (a byte is credited when it is consumed, or settled with its stream when the stream or its session ends
//! before it is consumed); excess and orphaned count reports that credit nothing
struct QoreDbgStreamCreditStats {
    //! bytes whose stream credit was deferred when they were received
    std::atomic<int64_t> deferred{0};
    //! bytes whose deferred stream credit was granted when they were consumed
    std::atomic<int64_t> credited{0};
    //! bytes whose deferred stream credit was settled when their stream or session ended before they were consumed
    std::atomic<int64_t> settled{0};
    //! bytes reported as consumed beyond the stream's deferred credit (credited when received, or reported twice)
    std::atomic<int64_t> excess{0};
    //! bytes reported as consumed after their session was gone
    std::atomic<int64_t> orphaned{0};
};
DLLLOCAL extern QoreDbgStreamCreditStats& qore_dbg_stream_credit_stats;
//! the connection credit that QUIC server sessions give for received body data, for dbg_quic_body_credit_stats()
//! (issue #9822): received == arrival + read + removal once every request has ended whose connection is still open; the
//! data of a stream that is removed while its connection closes is not credited
struct QoreDbgQuicBodyCreditStats {
    //! bytes of DATA payload received
    std::atomic<int64_t> received{0};
    //! bytes credited when they were received, also for streams that were removed before
    std::atomic<int64_t> arrival{0};
    //! bytes credited when a handler read them
    std::atomic<int64_t> read{0};
    //! bytes credited when their stream was removed before a handler read them
    std::atomic<int64_t> removal{0};
};
DLLLOCAL extern QoreDbgQuicBodyCreditStats& qore_dbg_quic_body_credit_stats;
//! the bytes held by the extended-CONNECT stream buffers of all QUIC sessions (QuicSession::connect_stream_data_),
//! for dbg_quic_connect_buffered_bytes() (issue #5821)
DLLLOCAL extern std::atomic<int64_t> qore_dbg_quic_connect_buffered;

//! the WINDOW_UPDATE frames for the connection (stream 0) that HTTP/2 sessions sent: [0] client sessions, [1] server
//! sessions; see dbg_http2_connection_window_updates()
DLLLOCAL extern std::atomic<int64_t> qore_dbg_h2_connection_window_updates[2];
//! true to keep the RFC 9113 default connection window (65535) in new HTTP/2 sessions, for tests that detect lost
//! connection credit by watching the window shrink; see dbg_http2_default_connection_window()
DLLLOCAL extern std::atomic<bool> qore_dbg_h2_default_connection_window;
//! Use equally small connection and request-stream windows for new QUIC clients in receive-credit tests.
DLLLOCAL extern std::atomic<bool> qore_dbg_quic_small_client_stream_window;
//! the stall timeout in ms of the bounds that QUIC server sessions set from now on, 0 for the one given; see
//! dbg_quic_stall_timeout() (qore#9520)
DLLLOCAL extern std::atomic<int64_t> qore_dbg_quic_stall_timeout_ms;
//! the next QuicSession::cancelStream() in the process resets only the sending side of its stream, with H3_NO_ERROR
//! (RESET_STREAM without STOP_SENDING; issue #8105); see dbg_quic_next_cancel_resets_send_no_error()
DLLLOCAL extern std::atomic<bool> qore_dbg_quic_next_cancel_resets_send_no_error;
//! the next QuicSession::cancelStream() in the process resets only the sending side of its stream, with the error code
//! of the cancel (RESET_STREAM without STOP_SENDING; issue #8113); see dbg_quic_next_cancel_resets_send_only()
DLLLOCAL extern std::atomic<bool> qore_dbg_quic_next_cancel_resets_send_only;

//! records a cancel or a release of a stream of a client's QUIC session for dbg_quic_client_stream_calls() (qore#9723)
/** Called with the lock of the session held

    @param call "cancel" or "release"
*/
DLLLOCAL void qore_dbg_quic_client_stream_call(const char* call, int64_t session_id, int64_t stream_id);
//! the TLS writes of HTTP/2 client sessions still to be refused as when a TLS read retry is pending: the write waits
//! for SOCK_POLLIN without writing (qore#8058); see dbg_http2_client_tls_write_waits_read()
DLLLOCAL extern std::atomic<int> qore_dbg_h2_client_tls_write_waits_read;

//! adds received bytes whose stream credit was deferred, and wakes dbg_http_stream_credit_wait_deferred()
DLLLOCAL void qore_dbg_stream_credit_deferred(int64_t bytes);
//! adds deferred stream credit that was granted, and wakes dbg_http_stream_credit_wait_outstanding_below()
DLLLOCAL void qore_dbg_stream_credit_credited(int64_t bytes);
//! adds deferred stream credit that was settled with its stream, and wakes
//! dbg_http_stream_credit_wait_outstanding_below()
DLLLOCAL void qore_dbg_stream_credit_settled(int64_t bytes);

//! a WebSocket stream frame state of a server pushed a message; n is the number of messages in its queue then, for
//! dbg_ws_frame_state_stats()
DLLLOCAL void qore_dbg_ws_frame_state_waiting(int64_t n);
//! notes the bytes that wait in the decoder of a server WebSocket stream's frame state (for dbg_ws_frame_state_stats())
DLLLOCAL void qore_dbg_ws_frame_state_buffered(int64_t n);
//! a WebSocket stream frame state of a server stopped decoding, as the most messages that may wait are in its queue
DLLLOCAL void qore_dbg_ws_frame_state_paused();
//! counts an end of a server WebSocket stream that its frame state reported (dbg_ws_frame_state_stats())
DLLLOCAL void qore_dbg_ws_frame_state_ended();
//! counts an end of a server WebSocket stream that its frame state noted while decoding waited
//! (dbg_ws_frame_state_stats())
DLLLOCAL void qore_dbg_ws_frame_state_end_noted();
//! the message in progress of a WebSocket stream of a server waits for the advance budget of its connection
DLLLOCAL void qore_dbg_ws_advance_budget_waited();
//! adds to the advance that the budgets of server WebSocket connections hold (for dbg_ws_frame_state_stats())
DLLLOCAL void qore_dbg_ws_advanced(int64_t delta);

class AbstractHttpPollConnectionPriv;
class SocketPollOperationBase;
//! called by the HTTP/1 client poll operation when it is about to mark its connection closed (holding a reference
//! to it, but no lock of the operation), because it failed (\a failed true) or because a response ended the
//! connection (\a failed false); returns true if the hook took over marking it closed (holding its own reference);
//! set by dbg_defer_http1_connection_close()
typedef bool (*qore_dbg_http1_defer_close_hook_t)(AbstractHttpPollConnectionPriv* conn, bool failed);
DLLLOCAL extern std::atomic<qore_dbg_http1_defer_close_hook_t> qore_dbg_http1_defer_close_hook;

//! The points at which the HTTP/1 client poll operation calls @ref qore_dbg_http1_send_hook
enum class QoreDbgHttp1SendEvent : unsigned char {
    //! the operation decided to read the response after a failed send of the request (I/O thread, no lock held)
    RecoveryStart,
    //! the failed send was given up and the response is about to be read (I/O thread, no lock held)
    RecoveryRead,
    //! the operation published its first error (any thread, no lock held); \a err is the error code
    ErrorPublished,
    //! the request body send side is about to be driven after the receive side, with data to send (I/O thread, no
    //! lock held)
    BeforeSendSide,
    //! a request is about to be sent on a connection: the idle check for data from the server follows (I/O thread)
    BeforeIdleCheck,
    //! a request on a reused connection was sent: the check for the server's close follows (I/O thread)
    AfterRequestSent,
};

//! called by the HTTP/1 client poll operation at the points of QoreDbgHttp1SendEvent; \a fd is the descriptor of the
//! connection, \a err the error code for QoreDbgHttp1SendEvent::ErrorPublished; set by dbg_http1_send_failure_arm()
typedef void (*qore_dbg_http1_send_hook_t)(QoreDbgHttp1SendEvent event, int fd, const char* err);
//! stores the hook as an integer so libqore does not export std::atomic<qore_dbg_http1_send_hook_t> (qore#8563)
struct DLLLOCAL Http1SendHookPtr {
    std::atomic<uintptr_t> ptr{0};
    DLLLOCAL qore_dbg_http1_send_hook_t load(std::memory_order mo = std::memory_order_seq_cst) const noexcept {
        return reinterpret_cast<qore_dbg_http1_send_hook_t>(ptr.load(mo));
    }
    DLLLOCAL void store(qore_dbg_http1_send_hook_t fn, std::memory_order mo = std::memory_order_seq_cst) noexcept {
        ptr.store(reinterpret_cast<uintptr_t>(fn), mo);
    }
};
DLLLOCAL extern Http1SendHookPtr qore_dbg_http1_send_hook;

//! one-shot: returns true if the HTTP/1 client response header or body read operation about to be created at \a site
//! must fail
//! (Http1ClientPollOperationPriv::dbgFailHeaderReadOp() then closes the socket); armed by
//! dbg_fail_http1_header_read_op(), which names the site or none for any
DLLLOCAL bool qore_dbg_http1_header_read_op_must_fail(const char* site);

//! one-shot: returns true if the allocation of the text of an HTTP header received at \a site must fail; armed by
//! dbg_fail_http_header_text_alloc(), which names the site (\c "read-header", \c "send-and-read-header" or
//! \c "send-stream-and-read-header")
DLLLOCAL bool qore_dbg_http_header_text_alloc_must_fail(const char* site);

//! one-shot: returns true if the growth of the buffer of a message body read at \a site must fail, once the growths
//! that the hook skips have been made; armed by dbg_fail_http_body_grow(), which names the site (\c "recv-grow",
//! \c "append-binary" or \c "append-string")
DLLLOCAL bool qore_dbg_http_body_grow_must_fail(const char* site);

//! returns true if the buffer of a binary value must not grow to \a size bytes (BinaryNode::append() and
//! BinaryNode::preallocate()); set by dbg_fail_binary_reserve_over()
DLLLOCAL bool qore_dbg_binary_reserve_must_fail(size_t size);

//! one-shot: returns true if the allocation of the bucket array of the next hardening of the key map of a hash must
//! fail (qore#7557); armed by dbg_fail_hash_harden_alloc()
DLLLOCAL bool qore_dbg_hash_harden_alloc_must_fail();

//! returns true while dbg_hash_insert_with_hash_of() inserts a member whose stored hash is not the hash of its key
//! (qore#7557), so that qore_hash_private::addMemberKnownAbsent() does not assert that it is
DLLLOCAL bool qore_dbg_hash_foreign_member_hash();

//! returns the sites of keyed containers recorded by QORE_KEYED_HASH_SITE(): site -> the hash of the probe of its
//! hasher (qore#7750)
DLLLOCAL std::map<std::string, uint64_t> qore_dbg_get_keyed_hash_sites();

//! the debug table of the sites of the smart locks held exclusively (qore#8166) in a child created with fork(): kept
//! when no other thread holds its lock, and, when another thread holds it, the lock is free and the table empty (the
//! old one abandoned, still reachable) in the child, and the parent's table is unchanged; returns 0 if so, or a mask
//! of the checks that failed
DLLLOCAL int qore_dbg_ut_fork_smart_lock_sites();

//! the lock of the deferred initialization of closures in a child created with fork(): free if another thread held it,
//! and held as often as before if the forking thread held it; returns 0 if so, or a mask of the checks that failed
DLLLOCAL int qore_dbg_ut_fork_deferred_closure_init();

#ifndef _Q_WINDOWS
//! Result pipe for fork-child unit tests so Valgrind --error-exitcode=99 on _exit() does not mask child pass status
class QoreUtForkPipe {
public:
    DLLLOCAL QoreUtForkPipe();
    DLLLOCAL ~QoreUtForkPipe();

    QoreUtForkPipe(const QoreUtForkPipe&) = delete;
    QoreUtForkPipe& operator=(const QoreUtForkPipe&) = delete;

    //! Writes the 1-byte result code to the pipe and terminates the child with _exit(rc)
    [[noreturn]] DLLLOCAL void childExit(int rc);

    //! Reaps \a pid and returns its exit status (or the pipe result byte when running under Valgrind, see
    //! qore_running_under_valgrind()), or -1/-2 on error; under Valgrind a child's own memcheck errors are not reported
    //! through the result (they still appear in valgrind's own output)
    DLLLOCAL int waitChild(pid_t pid);

private:
    int fds[2] = {-1, -1};
};
#endif

//! notes that thread \a tid starts waiting on a lock, for dbg_lock_wait_wait(); called by VLock::waitOn()
DLLLOCAL void qore_dbg_note_lock_wait(const AbstractSmartLock* asl, int tid);

//! the number of TLS close_notify alerts sent by SSLSocketHelper::sendCloseNotify() (SSL_shutdown() calls); read by
//! dbg_ssl_close_notify_count()
DLLLOCAL extern std::atomic<int64_t> qore_dbg_ssl_close_notify_count;

//! the number of sets of references of synchronous operations that their callers took (AsyncIoSyncRelease) instead of
//! a callback worker; read by dbg_async_io_sync_release_counts()
DLLLOCAL extern std::atomic<int64_t> qore_dbg_sync_release_taken;

//! the number of sets of references of synchronous operations that their callers refused, as their waits had ended,
//! and that went to a callback worker; read by dbg_async_io_sync_release_counts()
DLLLOCAL extern std::atomic<int64_t> qore_dbg_sync_release_refused;

//! the number of exceptions that callback workers raised and dropped when they called getAndClearDataReadyStreams()
//! after a step of a poll operation; read by dbg_async_io_data_ready_streams_dropped() (qore#8132)
DLLLOCAL extern std::atomic<int64_t> qore_dbg_data_ready_streams_dropped;

//! holds the thread that converts the end of a synchronous socket call's operation (canceled, or ended with an error)
//! into an error, before it checks the thread's pending cancellation, when dbg_hold_socket_cancel_conversion() has armed
//! the hold; see qore_socket_raise_pending_cancel()
DLLLOCAL void qore_dbg_socket_cancel_conversion();

//! called by SocketSendPollOperation::continuePoll() with the socket's lock held, before it writes; \a fd is the
//! socket's descriptor; set by dbg_http1_send_failure_arm()
typedef void (*qore_dbg_socket_send_hook_t)(int fd);
DLLLOCAL extern std::atomic<qore_dbg_socket_send_hook_t> qore_dbg_socket_send_hook;

//! called by SocketRecvUntilBytesPollState::doRecv() after SSL_read() reported SSL_ERROR_WANT_READ, before the
//! descriptor is polled; \a fd is the socket's descriptor; set by dbg_hold_tls_read_until_hangup() (#6315)
typedef void (*qore_dbg_tls_read_want_hook_t)(int fd);
DLLLOCAL extern std::atomic<qore_dbg_tls_read_want_hook_t> qore_dbg_tls_read_want_hook;

//! called by AbstractHttpPollConnectionPriv::setClosed() on the first close of a connection, after the close hook and
//! before it releases the reference that it holds while running the hook; returns true if the hook released a
//! reference of its own, in which case qore_dbg_conn_close_released() is called once setClosed() has released its
//! reference; set by dbg_release_http1_connection_on_close()
typedef bool (*qore_dbg_conn_close_release_hook_t)(AbstractHttpPollConnectionPriv* conn);
DLLLOCAL extern std::atomic<qore_dbg_conn_close_release_hook_t> qore_dbg_conn_close_release_hook;

//! called by AbstractHttpPollConnectionPriv::setClosed() on the first close of a connection: decrements the Counter
//! armed by dbg_http_submit_after_close() and reports \c "connection-closed" for \a target
DLLLOCAL void qore_dbg_http_note_closed(const void* target = nullptr);
//! called by HTTPClient::startPollSendRecv() right before it submits its request on a ready connection: waits until
//! the Counter armed by dbg_http_submit_after_close() reaches zero (a connection was marked closed), then disarms it
DLLLOCAL void qore_dbg_http_wait_submit_after_close();

//! the points at which an HTTP client can be held by dbg_http_hold_at()
enum class QoreDbgHttpHoldPoint : unsigned char {
    //! HTTPClient::startPollSendRecv() has checked out its connection and is about to submit the request
    Submit,
    //! an HTTP/1, HTTP/2 or HTTP/3 client connection's closeConnection() has invalidated it and is about to close it
    CloseAfterInvalidate,
    //! HTTPClient::startPollSendRecv() submitted the request on a ready connection, the submit raised an exception, and
    //! the error is about to be classified (whether it is reported through the poll operation)
    SubmitFailed,
    //! HTTPClient::startPollSendRecv() found an ALPN-negotiating connection ready and is about to finalize it (hand it
    //! over to a concrete connection); while this point is armed, the request waits for its connection to be ready
    //! first, so that it reaches the point
    Finalize,
    //! NegotiatingHttpClientConnection::takeOver() checked the connection and holds its method guard, before it hands
    //! the socket over to the concrete connection
    Takeover,
    //! HttpClientConnectionBase::drainInFlight() has to wait for a call in flight (armed with a release Counter of 0,
    //! the point only reports that the close waits)
    DrainWait,
    //! HttpClientConnectionManagerBase::swapNegotiatedConnection() was given the concrete connection that took over a
    //! negotiating connection, before it reads the negotiating connection
    Swap,
    //! HttpClientConnectionManagerBase::acquireConnectionImpl() found a connection in its pool and released the pool
    //! lock, before it returns the connection
    Acquired,
    //! HttpClientConnectionBase::tryReservePendingStream() was called to reserve a stream of a Qore-level connection,
    //! before it takes the reservation lock
    ReservePending,
    //! an HTTP/1 or HTTP/3 client, HTTP/3 server, WebSocket server or client, or HTTP client ping poll operation
    //! records its first error: the thread holds the lock that protects the error and has not stored the error yet
    ErrorRecord,
    //! a read of the error of one of the poll operations of @ref ErrorRecord (getErrorInfo()) found the lock that
    //! protects it taken, and is about to wait for it (see QoreRecordedValueReadLocker)
    ErrorRead,
    //! an HTTP client ping poll operation stores its output, or a WebSocket server poll operation its close reason:
    //! the thread holds the lock that protects the value and has not stored it yet
    ValueRecord,
    //! a read of a value of @ref ValueRecord found the lock that protects it taken, and is about to wait for it (see
    //! QoreRecordedValueReadLocker)
    ValueRead,
    //! a thread that uses state that another thread can release in a teardown (the poll operation of an HTTP/3 client
    //! connection, read for its error; the inner operation of an HTTP client ping poll operation) has taken it, and is
    //! about to use it
    TeardownRead,
    //! an HTTP/1.1 or HTTP/3 client poll operation dispatched the end of a request's response and released the
    //! reference to the request's action that the dispatch held: on the I/O thread, or for an HTTP/3 response that
    //! arrived before its request was registered, on the thread that registered it (armed with a release Counter of
    //! 0, the point only reports it; with another, it holds the thread with no lock held; qore#8819)
    StreamEndDispatched,
    //! an I/O thread of the asynchronous I/O controller is about to continue a C++ poll operation on the thread
    //! (call its continuePoll()); the point is armed for the operation's object
    ContinuePoll,
    //! an HTTP/3 client poll operation submitted a request and is about to register it (the submitting thread); the
    //! operation wakes its I/O thread first, so that the request is sent and its response can arrive before the
    //! request is registered
    Http3Register,
    //! the submitting thread has its QUIC stream ID but has not reported it to the poll operation (qore#8769)
    Http3BeforeSubmitOk,
    //! a request marks its HTTP/3 stream as streaming: it has the QUIC session of the client's socket and has not
    //! marked the stream yet (the submitting thread, with no lock held)
    Http3MarkStreaming,
    //! simulate a delivery exception after a partial HTTP/3 body has been dispatched (qore#8769)
    Http3DeliveryError,
    //! an HTTP/3 client poll operation received the response of a request that is not registered yet and kept it for
    //! the registration (the I/O thread; armed with a release Counter of 0, the point only reports it; with another,
    //! it holds the thread with no lock held; qore#8819)
    Http3ResponseBuffered,
    //! a read pass of an HTTP/3 client poll operation found the connection closed, recorded the error, and released
    //! the state of the requests that are not registered (the I/O thread; armed with a release Counter of 0, the point
    //! only reports it; with another, it holds the thread with no lock held; qore#8200, qore#8819)
    Http3ReadClosed,
    //! an HTTP/3 client poll operation registered a request that took buffered responses and is about to dispatch them
    //! (the registering thread, after registerStream() released stream_lock; a later response or a reset of the stream
    //! that arrives meanwhile is queued behind them; qore#8220, qore#8513)
    Http3BufferedDispatch,
    //! an HTTP/3 client poll operation took a stream's action on the I/O thread in handleReading() and is about to
    //! dispatch the response outside stream_lock (the I/O thread; qore#8221)
    Http3IoDispatch,
    //! the address family race of an HTTP/3 client connection found the connection attempt that wins, before the
    //! operation's socket takes it over (the I/O thread)
    Http3RaceWinner,
    //! an HTTP/2 or HTTP/3 client connection's streamed send found the stream's send buffer full and is about to wait
    //! for it to drain (the sending thread; qore#7465)
    SendDrainWait,
    //! an HTTP/2 or HTTP/3 client connection's streamed send timed out waiting for the stream's send buffer to drain
    //! and is about to read the post-wait progress counter (the sending thread; qore#8418)
    SendDrainAfterTimeout,
    //! an HTTP client poll connection was marked closed in AbstractHttpPollConnectionPriv::setClosed() (armed with a
    //! release Counter of 0, the point only reports it; qore#8418)
    ConnectionClosed,
    //! an HTTP/2 or HTTP/3 client session closed a stream and erased its progress record (armed with a release Counter
    //! of 0, the point only reports it; qore#8418)
    ClientStreamClosed,
    //! HttpClientConnectionManagerBase::acquireConnectionImpl() was called to acquire a connection for a request, before
    //! it checks whether the manager is shut down or retired (qore#7741)
    AcquireStart,
    //! an HTTP/1.1, HTTP/2 or HTTP/3 client poll operation queued the end of a streamed response for its reader and
    //! is about to close the stream's channel (the I/O thread, or for an HTTP/3 response that arrived before its
    //! request was registered, the thread that registered it; qore#8145)
    StreamEndClose,
    //! a synchronous acquisition of HttpClientConnectionManagerBase took a connection from its pool that has not been
    //! ready yet and is about to wait for it, with no lock held (armed with a release Counter of 0, the point only
    //! reports it; qore#8278)
    PoolHitWait,
    //! a synchronous acquisition of HttpClientConnectionManagerBase created a connection that is not ready yet and is
    //! about to wait for it, with no lock held (armed with a release Counter of 0, the point only reports it;
    //! qore#8301)
    ConnectWait,
    //! a synchronous or asynchronous acquisition of HttpClientConnectionManagerBase found that another thread is
    //! creating the connection for its origin and is about to wait for it, with the manager's create_lock_ held (armed
    //! only with a release Counter of 0, the point only reports it; qore#8307)
    CreateWait,
    //! Socket::waitForQuicClientStreamDrain() is about to wait for the send buffer of a client stream to drain, as
    //! the send loops of HttpClientIo's Http3ClientConnection and of the native HTTP/3 client connection do (the
    //! waiting thread; qore#8432)
    QuicClientDrainWait,
    //! a streamed response of SocketQuicSendStreamingResponsePollOperation found the stream's send buffer full and
    //! is about to wait for the client's acknowledgements (the I/O thread; armed with a release Counter of 0, the point
    //! only reports it; qore#8432)
    QuicStreamingResponseFull,
    //! an advance of the QUIC test clock waited for the worker threads and the I/O threads of the asynchronous I/O
    //! controller and is about to park the I/O threads (the advancing thread; qore#8472)
    QuicClockBeforePark,
    //! an advance of the QUIC test clock parked the I/O threads and is about to check that they are quiet (the
    //! advancing thread; qore#8472)
    QuicClockParked,
    //! an HTTP/2 or HTTP/3 server poll operation's abort() closed the operation, took its inner operations and
    //! released its lock, and is about to abort them, which waits for the I/O thread of the socket (the aborting
    //! thread; armed for the server operation's object; qore#8496)
    ServerAbortInner,
    //! an abort() of an HTTP/2 or HTTP/3 server poll operation found the inner operations taken by another abort
    //! that aborts them, and is about to wait for it (the waiting thread, without the operation's lock; armed for
    //! the server operation's object; qore#8496)
    ServerAbortWait,
    //! Http3ServerPollOperation::shutdown() submitted the shutdown notice of a session and is about to record its
    //! outcome (the shutting-down thread, without the operation's lock; armed for the server operation's object;
    //! qore#8496)
    ServerShutdownNotice,
    //! an HTTP/1.1 client poll operation's I/O thread took the action of a request for a delivery that does not end its
    //! response (the response header, a part of its body, or the end of the response of a protocol switch) and
    //! released its lock, before it delivers it; armed for the operation's object (qore#8552)
    Http1IoDispatch,
    //! an HTTP/2 client poll operation's I/O thread took the action of a request for a delivery that does not end its
    //! response (the response header or a part of its body) and released its lock, before it delivers it; armed for
    //! the operation's object (qore#8552)
    Http2IoDispatch,
    //! raise an exception instead of delivering a response or a part of it; armed for the operation's object
    //! (qore#9779)
    Http2DeliveryError,
    //! a streamed request's action delivered its error to the request's Channel, which is closed with it, and has
    //! not released its lock yet (the thread that delivered the error); armed for the Channel's object (qore#8675)
    ChannelErrorDelivered,
    //! an HTTP/3 client poll operation read the end of a stream whose request has ended already (with an error or a
    //! cancellation), so that no action takes it, and released the stream (the polling thread, within its poll pass;
    //! armed with a release Counter of 0, the point only reports it; with another, it holds the thread with no lock
    //! held; qore#8527, qore#8819)
    Http3EndUnclaimed,
    //! a callback worker popped a dispatched timer work item (DT_CALLBACK with timer_id > 0) and is about to check
    //! shutdown / claim the timer before invoking its callback; held with no lock held (qore#8925)
    TimerBeforeCall,
    //! a callback worker claimed a dispatched timer work item (claimDispatchedTimer() returned true) and is about to
    //! invoke its callback; held with no lock held so tests can exercise the residual claim-to-invoke window
    //! (qore#8925)
    TimerAfterClaim,
    //! QoreCallDispatcher::workerLoop() or AbortThenDeliverTask::deliver() checked spop_obj->isCurrent() and is about
    //! to call onComplete() on the poll operation (the worker thread, with no lock held; armed for the operation's
    //! object; qore#9112)
    OnCompleteBeforeCall,
    //! QoreCallDispatcher::workerLoop() checked spop_obj->isCurrent() and is about to call abort() on the poll
    //! operation (the worker thread, with no lock held; armed for the operation's object; qore#9112)
    AbortBeforeCall,
    //! QoreCallDispatcher::workerLoop() is about to call onStreamSendResult() on the poll operation with the result of
    //! a watched response (the worker thread, with no lock held; armed for the operation's object or for any)
    SendResultBeforeCall,
    //! AsyncIoControllerPriv::exec() pushed SubmitOp onto the I/O thread's command queue and is about to wait on the
    //! result queue (the calling thread, with no lock held; armed for the socket's AbstractPollableIoObjectBase;
    //! qore#9379)
    SyncExecSubmitted,
    //! AsyncIoControllerPriv::cancelAndCloseOnThread() pushed CancelAndCloseSocket onto the I/O thread's command queue
    //! and is about to wait for completion (the closing thread, with no lock held; armed for the socket's
    //! AbstractPollableIoObjectBase; qore#9379)
    CancelSocketQueued,
    //! AsyncIoControllerPriv::cancelSyncExec() pushed the Cancel of the operation of an interrupted exec() onto the I/O
    //! thread's command queue and is about to wait for completion (the calling thread, with no lock held)
    SyncExecCancelQueued,
    //! QoreSocketObjectQuicEnqueuePollOperation::continuePoll() completed a Request/RequestStreaming submit and is
    //! about to return nullptr to the controller (the I/O thread, with no lock held; armed for the socket's
    //! AbstractPollableIoObjectBase; qore#9379)
    QuicEnqueueCompleted,
    //! a read pass of an HTTP/3 client poll operation found that the QUIC session ended, before it records the error
    //! and marks the connection closed (the I/O thread, with no lock held; armed for the operation's object;
    //! qore#9137)
    Http3SessionEnded,
    //! an HTTP/3 client poll operation's read pass sent its pending packets and is about to read again before it
    //! waits for its socket (the thread that drives the operation, with the socket's lock held; after the release, it
    //! waits until the socket is readable; qore#9267)
    Http3FastRead,
    //! an HTTP/3 server poll operation's drain is about to send the CONNECTION_CLOSE of a session that has no request
    //! left (the thread that drives the operation, with the socket's lock held; qore#9267)
    Http3DrainClose,
    //! Http3ServerPollOperation::registerStreamQueue() stored the object of the queue in its member and is about to
    //! register the queue (the registering thread, with no lock held; armed for the operation's object; qore#9678)
    Http3QueueObjectStored,
    //! an HTTP/3 client poll operation's read pass read again after its send, found the session open, and is about to
    //! send what that read left to send; only a pass of a connection with a request that waits for the peer's
    //! acknowledgement reaches it (the thread that drives the operation, with the socket's lock held; qore#9267)
    Http3PreFlush,
    //! an HTTP/2 client poll operation recorded the close of the connection and notified its pending streams
    //! (the polling thread, with no lock held; armed for the operation's object; qore#9387)
    Http2ReadClosed,
    //! an HTTP/2 client poll operation entered sendStreamData(), before it checks the operation's state
    //! (the sending thread, with no lock held; armed for the operation's object; qore#9387)
    Http2ClientSend,
    //! an HTTP/1.1, HTTP/2, or HTTP/3 client poll operation recorded the request's recv warning/stats and is about to
    //! resolve the completion action (the I/O thread, with no lock held; qore#9399)
    AfterRecvAccounting,
    //! an HTTP/1.1 client poll operation captured partial body bytes (>= qore_dbg_h1_recv_hold_min_bytes) from the
    //! socket with io_dispatching set and is about to reacquire stream_lock to publish the delta (I/O thread, no lock
    //! held; qore#9399)
    Http1AfterRecvRead,
    //! one-shot test point at the same unlocked gap as Http1AfterRecvRead: when held and released, the owning I/O
    //! thread immediately invokes abort() before publishing the delta to exercise failure handoff (I/O thread, no lock
    //! held; qore#9399)
    Http1AbortAfterRecvRead,
    //! an HTTP/1.1 client poll operation published partial body bytes (>= qore_dbg_h1_recv_hold_min_bytes) and
    //! released stream_lock with io_dispatching cleared (I/O thread, no lock held; qore#9399)
    Http1AfterRecvPublish,
    //! Http1ClientPollOperationPriv::cancelStream() finished handing off the active stream and calling publishError(),
    //! before returning to abandonRequest()/closeAndEvict() (caller thread, no lock held; qore#9399)
    Http1AfterCancelHandoff,
    //! an HTTP/1.1 client poll operation finished flushing usage/transfer stats and delivering a handed-off end on the
    //! I/O thread (I/O thread, no lock held; qore#9399)
    Http1AfterHandoffFlush,
    //! Http1ClientPollOperationPriv::handleRecvBodyLength() is about to invoke its first continueCurrentRecvOp()
    //! (current_op_recv_accounted == 0; I/O thread, no lock held; qore#9399)
    Http1BeforeBodyRecv,
    //! an HTTP/1.1 client poll operation captured partial send progress (poll_info != nullptr) from
    //! SocketSendPollOperation and is about to publish the delta (I/O thread, no lock held; qore#9399)
    Http1AfterSendWrite,
    //! Http1ClientPollOperationPriv::startBufferedFullDuplex() armed req_recv_start_us via markRecvStart() while the
    //! buffered request body is still sending, before entering handleFullDuplex() (I/O thread, no lock held; qore#9399)
    Http1AfterDuplexRecvArmed,
    //! a QUIC client poll operation sent datagrams of its batch and has not removed them from the batch yet (the thread
    //! that sends them, with the operation's poll lock and the socket's lock held when it is the thread that drives
    //! the operation; armed for the operation's socket; qore#9552)
    QuicClientSent,
    //! a QUIC client poll operation's abort() is about to take the lock that serializes it with the thread that drives
    //! the operation (the aborting thread, with no lock held; armed for the operation's socket; qore#9552)
    QuicClientAbortLock,
    //! a QUIC client poll operation's getOutput() took the session to report a completed response and has not read
    //! it yet (the thread that takes the output, with no lock held; armed for the operation's socket; qore#9552)
    QuicClientOutput,
    //! a request of an HTTPClient is about to get its connection manager (after the HTTP/3 upgrade decision of a
    //! request that makes one; qore#9509)
    ConnMgr,
    //! HTTPClient::resetConnMgr() is about to call detachConnMgr() (with the client's lock held and before taking
    //! conn_mgr_lock; qore#9663)
    ResetConnMgrBeforeDetach,
    //! a poll operation of an HTTPClient found its client connected and is about to run the code of its phase (the thread
    //! that drives the operation, with the operation's lock held; qore#9663)
    PollChecked,
    //! a poll operation of an HTTPClient is about to follow a redirect, with a reference to its client (the thread that
    //! drives the operation, with the operation's lock held; qore#9663)
    PollRedirect,
    //! a poll operation of an HTTPClient has its connection handed over and is about to read its state (the thread that
    //! drives the operation, with the operation's lock held; qore#9663)
    PollHandedOver,
    //! a poll operation of an HTTPClient found its connection ready and is about to submit the request (the thread that
    //! drives the operation, with the operation's lock held; qore#9663)
    PollSubmit,
    //! a request of an HTTPClient took the client's connection manager, or managers of older settings, to retire them,
    //! and has not retired them yet (the thread of the request, with no lock of the client held; qore#9663)
    ConnMgrRetire,
    //! ConnMgrRetirement::finish() retired the first manager in its list (e.g. xo_conn_mgr) and has not yet retired
    //! the remaining ones (e.g. conn_mgr) (qore#9674)
    ConnMgrRetireAfterFirst,
    //! the idle timeout of an HTTP client connection expired and does not close the connection, as it is held
    //! (HttpClientConnectionBase::setIdleCloseHold(); the I/O thread, with no lock of the connection held; the point
    //! only reports it; qore#9677)
    IdleHeld,
    //! a method of an HTTPClient that describes a connection selected the one that the client is bound to and is about
    //! to query it (the calling thread, with no lock held; qore#9702)
    ClientInfo,
    //! the same method has the answer of the connection and is about to check that the connection is still open (the
    //! calling thread, with no lock held; qore#9702)
    ClientInfoRead,
    //! an HTTP/2 client poll operation submitted a request to its session and is about to register it (the submitting
    //! thread, which holds the operation's submission lock and not its stream lock: a read pass of the I/O thread is
    //! skipped meanwhile, and stream data that another thread sends sends the request with it; qore#9677)
    Http2Register,
    //! an HTTP/2 client poll operation received GOAWAY and marked its connection as draining (the I/O thread; the point
    //! only reports it; qore#9677)
    Http2Draining,
    //! an HTTP/2 client poll operation is about to submit a request: it found itself open, and checks this again with
    //! its lock held after this point (the submitting thread, with no lock held; qore#9677)
    Http2Submit,
    //! simulate an error of the wake of the I/O thread, which raises none today, after an HTTP/2 client poll operation
    //! registered a request (the submitting thread, with the operation's submission lock held; qore#9677)
    Http2WakeError,
    //! an HTTP/1.1, HTTP/2 or HTTP/3 client poll operation ended with an error and takes no request any more, and its
    //! connection is not marked as closed yet (the I/O thread; the read pass of an HTTP/2 operation holds its
    //! submission lock; qore#9677)
    OperationClosed,
    //! an HTTP/1.1 client poll operation delivered the last part of a streamed response (the header of a response
    //! without a body, or the data that completes its Content-Length), and not its end yet (the I/O thread, with no
    //! lock held; qore#9677)
    Http1LastPart,
    //! an HTTP/1.1 client poll operation gave up a request in progress and has not closed its connection yet (the
    //! cancelling thread, with no lock held; qore#9723)
    Http1CancelInFlight,
    //! simulate an error of the reset of a stream of an HTTP/2 or HTTP/3 client connection whose request is given up
    //! (the cancelling thread, with no lock of the connection held; qore#9723)
    StreamCancelError,
    //! an HTTP/1.1 client poll operation received a whole response and released its stream, so that another thread can
    //! submit the next request, and has not reset its own state yet (the I/O thread, with no lock held; qore#9729)
    Http1StreamReleased,
    //! the end of a streamed request body was queued for the I/O thread of an HTTP/1.1 client poll operation (the
    //! sending thread, with no lock held; qore#9729)
    Http1BodyEndQueued,
    //! a read of the whole body of a streamed response of an HTTPClient failed, and has not decided yet whether the
    //! data that it received is kept for the next read (the reading thread, with no lock held; qore#9718)
    StreamReadFailed,
    //! a read of the whole body or of the events of a streamed response of an HTTPClient took a part of the response,
    //! and has not used it yet (the reading thread, with no lock held; qore#9718)
    StreamPartTaken,
    //! a read of a streamed response of an HTTPClient is about to wait for the next part of the response (the reading
    //! thread, with no lock held; qore#9828)
    StreamReadWait,
    //! a streamed response of an HTTPClient was given up: its channel is closed and marked, and the client still holds
    //! it (the thread that gives up the response, with the client's lock held; qore#9828)
    StreamGivenUp,
    //! an HTTP/1 client poll operation checked its connection and is about to write a request, or an HTTP/2 client poll
    //! operation completed the TLS handshake and is about to write the connection preface (the I/O thread, with no lock
    //! held; qore#9096)
    ClientFirstWrite,
    //! a read pass of an HTTP/2 client poll operation that has output to send is about to run (the I/O thread, with the
    //! operation's submission lock held; qore#9096)
    Http2WritePass,
    //! a QUIC session is about to store a Queue for the datagrams of a stream (the thread that runs the registration,
    //! with the lock of the session's datagram Queues held; qore#9742)
    QuicDatagramQueueLock,
    //! a QUIC session is about to store a Queue for the data of a CONNECT stream (the thread that runs the
    //! registration, with the lock of the session's CONNECT stream Queues held; qore#9742)
    QuicConnectQueueLock,
    //! the registration check is about to read the QUIC sessions of a socket (the checking thread, with the lock of
    //! the socket's sessions held; qore#9742)
    QuicSessionsCheckLock,
    //! a QUIC session gave data of a CONNECT stream to the frame state registered for it, and still has its reference
    //! (the thread that runs the step, with the lock of the session held; qore#9742)
    QuicConnectFrameData,
    //! the registration of a frame state for a CONNECT stream of a QUIC session is about to end (the thread that runs
    //! the enqueue operation, which has found the session, with no lock held; qore#9742)
    QuicConnectFrameStateEnd,
    //! an HTTP/1.1 WebSocket server poll operation found that enough received data waits to be processed and is about
    //! to stop receiving; the flag that asks for a wake is not set yet (the I/O thread, with the operation's lock
    //! held; armed for the operation's object)
    WsReceiveStopping,
    //! an HTTP/1.1 WebSocket server poll operation has stopped receiving (the I/O thread, with the operation's lock
    //! held; armed for the operation's object; the point only reports it)
    WsReceiveStopped,
    //! qore_cancellable_openat() has registered the open of a file and checked for a request, and is about to call
    //! openat() (the opening thread, with no lock of the library held)
    FileOpen,
    //! the number of hold points
    Count,
};

//! Minimum cumulative body bytes required before Http1AfterRecvRead / Http1AbortAfterRecvRead / Http1AfterRecvPublish
//! fire (set by dbg_http1_set_recv_hold_min_bytes(); qore#9399)
DLLLOCAL extern std::atomic<int64_t> qore_dbg_h1_recv_hold_min_bytes;

//! holds the calling thread at the given point if dbg_http_hold_at() armed it (one-shot)
/** @param point the hold point
    @param target the object that reaches the point (the Qore object of a poll operation), if any: a point armed for
    an object holds only the thread that reaches it for that object

    @return true if the thread was held (and released), false if the point was not armed for it
*/
DLLLOCAL bool qore_dbg_http_hold(QoreDbgHttpHoldPoint point, const void* target = nullptr);

//! true while dbg_http_hold_at() has armed QoreDbgHttpHoldPoint::ContinuePoll and no thread has reached it yet
/** Read before the hold point, which is on a path that runs for each step of a poll operation, so that the path takes
    no lock while the point is not armed
*/
DLLLOCAL extern std::atomic<bool> qore_dbg_continue_poll_hold_armed;

//! true while dbg_http_hold_at() has armed QoreDbgHttpHoldPoint::TimerBeforeCall and no thread has reached it yet
/** Read before the hold point in QoreCallDispatcher::workerLoop(), so that normal timer dispatch takes no lock while
    the point is not armed (qore#8925)
*/
DLLLOCAL extern std::atomic<bool> qore_dbg_timer_before_call_hold_armed;

//! true while dbg_http_hold_at() has armed QoreDbgHttpHoldPoint::TimerAfterClaim and no thread has reached it yet
/** Read before the hold point in QoreCallDispatcher::workerLoop(), so that normal timer dispatch takes no lock while
    the point is not armed (qore#8925)
*/
DLLLOCAL extern std::atomic<bool> qore_dbg_timer_after_claim_hold_armed;

//! true while dbg_http_hold_at() has armed OnCompleteBeforeCall, AbortBeforeCall, or SendResultBeforeCall and no thread
//! has reached it yet
/** Read before the hold point on AsyncIoController callback dispatch paths so that the path takes no lock while
    none of these points is armed (qore#9112)
*/
DLLLOCAL extern std::atomic<bool> qore_dbg_callback_before_call_hold_armed;

//! true while dbg_http_hold_at() has armed SyncExecSubmitted, CancelSocketQueued, SyncExecCancelQueued, or
//! QuicEnqueueCompleted and no thread has reached it yet
/** Read before the hold points on synchronous AsyncIoController::exec() / cancelAndCloseOnThread() and QUIC enqueue
    paths so that normal socket calls take no lock while none of these points is armed (qore#9379)
*/
DLLLOCAL extern std::atomic<bool> qore_dbg_sync_exec_hold_armed;

//! true while dbg_http_hold_at() has armed QoreDbgHttpHoldPoint::Http3FastRead and no thread has reached it yet
/** Read before the hold point, which is on the path of every read pass of an HTTP/3 client poll operation, so that the
    path takes no lock while the point is not armed (qore#9267)
*/
DLLLOCAL extern std::atomic<bool> qore_dbg_h3_fast_read_hold_armed;

//! true while dbg_http_hold_at() has armed QoreDbgHttpHoldPoint::Http3PreFlush and no thread has reached it yet
/** Read before the hold point, which is on the path of every read pass of an HTTP/3 client poll operation, so that the
    path takes no lock while the point is not armed (qore#9267)
*/
DLLLOCAL extern std::atomic<bool> qore_dbg_h3_pre_flush_hold_armed;

//! true while dbg_http_hold_at() has armed QoreDbgHttpHoldPoint::QuicClientSent and no thread has reached it yet
/** Read before the hold point, which is on the path of every send of datagrams of a QUIC client poll operation, so
    that the path takes no lock while the point is not armed (qore#9552)
*/
DLLLOCAL extern std::atomic<bool> qore_dbg_quic_client_sent_hold_armed;

//! true while dbg_http_hold_at() has armed QoreDbgHttpHoldPoint::QuicClientOutput and no thread has reached it yet
/** Read before the hold point, which is on the path of every completed response of a QUIC client poll operation, so
    that the path takes no lock while the point is not armed (qore#9552)
*/
DLLLOCAL extern std::atomic<bool> qore_dbg_quic_client_output_hold_armed;

//! the number of calls in which an HTTP/3 client poll operation was about to send the pending packets of a QUIC
//! session that was already closed (dbg_h3_client_closed_sends(); qore#9267)
/** A read pass that processes the peer's CONNECTION_CLOSE ends the connection at once: it makes no such call.  The
    count is over every HTTP/3 client poll operation of the process: a test reads it before and after a step of an
    operation while no other client connection of the process is active
*/
DLLLOCAL extern std::atomic<int64_t> qore_dbg_h3_client_closed_sends;

//! holds the creation of a child Program after its options were checked and before the Program is created, if
//! dbg_hold_child_program_create() armed it (one-shot)
DLLLOCAL void qore_dbg_child_program_create_hold();

//! returns true if dbg_http_hold_at() armed the given point and no thread has reached it yet
DLLLOCAL bool qore_dbg_http_hold_armed(QoreDbgHttpHoldPoint point);

//! records that an HTTP client connection's closeConnection() runs, for dbg_http_concurrent_closes(); destroying it
//! records the end of the close
class QoreDbgHttpCloseScope {
public:
    DLLLOCAL QoreDbgHttpCloseScope(const void* conn);
    DLLLOCAL ~QoreDbgHttpCloseScope();

private:
    const void* conn;
};

//! called by the asynchronous I/O controller on its I/O thread after each step of a native operation in its batch of
//! steps (Phase 2), before the results of the batch are applied: a test runs code there as an operation stepped later
//! in the same batch would (qore#9617); set by tests
typedef void (*qore_dbg_controller_step_hook_t)(SocketPollOperationBase* op);
DLLLOCAL extern std::atomic<qore_dbg_controller_step_hook_t> qore_dbg_controller_step_hook;

//! called by AbstractHttpPollConnectionPriv::setClosed() on the first close of a connection, holding a reference to
//! it and no lock: once after the connection has been marked closed and its waiters woken, before the close hook
//! (\a after false), and once after the close hook (\a after true); set by unit tests
typedef void (*qore_dbg_conn_close_notify_hook_t)(AbstractHttpPollConnectionPriv* conn, bool after);
DLLLOCAL extern std::atomic<qore_dbg_conn_close_notify_hook_t> qore_dbg_conn_close_notify_hook;

//! called by AbstractHttpPollConnectionPriv::setClosed() after it released its reference when
//! qore_dbg_conn_close_release_hook released one before
DLLLOCAL void qore_dbg_conn_close_released();

//! the number of times the next c-ares lookups report their query as lost; set by dbg_cares_lose_query()
DLLLOCAL extern std::atomic<int> qore_dbg_cares_lost_query_count;

//! Sets the DNS servers that the c-ares channels made from now on ask, as for ares_set_servers_ports_csv()
/** @param servers the servers, such as \c "127.0.0.1:5353"; empty for the system's servers

    @return the previous setting
*/
DLLLOCAL std::string qore_dbg_cares_set_servers(const std::string& servers);

//! The query options of the c-ares channels that ask the DNS servers of qore_dbg_cares_set_servers()
struct DLLLOCAL QoreDbgCaresQueryOptions {
    //! the timeout of the first try of a query; c-ares (1.32 and later) caps it with its maximum timeout, which the
    //! channels are given as the greater of this timeout and c-ares's default maximum (5 s), and it takes a timeout
    //! from the latency of a server once it has a few answers from it (five times the average latency, at least
    //! 250 ms; qore#7119)
    int timeout_ms = 1000;
    //! the tries of a query
    int tries = 3;
    //! set if the channels look up names with the search domains in @ref domains, not those of the host
    bool domains_set = false;
    //! the search domains, if @ref domains_set
    std::vector<std::string> domains;
    //! the \c ndots option, or -1 for that of the host
    int ndots = -1;
    //! false to make the channels keep no answer in their query cache
    bool query_cache = true;
    //! if > 0, the channels use a new UDP socket after this many queries (1: each query has a socket of its own)
    int udp_max_queries = 0;
    //! true to make the channels send their queries over TCP
    bool use_vc = false;
};

//! Sets the query options of the c-ares channels made from now on that ask the servers of
//! qore_dbg_cares_set_servers(); returns the previous options
DLLLOCAL QoreDbgCaresQueryOptions qore_dbg_cares_set_query_options(const QoreDbgCaresQueryOptions& opts);

//! A synchronous transport for the c-ares channels that ask the DNS servers of qore_dbg_cares_set_servers()
/** While set, each UDP socket that such a channel makes is one end of a Unix-domain datagram socketpair, and the other
    end is given to @ref peer, which owns it from then on: a query is at the other end when c-ares's send returns, and
    an answer written there can be read by c-ares at once, on every platform (UDP over the loopback interface is
    delivered by an input thread on macOS, and a delivery delayed beyond the timeout of a query made a lookup of a
    test time out; qore#7119).  c-ares sees the address that it connected the socket to as the peer of the socket.
*/
struct QoreDbgCaresLocalTransport {
    //! called with the other end of each socketpair; it must not throw
    void (*peer)(int fd, void* arg) = nullptr;
    //! the argument of @ref peer
    void* arg = nullptr;
};

//! Returns the sends of c-ares on a TCP socket whose connection was not made yet, which are not to happen (qore#7918)
/** @param reset true to set the count to 0 after it is read
*/
DLLLOCAL int64 qore_dbg_cares_get_unconnected_sends(bool reset);

//! Sets the transport of the c-ares channels made from now on that ask the servers of qore_dbg_cares_set_servers()
/** @param transport the transport; one with no @ref QoreDbgCaresLocalTransport::peer "peer" for UDP sockets

    @return the previous setting
*/
DLLLOCAL QoreDbgCaresLocalTransport qore_dbg_cares_set_local_transport(const QoreDbgCaresLocalTransport& transport);

//! Sets the longest wait of a thread that reaches an end point of the process while the process-end callbacks run on
//! another thread (qore#7191)
DLLLOCAL void qore_dbg_process_end_set_wait_ms(int64 ms);

//! Waits until the process-end callbacks have started to run, at most \a timeout_ms; returns true if they have
DLLLOCAL bool qore_dbg_process_end_wait_started(int64 timeout_ms);

//! Waits until a thread waits for the process-end callbacks that run, at most \a timeout_ms; returns true if one does
DLLLOCAL bool qore_dbg_process_end_wait_waiter(int64 timeout_ms);

//! A registry of process-end callbacks for the unit tests, with its own process ID and wait bound; see
//! qore_register_process_end_callback()
DLLLOCAL void* qore_dbg_process_end_cbs_new(int64 wait_ms);
DLLLOCAL void qore_dbg_process_end_cbs_delete(void* cbs);
DLLLOCAL int64 qore_dbg_process_end_cbs_add(void* cbs, qore_process_end_callback_t cb, void* arg, pid_t pid,
    unsigned generation = 0);
DLLLOCAL int qore_dbg_process_end_cbs_remove(void* cbs, int64 id);
DLLLOCAL bool qore_dbg_process_end_cbs_run(void* cbs, qore_process_end_e reason, pid_t pid,
    unsigned generation = 0);
DLLLOCAL bool qore_dbg_process_end_cbs_wait_started(void* cbs, int64 timeout_ms);
DLLLOCAL bool qore_dbg_process_end_cbs_wait_waiter(void* cbs, int64 timeout_ms);

//! Sets the hosts file that the name lookups started from now on read, as with the c-ares ARES_OPT_HOSTS_FILE option
/** @param path the hosts file; empty for the system's hosts file

    @return the previous setting
*/
DLLLOCAL std::string qore_dbg_cares_set_hosts_file(const std::string& path);

//! returns true if the current thread holds the environment lock (not the environment change lock); see
//! SystemEnvironment.cpp
DLLLOCAL bool qore_dbg_env_lock_held_by_current_thread();

//! called by the fork handler of the environment lock before it waits for the lock; see dbg_fork_lock_cycle_arm()
DLLLOCAL void qore_dbg_fork_env_prepare();

//! called while a c-ares channel is created, with the hold that the creation takes; returns true if the creation
//! must fail without creating the channel; see dbg_fork_lock_cycle_arm()
DLLLOCAL bool qore_dbg_fork_cares_channel_setup();

//! returns true if the current thread is the writer of dbg_env_read_race_arm()
DLLLOCAL bool qore_dbg_env_change_probe_writer();

//! called when the writer of dbg_env_read_race_arm() is about to wait for the environment change lock
DLLLOCAL void qore_dbg_env_change_waits();

//! called when the writer of dbg_env_read_race_arm() has changed the environment and released the locks
DLLLOCAL void qore_dbg_env_change_done();

//! called by a c-ares lookup right before c-ares starts it and reads HOSTALIASES; see dbg_env_read_race_arm()
DLLLOCAL void qore_dbg_cares_lookup_env_read();

//! called by qore_queue_private::push() with the queue's lock held, after a value pushed with the queue's object has
//! been counted for the collector and before the lock is released, with the queue's object; set by the C++ unit tests
typedef void (*qore_dbg_queue_push_locked_hook_t)(const QoreObject* self);
DLLLOCAL extern std::atomic<qore_dbg_queue_push_locked_hook_t> qore_dbg_queue_push_locked_hook;

//! Reads every thread's call stack while another thread is parked right after publishing a matching location
/** The first thread other than this one that publishes a call stack location with one of the given call names (and,
    if callers is not empty, whose caller frame has one of those call names) waits right after the location is
    published until the stacks have been read; implemented in lib/thread.cpp.  See dbg_read_stacks_at_frame().

    @param on_armed if not nullptr, called without arguments right after the hook is armed, before waiting: it can let
    the thread to be parked go on; the first matching location that another thread publishes after the hook is armed is
    parked.
    The timeout starts after it returns, so it must not wait for the thread that it lets go on
    @param on_parked if not nullptr, called with the hash returned while the thread is still parked; it must not wait
    for the parked thread or for a lock that it may hold

    @return a hash: \c tid: the TID of the thread parked, \c kind: \c "native" or \c "ordinary", the kind of call
    that published the location, \c stacks: the result of get_all_thread_call_stacks() read while that thread was
    parked; nullptr with an exception raised on error, if a callback raised one, or if no thread published a matching
    location within the timeout
*/
DLLLOCAL QoreHashNode* qore_dbg_read_stacks_at_frame(const QoreListNode* names, const QoreListNode* callers,
    int64 timeout_ms, const ResolvedCallReferenceNode* on_armed, const ResolvedCallReferenceNode* on_parked,
    ExceptionSink* xsink);

//! returns the process-wide count of buffer<string> storage builds; implemented in lib/QoreBufferNode.cpp
DLLLOCAL int64 qore_dbg_get_buffer_string_storage_builds();

//! returns the bytes of the storage of a buffer<string>: "size", and of its records "used" and "dead" (no longer used)
/** "text" has the bytes of the strings in use
*/
DLLLOCAL QoreHashNode* qore_dbg_get_buffer_string_storage_info(const QoreBufferNode* b);
#endif

inline QoreRecordedValueReadLocker::QoreRecordedValueReadLocker(QoreThreadLock& lck, const void* target, bool value)
        : lck(lck) {
#ifdef DEBUG
    if (lck.trylock()) {
        qore_dbg_http_hold(value ? QoreDbgHttpHoldPoint::ValueRead : QoreDbgHttpHoldPoint::ErrorRead, target);
        lck.lock();
    }
#else
    (void)target;
    (void)value;
    lck.lock();
#endif
}

#endif
