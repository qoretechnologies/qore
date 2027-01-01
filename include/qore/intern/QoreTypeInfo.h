/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreTypeInfo.h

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

#ifndef _QORE_QORETYPEINFO_H

#define _QORE_QORETYPEINFO_H

#include <map>
#include <set>
#include "qore/intern/qore_string_private.h"
#include <vector>
#include <utility>
#include <functional>
#include "qore/intern/QoreTypeOwner.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreRetryableOnce.h"
#include <atomic>
#include <memory>
#include <tuple>
#include <unordered_set>

#include "qore/intern/QoreTypeSpec.h"

class UserSignature;
class QoreComplexBufferTypeInfo;
class QoreProgramLocation;
class QoreTypeInfo;
class LValueHelper;
class LexicalSemanticPolicy;

//! Creates a code-owned initializer conversion target; an empty result means use the actual declared type.
/** The descriptor is never a value's type, a public declaration type or an AOT artifact. */
DLLLOCAL std::shared_ptr<const QoreTypeInfo> qore_make_initializer_filter(const QoreTypeInfo* type_info,
        LexicalSemanticPolicy policy, bool instance_member);

//! Explicit soft-boolean conversion used by legacy declaration and invocation filters.
DLLLOCAL void qore_lexical_soft_bool_filter(QoreValue& value, ExceptionSink* xsink, LexicalSemanticPolicy policy);

//! The kind of container whose value type produced an lvalue's declared type, if any
/** Carried into the runtime type-error path so a rejected assignment can be explained in terms of
    the container holding the target.  A hashdecl member has a key but its type belongs to the
    member, so it does not get the explanation for a homogeneous container.
*/
enum q_lvalue_vts_e : unsigned char {
    QLVTS_None = 0,   //!< the type did not come from a container's value type
    QLVTS_Hash = 1,   //!< the type is the value type of a complex hash
    QLVTS_List = 2,   //!< the type is the value type of a complex list
    QLVTS_HashDecl = 3, //!< the type is declared for this key alone
};

//! Returns true and sets @a result if either type is an AOT deferred type placeholder.
DLLLOCAL bool qore_type_info_aot_deferred_compare(const QoreTypeInfo* a, const QoreTypeInfo* b, bool& result);

enum class QoreWildcardKind : unsigned char {
    Unbounded,
    Extends,
    Super,
};

static inline void validate_date_variant(QoreValue& n, ExceptionSink* xsink, bool require_relative,
        const char* type_name) {
    if (!xsink) {
        return;
    }

    if (n.getType() != NT_DATE) {
        return;
    }

    bool is_relative = n.get<const DateTimeNode>()->isRelative();
    if (is_relative != require_relative) {
        xsink->raiseException("RUNTIME-TYPE-ERROR", "expected %s date/time value for type '%s'",
            require_relative ? "relative" : "absolute", type_name);
    }
}

class QoreTypeInfo;

#ifdef DEBUG
//! Registers and unregisters the types that exist, for the assertions of the bookkeeping of the declarations that
//! outlive their Program, which name types by pointer (debug builds; see qore_type_info_is_live())
DLLLOCAL void qore_type_info_created(const QoreTypeInfo* ti);
DLLLOCAL void qore_type_info_destroyed(const QoreTypeInfo* ti);
//! Returns true if \a ti is a type that has not been freed
DLLLOCAL bool qore_type_info_is_live(const QoreTypeInfo* ti);
//! true while a thread is held by qore_dbg_hold_derived_deref() until it leaves qore_deref_derived_type(): the reads
//! of the derived types are checked meanwhile (issue #6419; tests)
DLLLOCAL extern std::atomic<bool> qore_dbg_derived_read_check;
//! Counts a read of \a ti if it was freed (see qore_dbg_derived_reads_after_free())
DLLLOCAL void qore_dbg_check_derived_read(const QoreTypeInfo* ti);
//! Returns the number of reads of freed derived types found while qore_dbg_derived_read_check was set
DLLLOCAL int64_t qore_dbg_derived_reads_after_free();
#endif

//! Returns true if \a p, a list (\a t is NT_LIST) or a hash (NT_HASH), was freed under a weak reference, or is a copy
//! of one, which a type takes as no value (qore#7760); defined inline in qore/intern/QoreContainerFreed.h
DLLLOCAL inline bool qore_container_is_freed(const AbstractQoreNode* p, qore_type_t t);

//! The lists and hashes that QoreTypeInfo::storeReadsIterator() has found in the values that one operation stores
/** The values can hold the same list or hash any number of times, and the look at them has no exception sink, so no
    limit can stop it.  It looks at each container once with each type.

    Most values are small, so nothing is remembered for the first entries: there is then only the count.  No reference
    is taken: nothing is released while an object of this class is in use.
*/
class QoreStoreContainers {
public:
    //! what else decides what is looked at in a hash without a hashdecl
    enum Kind : unsigned char {
        //! the hash is not converted to a hashdecl
        Member,
        //! the hash is converted to a hashdecl unless the type keeps it
        Element,
        //! the value that is stored itself: its members are added to a hashdecl one by one
        Top,
    };

    //! nothing is remembered before this number of entries was found
    static constexpr size_t MinEntries = 10000;

    //! returns true if the container has to be looked at
    /** @param node the list or hash
        @param size its number of entries
        @param ti the type that it is stored with
        @param kind what else decides what is looked at
    */
    DLLLOCAL bool add(const AbstractQoreNode* node, size_t size, const QoreTypeInfo* ti, Kind kind) {
        if (entries < MinEntries) {
            entries += size + 1;
            return true;
        }
        // a container with one reference is only found again with the one that holds it
        return node->is_unique() || seen.emplace(node, ti, kind).second;
    }

    //! keeps out the changes that other threads make through weak references, until the containers are forgotten
    /** Called when the first container that a weak reference designates is found: the containers are only borrowed, and
        such a change can release one of them.  No code runs, and nothing is released, while this object exists
        (qore#9670)
    */
    DLLLOCAL void lockChanges() {
        if (!locked) {
            lockChangesIntern();
            locked = true;
        }
    }

    DLLLOCAL QoreStoreContainers() {
    }

    DLLLOCAL ~QoreStoreContainers() {
        if (locked) [[unlikely]] {
            unlockChangesIntern();
        }
    }

    QoreStoreContainers(const QoreStoreContainers&) = delete;
    QoreStoreContainers& operator=(const QoreStoreContainers&) = delete;

private:
    //! take and release the lock of QoreWeakReadGuard, which is not declared here
    DLLLOCAL static void lockChangesIntern();
    DLLLOCAL static void unlockChangesIntern() noexcept;

    size_t entries = 0;
    bool locked = false;
    std::set<std::tuple<const AbstractQoreNode*, const QoreTypeInfo*, Kind>> seen;
};

class QoreTypeInfo {
public:
    const q_return_vec_t return_vec;

    DLLLOCAL QoreTypeInfo(const char* name, const q_accept_vec_t&& a_vec, const q_return_vec_t&& r_vec)
            : return_vec(r_vec), tname(name), accept_vec(a_vec) {
        setSimpleName();
#ifdef DEBUG
        qore_type_info_created(this);
#endif
    }

#ifdef DEBUG
    DLLLOCAL virtual ~QoreTypeInfo() {
        qore_type_info_destroyed(this);
    }
#else
    DLLLOCAL virtual ~QoreTypeInfo() = default;
#endif

    //! Adds QTI_CTP_UNSAFE_RECEIVER to a known value (after unsafe_receiver is set: the constructors of
    //! parameterized class types and QoreParameterizedClassTypeInfo::upgradeUserTypeArgs(); an unknown value takes it
    //! when it is set)
    /** unsafe_receiver can be set after the type is made (qore#7540) while another thread sets the value
        (setContainsTypeParameterCache()); each stores first and reads the other's variable after, sequentially
        consistent, so that one of them adds the flag; the flag is added with a compare and swap, so that it is never
        lost to a concurrent store of the value
    */
    DLLLOCAL void setUnsafeReceiverCache() const {
        signed char c = contains_type_parameter_cache.load(std::memory_order_seq_cst);
        while (c != -1 && !(c & QTI_CTP_UNSAFE_RECEIVER)) {
            if (contains_type_parameter_cache.compare_exchange_weak(c,
                    static_cast<signed char>(c | QTI_CTP_UNSAFE_RECEIVER), std::memory_order_seq_cst)) {
                break;
            }
        }
    }

    //! Returns the cached value: -1 if not known yet, otherwise 1 if the type contains a type parameter, 0 if not,
    //! with QTI_CTP_UNSAFE_RECEIVER for a parameterized class type whose type arguments name user declarations; so a
    //! value that is not 0 is a type that can contain a type parameter or such a receiver
    DLLLOCAL signed char getContainsTypeParameterCache() const {
        return contains_type_parameter_cache.load(std::memory_order_relaxed);
    }

    DLLLOCAL void setContainsTypeParameterCache(bool contains_type_parameter) const {
        bool unsafe = unsafe_receiver.load(std::memory_order_seq_cst);
        contains_type_parameter_cache.store(static_cast<signed char>((contains_type_parameter ? 1 : 0)
            | (unsafe ? QTI_CTP_UNSAFE_RECEIVER : 0)), std::memory_order_seq_cst);
        // unsafe_receiver can have been set since it was read, by an upgrade that found the value unknown; see
        // setUnsafeReceiverCache()
        if (!unsafe && unsafe_receiver.load(std::memory_order_seq_cst)) {
            setUnsafeReceiverCache();
        }
    }

    //! Returns true if the walk that references the declarations of the type is known to find none (issue #6126)
    /** Set when the declarations of the type are referenced (QoreExternalTypeDeclRefs, QoreTypeDeclRefs) and the walk
        of the type finds none, under the type lock (the walk follows the element types of containers, the type
        arguments of parameterized classes, wildcard bounds, the targets of reference types and the signatures of typed
        code, to a fixed depth); the declarations that a type names are fixed when the type is made
        (an orphaned pointer is repointed to a tombstone declaration of the same kind only), so the walk of such a type
        never finds one, and the references of the type are made without the lock and without a walk; a type is marked
        also when its walk stopped at the depth limit, as a later walk stops at the same types and finds none, as
        before.  A debug build checks every mark that it relies on with a walk of the type
    */
    DLLLOCAL bool namesNoDeclarations() const {
        return names_no_decl_cache.load(std::memory_order_relaxed) == 1;
    }

    DLLLOCAL void setNamesNoDeclarations() const {
        names_no_decl_cache.store(1, std::memory_order_relaxed);
    }

    //! Returns the index of the or-nothing type of a builtin type registered by init_qore_types(), else 0
    /** Read by get_or_nothing_type() instead of a map lookup: the substitution of an or-nothing type parameter (*T)
        makes the or-nothing type of its argument (issue #6126); an index of a table in lib/QoreTypeInfo.cpp, so that
        the type is not made larger by it
    */
    DLLLOCAL unsigned getBuiltinOrNothingIndex() const {
        return builtin_or_nothing_index;
    }

    //! Sets the index of the or-nothing type of a builtin type; only called by init_qore_types(), before other
    //! threads run
    DLLLOCAL void setBuiltinOrNothingIndex(uint16_t index) const {
        builtin_or_nothing_index = index;
    }

    //! a parameterized class type whose type arguments name user declarations: a call with it as its receiver holds
    //! types read through it (contains_type_parameter_cache, with unsafe_receiver; issue #6419)
    static constexpr signed char QTI_CTP_UNSAFE_RECEIVER = 4;

    // Accessors for accept_vec encapsulation
    DLLLOCAL bool isAcceptVecEmpty() const {
        return accept_vec.empty();
    }

    DLLLOCAL size_t getAcceptVecSize() const {
        return accept_vec.size();
    }

    DLLLOCAL bool hasOneAcceptSpec() const {
        return accept_vec.size() == 1;
    }

    //! returns true if this is a union with a member whose type is the value's own type
    /** A member that comes before it could accept the value by converting it; the union accepts it as it is, whatever
        the order of its members (qore#6407).  Called only before a conversion, so plain types pay nothing for it, and
        a union whose members have no exact type for the value's base type \a t (n.getType()) pays only a mask test.
    */
    DLLLOCAL bool unionAcceptsExactly(const QoreValue& n, qore_type_t t) const {
        uint64_t bit = static_cast<uint64_t>(t) < 64 ? (1ull << t) : 0;
        if (!(union_exact_mask & bit)) {
            return false;
        }
        // a member of a plain scalar type keeps a value of that type (an enum value has the base type of its enum)
        if ((union_scalar_mask & bit) && !n.isEnum()) {
            return true;
        }
        return unionAcceptsExactlyImpl(n);
    }

    //! returns true if \a ti is a union with an enum type that accepts the enum value \a n (qore#6277, qore#6407)
    DLLLOCAL static bool unionHasEnumTypeFor(const QoreTypeInfo* ti, const QoreValue& n);

    //! the fast path of the parameters of every call (see acceptInputParam()); left to the compiler to inline, as an
    //! inlining forced at every caller costs the calls of scalar parameters more
    /** An object is always checked, as before; a list or hash is accepted only if it was not freed under a weak
        reference, which a type takes as no value (qore#7760): the spec that matches tells whether to check it
        (QoreAcceptSpec::fast_accept), so that a scalar value and an object cost what they did, and the check is one
        inline load of the container's state (qore_container_is_freed())
    */
    DLLLOCAL bool acceptsRuntimeValueWithoutFilter(const QoreValue& n) const {
        if (n.isEnum()) {
            return false;
        }

        qore_type_t t = n.getType();
        // an object is always checked
        if (t == NT_OBJECT) {
            return false;
        }

        for (const QoreAcceptSpec& as : accept_vec) {
            // a plain type without a map (a typed callable checks the signature of the callable with the map of its
            // specs, qore#6660)
            if (as.fast_t == t) {
                return as.fast_accept || !qore_container_is_freed(n.getPtr(), t);
            }
        }
        return false;
    }

    //! Returns false if a value of base type \a t cannot be a value that a type takes as no value (see isDeadValue())
    /** true for every type from NT_LIST on, so that a scalar value costs one comparison: only an object, a list and a
        hash can be such a value
    */
    DLLLOCAL static constexpr bool mayBeDeadType(qore_type_t t) {
        static_assert(NT_HASH == NT_LIST + 1 && NT_OBJECT == NT_LIST + 2);
        return t >= NT_LIST;
    }

    //! Returns true if \a n is a value that a type takes as no value (qore#7760)
    /** A deleted object, held by a strong or a weak reference, and a list or hash freed under a weak reference (the
        empty stand-in read through it, or a copy of one: see qore_list_private::getFreedStandIn()) are no value for a
        type: a type that accepts no value takes them as no value, and converts them as it converts no value (an
        optional soft list type gives an empty list, as the soft list type does); any other type, a class type too,
        raises a type error.
    */
    DLLLOCAL static bool isDeadValue(const QoreValue& n);

    //! Returns true if \a n, whose base type is \a t, is a value that a type takes as no value (see isDeadValue())
    DLLLOCAL static bool isDeadValue(const QoreValue& n, qore_type_t t);

    //! Returns true if this is a typed callable type (code<...> or *code<...>; see QoreComplexCodeTypeInfo)
    /** A flag that the constructor of QoreComplexCodeTypeInfo sets, so that the type comparisons can ask it on every
        call (qore#6660)
    */
    DLLLOCAL bool isComplexCode() const {
        return complex_code;
    }

    //! Returns true if this is a type parameter (QoreTypeParameterTypeInfo, ex: \c T or \c *T)
    /** A flag that the constructors of QoreTypeParameterTypeInfo set, so that the substitution of type parameters,
        which classifies every type that it visits, does not need a dynamic_cast (issue #6126)
    */
    DLLLOCAL bool isTypeParameter() const {
        return type_parameter;
    }

    //! Returns true if this is a union type (QoreUnionTypeInfo)
    /** A flag that the constructor of QoreUnionTypeInfo sets, for the same reason as isTypeParameter() (issue #6126)
    */
    DLLLOCAL bool isUnion() const {
        return union_type;
    }

    //! Returns false if this is a typed callable type and \a n is a closure or call reference that it does not accept
    /** Only the signature is checked: a value that is no closure or call reference gives true (qore#6660)
    */
    DLLLOCAL bool complexCodeAcceptsCallable(const QoreValue& n) const;

    DLLLOCAL const QoreAcceptSpec& getFirstAcceptSpec() const {
        assert(!accept_vec.empty());
        return accept_vec[0];
    }

    DLLLOCAL const QoreAcceptSpec& getAcceptSpec(size_t index) const {
        assert(index < accept_vec.size());
        return accept_vec[index];
    }

    DLLLOCAL const q_accept_vec_t& getAcceptSpecs() const {
        return accept_vec;
    }

    //! Returns the spec that names the declaration, or the element or referenced type, that the type is made of
    /** A type that is refused has an accept spec that names nothing, while its return specs are kept (see
        setRefused()): whoever needs what a type is made of, not what it accepts, reads it here
    */
    DLLLOCAL const QoreTypeSpec& getNamingSpec() const {
        assert(!return_vec.empty());
        return return_vec[0].spec;
    }

    //! Calls \a f with each accept spec, or with each return spec of a refused type, until \a f returns true
    /** For whoever needs all that the specs of a type name; see getNamingSpec()

        @return true if \a f returned true
    */
    template <typename F>
    DLLLOCAL bool anyNamingSpec(F f) const {
        if (isRefused(this)) [[unlikely]] {
            for (const QoreReturnSpec& rs : return_vec) {
                if (f(rs.spec)) {
                    return true;
                }
            }
            return false;
        }
        for (const QoreAcceptSpec& as : accept_vec) {
            if (f(as.spec)) {
                return true;
            }
        }
        return false;
    }

    //! Returns true if \a ti is a parameterized class type whose type arguments name user declarations: a call with
    //! it as its receiver holds types read through it (issue #6419); one load, as it is tested for every call with a
    //! receiver
    DLLLOCAL static bool isUnsafeReceiver(const QoreTypeInfo* ti) {
        // relaxed: set when the type is made, or later, under the type lock, when a declaration that a type argument
        // names becomes mortal (QoreParameterizedClassTypeInfo::upgradeUserTypeArgs(); qore#7540)
        return ti && ti->unsafe_receiver.load(std::memory_order_relaxed);
    }

    DLLLOCAL static const QoreTypeInfo* getHardReference(const QoreTypeInfo* ti);

#if 0
    DLLLOCAL static const QoreTypeInfo* getRuntimeType(const QoreTypeInfo* ti);
#endif

    // static version of method, checking for null pointer
    DLLLOCAL static QoreHashNode* getAcceptTypes(const QoreTypeInfo* ti, bool simple = false) {
        ReferenceHolder<QoreHashNode> rv(new QoreHashNode(boolTypeInfo), nullptr);
        if (ti && hasType(ti)) {
            ti->getAcceptTypes(rv, simple);
        } else {
            rv->setKeyValue("any", true, nullptr);
        }
        return rv.release();
    }

    // static version of method, checking for null pointer
    DLLLOCAL static QoreHashNode* getReturnTypes(const QoreTypeInfo* ti, bool simple = false) {
        ReferenceHolder<QoreHashNode> rv(new QoreHashNode(boolTypeInfo), nullptr);
        if (ti && hasType(ti)) {
            ti->getReturnTypes(rv, simple);
        } else {
            rv->setKeyValue("any", true, nullptr);
        }
        return rv.release();
    }

    // static version of method, checking for null pointer
    DLLLOCAL static qore_type_t getSingleType(const QoreTypeInfo* ti) {
        return ti && hasType(ti) ? ti->getSingleType() : NT_ALL;
    }

    // static version of method, checking for null pointer
    DLLLOCAL static qore_type_t getBaseType(const QoreTypeInfo* ti) {
        return ti && hasType(ti) ? ti->getBaseType() : NT_ALL;
    }

    // static version of method, checking for null pointer
    DLLLOCAL static bool parseAcceptsReturns(const QoreTypeInfo* ti, qore_type_t t) {
        return ti && hasType(ti) ? ti->parseAcceptsReturns(t) : true;
    }

    // returns true if a value of the given base type may be accepted, possibly with a conversion
    DLLLOCAL static bool parseAcceptsBaseType(const QoreTypeInfo* ti, qore_type_t t) {
        return ti && hasType(ti) ? ti->parseAcceptsBaseType(t) : true;
    }

    // static version of method, checking for null pointer
    DLLLOCAL static qore_type_result_e parseReturns(const QoreTypeInfo* ti, QoreTypeSpec t) {
        return parseReturnsInline(ti, t);
    }

    //! parseReturns(), inlined explicitly for a call on a hot path whose inlining depended on the size of the libqore
    //! unit (qore#6494; tools/hot-inlining.txt)
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE static qore_type_result_e parseReturnsInline(const QoreTypeInfo* ti,
            QoreTypeSpec t) {
        // a value of a type parameter returns what its bound returns, or anything if it has none (qore#5774)
        if (const QoreTypeInfo* src = getTypeParameterSourceType(ti)) {
            ti = src;
        }
        return ti && hasType(ti) ? ti->parseReturns(t) : QTI_WILDCARD;
    }

    //! Returns true if the type returns no value (NOTHING), as parseReturnsInline(ti, NT_NOTHING) tells, ex: \c *T
    /** Read at run time by the ranking of a container argument for each candidate parameter (qore#8993), so the
        result, which depends only on the return types of the type, which never change, is computed once and cached
        on the type; that of a type parameter type, which its bound decides, is not cached
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE static bool returnsNothing(const QoreTypeInfo* ti) {
        if (!ti) {
            return true;
        }
        signed char c = ti->returns_nothing_cache.load(std::memory_order_relaxed);
        return c >= 0 ? static_cast<bool>(c) : ti->returnsNothingImpl();
    }

    //! Returns true if the type returns only scalar values and strings (int, float, number, bool, string, date,
    //! binary, NOTHING, NULL), none of which is an object or a container that can hold one
    /** The check of such a value against the type does not depend on the class context it runs in; false for a type
        that is not given (\c auto) or that can return any other value
    */
    DLLLOCAL static bool returnsOnlyScalars(const QoreTypeInfo* ti) {
        if (!ti || !hasType(ti)) {
            return false;
        }
        for (auto& i : ti->return_vec) {
            if (i.spec.getTypeSpec() != QTS_TYPE) {
                return false;
            }
            switch (i.spec.getType()) {
                case NT_INT:
                case NT_FLOAT:
                case NT_NUMBER:
                case NT_BOOLEAN:
                case NT_STRING:
                case NT_DATE:
                case NT_BINARY:
                case NT_NOTHING:
                case NT_NULL:
                    break;
                default:
                    return false;
            }
        }
        return true;
    }

    // static version of method, checking for null pointer
    DLLLOCAL static bool isReference(const QoreTypeInfo* ti) {
        return ti && ti->return_vec[0].spec.getType() == NT_REFERENCE;
    }

    //! Returns true if a local variable or parameter of type @a ti may hold a reference at run time
    /** Covers:
        - untyped / wildcard types where hasType(ti) is false (nullptr, @c auto, @c *auto, @c any, @c *any, @c auto!,
          @c *auto! — all have first accept spec NT_ALL so hasType() returns false);
        - statically declared reference types (isReference(ti): @c reference, @c *reference, @c reference<T>,
          @c *reference<T>);
        - type parameters (ti->isTypeParameter(): @c T, @c *T), which may instantiate to a reference type;
        - union types (getUnionType(ti)) where ANY member satisfies mayBeReference() (a null/retired member counts as
          true).
        Soft types (e.g. @c softint, @c softstring, @c softlist) convert or wrap values and never hold a reference, so
        mayBeReference() returns false for them.
    */
    DLLLOCAL static bool mayBeReference(const QoreTypeInfo* ti);

    // static version of method, checking for null pointer
    DLLLOCAL static const QoreTypeInfo* getReferenceTarget(const QoreTypeInfo* ti) {
        if (isReference(ti)) {
            const QoreTypeInfo* rv = ti->return_vec[0].spec.getComplexReference();
            return rv ? rv : anyTypeInfo;
        }
        return nullptr;
    }

    // static version of method, checking for null pointer
    // returns true if this type only returns the type given
    DLLLOCAL static bool isType(const QoreTypeInfo* ti, qore_type_t t) {
        return ti ? ti->isType(t) : false;
    }

    //! returns true if the type takes NOTHING at run time (no type takes everything); cached in the type
    /** a list whose element type does not take NOTHING cannot hold NOTHING (qore#6435)
    */
    DLLLOCAL static bool runtimeTakesNothing(const QoreTypeInfo* ti) {
        if (!ti || !hasType(ti)) {
            return true;
        }
        signed char c = ti->takes_nothing_cache.load(std::memory_order_relaxed);
        if (c >= 0) {
            return c;
        }
        bool rv = ti->runtimeAcceptsValue(QoreValue()) != QTI_NOT_EQUAL;
        ti->takes_nothing_cache.store(rv ? 1 : 0, std::memory_order_relaxed);
        return rv;
    }

    //! returns true if the element type of the complex list type \a lti takes NOTHING; cached in the list type
    /** a list whose element type does not take NOTHING cannot hold NOTHING (qore#6435)
    */
    DLLLOCAL static bool listElementTakesNothing(const QoreTypeInfo* lti) {
        signed char c = lti->list_elem_takes_nothing_cache.load(std::memory_order_relaxed);
        return c >= 0 ? c : listElementTakesNothingIntern(lti);
    }

    //! computes and caches the value returned by listElementTakesNothing()
    DLLLOCAL static bool listElementTakesNothingIntern(const QoreTypeInfo* lti);

    //! returns true if checking a value against the type can bind a reference element (qore#7391)
    /** True if the type is or contains, through list, softlist, hash and hashdecl member types and unions, a
        reference type (reference<T>, *reference<T>), whose check binds a reference to an lvalue of a wider type; a
        store whose target has such a type does not check its value with the target's lock held without a
        QoreReferenceBindProbe.  Cached in the type: the normal path is one relaxed load and test of the cached byte
        (see getStoreCheck()), and a type with no type restriction ("auto", "any") caches 0 like any other
        type that binds nothing.  A type that can bind, or whose byte is not known yet, is resolved out of line.
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE static bool mayBindReference(const QoreTypeInfo* ti) {
        const signed char c = getStoreCheck(ti);
        if (c >= 0) [[likely]] {
            return c == StoreCheckBind;
        }
        return getStoreCheckIntern(ti) == StoreCheckBind;
    }

    //! what the check of a value for a store does that must not be done with the lock of the target held
    /** The value of the cached byte of the type, which is negative as long as it is not known (see getStoreCheck())
    */
    enum StoreCheck : signed char {
        //! nothing
        StoreCheckPlain = 0,
        //! it can bind a reference (see mayBindReference()), and can read an iterator as well
        StoreCheckBind = 1,
        //! it makes a list of an object that is an iterator, whose methods run (a list<T> type, qore#9672)
        StoreCheckIterator = 2,
        //! as StoreCheckIterator, also for the elements and members of the value (such as hash<string, list<int>>)
        StoreCheckNestedIterator = 3,
    };

    //! returns the StoreCheck value of the type, or a negative value if it is not known yet: one load of a byte
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE static signed char getStoreCheck(const QoreTypeInfo* ti) {
        return ti ? ti->store_check_cache.load(std::memory_order_relaxed) : static_cast<signed char>(StoreCheckPlain);
    }

    //! returns the StoreCheck value of the type, which is computed and cached if it is not known; out of line and cold
    DLLLOCAL QORE_INTERN_NOINLINE QORE_INTERN_COLD static signed char getStoreCheckIntern(const QoreTypeInfo* ti);

    //! looks for getStoreCheckIntern() at the types that values inside a value of \a ti are stored with
    /** @param ti the type
        @param seen the types and hashdecls that were reached already
        @param nested set to true if one of those types reads an iterator

        @return true if one of the types, or \a ti itself, can bind a reference; the walk ends then
    */
    DLLLOCAL static bool storeCheckWalk(const QoreTypeInfo* ti, std::vector<const void*>& seen, bool& nested);

    //! returns true if the check of \a n for a store into an lvalue of type \a ti would read an iterator (qore#9672)
    /** \a n is an object that is an iterator, or a list or hash that is not of the type \a ti and that holds one, and
        the type converts an iterator to a list there; it can also be true for an iterator that the type keeps.  Runs
        no code, and takes no lock but the one of the changes through weak references, if one designates a container
        that is looked at (qore#9670).
    */
    DLLLOCAL QORE_INTERN_NOINLINE static bool storeReadsIterator(const QoreTypeInfo* ti, const QoreValue& n);

    //! as above, for one of the values that an operation stores
    /** @param found the containers that were found in the values of the operation
    */
    DLLLOCAL QORE_INTERN_NOINLINE static bool storeReadsIterator(const QoreTypeInfo* ti, const QoreValue& n,
            QoreStoreContainers& found);

    //! returns false if storeReadsIterator() is false for \a n, found with less work; true if it has to be called
    /** For the values that are stored normally, which hold no object where the type has a list: they are looked at in
        place, and the types only once for each container.  Every store of a list or hash into a type with a
        StoreCheckNestedIterator check pays this, and a merge into an object also for a type with a check that binds
        references or is not known yet.  For a type with a softlist, or with more than one type for the value,
        only the value is looked at (valueMayHoldIterator()).
    */
    DLLLOCAL QORE_INTERN_NOINLINE static bool storeMayReadIterator(const QoreTypeInfo* ti, const QoreValue& n);

    //! storeMayReadIterator() for all other types and values; true for a container that a weak reference designates
    /** @param depth the number of levels of containers to look at; true is returned for a value with more
        @param nested the number of entries to look at in the containers inside the value, reduced by those looked at;
        true is returned for a value with more: one that holds a container many times counts it each time
    */
    DLLLOCAL QORE_INTERN_NOINLINE static bool storeMayReadIteratorIntern(const QoreTypeInfo* ti, const QoreValue& n,
            unsigned depth, size_t& nested);

    //! storeMayReadIteratorIntern() for a container inside the value
    DLLLOCAL QORE_INTERN_NOINLINE static bool storeMayReadIteratorNested(const QoreTypeInfo* ti, const QoreValue& n,
            unsigned depth, size_t& nested);

    //! storeMayReadIterator() for a hash whose members are stored into the hashdecl \a hd
    DLLLOCAL QORE_INTERN_NOINLINE static bool storeMayReadIteratorHashDecl(const TypedHashDecl* hd,
            const QoreHashNode& h, unsigned depth, size_t& nested);

    //! returns the hashdecl of a hashdecl type or of its or-nothing type, else nullptr
    DLLLOCAL QORE_INTERN_NOINLINE static const TypedHashDecl* storeHashDecl(const QoreTypeInfo* ti);

    //! returns false if \a n is no object and holds none at any depth, so that no store of it reads an iterator
    /** @param entries the number of entries to look at, reduced by those looked at; true is returned for a value with
        more, as a value can be stored without a look at its entries
    */
    DLLLOCAL QORE_INTERN_NOINLINE static bool valueMayHoldIterator(const QoreValue& n, unsigned& entries);

    //! returns true if \a n is no object and no container, or a small container that holds no object at any depth
    /** No store of such a value reads an iterator, whatever the type is: found without a type, with a look at a few
        entries only.  It returns false for a weak list or hash and an opaque reference, whatever they hold, and says
        nothing about the value then.  A weak reference to an object is not an object here: no store reads an iterator
        through one.
    */
    DLLLOCAL QORE_INTERN_NOINLINE static bool storeValueIsPlain(const QoreValue& n);

    //! returns true if storeValueIsPlain() is true for each member of the hash
    DLLLOCAL QORE_INTERN_NOINLINE static bool storeValuesArePlain(const QoreHashNode& h);

    //! the number of entries that storeMayReadIterator() looks at in the containers inside a value
    static constexpr size_t StoreNestedEntriesMax = 1000000;

    //! the number of entries that valueMayHoldIterator() looks at for one value
    static constexpr unsigned StoreEntriesMax = 256;

    //! the number of entries of a container whose look costs less than finding the type of a member
    static constexpr unsigned StoreEntriesPlain = 8;

    //! the bits of the cached byte that says for which containers storeMayReadIterator() only looks for objects
    /** For a list or hash whose only element or member type has a StoreCheckIterator check, such as the hash of a
        hash<string, list<int>> type, or for the hash of a hashdecl whose members all have such a check or none: an
        entry that is not an object cannot be read as an iterator there.
    */
    enum StoreEntriesMask : unsigned char {
        StoreEntriesList = 1,
        StoreEntriesHash = 2,
        //! the members of the type's hashdecl were looked at: StoreEntriesHash is set if none can hold an iterator
        StoreEntriesMembersKnown = 4,
        //! an or-nothing type, for which neither StoreEntriesList nor StoreEntriesHash is set
        StoreEntriesOrNothing = 8,
        //! a hash was looked at with the types of its members: StoreEntriesHash is set if it can be
        StoreEntriesHashKnown = 16,
    };

    //! returns true if an operation that stores values into a container must check them before it changes it
    /** The check of a value can bind a reference (qore#7391), or would read an iterator (qore#9672): the operation
        calls qore_container_store_probe() then.  One load and test of a byte for a type whose check does neither.

        @param ti the type of the elements or members of the container, or a type that includes it
        @param cti the type of the container: an operand of this type holds no value to convert
        @param operand the value stored
        @param merge true if the elements or members of \a operand are stored, false if it is stored itself
        @param no_value true if the target is an lvalue with no value, for which += makes the container
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE static bool storeNeedsProbe(const QoreTypeInfo* ti, const QoreTypeInfo* cti,
            const QoreValue& operand, bool merge, bool no_value = false) {
        return getStoreCheck(ti) == StoreCheckPlain ? false
            : storeNeedsProbeIntern(ti, cti, operand, merge, no_value);
    }

    //! the part of storeNeedsProbe() for a type whose check can do something; out of line
    DLLLOCAL QORE_INTERN_NOINLINE static bool storeNeedsProbeIntern(const QoreTypeInfo* ti, const QoreTypeInfo* cti,
            const QoreValue& operand, bool merge, bool no_value);

    //! what the conversion of a value for a type can run (qore#9670)
    enum : signed char {
        //! member initializers of a hashdecl that are code
        ConvertRunsInitializer = 1,
        //! the methods of an iterator, whose values make a list
        ConvertReadsIterator = 2,
    };

    //! returns whether converting a value for the type can run Qore code: ConvertRunsInitializer, ConvertReadsIterator
    /** A hash that is converted to a hashdecl, as an element of a container, gets the default values of the members
        that it does not give, and an iterator is read for a list type.  A store that holds the lock of the changes
        through weak references does not run such code (see QoreReferenceBind.h).  Cached in the type, as
        mayBindReference() is.
    */
    DLLLOCAL static signed char convertMayRunCode(const QoreTypeInfo* ti) {
        if (!ti) {
            return 0;
        }
        const signed char c = ti->convert_runs_code_cache.load(std::memory_order_relaxed);
        return c >= 0 ? c : convertMayRunCodeIntern(ti);
    }

    //! computes and caches the value of convertMayRunCode()
    DLLLOCAL QORE_INTERN_NOINLINE QORE_INTERN_COLD static signed char convertMayRunCodeIntern(const QoreTypeInfo* ti);

    //! returns what converting a value for \a ti can run; \a seen holds the types and hashdecls being walked
    DLLLOCAL static signed char convertMayRunCodeWalk(const QoreTypeInfo* ti, std::vector<const void*>& seen);

    //! returns the list type whose element type is the or-nothing type of the element type of the complex list type
    //! \a lti (list<*int> for list<int>), or \a lti if its element type takes NOTHING; cached in the list type
    //! (qore#6435)
    DLLLOCAL static const QoreTypeInfo* getOrNothingListType(const QoreTypeInfo* lti) {
        const QoreTypeInfo* rv = lti->or_nothing_list_cache.load(std::memory_order_acquire);
        return rv ? rv : getOrNothingListTypeIntern(lti);
    }

    //! computes and caches the type returned by getOrNothingListType()
    DLLLOCAL static const QoreTypeInfo* getOrNothingListTypeIntern(const QoreTypeInfo* lti);

    //! Returns the type cached by getOrNothingListType(), or nullptr
    DLLLOCAL const QoreTypeInfo* getOrNothingListTypeCache() const {
        return or_nothing_list_cache.load(std::memory_order_acquire);
    }

    //! Sets the type returned by getOrNothingListType(); the caller holds the type lock (see
    //! qore_set_or_nothing_list_type_cache())
    DLLLOCAL void setOrNothingListTypeCache(const QoreTypeInfo* ti) const {
        or_nothing_list_cache.store(ti, std::memory_order_release);
    }

    //! Returns the reference type of this type (reference<T> for T) if it is cached, otherwise nullptr
    /** Read without a lock by qore_get_complex_reference_type(): the cached type is always the one that the cache of
        reference types holds for this type, so that the type of a reference has the same identity whichever way it
        is looked up (qore#7269)
    */
    DLLLOCAL const QoreTypeInfo* getComplexReferenceTypeCache() const {
        return complex_reference_cache.load(std::memory_order_acquire);
    }

    //! Sets or clears the type returned by getComplexReferenceTypeCache(); the caller holds the lock of the cache of
    //! reference types and changes its entry for this type at the same time
    DLLLOCAL void setComplexReferenceTypeCache(const QoreTypeInfo* ti) const {
        complex_reference_cache.store(ti, std::memory_order_release);
    }

    // static version of method, checking for null pointer
    DLLLOCAL static qore_type_result_e runtimeAcceptsValue(const QoreTypeInfo* ti, const QoreValue n) {
        return ti && hasType(ti) ? ti->runtimeAcceptsValue(n) : QTI_WILDCARD;
    }

    // static version of method, checking for null pointer
    DLLLOCAL static qore_type_result_e runtimeAcceptsValueOrFold(const QoreTypeInfo* ti, const QoreValue n) {
        return ti && hasType(ti) ? ti->runtimeAcceptsValueOrFold(n) : QTI_WILDCARD;
    }

    //! Matches a call argument against a parameter type for runtime variant selection
    /** Gives the same result as runtimeAcceptsValue(), except for a non-empty list or hash whose element type is
        untyped (a container built at runtime without a declared element type, such as by a language binding).
        Such a value is accepted by a typed list, softlist or hash parameter type with QTI_AMBIGUOUS when every
        element is accepted by the element type, as binding the argument then converts it, element by element, as
        an assignment does; an element that is not accepted gives QTI_NOT_EQUAL.

        @param ti the parameter type
        @param n the argument value
        @param quality set to the match quality that ranks variants whose primary scores are equal: the worst
        element match for an element-checked container, otherwise the result itself
        @param content_dependent set to true if the result depends on the elements of the value, so that another
        value of the same type can give a different result; never set to false

        @see design/container-element-folding.md
    */
    DLLLOCAL static qore_type_result_e runtimeAcceptsCallArg(const QoreTypeInfo* ti, const QoreValue& n,
            int& quality, bool& content_dependent);

    //! Explicit-policy counterpart used by declaration- and invocation-bound argument filters.
    DLLLOCAL static qore_type_result_e runtimeAcceptsCallArg(const QoreTypeInfo* ti, const QoreValue& n,
            int& quality, bool& content_dependent, LexicalSemanticPolicy policy);

    //! Parse-time call argument matching for overload resolution (qore#8993).
    /** Computes the tie-break quality for typed container arguments (hashdecl, complex hash, complex list, complex
        buffer) matching runtimeAcceptsCallArg(), without altering primary parseAccepts() scores. Sets \a container_rank
        to true when the parameter is a container type ranked by container quality against \a arg.
    */
    DLLLOCAL static qore_type_result_e parseAcceptsCallArg(const QoreTypeInfo* param, const QoreTypeInfo* arg,
            bool& may_not_match, bool& may_need_filter, qore_type_result_e& max_result, int& quality,
            bool& container_rank, bool known_initial_assignment = false);

    DLLLOCAL static qore_type_result_e runtimeAcceptsValue(const QoreTypeInfo* ti, const QoreValue& n,
            LexicalSemanticPolicy policy, bool fold = false);

    template <typename MatchPolicy>
    DLLLOCAL static qore_type_result_e runtimeAcceptsCallArgImpl(const QoreTypeInfo* ti, const QoreValue& n,
            int& quality, bool& content_dependent, MatchPolicy policy);

    // static version of method, checking for null pointer
    DLLLOCAL static qore_type_result_e parseAccepts(const QoreTypeInfo* first, const QoreTypeInfo* second) {
        if (first == second) {
            return QTI_IDENT;
        }
        bool may_not_match = false;
        bool may_need_filter = false;
        qore_type_result_e max_result = QTI_NOT_EQUAL;
        return parseAccepts(first, second, may_not_match, may_need_filter, max_result);
    }

    // static version of method, checking for null pointer
    DLLLOCAL static qore_type_result_e parseAccepts(const QoreTypeInfo* first, const QoreTypeInfo* second,
            bool& may_not_match) {
        if (first == second) {
            return QTI_IDENT;
        }
        bool may_need_filter = false;
        qore_type_result_e max_result = QTI_NOT_EQUAL;
        return parseAccepts(first, second, may_not_match, may_need_filter, max_result);
    }

    DLLLOCAL static qore_type_result_e parseAccepts(const QoreTypeInfo* first, const QoreTypeInfo* second,
            bool& may_not_match, bool& may_need_filter) {
        if (first == second) {
            return QTI_IDENT;
        }
        qore_type_result_e max_result = QTI_NOT_EQUAL;
        return parseAccepts(first, second, may_not_match, may_need_filter, max_result);
    }

    // static version of method, checking for null pointer
    DLLLOCAL static qore_type_result_e parseAccepts(const QoreTypeInfo* first, const QoreTypeInfo* second,
            bool& may_not_match, bool& may_need_filter, qore_type_result_e& max_result,
            bool known_initial_assignment = false);

    //! Returns the type that a value of a type parameter has in generic code, if \a ti is a type parameter
    /** A value of a bounded type parameter (\c T: \c int) has its bound (an upper bound); a value of an unbounded one
        can have any type, so it is a may-match checked at run time (\c auto); \c *T has the or-nothing type of its
        bound (qore#5774)

        @return the type, or nullptr if \a ti is not a type parameter
    */
    DLLLOCAL static const QoreTypeInfo* getTypeParameterSourceType(const QoreTypeInfo* ti);

    // static version of method, checking for null pointer
    DLLLOCAL static qore_type_result_e runtimeTypeMatch(const QoreTypeInfo* first, const QoreTypeInfo* second) {
        //printd(5, "QoreTypeInfo::runtimeTypeMatch() %p '%s' (ht: %d) <=> %p '%s' (ht: %d)\n", first,
        //    QoreTypeInfo::getName(first), QoreTypeInfo::hasType(first), second, QoreTypeInfo::getName(second),
        //    QoreTypeInfo::hasType(second));
        if (first == second) {
            return QTI_IDENT;
        }
        if (!hasType(second)) {
            return !hasType(first) ? QTI_NEAR : QTI_AMBIGUOUS;
        }
        return QoreTypeInfo::hasType(first) ? first->runtimeTypeMatch(second) : QTI_AMBIGUOUS;
    }

    //! Matches the target types of two reference types, of which \a second is the expecting one
    /** @return the result of runtimeTypeMatch(), or, if they do not match, QTI_AMBIGUOUS if outputSuperSetOf() is
        true, otherwise QTI_NOT_EQUAL; the types that both compare are compared once
    */
    DLLLOCAL static qore_type_result_e referenceTargetMatch(const QoreTypeInfo* first, const QoreTypeInfo* second);

    //! Returns the subtype of a date type: 1 for date<absolute>, 2 for date<relative> (with or without NOTHING), 0 for
    //! any other type (issue #5722)
    DLLLOCAL static int getDateSubtype(const QoreTypeInfo* ti) {
        if (ti == dateAbsoluteTypeInfo || ti == dateAbsoluteOrNothingTypeInfo) {
            return 1;
        }
        if (ti == dateRelativeTypeInfo || ti == dateRelativeOrNothingTypeInfo) {
            return 2;
        }
        return 0;
    }

    //! Returns the type of a value known at parse time, such as the value of a constant: a date has the type of its
    //! subtype, as a date literal does (issue #5722)
    DLLLOCAL static const QoreTypeInfo* getKnownValueType(const QoreValue& val) {
        if (val.getType() == NT_DATE) {
            return val.get<const DateTimeNode>()->isRelative() ? dateRelativeTypeInfo : dateAbsoluteTypeInfo;
        }
        return val.getTypeInfo();
    }

    //! Returns the type of the run-time values of a type: date<absolute> and date<relative> are date (issue #5722)
    /** A date value has no subtype at run time, so a type that the parser keeps for code that follows, such as the
        value type of a container built from a literal, the common type of a ternary or the narrowed type of a local,
        is the plain date type, while the expression itself keeps its subtype for the checks of its own use.
    */
    DLLLOCAL static const QoreTypeInfo* getRuntimeValueType(const QoreTypeInfo* ti) {
        if (ti == dateAbsoluteTypeInfo || ti == dateRelativeTypeInfo) {
            return dateTypeInfo;
        }
        if (ti == dateAbsoluteOrNothingTypeInfo || ti == dateRelativeOrNothingTypeInfo) {
            return dateOrNothingTypeInfo;
        }
        return ti;
    }

    //! Returns true if one type is date<absolute> and the other date<relative>, with or without NOTHING (issue #5722)
    /** Both accept and return dates, so only their subtypes tell them apart; a value of one is never a value of the
        other.
    */
    DLLLOCAL static bool isDateSubtypeMismatch(const QoreTypeInfo* first, const QoreTypeInfo* second) {
        int first_subtype = getDateSubtype(first);
        if (!first_subtype) {
            return false;
        }
        int second_subtype = getDateSubtype(second);
        return second_subtype && second_subtype != first_subtype;
    }

    // static version of method, checking for null pointer
    DLLLOCAL static qore_type_t getSingleReturnType(const QoreTypeInfo* ti) {
        if (!hasType(ti) || ti->return_vec.size() > 1)
            return NT_ALL;
        return ti->return_vec[0].spec.getType();
    }

    // static version of method, checking for null pointer
    /** false for a type parameter, whose value has a type known only when the code runs (qore#5774)
    */
    DLLLOCAL static bool returnsSingle(const QoreTypeInfo* ti) {
        return ti && hasType(ti) ? ti->return_vec.size() == 1 && !ti->return_vec[0].spec.getTypeParameterTypeInfo()
            : false;
    }

    // static version of method, checking for null pointer
    DLLLOCAL static bool acceptsSingle(const QoreTypeInfo* ti) {
        return ti && hasType(ti) ? ti->getAcceptVecSize() == 1 : false;
    }

    // static version of method, checking for null pointer
    DLLLOCAL static const QoreClass* getUniqueReturnClass(const QoreTypeInfo* ti) {
        if (!ti || ti->return_vec.size() > 1 || !hasType(ti))
            return nullptr;
        return ti->return_vec[0].spec.getClass();
    }

    //! returns the class if the type returns only objects of a single class or no value (\c *X), otherwise nullptr
    DLLLOCAL static const QoreClass* getUniqueReturnClassOrNothing(const QoreTypeInfo* ti) {
        if (!ti || ti->return_vec.size() != 2 || !hasType(ti)) {
            return nullptr;
        }
        for (unsigned i = 0; i < 2; ++i) {
            const QoreClass* qc = ti->return_vec[i].spec.getClass();
            if (qc && ti->return_vec[!i].spec.getType() == NT_NOTHING) {
                return qc;
            }
        }
        return nullptr;
    }

    // static version of method, checking for null pointer; always inlined: tryExecuteInterpreterInlineIRMethod() is
    // forced into the IR interpreter's execute() by the early inliner, before its callees are inlined into it, and
    // after that GCC's own inlining into the very large execute() is held back by its growth limits, which left this
    // function as an out-of-line call on the IR method call path (issue #6381)
    DLLLOCAL static QORE_INTERN_ALWAYS_INLINE const QoreParameterizedClassTypeInfo* getParameterizedClassType(
            const QoreTypeInfo* ti) {
        if (!ti || ti->return_vec.empty() || !hasType(ti)) {
            return nullptr;
        }
        return ti->return_vec[0].spec.getParameterizedClassTypeInfo();
    }

    // static version of method, checking for null pointer
    DLLLOCAL static const QoreWildcardTypeInfo* getWildcardType(const QoreTypeInfo* ti) {
        if (!ti || !hasType(ti)) {
            return nullptr;
        }
        if (!ti->return_vec.empty()) {
            const QoreWildcardTypeInfo* rv = ti->return_vec[0].spec.getWildcardTypeInfo();
            if (rv) {
                return rv;
            }
        }
        return ti->isAcceptVecEmpty() ? nullptr : ti->getFirstAcceptSpec().spec.getWildcardTypeInfo();
    }

    // static version of method, checking for null pointer
    DLLLOCAL static const QoreTypeInfo* getAbstractIteratorElementType(const QoreTypeInfo* iteratorTypeInfo);

    // static version of method, checking for null pointer
    DLLLOCAL static const TypedHashDecl* getUniqueReturnHashDecl(const QoreTypeInfo* ti) {
        if (!ti || ti->return_vec.size() > 1 || !hasType(ti))
            return nullptr;
        return ti->return_vec[0].spec.getHashDecl();
    }

    // static version of method, checking for null pointer
    DLLLOCAL static const QoreEnumDecl* getUniqueReturnEnum(const QoreTypeInfo* ti) {
        if (!ti || ti->return_vec.size() > 1 || !hasType(ti)) {
            return nullptr;
        }
        return ti->return_vec[0].spec.getEnum();
    }

    // static version of method, checking for null pointer
    DLLLOCAL static const QoreTypeInfo* getUniqueReturnComplexHash(const QoreTypeInfo* ti) {
        if (!ti || ti->return_vec.size() > 1 || !hasType(ti))
            return nullptr;
        return ti == autoHashTypeInfo ? autoTypeInfo : ti->return_vec[0].spec.getComplexHash();
    }

    // static version of method, checking for null pointer
    DLLLOCAL static const QoreTypeInfo* getUniqueReturnComplexList(const QoreTypeInfo* ti) {
        if (!ti || ti->return_vec.size() > 1 || !hasType(ti))
            return nullptr;
        return ti == autoListTypeInfo || ti == softAutoListTypeInfo
            ? autoTypeInfo
            : ti->return_vec[0].spec.getComplexList();
    }

    // static version of method, checking for null pointer
    DLLLOCAL static const QoreTypeInfo* getUniqueReturnComplexBuffer(const QoreTypeInfo* ti) {
        if (!ti || ti->return_vec.size() > 1 || !hasType(ti)) {
            return nullptr;
        }
        return ti->return_vec[0].spec.getComplexBuffer();
    }

    //! Returns the complex buffer type info if this is a concrete buffer<T> type
    DLLLOCAL static const QoreComplexBufferTypeInfo* getComplexBufferType(const QoreTypeInfo* ti);

    //! Returns the complex code type info if this is a typed callable type
    /** @param ti the type to check
        @return the QoreComplexCodeTypeInfo pointer if this is a typed callable, nullptr otherwise
    */
    DLLLOCAL static const class QoreComplexCodeTypeInfo* getComplexCodeType(const QoreTypeInfo* ti);

    //! Returns the union type info if this is a union type
    /** @param ti the type to check
        @return the QoreUnionTypeInfo pointer if this is a union type, nullptr otherwise
    */
    DLLLOCAL static const class QoreUnionTypeInfo* getUnionType(const QoreTypeInfo* ti);

    //! Checks if two typed callable types have compatible signatures
    /** This is used for additional type checking when assigning closures/call references
        to typed code variables. Standard variance rules apply:
        - Return types: covariant (source can be more specific)
        - Parameter types: contravariant (source can be more general)

        @param target the target type (typed code variable)
        @param source the source type (closure/call reference)
        @return true if compatible, false otherwise
    */
    DLLLOCAL static bool checkComplexCodeCompatibility(const QoreTypeInfo* target, const QoreTypeInfo* source);

    //! Returns the element type info for an iterator class based on source type
    /** For HashPairIterator with source hash<string, int>: returns the type info for
        hash<KeyValueInfo<int>> where KeyValueInfo has key: string and value: int
        For HashKeyIterator with source hash<string, int>: returns the type info for string
        For HashIterator with source hash<string, int>: returns the type info for int (value type)
        For ListIterator with source list<T>: returns the type info for T

        @param iteratorClass the iterator class (e.g., HashPairIterator)
        @param sourceTypeInfo the type of the source expression (e.g., hash<string, int>)
        @return the element type info (QoreTypeInfo pointer), or nullptr if unknown

        @since Qore 3.0
    */
    DLLLOCAL static const QoreTypeInfo* getIteratorElementType(const QoreClass* iteratorClass,
        const QoreTypeInfo* sourceTypeInfo);

    //! Returns the implicit argument type for a functional operator's iterator expression
    /** This helper function extracts the implicit argument type from an iterator expression,
        checking both list element types and iterator class element types.

        @param iteratorExpr the iterator expression value (e.g., h.pairIterator())
        @param iteratorTypeInfo the type info of the iterator expression
        @return the implicit argument type for the iterator, or nullptr if unknown

        @since Qore 3.0
    */
    DLLLOCAL static const QoreTypeInfo* getImplicitArgTypeForIterator(const QoreValue& iteratorExpr,
        const QoreTypeInfo* iteratorTypeInfo);

    //! Returns a KeyValueInfo hash type with the given value type
    /** @param valueType the type for the "value" member
        @return the KeyValueInfo type with the specified value type

        @since Qore 3.0
    */
    DLLLOCAL static const QoreTypeInfo* getHashPairType(const QoreTypeInfo* valueType);

    // static version of method, checking for null pointer
    DLLLOCAL static const QoreTypeInfo* getUniqueReturnComplexSoftList(const QoreTypeInfo* ti) {
        if (!ti || ti->return_vec.size() > 1 || !hasType(ti))
            return nullptr;
        return ti == softAutoListTypeInfo ? autoTypeInfo : ti->return_vec[0].spec.getComplexSoftList();
    }

    // static version of method, checking for null pointer
    DLLLOCAL static const QoreTypeInfo* getUniqueReturnComplexReference(const QoreTypeInfo* ti) {
        if (!ti || ti->return_vec.size() > 1 || !hasType(ti))
            return nullptr;
        return ti->return_vec[0].spec.getComplexReference();
    }

    // static version of method, checking for null pointer
    DLLLOCAL static const QoreTypeInfo* getReturnComplexHashOrNothing(const QoreTypeInfo* ti);

    // static version of method, checking for null pointer; returns the value type of reference<T> or *reference<T>
    DLLLOCAL static const QoreTypeInfo* getReturnComplexReferenceOrNothing(const QoreTypeInfo* ti) {
        if (!ti || !hasType(ti)) {
            return nullptr;
        }
        if (ti->return_vec.size() > 1) {
            if (ti->return_vec.size() != 2 || ti->return_vec[1].spec.match(NT_NOTHING) != QTI_IDENT) {
                return nullptr;
            }
        }
        return ti->return_vec[0].spec.getComplexReference();
    }

    // static version of method, checking for null pointer
    DLLLOCAL static const QoreTypeInfo* getReturnComplexListOrNothing(const QoreTypeInfo* ti) {
        if (!ti || !hasType(ti))
            return nullptr;
        if (ti->return_vec.size() > 1) {
            if (ti->return_vec.size() != 2 || (ti->return_vec[1].spec.match(NT_NOTHING) != QTI_IDENT))
                return nullptr;
        }
        return ti == autoListTypeInfo
            || ti == autoListOrNothingTypeInfo
            || ti == softAutoListTypeInfo
            || ti == softAutoListOrNothingTypeInfo
            ? autoTypeInfo
            : ti->return_vec[0].spec.getComplexList();
    }

    // static version of method, checking for null pointer; returns the element type of softlist<T> or *softlist<T>
    DLLLOCAL static const QoreTypeInfo* getReturnComplexSoftListOrNothing(const QoreTypeInfo* ti) {
        if (!ti || !hasType(ti)) {
            return nullptr;
        }
        if (ti->return_vec.size() > 1) {
            if (ti->return_vec.size() != 2 || (ti->return_vec[1].spec.match(NT_NOTHING) != QTI_IDENT)) {
                return nullptr;
            }
        }
        return ti->return_vec[0].spec.getComplexSoftList();
    }

    // static version of method, checking for null pointer
    DLLLOCAL static const QoreTypeInfo* getReturnComplexBufferOrNothing(const QoreTypeInfo* ti);

    // static version of method, checking for null pointer
    DLLLOCAL static bool hasComplexType(const QoreTypeInfo* ti) {
        if (!ti) {
            return false;
        }
        return ti == autoTypeInfo || isComplex(ti);
    }

    // static version of method, checking for null pointer
    DLLLOCAL static bool hasType(const QoreTypeInfo* ti) {
        if (!ti) {
            return false;
        }
        assert(!ti->isAcceptVecEmpty());
        if (ti->getFirstAcceptSpec().spec.getType() == NT_ALL) {
            return false;
        }
        return true;
    }

    // static version of method, checking for null pointer
    DLLLOCAL static bool needsScan(const QoreTypeInfo* ti) {
        return ti && hasType(ti) ? ti->needsScanImpl() : true;
    }

    // static version of method, checking for null pointer
    DLLLOCAL static const char* getName(const QoreTypeInfo* ti) {
        if (!ti) {
            return NO_TYPE_INFO;
        }
        const char* name = ti->tname.c_str();
        return name && *name ? name : NO_TYPE_INFO;
    }

    // static version of method, checking for null pointer
    DLLLOCAL static const char* getSimpleName(const QoreTypeInfo* ti) {
        return ti ? ti->getSimpleName() : NO_TYPE_INFO;
    }

    // static version of method, checking for null pointer
    DLLLOCAL static const char* getPath(const QoreTypeInfo* ti) {
        if (!ti) {
            return NO_TYPE_INFO;
        }
        const char* path = ti->getPathImpl();
        return path && *path ? path : getName(ti);
    }

    // static version of method, checking for null pointer
    DLLLOCAL static void getThisType(const QoreTypeInfo* ti, QoreString& str) {
        if (ti)
            ti->getThisTypeImpl(str);
        else
            str.sprintf("no value");
    }

    //! Describes both types in a diagnostic, qualifying class names when their short forms collide.
    DLLLOCAL static void describeTypeComparison(QoreString& str, const QoreTypeInfo* left, const char* separator,
        const QoreTypeInfo* right);
    DLLLOCAL static bool diagnosticNamesCollide(const QoreTypeInfo* left, const QoreTypeInfo* right);
    DLLLOCAL static std::string diagnosticTypePath(const QoreTypeInfo* ti);

    // static version of method, checking for null pointer; inlined explicitly: the fast path of the parameters of
    // every call, whose inlining depended on the size of the libqore unit (qore#6494; tools/hot-inlining.txt)
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE static void acceptInputParam(const QoreTypeInfo* ti, int param_num,
            const char* param_name, QoreValue& n, ExceptionSink* xsink) {
        if (hasType(ti)) {
            if (ti->acceptsRuntimeValueWithoutFilter(n)) {
                return;
            }
            ti->acceptInputIntern(xsink, "parameter", false, param_num, param_name, n);
        } else if (ti != autoTypeInfo) {
            stripTypeInfo(n, xsink);
        }
    }

    DLLLOCAL static void acceptInputParam(const QoreTypeInfo* ti, int param_num, const char* param_name,
            QoreValue& n, ExceptionSink* xsink, LexicalSemanticPolicy policy);

    // static version of method, checking for null pointer
    DLLLOCAL static void acceptInputMember(const QoreTypeInfo* ti, const char* member_name, QoreValue& n,
            ExceptionSink* xsink) {
        if (hasType(ti)) {
            if (ti->acceptsRuntimeValueWithoutFilter(n)) {
                return;
            }
            ti->acceptInputIntern(xsink, "member", true, -1, member_name, n);
        } else if (ti != autoTypeInfo) {
            stripTypeInfo(n, xsink);
        }
    }

    DLLLOCAL static void acceptInputMember(const QoreTypeInfo* ti, const char* member_name, QoreValue& n,
            ExceptionSink* xsink, LexicalSemanticPolicy policy) {
        if (hasType(ti)) {
            if (ti->acceptsRuntimeValueWithoutFilter(n)) {
                return;
            }
            ti->acceptInputIntern(xsink, "member", true, -1, member_name, n, policy);
        } else if (ti != autoTypeInfo) {
            stripTypeInfo(n, xsink);
        }
    }

    // static version of method, checking for null pointer
    DLLLOCAL static void acceptInputKey(const QoreTypeInfo* ti, const char* member_name, QoreValue& n,
            ExceptionSink* xsink, q_lvalue_vts_e vts = QLVTS_None) {
        if (hasType(ti)) {
            ti->acceptInputIntern(xsink, "key", false, -1, member_name, n, nullptr, vts);
        } else if (ti != autoTypeInfo) {
            stripTypeInfo(n, xsink);
        }
    }

    DLLLOCAL static void acceptInputKey(const QoreTypeInfo* ti, const char* key, QoreValue& n,
            ExceptionSink* xsink, LexicalSemanticPolicy policy) {
        if (hasType(ti)) {
            ti->acceptInputIntern(xsink, "key", false, -1, key, n, policy);
        } else if (ti != autoTypeInfo) {
            stripTypeInfo(n, xsink);
        }
    }

    // static version of method, checking for null pointer
    DLLLOCAL static QORE_INTERN_ALWAYS_INLINE void acceptAssignment(const QoreTypeInfo* ti, const char* text, QoreValue& n,
            ExceptionSink* xsink, LValueHelper* lvhelper = nullptr) {
        assert(text && text[0] == '<');
        if (hasType(ti)) {
            // the helper is deliberately not forwarded into the conversion chain: it changes
            // temporary lifetime there and a reference assignment would build a second
            // LValueHelper under this one's write lock (issue #2889).  Only the diagnostic target
            // (container kind and, for a hash, the key) is carried.
            q_lvalue_vts_e vts = lvalueValueTypeSource(lvhelper, text);
            ti->acceptInputIntern(xsink, "lvalue", false, -1, text, n, nullptr, vts);
        } else if (ti != autoTypeInfo) {
            stripTypeInfo(n, xsink, lvhelper);
        }
    }

    //! Native assignment APIs inherit only their active native invocation; untyped assignments need no lookup.
    DLLLOCAL static void acceptAssignmentNative(const QoreTypeInfo* ti, const char* text, QoreValue& n,
            ExceptionSink* xsink, LValueHelper* lvhelper) {
        assert(text && text[0] == '<');
        if (hasType(ti)) {
            q_lvalue_vts_e vts = lvalueValueTypeSource(lvhelper, text);
            ti->acceptInputIntern(xsink, "lvalue", false, -1, text, n, qore_get_native_semantic_policy(), nullptr, vts);
        } else if (ti != autoTypeInfo) {
            stripTypeInfo(n, xsink, lvhelper);
        }
    }

    //! Filters a source operation with its immutable compatibility policy.
    DLLLOCAL static void acceptAssignment(const QoreTypeInfo* ti, const char* text, QoreValue& n,
            ExceptionSink* xsink, LexicalSemanticPolicy policy, LValueHelper* lvhelper = nullptr) {
        assert(text && text[0] == '<');
        if (hasType(ti)) {
            q_lvalue_vts_e vts = lvalueValueTypeSource(lvhelper, text);
            ti->acceptInputIntern(xsink, "lvalue", false, -1, text, n, policy, nullptr, vts);
        } else if (ti != autoTypeInfo) {
            stripTypeInfo(n, xsink, lvhelper);
        }
    }

    //! As acceptAssignment(), for the operand of a store that is converted with no lock held (qore#9670)
    /** The lvalue is not there any more: the store read from it what the diagnostics need.

        @param name the description of the assignment or the name of the hash key
        @param vts the source of the type
        @param native true for an assignment by native code
        @param policy the lexical semantic policy, or nullptr
    */
    DLLLOCAL static void acceptDeferredAssignment(const QoreTypeInfo* ti, const char* name, QoreValue& n,
            q_lvalue_vts_e vts, bool native, const LexicalSemanticPolicy* policy, ExceptionSink* xsink) {
        assert(hasType(ti));
        if (native) {
            ti->acceptInputIntern(xsink, "lvalue", false, -1, name, n, qore_get_native_semantic_policy(), nullptr,
                vts);
        } else if (policy) {
            ti->acceptInputIntern(xsink, "lvalue", false, -1, name, n, *policy, nullptr, vts);
        } else {
            ti->acceptInputIntern(xsink, "lvalue", false, -1, name, n, nullptr, vts);
        }
    }

    //! As acceptAssignment(), for the lvalue of a weak (:=) or opaque (@=) assignment (qore#7619)
    /** The conversion itself refuses to wrap a value that is not a list in a new list (a softlist type, also as the
        member of a union), to convert no value (NOTHING or NULL) to a new empty list, or to materialize an iterator to
        a new list (a list type), before the iterator is iterated: it raises RUNTIME-TYPE-ERROR, as the weak or opaque
        reference would designate the new list, a temporary, instead of the value assigned.  A value that needs no
        conversion is accepted as by acceptAssignment(), at the same cost: always inlined, as acceptAssignment() is.

        @param weak true for a weak assignment (:=), false for an opaque assignment (@=)
    */
    DLLLOCAL static QORE_INTERN_ALWAYS_INLINE void acceptAssignmentWeak(const QoreTypeInfo* ti, const char* text, QoreValue& n,
            ExceptionSink* xsink, bool weak, LValueHelper* lvhelper = nullptr) {
        assert(text && text[0] == '<');
        if (hasType(ti)) {
            q_lvalue_vts_e vts = lvalueValueTypeSource(lvhelper, text);
            ti->acceptInputInternWeak(xsink, text, n, weak, vts);
        } else if (ti != autoTypeInfo) {
            stripTypeInfo(n, xsink, lvhelper);
        }
    }

    //! As above, with the immutable compatibility policy of the operation
    DLLLOCAL static QORE_INTERN_ALWAYS_INLINE void acceptAssignmentWeak(const QoreTypeInfo* ti, const char* text, QoreValue& n,
            ExceptionSink* xsink, LexicalSemanticPolicy policy, bool weak, LValueHelper* lvhelper = nullptr) {
        assert(text && text[0] == '<');
        if (hasType(ti)) {
            q_lvalue_vts_e vts = lvalueValueTypeSource(lvhelper, text);
            ti->acceptInputInternWeak(xsink, text, n, weak, policy, vts);
        } else if (ti != autoTypeInfo) {
            stripTypeInfo(n, xsink, lvhelper);
        }
    }

    //! As above, for a caller that knows the container kind but has no LValueHelper
    /** compiled code stores container elements through runtime helpers instead of an LValueHelper, and must report
        the same diagnostic as the AST interpreter for the same assignment
    */
    DLLLOCAL static QORE_INTERN_ALWAYS_INLINE void acceptAssignment(const QoreTypeInfo* ti, const char* text, QoreValue& n,
            ExceptionSink* xsink, q_lvalue_vts_e vts) {
        assert(text && text[0] == '<');
        if (hasType(ti)) {
            ti->acceptInputIntern(xsink, "lvalue", false, -1, text, n, nullptr, vts);
        } else if (ti != autoTypeInfo) {
            stripTypeInfo(n, xsink, nullptr);
        }
    }

    DLLLOCAL static void acceptAssignment(const QoreTypeInfo* ti, const char* text, QoreValue& n,
            ExceptionSink* xsink, LexicalSemanticPolicy policy, q_lvalue_vts_e vts) {
        assert(text && text[0] == '<');
        if (hasType(ti)) {
            ti->acceptInputIntern(xsink, "lvalue", false, -1, text, n, policy, nullptr, vts);
        } else if (ti != autoTypeInfo) {
            stripTypeInfo(n, xsink, nullptr);
        }
    }

    //! Returns true for the hash<auto!>/list<auto!> (no-narrow) marker types
    DLLLOCAL static bool isNoNarrowContainer(const QoreTypeInfo* ti) {
        return ti == autoNoNarrowHashTypeInfo || ti == autoNoNarrowHashOrNothingTypeInfo
            || ti == autoNoNarrowListTypeInfo || ti == autoNoNarrowListOrNothingTypeInfo;
    }

    //! Applies the auto! (no-narrow) container coercion to a value entering an
    //! auto!-typed slot: strips a narrowed complex type or top-level hashdecl
    //! from the outer hash/list (copy-if-shared) so later heterogeneous
    //! key/element stores remain valid.  No-op for other type infos and value
    //! types.  When lvhelper is given, the replaced original is released via
    //! saveTemp() (lvalue locks may be held); otherwise it is dereferenced
    //! directly.  Implemented in Variable.cpp; shared by LValueHelper::assign()
    //! and parameter binding (UserVariantBase::setupCall()) so the value a
    //! function observes in an auto! parameter is engine-independent.
    DLLLOCAL static void applyNoNarrowCoercion(const QoreTypeInfo* ti, QoreValue& n,
            ExceptionSink* xsink, LValueHelper* lvhelper = nullptr);

    //! Re-applies declared hash/list/hashdecl container metadata to a value.
    DLLLOCAL static bool retypeValue(QoreValue& v, const QoreTypeInfo* target_ti,
            ExceptionSink* xsink);

    DLLLOCAL static bool retypeValue(QoreValue& v, const QoreTypeInfo* target_ti,
            ExceptionSink* xsink, LexicalSemanticPolicy policy);

    template <typename FilterPolicy>
    DLLLOCAL static bool retypeValueImpl(QoreValue& v, const QoreTypeInfo* target_ti,
            ExceptionSink* xsink, FilterPolicy policy);

    // static version of method, checking for null pointer
    DLLLOCAL static bool hasDefaultValue(const QoreTypeInfo* ti) {
        return ti ? ti->hasDefaultValueImpl() : false;
    }

    // static version of method, checking for null pointer
    /** A refused type has none: no value, which the type does not accept either
    */
    DLLLOCAL static QoreValue getDefaultQoreValue(const QoreTypeInfo* ti) {
        return ti && !isRefused(ti) ? ti->getDefaultQoreValueImpl() : QoreValue();
    }

    // static version of method, checking for null pointer
    DLLLOCAL static bool mayRequireFilter(const QoreTypeInfo* ti, const QoreValue& n) {
        if (!hasType(ti) && ti != autoTypeInfo) {
            return isComplex(n.getTypeInfo());
        }
        assert(ti);
        return ti->mayRequireFilter(n);
    }

    // static version of method, checking for null pointer
    DLLLOCAL static bool equal(const QoreTypeInfo* a, const QoreTypeInfo* b) {
        if (a == b)
            return true;
        bool aot_deferred_result = false;
        if (qore_type_info_aot_deferred_compare(a, b, aot_deferred_result)) {
            return aot_deferred_result;
        }
        bool hta = hasType(a);
        bool htb = hasType(b);
        if (hta && htb) {
            // the specs of a typed callable do not hold its signature (qore#6660)
            if (__builtin_expect(a->complex_code || b->complex_code, 0)) {
                return complexCodeTypesEqual(a, b);
            }
            return accept_vec_compare(a->getAcceptSpecs(), b->getAcceptSpecs())
                && return_specs_compare(a->return_vec, b->return_vec, a->getAcceptSpecs(), b->getAcceptSpecs());
        }
        return hta || htb ? false : true;
    }

    //! Returns true if \a a and \a b are typed callable types with the same signature (qore#6660)
    /** Called for two different types of which at least one is a typed callable type: the specs of a typed callable
        type are those of any closure or call reference, so the signature is compared here
    */
    DLLLOCAL static bool complexCodeTypesEqual(const QoreTypeInfo* a, const QoreTypeInfo* b);

    // static version of method, checking for null pointer
    DLLLOCAL static bool isInputIdentical(const QoreTypeInfo* a, const QoreTypeInfo* b) {
        if (a == b)
            return true;
        bool aot_deferred_result = false;
        if (qore_type_info_aot_deferred_compare(a, b, aot_deferred_result)) {
            return aot_deferred_result;
        }
        bool hta = hasType(a);
        bool htb = hasType(b);
        if (hta && htb) {
            if (__builtin_expect(a->complex_code || b->complex_code, 0)) {
                return complexCodeTypesEqual(a, b);
            }
            return accept_vec_compare(a->getAcceptSpecs(), b->getAcceptSpecs());
        }
        return hta || htb ? false : true;
    }

    //! Returns true if every value of type @a source is accepted by @a target unchanged
    /** A compiled call or store can then skip @a target's input check.  Unlike isInputIdentical(), which compares
        signatures (date<absolute> and date are the same signature), this is false when @a target validates the
        values of the types it accepts: a date value must still be checked for a date<absolute> parameter.
    */
    DLLLOCAL static bool acceptsInputUnchecked(const QoreTypeInfo* target, const QoreTypeInfo* source) {
        // the same type, the common case, is decided where the function is called; the other cases are compared out
        // of line, as the comparison of container value types recurses (issue #5782)
        if (target == source) {
            return !isRefused(target);
        }
        return acceptsInputUncheckedDifferent(target, source);
    }

    //! Returns true if \a target is code or *code and \a source a typed callable type whose values it accepts
    //! (qore#6660)
    /** Before the signature of a typed callable was part of its type, code and code<...> were the same type
    */
    DLLLOCAL static __attribute__((noinline)) bool codeAcceptsTypedCallablesUnchecked(const QoreTypeInfo* target,
            const QoreTypeInfo* source);

    //! Compares two different types for acceptsInputUnchecked() (issue #5782)
    DLLLOCAL static __attribute__((noinline)) bool acceptsInputUncheckedDifferent(const QoreTypeInfo* target,
            const QoreTypeInfo* source) {
        if (isRefused(target)) {
            return false;
        }
        if (!isInputIdentical(target, source)) {
            // code accepts the values of a typed callable type unchecked (qore#6660)
            return codeAcceptsTypedCallablesUnchecked(target, source);
        }
        if (!target) {
            return true;
        }
        if (target->validatesInputImpl()) {
            return false;
        }
        // a container accepts the values of another one unchecked only if its value type accepts the other's: a
        // list<date> must still be checked for list<date<absolute>> (issue #5782)
        return acceptsValuesUnchecked(target, source);
    }

    //! Returns true if the values of the container or union type @a source are accepted unchecked by @a target,
    //! or if @a target is not a hash, list, softlist, or union type (issue #5782, #10115)
    /** Called only for two types with the same signature (see acceptsInputUnchecked()).
    */
    DLLLOCAL static bool acceptsValuesUnchecked(const QoreTypeInfo* target, const QoreTypeInfo* source) {
        if (target && target->isUnion()) {
            return acceptsUnionUnchecked(target, source);
        }
        const QoreTypeInfo* target_value = getReturnComplexHashOrNothing(target);
        if (target_value) {
            return acceptsInputUnchecked(target_value, getReturnComplexHashOrNothing(source));
        }
        target_value = getReturnComplexListOrNothing(target);
        if (target_value) {
            return acceptsInputUnchecked(target_value, getReturnComplexListOrNothing(source));
        }
        target_value = getReturnComplexSoftListOrNothing(target);
        if (target_value) {
            return acceptsInputUnchecked(target_value, getReturnComplexSoftListOrNothing(source));
        }
        return true;
    }

    //! Returns true if the union type @a target accepts all values of @a source unchecked, checking member types
    //! including date subtypes and nested container value types (qore#10115)
    DLLLOCAL static __attribute__((noinline)) bool acceptsUnionUnchecked(const QoreTypeInfo* target,
            const QoreTypeInfo* source);

    // static version of method, checking for null pointer
    DLLLOCAL static bool isOutputIdentical(const QoreTypeInfo* a, const QoreTypeInfo* b) {
        if (a == b)
            return true;
        bool aot_deferred_result = false;
        if (qore_type_info_aot_deferred_compare(a, b, aot_deferred_result)) {
            return aot_deferred_result;
        }
        bool hta = hasType(a);
        bool htb = hasType(b);
        if (hta && htb) {
            if (__builtin_expect(a->complex_code || b->complex_code, 0)) {
                return complexCodeTypesEqual(a, b);
            }
            return return_vec_compare(a->return_vec, b->return_vec);
        }
        return hta || htb ? false : true;
    }

    // if second's return type is compatible with first's return type
    // static version of method, checking for null pointer
    DLLLOCAL static bool isOutputCompatible(const QoreTypeInfo* first, const QoreTypeInfo* second) {
        if (hasType(first) && hasType(second)) {
            return parseAccepts(first, second);
        }
        return true;
    }

    // if first is a superset of second with a strict interpretation that the order of accept and return declarations must also be the same
    // static version of method, checking for null pointer
    DLLLOCAL static bool superSetOf(const QoreTypeInfo* first, const QoreTypeInfo* second) {
        if (hasType(first)) {
            if (hasType(second))
                return first->superSetOf(second);
            return false;
        }
        return hasType(second);
    }

    //! Checks a list element before skipping assignment conversion (qore#9775).
    /** A date has the plain date type at run time. A matching signature can still require validation of the
        subtype or conversion by another union member. The same applies to the values of a nested container.
    */
    DLLLOCAL static bool storesListElementUnchecked(const QoreTypeInfo* target, const QoreTypeInfo* source,
            const QoreValue& value) {
        if (target == source) {
            return true;
        }
        // A date's subtype and a union's exact members decide the result without comparing signatures.
        if (source == dateTypeInfo && target) {
            if (int subtype = getDateSubtype(target)) {
                return subtype == getDateSubtype(getKnownValueType(value));
            }
            if (target->isUnion()) {
                return target->unionAcceptsExactly(value, NT_DATE);
            }
        }
        if (!superSetOf(target, source)) {
            return false;
        }
        qore_type_t type = value.getType();
        if (type == NT_LIST || type == NT_HASH) {
            return target && target->isUnion() ? target->unionAcceptsExactly(value, type)
                : acceptsValuesUnchecked(target, source);
        }
        return true;
    }

    //! Returns true if the value can be stored as it is in a slot of type \a ti without the slot's type check: its type
    //! is a subset of \a ti, and it is not a value that a type takes as no value (see isDeadValue())
    /** a deleted object, or a list or hash freed under a weak reference, has the type of its class or container, but
        is no value for the slot's type, which checks it (qore#7760)
    */
    DLLLOCAL static bool storesValueUnchecked(const QoreTypeInfo* ti, const QoreValue& n) {
        return storesListElementUnchecked(ti, n.getTypeInfo(), n) && !(n.isPointer() && isDeadValue(n));
    }

    // returns true if first's output is a superset of second's output with a strict interpretation that the order of return declarations must also be the same
    DLLLOCAL static bool outputSuperSetOf(const QoreTypeInfo* first, const QoreTypeInfo* second) {
        if (!hasType(first))
            return true;

        if (hasType(second))
            return first == second ? true : first->outputSuperSetOf(second);
        return false;
    }

    //! Returns true if each type that \a second returns is a type that \a first returns, with no conversion
    /** A missing type returns any value: \a first without a type accepts any output, and \a second without one is
        accepted only by \a first without a type
    */
    DLLLOCAL static bool outputAccepts(const QoreTypeInfo* first, const QoreTypeInfo* second) {
        if (!hasType(first) || first == second) {
            return true;
        }
        return hasType(second) ? first->outputAccepts(second) : false;
    }

    // static version of method, checking for null pointer
    DLLLOCAL static bool canConvertToScalar(const QoreTypeInfo* ti) {
        return ti ? ti->canConvertToScalarImpl() : true;
    }

    // static version of method, checking for null pointer
    DLLLOCAL static void checkDoNonNumericWarning(const QoreTypeInfo* ti, const QoreProgramLocation* loc, const char* preface) {
        if (ti && !ti->canConvertToScalarImpl())
            ti->doNonNumericWarning(loc, preface);
    }

    // static version of method, checking for null pointer
    DLLLOCAL static void checkDoNonBooleanWarning(const QoreTypeInfo* ti, const QoreProgramLocation* loc, const char* preface) {
        if (ti && !ti->canConvertToScalarImpl())
            ti->doNonBooleanWarning(loc, preface);
    }

    // static version of method, checking for null pointer
    DLLLOCAL static void checkDoNonStringWarning(const QoreTypeInfo* ti, const QoreProgramLocation* loc, const char* preface) {
        if (ti && !ti->canConvertToScalarImpl())
            ti->doNonStringWarning(loc, preface);
    }

    // static version of method, checking for null pointer
    DLLLOCAL static void concatName(const QoreTypeInfo* ti, std::string& str) {
        if (ti && (hasType(ti) || ti == autoTypeInfo))
            str.append(ti->tname.c_str());
        else
            str.append(NO_TYPE_INFO);
    }

    // check for a common type
    DLLLOCAL static bool matchCommonType(const QoreTypeInfo*& ctype, const QoreTypeInfo* ntype);

    //! Returns true if a value of the type can be of any type: a type parameter, a wildcard, a union with one, or a
    //! reference to a value of such a type
    /** parseReturns() looks through a type parameter only if it is the whole type.  A type that has one only inside of a
        container (hash<string, T>) gives values of a known kind.  Reading a reference gives the value of its target, so
        reference<T> can give any value too
    */
    DLLLOCAL static bool returnsTypeParameter(const QoreTypeInfo* ti) {
        if (!hasType(ti)) {
            return false;
        }
        for (const QoreReturnSpec& i : ti->return_vec) {
            switch (i.spec.getTypeSpec()) {
                case QTS_TYPEPARAM:
                case QTS_WILDCARD:
                case QTS_INITIALIZER_FILTER:
                    return true;
                case QTS_COMPLEXREF:
                case QTS_COMPLEXHARDREF:
                    if (returnsTypeParameter(i.spec.getComplexReference())) {
                        return true;
                    }
                    break;
                default:
                    break;
            }
        }
        return false;
    }

    //! Returns true if no value of the type is a list or an object, which can be an iterator
    /** Map and select process a value of such a type as a single value
    */
    DLLLOCAL static bool returnsOnlySingleValues(const QoreTypeInfo* ti) {
        return hasType(ti) && !returnsTypeParameter(ti) && parseReturns(ti, NT_LIST) == QTI_NOT_EQUAL
            && parseReturns(ti, NT_OBJECT) == QTI_NOT_EQUAL;
    }

    //! returns true if ti could return a complex type
    DLLLOCAL static bool isComplex(const QoreTypeInfo* ti) {
        if (!ti)
            return false;
        for (auto& i : ti->return_vec) {
            if (i.spec.isComplex())
                return true;
        }
        return false;
    }

    //! returns true if the type is an explicit list type
    DLLLOCAL static bool isListType(const QoreTypeInfo* ti) {
        if (!hasType(ti)) {
            return false;
        }
        return ti->return_vec[0].spec.getType() == NT_LIST;
    }

    //! Returns true if the type is a softlist type, including nullable and complex variants
    DLLLOCAL static bool isSoftListType(const QoreTypeInfo* ti) {
        if (!hasType(ti)) {
            return false;
        }
        return ti == softListTypeInfo || ti == softListOrNothingTypeInfo
            || ti->return_vec[0].spec.getComplexSoftList() != nullptr;
    }

    //! returns true if the type is an explicit hash type
    DLLLOCAL static bool isHashType(const QoreTypeInfo* ti) {
        if (!hasType(ti)) {
            return false;
        }
        return ti->return_vec[0].spec.getType() == NT_HASH;
    }

    //! returns the element type, if any (nullptr if not applicable)
    DLLLOCAL static const QoreTypeInfo* getElementType(const QoreTypeInfo* ti);

    //! returns the typed hash ptr, if applicable
    DLLLOCAL static const TypedHashDecl* getTypedHash(const QoreTypeInfo* ti);

    // static version of method, checking for null pointer
    DLLLOCAL static const QoreClass* getReturnClass(const QoreTypeInfo* ti) {
        if (!hasType(ti)) {
            return nullptr;
        }
        assert(!ti->return_vec.empty());
        return ti->return_vec[0].spec.getClass();
    }

    //! returns the enum ptr, if applicable
    DLLLOCAL static const QoreEnumDecl* getReturnEnum(const QoreTypeInfo* ti) {
        if (!hasType(ti)) {
            return nullptr;
        }
        assert(!ti->return_vec.empty());
        return ti->return_vec[0].spec.getEnum();
    }

    //! returns true if the type returns only plain values of the given base type
    /** The type of an enum returns the values of its members, which are \c TAG_ENUM values and not values of the
        enum's base type, although isType() and parseReturns() give its base type; a fast path that holds or passes
        on values of the type as native or plain values of the base type would lose their enum type (qore#6236)
    */
    DLLLOCAL static bool isPlainType(const QoreTypeInfo* ti, qore_type_t t) {
        return isType(ti, t) && !getReturnEnum(ti);
    }

    //! returns true if the type returns exactly plain values of the given base type; see isPlainType()
    /** A type parameter is not plain, although parseReturns() gives its bound: the values of \c T: \c int are the
        members of an int enum when the type argument is the enum, as are those of \c T: \c EI (isType() is false for a
        type parameter)
    */
    DLLLOCAL static bool parseReturnsPlain(const QoreTypeInfo* ti, qore_type_t t) {
        return parseReturns(ti, t) == QTI_IDENT && !getReturnEnum(ti) && !getTypeParameterSourceType(ti);
    }

    //! returns true if any of the types that the type returns is an enum, also one that is not its first (a union)
    /** getReturnEnum() gives only the enum of the first return type: a union whose enum is another member (ex:
        union<string, E>) returns the members of the enum as well, and accepts no plain value of its base type that
        another member does not accept (qore#6259); see isPlainType()
    */
    DLLLOCAL static bool returnsEnum(const QoreTypeInfo* ti) {
        if (!hasType(ti)) {
            return false;
        }
        for (auto& i : ti->return_vec) {
            if (i.spec.getEnum()) {
                return true;
            }
        }
        return false;
    }

    // static version of method, checking for null pointer
    DLLLOCAL static const QoreTypeInfo* getComplexHashValueType(const QoreTypeInfo* ti);

    // static version of method, checking for null pointer
    DLLLOCAL static const QoreTypeInfo* getComplexListValueType(const QoreTypeInfo* ti);

    // static version of method, checking for null pointer
    DLLLOCAL static const QoreTypeInfo* getComplexBufferValueType(const QoreTypeInfo* ti);

    //! returns true if a value of the source container type may be folded into the target container type
    /** Answers, for a source type that the target does not already accept, whether the element-by-element
        conversion in QoreTypeSpec::acceptInputComplexHash()/acceptInputComplexList() could still convert it
        at runtime.  Parse-time checks use this to defer to a runtime check instead of rejecting outright;
        see design/container-element-folding.md.
    */
    DLLLOCAL static bool mayFoldContainerValueTo(const QoreTypeInfo* target_ti, const QoreTypeInfo* source_ti);

    DLLLOCAL void getAcceptTypes(ReferenceHolder<QoreHashNode>& h, bool simple = false) const {
        for (auto& i : getAcceptSpecs()) {
            const char* type_name = simple ? i.spec.getSimpleTypeName() : i.spec.getTypeName();
            h->setKeyValue(type_name, true, nullptr);
            if (!strcmp(type_name, "int")) {
                h->setKeyValue("integer", true, nullptr);
            }
        }
    }

    DLLLOCAL void getReturnTypes(ReferenceHolder<QoreHashNode>& h, bool simple = false) const {
        for (auto& i : return_vec) {
            const char* type_name = simple ? i.spec.getSimpleTypeName() : i.spec.getTypeName();
            h->setKeyValue(type_name, true, nullptr);
            if (!strcmp(type_name, "int")) {
                h->setKeyValue("integer", true, nullptr);
            }
        }
    }

    DLLLOCAL int doAcceptError(bool priv_error, const char* arg_type, bool obj, int param_num, const char* param_name,
            const QoreValue& n, ExceptionSink* xsink, q_lvalue_vts_e vts = QLVTS_None) const;

    DLLLOCAL int doTypeException(const char* arg_type, int param_num, const char* param_name, const QoreValue& n,
            ExceptionSink* xsink, q_lvalue_vts_e vts = QLVTS_None) const;

    //! Returns the RuntimeDiagnosticInfo hash for a value rejected by this type; see QoreRuntimeDiagnostic.h
    /** @param n the rejected value
        @param container "hash" or "list" if this type is the value type of the container holding the target, or
        nullptr
    */
    DLLLOCAL QoreHashNode* makeRuntimeDiagnostic(const QoreValue& n, const char* container) const;

    //! Appends <tt>; class '<path>' is not available yet</tt> to the description of the type error of the object
    //! \a n if this type names an unbound pending class (qore#7703; see QorePendingClass.h)
    DLLLOCAL void appendPendingClassNote(QoreString& desc, const QoreValue& n) const;

    //! Returns true if this type can be the value type of a complex hash or list
    /** Used to decide whether a rejected container element assignment is worth explaining in
        terms of the container's value type.  Only hard scalar types are considered, because
        those are what type narrowing produces; nothing/null represent the absence of a value
        rather than a narrowed type.

        @since %Qore 3.0
    */
    DLLLOCAL bool isSimpleTypeNarrowed() const {
        return this == bigIntTypeInfo || this == stringTypeInfo || this == floatTypeInfo
            || this == boolTypeInfo || this == dateTypeInfo || this == binaryTypeInfo
            || this == numberTypeInfo;
    }

    DLLLOCAL void acceptInputIntern(ExceptionSink* xsink, const char* arg_type, bool obj, int param_num,
            const char* param_name, QoreValue& n, LValueHelper* lvhelper = nullptr,
            q_lvalue_vts_e vts = QLVTS_None) const;

    DLLLOCAL void acceptInputIntern(ExceptionSink* xsink, const char* arg_type, bool obj, int param_num,
            const char* param_name, QoreValue& n, LexicalSemanticPolicy policy, LValueHelper* lvhelper = nullptr,
            q_lvalue_vts_e vts = QLVTS_None) const;

    //! accepts a value that the type takes as no value (see isDeadValue()): as no value, which is then accepted as
    //! any other value, or with a type error if the type does not accept no value
    template <typename FilterPolicy>
    DLLLOCAL __attribute__((noinline, cold)) void acceptDeadValue(ExceptionSink* xsink, const char* arg_type,
            bool obj, int param_num, const char* param_name, QoreValue& n, LValueHelper* lvhelper,
            FilterPolicy policy) const;

    //! As acceptInputIntern() for the lvalue of a weak (:=) or opaque (@=) assignment (qore#7619)
    /** The conversion of a value that is not a list that gives a list (a softlist type wraps the value in a new list,
        or converts no value to a new empty list) raises RUNTIME-TYPE-ERROR, as the reference would designate the new
        list; see acceptAssignmentWeak()
    */
    DLLLOCAL void acceptInputInternWeak(ExceptionSink* xsink, const char* text, QoreValue& n, bool weak,
            q_lvalue_vts_e vts) const;

    DLLLOCAL void acceptInputInternWeak(ExceptionSink* xsink, const char* text, QoreValue& n, bool weak,
            LexicalSemanticPolicy policy, q_lvalue_vts_e vts) const;

    template <typename FilterPolicy>
    DLLLOCAL void acceptInputInternImpl(ExceptionSink* xsink, const char* arg_type, bool obj, int param_num,
            const char* param_name, QoreValue& n, LValueHelper* lvhelper, q_lvalue_vts_e vts,
            FilterPolicy policy) const;

    //! Returns the source of the type and sets the diagnostic name for a hash key
    /** Defined in Variable.cpp, where LValueHelper is a complete type.
    */
    DLLLOCAL static q_lvalue_vts_e lvalueValueTypeSource(LValueHelper* lvhelper, const char*& name);

    DLLLOCAL void doNonNumericWarning(const QoreProgramLocation* loc, const char* preface) const;
    DLLLOCAL void doNonBooleanWarning(const QoreProgramLocation* loc, const char* preface) const;
    DLLLOCAL void doNonStringWarning(const QoreProgramLocation* loc, const char* preface) const;
    DLLLOCAL void doNonStringError(const QoreProgramLocation* loc, const char* preface) const;

    DLLLOCAL const char* getSimpleName() const {
        return sname.empty() ? tname.c_str() : sname.c_str();
    }

    //! Returns the number of nested list, hash and reference types in a type, including the type itself
    DLLLOCAL static unsigned getContainerNesting(const QoreTypeInfo* ti) {
        return ti ? ti->container_nesting : 0;
    }

    //! Sets the number of nested list, hash and reference types before the type is published
    DLLLOCAL void setContainerNesting(unsigned n) {
        container_nesting = n;
    }

    //! Returns true if the type is beyond a limit of types (see QORE_MAX_TYPE_NAME_LEN and QORE_MAX_TYPE_NESTING)
    /** Such a type is an error: a parse error where a type is resolved, and an exception where a call or a new object
        uses it at run time.  It is made all the same, with a shortened name and without the types that are beyond a
        limit already as its type arguments, so that it takes little memory and code that reads it needs no check
    */
    DLLLOCAL static bool isBeyondLimit(const QoreTypeInfo* ti) {
        return ti && ti->beyond_limit;
    }

    //! Marks the type before it is published
    DLLLOCAL void setBeyondLimit() {
        beyond_limit = true;
    }

    //! Returns true if the type accepts no value, as a type that it is made of could not be made
    /** Such a type is beyond a limit too.  A type that is only beyond a limit and is made of its own types (a list in
        too many levels) accepts the values that its text says.
    */
    DLLLOCAL static bool isRefused(const QoreTypeInfo* ti) {
        return isBeyondLimit(ti) && ti->getFirstAcceptSpec().spec.getType() == NT_NEVER;
    }

#ifdef DEBUG
    //! Returns true if no answer that depends on the members of a hashdecl has been stored in the type
    DLLLOCAL bool hasNoConversionCache() const {
        // whether the type accepts nothing does not depend on members
        return !(store_entries_cache.load(std::memory_order_relaxed) & ~StoreEntriesOrNothing)
            && store_check_cache.load(std::memory_order_relaxed) == -1
            && convert_runs_code_cache.load(std::memory_order_relaxed) == -1;
    }
#endif

    //! Marks the type before it is published and lets it accept no value, also not no value (NOTHING)
    /** The return types are kept: they tell what kind of type it is, and what it is made of (see getNamingSpec()).
    */
    DLLLOCAL void setRefused() {
        beyond_limit = true;
        accept_vec = q_accept_vec_t {{NT_NEVER, nullptr}};
        union_exact_mask = 0;
        union_scalar_mask = 0;
        // answers that were read while the type was made
        returns_nothing_cache.store(-1, std::memory_order_relaxed);
        takes_nothing_cache.store(-1, std::memory_order_relaxed);
        list_elem_takes_nothing_cache.store(-1, std::memory_order_relaxed);
        store_check_cache.store(-1, std::memory_order_relaxed);
        store_entries_cache.store(0, std::memory_order_relaxed);
        convert_runs_code_cache.store(-1, std::memory_order_relaxed);
    }

    //! Returns the identity serial of the type; see qore_get_type_identity_serial()
    DLLLOCAL uint64_t getIdentitySerial() const {
        return identity_serial;
    }

    //! Returns the user declarations that a derived type is built from, or nullptr if it is built from none
    /** The base set of a derived type: the declarations of Programs (not builtin ones) whose own types it is made of,
        directly or through the derived types that it is built on (\c list<list<Foo>> has {Foo},
        \c hash<string, Box<Bar>> has {Box, Bar}), and the class or hashdecl owning a type parameter type that it is
        made of; sorted by address, without duplicates.  Set before the type is published and never changed, so it is
        read without a lock; the orphaning of the type does not change it (issue #6419)
    */
    DLLLOCAL const std::vector<QoreTypeOwner*>* getBaseOwners() const {
        return base_owners.get();
    }

    //! Sets the identity serial of a mortal derived type before it is published, so that a cache keyed by its address
    //! and serial does not match a type made later at the same address (issue #6419)
    DLLLOCAL void setDerivedIdentitySerial(uint64_t serial) {
        assert(!identity_serial);
        identity_serial = serial;
    }

    //! Sets the base set of a derived type, its links and its entry in the shard arena before it is published; see
    //! getBaseOwners()
    DLLLOCAL void setBaseOwners(std::unique_ptr<const std::vector<QoreTypeOwner*>> owners,
            std::unique_ptr<QoreDerivedTypeLink[]> links, QoreTypeRefShard* shards) {
        assert(!base_owners);
        assert(shards);
        base_owners = std::move(owners);
        base_links = std::move(links);
        ref_shards = shards;
    }

    //! Returns the entry of a mortal derived type in the shard arena and clears it, when nothing counts the type any
    //! more (it is freed, or it was never published); the caller holds the type lock
    DLLLOCAL QoreTypeRefShard* takeRefShards() const {
        QoreTypeRefShard* rv = ref_shards;
        ref_shards = nullptr;
        return rv;
    }

    //! Returns the links of a mortal derived type into the derived lists of its bases (one per base), or nullptr
    DLLLOCAL QoreDerivedTypeLink* getBaseLinks() const {
        return base_links.get();
    }

    //! Returns true if the type has links to the bases of a mortal derived type
    /** A type without them (a builtin type, a type of a module Program, a derived type of builtin types) is never
        counted by its holders, which test this first and skip the reference counts (issue #6419)
    */
    DLLLOCAL static bool hasBaseLinks(const QoreTypeInfo* ti) {
        return ti && ti->base_links;
    }

    //! Returns true if the type is a mortal derived type: it has a base set and it is not immortal
    /** A holder that stores the type takes a reference to it only if this is true, and records whether it did
    */
    DLLLOCAL static bool isMortal(const QoreTypeInfo* ti) {
        return ti && ti->base_links && !ti->immortal_derived.load(std::memory_order_relaxed);
    }

    //! Takes a reference to a mortal derived type (isMortal() was true), in the shard of the current thread
    /** The shards keep the threads that count the same type from writing the same cache line (issue #6419)
    */
    DLLLOCAL void refDerived() const {
        assert(ref_shards);
        refShard()->refs.fetch_add(1, std::memory_order_relaxed);
    }

    //! Releases a reference taken with refDerived() (by any thread), in the shard of the current thread
    /** The release orders the reads of the type before it, for the scan that frees the type once its count is 0
    */
    DLLLOCAL void derefDerived() const {
        assert(ref_shards);
        refShard()->derefs.fetch_add(1, std::memory_order_release);
    }

    //! Reads the counters of every shard of a mortal derived type and returns its count, the difference of their sums
    /** The counters are read one by one, so the count is that of a single moment only if they do not change: the
        scans that free the types compare them again (issue #6419)
    */
    DLLLOCAL uint64_t readRefCounts(QoreTypeRefCounts& counts) const {
        assert(ref_shards);
        uint64_t refs = 0;
        uint64_t derefs = 0;
        for (unsigned i = 0; i < QORE_TYPE_REF_SHARDS; ++i) {
            const QoreTypeRefShard& s = ref_shards[i * QORE_TYPE_REF_SLOTS];
            counts[2 * i] = s.refs.load(std::memory_order_acquire);
            counts[2 * i + 1] = s.derefs.load(std::memory_order_acquire);
            refs += counts[2 * i];
            derefs += counts[2 * i + 1];
        }
        return refs - derefs;
    }

    //! Returns true if the mortal derived type was made immortal: it is kept until library cleanup (issue #6419)
    DLLLOCAL bool isImmortalDerived() const {
        return immortal_derived.load(std::memory_order_acquire);
    }

    //! Makes the derived type immortal; the caller holds the type lock (see qore_make_derived_type_immortal())
    DLLLOCAL void setImmortal() const {
        immortal_derived.store(true, std::memory_order_release);
    }

    //! Returns true if the derived type was retired: one of its bases was retired (issue #6419)
    DLLLOCAL bool isRetiredDerived() const {
#ifdef DEBUG
        if (__builtin_expect(qore_dbg_derived_read_check.load(std::memory_order_acquire), 0)) {
            qore_dbg_check_derived_read(this);
        }
#endif
        return retired_derived.load(std::memory_order_acquire);
    }

    //! Marks the derived type retired; the caller holds the type lock
    DLLLOCAL void setRetiredDerived() const {
        retired_derived.store(true, std::memory_order_release);
    }

protected:
    QoreString tname;
    QoreString sname;
    unsigned container_nesting = 0;
    //! true for a parameterized class type whose type arguments name user declarations: a call with it as its
    //! receiver holds types read through it (issue #6419; see QoreParameterizedClassTypeInfo::isUnsafeReceiver())
    std::atomic<bool> unsafe_receiver{false};
    //! true for a type that is beyond a limit of types; see isBeyondLimit()
    bool beyond_limit = false;
    //! if the text of the type can be read back: 0 is unknown, 1 yes, 2 no; see qore_check_serialized_type()
    mutable std::atomic<unsigned char> text_readable{0};
    friend int qore_check_serialized_type(const QoreTypeInfo* ti, const char* what, ExceptionSink* xsink);
    //! the instance serial number of the class, hashdecl or enum that made this type as its own type, otherwise 0
    /** Set by the constructors of the types of classes, hashdecls and enums, which are freed with their owners; see
        qore_get_type_identity_serial()
    */
    uint64_t identity_serial = 0;
    //! the base set of a derived type (getBaseOwners()), nullptr if it is empty
    std::unique_ptr<const std::vector<QoreTypeOwner*>> base_owners;
    //! the links of a mortal derived type into the derived lists of its bases, nullptr if it has no base
    std::unique_ptr<QoreDerivedTypeLink[]> base_links;
    //! the entry of a mortal derived type in the shard arena (shard 0; shard i is QORE_TYPE_REF_SLOTS * i entries
    //! further), nullptr if it has no base or once it is no longer counted (see takeRefShards())
    mutable QoreTypeRefShard* ref_shards = nullptr;
    //! true once the mortal derived type was made immortal; set only under the type lock, and never cleared
    mutable std::atomic<bool> immortal_derived{false};
    //! true once a base of the derived type was retired (issue #6419)
    mutable std::atomic<bool> retired_derived{false};
    //! -1 if not known yet, otherwise 1 if the type returns no value (NOTHING), 0 if not (see returnsNothing())
    mutable std::atomic<signed char> returns_nothing_cache{-1};
    //! for a union type, the base value types (bit n for type n < 64) that one of its members has exactly (qore#6407)
    uint64_t union_exact_mask = 0;
    //! for a union type, the base value types (as above) that a member of the plain scalar type has (ex: int)
    uint64_t union_scalar_mask = 0;

    DLLLOCAL bool unionAcceptsExactlyImpl(const QoreValue& n) const;

    //! Computes the value of returnsNothing() and caches it if the type is not a type parameter type
    DLLLOCAL bool returnsNothingImpl() const;

    //! Returns the shard of the current thread of a mortal derived type
    DLLLOCAL QoreTypeRefShard* refShard() const {
        ptrdiff_t o = qore_type_ref_shard_offset;
        if (__builtin_expect(o < 0, 0)) {
            o = qore_assign_type_ref_shard();
        }
        return ref_shards + o;
    }

    DLLLOCAL QoreTypeInfo(const q_accept_vec_t&& a_vec, const q_return_vec_t&& r_vec, const QoreString& tname)
            : return_vec(r_vec), tname(tname), accept_vec(a_vec) {
        setSimpleName();
#ifdef DEBUG
        qore_type_info_created(this);
#endif
    }

    //! Appends the name of the type to a string, in the encoding of the string
    /** The name of a type is made in the default encoding of the process when the type is made: UTF-8 for the types
        made when the library is initialized, which is not the encoding of a message made in a process with another
        default encoding (ex: \c --charset=ISO-8859-1) (qore#6814)
    */
    DLLLOCAL void concatName(QoreString& str) const {
        qore_string_private* p = qore_string_private::get(str);
        const qore_string_private* np = qore_string_private::get(tname);
        if (np->encoding == p->encoding || !np->encoding) {
            p->concat(np);
            return;
        }
        concatNameConverted(str);
    }

    //! Appends the name of the given type to a string, in the encoding of the string; see concatName()
    DLLLOCAL static void concatName(const QoreTypeInfo* ti, QoreString& str) {
        if (ti && !ti->tname.empty()) {
            ti->concatName(str);
        } else {
            str.concat(NO_TYPE_INFO);
        }
    }

    //! Appends the name of the type to a string with another encoding, converting it; see concatName()
    DLLLOCAL void concatNameConverted(QoreString& str) const;

    DLLLOCAL void setSimpleName() {
        ssize_t i = tname.find('<');
        if (i == -1) {
            return;
        }
        sname.set(tname.c_str(), i);
    }

    DLLLOCAL int doObjectPrivateClassException(const char* param_name, ExceptionSink* xsink) const {
        assert(xsink);
        QoreStringNode* desc = new QoreStringNode;
        desc->sprintf("member '%s' expects type '%s', but got an object where this class is privately inherited instead", param_name, tname.c_str());
        xsink->raiseException("RUNTIME-TYPE-ERROR", desc);
        return -1;
    }

    DLLLOCAL int doPrivateClassException(const char* arg_type, int param_num, const char* param_name, ExceptionSink* xsink) const {
        // xsink may be null in case that parse exceptions have been disabled in the QoreProgram object
        // for example if there was a "requires" error
        if (!xsink)
            return -1;

        QoreStringNode* desc = new QoreStringNode;
        QoreTypeInfo::ptext(*desc, arg_type, param_num, param_name);
        desc->sprintf("expects type '%s', but got an object where this class is privately inherited instead", tname.c_str());
        xsink->raiseException("RUNTIME-TYPE-ERROR", desc);
        return -1;
    }

    DLLLOCAL int doObjectHashDeclTypeException(const char* arg_type, const char* param_name, const QoreValue& n,
            ExceptionSink* xsink) const;

    // returns true if "this" is a superset of the argument with a strict interpretation that the order of accept and return declarations must also be the same
    DLLLOCAL bool superSetOf(const QoreTypeInfo* t) const;

    // returns true if "this"'s output is a superset of the argument's output with a strict interpretation that the order of return declarations must also be the same
    DLLLOCAL bool outputSuperSetOf(const QoreTypeInfo* t) const;

    //! outputSuperSetOf() with the matches made already
    DLLLOCAL bool outputSuperSetOf(const QoreTypeInfo* t, QoreSpecMatches& matches) const;

    //! Returns true if each type that \a t returns is a type that this type returns, with no conversion
    /** Unlike outputSuperSetOf(), the order of the return types is not significant, and a match that may need a
        conversion (filter) is refused: a soft type is compared by the types it returns (\c softlist<string> returns
        \c list<string>), not by the types it accepts.
    */
    DLLLOCAL bool outputAccepts(const QoreTypeInfo* t) const;

    DLLLOCAL qore_type_t getSingleType() const {
        if (accept_vec.size() == 1 && return_vec.size() == 1) {
            qore_type_t qt = getFirstAcceptSpec().spec.getType();
            if (qt == return_vec[0].spec.getType())
                return qt;
        }
        return NT_ALL;
    }

    DLLLOCAL qore_type_t getBaseType() const {
        assert(!return_vec.empty());
        const QoreTypeSpec& spec = return_vec[0].spec;
        // Symbolic type parameters have no concrete base type.
        return spec.getTypeSpec() == QTS_TYPEPARAM ? NT_ALL : spec.getType();
    }

    // returns true if a value of the given base type may be accepted, possibly with a conversion
    DLLLOCAL bool parseAcceptsBaseType(qore_type_t t) const {
        for (auto& i : getAcceptSpecs()) {
            if (i.spec.matchType(t) != QTI_NOT_EQUAL) {
                return true;
            }
        }
        return false;
    }

    DLLLOCAL bool parseAcceptsReturns(qore_type_t t) const {
        if (!parseAcceptsBaseType(t))
            return false;
        for (auto& i : return_vec) {
            if (i.spec.matchReturnType(t) != QTI_NOT_EQUAL)
                return true;
        }
        return false;
    }

    DLLLOCAL qore_type_result_e parseReturns(QoreTypeSpec t) const {
        if (return_vec.size() == 1)
            return t.match(return_vec[0].spec);
        for (auto& i : return_vec) {
            qore_type_result_e rv = t.match(i.spec);
            if (rv != QTI_NOT_EQUAL)
                return i.exact ? QTI_IDENT : QTI_AMBIGUOUS;
        }
        return QTI_NOT_EQUAL;
    }

    // returns true if this type only returns the type given
    DLLLOCAL bool isType(qore_type_t t) const {
        if (return_vec.size() > 1)
            return false;
        // a type parameter (and a wildcard) has no concrete type: it is not "nothing", which QoreTypeSpec::getType()
        // gives for it to keep it apart from untyped auto/any (qore#5774)
        switch (return_vec[0].spec.getTypeSpec()) {
            case QTS_TYPEPARAM:
            case QTS_WILDCARD:
            case QTS_INITIALIZER_FILTER:
                return false;
            default:
                break;
        }
        return t == return_vec[0].spec.getType();
    }

    // returns true if the type matches an accept type with a filter (type only checked)
    DLLLOCAL bool mayRequireFilter(const QoreValue& n) const {
        for (auto& at : getAcceptSpecs()) {
            if (at.map && at.spec.matchType(n.getType()) != QTI_NOT_EQUAL)
                return true;
        }
        return false;
    }

    DLLLOCAL qore_type_result_e parseAccepts(const QoreTypeInfo* typeInfo, bool& may_not_match,
            bool& may_need_filter, qore_type_result_e& max_result, bool known_initial_assignment = false) const;

    //! Returns true if the type matches a call reference of any signature with the result for a closure of any signature
    /** A soft list type matches its element type with the type "code" for both, so one match gives the result for both.
        The same is true for a union with a soft list type, unless it takes only one of the two
    */
    DLLLOCAL bool matchesCallReferenceAsClosure() const;

    // checks that types are near identical at runtime
    /** accept and return types match in the same order and with no match worse than QTI_NEAR
    */
    DLLLOCAL qore_type_result_e runtimeTypeMatch(const QoreTypeInfo* typeInfo) const;

    //! runtimeTypeMatch() with the matches made already, to which it adds its own
    DLLLOCAL qore_type_result_e runtimeTypeMatch(const QoreTypeInfo* typeInfo, QoreSpecMatches& matches) const;

    //! Returns the match of a value that has this type, or that this type accepts as it stands
    /** A container matches only if its element type is accepted: this is what \c instanceof and the code that skips
        a conversion for a value that already has a slot's type ask.
    */
    DLLLOCAL qore_type_result_e runtimeAcceptsValue(const QoreValue& n) const;

    //! Returns the match of a value that this type accepts, possibly by folding the elements of a container
    /** As runtimeAcceptsValue(), but a typed container whose element type is not accepted, and whose elements the
        fold loops of QoreTypeSpec::acceptInputComplexHash()/acceptInputComplexList() may convert (nested containers),
        is a QTI_AMBIGUOUS match: this is what the fold loops and runtime variant selection ask.

        @see design/container-element-folding.md
    */
    DLLLOCAL qore_type_result_e runtimeAcceptsValueOrFold(const QoreValue& n) const;

    //! Returns true if the value is SQL NULL that this type accepts as its zero or empty value
    /** Only a non-optional soft scalar type (\c softint, \c softfloat, \c softnumber, \c softbool,
        \c softstring, \c softdate and \c softbinary) accepts it, and only when the running code has the
        \c %broken-soft-types parse option (QoreParseOptions::BROKEN_SOFT_TYPES), as these types did before
        %Qore 3.0.
    */
    DLLLOCAL bool acceptsBrokenSoftNull(const QoreValue& n, LexicalSemanticPolicy policy) const;

    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return true;
    }

    //! returns true if this type rejects some values of the types its accept specs match (see acceptsInputUnchecked())
    DLLLOCAL virtual bool validatesInputImpl() const {
        return false;
    }

    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
        str.concat("type '");
        concatName(str);
        str.concat('\'');
    }

    DLLLOCAL virtual const char* getPathImpl() const {
        return tname.c_str();
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return false;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return QoreValue();
    }

    //! Returns true for a non-optional soft scalar type, which accepts SQL NULL with %broken-soft-types
    DLLLOCAL virtual bool brokenSoftNullImpl() const {
        return false;
    }

    // returns true if there is no type or if the type can be converted to a scalar (numeric, bool, int, string, etc) value, false true if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const = 0;

    DLLLOCAL static qore_type_result_e parseAcceptsIntern(const QoreAcceptSpec& at, const QoreReturnSpec& rt,
            bool& may_not_match, bool& may_need_filter, bool& t_no_match, bool& ok, qore_type_result_e& max_result,
            bool known_initial_assignment);

    DLLLOCAL void describeTypeMismatch(QoreString& str, const QoreValue& n) const;

    DLLLOCAL static void ptext(QoreString& str, const char* arg_type, int param_num, const char* param_name);

    // Keep scalar no-narrow assignments inline; their type-stripping switch has no effect.
    DLLLOCAL static QORE_INTERN_ALWAYS_INLINE void stripTypeInfo(QoreValue& n, ExceptionSink* xsink,
            LValueHelper* lvhelper = nullptr);

public:
    //! Returns true for an AOT deferred placeholder type (QoreAOTDeferredTypeInfo in QoreTypeInfo.cpp)
    /** Every type comparison asks it (see qore_type_info_aot_deferred_compare()), so it is a flag that the
        placeholder's constructor sets, and not a dynamic_cast, which cost about 400 instructions per comparison of
        two types that are not placeholders.
    */
    DLLLOCAL bool isAotDeferredPlaceholder() const {
        return aot_deferred_placeholder;
    }

protected:
    //! true for an AOT deferred placeholder type only
    bool aot_deferred_placeholder = false;
    //! true for a typed callable type (QoreComplexCodeTypeInfo) only; see isComplexCode()
    bool complex_code = false;
    //! true for a type parameter (QoreTypeParameterTypeInfo) only; see isTypeParameter()
    bool type_parameter = false;
    //! true for a union type (QoreUnionTypeInfo) only; see isUnion()
    bool union_type = false;

private:
    //! not changed once the type is published; see setRefused()
    q_accept_vec_t accept_vec;
    //! -1 if not known yet, otherwise 1 or 0, with QTI_CTP_UNSAFE_RECEIVER; see getContainsTypeParameterCache()
    mutable std::atomic<signed char> contains_type_parameter_cache {-1};
    //! whether the type takes NOTHING at run time: -1 = not known yet; see runtimeTakesNothing()
    mutable std::atomic<signed char> takes_nothing_cache {-1};
    //! for a complex list type: whether its element type takes NOTHING: -1 = not known yet; see
    //! listElementTakesNothing()
    mutable std::atomic<signed char> list_elem_takes_nothing_cache {-1};
    //! 1 if the walk of the declarations of the type is known to find none, otherwise 0 (not known yet or finds
    //! one); see namesNoDeclarations()
    mutable std::atomic<signed char> names_no_decl_cache {0};
    //! what the check of a value for a store does that needs the lock of the target released: -1 = not known yet; see
    //! getStoreCheck()
    mutable std::atomic<signed char> store_check_cache {-1};
    //! which containers of the type have entries of which only an iterator itself is read, as far as
    //! known; see StoreEntriesMask
    mutable std::atomic<unsigned char> store_entries_cache {0};
    //! what converting a value for the type can run: -1 = not known yet; see convertMayRunCode()
    mutable std::atomic<signed char> convert_runs_code_cache {-1};
    //! for a builtin type: the index of its or-nothing type + 1, otherwise 0; see getBuiltinOrNothingIndex()
    mutable uint16_t builtin_or_nothing_index = 0;
    //! for a complex list type: its list<*T> type; see getOrNothingListType()
    mutable std::atomic<const QoreTypeInfo*> or_nothing_list_cache {nullptr};
    //! the reference type of this type, if cached; see getComplexReferenceTypeCache()
    mutable std::atomic<const QoreTypeInfo*> complex_reference_cache {nullptr};
};

class QoreAnyTypeInfo : public QoreTypeInfo {
public:
   DLLLOCAL QoreAnyTypeInfo() : QoreTypeInfo("any", q_accept_vec_t {{NT_ALL, nullptr}}, q_return_vec_t {{NT_ALL}}) {
   }

protected:
   DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
      str.concat("no value");
   }

   // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
   DLLLOCAL virtual bool canConvertToScalarImpl() const {
      return true;
   }
};

class QoreAutoTypeInfo : public QoreTypeInfo {
public:
   DLLLOCAL QoreAutoTypeInfo() : QoreTypeInfo("auto", q_accept_vec_t {{NT_ALL, nullptr}}, q_return_vec_t {{NT_ALL}}) {
   }

protected:
   DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
      str.concat("no value");
   }

   // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
   DLLLOCAL virtual bool canConvertToScalarImpl() const {
      return true;
   }
};

// Marker type for auto! - same behavior as auto but signals no type narrowing
// This type is only used during parsing to detect the auto! syntax
class QoreAutoNoNarrowTypeInfo : public QoreAutoTypeInfo {
public:
    DLLLOCAL QoreAutoNoNarrowTypeInfo() : QoreAutoTypeInfo() {
    }
};

class QoreClassTypeInfo : public QoreTypeInfo {
public:
    //! Creates the type of a class
    /** @param qc the class
        @param name the class's name
        @param path the class's path
        @param serial the instance serial number of the class (qore_class_private::getInstanceSerial()), as the type
        is freed with the class; see qore_get_type_identity_serial()
    */
    DLLLOCAL QoreClassTypeInfo(const QoreClass* qc, const char* name, const char* path, uint64_t serial)
        : QoreTypeInfo(q_accept_vec_t {{qc, nullptr, true}}, q_return_vec_t {{qc, true}},
            QoreStringMaker("object<%s>", name)) {
        assert(path && *path);
        assert(serial);
        identity_serial = serial;
        pname = "object<";
        pname.append(path);
        pname.append(">");
    }

    //! Returns the placeholder class of the Program-scoped pending class whose type this is, or nullptr (qore#7703)
    /** Its class specs name the class that the pending class is bound to once it is bound, but the type is the
        placeholder's: the declaration lifetime system takes the placeholder as the declaration that the type belongs
        to (type_owner_of_decl_type(), qore_user_decl_type_owner()); not read by the type checks
    */
    DLLLOCAL const QoreClass* getPendingPlaceholder() const {
        return pending_placeholder;
    }

    //! Sets the placeholder class of a Program-scoped pending class, before the type is shared (qore#7703)
    DLLLOCAL void setPendingPlaceholder(const QoreClass* qc) const {
        pending_placeholder = qc;
    }

protected:
    std::string pname;
    //! see getPendingPlaceholder()
    mutable const QoreClass* pending_placeholder = nullptr;

    DLLLOCAL QoreClassTypeInfo(const q_accept_vec_t&& a_vec, const q_return_vec_t&& r_vec, const QoreString& tname)
        : QoreTypeInfo(std::move(a_vec), std::move(r_vec), tname) {
    }

    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
        concatName(str);
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    DLLLOCAL const char* getPathImpl() const {
        return pname.c_str();
    }
};

class QoreClassOrNothingTypeInfo : public QoreClassTypeInfo {
public:
    //! Creates the or-nothing type of a class; see QoreClassTypeInfo::QoreClassTypeInfo()
    DLLLOCAL QoreClassOrNothingTypeInfo(const QoreClass* qc, const char* name, const char* path, uint64_t serial)
            : QoreClassTypeInfo(q_accept_vec_t {
                {qc, nullptr},
                {NT_NOTHING, nullptr},
                {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
            }, q_return_vec_t {{qc}, {NT_NOTHING}}, QoreStringMaker("*object<%s>", name)) {
        assert(path && *path);
        assert(serial);
        identity_serial = serial;
        pname = "*object<";
        pname.append(path);
        pname.append(">");
    }

protected:
    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
        str.sprintf("an object of class '%s' or no value (NOTHING)", getNamingSpec().getClass()->getName());
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }
};

//! A vector of types that can be orphaned (issue #6419; see QoreOrphanablePtr)
typedef std::vector<QoreOrphanablePtr<const QoreTypeInfo>> orphanable_type_vec_t;
//! A read-only view of an orphanable_type_vec_t
typedef QoreOrphanablePtrVecView<const QoreTypeInfo> orphanable_type_vec_view_t;

//! The type_vec_t of a derived type that the deprecated reflection functions return a pointer to (issue #6936)
/** qore_type_get_type_arguments(const QoreTypeInfo*) and qore_type_get_code_param_types(const QoreTypeInfo*) return a
    pointer to a vector that lives as long as the type, as they did before the types of a derived type could be
    orphaned (issue #6419); a derived type lives until library cleanup.  The derived type keeps its types in an
    orphanable_type_vec_t, which is no type_vec_t, so the vector is a copy, made on the first call and kept with the
    type.  When the types are orphaned, the orphaner stores their tombstones to the copy as well (refresh()) before
    the retirement epoch is taken, so that the copy never names the type of a freed declaration; a caller that reads
    an element while it is repointed reads either pointer, as the library's own reads of the orphanable vector do (the
    library's store is atomic; the caller's read is a plain load of an aligned pointer, which old callers make).
    Both are made under the complex type lock, so a copy made while the types are orphaned has their tombstones.
*/
class QoreLegacyTypeVec {
public:
    DLLLOCAL QoreLegacyTypeVec() = default;

    DLLLOCAL QoreLegacyTypeVec(const QoreLegacyTypeVec&) = delete;
    DLLLOCAL QoreLegacyTypeVec& operator=(const QoreLegacyTypeVec&) = delete;

    DLLLOCAL ~QoreLegacyTypeVec() {
        delete vec.load(std::memory_order_relaxed);
    }

    //! Returns the copy of \a src, which is made on the first call
    DLLLOCAL const type_vec_t* get(const orphanable_type_vec_t& src) const {
        const type_vec_t* rv = vec.load(std::memory_order_acquire);
        return rv ? rv : make(src);
    }

    //! Stores the current elements of \a src to the copy, if made; called after the elements are orphaned
    DLLLOCAL void refresh(const orphanable_type_vec_t& src) const;

private:
    //! the copy; never resized once published
    mutable std::atomic<type_vec_t*> vec{nullptr};

    DLLLOCAL const type_vec_t* make(const orphanable_type_vec_t& src) const;
};

class QoreParameterizedClassTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreParameterizedClassTypeInfo(const QoreClass* qc,
            const std::vector<const QoreTypeInfo*>& type_args, bool or_nothing,
            const QoreParameterizedClassTypeInfo* value_type = nullptr);

    DLLLOCAL const QoreClass* getBaseClass() const {
        return base_class.get();
    }

    //! Returns the generic class for orphaning (issue #6419)
    DLLLOCAL const QoreOrphanablePtr<const QoreClass>& getOrphanableBaseClass() const {
        return base_class;
    }

    //! Returns the type arguments; each is read with an acquire load, as it can be orphaned (issue #6419)
    DLLLOCAL orphanable_type_vec_view_t getTypeArgs() const {
        return orphanable_type_vec_view_t(type_args);
    }

    //! Returns the type arguments in a vector that lives as long as the type (see QoreLegacyTypeVec)
    /** For the deprecated qore_type_get_type_arguments(const QoreTypeInfo*) (issue #6936)
    */
    DLLLOCAL const type_vec_t* getLegacyTypeArgs() const {
        return legacy_type_args.get(type_args);
    }

    //! Stores the orphaned type arguments to the vector of getLegacyTypeArgs(), if it was made (issue #6936)
    DLLLOCAL void refreshLegacyTypeArgs() const {
        legacy_type_args.refresh(type_args);
    }

    DLLLOCAL size_t getArgCount() const {
        return type_args.size();
    }

    DLLLOCAL bool isOrNothing() const {
        return or_nothing;
    }

    //! Returns true if a type argument names a user declaration (or may: a type parameter): a call with the type as
    //! its receiver reads that declaration's types through the type (issue #6419)
    DLLLOCAL bool hasUserTypeArgs() const {
        return user_type_args.load(std::memory_order_relaxed);
    }

    //! Sets the flags of a type that a type argument names a user declaration of, if one does now (qore#7540)
    /** A declaration that a binary module added to a Program at run time becomes mortal when it is attached to the
        Program, after the types that the module made from it; the caller holds the type lock
    */
    DLLLOCAL void upgradeUserTypeArgs();

protected:
    //! true if a type argument names a user declaration; set when the type is made, or later, under the type lock
    //! (upgradeUserTypeArgs())
    std::atomic<bool> user_type_args{false};
    //! the generic class; orphaned when it is retired (issue #6419)
    QoreOrphanablePtr<const QoreClass> base_class;
    //! the type arguments; orphaned when a declaration that one is the type of is retired (issue #6419)
    orphanable_type_vec_t type_args;
    //! the copy of the type arguments for the deprecated reflection function (issue #6936)
    QoreLegacyTypeVec legacy_type_args;
    bool or_nothing;
    std::string pname;

    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
        concatName(str);
    }

    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    DLLLOCAL const char* getPathImpl() const {
        return pname.c_str();
    }
};

class QoreTypeParameterTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreTypeParameterTypeInfo(const QoreClass* owner, size_t index, const char* name, bool or_nothing,
            const QoreTypeParameterTypeInfo* value_type = nullptr);
    DLLLOCAL QoreTypeParameterTypeInfo(const TypedHashDecl* owner, size_t index, const char* name, bool or_nothing,
            const QoreTypeParameterTypeInfo* value_type = nullptr);
    DLLLOCAL QoreTypeParameterTypeInfo(const UserSignature* owner, size_t index, const char* name, bool or_nothing,
            const QoreTypeParameterTypeInfo* value_type = nullptr);
    //! Creates the tombstone of the type parameters of functions with the index and name; it never has an owner
    /** only for the registry of the tombstones (see lib/QoreTypeTombstone.cpp)

        @param index the index of the type parameter
        @param name the name of the type parameter
        @param value_type the tombstone of A if the one of *A is created, otherwise nullptr
    */
    DLLLOCAL QoreTypeParameterTypeInfo(size_t index, const char* name,
            const QoreTypeParameterTypeInfo* value_type = nullptr);

    //! Returns the class that declares the type parameter, if any; nullptr once the class is destroyed
    DLLLOCAL const QoreClass* getOwnerClass() const {
        return owner_class.load(std::memory_order_relaxed);
    }

    //! Returns the hashdecl that declares the type parameter, if any; nullptr once the hashdecl is destroyed
    DLLLOCAL const TypedHashDecl* getOwnerHashDecl() const {
        return owner_hashdecl.load(std::memory_order_relaxed);
    }

    //! Returns the signature that declares the type parameter, if any; nullptr once the signature is destroyed
    DLLLOCAL const UserSignature* getOwnerSignature() const {
        return owner_signature.load(std::memory_order_relaxed);
    }

    //! Returns true if the declaration of the type parameter was destroyed (see orphan())
    DLLLOCAL bool isOrphaned() const {
        return !getOwnerClass() && !getOwnerHashDecl() && !getOwnerSignature();
    }

    //! Clears the pointer to the declaration of the type parameter, which is being destroyed (issue #6419)
    /** The type is not freed with its declaration: it is kept until library cleanup with the other derived types
        (qore_purge_derived_types()), so that its declaration does not have to be kept for it.  Only the declaration's
        own code, which is destroyed with it, and the types derived from the type parameter use the type; a type
        check against it substitutes nothing once it is orphaned.  The pointers are atomic, so that a type check that
        reads them in another thread reads either the declaration or nullptr.
    */
    DLLLOCAL void orphan() const {
        owner_class.store(nullptr, std::memory_order_relaxed);
        owner_hashdecl.store(nullptr, std::memory_order_relaxed);
        owner_signature.store(nullptr, std::memory_order_relaxed);
    }

    //! Returns the serial number of the class or hashdecl that declares the type parameter, also once the type is
    //! orphaned; 0 if a function or method declares it
    /** The number is never used for another declaration, so it tells which declaration the type parameter belongs to
        without a pointer to it (see lib/QoreTypeTombstone.cpp)
    */
    DLLLOCAL uint64_t getOwnerSerial() const {
        return owner_serial;
    }

    DLLLOCAL size_t getIndex() const {
        return index;
    }

    DLLLOCAL const std::string& getParameterName() const {
        return param_name;
    }

    DLLLOCAL bool isOrNothing() const {
        return or_nothing;
    }

    //! Returns the bound of the type parameter (its upper bound), or nullptr if it has none or it is not resolved
    /** the bound of a type parameter of a function or method is resolved with its signature, that of a class with the
        class (qore_class_private::initializeIntern()); a type parameter of a hashdecl has none here (qore#5774)
    */
    DLLLOCAL const QoreTypeInfo* getBoundTypeInfo() const;

protected:
    mutable std::atomic<const QoreClass*> owner_class{nullptr};
    mutable std::atomic<const TypedHashDecl*> owner_hashdecl{nullptr};
    mutable std::atomic<const UserSignature*> owner_signature{nullptr};
    size_t index;
    std::string param_name;
    bool or_nothing;
    std::string pname;
    //! see getOwnerSerial()
    const uint64_t owner_serial;

    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
        concatName(str);
    }

    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    DLLLOCAL const char* getPathImpl() const {
        return pname.c_str();
    }
};

class QoreWildcardTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreWildcardTypeInfo(QoreWildcardKind kind, const QoreTypeInfo* bound);

    DLLLOCAL QoreWildcardKind getKind() const {
        return kind;
    }

    DLLLOCAL const QoreTypeInfo* getBound() const {
        return bound.get();
    }

    //! Returns the bound for orphaning (issue #6419)
    DLLLOCAL const QoreOrphanablePtr<const QoreTypeInfo>& getOrphanableBound() const {
        return bound;
    }

protected:
    QoreWildcardKind kind;
    //! the bound; orphaned when the declaration that it is the type of is retired (issue #6419)
    QoreOrphanablePtr<const QoreTypeInfo> bound;
    std::string pname;

    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
        concatName(str);
    }

    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    DLLLOCAL const char* getPathImpl() const {
        return pname.c_str();
    }
};

//! Monotonic generation bumped when any binary-module hashdecl or enum publishes its located namespace path (qore#8847)
DLLLOCAL extern std::atomic<uint64_t> qore_decl_location_generation;

//! Generation-tracked dynamic path cache for derived container/wrapper types (qore#8847)
/** Fast path is two lock-free atomic loads; slow path runs only when a binary-module hashdecl or enum publishes its
    located namespace path. Retired strings are owned until destruction so prior const char* views remain valid.
    A new path is published with the lock of qore_cache_stripe_lock() held, which a child process of fork() gets free.
*/
struct QoreDynamicPathCache {
    mutable std::vector<std::unique_ptr<std::string>> retired;
    mutable std::atomic<const std::string*> current{nullptr};
    mutable std::atomic<uint64_t> generation;

    DLLLOCAL explicit QoreDynamicPathCache(uint64_t init_gen) : generation(init_gen) {
    }

    template <typename MakePath>
    DLLLOCAL const char* get(const char* initial_path, MakePath&& make_path) const {
        uint64_t cur_gen = qore_decl_location_generation.load(std::memory_order_acquire);
        if (generation.load(std::memory_order_acquire) != cur_gen) {
            // made without the lock, as it takes other locks; dropped if another thread published it or a later one
            std::string next = make_path();
            std::lock_guard<std::mutex> lck(qore_cache_stripe_lock(this));
            if (generation.load(std::memory_order_relaxed) < cur_gen) {
                const std::string* prev = current.load(std::memory_order_relaxed);
                const char* cur_cstr = prev ? prev->c_str() : initial_path;
                if (next != cur_cstr) {
                    auto np = std::make_unique<std::string>(std::move(next));
                    const std::string* ptr = np.get();
                    retired.push_back(std::move(np));
                    current.store(ptr, std::memory_order_release);
                }
                generation.store(cur_gen, std::memory_order_release);
            }
        }
        const std::string* loc = current.load(std::memory_order_acquire);
        return loc ? loc->c_str() : initial_path;
    }
};

//! Returns the dynamically refreshed type-info path for a parameterized hashdecl, or nullptr for non-parameterized ones (qore#8847)
DLLLOCAL const char* qore_hashdecl_type_info_get_dynamic_path(const TypedHashDecl* hd, bool or_nothing);

class QoreHashDeclTypeInfo : public QoreTypeInfo {
public:
    //! Creates the type of a hashdecl
    /** @param hd the hashdecl
        @param name the hashdecl's name
        @param path the hashdecl's path
        @param serial the instance serial number of the hashdecl (typed_hash_decl_private::getInstanceSerial()), as
        the type is freed with the hashdecl; see qore_get_type_identity_serial()
    */
    DLLLOCAL QoreHashDeclTypeInfo(const TypedHashDecl* hd, const char* name, const char* path, uint64_t serial)
            : QoreTypeInfo(q_accept_vec_t {{hd, nullptr, true}}, q_return_vec_t {{hd, true}},
            QoreStringMaker("hash<%s>", name)) {
        assert(path && *path);
        assert(serial);
        identity_serial = serial;
        pname = "hash<";
        pname.append(path);
        pname.append(">");
    }

    DLLLOCAL virtual ~QoreHashDeclTypeInfo() {
        delete location_pname.load(std::memory_order_relaxed);
    }

    //! Sets the located type path once when a binary module's namespace takes its location in a Program (qore#8847)
    DLLLOCAL void setLocationPath(const std::string& decl_path, bool or_nothing) {
        if (location_pname.load(std::memory_order_acquire)) {
            return;
        }
        std::string full(or_nothing ? "*hash<" : "hash<");
        full.append(decl_path);
        full.append(">");
        if (full == pname) {
            return;
        }
        std::unique_ptr<std::string> np(new std::string(std::move(full)));
        const std::string* expected = nullptr;
        if (location_pname.compare_exchange_strong(expected, np.get(),
                std::memory_order_release, std::memory_order_acquire)) {
            np.release();
        }
    }

protected:
    std::string pname;
    std::atomic<const std::string*> location_pname{nullptr};

    DLLLOCAL QoreHashDeclTypeInfo(const q_accept_vec_t&& a_vec, const q_return_vec_t&& r_vec, const QoreString& tname)
        : QoreTypeInfo(std::move(a_vec), std::move(r_vec), tname) {
    }

    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
        concatName(str);
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const;

    DLLLOCAL const char* getPathImpl() const {
        if (const char* p = qore_hashdecl_type_info_get_dynamic_path(getNamingSpec().getHashDecl(),
                pname[0] == '*')) {
            return p;
        }
        const std::string* loc = location_pname.load(std::memory_order_acquire);
        return loc ? loc->c_str() : pname.c_str();
    }
};

class QoreHashDeclOrNothingTypeInfo : public QoreHashDeclTypeInfo {
public:
    //! Creates the or-nothing type of a hashdecl; see QoreHashDeclTypeInfo::QoreHashDeclTypeInfo()
    DLLLOCAL QoreHashDeclOrNothingTypeInfo(const TypedHashDecl* hd, const char* name, const char* path,
            uint64_t serial)
            : QoreHashDeclTypeInfo(q_accept_vec_t {
                {hd, nullptr},
                {NT_NOTHING, nullptr},
                {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
            }, q_return_vec_t {{hd}, {NT_NOTHING}}, QoreStringMaker("*hash<%s>", name)) {
        assert(path && *path);
        assert(serial);
        identity_serial = serial;
        pname = "*hash<";
        pname.append(path);
        pname.append(">");
    }

protected:
    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
        str.sprintf("hash<%s> or no value (NOTHING)", getNamingSpec().getHashDecl()->getName());
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return false;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return QoreValue();
    }
};

class QoreEnumTypeInfo : public QoreTypeInfo {
public:
    //! Creates the type of an enum
    /** @param ed the enum
        @param name the enum's name
        @param path the enum's path
        @param serial the instance serial number of the enum (qore_enum_decl_private::getInstanceSerial()), as the
        type is freed with the enum; see qore_get_type_identity_serial()
    */
    DLLLOCAL QoreEnumTypeInfo(const QoreEnumDecl* ed, const char* name, const char* path, uint64_t serial);

    //! Constructor with explicit accept/return vectors for or-nothing variant
    DLLLOCAL QoreEnumTypeInfo(const q_accept_vec_t&& a_vec, const q_return_vec_t&& r_vec, const QoreString& tname,
            const char* path)
            : QoreTypeInfo(std::move(a_vec), std::move(r_vec), tname) {
        assert(path && *path);
        pname = path;
    }

    DLLLOCAL virtual ~QoreEnumTypeInfo() {
        delete location_pname.load(std::memory_order_relaxed);
    }

    //! Sets the located type path once when a binary module's namespace takes its location in a Program (qore#8847)
    DLLLOCAL void setLocationPath(const std::string& decl_path, bool or_nothing) {
        if (location_pname.load(std::memory_order_acquire)) {
            return;
        }
        std::string full(or_nothing ? "*enum<" : "enum<");
        full.append(decl_path);
        full.append(">");
        if (full == pname) {
            return;
        }
        std::unique_ptr<std::string> np(new std::string(std::move(full)));
        const std::string* expected = nullptr;
        if (location_pname.compare_exchange_strong(expected, np.get(),
                std::memory_order_release, std::memory_order_acquire)) {
            np.release();
        }
    }

protected:
    std::string pname;
    std::atomic<const std::string*> location_pname{nullptr};

    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
        concatName(str);
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        // Enum values can be converted to scalar since they are based on scalar types
        return true;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const;

    DLLLOCAL const char* getPathImpl() const {
        if (const char* p = qore_hashdecl_type_info_get_dynamic_path(getNamingSpec().getHashDecl(),
                pname[0] == '*')) {
            return p;
        }
        const std::string* loc = location_pname.load(std::memory_order_acquire);
        return loc ? loc->c_str() : pname.c_str();
    }
};

class QoreEnumOrNothingTypeInfo : public QoreEnumTypeInfo {
public:
    //! Creates the or-nothing type of an enum; see QoreEnumTypeInfo::QoreEnumTypeInfo()
    DLLLOCAL QoreEnumOrNothingTypeInfo(const QoreEnumDecl* ed, const char* name, const char* path, uint64_t serial);

protected:
    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
        str.sprintf("enum<%s> or no value (NOTHING)", getNamingSpec().getEnum()->getName());
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        // as for *int and *string, which are the or-nothing types of the values of enums
        return true;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return false;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return QoreValue();
    }
};

class QoreComplexHashTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreComplexHashTypeInfo(const QoreTypeInfo* vti)
        : QoreTypeInfo(q_accept_vec_t {{QoreComplexHashTypeSpec(vti), nullptr, true}},
            q_return_vec_t {{QoreComplexHashTypeSpec(vti), true}},
            vti == autoTypeInfo
                ? QoreString("hash<auto>")
                : QoreStringMaker("hash<string, %s>", QoreTypeInfo::getName(vti))) {
        if (vti == autoTypeInfo) {
            pname = tname;
        } else {
            pname = QoreStringMaker("hash<string, %s>", QoreTypeInfo::getPath(vti));
        }
    }

protected:
    QoreString pname;
    QoreDynamicPathCache dynamic_path{qore_decl_location_generation.load(std::memory_order_acquire)};

    DLLLOCAL QoreComplexHashTypeInfo(const q_accept_vec_t&& a_vec, const q_return_vec_t&& r_vec,
            const QoreString& tname) : QoreTypeInfo(std::move(a_vec), std::move(r_vec), tname) {
    }

    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
        concatName(str);
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return new QoreHashNode(getNamingSpec().getComplexHash());
    }

    DLLLOCAL const char* getPathImpl() const {
        assert(!pname.empty());
        const QoreTypeInfo* vti = getNamingSpec().getComplexHash();
        if (!vti || vti == autoTypeInfo || vti == autoNoNarrowTypeInfo) {
            return pname.c_str();
        }
        return dynamic_path.get(pname.c_str(), [this, vti]() {
            std::string out(pname[0] == '*' ? "*hash<string, " : "hash<string, ");
            out.append(QoreTypeInfo::getPath(vti));
            out.push_back('>');
            return out;
        });
    }
};

class QoreComplexHashOrNothingTypeInfo : public QoreComplexHashTypeInfo {
public:
    DLLLOCAL QoreComplexHashOrNothingTypeInfo(const QoreTypeInfo* vti) : QoreComplexHashTypeInfo(q_accept_vec_t {
            {QoreComplexHashTypeSpec(vti), nullptr, true},
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
            }, q_return_vec_t {{QoreComplexHashTypeSpec(vti)}, {NT_NOTHING}},
            vti == autoTypeInfo
                ? QoreString("*hash<auto>")
                : QoreStringMaker("*hash<string, %s>", QoreTypeInfo::getName(vti))) {
        if (vti == autoTypeInfo) {
            pname = tname;
        } else {
            pname = QoreStringMaker("*hash<string, %s>", QoreTypeInfo::getPath(vti));
        }
    }

protected:
    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
        str.concat("hash<string, ");
        concatName(getNamingSpec().getComplexHash(), str);
        str.concat("> or no value (NOTHING)");
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return false;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return QoreValue();
    }
};

class QoreAutoHashTypeInfo : public QoreComplexHashTypeInfo {
public:
   DLLLOCAL QoreAutoHashTypeInfo() : QoreComplexHashTypeInfo(autoTypeInfo) {
   }
};

class QoreAutoHashOrNothingTypeInfo : public QoreComplexHashOrNothingTypeInfo {
public:
   DLLLOCAL QoreAutoHashOrNothingTypeInfo() : QoreComplexHashOrNothingTypeInfo(autoTypeInfo) {
   }
};

// Marker types for hash<auto!> - same as hash<auto> but signals no type narrowing
class QoreAutoNoNarrowHashTypeInfo : public QoreComplexHashTypeInfo {
public:
   DLLLOCAL QoreAutoNoNarrowHashTypeInfo() : QoreComplexHashTypeInfo(autoNoNarrowTypeInfo) {
   }
};

class QoreAutoNoNarrowHashOrNothingTypeInfo : public QoreComplexHashOrNothingTypeInfo {
public:
   DLLLOCAL QoreAutoNoNarrowHashOrNothingTypeInfo() : QoreComplexHashOrNothingTypeInfo(autoNoNarrowTypeInfo) {
   }
};

class QoreComplexListTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreComplexListTypeInfo(const QoreTypeInfo* vti)
        : QoreTypeInfo(q_accept_vec_t {{QoreComplexListTypeSpec(vti), nullptr, true}},
            q_return_vec_t {{QoreComplexListTypeSpec(vti), true}},
            QoreStringMaker("list<%s>", QoreTypeInfo::getName(vti))) {
        assert(vti);
        pname = QoreStringMaker("list<%s>", QoreTypeInfo::getPath(vti));
    }

protected:
    QoreString pname;
    QoreDynamicPathCache dynamic_path{qore_decl_location_generation.load(std::memory_order_acquire)};

    DLLLOCAL QoreComplexListTypeInfo(const q_accept_vec_t&& a_vec, const q_return_vec_t&& r_vec,
            const QoreString& tname) : QoreTypeInfo(std::move(a_vec), std::move(r_vec), tname) {
    }

    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
        concatName(str);
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return new QoreListNode(getNamingSpec().getComplexList());
    }

    DLLLOCAL const char* getPathImpl() const {
        assert(!pname.empty());
        const QoreTypeInfo* vti = return_vec.empty() ? nullptr : return_vec[0].spec.getComplexList();
        if (!vti || vti == autoTypeInfo || vti == autoNoNarrowTypeInfo) {
            return pname.c_str();
        }
        return dynamic_path.get(pname.c_str(), [this, vti]() {
            const char* lt = strchr(pname.c_str(), '<');
            std::string out(pname.c_str(), lt ? static_cast<size_t>(lt - pname.c_str() + 1) : 0);
            out.append(QoreTypeInfo::getPath(vti));
            out.push_back('>');
            return out;
        });
    }
};

class QoreComplexListOrNothingTypeInfo : public QoreComplexListTypeInfo {
public:
    DLLLOCAL QoreComplexListOrNothingTypeInfo(const QoreTypeInfo* vti) : QoreComplexListTypeInfo(q_accept_vec_t {
            {QoreComplexListTypeSpec(vti), nullptr},
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
            }, q_return_vec_t {{QoreComplexListTypeSpec(vti)}, {NT_NOTHING}},
            QoreStringMaker("*list<%s>", QoreTypeInfo::getName(vti))) {
        assert(vti);
        pname = QoreStringMaker("*list<%s>", QoreTypeInfo::getPath(vti));
    }

protected:
    DLLLOCAL QoreComplexListOrNothingTypeInfo(const q_accept_vec_t&& a_vec, const q_return_vec_t&& r_vec,
            const QoreString& tname) : QoreComplexListTypeInfo(std::move(a_vec), std::move(r_vec), tname) {
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return false;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return QoreValue();
    }
};

class QoreAutoListTypeInfo : public QoreComplexListTypeInfo {
public:
    DLLLOCAL QoreAutoListTypeInfo() : QoreComplexListTypeInfo(autoTypeInfo) {
    }
};

class QoreAutoListOrNothingTypeInfo : public QoreComplexListOrNothingTypeInfo {
public:
    DLLLOCAL QoreAutoListOrNothingTypeInfo() : QoreComplexListOrNothingTypeInfo(autoTypeInfo) {
    }
};

// Marker types for list<auto!> - same as list<auto> but signals no type narrowing
class QoreAutoNoNarrowListTypeInfo : public QoreComplexListTypeInfo {
public:
    DLLLOCAL QoreAutoNoNarrowListTypeInfo() : QoreComplexListTypeInfo(autoNoNarrowTypeInfo) {
    }
};

class QoreAutoNoNarrowListOrNothingTypeInfo : public QoreComplexListOrNothingTypeInfo {
public:
    DLLLOCAL QoreAutoNoNarrowListOrNothingTypeInfo() : QoreComplexListOrNothingTypeInfo(autoNoNarrowTypeInfo) {
    }
};

class QoreComplexBufferTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreComplexBufferTypeInfo(QoreBufferElementType element_type, bool nullable_elements);

    DLLLOCAL QoreBufferElementType getBufferElementType() const {
        return element_type;
    }

    DLLLOCAL bool hasNullableElements() const {
        return nullable_elements;
    }

    DLLLOCAL const QoreTypeInfo* getElementTypeInfo() const;

protected:
    QoreString pname;
    QoreBufferElementType element_type;
    bool nullable_elements;

    DLLLOCAL QoreComplexBufferTypeInfo(const q_accept_vec_t&& a_vec, const q_return_vec_t&& r_vec,
            const QoreString& tname, QoreBufferElementType element_type, bool nullable_elements);

    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const;

    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const;

    DLLLOCAL const char* getPathImpl() const {
        assert(!pname.empty());
        return pname.c_str();
    }
};

class QoreComplexBufferOrNothingTypeInfo : public QoreComplexBufferTypeInfo {
public:
    DLLLOCAL QoreComplexBufferOrNothingTypeInfo(QoreBufferElementType element_type, bool nullable_elements,
        const QoreTypeInfo* value_type);

protected:
    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const;

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return false;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return QoreValue();
    }
};

//! The element type of a soft list type that its conversions read; orphaned with the type's specs (issue #6419)
typedef std::shared_ptr<QoreOrphanablePtr<const QoreTypeInfo>> qore_orphanable_type_cell_t;

class QoreComplexSoftListTypeInfo : public QoreComplexListTypeInfo {
public:
    DLLLOCAL QoreComplexSoftListTypeInfo(const QoreTypeInfo* vti)
            : QoreComplexSoftListTypeInfo(std::make_shared<QoreOrphanablePtr<const QoreTypeInfo>>(vti)) {
    }

    //! Returns the element type that the conversions of the type read, for orphaning (issue #6419)
    DLLLOCAL const QoreOrphanablePtr<const QoreTypeInfo>* getOrphanableElementCell() const {
        return vti_cell.get();
    }

protected:
    //! the element type read by the conversions in the accept specs
    qore_orphanable_type_cell_t vti_cell;

    DLLLOCAL QoreComplexSoftListTypeInfo(qore_orphanable_type_cell_t cell);

    DLLLOCAL QoreComplexSoftListTypeInfo(const q_accept_vec_t&& a_vec, const q_return_vec_t&& r_vec,
            const QoreString& tname)
            : QoreComplexListTypeInfo(std::move(a_vec), std::move(r_vec), tname) {
    }
};

class QoreComplexSoftListOrNothingTypeInfo : public QoreComplexListOrNothingTypeInfo {
public:
    DLLLOCAL QoreComplexSoftListOrNothingTypeInfo(const QoreTypeInfo* vti)
            : QoreComplexSoftListOrNothingTypeInfo(std::make_shared<QoreOrphanablePtr<const QoreTypeInfo>>(vti)) {
    }

    //! Returns the element type that the conversions of the type read, for orphaning (issue #6419)
    DLLLOCAL const QoreOrphanablePtr<const QoreTypeInfo>* getOrphanableElementCell() const {
        return vti_cell.get();
    }

protected:
    //! the element type read by the conversions in the accept specs
    qore_orphanable_type_cell_t vti_cell;

    DLLLOCAL QoreComplexSoftListOrNothingTypeInfo(qore_orphanable_type_cell_t cell);

    DLLLOCAL QoreComplexSoftListOrNothingTypeInfo(const q_accept_vec_t&& a_vec, const q_return_vec_t&& r_vec,
            const QoreString& tname)
            : QoreComplexListOrNothingTypeInfo(std::move(a_vec), std::move(r_vec), tname) {
    }
};

class QoreHardReferenceTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreHardReferenceTypeInfo()
            : QoreTypeInfo(q_accept_vec_t {
                    {QoreHardReferenceTypeSpec(), nullptr, true},
            },
            q_return_vec_t {
                {QoreHardReferenceTypeSpec(), true},
            },
            "reference") {
    }

protected:
    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
        concatName(str);
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }
};

class QoreHardReferenceOrNothingTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreHardReferenceOrNothingTypeInfo()
        : QoreTypeInfo(q_accept_vec_t {
                {QoreHardReferenceTypeSpec(), nullptr, true},
                {NT_NOTHING, nullptr},
                {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
            },
            q_return_vec_t {
                {QoreHardReferenceTypeSpec(), true},
                {NT_NOTHING},
            },
            "*reference") {
    }

protected:
    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
        concatName(str);
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }
};

class QoreComplexHardReferenceTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreComplexHardReferenceTypeInfo(const QoreTypeInfo* vti)
        : QoreTypeInfo(q_accept_vec_t {
                {QoreComplexHardReferenceTypeSpec(vti), nullptr, true},
            },
            q_return_vec_t {
                {QoreComplexHardReferenceTypeSpec(vti), true},
            },
            QoreStringMaker("reference<%s>", QoreTypeInfo::getName(vti))) {
        assert(vti);
        pname = QoreStringMaker("reference<%s>", QoreTypeInfo::getPath(vti));
    }

protected:
    QoreString pname;
    QoreDynamicPathCache dynamic_path{qore_decl_location_generation.load(std::memory_order_acquire)};

    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
        concatName(str);
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    DLLLOCAL const char* getPathImpl() const {
        assert(!pname.empty());
        const QoreTypeInfo* vti = getNamingSpec().getComplexReference();
        if (!vti) {
            return pname.c_str();
        }
        return dynamic_path.get(pname.c_str(), [vti]() {
            std::string out("reference<");
            out.append(QoreTypeInfo::getPath(vti));
            out.push_back('>');
            return out;
        });
    }
};

class QoreComplexHardReferenceOrNothingTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreComplexHardReferenceOrNothingTypeInfo(const QoreTypeInfo* vti)
        : QoreTypeInfo(q_accept_vec_t {
                {QoreComplexHardReferenceTypeSpec(vti), nullptr, true},
                {NT_NOTHING, nullptr},
                {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
            },
            q_return_vec_t {
                {QoreComplexHardReferenceTypeSpec(vti), true},
                {NT_NOTHING},
            },
            QoreStringMaker("*reference<%s>", QoreTypeInfo::getName(vti))) {
        assert(vti);
        pname = QoreStringMaker("*reference<%s>", QoreTypeInfo::getPath(vti));
    }

protected:
    QoreString pname;
    QoreDynamicPathCache dynamic_path{qore_decl_location_generation.load(std::memory_order_acquire)};

    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
        concatName(str);
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    DLLLOCAL const char* getPathImpl() const {
        assert(!pname.empty());
        const QoreTypeInfo* vti = getNamingSpec().getComplexReference();
        if (!vti) {
            return pname.c_str();
        }
        return dynamic_path.get(pname.c_str(), [vti]() {
            std::string out("*reference<");
            out.append(QoreTypeInfo::getPath(vti));
            out.push_back('>');
            return out;
        });
    }
};

class QoreComplexReferenceTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreComplexReferenceTypeInfo(const QoreTypeInfo* vti)
        : QoreTypeInfo(q_accept_vec_t {{QoreComplexReferenceTypeSpec(vti), nullptr, true}},
            q_return_vec_t {{QoreComplexReferenceTypeSpec(vti), true}},
            QoreStringMaker("reference<%s>", QoreTypeInfo::getName(vti))) {
        assert(vti);
        pname = QoreStringMaker("reference<%s>", QoreTypeInfo::getPath(vti));
    }

    DLLLOCAL ~QoreComplexReferenceTypeInfo() {
        delete ref_type;
    }

    DLLLOCAL const QoreTypeInfo* getHardReference() const {
        if (ref_type) {
            return ref_type;
        }

        std::lock_guard<QoreForkSafeMutex> al(ref_lock);
        // check again in the lock
        if (ref_type) {
            return ref_type;
        }

        return ref_type = getHardReferenceImpl();
    }

    //! Returns the hard reference type if it has been made, for orphaning (issue #6419)
    /** Read in the lock after the type's specs were orphaned: one made afterwards is made from the orphaned specs
    */
    DLLLOCAL const QoreTypeInfo* getCreatedHardReference() const {
        std::lock_guard<QoreForkSafeMutex> al(ref_lock);
        return ref_type;
    }

protected:
    QoreString pname;
    QoreDynamicPathCache dynamic_path{qore_decl_location_generation.load(std::memory_order_acquire)};
    mutable QoreForkSafeMutex ref_lock;
    mutable const QoreTypeInfo* ref_type = nullptr;

    DLLLOCAL QoreComplexReferenceTypeInfo(const q_accept_vec_t&& a_vec, const q_return_vec_t&& r_vec,
        const QoreString& tname) : QoreTypeInfo(std::move(a_vec), std::move(r_vec), tname) {
    }

    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
        concatName(str);
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    DLLLOCAL const char* getPathImpl() const {
        assert(!pname.empty());
        const QoreTypeInfo* vti = getNamingSpec().getComplexReference();
        if (!vti) {
            return pname.c_str();
        }
        return dynamic_path.get(pname.c_str(), [this, vti]() {
            std::string out(pname[0] == '*' ? "*reference<" : "reference<");
            out.append(QoreTypeInfo::getPath(vti));
            out.push_back('>');
            return out;
        });
    }

    DLLLOCAL virtual const QoreTypeInfo* getHardReferenceImpl() const {
        return new QoreComplexHardReferenceTypeInfo(getNamingSpec().getComplexReference());
    }
};

class QoreComplexReferenceOrNothingTypeInfo : public QoreComplexReferenceTypeInfo {
public:
    DLLLOCAL QoreComplexReferenceOrNothingTypeInfo(const QoreTypeInfo* vti)
        : QoreComplexReferenceTypeInfo(q_accept_vec_t {
                {QoreComplexReferenceTypeSpec(vti), nullptr, true},
                {NT_NOTHING, nullptr},
                {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
            },
            q_return_vec_t {{QoreComplexReferenceTypeSpec(vti)}, {NT_NOTHING}},
            QoreStringMaker("*reference<%s>", QoreTypeInfo::getName(vti))) {
        assert(vti);
        pname = QoreStringMaker("*reference<%s>", QoreTypeInfo::getPath(vti));
    }

protected:
    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
        str.concat("reference<");
        concatName(getNamingSpec().getComplexReference(), str);
        str.concat("> or no value (NOTHING)");
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    DLLLOCAL virtual const QoreTypeInfo* getHardReferenceImpl() const {
        return new QoreComplexHardReferenceOrNothingTypeInfo(getNamingSpec().getComplexReference());
    }
};

//! Releases a reference to a mortal derived type taken by a holder (issue #6419); out of line, off the hot path
DLLLOCAL void qore_deref_derived_type(const QoreTypeInfo* ti);

//! Caches \a rv as the type that QoreTypeInfo::getOrNothingListType() returns for the list type \a lti, under the
//! type lock (issue #6419)
/** The cache is read without a lock, so its type must live as long as \a lti: a mortal derived type cached in an
    immortal one is made immortal with it, as the immortal cascade makes the types cached in a type that becomes
    immortal (see qore_make_derived_type_immortal())
*/
DLLLOCAL void qore_set_or_nothing_list_type_cache(const QoreTypeInfo* lti, const QoreTypeInfo* rv);

//! A stored type that holds a reference to a mortal derived type (issue #6419): the type of a typed list or hash, of
//! a typedef, a variable, a constant and other holders that outlive their Program
/** Every write of the type goes through set() (or assignment), which takes a reference to a mortal derived type and
    releases the one that it held; the low bit of the stored value records whether the slot counted, so that the
    release of a type that was not mortal, or that became immortal, never touches the type.  Reads convert to the
    pointer.  A slot is never copied: a copy of a container assigns the type.
*/
class QoreTypeRefSlot {
public:
    DLLLOCAL QoreTypeRefSlot() = default;
    DLLLOCAL QoreTypeRefSlot(const QoreTypeInfo* ti) {
        set(ti);
    }
    DLLLOCAL QoreTypeRefSlot(const QoreTypeRefSlot&) = delete;
    DLLLOCAL QoreTypeRefSlot& operator=(const QoreTypeRefSlot& other) {
        set(other.get());
        return *this;
    }

    DLLLOCAL ~QoreTypeRefSlot() {
        if (v & COUNTED) {
            qore_deref_derived_type(get());
        }
    }

    DLLLOCAL QoreTypeRefSlot& operator=(const QoreTypeInfo* ti) {
        set(ti);
        return *this;
    }

    DLLLOCAL operator const QoreTypeInfo*() const {
        return get();
    }

    DLLLOCAL const QoreTypeInfo* operator->() const {
        return get();
    }

    DLLLOCAL const QoreTypeInfo* get() const {
        return reinterpret_cast<const QoreTypeInfo*>(v & ~COUNTED);
    }

    //! exchanges the types, and the references to them, of two slots
    DLLLOCAL void swap(QoreTypeRefSlot& other) noexcept {
        std::swap(v, other.v);
    }

    //! Sets the type; takes a reference to a mortal derived type and releases the reference held, if any
    /** Inline for the common case, in which neither the type held nor the new one has base links (see
        QoreTypeInfo::hasBaseLinks()), so that a container of a type of builtin types does not pay for a call
    */
    DLLLOCAL __attribute__((always_inline)) void set(const QoreTypeInfo* ti) {
        if (__builtin_expect(!(v & COUNTED) && !QoreTypeInfo::hasBaseLinks(ti), 1)) {
            v = reinterpret_cast<uintptr_t>(ti);
            return;
        }
        setCounted(ti);
    }

    //! Returns true if the slot holds a reference to its type
    DLLLOCAL bool counted() const {
        return v & COUNTED;
    }

private:
    static constexpr uintptr_t COUNTED = 1;
    uintptr_t v = 0;

    //! set() for a type held or given that can be counted: a type with base links
    DLLLOCAL __attribute__((noinline)) void setCounted(const QoreTypeInfo* ti) {
        uintptr_t old = v;
        if (ti == reinterpret_cast<const QoreTypeInfo*>(old & ~COUNTED)) {
            return;
        }
        if (__builtin_expect(QoreTypeInfo::isMortal(ti), 0)) {
            ti->refDerived();
            v = reinterpret_cast<uintptr_t>(ti) | COUNTED;
        } else {
            v = reinterpret_cast<uintptr_t>(ti);
        }
        if (old & COUNTED) {
            qore_deref_derived_type(reinterpret_cast<const QoreTypeInfo*>(old & ~COUNTED));
        }
    }
};

//! A set of references to mortal derived types held by a structure that stores many types (a signature, an IR
//! function, a JIT code unit, an AOT context, the parse tree of a Program) for its own lifetime (issue #6419)
/** add() takes a reference to each mortal derived type once; the references are released when the set is destroyed
    or cleared.  Not thread-safe: the owner serializes its additions (they are made where it stores the types).
*/
class QoreTypeRefSet {
public:
    DLLLOCAL QoreTypeRefSet() = default;
    DLLLOCAL QoreTypeRefSet(const QoreTypeRefSet&) = delete;
    DLLLOCAL QoreTypeRefSet& operator=(const QoreTypeRefSet&) = delete;

    DLLLOCAL ~QoreTypeRefSet() {
        clear();
    }

    //! Takes a reference to \a ti if it is a mortal derived type that the set does not hold yet
    DLLLOCAL void add(const QoreTypeInfo* ti) {
        if (!QoreTypeInfo::isMortal(ti)) {
            return;
        }
        if (!refs) {
            refs.reset(new std::unordered_set<const QoreTypeInfo*>);
        }
        // inserted first: if the insertion fails, no reference was taken
        if (refs->insert(ti).second) {
            ti->refDerived();
        }
    }

    //! Adds each type of \a types
    DLLLOCAL void add(const std::vector<const QoreTypeInfo*>& types) {
        for (const QoreTypeInfo* ti : types) {
            add(ti);
        }
    }

    //! Releases the reference to \a ti if the set holds one; never throws
    DLLLOCAL void remove(const QoreTypeInfo* ti) {
        if (refs && refs->erase(ti)) {
            qore_deref_derived_type(ti);
        }
    }

    //! Releases every reference
    DLLLOCAL void clear() {
        if (refs) {
            std::unique_ptr<std::unordered_set<const QoreTypeInfo*>> r = std::move(refs);
            for (const QoreTypeInfo* ti : *r) {
                qore_deref_derived_type(ti);
            }
        }
    }

    //! Returns the number of references held
    DLLLOCAL size_t size() const {
        return refs ? refs->size() : 0;
    }

    //! Calls \a f with each type held
    template <typename F>
    DLLLOCAL void forEach(F&& f) const {
        if (refs) {
            for (const QoreTypeInfo* ti : *refs) {
                f(ti);
            }
        }
    }

private:
    //! allocated on the first mortal type: most sets never hold one
    std::unique_ptr<std::unordered_set<const QoreTypeInfo*>> refs;
};

//! Captures the mortal derived types that this thread looks up or makes while it lives (issue #6419)
/** Used where a structure keeps the types of code that it is parsed with, as the member initializers of a
    declaration: the base declarations of the captured types are then named by it.  Captures nest: only the innermost
    one captures.
*/
class QoreDerivedTypeCapture {
public:
    DLLLOCAL QoreDerivedTypeCapture();
    DLLLOCAL ~QoreDerivedTypeCapture();
    DLLLOCAL QoreDerivedTypeCapture(const QoreDerivedTypeCapture&) = delete;
    DLLLOCAL QoreDerivedTypeCapture& operator=(const QoreDerivedTypeCapture&) = delete;

    //! Adds the base declarations of the captured types to \a owners
    DLLLOCAL void getBaseOwners(std::vector<QoreTypeOwner*>& owners) const;

    //! Captures \a ti, a mortal derived type
    DLLLOCAL void add(const QoreTypeInfo* ti) {
        set.add(ti);
    }

    //! Releases \a ti if it is captured; never throws
    DLLLOCAL void remove(const QoreTypeInfo* ti) {
        set.remove(ti);
    }

private:
    QoreTypeRefSet set;
    QoreDerivedTypeCapture* prev;
};

class QoreBaseTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreBaseTypeInfo(const char* name, qore_type_t t)
            : QoreTypeInfo(name, q_accept_vec_t {{t, nullptr, true}}, q_return_vec_t {{t, true}}) {
    }

protected:
    DLLLOCAL QoreBaseTypeInfo(const char* name, q_accept_vec_t&& a_vec, q_return_vec_t&& r_vec)
            : QoreTypeInfo(name, std::move(a_vec), std::move(r_vec)) {
    }
};

class QoreBaseOrNothingTypeInfo : public QoreBaseTypeInfo {
public:
    DLLLOCAL QoreBaseOrNothingTypeInfo(const char* name, qore_type_t t) : QoreBaseTypeInfo(name, q_accept_vec_t {
            {t, nullptr},
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
        },
        q_return_vec_t {{t}, {NT_NOTHING}}) {
    }

protected:
    DLLLOCAL QoreBaseOrNothingTypeInfo(const char* name, q_accept_vec_t&& a_vec, q_return_vec_t&& r_vec)
            : QoreBaseTypeInfo(name, std::move(a_vec), std::move(r_vec)) {
    }
};

class QoreBaseConvertTypeInfo : public QoreBaseTypeInfo {
public:
    DLLLOCAL QoreBaseConvertTypeInfo(const char* name, qore_type_t qt) : QoreBaseTypeInfo(name, qt) {
    }

protected:
    DLLLOCAL QoreBaseConvertTypeInfo(const char* name, q_accept_vec_t&& a_vec, q_return_vec_t&& r_vec)
            : QoreBaseTypeInfo(name, std::move(a_vec), std::move(r_vec)) {
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return true;
    }
};

class QoreBaseOrNothingConvertTypeInfo : public QoreBaseOrNothingTypeInfo {
public:
    DLLLOCAL QoreBaseOrNothingConvertTypeInfo(const char* name, qore_type_t qt) : QoreBaseOrNothingTypeInfo(name, qt) {
    }

protected:
    DLLLOCAL QoreBaseOrNothingConvertTypeInfo(const char* name, q_accept_vec_t&& a_vec, q_return_vec_t&& r_vec)
            : QoreBaseOrNothingTypeInfo(name, std::move(a_vec), std::move(r_vec)) {
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return true;
    }
};

class QoreBaseNoConvertTypeInfo : public QoreBaseTypeInfo {
public:
    DLLLOCAL QoreBaseNoConvertTypeInfo(const char* name, qore_type_t qt) : QoreBaseTypeInfo(name, qt) {
    }

protected:
    DLLLOCAL QoreBaseNoConvertTypeInfo(const char* name, q_accept_vec_t&& a_vec, q_return_vec_t&& r_vec)
            : QoreBaseTypeInfo(name, std::move(a_vec), std::move(r_vec)) {
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }
};

class QoreObjectTypeInfo : public QoreBaseTypeInfo {
public:
    DLLLOCAL QoreObjectTypeInfo() : QoreBaseTypeInfo("object", NT_OBJECT) {
    }

protected:
    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }
};

class QoreBaseOrNothingNoConvertTypeInfo : public QoreBaseOrNothingTypeInfo {
public:
    DLLLOCAL QoreBaseOrNothingNoConvertTypeInfo(const char* name, qore_type_t qt) : QoreBaseOrNothingTypeInfo(name, qt) {
    }

protected:
    DLLLOCAL QoreBaseOrNothingNoConvertTypeInfo(const char* name, q_accept_vec_t&& a_vec, q_return_vec_t&& r_vec)
            : QoreBaseOrNothingTypeInfo(name, std::move(a_vec), std::move(r_vec)) {
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }
};

class QoreBigIntTypeInfo : public QoreBaseConvertTypeInfo {
public:
    DLLLOCAL QoreBigIntTypeInfo() : QoreBaseConvertTypeInfo("int", NT_INT) {
    }

protected:
    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return 0LL;
    }
};

class QoreBigIntOrNothingTypeInfo : public QoreBaseOrNothingConvertTypeInfo {
public:
    DLLLOCAL QoreBigIntOrNothingTypeInfo() : QoreBaseOrNothingConvertTypeInfo("*int", NT_INT) {
    }

protected:
    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }
};

class QoreStringTypeInfo : public QoreBaseConvertTypeInfo {
public:
    DLLLOCAL QoreStringTypeInfo() : QoreBaseConvertTypeInfo("string", q_accept_vec_t {
            {NT_STRING, nullptr, true},
            {NT_CHAR, [] (QoreValue& n, ExceptionSink* xsink) {
                QoreStringNode* str = QoreValue::makeCharString(n.getChar(), QCS_UTF8, xsink);
                if (!xsink || !*xsink) {
                    discard(n.assign(str), xsink);
                }
            }},
        }, q_return_vec_t {{NT_STRING, true}}) {
    }

protected:
    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return NullString->refSelf();
    }
};

class QoreStringOrNothingTypeInfo : public QoreBaseOrNothingConvertTypeInfo {
public:
   DLLLOCAL QoreStringOrNothingTypeInfo() : QoreBaseOrNothingConvertTypeInfo("*string", q_accept_vec_t {
            {NT_STRING, nullptr},
            {NT_CHAR, [] (QoreValue& n, ExceptionSink* xsink) {
                QoreStringNode* str = QoreValue::makeCharString(n.getChar(), QCS_UTF8, xsink);
                if (!xsink || !*xsink) {
                    discard(n.assign(str), xsink);
                }
            }},
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
        }, q_return_vec_t {{NT_STRING}, {NT_NOTHING}}) {
   }

protected:
   // returns true if this type could contain an object or a closure
   DLLLOCAL virtual bool needsScanImpl() const {
      return false;
   }
};

class QoreBoolTypeInfo : public QoreBaseConvertTypeInfo {
public:
    DLLLOCAL QoreBoolTypeInfo() : QoreBaseConvertTypeInfo("bool", q_accept_vec_t {
            {NT_BOOLEAN, nullptr, true},
            {NT_CHAR, [] (QoreValue& n, ExceptionSink* xsink) { discard(n.assign(true), xsink); }},
        }, q_return_vec_t {{NT_BOOLEAN, true}}) {
    }

protected:
    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return false;
    }
};

class QoreBoolOrNothingTypeInfo : public QoreBaseOrNothingConvertTypeInfo {
public:
    DLLLOCAL QoreBoolOrNothingTypeInfo() : QoreBaseOrNothingConvertTypeInfo("*bool", q_accept_vec_t {
            {NT_BOOLEAN, nullptr},
            {NT_CHAR, [] (QoreValue& n, ExceptionSink* xsink) { discard(n.assign(true), xsink); }},
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
        }, q_return_vec_t {{NT_BOOLEAN}, {NT_NOTHING}}) {
    }

protected:
    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }
};

class QoreCharTypeInfo : public QoreBaseConvertTypeInfo {
public:
    DLLLOCAL QoreCharTypeInfo() : QoreBaseConvertTypeInfo("char", NT_CHAR) {
    }

protected:
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return true;
    }

    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return QoreValue::makeChar(0);
    }
};

class QoreCharOrNothingTypeInfo : public QoreBaseOrNothingConvertTypeInfo {
public:
    DLLLOCAL QoreCharOrNothingTypeInfo() : QoreBaseOrNothingConvertTypeInfo("*char", NT_CHAR) {
    }

protected:
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return true;
    }

    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }
};

class QoreBinaryTypeInfo : public QoreBaseNoConvertTypeInfo {
public:
    DLLLOCAL QoreBinaryTypeInfo() : QoreBaseNoConvertTypeInfo("binary", NT_BINARY) {
    }

protected:
    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return new BinaryNode;
    }
};

class QoreBinaryOrNothingTypeInfo : public QoreBaseOrNothingNoConvertTypeInfo {
public:
    DLLLOCAL QoreBinaryOrNothingTypeInfo() : QoreBaseOrNothingNoConvertTypeInfo("*binary", NT_BINARY) {
    }

protected:
    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }
};

class QoreHexBinaryTypeInfo : public QoreBaseNoConvertTypeInfo {
public:
    DLLLOCAL QoreHexBinaryTypeInfo() : QoreBaseNoConvertTypeInfo("hexbinary", q_accept_vec_t {
            {NT_BINARY, nullptr, true},
            {NT_STRING, [] (QoreValue& n, ExceptionSink* xsink) {
                    QoreStringNodeValueHelper str(n);
                    discard(n.assign(str->parseHex(xsink)), xsink);
                }
            },
            }, q_return_vec_t {{NT_BINARY, true}}) {
    }

protected:
    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return new BinaryNode();
    }
};

class QoreHexBinaryOrNothingTypeInfo : public QoreBaseOrNothingNoConvertTypeInfo {
public:
    DLLLOCAL QoreHexBinaryOrNothingTypeInfo() : QoreBaseOrNothingNoConvertTypeInfo("*hexbinary", q_accept_vec_t {
            {NT_BINARY, nullptr, true},
            {NT_STRING, [] (QoreValue& n, ExceptionSink* xsink) {
                    QoreStringNodeValueHelper str(n);
                    discard(n.assign(str->parseHex(xsink)), xsink);
                }
            },
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
            }, q_return_vec_t {{NT_BINARY}, {NT_NOTHING}}) {
    }

protected:
    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }
};

class QoreBase64BinaryTypeInfo : public QoreBaseNoConvertTypeInfo {
public:
    DLLLOCAL QoreBase64BinaryTypeInfo() : QoreBaseNoConvertTypeInfo("base64binary", q_accept_vec_t {
            {NT_BINARY, nullptr, true},
            {NT_STRING, [] (QoreValue& n, ExceptionSink* xsink) {
                    QoreStringNodeValueHelper str(n);
                    discard(n.assign(str->parseBase64(xsink)), xsink);
                }
            },
            }, q_return_vec_t {{NT_BINARY, true}}) {
    }

protected:
    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return new BinaryNode();
    }
};

class QoreBase64BinaryOrNothingTypeInfo : public QoreBaseOrNothingNoConvertTypeInfo {
public:
    DLLLOCAL QoreBase64BinaryOrNothingTypeInfo() : QoreBaseOrNothingNoConvertTypeInfo("*base64binary", q_accept_vec_t {
            {NT_BINARY, nullptr, true},
            {NT_STRING, [] (QoreValue& n, ExceptionSink* xsink) {
                    QoreStringNodeValueHelper str(n);
                    discard(n.assign(str->parseBase64(xsink)), xsink);
                }
            },
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
            }, q_return_vec_t {{NT_BINARY}, {NT_NOTHING}}) {
    }

protected:
    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }
};

class QoreBase64UrlBinaryTypeInfo : public QoreBaseNoConvertTypeInfo {
public:
    DLLLOCAL QoreBase64UrlBinaryTypeInfo() : QoreBaseNoConvertTypeInfo("base64urlbinary", q_accept_vec_t {
            {NT_BINARY, nullptr, true},
            {NT_STRING, [] (QoreValue& n, ExceptionSink* xsink) {
                    QoreStringNodeValueHelper str(n);
                    discard(n.assign(str->parseBase64Url(xsink)), xsink);
                }
            },
            }, q_return_vec_t {{NT_BINARY, true}}) {
    }

protected:
    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return new BinaryNode();
    }
};

class QoreBase64UrlBinaryOrNothingTypeInfo : public QoreBaseOrNothingNoConvertTypeInfo {
public:
    DLLLOCAL QoreBase64UrlBinaryOrNothingTypeInfo() : QoreBaseOrNothingNoConvertTypeInfo("*base64urlbinary", q_accept_vec_t {
            {NT_BINARY, nullptr, true},
            {NT_STRING, [] (QoreValue& n, ExceptionSink* xsink) {
                    QoreStringNodeValueHelper str(n);
                    discard(n.assign(str->parseBase64Url(xsink)), xsink);
                }
            },
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
            }, q_return_vec_t {{NT_BINARY}, {NT_NOTHING}}) {
    }

protected:
    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }
};

class QoreObjectOrNothingTypeInfo : public QoreBaseOrNothingNoConvertTypeInfo {
public:
    DLLLOCAL QoreObjectOrNothingTypeInfo() : QoreBaseOrNothingNoConvertTypeInfo("*object", NT_OBJECT) {
    }
};

class QoreDateTypeInfo : public QoreBaseConvertTypeInfo {
public:
    DLLLOCAL QoreDateTypeInfo() : QoreBaseConvertTypeInfo("date", NT_DATE) {
    }

protected:
    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return ZeroDate->refSelf();
    }
};

class QoreDateOrNothingTypeInfo : public QoreBaseOrNothingConvertTypeInfo {
public:
    DLLLOCAL QoreDateOrNothingTypeInfo() : QoreBaseOrNothingConvertTypeInfo("*date", NT_DATE) {
    }

protected:
    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }
};

class QoreAbsoluteDateTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreAbsoluteDateTypeInfo() : QoreTypeInfo("date<absolute>", q_accept_vec_t {
            {NT_DATE, [] (QoreValue& n, ExceptionSink* xsink) { validate_date_variant(n, xsink, false, "date<absolute>"); }, true},
        }, q_return_vec_t {{NT_DATE, true}}) {
    }

protected:
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return true;
    }

    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }

    DLLLOCAL virtual bool validatesInputImpl() const {
        return true;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return ZeroDate->refSelf();
    }
};

class QoreAbsoluteDateOrNothingTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreAbsoluteDateOrNothingTypeInfo() : QoreTypeInfo("*date<absolute>", q_accept_vec_t {
            {NT_DATE, [] (QoreValue& n, ExceptionSink* xsink) { validate_date_variant(n, xsink, false, "date<absolute>"); }},
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
        }, q_return_vec_t {{NT_DATE}, {NT_NOTHING}}) {
    }

protected:
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return true;
    }

    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }

    DLLLOCAL virtual bool validatesInputImpl() const {
        return true;
    }
};

class QoreRelativeDateTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreRelativeDateTypeInfo() : QoreTypeInfo("date<relative>", q_accept_vec_t {
            {NT_DATE, [] (QoreValue& n, ExceptionSink* xsink) { validate_date_variant(n, xsink, true, "date<relative>"); }, true},
        }, q_return_vec_t {{NT_DATE, true}}) {
    }

protected:
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return true;
    }

    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }

    DLLLOCAL virtual bool validatesInputImpl() const {
        return true;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return new DateTimeNode(true);
    }
};

class QoreRelativeDateOrNothingTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreRelativeDateOrNothingTypeInfo() : QoreTypeInfo("*date<relative>", q_accept_vec_t {
            {NT_DATE, [] (QoreValue& n, ExceptionSink* xsink) { validate_date_variant(n, xsink, true, "date<relative>"); }},
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
        }, q_return_vec_t {{NT_DATE}, {NT_NOTHING}}) {
    }

protected:
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return true;
    }

    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }

    DLLLOCAL virtual bool validatesInputImpl() const {
        return true;
    }
};

DLLLOCAL void map_get_plain_hash(QoreValue&, ExceptionSink*);
DLLLOCAL void map_get_plain_hash_lvalue(QoreValue&, ExceptionSink*, LValueHelper*);

//! returns true if a list or hash assigned to or returned through \a ti loses its complex type
/** \c any and a plain \c auto! (not a subtype such as \c hash<auto!>) strip complex type information; \c auto keeps it
    (qore#6058, qore#6059)
*/
DLLLOCAL inline bool q_type_strips_complex_type(const QoreTypeInfo* ti) {
    return ti == anyTypeInfo || ti == autoNoNarrowTypeInfo;
}

//! returns true if \a ti is the plain type hash or list, to which the binding of a parameter copies a container with a
//! complex type (or a hashdecl) without it, at every level of nesting (map_get_plain_hash(), map_get_plain_list()); a
//! fast entry makes the same conversion in its prologue (qore#8015)
DLLLOCAL inline bool q_type_binds_plain_container(const QoreTypeInfo* ti) {
    return ti == hashTypeInfo || ti == listTypeInfo;
}

//! strips no-narrow (hash<auto!>/list<auto!>) container tags like LValueHelper::assign(); copies shared containers
DLLLOCAL QORE_INTERN_ALWAYS_INLINE void q_apply_no_narrow_container_type(const QoreTypeInfo* ti, QoreValue& val,
        ExceptionSink* xsink);
DLLLOCAL void q_apply_no_narrow_hash_type(QoreValue& val, ExceptionSink* xsink);
DLLLOCAL void q_apply_no_narrow_list_type(QoreValue& val, ExceptionSink* xsink);

class QoreHashTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreHashTypeInfo() : QoreTypeInfo("hash", q_accept_vec_t {
            {NT_HASH, map_get_plain_hash, true}},
        q_return_vec_t {{NT_HASH, true}}) {
    }

protected:
    DLLLOCAL QoreHashTypeInfo(const char* name, const q_accept_vec_t&& a_vec, const q_return_vec_t&& r_vec) :
        QoreTypeInfo(name, std::move(a_vec), std::move(r_vec)) {
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return emptyHash->hashRefSelf();
    }
};

class QoreEmptyHashTypeInfo : public QoreHashTypeInfo {
public:
    DLLLOCAL QoreEmptyHashTypeInfo() : QoreHashTypeInfo("hash", q_accept_vec_t {
            {NT_HASH, map_get_plain_hash, true},
        },
        q_return_vec_t {{QoreEmptyHashTypeSpec(), true}}) {
    }
};

class QoreHashOrNothingTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreHashOrNothingTypeInfo() : QoreTypeInfo("*hash", q_accept_vec_t {
            {NT_HASH, map_get_plain_hash},
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
        },
        q_return_vec_t {{NT_HASH}, {NT_NOTHING}}) {
    }

protected:
    DLLLOCAL QoreHashOrNothingTypeInfo(const char* name, const q_accept_vec_t&& a_vec, const q_return_vec_t&& r_vec) :
        QoreTypeInfo(name, std::move(a_vec), std::move(r_vec)) {
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }
};

DLLLOCAL void map_get_plain_list(QoreValue&, ExceptionSink*);
DLLLOCAL void map_get_plain_list_lvalue(QoreValue&, ExceptionSink*, LValueHelper*);

class QoreListTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreListTypeInfo() : QoreTypeInfo("list",
        q_accept_vec_t {
            {NT_LIST, map_get_plain_list, true},
        },
        q_return_vec_t {{NT_LIST, true}}) {
    }

protected:
    DLLLOCAL QoreListTypeInfo(const char* name, const q_accept_vec_t&& a_vec, const q_return_vec_t&& r_vec) :
        QoreTypeInfo(name, std::move(a_vec), std::move(r_vec)) {
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return emptyList->listRefSelf();
    }
};

class QoreEmptyListTypeInfo : public QoreListTypeInfo {
public:
    DLLLOCAL QoreEmptyListTypeInfo() : QoreListTypeInfo("list", q_accept_vec_t {
            {NT_LIST, nullptr, true},
        },
        q_return_vec_t {{QoreEmptyListTypeSpec(), true}}) {
    }
};

class QoreListOrNothingTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreListOrNothingTypeInfo() : QoreTypeInfo("*list",
        q_accept_vec_t {
            {NT_LIST, map_get_plain_list},
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
        },
        q_return_vec_t {{NT_LIST}, {NT_NOTHING}}) {
    }

protected:
    DLLLOCAL QoreListOrNothingTypeInfo(const char* name, const q_accept_vec_t&& a_vec, const q_return_vec_t&& r_vec) :
        QoreTypeInfo(name, std::move(a_vec), std::move(r_vec)) {
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }
};

class QoreBufferTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreBufferTypeInfo() : QoreTypeInfo("buffer",
        q_accept_vec_t {
            {NT_BUFFER, nullptr, true},
        },
        q_return_vec_t {{NT_BUFFER, true}}) {
    }

protected:
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }
};

class QoreBufferOrNothingTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreBufferOrNothingTypeInfo() : QoreTypeInfo("*buffer",
        q_accept_vec_t {
            {NT_BUFFER, nullptr},
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
        },
        q_return_vec_t {{NT_BUFFER}, {NT_NOTHING}}) {
    }

protected:
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }
};

class QoreNothingTypeInfo : public QoreBaseNoConvertTypeInfo {
public:
    DLLLOCAL QoreNothingTypeInfo() : QoreBaseNoConvertTypeInfo("nothing", NT_NOTHING) {
    }
};

class QoreNullTypeInfo : public QoreBaseNoConvertTypeInfo {
public:
    DLLLOCAL QoreNullTypeInfo() : QoreBaseNoConvertTypeInfo("null", NT_NULL) {
    }

protected:
    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return &Null;
    }
};

class QoreNullOrNothingTypeInfo : public QoreBaseOrNothingNoConvertTypeInfo {
public:
    DLLLOCAL QoreNullOrNothingTypeInfo() : QoreBaseOrNothingNoConvertTypeInfo("*null", NT_NULL) {
    }

protected:
    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }
};

class QoreClosureTypeInfo : public QoreBaseNoConvertTypeInfo {
public:
    DLLLOCAL QoreClosureTypeInfo() : QoreBaseNoConvertTypeInfo("closure", NT_RUNTIME_CLOSURE) {
    }
};

class QoreClosureOrNothingTypeInfo : public QoreBaseOrNothingNoConvertTypeInfo {
public:
    DLLLOCAL QoreClosureOrNothingTypeInfo() : QoreBaseOrNothingNoConvertTypeInfo("*closure", NT_RUNTIME_CLOSURE) {
    }
};

class QoreCallReferenceTypeInfo : public QoreBaseNoConvertTypeInfo {
public:
    DLLLOCAL QoreCallReferenceTypeInfo() : QoreBaseNoConvertTypeInfo("callref", NT_FUNCREF) {
    }

protected:
    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }
};

class QoreCallReferenceOrNothingTypeInfo : public QoreBaseOrNothingNoConvertTypeInfo {
public:
    DLLLOCAL QoreCallReferenceOrNothingTypeInfo() : QoreBaseOrNothingNoConvertTypeInfo("*callref", NT_FUNCREF) {
    }

protected:
    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }
};

class QoreReferenceTypeInfo : public QoreBaseNoConvertTypeInfo {
public:
    DLLLOCAL QoreReferenceTypeInfo() : QoreBaseNoConvertTypeInfo("reference", NT_REFERENCE) {
    }

protected:
    // returns true if this type could contain an object or a closure
    /** a reference leads to the closure-bound variable that it refers to, which can hold a reference back (qore#7329):
        a variable of this type is not a leaf of the graph that the cycle collector walks
    */
    DLLLOCAL virtual bool needsScanImpl() const {
        return true;
    }
};

class QoreReferenceOrNothingTypeInfo : public QoreBaseOrNothingNoConvertTypeInfo {
public:
    DLLLOCAL QoreReferenceOrNothingTypeInfo() : QoreBaseOrNothingNoConvertTypeInfo("*reference", NT_REFERENCE) {
    }

protected:
    // returns true if this type could contain an object or a closure
    // (a reference leads to the closure-bound variable that it refers to, see QoreReferenceTypeInfo)
    DLLLOCAL virtual bool needsScanImpl() const {
        return true;
    }
};

class QoreNumberTypeInfo : public QoreBaseTypeInfo {
public:
    DLLLOCAL QoreNumberTypeInfo() : QoreBaseTypeInfo("number", q_accept_vec_t {
            {NT_NUMBER, nullptr, true},
            {NT_FLOAT, [] (QoreValue& n, ExceptionSink* xsink) {
                discard(n.assign(new QoreNumberNode(n.getAsFloat())), xsink);
            }},
            {NT_INT, [] (QoreValue& n, ExceptionSink* xsink) {
                discard(n.assign(new QoreNumberNode(n.getAsBigInt())), xsink);
            }},
        },
        q_return_vec_t {{NT_NUMBER, true}}) {
    }

protected:
    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return true;
    }

    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return ZeroNumber->refSelf();
    }
};

class QoreNumberOrNothingTypeInfo : public QoreBaseTypeInfo {
public:
    DLLLOCAL QoreNumberOrNothingTypeInfo() :
        QoreBaseTypeInfo("*number", q_accept_vec_t {
            {NT_NUMBER, nullptr},
            {NT_FLOAT, [] (QoreValue& n, ExceptionSink* xsink) {
                    discard(n.assign(new QoreNumberNode(n.getAsFloat())), xsink);
                }
            },
            {NT_INT, [] (QoreValue& n, ExceptionSink* xsink) {
                    discard(n.assign(new QoreNumberNode(n.getAsBigInt())), xsink);
                }
            },
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) {
                    n.assignNothing();
                }
            },
        }, q_return_vec_t {{NT_NUMBER}, {NT_NOTHING}}) {
    }

protected:
    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return true;
    }

    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }
};

class QoreFloatTypeInfo : public QoreBaseTypeInfo {
public:
    DLLLOCAL QoreFloatTypeInfo() : QoreBaseTypeInfo("float", q_accept_vec_t {
            {NT_FLOAT, nullptr, true},
            {NT_INT, [] (QoreValue& n, ExceptionSink* xsink) {
                    discard(n.assign((double)n.getAsBigInt()), xsink);
                }
            },
        }, q_return_vec_t {{NT_FLOAT, true}}) {
    }

protected:
    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return true;
    }

    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return 0.0;
    }
};

class QoreFloatOrNothingTypeInfo : public QoreBaseTypeInfo {
public:
    DLLLOCAL QoreFloatOrNothingTypeInfo() : QoreBaseTypeInfo("*float", q_accept_vec_t {
            {NT_FLOAT, nullptr},
            {NT_INT, [] (QoreValue& n, ExceptionSink* xsink) {
                    discard(n.assign((double)n.getAsBigInt()), xsink);
                }
            },
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) {
                    n.assignNothing();
                }
            },
        }, q_return_vec_t {{NT_FLOAT}, {NT_NOTHING}}) {
    }

protected:
    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return true;
    }

    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }
};

class QoreCodeTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreCodeTypeInfo() : QoreTypeInfo("code", q_accept_vec_t {
            {NT_RUNTIME_CLOSURE, nullptr},
            {NT_FUNCREF, nullptr},
        }, q_return_vec_t {{NT_RUNTIME_CLOSURE}, {NT_FUNCREF}}) {
    }

protected:
    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return true;
    }
};

class QoreCodeOrNothingTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreCodeOrNothingTypeInfo() : QoreTypeInfo("*code", q_accept_vec_t {
            {NT_RUNTIME_CLOSURE, nullptr},
            {NT_FUNCREF, nullptr},
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
        }, q_return_vec_t {{NT_RUNTIME_CLOSURE}, {NT_FUNCREF}, {NT_NOTHING}}) {
    }

protected:
    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return true;
    }
};

class QoreDataTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreDataTypeInfo() : QoreTypeInfo("data", q_accept_vec_t {
            {NT_STRING, nullptr},
            {NT_BINARY, nullptr},
        }, q_return_vec_t {{NT_STRING}, {NT_BINARY}}) {
    }

protected:
    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return true;
    }

    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }
};

class QoreDataOrNothingTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreDataOrNothingTypeInfo() : QoreTypeInfo("*data", q_accept_vec_t {
            {NT_STRING, nullptr},
            {NT_BINARY, nullptr},
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
        }, q_return_vec_t {{NT_STRING}, {NT_BINARY}, {NT_NOTHING}}) {
    }

protected:
    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return true;
    }

    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }
};

class QoreSoftBigIntTypeInfo : public QoreTypeInfo {
public:
   DLLLOCAL QoreSoftBigIntTypeInfo() : QoreTypeInfo("softint", q_accept_vec_t {
         {NT_INT, nullptr, true},
         {NT_FLOAT, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsBigInt()), xsink);
            }
         },
         {NT_STRING, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsBigInt()), xsink);
            }
         },
         {NT_DATE, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsBigInt()), xsink);
            }
         },
         {NT_BOOLEAN, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsBigInt()), xsink);
            }
         },
         {NT_CHAR, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsBigInt()), xsink);
            }
         },
         {NT_NUMBER, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsBigInt()), xsink);
            }
         },
      }, q_return_vec_t {{NT_INT, true}}) {
   }

protected:
   // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
   DLLLOCAL virtual bool canConvertToScalarImpl() const {
      return true;
   }

   // returns true if this type could contain an object or a closure
   DLLLOCAL virtual bool needsScanImpl() const {
      return false;
   }

   DLLLOCAL virtual bool hasDefaultValueImpl() const {
      return true;
   }

   DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
      return 0ll;
   }

   // SQL NULL is accepted as the zero or empty value with %broken-soft-types
   DLLLOCAL virtual bool brokenSoftNullImpl() const {
      return true;
   }
};

class QoreSoftBigIntOrNothingTypeInfo : public QoreTypeInfo {
public:
   DLLLOCAL QoreSoftBigIntOrNothingTypeInfo() : QoreTypeInfo("*softint", q_accept_vec_t {
         {NT_INT, nullptr},
         {NT_FLOAT, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsBigInt()), xsink);
            }
         },
         {NT_STRING, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsBigInt()), xsink);
            }
         },
         {NT_DATE, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsBigInt()), xsink);
            }
         },
         {NT_BOOLEAN, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsBigInt()), xsink);
            }
         },
         {NT_CHAR, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsBigInt()), xsink);
            }
         },
         {NT_NUMBER, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsBigInt()), xsink);
            }
         },
         {NT_NOTHING, nullptr},
         {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
      }, q_return_vec_t {{NT_INT}, {NT_NOTHING}}) {
   }

protected:
   // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
   DLLLOCAL virtual bool canConvertToScalarImpl() const {
      return true;
   }

   // returns true if this type could contain an object or a closure
   DLLLOCAL virtual bool needsScanImpl() const {
      return false;
   }
};

class QoreSoftFloatTypeInfo : public QoreTypeInfo {
public:
   DLLLOCAL QoreSoftFloatTypeInfo() : QoreTypeInfo("softfloat", q_accept_vec_t {
         {NT_FLOAT, nullptr, true},
         {NT_INT, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsFloat()), xsink);
            }
         },
         {NT_STRING, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsFloat()), xsink);
            }
         },
         {NT_DATE, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsFloat()), xsink);
            }
         },
         {NT_BOOLEAN, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsFloat()), xsink);
            }
         },
         {NT_CHAR, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsFloat()), xsink);
            }
         },
         {NT_NUMBER, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsFloat()), xsink);
            }
         },
      }, q_return_vec_t {{NT_FLOAT, true}}) {
   }

protected:
   // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
   DLLLOCAL virtual bool canConvertToScalarImpl() const {
      return true;
   }

   // returns true if this type could contain an object or a closure
   DLLLOCAL virtual bool needsScanImpl() const {
      return false;
   }

   DLLLOCAL virtual bool hasDefaultValueImpl() const {
      return true;
   }

   DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
      return 0.0;
   }

   // SQL NULL is accepted as the zero or empty value with %broken-soft-types
   DLLLOCAL virtual bool brokenSoftNullImpl() const {
      return true;
   }
};

class QoreSoftFloatOrNothingTypeInfo : public QoreTypeInfo {
public:
   DLLLOCAL QoreSoftFloatOrNothingTypeInfo() : QoreTypeInfo("*softfloat", q_accept_vec_t {
         {NT_FLOAT, nullptr},
         {NT_INT, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsFloat()), xsink);
            }
         },
         {NT_STRING, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsFloat()), xsink);
            }
         },
         {NT_DATE, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsFloat()), xsink);
            }
         },
         {NT_BOOLEAN, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsFloat()), xsink);
            }
         },
         {NT_CHAR, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsFloat()), xsink);
            }
         },
         {NT_NUMBER, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(n.getAsFloat()), xsink);
            }
         },
         {NT_NOTHING, nullptr},
         {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
      }, q_return_vec_t {{NT_FLOAT}, {NT_NOTHING}}) {
   }

protected:
   // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
   DLLLOCAL virtual bool canConvertToScalarImpl() const {
      return true;
   }

   // returns true if this type could contain an object or a closure
   DLLLOCAL virtual bool needsScanImpl() const {
      return false;
   }
};

class QoreSoftNumberTypeInfo : public QoreTypeInfo {
public:
   DLLLOCAL QoreSoftNumberTypeInfo() : QoreTypeInfo("softnumber", q_accept_vec_t {
         {NT_NUMBER, nullptr, true},
         {NT_FLOAT, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(new QoreNumberNode(n.getAsFloat())), xsink);
            }
         },
         {NT_INT, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(new QoreNumberNode(n.getAsBigInt())), xsink);
            }
         },
         {NT_STRING, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(QoreNumberNode::toNumber(n)), xsink);
            }
         },
         {NT_DATE, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(new QoreNumberNode(n.getAsFloat())), xsink);
            }
         },
         {NT_BOOLEAN, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(new QoreNumberNode(n.getAsFloat())), xsink);
            }
         },
         {NT_CHAR, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(new QoreNumberNode(n.getAsBigInt())), xsink);
            }
         },
      }, q_return_vec_t {{NT_NUMBER, true}}) {
   }

protected:
   // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
   DLLLOCAL virtual bool canConvertToScalarImpl() const {
      return true;
   }

   // returns true if this type could contain an object or a closure
   DLLLOCAL virtual bool needsScanImpl() const {
      return false;
   }

   DLLLOCAL virtual bool hasDefaultValueImpl() const {
      return true;
   }

   DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
      return ZeroNumber->refSelf();
   }

   // SQL NULL is accepted as the zero or empty value with %broken-soft-types
   DLLLOCAL virtual bool brokenSoftNullImpl() const {
      return true;
   }
};

class QoreSoftNumberOrNothingTypeInfo : public QoreTypeInfo {
public:
   DLLLOCAL QoreSoftNumberOrNothingTypeInfo() : QoreTypeInfo("*softnumber", q_accept_vec_t {
         {NT_NUMBER, nullptr},
         {NT_FLOAT, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(new QoreNumberNode(n.getAsFloat())), xsink);
            }
         },
         {NT_INT, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(new QoreNumberNode(n.getAsBigInt())), xsink);
            }
         },
         {NT_STRING, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(QoreNumberNode::toNumber(n)), xsink);
            }
         },
         {NT_DATE, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(new QoreNumberNode(n.getAsFloat())), xsink);
            }
         },
         {NT_BOOLEAN, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(new QoreNumberNode(n.getAsFloat())), xsink);
            }
         },
         {NT_CHAR, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(new QoreNumberNode(n.getAsBigInt())), xsink);
            }
         },
         {NT_NOTHING, nullptr},
         {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
      }, q_return_vec_t {{NT_NUMBER}, {NT_NOTHING}}) {
   }

protected:
   // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
   DLLLOCAL virtual bool canConvertToScalarImpl() const {
      return true;
   }

   // returns true if this type could contain an object or a closure
   DLLLOCAL virtual bool needsScanImpl() const {
      return false;
   }
};

class QoreSoftBinaryTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreSoftBinaryTypeInfo() : QoreTypeInfo("softbinary",
        q_accept_vec_t {
            {NT_BINARY, nullptr, true},
            {NT_STRING,
                [] (QoreValue& n, ExceptionSink* xsink) {
                    QoreStringValueHelper str(n);
                    SimpleRefHolder<BinaryNode> bn(new BinaryNode);
                    bn->append((const void*)str->c_str(), str->size());
                    discard(n.assign(bn.release()), xsink);
                }
            },
        }, q_return_vec_t {{NT_BINARY, true}}) {
    }

protected:
    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return new BinaryNode();
    }

   // SQL NULL is accepted as the zero or empty value with %broken-soft-types
   DLLLOCAL virtual bool brokenSoftNullImpl() const {
      return true;
   }
};

class QoreSoftBinaryOrNothingTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreSoftBinaryOrNothingTypeInfo() : QoreTypeInfo("*softbinary",
        q_accept_vec_t {
            {NT_BINARY, nullptr, true},
            {NT_STRING,
                [] (QoreValue& n, ExceptionSink* xsink) {
                    QoreStringValueHelper str(n);
                    SimpleRefHolder<BinaryNode> bn(new BinaryNode);
                    bn->append((const void*)str->c_str(), str->size());
                    discard(n.assign(bn.release()), xsink);
                }
            },
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
        }, q_return_vec_t {{NT_BINARY}, {NT_NOTHING}}) {
    }

protected:
    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }
};

class QoreSoftBoolTypeInfo : public QoreTypeInfo {
public:
   DLLLOCAL QoreSoftBoolTypeInfo() : QoreTypeInfo("softbool", q_accept_vec_t {
         {NT_BOOLEAN, nullptr, true},
         {NT_FLOAT, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(LexicalSemanticPolicy::getAsBoolDefault(n)), xsink);
            }, false, qore_lexical_soft_bool_filter},
         {NT_INT, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(LexicalSemanticPolicy::getAsBoolDefault(n)), xsink);
            }, false, qore_lexical_soft_bool_filter},
         {NT_STRING, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(LexicalSemanticPolicy::getAsBoolDefault(n)), xsink);
            }, false, qore_lexical_soft_bool_filter},
         {NT_CHAR, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(LexicalSemanticPolicy::getAsBoolDefault(n)), xsink);
            }, false, qore_lexical_soft_bool_filter},
         {NT_DATE, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(LexicalSemanticPolicy::getAsBoolDefault(n)), xsink);
            }, false, qore_lexical_soft_bool_filter},
         {NT_NUMBER, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(LexicalSemanticPolicy::getAsBoolDefault(n)), xsink);
            }, false, qore_lexical_soft_bool_filter},
      }, q_return_vec_t {{NT_BOOLEAN, true}}) {
   }

protected:
   // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
   DLLLOCAL virtual bool canConvertToScalarImpl() const {
      return true;
   }

   // returns true if this type could contain an object or a closure
   DLLLOCAL virtual bool needsScanImpl() const {
      return false;
   }

   DLLLOCAL virtual bool hasDefaultValueImpl() const {
      return true;
   }

   DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
      return false;
   }

   // SQL NULL is accepted as the zero or empty value with %broken-soft-types
   DLLLOCAL virtual bool brokenSoftNullImpl() const {
      return true;
   }
};

class QoreSoftBoolOrNothingTypeInfo : public QoreTypeInfo {
public:
   DLLLOCAL QoreSoftBoolOrNothingTypeInfo() : QoreTypeInfo("*softbool", q_accept_vec_t {
         {NT_BOOLEAN, nullptr},
         {NT_FLOAT, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(LexicalSemanticPolicy::getAsBoolDefault(n)), xsink);
            }, false, qore_lexical_soft_bool_filter},
         {NT_INT, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(LexicalSemanticPolicy::getAsBoolDefault(n)), xsink);
            }, false, qore_lexical_soft_bool_filter},
         {NT_STRING, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(LexicalSemanticPolicy::getAsBoolDefault(n)), xsink);
            }, false, qore_lexical_soft_bool_filter},
         {NT_CHAR, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(LexicalSemanticPolicy::getAsBoolDefault(n)), xsink);
            }, false, qore_lexical_soft_bool_filter},
         {NT_DATE, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(LexicalSemanticPolicy::getAsBoolDefault(n)), xsink);
            }, false, qore_lexical_soft_bool_filter},
         {NT_NUMBER, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(LexicalSemanticPolicy::getAsBoolDefault(n)), xsink);
            }, false, qore_lexical_soft_bool_filter},
         {NT_NOTHING, nullptr},
         {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
      }, q_return_vec_t {{NT_BOOLEAN}, {NT_NOTHING}}) {
   }

protected:
   // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
   DLLLOCAL virtual bool canConvertToScalarImpl() const {
      return true;
   }

   // returns true if this type could contain an object or a closure
   DLLLOCAL virtual bool needsScanImpl() const {
      return false;
   }
};

class QoreSoftCharTypeInfo : public QoreTypeInfo {
public:
   DLLLOCAL QoreSoftCharTypeInfo() : QoreTypeInfo("softchar", q_accept_vec_t {
         {NT_CHAR, nullptr, true},
         {NT_INT, [] (QoreValue& n, ExceptionSink* xsink) {
               int64 i = n.getAsBigInt();
               if (i < 0 || i > 0x10FFFF || !QoreValue::isValidCharCodepoint(static_cast<unsigned>(i))) {
                  if (xsink) {
                     xsink->raiseException("INVALID-CHAR-CONVERSION",
                        "integer value " QLLD " cannot be converted to char; valid codepoints are 0..0x10FFFF", i);
                  }
                  return;
               }
               n.setChar(static_cast<unsigned>(i));
            }
         },
         {NT_STRING, [] (QoreValue& n, ExceptionSink* xsink) {
               QoreValue ch;
               {
                  QoreStringValueHelper str(n);
                  ch = QoreValue::makeCharFromString(**str, xsink);
               }
               discard(n.assign(ch), xsink);
            }
         },
      }, q_return_vec_t {{NT_CHAR, true}}) {
   }

protected:
   DLLLOCAL virtual bool canConvertToScalarImpl() const {
      return true;
   }

   DLLLOCAL virtual bool needsScanImpl() const {
      return false;
   }

   DLLLOCAL virtual bool hasDefaultValueImpl() const {
      return true;
   }

   DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
      return QoreValue::makeChar(0);
   }
};

class QoreSoftCharOrNothingTypeInfo : public QoreTypeInfo {
public:
   DLLLOCAL QoreSoftCharOrNothingTypeInfo() : QoreTypeInfo("*softchar", q_accept_vec_t {
         {NT_CHAR, nullptr},
         {NT_INT, [] (QoreValue& n, ExceptionSink* xsink) {
               int64 i = n.getAsBigInt();
               if (i < 0 || i > 0x10FFFF || !QoreValue::isValidCharCodepoint(static_cast<unsigned>(i))) {
                  if (xsink) {
                     xsink->raiseException("INVALID-CHAR-CONVERSION",
                        "integer value " QLLD " cannot be converted to char; valid codepoints are 0..0x10FFFF", i);
                  }
                  return;
               }
               n.setChar(static_cast<unsigned>(i));
            }
         },
         {NT_STRING, [] (QoreValue& n, ExceptionSink* xsink) {
               QoreValue ch;
               {
                  QoreStringValueHelper str(n);
                  ch = QoreValue::makeCharFromString(**str, xsink);
               }
               discard(n.assign(ch), xsink);
            }
         },
         {NT_NOTHING, nullptr},
         {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
      }, q_return_vec_t {{NT_CHAR}, {NT_NOTHING}}) {
   }

protected:
   DLLLOCAL virtual bool canConvertToScalarImpl() const {
      return true;
   }

   DLLLOCAL virtual bool needsScanImpl() const {
      return false;
   }
};

class QoreSoftStringTypeInfo : public QoreTypeInfo {
public:
   DLLLOCAL QoreSoftStringTypeInfo() : QoreTypeInfo("softstring", q_accept_vec_t {
         {NT_STRING, nullptr, true},
         {NT_BOOLEAN, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(new QoreStringNodeMaker(QLLD, n.getAsBigInt())), xsink);
            }
         },
         {NT_FLOAT, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(q_float_to_string_node(n.getAsFloat())), xsink);
            }
         },
         {NT_INT, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(new QoreStringNodeMaker(QLLD, n.getAsBigInt())), xsink);
            }
         },
         {NT_CHAR, [] (QoreValue& n, ExceptionSink* xsink) {
               QoreStringNode* str = QoreValue::makeCharString(n.getChar(), QCS_UTF8, xsink);
               if (!xsink || !*xsink) {
                  discard(n.assign(str), xsink);
               }
            }
         },
         {NT_DATE, [] (QoreValue& n, ExceptionSink* xsink) {
               QoreStringNodeValueHelper str(n.getInternalNode());
               discard(n.assign(str.getReferencedValue()), xsink);
            }
         },
         {NT_NUMBER, [] (QoreValue& n, ExceptionSink* xsink) {
               QoreStringNodeValueHelper str(n.getInternalNode());
               discard(n.assign(str.getReferencedValue()), xsink);
            }
         },
      }, q_return_vec_t {{NT_STRING, true}}) {
   }

protected:
   // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
   DLLLOCAL virtual bool canConvertToScalarImpl() const {
      return true;
   }

   // returns true if this type could contain an object or a closure
   DLLLOCAL virtual bool needsScanImpl() const {
      return false;
   }

   DLLLOCAL virtual bool hasDefaultValueImpl() const {
      return true;
   }

   DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
      return NullString->refSelf();
   }

   // SQL NULL is accepted as the zero or empty value with %broken-soft-types
   DLLLOCAL virtual bool brokenSoftNullImpl() const {
      return true;
   }
};

class QoreSoftStringOrNothingTypeInfo : public QoreTypeInfo {
public:
   DLLLOCAL QoreSoftStringOrNothingTypeInfo() : QoreTypeInfo("*softstring", q_accept_vec_t {
         {NT_STRING, nullptr},
         {NT_BOOLEAN, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(new QoreStringNodeMaker(QLLD, n.getAsBigInt())), xsink);
            }
         },
         {NT_FLOAT, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(q_float_to_string_node(n.getAsFloat())), xsink);
            }
         },
         {NT_INT, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(new QoreStringNodeMaker(QLLD, n.getAsBigInt())), xsink);
            }
         },
         {NT_CHAR, [] (QoreValue& n, ExceptionSink* xsink) {
               QoreStringNode* str = QoreValue::makeCharString(n.getChar(), QCS_UTF8, xsink);
               if (!xsink || !*xsink) {
                  discard(n.assign(str), xsink);
               }
            }
         },
         {NT_DATE, [] (QoreValue& n, ExceptionSink* xsink) {
               QoreStringNodeValueHelper str(n.getInternalNode());
               discard(n.assign(str.getReferencedValue()), xsink);
            }
         },
         {NT_NUMBER, [] (QoreValue& n, ExceptionSink* xsink) {
               QoreStringNodeValueHelper str(n.getInternalNode());
               discard(n.assign(str.getReferencedValue()), xsink);
            }
         },
         {NT_NOTHING, nullptr},
         {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
      }, q_return_vec_t {{NT_STRING}, {NT_NOTHING}}) {
   }

protected:
   // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
   DLLLOCAL virtual bool canConvertToScalarImpl() const {
      return true;
   }

   // returns true if this type could contain an object or a closure
   DLLLOCAL virtual bool needsScanImpl() const {
      return false;
   }
};

class QoreSoftDateTypeInfo : public QoreTypeInfo {
public:
   DLLLOCAL QoreSoftDateTypeInfo() : QoreTypeInfo("softdate", q_accept_vec_t {
         {NT_DATE, nullptr, true},
         {NT_STRING, [] (QoreValue& n, ExceptionSink* xsink) {
               // a short string is not a node; the helper provides one
               DateTimeNode* d;
               {
                  QoreStringNodeValueHelper str(n);
                  DateTimeNodeValueHelper dt(*str);
                  d = dt.getReferencedValue();
               }
               discard(n.assign(d), xsink);
            }
         },
         {NT_BOOLEAN, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(new DateTimeNode(n.getAsBigInt())), xsink);
            }
         },
         {NT_FLOAT, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(new DateTimeNode(n.getAsBigInt())), xsink);
            }
         },
         {NT_INT, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(new DateTimeNode(n.getAsBigInt())), xsink);
            }
         },
         {NT_NUMBER, [] (QoreValue& n, ExceptionSink* xsink) {
               DateTimeNodeValueHelper dt(n.getInternalNode());
               discard(n.assign(dt.getReferencedValue()), xsink);
            }
         },
      }, q_return_vec_t {{NT_DATE, true}}) {
   }

protected:
   // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
   DLLLOCAL virtual bool canConvertToScalarImpl() const {
      return true;
   }

   // returns true if this type could contain an object or a closure
   DLLLOCAL virtual bool needsScanImpl() const {
      return false;
   }

   DLLLOCAL virtual bool hasDefaultValueImpl() const {
      return true;
   }

   DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
      return ZeroDate->refSelf();
   }

   // SQL NULL is accepted as the zero or empty value with %broken-soft-types
   DLLLOCAL virtual bool brokenSoftNullImpl() const {
      return true;
   }
};

class QoreSoftDateOrNothingTypeInfo : public QoreTypeInfo {
public:
   DLLLOCAL QoreSoftDateOrNothingTypeInfo() : QoreTypeInfo("*softdate", q_accept_vec_t {
         {NT_DATE, nullptr},
         {NT_STRING, [] (QoreValue& n, ExceptionSink* xsink) {
               // a short string is not a node; the helper provides one
               DateTimeNode* d;
               {
                  QoreStringNodeValueHelper str(n);
                  DateTimeNodeValueHelper dt(*str);
                  d = dt.getReferencedValue();
               }
               discard(n.assign(d), xsink);
            }
         },
         {NT_BOOLEAN, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(new DateTimeNode(n.getAsBigInt())), xsink);
            }
         },
         {NT_FLOAT, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(new DateTimeNode(n.getAsBigInt())), xsink);
            }
         },
         {NT_INT, [] (QoreValue& n, ExceptionSink* xsink) {
               discard(n.assign(new DateTimeNode(n.getAsBigInt())), xsink);
            }
         },
         {NT_NUMBER, [] (QoreValue& n, ExceptionSink* xsink) {
               DateTimeNodeValueHelper dt(n.getInternalNode());
               discard(n.assign(dt.getReferencedValue()), xsink);
            }
         },
         {NT_NOTHING, nullptr},
         {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
      }, q_return_vec_t {{NT_DATE}, {NT_NOTHING}}) {
   }

protected:
   // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
   DLLLOCAL virtual bool canConvertToScalarImpl() const {
      return true;
   }

   // returns true if this type could contain an object or a closure
   DLLLOCAL virtual bool needsScanImpl() const {
      return false;
   }
};

class QoreSoftListTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreSoftListTypeInfo() : QoreTypeInfo("softlist", q_accept_vec_t {
            {NT_LIST, map_get_plain_list, true},
            {NT_NOTHING, [] (QoreValue& n, ExceptionSink*) {
                    QoreListNode* l = new QoreListNode;
                    n.assign(l);
                }
            },
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) {
                    // Treat NULL like NOTHING: convert to empty list
                    QoreListNode* l = new QoreListNode;
                    n.assign(l);
                }
            },
            {NT_ALL, [] (QoreValue& n, ExceptionSink*) {
                    ReferenceHolder<QoreListNode> l(new QoreListNode, nullptr);
                    // the list owns the value: it is taken from n without being released, as assign() would release an
                    // enum value (qore#6355), and the list releases it if its storage cannot be allocated (qore#8772)
                    l->push(std::exchange(n, QoreValue()), nullptr);
                    n = QoreValue(l.release());
                }
            },
        }, q_return_vec_t {{NT_LIST, true}}) {
    }

protected:
    DLLLOCAL QoreSoftListTypeInfo(const char* name, const q_accept_vec_t&& a_vec, const q_return_vec_t&& r_vec) : QoreTypeInfo(name, std::move(a_vec), std::move(r_vec)) {
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return true;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return emptyList->listRefSelf();
    }
};

class QoreSoftListOrNothingTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreSoftListOrNothingTypeInfo() : QoreTypeInfo("*softlist", q_accept_vec_t {
            {NT_LIST, map_get_plain_list},
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
            {NT_ALL, [] (QoreValue& n, ExceptionSink*) {
                    ReferenceHolder<QoreListNode> l(new QoreListNode, nullptr);
                    // the list owns the value: it is taken from n without being released, as assign() would release an
                    // enum value (qore#6355), and the list releases it if its storage cannot be allocated (qore#8772)
                    l->push(std::exchange(n, QoreValue()), nullptr);
                    n = QoreValue(l.release());
                }
            },
        }, q_return_vec_t {{NT_LIST}, {NT_NOTHING}}) {
    }

protected:
    DLLLOCAL QoreSoftListOrNothingTypeInfo(const char* name, const q_accept_vec_t&& a_vec, const q_return_vec_t&& r_vec) : QoreTypeInfo(name, std::move(a_vec), std::move(r_vec)) {
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return true;
    }
};

class QoreSoftAutoListTypeInfo : public QoreComplexSoftListTypeInfo {
public:
    DLLLOCAL QoreSoftAutoListTypeInfo() : QoreComplexSoftListTypeInfo(q_accept_vec_t {
            {QoreComplexSoftListTypeSpec(autoTypeInfo), [] (QoreValue& n, ExceptionSink*) {
                    switch (n.getType()) {
                        case NT_LIST:
                            break;
                        case NT_NOTHING:
                        case NT_NULL: {
                            QoreListNode* l = new QoreListNode(autoTypeInfo);
                            n.assign(l);
                            break;
                        }
                        default: {
                            ReferenceHolder<QoreListNode> l(new QoreListNode(autoTypeInfo), nullptr);
                            // the list owns the value: it is taken from n without being released, as assign()
                            // would release an enum value (qore#6355), and the list releases it if its storage
                            // cannot be allocated (qore#8772)
                            l->push(std::exchange(n, QoreValue()), nullptr);
                            n = QoreValue(l.release());
                            break;
                        }
                    }
                },
                true
            },
            {NT_NOTHING, [] (QoreValue& n, ExceptionSink*) {
                    QoreListNode* l = new QoreListNode(autoTypeInfo);
                    n.assign(l);
                }
            },
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) {
                    // Treat NULL like NOTHING: convert to empty list
                    QoreListNode* l = new QoreListNode(autoTypeInfo);
                    n.assign(l);
                }
            },
            {NT_ALL, [] (QoreValue& n, ExceptionSink*) {
                    ReferenceHolder<QoreListNode> l(new QoreListNode(autoTypeInfo), nullptr);
                    // the list owns the value: it is taken from n without being released, as assign() would release an
                    // enum value (qore#6355), and the list releases it if its storage cannot be allocated (qore#8772)
                    l->push(std::exchange(n, QoreValue()), nullptr);
                    n = QoreValue(l.release());
                }
            },
        }, q_return_vec_t {{QoreComplexSoftListTypeSpec(autoTypeInfo), true}}, QoreString("softlist<auto>")) {
        pname = tname;
   }
};

class QoreSoftAutoListOrNothingTypeInfo : public QoreComplexSoftListTypeInfo {
public:
    DLLLOCAL QoreSoftAutoListOrNothingTypeInfo() : QoreComplexSoftListTypeInfo(q_accept_vec_t {
            {QoreComplexSoftListTypeSpec(autoTypeInfo), [] (QoreValue& n, ExceptionSink*) {
                    switch (n.getType()) {
                        case NT_NOTHING:
                            break;
                        case NT_NULL:
                            n.assignNothing();
                            break;
                        case NT_LIST:
                            break;
                        default: {
                            ReferenceHolder<QoreListNode> l(new QoreListNode(autoTypeInfo), nullptr);
                            // the list owns the value: it is taken from n without being released, as assign()
                            // would release an enum value (qore#6355), and the list releases it if its storage
                            // cannot be allocated (qore#8772)
                            l->push(std::exchange(n, QoreValue()), nullptr);
                            n = QoreValue(l.release());
                            break;
                        }
                    }
                }
            },
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) { n.assignNothing(); }},
            {NT_ALL, [] (QoreValue& n, ExceptionSink*) {
                    ReferenceHolder<QoreListNode> l(new QoreListNode(autoTypeInfo), nullptr);
                    // the list owns the value: it is taken from n without being released, as assign() would release an
                    // enum value (qore#6355), and the list releases it if its storage cannot be allocated (qore#8772)
                    l->push(std::exchange(n, QoreValue()), nullptr);
                    n = QoreValue(l.release());
                }
            },
        }, q_return_vec_t {{QoreComplexSoftListTypeSpec(autoTypeInfo)}, {NT_NOTHING}}, QoreString("*softlist<auto>")) {
        pname = tname;
    }
};

class QoreTimeoutTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreTimeoutTypeInfo() : QoreTypeInfo("timeout", q_accept_vec_t {
            {NT_INT, nullptr},
            {NT_DATE, [] (QoreValue& n, ExceptionSink* xsink) {
                    int64 ms = n.get<const DateTimeNode>()->getRelativeMilliseconds();
                    discard(n.assign(ms), xsink);
                }
            },
        }, q_return_vec_t {{NT_INT, true}}) {
    }

protected:
    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return true;
    }

    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return 0ll;
    }
};

class QoreTimeoutOrNothingTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreTimeoutOrNothingTypeInfo() : QoreTypeInfo("*timeout", q_accept_vec_t {
            {NT_INT, nullptr},
            {NT_DATE, [] (QoreValue& n, ExceptionSink* xsink) {
                    int64 ms = n.get<const DateTimeNode>()->getRelativeMilliseconds();
                    discard(n.assign(ms), xsink);
                }
            },
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink*) {
                    n.assignNothing();
                }
            },
        }, q_return_vec_t {{NT_INT}, {NT_NOTHING}}) {
    }

protected:
    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return true;
    }

    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }
};

class QoreIntOrFloatTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreIntOrFloatTypeInfo() : QoreTypeInfo("int|float", q_accept_vec_t {
            {NT_INT, nullptr},
            {NT_FLOAT, nullptr},
        }, q_return_vec_t {{NT_INT}, {NT_FLOAT}}) {
    }

protected:
    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return true;
    }

    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }
};

class QoreIntFloatOrNumberTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreIntFloatOrNumberTypeInfo() : QoreTypeInfo("int|float|number", q_accept_vec_t {
            {NT_INT, nullptr},
            {NT_FLOAT, nullptr},
            {NT_NUMBER, nullptr},
        }, q_return_vec_t {{NT_INT}, {NT_FLOAT}, {NT_NUMBER}}) {
    }

protected:
    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return true;
    }

    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }
};

class QoreFloatOrNumberTypeInfo : public QoreTypeInfo {
public:
    DLLLOCAL QoreFloatOrNumberTypeInfo() : QoreTypeInfo("float|number", q_accept_vec_t {
            {NT_FLOAT, nullptr},
            {NT_NUMBER, nullptr},
        }, q_return_vec_t {{NT_FLOAT}, {NT_NUMBER}}) {
    }

protected:
    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return true;
    }

    // returns true if this type could contain an object or a closure
    DLLLOCAL virtual bool needsScanImpl() const {
        return false;
    }
};

//! Maximum number of types allowed in a union type
constexpr size_t QORE_MAX_UNION_MEMBERS = 100;

#ifdef DEBUG
//! the number of the next union types to be made at an address whose low 16 bits are 0, as the code NT_NOTHING is
//! (tests)
DLLLOCAL extern std::atomic<int> qore_dbg_place_union_types;

//! returns the number of matches of one type with another that the current thread has made (tests)
DLLLOCAL int64 qore_dbg_type_matches();
#endif

//! Type info for explicitly declared union types (union<T1, T2, ...>)
class QoreUnionTypeInfo : public QoreTypeInfo {
public:
#ifdef DEBUG
    // see qore_dbg_place_union_types
    DLLLOCAL static void* operator new(size_t size);
    DLLLOCAL static void operator delete(void* p);
#endif

    //! Constructor for explicit union types
    /** @param members the member types as declared (without duplicates)
    */
    /** @param path the name with the paths of the member types (getPathImpl(), qore#7331)
    */
    DLLLOCAL QoreUnionTypeInfo(const q_accept_vec_t&& a_vec, const q_return_vec_t&& r_vec,
            const QoreString& name, const QoreString& path, type_vec_t members, bool or_nothing = false,
            uint64_t path_gen = qore_decl_location_generation.load(std::memory_order_acquire))
            : QoreTypeInfo(std::move(a_vec), std::move(r_vec), name), orNothing(or_nothing),
            members(qore_orphanable_vec(members)), pname(path), dynamic_path(path_gen) {
        union_type = true;
    }

    //! records the member types that a value of the type is accepted as, given the value types of the members
    /** Called when the union type is made, outside the lock of the type caches that get_value_type() takes
        (qore#6407)
    */
    DLLLOCAL void initExactMembers(const type_vec_t& value_types);

    //! returns true if a member of the union has the value's own type (see unionAcceptsExactly())
    DLLLOCAL bool hasExactMember(const QoreValue& n) const;

    //! Returns true if this is an or-nothing union type
    DLLLOCAL bool isOrNothing() const {
        return orNothing;
    }

    //! Returns the member types of this union as declared
    /** The return types of the union give only the base type of a member (ex: \c hash for <tt>hash<H></tt>, \c object
        for a class, \c string for a string enum), so the members are kept as declared (qore#5858)
    */
    DLLLOCAL type_vec_t getMemberTypes() const {
        return orphanable_type_vec_view_t(members).toVector();
    }

    //! Returns the member types for orphaning (issue #6419)
    DLLLOCAL const orphanable_type_vec_t& getOrphanableMemberTypes() const {
        return members;
    }

    //! Returns the exact member types for orphaning (issue #6419)
    DLLLOCAL const orphanable_type_vec_t& getOrphanableExactMembers() const {
        return exact_members;
    }

protected:
    // A union with a restricted date member has the same signature as one with plain date. A store from the
    // latter, including a container element, must still check the subtype unless another member keeps any date.
    DLLLOCAL bool validatesInputImpl() const override {
        return (union_exact_mask & ~union_scalar_mask) & (1ull << NT_DATE);
    }

    bool orNothing;  //!< true if this union type accepts NOTHING
    //! the member types as declared, without duplicates; orphaned when a declaration that one is the type of is
    //! retired (issue #6419)
    const orphanable_type_vec_t members;
    //! the value types of the members (without NOTHING), which a value of one of them is accepted as (qore#6407);
    //! compared by address only, and orphaned as the members are, so that the address of a freed declaration's type
    //! that a new type reuses is not taken for a member (issue #6419)
    orphanable_type_vec_t exact_members;
    //! the name with the paths of the member types: the name has the names of the members, which are the same for
    //! classes of the same name in different namespaces (qore#7331)
    QoreString pname;
    QoreDynamicPathCache dynamic_path;

    DLLLOCAL void getThisTypeImpl(QoreString& str) const override {
        concatName(str);
    }

    DLLLOCAL const char* getPathImpl() const override {
        assert(!pname.empty());
        return dynamic_path.get(pname.c_str(), [this]() {
            std::string out(pname[0] == '*' ? "*union<" : "union<");
            for (size_t i = 0; i < members.size(); ++i) {
                if (i) {
                    out.append(", ");
                }
                out.append(QoreTypeInfo::getPath(members[i]));
            }
            out.push_back('>');
            return out;
        });
    }

    // returns true if there is no type or if the type can be converted to a scalar value, false if otherwise
    DLLLOCAL bool canConvertToScalarImpl() const override {
        // a union can convert to scalar if any of its members can; at runtime, the operation
        // succeeds when the actual value is a scalar-convertible type (e.g. string in a
        // union<string, binary, InputStream>)
        for (const auto& rt : return_vec) {
            const QoreTypeInfo* ti = rt.spec.getBaseTypeInfo();
            if (ti && ti != nothingTypeInfo && QoreTypeInfo::canConvertToScalar(ti)) {
                return true;
            }
        }
        return false;
    }

    DLLLOCAL bool hasDefaultValueImpl() const override {
        return orNothing;  // *union<...> has a default value of NOTHING
    }

    DLLLOCAL QoreValue getDefaultQoreValueImpl() const override {
        // Only *union<...> has a default value (NOTHING); regular union<...> has no default
        return QoreValue();
    }

    // returns true if this type could contain an object or a closure
    DLLLOCAL bool needsScanImpl() const override {
        return true;  // conservatively assume union could contain scannable types
    }
};

//! Per-call binding for a source function or method's generic type parameters
struct QoreTypeParamInstantiation {
    const UserSignature* owner = nullptr;
    type_vec_t type_args;

    DLLLOCAL void clear() {
        owner = nullptr;
        type_args.clear();
    }

    DLLLOCAL bool empty() const {
        return !owner || type_args.empty();
    }
};

class qore_type_decl_refs_private;

//! Keeps the declarations (classes, hashdecls and enums) that types refer to, for a value that holds the types
/** The type of a class, hashdecl or enum is freed with its declaration, which the Program that declared it releases
    when it is deleted; a value that holds types without being a value of them (the explicit type arguments of a call
    reference, the type arguments that a closure captures) keeps their declarations with this object, as
    QoreExternalTypeDeclRefs does for the API (issue #6489).  Nothing is allocated for types without declarations.
*/
class QoreTypeDeclRefs {
public:
    DLLLOCAL QoreTypeDeclRefs() = default;

    //! Releases the references
    DLLLOCAL ~QoreTypeDeclRefs();

    DLLLOCAL QoreTypeDeclRefs(const QoreTypeDeclRefs&) = delete;
    DLLLOCAL QoreTypeDeclRefs& operator=(const QoreTypeDeclRefs&) = delete;

    //! References the declarations that the types refer to, in addition to those already referenced
    DLLLOCAL void add(const type_vec_t& types);

    //! References the declarations that the type refers to, in addition to those already referenced
    DLLLOCAL void add(const QoreTypeInfo* ti);

    //! References the mortal declarations that the type names, also through the target of a reference type, in
    //! addition to those already referenced (qore#7540)
    /** The builtin declarations of a static namespace or of a module, which live as long as the code that names them,
        are not referenced
    */
    DLLLOCAL void addMortal(const QoreTypeInfo* ti);

    //! References the mortal declarations that the type is built on, at any depth, in addition to those already
    //! referenced
    /** addMortal() starts at the whole type and follows its specs, which do not lead to every part of a type: those of
        "? super X" are the specs of any type, and those of a union are copies without the signature of a code type.
        Here each part of the type is visited on its own.  Each part is visited once.

        For user signatures only: the type of a Program-scoped pending class that was bound names the class bound to
        it, and its placeholder class, which owns the type, is not referenced.  A builtin signature can have such a
        type; the types of a user signature are looked up by name, and a placeholder class is in no namespace.
    */
    DLLLOCAL void addMortalParts(const QoreTypeInfo* ti);

    //! References the mortal declarations across all parts of every type in \a types under one type lock
    DLLLOCAL void addMortalParts(const QoreTypeInfo* const* types, size_t count);

    //! Returns true if the type is built on a mortal declaration, as addMortalParts() finds them, or is a mortal
    //! derived type; takes no lock and no reference
    /** The caller keeps the declarations that the type names
    */
    DLLLOCAL static bool namesMortal(const QoreTypeInfo* ti);

    //! Appends to \a types the own types of the declarations that \a ti names (as addMortal() finds them) that are
    //! not mortal (qore#7608)
    /** The type of a class (QoreClass::getTypeInfo()), of a hashdecl or of an enum (not or-nothing) is appended: a
        marking event reports these types of the declarations that it marks
    */
    DLLLOCAL static void getUnmarkedDeclTypes(const QoreTypeInfo* ti, type_vec_t& types);

    //! Sets \a name to the name of a mortal declaration that \a ti names (as addMortal() finds them) and returns true,
    //! or returns false if it names none (qore#7680)
    DLLLOCAL static bool getMortalDeclName(const QoreTypeInfo* ti, std::string& name);

    //! References the given declarations, each of which must be mortal (QoreTypeOwner::isTypeOwnerSystem() is
    //! false) and given once, when no declaration is referenced yet (qore#7607)
    DLLLOCAL void addMortalDecls(const std::vector<const QoreClass*>& classes,
            const std::vector<const TypedHashDecl*>& hashdecls, const std::vector<const QoreEnumDecl*>& enums);

    //! Appends the declarations referenced to the vectors given (qore#7607)
    DLLLOCAL void getDecls(std::vector<const QoreClass*>& classes, std::vector<const TypedHashDecl*>& hashdecls,
            std::vector<const QoreEnumDecl*>& enums) const;

    //! Returns true if no declaration is referenced
    DLLLOCAL bool empty() const {
        return !priv;
    }

    //! Releases the references
    DLLLOCAL void clear();

    //! Hands the references over to be released where a thread has left Qore code; never throws
    /** For a caller that can hold locks when the release can free the declarations; see
        qore_release_deferred_type_decl_refs()
    */
    DLLLOCAL void defer() noexcept;

private:
    qore_type_decl_refs_private* priv = nullptr;
};

//! the references that wait for qore_release_deferred_type_decl_refs()
DLLLOCAL extern std::atomic<qore_type_decl_refs_private*> qore_deferred_type_decl_refs;

//! Releases the references handed over with QoreTypeDeclRefs::defer()
/** Called at a thread's outermost exit from Qore code and by the library cleanup, with no lock held
*/
DLLLOCAL void qore_release_deferred_type_decl_refs();

//! Returns the current call-local generic type-parameter instantiation, if any
DLLLOCAL const QoreTypeParamInstantiation* runtime_get_type_param_instantiation();

//! Resolves the type arguments of an explicit instantiation against the instantiation that is running
/** An explicit type argument can be a type parameter of the generic code that makes the call (\c inner<T>() in a
    generic function): the callee must be instantiated with the type that the running instantiation gives it.  Call it
    before the callee's instantiation is made current.

    @param inst the explicit instantiation of a call
    @param resolved receives the instantiation with the type arguments substituted, if any of them changed
    @return true if \a resolved was set (use it instead of \a inst), false if \a inst is used unchanged
*/
DLLLOCAL bool qore_resolve_explicit_type_param_instantiation(const QoreTypeParamInstantiation& inst,
    QoreTypeParamInstantiation& resolved);

// qore_get_union_type / qore_get_union_or_nothing_type are now declared DLLEXPORT in
// include/qore/QoreType.h so module qpp signatures can use union<...> types.
// type_vec_t is defined in include/qore/common.h.

//! Returns type-parameter metadata when the type info is symbolic
/** Classified with the type's flag, not a dynamic_cast (issue #6126)
*/
DLLLOCAL inline const QoreTypeParameterTypeInfo* qore_get_type_parameter_type_info(const QoreTypeInfo* ti) {
    return ti && ti->isTypeParameter() ? static_cast<const QoreTypeParameterTypeInfo*>(ti) : nullptr;
}

//! Returns symbolic hashdecl type-parameter type info
DLLLOCAL const QoreTypeInfo* qore_get_hashdecl_type_parameter_type(const TypedHashDecl* owner, size_t index,
    const char* name, bool or_nothing = false);

//! Returns symbolic signature type-parameter type info
DLLLOCAL const QoreTypeInfo* qore_get_signature_type_parameter_type(const UserSignature* owner, size_t index,
    const char* name, bool or_nothing = false);

//! Removes every cached derived type that refers to a type or type-parameter owner about to be destroyed
/** The derived-type caches (list<T>, hash<string, T>, references, unions, callable types, parameterized
    classes, type parameters, wildcards) are keyed by the address of the types and owners they are built
    from.  When a class, hashdecl, enum or signature is destroyed, its address can be reused by the next one
    allocated, and a cache entry left behind would hand the new type the derived type of the old one - a
    different type, and one whose element type no longer exists.  The owner of a type calls this before
    freeing it; derived types built on the removed ones are removed as well, transitively.

    Removed types are not deleted: something destroyed after the owner in the same teardown can still hold
    a pointer to one.  They are kept and deleted with the rest of the cache at library cleanup, as every
    cached type was before.

    @param owner the class, hashdecl or signature being destroyed, as it keys the parameterized-class and
    type-parameter caches; may be nullptr
    @param ti1 a type being destroyed; may be nullptr
    @param ti2 a second type being destroyed (the or-nothing variant); may be nullptr
*/
DLLLOCAL void qore_purge_derived_types(const void* owner, const QoreTypeInfo* ti1, const QoreTypeInfo* ti2);

//! Returns true if a derived type or an entry of a generic type cache is keyed by \a owner, \a ti1 or \a ti2
/** If not, qore_purge_derived_types() purges nothing for them and allocates no memory (qore#7708).  Allocates no
    memory itself.

    @param owner a class, hashdecl or signature, as for qore_purge_derived_types(); may be nullptr
    @param ti1 a type; may be nullptr
    @param ti2 a second type; may be nullptr
*/
DLLLOCAL bool qore_derived_types_keyed(const void* owner, const QoreTypeInfo* ti1, const QoreTypeInfo* ti2);


//! What a generic cache removed, released after every lock is released
/** A removed entry can hold the last reference to an object whose destruction purges types
    (qore_purge_derived_types()) and so runs a cache eviction itself: a specialization's IR or a concrete declaration
    of a generic hashdecl.  Each element releases its object when the list is cleared or destroyed.
*/
class qore_generic_cache_release_list_t {
public:
    DLLLOCAL qore_generic_cache_release_list_t() = default;
    qore_generic_cache_release_list_t(const qore_generic_cache_release_list_t&) = delete;
    qore_generic_cache_release_list_t& operator=(const qore_generic_cache_release_list_t&) = delete;

    //! Releases everything added, in the order added
    DLLLOCAL ~qore_generic_cache_release_list_t() {
        clear();
    }

    //! Releases everything added, in the order added, and empties the list
    DLLLOCAL void clear() {
        for (auto& i : entries) {
            i.second(i.first);
        }
        entries.clear();
    }

    //! Adds an object to release with \a release
    /** Allocates no memory when it fails: the caller removes the entry from its cache only once this has succeeded,
        so an allocation failure leaves the entry in the cache instead of releasing it under the caller's locks.

        @return true if the object was added, false if no memory could be allocated
    */
    DLLLOCAL bool add(void* p, void (*release)(void*)) {
        try {
            entries.emplace_back(p, release);
        } catch (std::bad_alloc&) {
            return false;
        }
        return true;
    }

private:
    std::vector<std::pair<void*, void (*)(void*)>> entries;
};

//! A cache whose keys name types that can be destroyed: the specializations of a generic variant, the concrete
//! declarations of a generic hashdecl (issue #5765)
/** The cache registers the types of each key it adds (qore_generic_cache_insert()); when one of those types is
    destroyed, qore_purge_derived_types() calls evictDeadTypes() of every cache that registered it, so the memory of a
    specialization or declaration made for the types of a destroyed Program is freed.  A cache unregisters itself with
    qore_generic_cache_unregister() before it is destroyed.
*/
class QoreGenericTypeCache {
public:
    DLLLOCAL virtual ~QoreGenericTypeCache() = default;

    //! Removes the entries whose key names a type in \a dead
    /** Called with the registry locked; takes the cache's own lock.  Nothing may be released here: each removed
        entry is moved to \a release, which is cleared after every lock is released.

        @return true if every entry whose key names a type in \a dead was removed, false if one was left in the cache
        because \a release could not take it (no memory)
    */
    DLLLOCAL virtual bool evictDeadTypes(const std::set<const QoreTypeInfo*>& dead,
            qore_generic_cache_release_list_t& release) = 0;
};

//! Adds an entry to a generic cache and registers the types of its key
/** \a insert adds the entry under the cache's own lock; it runs with the registry locked, so an eviction of one of
    \a types cannot run between the insertion and the registration.

    @param cache the cache
    @param types the types of the key of the entry (null pointers are ignored)
    @param insert adds the entry to the cache
*/
DLLLOCAL void qore_generic_cache_insert(QoreGenericTypeCache* cache, const std::vector<const QoreTypeInfo*>& types,
        const std::function<void()>& insert);

//! Adds an entry to a cache whose key identifies types without naming them, and registers the types of its key
/** As qore_generic_cache_insert(), but the registration does not count as a name of the types: a declaration whose
    types only such entries identify is freed when its last reference is released, not kept for the cache (see
    QoreTypeOwner), and its types are evicted from the cache then, before their memory can be reused.  For caches of
    information about types that must not keep them alive, such as the IR guard type profiles (issue #6421).
*/
DLLLOCAL void qore_generic_cache_insert_weak(QoreGenericTypeCache* cache,
        const std::vector<const QoreTypeInfo*>& types, const std::function<void()>& insert);

#ifdef DEBUG
//! Adds an entry for \a ti to a generic cache of the tests, registered weakly (issue #6419)
DLLLOCAL void qore_dbg_generic_cache_test_insert(const QoreTypeInfo* ti);
//! Returns the number of entries of the generic cache of the tests (issue #6419)
DLLLOCAL size_t qore_dbg_generic_cache_test_count();
#endif

//! The number of live specialized IR functions (generic function and method specializations), for debug checks
DLLLOCAL extern std::atomic<int64_t> qore_live_generic_specializations;
//! The number of live concrete declarations of generic hashdecls, for debug checks
DLLLOCAL extern std::atomic<int64_t> qore_live_parameterized_hashdecls;
//! Returns the number of types registered by generic caches (qore_generic_cache_insert()), for debug checks
DLLLOCAL size_t qore_generic_cache_registered_type_count();
//! Returns the number of types that the generic caches registered weakly (qore_generic_cache_insert_weak()), for the
//! tests (issue #6419)
DLLLOCAL size_t qore_generic_cache_weak_registered_type_count();

//! Unregisters a generic cache that is about to be destroyed
/** Waits for an eviction that is running on the cache: no eviction calls the cache after this returns. */
DLLLOCAL void qore_generic_cache_unregister(QoreGenericTypeCache* cache);

//! Returns the never-reused identity of a type that is freed with its class, hashdecl or enum, or 0 for any other type
/** The type of a class, hashdecl or enum (and its or-nothing type) is freed with its owner, and a later owner's type
    can be allocated at the same address, while classes, hashdecls and enums of different Programs can have the same
    path.  A cache keyed by a type that can outlive the type, or that is shared by Programs, therefore also keys it by
    this value: with the type's address, it identifies the type for the lifetime of the process.

    A type that can be freed has exactly one owner, whose instance serial number (never 0 and never reused; see
    qore_get_next_class_instance_serial()) the type stores when the owner makes it.  Every other type returns 0: the
    builtin types, and the derived types (complex types, parameterized class types and unions, the only types that
    can name more than one class, hashdecl or enum), which are never freed while the library is initialized (see
    qore_purge_derived_types()), so their addresses are never reused.

    @param ti a live type; may be nullptr

    @return the instance serial number of the class, hashdecl or enum that owns the type, or 0 if the type is never
    freed while the library is initialized
*/
DLLLOCAL inline uint64_t qore_get_type_identity_serial(const QoreTypeInfo* ti) {
    return ti ? ti->getIdentitySerial() : 0;
}

//! The longest name of a type, in bytes
constexpr size_t QORE_MAX_TYPE_NAME_LEN = 16384;

//! The deepest nesting of type arguments in a type, as it is written (list<list<int>> has two levels)
constexpr unsigned QORE_MAX_TYPE_NESTING = 128;

//! The deepest nesting of soft lists and references in a type that is written or read, with any levels between them
/** The comparison of two types can compare each of these levels more than once.  All levels count in a name that has a
    generic class, as the same types can be written in more than one way as arguments of one.  Types that are derived
    from values have no such limit
*/
constexpr unsigned QORE_MAX_TYPE_COMPARED_NESTING = 6;

//! The greatest total of the types in the name of a type that is written or read
/** Each type that has no type arguments counts as 1, doubled for each level around it that
    QORE_MAX_TYPE_COMPARED_NESTING limits
*/
constexpr size_t QORE_MAX_TYPE_COMPARED_SIZE = 256;

//! The longest text of a type that is read, in bytes
/** Larger than QORE_MAX_TYPE_NAME_LEN: a type is written by its path in serialized data and in compiled modules, which
    has the namespaces of each declaration, and a text can have white space and repeated members of a union, which the
    name does not have
*/
constexpr size_t QORE_MAX_TYPE_TEXT_LEN = 65536;

//! The part of the name or text of a type beyond a limit that errors show, in bytes
constexpr int QORE_TYPE_TEXT_SHOWN = 200;

//! Returns the name of a type as it is, or shortened to a unique text if it is beyond a limit of types
DLLLOCAL void qore_limit_type_name(QoreString& name);

//! Marks a new type if its name is beyond a limit of types
DLLLOCAL void qore_check_type_limits(QoreTypeInfo* ti, bool limited = false);

//! Returns the type argument, or the type that stands for it if it is beyond a limit of types
/** That type accepts no value, and neither does a type that is made of it; see QoreTypeInfo::isRefused()
*/
DLLLOCAL const QoreTypeInfo* qore_limit_type_arg(const QoreTypeInfo* ti);

//! Returns the hashdecl that a type for new hashes names, or nullptr with an exception raised if the type is refused
DLLLOCAL const TypedHashDecl* qore_get_new_hash_hashdecl(const QoreTypeInfo* ti, ExceptionSink* xsink);

//! Returns the type that stands for a type that could not be made within the stack of the thread
/** It accepts no value.  It is not to be kept: the type can be made when more stack is left; see
    qore_get_type_stack_refusals()
*/
DLLLOCAL const QoreTypeInfo* qore_get_type_beyond_stack();

//! Returns how often this thread got a refused type, or made a type of one
/** Code made while the number changed is not kept: it was made for a type that is not the type of its values.  A
    choice made while the number changed is not used either: a refused type does not tell what it would accept
*/
DLLLOCAL unsigned qore_get_type_refusals();

//! Counts a refused type that was read, not made; see qore_get_type_refusals()
DLLLOCAL void qore_count_refused_type(const QoreTypeInfo* ti);

//! Counts the type of a parameter that did not take an argument if it is refused; see qore_get_type_refusals()
static inline void qore_note_refused_type(const QoreTypeInfo* ti) {
    if (QoreTypeInfo::isRefused(ti)) [[unlikely]] {
        qore_count_refused_type(ti);
    }
}

//! Raises TYPE-LIMIT-ERROR for a choice made while qore_get_type_refusals() changed, with the reason of the last one
DLLLOCAL void qore_raise_type_refusal_error(ExceptionSink* xsink, const char* what, const char* name);

//! Returns how often this thread had not enough stack for a type, also for one that was read from a text
/** Only a change of the number tells something: one refusal can be counted more than once
*/
DLLLOCAL unsigned qore_get_type_stack_refusals();

//! Returns the type that stands for the type of the last text read in this thread, or nullptr if it was not refused
/** To be called after qore_get_type_from_string_intern() returned nullptr; nullptr is an unknown type
*/
DLLLOCAL const QoreTypeInfo* qore_get_refused_type_of_text();

//! Checks a text before it is read as a type at run time; see qore_get_type_text_state()
/** The reason is kept for qore_get_type_text_reason() and qore_get_refused_type_of_text()
*/
DLLLOCAL bool qore_accept_type_text(const char* str);

//! If the text of a type can be read
enum class QoreTypeTextState : unsigned char {
    Ok,
    TooLong,
    TooDeep,
    TooDeepToCompare,
    TooLargeToCompare,
    NoStack,
};

//! Checks that the text that serialized data has for a type can be read back
/** The limits for the text of a type are lower than the ones for a type that is made at run time.  The answer
    is stored in the type, without the length of the text.

    @param ti the type; can be nullptr
    @param what what is serialized, for the error message
    @param xsink SERIALIZATION-ERROR is raised here if the text cannot be read back

    @return 0 for OK, -1 if an exception was raised
*/
DLLLOCAL int qore_check_serialized_type(const QoreTypeInfo* ti, const char* what, ExceptionSink* xsink);

//! Returns if the text of a type can be read; reads no more than QORE_MAX_TYPE_TEXT_LEN of it
/** @param str the text of the type
    @param nested true for a type argument in a text that was checked as a whole: the levels and the total of the types
    that are compared are not checked again, as the kind of a generic declaration is known only from the text around it
*/
DLLLOCAL QoreTypeTextState qore_get_type_text_state(const char* str, bool nested = false);

//! Returns true if the thread has used its stack up to the limit; the stack guard is still free then
DLLLOCAL bool qore_type_stack_used();

#ifdef DEBUG
//! Makes the next checks of the stack for a type in this thread, the given number of them, find that it is used
/** Returns the number of checks that an earlier call left
*/
DLLLOCAL int64 qore_dbg_refuse_type_stack(int64 n);

//! Refuses the type of the next variable in this thread that a closure captures and whose type has a type parameter
DLLLOCAL void qore_dbg_refuse_captured_type(bool refuse);

//! Returns true once after qore_dbg_refuse_captured_type(true)
DLLLOCAL bool qore_dbg_take_refused_captured_type();
#endif

//! Returns a parse type that gives the parse error if the text of a type cannot be read, otherwise nullptr
/** To be called before the text is read; see qore_get_type_text_state() for the arguments
*/
DLLLOCAL QoreParseTypeInfo* qore_check_type_text(const char* str, bool nested = false);

//! Resolves a type that was read from a text at run time; returns nullptr if there is no such type
/** A type beyond a limit of types is not entered in the caches of types
*/
DLLLOCAL const QoreTypeInfo* qore_resolve_type_text(QoreParseTypeInfo* pti);

//! Returns the text of a type as errors show it: its first QORE_TYPE_TEXT_SHOWN bytes if it is longer
DLLLOCAL std::string qore_get_type_text_shown(const char* str);

//! Returns the reason why the text of a type was not resolved as the end of an error message
/** To be called after qore_get_type_from_string_intern() returned nullptr for the text; returns an empty string if the
    type is not known
*/
DLLLOCAL std::string qore_get_type_text_reason(const char* str);

//! Thrown for a type beyond a limit while a type is resolved from a text at run time; see qore_resolve_type_text()
struct QoreTypeBeyondLimitException {
};

//! Sets if QoreTypeBeyondLimitException is thrown for a type beyond a limit, for the scope of the object
class QoreTypeLimitRefusalHelper {
public:
    DLLLOCAL QoreTypeLimitRefusalHelper(bool refuse);
    DLLLOCAL ~QoreTypeLimitRefusalHelper();

    //! Throws the exception if the outer scope refuses types beyond a limit
    DLLLOCAL void checkOuter() const {
        if (old) {
            throw QoreTypeBeyondLimitException();
        }
    }

    //! Returns true if the outer scope refuses types beyond a limit
    DLLLOCAL bool outerRefuses() const {
        return old;
    }

private:
    bool old;
};

//! true if conversions of values in this thread do not check the stack; see QoreUncheckedConversionHelper
DLLLOCAL extern thread_local constinit bool qore_unchecked_conversion;

//! Sets if conversions of values check the stack, for the scope of the object
/** They do not for a caller that keeps a value whose conversion fails as it is, with no error: the value would have
    another type than the declared one if the conversion stopped for lack of stack.

    Where a conversion can run code, the check is set again for it: the methods of an iterator that is converted to a
    list, the initializers of the members of a hashdecl and destructors.
*/
class QoreUncheckedConversionHelper {
public:
    DLLLOCAL explicit QoreUncheckedConversionHelper(bool unchecked) : old(qore_unchecked_conversion) {
        qore_unchecked_conversion = unchecked;
    }

    DLLLOCAL ~QoreUncheckedConversionHelper() {
        restore();
    }

    //! Restores the state of the outer scope before the end of the scope
    DLLLOCAL void restore() {
        qore_unchecked_conversion = old;
    }

    QoreUncheckedConversionHelper(const QoreUncheckedConversionHelper&) = delete;
    QoreUncheckedConversionHelper& operator=(const QoreUncheckedConversionHelper&) = delete;

private:
    bool old;
};

//! Raises the parse error for a type that is beyond a limit of types; returns -1
DLLLOCAL int qore_parse_raise_type_limit_error(const QoreProgramLocation* loc, const char* name);

//! Raises the exception for a type that is beyond a limit of types; returns -1
DLLLOCAL int qore_raise_type_limit_error(ExceptionSink* xsink, const char* what, const char* name,
    const QoreTypeInfo* ti);

//! Returns 0 if a new container can have the type of its values, or -1 with an exception raised if it is refused
/** An empty container would keep the refused type for its life otherwise; the values of any other one are checked
*/
static inline int qore_check_new_container_type(const QoreTypeInfo* value_type, const char* kind,
        ExceptionSink* xsink) {
    return QoreTypeInfo::isRefused(value_type) ? qore_raise_type_limit_error(xsink, "make", kind, value_type) : 0;
}

//! Returns 0 if a new reference or call reference can have the type, or -1 with an exception raised if it is refused
/** The reference would keep the refused type for its life otherwise
*/
static inline int qore_check_reference_type(const QoreTypeInfo* ti, const char* name, ExceptionSink* xsink) {
    return QoreTypeInfo::isRefused(ti) ? qore_raise_type_limit_error(xsink, "make a reference to", name, ti) : 0;
}

//! Returns the unbounded generic wildcard type argument
DLLLOCAL const QoreTypeInfo* qore_get_wildcard_type();

//! Returns a covariant generic wildcard type argument with an upper bound
DLLLOCAL const QoreTypeInfo* qore_get_wildcard_extends_type(const QoreTypeInfo* bound);

//! Returns a contravariant generic wildcard type argument with a lower bound
DLLLOCAL const QoreTypeInfo* qore_get_wildcard_super_type(const QoreTypeInfo* bound);

//! Returns true if the type info or any nested generic argument contains a wildcard
DLLLOCAL bool qore_type_contains_wildcard(const QoreTypeInfo* ti);

//! Returns true if the type info or any nested generic argument contains a symbolic type parameter
DLLLOCAL bool qore_type_contains_type_parameter(const QoreTypeInfo* ti);

//! Substitutes symbolic type parameters in the given type only if the type can contain symbolic parameters
DLLLOCAL const QoreTypeInfo* qore_substitute_type_params_if_needed(const QoreTypeInfo* ti);

//! Substitutes symbolic type parameters in the given type only if the type can contain symbolic parameters
DLLLOCAL const QoreTypeInfo* qore_substitute_type_params_if_needed(const QoreTypeInfo* ti,
    const QoreTypeInfo* receiver_type_info, const QoreTypeParamInstantiation* type_param_inst = nullptr);

//! Returns the hashdecl that a hashdecl with type parameters stands for in the running instantiation of generic code
/** The type parameters (HD<U>) are substituted with the types of the current receiver and of the type parameter
    instantiation of the current call (HD<int>), with qore_substitute_type_params_if_needed(), as
    VarRefNewObjectNode does for the construction of a hashdecl (qore#5720)

    @param hd the hashdecl, which must not be nullptr

    @return the hashdecl of the instantiation, or \a hd itself if nothing is substituted
*/
/** Returns nullptr if the hashdecl cannot be made within the stack of the thread
*/
DLLLOCAL const TypedHashDecl* qore_substitute_hashdecl_type_params(const TypedHashDecl* hd);

//! Raises the exception for a hashdecl that cannot be made within the stack of the thread
DLLLOCAL void qore_raise_hashdecl_stack_error(ExceptionSink* xsink, const TypedHashDecl* hd);

//! Checks whether a target generic type argument accepts a source type argument
DLLLOCAL qore_type_result_e qore_generic_type_arg_accepts(const QoreTypeInfo* target_arg,
    const QoreTypeInfo* source_arg, bool& may_not_match, bool& may_need_filter);

//! Checks parameterized class compatibility, including wildcard type arguments
DLLLOCAL qore_type_result_e qore_parameterized_class_accepts(const QoreParameterizedClassTypeInfo* target_pti,
    const QoreTypeInfo* source_type, bool& may_not_match, bool& may_need_filter);

//! Checks typed-hash compatibility, including generic wildcard type arguments
DLLLOCAL qore_type_result_e qore_parameterized_hashdecl_accepts(const TypedHashDecl* target_hd,
    const TypedHashDecl* source_hd, bool& may_not_match, bool& may_need_filter);

//! Substitutes symbolic type parameters in \a ti using the concrete receiver type
DLLLOCAL const QoreTypeInfo* qore_substitute_type_params(const QoreTypeInfo* ti,
    const QoreTypeInfo* receiver_type_info);

//! Substitutes symbolic type parameters in \a ti using receiver and call-local generic bindings
DLLLOCAL const QoreTypeInfo* qore_substitute_type_params(const QoreTypeInfo* ti,
    const QoreTypeInfo* receiver_type_info, const QoreTypeParamInstantiation* type_param_inst);

//! Returns the effective receiver type for class type-parameter substitution
DLLLOCAL const QoreTypeInfo* qore_get_object_receiver_type_info(const QoreObject* self);

//! Returns the type of the given generic class as the object's class inherits it, or nullptr if it has no type arguments
/** An object of a derived class has the type arguments that its class gives the base class ("class Q inherits
    Queue<int>"), not those of its own type, which can have none or others ("class P<A, B> inherits Promise<B>")

    @param self the object
    @param base the class of the object, or a base class of it
*/
DLLLOCAL const QoreParameterizedClassTypeInfo* qore_get_object_base_type(const QoreObject* self,
        const QoreClass* base);

//! Returns the first type argument of the given generic class as the object's class inherits it; auto if it has none
/** @see qore_get_object_base_type()
*/
DLLLOCAL const QoreTypeInfo* qore_get_object_base_type_arg(const QoreObject* self, const QoreClass* base);

//! Returns the current generic receiver type for type-parameter substitution
DLLLOCAL const QoreTypeInfo* qore_get_current_receiver_type_info();

//! qore_substitute_type_params_if_needed(), always inlined
/** For the call paths where the compiler inlined qore_substitute_type_params_if_needed() (the coercion of a value to
    the type of a parameter, a local variable or a return value): whether it does so otherwise depends on the size of
    the whole single compilation unit, which the code of the calls that give the references of their temporary
    arguments to the callee changed (issue #5882)
*/
static QORE_INTERN_ALWAYS_INLINE const QoreTypeInfo* qore_substitute_type_params_if_needed_inline(
        const QoreTypeInfo* ti) {
    return qore_type_contains_type_parameter(ti)
        ? qore_substitute_type_params(ti, qore_get_current_receiver_type_info())
        : ti;
}

//! qore_substitute_type_params_if_needed() with a receiver type, always inlined
/** For the parameters of a fast call of the JIT runtime (instantiateFastCallParams()), where the compiler inlined
    qore_substitute_type_params_if_needed(): whether it does so otherwise depends on the size of the whole single
    compilation unit, which the sandboxed write rule of the object member writes changed (qore#6842; see
    tools/hot-inlining.txt)
*/
static QORE_INTERN_ALWAYS_INLINE const QoreTypeInfo* qore_substitute_type_params_if_needed_inline(
        const QoreTypeInfo* ti, const QoreTypeInfo* receiver_type_info) {
    return qore_type_contains_type_parameter(ti)
        ? qore_substitute_type_params(ti, receiver_type_info)
        : ti;
}

//! Type info for typed callable types: code<ReturnType(ParamTypes...)>
/** This class represents a callable type with specified return type and parameter types.
    It supports:
    - Return type specification
    - Parameter type specification (zero or more)
    - Varargs support via "..." syntax
    - Standard variance: covariant returns, contravariant parameters
*/
class QoreComplexCodeTypeInfo : public QoreTypeInfo {
public:
    //! Constructor for typed callable types
    /** @param ret_type the return type (nullptr for nothing/void)
        @param param_types vector of parameter types
        @param varargs if true, accepts variable arguments
        @param or_nothing if true, the code type also accepts NOTHING
    */
    DLLLOCAL QoreComplexCodeTypeInfo(const QoreTypeInfo* ret_type, type_vec_t&& param_types,
            bool varargs = false, bool or_nothing = false);

    //! Returns the return type of this callable
    DLLLOCAL const QoreTypeInfo* getReturnType() const {
        return returnType.get();
    }

    //! Returns the return type for orphaning (issue #6419)
    DLLLOCAL const QoreOrphanablePtr<const QoreTypeInfo>& getOrphanableReturnType() const {
        return returnType;
    }

    //! Returns the parameter types of this callable; each is read with an acquire load (issue #6419)
    DLLLOCAL orphanable_type_vec_view_t getParamTypes() const {
        return orphanable_type_vec_view_t(paramTypes);
    }

    //! Returns the parameter types in a vector that lives as long as the type (see QoreLegacyTypeVec)
    /** For the deprecated qore_type_get_code_param_types(const QoreTypeInfo*) (issue #6936)
    */
    DLLLOCAL const type_vec_t* getLegacyParamTypes() const {
        return legacyParamTypes.get(paramTypes);
    }

    //! Stores the orphaned parameter types to the vector of getLegacyParamTypes(), if it was made (issue #6936)
    DLLLOCAL void refreshLegacyParamTypes() const {
        legacyParamTypes.refresh(paramTypes);
    }

    //! Returns true if this callable accepts variable arguments
    DLLLOCAL bool hasVarArgs() const {
        return varargs;
    }

    //! Returns true if this is an or-nothing callable type
    DLLLOCAL bool isOrNothing() const {
        return orNothing;
    }

    //! Checks if the given signature is compatible with this callable type
    /** Uses standard variance rules:
        - Return type: covariant (assigned callable can return more specific type)
        - Parameter types: contravariant (assigned callable can accept more general type)
        @param sig the function signature to check, including its default arguments
        @param bound the signature with the type arguments of the closure or of the object of a method reference, if any
        @param extra_args true if the variant takes extra arguments also without "..." in the signature
        @return true if the signature is compatible, false otherwise
    */
    DLLLOCAL bool isSignatureCompatible(const class AbstractFunctionSignature* sig,
        const QoreComplexCodeTypeInfo* bound = nullptr, bool extra_args = false) const;

    //! Returns true if \a n is a closure or call reference that this type accepts (qore#6660)
    /** A callable whose function is not known, or that has no variant, is accepted; a call reference to a function
        with more than one variant is accepted if a call can select a variant with a compatible signature
    */
    DLLLOCAL bool acceptsCallable(const QoreValue& n) const;

protected:
    //! return type (nullptr = nothing); orphaned when the declaration that it is the type of is retired (#6419)
    QoreOrphanablePtr<const QoreTypeInfo> returnType;
    //! parameter types; orphaned when a declaration that one is the type of is retired (issue #6419)
    orphanable_type_vec_t paramTypes;
    //! the copy of the parameter types for the deprecated reflection function (issue #6936)
    QoreLegacyTypeVec legacyParamTypes;
    bool varargs;                    //!< true if accepts variable arguments
    bool orNothing;                  //!< true if accepts NOTHING
    QoreString pname;                //!< path name for type

    DLLLOCAL virtual void getThisTypeImpl(QoreString& str) const {
        concatName(str);
    }

    DLLLOCAL virtual bool canConvertToScalarImpl() const {
        return false;
    }

    DLLLOCAL virtual bool hasDefaultValueImpl() const {
        return orNothing;
    }

    //! a typed callable rejects the closures and call references of other signatures (qore#6660)
    DLLLOCAL virtual bool validatesInputImpl() const {
        return true;
    }

    DLLLOCAL virtual QoreValue getDefaultQoreValueImpl() const {
        return QoreValue();  // NOTHING
    }

    DLLLOCAL virtual bool needsScanImpl() const {
        return true;  // closures need scanning
    }

    DLLLOCAL const char* getPathImpl() const {
        return pname.empty() ? tname.c_str() : pname.c_str();
    }
};

//! Creates a typed callable type from a function signature
/** @param sig the function signature to create the type from
    @param or_nothing if true, also accepts NOTHING
    @return the typed callable type info
*/
DLLLOCAL const QoreTypeInfo* qore_get_complex_code_type_from_signature(const class AbstractFunctionSignature* sig,
    bool or_nothing = false);

//! Returns a conservative type used only while standalone AOT source parsing defers an unresolved type import.
DLLLOCAL const QoreTypeInfo* qore_get_aot_deferred_type_info(const QoreProgramLocation* loc, const char* qore_path,
    bool or_nothing, bool hashdecl);

//! Returns true if @a ti is an AOT deferred type import placeholder.
DLLLOCAL bool qore_type_info_is_aot_deferred(const QoreTypeInfo* ti);

//! True if the type or one of its type arguments is an unresolved AOT import.
DLLLOCAL bool qore_type_info_contains_aot_deferred(const QoreTypeInfo* ti);

//! Returns the interned class name without the object<> wrapper, or nullptr for other types
DLLLOCAL const char* qore_aot_deferred_class_path(const QoreTypeInfo* ti);

//! Selects the ExceptionSink to use for a type-acceptance call so that the call's own outcome can be determined
/** The type-acceptance calls (QoreTypeInfo::acceptInputKey(), acceptInputMember(), acceptAssignment(), ...) return
    \c void and report failure only through the sink, so callers must test the sink afterwards to find out whether
    the value was accepted.  That test is wrong whenever the sink already holds an unrelated exception on entry -
    and C++ callers that reuse a long-lived sink (ex: the async I/O thread, which uses one sink for an entire
    event-loop iteration) routinely present one.  Such a caller then reads its own successful assignment as a
    failure and silently drops the value: partially-populated hashdecls and typed lists with missing elements,
    with no error reported anywhere.

    This helper hands back the caller's sink unchanged when it is clean - the common case, with no allocation -
    and a temporary sink when it is not; the temporary is assimilated into the caller's sink on destruction, so
    a real failure still reaches the caller in the usual way.

    @code
    ScopedTypeCheckSink ts(xsink);
    QoreTypeInfo::acceptInputKey(ti, key, *val, *ts);
    if (ts.raised()) {
        (*ts)->appendLastDescription(" (while assigning to '%s')", name);
        return -1;
    }
    @endcode

    @since %Qore 3.0
*/
class ScopedTypeCheckSink {
public:
    //! Creates the helper for a type-acceptance call reporting into \a xs
    /** @param xs the caller's sink; may be nullptr, in which case no failure can be reported at all (as before)
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE ScopedTypeCheckSink(ExceptionSink* xs) : xsink(xs) {
        // only allocate on the slow path: with a clean sink, any exception raised below is unambiguously ours
        if (xs && *xs) {
            tmp.reset(new ExceptionSink);
        }
    }

    DLLLOCAL ~ScopedTypeCheckSink() {
        if (tmp) {
            assert(xsink);
            // assimilate() empties tmp, so ~ExceptionSink() has nothing left to report
            xsink->assimilate(*tmp);
        }
    }

    ScopedTypeCheckSink(const ScopedTypeCheckSink&) = delete;
    ScopedTypeCheckSink& operator=(const ScopedTypeCheckSink&) = delete;

    //! Returns the sink to pass to the type-acceptance call
    /** @return the sink to use; nullptr only when the caller passed nullptr
    */
    DLLLOCAL ExceptionSink* operator*() const {
        return tmp ? tmp.get() : xsink;
    }

    //! Returns @ref true "true" if the type-acceptance call raised an exception
    /** @return true if this call failed; unaffected by any exception the caller's sink held on entry
    */
    DLLLOCAL bool raised() const {
        ExceptionSink* xs = tmp ? tmp.get() : xsink;
        return xs && *xs;
    }

private:
    ExceptionSink* xsink;
    //! only allocated when the caller's sink already held an exception on entry
    std::unique_ptr<ExceptionSink> tmp;
};

QORE_INTERN_ALWAYS_INLINE void QoreTypeInfo::stripTypeInfo(QoreValue& n, ExceptionSink* xsink, LValueHelper* lvhelper) {
    // strips complex typeinfo for an assignment to an untyped lvalue
    switch (n.getType()) {
        case NT_HASH: {
            if (lvhelper) {
                map_get_plain_hash_lvalue(n, xsink, lvhelper);
            } else {
                map_get_plain_hash(n, xsink);
            }
            break;
        }
        case NT_LIST: {
            if (lvhelper) {
                map_get_plain_list_lvalue(n, xsink, lvhelper);
            } else {
                map_get_plain_list(n, xsink);
            }
            break;
        }
    }
}

// Keep the common scalar/no-coercion checks in the caller; container copies stay out of line.
QORE_INTERN_ALWAYS_INLINE void q_apply_no_narrow_container_type(const QoreTypeInfo* ti, QoreValue& val,
        ExceptionSink* xsink) {
    if (q_type_strips_complex_type(ti)) {
        if (val.getType() == NT_HASH) {
            map_get_plain_hash(val, xsink);
        } else if (val.getType() == NT_LIST) {
            map_get_plain_list(val, xsink);
        }
    } else if (ti == autoNoNarrowHashTypeInfo || ti == autoNoNarrowHashOrNothingTypeInfo) {
        q_apply_no_narrow_hash_type(val, xsink);
    } else if (ti == autoNoNarrowListTypeInfo || ti == autoNoNarrowListOrNothingTypeInfo) {
        q_apply_no_narrow_list_type(val, xsink);
    }
}

//! Calls \a f for each class and hashdecl that \a ti names, also in the types in it, each referenced while \a f runs
//! (qore#6948)
/** @return -1 as soon as \a f returns non-zero, otherwise 0
*/
DLLLOCAL int qore_type_for_each_declaration(const QoreTypeInfo* ti,
        const std::function<int(const QoreClass*, const TypedHashDecl*)>& f);

#include "qore/intern/QoreParseTypeInfo.h"

#endif // _QORE_QORETYPEINFO_H
