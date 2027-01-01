/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreAllocFailure.h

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

#ifndef _QORE_INTERN_QOREALLOCFAILURE_H
#define _QORE_INTERN_QOREALLOCFAILURE_H

#include "qore/common.h"

#include <cstdlib>
#include <new>
#include <string>

class ExceptionSink;

/** @file QoreAllocFailure.h

    How the runtime handles memory that cannot be allocated (qore#7466): the allocation of a string's or a list's
    storage fails with std::bad_alloc and leaves the value unchanged, and the std::bad_alloc becomes a Qore exception
    (MEMORY-ALLOCATION-ERROR) at the call of builtin code or at the statement that needed the memory
*/

#ifdef DEBUG
//! Makes the \a n th allocation of a string's or a list's storage of at least \a min_size bytes that follows in the
//! current thread fail with std::bad_alloc (debug builds only; qore#7466); 0 disarms it
DLLLOCAL void qore_dbg_fail_allocation(int64 n, size_t min_size);

//! true if the debug hook armed with qore_dbg_fail_allocation() makes this allocation of \a size bytes fail
DLLLOCAL bool qore_dbg_allocation_fails(size_t size);

//! Makes the \a n th creation of a hash member that follows in the current thread fail with std::bad_alloc (debug
//! builds only; qore#7466); 0 disarms it
DLLLOCAL void qore_dbg_fail_hash_member(int64 n);

//! true if the debug hook armed with qore_dbg_fail_hash_member() makes this creation of a hash member fail
DLLLOCAL bool qore_dbg_hash_member_fails();

//! Makes the \a n th allocation of the given kind in the next call of ProgramThreadHub::threadFinished() fail, in the
//! thread that ends (debug builds only; qore#8772)
/** @param n the allocation that fails, counted from the start of the call; 0 disarms the hook
    @param kind as the second argument of dbg_fail_allocation(): a negative value counts the creations of hash members,
    0 or more the allocations of a string's or a list's storage of at least that size

    @return the number of armed calls that have returned so far, for qore_dbg_wait_thread_finished()
*/
DLLLOCAL int64 qore_dbg_fail_next_thread_finished(int64 n, int64 kind);

//! Waits until more than \a done armed calls of ProgramThreadHub::threadFinished() have returned (debug builds only;
//! qore#8772)
/** @return true if the call returned, false if \a timeout_ms milliseconds passed first
*/
DLLLOCAL bool qore_dbg_wait_thread_finished(int64 done, int64 timeout_ms);

//! Returns the error that the last armed call of ProgramThreadHub::threadFinished() raised, or an empty string if it
//! raised none (debug builds only; qore#8772)
/** An armed call records its error here instead of reporting it as an unhandled exception of the thread that ends, so
    that a test sees the error without the report
*/
DLLLOCAL std::string qore_dbg_thread_finished_error();

//! Makes the next copy of an object in the current thread delete its source after the source has been checked and the
//! copy has been created, before the members are copied, as another thread can (debug builds only; qore#8772)
DLLLOCAL void qore_dbg_delete_next_copy_source();

//! Returns true once if qore_dbg_delete_next_copy_source() armed the current copy, and disarms it (debug builds only)
DLLLOCAL bool qore_dbg_copy_source_deleted_now();

//! The points where qore_dbg_fail_next_program_construction() makes the construction of a Program fail (qore#8772)
enum QoreDbgProgramConstructionFailure : int64 {
    //! after the Program has been registered and its thread hub created
    QDBG_PCF_REGISTERED = 0,
    //! after the external data has been copied from the parent: the modules' copy() and init() have run
    QDBG_PCF_EXTERNAL_DATA_COPIED = 1,
    //! as a define is recorded as not set by a host (a Program created by restricted or untrusted code only), after
    //! the external data has been copied
    QDBG_PCF_SOURCE_DEFINE = 2,
    //! as each copy of the external data is stored in the Program (copyExternalData())
    QDBG_PCF_EXTERNAL_DATA_STORE = 3,
    //! as the entry of each define is created, with its value made (newProgram() for a string value; setParent())
    QDBG_PCF_DEFINE_ENTRY = 4,
};

//! Makes the next construction of a Program in the current thread fail with std::bad_alloc when it reaches the given
//! point (a QoreDbgProgramConstructionFailure value) for the \a n th time (debug builds only; qore#8772); -1 disarms
//! it
/** No allocation that dbg_fail_allocation() can fail is made there, so a test of the release of what the construction
    made when it fails there arms this instead
*/
DLLLOCAL void qore_dbg_fail_next_program_construction(int64 point, int64 n);

class QoreProgram;
//! Returns the number of members of the family of thread-local data whose root is the root of the family of \a pgm
//! (debug builds only; qore#8772)
/** A Program whose construction fails must leave the family of its parent, or the root uses it after it has been
    freed
*/
DLLLOCAL int64 qore_dbg_program_family_members(QoreProgram* pgm);

//! Makes the next batch of declarations (QoreTypeOwnerBatch) that is made in the current thread fail with
//! std::bad_alloc after it has taken its references (debug builds only; qore#8772)
/** For a test of the release of what a construction of a Program that fails has made, whose batch fails then
*/
DLLLOCAL void qore_dbg_fail_next_type_owner_batch();

//! Returns true once if a batch failed as qore_dbg_fail_next_type_owner_batch() armed it since it was armed, and
//! disarms the hook in any case (debug builds only; qore#8772)
DLLLOCAL bool qore_dbg_type_owner_batch_failed();

//! Makes the \a n th value that an lvalue helper saves to release after its lock (LValueHelper::saveTemp()) that
//! follows in the current thread fail as if the vector that holds them could not grow (debug builds only; qore#8034);
//! 0 disarms it
DLLLOCAL void qore_dbg_fail_lvalue_temp_save(int64 n);

//! true if the debug hook armed with qore_dbg_fail_lvalue_temp_save() makes this save fail
DLLLOCAL bool qore_dbg_lvalue_temp_save_fails();

//! Makes the \a n th allocation of the setup of a call that follows in the current thread fail with std::bad_alloc
//! (debug builds only; qore#8071): of the storage of a member of a copy of a call node (FunctionCallBase) or of the
//! argument list of a call of the comparison of a sort or min()/max() of a list (do_args()); 0 disarms it
DLLLOCAL void qore_dbg_fail_call_setup(int64 n);

//! true if the debug hook armed with qore_dbg_fail_call_setup() makes this allocation of the setup of a call fail
DLLLOCAL bool qore_dbg_call_setup_fails();

//! Makes the \a n th push of a lent-state method frame (the entry into a method of a lent object) that follows in the
//! current thread fail with std::bad_alloc (debug builds only; qore#8774); 0 disarms it
DLLLOCAL void qore_dbg_fail_lent_state_frame(int64 n);

//! true if the debug hook armed with qore_dbg_fail_lent_state_frame() makes this push of a lent-state method frame fail
DLLLOCAL bool qore_dbg_lent_state_frame_fails();

//! Makes the \a n th allocation of a block of a thread's local or closure variable stack that follows in the current
//! thread fail with std::bad_alloc (debug builds only; qore#8106); 0 disarms it; see qore_dbg_stack_block_fails()
DLLLOCAL void qore_dbg_fail_stack_block(int64 n);

//! Returns the stack block allocations that the debug hook failed in the current thread, and the frame boundaries
//! whose push they failed (see qore_dbg_note_stack_block_failure()), and resets the counts (debug builds only;
//! qore#8106)
/** @param all the allocations that failed
    @param local_frame_boundary the frame boundaries of the local variable stack among them
    @param closure_frame_boundary the frame boundaries of the closure variable stack among them
*/
DLLLOCAL void qore_dbg_take_stack_block_failures(int64& all, int64& local_frame_boundary,
        int64& closure_frame_boundary);

//! Makes the \a n th AOT PARSE_REF normalization or ParseReferenceNode allocation that follows in the current
//! thread fail with std::bad_alloc (debug builds only; qore#8291); 0 disarms it
DLLLOCAL void qore_dbg_fail_aot_parse_ref_alloc(int64 n);

//! true if the debug hook armed with qore_dbg_fail_aot_parse_ref_alloc() makes this allocation fail
DLLLOCAL bool qore_dbg_aot_parse_ref_alloc_fails();

//! Makes the \a n th allocation of the state of a copy of a RuntimeConfig (its copy constructor and copy assignment)
//! that follows in the current thread fail with std::bad_alloc (debug builds only; PR #5578); 0 disarms it
DLLLOCAL void qore_dbg_fail_runtime_config_copy(int64 n);

//! true if the debug hook armed with qore_dbg_fail_runtime_config_copy() makes this allocation fail
DLLLOCAL bool qore_dbg_runtime_config_copy_fails();

//! Makes the \a n th allocation of the construction of an exception (QoreException: its call stack, a copy of its
//! location) that follows in the current thread fail with std::bad_alloc (debug builds only; qore#8452); 0 disarms it
DLLLOCAL void qore_dbg_fail_exception_construction(int64 n);

//! true if the debug hook armed with qore_dbg_fail_exception_construction() makes this allocation fail
DLLLOCAL bool qore_dbg_exception_construction_fails();
//! Makes the \a n th step that can fail of the creation of a closure or of a call reference that follows in the
//! current thread fail with std::bad_alloc (debug builds only; qore#8942): the capture of its variables, its type
//! context or the receiver of its object, the record of its origin, or the allocation of the closure itself; 0
//! disarms it
DLLLOCAL void qore_dbg_fail_closure_creation(int64 n);
//! true if the debug hook armed with qore_dbg_fail_closure_creation() makes this step of the creation fail
DLLLOCAL bool qore_dbg_closure_creation_fails();
//! a step of the creation of a closure or of a call reference that can fail: throws std::bad_alloc if the debug hook
//! armed with qore_dbg_fail_closure_creation() makes it fail (qore#8942)
DLLLOCAL inline void qore_dbg_closure_creation_fail_point() {
    if (qore_dbg_closure_creation_fails()) {
        throw std::bad_alloc();
    }
}

//! Makes the \a n th step that can fail of the creation of a value by a JIT/AOT runtime
//! helper that follows in the current thread fail with std::bad_alloc (debug builds only; qore#8958): the creation of
//! a parse, local or member hash reference, with each of the nodes that it makes before the reference exists; the
//! construction of a hashdecl, complex hash, complex list or complex buffer; fixed integer formatting, type names and
//! conversion to a number, date constants, exact string append and hash reservation; 0 disarms it
DLLLOCAL void qore_dbg_fail_rt_helper_creation(int64 n);
//! true if the debug hook armed with qore_dbg_fail_rt_helper_creation() makes this step fail
DLLLOCAL bool qore_dbg_rt_helper_creation_fails();
//! a step of the creation of a value by a runtime helper that can fail: throws
//! std::bad_alloc if the debug hook armed with qore_dbg_fail_rt_helper_creation() makes it fail (qore#8958)
DLLLOCAL inline void qore_dbg_rt_helper_creation_fail_point() {
    if (qore_dbg_rt_helper_creation_fails()) {
        throw std::bad_alloc();
    }
}

//! Makes the \a n th push of a value on a list by the runtime helper of native code that follows in the current thread
//! throw std::bad_alloc (debug builds only; qore#7466): the helper has no handler, as its own operations raise the
//! exception without one, so that the process ends at the boundary of the native code; 0 disarms it
DLLLOCAL void qore_dbg_fail_rt_helper_unhandled(int64 n);
//! true if the debug hook armed with qore_dbg_fail_rt_helper_unhandled() makes this step fail
DLLLOCAL bool qore_dbg_rt_helper_unhandled_fails();

//! Makes the \a n th DGC allocation in customDeref()/RSet/RSetHelper/RSetDerefHelper/deleteOrDefer() that follows in
//! the current thread fail with std::bad_alloc (debug builds only; qore#9057); 0 disarms it
DLLLOCAL void qore_dbg_fail_dgc_allocation(int64 n);
//! true if the debug hook armed with qore_dbg_fail_dgc_allocation() makes this step fail
DLLLOCAL bool qore_dbg_dgc_allocation_fails();
//! a DGC allocation step that can fail: throws std::bad_alloc if the debug hook armed with
//! qore_dbg_fail_dgc_allocation() makes it fail (qore#9057)
DLLLOCAL inline void qore_dbg_dgc_alloc_fail_point() {
    if (qore_dbg_dgc_allocation_fails()) {
        throw std::bad_alloc();
    }
}

//! Makes the \a n th allocation of a string's or a list's storage that follows in the current thread while an
//! exception is constructed (see QoreDbgExceptionConstructionScope) fail with std::bad_alloc (debug builds only;
//! qore#8452): the allocations of the code around the construction (the evaluation of the values of a throw, the
//! hash of a catch block) do not count; 0 disarms it; qore_dbg_fail_allocation() arms the hook for all allocations
DLLLOCAL void qore_dbg_fail_allocation_in_exception_construction(int64 n);

//! Marks the construction of an exception in the current thread for
//! qore_dbg_fail_allocation_in_exception_construction() while it exists (debug builds only; qore#8452)
class QoreDbgExceptionConstructionScope {
public:
    DLLLOCAL QoreDbgExceptionConstructionScope();
    DLLLOCAL ~QoreDbgExceptionConstructionScope();

    QoreDbgExceptionConstructionScope(const QoreDbgExceptionConstructionScope&) = delete;
    QoreDbgExceptionConstructionScope& operator=(const QoreDbgExceptionConstructionScope&) = delete;
};
#endif

//! Throws std::bad_alloc; out of line, so that the allocation functions below add only a test to the code that calls
//! them
[[noreturn]] DLLLOCAL void qore_throw_bad_alloc();

//! realloc(), which the debug hook (qore_dbg_fail_allocation()) can make fail: for the growth paths that handle the
//! failure themselves, so that the code that does not fail stays as it was
DLLLOCAL inline void* qore_realloc_or_null(void* ptr, size_t size) {
#ifdef DEBUG
    if (qore_dbg_allocation_fails(size)) {
        return nullptr;
    }
#endif
    return realloc(ptr, size);
}

//! realloc() for the storage of a value: memory that cannot be allocated fails with std::bad_alloc, and \a ptr is then
//! unchanged and still owned by the caller; \a size must not be 0
DLLLOCAL inline void* qore_realloc_or_throw(void* ptr, size_t size) {
#ifdef DEBUG
    if (qore_dbg_allocation_fails(size)) {
        throw std::bad_alloc();
    }
#endif
    void* p = realloc(ptr, size);
    if (__builtin_expect(!p, 0)) {
        qore_throw_bad_alloc();
    }
    return p;
}

//! malloc() for the storage of a value: memory that cannot be allocated fails with std::bad_alloc; \a size must not be
//! 0
DLLLOCAL inline void* qore_malloc_or_throw(size_t size) {
#ifdef DEBUG
    if (qore_dbg_allocation_fails(size)) {
        throw std::bad_alloc();
    }
#endif
    void* p = malloc(size);
    if (__builtin_expect(!p, 0)) {
        qore_throw_bad_alloc();
    }
    return p;
}

//! Raises \c MEMORY-ALLOCATION-ERROR for an allocation that failed with std::bad_alloc (qore#7466)
/** The operation that needed the memory fails with a Qore exception, which the code can catch, instead of the process
    ending with std::terminate().  If not even the exception can be allocated, the process ends with a message on
    stderr.

    @param xsink the sink to raise the exception in
    @param context what needed the memory, for the description of the exception
*/
DLLLOCAL void qore_raise_allocation_failure(ExceptionSink* xsink, const char* context) noexcept;

//! Ends the process for a std::bad_alloc that left native (JIT, AOT) code (qore#7466)
/** Called by the handler of a std::bad_alloc at a boundary of the C++ code with the native code that it calls, while
    the exception is handled.  The runtime helpers that grow a value raise \c MEMORY-ALLOCATION-ERROR themselves, so
    that the native code fails as on any exception (see QORE_RT_CATCH_ALLOCATION_FAILURE() in JITRuntime.cpp and the
    growth of lists and strings with a sink); a std::bad_alloc that reaches a boundary comes from an allocation that
    no helper handles.  Native code has no landing pads by default, so the exception left every native frame below
    the boundary, the frame that the boundary called included, without releasing its values, running its handlers
    or unlocking what it holds: the thread cannot go on, and the process ends with std::terminate(), whose handler
    reports the std::bad_alloc (qore_install_terminate_handler()), as before the exception could be raised
*/
[[noreturn]] DLLLOCAL void qore_native_allocation_failure() noexcept __attribute__((cold));

//! Installs the terminate handler that reports a std::bad_alloc that no code could handle before the process ends,
//! and holds back the memory for the exception of an allocation that fails (qore#7466); called by qore_init()
DLLLOCAL void qore_install_terminate_handler();

//! Takes the memory held back for the exception of an allocation that failed again if it was released, when there is
//! memory for it (qore#7466); called when an exception is deleted, after the code that failed has released its memory
DLLLOCAL void qore_check_allocation_failure_reserve();

#endif
