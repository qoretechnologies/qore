/*
    QoreSquareBracketsRangeOperatorNode.cpp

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
#include "qore/intern/QoreSandboxMemory.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/qore_string_private.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QorePluginRegistry.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/LocalVar.h"
#include "qore/intern/QoreStatementTemps.h"

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreSquareBracketsRangeOperatorNode_op_str_storage("x[m..n] operator expression");
QoreString& QoreSquareBracketsRangeOperatorNode::op_str = QoreSquareBracketsRangeOperatorNode_op_str_storage.value;

QoreString *QoreSquareBracketsRangeOperatorNode::getAsString(bool &del, int foff, ExceptionSink *xsink) const {
    del = false;
    return &op_str;
}

int QoreSquareBracketsRangeOperatorNode::getAsString(QoreString &str, int foff, ExceptionSink *xsink) const {
    qore_string_private::get(str)->concatAsciiName(op_str);
    return 0;
}

//! Returns true if values of the type can be of more than one of the types string, binary and buffer
/** A type parameter can be any of them
*/
static bool can_be_several_sequences(const QoreTypeInfo* ti) {
    int count = QoreTypeInfo::returnsTypeParameter(ti) ? 1 : 0;
    for (qore_type_t t : {NT_STRING, NT_BINARY, NT_BUFFER}) {
        if (QoreTypeInfo::parseReturns(ti, t) != QTI_NOT_EQUAL) {
            ++count;
        }
    }
    return count > 1;
}

int QoreSquareBracketsRangeOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    assert(!parse_context.typeInfo);
    // turn off "return value ignored" flags
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    assert(!typeInfo);
    negative_offsets = parse_check_parse_option(PO_NEGATIVE_OFFSETS);

    QoreParseAnalysis seq_analysis;
    QoreParseAnalysis start_analysis;
    QoreParseAnalysis end_analysis;
    int err = 0;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        err = parse_init_value(e[0], parse_context);
        seq_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* typeInfo0 = parse_context.typeInfo;
    parse_context.typeInfo = nullptr;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        if (parse_init_value(e[1], parse_context) && !err) {
            err = -1;
        }
        start_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* typeInfo1 = parse_context.typeInfo;
    parse_context.typeInfo = nullptr;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        if (parse_init_value(e[2], parse_context) && !err) {
            err = -1;
        }
        end_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* typeInfo2 = parse_context.typeInfo;

    if (parse_context.pflag & PF_FOR_ASSIGNMENT) {
        parse_error(*loc, "the range operator cannot be used in the left-hand side of an assignment expression");
        if (!err) {
            err = -1;
        }
    }

    bool plugin_range = false;
    if (!(parse_context.pflag & PF_FOR_ASSIGNMENT)) {
        QorePluginResolvedOperationInfo plugin_op;
        ExceptionSink* parse_xsink = parse_context.pgm ? qore_program_ops(parse_context.pgm).getParseExceptionSink() : nullptr;
        int plugin_rc = qore_plugin_resolve_program_operation_info(parse_context.pgm, typeInfo0, nullptr, "slice",
            QorePluginHelperAbi::CallValueList, plugin_op, parse_xsink);
        if (plugin_rc < 0 && !err) {
            err = -1;
        } else if (!plugin_rc) {
            typeInfo = plugin_op.signature.return_type;
            plugin_range = true;
        }
    }

    if (QoreTypeInfo::hasType(typeInfo0) && !plugin_range) {
        if (QoreTypeInfo::isType(typeInfo0, NT_LIST))
            typeInfo = typeInfo0;
        else if (QoreTypeInfo::isType(typeInfo0, NT_STRING))
            typeInfo = stringTypeInfo;
        else if (QoreTypeInfo::isType(typeInfo0, NT_BINARY))
            typeInfo = binaryTypeInfo;
        else if (QoreTypeInfo::isType(typeInfo0, NT_BUFFER))
            typeInfo = typeInfo0;
        else if (QoreTypeInfo::parseReturns(typeInfo0, NT_LIST))
            typeInfo = get_or_nothing_type_check(typeInfo0);
        else if (can_be_several_sequences(typeInfo0))
            // the value decides whether the slice is a string, binary data or a buffer, as for the type data
            typeInfo = get_or_nothing_type_check(typeInfo0);
        else if (QoreTypeInfo::parseReturns(typeInfo0, NT_STRING))
            typeInfo = stringOrNothingTypeInfo;
        else if (QoreTypeInfo::parseReturns(typeInfo0, NT_BINARY))
            typeInfo = binaryOrNothingTypeInfo;
        else if (QoreTypeInfo::parseReturns(typeInfo0, NT_BUFFER))
            typeInfo = get_or_nothing_type_check(typeInfo0);
        else {
            // raise an exception due to the invalid operand type
            parseException(*loc, "PARSE-TYPE-ERROR", "the operand for the range square brackets operator [m..n] is " \
                "type '%s'; this operator only works with 'list', 'string', 'binary', and 'buffer'",
                QoreTypeInfo::getName(typeInfo0));
            if (!err) {
                err = -1;
            }
        }
    }
    // with %broken-list-range, the slice of a list has the or-nothing element type of the list, as a range past its
    // end gives NOTHING elements (see slice(); qore#5757)
    if (!plugin_range && semantic_policy.brokenListRange()) {
        const QoreTypeInfo* elem = QoreTypeInfo::getReturnComplexListOrNothing(typeInfo);
        if (!elem) {
            elem = QoreTypeInfo::getReturnComplexSoftListOrNothing(typeInfo);
        }
        if (elem && !QoreTypeInfo::parseAcceptsReturns(elem, NT_NOTHING)) {
            const QoreTypeInfo* slice_type = qore_get_complex_list_type(get_or_nothing_type_check(elem));
            typeInfo = QoreTypeInfo::parseAcceptsReturns(typeInfo, NT_NOTHING)
                ? get_or_nothing_type_check(slice_type) : slice_type;
        }
    }
    // ensure that the range operands can be converted to an integer
    if (!QoreTypeInfo::isType(typeInfo1, NT_NOTHING) && !QoreTypeInfo::canConvertToScalar(typeInfo1)) {
        parseException(*loc, "PARSE-TYPE-ERROR", "the start expression of the 'range' operator (..) expression is " \
            "type '%s', which does not evaluate to a numeric type, therefore will always evaluate to 0 at runtime",
            QoreTypeInfo::getName(typeInfo1));
        if (!err) {
            err = -1;
        }
    }
    if (!QoreTypeInfo::isType(typeInfo2, NT_NOTHING) && !QoreTypeInfo::canConvertToScalar(typeInfo2)) {
        parseException(*loc, "PARSE-TYPE-ERROR", "the end expression of the 'range' operator (..) expression is " \
            "type '%s', which does not evaluate to a numeric type, therefore will always evaluate to 0 at runtime",
            QoreTypeInfo::getName(typeInfo2));
        if (!err) {
            err = -1;
        }
    }

    parse_context.typeInfo = typeInfo;
    parse_context.analysis.clear();
    if (parse_context.typeInfo) {
        parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
        parse_context.analysis.known_type = parse_context.typeInfo;
        if (QoreTypeInfo::parseReturns(parse_context.typeInfo, NT_NOTHING) == QTI_NOT_EQUAL) {
            parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
        }
    }
    if (seq_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)
        && start_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)
        && end_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
        parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
    }
    return err;
}

void QoreSquareBracketsRangeOperatorNode::holdBorrowedSequence(ValueEvalRefHolder& seq) const {
    if (!seq.isTemp() && seq->hasNode() && (e[1].needsEval() || e[2].needsEval())) {
        seq.ensureReferencedValue();
    }
}

QoreValue QoreSquareBracketsRangeOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

QoreValue QoreSquareBracketsRangeOperatorNode::evalImpl(RuntimeConfig& rc, bool& needs_deref,
        ExceptionSink* xsink) const {
    ValueEvalRefHolder seq(rc, e[0], xsink);
    if (*xsink) {
        return QoreValue();
    }
    // a sequence read from a variable is borrowed; the indexes are evaluated after it and can assign the variable
    // another value (l[0..(l = x).size()]), which releases the only reference to the sequence before it is read, so a
    // borrowed sequence gets a reference of its own while the indexes need evaluation: the slice is made from the
    // sequence that the expression gave, as in every other execution mode
    holdBorrowedSequence(seq);

    ValueEvalRefHolder start_index(rc, e[1], xsink);
    if (*xsink)
        return QoreValue();
    // a start index read from a variable is borrowed, and the stop index can assign the variable (qore#8997)
    QoreBorrowedValuePin start_pin(start_index, e[2].needsEval());
    ValueEvalRefHolder stop_index(rc, e[2], xsink);
    if (*xsink)
        return QoreValue();

    return slice(*seq, *start_index, *stop_index, semantic_policy.brokenListRange(), negative_offsets, xsink);
}

QoreValue QoreSquareBracketsRangeOperatorNode::sliceThroughReference(const QoreValue& seq_value,
        const QoreValue& start_value, const QoreValue& stop_value, bool broken_list_range, bool negative_offsets,
        ExceptionSink* xsink) {
    ValueHolder value(qore_read_access_base(seq_value, xsink), xsink);
    if (*xsink || value->getType() == NT_REFERENCE) {
        return QoreValue();
    }
    return slice(*value, start_value, stop_value, broken_list_range, negative_offsets, xsink);
}

QoreValue QoreSquareBracketsRangeOperatorNode::slice(const QoreValue& seq_value, const QoreValue& start_value,
        const QoreValue& stop_value, bool broken_list_range, bool negative_offsets, ExceptionSink* xsink) {
    // the evaluated operands, under the names that the code below has always used
    const QoreValue* seq = &seq_value;
    const QoreValue* start_index = &start_value;
    const QoreValue* stop_index = &stop_value;
    qore_type_t seq_type = seq->getType();
    int64 start, stop, seq_size;

    if (qore_plugin_value_may_have_operation(*seq)) {
        ReferenceHolder<QoreListNode> plugin_args(new QoreListNode(autoTypeInfo), xsink);
        plugin_args->push(start_index->refSelf(), xsink);
        plugin_args->push(stop_index->refSelf(), xsink);
        if (*xsink) {
            return QoreValue();
        }
        bool plugin_matched = false;
        QoreValue plugin_result = qore_plugin_try_dispatch_call(getProgram(), "slice", *seq, *plugin_args,
            plugin_matched, xsink);
        if (*xsink || plugin_matched) {
            return plugin_result;
        }
    }

    // a range of a reference element is a range of the referenced value (qore#6662)
    if (seq_type == NT_REFERENCE) {
        return sliceThroughReference(seq_value, start_value, stop_value, broken_list_range, negative_offsets, xsink);
    }

    // a slice of a list that another thread changes through a weak reference has the elements that the list had at one
    // time: its size, which gives the range, is read under the lock that its elements are read under (qore#9670)
    bool designated = seq_type == NT_LIST && qore_list_private::get(*seq->get<const QoreListNode>())
        ->weak_holders.load(std::memory_order_seq_cst);
    if (designated && broken_list_range) [[unlikely]] {
        // the range is not bounded by the list, so it is not read under the lock
        ReferenceHolder<QoreListNode> copy(qore_list_private::get(*seq->get<const QoreListNode>())
            ->copyIfDesignated(), xsink);
        if (copy) {
            return slice(QoreValue(*copy), start_value, stop_value, broken_list_range, negative_offsets, xsink);
        }
        designated = false;
    }
    QoreWeakReadGuard guard(designated);

    bool empty = !getEffectiveRange(*seq, start, stop, seq_size, *start_index, *stop_index, broken_list_range,
        negative_offsets, xsink);
    if (*xsink)
        return QoreValue();

    switch (seq_type) {
        case NT_LIST: {
            const QoreListNode* l = seq->get<const QoreListNode>();
            // with %broken-list-range, each element of a range outside of the list is NOTHING, so the element type
            // of such a slice is the list's or-nothing element type (list<*int> for a list<int>; qore#5757)
            bool out_of_range = broken_list_range
                && (start >= seq_size || stop >= seq_size || start < 0 || stop < 0);
            ReferenceHolder<QoreListNode> rv(new QoreListNode(out_of_range
                ? get_or_nothing_type_check(l->getValueTypeInfo()) : l->getValueTypeInfo()), xsink);
            if (!empty || broken_list_range) {
                // a range outside of the list has as many elements as the range (%broken-list-range)
                if (out_of_range) {
                    uint64_t span = start < stop ? static_cast<uint64_t>(stop) - static_cast<uint64_t>(start)
                        : static_cast<uint64_t>(start) - static_cast<uint64_t>(stop);
                    if (qore_sb_check_large_alloc(qore_sb_mul(qore_sb_add(span, 1), sizeof(QoreValue)), xsink,
                            "list range")) {
                        return QoreValue();
                    }
                }
                // a list whose element type does not take NOTHING holds no NOTHING element (qore#6435), so every
                // element in range has the element type of the slice
                // with %broken-list-range, the end can be the largest integer: the loops end at the end instead of
                // stepping past it, which would overflow (qore#8330)
                if (start < stop) {
                    for (int64 i = start; ; ++i) {
                        // an element that the list refuses ends the range: the list is released with the
                        // exception (qore#9987)
                        if (qore_list_private::pushCanonical(**rv, l->getReferencedEntry(i), xsink)) {
                            return QoreValue();
                        }
                        if (i == stop) {
                            break;
                        }
                    }
                } else {
                    for (int64 i = start; ; --i) {
                        // an element that the list refuses ends the range: the list is released with the
                        // exception (qore#9987)
                        if (qore_list_private::pushCanonical(**rv, l->getReferencedEntry(i), xsink)) {
                            return QoreValue();
                        }
                        if (i == stop) {
                            break;
                        }
                    }
                }
            }
            return rv.release();
        }
        case NT_STRING: {
            if (empty) {
                return new QoreStringNode;
            }

            QoreStringNodeValueHelper str(*seq);
            if (start < stop) {
                return str->substr(start, stop - start + 1, xsink);
            }

            // a descending range is the reverse of the ascending range of the same offsets, so its encoding is the
            // one that reverse() gives that part (qore#8762)
            SimpleRefHolder<QoreStringNode> part(str->substr(stop, start - stop + 1, xsink));
            if (!part) {
                return QoreValue();
            }
            return part->reverse();
        }
        case NT_BINARY: {
            if (empty) {
                return new BinaryNode;
            }

            int64 length = start < stop ? stop - start + 1 : start - stop + 1;
            SimpleRefHolder<BinaryNode> bin(new BinaryNode);
            if (start < stop) {
                bin->append(((char*)seq->get<const BinaryNode>()->getPtr()) + start, length);
            } else {
                if (bin->preallocate(length, xsink)) {
                    return QoreValue();
                }
                for (int64 i = start; i >= stop; --i) {
                    char* p = (char*)bin->getPtr() + start - i;
                    *p = ((char*)seq->get<const BinaryNode>()->getPtr())[i];
                }
            }
            return bin.release();
        }
        case NT_BUFFER: {
            const QoreBufferNode* b = seq->get<const QoreBufferNode>();
            if (empty) {
                // an empty slice keeps the decimal precision and scale of a buffer<decimal128> (qore#6263); the
                // constructor without them, which allocates no storage, is cheaper for the other element types
                return b->getElementType() == QoreBufferElementType::Decimal128
                    ? new QoreBufferNode(b->getElementType(), b->hasNullableElements(), 0, b->getDecimalPrecision(),
                        b->getDecimalScale())
                    : new QoreBufferNode(b->getElementType(), b->hasNullableElements());
            }
            return b->sliceRange(static_cast<size_t>(start), static_cast<size_t>(stop), xsink);
        }
    }

    return QoreValue();
}

FunctionalOperatorInterface* QoreSquareBracketsRangeOperatorNode::getFunctionalIteratorImpl(
        FunctionalValueType& value_type, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return getFunctionalIteratorImpl(rc, value_type, xsink);
}

FunctionalOperatorInterface* QoreSquareBracketsRangeOperatorNode::getFunctionalIteratorImpl(RuntimeConfig& rc,
        FunctionalValueType& value_type, ExceptionSink* xsink) const {
    ValueEvalRefHolder seq(rc, e[0], xsink);
    if (*xsink)
        return nullptr;
    // the iterator made below keeps the sequence for the whole iteration, while the code that runs meanwhile - the
    // indexes, the body of a foreach loop, or the expression of a functional operator - can assign the variable that
    // it was read from another value, which released the only reference to it: a sequence borrowed from a variable
    // gets a reference of its own, as QoreFunctionalSquareBracketsOperator takes one (qore#5675, qore#5770)
    if (!seq.isTemp() && seq->hasNode()) {
        seq.ensureReferencedValue();
    }

    // the indices are evaluated once each, after the sequence (qore#5684)
    ValueEvalRefHolder start_index(rc, e[1], xsink);
    if (*xsink)
        return nullptr;
    // a start index read from a variable is borrowed, and the stop index can assign the variable (qore#8997)
    QoreBorrowedValuePin start_pin(start_index, e[2].needsEval());
    ValueEvalRefHolder stop_index(rc, e[2], xsink);
    if (*xsink)
        return nullptr;
    return getSliceIterator(seq, *start_index, *stop_index, negative_offsets, value_type, xsink, semantic_policy);
}

FunctionalOperatorInterface* QoreSquareBracketsRangeOperatorNode::getSliceIterator(ValueEvalRefHolder& seq,
        const QoreValue start_index, const QoreValue stop_index, bool negative_offsets,
        FunctionalValueType& value_type, ExceptionSink* xsink, LexicalSemanticPolicy semantic_policy) {
    value_type = list;

    qore_weak_loop_sequence(seq);
    if (seq->getType() == NT_LIST || seq->getType() == NT_BUFFER) {
        bool broken_list_range = semantic_policy.brokenListRange();
        int64 start, stop, seq_size;
        if (getEffectiveRange(*seq, start, stop, seq_size, start_index, stop_index, broken_list_range,
                negative_offsets, xsink)) {
            // with %broken-list-range, a range outside of a list gives NOTHING elements (qore#5757)
            bool or_nothing = broken_list_range && seq->getType() == NT_LIST
                && (start < 0 || stop < 0 || start >= seq_size || stop >= seq_size);
            // the range of indices includes its end (qore#8330)
            return new QoreFunctionalSquareBracketsRangeOperator(seq, start, stop, xsink, or_nothing);
        }
        if (*xsink) {
            return nullptr;
        }
        // an empty range: its value is made from the operands evaluated above, which are not evaluated again
        // (qore#5684)
        ValueHolder res(slice(*seq, start_index, stop_index, broken_list_range, negative_offsets, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        assert(res->getType() == NT_LIST || res->getType() == NT_BUFFER);
        if (res->getType() == NT_LIST) {
            return new QoreFunctionalListOperator(true, res.releaseAs<QoreListNode>(), xsink);
        }
        // an empty slice of a buffer has no elements either, although a buffer is a single value for map and select
        return new QoreFunctionalBufferOperator(true, res.releaseAs<QoreBufferNode>(), xsink);
    }

    // any other sequence: its value is made from the sequence and the indices
    ValueHolder res(slice(*seq, start_index, stop_index, semantic_policy.brokenListRange(), negative_offsets, xsink),
        xsink);

    if (*xsink) {
        return nullptr;
    }
    if (res->getType() == NT_LIST) {
        value_type = list;
        return new QoreFunctionalListOperator(true, res.releaseAs<QoreListNode>(), xsink);
    }
    value_type = single;
    return new QoreFunctionalSingleValueOperator(res.release(), xsink);
}

bool QoreFunctionalSquareBracketsRangeOperator::getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink) {
    if (!next())
        return true;

    int64 i;
    {
        ValueHolder val(getValue(xsink), xsink);
        if (*xsink) {
            return false;
        }
        i = val->getAsBigInt();
    }

    switch (seq->getType()) {
        case NT_LIST:
            val.setValue(seq->get<const QoreListNode>()->getReferencedEntry(i), true);
            break;
        case NT_STRING:
            {
                QoreStringNodeValueHelper str(*seq);
                val.setValue(str->substr(i, 1, xsink), true);
            }
            break;
        case NT_BINARY: {
            const BinaryNode* b = seq->get<const BinaryNode>();
            if (i < 0 || (size_t)i >= b->size()) {
                val.setValue(new BinaryNode, true);
            } else {
                BinaryNode* bin = new BinaryNode;
                val.setValue(bin, true);
                bin->append((unsigned char*)b->getPtr() + i, 1);
            }
            break;
        }
        case NT_BUFFER:
            val.setValue(seq->get<const QoreBufferNode>()->getReferencedEntry(i, xsink), true);
            break;
    }
    return false;
}

// returns true iff the range is nonempty
bool QoreSquareBracketsRangeOperatorNode::getEffectiveRange(const QoreValue& seq, int64& start, int64& stop,
        int64& seq_size, bool broken_list_range, bool negative_offsets, ExceptionSink* xsink) const {
    ValueEvalOptimizedRefHolder start_index(e[1], xsink);
    if (*xsink)
        return false;
    ValueEvalOptimizedRefHolder stop_index(e[2], xsink);
    if (*xsink)
        return false;

    return getEffectiveRange(seq, start, stop, seq_size, *start_index, *stop_index, broken_list_range,
        negative_offsets, xsink);
}

bool QoreSquareBracketsRangeOperatorNode::getEffectiveRange(const QoreValue& seq, int64& start, int64& stop,
        int64& seq_size, const QoreValue& start_index, const QoreValue& stop_index, bool broken_list_range,
        bool negative_offsets, ExceptionSink* xsink) {
    qore_type_t seq_type = seq.getType();
    if (seq_type != NT_LIST && seq_type != NT_STRING && seq_type != NT_BINARY && seq_type != NT_BUFFER) {
        xsink->raiseException("ILLEGAL-EXPRESSION", "Index range can be applied only to lists, strings, binaries, "
            "and buffers");
        return false;
    }

    switch (seq_type) {
        case NT_LIST:   seq_size = seq.get<const QoreListNode>()->size(); break;
        case NT_STRING: {
            // the elements of a string are its characters, which the range is resolved against; a string that is not
            // valid in its encoding has no character count to resolve it against (qore#6595)
            QoreStringValueHelper str(seq);
            seq_size = qore_string_private::getCheckedLength(**str, "range operator [m..n]", xsink);
            if (seq_size < 0) {
                return false;
            }
            break;
        }
        case NT_BINARY: seq_size = seq.get<const BinaryNode>()->size(); break;
        case NT_BUFFER: seq_size = seq.get<const QoreBufferNode>()->size(); break;
    }

    bool no_start = start_index.isNothing(),
         no_stop = stop_index.isNothing();
    start = no_start ? 0 : start_index.getAsBigInt();
    stop = no_stop ? seq_size - 1 : stop_index.getAsBigInt();
    if (negative_offsets) {
        if (!no_start && start < 0) {
            start += seq_size;
        }
        if (!no_stop && stop < 0) {
            stop += seq_size;
        }
    }

    if ((no_start && stop < 0) || (no_stop && start >= seq_size)) {
        return false;
    }

    // an empty sequence has no elements to clamp the bounds to, so its effective range is always empty; a list with
    // %broken-list-range is the exception, as there the range of a list is not limited to its elements
    if (!seq_size && (!broken_list_range || seq_type != NT_LIST)) {
        return false;
    }

    if (start < stop) {
        if (start >= seq_size || stop < 0) {
            return false;
        }

        if (start < 0) {
            start = 0;
        }
        if (stop >= seq_size && (!broken_list_range || seq_type != NT_LIST)) {
            stop = seq_size - 1;
        }
    } else {
        if (stop > seq_size - 1 || start < 0) {
            return false;
        }

        if (stop < 0) {
            stop = 0;
        }
        if (start >= seq_size && (!broken_list_range || seq_type != NT_LIST)) {
            start = seq_size - 1;
        }
    }
    return true;
}
