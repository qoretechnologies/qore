/*
    QoreNullCoalescingOperatorNode.cpp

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
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/qore_string_private.h"

#include "qore/intern/QoreNullCoalescingOperatorNode.h"
#include "qore/intern/StatementBlock.h"
//#include <qore/intern/qore_program_private.h>

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreNullCoalescingOperatorNode_null_coalescing_str_storage(
    "null coalescing operator");
QoreString& QoreNullCoalescingOperatorNode::null_coalescing_str
    = QoreNullCoalescingOperatorNode_null_coalescing_str_storage.value;

static void set_coalescing_analysis_null(QoreParseContext& parse_context,
        const QoreParseAnalysis& left,
        const QoreParseAnalysis& right) {
    parse_context.analysis.clear();
    if (parse_context.typeInfo) {
        parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
        parse_context.analysis.known_type = parse_context.typeInfo;
    }
    if (left.hasFlag(QoreParseAnalysis::DefinitelyAssigned)
            && right.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
        parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
    }
}

// if del is true, then the returned QoreString * should be mapd, if false, then it must not be
QoreString *QoreNullCoalescingOperatorNode::getAsString(bool &del, int foff, ExceptionSink *xsink) const {
    del = false;
    return &null_coalescing_str;
}

int QoreNullCoalescingOperatorNode::getAsString(QoreString &str, int foff, ExceptionSink *xsink) const {
    qore_string_private::get(str)->concatAsciiName(null_coalescing_str);
    return 0;
}

int QoreNullCoalescingOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    assert(!parse_context.typeInfo);
    QoreParseAnalysis left_analysis;
    QoreParseAnalysis right_analysis;
    int err = 0;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        // a variable that is the left operand itself may have no value: the operator gives the right operand then,
        // as exists inspects it (qore#5937); with %new-style, a variable is a bareword until it is parsed
        QoreParseContextFlagScope fs(parse_context, PF_EXISTENCE_CHECK,
            left.getType() == NT_VARREF || left.getType() == NT_BAREWORD);
        err = parse_init_value(left, parse_context);
        left_analysis = parse_context.analysis;
    }

    AssignedStateHelper ash;
    ash.saveState();

    parse_context.typeInfo = nullptr;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        if (parse_init_value(right, parse_context) && !err) {
            err = -1;
        }
        right_analysis = parse_context.analysis;
    }
    ash.recordBranchAndRestore();
    ash.recordSavedAsImplicitBranch();
    ash.mergeAndApply();
    ash.dropNarrowedLValuesSinceSave();

    parse_context.typeInfo = nullptr;
    set_coalescing_analysis_null(parse_context, left_analysis, right_analysis);
    return err;
}

QoreValue QoreNullCoalescingOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

QoreValue QoreNullCoalescingOperatorNode::evalImpl(RuntimeConfig& rc, bool& needs_deref,
        ExceptionSink* xsink) const {
    {
        ValueEvalRefHolder arg(rc, left, xsink);
        if (*xsink)
            return QoreValue();

        if (!arg->isNullOrNothing())
            return arg.takeValue(needs_deref);
    }

    QoreStatementTempScope::releaseIndexReceiver(left, right, xsink);
    ValueEvalRefHolder arg(rc, right, xsink);
    if (*xsink)
        return QoreValue();

    return arg.takeValue(needs_deref);
}
