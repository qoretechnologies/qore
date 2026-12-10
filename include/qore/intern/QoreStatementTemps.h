/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreStatementTemps.h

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

#ifndef _QORE_INTERN_QORESTATEMENTTEMPS_H
#define _QORE_INTERN_QORESTATEMENTTEMPS_H

#include "qore/intern/LexicalSemanticPolicy.h"

#include <unordered_map>
#include <type_traits>
#include <memory>
#include <vector>

//! Holds the temporary values that the AST interpreter keeps until the end of a statement
/** A temporary that the code of a statement reads from - the object or value whose member, element or method a
    chain such as <tt>f().a.b()</tt> uses, or that a cast converts - lives until the end of the statement that
    created it, so that every part of the chain can use it; the IR interpreter and native code keep it in the temp
    scope of the statement (QoreIROpcode::PushTempMark / QoreIROpcode::DiscardTemps).

    A scope is created for each statement executed (AbstractStatement::exec()), and for each part of a statement
    that the other execution modes evaluate as a statement of its own: a condition, the initializer and the
    iterator of a for statement, the list of a foreach statement, the value of a switch statement, the operand of a
    change to a container, and each element of a map whose value is not used.

    A temporary is held by the innermost scope of the thread.  An expression evaluated again in the same scope, as
    the expression of a map or select is for each element, also when a foreach statement gets the elements one by one,
    replaces the temporary that it held: the previous one is released when the new one is created, as the other
    execution modes release the previous value of the same instruction.  When the scope ends, its temporaries are
    released in the reverse order of their creation.
*/
class QoreStatementTempScope;

//! the innermost scope of the thread's temporaries (defined in AbstractStatement.cpp)
DLLLOCAL extern thread_local constinit QoreStatementTempScope* qore_current_temp_scope;

class QoreStatementTempScope {
public:
    //! creates the scope and makes it the innermost scope of the thread
    /** @param xsink the exception sink for exceptions raised by the destructors that releasing the temporaries runs
    */
    DLLLOCAL explicit QoreStatementTempScope(ExceptionSink* xsink);

    //! releases the temporaries held and restores the enclosing scope
    /** Inlined explicitly with release(): every statement of a loop runs it, on a hot path whose inlining depended
        on the size of the libqore unit (qore#6494; tools/hot-inlining.txt)
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE ~QoreStatementTempScope() {
        release();
        assert(qore_current_temp_scope == this);
        qore_current_temp_scope = prev;
    }

    //! releases the temporaries held so far, in the reverse order of their creation; the scope stays active
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE void release() {
        if (count || site_index) {
            releaseIntern();
        }
    }

    //! hands the temporary value of a holder to the innermost scope of the thread
    /** The holder keeps the value but no longer owns it; nothing is done if the holder does not own its value
        (it was read from a variable, for example), if the value cannot be referred to after the statement - a
        string, a number, a binary, a date, or an int or a float outside the inline range, which hold no other
        values - or if there is no scope, in which case the holder releases the value as before.

        @param site the expression that created the value; a value created again by the same expression in the same
        scope replaces the previous one, which is released
        @param holder the holder of the value
        @param xsink for exceptions raised by the destructor of a value replaced
    */
    DLLLOCAL static void hold(const void* site, ValueOptionalRefHolder& holder, ExceptionSink* xsink);

    //! hands the value that a holder got by evaluating an expression to the innermost scope of the thread
    /** As hold(), except that nothing is done for a variable: a read that gives the code a reference of its own is
        held by the variable reference itself (VarRefNode::evalImpl(), holdRead()), and a value borrowed from the
        variable is not a temporary: it is not kept after the variable is assigned another value in the same
        statement, as in the other execution modes

        Inlined explicitly: the operand evaluation of every comparison operator calls it (QoreOperandEvalHolder), on
        the hot path of a loop's condition, whose inlining depended on the size of the libqore unit (qore#7085;
        tools/hot-inlining.txt)

        @param site the expression whose value the holder has (the receiver of a chain); see hold()
    */
    DLLLOCAL static QORE_INTERN_ALWAYS_INLINE void holdReceiver(const QoreValue& site, ValueOptionalRefHolder& holder,
            ExceptionSink* xsink) {
        if (site.getType() == NT_VARREF) {
            return;
        }
        hold(site.getInternalNode(), holder, xsink);
    }

    //! gives the innermost scope of the thread a reference of its own to a value read from a variable
    /** A read through a reference, or from a closure-bound, global or thread-local variable, gives the code a
        reference of its own to the value: the value is a temporary of the statement, which lives until the end of
        the statement, as the other execution modes keep the result of the load in the temp scope of the statement.
        The caller keeps its reference; nothing is done if the value cannot be referred to after the statement (see
        isObservable()) or if there is no scope.

        @param site the variable reference read; a value read again by the same variable reference in the same scope,
        for a later element of a map, replaces the previous one, which is released
        @param value the value read, which the caller owns
        @param xsink for exceptions raised by the destructor of a value replaced
    */
    DLLLOCAL static void holdRead(const void* site, const QoreValue& value, ExceptionSink* xsink);

    //! hands a value that the caller owns to the innermost scope of the thread
    /** @return true if the scope took the value; false if there is no scope, in which case the caller still owns it
    */
    DLLLOCAL static bool hold(const void* site, QoreValue value, ExceptionSink* xsink);

    //! returns true if the value has a lifetime that code can observe after the statement
    DLLLOCAL static bool isObservable(const QoreValue& value) {
        if (!value.hasNode()) {
            return false;
        }
        switch (value.getType()) {
            case NT_STRING:
            case NT_BINARY:
            case NT_NUMBER:
            case NT_DATE:
            // an int or a float outside the inline range is a node that holds no other value: holding it only
            // costs, and an operator that returns its operand (unary plus) must not give a value that only the
            // scope holds as borrowed to a caller that can use it after the scope ends (qore#5712)
            case NT_INT:
            case NT_FLOAT:
                return false;
            default:
                return true;
        }
    }

private:
    struct Entry {
        const void* site;
        QoreValue value;
    };
    static_assert(std::is_trivially_copyable<Entry>::value, "the entries are copied as raw memory");

    //! the number of temporaries above which the sites are looked up in an index instead of by a scan
    static constexpr size_t IndexThreshold = 16;
    //! the number of temporaries that the scope holds without allocating memory: most statements hold a few
    static constexpr size_t InlineCapacity = 4;

    //! the enclosing scope
    QoreStatementTempScope* prev;
    //! the exception sink for the destructors run by releasing the temporaries
    ExceptionSink* xsink;
    //! the temporaries, in the order of their creation: in inline_entries, or in heap_entries when there are more
    Entry* entries;
    //! the number of temporaries held
    size_t count = 0;
    //! the number of entries that entries has room for
    size_t capacity = InlineCapacity;
    //! the storage of the first temporaries, which needs no initialization
    alignas(Entry) unsigned char inline_entries[InlineCapacity * sizeof(Entry)];
    //! the storage of the temporaries when there are more than InlineCapacity
    std::unique_ptr<Entry[]> heap_entries;
    //! site -> position in entries, for a statement that holds many temporaries (a large hash literal with a chain
    //! in each value, for example), so that each hold does not scan them all
    std::unique_ptr<std::unordered_map<const void*, size_t>> site_index;

    //! releases the temporaries held, if there are any (see release())
    DLLLOCAL void releaseIntern();

    //! returns the position of the entry of the site, or count if there is none
    DLLLOCAL size_t find(const void* site);

    //! puts the value at the end of the entries; returns the value that the site held before, if any
    DLLLOCAL QoreValue put(const void* site, QoreValue value);

    DLLLOCAL QoreStatementTempScope(const QoreStatementTempScope&) = delete;
    DLLLOCAL QoreStatementTempScope& operator=(const QoreStatementTempScope&) = delete;
};

//! evaluates an operand of an operator and hands the value to the innermost scope of the thread
/** A temporary - a value that an expression creates and that nothing else refers to - lives until the end of the
    statement in every execution mode (design/temporary-lifetime.md, David: "all chains, whole statement"); the
    operand of an operator is held by the scope as the receiver of a chain is (QoreStatementTempScope::holdReceiver())
    instead of being released when the operator returns (qore#5712).  Only a value that the holder owns and that is a
    node can be held, so an int costs no more than a test; a value borrowed from a variable and a value that cannot be
    observed after the statement (a string, a number, a binary, a date, or an int or a float node) are not held.  The
    operator still uses the value, which the scope keeps until the end of the statement; a value that it takes from
    the holder gets a reference of its own.
*/
class QoreOperandEvalHolder : public ValueEvalOptimizedRefHolder {
public:
    //! evaluates \a exp and hands a temporary value to the innermost scope of the thread at once
    /** The value is held when it is created, as the other execution modes register a temporary when the instruction
        that creates it runs: the temporaries of a statement are released in the reverse order of their creation (the
        right operand of an operator before the left one), and the value that the same operand created for an earlier
        element of a functional operator is released when the operand is evaluated again.  If the scope cannot take
        the value (bad_alloc), the holder still owns it and releases it.

        @param exp the operand, which must outlive the holder (the operand of an operator node)
        @param xs the exception sink of the evaluation; null when an operator is folded at parse time (keys), when
        nothing is held
        @param snapshot true if a later operand of the operator can change or release the value: any heap node value
        that the operand gives without a reference of its own (borrowed from a variable, directly or through ??, ?*,
        ?: or a cast) then gets one, which the holder keeps while the operator runs and releases when it returns (it
        is not a temporary of the statement), so that a later change copies a mutable value first and a later
        reassignment or removal cannot free the value while the operator still uses it, as in the other execution
        modes (qore#7722, qore#8997)

        Always inlined: every operator of the AST evaluates its operands with it, and whether it is inlined must not
        depend on the size of the code around it in the library's single compilation unit (as for
        ProgramThreadCountContextHelper, qore#7009)
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreOperandEvalHolder(const QoreValue& exp, ExceptionSink* xs,
            bool snapshot = false) : ValueEvalOptimizedRefHolder(xs) {
        evalOperand(exp, snapshot);
    }

    DLLLOCAL QORE_INTERN_ALWAYS_INLINE ~QoreOperandEvalHolder() {
        if (weak_tref_obj) [[unlikely]] {
            weak_tref_obj->tDeref();
        }
    }

    QoreOperandEvalHolder(const QoreOperandEvalHolder&) = delete;
    QoreOperandEvalHolder& operator=(const QoreOperandEvalHolder&) = delete;

private:
    QoreObject* weak_tref_obj = nullptr;

    //! evaluates the operand as ValueEvalOptimizedRefHolder::eval() does, and hands a temporary node to the
    //! innermost scope of the thread (QoreStatementTempScope::holdReceiver()); one call, so that an operand that holds
    //! no reference costs only a test of the value that it has at hand
    /** Always inlined with the constructor, in the header, so that whether every AST operator's operand evaluation is
        inlined does not depend on the size of the code around it in the library's single compilation unit (qore#7052
        callgrind rows; ProgramThreadCountContextHelper, qore#7009)
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE void evalOperand(const QoreValue& exp, bool snapshot) {
        if (!exp.needsEval()) {
            needs_deref = false;
            v = exp;
            return;
        }
        bool nd = true;
        if (snapshot) {
            qore_clear_weak_object_borrow();
        }
        v = exp.eval(nd, xsink);
        // a borrowed value given without a reference of its own gets one when a later operand can change it in
        // place or release it (qore#7722, qore#8997); a weak-borrowed object gets a weak tRef() rather than a strong
        // ref() so a weak reference holder never becomes the last strong reference holder
        if (snapshot && !nd && v.needsRef() && (!xsink || !*xsink)) {
            if (qore_last_weak_object_borrow_tls && v.isPointer()
                    && v.getInternalNode() == qore_last_weak_object_borrow_tls) [[unlikely]] {
                qore_last_weak_object_borrow_tls = nullptr;
                weak_tref_obj = const_cast<QoreObject*>(v.get<const QoreObject>());
                weak_tref_obj->tRef();
                needs_deref = false;
                return;
            }
            v.ref();
            // the reference is the snapshot's, not a temporary of the statement: the holder releases it when the
            // operator returns, after its later operands ran, as the other execution modes release the value
            // that they read; held by the statement, it would keep the value (and the objects in it) to the end
            // of the statement (in a functional operator, until the operand is evaluated again)
            needs_deref = true;
            return;
        }
        needs_deref = nd;
        // a value folded at parse time (no exception sink) is not a temporary of a statement
        if (nd && xsink && v.needsRef()) {
            QoreStatementTempScope::holdReceiver(exp, *this, xsink);
        }
    }
};

//! Pins a borrowed value held in a ValueOptionalRefHolder against later reassignment or destruction
/** A strong borrowed value (heap node or inline enum) gets an owned reference on the holder
    (ensureReferencedValue()); a weak-borrowed QoreObject* gets a weak tRef() released when this guard ends, so a
    weak reference is never upgraded to a strong reference (qore#8997).
*/
class QoreBorrowedValuePin {
public:
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE explicit QoreBorrowedValuePin(ValueOptionalRefHolder& h) {
        if (!h.isTemp() && h->needsRef()) {
            if (qore_last_weak_object_borrow_tls && h->isPointer()
                    && h->getInternalNode() == qore_last_weak_object_borrow_tls) [[unlikely]] {
                qore_last_weak_object_borrow_tls = nullptr;
                weak_tref_obj = const_cast<QoreObject*>(h->get<const QoreObject>());
                weak_tref_obj->tRef();
            } else {
                h.ensureReferencedValue();
            }
        }
    }

    DLLLOCAL QORE_INTERN_ALWAYS_INLINE ~QoreBorrowedValuePin() {
        if (weak_tref_obj) [[unlikely]] {
            weak_tref_obj->tDeref();
        }
    }

    QoreBorrowedValuePin(const QoreBorrowedValuePin&) = delete;
    QoreBorrowedValuePin& operator=(const QoreBorrowedValuePin&) = delete;

private:
    QoreObject* weak_tref_obj = nullptr;
};

//! returns true if the operand of a change to an lvalue is evaluated as a statement of its own
/** The temporaries created by such an operand are released before the change, so that they cannot keep a
    container that the change makes shared and copy it; an assignment to a variable changes no container, nor does
    a change to a variable whose value holds no reference, so their operands keep their temporaries until the end of
    the statement, as the other execution modes do (see QoreIRLowering::lowerMutationOperand())

    @param lvalue the lvalue changed
    @param assignment true for an assignment, false for a compound assignment, push or unshift
*/
DLLLOCAL inline bool qore_mutation_operand_has_own_scope(const QoreValue& lvalue, bool assignment) {
    if (lvalue.getType() != NT_VARREF) {
        return true;
    }
    if (assignment) {
        return false;
    }
    const QoreTypeInfo* type_info = lvalue.get<const VarRefNode>()->getTypeInfo();
    return !(QoreTypeInfo::isType(type_info, NT_BOOLEAN) || QoreTypeInfo::isType(type_info, NT_INT)
        || QoreTypeInfo::isType(type_info, NT_FLOAT) || QoreTypeInfo::isType(type_info, NT_CHAR)
        || QoreTypeInfo::isType(type_info, NT_NOTHING) || QoreTypeInfo::isType(type_info, NT_NULL));
}

//! True for a call's result and conditional temporaries that an argument can take a copy of.
DLLLOCAL bool qore_call_returns_argument_temp(const QoreValue& expr);

//! Returns true if evaluating an expression can create a temporary besides its value whose release can be observed
/** A value made by a call or a construction that the expression uses, and a value that can hold an object read from a
    variable that other code can change while the expression runs - a global, thread-local or closure-bound variable,
    a local that a closure uses or that a reference is taken of, a variable that holds a reference, a static class
    variable or a member of the current object - which the AST interpreter holds as a temporary, and the value of an
    assignment that the expression uses, which an operator that holds its operand (a cast) holds as a temporary
    (qore#8156): a functional operator evaluates such an expression for each element as a statement of its own
    (qore#6288).  The expression must have been initialized for parsing.
*/
DLLLOCAL bool qore_expr_may_create_observable_temp(const QoreValue& expr);

//! evaluates an expression, as a statement of its own if requested: its temporaries are released when it returns
class QoreScopedEvalHolder : public ValueEvalOptimizedRefHolder {
public:
    //! evaluates @p exp; if @p own_scope, the temporaries that it creates are released before this returns
    DLLLOCAL QoreScopedEvalHolder(const QoreValue& exp, bool own_scope, ExceptionSink* xsink)
            : ValueEvalOptimizedRefHolder(xsink) {
        if (own_scope) {
            QoreStatementTempScope temps(xsink);
            qore_clear_weak_object_borrow();
            eval(exp);
            // pin any borrowed value before ~QoreStatementTempScope() runs temporary destructors that could free it
            // or overwrite qore_last_weak_object_borrow_tls (qore#8997)
            pinBorrowed();
        } else {
            qore_clear_weak_object_borrow();
            eval(exp);
        }
    }

    DLLLOCAL ~QoreScopedEvalHolder() {
        if (weak_tref_obj) [[unlikely]] {
            weak_tref_obj->tDeref();
        }
    }

    //! Pins a borrowed value so later lvalue path resolution or mutation cannot free it (qore#8997)
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE void pinBorrowed() {
        if (!needs_deref && !weak_tref_obj && v.needsRef() && (!xsink || !*xsink)) {
            if (qore_last_weak_object_borrow_tls && v.isPointer()
                    && v.getInternalNode() == qore_last_weak_object_borrow_tls) [[unlikely]] {
                qore_last_weak_object_borrow_tls = nullptr;
                weak_tref_obj = const_cast<QoreObject*>(v.get<const QoreObject>());
                weak_tref_obj->tRef();
            } else {
                ensureReferencedValue();
            }
        }
    }

    QoreScopedEvalHolder(const QoreScopedEvalHolder&) = delete;
    QoreScopedEvalHolder& operator=(const QoreScopedEvalHolder&) = delete;

private:
    QoreObject* weak_tref_obj = nullptr;
};

//! evaluates the operand of a change to an lvalue, as a statement of its own where the other modes do
class QoreMutationOperandHolder : public QoreScopedEvalHolder {
public:
    //! evaluates @p exp, the operand of a change to @p lvalue; see qore_mutation_operand_has_own_scope()
    DLLLOCAL QoreMutationOperandHolder(const QoreValue& lvalue, const QoreValue& exp, bool assignment,
            ExceptionSink* xsink)
            : QoreScopedEvalHolder(exp, qore_mutation_operand_has_own_scope(lvalue, assignment), xsink) {
    }
};

//! evaluates a condition as a statement of its own
/** The value of the condition and the temporaries created by it are released before the code it selects runs, as
    in the other execution modes

    @return 0 if the condition was evaluated, -1 if an exception was raised
*/
template <bool StrictBoolean, typename... RcArgs>
DLLLOCAL int qore_eval_condition(const QoreValue& cond, bool& result, ExceptionSink* xsink, RcArgs&... rc) {
    QoreStatementTempScope temps(xsink);
    {
        ValueEvalRefHolder val(rc..., cond, xsink);
        if (*xsink) {
            return -1;
        }
        if constexpr (StrictBoolean) {
            result = LexicalSemanticPolicy::getAsBoolStrict(*val);
        } else {
            result = LexicalSemanticPolicy::getAsBoolDefault(*val);
        }
    }
    temps.release();
    return *xsink ? -1 : 0;
}

#endif
