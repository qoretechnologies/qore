/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreRangeOperatorNode.h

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

#ifndef _QORE_QORERANGEOPERATORNODE_H
#define _QORE_QORERANGEOPERATORNODE_H

#include "qore/intern/RangeIterator.h"
#include "qore/intern/FunctionalOperator.h"
#include "qore/intern/FunctionalOperatorInterface.h"

class RuntimeConfig;

class QoreRangeOperatorNode : public QoreIntBinaryOperatorNode, public FunctionalOperator {
OP_COMMON
protected:
    const QoreTypeInfo* typeInfo = nullptr;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override;
    DLLLOCAL virtual QoreValue evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const override;

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) override;

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const override {
        return typeInfo;
    }

    //! The operator that takes the elements counts them; see FunctionalOperator::countsElements()
    DLLLOCAL virtual bool countsElements() const override {
        return false;
    }

    DLLLOCAL virtual FunctionalOperatorInterface* getFunctionalIteratorImpl(FunctionalValueType& value_type,
            ExceptionSink* xsink) const override;
    DLLLOCAL FunctionalOperatorInterface* getFunctionalIteratorImpl(RuntimeConfig& rc, FunctionalValueType& value_type,
            ExceptionSink* xsink) const;

public:
    DLLLOCAL QoreRangeOperatorNode(const QoreProgramLocation* loc, QoreValue left, QoreValue right)
        : QoreIntBinaryOperatorNode(loc, left, right) {
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink* xsink) const override {
        return copyBackgroundExplicit<QoreRangeOperatorNode>(xsink);
    }
};

class QoreFunctionalRangeOperator : public FunctionalOperatorInterface, public RangeIterator {
protected:
    ExceptionSink* xsink;
    //! the distance between the ends; computed as unsigned, where an overflow is defined (qore#8330)
    uint64_t span;

public:
    //! the range from \a start to \a stop, both included, in either direction
    DLLLOCAL QoreFunctionalRangeOperator(int64 start, int64 stop, ExceptionSink* xs)
        : RangeIterator(start, stop, 1, &Nothing, true, xs), xsink(xs), span(start < stop
            ? static_cast<uint64_t>(stop) - static_cast<uint64_t>(start)
            : static_cast<uint64_t>(start) - static_cast<uint64_t>(stop)) {
    }

    //! the number of elements, SIZE_MAX if it does not fit in a size_t
    DLLLOCAL size_t getElementCount() const {
        return span >= SIZE_MAX ? SIZE_MAX : static_cast<size_t>(span) + 1;
    }

    DLLLOCAL virtual ~QoreFunctionalRangeOperator() {
    }

    DLLLOCAL virtual bool getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink) override;

    DLLLOCAL virtual const QoreTypeInfo* getValueTypeImpl() const override {
        return getElementType();
    }
};

#endif
