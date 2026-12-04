/*
    QoreElementsOperatorNode.cpp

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
#include "qore/intern/QoreObjectIntern.h"
#include "qore/intern/qore_string_private.h"
#include "qore/intern/qore_number_private.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreStatementTemps.h"
#include "qore/intern/QoreNeverDestroyed.h"

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreElementsOperatorNode_Elements_str_storage("elements operator expression");
QoreString& QoreElementsOperatorNode::Elements_str = QoreElementsOperatorNode_Elements_str_storage.value;

// if del is true, then the returned QoreString * should be deleted, if false, then it must not be
QoreString *QoreElementsOperatorNode::getAsString(bool& del, int foff, ExceptionSink* xsink) const {
    del = false;
    return &Elements_str;
}

int QoreElementsOperatorNode::getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
    qore_string_private::get(str)->concatAsciiName(Elements_str);
    return 0;
}

QoreValue QoreElementsOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    QoreOperandEvalHolder v(exp, xsink);
    if (*xsink)
        return QoreValue();

    switch (v->getType()) {
        case NT_LIST: return v->get<const QoreListNode>()->size();
        // return the number of characters in a string (not bytes)
        case NT_STRING: {
            QoreStringValueHelper str(*v);
            return qore_string_private::characterCount(**str, xsink);
        }
        case NT_HASH: return v->get<const QoreHashNode>()->size();
        // the members that the calling code can see (#7048)
        case NT_OBJECT: return qore_object_private::get(*v->get<const QoreObject>())->getRuntimeMemberCount();
        case NT_BINARY: return v->get<const BinaryNode>()->size();
        case NT_BUFFER: return v->get<const QoreBufferNode>()->size();
    }

    return 0;
}

int QoreElementsOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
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

    if (QoreTypeInfo::hasType(parse_context.typeInfo)
        && !QoreTypeInfo::parseAccepts(listTypeInfo, parse_context.typeInfo)
        && !QoreTypeInfo::parseAccepts(hashTypeInfo, parse_context.typeInfo)
        && !QoreTypeInfo::parseAccepts(stringTypeInfo, parse_context.typeInfo)
        && !QoreTypeInfo::parseAccepts(binaryTypeInfo, parse_context.typeInfo)
        && !QoreTypeInfo::parseAccepts(bufferTypeInfo, parse_context.typeInfo)
        && !QoreTypeInfo::parseAccepts(objectTypeInfo, parse_context.typeInfo)) {
        QoreStringNode* edesc = new QoreStringNode("the argument given to the 'elements' operator is ");
        QoreTypeInfo::getThisType(parse_context.typeInfo, *edesc);
        edesc->concat(", so this expression will always return 0; the 'elements' operator can only return a value " \
            "with lists, hashes, strings, binary objects, buffers, and objects");
        qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION, "INVALID-OPERATION",
            edesc);
    }

    // see the argument is a constant value, then eval immediately and substitute this node with the result
    if (!err && exp.isValue()) {
        SimpleRefHolder<QoreElementsOperatorNode> del(this);
        ExceptionSink xsink;
        ValueEvalOptimizedRefHolder v(this, &xsink);
        QoreValue result = v.takeReferencedValue();
        // only use parse-time folding if we got a valid result
        // (constants may not be fully resolved at parse time, resulting in NOTHING)
        if (!xsink && !result.isNothing()) {
            val = result;
            parse_context.typeInfo = val.getFullTypeInfo();
            parse_context.analysis.clear();
            parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
            parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
            if (!val.isNothing()) {
                parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
            }
            parse_context.analysis.known_type = parse_context.typeInfo;
            return 0;
        } else {
            // An unresolved constant or a domain error must be evaluated in its runtime handler.
            xsink.clear();
            del.release();
        }
    }

    parse_context.typeInfo = bigIntTypeInfo;
    parse_context.analysis.clear();
    parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
    parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
    parse_context.analysis.known_type = parse_context.typeInfo;
    if (operand_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
        parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
    }
    return err;
}
