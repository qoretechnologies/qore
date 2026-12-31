/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreListNodeEvalOptionalRefHolder.h

    Qore Programming Language

    Copyright (C) 2003 - 2024 Qore Technologies, s.r.o.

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

#ifndef _QORE_QORELISTNODEEVALOPTIONALREFHOLDER_H

#define _QORE_QORELISTNODEEVALOPTIONALREFHOLDER_H

class QoreListEntryEdit;

//! For use on the stack only: manages result of the optional evaluation of a QoreListNode
class QoreListNodeEvalOptionalRefHolder {
public:
    //! initializes an empty object and saves the ExceptionSink object
    DLLLOCAL QoreListNodeEvalOptionalRefHolder(ExceptionSink* n_xsink) : val(nullptr), xsink(n_xsink),
            needs_deref(false), tmp_source(false) {
    }

    //! performs an optional evaluation of the list (sets the dereference flag)
    DLLLOCAL QoreListNodeEvalOptionalRefHolder(const QoreListNode* exp, ExceptionSink* n_xsink) : xsink(n_xsink),
            tmp_source(false) {
        evalIntern(exp);
    }

    //! clears the object (dereferences the old object if necessary)
    DLLLOCAL ~QoreListNodeEvalOptionalRefHolder() {
        discardIntern();
    }

    //! clears the object (dereferences the old object if necessary)
    DLLLOCAL void discard() {
        discardIntern();
        needs_deref = false;
        tmp_source = false;
        val = nullptr;
    }

    //! assigns a new value by executing the given list and dereference flag to this object, dereferences the old object if necessary
    DLLLOCAL void assignEval(const QoreListNode* exp) {
        discardIntern();
        evalIntern(exp);
    }

    //! assigns a new value by executing the given list and dereference flag to this object, dereferences the old object if necessary
    /** Always inline: it is called on the per-call path of a call with temporary arguments, through the
        CodeEvaluationHelper constructor, which a single-compilation-unit release build inlines into
        QoreFunction::evalFunctionTmpArgs(), QoreFunction::evalDynamicTmpArgs() and
        UserClosureFunction::evalForeignClosure() (since 68dae75a05, which keeps their stack frames within their
        budgets); GCC then calls it out of line there
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE void assignEval(QoreListNode* exp) {
        discardIntern();
        evalIntern(exp);
    }

    //! assigns a new value and dereference flag to this object, dereferences the old object if necessary
    DLLLOCAL void assign(bool n_needs_deref, QoreListNode* n_val) {
        discardIntern();
        needs_deref = n_needs_deref;
        tmp_source = false;
        val = n_val;
    }

    //! returns true if the object contains a temporary (evaluated) value that needs a dereference
    DLLLOCAL bool needsDeref() const {
        return needs_deref;
    }

    //! returns a referenced value - the caller will own the reference
    /**
        The list is referenced if necessary (if it was a temporary value)
        @return the list value, where the caller will own the reference count
    */
    DLLLOCAL QoreListNode* getReferencedValue() {
        if (tmp_source) {
            // the list is shared from now on, so the holder no longer edits it in place
            tmp_source = false;
            val->ref();
            return val;
        }
        if (needs_deref) {
            needs_deref = false;
        }
        else if (val) {
            val->ref();
        }
        return val;
    }

    //! will create a unique list so the list can be edited
    DLLLOCAL void edit() {
        editIntern();
    }

    //! releases the values of the temporary list given to the holder (see tmp_source), unless it is \a keep
    /** For a list made from its values, which holds references of its own (the arguments of a named call bound to the
        parameters), so that the list made holds their last references, which the parameters take over, as they take
        over the values of the temporary list of a call with positional arguments (issues #5958, #6486)
    */
    DLLLOCAL void releaseTmpSourceValues(const QoreListNode* keep);

    DLLLOCAL QoreListEntryEdit editEntry(size_t index);

    DLLLOCAL size_t size() const {
        return val ? val->size() : 0;
    }

    //! returns true if the value being managed can be edited/updated
    /** A unique reference count alone is NOT sufficient — that uniqueness may belong
        to the original owner (e.g. an AOT-deserialized ScopedObjectCallNode's args
        list that this holder is borrowing via `value=true` evalList).  Editing in
        that case destructively consumes the owner's args; subsequent re-evaluations
        of the same expression see NOTHING entries.  Require `needs_deref` to confirm
        the holder owns its own reference before allowing destructive edits.

        A reference of its own is not sufficient either: the list can be shared with
        another holder, such as the caller of a sandbox capability, whose converted
        arguments are the caller's list if no argument had to be converted (see
        QoreCallArgumentRecord); taking its values would empty the caller's list
        (qore#10376).

        The answer true stays true until the holder gives the list away, as no other
        code has a reference to take another one from.  The answer false can become
        true at any time, if another thread releases the list: the values are then
        referenced, or the list copied, without need. */
    DLLLOCAL bool canEdit() const {
        return !val || tmp_source || (needs_deref && val->is_unique());
    }

    //! returns a pointer to the QoreListNode object being managed
    /**
        if you need a referenced value, use getReferencedValue()
        @return a pointer to the QoreListNode object being managed (or 0 if none)
    */
    DLLLOCAL const QoreListNode* operator->() const { return val; }

    DLLLOCAL QoreListNode* operator->() { return val; }

    //! returns a pointer to the QoreListNode object being managed
    DLLLOCAL const QoreListNode* operator*() const { return val; }

    DLLLOCAL QoreListNode* operator*() { return val; }

    //! returns true if a QoreListNode object pointer is being managed, false if the pointer is 0
    DLLLOCAL operator bool() const { return val != 0; }

private:
    QoreListNode* val;
    ExceptionSink* xsink;
    bool needs_deref;
    //! true if val is the temporary list given to the holder (see evalIntern(QoreListNode*)): the caller owns its
    //! reference and releases it, and the holder can take its values over and edit it in place
    bool tmp_source;

    DLLLOCAL void discardIntern() {
        if (needs_deref && val) {
            val->deref(xsink);
        }
    }

    DLLLOCAL void evalIntern(const QoreListNode* exp) {
        tmp_source = false;
        if (exp) {
            val = exp->evalList(needs_deref, xsink);
            if (!needs_deref) {
                takeOffered();
            }
            //printd(0, "QoreListNodeEvalOptionalRefHolder::evalIntern() this: %p exp: %p '%s' (%d) val: %p '%s' "
            //    "(%d)\n", this, exp, exp ? get_full_type_name(exp) : "n/a", exp->size(), val,
            //    val ? get_full_type_name(val) : "n/a", val ? val->size() : 0);
        } else {
            val = nullptr;
            needs_deref = false;
        }
    }

    DLLLOCAL void evalIntern(QoreListNode* exp);

    //! makes the evaluated list given to the holder its temporary list if its owner offers its values to the first call
    //! that takes them (see QoreCallArgsOffer)
    DLLLOCAL void takeOffered();

    //! evalIntern() for the arguments of a named call bound at parse time, which have parameter positions
    DLLLOCAL QORE_INTERN_NOINLINE void evalInternMapped(QoreListNode* exp);

    DLLLOCAL void editIntern() {
        if (!val) {
            val = new QoreListNode(autoTypeInfo);
            needs_deref = true;
        } else if (tmp_source) {
            // the temporary list given to the holder is edited in place
            return;
        } else if (!needs_deref || !val->is_unique()) {
            // the copy is made first: if it fails (std::bad_alloc), the holder still has the list and its reference
            QoreListNode* old = needs_deref ? val : nullptr;
            val = val->copy();
            needs_deref = true;
            // the holder's reference to the shared list is released when the holder has the copy, as the last
            // reference can be released here if another thread released the others meanwhile, which can run
            // destructors (qore#10376)
            if (old) {
                old->deref(xsink);
            }
        }
    }

    DLLLOCAL QoreListNodeEvalOptionalRefHolder(const QoreListNodeEvalOptionalRefHolder&) = delete;
    DLLLOCAL QoreListNodeEvalOptionalRefHolder& operator=(const QoreListNodeEvalOptionalRefHolder&) = delete;
    DLLLOCAL void *operator new(size_t) = delete;
};

//! Offers the values of evaluated arguments to the call that is made with them (qore#9709)
/** For code that evaluates the arguments of a call before it makes the call with them as a constant list: without the
    offer, the evaluated list would hold the values until the call returns.  The call takes them over as if it had
    evaluated the arguments itself, so that a write to a parameter releases the argument at once (issue #5958).  Only
    the first holder that evaluates the list takes them, and only while no other code has a reference to the list.  The
    offer ends with this object, which must be destroyed before the holder of the list
*/
class QoreCallArgsOffer {
public:
    DLLLOCAL explicit QoreCallArgsOffer(QoreListNodeEvalOptionalRefHolder& args);

    //! offers the values of a list of evaluated arguments that only the calling code holds
    /** @param args the list, or nullptr for no arguments; the caller keeps its reference until the offer has ended;
        nothing is offered if other code has a reference to it
    */
    DLLLOCAL explicit QoreCallArgsOffer(QoreListNode* args);
    DLLLOCAL ~QoreCallArgsOffer();

    //! ends an offer before the list is given to native code, which can read it after a call that it makes with it
    /** @param args the list of arguments, or nullptr
    */
    DLLLOCAL static void withdraw(const QoreListNode* args);

    QoreCallArgsOffer(const QoreCallArgsOffer&) = delete;
    QoreCallArgsOffer& operator=(const QoreCallArgsOffer&) = delete;

private:
    //! the list whose values are offered, or nullptr if the holder has none of its own
    QoreListNode* list;
};

#endif
