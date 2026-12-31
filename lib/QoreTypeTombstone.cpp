/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreTypeTombstone.cpp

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

// The tombstones of retired declarations (issue #6419; see design/derived-type-retirement.md)
//
// A derived type that outlives a declaration that it names (list<Foo> held by a value after Foo's Program was deleted)
// is repointed to the declaration's tombstone, so that the declaration can be freed.  A tombstone is an empty,
// immortal declaration of the same kind that is equal to the declaration as the type checks compare declarations:
//
// - a class: the same name and signature hash (qore_class_private::equal()), with the tombstones of its base classes
//   (so the type checks that walk its hierarchy find the same classes) and of its type parameters' bounds and
//   defaults;
// - a hashdecl: the same name and members, with the tombstones of their types (typed_hash_decl_private::equal()),
//   its parent's tombstone and its type parameters; a concrete declaration of a generic hashdecl is that of the
//   generic hashdecl's tombstone with the tombstones of its type arguments;
// - an enum: the same name, base type and members (qore_enum_decl_private::parseEqual()).
//
// The tombstones are interned by a fingerprint of these properties, so that a Program created and deleted repeatedly
// from the same source adds no tombstone after its first deletion.  The recursion ends at builtin (system)
// declarations and builtin types; a tombstone never points to a user declaration, so it keeps nothing alive.

#include <qore/Qore.h>

#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/QoreTypeInfo.h"
#include "qore/intern/QoreTypeOwner.h"
#include "qore/intern/qore_enum_decl_private.h"
#include "qore/intern/typed_hash_decl_private.h"
#include "qore/intern/QoreTypeDeclPin.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QorePendingClassIntern.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cinttypes>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

// (not in an anonymous namespace: QoreTombstoneBuilder is a friend of the declarations' private classes)
//! The interned tombstones, never freed before library cleanup
struct QoreTombstoneRegistry {
    std::mutex m;
    std::map<std::string, QoreClass*> classes;
    std::map<std::string, TypedHashDecl*> hashdecls;
    std::map<std::string, QoreEnumDecl*> enums;
    //! the tombstone declarations: classes, hashdecls (including concrete declarations of generic tombstones) and enums
    std::set<const void*> tombs;
    //! the fingerprints of groups of declarations that refer to each other, interned: a fingerprint names a declaration
    //! by the ID of its group and its place in it, so that its length does not grow with the paths by which it reaches
    //! a declaration
    std::map<std::string, size_t> fp_ids;
    //! the number of times that a declaration was written to a fingerprint
    size_t fp_written = 0;
    //! the fingerprints of the tombstones, by their private data: a type that a retired declaration was replaced in names
    //! the tombstone, which is fingerprinted as the declaration that it was made for.  The concrete declarations of
    //! generic tombstones are not in it: they are fingerprinted from their generic hashdecl and their type arguments
    std::map<const void*, std::string> refs;
    //! the retired declarations whose tombstones could not be made: they are kept until library cleanup
    //! (QoreTypeOwner::type_owner_unfreeable), and no other request is made for them, as each one leaves what it made
    std::set<const QoreTypeOwner*> refused;
    //! the tombstones of the type parameters of functions and methods: A, and *A with that A as its value type
    struct FunctionTypeParams {
        std::unique_ptr<const QoreTypeParameterTypeInfo> value;
        std::unique_ptr<const QoreTypeParameterTypeInfo> or_nothing;
    };
    //! by the name and the index of the type parameter; freed after the types that name them, see
    //! qore_free_type_param_tombstones()
    /** They belong to no function from the start and are not in the cache of the type parameter types, which finds a
        type by its owner: qore_get_signature_type_parameter_type(), from which each signature gets the types of its
        type parameters, never returns one of them
    */
    std::map<std::pair<std::string, size_t>, FunctionTypeParams> function_type_params;
    //! true once library cleanup has freed the tombstones
    bool freed = false;
    //! making a tombstone takes leaf locks only; a child of fork() gets the lock free (qore#7549)
    QoreForkStdMutex fork_handler{m, QFLR_TYPE_TOMBSTONES, "type_tombstones"};
};

static QoreTombstoneRegistry& tombstone_registry() {
    // not destroyed: declarations are released at static destruction too
    static QoreTombstoneRegistry* r = new QoreTombstoneRegistry;
    return *r;
}

// created during static initialization, so that its fork handler is not registered while another registered lock is
// held (see design/fork-handlers.md)
[[maybe_unused]] static QoreTombstoneRegistry& tombstone_registry_init = tombstone_registry();

//! the deepest nesting of declarations and types followed when a tombstone is made; deeper ones are not tombstoned
/** A declaration whose tombstone cannot be made is kept until library cleanup (QoreTypeOwner::type_owner_unfreeable),
    as before issue #6419.  A fingerprint that fails stops at once.  It is lower than the depth of the walks that find
    what a type names (QORE_TYPE_WALK_MAX_DEPTH in QoreTypeInfo.cpp) on purpose: those decide which declarations are
    kept, and this one only what is kept longer
*/
constexpr int QORE_TOMBSTONE_MAX_DEPTH = 64;

static void fp_ptr(std::string& fp, const void* p) {
    char buf[32];
    snprintf(buf, sizeof buf, "%p", p);
    fp += buf;
}

static void fp_str(std::string& fp, const std::string& s) {
    // the length makes the fingerprint unambiguous whatever the string contains
    fp += std::to_string(s.size());
    fp += ':';
    fp += s;
}

#ifdef DEBUG
//! the number of type parameters of classes and hashdecls whose declaration a request did not find
static std::atomic<int64_t> dbg_tombstone_type_param_misses{0};

int64_t qore_dbg_tombstone_type_param_misses() {
    return dbg_tombstone_type_param_misses.load(std::memory_order_relaxed);
}

//! the name of the declarations that qore_assert_tombstone_source() takes as freed; guarded by the registry lock
static std::string& dbg_tombstone_refused_source = *new std::string;

static const char* dbg_tombstone_source_name(const qore_class_private* p) {
    return p->name.c_str();
}

static const char* dbg_tombstone_source_name(const typed_hash_decl_private* p) {
    return p->getName();
}

static const char* dbg_tombstone_source_name(const qore_enum_decl_private* p) {
    return p->getName();
}

//! Returns true if \a p was not freed; the caller holds the registry lock
/** The name is read only once the declaration is known not to be freed
*/
template <typename T>
static bool qore_tombstone_source_is_live(const T* p) {
    return p && qore_type_owner_is_live(&p->type_owner)
        && (dbg_tombstone_refused_source.empty() || dbg_tombstone_refused_source != dbg_tombstone_source_name(p));
}

void qore_dbg_type_tombstone_refuse_source(const char* name) {
    std::lock_guard<std::mutex> lock(tombstone_registry().m);
    dbg_tombstone_refused_source = name;
}
#endif

//! Asserts in debug builds that a declaration that a tombstone is made from was not freed
/** A tombstone can be made long after the Program of the declaration was deleted: all that it is made from is kept by
    then (see type_owner_walk_names() and qore_type_owner_keep_names() in QoreTypeInfo.cpp)
*/
template <typename T>
static inline void qore_assert_tombstone_source(const T* p) {
    assert(qore_tombstone_source_is_live(p));
}

//! Returns true for the type parameter type of a function or method that was destroyed, or for the tombstone of one
/** Its name, its index and "or nothing" are all that is left of it: it accepts no value, nothing is substituted for it,
    and it has no bound.  So all Programs share one tombstone for those that agree in these.  One whose function exists
    is not tombstoned: the code of the function still finds it by its signature.  A type parameter of a class or
    hashdecl, which has a serial number, is always made from its declaration
*/
static bool qore_is_separated_function_type_param(const QoreTypeParameterTypeInfo* tpi) {
    return !tpi->getOwnerSerial() && tpi->isOrphaned() && !QoreTypeInfo::isMortal(tpi);
}

//! Makes the tombstones for one request; the caller holds the registry lock
/** A tombstone is registered before the tombstones that it refers to are made, so a declaration that refers back to
    one being made (a type parameter's bound naming its class, a hashdecl member naming its hashdecl) finds it
*/
class QoreTombstoneBuilder {
public:
    DLLLOCAL QoreTombstoneBuilder(QoreTombstoneRegistry& r) : r(r) {
    }

    //! On failure, also if an allocation failed, the tombstones registered by this request are unregistered (and
    //! leaked, as another one made by it can refer to them)
    DLLLOCAL ~QoreTombstoneBuilder() {
        if (done && !failed) {
            return;
        }
        for (const void* t : new_refs) {
            r.refs.erase(t);
        }
        for (QoreTypeOwner* o : cached) {
            o->type_owner_tombstone = nullptr;
        }
        for (const std::string& fp : new_classes) {
            r.classes.erase(fp);
        }
        for (const std::string& fp : new_hashdecls) {
            r.hashdecls.erase(fp);
        }
        for (const std::string& fp : new_enums) {
            r.enums.erase(fp);
        }
    }

    bool failed = false;

    //! Ends the request; returns true if it did not fail
    DLLLOCAL bool finish() {
        done = true;
        return !failed;
    }

    //! Ends the request made for a retired declaration, which is recorded if it failed; returns true if it did not
    DLLLOCAL bool finish(const QoreTypeOwner* owner) {
        if (failed) {
            r.refused.insert(owner);
        }
        return finish();
    }

    // fingerprints ---------------------------------------------------------------------------------------------------

    //! Appends the fingerprint of a type; \a user is set if it names a user declaration
    DLLLOCAL void fpType(std::string& fp, const QoreTypeInfo* ti, bool& user, int depth) {
        if (failed) {
            return;
        }
        if (!ti) {
            fp += '-';
            return;
        }
        if (depth > QORE_TOMBSTONE_MAX_DEPTH) {
            failed = true;
            return;
        }
        assert(qore_type_info_is_live(ti));
        size_t start = fp.size();
        bool u = false;
        fpTypeIntern(fp, ti, u, depth + 1);
        if (!u) {
            // a type parameter belongs to a declaration or to a function: its address would make each Program's
            // fingerprint another one
            assert(failed || !dynamic_cast<const QoreTypeParameterTypeInfo*>(ti));
            // a type that names no user declaration is never retired: its address identifies it
            fp.resize(start);
            fp += 'B';
            fp_ptr(fp, ti);
        } else {
            user = true;
        }
    }

    DLLLOCAL void fpClassRef(std::string& fp, const qore_class_private* p, int depth) {
        if (failed) {
            return;
        }
        qore_assert_tombstone_source(p);
        if (p->type_owner.type_owner_tombstone) {
            // the types that the class names can name tombstones by now: it is read no more
            p = qore_class_private::get(*static_cast<const QoreClass*>(p->type_owner.type_owner_tombstone));
        }
        if (p->type_owner.isTypeOwnerSystem()) {
            fpSystem(fp, p);
            return;
        }
        if (refOrMemo(fp, p)) {
            return;
        }
        if (depth > QORE_TOMBSTONE_MAX_DEPTH) {
            failed = true;
            return;
        }
        size_t memo_start = fp.size();
        size_t outer_min_ref = fpEnter({p, p->getInstanceSerial(), p, nullptr});
        fp += "C{";
        fp_str(fp, p->path);
        fp_str(fp, p->name);
        if (p->hash) {
            QoreString h;
            p->hash.toString(h);
            fp_str(fp, h.c_str());
        } else {
            fp += '0';
        }
        fp += p->raw_accepts_parameterized ? 'r' : '-';
        fp += p->raw_construction_defaults_to_auto ? 'a' : '-';
        fp += "|tp";
        for (size_t i = 0, e = p->type_params.size(); i < e; ++i) {
            const QoreGenericTypeParam& tp = p->type_params[i];
            fp += '(';
            fp_str(fp, tp.name);
            fp_str(fp, tp.bound_type);
            fp_str(fp, tp.default_type);
            bool u = false;
            fpType(fp, i < p->type_param_bound_types.size() ? p->type_param_bound_types[i] : nullptr, u, depth + 1);
            fpType(fp, i < p->type_param_default_types.size() ? p->type_param_default_types[i] : nullptr, u,
                depth + 1);
            fp += ')';
        }
        fp += "|b";
        if (p->scl) {
            BCSMList::View sv = p->scl->sml.view();
            for (BCNode* n : *p->scl) {
                // a parent class is kept alive by the list of the class's ancestors (BCSMList::append() references
                // it), not by the edge: a class whose hierarchy was not initialized (such as one that is circular or
                // inherits a class whose hierarchy is invalid) has edges to parent classes that its list does not
                // hold, and a parse rollback may have freed them already, so the edge is compared with the list
                // without reading the parent class (qore#7464): with the canonical class of each entry, which the
                // entry's reference keeps alive, as the edge holds the canonical class (BCNode::setClassPointer())
                // and an entry can be another QoreClass of the class (one imported into the Program, as the AOT
                // loader adds it with qore_class_private::addBaseClass())
                if (failed || !n->sclass
                    || std::none_of(sv.begin(), sv.end(),
                        [n](const class_virt_pair_t& i) {
                            return qore_class_private::get(*i.first)->cls == n->sclass;
                        })) {
                    failed = true;
                    break;
                }
                fp += '(';
                fp += std::to_string(static_cast<int>(n->access));
                fp += n->is_virtual ? 'v' : '-';
                fpClassRef(fp, qore_class_private::get(*n->sclass), depth + 1);
                bool u = false;
                fpType(fp, n->type_info, u, depth + 1);
                fp += ')';
            }
        }
        fp += '}';
        fpLeave(fp, p, memo_start, outer_min_ref);
    }

    DLLLOCAL void fpHashDeclRef(std::string& fp, const typed_hash_decl_private* p, int depth) {
        if (failed) {
            return;
        }
        qore_assert_tombstone_source(p);
        if (p->type_owner.type_owner_tombstone) {
            // as for a class
            p = typed_hash_decl_private::get(*static_cast<const TypedHashDecl*>(p->type_owner.type_owner_tombstone));
        }
        if (p->type_owner.isTypeOwnerSystem() && !(p->parameterized_base && isTombstone(p))) {
            fpSystem(fp, p);
            return;
        }
        if (refOrMemo(fp, p)) {
            return;
        }
        if (depth > QORE_TOMBSTONE_MAX_DEPTH) {
            failed = true;
            return;
        }
        size_t memo_start = fp.size();
        size_t outer_min_ref = fpEnter({p, p->getInstanceSerial(), nullptr, p});
        if (p->parameterized_base) {
            fp += "HP{";
            fpHashDeclRef(fp, typed_hash_decl_private::get(*p->parameterized_base), depth + 1);
            for (const QoreTypeInfo* arg : p->type_args) {
                fp += ',';
                bool u = false;
                fpType(fp, arg, u, depth + 1);
            }
            fp += '}';
            fpLeave(fp, p, memo_start, outer_min_ref);
            return;
        }
        fp += "H{";
        fp_str(fp, p->path);
        fp_str(fp, p->name);
        fp += "|tp";
        for (const QoreGenericTypeParam& tp : p->type_params) {
            fp += '(';
            fp_str(fp, tp.name);
            fp_str(fp, tp.bound_type);
            fp_str(fp, tp.default_type);
            fp += ')';
        }
        fp += "|p";
        if (p->parentHashDecl) {
            fpHashDeclRef(fp, typed_hash_decl_private::get(*p->parentHashDecl), depth + 1);
        }
        fp += "|m";
        for (auto& i : p->members.member_list) {
            fp += '(';
            fp_str(fp, i.first);
            if (i.second) {
                bool u = false;
                fpType(fp, i.second->getTypeInfo(), u, depth + 1);
                fpDefault(fp, i.second->exp);
            }
            fp += ')';
        }
        fp += '}';
        fpLeave(fp, p, memo_start, outer_min_ref);
    }

    DLLLOCAL void fpEnumRef(std::string& fp, const qore_enum_decl_private* p) {
        qore_assert_tombstone_source(p);
        if (p->type_owner.isTypeOwnerSystem()) {
            fpSystem(fp, p);
            return;
        }
        fp += "E{";
        fp_str(fp, p->getName());
        fp_str(fp, p->getPath());
        fp_ptr(fp, p->getBaseTypeInfo());
        for (const QoreEnumMember* m : p->getMembers()) {
            fp += '(';
            fp_str(fp, m->getName());
            if (!fpValue(fp, m->getValue())) {
                failed = true;
            }
            fp += ')';
        }
        fp += '}';
    }

    // tombstones -----------------------------------------------------------------------------------------------------

    //! Returns the tombstone of a type: the type itself if it names no user declaration and no tombstone
    /** A type of a Program whose pointer to a retired declaration was replaced by one to the tombstone is still an object
        of its own, and the concrete declarations of a generic hashdecl are told apart by the addresses of their type
        arguments: it is made from its parts too, which gives the one type that all Programs share

        A tombstone and the types that name it are kept until library cleanup, so the request fails for a type, at any
        depth, that is freed with a declaration.  A mortal type names a user declaration, so it has a tombstone of its
        own, also if each declaration that it names has been retired and what names them was replaced already (in a type
        that it is built on and that was made immortal alone, for example): it is made from its parts again.  A type of
        a declaration that is not retired never fails here, except a refused type (QoreTypeInfo::isRefused()): most
        have no tombstone, so the declaration is kept until library cleanup
    */
    DLLLOCAL const QoreTypeInfo* tombType(const QoreTypeInfo* ti, int depth) {
        const QoreTypeInfo* rv = tombTypeIntern(ti, depth);
        if (!failed && QoreTypeInfo::isMortal(rv)) {
            failed = true;
            return nullptr;
        }
        return rv;
    }

    DLLLOCAL QoreClass* tombClass(const QoreClass* qc, int depth);

    DLLLOCAL TypedHashDecl* tombHashDecl(const TypedHashDecl* hd, int depth);

    DLLLOCAL QoreEnumDecl* tombEnum(const QoreEnumDecl* ed);

private:
    QoreTombstoneRegistry& r;

    //! true once the request has ended without an exception
    bool done = false;

    //! the tombstones whose fingerprints this request recorded in r.refs
    std::vector<const void*> new_refs;

    //! Records the fingerprint that a tombstone was made for
    DLLLOCAL void addRef(const void* tp, const std::string& fp) {
        new_refs.push_back(tp);
        r.refs[tp] = fp;
    }

    DLLLOCAL bool isTombstone(const qore_class_private* p) const {
        return r.refs.count(p);
    }

    DLLLOCAL bool isTombstone(const qore_enum_decl_private* p) const {
        return r.refs.count(p);
    }

    DLLLOCAL bool isTombstone(const typed_hash_decl_private* p) const {
        // a concrete declaration can also be made for a member of another one, which does not register it
        return r.refs.count(p) || (p->parameterized_base && (r.tombs.count(p->thd)
            || r.refs.count(typed_hash_decl_private::get(*p->parameterized_base))));
    }

    //! Appends the fingerprint of a builtin declaration or of a tombstone
    /** A builtin declaration is identified by its address, which is the same for each Program; a tombstone by the
        fingerprint of the declaration that it was made for, so that the fingerprint of a declaration that names
        another one does not depend on which of them is retired first
    */
    DLLLOCAL void fpSystem(std::string& fp, const void* p) {
        auto i = r.refs.find(p);
        if (i != r.refs.end()) {
            fp += i->second;
            return;
        }
        fp += 'S';
        fp_ptr(fp, p);
    }

    //! the number of times that tombType() found a tombstone in a type
    size_t tombs_named = 0;

    //! Counts a declaration that a type names if it is a tombstone
    template <typename T>
    DLLLOCAL void noteNamed(const T* p) {
        tombs_named += isTombstone(p);
    }

    //! tombType() without the check of the result
    DLLLOCAL const QoreTypeInfo* tombTypeIntern(const QoreTypeInfo* ti, int depth);

    //! the declarations whose tombstones this request cached, cleared if it fails
    std::vector<QoreTypeOwner*> cached;

    DLLLOCAL void cache(QoreTypeOwner& o, const void* tomb) {
        // recorded first: if that fails, the declaration has no pointer that would not be cleared
        cached.push_back(&o);
        o.type_owner_tombstone = tomb;
    }

    // A fingerprint is made in a walk that writes each declaration once, where it is first reached, and then names it.
    // Declarations that refer to each other are a group, which is closed when the walk leaves the first one of the
    // group that it reached: nothing in the group refers to a declaration that was reached before and is not closed
    // (the strongly connected components of the declarations, as Tarjan's algorithm finds them).  A group is then
    // written again from the first one of its declarations by name, so that its text does not depend on the one by
    // which it was reached; a declaration is written at most twice

    //! A class or a hashdecl that was reached
    struct FpDecl {
        const void* p;
        //! its serial number, by which its type parameters are found
        uint64_t serial;
        const qore_class_private* cls;
        const typed_hash_decl_private* hd;

        //! Returns true if the group of the declaration can be written from it
        /** The concrete declaration of a generic hashdecl has the name of the generic one, and its type arguments can
            name the type parameters of the declaration that names it, which is then reached before it
        */
        DLLLOCAL bool canStart() const {
            return cls || !hd->parameterized_base;
        }

        //! Compares two declarations by kind, path and name
        DLLLOCAL int compare(const FpDecl& other) const {
            if (!cls != !other.cls) {
                return cls ? -1 : 1;
            }
            int rc = cls ? cls->path.compare(other.cls->path) : hd->path.compare(other.hd->path);
            return rc ? rc : (cls ? cls->name.compare(other.cls->name) : hd->name.compare(other.hd->name));
        }
    };

    //! the declarations that were reached and whose group is not closed, in the order in which they were reached
    std::vector<FpDecl> reached;
    //! the positions of the declarations in \c reached
    std::map<const void*, size_t> positions;
    //! the positions of the declarations in \c reached, by their serial numbers
    std::map<uint64_t, size_t> serials;
    //! the lowest position that the fingerprint being made refers to
    size_t min_ref = SIZE_MAX;
    //! the names of the declarations of closed groups, which are valid in any fingerprint
    std::map<const void*, std::string> memo;
    //! the closed groups that have more than one declaration
    std::vector<std::vector<FpDecl>> groups;
    //! the positions in \c groups of the groups of their declarations
    std::map<const void*, size_t> group_of;
    //! true while a group is written again from the first one of its declarations
    bool rewriting = false;

    //! Appends the fingerprint of a class or a hashdecl
    DLLLOCAL void fpDeclRef(std::string& fp, const FpDecl& d, int depth) {
        if (d.cls) {
            fpClassRef(fp, d.cls, depth);
        } else {
            fpHashDeclRef(fp, d.hd, depth);
        }
    }

    //! Appends the name of a declaration that was reached before; returns true if one was appended
    /** The name of a declaration whose group is not closed is the number of declarations that were reached after it and
        are not closed, so that the fingerprint of a group does not depend on what was reached before the group
    */
    DLLLOCAL bool refOrMemo(std::string& fp, const void* p) {
        if (fpReached(fp, p, "#")) {
            fp += ';';
            return true;
        }
        auto i = memo.find(p);
        if (i != memo.end()) {
            fp += i->second;
            return true;
        }
        return false;
    }

    //! Appends the given text and the name of a declaration whose group is not closed; returns false if it is not one
    DLLLOCAL bool fpReached(std::string& fp, const void* p, const char* kind) {
        auto i = positions.find(p);
        if (i == positions.end()) {
            return false;
        }
        fpNameReached(fp, i->second, kind);
        return true;
    }

    //! Appends the given text and the name of the declaration at the given position in \c reached
    DLLLOCAL void fpNameReached(std::string& fp, size_t pos, const char* kind) {
        fp += kind;
        fp += std::to_string(reached.size() - 1 - pos);
        min_ref = std::min(min_ref, pos);
    }

    //! Records that a declaration is reached; returns the state to give to fpLeave()
    DLLLOCAL size_t fpEnter(const FpDecl& d) {
        ++r.fp_written;
        positions[d.p] = reached.size();
        serials.emplace(d.serial, reached.size());
        reached.push_back(d);
        size_t outer_min_ref = min_ref;
        min_ref = SIZE_MAX;
        return outer_min_ref;
    }

    //! Closes the group of a declaration that was written, if it is the first one of its group
    /** The fingerprint of the group is replaced with its interned ID, and each declaration of the group is named by the
        ID and its place in the group, which together stand for all that can be reached from it
    */
    DLLLOCAL void fpLeave(std::string& fp, const void* p, size_t start, size_t outer_min_ref) {
        if (failed) {
            return;
        }
        size_t pos = positions[p];
        if (min_ref < pos) {
            // the declaration belongs to the group of one that was reached before
            min_ref = std::min(min_ref, outer_min_ref);
            return;
        }
        const FpDecl* first = rewriting ? nullptr : firstOfGroup(pos);
        if (first && first->p != p) {
            FpDecl d = *first;
            fpForget(pos);
            fp.resize(start);
            min_ref = SIZE_MAX;
            rewriting = true;
            // the text is the name of the first declaration; the names of all of them are recorded
            std::string text;
            fpDeclRef(text, d, 0);
            rewriting = false;
            if (failed) {
                return;
            }
            assert(memo.count(p));
        } else {
            auto i = r.fp_ids.emplace(fp.substr(start), r.fp_ids.size()).first;
            std::string id = "@" + std::to_string(i->second) + ".";
            for (size_t j = pos, e = reached.size(); j < e; ++j) {
                memo[reached[j].p] = id + std::to_string(j - pos) + ";";
            }
            if (reached.size() - pos > 1) {
                for (size_t j = pos, e = reached.size(); j < e; ++j) {
                    group_of[reached[j].p] = groups.size();
                }
                groups.emplace_back(reached.begin() + pos, reached.end());
            }
            fpForget(pos);
        }
        fp.resize(start);
        fp += memo[p];
        min_ref = outer_min_ref;
    }

    //! Returns the first declaration by name of the group that starts at the given position
    /** Returns nullptr if two of them have the same name: the group is then not written again, and its text depends on
        the declaration by which it was reached
    */
    DLLLOCAL const FpDecl* firstOfGroup(size_t pos) const {
        const FpDecl* rv = nullptr;
        bool unique = true;
        for (size_t i = pos, e = reached.size(); i < e; ++i) {
            if (!reached[i].canStart()) {
                continue;
            }
            int rc = rv ? reached[i].compare(*rv) : -1;
            if (rc < 0) {
                rv = &reached[i];
                unique = true;
            } else if (!rc) {
                unique = false;
            }
        }
        return unique ? rv : nullptr;
    }

    //! Removes the declarations from the given position on from those that were reached
    DLLLOCAL void fpForget(size_t pos) {
        for (size_t i = pos, e = reached.size(); i < e; ++i) {
            positions.erase(reached[i].p);
            auto s = serials.find(reached[i].serial);
            if (s != serials.end() && s->second == i) {
                serials.erase(s);
            }
        }
        reached.erase(reached.begin() + pos, reached.end());
    }

    //! Caches the tombstones of the other declarations of the group of \a p, whose tombstone was found by its name
    /** They were made by the request that made that one.  Once \a p is replaced by its tombstone, the others are not
        fingerprinted as a group with it anymore: each one would get another fingerprint, and so another tombstone.  The
        concrete declarations of generic hashdecls are found by their generic hashdecl and their type arguments
    */
    DLLLOCAL void cacheGroup(const void* p) {
        auto g = group_of.find(p);
        if (g == group_of.end()) {
            return;
        }
        for (const FpDecl& d : groups[g->second]) {
            if (d.p == p || !d.canStart() || building.count(d.p)) {
                continue;
            }
            const std::string& name = memo[d.p];
            if (d.cls) {
                auto i = r.classes.find(name);
                if (i != r.classes.end()) {
                    cache(const_cast<qore_class_private*>(d.cls)->type_owner, i->second);
                }
            } else {
                auto i = r.hashdecls.find(name);
                if (i != r.hashdecls.end()) {
                    cache(const_cast<typed_hash_decl_private*>(d.hd)->type_owner, i->second);
                }
            }
        }
    }

    //! the tombstones made by this request, by declaration
    std::map<const void*, void*> building;

    //! a declaration that this request makes a tombstone from: either \a qc or \a hd is set
    struct Source {
        uint64_t serial;
        const QoreClass* qc;
        const TypedHashDecl* hd;
    };
    //! the declarations that this request makes tombstones from, for the type parameters that they name
    std::vector<Source> sources;

    //! Returns the declaration that a type parameter belongs to; one with serial 0 if it is not found
    /** It is found by its serial number, also once the type parameter is orphaned (when its declaration is retired),
        among the declarations that this request reads and the ones that they keep: all of them are alive.  Only the
        pointer of a type parameter that is not orphaned is followed
    */
    DLLLOCAL Source findOwner(const QoreTypeParameterTypeInfo* tpi) const;
    std::vector<std::string> new_classes, new_hashdecls, new_enums;

    DLLLOCAL void fpTypeIntern(std::string& fp, const QoreTypeInfo* ti, bool& user, int depth);

    //! Appends a value of a member default or an enum member; returns false if it cannot be fingerprinted
    DLLLOCAL static bool fpValue(std::string& fp, const QoreValue& v) {
        switch (v.getType()) {
            case NT_NOTHING:
                fp += 'n';
                return true;
            case NT_INT:
                fp += 'i';
                fp += std::to_string(v.getAsBigInt());
                return true;
            case NT_BOOLEAN:
                fp += v.getAsBool() ? 'T' : 'F';
                return true;
            case NT_FLOAT: {
                char buf[64];
                snprintf(buf, sizeof buf, "f%a", v.getAsFloat());
                fp += buf;
                return true;
            }
            case NT_STRING: {
                // also a short string held in the value itself
                QoreStringValueHelper str(v);
                fp += 's';
                fp_ptr(fp, str->getEncoding());
                fp_str(fp, std::string(str->c_str(), str->size()));
                return true;
            }
            default:
                break;
        }
        return false;
    }

    //! A member default that is not a simple value is not copied to the tombstone
    DLLLOCAL static void fpDefault(std::string& fp, const QoreValue& v) {
        fp += '=';
        if (!fpValue(fp, v)) {
            fp += '?';
        }
    }

    DLLLOCAL static QoreValue tombDefault(const QoreValue& v) {
        std::string tmp;
        return fpValue(tmp, v) ? v.refSelf() : QoreValue();
    }

    //! Returns the tombstone of a type parameter type of a declaration being made
    DLLLOCAL const QoreTypeInfo* tombTypeParam(const QoreTypeParameterTypeInfo* tpi, int depth);
};

//! Returns true if a type names a user declaration in its specs, for the kinds of types that are not handled
//! explicitly (see QoreTombstoneBuilder::tombType())
static bool qore_type_names_user_decl(const QoreTypeInfo* ti, int depth) {
    if (!ti || depth > QORE_TOMBSTONE_MAX_DEPTH) {
        return depth > QORE_TOMBSTONE_MAX_DEPTH;
    }
    for (const QoreAcceptSpec& as : ti->getAcceptSpecs()) {
        const QoreTypeSpec& spec = as.spec;
        if (const QoreClass* qc = spec.getClass()) {
            if (!qore_class_private::get(*qc)->type_owner.isTypeOwnerSystem()) {
                return true;
            }
        } else if (const TypedHashDecl* hd = spec.getHashDecl()) {
            if (!typed_hash_decl_private::get(*hd)->isTypeOwnerSystem()) {
                return true;
            }
        } else if (const QoreEnumDecl* ed = spec.getEnum()) {
            if (!qore_enum_decl_private::get(*ed)->isTypeOwnerSystem()) {
                return true;
            }
        } else if (spec.getParameterizedClassTypeInfo() || spec.getTypeParameterTypeInfo()
                || spec.getWildcardTypeInfo()) {
            return true;
        } else if (const QoreTypeInfo* elem = spec.getElementType()) {
            if (elem != ti && qore_type_names_user_decl(elem, depth + 1)) {
                return true;
            }
        } else if (const QoreTypeInfo* ref = spec.getComplexReference()) {
            if (ref != ti && qore_type_names_user_decl(ref, depth + 1)) {
                return true;
            }
        }
    }
    return false;
}

void QoreTombstoneBuilder::fpTypeIntern(std::string& fp, const QoreTypeInfo* ti, bool& user, int depth) {
    // declarations' own types
    if (dynamic_cast<const QoreClassTypeInfo*>(ti)) {
        const QoreClass* qc = ti->getAcceptSpecs()[0].spec.getClass();
        const qore_class_private* p = qc ? qore_class_private::get(*qc) : nullptr;
        if (!p) {
            return;
        }
        if (p->type_owner.isTypeOwnerSystem() && !isTombstone(p)) {
            // the type of a Program's pending class would have another address in each Program: such a class is bound
            // only to a class of the Program (QorePendingClass::bind())
            assert(!static_cast<const QoreClassTypeInfo*>(ti)->getPendingPlaceholder());
            return;
        }
        user = true;
        fp += dynamic_cast<const QoreClassOrNothingTypeInfo*>(ti) ? "c*" : "c";
        fpClassRef(fp, p, depth);
        return;
    }
    if (dynamic_cast<const QoreHashDeclTypeInfo*>(ti)) {
        const TypedHashDecl* hd = ti->getAcceptSpecs()[0].spec.getHashDecl();
        const typed_hash_decl_private* p = hd ? typed_hash_decl_private::get(*hd) : nullptr;
        if (!p || (p->type_owner.isTypeOwnerSystem() && !isTombstone(p))) {
            return;
        }
        user = true;
        fp += dynamic_cast<const QoreHashDeclOrNothingTypeInfo*>(ti) ? "h*" : "h";
        fpHashDeclRef(fp, p, depth);
        return;
    }
    if (dynamic_cast<const QoreEnumTypeInfo*>(ti)) {
        const QoreEnumDecl* ed = ti->getAcceptSpecs()[0].spec.getEnum();
        const qore_enum_decl_private* p = ed ? qore_enum_decl_private::get(*ed) : nullptr;
        if (!p || (p->type_owner.isTypeOwnerSystem() && !isTombstone(p))) {
            return;
        }
        user = true;
        fp += dynamic_cast<const QoreEnumOrNothingTypeInfo*>(ti) ? "e*" : "e";
        fpEnumRef(fp, p);
        return;
    }
    // derived types
    if (const QoreParameterizedClassTypeInfo* pti = dynamic_cast<const QoreParameterizedClassTypeInfo*>(ti)) {
        const qore_class_private* p = qore_class_private::get(*pti->getBaseClass());
        fp += pti->isOrNothing() ? "P*" : "P";
        if (!p->type_owner.isTypeOwnerSystem() || isTombstone(p)) {
            user = true;
        }
        fpClassRef(fp, p, depth);
        for (const QoreTypeInfo* arg : pti->getTypeArgs()) {
            fp += ',';
            fpType(fp, arg, user, depth);
        }
        return;
    }
    if (const QoreTypeParameterTypeInfo* tpi = dynamic_cast<const QoreTypeParameterTypeInfo*>(ti)) {
        // found by its declaration's serial number, which it keeps when it is orphaned: the fingerprint is the same
        // before and after the declaration is retired.  The type parameter of a function or method, whose number is
        // 0, is identified by all that is left of it once the function is destroyed, and is not tombstoned before
        if (qore_is_separated_function_type_param(tpi)) {
            user = true;
            fp += tpi->isOrNothing() ? "A*" : "A";
            fp_str(fp, tpi->getParameterName());
            fp += '.';
            fp += std::to_string(tpi->getIndex());
            return;
        }
        // named as any other reference to its declaration
        uint64_t owner = tpi->getOwnerSerial();
        auto i = serials.find(owner);
        if (owner && i != serials.end()) {
            user = true;
            fpNameReached(fp, i->second, tpi->isOrNothing() ? "T*" : "T");
            fp += '.';
            fp += std::to_string(tpi->getIndex());
            return;
        }
        // the type parameter of a declaration that is not being fingerprinted
#ifdef DEBUG
        if (owner) {
            dbg_tombstone_type_param_misses.fetch_add(1, std::memory_order_relaxed);
        }
#endif
        failed = true;
        return;
    }
    if (const QoreWildcardTypeInfo* wti = dynamic_cast<const QoreWildcardTypeInfo*>(ti)) {
        fp += 'W';
        fp += std::to_string(static_cast<int>(wti->getKind()));
        fpType(fp, wti->getBound(), user, depth);
        return;
    }
    if (const QoreUnionTypeInfo* uti = dynamic_cast<const QoreUnionTypeInfo*>(ti)) {
        fp += uti->isOrNothing() ? "U*" : "U";
        for (const QoreTypeInfo* m : uti->getMemberTypes()) {
            fp += ',';
            fpType(fp, m, user, depth);
        }
        return;
    }
    if (const QoreComplexCodeTypeInfo* cti = dynamic_cast<const QoreComplexCodeTypeInfo*>(ti)) {
        fp += cti->isOrNothing() ? "F*" : "F";
        fp += cti->hasVarArgs() ? 'v' : '-';
        fpType(fp, cti->getReturnType(), user, depth);
        for (const QoreTypeInfo* p : cti->getParamTypes()) {
            fp += ',';
            fpType(fp, p, user, depth);
        }
        return;
    }
    const QoreTypeSpec& spec = ti->getAcceptSpecs()[0].spec;
    const char* kind = nullptr;
    const QoreTypeInfo* elem = nullptr;
    if (dynamic_cast<const QoreComplexSoftListTypeInfo*>(ti)) {
        kind = "SL";
        elem = spec.getComplexSoftList();
    } else if (dynamic_cast<const QoreComplexSoftListOrNothingTypeInfo*>(ti)) {
        kind = "SL*";
        elem = spec.getComplexSoftList();
    } else if (dynamic_cast<const QoreComplexListOrNothingTypeInfo*>(ti)) {
        kind = "L*";
        elem = spec.getComplexList();
    } else if (dynamic_cast<const QoreComplexListTypeInfo*>(ti)) {
        kind = "L";
        elem = spec.getComplexList();
    } else if (dynamic_cast<const QoreComplexHashOrNothingTypeInfo*>(ti)) {
        kind = "H*";
        elem = spec.getComplexHash();
    } else if (dynamic_cast<const QoreComplexHashTypeInfo*>(ti)) {
        kind = "H";
        elem = spec.getComplexHash();
    } else if (dynamic_cast<const QoreComplexReferenceOrNothingTypeInfo*>(ti)) {
        kind = "R*";
        elem = spec.getComplexReference();
    } else if (dynamic_cast<const QoreComplexReferenceTypeInfo*>(ti)) {
        kind = "R";
        elem = spec.getComplexReference();
    } else if (dynamic_cast<const QoreComplexHardReferenceTypeInfo*>(ti)) {
        kind = "HR";
        elem = spec.getComplexReference();
    }
    if (kind) {
        fp += kind;
        fpType(fp, elem, user, depth);
        return;
    }
    // any other type: one that names a user declaration is not tombstoned
    if (qore_type_names_user_decl(ti, 0)) {
        failed = true;
    }
}

QoreTombstoneBuilder::Source QoreTombstoneBuilder::findOwner(const QoreTypeParameterTypeInfo* tpi) const {
    uint64_t serial = tpi->getOwnerSerial();
    if (!serial) {
        return {0, nullptr, nullptr};
    }
    for (const Source& s : sources) {
        if (s.serial == serial) {
            return s;
        }
    }
    // a type parameter that is not orphaned leads to its declaration, which is not freed: a concrete declaration of a
    // generic hashdecl keeps the ones of its type arguments (qore_type_owner_keep_names()), the pointer is cleared when
    // the declaration is retired, before its epoch, and the caller published its own epoch before it read the pointer
    if (const QoreClass* qc = tpi->getOwnerClass()) {
        return {serial, qc, nullptr};
    }
    if (const TypedHashDecl* hd = tpi->getOwnerHashDecl()) {
        return {serial, nullptr, hd};
    }
    // a concrete declaration of a generic hashdecl keeps the declarations that its type arguments name
    // (qore_type_owner_keep_names())
    AutoLocker al(qore_complex_type_lock());
    for (const Source& s : sources) {
        if (!s.hd) {
            continue;
        }
        for (const QoreTypeOwner* o : typed_hash_decl_private::get(*s.hd)->type_owner.type_owner_keeps) {
            if (qore_get_type_identity_serial(o->getTypeOwnerType()) != serial) {
                continue;
            }
            if (auto co = dynamic_cast<const QoreTypeOwnerOf<qore_class_private>*>(o)) {
                return {serial, co->getOwner()->cls, nullptr};
            }
            if (auto ho = dynamic_cast<const QoreTypeOwnerOf<typed_hash_decl_private>*>(o)) {
                return {serial, nullptr, ho->getOwner()->thd};
            }
        }
    }
    return {0, nullptr, nullptr};
}

const QoreTypeInfo* QoreTombstoneBuilder::tombTypeParam(const QoreTypeParameterTypeInfo* tpi, int depth) {
    if (qore_is_separated_function_type_param(tpi)) {
        // the one type for all functions; for a tombstone, the same one again
        QoreTombstoneRegistry::FunctionTypeParams& t
            = r.function_type_params[{tpi->getParameterName(), tpi->getIndex()}];
        const char* name = tpi->getParameterName().c_str();
        if (!t.value) {
            t.value.reset(new QoreTypeParameterTypeInfo(tpi->getIndex(), name));
        }
        if (tpi->isOrNothing() && !t.or_nothing) {
            t.or_nothing.reset(new QoreTypeParameterTypeInfo(tpi->getIndex(), name, t.value.get()));
        }
        return tpi->isOrNothing() ? t.or_nothing.get() : t.value.get();
    }
    Source owner = findOwner(tpi);
    if (owner.qc) {
        noteNamed(qore_class_private::get(*owner.qc));
        QoreClass* t = tombClass(owner.qc, depth);
        return t ? qore_get_type_parameter_type(t, tpi->getIndex(), tpi->getParameterName().c_str(),
            tpi->isOrNothing()) : nullptr;
    }
    if (owner.hd) {
        noteNamed(typed_hash_decl_private::get(*owner.hd));
        TypedHashDecl* t = tombHashDecl(owner.hd, depth);
        return t ? qore_get_hashdecl_type_parameter_type(t, tpi->getIndex(), tpi->getParameterName().c_str(),
            tpi->isOrNothing()) : nullptr;
    }
#ifdef DEBUG
    if (tpi->getOwnerSerial()) {
        dbg_tombstone_type_param_misses.fetch_add(1, std::memory_order_relaxed);
    }
#endif
    // the request fails: a tombstone never names a type parameter of the declaration that it is made from
    return nullptr;
}

const QoreTypeInfo* QoreTombstoneBuilder::tombTypeIntern(const QoreTypeInfo* ti, int depth) {
    if (!ti || failed) {
        return ti;
    }
    if (depth > QORE_TOMBSTONE_MAX_DEPTH) {
        failed = true;
        return nullptr;
    }
    assert(qore_type_info_is_live(ti));
    ++depth;
    auto fail = [this]() -> const QoreTypeInfo* {
        failed = true;
        return nullptr;
    };
    if (const QoreClassTypeInfo* cti = dynamic_cast<const QoreClassTypeInfo*>(ti)) {
        const QoreClass* qc = ti->getAcceptSpecs()[0].spec.getClass();
        // the type of a Program-scoped pending class belongs to its placeholder, not to the class that its specs name:
        // it is replaced by the type of that class's tombstone (the class itself if it is a builtin one), or by the
        // tombstone of the placeholder if it is not bound (qore#7703)
        if (!qc) {
            return ti;
        }
        if (!cti->getPendingPlaceholder() && qore_class_private::get(*qc)->type_owner.isTypeOwnerSystem()) {
            noteNamed(qore_class_private::get(*qc));
            return ti;
        }
        QoreClass* t = tombClass(qc, depth);
        if (!t) {
            return fail();
        }
        return dynamic_cast<const QoreClassOrNothingTypeInfo*>(ti) ? t->getOrNothingTypeInfo() : t->getTypeInfo();
    }
    if (dynamic_cast<const QoreHashDeclTypeInfo*>(ti)) {
        const TypedHashDecl* hd = ti->getAcceptSpecs()[0].spec.getHashDecl();
        if (!hd) {
            // a refused type, whose accept spec has no declaration, is not given a tombstone.  A tombstone that named
            // it (a member of a hashdecl, or a default of a type parameter, that names a form of a generic hashdecl
            // that the loader of an AOT binary refused later, for example) could be used after its declaration is
            // freed: the request fails, so what it was made for is kept until library cleanup, with what it names
            const TypedHashDecl* rhd = ti->getNamingSpec().getHashDecl();
            return rhd && !typed_hash_decl_private::get(*rhd)->isTypeOwnerSystem() ? fail() : ti;
        }
        if (typed_hash_decl_private::get(*hd)->isTypeOwnerSystem()) {
            noteNamed(typed_hash_decl_private::get(*hd));
            return ti;
        }
        TypedHashDecl* t = tombHashDecl(hd, depth);
        if (!t) {
            return fail();
        }
        return dynamic_cast<const QoreHashDeclOrNothingTypeInfo*>(ti) ? t->getTypeInfo(true) : t->getTypeInfo();
    }
    if (dynamic_cast<const QoreEnumTypeInfo*>(ti)) {
        const QoreEnumDecl* ed = ti->getAcceptSpecs()[0].spec.getEnum();
        if (!ed) {
            return ti;
        }
        if (qore_enum_decl_private::get(*ed)->isTypeOwnerSystem()) {
            noteNamed(qore_enum_decl_private::get(*ed));
            return ti;
        }
        QoreEnumDecl* t = tombEnum(ed);
        if (!t) {
            return fail();
        }
        return t->getTypeInfo(dynamic_cast<const QoreEnumOrNothingTypeInfo*>(ti) != nullptr);
    }
    // a type built on others is made again if it names a tombstone already
    const size_t named = tombs_named;
    if (const QoreParameterizedClassTypeInfo* pti = dynamic_cast<const QoreParameterizedClassTypeInfo*>(ti)) {
        const QoreClass* base = pti->getBaseClass();
        noteNamed(qore_class_private::get(*base));
        const QoreClass* tbase = qore_class_private::get(*base)->type_owner.isTypeOwnerSystem()
            ? base : tombClass(base, depth);
        if (!tbase) {
            return fail();
        }
        bool changed = tbase != base;
        type_vec_t args;
        for (const QoreTypeInfo* arg : pti->getTypeArgs()) {
            const QoreTypeInfo* targ = tombType(arg, depth);
            if (failed) {
                return nullptr;
            }
            changed = changed || targ != arg;
            args.push_back(targ);
        }
        return changed || tombs_named != named
            ? qore_get_parameterized_class_type(tbase, args, pti->isOrNothing()) : ti;
    }
    if (const QoreTypeParameterTypeInfo* tpi = dynamic_cast<const QoreTypeParameterTypeInfo*>(ti)) {
        const QoreTypeInfo* rv = tombTypeParam(tpi, depth);
        return rv ? rv : fail();
    }
    if (const QoreWildcardTypeInfo* wti = dynamic_cast<const QoreWildcardTypeInfo*>(ti)) {
        const QoreTypeInfo* bound = wti->getBound();
        const QoreTypeInfo* tbound = tombType(bound, depth);
        if (failed) {
            return nullptr;
        }
        if (tbound == bound && tombs_named == named) {
            return ti;
        }
        switch (wti->getKind()) {
            case QoreWildcardKind::Extends:
                return qore_get_wildcard_extends_type(tbound);
            case QoreWildcardKind::Super:
                return qore_get_wildcard_super_type(tbound);
            default:
                return fail();
        }
    }
    if (const QoreUnionTypeInfo* uti = dynamic_cast<const QoreUnionTypeInfo*>(ti)) {
        bool changed = false;
        type_vec_t members;
        for (const QoreTypeInfo* m : uti->getMemberTypes()) {
            const QoreTypeInfo* tm = tombType(m, depth);
            if (failed) {
                return nullptr;
            }
            changed = changed || tm != m;
            members.push_back(tm);
        }
        if (!changed && tombs_named == named) {
            return ti;
        }
        const QoreTypeInfo* rv = qore_get_union_type(members, uti->isOrNothing());
        return rv ? rv : fail();
    }
    if (const QoreComplexCodeTypeInfo* cti = dynamic_cast<const QoreComplexCodeTypeInfo*>(ti)) {
        const QoreTypeInfo* ret = cti->getReturnType();
        const QoreTypeInfo* tret = tombType(ret, depth);
        if (failed) {
            return nullptr;
        }
        bool changed = tret != ret;
        type_vec_t params;
        for (const QoreTypeInfo* p : cti->getParamTypes()) {
            const QoreTypeInfo* tp = tombType(p, depth);
            if (failed) {
                return nullptr;
            }
            changed = changed || tp != p;
            params.push_back(tp);
        }
        return changed || tombs_named != named
            ? qore_get_complex_code_type(tret, params, cti->hasVarArgs(), cti->isOrNothing()) : ti;
    }
    const QoreTypeSpec& spec = ti->getAcceptSpecs()[0].spec;
    const QoreTypeInfo* (*make)(const QoreTypeInfo*) = nullptr;
    const QoreTypeInfo* elem = nullptr;
    if (dynamic_cast<const QoreComplexSoftListTypeInfo*>(ti)) {
        make = qore_get_complex_softlist_type;
        elem = spec.getComplexSoftList();
    } else if (dynamic_cast<const QoreComplexSoftListOrNothingTypeInfo*>(ti)) {
        make = qore_get_complex_softlist_or_nothing_type;
        elem = spec.getComplexSoftList();
    } else if (dynamic_cast<const QoreComplexListOrNothingTypeInfo*>(ti)) {
        make = qore_get_complex_list_or_nothing_type;
        elem = spec.getComplexList();
    } else if (dynamic_cast<const QoreComplexListTypeInfo*>(ti)) {
        make = qore_get_complex_list_type;
        elem = spec.getComplexList();
    } else if (dynamic_cast<const QoreComplexHashOrNothingTypeInfo*>(ti)) {
        make = qore_get_complex_hash_or_nothing_type;
        elem = spec.getComplexHash();
    } else if (dynamic_cast<const QoreComplexHashTypeInfo*>(ti)) {
        make = qore_get_complex_hash_type;
        elem = spec.getComplexHash();
    } else if (dynamic_cast<const QoreComplexReferenceOrNothingTypeInfo*>(ti)) {
        make = qore_get_complex_reference_or_nothing_type;
        elem = spec.getComplexReference();
    } else if (dynamic_cast<const QoreComplexReferenceTypeInfo*>(ti)) {
        make = qore_get_complex_reference_type;
        elem = spec.getComplexReference();
    } else if (dynamic_cast<const QoreComplexHardReferenceTypeInfo*>(ti)) {
        make = qore_get_complex_hard_reference_type;
        elem = spec.getComplexReference();
    }
    if (make) {
        const QoreTypeInfo* telem = tombType(elem, depth);
        if (failed) {
            return nullptr;
        }
        return telem == elem && tombs_named == named ? ti : make(telem);
    }
    if (qore_type_names_user_decl(ti, 0)) {
        return fail();
    }
    return ti;
}

QoreClass* QoreTombstoneBuilder::tombClass(const QoreClass* qc, int depth) {
    qore_class_private* p = qore_class_private::get(*const_cast<QoreClass*>(qc));
    qore_assert_tombstone_source(p);
    if (p->type_owner.isTypeOwnerSystem()) {
        return const_cast<QoreClass*>(qc);
    }
    if (p->type_owner.type_owner_tombstone) {
        return static_cast<QoreClass*>(const_cast<void*>(p->type_owner.type_owner_tombstone));
    }
    {
        auto i = building.find(p);
        if (i != building.end()) {
            return static_cast<QoreClass*>(i->second);
        }
    }
    if (failed || depth > QORE_TOMBSTONE_MAX_DEPTH) {
        failed = true;
        return nullptr;
    }
    sources.push_back({p->getInstanceSerial(), qc, nullptr});
    std::string fp;
    assert(reached.empty());
    fpClassRef(fp, p, 0);
    if (failed) {
        return nullptr;
    }
    {
        auto i = r.classes.find(fp);
        if (i != r.classes.end()) {
            cache(p->type_owner, i->second);
            cacheGroup(p);
            return i->second;
        }
    }
    // an empty class equal to this one (see the top of the file); builtin, so it is never retired
    QoreClass* t = new QoreClass(p->name.c_str(), p->path.c_str());
    qore_class_private* tp = qore_class_private::get(*t);
    tp->sys = true;
    // a tombstone belongs to no binary module (qore#7533)
    tp->not_module_decl = true;
    tp->committed = true;
    new_classes.push_back(fp);
    r.classes[fp] = t;
    r.tombs.insert(t);
    addRef(tp, fp);
    building[p] = t;

    tp->type_params = p->type_params;
    tp->raw_accepts_parameterized = p->raw_accepts_parameterized;
    tp->raw_construction_defaults_to_auto = p->raw_construction_defaults_to_auto;
    for (const QoreTypeInfo* b : p->type_param_bound_types) {
        tp->type_param_bound_types.push_back(tombType(b, depth + 1));
    }
    for (const QoreTypeInfo* d : p->type_param_default_types) {
        tp->type_param_default_types.push_back(tombType(d, depth + 1));
    }
    if (p->scl) {
        for (BCNode* n : *p->scl) {
            QoreClass* parent = n->sclass ? tombClass(n->sclass, depth + 1) : nullptr;
            if (!parent) {
                failed = true;
                return nullptr;
            }
            // as for a builtin class: the class holds its base classes (the tombstone of a user class is immortal)
            if (n->is_virtual) {
                t->addBuiltinVirtualBaseClass(parent);
            } else {
                t->addBuiltinBaseClass(parent);
            }
            BCNode* tn = tp->scl->back();
            tn->access = n->access;
            tn->type_info = tombType(n->type_info, depth + 1);
        }
        for (const QoreTypeInfo* vp : p->parameterized_vparents) {
            tp->parameterized_vparents.push_back(tombType(vp, depth + 1));
        }
    }
    if (failed) {
        return nullptr;
    }
    if (p->hash) {
        tp->hash = p->hash;
    }
    tp->initialized = true;
    tp->hierarchy_initialized = true;
    cache(p->type_owner, t);
    return t;
}

TypedHashDecl* QoreTombstoneBuilder::tombHashDecl(const TypedHashDecl* hd, int depth) {
    typed_hash_decl_private* p = typed_hash_decl_private::get(*const_cast<TypedHashDecl*>(hd));
    qore_assert_tombstone_source(p);
    if (p->type_owner.isTypeOwnerSystem()) {
        return const_cast<TypedHashDecl*>(hd);
    }
    if (p->type_owner.type_owner_tombstone) {
        return static_cast<TypedHashDecl*>(const_cast<void*>(p->type_owner.type_owner_tombstone));
    }
    {
        auto i = building.find(p);
        if (i != building.end()) {
            return static_cast<TypedHashDecl*>(i->second);
        }
    }
    if (failed || depth > QORE_TOMBSTONE_MAX_DEPTH) {
        failed = true;
        return nullptr;
    }
    sources.push_back({p->getInstanceSerial(), nullptr, hd});
    if (p->parameterized_base) {
        // the concrete declaration of the generic hashdecl's tombstone, which caches it
        TypedHashDecl* base = tombHashDecl(p->parameterized_base, depth + 1);
        if (!base) {
            failed = true;
            return nullptr;
        }
        type_vec_t args;
        for (const QoreTypeInfo* arg : p->type_args) {
            args.push_back(tombType(arg, depth + 1));
        }
        if (failed) {
            return nullptr;
        }
        const TypedHashDecl* rv = typed_hash_decl_private::get(*base)->getParameterizedHashDecl(args);
        if (!rv) {
            failed = true;
            return nullptr;
        }
        r.tombs.insert(rv);
        cache(p->type_owner, rv);
        return const_cast<TypedHashDecl*>(rv);
    }
    std::string fp;
    assert(reached.empty());
    fpHashDeclRef(fp, p, 0);
    if (failed) {
        return nullptr;
    }
    {
        auto i = r.hashdecls.find(fp);
        if (i != r.hashdecls.end()) {
            cache(p->type_owner, i->second);
            cacheGroup(p);
            return i->second;
        }
    }
    TypedHashDecl* t = new TypedHashDecl(p->name.c_str(), p->getPath());
    typed_hash_decl_private* tp = typed_hash_decl_private::get(*t);
    tp->sys = true;
    // a tombstone belongs to no binary module, nor do its concrete declarations, which copy the flag (qore#7533)
    tp->setNotModuleDecl();
    tp->parse_init_done = true;
    tp->type_params = p->type_params;
    new_hashdecls.push_back(fp);
    r.hashdecls[fp] = t;
    r.tombs.insert(t);
    addRef(tp, fp);
    building[p] = t;
    if (p->parentHashDecl) {
        TypedHashDecl* parent = tombHashDecl(p->parentHashDecl, depth + 1);
        if (!parent) {
            failed = true;
            return nullptr;
        }
        tp->setParentHashDecl(parent);
    }
    for (auto& i : p->members.member_list) {
        // fails for the refused type of a hashdecl of a Program: an instance of a generic declaration can have such
        // members, but its tombstone is made from that of the generic declaration (above), and any other hashdecl has
        // them only after the load of an AOT binary failed
        const QoreTypeInfo* mt = i.second ? tombType(i.second->getTypeInfo(), depth + 1) : nullptr;
        if (failed) {
            return nullptr;
        }
        tp->addMember(i.first, mt, i.second ? tombDefault(i.second->exp) : QoreValue());
    }
    cache(p->type_owner, t);
    return t;
}

QoreEnumDecl* QoreTombstoneBuilder::tombEnum(const QoreEnumDecl* ed) {
    qore_enum_decl_private* p = qore_enum_decl_private::get(*const_cast<QoreEnumDecl*>(ed));
    qore_assert_tombstone_source(p);
    if (p->type_owner.isTypeOwnerSystem()) {
        return const_cast<QoreEnumDecl*>(ed);
    }
    if (p->type_owner.type_owner_tombstone) {
        return static_cast<QoreEnumDecl*>(const_cast<void*>(p->type_owner.type_owner_tombstone));
    }
    if (failed) {
        return nullptr;
    }
    std::string fp;
    fpEnumRef(fp, p);
    if (failed) {
        return nullptr;
    }
    auto i = r.enums.find(fp);
    if (i != r.enums.end()) {
        cache(p->type_owner, i->second);
        return i->second;
    }
    QoreEnumDecl* t = new QoreEnumDecl(p->getName(), p->getPath(), p->getBaseTypeInfo());
    qore_enum_decl_private* tp = qore_enum_decl_private::get(*t);
    tp->sys = true;
    // a tombstone belongs to no binary module (qore#7533)
    tp->setNotModuleDecl();
    tp->parse_init_done = true;
    for (const QoreEnumMember* m : p->getMembers()) {
        t->addMember(m->getName(), m->getValue().refSelf());
    }
    new_enums.push_back(fp);
    r.enums[fp] = t;
    r.tombs.insert(t);
    addRef(tp, fp);
    cache(p->type_owner, t);
    return t;
}
const QoreClass* qore_class_tombstone(const QoreClass* qc) {
    QoreTombstoneRegistry& r = tombstone_registry();
    std::lock_guard<std::mutex> lock(r.m);
    const QoreTypeOwner* owner = &qore_class_private::get(*qc)->type_owner;
    if (r.freed || r.refused.count(owner)) {
        return nullptr;
    }
    QoreTombstoneBuilder b(r);
    QoreClass* rv = b.tombClass(qc, 0);
    return b.finish(owner) ? rv : nullptr;
}

const TypedHashDecl* qore_hashdecl_tombstone(const TypedHashDecl* hd) {
    QoreTombstoneRegistry& r = tombstone_registry();
    std::lock_guard<std::mutex> lock(r.m);
    const QoreTypeOwner* owner = &typed_hash_decl_private::get(*hd)->type_owner;
    if (r.freed || r.refused.count(owner)) {
        return nullptr;
    }
    QoreTombstoneBuilder b(r);
    TypedHashDecl* rv = b.tombHashDecl(hd, 0);
    return b.finish(owner) ? rv : nullptr;
}

const QoreEnumDecl* qore_enum_tombstone(const QoreEnumDecl* ed) {
    QoreTombstoneRegistry& r = tombstone_registry();
    std::lock_guard<std::mutex> lock(r.m);
    const QoreTypeOwner* owner = &qore_enum_decl_private::get(*ed)->type_owner;
    if (r.freed || r.refused.count(owner)) {
        return nullptr;
    }
    QoreTombstoneBuilder b(r);
    QoreEnumDecl* rv = b.tombEnum(ed);
    return b.finish(owner) ? rv : nullptr;
}

const QoreTypeInfo* qore_type_tombstone(const QoreTypeInfo* ti, bool& ok, const QoreTypeOwner* owner) {
    QoreTombstoneRegistry& r = tombstone_registry();
    std::lock_guard<std::mutex> lock(r.m);
    if (r.freed || (owner && r.refused.count(owner))) {
        ok = false;
        return ti;
    }
    QoreTombstoneBuilder b(r);
    const QoreTypeInfo* rv = b.tombType(ti, 0);
    ok = owner ? b.finish(owner) : b.finish();
    return ok ? rv : ti;
}

#ifdef DEBUG
std::mutex* qore_type_tombstone_dbg_fork_lock() {
    return &tombstone_registry().m;
}
#endif

bool qore_is_type_tombstone(const void* decl) {
    QoreTombstoneRegistry& r = tombstone_registry();
    std::lock_guard<std::mutex> lock(r.m);
    return r.tombs.count(decl) > 0;
}

void qore_type_tombstone_counts(size_t& classes, size_t& hashdecls, size_t& enums, size_t& written) {
    QoreTombstoneRegistry& r = tombstone_registry();
    std::lock_guard<std::mutex> lock(r.m);
    classes = r.classes.size();
    hashdecls = r.hashdecls.size();
    enums = r.enums.size();
    written = r.fp_written;
}

void qore_free_type_tombstones() {
    std::map<std::string, QoreClass*> classes;
    std::map<std::string, TypedHashDecl*> hashdecls;
    std::map<std::string, QoreEnumDecl*> enums;
    {
        QoreTombstoneRegistry& r = tombstone_registry();
        std::lock_guard<std::mutex> lock(r.m);
        r.freed = true;
        classes.swap(r.classes);
        hashdecls.swap(r.hashdecls);
        enums.swap(r.enums);
        r.tombs.clear();
        r.refs.clear();
        r.refused.clear();
    }
    // the tombstones refer to each other only by references that their destruction releases (base classes, parent
    // hashdecls), or by pointers that are not read when they are freed
    for (auto& i : hashdecls) {
        typed_hash_decl_private::get(*i.second)->deref();
    }
    for (auto& i : enums) {
        qore_enum_decl_private::get(*i.second)->deref();
    }
    for (auto& i : classes) {
        qore_class_private::get(*i.second)->deref(true, true, true);
    }
}

#ifdef DEBUG
std::atomic<int64> qore_dbg_type_decl_pins{0};
#endif
void qore_free_type_param_tombstones() {
    std::map<std::pair<std::string, size_t>, QoreTombstoneRegistry::FunctionTypeParams> params;
    {
        QoreTombstoneRegistry& r = tombstone_registry();
        std::lock_guard<std::mutex> lock(r.m);
        // no request makes one again
        assert(r.freed);
        params.swap(r.function_type_params);
    }
}

bool qore_type_needs_decl_pin(const QoreTypeInfo* ti) {
    if (!ti) {
        return false;
    }
    // a mortal type is built on a declaration that can be freed, which its specs do not always lead to ("? super X")
    if (QoreTypeInfo::isMortal(ti)) {
        return true;
    }
    // on the path of every generic call (CodeEvaluationHelper::setTypeParamInstantiation()): classified with the
    // type's flag, not a dynamic_cast (issue #6126)
    if (ti->isComplexCode()) {
        const QoreComplexCodeTypeInfo* cti = static_cast<const QoreComplexCodeTypeInfo*>(ti);
        if (qore_type_needs_decl_pin(cti->getReturnType())) {
            return true;
        }
        for (const QoreTypeInfo* p : cti->getParamTypes()) {
            if (qore_type_needs_decl_pin(p)) {
                return true;
            }
        }
        return false;
    }
    return qore_type_names_user_decl(ti, 0);
}

bool qore_match_common_type_pinned(const QoreTypeInfo*& ctype, const QoreTypeInfo* ntype, QoreTypeDeclPin& pin) {
    const QoreTypeInfo* old = ctype;
    bool rv = QoreTypeInfo::matchCommonType(ctype, ntype);
    if (ctype != old) {
        pin.set(ctype);
    }
    return rv;
}

void qore_type_owner_make_tombstone(QoreTypeOwner* owner) {
    const QoreTypeInfo* ti = owner->getTypeOwnerType();
    if (!ti) {
        return;
    }
    bool ok;
    qore_type_tombstone(ti, ok);
}
