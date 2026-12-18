/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreLValue.h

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

#ifndef _QORE_INTERN_QORELVALUE_H

#define _QORE_INTERN_QORELVALUE_H


//! how an assignment stores the value it assigns
/** This selects the representation the lvalue takes, which decides both ownership and whether the
    deterministic garbage collector can see the resulting edge.
*/
enum class AssignmentMode : unsigned char {
    //! an ordinary strong reference; owned, and followed by the DGC scanner
    Normal = 0,
    //! a weak reference (the <tt>:=</tt> operator); not owned, and not followed by the scanner
    Weak = 1,
    //! an opaque reference (the \c \@= operator); owned, but NOT followed by the scanner
    /** A cycle running through an opaque reference cannot be collected by cycle detection; it is
        broken only by the holder releasing it or by the owning QoreProgram being torn down.
    */
    Opaque = 2,
    //! the value as it is, as the AST interpreter assigns the variable of a foreach loop each element of the list
    /** A weak reference stays a weak reference, so that the variable reads as its target without keeping it alive,
        and any other value is stored as with Normal; the assignment checks the type of the value as with Normal.
        Only the IR uses this mode, for the variable of a foreach loop (see QoreIRLowering).
    */
    Element = 3,
};

//! Every interface that can see an assignment mode carries the mode itself.
/** There is deliberately no helper here that makes an AssignmentMode out of a boolean.  A boolean
    cannot express Opaque, so one existed as a bridge for interfaces that still carried the
    pre-opaque flag -- and the remaining bridges were exactly where '@=' was compiled as ':=' and
    lost the ownership that distinguishes them.  A new store path must thread AssignmentMode through
    rather than reconstruct it from a flag; see AssignmentMode above.
*/
DLLLOCAL void check_lvalue_object_in_out(AbstractQoreNode* in, AbstractQoreNode* out);

//! Releases a value held by IR storage that marks the object it holds with a real reference
/** The slot of an object local in the IR interpreter and the native cache of one (QoreIRFunction::real_reference_locals
    and real_reference_ir_only_locals) mark the object they hold with a real reference, which is released with the
    value: an object is released with QoreObject::realDeref(), and any other value with QoreValue::discard().

    Such storage holds the value it is given as it is, and a value read through an opaque reference (the \c \@=
    operator) keeps its opaque representation, which carries one registration with the opaque target registry for
    its reference (QoreValue::opaqueRegister()).  The release must end that registration with the reference, as
    QoreValue::discard() does: a registration left over keeps the target in the registry after the object is freed,
    and the teardown of the Program that owns it (qore_program_private_base::clearOpaqueTargets()) then reads freed
    memory.  The value is NOTHING afterwards.
*/
DLLLOCAL void qore_release_real_reference_value(QoreValue& v, ExceptionSink* xsink);

//! Removes the value of a local variable that keeps its value in IR storage, as the remove operator removes it
/** As the AST interpreter removes the value of a variable (LocalVarValue::remove(), QoreLValue::remove()), the value
    that the storage holds is moved out as it is (a weak or opaque representation included) and the storage is left
    without a value; the object that IR storage marks with a real reference (\a real; see
    qore_release_real_reference_value()) loses the mark, as check_lvalue_object_in_out() takes it from the object of a
    variable.  A reference that the storage holds is not removed: the referenced lvalue is, as LocalVarValue::remove()
    removes it, and the storage keeps the reference (qore#7791).

    @param storage the IR storage of the local (the slot of the IR interpreter, the native cache)
    @param real true if the storage marks the object it holds with a real reference
    @param xsink for an exception raised by the remove of a referenced lvalue

    @return the value removed, with the reference that the storage held
*/
DLLLOCAL QoreValue qore_ir_remove_storage_value(QoreValue& storage, bool real, ExceptionSink* xsink);

template <typename U = qore_value_u>
#if defined(__GNUC__) || defined(__clang__)
class __attribute__((may_alias)) QoreLValue {
#else
class QoreLValue {
#endif
protected:
    // returns the old value just in case it needs to be dereferenced outside a lock
    template <class T, typename t, int nt>
    DLLLOCAL T* ensureUnique(AbstractQoreNode*& old) {
        assert(type == QV_Node);
        assert(assigned);
        assert(!old);

        if (!v.n) {
            return reinterpret_cast<T*>(v.n = new T);
        }

        if (v.n->getType() != nt) {
            t i = T::getValue(v.n);
            old = v.n;
            return reinterpret_cast<T*>(v.n = new T(i));
        }

        if (v.n->is_unique()) {
            return reinterpret_cast<T*>(v.n);
        }

        old = v.n;
        return reinterpret_cast<T*>((v.n = old->realCopy()));
    }

    DLLLOCAL void reset() {
        assert(!assigned || type != QV_Node || !v.n);
        if (assigned) {
            assigned = false;
            assert(!static_assignment);
        }
    }

    // Enum declarations contain only scalar member data; releasing them does not execute Qore code.
    DLLLOCAL void discardEnum() {
        if (assigned && type == QV_Enum && !static_assignment) {
            v.em->deref();
        }
    }

    DLLLOCAL QoreValue getInlineValue() const {
        assert(type == QV_Value);
        QoreSimpleValue sv;
        sv.setRawBits(v.qv);
        return QoreValue(sv);
    }

    DLLLOCAL void setInlineValue(QoreValue val) {
        assert(!val.hasNode());
        v.qv = val.rawBits();
        type = QV_Value;
    }

public:
    U v;
    valtype_t type : 4;
    bool fixed_type : 1;
    bool assigned : 1;

    // true if the assigned value was not referenced for the assignment
    // and therefore should not be dereferenced
    bool static_assignment : 1;

    // true if assigned to a closure
    bool is_closure : 1;

    //! true while a closure-bound variable's frame lends a real reference to the object the variable holds
    /** A local variable marks the object it holds with a real reference (check_lvalue_object_in_out()), which
        defers the recursive-reference scans started at that object.  A closure-bound variable does so only while the
        frame that created it holds it (lendRealReference() / revokeRealReference()): afterwards the variable's
        reference to its value can be part of a cycle.  See design/closure-bound-locals.md.
    */
    bool closure_lent : 1;

    DLLLOCAL QoreLValue() : type(QV_Node), fixed_type(false), assigned(false), static_assignment(false),
            is_closure(false), closure_lent(false) {
#ifdef DEBUG
        v.n = 0;
#endif
        reset();
    }

    DLLLOCAL QoreLValue(valtype_t t) : type(t), fixed_type(t != QV_Node), assigned(false), static_assignment(false),
            is_closure(false), closure_lent(false) {
#ifdef DEBUG
        if (t == QV_Node)
            v.n = 0;
#endif
        reset();
    }

    // fixed_type is assigned in set()
    DLLLOCAL QoreLValue(const QoreTypeInfo* typeInfo) : assigned(false), static_assignment(false), is_closure(false),
            closure_lent(false) {
#ifdef DEBUG
        type = QV_Bool;
#endif
        set(typeInfo);
    }

    DLLLOCAL QoreLValue(const QoreLValue<U>& old) : type(old.type), fixed_type(old.fixed_type),
            assigned(old.assigned), static_assignment(false), is_closure(old.is_closure),
            closure_lent(false) {
        if (!assigned)
            return;
        switch (old.type) {
            case QV_Bool: v.b = old.v.b; break;
            case QV_Int: v.i = old.v.i; break;
            case QV_Float: v.f = old.v.f; break;
            case QV_Enum: v.em = old.v.em; v.em->ref(); break;
            case QV_Value: v.qv = old.v.qv; break;
            case QV_Node:
                v.n = old.v.n ? old.v.n->refSelf() : nullptr;
                if (tracksRealRefs())
                    check_lvalue_object_in_out(v.n, nullptr);
                break;
            default: assert(false);
            // no break
        }
    }

#ifdef DEBUG
    DLLLOCAL ~QoreLValue() {
        if (assigned && type == QV_Node && v.n) {
            // DGC violation: Variable being destroyed with assigned node value
            // This indicates improper variable uninstantiation during frame boundary handling
            // This diagnostic helps identify Task #5: Frame boundary variable uninstantiation fix
            fprintf(stderr, "DGC VIOLATION: QoreLValue destructor with assigned node (v.n=%p, type=%d)\n", v.n, type);
            fprintf(stderr, "  This indicates variables were not properly uninstantiated during frame boundary operations.\n");
            fflush(stderr);
        }
        assert(!assigned || type != QV_Node || !v.n);
    }
#endif

    // Reset to initial empty state for reuse (when stack-allocated LocalVarValue is reused for a different variable)
    DLLLOCAL void reset_to_empty() {
        type = QV_Node;
        fixed_type = false;
        assigned = false;
        static_assignment = false;
        is_closure = false;
        closure_lent = false;
        // Always clear the node pointer to ensure destructor assertion doesn't fail
        v.n = 0;
    }

    DLLLOCAL void setClosure() {
        assert(!is_closure);
        is_closure = true;
    }

    //! Returns true if the object this lvalue holds is marked with a real reference while it holds it
    DLLLOCAL bool tracksRealRefs() const {
        return !is_closure || closure_lent;
    }

    //! Marks the object a closure-bound variable holds, now and after each assignment, with a real reference
    /** Called by the frame that creates the variable, before any other code can see it.
    */
    DLLLOCAL void lendRealReference() {
        assert(is_closure);
        assert(!closure_lent);
        closure_lent = true;
        if (assigned && type == QV_Node && v.n) {
            check_lvalue_object_in_out(v.n, nullptr);
        }
    }

    //! Ends lendRealReference(): values are no longer marked
    /** Called with the variable's write lock held when the frame releases the variable.  The mark on the object held
        now is not removed here: removing an object's last real reference can wait for an invalidation of its
        recursive set, which can need the variable's lock.  The object is returned with a new reference instead, and
        the caller removes the mark (qore_object_private::unsetRealReference()) after releasing the lock.

        @return the object held, referenced, whose real reference the caller must remove; nullptr if none
    */
    DLLLOCAL QoreObject* revokeRealReference() {
        if (!closure_lent) {
            return nullptr;
        }
        closure_lent = false;
        if (assigned && type == QV_Node && v.n && v.n->getType() == NT_OBJECT) {
            v.n->ref();
            return static_cast<QoreObject*>(v.n);
        }
        return nullptr;
    }

    DLLLOCAL valtype_t getOptimizedType() const {
        return fixed_type ? type : QV_Node;
    }

    DLLLOCAL bool optimized() const {
        return type != QV_Node && type != QV_Ref && type != QV_Value;
    }

    //! returns the value as the given type
    /** @note that if a pointer type is given and the object does not contain a node (i.e. type != QV_Node), then
        this call will cause a segfault, however it is always legal to cast to simple types (int64, bool, float), in which case type conversions are performed
    */
    template<typename T>
    DLLLOCAL typename detail::QoreValueCastHelper<T>::Result get() {
        if (!assigned) {
            return nullptr;
        }
        if (type == QV_Value) {
            QoreValue qv = getInlineValue();
            return qv.template get<T>();
        }
        return detail::QoreValueCastHelper<T>::cast(this, type);
    }

    //! returns the value as the given type
    /** @note that if a pointer type is given and the object does not contain a node (i.e. type != QV_Node), then
        this call will cause a segfault, however it is always legal to cast to simple types (int64, bool, float), in which case type conversions are performed
    */
    template<typename T>
    DLLLOCAL typename detail::QoreValueCastHelper<const T>::Result get() const {
        if (!assigned) {
            return nullptr;
        }
        if (type == QV_Value) {
            QoreValue qv = getInlineValue();
            return qv.template get<const T>();
        }
        return detail::QoreValueCastHelper<const T>::cast(this, type);
    }

    DLLLOCAL const char* getFixedTypeName() const {
        if (!fixed_type)
            return "any";
        switch (type) {
            case QV_Int: return "int";
            case QV_Float: return "float";
            case QV_Bool: return "bool";
            default:
                assert(false);
        }
    }

    DLLLOCAL bool isInt() {
        if (!assigned) {
            if (type != QV_Int) {
                if (fixed_type) {
                    return false;
                }
                type = QV_Int;
            }
            assigned = true;
            v.i = 0;
            return true;
        }
        if (type == QV_Int) {
            return true;
        }
        return false;
    }

    DLLLOCAL bool isFloat() {
        if (!assigned) {
            if (type != QV_Float) {
                if (fixed_type) {
                    return false;
                }
                type = QV_Float;
            }
            assigned = true;
            v.f = 0.0;
            return true;
        }
        if (type == QV_Float)
            return true;
        return false;
    }

    DLLLOCAL AbstractQoreNode* makeInt() {
        assert(!fixed_type || type == QV_Int);
        if (!assigned) {
            assigned = true;
            if (!type) {
                type = QV_Int;
            }
            v.i = 0;
            return nullptr;
        }
        switch (type) {
            case QV_Float: {
                int64 i = q_float_to_int64(v.f);
                v.i = i;
                type = QV_Int;
                return nullptr;
            }

            case QV_Bool: {
                int64 i = (int64)v.b;
                v.i = i;
                type = QV_Int;
                return nullptr;
            }

            case QV_Node: {
                int64 i = v.n ? v.n->getAsBigInt() : 0;
                AbstractQoreNode* rv = v.n;
                v.i = i;
                type = QV_Int;
                if (tracksRealRefs()) {
                    check_lvalue_object_in_out(nullptr, rv);
                }
                return rv;
            }

            case QV_Enum: {
                int64 i = QoreValue::makeEnumBorrowed(v.em).getAsBigInt();
                discardEnum();
                v.i = i;
                type = QV_Int;
                return nullptr;
            }

            case QV_Value: {
                int64 i = getInlineValue().getAsBigInt();
                v.i = i;
                type = QV_Int;
                return nullptr;
            }

            case QV_Int:
                break;

            default:
                assert(false);
        }

        return nullptr;
    }

    DLLLOCAL AbstractQoreNode* makeFloat() {
        assert(!fixed_type || type == QV_Float);
        if (!assigned) {
            assigned = true;
            if (!type)
                type = QV_Float;
            v.f = 0.0;
            return nullptr;
        }
        switch (type) {
            case QV_Int: {
                double f = v.i;
                v.f = f;
                type = QV_Float;
                return nullptr;
            }

            case QV_Bool: {
                double f = v.b;
                v.f = f;
                type = QV_Float;
                return nullptr;
            }

            case QV_Node: {
                double f = v.n ? v.n->getAsFloat() : 0.0;
                AbstractQoreNode* rv = v.n;
                v.f = f;
                type = QV_Float;
                if (tracksRealRefs()) {
                    check_lvalue_object_in_out(nullptr, rv);
                }
                return rv;
            }

            case QV_Enum: {
                double f = QoreValue::makeEnumBorrowed(v.em).getAsFloat();
                discardEnum();
                v.f = f;
                type = QV_Float;
                return nullptr;
            }

            case QV_Value: {
                double f = getInlineValue().getAsFloat();
                v.f = f;
                type = QV_Float;
                return nullptr;
            }

            case QV_Float:
                break;

            default:
                assert(false);
        }

        return nullptr;
    }

    DLLLOCAL AbstractQoreNode* makeNumber() {
        assert(!fixed_type);
        if (!assigned) {
            assigned = true;
            // a number is held as a node whatever type the lvalue held before, so that it is not read as another
            // type (ex: a float that was removed)
            type = QV_Node;
            v.n = new QoreNumberNode;
            return nullptr;
        }
        switch (type) {
            case QV_Int: {
                QoreNumberNode* n = new QoreNumberNode(v.i);
                v.n = n;
                type = QV_Node;
                return nullptr;
            }

            case QV_Float: {
                QoreNumberNode* n = new QoreNumberNode(v.f);
                v.n = n;
                type = QV_Node;
                return nullptr;
            }

            case QV_Bool: {
                QoreNumberNode* n = new QoreNumberNode((int64)v.b);
                v.n = n;
                type = QV_Node;
                return nullptr;
            }

            case QV_Node: {
                if (v.n && v.n->getType() == NT_NUMBER) {
                    return nullptr;
                }
                QoreNumberNode* n = new QoreNumberNode(v.n);
                AbstractQoreNode* rv = v.n;
                v.n = n;
                type = QV_Node;
                if (tracksRealRefs())
                check_lvalue_object_in_out(nullptr, rv);
                return rv;
            }

            case QV_Enum: {
                QoreValue base = v.em->getValue();
                QoreNumberNode* n = new QoreNumberNode(base);
                discardEnum();
                v.n = n;
                type = QV_Node;
                return nullptr;
            }

            case QV_Value: {
                QoreNumberNode* n = new QoreNumberNode(getInlineValue());
                v.n = n;
                type = QV_Node;
                return nullptr;
            }

            default:
                assert(false);
        }

        return nullptr;
    }

    DLLLOCAL QoreValue takeValue() {
        if (!assigned)
            return QoreValue();

        assigned = false;
        assert(!static_assignment);

        switch (type) {
            case QV_Bool: return QoreValue(v.b);
            case QV_Int: return QoreValue(v.i);
            case QV_Float: return QoreValue(v.f);
            case QV_Enum: return QoreValue::makeEnumBorrowed(v.em);
            case QV_Value: return getInlineValue();
            case QV_Node:
                if (tracksRealRefs())
                    check_lvalue_object_in_out(nullptr, v.n);
                return QoreValue(v.n);
            default: assert(false);
            // no break
        }
        return false;
    }

    DLLLOCAL const QoreValue getValue() const {
        if (!assigned)
            return QoreValue();

        switch (type) {
            case QV_Bool: return QoreValue(v.b);
            case QV_Int: return QoreValue(v.i);
            case QV_Float: return QoreValue(v.f);
            case QV_Enum: return QoreValue::makeEnumBorrowed(v.em);
            case QV_Value: return getInlineValue();
            case QV_Node: return v.n;
            default: assert(false);
                // no break
        }
        return QoreValue();
    }

    DLLLOCAL QoreValue getValue() {
        if (!assigned)
            return QoreValue();

        switch (type) {
            case QV_Bool: return QoreValue(v.b);
            case QV_Int: return QoreValue(v.i);
            case QV_Float: return QoreValue(v.f);
            case QV_Enum: return QoreValue::makeEnumBorrowed(v.em);
            case QV_Value: return getInlineValue();
            case QV_Node: return v.n;
            default: assert(false);
                // no break
        }
        return QoreValue();
    }

    DLLLOCAL QoreValue getReferencedValue() const {
        if (!assigned) {
            return QoreValue();
        }

        // For QV_Node, ref the existing node before returning
        if (type == QV_Node) {
            if (v.n) {
                v.n->ref();
            }
            return QoreValue(v.n);
        }

        // For scalar types, QoreValue constructor may allocate a new QoreBigIntNode/QoreBigFloatNode
        // for large values. These are already created with ref count 1, so no additional ref needed.
        switch (type) {
            case QV_Bool: return QoreValue(v.b);
            case QV_Int: return QoreValue(v.i);
            case QV_Float: return QoreValue(v.f);
            case QV_Enum: return QoreValue::makeEnum(v.em);
            case QV_Value: return getInlineValue().refSelf();
            default: assert(false);
                // no break
        }
        return QoreValue();
    }

    DLLLOCAL const ReferenceNode* getReference() const {
        if (assigned && type == QV_Node && v.n && v.n->getType() == NT_REFERENCE) {
            return reinterpret_cast<const ReferenceNode*>(v.n);
        }
        return nullptr;
    }

    DLLLOCAL bool needsScan() const {
        if (!assigned || type != QV_Node || !v.n)
            return false;

        return needs_scan(v.n);
    }

    // never call when a lock is held
    DLLLOCAL QoreValue getReferencedValue(bool& needs_deref) const {
        if (!assigned) {
            needs_deref = false;
            return QoreValue();
        }

        if (type == QV_Node) {
            needs_deref = false;
            qore_clear_weak_object_borrow();
            return QoreValue(v.n);
        }

        switch (type) {
            case QV_Bool:
                needs_deref = false;
                return QoreValue(v.b);
            case QV_Int: {
                // QoreValue(v.i) may allocate a QoreBigIntNode for large integers
                QoreValue result(v.i);
                // If a large integer was created (stored as pointer), set needs_deref = true
                needs_deref = result.isPointer();
                return result;
            }
            case QV_Float: {
                // QoreValue(v.f) may allocate a QoreBigFloatNode for problematic doubles
                QoreValue result(v.f);
                // If a node was created, set needs_deref = true
                needs_deref = result.isPointer();
                return result;
            }
            case QV_Enum:
                needs_deref = false;
                return QoreValue::makeEnumBorrowed(v.em);
            case QV_Value:
                needs_deref = false;
                return getInlineValue().refSelf();
            default: assert(false);
            // no break
        }
        needs_deref = false;
        return QoreValue();
    }

    DLLLOCAL void discard(ExceptionSink* xsink) {
        if (!assigned)
            return;

        if (type == QV_Node && v.n) {
            if (tracksRealRefs())
                check_lvalue_object_in_out(nullptr, v.n);
            v.n->deref(xsink);
        }
        assigned = false;
    }

    DLLLOCAL bool hasValue() const {
        if (!assigned)
            return false;
        switch (type) {
            case QV_Bool: return v.b;
            case QV_Int: return (bool)v.i;
            case QV_Float: return (bool)v.f;
            case QV_Enum: return true;
            case QV_Value: return !getInlineValue().isNothing();
            case QV_Node: return !is_nothing(v.n);
            default: assert(false);
            // no break
        }
        return false;
    }

    DLLLOCAL void set(const QoreTypeInfo* typeInfo) {
        if (typeInfo == bigIntTypeInfo || typeInfo == softBigIntTypeInfo) {
            set(QV_Int);
        } else if (typeInfo == floatTypeInfo || typeInfo == softFloatTypeInfo) {
            set(QV_Float);
        } else if (typeInfo == boolTypeInfo || typeInfo == softBoolTypeInfo) {
            set(QV_Bool);
        } else {
            // every other type (hash, list and object types too) is held as a node
            set(QV_Node);
        }
    }

    DLLLOCAL void set(valtype_t t) {
        assert(!assigned || type != QV_Node || !v.n);
        type = t;
        fixed_type = (t != QV_Node);
#ifdef DEBUG
        if (t == QV_Node)
            v.n = 0;
#endif
        reset();
    }

    DLLLOCAL AbstractQoreNode* assign(bool b) {
        if (fixed_type) {
            if (!assigned)
                assigned = true;
            switch (type) {
                case QV_Bool: v.b = b; return 0;
                case QV_Int: v.i = (int64)b; return 0;
                case QV_Float: v.f = (double)b; return 0;
                default: assert(false);
                // no break
            }
        }

        discardEnum();
        AbstractQoreNode* rv;
        if (assigned) {
            if (type == QV_Node) {
                if (tracksRealRefs())
                    check_lvalue_object_in_out(nullptr, v.n);
                rv = v.n;
            }
            else
                rv = 0;
        }
        else {
            assigned = true;
            rv = 0;
        }

        v.b = b;
        type = QV_Bool;

        return rv;
    }

    DLLLOCAL AbstractQoreNode* assign(int64 i) {
        if (fixed_type) {
            if (!assigned)
                assigned = true;
            switch (type) {
                case QV_Bool: v.b = (bool)i; return 0;
                case QV_Int: v.i = i; return 0;
                case QV_Float: v.f = (double)i; return 0;
                default: assert(false);
                // no break
            }
        }

        discardEnum();
        AbstractQoreNode* rv;
        if (assigned) {
            if (type == QV_Node) {
                if (tracksRealRefs())
                    check_lvalue_object_in_out(nullptr, v.n);
                rv = v.n;
            }
            else
                rv = 0;
        }
        else {
            assigned = true;
            rv = 0;
        }

        v.i = i;
        type = QV_Int;

        return rv;
    }

    DLLLOCAL AbstractQoreNode* assign(double f) {
        if (fixed_type) {
            if (!assigned)
                assigned = true;
            switch (type) {
                case QV_Bool: v.b = (bool)f; return 0;
                case QV_Int: v.i = q_float_to_int64(f); return 0;
                case QV_Float: v.f = f; return 0;
                default: assert(false);
                // no break
            }
        }

        discardEnum();
        AbstractQoreNode* rv;
        if (assigned) {
            if (type == QV_Node) {
                if (tracksRealRefs())
                    check_lvalue_object_in_out(nullptr, v.n);
                rv = v.n;
            }
            else
                rv = 0;
        }
        else {
            assigned = true;
            rv = 0;
        }

        v.f = f;
        type = QV_Float;

        return rv;
    }

    //! takes the value of an lvalue and returns that value in the output variable \a n
    /** @param n the output variable containing the old value of the lvalue
        @param val the default value for the type
    */
    DLLLOCAL void assignSetTakeInitial(QoreLValue<U>& n, QoreValue val) {
        assert(!assigned);
        assigned = true;
        type = n.type;
        if (n.static_assignment) {
            static_assignment = n.static_assignment;
            n.static_assignment = false;
        }
        switch (n.type) {
            case QV_Bool:
                v.b = n.v.b;
                assert(val.getType() == NT_BOOLEAN);
                n.v.b = val.getAsBool();
                break;

            case QV_Int:
                v.i = n.v.i;
                assert(val.getType() == NT_INT);
                n.v.i = val.getAsBigInt();
                break;

            case QV_Float:
                v.f = n.v.f;
                assert(val.getType() == NT_FLOAT);
                n.v.f = val.getAsFloat();
                break;

            case QV_Enum:
                v.em = n.v.em;
                n.v.em = nullptr;
                break;

            case QV_Value:
                v.qv = n.v.qv;
                if (val.hasNode()) {
                    n.v.n = val.takeNode();
                    n.type = QV_Node;
                } else {
                    n.v.qv = val.rawBits();
                }
                break;

            case QV_Node:
                if (n.is_closure) {
                    assert(!is_closure);
                    is_closure = true;
                    // a value marked with a real reference moves with its mark, which this lvalue removes when it
                    // releases the value
                    closure_lent = n.closure_lent;
                }
                v.n = n.v.n;
                n.v.n = val.takeNode();
                break;

            default:
                assert(false);
                // no break
        }
    }

    DLLLOCAL void assignSetTakeInitial(QoreLValue<U>& n) {
        assert(!assigned);
        if (!n.assigned)
            return;
        assigned = true;
        type = n.type;
        if (n.static_assignment) {
            static_assignment = n.static_assignment;
            n.static_assignment = false;
        }
        switch (n.type) {
            case QV_Bool: v.b = n.v.b; n.v.b = false; break;
            case QV_Int: v.i = n.v.i; n.v.i = 0; break;
            case QV_Float: v.f = n.v.f; n.v.f = 0; break;
            case QV_Enum: v.em = n.v.em; n.v.em = nullptr; break;
            case QV_Value: v.qv = n.v.qv; n.v.qv = QoreValue().rawBits(); break;
            case QV_Node:
                if (n.is_closure) {
                    assert(!is_closure);
                    is_closure = true;
                    // a value marked with a real reference moves with its mark, which this lvalue removes when it
                    // releases the value
                    closure_lent = n.closure_lent;
                }
                v.n = n.v.n;
                n.v.n = nullptr;
                break;
            default: assert(false);
            // no break
        }
        n.assigned = false;
    }

    // note: destructive for "n"
    // returns any AbstractQoreNode no longer needed (because it was converted to a base type)
    DLLLOCAL AbstractQoreNode* assignAssumeInitial(QoreValue& n, bool is_static_assignment = false) {
        assert(!assigned);
        assert(!static_assignment);
        //printd(5, "QoreLValue::assignAssumeInitial() this: %p n: %s sa: %d\n", this, n.getTypeName(), is_static_assignment);
        if (is_static_assignment)
            static_assignment = true;
        return assignAssume(n);
    }

    DLLLOCAL void assignInitial(bool n) {
        assert(!assigned);
        assigned = true;
        if (fixed_type) {
            switch (type) {
                case QV_Bool: v.b = n; return;
                case QV_Int: v.i = (int64)n; return;
                case QV_Float: v.f = (double)n; return;
                default: assert(false);
                // no break
            }
        }
        type = QV_Bool;
        v.b = n;
    }

    DLLLOCAL void assignInitial(int64 n) {
        assert(!assigned);
        assigned = true;
        if (fixed_type) {
            switch (type) {
                case QV_Bool: v.b = (bool)n; return;
                case QV_Int: v.i = n; return;
                case QV_Float: v.f = (double)n; return;
                default: assert(false);
                // no break
            }
        }
        type = QV_Int;
        v.i = n;
    }

    DLLLOCAL void assignInitial(double n) {
        assert(!assigned);
        assigned = true;
        if (fixed_type) {
            switch (type) {
                case QV_Bool: v.b = (bool)n; return;
                case QV_Int: v.i = q_float_to_int64(n); return;
                case QV_Float: v.f = n; return;
                default: assert(false);
                // no break
            }
        }
        type = QV_Float;
        v.f = n;
    }

    DLLLOCAL AbstractQoreNode* assignInitial(AbstractQoreNode* n) {
        assert(!assigned);
        assigned = true;
        if (fixed_type) {
            switch (type) {
                case QV_Bool:
                v.b = n ? n->getAsBool() : false; return n;
                case QV_Int: v.i = n ? n->getAsBigInt() : 0; return n;
                case QV_Float: v.f = n ? n->getAsFloat() : 0; return n;
                default: assert(false);
                // no break
            }
        }
        type = QV_Node;
        v.n = n;
        if (tracksRealRefs())
            check_lvalue_object_in_out(v.n, nullptr);
        return 0;
    }

    DLLLOCAL AbstractQoreNode* assignInitial(QoreValue n) {
        assert(!assigned);
        return assignAssume(n);
    }

    // NOTE: destructive for "val":
    DLLLOCAL AbstractQoreNode* assignAssume(QoreValue& val) {
        if (fixed_type) {
            if (!assigned)
                assigned = true;
            switch (type) {
                case QV_Bool: v.b = val.getAsBool(); break;
                case QV_Int: v.i = val.getAsBigInt(); break;
                case QV_Float: v.f = val.getAsFloat(); break;
                default: assert(false);
                // no break
            }
            return val.takeIfNode();
        }

        discardEnum();
        AbstractQoreNode* rv;
        if (assigned) {
            if (type == QV_Node) {
                if (tracksRealRefs()) {
                    check_lvalue_object_in_out(nullptr, v.n);
                }
                rv = v.n;
            } else {
                rv = nullptr;
            }
        } else {
            assigned = true;
            rv = nullptr;
        }

        // Preserve TAG_ENUM identity for non-fixed-type variables
        if (val.isEnum()) {
            v.em = val.getEnumMember();
            val.clear();
            if (type != QV_Enum) {
                type = QV_Enum;
            }
            return rv;
        }

        // Use QoreValue's type info via getType()
        qore_type_t vt = val.getType();
        if (vt == NT_BOOLEAN) {
            v.b = val.getAsBool();
            if (type != QV_Bool) type = QV_Bool;
        } else if (vt == NT_INT) {
            v.i = val.getAsBigInt();
            if (type != QV_Int) type = QV_Int;
        } else if (vt == NT_FLOAT) {
            v.f = val.getAsFloat();
            if (type != QV_Float) type = QV_Float;
        } else if (vt == NT_CHAR) {
            setInlineValue(val);
        } else if (val.isShortString()) {
            setInlineValue(val);
        } else if (val.hasNode()) {
            v.n = val.takeNode();
            if (type != QV_Node) {
                type = QV_Node;
            }
            if (tracksRealRefs()) {
                check_lvalue_object_in_out(v.n, nullptr);
            }
        } else if (val.isNull()) {
            // NULL: store the Null singleton node pointer so getReferencedValue()
            // can distinguish NULL from NOTHING (v.n == nullptr)
            v.n = &Null;
            v.n->ref();
            if (type != QV_Node) {
                type = QV_Node;
            }
        } else {
            // nothing
            v.n = nullptr;
            if (type != QV_Node) {
                type = QV_Node;
            }
        }

        // Handle any unconsumed node from val (e.g., BigInt/Float node when storing inline)
        // This can happen when val contains a QoreBigIntNode or QoreFloatNode that was
        // converted to an inline scalar value above
        AbstractQoreNode* val_node = val.takeIfNode();
        if (val_node) {
            if (rv) {
                // We have both an old node and an unconsumed node - deref the val node inline
                val_node->deref(nullptr);
            } else {
                // No old node, so return the val node for cleanup by caller
                rv = val_node;
            }
        }

        return rv;
    }

    // the node is already referenced for the assignment
    DLLLOCAL AbstractQoreNode* assign(AbstractQoreNode* n) {
        if (fixed_type) {
            if (!assigned)
                assigned = true;

            switch (type) {
                case QV_Bool: {
                    if (n) {
                        v.b = n->getAsBool();
                        return n;
                    }
                    v.b = false;
                    return 0;
                }
                case QV_Int: {
                    if (n) {
                        v.i = n->getAsBigInt();
                        return n;
                    }
                    v.i = 0;
                    return 0;
                }
                case QV_Float: {
                    if (n) {
                        v.f = n->getAsFloat();
                        return n;
                    }
                    v.f = 0.0;
                    return 0;
                }
                case QV_Node: {
                    if (tracksRealRefs())
                        check_lvalue_object_in_out(n, v.n);
                    AbstractQoreNode* rv = v.n;
                    v.n = n;
                    return rv;
                }
                default:
                assert(false);
                // no break
            }
            return 0;
        }

        discardEnum();
        AbstractQoreNode* rv;
        if (assigned) {
            if (type == QV_Node) {
                if (tracksRealRefs())
                    check_lvalue_object_in_out(nullptr, v.n);
                rv = v.n;
            }
            else
                rv = 0;
        }
        else {
            assigned = true;
            rv = 0;
        }

        v.n = n;
        if (tracksRealRefs())
            check_lvalue_object_in_out(v.n, nullptr);
        if (type != QV_Node)
            type = QV_Node;

        return rv;
    }

    // Assign from QoreValue - delegates to the appropriate typed assign method
    DLLLOCAL AbstractQoreNode* assign(QoreValue val) {
        return assignAssume(val);
    }

    DLLLOCAL bool exists() const {
        return assigned && (type == QV_Value ? !getInlineValue().isNothing() : (type != QV_Node || !is_nothing(v.n)));
    }

    DLLLOCAL bool getAsBool() const {
        if (assigned) {
            switch (type) {
                case QV_Bool: return v.b;
                case QV_Int: return (bool)v.i;
                case QV_Float: return (bool)v.f;
                case QV_Enum: return QoreValue::makeEnumBorrowed(v.em).getAsBool();
                case QV_Value: return getInlineValue().getAsBool();
                case QV_Node: return v.n ? v.n->getAsBool() : false;
                default: assert(false);
                // no break
            }
        }
        return false;
    }

    DLLLOCAL int64 getAsBigInt() const {
        if (assigned) {
            switch (type) {
                case QV_Bool: return (int64)v.b;
                case QV_Int: return v.i;
                case QV_Float: return q_float_to_int64(v.f);
                case QV_Enum: return QoreValue::makeEnumBorrowed(v.em).getAsBigInt();
                case QV_Value: return getInlineValue().getAsBigInt();
                case QV_Node: return v.n ? v.n->getAsBigInt() : 0;
                default: assert(false);
                // no break
            }
        }
        return 0;
    }

    DLLLOCAL double getAsFloat() const {
        if (assigned) {
            switch (type) {
                case QV_Bool: return (double)v.b;
                case QV_Int: return (double)v.i;
                case QV_Float: return v.f;
                case QV_Enum: return QoreValue::makeEnumBorrowed(v.em).getAsFloat();
                case QV_Value: return getInlineValue().getAsFloat();
                case QV_Node: return v.n ? v.n->getAsFloat() : 0.0;
                default: assert(false);
                // no break
            }
        }
        return 0.0;
    }

    DLLLOCAL AbstractQoreNode* getInternalNode() const {
        return assigned && type == QV_Node ? v.n : nullptr;
    }

    //! (always inlined: it is read on every load of a local variable)
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE qore_type_t getType() const {
        if (assigned)
            switch (type) {
                case QV_Bool: return NT_BOOLEAN;
                case QV_Int: return NT_INT;
                case QV_Float: return NT_FLOAT;
                case QV_Enum: return QoreValue::makeEnumBorrowed(v.em).getType();
                case QV_Value: return getInlineValue().getType();
                case QV_Node: return v.n ? v.n->getType() : NT_NOTHING;
                default: assert(false);
                // no break
            }
        return NT_NOTHING;
    }

    DLLLOCAL const char* getTypeName() const {
        if (assigned)
            switch (type) {
                case QV_Bool: return qoreBoolTypeName;
                case QV_Int: return qoreIntTypeName;
                case QV_Float: return qoreFloatTypeName;
                case QV_Enum: return QoreValue::makeEnumBorrowed(v.em).getTypeName();
                case QV_Value: return getInlineValue().getTypeName();
                case QV_Node: return get_type_name(v.n);
                default: assert(false);
                // no break
            }
        return "NOTHING";
    }

    // lvalue operations
    DLLLOCAL int64 plusEqualsBigInt(int64 i) {
        assert(type == QV_Int);

        switch (type) {
            case QV_Int:
                if (!assigned) {
                    assigned = true;
                    return v.i = i;
                }
                return v.i = qore_int_add(v.i, i);

                // to avoid warnings about missing enum values
            default:
                assert(false);
                // no break
      }

      return 0;
   }

    DLLLOCAL double plusEqualsFloat(double f) {
        assert(type == QV_Float);

        switch (type) {
            case QV_Float:
                if (!assigned) {
                    assigned = true;
                    return v.f = f;
                }
                return v.f += f;

                // to avoid warnings about missing enum values
            default:
                assert(false);
                    // no break
        }

        return 0.0;
    }

    DLLLOCAL int64 minusEqualsBigInt(int64 i) {
        assert(type == QV_Int);

        switch (type) {
            case QV_Int:
                if (!assigned) {
                    assigned = true;
                    return v.i = qore_int_neg(i);
                }
                return v.i = qore_int_sub(v.i, i);

            // to avoid warnings about missing enum values
            default:
                assert(false);
                // no break
        }

        return 0;
    }

    DLLLOCAL double minusEqualsFloat(double f) {
        assert(type == QV_Float);

        switch (type) {
            case QV_Float:
                if (!assigned) {
                    assigned = true;
                    return v.f = -f;
                }
            return v.f -= f;

                // to avoid warnings about missing enum values
            default:
                assert(false);
                    // no break
        }

        return 0.0;
    }

    DLLLOCAL int64 orEqualsBigInt(int64 i) {
        assert(type == QV_Int);

        switch (type) {
            case QV_Int:
                if (!assigned) {
                    assigned = true;
                    return v.i = i;
                }
                    return v.i |= i;

            // to avoid warnings about missing enum values
            default:
                assert(false);
                    // no break
        }

        return 0;
    }

    DLLLOCAL int64 andEqualsBigInt(int64 i) {
        assert(type == QV_Int);

        switch (type) {
            case QV_Int:
                if (!assigned) {
                    assigned = true;
                    return v.i = 0;
                }
                return v.i &= i;

            // to avoid warnings about missing enum values
            default:
                assert(false);
                // no break
        }

        return 0;
    }

    DLLLOCAL int64 modulaEqualsBigInt(int64 i) {
        assert(type == QV_Int);

        switch (type) {
            case QV_Int:
                if (!assigned) {
                    assigned = true;
                    return v.i = 0;
                }
                return v.i = i ? qore_int_mod(v.i, i) : 0;

                // to avoid warnings about missing enum values
            default:
                assert(false);
                // no break
            }

            return 0;
        }

    DLLLOCAL int64 multiplyEqualsBigInt(int64 i) {
        assert(type == QV_Int);

        switch (type) {
            case QV_Int:
                if (!assigned) {
                    assigned = true;
                    return v.i = 0;
                }
                return v.i = qore_int_mul(v.i, i);

            // to avoid warnings about missing enum values
            default:
                assert(false);
                // no break
        }

        return 0;
    }

    DLLLOCAL int64 divideEqualsBigInt(int64 i) {
        assert(type == QV_Int);
        assert(i);

        switch (type) {
            case QV_Int:
                if (!assigned) {
                    assigned = true;
                    return v.i = 0;
                }
                return v.i = qore_int_div(v.i, i);

            // to avoid warnings about missing enum values
            default:
                assert(false);
                // no break
        }

        return 0;
    }

    DLLLOCAL int64 xorEqualsBigInt(int64 i) {
        assert(type == QV_Int);

        switch (type) {
            case QV_Int:
                if (!assigned) {
                    assigned = true;
                    return v.i = i;
                }
                return v.i ^= i;

                // to avoid warnings about missing enum values
            default:
                assert(false);
                // no break
        }

        return 0;
    }

    DLLLOCAL int64 shiftLeftEqualsBigInt(int64 i) {
        assert(type == QV_Int);

        switch (type) {
            case QV_Int:
                if (!assigned) {
                    assigned = true;
                    return v.i = 0;
                }
                return v.i = qore_int_shl(v.i, i);

            // to avoid warnings about missing enum values
            default:
                assert(false);
                // no break
        }

        return 0;
    }

    DLLLOCAL int64 shiftRightEqualsBigInt(int64 i) {
        assert(type == QV_Int);

        switch (type) {
            case QV_Int:
                if (!assigned) {
                    assigned = true;
                    return v.i = 0;
                }
                return v.i = qore_int_shr(v.i, i);

            // to avoid warnings about missing enum values
            default:
                assert(false);
                // no break
        }

        return 0;
    }

    DLLLOCAL int64 postIncrementBigInt() {
        assert(type == QV_Int);

        switch (type) {
            case QV_Int: {
                if (!assigned) {
                    assigned = true;
                    v.i = 1;
                    return 0;
                }
                int64 rv = (int64)v.i;
                v.i = qore_int_add(v.i, 1);
                return rv;
            }

                // to avoid warnings about missing enum values
            default:
                assert(false);
                // no break
        }

        return 0;
    }

    DLLLOCAL int64 preIncrementBigInt() {
        assert(type == QV_Int);

        switch (type) {
            case QV_Int:
                if (!assigned) {
                    assigned = true;
                    return v.i = 1;
                }
                return v.i = qore_int_add(v.i, 1);

            // to avoid warnings about missing enum values
            default:
                assert(false);
                // no break
        }

        return 0;
    }

    DLLLOCAL int64 postDecrementBigInt() {
        assert(type == QV_Int);

        switch (type) {
            case QV_Int:
                if (!assigned) {
                    assigned = true;
                    v.i = -1;
                    return 0;
                }
                {
                    int64 rv = v.i;
                    v.i = qore_int_sub(v.i, 1);
                    return rv;
                }

            // to avoid warnings about missing enum values
            default:
                assert(false);
                // no break
        }

        return 0;
    }

    DLLLOCAL int64 preDecrementBigInt() {
        assert(type == QV_Int);

        switch (type) {
            case QV_Int:
                if (!assigned) {
                    assigned = true;
                    return v.i = -1;
                }
                return v.i = qore_int_sub(v.i, 1);

                // to avoid warnings about missing enum values
            default:
                assert(false);
                // no break
        }
        return 0;
    }

    DLLLOCAL double postIncrementFloat() {
        assert(type == QV_Float);

        switch (type) {
            case QV_Float:
                if (!assigned) {
                    assigned = true;
                    v.f = 1.0;
                    return 0.0;
                }
                return v.f++;

                // to avoid warnings about missing enum values
            default:
                assert(false);
                // no break
        }

        return 0.0;
    }

    DLLLOCAL double preIncrementFloat() {
        assert(type == QV_Float);

        switch (type) {
            case QV_Float:
                if (!assigned) {
                    assigned = true;
                    return v.f = 1.0;
                }
                return ++v.f;

            // to avoid warnings about missing enum values
            default:
                assert(false);
                // no break
        }

        return 0.0;
    }

    DLLLOCAL double postDecrementFloat() {
        assert(type == QV_Float);

        switch (type) {
            case QV_Float:
                if (!assigned) {
                    assigned = true;
                    v.f = -1.0;
                    return 0.0;
                }
                return v.f--;

            // to avoid warnings about missing enum values
            default:
                assert(false);
                // no break
        }

        return 0.0;
    }

    DLLLOCAL double preDecrementFloat() {
        assert(type == QV_Float);

        switch (type) {
            case QV_Float:
                if (!assigned) {
                    assigned = true;
                    return v.f = -1.0;
                }
                return --v.f;

                // to avoid warnings about missing enum values
            default:
                assert(false);
                // no break
        }
        return 0;
    }

    DLLLOCAL double multiplyEqualsFloat(double f) {
        assert(type == QV_Float);

        switch (type) {
            case QV_Float:
                if (!assigned) {
                    assigned = true;
                    return v.f = 0;
                }
            return v.f *= f;

            // to avoid warnings about missing enum values
            default:
                assert(false);
                    // no break
        }

        return 0;
    }

    DLLLOCAL double divideEqualsFloat(double f) {
        assert(type == QV_Float);
        assert(f);

        switch (type) {
            case QV_Float:
                if (!assigned) {
                    assigned = true;
                    return v.f = 0;
                }
                return v.f /= f;

                // to avoid warnings about missing enum values
            default:
                assert(false);
                // no break
        }

        return 0;
    }

    DLLLOCAL QoreValue remove(bool& was_static_assignment) {
        assert(!was_static_assignment);

        if (!assigned)
            return QoreValue();
        assigned = false;
        if (static_assignment) {
            static_assignment = false;
            was_static_assignment = true;
        }

        switch (type) {
            case QV_Bool:
                return v.b;
            case QV_Int:
                return v.i;
            case QV_Float:
                return v.f;
            case QV_Enum:
                return QoreValue::makeEnumBorrowed(v.em);
            case QV_Value:
                return getInlineValue();
            case QV_Node:
                if (tracksRealRefs())
                    check_lvalue_object_in_out(nullptr, v.n);
                return v.n;
            default:
                assert(false);
                // no break
        }
        return QoreValue();
    }

    // ignore any current value and sets the lvalue to unassigned
    DLLLOCAL void unassignIgnore() {
        if (assigned) {
            assigned = false;
            if (static_assignment)
                static_assignment = false;
            if (type == QV_Node && tracksRealRefs())
                check_lvalue_object_in_out(nullptr, v.n);
        }
    }

    //! Moves the value to an lvalue that has none, as it is: no reference and no mark of the value changes
    /** For a caller that holds a lock under which the value cannot be released: releasing it can remove the real
        reference mark of an object (check_lvalue_object_in_out(), which can take the object's lock and wait) or
        release an enum value.  This lvalue has no value afterwards; \a target releases the value with removeValue()
        or discard() when the lock is released.

        @param target an lvalue with no value, which takes the value, its type and its flags
    */
    DLLLOCAL void moveValueTo(QoreLValue<U>& target) {
        assert(!target.assigned);
        target.v = v;
        target.type = type;
        target.fixed_type = fixed_type;
        target.assigned = assigned;
        target.static_assignment = static_assignment;
        target.is_closure = is_closure;
        target.closure_lent = closure_lent;
        assigned = false;
        static_assignment = false;
#ifdef DEBUG
        if (type == QV_Node) {
            v.n = nullptr;
        }
#endif
    }

    // inlined explicitly: on a hot path whose inlining depended on the size of the libqore unit (qore#6494; tools/hot-inlining.txt)
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreValue removeValue(bool for_del) {
        if (!assigned)
            return QoreValue();
        assigned = false;
        assert(!static_assignment);

        switch (type) {
            case QV_Bool:
                return for_del ? QoreValue() : QoreValue(v.b);
            case QV_Int:
                return for_del ? QoreValue() : QoreValue(v.i);
            case QV_Float:
                return for_del ? QoreValue() : QoreValue(v.f);
            case QV_Enum:
                if (for_del) {
                    v.em->deref();
                    return QoreValue();
                }
                return QoreValue::makeEnumBorrowed(v.em);
            case QV_Value:
                return for_del ? QoreValue() : getInlineValue();
            case QV_Node:
                if (tracksRealRefs())
                    check_lvalue_object_in_out(nullptr, v.n);
                return v.n;
            default:
                assert(false);
                // no break
        }
        return QoreValue();
    }
};

typedef QoreLValue<> QoreLValueGeneric;

#endif
