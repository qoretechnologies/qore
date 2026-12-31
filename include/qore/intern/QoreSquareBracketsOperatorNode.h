/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreSquareBracketsOperatorNode.h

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

#ifndef _QORE_QORESQUAREBRACKETSOPERATORNODE_H
#define _QORE_QORESQUAREBRACKETSOPERATORNODE_H


#include <atomic>
class QoreSquareBracketsOperatorNode final : public QoreBinaryOperatorNode<>, public FunctionalOperator {
OP_COMMON
public:
    //! the keys of the lvalue path that ends with this step, if they are evaluated before it is resolved
    /** computed from the path the first time that it is resolved (LValueHelper::evalPathKeys(), qore#5753) */
    mutable QoreLValuePathKeyCache lvalue_path_keys;

    DLLLOCAL QoreSquareBracketsOperatorNode(const QoreProgramLocation* loc, QoreValue left, QoreValue right)
            : QoreBinaryOperatorNode<>(loc, left, right) {
    }

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const override {
        return typeInfo;
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink *xsink) const override;

    DLLLOCAL static bool normalizeIndex(int64& offset, int64 size, bool negative_offsets);

    DLLLOCAL static QoreValue doSquareBracketsListRange(const QoreValue l, const QoreParseListNode* pln,
            bool string_index_char, bool negative_offsets, bool broken_list_range, ExceptionSink* xsink);

    //! Checks the limits of the sandbox before the next of many characters is selected from a string
    /** Each character is found by a walk from the start of the string, so many of them, or a few far from the start,
        take as long as many containers.

        @param offset the index of the character
        @param count the number of characters selected before this one
        @param size the size of the string in bytes
        @param xsink an exception is raised here if a limit is reached

        @return true if an exception was raised
    */
    DLLLOCAL static bool checkStringIndexLimits(int64 offset, size_t count, size_t size, ExceptionSink* xsink) {
        // an offset from the end is negative, and the whole string is walked for it
        return (static_cast<uint64_t>(offset) >= 4096 || count % 1000 == 999)
            && checkStringIndexLimitsIntern(offset, size, xsink);
    }

    //! the check of checkStringIndexLimits(), out of line
    DLLLOCAL static bool checkStringIndexLimitsIntern(int64 offset, size_t size, ExceptionSink* xsink);

    DLLLOCAL static QoreValue doSquareBrackets(const QoreValue l, const QoreValue r, bool list_ok,
            bool string_index_char, bool negative_offsets, ExceptionSink* xsink);

    //! Returns the iterator of the evaluated sequence \a lhs with the evaluated selectors \a rhs (no range)
    /** As the AST interpreter iterates the operator (getFunctionalIteratorImpl()): a list with a list of indices is
        iterated lazily by an iterator that keeps both, which it takes from the holders (with their references if they
        are temporaries, or with references of its own); any other value is made first.  The IR tiers create the
        iterator of a foreach statement with it (QoreIROpcode::IteratorCreateSource).
    */
    DLLLOCAL static FunctionalOperatorInterface* getIndexesIterator(ValueEvalRefHolder& lhs, ValueEvalRefHolder& rhs,
            bool string_index_char, bool negative_offsets, FunctionalValueType& value_type, ExceptionSink* xsink);

    //! Returns the iterator of the value \a res of the operator, which it takes: nullptr for NOTHING
    DLLLOCAL static FunctionalOperatorInterface* getResultIterator(ValueHolder& res, FunctionalValueType& value_type,
            ExceptionSink* xsink);

    //! Returns true if the RHS is a list with a range (e.g., list[1..3])
    DLLLOCAL bool hasRhsListRange() const {
        return rhs_list_range;
    }

    //! Returns true if the offset operand is a list at parse time, so the expression is a slice (a list, not an element)
    DLLLOCAL bool isSlice() const {
        return slice;
    }

    DLLLOCAL bool hasStringIndexChar() const {
        return string_index_char;
    }

    DLLLOCAL bool hasNegativeOffsets() const {
        return negative_offsets;
    }

    //! Returns the value of the operator for the evaluated operands \a l and \a r, as evalImpl() gives it
    /** For an operator without an offset list with a range, in the Program \a pgm (which plugins are dispatched
        from), with the operator's string_index_char and negative_offsets.  The source of a weak assignment whose path
        an lvalue cannot take reads the rest of the path with it (qore#7351).
    */
    DLLLOCAL static QoreValue evalOnValues(QoreProgram* pgm, const QoreValue l, const QoreValue r,
            bool string_index_char, bool negative_offsets, ExceptionSink* xsink);

    //! sets what parseInit() sets for %modern code, for an operator of compiled code
    /** For an operator that a reader of compiled code (AOT) creates, whose parseInit() is not called (qore#6294):
        compiled code is %modern (negative offsets, string index characters), and an offset list with a range is a
        list of ranges, as parseCheckValueTypes() finds
    */
    DLLLOCAL void setCompiledCodeOptions();

    //! sets the options that parseInit() set for \a op
    /** For a step of the path of a reference: it has the evaluated operands of \a op, and names the same element (see
        ParseReferenceNode)
    */
    DLLLOCAL void setPathOptions(const QoreSquareBracketsOperatorNode& op) {
        string_index_char = op.string_index_char;
        negative_offsets = op.negative_offsets;
    }

protected:
    const QoreTypeInfo* typeInfo = nullptr;
    // is the RHS a list with a range?
    bool rhs_list_range = false;
    // does the index need evaluation (set at parse time; qore#6204)?
    bool right_needs_eval = true;
    // is the offset operand a list at parse time?
    bool slice = false;
    bool string_index_char = true;
    bool negative_offsets = false;

    DLLLOCAL int parseCheckValueTypes(const QoreParseListNode* pln);
    DLLLOCAL int parseCheckValueTypes(const QoreListNode* ln);

    DLLLOCAL QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override;

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) override;

    //! The operator that takes the elements counts them; see FunctionalOperator::countsElements()
    DLLLOCAL virtual bool countsElements() const override {
        return false;
    }

    DLLLOCAL virtual FunctionalOperatorInterface* getFunctionalIteratorImpl(FunctionalValueType& value_type,
            ExceptionSink* xsink) const override;

    //! A selected value is the result of the operator; see FunctionalOperator::singleIsResult()
    DLLLOCAL virtual bool singleIsResult() const override {
        return true;
    }

    DLLLOCAL static int doString(SimpleRefHolder<QoreStringNode>& ret, const QoreValue l, const QoreValue r,
            bool list_ok, bool string_index_char, bool negative_offsets, ExceptionSink* xsink);
    DLLLOCAL static int doBinary(SimpleRefHolder<BinaryNode>& ret, const QoreValue l, const QoreValue r, bool list_ok,
            bool negative_offsets, ExceptionSink* xsink);
};

class QoreFunctionalSquareBracketsOperator : public FunctionalOperatorInterface {
public:
    DLLLOCAL QoreFunctionalSquareBracketsOperator(ValueEvalRefHolder& lhs, ValueEvalRefHolder& rhs,
            bool string_index_char, bool negative_offsets, ExceptionSink* xsink)
            // a sequence read from a variable is borrowed: the iterator holds its own reference, since the loop body
            // or the operator's expression can assign the variable another value, which released the only
            // reference to the sequence while it was iterated (qore#5675)
            : leftValue(lhs.isTemp() ? *lhs : lhs->refSelf(), true, xsink),
              // the list of indices is held as the sequence is: a list that the selectors evaluated to is a temporary
              // whose reference the iterator takes, which was never released (qore#5684)
              rightValue(rhs.isTemp() ? *rhs : rhs->refSelf(), true, xsink),
              rightList(rightValue->get<const QoreListNode>()),
              string_index_char(string_index_char),
              negative_offsets(negative_offsets) {
        lhs.clearTemp();
        rhs.clearTemp();
    }

    DLLLOCAL virtual ~QoreFunctionalSquareBracketsOperator() {}

    DLLLOCAL virtual bool getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink) override;

    DLLLOCAL virtual const QoreTypeInfo* getValueTypeImpl() const override;

protected:
    ValueOptionalRefHolder leftValue;
    //! the list of indices
    ValueOptionalRefHolder rightValue;
    const QoreListNode* rightList;
    qore_offset_t offset = -1;
    bool string_index_char = true;
    bool negative_offsets = false;
};

class QoreFunctionalSquareBracketsComplexOperator : public FunctionalOperatorInterface {
public:
    DLLLOCAL QoreFunctionalSquareBracketsComplexOperator(ValueEvalRefHolder& lhs, const QoreParseListNode* rpl,
            bool string_index_char, bool negative_offsets, bool broken_list_range, ExceptionSink* xsink)
            // a sequence read from a variable is borrowed: the iterator holds its own reference, since the loop body
            // or the operator's expression can assign the variable another value, which released the only
            // reference to the sequence while it was iterated (qore#5675)
            : leftValue(lhs.isTemp() ? *lhs : lhs->refSelf(), true, xsink),
            rightParseList(rpl),
            string_index_char(string_index_char),
            negative_offsets(negative_offsets),
            broken_list_range(broken_list_range) {
        lhs.clearTemp();
    }

    DLLLOCAL virtual ~QoreFunctionalSquareBracketsComplexOperator() {}

    DLLLOCAL virtual bool getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink) override;

    DLLLOCAL virtual const QoreTypeInfo* getValueTypeImpl() const override;

protected:
    ValueOptionalRefHolder leftValue;
    const QoreParseListNode* rightParseList;
    qore_offset_t offset = -1;
    //! true while the indices of a range selector are iterated
    bool inRange = false;
    //! true if the range is the effective range of a range with a negative bound, which checks for cancellation
    bool rangeCheckCancel = false;
    //! the next index and the last index of the current range, and the step between them
    int64 rangeIndex = 0;
    int64 rangeStop = 0;
    int64 rangeStep = 1;
    //! counts the indices of an effective range for the cancellation check
    unsigned cancelCheck = 0;
    bool string_index_char = true;
    bool negative_offsets = false;

    bool broken_list_range = false;

    //! Starts the iteration of the range selector \a range, whose bounds it evaluates; returns -1 for an exception
    DLLLOCAL int startRange(const class QoreRangeOperatorNode* range, ExceptionSink* xsink);
};

#endif
