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

#include <cstdint>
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

    //! returns true if the scope holds no temporaries: releasing it then runs no code
    DLLLOCAL bool empty() const {
        return !count;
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

    //! Before a short-circuit assignment, drop unobservable holds on the indexed receiver (#9234).
    DLLLOCAL static void releaseIndexReceiver(const QoreValue& left, const QoreValue& right, ExceptionSink* xsink);

    //! A container of plain values that no weak reference designates.
    DLLLOCAL static bool canReleaseIndexReceiver(const QoreValue& receiver);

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

    //! gives the innermost scope of the thread a weak reference of its own to an object read through a weak reference
    /** A variable that holds a weak reference, or a reference to one, gives the object borrowed
        (VarRefNode::evalImpl() and qore_local_reference_eval() tell it by the weak-borrow mark,
        qore_last_weak_object_borrow_tls, with qore_peek_weak_object_borrow()): a later part of
        the statement that assigns the variable another value - through a closure, if it is closure-bound, or through
        a reference to it - releases the weak reference, and with it the object if nothing else refers to it, while an
        earlier part of the statement still uses it.  The scope then holds a weak reference to the object
        (QoreObject::tRef()) until the statement ends: the object can be deleted as before (a weak reference does not
        keep it alive), but its memory stays valid, so a deleted object is used instead of freed memory (qore#8997).
        The scope holds the object itself, with no WeakReferenceNode, in an entry whose site key is marked as weak
        (weakSite()), so that the hold allocates no memory unless the entries must grow.

        The hold is made in the innermost scope of the thread, whatever code makes it: the IR interpreter and native
        code read through a reference with qore_local_reference_eval() as well, and, when they run under a statement
        of the AST interpreter (in tiered mode, or a function of theirs called by AST code), the hold goes into the
        scope of that statement and lasts until it ends; only a weak reference is kept, so this only delays the release
        of the object's memory.  Nothing is done if there is no scope (IR or native code that no AST statement runs).

        @param site the variable reference read, or the reference read through; a read again by the same site in the
        same scope, for a later element of a map, replaces what the site held before, which is released.  Two reads
        through the same reference in one statement have the same site (the reference), so the later read replaces
        the hold of the earlier one, whose object an operator that still uses it pins itself
        (QoreLeftOperandEvalHolder, QoreBorrowedValuePin)
        @param obj the object read
        @param xsink for exceptions raised by the destructor of a value replaced
    */
    DLLLOCAL static void holdWeakRead(const void* site, QoreObject* obj, ExceptionSink* xsink);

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
    //! a temporary held: the value, under the key of the site that created it
    /** The key is the site, or weakSite() of the site for an object held with a weak reference (holdWeakRead()), whose
        value is the QoreObject itself, which the scope has a weak reference to (QoreObject::tRef()); a site has one
        entry, whatever it holds
    */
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

    //! the bit of an entry's key that marks an object held with a weak reference (see weakSite())
    static constexpr uintptr_t WeakSiteBit = 2;

    //! returns the key of an entry that holds an object with a weak reference: @p site with WeakSiteBit set
    /** A site is the address of a node, or that address + 1 (QoreAssignmentOperatorNode), and a node is aligned to at
        least 4 bytes (see the static_assert in AbstractStatement.cpp), so the bit is clear in every site; the hold
        functions assert it
    */
    DLLLOCAL static const void* weakSite(const void* site) {
        return reinterpret_cast<const void*>(reinterpret_cast<uintptr_t>(site) | WeakSiteBit);
    }

    //! returns true if the entry of @p key holds an object with a weak reference (see weakSite())
    DLLLOCAL static bool isWeakSite(const void* key) {
        return reinterpret_cast<uintptr_t>(key) & WeakSiteBit;
    }

    //! returns the site of an entry's key, without the mark of a weak hold
    DLLLOCAL static const void* siteOf(const void* key) {
        return reinterpret_cast<const void*>(reinterpret_cast<uintptr_t>(key) & ~WeakSiteBit);
    }

    //! releases the weak reference of the object of a weak hold (QoreObject::tDeref()); runs no Qore code
    /** The object is a plain pointer (holdWeakRead()), read without the checks of QoreValue::get().  Out of line and
        cold, so that releaseIntern() and put() do not grow by the code of tDeref()
    */
    DLLLOCAL static void releaseWeak(const QoreValue& value);

    //! releases the temporaries held, if there are any (see release())
    DLLLOCAL void releaseIntern();

    //! returns the position of the entry of the site, whatever it holds, or count if there is none
    DLLLOCAL size_t find(const void* site);

    //! puts the value at the end of the entries under @p key (a site, or weakSite() of one); returns the value that
    //! the site held before, if any, which the caller releases
    /** If the site held an object weakly, put() releases the weak reference itself (releaseWeak(), which runs no Qore
        code) and returns no value, so that the callers release a replaced value as they did before weak holds
    */
    DLLLOCAL QoreValue put(const void* key, QoreValue value);

    DLLLOCAL QoreStatementTempScope(const QoreStatementTempScope&) = delete;
    DLLLOCAL QoreStatementTempScope& operator=(const QoreStatementTempScope&) = delete;
};

//! returns the object if @p v, a borrowed value read from a variable, is the object most recently weak-borrowed on
//! this thread; the mark is kept
/** Only a value of type NT_OBJECT can match (see qore_last_weak_object_borrow_tls in QoreLibIntern.h).  Only a node
    can be the mark, so the tag of the value is tested before the thread-local mark is loaded, and a read of any other
    value costs one compare; the type of the node is still tested, as the mark can be stale.  Used by the reads that
    hold a weak-borrowed object for the statement (QoreStatementTempScope::holdWeakRead()): VarRefNode::evalImpl() and
    qore_local_reference_eval()
*/
DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreObject* qore_peek_weak_object_borrow(const QoreValue& v) {
    if (v.isPlainPointer()) {
        const QoreObject* mark = qore_last_weak_object_borrow_tls;
        if (mark && v.getPtr() == mark && v.getPtr()->getType() == NT_OBJECT) [[unlikely]] {
            return const_cast<QoreObject*>(mark);
        }
    }
    return nullptr;
}

//! returns the object if @p v is the object most recently weak-borrowed on this thread, and consumes the mark
/** Only a value of type NT_OBJECT can match (see qore_last_weak_object_borrow_tls in QoreLibIntern.h); the caller
    pins the object returned with tRef(), so that a weak reference is not upgraded to a strong one (qore#8997).  A weak
    read gives the object as a plain pointer, so the value is compared by its tag and pointer, inline, before the type
    of the node is read; the type is still tested, as the mark can be stale
*/
DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreObject* qore_take_weak_object_borrow(const QoreValue& v) {
    const QoreObject* obj = qore_last_weak_object_borrow_tls;
    if (obj && v.isPlainPointer() && v.getPtr() == obj && v.getPtr()->getType() == NT_OBJECT) [[unlikely]] {
        qore_last_weak_object_borrow_tls = nullptr;
        return const_cast<QoreObject*>(obj);
    }
    return nullptr;
}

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
template <bool CanSnapshot>
class QoreOperandEvalHolderT : public ValueEvalOptimizedRefHolder {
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

        Always inlined: every operator of the AST evaluates its operands with it, and whether it is inlined must not
        depend on the size of the code around it in the library's single compilation unit (as for
        ProgramThreadCountContextHelper, qore#7009)
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreOperandEvalHolderT(const QoreValue& exp, ExceptionSink* xs)
            requires (!CanSnapshot) : ValueEvalOptimizedRefHolder(xs) {
        evalOperand(exp, false);
    }

    //! evaluates \a exp, the left operand of a binary operator, as the other constructor does
    /** @param exp the operand, which must outlive the holder (the operand of an operator node)
        @param xs the exception sink of the evaluation; null when an operator is folded at parse time (keys), when
        nothing is held
        @param snapshot true if a later operand of the operator can change or release the value: any heap node value
        that the operand gives without a reference of its own (borrowed from a variable, directly or through ??, ?*,
        ?: or a cast) then gets one, which the holder keeps while the operator runs and releases when it returns (it
        is not a temporary of the statement), so that a later change copies a mutable value first and a later
        reassignment or removal cannot free the value while the operator still uses it, as in the other execution
        modes (qore#7722, qore#8997); a weak-borrowed object is pinned with tRef(), so that it is not upgraded to a
        strong reference
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreOperandEvalHolderT(const QoreValue& exp, ExceptionSink* xs,
            bool snapshot) requires CanSnapshot : ValueEvalOptimizedRefHolder(xs) {
        evalOperand(exp, snapshot);
    }

    DLLLOCAL QORE_INTERN_ALWAYS_INLINE ~QoreOperandEvalHolderT() {
        if constexpr (CanSnapshot) {
            if (weak_tref_obj) [[unlikely]] {
                weak_tref_obj->tDeref();
            }
        }
    }

    QoreOperandEvalHolderT(const QoreOperandEvalHolderT&) = delete;
    QoreOperandEvalHolderT& operator=(const QoreOperandEvalHolderT&) = delete;

private:
    struct NoWeakPin {};
    //! a weak-borrowed object pinned with tRef(); only a holder that can snapshot its value has it, so that the
    //! other operands cost nothing more (qore#8997)
    [[no_unique_address]] std::conditional_t<CanSnapshot, QoreObject*, NoWeakPin> weak_tref_obj{};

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
        v = exp.eval(nd, xsink);
        if constexpr (CanSnapshot) {
            // a borrowed value given without a reference of its own gets one when a later operand can change it in
            // place or release it (qore#7722, qore#8997); a weak-borrowed object gets a weak tRef() rather than a
            // strong ref() so a weak reference holder never becomes the last strong reference holder
            if (snapshot && !nd && v.needsRef()) {
                if ((weak_tref_obj = qore_take_weak_object_borrow(v))) [[unlikely]] {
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
        }
        needs_deref = nd;
        // a value folded at parse time (no exception sink) is not a temporary of a statement
        if (nd && xsink && v.needsRef()) {
            QoreStatementTempScope::holdReceiver(exp, *this, xsink);
        }
    }
};

//! evaluates an operand of an operator (see QoreOperandEvalHolderT)
using QoreOperandEvalHolder = QoreOperandEvalHolderT<false>;
//! evaluates the left operand of a binary operator, whose value is snapshot if a later operand can change or release
//! it (see QoreBinaryOperatorNode::snapshotLeft())
using QoreLeftOperandEvalHolder = QoreOperandEvalHolderT<true>;

//! Pins a borrowed value held in a ValueOptionalRefHolder against later reassignment or destruction
/** A strong borrowed value (heap node or inline enum) gets an owned reference on the holder
    (ensureReferencedValue()); a weak-borrowed QoreObject* gets a weak tRef() released when this guard ends, so a
    weak reference is never upgraded to a strong reference (qore#8997).
*/
class QoreBorrowedValuePin {
public:
    //! pins the value of @p h if it is borrowed and @p pin is true
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE explicit QoreBorrowedValuePin(ValueOptionalRefHolder& h, bool pin = true) {
        if (pin && !h.isTemp() && h->needsRef()) {
            if ((weak_tref_obj = qore_take_weak_object_borrow(*h))) [[unlikely]] {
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
    /** The pin of a borrowed value (qore#8997) is out of line (pinBorrowed()), so that the constructor costs what it
        did before it when nothing is pinned

        @param exp the expression
        @param own_scope true if the expression is evaluated as a statement of its own
        @param xsink the exception sink
        @param pin_lvalue if not null, the lvalue changed with the value after it is resolved: if it is not a variable,
        its path keys are evaluated after the expression, and a borrowed value is pinned (see evalOwnScope())
    */
    DLLLOCAL QoreScopedEvalHolder(const QoreValue& exp, bool own_scope, ExceptionSink* xsink,
            const QoreValue* pin_lvalue = nullptr) : ValueEvalOptimizedRefHolder(xsink) {
        if (own_scope) {
            evalOwnScope(exp, pin_lvalue);
        } else {
            eval(exp);
        }
    }

    DLLLOCAL QORE_INTERN_ALWAYS_INLINE ~QoreScopedEvalHolder() {
        if (weak_tref_obj) [[unlikely]] {
            weak_tref_obj->tDeref();
        }
    }

    QoreScopedEvalHolder(const QoreScopedEvalHolder&) = delete;
    QoreScopedEvalHolder& operator=(const QoreScopedEvalHolder&) = delete;

private:
    //! a weak-borrowed object pinned with tRef(), released by the destructor
    QoreObject* weak_tref_obj = nullptr;

    //! evaluates @p exp as a statement of its own: its temporaries are released before this returns
    /** A borrowed value is pinned (qore#8997) before the temporaries are released, if there are any, as their
        destructors can free it (by reassigning the variable that it was read from), and if @p pin_lvalue is an lvalue
        that is not a variable, whose path keys, evaluated after the value, can free it; a weak-borrowed object is
        pinned with tRef(), so that it is not upgraded to a strong reference
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE void evalOwnScope(const QoreValue& exp, const QoreValue* pin_lvalue) {
        QoreStatementTempScope temps(xsink);
        eval(exp);
        // pinned if the scope holds temporaries, or if the lvalue is not a variable (a variable has no path keys)
        if (!needs_deref && v.needsRef()
                && (!temps.empty() || (pin_lvalue && pin_lvalue->getType() != NT_VARREF))) [[unlikely]] {
            pinBorrowed();
        }
    }

    //! pins the borrowed value, unless an exception was raised
    DLLLOCAL void pinBorrowed();
};

//! evaluates the operand of a change to an lvalue, as a statement of its own where the other modes do
class QoreMutationOperandHolder : public QoreScopedEvalHolder {
public:
    //! evaluates @p exp, the operand of a change to @p lvalue; see qore_mutation_operand_has_own_scope()
    /** @param pin_for_path true for an operator that uses the value after the path of @p lvalue was evaluated, which
        can free a borrowed value (qore#8997)
    */
    DLLLOCAL QoreMutationOperandHolder(const QoreValue& lvalue, const QoreValue& exp, bool assignment,
            ExceptionSink* xsink, bool pin_for_path = false)
            : QoreScopedEvalHolder(exp, qore_mutation_operand_has_own_scope(lvalue, assignment), xsink,
                pin_for_path ? &lvalue : nullptr) {
        // for a compound assignment to a variable whose type holds no reference (ex: int, float, bool), the operand
        // is evaluated in the enclosing statement's temp scope, so its own temporary value is held until the end of
        // the statement, as the operands of binary operators are (QoreOperandEvalHolder) and as the other execution
        // modes hold it (qore#10035); scalar operands have needs_deref == false and skip this check
        if (!assignment && needs_deref && xsink && v.needsRef()
                && !qore_mutation_operand_has_own_scope(lvalue, false) && !*xsink) [[unlikely]] {
            QoreStatementTempScope::holdReceiver(exp, *this, xsink);
        }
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
