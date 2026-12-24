/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreHashMapOperatorNode.h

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

#ifndef _QORE_QOREHASHMAPOPERATORNODE_H
#define _QORE_QOREHASHMAPOPERATORNODE_H

#include "qore/intern/AbstractIteratorHelper.h"

class QoreHashMapOperatorNode : public QoreNOperatorNodeBase<3> {
public:
    //! true if the operand of the given index is evaluated for each element as a statement of its own: it can create
    //! a temporary besides its value whose release can be observed (qore#6288, qore_expr_may_create_observable_temp())
    DLLLOCAL bool elementScope(unsigned i) const {
        return element_scopes.get() & (1u << i);
    }

    //! returns the element scope flags: a bit for each operand, by index (see elementScope())
    DLLLOCAL uint8_t elementScopes() const {
        return element_scopes.get();
    }

private:
    //! a bit for each operand, by index (see elementScope())
    QoreElementScopeFlags element_scopes;

    //! decides the element scope flags of the operator given (q_element_scope_decider_t)
    DLLLOCAL static void decideElementScopes(AbstractQoreNode* op);

    template <bool Lexical>
    friend class QoreGenericHashMapOperatorNode;

public:
    DLLLOCAL static QoreHashMapOperatorNode* create(LexicalSemanticPolicy policy, const QoreProgramLocation* loc,
        QoreValue p0, QoreValue p1, QoreValue p2);
    DLLLOCAL QoreHashMapOperatorNode(const QoreProgramLocation* loc, QoreValue p0, QoreValue p1, QoreValue p2) :
        QoreNOperatorNodeBase<3>(loc, p0, p1, p2) {
    }

    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const;
    DLLLOCAL virtual int getAsString(QoreString& str, int foff, ExceptionSink* xsink) const;

    // returns the type name as a c string
    DLLLOCAL virtual const char* getTypeName() const {
        return map_str.getBuffer();
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink* xsink) const {
        // the key and value expressions are evaluated for each element with the operator's implicit arguments
        ValueHolder n_e0(copy_value_and_resolve_lvar_refs_bound_implicit(e[0], xsink), xsink);
        if (*xsink)
            return nullptr;
        ValueHolder n_e1(copy_value_and_resolve_lvar_refs_bound_implicit(e[1], xsink), xsink);
        if (*xsink)
            return nullptr;
        ValueHolder n_e2(copy_value_and_resolve_lvar_refs(e[2], xsink), xsink);
        if (*xsink)
            return nullptr;
        auto* node = createBackgroundCopy(n_e0.release(), n_e1.release(), n_e2.release());
        node->returnTypeInfo = returnTypeInfo;
        return node;
    }

    //! Compute the map operator's return type.
    /** @param expectedTypeInfo optional lvalue hint (see
        QoreParseContext::expected_type_info) — applied only when
        expTypeInfo2 is auto/untyped so caller-supplied hash targets
        can narrow through maps whose body inference degrades through
        auto-typed iterators.
        @param can_drop true if the operator can give no value for a source with a value (a condition that a single
        value does not meet, qore#9870) */
    DLLLOCAL static const QoreTypeInfo* setReturnTypeInfo(const QoreTypeInfo*& returnTypeInfo,
            const QoreTypeInfo* expTypeInfo2, const QoreTypeInfo* iteratorTypeInfo,
            const QoreTypeInfo* expectedTypeInfo = nullptr, bool can_drop = false);

    DLLLOCAL virtual bool hasEffectAsRoot() const {
        return true;
    }

    inline DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const {
        return returnTypeInfo;
    }

protected:
    //! Evaluates the operator; \a Generic is true if its result type has a type parameter (issue #5988)
    template <bool Lexical, bool Generic = false>
    DLLLOCAL QoreValue evalCommon(bool& needs_deref, ExceptionSink* xsink) const;
    const QoreTypeInfo* returnTypeInfo = nullptr;

    DLLLOCAL static QoreString& map_str;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;

    /* Destructor
    */
    DLLLOCAL virtual ~QoreHashMapOperatorNode() {
    }

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context);

    template <bool Lexical, bool Generic = false>
    DLLLOCAL QoreValue mapIterator(AbstractIteratorHelper& h, ExceptionSink* xsink) const;

    DLLLOCAL QoreHashNode* getNewHash() const;

    //! Returns a new hash for the result with the type argument of the call in place of the type parameter
    /** For an operator whose result type has a type parameter (issue #5988)
    */
    DLLLOCAL QoreHashNode* getNewGenericHash() const;

    //! Returns a new operator of the class of this operator with the given operands for a background expression
    DLLLOCAL virtual QoreHashMapOperatorNode* createBackgroundCopy(QoreValue p0, QoreValue p1, QoreValue p2) const {
        return create(getSemanticPolicy(), loc, p0, p1, p2);
    }
};

//! A hash map operator whose result type has a type parameter
/** Its result has the type argument of the call in place of the type parameter; an operator is replaced by this
    class when it is parsed, so the other operators keep their code path (issue #5988).  \a Lexical is the
    lexical semantic policy of the operator, as for the other operators.
*/
template <bool Lexical>
class QoreGenericHashMapOperatorNode : public QoreHashMapOperatorNode {
public:
    //! Takes over the operands and the parse state of the given operator
    DLLLOCAL QoreGenericHashMapOperatorNode(QoreHashMapOperatorNode& old);

    //! Creates an operator for a background expression
    DLLLOCAL QoreGenericHashMapOperatorNode(const QoreProgramLocation* loc, QoreValue p0, QoreValue p1,
            QoreValue p2);

protected:
    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;

    DLLLOCAL virtual QoreHashMapOperatorNode* createBackgroundCopy(QoreValue p0, QoreValue p1, QoreValue p2) const;
};

#endif // QOREHASHMAPOPERATORNODE_H
