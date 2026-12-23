/*
    QoreRegexExtractOperatorNode.cpp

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
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QoreStatementTemps.h"

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreRegexExtractOperatorNode_op_str_storage(
    "regex extract (=~ x//) operator expression");
QoreString& QoreRegexExtractOperatorNode::op_str = QoreRegexExtractOperatorNode_op_str_storage.value;

QoreValue QoreRegexExtractOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    QoreOperandEvalHolder lh(exp, xsink);
    if (*xsink)
        return QoreValue();

    QoreStringNodeValueHelper str(*lh);
    return regex->extractSubstrings(*str, xsink);
}

int QoreRegexExtractOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    // turn off "return value ignored" flags
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    assert(!parse_context.typeInfo);
    QoreParseAnalysis operand_analysis;
    int err = 0;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        err = parse_init_value(exp, parse_context);
        operand_analysis = parse_context.analysis;
    }

    if (!QoreTypeInfo::canConvertToScalar(parse_context.typeInfo)) {
        QoreStringMaker desc("the left side of the %s is ", op_str.c_str());
        parse_context.typeInfo->doNonStringWarning(loc, desc.c_str());
    }

    // a pattern that could not be compiled: the scanner has recorded the error, and the expression is not evaluated
    if (!regex->isCompiled()) {
        err = -1;
    }

    // see if the left-hand arguments is a constant, then eval immediately and substitute this node with the result
    if (!err && exp.isValue()) {
        SimpleRefHolder<QoreRegexExtractOperatorNode> del(this);
        ParseExceptionSink xsink;
        ValueEvalOptimizedRefHolder v(this, *xsink);
        QoreValue result = v.takeReferencedValue();
        // only use parse-time folding if we got a valid result
        // (constants may not be fully resolved at parse time, resulting in NOTHING)
        if (**xsink) {
            // an operand with an invalid encoding, or a match that exceeds a limit: the exception is reported as a
            // parse error
            err = -1;
        } else if (!result.isNothing()) {
            parse_context.typeInfo = result.getTypeInfo();
            val = result;
            parse_context.analysis.clear();
            parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
            parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
            if (!result.isNothing()) {
                parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
            }
            parse_context.analysis.known_type = parse_context.typeInfo;
            return 0;
        }
        // constants not resolved - skip parse-time folding, let runtime handle it
        del.release();
    }

    parse_context.typeInfo = qore_get_complex_list_or_nothing_type(stringOrNothingTypeInfo);
    parse_context.analysis.clear();
    if (parse_context.typeInfo) {
        parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
        parse_context.analysis.known_type = parse_context.typeInfo;
        if (QoreTypeInfo::parseReturns(parse_context.typeInfo, NT_NOTHING) == QTI_NOT_EQUAL) {
            parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
        }
    }
    if (operand_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
        parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
    }
    return err;
}
