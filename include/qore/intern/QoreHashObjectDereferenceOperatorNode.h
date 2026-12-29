/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreHashObjectDereferenceOperatorNode.h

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

#ifndef _QORE_QOREHASHOBJECTDEREFERENCEOPERATORNODE_H

#define _QORE_QOREHASHOBJECTDEREFERENCEOPERATORNODE_H


#include <atomic>
//! Warns when a hash member is converted directly to bool by a condition expression
DLLLOCAL void qore_warn_hash_member_truth_test(QoreProgram* pgm, const QoreValue& condition);

//! Returns the member or the slice \a key of the value that the reference \a ref names (qore#6662)
DLLLOCAL QORE_INTERN_NOINLINE QORE_INTERN_COLD QoreValue qore_hash_object_deref_through_reference(const QoreValue& ref,
        const QoreValue& key, ExceptionSink* xsink);

// final: qore_exact_node_cast() tests it by its exact type on the lvalue and reference paths
class QoreHashObjectDereferenceOperatorNode final : public QoreBinaryOperatorNode<> {
OP_COMMON
public:
    //! the keys of the lvalue path that ends with this step, if they are evaluated before it is resolved
    /** computed from the path the first time that it is resolved (LValueHelper::evalPathKeys(), qore#5753) */
    mutable QoreLValuePathKeyCache lvalue_path_keys;

protected:
    const QoreTypeInfo* typeInfo;
    const QoreTypeInfo* ownerTypeInfo = nullptr;
    //! the key operand is a list at parse time, so the expression is a slice
    bool slice = false;
    //! true if parsed from brace indexing (h{k}) rather than dot syntax (h.k) (qore#9710)
    bool braces = false;

    DLLLOCAL QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override;

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) override;

public:
    DLLLOCAL QoreHashObjectDereferenceOperatorNode(const QoreProgramLocation* loc, QoreValue left, QoreValue right,
            const QoreTypeInfo* n_typeInfo = nullptr, bool n_braces = false)
            : QoreBinaryOperatorNode<>(loc, left, right), typeInfo(n_typeInfo), braces(n_braces) {
    }

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const override {
        return typeInfo;
    }

    DLLLOCAL const QoreTypeInfo* getOwnerTypeInfo() const {
        return ownerTypeInfo;
    }

    //! Returns true if the key operand is a list at parse time, so the expression is a slice (a hash, not a member)
    DLLLOCAL bool isSlice() const {
        return slice;
    }

    //! Returns true if parsed from brace indexing (h{k}) rather than dot syntax (h.k) (qore#9710)
    DLLLOCAL bool isBraces() const {
        return braces;
    }

    //! Returns the value of the operator for the evaluated operands \a l and \a r, as evalImpl() gives it
    /** A hash gives the value of the key (or a slice for a list of keys), an object the member (through
        memberGate() and its accessors), any other value no value.  The source of a weak assignment whose path an lvalue
        cannot take reads the rest of the path with it (qore#7351).
    */
    DLLLOCAL static QoreValue evalOnValues(const QoreValue l, const QoreValue r, ExceptionSink* xsink);

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink* xsink) const override {
        return copyBackgroundExplicit<QoreHashObjectDereferenceOperatorNode>(xsink);
    }
};

#endif
