/* -*- indent-tabs-mode: nil -*- */
/*
    lvalue_ref.cpp

    POSIX thread library for Qore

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

#include "qore/Qore.h"
#include "qore/intern/lvalue_ref.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreClassIntern.h"

static bool compute_has_member_path(QoreValue n, QoreObject* self, const qore_class_private* cls) {
    if (self || cls) {
        return true;
    }
    while (true) {
        qore_type_t ntype = n.getType();
        if (ntype == NT_OPERATOR) {
            const AbstractQoreNode* node = n.getInternalNode();
            if (qore_exact_node_cast<QoreHashObjectDereferenceOperatorNode>(node)) {
                return true;
            }
            if (auto* sb = qore_exact_node_cast<QoreSquareBracketsOperatorNode>(node)) {
                n = sb->getLeft();
                continue;
            }
            return false;
        }
        return ntype == NT_SELF_VARREF;
    }
}

thread_local constinit bool QoreReferenceParamBindHelper::active = false;

const qore_class_private* lvalue_ref::getUseClass(const qore_class_private* use_cls) const {
    return (cls_own_use_only && (use_cls != cls || QoreReferenceParamBindHelper::active)) ? nullptr : cls;
}

//! returns true if the class context \a cls of a reference may only be applied where it is used in code of \a cls
/** For a path of another object's member (no \c self) whose first member step names no member that \a cls declares
    itself: a member that \a cls only inherits, or one that is not known when the reference is made (a list of keys,
    or a key that is not a string), whatever it resolves to
*/
static bool compute_cls_own_use_only(QoreValue n, QoreObject* self, const qore_class_private* cls) {
    if (self || !cls) {
        return false;
    }
    // the dereference closest to the root is the first member step
    const QoreHashObjectDereferenceOperatorNode* first = nullptr;
    while (n.getType() == NT_OPERATOR) {
        const AbstractQoreNode* node = n.getInternalNode();
        if (auto* hd = qore_exact_node_cast<QoreHashObjectDereferenceOperatorNode>(node)) {
            first = hd;
            n = hd->getLeft();
            continue;
        }
        if (auto* sb = qore_exact_node_cast<QoreSquareBracketsOperatorNode>(node)) {
            n = sb->getLeft();
            continue;
        }
        break;
    }
    if (!first) {
        return false;
    }
    // the key can be an inline short string: read it in either representation (qore#7038)
    QoreStringDataHelper key(first->getRight());
    if (!key) {
        return true;
    }
    const QoreMemberInfo* info = cls->members.find(key.c_str());
    return !info || info->getClass() != cls;
}

lvalue_ref::lvalue_ref(QoreValue lvexp, const QoreTypeInfo* typeInfo, QoreObject* self, const void* lvid,
        const qore_class_private* cls) : vexp(lvexp),
        typeInfo(QoreTypeInfo::hasType(typeInfo) ? qore_get_complex_reference_type(typeInfo) : nullptr), self(self),
        pgm(getProgram()), lvalue_id(lvid), cls(cls),
        has_member_path(compute_has_member_path(lvexp, self, cls)),
        cls_own_use_only(compute_cls_own_use_only(lvexp, self, cls)) {
    //printd(5, "lvalue_ref::lvalue_ref() this: %p vexp: %p self: %p pgm: %p\n", this, vexp, self, pgm);
    if (self)
        self->tRef();
    if (pgm) {
        pgm->depRef();
    }
}

lvalue_ref::lvalue_ref(const lvalue_ref& old) : vexp(old.vexp.refSelf()), typeInfo(old.typeInfo.get()), self(old.self),
        pgm(old.pgm), lvalue_id(old.lvalue_id), cls(old.cls), has_member_path(old.has_member_path),
        cls_own_use_only(old.cls_own_use_only) {
    //printd(5, "lvalue_ref::lvalue_ref() this: %p vexp: %p self: %p pgm: %p\n", this, vexp, self, pgm);
    if (self)
        self->tRef();
    if (pgm) {
        pgm->depRef();
    }
}

QoreReferenceProgramHelper::QoreReferenceProgramHelper(const lvalue_ref& r, ExceptionSink* xsink) : xsink(xsink) {
    QoreProgram* p = r.pgm;
    // the current Program, which the thread is in, and a Program that the current thread deletes (whose destructors
    // can use references to its lvalues while it deletes the Program's data) keep their data while the thread uses
    // them
    int tid;
    if (!p || !qore_reference_program_needs_entry(p, tid)) {
        return;
    }
    // the Program is allocated while the reference exists (see lvalue_ref::pgm); its teardown waits until the lvalue
    // has been used
    if (!qore_program_private::get(*p)->enterWithoutContext(tid)) {
        xsink->raiseException("PROGRAM-ERROR", "the Program of the lvalue that the reference refers to has "
            "already been deleted and therefore cannot be accessed at runtime");
        valid = false;
        return;
    }
    entry.pgm = p;
    entry.tid = tid;
}

QoreReferenceProgramHelper::~QoreReferenceProgramHelper() {
    if (entry.pgm) {
        qore_program_private::decThreadCount(*entry.pgm, entry.tid, xsink);
    }
}

bool lvalue_ref::scanReference(RSetHelper& rsh) {
    return scanNode(rsh, vexp);
}

bool lvalue_ref::scanNode(RSetHelper& rsh, QoreValue vexp) {
    //printd(5, "lvalue_ref::scanNode() vexp: %p %s\n", vexp, get_type_name(vexp));
    qore_type_t ntype = vexp.getType();
    if (ntype == NT_VARREF) {
        return vexp.get<VarRefNode>()->scanMembers(rsh);
    } else if (ntype == NT_OPERATOR) {
        QoreSquareBracketsOperatorNode* op = qore_exact_node_cast<QoreSquareBracketsOperatorNode>(vexp.getInternalNode());
        if (op) {
            assert(op->getRight().getType() == NT_INT);
            // we scan the whole list here because we have a reference to the list
            return scanNode(rsh, op->getLeft());
        } else {
            assert(vexp.get<QoreHashObjectDereferenceOperatorNode>());
            return scanNode(rsh, vexp.get<QoreHashObjectDereferenceOperatorNode>()->getLeft());
        }
    } else if (ntype == NT_REFERENCE) {
        return scanNode(rsh, vexp.get<ReferenceNode>()->priv->vexp);
    }
    /* other possibilities:
        - NT_CLASS_VARREF: does not need a scan - values are deleted when the Program is deleted
        - NT_SELF_VARREF: no strong reference is made to the object
    */
    return false;
}

bool lvalue_ref::needsScan() {
    // we always perform the scan
    return true;
}
