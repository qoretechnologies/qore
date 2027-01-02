/*
    ReturnStatement.cpp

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
#include "qore/intern/ReturnStatement.h"
#include "qore/intern/StatementBlock.h"
#include "qore/intern/FunctionCallNode.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/qore_aot_deps.h"

static bool qore_return_expr_is_deferred_static_method_call(const QoreValue& exp) {
    if (!qore_aot_source_parse_active() || !exp.hasNode()) {
        return false;
    }

    if (const StaticMethodCallNode* call = qore_get_static_method_call_node(exp.getInternalNode())) {
        return !call->getMethod() && !call->getClassPath().empty();
    }

    const FunctionCallNode* call = qore_get_function_call_node(exp.getInternalNode());
    if (!call || strcmp(call->getName(), "call_static_method")) {
        return false;
    }

    const QoreParseListNode* parse_args = call->getParseArgs();
    if (parse_args && parse_args->size() >= 2) {
        return parse_args->get(0).getType() == NT_STRING && parse_args->get(1).getType() == NT_STRING;
    }

    const QoreListNode* args = call->getArgs();
    return args && args->size() >= 2
        && args->retrieveEntry(0).getType() == NT_STRING
        && args->retrieveEntry(1).getType() == NT_STRING;
}

AbstractStatement* ReturnStatement::bindDeclarationPolicy(AbstractStatement* statement) {
    const UserSignature* signature = parse_get_declaration_signature();
    if (!signature || !signature->getDeclarationPolicy().needsFilter()) {
        return statement;
    }
    auto* source = dynamic_cast<ReturnStatement*>(statement);
    if (!source || dynamic_cast<LexicalReturnStatement*>(source)) {
        return statement;
    }
    // No debugger or scope metadata exists yet: StatementBlock registers the new node at parseCommit().
    auto* replacement = new LexicalReturnStatement(*source, signature->getDeclarationPolicy());
    delete source;
    return replacement;
}

int ReturnStatement::execImpl(QoreValue& return_value, ExceptionSink* xsink) {
    //QORE_TRACE("ReturnStatement::execImpl()");
    // a value that a return statement left when it raised an exception, such as one that the declared return type
    // rejected in a try block whose catch block returns, is replaced and released
    qore_replacing_return(return_value);
    ValueHolder replaced(return_value, xsink);
    return_value.clear();
    ValueEvalOptimizedRefHolder val(exp, xsink);
    if (!*xsink) {
        return_value = val.takeReferencedValue();

        const QoreTypeInfo* returnTypeInfo = getReturnTypeInfo();
        QoreTypeInfo::acceptAssignment(returnTypeInfo, "<return statement>", return_value, xsink);
    } else {
        return_value.clear();
    }

    return RC_RETURN;
}

int ReturnStatement::execImpl(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink) {
    // a value that a return statement left when it raised an exception is replaced and released (see above)
    qore_replacing_return(return_value);
    ValueHolder replaced(return_value, xsink);
    return_value.clear();
    ValueEvalRefHolder val(rc, exp, xsink);
    if (!*xsink) {
        return_value = val.takeReferencedValue();

        const QoreTypeInfo* returnTypeInfo = getReturnTypeInfo();
        QoreTypeInfo::acceptAssignment(returnTypeInfo, "<return statement>", return_value, xsink);
    } else {
        return_value.clear();
    }

    return RC_RETURN;
}

int LexicalReturnStatement::execImpl(QoreValue& return_value, ExceptionSink* xsink) {
    //QORE_TRACE("ReturnStatement::execImpl()");
    // a value that a return statement left when it raised an exception, such as one that the declared return type
    // rejected in a try block whose catch block returns, is replaced and released
    qore_replacing_return(return_value);
    ValueHolder replaced(return_value, xsink);
    return_value.clear();
    ValueEvalOptimizedRefHolder val(exp, xsink);
    if (!*xsink) {
        return_value = val.takeReferencedValue();

        const QoreTypeInfo* returnTypeInfo = getReturnTypeInfo();
        QoreTypeInfo::acceptAssignment(returnTypeInfo, "<return statement>", return_value, xsink, return_policy);
    } else {
        return_value.clear();
    }

    return RC_RETURN;
}

int LexicalReturnStatement::execImpl(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink) {
    // a value that a return statement left when it raised an exception is replaced and released (see above)
    qore_replacing_return(return_value);
    ValueHolder replaced(return_value, xsink);
    return_value.clear();
    ValueEvalRefHolder val(rc, exp, xsink);
    if (!*xsink) {
        return_value = val.takeReferencedValue();

        const QoreTypeInfo* returnTypeInfo = getReturnTypeInfo();
        QoreTypeInfo::acceptAssignment(returnTypeInfo, "<return statement>", return_value, xsink, return_policy);
    } else {
        return_value.clear();
    }

    return RC_RETURN;
}

int ReturnStatement::parseInitImpl(QoreParseContext& parse_context) {
    // turn off top-level flag for statement vars
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_TOP_LEVEL);

    //printd(5, "ReturnStatement::parseInitImpl() exp: '%s'\n", exp.getFullTypeName());

    parse_context.typeInfo = nullptr;
    int err = parse_init_value(exp, parse_context);
    const QoreTypeInfo* argTypeInfo = parse_context.typeInfo;
    const QoreTypeInfo* returnTypeInfo = parse_get_return_type_info();

    //printd(5, "ReturnStatement::parseInitImpl() arg=%s rt=%s\n", argTypeInfo->getTypeName(), returnTypeInfo->getTypeName());

    // a local variable that cannot have been assigned gives NOTHING (qore#5937)
    if (!QoreTypeInfo::isType(returnTypeInfo, NT_NOTHING)
            && qore_parse_check_unassigned_read(parse_context.pgm, loc, exp, returnTypeInfo, "the return value")
            && !err) {
        err = -1;
    }

    // check return type and throw a parse exception or warning
    bool return_ok = (bool)QoreTypeInfo::parseAccepts(returnTypeInfo, argTypeInfo);
    if (!return_ok) {
        // Read compatibility rule (qore#10455): if the return type refuses the expression's declared
        // auto-container type but accepts its effective inferred type, accept at parse time and check at run time
        if (const QoreTypeInfo* inferred_ti = qore_get_read_inferred_type(exp)) {
            if (QoreTypeInfo::parseAccepts(returnTypeInfo, inferred_ti)) {
                return_ok = true;
                ParseNarrowedTypeScope::note();
            }
        }
    }
    if (!return_ok) {
        // check if a warning should be generated, if require-types is not set and it is a class-special method
        const QoreClass *qc = parse_get_class();
        const char* fname = get_parse_code();
        if (!parse_check_parse_option(PO_REQUIRE_TYPES) && qc &&
            (!strcmp(fname, "constructor") || !strcmp(fname, "copy") || !strcmp(fname, "destructor"))) {
            QoreStringNode* desc = new QoreStringNode;
            desc->sprintf("the return statement for %s::%s() returns ", qc->getName(), fname);
            QoreTypeInfo::getThisType(argTypeInfo, *desc);
            desc->sprintf(", but %s methods may not return any value; this is only a warning when 'require-types' " \
                "is not set on the Program object; to suppress this warning, remove the expression from the return " \
                "statement or use '%%disable-warning invalid-operation' in your code", fname);
            qore_program_private::makeParseWarning(parse_context.pgm, *loc, QP_WARN_INVALID_OPERATION,
                "INVALID-OPERATION", desc);
        } else {
            QoreStringNode* desc = new QoreStringNode("return value for this block expects ");
            QoreTypeInfo::describeTypeComparison(*desc, returnTypeInfo,
                ", but value given to the return statement is ", argTypeInfo);
            qore_program_private::makeParseException(parse_context.pgm, *loc, "PARSE-TYPE-ERROR", desc);
            if (!err) {
                err = -1;
            }
        }
    } else if (QoreTypeInfo::isType(returnTypeInfo, NT_NOTHING) && exp
        && (!QoreTypeInfo::hasType(argTypeInfo) || !QoreTypeInfo::isType(argTypeInfo, NT_NOTHING))) {
        if (qore_return_expr_is_deferred_static_method_call(exp)) {
            return err;
        }

        const QoreClass* qc = parse_get_class();
        const char* fname = get_parse_code();
        if (!parse_check_parse_option(PO_REQUIRE_TYPES)) {
            QoreStringNode* desc = new QoreStringNodeMaker("the return statement for %s%s%s() has an expression " \
                "whose type cannot be resolved at parse time, however the block does not allow any value to be " \
                "returned; if this expression resolves to a value a run-time error will result; to suppress this " \
                "warning, move the expression in front of the return statement or use "\
                "'%%disable-warning invalid-operation' in your code", qc ? qc->getName() : "", qc ? "::" : "", fname);
            qore_program_private::makeParseWarning(parse_context.pgm, *loc, QP_WARN_INVALID_OPERATION,
                "INVALID-OPERATION", desc);
        } else {
            QoreStringNode* desc = new QoreStringNodeMaker("the return statement for %s%s%s() has an expression " \
                "whose type cannot be resolved at parse time, however the block does not allow any value to be " \
                "returned; this is an error when 'require-types' is set on the Program object",
                qc ? qc->getName() : "", qc ? "::" : "", fname);
            qore_program_private::makeParseException(parse_context.pgm, *loc, "PARSE-TYPE-ERROR", desc);
            if (!err) {
                err = -1;
            }
        }
    }
    return err;
}
