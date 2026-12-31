/*
    SelfVarrefNode.cpp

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

#include "qore/intern/QoreClosureNode.h"
#include "qore/intern/RuntimeConfig.h"

// get string representation (for %n and %N), foff is for multi-line formatting offset, -1 = no line breaks
// the ExceptionSink is only needed for QoreObject where a method may be executed
// use the QoreNodeAsStringHelper class (defined in QoreStringNode.h) instead of using these functions directly
// returns -1 for exception raised, 0 = OK
int SelfVarrefNode::getAsString(QoreString& qstr, int foff, ExceptionSink* xsink) const {
    qstr.sprintf("in-object variable reference '%s' (%p)", str ? str : "<null>", this);
    return 0;
}

// if del is true, then the returned QoreString * should be deleted, if false, then it must not be
QoreString* SelfVarrefNode::getAsString(bool& del, int foff, ExceptionSink* xsink) const {
    del = true;
    QoreString* rv = new QoreString;
    getAsString(*rv, foff, xsink);
    return rv;
}

// returns the type name as a c string
const char* SelfVarrefNode::getTypeName() const {
    return "in-object variable reference";
}

QoreValue SelfVarrefNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

QoreValue SelfVarrefNode::evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    assert(needs_deref);
    QoreValue v = evalValue(rc, xsink);
    // the read gives the code a reference of its own: the value is a temporary of the statement, which holds it until
    // it ends, as the other execution modes keep the result of LoadSelfMember (see VarRefNode::evalImpl())
    if (!*xsink) {
        QoreStatementTempScope::holdRead(this, v, xsink);
    }
    return v;
}

QoreValue SelfVarrefNode::evalCallArg(ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalValue(rc, xsink);
}

QoreValue SelfVarrefNode::evalValue(RuntimeConfig& rc, ExceptionSink* xsink) const {
    QoreObject* obj = rc.getObject() ? rc.getObject() : runtime_get_stack_object();
    assert(obj);
    if (qore_closure_self_context(obj) && qore_object_private::get(*obj)->checkClosureSelfValid(xsink)) {
        return QoreValue();
    }

    // issue 3523: evaluate in case the value is a reference
    ValueHolder val(qore_object_private::get(*obj)->getReferencedMemberForSelf(str, xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    // the value here must always require a dereference; a weak reference reads as its target, as through "self."
    // (qore#9601)
    return qore_read_member_value(val, xsink);
}

char* SelfVarrefNode::takeString() {
    assert(str);
    char* p = str;
    str = nullptr;
    return p;
}

int SelfVarrefNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    printd(5, "SelfVarrefNode::parseInit() SELF_REF '%s' oflag=%p\n", str, parse_context.oflag);
    int err = 0;
    if (parse_context.pflag & PF_CONST_EXPRESSION) {
        parseException(*loc, "ILLEGAL-MEMBER-REFERENCE", "member '%s' referenced illegally in an expression " \
            "executed at parse time to initialize a constant value", str);
        err = -1;
    }

    if (!parse_context.oflag) {
        parse_error(*loc, "cannot reference member \"%s\" when not in an object context", str);
        if (!err) {
            err = -1;
        }
    } else {
        if (qore_class_private::parseCheckInternalMemberAccess(parse_get_class(), str, parse_context.typeInfo, loc,
                parse_context.pflag)
            && !err) {
            err = -1;
        }
        returnTypeInfo = parse_context.typeInfo;
        // a member declared as a reference is read as the value that the reference names, of whatever type it is (see
        // VarRefNode::parseNoteNarrowedType())
        if (QoreTypeInfo::isReference(returnTypeInfo)) {
            ParseNarrowedTypeScope::note(false);
        }
        // a member reference needs an object (qore#8987)
        QoreParseObjectUseRecorder::parseUse();
        // a member used in its own initialization expression has no value yet (qore#526)
        QoreParseInitializerTarget::parseUse(parse_get_class(), str, loc);
    }
    return err;
}
