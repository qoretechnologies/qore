/*
    AbstractStatement.cpp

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
#include "qore/intern/AbstractStatement.h"
#include "qore/intern/RuntimeConfig.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreStatementTemps.h"
#include "qore/intern/StatementBlock.h"

#include <typeinfo>

// a site is the address of a node, or that address + 1, so the bit that marks a weak hold is clear in every site
static_assert(alignof(AbstractQoreNode) >= 4, "QoreStatementTempScope::weakSite() needs bit 1 of a node's address");

//! the innermost temporary scope of the thread
thread_local constinit QoreStatementTempScope* qore_current_temp_scope = nullptr;

//! the functional operators whose element scope flags are decided when the parse of the Program's code ends
static thread_local std::vector<std::pair<AbstractQoreNode*, q_element_scope_decider_t>>* element_scope_ops = nullptr;

void qore_parse_decide_element_scopes(AbstractQoreNode* op, q_element_scope_decider_t decide) {
    decide(op);
    if (element_scope_ops) {
        element_scope_ops->emplace_back(op, decide);
        op->ref();
    }
}

QoreElementScopeParseHelper::QoreElementScopeParseHelper() {
    if (!element_scope_ops) {
        ops = std::make_unique<std::vector<std::pair<AbstractQoreNode*, q_element_scope_decider_t>>>();
        element_scope_ops = ops.get();
    }
}

QoreElementScopeParseHelper::~QoreElementScopeParseHelper() {
    if (!ops) {
        return;
    }
    assert(element_scope_ops == ops.get());
    element_scope_ops = nullptr;
    // an operator that the parse has released since is held by its reference here only, and is not decided
    ExceptionSink xsink;
    for (auto& i : *ops) {
        if (i.first->reference_count() > 1) {
            i.second(i.first);
        }
        i.first->deref(&xsink);
    }
}

constinit thread_local const QoreObject* qore_last_weak_object_borrow_tls = nullptr;

void QoreScopedEvalHolder::pinBorrowed(const QoreValue* pin_lvalue, bool no_temps) {
    // a borrowed value is pinned before ~QoreStatementTempScope() runs the destructors of the temporaries, which can
    // free it, and if the path keys of the lvalue, evaluated later, can (qore#8997)
    if ((no_temps && pin_lvalue->getType() == NT_VARREF) || (xsink && *xsink)) {
        return;
    }
    if ((weak_tref_obj = qore_take_weak_object_borrow(v))) [[unlikely]] {
        weak_tref_obj->tRef();
    } else {
        ensureReferencedValue();
    }
}

QoreStatementTempScope* qore_suspend_statement_temp_scope() {
    QoreStatementTempScope* scope = qore_current_temp_scope;
    qore_current_temp_scope = nullptr;
    return scope;
}

void qore_resume_statement_temp_scope(QoreStatementTempScope* scope) {
    // the scopes created while the scope was suspended have ended
    assert(!qore_current_temp_scope);
    qore_current_temp_scope = scope;
}

QoreStatementTempScope::QoreStatementTempScope(ExceptionSink* xsink) : prev(qore_current_temp_scope), xsink(xsink),
        entries(reinterpret_cast<Entry*>(inline_entries)) {
    qore_current_temp_scope = this;
}

void QoreStatementTempScope::releaseIntern() {
    // a destructor run here executes its own statements, which hold their temporaries in their own scopes; the loop
    // handles a value held here all the same.  It must release every value, so it is not cancelled: it runs once for
    // each temporary that the statement holds
    site_index.reset();
    while (count) {
        const Entry& e = entries[--count];
        if (isWeakSite(e.site)) [[unlikely]] {
            releaseWeak(e.value);
        } else {
            QoreValue v = e.value;
            v.discard(xsink);
        }
    }
}

QORE_INTERN_NOINLINE QORE_INTERN_COLD void QoreStatementTempScope::releaseWeak(const QoreValue& value) {
    // releasing a weak reference runs no Qore code: it frees the object's memory if the object was deleted and this
    // was the last weak reference
    assert(value.isPlainPointer() && value.getType() == NT_OBJECT);
    static_cast<QoreObject*>(value.getPtr())->tDeref();
}

size_t QoreStatementTempScope::find(const void* site) {
    if (site_index) {
        auto i = site_index->find(site);
        return i == site_index->end() ? count : i->second;
    }
    // the value created by the same expression for the previous element is usually the latest one; the key of an
    // entry is compared without the mark of a weak hold, which is clear in @p site
    for (size_t i = count; i; --i) {
        if (siteOf(entries[i - 1].site) == site) {
            return i - 1;
        }
    }
    return count;
}

QoreValue QoreStatementTempScope::put(const void* key, QoreValue value) {
    // only an object is held weakly; the callers assert that the bit is clear in a site (see weakSite())
    assert(!isWeakSite(key) || value.getType() == NT_OBJECT);
    const void* site = siteOf(key);
    size_t pos = find(site);
    if (pos == count) {
        // a new site: nothing is changed if the entries or the index cannot grow
        if (count == capacity) {
            size_t new_capacity = capacity * 2;
            std::unique_ptr<Entry[]> grown(new Entry[new_capacity]);
            memcpy(static_cast<void*>(grown.get()), static_cast<const void*>(entries), count * sizeof(Entry));
            heap_entries = std::move(grown);
            entries = heap_entries.get();
            capacity = new_capacity;
        }
        if (site_index) {
            site_index->emplace(site, pos);
        } else if (count + 1 > IndexThreshold) {
            auto index = std::make_unique<std::unordered_map<const void*, size_t>>();
            index->reserve((count + 1) * 2);
            for (size_t i = 0; i < count; ++i) {
                index->emplace(siteOf(entries[i].site), i);
            }
            index->emplace(site, pos);
            site_index = std::move(index);
        }
        entries[count++] = {key, value};
        return QoreValue();
    }
    // the site held a value: the new one takes the latest position, as the previous one is released after it; the
    // entry takes the new key, as a site that held a value can hold an object weakly next, and the reverse
    Entry replaced = entries[pos];
    if (pos == count - 1) {
        entries[pos] = {key, value};
    } else {
        // the moves below cannot allocate: the entries and the index keep their sizes
        for (size_t i = pos + 1; i < count; ++i) {
            entries[i - 1] = entries[i];
            if (site_index) {
                (*site_index)[siteOf(entries[i - 1].site)] = i - 1;
            }
        }
        entries[count - 1] = {key, value};
        if (site_index) {
            (*site_index)[site] = count - 1;
        }
    }
    // a weak hold replaced is released here: its release runs no Qore code
    if (isWeakSite(replaced.site)) [[unlikely]] {
        releaseWeak(replaced.value);
        return QoreValue();
    }
    return replaced.value;
}

void QoreStatementTempScope::hold(const void* site, ValueOptionalRefHolder& holder, ExceptionSink* xsink) {
    if (!holder.isTemp() || !qore_current_temp_scope || !isObservable(*holder)) {
        return;
    }
    if (hold(site, *holder, xsink)) {
        holder.clearTemp();
    }
}

void QoreStatementTempScope::holdRead(const void* site, const QoreValue& value, ExceptionSink* xsink) {
    assert(!isWeakSite(site));
    QoreStatementTempScope* scope = qore_current_temp_scope;
    if (!scope || !isObservable(value)) {
        return;
    }
    // the reference is released here if the scope cannot take it
    ValueHolder ref(value.refSelf(), xsink);
    QoreValue replaced = scope->put(site, *ref);
    ref.release();
    replaced.discard(xsink);
}

void QoreStatementTempScope::holdWeakRead(const void* site, QoreObject* obj, ExceptionSink* xsink) {
    assert(!isWeakSite(site));
    QoreStatementTempScope* scope = qore_current_temp_scope;
    if (!scope) {
        return;
    }
    // the scope holds the object itself under the site marked as weak, with no WeakReferenceNode.  The weak reference
    // is taken before put(), which can release the weak reference of the hold that it replaces, of the same object
    // for a later element; if put() cannot grow the entries (bad_alloc), nothing is held and the weak reference is
    // released.  A value that the site held before is released last, as its release can run a destructor
    obj->tRef();
    QoreValue replaced;
    try {
        replaced = scope->put(weakSite(site), obj);
    } catch (...) {
        obj->tDeref();
        throw;
    }
    // the site usually held nothing (a new statement) or a weak hold, which put() released: discard() is not called
    // for nothing
    if (replaced.hasNode()) [[unlikely]] {
        replaced.discard(xsink);
    }
}

bool QoreStatementTempScope::hold(const void* site, QoreValue value, ExceptionSink* xsink) {
    assert(!isWeakSite(site));
    QoreStatementTempScope* scope = qore_current_temp_scope;
    if (!scope) {
        return false;
    }
    // the value that the same expression created before in this scope, for an earlier element, is released after
    // the new one is held
    QoreValue replaced = scope->put(site, value);
    replaced.discard(xsink);
    return true;
}

QoreBreakpointList_t::QoreBreakpointList_t() {
}

QoreBreakpointList_t::~QoreBreakpointList_t() {
    while (!empty()) {
        QoreBreakpoint* b = front();
        pop_front();
        b->deref();
    }
}

AbstractStatement::AbstractStatement(qore_program_private_base* p) : loc(p->getLocation(-1, -1)) {
    pwo = p->pwo.get();
    semantic_policy_bound = LexicalParsePolicyHelper::capture(semantic_policy);
}

AbstractStatement::AbstractStatement(int sline, int eline)
        : loc(qore_program_private::get(*getProgram())->getLocation(sline, eline)) {
    QoreProgram* pgm = getProgram();
    assert(pgm);
    pwo = qore_program_private::getParseWarnOptions(pgm);
    semantic_policy_bound = LexicalParsePolicyHelper::capture(semantic_policy);
}

AbstractStatement::AbstractStatement(const QoreProgramLocation* loc) : loc(loc) {
    QoreProgram* pgm = getProgram();
    assert(pgm);
    pwo = qore_program_private::getParseWarnOptions(pgm);
    semantic_policy_bound = LexicalParsePolicyHelper::capture(semantic_policy);
}

AbstractStatement::~AbstractStatement() {
    if (breakpoints) {
        // unassign all breakpoint, it is probably not needed because statement are deleted with program
        std::list<QoreBreakpoint*>::iterator it = breakpoints->begin();
        while (it != breakpoints->end()) {
            QoreBreakpoint* bkpt = *it;
            ++it;
            bkpt->statementList.remove(this);
        }
        breakpoints->clear();
        delete breakpoints;
    }
}

void AbstractStatement::finalizeBlock(int sline, int eline) {
    QoreProgramLocation tl(sline, eline);
    if (tl.getFile() == loc->getFile()
        && tl.getSource() == loc->getSource()
        && (sline != loc->start_line || eline != loc->end_line)) {
        loc = qore_program_private::get(*getProgram())->getLocation(*loc, sline, eline);
    }
}

void AbstractStatement::setColumns(int scol, int ecol) {
    loc = qore_program_private::get(*getProgram())->getLocation(*loc, loc->start_line, loc->end_line, scol, ecol);
}

//! sets the statement and the location of the current thread, with the parse options of \a rc
/** Out of line: the options are a temporary passed by reference, and a caller that takes the address of a local gets
    the stack protector's check; RuntimeConfigLocationHelper, which calls this only when it is given no exception sink
    or no parse options, runs on every AST statement
*/
static __attribute__((noinline, cold)) void rc_update_thread_location(const AbstractStatement* stmt,
        const QoreProgramLocation* loc, const RuntimeConfig& rc) {
    update_runtime_statement_location(stmt, loc, rc.getParseOptions());
}

//! sets the statement, the location and the parse options of the current thread and checks the stack
/** Flattened: swap_runtime_statement_location() is defined in another file (thread.cpp), where its slow paths are out
    of line; in the single compilation unit of the library, which is at GCC's inline growth limit, GCC called it out of
    line from RuntimeConfigLocationHelper, which runs on every AST statement, when the unit grew elsewhere (qore#8450,
    tools/hot-inlining.txt).  Only this call is flattened, not the helper's constructor, which would inline every
    function that the constructor calls.
*/
#if defined(__GNUC__) || defined(__clang__)
__attribute__((flatten))
#endif
static QORE_INTERN_ALWAYS_INLINE void rc_swap_thread_location(ExceptionSink* xsink, const AbstractStatement* stmt,
        const QoreProgramLocation* loc, QoreParseOptions po, const AbstractStatement*& old_stmt,
        const QoreProgramLocation*& old_loc, QoreParseOptions& old_po) {
    swap_runtime_statement_location(xsink, stmt, loc, po, old_stmt, old_loc, old_po);
}

// inlined in AbstractStatement::exec(), its only caller, which runs on every AST statement: the single compilation unit
// of the library is at GCC's inline growth limit, where an unrelated change can make GCC call these out of line
// (qore#6494, qore#8450, tools/hot-inlining.txt)
QORE_INTERN_ALWAYS_INLINE RuntimeConfigLocationHelper::RuntimeConfigLocationHelper(RuntimeConfig& rc,
        const QoreProgramLocation* new_loc,
        const AbstractStatement* new_stmt,
        bool has_po,
        const QoreParseOptions& new_po,
        ExceptionSink* xsink)
    : rc(rc), old_loc(rc.getLocation()), old_stmt(rc.getStatement()), old_po(rc.getParseOptions()),
      tls_old_loc(rc.getLocation()), tls_old_stmt(rc.getStatement()), tls_old_po(rc.getParseOptions()),
      restore_po(has_po), used_swap(false) {
    rc.setLocation(new_loc);
    if (new_stmt) {
        rc.setStatement(new_stmt);
    }
    if (has_po) {
        rc.setParseOptions(new_po);
    }
    // Sync to TLS so code that falls back to TLS (like rc_get_current() from contexts
    // without RuntimeConfig access) gets the correct location
    if (xsink) {
        used_swap = true;
        rc_swap_thread_location(xsink, rc.getStatement(), rc.getLocation(), rc.getParseOptions(), tls_old_stmt,
            tls_old_loc, tls_old_po);
    } else {
        rc_update_thread_location(rc.getStatement(), rc.getLocation(), rc);
    }
}

QORE_INTERN_ALWAYS_INLINE RuntimeConfigLocationHelper::~RuntimeConfigLocationHelper() {
    rc.setLocation(old_loc);
    rc.setStatement(old_stmt);
    if (restore_po) {
        rc.setParseOptions(old_po);
    }
    // Restore TLS to old values
    if (restore_po) {
        update_runtime_statement_location(tls_old_stmt, tls_old_loc, tls_old_po);
    } else if (used_swap) {
        update_runtime_statement_location(tls_old_stmt, tls_old_loc);
    } else {
        rc_update_thread_location(old_stmt, old_loc, rc);
    }
}

int AbstractStatement::exec(QoreValue& return_value, ExceptionSink *xsink) {
    RuntimeConfig& rc = rc_get_current_ref();
    return exec(rc, return_value, xsink);
}

int AbstractStatement::exec(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink) {
    //QORE_TRACE("AbstractStatement::exec()");
    printd(1, "AbstractStatement::exec() this: %p file: %s:%d\n", this, loc->getFile(), loc->start_line);
    RuntimeConfigLocationHelper loc_helper(rc, loc, this, true, pwo.parse_options, xsink);
    //pthread_testcancel();
    if (*xsink) {
        return 0;
    }
    // the temporaries of the statement live until it ends
    QoreStatementTempScope temps(xsink);
    try {
        return execImpl(rc, return_value, xsink);
    } catch (const std::bad_alloc&) {
        // the memory that the statement needed could not be allocated: the statement fails with a Qore exception,
        // which the code can catch; the exception is converted here, at the statement, so that it does not unwind the
        // blocks that contain the statement, whose cleanup (on_exit, local variables) runs only as they end
        // (qore#7466)
        qore_raise_allocation_failure(xsink, "a statement");
        return 0;
    }
}

int AbstractStatement::execImpl(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink) {
    return execImpl(return_value, xsink);
}

int AbstractStatement::parseInit(QoreParseContext& parse_context) {
    printd(2, "AbstractStatement::parseInit() this: %p type: %s file: %s line: %d\n", this, typeid(this).name(),
        loc->getFile(), loc->start_line);
    // statements nest with the code, and parse initialization recurses with them: it stops while enough stack
    // remains (see parse_check_stack())
    if (parse_check_stack(loc)) {
        return -1;
    }

    // set parse options and warning mask for this statement
    ParseWarnHelper pwh(pwo);
    if (!semantic_policy_bound) {
        semantic_policy = LexicalSemanticPolicy(pwo.parse_options);
        semantic_policy_bound = true;
    }
    LexicalParsePolicyHelper semantic_scope(semantic_policy);

    in_try = (parse_context.pflag & PF_IN_TRY) != 0;

    int rc = parseInitImpl(parse_context);
    setParseScope();
    return rc;
}

void AbstractStatement::setParseScope() {
    // the local variables of the frame of the statement that it can refer to, also those that it declares, for
    // debuggers; the top-level variables of the program, which have global scope, are visible to all code, and a
    // variable of another Program, as of a Program whose parse loads this one, is not one of them
    VNode* v = getVStack();
    const void* owner = qore_program_private::get(*getProgram());
    scope_top = (v && v->lvar && v->lvar->getOwner() == owner) ? v->lvar : nullptr;
    scope_known = true;
}

QoreBreakpoint* AbstractStatement::getBreakpoint() const {
    if (breakpointFlag) {
        for (std::list<QoreBreakpoint*>::iterator it = breakpoints->begin(); it != breakpoints->end(); ++it) {
            if ((*it)->checkBreak()) {
                return *it;
            }
        }
    }
    return 0;
}

void AbstractStatement::assignBreakpoint(QoreBreakpoint *bkpt) {
    if (!breakpoints) {
        breakpoints = new QoreBreakpointList_t();
        breakpoints->push_front(bkpt);
    } else {
        if (std::find(breakpoints->begin(), breakpoints->end(), bkpt) == breakpoints->end()) {
            breakpoints->push_front(bkpt);
        }
    }
    breakpointFlag = !breakpoints->empty();
}

void AbstractStatement::unassignBreakpoint(QoreBreakpoint *bkpt) {
    if (breakpoints) {
        breakpoints->remove(bkpt);
        breakpointFlag = !breakpoints->empty();
    }
}

void AbstractStatement::parseCommit(QoreProgram* pgm) {
    qore_program_private::registerStatement(pgm, this, true);
}
