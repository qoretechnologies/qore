/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_program_private.h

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

#ifndef _QORE_QORE_PROGRAM_PRIVATE_H
#define _QORE_QORE_PROGRAM_PRIVATE_H

#define QPP_DBG_LVL 5

extern QoreListNode* ARGV, * QORE_ARGV;
extern QoreHashNode* ENV;

#include <cstdint>
#include <deque>
#include <memory>
#include <new>
#include <string_view>

#include "qore/intern/ParserSupport.h"
#include "qore/intern/QoreCompletionAnalysis.h"
#include "qore/intern/ProgramThreadHub.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/QC_AutoReadLock.h"
#include "qore/intern/QC_AutoWriteLock.h"
#include "qore/intern/QC_Program.h"
#include "qore/intern/QC_ProgramControl.h"
#include "qore/intern/ReturnStatement.h"
#include "qore/intern/StreamReader.h"
#include "qore/intern/StreamWriter.h"
#include "qore/intern/SyncParseOptions.h"
#include "qore/intern/QoreTypeAccount.h"

#include "qore/QoreDebugProgram.h"
#include "qore/QoreRWLock.h"
#include "qore/vector_map"
#include "qore/vector_set"

// Forward declaration to avoid circular includes
class QoreSandboxManager;
class ConstantReleaseList;
class CaseNode;
class QoreDeferredCaseValueNode;

// Update the process-wide fast path for prelinked AOT calls when a Program gains or loses its debugger.
DLLLOCAL void qore_aot_debug_program_change(bool attached);

//! Records that AOT code compiled without debugging (qcc -g; QORE_AOT_FLAG_DEBUGGING) is registered into the Program
/** A debugger that is attached to the Program then, or that attaches to it later, gets a warning once for the Program:
    calls in that code may give no entry and exit events, and some of its functions run their native code under a
    debugger (qore#7676).  Only the code of the Program a debugger is attached to counts: the code of a module runs in
    the module's own Program, of which a debugger attached to a Program that uses the module gets no events.

    @param pgm the Program the code is registered into
    @param label the label of the binary, named in the warning
*/
DLLLOCAL void qore_aot_note_code_without_debugging(QoreProgram* pgm, const char* label);

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <functional>
#include <map>
#include <tuple>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <set>
#include <initializer_list>

class qore_object_private;
class RObject;
class RSetHelper;

// suspends the inlined calls of the IR interpreter whose callees belong to a Program that a debugger attaches to
// (declared in QoreIR.h; issue #6473)
DLLLOCAL void qore_ir_suspend_inline_states(const void* dpgm_addr);

// the calls of the callbacks of AbstractQoreProgramExternalData: an AbstractQoreProgramExternalDataEx gets the sink,
// and a C++ exception that a legacy callback lets escape is converted into it (issue #6786)
//! returns the copy of the external data for a child Program; a copy made with an exception is released
DLLLOCAL AbstractQoreProgramExternalData* qore_ext_data_copy(const AbstractQoreProgramExternalData* data,
        QoreProgram* pgm, ExceptionSink* xsink);
//! calls init() on a copy made by qore_ext_data_copy()
DLLLOCAL void qore_ext_data_init(AbstractQoreProgramExternalData* data, ExceptionSink* xsink);
//! releases external data
DLLLOCAL void qore_ext_data_deref(AbstractQoreProgramExternalData* data, ExceptionSink* xsink);

typedef vector_map_t<int, unsigned> ptid_map_t;
//typedef std::map<int, unsigned> ptid_map_t;

typedef std::vector<AbstractStatement*> stmt_vec_t;

class QoreParseLocationHelper {
public:
    DLLLOCAL QoreParseLocationHelper(const char* file, const char* src = nullptr, int offset = 0) {
        // cls and ns are output vars
        thread_set_class_and_ns(nullptr, nullptr, cls, ns);
        beginParsing(file, nullptr, src, offset);
    }

    DLLLOCAL ~QoreParseLocationHelper() {
        endParsing();
        thread_set_class_and_ns(cls, ns);
    }

private:
    // issue #3596: clear & restore class and ns ctx
    const qore_class_private* cls;
    qore_ns_private* ns;
};

// expression type
typedef StatementBlock* q_exp_t;

// Local-variable arena: owns the LocalVar objects created via
// `qore_program_private::createLocalVar` for the lifetime of the
// Program.  Previously a `safe_dslist<LocalVar*>` with per-element
// `new LocalVar` + list-node allocation; replaced with a
// `std::deque<LocalVar>` because:
//
//   1. AOT batch loading allocates millions of LocalVars during
//      `setupFromAOTMetadata` (~5 per variant × 656k variants for
//      qwf), and the per-element malloc+list-push was ~30% of
//      readAndSetupVariantSignature time.
//   2. `std::deque` gives stable pointers across push_back (unlike
//      `std::vector`), so existing consumers that hold `LocalVar*`
//      keep working.  Deque allocates chunks (~4KB) rather than
//      one allocation per LocalVar → amortized O(1) without the
//      per-element allocator overhead.
//   3. Deque's destructor destroys the LocalVars in-place when the
//      Program ends — replaces the manual `for (auto v : ...) delete v`
//      loop in the old `LocalVariableList` dtor.
//
// Appends are protected by runtime_metadata_lock: lazy AOT contexts can allocate
// locals concurrently with module loading. No runtime thread iterates the arena;
// teardown clears it only after all Program users have left.
class LocalVariableList : private std::deque<LocalVar> {
public:
    using std::deque<LocalVar>::size;
    using std::deque<LocalVar>::empty;
    using std::deque<LocalVar>::begin;
    using std::deque<LocalVar>::end;
    using std::deque<LocalVar>::iterator;
    using std::deque<LocalVar>::const_iterator;

    DLLLOCAL LocalVar* emplace(const char* name, const QoreTypeInfo* typeInfo) {
        std::deque<LocalVar>::emplace_back(name, typeInfo);
        return &std::deque<LocalVar>::back();
    }

    DLLLOCAL void clear() {
        std::deque<LocalVar>::clear();
    }
};

#include "qore/intern/ThreadLocalVariableData.h"
#include "qore/intern/ThreadClosureVariableStack.h"
#include "qore/intern/QoreDataBreakpoint.h"
#include "qore/intern/QoreValueExceptionOps.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/QoreDiagnosticOutput.h"

struct ThreadLocalProgramData {
public:
    // local variable data slots
    ThreadLocalVariableData lvstack;
    // closure variable stack
    ThreadClosureVariableStack cvstack;
    // current thread's time zone locale (if any)
    const AbstractQoreZoneInfo* tz = nullptr;
    // the "time zone set" flag
    bool tz_set : 1;

    // top-level vars instantiated (for backwards compatibility, true if inst_count > 0)
    bool inst : 1;

    //! the Program's thread initialization code has not yet run for the thread
    /** Set when the thread's data is created for a runtime entry, and cleared when the code runs on the thread's
        first entry that succeeds: an entry whose thread entry handler fails runs none of the Program's code, so the
        initialization code runs on the next entry (see design/program-thread-entry-handlers.md).
    */
    bool thread_init_pending : 1;

    // number of top-level local variables instantiated (for REPL mode)
    unsigned inst_count = 0;

    // declaration order counter for proper destruction order (issue #5168)
    uint64_t var_order_counter = 0;

    //! the Program that this thread-local data belongs to
    /** Code of a Program runs only with the thread-local data of that Program (qore#6185)
    */
    QoreProgram* const pgm;

    DLLLOCAL ThreadLocalProgramData(QoreProgram* pgm) : tz_set(false), inst(false), thread_init_pending(false),
            inst_count(0), pgm(pgm) {
        assert(pgm);
        printd(5, "ThreadLocalProgramData::ThreadLocalProgramData() this: %p pgm: %p\n", this, pgm);
    }

    DLLLOCAL ~ThreadLocalProgramData() {
        printd(5, "ThreadLocalProgramData::~ThreadLocalProgramData() this: %p, rs: %d\n", this, runState);
        if (dbg_attach_frames_registered) {
            dbgReleaseAttachFrames();
        }
        if (dbg_block_chain) {
            dbgReleaseBlocks();
        }
        assert(lvstack.empty());
        assert(cvstack.empty());
    }

    //! Returns the next declaration order value
    DLLLOCAL uint64_t getNextVarOrder() {
        return ++var_order_counter;
    }

    //! Finalizes variables in reverse declaration order (issue #5168)
    /** Collects values from both lvstack and cvstack, sorts by declaration order,
        and finalizes in reverse order to ensure proper destruction semantics.
    */
    DLLLOCAL void finalize(SafeDerefHelper& sdh) {
        // Collect all values with their declaration order
        typedef std::pair<uint64_t, QoreValue> OrderedValue;
        std::vector<OrderedValue> ordered_values;

        // Collect from lvstack
        lvstack.collectForFinalize(ordered_values);

        // Collect from cvstack
        cvstack.collectForFinalize(ordered_values);

        // Sort by declaration order in descending order (reverse declaration order)
        std::sort(ordered_values.begin(), ordered_values.end(),
            [](const OrderedValue& a, const OrderedValue& b) {
                return a.first > b.first;  // descending order = reverse declaration order
            });

        // Finalize in sorted order
        for (auto& ov : ordered_values) {
            sdh.deref(ov.second);
        }
    }

    DLLLOCAL void del(ExceptionSink* xsink) {
        // the records of the frames that were running when a debugger attached leave the thread's count (#6602)
        dbgDropAttachFrames(0);
        // the watches of the thread's local variables end with its data, and the watches of thread_local variables
        // drop its snapshots (qore#5565)
        dbgDropDataWatches();
        lvstack.del(xsink);
        cvstack.del(xsink);
        delete this;
    }

    DLLLOCAL void setTZ(const AbstractQoreZoneInfo* n_tz) {
        tz_set = true;
        tz = n_tz;
    }

    DLLLOCAL void clearTZ() {
        tz_set = false;
        tz = 0;
    }

    /*
    DLLLOCAL void setEnable(bool n_enabled) {
        enabled = n_enabled;
        if (!enabled) {
            runState = DBG_RS_RUN;
            functionCallLevel = 0;
        }
    }
    */

    /**
        Data local for each program and thread. dbgXXX function are called from
        AbstractStatement places when particular action related to debugging is taken.
        xsink is passed as debugger can raise exception to be passed to program.
        When dbgXXX function is executed then runState is tested unless is DBG_RS_STOPPED
        then is set to DBG_RS_STOPPED. It's simple lock and debugging is disabled
        till returns from this event handler. To be precise it should be
        locked by an atomic lock but it is good enough not to break performance.
    */

    /**
        Executed when starting thread or thread context first time for given program
    */
    DLLLOCAL void dbgAttach(ExceptionSink* xsink);
    /**
        Executed from any thread when terminated to detach program
    */
    DLLLOCAL void dbgDetach(ExceptionSink* xsink);
    //! Removes the THREAD-CANCELLED exception that ends a thread of a Program that a debugger ends
    /** Executed when the thread has left the Program, before its unhandled exceptions are reported; the debugger
        cancels the threads to end the Program, so that their end is not an error (see
        QoreDebugProgram::setProgramTerminating())
    */
    DLLLOCAL void dbgClearTermination(ExceptionSink& xsink);
    /**
        Executed every step in BlockStatement.
        @param statement is step being processed
        @return 0 as neutral value or RC_RETURN/BREAK/CONTINUE to terminate block
    */
    DLLLOCAL int dbgStep(const StatementBlock* blockStatement, const AbstractStatement* statement, ExceptionSink* xsink);
    /**
        Executed for source-stripped IR synthetic block markers.  These markers
        provide AST-compatible onBlock events while stepping, but must not be
        used for run-to-statement or breakpoint matching because their metadata
        identity is line-derived and can collide with the real statement marker.
    */
    DLLLOCAL int dbgSyntheticBlockStep(const StatementBlock* blockStatement, ExceptionSink* xsink);
    /**
        Executed when a function is entered. If step-over is requested then flag is cleared not to break
    */
    DLLLOCAL void dbgFunctionEnter(const StatementBlock* statement, ExceptionSink* xsink);
    /**
        Executed when a function is exited.
    */
    DLLLOCAL void dbgFunctionExit(const StatementBlock* statement, QoreValue& returnValue, ExceptionSink* xsink);
    /**
        Executed when an exception is raised.
    */
    DLLLOCAL void dbgException(const AbstractStatement* statement, ExceptionSink* xsink);
    /**
        Executed when a thread or program is exited.
    */
    DLLLOCAL void dbgExit(const StatementBlock* statement, QoreValue& returnValue, ExceptionSink* xsink);

    /**
        Executed from any thread to break running program
    */
    DLLLOCAL void dbgBreak() {
        printd(5, "ThreadLocalProgramData::dbgBreak(), this: %p\n", this);
        breakFlag.store(true, std::memory_order_release);
    }
    /**
        Executed from any thread to set pending attach flag
    */
    //! offers the thread to the debugger again on its next entry (#3293)
    DLLLOCAL void dbgClearDontAttach() {
        dbg_dont_attach.store(false, std::memory_order_release);
    }

    DLLLOCAL void dbgPendingAttach() {
        printd(5, "ThreadLocalProgramData::dbgPendingAttach(), this: %p\n", this);
        attachFlag.store(1, std::memory_order_release);
    }
    /**
        Executed from any thread to set pending detach flag
    */
    DLLLOCAL void dbgPendingDetach() {
        printd(5, "ThreadLocalProgramData::dbgPendingDetach(), this: %p\n", this);
        attachFlag.store(-1, std::memory_order_release);
    }

    /**
        Check if attached to debugger
    */
    DLLLOCAL bool dbgIsAttached() {
        return /*runState != DBG_RS_STOPPED &&*/ runState != DBG_RS_DETACH;
    }

    //! inlined explicitly: the IR interpreter tests it for each instruction of a function that can be debugged, and
    //! GCC's decision to inline it depended on the size of the libqore unit (qore#8024; tools/hot-inlining.txt)
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool runtimeCheck() const {
        return runState != DBG_RS_DETACH
            || attachFlag.load(std::memory_order_acquire)
            || breakFlag.load(std::memory_order_acquire);
    }

    DLLLOCAL bool hasBreakFlag() const {
        return breakFlag;
    }

    //! the number of the data breakpoints of the thread's local variables in the Program that are in scope, enabled
    //! or not (qore#5565)
    /** Changed by the Program's registry of data breakpoints under its lock, also from other threads; the thread
        compares them at its events and ends them when their frames end, and its data ends them before it is deleted
        (dbgDropDataWatches())
    */
    std::atomic<unsigned> dbg_data_watches{0};

    //! true if the thread wrote watched global variables or members at the events of the Program that its set of
    //! writes could not hold since its last event of the Program, which then compares all its data breakpoints of
    //! global variables and members (qore#5565); read and written only by the thread
    bool dbg_writes_overflow = false;

    //! Makes the function exit event of a frame running native code that returns (issue #6602)
    /** Called by qore_jit_debug_frame_return() while the frame is the top of the call stack (\a top); the frame
        makes its exit event if it was running when the debugger attached

        @param block the frame's block, if known, else the one recorded at the attach
        @param val the frame's return value: the debugger cannot change it
    */
    DLLLOCAL void dbgNativeFrameReturn(const QoreStackLocation* top, const StatementBlock* block, const QoreValue& val,
            ExceptionSink* xsink);

private:
    //! The frames of the Program's code that were running when the debugger attached (issue #6602)
    /** Native code makes no function exit event: the frame makes it when it returns normally into the C++ code that
        called it (dbgNativeFrameReturn()), and, when it ends with an exception, with no value at the next event of
        the debugger in the thread (dbgCheckAttachFrames()), as the interpreters make it when the exception leaves the
        frame.  A frame of the AST or IR interpreter makes its own exit event, and its record is removed then
        (dbgFunctionExit()).

        The records (the outermost frame first) are kept in lib/QoreProgram.cpp, in a table and in a type that have
        internal linkage: a std::vector of a debug-only type held here made libqore export every instance of the
        vector that the debug code uses, and hiding the type made GCC warn (-Wattributes) for this struct and for each
        type that holds it (qore#8604).  Only the thread that runs with this data reads and writes the records.
    */
    //! the count of the recorded frames (dbgRecordAttachFrames(), dbgDropAttachFrames())
    size_t dbg_attach_frame_count = 0;
    //! true if the table of the records has an entry for this data, to be removed by dbgReleaseAttachFrames()
    bool dbg_attach_frames_registered = false;
    //! the count of the records of all Programs in the thread (qore_jit_debug_frame_count()), set when frames are
    //! recorded; the native returns keep the exit events requested while it is not zero
    std::atomic<int>* dbg_frame_count = nullptr;

    //! records the frames of the Program's code on the thread's call stack when the debugger attaches
    DLLLOCAL void dbgRecordAttachFrames();

    //! makes the exit events of the frames that were running when the debugger attached and have left the call stack
    DLLLOCAL void dbgCheckAttachFrames(ExceptionSink* xsink) {
        if (dbg_attach_frame_count) {
            dbgFlushReturnedFrames(xsink);
        }
    }

    //! the result of dbgFlushReturnedFrames()
    struct DLLLOCAL DbgAttachFlushResult {
        //! the number of the recorded frames that are still on the call stack
        size_t live = 0;
        //! true if the innermost of them is the location asked about
        bool top_matches = false;
        //! the block of the innermost of them, if known, when it is the location asked about
        const StatementBlock* top_block = nullptr;
    };

    //! makes the exit events of the recorded frames that are no longer on the call stack, innermost first
    /** The innermost frame that is left is compared with \a match while the records are at hand, so that the caller
        does not take the table of the records again

        @param match the location that the innermost recorded frame that is left is compared with, if any
    */
    DLLLOCAL DbgAttachFlushResult dbgFlushReturnedFrames(ExceptionSink* xsink,
            const QoreStackLocation* match = nullptr);

    //! removes the records after the first \a keep ones and updates the thread's count
    DLLLOCAL void dbgDropAttachFrames(size_t keep);

    //! removes the records, and the entry of this data in the table of the records
    DLLLOCAL void dbgReleaseAttachFrames();

    //! the function exit event, without the check of the frames that were running when the debugger attached
    DLLLOCAL void dbgFunctionExitIntern(const StatementBlock* statement, QoreValue& returnValue,
            ExceptionSink* xsink);

    //! compares the data breakpoints that the thread checks at an event, and stops if a watched value changed
    /** Called at a debugger event of the thread (not stopped, not detached) when the Program has data breakpoints
        (qore#5565); the stop calls QoreDebugProgram::onDataBreakpoint()

        @param statement the statement of the event
    */
    DLLLOCAL void dbgDataBreakpoints(const AbstractStatement* statement, ExceptionSink* xsink);

    //! takes the snapshots of the data breakpoints that the thread checks after a stop, without stopping (qore#5565)
    /** Called when a callback of the debugger returns: the values that the debugger set while the thread was stopped
        (in the thread, as the commands of a stopped thread run in it) do not stop the thread; the data breakpoints
        are compared before each stop of the debugger events that compare them
    */
    DLLLOCAL void dbgDataBreakpointsResync(ExceptionSink* xsink);

    //! ends the data breakpoints of the thread's local variables when its data is deleted, and drops its snapshots of
    //! the values of the thread_local variables that the Program watches (qore#5565)
    DLLLOCAL void dbgDropDataWatches();

    //! tells the debugger that data breakpoints of the thread's local variables ended with the scope of their
    //! variables (qore#5565); see QoreDebugProgram::onDataBreakpointExpired()
    /** Called in the thread with no lock held when a frame exit or a comparison ended them; the exceptions of the
        debugger's callback are ignored, as the debugged code does not stop there
    */
    DLLLOCAL void dbgDataBreakpointsExpired(const std::vector<unsigned>& ids);

    // not implemented
    DLLLOCAL ThreadLocalProgramData(const ThreadLocalProgramData& old) = delete;

    // thread debug types, field is read/write only in thread being debugged, no locking is needed
    DebugRunStateEnum runState = DBG_RS_DETACH;
    //! set when the debugger does not want the thread (DBG_RS_DONT_ATTACH): it is not offered to the debugger again
    /** Cleared when the Program's debugger changes and by DebugProgram::attachThread(), in other threads; the data
        and the flag end with the thread, so a thread that gets the same TID later is offered again (#3293)
    */
    std::atomic<bool> dbg_dont_attach{false};
    // used to implement "to to statement" debugger command, reset it when program is interrupted
    const AbstractStatement* runToStatement = nullptr;
    // when stepover or until return we need calls function calls
    int functionCallLevel = 0;


    DLLLOCAL inline void setRunState(DebugRunStateEnum rs, const AbstractStatement* rts) {
        // the debugger does not want the thread: it is detached and not offered again (#3293)
        if (rs == DBG_RS_DONT_ATTACH) {
            runState = DBG_RS_DETACH;
            runToStatement = nullptr;
            dbg_dont_attach.store(true, std::memory_order_release);
            return;
        }
        assert(rs < DBG_RS_STOPPED); // DBG_RS_STOPPED is wrong value when program is running
        if (rs == DBG_RS_UNTIL_RETURN) {
            functionCallLevel = 1;  // function called only when runState is not DBG_RS_UNTIL_RETURN
        }
        printd(5, "ThreadLocalProgramData::setRunState(), this: %p, rs: %d->%d, rts: %p\n", this, runState, rs, rts);
        runState = rs;
        runToStatement = rts;
    }

    //! Returns true if a statement is the statement to run to
    /** While stepping over, only a statement of the stepped code itself is, not one in the code that it calls, so that
        stepping over with the entry of a function as the statement to run to stops when the stepped code calls the
        function, not when a function that it calls does
    */
    DLLLOCAL inline bool isRunToStatement(const AbstractStatement* st) const {
        return st == runToStatement && (runState != DBG_RS_STEP_OVER || !functionCallLevel);
    }
    // set to true by any process do break running program asap
    std::atomic<bool> breakFlag{false};
    // called from running thread
    DLLLOCAL inline void checkBreakFlag() {
        if (runState != DBG_RS_DETACH && breakFlag.exchange(false, std::memory_order_acq_rel)) {
            if (runState != DBG_RS_STOPPED) {
                runState = DBG_RS_STEP;
            }
            printd(5, "ThreadLocalProgramData::checkBreakFlag(), this: %p, rs: %d\n", this, runState);
        }
    }
    // to call onAttach when debug is attached or detached, -1 .. detach, 1 .. attach
    std::atomic<int> attachFlag{0};
    DLLLOCAL inline void checkAttach(ExceptionSink* xsink) {
        int flag = attachFlag.load(std::memory_order_acquire);
        if (flag && runState != DBG_RS_STOPPED) {
            if (flag > 0) {
                dbgAttach(xsink);
            } else if (flag < 0) {
                dbgDetach(xsink);
            }
            attachFlag.compare_exchange_strong(flag, 0, std::memory_order_acq_rel);
        }
    }

    // the members for the jumps that a debugger requests (qore#5566), at the end: the offsets of the members before
    // them, which the step checks of the AST interpreter read in every block, are unchanged
public:
    //! opaque pointer to the per-thread AST block chain (DbgBlockChain in lib/QoreProgram.cpp), allocated on first push
    //! while a debugger is attached (qore#5566, qore#8563)
    /** Kept as void* pointing to an anonymous-namespace struct in lib/QoreProgram.cpp so libqore exports no
        std::vector instances of a debug-only type and emits no visibility or subobject-linkage warnings.  Only the
        thread that owns this data changes it, without a lock except while it is stopped at a step event
        (dbg_stop_block is set): code that the debugger's callback runs on the thread then pushes and pops its
        entries under dbg_jump_lock, as the debugger reads it in another thread (dbgSetJump(), qore#9061); that code
        sets the statements of only the entries that it pushed, above the entry of the stop, which dbgSetJump() does
        not read.
    */
    void* dbg_block_chain = nullptr;
    //! adds an entry for \a block (or nullptr for the start of a frame) to the thread's AST block chain
    /** @return true if the entry was pushed (with its index in \a idx), false on allocation failure
    */
    DLLLOCAL bool dbgPushBlock(const StatementBlock* block, size_t& idx);
    //! removes the entry at \a idx (and any inner entries) from the thread's AST block chain
    DLLLOCAL void dbgPopBlock(const StatementBlock* block, size_t idx);
    //! records the statement currently executing in the block at \a idx
    DLLLOCAL void dbgSetCurrentStatement(size_t idx, const AbstractStatement* st);
    //! deletes the thread's AST block chain when this data is destroyed
    DLLLOCAL void dbgReleaseBlocks();
    //! dbgPushBlock() and dbgPopBlock() while the thread is stopped at a step event (dbg_stop_block): the entries
    //! are pushed and popped under dbg_jump_lock then, as the debugger reads the chain in another thread (qore#9061)
    DLLLOCAL __attribute__((noinline, cold)) bool dbgPushBlockStopped(const StatementBlock* block, size_t& idx);
    DLLLOCAL __attribute__((noinline, cold)) void dbgPopBlockStopped(size_t idx);
    //! guards the step stop and the jump target below, which the debugger reads and sets in another thread while the
    //! thread waits in DebugProgram::onStep(), and dbg_block_chain while the thread is stopped (qore#9061)
    std::mutex dbg_jump_lock;
    //! the block of the step stop that the debugger handles now, or nullptr
    /** Only the thread that owns this data sets it (under dbg_jump_lock), so the thread reads it without the lock
    */
    const StatementBlock* dbg_stop_block = nullptr;
    //! the entry in dbg_block_chain of the block of the step stop, if dbg_stop_ast
    size_t dbg_stop_depth = 0;
    //! true if the step stop is in a block of the AST interpreter that dbg_block_chain has
    bool dbg_stop_ast = false;
    //! the statement that the thread continues at, which the debugger requested at the step stop (qore#5566)
    const AbstractStatement* dbg_jump_target = nullptr;
    //! true if the jump was requested at the step stop that the debugger handles now: the stop's step event then
    //! leaves its block (a stop in an exit handler that the jump runs does not)
    bool dbg_jump_new = false;
    //! the entry in dbg_block_chain of the start of the frame of the jump target, or SIZE_MAX for top-level code: the
    //! jump ends with its frame (an exception that leaves the frame before the target is reached)
    size_t dbg_jump_frame = SIZE_MAX;

    //! sets the statement that the thread continues at when the step stop that the debugger handles ends
    /** @param check_only only checks that the jump would be taken, without requesting it

        @return 0 for OK, -1 if the jump is refused, with the reason in \a reason
    */
    DLLLOCAL int dbgSetJump(const AbstractStatement* target, std::string& reason, bool check_only = false);

    //! returns the requested jump target if it is a statement of \a block, and takes the request (qore#5566)
    DLLLOCAL const AbstractStatement* dbgTakeJump(const StatementBlock* block);

    //! true while the AST interpreter's step event runs (dbgStepAst()): only its stops can take a jump (qore#5566)
    bool dbg_ast_step = false;

    //! the step event of a statement of the AST interpreter, whose stop can take a jump (qore#5566)
    DLLLOCAL int dbgStepAst(const StatementBlock* blockStatement, const AbstractStatement* statement,
            ExceptionSink* xsink) {
        struct AstStepGuard {
            bool& flag;
            explicit AstStepGuard(bool& f) : flag(f) {
                flag = true;
            }
            ~AstStepGuard() {
                flag = false;
            }
        } guard(dbg_ast_step);
        return dbgStep(blockStatement, statement, xsink);
    }

};

// maps from thread handles to thread-local data
typedef vector_map_t<ThreadProgramData*, ThreadLocalProgramData*> pgm_data_map_t;
//typedef std::map<ThreadProgramData*, ThreadLocalProgramData*> pgm_data_map_t;

// map for "defines" in programs
typedef vector_map_t<std::string, QoreValue> dmap_t;
//typedef std::map<std::string, QoreValue> dmap_t;

class AbstractQoreZoneInfo;

class ltpgm {
public:
    DLLLOCAL bool operator()(const QoreProgramLocation* p1, const QoreProgramLocation* p2) const {
        assert(p1);
        assert(p2);

        return *p1 < *p2;
    }
};

struct pgmloc_vec_t : public std::vector<QoreProgramLocation*> {
    DLLLOCAL ~pgmloc_vec_t() {
        clear();
    }

    DLLLOCAL void clear() {
        for (auto& i : *this) {
            delete i;
        }
        //std::for_each(begin(), end(), simple_delete<QoreProgramLocation>());
        std::vector<QoreProgramLocation*>::clear();
    }
};

class SwitchStatement;
class qore_program_private;

#ifdef DEBUG
//! Throws a C++ exception from a parse of the Program armed by dbg_parse_with_cxx_exception() (debug builds, tests)
DLLLOCAL void qore_dbg_parse_throw_point(const QoreProgram* pgm);
//! Stops a parse of the Program at the gate armed by dbg_arm_parse_start_gate() (debug builds, tests; see below)
DLLLOCAL int qore_dbg_parse_start_gate(const QoreProgram* pgm, ExceptionSink* xsink);
//! Called by the parsing thread when scoped options of the given kind are in effect (debug builds, tests); see
//! dbg_arm_parse_scope_gate()
DLLLOCAL void qore_dbg_parse_scope_begin(QoreProgram* pgm, const char* kind);
//! Called by the parsing thread when scoped options of the given kind have ended (debug builds, tests)
DLLLOCAL void qore_dbg_parse_scope_end(QoreProgram* pgm, const char* kind);
#endif

//! Refuses a value of \a pgm that code restricted from external information fetched by name (a global variable, the
//! result of an expression) if it holds code of a Program that may read external information and that is not the
//! calling code's own (qore#7693)
/** Code is a closure, a call reference or an object (whose methods are code), also in a hash or a list, or through a
    weak reference.  Such code, called later by the restricted code, would run in its Program and answer its requests
    of information for the host: a value that the host's code hands out is the host's choice, but one fetched by name
    is the borrower's, so it fails closed.

    @return 0 if the value may be given, -1 if \c SANDBOX-ACCESS-ERROR was raised
*/
DLLLOCAL int qore_program_check_fetched_code_value(const QoreProgram* pgm, const QoreValue& val, const char* what,
        ExceptionSink* xsink);

//! Refuses code that code restricted from external information writes (an expression, source parsed into the
//! Program) in \a pgm if the Program is not restricted from it itself and is not the calling code's own (qore#7693)
/** The code, written by the restricted code, would run as the Program's code: what it returns or its side effects
    (code of the Program stored in a container of the restricted code, passed to its callback) could hand out code
    that answers for the host, which no check of a value can see; it fails closed.

    @param pgm the Program that the code would be compiled into
    @param what the action refused, for the message (ex: "create an expression")
    @param xsink for the exception

    @return 0 if the code may be created, -1 if \c SANDBOX-ACCESS-ERROR was raised
*/
DLLLOCAL int qore_program_check_code_creation(const QoreProgram* pgm, const char* what, ExceptionSink* xsink);

//! Returns true if module cleanup has closed module-lifetime Programs to the current thread (qore#8252)
DLLLOCAL bool qore_module_programs_closed_current();
//! Records a module-entry refusal on the current thread and raises PROGRAM-ERROR on \a xsink if non-null (qore#8252)
DLLLOCAL void qore_raise_module_programs_closed_current(ExceptionSink* xsink);
//! Refuses code of the deleted Program of a module in a thread that module cleanup has closed those Programs to
/** This is the refusal of qore_raise_module_programs_closed_current(), as for an entry into the Program before it is
    deleted; the Program of a module is told by its ID, which the code keeps when the Program has released it.  The
    deletion of any other Program is an error of the caller also then, which the caller of this function raises.

    @param id the ID of the Program, or 0 if it is not known
    @param xsink for the exception

    @return true if the exception was raised, false if the Program is not a module's or the Programs of the modules
    are not closed to the thread

    The caller must not hold any Program's plock
*/
DLLLOCAL bool qore_refuse_deleted_module_program(qore_program_id_t id, ExceptionSink* xsink);
//! Raises the PROGRAM-ERROR that refuses code whose Program is being deleted or has been deleted
/** For the Program of a module this can be the refusal of qore_refuse_deleted_module_program()

    @param id the ID of the Program, or 0 if it is not known
    @param xsink for the exception, which is always raised

    The caller must not hold any Program's plock
*/
DLLLOCAL void qore_raise_program_deleted(qore_program_id_t id, ExceptionSink* xsink);
//! Returns the description of the module-programs-closed PROGRAM-ERROR (qore#8252)
DLLLOCAL const char* qore_module_programs_closed_desc();

#ifdef DEBUG
//! test hook: returns the number of rounds that the teardowns of Programs have made to delete the objects that only
//! their constants hold (qore_program_private::deleteConstantOnlyObjects() calls that found an object; qore#8792)
DLLLOCAL int64 qore_dbg_program_constant_only_rounds();
DLLLOCAL void qore_dbg_program_plock_enter();
DLLLOCAL void qore_dbg_program_plock_leave();
//! returns true if the thread is in a section with a Program's lock held that a QoreDbgProgramPlockGuard marks
DLLLOCAL bool qore_dbg_program_plock_held();

struct QoreDbgProgramPlockGuard {
    DLLLOCAL QoreDbgProgramPlockGuard() { qore_dbg_program_plock_enter(); }
    DLLLOCAL ~QoreDbgProgramPlockGuard() { qore_dbg_program_plock_leave(); }
};

//! test hook: called with the Program's lock held when its teardown waits for a batch JIT compile's hold (qore#5874)
DLLLOCAL void qore_program_dbg_teardown_waits_for_compile_hold();
//! test hook: holds the next batch collection or effect analysis of the named root function after it has held a
//! Program other than the root function's (qore#5874); "collection" below means either
DLLLOCAL void qore_dbg_hold_batch_collection(const char* func);
//! test hook: waits until the armed batch collection is held; returns false on timeout
DLLLOCAL bool qore_dbg_wait_batch_collection_held(int64 timeout_ms);
//! test hook: waits until a Program's teardown waits for a batch collection's hold; returns false on timeout
DLLLOCAL bool qore_dbg_wait_teardown_compile_hold(int64 timeout_ms);
//! test hook: lets the held batch collection continue; returns false if it did not continue before the timeout
DLLLOCAL bool qore_dbg_continue_batch_collection(int64 timeout_ms);
//! test hook: counts the holds refused to the collections of the named root function until the count is read
DLLLOCAL void qore_dbg_count_batch_collection_refusals(const char* func);
//! test hook: returns the number of holds refused since qore_dbg_count_batch_collection_refusals() and disarms it
DLLLOCAL int64 qore_dbg_get_batch_collection_refusals();
//! test hook: records a hold refused to the collection of \a root (a function name with its unique suffix)
DLLLOCAL void qore_dbg_batch_collection_refused(const std::string& root);
#endif

//! the changes of records that a test can hold a thread inside of (debug builds; see dbg_hold_program_record_change())
enum QoreProgramRecordSite {
    //! a thread's first entry into a Program, as the Program is added to the thread's Programs (ThreadProgramData)
    QPRS_THREAD_PROGRAMS = 0,
    //! a thread's first thread-local data in a Program family, as it is added to the thread's data
    QPRS_THREAD_DATA = 1,
    //! a lock of a Program's parse options (QoreProgram::lockOptions()), under the Program's options mutex
    QPRS_PARSE_OPTION_LOCK = 2,
    //! a feature added to a Program (a module loaded into it)
    QPRS_FEATURES = 3,
    //! a Program added to a debug program
    QPRS_DEBUG_PROGRAMS = 4,
    //! a breakpoint assigned to a Program
    QPRS_BREAKPOINTS = 5,
    //! after a thread's first entry into a Program has been recorded, with its references (no lock held)
    QPRS_THREAD_PROGRAMS_DONE = 6,
    //! when a Program being cleared starts clearing the data of its threads (no lock held)
    QPRS_THREAD_DATA_CLEAR_START = 7,
    //! after a Program being cleared has cleared the data of a thread in it (no lock held)
    QPRS_THREAD_DATA_CLEARED = 8,
    //! after a Program being cleared has deleted the data of a thread in it, before it releases its reference to
    //! the thread's Program data (no lock held)
    QPRS_THREAD_DATA_DELETED = 9,
    //! a call into a debug program, before it is counted (no lock held)
    QPRS_DEBUG_CALL_UNCOUNTED = 10,
    //! a background thread that has started, as it is added to the threads of the Program's thread events
    QPRS_HUB_THREAD_STARTED = 11,
    //! a background thread that has ended, as it is removed from the threads of the Program's thread events
    QPRS_HUB_THREAD_ENDED = 12,
    //! a cancel request, as it is added to the record of a background thread
    QPRS_HUB_THREAD_CANCELLED = 13,
    //! a subscription to the thread events of a Program, as it is added
    QPRS_HUB_SUBSCRIBED = 14,
    //! a subscription to the thread events of a Program, as it is removed
    QPRS_HUB_UNSUBSCRIBED = 15,
    //! the interest of a subscription in ACTIVITY events, after it is removed and before the subscription is (no stripe
    //! lock held)
    QPRS_HUB_INTEREST_REMOVED = 16,
    //! the thread events of a Program being closed, before CLOSED is published (no stripe lock held)
    QPRS_HUB_CLOSING = 17,
    //! a cancel request of a background thread, before CANCEL_REQUESTED is published (no stripe lock held)
    QPRS_HUB_CANCEL_PUBLISHING = 18,
};

#ifdef DEBUG
//! calls the test hook of a change of a record of a Program; see qore_program_private_base::dbgRecordChange()
#define QORE_DBG_RECORD_CHANGE(site, pp) qore_program_private_base::dbgRecordChange(site, pp, -1)
//! as QORE_DBG_RECORD_CHANGE() for a change that concerns a given thread
#define QORE_DBG_RECORD_CHANGE_TID(site, pp, tid) qore_program_private_base::dbgRecordChange(site, pp, tid)
#else
#define QORE_DBG_RECORD_CHANGE(site, pp)
#define QORE_DBG_RECORD_CHANGE_TID(site, pp, tid)
#endif

//! returns the execution mode requested for the process in \a mode, if any (see qore_set_default_exec_mode())
/** @return true if a mode was requested for the process
*/
DLLLOCAL bool qore_get_default_exec_mode(qore_exec_mode_t& mode);

//! The result of qore_program_private::tryHoldForCreation() (qore#9565)
enum class QoreProgramCreationHold : unsigned char {
    //! the Program was deleted
    Deleted,
    //! a hold was taken
    Held,
    //! the thread keeps the Program from being torn down, or tears it down itself
    NotNeeded,
};

class qore_program_private_base;

//! Set while this thread initializes a deferred closure (QoreClosureParseNode::parseInitDeferred())
/** Thread-local, as a closure that is committed can be initialized while another thread parses code in its Program
*/
class QoreDeferredCodeInitHelper {
public:
    DLLLOCAL QoreDeferredCodeInitHelper(const qore_program_private_base* pp, bool committed) : pp(pp),
            committed(committed), prev(top) {
        top = this;
    }

    DLLLOCAL ~QoreDeferredCodeInitHelper() {
        top = prev;
    }

    QoreDeferredCodeInitHelper(const QoreDeferredCodeInitHelper&) = delete;
    QoreDeferredCodeInitHelper& operator=(const QoreDeferredCodeInitHelper&) = delete;

    //! Returns true if the closure of the given Program that this thread initializes now is committed
    DLLLOCAL static bool isCommitted(const qore_program_private_base* pp) {
        for (const QoreDeferredCodeInitHelper* i = top; i; i = i->prev) {
            if (i->pp == pp) {
                return i->committed;
            }
        }
        return false;
    }

private:
    //! the Program that the closure belongs to
    const qore_program_private_base* pp;
    bool committed;
    const QoreDeferredCodeInitHelper* prev;

    DLLLOCAL static thread_local constinit const QoreDeferredCodeInitHelper* top;
};

class qore_program_private_base {
    friend class QoreProgramAccessHelper;

public:
    //! Protects Program-owned local, string, and AOT signature metadata (the unique locations are protected by the
    //! stripe lock alone; see getLocation()).
    /** Recursive because signature interning allocates locals through createLocalVar().
        Hold only around metadata operations, never namespace lookup or user execution.
    */
    std::recursive_mutex runtime_metadata_lock;

    LocalVariableList local_var_list;

    //! Interned `argv` LocalVar shared across every AOT-deserialized variant.
    //! Every variant passes the identical `("argv", autoListOrNothingTypeInfo)`
    //! pair to createLocalVar — in qwf that's 656 k variants × 1 = 656 k
    //! emplaces on the shared deque.  Sharing one LocalVar is safe because
    //! runtime evaluation identifies variables by (LocalVar*, stack frame),
    //! and argv is instantiated per-call on the thread-local stack, so the
    //! shared pointer never aliases between concurrent invocations.
    LocalVar* shared_aot_argv = nullptr;

    //! Interned `self` LocalVar per class.  All variants of a given class's
    //! methods pass the same `("self", classTypeInfo)` pair — sharing one
    //! per class removes ~(methods-per-class) emplaces × (classes) off the
    //! hot path.  Same safety argument as shared_aot_argv.
    std::unordered_map<const QoreClass*, LocalVar*> shared_aot_self;

    //! The names of the modules that were compiled into the executable whose Program this is; empty for others
    /** Set before the declarations of the executable are read and before any code of the Program runs, and never
        changed after that, so it is read without a lock.
    */
    std::unordered_set<std::string> contained_aot_modules;

    //! AOT modules merged into this Program and eligible for deferred init.
    /** Runtime access is protected by the global AOT module-state lock; Program
        teardown clears the sets after all Program threads have terminated. */
    std::unordered_set<std::string> merged_aot_modules;

    //! AOT modules currently executing deferred init in this Program.
    std::unordered_set<std::string> initializing_aot_modules;

    //! AOT modules whose deferred init functions have run in this Program.
    /** This state belongs to the target Program so teardown cannot leave stale
        raw Program pointers in process-wide AOT module state. */
    std::unordered_set<std::string> initialized_aot_modules;

    //! true if a debugger ends the Program: its threads that end with THREAD-CANCELLED end without reporting it
    /** see QoreDebugProgram::setProgramTerminating() and ThreadLocalProgramData::dbgClearTermination()
    */
    std::atomic<bool> debugger_terminating{false};

    // for the thread counter, used only with plock; the structure of the thread containers is changed under the stripe
    // lock as well (see threadContainerLock())
    QoreCondition pcond;
    ptid_map_t tidmap;           // map of tids -> thread count in program object
    std::set<int> foreign_tids;  // the tids in tidmap of foreign threads
    //! the threads whose fast entry into the Program is counted in tidmap and thread_count as well; under plock
    /** A fast entry (fastEnter()) is a record in the thread's data that no lock protects; a thread that must follow it
        as a counted entry adopts it (adoptFastEntriesIntern()): the activity of the Program (a subscription to its
        ACTIVITY events), a cancellation of its threads (cancelThreads()), and a thread that deletes the Program while
        it holds a fast entry into it (deferDerefIfRunning()).  The owner leaves an adopted entry with decThreadCount()
        when it clears the record (see fastExitSlow()).  See "Fast entries" in design/program-teardown-lifetime.md
    */
    std::set<int> fast_adopted;
    //! nonzero while new fast entries into the Program take the locked path and threads that leave one call the
    //! Program; written under plock only (updateFastClosedIntern()), read without it
    /** The sequentially consistent store pairs with the record that an entering thread publishes before it loads this:
        either the thread sees it and takes the locked path, or a thread that checks the records after the store finds
        the record.  It is the bit mask of the FAST_CLOSED_* reasons
    */
    std::atomic<unsigned> fast_closed{0};
    //! the threads that check the fast entries into the Program and need to know when they are left (waits, adoption,
    //! the check of a parse); under plock
    unsigned fast_watchers = 0;
    //! true once the teardown has closed the Program to new fast entries for good; under plock
    bool fast_torn_down = false;
    int foreign_teardown_tid = 0; // the TID of the thread whose teardown at the end of the process refuses other foreign threads; under plock
    //! the monotonic time (us) until which the teardown at the end of the process waits for the foreign threads that
    //! run in the Program, or 0 if it waits for them without a bound (see setProcessEndForeignWait()); under plock
    int64 foreign_wait_deadline_us = 0;
    //! true once the teardown no longer waits for the foreign threads that run in the Program, as after qore_cleanup()
    //! has waited for the threads of the library (see setProcessEndForeignWait()); under plock
    bool foreign_wait_ended = false;
    unsigned thread_count = 0;   // number of threads currently running in this Program
    // A cancellation wave includes preregistered workers and descendants until the Program becomes idle.
    bool cancel_new_threads = false;
    //! the generation of the Program's activity: incremented under plock when thread_count becomes or stops being 0
    /** Transitions are published after plock is released, so they can reach the thread hub out of order; the hub
        keeps the newest one (see ProgramThreadHub::activityChanged())
    */
    uint64_t activity_gen = 0;
    //! publishes the lifecycle events of the Program's background threads; see
    //! design/program-thread-lifecycle-events.md
    /** Created by the qore_program_private constructor and released by its destructor; it outlives the Program while
        threads that have left the Program have not published their FINISHED event.
    */
    ProgramThreadHub* thread_hub = nullptr;
    // Published once by the creator. Readers hold the Program for the duration of a write.
    std::atomic<Queue*> output_queue{nullptr};
    std::mutex output_lock;
    //! protects registered_handle and governed_store_*; no other lock is taken and no Qore code runs while it is held
    std::mutex handle_lock;
    //! true if a process-wide registration of code that no sandbox governs accepted this sandboxed Program as a handle
    //! (qore#9790); set once, never cleared
    /** Set when the check of the registration accepts the Program, before the registration has succeeded: a
        registration that fails after it (another value that it registers is refused) leaves the flag set, and code
        that a sandbox governs cannot store code or an object in the Program then either.  That fails closed: a flag
        that is cleared again could let such a store pass beside another registration of the same Program.

        Kept here in addition to the mark of the Program object (qore_object_private::AG_REGISTERED_HANDLE), as code
        can change the Program through another object (a ProgramControl)
    */
    bool registered_handle = false;
    //! the first store of code or of an object that code that a sandbox governs, other than the Program's own, made in
    //! the Program before a registration accepted it as a handle (a string literal, ex: "set a global variable of"),
    //! or nullptr if there was none: no registration accepts the Program as a handle then (qore#9790)
    const char* governed_store_what = nullptr;
    //! the ID of the Program of the code that made that store, if it is known
    qore_program_id_t governed_store_pgm_id = 0;
    bool governed_store_has_pgm = false;
    // Set only in the single surviving thread of a child, before starting any new threads.
    bool inherited_output = false;
    //! Records that a registration accepts the Program as a handle, unless code that a sandbox governs stored code or
    //! an object in it (see governed_store_what); returns false in that case
    /** \a mark: false for a check that registers nothing; \a desc: gets the description of the store if false is
        returned, if not nullptr
    */
    DLLLOCAL bool acceptAsHandle(bool mark, std::string* desc);

    //! Records a store of code or of an object by code that a sandbox governs, unless a registration accepted the
    //! Program as a handle before; returns false in that case: the store is not made
    /** Either the store is recorded before the registration, which then fails, or the store is refused

        @param what the change, a string literal
        @param caller the Program of the code that makes it, to name it in the error of the registration, or nullptr
    */
    DLLLOCAL bool noteGovernedStore(const char* what, const QoreProgram* caller);

    //! true if a process-wide registration accepted the Program as a handle (see registered_handle)
    DLLLOCAL bool isRegisteredHandle() {
        std::lock_guard<std::mutex> lk(handle_lock);
        return registered_handle;
    }

    //! the references released by threads that deleted this Program while running its code: tid -> count
    /** A thread that deletes the Program while it runs the Program's code, or while it holds its parse lock (code
        that the parse commit runs, a constant initializer for example), cannot wait for itself to leave that code or
        to release that lock, so the Program is kept until it has done both: the last of these threads to do so clears
        the Program, and each releases its references then (see deferDerefIfRunning(), decThreadCount() and
        unlockParsing())
    */
    ptid_map_t deferred_derefs;
    unsigned thread_waiting = 0; // number of threads waiting on all threads to terminate or parsing to complete
    //! batch JIT compiles that read the Program's code (see tryHoldForCompile()); protected by plock
    unsigned compile_holds = 0;
    unsigned parse_count = 0;    // recursive parse count
    // thread with the parse lock; atomic because parsingLocked() reads it without plock,
    // while lockParsing()/unlockParsing() write it under plock
    std::atomic_int parse_tid{-1};
    //! the threads registered in the graph of parse lock waits as waiting for this Program's parse lock
    /** Written with plock and the lock of the graph held (see waitForParseLock()); while it is not 0, parse_tid is
        written with the lock of the graph held as well (setParseTidIntern()), so that the cycle check, which holds
        only that lock, reads a stable owner
    */
    unsigned parse_lock_waiters = 0;

    // file name and unique string storage
    cstr_vector_t str_vec;

    // unique program location storage; protected by the stripe lock (threadContainerLock()), as loc_set
    pgmloc_vec_t pgmloc;

    // high water marks for atomic rollback support (used with PO_ALLOW_REPARSE): the sizes of str_vec and pgmloc
    // when the last commit ended or when the current parse began, whichever is later; a rollback deletes only the
    // entries above them, which the failed parse added (issue #6354); protected by runtime_metadata_lock
    size_t str_vec_hwm = 0;
    size_t pgmloc_hwm = 0;

    //! The high water marks before and while the parser runs other code; see qore_program_private::holdParse()
    struct ParseMarks {
        //! the marks of the running parse
        size_t str_vec_hwm;
        size_t pgmloc_hwm;
        //! the marks set for the code that the parser runs
        size_t held_str_vec_hwm;
        size_t held_pgmloc_hwm;
        //! the commits of the Program so far (commit_serial)
        uint64_t commit_serial;
    };

    // to ensure unique strings in parsing; cleared when code is committed or rolled back, but not when an expression
    // has been parsed, so that the expressions of a Program share their strings and locations (qore#10015)
    typedef std::set<const char*, ltstr> str_set_t;
    str_set_t str_set;

    // unique locations, kept as long as str_set; must be a set for performance reasons; protected by the stripe lock
    // (threadContainerLock()) alone, which getLocation() takes once (see recordLock())
    typedef std::set<const QoreProgramLocation*, ltpgm> loc_set_t;
    loc_set_t loc_set;

    //! the most entries that str_set and loc_set each keep after an expression has been parsed (qore#10015)
    /** Expressions with a label of their own each time would let the sets grow without end otherwise, beside the
        strings and locations themselves; see limitExpressionIndex()
    */
    static constexpr size_t MaxExpressionIndexEntries = 8192;

    //! Empties str_set and loc_set if either is larger than an expression may leave it (qore#10015)
    /** Called when the parse of an expression has ended, and not while it runs, so that an expression finds its own
        strings and locations however many there are.  Both sets are emptied, as by a commit of code: later expressions
        store what they use once more and share it from then on.  A set that kept its oldest entries instead would find
        nothing for any new label once it is full.  The strings and locations themselves stay, as expressions refer to
        them.
    */
    DLLLOCAL void limitExpressionIndex() noexcept;

    // strings and locations that code deserialized from AOT data interns, also while the Program is parsed: they are
    // referred to by code that is not part of a parse and are never rolled back, only deleted with the Program
    // (issue #6354); rt_str_vec/rt_str_set are protected by runtime_metadata_lock, with the stripe lock
    // (threadContainerLock()) taken after it for their change, as str_vec/str_set; rt_pgmloc/rt_loc_set are protected
    // by the stripe lock alone, as pgmloc/loc_set
    cstr_vector_t rt_str_vec;
    str_set_t rt_str_set;
    pgmloc_vec_t rt_pgmloc;
    loc_set_t rt_loc_set;

    typedef std::set<std::string> strset_t;
    // features present in this Program object
    strset_t featureList;

    // user features present in this Program object
    strset_t userFeatureList;

    //! features fully committed to this Program (namespace changes applied)
    /** populated AFTER namespace commit in addToProgramImpl(); safe to read without plock
        because it only transitions from absent → present after the module is fully loaded
    */
    strset_t committedFeatureList;

    //! read-write lock for thread-safe feature list access without the exclusive parse lock
    /** Lock hierarchy (outer → inner): plock → QoreModuleManager::mutex → featureLock.
        This lock is always a leaf: code holding it never acquires another lock.
        Read callers may acquire this independently of plock/mutex for the fast path.
        Write callers always already hold plock (and usually mutex) from the module loading path.
    */
    mutable QoreRWLock featureLock;

    // modules loadded with parse commands
    strset_t parse_modules;

    //! the module requests (without their version requirements) of the %requires directives before and after the
    //! header of the module that the Program parses; an AOT module records which of its dependencies are requested
    //! only after it (qore#6351)
    strset_t pre_header_requires;
    strset_t post_header_requires;
    //! the names of the modules that the module requests of the Program's parse loaded (qore#6351)
    std::map<std::string, std::string> module_request_names;
    //! the module requests whose module was loaded by the request itself, not found loaded (qore#6351)
    strset_t loading_requires;
    //! the module requests after the header made while the module's code restricted a domain that its header declares
    //! again, which the header does not remove for them (qore#6351)
    strset_t restricted_requires;
    //! the domains that the module's code restricts again after its header (qore#6351)
    int64 dom_restricted_after_header = 0;
    //! the domains that the module's code restricts with its own parse directives, before or after its header
    //! (qore#6351)
    int64 dom_restricted_by_code = 0;
    //! true if the parse depends on where the code is loaded: a conditional on a define that is neither built in nor
    //! set by the code (a parse option or a define of the loading code), or an included file found through an
    //! environment variable or a search path (qore#6351)
    bool load_dependent_parse = false;
    //! the sequence number of the last module registration when the header of the Program's module closed: a module
    //! registered until then was loaded before the header, or by other code (qore#6351)
    uint64_t module_header_close_seq = 0;

    //! the module requests of %try-module directives that failed, in parse order, without duplicates
    /** An AOT module records them in its module metadata, since its code takes the branch for the module being
        unavailable; see QoreAOTModuleFileInfo
    */
    std::vector<std::string> unavailable_try_modules;

    //! a module that a %requires or a successful %try-module directive parsed into the Program loaded
    struct ParseModuleImport {
        //! the request as the directive gave it, without its version requirement (a name or a path)
        std::string spec;
        //! the name of the module, or of the builtin feature
        std::string name;
        //! the path that a request by a relative path (ex: \c "./Other.qm") names, as the module loader resolves it
        //! (against the script dir of the parse); empty for other requests
        std::string path;
        //! true if a directive reexports it (%requires(reexport), %try-reexport-module)
        bool reexport;
    };
    //! the modules that the module directives of the Program's parse loaded, in parse order, without duplicates
    /** Every directive parsed, also in an included file; a failed %try-module request is not one.  An AOT module or
        program imports these into its Program and reexports those marked so, as the source does (qore#8195)
    */
    std::vector<ParseModuleImport> parse_module_imports;

    //! Each successful versioned directive, including repeated requirements and successful optional imports.
    //! The first string is the resolved feature name, the second is its version operator and version (qore#9750).
    std::vector<std::pair<std::string, std::string>> parse_module_versions;

    //! a %requires directive that the Program's parse read and whose request was loaded
    struct ParseRequiresDirective {
        //! the request as the directive gave it, without its version requirement (a name or a path)
        std::string spec;
        //! the file of the directive, as the parse labelled it
        std::string file;
        //! true if the directive reexports the module (%requires(reexport))
        bool reexport;
    };
    //! the %requires directives that the Program's parse read and loaded, in parse order, one per directive
    /** Only the directives that the parse read: not one in a conditional block that it skipped, nor one in a comment
        or a string; an AOT module takes its dependencies from those of its main file (qore#9303)
    */
    std::vector<ParseRequiresDirective> parse_requires_directives;

    //! the options that the Program's directives gave each module that they loaded, in the order of the directives
    /** For each module that a %requires or %try-module directive of the Program loaded, the parse options that it
        gave the module to inherit then (not the options that relieve restrictions); recorded once per module, for the
        first directive.  An AOT module records them in its module metadata, so that the loader loads its dependencies
        with them, in the same order, as its source does (qore#6406); see QoreAOTModuleFileInfo; a module requested
        before the header of a user module has QMDR_BEFORE_HEADER (qore#6386)
    */
    std::vector<QoreModuleDependencyRestriction> parse_module_restrictions;

    //! true if a conditional directive (%ifdef, %ifndef, %if) was parsed before the header of a user module
    /** The modules that the module requests before its header can then depend on where it is loaded (qore#6386; see
        QMDR_INEXACT)
    */
    bool conditional_before_module_header = false;

    //! the files that %include directives opened while this Program was parsed, by their real paths, without duplicates
    /** qcc lists them in the depfile of an AOT module, with which an incremental build and the module loader decide
        whether the module is out of date with its sources (see design/aot-linked-module-sources.md)
    */
    strset_t included_files;

    struct ModuleParseCommand {
        std::string module;
        std::string command;
        //! the restricting parse options that were in force at the directive (see QoreModuleCommandContext)
        QoreParseOptions options;
    };

    //! `%module-cmd(<module>) <command>` directives executed while parsing this Program.
    /** Source-stripped AOT artifacts must replay these commands because they can
        mutate parser/runtime state outside the serialized namespace tree (for
        example JNI classpath/import commands that create dynamic classes).
    */
    std::vector<ModuleParseCommand> module_parse_commands;

    //! per-Program module search-path lists populated by %prepend-module-path and %append-module-path
    /** Stored in insertion order (most-recently-prepended path sits at index 0 for prepended_module_paths).
        Consulted by QoreModuleManager::loadModuleIntern's path search: prepended paths first,
        then the process-global moduleDirList, then appended paths last.
        Serialised into AOT binaries (QORE_AOT_FEAT_MODULE_PATH_LISTS) so AOT-compiled modules
        can resolve their dependencies without requiring QORE_MODULE_DIR at runtime.
    */
    std::vector<std::string> prepended_module_paths;
    //! per-Program appended module search paths (see prepended_module_paths)
    std::vector<std::string> appended_module_paths;
    //! the entries of prepended_module_paths and appended_module_paths that code that is not trusted added with its
    //! own parse directives, in this Program or in the Program that it took its lists from (qore#7908)
    /** The module search for a name in such a directory is that code's choice, whatever code requests the name: the
        directory is never one of library code, and a module found there cannot have the name of a library module and
        is that code's own (see QoreModuleManager::checkShadowingLoad()); the directories that a Program's host gave it
        are not in the set
    */
    std::set<std::string> tenant_module_paths;
    //! the lock of prepended_module_paths, appended_module_paths and tenant_module_paths
    /** A parse directive adds to the lists while another thread can search the module path for the Program (a module
        load at run time) or copy them (a Program or module Program that takes them): every access after the Program is
        created takes it.  A leaf lock: no other lock is taken while it is held (qore#7908)
    */
    mutable QoreThreadLock module_path_lock;

    //! returns true if \a dir is in tenant_module_paths, under module_path_lock
    DLLLOCAL bool isTenantModulePath(const std::string& dir) const {
        AutoLocker al(module_path_lock);
        return tenant_module_paths.find(dir) != tenant_module_paths.end();
    }

    //! returns a copy of tenant_module_paths, taken under module_path_lock
    DLLLOCAL std::set<std::string> getTenantModulePaths() const {
        AutoLocker al(module_path_lock);
        return tenant_module_paths;
    }

    // parse lock, making parsing actions atomic and thread-safe, also for runtime thread attachment
    mutable QoreThreadLock plock;

    // set of signals being handled by code in this Program (to be deleted on exit)
    int_set_t sigset;

    // weak reference dependency counter, when this hits zero, the object is deleted
    QoreReferenceCounter dc;
    //! protects the list of the user variants of the Program's code (user_variants), which the Program marks when its
    //! deletion starts (see markUserVariantsDeleted())
    std::mutex user_variant_lock;
    //! the first registered variant, linked through UserVariantBase::uv_next; protected by user_variant_lock
    /** An intrusive list, so that registering and unregistering a variant allocate nothing and cannot fail
    */
    const UserVariantBase* user_variants = nullptr;
    //! true once the deletion of the Program has started (markUserVariantsDeleted()); a variant registered later is
    //! marked when it registers; protected by user_variant_lock
    bool user_variants_deleted = false;
    ExceptionSink* parseSink = nullptr,
        * warnSink = nullptr,
        * pendingParseSink = nullptr;
    RootQoreNamespace* RootNS = nullptr;
    //! the objects of the Program's own classes that its cleared constants held, deleted while only the thread that
    //! deletes the Program can run code in it (see deleteOwnedConstantObjects(); #6791)
    std::vector<QoreObject*> owned_constant_objects;
    //! the constants being released, through the cleanup of thread data, else nullptr
    /** Code compiled ahead of time that resolves a reference to a constant by name then finds its entry there
        (ConstantReleaseList::findReleased(); qore#8590); set and read only by the thread that deletes the Program
    */
    ConstantReleaseList* const_release_list = nullptr;
    QoreNamespace* QoreNS = nullptr;

    //! returns true if the library can define \a name in this Program depending on where its code is loaded: the define
    //! of a parse option, of a library option (Qore::Option) or \c QoreDebug (qore#5810, qore#6351)
    DLLLOCAL bool libraryMayDefine(const char* name) const;

    // when true, parse errors and warnings are also captured as structured diagnostics (machine-readable
    // form for tooling / AI coding assistants); see Program::setParseDiagnosticsCollected()
    bool collect_diagnostics = false;
    // when true, the diagnostics of the parse actions are kept together, not cleared at the start of each one (set for
    // the Programs that the AOT compiler creates; issue #6555)
    bool accumulate_diagnostics = false;
    // incremented whenever the diagnostics are cleared, so that an exception's index into them is not used once it
    // refers to another diagnostic (issue #6555)
    uint32_t diagnostics_gen = 0;
    // structured diagnostics captured during the current/last parse action (cleared on each parse start)
    std::vector<QoreDiagnostic> diagnostics;

    //! the parse and warning options; other threads can read the parse options while they change (issue #6078)
    /** Declared before \a sb: the top-level statement block copies them when it is constructed (AbstractStatement).
    */
    ProgramParseWarnOptions pwo;

    // top level statements
    TopLevelStatementBlock sb;
    //! AOT checks every source body and initializer, including code that fragment emission does not lower.
    QoreNativeParseInfo native_parse_info;
    QoreNativeParseInfo committed_native_parse_info;

    DLLLOCAL void recordNativeParseInfo(const QoreNativeParseInfo& info) {
        // Debugger expressions have their own block; declaration-only stubs generate no executable code.
        if (!expression_mode && !parsing_stub_declarations) {
            native_parse_info.merge(info);
        }
    }

    // bit field flags
    // written only by the thread that holds the parse lock, or before the Program can be reached by other threads;
    // a flag that another thread can write or read concurrently is an atomic below instead, as a write to a bit field
    // rewrites its neighbors as well
    bool only_first_except : 1,
        po_allow_restrict : 1,
        base_object : 1,
        requires_exception : 1,
        parsing_done : 1,
        ns_const : 1,
        ns_vars : 1,
        expression_mode : 1,
        //! true if the text of the expression that is parsed, or was parsed last, has a closure, a reference to an
        //! lvalue or an operator that stores a value in one (qore#9790)
        expression_closure : 1,
        parsing_stub_declarations : 1
        ;

    //! the process-information variables that the Program gets when it is created: \c Qore::ARGV,
    //! \c Qore::QORE_ARGV and \c Qore::ENV (see isProcessInfoVar()); set before the Program can be reached by other
    //! threads and never changed
    Var* argv_var = nullptr;
    Var* qore_argv_var = nullptr;
    Var* env_var = nullptr;

    //! true once the process-information variables are empty in a Program restricted from external information
    /** Set when the Program is created with the restriction, or after a change of its options that restricts external
        information has emptied them (processInfoRestrictionChanged()); reset when its own options no longer restrict
        it (noteOwnOptionsChanged()).  Only a Program with this flag set and the restriction has its variables read as
        they are by code restricted from external information: every other Program fails closed (withholdProcessInfo())
    */
    /** Bit 0 is the flag; the other bits are a generation that every reset increments, so that an emptying that
        started before a reset cannot set the flag after it (processInfoRestrictionChanged())
    */
    std::atomic<uint64_t> process_info_cleared{0};

    //! returns true if the process-information variables are known to be empty (see process_info_cleared)
    DLLLOCAL bool processInfoCleared() const {
        return process_info_cleared.load(std::memory_order_acquire) & 1;
    }

    //! the old values of the process-information variables that were emptied on a path that has no exception sink
    /** They are released with the Program's data (releaseParkedProcessInfo()), as their release can run the code of
        destructors, which must not run under the locks of the options or lose its exceptions
    */
    mutable std::vector<QoreValue> process_info_parked;
    //! serializes process_info_parked
    mutable std::mutex process_info_parked_lock;

    //! returns true if the Program's own options restrict external information (PO_NO_EXTERNAL_INFO)
    DLLLOCAL bool restrictsExternalInfo() const {
        return static_cast<bool>(pwo.parse_options.loadShared() & PO_NO_EXTERNAL_INFO);
    }

    //! returns true if \a v is one of the Program's process-information variables
    DLLLOCAL bool isProcessInfoVar(const Var* v) const {
        return v && (v == argv_var || v == qore_argv_var || v == env_var);
    }

    //! returns the value that a process-information variable has in a Program restricted from external information:
    //! an empty hash for \c ENV and an empty list for \c ARGV and \c QORE_ARGV
    DLLLOCAL QoreValue getRestrictedProcessInfoValue(const Var* v) const;

    //! returns the value that a process-information variable has in a Program created without the restriction of
    //! external information: a copy of the process's \c ENV, \c ARGV or \c QORE_ARGV, or an empty list for
    //! \c ARGV and \c QORE_ARGV if the process has none (qore_setup_argv() was not called)
    DLLLOCAL QoreValue getProcessInfoValue(const Var* v) const;

    //! gives the process-information variables the values that they have in a Program created without the
    //! restriction of external information (getProcessInfoValue())
    /** Called when the functional domains that a library module declares remove the restriction that its Program
        inherited from the Program loading it (setModuleOwnDomainsIntern()), before the module's code can run.  The
        old values are kept until the Program's data are released (parkProcessInfoValue())
    */
    DLLLOCAL void fillProcessInfoVars();

    //! returns true if the calling code may not be given the values of the Program's process-information variables
    /** They are external information: code restricted from it (see qore_caller_restricts_domain()) gets them as they
        are in its own Program, empty, unless this Program is restricted from external information itself and its
        variables were emptied (process_info_cleared), whose variables hold what was assigned to them in it
    */
    DLLLOCAL bool withholdProcessInfo() const;

    //! returns true and sets \a rv to the value that the calling code gets for the variable \a v of the Program if
    //! it may not be given its value (see withholdProcessInfo())
    DLLLOCAL bool withholdVarValue(const Var* v, QoreValue& rv) const {
        if (!isProcessInfoVar(v) || !withholdProcessInfo()) {
            return false;
        }
        rv = getRestrictedProcessInfoValue(v);
        return true;
    }

    //! called by every change of the Program's own options, with the write lock of the options held
    /** A Program whose own options no longer restrict external information is no longer one whose
        process-information variables are known to be empty
    */
    //! stores \a po as the Program's own parse options (under the write lock of the options)
    /** A removal of PO_NO_CHILD_PO_RESTRICTIONS changes the restriction epoch (QoreRestrictionChangeHelper): the
        records of the restrictions for the creation of Programs that leave out the Program's restrictions are then
        checked again when they are used (QoreProgramCreationRecord::holds(); qore#7039)
    */
    DLLLOCAL void storeOwnParseOptions(const QoreParseOptions& po);

    DLLLOCAL void noteOwnOptionsChanged() {
        if (!restrictsExternalInfo()) {
            resetProcessInfoCleared();
        }
    }

    //! resets process_info_cleared and starts a new generation of it
    DLLLOCAL void resetProcessInfoCleared() {
        uint64_t s = process_info_cleared.load(std::memory_order_acquire);
        while (!process_info_cleared.compare_exchange_weak(s, (s + 2) & ~static_cast<uint64_t>(1),
            std::memory_order_acq_rel)) {
        }
    }

    //! empties the process-information variables if the Program's own options restrict external information and
    //! they were not emptied yet
    /** Called after a change of the options, without the locks of the options.  The old values are released with
        \a xsink, each with an exception sink of its own whose exceptions are added to it; without \a xsink they are
        kept until the Program's data are released (process_info_parked).  The variables count as empty
        (process_info_cleared) only once all of them were emptied
    */
    DLLLOCAL void processInfoRestrictionChanged(ExceptionSink* xsink);

    //! creates the process-information variables of a new Program, empty if \a no_external_info is true
    DLLLOCAL void initProcessInfoVars(bool no_external_info);

    //! creates one process-information variable; see initProcessInfoVars()
    DLLLOCAL Var* createProcessInfoVar(const char* name, const QoreTypeInfo* typeInfo, bool is_env,
            bool no_external_info);

    //! keeps a value whose release could run the code of destructors until the Program's data are released
    DLLLOCAL void parkProcessInfoValue(QoreValue v) const;

    //! releases the values kept by parkProcessInfoValue()
    DLLLOCAL void releaseParkedProcessInfo(ExceptionSink* xsink);

    //! empties the process-information variables when a change of the options restricts external information
    /** Declared before the lock of the options, so that it runs after the lock is released
    */
    class ProcessInfoRestrictionGuard {
    public:
        //! \a xsink receives the exceptions of the release of the old values; without it they are kept (see
        //! processInfoRestrictionChanged())
        DLLLOCAL ProcessInfoRestrictionGuard(qore_program_private_base& p, ExceptionSink* xsink = nullptr)
                : p(p), xsink(xsink) {
        }

        DLLLOCAL ~ProcessInfoRestrictionGuard() {
            p.processInfoRestrictionChanged(xsink);
        }

        ProcessInfoRestrictionGuard(const ProcessInfoRestrictionGuard&) = delete;
        ProcessInfoRestrictionGuard& operator=(const ProcessInfoRestrictionGuard&) = delete;

    private:
        qore_program_private_base& p;
        ExceptionSink* xsink;
    };

    //! true while code is parsed in the Program or is pending (parsePending() before parseCommit() or parseRollback())
    /** Written only by the thread that holds the parse lock (see lockParsing()), and read by other threads without it
        (incThreadCount() refuses to run code in a Program that is being parsed), so it is not part of the bit field
        above, whose other members the parsing thread writes as well
    */
    std::atomic<bool> parsing_in_progress{false};
    //! the number of runtime hashdecls that code of the Program created and that exist now; shared with them (#8764)
    std::shared_ptr<std::atomic<uint64_t>> runtime_hashdecl_count = std::make_shared<std::atomic<uint64_t>>(0);
    //! true while the parse state of the Program (parsing_in_progress) is that of an expression alone
    /** An expression adds no code to the Program, so its parse does not keep threads out of it, as a parse of code
        does (refusesRuntimeEntry()); threads that run in the Program already run while it is parsed in any case.  Set
        by parseExpression() before parsing_in_progress and cleared after it (qore#6518)
    */
    std::atomic<bool> expression_parse_only{false};
    //! true while code that a parse added (Program::parsePending()) waits for a commit or a rollback (qore#9230)
    /** Set by internParsePending() for a standard parse of code and by parse(FILE*), and cleared by
        internParseCommit() when it commits the pending code and by internParseRollback(); written with the parse lock
        held, and read without it by the check of a parse of empty code before it takes the lock (parseEmpty()).
        Unlike parsing_in_progress, which a rollback without PO_ALLOW_REPARSE leaves set, it is set only while code is
        pending.  resumeParse() sets both again if code that the parse ran itself has committed the code
    */
    std::atomic<bool> code_pending{false};
    //! incremented when a commit begins: what was added before then is not rolled back any more
    /** Written with the parse lock held, and read without it when a committed closure is initialized
    */
    std::atomic<uint64_t> commit_serial{0};

    //! Returns the serial for a closure whose initialization is deferred now: the current one if its code is pending
    /** The code of an expression is not pending and has no commit, nor has code in a closure that is committed
    */
    DLLLOCAL uint64_t getDeferralSerial() const {
        return commit_serial - (expression_mode || QoreDeferredCodeInitHelper::isCommitted(this) ? 1 : 0);
    }

    //! Returns true if the code that is initialized now, and what it declares, can still be rolled back
    DLLLOCAL bool initializesPendingCode() const {
        return expression_mode || (code_pending && !QoreDeferredCodeInitHelper::isCommitted(this));
    }

    //! true if the parse options cannot be changed; set by QoreProgram::lockOptions() from any thread
    /** Never cleared once the Program is constructed: qore_program_holds_debugger_domain() reads it without po_mutex
        after the options (see createsUnrestrictedPrograms())
    */
    std::atomic<bool> po_locked{false};

    //! true if the Program may never get the options that would make it hold the DEBUGGER domain
    //! (debuggerDomainOptions(): \c PO_ALLOW_DEBUGGER and \c PO_NO_CHILD_PO_RESTRICTIONS), and does not hold it
    /** Set when the Program is created in a lent Program call whose records are all debugger-only records, for a
        chain with a borrower that does not hold the DEBUGGER domain (qore#8782): instead of the lock of all positive
        options (po_locked), which a record of a borrower restricted from external information sets, only these two
        options cannot be set, and createsUnrestrictedPrograms() is false for the Program, so that neither it nor the
        Programs that it creates regain the domain.  Set before the Program is published and never cleared
    */
    std::atomic<bool> po_debugger_locked{false};

    //! true if the lock of the parse options (po_locked) is only the lock of the restrictions of the code that loads
    //! the Program's module (qore#7860), which allows the module's own code the positive options that change only
    //! the syntax of code (moduleLockMaySet()); cleared by QoreProgram::lockOptions(); protected by po_mutex
    std::atomic<bool> po_module_caller_lock{false};

    //! the restrictions that a locked Program keeps: those it inherited from its parent or from the code that created
    //! it (lockCreatorRestrictions()), those it was created with, or that it had when it was locked; disabling one is
    //! refused (checkDisableParseOptions()); protected by po_mutex
    QoreParseOptions locked_restrictions;

    //! the compatibility options that %modern does not allow that were in effect when the options were locked with
    //! QoreProgram::lockOptions(); %modern does not reset them (issue #6382); protected by po_mutex
    QoreParseOptions locked_compat;

    //! the compatibility options that %modern does not allow that parse directives set for the whole Program and that
    //! are still in effect; %modern does not reset them (getModernResetOptions(), issue #6382); changed and read with
    //! the write lock of the options held
    QoreParseOptions directive_compat;

    //! the options that %modern implies that parse directives explicitly disabled for the whole Program and that
    //! remain disabled; %modern is refused while they are in effect (parseCheckModernConflict()); changed and read
    //! with the write lock of the options held
    QoreParseOptions directive_disabled_modern_implied;

    //! serializes the changes of the parse options that are checked against the lock (po_locked and
    //! locked_restrictions) with the changes of the lock, so that a check and the change that it allows are one step;
    //! a leaf lock: no other lock is taken while it is held, except the write lock of the parse options
    //! (pwo.parse_options.writeLock()), which a code path that changes the options under po_mutex takes before it, so
    //! that taking it again under po_mutex only re-enters it (#6078)
    mutable std::mutex po_mutex;

    //! true if the Program has an exec class; set by QoreProgram::setExecClass() from any thread
    std::atomic<bool> exec_class{false};

    //! true while the commit of a parse runs initialization code; read by other threads (QoreAOT.cpp)
    std::atomic<bool> parse_commit_runtime_init{false};

    //! not 0 while the commit of a parse initializes constants; read by other threads (findHashDecl(), findEnum())
    /** Counted: the commit, and each initializer that runs, as a thread that an initializer started can run another one
    */
    std::atomic<unsigned> parse_commit_in_progress{0};

    //! the threads that code run by a parse or its commit started while it was in progress; protected by plock
    /** They can enter the Program while it is committed (refusedByCommit()); cleared when a parse starts
        (beginParse()), when the commit ends and when a parse is rolled back, unless code that another commit runs does
        this (clearParseTidsIntern()), and a thread is removed when it leaves the Program (decThreadCount()), so that
        its TID cannot be admitted for another thread (issue #6243)
    */
    std::set<int> parse_tids;

    //! true while a parse is committed, after parsing_in_progress has been cleared (issue #6243)
    /** The code that the commit runs enters the Program, so parsing_in_progress is cleared before it runs; while
        this is set, only the thread that holds the parse lock (the committing thread) and the threads that code run
        by the parse or the commit started (parse_tids) can enter it (see incThreadCount()); other threads cannot enter
        the Program and run its code concurrently with the commit.  A commit that the code of another commit makes
        restores it when it ends.  Written under plock and read under it by incThreadCount().
    */
    std::atomic<bool> commit_entry_restricted{false};
    //! true while a commit initializes the pending code, before it counts as committed
    /** Code that the commit runs then cannot parse, commit or roll back code in the Program.  Read and written by the
        thread that holds the parse lock, which the commit keeps
    */
    bool commit_initializing = false;
    //! true while pending code is rolled back, also by a commit that fails
    /** Code that the rollback runs then cannot parse, commit or roll back code in the Program.  Read and written as
        \ref commit_initializing
    */
    bool rollback_in_progress = false;

    //! the switch cases of the pending code whose values the commit has computed and a rollback must release
    /** Set while \ref commit_initializing is set; cleared when the code is committed.  A rollback releases the values
        (releasePendingCaseValues()) before it deletes the code.  The values that commitDeferredSwitches() computes are
        not here: they are computed once the code is committed, and are in \ref case_values if they can hold an object
    */
    std::vector<CaseNode*> pending_case_values;

    //! the exception hashes of modules that %try-module did not load, which the pending top-level statements assign
    /** Each is referenced here too.  A rollback frees their members (releasePendingModuleErrors()) before it deletes
        the code; no code can reach the hashes before the statements run
    */
    std::vector<QoreHashNode*> pending_module_errors;

    //! Set once the program cleanup callbacks have been run for this Program
    /** There are two teardown entry points - waitForTerminationAndClear() and clearNamespaceData()
        - and the callbacks must run exactly once per Program from whichever gets there first.
    */
    std::atomic<bool> pgm_cleanup_called{false};

    //! the execution mode of the Program's code; set again by every commit (applyDefaultExecMode()), and read by other
    //! threads that call the Program's functions (UserVariantBase::recordFastCallExecution())
    std::atomic<qore_exec_mode_t> exec_mode{QEM_AST};
    //! true if the execution mode applies as requested (by --exec-mode, setExecMode(), or inherited and supported)
    /** atomic: written whenever the parse options change, and read by a thread that loads a module (see
        getInheritableExecMode())
    */
    std::atomic<bool> user_requested_exec_mode{false};
    //! true if the Program inherited an explicitly requested execution mode from its parent (inherited_exec_mode)
    std::atomic<bool> inherited_user_requested_exec_mode{false};
    //! the explicitly requested execution mode of the parent; see syncExecModeWithParseOptions()
    qore_exec_mode_t inherited_exec_mode = QEM_AST;
    // LLVM optimization level applied to this Program's JIT-compiled functions;
    // -1 means "unset", in which case the process-wide default is used
    // (QoreJIT::getJITOptLevel(), QORE_JIT_OPT_LEVEL); see QoreProgram::setJitOptimizationLevel()
    // atomic: read by the background JIT compile thread while the API may set it from another
    std::atomic<int> jit_opt_level{-1};

    //! the parent whose external data is copied once this Program is fully constructed
    /** nullptr when the Program does not inherit it (PO_NO_INHERIT_PROGRAM_DATA); see copyExternalData()
    */
    QoreProgram* ext_parent = nullptr;

    //! set once the background JIT compiler takes no more work that refers to this Program
    /** Set when the Program waits for the background compiles of its code before its data is deleted
        (QoreJIT::waitForBgCompileQueue()): a compile requested afterwards, by a Program sharing one of its classes, for
        example, would lower code and read data of the Program while they are deleted.  Guarded by the JIT's queue lock.
    */
    bool bg_compile_closed = false;

    //! set while a failed parse is rolled back: the background JIT compiler takes no work that refers to this Program
    /** The code of a parse can run before it is committed (the value of an enum member calling a function of the
        parse is evaluated when the parse is initialized), and a call can submit the code to the background compiler,
        whose lowering reads the functions and other data of the parse that the rollback deletes: the compiles of the
        Program are drained and no more are accepted while it is rolled back (QoreJIT::drainBgCompileForRollback(),
        qore#9159).  Guarded by the JIT's queue lock.
    */
    bool bg_compile_rollback = false;

#ifdef DEBUG
    //! the points in waitForTerminationAndClear() where dbg_teardown_hook is called
    enum class DbgTeardownPoint {
        //! before the cleanup callback, which waits for the asynchronous I/O operations of the Program; no lock is
        //! held, and the hook must not wait
        BeforeCleanupCallback,
        //! after the cleanup callback and before the Program is marked as being torn down by the thread; no lock is
        //! held, and the hook can wait
        AfterCleanupCallback,
        //! the Program is marked, and the thread waits for the threads that entered it to leave; the Program's lock
        //! is held, and the hook must not wait
        BeforeFinalWait,
        //! the thread waits for other threads to leave the Program (waitForAllThreadsToTerminateIntern(), also before
        //! the cleanup callback); the Program's lock is held, and the hook must not wait
        WaitForThreads,
    };
    //! debug-only hook called while a Program is torn down, before its data is deleted
    typedef void (*dbg_teardown_hook_t)(QoreProgram* pgm, DbgTeardownPoint point);
    //! stores the hook as an integer so libqore does not export std::atomic<dbg_teardown_hook_t> (qore#8563)
    struct DLLLOCAL TeardownHookPtr {
        std::atomic<uintptr_t> ptr{0};
        DLLLOCAL dbg_teardown_hook_t load(std::memory_order mo = std::memory_order_seq_cst) const noexcept {
            return reinterpret_cast<dbg_teardown_hook_t>(ptr.load(mo));
        }
        DLLLOCAL void store(dbg_teardown_hook_t fn, std::memory_order mo = std::memory_order_seq_cst) noexcept {
            ptr.store(reinterpret_cast<uintptr_t>(fn), mo);
        }
    };
    DLLLOCAL static TeardownHookPtr dbg_teardown_hook;
    //! the value of fast_closed that Program::cancelThreads() found right after its adoption of the fast entries
    //! (dbg_last_cancel_fast_closed()); -1 before the first call
    DLLLOCAL static std::atomic<int> dbg_cancel_fast_closed;
#endif

    //! set once the Program's constructor has run to completion
    /** QoreProgram::priv is published, and the Program's namespace tree is created and owned by the
        new Program, from qore_program_private_base's constructor - before any member of the derived
        qore_program_private exists.  Code running from there can therefore reach a Program that
        cannot yet be used as a runtime context: the derived constructor runs the external-data copy
        hooks of every module attached to the parent (copyExternalData(); setParent() only records the
        parent for it), and such a hook may execute Qore code.

        This member lives in the base class so that it is false for the whole of that window, and it
        is declared with a default initializer rather than being set in the constructor body, so it
        is already false before the base constructor's body runs.
    */
    bool constructed = false;
    bool ir_dump = false;
    bool ir_fallback_warn = false;
    bool ir_fallback_warned = false;
    bool ir_fallback_report = false;

    // IR fallback tracking - counts by category
    mutable QoreThreadLock ir_fallback_lock;
    typedef std::map<std::string, int> ir_fallback_counts_t;
    mutable ir_fallback_counts_t ir_fallback_counts;

    // Values that are the target of an opaque reference (the '@=' operator).
    //
    // The collector cannot see an opaque edge, so a cycle running through one is never collected.
    // Tracking the targets bounds that leak to the creating Program's lifetime: teardown breaks
    // every cycle still held up by one (see clearOpaqueTargets()).
    //
    // The registry is process-global and each entry records its owning Program, because a hash or a
    // list has no owning-Program back-pointer of its own: the release path has only the target, so
    // it has to be able to find the Program from the target alone.  Entries count REFERENCES, not
    // assignments (see QoreValue::opaqueRegister()).  A registered target is always alive, because
    // a non-zero count means at least one opaque value still holds a strong reference to it.
    //
    // Every copy and every release of an opaque value updates its target's entry, from any thread, so
    // the registry is striped: a target's entry lives in the shard its address selects, and each shard
    // has its own lock.  An entry is only ever in the shard of its target, so the count of one target is
    // always updated under one lock, and threads working on different targets rarely share a shard.
    //
    // Each shard's lock is a LEAF lock: nothing else may be acquired while it is held (including another
    // shard's lock) and no user code runs under it; clearOpaqueTargets() takes this Program's entries
    // out of each shard in turn and deletes nothing until it has released the last lock.
    struct OpaqueTargetInfo {
        QoreProgram* pgm;
        unsigned count;
    };
    typedef std::unordered_map<AbstractQoreNode*, OpaqueTargetInfo> opaque_target_map_t;
    //! one stripe of the registry, on its own cache line
    struct alignas(64) OpaqueTargetShard {
        QoreThreadLock lock;
        opaque_target_map_t targets;
    };
    //! the number of stripes; a power of two
    static constexpr unsigned OpaqueTargetShardBits = 6;
    DLLLOCAL static OpaqueTargetShard (&opaque_shards)[1u << OpaqueTargetShardBits];

    //! returns the stripe holding the entry of \a n
    DLLLOCAL static OpaqueTargetShard& getOpaqueTargetShard(const AbstractQoreNode* n) {
        // Fibonacci hashing: the high bits of the product depend on every bit of the address, including
        // the low ones that allocator alignment leaves constant
        uint64_t h = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(n)) * 0x9E3779B97F4A7C15ull;
        return opaque_shards[h >> (64 - OpaqueTargetShardBits)];
    }

    // The containers that record the threads of a Program (tidmap, foreign_tids, parse_tids, deferred_derefs,
    // pgm_data_map, and the thread-local data registry of a family's root: tld_registry, tld_members) are changed
    // by many threads under locks of the Program that a child process created with fork() only initializes again
    // (plock, tlock, tld_lock).  Each change of their structure (an insertion, an erasure, a clear) is also made
    // under the lock of the Program's stripe, which the fork handlers acquire before fork()
    // ("program_thread_containers"; QFLM_STRIPED), so that the child never gets one of them in the middle of a
    // change.  An update of a value in place (a thread's count) changes no structure and needs no stripe lock.
    //
    // The same stripes protect the other records that other threads change at run time under locks that a child only
    // initializes again (see recordLock()): the records of a thread's Program data (ThreadProgramData: the Programs
    // that the thread has data in and its thread-local data in each family, under its pslock), the records of a Program
    // that change at run time and at module load (the feature lists under featureLock; the strings and local variables
    // of runtime_metadata_lock; the unique locations, which the stripe lock alone protects; the list of the user
    // variants; the IR and plugin fallback records; the external data, the saved objects, the defines, the expressions
    // parsed at run time, the statement IDs and the debug blocks under plock), its breakpoints (under lck_breakpoint),
    // and the Programs of a debug program (qore_debug_program_private).  A record and the references that go with it
    // are changed together, and a record leaves its container before the reference that it holds is released, so that a
    // child never finds a record without its reference, or with one that was released.
    //
    // Each stripe lock is a LEAF lock: it is taken with the owner's own lock held, and nothing else is acquired
    // while it is held (including another stripe's lock); it is held only around the change itself, never across a
    // wait or a call into other code.
    //! one stripe of the thread container locks, on its own cache line
    struct alignas(64) ThreadContainerShard {
        std::mutex lock;
    };
    //! the number of stripes; a power of two
    static constexpr unsigned ThreadContainerShardBits = 6;
    DLLLOCAL static ThreadContainerShard (&thread_container_shards)[1u << ThreadContainerShardBits];

    //! returns the stripe lock of the records of the object at the given address; see thread_container_shards
    DLLLOCAL static std::mutex& recordLock(const void* owner) {
        // Fibonacci hashing, as for the opaque target registry
        uint64_t h = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(owner)) * 0x9E3779B97F4A7C15ull;
        return thread_container_shards[h >> (64 - ThreadContainerShardBits)].lock;
    }

    //! returns the lock of this Program's stripe; see thread_container_shards
    DLLLOCAL std::mutex& threadContainerLock() const {
        return recordLock(this);
    }

#ifdef DEBUG
    //! a test hook called when a thread is added to the thread counts of a Program, with the stripe lock held
    /** See dbg_hold_thread_container_change() in ql_debug.cpp
    */
    typedef void (*dbg_thread_container_hook_t)(const qore_program_private_base* pp);
    DLLLOCAL static std::atomic<dbg_thread_container_hook_t> dbg_thread_container_hook;

    //! a test hook called inside or after a change of a record of a Program (see QoreProgramRecordSite)
    /** See dbg_hold_program_record_change() in ql_debug.cpp; \a tid is the thread that the change concerns, or -1
    */
    typedef void (*dbg_record_hook_t)(int site, const qore_program_private_base* pp, int tid);
    DLLLOCAL static std::atomic<dbg_record_hook_t> dbg_record_hook;

    //! calls the record change test hook, if one is set
    DLLLOCAL static void dbgRecordChange(int site, const qore_program_private_base* pp, int tid) {
        if (dbg_record_hook_t hook = dbg_record_hook.load(std::memory_order_acquire)) {
            hook(site, pp, tid);
        }
    }

    //! counts runtime entries, exits, and context switches into this Program for regression tests (qore#8207)
    std::atomic<int64_t> dbg_entry_count{0};
    std::atomic<int64_t> dbg_exit_count{0};
    std::atomic<int64_t> dbg_context_switch_count{0};

    DLLLOCAL void dbgNoteEntry() {
        dbg_entry_count.fetch_add(1, std::memory_order_relaxed);
    }

    DLLLOCAL void dbgNoteExit() {
        dbg_exit_count.fetch_add(1, std::memory_order_relaxed);
    }

    DLLLOCAL void dbgNoteContextSwitch() {
        dbg_context_switch_count.fetch_add(1, std::memory_order_relaxed);
    }

    DLLLOCAL int64_t dbgGetEntryCount() const {
        return dbg_entry_count.load(std::memory_order_relaxed);
    }

    DLLLOCAL int64_t dbgGetExitCount() const {
        return dbg_exit_count.load(std::memory_order_relaxed);
    }

    DLLLOCAL int64_t dbgGetContextSwitchCount() const {
        return dbg_context_switch_count.load(std::memory_order_relaxed);
    }
#endif

    struct PluginFallbackSiteInfo {
        std::string file;
        int line = -1;
        std::string operation_name;
        std::string lhs_type;
        std::string rhs_type;
        std::string reason;
    };

    mutable QoreThreadLock plugin_fallback_lock;
    mutable std::deque<PluginFallbackSiteInfo> plugin_fallback_sites;

    DLLLOCAL void recordPluginFallbackSite(PluginFallbackSiteInfo&& info, size_t limit) const {
        if (!limit) {
            return;
        }
        AutoLocker al(plugin_fallback_lock);
        // fork() waits for the change (see recordLock())
        std::lock_guard<std::mutex> rl(threadContainerLock());
        if (plugin_fallback_sites.size() >= limit) {
            size_t drop = plugin_fallback_sites.size() - limit + 1;
            plugin_fallback_sites.erase(plugin_fallback_sites.begin(), plugin_fallback_sites.begin() + drop);
        }
        plugin_fallback_sites.push_back(std::move(info));
    }

    DLLLOCAL std::vector<PluginFallbackSiteInfo> getPluginFallbackSites() const {
        AutoLocker al(plugin_fallback_lock);
        return std::vector<PluginFallbackSiteInfo>(plugin_fallback_sites.begin(), plugin_fallback_sites.end());
    }

    DLLLOCAL void clearPluginFallbackSites() const {
        AutoLocker al(plugin_fallback_lock);
        std::lock_guard<std::mutex> rl(threadContainerLock());
        plugin_fallback_sites.clear();
    }

    //! Records one more opaque reference to \a n, owned by \a pgm
    /** @param n the target of the opaque reference
        @param pgm the Program responsible for breaking a cycle through this target at teardown
    */
    DLLLOCAL static void registerOpaqueTarget(AbstractQoreNode* n, QoreProgram* pgm) {
        assert(n);
        assert(pgm);
        OpaqueTargetShard& shard = getOpaqueTargetShard(n);
        AutoLocker al(shard.lock);
        auto i = shard.targets.find(n);
        if (i == shard.targets.end()) {
            shard.targets.insert(opaque_target_map_t::value_type(n, OpaqueTargetInfo{pgm, 1}));
#ifdef DEBUG
            opaque_target_count.fetch_add(1);
#endif
        } else {
            ++i->second.count;
        }
    }

    //! Records that one opaque reference to \a n has been released
    /** @param n the target of the opaque reference
    */
    DLLLOCAL static void deregisterOpaqueTarget(AbstractQoreNode* n) {
        assert(n);
        OpaqueTargetShard& shard = getOpaqueTargetShard(n);
        AutoLocker al(shard.lock);
        auto i = shard.targets.find(n);
        if (i == shard.targets.end()) {
            // the owning Program was torn down first and already dropped its entries
            return;
        }
        if (!--i->second.count) {
            shard.targets.erase(i);
#ifdef DEBUG
            opaque_target_count.fetch_sub(1);
#endif
        }
    }

    //! Returns the Program that \a n is registered with as the target of an opaque reference, or nullptr if none
    DLLLOCAL static QoreProgram* getOpaqueTargetProgram(const AbstractQoreNode* n);

    //! Registers \a n, which exactly one opaque value refers to, with \a pgm
    /** Used for the copy that replaces a container held through an opaque reference (see qore_value_with_copy()):
        the copy is registered with the Program of the registration it replaces, so the teardown of the same
        Program breaks a cycle through the reference whether or not the change copied the container.  An entry made
        for \a n with another Program by the opaque value's constructor is given to \a pgm; with none, one is made.

        @param n the target of the only opaque reference to it
        @param pgm the Program responsible for breaking a cycle through this target at teardown
    */
    DLLLOCAL static void setOpaqueTargetProgram(AbstractQoreNode* n, QoreProgram* pgm);

    //! Breaks every cycle held up by an opaque reference created in this Program
    DLLLOCAL void clearOpaqueTargets(ExceptionSink* xsink);

#ifdef DEBUG
    //! the number of targets in the registry, so that a check of a freed node takes no lock while there are none
    DLLLOCAL static std::atomic<size_t> opaque_target_count;

    //! Returns true if \a n is registered as the target of an opaque reference
    /** For qore_debug_check_freed_node_not_opaque_target()
    */
    DLLLOCAL static bool isOpaqueTarget(const AbstractQoreNode* n);
#endif

    //! Records an IR fallback event for later reporting
    DLLLOCAL void recordIRFallback(const std::string& reason) const {
        // Always bump the counter under ir_fallback_report so tests can
        // observe + assert on the fallback surface.  Also emit on
        // QORE_IR_TRACE_FALLBACK=1 so ad-hoc investigations can see
        // every fallback event without needing the C++ API.
        if (ir_fallback_report) {
            AutoLocker al(ir_fallback_lock);
            // fork() waits for the change (see recordLock())
            std::lock_guard<std::mutex> rl(threadContainerLock());
            ir_fallback_counts[reason]++;
        }
        if (q_env_is_set("QORE_IR_TRACE_FALLBACK")) {
            qore_stderr_printf("[ir-fallback] %s\n", reason.c_str());
        }
    }

    //! Prints the IR fallback report to stderr
    DLLLOCAL void printIRFallbackReport() const {
        if (!ir_fallback_report) {
            return;
        }
        AutoLocker al(ir_fallback_lock);
        if (ir_fallback_counts.empty()) {
            return;
        }
        printe("\n=== IR Fallback Report ===\n");
        int total = 0;
        for (const auto& entry : ir_fallback_counts) {
            printe("  %s: %d\n", entry.first.c_str(), entry.second);
            total += entry.second;
        }
        printe("  Total fallbacks: %d\n", total);
        printe("==========================\n");
    }

    typedef std::set<q_exp_t> q_exp_set_t;
    //! the expressions of the Program (Expression objects), guarded by exp_set_lock
    q_exp_set_t exp_set;
    //! guards exp_set, which threads change and read while they create, run and delete the expressions of the
    //! Program; the parse of an expression is serialized by the parse lock, but its deletion and its run are not
    //! (qore#6493); an expression is deleted after it is removed from the set, with the lock released, as its deletion
    //! can run code
    mutable std::mutex exp_set_lock;
    q_exp_t new_expression = nullptr;

    int tclear = 0;   // clearing thread-local variables in progress? if so, this is the TID

    //! the parse errors that were not reported because of only_first_except
    int exceptions_skipped = 0,
        ptid = 0;      // TID of thread destroying the program's private data

    //! every functional domain that code parsed into this Program uses, whether or not its parse options allow it
    /** recorded in AOT images, so that loading a module checks the restrictions of the Program loading it against
        the functionality the module's code uses, as parsing the module's source does (see qore_aot_module_init_v3())
    */
    QoreParseOptions aot_used_dom;
    //! the functional domains that a user module declares in its module header (\c domains), which its Program does
    //! not inherit from the Program loading it when the module is library code (see setModuleOwnDomains())
    int64 module_own_dom = QDOM_DEFAULT;
    //! the domains of \c module_own_dom that apply, as the module is library code (see setModuleOwnDomains()): the
    //! module's own code may use the functionality of these domains for any caller, also when a call is resolved at
    //! run time (see qore_relieve_module_declared_domains()); never a domain of a restriction locked for restricted
    //! code (locked_restrictions, see setModuleOwnDomainsIntern(), qore#7916); written under the write lock of the
    //! parse options and po_mutex, read without a lock (atomic)
    std::atomic<int64> module_trusted_dom{QDOM_DEFAULT};
    //! the restrictions that a user module header adds to the module's Program while its header is parsed
    //! (MOD_HEADER_PO), which do not apply to the functional domains declared on user code (see
    //! qore_program_private::parseDeniedDomains())
    int64 mod_header_dom = QDOM_DEFAULT;
    //! true while the init and del closures of the module header are parse-initialized (see
    //! qore_program_private::parseAddDomain())
    bool mod_header_closure_init = false;

    //! the restrictions that an AOT module Program inherited from the Program that loaded it
    /** source modules are parsed with these restrictions; AOT module code runs with them (see
        attachAOTEntryStatementBlock())
    */
    QoreParseOptions aot_inherited_po;
    //! the restrictions that a module parse option mask added to the parse options of the Program of a user module
    //! when it was created (see set_module_parse_option_mask() and load_module_masked()), named in the error of a
    //! directive that conflicts with the %modern that they complete (issue #5682)
    QoreParseOptions module_mask_added;

    std::string exec_class_name, script_dir, script_path, script_name, include_path;

    /*  The thread-local data of a family of Programs (program_family_thread_data):
        The thread-local data (save_thread_data(), get_thread_data(), ...) is shared by a family of Programs: a root
        Program, created without a parent, and every Program created from it or from one of its members.  Each thread
        has one hash in each family it uses the data of; the thread keeps it (ThreadProgramData::tld_map), and the root
        keeps the set of threads that have one (tld_registry), so that the root's teardown can free the hash of every
        thread, and a thread's end can free its hash in every family.

        Locks: a thread's hashes are guarded by its ThreadProgramData::pslock, the root's sets by tld_lock; tld_lock is
        taken while holding a thread's pslock or alone, and only the root's stripe lock (threadContainerLock(), a leaf
        lock) is taken while it is held, around a change of the sets; neither is held while a hash is dereferenced,
        as that can run destructors.  A thread touches a root only while it holds its own pslock and has a hash in the
        root's family; the root's teardown can only finish freeing the hashes after taking the pslock of every thread
        registered with it, so a root cannot be freed while a thread uses it this way.
    */
    //! the root of the family whose thread-local data this Program uses: this Program itself for a root
    /** Changed only when the root's teardown ends while this Program is still alive: this Program then becomes the
        root of a family of its own
    */
    std::atomic<qore_program_private*> tld_root{nullptr};

    //! the root this Program holds a dependency reference on, so that @ref tld_root cannot dangle, or nullptr
    qore_program_private* tld_parent_root = nullptr;

    //! leaf lock for tld_registry, tld_members and tld_final; the sets are changed under the stripe lock as well (see
    //! threadContainerLock())
    QoreThreadLock tld_lock;

    //! the threads that have thread-local data in this Program's family; used when this Program is a root
    std::set<ThreadProgramData*> tld_registry;

    //! the live Programs of this Program's family other than itself; used when this Program is a root
    std::set<qore_program_private*> tld_members;

    //! set when the teardown has freed the thread-local data of the family for the last time
    /** No thread can get thread-local data in the family afterwards; a member that is still alive becomes the root
        of a family of its own
    */
    bool tld_final = false;

    //! Makes this Program a member of the thread-local data family of its parent Program
    /** If the parent's family has been freed for the last time, this Program is the root of a family of its own
    */
    DLLLOCAL void joinThreadDataFamily(QoreProgram* p_pgm);

    //! Removes this Program from the family of its root and releases its dependency reference on the root
    DLLLOCAL void leaveThreadDataFamily();

    //! Releases the data that the construction of a Program that fails has made: the values of its defines, the data
    //! of its namespaces (the process-information variables) and its constants, and its namespaces
    /** The Program's destructor does not run, or runs without the data being released, as only clearing a Program
        releases them (qore#8772).  No code of the Program has run, but module code can have: the external data that
        the Program copied from its parent (copy() and init(), see copyExternalData()), which the derived constructor
        releases before this is called, as del() does.  The registered cleanup callbacks are called first, as by
        clearNamespaceData().

        Nothing is thrown: the caller leaves the thread-local data family of the parent afterwards in any case
        (leaveThreadDataFamily()), or the family's root would use the Program after it has been freed.  The release
        makes no allocation but that of the batch that decides the fate of the namespace's declarations
        (QoreTypeOwnerBatch); its exceptions go to failed_construction_xsink, made with the Program; a step that fails
        does not keep the others from releasing their data, and the namespace tree is deleted without the batch if
        the batch cannot be made, as a copy of a namespace tree that fails frees what it copied.
    */
    DLLLOCAL void releaseFailedConstructionData() noexcept;

    //! Takes the external data that the Program copied from its parent and releases it, for a construction that fails
    /** Nothing is thrown; the errors of the modules' callbacks go to failed_construction_xsink (qore#8772)
    */
    DLLLOCAL void releaseFailedConstructionExternalData() noexcept;

    //! The sink of the exceptions that the release of what a construction that fails has made raises (qore#8772)
    /** Made with the Program, so that the release needs no memory for it; the exceptions are not the caller's, whose
        construction failed, and are discarded
    */
    ExceptionSink failed_construction_xsink;

    mutable QoreThreadLock tlock;  // thread variable data lock, for accessing the thread variable data map and the thr_init variable
    mutable QoreCondition tcond;   // cond variable for tclear to become false, used only with tlock
    mutable unsigned twaiting = 0; // threads waiting on tclear to become false

    // thread-local variable storage - map from thread ID to thread-local storage; protected by tlock, and its
    // structure is changed under the stripe lock as well (see threadContainerLock())
    pgm_data_map_t pgm_data_map;

    //! the time zone of the Program
    /** atomic: TimeZone::set*() changes it in one thread while the Program's other threads read it (currentTZ(),
        currentTZIntern(): now(), date(), ...); the zone objects are not changed once published, so a reader that
        loads the pointer with acquire semantics sees the whole zone (qore#6346)
    */
    std::atomic<const AbstractQoreZoneInfo*> TZ{nullptr};

    //! the URL parse mode of the Program (QORE_URL_PARSE_*), or -1 if it follows the process-wide mode
    /** set with Program::setUrlParseMode() and inherited from the Program that creates it (qore#8827); a mode set by
        code that a restricting sandbox governs has the floor flag of QoreProgram.cpp: it is then never less strict
        than the process-wide mode (read with qore_program_get_url_parse_mode())
    */
    std::atomic<int> url_parse_mode{-1};

    //! takes the URL parse mode that the creating code's Program sets if it is stricter than the one set here
    /** A Program that sets no mode (-1) follows the process-wide mode; a mode set by the creator is taken when this
        Program sets none or a less strict one; the floor flag of either is kept, so the Program is never less
        strict than its parent or its creator, also when the process-wide mode is made stricter later (qore#8827)
    */
    DLLLOCAL void inheritUrlParseMode(const QoreProgram& creator);

    //! the argument of the last %set-time-zone directive (a region name or a UTC offset), or empty if none
    /** qcc records it in the AOT image, whose loader sets the time zone of the Program with it (qore#6270)
    */
    std::string time_zone_directive;
    //! true if the %set-time-zone directive recorded in \c time_zone_directive follows the header of a user module,
    //! whose declared domains have then removed the restrictions they relieve (qore#6270)
    bool time_zone_after_module_header = false;
    //! true if the %set-time-zone directive recorded in \c time_zone_directive applies only to a load of the module
    //! as library code: the module's own restriction disallowed it where it is, and the locale control domain that its
    //! header declares removes the restriction in a load as library code (qore#6352)
    bool time_zone_trusted_only = false;
    //! true if the module's code restricts locale control again after its header (%no-locale-control): a load as
    //! library code does not lift that restriction (qore#6352)
    bool locale_control_restricted_after_header = false;
    //! true once the header of a user module has been parsed (QoreUserModuleDefContextHelper::close())
    bool module_header_closed = false;

    // lock serializing changes to sandbox_manager with the lookups that take a reference to it
    QoreThreadLock sm_lock;

    //! sandbox manager for security restrictions, or nullptr if the program is not sandboxed
    /** Written only under sm_lock.  Atomic because getSandboxManagerRef() reads it without the lock first: it is
        called at every cancellation point (every IR loop iteration, via qore_check_cancel()), almost always for a
        program with no manager, and sm_lock is shared by every thread running in the program.
    */
    std::atomic<QoreSandboxManager*> sandbox_manager{nullptr};

    //! true if the code of the Program is sandboxed; never cleared once set (see qore_program_is_sandboxed())
    /** Set when a sandbox manager is set on the Program, when the Program is created by code that a sandbox governs
        or by the code of a sandboxed Program, by Qore code or by C++ code acting for it (decided in the constructor
        for every Program; see qore_caller_is_sandboxed()), and for a user module that a sandboxed Program loads by
        a path it chose (inherit_module_sandbox_manager()).  A Program that sandboxed code creates has no manager of
        its own (the code it runs is governed by its callers), so the manager alone cannot tell that its code is not
        trusted; the flag also outlives the manager, which is cleared when the Program is deleted.
    */
    std::atomic<bool> sandboxed{false};

    //! Sets @ref sandboxed, and records that sandboxed code exists in the process (qore_sandboxed_code_present,
    //! qore_owner_rules_present)
    /** The manager that denies every policy access is created first (qore#8286): the gate of sandboxed code is never
        open without it, so that the policy lookup of code whose policy cannot be resolved never allocates

        @throw std::bad_alloc the manager that denies every policy access cannot be created; nothing is changed
    */
    DLLLOCAL void setSandboxedFlag() {
        qore_sandbox_prepare_deny_all();
        // before the Program's flag: a reader that finds the Program sandboxed (acquire) finds both process-wide
        // flags set (qore#6842, qore#7374)
        qore_note_sandbox_seen();
        QORE_ASSERT_SANDBOX_SEEN("Program marked sandboxed");
#ifdef DEBUG
        qore_dbg_sandbox_mark_counted();
#endif
        qore_sandboxed_code_present.store(true, std::memory_order_release);
        qore_owner_rules_present.store(true, std::memory_order_release);
        // mark the Program's class gate as well so method call references created by classes declared by sandboxed
        // code run their non-public method checks in the creator's class context (qore#8007, qore#8774)
        if (pwo.parse_options.lent_gate) {
            pwo.parse_options.lent_gate->store(true, std::memory_order_release);
        }
        // a sandboxed Program does not hold the DEBUGGER domain unless it allows the debugger (qore#8782)
        qore_note_program_debugger_lack();
        sandboxed.store(true, std::memory_order_release);
    }

    //! true if restricted code created the Program or committed code in it with no restricting sandbox that the
    //! Program keeps; set when the Program is created or the code is committed, never cleared once set (see
    //! qore_program_is_restricted(); qore#7737)
    std::atomic<bool> restricted_marked{false};

    //! The trust of the sandboxes that releaseSandboxManagers() released (qore#9373)
    enum ReleasedSandboxTrust : uint8_t {
        //! no sandbox manager of the Program was released
        QPRT_NONE = 0,
        //! every manager released trusted the Program's code with uncontrolled APIs (and the Program was not marked
        //! restricted)
        QPRT_TRUSTED = 1,
        //! a manager released did not trust the Program's code with uncontrolled APIs, or the Program was marked
        //! restricted (once set, never cleared)
        QPRT_RESTRICTED = 2,
    };

    //! The trust of the sandboxes of the Program as they were when releaseSandboxManagers() released them
    /** A ReleasedSandboxTrust value.  qore_program_restricted_state() fails closed for a sandboxed Program whose
        sandboxes are gone, but tells a Program whose released sandboxes trusted its code from one whose sandboxes did
        not, so that the restricted classification of the code that captures a context, or that marks the Programs and
        classes that it creates (qore_caller_has_restricted_code()), does not count a deleted Program that was trusted
        as restricted code (qore#9373).  Stored under \c sm_lock before the managers are taken out of their slots and
        before \c any_sandbox_manager is cleared, with release ordering, so that a lookup that finds the managers gone
        (under \c sm_lock, or by an acquire load of \c any_sandbox_manager) finds the value stored
    */
    std::atomic<uint8_t> released_sandbox_trust{QPRT_NONE};


    //! the sandbox of the code that created the Program or added code to it (referenced), or nullptr
    /** Set when sandboxed code, or C++ code acting for it, creates the Program (in the constructor) or commits code
        that it parsed in it (internParseCommit()), to the manager that governs that code (qore_caller_sandbox_refs());
        a later addition combines its manager with the one already set, so it never loosens the sandbox.  It governs
        the Program's code together with \c sandbox_manager wherever the code runs, called by trusted code included
        (an imported function, a function copied into an evaluation Program, a call by a thread that a binary module
        entered the Program with), as every lookup of a Program's sandbox resolves it (getSandboxManagerRefs()).
        Program::setSandboxManager() does not change it, so the Program's code cannot lose the sandbox of the code
        that created it.  Written only under sm_lock; released with \c sandbox_manager when the Program is cleared or
        destroyed.
    */
    std::atomic<QoreSandboxManager*> creator_sandbox_manager{nullptr};

    //! true once any sandbox manager of the Program was set (own, kept or kept policy); cleared when they are released
    /** The check made on every entry into the Program and at every cancellation point (hasSandboxManager()), so that
        a Program with no manager costs one load, as before.  Set before a manager is published, so a lookup that finds
        it false finds no manager, exactly as if it had run just before the manager was set.
    */
    std::atomic<bool> any_sandbox_manager{false};

    //! true if the Program had a sandbox manager of its own and has none now (see lostSandbox())
    /** Written with \c sandbox_manager, under the same \c sm_lock: set when the manager is removed or released, cleared
        when one is set
    */
    bool own_manager_lost = false;

    //! true if the Program had a manager of its creator's sandbox and has none now (see lostSandbox())
    /** Written under the same \c sm_lock with \c creator_sandbox_manager and \c creator_policy_manager, which only
        releaseSandboxManagers() clears
    */
    bool creator_manager_lost = false;

    //! true if the Program is a host Program: created with no Program running; its code is not restricted for time
    //! zones (QoreTimeZoneManager::callerRestricted())
    bool tz_host = false;

    //! the accounts of the code that made the Program, if that code is not trusted, or empty (see QoreTypeAccount)
    /** Set in the constructor and not changed afterwards, so it is read without a lock.  The Program's code counts in
        them also if the Program gets a sandbox manager later, so that untrusted code gets no new limits by making
        Programs or by having other code make them
    */
    qore_type_accounts_t creator_type_accounts;

    //! the account of the Program, used if it has neither \c creator_type_accounts nor a sandbox manager; never empty
    //! once the Program is constructed, and not changed afterwards
    std::shared_ptr<QoreTypeAccount> own_type_account;

    //! the temporary directory of the Program set with Program::setTempDir() or taken from its creator, if any
    /** Util::tmp_location() gives it to the code of the Program (SandboxManager::callerTempDir()) instead of the
        directory of the environment or the platform default (qore#7656); guarded by \c temp_dir_lock
    */
    std::string temp_dir;
    //! true if \c temp_dir is set
    bool has_temp_dir = false;
    //! guards \c temp_dir and \c has_temp_dir
    mutable std::mutex temp_dir_lock;

    //! sets or clears (\a dir nullptr) the temporary directory of the Program (see Program::setTempDir())
    DLLLOCAL void setTempDir(const char* dir) {
        // the copy is made before the lock: it can throw std::bad_alloc, and the swap cannot
        std::string n(dir ? dir : "");
        std::lock_guard<std::mutex> lg(temp_dir_lock);
        // fork() waits for the change (see recordLock())
        std::lock_guard<std::mutex> rl(threadContainerLock());
        temp_dir.swap(n);
        has_temp_dir = dir != nullptr;
    }

    //! returns true if the Program has a temporary directory
    DLLLOCAL bool hasTempDir() const {
        std::lock_guard<std::mutex> lg(temp_dir_lock);
        return has_temp_dir;
    }

    //! returns the temporary directory of the Program as a new string, or nullptr if it has none
    DLLLOCAL QoreStringNode* getTempDir() const {
        std::lock_guard<std::mutex> lg(temp_dir_lock);
        return has_temp_dir ? new QoreStringNode(temp_dir) : nullptr;
    }

    //! true if \c sandbox_manager adds to the sandbox of the Program's callers instead of governing its code alone
    /** Set when code that a sandbox governs sets the manager with Program::setSandboxManager() (see
        setOwnSandboxManager()): the walk of the thread's sandbox stack visits the manager and goes on to the callers,
        as for \c creator_sandbox_manager, so that the manager never governs the calling code's own calls into the
        Program alone.  A manager that trusted code that no sandbox governs sets (and one set with the C++ API) governs
        the Program's code alone, as before.  Written with \c sandbox_manager under \c sm_lock, and read with it
        (getSandboxManagerRefs()).
    */
    std::atomic<bool> own_manager_additive{false};

    //! the policy sandbox of the code that created the Program or added code to it (referenced), or nullptr
    /** The manager for policy checks (filesystem, network, uncontrolled APIs) of the same code as
        \c creator_sandbox_manager, resolved as a policy check resolves it (qore_find_thread_sandbox_policy_manager_ref()):
        a Program that trusted code creates under a policy barrier or a system-policy capability for a sandboxed
        caller (SandboxManager::createSystemPolicyCall()) has the caller's sandbox for everything but its policy, as
        the code that created it does.  Written with \c creator_sandbox_manager.
    */
    std::atomic<QoreSandboxManager*> creator_policy_manager{nullptr};

    //! the key of the count of the governed code that created the Program in a QoreReleaseBound, or 0 (qore#9751)
    /** Set by the constructor only.  The stores of all Programs that a sandbox's code creates, also through Programs
        that it created and gave managers of their own, are counted together by it; the managers cannot tell: a new
        composition of them is made for each Program (see qore_release_owner_key())
    */
    uint64_t release_creator_key = 0;

    //! A sandboxed Program can still be a call context after clear(). Keep its governing managers for stack walks
    //! until the Program is destroyed (or a later full release) (qore#9396). Protected by sm_lock.
    QoreSandboxManager* context_own = nullptr;
    QoreSandboxManager* context_creator = nullptr;
    QoreSandboxManager* context_policy = nullptr;
    //! true while context_own / context_creator / context_policy hold managers retained at clear() for stack walks
    /** Written under sm_lock before any_sandbox_manager is cleared, and cleared on a full release, so stack walks can
        skip sm_lock for every Program that has no live or retained managers (qore#9396).
    */
    std::atomic<bool> has_context_sandbox{false};

    //! the sandbox of the code that parsed the pending code of the Program (referenced), or nullptr
    /** Set by a parse entry point for sandboxed code (pendCreatorSandbox()) once the parse may go ahead, attached to
        the Program (addCreatorSandbox()) when internParseCommit() commits the code, and dropped when the code is
        rolled back, so that a parse that is refused or fails changes nothing.  Accessed with the parse lock held.
    */
    QoreSandboxManager* pending_creator_sandbox = nullptr;
    //! the policy manager of \c pending_creator_sandbox (referenced), or nullptr
    QoreSandboxManager* pending_creator_policy = nullptr;
    //! the sandbox of the code that created the Program or added code to it as it will be once the pending code is
    //! committed: \c creator_sandbox_manager combined with \c pending_creator_sandbox (referenced), or nullptr
    /** Made by pendCreatorSandbox() and returned by getCreatorSandboxRefsOrPending()
        (qore_program_get_creator_sandbox()) in the thread that holds the parse lock, so that module code that the
        parse or the commit of the pending code
        runs (a class handler of a namespace) sees the sandbox of the code that added the pending code, also when
        other code commits it (qore#8243).  Accessed with the parse lock held.
    */
    QoreSandboxManager* pending_creator_view = nullptr;
    //! \c creator_policy_manager combined with \c pending_creator_policy, as \c pending_creator_view (referenced),
    //! or nullptr
    QoreSandboxManager* pending_policy_view = nullptr;
    //! true while \c pending_creator_view or \c pending_policy_view is set; read without the parse lock, so that a
    //! thread that holds no parse lock of the Program does not check whether it holds it (qore#8243)
    std::atomic<bool> pending_creator_set{false};
    //! true if restricted code was on the call stack of the code that parsed the pending code (qore#7635); with the
    //! parse lock held
    /** The parsing code acts for the restricted code, also when a manager that trusts its code governs it, which is
        attached to the Program for it: the private access of its classes is decided with this flag (see
        qore_caller_has_restricted_code() and pendingCreatorSandboxIsRestricted())
    */
    bool pending_restricted_caller = false;
    //! pending_restricted_caller of the code being committed, for the classes that the commit commits; with the parse
    //! lock held
    bool commit_restricted_caller = false;
    //! true if the pending code was parsed by restricted code with no restricting sandbox that the Program keeps: the
    //! Program is marked restricted (restricted_marked) when the code is committed (qore#7737); with the parse lock held
    bool pending_restricted_mark = false;

    //! true if the Program stays allocated while any code can run: a module's Program (see
    //! qore_program_set_module_lifetime()); never cleared once set
    std::atomic<bool> module_lifetime{false};

    // define map
    dmap_t dmap;

    //! the defines in dmap that were not set by the Program's host: defined in its source with %define, or with
    //! Program::define() by code that is not trusted (see qore_caller_is_untrusted())
    /** A conditional on one of them in an AOT module makes the module depend on where it is loaded (see
        parseIsDefined()); guarded like dmap
    */
    std::set<std::string> source_defines;
    //! the names of the built-in defines, which are fixed for the library (qore#6351)
    strset_t builtin_defines;

    struct source_parse_define_t {
        std::string source_file;
        std::string define;
    };

    std::vector<source_parse_define_t> source_parse_defines;

    struct source_parse_type_import_t {
        std::string source_file;
        std::string qore_path;
        std::string type_path;
        bool hashdecl = false;
        bool or_nothing = false;
    };

    std::vector<source_parse_type_import_t> source_parse_type_imports;

    //! a constant of another source file whose value the parse of this source folded (qore#5798)
    /** the value and declaration hashes are computed when the symbol index is written, from the entry, which the
        Program owns: they are then exactly the hashes that the provider publishes for the constant
    */
    struct source_parse_constant_import_t {
        std::string source_file;
        std::string qore_path;
        const ConstantEntry* entry = nullptr;
        bool class_constant = false;
    };

    std::vector<source_parse_constant_import_t> source_parse_constant_imports;
    //! the (entry, consuming source file) pairs already recorded
    std::set<std::pair<const ConstantEntry*, std::string>> source_parse_constant_import_keys;

    enum class source_parse_call_import_kind_t {
        Function,
        Method,
    };

    struct source_parse_function_import_t {
        std::string source_file;
        std::string qore_path;
        std::string provider_source_file;
        source_parse_call_import_kind_t kind = source_parse_call_import_kind_t::Function;
    };

    std::vector<source_parse_function_import_t> source_parse_function_imports;

    // thread initialization user code
    ResolvedCallReferenceNode* thr_init = nullptr;
    //! the run-time parse options of the code that set thr_init, which it runs with (qore#6208); protected by tlock
    QoreThreadRuntimeParseOptions thr_init_po;

    //! the thread entry and exit handlers (Program::setThreadEntryHandler()), or nullptr
    /** Written only under tlock.  Atomic because a thread entering the Program reads it without the lock first, so
        that entering a Program without handlers takes no lock.
    */
    std::atomic<QoreThreadEntryHandlers*> thread_entry_handlers{nullptr};

    //! true while thread entry handlers are set or if the Program had them when it was deleted (qore#9709)
    /** Cleared only when handlers are explicitly cleared with setThreadEntryHandler(NOTHING, NOTHING) while the
        Program is alive; kept across destruction so a call reference created by a Program that had handlers still
        takes the gated creator-entry path and fails with PROGRAM-ERROR after deletion.
    */
    std::atomic<bool> had_thread_entry_handlers{false};

    //! the Program object that reports thr_init and the thread entry and exit handlers to the garbage collector
    /** Held with a weak reference and changed only under tlock; nullptr for a Program without a Program object, and
        once the object has been destroyed or has given up the Program.  See design/dgc.md Pattern B and
        design/program-thread-entry-handlers.md.
    */
    qore_object_private* scan_holder = nullptr;

    //! true if the object in scan_holder counts the Program in its private data scans; changed only under tlock
    bool scan_registered = false;

    // return value for use with %exec-class; changed under tlock, which the private-data visitor reads it under
    // (replaceExecClassValue(), qore#6948)
    QoreValue exec_class_rv{};

    // exec-class instance - kept alive until all threads terminate to prevent
    // premature destruction of members that background threads may reference; changed under tlock, as exec_class_rv
    QoreValue exec_class_inst{};

    //! the number of threads that read the values of the Program for the value-aware registration checks
    //! (qore_program_check_values()); under tlock (qore#6948)
    unsigned values_visitors = 0;
    //! set under tlock when del() starts releasing the data of the Program: the private-data visitor refuses the
    //! Program from then on, and del() waits for the visitors counted in values_visitors first (qore#6948)
    bool values_closed = false;
    //! signalled under tlock when values_visitors reaches zero while values_closed is set (qore#6948)
    QoreCondition values_cond;

    // public object that owns this private implementation
    QoreProgram* pgm;

    DLLLOCAL qore_program_private_base(QoreProgram* n_pgm, const QoreParseOptions& n_parse_options,
            QoreProgram* p_pgm = nullptr, const QoreParseOptions* p_parse_options = nullptr,
            const QoreParseOptions* positive_mask = nullptr)
            : plock(&ma_recursive),
            pwo(n_parse_options),
            sb(this),
            only_first_except(false),
            po_allow_restrict(true),
            base_object(false),
            requires_exception(false),
            parsing_done(false),
            ns_const(false),
            ns_vars(false),
            expression_mode(false),
            expression_closure(false),
            parsing_stub_declarations(false),
            pgm(n_pgm) {
        printd(QPP_DBG_LVL, "qore_program_private_base::qore_program_private_base() this: %p pgm: %p po: " QLLD "/"
            QLLD "\n", this, pgm, n_parse_options.getHi(), n_parse_options.getLo());

        // must set priv before calling setParent()
        pgm->priv = (qore_program_private*)this;

        // a child that cannot be constructed (std::bad_alloc) leaves the thread-local data family of its parent,
        // which it joined in setParent(): its destructor does not run, and the family's root would otherwise use it
        // after it has been freed (qore#8772)
        try {
            if (p_pgm) {
                setParent(p_pgm, n_parse_options, p_parse_options);
            } else {
                TZ.store(QTZM.getLocalZoneInfo(), std::memory_order_release);
                newProgram();
                // a Program without a parent takes the execution mode requested for the process, if any
                // (qore_set_default_exec_mode())
                inheritExecMode(nullptr);
            }
            // Narrow positive options before applyParseOptionImplications() and setDefines(), so that a child
            // created during a lent call (e.g. a child of a module Program) neither keeps the parent's positive
            // options nor retains copied %ifdef PO_ALLOW_* defines for stripped options (qore#9559)
            if (positive_mask) {
                QoreParseOptions keep = *positive_mask | ~QoreParseOptions::POSITIVE_OPTIONS
                    | QoreParseOptions(PO_ALLOW_REPARSE);
                QoreParseOptions stripped = pwo.parse_options & ~keep;
                pwo.parse_options &= keep;
                if (p_pgm && stripped) {
                    clearStrippedDefines(stripped);
                }
            }
            // Apply parse-option implications once pwo.parse_options is fully populated
            // (setParent may OR in inherited restrictions from the parent Program).
            applyParseOptionImplications();
            syncExecModeWithParseOptions();

            // initialize global vars
            // the process-information variables are empty in a Program restricted from external information: the
            // Program's own options decide, with the restrictions that it inherits from its parent or creator (a
            // child of restricted code is restricted although the options it was created with are not)
            bool no_external_info = static_cast<bool>(pwo.parse_options.loadShared() & PO_NO_EXTERNAL_INFO);

            initProcessInfoVars(no_external_info);
            setDefines();
        } catch (...) {
            // the release throws nothing, so the Program always leaves the family, last, as del() does: the release
            // of the dependency reference on the family's root can delete the root (qore#8772)
            releaseFailedConstructionData();
            leaveThreadDataFamily();
            throw;
        }
    }

    DLLLOCAL ~qore_program_private_base() {
        printd(QPP_DBG_LVL, "qore_program_private_base::~qore_program_private_base() this: %p pgm: %p\n", this, pgm);
        // the destructor of qore_program_private has left the family already, unless the construction of the
        // Program failed after this base was constructed (qore#8772)
        leaveThreadDataFamily();
    }

    DLLLOCAL const QoreProgramLocation* getLocation(int sline, int eline);

    //! Interns a string for code deserialized from AOT data; it is never rolled back (issue #6354)
    DLLLOCAL const char* addRuntimeString(const char* str);
    //! Returns a unique location for code deserialized from AOT data; it is never rolled back (issue #6354)
    DLLLOCAL const QoreProgramLocation* getRuntimeLocation(const QoreProgramLocation& loc, int sline, int eline);
    //! Returns a unique location with the file of the current parse location for code deserialized from AOT data;
    //! it is never rolled back (issue #6354)
    DLLLOCAL const QoreProgramLocation* getRuntimeLocation(int sline, int eline);
    DLLLOCAL const QoreProgramLocation* getLocation(int sline, int eline, int scol, int ecol);
    DLLLOCAL const QoreProgramLocation* getLocation(const QoreProgramLocation&, int sline, int eline);
    DLLLOCAL const QoreProgramLocation* getLocation(const QoreProgramLocation&, int sline, int eline,
        int scol, int ecol);
    //! returns the unique location equal to \a loc, which is added if it is not there yet
    DLLLOCAL const QoreProgramLocation* getLocationIntern(const QoreProgramLocation& loc);

    //! Returns true if the parse options have every option of %modern (PO_MODERN)
    DLLLOCAL static bool isModern(const QoreParseOptions& po) {
        return (po & PO_MODERN) == PO_MODERN;
    }

    //! The options that %modern implies beyond its own (PO_MODERN); they cannot be disabled while it is in effect
    /** %modern guarantees a consistent set of parse options, which the compiled execution modes rely on (issue #5682)
    */
    DLLLOCAL static QoreParseOptions modernImpliedOptions() {
        return QoreParseOptions::NO_SUMMARIZE | QoreParseOptions::STREAMING_ANY | PO_NEGATIVE_OFFSETS;
    }

    //! The compatibility options that change the meaning of code; they cannot be set while %modern is in effect
    /** and %modern cannot be set while one of them is in effect (getModernConflict()); see issue #5682
    */
    DLLLOCAL static QoreParseOptions modernIncompatibleOptions() {
        return QoreParseOptions(PO_BROKEN_NARROWED_TYPES | PO_STRICT_BOOLEAN_EVAL | PO_BROKEN_LIST_PARSING
                | PO_BROKEN_LOGIC_PRECEDENCE | PO_BROKEN_INT_ASSIGNMENTS | PO_BROKEN_OPERATORS
                | PO_BROKEN_LOOP_STATEMENT | PO_BROKEN_REFERENCES | PO_BROKEN_SPRINTF | PO_BROKEN_CAST
                | PO_BROKEN_NAMESPACE_RESOLUTION | PO_BROKEN_RANGE | PO_BROKEN_VARARGS | PO_BROKEN_LIST_RANGE)
            | QoreParseOptions::BROKEN_SOFT_TYPES | QoreParseOptions::BROKEN_AUTO_CAST
            | QoreParseOptions::BROKEN_GATE_INHERITANCE
            | QoreParseOptions::NO_STRING_INDEX_CHAR;
    }

    //! Appends the parse directives of the given options to the string, separated by ", "
    DLLLOCAL static void describeParseOptions(const QoreParseOptions& po, QoreString& str);

    //! Appends the parse directives that disable options implied by %modern to the string, separated by ", "
    DLLLOCAL static void describeDisabledModernOptions(const QoreParseOptions& po, QoreString& str);

    //! Appends the description of setting the options \a po in a Program with the options \a current that %modern
    //! does not allow (\a conflict, from getModernConflict(), and \a disabled_conflict for implied options explicitly
    //! disabled by directives) with the verb ("set" or "used") (issue #5682)
    DLLLOCAL static void describeModernSetConflict(const QoreParseOptions& current, const QoreParseOptions& po,
            const QoreParseOptions& conflict, const char* verb, QoreString& desc,
            const QoreParseOptions& disabled_conflict = QoreParseOptions());

    //! Appends the description of a source file that is parsed in %modern mode by its extension while options that
    //! %modern does not allow (\a conflict, and \a disabled_conflict for implied options explicitly disabled by
    //! directives) are in effect (issue #5682)
    DLLLOCAL static void describeModernSourceDefaultConflict(const char* filename, const QoreParseOptions& conflict,
            QoreString& desc, const QoreParseOptions& disabled_conflict = QoreParseOptions());

    //! Returns the options of the change that %modern does not allow with the given parse options, if any
    /** While %modern is in effect, a compatibility option that changes the meaning of code cannot be set
        (\a set true), nor can %modern be set while such an option is in effect (the option is returned), and an
        option that %modern implies cannot be disabled (\a set false) while %modern stays in effect; disabling one of
        %modern's own options (%old-style, %loose-args, ...) turns %modern off, which is allowed (issue #5682)
    */
    DLLLOCAL static QoreParseOptions getModernConflict(const QoreParseOptions& current, const QoreParseOptions& po,
            bool set) {
        if (set) {
            // also when the options set make up %modern themselves (ex: PO_MODERN | PO_BROKEN_RANGE), and when they
            // set %modern while such an option is in effect: %modern cannot be set after them (issue #5682)
            QoreParseOptions all = current | po;
            return isModern(all) ? all & modernIncompatibleOptions() : QoreParseOptions();
        }
        if (!isModern(current)) {
            return QoreParseOptions();
        }
        if (po & PO_MODERN) {
            return QoreParseOptions();
        }
        return po & modernImpliedOptions();
    }

    //! Raises the exception for a change of parse options that %modern does not allow; see getModernConflict()
    /** @return -1 if the change is not allowed, with the exception raised, 0 if it is allowed
    */
    DLLLOCAL static int checkModernConflict(const QoreParseOptions& current, const QoreParseOptions& po, bool set,
            const char* what, ExceptionSink* xsink,
            const QoreParseOptions& own_disabled = QoreParseOptions());

    //! Raises the parse exception for a parse directive that %modern does not allow; see getModernConflict()
    /** @param reset the compatibility options that %modern resets with the directive (see
        qore_program_private::getModernResetOptions()); they are no conflict
        @param own_disabled options that %modern implies that explicit parse directives disabled and that remain
        disabled in the current scope
    */
    DLLLOCAL int parseCheckModernConflict(const QoreProgramLocation* loc, const QoreParseOptions& po, bool set,
            const QoreParseOptions& reset = QoreParseOptions(),
            const QoreParseOptions& own_disabled = QoreParseOptions());

    //! Raises an exception if the options of a new Program request a compatibility option that %modern does not allow
    /** The Program has %modern from the options given or from its parent (issue #5682)

        @return -1 if the options are not allowed, with the exception raised, 0 if they are
    */
    /** @param parent the parent of the new Program, if any
        @param parent_po the parent's options, read once by the caller, which creates the Program with the same value
        (QoreProgram(QoreProgram*, const QoreParseOptions&, bool, const char*, const QoreParseOptions*)), so that the
        check and the inherited options use one value (issue #6176); ignored without a parent
        @param po the options of the new Program
        @param xsink for the exception
        @param what the API that creates the Program, for the message
    */
    DLLLOCAL static int checkNewProgramModernOptions(const QoreProgram* parent, const QoreParseOptions& parent_po,
            const QoreParseOptions& po, ExceptionSink* xsink, const char* what = "Program::constructor()");

    //! Returns the options of a Program, read once (see checkNewProgramModernOptions())
    DLLLOCAL static QoreParseOptions readParseOptions(const QoreProgram& p);

    // apply parse-option bit implications that cannot be encoded in the int64 PO_* macros
    /** %modern implies further options; the compatibility options that change the meaning of code cannot be in
        effect with it: every path that sets %modern or such an option refuses the combination (getModernConflict(),
        applyModernSourceDefault()); see issue #5682
    */
    DLLLOCAL void applyParseOptionImplications() {
        std::lock_guard<std::recursive_mutex> lg(pwo.parse_options.writeLock());
        pwo.parse_options = withImplications(pwo.parse_options.loadShared());
        noteOwnOptionsChanged();
    }

    //! Returns the options given with the options that they imply
    /** A change publishes the options with their implications at once, so that a reader never sees %modern without
        the options that it implies (issue #6078).
    */
    DLLLOCAL static QoreParseOptions withImplications(const QoreParseOptions& po) {
        QoreParseOptions rv = po;
        if (isModern(rv)) {
            assert(!(rv & modernIncompatibleOptions()));
            rv |= modernImpliedOptions();
        }
        // %modern sets %strict-parse-errors, which %no-strict-parse-errors disables also with %modern
        if (rv & QoreParseOptions::NO_STRICT_PARSE_ERRORS) {
            rv &= ~QoreParseOptions::STRICT_PARSE_ERRORS;
        } else if (isModern(rv)) {
            rv |= QoreParseOptions::STRICT_PARSE_ERRORS;
        }
        return rv;
    }

    //! returns true if the Program's own options support the compiled execution modes, which its execution mode
    //! follows (not the scoped options of a part of a parse)
    DLLLOCAL bool hasModernParseOptions() const {
        return qore_parse_options_support_ir(pwo.parse_options.loadShared());
    }

    DLLLOCAL void applyDefaultExecMode() {
        if (user_requested_exec_mode) {
            return;
        }

        exec_mode = hasModernParseOptions() ? QEM_TIERED : QEM_AST;
    }

    //! Sets the execution mode after the parse options are set or changed
    /** An execution mode that the parent requested explicitly (--exec-mode, Program::setExecMode()) is kept for as long
        as the Program's parse options support it, whatever else changes in them (the Program's own %modern, for
        example): AST supports all parse options, the other modes need %modern (qore_parse_options_support_ir()).
        Otherwise the Program has its automatic mode (applyDefaultExecMode()), and gets the inherited mode back when
        its parse options support it again (issue #5687).
    */
    //! Returns the execution mode that a child or module Program of this Program inherits, if any
    /** The explicitly requested mode: the Program's own (--exec-mode, setExecMode()), or the one it inherited, also
        while its own parse options do not support it, so that a Program created from a legacy child, for example,
        inherits it as well (issue #5687)

        @return true if a mode was requested explicitly, with the mode in \a mode
    */
    DLLLOCAL bool getInheritableExecMode(qore_exec_mode_t& mode) const {
        if (user_requested_exec_mode.load(std::memory_order_acquire)
                && !inherited_user_requested_exec_mode.load(std::memory_order_acquire)) {
            mode = exec_mode;
            return true;
        }
        if (inherited_user_requested_exec_mode.load(std::memory_order_acquire)) {
            mode = inherited_exec_mode;
            return true;
        }
        return false;
    }

    //! Inherits the explicitly requested execution mode of the given parent, if any, and sets the mode
    /** Used for child Programs (setParent()) and for the Programs of user modules (see ModuleManager.cpp); see
        syncExecModeWithParseOptions().  Without a parent (a Program created without one, or the Program of a module
        loaded without a requesting Program), the mode requested for the process (qore_set_default_exec_mode(): the
        qore binary's --exec-mode) is inherited, so that no Program runs in another mode than the one requested (a
        script run with --exec-mode=ir compiles no code to native code)
    */
    DLLLOCAL void inheritExecMode(const qore_program_private_base* parent) {
        qore_exec_mode_t mode = QEM_AST;
        bool inherited = parent ? parent->getInheritableExecMode(mode) : qore_get_default_exec_mode(mode);
        inherited_exec_mode = inherited ? mode : QEM_AST;
        inherited_user_requested_exec_mode.store(inherited, std::memory_order_release);
        user_requested_exec_mode.store(false, std::memory_order_release);
        syncExecModeWithParseOptions();
    }

    DLLLOCAL void syncExecModeWithParseOptions() {
        if (inherited_user_requested_exec_mode) {
            if (inherited_exec_mode == QEM_AST || hasModernParseOptions()) {
                exec_mode = inherited_exec_mode;
                user_requested_exec_mode = true;
                return;
            }
            user_requested_exec_mode = false;
        }

        applyDefaultExecMode();
    }

    static const char* getExecModeName(qore_exec_mode_t mode) {
        switch (mode) {
            case QEM_AST:
                return "AST";
            case QEM_IR:
                return "IR";
            case QEM_JIT:
                return "JIT";
            case QEM_TIERED:
                return "tiered";
        }
        return "unknown";
    }

    // Decide whether a filename should auto-enable %modern during parseFile().
    // Returns false if the basename's extension is exactly ".q" (legacy is the
    // only opt-out based on extension) or if the environment variable
    // QORE_OLD_STYLE_DEFAULT is set to a non-empty, non-"0" value (global
    // escape hatch for users migrating legacy codebases). Otherwise returns
    // true, so all other extensions — .qr, .qc, .qm, .qtest, .qsd, .qfd, .qrd,
    // .qore, or no extension at all — automatically get PO_MODERN.
    DLLLOCAL static bool should_auto_enable_modern(const char* filename) {
        QoreEnvironmentValue env_holder("QORE_OLD_STYLE_DEFAULT");
        const char* env = env_holder.c_str();
        if (env && *env && strcmp(env, "0") != 0) {
            return false;
        }
        const char* base = strrchr(filename, '/');
        base = base ? base + 1 : filename;
        const char* dot = strrchr(base, '.');
        if (dot && !strcmp(dot, ".q")) {
            return false;
        }
        return true;
    }

    DLLLOCAL void replaceParseOptionsIntern(const QoreParseOptions& po) {
        // the execution mode follows the options; another change must not come between them
        std::lock_guard<std::recursive_mutex> lg(pwo.parse_options.writeLock());
        // the options are the API's from now on
        directive_compat = QoreParseOptions();
        directive_disabled_modern_implied = QoreParseOptions();
        storeOwnParseOptions(withImplications(po));
        noteOwnOptionsChanged();
        syncExecModeWithParseOptions();
    }

    DLLLOCAL bool checkSetParseOptions(const QoreParseOptions& po) {
        // only return an error if parse options are locked and the option is not a "free option"
        // also check if options may be made more restrictive and the option also does so
        if ((po & QoreParseOptions::FREE_OPTIONS) == po) {
            return false;
        }
        // a Program created in a lent call for a borrower that does not hold the DEBUGGER domain cannot get it
        // (qore#8782)
        if (po_debugger_locked.load(std::memory_order_relaxed) && !!(po & debuggerDomainOptions())) {
            return true;
        }
        if (!po_locked) {
            return false;
        }
        if (!po_allow_restrict) {
            return true;
        }
        QoreParseOptions positive = po & QoreParseOptions::POSITIVE_OPTIONS;
        // a module whose Program has only the lock of its loader's restrictions keeps its own syntax options
        // (qore#7860)
        if (po_module_caller_lock) {
            positive &= ~moduleLockMaySet();
        }
        return !!positive;
    }

    //! the options that make a Program hold the DEBUGGER domain (qore_program_holds_debugger_domain()): a Program with
    //! po_debugger_locked cannot set them (qore#8782)
    DLLLOCAL static QoreParseOptions debuggerDomainOptions() {
        return QoreParseOptions(PO_ALLOW_DEBUGGER | PO_NO_CHILD_PO_RESTRICTIONS);
    }

    //! the positive options that the code of a module may set when the lock of its Program is only that of the
    //! restrictions of the code that loads it (po_module_caller_lock)
    /** Only \c PO_ALLOW_WEAK_REFERENCES, which allows the weak reference assignment operator and changes nothing
        that code can do; the other positive options give capabilities (\c PO_NO_CHILD_PO_RESTRICTIONS,
        \c PO_ALLOW_INJECTION, \c PO_ALLOW_DEBUGGER, \c PO_ENABLE_DEBUG, \c PO_ALLOW_REPARSE) or allow references
        that the garbage collector does not follow (\c ALLOW_OPAQUE_REFERENCES), which the code that loads the
        module may not have.  \c PO_ALLOW_REPARSE stays a capability here, although setParent() and
        restrictForCreator() keep it for a child, independent or evaluation Program created with it: it allows more
        code to be parsed into a Program whose restrictions are locked for the restricted code, and only a Program
        that its creator constructs with it needs it; no holder parses more code into the Program of a module
        (qore#7860, qore#8122, qore#9481)
    */
    DLLLOCAL static const QoreParseOptions& moduleLockMaySet() {
        static const QoreParseOptions may_set = QoreParseOptions(PO_ALLOW_WEAK_REFERENCES);
        return may_set;
    }

    //! returns true if disabling \a po is refused: the parse options are locked and \a po holds a restriction that
    //! limits what code can do, or options may not be changed at all
    /** The reciprocal of checkSetParseOptions(): disabling a positive option makes the Program more restrictive and
        is allowed as setting a restriction is, while disabling a restriction would lift what a locked Program has, as
        a child inherits its parent's restrictions.  Free options and the options of style and backward compatibility
        (\c PO_STYLE_OPTIONS, the other options of \c PO_MODERN, \c PO_REQUIRE_OUR and the keyword switches
        \c PO_NO_TYPEDEF, \c PO_NO_ENUM and \c PO_NO_TRANSIENT, which restrict how code is written, not what it can
        do) may be disabled, so that a locked child can parse code in another style
    */
    DLLLOCAL bool checkDisableParseOptions(const QoreParseOptions& po) {
        return (((po & QoreParseOptions::FREE_OPTIONS) != po) && po_locked
            && (!po_allow_restrict || !!(po & locked_restrictions & ~lockedMayDisable())));
    }

    //! the options that a locked Program may disable although they are locked in: free options, positive options and
    //! the options of style and backward compatibility (see checkDisableParseOptions())
    //! returns true if setting (\a set) or disabling \a po leaves the options in effect, \a current, as they are
    /** Such a change, a parse directive or a call that restates an option in effect, is accepted on a Program whose
        options are locked, as it adds and lifts nothing; any other change is checked against the lock (qore#8070).
        The options in effect have the options that they imply already (withImplications()), so a set changes nothing
        if they have every option that it sets and %modern resets none of them; the test is made on the masks only,
        as the options given are not validated yet (a conflict of %modern with a compatibility option is refused
        after it)

        @param reset the compatibility options that %modern resets with the change (see getModernResetOptions())
    */
    DLLLOCAL static bool isNoOptionChange(const QoreParseOptions& current, const QoreParseOptions& po, bool set,
            const QoreParseOptions& reset = QoreParseOptions()) {
        return set ? (!(po & ~current) && !(current & reset)) : !(current & po);
    }

    //! returns true if the lock of the parse options refuses setting (\a set) or disabling \a po, given the options
    //! in effect, \a current; po_mutex must be held
    DLLLOCAL bool lockRefuses(const QoreParseOptions& po, bool set, const QoreParseOptions& current,
            const QoreParseOptions& reset = QoreParseOptions()) {
        return (set ? checkSetParseOptions(po) : checkDisableParseOptions(po))
            && lockRefusesChange(po, set, current, reset);
    }

    //! returns true if the lock of the parse options refuses a change that checkSetParseOptions() or
    //! checkDisableParseOptions() refused, given the options in effect, \a current; po_mutex must be held
    /** A change that leaves the options in effect as they are is accepted (qore#8070), except that the module whose
        Program has the lock of the restrictions of the code that loads it (po_module_caller_lock) may not set a
        positive option that gives a capability (one not in moduleLockMaySet()), also when its Program has it already
        from the Program that loads the module (qore#7860)
    */
    DLLLOCAL bool lockRefusesChange(const QoreParseOptions& po, bool set, const QoreParseOptions& current,
            const QoreParseOptions& reset) {
        if (set && po_module_caller_lock && !!(po & QoreParseOptions::POSITIVE_OPTIONS & ~moduleLockMaySet())) {
            return true;
        }
        return !isNoOptionChange(current, po, set, reset);
    }

    DLLLOCAL static const QoreParseOptions& lockedMayDisable() {
        static const QoreParseOptions may_disable = QoreParseOptions::FREE_OPTIONS
            | QoreParseOptions::POSITIVE_OPTIONS
            | QoreParseOptions(PO_STYLE_OPTIONS | PO_MODERN | PO_REQUIRE_OUR | PO_NO_TYPEDEF | PO_NO_ENUM
                | PO_NO_TRANSIENT)
            | QoreParseOptions::NO_SUMMARIZE | QoreParseOptions::STRICT_PARSE_ERRORS;
        return may_disable;
    }

    //! returns the restrictions of a creator with the options \a creator_po that a Program that its code creates
    //! without making it its child takes
    /** Only the options that restrict what code can do, and the options that keep system code from a Program (an
        independent Program would otherwise get the system API that its creator does not have); not the options of
        style and backward compatibility, which the created Program sets for itself (an independent Program has its own
        %modern mode), nor the options that decide what user code a child inherits from its parent
    */
    DLLLOCAL static QoreParseOptions getCreatorRestrictions(const QoreParseOptions& creator_po);

    //! returns \a po restricted for a Program that the code of \a creator creates without making it its child
    /** An independent Program (\c Program::constructor() with \c independent set) and a Program created with
        \c ProgramControl::createEvalProgram() as a child of another Program are not children of the Program whose code
        creates them; they take its restrictions as a child would: the restrictions of the creator are added and the
        positive options that it does not have are removed, except \c PO_ALLOW_REPARSE, which only allows code to be
        parsed more than once.  This is done when the creator does not have
        \c PO_NO_CHILD_PO_RESTRICTIONS and has restrictions or is locked itself (a locked Program cannot give its
        children positive options it lacks), and whenever the calling code is sandboxed (see
        qore_caller_is_sandboxed()), as a Program governed by a sandbox cannot create an independent or evaluation
        Program that is free of its restrictions: then \c PO_NO_CHILD_PO_RESTRICTIONS is removed as well, so that the
        children of the new Program inherit them.  Code without restrictions that is not locked creates such a Program
        with the options it gives, as it has no restrictions that the Program could escape

        @param creator the Program whose code creates the new Program, if any
        @param po the options requested for the new Program
        @param restrictions set to the restrictions to lock in the new Program if the options were restricted
        @param restricted set to true if the options were restricted, in which case the new Program must be locked
        with lockCreatorRestrictions() and \a restrictions once it is created
    */
    //! returns true if \a creator can create an independent Program free of its restrictions (not sandboxed, not
    //! locked for the DEBUGGER domain (po_debugger_locked), and either has PO_NO_CHILD_PO_RESTRICTIONS or has neither
    //! creator restrictions nor locked parse options) (shared by restrictForCreator() and
    //! qore_program_holds_debugger_domain(); qore#9559, qore#8782); takes no lock (see its definition)
    DLLLOCAL static bool createsUnrestrictedPrograms(const QoreProgram* creator, bool sandboxed);

    DLLLOCAL static QoreParseOptions restrictForCreator(const QoreProgram* creator, const QoreParseOptions& po,
            QoreParseOptions& restrictions, bool& restricted);

    //! locks the options of \a pgm, created with options from restrictForCreator() that were restricted, so that
    //! \a restrictions, which restrictForCreator() returned, cannot be disabled
    DLLLOCAL static void lockCreatorRestrictions(QoreProgram& pgm, const QoreParseOptions& restrictions);

    //! locks \a restrictions, the restrictions of the code that loads a module that is not library code, in the
    //! module's Program \a pgm, which has them already (qore#7860)
    /** The module's own code keeps the positive options that change only its syntax (moduleLockMaySet()) unless the
        Program was locked before (\a was_locked: a container Program locked by its creator or with
        QoreProgram::lockOptions()); the lock that the constructor of a new module Program takes for the same code is
        such a lock as well, so \a was_locked is false for a Program that the module loader created
    */
    DLLLOCAL static void lockModuleCallerRestrictions(QoreProgram& pgm, const QoreParseOptions& restrictions,
            bool was_locked);

    //! returns true if the parse options of \a pgm are locked
    DLLLOCAL static bool optionsLocked(const QoreProgram& pgm);

    //! sets \a po in the Program's own options, without the compatibility options \a reset that %modern resets
    DLLLOCAL void setParseOptionsIntern(const QoreParseOptions& po,
            const QoreParseOptions& reset = QoreParseOptions()) {
        // the execution mode follows the options; another change must not come between them
        std::lock_guard<std::recursive_mutex> lg(pwo.parse_options.writeLock());
        QoreParseOptions after = withImplications((pwo.parse_options.loadShared() & ~reset) | po);
        directive_disabled_modern_implied &= ~after;
        storeOwnParseOptions(after);
        noteOwnOptionsChanged();
        syncExecModeWithParseOptions();
    }

    DLLLOCAL void addParseModule(const char* mod) {
        parse_modules.insert(mod);
    }

    //! Records the options that a directive of the Program gave a module that it loaded (see
    //! parse_module_restrictions), and whether the directive precedes the header of a user module
    DLLLOCAL void addParseModuleRestrictions(const char* mod, const QoreParseOptions& restrictions) {
        for (const auto& i : parse_module_restrictions) {
            if (i.module == mod) {
                return;
            }
        }
        parse_module_restrictions.emplace_back(mod, restrictions, module_header_closed ? 0 : QMDR_BEFORE_HEADER);
    }

    //! Records the module request of a %requires directive before or after the header of the module parsed
    /** a request before the header is loaded with the restrictions in effect there, one after it without the domains
        that the header declares (qore#6351)
    */
    DLLLOCAL void addModuleRequest(const char* spec, const char* name, bool loaded) {
        module_request_names[spec] = name;
        if (loaded) {
            loading_requires.insert(spec);
        }
        if (module_header_closed && (dom_restricted_after_header & module_own_dom)) {
            restricted_requires.insert(spec);
        }
        (module_header_closed ? post_header_requires : pre_header_requires).insert(spec);
    }

    //! Records a module or builtin feature that a module directive of the Program's parse loaded (qore#8195)
    /** @param spec the request, without its version requirement
        @param name the name of the module or feature
        @param path the path that a request by a relative path names, as the module loader resolves it, else empty
        @param reexport true if the directive reexports it; a module requested more than once is reexported if any
        of its directives reexports it
    */
    DLLLOCAL void addParseModuleImport(const char* spec, const char* name, std::string path, bool reexport) {
        for (ParseModuleImport& i : parse_module_imports) {
            if (i.name == name) {
                if (reexport) {
                    i.reexport = true;
                }
                return;
            }
        }
        parse_module_imports.push_back(ParseModuleImport{spec, name, std::move(path), reexport});
    }

    //! Records a %requires directive that the Program's parse read and whose request was loaded (qore#9303)
    DLLLOCAL void addParseRequiresDirective(const char* spec, const char* file, bool reexport) {
        parse_requires_directives.push_back(ParseRequiresDirective{spec, file ? file : "", reexport});
    }

    //! Records the module request of a %try-module directive that failed
    DLLLOCAL void addUnavailableTryModule(const char* spec) {
        if (std::find(unavailable_try_modules.begin(), unavailable_try_modules.end(), spec)
                == unavailable_try_modules.end()) {
            unavailable_try_modules.emplace_back(spec);
        }
    }

    //! Records a file that a %include directive opened while the Program was parsed
    DLLLOCAL void addIncludedFile(const char* path) {
        QoreString resolved;
        if (q_realpath(QoreString(path), resolved)) {
            included_files.insert(path);
        } else {
            included_files.insert(resolved.c_str());
        }
    }

    //! records a %module-cmd directive that was executed while parsing the Program
    /** @param options the restricting parse options that were in force at the directive, which a compiled program
        replays the command with
    */
    DLLLOCAL void addModuleParseCommand(const char* mod, const QoreString& cmd, const QoreParseOptions& options) {
        module_parse_commands.push_back(ModuleParseCommand{mod ? mod : "", cmd.c_str(), options});
    }

    //! Applies a %prepend-module-path / %append-module-path directive argument to this Program.
    /** Expands ${NAME} variable references (predefined macros + process environment) in `raw_path`,
        de-duplicates against the current list, and prepends/appends the expanded absolute path.

        @param prepend true for %prepend-module-path (new path added at index 0); false for %append-module-path
        @param raw_path the raw quoted-or-unquoted argument as captured by the scanner; leading and
               trailing whitespace and surrounding double-quotes are stripped
        @param loc parse location for error reporting

        @return 0 on success, -1 on parse error (parseException raised via parse_error)
    */
    DLLLOCAL int applyModulePathDirective(bool prepend, std::string raw_path, const QoreProgramLocation& loc);

protected:
    typedef vector_map_t<const char*, AbstractQoreProgramExternalData*> extmap_t;
    //typedef std::map<const char*, AbstractQoreProgramExternalData*, ltstr> extmap_t;
    //! the external data of binary modules; protected by plock
    extmap_t extmap;

    //! the number of child Programs copying the external data of this Program without plock (copyExternalData())
    /** While it is not 0, the entries of extmap are not removed (removeExternalData() waits), so that the copies can
        use them.  Protected by plock, signaled with ext_copy_cond.
    */
    unsigned ext_copy_count = 0;
    //! the number of threads in removeExternalData() waiting for ext_copy_count to become 0; protected by plock
    unsigned ext_copy_waiting = 0;
    //! signaled when ext_copy_count becomes 0 while ext_copy_waiting is set
    QoreCondition ext_copy_cond;

    //! returns the number of copies of the external data of this Program that the current thread is making
    /** The child of a fork() keeps only these in ext_copy_count (see qore_program_private::fixupAfterFork())
    */
    DLLLOCAL unsigned getOwnExtDataCopies() const;

    // objects captured from languages without deterministic garbage collection (e.g. jni, python);
    // each is held with a strong reference and released when this program is torn down, so the
    // captured objects' destructors run while the program is still valid (ptid == tid).  This makes
    // object lifetime deterministic despite the foreign runtime's non-deterministic GC.
    // protected by plock
    typedef std::map<QoreObject*, int64> saved_obj_map_t;
    saved_obj_map_t saved_objects;

    //! Makes this Program a child of \a p_pgm
    /** @param p_pgm the parent
        @param n_parse_options the options that the child was created with
        @param p_parse_options the parent's options as the creator read them for its checks (issue #6176), so that the
        child inherits the value that was checked; if nullptr, they are read here
    */
    DLLLOCAL void setParent(QoreProgram* p_pgm, const QoreParseOptions& n_parse_options,
            const QoreParseOptions* p_parse_options = nullptr);

    //! Records the Program that created this Program and the Programs that created it (see creator_ids)
    /** Called once, by setParent() or for an independent Program created by %Qore code
        (qore_program_private::setCreator())
    */
    DLLLOCAL void setCreatorChain(const QoreProgram& creator);

    //! Adds the Program whose code created this child Program, and the Programs that created it, after its parent
    /** For a child Program that the code of another Program than its parent creates
        (ProgramControl::createEvalProgram(), which a debugger calls for the Program that it debugs): both the parent
        and the creating code control it.  The chain must have been set by setParent(); IDs that it has are not added
        again
    */
    DLLLOCAL void addCreatorChain(const QoreProgram& creator);

    //! The IDs of the Programs that created this Program: its creator first, then the creator's creator, and so on
    /** Set once, by setParent() or, for an independent Program created by %Qore code (the \c Program constructor), by
        qore_program_private::setCreator(), and never changed afterwards, except that the chain of the Program that
        created a child Program for another Program is added by qore_program_private::addCreator() when the child is
        created; empty for a module Program or a Program created by C++ code without a parent.  Reflection allows a
        Program that created another Program to navigate it; see design/reflection-caller-privilege.md.
    */
    std::vector<qore_program_id_t> creator_ids;

    //! true if the code of a user module created this Program, or a Program that module code created did (qore#8703)
    /** Set with creator_ids, before the Program is shared (setCreatorChain() when it is created, addCreatorChain() for
        a child that ProgramControl::createEvalProgram() makes, before the object that holds the child is returned);
        it is atomic, with relaxed accesses, so that no reader of a Program that is reachable by other means (reflection,
        a listing of the Programs) can race with it.  A Program that module code creates does not inherit
        PO_IN_MODULE (qore#7067), so the module's privileges do not follow it; the flag instead marks it as a Program
        that the module keeps for all of its callers: the objects, closures and destructors of its code run for the
        caller that uses them, as the borrower of a lent Program (see ProgramThreadCountContextHelper::setOtherProgram()
        and QoreLentProgramInfoHelper).  Read when the thread switches to the Program, never in a call within it.

        A child that host code creates from such a Program (with its createEvalProgram() or with <tt>new Program</tt>
        in its code) is marked too, as the Program that creates it is the module's: it only adds restrictions (the
        child is the module's for the callers that use it).
    */
    std::atomic<bool> module_created{false};

    //! Returns true if the Program with the given ID created this Program, directly or through Programs it created
    DLLLOCAL bool isCreatedBy(qore_program_id_t pgm_id) const {
        return std::find(creator_ids.begin(), creator_ids.end(), pgm_id) != creator_ids.end();
    }

    //! copies the parent's external data into this Program and initializes it
    /** Called from qore_program_private's constructor rather than from setParent(), because
        AbstractQoreProgramExternalData::copy() documents that "the call is made after the child
        program has been completely set up" and modules rely on it: the python module's hook runs
        Qore code, which needs a Program that can be attached to.  setParent() runs from
        qore_program_private_base's constructor, where no member of the derived class exists yet.
    */
    /** @param xsink for the errors of the modules' callbacks; if nullptr, they are reported as unhandled exceptions

        @return 0 for OK, -1 if a copy or an init() failed: then the copies made are released, the Program has none of
        the parent's data, and its creator must delete it (issue #6786)
    */
    DLLLOCAL int copyExternalData(ExceptionSink* xsink);

    // for independent programs (not inherited from another QoreProgram object)
    DLLLOCAL void newProgram();

    DLLLOCAL void setDefines();
    //! removes copied parent parse-option defines whose options were stripped during construction (qore#9559)
    DLLLOCAL void clearStrippedDefines(const QoreParseOptions& stripped);

    //! see setModuleOwnDomains()
    DLLLOCAL int64 setModuleOwnDomainsIntern(int64 dom, bool apply);
};

class PreParseHelper {
protected:
    qore_program_private_base *p;
    bool swapped;

public:
    DLLLOCAL PreParseHelper(qore_program_private_base *n_p) : p(n_p), swapped(false) {
        if (!p->parseSink) {
            if (!p->pendingParseSink)
                p->pendingParseSink = new ExceptionSink;
            p->parseSink = p->pendingParseSink;
            swapped = true;
        }
    }

    DLLLOCAL ~PreParseHelper() {
        if (swapped) {
            p->parseSink = nullptr;
        }
    }
};

class qore_debug_program_private;

//! a hold of a counter of other threads' holds that a child process created with fork() keeps for the forking thread
/** A counter that counts the holds of threads (the calls in progress into a debug program) and that a thread waits on
    to reach zero would never reach it in a child created with
    fork() while other threads held it, as these threads do not exist there.  Each thread therefore records its own
    holds in a list of its own, which links objects on its stack (nothing is allocated), and the fork fixup sets each
    such counter to the number of holds of the forking thread (countOwn()), which runs the child handlers.
*/
class QoreForkCountedHold {
public:
    DLLLOCAL QoreForkCountedHold() = default;

    DLLLOCAL ~QoreForkCountedHold() {
        release();
    }

    //! records a hold of the given counter by the current thread
    DLLLOCAL void hold(const void* c) {
        assert(!counter);
        counter = c;
        next = top;
        top = this;
    }

    //! removes the hold, if any
    DLLLOCAL void release() {
        if (!counter) {
            return;
        }
#ifndef NDEBUG
        bool found = false;
#endif
        for (QoreForkCountedHold** p = &top; *p; p = &(*p)->next) {
            if (*p == this) {
                *p = next;
#ifndef NDEBUG
                found = true;
#endif
                break;
            }
        }
        // a hold is released by the thread that made it
        assert(found);
        counter = nullptr;
        next = nullptr;
    }

    //! returns the number of holds of the given counter by the current thread
    DLLLOCAL static unsigned countOwn(const void* c) {
        unsigned rv = 0;
        for (const QoreForkCountedHold* h = top; h; h = h->next) {
            if (h->counter == c) {
                ++rv;
            }
        }
        return rv;
    }

private:
    //! the counter held, or nullptr
    const void* counter = nullptr;
    //! the next hold of the thread
    QoreForkCountedHold* next = nullptr;
    //! the last hold of the thread
    DLLLOCAL static thread_local constinit QoreForkCountedHold* top;

    QoreForkCountedHold(const QoreForkCountedHold&) = delete;
    QoreForkCountedHold& operator=(const QoreForkCountedHold&) = delete;
};

//! counts a call in progress into a debug program; see QoreForkCountedHold
class AutoQoreCounterDec {
public:
    DLLLOCAL AutoQoreCounterDec() : cnt(nullptr), incFlag(false) {}

    DLLLOCAL AutoQoreCounterDec(QoreCounter* n_cnt, bool incNow = true): cnt(n_cnt), incFlag(false) {
        if (incNow) {
            inc();
        }
    }

    DLLLOCAL ~AutoQoreCounterDec() {
        dec();
    }

    DLLLOCAL void inc() {
        assert(!incFlag);
        assert(cnt);
        cnt->inc();
        fork_hold.hold(cnt);
        incFlag = true;
    }

    DLLLOCAL void inc(QoreCounter* n_cnt) {
        assert(!incFlag);
        assert(n_cnt);
        cnt = n_cnt;
        cnt->inc();
        fork_hold.hold(cnt);
        incFlag = true;
    }

    DLLLOCAL void dec() {
        if (incFlag) {
            incFlag = false;
            fork_hold.release();
            qore_counter_ops(cnt).dec();
        }
    }

private:
    QoreCounter* cnt;
    bool incFlag;
    //! the hold that a child created with fork() keeps for the forking thread
    QoreForkCountedHold fork_hold;
};

#ifdef DEBUG
DLLLOCAL void qore_dbg_debug_call_gap_enter(const qore_debug_program_private* dpgm);
DLLLOCAL void qore_dbg_debug_call_gap_before_wait(const qore_debug_program_private* dpgm, int count);
DLLLOCAL void qore_dbg_debug_call_gap_arm();
DLLLOCAL bool qore_dbg_debug_call_gap_wait_enter(int timeout_ms);
DLLLOCAL void qore_dbg_debug_call_gap_release();
DLLLOCAL void qore_dbg_debug_call_gap_disarm();
DLLLOCAL int qore_dbg_debug_call_gap_count_at_wait();
DLLLOCAL int qore_dbg_debug_call_gap_enter_count();
DLLLOCAL void qore_dbg_debug_call_gap_fixup_after_fork();
#endif

class QoreBreakpoint;

//! The thread entry and exit handlers of a Program, set with Program::setThreadEntryHandler()
/** Immutable once created; replacing a Program's handlers creates a new object.  A thread that runs the entry handler
    holds a reference until it has run the paired exit handler, so a replacement takes effect for later entries only.
    See design/program-thread-entry-handlers.md.

    Every reference to this object holds a reference to each handler as well.  The Program reports the handlers to
    the garbage collector as values of its object (see qore_program_private::scanMembers()), which counts one
    reference to each as internal; the reference of a thread that runs them is then seen as a reference from outside
    the cycle, so a cycle through the handlers is not collected while a thread uses them.
*/
class QoreThreadEntryHandlers {
public:
    //! the entry handler or nullptr
    ResolvedCallReferenceNode* const on_enter;
    //! the exit handler or nullptr
    ResolvedCallReferenceNode* const on_exit;
    //! the run-time parse options of the code that set the handlers, which they run with (qore#6208)
    /** A handler that is a call reference to builtin code sets no options of its own, and the thread that enters the
        Program has its own.  Without the application of a call of module code, as the handlers run for every thread
        that enters the Program
    */
    const QoreThreadRuntimeParseOptions po = QoreThreadRuntimeParseOptions::captureForThread();

    //! creates the object with one reference and a reference to each handler given
    DLLLOCAL QoreThreadEntryHandlers(const ResolvedCallReferenceNode* on_enter,
            const ResolvedCallReferenceNode* on_exit) : on_enter(on_enter ? on_enter->refRefSelf() : nullptr),
            on_exit(on_exit ? on_exit->refRefSelf() : nullptr) {
        assert(on_enter || on_exit);
    }

    DLLLOCAL QoreThreadEntryHandlers(const QoreThreadEntryHandlers&) = delete;
    DLLLOCAL QoreThreadEntryHandlers& operator=(const QoreThreadEntryHandlers&) = delete;

    //! references the object and each handler
    DLLLOCAL void ref() {
        if (on_enter) {
            on_enter->ref();
        }
        if (on_exit) {
            on_exit->ref();
        }
        refs.fetch_add(1, std::memory_order_relaxed);
    }

    //! dereferences the object and each handler; releasing the handlers can run destructors
    DLLLOCAL void deref(ExceptionSink* xsink) {
        // the handlers are read into locals before the count is decremented, because another thread can delete the
        // object as soon as the count reaches zero; the references this object holds on the handlers are released
        // only after that, so reading the members afterwards would use a deleted object
        ResolvedCallReferenceNode* e = on_enter;
        ResolvedCallReferenceNode* x = on_exit;
        if (refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            delete this;
        }
        if (e) {
            e->deref(xsink);
        }
        if (x) {
            x->deref(xsink);
        }
    }

private:
    std::atomic<int> refs{1};

    DLLLOCAL ~QoreThreadEntryHandlers() = default;
};

//! A compiled del closure of a local module that a compiled script embeds (qcc -c, qore#6015)
/** Held by the script's Program, which runs it when the Program is cleared, while the data of the Program exists, as
    the module manager runs the del closure of a source module that a script loads
*/
class AOTScriptDelClosure {
public:
    DLLLOCAL virtual ~AOTScriptDelClosure() = default;

    //! runs the closure once; exceptions are handled
    DLLLOCAL virtual void run() = 0;
};

//! The sandbox of the code that parses code in a Program, from the parse entry point to the pending code
/** Resolved by qore_program_private::getParseCreatorSandbox() before the parse switches to the Program, and given to
    qore_program_private::pendCreatorSandbox() once the parse may go ahead; owns its references
*/
struct QoreParseCreatorSandbox {
    //! the manager for all purposes but policy checks (referenced), or nullptr
    QoreSandboxManager* sm = nullptr;
    //! the manager for policy checks (referenced), or nullptr
    QoreSandboxManager* policy = nullptr;
    //! true if the parsing code is sandboxed, also when no manager of its sandbox was found (qore#7635)
    bool sandboxed = false;
    //! true if restricted code is on the parsing code's call stack, also when a manager of a Program that trusts its
    //! code governs the parsing code (see qore_caller_has_restricted_code()) (qore#7635)
    bool restricted = false;
    //! true if the Program is to be marked restricted when the code is committed: restricted code parses it with no
    //! restricting sandbox that the Program keeps (qore#7737)
    bool mark_restricted = false;

    DLLLOCAL QoreParseCreatorSandbox() = default;
    DLLLOCAL ~QoreParseCreatorSandbox();

    QoreParseCreatorSandbox(const QoreParseCreatorSandbox&) = delete;
    QoreParseCreatorSandbox& operator=(const QoreParseCreatorSandbox&) = delete;
};

class qore_pending_class_private;

#ifdef DEBUG
//! returns true if the current thread holds the lock of the registry of the data of classes (QoreClass.cpp,
//! qore#7702): no lock that comes before it in the lock order may be taken then; debug builds only
DLLLOCAL bool qore_data_registry_lock_held();
#endif

class qore_program_private : public qore_program_private_base {
public:
    //! the pending classes scoped to the Program, which it references (qore#7703); guarded by the lock of the registry
    //! of the pending classes (lib/QorePendingClass.cpp), and released when the Program has released its declarations
    //! and code (qore_program_release_pending_classes())
    std::vector<qore_pending_class_private*> pending_classes;
    //! true once the pending classes are released: no more can be created for the Program, nor bound; guarded as
    //! pending_classes
    bool pending_classes_closed = false;

    //! the del closures of the local modules that a compiled script embeds, in the order that the compiler gave them
    /** A module comes before the modules that it requires, as the closure of a module can use those (see qore#6015)
    */
    std::vector<std::unique_ptr<AOTScriptDelClosure>> aot_script_dels;

    //! runs the del closures of the embedded local modules in their order, once
    DLLLOCAL void runAOTScriptDelClosures() {
        // a closure that runs can end up registering no other
        std::vector<std::unique_ptr<AOTScriptDelClosure>> dels;
        dels.swap(aot_script_dels);
        for (auto& i : dels) {
            i->run();
        }
    }

    //! set when the exit hooks of the Program have started to run; guarded by the exit hook registry's lock
    /** No hook can be registered for the Program afterwards (see qore_register_exit_hook())
    */
    bool exit_hooks_closed = false;

    //! set by the module manager for the Program that it creates or takes for a user module, before the module's code
    //! is parsed or initialized: the Program is a module's from then on (qore_find_caller_program(), qore#7077);
    //! a Program that module code creates is not a module's (it does not inherit PO_IN_MODULE, qore#7067)
    //! (atomic: the threads that already run a container Program's code read it while the loader sets it)
    std::atomic<bool> module_program{false};

    //! set for a Program created with Program::constructor(), which can be deleted before library cleanup: the
    //! declarations made in it are mortal bases of the types derived from them (issue #6419); not set for the main
    //! Program of an application or a module's Program, which live until cleanup
    std::atomic<bool> deletable_decls{false};

    //! references to the mortal derived types looked up or made while the Program is parsed, which its parse tree,
    //! local variables and code can hold: released when the Program is deleted at its last dependency release, as
    //! surviving variants and closures read their parse trees until then (issue #6419); guarded by the type lock
    QoreTypeRefSet parse_type_refs;

    //! set for the Program of a module that is library code (see QoreModuleManager::isTrustedModulePath())
    /** What such a Program has is library code's own (its parse defines, its module path directives) or was
        filtered when it was created, so the library modules that it loads inherit it whoever loads it first
    */
    bool library_module = false;

    //! the ID of the Program that the code of this module's Program acts for when it chooses modules
    /** Set for the Program of a module that code with no sandbox that is not trusted chose
        (QoreModuleManager::setModuleOwnerProgram()), before the module's code is parsed or initialized, and never
        changed afterwards; QORE_NO_PROGRAM_ID otherwise: the code acts for its own Program then.  See
        qore_caller_owner_program_id()
    */
    qore_program_id_t module_owner_pgm_id = QORE_NO_PROGRAM_ID;

    //! the name of the module whose Program this is, set once when the module is registered (qore#7302)
    /** Written once before \c module_name_set is set with release semantics and never changed afterwards, so that the
        caller walk (qore_get_immediate_caller()) reads it without a lock once it has read the flag with acquire
        semantics; empty while the module is loaded and initialized
    */
    std::string module_name;
    //! true once \c module_name is set
    std::atomic<bool> module_name_set{false};

    //! bit k is set if the Program is in the allowed set of the host attestation with the index k (qore#8257)
    /** Set once when an attestation is created and never cleared: the indices are never reused, so a bit of an
        attestation that was destroyed is inert
    */
    std::atomic<uint64_t> attestation_mask{0};

    //! Returns the block of an AOT closure at the given location, which the debugger's events of the debug IR of the
    //! closure are given with, as the entry block of an AOT function (#5795)
    /** Made and registered once per location, and owned by the Program, as the closure functions of AOT code are made
        again when their IR is read again; locks plock.  The closures of AOT code have no location (their signature
        has the Program's location with no line), so that they share one block, and one statement ID
    */
    DLLLOCAL StatementBlock* getAOTClosureDebugBlock(const QoreProgramLocation* loc);

    //! Makes and registers a statement for the lookups of the debugger by the location of source-stripped AOT code
    /** The statement is owned by the Program, whose index keeps it when the context of the code is released; plock must
        be held
    */
    DLLLOCAL void addAOTDebugStatement(const QoreProgramLocation* loc);

    //! Returns true if a debugger is currently attached to this program
    DLLLOCAL bool hasDebuggerAttached() const {
        return dpgm.load(std::memory_order_relaxed) != nullptr;
    }

    //! Returns the address of the attached-debugger pointer slot
    /** Used by the JIT lowering (issue #5352) to bake a cheap inline gate for the
        per-statement debug-step hook: the generated native code performs a relaxed
        atomic load through this address and only calls the dbgStep runtime hook when a
        debugger is attached.  The address is stable for the program's lifetime (the JIT
        code is discarded when the program is destroyed); \c dpgm is atomic so the
        lock-free load does not race with attachDebug()/detachDebug().  The hook still
        re-checks the precise thread run-state via ThreadLocalProgramData::runtimeCheck().
    */
    DLLLOCAL const std::atomic<qore_debug_program_private*>* getAttachedDebugProgramAddr() const {
        return &dpgm;
    }

    typedef std::map<const char*, int, ltstr> section_offset_map_t;
    struct IndexedStatement {
        AbstractStatement* statement;
        int line_count;
        int16_t start_column, end_column;

        bool matches(const QoreProgramLocation& loc) const {
            return start_column == loc.start_column && end_column == loc.end_column
                && line_count == loc.end_line - loc.start_line;
        }
    };
    using sline_statement_map_t = std::map<int, IndexedStatement>;

    struct section_sline_statement_map {
        section_offset_map_t sectionMap;
        sline_statement_map_t statementMap;
        // Only additional distinct spans on a line need a separate entry.
        using Span = std::tuple<int, int, int, int>;
        std::map<Span, AbstractStatement*> otherSpans;

        static Span spanKey(int line, const QoreProgramLocation& loc) {
            return {line, loc.start_column, loc.end_line - loc.start_line, loc.end_column};
        }

        AbstractStatement* findSpan(int line, const QoreProgramLocation& loc) const {
            auto first = statementMap.find(line);
            if (first == statementMap.end()) {
                return nullptr;
            }
            if (loc.start_column < 0 || first->second.matches(loc)) {
                return first->second.statement;
            }
            auto match = otherSpans.find(spanKey(line, loc));
            return match == otherSpans.end() ? nullptr : match->second;
        }
        //! the name of the file normalized as an absolute path, made absolute with the working directory when the
        //! file was parsed, so that a debugger can give the file with another path than it was parsed with
        std::string abs_path;
    };

    typedef section_sline_statement_map section_sline_statement_map_t;

    //! map of file names (or labels) to their statement maps
    /** Iterates in insertion order, which getStatementFromIndex() relies on for its suffix match, and finds keys
        through a hash index: AOT registration of a program that allows the debugger looks up and adds every
        statement location of every function here, and a linear scan with strcmp() per lookup made that
        O(statements x files), most of the startup time of a large AOT program on a slow CPU.

        Keys are not copied; they must stay valid while they are in the map, as the strings that the Program owns
        (file names, labels and runtime strings) do.
    */
    class name_section_sline_statement_map_t {
    public:
        typedef vector_map_t<const char*, section_sline_statement_map_t*> vmap_t;
        typedef vmap_t::value_type value_type;
        typedef vmap_t::iterator iterator;
        typedef vmap_t::const_iterator const_iterator;

        DLLLOCAL iterator find(const char* key) {
            auto i = index.find(std::string_view(key));
            return i == index.end() ? vmap.end() : vmap.begin() + i->second;
        }

        DLLLOCAL const_iterator find(const char* key) const {
            auto i = index.find(std::string_view(key));
            return i == index.end() ? vmap.end() : vmap.begin() + i->second;
        }

        //! adds the key with its value, or replaces the value of a key that is already in the map
        DLLLOCAL std::pair<iterator, bool> insert(value_type vt) {
            auto [i, created] = index.try_emplace(std::string_view(vt.first), vmap.size());
            if (!created) {
                iterator vi = vmap.begin() + i->second;
                vi->second = vt.second;
                return std::pair<iterator, bool>(vi, false);
            }
            return std::pair<iterator, bool>(vmap.append(std::move(vt)), true);
        }

        DLLLOCAL iterator begin() {
            return vmap.begin();
        }

        DLLLOCAL const_iterator begin() const {
            return vmap.begin();
        }

        DLLLOCAL iterator end() {
            return vmap.end();
        }

        DLLLOCAL const_iterator end() const {
            return vmap.end();
        }

        DLLLOCAL bool empty() const {
            return vmap.empty();
        }

        DLLLOCAL size_t size() const {
            return vmap.size();
        }

        DLLLOCAL void clear() {
            index.clear();
            vmap.clear();
        }

    private:
        vmap_t vmap;
        //! the position of each key in vmap
        std::unordered_map<std::string_view, size_t> index;
    };

    //! the restrictions that a new Program takes from the code on the call stack, whatever code creates it
    //! (qore#7860; see qore_caller_program_creation_restrictions())
    struct CallerCreationRestrictions {
        //! the restrictions that the Program takes and locks
        QoreParseOptions restrictions;
        //! the positive options that every lent-call borrower allows (empty on resolution failure; qore#9559)
        QoreParseOptions positive = QoreParseOptions::POSITIVE_OPTIONS;
        //! true if the Program locks its restrictions and does not get PO_NO_CHILD_PO_RESTRICTIONS
        bool lock = false;
        //! true if the Program cannot get the options that make it hold the DEBUGGER domain (po_debugger_locked): it
        //! is created in a lent call whose records are all debugger-only records, for a chain with a borrower that
        //! does not hold the domain; without \a lock, its other options stay as they would be (qore#8782)
        bool debugger_lock = false;
        //! true if positive options are narrowed by an active lent call or a resolution failure (qore#9559)
        bool restrict_positive = false;
        //! true if the calling code could not be resolved: the Program has every functional-domain restriction, and
        //! its creation fails where it can (fails closed)
        bool failed = false;
    };

    //! the restrictions resolved by the innermost CallerCreationRestrictionsHelper of the thread that no Program has
    //! used yet, or nullptr
    DLLLOCAL static thread_local constinit const CallerCreationRestrictions* precomputed_cr;

    //! refuses a parse of code in the Program for calling code with restrictions that the Program does not have
    /** Code parsed in a Program while restricted code is on the call stack (by module or host code that parses code
        or templates for it in a Program that exists already, or an Expression of the Program) would have the
        Program's options: the parse is refused with \c PROGRAM-ERROR if the calling code has functional-domain
        restrictions (qore_caller_program_creation_restrictions(), the walk of the creation of a Program, with its
        exemptions) that the Program's own options lack, and if the calling code cannot be resolved (qore#7860).  When
        the parse may go on, the restrictions of the calling code, which the Program has already, are locked in it, so
        that the code parsed for that code never runs with fewer restrictions; the Program's options are not changed
        otherwise.  The source of a library module is parsed under a module initialization barrier, where the calling
        code is not looked at; the Program of any other module has the restrictions of the code that loads it (see the
        module loader).  A commit or a rollback of the pending code (QoreProgram::parseCommit(), parseRollback(), a
        parse of empty code: parseEmpty()) is checked in the same way, as for a parse (qore#9301).

        @return 0 if the parse may go on, -1 if it is refused (an exception is raised in \a xsink)
    */
    DLLLOCAL int checkCallerParseRestrictions(ExceptionSink* xsink);

    DLLLOCAL qore_program_private(QoreProgram* n_pgm, const QoreParseOptions& n_parse_options,
            QoreProgram* p_pgm = nullptr, const QoreParseOptions* p_parse_options = nullptr,
            ExceptionSink* xsink = nullptr)
            : qore_program_private(n_pgm, n_parse_options, p_pgm, p_parse_options, xsink,
                takeCallerCreationRestrictions()) {
    }

    //! resolves the restrictions that the next Program created in its scope takes from the code on the call stack
    /** For the code that creates a Program from the options of its parent or creator that it read once (issue
        #6176): the restrictions are resolved when the options are read, not when the Program is constructed, so that
        a change of the options of the Programs on the call stack meanwhile does not change what the Program gets.
        Only the next Program constructed in its scope uses them; one that its construction creates resolves its own.
    */
    class CallerCreationRestrictionsHelper {
    public:
        DLLLOCAL CallerCreationRestrictionsHelper() : cr(getCallerCreationRestrictions()), old(precomputed_cr) {
            precomputed_cr = &cr;
        }

        DLLLOCAL ~CallerCreationRestrictionsHelper() {
            precomputed_cr = old;
        }

        DLLLOCAL CallerCreationRestrictionsHelper(const CallerCreationRestrictionsHelper&) = delete;
        DLLLOCAL CallerCreationRestrictionsHelper& operator=(const CallerCreationRestrictionsHelper&) = delete;

    private:
        CallerCreationRestrictions cr;
        const CallerCreationRestrictions* old;
    };

    //! creates the Program with the restrictions that it takes from the code on the call stack (\a cr), which the
    //! base is constructed with (see applyCallerCreationRestrictions())
    DLLLOCAL qore_program_private(QoreProgram* n_pgm, const QoreParseOptions& n_parse_options, QoreProgram* p_pgm,
            const QoreParseOptions* p_parse_options, ExceptionSink* xsink, const CallerCreationRestrictions& cr);

    DLLLOCAL ~qore_program_private();

    //! returns the restrictions that a Program created now takes from the code on the call stack (qore#7860)
    /** The Program of a library module is created under a module initialization barrier, where the code that loads it
        is not looked at, and has the restrictions of its loader with the module parse option masks applied; that of
        any other module takes and locks the restrictions of the code on the call stack, which no mask strips
    */
    DLLLOCAL static CallerCreationRestrictions getCallerCreationRestrictions();

    //! returns the restrictions resolved by the innermost CallerCreationRestrictionsHelper, which no other Program
    //! uses then, if any, otherwise those resolved now (see getCallerCreationRestrictions())
    DLLLOCAL static CallerCreationRestrictions takeCallerCreationRestrictions();

    //! returns \a po with the restrictions that the Program takes from the code on the call stack
    DLLLOCAL static QoreParseOptions applyCallerCreationRestrictions(const QoreParseOptions& po,
            const CallerCreationRestrictions& cr) {
        QoreParseOptions rv = po;
        if (cr.lock) {
            rv = (rv | cr.restrictions) & ~QoreParseOptions(PO_NO_CHILD_PO_RESTRICTIONS);
        }
        if (cr.restrict_positive) {
            // keep PO_ALLOW_REPARSE, as restrictForCreator() does (QoreRepl creates its Program with it);
            // every other positive option requires every lent-call borrower to allow it (empty on resolution failure;
            // qore#9559)
            rv &= cr.positive | ~QoreParseOptions::POSITIVE_OPTIONS | QoreParseOptions(PO_ALLOW_REPARSE);
        }
        return rv;
    }

    //! deletes a child Program whose creation failed, as its external data could not be copied (issue #6786)
    /** The Program has none of the parent's data and has never been used: no object holds it and no code runs in it;
        the exceptions of its deletion are added to \a xsink after the one of the failure
    */
    DLLLOCAL static void deleteFailedChild(QoreProgram* pgm, ExceptionSink* xsink);

    DLLLOCAL void registerProgram();

    //! Removes a Program whose construction failed after registerProgram() from the registry (qore#8772)
    DLLLOCAL void unregisterFailedProgram();

    //! Registers a user variant of the Program's code; see UserVariantBase::setProgram()
    DLLLOCAL void registerUserVariant(const UserVariantBase* v);

    //! Unregisters a user variant of the Program's code when it is destroyed or moved to another Program
    DLLLOCAL void unregisterUserVariant(const UserVariantBase* v);

    //! clears the data of the Programs that still exist when the library is cleaned up (qore#6045)
    /** called by qore_cleanup() once no thread but the calling one can run Qore code and the modules have been
        deleted, while the types, the thread data and the JIT engine still exist: a Program that its owner keeps
        beyond that (ex: a module's Program with static storage duration, which a static destructor deletes after
        the library has been cleaned up) has its data (global variables, constants) cleared here, so the Qore code
        that its objects run when they are destroyed (their destructors) runs while the library can run it; the
        owner's later deletion of the Program finds its data cleared (see waitForTerminationAndClear(), which clears
        it only once)

        No reference that the owner holds is released: each Program is held by a reference of its own while it is
        cleared.  The Programs are cleared oldest first, and the registry is scanned again after each one, so a
        Program that another one holds is cleared when that one releases it, and a Program created while the
        Programs are cleared is cleared too.  No thread can be started by the code that runs then (see
        qore_thread_start_closed).  Exceptions raised by the destructors are reported as unhandled exceptions.
    */
    DLLLOCAL static void clearRemainingPrograms();

#ifdef DEBUG
    //! For tests: the number of Program objects that exist (created and not yet destroyed)
    DLLLOCAL static size_t dbgGetLiveProgramCount();
    //! returns true if the Program with the given ID exists (it has not been destroyed)
    DLLLOCAL static bool dbgIsLiveProgram(qore_program_id_t id);
    //! waits until the Program with the given ID has been destroyed; returns false on timeout
    DLLLOCAL static bool dbgWaitProgramDestroyed(qore_program_id_t id, int64 timeout_ms);
    //! signals the destruction of a Program to dbgWaitProgramDestroyed(); called with the registry lock held
    DLLLOCAL static void dbgProgramDestroyed();
    //! returns the mutex of QoreProgramDestroyedGate, for fork tests (qore#10067)
    DLLLOCAL static std::mutex& dbgGetDestroyedGateMutex();
    //! returns aot_without_debugging_lock, for fork tests (qore#10067)
    DLLLOCAL std::mutex& dbgGetAotWithoutDebuggingLock() {
        return aot_without_debugging_lock;
    }
    //! returns dset_lock, for fork tests (qore#10067)
    DLLLOCAL std::mutex& dbgGetDsetLock() {
        return dset_lock;
    }
#endif

    //! Marks the user variants of the Program's code when its deletion starts (UserVariantBase::FAST_CALL_BLOCK_PGM_DELETED)
    /** A variant can outlive its Program (a closure or a call reference stored in another Program, for example); the
        fast paths that evaluate its code without entering the Program (the native leaf of a closure) check the mark,
        so that the call path refuses the call with PROGRAM-ERROR, as for the AST interpreter (qore#5822)
    */
    DLLLOCAL void markUserVariantsDeleted();

    DLLLOCAL void depRef() {
        printd(QPP_DBG_LVL, "qore_program_private::depRef() this: %p pgm: %p %d->%d\n", this, pgm,
            dc.reference_count(), dc.reference_count() + 1);
        dc.ROreference();
    }

    DLLLOCAL void depDeref() {
        printd(QPP_DBG_LVL, "qore_program_private::depDeref() this: %p pgm: %p %d->%d\n", this, pgm,
            dc.reference_count(), dc.reference_count() - 1);
        if (dc.ROdereference())
            delete pgm;
    }

    DLLLOCAL void clearLocalVars(ExceptionSink* xsink) {
        // grab all thread-local data in a vector and finalize it outside the lock
        SafeDerefHelper sdh(xsink);
        {
            AutoLocker al(tlock);
            // twaiting must be 0 here, as it can only be incremented while clearProgramThreadData() is in progress,
            // which can only be executed once
            assert(!twaiting);
            assert(!tclear);
            // while tclear is set, no threads can attach to this program object - pgm_data_map cannot be modified
            tclear = q_gettid();

            for (auto& i : pgm_data_map) {
                if (i.second) {
                    i.second->finalize(sdh);
                }
            }
        }
    }

    //! Deletes the data of every thread in the Program, while it is cleared (tclear is set)
    /** No other thread changes pgm_data_map while tclear is set; the clearing thread can enter the Program again
        while destructors run (issue #4299), which gives it new data.

        The data of an entry leaves it before it is deleted, which runs destructors: the threads that look at the
        entries (attaching a debugger, breaking threads) and a child process created with fork() (see
        fixupAfterFork()) never find data that was deleted.  The entry of another thread stays, without data, while
        its data is deleted, as it still records the Program's references to the thread's Program data; it leaves the
        map right before the references are released, which can free the thread's Program data.  The clearing
        thread's own entry stays, without data; setThreadVarData() gives it new data if the thread enters the Program
        again, which is then deleted as well.  The map is walked again after each entry, so that data added meanwhile
        is deleted too.  A child process created with fork() while another thread clears a Program does not finish
        the clear (see design/fork-handlers.md, "What is not covered").
    */
    DLLLOCAL void clearProgramThreadData(ExceptionSink* xsink) {
        QORE_DBG_RECORD_CHANGE(QPRS_THREAD_DATA_CLEAR_START, this);
        ThreadProgramData* own = get_thread_program_data_if_any();
        // The loop ends when no entry has data: an entry of another thread is removed below, and no other thread
        // adds one while tclear is set; only the clearing thread's own entry can get data again, when the thread
        // enters the Program again from a destructor run while its data is deleted.  Each pass deletes the data that
        // the entries had when it started, and the next one the data that the clearing thread got meanwhile: the
        // code that enters the Program again in too many passes is refused the entry (see QoreReleaseBound,
        // qore#9751).
        QoreReleaseBoundScope bound_scope;
        std::vector<ThreadProgramData*> pass_threads;
        for (bool first = true; ; first = false) {
            pass_threads.clear();
            {
                AutoLocker al(tlock);
                for (pgm_data_map_t::iterator i = pgm_data_map.begin(), e = pgm_data_map.end(); i != e; ++i) {
                    if (i->second) {
                        pass_threads.push_back(i->first);
                    }
                }
            }
            if (pass_threads.empty()) {
                break;
            }
            if (!first) {
                bound_scope.nextPass();
            }
            for (ThreadProgramData* tpd : pass_threads) {
                clearThreadDataEntry(tpd, own, xsink);
            }
        }
    }

    //! Deletes the data of the entry of a thread in clearProgramThreadData(), if it has data
    DLLLOCAL void clearThreadDataEntry(ThreadProgramData* tpd, ThreadProgramData* own, ExceptionSink* xsink) {
        ThreadLocalProgramData* tlpd = nullptr;
        {
            AutoLocker al(tlock);
            pgm_data_map_t::iterator i = pgm_data_map.find(tpd);
            // only the clearing thread changes the map while tclear is set; its own entry can have lost its data
            // already in this pass
            if (i == pgm_data_map.end() || !i->second) {
                return;
            }
            tlpd = i->second;
            // the entry stays, without data, while the data is deleted, so that it still records the thread
            // and the references that go with it (see below)
            std::lock_guard<std::mutex> rl(threadContainerLock());
            i->second = nullptr;
        }
        if (tpd == own) {
            // the cached data of a Program with module lifetime is deleted below
            own->forgetModuleProgramData(pgm);
            // the Program leaves the thread's records first, so that the thread can enter it again as on a
            // first entry while destructors run
            tpd->delProgram(pgm);
            tlpd->del(xsink);
            return;
        }
#ifdef DEBUG
        // read before the data can be freed
        int tid = tpd->gettid();
#endif
        tlpd->del(xsink);
        QORE_DBG_RECORD_CHANGE_TID(QPRS_THREAD_DATA_DELETED, this, tid);
        // the entry leaves the map right before the Program releases its references to the thread's Program data,
        // which can free it: no code runs in between, and a child process created with fork() never finds an
        // entry whose Program data was freed (see fixupAfterFork())
        {
            AutoLocker al(tlock);
            pgm_data_map_t::iterator mi = pgm_data_map.find(tpd);
            assert(mi != pgm_data_map.end() && !mi->second);
            std::lock_guard<std::mutex> rl(threadContainerLock());
            pgm_data_map.erase(mi);
        }
        tpd->delProgram(pgm);
        QORE_DBG_RECORD_CHANGE_TID(QPRS_THREAD_DATA_CLEARED, this, tid);
    }

    //! Returns a ref'd pointer to the sandbox that governs the Program's code, or nullptr if none/already deleted
    /** The sandbox is the Program's own manager combined with the sandbox of the code that created it (see
        \c creator_sandbox_manager); a composition is allocated only when the Program has both and they differ.

        The caller must call deref() on the returned pointer when done.
        Thread-safe: a program with no manager is recognized without any lock; otherwise it acquires sm_lock and
        calls optRef() to avoid use-after-free.

        @throw std::bad_alloc the composition of the two managers could not be allocated
    */
    DLLLOCAL QoreSandboxManager* getSandboxManagerRef();

    //! Returns true once the teardown of the Program has started (its private data is being or has been deleted)
    DLLLOCAL bool isTornDown() {
        AutoLocker al(plock);
        return ptid != 0;
    }

    //! Returns references to the Program's own sandbox manager and to the sandbox of the code that created it
    /** Allocates nothing; the caller must call deref() on each pointer returned that is not nullptr.  The managers
        govern the Program's code together (see \c creator_sandbox_manager).  If \a own_additive is not nullptr, it is
        set to \c own_manager_additive as it was when \a own was read (under the same lock).  If \a pending is not
        nullptr, it is set to a reference to the sandbox of the code that added the pending code to the Program
        (\c pending_creator_sandbox, or \c pending_creator_policy for \a policy) if the calling thread holds the
        parse lock: it governs the code that the thread parses and commits with the managers returned, as it governs
        all of the Program's code once the code is committed (qore#8243); otherwise to nullptr.
        A stack walk (\a context) also sees the rules of a restricting Program retained as a call context.
    */
    DLLLOCAL void getSandboxManagerRefs(QoreSandboxManager*& own, QoreSandboxManager*& creator, bool policy = false,
            bool* own_additive = nullptr, QoreSandboxManager** pending = nullptr, bool context = false);

    //! Returns a ref'd pointer to the sandbox manager set with QoreProgram::setSandboxManager(), or nullptr
    DLLLOCAL QoreSandboxManager* getOwnSandboxManagerRef();

    //! Returns references to both managers of the sandbox of the code that created the Program, read together
    /** \c creator_sandbox_manager and \c creator_policy_manager under one lock, so that a concurrent
        addCreatorSandbox() cannot give a mismatched pair; the caller must call deref() on each pointer returned that
        is not nullptr
    */
    DLLLOCAL void getCreatorSandboxRefs(QoreSandboxManager*& creator, QoreSandboxManager*& policy);

    //! Sets the Program's own sandbox manager for Program::setSandboxManager()
    /** The manager and \c own_manager_additive are changed together under \c sm_lock, after the check that code that
        is not trusted does not replace a manager, so that concurrent setters cannot combine one setter's manager with
        another one's flag.

        @param sm the manager (borrowed), or nullptr
        @param additive true if the manager adds to the sandbox of the Program's callers (see \c own_manager_additive)
        @param no_replace true if a manager other than \a sm that the Program already has must not be replaced
        @param refill_xsink if not nullptr and \a sm is set, the closed standard descriptors are reopened on the null
        device (qore_refill_standard_descriptors(); qore#8347) once the replacement is known to be allowed, with the
        lock held, so that a refused call changes nothing in the process; a failure is raised here

        @return 0 for OK, -1 if the Program has another manager and \a no_replace is true (nothing is changed), -2 if
        a standard descriptor could not be reopened (the exception is in \a refill_xsink; the manager is not set)
    */
    DLLLOCAL int setOwnSandboxManager(QoreSandboxManager* sm, bool additive, bool no_replace,
            ExceptionSink* refill_xsink = nullptr);

    //! Returns true if the Program has a sandbox manager of its own or the sandbox of the code that created it
    /** Reads the pointers without the lock, for the checks made on every entry into the Program
    */
    DLLLOCAL bool hasSandboxManager() const {
        return any_sandbox_manager.load(std::memory_order_acquire);
    }

    //! Adds the sandbox of the code that creates the Program or adds code to it (see \c creator_sandbox_manager)
    /** @param sm the manager, borrowed; combined with the one already set, if any

        @throw std::bad_alloc the composition of the managers could not be allocated
    */
    DLLLOCAL void addCreatorSandbox(QoreSandboxManager* sm, QoreSandboxManager* policy_sm);

    //! Adds the manager that denies every policy access to the sandbox of the Program's code (see
    //! addCreatorSandbox()); for QoreProgram::setSandboxManager() when a standard descriptor cannot be reopened
    //! (qore#8347)
    /** The manager must exist (qore_sandbox_prepare_deny_all())

        @throw std::bad_alloc the composition of the managers could not be allocated
    */
    DLLLOCAL void addDenyAllSandbox();

    //! Resolves the sandbox of the calling code for a parse in the Program and marks the Program sandboxed
    /** Called by every parse entry point that adds code before it switches to the Program: if the calling code is
        sandboxed (qore_caller_is_sandboxed()), the Program is marked sandboxed (see markSandboxedParse()) and the
        caller's managers are returned in \a pcs, for pendCreatorSandbox() once the parse may go ahead.

        @return 0 for OK, -1 if the managers could not be resolved for lack of memory (an exception is raised): the
        parse must not go ahead, as its code would not be governed
    */
    DLLLOCAL int getParseCreatorSandbox(QoreParseCreatorSandbox& pcs, ExceptionSink* xsink);

    //! Records the sandbox of the code that parses the pending code; called with the parse lock held
    /** Called just before the code is parsed, after every check that can refuse the parse: from then on the parse
        either commits the code (internParseCommit(), which attaches the managers) or rolls it back
        (internParseRollback(), which drops them).  The managers are combined with those already pending.

        @return 0 for OK, -1 if the managers could not be combined for lack of memory (an exception is raised)
    */
    DLLLOCAL int pendCreatorSandbox(QoreParseCreatorSandbox& pcs, ExceptionSink* xsink);

    //! Drops the sandbox of the pending code; called with the parse lock held when the pending code is rolled back
    DLLLOCAL void dropPendingCreatorSandbox();

    //! Returns the pending sandbox, its flag and its mark in \a pcs, for pendCreatorSandbox(); see resumeParse()
    /** Called with the parse lock held
    */
    DLLLOCAL void keepPendingCreatorSandbox(QoreParseCreatorSandbox& pcs) const;

    //! Releases every sandbox manager of the Program; when it is cleared, and when it is destroyed without being so
    /** @param keep_context keeps the references to the managers for the stack walks that find the Program as a call
        context after it was cleared (\c context_own, \c context_creator and \c context_policy; qore#9396); a call
        without it releases those that an earlier call kept as well

        The teardown of the Program calls it last, once the Program's code, its values and the data that modules keep
        in it are released, as their release can run destructors, which can ask for the sandboxes of the Program

        Records the trust of the managers that it releases in \c released_sandbox_trust first (qore#9373)
    */
    DLLLOCAL void releaseSandboxManagers(ExceptionSink* xsink, bool keep_context = false);

    //! Returns the trust of the sandboxes that releaseSandboxManagers() released (a ReleasedSandboxTrust value)
    DLLLOCAL ReleasedSandboxTrust getReleasedSandboxTrust() const {
        return static_cast<ReleasedSandboxTrust>(released_sandbox_trust.load(std::memory_order_acquire));
    }

    //! Returns true if releaseSandboxManagers() retained context managers for stack walks (qore#9396)
    DLLLOCAL bool hasContextSandboxManager() const {
        return has_context_sandbox.load(std::memory_order_acquire);
    }

    //! Returns true if the Program lost its own manager or its creator's (see qore_program_lost_sandbox())
    DLLLOCAL bool lostSandbox();

    //! Returns references to both managers of the creator's sandbox for qore_program_get_creator_sandbox()
    /** As getCreatorSandboxRefs(), and in the thread that parses or commits pending code, the sandbox as it will be
        once the code is committed (qore#8243)
    */
    DLLLOCAL void getCreatorSandboxRefsOrPending(QoreSandboxManager*& creator, QoreSandboxManager*& policy);

    //! Attaches the sandbox of the pending code to the Program; called with the parse lock held before the commit
    /** @return 0 for OK, -1 if it could not be attached for lack of memory (an exception is raised in \a xsink): the
        code must not be committed
    */
    DLLLOCAL int commitPendingCreatorSandbox(ExceptionSink* xsink);

    //! Returns true if the Program's code may not change the state of trusted modules (qore#5664)
    /** The state of a trusted module is its public variables and the static members of its classes: one value that
        every importer shares, so a sandboxed Program, and a Program that may not control the process
        (\c PO_NO_PROCESS_CONTROL), may only read it.  A child Program inherits PO_NO_PROCESS_CONTROL from its parent
        (unless the parent has PO_NO_CHILD_PO_RESTRICTIONS, which a restricted Program must never have).  The Program
        of a library module is not restricted by its parse options, which it inherits from the Program that loaded it
        first, but only by being sandboxed, which it never is.

        Decided when the state is written, as the sandbox manager and the parse options can be set after the code that
        writes it was parsed and the module imported; reads never call it.
    */
    DLLLOCAL static bool restrictsModuleVarWrites(const QoreProgram& pgm) {
        const qore_program_private* pp = pgm.priv;
        if (isSandboxedForModuleState(*pp)) {
            return true;
        }
        return !pp->library_module && pp->pwo.parse_options.hasAny(QoreParseOptions(PO_NO_PROCESS_CONTROL));
    }

    //! Returns true if the Program is sandboxed, for restrictsModuleVarWrites()
    /** A Program with a sandbox manager is sandboxed; where the Program also has a permanent \c sandboxed flag, which
        a Program that sandboxed code creates gets as well (qore#5659), the flag counts too (see
        programSandboxedFlag())
    */
    DLLLOCAL static bool isSandboxedForModuleState(const qore_program_private& pp) {
        return pp.hasSandboxManager() || programSandboxedFlag(pp, 0);
    }

    //! Returns the permanent \c sandboxed flag of the Program where the Program has one (qore#5659)
    template <typename T>
    DLLLOCAL static auto programSandboxedFlag(const T& pp, int)
            -> decltype(pp.sandboxed.load(std::memory_order_acquire)) {
        return pp.sandboxed.load(std::memory_order_acquire);
    }

    //! Without the \c sandboxed flag, only a sandbox manager makes a Program sandboxed
    template <typename T>
    DLLLOCAL static bool programSandboxedFlag(const T&, long) {
        return false;
    }

    //! Returns true if the Program is the Program of a trusted module (see restrictsModuleVarWrites())
    /** A module whose Program has a sandbox manager is the module of a tenant, which only that tenant can import
        (see QoreModuleManager::mayUseTenantModule()), so its variables are not shared with other importers
    */
    DLLLOCAL static bool isTrustedModuleProgram(const QoreProgram& pgm) {
        const qore_program_private* pp = pgm.priv;
        return pp->pwo.parse_options.hasAny(QoreParseOptions(PO_IN_MODULE)) && !isSandboxedForModuleState(*pp);
    }

    DLLLOCAL void waitForTerminationAndClear(ExceptionSink* xsink);

    //! Discards the parse state of a Program that is deleted: its pending code is rolled back (qore#6795)
    /** A Program with code pending (Program::parsePending() without a commit or a rollback), or whose parse was rolled
        back without PO_ALLOW_REPARSE, refuses every thread to enter it (parsing_in_progress, see incThreadCount()).
        The code that runs when it is deleted (its exit hooks, the destructors of its saved objects and of the values
        of its variables) enters it, so the parse is rolled back and the state cleared before that code runs.

        Nothing is done if the Program is not in the parse state or if a thread holds its parse lock (a parse goes
        on); with \a idle_only, also if a thread is counted in the Program: the rollback deletes code that such a
        thread could still run, so it is made once the threads of the Program have ended
    */
    //! collects, with a reference, the objects of the Program's own classes that the values of its constants hold,
    //! which are left intact: they are deleted by deleteOwnedConstantObjects() (#6791, qore#8590)
    DLLLOCAL void collectOwnedConstantObjects();

    //! deletes the objects collected by collectOwnedConstantObjects(): their destructors must run while the Program
    //! can run code, and only the thread that deletes it can (#6791)
    DLLLOCAL void deleteOwnedConstantObjects(ExceptionSink* xsink);

    //! deletes the objects that only the values of the constants hold, before the variables are released (qore#8590)
    /** The constants are released after the variables, whose destructors can read them, but an object that only they
        hold is destroyed while the global and static class variables still have their values, as when the constants
        were released first: its destructor can read and assign them.  The constants keep the deleted objects until
        they are released.  An object that the destructor of an object deleted before has stored elsewhere (its
        reference count has risen since it was found) is not deleted: the next call looks at it again.  An object that
        a captured variable of a constant's closure holds is deleted only before any destructor of the call has run,
        as one can move it out of the variable without changing its count (qore#8792).

        @return true if an object was deleted: an object that only a deleted object held besides the constants is
        found by the next call
    */
    DLLLOCAL bool deleteConstantOnlyObjects(ExceptionSink* xsink);

    DLLLOCAL void discardPendingParse(ExceptionSink* xsink, bool idle_only);

    // called when the program's ref count = 0 (but the dc count may not go to 0 yet)
    DLLLOCAL void clear(ExceptionSink* xsink);

    // called when starting a new thread before the new thread is started, to avoid race conditions
    // once the new thread has been started, the TID is registered in startThread()
    DLLLOCAL int preregisterNewThread(ExceptionSink* xsink) {
        // declared before the lock, so that a transition is published after it is released
        ProgramThreadActivityPublisher activity;
        [[maybe_unused]] bool module_closed = false;
        {
            // grab program-level lock
            AutoLocker al(plock);
#ifdef DEBUG
            QoreDbgProgramPlockGuard plock_guard;
#endif
            if (moduleClosedIntern()) {
                module_closed = true;
            } else if (ptid) {
                xsink->raiseException("PROGRAM-ERROR", "the Program accessed has already been deleted and therefore "
                    "no new threads can be started in it");
                return -1;
            } else {
                if (!thread_count++) {
                    activityTransitionIntern(activity, false);
                }
#ifdef DEBUG
                dbgNoteEntry();
#endif
                return 0;
            }
        }
        assert(module_closed);
        qore_raise_module_programs_closed_current(xsink);
        return -1;
    }

    // called when thread startup fails after preregistration
    DLLLOCAL void cancelPreregistration() {
        // declared before the lock, so that a transition is published after it is released
        ProgramThreadActivityPublisher activity;
        // grab program-level lock
        AutoLocker al(plock);

        assert(thread_count > 0);
        --thread_count;
        if (!thread_count) {
            if (cancel_new_threads) {
                cancel_new_threads = false;
                updateFastClosedIntern();
            }
            activityTransitionIntern(activity, true);
        }
#ifdef DEBUG
        dbgNoteExit();
#endif
        if (thread_waiting) {
            pcond.broadcast();
        }
    }

    //! subscribes a queue to the Program's thread lifecycle events; the queue's reference is taken
    DLLLOCAL QoreHashNode* subscribeThreadEvents(Queue* queue, int64 events, ExceptionSink* xsink) {
        // the interest is recorded before the activity state is read: a transition made after the state is read is
        // then published to the subscription (see ProgramThreadHub::subscribe())
        if (events & QORE_PTE_ACTIVITY) {
            thread_hub->addActivityInterest();
        }
        uint64_t gen;
        bool idle;
        try {
            // declared before the lock, so that a transition is published after it is released
            ProgramThreadActivityPublisher activity;
            AutoLocker al(plock);
            if (events & QORE_PTE_ACTIVITY) {
                // the fast entries take the locked path while the interest is recorded (see fastEnter()); the fast
                // entries made before are counted until they are left, so that their activity is published
                adoptFastEntriesIntern(activity);
            }
            gen = activity_gen;
            idle = !thread_count;
        } catch (std::bad_alloc&) {
            // as ProgramThreadHub::subscribe() does when it fails: the interest is removed, and the queue's reference
            // released
            if (events & QORE_PTE_ACTIVITY) {
                thread_hub->removeActivityInterest();
            }
            queue->deref(xsink);
            throw;
        }
        return thread_hub->subscribe(queue, events, gen, idle, xsink);
    }

    //! records a transition between idle and active; called with plock held when thread_count became or stopped
    //! being 0
    /** @param activity the publisher, declared before plock was taken, that publishes the transition if a
        subscription takes ACTIVITY events
        @param idle true if the Program became idle
    */
    DLLLOCAL void activityTransitionIntern(ProgramThreadActivityPublisher& activity, bool idle) {
        assert(thread_hub);
        uint64_t gen = ++activity_gen;
        if (thread_hub->hasActivityInterest()) {
            activity.set(thread_hub, gen, idle);
        }
    }

    //! Counts an entry of the given thread into the Program; called with plock held
    /** @param tid the thread
        @param foreign true if \a tid is the current thread and a foreign thread, which is recorded in foreign_tids

        An exception (from an allocation) leaves the counts as they were.  The containers' structure is changed only
        under the stripe lock (see thread_container_shards); the count of a thread that is in the Program already is
        updated in place.
    */
    DLLLOCAL void countThreadEntryIntern(int tid, bool foreign) {
        ptid_map_t::iterator i = tidmap.find(tid);
        if (i != tidmap.end()) {
            // a foreign thread in the Program is in foreign_tids already, unless it was counted on behalf of another
            // thread first
            if (!foreign || foreign_tids.find(tid) != foreign_tids.end()) {
                ++i->second;
                return;
            }
        }
        std::lock_guard<std::mutex> cl(threadContainerLock());
#ifdef DEBUG
        if (i == tidmap.end()) {
            if (dbg_thread_container_hook_t hook = dbg_thread_container_hook.load(std::memory_order_acquire)) {
                hook(this);
            }
        }
#endif
        // recorded first: an exception from the allocation leaves the counts as they were (a stale tid is ignored, as
        // only the TIDs in tidmap are counted)
        if (foreign) {
            foreign_tids.insert(tid);
        }
        if (i == tidmap.end()) {
            tidmap.append(ptid_map_t::value_type(tid, 1));
        } else {
            ++i->second;
        }
    }

    //! Removes all threads from parse_tids unless a commit is in progress; called with plock held
    /** A parse, a commit or a rollback that the code of another commit makes leaves them: the other commit goes on, and
        the threads that its code started can still enter the Program
    */
    DLLLOCAL void clearParseTidsIntern() {
        if (!parse_tids.empty() && !commit_entry_restricted) {
            std::lock_guard<std::mutex> cl(threadContainerLock());
            parse_tids.clear();
        }
    }

    // called from the new thread once the thread has been started (after preregisterNewThread())
    DLLLOCAL bool registerNewThread(int tid) {
        // grab program-level lock
        AutoLocker al(plock);

        assert(thread_count);
        countThreadEntryIntern(tid, false);
        // a thread that code run by a parse or its commit starts can enter the Program while it is committed
        // (refusedByCommit())
        if (refusesRuntimeEntry() || commit_entry_restricted) {
            std::lock_guard<std::mutex> cl(threadContainerLock());
            parse_tids.insert(tid);
        }
        return cancel_new_threads;
    }

    //! Returns true if a cancellation of the Program's threads (cancelThreads()) is in progress
    /** A thread that the Program counts already when it asks is part of the wave: either the wave's snapshot has it,
        or the wave cannot end before the thread does, as the Program is not idle
    */
    DLLLOCAL bool cancellingNewThreads() {
        AutoLocker al(plock);
        return cancel_new_threads;
    }

    /*
    DLLLOCAL int checkValid(ExceptionSink* xsink) {
        if (ptid && ptid != q_gettid()) {
            xsink->raiseException("PROGRAM-ERROR", "the Program accessed has already been deleted and therefore "
                "cannot be accessed at runtime");
            return -1;
        }
        return 0;
    }
    */

    //! the result of fastEnter()
    enum FastEntryResult : uint8_t {
        //! no record was published: the entry takes the locked path
        FER_LOCKED = 0,
        //! the thread entered the Program
        FER_ENTERED = 1,
        //! the record was published, but new fast entries take the locked path: the entry takes it after
        //! fastWithdrawIntern() has cleared the record with plock held
        FER_WITHDRAW = 2,
    };

    //! Returns true if code parsed in the Program refuses the given thread runtime entry; plock must be held
    /** As ProgramThreadCountContextHelper::set() refuses it: the thread that holds the parse lock enters the Program
        without its thread count and is not refused (see incThreadCount() for the others) (qore#6752)
    */
    DLLLOCAL bool parseRefusesEntryIntern(int tid) const {
        return !parsingLocked(tid) && (refusesRuntimeEntry() || refusedByCommit(tid));
    }

    //! Returns true if code parsed in the Program refuses the given thread runtime entry (qore#6752)
    DLLLOCAL bool parseRefusesEntry(int tid) const {
        AutoLocker al(plock);
        return parseRefusesEntryIntern(tid);
    }

    //! Enters the Program for native code that runs none of the Program's code, without its context if it refuses runtime entry to the thread because code is parsed in it (qore#6752)
    /** The thread leaves it with decThreadCount(QoreProgram&, int, ExceptionSink*).  The decision and the entry are
        made under one lock, so a parse that starts meanwhile cannot refuse the entry.

        @param tid the current thread's TID
        @param with_context set to true if incThreadCount() would let the thread enter the Program, so that it can
        switch to its context, false if it entered the Program without its context (see enterWithoutContext()); also
        false for the thread that holds the parse lock while code is parsed, which incThreadCount() refuses as well
        @param xsink for the exception if the Program has been deleted

        @return 0 if the thread entered the Program, -1 if not (the Program's teardown has marked it)
    */
    DLLLOCAL int enterForNativeCode(int tid, bool& with_context, ExceptionSink* xsink) {
        // a fast entry is made only if the thread can enter the Program with its context (see fastEnter())
        FastEntryResult fast = fastEnter(tid, true);
        if (fast == FER_ENTERED) {
            with_context = true;
            return 0;
        }
        return enterForNativeCodeLocked(tid, with_context, xsink, fast);
    }

    //! the locked path of enterForNativeCode(); out of line, so that the frames of its callers do not grow with it
    DLLLOCAL QORE_INTERN_NOINLINE int enterForNativeCodeLocked(int tid, bool& with_context, ExceptionSink* xsink,
            FastEntryResult fast) {
#ifdef DEBUG
        dbgNoteLockedEntry();
#endif
        // declared before the lock, so that a transition is published after it is released
        ProgramThreadActivityPublisher activity;
        {
            AutoLocker al(plock);
#ifdef DEBUG
            QoreDbgProgramPlockGuard plock_guard;
#endif
            if (fast == FER_WITHDRAW) {
                fastWithdrawIntern(tid, activity);
            }
            if (moduleClosedIntern()) {
                // fall through after releasing plock so exception construction never takes a nested Program plock
            } else if (!canEnterIntern(tid)) {
                if (xsink) {
                    xsink->raiseException("PROGRAM-ERROR", "the Program accessed has already been deleted and "
                        "therefore cannot be accessed at runtime");
                }
                return -1;
            } else {
                // the condition of incThreadCount()
                with_context = !refusesRuntimeEntry() && !refusedByCommit(tid);
                countThreadEntryIntern(tid, tid == q_gettid() && q_thread_is_foreign());
                if (!thread_count++) {
                    activityTransitionIntern(activity, false);
                }
#ifdef DEBUG
                dbgNoteEntry();
#endif
                return 0;
            }
        }
        qore_raise_module_programs_closed_current(xsink);
        return -1;
    }

    //! Enters the Program without its context if code parsed in it refuses the thread runtime entry (qore#6752)
    /** The thread leaves it with decThreadCount(QoreProgram&, int, ExceptionSink*).

        @param tid the current thread's TID

        @return true if the thread entered the Program without its context; false if it did not enter it: the Program
        does not refuse it runtime entry because of a parse (the entry that follows enters it), or its teardown has
        marked it (the entry that follows raises the exception)
    */
    DLLLOCAL bool enterWithoutContextIfParseRefused(int tid) {
        // a Program that no code is parsed or committed in, the usual case, is decided without the lock; a parse that
        // another thread starts after this read can still refuse the normal entry that follows, as it could before
        // (qore#6752 covers the objects created while the Program is parsed, not a parse that races with the entry)
        if (!parsing_in_progress.load() && !commit_entry_restricted.load()) {
            return false;
        }
        // declared before the lock, so that a transition is published after it is released
        ProgramThreadActivityPublisher activity;
        AutoLocker al(plock);
        if (!canEnterIntern(tid) || (moduleClosedIntern() && tidmap.find(tid) == tidmap.end())
                || !parseRefusesEntryIntern(tid)) {
            return false;
        }
        countThreadEntryIntern(tid, tid == q_gettid() && q_thread_is_foreign());
        if (!thread_count++) {
            activityTransitionIntern(activity, false);
        }
#ifdef DEBUG
        dbgNoteEntry();
        dbgNoteLockedEntry();
#endif
        return true;
    }

    //! the reasons why new fast entries into the Program take the locked path: the bits of fast_closed
    //! the teardown has closed the Program for good (set before it marks the Program, see
    //! waitForTerminationAndClear())
    static constexpr unsigned FAST_CLOSED_TORN_DOWN = 1;
    //! a thread checks the fast entries and needs to know when they are left (fast_watchers)
    static constexpr unsigned FAST_CLOSED_WATCHED = 2;
    //! a fast entry is counted in the Program as well (fast_adopted)
    static constexpr unsigned FAST_CLOSED_ADOPTED = 4;
    //! a cancellation of the Program's threads takes the threads that enter it (cancel_new_threads)
    static constexpr unsigned FAST_CLOSED_CANCEL = 8;
    //! a thread that deleted the Program while it ran its code has not left it (deferred_derefs)
    static constexpr unsigned FAST_CLOSED_DEFERRED = 16;

    //! publishes the reasons why new fast entries take the locked path; called with plock held whenever one changes
    /** The store is sequentially consistent: a thread that checks the records of the threads after it (with plock
        held) finds the record of every thread that missed it (see fastEnter())
    */
    DLLLOCAL void updateFastClosedIntern() {
        unsigned v = (fast_torn_down ? FAST_CLOSED_TORN_DOWN : 0)
            | (fast_watchers ? FAST_CLOSED_WATCHED : 0)
            | (!fast_adopted.empty() ? FAST_CLOSED_ADOPTED : 0)
            | (cancel_new_threads ? FAST_CLOSED_CANCEL : 0)
            | (!deferred_derefs.empty() ? FAST_CLOSED_DEFERRED : 0);
        fast_closed.store(v, std::memory_order_seq_cst);
    }

    //! Closes new fast entries while a thread checks the fast entries with plock held, and makes the threads that
    //! leave one notify it; see fast_watchers
    /** Created and destroyed with plock held (a wait on pcond releases it in between)
    */
    class FastEntryWatch {
    public:
        DLLLOCAL FastEntryWatch(qore_program_private& pp) : pp(pp) {
            ++pp.fast_watchers;
            pp.updateFastClosedIntern();
        }

        DLLLOCAL ~FastEntryWatch() {
            assert(pp.fast_watchers);
            --pp.fast_watchers;
            pp.updateFastClosedIntern();
        }

        FastEntryWatch(const FastEntryWatch&) = delete;
        FastEntryWatch& operator=(const FastEntryWatch&) = delete;

    private:
        qore_program_private& pp;
    };


    //! Enters the Program without its lock, with a record in the thread's data (a fast entry)
    /** The entry is left with decThreadCount(QoreProgram&, int, ExceptionSink*), which clears the record (see
        fastLeave()).  The record is published (sequentially consistent), then fast_closed is loaded: either the thread
        sees that new fast entries take the locked path, or a thread that sets fast_closed and then checks the records
        (the teardown, with plock held) finds the record and waits until it is left.  Allocates nothing and cannot
        throw.  See "Fast entries" in design/program-teardown-lifetime.md

        @param tid the current thread's TID
        @param context true for an entry that runs the Program's code (with its context), which a parse or a commit in
        progress refuses: the locked path decides then

        @return FER_ENTERED if the thread entered the Program; FER_LOCKED or FER_WITHDRAW if the entry takes the locked
        path (a foreign thread, a Program with module lifetime, a full array of records, a closed Program, a
        subscription to the ACTIVITY events of the Program, a parse or commit in progress)
    */
    DLLLOCAL FastEntryResult fastEnter(int tid, bool context);

    //! Clears the record that fastEnter() published and returned FER_WITHDRAW for; plock must be held
    /** The record is cleared under plock, so that the locked entry that follows is one step with it for a thread that
        waits for the record (the teardown before it marks the Program); an entry that a thread adopted meanwhile
        (adoptFastEntriesIntern()) is left.
    */
    DLLLOCAL void fastWithdrawIntern(int tid, ProgramThreadActivityPublisher& activity);

    //! Leaves a fast entry of the current thread into the Program, if it has one
    /** @return true if the thread had a fast entry into the Program, which it left; false if not (the entry is a
        counted one)
    */
    DLLLOCAL bool fastLeave(int tid, ExceptionSink* xsink);

    //! The part of leaving a fast entry while fast_closed is set: an adopted entry is left as a counted one, and the
    //! threads that wait for the threads in the Program are woken
    DLLLOCAL QORE_INTERN_NOINLINE void fastExitSlow(int tid, ExceptionSink* xsink);

    //! Returns true if the current thread, whose TID is given, has a fast entry into the Program
    DLLLOCAL bool hasOwnFastEntry(int tid) const;

    //! Returns true if the thread with the given TID has a fast entry into the Program; plock must be held
    DLLLOCAL bool fastEntryOfIntern(int tid) const;

    //! Returns true if a thread other than the one with the given TID (-1: any thread) has a fast entry into the
    //! Program; plock must be held
    DLLLOCAL bool otherFastEntryIntern(int tid) const;

    //! Appends the TIDs of the threads that have a fast entry into the Program and are not in tidmap (also those in
    //! it if \a not_counted is false); plock must be held
    DLLLOCAL void fastEntryTidsIntern(std::vector<int>& tids, bool not_counted = true) const;

    //! Returns the number of entries that the fast entries into the Program stand for and that thread_count does not
    //! count (an adopted record counts once there); plock must be held
    DLLLOCAL unsigned fastEntryCountIntern() const;

    //! Counts the fast entries into the Program in tidmap and thread_count until they are left; plock must be held
    /** Closes new fast entries while the records are checked: a thread that misses that takes the locked path, and the
        records of the others are found.  An exception (std::bad_alloc) leaves the entries adopted until then adopted
    */
    DLLLOCAL void adoptFastEntriesIntern(ProgramThreadActivityPublisher& activity);

    //! Counts the fast entry of the given thread in tidmap and thread_count until it is left; plock must be held
    DLLLOCAL void adoptFastEntryIntern(int tid, ProgramThreadActivityPublisher& activity);

#ifdef DEBUG
    //! counts an entry of the current thread that takes the locked path, also one that is refused
    //! (dbg_program_locked_entries())
    DLLLOCAL static void dbgNoteLockedEntry();
#endif

    //! Enters the Program without switching to it or running its code: its teardown waits until the thread leaves it
    /** The thread leaves it with decThreadCount(QoreProgram&, int, ExceptionSink*).  Used where the Program's data
        must stay valid while the thread uses it, but none of its code runs as the Program's: the release of a
        thread's thread_local values of the Program's variables when the thread ends or clears its values (see
        ThreadLocalVarRegistry in lib/thread.cpp), and the use of a lvalue of the Program through a reference (see
        QoreReferenceProgramHelper).  Code that runs meanwhile, such as destructors, enters the Programs of its classes
        itself, which it can while the thread is in the Program, also once the teardown has marked it (see
        canEnterIntern()).  Unlike incThreadCount(), a parse in progress does not refuse the entry: no code of the
        Program runs.

        @return true if the thread entered the Program, false if its teardown has marked it (the thread is not in it)
        or has ended
    */
    DLLLOCAL bool enterWithoutContext() {
        return enterWithoutContext(q_gettid());
    }

    //! see enterWithoutContext(); \a tid is the current thread's TID
    /** @param tid the current thread's TID
        @param allow_existing_tidmap if true (default, for metadata/lvalue/destructor re-entry), a thread already
        counted in tidmap can re-enter after module Programs are closed because waitForTermination() is already
        waiting for it; if false (for fresh call pins such as QoreNativeCallProgramPin::pinOther()), fresh calls are
        refused once module Programs are closed even if the thread holds a metadata entry in tidmap
        @param allow_closed_promotion if true (only for takeModuleThreadCount() promoting an already-held uncounted
        entry), bypasses the module-closed check so an in-flight foreign uncounted holder can promote its entry

        Out of line, as it was before the fast entry: inlined into its callers (QoreReferenceProgramHelper), its two
        calls kept more values live across them, which made the callers save more registers also on the path that
        enters no Program (a reference to a lvalue of the current Program: 6 more instructions per use)
    */
    DLLLOCAL QORE_INTERN_NOINLINE bool enterWithoutContext(int tid, bool allow_existing_tidmap = true,
            bool allow_closed_promotion = false) {
        // allow_closed_promotion promotes an uncounted entry into a module's Program, which takes the lock
        FastEntryResult fast = FER_LOCKED;
        if (!allow_closed_promotion) {
            fast = fastEnter(tid, false);
            if (fast == FER_ENTERED) {
                return true;
            }
        }
        return enterWithoutContextLocked(tid, allow_existing_tidmap, allow_closed_promotion, fast);
    }

    //! the locked path of enterWithoutContext(); out of line, so that the frames of its callers do not grow with it
    DLLLOCAL QORE_INTERN_NOINLINE bool enterWithoutContextLocked(int tid, bool allow_existing_tidmap,
            bool allow_closed_promotion, FastEntryResult fast) {
#ifdef DEBUG
        dbgNoteLockedEntry();
#endif
        // declared before the lock, so that a transition is published after it is released
        ProgramThreadActivityPublisher activity;
        AutoLocker al(plock);
        if (fast == FER_WITHDRAW) {
            fastWithdrawIntern(tid, activity);
        }
        if (!canEnterIntern(tid)
                || (!allow_closed_promotion && moduleClosedIntern()
                    && (!allow_existing_tidmap || tidmap.find(tid) == tidmap.end()))) {
            return false;
        }
        countThreadEntryIntern(tid, tid == q_gettid() && q_thread_is_foreign());
        // decThreadCount() publishes the transition to idle, so the transition to active is published here as well
        if (!thread_count++) {
            activityTransitionIntern(activity, false);
        }
#ifdef DEBUG
        dbgNoteEntry();
#endif
        return true;
    }

    //! Returns true if the given thread can enter the Program; called with plock held
    /** Once the teardown has marked the Program (ptid, see waitForTerminationAndClear()), no other thread can enter it,
        but a thread that is in it can enter it again while the teardown waits for it to leave: its nested calls into
        the Program, as those of the destructors run while it is in the Program (see enterWithoutContext()), must not
        fail while the Program's data is valid.  After the teardown (ptid is -1), no thread can enter it.
    */
    DLLLOCAL bool foreignEntryRefusedIntern(int tid) const {
        return foreign_teardown_tid && tid != foreign_teardown_tid && ptid != tid && tid == q_gettid()
            && q_thread_is_foreign() && tidmap.find(tid) == tidmap.end();
    }

    //! Returns true if this is a module-lifetime Program closed for new entries by another thread (qore#8252)
    /** Called with plock held.
    */
    DLLLOCAL bool moduleClosedIntern() const {
        return __builtin_expect(module_lifetime.load(std::memory_order_acquire)
            && qore_module_programs_closed_current(), 0);
    }

    //! see canEnterIntern()
    DLLLOCAL bool canEnterIntern(int tid) const {
        // once the teardown has found no foreign thread in the Program at the end of the process (foreign_teardown), none
        // can enter it: it is not waited for, and the data that it would use is destroyed meanwhile
        // (the thread that performs the teardown, which can be a foreign thread itself, and the threads already in the
        // Program are not refused)
        if (foreignEntryRefusedIntern(tid)) {
            return false;
        }
        // a thread in the Program can be in it with a fast entry (see fastEnter())
        return !ptid || ptid == tid || (ptid > 0 && (tidmap.find(tid) != tidmap.end() || hasOwnFastEntry(tid)));
    }

    //! Returns true once the destruction of the Program's data has started (see waitForTerminationAndClear())
    /** Its threads have ended then, and only the code that runs in the thread that destroys its data can run in it
    */
    DLLLOCAL bool dataDestructionStarted() const {
        AutoLocker al(plock);
        return ptid != 0;
    }

    //! Returns true if another thread has deleted the Program or is deleting it, so that no new thread can enter it
    /** A deleted Program stays allocated and registered while any thread holds a reference to it: a thread that
        calls one of its functions from another Program holds one until the call has left it (see
        QoreSourceProgramHolder), also when the call fails because the Program is deleted.  Whether the Program can
        still be referenced therefore depends on the timing of other threads; this does not.  Code scheduled to run
        in a new thread cannot run in a Program for which this returns true.
    */
    DLLLOCAL bool deletedByOtherThread() const {
        int tid = q_gettid();
        AutoLocker al(plock);
        return ptid && ptid != tid;
    }

    //! Takes the parse lock without waiting for another thread that holds it
    /** @return 0 if the lock was taken (also if this thread holds it already), 1 if another thread holds it, -1 if
        the Program is deleted or being deleted by another thread (\c PROGRAM-ERROR is raised then)
    */
    DLLLOCAL int tryLockParsing(ExceptionSink* xsink) {
        assert(xsink);
        int tid = q_gettid();
        AutoLocker al(plock);
        assert(parse_tid == tid || !qore_root_ns_private::threadHoldsRuntimeNamespaceReadLock());
        if (ptid && ptid != tid) {
            xsink->raiseException("PROGRAM-ERROR", "the Program accessed has already been deleted and therefore "
                "cannot be accessed");
            return -1;
        }
        if (parse_tid != -1 && parse_tid != tid) {
            return 1;
        }
        ++parse_count;
        setParseTidIntern(tid);
        return 0;
    }

    //! Holds a Program while ProgramControl::createEvalProgram() copies its code
    /** Takes the Program's thread count (incThreadCountForCopy()), so that its data are not cleared during the copy,
        and its parse lock, so that no code is parsed in it meanwhile, nor is pending; raises \c PROGRAM-ERROR if the
        Program is deleted or being parsed.

        The parse lock is never waited for: if another thread holds it (it parses code in the Program, commits it or
        loads a module into it), the copy is refused as for a Program that is being parsed.  Waiting would block the
        caller for all of another thread's parse, could not be cancelled, and could deadlock: two Programs whose
        commits each create an evaluation Program of the other would wait for each other forever.

        Released by release() or the destructor: the thread count first, then the parse lock, so that a parse that
        waits for the lock does not find this thread still counted in the Program (see checkParse())
    */
    class EvalCopyHolder {
    public:
        DLLLOCAL EvalCopyHolder(QoreProgram& p, ExceptionSink* xsink) : p(p), xsink(xsink) {
            qore_program_private* pp = qore_program_private::get(p);
            if (pp->incThreadCountForCopy(xsink)) {
                return;
            }
            counted = true;
            int rc = pp->tryLockParsing(xsink);
            if (rc < 0) {
                return;
            }
            if (!rc) {
                locked = true;
                // stable while the parse lock is held: it is only written with it
                if (!pp->parsing_in_progress) {
                    return;
                }
            }
            xsink->raiseException("PROGRAM-ERROR", "the Program is currently undergoing parsing; its code cannot "
                "be inherited");
        }

        DLLLOCAL ~EvalCopyHolder() {
            release();
        }

        DLLLOCAL void release() {
            if (counted) {
                counted = false;
                qore_program_private::decThreadCount(p, q_gettid(), xsink);
            }
            if (locked) {
                locked = false;
                qore_program_private::unlockParsing(p, xsink);
            }
        }

    private:
        QoreProgram& p;
        ExceptionSink* xsink;
        bool counted = false;
        bool locked = false;
    };

    //! Enters the Program's thread count for a copy of its code (ProgramControl::createEvalProgram())
    /** Refuses a Program that is deleted or being deleted, also by the current thread, with \c PROGRAM-ERROR; while
        the count is held, the Program's data are not cleared (see waitForTerminationAndClear()).  Released with
        decThreadCount().  Whether the Program is being parsed is checked by the caller with the parse lock held.

        @return 0 if the count was taken, -1 if an exception was raised
    */
    DLLLOCAL int incThreadCountForCopy(ExceptionSink* xsink) {
#ifdef DEBUG
        dbgNoteLockedEntry();
#endif
        assert(xsink);
        int tid = q_gettid();
        // declared before the lock, so that a transition is published after it is released
        ProgramThreadActivityPublisher activity;
        {
            AutoLocker al(plock);
#ifdef DEBUG
            QoreDbgProgramPlockGuard plock_guard;
#endif
            if (moduleClosedIntern()) {
                // fall through after releasing plock so exception construction never takes a nested Program plock
            } else if (ptid || foreignEntryRefusedIntern(tid)) {
                xsink->raiseException("PROGRAM-ERROR", "the Program has already been deleted; its code cannot be "
                    "inherited");
                return -1;
            } else {
                countThreadEntryIntern(tid, tid == q_gettid() && q_thread_is_foreign());
                // decThreadCount() publishes the transition to idle, so the transition to active is published here as well
                if (!thread_count++) {
                    activityTransitionIntern(activity, false);
                }
#ifdef DEBUG
                dbgNoteEntry();
#endif
                return 0;
            }
        }
        qore_raise_module_programs_closed_current(xsink);
        return -1;
    }

    //! Returns true if a parse keeps threads out of the Program: one of code, not of an expression (qore#6518)
    /** Called with plock held.  parsing_in_progress is read first: the expression parse sets expression_parse_only
        before it sets parsing_in_progress, and clears it with plock held after parsing_in_progress is cleared, so a
        thread that sees parsing_in_progress set by an expression parse also sees expression_parse_only set
    */
    DLLLOCAL bool refusesRuntimeEntry() const {
        return parsing_in_progress && !expression_parse_only;
    }

    //! Raises PROGRAM-ERROR if the current thread cannot initialize a deferred closure of the Program now (#6243)
    /** A closure of a constant expression whose initialization is deferred is initialized by the commit of the parse
        (initDeferredCode()) or, if code run by the parse or its commit runs it earlier, on demand by the thread that
        runs it: the committing thread or a thread that such code started (parse_tids), as for the entry into the
        Program (refusedByCommit()); another thread cannot initialize it while the Program is parsed or committed, as
        it would do so outside of the parse, in its own context.

        Unlike the entry into the Program (refusesRuntimeEntry()), this is refused during the parse of an expression
        too: the initialization of a closure is parse work, which must not run beside the parse of the expression.  A
        commit initializes all deferred closures, so a closure can only still be deferred if the source of an
        expression declared it (qore#6524), and a thread that runs it is refused only while another expression is
        parsed (qore#6518)
    */
    DLLLOCAL int checkDeferredClosureInit(ExceptionSink* xsink) {
        int tid = q_gettid();
        AutoLocker al(plock);
        // the threads that can enter the Program during a parse of code or a commit (incThreadCount()); during the
        // parse of an expression, only the parsing thread
        if ((parsing_in_progress && parse_tid != tid) || refusedByCommit(tid)) {
            if (xsink) {
                xsink->raiseException("PROGRAM-ERROR", "the Program accessed is currently undergoing parsing and "
                    "cannot be accessed at runtime");
            }
            return -1;
        }
        return 0;
    }

    //! Returns true if a commit refuses the thread to enter the Program; plock must be held (issue #6243)
    /** While a parse is committed, the committing thread (which holds the parse lock) can enter the Program, as the
        code that the commit runs does, and so can the threads that code run by the parse or the commit started
        (parse_tids), whose calls through other Programs come back to it; a thread counted in the Program without
        running its code (enterWithoutContext()) cannot
    */
    DLLLOCAL bool refusedByCommit(int tid) const {
        return commit_entry_restricted && parse_tid != tid && parse_tids.find(tid) == parse_tids.end();
    }

    // returns 0 for OK, -1 for error; the exceptions are not raised without \a xsink
    DLLLOCAL int incThreadCount(ExceptionSink* xsink) {
        return incThreadCount(q_gettid(), xsink);
    }

    //! see incThreadCount(ExceptionSink*); \a tid is the current thread's TID
    /** @param allow_existing_tidmap if true (only for RuntimeReferenceHelperBase resolving a reference under an
        existing tidmap hold, qore#8252), permits re-entry after module Programs are closed when this thread is
        already counted in tidmap (waitForTermination() is already waiting for it); fresh calls leave this false
    */
    DLLLOCAL int incThreadCount(int tid, ExceptionSink* xsink, bool allow_existing_tidmap = false) {
        // while code is parsed or committed in the Program, which can refuse the entry, the locked path decides (see
        // fastEnter())
        FastEntryResult fast = fastEnter(tid, true);
        if (fast == FER_ENTERED) {
            return 0;
        }
        return incThreadCountLocked(tid, xsink, allow_existing_tidmap, fast);
    }

    //! the locked path of incThreadCount(int, ExceptionSink*, bool); out of line, so that the frames of its callers do
    //! not grow with it
    DLLLOCAL QORE_INTERN_NOINLINE int incThreadCountLocked(int tid, ExceptionSink* xsink, bool allow_existing_tidmap,
            FastEntryResult fast) {
#ifdef DEBUG
        dbgNoteLockedEntry();
#endif
        // declared before the lock, so that a transition is published after it is released
        ProgramThreadActivityPublisher activity;
        {
            // grab program-level lock
            AutoLocker al(plock);
#ifdef DEBUG
            QoreDbgProgramPlockGuard plock_guard;
#endif
            if (fast == FER_WITHDRAW) {
                fastWithdrawIntern(tid, activity);
            }
            if (moduleClosedIntern() && (!allow_existing_tidmap || tidmap.find(tid) == tidmap.end())) {
                // fall through after releasing plock so exception construction never takes a nested Program plock
            } else if (!canEnterIntern(tid)) {
                if (xsink) {
                    xsink->raiseException("PROGRAM-ERROR", "the Program accessed has already been deleted and "
                        "therefore cannot be accessed at runtime");
                }
                return -1;
            } else if (refusesRuntimeEntry() || refusedByCommit(tid)) {
                // a thread is refused while code is parsed in the Program: it is not counted and runs none of its code
                // (its entry handlers either; see ProgramThreadCountContextHelper::set()); without an exception sink as
                // well.  A commit is part of the parse: while it runs, only the committing thread, which holds the
                // parse lock, and the threads that code run by the parse or the commit started can enter it
                // (refusedByCommit(), issue #6243)
                if (xsink) {
                    xsink->raiseException("PROGRAM-ERROR", "the Program accessed is currently undergoing parsing and "
                        "cannot be accessed at runtime");
                }
                return -1;
            } else {
                countThreadEntryIntern(tid, tid == q_gettid() && q_thread_is_foreign());
                if (!thread_count++) {
                    activityTransitionIntern(activity, false);
                }
#ifdef DEBUG
                dbgNoteEntry();
#endif
                return 0;
            }
        }
        qore_raise_module_programs_closed_current(xsink);
        return -1;
    }

    // throws a QoreStandardException if there is an error
    DLLLOCAL void incThreadCount() {
        int tid = q_gettid();
        // see incThreadCount(int, ExceptionSink*, bool)
        FastEntryResult fast = fastEnter(tid, true);
        if (fast == FER_ENTERED) {
            return;
        }
        incThreadCountLocked(tid, fast);
    }

    //! the locked path of incThreadCount(); out of line, so that the frames of its callers do not grow with it
    DLLLOCAL QORE_INTERN_NOINLINE void incThreadCountLocked(int tid, FastEntryResult fast) {
#ifdef DEBUG
        dbgNoteLockedEntry();
#endif

        // declared before the lock, so that a transition is published after it is released
        ProgramThreadActivityPublisher activity;
        {
            // grab program-level lock
            AutoLocker al(plock);
#ifdef DEBUG
            QoreDbgProgramPlockGuard plock_guard;
#endif
            if (fast == FER_WITHDRAW) {
                fastWithdrawIntern(tid, activity);
            }
            if (moduleClosedIntern()) {
                // fall through after releasing plock so exception construction never takes a nested Program plock
            } else if (!canEnterIntern(tid)) {
                throw QoreStandardException("PROGRAM-ERROR", "the Program accessed has already been deleted and "
                    "therefore cannot be accessed at runtime");
            } else if (refusesRuntimeEntry() || refusedByCommit(tid)) {
                // a commit is part of the parse: see incThreadCount(int, ExceptionSink*) (issue #6243)
                throw QoreStandardException("PROGRAM-ERROR", "the Program accessed is currently undergoing parsing and "
                    "cannot be accessed at runtime");
            } else {
                countThreadEntryIntern(tid, tid == q_gettid() && q_thread_is_foreign());
                if (!thread_count++) {
                    activityTransitionIntern(activity, false);
                }
#ifdef DEBUG
                dbgNoteEntry();
#endif
                return;
            }
        }
        qore_raise_module_programs_closed_current(nullptr);
        throw QoreStandardException("PROGRAM-ERROR", "%s", qore_module_programs_closed_desc());
    }

    //! Decrements the thread count of the given thread
    /** @param tid the thread that leaves the Program's code
        @param clear set to true if the thread must clear the Program, as the last thread that deleted it while running
        its code

        @return the number of references that the thread released when it deleted the Program while running its code
        and that it must release now that it has left the code; 0 if it did not delete the Program
    */
    DLLLOCAL unsigned decThreadCount(int tid, bool& clear) {
        // declared before the lock, so that a transition is published after it is released; it holds a reference to
        // the hub, as another thread can destroy the Program once the lock has been released
        ProgramThreadActivityPublisher activity;
        // grab program-level lock
        AutoLocker al(plock);
        return decThreadCountIntern(tid, clear, activity);
    }

    //! Called by a thread that has cleared the record of a fast entry while fast_closed was set (see fastExitSlow())
    /** If the entry was adopted (fast_adopted), it is left as a counted one, with the same results as decThreadCount();
        otherwise the threads waiting for the threads in the Program are woken.
    */
    DLLLOCAL unsigned decFastThreadCount(int tid, bool& clear) {
        ProgramThreadActivityPublisher activity;
        AutoLocker al(plock);
        std::set<int>::iterator i = fast_adopted.find(tid);
        if (i == fast_adopted.end()) {
            if (thread_waiting) {
                pcond.broadcast();
            }
            return 0;
        }
        {
            std::lock_guard<std::mutex> cl(threadContainerLock());
            fast_adopted.erase(i);
        }
        updateFastClosedIntern();
        return decThreadCountIntern(tid, clear, activity);
    }

    //! see decThreadCount(int, bool&); called with plock held
    DLLLOCAL unsigned decThreadCountIntern(int tid, bool& clear, ProgramThreadActivityPublisher& activity) {
        unsigned derefs = 0;
        ptid_map_t::iterator i = tidmap.find(tid);
        assert(i != tidmap.end());
        if (!--i->second) {
            {
                std::lock_guard<std::mutex> cl(threadContainerLock());
                tidmap.erase(i);
                // the sets are empty in the usual case (no foreign thread is in the Program, and no code is parsed in
                // it): erase() of a key from an empty std::set clears the tree through a call, about 47 instructions
                // each, which every last exit of a thread from the Program paid, as each use of a reference or a call
                // from another Program does (qore#5702)
                if (!foreign_tids.empty()) {
                    foreign_tids.erase(tid);
                }
                // the thread ends or leaves the Program: its TID can be given to another thread
                if (!parse_tids.empty()) {
                    parse_tids.erase(tid);
                }
            }
            // a thread that still holds the parse lock releases its deferred references when it releases the lock
            if (parse_tid != tid) {
                derefs = takeDeferredDerefs(tid, clear);
                // the thread is no longer in the Program: an exit leaves its fast entry first (see
                // decThreadCount(QoreProgram&, int, ExceptionSink*)), and it deferred the deletion with a counted
                // entry (deferDerefIfRunning())
                assert(!derefs || !hasOwnFastEntry(tid));
            }
        }

        assert(thread_count > 0);
        if (!--thread_count) {
            if (cancel_new_threads) {
                cancel_new_threads = false;
                updateFastClosedIntern();
            }
            activityTransitionIntern(activity, true);
        }
#ifdef DEBUG
        dbgNoteExit();
#endif
        // Wake individual-thread waiters as well as whole-Program waiters.
        if (thread_waiting) {
            pcond.broadcast();
        }
        return derefs;
    }

    //! Keeps the Program if the current thread runs its code; called when the Program is deleted
    /** The deleting thread cannot wait for itself to leave the Program's code, as it waits for other threads; instead
        the reference that it releases is kept until it has left the code, and the Program is then cleared and
        dereferenced by decThreadCount(QoreProgram&, int, ExceptionSink*)

        @return true if the current thread runs the Program's code and the deletion is deferred
    */
    DLLLOCAL bool deferDerefIfRunning() {
        int tid = q_gettid();
        // declared before the lock, so that a transition is published after it is released
        ProgramThreadActivityPublisher activity;
        AutoLocker al(plock);
        // a thread that runs the Program's code with a fast entry into it counts the entry in the Program first, so
        // that it leaves it as a counted entry, which completes the deletion (see decFastThreadCount()); no fast entry
        // is made into the Program from now on until the thread has left it (FAST_CLOSED_DEFERRED)
        if (fast_adopted.find(tid) == fast_adopted.end() && hasOwnFastEntry(tid)) {
            try {
                adoptFastEntryIntern(tid, activity);
            } catch (std::bad_alloc&) {
                // the entry cannot be counted (out of memory): the reference is kept, and the Program is left
                // allocated with its data, which the thread still uses; it is never cleared (a leak, not a teardown
                // under the thread); the caller then returns without deleting the Program, so a delete of the
                // Program is a silent no-op in this case (QoreProgram::waitForTerminationAndDeref()): the Program
                // leaks, with no exception raised
                return true;
            }
        }
        // a thread that holds the parse lock (the parse commit runs code) cannot wait for itself to release it either
        if (tidmap.find(tid) == tidmap.end() && parse_tid != tid) {
            return false;
        }
        ptid_map_t::iterator i = deferred_derefs.find(tid);
        if (i != deferred_derefs.end()) {
            ++i->second;
        } else {
            std::lock_guard<std::mutex> cl(threadContainerLock());
            deferred_derefs.append(ptid_map_t::value_type(tid, 1));
            updateFastClosedIntern();
        }
        return true;
    }

    //! Takes the references that the given thread deferred when it deleted the Program; called with plock held
    /** @param tid the thread, which neither runs the Program's code nor holds its parse lock anymore
        @param clear set to true if no other thread has deferred references, so the thread must clear the Program

        @return the number of references that the thread must release
    */
    DLLLOCAL unsigned takeDeferredDerefs(int tid, bool& clear) {
        ptid_map_t::iterator di = deferred_derefs.find(tid);
        if (di == deferred_derefs.end()) {
            return 0;
        }
        unsigned derefs = di->second;
        {
            std::lock_guard<std::mutex> cl(threadContainerLock());
            deferred_derefs.erase(di);
        }
        updateFastClosedIntern();
        clear = deferred_derefs.empty();
        return derefs;
    }

    //! Appends the TIDs of the threads in this Program to \a tids (qore#6750); takes plock
    /** The threads counted in the Program (tidmap) and those in it with a fast entry, whose records are checked with
        plock held as getThreadList() checks them (qore#5702): a thread that calls into the Program is in it with a
        fast entry.  A snapshot: a thread that enters the Program afterwards is not in it (the caller hides it), and
        each one is confirmed by the caller with a walk of its stack.  Only the readers of the Program's threads pay
        the check of the records, not the entries into the Program
    */
    DLLLOCAL void getThreadTids(std::vector<int>& tids) {
        AutoLocker al(plock);
        tids.reserve(tids.size() + tidmap.size());
        for (auto& i : tidmap) {
            tids.push_back(i.first);
        }
        fastEntryTidsIntern(tids);
    }

    // gets a list of all thread IDs using this Program
    DLLLOCAL void getThreadList(QoreListNode& l) {
        // the threads in the Program with a fast entry (see fastEnter()) are listed first: the order of their entries
        // relative to the counted ones is not recorded, and a thread that calls into the Program, which then reads its
        // list, is usually in it before the threads that its code starts, as when it was counted first
        std::vector<int> tids;
        {
            // grab program-level lock
            AutoLocker al(plock);
            fastEntryTidsIntern(tids);
            for (auto& i : tidmap) {
                tids.push_back(i.first);
            }
        }
        for (int tid : tids) {
            l.push(tid, nullptr);
        }
    }

    // returns the number of threads currently active in this Program
    DLLLOCAL unsigned getThreadCount() const {
        // grab program-level lock
        AutoLocker al(plock);
        // and the entries that the fast entries stand for (see fastEnter())
        return thread_count + fastEntryCountIntern();
    }

    //! Returns the number of threads other than the calling thread that are foreign threads running in this Program
    /** A foreign thread is a thread of another runtime (a daemon thread of the Python module, for example) registered
        with q_register_foreign_thread(); called with plock held
    */
    DLLLOCAL unsigned getOtherForeignThreadCountIntern() const {
        int tid = q_gettid();
        unsigned count = 0;
        for (int ftid : foreign_tids) {
            if (ftid != tid) {
                ptid_map_t::const_iterator i = tidmap.find(ftid);
                if (i != tidmap.end()) {
                    count += i->second;
                }
            }
        }
        return count;
    }

    //! Returns true if the Program of a module is left because a foreign thread runs in module code
    /** A foreign thread that runs in module code is not counted in the Program of its module (the entries into the
        Programs of the modules are counted by the thread, see qore_module_uncounted_entry()), so every Program of a
        module is left; see leaveForeignThreads()
    */
    DLLLOCAL bool leaveForeignThreadsInModuleCode() const {
        return qore_foreign_threads_in_module_code.load(std::memory_order_acquire)
            && pwo.parse_options.hasAny(QoreParseOptions(PO_IN_MODULE));
    }

    //! keeps the Program allocated, and reachable by the library, for the rest of the process (see leaveForeignThreads())
    /** The Program is not freed, so that a foreign thread that runs in it never finds it destroyed; it is held by a list
        that lives as long as the process, so a leak checker finds it still reachable, not lost.  Called with plock held
    */
    DLLLOCAL void leaveAllocated();

    //! Returns true if a Program has been left allocated (see leaveAllocated())
    DLLLOCAL static bool hasLeftPrograms();

    //! Returns true if the Program is left as it is because a foreign thread still runs in it
    /** Once qore_cleanup() has waited for the threads of the library (qore_shutdown is set), a foreign thread can be
        blocked in Qore code for as long as the process lives (a daemon thread of the Python module in Queue::get(),
        for example): the deletion of the Program (see waitForTerminationAndClear()) does not wait for it, as that would
        hang the end of the process (every python3 process with a blocked daemon thread, qore#6045), and the data that
        the thread uses is not destroyed under it, so the Program is left as it is until the process ends.  The other
        threads are waited for as before
    */
    DLLLOCAL bool leaveForeignThreads() {
        if (!qore_shutdown.load(std::memory_order_acquire)) {
            AutoLocker al(plock);
            return foreign_wait_ended && getOtherForeignThreadCountIntern() > 0;
        }
        if (leaveForeignThreadsInModuleCode()) {
            return true;
        }
        AutoLocker al(plock);
        return getOtherForeignThreadCountIntern() > 0;
    }

    //! Claims parse ownership, which serializes namespace writers for this Program
    /** Parse ownership excludes other writers but not runtime readers in other threads.  Readers
        are fenced separately, by RuntimeNamespaceMergeLocker around each committed-namespace merge
        and system API import and by RuntimeNamespaceWriteLocker around a binary module's namespace
        initialization, rather than for this whole window: arbitrary module initialization code runs under parse
        ownership, and holding the namespace write lock across it deadlocks against any thread that
        must resolve a name here while this thread waits for it.

        If another thread holds the lock, see waitForParseLock(): with \a xsink, the wait is refused when it would
        close a cycle of parse lock waits, and a cancellation request or program interrupt ends it.

        @return 0 if the lock was taken, -1 if not; an exception is raised then if \a xsink is not nullptr
    */
    DLLLOCAL int lockParsing(ExceptionSink* xsink) {
        int tid = q_gettid();
        // grab program-level lock
        AutoLocker al(plock);

        // A module loader owns parsing before it takes a namespace write lock; a namespace reader that
        // waits for parse ownership inverts that order and can deadlock startup
        assert(parse_tid == tid || !qore_root_ns_private::threadHoldsRuntimeNamespaceReadLock());
        // the parse lock comes before the lock of the registry of the data of classes (qore#7702)
        assert(!qore_data_registry_lock_held());

        if (parse_tid != -1 && parse_tid != tid && !ptid && waitForParseLock(tid, xsink)) {
            return -1;
        }

        if (ptid && ptid != q_gettid()) {
            if (xsink) {
                xsink->raiseException("PROGRAM-ERROR", "the Program accessed has already been deleted and "
                    "therefore cannot be accessed");
            }
            return -1;
        }

        //printd(5, "qore_program_private::lockParsing() this: %p ptid: %d thread_count: %d parse_count: %d -> %d\n",
        //  this, ptid, thread_count, parse_count, parse_count + 1);
        ++parse_count;
        setParseTidIntern(tid);
        return 0;
    }

    //! Releases the parse lock
    /** @param clear set to true if the thread must clear the Program, as the last thread that deleted it while it
        held the parse lock

        @return the number of references that the thread released when it deleted the Program while it held the parse
        lock and must release now; 0 if it did not delete the Program, or if it still runs the Program's code (it then
        releases them when it leaves it; see decThreadCount())
    */
    DLLLOCAL unsigned unlockParsing(bool& clear) {
        // grab program-level lock
        AutoLocker al(plock);
        int tid = q_gettid();
        assert(parse_tid == tid);
        assert(parse_count > 0);
        unsigned derefs = 0;
        if (!(--parse_count)) {
            setParseTidIntern(-1);
            if (thread_waiting) {
                pcond.broadcast();
            }
            if (tidmap.find(tid) == tidmap.end()) {
                derefs = takeDeferredDerefs(tid, clear);
            }
        }
        return derefs;
    }

    DLLLOCAL bool parsingLocked() const {
        return parse_tid == q_gettid();
    }

    //! Returns true if the sandbox of the code that parses the pending code does not trust its code (qore#7635)
    /** As qore_program_is_restricted() for the sandbox that internParseCommit() attaches to the Program when it
        commits the code (pending_creator_sandbox); also true if code that restricted code calls parses it
        (pending_restricted_caller), or committed it (commit_restricted_caller); false if trusted code parses it.  To
        be called only if the calling thread holds the parse lock (parsingLocked()), as the pending sandbox can be read
        only with it
    */
    DLLLOCAL bool pendingCreatorSandboxIsRestricted() const;

    //! Returns true if the code that the calling thread commits was parsed by code that restricted code called
    //! (qore#7635); false if the calling thread does not hold the parse lock
    DLLLOCAL bool commitParsedByRestrictedCaller() const {
        return parsingLocked() && commit_restricted_caller;
    }

    //! Sets commit_restricted_caller when a commit ends to its value before the commit; called with plock held
    DLLLOCAL void restoreCommitRestrictedCaller(bool restricted_caller) {
        commit_restricted_caller = restricted_caller;
    }

    //! Waits for the parse lock that another thread holds; called by lockParsing() with plock held
    /** While it waits, the thread is registered in the process-wide graph of parse lock waits, which records the
        Program whose parse lock each waiting thread waits for; with the owner of each Program's parse lock, it gives
        the chain of the threads that this wait depends on.  If the chain leads back to the current thread, which
        holds a parse lock that the chain waits for (two Programs whose commits run code that parses code in each
        other's Program, for example: qore#5693), no thread of the cycle could ever go on, so the wait is refused
        with \c PROGRAM-ERROR instead; a wait that does not close a cycle is never refused, also when the owner of
        the lock waits for another parse lock itself.

        With \a xsink, the wait is a cancellation point: a cancellation request or program interrupt ends it with an
        exception (see QoreCondition::waitWithInterrupt()).  Without \a xsink (internal waits, such as a method
        lookup in the current Program, and the waits of binary modules' parse context helpers), nothing can be
        reported: the wait is neither refused nor ended.  It is registered, so that the waits of other threads see
        the cycles that it is part of, and when it closes a cycle itself, the waits of the cycle that can be refused
        are: each one checks the cycle after it is registered for a wakeup and before it blocks, and the blocked ones
        are woken (wakeParseWaitCycleIntern()) to check it.  A cycle whose waits all lack an exception sink is not
        detected.  Deferred cancellation affects only the wakeup: a wait made while cancellation is deferred
        (qore_is_cancel_deferred(); not the deferral of a trusted class's destructor, whose waits are registered for
        a wakeup and woken) is not registered for one, so it still checks the cycle when it is registered in the
        graph and before it blocks, but is not woken for a cycle that a wait without an exception sink closes while
        it is blocked.

        A refusal can be conservative: a wait in the chain that is about to end anyway (a cancellation is pending,
        or its Program is being deleted) still counts.

        @return 0 if the lock is free or the Program is being deleted (lockParsing() then checks ptid), -1 if the wait
        was refused or ended with an exception in \a xsink
    */
    DLLLOCAL int waitForParseLock(int tid, ExceptionSink* xsink);

    //! Sets the thread that holds the parse lock; called with plock held
    /** While threads are registered as waiting for the lock, the owner is written with the lock of the graph of
        parse lock waits held as well (see waitForParseLock())
    */
    DLLLOCAL void setParseTidIntern(int tid) {
        if (parse_tid == tid) {
            return;
        }
        if (parse_lock_waiters) {
            setParseTidWithWaitersIntern(tid);
        } else {
            parse_tid = tid;
        }
    }

    //! Sets the thread that holds the parse lock with the lock of the graph of parse lock waits held
    DLLLOCAL void setParseTidWithWaitersIntern(int tid);

    //! Returns true if a wait of the given thread for this Program's parse lock would close a cycle of waits
    /** Called with plock and the lock of the graph of parse lock waits held
    */
    DLLLOCAL bool parseWaitClosesCycleIntern(int tid) const;

    //! Wakes the waits of the cycle that a wait of the given thread for this Program's parse lock closes
    /** Called for a wait without an exception sink, which cannot be refused, with plock and the lock of the graph of
        parse lock waits held; the waits of the cycle that can be refused check the cycle again when woken
    */
    DLLLOCAL void wakeParseWaitCycleIntern(int tid) const;

#ifdef DEBUG
    //! returns true if the given thread is registered in the graph of parse lock waits; for tests
    DLLLOCAL static bool dbgParseWaitRegistered(int tid);
#endif

    //! returns true if the given thread, which is the current thread, holds the parse lock
    DLLLOCAL bool parsingLocked(int tid) const {
        return parse_tid == tid;
    }

    //! Returns true if the teardown does not wait for the foreign threads that run in the Program; called with plock
    //! held
    /** Once qore_cleanup() has waited for the threads of the library (qore_shutdown), or once the bound of the wait of
        the process end has passed (see setProcessEndForeignWait())
    */
    DLLLOCAL bool foreignThreadsLeftIntern() const {
        return qore_shutdown.load(std::memory_order_acquire) || foreign_wait_ended;
    }

    //! Bounds the wait of the teardown of the Program for the foreign threads that run in it, at the end of the process
    /** Called for the Program of the script when it is deleted at the end of the process (QoreProgramHelper), after the
        library's own threads have ended: a foreign thread (a thread of another runtime that calls into the Program,
        such as a JVM thread through the jni module) can be blocked in a call that never returns, which made the end
        of the process wait for it forever (qore#6904).  The teardown waits for the foreign threads at most \a
        timeout_ms milliseconds from now, as exit() waits for the threads that are ending, and then leaves the Program
        as it is to them, as it does once qore_cleanup() has waited for the threads of the library (see
        leaveForeignThreads()); a call that returns within the bound is waited for, and the library's own threads
        are waited for as before
    */
    DLLLOCAL void setProcessEndForeignWait(int64 timeout_ms) {
        AutoLocker al(plock);
        foreign_wait_deadline_us = q_clock_getmicros_monotonic() + timeout_ms * 1000;
        if (!foreign_wait_deadline_us) {
            // 0 means no bound
            foreign_wait_deadline_us = 1;
        }
    }

    //! Returns true if the process ends with the Program (see setProcessEndForeignWait())
    DLLLOCAL bool endsProcess() const {
        AutoLocker al(plock);
        return foreign_wait_deadline_us != 0;
    }

    // called only with plock held
    DLLLOCAL void waitForAllThreadsToTerminateIntern() {
        int tid = q_gettid();
        // the thread would wait for itself: a deletion while it holds the parse lock is deferred until it releases it
        // (see deferDerefIfRunning())
        assert(parse_tid != tid);

        // the calling thread does not wait for itself: all of its entries are discounted, as it can be in the
        // Program's code more than once (nested calls); its fast entries are not checked either
        ptid_map_t::iterator i = tidmap.find(tid);
        unsigned adj = (i != tidmap.end() ? i->second : 0);

        // the threads in the Program with a fast entry are waited for as well: new fast entries take the locked path
        // while the thread waits, and the threads that leave one wake it (see fastEnter())
        FastEntryWatch fast_watch(*this);

        // a batch JIT compile that reads the Program's code holds it as well (see tryHoldForCompile())
        // the foreign threads that remain at the end of the process are not waited for (see leaveForeignThreads()),
        // nor, once its bound has passed, by the teardown at the end of the process (see setProcessEndForeignWait())
        while ((thread_count - adj - (foreignThreadsLeftIntern() ? getOtherForeignThreadCountIntern() : 0))
                || parse_count || compile_holds || otherFastEntryIntern(tid)) {
            // a bounded wait while a foreign thread runs in the Program at the end of the process; a thread that
            // leaves the Program wakes the wait (see decThreadCount())
            int64 wait_us = 0;
            if (foreign_wait_deadline_us && !foreign_wait_ended && getOtherForeignThreadCountIntern()) {
                wait_us = foreign_wait_deadline_us - q_clock_getmicros_monotonic();
                if (wait_us <= 0) {
                    foreign_wait_ended = true;
                    continue;
                }
            }
            ++thread_waiting;
#ifdef DEBUG
            if (compile_holds) {
                qore_program_dbg_teardown_waits_for_compile_hold();
            }
            // a test learns that the teardown waits for the threads in the Program
            if (dbg_teardown_hook_t hook = dbg_teardown_hook.load()) {
                hook(pgm, DbgTeardownPoint::WaitForThreads);
            }
#endif
            if (wait_us) {
                // rounded up, so that the wait does not end before the deadline
                pcond.wait2(plock, (wait_us + 999) / 1000);
            } else {
                pcond.wait(plock);
            }
            --thread_waiting;
        }
    }

    //! Keeps the Program's teardown from freeing its code while a batch JIT compile or effect analysis reads it
    /** A batch compile of a function collects the code of the functions that it calls (collectBatchCallees()), and
        the IR interpreter's effect analysis walks the same code (refineInterpreterEffectSummary()), without running it
        (qore#5874); see QoreProgramCodeHolds.  The hold makes the teardown wait (waitForAllThreadsToTerminateIntern())
        until the batch is queued or the analysis is done; the teardown then drains or detaches a queued batch
        (QoreJIT::waitForBgCompileQueue()).
        Unlike entering the Program, the hold is not visible to its code: it is not a thread of the Program (no thread
        map entry, thread count or activity event), so neither the Program's threads nor its debugger see it.  A thread
        must therefore never start the teardown of a Program that it holds: unlike its own thread count, its hold is not
        discounted, and the teardown would wait for itself (a holder runs no Qore code while it holds).

        @return true if the hold was taken, false if its teardown has marked the Program (ptid): its code is not read
        then; until then, the teardown waits for a hold taken (its first wait and the cleanup callback come before)
    */
    DLLLOCAL bool tryHoldForCompile() {
        AutoLocker al(plock);
        if (ptid || moduleClosedIntern()) {
            return false;
        }
        ++compile_holds;
        return true;
    }

    //! Keeps the Program's teardown from releasing its sandboxes while an object is created for its code without
    //! entering it (QoreReceiverCallerCreationScope; qore#9565)
    /** A hold as tryHoldForCompile() takes it: the holder runs no Qore code and does not start the Program's teardown.
        Not refused, and not needed, in the thread that tears the Program down, whose code can still run, nor in a
        thread that the teardown waits for already, as it is in the Program.

        @return \c Held if the hold was taken (released with releaseCompileHold()), \c NotNeeded, or \c Deleted if a
        call could not enter the Program any more
    */
    DLLLOCAL QoreProgramCreationHold tryHoldForCreation() {
        int tid = q_gettid();
        AutoLocker al(plock);
        if (moduleClosedIntern() || !canEnterIntern(tid)) {
            return QoreProgramCreationHold::Deleted;
        }
        if (ptid) {
            return QoreProgramCreationHold::NotNeeded;
        }
        ++compile_holds;
        return QoreProgramCreationHold::Held;
    }

    //! Keeps the Program's teardown from releasing its declarations while the types of a signature are read
    //! (QoreSignatureTypeAccess)
    /** A hold as tryHoldForCompile() takes it.  Unlike the others, it is taken also when the module cleanup has closed
        the Programs of modules to the thread: a thread that is still in such a Program calls its functions without
        entering it again, so their types must be found as well, and the teardown, which waits for the hold, has not
        marked the Program yet.

        @return \c Held if the hold was taken (released with releaseCompileHold()), \c NotNeeded if the thread tears
        the Program down or the teardown waits for it, or \c Deleted if a call could not enter the Program any more
    */
    DLLLOCAL QoreProgramCreationHold tryHoldForSignature() {
        int tid = q_gettid();
        AutoLocker al(plock);
        if (!canEnterIntern(tid)) {
            return QoreProgramCreationHold::Deleted;
        }
        if (ptid) {
            return QoreProgramCreationHold::NotNeeded;
        }
        ++compile_holds;
        return QoreProgramCreationHold::Held;
    }

    //! Releases a hold taken with tryHoldForCompile(), tryHoldForCreation() or tryHoldForSignature()
    DLLLOCAL void releaseCompileHold() {
        AutoLocker al(plock);
        assert(compile_holds);
        if (!--compile_holds && thread_waiting) {
            pcond.broadcast();
        }
    }

    DLLLOCAL void waitForAllThreadsToTerminate() {
        // grab program-level lock
        AutoLocker al(&plock);
        waitForAllThreadsToTerminateIntern();
    }

    DLLLOCAL const char* parseGetScriptPath() const {
        return script_path.empty() ? nullptr : script_path.c_str();
    }

    DLLLOCAL const char* parseGetScriptDir() const {
        return script_dir.empty() ? nullptr : script_dir.c_str();
    }

    DLLLOCAL const char* parseGetScriptName() const {
        return script_name.empty() ? nullptr : script_name.c_str();
    }

    DLLLOCAL QoreStringNode* getScriptPath() const {
        // grab program-level parse lock
        AutoLocker al(&plock);
        return script_path.empty() ? nullptr : new QoreStringNode(script_path);
    }

    DLLLOCAL QoreStringNode* getScriptDir() const {
        // grab program-level parse lock
        AutoLocker al(&plock);
        return script_dir.empty() ? nullptr : new QoreStringNode(script_dir);
    }

    DLLLOCAL QoreStringNode* getScriptName() const {
        // grab program-level parse lock
        AutoLocker al(&plock);
        return script_name.empty() ? nullptr : new QoreStringNode(script_name);
    }

    DLLLOCAL void setScriptPathExtern(const char* path) {
        // grab program-level parse lock
        AutoLocker al(&plock);
        setScriptPath(path);
    }

    DLLLOCAL void setScriptPath(const char* path) {
        if (!path) {
            script_dir.clear();
            script_path.clear();
            script_name.clear();
        } else {
            // find file name
            const char* p = q_basenameptr(path);
            if (p == path) {
                script_name = path;
                script_dir = "." QORE_DIR_SEP_STR;
                script_path = script_dir + script_name;
            } else {
                script_path = path;
                script_name = p;
                script_dir.assign(path, p - path);
            }
        }
    }

    DLLLOCAL QoreListNode* getVarList() {
        //AutoLocker al(&plock);
        // FIXME: implement
        return new QoreListNode(stringTypeInfo);
        //return global_var_list.getVarList();
    }

    DLLLOCAL QoreListNode* getFeatureList() const {
        ReferenceHolder<QoreListNode> l(new QoreListNode(stringTypeInfo), nullptr);
        // a module being loaded into this Program in another thread adds to both lists
        QoreSafeRWReadLocker rl(featureLock);
        for (auto& i : featureList) {
            l->push(new QoreStringNode(i), nullptr);
        }
        for (auto& i : userFeatureList) {
            l->push(new QoreStringNode(i), nullptr);
        }
        return l.release();
    }

    DLLLOCAL void internParseRollback(ExceptionSink* xsink);

    //! Ends the scoped options of the Program that a parse leaves in effect in the parsing thread (issue #6207)
    /** The frames of a parse are unlinked when their scope ends: a file with %push-parse-options at its end
        (endParsing()), a module header when it is closed; a parse that ends with an error or a C++ exception before,
        leaves them linked, and they are unlinked here, when the parse that linked them ends, as their owners can
        outlive the Program.  A frame linked by an enclosing parse of the Program is left as it is.
    */
    class ParseOverlayScope {
    public:
        DLLLOCAL ParseOverlayScope(qore_program_private& pp) : pp(pp), serial(q_parse_overlay_next_serial()),
                pushed_ends(q_parse_overlay_pushed_ends()) {
        }

        DLLLOCAL ~ParseOverlayScope() {
            q_parse_overlay_unlink_since(&pp.pwo.parse_options, serial);
            // the restrictions locked by a file with %push-parse-options are kept after it: also if the file ended
            // before (endParsing()), in case its merge failed
            if (q_parse_overlay_pushed_ends() != pushed_ends) {
                try {
                    pp.keepLockedRestrictions();
                } catch (...) {
                }
            }
        }

        ParseOverlayScope(const ParseOverlayScope&) = delete;
        ParseOverlayScope& operator=(const ParseOverlayScope&) = delete;

    private:
        qore_program_private& pp;
        //! the serial of the first frame of the parse
        uint64_t serial;
        //! the number of files with %push-parse-options that the thread had ended when the parse began
        uint64_t pushed_ends;
    };

    // call must push the current program on the stack and pop it afterwards
    DLLLOCAL int internParsePending(ExceptionSink* xsink, std::string_view code, const char* label,
            const char* orig_src = nullptr, int offset = 0, bool standard_parse = true) {
        // memoize failed module loads across the active parse so a missing module in a deep DAG fails fast (qore#8988)
        QoreModuleLoadFailCacheScope fail_cache_scope;
        // the scoped options of the parse end with it in any case
        ParseOverlayScope pos(*this);
        // the Program is being parsed: no thread can enter it (incThreadCount()); a parse with beginParse() has set it
        // already
        if (!parsing_in_progress) {
            parsing_in_progress = true;
        }
        // the code that this parse adds is pending until it is committed or rolled back; an expression adds no code
        if (standard_parse) {
            code_pending = true;
        }
#ifdef DEBUG
        // a test makes the parse leave with a C++ exception here, after it has started (see ParseStartGuard)
        qore_dbg_parse_throw_point(pgm);
        // the parse of an expression stops at the gate of dbg_arm_parse_start_gate() here, with the Program's parse
        // state set, so that a test can enter the Program then (a parse of code stops in beginParse(); qore#6518)
        if (expression_mode && qore_dbg_parse_start_gate(pgm, xsink)) {
            return -1;
        }
#endif
        //printd(5, "qore_program_private::internParsePending() code: %p %d bytes label: '%s' src: '%s' offset: %d\n",
        //    code, strlen(code), label, orig_src ? orig_src : "(null)", offset);

        assert(!code.empty());

        // save this file name for storage in the parse tree and deletion
        // when the QoreProgram object is deleted
        const char* sname = label;
        const char* src = orig_src;
        if (orig_src) {
            addFile(src, sname, offset);
        } else {
            addFile(sname);
        }

        // also calls beginParsing() and endParsing() to ensure that the source location is in place even after
        // the lexer completes scanning the input and pops the source location off the stack; this means that
        // the source location is stored twice, however
        QoreParseLocationHelper qplh(sname, src, offset);

        // no need to save buffer, because it's deleted automatically in lexer
        //printd(5, "qore_program_private::internParsePending() parsing tag: %s (%p): '%s'\n", label, label, code);

        QoreParseState state(*xsink);
        // releases the scanner and the parse location also if a C++ exception leaves the parser (qore#9202)
        QoreScannerScope scanner(state);
        yyscan_t lexer = scanner.get();
        // endParsing() is called by yyparse() below
        scanner.begin(sname, src, offset);

        // the rules of the parse directives end with a newline, which a directive on the last line of the code
        // without one would not match: such code gets one at its end; other code is not changed, so that an error
        // at its end keeps its location (issue #2740)
        bool final_directive = false;
        if (code.size() > INT_MAX - 3) {
            parse_error(*getLocation(1, 1), "source is too large for the scanner");
            state.stop = true;
        } else if (int line = qore_invalid_source_utf8_line(code.data(), code.size(), *xsink, &final_directive)) {
            if (line > 0) {
                parse_error(*getLocation(line, line), "invalid UTF-8 in source");
            }
            state.stop = true;
        }
        if (state.stop) {
            qore_scanner_scan_bytes("", 0, lexer);
        } else if (final_directive) {
            std::string terminated(code);
            terminated += '\n';
            qore_scanner_scan_bytes(terminated.data(), terminated.size(), lexer);
        } else {
            qore_scanner_scan_bytes(code.data(), code.size(), lexer);
        }
        yyset_lineno(1, lexer);
        // yyparse() will call endParsing() and restore old pgm position
        {
            LexicalParsePolicyHelper semantic_scope(&state.semantic_policy);
            ParseThreadStateScope parse_thread_state_scope;
            yyparse(lexer);
            // every disabled @debug/@assert statement that was started was reduced or discarded (qore#9184)
            assert(!state.debug_discard_depth);
            assert(!state.debug_depth);
        }
        // the parser returns before the end of the input if its stack is exhausted
        qore_scanner_end_input(lexer);

        printd(5, "qore_program_private::internParsePending() returned from yyparse()\n");
        int rc = 0;
        if (parseSink->isException()) {
            rc = -1;
            if (standard_parse) {
                printd(5, "qore_program_private::internParsePending() parse exception: calling parseRollback()\n");
                internParseRollback(xsink);
                requires_exception = false;
            }
        }

        return rc;
    }

    //! Marks the Program sandboxed if sandboxed code, or code acting for it, adds code to it (issue #5659)
    /** Called by the parse entry points that resolve no sandbox for the code (parseExpression(), whose expression is
        governed through the provenance of its Expression object, and the definition of command-line defines), and by
        getParseCreatorSandbox() for the others; called before the parse switches to the
        Program, so that the caller's code is looked at (see qore_caller_is_sandboxed()).  Whether a Program is trusted
        is decided when it is created, but code that sandboxed code supplies later is the sandbox's as well: a
        trusted Program that sandboxed code parses its own code in (one that it was handed, one that library code's
        initialization created, a child Program created before its parent had a sandbox manager) is sandboxed from
        then on.  This fails safe: the classes that the Program already had, which trusted code defined, lose the
        paths reserved for trusted code as well.
    */
    DLLLOCAL void markSandboxedParse();

    DLLLOCAL void startParsing(ExceptionSink* xsink, ExceptionSink* wS, int wm) {
        warnSink = wS;
        pwo.setWarnMask(wm);
        parseSink = xsink;

        // structured diagnostics are scoped to a single parse action, unless they are accumulated
        if (collect_diagnostics && !accumulate_diagnostics) {
            clearDiagnostics();
        }

        if (pendingParseSink) {
            parseSink->assimilate(pendingParseSink);
            pendingParseSink = nullptr;
        }
    }

    //! enables or disables structured parse-diagnostic collection; disabling also clears any collected data
    DLLLOCAL void setParseDiagnosticsCollected(bool collect) {
        collect_diagnostics = collect;
        if (!collect) {
            clearDiagnostics();
        }
    }

    //! clears the diagnostics; the exceptions that refer to them by their index no longer do (issue #6555)
    DLLLOCAL void clearDiagnostics() {
        diagnostics.clear();
        ++diagnostics_gen;
    }

    //! makes the Program collect its parse diagnostics and keep those of all of its parse actions together (the
    //! Programs that the AOT compiler creates for its reports; issue #6555)
    DLLLOCAL void setParseDiagnosticsAccumulated() {
        collect_diagnostics = true;
        accumulate_diagnostics = true;
    }

    //! records that the exception is the diagnostic just recorded, the last one (issue #6555)
    DLLLOCAL void markDiagnostic(QoreException& e) const {
        e.diagnostic_pgm_id = programId;
        e.diagnostic_index = static_cast<int32_t>(diagnostics.size()) - 1;
        e.diagnostic_gen = diagnostics_gen;
    }

    //! returns true if structured parse-diagnostic collection is enabled
    DLLLOCAL bool parseDiagnosticsCollected() const {
        return collect_diagnostics;
    }

    //! records the exceptions raised while loading a module for a parse directive as error diagnostics
    /** Module loading raises its errors in the module's own Program, so they reach the parse exception sink
        without makeParseException() and would otherwise be missing from the structured diagnostics.  The
        diagnostics are placed at the directive, as the errors are in the source of the module.  Implemented in
        QoreProgram.cpp.
    */
    DLLLOCAL void collectModuleLoadErrors(const QoreProgramLocation& loc, ExceptionSink& xsink);

    //! records the exceptions of the parse that no error diagnostic stands for as error diagnostics
    /** Called at the end of a parse action when diagnostics are collected: an exception can be raised in the parse
        without a diagnostic (ex: in the initialization of a constant, by a module command, or by a parse directive),
        and every exception that fails the parse must be a diagnostic of it (issue #6516).  An exception that is a
        diagnostic of this Program is marked with its ID when it is raised (QoreExceptionBase::diagnostic_pgm_id), and
        so is each exception added here, so that a later call does not add it again.
    */
    DLLLOCAL void addExceptionDiagnostics(ExceptionSink* xsink);

    //! returns the structured diagnostics collected during the last parse action as a
    //! list<hash<ParseDiagnosticInfo>> (implemented in QoreProgram.cpp); never returns nullptr
    DLLLOCAL QoreListNode* getParseDiagnosticList() const;

    //! returns the collected structured diagnostics serialized as a JSON array (implemented in QoreProgram.cpp);
    //! used by the standalone interpreter's --diag-format=json mode for external tooling
    DLLLOCAL std::string getParseDiagnosticsJSON() const;

    //! renders the collected diagnostics as human-readable code frames (source line + caret under the span)
    //! to the given stream; \a source_text provides the source lines for the main input (may be nullptr).
    //! Returns the number of error (not warning) diagnostics rendered.  Implemented in QoreProgram.cpp.
    DLLLOCAL unsigned renderParseDiagnosticFrames(const char* source_text, FILE* os) const;

    //! Raises an exception if the Program cannot be parsed now; plock must be held
    DLLLOCAL int checkParseIntern(ExceptionSink* xsink) {
        // For REPL mode (PO_ALLOW_REPARSE), ensure no threads are running in the Program
        // The calling thread (doing the parsing) is not attached to this Program,
        // so any thread_count > 0 means background threads are still active
        if (pwo.parse_options & PO_ALLOW_REPARSE) {
            // the thread count is changed by other threads under the lock (incThreadCount(), decThreadCount()); the
            // fast entries are checked as well, with new fast entries closed by the caller (see beginParse())
            if (thread_count > 0 || otherFastEntryIntern(-1)) {
                xsink->raiseException("PARSE-ERROR", "cannot parse while threads are active in the Program "
                    "(for REPL mode, wait for all threads to finish before parsing)");
                return -1;
            }
        } else if (parsing_done) {
            // Without PO_ALLOW_REPARSE, parsing can only happen once
            xsink->raiseException("PARSE-ERROR", "parsing can only happen once for each Program container");
            return -1;
        }
        return 0;
    }

    //! Records a case of the pending code whose value has been computed, if a rollback must release the value
    DLLLOCAL void addPendingCaseValue(CaseNode* c);

    //! Forgets a case that is deleted
    DLLLOCAL void removePendingCaseValue(const CaseNode* c);

    //! Forgets the cases, whose code is committed
    DLLLOCAL void commitPendingCaseValues();

    //! Releases the values of the cases, which match nothing then
    DLLLOCAL void releasePendingCaseValues(ExceptionSink* xsink);

    //! Records the exception hash \a h, which a pending top-level statement holds; it is referenced for the record
    DLLLOCAL void addPendingModuleError(QoreHashNode* h);

    //! Forgets the hashes: their code is committed, or is deleted with the Program
    DLLLOCAL void forgetPendingModuleErrors(ExceptionSink* xsink);

    //! Frees the members of the hashes, which are empty then, and forgets them
    DLLLOCAL void releasePendingModuleErrors(ExceptionSink* xsink);

    //! Sets rollback_in_progress until the scope ends
    class RollbackInProgressHelper {
    public:
        DLLLOCAL explicit RollbackInProgressHelper(qore_program_private& pp) : pp(pp), old(pp.rollback_in_progress) {
            pp.rollback_in_progress = true;
        }

        DLLLOCAL ~RollbackInProgressHelper() {
            pp.rollback_in_progress = old;
        }

    private:
        qore_program_private& pp;
        const bool old;

        RollbackInProgressHelper(const RollbackInProgressHelper&) = delete;
        RollbackInProgressHelper& operator=(const RollbackInProgressHelper&) = delete;
    };

    //! Raises an exception if a commit in this thread initializes the pending code or a rollback removes it
    /** The parse lock must be held
    */
    DLLLOCAL int checkPendingCodeInUse(ExceptionSink* xsink) const {
        if (rollback_in_progress) {
            xsink->raiseException("PARSE-ERROR", "code called while the pending code of the Program is being rolled "
                "back, such as a destructor, cannot parse, commit or roll back code in the same Program");
            return -1;
        }
        if (!commit_initializing) {
            return 0;
        }
        xsink->raiseException("PARSE-ERROR", "code called by an initializer that is needed while the code of the "
            "Program is being committed cannot parse, commit or roll back code in the same Program");
        return -1;
    }

    //! Raises an exception if code of the Program is pending: a child Program would copy its declarations
    /** A pending declaration can still be removed, and may not be initialized.  The same is refused in EvalCopyHolder
        for ProgramControl::createEvalProgram()
    */
    DLLLOCAL static int checkNewChildProgram(QoreProgram& parent, ExceptionSink* xsink) {
        if (!get(parent)->code_pending) {
            return 0;
        }
        xsink->raiseException("PROGRAM-ERROR", "cannot create a child Program while the code of its parent has not "
            "been committed; its code cannot be inherited");
        return -1;
    }

    //! Raises an exception if the Program cannot be parsed now, without starting a parse
    DLLLOCAL int checkParse(ExceptionSink* xsink) {
        AutoLocker al(plock);
        FastEntryWatch fast_watch(*this);
        return checkParseIntern(xsink);
    }

    //! Restores the parse and warning sinks that startParsing() replaced when the scope of the parse ends (issue #7928)
    /** The sinks belong to the caller of the parse, normally on its stack: a sink left set after the parse would be
        used by code that runs later and reports to it (getParseExceptionSink(), as the run-time construction of a
        NewObjectCallNode in the initialization of a binary module does), which would write into the memory of a frame
        that has ended.  The parse paths clear the sinks themselves where the parse ends; this restores the sinks that
        were set when the scope was entered (none, or those of an enclosing parse of the same Program, whose caller's
        frame is still active) on every way out, a return or a C++ exception, once arm() has been called after
        startParsing().  Declared before the ParseStartGuard of the parse, which it outlives.
    */
    class ParseSinkScope {
    public:
        DLLLOCAL ParseSinkScope(qore_program_private_base& pp) : pp(pp), old_parse_sink(pp.parseSink),
                old_warn_sink(pp.warnSink) {
        }

        DLLLOCAL ~ParseSinkScope() {
            if (armed) {
                pp.parseSink = old_parse_sink;
                pp.warnSink = old_warn_sink;
            }
        }

        //! called once startParsing() has set the sinks
        DLLLOCAL void arm() {
            armed = true;
        }

        ParseSinkScope(const ParseSinkScope&) = delete;
        ParseSinkScope& operator=(const ParseSinkScope&) = delete;

    private:
        qore_program_private_base& pp;
        //! the sinks when the scope was entered
        ExceptionSink* old_parse_sink;
        ExceptionSink* old_warn_sink;
        bool armed = false;
    };

    //! Clears parsing_in_progress if a parse that set it with beginParse() does not start or ends with an exception
    /** Once the parse has started (handOver()), it manages the flag itself: a parse commit or a rollback clears it
        (the rollback only with PO_ALLOW_REPARSE; see internParseRollback()), and code that is parsed with
        parsePending() keeps it set until it is committed or rolled back.  A C++ exception that leaves a parse that set
        the flag rolls it back, so that the Program does not refuse to be entered after a failed parse; a parse of code
        that was pending already is not rolled back.
    */
    class ParseStartGuard {
    public:
        DLLLOCAL ParseStartGuard(qore_program_private& pp) : pp(pp), exceptions(std::uncaught_exceptions()) {
        }

        DLLLOCAL ~ParseStartGuard() {
            // code that the parse ran can have committed what was parsed before it, which clears parsing_in_progress;
            // the code after it is pending (see resumeParse())
            if (!began || (!pp.parsing_in_progress && !pp.code_pending)) {
                return;
            }
            // a C++ exception rolls the parse back, also before it has started: nothing was pending when the flag was
            // set (began), and the rollback clears it, as PO_ALLOW_REPARSE cannot be changed while it is set
            // (code that the parse runs can change it after a commit of its own: the mark then remains without it)
            if (std::uncaught_exceptions() > exceptions) {
                // the sinks of the parse belong to its caller, which the exception leaves
                pp.warnSink = nullptr;
                try {
                    ExceptionSink xsink;
                    pp.internParseRollback(&xsink);
                    xsink.clear();
                } catch (...) {
                }
                pp.parseSink = nullptr;
                return;
            }
            // a parse that has not started (or parseFile() for a file with no code) has nothing to commit or roll back
            if (!started) {
                pp.parsing_in_progress = false;
            }
        }

        ParseStartGuard(const ParseStartGuard&) = delete;
        ParseStartGuard& operator=(const ParseStartGuard&) = delete;

        //! the parse has started: the parse commit or rollback manages the flag from now on
        DLLLOCAL void handOver() {
            started = true;
        }

    private:
        friend class qore_program_private;

        qore_program_private& pp;
        int exceptions;
        //! true if beginParse() set parsing_in_progress
        bool began = false;
        //! true once the parse has started
        bool started = false;
    };

    //! Checks that the Program can be parsed and marks the parse as in progress, atomically (issue #6206)
    /** With PO_ALLOW_REPARSE, the check that no thread runs the Program's code and the flag that refuses a thread to
        enter it (parsing_in_progress, see incThreadCount()) are made in one critical section of plock, which
        incThreadCount() takes as well, so that no thread can enter the Program between them; the write lock of the
        options is held as well, so that PO_ALLOW_REPARSE cannot change meanwhile (see checkReparseOptionChange()).  The caller holds the
        parse lock.

        @param guard records whether this call set the flag (it is not set without PO_ALLOW_REPARSE or if code is
        pending already), so that it is cleared if the parse does not start (see ParseStartGuard)
        @param nested true for the parse of parseFile(), which has made the check and set the flag already for the
        same parse: the check is not made again, so that a thread counted in the Program meanwhile cannot refuse the
        parse after parseFile() has changed the options for the file

        @return 0 if the parse can go on, -1 if an exception was raised
    */
    DLLLOCAL int beginParse(ExceptionSink* xsink, ParseStartGuard& guard, bool nested = false);

    DLLLOCAL int parsePending(std::string_view code, const char* label, ExceptionSink* xsink, ExceptionSink* wS, int wm,
            const char* orig_src = nullptr, int offset = 0) {
        if (code.empty()) {
            return 0;
        }
        //printd(5, "qore_program_private::parsePending() wm=0x%x UV=0x%x on: %d\n", wm, QP_WARN_UNREFERENCED_VARIABLE, wm & QP_WARN_UNREFERENCED_VARIABLE);

        // code that restricted code on the call stack would parse with fewer restrictions than its own (qore#7860)
        if (checkCallerParseRestrictions(xsink)) {
            return -1;
        }
        // before the parse switches to the Program: the caller stays the caller of the code that runs for it
        QoreCallerSandboxHelper caller_sandbox(pgm, xsink);
        if (*xsink) {
            return -1;
        }
        // the sandbox of the calling code, attached to the Program when the code is committed
        QoreParseCreatorSandbox pcs;
        if (getParseCreatorSandbox(pcs, xsink)) {
            return -1;
        }

        ProgramRuntimeParseContextHelper pch(xsink, pgm);
        assert(xsink);
        if (*xsink) {
            return -1;
        }

        ParseSinkScope sink_scope(*this);
        ParseStartGuard psg(*this);
        if (beginParse(xsink, psg) || pendCreatorSandbox(pcs, xsink)) {
            return -1;
        }

        startParsing(xsink, wS, wm);
        sink_scope.arm();

        psg.handOver();
        int rc = internParsePending(xsink, code, label, orig_src, offset);
        addExceptionDiagnostics(xsink);
        warnSink = nullptr;
        parseSink = nullptr;
        return rc;
    }

    // caller must have grabbed the lock and put the current program on the program stack
    DLLLOCAL int internParseCommit(bool standard_parse = true);

    //! Called when the parser goes on after it has run other code (see QoreParseResumeHelper)
    /** Such code, ex: the initializer of a module that the parsed code loads, can commit the code parsed so far with a
        parse of its own.  The code that is parsed from now on is pending again, so the Program is marked as being
        parsed again and no thread can enter it (parsing_in_progress, see incThreadCount()), and the strings and
        locations that the Program holds now are not part of it, so that a rollback removes that code only.

        If the code that ran has committed nothing and has left no strings or locations of its own, the strings and
        locations of the code parsed before it belong to the running parse again.

        @param creator the sandbox of the code that parses, as returned by keepPendingCreatorSandbox() before the other
        code ran
        @param marks the marks as returned by holdParse() before the other code ran
    */
    DLLLOCAL void resumeParse(QoreParseCreatorSandbox& creator, const ParseMarks& marks);

    //! Called before the parser runs other code (see QoreParseResumeHelper)
    /** The strings and locations that the Program holds now are in use by the running parse: a rollback of code that is
        parsed until resumeParse() is called does not delete them.

        @return the marks for resumeParse()
    */
    DLLLOCAL ParseMarks holdParse();

    //! Validates the IR/JIT/tiered execution mode requirements at parse completion
    /** These modes only support code accepted by qore_parse_options_support_ir() (\%modern); an explicitly requested
        mode raises \c EXEC-MODE-ERROR for other code, and a default mode falls back to AST.  qcc applies the same
        predicate to reject such code (see qore_aot_check_parse_options()).
    */
    static void ensureIrExecMode(qore_program_private* priv, ExceptionSink* xsink) {
        if ((priv->exec_mode == QEM_IR || priv->exec_mode == QEM_JIT || priv->exec_mode == QEM_TIERED)
            && !qore_parse_options_support_ir(priv->pwo.parse_options)) {

            // If the user explicitly requested an optimized mode, that's an error condition.
            if (priv->user_requested_exec_mode) {
                const char* mode_str = getExecModeName(priv->exec_mode);
                if (xsink) {
                    xsink->raiseException("EXEC-MODE-ERROR", "Cannot execute in %s mode: code must use %%modern "
                        "(requires %%new-style, %%require-types, %%strict-args, and %%strong-encapsulation; missing: "
                        "%s). Please add '%%modern' directive to enable optimized execution modes.", mode_str,
                        qore_describe_missing_ir_parse_options(priv->pwo.parse_options).c_str());
                }
                return;
            }

            // If a non-explicit optimized mode reaches non-modern code, silently degrade.
            if (!priv->ir_fallback_warned) {
                printd(5, "IR exec fallback to AST: requires %%modern (PO_MODERN)\n");
                priv->ir_fallback_warned = true;
                priv->recordIRFallback("parse: requires %modern (PO_MODERN)");
            }
            priv->exec_mode = QEM_AST;
        }
    }

    //! true if code that parsePending() added waits for parseCommit() or parseRollback() (qore#9230)
    /** Exact with the parse lock held (see lockParsing()), when no other thread can parse code in the Program
    */
    DLLLOCAL bool hasPendingCode() const {
        return code_pending;
    }

    //! A parse of empty code: commits the code that parsePending() added and that is pending, as parseCommit() does
    /** Empty code adds no code, but the parse is complete, as a parse of code that commits the pending code with it
        (qore#9230).  If no code is pending, nothing is done: it is not a parse action.  Also for a nested call with
        the parse lock held (an empty file in parseFile()), where the helpers change nothing.  The internal
        parse(const QoreString*) and parse(std::string_view) return without it: their callers parse code that is
        not empty
    */
    DLLLOCAL void parseEmpty(ExceptionSink* xsink, ExceptionSink* wS, int wm) {
        assert(xsink);
        // no parse action without pending code; checked again with the parse lock held
        if (!hasPendingCode()) {
            return;
        }
        // as QoreProgram::parseCommit(): restricted code on the call stack commits no code in a Program with fewer
        // restrictions than its own (qore#9301)
        if (checkCallerParseRestrictions(xsink)) {
            return;
        }
        QoreCallerSandboxHelper caller_sandbox(pgm, xsink);
        if (*xsink) {
            return;
        }
        ProgramRuntimeParseCommitContextHelper pch(xsink, pgm);
        if (*xsink) {
            return;
        }
        parseCommit(xsink, wS, wm, true);
    }

    /** @param only_pending if true, nothing is committed if no code is pending when the parse lock is held, as for a
        parse of empty code (QoreProgram::parse(); qore#9230)
    */
    DLLLOCAL int parseCommit(ExceptionSink* xsink, ExceptionSink* wS, int wm, bool only_pending = false) {
        assert(xsink);
        // before the commit switches to the Program: a sandboxed caller stays the caller of the initializers that
        // the commit runs (see QoreCallerSandboxHelper); inactive when QoreProgram::parseCommit() switched already
        QoreCallerSandboxHelper caller_sandbox(pgm, xsink);
        if (*xsink) {
            return -1;
        }
        ProgramRuntimeParseCommitContextHelper pch(xsink, pgm);
        if (*xsink) {
            return -1;
        }
        // the parse lock is held now: no other thread adds, commits or rolls back code meanwhile
        if (only_pending && !hasPendingCode()) {
            return 0;
        }

        ParseSinkScope sink_scope(*this);
        ParseStartGuard psg(*this);
        if (beginParse(xsink, psg)) {
            return -1;
        }

        startParsing(xsink, wS, wm);
        sink_scope.arm();

        // finalize parsing, back out or commit all changes
        psg.handOver();
        int rc = internParseCommit();

        // Validate exec mode immediately after parse completion
        // (IR/JIT modes require PO_MODERN; fail explicitly if user requested but conditions not met)
        if (!*xsink) {
            ensureIrExecMode(this, xsink);
        }
        addExceptionDiagnostics(xsink);

        parseSink = nullptr;
        warnSink = nullptr;
        // release program-level parse lock
        return rc;
    }

    DLLLOCAL int parseRollback(ExceptionSink* xsink) {
        assert(xsink);
        // restricted code on the call stack rolls back no code in a Program with fewer restrictions than its own, as
        // it parses and commits none there (qore#9301)
        if (checkCallerParseRestrictions(xsink)) {
            return -1;
        }
        // a sandboxed caller stays the caller of what the rollback runs in the Program, as for the other parse
        // entry points (see QoreCallerSandboxHelper; issue #6149)
        QoreCallerSandboxHelper caller_sandbox(pgm, xsink);
        if (*xsink) {
            return -1;
        }
        ProgramRuntimeParseContextHelper pch(xsink, pgm);
        if (*xsink) {
            return -1;
        }
        if (checkPendingCodeInUse(xsink)) {
            return -1;
        }

        // back out all pending changes
        internParseRollback(xsink);
        return 0;
    }

    //! Parses and commits the code in \a fp
    /** @param nested true for the parse of parseFile(), which has started it (see beginParse())
        @param outer_pcs the sandbox of the calling code if it was resolved before the parse switched to the Program
        (parseFile()), otherwise nullptr
    */
    DLLLOCAL void parse(FILE *fp, const char* name, ExceptionSink* xsink, ExceptionSink* wS, int wm,
            bool nested = false, QoreParseCreatorSandbox* outer_pcs = nullptr) {
        assert(xsink);
        // memoize failed module loads across the active parse so a missing module in a deep DAG fails fast (qore#8988)
        QoreModuleLoadFailCacheScope fail_cache_scope;
        printd(5, "QoreProgram::parse(fp: %p, name: %s, xsink: %p, wS: %p, wm: %d)\n", fp, name, xsink, wS, wm);

        // if already at the end of file, then return
        // try to get one character from file
        int c = fgetc(fp);
        if (feof(fp)) {
            printd(5, "QoreProgram::parse(fp: %p, name: %s) EOF\n", fp, name);
            // the code that is pending is committed, as by a parse of empty code (qore#9230)
            parseEmpty(xsink, wS, wm);
            return;
        }
        // push back read character
        ungetc(c, fp);

        QoreParseState state(*xsink);
        // the number of exceptions not shown, reported when the parse lock has been released
        int skipped = 0;

        // code that restricted code on the call stack would parse with fewer restrictions than its own (qore#7860),
        // also for a nested parse
        if (checkCallerParseRestrictions(xsink)) {
            return;
        }
        // before the parse switches to the Program: the caller stays the caller of the code that runs for it
        QoreCallerSandboxHelper caller_sandbox(pgm, xsink);
        if (*xsink) {
            return;
        }
        // the sandbox of the calling code, attached to the Program when the code is committed
        QoreParseCreatorSandbox own_pcs;
        QoreParseCreatorSandbox& pcs = outer_pcs ? *outer_pcs : own_pcs;
        if (!outer_pcs && getParseCreatorSandbox(pcs, xsink)) {
            return;
        }

        {
            ProgramRuntimeParseCommitContextHelper pch(xsink, pgm);
            if (*xsink) {
                return;
            }

            ParseSinkScope sink_scope(*this);
            ParseStartGuard psg(*this);
            if (beginParse(xsink, psg, nested) || pendCreatorSandbox(pcs, xsink)) {
                return;
            }

            // read with the parse lock held
            const int skipped_before = exceptions_skipped;
            startParsing(xsink, wS, wm);
            sink_scope.arm();

            // save this file name for storage in the parse tree and deletion
            // when the QoreProgram object is deleted
            const char* sname = name;
            addFile(sname);

            // also calls beginParsing() and endParsing() to ensure that the source location is in place even after
            // the lexer completes scanning the input and pops the source location off the stack; this means that
            // the source location is stored twice, however
            QoreParseLocationHelper qplh(sname);

            // releases the scanner and the parse location also if a C++ exception leaves the parser (qore#9202)
            QoreScannerScope scanner(state);
            yyscan_t lexer = scanner.get();
            // endParsing() is called by yyparse() below
            scanner.begin(sname);

            // a Program without PO_ALLOW_REPARSE is marked here (see beginParse())
            if (!parsing_in_progress) {
                parsing_in_progress = true;
            }
            // the code of the file is pending until it is committed or rolled back below (qore#9230)
            code_pending = true;

            psg.handOver();
            //printd(5, "QoreProgram::parse(): about to call yyparse()\n");
            yyset_in(fp, lexer);
            // yyparse() will call endParsing() and restore old pgm position
            {
                // the scoped options of the parse end with it in any case
                ParseOverlayScope pos(*this);
                LexicalParsePolicyHelper semantic_scope(&state.semantic_policy);
                ParseThreadStateScope parse_thread_state_scope;
                yyparse(lexer);
                // every disabled @debug/@assert statement that was started was reduced or discarded (qore#9184)
                assert(!state.debug_discard_depth);
                assert(!state.debug_depth);
                // the parser returns before the end of the input if its stack is exhausted
                qore_scanner_end_input(lexer);
            }

            // finalize parsing, back out or commit all changes
            internParseCommit();

            // Validate exec mode (IR/JIT requires %modern)
            if (!*xsink) {
                ensureIrExecMode(this, xsink);
            }
            addExceptionDiagnostics(xsink);

            parseSink = nullptr;
            warnSink = nullptr;
            // read with the parse lock held, which is released below
            skipped = exceptions_skipped - skipped_before;
            // release program-level parse lock
        }

        if (skipped)
            qore_stderr_printf("\n%d exception(s) skipped\n\n", skipped);
    }

    DLLLOCAL void parse(const QoreString *str, const QoreString *lstr, ExceptionSink* xsink, ExceptionSink* wS,
            int wm, const QoreString* source = nullptr, int offset = 0) {
        assert(xsink);
        if (!str->strlen())
            return;

        // Decode tagged source to the encoding of the scanner.
        TempEncodingHelper tstr(str, QCS_UTF8, xsink);
        if (*xsink)
            return;

        // ensure label string has correct character set encoding
        TempEncodingHelper tlstr(lstr, QCS_DEFAULT, xsink);
        if (*xsink)
            return;

        TempEncodingHelper src;
        if (source && !source->empty() && !src.set(source, QCS_DEFAULT, xsink))
            return;

        parse(std::string_view(tstr->c_str(), tstr->size()), tlstr->c_str(), xsink, wS, wm,
            source ? src->c_str() : nullptr, offset);
    }

    DLLLOCAL void parse(std::string_view code, const char* label, ExceptionSink* xsink, ExceptionSink* wS, int wm,
            const char* orig_src = nullptr, int offset = 0) {
        //printd(5, "qore_program_private::parse(%s) pgm: %p po: %lld\n", label, pgm, pwo.parse_options);

        if (code.empty()) {
            return;
        }
        assert(xsink);

        // code that restricted code on the call stack would parse with fewer restrictions than its own (qore#7860)
        if (checkCallerParseRestrictions(xsink)) {
            return;
        }
        // before the parse switches to the Program: the caller stays the caller of the code that runs for it
        QoreCallerSandboxHelper caller_sandbox(pgm, xsink);
        if (*xsink) {
            return;
        }
        // the sandbox of the calling code, attached to the Program when the code is committed
        QoreParseCreatorSandbox pcs;
        if (getParseCreatorSandbox(pcs, xsink)) {
            return;
        }

        ProgramRuntimeParseCommitContextHelper pch(xsink, pgm);
        if (*xsink) {
            return;
        }

        ParseSinkScope sink_scope(*this);
        ParseStartGuard psg(*this);
        if (beginParse(xsink, psg) || pendCreatorSandbox(pcs, xsink)) {
            return;
        }

        startParsing(xsink, wS, wm);
        sink_scope.arm();

        // parse text given
        psg.handOver();
        if (!internParsePending(xsink, code, label, orig_src, offset))
            internParseCommit();   // finalize parsing, back out or commit all changes

        // Validate exec mode (IR/JIT requires %modern)
        if (!*xsink) {
            ensureIrExecMode(this, xsink);
        }
        addExceptionDiagnostics(xsink);

        parseSink = nullptr;
        warnSink = nullptr;
    }

    //! Restores parsing_in_progress (and leaves expression mode, discarding an expression parsed already) if a C++
    //! exception leaves parseStatement() or parseExpression() (issue #6206)
    /** They make no thread check (the debugger and the REPL evaluate code while threads run) and set the flag in
        internParsePending() without beginParse(); an exception must not leave it set, which would refuse every entry
        to the Program from then on.
    */
    class NonStandardParseFlagHelper {
    public:
        DLLLOCAL NonStandardParseFlagHelper(qore_program_private& pp) : pp(pp), was(pp.parsing_in_progress),
                exceptions(std::uncaught_exceptions()) {
        }

        DLLLOCAL ~NonStandardParseFlagHelper() {
            if (std::uncaught_exceptions() > exceptions) {
                pp.parsing_in_progress = was;
                pp.expression_mode = false;
                pp.warnSink = nullptr;
                // an expression parsed before the exception is not returned
                if (pp.new_expression) {
                    {
                        // expressions are parsed and deleted at run time (qore#6493): fork() waits for the change
                        // (see recordLock())
                        std::lock_guard<std::mutex> el(pp.exp_set_lock);
                        std::lock_guard<std::mutex> rl(pp.threadContainerLock());
                        pp.exp_set.erase(pp.new_expression);
                    }
                    delete pp.new_expression;
                    pp.new_expression = nullptr;
                }
            }
        }

    private:
        qore_program_private& pp;
        bool was;
        int exceptions;
    };

#if 0
    // for REPL support
    // FIXME: first parse rollback needs to be implemented
    DLLLOCAL int parseStatement(const QoreString& str, const QoreString& lstr, ExceptionSink* xsink,
            ExceptionSink* wS = nullptr, int wm = 0, const QoreString* source = nullptr, int offset = 0) {
        assert(xsink);
        if (!str.strlen()) {
            xsink->raiseException("STATEMENT-ERROR", "the statement cannot be empty");
            return -1;
        }

        // ensure code string has correct character set encoding
        TempEncodingHelper tstr(str, QCS_DEFAULT, xsink);
        if (*xsink) {
            return -1;
        }

        // ensure label string has correct character set encoding
        TempEncodingHelper tlstr(lstr, QCS_DEFAULT, xsink);
        if (*xsink) {
            return -1;
        }

        TempEncodingHelper src;
        if (source && !source->empty() && !src.set(source, QCS_DEFAULT, xsink)) {
            return -1;
        }

        return parseStatement(tstr->c_str(), tlstr->c_str(), xsink, wS, wm, source ? src->c_str() : nullptr, offset);
    }

    DLLLOCAL int parseStatement(const char* code, const char* label, ExceptionSink* xsink, ExceptionSink* wS,
            int wm, const char* orig_src = nullptr, int offset = 0) {
        //printd(5, "qore_program_private::parseStatement(%s) pgm: %p po: %lld\n", label, pgm, pwo.parse_options);

        assert(code && code[0]);
        assert(xsink);

        // code that restricted code on the call stack would parse with fewer restrictions than its own (qore#7860)
        if (checkCallerParseRestrictions(xsink)) {
            return -1;
        }
        ProgramRuntimeParseCommitContextHelper pch(xsink, pgm);
        if (*xsink) {
            return -1;
        }

        ParseSinkScope sink_scope(*this);
        NonStandardParseFlagHelper nspfh(*this);
        startParsing(xsink, wS, wm);
        sink_scope.arm();

        // parse text given
        if (!internParsePending(xsink, code, label, orig_src, offset, false)) {
            internParseCommit(false);   // finalize parsing, back out or commit all changes
        } else {
            parsing_in_progress = false;
        }
        addExceptionDiagnostics(xsink);

        parseSink = nullptr;
        warnSink = nullptr;
        return *xsink ? -1 : 0;
    }
#endif

    //! \a has_closure: if not null, set to true if the text of the expression has a closure, a reference
    //! to an lvalue or an operator that stores a value in one (qore#9790)
    DLLLOCAL q_exp_t parseExpression(const QoreString& str, const QoreString& lstr, ExceptionSink* xsink,
            bool* has_closure = nullptr, ExceptionSink* wS = nullptr, int wm = 0, const QoreString* source = nullptr,
            int offset = 0) {
        assert(xsink);
        if (!str.strlen()) {
            xsink->raiseException("EXPRESSION-ERROR", "the expression cannot be empty");
            return nullptr;
        }

        // Decode tagged source to the encoding of the scanner.
        TempEncodingHelper tstr(str, QCS_UTF8, xsink);
        if (*xsink)
            return nullptr;

        // ensure label string has correct character set encoding
        TempEncodingHelper tlstr(lstr, QCS_DEFAULT, xsink);
        if (*xsink)
            return nullptr;

        TempEncodingHelper src;
        if (source && !source->empty() && !src.set(source, QCS_DEFAULT, xsink))
            return nullptr;

        return parseExpression(std::string_view(tstr->c_str(), tstr->size()), tlstr->c_str(), xsink, has_closure, wS, wm,
            source ? src->c_str() : nullptr, offset);
    }

    DLLLOCAL q_exp_t parseExpression(std::string_view code, const char* label, ExceptionSink* xsink, bool* has_closure,
            ExceptionSink* wS, int wm, const char* orig_src = nullptr, int offset = 0) {
        //printd(5, "qore_program_private::parseExpression(%s) pgm: %p po: %lld\n", label, pgm, pwo.parse_options);

        assert(!code.empty());
        assert(xsink);

        // code that restricted code on the call stack would parse with fewer restrictions than its own (qore#7860)
        if (checkCallerParseRestrictions(xsink)) {
            return nullptr;
        }
        // before the parse switches to the Program: the caller stays the caller of the code that runs for it
        QoreCallerSandboxHelper caller_sandbox(pgm, xsink);
        if (*xsink) {
            return nullptr;
        }
        markSandboxedParse();

        ProgramRuntimeParseCommitContextHelper pch(xsink, pgm);
        if (*xsink) {
            return nullptr;
        }

        // the thread owns the parse of the Program now (lockParsing()), so no other thread can begin one: the
        // Program is still being parsed if it has code pending (Program::parsePending() without a commit or a
        // rollback), or if a parse of it was rolled back without PO_ALLOW_REPARSE (it cannot be used then); the
        // expression is refused, as its parse would end the parse state that keeps threads out of the Program, and
        // it could refer to code that a rollback deletes (issue #6353)
        if (parsing_in_progress) {
            xsink->raiseException("EXPRESSION-ERROR", "an expression cannot be created in a Program that has code "
                "pending (commit it with Program::parseCommit() or roll it back with Program::parseRollback() first) "
                "or whose parse was rolled back without PO_ALLOW_REPARSE");
            return nullptr;
        }

        assert(!expression_mode);
        assert(!new_expression);
        expression_mode = true;
        expression_closure = false;

        // the parse state of the Program is the expression's alone, which does not keep threads out of it: the flag
        // is set before the parse sets parsing_in_progress and cleared after it clears it, also with an exception
        // (qore#6518)
        class ExpressionParseOnlyHelper {
        public:
            ExpressionParseOnlyHelper(qore_program_private& pp) : pp(pp) {
                pp.expression_parse_only = true;
            }
            ~ExpressionParseOnlyHelper() {
                // cleared with plock held, after parsing_in_progress: see refusesRuntimeEntry()
                AutoLocker al(pp.plock);
                pp.expression_parse_only = false;
            }
        private:
            qore_program_private& pp;
        } epoh(*this);

        // also if the expression is refused or a C++ exception ends the parse
        struct ExpressionIndexLimitHelper {
            qore_program_private& pp;
            ~ExpressionIndexLimitHelper() {
                pp.limitExpressionIndex();
            }
        } eilh{*this};

        std::string exp_code("return (");
        exp_code.append(code);
        exp_code += ");";

        ParseSinkScope sink_scope(*this);
        NonStandardParseFlagHelper nspfh(*this);
        startParsing(xsink, wS, wm);
        sink_scope.arm();

        // parse text given; the Program had no code pending, so the parse state ends with the expression's parse
        if (!internParsePending(xsink, exp_code, label, orig_src, offset, false)) {
            internParseCommit(false);   // finalize parsing, back out or commit all changes
        } else {
            // the Program had no code pending: what is pending now was added by the failed expression, such as the
            // variables of refused declarations, which are in no namespace (issue #6524); it is rolled back, so that a
            // later parse does not find it and a later commit does not commit it
            RollbackInProgressHelper riph(*this);
            qore_root_ns_private::get(*RootNS)->parseRollback(xsink);
            parsing_in_progress = false;
        }
        addExceptionDiagnostics(xsink);

        parseSink = nullptr;
        warnSink = nullptr;

        expression_mode = false;
        // read while this thread owns the parse of the Program
        if (has_closure) {
            *has_closure = expression_closure;
        }
        q_exp_t rv = new_expression;
        if (new_expression) {
            if (*xsink) {
                {
                    std::lock_guard<std::mutex> el(exp_set_lock);
                    std::lock_guard<std::mutex> rl(threadContainerLock());
                    exp_set.erase(new_expression);
                }
                delete new_expression;
                rv = nullptr;
            }
            new_expression = nullptr;
        }
        return rv;
    }

    //! Auto-enables %modern for a source file unless its extension is exactly '.q' (legacy by design) or the
    //! QORE_OLD_STYLE_DEFAULT environment variable disables the default globally; see should_auto_enable_modern()
    /** @return -1 if %modern cannot be set because a compatibility option that it does not allow is in effect, with a
        \c PARSE-OPTION-ERROR exception raised (issue #5682), 0 if not
    */
    DLLLOCAL int applyModernSourceDefault(const char* filename, ExceptionSink* xsink) {
        if (!should_auto_enable_modern(filename)) {
            return 0;
        }
        {
            // the check and the change are atomic
            std::lock_guard<std::recursive_mutex> lg(pwo.parse_options.writeLock());
            QoreParseOptions current = pwo.parse_options.loadShared();
            if (checkModernSourceDefault(current, filename, xsink, directive_disabled_modern_implied)) {
                return -1;
            }
            QoreParseOptions after = withImplications(current | PO_MODERN);
            directive_disabled_modern_implied &= ~after;
            pwo.parse_options = after;
            noteOwnOptionsChanged();
            syncExecModeWithParseOptions();
        }
        pgm->setWarningMask(QP_WARN_ALL);
        return 0;
    }

    //! Raises a \c PARSE-OPTION-ERROR exception if a source file that is parsed in %modern mode by its extension has
    //! a compatibility option that %modern does not allow in effect (issue #5682)
    /** @return -1 if the exception was raised, 0 if not
    */
    DLLLOCAL static int checkModernSourceDefault(const QoreParseOptions& current, const char* filename,
            ExceptionSink* xsink, const QoreParseOptions& own_disabled = QoreParseOptions());

    /** @param open_path the file opened, if not \a filename, which is the name of the source and the script path: a
        module that is library code is read from the path where it was judged to be, and keeps the name it was found
        by (qore#7319)
    */
    DLLLOCAL void parseFile(const char* filename, ExceptionSink* xsink, ExceptionSink* wS, int wm,
            bool first_except_only = false, const char* open_path = nullptr) {
        QORE_TRACE("QoreProgram::parseFile()");

        printd(5, "QoreProgram::parseFile(%s)\n", filename);

        // code that restricted code on the call stack would parse with fewer restrictions than its own (qore#7860):
        // checked before the file is read
        if (checkCallerParseRestrictions(xsink)) {
            return;
        }

        FILE *fp = nullptr;
        {
            // the file-system policy of the sandbox of the calling code applies to a source that it reads by name:
            // the file read is the file that the policy checked (qore#7518); a module read from a directory of library
            // code (open_path) is read as without a policy
            if (!open_path && q_source_read_policy_applies()) {
                fp = q_open_policy_checked_source(filename, xsink);
                if (!fp && *xsink) {
                    return;
                }
            } else {
                fp = qore_fopen_internal(open_path ? open_path : filename, "r");
            }
        }
        if (!fp) {
            if (!first_except_only || !xsink->isException()) {
                int err = errno;
                // a module file is named in the form for the code that loads the module (qore#7507)
                xsink->raiseErrnoException("PARSE-EXCEPTION", err, "cannot open qore script '%s'",
                    qore_msg_path(filename).c_str());
            }
            return;
        }
        ON_BLOCK_EXIT(fclose, fp);

        // before the parse switches to the Program: the caller stays the caller of the code that runs for it
        QoreCallerSandboxHelper caller_sandbox(pgm, xsink);
        if (*xsink) {
            return;
        }
        // the sandbox of the calling code, resolved before the switch to the Program; attached to the Program when
        // the code is committed (see parse(FILE*))
        QoreParseCreatorSandbox pcs;
        if (getParseCreatorSandbox(pcs, xsink)) {
            return;
        }

        ProgramRuntimeParseCommitContextHelper pch(xsink, pgm);
        if (*xsink)
            return;

        // the parse starts before the Program's parse options, execution mode and script path are changed for the
        // file, so that a parse that is refused (threads are active in a PO_ALLOW_REPARSE Program) changes none of
        // them, and no thread runs the Program's code while they are changed (issue #6206); parse() below is the same
        // parse and does not make the check again (nested).  No handOver(): a file with no code is neither committed
        // nor rolled back, and the guard clears the flag then, unless code is pending: it is committed (qore#9230)
        ParseStartGuard psg(*this);
        if (beginParse(xsink, psg)) {
            return;
        }

        // the Program's parse state is changed with the parse lock held, which pch holds
        only_first_except = first_except_only;
        if (applyModernSourceDefault(filename, xsink)) {
            return;
        }
        setScriptPath(filename);

        parse(fp, filename, xsink, wS, wm, true, &pcs);
    }

    DLLLOCAL void parsePending(const QoreString *str, const QoreString *lstr, ExceptionSink* xsink, ExceptionSink* wS, int wm, const QoreString* source = 0, int offset = 0) {
        assert(!str->empty());
        assert(xsink);

        // Decode tagged source to the encoding of the scanner.
        TempEncodingHelper tstr(str, QCS_UTF8, xsink);
        if (*xsink)
            return;

        // ensure label string has correct character set encoding
        TempEncodingHelper tlstr(lstr, QCS_DEFAULT, xsink);
        if (*xsink)
            return;

        TempEncodingHelper src;
        if (source && !source->empty() && !src.set(source, QCS_DEFAULT, xsink))
            return;

        parsePending(std::string_view(tstr->c_str(), tstr->size()), tlstr->c_str(), xsink, wS, wm,
            source ? src->c_str() : nullptr, offset);
    }

    // called during run time (not during parsing)
    DLLLOCAL void importFunction(ExceptionSink* xsink, QoreFunction *u, const qore_ns_private& oldns, const char* new_name = nullptr, bool inject = false);

    DLLLOCAL void del(ExceptionSink* xsink);

    //! Returns the calling thread's thread-local data in this Program's family with a reference for the caller
    /** @param create if true, the hash is created if the thread has none in the family; if false, nullptr is returned
        in that case

        @param ref if false, no reference is added for the caller (see QoreProgram::getThreadData())

        @return the hash with a reference for the caller (unless \a ref is false), or nullptr if \a create is false
        and the thread has no thread-local data in the family; never nullptr if \a create is true
    */
    DLLLOCAL QoreHashNode* getThreadDataRef(bool create, bool ref = true);

    //! Clears the calling thread's thread-local data in this Program's family; destructors run outside all locks
    DLLLOCAL void clearThreadData(ExceptionSink* xsink);

    //! Registers a thread that is getting thread-local data in the family of this root
    /** Called with the thread's pslock held.

        @return 0 for OK, -1 if the family's thread-local data has been freed for the last time
    */
    DLLLOCAL int registerThreadData(ThreadProgramData* tpd) {
        AutoLocker al(tld_lock);
        if (tld_final) {
            return -1;
        }
        std::lock_guard<std::mutex> cl(threadContainerLock());
        tld_registry.insert(tpd);
        return 0;
    }

    //! Unregisters a thread that has freed its thread-local data in the family of this root
    /** Called with the thread's pslock held.
    */
    DLLLOCAL void unregisterThreadData(ThreadProgramData* tpd) {
        AutoLocker al(tld_lock);
        std::lock_guard<std::mutex> cl(threadContainerLock());
        tld_registry.erase(tpd);
    }

    //! Frees the thread-local data of every thread in the family of this root
    /** Dereferences the hashes outside all locks; repeats until no thread has data in the family, as the
        destructors can save data again.

        @param final if true, no thread can get thread-local data in the family afterwards, and the members of the
        family that are still alive become roots of families of their own
    */
    DLLLOCAL void freeFamilyThreadData(bool final, ExceptionSink* xsink);

    DLLLOCAL void finalizeThreadData(ThreadProgramData* td, SafeDerefHelper& sdh) {
        // delete all local variables for this thread
        AutoLocker al(tlock);
        if (tclear)
            return;

        pgm_data_map_t::iterator i = pgm_data_map.find(td);
        if (i != pgm_data_map.end() && i->second) {
            i->second->finalize(sdh);
        }
    }

    // TODO: xsink should not be necessary; vars should be emptied and finalized in the finalizeThreadData() call
    DLLLOCAL int endThread(ThreadProgramData* td, ExceptionSink* xsink) {
        ThreadLocalProgramData* tlpd = nullptr;

        // delete all local variables for this thread
        {
            AutoLocker al(tlock);
            if (tclear) {
                return -1;
            }

            pgm_data_map_t::iterator i = pgm_data_map.find(td);
            if (i == pgm_data_map.end()) {
                return -1;
            }
            tlpd = i->second;
            std::lock_guard<std::mutex> cl(threadContainerLock());
            pgm_data_map.erase(i);
        }

        // an entry without data was cleared (see clearProgramThreadData())
        if (tlpd) {
            tlpd->del(xsink);
        }
        return 0;
    }

    //! Returns the top-level local variables of the Program in the current thread, as get_local_vars() returns them
    /** Top-level local variables have global scope, and each thread has its own values of them; those inherited from
        a parent Program are not variables of the code of this one
    */
    //! returns the top-level local variables instantiated in the current thread; with \a mark_native, a variable that
    //! AOT-compiled code keeps in native code is given as \c "unavailable", without a value (as by get_local_vars())
    DLLLOCAL QoreHashNode* getTopLevelLocalVars(ExceptionSink* xsink, bool mark_native = false);

    //! Adds the names of the top-level local variables of the Program, which its code can refer to, to a list
    DLLLOCAL void addTopLevelLocalVarNames(QoreListNode& l, std::set<std::string>& names, ExceptionSink* xsink) {
        const LVList* lvl = sb.getLVList();
        if (!lvl) {
            return;
        }
        for (unsigned i = sb.getInheritedLocalVarCount(); i < lvl->size(); ++i) {
            if (names.insert(lvl->lv[i]->getName()).second) {
                l.push(new QoreStringNode(lvl->lv[i]->getName()), xsink);
            }
        }
    }

    DLLLOCAL void doTopLevelInstantiation(ThreadLocalProgramData& tlpd) {
        // the variables are instantiated at the base of the thread's stack of local variables in the Program, where
        // the top-level code finds them; an entry made while a function of the Program runs in the thread (the
        // callbacks of a debugger that a constant's initializer attaches, for example) leaves them for a later entry,
        // as they would be instantiated in the frame of that function and dropped with it (qore#5860)
        if (tlpd.lvstack.getFrameCount() >= 0) {
            return;
        }
        // instantiate top-level vars for this thread
        const LVList* lvl = sb.getLVList();
        if (lvl) {
            // In REPL mode, only instantiate new variables (those not yet instantiated)
            unsigned start = tlpd.inst_count;
            // the count follows each variable: an instantiation that fails is resumed on the next entry, after the
            // variables that were instantiated (issue #6198)
            for (unsigned i = start; i < lvl->size(); ++i) {
#ifdef DEBUG
                if (i > start && qore_dbg_program_entry_fails(QDPES_INSTANTIATION_VAR)) {
                    throw std::bad_alloc();
                }
#endif
                lvl->lv[i]->instantiate(pwo.parse_options);
                tlpd.inst_count = i + 1;
            }
        }

        //printd(5, "qore_program_private::doTopLevelInstantiation() lvl: %p setup %ld local vars pgm: %p\n", lvl, lvl ? lvl->size() : 0, getProgram());

        tlpd.inst = true;
    }

    // returns true if setting for the first time, false if not
    //! instantiates the top-level local variables of the Program for a thread that has entered it before
    /** Called without the lock, as for an entry with the thread's data cached (see
        ThreadProgramData::findModuleProgramData())
    */
    DLLLOCAL void instantiateThreadVarData(ThreadLocalProgramData& tlpd) {
        if (!tlpd.inst) {
            doTopLevelInstantiation(tlpd);
        } else {
            // Catch up on new top-level vars added after the tlpd was first
            // initialized. Two scenarios:
            //  1. REPL mode (PO_ALLOW_REPARSE): new statements may add vars.
            //  2. A runtime context-switch into this program fired before its
            //     parse finished — e.g. a reflection callback during another
            //     module's init creates the tlpd with a partial LVList, and
            //     the remaining top-level vars (like `x` in `%requires Foo;
            //     string x = ...;`) are added to the LVList afterwards.
            //     Without this, those vars never get instantiated and any
            //     later access walks off the lvstack.
            const LVList* lvl = sb.getLVList();
            if (lvl && lvl->size() > tlpd.inst_count) {
                doTopLevelInstantiation(tlpd);
            }
        }
    }

    //! instantiates the top-level local variables of the Program for a thread whose data is cached
    DLLLOCAL static void instantiateThreadVarData(QoreProgram& pgm, ThreadLocalProgramData& tlpd) {
        pgm.priv->instantiateThreadVarData(tlpd);
    }

    //! returns the thread's local data in the Program if the thread has any, or nullptr; never creates it
    /** The caller must keep the data from being cleared while it uses the result: it holds the Program's thread count
        or its parse lock (see findThreadVarDataIfEntered()).  Once the Program's thread data is being cleared, no data
        is returned, also to the thread that clears it (qore#6537)
    */
    DLLLOCAL ThreadLocalProgramData* findThreadVarData(ThreadProgramData* td) {
        AutoLocker al(tlock);
        if (tclear) {
            return nullptr;
        }
        pgm_data_map_t::iterator i = pgm_data_map.find(td);
        return i == pgm_data_map.end() ? nullptr : i->second;
    }

    //! Returns true if the thread has data in the Program, also while the Program is cleared (see setThreadVarData())
    /** For the first entry of a thread that releases values (qore#9751); \a td is the calling thread's Program data
    */
    DLLLOCAL bool hasThreadVarData(ThreadProgramData* td) {
        AutoLocker al(tlock);
        pgm_data_map_t::iterator i = pgm_data_map.find(td);
        return i != pgm_data_map.end() && i->second;
    }

    //! returns the thread's local data in the Program if the thread is in the Program, or nullptr; never creates it
    /** The thread is in the Program if it holds the Program's thread count: its data cannot be cleared then.  A thread
        that is not in the Program gets no data, so that the entry that runs code of the Program is a full entry
        (qore#6537)

        @param td the thread's Program data
        @param tid the current thread's TID
    */
    DLLLOCAL ThreadLocalProgramData* findThreadVarDataIfEntered(ThreadProgramData* td, int tid) {
        {
            AutoLocker al(plock);
            if (tidmap.find(tid) == tidmap.end() && !hasOwnFastEntry(tid)) {
                return nullptr;
            }
        }
        // the thread holds the Program's thread count or a fast entry into it, which only this thread can release
        return findThreadVarData(td);
    }

    DLLLOCAL bool setThreadVarData(ThreadProgramData* td, ThreadLocalProgramData*& new_tlpd, bool run) {
        SafeLocker sl(tlock);
        // wait for data to finished being cleared if applicable
        while (tclear) {
            if (tclear == q_gettid()) {
                // can be called recursively when destructors are run in local variable finalization
                // issue #4299: can be called while tclear is set
                break;
            }
            ++twaiting;
            tcond.wait(tlock);
            --twaiting;
        }

        pgm_data_map_t::iterator i = pgm_data_map.find(td);
        // an entry without data is the clearing thread's, whose data was deleted while the Program is cleared (see
        // clearProgramThreadData()): the thread gets new data, as on a first entry
        if (i == pgm_data_map.end() || !i->second) {
            // issue #4299: can be called while tclear is set; in which case the Program data will be removed safely
            // in normal Program cleanup
            // the data is recorded before it is published: an allocation that fails leaves nothing behind
            // (issue #6198)
#ifdef DEBUG
            if (qore_dbg_program_entry_fails(QDPES_LOCAL_DATA)) {
                throw std::bad_alloc();
            }
#endif
            std::unique_ptr<ThreadLocalProgramData> tlpd(new ThreadLocalProgramData(pgm));

            printd(5, "qore_program_private::setThreadVarData() (first) this: %p pgm: %p td: %p run: %s inst: %s\n", this, pgm, td, run ? "true" : "false", tlpd->inst ? "true" : "false");

            {
                std::lock_guard<std::mutex> cl(threadContainerLock());
                if (i == pgm_data_map.end()) {
                    pgm_data_map.append(pgm_data_map_t::value_type(td, tlpd.get()));
                } else {
                    i->second = tlpd.get();
                }
            }
            new_tlpd = tlpd.release();

            sl.unlock();

            if (run) {
                printd(5, "qore_program_private::setThreadVarData() (first) this: %p pgm: %p td: %p\n", this, pgm, td);
                doTopLevelInstantiation(*new_tlpd);
            }

            return true;
        }

        ThreadLocalProgramData* tlpd = i->second;
        new_tlpd = tlpd;

        sl.unlock();

        printd(5, "qore_program_private::setThreadVarData() (not first) this: %p pgm: %p td: %p run: %s inst: %s\n", this, pgm, td, run ? "true" : "false", tlpd->inst ? "true" : "false");

        if (run) {
            instantiateThreadVarData(*tlpd);
        }

        return false;
    }

    DLLLOCAL const AbstractQoreZoneInfo* currentTZ(ThreadProgramData* tpd = get_thread_program_data()) const {
        AutoLocker al(tlock);
        pgm_data_map_t::const_iterator i = pgm_data_map.find(tpd);
        if (i != pgm_data_map.end() && i->second && i->second->tz_set)
            return i->second->tz;
        return TZ.load(std::memory_order_acquire);
    }

    DLLLOCAL void setTZ(const AbstractQoreZoneInfo* n_TZ) {
        TZ.store(n_TZ, std::memory_order_release);
    }

    DLLLOCAL void exportFunction(ExceptionSink* xsink, qore_program_private* p, const char* name, const char* new_name = nullptr, bool inject = false) {
        if (this == p) {
            xsink->raiseException("FUNCTION-IMPORT-ERROR", "cannot import a function from the same Program object");
            return;
        }

        if (inject && !(p->pwo.parse_options & PO_ALLOW_INJECTION)) {
            xsink->raiseException("FUNCTION-IMPORT-ERROR", "cannot import function \"%s\" in a Program object without PO_ALLOW_INJECTION set", name);
            return;
        }

        const QoreFunction* u;
        const qore_ns_private* ns = nullptr;

        {
            ProgramRuntimeParseAccessHelper rah(xsink, pgm);
            if (*xsink)
                return;
            u = qore_root_ns_private::runtimeFindFunction(*RootNS, name, ns);
        }

        if (!u)
            xsink->raiseException("PROGRAM-IMPORTFUNCTION-NO-FUNCTION", "function '%s' does not exist in the current program scope", name);
        else {
            assert(ns);
            p->importFunction(xsink, const_cast<QoreFunction*>(u), *ns, new_name, inject);
        }
    }

    DLLLOCAL bool parseExceptionRaised() const {
        assert(parseSink);
        return *parseSink;
    }

    DLLLOCAL void disableParseOptionsIntern(const QoreParseOptions& po) {
        // the execution mode follows the options; another change must not come between them
        std::lock_guard<std::recursive_mutex> lg(pwo.parse_options.writeLock());
        directive_compat &= ~po;
        storeOwnParseOptions(withImplications(pwo.parse_options.loadShared() & ~po));
        noteOwnOptionsChanged();
        syncExecModeWithParseOptions();
    }

    DLLLOCAL static int raiseLockedOptions(const QoreParseOptions& requested, ExceptionSink* xsink);

    //! Rejects user requests to set or clear an option owned by the runtime.
    DLLLOCAL static bool checkSystemParseOptions(const QoreParseOptions& po, ExceptionSink* xsink) {
        if (!(po & PO_SYSTEM_OPS)) {
            return false;
        }
        static_assert(PO_SYSTEM_OPS == PO_IN_MODULE, "name each system option in the diagnostic");
        xsink->raiseException("PROGRAM-OPTION-ERROR", "only the system may set or clear PO_IN_MODULE");
        return true;
    }

    DLLLOCAL int setParseOptions(const QoreParseOptions& po, ExceptionSink* xsink) {
        assert(xsink);
        if (checkSystemParseOptions(po, xsink)) {
            return -1;
        }
        // empties the process-information variables if the change restricts external information, after the lock
        ProcessInfoRestrictionGuard pirg(*this, xsink);
        // the checks and the change are atomic: the write lock of the options is held throughout (#6078), and
        // po_mutex only inside it (isLocked(), changeIfNotLocked()), so that no exception is raised under po_mutex
        std::lock_guard<std::recursive_mutex> lg(pwo.parse_options.writeLock());
        // the check and the change are one step with respect to lockOptions() (changeIfNotLocked()); the exceptions
        // are raised without po_mutex, as raising one takes other locks (the Programs on the call stack)
        if (isLocked(po, true)) {
            return raiseLockedOptions(po, xsink);
        }
        // a change for the whole Program is checked against the Program's own options, not against the scoped
        // options of a parse in progress, which it does not change (issue #6207)
        QoreParseOptions current = pwo.parse_options.loadShared();
        if (checkModernConflict(current, po, true, "Program::setParseOptions()", xsink,
                directive_disabled_modern_implied)) {
            return -1;
        }
        if ((po & PO_ALLOW_REPARSE) && !(current & PO_ALLOW_REPARSE)
                && checkReparseOptionChange("Program::setParseOptions()", xsink)) {
            return -1;
        }
        // a change of the Program's own options, also when the calling thread parses code of the Program with
        // scoped options (a file with %push-parse-options, a module header: code that runs in the parse, such as the
        // initialization of a module that the code requires): the frame's code sees it, except for the options that
        // the frame sets or disables itself, and it outlives the frame, as a change made by another thread
        // (qore#8080)
        SharedParseOptionsWrite spw;
        if (changeIfNotLocked(po, true)) {
            return raiseLockedOptions(po, xsink);
        }
        return 0;
    }

    //! Applies the parse options that the interpreter gives a source file by its name
    /** @return 1 if %modern was enabled, 0 if the file keeps the parse options, -1 if an exception was raised

        @see should_auto_enable_modern()
    */
    DLLLOCAL int applySourceDefaults(const char* filename, ExceptionSink* xsink) {
        if (!should_auto_enable_modern(filename)) {
            return 0;
        }
        if (setParseOptions(PO_MODERN, xsink)) {
            return -1;
        }
        pgm->setWarningMask(QP_WARN_ALL);
        return 1;
    }

    DLLLOCAL int disableParseOptions(const QoreParseOptions& po, ExceptionSink* xsink) {
        assert(xsink);
        if (checkSystemParseOptions(po, xsink)) {
            return -1;
        }
        // the checks and the change are atomic: the write lock of the options is held throughout (#6078), and
        // po_mutex only inside it (isLocked(), changeIfNotLocked()), so that no exception is raised under po_mutex
        std::lock_guard<std::recursive_mutex> lg(pwo.parse_options.writeLock());
        // only raise the exception if parse options are locked and the option is not a "free option"; disabling a
        // positive option is more restrictive and is allowed, disabling a restriction is not; as setParseOptions()
        if (isLocked(po, false)) {
            return raiseLockedOptions(po, xsink);
        }
        // checked against the Program's own options, as setParseOptions()
        QoreParseOptions current = pwo.parse_options.loadShared();
        if (checkModernConflict(current, po, false, "Program::disableParseOptions()", xsink)) {
            return -1;
        }
        if ((po & PO_ALLOW_REPARSE) && (current & PO_ALLOW_REPARSE)
                && checkReparseOptionChange("Program::disableParseOptions()", xsink)) {
            return -1;
        }
        // a change of the Program's own options, also when the calling thread parses code of the Program with
        // scoped options (a file with %push-parse-options, a module header: code that runs in the parse, such as the
        // initialization of a module that the code requires): the frame's code sees it, except for the options that
        // the frame sets or disables itself, and it outlives the frame, as a change made by another thread
        // (qore#8080)
        SharedParseOptionsWrite spw;
        if (changeIfNotLocked(po, false)) {
            return raiseLockedOptions(po, xsink);
        }
        return 0;
    }

    //! Raises an exception if PO_ALLOW_REPARSE cannot be changed now; the write lock of the options must be held
    /** The parse of a Program with PO_ALLOW_REPARSE marks it as in progress in beginParse(), and the rollback of a
        failed parse clears the mark only with it, so it is not changed while code is parsed or pending; beginParse()
        reads it and sets the mark with the write lock of the options held (issue #6206), so that the check and the
        change of the caller, which holds it as well, are one step with respect to the start of a parse; the exception
        is raised without po_mutex.  The parse directive \%allow-reparse and the C++ API
        QoreProgram::parseSetParseOptions() / parseDisableParseOptions() change options as part of a parse, by the
        parsing thread or trusted native code, and are not checked: setting it then makes the rollback clear the mark
        as well, and native code that clears it during its own parse must not do so
    */
    DLLLOCAL int checkReparseOptionChange(const char* what, ExceptionSink* xsink) {
        if (parsing_in_progress) {
            xsink->raiseException("PROGRAM-ERROR", "%s: PO_ALLOW_REPARSE cannot be changed while the Program is being "
                "parsed or has code pending", what);
            return -1;
        }
        return 0;
    }

    DLLLOCAL int replaceParseOptions(const QoreParseOptions& po, ExceptionSink* xsink) {
        assert(xsink);
        if (!(getProgram()->priv->pwo.parse_options & PO_NO_CHILD_PO_RESTRICTIONS)) {
            xsink->raiseException("OPTION-ERROR", "the calling Program does not have the PO_NO_CHILD_PO_RESTRICTIONS option set, and therefore cannot call Program::replaceParseOptions()");
            return -1;
        }

        // the options given must be consistent: %modern with no compatibility option that changes the meaning of code
        if (checkModernConflict(QoreParseOptions(), po, true, "Program::replaceParseOptions()", xsink)) {
            return -1;
        }
        // a Program whose parse options are locked (a child that inherited its parent's restrictions, or a Program
        // locked with Program::lockOptions()) keeps them: the options that the replacement removes and adds are
        // checked as Program::disableParseOptions() and Program::setParseOptions() check them; the check and the
        // change are one step with respect to lockOptions(), and the exception is raised without po_mutex
        QoreParseOptions changed;
        bool refused;
        // empties the process-information variables if the change restricts external information, after the lock
        ProcessInfoRestrictionGuard pirg(*this, xsink);
        {
            // the write lock before po_mutex (see po_mutex)
            std::lock_guard<std::recursive_mutex> lg(pwo.parse_options.writeLock());
            // the options that the replacement replaces are the Program's own (issue #6207)
            QoreParseOptions current = pwo.parse_options.loadShared();
            changed = current ^ po;
            if (checkSystemParseOptions(changed, xsink)) {
                return -1;
            }
            if (static_cast<bool>(po & PO_ALLOW_REPARSE) != static_cast<bool>(current & PO_ALLOW_REPARSE)
                    && checkReparseOptionChange("Program::replaceParseOptions()", xsink)) {
                return -1;
            }
            std::lock_guard<std::mutex> po_guard(po_mutex);
            // (also the options that a Program locked for the DEBUGGER domain cannot set, qore#8782)
            refused = (po_locked || po_debugger_locked.load(std::memory_order_relaxed))
                && (checkDisableParseOptions(current & ~po) || checkSetParseOptions(po & ~current));
            if (!refused) {
                //printd(5, "qore_program_private::replaceParseOptions() this: %p pgm: %p replacing po: %lld with po: %lld\n", this, pgm, pwo.parse_options, po);
                // a change of the Program's own options, also during a parse with scoped options (see
                // setParseOptions(); qore#8080)
                SharedParseOptionsWrite spw;
                replaceParseOptionsIntern(po);
            }
        }
        if (refused) {
            return raiseLockedOptions(changed, xsink);
        }
        return 0;
    }

    //! a parse directive, or native code during a parse (QoreProgram::parseSetParseOptions()), sets options
    /** In a file with %push-parse-options and in a module header, the change is made in the scoped options of the
        file or header, which end with it, and which only the parsing thread sees (issue #6207); otherwise it changes
        the Program's own options.  The checks are made against the options in effect for the parse.

        @param directive true for a parse directive of the code: a %modern directive resets the compatibility options
        that the host application set through the API, and the compatibility options that a directive sets are the
        code's own (issue #6382); native code changes the options as the API does
    */
    DLLLOCAL int parseSetParseOptions(const QoreProgramLocation* loc, const QoreParseOptions& po,
            bool directive = false) {
        return parseChangeParseOptions(loc, po, true, directive);
    }

    //! a parse directive, or native code during a parse, disables options; see parseSetParseOptions()
    DLLLOCAL int parseDisableParseOptions(const QoreProgramLocation* loc, const QoreParseOptions& po,
            bool directive = false) {
        return parseChangeParseOptions(loc, po, false, directive);
    }

    DLLLOCAL int parseChangeParseOptions(const QoreProgramLocation* loc, const QoreParseOptions& po, bool set,
            bool directive) {
        // the scoped options that the directive changes, if any
        ParseOptionsOverlayFrame* frame = q_parse_overlay_find_delta(&pwo.parse_options);
        // empties the process-information variables if a change of the Program's own options restricts external
        // information, after the lock; the exceptions of the release of the old values are those of the parse
        ProcessInfoRestrictionGuard pirg(*this, parseSink);
        {
            // the checks and the change are atomic: the write lock of the options is held throughout (#6078), and
            // po_mutex only inside it (isLocked(), changeIfNotLocked()), so that no exception is raised under
            // po_mutex
            std::lock_guard<std::recursive_mutex> lg(pwo.parse_options.writeLock());
            // as setParseOptions() / disableParseOptions(); the parse errors are raised without po_mutex, as raising
            // one takes other locks
            if (isLocked(po, set, frame)) {
                parse_error(*loc, "parse options have been locked on this program object");
                return -1;
            }
            // %modern resets the compatibility options that the host application set through the API (issue #6382)
            QoreParseOptions reset = set && directive ? getModernResetOptions(po, frame) : QoreParseOptions();
            QoreParseOptions own_disabled = directive_disabled_modern_implied;
            if (frame) {
                own_disabled = (own_disabled & ~frame->add) | frame->directive_disabled_modern_implied;
            }
            if (parseCheckModernConflict(loc, po, set, reset, own_disabled)) {
                return -1;
            }
            if (changeIfNotLocked(po, set, frame, reset, directive)) {
                parse_error(*loc, "parse options have been locked on this program object");
                return -1;
            }
        }
#ifdef DEBUG
        if (frame && frame->kind == ParseOptionsOverlayFrame::PUSHED_FILE) {
            qore_dbg_parse_scope_begin(pgm, "push");
        } else if (!frame) {
            // a directive has changed the Program's own options
            qore_dbg_parse_scope_begin(pgm, "directive");
        }
#endif
        // a restriction of locale control after the header of a module applies in every load of it (qore#6352), as
        // does the restriction of any domain after it, also for the modules requested then (qore#6351)
        if (set) {
            if (module_header_closed) {
                if (po & PO_NO_LOCALE_CONTROL) {
                    locale_control_restricted_after_header = true;
                }
                dom_restricted_after_header |= static_cast<int64>(po.getLo());
            }
            dom_restricted_by_code |= static_cast<int64>(po.getLo());
        }
        return 0;
    }

    //! returns the compatibility options that a parse directive that sets \a po resets (issue #6382)
    /** A compatibility option that %modern does not allow and that the host application set through the API (when the
        Program was created, with Program::setParseOptions() from any thread before or during the parse, on the
        command line) is a default for legacy code: a %modern directive resets it, so that the code has the
        semantics of %modern.  An option that a parse directive set and that is still in effect is the code's own, and
        so is an option that was in effect when the options were locked (QoreProgram::lockOptions()): %modern is
        refused then (parseCheckModernConflict()), as it is with a directive that sets a compatibility option itself.
        The write lock of the options must be held.

        @param po the options that the directive sets
        @param frame the scoped options that the directive changes, if any

        @return the options to reset, or no options if none can or must be reset
    */
    DLLLOCAL QoreParseOptions getModernResetOptions(const QoreParseOptions& po,
            const ParseOptionsOverlayFrame* frame) {
        // only %modern itself resets them: a directive that completes %modern with options that the host application
        // set is refused, as the code did not ask for %modern
        if (!isModern(po) || (po & modernIncompatibleOptions())) {
            return QoreParseOptions();
        }
        QoreParseOptions current = pwo.parse_options.load();
        QoreParseOptions conflict = current & modernIncompatibleOptions();
        if (!conflict) {
            return QoreParseOptions();
        }
        QoreParseOptions own = directive_compat;
        if (frame) {
            own |= frame->directive_compat;
        }
        if (conflict & own) {
            return QoreParseOptions();
        }
        std::lock_guard<std::mutex> po_guard(po_mutex);
        if ((conflict & locked_compat) || checkDisableParseOptions(conflict)) {
            return QoreParseOptions();
        }
        return conflict;
    }

    //! returns true if setting (\a set) or disabling \a po is refused by the lock of the parse options
    DLLLOCAL bool isLocked(const QoreParseOptions& po, bool set, const ParseOptionsOverlayFrame* frame = nullptr) {
        // the write lock before po_mutex (see po_mutex); the callers hold it already
        std::lock_guard<std::recursive_mutex> lg(pwo.parse_options.writeLock());
        QoreParseOptions current = frame ? frame->view(pwo.parse_options.loadShared()) : pwo.parse_options.loadShared();
        std::lock_guard<std::mutex> po_guard(po_mutex);
        return lockRefuses(po, set, current);
    }

    //! sets (\a set) or disables \a po unless the lock of the parse options refuses it; returns true if refused
    /** The check is made again with the change, as the options may have been locked since isLocked(); po_mutex is
        held only here, and nothing done under it takes another lock

        @param frame the scoped options of the current thread that the change is made in (a file with
        %push-parse-options or a module header), or nullptr to change the Program's own options
        @param reset the compatibility options that %modern resets with the change (see getModernResetOptions())
        @param directive true if a parse directive makes the change
    */
    DLLLOCAL bool changeIfNotLocked(const QoreParseOptions& po, bool set, ParseOptionsOverlayFrame* frame = nullptr,
            const QoreParseOptions& reset = QoreParseOptions(), bool directive = false) {
        // the write lock before po_mutex (see po_mutex); the callers hold it already
        std::lock_guard<std::recursive_mutex> lg(pwo.parse_options.writeLock());
        std::lock_guard<std::mutex> po_guard(po_mutex);
        if (set ? checkSetParseOptions(po) : checkDisableParseOptions(po)) {
            // the options in effect: a change that leaves them as they are is accepted, but nothing is recorded for
            // it, neither in the frame (its overlay would keep the options in the frame if the Program's own options
            // change while it is in effect) nor as options that the code set itself (qore#8070); a module of
            // restricted code is refused a capability also then (qore#7860)
            QoreParseOptions current = frame ? frame->view(pwo.parse_options.loadShared())
                : pwo.parse_options.loadShared();
            return lockRefusesChange(po, set, current, reset);
        }
        if (frame) {
            // the restrictions that the parsing thread's scoped options get are noted before they are applied (see
            // qore_program_restrictions_seen; qore#8023)
            QoreParseOptions before = frame->view(pwo.parse_options.loadShared());
            QoreParseOptions after = withImplications(set ? ((before & ~reset) | po) : (before & ~po));
            qore_note_program_parse_options(after);
            frame->applyChange(before, after, po, set);
            if (!set) {
                frame->directive_compat &= ~po;
                if (directive) {
                    frame->directive_disabled_modern_implied |= po & modernImpliedOptions();
                }
            } else {
                frame->directive_disabled_modern_implied &= ~after;
                if (directive) {
                    frame->directive_compat |= po & modernIncompatibleOptions();
                }
            }
            return false;
        }
        if (set) {
            setParseOptionsIntern(po, reset);
            if (directive) {
                directive_compat |= po & modernIncompatibleOptions();
            }
        } else {
            disableParseOptionsIntern(po);
            if (directive) {
                directive_disabled_modern_implied |= po & modernImpliedOptions();
            }
        }
        return false;
    }

    DLLLOCAL void parseSetTimeZone(const char* zone) {
        // check PO_NO_LOCALE_CONTROL
        ExceptionSink xsink;
        if (pwo.parse_options & PO_NO_LOCALE_CONTROL) {
            // after the header of a module that declares the locale control domain, which was not applied, as the
            // module is not loaded as library code (as when qcc compiles it), the restriction in effect at the header
            // is removed in a load as library code, unless the module's code restricts locale control again after
            // the header: an AOT image records the directive for such a load (qore#6352); the zone is checked as in
            // that load
            if (module_header_closed && (module_own_dom & QDOM_LOCALE_CONTROL)
                    && !(module_trusted_dom.load(std::memory_order_acquire) & QDOM_LOCALE_CONTROL)
                    && !locale_control_restricted_after_header) {
                findTimeZoneDirectiveZone(zone, &xsink);
                if (xsink) {
                    mergeParseException(xsink);
                    return;
                }
                time_zone_directive = zone;
                time_zone_after_module_header = true;
                time_zone_trusted_only = true;
            }
            mergeParseException(xsink);
            return;
        }

        if (setTimeZoneDirective(zone, &xsink)) {
            mergeParseException(xsink);
            return;
        }
        // an AOT image records where the directive is, as its loader checks it against the restrictions in effect
        // there (qore#6270)
        time_zone_after_module_header = module_header_closed;
        time_zone_trusted_only = false;
    }

    //! returns the zone that the %set-time-zone directive with the given argument names in this Program
    /** A UTC offset, a region, or a zoneinfo file path.  A path is refused in a restricted Program (one that a
        sandbox governs or whose parse options restrict a functional domain, unless it is the host Program), which can
        load regions only; the directive is processed while the Program is parsed, when the code that runs is the
        caller of the parse, so the Program's own restrictions decide; otherwise the path is loaded subject to the
        restrictions of that caller.

        @param zone the argument of the directive
        @param xsink for the exception if the zone cannot be found or created or the path is refused

        @return the zone; nullptr for UTC or if an exception was raised
    */
    DLLLOCAL static void raiseDirectivePathError(ExceptionSink* xsink) {
        xsink->raiseException("ILLEGAL-FILESYSTEM-ACCESS", "the %%set-time-zone directive cannot name a zoneinfo file "
            "path in a restricted Program that no sandbox with a time zone path budget governs; such code can load "
            "time zone regions only");
    }

    DLLLOCAL const AbstractQoreZoneInfo* findTimeZoneDirectiveZone(const char* zone, ExceptionSink* xsink) {
        if (*zone == '-' || *zone == '+') {
            return QTZM.findCreateOffsetZone(zone, xsink);
        }
        if (*zone && QoreTimeZoneManager::isPathName(zone)) {
            if (pwo.parse_options & PO_NO_FILESYSTEM) {
                raiseDirectivePathError(xsink);
                return nullptr;
            }
            // the sandboxes of the Program (its own, that of its creator and that of the code that adds the code
            // being parsed) and of the code that parses it decide and are charged, not only the caller of the parse
            // (qore#7566)
            std::vector<QoreSandboxManager*> managers;
            // the capacity is reserved before any reference is taken, so that no reference leaks
            managers.reserve(4);
            ON_BLOCK_EXIT([&managers] () {
                for (QoreSandboxManager* sm : managers) {
                    sm->deref(nullptr);
                }
            });
            {
                QoreSandboxManager* own = nullptr;
                QoreSandboxManager* creator = nullptr;
                getSandboxManagerRefs(own, creator);
                if (own) {
                    managers.push_back(own);
                }
                if (creator) {
                    managers.push_back(creator);
                }
                if (pending_creator_sandbox) {
                    pending_creator_sandbox->ref();
                    managers.push_back(pending_creator_sandbox);
                }
                if (QoreSandboxManager* parser = qore_caller_sandbox_ref()) {
                    managers.push_back(parser);
                }
            }
            if (!managers.empty()) {
                return QTZM.findLoadSandboxDirectivePath(zone, managers, xsink);
            }
            // a Program restricted only by its parse options loads regions only
            if (QoreTimeZoneManager::programRestricted(pgm)) {
                raiseDirectivePathError(xsink);
                return nullptr;
            }
            return QTZM.findLoadRegionFromPath(zone, xsink, pgm);
        }
        // the zone is charged to the limits of this Program, not of the code that parses it
        return QTZM.findLoadRegionForProgram(zone, pgm, xsink);
    }

    //! sets the time zone of the Program as the %set-time-zone directive with the given argument does
    /** @param zone a region name or a UTC offset (starting with \c + or \c -)
        @param xsink for the exception if the zone cannot be found or created

        @return 0 for OK, -1 if an exception was raised (the time zone is unchanged)

        Also used by the AOT loader for the directive recorded in an AOT image (qore#6270)
    */
    DLLLOCAL int setTimeZoneDirective(const char* zone, ExceptionSink* xsink) {
        const AbstractQoreZoneInfo *tz = findTimeZoneDirectiveZone(zone, xsink);
        if (*xsink) {
            assert(!tz);
            return -1;
        }
        // note that tz may be NULL in case the offset is UTC (ie 0)
        assert(tz || ((*zone == '-' || *zone == '+')));

        TZ.store(tz, std::memory_order_release);
        time_zone_directive = zone;
        return 0;
    }

    DLLLOCAL void makeParseException(const QoreProgramLocation& loc, const char* err, QoreStringNode* desc,
            const QoreDiagnosticMetadata* metadata = nullptr) {
        QORE_TRACE("QoreProgram::makeParseException()");

        if (collect_diagnostics) {
            diagnostics.push_back(QoreDiagnostic(true, err, -1, loc, desc->c_str(), metadata));
        }

        QoreStringNodeHolder d(desc);
        if (!requires_exception) {
            ExceptionSink* sink = parseSink ? parseSink : pendingParseSink;
            if (!sink) {
                pendingParseSink = new ExceptionSink;
                sink = pendingParseSink;
            }
            // an error is skipped only if the sink that decides on the commit of this parse has an exception already;
            // an error of an earlier parse does not count (see internParseCommit())
            if (only_first_except && sink->isException()) {
                ++exceptions_skipped;
            } else {
                QoreException *ne = new ParseException(loc, err, d.release());
                if (collect_diagnostics) {
                    markDiagnostic(*ne);
                }
                qore_exception_sink_ops(sink).raiseException(ne);
            }
        }
    }

    DLLLOCAL void parseException(const QoreProgramLocation& loc, const char* fmt, ...) {
        //printd(5, "qore_program_private::parseException(\"%s\", ...) called\n", fmt);

        // ignore if a "requires" exception has been raised
        if (requires_exception)
            return;

        QoreStringNode* desc = new QoreStringNode;
        while (true) {
            va_list args;
            va_start(args, fmt);
            int rc = desc->vsprintf(fmt, args);
            va_end(args);
            if (!rc)
                break;
        }
        makeParseException(loc, "PARSE-EXCEPTION", desc);
    }

    // internal method - does not bother with the parse lock
    // returns true if the define already existed
    //! @param old if not null, takes the value replaced, which the caller releases (without plock; see
    //! runTimeDefine()), otherwise it is released here
    DLLLOCAL bool setDefine(const char* name, QoreValue v, ExceptionSink* xsink, ValueHolder* old = nullptr) {
        dmap_t::iterator i = dmap.find(name);
        if (i != dmap.end()) {
            QoreValue prev;
            {
                // defines change at run time (Program::define()): fork() waits for the change (see recordLock()); the
                // value replaced leaves the record before it is released
                std::lock_guard<std::mutex> rl(threadContainerLock());
                prev = i->second;
                i->second = v;
            }
            if (old) {
                *old = prev;
            } else {
                prev.discard(xsink);
            }
            return true;
        }

        std::lock_guard<std::mutex> rl(threadContainerLock());
        dmap[name] = v;
        return false;
    }

    DLLLOCAL bool buildSourceParseDefineRecord(const QoreProgramLocation* loc, const char* name, QoreValue val,
            source_parse_define_t& rec) {
        if (!loc || !name || !*name) {
            return false;
        }
        const char* file = loc->getFile();
        if (!file || !*file || *file == '<') {
            return false;
        }

        rec.source_file = file;
        rec.define = name;
        if (val.isNothing()) {
            return true;
        }

        ExceptionSink xsink;
        QoreString str(QCS_UTF8);
        if (val.getAsString(str, FMT_NORMAL, &xsink) || xsink) {
            xsink.clear();
            return false;
        }
        rec.define += '=';
        rec.define += str.c_str();
        return true;
    }

    DLLLOCAL void recordSourceParseDefine(const QoreProgramLocation* loc, const char* name, QoreValue val) {
        source_parse_define_t rec;
        if (buildSourceParseDefineRecord(loc, name, val, rec)) {
            source_parse_defines.push_back(std::move(rec));
        }
    }

    DLLLOCAL const std::vector<source_parse_define_t>& getSourceParseDefineRecords() const {
        return source_parse_defines;
    }

    DLLLOCAL bool buildSourceParseTypeImportRecord(const QoreProgramLocation* loc, const char* qore_path,
            const char* type_path, bool hashdecl, bool or_nothing, source_parse_type_import_t& rec) {
        if (!loc || !qore_path || !*qore_path || !type_path || !*type_path) {
            return false;
        }
        const char* file = loc->getFile();
        if (!file || !*file || *file == '<') {
            return false;
        }

        rec.source_file = file;
        rec.qore_path = qore_path;
        rec.type_path = type_path;
        rec.hashdecl = hashdecl;
        rec.or_nothing = or_nothing;
        return true;
    }

    DLLLOCAL void recordSourceParseTypeImport(const QoreProgramLocation* loc, const char* qore_path,
            const char* type_path, bool hashdecl, bool or_nothing) {
        source_parse_type_import_t rec;
        if (buildSourceParseTypeImportRecord(loc, qore_path, type_path, hashdecl, or_nothing, rec)) {
            source_parse_type_imports.push_back(std::move(rec));
        }
    }

    DLLLOCAL const std::vector<source_parse_type_import_t>& getSourceParseTypeImportRecords() const {
        return source_parse_type_imports;
    }

    DLLLOCAL void recordSourceParseConstantImport(const QoreProgramLocation* loc, const char* qore_path,
            const ConstantEntry* entry, bool class_constant) {
        if (!loc || !qore_path || !*qore_path || !entry) {
            return;
        }
        const char* file = loc->getFile();
        if (!file || !*file || *file == '<') {
            return;
        }
        // one record per constant and consuming source file
        if (!source_parse_constant_import_keys.insert({entry, file}).second) {
            return;
        }
        source_parse_constant_imports.push_back({file, qore_path, entry, class_constant});
    }

    DLLLOCAL const std::vector<source_parse_constant_import_t>& getSourceParseConstantImportRecords() const {
        return source_parse_constant_imports;
    }

    DLLLOCAL bool buildSourceParseFunctionImportRecord(const QoreProgramLocation* loc, const char* qore_path,
            source_parse_call_import_kind_t kind, const char* provider_source_file,
            source_parse_function_import_t& rec) {
        if (!loc || !qore_path || !*qore_path) {
            return false;
        }
        const char* file = loc->getFile();
        if (!file || !*file || *file == '<') {
            return false;
        }

        rec.source_file = file;
        rec.qore_path = qore_path;
        if (provider_source_file) {
            rec.provider_source_file = provider_source_file;
        }
        rec.kind = kind;
        return true;
    }

    DLLLOCAL void recordSourceParseFunctionImport(const QoreProgramLocation* loc, const char* qore_path,
            const char* provider_source_file = nullptr) {
        source_parse_function_import_t rec;
        if (buildSourceParseFunctionImportRecord(loc, qore_path,
                source_parse_call_import_kind_t::Function, provider_source_file, rec)) {
            source_parse_function_imports.push_back(std::move(rec));
        }
    }

    DLLLOCAL void recordSourceParseMethodImport(const QoreProgramLocation* loc, const char* qore_path,
            const char* provider_source_file = nullptr) {
        source_parse_function_import_t rec;
        if (buildSourceParseFunctionImportRecord(loc, qore_path,
                source_parse_call_import_kind_t::Method, provider_source_file, rec)) {
            source_parse_function_imports.push_back(std::move(rec));
        }
    }

    DLLLOCAL const std::vector<source_parse_function_import_t>& getSourceParseFunctionImportRecords() const {
        return source_parse_function_imports;
    }

    // internal method - does not bother with the parse lock
    DLLLOCAL const QoreValue getDefine(const char* name, bool& is_defined) {
        dmap_t::iterator i = dmap.find(name);
        if (i != dmap.end()) {
            is_defined = true;
            return i->second;
        }
        is_defined = false;
        return QoreValue();
    }

    DLLLOCAL QoreValue runTimeGetDefine(const char* name, bool& is_defined) {
        AutoLocker al(plock);
        return getDefine(name, is_defined).refSelf();
    }

    DLLLOCAL QoreHashNode* runTimeGetAllDefines();

    // internal method - does not bother with the parse lock
    // returns true if the define existed
    //! @param old if not null, takes the value removed, which the caller releases (without plock; see
    //! runTimeUnDefine()), otherwise it is released here
    DLLLOCAL bool unDefine(const char* name, ExceptionSink* xsink, ValueHolder* old = nullptr) {
        dmap_t::iterator i = dmap.find(name);
        if (i != dmap.end()) {
            QoreValue prev;
            {
                // see setDefine()
                std::lock_guard<std::mutex> rl(threadContainerLock());
                prev = i->second;
                dmap.erase(i);
                source_defines.erase(name);
            }
            if (old) {
                *old = prev;
            } else {
                prev.discard(xsink);
            }
            return true;
        }
        return false;
    }

    DLLLOCAL bool parseUnDefine(const char* name) {
        PreParseHelper pph(this);
        return unDefine(name, parseSink);
    }

    DLLLOCAL bool runTimeUnDefine(const char* name, ExceptionSink* xsink) {
        // the value is released after plock: its destructor can run code that changes the Program's parse options,
        // whose write lock beginParse() takes before plock (issue #6206)
        ValueHolder old(xsink);
        AutoLocker al(plock);
        return unDefine(name, xsink, &old);
    }

    // internal method - does not bother with the parse lock
    DLLLOCAL bool isDefined(const char* name) {
        dmap_t::iterator i = dmap.find(name);
        return i == dmap.end() ? false : true;
    }

    DLLLOCAL bool runTimeIsDefined(const char* name) {
        AutoLocker al(plock);
        return isDefined(name);
    }

    DLLLOCAL int checkDefine(const QoreProgramLocation* loc, const char* str, ExceptionSink* xsink) {
        const char* p = str;
        if (!qore_isalpha(*p)) {
            xsink->raiseException(*loc, "PARSE-EXCEPTION", 0, "illegal define variable '%s'; does not begin with an alphabetic character", p);
            return -1;
        }

        while (*(++p)) {
            unsigned char c = static_cast<unsigned char>(*p);
            if (!qore_isalnum(c) && c != '_') {
                if (c < 0x80 && qore_isprint(c)) {
                    xsink->raiseException(*loc, "PARSE-EXCEPTION", 0,
                        "illegal character '%c' in define variable '%s'", c, str);
                } else {
                    xsink->raiseException(*loc, "PARSE-EXCEPTION", 0,
                        "illegal byte 0x%02x in define variable '%s'", static_cast<unsigned>(c), str);
                }
                return -1;
            }
        }

        return 0;
    }

    //! a define set by the Program's host, or, with \a source, defined in its source
    DLLLOCAL void parseDefine(const QoreProgramLocation* loc, const char* str, QoreValue val, bool source = false) {
        PreParseHelper pph(this);
        ValueHolder vh(val, parseSink);

        if (checkDefine(loc, str, parseSink)) {
            return;
        }

        recordSourceParseDefine(loc, str, val);
        setDefine(str, vh.release(), parseSink);
        // see setDefine()
        std::lock_guard<std::mutex> rl(threadContainerLock());
        if (source) {
            source_defines.insert(str);
        } else {
            source_defines.erase(str);
        }
    }

    //! a define set with Program::define(): by the Program's host unless the caller is not trusted
    DLLLOCAL void runTimeDefine(const char* str, QoreValue val, ExceptionSink* xsink) {
        ValueHolder vh(val, xsink);
        const QoreProgramLocation* loc = get_runtime_location();

        if (checkDefine(loc, str, xsink)) {
            return;
        }

        // code that a trusted (governed) sandbox governs is the host (qore#7737)
        const bool untrusted = qore_caller_is_restricted_or_untrusted();
        // the value replaced is released after plock (see runTimeUnDefine())
        ValueHolder old(xsink);
        AutoLocker al(plock);
        setDefine(str, vh.release(), xsink, &old);
        // see setDefine()
        std::lock_guard<std::mutex> rl(threadContainerLock());
        if (untrusted) {
            source_defines.insert(str);
        } else {
            source_defines.erase(str);
        }
    }

    DLLLOCAL ResolvedCallReferenceNode* runtimeGetCallReference(const char* name, ExceptionSink* xsink) {
        assert(xsink);
        ProgramRuntimeParseAccessHelper pah(xsink, pgm);
        if (*xsink)
            return nullptr;
        return qore_root_ns_private::runtimeGetCallReference(*RootNS, name, xsink);
    }

    //! %push-parse-options: saves the parse options, which are restored when the file ends
    /** A legacy directive, refused while %modern is in effect: %modern code has a consistent set of parse options, and
        the compatibility settings that a file sets are bound to the code parsed with them (qore#5764); a legacy file
        may still push the options before it sets %modern itself, so that its %modern ends with it.  A file included
        into %modern code is parsed with %modern, so legacy code that needs parse options of its own is parsed apart
        from it (in a .q file or a Program of its own); %old-style before the directive would save the legacy options
        and leave the rest of the including file without %modern, so the error does not suggest it.
    */
    DLLLOCAL void pushParseOptions(const QoreProgramLocation* loc, ParseOptionsOverlayFrame& frame) {
        // ignore %push-parse-options used multiple times in the same file
        if (frame.isLinked()) {
            return;
        }
        QoreParseOptions current = pwo.parse_options.load();
        if (isModern(current)) {
            QoreStringNode* desc = new QoreStringNode("%push-parse-options cannot be used while %modern is in "
                "effect: it is a legacy directive, and %modern guarantees a consistent set of parse options");
            // %modern is complete only with the restrictions that a module parse option mask added to the Program of
            // the module: the error names them, as the user did not write %modern (as parseCheckModernConflict())
            if (module_mask_added && !isModern(current & ~module_mask_added)) {
                desc->concat("; %modern is complete only with ");
                describeParseOptions(module_mask_added, *desc);
                desc->concat(", which the module parse option mask adds (see set_module_parse_option_mask() and "
                    "load_module_masked()); remove the directive, or load the module with a mask that does not add "
                    "them");
            } else {
                desc->concat("; remove the directive: a file included into %modern code is parsed with %modern, so "
                    "legacy code that needs parse options of its own is parsed apart from it (in a .q file or a "
                    "Program of its own)");
            }
            makeParseException(pgm, *loc, "PARSE-OPTION-ERROR", desc);
            return;
        }
        // the options that the file's directives set are its own, until it ends (see endPushedFile())
        linkDeltaFrame(frame);
    }

    //! the file with %push-parse-options whose scoped options are \a frame ends: its options end with it
    /** @return true if the file had pushed its options: the caller then calls keepLockedRestrictions() once its parse
        state is consistent
    */
    DLLLOCAL bool endPushedFile(ParseOptionsOverlayFrame& frame) {
        if (!frame.isLinked()) {
            return false;
        }
        frame.unlink();
#ifdef DEBUG
        qore_dbg_parse_scope_end(pgm, "push");
#endif
        return true;
    }

    //! keeps the restrictions locked by %lock-options in a file with %push-parse-options after the file
    /** A Program locked by the file keeps the restrictions that it had then, which may be the file's own: they are
        added to the Program's own options when it is locked (QoreProgram::lockOptions()) and again when the file ends,
        in case they were changed for the whole Program meanwhile.  The positive options that the file disabled come
        back, as the file's other options end.
    */
    DLLLOCAL void keepLockedRestrictions() {
        if (!po_locked) {
            return;
        }
        // empties the process-information variables if a locked restriction of external information becomes the
        // Program's own, after the lock; the old values are kept until the Program's data are released, as the
        // callers (the end of a parse, the destructor of ParseOverlayScope) have no exception sink for them
        ProcessInfoRestrictionGuard pirg(*this);
        // the write lock is taken before po_mutex (see po_mutex)
        std::lock_guard<std::recursive_mutex> lg(pwo.parse_options.writeLock());
        std::lock_guard<std::mutex> po_guard(po_mutex);
        keepLockedRestrictionsIntern();
    }

    //! adds the locked restrictions to the Program's own options; the write lock and po_mutex must be held
    DLLLOCAL void keepLockedRestrictionsIntern() {
        QoreParseOptions keep = locked_restrictions & ~lockedMayDisable();
        QoreParseOptions current = pwo.parse_options.loadShared();
        if ((current & keep) != keep) {
            // a change for the whole Program; the thread can still have scoped options of an enclosing file
            SharedParseOptionsWrite spw;
            pwo.parse_options = current | keep;
            noteOwnOptionsChanged();
        }
    }

    //! links a frame that changes the Program's own options for a file with %push-parse-options or a module header
    /** It starts with the changes of the enclosing such frame of the thread, if any, as the code of the frame has the
        options of the code that encloses it.
    */
    DLLLOCAL void linkDeltaFrame(ParseOptionsOverlayFrame& frame) {
        assert(frame.kind != ParseOptionsOverlayFrame::STATEMENT);
        ParseOptionsOverlayFrame* enclosing = q_parse_overlay_find_delta(&pwo.parse_options);
        if (enclosing) {
            frame.add = enclosing->add;
            frame.remove = enclosing->remove;
            frame.directive_compat = enclosing->directive_compat;
            frame.directive_disabled_modern_implied = enclosing->directive_disabled_modern_implied;
        } else {
            frame.add = QoreParseOptions();
            frame.remove = QoreParseOptions();
            frame.directive_compat = QoreParseOptions();
            frame.directive_disabled_modern_implied = QoreParseOptions();
        }
        frame.base = pwo.parse_options.loadShared();
        frame.link(pwo.parse_options);
    }

    //! links the frame of a module header, which adds the header's restrictions; returns the restrictions added
    /** The restrictions that the code before the header has already are not the header's own.
    */
    DLLLOCAL QoreParseOptions linkModuleHeaderFrame(ParseOptionsOverlayFrame& frame, const QoreParseOptions& header_po) {
        assert(frame.kind == ParseOptionsOverlayFrame::MODULE_HEADER);
        QoreParseOptions added = header_po & ~pwo.parse_options.load();
        // noted before the frame applies them (see qore_program_restrictions_seen; qore#8023)
        qore_note_program_parse_options(added);
        linkDeltaFrame(frame);
        frame.add |= added;
        frame.remove &= ~added;
        return added;
    }

    DLLLOCAL void addParseException(ExceptionSink& xsink, const QoreProgramLocation* loc) {
        if (requires_exception) {
            xsink.clear();
            return;
        }

        if (loc) {
            // ensure that all exceptions reflect the current parse location
            qore_exception_sink_ops(xsink).overrideLocation(*loc);
        }

        parseSink->assimilate(xsink);
    }

    // returns the mask of domain options not met in the current program
    DLLLOCAL QoreParseOptions parseAddDomain(const QoreParseOptions& n_dom) {
        assert(!(n_dom & QoreParseOptions::FREE_OPTIONS));
        aot_used_dom |= n_dom;
        QoreParseOptions rv;

        // handle negative and positive options separately / differently
        QoreParseOptions pos = (n_dom & QoreParseOptions::POSITIVE_OPTIONS);
        if (pos) {
            QoreParseOptions p_tmp = pwo.parse_options & QoreParseOptions::POSITIVE_OPTIONS;
            // make sure all positive arguments are set
            if ((pos & p_tmp) != pos) {
                rv = ((pos & p_tmp) ^ pos);
            }
        }
        QoreParseOptions neg = (n_dom & ~QoreParseOptions::POSITIVE_OPTIONS);
        // a closure of a module header is parse-initialized after the header with the options in effect where it was
        // written: one written before the domains key still has the restrictions that the declaration removed for the
        // rest of the module, the one inherited from the Program loading a module from the process-wide module path
        // (setModuleOwnDomainsIntern()) and the header's own one (QoreUserModuleDefContextHelper), so they do not apply
        // to it, whatever the order of the keys of the header, for functions, methods and classes (qore#5803)
        // module_trusted_dom, module_own_dom and mod_header_dom are per Program and are not reset when its module is
        // loaded: a container that the API provides for a module (loadApplyToUserModule()) and that is used for a
        // second module, after a restriction has been added back to it, would give the second module's header closures
        // the first module's relief; the API does not reuse a container so, and without restrictions added back the
        // first declaration has removed these restrictions from the container's options for good
        if (neg && mod_header_closure_init) {
            neg &= ~QoreParseOptions(module_trusted_dom.load(std::memory_order_acquire)
                | (module_own_dom & mod_header_dom));
        }
        if (neg && (neg & pwo.parse_options)) {
            rv |= (neg & pwo.parse_options);
        }

        //printd(5, "qore_program_private::parseAddDomain() this: %p n_dom: " QLLD " po: " QLLD "\n", this, n_dom, pwo.parse_options);
        return rv;
    }

    //! returns the restriction classes of \a implied that the options of the Program refuse an uncontrolled API for
    //! (qore#7832)
    /** \a implied are the classes that the runtime of the API does not enforce (see
        qore_variant_uncontrolled_api_implied_domain()); they are not recorded in aot_used_dom, so the contents of AOT
        images do not change.  A Program that is relieved of PO_NO_UNCONTROLLED_APIS as parseAddDomain() relieves it (a
        library module that declares uncontrolled APIs, also in its header closures) is relieved of them as well: it is
        trusted with what uncontrolled APIs reach
    */
    DLLLOCAL QoreParseOptions parseAddImpliedDomain(int64 implied) const {
        if (!implied) {
            return QoreParseOptions();
        }
        int64 relief = module_trusted_dom | (mod_header_closure_init ? (module_own_dom & mod_header_dom) : 0);
        if (relief & QDOM_UNCONTROLLED_API) {
            return QoreParseOptions();
        }
        return QoreParseOptions(implied & QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS) & pwo.parse_options;
    }

    DLLLOCAL void exportGlobalVariable(ExceptionSink* xsink, const char* name, bool readonly,
            qore_program_private& tpgm, const char* import_as = nullptr);

    DLLLOCAL int setGlobalVarValue(const char* name, QoreValue val, ExceptionSink* xsink);

    // returns true if there was already a thread init closure set, false if not
    DLLLOCAL bool setThreadInit(const ResolvedCallReferenceNode* n_thr_init, ExceptionSink* xsink);

    //! sets, replaces or clears (both arguments null) the thread entry and exit handlers
    /** @param for_delete true when called during Program destruction (preserves had_thread_entry_handlers; qore#9709)
        @return true if the Program had handlers before
    */
    DLLLOCAL bool setThreadEntryHandler(const ResolvedCallReferenceNode* on_enter,
            const ResolvedCallReferenceNode* on_exit, ExceptionSink* xsink, bool for_delete = false);

    //! sets the Program object that reports the Program's user code to the garbage collector
    /** Called once the object holds the Program as its private data.  See scan_holder.
    */
    DLLLOCAL void setScanHolder(QoreObject& obj);

    //! the Program object no longer holds the Program: its user code is no longer reported to the garbage collector
    /** Called by qore_object_private_data_released() before the object releases the Program or hands it out, on
        every path (the destructor, a call that takes the Program from its object, a failed constructor).  Does
        nothing if the Program has no scan holder.
    */
    DLLLOCAL void clearScanHolder();

    //! reports the thread initialization code and the thread entry and exit handlers to a scan
    /** Called by the scan of the Program object in scan_holder (qore_object_private::scanMembers()).  Only tries
        tlock: a scan that finds it held makes the scan due again (RSetHelper::containerContended()).

        @return true if the scan must be restarted (see RObject::scanCheck())
    */
    DLLLOCAL bool scanMembers(RObject& obj, RSetHelper& rsh);

    //! returns true if thr_init or a thread entry or exit handler needs a scan; tlock must be held
    DLLLOCAL bool scanValuesNeedScanIntern() const;

    //! updates the garbage collector's view of the Program's code after it has changed; tlock must be held
    /** @param removed true if a value that needed a scan was given up
        @param stored the values stored, each still referenced by the Program
    */
    DLLLOCAL void scanValuesChangedIntern(bool removed, std::initializer_list<const ResolvedCallReferenceNode*> stored);

    //! returns true if the Program has thread entry and exit handlers
    DLLLOCAL bool hasThreadEntryHandlers() const {
        return thread_entry_handlers.load(std::memory_order_relaxed);
    }

    //! returns true if the Program has thread entry handlers or had them when it was deleted (qore#9709)
    DLLLOCAL bool hasOrHadThreadEntryHandlers() const {
        return had_thread_entry_handlers.load(std::memory_order_relaxed);
    }

    //! returns a reference to the thread entry and exit handlers, or nullptr if there are none
    DLLLOCAL QoreThreadEntryHandlers* refThreadEntryHandlers() const {
        // a Program without handlers takes no lock
        if (!thread_entry_handlers.load(std::memory_order_relaxed)) {
            return nullptr;
        }
        AutoLocker al(tlock);
        QoreThreadEntryHandlers* h = thread_entry_handlers.load(std::memory_order_relaxed);
        if (h) {
            h->ref();
        }
        return h;
    }

    DLLLOCAL void setThreadTZ(ThreadProgramData* tpd, const AbstractQoreZoneInfo* tz) {
        AutoLocker al(tlock);
        pgm_data_map_t::iterator i = pgm_data_map.find(tpd);
        assert(i != pgm_data_map.end());
        if (i->second) {
            i->second->setTZ(tz);
        }
    }

    DLLLOCAL const AbstractQoreZoneInfo* getThreadTZ(ThreadProgramData* tpd, bool& set) const {
        AutoLocker al(tlock);
        pgm_data_map_t::const_iterator i = pgm_data_map.find(tpd);
        assert(i != pgm_data_map.end());
        if (!i->second) {
            set = false;
            return nullptr;
        }
        set = i->second->tz_set;
        return i->second->tz;
    }

    DLLLOCAL void clearThreadTZ(ThreadProgramData* tpd) {
        AutoLocker al(tlock);
        pgm_data_map_t::iterator i = pgm_data_map.find(tpd);
        assert(i != pgm_data_map.end());
        if (i->second) {
            i->second->clearTZ();
        }
    }

    DLLLOCAL void addStatement(AbstractStatement* s, const QoreNativeParseInfo& info = {});

    //! Creates an expression in the Program
    /** The text of a closure in it is code of the Program from then on, which runs as its own wherever the closure is
        called: code that a sandbox governs, other than the Program's own, cannot create such an expression in a
        Program that a registration accepted as a handle, and no registration accepts the Program after it did
        (qore#9790).  Another expression declares nothing and calls only what the Program has; the code that evaluates
        it answers for its changes (see QoreProgramEntryRecordHelper).
    */
    DLLLOCAL q_exp_t createExpression(const QoreStringNode& source, const QoreStringNode& label,
            ExceptionSink* xsink);

    DLLLOCAL QoreValue evalExpression(q_exp_t exp, ExceptionSink* xsink) {
        // an expression of a Program that may not control threads is not evaluated by the expression of the
        // background operator itself (qore#7087)
        if (qore_check_background_direct_entry(pgm, false, xsink)) {
            return QoreValue();
        }
        ProgramThreadCountContextHelper pch(xsink, pgm, true);
        if (*xsink) {
            return QoreValue();
        }
        // the expression is not deleted while it runs: its Expression object, which deletes it, is in use
        bool registered;
        {
            std::lock_guard<std::mutex> el(exp_set_lock);
            registered = exp_set.find(exp) != exp_set.end();
        }
        if (!registered) {
            xsink->raiseException("INVALID-EXPRESSION", "expression not registered to this Program object");
            return QoreValue();
        }
        ThreadFrameBoundaryHelper tfbh(true);

        // the expression runs in this Program with no object or class context, with its parse options and no
        // statement, as top-level code does (see QoreProgram::runTopLevel())
        ProgramCallContextHelper pcch(pgm);
        ObjectSubstitutionHelper osh(nullptr, nullptr);
        class RuntimeLocationGuard {
        public:
            RuntimeLocationGuard(ExceptionSink* xsink, const QoreParseOptions& po) {
                swap_runtime_statement_location(xsink, nullptr, get_runtime_location(), po, stmt, loc, saved_po);
            }
            ~RuntimeLocationGuard() {
                update_runtime_statement_location(stmt, loc, saved_po);
            }
        private:
            const AbstractStatement* stmt = nullptr;
            const QoreProgramLocation* loc = nullptr;
            QoreParseOptions saved_po;
        } rlg(xsink, pwo.parse_options);
        if (*xsink) {
            return QoreValue();
        }

        ValueHolder rv(exp->exec(xsink), xsink);
        if (*xsink) {
            return QoreValue();
        }
        return rv.release();
    }

    DLLLOCAL void deleteExpression(q_exp_t exp) {
        {
            std::lock_guard<std::mutex> el(exp_set_lock);
            q_exp_set_t::iterator i = exp_set.find(exp);
            if (i == exp_set.end()) {
                return;
            }
            // fork() waits for the change (see recordLock())
            std::lock_guard<std::mutex> rl(threadContainerLock());
            exp_set.erase(i);
        }
        // deleted with the lock released: its deletion can run code, which can create or delete expressions
        delete exp;
    }

    DLLLOCAL void importClass(ExceptionSink* xsink, qore_program_private& from_pgm, const char* path,
            const char* new_name = nullptr, bool inject = false, q_setpub_t set_pub = CSP_UNCHANGED,
            bool reexport = false);

    DLLLOCAL void importHashDecl(ExceptionSink* xsink, qore_program_private& from_pgm, const char* path,
            const char* new_name = nullptr, q_setpub_t set_pub = CSP_UNCHANGED, bool reexport = false);

    //! Returns true while qcc --stub files are being parsed as declaration-only sources.
    DLLLOCAL bool isParsingStubDeclarations() const {
        return parsing_stub_declarations;
    }

    //! Sets qcc --stub declaration-only parse mode and returns the previous value.
    DLLLOCAL bool setParsingStubDeclarations(bool v) {
        bool old = parsing_stub_declarations;
        parsing_stub_declarations = v;
        return old;
    }

    DLLLOCAL const char* addString(const char* str) {
        std::lock_guard<std::recursive_mutex> lock(runtime_metadata_lock);
        str_set_t::iterator i = str_set.lower_bound(str);
        if (i == str_set.end() || strcmp(*i, str)) {
            // fork() waits for the change (see recordLock()); the copy is freed if it cannot be stored
            std::unique_ptr<char, decltype(&free)> copy(strdup(str), &free);
            if (!copy) {
                throw std::bad_alloc();
            }
            std::lock_guard<std::mutex> rl(threadContainerLock());
            str_vec.push_back(copy.get());
            copy.release();
            i = str_set.insert(i, str_vec.back());
        }
        return *i;
    }

    DLLLOCAL void addFile(const char*& file) {
        file = addString(file);
        printd(5, "qore_program_private::addFile('%s')\n", file);
        addStatementToIndexIntern(&statementByFileIndex, file, nullptr, -1, nullptr, -1);
    }

    DLLLOCAL void addFile(const char*& file, const char*& source, int offset) {
        file = addString(file);
        if (source) {
            source = addString(source);
        }
        printd(5, "qore_program_private::addFile('%s', '%s', %d)\n", file, source ? source : "(null)", offset);
        addStatementToIndexIntern(&statementByFileIndex, file, nullptr, -1, source, offset);
        if (source) {
            addStatementToIndexIntern(&statementByLabelIndex, source, nullptr, -1, file, offset);
        }
    }

    DLLLOCAL int addFeature(const char* f) {
        //printd(5, "qore_program_private::addFeature() this: %p pgm: %p '%s'\n", this, pgm, f);
        QoreSafeRWWriteLocker wl(featureLock);
        strset_t::iterator i = featureList.lower_bound(f);
        if (i != featureList.end() && (*i == f)) {
            return -1;
        }

        // fork() waits for the change (see recordLock())
        std::lock_guard<std::mutex> rl(threadContainerLock());
        QORE_DBG_RECORD_CHANGE(QPRS_FEATURES, this);
        featureList.insert(i, f);
        return 0;
    }

    DLLLOCAL void removeFeature(const char* f) {
        QoreSafeRWWriteLocker wl(featureLock);
        strset_t::iterator i = featureList.find(f);
        assert(i != featureList.end());
        std::lock_guard<std::mutex> rl(threadContainerLock());
        featureList.erase(i);
    }

    DLLLOCAL int addUserFeature(const char* f) {
        //printd(5, "qore_program_private::addFeature() this: %p pgm: %p '%s'\n", this, pgm, f);
        QoreSafeRWWriteLocker wl(featureLock);
        strset_t::iterator i = userFeatureList.lower_bound(f);
        if (i != userFeatureList.end() && (*i == f)) {
            return -1;
        }

        // fork() waits for the change (see recordLock())
        std::lock_guard<std::mutex> rl(threadContainerLock());
        QORE_DBG_RECORD_CHANGE(QPRS_FEATURES, this);
        userFeatureList.insert(i, f);
        return 0;
    }

    DLLLOCAL bool hasUserFeature(const std::string feature) const {
        QoreSafeRWReadLocker rl(featureLock);
        return userFeatureList.find(feature) != userFeatureList.end();
    }

    DLLLOCAL void removeUserFeature(const char* f) {
        QoreSafeRWWriteLocker wl(featureLock);
        strset_t::iterator i = userFeatureList.find(f);
        assert(i != userFeatureList.end());
        std::lock_guard<std::mutex> rl(threadContainerLock());
        userFeatureList.erase(i);
    }

    //! Returns a copy of the builtin feature list, taken under the feature lock
    /** The copy lets a caller add the features to another Program without holding two Programs' feature
        locks at once; the feature lock is the innermost lock and has no order between Programs.
    */
    DLLLOCAL strset_t copyFeatureList() const {
        QoreSafeRWReadLocker rl(featureLock);
        return featureList;
    }

    //! Adds the names of the features of the Program, builtin and of modules, to \a features
    DLLLOCAL void getFeatures(strset_t& features) const {
        QoreSafeRWReadLocker rl(featureLock);
        features.insert(featureList.begin(), featureList.end());
        features.insert(userFeatureList.begin(), userFeatureList.end());
    }

    DLLLOCAL bool hasFeature(const char* f) const {
        QoreSafeRWReadLocker rl(featureLock);
        return (featureList.find(f) != featureList.end())
            || (userFeatureList.find(f) != userFeatureList.end());
    }

    //! marks a feature as fully committed (namespace changes applied); called AFTER qmc.commit()
    /** safe to call under plock + mutex; featureLock(write) is the innermost lock
    */
    DLLLOCAL void commitFeature(const char* f) {
        QoreSafeRWWriteLocker wl(featureLock);
        std::lock_guard<std::mutex> rl(threadContainerLock());
        committedFeatureList.insert(f);
    }

    //! as commitFeature(const char*), with the entry of the list, which the caller has made; allocates nothing
    DLLLOCAL void commitFeature(strset_t::node_type&& f) {
        QoreSafeRWWriteLocker wl(featureLock);
        std::lock_guard<std::mutex> rl(threadContainerLock());
        committedFeatureList.insert(std::move(f));
    }

    //! checks if a feature has been fully committed; safe to call WITHOUT plock
    DLLLOCAL bool hasCommittedFeature(const char* f) const {
        QoreSafeRWReadLocker rl(featureLock);
        return committedFeatureList.find(f) != committedFeatureList.end();
    }

    //! lifts \a options, the options that keep system definitions from the Program (PO_NO_INHERIT_SYSTEM_*), for a
    //! runtime import of the definitions; returns -1 with an exception raised if the import is refused
    /** The import is refused if the definitions of one of the options were imported already (the option is not set),
        or if the lock of the parse options refuses to lift one of them, as Program::disableParseOptions() does: an
        option that the lock keeps (qore_program_private_base::locked_restrictions: one inherited from the parent or
        given to a child when it is created, one taken from restricted code that creates an independent or evaluation
        Program, or one held when the Program is locked) is a restriction of the Program (qore#8325).  The checks and
        the change are one step, before anything is imported: no option is lifted and no definition is imported if one
        of them is refused.  The parse lock of the Program must be held (ProgramRuntimeParseContextHelper); the write
        lock of the options is taken after it, as when a parse starts.
    */
    DLLLOCAL int liftImportSystemOptions(const QoreParseOptions& options, ExceptionSink* xsink);

    DLLLOCAL void runtimeImportSystemClassesIntern(const qore_program_private& spgm, ExceptionSink* xsink);
    DLLLOCAL void runtimeImportSystemConstantsIntern(const qore_program_private& spgm, ExceptionSink* xsink);
    DLLLOCAL void runtimeImportSystemFunctionsIntern(const qore_program_private& spgm, ExceptionSink* xsink);
    DLLLOCAL void runtimeImportSystemHashDeclsIntern(const qore_program_private& spgm, ExceptionSink* xsink);

    DLLLOCAL void runtimeImportSystemClasses(ExceptionSink* xsink);
    DLLLOCAL void runtimeImportSystemConstants(ExceptionSink* xsink);
    DLLLOCAL void runtimeImportSystemFunctions(ExceptionSink* xsink);
    DLLLOCAL void runtimeImportSystemHashDecls(ExceptionSink* xsink);
    DLLLOCAL void runtimeImportSystemApi(ExceptionSink* xsink);

    DLLLOCAL void doThreadInit(ExceptionSink* xsink);

    //! returns true if the Program has thread initialization code
    DLLLOCAL bool hasThreadInit() const {
        AutoLocker al(tlock);
        return thr_init;
    }

    DLLLOCAL const QoreClass* runtimeFindClass(const char* class_name, ExceptionSink* xsink) const;

    //! Compiled metadata keeps canonical lookup semantics, including pending declarations and parse access guards.
    DLLLOCAL const QoreClass* findClassCanonical(const char* path, ExceptionSink* xsink) const;
    DLLLOCAL const TypedHashDecl* findHashDeclCanonical(const char* path, const QoreNamespace*& pns) const;
    DLLLOCAL const QoreEnumDecl* findEnumCanonical(const char* path, const QoreNamespace*& pns) const;

    template <bool Native>
    DLLLOCAL const QoreClass* runtimeFindClassImpl(const char* path, ExceptionSink* xsink) const;
    template <bool Native>
    DLLLOCAL const TypedHashDecl* findHashDeclImpl(const char* path, const QoreNamespace*& pns) const;
    template <bool Native>
    DLLLOCAL const QoreEnumDecl* findEnumImpl(const char* path, const QoreNamespace*& pns) const;


    //! waits until no child Program copies the external data of this Program; plock must be held
    DLLLOCAL void waitForExternalDataCopiesIntern() {
        while (ext_copy_count) {
            ++ext_copy_waiting;
            ext_copy_cond.wait(plock);
            --ext_copy_waiting;
        }
    }

    DLLLOCAL void setExternalData(const char* owner, AbstractQoreProgramExternalData* pud) {
        AutoLocker al(plock);
        assert(extmap.find(owner) == extmap.end());
        // fork() waits for the change (see recordLock())
        std::lock_guard<std::mutex> rl(threadContainerLock());
        extmap.insert(extmap_t::value_type(owner, pud));
    }

    DLLLOCAL AbstractQoreProgramExternalData* getExternalData(const char* owner) const {
        AutoLocker al(plock);
        extmap_t::const_iterator i = extmap.find(owner);
        return i == extmap.end() ? nullptr : i->second;
    }

    DLLLOCAL AbstractQoreProgramExternalData* removeExternalData(const char* owner) {
        AutoLocker al(plock);
        // a child Program copying the external data uses the entries without the lock (see copyExternalData()):
        // the entry is removed, and its caller can destroy it, once no copy is in progress
        waitForExternalDataCopiesIntern();
        extmap_t::iterator i = extmap.find(owner);
        if (i == extmap.end()) {
            return nullptr;
        }
        AbstractQoreProgramExternalData* rv = i->second;
        std::lock_guard<std::mutex> rl(threadContainerLock());
        extmap.erase(i);
        return rv;
    }

    // saves an object in this program's saved-object cache, holding a strong reference; the object
    // will be released (its destructor run) when this program is torn down, while it is still valid.
    // used to give deterministic lifetime to Qore objects created from languages without
    // deterministic GC (jni, python).  a no-op if the object is already present.
    DLLLOCAL void saveObject(QoreObject* obj) {
        AutoLocker al(plock);
        if (saved_objects.find(obj) == saved_objects.end()) {
            int64 now = q_epoch();
            // fork() waits for the change (see recordLock()); the record and its reference are one change
            std::lock_guard<std::mutex> rl(threadContainerLock());
            saved_objects.insert(saved_obj_map_t::value_type(obj, now));
            obj->ref();
        }
    }

    // removes an object from the saved-object cache and dereferences it; returns true if it was
    // present
    DLLLOCAL bool clearObject(QoreObject* obj, ExceptionSink* xsink) {
        {
            AutoLocker al(plock);
            saved_obj_map_t::iterator i = saved_objects.find(obj);
            if (i == saved_objects.end()) {
                return false;
            }
            std::lock_guard<std::mutex> rl(threadContainerLock());
            saved_objects.erase(i);
        }
        // deref outside the lock: the destructor may run user code that needs the program
        obj->deref(xsink);
        return true;
    }

    // clears the entire saved-object cache; returns the number of objects cleared
    DLLLOCAL int clearSavedObjects(ExceptionSink* xsink) {
        saved_obj_map_t tmp;
        {
            AutoLocker al(plock);
            std::lock_guard<std::mutex> rl(threadContainerLock());
            tmp.swap(saved_objects);
        }
        int rv = (int)tmp.size();
        for (saved_obj_map_t::iterator i = tmp.begin(), e = tmp.end(); i != e; ++i) {
            i->first->deref(xsink);
        }
        return rv;
    }

    // clears all saved objects cached at or before the given epoch (seconds); returns the count
    DLLLOCAL int clearSavedObjectsBefore(int64 cutoff, ExceptionSink* xsink) {
        std::vector<QoreObject*> to_deref;
        {
            AutoLocker al(plock);
            std::lock_guard<std::mutex> rl(threadContainerLock());
            for (saved_obj_map_t::iterator i = saved_objects.begin(), e = saved_objects.end(); i != e;) {
                if (i->second <= cutoff) {
                    to_deref.push_back(i->first);
                    saved_objects.erase(i++);
                } else {
                    ++i;
                }
            }
        }
        for (size_t i = 0; i < to_deref.size(); ++i) {
            to_deref[i]->deref(xsink);
        }
        return (int)to_deref.size();
    }

    // returns the number of objects in the saved-object cache
    DLLLOCAL size_t getSavedObjectCount() const {
        AutoLocker al(plock);
        return saved_objects.size();
    }

    // returns the epoch (seconds) when the object was cached, or 0 if not present
    DLLLOCAL int64 checkSavedObject(QoreObject* obj) const {
        AutoLocker al(plock);
        saved_obj_map_t::const_iterator i = saved_objects.find(obj);
        return i == saved_objects.end() ? 0 : i->second;
    }

    DLLLOCAL QoreHashNode* getGlobalVars() const {
        return qore_root_ns_private::getGlobalVars(*RootNS);
    }

    //! replaces exec_class_rv or exec_class_inst under tlock, which the private-data visitor reads them under, and
    //! releases the old value after it (qore#6948)
    DLLLOCAL void replaceExecClassValue(QoreValue& field, QoreValue v, ExceptionSink* xsink) {
        QoreValue old;
        {
            AutoLocker al(tlock);
            old = field;
            field = v;
        }
        old.discard(xsink);
    }

    //! takes exec_class_rv or exec_class_inst under tlock (qore#6948)
    DLLLOCAL QoreValue takeExecClassValue(QoreValue& field) {
        AutoLocker al(tlock);
        QoreValue rv = field;
        field = QoreValue();
        return rv;
    }

    //! returns a new reference to exec_class_rv or exec_class_inst, read under tlock (qore#6948)
    DLLLOCAL QoreValue getExecClassValue(const QoreValue& field) const {
        AutoLocker al(tlock);
        return field.refSelf();
    }

    //! appends the values of the Program to \a rv for the value-aware registration checks; see
    //! qore_program_check_values() (qore#6948)
    /** @return 0 for OK, -1 if they cannot be read (the Program is refused: fails closed)

        @throw std::bad_alloc if the list cannot grow
    */
    DLLLOCAL int getValuesForCheck(QoreListNode& rv);

    //! returns the variables of the Program with a value for each thread, with the current thread's values (qore#2685)
    /** The top-level local variables that are instantiated in the thread (\c "type": \c "local" or \c "closure") and
        the thread_local variables, by their namespace-qualified names (\c "type": \c "thread_local"), as hashes in
        the format of get_local_vars()
    */
    DLLLOCAL QoreHashNode* getThreadVars(ExceptionSink* xsink);

    //! sets the current thread's value of a top-level local variable or of a thread_local variable (qore#2685)
    /** @return 0 for OK, -1 if an exception was raised (UNKNOWN-VARIABLE if the name is neither, also for a global
        variable that is not thread_local; AOT-FRAME-ERROR if AOT-compiled code keeps the variable in native code)
    */
    DLLLOCAL int setThreadVarValue(const char* name, QoreValue val, ExceptionSink* xsink);

    DLLLOCAL LocalVar* createLocalVar(const char* name, const QoreTypeInfo* typeInfo);

    //! creates a local variable with runtime_metadata_lock and the stripe lock (threadContainerLock()) held
    /** For a caller that creates several variables in one hold of the locks; nothing here takes another lock
    */
    DLLLOCAL LocalVar* createLocalVarLocked(const char* name, const QoreTypeInfo* typeInfo) {
        LocalVar* lv = local_var_list.emplace(name, typeInfo);
        lv->setOwner(this);
        return lv;
    }

    DLLLOCAL const AbstractQoreFunctionVariant* runtimeFindCall(const char* name, const QoreListNode* params, ExceptionSink* xsink);

    DLLLOCAL QoreListNode* runtimeFindCallVariants(const char* name, ExceptionSink* xsink);

    DLLLOCAL static const QoreClass* runtimeFindClass(const QoreProgram& pgm, const char* class_name, ExceptionSink* xsink) {
        return pgm.priv->runtimeFindClass(class_name, xsink);
    }

    DLLLOCAL static void doThreadInit(QoreProgram& pgm, ExceptionSink* xsink) {
        pgm.priv->doThreadInit(xsink);
    }

    DLLLOCAL static int setReturnValue(QoreProgram& pgm, QoreValue val, ExceptionSink* xsink) {
        ValueHolder rv(val, xsink);
        if (!pgm.priv->exec_class) {
            xsink->raiseException("SETRETURNVALUE-ERROR", "cannot set return value when not running in %%exec-class mode; in this case simply return the value directly (or call exit(<val>))");
            return -1;
        }
        pgm.priv->replaceExecClassValue(pgm.priv->exec_class_rv, rv.release(), xsink);
        return 0;
    }

    //! Returns true if no Program created \a pgm: the embedding application runs it, and its return value
    //! (setReturnValue()) is the exit status of the process (qore#9503)
    /** A Program created by %Qore code, or with a parent, records its creators (creator_ids), and its return value
        is only returned to the code that runs it.  A module's Program has no creator either, but cannot be in
        %exec-class mode, so no return value can be set in it.  A Program that an embedding application or a binary
        module creates through the C++ API without a parent has no creator and counts as the process's Program even
        when its value is not the exit status: code restricted from process control cannot set its return value
        (fails closed)
    */
    DLLLOCAL static bool isProcessProgram(const QoreProgram& pgm) {
        return pgm.priv->creator_ids.empty();
    }

    // called when starting a new thread before the new thread is started, to avoid race conditions
    DLLLOCAL static int preregisterNewThread(QoreProgram& pgm, ExceptionSink* xsink) {
        return pgm.priv->preregisterNewThread(xsink);
    }

    //! Returns true if the Program with the given ID created \a pgm, directly or through Programs it created
    DLLLOCAL static bool programCreatedBy(const QoreProgram& pgm, qore_program_id_t pgm_id) {
        return pgm.priv->isCreatedBy(pgm_id);
    }

    //! Returns the IDs of the Programs that created \a pgm (see creator_ids)
    DLLLOCAL static const std::vector<qore_program_id_t>& getCreatorIds(const QoreProgram& pgm) {
        return pgm.priv->creator_ids;
    }

    //! Returns true if module code created this Program, or a Program that module code created did (qore#8703)
    /** see module_created
    */
    DLLLOCAL bool isModuleCreated() const {
        return module_created.load(std::memory_order_relaxed);
    }

    DLLLOCAL bool setOutput(QoreProgram* caller, Queue* queue, ExceptionSink* xsink);
    DLLLOCAL bool checkInheritedOutput(size_t len, ExceptionSink* xsink) const;
    DLLLOCAL bool writeOutput(int fd, const void* data, size_t len, ExceptionSink* xsink);

    //! Records the Program whose code created the independent Program \a pgm
    /** An independent Program inherits nothing from the code that creates it, but that code holds it and controls
        it like any Program it creates, so reflection lets it navigate the Program (see creator_ids)
    */
    DLLLOCAL static void setCreator(QoreProgram& pgm, const QoreProgram& creator) {
        pgm.priv->setCreatorChain(creator);
        // the URL parse mode of the creating code is inherited also by an independent Program, so that code that a
        // sandbox governs cannot leave its mode through it (qore#8827)
        pgm.priv->inheritUrlParseMode(creator);
    }

    //! Records the Program whose code created the child Program \a pgm of another Program
    /** The parent of the child, which setParent() recorded, controls it, and so does the code that created it; see
        qore_program_private_base::addCreatorChain()
    */
    DLLLOCAL static void addCreator(QoreProgram& pgm, const QoreProgram& creator) {
        pgm.priv->addCreatorChain(creator);
        // the stricter of the URL parse modes of the parent and of the creating code (qore#8827)
        pgm.priv->inheritUrlParseMode(creator);
    }

    // called when thread startup fails after preregistration
    DLLLOCAL static void cancelPreregistration(QoreProgram& pgm) {
        pgm.priv->cancelPreregistration();
    }

    //! subscribes a queue to the Program's thread lifecycle events; see Program::subscribeThreadEvents()
    /** @param queue the queue; the reference is taken, also on error
    */
    DLLLOCAL static QoreHashNode* subscribeThreadEvents(QoreProgram& pgm, Queue* queue, int64 events,
            ExceptionSink* xsink) {
        return pgm.priv->subscribeThreadEvents(queue, events, xsink);
    }

    //! removes a subscription to the Program's thread lifecycle events
    DLLLOCAL static bool unsubscribeThreadEvents(QoreProgram& pgm, int64 id, ExceptionSink* xsink) {
        return pgm.priv->thread_hub->unsubscribe(id, xsink);
    }

    //! returns a new reference to the lifecycle event hub of the Program
    DLLLOCAL static ProgramThreadHub* refThreadHub(QoreProgram& pgm) {
        ProgramThreadHub* hub = pgm.priv->thread_hub;
        assert(hub);
        hub->ref();
        return hub;
    }

    // called from the new thread once the thread has been started (after preregisterNewThread())
    DLLLOCAL static bool registerNewThread(QoreProgram& pgm, int tid) {
        return pgm.priv->registerNewThread(tid);
    }

    DLLLOCAL static void runtimeImportSystemClasses(QoreProgram& pgm, ExceptionSink* xsink) {
        pgm.priv->runtimeImportSystemClasses(xsink);
    }

    DLLLOCAL static void runtimeImportSystemHashDecls(QoreProgram& pgm, ExceptionSink* xsink) {
        pgm.priv->runtimeImportSystemHashDecls(xsink);
    }

    DLLLOCAL static void runtimeImportSystemConstants(QoreProgram& pgm, ExceptionSink* xsink) {
        pgm.priv->runtimeImportSystemConstants(xsink);
    }

    DLLLOCAL static void runtimeImportSystemFunctions(QoreProgram& pgm, ExceptionSink* xsink) {
        pgm.priv->runtimeImportSystemFunctions(xsink);
    }

    DLLLOCAL static void runtimeImportSystemApi(QoreProgram& pgm, ExceptionSink* xsink) {
        pgm.priv->runtimeImportSystemApi(xsink);
    }

    //! Runs \a f while the given Programs cannot be destroyed, if all of them still have references
    /** The Programs are looked up by ID in the registry under its read lock, which is held while \a f runs, so that
        \a f can use their private data; a Program leaves the ID registry when its last reference is released, and
        the ID also tells a Program from a later one at the same address

        @return the return value of \a f, or false if a Program has no reference anymore
    */
    //! Returns a reference to the Program with the given address and ID, or nullptr if it has no reference anymore
    /** The Program is not dereferenced unless it is found in the ID registry; the caller releases the reference with
        deref()
    */
    DLLLOCAL static QoreProgram* getReferencedProgram(const QoreProgram* p, qore_program_id_t id);

    DLLLOCAL static bool runWithRegisteredPrograms(
            const std::vector<std::pair<const QoreProgram*, qore_program_id_t>>& pgms, const std::function<bool()>& f);

    //! Explicit invocation policy for source-bound dynamic forwarding; the public C++ entry is canonical.
    DLLLOCAL QoreValue callFunction(const char* name, const QoreListNode* args, ExceptionSink* xsink,
            LexicalSemanticPolicy policy);

    //! Calls a function by name with a temporary list of evaluated arguments that the caller owns
    /** The call takes the values of the list over, as a direct call takes its evaluated arguments: the ones that the
        function has no parameter for are moved into its \c argv variable (qore#6052); the caller releases the list
    */
    DLLLOCAL QoreValue callFunctionGivenArgs(const char* name, QoreListNode* args, ExceptionSink* xsink);

    //! Returns true if callFunction() with the same name and lexical policy finds a function (qore#8293)
    /** An unqualified name, a name with a namespace path and the name of an imported function are resolved as
        callFunction() resolves them; false if the Program cannot be accessed
    */
    DLLLOCAL bool existsFunction(const char* name, LexicalSemanticPolicy policy);

    template <bool LexicalInvocation>
    DLLLOCAL QoreValue callFunctionImpl(const char* name, const QoreListNode* args, ExceptionSink* xsink,
            LexicalSemanticPolicy policy, bool given_args = false);

    DLLLOCAL static qore_program_private* get(QoreProgram& pgm) {
        return pgm.priv;
    }

    //! returns true if the code of the Program is sandboxed (see qore_program_is_sandboxed()), inline
    DLLLOCAL static bool isSandboxed(const QoreProgram* pgm) {
        if (!pgm) {
            return false;
        }
        const qore_program_private* pp = pgm->priv;
        // the flag is set whenever a manager is set; the manager is read as well, so that the answer never depends on
        // the order of the two stores
        return pp->sandboxed.load(std::memory_order_acquire) || pp->hasSandboxManager();
    }

    //! returns the parse options of the Program, as QoreProgram::getParseOptions() does, without a call into the
    //! library's exported interface
    /** These are the Program's own options, which a call that enters the Program runs with, also while a thread
        parses code in it with scoped options of its own (issue #6207)
    */
    DLLLOCAL static QoreParseOptions getParseOptions(const QoreProgram& pgm) {
        return pgm.priv->pwo.parse_options.loadShared();
    }

    //! returns the lent-domain gate of the classes of the Program (qore#8007; see qore_program_lent_gate())
    DLLLOCAL static std::shared_ptr<std::atomic<bool>> getLentGate(const QoreProgram& pgm) {
        return pgm.priv->pwo.parse_options.lent_gate;
    }

    //! returns the parse options in effect for the current thread: its scoped options of the Program, if any
    /** Read inline by the scanner for each token
    */
    DLLLOCAL static QoreParseOptions getViewParseOptions(const QoreProgram& pgm) {
        return pgm.priv->pwo.parse_options.load();
    }

    //! returns the Program's own parse options, without the scoped options of a parse in the current thread
    /** For a change of the options of the whole Program that is computed from them (issue #6207)
    */
    DLLLOCAL static QoreParseOptions getSharedParseOptions(const QoreProgram& pgm) {
        return pgm.priv->pwo.parse_options.loadShared();
    }

    //! returns true if the current thread has scoped options of the Program in effect (issue #6207)
    DLLLOCAL static bool hasParseOverlay(const QoreProgram& pgm) {
        return pgm.priv->pwo.parse_options.hasOverlays() && q_parse_overlay_find(&pgm.priv->pwo.parse_options);
    }

    //! returns true if the Program's constructor has run to completion
    /** A Program is reachable from code running inside its own constructor - see the "constructed"
        member - and must not be selected as a thread's runtime context until it is complete;
        attaching to it touches members of qore_program_private that do not exist yet.
    */
    DLLLOCAL static bool isConstructed(const QoreProgram& pgm) {
        return pgm.priv->constructed;
    }

    DLLLOCAL static void addStatement(QoreProgram& pgm, AbstractStatement* s,
            const QoreNativeParseInfo& native_parse_info = {}) {
        pgm.priv->addStatement(s, native_parse_info);
    }

    DLLLOCAL static const AbstractQoreZoneInfo* currentTZIntern(QoreProgram& pgm) {
        return pgm.priv->TZ.load(std::memory_order_acquire);
    }

    DLLLOCAL static int tryLockParsing(QoreProgram& pgm, ExceptionSink* xsink) {
        return pgm.priv->tryLockParsing(xsink);
    }

    DLLLOCAL static int incThreadCountForCopy(QoreProgram& pgm, ExceptionSink* xsink) {
        return pgm.priv->incThreadCountForCopy(xsink);
    }

    DLLLOCAL static int lockParsing(QoreProgram& pgm, ExceptionSink* xsink) {
        return pgm.priv->lockParsing(xsink);
    }

    //! Implements Program::skipPendingStatements(); returns the number of statements skipped, or -1 if an exception
    //! was raised (the parse lock could not be acquired)
    DLLLOCAL static int64 skipPendingStatements(QoreProgram& pgm, ExceptionSink* xsink);

    //! Releases the parse lock; clears and dereferences a Program deleted while the thread held it
    /** @param pgm the Program
        @param xsink exceptions raised while the Program is cleared are appended here; if null, they are handled

        The caller must not use \a pgm afterwards unless it holds a reference to it
    */
    DLLLOCAL static void unlockParsing(QoreProgram& pgm, ExceptionSink* xsink = nullptr);

    //! Clears (if \a clear) and dereferences a Program deleted by the current thread while it ran its code or held its
    //! parse lock, once it has left the code and released the lock
    DLLLOCAL static void releaseDeferredDerefs(QoreProgram& pgm, unsigned derefs, bool clear, ExceptionSink* xsink);

    DLLLOCAL static int incThreadCount(QoreProgram& pgm, ExceptionSink* xsink) {
        return pgm.priv->incThreadCount(xsink);
    }

    //! Decrements the thread count of the given thread; clears and dereferences a Program deleted while it ran
    /** @param pgm the Program
        @param tid the thread that leaves the Program's code
        @param xsink exceptions raised while the Program is cleared are appended here; if null, they are handled
    */
    DLLLOCAL static void decThreadCount(QoreProgram& pgm, int tid, ExceptionSink* xsink);

    // locking is done by the signal manager
    DLLLOCAL static void addSignal(QoreProgram& pgm, int sig) {
        assert(pgm.priv->sigset.find(sig) == pgm.priv->sigset.end());
        pgm.priv->sigset.insert(sig);
    }

    //! returns the signals of the Program's handlers; locking is done by the signal manager
    DLLLOCAL static int_set_t getSignals(const QoreProgram& pgm) {
        return pgm.priv->sigset;
    }

    // locking is done by the signal manager
    DLLLOCAL static void delSignal(QoreProgram& pgm, int sig) {
        assert(pgm.priv->sigset.find(sig) != pgm.priv->sigset.end());
        pgm.priv->sigset.erase(sig);
    }

    DLLLOCAL static bool setThreadInit(QoreProgram& pgm, const ResolvedCallReferenceNode* n_thr_init,
            ExceptionSink* xsink) {
        return pgm.priv->setThreadInit(n_thr_init, xsink);
    }

    DLLLOCAL static void setScanHolder(QoreProgram& pgm, QoreObject& obj) {
        pgm.priv->setScanHolder(obj);
    }

    DLLLOCAL static void clearScanHolder(QoreProgram& pgm) {
        pgm.priv->clearScanHolder();
    }

    DLLLOCAL static bool setThreadEntryHandler(QoreProgram& pgm, const ResolvedCallReferenceNode* on_enter,
            const ResolvedCallReferenceNode* on_exit, ExceptionSink* xsink) {
        return pgm.priv->setThreadEntryHandler(on_enter, on_exit, xsink);
    }

    DLLLOCAL static bool hasThreadEntryHandlers(const QoreProgram& pgm) {
        return pgm.priv->hasThreadEntryHandlers();
    }

    DLLLOCAL static bool hasOrHadThreadEntryHandlers(const QoreProgram& pgm) {
        return pgm.priv->hasOrHadThreadEntryHandlers();
    }

    DLLLOCAL static QoreThreadEntryHandlers* refThreadEntryHandlers(const QoreProgram& pgm) {
        return pgm.priv->refThreadEntryHandlers();
    }

    DLLLOCAL static ResolvedCallReferenceNode* runtimeGetCallReference(QoreProgram* pgm, const char* name,
            ExceptionSink* xsink) {
        return pgm->priv->runtimeGetCallReference(name, xsink);
    }

    DLLLOCAL static ParseWarnOptions getParseWarnOptions(const QoreProgram* pgm) {
        return pgm->priv->pwo.get();
    }

    //! Returns the warning mask to parse the other files of a separated module with, after its .qm file was parsed
    /** This is the mask the .qm file left: its warning directives (such as \%modern or \%disable-warning) apply to
        the whole module, as its parse options do.  Each file starts from this mask, so a file's own directives apply
        only to that file.  The module loader and qcc both use it, so a module gets the same warnings either way.
    */
    DLLLOCAL static int getModuleFileWarningMask(const QoreProgram* pgm) {
        return pgm->priv->pwo.getWarnMask();
    }

    //! gives the current thread the options and warning mask of a statement while it is initialized (issue #6207)
    /** Links \a frame with the statement's options if they are not the ones in effect already; they are the thread's
        own, which no other thread sees, and end when the frame is unlinked.  Takes no lock and allocates nothing.

        @return true if the frame was linked
    */
    DLLLOCAL static bool linkStatementFrame(const QoreProgram* pgm, const ParseWarnOptions& opts,
            ParseOptionsOverlayFrame& frame) {
        assert(frame.kind == ParseOptionsOverlayFrame::STATEMENT);
        ProgramParseWarnOptions& pwo = pgm->priv->pwo;
        if (pwo.get() == opts) {
            return false;
        }
        frame.po = opts.parse_options;
        frame.warn_mask = opts.warn_mask;
        frame.link(pwo.parse_options);
        return true;
    }

    DLLLOCAL static bool setThreadVarData(QoreProgram* pgm, ThreadProgramData* td, ThreadLocalProgramData* &tlpd,
            bool run) {
        return pgm->priv->setThreadVarData(td, tlpd, run);
    }

    //! returns the thread's local data in the Program if the thread has any, or nullptr; never creates it
    DLLLOCAL static ThreadLocalProgramData* findThreadVarData(QoreProgram* pgm, ThreadProgramData* td) {
        return pgm->priv->findThreadVarData(td);
    }

    //! returns the thread's local data in the Program if the thread is in the Program, or nullptr; never creates it
    DLLLOCAL static ThreadLocalProgramData* findThreadVarDataIfEntered(QoreProgram* pgm, ThreadProgramData* td,
            int tid) {
        return pgm->priv->findThreadVarDataIfEntered(td, tid);
    }

    //! removes the thread's data that setThreadVarData() just created, before any of the Program's code used it
    /** For a first entry whose record in the thread failed (ThreadProgramData::saveProgram(); issue #6198)
    */
    DLLLOCAL static void removeThreadVarData(QoreProgram* pgm, ThreadProgramData* td) {
        pgm->priv->removeThreadVarData(td);
    }

    DLLLOCAL void removeThreadVarData(ThreadProgramData* td) {
        ThreadLocalProgramData* tlpd;
        {
            AutoLocker al(tlock);
            pgm_data_map_t::iterator i = pgm_data_map.find(td);
            assert(i != pgm_data_map.end());
            tlpd = i->second;
            std::lock_guard<std::mutex> cl(threadContainerLock());
            pgm_data_map.erase(i);
        }
        delete tlpd;
    }

    DLLLOCAL static void makeParseException(QoreProgram* pgm, const QoreProgramLocation &loc, QoreStringNode* desc) {
        pgm->priv->makeParseException(loc, "PARSE-EXCEPTION", desc);
    }

    DLLLOCAL static void makeParseException(QoreProgram* pgm, const QoreProgramLocation &loc, const char* err,
            QoreStringNode* desc) {
        pgm->priv->makeParseException(loc, err, desc);
    }

    DLLLOCAL static void makeParseException(QoreProgram* pgm, const QoreProgramLocation& loc, const char* err,
            QoreStringNode* desc, const QoreDiagnosticMetadata& metadata) {
        pgm->priv->makeParseException(loc, err, desc, &metadata);
    }

    DLLLOCAL static const QoreValue parseGetDefine(QoreProgram* pgm, const char* name) {
        bool is_defined;
        return pgm->priv->getDefine(name, is_defined);
    }

    DLLLOCAL static const QoreValue parseGetDefine(QoreProgram* pgm, const char* name, bool& is_defined) {
        return pgm->priv->getDefine(name, is_defined);
    }

    DLLLOCAL static QoreValue runTimeGetDefine(QoreProgram* pgm, const char* name) {
        bool is_defined;
        return pgm->priv->runTimeGetDefine(name, is_defined);
    }

    DLLLOCAL static QoreValue runTimeGetDefine(QoreProgram* pgm, const char* name, bool& is_defined) {
        return pgm->priv->runTimeGetDefine(name, is_defined);
    }

    DLLLOCAL static QoreHashNode* runTimeGetAllDefines(QoreProgram* pgm) {
        return pgm->priv->runTimeGetAllDefines();
    }

    DLLLOCAL static bool parseUnDefine(QoreProgram* pgm, const char* name) {
        return pgm->priv->parseUnDefine(name);
    }

    DLLLOCAL static bool runTimeUnDefine(QoreProgram* pgm, const char* name, ExceptionSink* xsink) {
        return pgm->priv->runTimeUnDefine(name, xsink);
    }

    DLLLOCAL static bool parseIsDefined(QoreProgram* pgm, const char* name) {
        // a conditional on a define that is neither built in (fixed for the library) nor set by the code itself can
        // take another branch where the code is loaded than where it is compiled: a parse option, a library option, or
        // a define that the host set on the Program; an AOT module records it (qore#6351).  A module's Program gets no
        // defines of the loading code (qore#5810), so a define that the library never sets and that the Program does
        // not have is not defined where the module is loaded either: a conditional on it takes the same branch (the
        // loading code re-restricts a module through its parse options only)
        qore_program_private* pp = pgm->priv;
        bool defined = pp->isDefined(name);
        if (pp->builtin_defines.find(name) == pp->builtin_defines.end()
                && pp->source_defines.find(name) == pp->source_defines.end()
                && (defined || pp->libraryMayDefine(name))) {
            pp->load_dependent_parse = true;
        }
        return defined;
    }

    //! records that the parse depends on the environment where the code is loaded (an included file found through an
    //! environment variable or a search path; qore#6351)
    DLLLOCAL static void setLoadDependentParse(QoreProgram* pgm) {
        pgm->priv->load_dependent_parse = true;
    }

    DLLLOCAL static bool runTimeIsDefined(QoreProgram* pgm, const char* name) {
        return pgm->priv->runTimeIsDefined(name);
    }

    //! a define in the Program's source (%define)
    DLLLOCAL static void parseDefine(QoreProgram* pgm, const QoreProgramLocation* loc, const char* str,
            QoreValue val) {
        pgm->priv->parseDefine(loc, str, val, true);
    }

    DLLLOCAL static const std::vector<source_parse_define_t>& getSourceParseDefineRecords(QoreProgram* pgm) {
        return pgm->priv->getSourceParseDefineRecords();
    }

    DLLLOCAL static void recordSourceParseTypeImport(QoreProgram* pgm, const QoreProgramLocation* loc,
            const char* qore_path, const char* type_path, bool hashdecl, bool or_nothing) {
        pgm->priv->recordSourceParseTypeImport(loc, qore_path, type_path, hashdecl, or_nothing);
    }

    DLLLOCAL static const std::vector<source_parse_type_import_t>& getSourceParseTypeImportRecords(
            QoreProgram* pgm) {
        return pgm->priv->getSourceParseTypeImportRecords();
    }

    DLLLOCAL static void recordSourceParseConstantImport(QoreProgram* pgm, const QoreProgramLocation* loc,
            const char* qore_path, const ConstantEntry* entry, bool class_constant) {
        pgm->priv->recordSourceParseConstantImport(loc, qore_path, entry, class_constant);
    }

    DLLLOCAL static const std::vector<source_parse_constant_import_t>& getSourceParseConstantImportRecords(
            QoreProgram* pgm) {
        return pgm->priv->getSourceParseConstantImportRecords();
    }

    DLLLOCAL static void recordSourceParseFunctionImport(QoreProgram* pgm, const QoreProgramLocation* loc,
            const char* qore_path, const char* provider_source_file = nullptr) {
        pgm->priv->recordSourceParseFunctionImport(loc, qore_path, provider_source_file);
    }

    DLLLOCAL static void recordSourceParseMethodImport(QoreProgram* pgm, const QoreProgramLocation* loc,
            const char* qore_path, const char* provider_source_file = nullptr) {
        pgm->priv->recordSourceParseMethodImport(loc, qore_path, provider_source_file);
    }

    DLLLOCAL static const std::vector<source_parse_function_import_t>& getSourceParseFunctionImportRecords(
            QoreProgram* pgm) {
        return pgm->priv->getSourceParseFunctionImportRecords();
    }

    //! Copies parent's reexport-marked imported classes & hashdecls into `child`.
    /** A module's Program inherits no defines of the requiring Program (qore#5810); it inherits these imports for
        symbol resolution.

        Called by ModuleManager's child-Program creation paths
        (\ref loadSeparatedModule / \ref loadUserModuleFromPath /
        \ref loadUserModuleFromSource) to propagate host-application symbols
        the parent explicitly opted to expose for transitively-required
        modules.

        Without this, \c %requires-loaded child Programs start with an empty
        \c thdmap / \c clmap for the parent's host imports.  The closest-to-root
        resolution algorithm in \ref qore_root_ns_private::parseFindHashDeclIntern
        et al. only consults the current Program's index, so the child's parse
        fails on unqualified references to names the host imported (e.g.
        \c TokenInfo from \c OMQ::TokenInfo) — even though the parent had
        them indexed from \c Program::importHashDecl().

        Filter: parent entries with \c isReexport()=true are copied.  This is
        an opt-in mechanism (default false) so module-merged public symbols
        — classes brought in via the parent's own \c %requires that the host
        never asked to re-export — do not propagate and cannot cause diamond
        conflicts with classes the child also resolves through its own
        \c %requires chain.

        Inherited copies inherit the \c reexport flag from the source via the
        cross-program copy ctor, so a multi-level chain (host → A → B → C)
        continues to propagate.

        @since %Qore 3.0
     */
    DLLLOCAL static void inheritParseImports(QoreProgram& child, QoreProgram& parent, ExceptionSink* xsink);

    //! Copies parent's %prepend-module-path / %append-module-path lists into `child`, deduped.
    /** Called by ModuleManager's child-Program creation paths
        (\ref loadSeparatedModule / \ref loadUserModuleFromPath /
        \ref loadUserModuleFromSource), alongside
        \ref inheritParseImports, right after the module's own Program is
        constructed and before its own source is parsed.

        Without this, a required module's own nested \c %requires (including
        \c %requires(reexport) of its own dependencies) resolve against an
        empty per-Program prepend/append list, since the module gets a fresh
        \c QoreProgram unrelated to the importer's.  The module's own
        \c %prepend-module-path / \c %append-module-path directives (if any)
        still take effect afterward and win, since prepends are inserted at
        the front of the list: this call only backfills the importer's lists
        as a fallback ahead of \c QORE_MODULE_DIR / compiled-in defaults, it
        does not override anything the module declares for itself.

        The AOT deserialization path already does the equivalent via
        \c inheritAOTModulePathLists() in QoreAOTRuntime.cpp; this is the
        same fix for the source/interpreted module-loading path.  See
        design/qore-module-structure.md, "Module Search Path".

        @param host_dirs_only true for library code that code that is not trusted loads (or that trusted code loads
        for a restricted target Program): only the directories that the code of a Program that is not trusted did
        not add (see tenant_module_paths) are inherited, so that the names that the library code requests are never
        searched in that code's directories, while those that the host added stay available to it (qore#7908)

        @since %Qore 3.0
     */
    DLLLOCAL static void inheritModulePathLists(QoreProgram& child, QoreProgram& parent, bool host_dirs_only = false);

    //! Copies the module search-path lists that resolve modules for \a parent in this thread into \a child
    /** As inheritModulePathLists(QoreProgram&, QoreProgram&, bool) without \a host_dirs_only; \a parent can be
        nullptr: only the directories of the scopes of AOT modules for no Program are inherited then (see
        QoreModulePathScope), as for a dependency of a library AOT module that code that is not trusted loads, which is
        searched with no Program (qore#6874)

        @since %Qore 3.0
     */
    DLLLOCAL static void inheritModulePathLists(QoreProgram& child, const QoreProgram* parent);

    //! the implementation of inheritModulePathLists(); \a parent can be nullptr
    DLLLOCAL static void inheritModulePathListsIntern(QoreProgram& child, const QoreProgram* parent,
            bool host_dirs_only);

    //! Returns the module search-path lists that resolve modules for \a pgm in this thread
    /** These are the lists of \a pgm, with the directories of the AOT modules whose dependencies this thread is
        resolving for \a pgm (see QoreModulePathScope): the prepended directories of the innermost such module first
        and the appended directories of the outermost first, as nested source modules inherit them.  Without such
        a module, they are the lists of \a pgm.

        @param pgm the Program, or nullptr for none
        @param prepended receives the directories searched before the module path, without duplicates
        @param appended receives the directories searched after the module path, without duplicates
     */
    DLLLOCAL static void getEffectiveModulePathLists(const QoreProgram* pgm, std::vector<std::string>& prepended,
            std::vector<std::string>& appended);

    //! Collects a sorted signature of non-system reexport-marked classes and hashdecls on \a pgm (qore#8988 fu6/fu7 B1)
    /** Always scans \a pgm's root hashdecl and class indexes under RuntimeNamespaceReadLocker using the exact same
        filter as inheritParseImports(), so every route by which a reexport-marked declaration can enter a Program
        (importClass/importHashDecl, inheritParseImports, child-Program inheritance, module export, or AOT restore)
        is reflected in the module-load failure cache key.
    */
    DLLLOCAL static void getReexportImportSignature(const QoreProgram* pgm,
            std::vector<std::tuple<char, std::string, uint64_t>>& out);

    //! Returns the directories that code that is not trusted added to the module search-path lists of \a pgm in this
    //! thread
    /** These are the Program's tenant_module_paths, with the directories of the scopes of AOT modules that code that
        is not trusted chose (see QoreModulePathScope) whose dependencies this thread is resolving for \a pgm

        @param pgm the Program, or nullptr for none
     */
    DLLLOCAL static std::set<std::string> getEffectiveTenantModulePaths(const QoreProgram* pgm);

    //! Returns true if \a dir is a directory that code that is not trusted added to the module search-path lists of
    //! \a pgm in this thread (see getEffectiveTenantModulePaths())
    DLLLOCAL static bool isEffectiveTenantModulePath(const QoreProgram* pgm, const std::string& dir);

    DLLLOCAL static void runTimeDefine(QoreProgram* pgm, const char* str, QoreValue val, ExceptionSink* xsink) {
        pgm->priv->runTimeDefine(str, val, xsink);
    }

    DLLLOCAL static void addParseException(QoreProgram* pgm, ExceptionSink* xsink,
            const QoreProgramLocation* loc = nullptr) {
        assert(xsink);
        pgm->priv->addParseException(*xsink, loc);
        delete xsink;
    }

    DLLLOCAL static void addParseException(QoreProgram* pgm, ExceptionSink& xsink,
            const QoreProgramLocation* loc = nullptr) {
        pgm->priv->addParseException(xsink, loc);
    }

    DLLLOCAL static void exportFunction(QoreProgram* srcpgm, ExceptionSink* xsink, QoreProgram* trgpgm,
            const char* name, const char* new_name = nullptr, bool inject = false) {
        srcpgm->priv->exportFunction(xsink, trgpgm->priv, name, new_name, inject);
    }

    DLLLOCAL static QoreParseOptions parseAddDomain(QoreProgram* pgm, const QoreParseOptions& n_dom) {
        return pgm->priv->parseAddDomain(n_dom);
    }

    //! as parseAddDomain(); \a implied are the restriction classes that an uncontrolled API of \a n_dom is refused for
    //! as well, which are not recorded (see parseAddImpliedDomain(), qore#7832)
    DLLLOCAL static QoreParseOptions parseAddDomain(QoreProgram* pgm, const QoreParseOptions& n_dom, int64 implied) {
        QoreParseOptions rv = pgm->priv->parseAddDomain(n_dom);
        if (implied) {
            rv |= pgm->priv->parseAddImpliedDomain(implied);
        }
        return rv;
    }

    DLLLOCAL static QoreParseOptions getAOTUsedDomain(const QoreProgram& pgm) {
        return pgm.priv->aot_used_dom;
    }

    DLLLOCAL static void addAOTUsedDomain(QoreProgram& pgm, const QoreParseOptions& n_dom) {
        pgm.priv->aot_used_dom |= n_dom;
    }

    DLLLOCAL static QoreParseOptions getAOTInheritedParseOptions(const QoreProgram& pgm) {
        return pgm.priv->aot_inherited_po;
    }

    DLLLOCAL static void setAOTInheritedParseOptions(QoreProgram& pgm, const QoreParseOptions& po) {
        pgm.priv->aot_inherited_po = po;
    }

    //! Records the restrictions that a module parse option mask added to the parse options of a module's Program
    DLLLOCAL static void setModuleMaskAddedParseOptions(QoreProgram& pgm, const QoreParseOptions& po) {
        pgm.priv->module_mask_added = po;
    }

    //! Returns the restrictions that a module parse option mask added to the parse options of a module's Program
    //! while its code is parsed (none otherwise)
    DLLLOCAL static QoreParseOptions getModuleMaskAddedParseOptions(const QoreProgram& pgm) {
        return pgm.priv->module_mask_added;
    }

    //! Records the functional domains that a user module declares in its module header (\c domains)
    /** If \a apply is true (the module is library code: see QoreModuleManager::isTrustedModulePath()), the Program no
        longer has the restrictions of these domains, which it inherited from the Program loading it, nor their parse
        defines, so the module's own code may use them; the code calling the module is still checked against its own
        restrictions.

        @return the restrictions that were removed
    */
    DLLLOCAL static int64 setModuleOwnDomains(QoreProgram& pgm, int64 dom, bool apply) {
        return pgm.priv->setModuleOwnDomainsIntern(dom, apply);
    }

    //! Returns the functional domain bits of \a dom that the parse options of \a pgm do not allow, and records them
    /** as parseAddDomain(); the restrictions that a module header adds for its own code do not apply to the domains
        declared on user code (\a user_declared): the header's \c init and \c del closures may call user code that
        declares a domain, which the code loading the module is checked for when it calls the module; a header closure
        has the domains that the header declares, also when it is written before the domains key (see parseAddDomain())
    */
    DLLLOCAL static QoreParseOptions parseDeniedDomains(QoreProgram* pgm, int64 dom, int64 user_declared,
            int64 implied = 0) {
        QoreParseOptions denied = parseAddDomain(pgm, dom);
        if (denied && user_declared && pgm->priv->mod_header_dom) {
            denied &= ~QoreParseOptions(user_declared & pgm->priv->mod_header_dom & ~(dom & ~user_declared));
        }
        // the restriction classes of an uncontrolled API whose runtime does not enforce them (qore#7832)
        if (implied) {
            denied |= pgm->priv->parseAddImpliedDomain(implied);
        }
        return denied;
    }

    //! Marks the parse initialization of the init and del closures of a module header (see parseAddDomain())
    //! \return the previous value
    DLLLOCAL static bool setModuleHeaderClosureInit(QoreProgram& pgm, bool on) {
        bool prev = pgm.priv->mod_header_closure_init;
        pgm.priv->mod_header_closure_init = on;
        return prev;
    }

    //! Sets the restrictions that a user module header adds to the module's Program while its header is parsed
    DLLLOCAL static void setModuleHeaderDomains(QoreProgram& pgm, int64 dom) {
        pgm.priv->mod_header_dom = dom;
    }

    //! Returns the functional domains that a user module declares in its module header (\c domains)
    DLLLOCAL static int64 getModuleOwnDomains(const QoreProgram& pgm) {
        return pgm.priv->module_own_dom;
    }

    //! Returns the functional domains that a user module declares in its module header and that apply to it, as it is
    //! library code
    DLLLOCAL static int64 getModuleTrustedDomains(const QoreProgram& pgm) {
        return pgm.priv->module_trusted_dom.load(std::memory_order_acquire);
    }

    //! Returns the domains of getModuleTrustedDomains() with a relaxed load, for a decision taken on the value alone
    /** For the capture of the code making a call (qore_caller_code_program(), qore#8634): it reads no data that the
        store of the domains publishes, so the acquire of getModuleTrustedDomains() would order nothing, while it keeps
        the compiler from reusing the Program's private data that the options of the call load next.

        The relief that follows the decision (qore_relieve_module_declared_domains()) lifts the value read here, which
        the capture returns (QoreCallerCode::dom), and does not load the variable again (qore#8778): the variable only
        grows (setModuleOwnDomainsIntern()), and the domains can be applied between the decision and the relief to a
        Program container that trusted code loads a library module into (Program::loadApplyToUserModule()), which can
        already run code; a call made by code of another Program in it whose options are taken before the domains are
        applied is then not relieved by them (fail closed).  The container's own code gets them from its next decision
    */
    DLLLOCAL static QORE_INTERN_ALWAYS_INLINE int64 getModuleTrustedDomainsForDecision(const QoreProgram& pgm) {
        return pgm.priv->module_trusted_dom.load(std::memory_order_relaxed);
    }

    //! Returns the lock that serializes the changes to the parse options of the Program (issue #6078)
    /** Hold it across a read of the options and the change computed from them, so that no other change is lost
        between them; it is recursive, and the changes take it again.
    */
    DLLLOCAL static std::recursive_mutex& getParseOptionsWriteLock(QoreProgram& pgm) {
        return pgm.priv->pwo.parse_options.writeLock();
    }

    DLLLOCAL static QoreParseOptions forceReplaceParseOptions(QoreProgram& pgm, const QoreParseOptions& po) {
        // empties the process-information variables if the change restricts external information; the callers can
        // hold the lock of the options (getParseOptionsWriteLock()) across the call, so the old values are kept until
        // the Program's data are released (no exception sink), and no destructor runs here
        ProcessInfoRestrictionGuard pirg(*pgm.priv);
        std::lock_guard<std::recursive_mutex> lg(pgm.priv->pwo.parse_options.writeLock());
        QoreParseOptions rv = pgm.priv->pwo.parse_options.loadShared();
        // the restrictions that the Program locked are kept: the Program of a module that is not library code keeps
        // those of the code that loaded it, which no module parse option mask strips (qore#7860); po_mutex after the
        // write lock (see po_mutex)
        QoreParseOptions keep;
        {
            std::lock_guard<std::mutex> po_guard(pgm.priv->po_mutex);
            if (pgm.priv->po_locked) {
                keep = pgm.priv->locked_restrictions & ~lockedMayDisable();
            }
        }
        // nor does a Program locked for the DEBUGGER domain get the options that make it hold it (qore#8782)
        QoreParseOptions drop;
        if (pgm.priv->po_debugger_locked.load(std::memory_order_acquire)) {
            drop = debuggerDomainOptions();
        }
        // the options that a directive set and that the replacement keeps are still the code's own (issue #6382)
        pgm.priv->directive_compat &= po;
        pgm.priv->directive_disabled_modern_implied &= ~po;
        pgm.priv->storeOwnParseOptions(withImplications(po | keep) & ~drop);
        pgm.priv->noteOwnOptionsChanged();
        pgm.priv->syncExecModeWithParseOptions();
        return rv;
    }

    //! Returns the warning mask of the parse action in progress in the Program, or 0 if it has no warning sink
    /** @note must be called by the thread that holds the parse lock of the Program
    */
    DLLLOCAL static int getParseWarningMask(const QoreProgram& pgm) {
        return pgm.priv->warnSink ? pgm.priv->pwo.getWarnMask() : 0;
    }

    //! Returns the warning sink of the parse action in progress in the Program if it has warnings enabled and a
    //! warning sink separate from its exception sink, otherwise nullptr
    /** Used by the module loader to report its own warnings about the modules that the \c %%requires and
        \c %%try-module directives load, which have no warning sink of their own (see
        qore_report_module_load_warning() in ModuleManager.cpp).  A parse action whose warnings are raised in its
        exception sink, as for a user module loaded without a warning sink of its own, where warnings are errors,
        has none.

        @note must be called by the thread that holds the parse lock of the Program
    */
    DLLLOCAL static ExceptionSink* getSeparateParseWarningSink(const QoreProgram& pgm) {
        const qore_program_private* p = pgm.priv;
        if (!p->warnSink || !p->pwo.getWarnMask() || p->warnSink == p->parseSink) {
            return nullptr;
        }
        return p->warnSink;
    }

    //! Raises a warning of the module loader in the warning sink of the parse action in progress in the Program
    /** @param pgm the Program being parsed
        @param wsink the warning sink of the parse action, as returned by getSeparateParseWarningSink()
        @param loc the location of the parse directive that loaded the module
        @param err the warning code
        @param arg the argument of the warning; ownership is taken
        @param desc the description of the warning; ownership is taken

        @note must be called by the thread that holds the parse lock of the Program
    */
    DLLLOCAL static void raiseModuleLoadWarning(QoreProgram& pgm, ExceptionSink& wsink,
            const QoreProgramLocation& loc, const char* err, QoreStringNode* arg, QoreStringNode* desc) {
        SimpleRefHolder<QoreStringNode> arg_holder(arg);
        SimpleRefHolder<QoreStringNode> desc_holder(desc);
        assert(&wsink == pgm.priv->warnSink);
        if (pgm.priv->collect_diagnostics) {
            pgm.priv->diagnostics.push_back(QoreDiagnostic(false, err, -1, loc, desc->c_str()));
        }
        QoreException* ne = new ParseException(loc, err, desc_holder.release());
        if (pgm.priv->collect_diagnostics) {
            pgm.priv->markDiagnostic(*ne);
        }
        ne->arg = arg_holder.release();
        qore_exception_sink_ops(wsink).raiseException(ne);
    }

    DLLLOCAL static void makeParseWarning(QoreProgram* pgm, const QoreProgramLocation &loc, int code,
            const char* warn, const char* fmt, ...) {
        //printd(5, "QP::mPW(code: %d, warn: '%s', fmt: '%s') priv->pwo.warn_mask: %d priv->warnSink: %p %s\n", code,
        //    warn, fmt, priv->pwo.warn_mask, priv->warnSink,
        //    priv->warnSink && (code & priv->pwo.warn_mask) ? "OK" : "SKIPPED");
        if (!pgm || !pgm->priv->warnSink || !(code & pgm->priv->pwo.getWarnMask())) {
            return;
        }

        // the description is owned until the exception takes it, as the steps before can fail (qore#8452)
        SimpleRefHolder<QoreStringNode> desc(new QoreStringNode);
        while (true) {
            va_list args;
            va_start(args, fmt);
            int rc = desc->vsprintf(fmt, args);
            va_end(args);
            if (!rc) {
                break;
            }
        }
        if (pgm->priv->collect_diagnostics) {
            pgm->priv->diagnostics.push_back(QoreDiagnostic(false, warn, code, loc, desc->c_str()));
        }
        QoreException *ne = new ParseException(loc, warn, desc.release());
        if (pgm->priv->collect_diagnostics) {
            pgm->priv->markDiagnostic(*ne);
        }
        qore_exception_sink_ops(pgm->priv->warnSink).raiseException(ne);
    }

    DLLLOCAL static void makeParseWarning(QoreProgram* pgm, const QoreProgramLocation& loc, int code,
            const char* warn, QoreStringNode* n_desc) {
        // the description is owned until the exception takes it, as the steps before can fail (qore#8452)
        SimpleRefHolder<QoreStringNode> desc(n_desc);
        //printd(5, "QoreProgram::makeParseWarning(code: %d, warn: '%s', desc: '%s') priv->pwo.warn_mask: %d "
        //    "priv->warnSink: %p %s\n", code, warn, desc->c_str(), priv->pwo.warn_mask, priv->warnSink,
        //    priv->warnSink && (code & priv->pwo.warn_mask) ? "OK" : "SKIPPED");
        if (!pgm || !pgm->priv->warnSink || !(code & pgm->priv->pwo.getWarnMask())) {
            return;
        }

        if (pgm->priv->collect_diagnostics) {
            pgm->priv->diagnostics.push_back(QoreDiagnostic(false, warn, code, loc, desc->c_str()));
        }
        QoreException *ne = new ParseException(loc, warn, desc.release());
        if (pgm->priv->collect_diagnostics) {
            pgm->priv->markDiagnostic(*ne);
        }
        qore_exception_sink_ops(pgm->priv->warnSink).raiseException(ne);
    }

    //! Raises a parse warning and attaches structured metadata when diagnostic collection is enabled
    DLLLOCAL static void makeParseWarning(QoreProgram* pgm, const QoreProgramLocation& loc, int code,
            const char* warn, QoreStringNode* n_desc, const QoreDiagnosticMetadata& metadata) {
        // the description is owned until the exception takes it, as the steps before can fail (qore#8452)
        SimpleRefHolder<QoreStringNode> desc(n_desc);
        if (!pgm || !pgm->priv->warnSink || !(code & pgm->priv->pwo.getWarnMask())) {
            return;
        }

        if (pgm->priv->collect_diagnostics) {
            pgm->priv->diagnostics.push_back(QoreDiagnostic(false, warn, code, loc, desc->c_str(), &metadata));
        }
        QoreException* ne = new ParseException(loc, warn, desc.release());
        if (pgm->priv->collect_diagnostics) {
            pgm->priv->markDiagnostic(*ne);
        }
        qore_exception_sink_ops(pgm->priv->warnSink).raiseException(ne);
    }

    //! records that AOT code compiled without debugging is registered into the Program (qore#7676)
    /** see qore_aot_note_code_without_debugging()
    */
    DLLLOCAL void noteAotCodeWithoutDebugging(const char* label) {
        if (!aot_without_debugging.load(std::memory_order_acquire)) {
            {
                std::lock_guard<std::mutex> l(aot_without_debugging_lock);
                if (aot_without_debugging_label.empty()) {
                    // fork() waits for the change (see recordLock())
                    std::lock_guard<std::mutex> rl(threadContainerLock());
                    aot_without_debugging_label = label && *label ? label : "<unknown>";
                }
            }
            // sequentially consistent with the attach (attachDebug()): one of the two sees the other
            aot_without_debugging.store(true, std::memory_order_seq_cst);
        }
        // registered while a debugger is attached: the warning is given at the Program's next debugger event, as
        // the code that registers it can hold the locks of the module manager, under which the debugger's code must
        // not run (qore#7789)
        if (dpgm.load(std::memory_order_seq_cst) && !aot_warning_given.load(std::memory_order_acquire)) {
            aot_warning_pending.store(true, std::memory_order_release);
        }
    }

    //! gives the debugger that has just been attached to the Program the warning for its AOT code compiled without
    //! debugging (qore#7676, qore#7789), if it has any; called by the thread that attached it, without locks
    DLLLOCAL void warnDebuggerOnAttach(ExceptionSink* xsink) {
        // sequentially consistent with noteAotCodeWithoutDebugging(): one of the two sees the other
        if (aot_without_debugging.load(std::memory_order_seq_cst)) {
            giveAotWarning(xsink);
        }
    }

    //! gives the debugger the warning for AOT code registered while it is attached, at a debugger event of the
    //! Program (qore#7789); an exception of the debugger's code is discarded, as it would be raised to the debugged
    //! code
    DLLLOCAL void deliverPendingDebuggerWarning() {
        if (aot_warning_pending.load(std::memory_order_relaxed)
                && aot_warning_pending.exchange(false, std::memory_order_acq_rel)) {
            ExceptionSink xsink2;
            giveAotWarning(&xsink2);
            xsink2.clear();
        }
    }

    //! gives the debugger the warning for the Program's AOT code compiled without debugging, once for the Program
    DLLLOCAL void giveAotWarning(ExceptionSink* xsink);

    //! attaches the debug program
    /** @param n_dpgm the debug program
        @param record records the Program in the debug program; called with the stripe lock of the debug program
        held, under which the Program's debug program is set as well, so that a child process created with fork()
        gets the two consistent (see recordLock())

        @return the number of the attachment that this one replaces, or 0 (see dbg_attachment)
    */
    template <typename F>
    DLLLOCAL uint64_t attachDebug(const qore_debug_program_private* n_dpgm, F record) {
        printd(5, "qore_program_private::attachDebug(n_dpgm: %p), dpgm: %p\n", n_dpgm,
            dpgm.load(std::memory_order_relaxed));
        AutoLocker al(tlock);
        //QoreAutoRWWriteLocker arwl(&lck_debug_program);
        uint64_t replaced = dbg_attachment;

        {
            // the record and the Program's debug program are one change for fork(); the stripe lock is a leaf lock,
            // held only around them (see recordLock())
            std::lock_guard<std::mutex> rl(recordLock(n_dpgm));
            record();
            if (dpgm.load(std::memory_order_relaxed) == n_dpgm)
                return 0;
            if (!dpgm.load(std::memory_order_relaxed)) {
                qore_aot_debug_program_change(true);
            }
            // sequentially consistent with noteAotCodeWithoutDebugging(): one of the two sees the other
            dpgm.store(const_cast<qore_debug_program_private*>(n_dpgm), std::memory_order_seq_cst);
            dbg_attachment = ++last_dbg_attachment;
        }
        // the warning for AOT code of the Program compiled without debugging is given by the caller, without the
        // locks (qore_debug_program_private::addProgram(), qore#7789)
        // the IR interpreter no longer inlines the calls of this Program's methods (issue #6473); after the store, and
        // under tlock, but not under the stripe lock, as it takes the lock of the inline sites
        qore_ir_suspend_inline_states(&dpgm);
        printd(5, "qore_program_private::attachDebug, dpgm: %p, pgm_data_map: size:%d\n",
            dpgm.load(std::memory_order_relaxed), (int)(pgm_data_map.size()));
        for (auto& i : pgm_data_map) {
            // an entry without data was cleared (see clearProgramThreadData())
            if (!i.second) {
                continue;
            }
            // a new debugger is offered every thread (#3293)
            i.second->dbgClearDontAttach();
            if (!i.first->canRunDebugCallbacks()) {
                continue;
            }
            i.second->dbgPendingAttach();
            i.second->dbgBreak();
        }
        return replaced;
    }

    //! returns true if the debug program debugs the Program: the one that was added last does
    DLLLOCAL bool isDebuggedBy(const qore_debug_program_private* p) const {
        return dpgm.load(std::memory_order_acquire) == p;
    }

    //! returns the number of the current attachment of the debug program, or 0 if it does not debug the Program
    DLLLOCAL uint64_t getDebugAttachment(const qore_debug_program_private* p) {
        AutoLocker al(tlock);
        return isDebuggedBy(p) ? dbg_attachment : 0;
    }

    //! detaches the debug program
    /** @param n_dpgm the debug program
        @param unrecord removes the Program from the debug program; called with the stripe lock of the debug program
        held, under which the Program's debug program is cleared as well (see attachDebug())

        If another debug program was attached after it, that one stays attached

        @return the number of the attachment that ends, or 0 if it ended when the debug program was replaced
    */
    template <typename F>
    DLLLOCAL uint64_t detachDebug(const qore_debug_program_private* n_dpgm, F unrecord) {
        printd(5, "qore_program_private::detachDebug(n_dpgm: %p), dpgm: %p\n", n_dpgm,
            dpgm.load(std::memory_order_relaxed));
        AutoLocker al(tlock);
        //QoreAutoRWWriteLocker arwl(&lck_debug_program);
        assert(n_dpgm);
        {
            // see attachDebug()
            std::lock_guard<std::mutex> rl(recordLock(n_dpgm));
            unrecord();
            // the debugger that was added last debugs the Program (see attachDebug())
            if (n_dpgm != dpgm.load(std::memory_order_relaxed)) {
                return 0;
            }
            if (dpgm.exchange(nullptr, std::memory_order_release)) {
                qore_aot_debug_program_change(false);
            }
            // a warning not given yet is not given to the debugger that is detached; the next one gets it at its attach,
            // as the warning has not been given (it is given once for the Program, qore#7676)
            aot_warning_pending.store(false, std::memory_order_release);
        }
        printd(5, "qore_program_private::detachDebug, dpgm: %p, pgm_data_map: size:%d\n",
            dpgm.load(std::memory_order_relaxed), (int)(pgm_data_map.size()));
        for (auto& i : pgm_data_map) {
            // an entry without data was cleared (see clearProgramThreadData())
            if (!i.second) {
                continue;
            }
            // the debugger's wish ends with it (#3293)
            i.second->dbgClearDontAttach();
            if (!i.first->canRunDebugCallbacks()) {
                continue;
            }
            i.second->dbgPendingDetach();
        }
        // debug_program_counter may be non zero to finish pending calls. Just this instance cannot be deleted, it's
        // satisfied in the destructor
        return std::exchange(dbg_attachment, 0);
    }

    DLLLOCAL void onAttach(DebugRunStateEnum& rs, const AbstractStatement*& rts, ExceptionSink* xsink);
    DLLLOCAL void onDetach(DebugRunStateEnum& rs, const AbstractStatement*& rts, ExceptionSink* xsink);
    DLLLOCAL void onStep(const StatementBlock* blockStatement, const AbstractStatement* statement, unsigned bkptId, int& flow, DebugRunStateEnum& rs, const AbstractStatement*& rts, ExceptionSink* xsink);
    DLLLOCAL void onFunctionEnter(const StatementBlock* statement, DebugRunStateEnum& rs, const AbstractStatement*& rts, ExceptionSink* xsink);
    DLLLOCAL void onFunctionExit(const StatementBlock* statement, QoreValue& returnValue, DebugRunStateEnum& rs, const AbstractStatement*& rts, ExceptionSink* xsink);
    DLLLOCAL void onException(const AbstractStatement* statement, DebugRunStateEnum& rs, const AbstractStatement*& rts, ExceptionSink* xsink);
    DLLLOCAL void onExit(const StatementBlock* statement, QoreValue& returnValue, DebugRunStateEnum& rs, const AbstractStatement*& rts, ExceptionSink* xsink);
    //! the stop of a thread for data breakpoints whose watched values changed (qore#5565)
    DLLLOCAL void onDataBreakpoint(const AbstractStatement* statement, const QoreListNode* hits,
            DebugRunStateEnum& rs, const AbstractStatement*& rts, ExceptionSink* xsink);
    //! data breakpoints of local variables that ended with the scope of their variables (qore#5565)
    DLLLOCAL void onDataBreakpointExpired(const QoreListNode* ids, ExceptionSink* xsink);
    //! gives the debugger the changes of watched values made by writers that cannot be stopped (qore#5565)
    DLLLOCAL void onDataBreakpointForeignChange(const AbstractStatement* statement, const QoreListNode* hits,
            ExceptionSink* xsink);

    //! the data breakpoints of the Program (qore#5565); cleared when the Program leaves its debugger
    QoreDataWatchRegistry data_watches;

    //! raises the debugger's exit event of Program::run() with the value it returns, which the debugger can replace;
    //! called in the Program's context, after its top-level code or exec class has run (#3401)
    DLLLOCAL void dbgRunExit(QoreValue& rv, ExceptionSink* xsink);

    //! true if the statement is the Program's top-level block: the statement of the exit event of its run (#3401)
    DLLLOCAL static bool isTopLevelBlock(const QoreProgram* pgm, const AbstractStatement* statement) {
        return statement && statement == &pgm->priv->sb;
    }

    //! Returns the threads that run the code of the Program, also those that run other code that its code called, as
    //! the code of a module or of a debugger callback
    DLLLOCAL std::set<int> getThreadsInProgram() const {
        std::set<int> rv;
        std::vector<int> fast_tids;
        AutoLocker al(plock);
        for (auto& i : tidmap) {
            rv.insert(i.first);
        }
        // the threads in the Program with a fast entry (see fastEnter())
        fastEntryTidsIntern(fast_tids);
        rv.insert(fast_tids.begin(), fast_tids.end());
        return rv;
    }

    //! offers a thread that the debugger did not want to the debugger again; returns false if the thread has no data
    //! in the Program (#3293)
    DLLLOCAL bool attachThread(int tid) {
        AutoLocker al(tlock);
        for (auto& i : pgm_data_map) {
            if (i.first->gettid() == tid) {
                // an entry without data was cleared (see clearProgramThreadData())
                if (!i.second) {
                    return false;
                }
                i.second->dbgClearDontAttach();
                return true;
            }
        }
        return false;
    }

    DLLLOCAL int breakProgramThread(int tid) {
        printd(5, "qore_program_private::breakProgramThread(), this: %p, tid: %d\n", this, q_gettid());
        // a thread that runs other code that the Program's code called, as a debugger callback or a module, stops at
        // the next statement of the Program, as it is a thread of the Program
        std::set<int> in_program = getThreadsInProgram();
        AutoLocker al(tlock);
        for (auto& i : pgm_data_map) {
            if (i.first->gettid() == tid) {
                // an entry without data was cleared (see clearProgramThreadData())
                if (!i.second || !i.first->canRunDebugCallbacks() || !in_program.count(tid)) {
                    return -1;
                }
                i.second->dbgBreak();
                return 0;
            }
        }
        return -1;
    }

    //! requests or checks the jump of a thread that the debugger stopped before a statement (qore#5566)
    /** @return 0 for OK, -1 if the jump is refused, with the reason in \a reason
    */
    DLLLOCAL int jumpThread(int tid, const AbstractStatement* target, std::string& reason, bool check_only) {
        std::set<int> in_program = getThreadsInProgram();
        AutoLocker al(tlock);
        for (auto& i : pgm_data_map) {
            if (i.first->gettid() == tid) {
                if (!i.second || !i.first->canRunDebugCallbacks() || !in_program.count(tid)) {
                    break;
                }
                return i.second->dbgSetJump(target, reason, check_only);
            }
        }
        reason = "the thread is not active in the Program or cannot run debugger callbacks";
        return -1;
    }

    DLLLOCAL bool breakProgram() {
        printd(5, "qore_program_private::breakProgram(), this: %p\n", this);
        // see breakProgramThread()
        std::set<int> in_program = getThreadsInProgram();
        AutoLocker al(tlock);
        bool rv = false;
        for (auto& i : pgm_data_map) {
            if (!i.second || !i.first->canRunDebugCallbacks() || !in_program.count(i.first->gettid())) {
                continue;
            }
            i.second->dbgBreak();
            rv = true;
        }
        return rv;
    }

    //! Assigns \a bkpt to the Program if it is still assigned to \a expected_old, the Program that the caller checked
    //! (ProgramControl::assignBreakpoint(); qore#9569)
    /** @param expected_old the Program that the caller checked (it holds a reference to it), or nullptr if the
        breakpoint was assigned to no Program or to one that is not registered (whose last reference was released):
        then a registered Program that it is assigned to now was not checked

        @return 0 if the breakpoint was assigned (or is already assigned to the Program), -1 if an exception was
        raised, 1 if the breakpoint was assigned to another Program meanwhile (nothing changed but, possibly, its
        unassignment from \a expected_old): the caller checks the Program that it is assigned to now and calls again
    */
    DLLLOCAL int assignBreakpointIf(QoreBreakpoint* bkpt, qore_program_private* expected_old, ExceptionSink* xsink) {
        if (!checkAllowDebugging(xsink)) {
            return -1;
        }
        if (expected_old) {
            if (expected_old == this) {
                return bkpt->getPgm() == this ? 0 : 1;
            }
            // the Program of the breakpoint is written with the breakpoint lock of that Program held: it cannot
            // change from expected_old while the lock is held
            QoreAutoRWWriteLocker al(&expected_old->lck_breakpoint);
            if (bkpt->getPgm() != expected_old) {
                return 1;
            }
            {
                // fork() waits for the change (see recordLock())
                std::lock_guard<std::mutex> rl(expected_old->threadContainerLock());
                expected_old->breakpointList.remove(bkpt);
                qore_breakpoint_ops(bkpt).unassignAllStatements();
            }
            bkpt->pgm = nullptr;
            // the caller holds a reference to the breakpoint: not the last one
            bkpt->deref();
        } else {
            qore_program_private* old;
            {
                // a Program read from a breakpoint with the registry lock held exists until it is released (see
                // qore_breakpoint_ops::getReferencedProgramImpl())
                QoreAutoRWReadLocker al(&lck_programMap);
                old = bkpt->getPgm();
                if (old == this) {
                    return 0;
                }
                // assigned meanwhile to a Program that the caller did not check
                if (old && isRegisteredIntern(old->pgm)) {
                    return 1;
                }
            }
            // a Program that is not registered (its last reference was released): unassigned as before
            if (old) {
                bkpt->assignProgram(nullptr, nullptr);
            }
        }
        QoreAutoRWWriteLocker al(&lck_breakpoint);
        {
            // fork() waits for the change (see recordLock())
            std::lock_guard<std::mutex> rl(threadContainerLock());
            // assigned by another thread meanwhile: the caller checks that Program first
            qore_program_private* none = nullptr;
            if (!bkpt->pgm.compare_exchange_strong(none, this, std::memory_order_acq_rel)) {
                return 1;
            }
            QORE_DBG_RECORD_CHANGE(QPRS_BREAKPOINTS, this);
            breakpointList.push_back(bkpt);
            // the record and its reference are one change for fork()
            bkpt->ref();
        }
        return 0;
    }

    DLLLOCAL void assignBreakpoint(QoreBreakpoint* bkpt, ExceptionSink *xsink) {
        if (!bkpt || this == bkpt->pgm) return;
        if (!checkAllowDebugging(xsink))
                return;
        if (bkpt->pgm) {
            bkpt->assignProgram(nullptr, nullptr);
        }
        QoreAutoRWWriteLocker al(&lck_breakpoint);
        {
            // fork() waits for the change (see recordLock())
            std::lock_guard<std::mutex> rl(threadContainerLock());
            QORE_DBG_RECORD_CHANGE(QPRS_BREAKPOINTS, this);
            breakpointList.push_back(bkpt);
            // the record and its reference are one change for fork()
            bkpt->pgm = this;
            bkpt->ref();
        }
    }

    DLLLOCAL void deleteAllBreakpoints() {
        QoreAutoRWWriteLocker al(&lck_breakpoint);
        while (true) {
            QoreBreakpoint* b;
            {
                // each breakpoint leaves the list before its reference is released, which can free it; fork() waits
                // for the change (see recordLock()), and the stripe lock is not held while the breakpoint is
                // released, which takes the lock of all breakpoints
                std::lock_guard<std::mutex> rl(threadContainerLock());
                if (breakpointList.empty()) {
                    break;
                }
                b = breakpointList.front();
                breakpointList.pop_front();
                qore_breakpoint_ops(b).unassignAllStatements();
            }
            b->pgm = nullptr;
            b->deref();
        }
    }

    DLLLOCAL void getBreakpoints(QoreBreakpointList_t &bkptList) {
        QoreAutoRWReadLocker al(&lck_breakpoint);
        bkptList.clear();
        for (QoreBreakpointList_t::iterator it = breakpointList.begin(); it != breakpointList.end(); ++it) {
            bkptList.push_back(*it);
            (*it)->ref();
        }
    }

    DLLLOCAL void getStatementBreakpoints(const AbstractStatement* statement, QoreBreakpointList_t &bkptList) {
        QoreAutoRWReadLocker al(&lck_breakpoint);
        bkptList.clear();
        if (statement->breakpoints) {
            for (std::list<QoreBreakpoint*>::iterator it = statement->breakpoints->begin(); it != statement->breakpoints->end(); ++it) {
                bkptList.push_back(*it);
                (*it)->ref();
            }
        }
    }

    DLLLOCAL inline unsigned onCheckBreakpoint(const AbstractStatement* statement, ExceptionSink* xsink) {
        QoreAutoRWReadLocker al(&lck_breakpoint);
        const QoreBreakpoint* b = statement->getBreakpoint();
        if (b != nullptr) {
            return b->getBreakpointId();
        } else {
            return 0;
        }
    }

    DLLLOCAL unsigned long getStatementId(const AbstractStatement* statement) const {
        AutoLocker al(&plock);
        if (!statement)
            return 0;
        ReverseStatementIdMap_t::const_iterator i = reverseStatementIds.find((AbstractStatement*) statement);
        if (i == reverseStatementIds.end())
            return 0;
        return i->second;
    }

    DLLLOCAL AbstractStatement* resolveStatementId(unsigned long statementId) const {
        AutoLocker al(&plock);
        if (statementId == 0 || statementId > statementIds.size())
            return nullptr;
        return statementIds[statementId-1];
    }

    //! gives the IDs of the statements that start on \a line of \a file, in the order of their registration
    DLLLOCAL void getStatementIdsAtLine(const char* file, int line, std::vector<unsigned long>& ids) const {
        AutoLocker al(&plock);
        for (size_t i = 0; i < statementIds.size(); ++i) {
            const AbstractStatement* stmt = statementIds[i];
            if (stmt && stmt->loc && stmt->loc->start_line == line && stmt->loc->getFile()
                    && !strcmp(stmt->loc->getFile(), file)) {
                ids.push_back(i + 1);
            }
        }
    }

    DLLLOCAL void getRegisteredStatementLocations(std::vector<const QoreProgramLocation*>& locs) const {
        AutoLocker al(&plock);
        locs.reserve(locs.size() + statementIds.size());
        for (const AbstractStatement* stmt : statementIds) {
            if (stmt && stmt->loc) {
                locs.push_back(stmt->loc);
            }
        }
    }

    DLLLOCAL QoreListNode* getStatementIds(ExceptionSink* xsink) const {
        ReferenceHolder<QoreListNode> rv(new QoreListNode(bigIntTypeInfo), xsink);
        AutoLocker al(&plock);
        for (size_t i = 0; i < statementIds.size(); ++i) {
            if (statementIds[i]) {
                rv->push(static_cast<int64>(i + 1), xsink);
                assert(!*xsink);
            }
        }
        return rv.release();
    }

    DLLLOCAL qore_program_id_t getProgramId() const {
        return programId;
    }

    //! the counter of the runtime hashdecls that code of the Program created and that exist now (qore#8764)
    /** Each runtime hashdecl keeps the counter alive, so that it can be released after the Program is deleted
    */
    DLLLOCAL const std::shared_ptr<std::atomic<uint64_t>>& getRuntimeHashDeclCounter() const {
        return runtime_hashdecl_count;
    }

    //! Returns @ref true only for the first caller, so cleanup callbacks run once per Program
    DLLLOCAL bool takeCleanupCallbackFlag() {
        return !pgm_cleanup_called.exchange(true);
    }

    // called locked
    DLLLOCAL void clearNamespaceData(ExceptionSink* xsink) {
        if (ns_vars) {
            return;
        }
        assert(RootNS);
        ns_vars = true;
        // Notify registered modules while the namespaces are still intact, so they can drop
        // anything they cache that this Program's namespaces own.  This is the single point that
        // every teardown path funnels through (waitForTerminationAndClear(), del(), and the
        // module/AOT paths), and the ns_vars guard above makes it fire exactly once per Program.
        qore_call_program_cleanup_callback(pgm);
        // delete all global variables, etc
        // this call can only be made once
        qore_root_ns_private::clearData(*RootNS, xsink);
    }

    //! Moves the ID that the next Program gets forward to the given ID; returns the ID it would have had
    /** IDs are never reused, so the ID is not moved back: an ID before the next one is ignored.  For tests of IDs
        beyond 32 bits (dbg_set_next_program_id()).
    */
    DLLLOCAL static qore_program_id_t setNextProgramId(qore_program_id_t next) {
        QoreAutoRWWriteLocker al(&lck_programMap);
        qore_program_id_t rv = programIdCounter;
        if (next > programIdCounter) {
            programIdCounter = next;
        }
        return rv;
    }

    //! returns the host attestation mask of the registered Program with the given ID, or 0 (qore#8257)
    /** A registered Program is alive while the registry lock is held (see unregisterLastReference())
    */
    DLLLOCAL static uint64_t getAttestationMaskById(qore_program_id_t programId) {
        QoreAutoRWReadLocker al(&lck_programMap);
        programid_to_program_map_t::iterator i = programid_to_program_map.find(programId);
        return i == programid_to_program_map.end() ? 0
            : get(*i->second)->attestation_mask.load(std::memory_order_acquire);
    }

    //! returns the registered Program with the given ID without a reference, or nullptr
    /** The Program can be used only while the caller holds a reference to it; see getReferencedProgram()
    */
    DLLLOCAL static QoreProgram* resolveProgramId(qore_program_id_t programId) {
        printd(5, "qore_program_private::resolveProgramId(" QLLD ")\n", (int64)programId);
        QoreAutoRWReadLocker al(&lck_programMap);
        programid_to_program_map_t::iterator i = programid_to_program_map.find(programId);
        return i == programid_to_program_map.end() ? nullptr : i->second;
    }

    //! returns the registered Program with the given ID with a reference for the caller, or nullptr
    /** A registered Program has references: it leaves the registry when its last reference is released, under the
        registry lock, where the reference is taken here (see unregisterLastReference())
    */
    DLLLOCAL static QoreProgram* getReferencedProgram(qore_program_id_t programId) {
        QoreAutoRWReadLocker al(&lck_programMap);
        programid_to_program_map_t::iterator i = programid_to_program_map.find(programId);
        if (i == programid_to_program_map.end()) {
            return nullptr;
        }
        i->second->ref();
        return i->second;
    }

    //! returns a new ProgramControl object for the given Program, or nullptr if the Program has no references
    /** The object holds its own reference to the Program.  ProgramControl objects are not cached: a cached object
        could be found after its last reference had been released and while it is being destroyed.

        @param p a Program whose memory is valid: one that is running the calling thread's code or that the caller
        holds a reference to, or one read from a breakpoint while the registry lock is held (see
        QoreBreakpoint::getReferencedProgram())
    */
    DLLLOCAL static QoreObject* getProgramControl(QoreProgram* p) {
        {
            QoreAutoRWReadLocker al(&lck_programMap);
            if (!isRegisteredIntern(p)) {
                return nullptr;
            }
            p->ref();
        }
        return new QoreObject(QC_PROGRAMCONTROL, getProgram(), p);
    }

    //! returns True if the given Program is registered, i.e. it has references; the registry lock must be held
    DLLLOCAL static bool isRegisteredIntern(const QoreProgram* p) {
        programid_to_program_map_t::const_iterator i = programid_to_program_map.find(p->priv->programId);
        return i != programid_to_program_map.end() && i->second == p;
    }

    //! releases the last reference of the Program if the given one is the last one
    /** The Program leaves the registry as its reference count reaches zero, with the registry lock held, so that a
        registered Program always has references and a lookup, which takes its reference with the lock held, never
        finds a Program whose last reference has been released.  References that are not the last one are released
        without the lock.

        @return true if the last reference was released
    */
    DLLLOCAL bool derefUnregister();

    DLLLOCAL bool checkAllowDebugging(ExceptionSink *xsink) {
        if (pwo.parse_options & PO_NO_DEBUGGING) {
            if (xsink) {
                xsink->raiseException("DEBUGGING", "program does not provide internal data for debugging");
            }
            return false;
        } else {
            return true;
        }
    }

    DLLLOCAL void addStatementToIndexIntern(name_section_sline_statement_map_t* statementIndex, const char* key, AbstractStatement* statement, int offs, const char* section, int sectionOffs);
    DLLLOCAL AbstractStatement* findIndexedStatementForLocation(const QoreProgramLocation& loc) const;
    DLLLOCAL static void registerStatement(QoreProgram* pgm, AbstractStatement* statement, bool addToIndex);
    DLLLOCAL QoreHashNode* getSourceIndicesIntern(name_section_sline_statement_map_t* statementIndex, ExceptionSink* xsink) const;
    DLLLOCAL QoreHashNode* getSourceLabels(ExceptionSink* xsink) {
        return getSourceIndicesIntern(&statementByLabelIndex, xsink);
    }
    DLLLOCAL QoreHashNode* getSourceFileNames(ExceptionSink* xsink) {
        return getSourceIndicesIntern(&statementByFileIndex, xsink);
    }

    DLLLOCAL AbstractStatement* getStatementFromIndex(const char* name, int line,
            const QoreProgramLocation* span = nullptr) {
        printd(5, "qore_program_private::getStatementFromIndex('%s',%d), this: %p, file#: %d, label#: %d\n", name, line, this, (int)(statementByFileIndex.size()), (int)(statementByLabelIndex.size()));
        AutoLocker al(&plock);
        name_section_sline_statement_map_t::const_iterator it;
        if (statementByFileIndex.empty()) {
            return nullptr;
        }
        bool addOffs = true;
        if (!name || *name == '\0') {
            if (statementByFileIndex.size() != 1)
                return nullptr;
            it = statementByFileIndex.begin();
        } else {
            size_t l = strlen(name);
            it = statementByFileIndex.find(name);
            if (it == statementByFileIndex.end()) {
                it = statementByLabelIndex.find(name);  // label only full name match
                if (it == statementByLabelIndex.end()) {

                // did not find exact match so try a heuristic
                it = statementByFileIndex.begin();
                while (it != statementByFileIndex.end()) {
                    size_t k = strlen(it->first);
                    if (k >= l) {
                        if (strcmp(name, it->first + k - l) == 0) {
                            // match against suffix following '/'
                            if (k == l /* should not happen as it is full match*/ || name[0] == '/' || it->first[k-l-1] == '/') {
                            break;
                            }
                        }
                    }
                    ++it;
                }
                if (it == statementByFileIndex.end()) {
                    // the file can be given with another path than it was parsed with, such as an absolute path
                    // for a file parsed with a relative path, as an IDE gives it
                    QoreString abs_name(name);
                    q_normalize_path(abs_name);
                    for (it = statementByFileIndex.begin(); it != statementByFileIndex.end(); ++it) {
                        if (it->second->abs_path == abs_name.c_str()) {
                            break;
                        }
                    }
                }
                if (it == statementByFileIndex.end()) {
                    printd(5, "qore_program_private::getStatementFromIndex('%s',%d) no suffix match, this: %p\n", name, line, this);
                    return nullptr;
                }
                printd(5, "qore_program_private::getStatementFromIndex('%s',%d) found by file suffix match, this: %p\n", name, line, this);
                } else {
                    addOffs = false;
                    printd(5, "qore_program_private::getStatementFromIndex('%s',%d) found by label full match, this: %p\n", name, line, this);
                }
            } else {
                printd(5, "qore_program_private::getStatementFromIndex('%s',%d) found by file full match, this: %p\n", name, line, this);
            }
        }
        if (span && span->start_column >= 0) {
            if (auto* match = it->second->findSpan(line, *span)) {
                return match;
            }
        }
        sline_statement_map_t *ssm = &it->second->statementMap;
        printd(5, "qore_program_private::getStatementFromIndex('%s',%d) found '%s', this: %p, ssm#: %d\n", name, line, it->first, this, (int)(ssm->size()));
        if (ssm->size() == 0)
            return nullptr;

        sline_statement_map_t::iterator li = ssm->upper_bound(line);
        if (li == ssm->begin()) {
            printd(5, "qore_program_private::getStatementFromIndex('%s',%d) no statement found by line #1, this: %p\n", name, line, this);
            return nullptr;
        }
        --li;
        int ln = li->first;
        int minnl = -1;
        AbstractStatement* st = nullptr;
        while (true) {
            // find the nearest statement, i.e. statement with smallest num of lines
            if (ln != li->first) {
                break;
                // we do not try to find outer statement when looking for line behind inner statement
            }
            if (li->second.statement->loc->start_line + (addOffs ? li->second.statement->loc->offset : 0) <= line && li->second.statement->loc->end_line + (addOffs ? li->second.statement->loc->offset : 0) >= line) {
                int n = li->second.statement->loc->end_line - li->second.statement->loc->start_line;
                if (minnl >= 0) {
                    if (n < minnl) {
                        minnl = n;
                        st = li->second.statement;
                    }
                } else {
                    minnl = n;
                    st = li->second.statement;
                }
                if (minnl == 0)
                    break;
            }
            if (li == ssm->begin())
                break;
            --li;
        }
        if (st) {
            printd(5, "qore_program_private::getStatementFromIndex('%s',%d) statement:('file':%s,source:%s,offset:%d,line:%d-%d), this: %p\n", name, line, st->loc->getFile(), st->loc->getSource(), st->loc->offset, st->loc->start_line, st->loc->end_line, this);
        } else {
            printd(5, "qore_program_private::getStatementFromIndex('%s',%d) no statement found by line #2, this: %p\n", name, line, this);
        }
        return st;
    }

    //! Returns the IDs of the statements of a line in the order of their columns
    /** The line is resolved as with getStatementFromIndex(); if a statement starts on it, all statements that start
        on it are returned, otherwise the statement that contains it

        @param name the name or label of the source
        @param line the line to find the statements of
        @param xsink if an error occurs, the Qore-language exception info is added here

        @return the statement IDs, or nullptr if the operation was cancelled
    */
    DLLLOCAL QoreListNode* findStatementIds(const char* name, int line, ExceptionSink* xsink);

    //! Returns the block that starts at a line of a file, for the step event of the start of a block whose block is
    //! not known, as in the debug IR of AOT code
    /** The line index has the first statement of each line, which is not the block on a line such as
        <tt>while (x) {}</tt>; the blocks are found from the registered statements and cached

        @param file the file of the location
        @param line the absolute line
        @param end_line the absolute end line of the block, if known; then the block with these lines is returned,
        as more than one block can start at a line

        @return the registered block that starts at the line and ends at \a end_line, or the innermost registered
        block that starts at the line if there is none or \a end_line is negative, as in the statement index of an
        AOT program, which has one entry for each line that a statement starts at; nullptr if no block starts at the
        line
    */
    DLLLOCAL const StatementBlock* getBlockFromIndex(const char* file, int line, int end_line = -1);

    //! Returns the calls of a statement that a debugger can step into
    /** @param statement_id the ID of the statement
        @param xsink if an error occurs, the Qore-language exception info is added here

        @return a list of StepInTargetInfo hashes, or nullptr if an exception was raised

        @see ProgramControl::getStepInTargets()
    */
    DLLLOCAL QoreListNode* getStepInTargets(int64 statement_id, ExceptionSink* xsink);

    DLLLOCAL int serialize(ExceptionSink* xsink, StreamWriter& sw);
    DLLLOCAL int deserialize(ExceptionSink* xsink, StreamReader& sr);

    DLLLOCAL void deferCodeInitialization(DeferredCodeObject* o) {
        std::lock_guard<std::mutex> lg(dset_lock);
        // fork() waits for the change (see recordLock())
        std::lock_guard<std::mutex> rl(threadContainerLock());
        dset.insert(o);
    }

    //! removes an object from the code whose initialization is deferred
    /** called when the object is initialized or freed before the commit initializes it, so that the set holds only
        objects that exist and are not initialized: an object can be freed before the commit (ex: the expression of
        the value of an enum member that calls a closure, which initializes it, is freed once evaluated), or a parse
        can be rolled back and the set initialized by the commit of a later parse (qore#9207); it can be called in
        another thread than the parse (a thread that code run by the parse started, issue #6243)
    */
    DLLLOCAL void removeDeferredCode(DeferredCodeObject* o) {
        std::lock_guard<std::mutex> lg(dset_lock);
        dset_t::iterator i = dset.find(o);
        if (i != dset.end()) {
            // fork() waits for the change (see recordLock())
            std::lock_guard<std::mutex> rl(threadContainerLock());
            dset.erase(i);
        }
    }

    DLLLOCAL int initDeferredCode();

    //! Returns true if a switch case that needs evaluation is evaluated when the parse is committed
    /** An expression and a closure that is initialized after the commit have no commit of their own
    */
    DLLLOCAL bool defersCaseValues() const {
        return code_pending && !expression_mode && !QoreDeferredCodeInitHelper::isCommitted(this);
    }

    //! adds a switch statement with case values that the commit of the pending code computes; returns its key
    DLLLOCAL std::pair<uint64_t, uint64_t> deferSwitch(SwitchStatement* s) {
        std::lock_guard<std::mutex> lg(dset_lock);
        // fork() waits for the change (see recordLock())
        std::lock_guard<std::mutex> rl(threadContainerLock());
        std::pair<uint64_t, uint64_t> key(commit_serial, deferred_switch_count++);
        deferred_switches.emplace(key, s);
        return key;
    }

    //! removes a switch statement that is deleted before the commit
    DLLLOCAL void removeDeferredSwitch(const std::pair<uint64_t, uint64_t>& key) {
        std::lock_guard<std::mutex> lg(dset_lock);
        // fork() waits for the change (see recordLock())
        std::lock_guard<std::mutex> rl(threadContainerLock());
        deferred_switches.erase(key);
    }

    //! Records a switch case whose value can hold an object; false if the Program has released the case values
    /** The Program deletes the objects that only its constants and its switch cases hold (deleteConstantOnlyObjects()),
        and releases the value (releaseCaseValues()), while its code can still run
    */
    DLLLOCAL bool addCaseValue(const QoreDeferredCaseValueNode* n);

    //! Forgets a switch case that is deleted
    DLLLOCAL void removeCaseValue(const QoreDeferredCaseValueNode* n);

    //! Returns true if there are recorded case values
    DLLLOCAL bool hasCaseValues();

    //! Appends the recorded case values to \a l, without references
    DLLLOCAL void collectCaseValues(std::vector<QoreValue>& l);

    //! Releases the recorded case values, in the order in which they were recorded
    DLLLOCAL void releaseCaseValues(ExceptionSink* xsink);

    //! computes the case values of the switch statements that were added with the given commit serial
    DLLLOCAL void commitDeferredSwitches(uint64_t serial);

    //! Makes the missing return check of the variant wait for the end of the initialization of the code of the
    //! parse, if the parse is initializing it; returns true if the check waits (issue #5940)
    DLLLOCAL bool deferMissingReturnCheck(const UserVariantBase* uvb) {
        return missing_return_checks.defer(uvb);
    }

    //! Returns the missing return checks of the Program and the analysis of its code that they keep (issue #5940)
    DLLLOCAL QoreMissingReturnChecks& getMissingReturnChecks() {
        return missing_return_checks;
    }

    //! returns new ProgramControl objects for all Programs that have references
    DLLLOCAL static QoreListNode* getAllQoreObjects(ExceptionSink *xsink) {
        std::vector<QoreProgram*> programs;
        {
            QoreAutoRWReadLocker al(&lck_programMap);
            programs.reserve(programid_to_program_map.size());
            for (auto& i : programid_to_program_map) {
                i.second->ref();
                programs.push_back(i.second);
            }
        }
        // each object takes over the reference taken above
        ReferenceHolder<QoreListNode> l(new QoreListNode(QC_PROGRAMCONTROL->getTypeInfo()), xsink);
        for (QoreProgram* p : programs) {
            (*l)->push(new QoreObject(QC_PROGRAMCONTROL, getProgram(), p), nullptr);
        }
        return l.release();
    }

    // Release any remaining program instances at shutdown.
    DLLLOCAL static void cleanupAllPrograms(ExceptionSink* xsink);

private:
    mutable QoreCounter debug_program_counter;  // number of thread calls to debug program instance.
    DLLLOCAL void init(QoreProgram* n_pgm, const QoreParseOptions& n_parse_options,
            const AbstractQoreZoneInfo* n_TZ = QTZM.getLocalZoneInfo()) {
    }

    // only called from parseSetTimeZone
    DLLLOCAL void mergeParseException(ExceptionSink &xsink) {
        if (parseSink)
            parseSink->assimilate(xsink);
        else {
            if (!pendingParseSink)
                pendingParseSink = new ExceptionSink;
            pendingParseSink->assimilate(xsink);
        }
    }

    // Atomic so the lock-free JIT debug-step gate (issue #5352) and hasDebuggerAttached()
    // can read it concurrently with attachDebug()/detachDebug() (which write under tlock)
    // without a data race; relaxed ordering compiles to a plain aligned load/store.
    std::atomic<qore_debug_program_private*> dpgm{nullptr};
    //! the number of the current attachment of a debug program, or 0 if there is none; under tlock
    /** Each attachment has its own number: it identifies the owner of a data breakpoint, also when the same debug
        program is attached again
    */
    uint64_t dbg_attachment = 0;
    //! the number of the last attachment in the process
    inline static std::atomic<uint64_t> last_dbg_attachment{0};
    //! set once AOT code compiled without debugging is registered into the Program (noteAotCodeWithoutDebugging())
    std::atomic<bool> aot_without_debugging{false};
    //! set once the warning for that code has been given to a debugger (giveAotWarning()): it is given once for the
    //! Program (qore#7676)
    std::atomic<bool> aot_warning_given{false};
    //! set when such code is registered while a debugger is attached, for the Program's next debugger event
    //! (deliverPendingDebuggerWarning()); cleared when the debugger is detached
    std::atomic<bool> aot_warning_pending{false};
    //! the label of the first binary compiled without debugging registered into the Program
    std::string aot_without_debugging_label;
    //! protects aot_without_debugging_label
    std::mutex aot_without_debugging_lock;
    QoreRWLock lck_breakpoint; // to protect breakpoint manipulation
    QoreBreakpointList_t breakpointList;

    // index source filename/label -> line -> statement
    name_section_sline_statement_map_t statementByFileIndex;
    name_section_sline_statement_map_t statementByLabelIndex;

    // statementId to AbstractStatement resolving
    typedef std::vector<AbstractStatement*> StatementVector_t;
    StatementVector_t statementIds;
    //! the blocks of AOT closures, by location, which the debugger's events of their debug IR are given with; owned
    /** see getAOTClosureDebugBlock(); protected by plock
    */
    typedef std::map<const QoreProgramLocation*, StatementBlock*> aot_closure_debug_block_map_t;
    aot_closure_debug_block_map_t aot_closure_debug_blocks;
    //! the statements made by addAOTDebugStatement(); owned, protected by plock
    std::vector<std::unique_ptr<StatementBlock>> aot_debug_statements;
    //! the blocks found by getBlockFromIndex(), by file and line; cleared when a statement is registered
    std::map<std::tuple<std::string, int, int>, const StatementBlock*> blockIndexCache;

    // to get statementId
    typedef std::map<AbstractStatement*, unsigned long> ReverseStatementIdMap_t;
    ReverseStatementIdMap_t reverseStatementIds;

    // for deferred code initialization while parsing constants
    typedef std::set<DeferredCodeObject*> dset_t;
    dset_t dset;
    //! the switch statements with case values that the commit computes, by the commit serial of their parse and in the
    //! order of their parse initialization
    typedef std::map<std::pair<uint64_t, uint64_t>, SwitchStatement*> deferred_switch_map_t;
    deferred_switch_map_t deferred_switches;
    //! the second part of the next key of deferred_switches
    uint64_t deferred_switch_count = 0;
    //! the switch cases whose values can hold an object, in the order in which they were recorded (addCaseValue())
    typedef std::map<uint64_t, const QoreDeferredCaseValueNode*> case_value_map_t;
    case_value_map_t case_values;
    //! the last key of case_values
    uint64_t case_value_count = 0;
    //! true once the case values have been released: none is recorded any more
    bool case_values_released = false;
    //! the lock of dset, deferred_switches and case_values
    std::mutex dset_lock;

    //! the missing return checks of the code that the parse is initializing (issue #5940)
    QoreMissingReturnChecks missing_return_checks;

public:
    //! A read of a top-level local variable (without "our") inside a user function body before any assignment (qore#10491)
    struct TopLevelThreadRead {
        const LocalVar* lvar;
        const QoreProgramLocation* loc;
        bool in_deferred;
    };

    //! A direct thread start of a user function recorded during parseInit (qore#10491)
    struct ThreadStartCheck {
        const QoreFunction* func;
        const AbstractQoreFunctionVariant* variant;
        size_t call_arg_count;
        bool has_arg_count;
        const QoreProgramLocation* loc;
        const char* spawn_kind;
    };

    //! Per-function stack tracker active while parse-initializing a user function body (qore#10491)
    struct ActiveTopLevelReadTracker {
        const UserVariantBase* uvb;
        int entry_deferred_depth;
        std::unordered_set<const LocalVar*> assigned;
        std::vector<TopLevelThreadRead> reads;
    };

    ActiveTopLevelReadTracker* active_top_level_tracker = nullptr;
    std::unordered_map<const UserVariantBase*, std::vector<TopLevelThreadRead>> top_level_thread_reads;
    std::vector<ThreadStartCheck> thread_start_checks;

    DLLLOCAL void clearThreadTopLevelVarChecks() noexcept {
        active_top_level_tracker = nullptr;
        top_level_thread_reads.clear();
        thread_start_checks.clear();
    }

    DLLLOCAL void runThreadTopLevelVarChecks();

    DLLLOCAL static void recordBackgroundThreadStart(QoreProgram* pgm, QoreValue exp, const QoreProgramLocation* loc);
    DLLLOCAL static void recordCallableThreadStart(QoreProgram* pgm, QoreValue arg0, size_t call_arg_count,
        const QoreProgramLocation* loc, const char* spawn_kind);

    struct ThreadTopLevelVarCheckHelper {
        qore_program_private& pp;
        DLLLOCAL explicit ThreadTopLevelVarCheckHelper(qore_program_private& pp) : pp(pp) {
            pp.clearThreadTopLevelVarChecks();
        }
        DLLLOCAL ~ThreadTopLevelVarCheckHelper() {
            pp.clearThreadTopLevelVarChecks();
        }
    };

    struct ActiveTopLevelReadTrackerScope {
        qore_program_private* pp;
        ActiveTopLevelReadTracker* prev;
        ActiveTopLevelReadTracker tracker;
        bool active;

        DLLLOCAL ActiveTopLevelReadTrackerScope(QoreProgram* pgm, const UserVariantBase* uvb, int deferred_depth)
                : pp(pgm ? qore_program_private::get(*pgm) : nullptr),
                  prev(pp ? pp->active_top_level_tracker : nullptr),
                  tracker{uvb, deferred_depth, {}, {}},
                  active(pp && uvb && (pp->pwo.getWarnMask() & QP_WARN_UNASSIGNED_VARIABLE)) {
            if (pp) {
                pp->active_top_level_tracker = active ? &tracker : nullptr;
            }
        }

        DLLLOCAL ~ActiveTopLevelReadTrackerScope() {
            if (pp) {
                pp->active_top_level_tracker = prev;
                if (active && !tracker.reads.empty()) {
                    auto& dst = pp->top_level_thread_reads[tracker.uvb];
                    for (const auto& r : tracker.reads) {
                        if (r.in_deferred && tracker.assigned.count(r.lvar)) {
                            continue;
                        }
                        dst.push_back(r);
                    }
                    if (dst.empty()) {
                        pp->top_level_thread_reads.erase(tracker.uvb);
                    }
                }
            }
        }
    };

    /**
        get safely debug program pointer. The debug program instance itself must exist. It's not a matter of
        locking as the flow goes to QoreDebugProgram
        instance and may stay a very long time.
    */

    DLLLOCAL void detachFromDebugProgram(ExceptionSink* xsink);

    DLLLOCAL qore_debug_program_private* getDebugProgram(AutoQoreCounterDec& ad, AutoQoreCounterDec& dpgm_ad);

    // lck_breakpoint lock should be aquired
    DLLLOCAL bool isBreakpointRegistered(const QoreBreakpoint* bkpt) const {
        return std::find(breakpointList.begin(), breakpointList.end(), bkpt) != breakpointList.end();
    }
    friend class QoreBreakpoint;
    friend class qore_breakpoint_ops;

    //! all Program instances, from their construction to their destruction, for fixupAllAfterFork() only
    /** No reference is taken from this set: a Program without references stays in it until it is destroyed
    */
    typedef std::set<QoreProgram*> qore_program_set_t;
    static qore_program_set_t& qore_program_set;
    //! the registered Programs: those with references, by ID; see derefUnregister()
    typedef std::unordered_map<qore_program_id_t, QoreProgram*> programid_to_program_map_t;
    static programid_to_program_map_t& programid_to_program_map;
    static QoreRWLock& lck_programMap; // to protect program list manipulation

public:
    //! registers a debug program, so that it is made consistent in a child process created with fork()
    DLLLOCAL static void registerDebugProgram(qore_debug_program_private* dp);
    //! removes a debug program from the registry
    DLLLOCAL static void unregisterDebugProgram(qore_debug_program_private* dp);

    //! makes the Program consistent in a child process created with fork(), where only the forking thread exists
    /** Its locks can be held by threads that do not exist in the child, so they are initialized again, and its
        thread counts keep only the forking thread, so that the end of the Program does not wait for the other
        threads; see QoreForkHandlers.h

        @param tid the TID of the thread that called fork(), or -1 for a thread unknown to Qore
        @param tpd the forking thread's Program data, or nullptr
    */
    DLLLOCAL void fixupAfterFork(int tid, ThreadProgramData* tpd);

    //! calls fixupAfterFork() for every Program; the Program registry lock is held (see QoreForkHandlers.h)
    DLLLOCAL static void fixupAllAfterFork(int tid, ThreadProgramData* tpd);

    //! Adds the user modules (source and AOT) imported into every Program whose namespace data is not cleared
    /** Called at teardown by QoreModuleManager::delUser() after the namespace data of every user and AOT module
        Program has been cleared, when no other thread runs Qore code: a Program that still holds data then is owned
        by code outside the module Programs, such as a Program that a binary module creates (the jni module's global
        context Program) and deletes when the module is deleted; its data can hold objects of the classes of the
        modules imported into it

        @param features the names of the modules imported are added to this set
    */
    DLLLOCAL static void getUserFeaturesOfProgramsWithData(strset_t& features);

    //! the Program registry lock (lck_programMap), for the fork handlers
    DLLLOCAL static QoreRWLock& getProgramMapLock() {
        return lck_programMap;
    }

    //! the global breakpoint list lock, for the fork handlers
    DLLLOCAL static QoreRWLock& getBreakpointLockForFork();

private:
    static qore_program_id_t programIdCounter;   // to generate programId
    //! set by registerProgram(); 0 before (unregisterFailedProgram() removes only an entry of this Program; qore#8772)
    qore_program_id_t programId = 0;
};

//! returns true if the Program holds the code of a user module; see qore_program_is_module()
/** Runs on every call of a user variant (see qore_set_user_call_runtime_po_override()), so it is inlined where the
    Program's private data is known
*/
DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool qore_program_is_module_inline(const QoreProgram* pgm) {
    return pgm && qore_program_private::getParseOptions(*pgm).hasAny(QoreParseOptions(PO_IN_MODULE));
}

//! sets the runtime parse options override for a call of a user variant
/** - a variant that runs in a Program other than the one that defined it runs with the executing Program's options
      forced into its runtime parse options;
    - the code of a user module (a function or a method of the module, which runs in the module's Program) runs with
      the module's options and, for a sandboxed caller only, also with the restrictions of its caller, except for the
      options of get_module_own_access_parse_options(), which are those of the module's Program (see
      qore_get_module_call_runtime_po_override()); a call of module code by code of the same module keeps the
      override that is in effect (see runtime_module_call_override_in_effect());
    - otherwise any override of the caller is cleared for the call.

    Every path that calls a user variant applies it in the same way, so that the call behaves as it does with the AST
    interpreter.

    @param helper the helper that sets the override, created without one; it sets none if the call keeps the
    thread's override
    @param exec_pgm the Program that the variant runs in, or nullptr for the Program that defined it
    @param uvb the variant
    @param caller_po the effective options of the code making the call, or nullptr if they are those of \a caller_pgm
    (see runtime_get_effective_parse_options_for()), which are then determined only if they are needed
    @param caller_pgm the Program making the call, before the call switched to \a exec_pgm
*/
DLLLOCAL QORE_INTERN_ALWAYS_INLINE void qore_set_user_call_runtime_po_override(
        RuntimeParseOptionsOverrideHelper& helper, const QoreProgram* exec_pgm, const UserVariantBase* uvb,
        const QoreParseOptions* caller_po, const QoreProgram* caller_pgm) {
    // the usual case: code that is not module code runs in the Program that defined it and clears the caller's
    // override
    if ((!exec_pgm || exec_pgm == uvb->pgm) && !qore_program_is_module_inline(uvb->pgm)) {
        helper.setCleared();
        return;
    }
    qore_set_user_call_runtime_po_override_slow(helper, exec_pgm, uvb, caller_po, caller_pgm);
}

//! Sets and restores the runtime parse-option override for a native/JIT user call (shared by JITRuntime and
//! QoreNativeMethodContext)
class QoreRtUserCallOverrideHelper {
public:
    //! \a caller_pgm is the Program the call was made from, before it switched to \a exec_pgm
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreRtUserCallOverrideHelper(QoreProgram* exec_pgm, const UserVariantBase* uvb,
            QoreProgram* caller_pgm) {
        qore_set_user_call_runtime_po_override(helper, exec_pgm, uvb, nullptr, caller_pgm);
    }

    //! Same as above, reusing \a td and skipping the save/restore when the thread's override state is already cleared
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreRtUserCallOverrideHelper(ThreadData* td, QoreProgram* exec_pgm,
            const UserVariantBase* uvb, QoreProgram* caller_pgm) {
        if ((!exec_pgm || exec_pgm == uvb->pgm) && !qore_program_is_module_inline(uvb->pgm)) {
            helper.setClearedIfNeeded(td);
            return;
        }
        qore_set_user_call_runtime_po_override_slow(helper, exec_pgm, uvb, nullptr, caller_pgm);
    }

    //! restores the override of the caller (the helper's restore() is inline): inline in every fast call
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE ~QoreRtUserCallOverrideHelper() {
    }

private:
    RuntimeParseOptionsOverrideHelper helper;
};

//! sets the receiver type of a call for its frame (execJITWithDeopt(), QoreNativeMethodContext)
/** The constructor and the destructor are always inlined: when this type replaced the function-local struct of
    execJITWithDeopt() to be shared with QoreNativeMethodContext, without it, GCC 15 made every fast-call frame that
    inlines execJITWithDeopt() (try_dispatch_method_fast_borrow(), qore_rt_call_fast() and the other fast call
    paths) 16 bytes larger, which each level of a recursion of interpreted code pays (issue #7514)
*/
struct QoreRtReceiverTypeInfoGuard {
    const QoreTypeInfo* old = nullptr;
    bool restore = false;
    bool unsafe = false;

    QORE_INTERN_ALWAYS_INLINE explicit QoreRtReceiverTypeInfoGuard(const QoreTypeInfo* ti) {
        if (ti) {
            old = runtime_set_receiver_type_info(ti);
            restore = true;
            // a parameterized receiver: the frame holds types read through it (issue #6419)
            if (QoreParameterizedClassTypeInfo::isUnsafeReceiver(ti)) {
                unsafe = true;
                qore_type_unsafe_frame_add(1);
            }
        }
    }

    QORE_INTERN_ALWAYS_INLINE ~QoreRtReceiverTypeInfoGuard() {
        if (restore) {
            runtime_set_receiver_type_info(old);
            if (unsafe) {
                qore_type_unsafe_frame_add(-1);
            }
        }
    }
};

//! Gives the current thread the parse options and warning mask of a statement while it is initialized
/** They are the parsing thread's own (a ParseOptionsOverlayFrame::STATEMENT frame): other threads see the Program's own
    options meanwhile, and nothing is restored when they end (issue #6207).
*/
class ParseWarnHelper {
public:
    DLLLOCAL ParseWarnHelper(const ParseWarnOptions& new_opts) : pgm(getProgram()) {
        if (pgm && qore_program_private::linkStatementFrame(pgm, new_opts, frame)) {
#ifdef DEBUG
            qore_dbg_parse_scope_begin(pgm, "statement");
#endif
        }
    }

    DLLLOCAL ~ParseWarnHelper() {
        if (frame.isLinked()) {
            frame.unlink();
#ifdef DEBUG
            qore_dbg_parse_scope_end(pgm, "statement");
#endif
        }
    }

    ParseWarnHelper(const ParseWarnHelper&) = delete;
    ParseWarnHelper& operator=(const ParseWarnHelper&) = delete;

private:
    QoreProgram* pgm;
    ParseOptionsOverlayFrame frame{ParseOptionsOverlayFrame::STATEMENT};
};

typedef std::map<QoreProgram*, qore_program_private*> qore_program_map_t;
class QoreDebugProgram;

//! Returns true if a call on \a obj would be refused with OBJECT-ALREADY-DELETED (qore#10126)
DLLLOCAL bool qore_object_refuses_call(const QoreObject& obj);

class qore_debug_program_private {
private:
    //! Holds the callback object reference across a debugger callback and releases the debugger call
    //! count in the safe order (qore#9831):
    //! - For a QoreDebugProgramWithQoreObject (callback_obj != nullptr), dpgm_ad is released BEFORE
    //!   qo->deref(xsink) with no further touch of `this` or `dpgm`: another thread waiting in
    //!   DebugProgram::destructor() can safely free `dpgm` while our strong ref keeps `qo` allocated,
    //!   and if `qo->deref(xsink)` drops the last reference on THIS thread and enters
    //!   DebugProgram::destructor(), debug_program_counter is already 0 so waitForZero() does not
    //!   self-deadlock.
    //! - For a pure C++ QoreDebugProgram subclass (callback_obj == nullptr), derefForCallback() runs
    //!   before dpgm_ad is released so `dpgm` stays alive through derefForCallback().
    class CallbackGuard {
    public:
        DLLLOCAL CallbackGuard(qore_debug_program_private* n_priv, AutoQoreCounterDec& n_dpgm_ad,
                ExceptionSink* n_xsink)
                : qo(n_priv->callback_obj), dpgm(qo ? nullptr : n_priv->dpgm),
                  dpgm_ad(n_dpgm_ad), xsink(n_xsink) {
            if (qo) {
                // Hold a weak reference across qo->ref() so an abandoning deleter racing with
                // references 0->1 cannot release the last weak reference before customRefIntern()
                // takes its own weak reference (qore#9831).
                qo->tRef();
                qo->ref();
                qo->tDeref();
                // If the last external reference was already dropped (in_destructor) or qo is already
                // OS_DELETED before our ref() ran, qo->evalMethod() would fail with OBJECT-ALREADY-DELETED
                // and print an unhandled exception from the callback's local ExceptionSink (qore#10126).
                if (qore_object_refuses_call(*qo)) {
                    active = false;
                }
            } else {
                dpgm->refForCallback();
            }
        }

        DLLLOCAL bool isActive() const {
            return active;
        }

        DLLLOCAL ~CallbackGuard() {
            if (qo) {
                dpgm_ad.dec();
                if (xsink) {
                    qo->deref(xsink);
                } else {
                    ExceptionSink xsink2;
                    qo->deref(&xsink2);
                    xsink2.clear();
                }
            } else {
                if (xsink) {
                    dpgm->derefForCallback(xsink);
                } else {
                    ExceptionSink xsink2;
                    dpgm->derefForCallback(&xsink2);
                    xsink2.clear();
                }
                dpgm_ad.dec();
            }
        }

    private:
        QoreObject* qo;
        QoreDebugProgram* dpgm;
        AutoQoreCounterDec& dpgm_ad;
        ExceptionSink* xsink;
        bool active = true;
    };

public:
    DLLLOCAL qore_debug_program_private(QoreDebugProgram* n_dpgm) : dpgm(n_dpgm) {
        qore_program_private::registerDebugProgram(this);
    }

    //! Records the owning QoreObject for a QoreDebugProgramWithQoreObject (qore#9831)
    DLLLOCAL static void setCallbackObject(QoreDebugProgram* dpgm, QoreObject* qo) {
        dpgm->priv->callback_obj = qo;
    }

    //! Counts an active callback on this debugger's counter under the Program's tlock (qore#9831)
    DLLLOCAL void incCallCount(AutoQoreCounterDec& dpgm_ad) {
        dpgm_ad.inc(&debug_program_counter);
    }

    DLLLOCAL ~qore_debug_program_private() {
        assert(qore_program_map.empty());
        qore_program_private::unregisterDebugProgram(this);
    }

    //! makes the debug program consistent in a child process created with fork(), where only the forking thread exists
    /** Its lock can be held by a thread that does not exist in the child, and its count of calls in progress keeps
        only the calls of the forking thread (see QoreForkCountedHold); its list of Programs is consistent, as it is
        changed under the stripe lock (see qore_program_private_base::recordLock())
    */
    DLLLOCAL void fixupAfterFork() {
        qore_rwlock_ops(tlock).reinitAfterFork();
        qore_counter_ops(debug_program_counter).reinitAfterFork(
            static_cast<int>(QoreForkCountedHold::countOwn(&debug_program_counter)));
    }

    DLLLOCAL void addProgram(QoreProgram* pgm, ExceptionSink *xsink) {
        if (!pgm->priv->checkAllowDebugging(xsink))
            return;
        bool refused;
        // the number of the attachment of the debugger that this one replaces, or 0
        uint64_t replaced = 0;
        {
            QoreAutoRWWriteLocker al(&tlock);
            qore_program_map_t::iterator i = qore_program_map.find(pgm);
            printd(5, "qore_debug_program_private::addProgram(), this: %p, pgm: %p, found: %d\n", this, pgm,
                (int)(i != qore_program_map.end()));
            bool known = i != qore_program_map.end();
            if (known && pgm->priv->isDebuggedBy(this)) {
                return;  // debugs the Program already
            }
            // a call that still runs in another thread when the object of the debugger is deleted attaches no Program
            // any more: nothing would detach it
            refused = object_deleted;
            if (!refused) {
                replaced = attachProgramUnlocked(pgm, known);
            }
        }
        if (refused) {
            xsink->raiseException("OBJECT-ALREADY-DELETED", "cannot add a Program to a debugger whose object was "
                "deleted");
            return;
        }
        // the data breakpoints end with the attachment of the debugger that added them (qore#5565)
        if (replaced) {
            pgm->priv->data_watches.clear(replaced);
        }
        // the warning for the Program's AOT code compiled without debugging, in the thread that adds the Program,
        // without the locks, as it calls the debugger (qore#7789); the reference of the map keeps the Program
        pgm->priv->warnDebuggerOnAttach(xsink);
    }

    DLLLOCAL void removeProgram(QoreProgram* pgm) {
        uint64_t ended;
        {
            QoreAutoRWWriteLocker al(&tlock);
            qore_program_map_t::iterator i = qore_program_map.find(pgm);
            printd(5, "qore_debug_program_private::removeProgram(), this: %p, pgm: %p, found: %d\n", this, pgm,
                (int)(i != qore_program_map.end()));
            if (i == qore_program_map.end())
                return;
            ended = pgm->priv->detachDebug(this, [this, i] () {
                qore_program_map.erase(i);
            });
        }
        releaseRemoved(pgm, ended);
        // onDetach will not be executed as program is removed
    }

    DLLLOCAL void removeAllPrograms() {
        printd(5, "qore_debug_program_private::removeAllPrograms(), this: %p\n", this);
        // one Program at a time, so that nothing is allocated
        while (true) {
            QoreProgram* pgm;
            uint64_t ended;
            {
                QoreAutoRWWriteLocker al(&tlock);
                qore_program_map_t::iterator i = qore_program_map.begin();
                if (i == qore_program_map.end()) {
                    break;
                }
                pgm = i->first;
                ended = pgm->priv->detachDebug(this, [this, i] () {
                    qore_program_map.erase(i);
                });
            }
            releaseRemoved(pgm, ended);
        }
    }

    //! Raises SANDBOX-ISOLATION-ERROR and returns -1 if a Program that the debugger of \a dpgm is bound to is
    //! refused by the isolation of the thread's trusted build (qore#6958)
    DLLLOCAL static int checkProgramIsolation(QoreDebugProgram* dpgm, ExceptionSink* xsink) {
        return dpgm->priv->checkProgramIsolation(xsink);
    }

    //! refuses a change of every Program that the debugger debugs to code that the debugging API may not change it
    //! for (see qore_program_control_check_change(), qore#6948)
    DLLLOCAL static int checkProgramChange(QoreDebugProgram* dpgm, const char* what, ExceptionSink* xsink) {
        return dpgm->priv->checkProgramChange(what, xsink);
    }

    //! requests or checks the jump of a stopped thread to a statement (qore#5566)
    DLLLOCAL static int jumpThread(QoreDebugProgram* dpgm, QoreProgram* pgm, int tid, unsigned long statement_id,
            std::string& reason, bool check_only = false) {
        return dpgm->priv->jumpThread(pgm, tid, statement_id, reason, check_only);
    }

    DLLLOCAL int checkProgramChange(const char* what, ExceptionSink* xsink) {
        // referenced under the lock and checked after it is released, as in checkProgramIsolation()
        std::vector<QoreProgram*> pgms;
        {
            QoreAutoRWReadLocker al(&tlock);
            pgms.reserve(qore_program_map.size());
            for (auto& i : qore_program_map) {
                i.first->ref();
                pgms.push_back(i.first);
            }
        }
        int rc = 0;
        for (QoreProgram* pgm : pgms) {
            if (!rc && qore_program_control_check_change(pgm, what, xsink)) {
                rc = -1;
            }
            pgm->deref(xsink);
        }
        return rc;
    }

    DLLLOCAL int checkProgramIsolation(ExceptionSink* xsink) {
        // nothing to check outside a trusted build that a tenant entered
        if (!qore_sandbox_isolation_active()) {
            return 0;
        }
        // referenced under the lock and checked after it is released: a check does not run under the lock that
        // the callbacks of the debugger take
        std::vector<QoreProgram*> pgms;
        {
            QoreAutoRWReadLocker al(&tlock);
            pgms.reserve(qore_program_map.size());
            for (auto& i : qore_program_map) {
                i.first->ref();
                pgms.push_back(i.first);
            }
        }
        int rc = 0;
        for (QoreProgram* pgm : pgms) {
            if (!rc && qore_sandbox_check_program_isolation(pgm, xsink, "accessing a Program")) {
                rc = -1;
            }
            pgm->deref(xsink);
        }
        return rc;
    }

    DLLLOCAL QoreListNode* getAllProgramObjects() {
        QoreAutoRWReadLocker al(&tlock);
        printd(5, "qore_debug_program_private::getAllProgramObjects(), this: %p\n", this);
        ReferenceHolder<QoreListNode> l(new QoreListNode(QC_PROGRAMCONTROL->getTypeInfo()), nullptr);
        qore_program_map_t::iterator i = qore_program_map.begin();
        while (i != qore_program_map.end()) {
            QoreObject* o = QoreProgram::getQoreObject(i->first);
            if (o) {
                (*l)->push(o, nullptr);
            }
            ++i;
        }
        return l.release();
    }

    DLLLOCAL void onAttach(QoreProgram* pgm, DebugRunStateEnum& rs, const AbstractStatement*& rts,
            ExceptionSink* xsink, AutoQoreCounterDec& dpgm_ad) {
        CallbackGuard cg(this, dpgm_ad, xsink);
        if (!cg.isActive()) {
            rs = DBG_RS_DETACH;
            return;
        }
        // the debugger's code is not a part of a lent call running on the thread (qore#8782)
        QoreLentCallMaskHelper lcm;
        dpgm->onAttach(pgm, rs, rts, xsink);
    }

    DLLLOCAL void onDetach(QoreProgram* pgm, DebugRunStateEnum& rs, const AbstractStatement*& rts,
            ExceptionSink* xsink, AutoQoreCounterDec& dpgm_ad) {
        CallbackGuard cg(this, dpgm_ad, xsink);
        if (!cg.isActive()) {
            rs = DBG_RS_DETACH;
            return;
        }
        // the debugger's code is not a part of a lent call running on the thread (qore#8782)
        QoreLentCallMaskHelper lcm;
        dpgm->onDetach(pgm, rs, rts, xsink);
    }

    /**
        Executed on every step of StatementBlock.
        @param blockStatement
        @param statement current AbstractStatement of blockStatement being processed. Executed also when
        blockStatement is entered with value of NULL
        @param flow
    */
    DLLLOCAL void onStep(QoreProgram* pgm, const StatementBlock* blockStatement, const AbstractStatement* statement,
            unsigned bkptId, int& flow, DebugRunStateEnum& rs, const AbstractStatement*& rts, ExceptionSink* xsink,
            AutoQoreCounterDec& dpgm_ad) {
        CallbackGuard cg(this, dpgm_ad, xsink);
        if (!cg.isActive()) {
            rs = DBG_RS_DETACH;
            return;
        }
        // the debugger's code is not a part of a lent call running on the thread (qore#8782)
        QoreLentCallMaskHelper lcm;
        dpgm->onStep(pgm, blockStatement, statement, bkptId, flow, rs, rts, xsink);
    }

    DLLLOCAL void onFunctionEnter(QoreProgram* pgm, const StatementBlock* statement, DebugRunStateEnum& rs,
            const AbstractStatement*& rts, ExceptionSink* xsink, AutoQoreCounterDec& dpgm_ad) {
        CallbackGuard cg(this, dpgm_ad, xsink);
        if (!cg.isActive()) {
            rs = DBG_RS_DETACH;
            return;
        }
        // the debugger's code is not a part of a lent call running on the thread (qore#8782)
        QoreLentCallMaskHelper lcm;
        dpgm->onFunctionEnter(pgm, statement, rs, rts, xsink);
    }

    /**
        Executed when a function is exited.
    */
    DLLLOCAL void onFunctionExit(QoreProgram* pgm, const StatementBlock* statement, QoreValue& returnValue,
            DebugRunStateEnum& rs, const AbstractStatement*& rts, ExceptionSink* xsink, AutoQoreCounterDec& dpgm_ad) {
        CallbackGuard cg(this, dpgm_ad, xsink);
        if (!cg.isActive()) {
            rs = DBG_RS_DETACH;
            return;
        }
        // the debugger's code is not a part of a lent call running on the thread (qore#8782)
        QoreLentCallMaskHelper lcm;
        dpgm->onFunctionExit(pgm, statement, returnValue, rs, rts, xsink);
    }
    /**
        Executed when an exception is raised.
    */
    DLLLOCAL void onException(QoreProgram* pgm, const AbstractStatement* statement, DebugRunStateEnum& rs,
            const AbstractStatement*& rts, ExceptionSink* xsink, AutoQoreCounterDec& dpgm_ad) {
        CallbackGuard cg(this, dpgm_ad, xsink);
        if (!cg.isActive()) {
            rs = DBG_RS_DETACH;
            return;
        }
        // the debugger's code is not a part of a lent call running on the thread (qore#8782)
        QoreLentCallMaskHelper lcm;
        dpgm->onException(pgm, statement, rs, rts, xsink);
    }
    /**
        Executed when a thread/program is exited.
    */
    DLLLOCAL void onExit(QoreProgram* pgm, const StatementBlock* statement, QoreValue& returnValue,
            DebugRunStateEnum& rs, const AbstractStatement*& rts, ExceptionSink* xsink, AutoQoreCounterDec& dpgm_ad) {
        CallbackGuard cg(this, dpgm_ad, xsink);
        if (!cg.isActive()) {
            rs = DBG_RS_DETACH;
            return;
        }
        // the debugger's code is not a part of a lent call running on the thread (qore#8782)
        QoreLentCallMaskHelper lcm;
        dpgm->onExit(pgm, statement, returnValue, rs, rts, xsink);
    }

    //! gives the debugger a warning about the Program (qore#7789)
    /** @return true if the warning was passed to the debugger, false if the debugger object was already being deleted
    */
    DLLLOCAL bool onWarning(QoreProgram* pgm, const char* err, const char* desc, const QoreHashNode* info,
            ExceptionSink* xsink, AutoQoreCounterDec& dpgm_ad) {
        CallbackGuard cg(this, dpgm_ad, xsink);
        if (!cg.isActive()) {
            return false;
        }
        // the debugger's code is not a part of a lent call running on the thread (qore#8782)
        QoreLentCallMaskHelper lcm;
        dpgm->onWarning(pgm, err, desc, info, xsink);
        return true;
    }

    //! stops the thread for data breakpoints whose watched values changed (qore#5565)
    DLLLOCAL void onDataBreakpoint(QoreProgram* pgm, const AbstractStatement* statement, const QoreListNode* hits,
            DebugRunStateEnum& rs, const AbstractStatement*& rts, ExceptionSink* xsink, AutoQoreCounterDec& dpgm_ad) {
        CallbackGuard cg(this, dpgm_ad, xsink);
        if (!cg.isActive()) {
            rs = DBG_RS_DETACH;
            return;
        }
        // the debugger's code is not a part of a lent call running on the thread (qore#8782)
        QoreLentCallMaskHelper lcm;
        dpgm->onDataBreakpoint(pgm, statement, hits, rs, rts, xsink);
    }

    //! tells the debugger that data breakpoints of local variables ended with the scope of their variables
    //! (qore#5565)
    DLLLOCAL void onDataBreakpointExpired(QoreProgram* pgm, const QoreListNode* ids, ExceptionSink* xsink,
            AutoQoreCounterDec& dpgm_ad) {
        CallbackGuard cg(this, dpgm_ad, xsink);
        if (!cg.isActive()) {
            return;
        }
        // the debugger's code is not a part of a lent call running on the thread (qore#8782)
        QoreLentCallMaskHelper lcm;
        dpgm->onDataBreakpointExpired(pgm, ids, xsink);
    }

    //! tells the debugger that writers that cannot be stopped changed values watched by data breakpoints
    //! (qore#5565)
    DLLLOCAL void onDataBreakpointForeignChange(QoreProgram* pgm, const AbstractStatement* statement,
            const QoreListNode* hits, ExceptionSink* xsink, AutoQoreCounterDec& dpgm_ad) {
        CallbackGuard cg(this, dpgm_ad, xsink);
        if (!cg.isActive()) {
            return;
        }
        // the debugger's code is not a part of a lent call running on the thread (qore#8782)
        QoreLentCallMaskHelper lcm;
        dpgm->onDataBreakpointForeignChange(pgm, statement, hits, xsink);
    }

    //! adds a data breakpoint to a Program that the debugger debugs; returns its ID, or 0 for an error (qore#5565)
    DLLLOCAL unsigned addDataBreakpoint(QoreProgram* pgm, const QoreHashNode* target, ExceptionSink* xsink) {
        uint64_t attachment = checkDataBreakpointProgram(pgm, xsink);
        if (!attachment) {
            return 0;
        }
#ifdef DEBUG
        qore_dbg_data_watch_add_gate(1);
#endif
        unsigned id = pgm->priv->data_watches.add(pgm, target, xsink, attachment);
#ifdef DEBUG
        if (id) {
            qore_dbg_data_watch_add_gate(2);
        }
#endif
        // the Program can leave the debugger meanwhile, or get another one, which clears its data breakpoints before or
        // after this one was added
        if (id && pgm->priv->getDebugAttachment(this) != attachment) {
            ExceptionSink rsink;
            pgm->priv->data_watches.remove(id, &rsink);
            rsink.clear();
            xsink->raiseException("DATA-BREAKPOINT-ERROR", "the program was removed from the debugger while the data "
                "breakpoint was added");
            return 0;
        }
        return id;
    }

    //! checks a data breakpoint of a Program that the debugger debugs without adding it (qore#5565)
    DLLLOCAL QoreHashNode* checkDataBreakpoint(QoreProgram* pgm, const QoreHashNode* target, ExceptionSink* xsink) {
        if (!checkDataBreakpointProgram(pgm, xsink)) {
            return nullptr;
        }
        QoreHashNode* rv = nullptr;
        pgm->priv->data_watches.add(pgm, target, xsink, 0, &rv);
        return rv;
    }

    //! removes a data breakpoint of a Program that the debugger debugs (qore#5565)
    DLLLOCAL int removeDataBreakpoint(QoreProgram* pgm, unsigned id, ExceptionSink* xsink) {
        if (!checkDataBreakpointProgram(pgm, xsink)) {
            return -1;
        }
        return pgm->priv->data_watches.remove(id, xsink);
    }

    //! enables or disables a data breakpoint of a Program that the debugger debugs (qore#5565)
    DLLLOCAL int setDataBreakpointEnabled(QoreProgram* pgm, unsigned id, bool enabled, ExceptionSink* xsink) {
        if (!checkDataBreakpointProgram(pgm, xsink)) {
            return -1;
        }
        return pgm->priv->data_watches.setEnabled(id, enabled, xsink);
    }

    //! returns the data breakpoints of a Program that the debugger debugs (qore#5565)
    DLLLOCAL QoreListNode* getDataBreakpoints(QoreProgram* pgm, ExceptionSink* xsink) {
        if (!checkDataBreakpointProgram(pgm, xsink)) {
            return nullptr;
        }
        return pgm->priv->data_watches.getList(xsink);
    }

    //! returns the number of the attachment of the debugger to the Program, or raises DATA-BREAKPOINT-ERROR and returns
    //! 0 if the debugger does not debug it: the Program was not added, or another debugger replaced this one
    DLLLOCAL uint64_t checkDataBreakpointProgram(QoreProgram* pgm, ExceptionSink* xsink) {
        uint64_t rv = pgm->priv->getDebugAttachment(this);
        if (!rv) {
            xsink->raiseException("DATA-BREAKPOINT-ERROR", "the program is not a debug target of this debugger");
        }
        return rv;
    }

    DLLLOCAL bool attachThread(QoreProgram* pgm, int tid) {
        QoreAutoRWReadLocker al(&tlock);
        if (qore_program_map.find(pgm) == qore_program_map.end()) {
            return false;
        }
        return pgm->priv->attachThread(tid);
    }

    DLLLOCAL int breakProgramThread(QoreProgram* pgm, int tid) {
        //printd(5, "breakProgramThread pgm: %p tid: %d po: %lld\n", pgm, tid, pgm->priv->pwo.parse_options);
        // do not allow breaking if the Program does not support debugging
        if (pgm->priv->pwo.parse_options & PO_NO_DEBUGGING)
            return -1;

        QoreAutoRWReadLocker al(&tlock);
        qore_program_map_t::iterator i = qore_program_map.find(pgm);
        printd(5, "qore_debug_program_private::breakProgramThread(), this: %p, pgm: %p, found: %d, tid: %d\n",
            this, pgm, (int)(i != qore_program_map.end()), tid);
        if (i == qore_program_map.end())
            return -2;
        if (i->second->breakProgramThread(tid))
            return -3;
        return 0;
    }

    //! requests or checks the jump of a stopped thread to a statement (qore#5566)
    /** @return 0 for OK, -1 if the jump is refused, with the reason in \a reason
    */
    DLLLOCAL int jumpThread(QoreProgram* pgm, int tid, unsigned long statement_id, std::string& reason,
            bool check_only = false) {
        if (pgm->priv->pwo.parse_options & PO_NO_DEBUGGING) {
            reason = "the Program does not allow debugging";
            return -1;
        }
        {
            QoreAutoRWReadLocker al(&tlock);
            if (qore_program_map.find(pgm) == qore_program_map.end()) {
                reason = "the Program is not debugged by this debugger";
                return -1;
            }
        }
        const AbstractStatement* target = pgm->priv->resolveStatementId(statement_id);
        if (!target) {
            reason = "unknown statement ID";
            return -1;
        }
        return pgm->priv->jumpThread(tid, target, reason, check_only);
    }

    DLLLOCAL int setProgramTerminating(QoreProgram* pgm) {
        // a Program that does not support debugging is not ended by a debugger
        if (pgm->priv->pwo.parse_options & PO_NO_DEBUGGING) {
            return -1;
        }
        QoreAutoRWReadLocker al(&tlock);
        if (qore_program_map.find(pgm) == qore_program_map.end()) {
            return -2;
        }
        pgm->priv->debugger_terminating = true;
        return 0;
    }

    DLLLOCAL int breakProgram(QoreProgram* pgm) {
        //printd(5, "breakProgram pgm: %p po: %lld\n", pgm, pgm->priv->pwo.parse_options);
        // do not allow breaking if the Program does not support debugging
        if (pgm->priv->pwo.parse_options & PO_NO_DEBUGGING)
            return -1;

        QoreAutoRWReadLocker al(&tlock);
        qore_program_map_t::iterator i = qore_program_map.find(pgm);
        printd(5, "qore_debug_program_private::breakProgram(), this: %p, pgm: %p, found: %d\n", this, pgm,
            (int)(i != qore_program_map.end()));
        if (i == qore_program_map.end()) {
            return -2;
        }
        return i->second->breakProgram() ? 0 : -3;
    }

    DLLLOCAL void waitForTerminationAndClear(ExceptionSink* xsink) {
        removeAllPrograms();
#ifdef DEBUG
        qore_dbg_debug_call_gap_before_wait(this, debug_program_counter.getCount());
#endif
        // wait till all debug calls finished, avoid deadlock as it might be handled in current thread
        qore_counter_ops(debug_program_counter).waitForZero();
    }

    //! Ends the debugger when its object is deleted, with or without the destructor of the class
    /** detaches all Programs and waits for the callbacks in progress; no Program can be added afterwards
    */
    DLLLOCAL static void objectDeleted(QoreDebugProgram* dpgm, ExceptionSink* xsink) {
        {
            QoreAutoRWWriteLocker al(&dpgm->priv->tlock);
            dpgm->priv->object_deleted = true;
        }
        dpgm->priv->waitForTerminationAndClear(xsink);
    }

    DLLLOCAL int getInterruptedCount() {
        return debug_program_counter.getCount();
    }

private:
    //! releases a Program that was removed from the debugger; called without the lock
    /** @param pgm the Program
        @param ended the number of the attachment that ended, or 0 if another debugger had replaced this one
    */
    DLLLOCAL static void releaseRemoved(QoreProgram* pgm, uint64_t ended) {
        // the data breakpoints end with the attachment of the debugger that added them (qore#5565)
        if (ended) {
            pgm->priv->data_watches.clear(ended);
        }
        // the Program's teardown can run user code
        pgm->deref();
    }

    //! attaches a Program that the debugger does not debug; called with the write lock held
    /** @param pgm the Program
        @param known true if the map has the Program already: another debugger replaced this one, or did and is gone

        @return the number of the attachment of the debugger that is replaced, or 0 if the Program had none
    */
    DLLLOCAL uint64_t attachProgramUnlocked(QoreProgram* pgm, bool known) {
        uint64_t replaced;
        if (!known) {
            pgm->ref();
        }
        try {
            // fork() waits for the change (see qore_program_private_base::recordLock())
            replaced = pgm->priv->attachDebug(this, [this, pgm, known] () {
                if (!known) {
                    QORE_DBG_RECORD_CHANGE(QPRS_DEBUG_PROGRAMS, pgm->priv);
                    qore_program_map.insert(qore_program_map_t::value_type(pgm, pgm->priv));
                }
            });
        } catch (...) {
            if (!known) {
                pgm->deref();
            }
            throw;
        }
        return replaced;
    }

    // thread variable data lock, for accessing the program list variable
    mutable QoreRWLock tlock;
    QoreDebugProgram* dpgm;
    QoreObject* callback_obj = nullptr;
    qore_program_map_t qore_program_map;
    mutable QoreCounter debug_program_counter;  // number of thread calls from program instance.
    //! set under the write lock when the object of the debugger is deleted (see objectDeleted())
    bool object_deleted = false;
};

inline qore_debug_program_private* qore_program_private::getDebugProgram(AutoQoreCounterDec& ad,
        AutoQoreCounterDec& dpgm_ad) {
    // a Program without a debug program takes no lock: this runs on every entry of a thread into the Program, and
    // a debug program attached concurrently is found as if the lock had been taken just before it was attached
    // (attachDebug() marks the thread's data for a pending attach under the lock in any case)
    if (!dpgm.load(std::memory_order_acquire)) {
        return nullptr;
    }
    QORE_DBG_RECORD_CHANGE(QPRS_DEBUG_CALL_UNCOUNTED, this);
    qore_debug_program_private* ret;
    {
        AutoLocker al(tlock);
        //QoreAutoRWReadLocker al(&lck_debug_program);
        ret = dpgm.load(std::memory_order_relaxed);
        if (ret) {
            // Count the call on BOTH the Program and the debugger before releasing tlock so that
            // detachDebug() + DebugProgram::destructor()::waitForZero() cannot delete ret in the
            // gap between getDebugProgram() and onXxx() (qore#9831).
            ad.inc();
            ret->incCallCount(dpgm_ad);
        }
    }
#ifdef DEBUG
    if (ret) {
        qore_dbg_debug_call_gap_enter(ret);
    }
#endif
    return ret;
}

DLLLOCAL TypedHashDecl* init_hashdecl_SourceLocationInfo(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_ParseDiagnosticSpanInfo(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_ParseDiagnosticRelatedLocationInfo(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_ParseDiagnosticEditInfo(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_ParseDiagnosticFixInfo(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_ParseDiagnosticInfo(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_RuntimeDiagnosticInfo(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_ProgramThreadEventOptions(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_ProgramThreadInfo(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_ProgramThreadSubscription(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_ProgramThreadEvent(QoreNamespace& ns);

//! Builds precise structured metadata for assignment and append type errors
DLLLOCAL QoreDiagnosticMetadata qore_make_lvalue_type_diagnostic(const QoreValue& left,
        const QoreTypeInfo* expected, const QoreTypeInfo* actual, bool narrowed, const char* base_id,
        const char* operation);

//! Returns true only when the root variable of @a left is an auto container with a proven narrowed type
DLLLOCAL bool qore_is_narrowed_lvalue(const QoreValue& left);
//! Returns the root LocalVar of a non-varref lvalue if it currently uses a narrowed auto-container lvalue type
DLLLOCAL LocalVar* qore_get_narrowed_lvalue_root_local(const QoreValue& left);

class RuntimeConfig;
//! Returns the QoreProgram a builtin call should operate on: the thread-current Program is
//! authoritative, falling back to the runtime-config/context Program only when there is no
//! current Program.  Single definition in ql_misc.cpp; also called from ql_object.cpp.
DLLLOCAL QoreProgram* q_get_runtime_call_program(RuntimeConfig& runtime_cfg);

//! Makes the module loader find modules for a Program with an AOT module's own module path directories
/** While an AOT module's dependencies are loaded and checked, before the module is mapped, its own Program does not
    exist yet; its initialization creates it with the module's own %prepend-module-path and %append-module-path
    directories around the lists of the Program loading it (inheritAOTModulePathLists() in QoreAOTRuntime.cpp), as a
    source module's Program has them.  So that its dependencies are the modules that Program, or the module's
    source, would find, this scope adds the directories, which qcc writes in the module's metadata, to the lists of
    the loading Program for this thread (see qore_program_private::getEffectiveModulePathLists()), also for the
    Programs of the source modules loaded in it, which inherit them.  Scopes nest for a dependency's dependencies.

    The directories of an AOT module that code that is not trusted chose are that code's choice, as its Program
    records them once it exists (inheritAOTModulePathLists()): such a scope reports them as directories that the code
    added (qore_program_private::getEffectiveTenantModulePaths()) from the start, so that a dependency found there is
    never library code and cannot take the name of a library module before the module is mapped either (qore#7908)
*/
class QoreModulePathScope {
public:
    //! Adds \a prepended and \a appended to the lists of \a pgm for this thread until destroyed
    /** the lists must outlive the scope
    */
    /** @param pgm the loading Program, or nullptr for none
        @param prepended the module's own prepended directories
        @param appended the module's own appended directories
        @param tenant true if code that is not trusted chose the module: its directories are that code's choice
    */
    DLLLOCAL QoreModulePathScope(const QoreProgram* pgm, const std::vector<std::string>& prepended,
            const std::vector<std::string>& appended, bool tenant = false);

    DLLLOCAL ~QoreModulePathScope();

    //! returns the Program whose lists the scope adds to
    /** The module search takes the directories of a scope, and whether they are directories that code that is not
        trusted added, by this Program (the \c ctx_pgm of QoreModuleManager::loadModuleIntern()), both in the same way:
        a search for another Program gets neither, so the directories of a tenant scope are never searched unmarked.
        The dependencies of the scope's module are searched with this Program
    */
    DLLLOCAL const QoreProgram* program() const {
        return pgm;
    }

    QoreModulePathScope(const QoreModulePathScope&) = delete;
    QoreModulePathScope& operator=(const QoreModulePathScope&) = delete;

private:
    const QoreProgram* pgm;
};

//! sets the execution mode requested for the process (the qore binary's --exec-mode): the mode of the Programs that
//! have no parent and of the Programs of the modules loaded without a requesting Program
DLLEXPORT void qore_set_default_exec_mode(qore_exec_mode_t mode);

//! returns the structured parse diagnostics collected on the Program serialized as a JSON array;
//! exported so the standalone interpreter (--diag-format=json) can emit them
DLLEXPORT std::string qore_get_parse_diagnostics_json(QoreProgram& pgm);

//! Writes and consumes the exceptions or warnings of a top-level parse as compiler diagnostics on stderr.
DLLEXPORT void qore_report_parse_diagnostics(ExceptionSink& sink, bool warnings);

//! renders the collected parse diagnostics as human-readable code frames; exported so the standalone
//! interpreter (--code-frames) can render them.  Returns the number of error diagnostics rendered.
DLLEXPORT unsigned qore_render_parse_diagnostic_frames(QoreProgram& pgm, const char* source_text, FILE* os);

//! gets the diagnostic recorded for an exception of a parse, if its Program kept it; returns false if there is none
//! (issue #6555)
DLLLOCAL bool qore_get_exception_parse_diagnostic(const QoreException& e, QoreDiagnostic& diag);

//! serializes diagnostics as a JSON array (the form of qore_get_parse_diagnostics_json())
DLLLOCAL std::string qore_diagnostics_json(const std::vector<QoreDiagnostic>& diags);

//! renders diagnostics as code frames (the form of qore_render_parse_diagnostic_frames()); \a source_text returns
//! the source text of the file of a diagnostic, or nullptr if it is not known; returns the number of errors rendered
DLLLOCAL unsigned qore_render_diagnostic_frames(const std::vector<QoreDiagnostic>& diags,
    const std::function<const char* (const QoreDiagnostic&)>& source_text, FILE* os);

//! records the exceptions in \a xsink that are not diagnostics of the parse of the Program as error diagnostics
/** For exceptions raised before a parse action starts (ex: a file that cannot be opened); exported so the standalone
    interpreter (--diag-format=json, --code-frames) can report every exception that fails its parse (issue #6516)
*/
DLLEXPORT void qore_add_parse_exception_diagnostics(QoreProgram& pgm, ExceptionSink& xsink);

//! returns true and sets \a mod_name if \a path ends in \c .qm, is readable, and contains a top-level \c module
//! declaration; exported so the standalone interpreter (--diag-format=json, --code-frames) can check .qm files as
//! modules without changing scripts or .qm files that have no module block
DLLEXPORT bool qore_detect_module_file_name(const char* path, std::string& mod_name);

//! parses a .qm file (and any sibling .qc/.ql files of a separated module) as a module in \a pgm without registering
//! the module or running its \c init code; exported for --diag-format=json and --code-frames
DLLEXPORT void qore_parse_module_file_for_diagnostics(QoreProgram& pgm, const char* path, const char* mod_name,
    ExceptionSink* xsink, ExceptionSink* wsink, int warning_mask);

//! Registers code that the library calls before it waits for threads to end; see Qore::register_exit_hook()
/** @return the hook's ID, or -1 if an exception was raised: the code is sandboxed, or the hooks of the process have
    run already
*/
DLLLOCAL int64 qore_register_exit_hook(const ResolvedCallReferenceNode* code, ExceptionSink* xsink);

//! Removes an exit hook that the current Program registered; returns true if it was removed
DLLLOCAL bool qore_deregister_exit_hook(int64 id, ExceptionSink* xsink);

//! Runs the exit hooks of a Program, or all exit hooks if pgm is null, in the reverse order of their registration
/** Called before the library waits for the threads of the process (pgm is null; no hook can be registered
    afterwards), or for the threads of a Program being deleted.  The hooks are taken out of the registry one at a time,
    so that a Program deleted by a hook, or by another thread meanwhile, runs its own hooks then.  Each hook runs once;
    an exception it raises is reported, and the next hook runs.
*/
DLLLOCAL void qore_run_exit_hooks(QoreProgram* pgm);

//! Returns true if the exit hooks of the process have started to run
DLLLOCAL bool qore_exit_hooks_started();

#ifdef DEBUG
//! Stops the commit of a parse of the Program armed with dbg_arm_parse_commit_gate() (debug builds, for tests)
/** Called by qore_program_private::internParseCommit() once the commit has started and other threads cannot enter the
    Program (\a point 0; see qore_program_private::refusedByCommit()), and once the new code has been merged into the
    Program and before the deferred initialization of its closures (\a point 1): the thread waits until
    dbg_release_parse_commit_gate() releases it, so that a test can try to enter the Program meanwhile (issue #6243).
*/
DLLLOCAL void qore_dbg_parse_commit_gate(const QoreProgram* pgm, int point);

//! Stops a parse of the Program armed with dbg_arm_parse_start_gate() after it has started (debug builds, for tests)
/** Called by qore_program_private::beginParse() once the parse is marked as in progress: the thread waits until
    dbg_release_parse_start_gate() releases it, so that a test can try to enter the Program meanwhile (issue #6206).

    @return -1 if the gate was armed to fail, with an exception raised, otherwise 0
*/
DLLLOCAL int qore_dbg_parse_start_gate(const QoreProgram* pgm, ExceptionSink* xsink);
#endif

//! Made by the parser while it runs other code, such as a module that is loaded: the parse goes on when it ends
class QoreParseResumeHelper {
public:
    DLLLOCAL explicit QoreParseResumeHelper(QoreProgram* pgm) : pgm(pgm) {
        qore_program_private* pp = qore_program_private::get(*pgm);
        pp->keepPendingCreatorSandbox(creator);
        marks = pp->holdParse();
    }

    DLLLOCAL ~QoreParseResumeHelper() {
        qore_program_private::get(*pgm)->resumeParse(creator, marks);
    }

    QoreParseResumeHelper(const QoreParseResumeHelper&) = delete;
    QoreParseResumeHelper& operator=(const QoreParseResumeHelper&) = delete;

private:
    QoreProgram* pgm;
    //! the sandbox of the code that parses
    QoreParseCreatorSandbox creator;
    qore_program_private::ParseMarks marks;
};

//! Starts a callback in a new thread of a Program that no sandbox governs; see SandboxManager::createSystemThreadCall()
/** The thread does not inherit the sandbox of the starting code and does not count against its limits.  Refused,
    with SANDBOX-CAPABILITY-ERROR, once the exit hooks of the process have started, so that every such thread is
    started before the hooks that stop it run

    @return the TID of the new thread, or -1 if an exception was raised
*/
DLLLOCAL int qore_start_system_thread(const ResolvedCallReferenceNode* code, QoreProgram* pgm, ExceptionSink* xsink);

#ifdef DEBUG
//! Makes the next \a count system thread starts fail after the start was reserved (debug builds, for tests)
DLLLOCAL void qore_dbg_fail_next_system_thread_starts(int count);

//! Returns the number of system thread starts reserved and not released (debug builds, for tests)
DLLLOCAL int qore_dbg_system_threads_starting();
#endif

//! Returns true if \a pgm holds the DEBUGGER domain (shared by lent-call checks and ProgramControl gating; qore#9559, qore#8782)
/** Holds when \a pgm is non-null and either has \c PO_ALLOW_DEBUGGER or can create unrestricted Programs
    (qore_program_private_base::createsUnrestrictedPrograms()).  Takes no lock: the options are read before the locks
    of the Program, which are never cleared after its construction, so a true answer was true when the options were
    read (qore#8782).
*/
DLLLOCAL bool qore_program_holds_debugger_domain(const QoreProgram* pgm, bool sandboxed);

//! Releases the exit hooks of a Program without running them; called when the Program is destroyed
/** A Program that is cleared runs its hooks first (see qore_run_exit_hooks()), so this releases only the hooks of a
    Program destroyed without being cleared
*/
DLLLOCAL void qore_drop_exit_hooks(QoreProgram* pgm);

//! Returns the Qore values held by a trusted Program (its thread-init and thread-entry handlers) for the sandbox
//! trusted-value check, or nullptr if the Program is sandboxed, its lock is contended, or allocation fails
DLLLOCAL QoreListNode* qore_program_check_values(AbstractPrivateData* pd);

#endif
