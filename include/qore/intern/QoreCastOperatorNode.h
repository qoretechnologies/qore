/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreCastOperatorNode.h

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

#ifndef _QORE_QORECASTOPERATORNODE_H

#define _QORE_QORECASTOPERATORNODE_H

#include "qore/intern/qore_string_private.h"
class QoreParseCastOperatorNode : public QoreSingleExpressionOperatorNode<> {
friend class QoreCastOperatorNode;
public:
    DLLLOCAL QoreParseCastOperatorNode(const QoreProgramLocation* loc, QoreParseTypeInfo* pti, QoreValue exp,
            bool explicit_cast = true)
            : QoreSingleExpressionOperatorNode<>(loc, exp), pti(pti), explicit_cast(explicit_cast) {
    }

    // type is unknown before resolution
    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const {
        return anyTypeInfo;
    }

    DLLLOCAL virtual ~QoreParseCastOperatorNode() {
        delete pti;
    }

    DLLLOCAL virtual QoreString* getAsString(bool &del, int foff, ExceptionSink *xsink) const;

    DLLLOCAL virtual int getAsString(QoreString &str, int foff, ExceptionSink *xsink) const;

    // returns the type name as a c string
    DLLLOCAL virtual const char* getTypeName() const {
        return cast_str.getBuffer();
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink *xsink) const {
        assert(false);
        return nullptr;
    }

protected:
    DLLLOCAL static QoreString& cast_str;
    QoreParseTypeInfo* pti;
    bool explicit_cast;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
        assert(false);
        return QoreValue();
    }

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context);
};

class QoreCastOperatorNode : public QoreSingleExpressionOperatorNode<> {
public:
    DLLLOCAL QoreCastOperatorNode(const QoreProgramLocation* loc, QoreValue exp)
            : QoreSingleExpressionOperatorNode<>(loc, exp) {
        setCastOperator();
    }

    DLLLOCAL virtual ~QoreCastOperatorNode() = default;

    DLLLOCAL QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const {
        del = false;
        return &QoreParseCastOperatorNode::cast_str;
    }

    DLLLOCAL virtual int getAsString(QoreString &str, int foff, ExceptionSink *xsink) const {
        qore_string_private::get(str)->concatAsciiName(QoreParseCastOperatorNode::cast_str);
        return 0;
    }

    // returns the type name as a c string
    DLLLOCAL virtual const char* getTypeName() const {
        return QoreParseCastOperatorNode::cast_str.getBuffer();
    }

    // checks if the value matches the expected type
    DLLLOCAL virtual int checkValue(ExceptionSink* xsink, const QoreValue& val, bool lvalue) const = 0;

    //! Performs the cast on a pre-evaluated inner value (used by IR/JIT runtime).
    //! Returns the cast result with a new reference; caller owns the result.
    DLLLOCAL virtual QoreValue castValue(QoreValue inner, ExceptionSink* xsink) const = 0;

    //! Returns the or_nothing flag for this cast operator (used for AOT serialization)
    DLLLOCAL virtual bool isOrNothing() const = 0;

    //! Returns the cast target type info (used for AOT serialization)
    DLLLOCAL const QoreTypeInfo* getCastTypeInfo() const {
        return getTypeInfo();
    }

    //! Returns the type whose type parameters are resolved when the cast runs
    /** The same as getCastTypeInfo(), except for a cast to a class type with type arguments, which the object is checked
        against after its class
    */
    DLLLOCAL virtual const QoreTypeInfo* getRuntimeCastTypeInfo() const {
        return getTypeInfo();
    }

    //! The type of the value is the one that the cast names, also if the type of the operand is only inferred
    /** The exception is a cast that returns no value for an operand without a value although \a ti has none (with
        \c PO_BROKEN_CAST, or as its type is not an "or nothing" type)
    */
    DLLLOCAL virtual bool parseTypeDependsOnOperands(const QoreTypeInfo* ti) const;

protected:
    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
        return 0;
    }
};

class QoreScalarCastOperatorNode : public QoreCastOperatorNode {
public:
    DLLLOCAL QoreScalarCastOperatorNode(const QoreProgramLocation* loc, const QoreTypeInfo* typeInfo, QoreValue exp,
            bool or_nothing)
            : QoreCastOperatorNode(loc, exp), typeInfo(typeInfo), or_nothing(or_nothing) {
    }

    DLLLOCAL virtual ~QoreScalarCastOperatorNode() = default;

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const {
        return typeInfo;
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink* xsink) const {
        ValueHolder n_exp(copy_value_and_resolve_lvar_refs(exp, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        return new QoreScalarCastOperatorNode(loc, typeInfo, n_exp.release(), or_nothing);
    }

    // checks if the value matches the expected type
    DLLLOCAL virtual int checkValue(ExceptionSink* xsink, const QoreValue& val, bool lvalue) const;

    DLLLOCAL virtual QoreValue castValue(QoreValue inner, ExceptionSink* xsink) const;

    DLLLOCAL virtual bool isOrNothing() const {
        return or_nothing;
    }

    DLLLOCAL static bool isSupportedCastType(const QoreTypeInfo* typeInfo);

    DLLLOCAL static const QoreTypeInfo* getConversionTypeInfo(const QoreTypeInfo* typeInfo, bool or_nothing);

    DLLLOCAL static QoreValue castValueToType(const QoreTypeInfo* typeInfo, bool or_nothing, QoreValue inner,
            ExceptionSink* xsink);

protected:
    template <bool Lexical>
    DLLLOCAL QoreValue castValueImpl(QoreValue inner, ExceptionSink* xsink) const;

    template <bool Lexical>
    DLLLOCAL int checkValueImpl(ExceptionSink* xsink, const QoreValue& val, bool lvalue) const;

    template <bool Lexical>
    DLLLOCAL static QoreValue castValueToTypeImpl(const QoreTypeInfo* typeInfo, bool or_nothing,
            QoreValue inner, ExceptionSink* xsink, LexicalSemanticPolicy policy);

    const QoreTypeInfo* typeInfo;
    bool or_nothing;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;
};

//! Checks an object that is cast to a class type with type arguments against them
/** The object is accepted if an assignment to a variable of the type accepts it, and the error is that of the
    assignment.  A deleted object is not refused, as by a cast to a class without type arguments.

    @param xsink an exception is raised here if the object does not have the type
    @param type the type of the cast without type parameters; one without type arguments accepts the object
    @param val an object whose class was checked against the class of the type

    @return 0 if the object has the type, -1 if an exception was raised
*/
DLLLOCAL int qore_check_class_cast_type_args(ExceptionSink* xsink, const QoreTypeInfo* type, const QoreValue& val);

class QoreClassCastOperatorNode : public QoreCastOperatorNode {
public:
    //! creates the node
    /** @param cast_type the type of the cast: with a class, it is only used if it has type arguments, which the object
        is checked against, or type parameters, which are substituted when the cast runs; without one, it is the
        placeholder of the class that is resolved when the cast runs, or nullptr for cast<object>.  A class with type
        arguments is no placeholder in source code; the cast raises an exception if a compiled file names one that the
        program does not have
    */
    DLLLOCAL QoreClassCastOperatorNode(const QoreProgramLocation* loc, const QoreClass* qc, QoreValue exp,
            bool or_nothing, const QoreTypeInfo* cast_type = nullptr)
            : QoreCastOperatorNode(loc, exp), qc(qc),
            generic_type(qc && (QoreTypeInfo::getParameterizedClassType(cast_type)
                || qore_type_contains_type_parameter(cast_type)) ? cast_type : nullptr),
            or_nothing(or_nothing), deferred_type(qc ? nullptr : cast_type) {
        assert(!deferred_type || qore_type_info_is_aot_deferred(deferred_type));
    }

    DLLLOCAL virtual ~QoreClassCastOperatorNode() = default;

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const {
        return qc ? qc->getTypeInfo() : (deferred_type ? deferred_type : objectTypeInfo);
    }

    DLLLOCAL virtual const QoreTypeInfo* getRuntimeCastTypeInfo() const {
        return generic_type ? generic_type : getTypeInfo();
    }

    //! Returns the type of the cast if it has type arguments or type parameters, or nullptr
    DLLLOCAL const QoreTypeInfo* getGenericTypeInfo() const {
        return generic_type;
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink *xsink) const {
        ValueHolder n_exp(copy_value_and_resolve_lvar_refs(exp, xsink), xsink);
        if (*xsink)
            return nullptr;
        return new QoreClassCastOperatorNode(loc, qc, n_exp.release(), or_nothing, qc ? generic_type : deferred_type);
    }

    //! Class reference for both serialized expressions and native AOT slots
    DLLLOCAL std::string getClassRef() const;

    // checks if the value matches the expected type
    DLLLOCAL virtual int checkValue(ExceptionSink* xsink, const QoreValue& val, bool lvalue) const;

    DLLLOCAL virtual QoreValue castValue(QoreValue inner, ExceptionSink* xsink) const;

    DLLLOCAL virtual bool isOrNothing() const { return or_nothing; }

protected:
    const QoreClass* qc;
    //! the type of the cast if it has type arguments or type parameters, which are substituted when the cast runs
    const QoreTypeInfo* generic_type;
    bool or_nothing;
    // A named type from the source manifest is distinct from the unrestricted cast<object>.
    const QoreTypeInfo* deferred_type;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;
};

class QoreHashDeclCastOperatorNode : public QoreCastOperatorNode {
public:
    DLLLOCAL QoreHashDeclCastOperatorNode(const QoreProgramLocation* loc, const TypedHashDecl* hd, QoreValue exp,
            bool or_nothing)
            : QoreCastOperatorNode(loc, exp), hd(hd), or_nothing(or_nothing),
            concrete_hd(hd && !qore_type_contains_type_parameter(hd->getTypeInfo()) ? hd : nullptr) {
    }

    DLLLOCAL QoreHashDeclCastOperatorNode(const QoreProgramLocation* loc, const char* dynamic_hashdecl_name,
            QoreValue exp, bool or_nothing)
            : QoreCastOperatorNode(loc, exp), hd(nullptr),
              dynamic_hashdecl_name(dynamic_hashdecl_name ? dynamic_hashdecl_name : ""),
              or_nothing(or_nothing) {
    }

    DLLLOCAL virtual ~QoreHashDeclCastOperatorNode() = default;

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const {
        return hd ? hd->getTypeInfo() : hashTypeInfo;
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink *xsink) const {
        ValueHolder n_exp(copy_value_and_resolve_lvar_refs(exp, xsink), xsink);
        if (*xsink)
            return nullptr;
        if (isDynamicHashDeclCast()) {
            return new QoreHashDeclCastOperatorNode(loc, dynamic_hashdecl_name.c_str(), n_exp.release(),
                or_nothing);
        }
        return new QoreHashDeclCastOperatorNode(loc, hd, n_exp.release(), or_nothing);
    }

    // checks if the value matches the expected type
    DLLLOCAL virtual int checkValue(ExceptionSink* xsink, const QoreValue& val, bool lvalue) const;

    DLLLOCAL virtual QoreValue castValue(QoreValue inner, ExceptionSink* xsink) const;

    DLLLOCAL virtual bool isOrNothing() const { return or_nothing; }

    DLLLOCAL bool isDynamicHashDeclCast() const {
        return !hd && !dynamic_hashdecl_name.empty();
    }

    DLLLOCAL const std::string& getDynamicHashDeclName() const {
        return dynamic_hashdecl_name;
    }

    //! Returns the hashdecl of the cast as parsed, which can have type parameters, or nullptr
    DLLLOCAL const TypedHashDecl* getHashDecl() const {
        return hd;
    }

    //! Returns the hashdecl that every evaluation of the cast converts to, or nullptr if it is resolved each time
    DLLLOCAL const TypedHashDecl* getConcreteHashDecl() const {
        return concrete_hd;
    }

protected:
    template <bool Lexical>
    DLLLOCAL QoreValue castValueImpl(QoreValue inner, ExceptionSink* xsink) const;

    template <bool Lexical>
    DLLLOCAL QoreValue evalImplInternal(bool& needs_deref, ExceptionSink* xsink) const;

    const TypedHashDecl* hd;
    std::string dynamic_hashdecl_name;
    bool or_nothing;
    //! the hashdecl of the cast if it has no type parameters, else nullptr
    /** A hashdecl with type parameters (hash<HD<U>> in generic code) is resolved when the cast is evaluated, with the
        type parameters substituted by the types of the running instantiation, as is a hashdecl deferred at parse time
        (qore#5720); a non-generic cast finds its hashdecl here with the one test it made before
    */
    const TypedHashDecl* concrete_hd = nullptr;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;
};

class QoreComplexHashCastOperatorNode : public QoreCastOperatorNode {
public:
    DLLLOCAL QoreComplexHashCastOperatorNode(const QoreProgramLocation* loc, const QoreTypeInfo* typeInfo,
            QoreValue exp, bool or_nothing)
            : QoreCastOperatorNode(loc, exp), typeInfo(typeInfo), or_nothing(or_nothing),
            needs_substitution(qore_type_contains_type_parameter(typeInfo)) {
    }

    DLLLOCAL virtual ~QoreComplexHashCastOperatorNode() = default;

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const {
        return typeInfo;
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink *xsink) const {
        ValueHolder n_exp(copy_value_and_resolve_lvar_refs(exp, xsink), xsink);
        if (*xsink)
            return nullptr;
        assert(typeInfo);
        return new QoreComplexHashCastOperatorNode(loc, typeInfo, n_exp.release(), or_nothing);
    }

    // checks if the value matches the expected type
    DLLLOCAL virtual int checkValue(ExceptionSink* xsink, const QoreValue& val, bool lvalue) const;

    DLLLOCAL virtual QoreValue castValue(QoreValue inner, ExceptionSink* xsink) const;

    DLLLOCAL virtual bool isOrNothing() const { return or_nothing; }

protected:
    template <bool Lexical>
    DLLLOCAL QoreValue castValueImpl(QoreValue inner, ExceptionSink* xsink) const;

    template <bool Lexical>
    DLLLOCAL QoreValue evalImplInternal(bool& needs_deref, ExceptionSink* xsink) const;

    //! Returns the type the value is converted to: the cast type with the type parameters of the running
    //! instantiation substituted in generic code (qore#5720)
    DLLLOCAL const QoreTypeInfo* getRuntimeTypeInfo() const {
        return needs_substitution ? qore_substitute_type_params(typeInfo, qore_get_current_receiver_type_info())
            : typeInfo;
    }

    const QoreTypeInfo* typeInfo;
    bool or_nothing;
    //! true if the type has type parameters (generic code); see NewComplexHashNode::needs_substitution
    bool needs_substitution;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;
};

class QoreComplexListCastOperatorNode : public QoreCastOperatorNode {
public:
    DLLLOCAL QoreComplexListCastOperatorNode(const QoreProgramLocation* loc, const QoreTypeInfo* typeInfo,
            QoreValue exp, bool or_nothing)
            : QoreCastOperatorNode(loc, exp), typeInfo(typeInfo), or_nothing(or_nothing),
            needs_substitution(qore_type_contains_type_parameter(typeInfo)) {
    }

    DLLLOCAL virtual ~QoreComplexListCastOperatorNode() = default;

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const {
        return typeInfo;
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink* xsink) const {
        ValueHolder n_exp(copy_value_and_resolve_lvar_refs(exp, xsink), xsink);
        if (*xsink)
            return nullptr;
        return new QoreComplexListCastOperatorNode(loc, typeInfo, n_exp.release(), or_nothing);
    }

    // checks if the value matches the expected type
    DLLLOCAL virtual int checkValue(ExceptionSink* xsink, const QoreValue& val, bool lvalue) const;

    DLLLOCAL virtual QoreValue castValue(QoreValue inner, ExceptionSink* xsink) const;

    DLLLOCAL virtual bool isOrNothing() const { return or_nothing; }

protected:
    template <bool Lexical>
    DLLLOCAL QoreValue castValueImpl(QoreValue inner, ExceptionSink* xsink) const;

    template <bool Lexical>
    DLLLOCAL QoreValue evalImplInternal(bool& needs_deref, ExceptionSink* xsink) const;

    //! Returns the type the value is converted to: the cast type with the type parameters of the running
    //! instantiation substituted in generic code (qore#5720)
    DLLLOCAL const QoreTypeInfo* getRuntimeTypeInfo() const {
        return needs_substitution ? qore_substitute_type_params(typeInfo, qore_get_current_receiver_type_info())
            : typeInfo;
    }

    const QoreTypeInfo* typeInfo;
    bool or_nothing;
    //! true if the type has type parameters (generic code); see NewComplexHashNode::needs_substitution
    bool needs_substitution;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;
};

class QoreEnumCastOperatorNode : public QoreCastOperatorNode {
public:
    DLLLOCAL QoreEnumCastOperatorNode(const QoreProgramLocation* loc, const QoreEnumDecl* ed,
            const QoreTypeInfo* typeInfo, QoreValue exp, bool or_nothing)
            : QoreCastOperatorNode(loc, exp), ed(ed), typeInfo(typeInfo), or_nothing(or_nothing) {
    }

    DLLLOCAL virtual ~QoreEnumCastOperatorNode() = default;

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const {
        return typeInfo;
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink* xsink) const {
        ValueHolder n_exp(copy_value_and_resolve_lvar_refs(exp, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        return new QoreEnumCastOperatorNode(loc, ed, typeInfo, n_exp.release(), or_nothing);
    }

    // checks if the value matches the expected type
    DLLLOCAL virtual int checkValue(ExceptionSink* xsink, const QoreValue& val, bool lvalue) const;

    DLLLOCAL virtual QoreValue castValue(QoreValue inner, ExceptionSink* xsink) const;

    DLLLOCAL virtual bool isOrNothing() const { return or_nothing; }

protected:
    const QoreEnumDecl* ed;
    const QoreTypeInfo* typeInfo;
    bool or_nothing;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;
};

//! Returns the node as a QoreCastOperatorNode if it is one, otherwise nullptr
/** The same result as dynamic_cast<const QoreCastOperatorNode*>(), from a flag that the QoreCastOperatorNode
    constructor sets, so that it covers all of its subclasses: a dynamic_cast searches the class hierarchy with string
    comparisons of the type names, which is too slow for the resolution of every lvalue.  Every node with
    NT_OPERATOR is a QoreOperatorNode.
*/
DLLLOCAL inline const QoreCastOperatorNode* qore_get_cast_operator_node(const AbstractQoreNode* n) {
    const QoreCastOperatorNode* rv = (n && n->getType() == NT_OPERATOR
            && static_cast<const QoreOperatorNode*>(n)->isCastOperator())
        ? static_cast<const QoreCastOperatorNode*>(n)
        : nullptr;
    assert(rv == dynamic_cast<const QoreCastOperatorNode*>(n));
    return rv;
}

#endif
