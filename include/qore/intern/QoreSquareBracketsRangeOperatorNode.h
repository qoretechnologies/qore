/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreSquareBracketsRangeOperatorNode.h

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

#ifndef _QORE_QORESQUAREBRACKETSRANGEOPERATORNODE_H
#define _QORE_QORESQUAREBRACKETSRANGEOPERATORNODE_H

#include "qore/intern/RangeIterator.h"
#include "qore/intern/FunctionalOperator.h"
#include "qore/intern/FunctionalOperatorInterface.h"

class RuntimeConfig;

class QoreSquareBracketsRangeOperatorNode final : public QoreNOperatorNodeBase<3>, public FunctionalOperator {
public:
    DLLLOCAL QoreSquareBracketsRangeOperatorNode(const QoreProgramLocation* loc, QoreValue p0, QoreValue p1,
            QoreValue p2)
            : QoreNOperatorNodeBase<3>(loc, p0, p1, p2) {
    }

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const override {
        return typeInfo;
    }

    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const override;
    DLLLOCAL virtual int getAsString(QoreString& str, int foff, ExceptionSink* xsink) const override;

    DLLLOCAL virtual const char* getTypeName() const override {
        return op_str.getBuffer();
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink* xsink) const override {
        ValueHolder n_e0(copy_value_and_resolve_lvar_refs(e[0], xsink), xsink);
        if (*xsink)
            return 0;
        ValueHolder n_e1(copy_value_and_resolve_lvar_refs_not_lvalue(e[1], xsink), xsink);
        if (*xsink)
            return 0;
        ValueHolder n_e2(copy_value_and_resolve_lvar_refs_not_lvalue(e[2], xsink), xsink);
        if (*xsink)
            return 0;
        QoreSquareBracketsRangeOperatorNode* rv = new QoreSquareBracketsRangeOperatorNode(loc, n_e0.release(),
            n_e1.release(), n_e2.release());
        rv->negative_offsets = negative_offsets;
        return rv;
    }

    DLLLOCAL static bool getEffectiveRange(const QoreValue& seq, int64& start, int64& stop, int64& seq_size,
            const QoreValue& start_index, const QoreValue& stop_index, bool broken_list_range,
            bool negative_offsets, ExceptionSink* xsink);

    //! Returns true if \a source, the source of a functional operator, is a slice
    /** The operator iterates the elements of such a slice, also of a buffer, while a buffer that any other expression
        gives, such as a variable that holds a slice, is one value for map and select; the declared type of select
        (QoreSelectOperatorNode::parseInitImpl()) and the compiled loops (QoreIRLowering::createValueIterator()) decide
        this in the same way
    */
    DLLLOCAL static bool isSlice(const QoreValue& source) {
        return dynamic_cast<const QoreSquareBracketsRangeOperatorNode*>(source.getInternalNode());
    }

    //! Returns true if \a source, which has the type \a ti, is a slice that can be one of a buffer
    /** Map and select iterate its elements, while any other buffer is a single value
    */
    DLLLOCAL static bool isBufferSlice(const QoreValue& source, const QoreTypeInfo* ti) {
        return isSlice(source) && (!QoreTypeInfo::hasType(ti) || QoreTypeInfo::returnsTypeParameter(ti)
            || QoreTypeInfo::parseReturns(ti, NT_BUFFER) != QTI_NOT_EQUAL);
    }

    //! Returns the iterator of the slice of the evaluated sequence \a seq with the evaluated indices
    /** As the AST interpreter iterates the operator (getFunctionalIteratorImpl()): a list or a binary is iterated
        lazily by an iterator that keeps the sequence, unless the range is empty; the slice of any other sequence is
        made first.  A slice of a buffer is iterated like one of a list, also if it is empty: it has no elements then.
        The IR tiers create the iterator of a foreach statement with it (QoreIROpcode::IteratorCreateSource).

        @param seq the sequence; an iterator that keeps it takes it from the holder, with its reference if it is a
        temporary
        @param negative_offsets true if the code has negative offsets (PO_NEGATIVE_OFFSETS)
    */
    DLLLOCAL static FunctionalOperatorInterface* getSliceIterator(ValueEvalRefHolder& seq, const QoreValue start_index,
            const QoreValue stop_index, bool negative_offsets, FunctionalValueType& value_type, ExceptionSink* xsink,
            LexicalSemanticPolicy semantic_policy = {});

protected:
    const QoreTypeInfo* typeInfo = nullptr;
    //! true if the code of the operator has negative offsets (PO_NEGATIVE_OFFSETS)
    /** Set from the options of the source when it is parsed, as for QoreSquareBracketsOperatorNode: the options of the
        code that runs can be another source's, as for the default value of a parameter (qore#10053).  A node that is
        not parsed is made by the IR interpreter or for AOT code, which have negative offsets always (see
        qore_compiled_code_negative_offsets())
    */
    bool negative_offsets = true;

    DLLLOCAL static QoreString& op_str;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override;
    DLLLOCAL virtual QoreValue evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const override;

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) override;

    DLLLOCAL static QoreValue doSquareBrackets(QoreValue v0, QoreValue v1, QoreValue v2, ExceptionSink* xsink);

    //! A selected value is the result of the operator; see FunctionalOperator::singleIsResult()
    DLLLOCAL virtual bool singleIsResult() const override {
        return true;
    }

    //! The operator that takes the elements counts them; see FunctionalOperator::countsElements()
    DLLLOCAL virtual bool countsElements() const override {
        return false;
    }

    DLLLOCAL virtual FunctionalOperatorInterface* getFunctionalIteratorImpl(FunctionalValueType& value_type,
            ExceptionSink* xsink) const override;
    DLLLOCAL FunctionalOperatorInterface* getFunctionalIteratorImpl(RuntimeConfig& rc, FunctionalValueType& value_type,
            ExceptionSink* xsink) const;

    DLLLOCAL bool getEffectiveRange(const QoreValue& seq, int64& start, int64& stop, int64& seq_size,
            bool broken_list_range, bool negative_offsets, ExceptionSink* xsink) const;

    //! gives a sequence borrowed from a variable a reference of its own if the indexes need evaluation
    DLLLOCAL void holdBorrowedSequence(ValueEvalRefHolder& seq) const;

    //! Returns the value of the expression from its evaluated operands: the sequence, and the start and the end
    DLLLOCAL static QoreValue slice(const QoreValue& seq, const QoreValue& start_index, const QoreValue& stop_index,
        bool broken_list_range, bool negative_offsets, ExceptionSink* xsink);

    //! slice() of the value that the reference \a seq names (qore#6662)
    DLLLOCAL static QORE_INTERN_NOINLINE QORE_INTERN_COLD QoreValue sliceThroughReference(const QoreValue& seq,
            const QoreValue& start_index, const QoreValue& stop_index, bool broken_list_range, bool negative_offsets,
            ExceptionSink* xsink);
};

class QoreFunctionalSquareBracketsRangeOperator : public FunctionalOperatorInterface, public RangeIterator {
protected:
    ValueOptionalRefHolder seq;
    int64 start;
    int64 stop;
    //! true if the range of a list reaches outside of it with %broken-list-range, giving NOTHING elements (qore#5757)
    bool or_nothing;

public:
    //! the slice of the elements from \a begin to \a end, both included, in either direction
    DLLLOCAL QoreFunctionalSquareBracketsRangeOperator(ValueEvalRefHolder& old_seq, int64 begin, int64 end,
            ExceptionSink* xsink, bool or_nothing = false)
            : RangeIterator(begin, end, 1, &Nothing, true, xsink), seq(*old_seq, old_seq.isTemp(), xsink), start(begin),
            stop(end), or_nothing(or_nothing) {
        old_seq.clearTemp();
    }

    DLLLOCAL virtual ~QoreFunctionalSquareBracketsRangeOperator() {}

    DLLLOCAL virtual bool getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink) override;

    DLLLOCAL virtual const QoreTypeInfo* getValueTypeImpl() const override {
        switch (seq->getType()) {
            case NT_LIST: {
                const QoreTypeInfo* ti = seq->get<const QoreListNode>()->getValueTypeInfo();
                return or_nothing ? get_or_nothing_type_check(ti) : ti;
            }
            case NT_STRING:
                return stringTypeInfo;
            case NT_BINARY:
                return binaryTypeInfo;
            case NT_BUFFER:
                return seq->get<const QoreBufferNode>()->getElementTypeInfo();
        }
        return nothingTypeInfo;
    }
};

#endif  // _QORE_QORESQUAREBRACKETSRANGEOPERATORNODE_H
