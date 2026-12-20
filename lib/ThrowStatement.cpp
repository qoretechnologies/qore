/*
    ThrowStatement.cpp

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
#include "qore/intern/ThrowStatement.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreValueExceptionOps.h"

#include <utility>

int ThrowStatement::execImpl(QoreValue& return_value, ExceptionSink *xsink) {
    ValueEvalOptimizedRefHolder a(args, xsink);
    if (*xsink)
        return 0;

    assert(a->getType() == NT_LIST);

    qore_exception_sink_ops(xsink).raiseException(a->get<const QoreListNode>());
    return 0;
}

int ThrowStatement::execImpl(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink) {
    ValueEvalRefHolder a(rc, args, xsink);
    if (*xsink)
        return 0;

    assert(a->getType() == NT_LIST);

    qore_exception_sink_ops(xsink).raiseException(a->get<const QoreListNode>());
    return 0;
}

int ThrowStatement::parseInitImpl(QoreParseContext& parse_context) {
    if (!args) {
        return 0;
    }

    // turn off top-level flag for statement vars
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_TOP_LEVEL);

    parse_context.typeInfo = nullptr;
    int err = parse_init_value(args, parse_context);

    switch (args.getType()) {
        case NT_LIST:
        case NT_PARSE_LIST:
            break;
        default: {
            //printd(5, "ThrowStatement::parseInitImpl() v: %p '%s' e: %d\n", args, get_type_name(args),
            //  args->needs_eval());
            // the list takes the value from args: it releases it if its storage cannot be allocated (qore#8772)
            ReferenceHolder<QoreListNode> l(qore_list_private::newList(args.needsEval()), nullptr);
            l->push(std::exchange(args, QoreValue()), nullptr);
            args = l.release();
            break;
        }
    }

    return err;
}
