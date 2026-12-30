/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_enum_decl_private.h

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

#ifndef _QORE_INTERN_QORE_ENUM_DECL_PRIVATE_H

#define _QORE_INTERN_QORE_ENUM_DECL_PRIVATE_H

#include <qore/QoreEnumDecl.h>
#include "qore/intern/QoreTypeOwner.h"
#include "qore/intern/ParseWarnOptions.h"
#include "qore/intern/QoreDebugLiveCount.h"

#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <vector>

class qore_ns_private;
class QoreNamespaceEntry;
class QoreEnumTypeInfo;
class QoreEnumOrNothingTypeInfo;

// declared in QoreClassIntern.h
DLLLOCAL uint64_t qore_get_next_class_instance_serial();

// Internal representation of an enum member
class qore_enum_member_private {
    friend class qore_enum_decl_private;
public:
    //! Creates a new enum member; takes ownership of the value (caller must pass an already-referenced value)
    DLLLOCAL qore_enum_member_private(const char* n, QoreValue v, const QoreEnumDecl* parent = nullptr)
            : name(n), val(v), parent_enum(parent) {
    }

    DLLLOCAL qore_enum_member_private(const qore_enum_member_private& old, const QoreEnumDecl* parent = nullptr)
            : name(old.name), val(old.val), parent_enum(parent) {
        val.ref();
    }

    DLLLOCAL ~qore_enum_member_private() {
        val.discard(nullptr);
    }

    DLLLOCAL const char* getName() const {
        return name.c_str();
    }

    DLLLOCAL QoreValue getValue() const {
        return val;
    }

    DLLLOCAL const QoreEnumDecl* getEnumDecl() const {
        return parent_enum;
    }

    DLLLOCAL void setEnumDecl(const QoreEnumDecl* ed) {
        parent_enum = ed;
    }

private:
    std::string name;
    QoreValue val;
    const QoreEnumDecl* parent_enum = nullptr;
};

//! the state of the initialization of the value of a member of a parsed enum (parseInitMembers())
enum class MemberInitState : unsigned char {
    NotStarted,
    InProgress,
    Done,
    Failed,
};

class qore_enum_decl_private {
    template <class> friend class QoreTypeOwnerOf;
    friend class qore_enum_member_iterator_private;
    friend class QoreEnumDecl;
    friend class QoreTombstoneBuilder;
    friend class QoreEnumMember;

public:
    DLLLOCAL qore_enum_decl_private(const QoreProgramLocation* loc) : loc(loc), orig(this) {
        setParseLocation(loc);
        assignModule();
    }

    DLLLOCAL qore_enum_decl_private(const QoreProgramLocation* loc, const char* n, const char* p,
            const QoreTypeInfo* baseType, QoreEnumDecl* ed);

    DLLLOCAL qore_enum_decl_private(const qore_enum_decl_private& old, QoreEnumDecl* ed);

    DLLLOCAL ~qore_enum_decl_private();

    // QoreTypeOwner (issue #5790)
    DLLLOCAL const void* getTypeOwnerKey() const {
        return nullptr;
    }

    DLLLOCAL const QoreTypeInfo* getTypeOwnerType() const;

    DLLLOCAL const QoreTypeInfo* getTypeOwnerOrNothingType() const;

    DLLLOCAL int getTypeOwnerReferenceCount() const {
        return refs.reference_count();
    }

    DLLLOCAL bool isTypeOwnerSystem() const {
        return sys && orig == this && !program_local.load(std::memory_order_acquire);
    }

    //! Marks an original builtin enum as owned by the Program to whose namespace it is added; returns true if it was
    //! marked now and adds its types to \a marked_types (qore#7540)
    DLLLOCAL bool setProgramLocal(type_vec_t& marked_types, std::vector<QoreTypeOwner*>& marked_owners) {
        if (!sys || orig != this || program_local.load(std::memory_order_relaxed)) {
            return false;
        }
        marked_types.push_back(getTypeInfo(false));
        marked_types.push_back(getTypeInfo(true));
        marked_owners.push_back(&type_owner);
        program_local.store(true, std::memory_order_release);
        return true;
    }

    //! An original builtin enum that is not one of the static system namespace (Qore::) or a tombstone: a binary
    //! module's (qore#7533)
    /** Decided by ownership, not by the module context of its creation: a binary module can create builtin
        declarations after its initialization, with no module context or with that of a user module being parsed
    */
    DLLLOCAL bool isTypeOwnerModule() const {
        return isTypeOwnerSystem() && !not_module_decl;
    }

    //! A retired enum keeps its members, which name no declaration
    DLLLOCAL bool keepsTypeOwnerMembers() const {
        return true;
    }

    DLLLOCAL void retireTypeOwner() {
    }

    DLLLOCAL void freeTypeOwner();

    DLLLOCAL void getTypeOwnerNames(std::vector<QoreTypeOwner*>& names) const {
    }

    //! An enum names no declaration
    DLLLOCAL void getTypeOwnerModuleSignatureNames(std::vector<QoreTypeOwner*>& names) const {
    }


    //! The original of a copy of a binary module's enum or of one added to a Program at run time (see orig_ref)
    DLLLOCAL void getTypeOwnerHeldRefs(std::vector<QoreTypeOwner*>& refs) const {
        if (orig_ref) {
            refs.push_back(&const_cast<qore_enum_decl_private*>(orig)->type_owner);
        }
    }

    //! An enum has no cache of declarations (see QoreTypeOwner::getTypeOwnerCachedDecls())
    DLLLOCAL void getTypeOwnerCachedDecls(std::vector<QoreTypeOwner*>& owners) const {
    }

    DLLLOCAL void refTypeOwner() {
        ref();
    }

    DLLLOCAL void derefTypeOwner() {
        deref();
    }

    DLLLOCAL QoreEnumDecl* newEnumDecl(const char* n, const QoreTypeInfo* baseType);

    //! Compares the name, the base type and the members
    /** @param redeclaration if true, the values are compared as those of the redeclaration of a constant are (a value
        that is not a number is the same as another of its type); otherwise as at run time, where it is not
    */
    DLLLOCAL bool equal(const qore_enum_decl_private& other, bool redeclaration = false) const;

    //! Compares the enums after initializing the values of their members
    /** The values of an enum of a parse are initialized in the parse initialization phase
        (qore_root_ns_private::parseInit()), when the declarations of the parse are known; a comparison made before,
        such as one of a redeclaration when its namespace is merged, must be deferred until then, or the values would
        be resolved without the declarations of the parse that follow the enum (qore#9207)
    */
    DLLLOCAL bool parseEqual(const qore_enum_decl_private& other, bool redeclaration = false) const {
        const_cast<qore_enum_decl_private*>(this)->parseInit();
        const_cast<qore_enum_decl_private&>(other).parseInit();
        return equal(other, redeclaration);
    }

    DLLLOCAL const QoreTypeInfo* getTypeInfo(bool or_nothing = false) const {
        return or_nothing ? orNothingTypeInfo : typeInfo;
    }

    DLLLOCAL const QoreTypeInfo* getBaseTypeInfo() const {
        // the base type taken from the value of the first member is known once that member is initialized: while the
        // members of the enums are initialized, it is initialized when the base type is read (qore#9207)
        if (infer_base_type) {
            const_cast<qore_enum_decl_private*>(this)->parseInitInferredBaseType();
        }
        return baseTypeInfo;
    }

    //! Initializes the first member of an enum whose base type is taken from its value, if it is read while the
    //! members of the enums of the parse are initialized (getBaseTypeInfo())
    DLLLOCAL void parseInitInferredBaseType();

    //! Set the base type info (for deferred resolution in AOT deserialization)
    DLLLOCAL void setBaseTypeInfo(const QoreTypeInfo* ti) {
        baseTypeInfo = ti;
    }

    DLLLOCAL bool isPublic() const {
        return pub;
    }

    //! Returns true if the enum is exported when the Program it belongs to is imported as a module
    /** A public enum the Program received by importing another module is not: a module exports only its own
        declarations and the modules it reexports.
    */
    DLLLOCAL bool isUserPublic() const {
        return pub && !sys && !mod_imported;
    }

    //! Marks the enum as copied into its Program by importing a module
    DLLLOCAL void setModuleImported() {
        mod_imported = true;
    }

    //! Sets whether the enum was copied into its Program by importing a module, which then does not export it
    /** The Program exports an enum that it inherited and that its own source declares again (qore#8948)

        @return true if the setting was changed
    */
    DLLLOCAL bool setModuleImported(bool imported) {
        if (mod_imported == imported) {
            return false;
        }
        mod_imported = imported;
        return true;
    }

    //! Returns true if the enum was copied into its Program by importing a module
    DLLLOCAL bool isModuleImported() const {
        return mod_imported;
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

    DLLLOCAL void ref() const {
        refs.ROreference();
    }

    //! returns the number of references to the declaration (for debugging; see dbg_enum_decl_reference_count())
    DLLLOCAL int referenceCount() const {
        return refs.reference_count();
    }

    DLLLOCAL bool deref() {
        if (refs.derefShared()) {
            return false;
        }
        assert(ed->priv == this);
        // an enum whose types are still named is retired, with its members, as the type checks of its types compare
        // values with them (issue #5790)
        QoreTypeOwnerRelease r = qore_type_owner_release_last(&type_owner, refs);
        if (r == QoreTypeOwnerRelease::Free) {
            delete ed;
        }
        return r != QoreTypeOwnerRelease::Referenced;
    }

    //! Resolves and evaluates the member value expressions of a parsed enum, and checks the values (qore#9207)
    /** A member value is a constant expression: it is resolved as the initializer of a constant is, in the namespace
        of the enum and with the parse options of its declaration, and is evaluated here, before the code of the
        parse is initialized, as code initialized in the parse reads the values.  A member value can reference
        constants, the members of other enums and the members of its own enum declared before it.

        @return 0 for OK, -1 if a parse exception was raised
    */
    DLLLOCAL int parseInit();

    //! Initializes the members of a parsed enum, in their order of declaration, up to the member at index \a end
    //! (excluded)
    /** A reference to a member (parseInitMemberReference()) initializes the members up to and including that member:
        the members of the enum declared after it are initialized later, so that two enums whose members reference
        each other with no cycle can be initialized in either order (qore#9207)

        The members from \a first_direct are initialized because they are read (a reference to a member, or a
        top-level initialization); those before it because members declared after them are read, or a value is
        searched among them, so that a member read again while it is initialized is reported as a recursive reference
        only if it is read through references alone (parseInitMemberReference())

        @return 0 for OK, -1 if a parse exception was raised by the initialization of one of the members
    */
    DLLLOCAL int parseInitMembers(size_t end, size_t first_direct = 0);

    //! Initializes the members of an enum of the parse up to the one at index \a i before its value is compared
    /** Only while the members of an enum are initialized at parse time can a value be searched (ex: by a cast to an
        enum) in an enum whose members are not initialized; they are initialized one by one as the search reaches
        them (findMemberByValue()), unless one of them is being initialized, when only the members declared before it
        can be searched

        @return true if the value of the member at index \a i can be compared, false if a member declared before it
        or the member itself is being initialized
    */
    DLLLOCAL bool parseInitForValueLookup(size_t i);

    //! Initializes the member at index \a i, which is in progress (parseInitMembers())
    /** @return 0 for OK, -1 if a parse exception was raised
    */
    DLLLOCAL int parseInitMember(size_t i, QoreProgram* pgm);

    //! Initializes the members of the enum of \a member up to and including \a member, if needed, before a parse-time
    //! reference reads the member's value
    /** A member being initialized that is read again (a cycle), a member read before it by its own enum's values, and
        a member that cannot be initialized as one declared before it is being initialized are parse errors

        @param loc the location of the reference
        @param member the member referenced

        @return 0 for OK, -1 if the value cannot be read (a parse exception was raised)
    */
    DLLLOCAL static int parseInitMemberReference(const QoreProgramLocation* loc, const QoreEnumMember* member);

    //! Resolves \a bword, a bareword of the value of a member of this enum, to the member of this enum of that name
    /** In the value of a member, a bare member name of the enum resolves to its member before any variable or other
        constant of the same name (qore#9207)

        @param loc the location of the bareword
        @param bword the bareword
        @param typeInfo set to the type of the value returned if the bareword names a member
        @param found set to true if the bareword names a member of this enum

        @return the value of the member (a borrowed reference), or no value if it cannot be read (a parse exception
        was raised) or the bareword does not name a member
    */
    DLLLOCAL QoreValue parseResolveMemberBareword(const QoreProgramLocation* loc, const char* bword,
            const QoreTypeInfo*& typeInfo, bool& found) const;

    //! Resolves and evaluates the member values of this enum, a module's redeclaration of \a existing, the enum of
    //! another module (qore#9159)
    /** While the values are initialized, a qualified reference to a member of \a existing is checked as one to the
        member of the same name of this enum (parseGetRedeclaredMember()), whose value namespace is not added to the
        namespace of the parse, and a bare member name names a member of this enum (parseResolveMemberBareword()): a
        reference to a member not declared before is an error, as in an enum declared new; the value read is that of
        the member of \a existing

        @return 0 for OK, -1 if a parse exception was raised
    */
    DLLLOCAL int parseInitRedeclaration(const qore_enum_decl_private& existing);

    //! Returns the member that a parse-time reference to \a member is checked as
    /** @return \a member, unless the members of a redeclaration of its enum are initialized in this thread
        (parseInitRedeclaration()): then the member of the same name of the redeclaration, or nullptr if the
        redeclaration has no member of this name
    */
    DLLLOCAL static const QoreEnumMember* parseGetRedeclaredMember(const QoreEnumMember* member);

    //! Returns the enum base type for a value of type \a t, or nullptr if values of that type cannot be enum values
    DLLLOCAL static const QoreTypeInfo* getBaseTypeForValueType(qore_type_t t);

    //! Raises a parse exception if \a val, the value of member \a mname, is not of the base type of the enum
    /** @param mname the name of the member
        @param val the value of the member
        @param mloc the location of the member, or nullptr for that of the enum

        @return 0 for OK, -1 if a parse exception was raised
    */
    DLLLOCAL int parseCheckMemberValueType(const char* mname, const QoreValue& val,
            const QoreProgramLocation* mloc) const;

    //! Records the parse options of the declaration, with which parseInit() resolves the member values
    DLLLOCAL void setParseWarnOptions(const ParseWarnOptions& n_pwo) {
        pwo = n_pwo;
    }

    //! Takes the base type of the enum from the value of its first member when parseInit() has evaluated it
    /** For an enum with no explicit base type whose first member value is an expression
    */
    DLLLOCAL void setInferBaseType() {
        infer_base_type = true;
    }

    //! Adds a member of a parsed enum; takes ownership of \a val; \a mloc is the location of the member
    DLLLOCAL void parseAddMember(const char* name, QoreValue val, const QoreProgramLocation* mloc);

    //! Returns the location of member \a i while the parse that declares the enum initializes it, else that of the
    //! enum
    DLLLOCAL const QoreProgramLocation* getMemberParseLocation(size_t i) const {
        return i < parse_member_locs.size() && parse_member_locs[i] ? parse_member_locs[i] : loc;
    }

    // Add a member for builtin enums
    DLLLOCAL void addMember(const char* name, QoreValue val);

    DLLLOCAL const QoreEnumMember* findMember(const char* name) const;

    DLLLOCAL const QoreEnumMember* findMemberByValue(const QoreValue& val) const;

    DLLLOCAL size_t getMemberCount() const {
        return members.size();
    }

    DLLLOCAL bool hasMember(const char* name) const {
        return member_map.find(name) != member_map.end();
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
        const std::string* loc = location_path.load(std::memory_order_acquire);
        return loc ? loc->c_str() : path.c_str();
    }

    //! Sets the located path on this enum and its type info once its namespace takes its location (qore#8847)
    DLLLOCAL void setLocationPath(const std::string& ns_path);

    DLLLOCAL const std::string& getNameStr() const {
        return name;
    }

    //! Returns the enum declaration
    DLLLOCAL const QoreEnumDecl* getEnumDecl() const {
        return ed;
    }

    DLLLOCAL const QoreProgramLocation* getParseLocation() const {
        return loc;
    }

    //! Sets the declaration location of an enum not created by the parser (a deserialized <tt>.qo</tt> shell)
    DLLLOCAL void setParseLocation(const QoreProgramLocation* l) {
        saved_location.set(l->getFile(), l->start_line, l->end_line, l->getSource(), l->offset,
            l->getLanguage());
        auto& saved = const_cast<QoreProgramLocation&>(saved_location.get());
        saved.start_column = l->start_column;
        saved.end_column = l->end_column;
        loc = &saved;
    }

    DLLLOCAL static qore_enum_decl_private* get(QoreEnumDecl& enumdecl) {
        return enumdecl.priv;
    }

    DLLLOCAL static const qore_enum_decl_private* get(const QoreEnumDecl& enumdecl) {
        return enumdecl.priv;
    }

    //! Marks a builtin enum that belongs to no binary module (qore#7533)
    /** An enum of the static system namespace (Qore::), marked when the namespace has been built, or a tombstone
        enum, marked when it is created, before it is shared with another thread; see isTypeOwnerModule()
    */
    DLLLOCAL void setNotModuleDecl() {
        not_module_decl = true;
    }

    DLLLOCAL void setName(const char* n) {
        name = n;
    }

    DLLLOCAL void setNamespace(qore_ns_private* n) {
        std::lock_guard<std::mutex> al(nsLock());
        if (n) {
            recordNamespaceInfoIntern(n);
        }
        ns.store(n, std::memory_order_release);
    }

    //! Sets the namespace of a copied enum during qore_ns_private copy construction without dereferencing the
    //! half-constructed target namespace \a n; copies stored path/visibility from \a src (qore#8784)
    DLLLOCAL void setNamespaceCopy(qore_ns_private* n, const qore_enum_decl_private& src) {
        std::string src_path;
        bool src_vis = true;
        bool src_has = src.getNamespaceInfo(src_path, src_vis);
        std::lock_guard<std::mutex> al(nsLock());
        if (src_has) {
            decl_ns_path = std::move(src_path);
            decl_ns_visible = src_vis;
            has_decl_ns_info = true;
        }
        ns.store(n, std::memory_order_release);
    }

    //! Refreshes stored namespace path and visibility if the enum is currently in \a n (qore#8784)
    DLLLOCAL void refreshNamespaceInfo(const qore_ns_private* n) {
        std::lock_guard<std::mutex> al(nsLock());
        if (n && ns.load(std::memory_order_relaxed) == n) {
            recordNamespaceInfoIntern(n);
        }
    }

    //! Returns true and copies the stored namespace path (without leading "::") if recorded (qore#8784)
    DLLLOCAL bool getStoredNamespacePath(std::string& out_path) const {
        std::lock_guard<std::mutex> al(nsLock());
        if (!has_decl_ns_info) {
            return false;
        }
        out_path = decl_ns_path;
        return true;
    }

    //! Returns true and writes the namespace path (without leading "::") and export visibility (qore#8784)
    DLLLOCAL bool getNamespaceInfo(std::string& out_path, bool& visible) const;

    //! Records decl_ns_path and decl_ns_visible from \a n; called with nsLock() held (qore#8784)
    DLLLOCAL void recordNamespaceInfoIntern(const qore_ns_private* n);

    //! Refreshes decl_ns_visible (no allocation) when \a n is being destroyed; called with nsLock() held (qore#8784)
    DLLLOCAL void updateNamespaceVisibilityOnDeleteIntern(const qore_ns_private* n) noexcept;

    //! Returns the namespace of the enum, or nullptr, for code that keeps it alive
    /** The parser, which holds the parse lock of the Program that owns the namespace, or code that runs in that
        Program; any other code uses withNamespaceLocked() or enterNamespace() (qore#8591)
    */
    DLLLOCAL const qore_ns_private* getNamespace() const {
        return ns.load(std::memory_order_acquire);
    }

    //! Returns true if the enum has a namespace; the namespace is not dereferenced
    DLLLOCAL bool hasNamespace() const {
        return ns.load(std::memory_order_acquire);
    }

    //! Calls \a f with the namespace of the enum, if any, under the lock that namespaceDeleted() takes before the
    //! namespace is destroyed; for code that needs only the namespace's path, its Program or its wrapper (qore#8591)
    /** \a f takes no lock
    */
    template <typename F>
    DLLLOCAL void withNamespaceLocked(F f) const {
        std::lock_guard<std::mutex> al(nsLock());
        if (const qore_ns_private* n = ns.load(std::memory_order_relaxed)) {
            f(*n);
        }
    }

    //! Returns the namespace of the enum, which the caller can dereference while \a h is in scope, or nullptr if it
    //! has none or if the Program that owns it has been deleted (see QoreNamespaceEntry::enterDeclNamespace(),
    //! qore#8591)
    DLLLOCAL qore_ns_private* enterNamespace(QoreNamespaceEntry& h) const;

    //! Clears the borrowed namespace pointer before its owner is destroyed
    /** Under the lock under which the readers in other threads read it (withNamespaceLocked(), enterNamespace();
        qore#8591): an enum can outlive its namespace, as a class can
    */
    DLLLOCAL void namespaceDeleted(const qore_ns_private* n) {
        std::mutex& m = nsLock();
        qore_decl_ns_clear_lock(m, name.c_str());
        std::lock_guard<std::mutex> al(m, std::adopt_lock);
        if (n && ns.load(std::memory_order_relaxed) == n) {
            updateNamespaceVisibilityOnDeleteIntern(n);
            ns.store(nullptr, std::memory_order_release);
        }
    }

    DLLLOCAL const char* getModuleName() const {
        return from_module.empty() ? nullptr : from_module.c_str();
    }

    //! Checks if the value is valid for this enum
    DLLLOCAL bool isValidValue(const QoreValue& val) const;

    //! Returns all members as a vector
    DLLLOCAL const std::vector<QoreEnumMember*>& getMembers() const {
        return members;
    }

    //! Returns the process-unique serial number of this private enum instance; see instance_serial
    DLLLOCAL uint64_t getInstanceSerial() const {
        return instance_serial;
    }

    //! Returns the number that gives the order in which the enum was declared
    /** It is the serial number of the original declaration, which a copy shares (issue #7171).
    */
    DLLLOCAL uint64_t getDeclSeq() const {
        return decl_seq;
    }

protected:
    // references
    mutable QoreTypeOwnerReferenceCounter refs;
    //! the identity of this private enum instance for the lifetime of the process
    /** Declared after refs so that the reference count stays at the start of the object, as ref() and deref()
        are frequent; it must be declared before the types, as their constructors take it.

        Unlike the address, which a later enum can reuse after this one is freed, no other private enum, class or
        hashdecl ever has this serial number (see qore_get_type_identity_serial()).
    */
    const uint64_t instance_serial = qore_get_next_class_instance_serial();
    // The declaration can outlive the Program's interned source locations.
    QoreExternalProgramLocationWrapper saved_location;
    const QoreProgramLocation* loc;
    std::string name;
    std::string path;
    std::atomic<const std::string*> location_path{nullptr};
    QoreEnumDecl* ed = nullptr;
    //! parent namespace: written under nsLock(), by setNamespace() and by namespaceDeleted(), which the root namespace
    //! of the Program calls before its namespace tree is destroyed, and dereferenced in other threads only through
    //! withNamespaceLocked() and enterNamespace() (qore#8591)
    std::atomic<qore_ns_private*> ns{nullptr};
    //! stored namespace path (without leading "::") kept after ns is cleared; guarded by nsLock() (qore#8784)
    std::string decl_ns_path;
    //! true once decl_ns_path and decl_ns_visible have been recorded from a namespace; guarded by nsLock() (qore#8784)
    bool has_decl_ns_info = false;
    //! true if the declaring namespace and all its ancestors are exported; guarded by nsLock() (qore#8784)
    bool decl_ns_visible = true;

    //! the lock of the namespace (ns): the data lock stripe of the enum (qore_class_data_lock())
    DLLLOCAL std::mutex& nsLock() const;
    // the module that defined this enum, if any
    std::string from_module;

    // original declaration.  The constructor of a copy reads it, to decide if the copy references it (orig_ref); it is
    // alive then, as a child Program keeps the enums of its parent, and user modules live until the end of the process.
    // Afterwards only its address is used (isSystem()) unless the copy references it: the original can be freed with
    // its Program while a copy in the namespace of another Program lives on
    const qore_enum_decl_private* orig;

    //! the order of declaration: the serial number of the original declaration, which a copy keeps by value (issue
    //! #7171, #7347)
    uint64_t decl_seq = instance_serial;

    // type information
    QoreEnumTypeInfo* typeInfo = nullptr;
    QoreEnumOrNothingTypeInfo* orNothingTypeInfo = nullptr;

    // base type info (int, string, float, number, date, binary)
    const QoreTypeInfo* baseTypeInfo = nullptr;

    // member information - stored in order of declaration
    std::vector<QoreEnumMember*> members;
    // member lookup by name
    std::map<std::string, QoreEnumMember*> member_map;

    bool pub = false;
    bool sys = false;
    //! a builtin enum that belongs to no binary module, which is freed after every Program
    /** Set (setNotModuleDecl()) on the enums of the static system namespace (Qore::) when the namespace has been
        built and on the tombstone enums when they are created, and kept by copies; every other original builtin enum,
        whenever it is created, is a binary module's (isTypeOwnerModule(), qore#7533)
    */
    bool not_module_decl = false;
    //! true for an original builtin declaration that a binary module added to a Program's namespace at run time
    //! (qore#7540)
    /** It is owned by that Program's namespace, not by a module or the static system namespace, so it is mortal: the
        declaration lifetime system treats it as it treats a user declaration (isTypeOwnerSystem() is false).  Set
        under the runtime namespace write lock, and never cleared; atomic, as the declaration lifetime system can read
        it in another thread through a derived type that was made before it was set (released and acquired)
    */
    std::atomic<bool> program_local{false};
    //! copied into this Program by importing a module; never exported again
    bool mod_imported = false;

    bool parse_init_done = false;
    //! true if the base type is taken from the value of the first member (setInferBaseType())
    bool infer_base_type = false;
    //! while the members are initialized: true if the values of the literal members are checked against the base type
    //! taken from the value of the first member
    bool parse_check_literals = false;
    //! while the members are initialized: false if the base type could not be taken from the value of the first
    //! member, so that the other values are not checked against the provisional base type
    bool parse_check_types = true;
    //! the number of members whose initialization has ended, in their order of declaration (parseInitMembers())
    size_t parse_init_count = 0;
    //! the state of the initialization of each member, while the members are initialized; empty before and after
    std::vector<MemberInitState> parse_member_states;
    //! the number of members of any enum whose initialization was not caused by a reference, in progress in this
    //! thread when that of the member in progress started (parseInitMembers(), parseInitMemberReference())
    unsigned parse_init_indirect_mark = 0;
    //! the parse options of the declaration (setParseWarnOptions())
    ParseWarnOptions pwo;
    //! the locations of the members of a parsed enum, which belong to the parse; cleared when the members are
    //! initialized
    std::vector<const QoreProgramLocation*> parse_member_locs;
    //! true if a copy holds a reference to its original, a binary module's enum (qore#7533) or one that a binary module
    //! added to a Program at run time (program_local, qore#7680)
    /** The module's namespace can be freed before the copy (at the end of the process, the modules are deleted before
        a Program that holds itself is cleared), and the Program of an original added at run time before the copy in
        another Program, while the module's C++ code, which code of the copy's Program can call then, makes values from
        the original's members (QoreValue::makeEnum()); the reference is released last in the destructor
    */
    bool orig_ref = false;

    DLLLOCAL void assignModule() {
        // the owner that a binary module gives the declarations that it creates (QoreClassOwnerModuleHelper,
        // qore#7858), else the module in whose context the enum is created, as for classes and constants
        const char* mod_name = qore_get_new_member_owner_module();
        if (mod_name) {
            from_module = mod_name;
        }
    }

public:
    //! the declaration's QoreTypeOwner (issue #5790); the last member, so the layout of the others is not changed
    QoreTypeOwnerOf<qore_enum_decl_private> type_owner{this};

private:
    QORE_DEBUG_LIVE_COUNTER(QDLT_ENUM);
};

class qore_enum_member_iterator_private {
public:
    DLLLOCAL qore_enum_member_iterator_private(const QoreEnumDecl& ed)
            : priv(qore_enum_decl_private::get(ed)), pos(priv->members.begin()) {
    }

    DLLLOCAL bool next() {
        if (!valid) {
            valid = true;
            return pos != priv->members.end();
        }
        if (pos == priv->members.end()) {
            return false;
        }
        ++pos;
        return pos != priv->members.end();
    }

    DLLLOCAL const QoreEnumMember* getMember() const {
        assert(valid && pos != priv->members.end());
        return *pos;
    }

    DLLLOCAL const char* getName() const {
        assert(valid && pos != priv->members.end());
        return (*pos)->getName();
    }

    DLLLOCAL QoreValue getValue() const {
        assert(valid && pos != priv->members.end());
        return (*pos)->getValue();
    }

private:
    const qore_enum_decl_private* priv;
    std::vector<QoreEnumMember*>::const_iterator pos;
    bool valid = false;
};

#endif
