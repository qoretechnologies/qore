/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    FunctionalOperatorInterface.h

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

#ifndef _QORE_INTERN_FUNCTIONALOPERATORINTERFACE_H

#define _QORE_INTERN_FUNCTIONALOPERATORINTERFACE_H

#include "qore/intern/AbstractIteratorHelper.h"
#include "qore/intern/FunctionalOperator.h"

#include "qore/intern/qore_thread_intern.h"

#include <cassert>
#include <type_traits>

//! Checks the limits of sandboxed code every 100 elements of an operator over a list or an iterator
/** The loops of map, select, foldl and foldr and the comparisons of a sort (qore#10192).  In a chain of operators, the
    one that takes the elements of the source counts them, whatever the others do with them.  Every other execution mode
    checks at the same elements (QoreIROpcode::CheckCancelEvery); see design/cooperative-cancellation.md
*/
class QoreElementCancelCheck {
public:
    //! @param taken the number of elements already taken before the first call of check()
    DLLLOCAL explicit QoreElementCancelCheck(unsigned taken = 0) : left(Interval + 1 - taken) {
        assert(taken <= Interval);
    }

    //! To be called before each element is taken: checks when 100 more elements have been taken since the last check
    /** @param operation the label of the operator in the exception

        @return true if an exception was raised for a limit or an interrupt (qore_check_element_limits())
    */
    DLLLOCAL bool check(ExceptionSink* xsink, const char* operation) {
        if (--left) [[likely]] {
            return false;
        }
        left = Interval;
        return qore_check_element_limits(xsink, operation);
    }

    //! the number of elements between two checks
    static constexpr unsigned Interval = 100;

private:
    unsigned left;
};

//! Runs code for the elements of a list, with the checks of QoreElementCancelCheck
/** For the native loops of the compiled forms of the operators, which run no Qore code for an element: the inner loop
    has no count of its own

    @param first the first index, which is the number of elements already taken
    @param size the size of the list
    @param operation the label of the operator in the exception
    @param body called with each index; if it returns a bool, then @ref true ends the loop, as it raised an exception

    @return true if an exception was raised: by the body or for a limit or an interrupt
*/
template <typename Body>
static QORE_INTERN_ALWAYS_INLINE bool qore_for_each_element(size_t first, size_t size, ExceptionSink* xsink,
        const char* operation, Body&& body) {
    constexpr size_t interval = QoreElementCancelCheck::Interval;
    for (size_t i = first; i < size;) {
        const size_t next = (i / interval + 1) * interval;
        const size_t end = next < size ? next : size;
        for (; i < end; ++i) {
            if constexpr (std::is_same_v<std::invoke_result_t<Body&, size_t>, bool>) {
                if (body(i)) {
                    return true;
                }
            } else {
                body(i);
            }
        }
        if (i == next && qore_check_element_limits(xsink, operation)) {
            return true;
        }
    }
    return false;
}

//! The labels of these checks, in every execution mode
static constexpr const char* QORE_MAP_CANCEL_OP = "map operator expression";
static constexpr const char* QORE_SELECT_CANCEL_OP = "select operator expression";
static constexpr const char* QORE_FOLD_CANCEL_OP = "fold operator expression";

class FunctionalOperatorInterface {
public:
    DLLLOCAL virtual ~FunctionalOperatorInterface() {
    }

    //! Arms a per-element sandbox limit check on this iterator (IR interpreter, qore#10249)
    /** @param op the operation label passed to qore_check_element_limits() (static lifetime)
        @param initial_left number of elements until the first check (> 0; 100 for map/select, 99 for fold after
        taking the first element, 100 + drop_limit for drop)
    */
    DLLLOCAL void setElementLimitCheck(const char* op, int64_t initial_left) {
        element_limit_op = op;
        element_limit_left = initial_left;
    }

    //! Returns true if a per-element sandbox limit check is armed on this iterator
    DLLLOCAL bool hasElementLimitCheck() const {
        return element_limit_op != nullptr;
    }

    // returns the next value, if done iterating, then done is returned as true and the return value is NOTHING
    /* @return if true then done iterating, in which case the return value must be NOTHING
    */
    DLLLOCAL bool getNext(ValueOptionalRefHolder& val, ExceptionSink* xsink);

    //! Advances the iterator and runs the armed per-element sandbox limit check, if any (IR interpreter, qore#10249)
    DLLLOCAL bool getNextForIR(ValueOptionalRefHolder& val, ExceptionSink* xsink);

    virtual bool getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink) = 0;

    DLLLOCAL virtual const QoreTypeInfo* getValueType() const {
        return getValueTypeImpl();
    }

    DLLLOCAL virtual const QoreTypeInfo* getValueTypeImpl() const = 0;

    DLLLOCAL static FunctionalOperatorInterface* getFunctionalIterator(
            FunctionalOperator::FunctionalValueType& value_type, QoreValue exp, bool fwd, const char* who,
            ExceptionSink* xsink);

    //! Returns an iterator for a value that the IR computed: as getFunctionalIterator() for an expression giving it
    /** A reference (ex: an element <tt>h.r</tt> holding <tt>\x</tt>) is iterated as a single value, as the
        reference that the expression gives in the AST interpreter, instead of being evaluated as an expression
    */
    DLLLOCAL static FunctionalOperatorInterface* getFunctionalIteratorForValue(
            FunctionalOperator::FunctionalValueType& value_type, QoreValue value, bool fwd, const char* who,
            ExceptionSink* xsink);

private:
    const char* element_limit_op = nullptr;
    int64_t element_limit_left = -1;
};

class QoreFunctionalListOperator : public FunctionalOperatorInterface, public ConstListIterator {
protected:
    bool fwd;
    ExceptionSink* xsink;

public:
    DLLLOCAL QoreFunctionalListOperator(bool f, QoreListNode* l, ExceptionSink* xs)
            : ConstListIterator(qore_weak_loop_list(l, xs)), fwd(f), xsink(xs) {
    }

    DLLLOCAL virtual ~QoreFunctionalListOperator() {
        const_cast<QoreListNode*>(getList())->deref(xsink);
    }

    DLLLOCAL virtual const QoreTypeInfo* getValueTypeImpl() const {
        return l->getValueTypeInfo();
    }

    DLLLOCAL virtual bool getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink);
};

class QoreFunctionalBufferOperator : public FunctionalOperatorInterface {
protected:
    QoreBufferNode* b;
    bool fwd;
    size_t pos = 0;
    ExceptionSink* xsink;

public:
    DLLLOCAL QoreFunctionalBufferOperator(bool f, QoreBufferNode* n_b, ExceptionSink* xs)
            : b(n_b), fwd(f), xsink(xs) {
        if (!fwd) {
            pos = b->size();
        }
    }

    DLLLOCAL virtual ~QoreFunctionalBufferOperator() {
        b->deref(xsink);
    }

    DLLLOCAL virtual const QoreTypeInfo* getValueTypeImpl() const {
        return b->getElementTypeInfo();
    }

    DLLLOCAL virtual bool getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink);
};

class QoreFunctionalSingleValueOperator : public FunctionalOperatorInterface {
protected:
    QoreValue v{};
    bool done = false;
    ExceptionSink* xsink;

public:
    DLLLOCAL QoreFunctionalSingleValueOperator(QoreValue n, ExceptionSink* xs) : v(n), xsink(xs) {
    }

    DLLLOCAL virtual ~QoreFunctionalSingleValueOperator() {
        v.discard(xsink);
    }

    DLLLOCAL virtual const QoreTypeInfo* getValueTypeImpl() const {
        return v.getTypeInfo();
    }

    DLLLOCAL virtual bool getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink);
};

class QoreFunctionalIteratorOperator : public FunctionalOperatorInterface {
protected:
    bool temp;
    AbstractIteratorHelper h;
    size_t index = 0;
    ExceptionSink* xsink;

public:
    DLLLOCAL QoreFunctionalIteratorOperator(bool t, AbstractIteratorHelper n_h, ExceptionSink* xs) : temp(t), h(n_h),
            xsink(xs) {
    }

    DLLLOCAL ~QoreFunctionalIteratorOperator() {
        if (temp)
            h.obj->deref(xsink);
    }

    DLLLOCAL virtual const QoreTypeInfo* getValueTypeImpl() const {
        const QoreTypeInfo* valueType = QoreTypeInfo::getAbstractIteratorElementType(h.obj->getInstantiatedTypeInfo());
        if (!valueType) {
            valueType = QoreTypeInfo::getAbstractIteratorElementType(h.obj->getClass()->getTypeInfo());
        }
        return valueType ? valueType : autoTypeInfo;
    }

    DLLLOCAL virtual bool getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink);
};

//! A functional iterator of a generic operator, whose value type has the type arguments of the call (issue #5988)
/** An operator in a generic callable that is iterated lazily (by select, take, a range...) gives the type of its
    values with its type parameters substituted, as when it is evaluated
*/
template <class B>
class QoreGenericValueTypeOperator : public B {
public:
    using B::B;

    // some functional iterators give their value type in getValueType() itself
    DLLLOCAL virtual const QoreTypeInfo* getValueType() const {
        return qore_substitute_type_params_if_needed(B::getValueType());
    }

    DLLLOCAL virtual const QoreTypeInfo* getValueTypeImpl() const {
        return qore_substitute_type_params_if_needed(B::getValueTypeImpl());
    }
};

//! The functional iterator class B of an operator, or its substituting variant for a generic operator
template <bool generic, class B>
using QoreFunctionalOperatorFor = std::conditional_t<generic, QoreGenericValueTypeOperator<B>, B>;

#endif
