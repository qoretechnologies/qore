/*
    Statement.cpp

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
#include "qore/intern/QoreStatementTemps.h"
#include "qore/intern/StatementBlock.h"
#include "qore/intern/ReturnStatement.h"
#include "qore/intern/OnBlockExitStatement.h"
#include "qore/intern/DebugStatement.h"
#include "qore/intern/ParserSupport.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/RuntimeConfig.h"
#include "qore/intern/qore_debug_narrowing.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/QoreIR.h"
#include "qore/intern/QoreIRAnalysis.h"
#include "qore/intern/QoreIRBuilder.h"
#include "qore/intern/QoreIRLowering.h"
#include "qore/intern/QoreIRInterpreter.h"
#include "qore/intern/QoreIRVerifier.h"
#include "qore/intern/QoreIRPrinter.h"
#include "qore/intern/QoreJIT.h"
#include "qore/intern/QoreAOT.h"
#include "qore/intern/QoreJITException.h"


#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <optional>
#include "qore/intern/QoreDeferredRelease.h"
#include "qore/intern/QoreCompletionAnalysis.h"
#include "qore/intern/QoreValueExceptionOps.h"

// Defined in Function.cpp - collects all local variables from a StatementBlock and nested blocks
extern void collectAllStatementLocals(const StatementBlock* block, std::vector<LocalVar*>& locals);
extern void removeBlockLocalsFromBodyLocals(const StatementBlock* block, std::vector<LocalVar*>& locals);

VNode::VNode(LocalVar* lv, const QoreProgramLocation* n_loc, int n_refs, bool n_top_level) :
        lvar(lv), refs(n_refs), loc(n_loc), block_start(false), top_level(n_top_level) {
    // the options of the declaration: the variable can go out of scope after the statement that declares it, when its
    // block is initialized, under other options (those of the commit; issue #6589)
    if (lvar) {
        if (QoreProgram* pgm = getProgram()) {
            decl_opts = qore_program_private::getParseWarnOptions(pgm);
            has_decl_opts = true;
        }
    }
    next = update_get_vstack(this);
    // the variable below this one in its frame, for the chains of the local variables that statements can refer to;
    // the chain of a function ends with its first variable, as the top-level variables, which have global scope, are
    // visible to all code (see ProgramControl::getStatementIdInfo()); see LocalVar::setParseScopePrev()
    if (lvar) {
        lvar->setParseScopePrev(next ? next->lvar : nullptr);
    }

    //printd(5, "VNode::VNode() this: %p '%s' %p top_level: %d\n", this, lvar ? lvar->getName() : "n/a", lvar, top_level);

    if (top_level) {
        save_global_vnode(this);
    }
}

VNode::~VNode() {
    //printd(5, "VNode::~VNode() this: %p '%s' %p top_level: %d\n", this, lvar ? lvar->getName() : "n/a", lvar,
    //    top_level);

    if (lvar && !refs && !lvar->isAssigned()) {
        const QoreTypeInfo* ti = lvar->parseGetTypeInfo();
        if (!QoreTypeInfo::parseAcceptsReturns(ti, NT_OBJECT)) {
            // the warning is raised as the code that declares the variable enables it (issue #6589)
            std::optional<ParseWarnHelper> pwh;
            if (has_decl_opts) {
                pwh.emplace(decl_opts);
            }
            qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_UNREFERENCED_VARIABLE,
                "UNREFERENCED-VARIABLE", "local variable '%s' was declared in this block but not referenced; to " \
                "disable this warning, use '%%disable-warning unreferenced-variable' in your code", lvar->getName());
        }
    }

    if (top_level) {
        save_global_vnode(nullptr);
        //printd(5, "VNode::~VNode() this: %p deleting top-level global vnode\n", this);
    }
}

void VNode::appendLocation(QoreString& str) {
    if (loc) {
        str.concat(" at ");
        loc->toString(str);
    }
}

const char* VNode::getName() const {
    return lvar->getName();
}

// searches to marker and then jumps to global thread-local variables
VNode* VNode::nextSearch() const {
    //printd(5, "VNode::nextSearch() next->lvar: %p top_level: %d\n", next ? next->lvar : 0, top_level);

    if ((next && next->lvar) || top_level)
        return !next || next->lvar ? next : nullptr;

    // skip to global thread-local variables
    VNode* rv = get_global_vnode();
    assert(!rv || rv->lvar);
    //printd(5, "VNode::nextSearch() returning global VNode %p '%s'\n", rv, rv ? rv->getName() : "n/a");
    return rv;
}

class BlockStartHelper {
public:
    DLLLOCAL BlockStartHelper(QoreParseContext& parse_context) : parse_context(parse_context) {
        lvids = parse_context.lvids;
        parse_context.lvids = 0;
        VNode* v = getVStack();
        //printd(5, "BlockStartHelper::BlockStartHelper() v=%p ibs=%d\n", v, v ? v->isBlockStart() : 0);
        bs = v ? v->setBlockStart(true) : true;
    }

    DLLLOCAL ~BlockStartHelper() {
        //printd(5, "BlockStartHelper::~BlockStartHelper() bs=%d\n", bs);
        if (!bs) {
            getVStack()->setBlockStart(false);
        }
        if (parse_context.lvids != lvids) {
            parse_context.lvids = lvids;
        }
    }

protected:
    QoreParseContext& parse_context;
    int lvids;
    bool bs;
};

//! the initialization expressions being parsed in the current variable block of the thread (qore#526)
static thread_local QoreParseInitializerTarget* parse_initializer_targets = nullptr;

QoreParseInitializerTarget::QoreParseInitializerTarget(const void* target, const char* member) : target(target),
        member(member), cenv(thread_get_closure_parse_env()), prev(parse_initializer_targets) {
    parse_initializer_targets = this;
}

QoreParseInitializerTarget::~QoreParseInitializerTarget() {
    assert(parse_initializer_targets == this);
    parse_initializer_targets = prev;
}

int QoreParseInitializerTarget::raiseUseError(const QoreProgramLocation* use_loc, const char* what,
        const char* name) {
    if (!use_loc) {
        return 0;
    }
    qore_program_private::makeParseException(getProgram(), *use_loc, "PARSE-EXCEPTION",
        new QoreStringNodeMaker("%s '%s' is used in its own initialization expression, where it has no value yet",
            what, name));
    return -1;
}

void QoreParseInitializerTarget::parseUse(const void* target, const char* member, const QoreProgramLocation* loc) {
    if (!target) {
        return;
    }
    for (QoreParseInitializerTarget* t = parse_initializer_targets; t; t = t->prev) {
        if (t->target != target || (member ? !t->member || strcmp(member, t->member) : (bool)t->member)) {
            continue;
        }
        // a use in a closure created in the expression is read when the closure is called
        if (!t->use_loc && thread_get_closure_parse_env() == t->cenv) {
            t->use_loc = loc;
        }
        return;
    }
}

QoreParseInitializerTarget* QoreParseInitializerTarget::swapCurrent(QoreParseInitializerTarget* targets) {
    QoreParseInitializerTarget* rv = parse_initializer_targets;
    parse_initializer_targets = targets;
    return rv;
}

//! the recorder of the use of an object of the member initialization expression being parsed in the current variable
//! block of the thread (qore#8987)
static thread_local QoreParseObjectUseRecorder* parse_object_use_recorder = nullptr;

void QoreParseObjectUseRecorder::parseUse() {
    if (parse_object_use_recorder) {
        parse_object_use_recorder->use = true;
    }
}

QoreParseObjectUseRecorder* QoreParseObjectUseRecorder::swapCurrent(QoreParseObjectUseRecorder* recorder) {
    QoreParseObjectUseRecorder* rv = parse_object_use_recorder;
    parse_object_use_recorder = recorder;
    return rv;
}

VariableBlockHelper::VariableBlockHelper() : closure_parse_env(thread_get_closure_parse_env()),
        initializer_targets(QoreParseInitializerTarget::swapCurrent(nullptr)),
        object_use_recorder(QoreParseObjectUseRecorder::swapCurrent(nullptr)) {
   new VNode(0);
   thread_set_closure_parse_env(nullptr);
   //printd(5, "VariableBlockHelper::VariableBlockHelper() this=%p pushed %p\n", this, 0);
}

DeclarationParseScopeHelper::DeclarationParseScopeHelper() : vstack(update_get_vstack(nullptr)),
        closure_parse_env(thread_get_closure_parse_env()) {
    // a frame marker with nothing below it: the search continues with the top-level local variables (see
    // VNode::nextSearch())
    new VNode(nullptr);
    thread_set_closure_parse_env(nullptr);
}

DeclarationParseScopeHelper::~DeclarationParseScopeHelper() {
    thread_set_closure_parse_env(closure_parse_env);
    std::unique_ptr<VNode> vnode(getVStack());
    assert(vnode.get());
    assert(!vnode->lvar);
    assert(!vnode->next);
    updateVStack(vstack);
}

VariableBlockHelper::~VariableBlockHelper() {
   QoreParseObjectUseRecorder::swapCurrent(object_use_recorder);
   QoreParseInitializerTarget::swapCurrent(initializer_targets);
   thread_set_closure_parse_env(closure_parse_env);
   std::unique_ptr<VNode> vnode(getVStack());
   assert(vnode.get());
   updateVStack(vnode->next);
   //printd(5, "VariableBlockHelper::~VariableBlockHelper() this=%p got %p\n", this, vnode->lvar);
}

std::string QoreNativeParseInfo::describe() const {
    assert(legacy_location);
    return std::string("native execution requires every statement and expression to use %modern; ")
        + (directive ? directive : "non-%modern parse options") + " at " + legacy_location->getFile()
        + " line " + std::to_string(legacy_location->start_line) + " requires the AST tier";
}

StatementBlock::StatementBlock(qore_program_private_base* p) : AbstractStatement(p) {
}

StatementBlock::StatementBlock(qore_program_private_base* p, const QoreProgramLocation* n_loc)
        : AbstractStatement(p) {
    if (n_loc) {
        loc = n_loc;
    }
}

StatementBlock::StatementBlock(int sline, int eline) : AbstractStatement(sline, eline) {
}

StatementBlock::StatementBlock(int sline, int eline, AbstractStatement* s) : AbstractStatement(sline, eline) {
    addStatement(s);
}

//! the entry of a block, or of the start of a frame's blocks, in the chain of the blocks that the thread runs while a
//! debugger is attached (ThreadLocalProgramData::dbg_block_chain, qore#5566)
/** Nothing is done when no debugger is attached; an entry that cannot be allocated is left out, and a jump to its
    block is then refused
*/
class DbgBlockChainHelper {
public:
    //! nothing is done until push() is called, which the code calls only when a debugger is attached: without one, the
    //! block costs no more than the check of its pointer here (qore#5566)
    DLLLOCAL DbgBlockChainHelper() = default;

    //! adds the entry of the block, or of the start of a frame (\a block nullptr)
    DLLLOCAL void push(ThreadLocalProgramData* tlpd, const StatementBlock* block) {
        assert(!this->tlpd);
        if (!tlpd->dbgPushBlock(block, idx)) {
            return;
        }
        this->tlpd = tlpd;
        this->block = block;
    }

    DLLLOCAL ~DbgBlockChainHelper() {
        if (__builtin_expect(tlpd != nullptr, 0)) {
            pop();
        }
    }

    //! removes the entry; out of line, as it runs only while a debugger is attached
    DLLLOCAL __attribute__((noinline, cold)) void pop() {
        tlpd->dbgPopBlock(block, idx);
    }

    //! records the statement of the block that runs
    DLLLOCAL void setCurrent(const AbstractStatement* st) {
        if (tlpd) {
            tlpd->dbgSetCurrentStatement(idx, st);
        }
    }

    DbgBlockChainHelper(const DbgBlockChainHelper&) = delete;
    DbgBlockChainHelper& operator=(const DbgBlockChainHelper&) = delete;

private:
    ThreadLocalProgramData* tlpd = nullptr;
    //! the block of the entry, or nullptr for the start of a frame (set by push())
    const StatementBlock* block;
    //! the position of the entry in dbg_block_chain (set by push())
    size_t idx;
};

QoreValue StatementBlock::exec(ExceptionSink* xsink) {
    //QORE_TRACE("StatementBlock::exec()");
    QoreValue return_value{};
    RuntimeConfig& rc = rc_get_current_ref();
    // Debug hooks must consult the authoritative current thread-program data — the
    // instance a debugger attaches to (get_thread_local_program_data()) — not the
    // value cached in the execution context, which can be a stale or duplicate
    // ThreadLocalProgramData for the same (program, thread) and would silently make
    // the debugger/line-coverage miss statements. The IR interpreter already
    // resolves the tlpd this way; the cached value is only a fallback when the
    // thread has no current program-data set up yet.
    ThreadLocalProgramData* tlpd = get_thread_local_program_data();
    if (!tlpd) {
        tlpd = rc.getThreadLocalProgramData();
    }
    // while a debugger is attached, the frame runs in execDebugFrame(), with the start of its blocks in the chain of
    // the thread's blocks (qore#5566)
    if (tlpd && tlpd->runtimeCheck()) {
        execDebugFrame(rc, return_value, xsink, tlpd);
        return return_value;
    }
    execImpl(rc, return_value, xsink);
    if (tlpd && tlpd->runtimeCheck()) {
        tlpd->dbgFunctionExit(this, return_value, xsink);
    }
    return return_value;
}

//! runs the function body while a debugger is attached, with the start of its blocks in the chain of the thread's
//! blocks (qore#5566)
void StatementBlock::execDebugFrame(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink,
        ThreadLocalProgramData* tlpd) {
    DbgBlockChainHelper dbg_frame;
    dbg_frame.push(tlpd, nullptr);
    tlpd->dbgFunctionEnter(this, xsink);
    execImpl(rc, return_value, xsink);
    if (tlpd->runtimeCheck()) {
        tlpd->dbgFunctionExit(this, return_value, xsink);
    }
}

void StatementBlock::addStatement(AbstractStatement* s) {
    //QORE_TRACE("StatementBlock::addStatement()");

    if (s) {
        statement_list.push_back(s);
        OnBlockExitStatement* obe = dynamic_cast<OnBlockExitStatement*>(s);
        if (obe)
            on_block_exit_list.push_front(std::make_pair(obe->getType(), obe->getCode()));
    }
}

void StatementBlock::del() {
    //QORE_TRACE("StatementBlock::del()");
    for (statement_list_t::iterator i = statement_list.begin(), e = statement_list.end(); i != e; ++i) {
        qore_delete_statement(*i);
    }

    statement_list.clear();

    if (lvars) {
        delete lvars;
        lvars = nullptr;
    }
}

int StatementBlock::execImpl(QoreValue& return_value, ExceptionSink* xsink) {
    RuntimeConfig& rc = rc_get_current_ref();
    return execImpl(rc, return_value, xsink);
}

int StatementBlock::execImpl(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink) {
    //QORE_TRACE("StatementBlock::execImpl()");
    // instantiate local variables
    LVListInstantiator lvi(xsink, lvars);

    return execIntern(rc, return_value, xsink);
}

namespace {
// An outer return can survive a debugger's break or continue that drops a nested return. Data values can
// be retained for that path. A value whose release can run a destructor has to be released by the return
// statement that replaced it (#5992). Observe its slot without taking a reference to it.
class PendingReturnSnapshot {
public:
    explicit PendingReturnSnapshot(ExceptionSink* xsink) : saved(xsink) {
    }

    ~PendingReturnSnapshot() {
        stopObserving();
    }

    //! the innermost active snapshot of the thread (qore_pending_return_snapshot_tls)
    static PendingReturnSnapshot* getActive() {
        return static_cast<PendingReturnSnapshot*>(qore_pending_return_snapshot_tls);
    }

    void capture(QoreValue& slot) {
        assert(!observed);
        if (!slot.isNothing()) {
            observed = &slot;
            previous = getActive();
            qore_pending_return_snapshot_tls = this;
            replaced = false;
        }
    }

    void reset() {
        stopObserving();
        saved = QoreValue();
    }

    void restore(QoreValue& slot, ExceptionSink* xsink) {
        bool unchanged = observed && !replaced;
        stopObserving();
        if (!unchanged) {
            replacing(slot);
            ValueHolder abandoned(slot, xsink);
            slot = saved.release();
        }
    }

    static void replacing(QoreValue& slot) {
        for (auto* p = getActive(); p; p = p->previous) {
            if (p->observed == &slot && !p->replaced) {
                if (!qore_return_release_observable(slot)) {
                    p->saved = slot.refSelf();
                }
                p->replaced = true;
            }
        }
    }

private:
    QoreValue* observed = nullptr;
    PendingReturnSnapshot* previous = nullptr;
    bool replaced = false;
    ValueHolder saved;

    void stopObserving() {
        if (observed) {
            assert(getActive() == this);
            qore_pending_return_snapshot_tls = previous;
            observed = nullptr;
        }
    }
};

}

constinit thread_local void* qore_pending_return_snapshot_tls = nullptr;

constinit thread_local QoreHandlerRun* qore_handler_run_tls = nullptr;

bool StatementBlock::requestTakenInFunction(int rc, const QoreValue& return_value) const {
    assert(rc == RC_BREAK || rc == RC_CONTINUE);
    if (loopTakesRequest(rc)) {
        return true;
    }
    // the request goes on as one of each handler around the block: a later handler of a handler that is not the last
    // takes it, or a loop or switch statement around the block that declares the handler
    // the walk follows the return slot of the code around the block: a try statement's blocks have one of their own,
    // which a request passes as it is (QoreTryReturnSlotHelper)
    const QoreValue* slot = &return_value;
    for (const QoreHandlerRun* r = qore_handler_run_tls; r && r->slot == slot; r = r->previous) {
        if (r->alias_of) {
            slot = r->alias_of;
            continue;
        }
        if (!r->last || r->block->loopTakesRequest(rc)) {
            return true;
        }
    }
    return false;
}

void qore_replacing_return_notify(QoreValue& slot) {
    PendingReturnSnapshot::replacing(slot);
}

void StatementBlock::releaseAbandonedReturn(QoreValue& return_value, ExceptionSink* xsink) {
    // the snapshots that observe this slot (none in a loop with no pending return: kept for consistency) are told
    PendingReturnSnapshot::replacing(return_value);
    ValueHolder abandoned(return_value, xsink);
    return_value = QoreValue();
}

int StatementBlock::execLoopBody(QoreValue& return_value, ExceptionSink* xsink, bool takes_continue) {
    return execLoopBody(rc_get_current_ref(), return_value, xsink, takes_continue);
}

int StatementBlock::execLoopBodyPending(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink,
        bool takes_continue) {
    // A loop inside an exit handler can already have an enclosing return. Restore it when this iteration
    // abandons a different return, before the next iteration or the statement following the loop (#7022).
    PendingReturnSnapshot enclosing(xsink);
    enclosing.capture(return_value);
    int flow = execImpl(rc, return_value, xsink);
    if (flow == RC_BREAK || (takes_continue && flow == RC_CONTINUE)) {
        enclosing.restore(return_value, xsink);
    }
    return flow;
}

int StatementBlock::execIntern(QoreValue& return_value, ExceptionSink* xsink) {
    RuntimeConfig& rc = rc_get_current_ref();
    return execIntern(rc, return_value, xsink);
}

int StatementBlock::execIntern(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink) {
    //QORE_TRACE("StatementBlock::execIntern()");
    int stmt_rc = 0;

    assert(xsink);

    //printd(5, "StatementBlock::execIntern() this=%p, lvars=%p, %ld vars\n", this, lvars, lvars->size());

    bool obe = !on_block_exit_list.empty();
    // push "on block exit" iterator if necessary
    if (obe) {
        pushBlock(on_block_exit_list.end());
    }

    // Authoritative current thread-program data for debug hooks (see note in exec()).
    ThreadLocalProgramData* tlpd = get_thread_local_program_data();
    if (!tlpd) {
        tlpd = rc.getThreadLocalProgramData();
    }
    // while a debugger is attached, the block runs in execInternDebug(): this loop is the one without a debugger,
    // which a debugger that attaches while it runs still gets the step events of (qore#5566)
    if (__builtin_expect(tlpd->runtimeCheck(), 0)) {
        // the block's handlers run there too, while the block is in the chain of the thread's blocks
        return execInternDebug(rc, return_value, xsink, obe);
    }
    if (!*xsink) {
        // execute block
        for (auto i : statement_list) {
            if (tlpd->runtimeCheck()) {
                stmt_rc = tlpd->dbgStep(this, i, xsink);
                if (stmt_rc || *xsink) {
                    break;
                }
            }
            stmt_rc = i->exec(rc, return_value, xsink);
            if (*xsink) {
                if (tlpd->runtimeCheck()) {
                    tlpd->dbgException(i, xsink);
                }
                // the block ends with the exception, as the top-level block does (TopLevelStatementBlock::execImpl()):
                // a statement entered with the exception pending does not run, but its entry checks the stack, which
                // raised STACK-LIMIT-EXCEEDED again for each remaining statement of each block that the exception
                // leaves when the stack limit was reached in a statement (qore#8171)
                if (*xsink) {
                    break;
                }
            }
            if (stmt_rc) {
                break;
            }
        }
    }
    return obe ? execExitHandlers(rc, stmt_rc, return_value, xsink) : stmt_rc;
}

//! runs the statements of the block while a debugger is attached: with the block's entry in the chain of the thread's
//! blocks and its step events, at which the debugger can request a jump (qore#5566)
/** @param obe true if the block has exit handlers, which run here

    @return the flow of the block (0, RC_RETURN, RC_BREAK or RC_CONTINUE)
*/
int StatementBlock::execInternDebug(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink, bool obe) {
    // looked up again here, so that the loop without a debugger keeps it in a register (qore#5566)
    ThreadLocalProgramData* tlpd = get_thread_local_program_data();
    if (!tlpd) {
        tlpd = rc.getThreadLocalProgramData();
    }
    DbgBlockChainHelper dbg_chain;
    dbg_chain.push(tlpd, this);
    statement_list_t::iterator i = statement_list.begin();
    // to execute even when block is empty, e.g. while(true);
    int stmt_rc = tlpd->dbgStepAst(this, nullptr, xsink);
    // a jump that the debugger requested at the stop of the block's entry, to a statement of the block
    if (stmt_rc && !*xsink) {
        if (const AbstractStatement* t = dbgJumpTarget(tlpd, stmt_rc)) {
            i = statement_list.find(const_cast<AbstractStatement*>(t));
            stmt_rc = 0;
        }
    }
    if (!stmt_rc && !*xsink) {
        for (statement_list_t::iterator e = statement_list.end(); i != e;) {
            AbstractStatement* st = *i;
            if (tlpd->runtimeCheck()) {
                dbg_chain.setCurrent(st);
                stmt_rc = tlpd->dbgStepAst(this, st, xsink);
                if (stmt_rc || *xsink) {
                    // the thread continues at a statement of the block that the debugger requested
                    if (stmt_rc && !*xsink) {
                        if (const AbstractStatement* t = dbgJumpTarget(tlpd, stmt_rc)) {
                            i = statement_list.find(const_cast<AbstractStatement*>(t));
                            stmt_rc = 0;
                            continue;
                        }
                    }
                    break;
                }
            }
            stmt_rc = st->exec(rc, return_value, xsink);
            if (*xsink && tlpd->runtimeCheck()) {
                tlpd->dbgException(st, xsink);
                if (*xsink) {
                    break;
                }
            }
            if (stmt_rc) {
                // a jump from a block that the statement ran, which it left, to a statement of this block
                if (!*xsink) {
                    if (const AbstractStatement* t = dbgJumpTarget(tlpd, stmt_rc)) {
                        i = statement_list.find(const_cast<AbstractStatement*>(t));
                        stmt_rc = 0;
                        continue;
                    }
                }
                break;
            }
            ++i;
        }
    }
    // the block's handlers, which a stop in them can request a jump in
    return obe ? execExitHandlers(rc, stmt_rc, return_value, xsink) : stmt_rc;
}

//! returns the statement of the block that the debugger requested a jump to, and takes the request (qore#5566)
/** A requested jump leaves the blocks between the stop and the target with RC_RETURN, as a debugger's return request
    does: their exit handlers run and their loops end; the block that has the target takes the request

    @return the target, or nullptr if the request is not for this block (or there is none)

    While the thread is stopped at a step event (ThreadLocalProgramData::dbg_stop_block, which only the thread sets),
    the code that runs on it is code that the debugger's callback runs, not the frame of the stop: it takes no jump,
    which is for the frame of the stop (a call of the same function would take it at its return otherwise), and it
    does not read the request, which the debugger sets in another thread then (qore#9061); the request is read
    without dbg_jump_lock otherwise, as only the thread changes it then
*/
const AbstractStatement* StatementBlock::dbgJumpTarget(ThreadLocalProgramData* tlpd, int stmt_rc) {
    if (stmt_rc != RC_RETURN || tlpd->dbg_stop_block || !tlpd->dbg_jump_target) {
        return nullptr;
    }
    return tlpd->dbgTakeJump(this);
}

int StatementBlock::execExitHandlers(RuntimeConfig& rc, int stmt_rc, QoreValue& return_value, ExceptionSink* xsink) {
    ExceptionSink obe_xsink;
    int nrc = 0;
    // A break or continue from a handler carries its value until it reaches a loop or another
    // handler replaces its request. Keep the return that was pending before that handler (#7022).
    PendingReturnSnapshot before_request(&obe_xsink);
    // the flow of the handlers before the handler that made a request: a return of a handler that ran before it
    // resumes with its value when a later handler takes the request, as compiled code resumes it (#7022)
    int nrc_before_request = 0;
    // a return of this block, or of one of its handlers, gave the value of the return slot
    bool own_return = stmt_rc == RC_RETURN;
    bool error = xsink->isException();
    int ast_on_exit_count = 0;
    for (block_list_t::iterator i = popBlock(), e = on_block_exit_list.end(); i != e; ++i) {
        enum obe_type_e type = (*i).first;
        auto runs = [&type, &error]() -> bool {
            return type == OBE_Unconditional || (!error && type == OBE_Success) || (error && type == OBE_Error);
        };
        if (runs() && (*i).second && (nrc == RC_BREAK || nrc == RC_CONTINUE)) {
            // this handler takes the request of the handler that ran before it: the return that the request
            // abandoned is released (#7022), which can run a destructor that throws; its exception is merged as one
            // of a handler (bug 380), so that it is not in the sink that the handler runs with, and this handler runs
            // only if it still runs with that exception
            ExceptionSink restore_xsink;
            before_request.restore(return_value, &restore_xsink);
            nrc = nrc_before_request;
            if (restore_xsink) {
                xsink->assimilate(restore_xsink);
                if (!error && xsink->isException()) {
                    error = true;
                }
            }
        }
        if (runs()) {
            if ((*i).second) {
                ast_on_exit_count++;
                {
                    // instantiate exception for on_error blocks as an implicit arg
                    std::unique_ptr<SingleArgvContextHelper> argv_helper;
                    std::unique_ptr<CatchExceptionHelper> ex_helper;
                    if (type == OBE_Error) {
                        QoreException* except = qore_exception_sink_ops(xsink).getException();
                        assert(except);
                        ex_helper.reset(new CatchExceptionHelper(except, xsink));
                        argv_helper.reset(new SingleArgvContextHelper(except->makeExceptionObject(), xsink));
                    }
                    {
                        // the handler is a statement of its own
                        QoreStatementTempScope temps(&obe_xsink);
                        // a handler that completes normally keeps the return of a handler that ran before it
                        // (#6677), whose value a return in a later handler replaces (#5992); otherwise the block
                        // takes the request of the last handler run (a debugger's break or continue: #6201); the
                        // return that a request abandoned was released above
                        if (std::next(i) != e) {
                            before_request.capture(return_value);
                        }
                        nrc_before_request = nrc;
                        // the last handler that runs at the exit: no later one runs in the state of the exit, and the
                        // exit is not an error exit, as compiled code decides (QoreIRLowering's last_run; #7022)
                        bool last_run = !error;
                        if (last_run) {
                            for (block_list_t::iterator j = std::next(i); j != e; ++j) {
                                const obe_type_e jtype = (*j).first;
                                if ((*j).second && (jtype == OBE_Unconditional || jtype == OBE_Success)) {
                                    last_run = false;
                                    break;
                                }
                            }
                        }
                        QoreHandlerRunHelper handler_run(return_value, this, last_run);
                        QoreExitBlockStackHelper stack_helper(xsink, (*i).second);
                        int hrc = (*i).second->execImpl(rc, return_value, &obe_xsink);
                        if (hrc != RC_BREAK && hrc != RC_CONTINUE) {
                            before_request.reset();
                        }
                        if (hrc == RC_RETURN) {
                            own_return = true;
                        }
                        if (hrc || nrc != RC_RETURN) {
                            nrc = hrc;
                        }
                    }
                    if (type == OBE_Error) {
                        if (qore_es_private::get(obe_xsink)->rethrown) {
                            qore_es_private::clearForRethrow(*xsink);
                        }
                    }
                }
                // bug 380: make sure and merge every exception after every conditional execution to ensure
                // that all on_(exit|error) statements are executed even if exceptions are thrown
                if (obe_xsink) {
                    qore_exit_block_merge(*xsink, obe_xsink);
                    // a thread_exit is not an exception: the block's on_error handlers do not run after it, as
                    // when the block raises it itself (#5893)
                    if (!error && xsink->isException())
                        error = true;
                }
            }
        }
    }
    // a request in the last handler run leaves the block with a break or a continue: if something in the function
    // takes it (a loop or switch statement, or a later handler), it abandons the return of the block or of its
    // handlers, whose value is released here, when the return is abandoned, as compiled code releases it (an object
    // or a value that owns one at once: #5992), so that the handlers of the blocks around it, which the request
    // passes, do not run with it as a pending return; the snapshots that observe the slot without a replacement keep
    // the data of an enclosing pending return, which resumes; a request that ends the function leaves the return,
    // which goes on with its value (#6949, #7022)
    if ((nrc == RC_BREAK || nrc == RC_CONTINUE) && own_return && !return_value.isNothing()
            && requestTakenInFunction(nrc, return_value)) {
        releaseAbandonedReturn(return_value, xsink);
    }
    if (ast_on_exit_count > 0) {
        static constinit QoreLazyValue<bool> debug_on_exit_setting([]() -> bool {
            QoreEnvironmentValue debug_env_holder("QORE_IR_DEBUG");
            const char* debug_env = debug_env_holder.c_str();
            return debug_env && strstr(debug_env, "on_exit");
        });
        const bool debug_on_exit = debug_on_exit_setting.get();
        if (debug_on_exit) {
            fprintf(stderr, "[ON_EXIT-AST] executed %d on_exit handlers\n", ast_on_exit_count);
            fflush(stderr);
        }
    }
    return nrc ? nrc : stmt_rc;
}

// top-level block (program) execution member function
void StatementBlock::exec() {
    ExceptionSink xsink;
    exec(&xsink);
}

static bool irBlockHasTerminator(const QoreIRBasicBlock* block) {
    if (!block || block->instructions.empty()) {
        return false;
    }
    return isTerminator(block->instructions.back()->opcode);
}

static void push_top_level_local_var(LocalVar* lv, const QoreProgramLocation* loc) {
    lv->setTopLevel();
    new VNode(lv, loc, 1, true);
}

// used for constructor methods sharing a common "self" local variable
void push_local_var(LocalVar* lv, const QoreProgramLocation* loc) {
    new VNode(lv, loc, 1);
}

LocalVar* push_local_var(const char* name, const QoreProgramLocation* loc,
        const QoreTypeInfo* typeInfo, int& err, bool is_auto, int n_refs, int pflag) {
    QoreProgram* pgm = getProgram();

    LocalVar* lv = qore_program_private::get(*pgm)->createLocalVar(name, typeInfo);

    /*
    QoreString ls;
    loc->toString(ls);
    printd(5, "push_local_var() lv: %p name: %s type: %s %s\n", lv, name, QoreTypeInfo::getName(typeInfo),
        ls.c_str());
    */

    bool found_block = false;
    // check stack for duplicate entries
    bool avs = parse_check_parse_option(PO_ASSUME_LOCAL);
    if (is_auto) {
        lv->parseAssigned();
        // a parameter, or another variable that has its value when the code starts
        lv->parseInitialValue();
    } else {
        if (pgm->checkWarning(QP_WARN_DUPLICATE_LOCAL_VARS | QP_WARN_DUPLICATE_BLOCK_VARS) || avs) {
            VNode* vnode = getVStack();
            while (vnode) {
                if (vnode->lvar) {
                    if (!found_block && vnode->isBlockStart())
                        found_block = true;
                    if (!strcmp(vnode->getName(), name)) {
                        if (!found_block) {
                            QoreStringNode* desc = new QoreStringNodeMaker("local variable '%s' was already " \
                                "declared in the same block", name);
                            if (avs) {
                                vnode->appendLocation(*desc);
                                parseException(*loc, "PARSE-ERROR", desc);
                            } else {
                                vnode->appendLocation(*desc);
                                qore_program_private::makeParseWarning(pgm, *loc,
                                    QP_WARN_DUPLICATE_BLOCK_VARS, "DUPLICATE-BLOCK-VARIABLE", desc);
                            }
                        } else if ((pflag & PF_TOP_LEVEL) || !vnode->isTopLevel()) {
                            QoreStringNode* desc = new QoreStringNodeMaker("local variable '%s' was already " \
                                "declared in this lexical scope", name);
                            vnode->appendLocation(*desc);
                            qore_program_private::makeParseWarning(pgm, *loc,
                                QP_WARN_DUPLICATE_LOCAL_VARS, "DUPLICATE-LOCAL-VARIABLE", desc);
                        }
                        break;
                    }
                }
                vnode = vnode->nextSearch();
            }
        }
    }

    //printd(5, "push_local_var(): pushing var %s\n", name);
    if (pflag & PF_TOP_LEVEL) {
        lv->setTopLevel();
        // a later parse of a Program with PO_ALLOW_REPARSE can capture the variable in a closure or take a reference
        // to it, after threads have instantiated it: its storage is that of a closure-bound variable from its
        // declaration, as it cannot change once it is instantiated (issue #6462)
        if (parse_check_parse_option(QoreParseOptions(PO_ALLOW_REPARSE))) {
            lv->setClosureUse();
        }
    }
    new VNode(lv, loc, n_refs, pflag & PF_TOP_LEVEL);
    return lv;
}

int pop_local_var_get_id() {
   std::unique_ptr<VNode> vnode(getVStack());
   assert(vnode.get());
   int refs = vnode->refCount();
   printd(5, "pop_local_var_get_id(): popping var %s (refs=%d)\n", vnode->lvar->getName(), refs);
   updateVStack(vnode->next);
   return refs;
}

LocalVar* pop_local_var(bool set_unassigned) {
   std::unique_ptr<VNode> vnode(getVStack());
   assert(vnode.get());
   LocalVar* rc = vnode->lvar;
   if (set_unassigned) {
      // record the state before discarding it: the reset exists so the next parse of the same
      // signature starts clean, but IR lowering runs afterwards and still needs the answer
      rc->parseFinalizeAssigned();
      rc->parseSetAssignedState(false, false);
   }
   printd(5, "pop_local_var(): popping var %s\n", rc->getName());
   updateVStack(vnode->next);
   return rc;
}

LocalVar* find_local_var(const char* name, bool& in_closure, bool include_top_level) {
    VNode* vnode = getVStack();
    ClosureParseEnvironment* cenv = thread_get_closure_parse_env();
    std::vector<ClosureParseEnvironment*> capture_envs;
    in_closure = false;

    // returns the next node to search, or nullptr if the search would continue from the variables of a function to
    // the top-level local variables of the program (nextSearch() jumps to them instead of following "next") and they
    // are not included
    auto next_search = [include_top_level](VNode* v) -> VNode* {
        VNode* n = v->nextSearch();
        return (!include_top_level && n && n != v->next) ? nullptr : n;
    };

    if (vnode && !vnode->lvar)
        vnode = next_search(vnode);

    //printd(5, "find_local_var('%s' %p) vnode: %p\n", name, name, vnode);

    while (vnode) {
        assert(vnode->lvar);
        for (ClosureParseEnvironment* ce = cenv; ce; ce = ce->getPrev()) {
            if (ce->getHighWaterMark() == vnode) {
                capture_envs.push_back(ce);
            }
        }

        //printd(5, "find_local_var('%s' %p) v: '%s' %p in_closure: %d match: %d\n", name, name, vnode->getName(),
        //    vnode->getName(), in_closure, !strcmp(vnode->getName(), name));

        if (!strcmp(vnode->getName(), name)) {
            //printd(5, "find_local_var() %s in_closure: %d\n", name, in_closure);
            // a reference to self needs an object (qore#8987)
            if (vnode->lvar->isSelf()) {
                QoreParseObjectUseRecorder::parseUse();
            }
            in_closure = !capture_envs.empty();
            for (ClosureParseEnvironment* ce : capture_envs) {
                ce->add(vnode->lvar);
            }
            vnode->setRef();
            return vnode->lvar;
        }
        vnode = next_search(vnode);
    }

    //printd(5, "find_local_var('%s' %p) returning 0 NOT FOUND\n", name, name);
    return 0;
}

void StatementBlock::chooseExitBlockStackChecks(statement_list_t::iterator start, bool in_exit_block) {
    // the statement that checks the stack for the exit blocks up to here
    OnBlockExitStatement* check = nullptr;
    // true if nothing but exit blocks stands between that statement and here
    bool adjacent = false;
    for (statement_list_t::iterator i = start, e = statement_list.end(); i != e; ++i) {
        OnBlockExitStatement* obe = dynamic_cast<OnBlockExitStatement*>(*i);
        if (!obe) {
            // an empty statement, or a disabled @debug statement, does nothing; an enabled one is passed over, too, so
            // that the code runs alike in both cases
            StatementBlock* block = dynamic_cast<StatementBlock*>(*i);
            if (!(block && block->statement_list.empty()) && !dynamic_cast<DebugStatement*>(*i)) {
                adjacent = false;
            }
            continue;
        }
        if (!obe->getCode()) {
            continue;
        }
        if (in_exit_block) {
            obe->setChecksStack(false);
            continue;
        }
        if (check && obe->getType() == OBE_Success && check->getType() != OBE_Success) {
            // the check of the other block covers this one, which runs in the same frame; it says nothing about the
            // statements between that block and the next one
            obe->setChecksStack(false);
            continue;
        }
        if (check) {
            // an on_success block does not run when a later registration fails
            if (adjacent || check->getType() == OBE_Success) {
                check->setChecksStack(false);
            }
        }
        check = obe;
        adjacent = true;
    }
}

thread_local constinit ParseBodyOptionsHelper* ParseBodyOptionsHelper::current = nullptr;

void ParseBodyOptionsHelper::check(const AbstractStatement& stmt) {
    if (current && current->ref && !current->vary
            && !(stmt.pwo.parse_options == current->ref->pwo.parse_options)) {
        current->vary = true;
    }
}

int StatementBlock::parseInitIntern(QoreParseContext& parse_context, statement_list_t::iterator start) {
    QORE_TRACE("StatementBlock::parseInitIntern");
    // a handler's body starts with no target of a break or a continue (OnBlockExitStatement), as the top block of a
    // function does
    request_targets = parse_context.pflag & (PF_BREAK_OK | PF_CONTINUE_OK);

    AbstractStatement* ret = nullptr;

    if (start != statement_list.end()) {
        ++start;
    } else {
        start = statement_list.begin();
    }

    int err = 0;

    if (!on_block_exit_list.empty()) {
        chooseExitBlockStackChecks(start, parse_context.pflag & PF_EXIT_BLOCK_BODY);
    }
    for (statement_list_t::iterator i = start, l = statement_list.last(), e = statement_list.end(); i != e; ++i) {
        i.node->data = ReturnStatement::bindDeclarationPolicy(*i);
        if ((*i)->parseInit(parse_context) && !err) {
            err = -1;
        }
        if (!ret && i != l && (*i)->endsBlock()) {
            // unreachable code found
            qore_program_private::makeParseWarning(parse_context.pgm, *(*i)->loc, QP_WARN_UNREACHABLE_CODE,
                "UNREACHABLE-CODE", "code after this statement can never be reached");
            ret = *i;
        }
    }

    return err;
}

void StatementBlock::parseCommit(QoreProgram* pgm) {
    if (!code_pgm && pgm) {
        code_pgm = pgm;
    }
    // add block to the list only when no statements inside
    qore_program_private::registerStatement(pgm, this, statement_list.empty());
    for (statement_list_t::iterator i = statement_list.begin(), e = statement_list.end(); i != e; ++i) {
        // register and add statements
        (*i)->parseCommit(pgm);
    }
}

int StatementBlock::parseInitImpl(QoreParseContext& parse_context) {
    QORE_TRACE("StatementBlock::parseInitImpl");

    printd(4, "StatementBlock::parseInitImpl(b=%p, oflag=%p)\n", this, parse_context.oflag);

    BlockStartHelper bsh(parse_context);
    // the local variables declared in the block are created anew each time it runs (qore#5937)
    ParseStatementBlockScopeHelper block_scope;

    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_TOP_LEVEL);
    int err = parseInitIntern(parse_context, statement_list.end());

    // this call will pop all local vars off the stack
    setupLVList(parse_context);

    // the body of a function, method or closure is not initialized with AbstractStatement::parseInit(): its scope is
    // recorded here, with the parameters, which are still in scope, so that the statement of a breakpoint on the
    // function has the local variables that its condition and log message are checked with
    setParseScope();

    parse_initialized = true;

    //printd(5, "StatementBlock::parseInitImpl(this=%p): done (lvars=%p, %d vars, vstack = %p)\n", this, lvars, lvids,
    //    getVStack());
    return err;
}

int StatementBlock::parseInit(UserVariantBase* uvb, const QoreClass* class_ctx) {
    QORE_TRACE("StatementBlock::parseInit");
    if (uvb && uvb->pgm) {
        code_pgm = uvb->pgm;
    }

    VariableBlockHelper vbh;

    UserParamListLocalVarHelper ph(uvb);

    // initialize code block
    QoreParseContext parse_context(class_ctx);
    ParseBodyOptionsHelper body_options(this, parse_options_vary);
    int err = parseInitImpl(parse_context);
    if (parseCheckReturn(uvb) && !err) {
        err = -1;
    }
    return err;
}

int StatementBlock::parseCheckReturn(const UserVariantBase* uvb) {
    assert(uvb->getStatementBlock() == this);
    // the declared return type of the code parsed (and not that of the code running in the thread, which can be
    // parsing it at run time; issue #5940)
    const QoreTypeInfo* returnTypeInfo = uvb->getUserSignature()->getReturnTypeInfo();
    if (!QoreTypeInfo::hasType(returnTypeInfo) || QoreTypeInfo::parseAccepts(returnTypeInfo, nothingTypeInfo)) {
        return 0;
    }
    QoreProgram* pgm = getProgram();
    // the check of code initialized by a parse waits until the parse has initialized all of its code, as it
    // analyzes the code of the functions and methods called
    if (qore_program_private::get(*pgm)->deferMissingReturnCheck(uvb)) {
        return 0;
    }
    return qore_parse_check_missing_return(pgm, uvb);
}

int StatementBlock::parseInitMethod(const QoreTypeInfo* typeInfo, UserVariantBase* uvb) {
    QORE_TRACE("StatementBlock::parseInitMethod");
    if (uvb && uvb->pgm) {
        code_pgm = uvb->pgm;
    }

    VariableBlockHelper vbh;

    UserParamListLocalVarHelper ph(uvb, typeInfo);

    // initialize code block
    QoreParseContext parse_context(uvb->getUserSignature()->selfid);
    const MethodVariantBase* mvb = dynamic_cast<const MethodVariantBase*>(uvb);
    if (mvb && mvb->isConstMethod()) {
        parse_context.setFlags(PF_CONST_METHOD);
    }
    ParseBodyOptionsHelper body_options(this, parse_options_vary);
    int err = parseInitImpl(parse_context);
    if (parseCheckReturn(uvb) && !err) {
        err = -1;
    }
    return err;
}

int StatementBlock::parseInitConstructor(const QoreTypeInfo* typeInfo, UserVariantBase* uvb, BCAList* bcal,
        const QoreClass& cls) {
    QORE_TRACE("StatementBlock::parseInitConstructor");
    if (uvb && uvb->pgm) {
        code_pgm = uvb->pgm;
    }

    BCList* bcl = qore_class_private::getBaseClassList(cls);

    VariableBlockHelper vbh;

    UserParamListLocalVarHelper ph(uvb, typeInfo);

    int err = 0;

    // if there is a base constructor list, resolve all classes and
    // ensure that all classes referenced are base classes of this class
    if (bcal) {
        // ensure that parse flags are set before initializing
        ParseWarnHelper pwh(pwo);

        // reject duplicate entries for the same base class in one constructor's argument list (qore#9076)
        assert(QoreTypeInfo::getUniqueReturnClass(typeInfo));
        std::vector<qore_classid_t> seen_classes;
        const char* cname = QoreTypeInfo::getUniqueReturnClass(typeInfo)->getName();
        for (auto& i : *bcal) {
            if (i->parseInit(cls) && !err) {
                err = -1;
            }
            if (i->classid) {
                bool dup = false;
                for (qore_classid_t seen : seen_classes) {
                    if (seen == i->classid) {
                        dup = true;
                        break;
                    }
                }
                if (dup) {
                    const QoreClass* dup_cls = nullptr;
                    for (const auto& bc : *bcl) {
                        if (bc->sclass && bc->sclass->getID() == i->classid) {
                            dup_cls = bc->sclass;
                            break;
                        }
                    }
                    parse_error(*i->loc, "duplicate base class %s in constructor base-class argument list of %s",
                        dup_cls ? dup_cls->getName() : "<unknown>", cname);
                    err = -1;
                } else {
                    seen_classes.push_back(i->classid);
                }
            }
        }
    }

    // initialize code block
    QoreParseContext parse_context(qore_class_private::getSelfId(cls));
    ParseBodyOptionsHelper body_options(this, parse_options_vary);
    if (parseInitImpl(parse_context) && !err) {
        err = -1;
    }
    return err;
}

int StatementBlock::parseInitClosure(UserVariantBase* uvb, UserClosureFunction* cf) {
    QORE_TRACE("StatementBlock::parseInitClosure");
    if (uvb && uvb->pgm) {
        code_pgm = uvb->pgm;
    }

    ClosureParseEnvironment cenv(cf->getVList(), cf);
    UserParamListLocalVarHelper ph(uvb, cf->getClassType());

    // initialize code block
    QoreParseContext parse_context(uvb->getUserSignature()->selfid);
    if (cf->isConstMethodContext()) {
        parse_context.setFlags(PF_CONST_METHOD);
    }
    ParseBodyOptionsHelper body_options(this, parse_options_vary);
    int err = parseInitImpl(parse_context);
    if (parseCheckReturn(uvb) && !err) {
        err = -1;
    }
    return err;
}

int TopLevelStatementBlock::parseInit() {
    QORE_TRACE("TopLevelStatementBlock::parseInit");

    //printd(5, "TopLevelStatementBlock::parseInit(rns=%p) first=%d\n", &rns, first);

    // resolve global variables before initializing the top-level statements
    bool resolved = qore_root_ns_private::parseResolveGlobalVarsAndClassHierarchies();

    // then the typedefs and the types of the global variables, which code reads when it is parse-initialized; also
    // after a failure, as the parse commit initializes the code of the namespaces then too
    int decl_err = qore_root_ns_private::get(*getRootNS())->parseInitDeclarationTypes();
    if (!resolved) {
        return -1;
    }

    if (!first && lvars) {
        // push the already-registered local variables of this program on the stack; the inherited ones are not visible
        // to its code
        for (unsigned i = inherited_lvars; i < lvars->size(); ++i)
            push_top_level_local_var(lvars->lv[i], loc);
    }

    QoreParseContext parse_context;
    parse_context.setFlags(PF_TOP_LEVEL);
    int err;
    {
        // the code runs with the options of its first statement (toplevelCodeParseOptions())
        ParseBodyOptionsHelper body_options(statement_list.empty() ? nullptr : *statement_list.begin(),
            parse_options_vary);
        err = parseInitIntern(parse_context, hwm);
    }
    if (decl_err && !err) {
        err = -1;
    }

    //printd(5, "TopLevelStatementBlock::parseInit(rns=%p) first=%d, lvids=%d\n", &rns, first, parse_context.lvids);

    // now initialize root namespace and functions before local variables are popped off the stack
    if (qore_root_ns_private::get(*getRootNS())->parseInit() && !err) {
        err = -1;
    }

    if (first) {
        // if parsing a module, then initialize the init function
        QoreModuleDefContext* qmd = get_module_def_context();
        if (qmd && qmd->parseInit() && !err) {
            err = -1;
        }

        // this call will pop all local vars off the stack
        setupLVList(parse_context);
        first = false;
    } else {
        // Save count of existing local vars that were pushed before adding new ones
        unsigned existing_lvars = lvars ? lvars->size() - inherited_lvars : 0;

        // a later parse is one of a Program with PO_ALLOW_REPARSE (see qore_program_private::checkParseIntern()): its
        // new top-level local variables are added to lvars, so that they are instantiated with the others
        if (parse_context.lvids) {
            // setupLVList pops new vars from vstack and adds them to lvars
            setupLVList(parse_context);
        }

        // pop existing local vars off the stack
        for (unsigned i = 0; i < existing_lvars; ++i) {
            pop_local_var();
        }
    }

    //assert(!getVStack());

    //printd(5, "TopLevelStatementBlock::parseInitTopLevel(this=%p): done (lvars=%p, %d vars, vstack = %p)\n", this,
    //  lvars, lvids, getVStack());
    return err;
}

void TopLevelStatementBlock::parseCommit(QoreProgram* pgm) {
    //printd(5, "TopLevelStatementBlock::parseCommit(this=%p)\n", this);
    statement_list_t::iterator start = hwm;
    if (start != statement_list.end()) {
        ++start;
    } else {
        start = statement_list.begin();
    }

    while (start != statement_list.end()) {
        //printd(5, "TopLevelStatementBlock::parseCommit (this=%p): (hwm=%p)\n", this, *start);
        // register and add statements
        (*start)->parseCommit(pgm);
        start++;
    }
    hwm = statement_list.last();
    committed_native_parse_info = native_parse_info;
    markCommitted();
}

void TopLevelStatementBlock::setLocalVarsCommitted() {
    if (!lvars) {
        return;
    }
    assert(lvars->size() >= committed_lvars);
    for (size_t i = inherited_lvars; i < committed_lvars; ++i) {
        lvars->lv[i]->setTopLevelCommitted();
    }
}

TopLevelStatementBlock::~TopLevelStatementBlock() {
    delete cached_toplevel_aot_debug_ir;
    QoreAOTContext::release(cached_toplevel_aot_ctx);
    delete cached_toplevel_ir;
}

void TopLevelStatementBlock::registerPrecompiledAOTTopLevel(AotFunctionPtr fn, QoreAOTContext* ctx) {
    if (ctx) {
        // the Program owns the code, and its deletion waits for the threads that the code starts
        ctx->setOwner(nullptr);
    }
    cached_toplevel_aot_fn = fn;
    cached_toplevel_aot_ctx = ctx;
}

QoreIRFunction* TopLevelStatementBlock::getAOTDebugIR(ExceptionSink* xsink) const {
    std::lock_guard<QoreForkSafeMutex> lock(toplevel_aot_debug_ir_mutex);
    if (!cached_toplevel_aot_debug_ir) {
        std::string error;
        std::unique_ptr<QoreIRFunction> ir = cached_toplevel_aot_ctx->materializeDebugIR("_toplevel", error);
        if (!ir) {
            xsink->raiseException("AOT-DEBUG-IR-ERROR",
                "could not materialize the source-stripped AOT debug IR of the top-level code: %s",
                error.empty() ? "unknown error" : error.c_str());
            return nullptr;
        }
        qore_ir_set_helper_variant(*ir, nullptr);
        cached_toplevel_aot_debug_ir = ir.release();
    }
    return cached_toplevel_aot_debug_ir;
}

void TopLevelStatementBlock::delCompiledCode() {
    // the entry points into the code freed here are cleared as well
    cached_toplevel_jit_fn = nullptr;
    cached_toplevel_aot_fn = nullptr;
    // the debug IR materialized from the AOT context (qore#5851) goes first, as in the destructor
    delete cached_toplevel_aot_debug_ir;
    cached_toplevel_aot_debug_ir = nullptr;
    QoreAOTContext::release(cached_toplevel_aot_ctx);
    cached_toplevel_aot_ctx = nullptr;
    delete cached_toplevel_ir;
    cached_toplevel_ir = nullptr;
}

void TopLevelStatementBlock::setLVarsFromAOTContext(QoreAOTContext* ctx) {
    // Copy LocalVar* pointers from the AOT context to the statement block's LVList
    // This ensures pointer consistency between AOT-compiled code and runtime
    if (!ctx || !ctx->locals || ctx->num_locals == 0) {
        return;
    }
    const LVList* lv_list = getLVList();
    if (!lv_list) {
        // v2 path: no parse() was called, so lvars was never created.
        // Create an LVList from the AOT context locals so doTopLevelInstantiation() works.
        // Only the locals of the top-level block itself are the Program's: the locals of the blocks in it (the body
        // locals of the context) are instantiated by the code of their blocks, as in the code that was parsed, and a
        // closure-bound one that the Program instantiated was found by the instantiation of its block, which then
        // pushed no variable of its own, so that the closures of all iterations of a loop shared it (#5869)
        const auto& declared = ctx->getDeclaredBodyLocals();
        std::unordered_set<const LocalVar*> body_locals(declared.begin(), declared.end());
        std::vector<LocalVar*> top_locals;
        for (int i = 0; i < ctx->num_locals; ++i) {
            if (ctx->locals[i] && !body_locals.count(ctx->locals[i])) {
                ctx->locals[i]->setTopLevel();
                top_locals.push_back(ctx->locals[i]);
            }
        }
        lvars = new LVList(top_locals.data(), static_cast<int>(top_locals.size()));
        markCommitted();
        return;
    }
    // Update the LVList entries from the AOT context
    size_t count = std::min(static_cast<size_t>(lv_list->size()),
                            static_cast<size_t>(ctx->num_locals));
    for (size_t i = 0; i < count; ++i) {
        // Note: this modifies const data, but it's needed for pointer consistency
        if (ctx->locals[i]) {
            ctx->locals[i]->setTopLevel();
        }
        const_cast<LVList*>(lv_list)->lv[i] = ctx->locals[i];
    }
}

namespace {
//! Sets the parse options of the thread and of its RuntimeConfig for top-level code, and restores them at the end
/** Both the thread's options and those of the thread-local RuntimeConfig, which code shared with the AST interpreter
    reads, are set; lowered code whose statements have different options changes them while it runs
    (QoreIROpcode::SetCodeParseOptions), which this restores (qore#6293)
*/
class ToplevelCodeParseOptionsHelper {
public:
    ToplevelCodeParseOptionsHelper(const QoreParseOptions& po) {
        swap_toplevel_code_parse_options(po, old_stmt, old_loc, old_po);
        rc = &rc_get_tls_ref();
        old_rc_po = rc->getParseOptions();
        rc->setParseOptions(po);
    }

    ~ToplevelCodeParseOptionsHelper() {
        rc->setParseOptions(old_rc_po);
        restore_toplevel_code_parse_options(old_stmt, old_loc, old_po);
    }

private:
    const AbstractStatement* old_stmt = nullptr;
    const QoreProgramLocation* old_loc = nullptr;
    QoreParseOptions old_po;
    RuntimeConfig* rc = nullptr;
    QoreParseOptions old_rc_po;
};

//! The nested local variables of top-level code that its compiled code runs with (qore#8324)
/** They are uninstantiated in reverse order when they are released.  An instantiation that fails (std::bad_alloc)
    leaves none of the variables instantiated before it on the thread's stack: until all of them are instantiated
    (instantiated()), they are uninstantiated when the instantiation is left with an exception; afterwards only
    release() uninstantiates them, as the compiled code that runs with them leaves the stack as it found it only when
    it returns
*/
class ToplevelNestedLocals {
public:
    ToplevelNestedLocals(ExceptionSink* xsink) : xsink(xsink) {
    }

    ~ToplevelNestedLocals() {
        if (!complete) {
            release();
        }
    }

    //! instantiates the variable, which is uninstantiated with the others
    /** @throw std::bad_alloc if the variable cannot be instantiated
    */
    void instantiate(LocalVar* lv, const QoreParseOptions& po) {
        // recorded first, so that a vector that cannot grow leaves the variable uninstantiated
        locals.push_back(lv);
        try {
            lv->instantiate(po);
        } catch (...) {
            locals.pop_back();
            throw;
        }
    }

    //! called when all of the variables are instantiated
    void instantiated() {
        complete = true;
    }

    //! uninstantiates the variables in reverse order
    void release() {
        for (size_t i = locals.size(); i; --i) {
            locals[i - 1]->uninstantiate(xsink);
        }
        locals.clear();
    }

private:
    std::vector<LocalVar*> locals;
    ExceptionSink* xsink;
    bool complete = false;
};
}

int TopLevelStatementBlock::execImpl(QoreValue& return_value, ExceptionSink* xsink) {
    RuntimeConfig& rc = rc_get_current_ref();
    return execImpl(rc, return_value, xsink);
}

int TopLevelStatementBlock::execImpl(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink) {
    // do not instantiate local vars here; they are instantiated by the QoreProgram object for each thread

    // Get the parse options from the current program at runtime.
    // Use getProgram() (the thread-local current program set by ProgramThreadCountContextHelper,
    // which also updates rc); rc.getProgram() is only the fallback when the thread has no program.
    // NOTE: We can't use pwo.parse_options because the TopLevelStatementBlock is constructed
    // before the program's pwo is initialized (due to C++ member initialization order).
    QoreProgram* pgm = getProgram();
    if (!pgm) {
        pgm = rc.getProgram();
    }
    const QoreParseOptions& runtime_parse_options = qore_program_private::getParseWarnOptions(pgm).parse_options;
    const bool reparse_mode = (runtime_parse_options & QoreParseOptions(PO_ALLOW_REPARSE))
        == QoreParseOptions(PO_ALLOW_REPARSE);

    // with a debugger attached, the top-level code runs on the AST tier, as a function does (see
    // UserVariantBase::evalTiered()): the debugger's callbacks, such as the exception callback of each statement that
    // an exception leaves, are those of the AST interpreter, which is the reference; native code has no such
    // callbacks.  Code without statements, as the top-level code of an AOT image, runs as it is
    const bool debug_ast = !statement_list.empty() && qore_program_private::get(*pgm)->hasDebuggerAttached();

    // with a debugger attached, top-level code compiled ahead of time runs its debug IR in the IR interpreter, as an AOT
    // function does (UserVariantBase::materializeAOTDebugIR()): native code reads no value that the debugger sets
    // and does not stop for an exception that a try statement catches (qore#5851)
    // in REPARSE mode, it runs once, as below (issue #6474)
    if (statement_list.empty() && cached_toplevel_aot_ctx && cached_toplevel_aot_ctx->hasLazyDebugIR()
            && qore_program_private::get(*pgm)->hasDebuggerAttached()
            && (!reparse_mode || claimAOTToplevelRun())) {
        QoreIRFunction* debug_ir = getAOTDebugIR(xsink);
        if (!debug_ir) {
            return -1;
        }
        return execIR(debug_ir, false, runtime_parse_options, pgm, return_value, xsink);
    }

    // AOT pre-compiled top-level function — execute directly if registered; in REPARSE mode, it runs once, and later
    // runs execute the statements that later parses add (issue #6474)
    if (!debug_ast && (!reparse_mode
            || ((cached_toplevel_aot_fn || cached_toplevel_jit_fn) && claimAOTToplevelRun()))) {
        // a run outside of REPARSE mode executes all of the statements (see markExecuted(), issue #6475); the
        // statements of an image with its source are those of the precompiled code, which a later run in REPARSE mode
        // does not execute again (claimAOTToplevelRun() records them); the paths below (IR/JIT, AST) are taken from
        // here when there is no precompiled code, and a run with a debugger outside of REPARSE mode records them on
        // the AST path
        if (!reparse_mode) {
            markExecuted();
        }
        if (cached_toplevel_aot_fn && cached_toplevel_aot_ctx) {
            // Instantiate nested non-closure body locals before AOT execution.
            // Top-level locals are pre-instantiated by QoreProgram.  Closure-use
            // nested locals are managed by explicit InstantiateLocal /
            // UninstantiateLocal IR so loop/block closures get fresh CVVs.
            const LVList* toplevel_lvars = getLVList();
            std::unordered_set<const LocalVar*> toplevel_set;
            if (toplevel_lvars) {
                for (unsigned i = 0; i < toplevel_lvars->size(); ++i) {
                    toplevel_set.insert(toplevel_lvars->lv[i]);
                }
            }
            ToplevelNestedLocals nested_locals(xsink);
            for (LocalVar* lv : cached_toplevel_aot_ctx->runtime_body_locals) {
                if (toplevel_set.count(lv) == 0 && !lv->closureUse()) {
                    nested_locals.instantiate(lv, runtime_parse_options);
                }
            }
            nested_locals.instantiated();

            uint64_t result_bits = 0;
            {
                // the code starts with the Program's options and sets those of its statements where they differ
                // (QoreIROpcode::SetCodeParseOptions); they are restored when it ends (qore#6293)
                ToplevelCodeParseOptionsHelper code_po(runtime_parse_options);
                try {
                    result_bits = qore_aot_call_body(cached_toplevel_aot_fn, cached_toplevel_aot_ctx, xsink);
                } catch (const QoreJITException&) {
                    // The raise site has already populated xsink. Keep the normal
                    // top-level cleanup and Qore exception propagation path intact.
                } catch (const std::bad_alloc&) {
                    // native frames were left without their cleanup: the process ends (qore#7466)
                    qore_native_allocation_failure();
                }
            }

            // Uninstantiate nested locals after AOT execution (reverse order)
            nested_locals.release();

            QoreValue result;
            std::memcpy(&result, &result_bits, sizeof(result));
            if (!*xsink) {
                return_value = result;
            }
            return 0;
        }
        if (cached_toplevel_jit_fn) {
            uint64_t result_bits;
            {
                // see above
                ToplevelCodeParseOptionsHelper code_po(runtime_parse_options);
                try {
                    result_bits = cached_toplevel_jit_fn(xsink);
                } catch (const std::bad_alloc&) {
                    // native frames were left without their cleanup: the process ends (qore#7466)
                    qore_native_allocation_failure();
                }
            }

            QoreValue result;
            std::memcpy(&result, &result_bits, sizeof(result));
            if (!*xsink) {
                return_value = result;
            }
            return 0;
        }
    }

    // IR/JIT/Tiered execution dispatch — only for non-REPARSE mode
    if (!debug_ast && !(runtime_parse_options & PO_ALLOW_REPARSE)) {
        qore_exec_mode_t exec_mode = qore_program_private::get(*pgm)->exec_mode;
        // QEM_TIERED uses IR immediately for top-level code and leaves native
        // promotion to functions. Top-level code is commonly one-shot, so
        // synchronous native JIT compile cost usually cannot be amortized.
        // Only %modern programs are supported by IR.
        if (exec_mode == QEM_IR || exec_mode == QEM_JIT
            || (exec_mode == QEM_TIERED
                && qore_parse_options_support_ir(runtime_parse_options))) {
            // the IR is lowered once; every run goes through the once flag, which makes what the lowering stored (the
            // IR, its options, the failure) visible to the threads that run the code later.  A lowering that a request
            // pending for the thread stopped (a Program interrupt, a sandbox limit, a thread cancellation) is not a
            // failure: the flag stays unset, and the next run lowers the code again (qore#8321)
            QoreIRFunction* ir_func = nullptr;
            // true if this run's lowering was stopped by a request pending for the thread
            bool stopped = false;
            // true if the lowering completed but one of its passes ended early: the run runs in the AST interpreter,
            // as a function whose IR is not published does (qore#9787)
            bool passes_ended = false;
            {
                toplevel_ir_once.call([this, pgm, &stopped, &passes_ended]() {
                    // a failure after one of the lowering's cancellation checks found a request is not a failure of
                    // the lowering
                    const unsigned found_count = qore_get_cancel_found_count();
                    // Make the top-level function name unique per TopLevelStatementBlock
                    // to avoid name collisions in the JIT's compiled_functions map.
                    // Different child Programs each have their own TopLevelStatementBlock
                    // with different LocalVar* pointers baked into JIT code.
                    // A monotonic counter is needed in addition to the address because
                    // when a Program is destroyed and a new one allocated at the same
                    // address, the old JIT cache entry would be returned with stale
                    // LocalVar pointers.
                    static std::atomic<uint64_t> toplevel_counter{0};
                    std::string unique_name = std::string("_toplevel@")
                        + std::to_string((uintptr_t)this) + "_"
                        + std::to_string(toplevel_counter.fetch_add(1));
                    auto lower = [&](bool native) -> QoreIRFunction* {
                        QoreIRFunction* func = new QoreIRFunction(unique_name.c_str());
                        func->native_throw_terminates = native;
                        // Owning program for the per-Program background-compile drain (always).
                        func->pgm = pgm;
                        func->pgm_id = pgm->getProgramId();
                        // top-level code runs without a class context in its Program (issue #5824)
                        func->static_call_context = true;
                        // Debug-step hook context (issue #5352): the top-level block can run as
                        // JIT-compiled native code (executeWithFallback), so record its own
                        // StatementBlock and the program's attached-debugger slot to enable the
                        // per-statement dbgStep hook for top-level code too.  Skip entirely when
                        // the program forbids debugging (PO_NO_DEBUGGING) so non-debuggable code
                        // pays zero per-statement overhead (leaving these null no-ops the hook).
                        if (qore_program_private::get(*pgm)->checkAllowDebugging(nullptr)) {
                            func->source_statement_block = this;
                            func->source_dpgm_addr = const_cast<void*>(static_cast<const void*>(
                                    qore_program_private::get(*pgm)->getAttachedDebugProgramAddr()));
                        }

                        // Collect nested body locals from the statement tree.  Root
                        // top-level locals remain owned by QoreProgram and must not
                        // be managed as lexical block locals by the compiled body.
                        collectAllStatementLocals(this, func->all_body_locals);
                        removeBlockLocalsFromBodyLocals(this, func->all_body_locals);
                        for (LocalVar* lv : func->all_body_locals) {
                            // Match the runtime wrapper below: nested captured locals are
                            // instantiated at their lexical scope, not at native entry.
                            // An entry load can create an inner CVV below its loop counter
                            // and make the body's cleanup pop the counter on every iteration.
                            if (!lv->closureUse()) {
                                func->pre_instantiated_locals.insert(reinterpret_cast<const void*>(lv));
                            }
                            func->reserveLocalSlot(lv);
                        }
                        if (const LVList* top_lvars = getLVList()) {
                            for (unsigned i = 0; i < top_lvars->size(); ++i) {
                                func->pre_instantiated_locals.insert(reinterpret_cast<const void*>(top_lvars->lv[i]));
                                func->reserveLocalSlot(top_lvars->lv[i]);
                            }
                        }

                        QoreIRBuilder builder(func);
                        auto* entry = func->createBlock("entry");
                        builder.setBlock(entry);

                        QoreParseContext parse_context(pgm);
                        QoreIRLowering lowering(builder, &parse_context);
                        std::string error;
                        if (!lowering.lowerStatementBlock(this, error)) {
                            delete func;
                            if (qore_cancel_stopped(found_count, nullptr, "top-level code IR lowering")) {
                                stopped = true;
                                return nullptr;
                            }
                            toplevel_ir_failed = true;
                            toplevel_ir_fail_reason = std::string("lowering: ") + error;
                            printd(1, "IR lowering failed: %s\n", error.c_str());
                            qore_program_private::get(*pgm)->recordIRFallback(toplevel_ir_fail_reason);
                            return nullptr;
                        }
                        if (!irBlockHasTerminator(builder.getBlock())) {
                            builder.createReturnNothing();
                        }
                        if (!QoreIRVerifier::verify(*func, error)) {
                            delete func;
                            if (qore_cancel_stopped(found_count, nullptr, "top-level code IR lowering")) {
                                stopped = true;
                                return nullptr;
                            }
                            toplevel_ir_failed = true;
                            toplevel_ir_fail_reason = std::string("verification: ") + error;
                            printd(1, "IR verification failed: %s\n", error.c_str());
                            qore_program_private::get(*pgm)->recordIRFallback(toplevel_ir_fail_reason);
                            return nullptr;
                        }

                        // Compute slot IDs and embed them into instructions for fast array access
                        // This must happen BEFORE compileAllHandlerIRs() to ensure parent slots are populated
                        func->computeSlotIdsAndEmbed();

                        // Phase A4: Compile all handler bodies to separate IR functions and attach to OnBlockExit instructions
                        // This must happen AFTER computeSlotIdsAndEmbed() so handlers can be compiled with correct parent context.
                        std::string handler_compile_error;
                        int handlers_compiled = lowering.compileAllHandlerIRs(handler_compile_error);
                        if (handlers_compiled < 0) {
                            delete func;
                            if (qore_cancel_stopped(found_count, nullptr, "top-level code IR lowering")) {
                                stopped = true;
                                return nullptr;
                            }
                            toplevel_ir_failed = true;
                            toplevel_ir_fail_reason = std::string("handler lowering: ") + handler_compile_error;
                            printd(1, "Top-level handler compilation failed: %s\n", handler_compile_error.c_str());
                            qore_program_private::get(*pgm)->recordIRFallback(toplevel_ir_fail_reason);
                            return nullptr;
                        }
                        // NOTE: do NOT call func->computeIROnlyLocals() for top-level code.
                        // Top-level locals are accessible by any called function/sub through the
                        // thread-local variable stack, but the IR-only analysis doesn't track
                        // cross-function access.  Marking a top-level local as IR-only would cause
                        // StoreLocal to only update the IR cache without syncing to the thread-local
                        // stack, making the variable invisible to called functions.
                        // A read of a string or a binary that the statement then changes in place (splice s,
                        // s.size() - 2) is released after its last use, so that the change does not copy it, as in
                        // the code of a function (qore#8695)
                        func->releasePlainLocalReadsBeforeWrites(true);
                        // the interpreter makes the check of a call's target in the load of the target, as for the code
                        // of a function (UserVariantBase::lowerIRFunction(); issues #5784, #5824)
                        qore_ir_fuse_call_target_checks(*func);
                        qore_ir_compact_source_statement_ends(*func);
                        // the Program owns the code, and its deletion waits for the threads that the code starts
                        qore_ir_set_helper_variant(*func, nullptr);
                        // IR whose passes did not run to their end is not the code's final IR: it is not kept, and the
                        // next run lowers the code again (qore#9787)
                        if (qore_get_cancel_found_count() != found_count) {
                            delete func;
                            stopped = passes_ended = true;
                            return nullptr;
                        }
                        // the options of the code, which the lowered code runs with, as the code of a function runs with
                        // those of its declaration (see execIR())
                        if (!statement_list.empty()) {
                            cached_toplevel_ir_po = toplevelCodeParseOptions();
                            cached_toplevel_ir_po_set = true;
                        }
                        return func;
                    };
                    // the code is stored only when its lowering is complete: a lowering that is stopped or that
                    // throws stores nothing, and the next run lowers the code again
                    std::unique_ptr<QoreIRFunction> toplevel(lower(false));
                    if (toplevel && toplevel->has_throw_dismissal) {
                        toplevel->native_throw_body.reset(lower(true));
                    }
                    if (stopped) {
                        cached_toplevel_ir_po_set = false;
                        return false;
                    }
                    cached_toplevel_ir = toplevel.release();
                    return true;
                });
                // a run whose lowering was stopped reads nothing that the lowering stores: another thread can be
                // lowering the code now
                if (stopped) {
                    // the request is raised if it is still pending; otherwise this run runs the code in the AST
                    // interpreter, as the request no longer applies.  Code whose lowering completed, but not all of
                    // its passes, always runs in the AST interpreter (qore#9787)
                    if (!passes_ended && qore_check_cancel(xsink, "top-level code IR lowering")) {
                        return -1;
                    }
                } else {
                    ir_func = cached_toplevel_ir;
                }
            }

            // If IR lowering failed, raise a hard error instead of silently
            // falling back to AST.  This path runs only under %modern
            // (ensureIrExecMode guarantees it), so any lowering gap is a
            // bug in the IR implementation that must surface.
            if (!stopped && toplevel_ir_failed
                    && !(exec_mode == QEM_TIERED && native_parse_info.legacy_location)) {
                xsink->raiseException("IR-COMPILATION-ERROR",
                    "IR lowering of top-level code failed: %s (silent AST fallback "
                    "disabled)", toplevel_ir_fail_reason.c_str());
                return -1;
            }

            if (ir_func) {
                // native code does not read the local variables again after a stop, where the debugger can set
                // them, and does not stop at an exception that a try statement of the code catches: with a debugger
                // attached, the top-level code runs in the IR interpreter, as a function runs in the AST
                // interpreter (UserVariantBase::evalTiered()) (qore#5796)
                return execIR(ir_func, exec_mode == QEM_JIT && !qore_program_private::get(*pgm)->hasDebuggerAttached(),
                    runtime_parse_options, pgm, return_value, xsink);
            }
        }
    }

    // In REPARSE mode (PO_ALLOW_REPARSE), only the statements that no run has executed yet are executed: a run claims
    // each statement before it executes it by moving the execution high water mark (ehwm) to it, so that each
    // statement is executed once, also by runs in several threads at the same time (issue #6511).  A statement that
    // raises an exception has been claimed and is not executed again; the statements after it are executed by the
    // next run.
    if (runtime_parse_options & PO_ALLOW_REPARSE) {
        int stmt_rc = 0;

        // Authoritative current thread-program data for debug hooks (see note in exec()).
        ThreadLocalProgramData* tlpd = nullptr;
        while (true) {
            statement_list_t::iterator i, prev;
            {
                std::lock_guard<std::mutex> lg(qore_cache_stripe_lock(this));
                prev = ehwm;
                if (prev != statement_list.end()) {
                    i = prev;
                    ++i;
                } else {
                    i = statement_list.begin();
                }
                if (i == statement_list.end()) {
                    break;
                }
                ehwm = i;
            }
            if (!tlpd) {
                tlpd = get_thread_local_program_data();
                if (!tlpd) {
                    tlpd = rc.getThreadLocalProgramData();
                }
            }
            if (tlpd->runtimeCheck()) {
                stmt_rc = tlpd->dbgStep(this, *i, xsink);
                if (stmt_rc || *xsink) {
                    // the statement is not executed: it is given back, unless another run has claimed a statement
                    // after it in the meantime
                    std::lock_guard<std::mutex> lg(qore_cache_stripe_lock(this));
                    if (ehwm == i) {
                        ehwm = prev;
                    }
                    break;
                }
            }
            stmt_rc = (*i)->exec(rc, return_value, xsink);
            if (*xsink && tlpd->runtimeCheck()) {
                tlpd->dbgException(*i, xsink);
            }
            if (stmt_rc || *xsink) {
                break;
            }
        }
        return stmt_rc;
    }

    // Normal mode - execute all statements; they are recorded as executed, so that a run after PO_ALLOW_REPARSE is set
    // does not execute them again (issue #6475)
    markExecuted();
    return execIntern(rc, return_value, xsink);
}

//! returns the parse options of the top-level code, which its lowered code starts with
/** The AST interpreter runs each statement with the options of its declaration, and so does the lowered code: it
    starts with the options of the first statement, and when the statements do not all have the same options (files
    parsed into one Program with different options, or a parse directive between statements), it sets the options of
    each statement where they change (QoreIROpcode::SetCodeParseOptions, qore#6293).  The options of the Program can
    differ: with \c %push-parse-options, the options of the file end with it
*/
QoreParseOptions TopLevelStatementBlock::toplevelCodeParseOptions() const {
    assert(!statement_list.empty());
    return (*statement_list.begin())->pwo.parse_options;
}

//! Runs the IR of the top-level code: compiled by the JIT if \a use_jit, or in the IR interpreter
int TopLevelStatementBlock::execIR(QoreIRFunction* ir_func, bool use_jit, const QoreParseOptions& runtime_parse_options,
        QoreProgram* pgm, QoreValue& return_value, ExceptionSink* xsink) {
    // the lowered code runs with the options of its statements, as the AST interpreter runs each statement and a
    // function runs with the options of its declaration, not with those of the Program, which can differ (with
    // %push-parse-options, the options of a file end with it).  The debug IR of top-level code compiled ahead of
    // time starts with the Program's options, and sets those of its statements where they differ, as its native
    // code does
    ToplevelCodeParseOptionsHelper code_po(cached_toplevel_ir_po_set && ir_func == cached_toplevel_ir
        ? cached_toplevel_ir_po : runtime_parse_options);
    if (qore_program_private::get(*pgm)->ir_dump) {
        QoreIRPrinter::print(*ir_func, std::cout);
    }
    QoreValue ir_return_value;
    bool ok;
    // Build set of pre-instantiated local variables from the IR function's
    // all_body_locals.  This ensures the pointers match those embedded in
    // the JIT-compiled code (captured at IR creation time).
    //
    // Nested closure-use locals must be EXCLUDED: the loop below deliberately does
    // not instantiate them, because the cvstack is LIFO and block-scope cleanup pops
    // from the top, so they are scoped by the IR's InstantiateLocal /
    // UninstantiateLocal operations instead (same rule as the function/method path in
    // UserFunctionVariant::evalTiered(), see cached_pre_instantiated in Function.cpp).
    // Listing them here as pre-instantiated made ensureLocalInstantiated() skip them,
    // so a captured block-scoped local whose declaration has no initializer never got
    // a ClosureVarValue at all and closure creation dereferenced null
    // (thread_get_closure_vars_for_vlist()).  Declarations *with* an initializer
    // happened to work because StoreClosure instantiates on demand.
    std::unordered_set<const LocalVar*> pre_instantiated;
    for (LocalVar* lv : ir_func->all_body_locals) {
        if (!lv->closureUse()) {
            pre_instantiated.insert(lv);
        }
    }
    // The top-level block's own locals are program-scoped: QoreProgram instantiates
    // them for every thread before the top-level block runs (closure-use ones land on
    // the cvstack), so they are genuinely pre-instantiated.
    if (const LVList* top_lvars = getLVList()) {
        for (unsigned i = 0; i < top_lvars->size(); ++i) {
            pre_instantiated.insert(top_lvars->lv[i]);
        }
    }

    // Instantiate nested non-closure body locals before optimized execution.
    // Closure-use nested locals are scoped by explicit IR
    // InstantiateLocal / UninstantiateLocal operations.
    const LVList* toplevel_lvars = getLVList();
    std::unordered_set<const LocalVar*> toplevel_set;
    if (toplevel_lvars) {
        for (unsigned i = 0; i < toplevel_lvars->size(); ++i) {
            toplevel_set.insert(toplevel_lvars->lv[i]);
        }
    }
    ToplevelNestedLocals nested_locals(xsink);
    for (LocalVar* lv : ir_func->all_body_locals) {
        if (toplevel_set.count(lv) == 0 && !lv->closureUse()) {
            nested_locals.instantiate(lv, runtime_parse_options);
        }
    }
    nested_locals.instantiated();

    std::string error;
    if (use_jit) {
        ok = QoreJIT::instance().executeWithFallback(*ir_func, ir_return_value, xsink, error, pgm,
            &pre_instantiated);

        // Clear any pending deopt request from top-level JIT execution.
        // Top-level code handles guard failures internally (e.g., via
        // try-catch) and must not propagate deopt to subsequent calls; the request of a debugger for the exit events of
        // the native frames that were running when it attached is kept for them (issue #6602)
        qore_jit_clear_deopt_request();
    } else {
        ok = QoreIRInterpreter::execute(*ir_func, ir_return_value, xsink, nullptr,
            nullptr, nullptr, &pre_instantiated, nullptr, this, pgm);
    }

    // Uninstantiate nested locals after JIT execution (reverse order)
    nested_locals.release();

    if (ok && !*xsink) {
        return_value = ir_return_value;
        return 0;
    }
    // If IR execution raised an exception, propagate it; a return that an exception raised after it (by the destructor
    // of a local) leaves the value it returns to be released here (#6029)
    if (*xsink) {
        ir_return_value.discard(xsink);
        return 0;
    }
    // IR execution failed without raising an exception.  This path only
    // runs under %modern (ensureIrExecMode guarantees it), so silent AST
    // fallback is disabled to expose IR-interpreter bugs immediately.
    if (q_env_is_set("QORE_IR_TRACE_SILENT_FAIL")) {
        QoreIRInterpreter::dumpLastSilentFail("toplevel");
    }
    qore_program_private::get(*pgm)->recordIRFallback("execution: runtime failure");
    xsink->raiseException("IR-EXECUTION-ERROR",
        "IR interpreter execution of top-level code failed without raising an "
        "exception; this is a bug in the IR interpreter (silent AST fallback disabled)");
    return -1;
}

QoreParseContextLvarHelper::~QoreParseContextLvarHelper() {
    if (parse_context.lvids) {
        lvars = new LVList(parse_context.lvids);
    }
    parse_context.lvids = lvids;
}

// NarrowedTypeHelper implementation

void NarrowedTypeHelper::saveState() {
    saved_types.clear();
    VNode* vnode = getVStack();
    while (vnode) {
        if (vnode->lvar && vnode->lvar->isAutoType()) {
            saved_types.push_back({vnode->lvar, vnode->lvar->parseGetNarrowedType(),
                vnode->lvar->isNarrowedLValueDropped()});
        }
        vnode = vnode->nextSearch();
    }
}

void NarrowedTypeHelper::restoreState() {
    for (const auto& entry : saved_types) {
        // Reset or set the narrowed type, then restore its left-side dropped flag
        if (entry.type_info) {
            entry.lvar->parseSetNarrowedType(entry.type_info);
        } else {
            entry.lvar->parseResetNarrowedType();
        }
        entry.lvar->parseSetNarrowedLValueDropped(entry.lvalue_dropped);
    }
}

void NarrowedTypeHelper::recordBranchAndRestore() {
    // Record current narrowed types and left-side dropped flags for this branch
    type_map_t branch;
    VNode* vnode = getVStack();
    while (vnode) {
        if (vnode->lvar && vnode->lvar->isAutoType()) {
            const QoreTypeInfo* narrowed = vnode->lvar->parseGetNarrowedType();
            QORE_DEBUG_NARROW_RECORD_BRANCH(vnode->lvar->getName(), narrowed);
            branch.push_back({vnode->lvar, narrowed, vnode->lvar->isNarrowedLValueDropped()});
        }
        vnode = vnode->nextSearch();
    }
    branch_types.push_back(std::move(branch));

    // Restore to pre-branch state
    restoreState();
}

void NarrowedTypeHelper::recordSavedAsImplicitBranch() {
    // Record the saved types as an implicit branch
    // This represents the code path where the if condition was false
    branch_types.push_back(saved_types);
}

void NarrowedTypeHelper::mergeAndApply() {
    if (branch_types.empty()) {
        return;
    }

    QORE_DEBUG_NARROW_MERGE_START(saved_types.size(), branch_types.size());

    // For each saved variable, find the common type across all branches
    for (const auto& saved_entry : saved_types) {
        LocalVar* lvar = saved_entry.lvar;
        const QoreTypeInfo* common_type = nullptr;
        bool found_in_all = true;
        bool first = true;
        bool any_dropped = false;

        QORE_DEBUG_NARROW_MERGE_VAR(lvar->getName(), saved_entry.type_info);
        printd(5, "NarrowedTypeHelper::mergeAndApply() processing var '%s', %lu branches\n",
            lvar->getName(), branch_types.size());

        for (const auto& branch : branch_types) {
            bool found = false;
            for (const auto& branch_entry : branch) {
                if (branch_entry.lvar == lvar) {
                    found = true;
                    if (branch_entry.lvalue_dropped) {
                        any_dropped = true;
                    }
                    QORE_DEBUG_NARROW_MERGE_BRANCH(branch_entry.type_info);
                    printd(5, "  branch has var with type: %s\n",
                        branch_entry.type_info ? QoreTypeInfo::getName(branch_entry.type_info) : "nullptr");
                    if (first) {
                        common_type = branch_entry.type_info;
                        first = false;
                    } else if (branch_entry.type_info != common_type) {
                        // Merge types using matchCommonType
                        if (common_type && branch_entry.type_info) {
                            const QoreTypeInfo* merged = common_type;
                            if (!QoreTypeInfo::matchCommonType(merged, branch_entry.type_info)) {
                                // Types incompatible, reset to original (un-narrowed)
                                printd(5, "  incompatible types, resetting\n");
                                common_type = nullptr;
                            } else {
                                common_type = merged;
                            }
                        } else {
                            // One branch has null (reset), use null
                            printd(5, "  one branch has null, resetting\n");
                            common_type = nullptr;
                        }
                    }
                    break;
                }
            }
            if (!found) {
                found_in_all = false;
                if (saved_entry.lvalue_dropped) {
                    any_dropped = true;
                }
                printd(5, "  var not found in this branch\n");
                break;
            }
        }

        // Apply the merged type
        QORE_DEBUG_NARROW_MERGE_DECISION(lvar->getName(), found_in_all, common_type);
        printd(5, "  applying: found_in_all=%d, common_type=%s, pre_branch=%s\n",
            found_in_all, common_type ? QoreTypeInfo::getName(common_type) : "nullptr",
            saved_entry.type_info ? QoreTypeInfo::getName(saved_entry.type_info) : "nullptr");
        if (found_in_all && common_type) {
            // If the variable was un-narrowed (auto) before the branches, don't apply
            // a merged narrowing unless all branches had the same concrete type.
            // Merging different branch types (e.g., Mutex + nothing → *Mutex) would
            // incorrectly restrict an auto variable's type.
            if (!saved_entry.type_info && common_type != saved_entry.type_info) {
                // Check if all branches agreed on the same type (no merge happened)
                bool all_same = true;
                const QoreTypeInfo* first_type = nullptr;
                for (const auto& branch : branch_types) {
                    for (const auto& branch_entry : branch) {
                        if (branch_entry.lvar == lvar) {
                            if (!first_type) {
                                first_type = branch_entry.type_info;
                            } else if (branch_entry.type_info != first_type) {
                                all_same = false;
                            }
                            break;
                        }
                    }
                    if (!all_same) {
                        break;
                    }
                }
                if (!all_same) {
                    // Different types in branches with un-narrowed pre-branch → reset
                    printd(5, "    pre-branch was unnarrow, branches differ → resetting\n");
                    lvar->parseResetNarrowedType();
                    lvar->parseSetNarrowedLValueDropped(any_dropped);
                    continue;
                }
            }
            QORE_DEBUG_NARROW_MERGE_ACTION("setting narrowed type");
            printd(5, "    setting narrowed type\n");
            lvar->parseSetNarrowedType(common_type);
        } else if (found_in_all) {
            // All branches found but no common type - create union type
            // Collect all concrete types from branches
            bool has_null_branch = false;
            type_vec_t concrete_types;

            for (const auto& branch : branch_types) {
                for (const auto& branch_entry : branch) {
                    if (branch_entry.lvar == lvar) {
                        if (branch_entry.type_info) {
                            concrete_types.push_back(branch_entry.type_info);
                        } else {
                            has_null_branch = true;
                        }
                        break;
                    }
                }
            }

            if (!concrete_types.empty()) {
                // When some branches don't narrow the variable (null in record), check pre-branch type
                // If pre-branch type was auto (unrestricted), null branches mean "variable stays as auto"
                // Cannot narrow the result in that case - reset to auto instead of creating union with nothing
                if (has_null_branch && !saved_entry.type_info) {
                    // Some branches leave the variable as unrestricted auto - cannot narrow
                    lvar->parseResetNarrowedType();
                    QORE_DEBUG_NARROW_MERGE_ACTION("resetting due to auto branch");
                    printd(5, "    resetting narrowed type (auto branch)\n");
                } else {
                    // Create union type from all concrete branch types
                    const QoreTypeInfo* union_type = has_null_branch
                        ? qore_get_union_or_nothing_type(concrete_types)
                        : qore_get_union_type(concrete_types, false);
                    lvar->parseSetNarrowedType(union_type);
                    QORE_DEBUG_NARROW_MERGE_ACTION("creating union type");
                    printd(5, "    creating union type: %s\n", QoreTypeInfo::getName(union_type));
                }
            } else {
                // All branches had null — no concrete type available
                lvar->parseResetNarrowedType();
            }
        }
        lvar->parseSetNarrowedLValueDropped(any_dropped);
    }
}

namespace {
//! the number of deferred parse scopes on the current thread; see parse_get_deferred_depth()
thread_local int qore_parse_deferred_depth = 0;
//! the number of enclosing catch blocks on the current thread; see parse_get_catch_depth()
thread_local int qore_parse_catch_depth = 0;
//! true if the code being parsed is directly in a deferred scope; see parse_in_deferred_expression()
thread_local bool qore_parse_in_deferred_expression = false;
//! the do statement that a continue statement parsed on the current thread belongs to, if any
constinit thread_local ParseContinueStateHelper* qore_parse_continue_state = nullptr;
//! the helper of the innermost statement block being parsed on the current thread, which holds the effects of its
//! on_exit, on_success and on_error blocks; a pointer without a destructor, as code can parse on the thread that calls
//! exit() after its thread-local objects were destroyed (qore#8424)
constinit thread_local ParseStatementBlockScopeHelper* qore_parse_block_scope = nullptr;
//! the sequence of changes of the assignment state of local variables; one for all threads, as a top-level local
//! variable of a Program can be parsed on more than one thread (each parse holds the parse lock of its Program)
std::atomic<uint64_t> qore_parse_assignment_seq(0);
}

uint64_t parse_next_assignment_seq() {
    return ++qore_parse_assignment_seq;
}

uint64_t parse_get_assignment_seq() {
    return qore_parse_assignment_seq.load();
}

int parse_get_deferred_depth() {
    return qore_parse_deferred_depth;
}

bool parse_in_deferred_expression() {
    return qore_parse_in_deferred_expression;
}

int parse_get_decl_deferred_depth() {
    // a variable declared directly in a deferred scope keeps its value when the scope's code runs again, as one
    // declared before it does
    return qore_parse_in_deferred_expression && qore_parse_deferred_depth
        ? qore_parse_deferred_depth - 1
        : qore_parse_deferred_depth;
}

int parse_get_catch_depth() {
    return qore_parse_catch_depth;
}

ParseCatchScopeHelper::ParseCatchScopeHelper() {
    ++qore_parse_catch_depth;
}

ParseCatchScopeHelper::~ParseCatchScopeHelper() {
    assert(qore_parse_catch_depth > 0);
    --qore_parse_catch_depth;
}

ParseDeferredScopeHelper::ParseDeferredScopeHelper() : old_in_expression(qore_parse_in_deferred_expression),
        old_continue_state(qore_parse_continue_state) {
    ++qore_parse_deferred_depth;
    qore_parse_in_deferred_expression = true;
    qore_parse_continue_state = nullptr;
}

ParseDeferredScopeHelper::~ParseDeferredScopeHelper() {
    assert(qore_parse_deferred_depth > 0);
    --qore_parse_deferred_depth;
    qore_parse_in_deferred_expression = old_in_expression;
    qore_parse_continue_state = old_continue_state;
}

ParseContinueStateHelper::ParseContinueStateHelper() : prev(qore_parse_continue_state) {
    ash.saveState();
    qore_parse_continue_state = this;
}

ParseContinueStateHelper::~ParseContinueStateHelper() {
    qore_parse_continue_state = prev;
}

void ParseContinueStateHelper::finishBody() {
    qore_parse_continue_state = prev;
    if (recorded) {
        // the state at the end of the body is one of the states in which the condition runs
        ash.recordBranch();
        ash.mergeAndApply();
    }
}

void ParseContinueStateHelper::recordContinue() {
    if (qore_parse_continue_state) {
        qore_parse_continue_state->ash.recordBranch();
        qore_parse_continue_state->recorded = true;
    }
}

ParseStatementBlockScopeHelper::ParseStatementBlockScopeHelper()
        : prev(qore_parse_block_scope), old_in_expression(qore_parse_in_deferred_expression) {
    qore_parse_in_deferred_expression = false;
    qore_parse_block_scope = this;
}

ParseStatementBlockScopeHelper::~ParseStatementBlockScopeHelper() {
    assert(qore_parse_block_scope == this);
    // the on_exit, on_success and on_error blocks of the block run when it exits, after its code (the code after the
    // block follows them)
    for (const exit_effect_t& effect : exit_effects) {
        if (effect.assigned) {
            effect.lvar->parseMayBeAssigned();
        }
        if (effect.cleared) {
            effect.lvar->parseUnassigned();
        }
        if ((effect.assigned || effect.cleared) && effect.lvar->isAutoType()) {
            effect.lvar->parseDropNarrowedLValue();
        }
    }
    qore_parse_block_scope = prev;
    qore_parse_in_deferred_expression = old_in_expression;
}

void parse_add_block_exit_effect(LocalVar* lvar, bool assigned, bool cleared) {
    if (qore_parse_block_scope) {
        qore_parse_block_scope->addExitEffect(lvar, assigned, cleared);
    }
}

AssignedStateHelper::assigned_state_t AssignedStateHelper::getState(const LocalVar* lvar) {
    return {lvar->isAssigned(), lvar->mayBeAssigned()};
}

void AssignedStateHelper::saveState() {
    saved_seq = parse_get_assignment_seq();
    saved_states.clear();
    VNode* vnode = getVStack();
    while (vnode) {
        if (vnode->lvar) {
            saved_states.push_back({vnode->lvar, getState(vnode->lvar)});
        }
        vnode = vnode->nextSearch();
    }
}

void AssignedStateHelper::restoreState() {
    for (const auto& entry : saved_states) {
        entry.first->parseSetAssignedState(entry.second.assigned, entry.second.may_be_assigned);
    }
}

void AssignedStateHelper::recordBranch() {
    state_map_t branch;
    branch.reserve(saved_states.size());
    for (const auto& entry : saved_states) {
        branch.push_back({entry.first, getState(entry.first)});
    }
    branch_states.push_back(std::move(branch));
}

void AssignedStateHelper::recordBranchAndRestore() {
    recordBranch();
    restoreState();
}

void AssignedStateHelper::recordSavedAsImplicitBranch() {
    branch_states.push_back(saved_states);
}

void AssignedStateHelper::mergeAndApply() {
    if (branch_states.empty()) {
        return;
    }

    for (const auto& saved_entry : saved_states) {
        // assigned on every path after the merge if assigned in every branch; may be assigned if it may be in any
        // branch, or if a branch does not record the variable
        bool assigned_in_all_branches = true;
        bool may_be_assigned = false;
        for (const auto& branch : branch_states) {
            bool found = false;
            for (const auto& branch_entry : branch) {
                if (branch_entry.first == saved_entry.first) {
                    found = true;
                    if (!branch_entry.second.assigned) {
                        assigned_in_all_branches = false;
                    }
                    if (branch_entry.second.may_be_assigned) {
                        may_be_assigned = true;
                    }
                    break;
                }
            }
            if (!found) {
                assigned_in_all_branches = false;
                may_be_assigned = true;
            }
        }
        saved_entry.first->parseSetAssignedState(assigned_in_all_branches, may_be_assigned);
    }
}

void AssignedStateHelper::applyChangesSinceSave() {
    for (const auto& entry : saved_states) {
        LocalVar* lvar = entry.first;
        if (lvar->parseAssignedSince(saved_seq)) {
            lvar->parseSetAssignedState(lvar->isAssigned(), true);
        }
        if (lvar->parseClearedSince(saved_seq)) {
            lvar->parseSetAssignedState(false, lvar->mayBeAssigned());
        }
    }
}

void AssignedStateHelper::recordChangesAsBlockExitEffects() const {
    for (const auto& entry : saved_states) {
        bool assigned = entry.first->parseAssignedSince(saved_seq);
        bool cleared = entry.first->parseClearedSince(saved_seq);
        if (assigned || cleared) {
            parse_add_block_exit_effect(entry.first, assigned, cleared);
        }
    }
}

void AssignedStateHelper::dropNarrowedLValuesSinceSave() {
    for (const auto& entry : saved_states) {
        LocalVar* lvar = entry.first;
        if (lvar->isAutoType() && (lvar->parseAssignedSince(saved_seq) || lvar->parseClearedSince(saved_seq))) {
            lvar->parseDropNarrowedLValue();
        }
    }
}

void parse_drop_narrowed_lvalues_since(uint64_t seq) {
    VNode* vnode = getVStack();
    while (vnode) {
        LocalVar* lvar = vnode->lvar;
        if (lvar && lvar->isAutoType() && (lvar->parseAssignedSince(seq) || lvar->parseClearedSince(seq))) {
            lvar->parseDropNarrowedLValue();
        }
        vnode = vnode->nextSearch();
    }
}

void AssignedStateHelper::mergeLoopAndApply() {
    for (const auto& entry : saved_states) {
        LocalVar* lvar = entry.first;
        lvar->parseSetAssignedState(entry.second.assigned && lvar->isAssigned(),
            entry.second.may_be_assigned || lvar->mayBeAssigned());
    }
    applyChangesSinceSave();
}

void AssignedStateHelper::markSavedUnassigned() {
    for (const auto& saved_entry : saved_states) {
        saved_entry.first->parseUnassigned();
    }
}
