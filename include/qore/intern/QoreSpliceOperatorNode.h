/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreSpliceOperatorNode.h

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

#ifndef _QORE_QORESPLICEOPERATORNODE_H

#define _QORE_QORESPLICEOPERATORNODE_H

class QoreSpliceOperatorNode : public LValueOperatorNode {
public:
    DLLLOCAL static QoreSpliceOperatorNode* create(LexicalSemanticPolicy policy, const QoreProgramLocation* loc,
        QoreValue lvalue, QoreValue offset, QoreValue length, QoreValue replacement);

    DLLLOCAL QoreSpliceOperatorNode(const QoreProgramLocation* loc,
                                    QoreValue n_lvalue_exp, QoreValue n_offset_exp,
                                    QoreValue n_length_exp, QoreValue n_new_exp) :
        LValueOperatorNode(loc),
        lvalue_exp(n_lvalue_exp),
        offset_exp(n_offset_exp),
        length_exp(n_length_exp),
        new_exp(n_new_exp) {
    }

    DLLLOCAL virtual QoreString *getAsString(bool &del, int foff, ExceptionSink *xsink) const;

    DLLLOCAL virtual int getAsString(QoreString &str, int foff, ExceptionSink *xsink) const;

    // returns the type name as a c string
    DLLLOCAL virtual const char *getTypeName() const {
        return splice_str.getBuffer();
    }

    DLLLOCAL virtual bool hasEffect() const {
        return true;
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink *xsink) const {
        // the lvalue operand keeps its access path (issue #5723)
        ValueHolder n_lv(copy_lvalue_and_resolve_lvar_refs(lvalue_exp, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        ValueHolder n_of(copy_value_and_resolve_lvar_refs(offset_exp, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        ValueHolder n_ln(copy_value_and_resolve_lvar_refs(length_exp, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        ValueHolder n_nw(copy_value_and_resolve_lvar_refs(new_exp, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        return create(getSemanticPolicy(), get_runtime_location(), n_lv.release(), n_of.release(), n_ln.release(),
            n_nw.release());
    }

    DLLLOCAL QoreValue getLValue() const {
        return lvalue_exp;
    }

    DLLLOCAL QoreValue getOffset() const {
        return offset_exp;
    }

    DLLLOCAL QoreValue getLength() const {
        return length_exp;
    }

    DLLLOCAL QoreValue getNewValue() const {
        return new_exp;
    }

protected:
    QoreValue lvalue_exp, offset_exp, length_exp, new_exp;
    //! how the lvalue path is resolved, decided when the operation first runs (qore#7391)
    QoreStorePathMode store_mode;
    const QoreTypeInfo* returnTypeInfo = nullptr;

    DLLLOCAL static QoreString& splice_str;

    template <bool Lexical>
    DLLLOCAL QoreValue evalCommon(bool& needs_deref, ExceptionSink* xsink) const;

    //! splices the list, string or binary that \a val holds; \a converted is the value that the last round of a retry
    //! converted, which the operation does not use (qore#7391)
    /** @return 0 if the operation was made (\a rv holds the value of the expression then), -1 if not
    */
    template <bool Lexical>
    DLLLOCAL int spliceOn(LValueHelper& val, QoreValue converted, ValueEvalOptimizedRefHolder& eoffset,
            ValueEvalOptimizedRefHolder& elength, ValueEvalOptimizedRefHolder& exp,
            ReferenceHolder<QoreListNode>& holder, QoreValue& rv, ExceptionSink* xsink) const;
    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;

    DLLLOCAL ~QoreSpliceOperatorNode() {
        // only a node deleted without being released holds values here; see derefImpl()
        lvalue_exp.discard(nullptr);
        offset_exp.discard(nullptr);
        length_exp.discard(nullptr);
        new_exp.discard(nullptr);
    }

    //! Releases the operands with the caller's exception sink; see QoreSingleExpressionOperatorNode::derefImpl()
    DLLLOCAL virtual bool derefImpl(ExceptionSink* xsink) {
        lvalue_exp.discard(xsink);
        lvalue_exp = QoreValue();
        offset_exp.discard(xsink);
        offset_exp = QoreValue();
        length_exp.discard(xsink);
        length_exp = QoreValue();
        new_exp.discard(xsink);
        new_exp = QoreValue();
        return LValueOperatorNode::derefImpl(xsink);
    }

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context);

    DLLLOCAL virtual const QoreTypeInfo *getTypeInfo() const {
        return returnTypeInfo;
    }
};

#endif
