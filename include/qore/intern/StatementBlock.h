/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    StatementBlock.h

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

#ifndef _QORE_STATEMENT_BLOCK_H

#define _QORE_STATEMENT_BLOCK_H

#include "qore/intern/ParseWarnOptions.h"
#include "qore/intern/QoreNativeParseInfo.h"
#include "qore/intern/AbstractStatement.h"
#include "qore/intern/QoreAllocFailure.h"
#include <qore/safe_dslist>

#include <atomic>
#include <memory>
#include <mutex>
#include <set>
#include <vector>

#include "qore/intern/LocalVar.h"
#include <typeinfo>
#include "qore/intern/QoreDeferredRelease.h"
#include "qore/intern/QoreRetryableOnce.h"

// all definitions in this file are private to the library and subject to change
class BCAList;
class QoreIRFunction;
struct QoreAOTContext;
class BCList;
struct ThreadLocalProgramData;

//! The innermost pending return snapshot of the current thread (StatementBlock.cpp), or nullptr if none is active
/** A snapshot is active only while the exit handlers of a block, or the body of a loop, run with a pending return
    (#7022); constant-initialized, so that its reads need no TLS initialization guard, with the default TLS model (see
    q_thread_stack_limit_tls)
*/
DLLLOCAL extern constinit thread_local void* qore_pending_return_snapshot_tls;

//! Notifies the active pending return snapshots that a return replaces the value of this slot (#7022)
DLLLOCAL void qore_replacing_return_notify(QoreValue& slot);

class StatementBlock;

//! An entry in the chain of the handlers that run in the current thread (StatementBlock::requestTakenInFunction())
/** A handler that runs (\c block set), or a try statement in the body of a handler, whose try and catch blocks have
    a return slot of their own (\c alias_of set: the slot that the statement gives its return to), which a break or a
    continue passes as it is (#7022)
*/
struct QoreHandlerRun {
    //! the return slot of the code that runs the handler or the try statement's blocks
    const QoreValue* slot;
    //! for a try statement: the return slot that encloses the statement
    const QoreValue* alias_of;
    //! for a handler: the block that declares the handler
    const StatementBlock* block;
    //! for a handler: it is the last that runs at its exit (QoreIRLowering's last_run)
    bool last;
    QoreHandlerRun* previous;
};

//! The innermost entry of the chain of the handlers that run in the current thread, or nullptr (#7022)
DLLLOCAL extern constinit thread_local QoreHandlerRun* qore_handler_run_tls;

//! Adds an entry to the chain of the thread, and removes it on every way out (#7022)
class QoreHandlerRunHelper {
public:
    DLLLOCAL QoreHandlerRunHelper(const QoreValue& slot, const StatementBlock* block, bool last)
            : run{&slot, nullptr, block, last, qore_handler_run_tls} {
        qore_handler_run_tls = &run;
    }

    DLLLOCAL ~QoreHandlerRunHelper() {
        assert(qore_handler_run_tls == &run);
        qore_handler_run_tls = run.previous;
    }

    // a copy would leave the chain with an entry of a dead object
    QoreHandlerRunHelper(const QoreHandlerRunHelper&) = delete;
    QoreHandlerRunHelper& operator=(const QoreHandlerRunHelper&) = delete;

private:
    QoreHandlerRun run;
};

//! The slot of a try statement's blocks while a handler runs: a request passes the statement as it is (#7022)
/** Only a TLS read outside of handlers
*/
class QoreTryReturnSlotHelper {
public:
    DLLLOCAL QoreTryReturnSlotHelper(const QoreValue& slot, const QoreValue& outer) {
        if (qore_handler_run_tls) {
            run = {&slot, &outer, nullptr, false, qore_handler_run_tls};
            qore_handler_run_tls = &run;
            pushed = true;
        }
    }

    DLLLOCAL ~QoreTryReturnSlotHelper() {
        if (pushed) {
            assert(qore_handler_run_tls == &run);
            qore_handler_run_tls = run.previous;
        }
    }

    // a copy would leave the chain with an entry of a dead object
    QoreTryReturnSlotHelper(const QoreTryReturnSlotHelper&) = delete;
    QoreTryReturnSlotHelper& operator=(const QoreTryReturnSlotHelper&) = delete;

private:
    QoreHandlerRun run{};
    bool pushed = false;
};

//! Notifies the active pending return snapshots, if any, when a source return replaces the value of this slot
/** A TLS read inline: the snapshots are only active while handlers or a loop run with a pending return (#7022)
*/
DLLLOCAL inline void qore_replacing_return(QoreValue& slot) {
    if (qore_pending_return_snapshot_tls) {
        qore_replacing_return_notify(slot);
    }
}
class LVList {
public:
    typedef std::vector<LocalVar*> lv_vec_t;
    lv_vec_t lv;

    DLLLOCAL LVList(int num) {
        add(num);
    }

    DLLLOCAL LVList(const LVList& old) {
        lv.resize(old.size());
        for (unsigned i = 0; i < old.size(); ++i)
            lv[i] = old.lv[i];

        //printd(5, "LVList::LVList() populated with %d vars\n", lv.size());
    }

    //! Constructor from an array of LocalVar pointers (for AOT deserialization)
    DLLLOCAL LVList(LocalVar** vars, int num) {
        lv.resize(num);
        for (int i = 0; i < num; ++i) {
            lv[i] = vars[i];
        }
    }

    DLLLOCAL ~LVList() {
    }

    DLLLOCAL size_t size() const {
        return lv.size();
    }

    //! Returns true if a value of the variables can be or hold an object, whose destructor can raise an exception
    DLLLOCAL bool mayHoldObject() const;

    DLLLOCAL void add(int num) {
        assert(num > 0);
        unsigned start = lv.size();
        //printd(5, "LVList::add(num: %d) this: %p start: %d\n", num, this, start);
        lv.resize(start + num);
        // pop variables off stack and save in reverse order
        for (int i = (int)(start + num - 1); i >= (int)start; --i) {
            lv[i] = pop_local_var();
            //printd(5, "LVList::add() %d = %p: %s\n", i, lv[i], lv[i]->getName());
        }
    }
};

//! Instantiates the local variables of a block for its run, and uninstantiates them in reverse order when it ends
/** The constructor and the destructor only test whether there are variables and call the loops, and are inlined
    explicitly (tools/hot-inlining.txt): a block without local variables, such as the body of most loops, pays no
    call however the unit's inlining budget is spent elsewhere.  With SINGLE_COMPILATION_UNIT the whole destructor was
    a candidate of GCC's IPA inliner, which stopped inlining it into StatementBlock::execImpl() when the unit reached
    its growth limit (--param inline-unit-growth) before it, so that each iteration of such a loop paid a call
    (qore#8410).  The loops are inline candidates as before.

    The variables are instantiated all or none: when one cannot be instantiated (std::bad_alloc, for a new block of
    the thread's local or closure variable stack), those before it are uninstantiated in reverse order before the
    exception leaves the constructor (qore#8447).  The constructor delegates to another one, so that the object is
    constructed when the variables are instantiated and its destructor runs if the instantiation of one fails; the
    destructor uninstantiates the variables instantiated (count), the variable that failed is not on the stack
    (LocalVar::instantiate()).  The loop of the instantiation has no exception handler of its own, which kept GCC from
    inlining it into StatementBlock::execImpl().
*/
class LVListInstantiator {
    const LVList* l;
    ExceptionSink* xsink;
    //! the variables instantiated, which the destructor uninstantiates
    unsigned count;

public:
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE LVListInstantiator(ExceptionSink* xs, const LVList* l)
            : LVListInstantiator(l) {
        // the object is constructed: the destructor runs if an instantiation fails
        if (l) {
            instantiate(xs);
        }
    }

    DLLLOCAL QORE_INTERN_ALWAYS_INLINE ~LVListInstantiator() {
        if (l) {
            uninstantiate();
        }
    }

private:
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE explicit LVListInstantiator(const LVList* l) : l(l) {
    }

    //! instantiates the variables of the list
    /** @throw std::bad_alloc if a variable cannot be instantiated: it is not on the stack then
        (LocalVar::instantiate()), and the destructor uninstantiates the variables before it (qore#8447)
    */
    DLLLOCAL void instantiate(ExceptionSink* xs) {
        assert(l->size());
        xsink = xs;
        for (count = 0; count < l->size(); ++count) {
            l->lv[count]->instantiateBlockLocal();
        }
    }

    //! uninstantiates the variables of the list in reverse order
    DLLLOCAL void uninstantiate() {
        for (int i = (int)count - 1; i >= 0; --i) {
            l->lv[i]->uninstantiate(xsink);
        }
    }
};

// forward declaration
class qore_program_private_base;

//! Finds out while a body is parse-initialized if its code does not all have the same parse options
/** AbstractStatement::parseInit(), which every statement of a body passes, compares the options of the statement with
    the ones that the body runs with.  The body of a closure is one of its own: the scopes nest, and a statement is
    compared with the innermost body.
*/
class ParseBodyOptionsHelper {
public:
    //! @param ref the body's block, or the first statement of top-level code (nullptr if it has none)
    //! @param vary set to true if a statement has other options than \a ref
    DLLLOCAL ParseBodyOptionsHelper(const AbstractStatement* ref, bool& vary) : ref(ref), vary(vary), prev(current) {
        current = this;
    }

    DLLLOCAL ~ParseBodyOptionsHelper() {
        current = prev;
    }

    ParseBodyOptionsHelper(const ParseBodyOptionsHelper&) = delete;
    ParseBodyOptionsHelper& operator=(const ParseBodyOptionsHelper&) = delete;

    //! compares the options of a statement with the ones of the body being parse-initialized in this thread, if any
    DLLLOCAL static void check(const AbstractStatement& stmt);

private:
    const AbstractStatement* ref;
    bool& vary;
    ParseBodyOptionsHelper* prev;

    DLLLOCAL static thread_local constinit ParseBodyOptionsHelper* current;
};

class StatementBlock : public AbstractStatement {
public:
    typedef safe_dslist<AbstractStatement*> statement_list_t;

    //! Parse-only eligibility of the complete body (including its signature defaults).
    QoreNativeParseInfo native_parse_info;

    //! True if the block is the body of a function, method or closure, or top-level code, whose statements do not all
    //! have the same parse options, as a parse directive between two of them changed the options
    /** Recorded by the parse initialization of the body (ParseBodyOptionsHelper), and with the body in an AOT image;
        see UserVariantBase::getUniformParseOptions()
    */
    bool parse_options_vary = false;

    //! Metadata-only block with an explicit program-owned location.
    DLLLOCAL StatementBlock(qore_program_private_base* p, const QoreProgramLocation* loc);

    DLLLOCAL StatementBlock(int sline, int eline);

    // line numbers on statement blocks are set later
    DLLLOCAL StatementBlock(int sline, int eline, AbstractStatement* s);

    DLLLOCAL virtual ~StatementBlock() {
        del();
    }

    DLLLOCAL virtual int execImpl(QoreValue& return_value, ExceptionSink* xsink);
    DLLLOCAL virtual int execImpl(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink);
    //! A loop or switch consumes a break (and optionally a continue), abandoning the value of that exit.
    DLLLOCAL int execLoopBody(QoreValue& return_value, ExceptionSink* xsink, bool takes_continue = true);
    DLLLOCAL int execLoopBody(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink,
            bool takes_continue = true) {
        // a loop that runs with no pending return (the common case) needs no snapshot: a value left in the slot by
        // an iteration whose return a break or a continue abandons is released (#7022)
        if (return_value.isNothing()) {
            int flow = execImpl(rc, return_value, xsink);
            if ((flow == RC_BREAK || (takes_continue && flow == RC_CONTINUE)) && !return_value.isNothing()) {
                releaseAbandonedReturn(return_value, xsink);
            }
            return flow;
        }
        return execLoopBodyPending(rc, return_value, xsink, takes_continue);
    }
    DLLLOCAL virtual int parseInitImpl(QoreParseContext& parse_context);

    DLLLOCAL void del();

    DLLLOCAL void addStatement(AbstractStatement* s);

    using AbstractStatement::exec;
    DLLLOCAL QoreValue exec(ExceptionSink* xsink);

    using AbstractStatement::parseInit;
    DLLLOCAL int parseInit(UserVariantBase* uvb, const QoreClass* class_ctx = nullptr);

    // initialize methods
    DLLLOCAL int parseInitMethod(const QoreTypeInfo* typeInfo, UserVariantBase* uvb);
    DLLLOCAL int parseInitConstructor(const QoreTypeInfo* typeInfo, UserVariantBase* uvb, BCAList* bcal,
            const QoreClass& cls);

    // initialize closure blocks
    DLLLOCAL int parseInitClosure(UserVariantBase* uvb, UserClosureFunction* cf);

    DLLLOCAL virtual void parseCommit(QoreProgram* pgm);

    DLLLOCAL void exec();

    DLLLOCAL const LVList* getLVList() const {
        return lvars;
    }

    DLLLOCAL const statement_list_t& getStatements() const {
        return statement_list;
    }

    //! @see AbstractStatement::mayHaveNestedScopeLocals()
    /** From depth 1 down this block IS a nested scope, so its own locals answer the question.
        Callers asking about the block they are lowering pass depth 0 to its statements instead,
        since a block's handler is supposed to see that block's own locals alive.
    */
    DLLLOCAL virtual bool mayHaveNestedScopeLocals(unsigned depth) const {
        // a tree this deep is pathological; answer conservatively rather than recurse further
        if (depth > 64) {
            return true;
        }
        if (depth && lvars) {
            return true;
        }
        size_t count = 0;
        for (const AbstractStatement* stmt : statement_list) {
            // a generated block can hold any number of statements; stay interruptible, and
            // answer conservatively when the scan is cut short
            if (++count % 100 == 0
                    && qore_check_cancel(nullptr, "nested block-scope local scan")) {
                return true;
            }
            if (stmt && stmt->mayHaveNestedScopeLocals(depth + 1)) {
                return true;
            }
        }
        return false;
    }

    //! Returns true if this block has on_exit/on_success/on_error handlers
    DLLLOCAL bool hasOnBlockExit() const {
        return !on_block_exit_list.empty();
    }

    //! Returns the list of on_exit/on_success/on_error handlers
    DLLLOCAL const block_list_t& getOnBlockExitList() const {
        return on_block_exit_list;
    }

    //! Returns true once the block has been parse-initialized
    DLLLOCAL bool isParseInitialized() const {
        return parse_initialized;
    }

    DLLLOCAL void setupLVList(QoreParseContext& parse_context) {
        assert(!lvars);
        if (!parse_context.lvids) {
            return;
        }

        lvars = new LVList(parse_context.lvids);
        parse_context.lvids = 0;
    }

    //! Returns the Program that compiled this statement block, if known (qore#9219)
    DLLLOCAL QoreProgram* getCodeProgram() const {
        return code_pgm;
    }

    //! Records the Program that compiled this statement block (qore#9219)
    DLLLOCAL void setCodeProgram(QoreProgram* pgm) {
        code_pgm = pgm;
    }

protected:
    statement_list_t statement_list;
    block_list_t on_block_exit_list;
    LVList* lvars = nullptr;
    QoreProgram* code_pgm = nullptr;
    //! true once the block has been parse-initialized; the analysis of the code that calls the function, method or
    //! closure of the block reads it (issue #5940)
    bool parse_initialized = false;
    //! the requests that a loop or switch statement around the block takes in its function, before the body of a
    //! handler or the function's top block: PF_BREAK_OK and PF_CONTINUE_OK of the parse context (#7022); a switch
    //! statement takes a continue with %broken-loop-statement (#7606)
    unsigned char request_targets = 0;

    //! True if a loop or switch statement around the block takes the request (RC_BREAK or RC_CONTINUE) before the body
    //! of a handler or the top block of its function (#7022)
    DLLLOCAL bool loopTakesRequest(int rc) const {
        return request_targets & (rc == RC_BREAK ? PF_BREAK_OK : PF_CONTINUE_OK);
    }

    //! True if a break or a continue that leaves the block is taken in its function: by a loop or switch statement,
    //! or by the later handler of a handler around it; otherwise it ends the function, and a return that it left goes
    //! on with its value (#6949), as compiled code decides (QoreIRLowering::inlineHandlerRequestEndsFunction(); #7022)
    DLLLOCAL bool requestTakenInFunction(int rc, const QoreValue& return_value) const;

    // start must be the element before the start position
    DLLLOCAL int parseInitIntern(QoreParseContext& parse_context, statement_list_t::iterator start);

    //! Chooses the exit blocks from \a start on whose registration checks the stack (qore_exit_block_check_stack())
    /** A registration that fails leaves the exit blocks after it unregistered, so what the code before them took would
        be kept, such as with "lock(); on_success commit(); on_error rollback();":
        - an exit block in the body of another one, also in a statement in it such as if, a loop or try, does not check
          it (\a in_exit_block): it runs in the same frame, for which the stack was checked when the other one was
          registered
        - of exit blocks that follow each other, only the last on_exit or on_error block checks the stack
        - an on_success block with another exit block anywhere after it in the block does not check it

        An on_exit or on_error block with another exit block after other statements checks it, as the block after it may
        not be reached; an on_success block between them changes nothing.  An on_success block does not check it even if
        other statements follow it before the next exit block: if its own check failed, that block would not be
        registered, and what it releases would be kept.
    */
    DLLLOCAL void chooseExitBlockStackChecks(statement_list_t::iterator start, bool in_exit_block);
    DLLLOCAL void parseCommitIntern(statement_list_t::iterator start);
    //! Checks that the end of the code of the variant cannot be reached without a return statement if it has a declared
    //! return type that does not accept NOTHING (issue #5940)
    DLLLOCAL int parseCheckReturn(const UserVariantBase* uvb);

    DLLLOCAL int execExitHandlers(RuntimeConfig& rc, int stmt_rc, QoreValue& return_value, ExceptionSink* xsink);
    //! A loop body that runs with a pending return: its snapshot restores that return when a break or a continue
    //! abandons another one (#7022)
    //! runs the statements of the block while a debugger is attached (qore#5566)
    DLLLOCAL __attribute__((noinline)) int execInternDebug(RuntimeConfig& rc, QoreValue& return_value,
            ExceptionSink* xsink, bool obe);
    //! runs the function body while a debugger is attached (qore#5566)
    DLLLOCAL __attribute__((noinline)) void execDebugFrame(RuntimeConfig& rc, QoreValue& return_value,
            ExceptionSink* xsink, ThreadLocalProgramData* tlpd);
    //! returns the statement of the block that the debugger requested a jump to, or nullptr (qore#5566)
    DLLLOCAL __attribute__((noinline, cold)) const AbstractStatement* dbgJumpTarget(ThreadLocalProgramData* tlpd,
            int stmt_rc);
    DLLLOCAL int execLoopBodyPending(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink,
            bool takes_continue);
    //! Releases the value of a return that a break or a continue abandons in a loop with no pending return (#7022)
    DLLLOCAL static void releaseAbandonedReturn(QoreValue& return_value, ExceptionSink* xsink);
    DLLLOCAL int execIntern(QoreValue& return_value, ExceptionSink* xsink);
    DLLLOCAL int execIntern(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink);

    DLLLOCAL StatementBlock(qore_program_private_base* p);
};

//! Executes the AST body of a call (qore#8470)
/** The block of the body instantiates its locals before its first statement: memory that it cannot allocate for them
    raises MEMORY-ALLOCATION-ERROR in the call's frame, as a statement raises it (AbstractStatement::exec()), so that
    the call releases what it holds (its gate, parameters, argv, self, its runtime options and location) as on any
    exception of the body; used by every path that runs a body in the AST interpreter: UserVariantBase::evalTiered()
    and the fast calls, deoptimization retries and AST branches of JIT and AOT code (JITRuntime.cpp)
*/
static QORE_INTERN_ALWAYS_INLINE QoreValue qore_exec_call_body(StatementBlock* statements, ExceptionSink* xsink) {
    try {
        return statements->exec(xsink);
    } catch (const std::bad_alloc&) {
        qore_raise_allocation_failure(xsink, "the call of a function");
        return QoreValue();
    }
}

class TopLevelStatementBlock : public StatementBlock {
public:
    DLLLOCAL TopLevelStatementBlock(qore_program_private_base* p) : StatementBlock(p), hwm(statement_list.end()),
            ehwm(statement_list.end()), first(true) {
    }

    DLLLOCAL virtual ~TopLevelStatementBlock();

    //! Frees the code compiled from the top-level statements (IR, AOT context) when the Program's code is deleted
    /** The IR of the top-level code refers to the closures that the code creates (QoreClosureParseNode), whose
        variants keep the Program allocated while they live (UserVariantBase::setProgram()): freeing it only when the
        Program is destroyed would keep both forever (qore#5822).  Called by qore_program_private::del() once no thread
        runs the Program's code and its background compiles are drained (QoreJIT::waitForBgCompileQueue()), as a
        background compile can lower the closures' code.
    */
    DLLLOCAL void delCompiledCode();

    using StatementBlock::parseInit;
    DLLLOCAL int parseInit();

    //! Commits the pending statements and top-level local variables when a commit of the Program starts
    /** Statements that code run by the commit parses are pending after them: a rollback removes only those, and the
        next commit initializes and commits them
    */
    DLLLOCAL virtual void parseCommit(QoreProgram* pgm);

    //! Marks the committed top-level local variables: threads can instantiate them from now on (issue #6462)
    DLLLOCAL void setLocalVarsCommitted();

    DLLLOCAL void parseRollback() {
        // delete all statements after the high water mark (hwm) to the end of the list
        statement_list_t::iterator start = hwm;
        if (start != statement_list.end())
            ++start;
        else
            start = statement_list.begin();

        for (statement_list_t::iterator i = start, e = statement_list.end(); i != e; ++i) {
            qore_delete_statement(*i);
        }

        statement_list.erase_to_end(hwm);
        native_parse_info = committed_native_parse_info;

        // the top-level local variables that the failed parse declared are not the Program's, and a parse that no
        // other one has committed is still the first one, which can declare them (issue #678)
        first = committed_first;
        if (lvars) {
            assert(lvars->size() >= committed_lvars);
            if (committed_lvars) {
                lvars->lv.resize(committed_lvars);
            } else {
                delete lvars;
                lvars = nullptr;
            }
        }
    }

    // local vars are not instantiated here because they are instantiated by the QoreProgram object
    DLLLOCAL virtual int execImpl(QoreValue& return_value, ExceptionSink* xsink);
    DLLLOCAL virtual int execImpl(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink);

    // assign inherited local var list from parent program
    //! Returns the number of the top-level local variables inherited from the parent Program, which are the first
    //! ones of getLVList() and which the code of this Program cannot refer to
    DLLLOCAL unsigned getInheritedLocalVarCount() const {
        return inherited_lvars;
    }

    DLLLOCAL void assignLocalVars(const LVList* lvl) {
        assert(!lvars);
        lvars = new LVList(*lvl);
        inherited_lvars = lvl->size();
        markCommitted();
    }

    DLLLOCAL void setupLVList(QoreParseContext& parse_context) {
        if (!parse_context.lvids) {
            return;
        }

        if (lvars) {
            lvars->add(parse_context.lvids);
        } else {
            lvars = new LVList(parse_context.lvids);
        }
        parse_context.lvids = 0;
    }

    //! Records the committed statements that no run has executed yet as executed, and returns their number
    /** For Program::skipPendingStatements(); the caller holds the parse lock of the Program, so that no parse changes
        the committed statements (issue #6511)
    */
    DLLLOCAL int64 skipUnexecuted() {
        std::lock_guard<std::mutex> lg(qore_cache_stripe_lock(this));
        if (hwm == statement_list.end()) {
            return 0;
        }
        statement_list_t::iterator i = ehwm;
        if (i == statement_list.end()) {
            i = statement_list.begin();
        } else {
            ++i;
        }
        int64 rv = 0;
        statement_list_t::iterator stop = hwm;
        ++stop;
        for (; i != stop; ++i) {
            ++rv;
        }
        if (rv) {
            ehwm = hwm;
            // the top-level code compiled ahead of time covers the statements skipped: it does not run either
            aot_toplevel_ran = true;
        }
        return rv;
    }

protected:
    QoreNativeParseInfo committed_native_parse_info;
    // iterator to last commit element in statement list (for parsing)
    statement_list_t::iterator hwm;
    // iterator to the last element of the statement list that a run has executed or is executing (for REPARSE mode
    // execution, where a run claims each statement before it executes it: issue #6511); changed with the lock of
    // qore_cache_stripe_lock() for the block held (issues #6475, #6511)
    statement_list_t::iterator ehwm;
    //! true once the top-level code compiled ahead of time has run in REPARSE mode, which runs it once (issue #6474)
    //! guarded by the same lock (see claimAOTToplevelRun())
    bool aot_toplevel_ran = false;

    //! Records the statements that the code has when a run starts as executed (issue #6475)
    /** A run outside of REPARSE mode executes all of them, so a run after PO_ALLOW_REPARSE is set later executes only
        the statements of later parses; the statements after one that raised an exception are recorded as well, as
        the code that runs outside of REPARSE mode does not record the last one that it ran.  The list cannot change
        while the code runs, as the Program cannot be parsed while threads run it.
    */
    DLLLOCAL void markExecuted() {
        if (!statement_list.empty()) {
            std::lock_guard<std::mutex> lg(qore_cache_stripe_lock(this));
            ehwm = statement_list.last();
        }
    }

    //! Claims the run of the top-level code compiled ahead of time in REPARSE mode, which runs it once (issue #6474)
    /** The statements that the code has are recorded as executed in the same step, under the lock that the runs that
        execute the statements claim them with, so that a run in another thread that does not run the compiled code
        does not execute them too (issue #6511).
        @return true if this run runs the compiled code
    */
    DLLLOCAL bool claimAOTToplevelRun() {
        std::lock_guard<std::mutex> lg(qore_cache_stripe_lock(this));
        if (aot_toplevel_ran) {
            return false;
        }
        aot_toplevel_ran = true;
        if (!statement_list.empty()) {
            ehwm = statement_list.last();
        }
        return true;
    }
    // true only the first time parseInit() is called
    bool first;
    // the values of first and of the size of lvars that a rollback restores: those of the last commit (issue #678)
    bool committed_first = true;
    size_t committed_lvars = 0;

    //! Records the top-level local variables and the state of the first parse that a rollback restores
    DLLLOCAL void markCommitted() {
        committed_first = first;
        committed_lvars = lvars ? lvars->size() : 0;
    }
    // the number of the local vars at the beginning of lvars that are inherited from the parent program; they are
    // instantiated at runtime for the code of the parent program, but they are not visible to the code of this program
    unsigned inherited_lvars = 0;

    // Cached IR for top-level code (avoids re-lowering on repeat calls)
    mutable QoreIRFunction* cached_toplevel_ir = nullptr;
    //! the lowering of the code to IR, once, unless a request pending for its thread stops it (qore#8321)
    mutable QoreRetryableOnce toplevel_ir_once;
    mutable bool toplevel_ir_failed = false;
    //! the parse options of the code of \a cached_toplevel_ir, which it runs with (see toplevelCodeParseOptions())
    mutable QoreParseOptions cached_toplevel_ir_po;
    //! true if \a cached_toplevel_ir_po is set: the IR was lowered from statements
    mutable bool cached_toplevel_ir_po_set = false;
    // Reason string recorded on IR-lowering failure; used to raise
    // IR-COMPILATION-ERROR from subsequent execImpl calls under %modern.
    mutable std::string toplevel_ir_fail_reason;

    // AOT pre-compiled top-level function pointer
    using JitFunctionPtr = uint64_t (*)(ExceptionSink*);
    mutable JitFunctionPtr cached_toplevel_jit_fn = nullptr;

    // AOT pre-compiled top-level function with context
    using AotFunctionPtr = uint64_t (*)(QoreAOTContext*, ExceptionSink*);
    mutable AotFunctionPtr cached_toplevel_aot_fn = nullptr;
    mutable QoreAOTContext* cached_toplevel_aot_ctx = nullptr;
    //! the debug IR of top-level code compiled ahead of time, which runs while a debugger is attached (qore#5851)
    mutable QoreIRFunction* cached_toplevel_aot_debug_ir = nullptr;
    mutable QoreForkSafeMutex toplevel_aot_debug_ir_mutex;

    //! Runs the IR of the top-level code: compiled by the JIT if \a use_jit, or in the IR interpreter
    //! returns the parse options of the top-level code, which its lowered code runs with
    DLLLOCAL QoreParseOptions toplevelCodeParseOptions() const;
    DLLLOCAL int execIR(QoreIRFunction* ir_func, bool use_jit, const QoreParseOptions& runtime_parse_options,
            QoreProgram* pgm, QoreValue& return_value, ExceptionSink* xsink);

    //! Returns the debug IR of top-level code compiled ahead of time, made from its image on first use (qore#5851)
    /** @return the debug IR, or nullptr with an exception in \a xsink
    */
    DLLLOCAL QoreIRFunction* getAOTDebugIR(ExceptionSink* xsink) const;

public:
    //! Register a pre-compiled AOT function pointer for top-level code
    DLLLOCAL void registerPrecompiledTopLevel(JitFunctionPtr fn) {
        cached_toplevel_jit_fn = fn;
    }

    //! Register a pre-compiled AOT function pointer with context for top-level code
    DLLLOCAL void registerPrecompiledAOTTopLevel(AotFunctionPtr fn, QoreAOTContext* ctx);

    //! Set the local variable list from AOT context (for stripped binary deserialization)
    /** This must be called after registerPrecompiledAOTTopLevel() so that doTopLevelInstantiation()
        can properly instantiate the local variables before the JIT code runs.
        @param ctx the AOT context containing LocalVar* pointers
    */
    DLLLOCAL void setLVarsFromAOTContext(QoreAOTContext* ctx);
};

// parse variable stack
class VNode {
public:
    LocalVar* lvar;
    VNode* next;

    DLLLOCAL VNode(LocalVar* lv, const QoreProgramLocation* n_loc = nullptr, int n_refs = 0,
            bool n_top_level = false);

    DLLLOCAL ~VNode();

    DLLLOCAL void appendLocation(QoreString& str);

    DLLLOCAL void setRef() {
        ++refs;
    }

    DLLLOCAL bool setBlockStart(bool bs = true) {
        bool rc = block_start;
        block_start = bs;
        return rc;
    }

    DLLLOCAL bool isBlockStart() const {
        return block_start;
    }

    DLLLOCAL bool isReferenced() const {
        return refs;
    }

    DLLLOCAL int refCount() const {
        return refs;
    }

    DLLLOCAL bool isTopLevel() const {
        return top_level;
    }

    DLLLOCAL const char* getName() const;

    // searches to marker and then jumps to global thread-local variables
    DLLLOCAL VNode* nextSearch() const;

protected:
    // # of times this variable is referenced in code
    int refs;

    // to store parse location in case of errors
    const QoreProgramLocation* loc;
    bool block_start;
    bool top_level;
    //! the parse options and warning mask in effect where the variable is declared, under which the warnings raised
    //! when it goes out of scope are checked (issue #6589)
    ParseWarnOptions decl_opts;
    //! true if decl_opts is set (a variable declared in a Program's code)
    bool has_decl_opts = false;
};

//! Owns an exception that a catch block caught (taken from its sink) until it goes out of scope, where it is deleted
/** The hash of the exception for the catch block is made after the exception was taken from the sink: when it cannot
    be allocated (std::bad_alloc), the exception and its values are released here (qore#8467)
*/
class CaughtExceptionHolder {
public:
    DLLLOCAL CaughtExceptionHolder(QoreException* e, ExceptionSink* xsink) : e(e), xsink(xsink) {
    }

    DLLLOCAL ~CaughtExceptionHolder();

    DLLLOCAL CaughtExceptionHolder(const CaughtExceptionHolder&) = delete;
    DLLLOCAL CaughtExceptionHolder& operator=(const CaughtExceptionHolder&) = delete;

private:
    QoreException* e;
    ExceptionSink* xsink;
};

class CatchExceptionHelper {
private:
    QoreException* e;
    //! the sink of the exception handled before, set again when the handler ends
    ExceptionSink* sink;

public:
    //! for a catch block: \a n_e is held by no sink
    DLLLOCAL CatchExceptionHelper(QoreException* n_e) : e(catch_swap_exception(n_e)),
            sink(catch_swap_exception_sink(nullptr)) {
    }

    //! for an on_error handler: \a n_e is the first exception of \a n_sink, whose chain is the rest of the sink, which
    //! Qore::set_exception_chain() changes with it (qore#8755)
    DLLLOCAL CatchExceptionHelper(QoreException* n_e, ExceptionSink* n_sink) : e(catch_swap_exception(n_e)),
            sink(catch_swap_exception_sink(n_sink)) {
        assert(n_sink);
    }

    DLLLOCAL ~CatchExceptionHelper() {
        catch_swap_exception_sink(sink);
        catch_restore_exception(e);
    }
};

//! Helper class to save and restore narrowed types for branch tracking
/** This class is used during if/else and switch statement parsing to track
    narrowed types across branches. It saves the current narrowed types before
    parsing a branch and can restore them after, allowing each branch to
    have independent type narrowing while ensuring the correct merged type
    is used after the branching statement.
*/
class NarrowedTypeHelper {
private:
    struct narrowed_state_t {
        LocalVar* lvar;
        const QoreTypeInfo* type_info;
        bool lvalue_dropped;
    };
    typedef std::vector<narrowed_state_t> type_map_t;
    type_map_t saved_types;
    std::vector<type_map_t> branch_types;

public:
    //! Save the current narrowed types of all local auto variables
    DLLLOCAL void saveState();

    //! Restore the narrowed types to the saved state
    DLLLOCAL void restoreState();

    //! Record current branch types and restore to saved state
    /** Call this after parsing each branch to record its final types
        and restore to the pre-branch state for the next branch
    */
    DLLLOCAL void recordBranchAndRestore();

    //! Merge all recorded branch types and apply the common type
    /** Call this after all branches have been parsed to compute and
        apply the common type across all branches
    */
    DLLLOCAL void mergeAndApply();

    //! Record the saved state as an implicit branch (for if without else)
    /** When there is no else branch, the implicit else path preserves the
        original types. This method records the saved types as a branch so
        that mergeAndApply() considers both paths.
    */
    DLLLOCAL void recordSavedAsImplicitBranch();
};

//! Helper class to save and merge local-variable assignment state for branch tracking
class AssignedStateHelper {
private:
    //! the flow-sensitive assignment state of a local variable
    struct assigned_state_t {
        //! assigned on every path
        bool assigned;
        //! assigned on some path; see LocalVar::mayBeAssigned()
        bool may_be_assigned;
    };
    typedef std::vector<std::pair<LocalVar*, assigned_state_t>> state_map_t;
    state_map_t saved_states;
    std::vector<state_map_t> branch_states;
    //! the point of the sequence of changes of the assignment state when the state was saved
    uint64_t saved_seq = 0;

    DLLLOCAL static assigned_state_t getState(const LocalVar* lvar);

public:
    //! Save the current assignment state of all visible local variables
    DLLLOCAL void saveState();

    //! Restore assignment state to the saved state
    DLLLOCAL void restoreState();

    //! Record current branch assignment state
    DLLLOCAL void recordBranch();

    //! Record current branch assignment state and restore to saved state
    DLLLOCAL void recordBranchAndRestore();

    //! Merge recorded branch states and apply only assignments common to all branches
    DLLLOCAL void mergeAndApply();

    //! Mark all saved local variables as not definitely assigned
    DLLLOCAL void markSavedUnassigned();

    //! Record the saved state as an implicit branch
    DLLLOCAL void recordSavedAsImplicitBranch();

    //! Applies the changes made since the state was saved to the current state of the saved variables
    /** A variable that may have been assigned since the save may be assigned, and one that was the operand of
        \c delete or \c remove since the save is not definitely assigned.  Used where control can leave code in the
        middle of it, so that the state at the end of the code does not describe every path out of it: at the end of
        a loop, which \c break and \c continue leave, at the start of a \c catch block, which an exception in the
        \c try block reaches, and at the start of a \c case block, which the previous one can fall through to
        (qore#5937).  Does not allocate memory.
    */
    DLLLOCAL void applyChangesSinceSave();

    //! Merges the state of code that can run any number of times, including none, into the saved state
    /** The state after the code is the merge of the saved state and the current one, with the changes since the save
        applied; see applyChangesSinceSave().  Does not allocate memory.
    */
    DLLLOCAL void mergeLoopAndApply();

    //! Records the changes since the state was saved as effects of an on_exit, on_success or on_error block, which
    //! apply when the enclosing block exits; see parse_add_block_exit_effect()
    DLLLOCAL void recordChangesAsBlockExitEffects() const;

    //! Drops left-side narrowing for any saved auto local variable that was assigned or cleared since saveState()
    //! without disturbing its narrowedTypeInfo used by the read compatibility rule (qore#10455)
    DLLLOCAL void dropNarrowedLValuesSinceSave();
};

//! Drops left-side narrowing for any visible auto local variable assigned or cleared since \a seq (qore#10455)
DLLLOCAL void parse_drop_narrowed_lvalues_since(uint64_t seq);

//! Merges the assignment state of local variables in code that can run any number of times, including none, when it
//! goes out of scope; see AssignedStateHelper::mergeLoopAndApply()
class ParseLoopAssignedStateHelper {
public:
    DLLLOCAL ParseLoopAssignedStateHelper() {
        ash.saveState();
    }

    DLLLOCAL ~ParseLoopAssignedStateHelper() {
        ash.mergeLoopAndApply();
        ash.dropNarrowedLValuesSinceSave();
    }

    ParseLoopAssignedStateHelper(const ParseLoopAssignedStateHelper&) = delete;
    ParseLoopAssignedStateHelper& operator=(const ParseLoopAssignedStateHelper&) = delete;

private:
    AssignedStateHelper ash;
};

//! Merges the assignment state of local variables at each continue statement of a do statement into the state in which
//! the condition of the statement is parsed
/** The condition runs after the end of the body and after each continue statement that belongs to the statement; the
    ones of a loop in the body belong to that loop (see ParseDeferredScopeHelper).  The effects of the on_exit,
    on_success and on_error blocks that a continue statement leaves are not in its state: a variable that such a block
    deletes and that the rest of the body assigns again counts as assigned in the condition, which then has no warning
    (compiled code takes no variable that is ever deleted as assigned; see LocalVar::everDeleted())
*/
class ParseContinueStateHelper {
public:
    //! to be created directly before the body of the statement is parsed
    DLLLOCAL ParseContinueStateHelper();

    DLLLOCAL ~ParseContinueStateHelper();

    //! Merges the recorded states into the current state; to be called when the body has been parsed
    DLLLOCAL void finishBody();

    //! Records the state at a continue statement for the do statement that it belongs to, if any
    DLLLOCAL static void recordContinue();

    ParseContinueStateHelper(const ParseContinueStateHelper&) = delete;
    ParseContinueStateHelper& operator=(const ParseContinueStateHelper&) = delete;

private:
    AssignedStateHelper ash;
    ParseContinueStateHelper* prev;
    bool recorded = false;
};

#endif // _QORE_STATEMENT_BLOCK_H
