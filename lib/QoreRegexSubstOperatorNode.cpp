/* -*- indent-tabs-mode: nil -*- */
/*
    QoreRegexSubstOperatorNode.cpp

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
#include "qore/intern/qore_program_private.h"

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreRegexSubstOperatorNode_op_str_storage(
    "regex subst (=~ s///) operator expression");
QoreString& QoreRegexSubstOperatorNode::op_str = QoreRegexSubstOperatorNode_op_str_storage.value;

QoreValue QoreRegexSubstOperatorNode::evalImpl(bool& needs_deref, ExceptionSink *xsink) const {
    // get ptr to current value (lvalue is locked for the scope of the LValueHelper object)
    LValueHelper v(exp, xsink);
    if (!v)
        return QoreValue();

    // if it's not a string, then do nothing
    if (!v.checkType(NT_STRING))
        return QoreValue();

    QoreStringNodeValueHelper str(v.getValue());

    // get new value
    QoreStringNode* nv = regex->exec(*str, xsink);

    // if there is an exception above, nv = 0
    if (*xsink) {
        assert(!nv);
        return QoreValue();
    }

    // assign new value to lvalue; the lvalue's type can refuse the plain string (ex: an enum type, qore#6196), and
    // assign() owns the value in either case
    if (v.assign(nv, "<=~ s/// operator>")) {
        return QoreValue();
    }

    // reference for return value if necessary; the lvalue holds the value while it is locked
    return ref_rv ? nv->refSelf() : QoreValue();
}

int QoreRegexSubstOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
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

    if (!QoreTypeInfo::parseAcceptsReturns(parse_context.typeInfo, NT_STRING)) {
        QoreStringNode* desc = new QoreStringNode("the lvalue expression with the ");
        desc->sprintf("%s operator is ", op_str.c_str());
        QoreTypeInfo::getThisType(parse_context.typeInfo, *desc);
        desc->sprintf(", therefore this operation will have no effect on the lvalue and will always return " \
            "NOTHING; this operator only works on strings");
        qore_program_private::makeParseWarning(parse_context.pgm, *loc, QP_WARN_INVALID_OPERATION,
            "INVALID-OPERATION", desc);
        typeInfo = nothingTypeInfo;
    } else {
        typeInfo = stringTypeInfo;
    }

    if (exp && !err) {
        err = checkLValue(exp, parse_context.pflag);
    }

    // a pattern that could not be compiled: the scanner has recorded the error
    if (!regex->isCompiled()) {
        err = -1;
    }

    parse_context.typeInfo = typeInfo;
    parse_context.analysis.clear();
    if (parse_context.typeInfo) {
        parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
        parse_context.analysis.known_type = parse_context.typeInfo;
        if (operand_analysis.hasFlag(QoreParseAnalysis::NeverNothing)
            && QoreTypeInfo::parseReturns(parse_context.typeInfo, NT_NOTHING) == QTI_NOT_EQUAL) {
            parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
        }
    }
    if (operand_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
        parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
    }
    return err;
}
