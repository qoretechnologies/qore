/*
    BarewordNode.cpp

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
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/qore_enum_decl_private.h"

// object takes over ownership of str
BarewordNode::BarewordNode(const QoreProgramLocation* loc, char *c_str)
        : ParseNoEvalNode(loc, NT_BAREWORD), str(c_str), finalized(false) {
}

BarewordNode::~BarewordNode() {
   if (str)
      free(str);
}

// get string representation (for %n and %N), foff is for multi-line formatting offset, -1 = no line breaks
// the ExceptionSink is only needed for QoreObject where a method may be executed
// use the QoreNodeAsStringHelper class (defined in QoreStringNode.h) instead of using these functions directly
// returns -1 for exception raised, 0 = OK
int BarewordNode::getAsString(QoreString &qstr, int foff, ExceptionSink *xsink) const {
    qstr.sprintf("%s '%s' (%p)", getTypeName(), str ? str : "<null>", this);
    return 0;
}

// if del is true, then the returned QoreString * should be deleted, if false, then it must not be
QoreString *BarewordNode::getAsString(bool &del, int foff, ExceptionSink *xsink) const {
    del = true;
    QoreString *rv = new QoreString();
    getAsString(*rv, foff, xsink);
    return rv;
}

// returns the data type
qore_type_t BarewordNode::getType() const {
    return NT_BAREWORD;
}

// returns the type name as a c string
const char *BarewordNode::getTypeName() const {
    return "bareword";
}

QoreStringNode *BarewordNode::makeQoreStringNode() {
    assert(str);
    int len = strlen(str);
    QoreStringNode *qstr = new QoreStringNode(str, len, len + 1, QCS_DEFAULT);
    str = 0;
    return qstr;
}

char *BarewordNode::takeString() {
    assert(str);
    char *p = str;
    str = 0;
    return p;
}

int BarewordNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    //printd(5, "BarewordNode::parseInitImpl() this: %p str: %s\n", this, str);
    bool found = false;
    QoreValue n;
    if (parse_context.enum_ctx) {
        // in the value of a member of an enum, a bare member name of the enum names its member before any variable
        // or other constant (qore#9207)
        n = parse_context.enum_ctx->parseResolveMemberBareword(loc, str, parse_context.typeInfo, found);
        if (found) {
            // the value is the member's (an enum value), which needs no parse initialization
            val = n.refSelf();
            deref(nullptr);
            return val.isNothing() ? -1 : 0;
        }
    }
    if (parse_context.class_ctx && parse_get_class() != parse_context.class_ctx) {
        QoreParseClassHelper qpch(const_cast<QoreClass*>(parse_context.class_ctx));
        n = qore_root_ns_private::parseResolveBareword(loc, str, parse_context.typeInfo, found);
    } else {
        n = qore_root_ns_private::parseResolveBareword(loc, str, parse_context.typeInfo, found);
    }
    if (!found) {
        // parse exception already raised
        return -1;
    }
    // Save the typeInfo from the constant lookup (e.g., for object constants
    // whose values are NOTHING in AOT modules but have correct type metadata).
    // Do not override a VarRefNode's parse type: VarRefNode::parseInitImpl() chooses
    // read (declared) vs. lvalue (narrowed) type based on PF_FOR_ASSIGNMENT (qore#10455).
    const QoreTypeInfo* constantTypeInfo = n.getType() != NT_VARREF ? parse_context.typeInfo : nullptr;
    parse_context.typeInfo = nullptr;
    int err = parse_init_value(n, parse_context);
    // Restore the constant's typeInfo if it was set — the constant's declared type
    // takes priority over the value's runtime type (which may be NOTHING for
    // unserialized object constants in AOT modules).
    if (constantTypeInfo) {
        parse_context.typeInfo = constantTypeInfo;
        // a class member declared as a reference is read as the value that the reference names, of whatever type it is
        // (see VarRefNode::parseNoteNarrowedType()); only the type found for the name here is the declared one, which
        // the enclosing operator chooses its form by: the member's own node has no type for a reference (see
        // QoreMemberInfoBase::parseGetTypeInfo())
        if (QoreTypeInfo::isReference(constantTypeInfo)) {
            ParseNarrowedTypeScope::note(false);
        }
    }
    val = n;
    deref(nullptr);
    return err;
}
