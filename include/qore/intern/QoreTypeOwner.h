/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreTypeOwner.h

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_INTERN_QORETYPEOWNER_H
#define _QORE_INTERN_QORETYPEOWNER_H

#include <qore/common.h>
#include <qore/QoreReferenceCounter.h>

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <array>
#include <utility>
#include <vector>

class QoreTypeInfo;
class QoreClass;
class TypedHashDecl;
class QoreEnumDecl;

class qore_ns_private;
class qore_root_ns_private;
class qore_class_private;
class QoreProgram;
struct QoreTypeOwnerGroup;

#ifdef DEBUG
//! Takes \a m, the lock of the namespace of the class, hashdecl or enum \a name, for namespaceDeleted(), which the
//! root namespace of a Program calls before it destroys its namespace tree (qore#8591)
/** If another thread holds the lock (a reader of the namespace in another thread, or a declaration whose lock is the
    same lock stripe), point 19 of qore_dbg_set_decl_path_hook() is reached with no lock held before it waits for it;
    debug builds only
*/
DLLLOCAL void qore_decl_ns_clear_lock(std::mutex& m, const char* name);
#else
DLLLOCAL inline void qore_decl_ns_clear_lock(std::mutex& m, const char*) {
    m.lock();
}
#endif

//! A class, hashdecl or enum declaration, whose types can be named after it is destroyed (issue #5790)
/** A value or an object refers to the declaration of its own type with a reference, but its types are also named
    with plain pointers: by a derived type built on them (\c list<*Foo>, \c Box<*Foo>, \c hash<string, Foo>,
    \c hash<HD<*Foo>>, ...), which a value can have as its type, and by the member, static variable and signature
    types of another declaration (a hashdecl with a member of type \c *Foo), which can outlive the Program of both;
    every type check against such a type reads the declaration.

    - A declaration that survives the deletion of its Program (QoreTypeOwnerBatch), or that is retired and keeps its
      members, holds a reference to each declaration that it names directly, released when it is destroyed (or
      retired, for a class): a declaration named so is never released before what names it.  The declarations of a
      Program destroyed together do not keep each other.
    - The declarations of a Program that survive its deletion together and name each other form a group
      (QoreTypeOwnerGroup), in which they name each other without references, so that they do not keep each other
      alive: a member whose last reference is released holds a reference to itself for the group while a live (not
      yet released) or referenced member names it, directly or through other members, and the members that no such
      member reaches anymore are released; when the last live member is released, the group is collected, unless a
      member is referenced again (ex: by the reflection API): it is then live again.
    - When the last reference to a declaration is released (qore_type_owner_release_last()) and a derived type or a
      generic cache entry names its types, it is retired and kept until library cleanup (derived types are never
      freed before that), and so is a declaration that a retired one names (a retired hashdecl keeps its members);
      otherwise it is freed.

    A retired declaration releases what the type checks do not read (a class its methods, members and static
    variables; a hashdecl and an enum keep their members, as the checks compare them), and its types match no value
    that is not of an equal declaration, as no value of the declaration exists (unless the reflection API creates
    one), and NOTHING where the type accepts it.  As every pointer stays valid and nothing that the type checks read is
    changed, a type check in another thread is not affected.  It holds a reference to itself, so the references that
    other code takes to it and releases never bring its count to zero again.

    The decisions are made under the type lock, which guards the state of the class.  The last reference to a
    declaration is released under it as well (QoreTypeOwnerReferenceCounter), so that the release and the decision are
    one step, and one thread decides; a declaration that is referenced when it would be decided is decided when that
    reference is released.  So a reference taken to a declaration whose count is zero (by the reflection API, through a
    type that names it) is safe: only a declaration that nothing can reach is freed.
*/
//! Returns true if the current Program can be deleted before library cleanup and is not a module's (issue #6419)
DLLLOCAL bool qore_type_owner_in_deletable_program();

//! Bumped once for each group of mortal derived types before they can be freed, after they are retired (issue #6419)
/** A cache that holds types without references and that is not validated by the method dispatch epoch records it
    before it resolves a type, refuses to cache a retired one, and treats an entry of an earlier epoch as a miss
*/
DLLLOCAL extern std::atomic<uint64_t> qore_derived_type_free_epoch;

class QoreTypeOwner;
//! Returns true if mortal derived types are built on the declaration (issue #6419); takes the type lock
DLLLOCAL bool qore_type_owner_has_derived_types(const QoreTypeOwner* o);

class QoreTypeInfo;
class QoreTypeOwner;

//! Marks the copies of declarations made while a Program is constructed (issue #6419)
/** The root namespace copies of a Program's constructor run before its private data are complete, so the Program is
    not read for them: a declaration copied then is not a mortal base (a Program created with Program::constructor()
    gets its deletable flag only after its construction), and the derived types built on it are kept and orphaned as
    before (stage 1)
*/
class QoreTypeOwnerProgramCopyScope {
public:
    DLLLOCAL QoreTypeOwnerProgramCopyScope();
    DLLLOCAL ~QoreTypeOwnerProgramCopyScope();
    QoreTypeOwnerProgramCopyScope(const QoreTypeOwnerProgramCopyScope&) = delete;
    QoreTypeOwnerProgramCopyScope& operator=(const QoreTypeOwnerProgramCopyScope&) = delete;
};

//! A shard of the reference count of a mortal derived type (issue #6419)
/** The references taken and released by the threads that count in the shard; both counters are only incremented and
    cannot wrap, so the count of a type is the difference of their sums over its shards, and shards whose counters are
    unchanged have not changed
*/
struct QoreTypeRefShard {
    //! the references taken in the shard
    std::atomic<uint64_t> refs{0};
    //! the references released in the shard
    std::atomic<uint64_t> derefs{0};
};

//! the number of shards of the reference count of a mortal derived type (issue #6419)
static constexpr unsigned QORE_TYPE_REF_SHARDS = 8;
//! the number of types whose counts one chunk of the shard arena holds: shard i of each type of a chunk is in row i,
//! of 4 KiB, so that threads that count in different shards never write the same cache line (issue #6419)
static constexpr size_t QORE_TYPE_REF_SLOTS = 4096 / sizeof(QoreTypeRefShard);

//! The counters of every shard of a mortal derived type: refs and derefs of shard i at 2i and 2i + 1 (issue #6419)
typedef std::array<uint64_t, 2 * QORE_TYPE_REF_SHARDS> QoreTypeRefCounts;

//! the offset of the shard of the current thread in the arena (its shard * QORE_TYPE_REF_SLOTS), -1 until assigned
// Expose constant initialization to Clang in translation units that use the hidden TLS symbol.
DLLLOCAL extern thread_local constinit ptrdiff_t qore_type_ref_shard_offset;
//! Assigns the current thread its shard (round robin) and returns its offset (issue #6419)
DLLLOCAL ptrdiff_t qore_assign_type_ref_shard();

//! The snapshot of the group of mortal derived types of a retired declaration, taken by the scan that found every
//! type of the group unreferenced; a later scan frees the group with the declaration if it is unchanged (issue #6419)
struct QoreDerivedGroupSnapshot {
    //! the link generation of the declaration (QoreTypeOwner::type_owner_derived_link_gen) when it was taken
    uint64_t gen;
    //! the retire epoch that the scan published after it took the snapshot: the group is freed only once every thread
    //! in Qore code has published it or a later one
    uint64_t epoch;
    //! when it was taken (see QORE_DERIVED_GROUP_MAX_WINDOW)
    std::chrono::steady_clock::time_point taken;
    //! the types of the group in the order of the declaration's derived list, with the counters of their shards
    std::vector<std::pair<const QoreTypeInfo*, QoreTypeRefCounts>> words;
};

//! The link of a mortal derived type into the derived list of one of its bases (issue #6419)
/** A mortal derived type has one link for each declaration of its base set (QoreTypeInfo::getBaseOwners()); the
    links are allocated with the type, before it is published, and changed only under the type lock
*/
struct QoreDerivedTypeLink {
    //! the base declaration whose list this link is in
    QoreTypeOwner* base = nullptr;
    //! the derived type
    const QoreTypeInfo* type = nullptr;
    QoreDerivedTypeLink* prev = nullptr;
    QoreDerivedTypeLink* next = nullptr;
};

class QoreTypeOwner {
public:
#ifdef DEBUG
    //! registers the declaration as live, so that the bookkeeping of the declarations that name each other can
    //! assert that it never reads one that was freed (qore_type_owner_is_live())
    DLLLOCAL QoreTypeOwner();
    DLLLOCAL QoreTypeOwner(const QoreTypeOwner&) = delete;
    DLLLOCAL QoreTypeOwner& operator=(const QoreTypeOwner&) = delete;
    DLLLOCAL virtual ~QoreTypeOwner();
#else
    DLLLOCAL virtual ~QoreTypeOwner() = default;
#endif

    //! The key of the declaration in the parameterized-class caches: its class or hashdecl object; nullptr for an enum
    DLLLOCAL virtual const void* getTypeOwnerKey() const = 0;

    //! The type of the declaration
    DLLLOCAL virtual const QoreTypeInfo* getTypeOwnerType() const = 0;

    //! The or-nothing type of the declaration
    DLLLOCAL virtual const QoreTypeInfo* getTypeOwnerOrNothingType() const = 0;

    //! Returns true if something holds a reference to the declaration
    DLLLOCAL bool hasTypeOwnerReferences() const {
        return getTypeOwnerReferenceCount() > 0;
    }

    //! Returns the number of references to the declaration
    DLLLOCAL virtual int getTypeOwnerReferenceCount() const = 0;

    //! Returns true for an original builtin (system or module) declaration, which is never retired
    /** Builtin declarations are freed with their namespace at library cleanup (or when their module is unloaded), in
        an order of their own, and name each other directly; the copies of builtin hashdecls and enums that a Program's
        namespace holds are freed with the Program, as user declarations are
    */
    DLLLOCAL virtual bool isTypeOwnerSystem() const = 0;

    //! Returns the generic hashdecl of a concrete declaration that is not a copy, or nullptr
    DLLLOCAL virtual QoreTypeOwner* getTypeOwnerGeneric() const {
        return nullptr;
    }

    //! Returns true for an original builtin declaration of a binary module (isTypeOwnerSystem() and not marked as
    //! belonging to no binary module: not_module_decl, set on the declarations of the static system namespace, the
    //! pseudo-classes and the tombstones, qore#7533)
    /** A module's namespace can be freed before a declaration of a Program that names its declarations (at the end of
        the process, the modules are deleted before a Program that holds itself is cleared), so a hashdecl copy, which
        shares the types of its source's members, references the module declarations that they name from when it is
        made, an enum copy references its original if it is a module's, and every other declaration of a Program
        references the module declarations that it names from its first QoreTypeOwnerBatch (type_owner_module_refs),
        until it is destroyed.  The declarations of the system namespace (Qore::) are freed after every Program and
        need no reference (qore#7533)
    */
    DLLLOCAL virtual bool isTypeOwnerModule() const = 0;

    //! Returns true if the declaration keeps its members when it is retired, and so what their types name
    DLLLOCAL virtual bool keepsTypeOwnerMembers() const = 0;

    //! Releases what the type checks of the declaration's types do not read; called once, when it is retired
    DLLLOCAL virtual void retireTypeOwner() = 0;

    //! Frees the declaration, which has no reference left
    DLLLOCAL virtual void freeTypeOwner() = 0;

    //! Adds the declarations that the declaration's member, static variable and signature types name directly, and
    //! the binary module declarations that they name directly or through compound types (qore_type_owner_add_name())
    DLLLOCAL virtual void getTypeOwnerNames(std::vector<QoreTypeOwner*>& names) const = 0;

    //! Returns the Program that owns the namespace of the declaration, or nullptr if it has none (anymore) or one that
    //! no Program owns
    /** The namespace of a class is not dereferenced, as the Program that owns it can destroy it in another thread
        (qore#8155)
    */
    DLLLOCAL virtual const QoreProgram* getTypeOwnerProgram() const = 0;

    //! Returns the ID of the Program that owns the namespace of the declaration, or 0 if it has none (anymore) or one
    //! that no Program owns
    /** Read under the lock of the namespace of a hashdecl or an enum; for a class, the ID of its cached namespace owner
        (qore_class_private::getNamespaceOwner()), whose namespace is not dereferenced.  An ID is not reused, unlike the
        address of a deleted Program: a thread unknown to Qore, which cannot keep the Program from being freed, compares
        IDs (qore_type_owner_take_runtime_refs(), qore#8866)
    */
    DLLLOCAL virtual qore_program_id_t getTypeOwnerProgramId() const = 0;

    //! Adds the declarations that this one holds a reference to beyond the names (type_owner_refs): the base classes
    //! of a class, the source of an imported class, the parent and the source of a hashdecl
    /** Every reference is added (once per reference held), so that the references that only declarations of a cycle
        hold can be told from the others at library cleanup (delete_qore_types()); a reference that is not listed
        counts as held from outside the cycle, which keeps the cycle
    */
    DLLLOCAL virtual void getTypeOwnerHeldRefs(std::vector<QoreTypeOwner*>& refs) const = 0;

    //! Adds the binary module declarations that a binary module's class names in its own types and in those of its
    //! module base classes (qore#7533)
    /** Called for a binary module declaration (isTypeOwnerModule()) that a declaration of a Program or a hashdecl copy
        names: a class's type is shared with its copies, so a Program's code calls the module's original, whose
        member, static variable and signature types are read then (by the type checks of its calls, for example),
        and the module declarations that they name are kept with it (see
        qore_type_owner_add_module_class_names()).  Only the declarations that its types name are added, not what
        they name in turn.  Nothing is added for a hashdecl or an enum: a Program names a copy of a module's hashdecl,
        which keeps what its members name itself, and an enum names no declaration
    */
    DLLLOCAL virtual void getTypeOwnerModuleSignatureNames(std::vector<QoreTypeOwner*>& names) const = 0;

    //! Adds the declarations that the declaration's caches hold (the concrete declarations of a generic hashdecl),
    //! referenced; the caller releases the references (issue #6419)
    DLLLOCAL virtual void getTypeOwnerCachedDecls(std::vector<QoreTypeOwner*>& owners) const {
    }

    //! Takes a reference to the declaration (QoreTypeOwnerBatch)
    DLLLOCAL virtual void refTypeOwner() = 0;

    //! Releases a reference taken with refTypeOwner()
    DLLLOCAL virtual void derefTypeOwner() = 0;

    //! true once the declaration has been retired
    bool type_owner_retired = false;
    //! true while the thread retiring the declaration works without the lock: no other thread frees it then
    bool type_owner_retiring = false;
    //! true while the declaration holds a reference to itself as a retired declaration
    /** So that the references that other code takes and releases (ex: the reflection API) never bring its count to
        zero; released at library cleanup
    */
    bool type_owner_retirement_ref = false;
    //! true if type_owner_names holds the declarations that this one names (QoreTypeOwnerBatch)
    /** The names are taken when the Program's namespace is deleted, before any of its declarations is freed: the
        types that a declaration names can be freed afterwards, when nothing references them
    */
    bool type_owner_names_known = false;
    //! true if the names of the declaration are counted: it references the ones in type_owner_refs
    bool type_owner_names_counted = false;
    //! the declarations that this one names directly
    std::vector<QoreTypeOwner*> type_owner_names;
    //! the declarations that this one holds a reference to for its names
    std::vector<QoreTypeOwner*> type_owner_refs;
    //! true once type_owner_module_refs holds the module declarations that this one names (QoreTypeOwnerBatch)
    bool type_owner_module_refs_taken = false;
    //! the binary module declarations that this one names, directly or through compound types, referenced until it
    //! is destroyed (qore#7533)
    /** Builtin declarations are not among its names (type_owner_names), as they are not decided with the
        declarations of Programs; the module ones are referenced when the first Program that the declaration belongs to
        is deleted, while its types are valid, as the module that they belong to can be deleted before the declaration
        (a declaration of a user module's Program that a Program referenced at the end of the process keeps, whose
        types are read when that Program is cleared).  Empty for a hashdecl copy, which references them itself
        (typed_hash_decl_private::copy_module_names)
    */
    std::vector<QoreTypeOwner*> type_owner_module_refs;
    //! the mortal declarations of other Programs that this one names, referenced until it is destroyed (qore#7680)
    /** Taken with type_owner_module_refs by a builtin declaration that becomes mortal at run time (a declaration that
        a binary module added to a Program, the import copy of a builtin class, an instance of such a generic hashdecl;
        qore_type_owner_take_runtime_refs()): the other Program can be deleted first, and its declarations are freed
        with it unless something references them.  The declarations of its own Program are left to its
        QoreTypeOwnerBatch, which decides them together; an instance of a generic hashdecl made on a thread unknown to
        Qore tells them by the ID of the Program (qore#8866).  Once its Program has been deleted, a declaration
        references what it names
    */
    std::vector<QoreTypeOwner*> type_owner_xrefs;
    //! true if the references of qore_type_owner_take_runtime_refs() could not be taken (an allocation failed) and are
    //! taken by the completion of a marking event of the root namespace of its Program (qore#7680); guarded by the type
    //! lock
    bool type_owner_refs_pending = false;
    //! the group of survivors of a Program that the declaration is a member of, if any
    QoreTypeOwnerGroup* type_owner_group = nullptr;
    //! true while the declaration is a live member of its group: its last reference has not been released
    bool type_owner_group_live = false;
    //! true if the declaration holds a reference to itself for its group
    bool type_owner_group_hold = false;
    //! the members of its group that the declaration holds without a reference while it is a member (qore#8817)
    /** The references that it holds on other members beyond its names (getTypeOwnerHeldRefs(): its base classes, for
        example) are released when the group is made, as the group keeps what its live and referenced members hold
        (type_owner_group_reach()); otherwise a member that names a subclass that holds it would keep the subclass
        for the group, and the subclass would keep it, forever.  They are taken again when the declaration leaves the
        group, and before it is destroyed (qore_type_owner_destroying()); a retired member keeps them as it keeps the
        others that it holds (type_owner_retired_held)
    */
    std::vector<QoreTypeOwner*> type_owner_group_held;
    //! the number of entries of the members' type_owner_group_held lists that are this declaration; guarded by the
    //! type lock
    /** While it is not zero, a member that is not retired holds the declaration without a reference (it is the base
        class of a subclass that is still used, for example) and can use all of it: the declaration is then kept for
        the group when its last reference is released, and not retired, also if a derived type names it
    */
    size_t type_owner_group_held_by = 0;
    //! the declarations that the declaration holds without a reference since it was retired (qore#8817)
    /** A retired declaration keeps the mortal declarations that it holds beyond its names (getTypeOwnerHeldRefs(): its
        base classes, for example), whose data its type checks read, as a retired hashdecl keeps its members: they are
        retired, not freed, while it exists (their type_owner_kept_by counts it), so that a base class that only a
        retired subclass held is retired with it instead of being kept by it, and a derived type that the base class
        names (a list of the subclass in a signature) does not keep the subclass retired and both alive.  The
        references are taken again under the same hold of the type lock that ends the keeping, before
        type_owner_kept_by is lowered, when the declaration is freed after its retirement
        (type_owner_release_keeps()); its destructor releases them
    */
    std::vector<QoreTypeOwner*> type_owner_retired_held;
    //! true once type_owner_group_held or type_owner_retired_held got an entry; set under the type lock first
    /** The lists get entries only while the declaration is referenced (a QoreTypeOwnerBatch references its members,
        and a declaration is retired before it is freed), so once it is being destroyed, a declaration whose flag is
        false has no entry and gets none: qore_type_owner_destroying() then does not take the type lock, which every
        destruction of a class, hashdecl or enum would otherwise take (qore#8817)
    */
    std::atomic<bool> type_owner_had_uncounted{false};
    //! true once a declaration keeps what it needs of what it names (type_owner_keeps), until it is freed
    /** A hashdecl keeps every declaration that it names, a class those of the bounds and defaults of its type
        parameters and of the types of its generic base classes.  Set for a retired declaration, for one that will be
        retired when it is released, and for each one that one of them reaches through such names, base classes and
        parents
    */
    bool type_owner_names_kept = false;
    //! the number of retired or concrete declarations that name it without a reference (issue #6419)
    /** A retired hashdecl, which keeps its members (type_owner_keeps), and a concrete declaration of a generic hashdecl
        that it is the generic one of, or whose type arguments or own members have types that it owns or that are built
        on it; a retired declaration is freed only once this is zero
    */
    size_t type_owner_kept_by = 0;
    //! the declarations that this one keeps (their type_owner_kept_by counts it), released when it is freed
    std::vector<QoreTypeOwner*> type_owner_keeps;
    //! true if it is retired, not freed, when its last reference is released; guarded by the type lock
    /** Set for the concrete declarations that the cache of their generic hashdecl gives up: each one stays valid for
        every thread that got it from the cache
    */
    bool type_owner_retire_always = false;
    //! the epoch of the retirement once every derived type that named the declaration was orphaned (issue #6419)
    /** 0 while it is retired and its derived types are not orphaned yet
    */
    uint64_t type_owner_retire_epoch = 0;
    //! true if a derived type could not be orphaned from the declaration: it is kept until library cleanup
    bool type_owner_unfreeable = false;
    //! true once the declaration is being freed after its retirement (qore_type_owner_release_last())
    /** Set under the type lock, when the retirement holds the only reference.  qore_type_owner_release_last() reads it
        without the lock, and must not read an old value: the declaration would then be kept, and never freed.  Two
        things order the flag before that read in another thread:
        - a reference taken under the type lock after the flag was set (qore_pending_class_collect_named_locked()):
          the lock;
        - any other reference: the count.  The thread that frees the declaration releases the retirement's reference
          after it set the flag, and QoreTypeOwnerReferenceCounter::derefShared() reads the count with acquire
          ordering before it leaves the release to qore_type_owner_release_last()
    */
    bool type_owner_freeing = false;
    //! true once its retirement has taken the retired derived types recorded as naming it; guarded by the type lock
    /** A retired derived type found to name it afterwards is orphaned from it at once by the thread that finds it
        (issue #8442)
    */
    bool type_owner_naming_taken = false;
    //! the tombstone of the declaration once it has been made, guarded by the tombstone registry's lock
    /** Made when a derived type is orphaned from the declaration, from the declaration and what it keeps until it is
        freed (type_owner_keeps, type_owner_retired_held); for a declaration that does not make the types built on it
        mortal, before its Program's declarations are released (QoreTypeOwnerBatch)
    */
    const void* type_owner_tombstone = nullptr;
    //! true if the declaration was made in a Program that can be deleted before library cleanup (not a module's), so
    //! that the types derived from it are freed with it (issue #6419); set when it is made
    /** Also true for a concrete declaration of such a generic hashdecl, or whose type arguments name such a
        declaration, whichever Program makes it: set before it is published
    */
    bool type_owner_deletable_pgm = qore_type_owner_in_deletable_program();
    //! the mortal derived types built on the declaration, which keep it until they are freed (issue #6419); guarded
    //! by the type lock
    QoreDerivedTypeLink* type_owner_derived_head = nullptr;
    //! incremented under the type lock by every link into type_owner_derived_head, so that the free of a group of
    //! derived types sees whether one joined between its two scans (issue #6419)
    uint64_t type_owner_derived_link_gen = 0;
    //! true once the method dispatch epoch was bumped for the group of the derived types built on the declaration,
    //! which happens once in the group's lifetime (issue #6419); guarded by the type lock
    bool type_owner_derived_bumped = false;
    //! the snapshot of the group of derived types that a scan took, freed with the declaration (issue #6419); guarded
    //! by the type lock
    std::unique_ptr<QoreDerivedGroupSnapshot> type_owner_derived_snap;
};

//! The QoreTypeOwner of a class, hashdecl or enum declaration's private data \a T
/** A member of the declaration (its last one), so that the layout of the declaration's other members, which the
    code of the type checks reads, is not changed; each call is the method of the same name of the declaration
*/
//! Returns the Program that owns the namespace \a ns, or nullptr (see QoreTypeOwner::getTypeOwnerProgram())
DLLLOCAL const QoreProgram* qore_type_owner_ns_program(const qore_ns_private* ns);

//! Returns the Program that owns the namespace of a hashdecl or an enum (see QoreTypeOwner::getTypeOwnerProgram())
/** Read under the lock of the declaration's namespace, which the Program that owns it takes to clear it before it is
    destroyed (qore#8591)
*/
template <class T>
const QoreProgram* qore_type_owner_program(const T* owner) {
    const QoreProgram* pgm = nullptr;
    owner->withNamespaceLocked([&pgm](const qore_ns_private& n) {
        pgm = qore_type_owner_ns_program(&n);
    });
    return pgm;
}

//! Returns the Program that owns the namespace of a class, which is not dereferenced (qore#8155)
DLLLOCAL const QoreProgram* qore_type_owner_program(const qore_class_private* owner);

//! Returns the ID of the Program that owns the namespace \a ns, or 0 (see QoreTypeOwner::getTypeOwnerProgramId())
/** Called under the lock of the namespace of a declaration, which the Program that owns the namespace takes to clear it
    before the Program is freed (qore#8866)
*/
DLLLOCAL qore_program_id_t qore_type_owner_ns_program_id(const qore_ns_private* ns);

//! Returns the ID of the Program that owns the namespace of a hashdecl or an enum (see
//! QoreTypeOwner::getTypeOwnerProgramId())
/** Read under the lock of the declaration's namespace, as qore_type_owner_program() (qore#8866)
*/
template <class T>
qore_program_id_t qore_type_owner_program_id(const T* owner) {
    qore_program_id_t id = 0;
    owner->withNamespaceLocked([&id](const qore_ns_private& n) {
        id = qore_type_owner_ns_program_id(&n);
    });
    return id;
}

//! Returns the ID of the Program that owns the namespace of a class, which is not dereferenced (qore#8866)
DLLLOCAL qore_program_id_t qore_type_owner_program_id(const qore_class_private* owner);

template <class T>
class QoreTypeOwnerOf : public QoreTypeOwner {
public:
    DLLLOCAL QoreTypeOwnerOf(T* owner) : owner(owner) {
    }

    //! Returns the private data of the declaration
    DLLLOCAL const T* getOwner() const {
        return owner;
    }

    DLLLOCAL virtual const void* getTypeOwnerKey() const {
        return owner->getTypeOwnerKey();
    }

    DLLLOCAL virtual const QoreTypeInfo* getTypeOwnerType() const {
        return owner->getTypeOwnerType();
    }

    DLLLOCAL virtual const QoreTypeInfo* getTypeOwnerOrNothingType() const {
        return owner->getTypeOwnerOrNothingType();
    }

    DLLLOCAL virtual int getTypeOwnerReferenceCount() const {
        return owner->getTypeOwnerReferenceCount();
    }

    DLLLOCAL virtual bool isTypeOwnerSystem() const {
        return owner->isTypeOwnerSystem();
    }

    DLLLOCAL virtual QoreTypeOwner* getTypeOwnerGeneric() const {
        // only a hashdecl can be a concrete declaration
        if constexpr (requires { owner->getTypeOwnerGeneric(); }) {
            return owner->getTypeOwnerGeneric();
        } else {
            return nullptr;
        }
    }

    DLLLOCAL virtual bool isTypeOwnerModule() const {
        return owner->isTypeOwnerModule();
    }

    DLLLOCAL virtual bool keepsTypeOwnerMembers() const {
        return owner->keepsTypeOwnerMembers();
    }

    DLLLOCAL virtual void retireTypeOwner() {
        owner->retireTypeOwner();
    }

    DLLLOCAL virtual void freeTypeOwner() {
        owner->freeTypeOwner();
    }

    DLLLOCAL virtual void getTypeOwnerNames(std::vector<QoreTypeOwner*>& names) const {
        owner->getTypeOwnerNames(names);
    }

    DLLLOCAL virtual void getTypeOwnerModuleSignatureNames(std::vector<QoreTypeOwner*>& names) const {
        owner->getTypeOwnerModuleSignatureNames(names);
    }

    DLLLOCAL virtual void getTypeOwnerHeldRefs(std::vector<QoreTypeOwner*>& refs) const {
        owner->getTypeOwnerHeldRefs(refs);
    }

    DLLLOCAL virtual const QoreProgram* getTypeOwnerProgram() const {
        return qore_type_owner_program(owner);
    }

    DLLLOCAL virtual qore_program_id_t getTypeOwnerProgramId() const {
        return qore_type_owner_program_id(owner);
    }

    DLLLOCAL virtual void getTypeOwnerCachedDecls(std::vector<QoreTypeOwner*>& owners) const {
        owner->getTypeOwnerCachedDecls(owners);
    }

    DLLLOCAL virtual void refTypeOwner() {
        owner->refTypeOwner();
    }

    DLLLOCAL virtual void derefTypeOwner() {
        owner->derefTypeOwner();
    }

private:
    T* owner;
};

#ifdef DEBUG
//! Returns true if \a owner is a declaration that has not been freed (debug builds)
DLLLOCAL bool qore_type_owner_is_live(const QoreTypeOwner* owner);

//! Makes the assertion that a tombstone is made only from declarations that are not freed fail for the declarations
//! with the name given, which are not changed; an empty name: for none (debug builds)
/** Shows that the assertion covers a path, without a declaration that is freed
*/
DLLLOCAL void qore_dbg_type_tombstone_refuse_source(const char* name);

//! Returns the number of type parameters of classes and hashdecls whose declaration was not found when a tombstone was
//! made, which fails (debug builds); 0 in normal use
DLLLOCAL int64_t qore_dbg_tombstone_type_param_misses();

//! Returns the number of declarations of Programs (not builtin ones) that have not been freed (debug builds)
/** Called at the end of qore_cleanup(): a declaration that is still alive then was leaked, unless its owner keeps it
    on purpose (a Program held at static scope)
*/
DLLLOCAL size_t qore_count_live_user_type_owners();

//! Returns the process-wide lock of the type retirement machinery with the given name, or nullptr (debug builds)
/** The names are those of the locks' fork handlers: \c "type_wait_entry", \c "type_epoch_holds",
    \c "type_tombstones", \c "generic_cache_registry", \c "type_owner_registry" and \c "type_info_registry"; for
    dbg_fork_while_type_lock_held() (qore#7549)
*/
DLLLOCAL std::mutex* qore_type_dbg_fork_lock(const char* name);
//! Returns the lock of qore_type_dbg_fork_lock() that thread.cpp owns, or nullptr (debug builds)
DLLLOCAL std::mutex* qore_thread_type_dbg_fork_lock(const char* name);
//! Returns the lock of the registry of tombstones (debug builds)
DLLLOCAL std::mutex* qore_type_tombstone_dbg_fork_lock();
//! Returns the number of armed epoch holds (QoreTypeEpochHold) of type retirement (debug builds, qore#7549)
DLLLOCAL size_t qore_type_epoch_hold_count();
#endif

//! The reference count of a declaration; see QoreTypeOwner
/** References are taken and released without a lock, except the last one: derefShared() releases every other one, and
    qore_type_owner_release_last() the last one, under the type lock
*/
class QoreTypeOwnerReferenceCounter : public QoreReferenceCounter {
public:
    //! Releases a reference if it is not the last one
    /** @return true if it was released; false if it can be the last one: nothing was done then
    */
    DLLLOCAL bool derefShared() const {
        // acquire, also when the exchange fails, as either can read the 1 that ends the loop: if another thread
        // released its reference before, the caller then reads what that thread wrote before its release without a
        // lock (QoreTypeOwner::type_owner_freeing)
        int r = references.load(std::memory_order_acquire);
        assert(r > 0);
        while (r > 1) {
            // ordered as QoreReferenceCounter::ROdereference()
            if (references.compare_exchange_weak(r, r - 1, std::memory_order_seq_cst, std::memory_order_acquire)) {
                return true;
            }
        }
        return false;
    }
};

//! What the release of a reference to a declaration leaves to its caller; see qore_type_owner_release_last()
enum class QoreTypeOwnerRelease : unsigned char {
    //! the declaration has other references
    Referenced,
    //! it was the last reference; the declaration was retired, or it is kept: the caller must not free it
    Kept,
    //! it was the last reference; the caller frees the declaration
    Free,
};

//! Releases a reference to a declaration that can be its last one, and decides what becomes of the declaration if it
//! is; see QoreTypeOwner
/** The type lock is taken before the reference is released, and the declaration is decided before the lock is
    released, so that no other thread can take and release a reference in between and decide it as well.  The caller
    does not hold the type lock (asserted in debug builds) and, unless \c Free is returned, does not use the
    declaration afterwards.

    The type lock is not taken for a declaration that is not decided: a builtin one, one that is destroyed with its
    object, one that is freed after its retirement, and any one at library cleanup.

    @param owner the declaration
    @param refs its reference count, in which the caller has a reference
    @param destroying true if the declaration is destroyed with its object in any case
*/
DLLLOCAL QoreTypeOwnerRelease qore_type_owner_release_last(QoreTypeOwner* owner,
        const QoreTypeOwnerReferenceCounter& refs, bool destroying = false);

//! Sets the flags of the parameterized class types made before a declaration that a type argument names became mortal
//! (QoreParameterizedClassTypeInfo::upgradeUserTypeArgs(); qore#7540)
/** @param marked_types the types of the declarations that became mortal; nothing is scanned if no derived type was
    made from one of them
    @param all true to scan in any case (the completion of a marking event that did not complete)
*/
DLLLOCAL void qore_upgrade_program_local_derived_types(const type_vec_t& marked_types, bool all = false);

//! Gives builtin declarations that became mortal at run time the references to the declarations that they name now
//! (qore#7540, qore#7533, qore#7680)
/** A declaration of a Program takes the references to the binary module declarations that it names at its first
    QoreTypeOwnerBatch; one that a binary module added to a Program at run time (and the import copy of a builtin class,
    and an instance of such a generic hashdecl) has none before its Program's teardown, which can come after the module
    that it names is deleted (at process exit, a native module that no user module requires is deleted before the user
    modules' Programs), so it takes them when it becomes mortal (type_owner_module_refs).  It also references the
    mortal declarations of other Programs that it names (type_owner_xrefs), which are freed with their Program while it
    can still read them; those of \a root, its own Program's root namespace, and the other declarations of \a owners
    are left to its Program's batch.  A builtin declaration that is not mortal yet is a module declaration here: it is
    referenced with the module ones, also if it is marked later.

    All or nothing: every list is made before any reference is taken, so that a failed allocation takes none (the
    caller then records the declarations for a retry: qore_root_ns_private::takeRuntimeRefs()).  The declaration must
    be complete when it becomes mortal: a method or member added to it later is not walked for them.  Called under the
    runtime namespace write lock of \a root, if any; takes the type lock

    @param owners the declarations
    @param root the root namespace of a Program, whose declarations are not referenced, or nullptr
    @param own_pgm_id with no \a root, the ID of the Program whose declarations are not referenced, or 0: the Program
    that owns the namespace of an instance of a generic hashdecl made on a thread unknown to Qore, which cannot enter
    the namespace to read its root (qore#8866)

    @return true if the references were taken (or nothing was to be taken), false if an allocation failed
*/
DLLLOCAL bool qore_type_owner_take_runtime_refs(const std::vector<QoreTypeOwner*>& owners,
        const qore_root_ns_private* root, qore_program_id_t own_pgm_id = 0);

//! Flags the declarations of \a owners whose references of qore_type_owner_take_runtime_refs() are not taken as
//! pending (QoreTypeOwner::type_owner_refs_pending) and returns the number flagged now; takes the type lock, does not
//! allocate or throw (qore#7680)
DLLLOCAL size_t qore_type_owner_set_refs_pending(const std::vector<QoreTypeOwner*>& owners);

//! Appends the declarations of \a all that are flagged as pending to \a pending; takes the type lock (qore#7680)
DLLLOCAL void qore_type_owner_get_refs_pending(const std::vector<QoreTypeOwner*>& all,
        std::vector<QoreTypeOwner*>& pending);

#ifdef DEBUG
//! Makes the next \a count calls of qore_type_owner_take_runtime_refs() fail as an allocation failure would (debug
//! builds; qore#7680)
DLLLOCAL void qore_dbg_fail_next_runtime_refs(int count);

//! Returns the number of survivors of deleted Programs that only each other keep and that hold references to mortal
//! declarations of other Programs (type_owner_xrefs or type_owner_module_refs; debug builds, qore#7680)
/** Two Programs whose declarations name each other keep them until library cleanup, which frees them; any other such
    cycle is unexpected
*/
DLLLOCAL size_t qore_dbg_cross_program_cycle_count();

//! Returns the number of declarations of other Programs that \a o references (QoreTypeOwner::type_owner_xrefs); takes
//! the type lock (debug builds, qore#8866)
DLLLOCAL size_t qore_dbg_type_owner_xrefs(const QoreTypeOwner* o);

//! Collects the names of the user declarations that \a types name, as qore_type_owner_keep_names() does, and those of
//! the declarations that \a keeper keeps, and returns the number of types read; takes the type lock (debug builds)
/** Types nested more deeply than \a max_depth are not read; -1 stands for the depth that qore_type_owner_keep_names()
    reads
*/
DLLLOCAL size_t qore_dbg_type_owner_names(const QoreTypeOwner* keeper, const std::vector<const QoreTypeInfo*>& types,
    int max_depth, std::set<std::string>& named, std::set<std::string>& kept);

//! Returns the number of builtin declarations added at run time to a namespace that no Program owns (a module's or
//! the static system namespace) that name a mortal declaration of a Program (debug builds, qore#7680)
/** They take no reference to it, which would keep it until library cleanup; a binary module must add such a
    declaration to the Program's own namespace
*/
DLLLOCAL int64 qore_dbg_unowned_program_local_names();

//! Returns the number of builtin variants refused because they were added to a namespace that no Program owns and
//! named a mortal declaration of a Program (debug builds, qore#7680)
DLLLOCAL int64 qore_dbg_refused_shared_variants();

//! Counts a refused builtin variant (qore_dbg_refused_shared_variants(); debug builds)
DLLLOCAL void qore_dbg_count_refused_shared_variant();

//! Counts a declaration added at run time to a namespace that no Program owns if it names a mortal declaration
//! (qore_dbg_unowned_program_local_names(); debug builds)
DLLLOCAL void qore_dbg_check_unowned_names(const QoreTypeOwner* owner);
#endif

//! Returns true once a builtin declaration became mortal at run time in any Program (qore#7680)
/** Until then, no builtin variant of a namespace that no Program owns can name a mortal declaration, and the walk of
    its signature is skipped
*/
DLLLOCAL bool qore_runtime_mortal_decls_exist();

//! Records that a builtin declaration became mortal at run time (qore_runtime_mortal_decls_exist())
DLLLOCAL void qore_set_runtime_mortal_decls_exist();

#ifdef DEBUG
//! Returns the number of scans of qore_upgrade_program_local_derived_types() (debug builds; qore#7540)
DLLLOCAL int64 qore_dbg_program_local_derived_type_scans();
#endif


#ifdef DEBUG
//! Releases the value that dbg_keep_until_cleanup() keeps, if any; called by qore_cleanup() after the binary modules
//! are deleted, where the Programs that their owners keep are cleared (qore#7540)
DLLLOCAL void qore_dbg_release_cleanup_holder();
#endif

//! Called by the destructor of a declaration before it releases the references that it holds beyond its names
//! (getTypeOwnerHeldRefs()): takes again the ones that it held without a reference as a member of a group (qore#8817)
DLLLOCAL void qore_type_owner_destroying(QoreTypeOwner* owner);

//! Called by the destructor of a declaration: releases the names that it counted, which can free retired ones
DLLLOCAL void qore_type_owner_destroyed(QoreTypeOwner* owner);

//! Adds the declaration of a type to \a names if the type is the type of a user class, hashdecl or enum other than
//! \a self, or its or-nothing type; otherwise, if \a module_names is true, the binary module declarations that the type
//! names, directly or through the types that it is made of (see qore_type_owner_add_module_names())
/** QoreTypeOwnerBatch separates the module declarations (QoreTypeOwner::type_owner_module_refs); \a module_names is
    false for a hashdecl copy, which references them itself (qore#7533)
*/
DLLLOCAL void qore_type_owner_add_name(std::vector<QoreTypeOwner*>& names, const QoreTypeInfo* ti,
        const QoreTypeOwner* self, bool module_names = true);

//! Adds the binary module declarations (QoreTypeOwner::isTypeOwnerModule()) that a type names, directly or through
//! the types that it is made of (element, member, argument, parameter and return types), once each
/** A hashdecl copy, which shares the types of its source's members, references them (qore#7533)
*/
DLLLOCAL void qore_type_owner_add_module_names(std::vector<QoreTypeOwner*>& names, const QoreTypeInfo* ti);

//! The binary module declarations that each binary module class names in its own types, computed once per caller
//! (QoreTypeOwner::getTypeOwnerModuleSignatureNames())
typedef std::map<const QoreTypeOwner*, std::vector<QoreTypeOwner*>> qore_type_owner_module_names_cache_t;

//! Adds the binary module declarations that the binary module classes in \a names name in their own types (qore#7533)
/** \a names lists binary module declarations (QoreTypeOwner::isTypeOwnerModule()); for each that is in it when called,
    the declarations of QoreTypeOwner::getTypeOwnerModuleSignatureNames() are added once each, but not walked in
    turn.  \a cache, if given, keeps what each declaration names for the next call (a QoreTypeOwnerBatch walks each
    module class once)
*/
DLLLOCAL void qore_type_owner_add_module_class_names(std::vector<QoreTypeOwner*>& names,
        qore_type_owner_module_names_cache_t* cache = nullptr);

//! Decides what happens to the declarations of a Program whose namespace is deleted (see QoreTypeOwner)
/** Holds a reference to each declaration of the namespace while the namespace is deleted; afterwards, the declarations
    that something else still references survive, and count the declarations that they name; the others are retired
    if derived types or surviving or retired declarations name them, and freed otherwise
*/
class QoreTypeOwnerBatch {
public:
    //! Takes a reference to each user declaration of the namespace and of its subnamespaces
    DLLLOCAL QoreTypeOwnerBatch(qore_ns_private& ns);

    //! Takes a reference to each of the given user declarations, which are destroyed together (the declarations that
    //! a rollback of a parse removes)
    DLLLOCAL QoreTypeOwnerBatch(const std::vector<QoreTypeOwner*>& all);

    //! Decides the fate of the declarations and releases the references
    DLLLOCAL ~QoreTypeOwnerBatch();

private:
    std::vector<QoreTypeOwner*> owners;

    DLLLOCAL void init(const std::vector<QoreTypeOwner*>& all);
};

//! Returns the number of declarations retired and not freed yet (see QoreTypeOwner)
DLLLOCAL size_t qore_retired_type_owner_count();

#ifdef DEBUG
//! The points at which a debug hold can stop the retirement or free of declarations (issue #8442)
enum QoreTypeRetirementHoldPoint : int {
    //! a retirement, after the declaration was marked retired, before its purge
    QTRH_RETIRED = 0,
    //! a retirement, after its purge took the derived types, before they are orphaned
    QTRH_PURGED = 1,
    //! a retirement, after it orphaned its derived types that name other declarations, before it records them
    QTRH_ORPHANED = 2,
    //! the orphaning of derived types from declarations whose retirement took its record, before it orphans them
    QTRH_LATE = 3,
    //! qore_type_retirement_free(), after it read its candidates, before it reads the epochs of the threads
    QTRH_FREE_CANDIDATES = 4,
    //! the hand-off of derived types made immortal, after it orphaned them, before it records them
    QTRH_IMMORTAL_ORPHANED = 5,
    //! the hand-off of derived types made immortal, at its start, before it publishes its epoch
    QTRH_IMMORTAL_START = 6,
    //! the making of a union type, after the value types of its members were taken, before it is made with the lock
    QTRH_UNION_VALUE_TYPES = 7,
    //! the making of a concrete declaration of a generic hashdecl, once it keeps the generic one, before it is added to
    //! the cache of the generic one
    QTRH_INSTANCE_KEPT = 8,
    //! the making of a concrete declaration, once the cache holds it, before it is returned
    QTRH_INSTANCE_ADDED = 9,
    //! the release of a reference to a declaration that can be the last one, before it takes the lock
    //! (qore_type_owner_release_last())
    QTRH_RELEASE_LAST = 10,
    //! the deletion of a Program, after it made the tombstones that are made then, before it releases any declaration
    QTRH_BATCH = 11,
    QTRH_COUNT = 12,
};

//! Holds the calling thread at \a point if the hold is armed for it; returns true if it was held
/** \param point the point (QoreTypeRetirementHoldPoint)
    \param start called once if the thread is held, before any other thread is told so
*/
DLLLOCAL bool qore_type_dbg_retirement_hold(int point, void (*start)() = nullptr);
//! Returns how often a thread held at QTRH_RELEASE_LAST found its declaration decided by another thread, and sets the
//! number to 0
DLLLOCAL int64_t qore_type_dbg_decided_twice();
//! Arms the hold at \a point for the thread \a tid (0: any thread), once; returns false for an unknown point
DLLLOCAL bool qore_type_dbg_retirement_hold_arm(int point, int tid);
//! Waits until a thread is held at \a point; returns false on timeout
DLLLOCAL bool qore_type_dbg_retirement_hold_wait(int point, int64_t timeout_ms);
//! Releases the thread held at \a point, if any, and disarms it; with \a done_timeout_ms > 0, waits until the
//! thread completed what the point guards (QTRH_FREE_CANDIDATES: the free returned) and returns false on timeout
DLLLOCAL bool qore_type_dbg_retirement_hold_release(int point, int64_t done_timeout_ms);
//! Diagnostics captured by the one-shot ABA simulation in qore_type_retirement_free() (qore#9622)
struct QoreTypeRetirementAbaInfo {
    int64_t count = 0;
    int64_t retargeted = 0;
    int64_t genuine_reuse = 0;
    uint64_t min_epoch = 0;
    uint64_t max_cand_epoch = 0;
    uint64_t min_live_epoch = 0;
};
//! Arms a one-shot ABA address-reuse simulation for \a tid (0: any thread, <0: disarm) in qore_type_retirement_free()
//! (qore#9622)
DLLLOCAL void qore_type_dbg_retirement_aba_arm(int tid);
//! Returns the number of candidates matched to live newer-epoch owners by the last armed ABA simulation (qore#9622)
DLLLOCAL int64_t qore_type_dbg_retirement_aba_count();
//! Returns full epoch and match diagnostics from the last armed ABA simulation (qore#9622)
DLLLOCAL QoreTypeRetirementAbaInfo qore_type_dbg_retirement_aba_info();
//! Adds, for each class, hashdecl and enum spec of \a ti and of the element types of its complex specs (one level),
//! whether it names a tombstone; the pointers are compared, not read
/** The element types read must be derived types (a union, for example) or the types of tombstones, which are kept
*/
DLLLOCAL void qore_type_dbg_decl_spec_tombstones(const QoreTypeInfo* ti, std::vector<bool>& out, int depth = 0);
#endif

//! Counts the declarations and derived types kept until library cleanup, by kind, and the cache entries, for debug
//! checks (issue #6419)
DLLLOCAL void qore_type_retention_breakdown(std::map<std::string, int64_t>& out);

//! Returns the number of groups of declarations that survived their Program and are not collected yet
DLLLOCAL size_t qore_type_owner_group_count();

//! Returns the number of survivors of deleted Programs that only each other keep (see delete_qore_types()), which the
//! library cleanup frees; nothing is freed
DLLLOCAL size_t qore_cyclic_type_owner_count();

//! The global epoch of type retirement (issue #6419; see design/derived-type-retirement.md)
/** Incremented once for each retirement of declarations or derived types; each retired item records the epoch after
    the increment.  A thread publishes the epoch when it enters Qore code (its Program context is set from none) and
    clears it when it leaves (see qore_type_retirement_scan()): an item retired at epoch E can be freed once no thread
    runs Qore code since an epoch before E.  Nothing is freed before library cleanup yet; the epochs are bookkeeping,
    reported by qore_type_retirement_info().
*/
DLLLOCAL extern std::atomic<uint64_t> qore_type_retire_epoch;

//! The bookkeeping of the declarations and derived types retired and not freed yet (see qore_type_retire_epoch)
struct QoreTypeRetirementInfo {
    //! the current epoch
    uint64_t epoch = 0;
    //! the number of declarations retired and not freed
    size_t pending_declarations = 0;
    //! the number of derived types retired and not freed
    size_t pending_derived_types = 0;
    //! the number of those declarations whose grace period has passed: no thread runs Qore code since before them
    size_t freeable_declarations = 0;
    //! the number of those declarations that are kept until library cleanup (type_owner_unfreeable)
    size_t unfreeable_declarations = 0;
    //! the number of those derived types whose grace period has passed
    size_t freeable_derived_types = 0;
    //! the epoch of the oldest item retired and not freed, or 0 if there is none
    uint64_t oldest_pending_epoch = 0;
    //! the epoch of the newest item retired and not freed, or 0 if there is none
    uint64_t newest_pending_epoch = 0;
    //! the lowest epoch of the threads that run Qore code, or 0 if no thread does
    uint64_t min_active_epoch = 0;
    //! the number of retired declarations freed before library cleanup
    int64_t freed_declarations = 0;
    //! the number of mortal derived types freed with their bases (issue #6419)
    int64_t freed_derived_types = 0;
    //! the number of mortal derived types made and not freed (issue #6419)
    int64_t live_mortal_derived_types = 0;
    //! the epoch that the caches of type paths and instanceof results are validated with: bumped once for each
    //! group of mortal derived types before it is freed (issue #6419)
    uint64_t derived_free_epoch = 0;
    //! the numbers of tombstones made (see qore_class_tombstone())
    size_t tombstone_classes = 0;
    size_t tombstone_hashdecls = 0;
    size_t tombstone_enums = 0;
    //! the number of times that a declaration was written to a fingerprint, which finds the tombstone of a declaration
    size_t fingerprinted_declarations = 0;
    //! true if the next scan examines the retired declarations and the groups of survivors
    //! (qore_type_retirement_pending) (qore#8923)
    bool retirement_pending = false;
    //! the number of cycle searches answered by the cached negative result (qore_free_retired_cycles()) (qore#8923)
    int64_t neg_cycle_cache_hits = 0;
    //! the number of cached negative results dropped because a derived type that blocked a declaration changed
    //! (type_owner_neg_blockers_unchanged()) (qore#8923)
    int64_t neg_cycle_cache_blocker_invalidations = 0;
    //! the number of scans started (qore_type_retirement_free()); a scan whose number is a multiple of
    //! QORE_TYPE_CYCLE_BLOCKER_CHECK_RATE checks the blockers of a cached negative result, as the first scan of a burst
    //! does, but not if it is in a pause of the full scans (qore#8923)
    int64_t retirement_scans = 0;
#ifdef DEBUG
    //! the number of full thread scans performed by qore_type_retirement_scan*() (qore#9410)
    int64_t full_thread_scans = 0;
    //! the number of scans answered by the O(1) epoch-witness fast path without a full thread scan (qore#9410)
    int64_t witness_cache_hits = 0;
    //! the number of scans that did not examine all retired declarations
    int64_t partial_scans = 0;
    //! the number of pauses of the full scans that ended because of their time
    int64_t timed_scan_bursts = 0;
#endif
};

//! Returns the bookkeeping of the retired declarations and derived types; the threads are scanned after the items are
//! counted, so an item counted as freeable is one that no thread can read
DLLLOCAL void qore_type_retirement_info(QoreTypeRetirementInfo& info);

//! Frees the retired declarations that no thread can read and nothing leads to anymore (issue #6419)
/** Every thread has passed a quiescent point since the declaration's retirement epoch, no derived type or declaration
    names it, and nothing but its retirement holds a reference to it.  Cheap when nothing is pending; never waits.
    Called after retirements, at the outermost exit of a thread from Qore code, at the end of a quiescent wait and by
    the debug hooks; a call made while one runs in the same thread does nothing.  With many retired declarations, only
    some scans examine all of them (type_owner_scan_begin()).

    @param drain_all if true, all retired declarations are examined, and every group of survivors with holds that no
    sweep released yet is swept; otherwise a scan sweeps such a group only once the scans since its last sweep pay for
    it (qore_drain_unswept_groups())

    @return the number of declarations freed
*/
DLLLOCAL size_t qore_type_retirement_free(bool drain_all = false);

#ifdef DEBUG
//! Makes a pause of the full scans of the retired declarations as old as the longest one; returns false without one
DLLLOCAL bool qore_dbg_type_scan_pause_expire();
#endif

//! Makes a mortal derived type immortal, with the mortal derived types that it is built on and caches, as an
//! immortal type built on it does; returns true if \a ti was mortal (issue #6419)
/** For the debug hook that tests the stage 1 orphaning of immortal derived types with the types of values; the next
    scan hands the type to the stage 1 orphaning if a base is retired
*/
DLLLOCAL bool qore_make_derived_type_immortal_now(const QoreTypeInfo* ti);

#ifdef DEBUG
//! Makes the \a n-th next snapshot of a group of mortal derived types fail with std::bad_alloc (0: none); returns the
//! countdown that was left: 0 if the failure armed before happened (issue #6419; tests)
DLLLOCAL int qore_dbg_fail_derived_group_snapshot(int n);

//! Holds the thread \a tid when it next releases a reference to a mortal derived type (any, retired or not: the
//! thread is held at its first such release), after the release and without a published epoch, until
//! qore_dbg_release_derived_deref() (issue #6419; tests)
DLLLOCAL void qore_dbg_hold_derived_deref(int tid);
//! As qore_dbg_hold_derived_deref(), but the thread is held in Qore code with its published epoch, as a thread that
//! releases a reference to a type that it still uses
DLLLOCAL void qore_dbg_hold_derived_deref_in_code(int tid);
//! As qore_dbg_hold_derived_deref(), but the thread is held before the release, after it read whether the type is
//! retired (qore_deref_derived_type()), without a published epoch (qore#8923)
DLLLOCAL void qore_dbg_hold_derived_deref_before_release(int tid);
//! Waits until a thread is held by qore_dbg_hold_derived_deref(); returns false on timeout
DLLLOCAL bool qore_dbg_wait_derived_deref_held(int timeout_ms);
//! Releases the thread held by qore_dbg_hold_derived_deref() (or disarms the hold)
DLLLOCAL void qore_dbg_release_derived_deref();
//! Returns true if the type that the thread held by qore_dbg_hold_derived_deref() released was not freed; called
//! while the thread is held
DLLLOCAL bool qore_dbg_derived_deref_held_type_live();
//! Holds the thread \a tid in its next scan that reaches the second phase of the free of the groups of retired
//! derived types, after it read the epochs of the threads and before it takes the type lock again, until
//! qore_dbg_release_type_scan() (issue #6419; tests of concurrent scans)
DLLLOCAL void qore_dbg_hold_type_scan(int tid);
//! Waits until a thread is held by qore_dbg_hold_type_scan(); returns false on timeout
DLLLOCAL bool qore_dbg_wait_type_scan_held(int timeout_ms);
//! Releases the thread held by qore_dbg_hold_type_scan() (or disarms the hold)
DLLLOCAL void qore_dbg_release_type_scan();
//! Returns the minimum epoch of the threads in Qore code that the last scan held by qore_dbg_hold_type_scan() read
//! (0: no thread was in Qore code)
DLLLOCAL uint64_t qore_dbg_type_scan_held_min_epoch();
//! the outcome of the publication of a negative result of the cycle search in a phase of a scan (qore#8923)
enum qore_dbg_neg_publication_e : int {
    //! not attempted: a guard other than the extra-reference latch failed, or the phase did not run
    QDNP_NONE = 0,
    //! published
    QDNP_PUBLISHED = 1,
    //! vetoed: a retired declaration had an extra reference at its eligibility read in this phase
    QDNP_VETOED = 2,
    //! vetoed in phase 2: a retired declaration had an extra reference at its eligibility read in phase 1
    QDNP_VETOED_PHASE1 = 3,
};
//! the outcome of a reference injected by qore_dbg_inject_owner_ref() (qore#8923)
struct DLLLOCAL QoreDbgOwnerRefInjection {
    //! the phase that the reference was injected in: 0 = not injected
    int fired_phase = 0;
    //! the reference count of the declaration before the reference was taken (-1: not injected)
    int count_before = -1;
    //! the reference count of the declaration while the reference was held (-1: not injected)
    int count_during = -1;
    //! the reference count of the declaration after the reference was released (-1: not injected)
    int count_after = -1;
    //! the outcome of the publications of the scan that injected it
    qore_dbg_neg_publication_e phase1 = QDNP_NONE;
    qore_dbg_neg_publication_e phase2 = QDNP_NONE;
};
//! the longest type name that qore_dbg_inject_owner_ref() accepts, in bytes
#define QORE_DBG_INJECT_TYPE_NAME_MAX 255
//! Makes the calling thread take a second reference to the retired declaration whose type is named \a type_name (that
//! holds its retirement reference) in the eligibility pass of phase \a phase (1 or 2) of the cycle search of its next
//! scan that examines it, before the pass reads its reference count, and release it after the pass is done with it and
//! before anything is published; one shot; nothing waits (qore#8923); returns false (and arms nothing) if the name,
//! of \a len bytes, is longer than QORE_DBG_INJECT_TYPE_NAME_MAX or contains a NUL character; the calling thread is
//! then disarmed and its last outcome reset, as by qore_dbg_inject_owner_ref_reset()
DLLLOCAL bool qore_dbg_inject_owner_ref(const char* type_name, size_t len, int phase);
//! Disarms qore_dbg_inject_owner_ref() in the calling thread and resets its last outcome (qore#8923)
DLLLOCAL void qore_dbg_inject_owner_ref_reset();
//! Disarms qore_dbg_inject_owner_ref() in the calling thread
DLLLOCAL void qore_dbg_inject_owner_ref_clear();
//! Returns the outcome of the last reference injected by qore_dbg_inject_owner_ref() in the calling thread
DLLLOCAL QoreDbgOwnerRefInjection qore_dbg_inject_owner_ref_result();
//! Makes the \a n th allocation of the collection of the types that a type made immortal keeps fail with
//! std::bad_alloc in the calling thread (0: off; the allocations of other threads are not counted); returns the
//! previous countdown
DLLLOCAL int qore_dbg_fail_immortal_cascade(int n);
//! The points of the free of retired declarations where a debug build can make an allocation fail (issue #6419)
enum qore_retirement_alloc_point_e : int {
    //! the start of a hand-off of immortal derived types to stage 1 (qore_retire_immortal_derived_types())
    QRAP_HANDOFF_START = 1,
    //! a hand-off of immortal derived types, after the types were orphaned from their retired bases
    QRAP_HANDOFF_ORPHANED = 2,
    //! qore_type_retirement_free(): the record of a candidate for the free
    QRAP_FREE_CANDIDATE = 3,
    //! qore_type_retirement_free(): the scan of the threads' epochs (synthetic: the scan allocates nothing; the point
    //! checks that a failure there leaves the free's state reset)
    QRAP_FREE_SCAN = 4,
    //! qore_type_retirement_free(): the list of the declarations to free
    QRAP_FREE_TO_FREE = 5,
    //! a hand-off of immortal derived types, under the type lock after the records of the named declarations
    QRAP_HANDOFF_RECORDED = 6,
    //! QoreGenericCacheRegistry::evict(): the collection of the caches to evict, which leaves the eviction
    //! incomplete (only when a cache has an entry)
    QRAP_CACHE_EVICT = 7,
    //! qore_free_retired_cycles(): phase 1 cycle search / snapshot container allocation (qore#8923)
    QRAP_CYCLE_PHASE1 = 8,
    //! qore_free_retired_cycles(): phase 2 cycle search / dead-type container allocation (qore#8923)
    QRAP_CYCLE_PHASE2 = 9,
    //! type_owner_group_sweep(): the lists of the members kept and released, allocated before the group is changed
    //! (qore#8923)
    QRAP_GROUP_SWEEP = 10,
    //! type_owner_collect_group(): the list of the holds released, allocated before the group is changed (qore#8923)
    QRAP_GROUP_COLLECT = 11,
    //! type_owner_release(): the append to the queue of the releases of the calling thread while it drains it
    //! (qore#8923)
    QRAP_RELEASE_QUEUE = 12,
    //! the making of a concrete declaration of a generic hashdecl, once it keeps what it names, before it is added to
    //! the cache of the generic one
    QRAP_INSTANCE_KEPT = 13,
    //! the number of the points plus one: a point is from 1 to QRAP_COUNT - 1
    QRAP_COUNT = 14,
};

//! Makes the \a n th next pass of the calling thread through \a point fail with std::bad_alloc (\a n 0: off); one
//! point is armed per thread, and the passes of other threads are not counted; the pass that fails disarms it;
//! returns the previous countdown of the thread (issue #6419; tests)
DLLLOCAL int qore_dbg_fail_retirement_alloc(int point, int n);

//! A point of the free of retired declarations where qore_dbg_fail_retirement_alloc() can make an allocation fail
DLLLOCAL void qore_dbg_retirement_alloc(int point);
//! Compares the counters of a mortal derived type as the second phase of a scan does: \a same_unchanged is set to the
//! result for the counters themselves, \a moved_unchanged for counters with a reference moved to another shard (the
//! same sums); returns false if the type is not a mortal derived type
DLLLOCAL bool qore_dbg_type_ref_counts_compare(const QoreTypeInfo* ti, bool& same_unchanged, bool& moved_unchanged);

//! Returns the derived types that the derived type \a ti is built on directly (issue #6419; tests)
DLLLOCAL std::vector<const QoreTypeInfo*> qore_dbg_derived_type_components(const QoreTypeInfo* ti);
#endif

//! Called when library cleanup starts (every thread has ended): from then on, the declarations retired are kept until
//! library cleanup frees them, with their derived types, without tombstones (see qore_type_retirement_free())
DLLLOCAL void qore_type_retirement_shutdown();

//! true while retired declarations wait to be freed (see qore_type_retirement_free())
DLLLOCAL extern std::atomic<bool> qore_type_retirement_pending;

//! Returns the tombstone of a class: an empty, immortal class equal to it (see lib/QoreTypeTombstone.cpp), the class
//! itself if it is builtin, or nullptr if it cannot be made; the caller holds no type lock
DLLLOCAL const QoreClass* qore_class_tombstone(const QoreClass* qc);
//! Returns the tombstone of a hashdecl; see qore_class_tombstone()
DLLLOCAL const TypedHashDecl* qore_hashdecl_tombstone(const TypedHashDecl* hd);
//! Returns the tombstone of an enum; see qore_class_tombstone()
DLLLOCAL const QoreEnumDecl* qore_enum_tombstone(const QoreEnumDecl* ed);
//! Returns the type built on the tombstones of the declarations that a type names (the type itself if it names none);
//! \a ok is false if one cannot be made
/** \a owner: the retired declaration whose own type \a ti is, if any; the caller makes it unfreeable if the call fails,
    and later calls for it fail without making anything
*/
DLLLOCAL const QoreTypeInfo* qore_type_tombstone(const QoreTypeInfo* ti, bool& ok,
    const QoreTypeOwner* owner = nullptr);
//! Returns true if the declaration is a tombstone
DLLLOCAL bool qore_is_type_tombstone(const void* decl);
//! Returns the numbers of tombstones made and of the declarations written to fingerprints to find them
DLLLOCAL void qore_type_tombstone_counts(size_t& classes, size_t& hashdecls, size_t& enums, size_t& written);
//! Frees the tombstones at library cleanup, except those of the type parameters of functions
DLLLOCAL void qore_free_type_tombstones();
//! Frees the tombstones of the type parameters of functions, once library cleanup has freed the types that name them
DLLLOCAL void qore_free_type_param_tombstones();
//! Makes the tombstone of a declaration whose types a derived type names, while it is alive (QoreTypeOwnerBatch)
DLLLOCAL void qore_type_owner_make_tombstone(QoreTypeOwner* owner);

//! Holds back the free of what is retired after the epoch of the thread that armed it, while it lives (issue #6419)
/** For work that a thread hands to a thread that has no epoch of its own (a work item of the JIT's background compiler,
    whose IR the handing thread read): the scan of the threads counts each armed hold as a thread with that epoch.
    Movable with the work; empty until it is armed.
*/
class QoreTypeEpochHold {
public:
    DLLLOCAL QoreTypeEpochHold() = default;
    DLLLOCAL QoreTypeEpochHold(QoreTypeEpochHold&& old) : id(old.id) {
        old.id = 0;
    }
    DLLLOCAL QoreTypeEpochHold& operator=(QoreTypeEpochHold&& old) {
        if (this != &old) {
            release();
            id = old.id;
            old.id = 0;
        }
        return *this;
    }
    DLLLOCAL QoreTypeEpochHold(const QoreTypeEpochHold&) = delete;
    DLLLOCAL QoreTypeEpochHold& operator=(const QoreTypeEpochHold&) = delete;

    DLLLOCAL ~QoreTypeEpochHold() {
        release();
    }

    //! Records the epoch of the current thread (the current epoch if it runs no Qore code)
    DLLLOCAL void arm();

    //! Releases the hold
    DLLLOCAL void release();

    //! Releases the hold of work that a child process created with fork() lost with the thread that ran it
    /** Called by a fork handler in the child (see QoreJIT::forkChild()): nothing else would ever release it there, and
        it would keep everything retired since its epoch from being freed in the child (qore#7549)
    */
    DLLLOCAL void abandonAfterFork() noexcept;

private:
    //! the hold's key in the registry of holds, or 0
    uint64_t id = 0;
};

//! Returns the lowest epoch of the armed holds, or 0 if there is none (see QoreTypeEpochHold)
DLLLOCAL uint64_t qore_type_epoch_hold_min();

//! A concrete declaration of a generic hashdecl keeps the generic hashdecl, and the user declarations that own its type
//! arguments and the types of its own members, or that those types are built on
/** They are retired, not freed, while it lives, as its type checks compare them; released with
    qore_type_owner_release_kept().  A declaration that a mortal derived type among the types is freed with is kept as
    well.  A builtin generic hashdecl is not kept until it is marked as owned by a Program
    (qore_type_owner_take_runtime_refs()).  Called before the declaration is published; an exception (from an
    allocation) leaves what was kept, which is released when the declaration is freed
*/
DLLLOCAL void qore_type_owner_keep_names(QoreTypeOwner* keeper, const std::vector<const QoreTypeInfo*>& types,
    QoreTypeOwner* generic);
//! Returns true if one of the types names a user declaration; \a deletable is set to true if one of those can be freed
//! before library cleanup
/** The concrete declaration that a builtin generic hashdecl has for such type arguments belongs to the declaration
    lifetime system, as what it names does
*/
DLLLOCAL bool qore_types_name_user_decl(const std::vector<const QoreTypeInfo*>& types, bool& deletable);
//! A concrete declaration that no cache holds anymore is retired, not freed, when its last reference is released
/** It stays valid for every thread that got it from the cache of the generic hashdecl or made it.  Returns false if the
    declaration is not retired when it is released: a system declaration, and any at library cleanup
*/
DLLLOCAL bool qore_type_owner_set_retire_always(QoreTypeOwner* owner);
//! Releases what qore_type_owner_keep_names() kept
DLLLOCAL void qore_type_owner_release_kept(QoreTypeOwner* keeper);

#endif
