/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    typed_hash_decl_private.h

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

#ifndef _QORE_INTERN_TYPED_HASH_DECL_PRIVATE_H

#define _QORE_INTERN_TYPED_HASH_DECL_PRIVATE_H

#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/QoreDeferredRelease.h"
#include "qore/intern/QoreDebugLiveCount.h"
#include "qore/intern/QoreRetryableOnce.h"

#include <algorithm>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class typed_hash_decl_private;

//! the number of runtime hashdecls that exist now (qore#2152)
DLLLOCAL extern std::atomic<uint64_t> qore_runtime_hashdecl_count;

//! the counter of the runtime hashdecls that a Program created and that exist now, or nullptr for no Program (qore#8764)
/** The counter belongs to the Program and is shared with each of its runtime hashdecls, which outlive the Program when
    a value keeps one, so there is no process-wide registry to lock (nor to make fork-safe): the count is an atomic
    that the Program and its hashdecls keep alive
*/
DLLLOCAL std::shared_ptr<std::atomic<uint64_t>> qore_program_runtime_hashdecl_counter(QoreProgram* pgm);
class NamedScope;

DLLLOCAL const typed_hash_decl_private* parse_get_hashdecl_type_param_context();

//! sets the generic hashdecl whose type parameters the types parsed name, or none (nullptr), for its lifetime
class HashDeclTypeParamContextHelper {
public:
    DLLLOCAL HashDeclTypeParamContextHelper(const typed_hash_decl_private* n_context);
    DLLLOCAL ~HashDeclTypeParamContextHelper();

private:
    const typed_hash_decl_private* old_context;
};

//! hides the type parameters of the code being parsed while a declaration is initialized on demand (qore#7136)
/** A class, a hashdecl, a constant or a static class variable can be initialized when parsed code first uses it, for
    example when a generic function accesses a member of an object of a class, or the value of a constant; the types
    in the declaration must name only the type parameters of the declaration itself (set by its own initialization),
    not those of the generic function, closure or hashdecl parsed around it, or a type declared as \c *T would name the
    function's type parameter \c T, which no receiver of the declaration substitutes
*/
class DeclarationTypeParamScopeHelper {
public:
    DLLLOCAL DeclarationTypeParamScopeHelper(const QoreClass* shared_owner = nullptr, const char* kind = nullptr,
            const char* name = nullptr);
    DLLLOCAL ~DeclarationTypeParamScopeHelper();
    DLLLOCAL static const DeclarationTypeParamScopeHelper* getSharedDeclaration(const QoreClass* cls);
    DLLLOCAL const char* getKind() const { return kind; }
    DLLLOCAL const char* getName() const { return name; }

private:
    const DeclarationTypeParamScopeHelper* previous;
    const QoreClass* shared_owner;
    const char* kind;
    const char* name;
    UserSignatureTypeParamContextHelper signature_context;
    HashDeclTypeParamContextHelper hashdecl_context;
};

class HashDeclMemberInfo : public QoreMemberInfoBase {
public:
    DLLLOCAL HashDeclMemberInfo(const QoreProgramLocation* loc, const QoreTypeInfo* n_typeInfo = nullptr,
            QoreParseTypeInfo* n_parseTypeInfo = nullptr, QoreValue e = QoreValue())
            : QoreMemberInfoBase(loc, n_typeInfo, n_parseTypeInfo, e) {
    }

    DLLLOCAL HashDeclMemberInfo(const HashDeclMemberInfo& old) : QoreMemberInfoBase(old), init(old.init),
            unfinished(old.unfinished), unfinished_default(old.unfinished_default),
            default_receiver_type_info(old.default_receiver_type_info) {
        assert(!old.initializing);
    }

    DLLLOCAL bool equal(const HashDeclMemberInfo& other) const;

    DLLLOCAL int parseInit(const char* name, bool priv);

    //! marks the member as already parse-initialized, so that parseInit() becomes a no-op
    /** used for members deserialized from an AOT binary: the type is already resolved and any
        default-value expression tree was reconstructed in its post-parse-init form by the AOT
        expression readers, which must not be parse-initialized a second time
    */
    DLLLOCAL void setParseInitDone() {
        assert(!init);
        assert(!parseTypeInfo);
        init = true;
    }

    DLLLOCAL HashDeclMemberInfo* instantiate(const QoreTypeInfo* receiver_type_info) const;

    //! returns true if parseInit() has not been called for the member, or has not returned yet
    /** Only for a member of a hashdecl that is being initialized: the members of a builtin hashdecl are never initialized
    */
    DLLLOCAL bool isInitPending() const {
        return !init || initializing;
    }

    //! returns the member of an instantiation that is made before the type and the default value are resolved
    /** The member has the type only if it is known already, and has no default value; see finish()
    */
    DLLLOCAL HashDeclMemberInfo* instantiateUnfinished(const QoreTypeInfo* receiver_type_info) const;

    //! returns true for a member made with instantiateUnfinished() until finish() is called
    DLLLOCAL bool isUnfinished() const {
        return unfinished;
    }

    //! gives a member made with instantiateUnfinished() the type and the default value of the generic hashdecl's member
    /** @param base the member of the generic hashdecl, which has been initialized
        @param receiver_type_info the type of the instantiation
        @param take_default if the default value can be used; false if the generic hashdecl has an error

        If this throws an exception, the member is unfinished as before
    */
    DLLLOCAL void finish(const HashDeclMemberInfo& base, const QoreTypeInfo* receiver_type_info, bool take_default);

    //! returns true if the default value is code to evaluate, or is not known yet (see instantiateUnfinished())
    DLLLOCAL bool initIsCode() const {
        return unfinished_default || QoreMemberInfoBase::initIsCode();
    }

    //! returns true if the type or the default value of the member is still as it was parsed
    /** So for a member declared in source until parseInit() is called; the default value can then be a node that cannot
        be evaluated and does not say so (the name of a constant)
    */
    DLLLOCAL bool isParsePending() const;

    //! sets the default value of a member that was added without it, which it takes over
    /** used for the expression default values of the members of a hashdecl deserialized from an AOT binary, which are
        read after the members are added (qore#7493)

        @param e the default value, which the member takes over
        @param receiver_type_info the type of the instantiation of a generic hashdecl whose member this is, or nullptr
        (see getDefaultReceiverTypeInfo())
    */
    DLLLOCAL void setDeferredDefault(QoreValue e, const QoreTypeInfo* receiver_type_info = nullptr) {
        assert(!exp);
        exp = e;
        if (exp) {
            default_receiver_type_info = receiver_type_info;
        }
    }

    //! Returns the type that the default value of the member is evaluated with as the receiver, or nullptr
    /** The member of an instantiation of a generic hashdecl (HD<string> of HD<X>) shares the initializer of the
        generic hashdecl, whose types can name its type parameters (new hash<HD2<X, int>>()); they are the type
        arguments of the instantiation when the initializer is evaluated with its type as the receiver (qore#6240)
    */
    DLLLOCAL const QoreTypeInfo* getDefaultReceiverTypeInfo() const {
        return default_receiver_type_info;
    }

private:
    //! makes an unfinished member; see instantiateUnfinished()
    DLLLOCAL HashDeclMemberInfo(const HashDeclMemberInfo& base, const QoreTypeInfo* receiver_type_info);

    //! has parseInit() been called on this member?
    bool init = false;
    //! true while parseInit() runs for this member
    bool initializing = false;
    //! true for the member of an instantiation until finish() is called
    bool unfinished = false;
    //! true if finish() gives the member a default value
    bool unfinished_default = false;
    //! the type of the instantiation of a generic hashdecl whose member this is, if it has a default value
    const QoreTypeInfo* default_receiver_type_info = nullptr;

private:
    QORE_DEBUG_LIVE_COUNTER(QDLT_HASHDECL_MEMBER);
};

typedef QoreMemberMapBase<HashDeclMemberInfo> HashDeclMemberMap;

class typed_hash_decl_private {
    template <class> friend class QoreTypeOwnerOf;
friend class typed_hash_decl_member_iterator;
friend class TypedHashDecl;
friend class QoreTombstoneBuilder;
public:
    //! creates a hashdecl declared in the current Program, which is its source Program
    /** A thread unknown to Qore, on which a binary module can make an instance of a generic hashdecl (which then sets
        its source Program itself), has none (qore#8866)
    */
    DLLLOCAL typed_hash_decl_private(const QoreProgramLocation* loc) : loc(loc), orig(this) {
        assignModule();
        setSourceProgram(qore_thread_current_program_if_any());
    }

    DLLLOCAL typed_hash_decl_private(const QoreProgramLocation* loc, const char* n, const char* p,
            TypedHashDecl* thd) :
            loc(loc), name(n), path(p), thd(thd), orig(this),
            typeInfo(new QoreHashDeclTypeInfo(thd, n, p, instance_serial)),
            orNothingTypeInfo(new QoreHashDeclOrNothingTypeInfo(thd, n, p, instance_serial)) {
        assignModule();
    }

    DLLLOCAL typed_hash_decl_private(const typed_hash_decl_private& old, TypedHashDecl* thd);

    DLLLOCAL ~typed_hash_decl_private() {
        assert(!refs.reference_count());
        if (runtime_decl) {
            --qore_runtime_hashdecl_count;
            if (runtime_pgm_count) {
                --*runtime_pgm_count;
            }
        }
        // the parent and the source that it held without a reference as a member of a group are referenced again, as
        // they are released below (qore#8817)
        qore_type_owner_destroying(&type_owner);
        releaseDependencies();
        // the next hashdecl allocated can reuse these addresses
        qore_purge_derived_types(thd, typeInfo, orNothingTypeInfo);
        // method dispatch caches keyed by these type pointers must miss from now on
        qore_bump_method_dispatch_epoch();
        delete typeInfo;
        delete orNothingTypeInfo;
        delete parse_parent;
        for (const CodeInitMembers* i = code_init_lists.load(std::memory_order_acquire); i;) {
            std::unique_ptr<const CodeInitMembers> p(i);
            i = p->next;
        }
        if (!dynamic_paths) {
            delete location_path.load(std::memory_order_relaxed);
        }
        while (dynamic_paths) {
            std::unique_ptr<DynamicPath> p(dynamic_paths);
            dynamic_paths = p->next;
        }
        // the declarations named by this hashdecl's member types are no longer kept for it (issue #5790)
        qore_type_owner_destroyed(&type_owner);
        // last, after the source, which names them as well (qore#7533)
        releaseCopyModuleNames();
    }

    // QoreTypeOwner (issue #5790)
    DLLLOCAL const void* getTypeOwnerKey() const {
        return thd;
    }

    DLLLOCAL const QoreTypeInfo* getTypeOwnerType() const {
        return typeInfo;
    }

    DLLLOCAL const QoreTypeInfo* getTypeOwnerOrNothingType() const {
        return orNothingTypeInfo;
    }

    DLLLOCAL int getTypeOwnerReferenceCount() const {
        return refs.reference_count();
    }

    DLLLOCAL bool isTypeOwnerSystem() const {
        return sys && !copied && !program_local.load(std::memory_order_acquire);
    }

    //! Marks an original builtin hashdecl as owned by the Program to whose namespace it is added, with the instances of
    //! a generic hashdecl made before; returns true if it was marked now and adds the types of the hashdecls marked to
    //! \a marked_types (qore#7540)
    DLLLOCAL bool setProgramLocal(type_vec_t& marked_types, std::vector<QoreTypeOwner*>& marked_owners);

    //! An original builtin hashdecl that is not one of the static system namespace (Qore::) or a tombstone (nor a
    //! concrete declaration of one): a binary module's (qore#7533)
    /** Decided by ownership, not by the module context of its creation: a binary module can create builtin
        declarations after its initialization, with no module context or with that of a user module being parsed
    */
    DLLLOCAL bool isTypeOwnerModule() const {
        return isTypeOwnerSystem() && !not_module_decl;
    }

    //! A retired hashdecl keeps its members, its parent and its source, as the type checks compare them
    DLLLOCAL bool keepsTypeOwnerMembers() const {
        return true;
    }

    //! Closes the cache of the concrete declarations: one made from now on belongs to what references it
    DLLLOCAL void retireTypeOwner() {
        closeCaches();
    }

    //! Returns the type owner of the generic hashdecl of a concrete declaration; a copy keeps its source, which keeps it
    DLLLOCAL QoreTypeOwner* getTypeOwnerGeneric() const {
        return parameterized_base && !copy_source
            ? &const_cast<typed_hash_decl_private*>(get(*parameterized_base))->type_owner
            : nullptr;
    }

    DLLLOCAL void freeTypeOwner() {
        assert(!refs.reference_count());
        delete thd;
    }

    //! The declarations named by the member types
    /** A copy references the binary module declarations that they name itself (copy_module_names), so they are not
        listed for it (qore#7533)
    */
    DLLLOCAL void getTypeOwnerNames(std::vector<QoreTypeOwner*>& names) const {
        for (auto& i : members.member_list) {
            if (i.second) {
                qore_type_owner_add_name(names, i.second->getTypeInfo(), &type_owner, !copied);
                // the declarations of the types of the initializer (issue #6419)
                for (QoreTypeOwner* o : i.second->init_base_owners) {
                    if (o != &type_owner) {
                        names.push_back(o);
                    }
                }
            }
        }
        if (!copied) {
            addBuiltinParentModuleNames(names);
        }
    }

    //! Nothing: a Program names a copy of a module's hashdecl, which keeps what its members name itself
    //! (copy_module_names); an original that a module class's types name is not walked in turn (qore#7533)
    DLLLOCAL void getTypeOwnerModuleSignatureNames(std::vector<QoreTypeOwner*>& names) const {
    }


    //! The parent and the source of a copy
    DLLLOCAL void getTypeOwnerHeldRefs(std::vector<QoreTypeOwner*>& refs) const {
        if (parentHashDecl) {
            refs.push_back(&const_cast<typed_hash_decl_private*>(get(*parentHashDecl))->type_owner);
        }
        if (copy_source) {
            refs.push_back(&copy_source->type_owner);
        }
        refs.insert(refs.end(), copy_module_names.begin(), copy_module_names.end());
    }

    DLLLOCAL void refTypeOwner() {
        ref();
    }

    DLLLOCAL void derefTypeOwner() {
        deref();
    }

    DLLLOCAL TypedHashDecl* newTypedHashDecl(const char* n) {
        assert(name.empty());
        assert(!thd);
        name = n;
        path = get_ns_path(n);
        thd = new TypedHashDecl(this);
        return thd;
    }

    //! Returns true if \a other is the same declaration, or a declaration with the same name, path and members
    /** The members are the same if they have the same names in the same order and the same types, as far as the types
        can be told apart: a hashdecl can refer to itself through the types of its members
    */
    DLLLOCAL bool equal(const typed_hash_decl_private& other) const {
        // Imported/copied hashdecls keep the same original declaration pointer.
        // Treat that as identity before structural comparison so AOT/module load
        // ordering cannot make copies of the same declaration temporarily diverge.
        if (orig == other.orig) {
            return true;
        }
        return equalDeclaration(other);
    }

    DLLLOCAL bool parseEqual(const typed_hash_decl_private& other) const {
        const_cast<typed_hash_decl_private*>(this)->parseInit();
        return equal(other);
    }

    DLLLOCAL const QoreTypeInfo* getTypeInfo(bool or_nothing = false) const {
        return or_nothing ? orNothingTypeInfo : typeInfo;
    }

    DLLLOCAL bool isPublic() const {
        return pub;
    }

    //! Returns true if the hashdecl is exported when the Program it belongs to is imported as a module
    /** A public hashdecl that the Program inherited from its parent is not, as an inherited class is not (qore#9051)
    */
    DLLLOCAL bool isUserPublic() const {
        return pub && !sys && !inherited;
    }

    //! Marks the hashdecl as copied into its Program from the Program's parent, which then does not export it
    /** Set on the list's own copy before the Program can be used (qore#9051)
    */
    DLLLOCAL void setInherited() {
        inherited = true;
    }

    DLLLOCAL void setPublic() {
        assert(!pub);
        pub = true;
    }

    DLLLOCAL void setPrivate() {
        assert(pub);
        pub = false;
    }

    DLLLOCAL bool isSystem() const {
        return sys;
    }

    DLLLOCAL bool isReexport() const {
        return reexport;
    }

    DLLLOCAL void setReexport(bool v = true) {
        reexport = v;
    }

    DLLLOCAL const typed_hash_decl_private* getOrig() const {
        return orig;
    }

    DLLLOCAL void ref() const {
        refs.ROreference();
    }

    DLLLOCAL bool deref() {
        if (!thd) {
            if (refs.ROdereference()) {
                delete this;
            }
            return true;
        }
        return refs.derefShared() ? false : derefLast();
    }

    //! Releases a reference that can be the last one, and the hashdecl if it is (see deref())
    /** Not inline, so that the release of a reference that is not the last one costs no more than before
        (issue #5790)

        @return true if it was the last reference
    */
    DLLLOCAL bool derefLast();

    DLLLOCAL int parseInit();

    //! Initializes a hashdecl of an AOT binary once the parents of all hashdecls are set
    /** The commit of a source that is compiled against the binary, or a parameterized form made from the hashdecl, can
        have initialized it before its parent had a parent itself: the check for members that a parent has as well is
        made again then.

        @return 0 if there was no error, also in an initialization before this call, -1 if there was one
    */
    DLLLOCAL int parseInitLoaded();

    //! raises a parse error for each member that a parent has as well; returns -1 if there is one, 0 if not
    DLLLOCAL int parseCheckShadowedMembers() const;

    DLLLOCAL int parseInitHashDeclInitialization(const QoreProgramLocation* loc, QoreParseContext& parse_context,
            QoreParseListNode* args, bool& runtime_check) const;

    //! Finds a hashdecl whose initializers can run code when a value is converted to a type, or a hash of it is made
    /** The hashdecls that the type names are searched: those of the elements of a list or hash, and those of the types
        of the members of a hashdecl and of its parents.  Each is initialized first, so that an initializer that its
        initialization folds to a value is one.  The values of the members are not known here: a type that names a
        hashdecl with an initializer that is code is found also if each value has all members.

        A hashdecl that is being initialized can have members or a parent that are not resolved yet: a value cannot be
        checked against them, and the initializers that they lead to are not known, so it is found as well.

        @param type_info the type; can be nullptr
        @param reason what was found in the hashdecl, to follow its name in a message: the first member with an
        initializer that is not a value or, if there is none, the first member or parent that is not resolved yet, or
        that the hashdecl itself is not complete (see isUnfinished())
        @param empty_hash if true, the value is a hash without elements: the type of the values of a hash that
        \a type_info names itself is left out, unless the type of a member or of an element leads back to \a type_info

        @return the hashdecl that the type names, or nullptr if there is none
    */
    DLLLOCAL static const TypedHashDecl* findInitializationCode(const QoreTypeInfo* type_info, std::string& reason,
            bool empty_hash = false);

    //! Records the conversion to a type, or the instantiation of it, in an expression that may not use user code
    /** Only if it can run the initializers of a hashdecl (qore#9207); see findInitializationCode()
    */
    DLLLOCAL static void parseRecordUserCode(const QoreTypeInfo* type_info, QoreParseContext& parse_context);

    //! Records a call with the type of a generic class as its receiver, in an expression that may not use user code
    /** The arguments of the call are converted to the types of the parameters, which can be made of the type arguments
        of the receiver: each is checked as by parseRecordUserCode()

        @param receiver the type of the receiver; can be nullptr or a type without type arguments
    */
    DLLLOCAL static void parseRecordReceiverUserCode(const QoreTypeInfo* receiver, QoreParseContext& parse_context);

    DLLLOCAL int parseCheckHashDeclInitialization(const QoreProgramLocation* loc, const QoreTypeInfo* expTypeInfo,
            QoreValue exp, const char* context_action, bool& runtime_check, bool strict_check = true) const;

    DLLLOCAL int parseCheckHashDeclAssignment(const QoreProgramLocation* loc, const typed_hash_decl_private& hd,
            const char* context, bool& needs_runtime_check, bool strict_check = true) const;

    DLLLOCAL int parseCheckHashDeclAssignment(const QoreProgramLocation* loc, QoreValue n, const char* context,
            bool& needs_runtime_check, bool strict_check = true) const;

    DLLLOCAL int parseCheckComplexHashAssignment(const QoreProgramLocation* loc, const QoreTypeInfo* vti) const;

    DLLLOCAL QoreHashNode* newHash(const QoreParseListNode* args, bool runtime_check,
        ExceptionSink* xsink, LexicalSemanticPolicy policy) const;

    DLLLOCAL QoreHashNode* newHash(const QoreParseListNode* args, bool runtime_check, ExceptionSink* xsink) const;

    DLLLOCAL QoreHashNode* newHash(const QoreHashNode* init, bool runtime_check, ExceptionSink* xsink, QoreHashNode* rv = nullptr) const;

    DLLLOCAL QoreHashNode* newHash(const QoreHashNode* init, bool runtime_check, ExceptionSink* xsink,
            LexicalSemanticPolicy policy) const;

    DLLLOCAL QoreHashNode* newHash(const QoreHashNode* init, const QoreHashNode* overrides, bool runtime_check,
            ExceptionSink* xsink) const;

    DLLLOCAL QoreHashNode* newHash(const QoreHashNode* init, const QoreHashNode* overrides, bool runtime_check,
            ExceptionSink* xsink, LexicalSemanticPolicy policy) const;

    template <bool Lexical>
    DLLLOCAL QoreHashNode* newHashWithOverridesImpl(const QoreHashNode* init, const QoreHashNode* overrides,
            bool runtime_check, ExceptionSink* xsink, LexicalSemanticPolicy policy) const;

    DLLLOCAL QoreHashNode* newHashFromTemporary(QoreHashNode* init, bool runtime_check,
            ExceptionSink* xsink, bool values_prechecked = false,
            bool layout_prechecked = false) const;

    //! Initializes the members of a hash of the hashdecl
    /** A member initializer that is code of a Program that must be entered (see needsInitEntry()) is evaluated with
        that Program kept; the usual case, a hashdecl that needs nothing, is tested with one load
    */
    DLLLOCAL int initHash(QoreHashNode* h, const QoreHashNode* init, ExceptionSink* xsink) const {
        if (__builtin_expect(!hier_code_init.load(std::memory_order_relaxed), 1)) {
            return initHashDirect(h, init, xsink);
        }
        return initHashChecked(h, init, nullptr, false, false, xsink);
    }

    //! see initHash(QoreHashNode*, const QoreHashNode*, ExceptionSink*)
    DLLLOCAL int initHash(QoreHashNode* h, const QoreHashNode* init, const QoreHashNode* overrides,
            ExceptionSink* xsink) const {
        if (__builtin_expect(!hier_code_init.load(std::memory_order_relaxed), 1)) {
            return initHashDirect(h, init, overrides, xsink);
        }
        return initHashChecked(h, init, overrides, false, false, xsink);
    }

    //! see initHash(QoreHashNode*, const QoreHashNode*, ExceptionSink*); the values given are those in the hash
    DLLLOCAL int initHashInPlace(QoreHashNode* h, ExceptionSink* xsink, bool values_prechecked = false) const {
        if (__builtin_expect(!hier_code_init.load(std::memory_order_relaxed), 1)) {
            return initHashInPlaceDirect(h, xsink, values_prechecked);
        }
        return initHashChecked(h, nullptr, nullptr, true, values_prechecked, xsink);
    }

    DLLLOCAL void appendAssignmentContext(ExceptionSink* xsink) const {
        xsink->appendLastDescription(" (while assigning to hashdecl '%s')", name.c_str());
    }

    DLLLOCAL int runtimeAssignKey(const char* key, ValueHolder& val, ExceptionSink* xsink) const {
        const HashDeclMemberInfo* mem = findMember(key);
        if (!mem) {
            if (xsink) {
                xsink->raiseException("HASHDECL-KEY-ERROR", "cannot assign unknown key '%s' to hashdecl '%s'", key,
                    name.c_str());
            }
            return -1;
        }
        // the outcome must reflect only this type check; see ScopedTypeCheckSink
        ScopedTypeCheckSink ts(xsink);
        QoreTypeInfo::acceptInputKey(mem->getTypeInfo(), key, *val, *ts);
        if (ts.raised()) {
            appendAssignmentContext(*ts);
            return -1;
        }
        return 0;
    }
    DLLLOCAL int runtimeAssignKey(const char* key, ValueHolder& val, ExceptionSink* xsink, LexicalSemanticPolicy policy) const {
        const HashDeclMemberInfo* mem = findMember(key);
        if (!mem) {
            if (xsink) {
                xsink->raiseException("HASHDECL-KEY-ERROR", "cannot assign unknown key '%s' to hashdecl '%s'", key,
                    name.c_str());
            }
            return -1;
        }
        // the outcome must reflect only this type check; see ScopedTypeCheckSink
        ScopedTypeCheckSink ts(xsink);
        QoreTypeInfo::acceptInputKey(mem->getTypeInfo(), key, *val, *ts, policy);
        if (ts.raised()) {
            appendAssignmentContext(*ts);
            return -1;
        }
        return 0;
    }

    DLLLOCAL int parseCheckMemberAccess(const QoreProgramLocation* loc, const char* mem,
            const QoreTypeInfo*& memberTypeInfo, int pflag) const;

    //! Returns the member of the name, which can be inherited, or nullptr if there is none, without raising an error
    /** The types of the members are resolved first, as by parseCheckMemberAccess()
    */
    DLLLOCAL const HashDeclMemberInfo* parseFindMember(const char* mem) const {
        const_cast<typed_hash_decl_private*>(this)->parseInit();
        return findMember(mem);
    }

    //! Calls the function for each member declared in this hashdecl itself; see forEachMember()
    template <typename F>
    DLLLOCAL int forEachLocalMember(F& f) const {
        for (auto& i : members.member_list) {
            if (int rc = f(i.first, i.second)) {
                return rc;
            }
        }
        return 0;
    }

    //! Calls the function for each member, including inherited members, parent members first
    /** The chain of parents is walked iteratively, as it can be as long as the code declares it (issue #6047)

        @param f called with the member name and info; returning non-zero stops the iteration

        @return the non-zero value returned by \a f, or 0 if every member was visited
    */
    template <typename F>
    DLLLOCAL int forEachMember(F&& f) const {
        if (!parentHashDecl) {
            return forEachLocalMember(f);
        }
        std::vector<const typed_hash_decl_private*> chain;
        for (const typed_hash_decl_private* p = this; p;
                p = p->parentHashDecl ? get(*p->parentHashDecl) : nullptr) {
            chain.push_back(p);
        }
        for (auto i = chain.rbegin(), e = chain.rend(); i != e; ++i) {
            if (int rc = (*i)->forEachLocalMember(f)) {
                return rc;
            }
        }
        return 0;
    }

    //! Returns the member, which can be inherited, or nullptr if there is none
    /** The chain of parents is walked iteratively (see forEachMember()) */
    DLLLOCAL const HashDeclMemberInfo* findMember(const char* m) const {
        for (const typed_hash_decl_private* p = this; p;
                p = p->parentHashDecl ? get(*p->parentHashDecl) : nullptr) {
            if (const HashDeclMemberInfo* mi = p->members.find(m)) {
                return mi;
            }
        }
        return nullptr;
    }

    DLLLOCAL bool matchesLiteralMemberOrder(
            const std::vector<std::string>& keys) const;

    //! Return a stable direct-member ordinal, or -1 for inherited/unknown members.
    DLLLOCAL int getDirectMemberOffset(const char* key) const;

    DLLLOCAL void parseAdd(std::pair<char*, HashDeclMemberInfo*> pair) {
        members.addNoCheck(pair);
    }

    DLLLOCAL void addTypeParameter(const char* param, const char* default_type = nullptr) {
        type_params.emplace_back(param, default_type);
    }

    DLLLOCAL void addTypeParameter(const char* param, const char* default_type, const char* bound_type) {
        type_params.emplace_back(param, default_type, bound_type);
    }

    DLLLOCAL bool hasTypeParams() const {
        return !type_params.empty();
    }

    DLLLOCAL size_t getTypeParamCount() const {
        return type_params.size();
    }

    DLLLOCAL const char* getTypeParamName(size_t i) const {
        assert(i < type_params.size());
        return type_params[i].name.c_str();
    }

    DLLLOCAL const char* getTypeParamDefaultType(size_t i) const {
        assert(i < type_params.size());
        return type_params[i].getDefaultType();
    }

    DLLLOCAL const char* getTypeParamBoundType(size_t i) const {
        assert(i < type_params.size());
        return type_params[i].getBoundType();
    }

    DLLLOCAL size_t getTypeParamRequiredCount() const {
        for (size_t i = 0, e = type_params.size(); i < e; ++i) {
            if (type_params[i].hasDefault()) {
                return i;
            }
        }
        return type_params.size();
    }

    //! Adds the concrete declarations of this generic hashdecl that its cache holds, referenced (issue #6419)
    /** For the tombstones made while every declaration of a deleted Program is alive (QoreTypeOwnerBatch); the caller
        releases the references
    */
    DLLLOCAL void getTypeOwnerCachedDecls(std::vector<QoreTypeOwner*>& owners) const {
        std::lock_guard<std::mutex> lock(cacheLock());
        for (auto& i : parameterized_hashdecl_cache) {
            typed_hash_decl_private* p = get(*i.second);
            p->ref();
            owners.push_back(&p->type_owner);
        }
    }

    DLLLOCAL bool isParameterizedHashDecl() const {
        return parameterized_base;
    }

    DLLLOCAL const TypedHashDecl* getParameterizedBase() const {
        return parameterized_base;
    }

    DLLLOCAL const std::vector<const QoreTypeInfo*>& getTypeArgs() const {
        return type_args;
    }

    //! Returns the declaration for the type arguments, which is made with the declarations that its members name
    /** @return nullptr if the number of type arguments is wrong, or if a declaration that a member names cannot be made
        within the stack of the thread: nothing incomplete is kept then, and another call can make the declaration.  A
        declaration whose members name no generic hashdecl with their type parameters is always made.
    */
    DLLLOCAL const TypedHashDecl* getParameterizedHashDecl(
            const std::vector<const QoreTypeInfo*>& args) const;

    //! Makes the declaration for the type arguments; see getParameterizedHashDecl()
    DLLLOCAL const TypedHashDecl* makeParameterizedHashDecl(
            const std::vector<const QoreTypeInfo*>& args) const;

    //! Sets the parent and the members of a declaration for type arguments from those of its generic hashdecl
    /** While the generic hashdecl is being initialized, the declaration takes over only what is resolved already; it is
        unfinished then (see isUnfinished())
    */
    DLLLOCAL void instantiateMembers(const typed_hash_decl_private& base);

    //! Returns true for a declaration for type arguments whose generic hashdecl is still being initialized
    /** It was made in parseInit() of the generic hashdecl, ex: for the type of one of its members, and has all its
        members by name, but not yet the parent, or the types and the default values, that were not resolved then.  It
        gets them in place at the end of that parseInit().  Until then no hash of it can be made, and nothing that
        depends on its members is stored in a type or a hashdecl (see initInProgress()).

        A declaration whose parent is unfinished is not unfinished itself.
    */
    DLLLOCAL bool isUnfinished() const {
        return unfinished;
    }

    //! Returns true while this thread initializes a hashdecl (see parseInit())
    /** What is derived from the members of hashdecls is not final then, and must not be stored.

        The count of the thread is enough for the threads that parse or enter the Program: an unfinished declaration is
        in the cache of a generic hashdecl that is initialized with the parse lock of its Program held, no thread can
        enter the Program during the parse, and no user code runs for the value of a constant before the parse is
        committed
    */
    DLLLOCAL static bool initInProgress();

    //! Returns the type of the declaration for the type arguments, or a type that accepts no value if the stack is used
    DLLLOCAL const QoreTypeInfo* getParameterizedTypeInfo(const std::vector<const QoreTypeInfo*>& args,
            bool or_nothing = false) const {
        if (const TypedHashDecl* hd = getParameterizedHashDecl(args)) {
            return hd->getTypeInfo(or_nothing);
        }
        // the declaration could not be made within the stack of this thread
        const typed_hash_decl_private* base = parameterized_base ? get(*parameterized_base) : this;
        return args.size() == base->type_params.size() ? qore_get_type_beyond_stack() : nullptr;
    }

    //! Returns true if the hashdecl has the member, which can be inherited
    /** The chain of parents is walked iteratively (see forEachMember()) */
    DLLLOCAL bool hasMember(const char* name) const {
        for (const typed_hash_decl_private* p = this; p;
                p = p->parentHashDecl ? get(*p->parentHashDecl) : nullptr) {
            if (p->members.inList(name)) {
                return true;
            }
        }
        return false;
    }

    DLLLOCAL void setSystemPublic() {
        assert(!sys);
        assert(!pub);
        sys = true;
        pub = true;
    }

    DLLLOCAL const char* getName() const {
        return name.c_str();
    }

    DLLLOCAL const char* getPath() const {
        if (!dynamic_path_frozen.load(std::memory_order_acquire)) {
            uint64_t cur_gen = qore_decl_location_generation.load(std::memory_order_acquire);
            if (path_generation.load(std::memory_order_acquire) != cur_gen) {
                refreshParameterizedPath();
            }
        }
        const std::string* loc = location_path.load(std::memory_order_acquire);
        return loc ? loc->c_str() : path.c_str();
    }

    //! Returns the dynamically refreshed type-info path for a parameterized hashdecl, or nullptr if unchanged / non-parameterized (qore#8847)
    DLLLOCAL const char* getDynamicTypeInfoPath(bool or_nothing) const {
        if (!parameterized_base) {
            return nullptr;
        }
        if (!dynamic_path_frozen.load(std::memory_order_acquire)) {
            uint64_t cur_gen = qore_decl_location_generation.load(std::memory_order_acquire);
            if (path_generation.load(std::memory_order_acquire) != cur_gen) {
                refreshParameterizedPath();
            }
        }
        const std::string* loc = (or_nothing ? or_nothing_type_info_path : type_info_path)
            .load(std::memory_order_acquire);
        return loc ? loc->c_str() : nullptr;
    }

    //! Sets the located path on this hashdecl and its type info once its namespace takes its location (qore#8847)
    DLLLOCAL void setLocationPath(const std::string& ns_path);

    //! Freezes dynamic path refresh before the generic base or a type argument can be destroyed (qore#8847)
    DLLLOCAL void freezeDynamicPath() const;

    DLLLOCAL const TypedHashDecl* getHashDecl() const {
        return thd;
    }

    DLLLOCAL const std::string& getNameStr() const {
        return name;
    }

    DLLLOCAL const QoreProgramLocation* getParseLocation() const {
        return loc;
    }

    DLLLOCAL static typed_hash_decl_private* get(TypedHashDecl& hashdecl) {
        return hashdecl.priv;
    }

    DLLLOCAL static const typed_hash_decl_private* get(const TypedHashDecl& hashdecl) {
        return hashdecl.priv;
    }

    //! Marks a builtin hashdecl that belongs to no binary module and the concrete declarations that it has made
    //! (qore#7533)
    /** A hashdecl of the static system namespace (Qore::), marked when the namespace has been built, or a tombstone
        hashdecl, marked when it is created, before it is shared with another thread; see isTypeOwnerModule().  A
        concrete declaration made before (such as KeyValueInfo<auto>, made while the namespace is built) is marked
        here; one made after copies the flag from its generic (getParameterizedHashDecl()), as a concrete declaration
        does not reference its generic, which a binary module's can outlive
    */
    DLLLOCAL void setNotModuleDecl() {
        not_module_decl = true;
        std::lock_guard<std::mutex> lock(cacheLock());
        for (auto& i : parameterized_hashdecl_cache) {
            get(*i.second)->not_module_decl = true;
        }
    }

    DLLLOCAL void addMember(const char* name, const QoreTypeInfo* memberTypeInfo, QoreValue init_val) {
        // a runtime hashdecl is changed only with addRuntimeMember(), and not at all once it is sealed: refused here
        // in every build, as this method has no exception sink to report it with
        if (runtime_decl) {
            return;
        }
        assert(!members.find(name));
        addMemberIntern(name, memberTypeInfo, init_val);
    }

    DLLLOCAL void addMemberIntern(const char* name, const QoreTypeInfo* memberTypeInfo, QoreValue init_val) {
        members.addNoCheck(std::make_pair(strdup(name), new HashDeclMemberInfo(&loc_builtin, memberTypeInfo, nullptr, init_val)));
        invalidateCodeInitCache();
    }

    //! adds a member of a runtime hashdecl, which keeps the declarations that its type refers to (qore#2152)
    /** Refused with an exception, in every build, unless this is a runtime hashdecl that is not sealed yet, and the
        name is not empty and not a member already; nothing is changed then.
    */
    DLLLOCAL int addRuntimeMember(const char* name, const QoreTypeInfo* memberTypeInfo, ExceptionSink* xsink) {
        if (!runtime_decl) {
            xsink->raiseException("HASHDECL-ERROR", "cannot add member '%s' to hashdecl '%s' with addRuntimeMember(): it "
                "is not a runtime hashdecl", name ? name : "", this->name.c_str());
            return -1;
        }
        if (runtime_sealed) {
            xsink->raiseException("HASHDECL-ERROR", "cannot add member '%s' to runtime hashdecl '%s': it is sealed",
                name ? name : "", this->name.c_str());
            return -1;
        }
        if (!name || !*name) {
            xsink->raiseException("HASHDECL-ERROR", "cannot add a member with an empty name to runtime hashdecl '%s'",
                this->name.c_str());
            return -1;
        }
        if (members.find(name)) {
            xsink->raiseException("HASHDECL-ERROR", "runtime hashdecl '%s' has a member '%s' already",
                this->name.c_str(), name);
            return -1;
        }
        runtime_member_decl_refs.add(memberTypeInfo);
        addMemberIntern(name, memberTypeInfo, QoreValue());
        return 0;
    }

    //! marks a hashdecl just created by TypedHashDecl::createRuntime() as a runtime hashdecl
    /** A runtime hashdecl belongs to no module, also if it is created while a module is loading.
    */
    DLLLOCAL void markRuntime() {
        assert(!runtime_decl && !members.size());
        // the Program whose code creates the hashdecl is the one that the count of the Program is kept for
        runtime_pgm_count = qore_program_runtime_hashdecl_counter(qore_thread_current_program_if_any());
        if (runtime_pgm_count) {
            ++*runtime_pgm_count;
        }
        runtime_decl = true;
        from_module.clear();
        ++qore_runtime_hashdecl_count;
    }

    DLLLOCAL int sealRuntime(ExceptionSink* xsink) {
        if (!runtime_decl) {
            xsink->raiseException("HASHDECL-ERROR", "cannot seal hashdecl '%s': it is not a runtime hashdecl",
                name.c_str());
            return -1;
        }
        if (runtime_sealed) {
            xsink->raiseException("HASHDECL-ERROR", "runtime hashdecl '%s' is sealed already", name.c_str());
            return -1;
        }
        runtime_sealed = true;
        return 0;
    }

    DLLLOCAL bool isRuntime() const {
        return runtime_decl;
    }

    DLLLOCAL void setName(const char* n) {
        name = n;
    }

    DLLLOCAL const HashDeclMemberMap& getMembers() const {
        return members;
    }

    //! Returns the Program that declared the hashdecl and sets \a id to its ID, or returns nullptr for a hashdecl
    //! whose initializers are no code of a Program (see setSourceProgram()); the Program can have been deleted
    DLLLOCAL QoreProgram* getSourceProgram(qore_program_id_t& id) const {
        id = src_pgm_id;
        return src_pgm;
    }

    DLLLOCAL const HashDeclMemberInfo* findLocalMember(const char* name) const {
        return members.find(name);
    }

    //! sets the default value of the local member \a name of a hashdecl deserialized from an AOT binary (qore#7493)
    /** The expression default values of the members are read after the members are added, when the functions, global
        variables, static class members and methods that they can reference are registered; the instantiations of a
        generic hashdecl made before then, whose members share the initializers of the hashdecl (see
        HashDeclMemberInfo::instantiate()), take the default value too

        @param name the name of the member, which must have no default value
        @param val the default value, which the member takes over
    */
    DLLLOCAL void setAOTMemberDefault(const char* name, QoreValue val) {
        ValueHolder holder(val, nullptr);
        HashDeclMemberInfo* mi = members.find(name);
        assert(mi);
        if (!mi || !val) {
            return;
        }
        mi->setDeferredDefault(holder.release());
        // the initializers have changed; the list of those that are code can have been made already, if a value was
        // converted to the hashdecl while its module was being loaded
        invalidateCodeInitCache();
        hier_code_init.store(-1, std::memory_order_relaxed);
        parent_code_init.store(-1, std::memory_order_relaxed);
        if (parameterized_base) {
            // a concrete declaration holds no cache, and its lock is a stripe that its generic's loop below holds
            // (qore#7554)
            return;
        }
        std::lock_guard<std::mutex> lock(cacheLock());
        for (auto& i : parameterized_hashdecl_cache) {
            typed_hash_decl_private* p = get(*i.second);
            HashDeclMemberInfo* imi = p->members.find(name);
            if (imi && !imi->exp) {
                imi->setDeferredDefault(mi->exp.refSelf(), p->thd->getTypeInfo());
                p->invalidateCodeInitCache();
                p->hier_code_init.store(-1, std::memory_order_relaxed);
                p->parent_code_init.store(-1, std::memory_order_relaxed);
            }
        }
    }

    //! The state of the members of a hashdecl that the loader of an AOT binary creates
    enum class LoadState : uint8_t {
        //! the hashdecl has its members
        Done,
        //! the loader adds the members later: a parameterized form is made without a parent and without members
        Pending,
        //! the hashdecl has its members, and the forms made before are given theirs; it is not initialized now
        Completing,
    };

    //! Sets the state of the members of a hashdecl that the loader of an AOT binary creates
    DLLLOCAL void setLoadState(LoadState state) {
        load_state = state;
    }

    //! Gives the parameterized forms that were made before the members existed their parents and members
    /** Called with the state LoadState::Completing for each hashdecl of a load once the members of all of them exist.
        The forms made meanwhile are whole; one of them can still name a form without members, by its type only.

        @param completed the forms to complete are added here with a reference each, which the caller releases

        @return false if there is not enough stack; the caller refuses all forms then
    */
    DLLLOCAL bool completeParameterizedHashDecls(std::vector<const typed_hash_decl_private*>& completed);

    //! Returns true if the parents of the hashdecl lead back to it
    DLLLOCAL bool isInParentCycle() const;

    //! Releases the parents of the hashdecl and of its parameterized forms that are in a cycle of parents
    /** Called for each hashdecl of a load by the loader of an AOT binary, once the forms have their parents: binaries
        compiled apart can close a cycle through a parameterized parent, and the lookups in the parents end only without
        a cycle.  A cycle has a hashdecl of the load or a form of one.

        @return a hashdecl whose parent was released, or nullptr if there is no cycle
    */
    DLLLOCAL const TypedHashDecl* releaseCyclicParents() noexcept;

    //! Lets all parameterized forms accept no value, when the load that creates the hashdecl has failed
    /** Also a form that has its members can name one that has none or that is beyond a limit
    */
    DLLLOCAL void refuseParameterizedHashDecls() noexcept;

    //! Marks the types of a declaration for type arguments if they or what it is made of are beyond a limit
    /** @return false if they are
    */
    DLLLOCAL bool checkTypeLimits();

    DLLLOCAL HashDeclMemberInfo* findLocalMember(const char* name) {
        return members.find(name);
    }

    //! Sets the namespace of the hashdecl and of the concrete declarations of a generic hashdecl, which share it
    //! (see ns_cell)
    DLLLOCAL void setNamespace(qore_ns_private* n) {
        std::lock_guard<std::mutex> al(nsLock());
        if (n) {
            recordNamespaceInfoIntern(n);
        }
        ns_cell->ns.store(n, std::memory_order_release);
    }

    //! Sets the namespace of a copied hashdecl during qore_ns_private copy construction without dereferencing the
    //! half-constructed target namespace \a n; copies stored path/visibility from \a src (qore#8784)
    DLLLOCAL void setNamespaceCopy(qore_ns_private* n, const typed_hash_decl_private& src) {
        std::string src_path;
        bool src_vis = true;
        bool src_has = src.getNamespaceInfo(src_path, src_vis);
        std::lock_guard<std::mutex> al(nsLock());
        if (src_has) {
            ns_cell->ns_path = std::move(src_path);
            ns_cell->ns_visible = src_vis;
            ns_cell->has_ns_info = true;
        }
        ns_cell->ns.store(n, std::memory_order_release);
    }

    //! Refreshes stored namespace path and visibility if the hashdecl is currently in \a n (qore#8784)
    DLLLOCAL void refreshNamespaceInfo(const qore_ns_private* n) {
        std::lock_guard<std::mutex> al(nsLock());
        if (n && ns_cell->ns.load(std::memory_order_relaxed) == n) {
            recordNamespaceInfoIntern(n);
        }
    }

    //! Returns true and copies the stored namespace path (without leading "::") if recorded (qore#8784)
    DLLLOCAL bool getStoredNamespacePath(std::string& out_path) const {
        std::lock_guard<std::mutex> al(nsLock());
        if (!ns_cell->has_ns_info) {
            return false;
        }
        out_path = ns_cell->ns_path;
        return true;
    }

    //! Returns true and writes the namespace path (without leading "::") and export visibility (qore#8784)
    DLLLOCAL bool getNamespaceInfo(std::string& out_path, bool& visible) const;

    //! Records ns_path and ns_visible in ns_cell from \a n; called with nsLock() held (qore#8784)
    DLLLOCAL void recordNamespaceInfoIntern(const qore_ns_private* n);

    //! Refreshes ns_visible (no allocation) when \a n is being destroyed; called with nsLock() held (qore#8784)
    DLLLOCAL void updateNamespaceVisibilityOnDeleteIntern(const qore_ns_private* n) noexcept;

    //! Returns the namespace of the hashdecl, or nullptr, for code that keeps it alive
    /** The parser, which holds the parse lock of the Program that owns the namespace, or code that runs in that
        Program; any other code uses withNamespaceLocked() or enterNamespace() (qore#8591)
    */
    DLLLOCAL const qore_ns_private* getNamespace() const {
        return ns_cell->ns.load(std::memory_order_acquire);
    }

    //! Returns true if the hashdecl has a namespace; the namespace is not dereferenced
    DLLLOCAL bool hasNamespace() const {
        return ns_cell->ns.load(std::memory_order_acquire);
    }

    //! Returns the ID of the Program that owns the namespace of the hashdecl, read under the lock that
    //! namespaceDeleted() takes, or 0 if it has none or one that no Program owns (qore#8866)
    DLLLOCAL qore_program_id_t getNamespaceProgramId() const {
        return qore_type_owner_program_id(this);
    }

    //! Calls \a f with the namespace of the hashdecl, if any, under the lock that namespaceDeleted() takes before the
    //! namespace is destroyed; for code that needs only the namespace's path, its Program or its wrapper (qore#8591)
    /** \a f takes no lock
    */
    template <typename F>
    DLLLOCAL void withNamespaceLocked(F f) const {
        std::lock_guard<std::mutex> al(nsLock());
        if (const qore_ns_private* n = ns_cell->ns.load(std::memory_order_relaxed)) {
            f(*n);
        }
    }

    //! Returns the namespace of the hashdecl, which the caller can dereference while \a h is in scope, or nullptr if
    //! it has none or if the Program that owns it has been deleted (see QoreNamespaceEntry::enterDeclNamespace(),
    //! qore#8591)
    DLLLOCAL qore_ns_private* enterNamespace(QoreNamespaceEntry& h) const;

    //! Invalidates the parent-namespace back-pointer when that namespace is destroyed
    /** A hashdecl can outlive its namespace exactly as a class can (a hash<T> value keeps the
        hashdecl alive while the declaring Program's namespace tree is destroyed), so the
        back-pointer must be cleared rather than left dangling.  It is cleared under the lock under which the readers
        in other threads read it (withNamespaceLocked(), enterNamespace()), and for the concrete declarations of a
        generic hashdecl too, which share it (qore#8591).

        @param n the namespace being destroyed; only cleared if the back-pointer points at it
    */
    DLLLOCAL void namespaceDeleted(const qore_ns_private* n) {
        qore_decl_ns_clear_lock(nsLock(), name.c_str());
        std::lock_guard<std::mutex> al(nsLock(), std::adopt_lock);
        if (n && ns_cell->ns.load(std::memory_order_relaxed) == n) {
            updateNamespaceVisibilityOnDeleteIntern(n);
            ns_cell->ns.store(nullptr, std::memory_order_release);
        }
    }

    DLLLOCAL const char* getModuleName() const {
        return from_module.empty() ? nullptr : from_module.c_str();
    }

    //! Sets the Program that declared the hashdecl, whose code its member initializers are
    /** @param pgm the Program, or nullptr for a hashdecl whose initializers are no code of a Program (builtin
        hashdecls, hashdecls of C++ modules)
    */
    DLLLOCAL void setSourceProgram(QoreProgram* pgm) {
        src_pgm = pgm;
        src_pgm_id = pgm ? pgm->getProgramId() : 0;
    }

    //! returns the Program that declared the hashdecl, or nullptr (see setSourceProgram()); valid only while it is kept
    //! (enterSourceProgram())
    DLLLOCAL QoreProgram* getSourceProgram() const {
        return src_pgm;
    }

    //! Enters the Program that declared the hashdecl, so that it is not deleted while its member initializers run
    /** Called before the first member initializer of the hashdecl is evaluated; the initializers of a parent
        hashdecl are those of its own Program.  See QoreDeclaringProgramHelper.

        @param h the helper that enters the Program and leaves it when it is destroyed
        @param xsink for the \c PROGRAM-ERROR exception raised if the Program has been deleted; may be nullptr

        @return 0 for OK, -1 if the Program has been deleted, in which case the initializers must not be evaluated
    */
    DLLLOCAL int enterSourceProgram(QoreDeclaringProgramHelper& h, ExceptionSink* xsink) const {
        if (!src_pgm) {
            return 0;
        }
        return h.enter(src_pgm, src_pgm_id, src_pgm_module_lifetime, xsink);
    }

    //! returns true if a local member initializer of the hashdecl is code (see HashDeclMemberInfo::initIsCode())
    /** The members do not change once the hashdecl is in use, so the result is computed once; while a module is loaded,
        a member that is added or gets its default value makes it invalid (see invalidateCodeInitCache())
    */
    DLLLOCAL bool hasCodeInit() const {
        int8_t rv = code_init.load(std::memory_order_relaxed);
        if (rv < 0) {
            rv = 0;
            for (auto& i : members.member_list) {
                if (i.second && i.second->initIsCode()) {
                    rv = 1;
                    break;
                }
            }
            if (!initInProgress()) {
                code_init.store(rv, std::memory_order_relaxed);
            }
        }
        return rv;
    }

    //! returns true if a parent has a member initializer that is code
    /** Computed once, as hasCodeInit().  Only a hint, not for a decision about security: a parent whose initializers
        or whose own parent change later does not tell its children
    */
    DLLLOCAL bool parentHasCodeInit() const {
        int8_t rv = parent_code_init.load(std::memory_order_relaxed);
        if (rv < 0) {
            rv = 0;
            for (const typed_hash_decl_private* hd = this; hd->parentHashDecl;) {
                hd = get(*hd->parentHashDecl);
                if (hd->hasCodeInit()) {
                    rv = 1;
                    break;
                }
            }
            if (!initInProgress()) {
                parent_code_init.store(rv, std::memory_order_relaxed);
            }
        }
        return rv;
    }

    //! returns true if the hashdecl or a parent has a member initializer that is code and a source Program
    DLLLOCAL bool hasHierarchyCodeInit() const {
        for (const typed_hash_decl_private* hd = this; hd;
                hd = hd->parentHashDecl ? get(*hd->parentHashDecl) : nullptr) {
            if (hd->src_pgm && hd->hasCodeInit()) {
                return true;
            }
        }
        return false;
    }

    //! returns true if the language's creation of a hash must enter the Programs that declared the hashdecls
    /** True if the hashdecl or a parent is a copy of another Program's hashdecl (one that a Program inherited or
        imported) with member initializers that are code, unless the Programs that declared them have module
        lifetime and it is in effect.  A Program's own hashdecl is created directly by the language only in the code of
        that Program, which the thread is in, so that the Program is not deleted; the paths that create a hash from a
        type that can be another Program's (the type of a value with the reflection API or in C++ code, the element
        type of a list or hash that is converted) enter it in any case (see newHashFromType() and
        enterSourceProgramsForApi())

        The part that depends on the hashdecls is computed once
    */
    DLLLOCAL bool needsInitEntry() const {
        int8_t rv = hier_code_init.load(std::memory_order_relaxed);
        if (rv < 0) {
            rv = computeInitEntry();
        }
        return rv == 1 || (rv == 2 && !qore_module_lifetime_active());
    }

    //! computes and caches the part of needsInitEntry() that depends on the hashdecls
    /** @return 0 if no hashdecl needs its Program entered, 1 if one does, 2 if only hashdecls whose Programs have
        module lifetime do
    */
    DLLLOCAL int8_t computeInitEntry() const {
        int8_t rv = 0;
        // a copy's parents are declarations of another Program too, also one that is not a copy itself (a non-public
        // parent is not copied with a public child); so is a parent that another Program declared
        bool foreign = false;
        for (const typed_hash_decl_private* hd = this; hd;
                hd = hd->parentHashDecl ? get(*hd->parentHashDecl) : nullptr) {
            foreign = foreign || hd->copied || hd->src_pgm_id != src_pgm_id;
            if (!foreign || !hd->src_pgm || !hd->hasCodeInit()) {
                continue;
            }
            if (!hd->src_pgm_module_lifetime.load(std::memory_order_acquire)) {
                rv = 1;
                break;
            }
            rv = 2;
        }
        if (!initInProgress()) {
            hier_code_init.store(rv, std::memory_order_relaxed);
        }
        return rv;
    }

    //! Enters the Programs that declared the hashdecl and its parents for an API path (see needsInitEntry())
    /** @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int enterSourceProgramsForApi(QoreDeclaringProgramHelper& h, const QoreHashNode* init,
            const QoreHashNode* overrides, ExceptionSink* xsink) const {
        return hasHierarchyCodeInit() ? enterSourcePrograms(h, init, overrides, xsink) : 0;
    }

    //! Creates a hash of the hashdecl from a type that can be another Program's (see needsInitEntry())
    DLLLOCAL QoreHashNode* newHashFromType(const QoreHashNode* init, ExceptionSink* xsink) const;

    DLLLOCAL QoreHashNode* newHashFromType(const QoreHashNode* init, ExceptionSink* xsink,
            LexicalSemanticPolicy policy) const;

    //! Sets the parse-time parent hashdecl type to be resolved during parseInit
    DLLLOCAL void setParseParent(QoreParseTypeInfo* parent) {
        assert(!parse_parent);
        parse_parent = parent;
    }

    //! Returns true if the hashdecl or one of its parents has a parent or a member that is not resolved yet
    /** This is so for a hashdecl of a source that has been parsed and not committed yet

        @param hd the hashdecl; can be nullptr
    */
    DLLLOCAL static bool hasUnresolvedMembers(const TypedHashDecl* hd);

    //! Returns true if the parent is declared and not resolved yet, also that of the generic hashdecl of a form
    DLLLOCAL bool hasUnresolvedParent() const {
        return parse_parent || (parameterized_base && get(*parameterized_base)->parse_parent);
    }

    //! Resolves the parse-time parent hashdecl type, if any
    DLLLOCAL int resolveParseParent();

    //! Returns the resolved parent hashdecl or nullptr if none
    DLLLOCAL const TypedHashDecl* getParentHashDecl() const {
        return parentHashDecl;
    }

    //! Sets the parent hashdecl directly (for system hashdecls)
    /** The parent is exchanged in one step, so the hashdecl is not without one meanwhile; the parent that it had is
        released last.  If there is no memory for the name, std::bad_alloc is thrown and the hashdecl is not changed
    */
    DLLLOCAL void setParentHashDecl(const TypedHashDecl* parent) {
        std::string parent_name = parent ? get(*parent)->getPath() : "";
        // nothing is thrown from here on
        if (parent) {
            get(*parent)->ref();
        }
        std::swap(parentHashDecl, parent);
        parentHashDeclName.swap(parent_name);
        // the initializers of the hierarchy have changed
        hier_code_init.store(-1, std::memory_order_relaxed);
        parent_code_init.store(-1, std::memory_order_relaxed);
        if (parent) {
            // see releaseParentHashDecl()
            qore_release_parent_hashdecl(const_cast<typed_hash_decl_private*>(get(*parent)));
        }
    }

    //! Exchanges the parent hashdecl and the reference to it with \a parent, which has the same path (qore#9292)
    /** Allocates and releases nothing: the caller releases the parent that the hashdecl had
    */
    DLLLOCAL void swapParentHashDecl(const TypedHashDecl*& parent) noexcept {
        assert(parent);
        assert(parentHashDeclName == get(*parent)->getPath());
        std::swap(parentHashDecl, parent);
        // the initializers of the hierarchy have changed
        hier_code_init.store(-1, std::memory_order_relaxed);
        parent_code_init.store(-1, std::memory_order_relaxed);
    }

    //! Releases the reference to the parent hashdecl, if any, and clears it
    /** The hashdecl keeps its parent, which the Program that declared the parent can have released: a non-public
        parent of a public hashdecl is not copied to a Program that inherits the child
    */
    //! Releases the caches of the hashdecl, its parent, its source and its registration; can be called again
    DLLLOCAL void releaseDependencies() {
        releaseCaches();
        releaseParentHashDecl();
        if (copy_source) {
            copy_source->deref();
            copy_source = nullptr;
        }
    }

    //! References the binary module declarations that the member types of a copy name (see copy_module_names)
    /** @param src the hashdecl that this one was copied from, whose members have the same types and whose parent is
        the same, or nullptr (a concrete declaration of a copy, whose members are instantiated): its list is reused if
        it is a copy or a builtin declaration
    */
    DLLLOCAL void keepCopyModuleNames(const typed_hash_decl_private* src);

    //! Releases the references taken by keepCopyModuleNames(); can be called again
    DLLLOCAL void releaseCopyModuleNames() {
        std::vector<QoreTypeOwner*> names;
        names.swap(copy_module_names);
        // a release can free a module declaration whose namespace has been deleted
        for (QoreTypeOwner* o : names) {
            o->derefTypeOwner();
        }
    }

    //! Adds the binary module declarations that the member types name, directly or through compound types (qore#7533)
    DLLLOCAL void addMemberModuleNames(std::vector<QoreTypeOwner*>& names) const {
        for (auto& i : members.member_list) {
            if (i.second) {
                qore_type_owner_add_module_names(names, i.second->getTypeInfo());
            }
        }
    }

    //! Adds the binary module declarations that the member types of the parents name, for as long as the parents are
    //! binary module declarations (qore#7533)
    /** A module's hashdecl names the module declarations of its members without references; a declaration that
        references the module hashdecl as its parent (or whose source does) keeps them as well, as the parent's members
        are read with its own.  A parent that is not a module's declaration is a copy that keeps them itself, a user
        declaration whose own Program decides what it names, or a system declaration (Qore::), whose members name
        only system declarations
    */
    DLLLOCAL void addBuiltinParentModuleNames(std::vector<QoreTypeOwner*>& names) const {
        for (const TypedHashDecl* p = parentHashDecl; p;) {
            const typed_hash_decl_private* pp = get(*p);
            if (!pp->type_owner.isTypeOwnerModule()) {
                break;
            }
            pp->addMemberModuleNames(names);
            p = pp->parentHashDecl;
        }
    }

    //! Returns the binary module declarations that the members of a builtin hashdecl and of its module parents name,
    //! computed once and shared by its copies (qore#7533)
    DLLLOCAL const std::vector<QoreTypeOwner*>& getBuiltinModuleNames() const;

    //! Releases the caches of the hashdecl and its registration; can be called again
    /** Called by releaseDependencies(), and when the hashdecl is retired (see QoreTypeOwner)
    */
    DLLLOCAL void releaseCaches() {
        // issue #5765: no eviction may call the cache once its destruction has started
        if (parameterized_hashdecl_registration) {
            qore_generic_cache_unregister(parameterized_hashdecl_registration.get());
            parameterized_hashdecl_registration.reset();
        }
        // a retired concrete declaration is no longer live
        if (parameterized_base && !parameterized_released) {
            parameterized_released = true;
            qore_live_parameterized_hashdecls.fetch_sub(1, std::memory_order_relaxed);
        }
        for (auto& i : parameterized_hashdecl_cache) {
            typed_hash_decl_private* ipriv = typed_hash_decl_private::get(*i.second);
            ipriv->freezeDynamicPath();
            ipriv->deref();
        }
        parameterized_hashdecl_cache.clear();
    }

    //! Releases the caches of a retired hashdecl for good; other threads can use the hashdecl meanwhile
    DLLLOCAL void closeCaches();

    DLLLOCAL void releaseParentHashDecl() {
        if (parentHashDecl) {
            // the release of the parent can release its own parent in turn: a long chain of inheritance is released
            // with a bounded recursion (issue #6047)
            qore_release_parent_hashdecl(const_cast<typed_hash_decl_private*>(get(*parentHashDecl)));
            parentHashDecl = nullptr;
        }
    }

    //! Returns the name of the parent hashdecl (for use when updating parent pointers after copying)
    //! Uses the stored name to avoid dereferencing potentially dangling parentHashDecl pointer
    DLLLOCAL const char* getParentHashDeclName() const {
        return parentHashDeclName.empty() ? nullptr : parentHashDeclName.c_str();
    }

    //! Returns true if this hashdecl is a descendant of the given hashdecl
    DLLLOCAL bool isDescendantOf(const typed_hash_decl_private& ancestor) const {
        const typed_hash_decl_private* current = this;
        while (current->parentHashDecl) {
            const typed_hash_decl_private* parent = get(*current->parentHashDecl);
            if (parent == &ancestor || parent->orig == ancestor.orig) {
                return true;
            }
            current = parent;
        }
        return false;
    }

    //! Returns the process-unique serial number of this private hashdecl instance; see instance_serial
    DLLLOCAL uint64_t getInstanceSerial() const {
        return instance_serial;
    }

protected:
    //! compares two different declarations: the part of equal() for declarations that are not copies of the same one
    DLLLOCAL bool equalDeclaration(const typed_hash_decl_private& other) const;

    //! returns false if the declarations differ without a comparison of the types of their members
    DLLLOCAL bool equalHead(const typed_hash_decl_private& other) const;

    //! compares the names and the types of the members of two declarations with the same number of members
    DLLLOCAL bool equalMembers(const typed_hash_decl_private& other) const;

    // references
    mutable QoreTypeOwnerReferenceCounter refs;
    //! the identity of this private hashdecl instance for the lifetime of the process
    /** Declared after refs so that the reference count stays at the start of the object, as ref() and deref()
        are frequent; it must be declared before the types, as their constructors take it.

        Unlike the address, which a later hashdecl can reuse after this one is freed, no other private hashdecl,
        class or enum ever has this serial number (see qore_get_type_identity_serial()).
    */
    const uint64_t instance_serial = qore_get_next_class_instance_serial();
    const QoreProgramLocation* loc;
    std::string name;
    std::string path;
    mutable std::atomic<const std::string*> location_path{nullptr};
    //! Guards dynamic path refresh for cached parameterized hashdecl instances (leaf lock; DAG-ordered outer -> inner)
    mutable QoreForkSafeMutex path_lock;
    //! The strings of one path of a parameterized instance
    struct DynamicPath {
        //! the path of the declaration
        std::string decl;
        //! the path of its type
        std::string type;
        //! the path of its "or nothing" type
        std::string or_nothing_type;
        DynamicPath* next;
    };
    //! Owns every dynamically published path string for a parameterized instance so prior const char* views stay valid
    /** A list, to which a path is added with one store: a child process of fork() gets it complete, whatever another
        thread of the parent was doing */
    mutable DynamicPath* dynamic_paths = nullptr;
    mutable std::atomic<uint64_t> path_generation{0};
    mutable std::atomic<const std::string*> type_info_path{nullptr};
    mutable std::atomic<const std::string*> or_nothing_type_info_path{nullptr};
    //! True unless this is a live cached parameterized instance; frozen before base or any type arg can be destroyed
    mutable std::atomic<bool> dynamic_path_frozen{true};

    //! Recomputes and publishes the located path of a live parameterized instance when qore_decl_location_generation advances
    DLLLOCAL void refreshParameterizedPath() const;
    TypedHashDecl* thd = nullptr;

    //! The namespace of a hashdecl, which the concrete declarations of a generic hashdecl share with it (qore#8591)
    struct NamespaceCell {
        //! the namespace; written under the lock of the cell (nsLock())
        std::atomic<qore_ns_private*> ns{nullptr};
        //! stored namespace path (without leading "::") kept after ns is cleared; guarded by nsLock() (qore#8784)
        std::string ns_path;
        //! true once ns_path and ns_visible have been recorded from a namespace; guarded by nsLock() (qore#8784)
        bool has_ns_info = false;
        //! true if the declaring namespace and all its ancestors are exported; guarded by nsLock() (qore#8784)
        bool ns_visible = true;
    };
    //! the parent namespace, shared by a generic hashdecl and its concrete declarations, which can outlive it
    /** A hashdecl can outlive its namespace (a hash<T> value or a Program that imported it keeps it while the namespace
        tree of its Program is destroyed), and other threads read it then: it is written under nsLock(), by
        setNamespace() and by namespaceDeleted(), which the root namespace of the Program calls before the tree is
        destroyed, and dereferenced in other threads only through withNamespaceLocked() and enterNamespace(), like the
        namespace of a class (qore#8155, qore#8591).  A concrete declaration shares the cell of its generic hashdecl
        (getParameterizedHashDecl()), so that the namespace of every declaration of the family is set and cleared at
        once, without taking the lock of each under cacheLock(), which must not take another lock; a copy has its own.
    */
    std::shared_ptr<NamespaceCell> ns_cell = std::make_shared<NamespaceCell>();

    //! the lock of the namespace (ns_cell): the data lock stripe of its cell (qore_class_data_lock()), shared by a
    //! generic hashdecl and its concrete declarations
    DLLLOCAL std::mutex& nsLock() const {
        return qore_class_data_lock(ns_cell.get());
    }
    // the module that defined this class, if any
    std::string from_module;

    //! the Program that declared the hashdecl, whose code its member initializers are, or nullptr if none did
    /** Not referenced: the hashdecl can outlive it (a hash<T> value or a Program that inherited or imported the
        hashdecl keeps the hashdecl), so it is identified with its ID; see enterSourceProgram()
    */
    QoreProgram* src_pgm = nullptr;
    //! the ID of \a src_pgm, which tells it from a later Program at the same address
    qore_program_id_t src_pgm_id = 0;
    //! the count of the Program whose code created a runtime hashdecl, which the hashdecl keeps alive (qore#8764)
    std::shared_ptr<std::atomic<uint64_t>> runtime_pgm_count;
    //! true once the initializers have found that \a src_pgm has module lifetime; never cleared
    mutable std::atomic<bool> src_pgm_module_lifetime{false};
    //! true for a declaration for type arguments that is not complete yet; see isUnfinished()
    bool unfinished = false;
    //! true if an unfinished declaration does not have its parent yet
    bool unfinished_parent = false;
    //! the cached result of hasCodeInit(): -1 if not yet computed, 0 or 1
    mutable std::atomic<int8_t> code_init{-1};
    //! the cached result of parentHasCodeInit(): -1 if not yet computed, 0 or 1
    mutable std::atomic<int8_t> parent_code_init{-1};
    //! the cached result of computeInitEntry(): -1 if not yet computed
    mutable std::atomic<int8_t> hier_code_init{-1};
    //! true if the hashdecl is a copy of a hashdecl of \a src_pgm in another Program (inherited or imported)
    bool copied = false;
    //! true for an original builtin declaration that a binary module added to a Program's namespace at run time
    //! (qore#7540)
    /** It is owned by that Program's namespace, not by a module or the static system namespace, so it is mortal: the
        declaration lifetime system treats it as it treats a user declaration (isTypeOwnerSystem() is false).  Set
        under the runtime namespace write lock, and never cleared; atomic, as the declaration lifetime system can read
        it in another thread through a derived type that was made before it was set (released and acquired)
    */
    std::atomic<bool> program_local{false};

    // original declaration
    const typed_hash_decl_private* orig;

    // type information
    QoreHashDeclTypeInfo* typeInfo = nullptr;
    QoreHashDeclOrNothingTypeInfo* orNothingTypeInfo = nullptr;

    // member information
    HashDeclMemberMap members;

    //! the declarations that the member types of a runtime hashdecl refer to, which live as long as the hashdecl
    //! (qore#2152); declared after \a members so that they are released first
    QoreTypeDeclRefs runtime_member_decl_refs;

    // Source generic type parameters and cached concrete instantiations.
    std::vector<QoreGenericTypeParam> type_params;
    //! the key of a concrete declaration of this generic hashdecl: each type argument with its identity serial
    /** A type argument can be a class, hashdecl or enum of another Program, which is freed with its Program while
        this cache keeps the concrete declaration; a later type can be allocated at the same address, so the address
        alone would match the declaration made for the destroyed type.  qore_get_type_identity_serial() makes the
        key unique for the lifetime of the process.
    */
    typedef std::vector<std::pair<const QoreTypeInfo*, uint64_t>> parameterized_hashdecl_key_t;
    //! orders the keys of the concrete declarations, and finds a key by the live type arguments without making one
    /** A lookup passes the type arguments themselves (the caller's vector, read under the cache's lock), and their
        identity serials are read as they are compared, so a cache hit allocates nothing; the owned key is made only
        when a declaration is added.
    */
    struct parameterized_hashdecl_key_less_t {
        typedef void is_transparent;

        DLLLOCAL bool operator()(const parameterized_hashdecl_key_t& a, const parameterized_hashdecl_key_t& b) const {
            return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), lessEntry);
        }

        DLLLOCAL bool operator()(const parameterized_hashdecl_key_t& a, const std::vector<const QoreTypeInfo*>& b)
                const {
            return compare(a, b) < 0;
        }

        DLLLOCAL bool operator()(const std::vector<const QoreTypeInfo*>& a, const parameterized_hashdecl_key_t& b)
                const {
            return compare(b, a) > 0;
        }

    private:
        DLLLOCAL static bool lessEntry(const std::pair<const QoreTypeInfo*, uint64_t>& a,
                const std::pair<const QoreTypeInfo*, uint64_t>& b) {
            if (a.first != b.first) {
                return std::less<const QoreTypeInfo*>()(a.first, b.first);
            }
            return a.second < b.second;
        }

        //! compares a key with live type arguments as the key made from them would compare: <0, 0 or >0
        /** Every key of a generic hashdecl's cache and every lookup has one type argument per type parameter
            (getParameterizedHashDecl() checks the number), so the sizes are not compared.
        */
        DLLLOCAL static int compare(const parameterized_hashdecl_key_t& a, const std::vector<const QoreTypeInfo*>& b) {
            assert(a.size() == b.size());
            const std::pair<const QoreTypeInfo*, uint64_t>* ai = a.data();
            for (const QoreTypeInfo* bt : b) {
                if (ai->first != bt) {
                    return std::less<const QoreTypeInfo*>()(ai->first, bt) ? -1 : 1;
                }
                uint64_t bs = qore_get_type_identity_serial(bt);
                if (ai->second != bs) {
                    return ai->second < bs ? -1 : 1;
                }
                ++ai;
            }
            return 0;
        }
    };
    //! the lock of the cache: a stripe of a lock array that the fork handlers acquire before fork() (qore#7554)
    /** See qore_cache_stripe_lock(); it is held only around a read or a change of the cache itself, and a concrete
        declaration never holds a cache (its generic does), so no holder takes the lock of another declaration
    */
    DLLLOCAL std::mutex& cacheLock() const;
    mutable std::map<parameterized_hashdecl_key_t, TypedHashDecl*, parameterized_hashdecl_key_less_t>
        parameterized_hashdecl_cache;
    //! The registration of parameterized_hashdecl_cache by the types of its keys (issue #5765)
    class ParameterizedHashDeclCache : public QoreGenericTypeCache {
    public:
        DLLLOCAL ParameterizedHashDeclCache(const typed_hash_decl_private& hd) : hd(hd) {
        }

        DLLLOCAL virtual bool evictDeadTypes(const std::set<const QoreTypeInfo*>& dead,
                qore_generic_cache_release_list_t& release);

    private:
        const typed_hash_decl_private& hd;
    };
    //! created with the first concrete declaration, under cacheLock(); unregistered by the
    //! destructor
    mutable std::unique_ptr<ParameterizedHashDeclCache> parameterized_hashdecl_registration;
    //! true once the hashdecl is retired: its cache takes no concrete declaration anymore; guarded by cacheLock()
    bool parameterized_hashdecl_cache_closed = false;
    const TypedHashDecl* parameterized_base = nullptr;
    //! true once a concrete declaration has been subtracted from the live count (releaseDependencies())
    bool parameterized_released = false;
    //! The hashdecl that this one was copied from, referenced by the copy (issue #5790)
    /** A copy shares the types of the members of its source, which the source's Program frees with the source
        otherwise: a copy imported into or inherited by another Program can outlive the source Program
    */
    typed_hash_decl_private* copy_source = nullptr;
    //! The binary module declarations that the member types of a copy (and of its module parents) name, directly or
    //! through compound types, referenced by the copy (qore#7533)
    /** A copy shares the types of its source's members.  A module's source names the declarations of its namespace
        without references, as they are freed with the namespace (see QoreTypeOwner::isTypeOwnerModule()), and the
        names that the type-owner bookkeeping counts (type_owner_names) are only declarations of Programs; a module's
        namespace can be freed before the Program that holds the copy, however: at the end of the process, the modules
        are deleted before a Program that holds itself is cleared.  So the copy keeps them until it is destroyed, and
        its Program's QoreTypeOwnerBatch (which does not take them again for a copy: QoreTypeOwner::
        type_owner_module_refs) and the type checks of its members never read a freed type.  The declarations of the
        system namespace (Qore::) are freed after every Program and are not referenced.  One entry per reference held;
        see keepCopyModuleNames()
    */
    std::vector<QoreTypeOwner*> copy_module_names;
    //! The binary module declarations that the members of a builtin hashdecl and of its module parents name, without
    //! references, computed once for its copies (getBuiltinModuleNames())
    mutable std::vector<QoreTypeOwner*> builtin_module_names;
    //! Guards the computation of builtin_module_names
    mutable QoreRetryableOnce builtin_module_names_once;

public:
    //! the declaration's QoreTypeOwner (issue #5790); the last member, so the layout of the others is not changed
    QoreTypeOwnerOf<typed_hash_decl_private> type_owner{this};

protected:
    std::vector<const QoreTypeInfo*> type_args;

    // parent hashdecl (resolved after parseInit)
    const TypedHashDecl* parentHashDecl = nullptr;
    // parent hashdecl name (stored during copy to avoid dangling pointer dereference)
    std::string parentHashDeclName;
    // parse-time parent type (to be resolved during parseInit)
    QoreParseTypeInfo* parse_parent = nullptr;

    bool pub = false;
    bool sys = false;
    //! true for a public user hashdecl that a Program inherited from its parent, which it does not export
    //! (qore#9051); not copied: a copy is marked by the list that makes it (HashDeclList's copy constructor)
    bool inherited = false;
    //! true for a hashdecl created at runtime from field metadata: unnamed (in no namespace), immutable once sealed
    //! (qore#2152)
    bool runtime_decl = false;
    bool runtime_sealed = false;
    //! a builtin hashdecl that belongs to no binary module, which is freed after every Program
    /** Set (setNotModuleDecl()) on the hashdecls of the static system namespace (Qore::) and on their concrete
        declarations when the namespace has been built, and on the tombstone hashdecls when they are created; kept by
        copies and by the concrete declarations made afterwards; every other original builtin hashdecl, whenever it is
        created, is a binary module's (isTypeOwnerModule(), qore#7533)
    */
    bool not_module_decl = false;

    // re-export marker for cross-program imports.  Set by Program::importHashDecl(...
    // reexport=True) on the host side; consulted by qore_program_private::
    // inheritParseImports() in ModuleManager's child-Program creation paths to
    // decide whether the symbol propagates into a transitively-required module's
    // parse context.  Default false preserves the historical "imports stay
    // local" semantic and avoids diamond conflicts with namespace-merged
    // public symbols (e.g. classes brought in via %requires) that the host
    // never opted to expose to %requires children.
    bool reexport = false;

    bool parse_init_done = false;
    //! What parseInit() is doing
    enum class InitPhase : uint8_t {
        //! it has not been called, or it has all that the declarations for type arguments take over
        None,
        //! the parent is resolved and checked
        Parent,
        //! the members are initialized in their order
        Members,
    };
    //! Program parse lock held
    InitPhase init_phase = InitPhase::None;
    //! the declarations for type arguments made while init_phase was set, with a reference each
    mutable std::vector<typed_hash_decl_private*> unfinished_forms;
    //! the hashdecls that inherit one of unfinished_forms that had no parent then, with a reference each
    std::vector<typed_hash_decl_private*> unfinished_children;

    friend class HashDeclInitHelper;

    //! Completes the declarations in unfinished_forms and checks the hashdecls in unfinished_children
    /** @param take_defaults false if the hashdecl has an error: the default values are not used then

        @return 0 for OK, -1 if a parse error was raised
    */
    DLLLOCAL int finishParameterizedHashDecls(bool take_defaults);

    //! Completes one declaration for type arguments of this generic hashdecl
    DLLLOCAL int finishParameterizedHashDecl(typed_hash_decl_private& form, bool take_defaults) const;

    //! Notes the hashdecl if a parent of it has no parent yet, so that its members are compared with all inherited ones
    DLLLOCAL void noteUnfinishedParent();

    //! Lets a declaration for type arguments accept no value
    DLLLOCAL void refuseParameterizedHashDecl() noexcept;

    //! Raises the exception for a hash of an unfinished declaration; returns -1
    DLLLOCAL int raiseUnfinished(ExceptionSink* xsink) const;

    //! if parseInit() found an error (see parseInitLoaded())
    bool parse_init_failed = false;
    //! the state of the members while the loader of an AOT binary creates the hashdecl; Program parse lock held
    LoadState load_state = LoadState::Done;
    //! true for a parameterized form that was made before its generic hashdecl had members
    bool incomplete = false;
#ifdef DEBUG
    //! set for a hashdecl read from an AOT binary: its loader initializes it (see QoreAOTLoadSignatureResolveHelper)
    bool aot_load_init = false;

public:
    DLLLOCAL void setAOTLoadInit() {
        aot_load_init = true;
    }

protected:
#endif

    DLLLOCAL void assignModule() {
        const char* mod_name = get_module_context_name();
        if (mod_name) {
            from_module = mod_name;
        }
    }

    //! Compact list of local member names whose initializer is code (qore#9404)
    struct CodeInitMembers {
        std::vector<const char*> names;
        //! the list made before this one
        const CodeInitMembers* next;
    };
    //! The current list, or nullptr if it must be made
    /** Made when a hash is created and the list is needed, which can be before the last member of a module's hashdecl
        has got its default value (see setAOTMemberDefault()); it is then made again.  A list is made apart, is
        published with one store and does not change: a child process of fork() gets it complete or not at all,
        whatever another thread of the parent was doing (qore#9941)
    */
    mutable std::atomic<const CodeInitMembers*> code_init_members{nullptr};
    //! Owns every list made, so that one that is read stays valid; changed with code_init_members_lock held
    /** Stored before code_init_members, also with a release store: a child process of fork() made between the two owns
        a complete list that it does not use
    */
    mutable std::atomic<const CodeInitMembers*> code_init_lists{nullptr};
    //! Serializes the making of a list; not needed to read or to invalidate it
    mutable QoreForkSafeMutex code_init_members_lock;

    //! called when a member is added or gets its default value; takes no lock and frees nothing
    DLLLOCAL void invalidateCodeInitCache() {
        code_init.store(-1, std::memory_order_relaxed);
#ifdef DEBUG
        if (code_init_members.load(std::memory_order_relaxed)) {
            ++qore_dbg_code_init_lists_invalidated;
        }
#endif
        code_init_members.store(nullptr, std::memory_order_release);
    }

    //! returns the names of the local members whose initializer is code
    DLLLOCAL const std::vector<const char*>& getCodeInitMembers() const {
        const CodeInitMembers* rv = code_init_members.load(std::memory_order_acquire);
        return rv ? rv->names : makeCodeInitMembers();
    }

    //! makes the list that getCodeInitMembers() returns, if no other thread has made it
    DLLLOCAL const std::vector<const char*>& makeCodeInitMembers() const;

    //! Enters the Programs that declared the hashdecl and its parents for the member initializers to evaluate
    /** @param h the helper that enters the Programs and leaves them when it is destroyed
        @param init the hash whose values the members are given, if any
        @param overrides the hash whose values take precedence over \a init, if any
        @param xsink for the \c PROGRAM-ERROR exception raised if a Program whose initializer would be evaluated has
        been deleted; may be nullptr

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int enterSourcePrograms(QoreDeclaringProgramHelper& h, const QoreHashNode* init,
            const QoreHashNode* overrides, ExceptionSink* xsink) const;

    //! Initializes a hash of a hashdecl that may need its Programs entered (see needsInitEntry() and initHash())
    /** Enters the Programs whose initializers are evaluated, unless they are the current Program
    */
    DLLLOCAL int initHashChecked(QoreHashNode* h, const QoreHashNode* init, const QoreHashNode* overrides,
            bool in_place, bool values_prechecked, ExceptionSink* xsink) const;

    //! initializes the members of a hash, with no Program entered
    DLLLOCAL int initHashDirect(QoreHashNode* h, const QoreHashNode* init, ExceptionSink* xsink) const;
    //! initializes the members of a hash, with no Program entered
    DLLLOCAL int initHashDirect(QoreHashNode* h, const QoreHashNode* init, const QoreHashNode* overrides,
            ExceptionSink* xsink, bool source_programs_entered = false) const;
    //! initializes the members of a hash in place, with no Program entered
    DLLLOCAL int initHashInPlaceDirect(QoreHashNode* h, ExceptionSink* xsink, bool values_prechecked,
            bool source_programs_entered = false) const;

    //! Enters the Program that declared the hashdecl if a member initializer that is code will be evaluated
    /** Called by enterSourcePrograms() for a hashdecl with member initializers that are code (see hasCodeInit())
        that is not declared by the current Program

        @return 0 for OK, -1 if the Program has been deleted and an initializer that is code would be evaluated
    */
    DLLLOCAL int enterSourceProgramForInitSlow(QoreDeclaringProgramHelper& h, const QoreHashNode* init,
            const QoreHashNode* overrides, ExceptionSink* xsink) const;

    //! \a in_call: a child hashdecl has made the check of the call (see checkInitCall())
    DLLLOCAL int initHashIntern(QoreHashNode* h, const QoreHashNode* init, const QoreHashNode* overrides,
            ExceptionSink* xsink, LexicalSemanticPolicy policy, bool source_programs_entered = false,
            bool in_call = false) const;

    template <bool Lexical>
    DLLLOCAL int initHashInternImpl(QoreHashNode* h, const QoreHashNode* init, const QoreHashNode* overrides,
            ExceptionSink* xsink, LexicalSemanticPolicy policy, bool source_programs_entered,
            bool in_call) const;

    DLLLOCAL int initHashIntern(QoreHashNode* h, const QoreHashNode* init, ExceptionSink* xsink) const;
    //! returns true if the thread runs in the Program that declared the hashdecl with its options
    DLLLOCAL bool inSourceProgram() const;
    //! returns true if a member initializer that is code is evaluated for a member for which \a has_member returns
    //! false
    template <typename HasMember>
    DLLLOCAL bool codeInitNeeded(HasMember has_member) const;
    //! runs \a init, which initializes the hashdecl's own members (not those of its parents), in the Program that
    //! declared the hashdecl
    /** For a hash that the code of another Program creates: the member initializers that are code are the code of the
        Program that declared the hashdecl (qore#9153), as those of a class are the class's
        (qore_class_private::initMembersInDeclaringPrograms())
    */
    template <typename Init>
    DLLLOCAL int runInSourceProgram(ExceptionSink* xsink, bool source_program_entered, Init init) const;
    //! the check before the members are initialized: member initializers that are code count as a call of user code
    /** Called for each hashdecl of a hierarchy, the child first; the hash counts as one call

        @param xsink for the exception; if nullptr, nothing is checked
        @param in_call a child has made the check of the call

        @return 0 for OK, -1 if an exception was raised

        @see check_user_call()
    */
    DLLLOCAL int checkInitCall(ExceptionSink* xsink, bool in_call) const;
    //! initializes the hashdecl's own members (not those of its parents) of the temporary hash \a h in place
    DLLLOCAL int initMembersInPlace(QoreHashNode* h, ExceptionSink* xsink, bool values_prechecked) const;

    //! Raises an exception and returns true if the initializer of a member is code that an enum member value would run
    /** The value of an enum member is evaluated before the parse is committed and cannot use user code (qore#9207).
        The uses that the types show are refused when the value is resolved (see parseRecordUserCode()); this check is
        made directly before an initializer runs, for those that only the values show, such as a call through an object
        of a builtin generic class whose type arguments the type of the expression does not have

        @param mi the member, whose initializer is about to be evaluated
        @param xsink receives the exception
    */
    DLLLOCAL bool enumMemberValueRefusesInit(const HashDeclMemberInfo& mi, ExceptionSink* xsink) const {
        return !sys && mi.initIsCode() && qore_enum_member_eval_refuses_user_code(xsink,
            "the initialization expression of a hashdecl member");
    }

    //! implements initMembersInPlace()
    /** \a InStore: a store of the thread holds the lock of the changes through weak references or has a probe for the
        conversion of its value, which matters for the initializers that are code (qore#9670)
    */
    template <bool InStore>
    DLLLOCAL int initMembersInPlaceIntern(QoreHashNode* h, ExceptionSink* xsink, bool values_prechecked) const;
    //! initializes the hashdecl's own members (not those of its parents)
    template <bool Lexical>
    DLLLOCAL int initMembersImpl(QoreHashNode* h, const QoreHashNode* init, const QoreHashNode* overrides,
            ExceptionSink* xsink, LexicalSemanticPolicy policy) const;
    DLLLOCAL int initHashIntern(QoreHashNode* h, const QoreHashNode* init, const QoreHashNode* overrides,
            ExceptionSink* xsink, bool source_programs_entered = false, bool in_call = false) const;
    DLLLOCAL int initHashInternInPlace(QoreHashNode* h, ExceptionSink* xsink,
            bool values_prechecked, bool source_programs_entered = false, bool in_call = false) const;

private:
    QORE_DEBUG_LIVE_COUNTER(QDLT_HASHDECL);
};

#ifdef DEBUG
//! The test hook called when a new instance \a inst of the generic hashdecl \a base has been made, with \a refs_taken
//! true if it took its references because its base is mortal, before it is published (qore#8866)
/** The base can be marked mortal (added to a Program at run time) while the hook runs: the instance then takes its
    references after it is published (debug builds only)
*/
typedef void (*qore_dbg_hashdecl_instance_hook_t)(const typed_hash_decl_private* base,
        const typed_hash_decl_private* inst, bool refs_taken);

//! Sets the test hook called when a new instance of a generic hashdecl has been made, or none (qore#8866)
DLLLOCAL void qore_dbg_set_hashdecl_instance_hook(qore_dbg_hashdecl_instance_hook_t hook);
#endif

#endif
