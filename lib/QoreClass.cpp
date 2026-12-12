/* -*- indent-tabs-mode: nil -*- */
/*
    QoreClass.cpp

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

#include "qore/intern/LexicalReflection.h"
#include <qore/Qore.h>
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QoreStatementTemps.h"
#include "qore/intern/QoreRuntimeDiagnostic.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/QoreDeferredRelease.h"
#include "qore/intern/QoreAOTBinary.h"
#include "qore/intern/qore_enum_decl_private.h"
#include "qore/intern/ConstantList.h"
#include "qore/intern/typed_hash_decl_private.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/ql_crypto.h"
#include "qore/intern/QoreObjectIntern.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreParseClass.h"
#include "qore/intern/RuntimeConfig.h"
#include "qore/intern/QoreLibIntern.h"
#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/QoreMiscMembersOps.h"
#include "qore/intern/FastRouteGuard.h"
#include "qore/intern/QC_SandboxSerializable.h"
#include "qore/intern/QoreSandboxProvenance.h"
#include "qore/intern/QorePendingClassIntern.h"

#include <algorithm>
#include <atomic>
#include <climits>
#include <memory>
#include <optional>
#include <set>
#include <vector>
#include <type_traits>
#include <unordered_set>

#include <cassert>
#include <cstring>

//! QORE_DISABLE_DIRECT_OBJECT_CALLS, read once when the library is loaded (testing only; see
//! qore_direct_object_calls_disabled())
static const bool qore_direct_object_calls_off = []() -> bool {
    QoreEnvironmentValue env_holder("QORE_DISABLE_DIRECT_OBJECT_CALLS");
    return env_holder.c_str() != nullptr;
}();

bool qore_direct_object_calls_disabled() {
    return qore_direct_object_calls_off;
}

namespace {
//! The stack of an iterative walk of a class hierarchy (issue #6047)
/** The first levels are kept in place, so that a walk of the common, shallow hierarchy does not allocate; deeper
    levels go to a vector.  A reference returned by back() is only valid until the next push().
*/
template <typename T>
class HierarchyWalkStack {
public:
    bool empty() const {
        return !count;
    }

    T& back() {
        assert(count);
        return count <= InPlace ? in_place[count - 1] : overflow[count - InPlace - 1];
    }

    void push(const T& v) {
        if (count < InPlace) {
            in_place[count] = v;
        } else {
            overflow.push_back(v);
        }
        ++count;
    }

    void pop() {
        assert(count);
        if (count > InPlace) {
            overflow.pop_back();
        }
        --count;
    }

private:
    //! the number of levels kept in place
    static constexpr size_t InPlace = 16;
    //! not initialized: T is trivially default-constructible, and each level is written when it is pushed
    T in_place[InPlace];
    std::vector<T> overflow;
    size_t count = 0;

    static_assert(std::is_trivially_default_constructible<T>::value, "the levels kept in place are not initialized");
};

//! A level of a walk of a class hierarchy: a list of base classes and the index of the next one
struct HierarchyWalkFrame {
    const BCList* list;
    size_t next;
    //! the most restrictive access of the edges of the path to the list (the walks of the inheritance lists of
    //! methods; qore#6498): Public (0) where a walk gives no value
    ClassAccess access;
};

//! The state of a class of the hierarchy when the access of the ancestors of a class is computed (qore#7410)
struct AncestorWalkClass {
    //! the number of the edges to the class that the topological pass has not followed yet
    size_t pending = 0;
    //! the least restrictive access of the paths to the class that have no private:internal edge; Inaccessible if
    //! there is none
    ClassAccess access = Inaccessible;
    //! the classes of the private:internal edges of the paths to the class that have one: the classes whose code can
    //! call its methods if \a access is Inaccessible
    owner_set_t owners;
    //! true if \a owners is the class's own set, made for it, which can be added to before the class is followed
    bool own_owners = false;
    //! true if the topological pass has followed the edges of the class
    bool done = false;

    //! adds the class of the given index, the class of a private:internal edge to the class
    void addOwner(const std::shared_ptr<InternalOwnerIndex>& index, size_t i) {
        makeOwn(index);
        owners->add(i);
    }

    //! adds the classes of the private:internal edges of the paths of a class with an edge to the class
    void addOwners(const std::shared_ptr<InternalOwnerIndex>& index, const owner_set_t& o) {
        if (!owners) {
            // shared until another path reaches the class
            owners = o;
            return;
        }
        if (owners == o) {
            return;
        }
        makeOwn(index);
        owners->add(*o);
    }

private:
    void makeOwn(const std::shared_ptr<InternalOwnerIndex>& index) {
        if (own_owners) {
            return;
        }
        owner_set_t o = make_owner_set(index);
        if (owners) {
            o->bits = owners->bits;
        }
        owners = o;
        own_owners = true;
    }
};

//! Computes the access of the ancestors of a class for the inheritance lists of its methods (qore#6488, qore#6498,
//! qore#7410)
/** The classes are listed in the order of a depth-first walk of the hierarchy in the order of the base classes, each
    once, at its first position (issue #6488).  The access of each is then computed exactly in a topological pass over
    the hierarchy: the least restrictive access of the paths to the class that have no private:internal edge
    (qore#6498), or, if there is none, the set of the classes of the private:internal edges of the paths that have one
    edge of the kind, whose code can call the methods; a path with two private:internal edges gives no access, as
    each edge is followed only from the code of its child class.  A class that one path reaches shares the set of the
    class before it; a class where paths merge gets the union of their sets, a bit set over an index of the classes of
    the private:internal edges.  The work is linear in the hierarchy apart from the unions, each of which takes one
    operation for each 64 classes of the index.

    @return true when owner sets from different paths were combined, so the table is worth retaining for siblings
*/
static bool compute_ancestor_access(const BCList* list, qore_class_private* root, AncestorAccessCache& cache) {
    assert(!cache.valid);
    assert(root->scl == list);

    typedef std::unordered_map<const qore_class_private*, AncestorWalkClass> class_map_t;
    class_map_t classes;
    classes[root].access = Public;
    // the classes in the order of the lists
    std::vector<qore_class_private*> order;

    // the depth-first walk: the order of the lists and the number of the edges to each class
    HierarchyWalkStack<HierarchyWalkFrame> stack;
    stack.push({list, 0, Public});
    while (!stack.empty()) {
        HierarchyWalkFrame& f = stack.back();
        if (f.next == f.list->size()) {
            stack.pop();
            continue;
        }
        const BCNode& n = *(*f.list)[f.next++];
        QoreClass* qc = n.sclass;
        // a class can be unresolved after a parse error
        if (!qc) {
            continue;
        }
        QORE_CLASS_HIERARCHY_WALK_STEP();
        qore_class_private* qcp = qore_class_private::get(*qc);
        std::pair<class_map_t::iterator, bool> i = classes.insert(class_map_t::value_type(qcp, AncestorWalkClass()));
        ++i.first->second.pending;
        if (!i.second) {
            continue;
        }
        order.push_back(qcp);
        if (qcp->scl) {
            stack.push({qcp->scl, 0, Public});
        }
    }

    // the topological pass: a class's edges are followed when all the edges to it have been; a class in a cycle
    // (which is rejected with an error) is not followed, which only removes access
    std::shared_ptr<InternalOwnerIndex> index = std::make_shared<InternalOwnerIndex>();
    std::vector<const qore_class_private*> ready;
    bool merged = false;
    ready.push_back(root);
    for (size_t ri = 0; ri < ready.size(); ++ri) {
        const qore_class_private* x = ready[ri];
        AncestorWalkClass& xs = classes.find(x)->second;
        assert(!xs.done);
        xs.done = true;
        if (!x->scl) {
            continue;
        }
        for (const auto& np : *x->scl) {
            const BCNode& n = *np;
            if (!n.sclass) {
                continue;
            }
            QORE_CLASS_HIERARCHY_WALK_STEP();
            class_map_t::iterator pi = classes.find(qore_class_private::get(*n.sclass));
            assert(pi != classes.end());
            AncestorWalkClass& ps = pi->second;
            if (n.access == Internal) {
                // only the code of the edge's child class follows it, on a path without another such edge
                if (xs.access < Internal) {
                    merged = merged || bool(ps.owners);
                    ps.addOwner(index, index->get(x));
                }
            } else if (xs.access < Internal) {
                ClassAccess a = xs.access < n.access ? n.access : xs.access;
                if (a < ps.access) {
                    ps.access = a;
                }
            } else if (xs.owners) {
                merged = merged || (ps.owners && !(ps.owners == xs.owners));
                ps.addOwners(index, xs.owners);
            }
            assert(ps.pending);
            if (!--ps.pending && !ps.done && pi->first != root) {
                ready.push_back(pi->first);
            }
        }
    }

    cache.entries.reserve(order.size());
    for (qore_class_private* qcp : order) {
        const AncestorWalkClass& c = classes.find(qcp)->second;
        if (c.access == Inaccessible && c.owners) {
            cache.entries.push_back({qcp, Internal, c.owners});
        } else {
            cache.entries.push_back({qcp, c.access, owner_set_t()});
        }
    }
    cache.valid = true;
    return merged;
}

//! Reuse the owner sets below a chain of ordinary inheritance edges (qore#7439).
/** An ordinary edge can raise the ordinary access to an ancestor, but an internal edge below it has the same
    owner.  Store one table at the first branch or internal edge so that a chain of single parents does not keep
    a full table at every level.  A direct internal edge makes the current class an owner and a branch must
    combine paths; both use the topological computation.
*/
static bool inherit_ancestor_access(const BCList* list, AncestorAccessCache& cache) {
    if (list->size() != 1 || list->front()->access >= Internal || !list->front()->sclass) {
        return false;
    }
    const BCNode* edge = list->front();
    auto* base = qore_class_private::get(*edge->sclass);
    if (!base->scl || !base->scl->has_internal_inheritance) {
        return false;
    }
    ClassAccess access = edge->access;
    const BCList* bases = base->scl;
    cache.entries.push_back({base, access, {}});
    while (bases->size() == 1 && bases->front()->access < Internal) {
        edge = bases->front();
        base = qore_class_private::get(*edge->sclass);
        access = std::max(access, edge->access);
        cache.entries.push_back({base, access, {}});
        bases = base->scl;
        assert(bases && bases->has_internal_inheritance);
    }
    // Once published the table lives as long as the base list, which outlives this walk.
    const AncestorAccessCache* shared = bases->descendant_access.load(std::memory_order_acquire);
    if (!shared) {
        auto table = std::make_unique<AncestorAccessCache>();
        if (!compute_ancestor_access(bases, base, *table)) {
            // Keeping a table without a merge at every internal edge in a chain would cost quadratic space.
            shared = table.get();
            cache.local_tail = std::move(table);
        } else if (bases->descendant_access.compare_exchange_strong(shared, table.get(),
                std::memory_order_acq_rel, std::memory_order_acquire)) {
            shared = table.release();
        }
    }
    cache.tail = shared;
    cache.tail_access = access;
    cache.valid = true;
    return true;
}

//! Builds the inheritance list of a method from the access of the ancestors of its class (qore#7410)
/** @param Parse true for the walks of a class being parsed: the list is built from scratch
    @param cache the access of the ancestors, computed once for the methods of the class, or nullptr
*/
template <bool Parse, typename Find>
static void walk_method_ancestors(const BCList* list, QoreMethod* m, AncestorAccessCache* cache, Find find) {
    AncestorAccessCache local;
    if (!cache) {
        cache = &local;
    }
    if (!cache->valid && !inherit_ancestor_access(list, *cache)) {
        compute_ancestor_access(list, qore_class_private::get(*const_cast<QoreClass*>(m->getClass())), *cache);
    }
    const char* name = m->getName();
    MethodFunctionBase* mf = qore_method_private::get(*m)->getFunction();
    auto add = [&](const AncestorAccessCache::Entry& e, ClassAccess access) {
        const QoreMethod* w = find(e.cls, name);
        if (w) {
            QoreFunction* af = qore_method_private::get(*w)->getFunction();
            if (Parse) {
                mf->addAncestor(af, access, e.owners);
            } else {
                mf->addNewAncestor(af, access, e.owners);
            }
        }
    };
    for (const auto& e : cache->entries) {
        add(e, e.access);
    }
    if (cache->tail) {
        for (const auto& e : cache->tail->entries) {
            add(e, std::max(cache->tail_access, e.access));
        }
    }
}

//! The classes visited by the walk of a lookup in a class hierarchy (qore#6522)
/** The first classes are kept in place, so that a walk of the common, small hierarchy does not allocate; a filter of
    one bit for each class recorded answers most checks of a class that was not visited without a search
*/
class HierarchyVisitedSet {
public:
    //! returns true if the class was not visited before, and records it
    bool insert(const qore_class_private* c) {
        uint64_t bit = filterBit(c);
        if (filter & bit) {
            size_t n = count < InPlace ? count : InPlace;
            for (size_t i = 0; i < n; ++i) {
                if (in_place[i] == c) {
                    return false;
                }
            }
            if (count > InPlace && overflow->count(c)) {
                return false;
            }
        }
        add(c, bit);
        return true;
    }

    //! records a class that is known not to have been visited
    void insertNew(const qore_class_private* c) {
        add(c, filterBit(c));
    }

private:
    //! the number of classes kept in place
    static constexpr size_t InPlace = 16;
    //! not initialized: only the first count entries are read
    const qore_class_private* in_place[InPlace];
    std::unique_ptr<std::unordered_set<const qore_class_private*>> overflow;
    size_t count = 0;
    //! a bit for each class recorded, from its address: a class whose bit is not set was not visited
    uint64_t filter = 0;

    //! the bit of a class in the filter: the class objects are larger than 64 bytes
    static uint64_t filterBit(const qore_class_private* c) {
        return uint64_t(1) << ((reinterpret_cast<uintptr_t>(c) >> 6) & 63);
    }

    void add(const qore_class_private* c, uint64_t bit) {
        filter |= bit;
        if (count < InPlace) {
            in_place[count++] = c;
            return;
        }
        if (!overflow) {
            overflow.reset(new std::unordered_set<const qore_class_private*>);
        }
        overflow->insert(c);
        ++count;
    }
};

//! what the walk of a lookup does with a class that it visits (qore#6522)
enum class LookupVisit {
    //! the class has no match: its base classes are searched
    Descend,
    //! the class has no match and its base classes are not searched
    Skip,
    //! the class has the match: the walk ends
    Found,
};

//! A level of the walk of a lookup: the parent class edges of the class \a parent
struct LookupWalkFrame {
    const BCList* list;
    size_t next;
    //! the class whose base classes these are, or nullptr for the list where the walk starts
    const qore_class_private* parent;
    //! the most restrictive access of the parent class edges from the list where the walk starts to this list
    ClassAccess access;
};

/*  The lookups of a class hierarchy (BCList::getClass(), BCList::runtimeFindCommittedMethod(), ...; qore#6522)

    A lookup searches the base classes of a class depth first, in the order in which they are declared, and stops at
    the first match.  It is a recursion over every path (BCList -> BCNode -> qore_class_private::*Intern() -> BCList),
    so that in a hierarchy with a diamond a lookup that found nothing reached a class once for each path to it, which
    is exponential in the depth of a chain of diamonds.  The recursion is kept for a hierarchy without a diamond
    (BCList::diamond_free), where it visits each class once; a hierarchy with a diamond, or one not known to have none,
    is searched by a walk (lookup_walk()) that searches each class once: the search of a class and its ancestors
    gives the same answer on every path that enters it (the access of an edge only decides whether the walk enters
    the class at its end, and the toplevel and allow_internal flags of the recursion apply to the first level only),
    so a class reached again had no match.  A class is recorded when the walk enters it, not when an edge that the
    lookup does not follow reaches it.

    The walk first follows the first base class of each class (lookup_first_path()), without a stack or a record of
    the classes: before the first miss, no class can be reached again.  After the first miss, the walk goes on in
    lookup_after_first_miss(): a small hierarchy is searched as the recursion does, with a bound on its steps, and
    otherwise lookup_full_after_first_miss() rebuilds the levels of that path and records the classes.

    A lookup is given by a visitor with:
    - bool cut(const BCNode& n, const qore_class_private* parent) const: true if the lookup does not follow the edge
      \a n from the class \a parent (nullptr: from the class where the lookup starts, with the flags of the call)
    - LookupVisit visit(const BCNode& n, qore_class_private& priv): the search of a class itself, which keeps the
      match
    - ClassAccess* access: if not nullptr, raised to the access of the path to the match, as the recursion does on
      its way back: the most restrictive access of the edges of the path or, if the class of the match is reached
      through several paths, that of the least restrictive of them (lookup_walk(); qore#6498)
    - static constexpr bool CheckValid: if true, the base classes of a class whose list is not valid are not searched
    - bool outsideCaller(const BCList& list) const (optional): true if the caller cannot use a match reached through a
      path that is not public: such a match is then searched for again through the public paths (lookup_walk();
      qore#6498)

    The walk gives the class of the match and the access of its path to the found() of the visitor
    (LookupWalkVisitor).
*/

//! follows the first base class of each class from \a list; returns true if a match was found (qore#6522)
/** @param depth set on a miss to the number of lists of the path followed
    @param entered set on a miss to true if the class where the path ends was entered
*/
template <typename V>
QORE_INTERN_ALWAYS_INLINE bool lookup_first_path(const BCList& list, V& v, size_t& depth, bool& entered) {
    const BCList* l = &list;
    const qore_class_private* parent = nullptr;
    ClassAccess path_access = Public;
    size_t d = 0;
    while (true) {
        ++d;
        if (l->empty()) {
            break;
        }
        const BCNode& n = *l->front();
        // sclass can be 0 if the class could not be found during parse initialization
        if (!n.sclass) {
            break;
        }
        QORE_CLASS_HIERARCHY_WALK_STEP();
        if (v.cut(n, parent)) {
            break;
        }
        qore_class_private* priv = qore_class_private::get(*n.sclass);
        ClassAccess access = path_access < n.access ? n.access : path_access;
        LookupVisit r = v.visit(n, *priv);
        if (r == LookupVisit::Found) {
            v.found(*priv, access);
            return true;
        }
        if (r == LookupVisit::Skip || !priv->scl || (V::CheckValid && !priv->scl->valid)) {
            depth = d;
            entered = true;
            return false;
        }
        parent = priv;
        path_access = access;
        l = priv->scl;
    }
    depth = d;
    entered = false;
    return false;
}

//! continues a lookup after the miss at the end of the path of lookup_first_path(), recording each class that it
//! enters, so that it enters each once; returns true if a match was found (qore#6522)
template <typename V>
QORE_INTERN_NOINLINE bool lookup_full_after_first_miss(const BCList& list, V& v, size_t depth, bool entered) {
    // nothing is left if each list of the path has one base class
    {
        const BCList* l = &list;
        size_t i = 0;
        while (l->size() <= 1) {
            if (++i == depth) {
                return false;
            }
            l = qore_class_private::get(*l->front()->sclass)->scl;
        }
    }

    HierarchyWalkStack<LookupWalkFrame> stack;
    HierarchyVisitedSet visited;
    // the levels of the path, each after its first base class, and the classes that the path entered
    {
        const BCList* l = &list;
        const qore_class_private* parent = nullptr;
        ClassAccess path_access = Public;
        for (size_t i = 0; i < depth; ++i) {
            stack.push({l, 1, parent, path_access});
            if (i + 1 < depth || entered) {
                const BCNode& n = *l->front();
                qore_class_private* priv = qore_class_private::get(*n.sclass);
                // the classes of a path are distinct
                visited.insertNew(priv);
                if (path_access < n.access) {
                    path_access = n.access;
                }
                parent = priv;
                l = priv->scl;
            }
        }
    }
    while (!stack.empty()) {
        LookupWalkFrame& f = stack.back();
        if (f.next >= f.list->size()) {
            stack.pop();
            continue;
        }
        const BCNode& n = *(*f.list)[f.next++];
        // sclass can be 0 if the class could not be found during parse initialization
        if (!n.sclass) {
            continue;
        }
        QORE_CLASS_HIERARCHY_WALK_STEP();
        if (v.cut(n, f.parent)) {
            continue;
        }
        qore_class_private* priv = qore_class_private::get(*n.sclass);
        if (!visited.insert(priv)) {
            continue;
        }
        ClassAccess access = f.access < n.access ? n.access : f.access;
        LookupVisit r = v.visit(n, *priv);
        if (r == LookupVisit::Found) {
            v.found(*priv, access);
            return true;
        }
        if (r == LookupVisit::Descend && priv->scl && (!V::CheckValid || priv->scl->valid)) {
            stack.push({priv->scl, 0, priv, access});
        }
    }
    return false;
}

//! the most levels of the first path, and the most steps, of the search of lookup_plain_after_first_miss()
static constexpr size_t LookupPlainMax = 64;

//! searches the base classes of \a l from \a start as the recursion does, without recording
//! the classes, with at most \a budget steps (qore#6522)
/** @return 1 if a match was found, 0 if none was found, -1 if the budget was spent first
*/
template <typename V>
int lookup_plain(const BCList& l, size_t start, const qore_class_private* parent, ClassAccess path_access, V& v,
        size_t& budget) {
    for (size_t i = start, e = l.size(); i < e; ++i) {
        const BCNode& n = *l[i];
        // sclass can be 0 if the class could not be found during parse initialization
        if (!n.sclass) {
            continue;
        }
        if (!budget) {
            return -1;
        }
        --budget;
        QORE_CLASS_HIERARCHY_WALK_STEP();
        if (v.cut(n, parent)) {
            continue;
        }
        qore_class_private* priv = qore_class_private::get(*n.sclass);
        ClassAccess access = path_access < n.access ? n.access : path_access;
        LookupVisit r = v.visit(n, *priv);
        if (r == LookupVisit::Found) {
            v.found(*priv, access);
            return 1;
        }
        if (r == LookupVisit::Descend && priv->scl && (!V::CheckValid || priv->scl->valid)) {
            int rc = lookup_plain(*priv->scl, 0, priv, access, v, budget);
            if (rc) {
                return rc;
            }
        }
    }
    return 0;
}

//! continues a lookup after the miss at the end of the path of lookup_first_path(); returns true if a match was
//! found (qore#6522)
/** A small hierarchy is searched as the recursion does, without recording the classes,
    with at most as many steps as the class where the lookup starts has ancestors (its sml), which is enough to visit
    each edge of a hierarchy without a diamond once; a lookup that needs more steps, or whose first path is longer
    than LookupPlainMax, is searched again by lookup_full_after_first_miss(), which records the classes (a class that
    the first search visited had no match, and the searches of a class have no effect that a second search changes)
*/
template <typename V>
QORE_INTERN_ALWAYS_INLINE bool lookup_after_first_miss(const BCList& list, V& v, size_t depth, bool entered) {
    // the common case: the first base class of the class where the lookup starts had no match
    if (depth == 1) {
        if (list.size() <= 1) {
            return false;
        }
        size_t budget = list.sml.size() + 1;
        if (budget > LookupPlainMax) {
            budget = LookupPlainMax;
        }
        int rc = lookup_plain(list, 1, nullptr, Public, v, budget);
        if (rc >= 0) {
            return rc;
        }
        return lookup_full_after_first_miss(list, v, depth, entered);
    }
    if (depth <= LookupPlainMax) {
        //! a level of the first path: its list, the class whose list it is, and the access of the path to it
        struct {
            const BCList* list;
            const qore_class_private* parent;
            ClassAccess access;
        } path[LookupPlainMax];
        const BCList* l = &list;
        const qore_class_private* parent = nullptr;
        ClassAccess path_access = Public;
        bool more = false;
        for (size_t i = 0; i < depth; ++i) {
            path[i] = {l, parent, path_access};
            if (l->size() > 1) {
                more = true;
            }
            if (i + 1 < depth) {
                const BCNode& n = *l->front();
                if (path_access < n.access) {
                    path_access = n.access;
                }
                parent = qore_class_private::get(*n.sclass);
                l = parent->scl;
            }
        }
        // nothing is left if each list of the path has one base class
        if (!more) {
            return false;
        }
        size_t budget = list.sml.size() + 1;
        if (budget > LookupPlainMax) {
            budget = LookupPlainMax;
        }
        // the levels of the path from the deepest one, each after its first base class
        size_t i = depth;
        while (i--) {
            int rc = lookup_plain(*path[i].list, 1, path[i].parent, path[i].access, v, budget);
            if (rc > 0) {
                return true;
            }
            if (rc < 0) {
                break;
            }
        }
        if (i == size_t(-1)) {
            return false;
        }
    }
    return lookup_full_after_first_miss(list, v, depth, entered);
}

//! the edge cut of the lookups that do not follow a private:internal edge below the first level (qore#6522)
/** As BCNode::getClass() and the others with a \a toplevel argument: the first level follows such an edge only
    if \a toplevel is true
*/
struct InternalEdgeCut {
    bool toplevel;

    bool cut(const BCNode& n, const qore_class_private* parent) const {
        return n.access >= Internal && (parent || !toplevel);
    }
};

//! the edge cut of the lookups with an \a allow_internal argument (qore#6522)
/** A private:internal edge is followed only from the class context itself (the first level: if \a allow_internal is
    true)
*/
struct InternalEdgeCutForContext {
    const qore_class_private* class_ctx;
    bool allow_internal;

    bool cut(const BCNode& n, const qore_class_private* parent) const {
        return n.access >= Internal && !(parent ? parent->isClassContext(class_ctx) : allow_internal);
    }
};

//! the edge cut of the parse-time method lookups (qore#6522)
/** Without a class context, no private edge is followed
*/
struct ParseMethodEdgeCut {
    const qore_class_private* class_ctx;
    bool allow_internal;

    bool cut(const BCNode& n, const qore_class_private* parent) const {
        return n.access > Public && (!class_ctx
            || (n.access == Internal && !(parent ? parent->isClassContext(class_ctx) : allow_internal)));
    }
};

//! the edge cut of the lookups that follow every edge (qore#6522)
struct NoEdgeCut {
    bool cut(const BCNode& n, const qore_class_private* parent) const {
        return false;
    }
};
}


// global class ID sequence
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<Sequence> classIDSeq_storage(1);
DLLLOCAL Sequence& classIDSeq = classIDSeq_storage.value;
// class IDs can be allocated in a child process created with fork() (see QoreForkHandlers.h)
static QoreNeverDestroyed<QoreForkThreadLock> class_id_fork_handler(classIDSeq, QFLR_LEAF, "class_ids");

uint64_t qore_class_next_allocation_id() {
    static std::atomic<uint64_t> seq{0};
    return seq.fetch_add(1, std::memory_order_relaxed) + 1;
}

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreClassDataLock[QoreClassDataLockCount]> qore_class_data_locks_storage;
QoreClassDataLock (&qore_class_data_locks)[QoreClassDataLockCount] = qore_class_data_locks_storage.value;

namespace {
//! the fork handler of the class data locks, which are never held together (see QoreForkHandlers.h)
/** Every construction of an object through a copied QoreClass handle (refClass()) takes one, so a child created with
    fork() while another thread held one could not construct an object of the class (qore#6732).  They are taken
    with the complex types lock held (QoreTypeDeclRefs::addMortalDecls() refers to classes under it), so they are
    acquired after it, at their own rank (qore#7812)
*/
class ClassDataLocksForkHandler : public QoreForkHandler {
public:
    ClassDataLocksForkHandler() : QoreForkHandler(QFLR_CLASS_DATA, "class_data_locks") {
    }

    void prepare() noexcept override {
        if (QFLM_STRIPED == QFLM_ACQUIRE) {
            for (QoreClassDataLock& l : qore_class_data_locks) {
                l.m.lock();
            }
        }
    }

    void parent() noexcept override {
        if (QFLM_STRIPED == QFLM_ACQUIRE) {
            for (size_t i = QoreClassDataLockCount; i; --i) {
                qore_class_data_locks[i - 1].m.unlock();
            }
        }
    }

    void child() noexcept override {
        for (QoreClassDataLock& l : qore_class_data_locks) {
            new (&l.m) std::mutex();
        }
    }
};

// never destroyed, like the locks that it handles (qore#8458)
QoreNeverDestroyed<ClassDataLocksForkHandler> class_data_locks_fork_handler;
}

static std::atomic<uint64_t> qore_method_dispatch_epoch{1};

uint64_t qore_get_method_dispatch_epoch() {
    return qore_method_dispatch_epoch.load(std::memory_order_acquire);
}

void qore_bump_method_dispatch_epoch() {
    qore_method_dispatch_epoch.fetch_add(1, std::memory_order_release);
}

const std::atomic<uint64_t>* qore_get_method_dispatch_epoch_addr() {
    return &qore_method_dispatch_epoch;
}

// starts at 1 so that 0 never identifies a class
static std::atomic<uint64_t> qore_class_instance_serial_seq{1};

uint64_t qore_get_next_class_instance_serial() {
    // only uniqueness is needed: the serial is published with the class pointer it identifies
    return qore_class_instance_serial_seq.fetch_add(1, std::memory_order_relaxed);
}

AbstractQoreClassUserData::~AbstractQoreClassUserData() {
}

//! returns nullptr if \a pgm is still inside its own constructor
/** A Program publishes QoreProgram::priv and creates its namespace tree from
    qore_program_private_base's constructor, before any member of qore_program_private exists, so
    code running from there can reach it: qore_program_private_base::setParent() runs the
    external-data copy hook of every module attached to the parent, and such a hook may execute Qore
    code - the python module's does, creating and discarding an object whose class has a destructor.

    Switching the thread into that Program would attach to it, and attaching increments
    qore_program_private::debug_program_counter, which is raw memory until the derived constructor
    runs.  Returning nullptr leaves the method in the caller's context, which is always a fully
    constructed Program.
*/
#ifdef DEBUG
//! calls the test hook of the readers of the namespace of a class (qore#8155); see qore_dbg_set_class_ns_hook()
DLLLOCAL void qore_class_ns_test_hook(const QoreClass* cls, int point);
#endif

static QoreProgram* qore_check_pgm_context(QoreProgram* pgm) {
    return (pgm && qore_program_private::isConstructed(*pgm)) ? pgm : nullptr;
}

#ifdef DEBUG
std::atomic<qore_class_private::dbg_source_program_taken_t> qore_class_private::dbg_source_program_taken{nullptr};
DLLLOCAL std::atomic<bool> qore_dbg_keep_pending_entry{false};
std::atomic<qore_class_private::dbg_class_release_t> qore_class_private::dbg_class_release{nullptr};
// makes the next call that the IR interpreter would run inline decline before it enters the method's Program, as when
// the method's native code appears meanwhile (see dbg_decline_next_ir_inline_method_call(), qore#8395)
DLLLOCAL std::atomic<bool> qore_dbg_ir_inline_method_decline{false};
#endif

//! Returns the Program that a method of the class runs in; \a holder keeps the source Program for the call
/** The holder must be declared before the CodeEvaluationHelper that enters the Program; see QoreSourceProgramHolder
*/
bool qore_class_private::ownedByProgram(const QoreProgram* pgm) const {
    if (ns_copy) {
        return false;
    }
    // as qore_get_method_pgm_context(): the source Program, or else the Program of the class's namespace
    const QoreProgram* owner = spgm.load();
    if (!owner) {
        // the namespace is not dereferenced: it can be destroyed in another thread (qore#8155)
        owner = getNamespaceProgram();
    }
    return owner == pgm;
}

bool qore_class_private::nsProgramDiffers(const QoreProgram* cur) const {
    // the Program that owns the namespace, read without dereferencing the namespace, which can be destroyed in
    // another thread meanwhile (qore#8155)
    const QoreProgram* nspgm = getNamespaceProgram();
    return nspgm && nspgm != cur;
}

QoreProgram* qore_get_method_pgm_context(const QoreClass& cls, QoreSourceProgramHolder& holder,
        QoreProgram* explicit_pgm) {
    const qore_class_private* c = qore_class_private::get(cls);
    if (!c) {
        return qore_check_pgm_context(explicit_pgm);
    }
    holder.set(c);
    QoreProgram* spgm = holder.get();
    if (spgm) {
        return qore_check_pgm_context(spgm);
    }
    // the Program that defines the class is being deleted in another thread: the code of the class cannot run, as
    // when the call enters a Program whose teardown has started
    if (holder.sourceDeleted()) {
        if (ExceptionSink* xsink = holder.getExceptionSink()) {
            xsink->raiseException("PROGRAM-ERROR", "the Program accessed has already been deleted and therefore "
                "cannot be accessed at runtime");
        }
        return nullptr;
    }
    if (explicit_pgm) {
        return qore_check_pgm_context(explicit_pgm);
    }
    // the source Program has released the class (see qore_class_private::deleteClassData()): its namespace is
    // destroyed with it, possibly in another thread, so it is not used; the method runs in the caller's Program, as
    // it does once the namespace has been destroyed
    if (c->released_spgm_id.load()) {
        return nullptr;
    }
    // No source Program and no explicit Program (e.g. a builtin/system class such as a Qorus
    // UserApi/ServiceApi/JobApi imported into an interface Program): only switch into the namespace's
    // Program if it is genuinely a *different* Program than the current one.  Returning it when it is
    // the current Program makes the method-call CodeEvaluationHelper reset the active runtime parse
    // options to that Program's base options, which wrongly drops a more-permissive active context and
    // e.g. blocks a dom=THREAD_CONTROL builtin (get_thread_data()) the API calls on behalf of the
    // interface.  Returning nullptr here matches the pre-AOT behavior (no Program switch).
    // The namespace is not dereferenced, as the Program that owns it can destroy it in another thread, and that
    // Program is referenced by the holder unless it is the current one (qore#8155); a class with no namespace, such as a
    // pseudo-class, is decided with one test, as before
    if (!c->hasNamespace()) {
        return nullptr;
    }
    if (!holder.setNamespaceProgram(c)) {
        // the Program that owned the namespace has been deleted, and its namespace with it: the method runs in the
        // caller's Program, as once the namespace has been destroyed
        return nullptr;
    }
    QoreProgram* nspgm = holder.get();
    return (nspgm && nspgm != ::getProgram()) ? qore_check_pgm_context(nspgm) : nullptr;
}

const QoreProgram* qore_type_owner_program(const qore_class_private* owner) {
    return owner->getNamespaceProgram();
}

qore_program_id_t qore_type_owner_program_id(const qore_class_private* owner) {
    QoreProgram* p;
    qore_program_id_t id;
    return owner->getNamespaceOwner(p, id) ? id : 0;
}

bool QoreSourceProgramHolder::setNamespaceProgramSlow(const qore_class_private* c, QoreProgram* p,
        qore_program_id_t id) {
    // the Program that the class holds a dependency reference to stays allocated while the class exists, as does a
    // module's Program while any code can run (module lifetime); entering it fails once its teardown has started
    if (c->holdsNamespaceProgram(p)
            || (c->ns_pgm_module_lifetime.load(std::memory_order_acquire) && qore_module_lifetime_active())) {
        pgm = p;
        return true;
    }
    // the owner and the namespace are read again together under the lock of the class, which the teardown of the
    // Program takes to clear the namespace: no global lock is taken
    qore_ns_private* n;
    bool owned;
    QoreProgram* rp = c->refNamespaceOwner(n, owned);
    if (!owned) {
        // the class has no namespace anymore, or one that no Program owns: the call runs in the caller's Program
        return true;
    }
    if (!rp) {
        // the Program has no reference left: it is being deleted
        return false;
    }
    if (qore_program_has_module_lifetime(rp)) {
        c->ns_pgm_module_lifetime.store(true, std::memory_order_release);
    }
    pgm = rp;
    referenced = true;
    return true;
}

bool qore_class_private::getNamespaceOwnerSlow(QoreProgram*& p, qore_program_id_t& id) const {
    std::lock_guard<std::mutex> al(dataLock());
    qore_ns_private* n;
    return lookupNamespaceOwnerLocked(n, p, id);
}

QoreProgram* qore_class_private::refNamespaceOwner(qore_ns_private*& n, bool& owned) const {
    std::lock_guard<std::mutex> al(dataLock());
    QoreProgram* p;
    qore_program_id_t id;
    owned = lookupNamespaceOwnerLocked(n, p, id);
    if (!owned) {
        return nullptr;
    }
    // the Program is allocated while the class has a namespace that it owns: it clears the namespaces of its classes
    // under this lock before it is freed; a Program with no reference left is being deleted
    return p->optRef() ? p : nullptr;
}

bool qore_class_private::lookupNamespaceOwnerLocked(qore_ns_private*& n, QoreProgram*& p,
        qore_program_id_t& id) const {
    // the state, the Program and the namespace are written under the lock: they are consistent here
    n = decl_ns.load(std::memory_order_relaxed);
    if (!n) {
        return false;
    }
    unsigned char st = ns_owner_state.load(std::memory_order_relaxed);
    if (st == NSO_PROGRAM) {
        p = ns_pgm.load(std::memory_order_relaxed);
        assert(p);
        id = ns_pgm_id.load(std::memory_order_relaxed);
        return true;
    }
    if (st == NSO_UNOWNED) {
        return false;
    }
    // the namespace is not destroyed while the lock is held: namespaceDeleted() clears decl_ns under it before, and a root
    // namespace clears the namespaces of the classes declared in its tree before it destroys its own data
    // (qore_root_ns_private::clearClassNamespaces())
    QoreProgram* np = n->getProgram();
    if (!np) {
        // the namespace of a builtin class comes to be owned by a Program when it is claimed in a namespace of the
        // Program (QoreNamespace::addSystemClass()) or when its tree is attached to one, after which the state is
        // reset (qore_ns_private::addCommitNamespaceIntern()); that of a user class is not attached to its Program's
        // root namespace while the class is parsed, and is looked up again
        if (sys) {
            ns_owner_state.store(NSO_UNOWNED, std::memory_order_release);
        }
        return false;
    }
    p = np;
    id = np->getProgramId();
    // the class keeps the first Program that owns its namespace allocated while it exists, so that the readers can
    // use the cached owner without a reference (see ns_pgm_dep); a namespace that another Program owns (a builtin
    // class claimed again by a second Program after the namespace that declared it was destroyed) is looked up each
    // time, and the first Program stays allocated (not its data) until the class is destroyed or retired: one
    // QoreProgram object per class at most
    QoreProgram* dep = ns_pgm_dep.load(std::memory_order_relaxed);
    if (!dep) {
        np->depRef();
        ns_pgm_dep.store(np, std::memory_order_release);
        dep = np;
    }
    if (dep == np) {
        ns_pgm_id.store(id, std::memory_order_relaxed);
        ns_owner_state.store(NSO_PROGRAM, std::memory_order_relaxed);
        // last: a reader that finds it set finds the ID
        ns_pgm.store(np, std::memory_order_release);
    }
    return true;
}

qore_ns_private* qore_class_private::enterNamespaceSlow(QoreNamespaceEntry& h, qore_ns_private* n0) const {
    // the state read after the namespace n0 is that of n0 or of a later namespace (see enterNamespace())
    if (ns_pgm.load(std::memory_order_acquire)
            && ns_pgm_module_lifetime.load(std::memory_order_acquire) && qore_module_lifetime_active()
            && decl_ns.load(std::memory_order_acquire) == n0) {
        // a module's Program stays allocated, with its namespaces, while any code can run (module lifetime)
        return n0;
    }
    // a thread unknown to Qore can neither be in the Program nor take the runtime namespace lock
    if (!is_valid_qore_thread()) {
        QoreProgram* p;
        qore_program_id_t id;
        return getNamespaceOwner(p, id) ? nullptr : decl_ns.load(std::memory_order_acquire);
    }
    while (true) {
        qore_ns_private* n;
        QoreRuntimeNamespaceLock* l;
        {
            // the namespace and the Program that owns it, read together under the lock of the class, which the root
            // namespace takes to clear the namespace before it is destroyed: the runtime namespace lock of the root is
            // referenced while the class has the namespace (see QoreRuntimeNamespaceLock)
            std::lock_guard<std::mutex> al(dataLock());
            QoreProgram* p;
            qore_program_id_t id;
            if (!lookupNamespaceOwnerLocked(n, p, id)) {
                // no Program owns the namespace (or the class has none anymore): the static system namespace, a
                // module's namespace, which is destroyed only with the module, or a namespace that is not attached to
                // a root namespace, which no teardown of a Program destroys
                return n;
            }
            const qore_root_ns_private* root = n->getRoot();
            assert(root);
            l = root->runtime_ns_lock;
            l->ref();
        }
        // released by the entry, also if this fails; the entry holds nothing yet (it is released before a retry)
        assert(!h.state);
        h.state = reinterpret_cast<uintptr_t>(l) | QoreNamespaceEntry::REFERENCED;
#ifdef DEBUG
        qore_class_ns_test_hook(cls, 7);
#endif
        // the read lock, which waits for a writer of the runtime namespace (a runtime module merge, for example), as
        // for a reader in the Program; the root namespace waits for it before it is destroyed
        if (qore_root_ns_private::runtimeNamespaceReadLock(l)) {
            h.state |= QoreNamespaceEntry::LOCKED;
        }
        if (l->dead) {
            // the root namespace has been destroyed: its namespaces with it
            h.release();
            return nullptr;
        }
#ifdef DEBUG
        qore_class_ns_test_hook(cls, 4);
#endif
        // the namespace is used under the lock if it is still that of the class: a class moved to another namespace
        // of the root (updateNamespace(), under the write lock) meanwhile is looked up again
        if (decl_ns.load(std::memory_order_acquire) == n) {
            return n;
        }
        h.release();
    }
}

bool qore_method_call_has_pgm_context(const QoreClass& cls) {
    const qore_class_private* c = qore_class_private::get(cls);
    if (!c) {
        return false;
    }
    // as qore_get_method_pgm_context(): the source Program (also one being deleted, which the call refuses), or else
    // the Program of the namespace; a class that its source Program has released runs in the Program of the calling
    // code, and a class whose owning Program has been deleted is refused (qore_check_method_deleted_owner())
    if (c->spgm.load() || c->released_spgm_id.load()) {
        return true;
    }
    // the Program that owns the namespace is read without dereferencing the namespace, which the Program can destroy
    // in another thread (qore#8155); the cached owner is that of the namespace read, or of a later one
    QoreProgram* p;
    qore_program_id_t id;
    if (c->getNamespaceOwner(p, id)) {
        return true;
    }
    return !c->hasNamespace() && c->namespaceIsDeleted();
}

int qore_check_method_deleted_owner(const QoreMethod& m, ExceptionSink* xsink) {
    const qore_class_private* c = qore_class_private::get(*m.getClass());
    assert(c);
    // only a class whose owning Program has been deleted (see qore_class_check_deleted_owner()) needs the domains
    if (!c->ownerDeleted()) {
        return 0;
    }
    // the variant is selected for the arguments: refused if any variant has a functional domain
    int64 dom = 0;
    QoreExternalFunctionIterator i(*m.getFunction());
    while (i.next()) {
        dom |= i.getVariant()->getDomain();
    }
    return qore_class_check_deleted_owner(*m.getClass(), dom, xsink);
}

namespace {
//! suspends the replacement of the options that module code takes from its own Program while it exists
class QoreModuleOwnAccessSuspendHelper {
public:
    QoreModuleOwnAccessSuspendHelper() : resume(runtime_suspend_module_own_access_override()) {
    }

    ~QoreModuleOwnAccessSuspendHelper() {
        if (resume) {
            runtime_resume_module_own_access_override();
        }
    }

    QoreModuleOwnAccessSuspendHelper(const QoreModuleOwnAccessSuspendHelper&) = delete;
    QoreModuleOwnAccessSuspendHelper& operator=(const QoreModuleOwnAccessSuspendHelper&) = delete;

private:
    bool resume;
};
}

QoreParseOptions qore_get_entered_call_parse_options(const QoreProgram* pgm, const QoreProgram* caller_pgm) {
    assert(pgm);
    if (pgm == caller_pgm || qore_program_is_module_inline(pgm)) {
        return runtime_get_effective_parse_options_for(pgm);
    }
    QoreModuleOwnAccessSuspendHelper suspend;
    return runtime_get_effective_parse_options_for(pgm);
}

int qore_check_external_fixed_method_variant(const QoreFunction* func, const QoreClass& cls,
        const AbstractQoreFunctionVariant* variant, ExceptionSink* xsink) {
    // a call without a variant selects it for the arguments and is not checked here (qore#8227)
    assert(variant);
    if (!variant->getFunctionality()) {
        return 0;
    }
    QoreProgram* cur_pgm = ::getProgram();
    // the options of the calling code, as the method call takes them before it enters another Program
    QoreParseOptions caller_po = runtime_get_effective_parse_options_for(cur_pgm);
    // the Program that the method call enters, as in qore_get_method_pgm_context(): the source Program, held for the
    // check, or else the Program of the namespace, unless the source Program has released the class
    const qore_class_private* qc = qore_class_private::get(cls);
    assert(qc);
    QoreSourceProgramHolder holder(qc, xsink);
    const QoreProgram* pgm = holder.get();
    if (pgm) {
        // the method call enters the source Program and sets its options, also from code of that Program
        return qore_check_fixed_call_variant_domains(func, variant, qore_get_entered_call_parse_options(pgm, cur_pgm),
            caller_po, cur_pgm, pgm, xsink);
    }
    // the source Program is being deleted: the code of the class cannot run
    if (holder.sourceDeleted()) {
        xsink->raiseException("PROGRAM-ERROR", "the Program accessed has already been deleted and therefore cannot "
            "be accessed at runtime");
        return -1;
    }
    // the Program that owned the class through its namespace has been deleted (qore#8073 review)
    if (qore_class_check_deleted_owner(cls, variant->getFunctionality(), xsink)) {
        return -1;
    }
    // the Program that owns the namespace, which the holder references unless it is the current one: the namespace
    // is not dereferenced, as that Program can destroy it in another thread (qore#8155)
    if (!qc->released_spgm_id.load() && qc->hasNamespace()) {
        if (!holder.setNamespaceProgram(qc)) {
            xsink->raiseException("PROGRAM-ERROR", "the Program accessed has already been deleted and therefore "
                "cannot be accessed at runtime");
            return -1;
        }
        pgm = holder.get();
    }
    // a call that enters no other Program runs with the options of the calling code
    if (!pgm || pgm == cur_pgm) {
        return qore_check_fixed_call_variant_domains(func, variant, runtime_get_parse_options(), caller_po, cur_pgm,
            cur_pgm, xsink);
    }
    return qore_check_fixed_call_variant_domains(func, variant, qore_get_entered_call_parse_options(pgm, cur_pgm),
        caller_po, cur_pgm, pgm, xsink);
}

void QoreSourceProgramHolder::setVariantSlow(const UserVariantBase* uvb) {
    QoreProgram* p = uvb->pgm;
    assert(p);
    // a Program that this thread deletes, which runs its code while it deletes its data (destructors, for example)
    // without a reference, as its last one can have been released, is allocated; the ID tells the variant's Program
    // from a later one at the same address
    if (qore_program_torn_down_by_current_thread(p) && p->getProgramId() == uvb->pgm_id) {
        pgm = p;
        return;
    }
    pgm = qore_program_private::getReferencedProgram(p, uvb->pgm_id);
    if (!pgm) {
        // the Program has been deleted, or its last reference has been released and another thread deletes it
        deleted = true;
        return;
    }
    referenced = true;
    // the Program is allocated while the reference is held: if it has module lifetime, later calls need none
    if (qore_program_has_module_lifetime(pgm)) {
        uvb->pgm_module_lifetime.store(true, std::memory_order_release);
    }
#ifdef DEBUG
    if (qore_class_private::dbg_source_program_taken_t hook = qore_class_private::dbg_source_program_taken.load()) {
        hook(nullptr, pgm, referenced);
    }
#endif
}

void QoreSourceProgramHolder::release() {
    assert(referenced && pgm);
    // releasing the last reference deletes the Program, which needs a sink for its destructors
    assert(xsink);
    pgm->deref(xsink);
}

const UserVariantBase* QoreFunction::findProgramVariant() const {
    if (!has_user) {
        return nullptr;
    }
    QoreFunctionIterator i(*this);
    while (i.next()) {
        if (const UserVariantBase* uvb = i.getVariant()->getUserVariantBase()) {
            program_uvb.store(uvb, std::memory_order_release);
            return uvb;
        }
    }
    return nullptr;
}

QoreProgram* qore_get_function_pgm_context(const QoreFunction* func, const AbstractQoreFunctionVariant* variant,
        QoreSourceProgramHolder& holder, QoreProgram* call_pgm) {
    // the variant is resolved when the call is made if it is not known: all user variants of a function are defined
    // by one Program
    const UserVariantBase* uvb = variant ? variant->getUserVariantBase() : func->getProgramVariant();
    if (!uvb) {
        // builtin code has no Program of its own; it runs in the Program of the call
        return call_pgm;
    }
    // the Program of the call is allocated while the call is made: it is the current Program, or the explicit Program
    // of QoreProgram::callFunction(), whose caller holds a reference to it, so a function that it defines needs no
    // reference to it
    if (call_pgm) {
        holder.setVariant(uvb, call_pgm);
    } else {
        holder.setVariant(uvb);
    }
    if (QoreProgram* pgm = holder.get()) {
        return qore_check_pgm_context(pgm);
    }
    // the Program that defined the function is being deleted in another thread: its code cannot run, as when the
    // call enters a Program whose teardown has started
    if (holder.sourceDeleted()) {
        if (ExceptionSink* xsink = holder.getExceptionSink()) {
            xsink->raiseException("PROGRAM-ERROR", "the Program accessed has already been deleted and therefore "
                "cannot be accessed at runtime");
        }
        return nullptr;
    }
    return call_pgm;
}

//! checks the sandboxed rule of non-public method calls for a call of a method variant of any kind (qore#7102), in
//! the class context of the caller; out of line and cold, as the callers run it only while code in the process is
//! sandboxed
static QORE_INTERN_NOINLINE QORE_INTERN_COLD int qore_check_method_variant_call(QoreObject* self,
        const MethodVariant* mv, const char* mname, ExceptionSink* xsink) {
    return qore_object_private::checkSandboxedMethodCall(self, mv->getAccess(), mname, xsink);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreValue qore_method_private::evalNormalVariantImpl(LexicalSemanticPolicy policy, QoreObject* self, RuntimeConfig& rc,
        const QoreExternalMethodVariant* ev, const QoreListNode* args, ExceptionSink* xsink,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation,
        const QoreTypeInfo* receiver_type_info) const {
    const AbstractQoreFunctionVariant* variant = reinterpret_cast<const AbstractQoreFunctionVariant*>(ev);
    QoreSourceProgramHolder spgm_holder(xsink);
    CodeEvaluationHelper ceh(std::bool_constant<Lexical>{}, policy, xsink, rc, getFunction(), variant, getName(), args, self, parent_class->priv,
        CT_UNUSED, false, nullptr, qore_get_method_pgm_context(*parent_class, spgm_holder), receiver_type_info,
        explicit_type_param_instantiation);
    if (*xsink) return QoreValue();
    // the sandboxed rule of non-public method calls (qore#7102), for every kind of variant
    if (qore_sandboxed_code_active() && qore_check_method_variant_call(self, METHV_const(variant), getName(), xsink)) {
        return QoreValue();
    }

    if constexpr (Lexical) return METHV_const(variant)->evalLexicalMethod(self, ceh, xsink);
    else return METHV_const(variant)->evalMethod(self, ceh, xsink);
}

QoreValue qore_method_private::evalNormalVariant(
        QoreObject* self, RuntimeConfig& rc,
        const QoreExternalMethodVariant* ev, const QoreListNode* args, ExceptionSink* xsink,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation,
        const QoreTypeInfo* receiver_type_info) const {
    return evalNormalVariantImpl<false>({}, self, rc, ev, args, xsink, explicit_type_param_instantiation, receiver_type_info);
}

QoreValue qore_method_private::evalNormalVariant(
        LexicalSemanticPolicy policy, QoreObject* self, RuntimeConfig& rc,
        const QoreExternalMethodVariant* ev, const QoreListNode* args, ExceptionSink* xsink,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation,
        const QoreTypeInfo* receiver_type_info) const {
    return evalNormalVariantImpl<true>(policy, self, rc, ev, args, xsink, explicit_type_param_instantiation, receiver_type_info);
}

int qore_method_private::parseInit() {
    assert(!static_flag);

    //printd(5, "qore_method_private::parseInit() this: %p %s::%s() func: %p\n", this, parent_class->getName(),
    //  func->getName(), func);
    int err = func->parseInit();

    const char* name = func->getName();
    if (strcmp(name, "constructor")
        && strcmp(name, "destructor")
        && strcmp(name, "copy")) {

        if ((!strcmp(name, "methodGate")
            || !strcmp(name, "memberGate")
            || !strcmp(name, "memberNotification"))) {

            if (!func->pendingEmpty()) {
                // ensure that there is no more than one parameter declared, and if it
                // has a type, it must be a string
                UserSignature* sig = UMV(func->first())->getUserSignature();
                const QoreTypeInfo* t = sig->getParamTypeInfo(0);
                if (!QoreTypeInfo::parseAccepts(stringTypeInfo, t)) {
                    QoreStringNode* desc = new QoreStringNode;
                    desc->sprintf("%s::%s(%s) has an invalid signature; the first argument declared as ",
                        parent_class->getName(), func->getName(), sig->getSignatureText());
                    QoreTypeInfo::getThisType(t, *desc);
                    desc->concat(" is not compatible with 'string'");
                    qore_program_private::makeParseException(getProgram(), *sig->getParseLocation(),
                        "PARSE-TYPE-ERROR", desc);
                    if (!err) {
                        err = -1;
                    }
                }
            }
        } else {
            // make sure the method doesn't override a "final" method in a base class
            if (func->checkFinal() && !err) {
                err = -1;
            }
            if (func->checkConstOverrides() && !err) {
                err = -1;
            }
            if (func->checkDomainOverrides() && !err) {
                err = -1;
            }
        }
    }

    return err;
}

ClassAccess qore_method_private::getAccess() const {
    return func->getAccess();
}

void SignatureHash::set(const QoreString& str) {
    DigestHelper dh(str.c_str(), str.size());
#ifdef DEBUG
    assert(!dh.doDigest(0, EVP_sha1()));
#else
    dh.doDigest(0, EVP_sha1());
#endif
    assert(dh.size() == SH_SIZE);
    memcpy(buf, dh.c_str(), dh.size());
}

void SignatureHash::update(const QoreString& str) {
    if (!is_set) {
        set(str);
        is_set = true;
    } else {
        // make copy of old buffer
        unsigned char cbuf[SH_SIZE];
        memcpy(cbuf, buf, SH_SIZE);
        // set hash for new addition
        set(str);
        // xor old hash with new hash
        for (unsigned i = 0; i < SH_SIZE; ++i)
            buf[i] ^= cbuf[i];
    }

#ifdef DEBUG
    dbg_parts.emplace_back(str.c_str(), str.size());
    //QoreString dbg;
    //toString(dbg);
    //printd(5, "class hash %p set to: %s\n", this, dbg.getBuffer());
#endif
}

AbstractMethod::AbstractMethod(const AbstractMethod& old) : relaxed_match(old.relaxed_match) {
    assert(!old.vlist.empty());
    // the destructor does not run if the constructor fails: the references taken are released here (qore#7708)
    try {
        for (auto& i : old.vlist) {
            assert(vlist.find(i.first) == vlist.end());
            QORE_CLASS_COPY_FAULT_POINT();
            // the reference is taken once the variant is in the list
            vlist.insert(vmap_t::value_type(i.first, i.second));
            i.second->ref();
        }
    } catch (...) {
        for (auto& i : vlist) {
            i.second->deref();
        }
        vlist.clear();
        throw;
    }
}

AbstractMethod::~AbstractMethod() {
    for (auto& i : vlist)
        i.second->deref();
    for (auto& i : pending_save)
        i.second->deref();
}

void AbstractMethod::copyFullFrom(const AbstractMethod& old) {
    assert(vlist.empty() && pending_save.empty());
    check_parse = old.check_parse;
    // each reference is taken once the variant is in its list, so that the destructor releases exactly those taken
    for (auto& i : old.vlist) {
        vlist.insert(vmap_t::value_type(i.first, i.second));
        i.second->ref();
    }
    for (auto& i : old.pending_save) {
        pending_save.insert(vmap_t::value_type(i.first, i.second));
        i.second->ref();
    }
}

void AbstractMethodMap::copyFullFrom(const AbstractMethodMap& old) {
    assert(empty());
    relaxed_match = old.relaxed_match;
    for (auto& i : old) {
        std::unique_ptr<AbstractMethod> m(new AbstractMethod(i.second->relaxed_match));
        m->copyFullFrom(*i.second);
        insert(amap_t::value_type(i.first, m.get()));
        m.release();
    }
}

static bool method_contract_satisfied(const MethodVariantBase* required, const MethodVariantBase* candidate) {
    // With %broken-varargs an abstract user method without an ellipsis is marked as accepting extra
    // arguments implicitly. Preserve that mode's exact match on the declared ellipsis.
    if (required->isUser() && required->isAbstract() && required->hasVarargs()
            && !required->getSignature()->hasVarargs() && candidate->getSignature()->hasVarargs()) {
        return false;
    }
    return !required->isConstMethod() || candidate->isConstMethod();
}

int AbstractMethod::parseCommit() {
    if (check_parse) {
        check_parse = false;
    }
    for (auto& i : pending_save) {
        i.second->deref();
    }
    pending_save.clear();
    return vlist.empty() ? -1 : 0;
}

// merge changes from parent class method of the same name during parse initialization
/** A concrete variant of the class's own method \a f implements the parent class's abstract variant with its
    signature, whether the class has the abstract method already, from another parent class or its own abstract
    declarations, or not: a class's own variant implements the abstract variants of every parent class, also when
    another parent class declares an overload that the class's own method does not implement (qore#7330).
*/
void AbstractMethod::parseMergeBase(const AbstractMethod& m, MethodFunctionBase* f, bool committed) {
    //printd(5, "AbstractMethod::parseMergeBase(m: %p, f: %p %s::%s) this: %p m.pending_save: %d m.vlist: %d\n", &m,
    //    f, f ? f->getClassName() : "n/a", f ? f->getName() : "n/a", this, !m.pending_save.empty(),
    //    !m.vlist.empty());
    // the variants that the parent class has implemented itself (its pending_save list) do not implement the class's
    // variants of their signatures here: the class resolves them as with a committed parent class, whose pending_save
    // list is empty (AbstractMethodMap::parseInit()), so that the class gets the method that implements them, with
    // the const contract of its own declaration (qore#7330)

    // issue #5773: the abstract variant's types are those of the specialization that the implementing class inherits
    const QoreTypeInfo* receiver = f && f->getClass() ? f->getClass()->getTypeInfo() : nullptr;
    // returns true if a concrete variant of the class's own method implements the abstract variant v; the class's own
    // abstract declarations are in vlist already (qore_class_private::addUserMethod()) and stay there
    auto own_implements = [f, receiver, this](MethodVariantBase* v) -> bool {
        if (!f) {
            return false;
        }
        MethodVariantBase* ov = f->parseHasVariantWithSignature(v, relaxed_match, receiver);
        return ov && !ov->isAbstract();
    };

    // add new abstract methods from parent to our list - if they are not already in our vlist or in our pending_save
    // list
    for (auto& i : m.vlist) {
        const char* sig = i.second->getAbstractSignature();
        //printd(5, "AbstractMethod::parseMergeBase(m: %p, f: %p %s::%s) this: %p checking parent: '%s' (f: %p: %d "
        //    "rm: %d) '%s'\n", &m, f, f ? f->getClassName() : "n/a", f ? f->getName() : "n/a", this, sig, f,
        //    f && f->parseHasVariantWithSignature(i.second, relaxed_match), relaxed_match, sig);

        if (own_implements(i.second)) {
            vmap_t::iterator vi = vlist.find(sig);
            if (vi != vlist.end()) {
                // the variant with the signature that another parent class declared stays unimplemented unless the
                // class's own method implements it as well (of a const and a non-const declaration, the const one is
                // kept; qore#7317)
                if (own_implements(vi->second)) {
                    if (!pending_save.insert(*vi).second) {
                        vi->second->deref();
                    }
                    vlist.erase(vi);
                }
                continue;
            }
            // add to our pending_save
            if (pending_save.insert(vmap_t::value_type(sig, i.second)).second) {
                i.second->ref();
            }
            continue;
        }

        if (pending_save.find(sig) != pending_save.end()) {
            continue;
        }
        vmap_t::iterator vi = vlist.find(sig);
        if (vi != vlist.end()) {
            if (i.second->isConstMethod() && !vi->second->isConstMethod()) {
                vi->second->deref();
                i.second->ref();
                vi->second = i.second;
            }
            continue;
        }
        //printd(5, "AbstractMethod::parseMergeBase(m: %p, f: %p %s::%s) this: %p adding to vlist from parent: "
        //    '%s'\n", &m, f, f ? f->getClassName() : "n/a", f ? f->getName() : "n/a", this, sig);
        // the reference is taken once the variant is inserted: an insertion that fails (std::bad_alloc) leaves the
        // reference count unchanged
        vlist.insert(vmap_t::value_type(sig, i.second));
        i.second->ref();
    }
}

void AbstractMethod::parseAdd(MethodVariantBase* v) {
    // see if there is already an committed variant matching this signature
    // in this case it must be inherited
    const char* sig = v->getAbstractSignature();
    vmap_t::iterator vi = vlist.find(sig);
    if (vi != vlist.end()) {
        if (v->isConstMethod() && !vi->second->isConstMethod()) {
            vi->second->deref();
            v->ref();
            vi->second = v;
        }
        return;
    }
    //printd(5, "AbstractMethod::parseAdd(v: %p) this: %p (%s) new\n", v, this, sig);

    // already referenced for "normal" insertion, ref again for abstract method insertion
    v->ref();
    vlist.insert(vmap_t::value_type(sig, v));

    if (!check_parse) {
        check_parse = true;
    }
}

void AbstractMethod::parseOverride(MethodVariantBase* v) {
    // see if there is already an committed variant matching this signature
    // in this case it must be inherited
    const char* sig = v->getAbstractSignature();
    vmap_t::iterator vi = vlist.find(sig);
    if (vi != vlist.end()) {
        if (!method_contract_satisfied(vi->second, v)) {
            return;
        }
        pending_save.insert(vmap_t::value_type(sig, vi->second));

        // move from vlist to pending_save
        vlist.erase(vi);
        // if override is true, then we know we have a variant in a base class, so we can do nothing here
        return;
    }
}

namespace {
//! the variants of an abstract variant map whose keys are not their current abstract signatures (qore#7331)
/** A variant's key is not its current abstract signature if it was made from the parse types of its signature, or
    if the map was given the variant (from a parent class) before the variant's own class made its key again from
    its resolved types (a subclass that is initialized while its parent class is initialized, ex: by a default
    argument of a parent class's method that creates an object of the subclass), or if the key is that of another
    variant of the signature (the variant that replaced it is const).

    The variants are taken out of the map, the parse keys of the variants of the class \a qc itself are made again
    from their resolved types, and the variants are added to the map again with their current keys; the destructor
    releases the references of the variants that were not added again (if an exception was raised).  The key strings
    are never released while the variants exist, so the maps of other classes can still have them as keys until
    they are keyed again themselves.
*/
class AbstractStaleKeyedVariants {
public:
    AbstractStaleKeyedVariants(vmap_t& vm, const qore_class_private& qc) : vm(vm), qc(qc) {
        size_t count = 0;
        for (auto& i : vm) {
            if (stale(i)) {
                ++count;
            }
        }
        if (!count) {
            return;
        }
        vl.reserve(count);
        for (vmap_t::iterator i = vm.begin(), e = vm.end(); i != e;) {
            if (stale(*i)) {
                vl.push_back(i->second);
                i = vm.erase(i);
                continue;
            }
            ++i;
        }
    }

    ~AbstractStaleKeyedVariants() {
        for (size_t i = done, e = vl.size(); i < e; ++i) {
            vl[i]->deref();
        }
    }

    //! makes the keys of the class's own variants again from their resolved types
    void resolve() {
        for (MethodVariantBase* v : vl) {
            // a variant can be in both maps of an abstract method
            if (own(v) && v->hasParseAbstractSignature()) {
                v->parseResolveAbstractSignature();
            }
        }
    }

    //! adds the variants to the map again with their current keys
    /** Of two variants that then have the same key, one is kept, as when the second one is added (parseAdd()): a
        const one in the variant list (\a keep_const, qore#7317), else the first; the reference of the other one is
        released.
    */
    void add(bool keep_const) {
        for (size_t e = vl.size(); done < e;) {
            MethodVariantBase* v = vl[done];
            const char* sig = v->getAbstractSignature();
            vmap_t::iterator i = vm.find(sig);
            if (i == vm.end()) {
                vm.insert(vmap_t::value_type(sig, v));
                ++done;
                continue;
            }
            if (keep_const && v->isConstMethod() && !i->second->isConstMethod()) {
                // the key is that of the variant kept, which can outlive the other one
                MethodVariantBase* old = i->second;
                vm.erase(i);
                try {
                    vm.insert(vmap_t::value_type(sig, v));
                } catch (...) {
                    old->deref();
                    throw;
                }
                ++done;
                old->deref();
                continue;
            }
            ++done;
            v->deref();
        }
    }

private:
    vmap_t& vm;
    const qore_class_private& qc;
    std::vector<MethodVariantBase*> vl;
    //! the number of variants added to the map again
    size_t done = 0;

    bool own(const MethodVariantBase* v) const {
        const QoreClass* vc = v->getClass();
        return vc && qore_class_private::get(*vc) == &qc;
    }

    bool stale(const vmap_t::value_type& i) const {
        return i.first != i.second->getAbstractSignature()
            || (own(i.second) && i.second->hasParseAbstractSignature());
    }
};
}

void AbstractMethod::parseResolveSignatures(const qore_class_private& qc) {
    // the variants are taken out of both maps before any key is made again
    AbstractStaleKeyedVariants vv(vlist, qc);
    AbstractStaleKeyedVariants pv(pending_save, qc);
    vv.resolve();
    pv.resolve();
    vv.add(true);
    pv.add(false);
}

void AbstractMethod::add(MethodVariantBase* v) {
    // see if there is already an committed variant matching this signature
    // in this case it must be inherited
    const char* sig = v->getAbstractSignature();
    vmap_t::iterator vi = vlist.find(sig);
    if (vi != vlist.end()) {
        if (v->isConstMethod() && !vi->second->isConstMethod()) {
            vi->second->deref();
            v->ref();
            vi->second = v;
        }
        return;
    }
    // already referenced for "normal" insertion, ref again for abstract method insertion
    v->ref();
    vlist.insert(vmap_t::value_type(sig, v));
    //printd(5, "AbstractMethod::add() adding xxx::xxx(%s)\n", sig);
}

void AbstractMethod::override(MethodVariantBase* v) {
    // see if there is already a committed variant matching this signature
    // in this case it must be inherited
    // issue #3934: allow for overrides even if the signatures don't match
    if (v->getFlags() & QCF_ABSTRACT_OVERRIDE_ALL) {
        for (auto& i : vlist) {
            i.second->deref();
        }
        vlist.clear();
        return;
    }
    const char* sig = v->getAbstractSignature();
    vmap_t::iterator vi = vlist.find(sig);
    if (vi != vlist.end()) {
        if (!method_contract_satisfied(vi->second, v)) {
            return;
        }
        vi->second->deref();

        vlist.erase(vi);
    }
}

void AbstractMethod::checkAbstract(const char* cname, const char* mname, vmap_t& vlist, QoreStringNode*& desc) {
    //printd(5, "AbstractMethod::checkAbstract() checking %s::%s() vlist: %d\n", cname, mname, !vlist.empty());
    if (!vlist.empty()) {
        if (!desc) {
            desc = new QoreStringNodeMaker("class '%s' cannot be instantiated because it has the following " \
                "unimplemented abstract variants:", cname);
        }
        for (auto& vi : vlist) {
            MethodVariantBase* v = vi.second;
            desc->sprintf("\n * abstract %s %s::%s(%s)%s", QoreTypeInfo::getName(v->getReturnTypeInfo()), cname,
                mname, v->getSignature()->getSignatureText(), v->isConstMethod() ? " const" : "");
        }
    }
}

//! returns true if a path of public inheritance edges in \a scl reaches the class \a target (qore#7277)
static bool reaches_class_publicly(const BCList& scl, const qore_class_private& target, qcp_set_t& visited) {
    for (const BCNode* n : scl) {
        if (n->access != Public || !n->sclass) {
            continue;
        }
        qore_class_private* p = qore_class_private::get(*n->sclass);
        if (p->sameClass(target)) {
            return true;
        }
        if (p->scl && visited.insert(p).second && reaches_class_publicly(*p->scl, target, visited)) {
            return true;
        }
    }
    return false;
}

typedef std::map<const qore_class_private*, ClassAccess> abstract_decl_access_map_t;

//! returns the access of the abstract declaration of the method \a name with the abstract signature \a sig that the
//! class \a qc declares itself, or \c Inaccessible if it declares none (qore#7288)
/** The declaration is a variant of the class's own method, in its variant list or, once a concrete variant implements
    it, in the abstract variants that the method replaced; the AOT loader restores both from the image, so that the
    loaded class has the same declarations as the parsed one.
*/
static ClassAccess own_abstract_decl_access(const qore_class_private& qc, const char* name, const char* sig) {
    const QoreMethod* m = qc.parseFindLocalMethod(name);
    if (!m) {
        return Inaccessible;
    }
    const MethodFunctionBase* f = qore_method_private::get(*m)->getFunction();
    ClassAccess rv = Inaccessible;
    auto check = [&](const AbstractQoreFunctionVariant* i) {
        MethodVariantBase* v = const_cast<MethodVariantBase*>(METHVB_const(i));
        if (v->isAbstract() && v->getClass() && qore_class_private::get(*v->getClass())->sameClass(qc)
                && rv > v->getAccess() && !strcmp(v->getAbstractSignature(), sig)) {
            rv = v->getAccess();
        }
    };
    QoreFunctionIterator qfi(*static_cast<const QoreFunction*>(f));
    while (qfi.next()) {
        check(qfi.getVariant());
    }
    for (const AbstractQoreFunctionVariant* i : f->getReplacedAbstractVariants()) {
        check(i);
    }
    return rv;
}

//! returns the least restrictive access that the class \a qc gives the abstract declarations of the method \a name
//! with the abstract signature \a sig in its hierarchy, or \c Inaccessible if it has none (qore#7288)
/** Each declaration has the more restrictive of its own access and of the access of the path from \a qc to the class
    that declares it, the access of a path being that of its most restrictive inheritance edge; a class that declares
    it itself gives it the access of its own declaration, which overrides those of its parent classes.  Every
    declaration counts, not only the one that the class keeps of several with the same signature (the first parent's, or a const
    one, at parse time; the first parent's in the AOT loader), so that the access does not depend on the order of the
    parent classes, and is the same in the interpreter and in qcc executables.  A \c private:internal edge below the
    first one of a path is not cut (as lookups from \a qc cut it), but gives the path \c Internal access, the most
    restrictive one that a method of \a qc can have.  The access from each class is computed once (\a done), so that
    the walk is linear in the hierarchy, not in its paths.
*/
static ClassAccess abstract_decl_access(const qore_class_private& qc, const char* name, const char* sig,
        abstract_decl_access_map_t& done) {
    abstract_decl_access_map_t::const_iterator i = done.find(&qc);
    if (i != done.end()) {
        return i->second;
    }
    // a declaration of the class itself overrides those of its parent classes, as a method of its own does
    ClassAccess rv = own_abstract_decl_access(qc, name, sig);
    if (rv == Inaccessible && qc.scl) {
        for (const BCNode* n : *qc.scl) {
            if (!n->sclass) {
                continue;
            }
            ClassAccess pa = abstract_decl_access(*qore_class_private::get(*n->sclass), name, sig, done);
            if (pa == Inaccessible) {
                continue;
            }
            if (pa < n->access) {
                pa = n->access;
            }
            if (pa < rv) {
                rv = pa;
                if (rv == Public) {
                    break;
                }
            }
        }
    }
    done[&qc] = rv;
    return rv;
}

//! sets the access \a va (that of \a v in the method of the class that has it) of the concrete variant \a v that
//! implements the abstract variant \a av of the method \a name in the class \a qc (qore#7277)
/** The variant has at least the access of the abstract declaration, except that a variant of a class that a public
    path from \a qc reaches has its own access, as the least restrictive path to a class does
    (multiple_path_inheritance), and a variant of \a qc itself (runtimeInit()) is its own override.

    The access of the abstract declaration is the least restrictive one of the declarations with the signature of
    \a av in the hierarchy of \a qc, each with at least the access of the path from \a qc to its class: a declaration
    that \a qc reaches only through private or private:internal inheritance does not make the method public
    (qore#7288).
*/
static void abstract_variant_restrict_access(ClassAccess& va, const MethodVariantBase* v,
        const MethodVariantBase* av, const qore_class_private& qc, const char* name) {
    const QoreClass* vc = v->getClass();
    if (vc) {
        const qore_class_private& vcp = *qore_class_private::get(*vc);
        qcp_set_t visited;
        if (vcp.sameClass(qc) || (qc.scl && reaches_class_publicly(*qc.scl, vcp, visited))) {
            va = v->getAccess();
            return;
        }
    }
    abstract_decl_access_map_t done;
    ClassAccess aa = abstract_decl_access(qc, name, const_cast<MethodVariantBase*>(av)->getAbstractSignature(),
        done);
    // the declaration kept is in the hierarchy; its own access applies if it could not be found
    if (aa == Inaccessible) {
        aa = av->getAccess();
    }
    if (va < aa) {
        va = aa;
    }
}

// try to find match non-abstract variants in base classes (allows concrete variants to be inherited from another
// parent class)
bool AbstractMethodMap::parseInit(qore_class_private& qc, BCList* scl) {
    bool changed = false;
    //printd(5, "AbstractMethodMap::parseInit() this: %p cname: %s scl: %p ae: %d\n", this, qc.name.c_str(), scl,
    //    empty());
    // the access of the ancestors is computed once for the methods created (qore#7410)
    AncestorAccessCache ancestor_access;
    for (amap_t::iterator i = begin(), e = end(); i != e;) {
        for (vmap_t::iterator vi = i->second->vlist.begin(), ve = i->second->vlist.end(); vi != ve;) {
            // if there is a matching non-abstract variant in any parent class, then move the variant from vlist to
            // pending_save
            ClassAccess va = Public;
            MethodVariantBase* v = scl->matchNonAbstractVariant(i->first, vi->second, va, qc.cls->getTypeInfo(),
                &qc);
            if (v) {
                // the variant has the more restrictive access of the abstract variant and of its own in the method of
                // its class (qore#7277)
                abstract_variant_restrict_access(va, v, vi->second, qc, i->first.c_str());
                const char* sig = vi->second->getAbstractSignature();
                i->second->pending_save.insert(vmap_t::value_type(sig, vi->second));
                vmap_t::iterator ti = vi++;

                i->second->vlist.erase(ti);
                // replace abstract variant
                QoreMethod* m = qc.parseFindLocalMethod(i->first);
                if (!m) {
                    m = new QoreMethod(qc.cls, new NormalUserMethod(qc.cls, i->first.c_str()), false);
                    qc.hm[m->getName()] = m;
                    // the method of the class also has the variants that the parent classes define: the concrete
                    // variants of the class that declares the abstract variant are found through it (issue #6161)
                    scl->parseAddAncestors(m, &ancestor_access);
                    // the inheritance lists of the subclasses' methods are built again with it (qore#7307)
                    qc.abstract_method_created = true;
                }
                qore_method_private::get(*m)->getFunction()->replaceAbstractVariant(v, va);
                // the return types of the hierarchy are checked again (qore#7425)
                changed = true;
                continue;
            }
            ++vi;
        }
        // issue #2741: remove the abstract method if there are no more abstract variants
        if (i->second->vlist.empty()) {
            delete i->second;
            erase(i++);
        } else {
            ++i;
        }
    }
    return changed;
}

//! returns true if a parent class in \a scl has the abstract variant of the method \a name with the signature \a sig
//! pending
static bool parent_has_pending_abstract_variant(const BCList& scl, const std::string& name, const char* sig) {
    for (const BCNode* n : scl) {
        if (!n->sclass) {
            continue;
        }
        const qore_class_private& p = *qore_class_private::get(*n->sclass);
        // the map of a parent class whose data are not final can be completed by another thread (qore#7702)
        qore_class_private::AbstractReadGuard g(p);
        const AbstractMethodMap& pahm = p.ahm;
        amap_t::const_iterator i = pahm.find(name);
        if (i != pahm.end() && i->second->vlist.find(sig) != i->second->vlist.end()) {
            return true;
        }
    }
    return false;
}

void AbstractMethodMap::parseDropResolvedInParents(const qore_class_private& qc, const BCList& scl) {
    for (amap_t::iterator i = begin(), e = end(); i != e;) {
        AbstractMethod& am = *i->second;
        for (vmap_t::iterator vi = am.vlist.begin(), ve = am.vlist.end(); vi != ve;) {
            // the class's own abstract variants are kept, as are those that a parent class has pending
            if (qore_class_private::get(*vi->second->getClass()) == &qc
                    || parent_has_pending_abstract_variant(scl, i->first, vi->second->getAbstractSignature())) {
                ++vi;
                continue;
            }
            // the parent classes implement it, as a committed parent class's abstract method has no such variant
            if (!am.pending_save.insert(*vi).second) {
                // the reference of the vlist entry is released if the variant is already saved
                vi->second->deref();
            }
            vi = am.vlist.erase(vi);
        }
        // as in parseInit() (issue #2741)
        if (am.vlist.empty()) {
            delete i->second;
            erase(i++);
        } else {
            ++i;
        }
    }
}

#ifdef DEBUG
namespace {
//! a test hook of the resolution of the abstract methods of a class by QoreClass::runtimeResolveAbstractMethods()
//! (qore#7993), called with the class and a phase: 1 in qore_class_private::runtimeUpdateAbstractAncestors() after the
//! inheritance list of a method is cleared and before it is built again (with the lock of the registry of the data
//! held), 2 when a call that must resolve finds the lock of the registry of the data held by another thread, before it
//! waits for it; see qore_dbg_set_abstract_resolve_hook()
std::atomic<void (*)(const QoreClass*, int)> abstract_resolve_hook{nullptr};
//! the number of threads in the resolution of the abstract methods of a class (qore#7993)
std::atomic<int64> abstract_resolve_inside{0};
//! the number of the writes of the resolutions to the data of classes: the inheritance lists built again and the
//! abstract variants resolved (qore#7993)
std::atomic<int64> abstract_resolve_writes{0};
//! the number of the resolutions of the abstract methods of classes made by QoreClass::runtimeResolveAbstractMethods()
//! (qore#7993)
std::atomic<int64> abstract_resolve_count{0};

void qore_class_abstract_resolve_test_hook(const QoreClass* qc, int phase) {
    if (void (*hook)(const QoreClass*, int) = abstract_resolve_hook.load(std::memory_order_acquire)) {
        hook(qc, phase);
    }
}

void qore_class_abstract_resolve_write() {
    abstract_resolve_writes.fetch_add(1, std::memory_order_relaxed);
}

//! counts the threads in a resolution (abstract_resolve_inside) while it exists
class AbstractResolveInsideHelper {
public:
    AbstractResolveInsideHelper() {
        abstract_resolve_inside.fetch_add(1, std::memory_order_acq_rel);
        abstract_resolve_count.fetch_add(1, std::memory_order_relaxed);
    }
    ~AbstractResolveInsideHelper() {
        abstract_resolve_inside.fetch_sub(1, std::memory_order_acq_rel);
    }
    AbstractResolveInsideHelper(const AbstractResolveInsideHelper&) = delete;
    AbstractResolveInsideHelper& operator=(const AbstractResolveInsideHelper&) = delete;
};
}

//! the number of the calls of QoreClass::setSystem() that wrote the flags of a class (qore#7993)
static std::atomic<int64> class_system_writes{0};

//! returns the number of the calls of QoreClass::setSystem() that wrote the flags of a class (qore#7993); debug builds
//! only, for tests (see dlsym())
extern "C" DLLEXPORT int64 qore_dbg_class_system_writes() {
    return class_system_writes.load(std::memory_order_relaxed);
}

//! sets the test hook of the resolution of the abstract methods of classes by
//! QoreClass::runtimeResolveAbstractMethods() (qore#7993); debug builds only, looked up by test modules with dlsym()
/** In phase 1, the hook is called with the lock of the registry of the data of classes held: it must not register,
    complete, copy nor destroy classes, nor resolve the abstract methods of another class, but it can wait for other
    threads that call QoreClass::runtimeResolveAbstractMethods() (which call it in phase 2 before they wait for the
    lock); in phase 2 it holds no lock
*/
extern "C" DLLEXPORT void qore_dbg_set_abstract_resolve_hook(void (*hook)(const QoreClass*, int)) {
    abstract_resolve_hook.store(hook, std::memory_order_release);
}

//! returns the counters of the resolutions of the abstract methods of classes (qore#7993): the number of threads in a
//! resolution, the number of writes of the resolutions (inheritance lists built again, abstract variants resolved) and
//! the number of resolutions; debug builds only, for tests (see dlsym())
extern "C" DLLEXPORT void qore_dbg_abstract_resolve_counters(int64* inside, int64* writes, int64* resolutions) {
    *inside = abstract_resolve_inside.load(std::memory_order_acquire);
    *writes = abstract_resolve_writes.load(std::memory_order_relaxed);
    *resolutions = abstract_resolve_count.load(std::memory_order_relaxed);
}
#endif

#ifdef DEBUG
namespace {
//! the fault point of the resolution of the abstract methods of a class that fails (with std::bad_alloc) in the current
//! thread, or 0 (qore#7993); see qore_dbg_set_abstract_resolve_fault()
thread_local int abstract_resolve_fault_step = 0;
//! the number of fault points of the resolutions reached in the current thread since the fault was armed
thread_local int abstract_resolve_fault_count = 0;

void qore_class_abstract_resolve_fault_point() {
    if (abstract_resolve_fault_step && ++abstract_resolve_fault_count == abstract_resolve_fault_step) {
        throw std::bad_alloc();
    }
}
}

//! arms the fault point \a step (1 for the first one, 0 to disarm) of the resolutions of the abstract methods of
//! classes in the current thread (qore#7993); returns the number of fault points reached since it was last armed;
//! debug builds only, looked up by test modules with dlsym()
extern "C" DLLEXPORT int qore_dbg_set_abstract_resolve_fault(int step) {
    int rv = abstract_resolve_fault_count;
    abstract_resolve_fault_step = step;
    abstract_resolve_fault_count = 0;
    return rv;
}
#define ABSTRACT_RESOLVE_FAULT_POINT() qore_class_abstract_resolve_fault_point()
#else
#define ABSTRACT_RESOLVE_FAULT_POINT()
#endif

//! returns a new method of the class \a qc, not added to it, for the abstract variants of the name that the resolution
//! of its abstract methods implements with the variants of its parent classes (issue #6161)
static QoreMethod* new_resolution_method(qore_class_private& qc, const char* name) {
    MethodFunctionBase* f = new NormalUserMethod(qc.cls, name);
    try {
        return new QoreMethod(qc.cls, f, false);
    } catch (...) {
        f->deref();
        throw;
    }
}

// runtime version of parseInit() for classes created dynamically (e.g., JNI classes)
// issue #5056: allows abstract method resolution for classes created at runtime
unsigned AbstractMethodMap::runtimeInit(qore_class_private& qc, BCList* scl) {
    //printd(5, "AbstractMethodMap::runtimeInit() this: %p cname: %s scl: %p ae: %d\n", this, qc.name.c_str(), scl,
    //    empty());
    // the methods of a published class and their inheritance lists are read without a lock: it is resolved in a copy of
    // its map of abstract methods (qore_class_private::stagedResolveAbstract(), qore#7702)
    assert(!qc.isReachable());
    // the methods that the parent classes created by resolving abstract methods are in the inheritance lists of the
    // class's methods (qore#7307); setting abstract_method_created changes the resolutions of the subclasses, which
    // check it in all their ancestors (qore#7993)
    qc.runtimeUpdateAbstractAncestors();
    // the first variant resolved increments the generation of the class (once), after it is replaced: the subclasses
    // are resolved again with the change
    unsigned bumps = 0;
    bool resolved_variant = false;
    // the access of the ancestors is computed once for the methods created (qore#7410)
    AncestorAccessCache ancestor_access;
    for (amap_t::iterator i = begin(), e = end(); i != e;) {
        for (vmap_t::iterator vi = i->second->vlist.begin(), ve = i->second->vlist.end(); vi != ve;) {
            // if there is a matching non-abstract variant in any parent class, then move the variant from vlist to
            // pending_save
            ClassAccess va = Public;
            MethodVariantBase* v = scl->runtimeMatchNonAbstractVariant(i->first, vi->second, relaxed_match, va);
            if (!v) {
                // also check the class's own local methods for a matching non-abstract variant;
                // this handles the case where initializeBuiltin() merged abstract variants from
                // parents before local methods were added (e.g. JNI classes where methods are
                // populated after class initialization to support recursive class loading)
                QoreMethod* m = qc.findLocalCommittedMethod(i->first.c_str());
                if (m) {
                    MethodFunctionBase* f = qore_method_private::get(*m)->getFunction();
                    v = f->runtimeHasVariantWithSignature(vi->second, relaxed_match);
                    if (v && v->isAbstract()) {
                        v = nullptr;
                    }
                    if (v) {
                        va = v->getAccess();
                    }
                }
            }
            if (v) {
                // as in parseInit() (qore#7277)
                abstract_variant_restrict_access(va, v, vi->second, qc, i->first.c_str());
                const char* sig = vi->second->getAbstractSignature();
                // a failure (std::bad_alloc) leaves the abstract variant pending, so that a resolution made again
                // finds it again, and leaves no reference unbalanced: the variant is recorded as resolved first, with
                // a reference of its own (the map is keyed by its signature: a resolution made again finds it
                // there), and removed from the list of pending variants last, with the reference of that list
                std::pair<vmap_t::iterator, bool> saved
                    = i->second->pending_save.insert(vmap_t::value_type(sig, vi->second));
                if (saved.second) {
                    vi->second->ref();
                }
                ABSTRACT_RESOLVE_FAULT_POINT();
#ifdef DEBUG
                qore_class_abstract_resolve_write();
#endif
                // replace abstract variant - create local method if needed
                QoreMethod* m = qc.findLocalCommittedMethod(i->first.c_str());
                if (!m) {
                    // the method is built completely before it is added to the class: a failure leaves nothing in the
                    // class and frees the method
                    std::unique_ptr<QoreMethod> nm(new_resolution_method(qc, i->first.c_str()));
                    ABSTRACT_RESOLVE_FAULT_POINT();
                    // the method of the class also has the variants that the parent classes define: the concrete
                    // variants of the class that declares the abstract variant are found through it (issue #6161)
                    scl->addAncestors(nm.get(), &ancestor_access);
                    ABSTRACT_RESOLVE_FAULT_POINT();
                    qore_method_private::get(*nm)->getFunction()->replaceAbstractVariant(v, va);
                    ABSTRACT_RESOLVE_FAULT_POINT();
                    qc.hm[nm->getName()] = nm.get();
                    m = nm.release();
                    // as in parseInit() (qore#7307)
                    qc.abstract_method_created = true;
                } else {
                    qore_method_private::get(*m)->getFunction()->replaceAbstractVariant(v, va);
                }
                ABSTRACT_RESOLVE_FAULT_POINT();
                // no allocation from here on
                vmap_t::iterator ti = vi++;
                ti->second->deref();
                i->second->vlist.erase(ti);
                if (!resolved_variant) {
                    resolved_variant = true;
                    qc.bumpAbstractGeneration();
                    ++bumps;
                }
                continue;
            }
            ++vi;
        }
        // issue #2741: remove the abstract method if there are no more abstract variants
        if (i->second->vlist.empty()) {
            delete i->second;
            erase(i++);
        } else {
            ++i;
        }
    }
    return bumps;
}

void AbstractMethodMap::parseAddAbstractVariant(const char* name, MethodVariantBase* f) {
    amap_t::iterator i = amap_t::find(name);
    if (i == end()) {
        AbstractMethod* m = new AbstractMethod(relaxed_match);
        // already referenced for "normal" insertion, ref again for abstract method insertion
        f->ref();
        const char* sig = f->getAbstractSignature();
        m->vlist.insert(vmap_t::value_type(sig, f));
        printd(5, "AbstractMethodMap::parseAddAbstractVariant(name: '%s', v: %p) this: %p first (%s)\n", name, f,
            this, sig);
        insert(amap_t::value_type(name, m));
        return;
    }
    printd(5, "AbstractMethodMap::parseAddAbstractVariant(name: '%s', v: %p) this: %p additional\n", name, f, this);
    i->second->parseAdd(f);
}

void AbstractMethodMap::parseResolveSignatures(const qore_class_private& qc) {
    for (auto& i : *this) {
        i.second->parseResolveSignatures(qc);
    }
}

void AbstractMethodMap::parseOverrideAbstractVariant(const char* name, MethodVariantBase* f) {
    amap_t::iterator i = amap_t::find(name);
    if (i == end())
        return;
    i->second->parseOverride(f);
}

void AbstractMethodMap::addAbstractVariant(const char* name, MethodVariantBase* f) {
    amap_t::iterator i = amap_t::find(name);
    if (i == end()) {
        AbstractMethod* m = new AbstractMethod(relaxed_match);
        // already referenced for "normal" insertion, ref again for abstract method insertion
        f->ref();
        m->vlist.insert(vmap_t::value_type(f->getAbstractSignature(), f));
        //printd(5, "AbstractMethodMap::addAbstractVariant(name: xxx::%s asig: %s, v: %p) this: %p (new)\n", name,
        //    f->getAbstractSignature(), f, this);
        insert(amap_t::value_type(name, m));
        return;
    }
    //printd(5, "AbstractMethodMap::addAbstractVariant(name: xxx::%s asig: %s, v: %p) this: %p\n", name,
    //    f->getAbstractSignature(), f, this);
    i->second->add(f);
}

void AbstractMethodMap::overrideAbstractVariant(const char* name, MethodVariantBase* f) {
    amap_t::iterator i = amap_t::find(name);
    if (i == end()) {
        return;
    }
    i->second->override(f);
    if (i->second->empty()) {
        delete i->second;
        erase(i);
    }
}

DLLLOCAL QoreStringNode* AbstractMethodMap::checkAbstract(const char* name) const {
    if (empty())
        return nullptr;

    QoreStringNode* desc = nullptr;
    for (auto& i : *this) {
        AbstractMethod::checkAbstract(name, i.first.c_str(), i.second->vlist, desc);
    }

    //printd(5, "AbstractMethodMap::parseCheckAbstract() class: %s desc: %p (%s)\n", name, desc, desc ? desc->getBuffer() : "n/a");
    return desc;
}

int AbstractMethodMap::runtimeCheckInstantiateClass(const char* name, ExceptionSink* xsink) const {
    QoreStringNode* desc = checkAbstract(name);
    if (desc) {
        xsink->raiseException("ABSTRACT-CLASS-ERROR", desc);
        return -1;
    }
    return 0;
}

// we check if there are any abstract method variants still in the committed lists
void AbstractMethodMap::parseCheckAbstractNew(const QoreProgramLocation* loc, const char* name) const {
    QoreStringNode* desc = checkAbstract(name);
    if (desc)
        parseException(*loc, "ABSTRACT-CLASS-ERROR", desc);
}

// FIXME: check private method variant access at runtime

struct SelfLocalVarParseHelper {
    DLLLOCAL SelfLocalVarParseHelper(LocalVar* selfid) { push_local_var(selfid, &loc_builtin); }
    DLLLOCAL ~SelfLocalVarParseHelper() { pop_local_var(); }
};

void raise_nonexistent_method_call_warning(const QoreProgramLocation* loc, const QoreClass* qc, const char* method) {
    qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_NONEXISTENT_METHOD_CALL,
        "NON-EXISTENT-METHOD-CALL", "call to non-existent method '%s::%s()'; this call will be evaluated at "
        "run-time, so if the method is called on an object of a subclass that implements this method, then it could "
        "be a valid call, however in any other case it will result in a run-time exception.  To avoid seeing this "
        "warning, use the cast<> operator (note that if the cast is invalid at run-time, a run-time exception will "
        "be raised) or turn off the warning by using '%%disable-warning non-existent-method-call' in your code",
        qc->getName(), method);
}

class VRMutexHelper {
private:
    VRMutex* m;

public:
    DLLLOCAL VRMutexHelper(VRMutex* n_m, ExceptionSink* xsink) : m(n_m) {
        if (m && m->enter(xsink))
            m = nullptr;
    }
    DLLLOCAL ~VRMutexHelper() {
        if (m)
            m->exit();
    }
    DLLLOCAL operator bool() const { return m != nullptr; }
};

//! the owner of the classes that the current thread creates, set by QoreClassOwnerModuleHelper (qore#7858)
static thread_local const char* qore_class_owner_module = nullptr;
//! the module context in which the owner was set: the owner applies only in it
static thread_local const char* qore_class_owner_context = nullptr;
//! the Program in which the owner was set: the owner applies only in it
static thread_local const QoreProgram* qore_class_owner_pgm = nullptr;

QoreClassOwnerModuleHelper::QoreClassOwnerModuleHelper(const char* module_name) noexcept
        : prev(qore_class_owner_module), prev_context(qore_class_owner_context), prev_pgm(qore_class_owner_pgm) {
    // a name that is empty or that contains a character that delimits the references of compiled modules to classes
    // (a newline separates the module from the path, as in @qore-module:<name>\n<path>, and <, > and , delimit them in
    // the signatures of types, as in object<...>) is ignored: the owner that applied before the helper stays
    if (module_name && (!*module_name || strpbrk(module_name, "\n<>,"))) {
        return;
    }
    qore_class_owner_module = module_name;
    qore_class_owner_context = get_module_context_name();
    // a thread that Qore does not know has no Program
    qore_class_owner_pgm = qore_thread_current_program_if_any();
}

QoreClassOwnerModuleHelper::~QoreClassOwnerModuleHelper() noexcept {
    qore_class_owner_module = prev;
    qore_class_owner_context = prev_context;
    qore_class_owner_pgm = prev_pgm;
}

const char* qore_get_new_member_owner_module() {
    const char* ctx = get_module_context_name();
    // the owner applies only in the context in which it was set: a module loaded or a Program parsed in its scope
    // (by code that the module calls) creates its definitions with the module of its own context
    if (qore_class_owner_module && ctx == qore_class_owner_context
            && qore_thread_current_program_if_any() == qore_class_owner_pgm) {
        return qore_class_owner_module;
    }
    return ctx;
}

qore_class_private::qore_class_private(QoreClass* n_cls, std::string&& nme, std::string&& path, int64 dom,
        QoreClassTypeInfo* n_typeInfo)
        : loc(nullptr),
        name(nme),
        path(path),
        cls(n_cls),
        constlist(this),        // constants
        classID(classIDSeq.next()),
        methodID(classID),
        sys(false),
        initialized(false),
        static_init(false),
        parse_init_called(false),
        parse_init_partial_called(false),
        parse_init_constants_called(false),
        pending_has_public_memdecl(false),
        owns_typeinfo(n_typeInfo ? false : true),
        resolve_copy_done(false),
        has_new_user_changes(false),
        owns_ornothingtypeinfo(false),
        pub(false),
        final(false),
        inject(false),
        gate_access(false),
        committed(false),
        parse_resolve_hierarchy(false),
        parse_resolve_class_members(false),
        has_transient_member(false),
        // Default false — host explicitly opts in via Program::importClass(...
        // reexport=True), which calls qore_class_private::setReexport(true)
        // after construction.  Without this initializer the bit-field has
        // indeterminate value and parse-time inheritance picks up garbage.
        reexport(false),
        raw_accepts_parameterized(false),
        raw_construction_defaults_to_auto(false),
        has_public_memdecl(false),
        has_sig_changes(false),
        parse_resolve_abstract(false),
        domain(dom),
        num_methods(0),
        num_user_methods(0),
        num_static_methods(0),
        num_static_user_methods(0),
        typeInfo(n_typeInfo ? n_typeInfo : new QoreClassTypeInfo(cls, name.c_str(), path.c_str(), instance_serial)),
        orNothingTypeInfo(nullptr),
        selfid("self", typeInfo),
        spgm(getProgram()),
        deref_source_program(false) {
    assert(methodID == classID);
    assert(!name.empty());
    assert(n_cls);
    selfid.setSelf();

    if (!n_typeInfo) {
        orNothingTypeInfo = new QoreClassOrNothingTypeInfo(cls, name.c_str(), path.c_str(), instance_serial);
        owns_ornothingtypeinfo = true;
    } else {
        // see if typeinfo already accepts NOTHING
        if (QoreTypeInfo::parseAcceptsReturns(typeInfo, NT_NOTHING)) {
            orNothingTypeInfo = reinterpret_cast<QoreClassOrNothingTypeInfo*>(typeInfo);
        } else {
            orNothingTypeInfo = new QoreClassOrNothingTypeInfo(cls, name.c_str(), path.c_str(), instance_serial);
            owns_ornothingtypeinfo = true;
        }
    }

    // the owner that a binary module gives the classes that it creates (QoreClassOwnerModuleHelper, qore#7858), else
    // the module in whose context the class is created
    const char* mod_name = qore_get_new_member_owner_module();
    if (mod_name) {
        from_module = mod_name;
    }
    // the restriction classes that the runtime of a builtin class enforces: the declaration of the module whose
    // initialization creates the class, 0 otherwise (qore#7832)
    enforced_dom = qore_module_take_ambient_enforced_domains();
    own_uncontrolled = (dom & QDOM_UNCONTROLLED_API) != 0;

    // special handling for pseudo-classes
    if (name[0] == '<') {
        initialized = true;
    }

    //printd(5, "qore_class_private::qore_class_private() this: %p creating '%s' ID:%d cls: %p pub: %d sys: %d\n", this, name.c_str(), classID, cls, pub, sys);
}

#ifdef DEBUG
//! calls the test hook of the import copy constructor (qore#7701); see qore_dbg_set_class_copy_hook()
DLLLOCAL void qore_class_copy_test_hook(const QoreClass* old, int point);
#endif

// only called while the parse lock for the QoreProgram owning "old" is held
qore_class_private::qore_class_private(const qore_class_private& old, qore_ns_private* ns, QoreProgram* spgm,
        const char* new_name, bool inject, const qore_class_private* injectedClass, q_setpub_t set_pub)
        // issue #3179: we force a deep copy of "name" to work around COW issues with std::string with GNU libstdc++ 6+
        : loc(old.loc),
        name(new_name ? new_name : old.name.c_str()),
        path(old.path),
        decl_ns(ns),
        constlist(old.constlist, 0, this),    // committed constants
        member_write_gate(old.member_write_gate),
        member_write_gate_classid(old.member_write_gate_classid),
        variant_callable_check(old.variant_callable_check.load(std::memory_order_acquire)),
        has_member_accessors(old.has_member_accessors.load(std::memory_order_relaxed)),
        serializer(old.serializer),
        deserializer(old.deserializer),
        classID(old.classID),
        methodID(old.methodID),
        sys(old.sys),
        initialized(true),
        static_init(true),
        parse_init_called(false),
        parse_init_partial_called(false),
        parse_init_constants_called(false),
        pending_has_public_memdecl(false),
        owns_typeinfo(false),
        resolve_copy_done(false),
        has_new_user_changes(false),
        owns_ornothingtypeinfo(false),
        pub(set_pub == CSP_UNCHANGED ? old.pub : (set_pub == CSP_SETPUB)),
        final(old.final),
        inject(inject),
        gate_access(old.gate_access),
        committed(true),
        parse_resolve_hierarchy(true),
        parse_resolve_class_members(true),
        has_transient_member(old.has_transient_member),
        // Preserve the source's reexport marker so inheritParseImports's
        // child-Program propagation continues through transitive %requires
        // chains: A → B (via reexport) → C will reach C.
        reexport(old.reexport),
        raw_accepts_parameterized(old.raw_accepts_parameterized),
        raw_construction_defaults_to_auto(old.raw_construction_defaults_to_auto),
        has_public_memdecl(old.has_public_memdecl.load(std::memory_order_relaxed)),
        release_private_data_after_dtors(old.release_private_data_after_dtors.load(std::memory_order_relaxed)),
        ctor_runs_bcl(old.ctor_runs_bcl),
        has_sig_changes(false),
        parse_resolve_abstract(true),
        type_params(old.type_params),
        type_param_bound_types(old.type_param_bound_types),
        type_param_default_types(old.type_param_default_types),
        parameterized_vparents(old.parameterized_vparents),
        domain(old.domain),
        delete_domain(old.delete_domain),
        num_methods(old.num_methods),
        num_user_methods(old.num_user_methods),
        num_static_methods(old.num_static_methods),
        num_static_user_methods(old.num_static_user_methods),
        typeInfo(nullptr),
        orNothingTypeInfo(nullptr),
        injectedClass(injectedClass),
        selfid(old.selfid),
        hash(old.hash),
        ptr(old.ptr),
        // Cross-program imports must hold the source program alive: when this
        // copy lives in a different program from `old.spgm`, downstream code
        // (e.g. module-jni's canonical-classloader cache, consumers calling
        // through the imported class into source-program data) keeps raw
        // pointers into the source, so the source must not be destroyed while
        // the import exists.  In-program copies share the source's lifetime
        // by construction and stay weak (deref_source_program=false) — exactly
        // the existing semantics for namespace-tree copies inside one Program.
        // The reference is taken in the body, where it is released if the copy fails (qore#7708).
        deref_source_program(old.spgm && (old.deref_source_program
                || (ns && ns->getProgram() != old.spgm.load()))),
        sandbox_ctx(old.sandbox_ctx),
        sandbox_private_members(old.sandbox_private_members),
        sandbox_serial_state(old.sandbox_serial_state),
        sandbox_deserial_refused(old.sandbox_deserial_refused),
        from_module(old.from_module),
        enforced_dom(old.enforced_dom),
        own_uncontrolled(old.own_uncontrolled),
        lang(old.lang) {
    // the parts of the copy made so far are released if the constructor fails, as the destructor does not run then,
    // and the source class is left as it was: the new_copy pointers that the copy sets in the source class and in the
    // functions of its methods are restored (qore#7708)
    struct CopyUndo {
        qore_class_private& c;
        const qore_class_private& old;
        //! the new_copy pointer of the source class before the copy, restored if set is true
        QoreClass* old_new_copy;
        bool new_copy_set = false;
        //! the functions of the system constructor and of the methods of the source class whose copy was started and
        //! the new_copy pointers that they had before
        std::vector<std::pair<const MethodFunctionBase*, MethodFunctionBase*>> method_copies;
        bool committed = false;

        CopyUndo(qore_class_private& c, const qore_class_private& old) : c(c), old(old), old_new_copy(old.new_copy) {
        }

        CopyUndo(const CopyUndo&) = delete;
        CopyUndo& operator=(const CopyUndo&) = delete;

        //! runs while the exception of the failed copy unwinds the stack: an exception thrown here would end the
        //! process
        ~CopyUndo() noexcept {
            if (!committed) {
                undo();
            }
        }

        //! releases the parts of the copy in the reverse order of their creation; relinkCopiedAncestry(), which is
        //! called last, undoes its own changes if it fails
        /** Throws nothing: the parts that it frees are released without running Qore code (their values, variants
            and base classes are referenced by the source class too, which outlives the copy), and the purge of the
            types of the copy finds nothing to purge (see below), so it allocates no memory either, but for the release
            of the value of a copied static variable that is an object in a recursive set of the cycle collector (see
            below)
        */
        void undo() noexcept {
            if (!c.vars.empty()) {
                // the copies of the static variables hold references to the values of those of the source class, which
                // holds them as well: releasing them frees nothing and runs no destructor, so no exception sink is
                // needed (an ExceptionSink allocates its private data).  One case can allocate: the release of an
                // object in a recursive set of the cycle collector takes the locking path
                // (RObject::tryFastDeref() returns -1 for it), which can check the set (RSet::canDelete()) and scan
                // a stale set again, and that allocates; an allocation failure there throws from this noexcept
                // function and ends the process.  This is not new: the release made before qore#7708 (in the
                // implicitly noexcept destructor of the copy) was the same
                c.vars.del(nullptr);
            }
            for (hm_method_t* m : {&c.shm, &c.hm}) {
                for (auto& i : *m) {
                    delete i.second;
                }
                m->clear();
            }
            // the method copies are deleted (the copy of the system constructor below): the source functions get the
            // pointers that they had back
            for (auto i = method_copies.rbegin(), e = method_copies.rend(); i != e; ++i) {
                i->first->restoreNewCopy(i->second);
            }
            delete c.scl;
            c.scl = nullptr;
            if (new_copy_set) {
                old.new_copy = old_new_copy;
            }
            delete c.system_constructor;
            c.system_constructor = nullptr;
            if (c.cls) {
                // the class object and the type infos of the copy are new objects, and no derived type is ever made
                // for them while the copy is made: none of the code that runs here derives a type (the copies of the
                // methods share the variants of the source class, those of the members and static variables its
                // types, the base class list its classes), and they are published only with the copy, once the
                // constructor has succeeded; so the purge has nothing to purge, and it then allocates no memory
                const QoreTypeInfo* ti1 = c.owns_typeinfo ? c.typeInfo : nullptr;
                const QoreTypeInfo* ti2 = c.owns_ornothingtypeinfo ? c.orNothingTypeInfo : nullptr;
                assert(!qore_derived_types_keyed(c.cls, ti1, ti2));
                qore_purge_derived_types(c.cls, ti1, ti2);
            }
            if (c.owns_typeinfo) {
                delete c.typeInfo;
                c.typeInfo = nullptr;
                c.owns_typeinfo = false;
            }
            if (c.owns_ornothingtypeinfo) {
                delete c.orNothingTypeInfo;
                c.orNothingTypeInfo = nullptr;
                c.owns_ornothingtypeinfo = false;
            }
            if (c.import_source) {
                c.import_source->deref(false, false, false);
                c.import_source = nullptr;
            }
            if (c.cls) {
                // the class object does not release the private data, which is freed as the constructor failed
                c.cls->priv = nullptr;
                delete c.cls;
                c.cls = nullptr;
            }
            if (c.mud) {
                // the module's code can throw: there is no way to handle its exceptions here
                try {
                    c.mud->doDeref();
                } catch (...) {
                }
                c.mud = nullptr;
            }
            QoreProgram* p = c.spgm.exchange(nullptr);
            if (p) {
                c.releaseSourceProgram(p, nullptr);
            }
        }
    } undo(*this, old);

#ifdef DEBUG
    // a test hook: the class can be completed by another thread after the initializer list has copied its state
    // (qore#7701)
    qore_class_copy_test_hook(old.cls, 1);
#endif

    // the reference to the source Program, released by the destructor (releaseMethodsAndData())
    {
        QoreProgram* p = old.spgm.load();
        this->spgm.store(deref_source_program ? p->programRefSelf() : p, std::memory_order_relaxed);
    }
    // the copy of a class that holds a dependency reference on its source Program holds one of its own (qore#7797);
    // released by releaseSourceProgram() with the reference above
    if (old.dep_source_program && !deref_source_program) {
        if (QoreProgram* p = this->spgm.load()) {
            p->depRef();
            dep_source_program = true;
        }
    }
    if (old.mud) {
        mud = old.mud->copy();
    }
    QORE_CLASS_COPY_FAULT_POINT();
    // the import copy of a builtin class is owned by the importing Program's namespace and freed with it: it is mortal
    // (qore#7540)
    if (old.sys) {
        program_local.store(true, std::memory_order_relaxed);
    }
    // the bare references option of the declaration (issue #3286)
    parse_abr = old.parse_abr;
    QORE_TRACE("qore_class_private::qore_class_private(const qore_class_private& old)");
    // the copy is committed: a later parse must not write its parse state (issue #6106)
    hierarchy_initialized = old.hierarchy_initialized;
    // a copy of a class that belongs to no binary module is not a binary module's class (qore#7533)
    not_module_decl = old.not_module_decl;
    // a copy of a deprecated class is deprecated (qore#95)
    deprecated = old.deprecated;
    if (!old.initialized)
        const_cast<qore_class_private&>(old).initialize();

    if (new_name) {
        size_t i = path.rfind(old.name);
        assert(i != std::string::npos);
        path.replace(i, old.name.length(), new_name);
    }

    // create new class object
    cls = old.cls->copyImport();
    cls->priv = this;
    QORE_CLASS_COPY_FAULT_POINT();

    // a class imported from another Program uses the types of its source, which must not be freed with the source
    // Program (issue #5790)
    if (deref_source_program) {
        old.ref();
        import_source = const_cast<qore_class_private*>(&old);
    }
    QORE_CLASS_COPY_FAULT_POINT();

    printd(5, "qore_class_private::qore_class_private() this: %p creating copy of '%s' (old: '%s') ID:%d cls: %p " \
        "old: %p sys: %d pgm: %p -> %p\n", this, name.c_str(), old.name.c_str(), classID, cls, old.cls, sys,
        old.spgm.load(), this->spgm.load());

    // issue #3368: create new type info objects as the class ptr is derived from the typeInfo object in some cases
    typeInfo = new QoreClassTypeInfo(cls, name.c_str(), path.c_str(), instance_serial);
    owns_typeinfo = true;
    QORE_CLASS_COPY_FAULT_POINT();
    orNothingTypeInfo = new QoreClassOrNothingTypeInfo(cls, name.c_str(), path.c_str(), instance_serial);
    owns_ornothingtypeinfo = true;
    QORE_CLASS_COPY_FAULT_POINT();

    // the copy of a method sets the new_copy pointer of its function first: the pointer that it replaces is saved
    // before, in a list that does not grow while the methods are copied (the system constructor, the methods and the
    // static methods)
    undo.method_copies.reserve((old.system_constructor ? 1 : 0) + old.hm.size() + old.shm.size());
    // returns the copy of a method of the source class
    auto copy_method = [&undo, this] (const QoreMethod* m) -> std::unique_ptr<QoreMethod> {
        const MethodFunctionBase* f = qore_method_private::getMethodFunction(*m);
        undo.method_copies.emplace_back(f, f->getNewCopy());
        return std::unique_ptr<QoreMethod>(qore_method_ops(m).copy(cls));
    };

    if (old.system_constructor) {
        system_constructor = copy_method(old.system_constructor).release();
    }
    QORE_CLASS_COPY_FAULT_POINT();

    // set pointer to new copy
    old.new_copy = cls;
    undo.new_copy_set = true;
    QORE_CLASS_COPY_FAULT_POINT();

    // whether the list of ancestors copied below can lack those of later ancestors (qore#7614): read before it is
    // copied, as the completion publishes the new list before it marks the ancestry final; the list of a copy of a
    // class that was not final then is built again (relinkCopiedAncestry()), also if the class was completed meanwhile
    bool old_ancestry_partial = !old.ancestryFinal();
    // copy parent class list, if any, after new_copy is set in old
    scl = old.scl ? new BCList(*old.scl) : nullptr;
    QORE_CLASS_COPY_FAULT_POINT();
#ifdef DEBUG
    // a test hook: the class can be completed by another thread after its list of ancestors is copied (qore#7701)
    qore_class_copy_test_hook(old.cls, 2);
#endif

    //printd(5, "qore_class_private::qore_class_private() old name: %s (%p) new name: %s (%p)\n", old.name.c_str(), old.name.c_str(), name.c_str(), name.c_str());

    // the copy of a class of another namespace outlives the Program it is in (see ownedByProgram())
    ns_copy = true;
    declaration_owner_known = old.declaration_owner_known;

    // copy methods and maintain method pointers
    for (auto& i : old.hm) {
        std::unique_ptr<QoreMethod> holder = copy_method(i.second);
        QoreMethod*& slot = hm[holder->getName()];
        QoreMethod* nf = slot = holder.release();

        if (i.second == old.constructor)
            constructor  = nf;
        else if (i.second == old.destructor)
            destructor   = nf;
        else if (i.second == old.copyMethod)
            copyMethod   = nf;
        else if (i.second == old.methodGate)
            methodGate   = nf;
        else if (i.second == old.memberGate)
            memberGate   = nf;
        else if (i.second == old.memberNotification)
            memberNotification = nf;
        QORE_CLASS_COPY_FAULT_POINT();
    }

    // Inherited builtin member gates are not entries in the local method map. Base classes
    // keep their method objects alive, just as they do for inherited method dispatch.
    if (!memberGate && old.memberGate && old.memberGate->isBuiltin()) {
        memberGate = old.memberGate;
    }

    // copy static methods
    for (auto& i : old.shm) {
        std::unique_ptr<QoreMethod> holder = copy_method(i.second);
        QoreMethod*& slot = shm[holder->getName()];
        slot = holder.release();
        QORE_CLASS_COPY_FAULT_POINT();
    }

    // adds the copy of a member or of a static variable to its map, which frees it and its name when it is destroyed;
    // they are freed here if they are not added
    auto add_copy = [] (auto& map, const auto& list, const char* name, auto* info) {
        std::unique_ptr<std::remove_pointer_t<decltype(info)>> holder(info);
        char* n = strdup(name);
        if (!n) {
            throw std::bad_alloc();
        }
        try {
            map.addNoCheck(n, info);
        } catch (...) {
            // a member map whose index fails to be updated keeps the entry, which it owns then
            if (list.empty() || list.back().first != n) {
                free(n);
            } else {
                holder.release();
            }
            throw;
        }
        holder.release();
    };

    // whether the members copied below can lack those of later ancestors (qore#7701): read before they are copied;
    // the completion of the class publishes its new members before it marks its data final, so a class seen final
    // here has its complete members
    bool old_data_partial = !old.dataFinal();
    // the abstract methods of a class whose data are final are complete, and are not written any more; those of a
    // class whose data are not final are taken by relinkCopiedData(), under the lock under which they are completed,
    // with the parent classes whose abstract methods the class has not merged yet (qore#7702)
    ahm.relaxed_match = old.ahm.relaxed_match;
    if (!old_data_partial) {
        AbstractMethodMap tmp(old.ahm);
        ahm.swap(tmp);
    }
    // and the flag of members with accessors, which the completion sets before it publishes the members: read again
    // after the data of the class were seen final, as the one copied in the initializer list can be older
    // (the flag copied in the initializer list is marked in member_accessor_check here too)
    if (old.has_member_accessors.load(std::memory_order_relaxed)
            || has_member_accessors.load(std::memory_order_relaxed)) {
        setHasMemberAccessors();
    }
    // copy member list
    for (auto& i : old.members.getList()) {
        add_copy(members, members.getList(), i.first, i.second ? new QoreMemberInfo(*i.second, this) : nullptr);
        QORE_CLASS_COPY_FAULT_POINT();
    }

    // copy static var list
    for (auto& i : old.vars.member_list) {
        i.second->parseInit(i.first);
        QoreVarInfo* vi = i.second ? new QoreVarInfo(*i.second) : nullptr;
        if (vi) {
            // the copy's initializer runs in the Program of the copy's class, which is the source Program of an
            // imported copy (see QoreVarInfo::evalInit())
            vi->decl_cls = this;
        }
        add_copy(vars, vars.member_list, i.first, vi);
        QORE_CLASS_COPY_FAULT_POINT();
    }

    // setup initialization order; from the list of ancestors copied from the source class, in its order (the list is
    // only built again afterwards, by relinkCopiedAncestry(), if the ancestry of the source class is not final)
    if (scl) {
        scl->sml.processMemberInitializationList(members, member_init.list);
    }
    // issue #3368: must add local members to initialization list after parent class members
    addLocalMembersForInit();
    QORE_CLASS_COPY_FAULT_POINT();
    // a copy of a class whose members are frozen is complete when it is made (#6272); a copy whose members can be
    // built again with those of later ancestors has internal entries from the start (qore#7701)
    if (old.members.isFrozen()) {
        members.freeze(old_data_partial);
    }
    // a copy of a reachable class is reachable: a module cannot give it members either (#6422)
    if (old.reachable.load(std::memory_order_acquire)) {
        reachable.store(true, std::memory_order_release);
    }
    // a class whose ancestry is not final gets ancestors later: the copy is registered with the same parent classes
    // (qore#7614); last but for the registration of its data and the reference below, so that the registry never
    // refers to a copy whose construction failed; it undoes the registration if it fails
    if (old_ancestry_partial) {
        relinkCopiedAncestry(old);
    }
    // a class whose data were not final when its members were copied gets the members of its later ancestors: the copy
    // is registered with the same parent classes, or completed at once if they are complete (qore#7701); after the
    // ancestry, from which the member initialization list of a copy completed at once is made; the registration of
    // the ancestry is undone if it fails
    if (old_data_partial) {
        try {
            relinkCopiedData(old);
        } catch (...) {
            dropAncestryLinks();
            throw;
        }
    }
#ifdef DEBUG
    // a copy that is not registered with the registry of the data (whose data were final, or that has no parent
    // classes) is not reachable by other threads yet: both flags of its accessor check agree with its state; a
    // registered copy can be completed by another thread meanwhile, and is checked by relinkCopiedData() under the
    // lock of the registry
    if (!old_data_partial || !scl) {
        assert(dbgCheckAccessorState().empty());
    }
#endif
    undo.committed = true;
    // the class that this class is injected in place of is kept as long as this class: its Program can be deleted
    // first (qore#7664); taken last, as the destructor, which releases it, does not run if the constructor throws
    if (injectedClass) {
        assert(injectedClass != this);
        injectedClass->ref();
    }
}

bool qore_class_private::spansPrograms() const {
    signed char cached = spans_programs_cache.load(std::memory_order_relaxed);
    if (cached) {
        return cached == 2;
    }
    // a walk of the hierarchy with a stack of its own, not a recursion, which the depth of a hierarchy could make
    // exhaust the thread's stack (qore#7539); each class that it decides caches its result, so each is decided once
    struct Frame {
        const qore_class_private* cls;
        size_t next;
        bool rv;
    };
    std::vector<Frame> stack;
    std::unordered_set<const qore_class_private*> on_stack;
    stack.push_back({this, 0, false});
    on_stack.insert(this);
    bool rv = false;
    while (!stack.empty()) {
        Frame& f = stack.back();
        const qore_class_private* cls = f.cls;
        const QoreProgram* own = cls->spgm.load(std::memory_order_acquire);
        bool pushed = false;
        if (!f.rv && cls->scl) {
            while (f.next < cls->scl->size()) {
                BCNode* n = (*cls->scl)[f.next++];
                if (!n->sclass) {
                    continue;
                }
                const qore_class_private* parent = qore_class_private::get(*n->sclass);
                const QoreProgram* parent_pgm = parent->spgm.load(std::memory_order_acquire);
                // only a base class of a module: the code of another Program that is not a module's runs with that
                // Program on the stack, which decides for it
                if (parent_pgm && parent_pgm != own && qore_program_is_module_inline(parent_pgm)) {
                    f.rv = true;
                    break;
                }
                signed char pc = parent->spans_programs_cache.load(std::memory_order_relaxed);
                if (pc) {
                    if (pc == 2) {
                        f.rv = true;
                        break;
                    }
                    continue;
                }
                // a class on the path is its own ancestor (a hierarchy that its parse rejected)
                if (!on_stack.insert(parent).second) {
                    continue;
                }
                stack.push_back({parent, 0, false});
                pushed = true;
                break;
            }
        }
        if (pushed) {
            continue;
        }
        // the class is decided
        bool crv = stack.back().rv;
        cls->spans_programs_cache.store(crv ? 2 : 1, std::memory_order_relaxed);
        on_stack.erase(cls);
        stack.pop_back();
        if (stack.empty()) {
            rv = crv;
        } else if (crv) {
            stack.back().rv = true;
        }
    }
    return rv;
}

//! a node of the cache of runtimeGetContextStorageMembers() (#7180)
struct ContextStorageNode {
    const qore_class_private* ctx;
    qore_class_private::context_storage_list_t list;
    ContextStorageNode* next;
};

//! a node of the cache of runtime_find_context_override() (qore#6798)
/** The result for the method \a w found by a run-time lookup in the class (the object's class) from the code of the
    class context with the serial \a ctx_serial: \a rv, with the access \a access, if the context calls it in place of
    \a w, otherwise nullptr (\a w is called).  The serial identifies the class context for the lifetime of the
    process, also once the class context has been freed and its address reused (see
    qore_class_private::instance_serial), so a node never matches another class context; \a w and \a rv are methods of
    the class's hierarchy or of the live class context that the serial matches
*/
struct ContextOverrideNode {
    uint64_t ctx_serial;
    const QoreMethod* w;
    const QoreMethod* rv;
    ClassAccess access;
    ContextOverrideNode* next;
};

qore_class_private::~qore_class_private() {
    printd(5, "qore_class_private::~qore_class_private() this: %p %s\n", this, name.c_str());
    // the registries of ancestries and of data must not refer to the class any more (qore#7614, qore#7701)
    dropAncestryLinks();
    dropDataLinks();
    // the nodes of the cache of the members that a class context has a storage of (#7180)
    for (ContextStorageNode* n = context_storage_head.load(std::memory_order_relaxed); n;) {
        ContextStorageNode* next = n->next;
        delete n;
        n = next;
    }
    releaseMethodsAndData(false);
    // the dependency reference to the Program that owned the namespace of the class (qore#8155)
    if (QoreProgram* p = ns_pgm_dep.exchange(nullptr, std::memory_order_acq_rel)) {
        p->depDeref();
    }

    // the placeholder class of a pending class: the records that name its types are removed before they are freed
    // (qore#7703)
    if (pending_placeholder) {
        qore_pending_placeholder_destroyed(this);
    }

    // the next class allocated can reuse these addresses and this class's
    qore_purge_derived_types(cls, owns_typeinfo ? typeInfo : nullptr,
        owns_ornothingtypeinfo ? orNothingTypeInfo : nullptr);

    if (owns_typeinfo)
        delete typeInfo;

    if (owns_ornothingtypeinfo)
        delete orNothingTypeInfo;

    if (mud) {
        try {
            mud->doDeref();
        } catch (AbstractException& e) {
            // there is currently no way to handle these exceptions
#ifdef DEBUG
            // this will result in the exception being printed out on the console
            ExceptionSink xsink;
            e.convert(&xsink);
#endif
        }
    }

    // the base classes, the source and the injected class that the class held without a reference as a member of a
    // group are referenced again, as they are released below (qore#8817)
    qore_type_owner_destroying(&type_owner);

    // the base classes are kept by a retired class, as the type checks of its types read them (issue #5790)
    delete scl;
    scl = nullptr;

    // the source of an imported class is released after its types are no longer used (issue #5790)
    if (import_source) {
        import_source->deref(false, false, false);
    }

    // the class that this class is injected in place of is released with this class, not when it is retired: the
    // type checks of a retired class still compare it with that class (qore#7664)
    if (injectedClass) {
        const_cast<qore_class_private*>(injectedClass)->deref(false, false, false);
    }

    // the declarations named by this class's types are no longer kept for it
    qore_type_owner_destroyed(&type_owner);
}

void qore_class_private::releaseMethodsAndData(bool retiring) {
    // dispatch caches keyed by this class's address, its methods or its types must miss from now on, before the
    // memory can be reused for another class
    qore_bump_method_dispatch_epoch();

    {
        QoreProgram* p = spgm.exchange(nullptr);
        if (p) {
            releaseSourceProgram(p, nullptr);
        }
    }
    //assert(!spgm);

    // a class being retired can be referenced by code that reached it through a derived type (ex: the reflection
    // API, issue #5790); such code does not use what is released here
    assert(retiring || !refs.reference_count());
    assert(!var_refs.reference_count());
    assert(var_ref_wrappers.empty());
    assert(!data_refs.reference_count());
    assert(!const_refs.reference_count());

    if (!vars.empty()) {
        vars.del();
    }

    // release the key-value data set after the values of the static variables were released, by a destructor that
    // their release ran, for example; exceptions raised by destructors are reported when the sink goes out of scope
    if (!kvmap.empty()) {
        ExceptionSink xsink;
        for (auto& i : kvmap) {
            i.second.discard(&xsink);
        }
        kvmap.clear();
    }

    // the cache of the methods that class contexts call in place of the methods found, which names methods of the
    // class's hierarchy (qore#6798)
    for (ContextOverrideNode* n = context_override_head.exchange(nullptr, std::memory_order_acquire); n;) {
        ContextOverrideNode* next = n->next;
        delete n;
        n = next;
    }

    // delete normal methods
    for (auto& i : hm) {
        //printd(5, "qore_class_private::~qore_class_private() deleting method %p %s::%s()\n", m, name, m->getName());
        delete i.second;
    }
    hm.clear();

    // delete static methods
    for (auto& i : shm) {
        //printd(5, "qore_class_private::~qore_class_private() deleting static method %p %s::%s()\n", m, name, m->getName());
        delete i.second;
    }
    shm.clear();

    delete system_constructor;
    system_constructor = nullptr;
}

__attribute__((noinline)) void qore_class_private::derefLast(bool in_del) {
    // a class whose types are still named is retired, not freed (issue #5790); not possible when the class object is
    // being deleted
    if (!in_del && qore_type_owner_released(&type_owner)) {
        return;
    }
    // no mortal derived type is built on a class deleted with its class object: they keep it (issue #6419)
    assert(!in_del || !qore_type_owner_has_derived_types(&type_owner));
    // remove the private data pointer, delete the class object, then delete ourselves
    cls->priv = nullptr;
    if (!in_del) {
        delete cls;
    }

    // delete all linked QoreClass objects
    for (auto& i : qcrefs) {
        i.first->priv = nullptr;
        delete i.first;
    }

    delete this;
}

void qore_class_private::retireTypeOwner() {
    printd(5, "qore_class_private::retireTypeOwner() this: %p %s\n", this, name.c_str());
    // a retired class has no namespace and no reader of it (no object, no copy, no call): it releases the dependency
    // reference to the Program that owned its namespace now, not at library cleanup (qore#8155)
    if (QoreProgram* p = ns_pgm_dep.exchange(nullptr, std::memory_order_acq_rel)) {
        assert(!decl_ns.load(std::memory_order_relaxed));
        ns_pgm.store(nullptr, std::memory_order_release);
        ns_owner_state.store(NSO_UNKNOWN, std::memory_order_release);
        p->depDeref();
    }
    // a retired class is never completed: the registries of ancestries and of data must not refer to it any more
    // (qore#7614, qore#7701)
    dropAncestryLinks();
    dropDataLinks();
    // what the type checks of the class's types read is kept; see the header
    releaseMethodsAndData(true);
    constlist.reset();
    members.clearAndFree();
    member_init_cur.store(&member_init, std::memory_order_relaxed);
    member_init_gens.clear();
    member_init.list.clear();
    for (auto& i : ahm) {
        delete i.second;
    }
    ahm.clear();
    if (mud) {
        try {
            mud->doDeref();
        } catch (AbstractException& e) {
#ifdef DEBUG
            ExceptionSink xsink;
            e.convert(&xsink);
#endif
        }
        mud = nullptr;
    }
}

template <typename F>
void qore_class_private::forEachTypeOwnerType(F&& f) const {
    // the bounds and defaults of the type parameters, which the tombstone of the class is made from (issue #6419)
    for (const type_vec_t* v : {&type_param_bound_types, &type_param_default_types}) {
        for (const QoreTypeInfo* ti : *v) {
            f(ti);
        }
    }
    for (auto& i : members.getList()) {
        if (i.second) {
            f(i.second->getTypeInfo());
        }
    }
    for (auto& i : vars.member_list) {
        if (i.second) {
            f(i.second->getTypeInfo());
        }
    }
    for (const hm_method_t* m : {&hm, &shm}) {
        for (auto& i : *m) {
            QoreFunctionIterator fi(*qore_method_private::get(*i.second)->getFunction());
            while (fi.next()) {
                const AbstractFunctionSignature* sig = fi.getVariant()->getSignature();
                if (!sig) {
                    continue;
                }
                f(sig->getReturnTypeInfo());
                for (unsigned p = 0; p < sig->numParams(); ++p) {
                    f(sig->getParamTypeInfo(p));
                }
            }
        }
    }
}

void qore_class_private::getTypeOwnerNames(std::vector<QoreTypeOwner*>& names) const {
    forEachTypeOwnerType([this, &names] (const QoreTypeInfo* ti) {
        qore_type_owner_add_name(names, ti, &type_owner);
    });
    // the declarations of the types of the initializers (issue #6419)
    auto add_init = [this, &names] (const QoreMemberInfoBase* m) {
        for (QoreTypeOwner* o : m->init_base_owners) {
            if (o != &type_owner) {
                names.push_back(o);
            }
        }
    };
    for (auto& i : members.getList()) {
        if (i.second) {
            add_init(i.second);
        }
    }
    for (auto& i : vars.member_list) {
        if (i.second) {
            add_init(i.second);
        }
    }
}

void qore_class_private::getTypeOwnerModuleSignatureNames(std::vector<QoreTypeOwner*>& names) const {
    assert(isTypeOwnerModule());
    // the method maps of a builtin class are read without a lock, as every method lookup of the class reads them
    auto add = [&names] (const QoreTypeInfo* ti) {
        qore_type_owner_add_module_names(names, ti);
    };
    forEachTypeOwnerType(add);
    // the base classes are held by the class (getTypeOwnerHeldRefs()); the signatures of the module ones are read
    // with its own (an inherited method called through it); a base class of the static system namespace names only
    // its declarations (qore#7533)
    if (scl) {
        for (auto& i : scl->sml.view()) {
            const qore_class_private* bp = i.first->priv;
            if (bp->isTypeOwnerModule()) {
                bp->forEachTypeOwnerType(add);
            }
        }
    }
}

void qore_class_private::freeTypeOwner() {
    assert(!refs.reference_count());
    cls->priv = nullptr;
    delete cls;
    for (auto& i : qcrefs) {
        i.first->priv = nullptr;
        delete i.first;
    }
    delete this;
}

void qore_class_private::addBuiltinStaticVar(const char* vname, QoreValue value, ClassAccess access, const QoreTypeInfo* vTypeInfo) {
    assert(!vars.inList(vname));

    if (!sys) {
        sys = committed = true;
    }
    if (!has_sig_changes) {
        has_sig_changes = true;
    }

    std::unique_ptr<QoreVarInfo> vi(new QoreVarInfo(&loc_builtin, vTypeInfo, nullptr, value, access));
    vi->builtin_value = true;
    vi->initBuiltin();
    vars.addNoCheck(strdup(vname), vi.release());
}

void qore_class_private::addBuiltinStaticVarWithAccessors(const char* vname, ClassAccess access,
        const QoreTypeInfo* vTypeInfo, q_static_var_get_t get, q_static_var_set_t set, const void* ptr,
        q_static_var_del_t del) {
    assert(!vars.inList(vname));
    assert(get && set);

    if (!sys) {
        sys = committed = true;
    }
    if (!has_sig_changes) {
        has_sig_changes = true;
    }

    std::unique_ptr<QoreVarInfo> vi(new QoreVarInfo(&loc_builtin, vTypeInfo, nullptr, QoreValue(), access));
    vi->builtin_value = true;
    vi->initBuiltin();
    // the value is read from and written to the module's storage, so the variable holds no value of its own
    vi->eval_init = true;
    vi->get_cb = get;
    vi->set_cb = set;
    vi->del_cb = del;
    vi->cb_data = ptr;
    vi->cb_cls = cls;
    vars.addNoCheck(strdup(vname), vi.release());
}

const QoreMethod* qore_class_private::doParseMethodAccess(const QoreMethod* m, const qore_class_private* class_ctx) {
   assert(m);
   ClassAccess ma = qore_method_private::getAccess(*m);
   return ((ma == Public) || ((ma == Private && class_ctx))) ? m : 0;
}

int qore_class_private::initialize() {
    //printd(5, "qore_class_private::initialize() this: %p '%s' initialized: %d scl: %p\n", this, name.c_str(), initialized, scl);
    if (initialized || sys) {
        return 0;
    }

    return initializeIntern();
}

// issue #2657: initialize class hierarchy first before initializing code and members
int qore_class_private::initializeHierarchy(qcp_set_t& qcp_set) {
    assert(scl);
    // the hierarchy of a class is initialized once, not again for each subclass: its base classes and the
    // inheritance lists of its methods are already set up, and it is not part of a circular hierarchy (issue #6106)
    if (hierarchy_initialized) {
        return 0;
    }
    QORE_CLASS_HIERARCHY_STEP();
    // the hierarchy is initialized recursively from each class to its most distant base class: a long chain of
    // inheritance stops while enough stack remains (issue #6047)
    if (parse_check_stack(loc) || scl->initializeHierarchy(cls, qcp_set)) {
        initialized = true;
        return -1;
    }

    // the access of the ancestors is computed once for the lists of the methods (qore#7410)
    AncestorAccessCache ancestor_access;
    // setup inheritance list for new methods
    for (auto& i : hm) {
        bool is_new = i.second->priv->func->committedEmpty();

        //printd(5, "class_private::initializeHierarchy() this: %p %s::%s is_new: %d cs: %d (%s)\n",
        //    this, name.c_str(), i->first.c_str(), is_new, checkSpecial(i->second->getName()), i->second->getName());

        if (is_new && !checkSpecial(i.second->getName())) {
            parseAddAncestors(i.second, &ancestor_access);
        }
    }

    // setup inheritance list for new static methods
    for (auto& i : shm) {
        bool is_new = i.second->priv->func->committedEmpty();
        if (is_new) {
            parseAddStaticAncestors(i.second, &ancestor_access);
        }
    }

    // a committed or builtin class can be in use by other threads, so its parse state is never written here; one
    // with a base class that could not be resolved, or with a base class that is initialized again for this reason,
    // is initialized again, so that the error is reported again for each subclass, as before
    if (!committed && !sys) {
        bool resolved = true;
        bool internal = false;
        for (auto& i : *scl) {
            const qore_class_private* bc = i->sclass ? i->sclass->priv : nullptr;
            if (!bc || (bc->scl && !bc->hierarchy_initialized && !bc->committed && !bc->sys)) {
                resolved = false;
                break;
            }
            internal = internal || i->access == Internal || (bc->scl && bc->scl->has_internal_inheritance);
        }
        if (resolved) {
            scl->has_internal_inheritance = internal;
            hierarchy_initialized = true;
        }
    }
    return 0;
}

bool qore_class_private::checkInheritedInternalMemberContext(const qore_class_private* class_ctx,
        const qore_class_private* decl) const {
    if (class_ctx == this) {
        return true;
    }
    // the classes by identity, never by name and signature (qore#7036)
    ClassAccess ca;
    return getAccessClass(*class_ctx, ca) && (!decl || class_ctx == decl || class_ctx->getAccessClass(*decl, ca));
}

bool qore_class_private::runtimeCanUseMember(const char* mem, const qore_class_private* class_ctx) const {
    const QoreMemberInfo* info = runtimeGetMemberInfo(mem, class_ctx);
    return !info || runtimeCheckMemberAccess(info, class_ctx);
}

bool qore_class_private::runtimeCheckMemberAccessContext(const QoreMemberInfo* info,
        const qore_class_private* class_ctx) const {
    // a class that sandboxed code declared cannot use the private members of a class that trusted code declared, on
    // any object (qore#6843); only a class context that sandboxed code declared is checked further
    if (class_ctx->sandbox_ctx && info->declaredNonPublic()
            && sandboxDeniesPrivateAccess(info->getClass(), class_ctx)) {
        return false;
    }
    // the context of the code of a class imported into a child Program is the class it was parsed in, a copy of the
    // declaration of this class (qore#6671)
    if (isClassContext(class_ctx)) {
        return true;
    }
    if (info->access == Internal) {
        return info->local() || checkInheritedInternalMemberContext(class_ctx, info->getClass());
    }
    // a private member is reachable only from the class that declares it and its subclasses, as a private method is
    // (issue #6760); a member that is not accessible in this class (Inaccessible) is used only through the storage
    // that the class context has for it (getClassContext()), which runtimeGetMemberInfo() checked
    if (info->access != Private) {
        return true;
    }
    return checkPrivateMemberContext(class_ctx, info->getClass());
}

bool qore_class_private::runtimeHasMemberStorageContext(const char* mem,
        const qore_class_private* class_ctx) const {
    const QoreMemberInfo* info = members.find(mem);
    return info && info->getClassContext(class_ctx);
}

bool qore_class_private::checkPrivateMemberContext(const qore_class_private* class_ctx,
        const qore_class_private* decl) {
    if (!decl) {
        return true;
    }
    // the classes by identity, never by name and signature (qore#7036)
    ClassAccess ca;
    return class_ctx->getAccessClass(*decl, ca) != nullptr;
}

int qore_class_private::initializeMembers() {
    // nothing is resolved again for a committed user class (see parseInitPartial())
    if (!parse_resolve_class_members && !(committed && !sys)) {
        parse_resolve_class_members = true;

        if (scl) {
            // recurses to the base classes that are not yet initialized (see initializeHierarchy())
            if (parse_check_stack(loc)) {
                return -1;
            }
            return scl->initializeMembers(cls);
        }
    }
    return 0;
}

// process signature entries for base classes
/** The type of a generic parent class is named with the namespace paths of its type arguments
    (QoreTypeInfo::getPath()), so that subclasses of the same generic class with type arguments of the same name in
    different namespaces have different signatures (qore#7457)
*/
static void do_sig(QoreString& csig, BCNode& n) {
    qore_class_private* qc = qore_class_private::get(*n.sclass);
    csig.sprintf("inherits %s %s ", privpub(n.getAccess()),
        n.type_info ? QoreTypeInfo::getPath(n.type_info) : qc->name.c_str());
    SignatureHash& h = qc->hash;
    if (h) {
        csig.concat('[');
        h.toString(csig);
        csig.concat("]\n");
    } else {
        csig.sprintf("{%d}\n", qc->classID);
    }
}

// process signature entries for class members
/** The type is the resolved declared type, with the namespace paths of the classes, hashdecls and enums that it names
    (QoreTypeInfo::getPath(), as in the parameter types of method signatures): the same declaration has the same type
    string in every Program, and declarations that differ in a member type have different signatures (qore#7457)
*/
static void do_sig(QoreString& csig, const QoreMemberMap::member_list_element_t& i) {
    assert(i.second);
    if (!i.second->local()) {
        return;
    }

    csig.sprintf("%s mem %s %s %s\n", privpub(i.second->access), QoreTypeInfo::getPath(i.second->getTypeInfo()),
        i.first, i.second->exp.getTypeName());
}

// process signature entries for class static vars
/** The type is the resolved declared type with namespace paths, as for members (qore#7457)
*/
static void do_sig(QoreString& csig, const QoreVarMap::member_list_element_t& i) {
    assert(i.second);
    csig.sprintf("%s var %s %s %s\n", privpub(i.second->access), QoreTypeInfo::getPath(i.second->getTypeInfo()),
        i.first, i.second->exp.getTypeName());
}

// process signature entries for the methods of a method map
/** The methods are added in the order of their names, and the variants of a method in the order of its variant list
    (that of their declarations), so that the signature depends only on the declarations, not on the iteration order
    of the method map (a hash map whose order depends on its hash function and bucket count) (qore#7458)
*/
static void do_method_sigs(QoreString& csig, const hm_method_t& m, const char* mod) {
    std::vector<const hm_method_t::value_type*> v;
    v.reserve(m.size());
    for (auto& i : m) {
        v.push_back(&i);
    }
    std::sort(v.begin(), v.end(), [](const hm_method_t::value_type* a, const hm_method_t::value_type* b) {
        return a->first < b->first;
    });
    for (const hm_method_t::value_type* i : v) {
        qore_method_private::get(*i->second)->getFunction()->parseSignatures(csig, mod);
    }
}

// process signature entries for class constants
static void do_sig(QoreString& csig, ConstantList& clist) {
    ConstantListIterator cli(clist);
    while (cli.next())
        csig.sprintf("%s const %s %s\n", privpub(cli.getAccess()), cli.getName().c_str(), cli.getValue().getTypeName());
}

// Called before publication from source parsing, builtin member initialization, and AOT class commit.
static void inherit_builtin_member_gates(qore_class_private& cls, const qore_class_private& base) {
    // the functional domains that deleting an object needs (qore#9125)
    cls.delete_domain |= base.delete_domain;
    if (!cls.member_write_gate && base.member_write_gate) {
        cls.member_write_gate = base.member_write_gate;
        cls.member_write_gate_classid = base.member_write_gate_classid;
    }
    // Notifications and user-defined gates retain their existing non-inherited semantics.
    if (!cls.parseHasMemberGate() && base.memberGate && base.memberGate->isBuiltin()) {
        cls.memberGate = base.memberGate;
    }
}

// the class with an accessible constant with the name that "Class::name" or the unscoped name finds, as
// qore_class_private::parseFindConstantValueIntern() does, without initializing any constant; \a top is true when the
// name is used in this class: then its private:internal constants and parent classes are visible
const qore_class_private* qore_class_private::parseFindConstantOwnerNoInit(const char* cname, bool top) const {
    std::vector<const qore_class_private*> seen;
    return parseFindConstantOwnerNoInit(cname, top, seen);
}

const qore_class_private* qore_class_private::parseFindConstantOwnerNoInit(const char* cname, bool top,
        std::vector<const qore_class_private*>& seen) const {
    // a class reached again through another path of a diamond gives the same result (the first path wins)
    if (!top) {
        if (std::find(seen.begin(), seen.end(), this) != seen.end()) {
            return nullptr;
        }
        seen.push_back(this);
    }
    const ConstantEntry* ce = constlist.findEntry(cname);
    if (ce && (top || ce->getAccess() < Internal)) {
        return this;
    }
    if (scl && scl->valid) {
        for (auto& i : *scl) {
            if (!i->sclass || (i->access >= Internal && !top)) {
                continue;
            }
            if (const qore_class_private* owner = i->sclass->priv->parseFindConstantOwnerNoInit(cname, false,
                    seen)) {
                return owner;
            }
        }
    }
    return nullptr;
}

// the kinds of declaration with the name that are visible in this class
qore_class_private::name_kinds_t qore_class_private::parseGetNameKinds(const char* n) const {
    name_kinds_t rv;
    if (parse_abr) {
        ClassAccess access = Public;
        const qore_class_private* mqc = nullptr;
        if (parseFindMemberNoInit(n, mqc, access, true)) {
            rv.member = mqc ? mqc : this;
        }
    }
    rv.constant = parseFindConstantOwnerNoInit(n, true);
    ClassAccess access = Public;
    const QoreClass* vqc = nullptr;
    if (parseFindStaticVar(n, vqc, access) && vqc) {
        rv.var = vqc->priv;
    }
    return rv;
}

// adds the names of the constants, members and static variables of the class and its parent classes
void qore_class_private::parseGetHierarchyNames(std::set<std::string>& names,
        std::vector<const qore_class_private*>& seen) const {
    if (std::find(seen.begin(), seen.end(), this) != seen.end()) {
        return;
    }
    seen.push_back(this);
    ConstConstantListIterator cli(constlist);
    while (cli.next()) {
        names.insert(cli.getName());
    }
    for (auto& i : members.getList()) {
        names.insert(i.first);
    }
    for (auto& i : vars.member_list) {
        names.insert(i.first);
    }
    if (scl && scl->valid) {
        for (auto& i : *scl) {
            if (i->sclass) {
                i->sclass->priv->parseGetHierarchyNames(names, seen);
            }
        }
    }
}

// issue #3286: the language-traps warning for a name that is a constant and a member or static variable in the class
// hierarchy; an unscoped name in the class refers to a member (with bare references), then to a constant, then to a
// static variable (see qore_root_ns_private::parseResolveBarewordIntern()), and a class-scoped name to a constant
// before a static variable; the warning is raised in the class that introduces the clash: the class that declares
// one of them, or that inherits them from different parent classes
void qore_class_private::parseCheckNameKindClashes(QoreProgram* pgm) {
    if (!pgm || !pgm->checkWarning(QP_WARN_LANGUAGE_TRAPS)) {
        return;
    }

    // the names declared in the class, and, with more than one parent class, the names of the hierarchy
    std::set<std::string> names;
    {
        ConstantListIterator cli(constlist);
        while (cli.next()) {
            names.insert(cli.getName());
        }
    }
    for (auto& i : members.getList()) {
        names.insert(i.first);
    }
    for (auto& i : vars.member_list) {
        names.insert(i.first);
    }
    // the inherited names too when the parents can combine them differently: more than one parent, or a parent
    // declared with another bare references option
    bool inherited_names = false;
    if (scl && scl->valid) {
        inherited_names = scl->size() > 1;
        for (auto& i : *scl) {
            if (i->sclass && i->sclass->priv->parse_abr != parse_abr) {
                inherited_names = true;
                break;
            }
        }
    }
    if (inherited_names) {
        std::vector<const qore_class_private*> seen;
        for (auto& i : *scl) {
            if (i->sclass) {
                i->sclass->priv->parseGetHierarchyNames(names, seen);
            }
        }
    }

    for (auto& n : names) {
        name_kinds_t k = parseGetNameKinds(n.c_str());
        // a constant and a member or static variable
        if (!k.constant || k.count() < 2) {
            continue;
        }
        // the location of the clashing declaration of this class, if it has one
        const QoreProgramLocation* wloc = nullptr;
        bool own = false;
        if (k.constant == this) {
            own = true;
            const ConstantEntry* ce = constlist.findEntry(n.c_str());
            wloc = ce ? ce->loc : nullptr;
        } else if (k.member == this) {
            own = true;
            const QoreMemberInfo* mi = members.find(n.c_str());
            wloc = mi ? mi->loc : nullptr;
        } else if (k.var == this) {
            own = true;
            const QoreVarInfo* vi = vars.find(n.c_str());
            wloc = vi ? vi->loc : nullptr;
        }
        if (!own) {
            // inherited: reported in the parent class that has the same clash already
            bool in_parent = false;
            for (auto& i : *scl) {
                if (i->sclass && i->sclass->priv->parseGetNameKinds(n.c_str()) == k) {
                    in_parent = true;
                    break;
                }
            }
            if (in_parent) {
                continue;
            }
        }

        std::string cpath = cls->getNamespacePath();
        auto decl = [&n](const char* kind, const qore_class_private* owner) -> std::string {
            return std::string("the ") + kind + " '" + owner->cls->getNamespacePath() + "::" + n + "'";
        };
        std::string winner, hidden;
        if (k.member) {
            winner = decl("member", k.member);
        } else {
            winner = decl("constant", k.constant);
        }
        if (k.member && k.constant) {
            hidden = decl("constant", k.constant) + " (reached as '" + k.constant->cls->getNamespacePath(true) + "::"
                + n + "')";
        }
        if (k.var) {
            if (!hidden.empty()) {
                hidden += " and ";
            }
            hidden += decl("static variable", k.var);
            // "Owner::v" used in this class finds a constant of the owner's hierarchy that this class reaches first
            if (k.var->parseFindConstantOwnerNoInit(n.c_str(), k.var == this)) {
                // a class-scoped name finds a constant before a static variable too
                hidden += " (it is not reached by name: a constant with the name is visible in its class as well)";
            } else {
                hidden += " (reached as '" + k.var->cls->getNamespacePath(true) + "::" + n + "')";
            }
        }

        QoreDiagnosticMetadata metadata("CLASS-CONSTANT-SHADOWS-MEMBER",
            "in a class, an unscoped name refers to a member, then to a constant, then to a static variable");
        metadata.addFact("class", cpath.c_str());
        metadata.addFact("name", n.c_str());
        metadata.addSuggestion("rename one of the declarations");
        QoreStringNode* desc = new QoreStringNodeMaker("in class '%s', the name '%s' refers to %s; it does not "
            "refer to %s", cpath.c_str(), n.c_str(), winner.c_str(), hidden.c_str());
        qore_program_private::makeParseWarning(pgm, wloc ? *wloc : *loc, QP_WARN_LANGUAGE_TRAPS, "LANGUAGE-TRAP",
            desc, metadata);
    }
}

int qore_class_private::initializeIntern() {
    //printd(5, "qore_class_private::initializeIntern() this: %p %s class: %p scl: %p initialized: %d\n", this, name.c_str(), cls, scl, initialized);
    if (initialized) {
        return 0;
    }

    initialized = true;

    // the class names only its own type parameters (qore#7136)
    DeclarationTypeParamScopeHelper type_param_scope;

    assert(!name.empty());
    //printd(5, "qore_class_private::initializeIntern() %s class: %p scl: %p\n", name.c_str(), cls, scl);

    // initialize parent classes
    if (scl) {
        // recurses to the base classes that are not yet initialized (see initializeHierarchy())
        if (parse_check_stack(loc)) {
            return -1;
        }
        int rc = scl->initialize(cls);
        if (rc) {
            return -1;
        }
        if (!sys) {
            scl->setSmlComplete();
        }
    }

    QoreParseClassHelper qpch(cls);

    // issue #3242 ensure that any current local vars not related to this class are not resolved when
    // initializing the class in out of order parse initialization; this will ensure that the local var stack
    // is empty when initializing classes (which can be done at any time during parsing)
    LVarStackBreakHelper lvar_stack_helper;

    int bound_err = 0;
    // the bounds of the type parameters are resolved before the methods' code is parsed: a value of a bounded type
    // parameter has its bound in the class's code (qore#5774)
    if (!type_params.empty() && type_param_bound_types.empty()) {
        type_param_bound_types.assign(type_params.size(), nullptr);
        for (size_t i = 0, e = type_params.size(); i < e; ++i) {
            if (!type_params[i].hasBound()) {
                continue;
            }
            std::unique_ptr<QoreParseTypeInfo> pti(qore_parse_type_string_to_pti(type_params[i].getBoundType()));
            if (!pti) {
                parseException(*loc, "PARSE-TYPE-ERROR", "cannot parse bound type '%s' for generic class '%s' type "
                    "parameter '%s'", type_params[i].getBoundType(), name.c_str(), type_params[i].name.c_str());
                bound_err = -1;
                continue;
            }
            type_param_bound_types[i] = QoreParseTypeInfo::resolveAny(pti.get(), loc, bound_err);
        }
        // the defaults, which a call made at run time without type arguments binds the type parameters that its
        // arguments do not bind to (QoreFunction::runtimeInferClassReceiverTypeInfo())
        type_param_default_types.assign(type_params.size(), nullptr);
        for (size_t i = 0, e = type_params.size(); i < e; ++i) {
            if (!type_params[i].hasDefault()) {
                continue;
            }
            std::unique_ptr<QoreParseTypeInfo> pti(qore_parse_type_string_to_pti(type_params[i].getDefaultType()));
            if (!pti) {
                parseException(*loc, "PARSE-TYPE-ERROR", "cannot parse default type '%s' for generic class '%s' "
                    "type parameter '%s'", type_params[i].getDefaultType(), name.c_str(),
                    type_params[i].name.c_str());
                bound_err = -1;
                continue;
            }
            type_param_default_types[i] = QoreParseTypeInfo::resolveAny(pti.get(), loc, bound_err);
        }
    }

    // first resolve types in pending variants in all method signatures (incl. return types)
    // since abstract method functions are copied by reference from the normal list; this resolves all pending
    // method function signatures as well
    for (auto& i : hm) {
        i.second->priv->func->resolvePendingSignatures();
    }
    for (auto& i : shm) {
        i.second->priv->func->resolvePendingSignatures();
    }
    // the class's own abstract variants are keyed by their resolved types before the abstract variants of the parent
    // classes are merged (qore#7331)
    ahm.parseResolveSignatures(*this);

    int err = bound_err;

    QoreProgram* pgm = getProgram();
    QoreParseOptions class_denied;
    if (pgm && !sys && (class_denied = qore_program_private::parseAddDomain(pgm, domain,
            getUncontrolledApiImpliedDomain()))) {
        parseException(*loc, "ILLEGAL-CLASS-DEFINITION", "class '%s' inherits functionality from base classes that "
            "is restricted by current parse options%s", name.c_str(),
            qore_uncontrolled_api_denial_note(class_denied.getLo() & ~domain).c_str());
        err = -1;
    }

    // signature string - also processed in parseCommit()
    QoreString csig;

    // the namespace path of the class is part of its signature, as for a builtin class (generateBuiltinSignature()),
    // so that a class with the same name and declarations in another namespace is another type; a class is
    // compatible with another class of the same signature only if it is the same declaration in another Program
    // (qore#7397).  It is added once, with the first part of the signature
    if (!hash) {
        // parse time: the parse lock of the Program is held
        if (const qore_ns_private* n = getDeclaringNamespace()) {
            std::string nspath;
            n->getPath(nspath, true, true);
            csig.sprintf("class %s%s\n", nspath.c_str(), name.c_str());
        }
    }

    // initialize parent classes
    if (scl) {
        mergeAbstract();
        // add base classes to signature
        if (has_sig_changes) {
            for (auto& i : *scl) {
                // there could have been a parse failure and a pending rollback here
                // so BCNode::sclass could be null here
                if ((*i).sclass) {
                    assert((*i).sclass->priv->initialized);
                    do_sig(csig, *i);
                }
            }
        }
    }

    if (has_sig_changes) {
        // add methods to class signature
        // pending "normal" (non-static) method variants
        do_method_sigs(csig, hm, nullptr);
        // pending static method variants
        do_method_sigs(csig, shm, "static");
    }

    // the declared types of the static variables and members are resolved before they are added to the signature,
    // which includes them: classes of other Programs that differ only in such a type are different types; the
    // initializers are initialized below, after the signature strings are made (qore#7457)
    if (!sys) {
        for (auto& i : vars.member_list) {
            DeclarationTypeParamScopeHelper type_param_scope(cls, "static variable", i.first);
            if (i.second && i.second->parseResolveDeclaredType() && !err) {
                err = -1;
            }
        }
        for (auto& i : members.getList()) {
            if (i.second && i.second->local() && i.second->parseResolveDeclaredType() && !err) {
                err = -1;
            }
        }
    }

    // add committed vars to signature first before members
    for (auto& i : vars.member_list) {
        do_sig(csig, i);
    }

    // add committed members to signature
    for (auto& i : members.getList()) {
        do_sig(csig, i);
    }

    // the signature is complete and hashed before the initializers of the static variables and members are
    // initialized: an initializer can initialize a subclass of this class (ex: static *Base b = new Sub()), whose
    // signature includes the hash of this class; without it, it would include the class ID of this class, which
    // differs in every Program (qore#7457)
    if (has_sig_changes) {
        // process constants for class signature, private first, then public
        do_sig(csig, constlist);

        if (!csig.empty()) {
            printd(5, "qore_class_private::initializeIntern() this: %p '%s' sig:\n%s", this, name.c_str(),
                csig.getBuffer());
            hash.update(csig);
        }

        has_sig_changes = false;
    } else if (!csig.empty()) {
        // only the namespace path of the class
        hash.update(csig);
    }

    if (!vars.empty() && !sys) {
        VariableBlockHelper vbh;

        // initialize new static vars
        for (auto& i : vars.member_list) {
            if (i.second) {
                if (i.second->parseInit(i.first) && !err) {
                    err = -1;
                }
            }
        }
    }

    if (!members.empty() && !sys) {
        SelfLocalVarParseHelper slvph(&selfid);

        for (auto& i : members.getList()) {
            // check new members for conflicts in base classes
            if (parseCheckMemberInBaseClasses(i.first, i.second) && !err) {
                err = -1;
            }
        }

        // initialize new members
        //printd(5, "qore_class_private::initializeIntern() this: %p '%s' initialing members: %p\n", this,
        //    name.c_str(), &members);
        if (members.parseInit(selfid) && !err) {
            err = -1;
        }
    }

    // issue #3286: a constant and a member or static variable with the same name in the class hierarchy
    if (!sys) {
        parseCheckNameKindClashes(pgm);
    }

    return err;
}

void qore_class_private::mergeAbstract() {
    assert(scl);
    // merge direct base class abstract method lists to ourselves
    for (auto& i : *scl) {
        if ((*i).sclass) {
            qore_class_private* cls = (*i).sclass->priv;
            // a builtin class merges the abstract methods of a builtin parent class whose data are not final (it is
            // still getting base classes or methods) once they are (completeBuiltinData()): the parent class is not
            // initialized early, and what it has now is neither complete nor resolved (qore#7702)
            if (sys && cls->sys && !cls->dataFinal()) {
                if (std::find(abstract_deferred.begin(), abstract_deferred.end(), cls) == abstract_deferred.end()) {
                    abstract_deferred.push_back(cls);
                }
                continue;
            }
            if (!cls->initialized) {
                if (cls->sys) {
                    cls->initializeBuiltin();
                } else {
                    cls->initialize();
                }
            }
            assert(cls->initialized);
            // the map of a builtin parent class whose data are not final can be completed by another thread while a
            // class that is not builtin merges it (qore#7702)
            AbstractMethodMap copy;
            mergeAbstractFrom(abstractMergeSource(*cls, copy), ahm);
        }
    }
}

const AbstractMethodMap& qore_class_private::abstractMergeSource(const qore_class_private& p,
        AbstractMethodMap& copy) {
    if (p.dataFinal()) {
        return p.ahm;
    }
    AbstractReadGuard g(p);
    copy.copyFullFrom(p.ahm);
    return copy;
}

void qore_class_private::mergeAbstractFrom(const AbstractMethodMap& mm, AbstractMethodMap& target) const {
    // called during class initialization to copy committed abstract variants to our variant lists, and by the
    // completion of the abstract methods of a builtin class (qore#7702), which merges into a map of its own
    //printd(5, "qore_class_private::mergeAbstractFrom() this: %p '%s' mm empty: %d\n", this, name.c_str(),
    //    (int)mm.empty());
    for (auto& j : mm) {
        // skip if vlists are empty
        if (j.second->vlist.empty()) {
            continue;
        }
        // see if there are pending normal variants...
        hm_method_t::const_iterator mi = hm.find(j.first);
        MethodFunctionBase* f = mi == hm.end() ? nullptr : qore_method_private::get(*mi->second)->getFunction();
        amap_t::iterator vi = target.find(j.first);
        if (vi != target.end()) {
            // the class's own variants implement the variants of every parent class (qore#7330)
            vi->second->parseMergeBase(*(j.second), f, true);
            continue;
        }
        // now we import the abstract method to our class
        std::unique_ptr<AbstractMethod> m(new AbstractMethod(target.relaxed_match));

        // merge committed parent abstract variants with any pending local variants
        m->parseMergeBase((*j.second), f, true);
        if (!m->empty()) {
            target.insert(amap_t::value_type(j.first, m.get()));
            m.release();
        }
    }
}

void qore_class_private::finalizeBuiltin(const char* nspath) {
    // finalized once: by QoreNamespace::addSystemClass() or QoreClass::finalizeBuiltinWithoutRegistration()
    // (qore#7701)
    if (builtin_finalized) {
        return;
    }
    builtin_finalized = true;
    // initialized before it is closed: a builtin parent class is initialized by a subclass only once it is closed
    // (BCNode::initializeBuiltin(), qore#7702)
    initializeBuiltin();
    // all of the class's base classes have been added: the class is published by the caller (qore#7614)
    closeBuiltinAncestry();
    initializeMembers();
    // issue #5554: make the member initialization list, as parseCommit() does for a parsed class and the copy
    // constructor for a copied builtin class; a class created at runtime by a module and registered here is not
    // copied, so without it the members of user-class parents (and members with initial values) would never be
    // initialized; issue #3368: parent class members first, then local members
    assert(member_init.list.empty());
    if (scl) {
        scl->sml.processMemberInitializationList(members, member_init.list);
    }
    addLocalMembersForInit();
    // A builtin class is shared by every Program and can be used by other threads as soon as it is registered, which a
    // binary module loaded at runtime does while other threads run: the parse state that a parse would otherwise
    // resolve the first time it reaches the class is resolved now, before the class is published, so that no later
    // parse writes it while the class is in use; its hierarchy is marked initialized here, as initializeHierarchy()
    // does not write the parse state of a builtin class (issue #6106)
    if (!parseResolveHierarchy()) {
        hierarchy_initialized = true;
    }
    parseResolveAbstract();
    // the one-time runtime initialization that a parse commit would otherwise make the first time it reaches the
    // class, writing flags that share a word with the ones that method calls read
    {
        ExceptionSink xsink;
        parseCommitRuntimeInit(&xsink);
        assert(!xsink);
    }
    generateBuiltinSignature(nspath);
    // the class is published by the caller: its members are read without a lock from now on (#6272); members that can
    // be built again with those of later ancestors have internal entries from the start (qore#7701)
    members.freeze(data_partial);
    // a class that QoreClass::runtimeResolveAbstractMethods() resolved before it or its ancestors changed (a method
    // added, its relaxed matching set) is resolved again now, before its registered subclasses are completed with its
    // map of abstract methods below, and while the registry still links it to them: a class that a published subclass
    // reaches (also through a class that it was added to after the subclass was published: subclass_shared, see
    // markBaseClassShared()) is resolved in a copy of its map, without a change to its methods; any other class is
    // resolved completely, as it is not published yet (qore#7702).  A class that still merges the abstract methods of
    // parent classes (abstract_deferred) is resolved by its completion instead, which is made before its subclasses
    // are completed, now or when those parent classes are complete (completeBuiltinData())
    if (abstract_deferred.empty() && runtimeAbstractResolved()
            && abstract_resolved_gen.load(std::memory_order_acquire) != abstractGenerationSum()) {
        cls->runtimeResolveAbstractMethods();
    }
    // the members and abstract methods that the class did not get from parent classes that are not complete yet are
    // added when they are; the data of its registered subclasses are completed if this class completes them
    // (qore#7701, qore#7702)
    finalizeBuiltinData();
    // a completion of the class itself above (its parent classes were complete) incremented its generation: it is
    // resolved again as above, so that it is recorded with its final generation; a class that a published subclass
    // reaches is still resolved in a copy of its map (subclass_shared)
    if (runtimeAbstractResolved()
            && abstract_resolved_gen.load(std::memory_order_acquire) != abstractGenerationSum()) {
        cls->runtimeResolveAbstractMethods();
    }
}

void qore_class_private::initializeBuiltin() {
    assert(sys);
    if (!initialized) {
        initialized = true;
        if (scl) {
            // initialize builtin parent classes first
            scl->initializeBuiltin();
            // merge abstract variants from parent classes to this class
            mergeAbstract();
        }
    } else {
    }
}

void qore_class_private::generateBuiltinSignature(const char* nspath) {
    // signature string - also processed in parseCommit()
    QoreStringMaker csig("class %s::%s ", nspath, name.c_str());

    // add base classes to signature
    if (scl) {
        for (auto& i : *scl) {
            assert((*i).sclass);
            // a builtin parent class that is still getting base classes is initialized when it is closed (qore#7702)
            assert((*i).sclass->priv->initialized
                || !(*i).sclass->priv->ancestry_closed.load(std::memory_order_relaxed));
            do_sig(csig, *i);
        }
    }

    do_method_sigs(csig, hm, nullptr);
    do_method_sigs(csig, shm, "static");

    // add committed vars to signature first before members
    for (auto& i : vars.member_list) {
        do_sig(csig, i);
    }

    for (auto& i : members.getList()) {
        do_sig(csig, i);
    }

    do_sig(csig, constlist);
    hash.update(csig);
}

// returns a non-static method if it exists in the local class and has been committed to the class
QoreMethod* qore_class_private::findLocalCommittedMethod(const char* nme) {
    QoreMethod* m = parseFindLocalMethod(nme);
    return m && !m->priv->func->committedEmpty() ? m : nullptr;
}

// returns a non-static method if it exists in the local class and has been committed to the class
const QoreMethod* qore_class_private::findLocalCommittedMethod(const char* nme) const {
    const QoreMethod* m = parseFindLocalMethod(nme);
    return m && !m->priv->func->committedEmpty() ? m : nullptr;
}

// returns a static method if it exists in the local class and has been committed to the class
QoreMethod* qore_class_private::findLocalCommittedStaticMethod(const char* nme) {
    QoreMethod* m = parseFindLocalStaticMethod(nme);
    return m && !m->priv->func->committedEmpty() ? m : nullptr;
}

// returns a static method if it exists in the local class and has been committed to the class
const QoreMethod* qore_class_private::findLocalCommittedStaticMethod(const char* nme) const {
    const QoreMethod* m = parseFindLocalStaticMethod(nme);
    return m && !m->priv->func->committedEmpty() ? m : nullptr;
}

int qore_class_private::enterSourceProgramForInitSlow(QoreDeclaringProgramHelper& h, ExceptionSink* xsink) const {
    bool referenced;
    bool deleted = false;
    QoreProgram* p = getSourceProgramForCall(referenced, &deleted);
    if (p) {
        // the Program is current, has module lifetime, or is deleted by this thread unless a reference was taken
        return referenced ? h.enterReferenced(p, xsink) : 0;
    }
    // as for a method call (see getMethodForEval()): once the source Program has released the class, only that
    // Program can run its code, as its teardown does
    if (!deleted) {
        if (qore_program_id_t released = released_spgm_id.load()) {
            QoreProgram* current_pgm = ::getProgram();
            if (current_pgm && released == current_pgm->getProgramId()) {
                return 0;
            }
        } else if (hasNamespace() || !ns_deleted.load(std::memory_order_relaxed)) {
            // a class without a source Program, such as a builtin class
            return 0;
        }
    }
    xsink->raiseException("PROGRAM-ERROR", "cannot initialize the members of class '%s'; the Program object that "
        "owns class '%s' has already been deleted and therefore cannot be accessed at runtime", cls->getName(),
        name.c_str());
    return -1;
}

void qore_class_private::markMultiPathAncestors() const {
    if (!scl) {
        return;
    }
    // the hierarchy is walked iteratively, each class once: a class reached again is reached through a second path
    HierarchyWalkStack<HierarchyWalkFrame> stack;
    qcp_set_t visited;
    stack.push({scl, 0});
    while (!stack.empty()) {
        HierarchyWalkFrame& f = stack.back();
        if (f.next == f.list->size()) {
            stack.pop();
            continue;
        }
        const BCNode& n = *(*f.list)[f.next++];
        if (!n.sclass) {
            continue;
        }
        qore_class_private* priv = n.sclass->priv;
        if (!visited.insert(priv).second) {
            if (!priv->multi_path.load(std::memory_order_relaxed)) {
                priv->multi_path.store(true, std::memory_order_relaxed);
            }
            continue;
        }
        if (priv->scl) {
            stack.push({priv->scl, 0});
        }
    }
}

int8_t qore_class_private::computeMemberInitCode(const MemberInitGen& mig) const {
    // computed once for the class, when its first object is created: the base classes reached through more than one
    // path are marked, so that the walk of the base class constructors of its objects walks each once (qore#6513); and
    // again when its member initialization list is built again (qore#7701), as its list of ancestors was too
    markMultiPathAncestors();
    int8_t rv = 0;
    bool has_initializer = false;
    for (auto& i : mig.list) {
        if (!i.info->exp.isNothing()) {
            has_initializer = true;
        }
        if (i.info->initIsCode()) {
            if (i.info->getClass() != this) {
                rv = 2;
                break;
            }
            rv = 1;
        }
    }
    // a list with code has an initializer
    assert(!rv || has_initializer);
    if (has_initializer) {
        rv |= QCMI_HAS_INITIALIZER;
    }
    // whether every class that declares a member initialized with code has the class's source Program: then the thread
    // runs in the Program of each of them if it runs in the class's (see memberInitInDeclaringPrograms()), as a source
    // Program is only ever cleared; a class without its source Program is never in this state
    if (rv & QCMI_CODE_MASK) {
        if (const QoreProgram* p = spgm.load()) {
            bool same = true;
            for (auto& i : mig.list) {
                if (i.info->initIsCode() && i.info->getClass()->spgm.load() != p) {
                    same = false;
                    break;
                }
            }
            if (same) {
                rv |= QCMI_SAME_PGM;
            }
        }
    }
    mig.code.store(rv, std::memory_order_relaxed);
    return rv;
}

int qore_class_private::enterMemberInitSourcePrograms(const MemberInitGen& mig, QoreDeclaringProgramHelper& h,
        const QoreClassSourceProgramInfo& spgm_info, ExceptionSink* xsink) const {
    // each class that declares members with initializers that are code is checked once
    const qore_class_private* last_cls = nullptr;
    // the frame holds a reference to the source Program, but the Program can be deleted unless the thread is in it
    bool enter_spgm = spgm_info.referenced;
    for (auto& i : mig.list) {
        if (!i.info->initIsCode()) {
            continue;
        }
        const qore_class_private* decl_cls = i.info->getClass();
        if (decl_cls == last_cls) {
            continue;
        }
        last_cls = decl_cls;
        // the source Program of the class being instantiated has been taken for the frame (see initMembers()); a
        // class with the same source Program needs nothing more
        QoreProgram* p = spgm_info.pgm;
        if (p && (decl_cls == this || decl_cls->spgm.load() == p)) {
            if (enter_spgm) {
                p->ref();
                if (h.enterReferenced(p, xsink)) {
                    return -1;
                }
                // entered once for all the classes with this source Program
                enter_spgm = false;
            }
            continue;
        }
        if (decl_cls->enterSourceProgramForInit(h, xsink)) {
            return -1;
        }
    }
    return 0;
}

int qore_class_private::initMembers(QoreObject& o, bool& need_scan, ExceptionSink* xsink) const {
    assert(xsink);
    if (members.empty() && !scl)
        return 0;

    // the list and its state are read once: a builtin class's list can be replaced meanwhile (qore#7701)
    const MemberInitGen& mig = memberInit();
    int8_t state = getMemberInitState(mig);

    // without any initializer, no code runs and no value is assigned: the members are created without a value, in
    // their storage (the object's hash, or the private:internal hash of their class), as initMember() creates a member
    // without an initializer, and need neither the object context nor self (qore#7336)
    if (!(state & QCMI_HAS_INITIALIZER) && !qore_direct_object_calls_disabled()) {
        qore_object_private* opriv = qore_object_private::get(o);
        for (auto& i : mig.list) {
            assert(i.info->exp.isNothing());
            opriv->getMemberValueRefForInitialization(i.name, i.member_class_ctx);
        }
        return 0;
    }

#ifdef QORE_MANAGE_STACK
    if (check_stack(xsink))
        return -1;
#endif

    // make sure the object context is set before evaluating members; the helper takes the source Program of the
    // class for the frame
    QoreClassSourceProgramInfo spgm_info;
    CodeContextHelperBase cch("constructor", &o, this, xsink, false, spgm_info);
    SelfInstantiatorHelper sih(&selfid, &o, xsink);
    // MEMORY-ALLOCATION-ERROR if self cannot be instantiated: the members are not initialized (qore#8470)
    if (!sih) {
        return -1;
    }

    // if no initializer evaluates anything, the common case, the members are initialized directly
    if (int8_t mic = state & QCMI_CODE_MASK) {
        // the call site of the call that creates the object is the location of the frame of the constructor, which is
        // created after the member initializers have run: initializers that are evaluated run with no call site, so
        // that only the calls that they make set one
        QoreHideCallSiteHelper hide_call_site(true);
        // the initializers of a class are the code of the class: they run in its Program, as its methods do, also for
        // an object that the code of another Program creates (an object of a module's class, or of a subclass of it)
        if (!memberInitInDeclaringPrograms(mig, state)) [[unlikely]] {
            return initMembersInDeclaringPrograms(mig, o, need_scan, spgm_info, xsink);
        }
        // the source Programs of the classes that declare the members must be kept while their initializers are
        // evaluated (the members of a parent class are code of the parent's source Program), unless the members are
        // declared by the class and its source Program needs nothing more: the thread is in it, or it has module
        // lifetime
        if (mic == 2 || !spgm_info.pgm || spgm_info.referenced) {
            return initMembersEntered(mig, o, need_scan, spgm_info, xsink);
        }
        return initMemberList(mig, o, need_scan, xsink);
    }
    return initMemberList(mig, o, need_scan, xsink);
}

int qore_class_private::initMembersEntered(const MemberInitGen& mig, QoreObject& o, bool& need_scan,
        const QoreClassSourceProgramInfo& spgm_info, ExceptionSink* xsink) const {
    QoreDeclaringProgramHelper src_pgm_helper;
    if (enterMemberInitSourcePrograms(mig, src_pgm_helper, spgm_info, xsink)) {
        return -1;
    }
    return initMemberList(mig, o, need_scan, xsink);
}

QORE_INTERN_ALWAYS_INLINE int qore_class_private::initMemberList(const MemberInitGen& mig, QoreObject& o,
        bool& need_scan, ExceptionSink* xsink) const {
    // issue #2970: initializes members once and save member info in the appropriate location in the object
    for (auto& i : mig.list) {
        printd(5, "qore_class_private::initMembers() this: %p %s '%s::%s' ctx %p '%s' (access '%s') has parent " \
            "members: %d\n", this, name.c_str(), i.info->getClass()->name.c_str(), i.name, i.member_class_ctx,
            i.member_class_ctx ? i.member_class_ctx->name.c_str() : "n/a", privpub(i.info->access),
            (int)(i.info->numParentMembers()));

        if (initMember(o, need_scan, i.name, *i.info, i.member_class_ctx, xsink)) {
            assert(*xsink);
            return -1;
        }
    }

    return 0;
}

int qore_class_private::initMember(QoreObject& o, bool& need_scan, const char* member_name,
        const QoreMemberInfo& info, const qore_class_private* member_class_ctx, ExceptionSink* xsink) const {
    printd(5, "qore_class_private::initMember() this: %p '%s::%s' initializing '%s::%s' member_class_ctx: %p'\n",
        this, name.c_str(), member_name, member_class_ctx ? member_class_ctx->name.c_str() : "<self>", member_name,
        member_class_ctx);
    // the slot already has a value when another declaration of the member in the same storage has an initializer
    // that ran before this one: a parent class's declaration that the class declares again, or another parent
    // class's declaration (qore#6411); the declarations are initialized in the order of the list, so the last one with
    // an initializer gives the value, and its initializer can read the value of the earlier one
    QoreValue& v = qore_object_private::get(o)->getMemberValueRefForInitialization(member_name, member_class_ctx);
    if (!info.exp.isNothing()) {
        // set runtime location
        QoreProgramLocationHelper l(info.loc);
        // the initializer runs with the parse options of the code that declares the member, as the code of a method
        // runs with those of its declaration (with the override of a call of module code applied), not with those
        // in effect when the object is created, which can differ: those of the Program, which a file with
        // %push-parse-options does not keep, or of the code that creates the object (qore#6292); both the thread's
        // options and those of the thread-local RuntimeConfig, which the AST interpreter reads, are set, only when they
        // differ, as objects are created often
        struct MemberInitParseOptionsHelper {
            bool swapped = false;
            const AbstractStatement* old_stmt = nullptr;
            const QoreProgramLocation* old_loc = nullptr;
            QoreParseOptions old_po;
            RuntimeConfig* rc = nullptr;
            QoreParseOptions old_rc_po;

            MemberInitParseOptionsHelper(const QoreMemberInfo& info) {
                if (!info.has_decl_po) {
                    return;
                }
                RuntimeConfig& trc = rc_get_tls_ref();
                if (runtime_get_parse_options() == info.decl_pwo.parse_options && trc.getParseOptions() == info.decl_pwo.parse_options) {
                    return;
                }
                swap_runtime_parse_options(info.decl_pwo.parse_options, old_stmt, old_loc, old_po);
                rc = &trc;
                old_rc_po = rc->getParseOptions();
                rc->setParseOptions(info.decl_pwo.parse_options);
                swapped = true;
            }

            ~MemberInitParseOptionsHelper() {
                if (!swapped) {
                    return;
                }
                rc->setParseOptions(old_rc_po);
                update_runtime_statement_location(old_stmt, old_loc, old_po);
            }
        } init_po(info);
        // the initializer is evaluated as a statement of its own: a value that it reads or creates is not a
        // temporary of the statement that creates the object (see design/temporary-lifetime.md)
        QoreScopedEvalHolder val(info.exp, true, xsink);
        if (*xsink) {
            return -1;
        }
        // the type arguments of the object: those of its instantiation, or else its class, whose parent classes give the
        // type arguments of the generic classes that it inherits (class IntBox inherits Box<int>, qore#6027); as the
        // members are accessed (see qore_object_private::getMemberValueRefForAssignment())
        qore_object_private* opriv = qore_object_private::get(o);
        const QoreTypeInfo* member_type = qore_substitute_type_params_if_needed(info.getInitializerTypeInfo(),
            opriv->instantiated_type ? opriv->instantiated_type.get() : opriv->theclass->getTypeInfo());
        printd(5, "qore_class_private::initMember() this: %p '%s::%s' type %s val: %s filter: %d\n", this, name.c_str(),
            member_name, QoreTypeInfo::getPath(member_type),
            val->getFullTypeName(true),
            QoreTypeInfo::mayRequireFilter(member_type, *val));
        // a typed member is always checked: a value may need its elements converted or may not match the type at
        // all, neither of which requires a mapping filter
        if (QoreTypeInfo::hasType(member_type) || QoreTypeInfo::mayRequireFilter(member_type, *val)) {
            val.ensureReferencedValue();
            QoreTypeInfo::acceptInputMember(member_type, member_name, *val, xsink);
            if (*xsink) {
                return -1;
            }
        }
        // the value of an earlier declaration, if any, is replaced; it is released after the new value is stored.  No
        // recursive-reference repair is needed before the release, as an assignment that replaces a value makes:
        // the object is being constructed, and its constructor holds it
        QoreValue old = v;
        v = val.takeReferencedValue();
        //printd(5, " + val: %d (%s)\n", v.getType() == NT_INT ? (int)v.getAsBigInt() : 0, v.getTypeName());
        if (needs_scan(v)) {
            qore_object_private::incScanCount(o, 1);
            if (!need_scan) {
                need_scan = true;
            }
        }
        // NOTHING is only ever stored as VAL_NOTHING, so the inline bool conversion is the check, without the call of
        // the exported QoreValue::isNothing()
        if (old) {
            if (needs_scan(old)) {
                qore_object_private::incScanCount(o, -1);
            }
            old.discard(xsink);
            if (*xsink) {
                return -1;
            }
        }
    }
    return 0;
}

//! keeps the source Program of the class of QoreImplicitConstructorProgramHelper
/** A base class listed before ProgramThreadCountContextHelper, so that the Program is released after the thread has
    left it, as a QoreSourceProgramHolder declared before the helper that enters the Program releases it
*/
struct QoreImplicitConstructorSourceProgram {
    QoreSourceProgramHolder spgm_holder;

    DLLLOCAL QoreImplicitConstructorSourceProgram(ExceptionSink* xsink) : spgm_holder(xsink) {
    }
};

//! Enters the Program of a class without a constructor of its own for the constructors of its base classes
/** A class with a constructor runs it, and the constructors of its base classes, in its Program with the runtime
    parse options that the Program has now (CodeEvaluationHelper::initImpl()), which the functional-domain check of a
    builtin base class constructor reads (QoreFunction::runtimeFindVariantImpl()); a class without one enters its
    Program here in the same way, so that a restriction set on the Program after parsing applies whether or not the
    class has a constructor (qore#7513): the call Program context, the override of a call of module code (for a
    sandboxed caller, its restrictions), and the Program's runtime parse options.  Nothing is changed when the class's
    Program is current and has the runtime parse options in effect already.
*/
class QoreImplicitConstructorProgramHelper : private QoreImplicitConstructorSourceProgram,
        public ProgramThreadCountContextHelper {
public:
    DLLLOCAL QoreImplicitConstructorProgramHelper(const QoreClass& cls, RuntimeConfig& rc, ExceptionSink* xsink)
            : QoreImplicitConstructorSourceProgram(xsink), rc(rc) {
        QoreProgram* pgm = qore_get_method_pgm_context(cls, spgm_holder);
        if (!pgm || *xsink) {
            return;
        }
        enterProgram(pgm, xsink);
    }

    //! enters \a pgm, which the caller keeps from being deleted while the helper exists, for the code of a
    //! declaration of it (the member initializers of a hashdecl, a default value that the reflection API evaluates)
    DLLLOCAL QoreImplicitConstructorProgramHelper(QoreProgram* pgm, RuntimeConfig& rc, ExceptionSink* xsink)
            : QoreImplicitConstructorSourceProgram(xsink), rc(rc) {
        assert(pgm);
        enterProgram(pgm, xsink);
    }

    DLLLOCAL ~QoreImplicitConstructorProgramHelper() {
        if (restore_runtime_po) {
            rc.setParseOptions(old_rc_po);
            update_runtime_statement_location(old_runtime_stmt, old_runtime_ctx_loc, old_runtime_po);
        }
        if (resume_module_own_access) {
            runtime_resume_module_own_access_override();
        }
        if (restore_call_program_context) {
            set_program_call_context(old_call_program_context);
        }
    }

    //! returns true if the thread runs in the class's Program with its options already, the usual case: the helper
    //! would change nothing then, and is not created (see enter())
    DLLLOCAL static bool inProgram(const QoreClass& cls, const RuntimeConfig& rc) {
        return qore_class_private::get(cls)->isSourceProgram(runtime_get_program_with_current_options(rc));
    }

    //! enters the class's Program with \a helper unless the thread runs in it with its options already (inProgram())
    DLLLOCAL static void enter(std::optional<QoreImplicitConstructorProgramHelper>& helper, const QoreClass& cls,
            RuntimeConfig& rc, ExceptionSink* xsink) {
        if (!inProgram(cls, rc)) [[unlikely]] {
            helper.emplace(cls, rc, xsink);
        }
    }

    DLLLOCAL QoreImplicitConstructorProgramHelper(const QoreImplicitConstructorProgramHelper&) = delete;
    DLLLOCAL QoreImplicitConstructorProgramHelper& operator=(const QoreImplicitConstructorProgramHelper&) = delete;

private:
    //! enters \a pgm as a call of its code from the code running
    DLLLOCAL void enterProgram(QoreProgram* pgm, ExceptionSink* xsink) {
        QoreProgram* old_pgm = qore_get_call_program_context();
        QoreParseOptions pgm_po = qore_program_private::getParseOptions(*pgm);
        if (pgm == old_pgm && pgm == ::getProgram() && runtime_get_parse_options() == pgm_po
                && rc.getParseOptions() == pgm_po) {
            return;
        }
        // as CodeEvaluationHelper::initImpl() enters the Program of a call
        QoreCallerCode caller_code;
        QoreParseOptions caller_runtime_po = runtime_take_call_caller_parse_options(caller_code);
        if (old_pgm) {
            old_call_program_context = get_set_program_call_context(old_pgm);
            restore_call_program_context = true;
        }
        QoreProgram* caller_pgm = (old_pgm && old_pgm != pgm) ? old_pgm : ::getProgram();
        if (caller_pgm && caller_pgm != pgm) {
            if (qore_program_is_module_inline(pgm)) {
                module_po_override.set(qore_get_module_call_runtime_po_override(pgm, caller_runtime_po, caller_pgm));
            } else {
                // as CodeEvaluationHelper::initImpl(): the Program keeps its own restrictions (qore#8053)
                resume_module_own_access = runtime_suspend_module_own_access_override();
            }
        }
        set(xsink, pgm, true);
        if (*xsink) {
            return;
        }
        if (pgm != old_pgm || runtime_get_parse_options() != pgm_po) {
            old_rc_po = rc.getParseOptions();
            rc.setParseOptions(pgm_po);
            swap_runtime_parse_options(pgm_po, old_runtime_stmt, old_runtime_ctx_loc, old_runtime_po);
            restore_runtime_po = true;
        }
    }

    RuntimeConfig& rc;
    //! the override of a call of module code, restored before the Program is left (members are destroyed in reverse)
    RuntimeParseOptionsOverrideHelper module_po_override;
    QoreProgram* old_call_program_context = nullptr;
    const AbstractStatement* old_runtime_stmt = nullptr;
    const QoreProgramLocation* old_runtime_ctx_loc = nullptr;
    QoreParseOptions old_runtime_po;
    QoreParseOptions old_rc_po;
    bool restore_call_program_context = false;
    bool restore_runtime_po = false;
    //! see CodeEvaluationHelper::resume_module_own_access
    bool resume_module_own_access = false;
};

void QoreMemberInitProgramDeleter::operator()(QoreImplicitConstructorProgramHelper* h) const {
    delete h;
}

int qore_enter_program_for_member_init(QoreMemberInitProgramHolder& h, QoreProgram* pgm, ExceptionSink* xsink) {
    assert(pgm);
    assert(xsink);
    RuntimeConfig& rc = rc_get_tls_ref();
    if (runtime_get_program_with_current_options(rc) == pgm) {
        return 0;
    }
    h.reset(new QoreImplicitConstructorProgramHelper(pgm, rc, xsink));
    return *xsink ? -1 : 0;
}

int qore_class_private::enterProgramForMemberInit(QoreMemberInitProgramHolder& h, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_tls_ref();
    if (QoreImplicitConstructorProgramHelper::inProgram(*cls, rc)) {
        return 0;
    }
    h.reset(new QoreImplicitConstructorProgramHelper(*cls, rc, xsink));
    return *xsink ? -1 : 0;
}

bool qore_class_private::memberInitInDeclaringPrograms(const MemberInitGen& mig, int8_t state) const {
    // only the Program matters: an initializer runs with the runtime options of its declaration (see initMember())
    const QoreProgram* current = runtime_get_current_call_program();
    // only the class declares such members, or all of the classes that do have its Program
    if ((state & QCMI_CODE_MASK) == 1 || (state & QCMI_SAME_PGM)) {
        return isSourceProgram(current);
    }
    const qore_class_private* last_cls = nullptr;
    for (auto& i : mig.list) {
        if (!i.info->initIsCode()) {
            continue;
        }
        const qore_class_private* decl_cls = i.info->getClass();
        if (decl_cls == last_cls) {
            continue;
        }
        last_cls = decl_cls;
        if (!decl_cls->isSourceProgram(current)) {
            return false;
        }
    }
    return true;
}

QORE_INTERN_NOINLINE int qore_class_private::initMembersInDeclaringPrograms(const MemberInitGen& mig, QoreObject& o,
        bool& need_scan, const QoreClassSourceProgramInfo& spgm_info, ExceptionSink* xsink) const {
    // the source Programs are kept while the initializers run, as on the other paths (see initMembers())
    QoreDeclaringProgramHelper src_pgm_helper;
    if (enterMemberInitSourcePrograms(mig, src_pgm_helper, spgm_info, xsink)) {
        return -1;
    }
    RuntimeConfig& rc = rc_get_tls_ref();
    // the Program of the class whose initializers run, entered as a call of the class's code from the code that
    // creates the object (QoreImplicitConstructorProgramHelper, as for the constructors of its base classes): its
    // Program context and runtime options, the restrictions of a sandboxed caller for module code, and the caller for
    // what identifies it; an initializer that is no code evaluates nothing, and runs where the thread is
    std::optional<QoreImplicitConstructorProgramHelper> icph;
    const qore_class_private* entered_cls = nullptr;
    for (auto& i : mig.list) {
        if (i.info->initIsCode()) {
            const qore_class_private* decl_cls = i.info->getClass();
            // a class with the source Program of the class whose initializers ran before runs in the Program entered
            // for it, which is entered from the code that creates the object as it would be for this class
            if (decl_cls != entered_cls && (!entered_cls || !decl_cls->spgm.load()
                    || decl_cls->spgm.load() != entered_cls->spgm.load())) {
                // the Program of the previous class is left first, so that the next is entered from the code that
                // creates the object
                icph.reset();
                entered_cls = decl_cls;
                QoreImplicitConstructorProgramHelper::enter(icph, *decl_cls->cls, rc, xsink);
                if (*xsink) {
                    return -1;
                }
            }
        }
        if (initMember(o, need_scan, i.name, *i.info, i.member_class_ctx, xsink)) {
            assert(*xsink);
            return -1;
        }
    }
    return 0;
}

//! Runs the constructors of the base classes of a class without a constructor in the class's Program (qore#7513)
/** The case of execBaseClassConstructorImpl() where the thread does not run in the class's Program with its options
    (QoreImplicitConstructorProgramHelper::inProgram()); a function of its own, so that the helper is not in the frame
    of execBaseClassConstructorImpl(), which recurses with the depth of a hierarchy of classes without constructors
*/
template <bool Lexical>
static QORE_INTERN_NOINLINE void exec_base_class_constructors_in_class_program(const QoreClass& cls, const BCList& scl,
        QoreObject* self, BCEAList* bceal, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreImplicitConstructorProgramHelper icph(cls, rc, xsink);
    if (*xsink) {
        return;
    }
    if constexpr (Lexical) scl.execConstructors({}, self, bceal, rc, xsink);
    else scl.execConstructors(self, bceal, rc, xsink);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE void qore_class_private::execBaseClassConstructorImpl(LexicalSemanticPolicy policy, QoreObject* self, BCEAList* bceal, RuntimeConfig& rc,
        ExceptionSink* xsink) const {
    //printd(5, "qore_class_private::execBaseClassConstructor() '%s' constructor: %p\n", name.c_str(), constructor);
    // if there is no constructor, execute the superclass constructors directly
    if (!constructor){
        if (scl) { // execute base class constructors if any
            // a hierarchy of classes without constructors recurses here with its depth, which the parser accepts
            // whatever the stack of the thread that constructs an object: each level checks the stack, so that a
            // hierarchy too deep for the thread's stack raises STACK-LIMIT-EXCEEDED instead of overrunning it
#ifdef QORE_MANAGE_STACK
            if (check_stack(xsink)) {
                return;
            }
#endif
            // in a hierarchy with a diamond, a class can be reached through more than one path: the base classes of a
            // class without a constructor are walked once for the object, as a class with a constructor is executed
            // once (qore#6513); only a class marked as reached through more than one path is recorded, so that
            // other objects cost nothing more
            if (multi_path.load(std::memory_order_relaxed) && bceal->visitNoConstructorClass(cls->getID())) {
                return;
            }
            // the constructors of the base classes run in the class's Program, as a constructor of the class would
            // run them (qore#7513)
            if (!QoreImplicitConstructorProgramHelper::inProgram(*cls, rc)) [[unlikely]] {
                exec_base_class_constructors_in_class_program<Lexical>(*cls, *scl, self, bceal, rc, xsink);
                return;
            }
            if constexpr (Lexical) scl->execConstructors({}, self, bceal, rc, xsink);
            else scl->execConstructors(self, bceal, rc, xsink);
        }

        return;
    }
    // no lock is sent with constructor, because no variable has been assigned yet
    bool already_executed;
    const AbstractQoreFunctionVariant* variant;
    const QoreProgramLocation* aloc = nullptr;
    QoreListNode* args;
    if constexpr (Lexical) args = bceal->findArgs(policy, cls->getID(), &already_executed, variant, aloc);
    else args = bceal->findArgs(cls->getID(), &already_executed, variant, aloc);
    if (!already_executed && !qore_object_private::get(*self)->checkData(cls->getID())) {
        QoreProgramOptionalLocationHelper plh(aloc);
        constructor->priv->evalConstructorWithPolicy<Lexical>(policy, variant, self, args, bceal, rc, xsink);
    }
}

void qore_class_private::execBaseClassConstructor(QoreObject* self, BCEAList* bceal, RuntimeConfig& rc,
        ExceptionSink* xsink) const {
    return execBaseClassConstructorImpl<false>({}, self, bceal, rc, xsink);
}

void qore_class_private::execBaseClassConstructor(LexicalSemanticPolicy policy, QoreObject* self, BCEAList* bceal, RuntimeConfig& rc,
        ExceptionSink* xsink) const {
    return execBaseClassConstructorImpl<true>(policy, self, bceal, rc, xsink);
}

static const QoreTypeInfo* qore_get_instantiated_object_type_info(const QoreClass* object_class,
        const QoreTypeInfo* object_type_info, ExceptionSink* xsink) {
    const QoreParameterizedClassTypeInfo* pcti = QoreTypeInfo::getParameterizedClassType(object_type_info);
    if (pcti) {
        if (pcti->getBaseClass() != object_class) {
            xsink->raiseException("INTERNAL-ERROR", "cannot instantiate class '%s' with incompatible object type '%s'",
                object_class->getName(), QoreTypeInfo::getName(object_type_info));
            return nullptr;
        }
        if (qore_type_contains_wildcard(pcti)) {
            xsink->raiseException("MISSING-TYPE-ARGUMENTS", "cannot instantiate generic class '%s' with wildcard "
                "type arguments in '%s'; use concrete type arguments for object construction", object_class->getName(),
                QoreTypeInfo::getName(object_type_info));
            return nullptr;
        }
        return pcti;
    }

    if (!object_class->hasTypeParameters()) {
        return nullptr;
    }

    const qore_class_private* priv = qore_class_private::get(*object_class);
    if (!priv->rawConstructionDefaultsToAuto()) {
        xsink->raiseException("MISSING-TYPE-ARGUMENTS", "cannot instantiate generic class '%s' without type "
            "arguments; use '%s<auto>' for an explicitly value-erased instance", object_class->getName(),
            object_class->getName());
        return nullptr;
    }

    type_vec_t args(object_class->getTypeParameterCount(), autoTypeInfo);
    return object_class->getTypeInfo(args);
}

// Constructor completion and its surrounding checks share the inline form of ExceptionSink's event test.
// The public operator is out of line; these checks run for every object construction.
static QORE_INTERN_ALWAYS_INLINE bool qore_constructor_has_event(const ExceptionSink* xsink) {
    const qore_es_private* es = qore_es_private::get(*xsink);
    return es->isPending();
}

//! Consumes the construction's object reference on the exceptional path (#6086).
static QORE_INTERN_NOINLINE void qore_release_failed_construction(QoreObject* self, bool completed,
        ExceptionSink* xsink) {
    if (completed) {
        // Argument cleanup failed after successful construction. Keep its exception primary while the completed
        // object's ordinary release runs its destructor (unless the constructor published another reference).
        self->deref(xsink);
    } else {
        // Preserve partial-construction cleanup: release native private data without executing the destructors
        // of this class or its already-constructed base classes.
        qore_object_ops(self).obliterate(xsink);
    }
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreObject* qore_class_private::execConstructorImpl(LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, const QoreListNode* args, const QoreClass* obj_cls,
        bool allow_abstract, const QoreTypeInfo* object_type_info, bool tmp_args) const {
    // A constant can be evaluated before inherited abstract variants have been resolved.
    // Only a committed class is ready for the instantiation checks below.
    if (parseHasPendingChanges()) {
        xsink->raiseException("ILLEGAL-CLASS-INSTANTIATION", new QoreStringNodeMaker("cannot instantiate '%s' class "
            "for assignment in a constant expression in the parse initialization phase when the class has "
            "uncommitted changes", name.c_str()));
        return nullptr;
    }

#ifdef DEBUG
    // the abstract methods of a published builtin class whose data are not final can change under the lock of the
    // registry of the data until they are (qore#7702): they are checked once they are final, which is when they
    // cannot change, so this check reads them without the lock
    if (!allow_abstract && dataFinal()) {
        // instantiation checks have to be made at parse time
        for (auto& i : ahm) {
            printd(0, "qore_class_private::execConstructor() %s::constructor() abstract error '%s':\n",
                name.c_str(), i.first.c_str());
            for (auto& vi : i.second->vlist) {
                printd(0, " + vlist: %s\n", vi.first);
            }
            for (auto& vi : i.second->pending_save) {
                printd(0, " + pending_save: %s\n", vi.first);
            }
        }
        assert(ahm.empty());
    }
#endif

    // Guard the recursion-prone construction path before any object work.
    // Member init expressions can instantiate the same class (see Test3 in
    // examples/test/qore/misc/classes.qtest), and the QoreObject ctor itself
    // does non-trivial work; a later check in initMembers lets that cost
    // accumulate per frame and blow past the stack guard.
#ifdef QORE_MANAGE_STACK
    if (check_stack(xsink)) {
        return nullptr;
    }
#endif

    const QoreClass* object_class = obj_cls ? obj_cls : cls;
    const QoreTypeInfo* instantiated_type = qore_get_instantiated_object_type_info(object_class, object_type_info,
        xsink);
    if (qore_constructor_has_event(xsink)) {
        return nullptr;
    }

    // create the object in the context of the class being instantiated; this
    // can differ from the ambient caller for classes imported into child
    // Programs.
    QoreProgram* object_pgm = object_class->getProgram();
    if (!object_pgm) {
        object_pgm = getProgram();
    }
    QoreObject* self = new QoreObject(object_class, object_pgm);
    // the object is released as after an exception when a failure that is not one, such as a std::bad_alloc while
    // its members or the arguments of its constructor are made, ends the construction; the failure goes on to the
    // caller, which converts it (qore#8468)
    bool constructor_completed = false;
    try {
        if (instantiated_type) {
            self->setInstantiatedTypeInfo(instantiated_type);
        }

        ReferenceHolder<BCEAList> bceal(scl ? new BCEAList : nullptr, xsink);

        printd(5, "qore_class_private::execConstructor() class: %p %s::constructor() o: %p variant: %p\n", cls,
            name.c_str(), self, variant);

        // if we made at least one assignment, then scan the object for recursive references after all assignments
        bool need_scan = false;

        // instantiate members first
        initMembers(*self, need_scan, xsink);

        // scan object for recursive references after all member assignments
        if (need_scan) {
            LValueHelper lvh(*self, xsink);
        }

        if (!qore_constructor_has_event(xsink)) {
            // it's possible for constructor = 0 and variant != 0, when a class is instantiated to initialize a constant
            // and the matched variant is pending
            if (!constructor && !variant) {
                if (scl) { // execute superconstructors if any
                    // the constructors of the base classes run in the class's Program with its runtime parse
                    // options, as a constructor of the class would run them (qore#7513)
                    std::optional<QoreImplicitConstructorProgramHelper> icph;
                    QoreImplicitConstructorProgramHelper::enter(icph, *cls, rc, xsink);
                    if (!*xsink) {
                        CodeContextHelper cch(xsink, CT_BUILTIN, "constructor", self, this);
                        // the class has no constructor, so its call site is the location of no frame: the constructors
                        // of the base classes are located where their calls are given, as in a class with a constructor
                        QoreHideCallSiteHelper hide_call_site(true);

                        scl->execConstructors(self, *bceal, rc, xsink);
                    }
                }
            } else {
                if (!constructor) {
                    hm_method_t::const_iterator i = hm.find("constructor");
                    assert(i != hm.end());
                    constructor_completed = i->second->priv->evalConstructorWithPolicy<Lexical>(policy, variant, self,
                        args, *bceal, rc, xsink, tmp_args);
                } else {
                    constructor_completed = constructor->priv->evalConstructorWithPolicy<Lexical>(policy, variant,
                        self, args, *bceal, rc, xsink, tmp_args);
                }
                printd(5, "qore_class_private::execConstructor() class: %p %s done\n", cls, name.c_str());
            }
        }
    } catch (...) {
        // constructor_completed is false here: a failure in the call of the constructor, also one in the release of
        // its arguments after its code ran, leaves the object as a partial construction is left (obliterated, with no
        // destructor run)
        qore_release_failed_construction(self, constructor_completed, xsink);
        throw;
    }

    if (qore_constructor_has_event(xsink)) {
        qore_release_failed_construction(self, constructor_completed, xsink);
        printd(5, "qore_class_private::execConstructor() this: %p %s::constructor() o: %p, exception during construction "
            "or argument cleanup, releasing QoreObject and returning 0\n", this, name.c_str(), self);
        return nullptr;
    }

    printd(5, "qore_class_private::execConstructor() this: %p %s::constructor() returning o: %p\n", this, name.c_str(), self);
    return self;
}

QoreObject* qore_class_private::execConstructor(ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, const QoreListNode* args, const QoreClass* obj_cls,
        bool allow_abstract, const QoreTypeInfo* object_type_info, bool tmp_args) const {
    return execConstructorImpl<false>({}, xsink, rc, variant, args, obj_cls, allow_abstract, object_type_info, tmp_args);
}

QoreObject* qore_class_private::execConstructor(LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, const QoreListNode* args, const QoreClass* obj_cls,
        bool allow_abstract, const QoreTypeInfo* object_type_info, bool tmp_args) const {
    return execConstructorImpl<true>(policy, xsink, rc, variant, args, obj_cls, allow_abstract, object_type_info, tmp_args);
}

void qore_class_private::parseCommit() {
    //printd(5, "qore_class_private::parseCommit() %s this: %p cls: %p hm.size: %d sys: %d committed: %d\n", name.c_str(), this, cls, hm.size(), sys, committed);
    if (committed) {
        return;
    }

    if (!sys) {
        committed = true;

        if (parse_init_called) {
            parse_init_called = false;
        }

        if (parse_init_partial_called) {
            parse_init_partial_called = false;
        }

        if (has_new_user_changes) {
            // signature string: note the signature is updated in two places, here and in initializeIntern()
            QoreString csig;

            // add parent classes to signature if creating for the first time
            if (has_sig_changes && scl) {
                for (auto& i : *scl) {
                    if (!(*i).sclass) {
                        (*i).tryResolveClass(cls, true);
                        if (!(*i).sclass) {
                            continue;
                        }
                    }
                    (*i).sclass->priv->parseCommit();
                    // AOT loading skips initializeIntern(); inherit after the parent has committed.
                    inherit_builtin_member_gates(*this, *(*i).sclass->priv);
                    do_sig(csig, *i);
                }
            }

            // add the pending method variants to the signature in the order of the method names (qore#7458)
            if (has_sig_changes) {
                do_method_sigs(csig, hm, nullptr);
                do_method_sigs(csig, shm, "static");
            }

            // commit pending "normal" (non-static) method variants
            for (auto& i : hm) {
                bool is_new = i.second->priv->func->committedEmpty();
                i.second->priv->func->parseCommitMethod();
                if (is_new) {
                    checkAssignSpecial(i.second);
                    ++num_methods;
                    ++num_user_methods;
                }
            }

            // commit pending static method variants
            for (auto& i : shm) {
                bool is_new = i.second->priv->func->committedEmpty();
                i.second->priv->func->parseCommitMethod();
                if (is_new) {
                    ++num_static_methods;
                    ++num_static_user_methods;
                }
            }

            // commit abstract method variant list changes
            ahm.parseCommit();

            if (has_sig_changes) {
                // add all static vars to signature
                for (auto& i : vars.member_list) {
                    do_sig(csig, i);
                }

                for (auto& i : members.getList()) {
                    do_sig(csig, i);
                }
            }

            // set flags
            if (pending_has_public_memdecl) {
                if (!has_public_memdecl)
                    has_public_memdecl = true;
                pending_has_public_memdecl = false;
            }

            // process constants for signature
            if (has_sig_changes) {
                do_sig(csig, constlist);
            }

            // if there are any signature changes, then change the class' signature
            if (has_sig_changes) {
                if (!csig.empty()) {
                    printd(5, "qore_class_private::parseCommit() this:%p '%s' sig:\n%s", this, name.c_str(), csig.getBuffer());
                    hash.update(csig);
                }
                has_sig_changes = false;
            } else {
                assert(csig.empty());
            }

            // issue #2970: make member initialization list in correct order
            if (scl) {
                scl->sml.processMemberInitializationList(members, member_init.list);
            }
            // now add local members last
            addLocalMembersForInit();

            has_new_user_changes = false;
        } else {
#ifdef DEBUG
            for (auto& i : hm)
                assert(i.second->priv->func->pendingEmpty());
            for (auto& i : shm)
                assert(i.second->priv->func->pendingEmpty());
#endif
            assert(!pending_has_public_memdecl);
        }
    } else {
        assert(committed);
        assert(!pending_has_public_memdecl);
    }

    if (!hash) {
        hash.updateEmpty();
    }

    // we check base classes if they have public members if we don't have any
    // it's safe to call parseHasPublicMembersInHierarchy() because the 2nd stage
    // of parsing has completed without any errors (or we wouldn't be
    // running parseCommit())
    if (!has_public_memdecl && (scl ? scl->parseHasPublicMembersInHierarchy() : false)) {
        has_public_memdecl = true;
    }
    // the private access of the code of the class to the declarations of the classes that trusted code declared, as
    // the class's Program is now (qore#6843)
    if (!sys) {
        initSandboxAccess();
        // the declarations that sandboxed code may not serialize (qore#7146)
        initSandboxSerialization();
    }
    // the committed class is visible to running code, which reads its members without a lock (#6272); a module cannot
    // add members to it (#6422)
    members.freeze();
    markReachable();
}

void qore_class_private::addLocalMembersForInit() {
    // the list is complete when the local members have been added: getMemberInitCode() looks at it again
    member_init.code.store(-1, std::memory_order_relaxed);
    addLocalMembersForInit(member_init.list);
}

void qore_class_private::addLocalMembersForInit(member_init_list_t& l) const {
    for (auto& i : members.getList()) {
        // skip imported members, and members held in external storage, which have no value in the object
        if (!i.second->local() || i.second->getAccessors()) {
            continue;
        }

        const qore_class_private* member_class_ctx = i.second->getClassContext(this);
        // local members can only be stored in the standard object hash or in the private:internal hash for this class
        assert(!member_class_ctx || member_class_ctx == this);
        l.push_back(member_init_entry_t(i.first, i.second, member_class_ctx));
    }
}

void qore_class_private::parseCommitRuntimeInit(ExceptionSink* xsink) {
    assert(initialized);
    if (parseCommitRuntimeInitDone) {
        return;
    }
    parseCommitRuntimeInitDone = true;

    // Delayed constant and static variable init expressions have the same
    // lexical class context as parseInit(); preserve it for unqualified class
    // constants, class names, and private class access during runtime eval.
    QoreParseClassHelper qpch(cls);

    // finalize constant initialization
    constlist.parseCommitRuntimeInit();

    // issue #2885: ensure that static class initialization is only performed once
    if (!static_init) {
        static_init = true;
        // add all pending static vars to real list and initialize them
        vars.parseCommitRuntimeInit(xsink);
    }
}

void qore_class_private::stampForeignBuiltinMethod(MethodVariantBase* variant) const {
    // a method that the code of another module than the class's adds (in that module's context) is that module's
    // code: it enforces what its own stamp says, at most what the class enforces (qore#7832)
    const char* ctx = get_module_context_name();
    if (!ctx || from_module == ctx) {
        return;
    }
    if (BuiltinFunctionVariantBase* b = dynamic_cast<BuiltinFunctionVariantBase*>(variant)) {
        // at most what the class enforces: intersected when the variant is checked, so that the class's value counts
        // as set when the check is made (see qore_variant_uncontrolled_api_implied_domain())
        b->own_enforced = true;
    }
}

void qore_class_private::addBuiltinMethod(const char* mname, MethodVariantBase* variant) {
    assert(strcmp(mname, "constructor"));
    assert(strcmp(mname, "destructor"));
    assert(strcmp(mname, "copy"));
    stampForeignBuiltinMethod(variant);

    if (!sys) {
        sys = committed = true;
    }

    hm_method_t::iterator i = hm.find(mname);
    QoreMethod* nm;
    if (i == hm.end()) {
        MethodFunctionBase* m = new BuiltinNormalMethod(cls, mname);
        nm = new QoreMethod(cls, m, false);
        insertBuiltinMethod(nm);
    } else {
        nm = i->second;
    }

    // set the pointer from the variant back to the owning method
    variant->setMethod(nm);

    nm->priv->addBuiltinVariant(variant);

    if (variant->isAbstract()) {
        ahm.addAbstractVariant(mname, variant);
    } else {
        ahm.overrideAbstractVariant(mname, variant);
    }
    // the class and its subclasses resolved by QoreClass::runtimeResolveAbstractMethods() are resolved again by its
    // next call for them (qore#7993)
    bumpAbstractGeneration();
    qore_bump_method_dispatch_epoch();
}

void qore_class_private::addBuiltinStaticMethod(const char* mname, MethodVariantBase* variant) {
    assert(strcmp(mname, "constructor"));
    assert(strcmp(mname, "destructor"));
    stampForeignBuiltinMethod(variant);

    if (!sys) {
        sys = committed = true;
    }

    hm_method_t::iterator i = shm.find(mname);
    QoreMethod* nm;
    if (i == shm.end()) {
        MethodFunctionBase* m = new BuiltinStaticMethod(cls, mname);
        nm = new QoreMethod(cls, m, true);
        insertBuiltinStaticMethod(nm);
    } else {
        nm = i->second;
    }

    // set the pointer from the variant back to the owning method
    variant->setMethod(nm);

    nm->priv->addBuiltinVariant(variant);
    qore_bump_method_dispatch_epoch();
}

void qore_class_private::addBuiltinConstructor(BuiltinConstructorVariantBase* variant) {
    stampForeignBuiltinMethod(variant);
    if (!sys) {
        sys = committed = true;
    }

    QoreMethod* nm;
    if (!constructor) {
        MethodFunctionBase* m = new ConstructorMethodFunction(cls);
        nm = new QoreMethod(cls, m, false);
        constructor = nm;
        insertBuiltinMethod(nm, true);
    } else {
        nm = const_cast<QoreMethod*>(constructor);
    }

    // set the pointer from the variant back to the owning method
    variant->setMethod(nm);

    nm->priv->addBuiltinVariant(variant);
}

void qore_class_private::addBuiltinDestructor(BuiltinDestructorVariantBase* variant) {
    if (!sys) {
        sys = committed = true;
    }

    assert(!destructor);
    DestructorMethodFunction *m = new DestructorMethodFunction(cls);
    QoreMethod* qm = new QoreMethod(cls, m, false);
    destructor = qm;
    insertBuiltinMethod(qm, true);
    // set the pointer from the variant back to the owning method
    variant->setMethod(qm);

    qm->priv->addBuiltinVariant(variant);
}

void qore_class_private::addBuiltinCopyMethod(BuiltinCopyVariantBase* variant) {
    if (!sys) {
        sys = committed = true;
    }

    assert(!copyMethod);
    CopyMethodFunction *m = new CopyMethodFunction(cls);
    QoreMethod* qm = new QoreMethod(cls, m, false);
    copyMethod = qm;
    insertBuiltinMethod(qm, true);
    // set the pointer from the variant back to the owning method
    variant->setMethod(qm);

    qm->priv->addBuiltinVariant(variant);
}

void qore_class_private::setBuiltinSystemConstructor(BuiltinSystemConstructorBase* m) {
    if (!sys) {
        sys = committed = true;
    }

    assert(!system_constructor);
    QoreMethod* qm = new QoreMethod(cls, m, false);
    qm->priv->setBuiltin();
    system_constructor = qm;
}

void qore_class_private::setPublic() {
    assert(!pub);
    pub = true;
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreListNode* BCEAList::findArgsImpl(LexicalSemanticPolicy& policy, qore_classid_t classid, bool* aexeced, const AbstractQoreFunctionVariant*& variant, const QoreProgramLocation*& loc) {
    bceamap_t::iterator i = lower_bound(classid);
    // not found
    if (i == end() || i->first != classid) {
        auto node = std::make_unique<BCEANode>();
        insert(i, bceamap_t::value_type(classid, node.get()));
        node.release();
        *aexeced = false;
        variant = nullptr;
        return nullptr;
    }

    // already executed
    if (i->second->execed) {
        *aexeced = true;
        variant = nullptr;
        return nullptr;
    }

    // found and not yet executed
    *aexeced = false;
    i->second->execed = true;
    variant = i->second->variant;
    loc = i->second->loc;
    if constexpr (Lexical) policy = i->second->semantic_policy;
    return i->second->args;
}

bool BCEAList::isConstructedOrGiven(qore_classid_t classid) const {
    bceamap_t::const_iterator i = lower_bound(classid);
    if (i == end() || i->first != classid) {
        return false;
    }
    // a node only walked for a class without a constructor (visitNoConstructorClass()) gives nothing
    return i->second->execed || i->second->args_set;
}

bool BCEAList::visitNoConstructorClass(qore_classid_t classid) {
    bceamap_t::iterator i = lower_bound(classid);
    if (i == end() || i->first != classid) {
        auto n = std::make_unique<BCEANode>(false);
        n->walked = true;
        insert(i, bceamap_t::value_type(classid, n.get()));
        n.release();
        return false;
    }
    if (i->second->walked) {
        return true;
    }
    i->second->walked = true;
    return false;
}

QoreListNode* BCEAList::findArgs(qore_classid_t classid, bool* aexeced, const AbstractQoreFunctionVariant*& variant, const QoreProgramLocation*& loc) {
    LexicalSemanticPolicy unused;
    return findArgsImpl<false>(unused, classid, aexeced, variant, loc);
}

QoreListNode* BCEAList::findArgs(LexicalSemanticPolicy& policy, qore_classid_t classid, bool* aexeced, const AbstractQoreFunctionVariant*& variant, const QoreProgramLocation*& loc) {
    return findArgsImpl<true>(policy, classid, aexeced, variant, loc);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE int BCEAList::addImpl(LexicalSemanticPolicy policy, qore_classid_t classid, const QoreListNode* arg, const AbstractQoreFunctionVariant* variant, const QoreProgramLocation* loc, ExceptionSink* xsink) {
    // see if class already exists in the list
    bceamap_t::iterator i = lower_bound(classid);
    bool n = ((i == end() || i->first != classid));
    if (!n) {
        // a builtin constructor gave the arguments (QoreObject::execBaseClassConstructors()) before this base class
        // argument list, also if the class has been constructed with them since: they are not replaced, and the
        // caller raises the error with the names of the classes (qore#8874)
        if (i->second->by_builtin) [[unlikely]] {
            return 1;
        }
        // a duplicate base class argument list is ignored: the first list given for the class is used (qore#9076)
        if (i->second->execed || i->second->args_set) {
            return 0;
        }
    }

    // save arguments for evaluation in the constructor
    if (n) {
        auto node = std::make_unique<BCEANode>(loc, nullptr, variant);
        if constexpr (Lexical) {
            node->semantic_policy = policy;
        }
        // insert before taking the list reference so a bad_alloc in insert() cannot leak either (qore#9076)
        bceamap_t::iterator inserted = insert(i, bceamap_t::value_type(classid, node.get()));
        node.release();
        if (arg) {
            inserted->second->args = arg->listRefSelf();
        }
    } else {
        assert(!i->second->loc);
        assert(!i->second->args);
        assert(!i->second->variant);
        assert(!i->second->execed);
        assert(!i->second->args_set);
        i->second->loc = loc;
        i->second->args = arg ? arg->listRefSelf() : nullptr;
        i->second->variant = reinterpret_cast<const MethodVariant*>(variant);
        i->second->args_set = true;
        if constexpr (Lexical) {
            i->second->semantic_policy = policy;
        }
    }
    return 0;
}

int BCEAList::add(qore_classid_t classid, const QoreListNode* arg, const AbstractQoreFunctionVariant* variant, const QoreProgramLocation* loc, ExceptionSink* xsink) {
    return addImpl<false>({}, classid, arg, variant, loc, xsink);
}

int BCEAList::add(LexicalSemanticPolicy policy, qore_classid_t classid, const QoreListNode* arg, const AbstractQoreFunctionVariant* variant, const QoreProgramLocation* loc, ExceptionSink* xsink) {
    return addImpl<true>(policy, classid, arg, variant, loc, xsink);
}

int BCEAList::addFromBuiltinConstructor(qore_classid_t classid, const QoreListNode* args, ExceptionSink* xsink) {
    assert(!isConstructedOrGiven(classid));
    // the variant is found at run time from the arguments, as for a base class argument list whose variant was not
    // resolved
    if (addImpl<false>({}, classid, args, nullptr, nullptr, xsink)) {
        return -1;
    }
    bceamap_t::iterator i = lower_bound(classid);
    assert(i != end() && i->first == classid && !i->second->execed);
    i->second->by_builtin = true;
    return 0;
}

void BCEAList::deref(ExceptionSink* xsink) {
    bceamap_t::iterator i;
    while ((i = begin()) != end()) {
        BCEANode* n = i->second;
        erase(i);

        if (n->args)
            n->args->deref(xsink);
        delete n;
    }
    delete this;
}

// resolves classes, parses arguments, and attempts to find constructor variant
int BCANode::parseInit(BCList* bcl, const char* classname) {
    QoreClass* sclass = nullptr;
    if (ns) {
        sclass = qore_root_ns_private::parseFindScopedClass(loc, *ns);
        assert(!sclass || sclass->priv);
        printd(5, "BCANode::parseInit() this: %p resolved named scoped %s -> %p\n", this, ns->ostr, sclass);
        delete ns;
        ns = nullptr;
    } else {
        sclass = qore_root_ns_private::parseFindClass(loc, name);
        assert(!sclass || sclass->priv);
        printd(5, "BCANode::parseInit() this: %p resolved %s -> %p\n", this, name, sclass);
        free(name);
        name = nullptr;
    }

    int err = 0;

    if (sclass) {
        if (!bcl->match(sclass)) {
            parse_error(*loc, "%s in base constructor argument list is not a base class of %s", sclass->getName(),
                classname);
            err = -1;
        } else {
            classid = sclass->getID();

            // find constructor variant
            const QoreMethod* m = qore_class_private::get(*sclass)->parseGetConstructor();
            QoreParseContext parse_context;
            parse_context.oflag = qore_class_private::getSelfId(*sclass);
            if (m) {
                // the variant search of the class's own call of the constructor of its base class sees the private
                // constructors of a class that trusted code declared also in a class that sandboxed code declared, so
                // that it selects the constructor that it selects for any subclass; only the search of the call
                // itself, not the parse of its arguments (qore#6843)
                QoreSandboxSuperCall sc;
                sc.constructor = m;
                {
                    QoreSandboxSuperCallParseHelper super_call(static_cast<FunctionCallBase*>(this), sc);
                    err = parseArgsVariant(loc, parse_context, qore_method_private::get(*m)->getFunction(), nullptr);
                }
                // a private constructor that it selects is private:internal for a class that sandboxed code
                // declared, unless QoreSandboxBaseInitializerPrivateCtor allows it
                if (!err && !QoreSandboxBaseInitializerPrivateCtor
                        && qore_class_private::parseCheckSandboxBaseConstructor(loc, variant, parse_get_class_priv())) {
                    err = -1;
                }
            } else {
                if (parse_args) {
                    parse_error(*loc, "base class %s of %s has no constructor and cannot be passed constructor "
                        "arguments", sclass->getName(), classname);
                    err = -1;
                }
            }
            if (parse_context.lvids) {
                parse_error(*loc, "illegal local variable declaration in base class constructor argument");
                while (parse_context.lvids--) {
                    pop_local_var();
                }
                if (!err) {
                    err = -1;
                }
            }
        }
    }
    return err;
}

BCNode::BCNode(const BCNode &old) : loc(old.loc), type_info(old.type_info), sclass(old.sclass),
        access(old.access), is_virtual(old.is_virtual),
        parameterized_parent_registered(old.parameterized_parent_registered), parent_only(old.parent_only) {
    assert(!old.cname);
    assert(!old.cstr);
    assert(!old.parsed_type);
    assert(old.sclass);
    if (old.held_ref.load(std::memory_order_acquire)) {
        qore_class_private::refClass(*sclass);
        held_ref.store(true, std::memory_order_relaxed);
    }
}

BCNode::~BCNode() {
    delete cname;
    if (cstr) {
        free(cstr);
    }
    delete parsed_type;
    if (held_ref.load(std::memory_order_acquire)) {
        assert(sclass);
        qore_release_base_class(sclass);
    }
}

void BCNode::holdUnreferencedClass(const QoreClass* cls) {
    if (held_ref.load(std::memory_order_acquire) || !sclass
            || qore_class_private::get(*cls)->referencesAncestor(*sclass->priv)) {
        return;
    }
    // the thread that initializes the class and the thread that completes a parent class can both get here for the
    // node: one reference is taken
    bool expected = false;
    if (held_ref.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        qore_class_private::refClass(*sclass);
    }
}

void BCNode::resolveCopy(std::vector<QoreClass*>& released) {
    QoreClass* old = sclass;
    assert(old->priv->new_copy);
    sclass = old->priv->new_copy;
    if (held_ref.load(std::memory_order_acquire)) {
        // the caller made room in the vector
        qore_class_private::refClass(*sclass);
        released.push_back(old);
    }
}

void BCNode::setClassPointer(QoreClass* qc) {
    // normalize to the canonical (primary) class pointer; see the declaration for details
    sclass = qc ? qore_class_private::get(*qc)->cls : nullptr;
}

int BCNode::tryResolveClass(QoreClass* cls, bool raise_error) {
    if (!sclass) {
        // the parent class is named in the class's own type parameters, also when it is resolved while generic code
        // is parsed (qore#7136)
        DeclarationTypeParamScopeHelper type_param_scope;
        // issue #6710: a parent class name is resolved in the namespace of the class that inherits it, as any other
        // class name in the class's code is; the hierarchy is resolved outside of that namespace (for all classes at
        // once, or when a class is first reached from code anywhere), where the current parse namespace is another
        // one, so that an unqualified name would find a class of the same name in another namespace first
        OptionalNamespaceParseContextHelper onspch(qore_class_private::get(*cls)->getDeclaringNamespace());
        // the parent class is named without type arguments (qore#6082)
        const bool raw_parent = !parsed_type;
        if (parsed_type) {
            QoreClass* qc = qore_root_ns_private::parseFindScopedClass(loc, *parsed_type->cscope, false);
            if (qc && parsed_type->cscope->size() == 1
                && qore_class_private::get(*qc) == qore_class_private::get(*cls)) {
                // issue #6710: a class cannot inherit itself, so the name of the class in its own namespace names
                // another class of the name: it is resolved without the current namespace, as it was before (ex:
                // "namespace N { class C<T> inherits C<int> {} }" inherits a class C of the root namespace)
                NamespaceParseContextHelper nspch(nullptr);
                qc = qore_root_ns_private::parseFindScopedClass(loc, *parsed_type->cscope, false);
            }
            if (!qc && raise_error) {
                // raises the parse error for the class that cannot be found
                qore_root_ns_private::parseFindScopedClass(loc, *parsed_type->cscope, true);
            }
            if (qc) {
                assert(qc->priv);
                if (!qc->hasTypeParameters()) {
                    parseException(*loc, "PARSE-TYPE-ERROR",
                        "cannot inherit '%s' as '%s': class '%s' does not declare type parameters",
                        qc->getName(), QoreParseTypeInfo::getName(parsed_type), qc->getName());
                    return -1;
                }

                size_t expected = qc->getTypeParameterCount();
                size_t required = qc->getTypeParameterRequiredCount();
                size_t actual = parsed_type->subtypes.size();
                if (actual < required || actual > expected) {
                    if (expected == required) {
                        parseException(*loc, "PARSE-TYPE-ERROR",
                            "cannot inherit '%s': class '%s' expects %d type argument%s, but %d %s provided",
                            QoreParseTypeInfo::getName(parsed_type), qc->getName(), (int)expected,
                            expected == 1 ? "" : "s", (int)actual, actual == 1 ? "was" : "were");
                    } else {
                        parseException(*loc, "PARSE-TYPE-ERROR",
                            "cannot inherit '%s': class '%s' expects between %d and %d type arguments (%d "
                            "defaulted), but %d %s provided",
                            QoreParseTypeInfo::getName(parsed_type), qc->getName(), (int)required, (int)expected,
                            (int)(expected - required), (int)actual, actual == 1 ? "was" : "were");
                    }
                    return -1;
                }

                type_vec_t type_args;
                type_args.reserve(expected);
                int err = 0;
                {
                    QoreParseClassHelper qpch(cls);
                    for (QoreParseTypeInfo* arg : parsed_type->subtypes) {
                        const QoreTypeInfo* arg_type = QoreParseTypeInfo::resolveAny(arg, loc, err);
                        if (err) {
                            return -1;
                        }
                        type_args.push_back(arg_type);
                    }
                }
                if (actual < expected) {
                    // Explicit arguments belong to the inherits clause. Omitted arguments come from the
                    // parent declaration and use its namespace and type parameters (#7230).
                    QoreParseClassHelper parent_context(qc);
                    for (size_t i = actual; i < expected; ++i) {
                        std::unique_ptr<QoreParseTypeInfo> default_pti(
                            qore_parse_type_string_to_pti(qc->getTypeParameterDefaultType(i)));
                        if (!default_pti) {
                            parseException(*loc, "PARSE-TYPE-ERROR",
                                "cannot inherit '%s': could not parse default type '%s' for class '%s' type "
                                "parameter '%s'", QoreParseTypeInfo::getName(parsed_type),
                                qc->getTypeParameterDefaultType(i), qc->getName(), qc->getTypeParameterName(i));
                            return -1;
                        }
                        const QoreTypeInfo* arg_type = QoreParseTypeInfo::resolveAny(default_pti.get(), loc, err);
                        if (err) {
                            return -1;
                        }
                        type_args.push_back(arg_type);
                    }
                }

                type_info = qc->getTypeInfo(type_args, parsed_type->or_nothing);
                sclass = qc;
                printd(5, "BCNode::tryResolveClass() %s inheriting %s (%p) as %s\n", cls->getName(),
                    parsed_type->cscope->ostr, sclass, QoreTypeInfo::getName(type_info));
                delete parsed_type;
                parsed_type = nullptr;
            } else {
                printd(5, "BCNode::tryResolveClass() %s cannot resolve %s\n", cls->getName(),
                    QoreParseTypeInfo::getName(parsed_type));
            }
        } else if (cname) {
            // if the class cannot be found, RootQoreNamespace::parseFindScopedClass() will throw the appropriate exception
            sclass = qore_root_ns_private::parseFindScopedClass(loc, *cname, raise_error);
            if (sclass) {
                assert(sclass->priv);
                printd(5, "BCNode::tryResolveClass() %s inheriting %s (%p)\n", cls->getName(), cname->ostr, sclass);
                delete cname;
                cname = nullptr;
            } else {
                printd(5, "BCNode::tryResolveClass() %s cannot resolve %s\n", cls->getName(), cname->ostr);
            }
        } else {
            // issue #3005: cstr may be nullptr in case of a previous parse error
            if (cstr) {
                sclass = qore_root_ns_private::parseFindClass(loc, cstr, false);
                if (sclass && qore_class_private::get(*sclass) == qore_class_private::get(*cls)) {
                    // issue #6710: a class cannot inherit itself, so the name of the class in its own namespace
                    // names another class of the name: it is resolved without the current namespace, as it was
                    // before (ex: "namespace N { class C inherits C {} }" inherits a class C of the root namespace)
                    NamespaceParseContextHelper nspch(nullptr);
                    sclass = qore_root_ns_private::parseFindClass(loc, cstr, false);
                }
                if (!sclass && raise_error) {
                    parse_error(*loc, "reference to undefined class '%s'", cstr);
                }
                if (sclass) {
                    assert(sclass->priv);
                    printd(5, "BCNode::tryResolveClass() %s inheriting %s (%p)\n", cls->getName(), cstr, sclass);
                    free(cstr);
                    cstr = nullptr;
                } else {
                    printd(5, "BCNode::tryResolveClass() %s cannot resolve %s\n", cls->getName(), cstr);
                }
            }
        }
        // store the canonical (primary) class pointer for the resolved class and not a wrapper for a
        // class imported into this Program
        setClassPointer(sclass);
        if (cls == sclass) {
            parse_error(*cls->priv->loc, "class '%s' cannot inherit itself", cls->getName());
            assert(cls->priv->scl);
            cls->priv->scl->valid = false;
            sclass = nullptr;
        }
        // a generic class is inherited with type arguments, as it is instantiated with them; the classes that
        // default to a value-erased instance for raw use (legacy_raw) can be inherited without (qore#6082)
        if (sclass && raw_parent && sclass->hasTypeParameters()
            && !qore_class_private::get(*sclass)->rawConstructionDefaultsToAuto()) {
            parseException(*loc, "MISSING-TYPE-ARGUMENTS", "cannot inherit generic class '%s' without type "
                "arguments; use '%s<auto>' for an explicitly value-erased parent", sclass->getName(),
                sclass->getName());
            assert(cls->priv->scl);
            cls->priv->scl->valid = false;
            sclass = nullptr;
        }
        if (sclass && type_info && !parameterized_parent_registered) {
            cls->priv->addParameterizedVirtualBase(type_info);
            parameterized_parent_registered = true;
        }
        //printd(5, "BCNode::tryResolveClass() cls: %p '%s' inherits %p '%s' final: %d\n", cls, cls->getName(),
        //  sclass, sclass ? sclass->getName() : "n/a", sclass ? sclass->priv->final : 0);
        // inheriting a deprecated class (qore#95); the class is resolved here once
        if (sclass) {
            sclass->priv->parseCheckDeprecated(loc, cls->priv);
        }
    }
    return sclass ? 0 : -1;
}

int BCNode::initializeHierarchy(QoreClass* cls, qcp_set_t& qcp_set) {
    tryResolveClass(cls, true);
    int rc = 0;
    // recursively add base classes to special method list
    if (sclass) {
        if (!qcp_set.insert(sclass->priv).second) {
            // issue #2317: ensure that the class is really recursive in the inheritance list before throwing an
            // exception
            if (sclass->priv->scl && sclass->priv->scl->findInHierarchy(*sclass->priv)) {
                parse_error(*sclass->priv->loc, "circular reference in class hierarchy, '%s' is an ancestor of " \
                    "itself", sclass->getName());
                if (sclass->priv->scl) {
                    sclass->priv->scl->valid = false;
                }
                // the edge that closes the cycle is removed, as for a class that inherits itself
                // (tryResolveClass()): the code of the classes is still parsed, and the lookups that do not check the
                // validity of a hierarchy (the run-time ones, which a parse-time check such as the private access of a
                // pseudo-method lookup uses) would otherwise follow the cycle forever (qore#7464); the parent class is
                // not resolved again, as its name was released when it was resolved
                sclass = nullptr;
                return -1;
            }
            return 0;
        }
        if (sclass->priv->final) {
            parse_error(*cls->priv->loc, "class '%s' cannot inherit 'final' class '%s'", cls->getName(),
                sclass->getName());
            rc = -1;
        }

        // a class being parsed initializes its hierarchy once, as parseResolveHierarchy() does: another subclass of the
        // same class, or the class's own resolution, must not add the base class methods to the inheritance lists of
        // its methods again (issue #6466); a committed class adds nothing, as its methods are not new
        qore_class_private* spriv = sclass->priv;
        if (spriv->scl) {
            if (spriv->committed || !spriv->parse_resolve_hierarchy) {
                if (!spriv->committed) {
                    spriv->parse_resolve_hierarchy = true;
                }
                if (spriv->initializeHierarchy(qcp_set) && !rc) {
                    rc = -1;
                }
            } else if (!spriv->scl->valid && !rc) {
                // the class's hierarchy was rejected when it was initialized (ex: a circular hierarchy): the subclass
                // fails too, so that it does not walk the invalid hierarchy to set up its own inheritance lists
                rc = -1;
            }
        }
    }
    return rc;
}

int BCNode::initializeMembers(QoreClass* cls) {
    if (!sclass) {
        return 0;
    }
    qore_class_private* spriv = sclass->priv;
    int err = 0;
    // a builtin parent class that is still getting base classes resolves its members when it is complete: a builtin
    // subclass imports the members that it has now, and gets the rest once the data of the parent class are final
    // (qore#7701)
    bool sys_child = cls->priv->sys && spriv->sys;
    if (!sys_child || spriv->ancestry_closed.load(std::memory_order_acquire)) {
        err = spriv->initializeMembers();
    }
    if (cls->priv->sys) {
        inherit_builtin_member_gates(*cls->priv, *spriv);
        if (sys_child && !spriv->dataFinal()) {
            cls->priv->data_partial = true;
        }
    }
    // import all base class member definitions into this class
    cls->priv->parseImportMembers(*sclass->priv, access);
    return err;
}

int BCNode::initialize(QoreClass* cls) {
    if (!sclass) {
        return 0;
    }
    assert(sclass);
    int rc = 0;

    rc = sclass->priv->initializeIntern();
    inherit_builtin_member_gates(*cls->priv, *sclass->priv);
    // include all base class domains in this class's domain
    if (!sclass->priv->addBaseClassesToSubclass(cls, is_virtual)) {
        // the list of ancestors of the class can have another class with the ID of the base class (qore#8504)
        holdUnreferencedClass(cls);
        cls->priv->domain |= sclass->priv->domain;
        // import all base class member definitions into this class
        //cls->priv->parseImportMembers(*sclass->priv, access);
    }
    if (sclass->priv->final) {
        parse_error(*cls->priv->loc, "class '%s' cannot inherit 'final' class '%s'", cls->getName(),
            sclass->getName());
        if (!rc) {
            rc = -1;
        }
    }

    return rc;
}

bool BCNode::isBaseClass(QoreClass* qc, bool toplevel) const {
    if (!sclass)
        return false;

    if (!toplevel && access >= Internal)
        return false;

    //printd(5, "BCNode::isBaseClass() %p %s (%d) == %s (%d)\n", this, qc->getName(), qc->getID(), sclass->getName(), sclass->getID());
    if (qc->getID() == sclass->getID() || (sclass->priv->scl && sclass->priv->scl->isBaseClass(qc, false))) {
        //printd(5, "BCNode::isBaseClass() %p %s (%d) TRUE\n", this, qc->getName(), qc->getID());
        return true;
    }
    return false;
}

const QoreMethod* BCNode::runtimeFindCommittedMethod(const char* name, ClassAccess& n_access, const qore_class_private* class_ctx, bool allow_internal) const {
    if (!sclass)
        return nullptr;

    if (access >= Internal && !allow_internal)
        return nullptr;

    const QoreMethod* m = sclass->priv->runtimeFindCommittedMethodIntern(name, n_access, class_ctx);
    if (m && n_access < access)
        n_access = access;

    return m;
}

const QoreMethod* BCNode::runtimeFindCommittedStaticMethod(const char* name, ClassAccess& n_access, const qore_class_private* class_ctx, bool allow_internal) const {
    if (!sclass)
        return nullptr;

    if (access >= Internal && !allow_internal)
        return nullptr;

    const QoreMethod* m = sclass->priv->runtimeFindCommittedStaticMethodIntern(name, n_access, class_ctx);
    if (m && n_access < access)
        n_access = access;

    return m;
}

const QoreMethod* BCNode::parseFindNormalMethod(const char* name, const qore_class_private* class_ctx, bool allow_internal) const {
    // sclass can be 0 if the class could not be found during parse initialization
    if (!sclass)
        return nullptr;

    if (access > Public && (!class_ctx || (access == Internal && !allow_internal)))
        return nullptr;

    return sclass->priv->parseFindNormalMethodIntern(name, class_ctx);
}

const QoreMethod* BCNode::parseFindStaticMethod(const char* name, const qore_class_private* class_ctx, bool allow_internal) const {
    // sclass can be 0 if the class could not be found during parse initialization
    if (!sclass)
        return nullptr;

    if (access > Public && (!class_ctx || (access == Internal && !allow_internal)))
        return nullptr;

    return sclass->priv->parseFindStaticMethodIntern(name, class_ctx);
}

const QoreMethod* BCNode::parseResolveSelfMethod(const QoreProgramLocation* loc, const char* name, const qore_class_private* class_ctx, bool allow_internal) const {
    // sclass can be 0 if the class could not be found during parse initialization
    if (!sclass)
        return nullptr;

    if (access >= Internal && !allow_internal)
        return nullptr;

    sclass->priv->initialize();
    return sclass->priv->parseResolveSelfMethodIntern(loc, name, class_ctx);
}

const QoreMemberInfo* BCNode::parseFindMember(const char* mem, const qore_class_private*& qc, ClassAccess& n_access, bool toplevel) const {
    // sclass can be 0 if the class could not be found during parse initialization
    if (!sclass)
        return nullptr;

    if (access >= Internal && !toplevel)
        return nullptr;

    const QoreMemberInfo* rv = sclass->priv->parseFindMemberNoInit(mem, qc, n_access, false);
    if (rv && n_access < access)
        n_access = access;
    return rv;
}

const QoreVarInfo* BCNode::parseFindVar(const char* name, const qore_class_private*& qc, ClassAccess& n_access, bool toplevel) const {
    // sclass can be 0 if the class could not be found during parse initialization
    if (!sclass)
        return nullptr;

    if (access >= Internal && !toplevel)
        return nullptr;

    const QoreVarInfo* vi = sclass->priv->parseFindVar(name, qc, n_access, false);
    if (vi && n_access < access)
        n_access = access;
    return vi;
}

const QoreClass* BCNode::getClass(qore_classid_t cid, ClassAccess& n_access, bool toplevel) const {
    // sclass can be 0 if the class could not be found during parse initialization
    if (!sclass)
        return nullptr;

    if (access >= Internal && !toplevel)
        return nullptr;

    const QoreClass* qc = (sclass->getID() == cid) ? sclass : sclass->priv->getClassIntern(cid, n_access, false);
    if (qc && n_access < access)
        n_access = access;

    return qc;
}

const QoreClass* BCNode::getClass(const qore_class_private& qc, ClassAccess& n_access, bool toplevel) const {
    // sclass can be 0 if the class could not be found during parse initialization
    if (!sclass)
        return nullptr;

    if (access >= Internal && !toplevel)
        return nullptr;

    const QoreClass* rv = sclass->priv->getClassIntern(qc, n_access, false);

    if (rv && n_access < access)
        n_access = access;

    return rv;
}

const QoreClass *BCNode::parseGetClass(const qore_class_private& qc, ClassAccess& n_access, bool toplevel) const {
    // sclass can be 0 if the class could not be found during parse initialization
    if (!sclass)
        return nullptr;

    if (access >= Internal && !toplevel)
        return nullptr;

    const QoreClass* rv = sclass->priv->parseGetClassIntern(qc, n_access, false);

    if (rv && n_access < access)
        n_access = access;

    return rv;
}

const QoreClass* BCNode::getAccessClass(const qore_class_private& qc, ClassAccess& n_access, bool toplevel) const {
    // sclass can be 0 if the class could not be found during parse initialization
    if (!sclass) {
        return nullptr;
    }

    if (access >= Internal && !toplevel) {
        return nullptr;
    }

    const QoreClass* rv = sclass->priv->getAccessClassIntern(qc, n_access, false);

    if (rv && n_access < access) {
        n_access = access;
    }

    return rv;
}

bool BCNode::inHierarchy(const qore_class_private& qc, ClassAccess& n_access) const {
    // sclass can be 0 if the class could not be found during parse initialization
    if (!sclass) {
        return false;
    }

    bool rv = sclass->priv->inHierarchy(qc, n_access);

    if (rv && n_access < access) {
        n_access = access;
    }

    return rv;
}

bool BCNode::inHierarchyStrict(const qore_class_private& qc, ClassAccess& n_access) const {
    // sclass can be 0 if the class could not be found during parse initialization
    if (!sclass) {
        return false;
    }

    bool rv = sclass->priv->inHierarchyStrict(qc, n_access);

    if (rv && n_access < access) {
        n_access = access;
    }

    return rv;
}

bool BCNode::inAccessHierarchy(const qore_class_private& qc, ClassAccess& n_access) const {
    // sclass can be 0 if the class could not be found during parse initialization
    if (!sclass) {
        return false;
    }

    bool rv = sclass->priv->inAccessHierarchy(qc, n_access);

    if (rv && n_access < access) {
        n_access = access;
    }

    return rv;
}

bool BCNode::runtimeIsPrivateMember(const char* str, bool toplevel) const {
    if (!sclass)
        return false;

    if (access >= Internal && !toplevel)
        return false;

    return sclass->priv->runtimeIsPrivateMemberIntern(str, false);
}

QoreValue BCNode::parseFindConstantValue(const char* cname, const QoreTypeInfo*& typeInfo, bool& found,
        const qore_class_private* class_ctx, bool allow_internal, const QoreProgramLocation* consumer_loc) const {
    // sclass can be 0 if the class could not be found during parse initialization
    if (!sclass)
        return QoreValue();

    if (access >= Internal && !allow_internal)
        return QoreValue();

    return sclass->priv->parseFindConstantValueIntern(cname, typeInfo, found, class_ctx, consumer_loc);
}

bool BCNode::parseCheckHierarchy(const QoreClass* cls, ClassAccess& n_access, bool toplevel) const {
    // sclass can be 0 if the class could not be found during parse initialization
    if (!sclass)
        return false;

    if (access >= Internal && !toplevel)
        return false;

    if (sclass->priv->parseCheckHierarchyIntern(cls, n_access, false)) {
        //printd(5, "BCNode::parseCheckHierarchy() '%s' '%s' access: %s n_access: %s\n", sclass->getName(), cls->getName(), privpub(access), privpub(n_access));
        if (n_access < access)
            n_access = access;
        return true;
    }

    return false;
}

QoreVarInfo* BCNode::parseFindStaticVar(const char* vname, const QoreClass*& qc, ClassAccess& n_access, bool check, bool toplevel) const {
    // sclass can be 0 if the class could not be found during parse initialization
    if (!sclass)
        return nullptr;

    if (access >= Internal && !toplevel)
        return nullptr;

    QoreVarInfo* vi = sclass->priv->parseFindStaticVarIntern(vname, qc, n_access, check, false);
    if (vi && n_access < access)
        n_access = access;

    return vi;
}

const ConstantEntry* BCNode::findConstantEntry(const char* name) const {
    assert(sclass);
    return sclass->priv->findConstantEntry(name);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE void BCNode::execConstructorsImpl(LexicalSemanticPolicy policy, QoreObject* o, BCEAList* bceal, RuntimeConfig& rc, ExceptionSink* xsink) const {
    //printd(5, "BCNode::execConstructors() %s::constructor() o: %p (for subclass %s) virtual: %d\n", sclass->getName(), o, o->getClass()->getName(), is_virtual);

    // do not execute constructors for virtual base classes
    if (is_virtual)
        return;
    if constexpr (Lexical) sclass->priv->execBaseClassConstructor({}, o, bceal, rc, xsink);
    else sclass->priv->execBaseClassConstructor(o, bceal, rc, xsink);
}

void BCNode::execConstructors(QoreObject* o, BCEAList* bceal, RuntimeConfig& rc, ExceptionSink* xsink) const {
    return execConstructorsImpl<false>({}, o, bceal, rc, xsink);
}

void BCNode::execConstructors(LexicalSemanticPolicy policy, QoreObject* o, BCEAList* bceal, RuntimeConfig& rc, ExceptionSink* xsink) const {
    return execConstructorsImpl<true>(policy, o, bceal, rc, xsink);
}


void BCNode::initializeBuiltin() {
    assert(sclass);
    // a builtin parent class that is still getting base classes is initialized when it is closed: initializing it now
    // would merge the abstract methods of the parent classes that it has now only, and its later initialization would
    // do nothing (qore#7702)
    if (sclass->priv->sys && sclass->priv->ancestry_closed.load(std::memory_order_acquire)) {
        sclass->priv->initializeBuiltin();
    }
}

bool BCList::parseResolveAbstract() {
    bool changed = false;
    for (auto& i : *this) {
        // a builtin parent class whose data are not final resolves its abstract methods when it is registered: they
        // are not complete yet (qore#7702)
        if (i->sclass && !(i->sclass->priv->sys && !i->sclass->priv->dataFinal())
                && i->sclass->priv->parseResolveAbstract()) {
            changed = true;
        }
    }
    return changed;
}

void BCList::rescanParents(QoreClass* cls) {
    if (rescanned) {
        return;
    }
    rescanned = true;
    // iterate sml for all virtual parent classes; must iterate with offsets;
    // the list can be appended to during this operation
    for (size_t i = 0; i < sml.size(); ++i) {
        class_virt_pair_t e = sml.view()[i];
        if (e.second && e.first->priv->scl) {
            e.first->priv->scl->rescanParents(e.first);
            e.first->priv->scl->sml.alignBaseClassesInSubclass(e.first, cls, true);
        }
    }
}

// the visitors of the walks of the lookups of a hierarchy with a diamond (qore#6522, see lookup_first_path()): each
// searches a class as the recursion does in the class itself (BCNode and qore_class_private::*Intern())
namespace {
//! BCList::isBaseClass()
struct IsBaseClassLookup : InternalEdgeCut {
    static constexpr bool CheckValid = false;
    ClassAccess* access = nullptr;
    QoreClass* qc;
    bool rv = false;

    IsBaseClassLookup(QoreClass* qc, bool toplevel) : InternalEdgeCut{toplevel}, qc(qc) {
    }

    LookupVisit visit(const BCNode& n, qore_class_private& priv) {
        if (qc->getID() == n.sclass->getID()) {
            rv = true;
            return LookupVisit::Found;
        }
        return LookupVisit::Descend;
    }
};

//! BCList::parseFindMember(): as qore_class_private::parseFindMemberNoInit(), which searches the base classes of a
//! class with toplevel = true, so that only the first level can cut an edge
struct ParseFindMemberLookup {
    static constexpr bool CheckValid = true;
    ClassAccess* access;
    const char* mem;
    const qore_class_private*& qc;
    bool toplevel;
    const QoreMemberInfo* rv = nullptr;

    ParseFindMemberLookup(const char* mem, const qore_class_private*& qc, ClassAccess& access, bool toplevel)
            : access(&access), mem(mem), qc(qc), toplevel(toplevel) {
    }

    bool cut(const BCNode& n, const qore_class_private* parent) const {
        return !parent && !toplevel && n.access >= Internal;
    }

    LookupVisit visit(const BCNode& n, qore_class_private& priv) {
        const QoreMemberInfo* mi = priv.members.find(mem);
        if (mi) {
            ClassAccess ma = mi->getAccess();
            if (ma < Internal) {
                if (*access < ma) {
                    *access = ma;
                }
                qc = mi->getClass();
                rv = mi;
                return LookupVisit::Found;
            }
        }
        return LookupVisit::Descend;
    }
};

//! BCList::parseFindVar(): as qore_class_private::parseFindVar()
struct ParseFindVarLookup : InternalEdgeCut {
    static constexpr bool CheckValid = true;
    ClassAccess* access;
    const char* name;
    const qore_class_private*& qc;
    const QoreVarInfo* rv = nullptr;

    ParseFindVarLookup(const char* name, const qore_class_private*& qc, ClassAccess& access, bool toplevel)
            : InternalEdgeCut{toplevel}, access(&access), name(name), qc(qc) {
    }

    LookupVisit visit(const BCNode& n, qore_class_private& priv) {
        QoreVarInfo* vi = priv.vars.find(const_cast<char*>(name));
        if (vi) {
            qc = &priv;
            *access = vi->getAccess();
            rv = vi;
            return LookupVisit::Found;
        }
        return LookupVisit::Descend;
    }
};

//! true if the class context \a ctx can access the private declarations of the class whose base class list is \a list,
//! as qore_class_private::runtimeCheckPrivateClassAccess() checks (qore#6498)
/** The class itself, one of its ancestors, or a class that it is an ancestor of
*/
static bool lookup_context_in_hierarchy(const BCList& list, const qore_class_private* ctx) {
    if (ctx->scl == &list) {
        return true;
    }
    for (auto& i : list.sml.view()) {
        if (qore_class_private::get(*i.first)->sameClass(*ctx)) {
            return true;
        }
    }
    if (ctx->scl) {
        for (auto& i : ctx->scl->sml.view()) {
            if (qore_class_private::get(*i.first)->scl == &list) {
                return true;
            }
        }
    }
    return false;
}

//! BCList::runtimeFindCommittedMethod() and BCList::runtimeFindCommittedStaticMethod(): as
//! qore_class_private::runtimeFindCommittedMethodIntern() and runtimeFindCommittedStaticMethodIntern()
template <bool Static>
struct RuntimeFindCommittedMethodLookup : InternalEdgeCutForContext {
    static constexpr bool CheckValid = false;
    ClassAccess* access;
    const char* name;
    const QoreMethod* rv = nullptr;

    RuntimeFindCommittedMethodLookup(const char* name, ClassAccess& access, const qore_class_private* class_ctx,
            bool allow_internal) : InternalEdgeCutForContext{class_ctx, allow_internal}, access(&access), name(name) {
    }

    LookupVisit visit(const BCNode& n, qore_class_private& priv) {
        const QoreMethod* m = Static ? priv.findLocalCommittedStaticMethod(name) : priv.findLocalCommittedMethod(name);
        if (m && (class_ctx == &priv || priv.doRuntimeMethodAccess(m, *access, m->getAccess(), class_ctx))) {
            rv = m;
            return LookupVisit::Found;
        }
        return LookupVisit::Descend;
    }

    //! a caller outside the hierarchy cannot call a method reached through a private path (qore#6498): one without a
    //! class context, or with the class context of another hierarchy (a call reference made there)
    bool outsideCaller(const BCList& list) const {
        return !class_ctx || !lookup_context_in_hierarchy(list, class_ctx);
    }
};

//! the search of a class for the method of a name that a caller outside the class hierarchy can call (qore#6704)
/** \a m is the class's own committed method of the name, if any.  A public method with an implementation is the
    match.  A private method overrides the methods of the name of the parent classes of its class, which are then not
    called in its place (qore#6062): they are not searched.  The other methods (none, a private:internal method,
    which the run-time lookups do not see from outside its class, and an abstract method, which another class of the
    hierarchy implements) leave the parent classes to be searched
*/

static LookupVisit runtime_public_method_visit(const QoreMethod* m) {
    if (!m) {
        return LookupVisit::Descend;
    }
    ClassAccess ma = m->getAccess();
    if (ma == Public) {
        return qore_method_private::get(*m)->isAbstract() ? LookupVisit::Descend : LookupVisit::Found;
    }
    if (ma == Private) {
        // a private method that inherits a public variant of an ancestor through a public path is the method that is
        // called: the call selects the inherited variant for its arguments, as a call resolved at parse time does,
        // and the variant's own access is checked when it is selected (qore#7074)
        return qore_method_private::get(*m)->getFunction()->hasInheritedPublicVariant() ? LookupVisit::Found
            : LookupVisit::Skip;
    }
    return LookupVisit::Descend;
}

//! the committed method of the name of the class itself (as qore_class_private::findLocalCommittedMethod() and
//! findLocalCommittedStaticMethod()) for the cold lookup of the method that a caller outside the class hierarchy calls
//! (qore#6704)
/** Not inlined, and separate from those, so that the inlining of those in the hot run-time lookups is not changed
*/
static QORE_INTERN_NOINLINE const QoreMethod* runtime_find_local_committed_method(const qore_class_private& priv,
        const char* name, bool is_static) {
    const QoreMethod* m = is_static ? priv.parseFindLocalStaticMethod(name) : priv.parseFindLocalMethod(name);
    return m && !qore_method_private::get(*m)->getFunction()->committedEmpty() ? m : nullptr;
}

//! BCList::runtimeFindPublicCommittedMethod(): a public method reached through public edges only (qore#6704)
template <bool Static>
struct RuntimeFindPublicCommittedMethodLookup {
    static constexpr bool CheckValid = false;
    ClassAccess* access = nullptr;
    const char* name;
    const QoreMethod* rv = nullptr;

    RuntimeFindPublicCommittedMethodLookup(const char* name) : name(name) {
    }

    bool cut(const BCNode& n, const qore_class_private* parent) const {
        return n.access > Public;
    }

    LookupVisit visit(const BCNode& n, qore_class_private& priv) {
        const QoreMethod* m = runtime_find_local_committed_method(priv, name, Static);
        LookupVisit r = runtime_public_method_visit(m);
        if (r == LookupVisit::Found) {
            rv = m;
        }
        return r;
    }
};

//! the search of a class at parse time for the method of a name that a caller outside the class hierarchy can call: as
//! runtime_public_method_visit() with the parse-time access of the method, so that the parse-time check of a public
//! method found through private inheritance makes the decision of the run-time check (qore#6798)
/** With \a abstract_found, a public abstract method is the match, so that the call of a method that the abstract
    methods of the classes, resolved after the code is parsed, may implement is resolved at run time (qore#7211)
*/
static LookupVisit parse_public_method_visit(const QoreMethod* m, bool abstract_found = false) {
    if (!m) {
        return LookupVisit::Descend;
    }
    ClassAccess ma = qore_method_private::getAccess(*m);
    if (ma == Public) {
        return (!abstract_found && qore_method_private::get(*m)->isAbstract()) ? LookupVisit::Descend
            : LookupVisit::Found;
    }
    if (ma == Private) {
        return qore_method_private::get(*m)->getFunction()->hasInheritedPublicVariant() ? LookupVisit::Found
            : LookupVisit::Skip;
    }
    return LookupVisit::Descend;
}

//! parse_find_public_method(): as RuntimeFindPublicCommittedMethodLookup at parse time (qore#6798)
template <bool Static>
struct ParseFindPublicMethodLookup {
    static constexpr bool CheckValid = true;
    ClassAccess* access = nullptr;
    const char* name;
    //! see parse_public_method_visit()
    bool abstract_found;
    const QoreMethod* rv = nullptr;

    ParseFindPublicMethodLookup(const char* name, bool abstract_found) : name(name), abstract_found(abstract_found) {
    }

    bool cut(const BCNode& n, const qore_class_private* parent) const {
        return n.access > Public;
    }

    LookupVisit visit(const BCNode& n, qore_class_private& priv) {
        priv.initialize();
        const QoreMethod* m = Static ? priv.parseFindLocalStaticMethod(name) : priv.parseFindLocalMethod(name);
        LookupVisit r = parse_public_method_visit(m, abstract_found);
        if (r == LookupVisit::Found) {
            rv = m;
        }
        return r;
    }
};

//! returns true if the private method \a m of the class \a priv is overridden in the hierarchy of the class context
//! (qore#6798)
/** \a ctx_own is the method of the name that code of the class context calls on an object of its own class (its own
    method or that of one of its parent classes), given when the object's class inherits the class context; \a m is
    overridden if it is another method and \a priv is a parent class of the class context: code of the class context
    does not call a private method of one of its own parent classes that its own hierarchy overrides, also when an
    earlier parent class of the object's class reaches that parent class first
*/
static bool context_overrides_private_method(const qore_class_private& priv, const QoreMethod* m,
        const qore_class_private* class_ctx, const QoreMethod* ctx_own) {
    if (!ctx_own || m == ctx_own || priv.isClassContext(class_ctx)) {
        return false;
    }
    ClassAccess access = Public;
    return class_ctx->scl && class_ctx->scl->getAccessClass(priv, access, true);
}

//! the search of a class for the method of a name that code of the class context \a class_ctx can call (qore#6759)
/** \a m is the class's own committed method of the name, if any, and \a class_ctx is not the class \a priv itself.
    As qore_class_private::doRuntimeMethodAccess(): a public method is the match, and a private:internal method is the
    match only from its own class, otherwise the parent classes are searched.  A private method is the match if the
    class context can access the private declarations of its class; otherwise it cannot be called there, and it
    overrides the methods of the name of the parent classes of its class (as for a caller outside the class hierarchy;
    qore#6062): they are not searched.

    \a skip_public is a public method that the lookup found first through private inheritance and that the hierarchy
    of the class context overrides, which is skipped as a private method that it overrides (qore#6798)
*/
static LookupVisit runtime_context_method_visit(const qore_class_private& priv, const QoreMethod* m,
        const qore_class_private* class_ctx, const QoreMethod* ctx_own = nullptr,
        const QoreMethod* skip_public = nullptr) {
    if (!m) {
        return LookupVisit::Descend;
    }
    ClassAccess ma = m->getAccess();
    if (ma == Public) {
        return (skip_public && m == skip_public) ? LookupVisit::Skip : LookupVisit::Found;
    }
    if (ma >= Internal) {
        // a private:internal method only for its own class, by identity (qore#7036)
        return priv.sameClass(*class_ctx) ? LookupVisit::Found : LookupVisit::Descend;
    }
    // a private method of a class that trusted code declared is private:internal for the code of a class that
    // sandboxed code declared (qore#6843)
    if (class_ctx->sandbox_ctx && qore_class_private::sandboxDeniesPrivateAccess(&priv, class_ctx)) {
        return LookupVisit::Descend;
    }
    if (!priv.runtimeCheckPrivateClassAccess(class_ctx)) {
        return LookupVisit::Skip;
    }
    // a private method of a parent class of the class context that the context's own hierarchy overrides is not
    // called, and as an override, it hides the methods of the name of its parent classes (qore#6798)
    return context_overrides_private_method(priv, m, class_ctx, ctx_own) ? LookupVisit::Skip : LookupVisit::Found;
}

//! BCList::runtimeFindContextCallableCommittedMethod(): as RuntimeFindCommittedMethodLookup, without a private
//! method that the class context cannot call (qore#6759)
template <bool Static>
struct RuntimeFindContextCallableMethodLookup : InternalEdgeCutForContext {
    static constexpr bool CheckValid = false;
    ClassAccess* access;
    const char* name;
    //! the method that overrides the private methods of the parent classes of the class context, if any (see
    //! context_overrides_private_method(); qore#6798)
    const QoreMethod* ctx_own;
    //! a public method found through private inheritance that ctx_own overrides, if any (qore#6798)
    const QoreMethod* skip_public;
    const QoreMethod* rv = nullptr;

    RuntimeFindContextCallableMethodLookup(const char* name, ClassAccess& access,
            const qore_class_private* class_ctx, bool allow_internal, const QoreMethod* ctx_own = nullptr,
            const QoreMethod* skip_public = nullptr)
            : InternalEdgeCutForContext{class_ctx, allow_internal}, access(&access), name(name), ctx_own(ctx_own),
            skip_public(skip_public) {
    }

    LookupVisit visit(const BCNode& n, qore_class_private& priv) {
        const QoreMethod* m = runtime_find_local_committed_method(priv, name, Static);
        bool own = priv.isClassContext(class_ctx);
        LookupVisit r = (m && own) ? LookupVisit::Found
            : runtime_context_method_visit(priv, m, class_ctx, ctx_own, skip_public);
        if (r == LookupVisit::Found) {
            rv = m;
            if (!own && *access < m->getAccess()) {
                *access = m->getAccess();
            }
        }
        return r;
    }

    //! as RuntimeFindCommittedMethodLookup::outsideCaller() (qore#6498)
    bool outsideCaller(const BCList& list) const {
        return !lookup_context_in_hierarchy(list, class_ctx);
    }
};

//! BCList::parseFindNormalMethod() and BCList::parseFindStaticMethod(): as
//! qore_class_private::parseFindNormalMethodIntern() and parseFindStaticMethodIntern(), which initialize each class
//! that they search
template <bool Static>
struct ParseFindMethodLookup : ParseMethodEdgeCut {
    static constexpr bool CheckValid = true;
    ClassAccess* access = nullptr;
    const char* name;
    const QoreMethod* rv = nullptr;

    ParseFindMethodLookup(const char* name, const qore_class_private* class_ctx, bool allow_internal)
            : ParseMethodEdgeCut{class_ctx, allow_internal}, name(name) {
    }

    LookupVisit visit(const BCNode& n, qore_class_private& priv) {
        priv.initialize();
        const QoreMethod* m = Static ? priv.parseFindLocalStaticMethod(name) : priv.parseFindLocalMethod(name);
        if (m && qore_class_private::doParseMethodAccess(m, class_ctx)) {
            rv = m;
            return LookupVisit::Found;
        }
        return LookupVisit::Descend;
    }
};

//! the search of a class at parse time for the method of a name that code of the class context \a class_ctx can
//! call: as runtime_context_method_visit() with the parse-time access of the method (qore#6759)
/** As qore_class_private::doParseMethodAccess(), a private:internal method is not found: the parent classes are
    searched
*/
static LookupVisit parse_context_method_visit(const qore_class_private& priv, const QoreMethod* m,
        const qore_class_private* class_ctx, const QoreMethod* ctx_own = nullptr,
        const QoreMethod* skip_public = nullptr) {
    if (!m) {
        return LookupVisit::Descend;
    }
    ClassAccess ma = qore_method_private::getAccess(*m);
    if (ma == Public) {
        // as at run time (qore#6798)
        return (skip_public && m == skip_public) ? LookupVisit::Skip : LookupVisit::Found;
    }
    if (ma >= Internal) {
        return LookupVisit::Descend;
    }
    if (!priv.parseCheckPrivateClassAccess(class_ctx)) {
        return LookupVisit::Skip;
    }
    // as at run time (qore#6798)
    return context_overrides_private_method(priv, m, class_ctx, ctx_own) ? LookupVisit::Skip : LookupVisit::Found;
}

//! BCList::parseFindContextCallableMethod(): as ParseFindMethodLookup, without a private method that the class
//! context cannot call (qore#6759)
template <bool Static>
struct ParseFindContextCallableMethodLookup : ParseMethodEdgeCut {
    static constexpr bool CheckValid = true;
    ClassAccess* access = nullptr;
    const char* name;
    //! the method that overrides the private methods of the parent classes of the class context, if any (see
    //! context_overrides_private_method(); qore#6798)
    const QoreMethod* ctx_own;
    //! a public method found through private inheritance that ctx_own overrides, if any (qore#6798)
    const QoreMethod* skip_public;
    const QoreMethod* rv = nullptr;

    ParseFindContextCallableMethodLookup(const char* name, const qore_class_private* class_ctx, bool allow_internal,
            const QoreMethod* ctx_own = nullptr, const QoreMethod* skip_public = nullptr)
            : ParseMethodEdgeCut{class_ctx, allow_internal}, name(name), ctx_own(ctx_own), skip_public(skip_public) {
    }

    LookupVisit visit(const BCNode& n, qore_class_private& priv) {
        priv.initialize();
        const QoreMethod* m = Static ? priv.parseFindLocalStaticMethod(name) : priv.parseFindLocalMethod(name);
        LookupVisit r = (m && priv.isClassContext(class_ctx)) ? LookupVisit::Found
            : parse_context_method_visit(priv, m, class_ctx, ctx_own, skip_public);
        if (r == LookupVisit::Found) {
            rv = m;
        }
        return r;
    }
};

//! BCList::parseResolveSelfMethod(): as BCNode::parseResolveSelfMethod() and
//! qore_class_private::parseResolveSelfMethodIntern()
struct ParseResolveSelfMethodLookup : InternalEdgeCutForContext {
    static constexpr bool CheckValid = false;
    ClassAccess* access = nullptr;
    const char* name;
    const QoreMethod* rv = nullptr;

    ParseResolveSelfMethodLookup(const char* name, const qore_class_private* class_ctx, bool allow_internal)
            : InternalEdgeCutForContext{class_ctx, allow_internal}, name(name) {
    }

    LookupVisit visit(const BCNode& n, qore_class_private& priv) {
        priv.initialize();
        const QoreMethod* m = priv.parseFindLocalMethod(name);
        if (m && qore_class_private::doMethodAccess(m, qore_method_private::getAccess(*m), class_ctx)) {
            rv = m;
            return LookupVisit::Found;
        }
        m = priv.parseFindLocalStaticMethod(name);
        if (m && qore_class_private::doMethodAccess(m, qore_method_private::getAccess(*m), class_ctx)) {
            rv = m;
            return LookupVisit::Found;
        }
        return LookupVisit::Descend;
    }
};

//! BCList::runtimeIsPrivateMember(): as qore_class_private::runtimeIsPrivateMemberIntern() with toplevel = false:
//! a class with the member answers for its base classes
struct RuntimeIsPrivateMemberLookup : InternalEdgeCut {
    static constexpr bool CheckValid = false;
    ClassAccess* access = nullptr;
    const char* str;
    bool rv = false;

    RuntimeIsPrivateMemberLookup(const char* str, bool toplevel) : InternalEdgeCut{toplevel}, str(str) {
    }

    LookupVisit visit(const BCNode& n, qore_class_private& priv) {
        if (!priv.initialized) {
            return LookupVisit::Skip;
        }
        QoreMemberInfo* info = priv.members.find(str);
        if (info && !info->isLocalInternal()) {
            if (info->getAccess() > Public) {
                rv = true;
                return LookupVisit::Found;
            }
            return LookupVisit::Skip;
        }
        return LookupVisit::Descend;
    }
};

//! BCList::parseCheckHierarchy(): as qore_class_private::parseCheckHierarchyIntern()
struct ParseCheckHierarchyLookup : InternalEdgeCut {
    static constexpr bool CheckValid = false;
    ClassAccess* access;
    const qore_class_private& cls;
    bool rv = false;

    ParseCheckHierarchyLookup(const QoreClass* cls, ClassAccess& access, bool toplevel) : InternalEdgeCut{toplevel},
            access(&access), cls(*qore_class_private::get(*cls)) {
    }

    LookupVisit visit(const BCNode& n, qore_class_private& priv) {
        if (priv.parseEqual(cls)) {
            rv = true;
            return LookupVisit::Found;
        }
        return LookupVisit::Descend;
    }
};

//! BCList::parseFindConstantValue(): as qore_class_private::parseFindConstantValueIntern()
struct ParseFindConstantValueLookup : InternalEdgeCutForContext {
    static constexpr bool CheckValid = true;
    ClassAccess* access = nullptr;
    const char* cname;
    const QoreTypeInfo*& typeInfo;
    bool& found;
    const QoreProgramLocation* consumer_loc;
    QoreValue rv;

    ParseFindConstantValueLookup(const char* cname, const QoreTypeInfo*& typeInfo, bool& found,
            const qore_class_private* class_ctx, bool allow_internal, const QoreProgramLocation* consumer_loc)
            : InternalEdgeCutForContext{class_ctx, allow_internal}, cname(cname), typeInfo(typeInfo), found(found),
            consumer_loc(consumer_loc) {
    }

    LookupVisit visit(const BCNode& n, qore_class_private& priv) {
        QoreValue v = priv.parseFindLocalAccessibleConstantValue(cname, typeInfo, found, class_ctx, consumer_loc);
        if (found) {
            rv = v;
            return LookupVisit::Found;
        }
        return LookupVisit::Descend;
    }
};

//! BCList::parseFindStaticVar(): as qore_class_private::parseFindStaticVarIntern() with toplevel = false
struct ParseFindStaticVarLookup : InternalEdgeCut {
    static constexpr bool CheckValid = true;
    ClassAccess* access;
    const char* vname;
    const QoreClass*& qc;
    bool check;
    QoreVarInfo* rv = nullptr;

    ParseFindStaticVarLookup(const char* vname, const QoreClass*& qc, ClassAccess& access, bool check,
            bool toplevel) : InternalEdgeCut{toplevel}, access(&access), vname(vname), qc(qc), check(check) {
    }

    LookupVisit visit(const BCNode& n, qore_class_private& priv) {
        bool stop = false;
        if (QoreVarInfo* vi = priv.parseFindLocalStaticVarIntern(vname, qc, *access, check, false, stop)) {
            rv = vi;
            return LookupVisit::Found;
        }
        return stop ? LookupVisit::Skip : LookupVisit::Descend;
    }
};

//! BCList::getClass(qore_classid_t, ...): as BCNode::getClass()
struct GetClassIdLookup : InternalEdgeCut {
    static constexpr bool CheckValid = false;
    ClassAccess* access;
    qore_classid_t cid;
    const QoreClass* rv = nullptr;

    GetClassIdLookup(qore_classid_t cid, ClassAccess& access, bool toplevel) : InternalEdgeCut{toplevel},
            access(&access), cid(cid) {
    }

    LookupVisit visit(const BCNode& n, qore_class_private& priv) {
        if (n.sclass->getID() == cid) {
            rv = n.sclass;
            return LookupVisit::Found;
        }
        return LookupVisit::Descend;
    }
};

//! how GetClassLookup compares the classes
enum class GetClassMatch {
    //! qore_class_private::equal(): the type compatibility of classes
    Runtime,
    //! qore_class_private::parseEqual(): the type compatibility of classes at parse time
    Parse,
    //! qore_class_private::sameClass(): the identity of classes for private access (qore#7036)
    Access,
    //! qore_class_private::strictEqual(): InHierarchyLookup only
    Strict,
};

//! BCList::getClass(const qore_class_private&, ...), BCList::parseGetClass() and BCList::getAccessClass(): as
//! qore_class_private::getClassIntern(), parseGetClassIntern() and getAccessClassIntern()
template <GetClassMatch Match>
struct GetClassLookup : InternalEdgeCut {
    static constexpr bool CheckValid = false;
    ClassAccess* access;
    const qore_class_private& qc;
    const QoreClass* rv = nullptr;

    GetClassLookup(const qore_class_private& qc, ClassAccess& access, bool toplevel) : InternalEdgeCut{toplevel},
            access(&access), qc(qc) {
    }

    LookupVisit visit(const BCNode& n, qore_class_private& priv) {
        if (Match == GetClassMatch::Access ? priv.sameClass(qc)
                : (Match == GetClassMatch::Parse ? priv.parseEqual(qc) : priv.equal(qc))) {
            rv = priv.cls;
            return LookupVisit::Found;
        }
        return LookupVisit::Descend;
    }
};

//! the type checks of a hierarchy (equal(), or strictEqual() for a caller that may use every element of the classes:
//! QoreReflectionCaller::canUseObjectElementClass()); never private access, which compares the classes with
//! qore_class_private::sameClass() (qore#7036)
//! BCList::inHierarchy() and BCList::inHierarchyStrict(): as qore_class_private::inHierarchy() and
//! inHierarchyStrict(), which follow every edge
template <GetClassMatch Match>
struct InHierarchyLookup : NoEdgeCut {
    static constexpr bool CheckValid = false;
    ClassAccess* access;
    const qore_class_private& qc;
    bool rv = false;

    InHierarchyLookup(const qore_class_private& qc, ClassAccess& access) : access(&access), qc(qc) {
    }

    LookupVisit visit(const BCNode& n, qore_class_private& priv) {
        if (Match == GetClassMatch::Access ? priv.sameClass(qc)
                : (Match == GetClassMatch::Strict ? priv.strictEqual(qc) : priv.equal(qc))) {
            rv = true;
            return LookupVisit::Found;
        }
        return LookupVisit::Descend;
    }
};

//! BCList::findConstantEntry(): as qore_class_private::findConstantEntry()
struct FindConstantEntryLookup : NoEdgeCut {
    static constexpr bool CheckValid = false;
    ClassAccess* access = nullptr;
    const char* name;
    const ConstantEntry* rv = nullptr;

    FindConstantEntryLookup(const char* name) : name(name) {
    }

    LookupVisit visit(const BCNode& n, qore_class_private& priv) {
        rv = priv.constlist.findEntry(name);
        return rv ? LookupVisit::Found : LookupVisit::Descend;
    }
};

//! the visitor of a walk: the visitor \a V of a lookup, with the class of its match and the access of the path to it
//! (qore#6498)
/** @tparam Limited if true, the walk does not follow an edge whose access is more restrictive than \a limit
*/
template <typename V, bool Limited = false>
struct LookupWalkVisitor : V {
    using V::V;

    //! the class of the match
    const qore_class_private* match = nullptr;
    //! the most restrictive access of the edges of the path to the match
    ClassAccess match_access = Public;
    //! if Limited: the most restrictive access of an edge that the walk follows
    ClassAccess limit = Public;

    bool cut(const BCNode& n, const qore_class_private* parent) const {
        if constexpr (Limited) {
            if (n.access > limit) {
                return true;
            }
        }
        return V::cut(n, parent);
    }

    void found(const qore_class_private& priv, ClassAccess access) {
        match = &priv;
        match_access = access;
    }
};

//! the search for a path to the class \a target over the edges that the lookup \a V follows, with a limit on the
//! access of the edges (qore#6498)
template <typename V>
struct LookupPathVisitor : LookupWalkVisitor<V, true> {
    using LookupWalkVisitor<V, true>::LookupWalkVisitor;

    const qore_class_private* target = nullptr;

    LookupVisit visit(const BCNode& n, qore_class_private& priv) {
        return &priv == target ? LookupVisit::Found : LookupVisit::Descend;
    }
};

//! runs the walk of a lookup; returns true if a match was found (qore#6522)
template <typename W>
QORE_INTERN_ALWAYS_INLINE bool lookup_run(const BCList& list, W& v) {
    size_t depth;
    bool entered;
    if (lookup_first_path(list, v, depth, entered)) {
        return true;
    }
    return lookup_after_first_miss(list, v, depth, entered);
}

//! the end of a lookup whose match was found through a path that is not public: a class reached through several
//! paths has the access of the least restrictive of them (qore#6498)
/** A caller outside the hierarchy (outsideCaller()) uses the first match through the public paths, if there is one,
    as the parse-time lookups without a class context do (they do not follow a private edge); otherwise the match gets
    the access of the least restrictive path to its class over the edges that the lookup follows.  Not inlined: it is
    not reached in the common case (a match through a public path)

    @param initial the access given to the lookup (for outsideCaller() only)
*/
template <typename V, typename... Args>
QORE_INTERN_NOINLINE auto lookup_walk_restricted(const BCList& list, LookupWalkVisitor<V>& v, ClassAccess initial,
        Args... args) -> decltype(v.rv) {
    assert(v.access && v.match_access > Public);
    if constexpr (requires { v.outsideCaller(list); }) {
        if (v.outsideCaller(list)) {
            // the access that the visitor gave the match (the method's own access)
            ClassAccess match_access = *v.access;
            *v.access = initial;
            LookupWalkVisitor<V, true> pv(args...);
            pv.limit = Public;
            if (lookup_run(list, pv)) {
                return pv.rv;
            }
            // only paths that are not public reach a match
            *v.access = match_access < v.match_access ? v.match_access : match_access;
            return v.rv;
        }
    }
    // the least restrictive path to the class of the match: each limit from Public up to the access of the path found
    ClassAccess access = v.match_access;
    for (unsigned limit = Public; limit < access; ++limit) {
        LookupPathVisitor<V> pv(args...);
        pv.limit = static_cast<ClassAccess>(limit);
        pv.target = v.match;
        if (lookup_run(list, pv)) {
            access = pv.match_access;
            break;
        }
    }
    if (*v.access < access) {
        *v.access = access;
    }
    return v.rv;
}

//! the lookup of a hierarchy with a diamond (or not known to have none): not inlined, so that the lookups of the
//! common hierarchy without one run the recursion as before
template <typename V, typename... Args>
QORE_INTERN_NOINLINE auto lookup_walk(const BCList& list, Args... args) -> decltype(V(args...).rv) {
    LookupWalkVisitor<V> v(args...);
    ClassAccess initial = Public;
    if constexpr (requires { v.outsideCaller(list); }) {
        initial = *v.access;
    }
    if (lookup_run(list, v) && v.access && v.match_access > Public) {
        // the arguments are given with their types: the visitors keep references to the out-parameters
        return lookup_walk_restricted<V, Args...>(list, v, initial, args...);
    }
    return v.rv;
}
}

//! the stack, in bytes, that the recursion of a lookup through a hierarchy without a diamond needs before its next
//! level (qore#7539)
constexpr size_t QORE_HIERARCHY_STACK_RESERVE = 64 * 1024;

//! Returns true if a lookup through a hierarchy without a diamond walks it with a stack of its own (lookup_walk())
//! instead of recursing: when less stack remains than its next level could need, as a deep hierarchy could exhaust the
//! thread's stack; the walk gives the same result, as it does for a hierarchy with a diamond (qore#7539)
static inline bool hierarchy_stack_low() {
    return q_thread_stack_reserve_exceeded(QORE_HIERARCHY_STACK_RESERVE);
}

bool BCList::isBaseClass(QoreClass* qc, bool toplevel) const {
    if (!diamond_free || hierarchy_stack_low()) {
        return lookup_walk<IsBaseClassLookup>(*this, qc, toplevel);
    }
    for (auto& i : *this) {
        if ((*i).isBaseClass(qc, toplevel))
            return true;
    }
    //printd(5, "BCList::isBaseClass() %p %s (%d) FALSE\n", this, qc->getName(), qc->getID());
    return false;
}

const QoreMemberInfo* BCList::parseFindMember(const char* mem, const qore_class_private*& qc, ClassAccess& access,
        bool toplevel) const {
    if (!valid) {
        return nullptr;
    }
    if (!diamond_free || hierarchy_stack_low()) {
        return lookup_walk<ParseFindMemberLookup, const char*, const qore_class_private*&, ClassAccess&, bool>(*this,
            mem, qc, access, toplevel);
    }
    for (auto& i : *this) {
        const QoreMemberInfo* mi = (*i).parseFindMember(mem, qc, access, toplevel);
        if (mi) {
            return mi;
        }
    }
    return nullptr;
}

const QoreVarInfo* BCList::parseFindVar(const char* name, const qore_class_private*& qc, ClassAccess& n_access,
        bool toplevel) const {
    if (!valid) {
        return nullptr;
    }
    if (!diamond_free || hierarchy_stack_low()) {
        return lookup_walk<ParseFindVarLookup, const char*, const qore_class_private*&, ClassAccess&, bool>(*this,
            name, qc, n_access, toplevel);
    }
    for (auto& i : *this) {
        const QoreVarInfo* rv = (*i).parseFindVar(name, qc, n_access, toplevel);
        if (rv)
            return rv;
    }
    return nullptr;
}

// called at run time
const QoreMethod* BCList::runtimeFindCommittedMethod(const char* name, ClassAccess& access,
        const qore_class_private* class_ctx, bool allow_internal) const {
    if (!diamond_free || hierarchy_stack_low()) {
        return lookup_walk<RuntimeFindCommittedMethodLookup<false>, const char*, ClassAccess&,
            const qore_class_private*, bool>(*this, name, access, class_ctx, allow_internal);
    }
    for (auto& i : *this) {
        const QoreMethod* m = (*i).runtimeFindCommittedMethod(name, access, class_ctx, allow_internal);
        if (m)
            return m;
    }
    return nullptr;
}

// called at run time
const QoreMethod* BCList::runtimeFindCommittedStaticMethod(const char* name, ClassAccess& access,
        const qore_class_private* class_ctx, bool allow_internal) const {
    if (!diamond_free || hierarchy_stack_low()) {
        return lookup_walk<RuntimeFindCommittedMethodLookup<true>, const char*, ClassAccess&,
            const qore_class_private*, bool>(*this, name, access, class_ctx, allow_internal);
    }
    for (auto& i : *this) {
        const QoreMethod* m = (*i).runtimeFindCommittedStaticMethod(name, access, class_ctx, allow_internal);
        if (m)
            return m;
    }
    return nullptr;
}

// called at run time, only when a lookup found a method that the caller cannot call (qore#6704)
const QoreMethod* BCList::runtimeFindPublicCommittedMethod(const char* name, bool is_static) const {
    // the walk searches each class once, also in a hierarchy without a diamond
    return is_static
        ? lookup_walk<RuntimeFindPublicCommittedMethodLookup<true>, const char*>(*this, name)
        : lookup_walk<RuntimeFindPublicCommittedMethodLookup<false>, const char*>(*this, name);
}

// called at run time, only when a lookup from a class context found a method that the class context cannot call
// (qore#6759)
const QoreMethod* BCList::runtimeFindContextCallableCommittedMethod(const char* name, ClassAccess& access,
        const qore_class_private* class_ctx, bool allow_internal, bool is_static) const {
    // the walk searches each class once, also in a hierarchy without a diamond
    return is_static
        ? lookup_walk<RuntimeFindContextCallableMethodLookup<true>, const char*, ClassAccess&,
            const qore_class_private*, bool>(*this, name, access, class_ctx, allow_internal)
        : lookup_walk<RuntimeFindContextCallableMethodLookup<false>, const char*, ClassAccess&,
            const qore_class_private*, bool>(*this, name, access, class_ctx, allow_internal);
}

// called at parse time, only when a lookup from a class context found a method that the class context cannot call
// (qore#6759)
const QoreMethod* BCList::parseFindContextCallableMethod(const char* name, const qore_class_private* class_ctx,
        bool allow_internal, bool is_static) {
    if (!valid) {
        return nullptr;
    }
    // the walk searches each class once, also in a hierarchy without a diamond
    return is_static
        ? lookup_walk<ParseFindContextCallableMethodLookup<true>>(*this, name, class_ctx, allow_internal)
        : lookup_walk<ParseFindContextCallableMethodLookup<false>>(*this, name, class_ctx, allow_internal);
}

const QoreMethod* BCList::parseFindNormalMethod(const char* name, const qore_class_private* class_ctx,
        bool allow_internal) {
    if (!valid) {
        return nullptr;
    }
    if (!diamond_free || hierarchy_stack_low()) {
        return lookup_walk<ParseFindMethodLookup<false>>(*this, name, class_ctx, allow_internal);
    }
    for (auto& i : *this) {
        const QoreMethod* m = (*i).parseFindNormalMethod(name, class_ctx, allow_internal);
        if (m)
            return m;
    }
    return nullptr;
}

const QoreMethod* BCList::parseFindStaticMethod(const char* name, const qore_class_private* class_ctx,
        bool allow_internal) {
    if (!valid) {
        return nullptr;
    }
    if (!diamond_free || hierarchy_stack_low()) {
        return lookup_walk<ParseFindMethodLookup<true>>(*this, name, class_ctx, allow_internal);
    }
    for (auto& i : *this) {
        const QoreMethod* m = (*i).parseFindStaticMethod(name, class_ctx, allow_internal);
        if (m)
            return m;
    }
    return nullptr;
}

const QoreMethod* BCList::parseResolveSelfMethod(const QoreProgramLocation* loc, const char* name,
        const qore_class_private* class_ctx, bool allow_internal) {
    if (!diamond_free || hierarchy_stack_low()) {
        return lookup_walk<ParseResolveSelfMethodLookup>(*this, name, class_ctx, allow_internal);
    }
    for (auto& i : *this) {
        const QoreMethod* m = (*i).parseResolveSelfMethod(loc, name, class_ctx, allow_internal);
        if (m)
            return m;
    }
    return nullptr;
}

bool BCList::runtimeIsPrivateMember(const char* str, bool toplevel) const {
    if (!diamond_free || hierarchy_stack_low()) {
        return lookup_walk<RuntimeIsPrivateMemberLookup>(*this, str, toplevel);
    }
    for (auto& i : *this) {
        if ((*i).runtimeIsPrivateMember(str, toplevel))
            return true;
    }
    return false;
}

bool BCList::parseCheckHierarchy(const QoreClass* cls, ClassAccess& access, bool toplevel) const {
    if (!diamond_free || hierarchy_stack_low()) {
        return lookup_walk<ParseCheckHierarchyLookup, const QoreClass*, ClassAccess&, bool>(*this,
            cls, access, toplevel);
    }
    for (auto& i : *this) {
        if ((*i).parseCheckHierarchy(cls, access, toplevel))
            return true;
    }
    return false;
}

QoreValue BCList::parseFindConstantValue(const char* cname, const QoreTypeInfo*& typeInfo, bool& found,
        const qore_class_private* class_ctx, bool allow_internal, const QoreProgramLocation* consumer_loc) const {
    if (!valid) {
        return QoreValue();
    }
    if (!diamond_free || hierarchy_stack_low()) {
        return lookup_walk<ParseFindConstantValueLookup, const char*, const QoreTypeInfo*&, bool&,
            const qore_class_private*, bool, const QoreProgramLocation*>(*this, cname, typeInfo, found, class_ctx,
            allow_internal, consumer_loc);
    }
    for (auto& i : *this) {
       QoreValue rv = (*i).parseFindConstantValue(cname, typeInfo, found, class_ctx, allow_internal, consumer_loc);
       if (found)
           return rv;
    }
    return QoreValue();
}

QoreVarInfo* BCList::parseFindStaticVar(const char* vname, const QoreClass*& qc, ClassAccess& access, bool check,
        bool toplevel) const {
    if (!valid) {
        return nullptr;
    }
    if (!diamond_free || hierarchy_stack_low()) {
        return lookup_walk<ParseFindStaticVarLookup, const char*, const QoreClass*&, ClassAccess&, bool, bool>(*this,
            vname, qc, access, check, toplevel);
    }
    for (auto& i : *this) {
        QoreVarInfo* vi = (*i).parseFindStaticVar(vname, qc, access, check, toplevel);
        if (vi)
            return vi;
    }
    return nullptr;
}

const QoreClass* BCList::getClass(qore_classid_t cid, ClassAccess& n_access, bool toplevel) const {
    if (!diamond_free || hierarchy_stack_low()) {
        return lookup_walk<GetClassIdLookup, qore_classid_t, ClassAccess&, bool>(*this, cid, n_access, toplevel);
    }
    for (auto& i : *this) {
        const QoreClass* qc = (*i).getClass(cid, n_access, toplevel);
        if (qc)
            return qc;
    }

    return nullptr;
}

const QoreClass* BCList::getClass(const qore_class_private& qc, ClassAccess& n_access, bool toplevel) const {
    if (!diamond_free || hierarchy_stack_low()) {
        return lookup_walk<GetClassLookup<GetClassMatch::Runtime>, const qore_class_private&, ClassAccess&, bool>(*this,
            qc, n_access, toplevel);
    }
    for (auto& i : *this) {
        const QoreClass* rv = (*i).getClass(qc, n_access, toplevel);
        if (rv)
            return rv;
    }

    return nullptr;
}

const QoreClass* BCList::parseGetClass(const qore_class_private& qc, ClassAccess& n_access, bool toplevel) const {
    if (!diamond_free || hierarchy_stack_low()) {
        return lookup_walk<GetClassLookup<GetClassMatch::Parse>, const qore_class_private&, ClassAccess&, bool>(*this,
            qc, n_access, toplevel);
    }
    for (auto& i : *this) {
        const QoreClass* rv = (*i).parseGetClass(qc, n_access, toplevel);
        if (rv)
            return rv;
    }

    return nullptr;
}

const QoreClass* BCList::getAccessClass(const qore_class_private& qc, ClassAccess& n_access, bool toplevel) const {
    if (!diamond_free || hierarchy_stack_low()) {
        return lookup_walk<GetClassLookup<GetClassMatch::Access>, const qore_class_private&, ClassAccess&, bool>(
            *this, qc, n_access, toplevel);
    }
    for (auto& i : *this) {
        const QoreClass* rv = (*i).getAccessClass(qc, n_access, toplevel);
        if (rv) {
            return rv;
        }
    }

    return nullptr;
}

bool BCList::inHierarchy(const qore_class_private& qc, ClassAccess& n_access) const {
    if (!diamond_free || hierarchy_stack_low()) {
        return lookup_walk<InHierarchyLookup<GetClassMatch::Runtime>, const qore_class_private&, ClassAccess&>(*this,
            qc, n_access);
    }
    for (auto& i : *this) {
        bool b = (*i).inHierarchy(qc, n_access);
        if (b) {
            return b;
        }
    }

    return false;
}

bool BCList::inHierarchyStrict(const qore_class_private& qc, ClassAccess& n_access) const {
    if (!diamond_free || hierarchy_stack_low()) {
        return lookup_walk<InHierarchyLookup<GetClassMatch::Strict>, const qore_class_private&, ClassAccess&>(*this,
            qc, n_access);
    }
    for (auto& i : *this) {
        bool b = (*i).inHierarchyStrict(qc, n_access);
        if (b) {
            return b;
        }
    }

    return false;
}

bool BCList::inAccessHierarchy(const qore_class_private& qc, ClassAccess& n_access) const {
    if (!diamond_free || hierarchy_stack_low()) {
        return lookup_walk<InHierarchyLookup<GetClassMatch::Access>, const qore_class_private&, ClassAccess&>(*this,
            qc, n_access);
    }
    for (auto& i : *this) {
        if ((*i).inAccessHierarchy(qc, n_access)) {
            return true;
        }
    }

    return false;
}

const ConstantEntry* BCList::findConstantEntry(const char* name) const {
    if (!diamond_free || hierarchy_stack_low()) {
        return lookup_walk<FindConstantEntryLookup>(*this, name);
    }
    for (auto& i : *this) {
        const ConstantEntry* ce = (*i).findConstantEntry(name);
        if (ce) {
            return ce;
        }
    }
    return nullptr;
}

int BCList::initializeHierarchy(QoreClass* cls, qcp_set_t& qcp_set) {
    for (auto& i : *this) {
        if ((*i).initializeHierarchy(cls, qcp_set)) {
            if (valid) {
                valid = false;
            }
        }
    }

    // compare each class in the list to ensure that there are no duplicates
    for (bclist_t::iterator i = begin(), e = end(); i != e; ++i) {
        if ((*i)->sclass) {
            bclist_t::iterator j = i;
            while (++j != e) {
                if (!(*j)->sclass) {
                    continue;
                }
                if ((*i)->sclass->getID() == (*j)->sclass->getID()) {
                    parse_error(*cls->priv->loc, "class '%s' cannot inherit '%s' more than once", cls->getName(),
                        (*i)->sclass->getName());
                    if (valid) {
                        valid = false;
                    }
                }
            }
        }
    }

    return valid ? 0 : -1;
}

int BCList::initializeMembers(QoreClass* cls) {
    int err = 0;
    for (auto& i : *this) {
        if (i->initializeMembers(cls) && !err) {
            err = -1;
        }
    }
    return err;
}

void BCList::setSmlComplete() {
    if (!valid) {
        return;
    }
    for (auto& i : *this) {
        // a builtin class's ancestors are added when it is registered, unless its ancestry is not final yet (when a
        // parent class of it is still getting base classes, qore#7614: the flags set here would be made from a list
        // that gets more ancestors, and are never set again); a user class whose base classes are not all complete
        // yet, or that is still being initialized (when a class is initialized while one of its base classes is), must
        // have its base classes walked
        const qore_class_private* bc = i->sclass ? i->sclass->priv : nullptr;
        if (!bc || (bc->sys ? !bc->ancestryFinal() : (bc->scl && !bc->scl->smlComplete()))) {
            return;
        }
    }
    // sml holds each ancestor once: the hierarchy reaches each through one path if it has as many parent class edges
    // as ancestors, as each ancestor is the end of at least one edge (qore#6522)
    size_t edges = size();
    BCSMList::View sv = sml.view();
    for (auto& i : sv) {
        const BCList* l = i.first->priv->scl;
        if (l) {
            edges += l->size();
        }
    }
    diamond_free = edges == sv.size();
    // whether a class of the hierarchy inherits a parent class with private or private:internal access (qore#6798)
    bool priv_edge = false;
    for (const BCNode* n : *this) {
        if (n->access > Public) {
            priv_edge = true;
            break;
        }
    }
    for (auto i = sv.begin(), e = sv.end(); !priv_edge && i != e; ++i) {
        const BCList* l = i->first->priv->scl;
        if (!l) {
            continue;
        }
        for (const BCNode* n : *l) {
            if (n->access > Public) {
                priv_edge = true;
                break;
            }
        }
    }
    private_edge = priv_edge;
    sml_complete = true;
}

int BCList::initialize(QoreClass* cls) {
    printd(5, "BCList::initialize(%s) this: %p empty: %d\n", cls->getName(), this, empty());
    for (bclist_t::iterator i = begin(), e = end(); i != e; ++i) {
        if ((*i)->initialize(cls)) {
            if (valid) {
                valid = false;
            }
        }
    }

    return valid ? 0 : -1;
}

bool BCList::parseHasPublicMembersInHierarchy() const {
    // the hierarchy is walked iteratively, as for findInHierarchy(), each ancestor once: whether a class or its
    // ancestors declare public members does not depend on the path to it, and a walk of every path of a diamond
    // hierarchy is exponential in its depth (issue #6499)
    HierarchyWalkStack<HierarchyWalkFrame> stack;
    qcp_set_t visited;
    stack.push({this, 0});
    while (!stack.empty()) {
        HierarchyWalkFrame& f = stack.back();
        if (f.next == f.list->size()) {
            stack.pop();
            continue;
        }
        const BCNode& n = *(*f.list)[f.next++];
        if (!n.sclass) {
            continue;
        }
        QORE_CLASS_HIERARCHY_WALK_STEP();
        qore_class_private* priv = n.sclass->priv;
        if (!visited.insert(priv).second) {
            continue;
        }
        if (priv->has_public_memdecl.load(std::memory_order_relaxed) || priv->pending_has_public_memdecl) {
            return true;
        }
        if (priv->scl) {
            stack.push({priv->scl, 0});
        }
    }
    return false;
}

bool BCList::match(const QoreClass* cls) {
    // NOTE: classes are identified by their private data and not by the QoreClass pointer, as the same class can be
    // addressed through multiple QoreClass wrappers (one per Program importing the class); BCNode stores the
    // canonical (primary) pointer, while callers can hold any wrapper
    const qore_class_private* qc = cls ? qore_class_private::get(*cls) : nullptr;
    for (auto& i : *this) {
        if (qc && (*i).sclass && qc == qore_class_private::get(*(*i).sclass)) {
            return true;
        }
    }
    return false;
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE void BCList::execConstructorsImpl(LexicalSemanticPolicy policy, QoreObject* o, BCEAList* bceal, RuntimeConfig& rc, ExceptionSink* xsink) const {
    for (auto& i : *this) {
        // counted in debug builds only (qore#6513)
        QORE_CLASS_HIERARCHY_WALK_STEP();
        if constexpr (Lexical) (*i).execConstructors({}, o, bceal, rc, xsink);
        else (*i).execConstructors(o, bceal, rc, xsink);
        if (*xsink)
            break;
    }
}

void BCList::execConstructors(QoreObject* o, BCEAList* bceal, RuntimeConfig& rc, ExceptionSink* xsink) const {
    return execConstructorsImpl<false>({}, o, bceal, rc, xsink);
}

void BCList::execConstructors(LexicalSemanticPolicy policy, QoreObject* o, BCEAList* bceal, RuntimeConfig& rc, ExceptionSink* xsink) const {
    return execConstructorsImpl<true>(policy, o, bceal, rc, xsink);
}

void BCList::addNewAncestors(QoreMethod* m) {
    QoreFunction *f = qore_method_private::get(*m)->getFunction();
    const char* name = m->getName();
    for (auto& i : *this) {
        QoreClass* qc = (*i).sclass;
        // should be only called from builtin classes, therefore qc != NULL
        assert(qc);
        assert((*i).access != Internal);
        const QoreMethod* w = qc->priv->findLocalCommittedMethod(name);
        if (w)
            f->addNewAncestor(qore_method_private::get(*w)->getFunction(), (*i).access);
        qc->priv->addNewAncestors(m);
    }
}

void BCList::addNewStaticAncestors(QoreMethod* m) {
    QoreFunction *f = qore_method_private::get(*m)->getFunction();
    const char* name = m->getName();
    for (auto& i : *this) {
        QoreClass* qc = (*i).sclass;
        // should be only called from builtin classes, therefore qc != NULL
        assert(qc);
        assert((*i).access != Internal);
        const QoreMethod* w = qc->priv->findLocalCommittedStaticMethod(name);
        if (w)
            f->addNewAncestor(qore_method_private::get(*w)->getFunction(), (*i).access);
        qc->priv->addNewStaticAncestors(m);
    }
}

// the methods of a builtin class's base classes are added once each: the hierarchy is walked iteratively, depth first
// in the order of the base classes as the recursion that this replaces, each class once, so that a base class reached
// through more than one path of a diamond hierarchy has its method once in the inheritance list, as for user classes,
// and the walk is linear in the hierarchy (issues #6488, #6499)
void BCList::addAncestors(QoreMethod* m, AncestorAccessCache* cache) {
    walk_method_ancestors<false>(this, m, cache, [](qore_class_private* qc, const char* name) {
        return qc->findLocalCommittedMethod(name);
    });
}

void BCList::addStaticAncestors(QoreMethod* m, AncestorAccessCache* cache) {
    walk_method_ancestors<false>(this, m, cache, [](qore_class_private* qc, const char* name) {
        return qc->findLocalCommittedStaticMethod(name);
    });
}

// the hierarchy is walked iteratively, depth first in the order of the base classes, as it can be as long as the code
// declares it (issue #6047); each ancestor is added once: a class reached through another path of a diamond hierarchy
// has been added with its own ancestors already, at its first position (issue #6488), with the least restrictive
// access of the paths to it (qore#6498, qore#7410)
void BCList::parseAddAncestors(QoreMethod* m, AncestorAccessCache* cache) {
    walk_method_ancestors<true>(this, m, cache, [](qore_class_private* qc, const char* name) {
        QORE_CLASS_HIERARCHY_STEP();
        return qc->parseFindLocalMethod(name);
    });
}

void BCList::parseAddStaticAncestors(QoreMethod* m, AncestorAccessCache* cache) {
    walk_method_ancestors<true>(this, m, cache, [](qore_class_private* qc, const char* name) {
        return qc->parseFindLocalStaticMethod(name);
    });
}

void BCList::resolveCopy(std::vector<QoreClass*>& released) {
    // room is made first for the classes released by the list of ancestors and by the nodes that reference their
    // classes (qore#8504), so that the nodes are repointed without an allocation once the list is
    size_t held = std::count_if(begin(), end(), [](const BCNode* n) {
        return n->held_ref.load(std::memory_order_acquire);
    });
    released.reserve(released.size() + sml.size() + held);
    sml.resolveCopy(released);
    for (BCNode* n : *this) {
        n->resolveCopy(released);
    }
}

const QoreClass* BCList::findInSml(const qore_class_private& qc) const {
    for (auto& i : sml.view()) {
        QORE_CLASS_HIERARCHY_STEP();
        if (i.first->priv->equal(qc)) {
            return i.first;
        }
    }
    return nullptr;
}

const QoreClass* BCList::findInHierarchy(const qore_class_private& qc) {
    // a complete sml has every class in the hierarchy once, while walking the base classes visits a class once for
    // each path to it (issue #6106)
    if (smlComplete()) {
        return findInSml(qc);
    }
    // the hierarchy is walked iteratively, depth first in the order of the base classes, as it can be as long as the
    // code declares it (issue #6047)
    HierarchyWalkStack<HierarchyWalkFrame> stack;
    // each ancestor is visited once: a class reached again through another path of a diamond hierarchy has been
    // searched with its ancestors already, so that the walk is linear in the hierarchy, not in its paths (issue #6499)
    qcp_set_t visited;
    stack.push({this, 0});
    while (!stack.empty()) {
        HierarchyWalkFrame& f = stack.back();
        if (f.next == f.list->size()) {
            stack.pop();
            continue;
        }
        const BCNode& n = *(*f.list)[f.next++];
        // sclass can be 0 if the class could not be found during parse initialization
        if (!n.sclass) {
            continue;
        }
        QORE_CLASS_HIERARCHY_STEP();
        QORE_CLASS_HIERARCHY_WALK_STEP();
        if (!visited.insert(n.sclass->priv).second) {
            continue;
        }
        if (n.sclass->priv->equal(qc)) {
            return n.sclass->priv->cls;
        }
        if (BCList* l = n.sclass->priv->scl) {
            if (l->smlComplete()) {
                if (const QoreClass* rv = l->findInSml(qc)) {
                    return rv;
                }
            } else {
                stack.push({l, 0});
            }
        }
    }
    return nullptr;
}

MethodVariantBase* BCList::matchNonAbstractVariant(const std::string& name, MethodVariantBase* v,
        ClassAccess& access, const QoreTypeInfo* receiver, const qore_class_private* implementer) const {
    // the hierarchy is walked iteratively, depth first in the order of the base classes as the recursion that this
    // replaces, each class once: a class reached again through another path of a diamond hierarchy has been searched
    // with its ancestors already, without a match, so that the walk is linear in the hierarchy, not in its paths
    // (issue #6499)
    HierarchyWalkStack<HierarchyWalkFrame> stack;
    qcp_set_t visited;
    stack.push({this, 0});
    while (!stack.empty()) {
        HierarchyWalkFrame& f = stack.back();
        if (f.next == f.list->size()) {
            stack.pop();
            continue;
        }
        const BCNode& n = *(*f.list)[f.next++];
        const QoreClass* nqc = n.sclass;
        // nqc may be 0 if there were a parse error with an unknown class earlier
        // a class that a parent class inherits with private:internal access is not in the hierarchy of the class:
        // its variants do not implement the class's abstract variants (qore#7316)
        // the class that declares the abstract variant is searched as any other: once it has implemented the variant
        // itself, its method has the implementation, and otherwise its abstract variant is passed over and its parent
        // classes are searched, so that the variant found does not depend on which of the declarations with the same
        // signature in the parent classes the class has kept, i.e. on the order of the parent classes or on whether
        // a parent class was parsed in the same program (qore#7382)
        if (!nqc || (f.list != this && n.access >= Internal)) {
            continue;
        }
        QORE_CLASS_HIERARCHY_WALK_STEP();
        if (!visited.insert(nqc->priv).second) {
            continue;
        }

        QoreMethod* m = nqc->priv->parseFindLocalMethod(name);
        if (m) {
            auto* mf = qore_method_private::get(*m)->getFunction();
            MethodVariantBase* ov = mf->parseHasVariantWithSignature(v, nqc->priv->ahm.relaxed_match, receiver);
            if (ov && !ov->isAbstract()) {
                // the variant may be one of a parent class of nqc, with a more restrictive access in its method
                // (qore#7277)
                ClassAccess ova = ov->getAccess();
                if (mf->hasImplementedVariantAccess()) {
                    ova = mf->getVariantAccess(ov, ova);
                }
                // a private variant of a class that trusted code declared does not implement an abstract variant of
                // a class that sandboxed code declared, for which it is private:internal: the class cannot use it,
                // as it cannot call it (qore#7651, qore#6843); another class can still implement it
                if (!implementer || ova < Private
                        || !qore_class_private::sandboxDeniesPrivateAccess(ov->getClassPriv(), implementer)) {
                    access = ova;
                    return ov;
                }
            }
        }
        if (nqc->priv->scl) {
            stack.push({nqc->priv->scl, 0});
        }
    }

    return nullptr;
}

MethodVariantBase* BCList::runtimeMatchNonAbstractVariant(const std::string& name, MethodVariantBase* v,
        bool relaxed_match, ClassAccess& access) const {
    // the hierarchy is walked iteratively, each class once, as in matchNonAbstractVariant() (issue #6499)
    HierarchyWalkStack<HierarchyWalkFrame> stack;
    qcp_set_t visited;
    stack.push({this, 0});
    while (!stack.empty()) {
        HierarchyWalkFrame& f = stack.back();
        if (f.next == f.list->size()) {
            stack.pop();
            continue;
        }
        const BCNode& n = *(*f.list)[f.next++];
        const QoreClass* nqc = n.sclass;
        // nqc may be nullptr if there were errors earlier
        // as in matchNonAbstractVariant() (qore#7316, qore#7382)
        if (!nqc || (f.list != this && n.access >= Internal)) {
            continue;
        }
        QORE_CLASS_HIERARCHY_WALK_STEP();
        if (!visited.insert(nqc->priv).second) {
            continue;
        }

        QoreMethod* m = nqc->priv->findLocalCommittedMethod(name.c_str());
        if (m) {
            auto* mf = qore_method_private::get(*m)->getFunction();
            MethodVariantBase* ov = mf->runtimeHasVariantWithSignature(v, relaxed_match);
            if (ov && !ov->isAbstract()) {
                // as in matchNonAbstractVariant() (qore#7277)
                access = ov->getAccess();
                if (mf->hasImplementedVariantAccess()) {
                    access = mf->getVariantAccess(ov, access);
                }
                return ov;
            }
        }
        if (nqc->priv->scl) {
            stack.push({nqc->priv->scl, 0});
        }
    }

    return nullptr;
}

//! raises the error of a base class argument list that gives arguments to the constructor of a class that a builtin
//! constructor of the object has given arguments already (QoreObject::execBaseClassConstructors(), qore#8874)
/** A cold function: the class of the constructor is passed only here, so that the list is executed with the same
    arguments as before
*/
static QORE_INTERN_NOINLINE QORE_INTERN_COLD void qore_raise_base_class_arguments_given(const QoreClass& thisclass,
        const BCANode& node, ExceptionSink* xsink) {
    const QoreClass* bc = thisclass.getClass(node.classid);
    xsink->raiseException("BASE-CLASS-CONSTRUCTOR-ERROR", "cannot give arguments to the constructor of class '%s' in "
        "the base class argument list of a constructor of class '%s': a builtin constructor of the object has given it "
        "arguments (QoreObject::execBaseClassConstructors())", bc ? bc->getName() : "<unknown>", thisclass.getName());
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE const BCANode* BCAList::execBaseClassConstructorArgsImpl(LexicalSemanticPolicy policy,
        BCEAList* bceal, ExceptionSink* xsink) const {
    for (auto& i : *this) {
        int err;
        if constexpr (Lexical) {
            err = bceal->add(i->semantic_policy, i->classid, i->getArgs(), i->getVariant(), i->loc, xsink);
        } else {
            err = bceal->add(i->classid, i->getArgs(), i->getVariant(), i->loc, xsink);
        }
        // a builtin constructor of the object has given the class arguments already (qore#8874)
        if (err) [[unlikely]] {
            assert(err > 0);
            return i;
        }
    }
    return nullptr;
}

int BCAList::execBaseClassConstructorArgs(const QoreClass& thisclass, BCEAList* bceal, ExceptionSink* xsink) const {
    const BCANode* given_node = execBaseClassConstructorArgsImpl<false>({}, bceal, xsink);
    if (given_node) [[unlikely]] {
        qore_raise_base_class_arguments_given(thisclass, *given_node, xsink);
        return -1;
    }
    return 0;
}

int BCAList::execBaseClassConstructorArgs(LexicalSemanticPolicy policy, const QoreClass& thisclass, BCEAList* bceal,
        ExceptionSink* xsink) const {
    const BCANode* given_node = execBaseClassConstructorArgsImpl<true>(policy, bceal, xsink);
    if (given_node) [[unlikely]] {
        qore_raise_base_class_arguments_given(thisclass, *given_node, xsink);
        return -1;
    }
    return 0;
}

QoreProgram* QoreClass::getProgram() const {
    // ns is null when the declaring namespace has been destroyed while this class was still
    // referenced, and for classes that were never assigned to a namespace
#ifdef DEBUG
    if (!priv->hasNamespace()) {
        return nullptr;
    }
    qore_class_ns_test_hook(this, 1);
#endif
    // the namespace is not dereferenced, as the Program that owns it can destroy it in another thread (qore#8155)
    return priv->getNamespaceProgram();
}

QoreProgram* QoreClass::getSourceProgram() const {
    return priv->spgm;
}

const QoreMethod* QoreClass::findStaticMethod(const char* nme) const {
    const qore_class_private* class_ctx = runtime_get_class_if_any();
    if (class_ctx && !priv->runtimeCheckPrivateClassAccess(class_ctx)) {
        class_ctx = nullptr;
    }

    // the namespace is used while the thread is in the Program that owns it (qore#8155)
    QoreNamespaceEntry ns_pgm_helper;
    const qore_ns_private* n = priv->enterNamespace(ns_pgm_helper);
    // a class whose Program has been deleted has no static methods to find (qore#8592)
    if (!n && priv->ownerDeleted()) {
        return nullptr;
    }
    ns_pgm_helper.lockRootOf(n);
    ClassAccess access;
    return priv->runtimeFindCommittedStaticMethod(nme, access, class_ctx);
}

const QoreMethod* QoreClass::findStaticMethod(const char* nme, ClassAccess& access) const {
    const qore_class_private* class_ctx = runtime_get_class_if_any();
    if (class_ctx && !priv->runtimeCheckPrivateClassAccess(class_ctx)) {
        class_ctx = nullptr;
    }
    // the namespace is used while the thread is in the Program that owns it (qore#8155)
    QoreNamespaceEntry ns_pgm_helper;
    const qore_ns_private* n = priv->enterNamespace(ns_pgm_helper);
    // a class whose Program has been deleted has no static methods to find (qore#8592)
    if (!n && priv->ownerDeleted()) {
        return nullptr;
    }
    ns_pgm_helper.lockRootOf(n);
    return priv->runtimeFindCommittedStaticMethod(nme, access, class_ctx);
}

const QoreMethod* QoreClass::findMethod(const char* nme) const {
    const qore_class_private* class_ctx = runtime_get_class_if_any();
    if (class_ctx && !priv->runtimeCheckPrivateClassAccess(class_ctx)) {
        class_ctx = nullptr;
    }
    ClassAccess access = Public;
    return priv->runtimeFindCommittedMethod(nme, access, class_ctx);
}

const QoreMethod* QoreClass::findMethod(const char* nme, ClassAccess& access) const {
    const qore_class_private* class_ctx = runtime_get_class_if_any();
    if (class_ctx && !priv->runtimeCheckPrivateClassAccess(class_ctx)) {
        class_ctx = nullptr;
    }
    return priv->runtimeFindCommittedMethod(nme, access, class_ctx);
}

const QoreMethod* QoreClass::findLocalStaticMethod(const char* nme) const {
    return priv->findLocalCommittedStaticMethod(nme);
}

const QoreMethod* QoreClass::findLocalMethod(const char* nme) const {
    return priv->findLocalCommittedMethod(nme);
}

bool QoreClass::hasCopy() const {
   return priv->copyMethod ? true : false;
}

qore_classid_t QoreClass::getID() const {
   return priv->classID;
}

//! Returns true if a base class of \a top, at any level, is a builtin class: the walk of
//! qore_class_private::isOrHasBuiltinAncestor() when \a top is not builtin and its state is not known yet
/** A walk of the hierarchy with a stack of its own, not a recursion, which the depth of a hierarchy could make exhaust
    the thread's stack (qore#8192, as for the walks of qore#7539); it searches the parents of each class in their order,
    as the recursion that it replaces, and each committed class that it decides keeps its state, so each is decided
    once.  The classes on the path are tracked only once the walk goes past the parents of \a top, so that the common
    hierarchy, whose parents are builtin classes or are decided, allocates nothing.
*/
static QORE_INTERN_NOINLINE bool qore_class_find_builtin_ancestor(const qore_class_private* top) {
    assert(!top->sys);
    struct Frame {
        const qore_class_private* cls;
        //! the index of the next parent of the class to search
        size_t next;
    };
    HierarchyWalkStack<Frame> stack;
    //! the classes on the path: a class on the path is its own ancestor (a hierarchy that its parse rejected)
    std::unordered_set<const qore_class_private*> on_stack;
    stack.push({top, 0});
    while (true) {
        Frame& f = stack.back();
        const qore_class_private* cls = f.cls;
        bool found = false;
        const qore_class_private* undecided = nullptr;
        if (cls->scl) {
            while (f.next < cls->scl->size()) {
                const BCNode* n = (*cls->scl)[f.next++];
                if (!n->sclass) {
                    continue;
                }
                const qore_class_private* parent = qore_class_private::get(*n->sclass);
                if (parent->sys) {
                    found = true;
                    break;
                }
                signed char state = parent->builtin_ancestor_state.load(std::memory_order_relaxed);
                if (state >= 0) {
                    if (state) {
                        found = true;
                        break;
                    }
                    continue;
                }
                if (on_stack.empty()) {
                    on_stack.insert(top);
                }
                if (!on_stack.insert(parent).second) {
                    continue;
                }
                undecided = parent;
                break;
            }
        }
        if (undecided) {
            // f is not valid after the push
            stack.push({undecided, 0});
            continue;
        }
        if (found) {
            // each class on the path has the builtin class as an ancestor; a committed class's hierarchy no longer
            // changes
            while (!stack.empty()) {
                const qore_class_private* c = stack.back().cls;
                if (c->committed) {
                    c->builtin_ancestor_state.store(1, std::memory_order_relaxed);
                }
                stack.pop();
            }
            return true;
        }
        // the class has no builtin ancestor
        if (cls->committed) {
            cls->builtin_ancestor_state.store(0, std::memory_order_relaxed);
        }
        stack.pop();
        if (stack.empty()) {
            return false;
        }
        on_stack.erase(cls);
    }
}

bool qore_class_private::isOrHasBuiltinAncestor() const {
    if (sys) {
        return true;
    }
    signed char state = builtin_ancestor_state.load(std::memory_order_relaxed);
    if (state >= 0) {
        return state;
    }
    return qore_class_find_builtin_ancestor(this);
}

bool QoreClass::isSystem() const {
   return priv->sys;
}

int QoreClass::setEnforcedDomains(int64 domains) {
    if (domains & ~static_cast<int64>(QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS)) {
        return -1;
    }
    // the state of the private data, which the copies of the class share: a class in a namespace can be in use
    if (priv->hasNamespace()) {
        return -1;
    }
    priv->enforced_dom = domains;
    return 0;
}

int64 QoreClass::getEnforcedDomains() const {
    return priv->enforced_dom;
}

int64 qore_class_private::getUncontrolledApiImpliedDomain() const {
    if (!(domain & QDOM_UNCONTROLLED_API)) {
        return 0;
    }
    int64 rv = 0;
    bool found = own_uncontrolled;
    if (own_uncontrolled) {
        rv = QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS & ~enforced_dom;
    }
    if (scl) {
        for (const BCNode* i : *scl) {
            const QoreClass* sc = i->sclass;
            if (sc && (sc->priv->domain & QDOM_UNCONTROLLED_API)) {
                found = true;
                rv |= sc->priv->getUncontrolledApiImpliedDomain();
            }
        }
    }
    // the domain from an unknown source (fail closed)
    if (!found) {
        rv = QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS & ~enforced_dom;
    }
    return rv;
}

bool QoreClass::isModulePublic() const {
    return priv->pub;
}

bool QoreClass::isAbstract() const {
    return priv->hasAbstract();
}

bool QoreClass::isFinal() const {
    return priv->final;
}

bool QoreClass::isDeprecated() const {
    return priv->deprecated;
}

void qore_class_private::parseCheckDeprecated(const QoreProgramLocation* loc, const qore_class_private* ctx) const {
    if (!deprecated || (ctx && (ctx == this || ctx->deprecated))) {
        return;
    }
    qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_DEPRECATED, "DEPRECATED", "reference to "
        "deprecated class '%s'; to disable this warning, use '%%disable-warning deprecated' in your code",
        name.c_str());
}

void qore_class_private::parseCheckDeprecated(const QoreProgramLocation* loc) const {
    parseCheckDeprecated(loc, parse_get_class_priv());
}

bool QoreClass::isInjected() const {
    return priv->inject;
}

bool QoreClass::isPseudoClass() const {
    return priv->name[0] == '<';
}

const QoreClass* QoreClass::getInjectedAsClass() const {
    if (priv->injectedClass) {
        return priv->injectedClass->cls;
    }
    return nullptr;
}

QoreClass* QoreClass::getInjectedAsClass() {
    if (priv->injectedClass) {
        return priv->injectedClass->cls;
    }
    return nullptr;
}

qore_type_t QoreClass::getPseudoClassType() const {
    if (!isPseudoClass()) {
        return -1;
    }

    if (priv->name == "<value>") {
        return -1;
    }

    if (priv->name == "<binary>") {
        return NT_BINARY;
    }

    if (priv->name == "<bool>") {
        return NT_BOOLEAN;
    }

    if (priv->name == "<buffer>") {
        return NT_BUFFER;
    }

    if (priv->name == "<callref>") {
        return NT_FUNCREF;
    }

    if (priv->name == "<char>") {
        return NT_CHAR;
    }

    if (priv->name == "<closure>") {
        return NT_RUNTIME_CLOSURE;
    }

    if (priv->name == "<date>") {
        return NT_DATE;
    }

    if (priv->name == "<float>") {
        return NT_FLOAT;
    }

    if (priv->name == "<hash>") {
        return NT_HASH;
    }

    if (priv->name == "<int>") {
        return NT_INT;
    }

    if (priv->name == "<list>") {
        return NT_LIST;
    }

    if (priv->name == "<nothing>") {
        return NT_NOTHING;
    }

    if (priv->name == "<number>") {
        return NT_NUMBER;
    }

    if (priv->name == "<object>") {
        return NT_OBJECT;
    }

    assert(priv->name == "<string>");
    return NT_STRING;
}

QoreValue QoreClass::evalPseudoMethod(const QoreValue n, const char* nme, const QoreListNode* args,
        ExceptionSink* xsink) const {
    assert(isPseudoClass());
    RuntimeConfig& rc = rc_get_current_ref();
    return priv->evalPseudoMethod(n, nme, args, rc, xsink);
}

QoreValue QoreClass::evalPseudoMethod(const QoreMethod* m, const QoreExternalMethodVariant* variant,
        const QoreValue n, const QoreListNode* args, ExceptionSink* xsink) const {
    QORE_DBG_RUNTIME_CHOSEN_VARIANT();
    assert(isPseudoClass());
    // a variant chosen by the caller is not called with some of its parameters if it takes all or none (qore#7990)
    if (qore_check_chosen_variant_args(reinterpret_cast<const AbstractQoreFunctionVariant*>(variant), args, getName(),
            m ? m->getName() : nullptr, xsink)) {
        return QoreValue();
    }
    RuntimeConfig& rc = rc_get_current_ref();
    return priv->evalPseudoMethod(m, reinterpret_cast<const AbstractQoreFunctionVariant*>(variant), n, args, rc,
        xsink);
}

void QoreClass::setSystem() {
    // QoreNamespace::addSystemClass() calls this for each copy of a published class that a module adds to a Program
    // (QoreClass(const QoreClass&), which shares the private data, module-jni), from any thread: a class that is a
    // system class already, with no source Program, is not written, as its flags share a memory location with the
    // ones that other threads read without a lock (qore#7993)
    if (priv->sys && priv->committed && priv->loc == &loc_builtin && !priv->spgm.load(std::memory_order_acquire)) {
        assert(!priv->dep_source_program);
        return;
    }
#ifdef DEBUG
    class_system_writes.fetch_add(1, std::memory_order_relaxed);
#endif
    priv->sys = true;
    priv->committed = true;
    priv->loc = &loc_builtin;
    // the qore_class_private constructor captures the ambient Program as the class's source Program,
    // which is right for a user class -- it is the Program the class was parsed in -- but wrong for a
    // builtin class: one builtin class is shared by every Program that imports the module defining
    // it, and the Program that happened to be current when that module was initialized has no
    // relationship to the Programs that later use the class.  Keeping it makes every method call on
    // the class switch the runtime context into that unrelated Program, so module code checking the
    // caller's restrictions from C++ -- e.g. getProgram()->getParseOptions() & PO_NO_FILESYSTEM
    // before touching a file on the caller's behalf -- reads the wrong Program's parse options and
    // its check silently passes.
    // Note that QoreBuiltinClass(QoreProgram*, ...) assigns the source Program after calling this
    // method, so a Program supplied explicitly by a module is kept while the class is held only by its
    // objects; QoreNamespace::addSystemClass() calls this method again and clears it.
    QoreProgram* spgm = priv->spgm.exchange(nullptr);
    if (spgm) {
        // the reference that the class holds on its source Program is released with it, whichever it is: a strong
        // reference (deref_source_program), or the dependency reference of a class that a module created for the
        // Program with QoreBuiltinClass(QoreProgram*, ...) (dep_source_program, qore#7797), which kept the Program
        // from ever being destroyed when it was not released here (qore#7890)
        // the Program is not freed here: the caller is the code that created the class for it, or that adds it to a
        // namespace, before the class is published, so the Program is still alive, and code that reads spgm without
        // dataLock() (see getReferencedSourceProgram()) cannot reach the class yet
        priv->releaseSourceProgram(spgm, nullptr);
        priv->deref_source_program = false;
    }
    // a class without a source Program holds no reference to one
    assert(!priv->dep_source_program);
}

void QoreClass::setMemberWriteGate(q_member_write_gate_t gate) {
    assert(!priv->initialized);
    priv->member_write_gate = gate;
    priv->member_write_gate_classid = gate ? priv->classID : 0;
}

bool QoreClass::hasMemberWriteGate() const {
    return priv->member_write_gate != nullptr;
}

const qore_class_private* qore_class_private::getMemberWriteGateClass() const {
    assert(member_write_gate);
    if (member_write_gate_classid == classID) {
        return this;
    }
    // the gate is inherited from the base class that registered it; the domains of that class are not those of this
    // class: the domain of a builtin base class is not added to a builtin subclass, as a builtin method keeps the
    // domain of its own class
    const QoreClass* gate_cls = scl ? scl->sml.getClass(member_write_gate_classid) : nullptr;
    assert(gate_cls);
    return gate_cls ? qore_class_private::get(*gate_cls) : nullptr;
}

int qore_class_private::checkExternalMemberCode(const qore_class_private& code_cls,
        const QoreSandboxProvenanceHelper& provenance, const char* mem, ExceptionSink* xsink) {
    // the object's code is of another tenant than the trusted build that a tenant called, as for a method call
    // (qore#6536)
    if (provenance.getContext() && qore_sandbox_check_isolation(xsink, "accessing a member")) {
        return -1;
    }
    // the functional domains of the class whose builtin code serves the access, as for a builtin method call of the
    // class (qore#8026)
    return code_cls.domain ? qore_check_builtin_member_code_domain(code_cls.domain, *code_cls.cls, mem, xsink) : 0;
}

void QoreClass::setVariantCallableCheck(q_external_variant_callable_t f) {
    priv->variant_callable_check.store(f, std::memory_order_release);
}

QoreValue qore_class_private::evalMemberWriteGate(QoreObject* self, const char* member, QoreValue value,
        QoreMemberWriteOp operation, ExceptionSink* xsink) const {
    assert(member_write_gate);
    // the gate runs as a builtin method of the class that registered it, with the object's provenance (qore#8026)
    QoreSandboxProvenanceHelper provenance(self);
    const qore_class_private* gate_cls = getMemberWriteGateClass();
    if (!gate_cls) {
        // fails closed: the class whose domains decide is unknown
        xsink->raiseException("INVALID-FUNCTION-ACCESS", "the class of the member write gate of class '%s' cannot "
            "be found", name.c_str());
        return QoreValue();
    }
    if (checkExternalMemberCode(*gate_cls, provenance, member, xsink)) {
        return QoreValue();
    }
    ReferenceHolder<AbstractPrivateData> data(self->getReferencedPrivateData(member_write_gate_classid, xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    ValueHolder result(member_write_gate(self, *data, member, value, operation, xsink), xsink);
    return *xsink ? QoreValue() : result.release();
}

namespace {
//! adds a member and its name, copied, to a map, which frees them when it is destroyed; they are freed here if they
//! are not added (defined below)
void add_owned_member(QoreMemberMap& map, const char* name, QoreMemberInfo* info);
}

void qore_class_private::addBuiltinMemberWithAccessors(const char* mem, ClassAccess access,
        const QoreTypeInfo* n_typeinfo, q_member_get_t get, q_member_set_t set, const void* ptr,
        q_member_del_t del) {
    assert(!members.inList(mem));
    assert(get && set);
    // the accessors own the module data from here on, also if adding the member fails; the module data are released
    // here if the accessors cannot be made
    std::shared_ptr<const QoreMemberAccessors> accessors;
    try {
        accessors = std::make_shared<const QoreMemberAccessors>(get, set, del, ptr, classID);
    } catch (...) {
        if (del) {
            del(ptr);
        }
        throw;
    }
    std::unique_ptr<QoreMemberInfo> mi(new QoreMemberInfo(&loc_builtin, n_typeinfo, nullptr, QoreValue(), access,
        this));
    mi->setAccessors(std::move(accessors));
    if (!has_sig_changes) {
        has_sig_changes = true;
    }
    // the accessor flags are set before the member is added: a map that is not frozen keeps the member also if its
    // index cannot be updated, and the member's accessors must then be found; a flag left set when the member is not
    // added only makes member accesses take the slower path of a class with accessors.  Written only when it
    // changes: a member added to a published class (module-jni) is added while other threads read the class's flags
    // without a lock
    setHasMemberAccessors();
    // the name and the member (with the accessors, which release the module data) are freed if the map does not keep
    // them, as when the index of a published map cannot be built (qore#7701)
    addOwnedMember(mem, access, mi.release());
}

void qore_class_private::addMember(const char* mem, ClassAccess access, const QoreTypeInfo* n_typeinfo,
        QoreValue initial_value, const QoreProgramLocation* loc) {
    assert(!members.inList(mem));
    if (!has_sig_changes) {
        has_sig_changes = true;
    }
    // the member takes the reference of the initial value; it is released here if the member cannot be made
    QoreMemberInfo* info;
    try {
        info = new QoreMemberInfo(loc ? loc : &loc_builtin, n_typeinfo, nullptr, initial_value, access, this);
    } catch (...) {
        initial_value.discard(nullptr);
        throw;
    }
    addOwnedMember(mem, access, info);
}

void qore_class_private::addOwnedMember(const char* mem, ClassAccess access, QoreMemberInfo* info) {
    bool set_public = access == Public && !has_public_memdecl;
    if (set_public) {
        has_public_memdecl = true;
    }
    try {
        add_owned_member(members, mem, info);
    } catch (...) {
        if (set_public && !members.inList(mem)) {
            has_public_memdecl = false;
        }
        throw;
    }
}

QoreValue qore_class_private::evalMemberAccessorGet(QoreObject* self, const char* mem, const QoreMemberInfo& mi,
        ExceptionSink* xsink) const {
    const QoreMemberAccessors* accessors = mi.getAccessors();
    assert(accessors);
    // the accessor runs as a builtin method of the class that declares the member, with the object's provenance
    // (qore#8026)
    QoreSandboxProvenanceHelper provenance(self);
    if (checkExternalMemberCode(*mi.getClass(), provenance, mem, xsink)) {
        return QoreValue();
    }
    ReferenceHolder<AbstractPrivateData> data(self->getReferencedPrivateData(accessors->classid, xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    ValueHolder rv(accessors->get(self, *data, mem, accessors->ptr, xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    // the declared type applies to a value from external storage as it does to one assigned in Qore code
    const QoreTypeInfo* mti = mi.getTypeInfo();
    if (QoreTypeInfo::hasType(mti)) {
        QoreTypeInfo::acceptInputMember(mti, mem, *rv, xsink);
        if (*xsink) {
            return QoreValue();
        }
    }
    return rv.release();
}

int qore_class_private::evalMemberAccessorSet(QoreObject* self, const char* mem, const QoreMemberInfo& mi,
        QoreValue value, ExceptionSink* xsink) const {
    const QoreMemberAccessors* accessors = mi.getAccessors();
    assert(accessors);
    // as evalMemberAccessorGet() (qore#8026)
    QoreSandboxProvenanceHelper provenance(self);
    if (checkExternalMemberCode(*mi.getClass(), provenance, mem, xsink)) {
        return -1;
    }
    ReferenceHolder<AbstractPrivateData> data(self->getReferencedPrivateData(accessors->classid, xsink), xsink);
    if (*xsink) {
        return -1;
    }
    accessors->set(self, *data, mem, accessors->ptr, value, xsink);
    return *xsink ? -1 : 0;
}

QoreValue qore_class_private::evalExternalMemberWrite(QoreObject* self, const char* member, QoreValue value,
        QoreMemberWriteOp operation, ExceptionSink* xsink) const {
    if (const QoreMemberInfo* mi = findAccessorMember(member)) {
        if (operation == QoreMemberWriteOp::Assign) {
            evalMemberAccessorSet(self, member, *mi, value, xsink);
            return QoreValue();
        }
        // a removal or deletion returns the previous value and leaves the member without a value
        ValueHolder old(evalMemberAccessorGet(self, member, *mi, xsink), xsink);
        if (*xsink || evalMemberAccessorSet(self, member, *mi, QoreValue(), xsink)) {
            return QoreValue();
        }
        return old.release();
    }
    return evalMemberWriteGate(self, member, value, operation, xsink);
}

bool QoreClass::hasMemberGate() const {
    return priv->memberGate != nullptr;
}

bool QoreClass::hasMethodGate() const {
    return priv->methodGate != nullptr;
}

bool QoreClass::hasMemberNotification() const {
    return priv->memberNotification != nullptr;
}

int64 QoreClass::getDomain() const {
    return priv->domain;
}

const char* qore_class_private::memberDiagnosticName() const {
    QoreProgram* pgm = getProgram();
    if (pgm) {
        const auto* root = qore_root_ns_private::get(*pgm->getRootNS());
        qore_root_ns_private::RuntimeNamespaceReadLocker lock(root);
        ConstAllNamespacesIterator i(root->nsmap);
        while (i.next()) {
            // Formatting an error must not invoke a namespace's class handler.
            const QoreClass* other = qore_ns_private::get(*i.get())->classList.find(name.c_str());
            if (other && path != other->getPath()) {
                return diagnosticPath(*cls);
            }
        }
    }
    return name.c_str();
}

const char* QoreClass::getName() const {
    return priv->name.c_str();
}

int QoreClass::numMethods() const {
    return priv->num_methods;
}

int QoreClass::numStaticMethods() const {
    return priv->num_static_methods;
}

int QoreClass::numUserMethods() const {
    return priv->num_user_methods;
}

int QoreClass::numStaticUserMethods() const {
    return priv->num_static_user_methods;
}

void QoreClass::addBuiltinBaseClass(QoreClass* qc) {
    qore_class_private::BaseClassSharedMark mark(*priv, *qc->priv);
    priv->linkBaseClass(qc, false, qore_class_private::AncestryLinkMode::ParentOnly, new BCNode(&loc_builtin, qc));
}

void QoreClass::addDefaultBuiltinBaseClass(QoreClass* qc) {
    addBuiltinBaseClass(qc);
    // make sure no methodID has already been assigned
    assert(priv->methodID == priv->classID);
    priv->methodID = qc->priv->classID;
}

void QoreClass::setReleasePrivateDataAfterDestructors() {
    // a destructor of the class's own receives its private data and releases it
    assert(!priv->destructor);
    priv->release_private_data_after_dtors.store(true, std::memory_order_relaxed);
}

int QoreClass::setConstructorRunsBaseClassConstructors() {
    // only for a class of a module, before it is published (the flag is read without a lock by the threads that
    // construct objects of the class) and before its constructors are added: addConstructor() makes the variants of a
    // class with the flag (BuiltinConstructorRunningBaseClassesValueVariant), so that the constructors of other
    // classes test no flag (qore#8874); a class in a namespace or that other threads can reach is refused: a copy
    // made by Program::importClass() is neither builtin-finalized nor without the system flag, but it is in a
    // namespace; a class that is not builtin yet must not be a %Qore class that has been committed
    bool refused = priv->builtin_finalized || priv->constructor || priv->hasNamespace() || priv->isReachable()
        || (!priv->sys && priv->committed);
    assert(!refused);
    if (refused) {
        return -1;
    }
    // the class is a builtin class now, as when a builtin member is added
    if (!priv->sys) {
        priv->sys = priv->committed = true;
    }
    priv->ctor_runs_bcl = true;
    return 0;
}

bool QoreClass::constructorRunsBaseClassConstructors() const {
    return priv->ctor_runs_bcl;
}

void QoreClass::addBuiltinVirtualBaseClass(QoreClass* qc) {
    priv->addBaseClass(qc, true);
}

#ifdef DEBUG
std::atomic<int64> qore_param_class_check_steps{0};
#endif

namespace {
//! A level of the walk of qore_class_private::findParameterizedBaseTypeInfo()
struct ParameterizedBaseWalkFrame {
    //! the class whose parent classes are walked
    const qore_class_private* cls;
    //! the index of its next parent class
    size_t next;
    //! the class with the type arguments that it has in the walk, if it has type parameters (see
    //! findParameterizedBaseTypeInfo())
    const QoreParameterizedClassTypeInfo* source;
};
}

const QoreTypeInfo* qore_class_private::getParameterizedParentTypeInfo(const QoreClass& parent) const {
    for (const QoreTypeInfo* parent_type : parameterized_vparents) {
        const QoreParameterizedClassTypeInfo* parent_pti = QoreTypeInfo::getParameterizedClassType(parent_type);
        if (parent_pti && sameDeclaration(parent_pti->getBaseClass(), &parent)) {
            return parent_type;
        }
    }
    // a generic class that defaults to a value-erased instance for raw use can be inherited without type arguments
    // (qore#6082), which is inheriting it with auto for each (as a class loaded from compiled code records it)
    const qore_class_private* p = qore_class_private::get(parent);
    if (p->hasTypeParams() && p->rawConstructionDefaultsToAuto()) {
        type_vec_t raw_args(p->type_params.size(), autoTypeInfo);
        return p->getTypeInfo(raw_args);
    }
    return nullptr;
}

//! Type comparison accepts the same completed class signature in another Program. Binding a type parameter
//! to its declaring class still requires declaration identity (qore#7474).
static bool matches_generic_base(const QoreClass* base, const QoreClass* target, bool match_class_type) {
    if (qore_class_private::sameDeclaration(base, target)) {
        return true;
    }
    const qore_class_private* b = qore_class_private::get(*base);
    const qore_class_private* t = qore_class_private::get(*target);
    return match_class_type && b->hash && t->hash && b->equal(*t);
}

const QoreTypeInfo* qore_class_private::findParameterizedBaseTypeInfo(const QoreParameterizedClassTypeInfo* source,
        const QoreClass* target_base, bool match_class_type) const {
    // the parent classes are walked depth first in the order in which they are declared, through those that are not
    // generic too (W<V> inherits H inherits G<float>), iteratively, as the hierarchy can be as long as the code
    // declares it (issue #6047); the type arguments of a parent class are those of the walk's path to it
    // (G<float> for HK inherits K<float> and K<U> inherits G<U>), so that the first one found is the answer
    // (qore#6447), as a class cannot inherit two different specializations of a generic class (see
    // parseCheckGenericParentInstantiations()); a generic class that defaults to a value-erased instance for raw use
    // and is inherited without type arguments is that instance on the path that inherits it so, as in a class loaded
    // from compiled code (see getParameterizedParentTypeInfo())
    HierarchyWalkStack<ParameterizedBaseWalkFrame> stack;
    // the classes whose walk ended without an answer: whether the walk of a class finds the target class depends
    // only on the class, not on the type arguments of the path to it (a substitution in the specialization of a
    // parent class gives a specialization of the same class), and the walk ends at the first answer, so a class that a
    // path through a class with more than one parent class (a diamond, or a lattice of them, with as many paths as 2^n
    // to a class n levels down) reaches again is not walked again, with type arguments or without: each class is
    // walked once (qore#6449); a class popped before a class with more than one parent class is walked cannot be
    // reached again
    std::set<const qore_class_private*> walked;
    bool multiple = false;
    stack.push({this, 0, source});
    while (!stack.empty()) {
        ParameterizedBaseWalkFrame& f = stack.back();
        // a class hierarchy with an error (such as a circular one) is not walked further
        if (!f.cls->scl || !f.cls->scl->valid || f.next == f.cls->scl->size()) {
            if (multiple && f.cls != this) {
                walked.insert(f.cls);
            }
            stack.pop();
            continue;
        }
        if (!f.next && f.cls->scl->size() > 1) {
            multiple = true;
        }
        QORE_PARAM_CLASS_CHECK_STEP();
        const BCNode& n = *(*f.cls->scl)[f.next++];
        // if there was a parse error finding the base class, then skip
        if (!n.sclass) {
            continue;
        }
        const QoreParameterizedClassTypeInfo* parent_pti = nullptr;
        if (const QoreTypeInfo* parent_type = f.cls->getParameterizedParentTypeInfo(*n.sclass)) {
            if (f.source) {
                parent_type = qore_substitute_type_params_if_needed(parent_type, f.source);
            }
            parent_pti = QoreTypeInfo::getParameterizedClassType(parent_type);
            if (!parent_pti) {
                continue;
            }
            if (matches_generic_base(n.sclass, target_base, match_class_type)) {
                return parent_type;
            }
        } else if (matches_generic_base(n.sclass, target_base, match_class_type)) {
            continue;
        }
        const qore_class_private* parent = qore_class_private::get(*n.sclass);
        if (multiple && walked.count(parent)) {
            continue;
        }
        stack.push({parent, 0, parent_pti});
    }
    return nullptr;
}

const QoreTypeInfo* qore_class_private::getParameterizedBaseTypeInfo(
        const QoreParameterizedClassTypeInfo* source, const QoreClass* target_base, bool match_class_type) const {
    assert(source);
    assert(target_base);

    if (matches_generic_base(source->getBaseClass(), target_base, match_class_type)) {
        return source;
    }
    return findParameterizedBaseTypeInfo(source, target_base, match_class_type);
}

const QoreTypeInfo* qore_class_private::getConcreteParameterizedBaseTypeInfo(const QoreClass* target_base,
        bool allow_raw_self, bool match_class_type) const {
    assert(target_base);

    // a generic class that defaults to a value-erased instance for raw use is seen as that instance
    const QoreParameterizedClassTypeInfo* source = nullptr;
    if (hasTypeParams() && rawConstructionDefaultsToAuto()) {
        type_vec_t raw_args(type_params.size(), autoTypeInfo);
        const QoreTypeInfo* raw_self = getTypeInfo(raw_args);
        if (allow_raw_self && matches_generic_base(cls, target_base, match_class_type)) {
            return raw_self;
        }
        source = QoreTypeInfo::getParameterizedClassType(raw_self);
    }
    return findParameterizedBaseTypeInfo(source, target_base, match_class_type);
}

const QoreTypeInfo* qore_class_private::runtimeResolveTypeParamDefault(size_t index) const {
    const char* default_type = index < type_params.size() ? type_params[index].getDefaultType() : nullptr;
    if (!default_type) {
        return nullptr;
    }
    {
        std::lock_guard<std::mutex> lock(runtime_default_lock);
        if (index < runtime_default_types.size() && runtime_default_types[index]) {
            return runtime_default_types[index];
        }
    }
    QoreProgram* pgm = spgm.load();
    QoreAOTTypeResolver resolver(pgm ? pgm : getProgram());
    // the name is resolved as in the class's declaration: in the namespace of the class first, then in the ones that
    // enclose it
    std::vector<std::string> candidates;
    if (*default_type != ':') {
        std::string ns_path = cls->getNamespacePath(false);
        size_t pos = ns_path.rfind("::");
        ns_path = pos == std::string::npos ? std::string() : ns_path.substr(0, pos);
        while (!ns_path.empty()) {
            candidates.push_back(ns_path + "::" + default_type);
            pos = ns_path.rfind("::");
            ns_path = pos == std::string::npos ? std::string() : ns_path.substr(0, pos);
        }
    }
    candidates.push_back(default_type);
    const QoreTypeInfo* rv = nullptr;
    for (const std::string& candidate : candidates) {
        // a class type is written as object<path> in compiled code
        for (const std::string& path : {candidate, "object<" + candidate + ">"}) {
            std::string error;
            const QoreTypeInfo* ti = resolver.resolve(path.c_str(), error);
            // object<X> of a class that does not exist gives a placeholder for a class to be loaded, not a type
            if (ti && error.empty() && !qore_type_info_is_aot_deferred(ti)) {
                rv = ti;
                break;
            }
        }
        if (rv) {
            break;
        }
    }
    if (rv) {
        std::lock_guard<std::mutex> lock(runtime_default_lock);
        if (runtime_default_types.size() < type_params.size()) {
            runtime_default_types.resize(type_params.size(), nullptr);
        }
        runtime_default_types[index] = rv;
    }
    return rv;
}

const QoreTypeInfo* qore_class_private::getInheritedStaticCallReceiverTypeInfo(const QoreMethod& m) {
    const QoreClass* mcls = m.getClass();
    assert(mcls && !mcls->hasTypeParameters());
    return qore_method_private::get(m)->getFunction()->hasGenericClassAncestor() ? mcls->getTypeInfo() : nullptr;
}

const QoreTypeInfo* qore_class_private::getStaticCallReceiverTypeInfo(const QoreMethod& m) const {
    const QoreClass* mcls = m.getClass();
    if (!mcls) {
        return nullptr;
    }
    if (!mcls->hasTypeParameters()) {
        return getInheritedStaticCallReceiverTypeInfo(m);
    }
    if (hasTypeParams()) {
        return nullptr;
    }
    return getConcreteParameterizedBaseTypeInfo(mcls, false);
}

const QoreTypeInfo* qore_class_private::parseGetStaticCallReceiverTypeInfo(const QoreMethod& m,
        const QoreClass* scope_cls, const qore_class_private* class_ctx, bool& current_receiver) {
    current_receiver = false;
    const QoreClass* mcls = m.getClass();
    if (!mcls) {
        return nullptr;
    }
    // the method of a class without type parameters binds those of the generic classes whose variants it has
    // wherever it is called from
    if (!mcls->hasTypeParameters()) {
        return getInheritedStaticCallReceiverTypeInfo(m);
    }
    // a class without type parameters names the specialization that it inherits
    if (scope_cls) {
        const qore_class_private* scope = qore_class_private::get(*scope_cls);
        if (!scope->hasTypeParams()) {
            return scope->getStaticCallReceiverTypeInfo(m);
        }
    }
    // a generic class named outside of its hierarchy: the type arguments are inferred from the arguments
    ClassAccess access;
    if (!class_ctx || (scope_cls && !class_ctx->parseCheckHierarchy(scope_cls, access))) {
        return nullptr;
    }
    if (!class_ctx->hasTypeParams()) {
        return class_ctx->getStaticCallReceiverTypeInfo(m);
    }
    current_receiver = true;
    // in a generic class, the receiver is the class with its own type parameters (G<T>) or the specialization of the
    // method's class that it inherits with them (G<list<X>> in K<X> inherits G<list<X>>), whose type parameters are
    // those of the running instantiation when the call is made (see CodeEvaluationHelper::initImpl())
    type_vec_t own_params;
    own_params.reserve(class_ctx->type_params.size());
    for (size_t i = 0, e = class_ctx->type_params.size(); i < e; ++i) {
        own_params.push_back(qore_get_type_parameter_type(class_ctx->cls, i, class_ctx->type_params[i].name.c_str()));
    }
    const QoreParameterizedClassTypeInfo* self = QoreTypeInfo::getParameterizedClassType(
        class_ctx->cls->getTypeInfo(own_params));
    return self ? class_ctx->getParameterizedBaseTypeInfo(self, mcls) : nullptr;
}

void QoreClass::addParameterizedBuiltinVirtualBaseClass(const QoreTypeInfo* typeInfo) {
    const QoreParameterizedClassTypeInfo* pti = QoreTypeInfo::getParameterizedClassType(typeInfo);
    assert(pti);
    priv->addBaseClass(const_cast<QoreClass*>(pti->getBaseClass()), true);
    priv->addParameterizedVirtualBase(typeInfo);
}

void QoreClass::addBaseClass(QoreClass* qc, bool virt) {
    priv->addBaseClass(qc, virt);
}

void QoreClass::addBaseClass(QoreClass* qc, ClassAccess access, bool virt) {
    priv->addBaseClass(qc, access, virt);
}

void QoreClass::initializeBuiltin() {
    priv->initializeBuiltin();
    // all of the class's base classes have been added (qore#7614)
    priv->closeBuiltinAncestry();
}

void QoreClass::finalizeBuiltinWithoutRegistration() {
    // as QoreNamespace::addSystemClass() does, without a namespace (qore#7701): a system class, without a source
    // Program; setSystem() releases the dependency reference that QoreBuiltinClass(QoreProgram*, ...) took on it
    // (qore#7797, qore#7890), so that a class that is abandoned does not keep the Program's memory until the module is
    // unloaded
    setSystem();
    // the signature names the namespace path of the class, from the path that the class was created with, in the form
    // of qore_ns_private::getPath() that QoreNamespace::addSystemClass() uses (no leading "::")
    std::string nspath;
    priv->getCreatedNamespacePath(nspath);
    priv->finalizeBuiltin(nspath.c_str());
}

bool qore_class_private::getCreatedNamespacePath(std::string& nspath) const {
    nspath.clear();
    size_t len = name.size();
    if (path.size() < len + 2 || path.compare(path.size() - len, len, name)
            || path.compare(path.size() - len - 2, 2, "::")) {
        return false;
    }
    nspath = path.substr(0, path.size() - len - 2);
    if (!nspath.compare(0, 2, "::")) {
        nspath.erase(0, 2);
    }
    // a path without a namespace names no location
    return !nspath.empty();
}

int QoreClass::runtimeCheckInstantiateClass(ExceptionSink* xsink) const {
    return priv->runtimeCheckInstantiateClass(xsink);
}

//! checks the functional domain of \a qc against \a po, and the restriction classes of an uncontrolled API whose
//! runtime does not enforce them (qore#7832) against \a class_po, the options of the code of \a code_pgm
/** \a class_po is \a po before the relief of the domains that the module of \a code_pgm declares, if \a po has it: a
    class that the module declares does not lift the class that its caller imposes (qore#7832)

    @return 0 if the class may be instantiated, -1 if not (CREATE-OBJECT-ERROR raised)
*/
static int qore_runtime_check_class_domain(const qore_class_private& qc, const QoreParseOptions& po,
        const QoreParseOptions& class_po, const QoreProgram* code_pgm, ExceptionSink* xsink) {
    if (!qore_parse_options_allow_domain(po, qc.domain)) {
        // the domains that the parse options deny, and the options that deny them (qore#152)
        xsink->raiseException("CREATE-OBJECT-ERROR", "current Program sandboxing restrictions do not allow "
            "access to the '%s' class; functional domain: %s", qc.name.c_str(), qore_describe_source_domains(
                qore_parse_options_denied_domains(po, qc.domain)).c_str());
        return -1;
    }
    if (qc.domain & QDOM_UNCONTROLLED_API) {
        int64 denied = class_po.getLo() & qc.getUncontrolledApiImpliedDomain();
        // the code of a library module trusted with uncontrolled APIs is trusted with the classes of its own Program
        // that its caller does not impose (see qore_uncontrolled_api_library_relief())
        if (denied) {
            denied &= ~qore_uncontrolled_api_library_relief(code_pgm);
        }
        if (denied) {
            xsink->raiseException("CREATE-OBJECT-ERROR", "current Program sandboxing restrictions do not allow "
                "access to the '%s' class; functional domain: %s%s", qc.name.c_str(),
                qore_describe_source_domains(denied).c_str(), qore_uncontrolled_api_denial_note(denied).c_str());
            return -1;
        }
    }
    return 0;
}

int QoreClass::runtimeCheckDomain(const QoreProgram& pgm, ExceptionSink* xsink) const {
    assert(xsink);
    // as at parse time (qore_program_private::parseAddDomain()): a restricting domain must not be set in the
    // Program, and a domain the Program has to allow explicitly (e.g. DEBUGGER) must be set
    const QoreParseOptions po = pgm.getParseOptions();
    return qore_runtime_check_class_domain(*priv, po, po, &pgm, xsink);
}

int qore_class_private::runtimeCheckInstantiateClassByName(const QoreClass& qc, const QoreProgram* pgm,
        ExceptionSink* xsink) {
    assert(xsink);
    if (pgm) {
        if (pgm == ::getProgram()) {
            // the code runs in the Program: its network and filesystem options are those of the code itself, which
            // the effective runtime parse options hold and are checked below - those of module code running for a
            // sandboxed caller are the module's own (see get_module_own_access_parse_options())
            const QoreParseOptions po = pgm->getParseOptions() & ~get_module_own_access_parse_options();
            if (qore_runtime_check_class_domain(*qc.priv, po, po, pgm, xsink)) {
                return -1;
            }
        } else if (qc.runtimeCheckDomain(*pgm, xsink)) {
            return -1;
        }
    }
    // code running in its own Program can also be restricted with the restrictions of its caller (module code
    // called from a restricted Program; see qore_set_user_call_runtime_po_override()), which only the effective
    // runtime parse options hold; the domains that the module declares are lifted from them for the module's own code,
    // as for the builtin code of the domain that the module's code calls, so that the class is decided as a \c new
    // expression of the class in the same code is (qore#8643); the restriction classes of an uncontrolled API are
    // checked with the options before that relief: a class that the module declares does not lift the class that its
    // caller imposes (qore#7832)
    if (pgm && pgm == ::getProgram()) {
        ThreadData* td = qore_get_thread_data();
        const QoreParseOptions class_po = runtime_get_parse_options();
        const QoreParseOptions po = qore_relieve_running_module_code_declared_domains(class_po, td, pgm);
        if (qore_runtime_check_class_domain(*qc.priv, po, class_po, pgm, xsink)) {
            return -1;
        }
    }
    return qc.priv->runtimeCheckInstantiateClass(xsink);
}

namespace {
//! true while the thread changes lists of ancestors that other threads can read (qore#7614)
/** Set while the ancestors of registered subclasses are added (AncestryRegistry::complete()) and while the parent
    classes are rescanned (QoreClass::rescanParents()), which change the lists of classes that can be in use
*/
thread_local bool sml_shared_append = false;

//! marks the changes of the thread as made to lists that other threads can read
class SharedSmlAppendHelper {
public:
    SharedSmlAppendHelper() : old(sml_shared_append) {
        sml_shared_append = true;
    }

    ~SharedSmlAppendHelper() {
        sml_shared_append = old;
    }

    SharedSmlAppendHelper(const SharedSmlAppendHelper&) = delete;
    SharedSmlAppendHelper& operator=(const SharedSmlAppendHelper&) = delete;

private:
    bool old;
};

//! releases the references of the classes, which were taken out of lists of ancestors with the lock of the registry
//! of ancestries held; called without that lock, as a release can destroy a class, which takes it (qore#7614)
void release_ancestor_refs(std::vector<QoreClass*>& released) {
    for (QoreClass* c : released) {
        qore_class_private::derefClass(*c, false, false, false);
    }
    released.clear();
}

//! the references of classes taken out of lists of ancestors with the lock of the registry held, released when it
//! goes out of scope, also on an exception; declared before the lock, so that it is destroyed after the lock is
//! released
class ReleasedAncestorRefs {
public:
    ReleasedAncestorRefs() = default;

    ~ReleasedAncestorRefs() {
        release_ancestor_refs(v);
    }

    ReleasedAncestorRefs(const ReleasedAncestorRefs&) = delete;
    ReleasedAncestorRefs& operator=(const ReleasedAncestorRefs&) = delete;

    std::vector<QoreClass*> v;
};

#ifdef DEBUG
//! a test hook called by AncestryRegistry::complete() after the list of ancestors of a subclass is published, with
//! the lock of the registry held, and by QoreClass::rescanParents() after the parent classes are rescanned (with the
//! lock held if any class is registered with a parent class whose ancestry is not final) (qore#7614); see
//! qore_dbg_set_ancestry_publish_hook()
std::atomic<void (*)(const QoreClass*)> ancestry_publish_hook{nullptr};
#endif
}

#ifdef DEBUG
//! sets the test hook called after the list of ancestors of a subclass is published by the completion of the ancestry
//! of a parent class (qore#7614); debug builds only, looked up by test modules with dlsym()
/** The hook can be called with the lock of the registry of ancestries held: it must not add base classes, close
    classes nor destroy classes, but it can wait for other threads that read lists of ancestors, as long as they do
    nothing that takes this lock: publishing a class (when the publication reaches a class whose ancestry is not
    final, qore_class_private::markAncestorsShared()), adding a base class to a class (linkBaseClass()), closing,
    rescanning or destroying a class, copying an imported class into another Program
    (qore_class_private::relinkCopiedAncestry()), or any other function of the registry; a hook that waits for such a
    thread deadlocks.  qore_dbg_ancestry_registry_locked() only tries the lock and never waits for it, so the hook can
    call it
*/
extern "C" DLLEXPORT void qore_dbg_set_ancestry_publish_hook(void (*hook)(const QoreClass*)) {
    ancestry_publish_hook.store(hook, std::memory_order_release);
}

//! returns true if the ancestry of the class is final (qore#7614); debug builds only, for tests (see dlsym())
extern "C" DLLEXPORT bool qore_dbg_class_ancestry_final(const QoreClass* qc) {
    return qore_class_private::get(*qc)->ancestryFinal();
}

//! returns true if \a child is registered as a subclass of \a parent in the registry of ancestries (qore#7614);
//! debug builds only, for tests (see dlsym())
extern "C" DLLEXPORT bool qore_dbg_class_ancestry_linked(const QoreClass* child, const QoreClass* parent) {
    return qore_class_private::isAncestryLinked(*qore_class_private::get(*child), *qore_class_private::get(*parent));
}
#endif

void AncestryErrorCapture::report() {
    if (!error) {
        return;
    }
    if (invalid) {
        qore_class_private* p = qore_class_private::get(*invalid);
        if (p->scl) {
            p->scl->valid = false;
        }
    }
    if (loc) {
        parse_error(*loc, "%s", msg.c_str());
    }
}

namespace {
//! A subclass registered with a parent class whose ancestry is not final (qore#7614)
struct AncestryLink {
    //! the subclass
    qore_class_private* cls;
    //! if the subclass inherits the parent class virtually
    bool is_virtual;
};

//! The registry of the subclasses of classes whose ancestries are not final (qore#7614)
/** A builtin class created at run time by a module gets the ancestors of each parent class when the parent class is
    added (qore_class_private::addBaseClass()).  A module that creates classes lazily (the jni module) can create a
    subclass of a class whose own base classes are still being added, when the creation of a base class of the class
    creates the subclass; the subclass is registered here with the parent class, and when the ancestry of the parent
    class is final (it is closed with qore_class_private::closeBuiltinAncestry() and the ancestries of all its own
    parent classes are final), the list of ancestors of the subclass is built again, as a build from scratch builds
    it, and published.

    The lock is held while the links are changed, while the base classes of a class that is not closed are added and
    while the lists of ancestors of registered subclasses are changed; these lists can be read by other threads
    meanwhile (BCSMList::view()).  Under the lock, only lists of base classes and of ancestors are read and changed and
    classes are referenced (qore_class_private::refClass(), whose data lock is a leaf lock); no reference is released
    (the classes are released afterwards, see release_ancestor_refs()), no parse error is raised
    (AncestryErrorCapture), no other lock is acquired and no other code is called, so that it is a leaf lock but for
    the data lock.  The registry is never destroyed: classes can be destroyed after static destructors run.
*/
struct AncestryRegistry {
    std::mutex lck;
    //! the registered subclasses of each parent class
    std::unordered_map<qore_class_private*, std::vector<AncestryLink>> children;
    //! the parent classes whose ancestries are not final, of each registered subclass
    std::unordered_map<qore_class_private*, std::vector<qore_class_private*>> parents;
    //! the number of registered links (the entries of the vectors of parents); written with the lock held, read
    //! without it by QoreClass::rescanParents() (see qore_class_private::rescanNeedsAncestryLock())
    std::atomic<size_t> link_count{0};

    //! registers \a child as a subclass of \a parent; returns true if it was not registered with it; the lock is held;
    //! strong exception guarantee
    bool link(qore_class_private* parent, qore_class_private* child, bool is_virtual) {
        assert(parent != child);
        std::vector<qore_class_private*>& pl = parents[child];
        if (std::find(pl.begin(), pl.end(), parent) != pl.end()) {
            return false;
        }
        // the room is made first, so that the links are added on both sides or not at all; an entry left empty is
        // removed, so that a class has an entry only if it has links (qore#8487: a class that is dropped has no
        // registered subclass)
        try {
            pl.reserve(pl.size() + 1);
            std::vector<AncestryLink>& cl = children[parent];
            cl.reserve(cl.size() + 1);
            pl.push_back(parent);
            cl.push_back({child, is_virtual});
        } catch (...) {
            if (pl.empty()) {
                parents.erase(child);
            }
            auto ci = children.find(parent);
            if (ci != children.end() && ci->second.empty()) {
                children.erase(ci);
            }
            throw;
        }
        link_count.fetch_add(1, std::memory_order_release);
        parent->ancestry_parent.store(true, std::memory_order_release);
        child->ancestry_linked.store(true, std::memory_order_release);
        child->ancestry_final.store(false, std::memory_order_release);
        return true;
    }

    //! removes the registration of \a child with \a parent that link() has just added; \a child_final is the
    //! state of the ancestry of \a child before, which it gets back if it has no other parent class in the
    //! registry; the lock is held; does not throw
    void unlink(qore_class_private* parent, qore_class_private* child, bool child_final) noexcept {
        unlinkParent(child, parent);
        unlinkChild(parent, child);
        if (!child->ancestry_linked.load(std::memory_order_relaxed)) {
            child->ancestry_final.store(child_final, std::memory_order_release);
        }
    }

    //! removes \a parent from the parent classes of \a child; returns true if \a child has none left; the lock is held
    bool unlinkParent(qore_class_private* child, qore_class_private* parent) {
        auto i = parents.find(child);
        if (i == parents.end()) {
            return false;
        }
        std::vector<qore_class_private*>& pl = i->second;
        auto pi = std::find(pl.begin(), pl.end(), parent);
        if (pi != pl.end()) {
            pl.erase(pi);
            link_count.fetch_sub(1, std::memory_order_release);
        }
        if (!pl.empty()) {
            return false;
        }
        parents.erase(i);
        child->ancestry_linked.store(false, std::memory_order_release);
        return true;
    }

    //! removes \a child from the subclasses of \a parent; the lock is held
    void unlinkChild(qore_class_private* parent, qore_class_private* child) {
        auto i = children.find(parent);
        if (i == children.end()) {
            return;
        }
        std::vector<AncestryLink>& cl = i->second;
        cl.erase(std::remove_if(cl.begin(), cl.end(), [child](const AncestryLink& l) {
            return l.cls == child;
        }), cl.end());
        if (cl.empty()) {
            children.erase(i);
            parent->ancestry_parent.store(false, std::memory_order_release);
        }
    }

    //! removes \a child from the registry as a subclass of all its parent classes; the lock is held; does not throw
    void unlinkFromParents(qore_class_private* child) noexcept {
        auto pi = parents.find(child);
        if (pi != parents.end()) {
            std::vector<qore_class_private*> pl = std::move(pi->second);
            parents.erase(pi);
            link_count.fetch_sub(pl.size(), std::memory_order_release);
            for (qore_class_private* p : pl) {
                unlinkChild(p, child);
            }
        }
        child->ancestry_linked.store(false, std::memory_order_release);
    }

    //! makes the ancestry of \a p final, and those of its registered subclasses that are then final in turn; the lock
    //! is held
    /** The list of ancestors of each registered subclass is built again as a build from scratch builds it (with the
        ancestors that the class got after the subclass inherited it where a build from scratch puts them) and
        published.  A worklist, not a recursion: a chain of subclasses can be long.  The classes of the replaced
        entries are added to \a released, to be released by the caller without the lock.

        Basic exception guarantee: an exception (only std::bad_alloc can be thrown) leaves the registry consistent:
        each subclass is either still registered with the class (its list unchanged, or already rebuilt, which a
        second rebuild repeats) or unlinked with its list rebuilt; the class stays closed but not final, and a later
        closeBuiltinAncestry() of it (finalizeBuiltin() after QoreClass::initializeBuiltin()) completes it again.  A
        subclass that was unlinked and queued here but not processed yet stays not final with its own subclasses
        registered.
    */
    void complete(qore_class_private* p, std::vector<QoreClass*>& released) {
        // the lists of the subclasses can be in use
        SharedSmlAppendHelper shared_append;
        std::vector<qore_class_private*> work;
        work.push_back(p);
        while (!work.empty()) {
            qore_class_private* x = work.back();
            work.pop_back();
            assert(x->ancestry_closed.load(std::memory_order_relaxed));
            assert(!x->ancestry_linked.load(std::memory_order_relaxed));
            // the hierarchy of the class may have been walked before all its base classes were added
            x->spans_programs_cache.store(0, std::memory_order_relaxed);
            auto i = children.find(x);
            if (i != children.end()) {
                std::vector<AncestryLink>& cl = i->second;
                while (!cl.empty()) {
                    AncestryLink l = cl.back();
                    // a hierarchy that has become circular keeps the list it had: no parse error is raised here, as
                    // the class is in use; the class that made it circular got a parse error when it was linked
                    if (l.cls->rebuildAncestors(released)) {
                        printd(0, "AncestryRegistry::complete() '%s': the hierarchy of the class is invalid; it keeps "
                            "the ancestors that it had\n", l.cls->name.c_str());
                    }
                    l.cls->spans_programs_cache.store(0, std::memory_order_relaxed);
#ifdef DEBUG
                    // called with the lock of the registry of ancestries held: a hook that waits for another
                    // thread deadlocks if that thread takes this lock, for example if it publishes, links, closes or
                    // destroys a class (see qore_dbg_set_ancestry_publish_hook() for the full list)
                    if (void (*hook)(const QoreClass*) = ancestry_publish_hook.load(std::memory_order_acquire)) {
                        hook(l.cls->cls);
                    }
#endif
                    work.reserve(work.size() + 1);
                    cl.pop_back();
                    if (unlinkParent(l.cls, x) && l.cls->ancestry_closed.load(std::memory_order_relaxed)) {
                        work.push_back(l.cls);
                    }
                }
                children.erase(i);
                x->ancestry_parent.store(false, std::memory_order_release);
            }
            x->ancestry_final.store(true, std::memory_order_release);
        }
    }
};

AncestryRegistry& ancestry_registry() {
    static AncestryRegistry* r = new AncestryRegistry;
    return *r;
}
}

#ifdef DEBUG
//! returns true if the lock of the registry of ancestries is held by another thread (qore#7614); debug builds only,
//! for tests that call it from a thread while another one waits in the test hook (see dlsym())
extern "C" DLLEXPORT bool qore_dbg_ancestry_registry_locked() {
    std::mutex& m = ancestry_registry().lck;
    if (m.try_lock()) {
        m.unlock();
        return false;
    }
    return true;
}

namespace {
//! the fault point of the copy of an imported class at which the current thread throws std::bad_alloc, 0 for none
//! (qore#7708); see qore_dbg_class_copy_fault()
thread_local int class_copy_fault_step = 0;
//! the number of fault points that the copy armed in the current thread has reached
thread_local int class_copy_fault_count = 0;

//! the state of a class and of what the import copy of the class references, compared before and after a copy
struct ClassCopyState {
    int refs;
    const QoreClass* new_copy;
    //! the functions of the methods of the class and their \c new_copy pointers
    std::vector<std::pair<const MethodFunctionBase*, const MethodFunctionBase*>> methods;
    size_t link_count;
    //! the reference count of the source Program of the class, -1 if it has none
    int pgm_refs;
    //! the reference count of the class that the copy is injected in place of, -1 if none
    int injected_refs;
    //! the function of the system constructor of the class and its \c new_copy pointer, nullptr if none
    std::pair<const MethodFunctionBase*, const MethodFunctionBase*> system_constructor{nullptr, nullptr};
    //! the reference counts of the classes of the list of ancestors of the class, which its copy references
    std::vector<int> base_refs;
    //! the number of links of the registry of the data (qore#7701)
    size_t data_link_count;

    ClassCopyState(const qore_class_private& qc, const qore_class_private* injected) : refs(qc.refs.reference_count()),
            new_copy(qc.new_copy), link_count(ancestry_registry().link_count.load(std::memory_order_acquire)),
            injected_refs(injected ? injected->refs.reference_count() : -1),
            data_link_count(qore_class_private::dataLinkCount()) {
        QoreProgram* p = qc.spgm.load(std::memory_order_acquire);
        pgm_refs = p ? p->reference_count() : -1;
        for (const hm_method_t* m : {&qc.hm, &qc.shm}) {
            for (auto& i : *m) {
                const MethodFunctionBase* f = qore_method_private::getMethodFunction(*i.second);
                methods.emplace_back(f, f->getNewCopy());
            }
        }
        if (qc.system_constructor) {
            const MethodFunctionBase* f = qore_method_private::getMethodFunction(*qc.system_constructor);
            system_constructor = {f, f->getNewCopy()};
        }
        if (qc.scl) {
            for (auto& i : qc.scl->sml.view()) {
                base_refs.push_back(qore_class_private::get(*i.first)->refs.reference_count());
            }
        }
    }

    //! returns true if the \c new_copy pointers of the class and of the functions of its system constructor and of
    //! its methods are those of \a old
    bool sameCopies(const ClassCopyState& old) const {
        return new_copy == old.new_copy && methods == old.methods && system_constructor == old.system_constructor;
    }
};

//! arms the fault point \a step of the copy of a class in the current thread for its lifetime (qore#7708)
struct ClassCopyFaultArm {
    explicit ClassCopyFaultArm(int step) {
        class_copy_fault_step = step;
        class_copy_fault_count = 0;
    }

    ~ClassCopyFaultArm() {
        class_copy_fault_step = 0;
        class_copy_fault_count = 0;
    }

    ClassCopyFaultArm(const ClassCopyFaultArm&) = delete;
    ClassCopyFaultArm& operator=(const ClassCopyFaultArm&) = delete;
};

//! returns the reference counts of a class and its copies (QoreClass::copy()) as a string, to compare (qore#7841)
std::string class_list_copy_state(const qore_class_private& qc) {
    size_t wrappers, var_wrappers;
    {
        std::lock_guard<std::mutex> al(qc.dataLock());
        wrappers = qc.qcrefs.size();
        var_wrappers = qc.var_ref_wrappers.size();
    }
    QoreString str;
    str.sprintf("%s: refs %d const %d data %d vars %d wrappers %zu var_wrappers %zu; ", qc.name.c_str(),
        qc.refs.reference_count(), qc.const_refs.reference_count(), qc.data_refs.reference_count(),
        qc.var_refs.reference_count(), wrappers, var_wrappers);
    return str.c_str();
}

//! returns a list of the reference counts of the classes of a list of ancestors
QoreListNode* class_copy_base_refs(const std::vector<int>& refs) {
    ReferenceHolder<QoreListNode> l(new QoreListNode(bigIntTypeInfo), nullptr);
    for (int r : refs) {
        l->push(r, nullptr);
    }
    return l.release();
}
}

void qore_class_copy_fault_point() {
    if (class_copy_fault_step && ++class_copy_fault_count == class_copy_fault_step) {
        throw std::bad_alloc();
    }
}

//! imports the class \a path of \a source into \a target as Program::importClass() does, with the fault point
//! \a step of the copy of the class armed (qore#7708); debug builds only, for tests (see dlsym())
/** The fault points of the copy are numbered from 1 in the order in which the copy reaches them; the copy throws
    std::bad_alloc at the point \a step, and this function catches it.

    @param target the Program that imports the class
    @param source the Program that the class is imported from
    @param path the path of the class in \a source
    @param new_name the name of the copy, or nullptr; with \a inject, the copy is injected in place of the class of
    \a source with this name (or with the path \a path if nullptr), as Program::importClass() does
    @param inject the injection flag of the import
    @param step the fault point at which the copy fails; 0 for none
    @param xsink for the exceptions of the import

    @return a hash with the keys: \c fault (true if the copy failed at the fault point, false if it has fewer fault
    points and succeeded), \c points (the number of fault points that the copy reached), \c published (true if the
    copy is in \a target: it succeeded, or failed at its last fault point, after it was published; qore#7840),
    \c refs_before and \c refs_after (the reference counts of the source class), \c copies_restored (true if the \c new_copy pointers
    of the source class and of the functions of its system constructor and of its methods are those that it had
    before the copy), \c links_before and \c links_after (the number of links of the registry of ancestries),
    \c pgm_refs_before and \c pgm_refs_after (the reference counts of the source Program of the class, -1 if it has
    none), \c data_links_before and \c data_links_after (the number of links of the registry of the data of classes,
    qore#7701), \c injected_refs_before and
    \c injected_refs_after (the reference counts of the class that the copy is injected in place of, -1 if none),
    \c base_refs_before and \c base_refs_after (lists of the reference counts of the classes of the list of
    ancestors of the source class), \c has_system_constructor (true if the source class has a system constructor),
    \c system_constructor_copy (the address of the copy that the \c new_copy pointer of the function of the source
    class's system constructor points to after the import, 0 if none), and if the copy was published,
    \c system_constructor_copy_found (true if that is the function of the system constructor of the copy made);
    nullptr if an exception was raised
*/
extern "C" DLLEXPORT QoreHashNode* qore_dbg_class_copy_fault(QoreProgram* target, QoreProgram* source,
        const char* path, const char* new_name, bool inject, int step, ExceptionSink* xsink) {
    const QoreClass* qc = source->findClass(path, xsink);
    if (!qc) {
        if (!*xsink) {
            xsink->raiseException("CLASS-COPY-FAULT-ERROR", "class '%s' not found", path);
        }
        return nullptr;
    }
    const qore_class_private* injected = nullptr;
    if (inject) {
        const QoreClass* ic = source->findClass(new_name ? new_name : path, xsink);
        if (*xsink) {
            return nullptr;
        }
        injected = ic ? qore_class_private::get(*ic) : nullptr;
    }
    const qore_class_private& priv = *qore_class_private::get(*qc);
    ClassCopyState before(priv, injected);
    bool fault = false;
    int points;
    {
        // the fault is disarmed also if the import fails otherwise
        ClassCopyFaultArm arm(step);
        try {
            qore_program_private::get(*target)->importClass(xsink, *qore_program_private::get(*source), path,
                new_name, inject, CSP_UNCHANGED, false);
        } catch (std::bad_alloc&) {
            fault = true;
        }
        points = class_copy_fault_count;
    }
    if (*xsink) {
        return nullptr;
    }
    // the copy is in the target if the import failed at its last fault point, after the copy was published (qore#7840)
    bool published = !fault;
    if (fault) {
        published = target->findClass(new_name ? new_name : path, xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    ClassCopyState after(priv, injected);
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("fault", fault, xsink);
    rv->setKeyValue("points", points, xsink);
    rv->setKeyValue("published", published, xsink);
    rv->setKeyValue("refs_before", before.refs, xsink);
    rv->setKeyValue("refs_after", after.refs, xsink);
    rv->setKeyValue("copies_restored", after.sameCopies(before), xsink);
    rv->setKeyValue("links_before", static_cast<int64>(before.link_count), xsink);
    rv->setKeyValue("links_after", static_cast<int64>(after.link_count), xsink);
    rv->setKeyValue("data_links_before", static_cast<int64>(before.data_link_count), xsink);
    rv->setKeyValue("data_links_after", static_cast<int64>(after.data_link_count), xsink);
    rv->setKeyValue("pgm_refs_before", before.pgm_refs, xsink);
    rv->setKeyValue("pgm_refs_after", after.pgm_refs, xsink);
    rv->setKeyValue("injected_refs_before", before.injected_refs, xsink);
    rv->setKeyValue("injected_refs_after", after.injected_refs, xsink);
    rv->setKeyValue("base_refs_before", class_copy_base_refs(before.base_refs), xsink);
    rv->setKeyValue("base_refs_after", class_copy_base_refs(after.base_refs), xsink);
    rv->setKeyValue("has_system_constructor", static_cast<bool>(before.system_constructor.first), xsink);
    // the copy of the system constructor that the source class's function points to, as an integer, to compare
    rv->setKeyValue("system_constructor_copy",
        static_cast<int64>(reinterpret_cast<uintptr_t>(after.system_constructor.second)), xsink);
    if (published) {
        // the function of the system constructor of the copy made, which the source class's function points to
        const QoreClass* copy = target->findClass(new_name ? new_name : path, xsink);
        if (*xsink) {
            return nullptr;
        }
        const qore_class_private* cp = copy ? qore_class_private::get(*copy) : nullptr;
        const MethodFunctionBase* f = cp && cp->system_constructor
            ? qore_method_private::getMethodFunction(*cp->system_constructor) : nullptr;
        rv->setKeyValue("system_constructor_copy_found", f && f == after.system_constructor.second, xsink);
    }
    return rv.release();
}

std::atomic<void (*)(const void*)> qore_static_var_copy_hook{nullptr};
std::atomic<void (*)(const void*, int)> qore_static_var_init_hook{nullptr};

//! the number of the next copies of a failed initializer's exceptions for a waiting access that fail as if no memory
//! could be allocated (qore#7880)
static std::atomic<int> static_var_init_failed_copies{0};

//! makes the next \a count copies of a failed initializer's exceptions for an access that waited for it fail as if no
//! memory could be allocated (qore#7880); debug builds only, looked up by test modules with dlsym()
extern "C" DLLEXPORT void qore_dbg_fail_next_static_var_init_copies(int count) {
    static_var_init_failed_copies.store(count > 0 ? count : 0);
}

//! sets the test hook that the first-run initialization of a static variable calls (qore#7876); debug builds only,
//! looked up by test modules with dlsym()
/** The hook is called with the variable and the phase (see qore_static_var_init_hook) by every initialization of a
    static variable in any thread; in phase 1 the write lock of the variable is held
*/
extern "C" DLLEXPORT void qore_dbg_set_static_var_init_hook(void (*hook)(const void*, int)) {
    qore_static_var_init_hook.store(hook, std::memory_order_release);
}

bool QoreVarInfo::dbgTryReplaceValue(QoreValue v, ExceptionSink* xsink) {
    ValueHolder holder(v, xsink);
    AbstractQoreNode* old;
    {
        QoreOptionalVarRWWriteLocker al(rwl);
        if (!al) {
            return false;
        }
        QoreValue nv = holder.release();
        // returns the node to release: the old value's, or the new value's for a fixed-type value holder
        old = val.assignAssume(nv);
    }
    // released with the lock released, as an assignment releases the old value
    if (old) {
        old->deref(xsink);
    }
    return true;
}

//! sets the test hook that the copy of a static variable calls with the read lock of the source variable held
//! (qore#7843); debug builds only, looked up by test modules with dlsym()
/** The hook is called with the source variable (see qore_dbg_class_static_var()) by every copy of a static
    variable in any thread, also those of the system classes when a Program is created; it must not wait for the write
    lock of the variable
*/
extern "C" DLLEXPORT void qore_dbg_set_static_var_copy_hook(void (*hook)(const void*)) {
    qore_static_var_copy_hook.store(hook, std::memory_order_release);
}

//! returns the static variable \a name of class \a qc, for qore_dbg_set_static_var_copy_hook(), or nullptr if the
//! class has no such variable (qore#7843); debug builds only, for tests (see dlsym())
extern "C" DLLEXPORT const void* qore_dbg_class_static_var(const QoreClass* qc, const char* name) {
    return qore_class_private::get(*qc)->vars.find(name);
}

//! returns true if the current thread holds the write lock of the static variable \a var (qore#7876); debug builds
//! only, for tests (see dlsym())
extern "C" DLLEXPORT bool qore_dbg_static_var_write_locked(const void* var) {
    return qore_var_rwlock_ops(static_cast<const QoreVarInfo*>(var)->rwl).writeLockedByCurrentThread();
}

//! replaces the value of the static variable \a var with \a v if no thread holds a lock of the variable
//! (qore#7843); debug builds only, for tests (see dlsym())
/** @param var the variable, as qore_dbg_class_static_var() returns it
    @param v the new value; a reference is taken

    @return true if the value was replaced, false if a lock of the variable is held
*/
extern "C" DLLEXPORT bool qore_dbg_static_var_try_replace(const void* var, QoreValue v, ExceptionSink* xsink) {
    return const_cast<QoreVarInfo*>(static_cast<const QoreVarInfo*>(var))->dbgTryReplaceValue(v.refSelf(), xsink);
}

//! imports the class \a path of \a source into \a target after the constants and the values of the static variables
//! of the classes of the root namespace of \a target are released, with the fault point \a step of the import armed
//! (qore#7840); debug builds only, for tests (see dlsym())
/** The import releases the references of the copy that the class list no longer holds when it adds it
    (QoreClassList::releaseAdded()); the entry must record each reference that is not released.

    @return a hash with the keys: \c fault (true if the import failed at the fault point), \c points (the number of
    fault points that the import reached), \c published (true if the copy is in \a target), and if it is,
    \c consts and \c vars (the flags of its class list entry: it holds a reference to the constants, to the values of
    the static variables) and \c has_consts (true if the copy still has its constants); nullptr if an exception was
    raised
*/
extern "C" DLLEXPORT QoreHashNode* qore_dbg_class_import_released_fault(QoreProgram* target, QoreProgram* source,
        const char* path, int step, ExceptionSink* xsink) {
    QoreClassList& list = qore_ns_private::get(*target->getRootNS())->classList;
    list.clearConstants(xsink);
    list.clear(xsink, target);
    if (*xsink) {
        return nullptr;
    }
    bool fault = false;
    int points;
    {
        ClassCopyFaultArm arm(step);
        try {
            qore_program_private::get(*target)->importClass(xsink, *qore_program_private::get(*source), path,
                nullptr, false, CSP_UNCHANGED, false);
        } catch (std::bad_alloc&) {
            fault = true;
        }
        points = class_copy_fault_count;
    }
    if (*xsink) {
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("fault", fault, xsink);
    rv->setKeyValue("points", points, xsink);
    const cl_rec_t* rec = list.findEntry(path);
    rv->setKeyValue("published", static_cast<bool>(rec), xsink);
    if (rec) {
        rv->setKeyValue("consts", rec->consts, xsink);
        rv->setKeyValue("vars", rec->vars, xsink);
        rv->setKeyValue("has_consts", !qore_class_private::get(*rec->cls)->constlist.empty(), xsink);
    }
    return rv.release();
}

//! copies the classes of a namespace of \a source as the copy of a namespace does, with the fault point \a step of the
//! copy armed (qore#7841); debug builds only, for tests (see dlsym())
/** The fault points of the copy are numbered from 1 in the order in which the copy reaches them; the copy throws
    std::bad_alloc at the point \a step, and this function catches it.  The copy is destroyed before this returns.

    @param source the Program
    @param ns_path the path of the namespace, or nullptr for the root namespace
    @param mode 0: the copy constructor of QoreClassList (the user classes of the root namespace, or every class of
    another namespace); 1: QoreClassList::mergeUserPublic() into a list whose constants and static variable values
    were released; 2: QoreClassList::importSystemClasses() into such a list; 3: the copy constructor from a copy of
    the list whose static variable values were released (whose copies do not share the values)
    @param step the fault point at which the copy fails; 0 for none

    @return a hash with the keys: \c fault (true if the copy failed at the fault point, false if it has fewer fault
    points and succeeded), \c points (the number of fault points that the copy reached), \c classes (the number of
    classes copied, if the copy succeeded), \c state_before and \c state_after (the reference counts of the classes
    of the namespace and the numbers of their copies, as a string); nullptr if an exception was raised
*/
extern "C" DLLEXPORT QoreHashNode* qore_dbg_class_list_copy_fault(QoreProgram* source, const char* ns_path, int mode,
        int step, ExceptionSink* xsink) {
    const QoreNamespace* ns = ns_path ? source->findNamespace(QoreString(ns_path)) : source->getRootNS();
    if (!ns) {
        xsink->raiseException("CLASS-COPY-FAULT-ERROR", "namespace '%s' not found", ns_path);
        return nullptr;
    }
    const QoreClassList& list = qore_ns_private::get(*ns)->classList;
    QoreParseOptions po(ns_path ? 0 : PO_NO_INHERIT_SYSTEM_CLASSES);
    auto state = [&list] () -> std::string {
        std::string rv;
        for (ConstClassListIterator i(list); i.next();) {
            rv += class_list_copy_state(*qore_class_private::get(*i.get()));
        }
        return rv;
    };
    std::string before = state();
    bool fault = false;
    int points;
    int64 classes = -1;
    auto count = [] (const QoreClassList& l) -> int64 {
        int64 rv = 0;
        for (ConstClassListIterator i(l); i.next();) {
            ++rv;
        }
        return rv;
    };
    {
        // the copy made without a fault for mode 3, whose values are released
        std::unique_ptr<QoreClassList> released;
        if (mode == 3) {
            released.reset(new QoreClassList(list, po, nullptr));
            released->clear(xsink, nullptr);
        }
        // the list that the classes are added to in modes 1 and 2, whose constants and values are released
        QoreClassList target;
        if (mode == 1 || mode == 2) {
            target.clearConstants(xsink);
            target.clear(xsink, nullptr);
        }
        ClassCopyFaultArm arm(step);
        try {
            switch (mode) {
                case 0:
                case 3: {
                    QoreClassList copy(released ? *released : list, po, nullptr);
                    classes = count(copy);
                    break;
                }
                case 1:
                    target.mergeUserPublic(list, nullptr);
                    classes = count(target);
                    break;
                case 2:
                    target.importSystemClasses(list, nullptr, xsink);
                    classes = count(target);
                    break;
            }
        } catch (std::bad_alloc&) {
            fault = true;
        }
        points = class_copy_fault_count;
    }
    if (*xsink) {
        return nullptr;
    }
    std::string after = state();
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("fault", fault, xsink);
    rv->setKeyValue("points", points, xsink);
    if (!fault) {
        rv->setKeyValue("classes", classes, xsink);
    }
    rv->setKeyValue("state_before", new QoreStringNode(before), xsink);
    rv->setKeyValue("state_after", new QoreStringNode(after), xsink);
    return rv.release();
}

//! makes import copies of \a count classes in a namespace of their own and resolves them as the copy of a whole
//! namespace does (QoreClassList::resolveCopy()) (qore#7704); debug builds only, for tests (see dlsym())
/** @param classes the classes to copy; the base classes of each must be among them
    @param count the number of classes
    @param check if not nullptr, called for each class and its copy after the copies are resolved
    @param arg passed to \a check
    @param xsink for the exceptions of the resolution

    @return 0 if the copies were resolved, -1 if an exception was raised; the copies are destroyed before this
    returns
*/
extern "C" DLLEXPORT int qore_dbg_copy_and_resolve_classes(const QoreClass* const* classes, size_t count,
        void (*check)(const QoreClass* orig, const QoreClass* copy, void* arg), void* arg, ExceptionSink* xsink) {
    // the namespace destroys the copies
    std::unique_ptr<QoreNamespace> ns(new QoreNamespace("AncestryCopy"));
    qore_ns_private* nsp = qore_ns_private::get(*ns);
    {
        std::set<std::string> names;
        for (size_t i = 0; i < count; ++i) {
            if (!names.insert(classes[i]->getName()).second) {
                xsink->raiseException("CLASS-COPY-ERROR", "class '%s' given twice", classes[i]->getName());
                return -1;
            }
        }
    }
    std::vector<std::pair<const QoreClass*, const QoreClass*>> copies;
    copies.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        QoreClass* nc = qore_class_private::makeImportClass(*classes[i], nullptr, nullptr, false, nullptr, nsp,
            CSP_UNCHANGED);
        nsp->classList.add(nc);
        copies.emplace_back(classes[i], nc);
    }
    if (nsp->classList.resolveCopy(xsink)) {
        return -1;
    }
    if (check) {
        for (auto& i : copies) {
            check(i.first, i.second, arg);
        }
    }
    return 0;
}
#endif

std::unique_lock<std::mutex> qore_class_private::lockAncestry() {
    return std::unique_lock<std::mutex>(ancestry_registry().lck);
}

std::unique_lock<std::mutex> qore_class_private::lockAncestryIfLinked(const qore_class_private& qc) {
    if (qc.ancestry_linked.load(std::memory_order_acquire)) {
        return lockAncestry();
    }
    return std::unique_lock<std::mutex>();
}

bool qore_class_private::rescanNeedsAncestryLock() {
    // any registered link: the rescan recurses through the lists of the classes that it reaches, which can be out of
    // date (when they are rescanned), so the registered classes that it can reach are not known before it runs
    return ancestry_registry().link_count.load(std::memory_order_acquire) > 0;
}

#ifdef DEBUG
void qore_class_private::assertNoAncestryLinks() {
    AncestryRegistry& r = ancestry_registry();
    std::lock_guard<std::mutex> al(r.lck);
    for (auto& i : r.children) {
        printd(0, "qore_class_private::assertNoAncestryLinks() '%s' has %d registered subclass(es)\n",
            i.first->name.c_str(), (int)i.second.size());
    }
    assert(r.children.empty());
    assert(r.parents.empty());
}

bool qore_class_private::isAncestryLinked(const qore_class_private& child, const qore_class_private& parent) {
    AncestryRegistry& r = ancestry_registry();
    std::lock_guard<std::mutex> al(r.lck);
    auto i = r.parents.find(const_cast<qore_class_private*>(&child));
    if (i == r.parents.end()) {
        return false;
    }
    bool rv = std::find(i->second.begin(), i->second.end(), &parent) != i->second.end();
    // the links are kept on both sides
    auto ci = r.children.find(const_cast<qore_class_private*>(&parent));
    assert(!rv || (ci != r.children.end() && std::any_of(ci->second.begin(), ci->second.end(),
        [&child](const AncestryLink& l) { return l.cls == &child; })));
    (void)ci;
    return rv;
}
#endif

int qore_class_private::rebuildAncestors(std::vector<QoreClass*>& released) {
    if (!scl) {
        return 0;
    }
    // the list as a build from scratch builds it: for each base class in its order, the ancestors of the base class,
    // then the base class (see linkBaseClass())
    BCSMList tmp;
    // the references taken by the new list are released by the caller, without the lock of the registry, if the new
    // list is not published, also on an exception (BCSMList::replace() makes its allocations first: if it fails, the
    // list is left as it is, and its destructor releases the references here as a last resort: none of them is the
    // last reference, as each class of the new list is also referenced by the unchanged current list of this class or
    // by the list of a parent class, which are only replaced with the same lock held)
    auto discard = [&tmp, &released]() {
        BCSMList empty;
        tmp.replace(empty, released);
    };
    AncestryErrorCapture cap;
    try {
        for (BCNode* n : *scl) {
            if (!n->sclass) {
                continue;
            }
            if (n->parent_only) {
                if (tmp.add(cls, n->sclass, false, &cap)) {
                    discard();
                    return -1;
                }
                continue;
            }
            qore_class_private* p = n->sclass->priv;
            if ((p->scl && p->scl->valid
                    && p->scl->addBaseClassesToSubclassIntern(n->sclass, cls, n->is_virtual, &tmp, &cap))
                    || tmp.add(cls, n->sclass, n->is_virtual, &cap)) {
                discard();
                return -1;
            }
        }
        scl->sml.replace(tmp, released);
        // the new list can keep another class for the ID of the class of a node than the replaced one, whose
        // references are released by the caller afterwards (qore#8504); does not throw
        for (BCNode* n : *scl) {
            n->holdUnreferencedClass(cls);
            // the node of a builtin class names a class of its list (linkBaseClass()): the rebuild adds the classes
            // in the order of the nodes, and so keeps the class of each ID that the replaced list kept
            assert(!sys || !n->sclass || referencesAncestor(*n->sclass->priv));
        }
    } catch (...) {
        try {
            discard();
        } catch (...) {
            // the references are released by the destructor of the new list
        }
        throw;
    }
    return 0;
}

int qore_class_private::linkBaseClass(QoreClass* qc, bool virt, AncestryLinkMode mode, BCNode* node) {
    std::unique_ptr<BCNode> node_holder(node);
    // no base class may be added to a builtin class once its base classes are all added: it can be in use, and the
    // ancestries of its subclasses are final (qore#7614; see QoreClass::initializeBuiltin())
    assert(!node || !ancestry_opened || !ancestry_closed.load(std::memory_order_relaxed));
    if (node && mode == AncestryLinkMode::ParentOnly) {
        node->parent_only = true;
    }
    qore_class_private* parent = qc->priv;
    // the class and its subclasses resolved by QoreClass::runtimeResolveAbstractMethods() are resolved again by its
    // next call for them (qore#7993): the generation is incremented when the function returns, also with an
    // exception, after the base class is in the lists, so that a resolution that sees the new generation sees the
    // new base class too
    struct GenerationBump {
        qore_class_private& qc;
        ~GenerationBump() {
            qc.bumpAbstractGeneration();
        }
    } gen_bump{*this};
    // the registry is locked if the class is registered with a parent class (its list of ancestors can then be
    // changed by another thread), if it will be registered with this one, or if the class is not closed (another
    // thread completing the ancestry of a parent class can walk the base classes of the class while they are added);
    // otherwise the class's lists are only changed by this thread, and the parent class's lists do not change any more
    std::unique_lock<std::mutex> al;
    bool reg = mode != AncestryLinkMode::ParentOnly && parent != this
        && !parent->ancestry_final.load(std::memory_order_acquire);
    if (reg || ancestry_linked.load(std::memory_order_acquire)
            || (node && !ancestry_closed.load(std::memory_order_acquire))) {
        al = lockAncestry();
        reg = mode != AncestryLinkMode::ParentOnly && parent != this
            && !parent->ancestry_final.load(std::memory_order_relaxed);
    }
    // with the lock held, errors are reported after it is released
    AncestryErrorCapture cap;
    AncestryErrorCapture* capp = al.owns_lock() ? &cap : nullptr;
    if (node) {
        if (!scl) {
            scl = new BCList;
        }
        // the node is added once the base class is, without an allocation that could fail then
        scl->reserve(scl->size() + 1);
    }
    assert(scl);

    // the class is registered with the parent class before the base class is added, so that the registration cannot
    // fail after the base class is added; the registration is removed again if the class does not reference the parent
    // class afterwards (qore#8504): the subclass is dropped from the registry when it is released (qore#8487), and only
    // its reference keeps the parent class until then
    AncestryRegistry* r = nullptr;
    bool was_final = ancestry_final.load(std::memory_order_relaxed);
    if (reg && ancestry_registry().link(parent, this, virt)) {
        r = &ancestry_registry();
    }
    int rc = 0;
    try {
        switch (mode) {
            case AncestryLinkMode::Builtin:
                // a base class that has this class among its ancestors (a circular hierarchy) is refused with a
                // parse error, as it is for a user class (BCNode::initializeHierarchy()) (qore#8504)
                if (parent->scl && parent->scl->valid
                        && parent->scl->addBaseClassesToSubclassIntern(qc, cls, virt, nullptr, capp)) {
                    rc = -1;
                } else {
                    rc = scl->sml.add(cls, qc, virt, capp);
                }
                break;

            case AncestryLinkMode::ParentOnly:
                rc = scl->sml.add(cls, qc, false, capp);
                break;

            case AncestryLinkMode::Parse:
                if (parent->scl && parent->scl->addBaseClassesToSubclassIntern(qc, cls, virt, nullptr, capp)) {
                    rc = -1;
                } else {
                    rc = scl->sml.add(cls, qc, virt, capp);
                }
                break;
        }
    } catch (...) {
        if (r) {
            r->unlink(parent, this, was_final);
        }
        throw;
    }
    // the list keeps one class for each class ID: an import copy and the class that it is a copy of have one ID, and
    // the list has the parent class only if it has no class with the ID yet
    bool refs = !rc && (r || node) && referencesAncestor(*parent);
    if (r && !refs) {
        r->unlink(parent, this, was_final);
    }
    // the node of a base class that is refused is not added; the node of a base class that the list does not have
    // (deduplicated by its class ID) does not reference its class, which the list does not keep:
    // - the node of a builtin class names the class that the list has with the ID instead: the members, the abstract
    //   methods and the registry of data of a builtin class are taken from the classes of its nodes
    //   (BCNode::initializeMembers(), mergeAbstract(), finalizeBuiltinData()), which must be those of its list
    // - the node of a user class (the AOT loader adds the base classes of user classes here) keeps naming its class
    //   and references it, as the node of a parsed class does (BCNode::holdUnreferencedClass()): the signature of a
    //   class is made from the names of the classes of its nodes (do_sig()), and the AOT loader has it made again for
    //   each class with base classes (has_sig_changes), so a node repointed to the copy (or to the class) of another
    //   name would give the loaded class another signature than the same class has when parsed, and the classes would
    //   not be compatible across Programs; the batch order of the AOT loader (getBatchClassOrder()) and
    //   rebuildBaseClassSmlOf() read the classes of the nodes too
    // does not throw
    if (node && !rc) {
        if (!refs && sys) {
            const QoreClass* held = scl->sml.getClass(parent->classID);
            assert(held);
            node->setClassPointer(const_cast<QoreClass*>(held));
        }
        scl->push_back(node);
        node_holder.release();
        if (!refs && !sys) {
            node->holdUnreferencedClass(cls);
        }
    }
    if (al.owns_lock()) {
        al.unlock();
        cap.report();
    }
    return rc;
}

bool qore_class_private::referencesAncestor(const qore_class_private& p) const {
    if (!scl) {
        return false;
    }
    // the list has one entry for each class ID; it is searched from its end, where a base class is, after its own
    // ancestors, so that the check of a class of a deep hierarchy does not take time that grows with its depth
    // (issue #6106); it is scanned, not looked up in the index of the list by ID (BCSMList::useIndex()), which is not
    // safe for the readers that hold no lock (BCNode::initialize()); the scan finds the only entry of the ID
    BCSMList::View v = scl->sml.view();
    for (auto i = v.rbegin(), e = v.rend(); i != e; ++i) {
        if (i->first->getID() == p.classID) {
            return i->first->priv == &p;
        }
    }
    return false;
}

void qore_class_private::closeBuiltinAncestry() {
    // the class can be in use from now on: its list of ancestors keeps a replaced block (BCSMList::setShared())
    if (scl) {
        scl->sml.setShared();
    }
    // only the thread that builds the class closes it; a class that is closed but not final is completed here again
    // if it has no parent class whose ancestry is not final (after a completion that failed with an exception; see
    // AncestryRegistry::complete())
    if (ancestry_final.load(std::memory_order_acquire)) {
        return;
    }
    ReleasedAncestorRefs released;
    std::unique_lock<std::mutex> al = lockAncestry();
    if (ancestry_final.load(std::memory_order_relaxed)) {
        return;
    }
    ancestry_closed.store(true, std::memory_order_release);
    if (!ancestry_linked.load(std::memory_order_relaxed)) {
        ancestry_registry().complete(this, released.v);
    }
}

void qore_class_private::dropAncestryLinks() {
    if (!ancestry_linked.load(std::memory_order_acquire) && !ancestry_parent.load(std::memory_order_acquire)) {
        return;
    }
    AncestryRegistry& r = ancestry_registry();
    std::lock_guard<std::mutex> al(r.lck);
    // the class has no registered subclass (qore#8487): a registered subclass references every ancestor through its
    // list of ancestors (BCSMList::append()), so the private data of a parent class is never released while one is
    // registered (the class is dropped when it is released for the last time, or retired, or when its class object is
    // deleted), and a builtin class must never be deleted directly while it is referenced: its subclasses would keep
    // pointers to the deleted class object.  A subclass left registered with a parent class that is never complete
    // keeps the ancestors that it has (see QoreClass::initializeBuiltin()).  The subclasses are only unlinked here,
    // in case the rule is broken in a release build, without being completed (they cannot be: their hierarchy leads
    // through the class)
    assert(r.children.find(this) == r.children.end());
    auto i = r.children.find(this);
    if (i != r.children.end()) {
        std::vector<AncestryLink> cl = std::move(i->second);
        r.children.erase(i);
        for (const AncestryLink& l : cl) {
            r.unlinkParent(l.cls, this);
        }
    }
    ancestry_parent.store(false, std::memory_order_release);
    r.unlinkFromParents(this);
}

void qore_class_private::relinkCopiedAncestry(const qore_class_private& old) {
    ReleasedAncestorRefs released;
    {
        AncestryRegistry& r = ancestry_registry();
        std::lock_guard<std::mutex> al(r.lck);
        bool closed = old.ancestry_closed.load(std::memory_order_relaxed);
        ancestry_opened = old.ancestry_opened;
        ancestry_closed.store(closed, std::memory_order_relaxed);
        ancestry_final.store(false, std::memory_order_relaxed);
        // the list of the copy is built again from the same parent classes as the copied class: the ancestors of an
        // imported class are those of the source Program, also those that the parent classes got after the copied list
        // was made
        if (rebuildAncestors(released.v)) {
            printd(0, "qore_class_private::relinkCopiedAncestry() '%s': the hierarchy of the class is invalid; the "
                "copy keeps the ancestors that it had\n", name.c_str());
        }
        bool linked = false;
        if (scl) {
            // the registration is undone if it fails part of the way: the constructor of the copy then fails, and the
            // registry must not refer to it
            try {
                for (BCNode* n : *scl) {
                    if (!n->sclass) {
                        continue;
                    }
                    qore_class_private* p = n->sclass->priv;
                    // only a parent class that the copy references (qore#8504): the node of a user class can name a
                    // class whose ID the list has with another class
                    if (p != this && !p->ancestry_final.load(std::memory_order_relaxed) && referencesAncestor(*p)) {
                        r.link(p, this, n->is_virtual);
                        linked = true;
                        QORE_CLASS_COPY_FAULT_POINT();
                    }
                }
            } catch (...) {
                r.unlinkFromParents(this);
                throw;
            }
        }
        if (!linked && closed) {
            ancestry_final.store(true, std::memory_order_release);
        }
    }
}

namespace {
//! The registry of the data of the classes whose parent classes' data are not final (qore#7701)
/** A builtin class registered (finalizeBuiltin()) while one of its parent classes is not complete (it still gets base
    classes, methods or members: its data are not final) takes the members that the parent class has then; it is registered here with the parent class, and when the data of the parent class are final (it is
    registered itself and the data of all its parent classes are final), the data of the subclass are completed
    (qore_class_private::completeBuiltinData()) if it has no other such parent class, and so on for the subclasses
    whose data are then final.

    The lock is held while the links are changed and while the data of the subclasses are completed, which serializes
    the completions; it is taken before the lock of the registry of ancestries (which is a leaf lock) when both are
    held.  Under it, the completion builds the members of a subclass from those of its parent classes: it runs no
    module or Qore code and releases no class.  The registry is never destroyed: classes can be
    destroyed after static destructors run.
*/
struct DataRegistry {
    std::mutex lck;
    //! the registered subclasses of each parent class
    std::unordered_map<qore_class_private*, std::vector<qore_class_private*>> children;
    //! the parent classes whose data are not final, of each registered subclass
    std::unordered_map<qore_class_private*, std::vector<qore_class_private*>> parents;
    //! the number of registered links; for tests
    std::atomic<size_t> link_count{0};

    //! registers \a child as a subclass of \a parent; the lock is held; strong exception guarantee
    void link(qore_class_private* parent, qore_class_private* child) {
        assert(parent != child);
        std::vector<qore_class_private*>& pl = parents[child];
        if (std::find(pl.begin(), pl.end(), parent) != pl.end()) {
            return;
        }
        // the room is made first, so that the links are added on both sides or not at all; an entry left empty is
        // removed
        try {
            pl.reserve(pl.size() + 1);
            std::vector<qore_class_private*>& cl = children[parent];
            cl.reserve(cl.size() + 1);
            pl.push_back(parent);
            cl.push_back(child);
        } catch (...) {
            if (pl.empty()) {
                parents.erase(child);
            }
            auto ci = children.find(parent);
            if (ci != children.end() && ci->second.empty()) {
                children.erase(ci);
            }
            throw;
        }
        link_count.fetch_add(1, std::memory_order_release);
        parent->data_parent.store(true, std::memory_order_release);
        child->data_linked.store(true, std::memory_order_release);
        child->setDataFinal(false);
        // a module can add a member with accessors to the class meanwhile: only the finality is checked here
#ifdef DEBUG
        assert(child->dbgCheckAccessorState(false).empty());
#endif
    }

    //! removes \a parent from the parent classes of \a child; returns true if \a child has none left; the lock is held
    bool unlinkParent(qore_class_private* child, qore_class_private* parent) noexcept {
        auto i = parents.find(child);
        if (i == parents.end()) {
            return false;
        }
        std::vector<qore_class_private*>& pl = i->second;
        auto pi = std::find(pl.begin(), pl.end(), parent);
        if (pi != pl.end()) {
            pl.erase(pi);
            link_count.fetch_sub(1, std::memory_order_release);
        }
        if (!pl.empty()) {
            return false;
        }
        parents.erase(i);
        child->data_linked.store(false, std::memory_order_release);
        return true;
    }

    //! removes \a child from the subclasses of \a parent; the lock is held
    void unlinkChild(qore_class_private* parent, qore_class_private* child) noexcept {
        auto i = children.find(parent);
        if (i == children.end()) {
            return;
        }
        std::vector<qore_class_private*>& cl = i->second;
        cl.erase(std::remove(cl.begin(), cl.end(), child), cl.end());
        if (cl.empty()) {
            children.erase(i);
            parent->data_parent.store(false, std::memory_order_release);
        }
    }

    //! removes \a child from the registry as a subclass of all its parent classes; the lock is held
    void unlinkFromParents(qore_class_private* child) noexcept {
        auto pi = parents.find(child);
        if (pi != parents.end()) {
            std::vector<qore_class_private*> pl = std::move(pi->second);
            parents.erase(pi);
            link_count.fetch_sub(pl.size(), std::memory_order_release);
            for (qore_class_private* p : pl) {
                unlinkChild(p, child);
            }
        }
        child->data_linked.store(false, std::memory_order_release);
    }

    //! makes the data of \a p final, and completes those of its registered subclasses that are then final in turn;
    //! the lock is held
    /** A worklist, not a recursion: a chain of subclasses can be long.  The data of a class are marked final before
        its subclasses are completed: a subclass registered afterwards takes its complete data.

        Basic exception guarantee: an exception (std::bad_alloc) leaves the registry consistent: the subclass whose
        completion failed stays registered with the class, with the data that it had (the members of a class are
        replaced as a whole, see QoreMemberMap::publishGeneration()), and is never completed; the subclasses of
        the worklist not processed yet keep their registered subclasses.
    */
    void complete(qore_class_private* p) {
        std::vector<qore_class_private*> work;
        work.push_back(p);
        while (!work.empty()) {
            qore_class_private* x = work.back();
            work.pop_back();
            assert(!x->data_linked.load(std::memory_order_relaxed));
            x->setDataFinal(true);
#ifdef DEBUG
            assert(x->dbgCheckAccessorState(false).empty());
#endif
            auto i = children.find(x);
            if (i == children.end()) {
                continue;
            }
            // the links to the subclasses are dropped below: whether a published subclass reaches the methods of the
            // class and of its ancestors (also those that the class got after the subclass was published) is kept,
            // for their later resolutions (qore_class_private::methodsShared()); the walk can fail (std::bad_alloc)
            // before the flags are set, which leaves the subclasses registered.  It is made once for each class with
            // registered subclasses, when its data are complete: a chain of n open classes costs O(n^2) once (the
            // marking of the ancestors stops at the classes marked already)
            if (x->methodsShared()) {
                x->setSubclassShared();
                x->markAncestorsShared();
            }
            std::vector<qore_class_private*>& cl = i->second;
            while (!cl.empty()) {
                qore_class_private* c = cl.back();
                work.reserve(work.size() + 1);
                auto pi = parents.find(c);
                assert(pi != parents.end());
                // the data of a subclass are completed once all its parent classes are complete
                if (pi->second.size() == 1) {
                    assert(pi->second[0] == x);
                    c->completeBuiltinData();
                }
                cl.pop_back();
                if (unlinkParent(c, x)) {
                    work.push_back(c);
                }
            }
            children.erase(i);
            x->data_parent.store(false, std::memory_order_release);
        }
    }
};

DataRegistry& data_registry() {
    static DataRegistry* r = new DataRegistry;
    return *r;
}

//! a child of fork() gets the lock of the registry free: it is taken when a class is published or completed, and
//! its holders take the lock of the member additions (QFLR_CLASS_MEMBER_ADD) and leaf locks (qore#7702); never
//! destroyed, like the registry whose lock it handles (qore#8458)
static QoreNeverDestroyed<QoreForkStdMutex> data_registry_fork_handler(data_registry().lck,
    QFLR_CLASS_DATA_REGISTRY, "class_data_registry");

//! the number of the locks of the registry of the data that the thread holds (0 or 1; qore#7702): a reader of the
//! abstract methods of a class whose data are not final (qore_class_private::AbstractReadGuard) does not take the
//! lock again in a thread that holds it (a completion, a resolution)
thread_local unsigned data_registry_held = 0;

//! records that the thread holds the lock of the registry of the data while it exists; made once the lock is taken
class DataRegistryHeldMark {
public:
    DataRegistryHeldMark() {
        assert(!data_registry_held);
        ++data_registry_held;
    }

    ~DataRegistryHeldMark() {
        assert(data_registry_held == 1);
        --data_registry_held;
    }

    DataRegistryHeldMark(const DataRegistryHeldMark&) = delete;
    DataRegistryHeldMark& operator=(const DataRegistryHeldMark&) = delete;
};

//! holds the lock of the registry of the data while it exists, and records it for the thread
class DataRegistryLock {
public:
    explicit DataRegistryLock(DataRegistry& r) : l(r.lck) {
    }

    DataRegistryLock(const DataRegistryLock&) = delete;
    DataRegistryLock& operator=(const DataRegistryLock&) = delete;

private:
    std::lock_guard<std::mutex> l;
    //! made after the lock is taken, destroyed before it is released
    DataRegistryHeldMark held;
};

#ifdef DEBUG
//! true while the thread completes the data of classes, with the lock of the registry of the data held: no class may
//! be destroyed then, as its destruction takes that lock
thread_local bool data_completion_active = false;

//! a test hook called by qore_class_private::completeBuiltinData() after the members of a class are published, with
//! the lock of the registry of the data held (qore#7701); see qore_dbg_set_member_publish_hook()
std::atomic<void (*)(const QoreClass*)> member_publish_hook{nullptr};

//! a test hook of the completion of the abstract methods of a published class (qore#7702), called with the class and a
//! phase: 0 when the copy of its map is complete and 1 when it has replaced the map (both with the lock of the
//! registry of the data held, before the data of the class are final), 2 when a reader of the map of a class whose
//! data are not final is about to take the lock (with no lock of the registry held), 3 when a thread that marks the
//! class reachable is about to wait for the lock (qore_class_private::markReachable(), with no lock of the registry
//! held); see qore_dbg_set_abstract_complete_hook()
std::atomic<void (*)(const QoreClass*, int)> abstract_complete_hook{nullptr};

//! the number of the abstract variants that a staged resolution found implemented by a parent class but not reached
//! by a call of the class (qore#7702, case 4)
std::atomic<int64> abstract_staged_unreached{0};

//! the number of the staged resolutions of a published class whose data are final that resolved variants and left
//! its map unchanged (qore#7702)
std::atomic<int64> abstract_staged_refused{0};

void qore_class_abstract_complete_test_hook(const QoreClass* qc, int phase) {
    if (void (*hook)(const QoreClass*, int) = abstract_complete_hook.load(std::memory_order_acquire)) {
        hook(qc, phase);
    }
}

//! a test hook called by qore_class_private::runtimeGetContextStorageMembers() after the list is built and before it
//! is cached (qore#7701); see qore_dbg_set_context_storage_hook()
std::atomic<void (*)(const QoreClass*)> context_storage_hook{nullptr};

//! a test hook called by the import copy constructor before it reads the state of the class copied (qore#7701); see
//! qore_dbg_set_class_copy_hook()
std::atomic<void (*)(const QoreClass*, int)> class_copy_hook{nullptr};

//! a test hook called by the public readers of the namespace of a class after they have read it and before they use
//! it (qore#8155); see qore_dbg_set_class_ns_hook()
std::atomic<void (*)(const QoreClass*, int)> class_ns_hook{nullptr};
#endif

//! adds a member and its name, copied, to a map, which frees them when it is destroyed; they are freed here if they
//! are not added
void add_owned_member(QoreMemberMap& map, const char* name, QoreMemberInfo* info) {
    std::unique_ptr<QoreMemberInfo> holder(info);
    char* n = strdup(name);
    if (!n) {
        throw std::bad_alloc();
    }
    try {
        map.addNoCheck(n, info);
    } catch (...) {
        // a member map whose index fails to be updated keeps the entry, which it owns then
        const QoreMemberMap::member_list_t& l = map.getList();
        if (l.empty() || l.back().first != n) {
            free(n);
        } else {
            holder.release();
        }
        throw;
    }
    holder.release();
}
}

#ifdef DEBUG
//! sets the test hook called after the members of a class whose data are completed are published (qore#7701); debug
//! builds only, looked up by test modules with dlsym()
/** The hook is called with the lock of the registry of the data held: it must not register, complete nor destroy
    classes, but it can wait for other threads that read the members of classes and create objects
*/
extern "C" DLLEXPORT void qore_dbg_set_member_publish_hook(void (*hook)(const QoreClass*)) {
    member_publish_hook.store(hook, std::memory_order_release);
}

//! sets the test hook of the completion of the abstract methods of a published class (qore#7702); debug builds only,
//! looked up by test modules with dlsym()
/** In phases 0 and 1 the hook is called with the lock of the registry of the data held: it must not register,
    complete, copy nor destroy classes, nor resolve abstract methods, nor read the abstract methods of a class whose
    data are not final, but it can wait for other threads that read them (which call it in phase 2, with no lock of
    the registry held, before they wait for the lock) or that mark a class reachable (phase 3, likewise)
*/
extern "C" DLLEXPORT void qore_dbg_set_abstract_complete_hook(void (*hook)(const QoreClass*, int)) {
    abstract_complete_hook.store(hook, std::memory_order_release);
}

//! returns the counters of the staged resolutions of the abstract methods of published classes (qore#7702): the number
//! of the variants implemented by a parent class that a call of the class does not reach, and the number of the
//! resolutions of a class whose data are final that left its map unchanged; debug builds only, for tests (see dlsym())
extern "C" DLLEXPORT void qore_dbg_abstract_staged_counters(int64* unreached, int64* refused) {
    *unreached = abstract_staged_unreached.load(std::memory_order_relaxed);
    *refused = abstract_staged_refused.load(std::memory_order_relaxed);
}

//! returns the number of the entries of the inheritance list of the method \a mname of \a qc (the method itself
//! included), or -1 if the class has no such method (qore#7702); debug builds only, for tests (see dlsym())
extern "C" DLLEXPORT int64 qore_dbg_method_ancestor_count(const QoreClass* qc, const char* mname) {
    const QoreMethod* m = qore_class_private::get(*qc)->findLocalCommittedMethod(mname);
    if (!m) {
        return -1;
    }
    return static_cast<int64>(qore_method_private::get(*m)->getFunction()->ancestorCount());
}

//! sets the test hook called by the lookup of the members that a class context has a storage of in an object of a
//! class, after the list is built and before it is cached (qore#7701); debug builds only, looked up by test modules
//! with dlsym()
extern "C" DLLEXPORT void qore_dbg_set_context_storage_hook(void (*hook)(const QoreClass*)) {
    context_storage_hook.store(hook, std::memory_order_release);
}

//! returns the number of the members that the class context \a ctx has a storage of in an object of \a qc, as the
//! iteration of the members of an object finds them (qore#7701); debug builds only, for tests (see dlsym())
extern "C" DLLEXPORT int64 qore_dbg_class_context_storage_count(const QoreClass* qc, const QoreClass* ctx) {
    qore_class_private::context_storage_list_t tmp;
    return static_cast<int64>(qore_class_private::get(*qc)->runtimeGetContextStorageMembers(
        qore_class_private::get(*ctx), tmp).size());
}

DLLLOCAL void qore_class_copy_test_hook(const QoreClass* old, int point) {
    if (void (*hook)(const QoreClass*, int) = class_copy_hook.load(std::memory_order_acquire)) {
        hook(old, point);
    }
}

//! sets the test hook called by the import copy constructor of a class with the class copied and the point reached
//! (qore#7701): 1 after the initializer list (which copies some of the state of the class), 2 after the list of
//! ancestors is copied; debug builds only, looked up by test modules with dlsym()
/** The hook is called with the parse lock of the Program of the class copied held, and with no lock of the
    registries of classes: it can wait for another thread that completes the class (registering its parent class in a
    namespace of no Program)
*/
extern "C" DLLEXPORT void qore_dbg_set_class_copy_hook(void (*hook)(const QoreClass*, int)) {
    class_copy_hook.store(hook, std::memory_order_release);
}

DLLLOCAL void qore_class_ns_test_hook(const QoreClass* cls, int point) {
    if (void (*hook)(const QoreClass*, int) = class_ns_hook.load(std::memory_order_acquire)) {
        hook(cls, point);
    }
}

//! sets the test hook called by the public readers of the namespace of a class after they have read it and before
//! they use it (qore#8155): 1 in QoreClass::getProgram(), 2 in QoreClass::getNamespace(), 3 in
//! QoreClass::getNamespacePath(), all three with the class read; 4 when a reader in a thread outside the Program that
//! owns the namespace has taken the read lock of its root namespace's runtime namespace
//! (qore_class_private::enterNamespace()), 7 before it takes it, and 5 in a call of a method of the class by name
//! (qore_class_private::getMethodForEval()) after the deleted owner is tested and before the namespace is read again,
//! all with the class that declared it (qore_class_private::cls); debug builds only, looked up by test modules with
//! dlsym()
/** The hook is called with no lock held: it can wait for another thread that destroys the namespace that declared the
    class
*/
extern "C" DLLEXPORT void qore_dbg_set_class_ns_hook(void (*hook)(const QoreClass*, int)) {
    class_ns_hook.store(hook, std::memory_order_release);
}

namespace {
//! a test hook called by the root namespace of a Program before it is destroyed (qore#8155); see
//! qore_dbg_set_root_ns_hook()
std::atomic<void (*)(const QoreProgram*, int)> root_ns_hook{nullptr};
}

namespace {
//! a test hook called by the readers of the path of a hashdecl or an enum (qore#8592); see
//! qore_dbg_set_decl_path_hook()
std::atomic<void (*)(const char*, int)> decl_path_hook{nullptr};
}

DLLLOCAL void qore_decl_path_test_hook(const char* name, int point) {
    if (void (*hook)(const char*, int) = decl_path_hook.load(std::memory_order_acquire)) {
        hook(name, point);
    }
}

DLLLOCAL void qore_decl_ns_clear_lock(std::mutex& m, const char* name) {
    if (!m.try_lock()) {
        // another thread holds the lock: reported before the wait (qore#8591)
        qore_decl_path_test_hook(name, 19);
        m.lock();
    }
}

//! sets the test hook called by the readers of the path of a hashdecl or an enum after they have read its namespace
//! and before they use it (qore#8592): 9 in TypedHashDecl::getNamespacePath(), 10 in QoreEnumDecl::getNamespacePath(),
//! 11 when a new instance of a generic hashdecl added at run time reads the root of the generic's namespace,
//! with the name of the declaration, 12 before qore_program_find_namespace() walks the namespace of a class,
//! hashdecl or enum reached in a Program, with the name of the namespace, and 13 in TypedHashDecl::getProgram() and
//! getProgramDepRef() after they have read the Program that owns the namespace of the hashdecl, with the name of the
//! hashdecl, and 14 when a new instance of a generic hashdecl added at run time has entered the generic's namespace
//! (QoreNamespaceEntry::enterDeclNamespace()) and reads its root next, with the name of the declaration (qore#8591),
//! 15 in QoreNamespaceEntry::enterDeclNamespace() after it has referenced the runtime namespace lock of the root of
//! the namespace of a hashdecl or an enum of another Program and before it takes its read lock, 16 once it holds the
//! read lock, with the name of the declaration, 17 in HashDeclList::resolveExternalParentHashDecls() before it
//! reads the namespace of the parent of a hashdecl and 18 once it has read it, before it reads its root, with the name
//! of the hashdecl, and 19 when the root namespace of a Program that clears the namespace of a class, hashdecl or enum
//! before it destroys its namespace tree finds the lock of the declaration held by another thread, before it waits
//! for it (qore_decl_ns_clear_lock()), with the name of the declaration (qore#8591); debug builds only
/** At points 9 to 11 and 13 the hook is called with no lock held: it can wait for another thread that destroys the
    namespace (at 13 the Program is retained if it was read by getProgramDepRef(), and not if by getProgram()).
    At point 14 the thread holds the read lock of the runtime namespace of the root namespace of the generic's
    namespace if a Program owns it and the thread is not in that Program: the lock keeps a thread that deletes the
    Program from destroying the namespace, as at point 12.
    Point 12 is reached for every caller of qore_program_find_namespace(), including the reflection GlobalVar and
    Constant classes; for a namespace of a class, hashdecl or enum (qore_program_find_decl_namespace()),
    the hook is called with the read lock of the runtime namespace of the namespace's root namespace held if the
    namespace is attached to a root namespace, unless the thread holds its write lock; the lock keeps a thread that
    deletes the Program that owns it from destroying it (the hook can therefore not wait for that thread to finish).
    At point 15 the thread holds a reference to the runtime namespace lock and no lock: it can wait for a thread that
    deletes the Program that owns the namespace.  At point 16 it holds the read lock of the runtime namespace of that
    Program, which keeps the deleting thread from destroying the namespace: the hook must not wait for that thread.
    At point 17 the thread holds the parse context and the runtime namespace write lock of the Program that it
    imports into, and no lock of the Program of the parent: it can wait for a thread that deletes that Program.
    At point 18 it holds the lock of the namespace of the parent as well, which the root namespace of the Program of
    the parent takes to clear it before the tree is destroyed: the hook can wait until that thread reaches point 19.
    At point 19 the thread holds no lock of the declaration (it waits for it next); it destroys a Program, so the hook
    must not wait for a thread that holds the lock.
*/
extern "C" DLLLOCAL void qore_dbg_set_decl_path_hook(void (*hook)(const char*, int)) {
    decl_path_hook.store(hook, std::memory_order_release);
}

DLLLOCAL void qore_root_ns_test_hook(const QoreProgram* pgm, int point) {
    if (void (*hook)(const QoreProgram*, int) = root_ns_hook.load(std::memory_order_acquire)) {
        hook(pgm, point);
    }
}

DLLLOCAL void qore_root_ns_reader_test_hook(const QoreProgram* pgm, QoreRWLock& rwl) {
    if (void (*hook)(const QoreProgram*, int) = root_ns_hook.load(std::memory_order_acquire)) {
        // the write lock is free unless a reader holds the read lock (the root namespace is destroyed by the one
        // thread that holds no lock of it)
        if (!rwl.trywrlock()) {
            rwl.unlock();
            return;
        }
        hook(pgm, 9);
    }
}

//! sets the test hook called by the root namespace of a Program before it is destroyed, when it waits for the readers
//! of the namespaces of its classes in other threads (qore#8155): 10 before it clears the namespaces of the
//! declarations of its tree (qore#8591), 9 if a reader holds the read lock of its runtime namespace, which it waits for
//! (qore#8591), then 6 before it takes the write lock of its runtime namespace, 8 once it has it; debug builds only,
//! looked up by test modules with dlsym()
/** The hook is called with no lock held at 10, 9 and 6, and with the write lock at 8: it must not take the read lock
    then
*/
extern "C" DLLEXPORT void qore_dbg_set_root_ns_hook(void (*hook)(const QoreProgram*, int)) {
    root_ns_hook.store(hook, std::memory_order_release);
}

//! returns the number of links of the registry of the data of classes (qore#7701); debug builds only, for tests
//! (see dlsym())
extern "C" DLLEXPORT int64 qore_dbg_data_link_count() {
    return static_cast<int64>(qore_class_private::dataLinkCount());
}

//! returns the result of the check of the index of the member map of \a qc (QoreMemberMap::dbgCheckIndex()): an
//! empty string if the index and the flags of the map agree with its members, and a map whose members were built
//! again has an index whatever their number (qore#7701); debug builds only, for tests (see dlsym())
extern "C" DLLEXPORT QoreStringNode* qore_dbg_class_member_index_error(const QoreClass* qc) {
    return new QoreStringNode(qore_class_private::get(*qc)->members.dbgCheckIndex());
}

//! returns the state of the member map of \a qc as a hash: \c generations (the number of generations of members
//! built again, QoreMemberMap::dbgGenerations()), \c indexed (true if the map has an index), and the state of its
//! accessor check: \c accessor_error (qore_class_private::dbgCheckAccessorState(), an empty string if
//! member_accessor_check agrees with has_member_accessors and data_final), \c has_member_accessors, \c data_final and
//! \c may_have_accessors, and \c has_public_memdecl (the class or a parent class declares a public member;
//! qore#7701); debug builds only, for tests (see dlsym())
extern "C" DLLEXPORT QoreHashNode* qore_dbg_class_member_map_state(const QoreClass* qc) {
    const qore_class_private* priv = qore_class_private::get(*qc);
    // the hash is filled without an error: a sink is given to its setters, which require one
    ExceptionSink xsink;
    const QoreMemberMap& members = priv->members;
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), &xsink);
    rv->setKeyValue("generations", static_cast<int64>(members.dbgGenerations()), &xsink);
    rv->setKeyValue("indexed", members.isIndexed(), &xsink);
    rv->setKeyValue("accessor_error", new QoreStringNode(priv->dbgCheckAccessorState()), &xsink);
    rv->setKeyValue("has_member_accessors", priv->has_member_accessors.load(std::memory_order_acquire), &xsink);
    rv->setKeyValue("data_final", priv->dataFinal(), &xsink);
    rv->setKeyValue("may_have_accessors", priv->mayHaveMemberAccessors(), &xsink);
    rv->setKeyValue("has_public_memdecl", priv->has_public_memdecl.load(std::memory_order_relaxed), &xsink);
    return rv.release();
}

namespace {
//! the index build of member maps at which the current thread throws std::bad_alloc, 0 for none (qore#7701); see
//! qore_dbg_member_map_faults()
thread_local int member_index_fault_step = 0;
//! the number of index builds that the current thread has made since the fault was armed
thread_local int member_index_fault_count = 0;

//! arms the fault of the index builds of member maps in the current thread: the build \a step from now throws
void arm_member_index_fault(int step) {
    member_index_fault_step = step;
    member_index_fault_count = 0;
}

//! adds a member \a name, without a class, to \a map; returns true if it was added, false if std::bad_alloc was
//! raised (the map is then unchanged, and the name and the member are freed)
bool fault_add(QoreMemberMap& map, const char* name, bool front) {
    char* n = strdup(name);
    QoreMemberInfo* info = new QoreMemberInfo(&loc_builtin);
    try {
        if (front) {
            map.addInheritedNoCheck(n, info);
        } else {
            map.addNoCheck(std::make_pair(n, info));
        }
    } catch (std::bad_alloc&) {
        free(n);
        delete info;
        return false;
    }
    return true;
}

//! returns true if \a name is in the list of the current generation of \a map
bool fault_listed(const QoreMemberMap& map, const char* name) {
    for (auto& i : map.getList()) {
        if (!strcmp(i.first, name)) {
            return true;
        }
    }
    return false;
}

//! makes a map with the members \a names, frozen if \a freeze, whose members are then built again with the members
//! \a rebuilt (qore#7701)
void fault_rebuilt_map(QoreMemberMap& map, const std::vector<const char*>& names,
        const std::vector<const char*>& rebuilt, bool freeze) {
    for (const char* n : names) {
        fault_add(map, n, false);
    }
    if (freeze) {
        map.freeze();
    }
    QoreMemberMap staging;
    for (const char* n : rebuilt) {
        fault_add(staging, n, false);
    }
    map.publishGeneration(staging);
}
}

void qore_member_index_fault_point() {
    if (member_index_fault_step && ++member_index_fault_count == member_index_fault_step) {
        member_index_fault_step = 0;
        throw std::bad_alloc();
    }
}

//! the cases of qore_dbg_member_map_faults()
static QoreHashNode* dbg_member_map_faults();

//! runs the changes of member maps whose members were built again with the first index build failing
//! (std::bad_alloc), and returns their results as a hash (qore#7701); debug builds only, for tests (see dlsym())
/** Each case is made on a map of its own, with 2 members built again with 3 (fewer than the size from which a map is
    indexed, so that its index exists only because its members were built again):
    - \c add_*: a member added at the end of the frozen map (QoreMemberMap::addNoCheck());
    - \c inherited_*: a member added at the start of the map, not frozen (QoreMemberMap::addInheritedNoCheck());
    - \c replace_*: a member replaced in the map, not frozen (QoreMemberMap::replace());
    - \c freeze_*: the map built again before it is frozen, then frozen (QoreMemberMap::freeze());
    - \c gen_*: the members of a frozen map built again (QoreMemberMap::publishGeneration()).
    For each: \c <case>_threw (the change raised std::bad_alloc), \c <case>_found and \c <case>_listed (the member
    changed or added is found by name, is in the list), \c <case>_error (QoreMemberMap::dbgCheckIndex() after the
    failure), \c <case>_indexed (the map has an index after the failure), and \c <case>_retry_error and
    \c <case>_retry_found (after the same change without the fault)
*/
extern "C" DLLEXPORT QoreHashNode* qore_dbg_member_map_faults() {
    // no exception leaves the function: nullptr if memory runs out outside the cases
    try {
        return dbg_member_map_faults();
    } catch (std::bad_alloc&) {
        return nullptr;
    }
}

//! arms the fault of the index builds of member maps in the current thread: the build \a step from now throws
//! std::bad_alloc, 0 disarms it (qore#7701); debug builds only, for tests (see dlsym())
extern "C" DLLEXPORT void qore_dbg_arm_member_index_fault(int step) {
    arm_member_index_fault(step);
}

static QoreHashNode* dbg_member_map_faults() {
    // the hash is filled without an error: a sink is given to its setters, which require one
    ExceptionSink xsink;
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), &xsink);
    auto set = [&rv, &xsink](const std::string& key, QoreValue v) {
        rv->setKeyValue(key, v, &xsink);
    };
    auto str = [](const std::string& s) -> QoreValue {
        return new QoreStringNode(s);
    };
    for (bool front : {false, true}) {
        std::string c = front ? "inherited" : "add";
        QoreMemberMap m;
        // a member imported from a base class is only added to a map that is not frozen
        fault_rebuilt_map(m, {"a", "b"}, {"a", "b", "late"}, !front);
        arm_member_index_fault(1);
        set(c + "_threw", !fault_add(m, "added", front));
        arm_member_index_fault(0);
        set(c + "_found", m.find("added") != nullptr);
        set(c + "_listed", fault_listed(m, "added"));
        set(c + "_error", str(m.dbgCheckIndex()));
        set(c + "_indexed", m.isIndexed());
        set(c + "_late_found", m.find("late") != nullptr);
        fault_add(m, "added", front);
        set(c + "_retry_error", str(m.dbgCheckIndex()));
        set(c + "_retry_found", m.find("added") != nullptr && fault_listed(m, "added"));
    }
    {
        QoreMemberMap m;
        // a member is only replaced in a map that is not frozen
        fault_rebuilt_map(m, {"a", "b"}, {"a", "b", "late"}, false);
        QoreMemberInfo* old_info = m.find("late");
        std::unique_ptr<QoreMemberInfo> info(new QoreMemberInfo(&loc_builtin));
        arm_member_index_fault(1);
        bool threw = false;
        try {
            m.replace("late", info.get());
        } catch (std::bad_alloc&) {
            threw = true;
        }
        arm_member_index_fault(0);
        set("replace_threw", threw);
        // the member is unchanged: the index and the list still give the old one
        bool listed_old = false;
        for (auto& i : m.getList()) {
            if (!strcmp(i.first, "late")) {
                listed_old = i.second == old_info;
            }
        }
        set("replace_found", m.find("late") == old_info);
        set("replace_listed", listed_old);
        set("replace_error", str(m.dbgCheckIndex()));
        set("replace_indexed", m.isIndexed());
        std::unique_ptr<QoreMemberInfo> replaced(m.replace("late", info.get()));
        info.release();
        set("replace_retry_error", str(m.dbgCheckIndex()));
        set("replace_retry_found", replaced.get() == old_info && m.find("late") != old_info);
    }
    {
        QoreMemberMap m;
        fault_rebuilt_map(m, {"a", "b"}, {"a", "b", "late"}, false);
        arm_member_index_fault(1);
        bool threw = false;
        try {
            m.freeze();
        } catch (std::bad_alloc&) {
            threw = true;
        }
        arm_member_index_fault(0);
        set("freeze_threw", threw);
        set("freeze_frozen", m.isFrozen());
        set("freeze_found", m.find("late") != nullptr);
        set("freeze_listed", fault_listed(m, "late"));
        set("freeze_error", str(m.dbgCheckIndex()));
        set("freeze_indexed", m.isIndexed());
        m.freeze();
        set("freeze_retry_error", str(m.dbgCheckIndex()));
        set("freeze_retry_found", m.isFrozen() && m.find("late") != nullptr);
    }
    {
        QoreMemberMap m;
        fault_add(m, "a", false);
        fault_add(m, "b", false);
        m.freeze();
        QoreMemberMap staging;
        fault_add(staging, "a", false);
        fault_add(staging, "late", false);
        arm_member_index_fault(1);
        bool threw = false;
        try {
            m.publishGeneration(staging);
        } catch (std::bad_alloc&) {
            threw = true;
        }
        arm_member_index_fault(0);
        set("gen_threw", threw);
        set("gen_found", m.find("late") != nullptr);
        set("gen_listed", fault_listed(m, "late"));
        set("gen_error", str(m.dbgCheckIndex()));
        set("gen_indexed", m.isIndexed());
        set("gen_generations", static_cast<int64>(m.dbgGenerations()));
        m.publishGeneration(staging);
        set("gen_retry_error", str(m.dbgCheckIndex()));
        set("gen_retry_found", m.find("late") != nullptr && fault_listed(m, "late") && m.dbgGenerations() == 1);
    }
    return rv.release();
}

//! returns the number of class contexts and of parent declarations of the member \a mem of the member map of \a qc,
//! as a hash (\c context_size, \c parent_members), or nothing if it has no such member (qore#7701); debug builds
//! only, for tests (see dlsym())
extern "C" DLLEXPORT QoreHashNode* qore_dbg_class_member_state(const QoreClass* qc, const char* mem) {
    const QoreMemberInfo* info = qore_class_private::get(*qc)->members.find(mem);
    if (!info) {
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), nullptr);
    rv->setKeyValue("context_size", static_cast<int64>(info->getContextSize()), nullptr);
    rv->setKeyValue("parent_members", static_cast<int64>(info->numParentMembers()), nullptr);
    return rv.release();
}

//! returns the number of dependency references of a Program (qore_program_private::depRef(), qore#7701); debug
//! builds only, for tests (see dlsym())
extern "C" DLLEXPORT int64 qore_dbg_program_dep_count(const QoreProgram* pgm) {
    return static_cast<int64>(qore_program_private::get(*const_cast<QoreProgram*>(pgm))->dc.reference_count());
}

//! returns true if the data of the class are final (qore#7701); debug builds only, for tests (see dlsym())
extern "C" DLLEXPORT bool qore_dbg_class_data_final(const QoreClass* qc) {
    return qore_class_private::get(*qc)->dataFinal();
}

//! returns the number of the references to the private data of the class (qore#8487): a parent class released by its
//! owner keeps those of its subclasses; debug builds only, for tests (see dlsym())
extern "C" DLLEXPORT int64 qore_dbg_class_ref_count(const QoreClass* qc) {
    return static_cast<int64>(qore_class_private::get(*qc)->refs.reference_count());
}

//! returns true if the class has registered subclasses in the registries of ancestries and of data (qore#8487); debug
//! builds only, for tests (see dlsym())
extern "C" DLLEXPORT bool qore_dbg_class_has_registered_subclass(const QoreClass* qc) {
    const qore_class_private* p = qore_class_private::get(*qc);
    return p->ancestry_parent.load(std::memory_order_acquire) || p->data_parent.load(std::memory_order_acquire);
}

size_t qore_class_private::dataLinkCount() {
    return data_registry().link_count.load(std::memory_order_acquire);
}

void qore_class_private::assertNoDataLinks() {
    DataRegistry& r = data_registry();
    DataRegistryLock al(r);
    for (auto& i : r.children) {
        printd(0, "qore_class_private::assertNoDataLinks() '%s' has %d registered subclass(es)\n",
            i.first->name.c_str(), (int)i.second.size());
    }
    assert(r.children.empty());
    assert(r.parents.empty());
}
#endif

void qore_class_private::finalizeBuiltinData() {
    // the class does not depend on a class whose data are not final (a class that is not a QoreBuiltinClass and whose
    // parent classes are complete): nothing is registered, and no subclass is registered with it (it is final)
    if (data_final.load(std::memory_order_acquire) && !data_parent.load(std::memory_order_acquire) && !data_partial
            && abstract_deferred.empty()) {
        bool parents_final = true;
        if (scl) {
            for (BCNode* n : *scl) {
                if (n->sclass && n->sclass->priv != this && !n->sclass->priv->dataFinal()) {
                    parents_final = false;
                    break;
                }
            }
        }
        if (parents_final) {
            return;
        }
    }
    DataRegistry& r = data_registry();
    DataRegistryLock al(r);
    bool linked = false;
    if (scl) {
        // the registration is undone if it fails part of the way: the class then keeps the data that it has
        try {
            for (BCNode* n : *scl) {
                if (!n->sclass) {
                    continue;
                }
                qore_class_private* p = n->sclass->priv;
                // only a parent class that the class references, as in the registry of ancestries (qore#8504)
                if (p != this && !p->data_final.load(std::memory_order_relaxed) && referencesAncestor(*p)) {
                    r.link(p, this);
                    linked = true;
                }
            }
        } catch (...) {
            r.unlinkFromParents(this);
            throw;
        }
    }
    if (linked) {
        return;
    }
    // the parent classes are complete: if one of them was not when the class took its data, the class is completed now,
    // with its data not final until r.complete() makes them final; a QoreBuiltinClass is not final since it was
    // opened, but a plain QoreClass made a system class here is never opened, and its parent class can be completed
    // by another thread between the import of its data (initializeBuiltin()) and this point (qore#7701, qore#7702)
    if (data_partial || !abstract_deferred.empty()) {
        setDataFinal(false);
        completeBuiltinData();
    }
    r.complete(this);
}
void qore_class_private::completeBuiltinData() {
#ifdef DEBUG
    struct ActiveHelper {
        bool old;
        ActiveHelper() : old(data_completion_active) {
            data_completion_active = true;
        }
        ~ActiveHelper() {
            data_completion_active = old;
        }
        ActiveHelper(const ActiveHelper&) = delete;
        ActiveHelper& operator=(const ActiveHelper&) = delete;
    } active;
#endif
    // the data of the class are not final while they are completed, and its accessor check says so (setDataFinal()),
    // so that a reader of its members takes the accessor path until they are final (qore#7701, qore#7702)
    assert(!dataFinal() && (member_accessor_check.load(std::memory_order_acquire) & MAC_NOT_FINAL));
    // the members imported from a parent class whose data were not final are not complete: the members of the class
    // are built again from its own members and those of its parent classes, as a build from scratch builds them
    if (data_partial) {
        rebuildBuiltinMembers();
        data_partial = false;
    }
    if (!abstract_deferred.empty()) {
        // the class has merged nothing from these parent classes yet: their complete abstract methods, with those
        // that they have resolved, are merged now; merging those of a parent class again could make abstract again a
        // variant that the class has resolved (qore#7702)
        // read first: it can fail (std::bad_alloc) with nothing changed
        bool shared = methodsShared();
        std::vector<qore_class_private*> deferred;
        deferred.swap(abstract_deferred);
        if (shared) {
            // a published class (qore#6422), or one that a published subclass reaches: code in other threads looks up
            // and calls its methods without a lock, so only its map of abstract methods is changed, as a whole:
            // completed in a copy that replaces it
            try {
                completeAbstractStaged(deferred);
            } catch (...) {
                // nothing was changed: the merges are made by a later completion
                abstract_deferred.swap(deferred);
                throw;
            }
        } else {
            try {
                for (qore_class_private* p : deferred) {
                    assert(p->dataFinal());
                    assert(p->initialized);
                    mergeAbstractFrom(p->ahm, ahm);
                }
            } catch (...) {
                // the merges are made again by a later completion
                abstract_deferred.swap(deferred);
                throw;
            }
            // resolved again as the class resolved them: with QoreClass::runtimeResolveAbstractMethods() (the jni
            // module: a recorded resolution generation), or as finalizeBuiltin() does
            if (scl) {
                if (runtimeAbstractResolved()) {
                    ahm.runtimeInit(*this, scl);
                } else {
                    resolveAbstractIntern();
                }
            }
        }
        // the abstract variants merged are an input of the resolution of the class (qore#7993): its generation is
        // incremented, so that the sum that a resolution by QoreClass::runtimeResolveAbstractMethods() recorded
        // before no longer matches, for the class and its subclasses
        bumpAbstractGeneration();
    }
#ifdef DEBUG
    if (void (*hook)(const QoreClass*) = member_publish_hook.load(std::memory_order_acquire)) {
        hook(cls);
    }
#endif
}

bool qore_class_private::methodsShared() const {
    assert(data_registry_held);
    if (isReachable() || subclass_shared.load(std::memory_order_relaxed)) {
        return true;
    }
    DataRegistry& r = data_registry();
    if (r.children.empty()) {
        return false;
    }
    // the registered subclasses, transitively: each is searched once, also in a hierarchy with a diamond
    std::vector<qore_class_private*> work;
    std::unordered_set<const qore_class_private*> seen;
    work.push_back(const_cast<qore_class_private*>(this));
    while (!work.empty()) {
        qore_class_private* x = work.back();
        work.pop_back();
        auto i = r.children.find(x);
        if (i == r.children.end()) {
            continue;
        }
        for (qore_class_private* c : i->second) {
            if (!seen.insert(c).second) {
                continue;
            }
            if (c->isReachable() || c->subclass_shared.load(std::memory_order_relaxed)) {
                return true;
            }
            work.push_back(c);
        }
    }
    return false;
}

void qore_class_private::completeAbstractStaged(const std::vector<qore_class_private*>& deferred) {
    assert(data_registry_held);
    assert(!dataFinal());
    // the copy of the map, merged and resolved without a change to the class
    AbstractMethodMap staging;
    staging.copyFullFrom(ahm);
    for (qore_class_private* p : deferred) {
        assert(p->dataFinal());
        assert(p->initialized);
        mergeAbstractFrom(p->ahm, staging);
    }
    if (scl) {
        StagedResolution sr = stagedResolveAbstract(staging);
        if (sr.unreached) {
            printd(1, "qore_class_private::completeAbstractStaged() '%s': %u abstract variant(s) implemented by a "
                "parent class that a call of the class does not reach stay pending (qore#7702)\n", name.c_str(),
                sr.unreached);
        }
    }
#ifdef DEBUG
    qore_class_abstract_complete_test_hook(cls, 0);
#endif
    // no allocation from here on: the readers of the map hold the lock, as the data of the class are not final; the
    // replaced map is freed with the lock held, when the copy is destroyed
    ahm.swap(staging);
#ifdef DEBUG
    qore_class_abstract_complete_test_hook(cls, 1);
#endif
}

void qore_class_private::resolveAbstractStaged() {
    assert(data_registry_held);
    if (!scl) {
        return;
    }
    AbstractMethodMap staging;
    staging.copyFullFrom(ahm);
#ifdef DEBUG
    // inside the resolution, with the lock held (see qore_dbg_set_abstract_resolve_hook())
    qore_class_abstract_resolve_test_hook(cls, 1);
#endif
    StagedResolution sr = stagedResolveAbstract(staging);
    if (!sr.resolved) {
        // nothing changed: the map is not written
        return;
    }
    if (dataFinal()) {
        // the map of a class whose data are final is read without the lock (AbstractReadGuard): it is not replaced;
        // only a change of an ancestor made after the class was published (a method added to a published class)
        // leads here
        printd(1, "qore_class_private::resolveAbstractStaged() '%s': %u abstract variant(s) implemented after the "
            "class was published stay pending (qore#7702)\n", name.c_str(), sr.resolved);
#ifdef DEBUG
        abstract_staged_refused.fetch_add(1, std::memory_order_relaxed);
#endif
        return;
    }
    // the generation of the class is not incremented: no method was created, and the registered subclasses merge the
    // map replaced here when they are completed (see stagedResolveAbstract())
    ahm.swap(staging);
#ifdef DEBUG
    qore_class_abstract_resolve_write();
#endif
}

qore_class_private::StagedResolution qore_class_private::stagedResolveAbstract(AbstractMethodMap& staging) const {
    StagedResolution rv;
    for (amap_t::iterator i = staging.begin(), e = staging.end(); i != e;) {
        AbstractMethod& am = *i->second;
        const QoreMethod* own = findLocalCommittedMethod(i->first.c_str());
        const MethodFunctionBase* of = own ? qore_method_private::get(*own)->getFunction() : nullptr;
        for (vmap_t::iterator vi = am.vlist.begin(), ve = am.vlist.end(); vi != ve;) {
            MethodVariantBase* av = vi->second;
            bool resolved = false;
            // a concrete variant of the class's own method implements it (case 1)
            if (of) {
                MethodVariantBase* ov = of->runtimeHasVariantWithSignature(av, staging.relaxed_match);
                resolved = ov && !ov->isAbstract();
            }
            if (!resolved && scl) {
                // a concrete variant of a parent class implements it, and a call of the class reaches it (case 3);
                // a call that reaches another method first would need a method of the class created for it, which
                // is not done for a published class (case 4)
                ClassAccess va = Public;
                MethodVariantBase* v = scl->runtimeMatchNonAbstractVariant(i->first, av, staging.relaxed_match, va);
                if (v) {
                    // the access that AbstractMethodMap::runtimeInit() gives the variant in the method that it creates
                    // (qore#7277); a call that reaches the variant through the parent class has the access of the
                    // variant there and of the path to it: if they differ, only that method would give the variant
                    // its access, as in case 4
                    ClassAccess ra = va;
                    abstract_variant_restrict_access(ra, v, av, *this, i->first.c_str());
                    ClassAccess path_access = Public;
                    if (runtimeDispatchReaches(i->first.c_str(), v, path_access)
                            && ra == (path_access > va ? path_access : va)) {
                        resolved = true;
                    } else {
                        ++rv.unreached;
#ifdef DEBUG
                        abstract_staged_unreached.fetch_add(1, std::memory_order_relaxed);
#endif
                    }
                }
            }
            if (!resolved) {
                ++vi;
                continue;
            }
            // the reference of the pending list moves to the saved list, or is released if the saved list has a
            // variant of the signature already; the insertion is made first, so that a failure leaves it pending
            if (!am.pending_save.insert(vmap_t::value_type(av->getAbstractSignature(), av)).second) {
                av->deref();
            }
            vi = am.vlist.erase(vi);
            ++rv.resolved;
        }
        // as in AbstractMethodMap::runtimeInit() (issue #2741)
        if (am.vlist.empty()) {
            delete i->second;
            i = staging.erase(i);
        } else {
            ++i;
        }
    }
    return rv;
}

bool qore_class_private::runtimeDispatchReaches(const char* mname, const MethodVariantBase* v,
        ClassAccess& path_access) const {
    path_access = Public;
    const QoreMethod* vm = v->method();
    if (!vm) {
        return false;
    }
    const QoreFunction* target = qore_method_private::get(*vm)->getFunction();
    // the method that a call of the name on an object of the class calls: its own, or the first one that the lookup
    // finds in the parent classes
    const QoreMethod* m = findLocalCommittedMethod(mname);
    if (!m && scl) {
        m = scl->runtimeFindCommittedMethod(mname, path_access, nullptr, false);
    }
    if (!m) {
        return false;
    }
    // its variants and those of its inheritance list are those that the call can select; a call from outside the class
    // skips an entry that is not public (IList::getFunction()): the access of the entry is that of the path as well
    const MethodFunctionBase* f = qore_method_private::get(*m)->getFunction();
    if (f == target) {
        return true;
    }
    ClassAccess entry_access = Public;
    if (!f->findAncestor(target, entry_access)) {
        return false;
    }
    if (entry_access > path_access) {
        path_access = entry_access;
    }
    return true;
}

int qore_class_private::runtimeCheckInstantiateClassNotFinal(ExceptionSink* xsink) const {
    // the description is made under the lock, and the exception raised without it
    QoreStringNode* desc;
    {
        AbstractReadGuard g(*this);
        desc = ahm.checkAbstract(name.c_str());
    }
    if (desc) {
        xsink->raiseException("ABSTRACT-CLASS-ERROR", desc);
        return -1;
    }
    return 0;
}

bool qore_class_private::AbstractReadGuard::lockRegistry(const qore_class_private& qc) {
    // a thread that holds the lock (a completion, a resolution) reads the map that it writes itself
    if (data_registry_held) {
        return false;
    }
#ifdef DEBUG
    // before a reader takes the lock: no lock of the registry is held (qore_dbg_set_abstract_complete_hook())
    qore_class_abstract_complete_test_hook(qc.cls, 2);
#endif
    data_registry().lck.lock();
    ++data_registry_held;
    return true;
}

void qore_class_private::AbstractReadGuard::unlockRegistry() {
    assert(data_registry_held == 1);
    --data_registry_held;
    data_registry().lck.unlock();
}

#ifdef DEBUG
bool qore_data_registry_lock_held() {
    return data_registry_held != 0;
}
#endif
void qore_class_private::rebuildBuiltinMembers() {
    // the members are built in a map of their own, which readers do not see, and published as a whole
    QoreMemberMap staging;
    // the members declared by the class, in their order: copies, so that the members that readers can be reading are
    // not changed
    for (auto& i : members.getList()) {
        if (!i.second || !i.second->local()) {
            continue;
        }
        std::unique_ptr<QoreMemberInfo> mi(new QoreMemberInfo(*i.second, this));
        // the declaration only: the context entries that the class's imports added to it are added again by the
        // imports below, which would otherwise add them twice
        mi->dropImportedContexts();
        add_owned_member(staging, i.first, mi.release());
    }
    // the members of the parent classes, as BCList::initializeMembers() imports them
    if (scl) {
        for (BCNode* n : *scl) {
            if (n->sclass) {
                parseImportMembers(*n->sclass->priv, n->access, staging);
            }
        }
    }
    // the member initialization list of the new members, as finalizeBuiltin() makes it
    std::unique_ptr<MemberInitGen> mig(new MemberInitGen);
    if (scl) {
        scl->sml.processMemberInitializationList(staging, mig->list);
    }
    for (auto& i : staging.getList()) {
        if (!i.second->local() || i.second->getAccessors()) {
            continue;
        }
        const qore_class_private* member_class_ctx = i.second->getClassContext(this);
        assert(!member_class_ctx || member_class_ctx == this);
        mig->list.push_back(member_init_entry_t(i.first, i.second, member_class_ctx));
    }
    member_init_gens.reserve(member_init_gens.size() + 1);
    // the entries of the list refer to the names and members of the new generation, which are moved there
    members.publishGeneration(staging);
    // no allocation from here on
    member_init_gens.push_back(std::move(mig));
    member_init_cur.store(member_init_gens.back().get(), std::memory_order_release);
}

void qore_class_private::dropDataLinks() {
    if (!data_linked.load(std::memory_order_acquire) && !data_parent.load(std::memory_order_acquire)) {
        return;
    }
    // a class is never released while the data of classes are completed (see DataRegistry)
    assert(!data_completion_active);
    DataRegistry& r = data_registry();
    DataRegistryLock al(r);
    // the class has no registered subclass, as for the ancestry (see dropAncestryLinks(); qore#8487); if the rule is
    // broken in a release build, the subclasses keep the data that they have, and neither wait for the class nor merge
    // its abstract methods later
    assert(r.children.find(this) == r.children.end());
    auto i = r.children.find(this);
    if (i != r.children.end()) {
        std::vector<qore_class_private*> cl = std::move(i->second);
        r.children.erase(i);
        for (qore_class_private* c : cl) {
            r.unlinkParent(c, this);
            // nor do they merge its abstract methods later: the list of the parent classes that they have not merged
            // must not refer to the class (qore#7702)
            std::vector<qore_class_private*>& d = c->abstract_deferred;
            d.erase(std::remove(d.begin(), d.end(), this), d.end());
        }
    }
    data_parent.store(false, std::memory_order_release);
    r.unlinkFromParents(this);
}

void qore_class_private::relinkCopiedData(const qore_class_private& old) {
    DataRegistry& r = data_registry();
    DataRegistryLock al(r);
    // the abstract methods of the class and the parent classes whose abstract methods it has not merged yet are taken
    // together, under the lock under which the class is completed (qore#7702): the copy constructor did not copy the
    // map of a class whose data were not final, which another thread can complete meanwhile
    {
        AbstractMethodMap tmp(old.ahm);
        std::vector<qore_class_private*> deferred = old.abstract_deferred;
        ahm.swap(tmp);
        abstract_deferred.swap(deferred);
    }
    // the copy took the members of the class when its data were not final (the caller checked it before it copied
    // them); the members are completed as the class's are, also if the class was completed meanwhile: its parent
    // classes are those of the copy (those of the source Program)
    if (!scl) {
        return;
    }
    data_partial = true;
    if (old.runtimeAbstractResolved()) {
        abstract_resolved_gen.store(CopiedResolvedGeneration, std::memory_order_release);
    }
    bool linked = false;
    try {
        for (BCNode* n : *scl) {
            if (!n->sclass) {
                continue;
            }
            qore_class_private* p = n->sclass->priv;
            // only a parent class that the copy references, as in the registry of ancestries (qore#8504)
            if (p != this && !p->data_final.load(std::memory_order_relaxed) && referencesAncestor(*p)) {
                r.link(p, this);
                linked = true;
                QORE_CLASS_COPY_FAULT_POINT();
            }
        }
        if (!linked) {
            // the parent classes are complete (the class was completed while it was copied, or was not registered yet):
            // the copy is completed now, as finalizeBuiltinData() completes a class, and its data are final then
            // (qore#7702: its data are not final while its abstract methods are completed); with setDataFinal(), so
            // that the accessor check of the copy says that its data are not final as well (qore#7701)
            setDataFinal(false);
            completeBuiltinData();
            r.complete(this);
        }
    } catch (...) {
        r.unlinkFromParents(this);
        throw;
    }
#ifdef DEBUG
    // with the lock held, no other thread completes the copy: both flags of its accessor check agree with its state
    assert(dbgCheckAccessorState().empty());
#endif
}

void QoreMemberMap::publishGeneration(QoreMemberMap& staging) {
    assert(staging.owned_gens.empty());
    // the allocations first: the new generation, its index and the room to keep what it replaces
    std::unique_ptr<OwnedMemberGen> g(new OwnedMemberGen);
    // an index whatever the number of members: find() searches the map's own list (the first generation) when it
    // finds none
    std::unique_ptr<MemberIndex> idx(makeIndex(staging.member_list, true));
    owned_gens.reserve(owned_gens.size() + 1);
    retired_indexes.reserve(retired_indexes.size() + 1);
    bool internal = hasInternal(staging.member_list);
    // no allocation from here on: the members are moved to the new generation
    g->members.member_list.splice(g->members.member_list.end(), staging.member_list);
    g->gen.num_front = staging.gen0.num_front;
    staging.gen0.num_front = 0;
    // the index of the staging map refers to the names, which are kept
    delete staging.index.exchange(nullptr, std::memory_order_relaxed);
    // never cleared from now on: a reader of an older generation may need it; a map whose members can be built again
    // has it from the freeze (freeze(true)), so that a reader that loads it first is not given a false one
    if (internal) {
        internal_sticky = true;
        has_internal_entries.store(true, std::memory_order_release);
    }
    MemberGen* ng = &g->gen;
    owned_gens.push_back(std::move(g));
    // the index of the new members is published before the generation: find() searches the first generation when it
    // finds no index, so a reader that sees the new generation (getList()) must find the index of its members; a
    // reader that finds the new index with an older generation is only given members that are kept
    const MemberIndex* old = index.exchange(idx.release(), std::memory_order_acq_rel);
    gen.store(ng, std::memory_order_release);
    cur_list.store(ng->list, std::memory_order_release);
    if (old) {
        if (frozen) {
            retired_indexes.emplace_back(old);
        } else {
            // the index of a map that is not frozen has no other reader
            delete old;
        }
    }
}

void qore_class_private::addBaseClass(QoreClass* qc, bool virt) {
    assert(qc);
    //printd(5, "adding %s as base class to %s (virt: %d)\n", qc->priv->name.c_str(), priv->name.c_str(), virt);
    // add the base class, the parent classes of the new base class, and the new base class to the list of ancestors
    BaseClassSharedMark mark(*this, *qc->priv);
    linkBaseClass(qc, virt, AncestryLinkMode::Builtin, new BCNode(&loc_builtin, qc, virt));
}

void qore_class_private::addBaseClass(QoreClass* qc, ClassAccess access, bool virt) {
    assert(qc);
    //printd(5, "adding %s as base class to %s (virt: %d access: %d)\n", qc->priv->name.c_str(), name.c_str(), virt, access);
    // add the base class, the parent classes of the new base class, and the new base class to the list of ancestors
    BaseClassSharedMark mark(*this, *qc->priv);
    linkBaseClass(qc, virt, AncestryLinkMode::Builtin, new BCNode(&loc_builtin, qc, access, virt));
}

void qore_class_private::markBaseClassShared(qore_class_private& base) noexcept {
    // the conditions of methodsShared(), read without the lock first, so that most classes (all those created while
    // the library and the modules are initialized) take no lock here: a class whose base classes are being added is
    // used by the thread that builds it only (qore#7703), and another thread that publishes or finalizes a subclass of
    // it meanwhile, which sets these flags, uses it as well.  A subclass published after this check marks the base
    // class itself, as it walks the lists of base classes (markAncestorsShared())
    if (&base == this || (!isReachable() && !data_parent.load(std::memory_order_acquire)
            && !subclass_shared.load(std::memory_order_relaxed))) {
        return;
    }
    DataRegistry& r = data_registry();
    DataRegistryLock rl(r);
    bool shared;
    try {
        shared = methodsShared();
    } catch (const std::bad_alloc&) {
        // the walk of the registered subclasses failed: the base class is already added, so the flags are set as if
        // a published subclass reached it, which only makes its later resolutions staged (no method is created)
        shared = true;
    }
    // a class that is marked has its ancestors marked (see markAncestorsShared())
    if (!shared || base.subclass_shared.load(std::memory_order_relaxed)) {
        return;
    }
    base.subclass_shared.store(true, std::memory_order_relaxed);
    base.markAncestorsShared();
}

void qore_class_private::setSubclassShared() noexcept {
    assert(data_registry_held);
    // a class is published or completed far more often than the flag changes: it is written only if it is not set,
    // so that the cache line that it shares with the flags that method lookups read without a lock is not written
    // again; a relaxed load is enough, as the flag is only written with the lock of the registry held, and read with
    // it but for the check of markBaseClassShared() before it takes the lock
    if (!subclass_shared.load(std::memory_order_relaxed)) {
        subclass_shared.store(true, std::memory_order_relaxed);
    }
}

void qore_class_private::parseCheckAbstractNew(const QoreProgramLocation* loc) const {
    // we must defer the check until all classes are completely resolved
    qore_root_ns_private::get(*getRootNS())->deferParseCheckAbstractNew(this, loc);
}

void qore_class_private::parseDoCheckAbstractNew(const QoreProgramLocation* loc) const {
    assert(initialized);
    // the map of a builtin class whose data are not final is read under the lock of the registry of the data, and the
    // exception raised without it (qore#7702)
    QoreStringNode* desc;
    {
        AbstractReadGuard g(*this);
        desc = ahm.checkAbstract(name.c_str());
    }
    if (desc) {
        parseException(*loc, "ABSTRACT-CLASS-ERROR", desc);
    }
}

const QoreMethod* qore_class_private::parseFindNormalMethod(const char* nme, const qore_class_private* class_ctx) {
    // if we have a class context, first we have to check here for an internal method
    if (class_ctx) {
        const QoreMethod* m = class_ctx->parseFindLocalMethod(nme);
        if (m && qore_method_private::getAccess(*m) == Internal)
            return m;
    }

    return parseCheckContextCallableMethod(nme, parseFindNormalMethodIntern(nme, class_ctx), class_ctx, false);
}

//! Whether a static lookup should bind to the caller's own method before looking at overrides (qore#7456).
static bool parse_prefers_own_static_method(const qore_class_private& receiver, const qore_class_private& caller,
        const QoreMethod& method) {
    ClassAccess access = Public;
    return qore_method_private::getAccess(method) == Internal
        || (qore_method_private::get(method)->getFunction()->hasPrivateInternalVariants()
            && receiver.inAccessHierarchy(caller, access));
}

const QoreMethod* qore_class_private::parseFindStaticMethod(const char* nme, const qore_class_private* class_ctx) {
    // if we have a class context, first we have to check here for an internal method
    if (class_ctx) {
        const QoreMethod* m = class_ctx->parseFindLocalStaticMethod(nme);
        if (m && parse_prefers_own_static_method(*this, *class_ctx, *m)) {
            return m;
        }
    }

    return parseCheckContextCallableMethod(nme, parseFindStaticMethodIntern(nme, class_ctx), class_ctx, true);
}

//! returns true if the method \a m found by a parse-time lookup can be called with the class context \a class_ctx
/** A caller outside the class hierarchy (no \a class_ctx) can call a public method and a private method that inherits
    a public variant (qore#7074), which its lookup returns (qore#7211)
*/
static bool parse_lookup_callable(const QoreMethod* m, const qore_class_private* class_ctx) {
    return class_ctx || qore_method_private::getAccess(*m) == Public
        || qore_method_private::get(*m)->getFunction()->hasInheritedPublicVariant();
}

const QoreMethod* qore_class_private::parseFindAnyMethod(const char* nme, const qore_class_private* class_ctx) {
    const QoreMethod* m = nullptr;

    // if we have a class context, first we have to check here for an internal method; the code of a class calls its
    // own normal method first also when only some of its variants are private:internal, as at run time
    // (runtimeFindCommittedMethodForEval(); qore#7440), for a receiver of a class that inherits it: on an object of
    // a parent class, the parent class's method is called
    if (class_ctx) {
        m = class_ctx->parseFindAnyLocalMethod(nme);
        if (m && qore_method_private::getAccess(*m) != Internal) {
            if (class_ctx == this || m->isStatic()
                    || !qore_method_private::get(*m)->getFunction()->hasPrivateInternalVariants()
                    || qore_method_private::get(*m)->isAbstract()) {
                m = nullptr;
            } else {
                // the hierarchy of the class is set up
                initialize();
                if (!inheritsClassContext(*class_ctx)) {
                    m = nullptr;
                }
            }
        }
    }

    if (!m) {
        m = parseCheckContextCallableMethod(nme, parseFindNormalMethodIntern(nme, class_ctx), class_ctx, false);
    }

    //printd(5, "qore_class_private::parseFindAnyMethod() cls: '%s' nme: '%s' class_ctx: %p m: %p (%s::%s) %s\n",
    //  name.c_str(), nme, class_ctx, m, m ? m->getClass()->getName() : "n/a", m ? m->getName() : "n/a",
    //  m ? privpub(qore_method_private::getAccess(*m)) : "n/a");

    if (m && strcmp(nme, "constructor") && strcmp(nme, "destructor") && strcmp(nme, "copy")
        && parse_lookup_callable(m, class_ctx)) {
        // a normal method that the class context cannot call: a static method of the name that it can call is called
        // instead, as at run time (qore#6759)
        if (parseContextCannotCall(m, class_ctx)) {
            const QoreMethod* sm = parseFindStaticMethod(nme, class_ctx);
            if (sm && !parseContextCannotCall(sm, class_ctx)) {
                return sm;
            }
        }
        return m;
    }

    m = parseFindStaticMethod(nme, class_ctx);
    return m && parse_lookup_callable(m, class_ctx) ? m : nullptr;
}

const QoreMethod* qore_class_private::parseFindAnyMethodStaticFirst(const char* nme,
        const qore_class_private* class_ctx) {
    const QoreMethod* m = nullptr;

    // if we have a class context, first we have to check here for an internal method
    if (class_ctx) {
        m = class_ctx->parseFindLocalStaticMethod(nme);
        if (m && !parse_prefers_own_static_method(*this, *class_ctx, *m)) {
            m = class_ctx->parseFindLocalMethod(nme);
            if (m && qore_method_private::getAccess(*m) != Internal) {
                m = nullptr;
            }
        }
    }

    if (!m)
        m = parseCheckContextCallableMethod(nme, parseFindStaticMethodIntern(nme, class_ctx), class_ctx, true);

    if (m && parse_lookup_callable(m, class_ctx)) {
        // a static method that the class context cannot call: a normal method of the name that it can call is called
        // instead (qore#6759)
        if (parseContextCannotCall(m, class_ctx) && strcmp(nme, "constructor") && strcmp(nme, "destructor")
                && strcmp(nme, "copy")) {
            const QoreMethod* nm = parseCheckContextCallableMethod(nme, parseFindNormalMethodIntern(nme, class_ctx),
                class_ctx, false);
            if (nm && !parseContextCannotCall(nm, class_ctx)) {
                return nm;
            }
        }
        return m;
    }

    m = parseCheckContextCallableMethod(nme, parseFindNormalMethodIntern(nme, class_ctx), class_ctx, false);

    if (m && (!strcmp(nme, "constructor") || !strcmp(nme, "destructor") || !strcmp(nme, "copy"))) {
        m = nullptr;
    }

    return m && parse_lookup_callable(m, class_ctx) ? m : nullptr;
}

// searches all methods, both pending and comitted
const QoreMethod* qore_class_private::parseResolveSelfMethod(const QoreProgramLocation* loc, const char* nme,
        const qore_class_private* class_ctx) {
    initialize();

    const QoreMethod* m = nullptr;

    if (class_ctx) {
        const QoreMethod* m = class_ctx->parseFindAnyLocalMethod(nme);
        if (m && qore_method_private::getAccess(*m) != Internal)
            m = nullptr;
    }
    if (!m)
        m = parseResolveSelfMethodIntern(loc, nme, class_ctx);

    if (!m) {
        parse_error(*loc, "no method %s::%s() has been defined; if you want to make a call to a method that will " \
            "be defined in an inherited class, then use 'self.%s()' instead", name.c_str(), nme, nme);
        return nullptr;
    }
    printd(5, "qore_class_private::parseResolveSelfMethod(%s) resolved to %s::%s() %p (static: %d)\n", nme,
        name.c_str(), nme, m, m->isStatic());

    const char* mname = m->getName();
    // make sure we're not calling a method that cannot be called directly
    if (!m->isStatic() && (!strcmp(mname, "constructor") || !strcmp(mname, "destructor") || !strcmp(mname, "copy"))) {
        parse_error(*loc, "explicit calls to %s() methods are not allowed", nme);
        return nullptr;
    }

    return m;
}

const QoreMethod* qore_class_private::parseFindSelfMethod(const char* nme) {
    initialize();
    return parseFindAnyMethod(nme, this);
}

const QoreMethod* qore_class_private::parseResolveSelfMethod(const QoreProgramLocation* loc, NamedScope* nme) {
    // first find class
    QoreClass* qc = qore_root_ns_private::parseFindScopedClassWithMethod(loc, *nme, true);
    if (!qc)
        return nullptr;

    // see if class is base class of this class
    if (qc != cls && (!scl || !scl->isBaseClass(qc, true))) {
        parse_error(*loc, "'%s' is not a base class of '%s'", qc->getName(), name.c_str());
        return nullptr;
    }

    return qc->priv->parseResolveSelfMethod(loc, nme->getIdentifier(), this);
}

//! returns the method of the name that a caller outside the class hierarchy calls on an object of the class \a cls,
//! found at parse time as qore_class_private::runtimeFindPublicCommittedMethod() finds it at run time (qore#6798)
/** With \a abstract_found, a public abstract method is returned (see parse_public_method_visit()): the lookup of a
    call from outside the class hierarchy (qore#7211)
*/
static const QoreMethod* parse_find_public_method(qore_class_private& cls, const char* nme, bool is_static,
        bool abstract_found = false);

// finds a non-static method in the class hierarchy at parse time, optionally initializes classes
const QoreMethod* qore_class_private::parseFindNormalMethodIntern(const char* mname, const qore_class_private* class_ctx) {
    QORE_CLASS_HIERARCHY_STEP();
    initialize();
    // a caller outside the class hierarchy calls the method that it calls at run time: a private method that it cannot
    // call hides the methods of the name of the parent classes of its class (qore#6062), which are not searched
    // (qore#7211)
    if (!class_ctx) {
        return parse_find_public_method(*this, mname, false, true);
    }
    const QoreMethod* m = parseFindLocalMethod(mname);
    if (m && doParseMethodAccess(m, class_ctx)) {
        //printd(5, "qore_class_private::parseFindNormalMethodIntern() this: %p '%s' mname: '%s' m: %p\n", this, name.c_str(), mname, m);
        return m;
    }
    //printd(5, "qore_class_private::parseFindNormalMethodIntern() this: %p '%s' mname: '%s' NOT FOUND\n", this, name.c_str(), mname);
    if (scl) {
        m = scl->parseFindNormalMethod(mname, class_ctx, isClassContext(class_ctx));
        if (m && doParseMethodAccess(m, class_ctx)) {
            return m;
        }
    }
    return nullptr;
}

// finds a static method in the class hierarchy at parse time, optionally initializes classes
const QoreMethod* qore_class_private::parseFindStaticMethodIntern(const char* mname, const qore_class_private* class_ctx) {
    initialize();
    // as for a normal method (qore#7211)
    if (!class_ctx) {
        return parse_find_public_method(*this, mname, true, true);
    }
    const QoreMethod* m = parseFindLocalStaticMethod(mname);
    if (m && doParseMethodAccess(m, class_ctx))
        return m;
    if (scl) {
        m = scl->parseFindStaticMethod(mname, class_ctx, isClassContext(class_ctx));
        if (m && doParseMethodAccess(m, class_ctx))
            return m;
    }
    return nullptr;
}

//! returns true if the class context may override the private method \a m found by a lookup in the class \a cls
//! (qore#6798)
/** \a m is a private method of another class than the class context, which the class context can call.  It may be
    overridden in the hierarchy of the class context if \a cls (the class of the object) inherits the class context
    and the class of \a m is one of the context's parent classes; the run-time lookup checks this only in a hierarchy
    with a diamond, the only one where an earlier parent class of \a cls can reach the class of \a m before the class
    context (in a tree, the class context comes before its parent classes in the order of the lookup)
*/
static bool context_may_override(const qore_class_private& cls, const QoreMethod* m,
        const qore_class_private* class_ctx) {
    assert(m && class_ctx);
    if (cls.isClassContext(class_ctx) || !cls.scl || !class_ctx->scl) {
        return false;
    }
    const qore_class_private& mcls = *qore_class_private::get(*m->getClass());
    if (mcls.isClassContext(class_ctx)) {
        return false;
    }
    ClassAccess access = Public;
    if (!class_ctx->scl->getAccessClass(mcls, access, true)) {
        return false;
    }
    access = Public;
    return cls.scl->getAccessClass(*class_ctx, access, true);
}

//! returns the method of the name that code of the class context calls on an object of its own class if it overrides
//! the private method \a m found by a parse-time lookup in the class \a cls, otherwise nullptr (qore#6798)
static const QoreMethod* parse_find_context_override(qore_class_private& cls, const char* nme, const QoreMethod* m,
        const qore_class_private* class_ctx, bool is_static) {
    if (!context_may_override(cls, m, class_ctx)) {
        return nullptr;
    }
    // the lookup from the class context itself does not call this function again: the class of the object is the
    // class context
    qore_class_private* ctx = const_cast<qore_class_private*>(class_ctx);
    const QoreMethod* ctx_own = is_static ? ctx->parseFindStaticMethod(nme, class_ctx)
        : ctx->parseFindNormalMethod(nme, class_ctx);
    return ctx_own != m ? ctx_own : nullptr;
}

//! the parse-time lookup in the class \a cls of the method of the name that code of the class context calls, skipping
//! the private methods that \a ctx_own overrides and the method \a skip_public (qore#6798)
/** As qore_class_private::parseFindContextCallableMethod(); returns nullptr if no method is found
*/
static const QoreMethod* parse_find_context_override_method(qore_class_private& cls, const char* nme,
        const qore_class_private* class_ctx, bool is_static, const QoreMethod* ctx_own,
        const QoreMethod* skip_public) {
    const QoreMethod* cm = is_static ? cls.parseFindLocalStaticMethod(nme) : cls.parseFindLocalMethod(nme);
    // the class is not the class context (see context_may_override())
    LookupVisit r = parse_context_method_visit(cls, cm, class_ctx, ctx_own, skip_public);
    if (r == LookupVisit::Found) {
        return cm;
    }
    if (r == LookupVisit::Skip || !cls.scl || !cls.scl->valid) {
        return nullptr;
    }
    return is_static
        ? lookup_walk<ParseFindContextCallableMethodLookup<true>>(*cls.scl, nme, class_ctx, false, ctx_own,
            skip_public)
        : lookup_walk<ParseFindContextCallableMethodLookup<false>>(*cls.scl, nme, class_ctx, false, ctx_own,
            skip_public);
}

static const QoreMethod* parse_find_public_method(qore_class_private& cls, const char* nme, bool is_static,
        bool abstract_found) {
    const QoreMethod* m = is_static ? cls.parseFindLocalStaticMethod(nme) : cls.parseFindLocalMethod(nme);
    LookupVisit r = parse_public_method_visit(m, abstract_found);
    if (r == LookupVisit::Found) {
        return m;
    }
    if (r == LookupVisit::Skip || !cls.scl || !cls.scl->valid) {
        return nullptr;
    }
    return is_static
        ? lookup_walk<ParseFindPublicMethodLookup<true>>(*cls.scl, nme, abstract_found)
        : lookup_walk<ParseFindPublicMethodLookup<false>>(*cls.scl, nme, abstract_found);
}

const QoreMethod* qore_class_private::parseFindContextPublicOverride(const char* nme, const QoreMethod* m,
        const qore_class_private* class_ctx, bool is_static) {
    assert(m && class_ctx);
    // a public method of one of the context's parent classes that the lookup found through private inheritance: a
    // caller outside the class hierarchy calls another method (or none), as the lookup through the public paths
    // finds it
    if (qore_method_private::getAccess(*m) != Public || !strcmp(nme, "constructor") || !strcmp(nme, "destructor")
            || !strcmp(nme, "copy") || !context_may_override(*this, m, class_ctx)
            || parse_find_public_method(*this, nme, is_static) == m) {
        return m;
    }
    // the lookup from the class context itself does not call this function again: the class is the class context
    qore_class_private* ctx = const_cast<qore_class_private*>(class_ctx);
    const QoreMethod* ctx_own = is_static ? ctx->parseFindStaticMethod(nme, class_ctx)
        : ctx->parseFindNormalMethod(nme, class_ctx);
    if (!ctx_own || ctx_own == m) {
        return m;
    }
    const QoreMethod* cm = parse_find_context_override_method(*this, nme, class_ctx, is_static, ctx_own, m);
    return cm ? cm : m;
}

//! returns the method that code of the class context calls in place of the method \a cm that the parse-time lookup in
//! the class \a cls found after skipping a method that the class context cannot call, if the context's own hierarchy
//! overrides \a cm, otherwise \a cm: as for a method found first (qore#6798)
static const QoreMethod* parse_check_found_context_override(qore_class_private& cls, const char* nme,
        const QoreMethod* cm, const qore_class_private* class_ctx, bool is_static) {
    if (!cls.scl || cls.scl->diamond_free || cls.isClassContext(class_ctx)) {
        return cm;
    }
    if (qore_method_private::getAccess(*cm) == Private) {
        const QoreMethod* ctx_own = parse_find_context_override(cls, nme, cm, class_ctx, is_static);
        if (!ctx_own) {
            return cm;
        }
        const QoreMethod* rv = parse_find_context_override_method(cls, nme, class_ctx, is_static, ctx_own, nullptr);
        return rv ? rv : cm;
    }
    return cls.parseFindContextPublicOverride(nme, cm, class_ctx, is_static);
}

const QoreMethod* qore_class_private::parseFindContextCallableMethod(const char* nme, const QoreMethod* m,
        const qore_class_private* class_ctx, bool is_static) {
    assert(m && class_ctx);
    // as the run-time lookup (runtimeFindCallableCommittedMethod()), these methods are not looked up further
    if (!strcmp(nme, "constructor") || !strcmp(nme, "destructor") || !strcmp(nme, "copy")) {
        return m;
    }
    // a private method that the class context can call is called, unless it is a method of one of the context's
    // parent classes that its own hierarchy overrides (qore#6798)
    if (parseCheckPrivateClassAccess(*m->getClass(), class_ctx)) {
        const QoreMethod* ctx_own = parse_find_context_override(*this, nme, m, class_ctx, is_static);
        if (!ctx_own) {
            return m;
        }
        const QoreMethod* cm = parse_find_context_override_method(*this, nme, class_ctx, is_static, ctx_own,
            nullptr);
        return cm ? cm : m;
    }
    // the first method of the name that the class context can call; otherwise the method found, whose call raises
    // the error that it raised before
    const QoreMethod* cm = is_static ? parseFindLocalStaticMethod(nme) : parseFindLocalMethod(nme);
    bool own = isClassContext(class_ctx);
    LookupVisit r = (cm && own) ? LookupVisit::Found : parse_context_method_visit(*this, cm, class_ctx);
    if (r == LookupVisit::Found) {
        return parse_check_found_context_override(*this, nme, cm, class_ctx, is_static);
    }
    if (r == LookupVisit::Descend && scl) {
        if ((cm = scl->parseFindContextCallableMethod(nme, class_ctx, own, is_static))) {
            return parse_check_found_context_override(*this, nme, cm, class_ctx, is_static);
        }
    }
    return m;
}

const QoreMethod* qore_class_private::parseResolveSelfMethodIntern(const QoreProgramLocation* loc, const char* nme,
        const qore_class_private* class_ctx) {
    const QoreMethod* m = parseFindLocalMethod(nme);
    if (m && doMethodAccess(m, qore_method_private::getAccess(*m), class_ctx))
        return m;
    m = parseFindLocalStaticMethod(nme);
    if (m && doMethodAccess(m, qore_method_private::getAccess(*m), class_ctx))
        return m;
    if (scl) {
        m = scl->parseResolveSelfMethod(loc, nme, class_ctx, isClassContext(class_ctx));
        if (m && doMethodAccess(m, qore_method_private::getAccess(*m), class_ctx))
            return m;
    }
    return nullptr;
}

QoreValue qore_class_private::parseFindLocalAccessibleConstantValue(const char* cname,
        const QoreTypeInfo*& cTypeInfo, bool& found, const qore_class_private* class_ctx,
        const QoreProgramLocation* consumer_loc) {
    // issue #4967: initializing all class constants here would result in recursive constant definition exceptions
    // being raised
    // check constant list
    ClassAccess access = Public;
    // NOTE: the following function call will initialize any constant found
    QoreValue rv = constlist.find(cname, cTypeInfo, access, found, consumer_loc);

    // check for accessibility to private constants
    if (found) {
        if (access == Internal) {
            if (class_ctx == this) {
                return rv;
            } else {
                cTypeInfo = nullptr;
                found = false;
            }
        } else if (access == Private && (!parseCheckPrivateClassAccess(class_ctx)
                // a class that sandboxed code declared cannot use the private constants of a class that trusted code
                // declared (qore#6843)
                || sandboxDeniesPrivateAccess(this, class_ctx))) {
            cTypeInfo = nullptr;
            found = false;
        } else {
            return rv;
        }
    }
    return QoreValue();
}

QoreValue qore_class_private::parseFindConstantValueIntern(const char* cname, const QoreTypeInfo*& cTypeInfo,
        bool& found, const qore_class_private* class_ctx, const QoreProgramLocation* consumer_loc) {
    QoreValue rv = parseFindLocalAccessibleConstantValue(cname, cTypeInfo, found, class_ctx, consumer_loc);
    if (found) {
        return rv;
    }

    return scl
        ? scl->parseFindConstantValue(cname, cTypeInfo, found, class_ctx, class_ctx == this, consumer_loc)
        : QoreValue();
}

int qore_class_private::parseCheckClassHierarchyMembers(const char* mname, const QoreMemberInfo& b_mi,
        const QoreMemberInfo& l_mi, const char* cname) const {
    // if both classes are system classes, then ignore; this function runs on the class of l_mi, so the other
    // declaration's class is b_mi's (qore#6772)
    if (sys && b_mi.getClass()->sys) {
        return 0;
    }
    if (l_mi.access != b_mi.access || l_mi.parseHasTypeInfo() || b_mi.parseHasTypeInfo()) {
        // raise an exception only if parse exceptions are enabled
        if (qore_program_ops(getProgram()).getParseExceptionSink()) {
            // the declaration of a system class has no location of its own (qore#6772)
            const QoreProgramLocation* loc = l_mi.loc ? l_mi.loc : b_mi.loc;
            qore_program_private::makeParseException(getProgram(), loc ? *loc : loc_builtin, "PARSE-ERROR",
                new QoreStringNodeMaker("class '%s' cannot be combined with class '%s' in the same hierarchy because "
                    "member '%s' is accessible from class '%s' from more than one declaration in the hierarchy",
                    l_mi.getClass()->name.c_str(), b_mi.getClass()->name.c_str(), mname, cname));
        }
        return -1;
    }
    return 0;
}

// imports members from qc -> this (into target: the class's own member map, or the one in which its members are built
// again; see rebuildBuiltinMembers())
void qore_class_private::parseImportMembers(qore_class_private& qc, ClassAccess access, QoreMemberMap& target) {
#ifdef DEBUG
    // parse time: the parse locks of the Programs are held
    const qore_ns_private* ns0 = getDeclaringNamespace();
    const qore_ns_private* ns1 = qc.cls->priv->getDeclaringNamespace();
    if (ns0 && ns1) {
        std::string nspath0;
        std::string nspath1;
        ns0->getPath(nspath0);
        ns1->getPath(nspath1);
        assert(qc.name != name || nspath0 != nspath1);
    }
#endif

    printd(5, "qore_class_private::parseImportMembers() this: %p '%s' members: %p init qc: %p '%s' qc.members: %p\n",
        this, name.c_str(), &target, &qc, qc.name.c_str(), &qc.members);
    // set parse class context before initializing members
    QoreParseClassHelper cph(qc.cls);

    // issue #2657: ensure that parent class members are initialized before merging
    qc.members.parseInit(qc.selfid);
    // adds an inherited member with a copy of its name; the member and the name are freed if they are not added
    auto add_inherited = [&target](const char* mname, std::unique_ptr<QoreMemberInfo>& holder) {
        char* n = strdup(mname);
        if (!n) {
            throw std::bad_alloc();
        }
        try {
            target.addInheritedNoCheck(n, holder.get());
        } catch (...) {
            // a member map whose index fails to be updated keeps the entry, which it owns then
            const QoreMemberMap::member_list_t& l = target.getList();
            if (l.empty() || l.front().first != n) {
                free(n);
            } else {
                holder.release();
            }
            throw;
        }
        holder.release();
    };
    for (auto& i : qc.members.getList()) {
        QoreMemberInfo* mi = target.find(i.first);
        if (mi) {
            // qore#6523: the same declaration reached through another path of the hierarchy is the same member, with
            // the least restrictive access of the paths
            // the same declaration by identity, never by name and signature (qore#7036)
            if (!mi->local() && mi->getClass()->sameClass(*i.second->getClass())) {
                ClassAccess mi_access = (i.second->access == Internal)
                    ? Inaccessible
                    : QORE_MAX(i.second->access, access);
                if (mi->access == Inaccessible && mi_access < Inaccessible) {
                    // the member is accessible through the new path: it replaces the copy that is not
                    i.second->parseInit(i.first, selfid);
                    std::unique_ptr<QoreMemberInfo> holder(new QoreMemberInfo(*i.second, this, access));
                    QoreMemberInfo* nmi = holder.get();
                    nmi->mergeDeclarationPath(*mi, Inaccessible);
                    std::unique_ptr<QoreMemberInfo> old(target.replace(i.first, nmi));
                    holder.release();
                } else {
                    mi->mergeDeclarationPath(*i.second, mi_access);
                }
                continue;
            }
            // issue #2970: if the member is declared as private:internal in this class
            // or if the current or new member are inaccessible, add contextual access information
            // so that the member can be properly accessed from base classes
            if (mi->access == Inaccessible && i.second->access < Internal) {
                printd(5, "qore_class_private::parseImportMembers() this: %p swapping '%s' <- '%s::%s' this: '%s' " \
                    "other: '%s' context access\n", this, name.c_str(), qc.name.c_str(), i.first, privpub(mi->access),
                    privpub(i.second->access));
                i.second->parseInit(i.first, selfid);
                std::unique_ptr<QoreMemberInfo> holder(new QoreMemberInfo(*i.second, this, access));
                QoreMemberInfo* nmi = holder.get();
                std::unique_ptr<QoreMemberInfo> old = std::unique_ptr<QoreMemberInfo>(target.replace(i.first, nmi));
                holder.release();
                nmi->addContextAccess(*old->getClass()->members.find(i.first));
                if (nmi->getAccessors()) {
                    setHasMemberAccessors();
                }
                //nmi->addContextAccess(*old.get());
                continue;
            } else if (mi->isLocalInternal() || i.second->access == Internal || mi->access == Inaccessible) {
                printd(5, "qore_class_private::parseImportMembers() this: %p importing '%s' <- '%s::%s' this: '%s' " \
                    "other: '%s' context access\n", this, name.c_str(), qc.name.c_str(), i.first, privpub(mi->access),
                    privpub(i.second->access));
                mi->addContextAccess(*i.second);
                continue;
            } else if (i.second->access == Inaccessible && mi->access < Internal
                    && !mi->getClass()->sameClass(*i.second->getClass())) {
                // issue #6614: the mirror of the swap above, for the members imported in the other order: the
                // accessible member imported first is the member of this class, and the hidden member, a
                // private:internal member of another declaration, which is separate from it, is reached from the
                // class that declares it, so that the hierarchy is the same whatever the order of its parent classes
                printd(5, "qore_class_private::parseImportMembers() this: %p keeping '%s' <- '%s::%s' this: '%s' " \
                    "other: '%s' context access\n", this, name.c_str(), qc.name.c_str(), i.first, privpub(mi->access),
                    privpub(i.second->access));
                mi->addContextAccess(*i.second->getClass()->members.find(i.first));
                continue;
            }

            printd(5, "qore_class_private::parseImportMembers() this: %p importing '%s' <- '%s::%s' ('%s') parent " \
                "access: '%s' this access: '%s'\n", this, name.c_str(), qc.name.c_str(), i.first,
                i.second->exp.getTypeName(), privpub(access), privpub(mi->access));

            if (!mi->getClass()->sameClass(*i.second->getClass())
                    && mi->getClass()->parseCheckClassHierarchyMembers(i.first, *(i.second), *mi, name.c_str())) {
                // the declarations cannot be combined: the hierarchy is a parse error
                continue;
            }
            // issue #6393: both declarations are the same member in the object, so the contexts of the base class
            // member apply to this class too: a private:internal member of an ancestor of the base class keeps its
            // own storage when this class initializes it
            mi->addContextMap(*i.second);
            continue;
        }
        i.second->parseInit(i.first, selfid);
        std::unique_ptr<QoreMemberInfo> holder(new QoreMemberInfo(*i.second, this, access));
        QoreMemberInfo* nmi = holder.get();
        printd(5, "qore_class_private::parseImportMembers() this: %p '%s' importing <- '%s::%s' ('%s') new " \
            "access: '%s' old: '%s'\n", this, name.c_str(), qc.name.c_str(), i.first, i.second->exp.getTypeName(),
            privpub(nmi->access), privpub(i.second->access));
        // the accessor flag is set before the member is added: the map of a class that is not finalized keeps the
        // member also if its index cannot be updated, and the member's accessors must then be found (qore#7701)
        if (nmi->getAccessors()) {
            setHasMemberAccessors();
        }
        add_inherited(i.first, holder);
    }
}

void qore_class_private::parseRollback() {
    if (parse_init_called)
        parse_init_called = false;

    if (parse_init_partial_called)
        parse_init_partial_called = false;

    if (has_sig_changes)
        has_sig_changes = false;

    if (!has_new_user_changes) {
#ifdef DEBUG
        // verify status
        for (hm_method_t::iterator i = hm.begin(), e = hm.end(); i != e; ++i)
            assert(i->second->priv->func->pendingEmpty());
        for (hm_method_t::iterator i = shm.begin(), e = shm.end(); i != e; ++i)
            assert(i->second->priv->func->pendingEmpty());
#endif
        assert(!pending_has_public_memdecl);
        return;
    }

    // rollback pending "normal" (non-static) method variants
    for (hm_method_t::iterator i = hm.begin(), e = hm.end(); i != e;) {
        // if there are no committed variants, then the method must be deleted
        if (i->second->priv->func->committedEmpty()) {
            delete i->second;
            hm.erase(i++);
            continue;
        }

        i->second->priv->func->parseRollbackMethod();
        ++i;
    }

    // rollback pending static method variants
    for (hm_method_t::iterator i = shm.begin(), e = shm.end(); i != e;) {
        // if there are no committed variants, then the method must be deleted
        if (i->second->priv->func->committedEmpty()) {
            delete i->second;
            shm.erase(i++);
            continue;
        }

        i->second->priv->func->parseRollbackMethod();
        ++i;
    }

    // rollback pending abstract method variant changes
    ahm.parseRollback();

    // delete all static vars
    if (!vars.empty()) {
        vars.del();
        //printd(5, "qore_class_private::parseRollback() '%s' deleted all vars: %d\n", name.c_str(), vars.empty());
    }

    // set flags
    if (pending_has_public_memdecl)
        pending_has_public_memdecl = false;

    has_new_user_changes = false;
}

//! the next declaration sequence number of a method (see qore_method_private::decl_seq)
static std::atomic<uint64_t> qore_method_decl_seq{0};

uint64_t qore_method_private::nextDeclSeq() {
    return qore_method_decl_seq.fetch_add(1, std::memory_order_relaxed);
}

uint64_t qore_method_private::reserveDeclSeq(uint64_t n) {
    return qore_method_decl_seq.fetch_add(n, std::memory_order_relaxed);
}

QoreMethod::QoreMethod(const QoreClass* n_parent_class, MethodFunctionBase* n_func, bool n_static)
        : priv(new qore_method_private(n_parent_class, n_func, n_static)) {
}

QoreMethod::~QoreMethod() {
    delete priv;
}

bool QoreMethod::isUser() const {
    return priv->isUniquelyUser();
}

bool QoreMethod::isBuiltin() const {
    return !priv->isUniquelyUser();
}

bool QoreMethod::isPrivate() const {
    return priv->func->isUniquelyPrivate();
}

ClassAccess QoreMethod::getAccess() const {
    return priv->func->getAccess();
}

bool QoreMethod::isStatic() const {
    return priv->static_flag;
}

const char* QoreMethod::getName() const {
    return priv->getName();
}

const std::string& QoreMethod::getNameStr() const {
    return priv->getNameStr();
}

const QoreClass* QoreMethod::getClass() const {
    return priv->parent_class;
}

const char* QoreMethod::getClassName() const {
    return priv->parent_class->getName();
}

void qore_method_ops::assign_classImpl(QoreMethod* b, const QoreClass* p_class) {
    assert(!b->priv->parent_class);
    b->priv->parent_class = p_class;
}

QoreValue QoreMethod::execManaged(QoreObject* self, const QoreListNode* args, ExceptionSink* xsink) const {
    // a method of a class whose owning Program has been deleted is refused, as a direct call is (qore#8086)
    if (qore_check_method_deleted_owner(*this, xsink)) {
        return QoreValue();
    }
    // to ensure the object does not get referenced for the call
    ObjectSubstitutionHelper osh(self, qore_class_private::get(*priv->parent_class));
    RuntimeConfig& rc = rc_get_current_ref();
    return priv->eval(xsink, rc, self, args);
}

method_type_e QoreMethod::getMethodType() const {
    // set type
    if (isStatic()) {
        return MT_Static;
    }
    if (dynamic_cast<const ConstructorMethodFunction*>(priv->func)) {
        return MT_Constructor;
    }
    if (dynamic_cast<const DestructorMethodFunction*>(priv->func)) {
        return MT_Destructor;
    }
    if (dynamic_cast<const CopyMethodFunction*>(priv->func)) {
        return MT_Copy;
    }
    return MT_Normal;
}

// only called for ::methodGate() and ::memberGate() which cannot be overloaded
bool qore_method_ops::inMethodImpl(QoreMethod* b, const QoreObject* self) {
    return ::runtime_in_object_method(b->priv->func->getName(), self);
}

QoreMethod* qore_method_ops::copyImpl(QoreMethod* b, const QoreClass* p_class) {
    MethodFunctionBase* f = b->priv->func->copy(p_class);
    // the method takes over the reference to the function; it is released here if the method cannot be made
    // (qore#7708)
    std::unique_ptr<QoreMethod> m;
    try {
        QORE_CLASS_COPY_FAULT_POINT();
        m.reset(new QoreMethod(p_class, f, b->priv->static_flag));
    } catch (...) {
        f->deref();
        throw;
    }
    // the copy is declared where the method that it is a copy of is (issue #7169)
    m->priv->decl_seq = b->priv->decl_seq;
    return m.release();
}

const QoreTypeInfo* QoreMethod::getUniqueReturnTypeInfo() const {
    return priv->getUniqueReturnTypeInfo();
}

static const QoreClass* getStackClass() {
    const qore_class_private* qc = runtime_get_class();
    return qc ? qc->cls : nullptr;
}

//! serializes the API's member additions with the marking of classes as reachable (issue #6422)
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> qore_class_member_add_lock_storage;
static std::mutex& qore_class_member_add_lock = qore_class_member_add_lock_storage.value;
//! a child of fork() gets the lock free (qore#7554); its holders add a member, which takes leaf locks
static QoreNeverDestroyed<QoreForkStdMutex> qore_class_member_add_fork_handler(qore_class_member_add_lock,
    QFLR_CLASS_MEMBER_ADD, "class_member_add");

//! the builtin classes committed into a namespace during the module initialization running in this thread, which
//! become reachable when it returns (QoreModuleInitClassesHelper), or nullptr outside a module's initialization
static thread_local std::vector<qore_class_private*>* qore_module_init_classes = nullptr;

QoreModuleInitClassesHelper::QoreModuleInitClassesHelper() : prev(qore_module_init_classes) {
    qore_module_init_classes = &classes;
}

QoreModuleInitClassesHelper::~QoreModuleInitClassesHelper() {
    qore_module_init_classes = prev;
}

void QoreModuleInitClassesHelper::commit() {
    for (qore_class_private* qc : classes) {
        qc->markReachable();
    }
    classes.clear();
}

void qore_class_private::markReachable() {
    // under the lock of the registry of the data, which a completion of the class holds from the time it finds the
    // class not reachable to the time it has changed its methods (completeBuiltinData(), qore#7702); the lock order is
    // that of the registry of the data, then the lock of the member additions
    DataRegistry& r = data_registry();
#ifdef DEBUG
    std::unique_lock<std::mutex> rl(r.lck, std::try_to_lock);
    if (!rl.owns_lock()) {
        // a test can wait for this thread to wait for the lock
        qore_class_abstract_complete_test_hook(cls, 3);
        rl.lock();
    }
    DataRegistryHeldMark held;
#else
    DataRegistryLock rl(r);
#endif
    {
        std::lock_guard<std::mutex> l(qore_class_member_add_lock);
        reachable.store(true, std::memory_order_release);
    }
    // the lookups of the class read the methods of its ancestors from now on (qore#7702)
    markAncestorsShared();
}

void qore_class_private::markAncestorsShared() noexcept {
    assert(data_registry_held);
    if (!scl) {
        return;
    }
    // the lists of base classes are walked, not the list of ancestors, which does not have the base classes added to
    // a parent class whose ancestry is not final yet, nor the ancestors of a parent class added with
    // QoreClass::addBuiltinBaseClass().  The list of a class whose ancestry is not final can be changed meanwhile with
    // the lock of the registry of ancestries held: the lock is taken (after the lock of the registry of the data) when
    // the walk reaches such a class.  A class that was never opened for later base classes (a QoreClass that is not
    // a QoreBuiltinClass) gets its base classes without the lock before it is finalized: it is not used by other
    // threads before (qore#7703)
    std::unique_lock<std::mutex> al;
    // a worklist, not a recursion: a chain of base classes can be long; a class is added to it before it is marked,
    // so that a class that is marked has its list walked
    std::vector<qore_class_private*> work;
    qore_class_private* x = this;
    try {
        while (true) {
            if (!al.owns_lock() && !x->ancestry_final.load(std::memory_order_acquire)) {
                al = lockAncestry();
            }
            if (x->scl) {
                for (BCNode* n : *x->scl) {
                    if (!n->sclass) {
                        continue;
                    }
                    qore_class_private* c = n->sclass->priv;
                    // the ancestors of a class that is marked are marked with it, and those that it gets later when
                    // they are added (markBaseClassShared()): the walk stops there, also in a hierarchy with a diamond
                    // or a circular one (which raised a parse error when it was made)
                    if (c == this || c->subclass_shared.load(std::memory_order_relaxed)) {
                        continue;
                    }
                    work.push_back(c);
                    c->subclass_shared.store(true, std::memory_order_relaxed);
                }
            }
            if (work.empty()) {
                break;
            }
            x = work.back();
            work.pop_back();
        }
    } catch (const std::bad_alloc&) {
        // the worklist cannot grow: the walk is finished with a recursion from the class being walked and from the
        // classes marked whose lists are not walked yet (the classes marked by the loop above before it failed are
        // walked again, and stop it at once)
        x->markBaseClassesShared(*this, al);
        for (qore_class_private* w : work) {
            w->markBaseClassesShared(*this, al);
        }
    }
}

void qore_class_private::markBaseClassesShared(const qore_class_private& root, std::unique_lock<std::mutex>& al)
        noexcept {
    if (!al.owns_lock() && !ancestry_final.load(std::memory_order_acquire)) {
        al = lockAncestry();
    }
    if (!scl) {
        return;
    }
    for (BCNode* n : *scl) {
        if (!n->sclass) {
            continue;
        }
        qore_class_private* c = n->sclass->priv;
        if (c == &root) {
            continue;
        }
        // a class that is marked but whose list is not walked yet is walked by the caller
        if (!c->subclass_shared.load(std::memory_order_relaxed)) {
            c->subclass_shared.store(true, std::memory_order_relaxed);
            c->markBaseClassesShared(root, al);
        }
    }
}

void qore_class_private::systemClassCommitted() {
    if (qore_module_init_classes) {
        qore_module_init_classes->push_back(this);
    } else {
        markReachable();
    }
}

int qore_class_private::addMemberApi(const char* mem, ExceptionSink* xsink, const std::function<void()>& add) {
    std::lock_guard<std::mutex> l(qore_class_member_add_lock);
    if (reachable.load(std::memory_order_relaxed)) {
        xsink->raiseException("CLASS-MEMBER-ADD-ERROR", "cannot add member '%s' to class '%s': the class has been "
            "published, and code in other threads can read its members", mem, name.c_str());
        return -1;
    }
    add();
    return 0;
}

int QoreClass::addMember(const char* mname, ClassAccess access, const QoreTypeInfo* n_typeInfo,
        QoreValue initial_value, ExceptionSink* xsink) {
    int rc = priv->addMemberApi(mname, xsink, [&] () {
        priv->addMember(mname, access, n_typeInfo, initial_value);
    });
    // the class takes the reference of the initial value in every case: the value is released if the member is not
    // added (qore#8390)
    if (rc) {
        initial_value.discard(xsink);
    }
    return rc;
}

void QoreClass::addMember(const char* mname, ClassAccess access, const QoreTypeInfo* n_typeInfo,
        QoreValue initial_value) {
    // no sink: a refusal is reported on the standard error output
    ExceptionSink xsink;
    addMember(mname, access, n_typeInfo, initial_value, &xsink);
    xsink.handleExceptions();
}

int QoreClass::addBuiltinMemberWithAccessors(const char* name, ClassAccess access, const QoreTypeInfo* typeInfo,
        q_member_get_t get, q_member_set_t set, const void* ptr, q_member_del_t del, ExceptionSink* xsink) {
    int rc = priv->addMemberApi(name, xsink, [&] () {
        priv->addBuiltinMemberWithAccessors(name, access, typeInfo, get, set, ptr, del);
    });
    // the class takes ownership of the module data only if the member is added
    if (rc && del) {
        del(ptr);
    }
    return rc;
}

void QoreClass::addBuiltinMemberWithAccessors(const char* name, ClassAccess access, const QoreTypeInfo* typeInfo,
        q_member_get_t get, q_member_set_t set, const void* ptr, q_member_del_t del) {
    // no sink: a refusal is reported on the standard error output
    ExceptionSink xsink;
    addBuiltinMemberWithAccessors(name, access, typeInfo, get, set, ptr, del, &xsink);
    xsink.handleExceptions();
}

BCSMList::Block* BCSMList::Block::create(size_t capacity) {
    void* p = ::operator new(sizeof(Block) + capacity * sizeof(class_virt_pair_t));
    return new (p) Block(capacity);
}

void BCSMList::Block::destroy(Block* b) {
    if (b) {
        b->~Block();
        ::operator delete(b);
    }
}

BCSMList::BCSMList(const BCSMList& old) {
    View v = old.view();
    if (v.empty()) {
        return;
    }
    Block* b = Block::create(v.size());
    class_virt_pair_t* e = b->entries();
    for (size_t i = 0, n = v.size(); i < n; ++i) {
        new (&e[i]) class_virt_pair_t(v[i]);
        qore_class_private::refClass(*v[i].first);
    }
    b->count.store(v.size(), std::memory_order_relaxed);
    block.store(b, std::memory_order_release);
}

BCSMList::~BCSMList() {
    // the release of a base class can release its own base classes in turn: a long chain of inheritance is released
    // with a bounded recursion (issue #6047)
    for (auto& i : view()) {
        qore_release_base_class(i.first);
    }
    Block::destroy(block.load(std::memory_order_relaxed));
    for (Block* b : retired) {
        Block::destroy(b);
    }
}

void BCSMList::publish(Block* nb) {
    Block* b = block.load(std::memory_order_relaxed);
    // a block that another thread can read is kept until the list is destroyed (qore#7614)
    bool retire = b && (sml_shared_append || shared.load(std::memory_order_relaxed));
    if (retire) {
        try {
            retired.push_back(b);
        } catch (...) {
            Block::destroy(nb);
            throw;
        }
    }
    block.store(nb, std::memory_order_release);
    if (!retire) {
        Block::destroy(b);
    }
}

void BCSMList::push(const class_virt_pair_t& e) {
    Block* b = block.load(std::memory_order_relaxed);
    size_t n = b ? b->count.load(std::memory_order_relaxed) : 0;
    if (!b || n == b->capacity) {
        // the entries are copied to a larger block, which is published with its count
        Block* nb = Block::create(b ? b->capacity * 2 : 4);
        class_virt_pair_t* ne = nb->entries();
        for (size_t i = 0; i < n; ++i) {
            new (&ne[i]) class_virt_pair_t(b->entries()[i]);
        }
        new (&ne[n]) class_virt_pair_t(e);
        nb->count.store(n + 1, std::memory_order_relaxed);
        publish(nb);
        return;
    }
    // the entry is written after the published ones, then the new count is published
    new (&b->entries()[n]) class_virt_pair_t(e);
    b->count.store(n + 1, std::memory_order_release);
}

void BCSMList::replace(BCSMList& from, std::vector<QoreClass*>& released) {
    // the allocations are made first, so that nothing is changed if one fails, and publish() cannot fail
    View old = view();
    released.reserve(released.size() + old.size());
    retired.reserve(retired.size() + 1);
    Block* nb = from.block.load(std::memory_order_relaxed);
    if (!nb) {
        nb = Block::create(1);
    }
    from.block.store(nullptr, std::memory_order_relaxed);
    from.id_index.clear();
    // the references of the entries of the replaced block are released by the caller
    for (auto& i : old) {
        released.push_back(i.first);
    }
    publish(nb);
    // the index refers to the classes of the replaced block
    id_index.clear();
}

void BCSMList::processMemberInitializationList(const QoreMemberMap& members, member_init_list_t& member_init_list) {
    for (auto& i : view()) {
        assert(i.first);

        //printd(5, "BCSMList::processMemberInitializationList() processing %p '%s'\n", i.first->priv,
        //    i.first->getName());
        // the members imported from base classes are skipped: they are at the start of the list (issue #6106); the
        // range is that of one generation of the members (qore#7701)
        std::pair<QoreMemberMap::const_iterator, QoreMemberMap::const_iterator> r = i.first->priv->members.localRange();
        for (QoreMemberMap::const_iterator mii = r.first, mie = r.second; mii != mie; ++mii) {
            QORE_CLASS_HIERARCHY_STEP();
            const QoreMemberMap::member_list_element_t& mi = *mii;
            // skip imported members
            if (!mi.second->local()) {
                //printd(5, "BCSMList::processMemberInitializationList() %p '%s::%s' NOT LOCAL\n", i.first->priv,
                //    i.first->getName(), mi.first);
                continue;
            }
            // find corresponding member in derived class
            const QoreMemberInfo* info = members.find(mi.first);
            if (!info) {
                //printd(5, "BCSMList::processMemberInitializationList() %p '%s::%s' NOT FOUND\n", i.first->priv,
                //    i.first->getName(), mi.first);
                // in case of dependency injections, the member may not be found in the class
                continue;
            }

            // a member held in external storage has no value in the object to initialize
            if (info->getAccessors()) {
                continue;
            }

            const qore_class_private* member_class_ctx = info->getClassContext(i.first->priv);
            //printd(5, "BCSMList::processMemberInitializationList() adding '%s::%s' ctx: %p '%s'\n",
            //    i.first->getName(), mi.first, member_class_ctx,
            //    member_class_ctx ? member_class_ctx->name.c_str() : "n/a");
            // insert this entry with the class context for saving against the object
            member_init_list.push_back(member_init_entry_t(mi.first, mi.second, member_class_ctx));
        }
        //printd(5, "BCSMList::processMemberInitializationList() done processing %p '%s'\n", i.first->priv,
        //    i.first->getName());
    }
}

void BCSMList::alignBaseClassesInSubclass(QoreClass* thisclass, QoreClass* child, bool is_virtual) {
    //printd(5, "BCSMList::alignBaseClassesInSubclass(this: %s, sc: %s) size: %d\n", thisclass->getName(),
    //    sc->getName());
    // we must iterate with offsets, because the list can be appended to during this iteration
    for (size_t i = 0; i < size(); ++i) {
        class_virt_pair_t e = view()[i];
        bool virt = is_virtual || e.second;
        //printd(5, "BCSMList::alignBaseClassesInSubclass() %s child: %s virt: %d\n", thisclass->getName(),
        //    sc->getName(), virt);
        child->priv->scl->sml.align(child, e.first, virt);
    }
}

void BCSMList::align(QoreClass* thisclass, QoreClass* qc, bool is_virtual) {
    assert(thisclass->getID() != qc->getID());

    // see if class already exists in vector
    if (useIndex()) {
        if (id_index.count(qc->getID())) {
            return;
        }
        assert(!id_index.count(thisclass->getID()));
    } else {
        for (auto& i : view()) {
            if (i.first->getID() == qc->getID()) {
                return;
            }
            assert(i.first->getID() != thisclass->getID());
        }
    }

    // append to the end of the vector
    append(qc, is_virtual);
}

bool BCSMList::useIndex() {
    View v = view();
    if (v.size() < SML_INDEX_MIN) {
        return false;
    }
    if (id_index.size() != v.size()) {
        id_index.clear();
        id_index.reserve(v.size() * 2);
        for (auto& i : v) {
            id_index.emplace(i.first->getID(), i.first);
        }
    }
    return true;
}

void BCSMList::append(QoreClass* qc, bool is_virtual) {
    push(std::make_pair(qc, is_virtual));
    qore_class_private::refClass(*qc);
    // keep a used index current; an index that is not used yet is built when the list reaches SML_INDEX_MIN entries
    if (!id_index.empty()) {
        id_index.emplace(qc->getID(), qc);
    }
}

int BCSMList::addBaseClassesToSubclass(QoreClass* thisclass, QoreClass* sc, bool is_virtual, BCSMList* target,
        AncestryErrorCapture* cap) {
    //printd(5, "BCSMList::addBaseClassesToSubclass(this: %s, sc: %s)\n", thisclass->getName(), sc->getName());
    BCSMList& t = target ? *target : sc->priv->scl->sml;
    View v = view();
    for (const_iterator i = v.begin(), e = v.end(); i != e; ++i) {
        //printd(5, "BCSMList::addBaseClassesToSubclass() %s sc: %s is_virt: %d\n", thisclass->getName(), sc->getName(), is_virtual);
        if (t.add(thisclass, (*i).first, is_virtual || (*i).second, cap)) {
            //printd(5, "BCSMList::addBaseClassesToSubclass() %s sc: %s is_virt: %d FAILED\n", thisclass->getName(), sc->getName(), is_virtual);
            return -1;
        }
    }
    return 0;
}

int BCSMList::add(QoreClass* thisclass, QoreClass* qc, bool is_virtual, AncestryErrorCapture* cap) {
    if (thisclass->getID() == qc->getID()) {
        if (cap) {
            cap->set(thisclass, thisclass->priv->loc,
                std::string("class '") + thisclass->getName() + "' cannot inherit itself");
            return -1;
        }
        thisclass->priv->scl->valid = false;
        if (thisclass->priv->loc) {
            parse_error(*thisclass->priv->loc, "class '%s' cannot inherit itself", thisclass->getName());
        }
        return -1;
    }

    QORE_CLASS_HIERARCHY_STEP();
    // see if class already exists in list
    if (useIndex()) {
        // the list is only scanned when it has another class with the ID of thisclass, to find out if it is a
        // circular reference; an entry for thisclass itself is skipped by the scan
        auto ti = id_index.find(thisclass->getID());
        if (ti == id_index.end() || ti->second->priv == thisclass->priv) {
            if (!id_index.count(qc->getID())) {
                append(qc, is_virtual);
            }
            return 0;
        }
    }
    View v = view();
    const_iterator i = v.begin();
    while (i != v.end()) {
        QORE_CLASS_HIERARCHY_STEP();
        if (i->first->getID() == qc->getID())
            return 0;
        if (i->first->getID() == thisclass->getID()) {
            // Check if this is actually a circular reference or just a shared-priv situation
            // When classes are copied during module merging, they share priv and thus have
            // the same ID. If the entry points to the same priv as thisclass, it's the same
            // logical class, not a circular reference - skip this entry silently.
            if (i->first->priv == thisclass->priv) {
                printd(5, "BCSMList::add() skipping apparent self-reference for '%s' (shared priv)\n",
                    thisclass->getName());
                ++i;
                continue;
            }
            if (cap) {
                cap->set(thisclass, thisclass->priv->loc, std::string("circular reference in class hierarchy, '")
                    + thisclass->getName() + "' is an ancestor of itself");
                return -1;
            }
            thisclass->priv->scl->valid = false;
            if (thisclass->priv->loc) {
                parse_error(*thisclass->priv->loc, "circular reference in class hierarchy, '%s' is an ancestor of itself",
                    thisclass->getName());
            }
            return -1;
        }
        ++i;
    }

    // append to the end of the list
    append(qc, is_virtual);

    return 0;
}

void BCSMList::execDestructors(QoreObject* o, RuntimeConfig& rc, ExceptionSink* xsink) const {
    View v = view();
    for (const_reverse_iterator i = v.rbegin(), e = v.rend(); i != e; ++i) {
        //printd(5, "BCSMList::execDestructors() %s::destructor() o: %p virt: %s (subclass %s)\n", i->first->getName(), o, i->second ? "true" : "false", o->getClass()->getName());
        if (!i->second)
            i->first->priv->execBaseClassDestructor(o, rc, xsink);
    }
}

void BCSMList::execSystemDestructors(QoreObject* o, RuntimeConfig& rc, ExceptionSink* xsink) const {
    View v = view();
    for (const_reverse_iterator i = v.rbegin(), e = v.rend(); i != e; ++i) {
        //printd(5, "BCSMList::execSystemDestructors() %s::destructor() o: %p virt: %s (subclass %s)\n", i->first->getName(), o, i->second ? "true" : "false", o->getClass()->getName());
        if (!i->second)
            i->first->priv->execBaseClassSystemDestructor(o, rc, xsink);
    }
}

void BCSMList::execCopyMethods(QoreObject* self, QoreObject* old, RuntimeConfig& rc, ExceptionSink* xsink) const {
    execCopyMethodsImpl<false>({}, self, old, rc, xsink);
}

void BCSMList::execCopyMethods(LexicalSemanticPolicy policy, QoreObject* self, QoreObject* old,
        RuntimeConfig& rc, ExceptionSink* xsink) const {
    execCopyMethodsImpl<true>(policy, self, old, rc, xsink);
}

template <bool Lexical>
void BCSMList::execCopyMethodsImpl(LexicalSemanticPolicy policy, QoreObject* self, QoreObject* old,
        RuntimeConfig& rc, ExceptionSink* xsink) const {
    View v = view();
    for (const_iterator i = v.begin(), e = v.end(); i != e; ++i) {
        if (!i->second) {
            if constexpr (Lexical) {
                i->first->priv->execBaseClassCopy(policy, self, old, rc, xsink);
            } else {
                i->first->priv->execBaseClassCopy(self, old, rc, xsink);
            }
            if (xsink->isEvent())
                break;
        }
    }
}

const QoreClass* BCSMList::getClass(qore_classid_t cid) const {
    View v = view();
    for (const_iterator i = v.begin(), e = v.end(); i != e; ++i) {
        if (i->first->getID() == cid)
            return i->first;
    }
    return nullptr;
}

#ifdef DEBUG
std::atomic<int64> qore_class_hierarchy_steps{0};
#endif

void BCSMList::resolveCopy(std::vector<QoreClass*>& released) {
    View v = view();
    if (v.empty()) {
        return;
    }
    // a new block with the new copies is published, as the list can be read by other threads (qore#7614); the
    // references of the replaced entries are released by the caller
    released.reserve(released.size() + v.size());
    retired.reserve(retired.size() + 1);
    Block* nb = Block::create(v.size());
    class_virt_pair_t* ne = nb->entries();
    for (size_t i = 0, n = v.size(); i < n; ++i) {
        assert(v[i].first->priv->new_copy);
        new (&ne[i]) class_virt_pair_t(v[i].first->priv->new_copy, v[i].second);
        qore_class_private::refClass(*ne[i].first);
        released.push_back(v[i].first);
    }
    nb->count.store(v.size(), std::memory_order_relaxed);
    publish(nb);
    // the index refers to the classes replaced here
    id_index.clear();
}

QoreClass::QoreClass() : priv(nullptr) {
}

QoreClass::QoreClass(const QoreClass& old) : priv(old.priv) {
    assert(priv->typeInfo);
    assert(priv->orNothingTypeInfo);

    // the entries of the wrapper are inserted before the references of the copy are taken: an insertion can fail
    // (std::bad_alloc), and as the destructor does not run then, there is nothing to release (qore#7841)
    // ensure atomicity when writing to qcrefs and var_ref_wrappers
    std::lock_guard<std::mutex> al(priv->dataLock());
    QORE_CLASS_COPY_FAULT_POINT();
    priv->qcrefs[this] = 1;
    try {
        QORE_CLASS_COPY_FAULT_POINT();
        priv->var_ref_wrappers.insert(this);
    } catch (...) {
        // erasing allocates nothing
        qc_ref_map_t::iterator i = priv->qcrefs.find(this);
        assert(i != priv->qcrefs.end());
        priv->qcrefs.erase(i);
        throw;
    }
    priv->pgmRef();
    // the copy shares the values of the static variables if they are still shared; a class list entry takes over the
    // reference (see qore_class_private::var_ref_wrappers)
    if (!priv->varRef()) {
        priv->var_ref_wrappers.erase(this);
    }
}

QoreClass::QoreClass(std::string&& nme, std::string&& ns_path, int64 dom)
        : priv(new qore_class_private(this, std::move(nme), std::move(ns_path), dom)) {
    assert(priv->typeInfo);
    assert(priv->orNothingTypeInfo);
}

QoreClass::QoreClass(const char* nme, const char* ns_path, int64 dom)
        : priv(new qore_class_private(this, std::string(nme), std::string(ns_path), dom)) {
    assert(priv->typeInfo);
    assert(priv->orNothingTypeInfo);
}

QoreClass::QoreClass(const char* nme, const char* ns_path, int64 dom, const QoreTypeInfo* typeInfo)
        : priv(new qore_class_private(this, std::string(nme), std::string(ns_path), dom,
        const_cast<QoreClassTypeInfo*>(reinterpret_cast<const QoreClassTypeInfo*>(typeInfo)))) {
    assert(priv->typeInfo);
    assert(priv->orNothingTypeInfo);
}

QoreClass* QoreClass::copyImport() {
    return new QoreClass;
}

QoreClass* QoreClass::copy() {
    return new QoreClass(*this);
}

QoreClass::~QoreClass() {
    // the caches of method call sites are keyed on the address of the wrapper, which another class can take once it is
    // freed (QoreCallTargetCheckCache; issue #5824)
    qore_bump_method_dispatch_epoch();
    // dereference the private data if still present
    if (priv) {
        // the registry of ancestries uses the class object of the private data: it must not refer to the class any
        // more when the class object is deleted (qore#7614)
        if (priv->cls == this) {
            // a builtin class must never be deleted directly while it is referenced; it is released (QoreClassHolder,
            // QoreNamespace): a registered subclass references every ancestor through its list of ancestors, and keeps
            // pointers to the class object of each, which deleting it would leave dangling (qore#8487)
            assert(!priv->ancestry_parent.load(std::memory_order_acquire));
            assert(!priv->data_parent.load(std::memory_order_acquire));
            priv->dropAncestryLinks();
            priv->dropDataLinks();
        }
        {
            // ensure atomicity when writing to qcrefs
            std::lock_guard<std::mutex> al(priv->dataLock());
            qc_ref_map_t::iterator i = priv->qcrefs.find(this);
            if (i != priv->qcrefs.end()) {
                // a wrapper with outstanding pointer references must not be deleted directly; it must be released
                // with qore_class_private::derefClass(), which deletes it when the last pointer reference is
                // released.  Deleting it here would leave the remaining holders (ex: objects of the class) with a
                // dangling class pointer
                assert(i->second == 1);
                priv->qcrefs.erase(i);
            }
        }

        priv->deref(true, priv->takeWrapperVarRef(*this), true, true);
    }
}

void QoreClass::setUserData(const void *n_ptr) {
   priv->setUserData(n_ptr);
}

const void *QoreClass::getUserData() const {
   return priv->getUserData();
}

void QoreClass::setManagedUserData(AbstractQoreClassUserData *n_mud) {
   priv->setManagedUserData(n_mud);
}

AbstractQoreClassUserData* QoreClass::getManagedUserData() const {
   return priv->getManagedUserData();
}

const QoreClass* QoreClass::getClass(qore_classid_t cid) const {
    if (cid == priv->classID)
        return this;
    return priv->scl ? priv->scl->sml.getClass(cid) : nullptr;
}

const QoreClass* QoreClass::getClass(qore_classid_t cid, bool& cpriv) const {
    ClassAccess access = Public;
    const QoreClass* qc = priv->getClassIntern(cid, access, true);
    cpriv = (access > Public);
    return qc;
}

const QoreClass* QoreClass::getClass(const QoreClass& qc, bool& cpriv) const {
    ClassAccess access = Public;
    const QoreClass* rv = priv->getClassIntern(*qc.priv, access, true);
    cpriv = (access > Public);
    return rv;
}

bool QoreClass::inHierarchy(const QoreClass& cls, ClassAccess& n_access) const {
    n_access = Public;
    return priv->inHierarchy(*cls.priv, n_access);
}

bool QoreClass::inHierarchyStrict(const QoreClass& cls, ClassAccess& n_access) const {
    n_access = Public;
    return priv->inHierarchyStrict(*cls.priv, n_access);
}

bool QoreClass::hasTransientMember() const {
    return priv->has_transient_member;
}

const char* QoreClass::getModuleName() const {
    return priv->getModuleName();
}

bool QoreMethod::existsVariant(const type_vec_t &paramTypeInfo) const {
    return priv->func->existsVariant(paramTypeInfo);
}

const QoreExternalMethodFunction* QoreMethod::getFunction() const {
    return reinterpret_cast<const QoreExternalMethodFunction*>(priv->func);
}

const QoreClass* qore_class_private::parseGetClass(const qore_class_private& qc, ClassAccess& n_access) const {
    n_access = Public;
    const_cast<qore_class_private*>(this)->parseResolveHierarchy();
    if (parseEqual(qc))
        return (QoreClass*)cls;
    return scl ? scl->parseGetClass(qc, n_access, true) : nullptr;
}

const QoreMethod* qore_class_private::runtimeFindCallableStaticMethod(const char* nme,
        const qore_class_private* class_ctx, ExceptionSink* xsink) const {
    if (!initialized) {
        return nullptr;
    }
    const QoreMethod* w;
    ClassAccess access;
    {
        // the namespace is used while the thread is in the Program that owns it (qore#8155)
        QoreNamespaceEntry ns_pgm_helper;
        const qore_ns_private* n = enterNamespace(ns_pgm_helper);
        // a class whose Program has been deleted has no static methods to call (qore#8592)
        if (!n && ownerDeleted()) {
            return nullptr;
        }
        ns_pgm_helper.lockRootOf(n);
        w = runtimeFindCommittedStaticMethod(nme, access, class_ctx);
        if (!w) {
            return nullptr;
        }
        // the access of the method found includes its own, as in getMethodForEval(); one test in the common case
        assert(class_ctx || access > Public || !w->isPrivate());
        if (access > Public) {
            w = runtimeFindCallableCommittedMethod(nme, w, access, class_ctx, QCCM_STATIC);
        } else {
            // a public method found through private inheritance that the context's own hierarchy overrides, as in
            // getMethodForEval() (qore#6798)
            w = runtimeCheckPublicContextOverride(nme, w, access, class_ctx);
        }
    }
    if (!class_ctx && access > Public) {
        return raiseInaccessibleMethodError(nme, w, xsink);
    }
    return w;
}

bool qore_class_private::runtimeHasCallableMethod(const char* m, int mask) const {
    if (!initialized) {
        return false;
    }
    const qore_class_private* class_ctx = runtime_get_class_if_any();
    if (class_ctx && !runtimeCheckPrivateClassAccess(class_ctx)) {
        class_ctx = nullptr;
    }

    const QoreMethod* w = nullptr;
    ClassAccess access;
    // the namespace is used while the thread is in the Program that owns it (qore#8155)
    QoreNamespaceEntry ns_pgm_helper;
    const qore_ns_private* n = enterNamespace(ns_pgm_helper);
    // a class whose Program has been deleted has no methods to call (qore#8592)
    if (!n && ownerDeleted()) {
        return false;
    }
    ns_pgm_helper.lockRootOf(n);

    if (mask & QCCM_NORMAL) {
        w = runtimeFindCommittedMethod(m, access, class_ctx);
    }

    if (!w && (mask & QCCM_STATIC)) {
        w = runtimeFindCommittedStaticMethod(m, access, class_ctx);
    }

    if (!w) {
        return false;
    }
    if (access == Public) {
        return true;
    }
    // a caller outside the class hierarchy can call the method that it calls instead (qore#6704), and code of a
    // class context the method that it can call instead of a private method of a class that it cannot access
    // (qore#6759)
    w = runtimeFindCallableCommittedMethod(m, w, access, class_ctx, mask);
    return class_ctx ? runtimeContextCanCallMethod(*w, class_ctx) : access == Public;
}

const QoreMethod* qore_class_private::runtimeFindCommittedStaticMethod(const char* nme, ClassAccess& access,
        const qore_class_private* class_ctx) const {
    access = Public;
    if (!initialized) {
        return nullptr;
    }
    if (class_ctx && class_ctx != this) {
        const QoreMethod* m = class_ctx->findLocalCommittedStaticMethod(nme);
        // a method with private:internal variants beside others only for a class that inherits the class context
        // (qore#7440)
        if (m && qore_method_private::get(*m)->getFunction()->hasPrivateInternalVariants()
                && runtimeCallsOwnMethod(*m, *class_ctx)) {
            return m;
        }
    }
    return runtimeFindCommittedStaticMethodIntern(nme, access, class_ctx);
}

const QoreMethod* qore_class_private::runtimeFindCommittedMethod(const char* nme, ClassAccess& access,
        const qore_class_private* class_ctx) const {
    access = Public;
    if (!initialized) {
        return nullptr;
    }
    if (class_ctx && class_ctx != this) {
        const QoreMethod* m = class_ctx->findLocalCommittedMethod(nme);
        // a method with private:internal variants beside others only for a class that inherits the class context
        // (qore#7440)
        if (m && qore_method_private::get(*m)->getFunction()->hasPrivateInternalVariants()
                && runtimeCallsOwnMethod(*m, *class_ctx)) {
            return m;
        }
    }
    return runtimeFindCommittedMethodIntern(nme, access, class_ctx);
}

const QoreMethod* qore_class_private::runtimeFindCommittedMethodForEval(const char* nme, ClassAccess& access,
        const qore_class_private* class_ctx) const {
    access = Public;
    if (!initialized) {
        return nullptr;
    }
    if (class_ctx && class_ctx != this) {
        const QoreMethod* m = class_ctx->findLocalCommittedMethod(nme);
        if (m) {
            const qore_method_private* meth = qore_method_private::get(*m);
            //printd(5, "qore_class_private::runtimeFindCommittedMethodForEval() '%s::%s': %p (pi: %d a: %d)\n", name.c_str(), nme, meth, meth->getFunction()->hasPrivateInternalVariants(), meth->isAbstract());
            // a method with private:internal variants beside others only on an object of a class that inherits the
            // class context: on an object of another class (a parent class of the class context), the method of the
            // object's class is called (qore#7440, qore#7463)
            if (meth->getFunction()->hasPrivateInternalVariants() && !meth->isAbstract()
                    && runtimeCallsOwnMethod(*m, *class_ctx)) {
                return m;
            }
        }
    }
    // as runtimeFindCommittedMethodIntern(), except that a private method of this class (the object's class) found
    // with a class context does not raise the access: the class context of a call is checked against the object's
    // class, so it can access its private methods (otherwise the variant search of the call refuses them as before),
    // and getMethodForEval() then does not look the method up again (qore#6759)
    const QoreMethod* m = findLocalCommittedMethod(nme);
    if (m) {
        // another copy of this class's declaration as the class context (see isClassContext()) finds the method below
        // as well
        if (class_ctx == this) {
            return m;
        }
        ClassAccess ma = m->getAccess();
        if (ma == Public) {
            return m;
        }
        if (ma == Private) {
            // as for a caller outside the hierarchy for the code of a class that sandboxed code declared, if trusted
            // code declared this class (qore#6843)
            if (!class_ctx || (class_ctx->sandbox_ctx && sandboxDeniesPrivateAccess(this, class_ctx))) {
                access = Private;
            }
            return m;
        }
        if (doRuntimeMethodAccess(m, access, ma, class_ctx)) {
            return m;
        }
    }
    if (!scl) {
        return nullptr;
    }
    // access already checked in subclasses, do not need to check again; the private:internal parent classes are
    // searched for the class context of this class, also when it is another copy of its declaration, as by
    // runtimeFindCommittedMethodIntern() (qore#6671)
    return scl->runtimeFindCommittedMethod(nme, access, class_ctx, isClassContext(class_ctx));
}

void qore_class_private::raiseDeletedOwnerMethodCall(const char* nme, ExceptionSink* xsink) const {
    xsink->raiseException("PROGRAM-ERROR", "cannot call method '%s::%s()'; the Program object that owns class '%s' "
        "has already been deleted and therefore cannot be accessed at runtime", name.c_str(), nme, name.c_str());
}

int qore_class_private::runtimeCheckObjectCallOwner(const QoreMethod& m, ExceptionSink* xsink) const {
    return runtimeCheckObjectCallOwner(m.getName(), xsink);
}

int qore_class_private::runtimeCheckObjectCallOwner(const char* nme, ExceptionSink* xsink) const {
    // as getMethodForEval(): a class held by its source Program can be called
    if (spgm.load()) {
        return 0;
    }
    // a class that its source Program has released can only be called by that Program; otherwise the namespace that
    // declared the class has been destroyed with the namespace tree of the Program that owned it
    const qore_program_id_t released = released_spgm_id.load();
    if (released) {
        const QoreProgram* current_pgm = ::getProgram();
        if (current_pgm && released == current_pgm->getProgramId()) {
            return 0;
        }
    } else if (hasNamespace() || !ns_deleted.load(std::memory_order_relaxed)) {
        return 0;
    }
    raiseDeletedOwnerMethodCall(nme, xsink);
    return -1;
}

#ifdef DEBUG
//! Debug-only: the number of method lookups of getMethodForEval() in this thread
static thread_local int64 method_eval_lookup_count = 0;

//! Debug-only: returns the number of method lookups of getMethodForEval() in this thread (qore#8162)
DLLLOCAL int64 qore_dbg_method_eval_lookup_count() {
    return method_eval_lookup_count;
}
#endif

// the checks of the context of getMethodForEval()'s lookup, for a call that a call site's cache resolved; a copy of
// the block that getMethodForEval() runs around its lookup, kept out of it so that the code of the lookup does not
// change: the two must stay the same (ir/AOTDispatchContextCheck.qtest compares the results of the calls that each
// makes)
template <typename F>
QORE_INTERN_ALWAYS_INLINE void qore_class_private::inMethodEvalContext(const char* nme, QoreProgram* pgm,
        const qore_class_private* class_ctx, bool found, ExceptionSink* xsink, F&& f) const {
    // The namespace that declared this class is destroyed with the owning Program's namespace
    // tree, while the class itself survives as long as anything still references it (an object
    // holds only a dependency reference to the Program).  There is then no Program to switch
    // into and the class data has already been cleared, so fail deterministically here rather
    // than running the method against a stale context.  The holder keeps the source Program until the thread
    // has left it (see QoreSourceProgramHolder); it is declared before the helper that enters the Program.
    QoreSourceProgramHolder source_pgm_holder(this, xsink);
    QoreProgram* source_pgm = source_pgm_holder.get();
    // once the source Program has released the class (see deleteClassData()), its namespace is destroyed with
    // it, possibly in another thread, so it is not used: the method can only be called by that Program itself
    const qore_program_id_t released = source_pgm ? 0 : released_spgm_id.load();
    QoreProgram* current_pgm = released ? getProgram() : nullptr;
    // a source Program being deleted (see QoreSourceProgramHolder::sourceDeleted()) cannot run the method either
    // the namespace is read once for the tests below, as in getMethodForEval() (qore#8155)
    const bool had_ns = !source_pgm && !released && hasNamespace();
    if (source_pgm_holder.sourceDeleted()
            || (released ? (!current_pgm || released != current_pgm->getProgramId())
                : (!source_pgm && !had_ns && ns_deleted.load(std::memory_order_relaxed)))) {
        raiseDeletedOwnerMethodCall(nme, xsink);
        return;
    }
#ifdef DEBUG
    qore_class_ns_test_hook(cls, 5);
#endif
    QoreProgram* lookup_pgm;
    if (source_pgm) {
        lookup_pgm = source_pgm;
    } else if (!had_ns) {
        lookup_pgm = pgm;
    } else {
        // the Program that owns the namespace of the class, if any, which the holder references unless it is the
        // current one: the namespace is not dereferenced, as that Program can destroy it in another thread
        // (qore#8155)
        if (!source_pgm_holder.setNamespaceProgram(this)) {
            raiseDeletedOwnerMethodCall(nme, xsink);
            return;
        }
        lookup_pgm = source_pgm_holder.get();
    }
    // Keep the owning Program alive and select its context without claiming parse ownership.
    // A module loader can own parsing while waiting for an initializer in this thread, so
    // runtime readers must only take the committed namespace's read lock, never its parse lock.
    // The lookup runs none of the Program's code: a Program that refuses runtime entry while code is parsed in
    // it is entered without its context (qore#6752), as is a Program that the isolation of the thread's trusted
    // build refuses, whose refusal is raised as getMethodForEval() raises it (qore#8174)
    bool isolation_refused = false;
    ProgramRuntimeParseAccessHelper pch(xsink, lookup_pgm ? lookup_pgm : getProgram(), true, &isolation_refused);
    if (*xsink) {
        return;
    }
    if (isolation_refused) {
        raiseIsolatedMethodLookup(nme, lookup_pgm, class_ctx, found, xsink);
        if (*xsink) {
            return;
        }
    }
    f();
}

QORE_INTERN_ALWAYS_INLINE void qore_class_private::handOverDispatchEntry(QoreMethodDispatchEntry& entry,
        const QoreMethod& w, QoreProgram* explicit_pgm_ctx, bool lookup) {
    assert(entry.pgm_entry.isEntered());
    // Keep the entry for the immediately following call only when qore_get_method_pgm_context() will return the
    // exact same Program that lookup entered and that Program allowed runtime entry; otherwise release it now so
    // we never leave pending_program_entry active or an unrelated Program entered across the call.
    bool keep = entry.pgm_entry.hasContext();
    if (keep) {
        QoreProgram* entered = entry.pgm_entry.getProgram();
        if (!qore_check_pgm_context(entered)) {
            keep = false;
        } else {
            const qore_class_private* method_cls = get(*w.getClass());
            QoreProgram* m_spgm = method_cls->spgm.load();
            if (m_spgm) {
                keep = (m_spgm == entered);
            } else if (explicit_pgm_ctx) {
                keep = (explicit_pgm_ctx == entered);
            } else if (method_cls->released_spgm_id.load()) {
                keep = false;
            } else {
                // the namespace is not dereferenced (qore#8155)
                QoreProgram* m_nspgm = method_cls->getNamespaceProgram();
                keep = (m_nspgm == entered);
            }
        }
    }
#ifdef DEBUG
    // the hook of dbg_force_keep_next_pending_program_entry(), which applies to the next getMethodForEval() (qore#8207)
    if (lookup && !keep && qore_dbg_keep_pending_entry.exchange(false, std::memory_order_acq_rel)) {
        keep = true;
    }
#else
    (void)lookup;
#endif
    if (keep) {
        entry.pgm_entry.activate();
    } else {
        entry.release();
    }
}

const QoreMethod* qore_class_private::getMethodForEval(const char* nme, QoreProgram* pgm,
        const qore_class_private* class_ctx, ExceptionSink* xsink,
        QoreMethodDispatchEntry* dispatch_entry, QoreProgram* explicit_pgm_ctx) const {
    if (!initialized) {
        return nullptr;
    }
#ifdef DEBUG
    ++method_eval_lookup_count;
#endif

    //printd(5, "qore_class_private::getMethodForEval() %s::%s() %s call attempted\n", name.c_str(), nme, runtimeCheckPrivateClassAccess() ? "external" : "internal" );

    const QoreMethod* w;
    ClassAccess access;
    // the access error is raised after the lookup, in the context of the caller's Program, whose classes decide how
    // the error names the class (see memberDiagnosticName(); qore#7626), and without the lookup's namespace lock
    bool inaccessible = false;

    //printd(5, "qore_class_private::getMethodForEval() %s::%s() class_ctx: %p %s\n", name.c_str(), nme, class_ctx, class_ctx ? class_ctx->name.c_str() : "n/a");

    // If the caller supplied a dispatch_entry, use its holder and Program entry so the immediately following method
    // call can adopt the entry instead of entering the target Program a second time (qore#8207).
    std::optional<QoreMethodDispatchEntry> local_entry;
    if (!dispatch_entry) {
        local_entry.emplace(xsink);
    }
    QoreMethodDispatchEntry& entry = dispatch_entry ? *dispatch_entry : *local_entry;

    {
        // the checks of this block up to the lookup are made by inMethodEvalContext() as well, for the calls that a
        // call site's cache resolved: the two must stay the same (ir/AOTDispatchContextCheck.qtest)
        // The namespace that declared this class is destroyed with the owning Program's namespace
        // tree, while the class itself survives as long as anything still references it (an object
        // holds only a dependency reference to the Program).  There is then no Program to switch
        // into and the class data has already been cleared, so fail deterministically here rather
        // than running the method against a stale context.  The holder keeps the source Program until the thread
        // has left it (see QoreSourceProgramHolder); it is declared before the helper that enters the Program.
        entry.source_pgm_holder.set(this);
        QoreProgram* source_pgm = entry.source_pgm_holder.get();
        // once the source Program has released the class (see deleteClassData()), its namespace is destroyed with
        // it, possibly in another thread, so it is not used: the method can only be called by that Program itself
        const qore_program_id_t released = source_pgm ? 0 : released_spgm_id.load();
        QoreProgram* current_pgm = released ? getProgram() : nullptr;
        // a source Program being deleted (see QoreSourceProgramHolder::sourceDeleted()) cannot run the method either
        // the namespace is read once for the tests below: a class with none (a pseudo-class, for example) pays one test
        const bool had_ns = !source_pgm && !released && hasNamespace();
        if (entry.source_pgm_holder.sourceDeleted()
                || (released ? (!current_pgm || released != current_pgm->getProgramId())
                    : (!source_pgm && !had_ns && ns_deleted.load(std::memory_order_relaxed)))) {
            // the error is raised before the entry is released, as the source Program reference released with it
            // can be the last one (qore#8207)
            raiseDeletedOwnerMethodCall(nme, xsink);
            entry.release();
            return nullptr;
        }
#ifdef DEBUG
        qore_class_ns_test_hook(cls, 5);
#endif
        QoreProgram* lookup_pgm;
        if (source_pgm) {
            lookup_pgm = source_pgm;
        } else if (!had_ns) {
            lookup_pgm = pgm;
        } else {
            // the Program that owns the namespace of the class, if any, which the entry's holder references unless it
            // is the current one: the namespace is not dereferenced, as that Program can destroy it in another thread
            // (qore#8155)
            if (!entry.source_pgm_holder.setNamespaceProgram(this)) {
                raiseDeletedOwnerMethodCall(nme, xsink);
                entry.release();
                return nullptr;
            }
            lookup_pgm = entry.source_pgm_holder.get();
        }
        // Keep the owning Program alive without claiming parse ownership or switching the thread's Program context
        // (lookup runs none of the Program's code).  A module loader can own parsing while waiting for an initializer
        // in this thread, so runtime readers must only take the committed namespace's read lock, never its parse lock.
        // A Program that refuses runtime entry while code is parsed in it is entered without runtime context
        // (qore#6752), and is not handed off to the call; so is a Program that the isolation of the thread's trusted
        // build refuses, whose refusal is raised below unless the call goes to a pseudo-method (qore#8174)
        QoreProgram* entry_pgm = lookup_pgm ? lookup_pgm : getProgram();
        bool isolation_refused = false;
        if (entry.pgm_entry.enter(entry_pgm, source_pgm, &isolation_refused)) {
            entry.release();
            return nullptr;
        }
        // a lookup that fails or is refused releases the entry when it returns, after the namespace read lock below:
        // the error is raised while the entry and the source Program reference are held, as it reads the Program and
        // the class, and the reference released with the entry can be the last one, whose release clears the Program
        // (qore#8174, qore#8207)
        QoreMethodDispatchEntryReleaser failed_lookup_release;
        // the namespace is used while the thread is in the Program that owns it, which is the Program entered above
        // unless the class is the import copy of a class of another Program (qore#8155)
        QoreNamespaceEntry ns_pgm_helper;
        const qore_ns_private* n = enterNamespace(ns_pgm_helper, lookup_pgm);
        // the namespace can have been destroyed with the Program that owned it after it was tested above: the call is
        // refused, as it would have been then
        if (had_ns && !n && ns_deleted.load(std::memory_order_acquire)) {
            failed_lookup_release.set(entry);
            raiseDeletedOwnerMethodCall(nme, xsink);
            return nullptr;
        }
        ns_pgm_helper.lockRootOf(n);

        if (!(w = runtimeFindCommittedMethodForEval(nme, access, class_ctx))
            && !(w = runtimeFindCommittedStaticMethod(nme, access, class_ctx))) {
            failed_lookup_release.set(entry);
            if (isolation_refused) {
                return raiseIsolatedMethodLookup(nme, entry_pgm, class_ctx, false, xsink);
            }
            return nullptr;
        }
        if (isolation_refused) {
            // the refused entry has no context and is never handed off
            failed_lookup_release.set(entry);
            return raiseIsolatedMethodLookup(nme, entry_pgm, class_ctx, true, xsink);
        }
        // the access of the method found includes its own: a private method has it as well (it is private when all
        // its variants are, see QoreMethod::isPrivate())
        assert(class_ctx || access > Public || !w->isPrivate());
        // a caller outside the class hierarchy calls the method that it can call, as the parse-time lookup finds it
        // (qore#6704), and code of a class context the method that it can call (qore#6759); one test in the common
        // case
        if (access > Public) {
            if (!class_ctx) {
                w = runtimeFindCallableCommittedMethod(nme, w, access, class_ctx);
                // a method that the caller cannot call: no method of the name can be called from outside the class
                // hierarchy
                if (access > Public) {
                    inaccessible = true;
                }
            } else {
                // a private method of the class context itself or of the object's class does not raise the access
                // (see runtimeFindCommittedMethodForEval()): the common case of a private method called in its class
                // hierarchy, such as the implementation of a private abstract method, is not looked up again
                w = runtimeFindCallableCommittedMethod(nme, w, access, class_ctx);
                // the code of a class that sandboxed code declared cannot call a private method of a class that
                // trusted code declared, as from outside the class hierarchy (qore#6843)
                if (class_ctx->sandbox_ctx && w->getAccess() == Private
                        && sandboxDeniesPrivateAccess(get(*w->getClass()), class_ctx)) {
                    inaccessible = true;
                }
                // nor a public method that the object's class reaches only through the private inheritance of a
                // class that trusted code declared
                if (class_ctx->sandbox_ctx && access > Public && w->getAccess() == Public
                        && sandboxPathAccess(*get(*w->getClass()), false) == 1) {
                    inaccessible = true;
                }
            }
        } else {
            // a public method found through private inheritance that the context's own hierarchy overrides
            // (qore#6798)
            w = runtimeCheckPublicContextOverride(nme, w, access, class_ctx);
        }
    }

    // the errors below are raised while the entry and the source Program reference are held, as they read the class
    // and the method, and the reference released with the entry can be the last one, whose release clears the Program
    // (qore#8207)
    if (inaccessible) {
        raiseInaccessibleMethodError(nme, w, xsink);
        entry.release();
        return nullptr;
    }

    //printd(5, "QoreClass::getMethodForEval() %s::%s() found method %p class %s\n", name.c_str(), nme, w, w->getClassName());

    // check for illegal explicit call: the constructor or destructor of the class that declares the method, which
    // can be a base class of this class, as for a destructor that only a base class declares (qore#6783)
    if (qore_class_private::isConstructorOrDestructor(*w)) {
        xsink->raiseException("ILLEGAL-EXPLICIT-METHOD-CALL", "explicit calls to ::%s() methods are not allowed", nme);
        entry.release();
        return nullptr;
    }

    if (dispatch_entry && entry.pgm_entry.isEntered()) {
        handOverDispatchEntry(entry, *w, explicit_pgm_ctx, true);
    }

    return w;
}

const QoreMethod* qore_class_private::raiseIsolatedMethodLookup(const char* nme, QoreProgram* lookup_pgm,
        const qore_class_private* class_ctx, bool found, ExceptionSink* xsink) const {
    assert(lookup_pgm);
    // a call by name that goes to a pseudo-method of <object>: no method of the name, and no member of the name
    // declared in the class, which the call could call instead if it holds code (qore_eval_missing_method(); the
    // member's value is not read here, so a member of the name is refused whatever it holds); the pseudo-methods are
    // builtin code of no Program that runs in the caller's context and reads what the operators on the object read,
    // which no isolation refuses, so the call is made as the same call outside the build makes it (qore#8174)
    if (!found) {
        QoreClass* qc = nullptr;
        const qore_class_private* member_class_ctx = class_ctx;
        if (pseudo_classes_find_method(NT_OBJECT, nme, qc) && !runtimeGetCallableMemberInfo(nme, member_class_ctx)) {
            return nullptr;
        }
    }
    // anything else (a method of the class, a member of the name, methodGate() or no target) is refused as the
    // entry into the Program refuses it (qore#6536); it is refused also if the isolation of the Program no longer
    // refuses it now, as the lookup was made without its context
    if (!qore_sandbox_check_program_isolation(lookup_pgm, xsink, "accessing a Program")) {
        xsink->raiseException("SANDBOX-ISOLATION-ERROR", "accessing a Program: a Program of another isolation "
            "domain cannot be used in a trusted build that sandboxed code called");
    }
    return nullptr;
}

bool qore_class_private::enterMethodEvalContext(const char* nme, QoreProgram* pgm,
        const qore_class_private* class_ctx, bool found, ExceptionSink* xsink) const {
    // the common case: the Program of the lookup is the current one, which inMethodEvalContext() neither checks nor
    // enters: a class whose source Program is the current one, or a class without one (a builtin class) whose
    // namespace's Program is the current one or none
    // the source Program's deletion (QoreSourceProgramHolder::sourceDeleted()) is not tested here, as the uncached
    // call does not test it for the current Program either: getSourceProgramForCallImpl() returns the current Program
    // before it looks at its reference count.  Code runs in a Program being deleted only in the thread that deletes
    // it (destructors during its teardown, see qore_program_torn_down_by_current_thread()), which runs the code of
    // its classes by design; another thread in the Program holds a thread count, which the deletion waits for before
    // it clears anything (qore_program_private::waitForTerminationAndClear(): waitForAllThreadsToTerminateIntern())
    QoreProgram* current = getProgram();
    if (QoreProgram* source = spgm.load()) {
        if (source == current) {
            return true;
        }
    } else if (!released_spgm_id.load() && hasNamespace()) {
        // the namespace is not dereferenced (qore#8155)
        QoreProgram* lookup_pgm = getNamespaceProgram();
        if (!lookup_pgm || lookup_pgm == current) {
            return true;
        }
    }
    bool entered = false;
    inMethodEvalContext(nme, pgm, class_ctx, found, xsink, [&entered]() { entered = true; });
    return entered;
}

bool qore_class_private::methodEvalContextNsIsCurrent(const QoreProgram* current) const {
    // as enterMethodEvalContext() for a class without a source Program
    if (released_spgm_id.load() || !hasNamespace()) {
        return false;
    }
    // the namespace is not dereferenced (qore#8155)
    QoreProgram* lookup_pgm = getNamespaceProgram();
    return !lookup_pgm || lookup_pgm == current;
}

bool qore_class_private::enterMethodEvalContext(const char* nme, QoreProgram* pgm,
        const qore_class_private* class_ctx, const QoreMethod& w, QoreMethodDispatchEntry& entry,
        ExceptionSink* xsink) const {
    // the checks of the block of getMethodForEval() around its lookup, with its entry of the Program, which is
    // handed over to the call as the lookup hands it over (qore#8207, qore#8383)
    entry.source_pgm_holder.set(this);
    QoreProgram* source_pgm = entry.source_pgm_holder.get();
    const qore_program_id_t released = source_pgm ? 0 : released_spgm_id.load();
    QoreProgram* current_pgm = released ? getProgram() : nullptr;
    // the namespace is read once for the tests below, as in getMethodForEval() (qore#8155)
    const bool had_ns = !source_pgm && !released && hasNamespace();
    if (entry.source_pgm_holder.sourceDeleted()
            || (released ? (!current_pgm || released != current_pgm->getProgramId())
                : (!source_pgm && !had_ns && ns_deleted.load(std::memory_order_relaxed)))) {
        // the error is raised before the entry is released, as the source Program reference released with it can be
        // the last one (qore#8207), as in getMethodForEval()
        raiseDeletedOwnerMethodCall(nme, xsink);
        entry.release();
        return false;
    }
#ifdef DEBUG
    qore_class_ns_test_hook(cls, 5);
#endif
    QoreProgram* lookup_pgm;
    if (source_pgm) {
        lookup_pgm = source_pgm;
    } else if (!had_ns) {
        lookup_pgm = pgm;
    } else {
        // the Program that owns the namespace of the class, if any, which the entry's holder references unless it is
        // the current one: the namespace is not dereferenced (qore#8155)
        if (!entry.source_pgm_holder.setNamespaceProgram(this)) {
            raiseDeletedOwnerMethodCall(nme, xsink);
            entry.release();
            return false;
        }
        lookup_pgm = entry.source_pgm_holder.get();
    }
    QoreProgram* entry_pgm = lookup_pgm ? lookup_pgm : getProgram();
    bool isolation_refused = false;
    if (entry.pgm_entry.enter(entry_pgm, source_pgm, &isolation_refused)) {
        entry.release();
        return false;
    }
    if (isolation_refused) {
        // a method is always refused (raiseIsolatedMethodLookup()); raised with the entry held, as the lookup raises
        // it: the refused entry has no context and is never handed off
        QoreMethodDispatchEntryReleaser refused_release;
        refused_release.set(entry);
        raiseIsolatedMethodLookup(nme, entry_pgm, class_ctx, true, xsink);
        return false;
    }
    if (entry.pgm_entry.isEntered()) {
        handOverDispatchEntry(entry, w, nullptr);
    }
    return true;
}

QoreValue qore_class_private::evalFoundMethod(const QoreMethod& w, QoreObject* self, const char* nme,
        const QoreListNode* args, const qore_class_private* class_ctx, RuntimeConfig& rc,
        ExceptionSink* xsink) const {
    assert(self);
    qore_object_private* self_priv = qore_object_private::get(*self);
    // a deleted object, and a class that getMethodForEval() does not look up, are called as evalMethod() calls them
    // (see evalMethodImpl())
    if (self_priv->status == OS_DELETED || !initialized) {
        return evalMethod(self, nme, args, class_ctx, rc, xsink);
    }
    // the checks of the context of evalMethod()'s lookup
    if (!enterMethodEvalContext(nme, self_priv->pgm, class_ctx, true, xsink)) {
        return QoreValue();
    }
    // as evalMethodImpl() calls the method that it finds
    if (qore_method_private::get(w)->static_flag) {
        return qore_method_private::evalStaticOnObject<false>({}, w, xsink, rc, self, args, class_ctx, nullptr,
            nullptr);
    }
    return qore_method_private::evalWithPolicy<false>({}, w, xsink, rc, self, args, class_ctx, nullptr, nullptr,
        nullptr);
}

QoreValue qore_class_private::evalFoundMethodGivenArgs(const QoreMethod& w, QoreObject* self, const char* nme,
        QoreListNode* args, const qore_class_private* class_ctx, RuntimeConfig& rc, ExceptionSink* xsink) const {
    assert(self);
    qore_object_private* self_priv = qore_object_private::get(*self);
    // see evalFoundMethod() and evalMethodGivenArgs()
    if (self_priv->status == OS_DELETED || !initialized) {
        return evalMethodGivenArgs(self, nme, args, class_ctx, rc, xsink, nullptr);
    }
    if (!enterMethodEvalContext(nme, self_priv->pgm, class_ctx, true, xsink)) {
        return QoreValue();
    }
    // as evalMethodGivenArgs() calls the method that it finds
    return qore_method_private::evalGivenArgs(w, xsink, rc, self, args, class_ctx, nullptr);
}

const QoreMethod* qore_class_private::raiseInaccessibleMethodError(const char* nme, const QoreMethod* w,
        ExceptionSink* xsink) const {
    // check for illegal explicit call first, as for a method that can be called
    if (w == constructor || w == destructor) {
        xsink->raiseException("ILLEGAL-EXPLICIT-METHOD-CALL", "explicit calls to ::%s() methods are not allowed", nme);
    } else if (w->isPrivate()) {
        // the class is named as in the member diagnostics: by its path when another class has its name (qore#7626)
        xsink->raiseException("METHOD-IS-PRIVATE", "%s::%s() is private and cannot be accessed externally",
            memberDiagnosticName(), nme);
    } else {
        xsink->raiseException("BASE-CLASS-IS-PRIVATE", "%s() is a method of a privately-inherited class %s", nme,
            memberDiagnosticName());
    }
    return nullptr;
}

bool qore_class_private::computeOverridesPrivateParentMethod() const {
    bool rv = false;
    if (scl) {
        // a hierarchy not known completely may override a private method: the conservative answer is not cached, so
        // it is computed again at each lookup (a hierarchy known completely is cached)
        if (!scl->sml_complete) {
            return true;
        }
        BCSMList::View sv = scl->sml.view();
        for (auto i = sv.begin(), e = sv.end(); !rv && i != e; ++i) {
            const qore_class_private& p = *i->first->priv;
            for (const hm_method_t* map : {&p.hm, &p.shm}) {
                for (auto& mi : *map) {
                    const QoreMethod* m = mi.second;
                    if (m->getAccess() != Private || qore_method_private::get(*m)->getFunction()->committedEmpty()
                            || isNotReferenceable(*m)) {
                        continue;
                    }
                    ClassAccess access = Public;
                    const QoreMethod* own = m->isStatic()
                        ? runtimeFindCommittedStaticMethod(mi.first.c_str(), access, this)
                        : runtimeFindCommittedMethod(mi.first.c_str(), access, this);
                    if (own && own != m) {
                        rv = true;
                        break;
                    }
                }
                if (rv) {
                    break;
                }
            }
        }
    }
    overrides_private_parent_method.store(rv ? 1 : 0, std::memory_order_relaxed);
    return rv;
}

//! returns the method that code of the class context calls in place of the method \a w found by a run-time lookup in
//! the class \a cls (the object's class) if the context's own hierarchy overrides \a w, otherwise nullptr (qore#6798)
/** \a w is a private method, or a public method found through private inheritance.  As
    parse_find_context_override(), qore_class_private::parseFindContextPublicOverride() and
    qore_class_private::parseFindContextCallableMethod() at parse time: the lookup of
    qore_class_private::runtimeFindContextCallableCommittedMethod(), skipping the private methods of the context's
    parent classes that the method that code of the class context calls on an object of its own class overrides, and a
    public method \a w that it overrides and that a caller outside the class hierarchy does not call.  The access of
    the method returned is set in \a found_access.  The result depends only on the committed hierarchies of \a cls and
    of the class context, which do not change, and on \a w, so runtime_find_context_override() caches it
*/
static const QoreMethod* runtime_find_context_override_intern(const qore_class_private& cls, const char* nme,
        const QoreMethod* w, const qore_class_private* class_ctx, ClassAccess& found_access) {
    // the special methods are not looked up further, as by runtimeFindPublicCommittedMethod()
    if (!strcmp(nme, "constructor") || !strcmp(nme, "destructor") || !strcmp(nme, "copy")) {
        return nullptr;
    }
    bool is_static = w->isStatic();
    const QoreMethod* skip_public = nullptr;
    if (w->getAccess() == Public) {
        // a public method found through private inheritance: not skipped if a caller outside the class hierarchy
        // calls it as well, through a public path
        if (!context_may_override(cls, w, class_ctx)
                || cls.runtimeFindPublicCommittedMethod(nme, is_static ? QCCM_STATIC : QCCM_NORMAL) == w) {
            return nullptr;
        }
        skip_public = w;
    } else if (!context_may_override(cls, w, class_ctx)) {
        return nullptr;
    }
    ClassAccess own_access = Public;
    const QoreMethod* ctx_own = is_static ? class_ctx->runtimeFindCommittedStaticMethod(nme, own_access, class_ctx)
        : class_ctx->runtimeFindCommittedMethod(nme, own_access, class_ctx);
    if (!ctx_own || ctx_own == w) {
        return nullptr;
    }
    ClassAccess a = Public;
    const QoreMethod* m = runtime_find_local_committed_method(cls, nme, is_static);
    const QoreMethod* cw = nullptr;
    // the object's class is not the class context (see context_may_override())
    LookupVisit r = runtime_context_method_visit(cls, m, class_ctx, ctx_own, skip_public);
    if (r == LookupVisit::Found) {
        a = m->getAccess();
        cw = m;
    } else if (r == LookupVisit::Descend && cls.scl) {
        cw = is_static
            ? lookup_walk<RuntimeFindContextCallableMethodLookup<true>, const char*, ClassAccess&,
                const qore_class_private*, bool, const QoreMethod*, const QoreMethod*>(*cls.scl, nme, a, class_ctx,
                false, ctx_own, skip_public)
            : lookup_walk<RuntimeFindContextCallableMethodLookup<false>, const char*, ClassAccess&,
                const qore_class_private*, bool, const QoreMethod*, const QoreMethod*>(*cls.scl, nme, a, class_ctx,
                false, ctx_own, skip_public);
    }
    if (cw) {
        found_access = a;
    }
    return cw;
}

//! returns the method that code of the class context calls in place of the method \a w found by a run-time lookup in
//! the class \a cls (the object's class) if the context's own hierarchy overrides \a w, otherwise \a w (qore#6798)
/** See runtime_find_context_override_intern(), whose result is cached in the class \a cls for the class context and
    \a w (ContextOverrideNode), also when \a w is called: the lookup is not repeated for each call.  Not inlined:
    called only for such a method of another class found in a hierarchy with a diamond

    The nodes of the cache are immutable once published: a thread that does not find the node of the class context and
    of \a w computes the result and publishes a new node at the head of the chain with a compare-and-swap; when
    threads publish nodes for the same key at the same time, the one that sees the node of another one first returns
    its result, which is the same
*/
static QORE_INTERN_NOINLINE const QoreMethod* runtime_find_context_override(const qore_class_private& cls,
        const char* nme, const QoreMethod* w, ClassAccess& access, const qore_class_private* class_ctx) {
    assert(w && class_ctx);
    assert(!strcmp(nme, w->getName()));
    // a class context that overrides no private method of its parent classes, the common case, is checked once (see
    // runtimeOverridesPrivateParentMethod()), before the cache
    if (w->getAccess() != Public && !class_ctx->runtimeOverridesPrivateParentMethod()) {
        return w;
    }
    // the class context is live (it is the running code's class or the context given to a call), so its serial can
    // be read; a node of a class context that has been freed never matches
    uint64_t ctx_serial = class_ctx->getInstanceSerial();
    ContextOverrideNode* head = cls.context_override_head.load(std::memory_order_acquire);
    for (ContextOverrideNode* n = head; n; n = n->next) {
        if (n->ctx_serial == ctx_serial && n->w == w) {
            if (!n->rv) {
                return w;
            }
            access = n->access;
            return n->rv;
        }
    }
    ClassAccess found_access = Public;
    const QoreMethod* rv = runtime_find_context_override_intern(cls, nme, w, class_ctx, found_access);
    // cached once the hierarchy of the class is known completely; it does not change then
    if (cls.scl && cls.scl->smlComplete()) {
        std::unique_ptr<ContextOverrideNode> node(new ContextOverrideNode{ctx_serial, w, rv, found_access, head});
        while (true) {
            if (cls.context_override_head.compare_exchange_weak(node->next, node.get(), std::memory_order_acq_rel,
                    std::memory_order_acquire)) {
                node.release();
                break;
            }
            // node->next is the current head: another thread may have published the node of the same key among the
            // nodes added since the head that was read, with the same result; nodes are not removed while the class
            // can be called
            bool found = false;
            for (ContextOverrideNode* n = node->next; n != head; n = n->next) {
                if (n->ctx_serial == ctx_serial && n->w == w) {
                    found = true;
                    break;
                }
            }
            if (found) {
                break;
            }
            head = node->next;
        }
    }
    if (!rv) {
        return w;
    }
    access = found_access;
    return rv;
}

const QoreMethod* qore_class_private::runtimeFindPublicContextOverride(const char* nme, const QoreMethod* w,
        ClassAccess& access, const qore_class_private* class_ctx) const {
    assert(w && class_ctx);
    return w->getAccess() == Public ? runtime_find_context_override(*this, nme, w, access, class_ctx) : w;
}

const QoreMethod* qore_class_private::runtimeFindCallableCommittedMethod(const char* nme, const QoreMethod* w,
        ClassAccess& access, const qore_class_private* class_ctx, int mask) const {
    assert(w && access > Public);
    if (!class_ctx) {
        if (const QoreMethod* pw = runtimeFindPublicCommittedMethod(nme, mask)) {
            access = Public;
            return pw;
        }
        return w;
    }
    if (runtimeContextCanCallMethod(*w, class_ctx)) {
        // a private method of one of the context's parent classes, or a public method of one found through private
        // inheritance, that its own hierarchy overrides is not called; only in a hierarchy with a diamond can the
        // lookup find it before the class context (qore#6798)
        return (scl && !scl->diamond_free) ? runtime_find_context_override(*this, nme, w, access, class_ctx) : w;
    }
    // the special methods are not looked up further, as by runtimeFindPublicCommittedMethod()
    if (!strcmp(nme, "constructor") || !strcmp(nme, "destructor") || !strcmp(nme, "copy")) {
        return w;
    }
    // the first method of the name that the class context can call: a normal method, then a static method, as the
    // lookups search them; otherwise the method found, whose call raises the error that it raised before
    for (bool is_static : {false, true}) {
        if (!(mask & (is_static ? QCCM_STATIC : QCCM_NORMAL))) {
            continue;
        }
        ClassAccess a = Public;
        if (const QoreMethod* cw = runtimeFindContextCallableCommittedMethod(nme, a, class_ctx, is_static)) {
            // the method that the class context calls in place of the method found, if its own hierarchy overrides
            // it, as for a method found first (qore#6798)
            if (scl && !scl->diamond_free) {
                cw = runtime_find_context_override(*this, nme, cw, a, class_ctx);
            }
            access = a;
            return cw;
        }
    }
    return w;
}

bool qore_class_private::runtimeContextCanCallMethod(const QoreMethod& m, const qore_class_private* class_ctx) {
    assert(class_ctx);
    // a private:internal method is found only from its own class; a private method of a class that trusted code
    // declared is private:internal for the code of a class that sandboxed code declared (qore#6843)
    return m.getAccess() == Public || (runtimeCheckPrivateClassAccess(*m.getClass(), class_ctx)
        && !(class_ctx->sandbox_ctx && sandboxDeniesPrivateAccess(get(*m.getClass()), class_ctx)));
}

const QoreMethod* qore_class_private::runtimeFindContextCallableCommittedMethod(const char* nme,
        ClassAccess& access, const qore_class_private* class_ctx, bool is_static) const {
    assert(class_ctx);
    access = Public;
    if (!initialized) {
        return nullptr;
    }
    const QoreMethod* m = runtime_find_local_committed_method(*this, nme, is_static);
    bool own = isClassContext(class_ctx);
    if (m && own) {
        return m;
    }
    LookupVisit r = runtime_context_method_visit(*this, m, class_ctx);
    if (r == LookupVisit::Found) {
        access = m->getAccess();
        return m;
    }
    if (r == LookupVisit::Skip || !scl) {
        return nullptr;
    }
    return scl->runtimeFindContextCallableCommittedMethod(nme, access, class_ctx, own, is_static);
}

const QoreMethod* qore_class_private::runtimeFindPublicCommittedMethod(const char* nme, int mask) const {
    // as the parse-time lookup, which does not resolve a call of these methods to a normal method
    if (!strcmp(nme, "constructor") || !strcmp(nme, "destructor") || !strcmp(nme, "copy")) {
        return nullptr;
    }
    for (bool is_static : {false, true}) {
        if (!(mask & (is_static ? QCCM_STATIC : QCCM_NORMAL))) {
            continue;
        }
        const QoreMethod* m = runtime_find_local_committed_method(*this, nme, is_static);
        LookupVisit r = runtime_public_method_visit(m);
        if (r == LookupVisit::Found) {
            return m;
        }
        if (r == LookupVisit::Descend && scl && (m = scl->runtimeFindPublicCommittedMethod(nme, is_static))) {
            return m;
        }
    }
    return nullptr;
}

bool qore_class_private::runtimeHierarchyMembersFinal() const {
    std::vector<const qore_class_private*> stack{this};
    std::unordered_set<const qore_class_private*> seen;
    while (!stack.empty()) {
        const qore_class_private* c = stack.back();
        stack.pop_back();
        if (!seen.insert(c).second) {
            continue;
        }
        // a class that is not initialized, frozen and reachable can still change its members, and so can a class
        // whose data are not final, whose members are built again with those of the later ancestors of a parent class
        // (qore#7701)
        if (!c->initialized || !c->members.isFrozen() || !c->isReachable() || !c->dataFinal()) {
            return false;
        }
        if (c->scl) {
            for (const BCNode* n : *c->scl) {
                if (n->sclass) {
                    stack.push_back(n->sclass->priv);
                }
            }
        }
    }
    return true;
}

void qore_class_private::runtimeBuildContextStorageMembers(const qore_class_private* storage_ctx,
        context_storage_list_t& out) const {
    out.clear();
    // the members that a class context uses on an object of this class are declared in this class (and the classes
    // that it inherits) or are private:internal members of the class context itself
    std::vector<std::pair<uint64_t, ContextStorageMember>> found;
    std::unordered_set<std::string> seen;
    auto consider = [&](const char* key) {
        if (!seen.insert(key).second) {
            return;
        }
        // as the access of the member finds it
        const QoreMemberInfo* info = runtimeGetMemberInfo(key, storage_ctx);
        if (!info || !runtimeCheckMemberAccess(info, storage_ctx)) {
            return;
        }
        const qore_class_private* member_ctx = info->getClassContext(storage_ctx);
        if (member_ctx) {
            found.push_back({info->getDeclSeq(), {key, member_ctx}});
        }
    };
    for (const auto& i : members.getList()) {
        consider(i.first);
    }
    if (storage_ctx != this) {
        for (const auto& i : storage_ctx->members.getList()) {
            consider(i.first);
        }
    }
    // the order of their declaration, whatever the order of the member maps
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    out.reserve(found.size());
    for (const auto& f : found) {
        out.push_back(f.second);
    }
}

const qore_class_private::context_storage_list_t& qore_class_private::runtimeGetContextStorageMembers(
        const qore_class_private* storage_ctx, context_storage_list_t& tmp) const {
    for (ContextStorageNode* n = context_storage_head.load(std::memory_order_acquire); n; n = n->next) {
        if (n->ctx == storage_ctx) {
            return n->list;
        }
    }
    // whether the list can be cached is decided before it is built: the members of a class in the hierarchy can be
    // built again meanwhile (qore#7701), and the list built from the old ones must not be kept
    bool cacheable = runtimeHierarchyMembersFinal();
    runtimeBuildContextStorageMembers(storage_ctx, tmp);
#ifdef DEBUG
    if (void (*hook)(const QoreClass*) = context_storage_hook.load(std::memory_order_acquire)) {
        hook(cls);
    }
#endif
    if (!cacheable) {
        return tmp;
    }
    std::unique_ptr<ContextStorageNode> node(new ContextStorageNode{storage_ctx, std::move(tmp), nullptr});
    node->next = context_storage_head.load(std::memory_order_acquire);
    // another thread can publish the node of the class context first: its list is the same
    while (!context_storage_head.compare_exchange_weak(node->next, node.get(), std::memory_order_acq_rel,
            std::memory_order_acquire)) {
        for (ContextStorageNode* n = node->next; n; n = n->next) {
            if (n->ctx == storage_ctx) {
                return n->list;
            }
        }
    }
    return node.release()->list;
}

bool qore_class_private::runtimeFindAllMembersPublic() const {
    // the members of a class that is not initialized or frozen are not known yet: they are checked one by one
    if (!initialized || !members.isFrozen()) {
        return false;
    }
    bool all_public = !members.hasInternalEntries();
    // the members declared in the class and in the classes that it inherits, checked as code outside the class's
    // hierarchy sees them
    std::vector<const qore_class_private*> stack{this};
    std::unordered_set<const qore_class_private*> seen;
    // a class that can still get members can change the result
    bool cacheable = true;
    while (all_public && !stack.empty()) {
        const qore_class_private* c = stack.back();
        stack.pop_back();
        if (!seen.insert(c).second) {
            continue;
        }
        // a class whose data are not final gets the members of later ancestors (qore#7701)
        cacheable = cacheable && c->isReachable() && c->dataFinal();
        for (const auto& i : c->members.getList()) {
            if (runtimeIsPrivateMemberIntern(i.first, true)) {
                all_public = false;
                break;
            }
        }
        if (c->scl) {
            for (const BCNode* n : *c->scl) {
                if (n->sclass) {
                    stack.push_back(n->sclass->priv);
                }
            }
        }
    }
    // cached only once no member can be added any more to a class that was checked (see addMemberApi())
    if (cacheable) {
        runtime_all_members_public.store(all_public ? 1 : 0, std::memory_order_release);
    }
    return all_public;
}

bool qore_class_private::runtimeIsPrivateMemberIntern(const char* str, bool toplevel) const {
    if (!initialized) {
        return false;
    }

    QoreMemberInfo* info = members.find(str);
    if (info && (toplevel || !info->isLocalInternal())) {
        ClassAccess ma = info->getAccess();
        return ma > Public;
    }

    return !scl ? false : scl->runtimeIsPrivateMember(str, toplevel);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreValue qore_class_private::evalMethodGateImpl(LexicalSemanticPolicy policy, QoreObject* self, const char* nme, const QoreListNode* args, ExceptionSink* xsink,
        bool given_args) const {
    printd(5, "qore_class_private::evalMethodGate() method: %s args: %p\n", nme, args);

    ReferenceHolder<QoreListNode> args_holder(xsink);

    // build new argument list
    if (given_args) {
        // the evaluated list that the caller gave, whose reference is taken over
        assert(args && args->is_unique());
        args_holder = const_cast<QoreListNode*>(args);
    } else if (args) {
        if (args->needs_eval()) {
            args_holder = args->evalList(xsink);
        } else {
            args_holder = args->copy();
        }
        if (*xsink) {
            return QoreValue();
        }
    } else {
        args_holder = new QoreListNode(autoTypeInfo);
    }

    if (gate_access) {
        args_holder->insert(runtimeCheckPrivateClassAccess() ? true : false, nullptr);
    }

    args_holder->insert(new QoreStringNode(nme), nullptr);

    return qore_method_private::evalWithPolicy<Lexical>(policy, *methodGate, xsink,
        rc_get_current_ref(), self, *args_holder);
}

QoreValue qore_class_private::evalMethodGate(QoreObject* self, const char* nme, const QoreListNode* args, ExceptionSink* xsink) const {
    return evalMethodGateImpl<false>({}, self, nme, args, xsink);
}

QoreValue qore_class_private::evalMethodGate(LexicalSemanticPolicy policy, QoreObject* self, const char* nme, const QoreListNode* args, ExceptionSink* xsink) const {
    return evalMethodGateImpl<true>(policy, self, nme, args, xsink);
}

void qore_class_private::execMemberNotification(QoreObject* self, const char* mem, ExceptionSink* xsink) const {
    // cannot run this method when executing from within the class
    assert((cls != getStackClass()));
    //printd(5, "qore_class_private::execMemberNotification() member: %s\n", mem);
    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
    args->push(new QoreStringNode(mem), nullptr);
    self->evalMethod(*memberNotification, *args, xsink).discard(xsink);
}

bool QoreClass::isPrivateMember(const char* str) const {
    return priv->runtimeIsPrivateMemberIntern(str, true);
}

bool QoreClass::hasPublicMembersInHierarchy() const {
    return priv->has_public_memdecl.load(std::memory_order_relaxed);
}

//! refuses a constructor call of a class whose owning Program has been deleted, as a direct call (qore#8086)
static int qore_check_constructor_deleted_owner(const QoreClass& cls, ExceptionSink* xsink) {
    const QoreMethod* ctor = cls.getConstructor();
    return ctor ? qore_check_method_deleted_owner(*ctor, xsink) : 0;
}

QoreObject* QoreClass::execConstructor(const QoreListNode* args, ExceptionSink* xsink) const {
    if (qore_check_constructor_deleted_owner(*this, xsink)) {
        return nullptr;
    }
    RuntimeConfig& rc = rc_get_current_ref();
    return priv->execConstructor(xsink, rc, nullptr, args);
}

QoreObject* QoreClass::execConstructor(const QoreListNode* args, const QoreTypeInfo* object_type_info,
        ExceptionSink* xsink) const {
    if (qore_check_constructor_deleted_owner(*this, xsink)) {
        return nullptr;
    }
    RuntimeConfig& rc = rc_get_current_ref();
    return priv->execConstructor(xsink, rc, nullptr, args, nullptr, false, object_type_info);
}

QoreObject* QoreClass::execConstructor(const QoreClass& obj_cls, const QoreListNode* args, bool allow_abstract,
        ExceptionSink* xsink) const {
    if (qore_check_constructor_deleted_owner(*this, xsink)) {
        return nullptr;
    }
    RuntimeConfig& rc = rc_get_current_ref();
    return priv->execConstructor(xsink, rc, nullptr, args, &obj_cls, allow_abstract);
}

QoreObject* QoreClass::execConstructorVariant(const QoreExternalMethodVariant* mv, const QoreListNode *args,
        ExceptionSink* xsink) const {
    // a variant fixed by the caller is decided as one selected for the arguments (qore#8086); without one (nullptr),
    // the call selects it for the arguments as execConstructor() does, which checks the variant that it selects
    // (qore#8227)
    if (mv ? qore_check_external_fixed_method_variant(
                reinterpret_cast<const QoreFunction*>(mv->getMethod()->getFunction()), *mv->getClass(),
                reinterpret_cast<const AbstractQoreFunctionVariant*>(mv), xsink)
            : qore_check_constructor_deleted_owner(*this, xsink)) {
        return nullptr;
    }
    RuntimeConfig& rc = rc_get_current_ref();
    QORE_DBG_RUNTIME_CHOSEN_VARIANT();
    // a variant chosen by the caller is not called with some of its parameters if it takes all or none (qore#7990)
    if (qore_check_chosen_variant_args(reinterpret_cast<const AbstractQoreFunctionVariant*>(mv), args, getName(),
            "constructor", xsink)) {
        return nullptr;
    }
    return priv->execConstructor(xsink, rc, reinterpret_cast<const ConstructorMethodVariant*>(mv), args);
}

QoreValue qore_class_private::evalMemberGate(QoreObject* self, const char* nme, ExceptionSink* xsink) const {
    assert(nme);
    printd(5, "qore_class_private::evalMemberGate() member: %s\n", nme);
    // do not run memberGate method if we are already in it...
    if (!memberGate || qore_method_ops(memberGate).inMethod(self))
        return QoreValue();

    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
    args->push(new QoreStringNode(nme), nullptr);
    if (gate_access)
        args->push(runtimeCheckPrivateClassAccess() ? true : false, nullptr);

    return self->evalMethod(*memberGate, *args, xsink);
}

bool qore_class_private::runtimeMethodCheckCacheableSlow() const {
    // a class with a source Program, in a thread whose trusted build, if any, has no isolation, whose refusal of the
    // Program the lookup raises (qore#6536); the source Program is tested as defence in depth: it is released only in
    // the teardown of the Program (deleteClassData()), after the method dispatch epoch has changed, which makes the
    // entries of the class stale, and a builtin class, which has none, is never in another Program's teardown
    // (qore#8451)
    return spgm.load(std::memory_order_acquire) && !qore_sandbox_isolation_active();
}

int qore_class_private::checkMethodForEval(const QoreObject* self, const char* nme,
        const qore_class_private* class_ctx, ExceptionSink* xsink, bool* found_method) const {
    // Compiled modes' CheckCallTarget pre-check before evaluating call arguments: intentionally uses a scoped
    // getMethodForEval() entry without a QoreMethodDispatchEntry hand-over so the target Program's thread_count is
    // never held across side-effecting argument expressions (qore#8207); a check that succeeded is cached by the call
    // site (runtimeMethodCheckCacheable()), so that its later calls enter no Program before their arguments
    // (qore#8451)
    if (!strcmp(nme, "copy")) {
        return 0;
    }
    const QoreMethod* w = getMethodForEval(nme, self->getProgram(), class_ctx, xsink);
    if (*xsink) {
        return -1;
    }
    if (w) {
        // a method of the class, which does not depend on the object (QoreCallTargetCheckCache)
        if (found_method) {
            *found_method = true;
        }
        return 0;
    }
    return checkMissingMethodForEval(self, nme, class_ctx, xsink);
}

int qore_class_private::checkMissingMethodForEval(const QoreObject* self, const char* nme,
        const qore_class_private* class_ctx, ExceptionSink* xsink) const {
    if (const QoreMemberInfo* mi = runtimeGetCallableMemberInfo(nme, class_ctx)) {
        const qore_class_private* member_class_ctx = mi->getClassContext(class_ctx);
        qore_object_private* obj_priv = qore_object_private::get(*const_cast<QoreObject*>(self));
        QoreAutoVarRWReadLocker al(obj_priv->rml);
        if (obj_priv->status == OS_DELETED) {
            return 0;
        }
        const QoreHashNode* odata = member_class_ctx ? obj_priv->getInternalData(member_class_ctx) : obj_priv->data;
        if (odata) {
            bool exists = false;
            QoreValue mv = qore_hash_private::get(*odata)->getKeyValueExistenceIntern(nme, exists);
            if (exists && (mv.getType() == NT_FUNCREF || mv.getType() == NT_RUNTIME_CLOSURE)) {
                return 0;
            }
        }
    }
    QoreClass* qc = nullptr;
    if (pseudo_classes_find_method(NT_OBJECT, nme, qc)
            || (methodGate && !qore_method_ops(methodGate).inMethod(const_cast<QoreObject*>(self)))) {
        return 0;
    }
    xsink->raiseException("METHOD-DOES-NOT-EXIST", "no method %s::%s() has been defined and no pseudo-method " \
        "<object>::%s() is available (class lang: %s)", self->getClassName(), nme, nme,
        self->getClass()->getLanguage());
    return -1;
}

QoreValue qore_class_private::evalMethodGivenArgs(QoreObject* self, const char* nme, QoreListNode* args,
        const qore_class_private* class_ctx, RuntimeConfig& rc, ExceptionSink* xsink, QoreProgram* pgm_ctx) const {
    assert(self);
    qore_object_private* self_priv = qore_object_private::get(*self);
    if (self_priv->status != OS_DELETED && strcmp(nme, "copy")) {
        std::optional<QoreMethodDispatchEntry> dispatch_entry;
        if (mayNeedCrossProgramDispatchEntry(self_priv->pgm, pgm_ctx)) {
            dispatch_entry.emplace(xsink);
        }
        const QoreMethod* w = getMethodForEval(nme, self_priv->pgm, class_ctx, xsink,
            dispatch_entry ? &*dispatch_entry : nullptr, pgm_ctx);
        if (*xsink) {
            return QoreValue();
        }
        if (w) {
            return qore_method_private::evalGivenArgs(*w, xsink, rc, self, args, class_ctx, pgm_ctx);
        }
        // a member that holds a closure or a call reference is called with the argument list's values, which its
        // parameters take over (issue #5958); a call through a call reference of another Program (pgm_ctx) is made
        // as evalMethod() makes it
        if (!pgm_ctx) {
            QoreValue rv;
            if (qore_class_eval_member_code_given_args(*this, self, nme, args, class_ctx, xsink, rv)) {
                return rv;
            }
        }
    }
    // anything else is called as evalMethod() calls it
    return evalMethod(self, nme, args, class_ctx, rc, xsink, nullptr, pgm_ctx);
}

QoreValue qore_class_private::getMemberCode(QoreObject* self, const char* nme, const qore_class_private* class_ctx,
        ExceptionSink* xsink) const {
    const QoreMemberInfo* mi = runtimeGetCallableMemberInfo(nme, class_ctx);
    if (!mi) {
        return QoreValue();
    }
    const qore_class_private* member_class_ctx = mi->getClassContext(class_ctx);
    qore_object_private* obj_priv = qore_object_private::get(*self);
    // the sandboxed read rule (qore#7033)
    if (obj_priv->checkSandboxedMemberRead(nme, class_ctx, class_ctx, xsink)) {
        return QoreValue();
    }
    QoreValue mv{};
    bool exists = false;
    {
        QoreAutoVarRWReadLocker al(obj_priv->rml);
        if (obj_priv->status == OS_DELETED) {
            return QoreValue();
        }
        const QoreHashNode* odata = member_class_ctx ? obj_priv->getInternalData(member_class_ctx) : obj_priv->data;
        if (odata) {
            mv = qore_hash_private::get(*odata)->getReferencedKeyValueIntern(nme, exists);
        }
    }
    if (exists && (mv.getType() == NT_FUNCREF || mv.getType() == NT_RUNTIME_CLOSURE)
            && dynamic_cast<const ResolvedCallReferenceNode*>(mv.getInternalNode())) {
        return mv;
    }
    mv.discard(xsink);
    return QoreValue();
}

//! evaluates the arguments of a call to a member holding a call reference, to a pseudo-method of an object or to
//! methodGate(), whose target was chosen before them, then checks the object again (issue #6056)
/** Arguments that deleted the object raise the error that the compiled modes raise after them, which
    qore_raise_deleted_missing_method_call_after_args() gives: the compiled modes evaluate the arguments before the call,
    when the members of the object are gone, so the error is chosen from the class in every mode.  Arguments that need
    no evaluation have no effect on the object, which the call checked before them.

    @return -1 if an exception was raised, 0 if not
*/
static QORE_INTERN_NOINLINE int qore_eval_missing_method_args(QoreObject* self, const char* nme,
        const QoreListNode* args, const qore_class_private* class_ctx, QoreListNodeEvalOptionalRefHolder& call_args,
        ExceptionSink* xsink) {
    call_args.assignEval(args);
    if (*xsink) {
        return -1;
    }
    if (!self->isValid()) {
        qore_raise_deleted_missing_method_call_after_args(self, nme, class_ctx, xsink);
        return -1;
    }
    return 0;
}

#ifdef DEBUG
//! Debug-only: the number of calls in this thread that found no method of the name in the class of the object
static thread_local int64 missing_method_eval_count = 0;

//! Debug-only: returns the number of calls in this thread that went to qore_eval_missing_method(): a call of a name
//! that is not a method of the object's class (a member holding a call reference, a pseudo-method, methodGate() or an
//! exception), for the tests that check that a call site resolves such a call without the method lookups (qore#8144)
DLLLOCAL int64 qore_dbg_missing_method_eval_count() {
    return missing_method_eval_count;
}
#endif

// Member-call references, pseudo-methods and methodGate are only considered after method lookup fails.
// Their ownership/locking locals must not reserve stack space on the ordinary method-call path.
template <bool Lexical>
static QORE_INTERN_NOINLINE QoreValue qore_eval_missing_method(const qore_class_private& qcp,
        LexicalSemanticPolicy policy, QoreObject* self, const char* nme, const QoreListNode* args,
        const qore_class_private* class_ctx, RuntimeConfig& rc, ExceptionSink* xsink) {
#ifdef DEBUG
    ++missing_method_eval_count;
#endif
    const QoreMemberInfo* mi = qcp.runtimeGetCallableMemberInfo(nme, class_ctx);
    if (mi) {
        const qore_class_private* member_class_ctx = mi->getClassContext(class_ctx);
        qore_object_private* obj_priv = qore_object_private::get(*self);
        // the sandboxed read rule (qore#7033)
        if (obj_priv->checkSandboxedMemberRead(nme, class_ctx, class_ctx, xsink)) {
            return QoreValue();
        }
        QoreValue mv{};
        bool exists = false;
        {
            QoreAutoVarRWReadLocker al(obj_priv->rml);
            if (obj_priv->status == OS_DELETED) {
                return QoreValue();
            }
            const QoreHashNode* odata = member_class_ctx ? obj_priv->getInternalData(member_class_ctx)
                : obj_priv->data;
            if (odata) {
                mv = qore_hash_private::get(*odata)->getReferencedKeyValueIntern(nme, exists);
            }
        }

        if (exists) {
            ValueHolder mvh(mv, xsink);
            if (*xsink) {
                return QoreValue();
            }
            if (mv.getType() == NT_FUNCREF || mv.getType() == NT_RUNTIME_CLOSURE) {
                const ResolvedCallReferenceNode* ref =
                    dynamic_cast<const ResolvedCallReferenceNode*>(mv.getInternalNode());
                if (ref) {
                    // the member's value, chosen before the arguments, is called after them (issue #6056)
                    QoreListNodeEvalOptionalRefHolder call_args(xsink);
                    if (qore_eval_missing_method_args(self, nme, args, class_ctx, call_args, xsink)) {
                        return QoreValue();
                    }
                    // the parameters of a closure or of a reference to user code take the values of the call's own
                    // list over, so that a write to a parameter releases its argument (issue #5882); a closure runs
                    // Qore code, which takes no policy
                    if (call_args.needsDeref() && (!Lexical || ref->getType() == NT_RUNTIME_CLOSURE)) {
                        return qore_invoke_call_ref_given_args(ref, *call_args, xsink);
                    }
                    if constexpr (Lexical) return qore_resolved_call_reference_node_ops(ref).invokeLexical(*call_args, xsink, policy);
                    else return ref->invoke(*call_args, xsink);
                }
            }
        }
    }

    // first see if there is a pseudo-method for this
    QoreClass* qc = nullptr;
    const QoreMethod* w = pseudo_classes_find_method(NT_OBJECT, nme, qc);
    if (w) {
        // the object is checked again after the arguments (issue #6056)
        QoreListNodeEvalOptionalRefHolder call_args(xsink);
        if (qore_eval_missing_method_args(self, nme, args, class_ctx, call_args, xsink)) {
            return QoreValue();
        }
        return qore_method_private::evalPseudoMethodWithPolicy<Lexical>(policy, *w, xsink, rc, nullptr, self,
            *call_args);
    } else if (qcp.methodGate && !qore_method_ops(qcp.methodGate).inMethod(self)) { // call methodGate with unknown method name and arguments
        // the object is checked again after the arguments (issue #6056)
        QoreListNodeEvalOptionalRefHolder call_args(xsink);
        if (qore_eval_missing_method_args(self, nme, args, class_ctx, call_args, xsink)) {
            return QoreValue();
        }
        if (call_args.needsDeref()) {
            // the list evaluated for the call is given to methodGate(), which adds its arguments to it
            return qcp.evalMethodGateImpl<Lexical>(policy, self, nme, call_args.getReferencedValue(), xsink, true);
        }
        return qcp.evalMethodGateImpl<Lexical>(policy, self, nme, *call_args, xsink);
    }

    xsink->raiseException("METHOD-DOES-NOT-EXIST", "no method %s::%s() has been defined and no pseudo-method " \
        "<object>::%s() is available (class lang: %s)", self->getClassName(), nme, nme,
        self->getClass()->getLanguage());
    return QoreValue();
}

const QoreMethod* qore_class_private::getStableMissingMethodPseudoMethod(const char* nme,
        const qore_class_private* class_ctx) const {
    // copy() is not dispatched as a method (see evalMethodImpl()); a member that can hold a call reference is chosen
    // by its value (see qore_eval_missing_method())
    if (!strcmp(nme, "copy") || runtimeGetCallableMemberInfo(nme, class_ctx)) {
        return nullptr;
    }
    QoreClass* qc = nullptr;
    return pseudo_classes_find_method(NT_OBJECT, nme, qc);
}

QoreValue qore_class_private::evalStableMissingMethodPseudoMethod(const QoreMethod& w, QoreObject* self,
        const char* nme, const QoreListNode* args, const qore_class_private* class_ctx, RuntimeConfig& rc,
        ExceptionSink* xsink) const {
    assert(self);
    // as in evalMethodImpl()
    if (qore_object_private::get(*self)->status == OS_DELETED) {
        qore_raise_deleted_object_for(xsink, self, "cannot call %s::%s() on an object that has "
            "already been deleted", self->getClassName(), nme);
        return QoreValue();
    }
    // the checks of the context of evalMethod()'s lookup, which depend on the state of the class's Program and on
    // the calling code (see getMethodForEval(), which makes none for a class that is not initialized)
    // (the cache holds the pseudo-method of a class with no method of the name: a refusal of the isolation is not raised
    // unless the class declares a member of the name, as for the call without the cache; qore#8174)
    if (initialized && !enterMethodEvalContext(nme, qore_object_private::get(*self)->pgm, class_ctx, false, xsink)) {
        return QoreValue();
    }
    // the pseudo-method branch of qore_eval_missing_method(): the object is checked again after the arguments
    // (issue #6056)
    QoreListNodeEvalOptionalRefHolder call_args(xsink);
    if (qore_eval_missing_method_args(self, nme, args, class_ctx, call_args, xsink)) {
        return QoreValue();
    }
    // non-lexical, as the calls by name that the caches serve (qore_rt_eval_method_given_args(), evalMethod() in
    // dot_eval_fallback_with_args()): if such a dispatch ever takes a lexical policy, the cache key or this call must
    // carry it
    return qore_method_private::evalPseudoMethodWithPolicy<false>({}, w, xsink, rc, nullptr, self, *call_args);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreValue qore_class_private::evalFoundMethod(LexicalSemanticPolicy policy, QoreObject* self,
        const QoreMethod& w, const QoreListNode* args, const qore_class_private* class_ctx, RuntimeConfig& rc,
        ExceptionSink* xsink, const QoreTypeParamInstantiation* explicit_type_param_instantiation,
        QoreProgram* pgm_ctx) const {
    // a static method called through the object checks it after the arguments (issue #6056)
    if (qore_method_private::get(w)->static_flag) {
        return qore_method_private::evalStaticOnObject<Lexical>(policy, w, xsink, rc, self, args, class_ctx,
            pgm_ctx, explicit_type_param_instantiation);
    }
    return qore_method_private::evalWithPolicy<Lexical>(policy, w, xsink, rc, self, args, class_ctx, pgm_ctx, nullptr,
        explicit_type_param_instantiation);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreValue qore_class_private::evalMethodImpl(LexicalSemanticPolicy policy, QoreObject* self, const char* nme, const QoreListNode* args,
        const qore_class_private* class_ctx, RuntimeConfig& rc, ExceptionSink* xsink,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, QoreProgram* pgm_ctx) const {
    QORE_TRACE("qore_class_private::evalMethod()");
    assert(self);

    qore_object_private* self_priv = qore_object_private::get(*self);
    // Dynamic dispatch can fall back to a pseudo-method without constructing a CodeEvaluationHelper
    // with self.  Check the receiver here so that those calls reject destroyed weak-reference targets too.
    if (self_priv->status == OS_DELETED) {
        qore_raise_deleted_object_for(xsink, self, "cannot call %s::%s() on an object that has "
            "already been deleted", self->getClassName(), nme);
        return QoreValue();
    }

    if (!strcmp(nme, "copy")) {
        if (args) {
            xsink->raiseException("COPY-ERROR", "while calling %s::copy(): it is illegal to pass arguments to copy methods", self->getClassName());
            return QoreValue();
        }
        if constexpr (Lexical) return execCopy(policy, self, xsink);
        else return execCopy(self, xsink);
    }

    std::optional<QoreMethodDispatchEntry> dispatch_entry;
    if (mayNeedCrossProgramDispatchEntry(self_priv->pgm, pgm_ctx)) {
        dispatch_entry.emplace(xsink);
    }
    const QoreMethod* w = getMethodForEval(nme, self_priv->pgm, class_ctx, xsink,
        dispatch_entry ? &*dispatch_entry : nullptr, pgm_ctx);
    if (*xsink) {
        return QoreValue();
    }

    if (w) {
        return evalFoundMethod<Lexical>(policy, self, *w, args, class_ctx, rc, xsink,
            explicit_type_param_instantiation, pgm_ctx);
    }

    return qore_eval_missing_method<Lexical>(*this, policy, self, nme, args, class_ctx, rc, xsink);
}

QoreValue qore_class_private::evalResolvedMethod(QoreObject* self, const char* nme, const QoreMethod& w,
        QoreMethodDispatchEntry& entry, const QoreListNode* args, const qore_class_private* class_ctx,
        RuntimeConfig& rc, ExceptionSink* xsink) const {
    if (qore_object_private::get(*self)->status == OS_DELETED) {
        entry.release();
        return evalMethod(self, nme, args, class_ctx, rc, xsink);
    }
    return evalFoundMethod<false>({}, self, w, args, class_ctx, rc, xsink, nullptr, nullptr);
}

QoreValue qore_class_private::evalResolvedMethodGivenArgs(QoreObject* self, const char* nme, const QoreMethod& w,
        QoreMethodDispatchEntry& entry, QoreListNode* args, const qore_class_private* class_ctx, RuntimeConfig& rc,
        ExceptionSink* xsink) const {
    if (qore_object_private::get(*self)->status == OS_DELETED) {
        entry.release();
        return evalMethodGivenArgs(self, nme, args, class_ctx, rc, xsink, nullptr);
    }
    // as evalMethodGivenArgs() calls the method it finds
    return qore_method_private::evalGivenArgs(w, xsink, rc, self, args, class_ctx, nullptr);
}

QoreValue qore_class_private::evalMethod(QoreObject* self, const char* nme, const QoreListNode* args,
        const qore_class_private* class_ctx, RuntimeConfig& rc, ExceptionSink* xsink,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, QoreProgram* pgm_ctx) const {
    return evalMethodImpl<false>({}, self, nme, args, class_ctx, rc, xsink, explicit_type_param_instantiation, pgm_ctx);
}

QoreValue qore_class_private::evalMethod(LexicalSemanticPolicy policy, QoreObject* self, const char* nme, const QoreListNode* args,
        const qore_class_private* class_ctx, RuntimeConfig& rc, ExceptionSink* xsink,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, QoreProgram* pgm_ctx) const {
    return evalMethodImpl<true>(policy, self, nme, args, class_ctx, rc, xsink, explicit_type_param_instantiation, pgm_ctx);
}

template <bool Lexical>
QoreValue qore_class_private::evalMethodFromCallerImpl(LexicalSemanticPolicy policy, QoreObject* self,
        const char* nme, const QoreListNode* args, const qore_class_private* caller_ctx, RuntimeConfig& rc,
        ExceptionSink* xsink) const {
    assert(self);
    assert(caller_ctx);
    qore_object_private* self_priv = qore_object_private::get(*self);
    // a deleted object and a copy are handled as by a call without a class context
    if (self_priv->status == OS_DELETED || !strcmp(nme, "copy")) {
        return evalMethodImpl<Lexical>(policy, self, nme, args, nullptr, rc, xsink);
    }
    // the code of the class context calls its own method first when it has private:internal variants and the object's
    // class is the class context or inherits it, as a call in that code does (runtimeFindCommittedMethodForEval(),
    // runtimeFindCommittedStaticMethod()), so that those variants are selected as by the call (qore#7456, the rule of
    // qore#6859); only then is the call made in the class context: other methods are looked up as below
    if (callerCallsOwnMethod(nme, *caller_ctx)) {
        return evalMethodImpl<Lexical>(policy, self, nme, args, caller_ctx, rc, xsink);
    }
    // the lookup of a call without a class context: a method found, or an error raised, is as before; a method that
    // a privately inherited (private, not private:internal) parent class declares raises BASE-CLASS-IS-PRIVATE here,
    // as that edge is also visible to the code of the base classes of the object's class, whose dispatchers can take
    // a method name from their input
    std::optional<QoreMethodDispatchEntry> dispatch_entry;
    if (mayNeedCrossProgramDispatchEntry(self_priv->pgm)) {
        dispatch_entry.emplace(xsink);
    }
    const QoreMethod* w = getMethodForEval(nme, self_priv->pgm, nullptr, xsink,
        dispatch_entry ? &*dispatch_entry : nullptr);
    if (*xsink) {
        return QoreValue();
    }
    if (!w) {
        // a public method that the class context reaches through a private:internal parent class of its own, which
        // a lookup without a class context does not follow and which only the code of the class context can follow
        // (qore#6859); a method that is not public is not called
        w = getMethodForEval(nme, self_priv->pgm, caller_ctx, xsink, dispatch_entry ? &*dispatch_entry : nullptr);
        if (*xsink) {
            return QoreValue();
        }
        if (w && w->getAccess() != Public) {
            w = nullptr;
            if (dispatch_entry) {
                dispatch_entry->release();
            }
        }
    }
    if (w) {
        // without a class context, so that only the public variants of the method can be called, as before
        if (qore_method_private::get(*w)->static_flag) {
            return qore_method_private::evalStaticOnObject<Lexical>(policy, *w, xsink, rc, self, args, nullptr,
                nullptr, nullptr);
        }
        return qore_method_private::evalWithPolicy<Lexical>(policy, *w, xsink, rc, self, args, nullptr, nullptr,
            nullptr, nullptr);
    }
    return qore_eval_missing_method<Lexical>(*this, policy, self, nme, args, nullptr, rc, xsink);
}

bool qore_class_private::callerCallsOwnMethod(const char* nme, const qore_class_private& caller_ctx) const {
    const QoreMethod* m = caller_ctx.findLocalCommittedMethod(nme);
    if (!m) {
        m = caller_ctx.findLocalCommittedStaticMethod(nme);
        if (!m) {
            return false;
        }
    }
    // a public method only (with public variants beside the private:internal ones): these builtins call no private
    // method, also not one that is private:internal as a whole
    const qore_method_private* mp = qore_method_private::get(*m);
    return m->getAccess() == Public && mp->getFunction()->hasPrivateInternalVariants() && !mp->isAbstract()
        && (isClassContext(&caller_ctx) || runtimeCallsOwnMethod(*m, caller_ctx));
}

QoreValue qore_class_private::evalMethodFromCaller(QoreObject* self, const char* nme, const QoreListNode* args,
        const qore_class_private* caller_ctx, RuntimeConfig& rc, ExceptionSink* xsink) const {
    return evalMethodFromCallerImpl<false>({}, self, nme, args, caller_ctx, rc, xsink);
}

QoreValue qore_class_private::evalMethodFromCaller(LexicalSemanticPolicy policy, QoreObject* self, const char* nme,
        const QoreListNode* args, const qore_class_private* caller_ctx, RuntimeConfig& rc,
        ExceptionSink* xsink) const {
    return evalMethodFromCallerImpl<true>(policy, self, nme, args, caller_ctx, rc, xsink);
}

QoreObject* qore_class_private::execSystemConstructor(QoreObject* self, int code, va_list args) const {
    assert(system_constructor);
    const_cast<qore_class_private*>(this)->initialize();
    // no lock is sent with constructor, because no variable has been assigned yet
    system_constructor->priv->evalSystemConstructor(self, code, args);
    return self;
}

QoreObject* QoreClass::execSystemConstructor(int code, ...) const {
    va_list args;

    // create new object
    QoreObject* o = new QoreObject(this, nullptr);

    va_start(args, code);
    try {
        priv->execSystemConstructor(o, code, args);
    } catch (...) {
        // a constructor that fails with a C++ exception (std::bad_alloc) leaves the object as a partial construction
        // (qore#8468)
        va_end(args);
        ExceptionSink xsink;
        qore_release_failed_construction(o, false, &xsink);
        throw;
    }
    va_end(args);

    printd(5, "QoreClass::execSystemConstructor() %s::execSystemConstructor() returning %p\n", priv->name.c_str(), o);
    return o;
}

bool qore_class_private::isSandboxedCode() const {
    // builtin classes are trusted, also when a module created them while a sandboxed Program was current
    if (sys) {
        return false;
    }
    QoreProgram* p = spgm.load();
    if (!p) {
        return released_sandboxed.load();
    }
    // the current Program cannot be deleted while the thread runs in it
    if (p == getProgram()) {
        return qore_program_is_sandboxed(p);
    }
    // spgm is cleared under the lock before the Program can be freed (see getReferencedSourceProgram())
    std::lock_guard<std::mutex> al(dataLock());
    p = spgm.load();
    return p ? qore_program_is_sandboxed(p) : released_sandboxed.load();
}

bool qore_class_private::isRestrictedDestructorCode() const {
    // builtin classes are trusted, also when a module created them while a sandboxed Program was current; the code of a
    // class of a trusted (governed) sandbox runs its destructor with the deferral of trusted code (qore#7737)
    // the permanent mark of a class that restricted code committed counts as well, also after the host relaxed the
    // sandbox of its Program (as for the other rules, see qore_calling_class_is_restricted())
    return !sys && (sandbox_ctx || isRestrictedCode());
}

bool qore_class_private::isRestrictedCode() const {
    // a builtin class is judged by its source Program like any other class: a builtin class without one (as most are)
    // has no released state either and is not restricted; one that a module created for a Program has that Program's
    QoreProgram* p = spgm.load();
    if (!p) {
        // the state of a released Program is not known: the sandbox state is true whenever it would be
        return released_sandboxed.load();
    }
    // the current Program cannot be deleted while the thread runs in it
    if (p == getProgram()) {
        return qore_program_is_restricted(p);
    }
    // the sandboxes of another Program are read with a reference to it, outside dataLock(), whose sections take no
    // other lock
    class ProgramRefHolder {
    public:
        ProgramRefHolder(QoreProgram* p) : p(p) {
        }
        ~ProgramRefHolder() {
            if (p) {
                p->deref();
            }
        }
        QoreProgram* p;
    } ref(getReferencedSourceProgram());
    if (!ref.p) {
        // a Program that is being deleted (no reference can be taken while spgm is still set) fails closed; a
        // released one has its recorded state
        std::lock_guard<std::mutex> al(dataLock());
        return spgm.load() ? true : released_sandboxed.load();
    }
    return qore_program_is_restricted(ref.p);
}

bool qore_class_private::isSandboxDeclared(bool unknown) const {
    if (sys) {
        return false;
    }
    // a class declared by code that its sandbox trusts (a host's Program whose sandbox makes its I/O interruptible
    // and allows uncontrolled APIs) keeps the private access of trusted code (qore#7635)
    if (committed) {
        return sandbox_ctx;
    }
    if (isRestrictedCode()) {
        return true;
    }
    // a class being parsed: the sandbox of the code that parses it is attached to the Program only when the code is
    // committed, so it is counted here as the commit will count it; it can be read only in the parsing thread, for
    // the class of the Program that it parses: otherwise the state cannot be told
    QoreProgram* p = spgm.load();
    if (!p || p != getProgram()) {
        return unknown;
    }
    const qore_program_private* pp = qore_program_private::get(*p);
    if (!pp->parsingLocked()) {
        return unknown;
    }
    return pp->pendingCreatorSandboxIsRestricted();
}

bool qore_class_private::sandboxDeniesPrivateAccess(const qore_class_private* decl,
        const qore_class_private* class_ctx) {
    if (!decl || !class_ctx || class_ctx->sys || decl->isClassContext(class_ctx)) {
        return false;
    }
    // a state that cannot be told counts as sandboxed for the code's class and as trusted for the declaring class:
    // both refuse the access
    return class_ctx->isSandboxDeclared(true) && !decl->isSandboxDeclared(false);
}

int qore_class_private::parseCheckSandboxPrivateAccess(const QoreProgramLocation* loc, const qore_class_private* decl,
        const qore_class_private* class_ctx, const char* kind, const char* what) {
    if (!sandboxDeniesPrivateAccess(decl, class_ctx)) {
        return 0;
    }
    parse_error(*loc, "illegal access to private %s '%s' of class '%s' in class '%s': a class declared by sandboxed "
        "code cannot use the private declarations of a class declared by trusted code, which are private:internal "
        "for it", kind, what, decl->name.c_str(), class_ctx->name.c_str());
    return -1;
}

int qore_class_private::parseCheckSandboxBaseConstructor(const QoreProgramLocation* loc,
        const AbstractQoreFunctionVariant* v, const qore_class_private* class_ctx) {
    if (!v || !class_ctx) {
        return 0;
    }
    assert(dynamic_cast<const MethodVariantBase*>(v));
    const MethodVariantBase* mvb = reinterpret_cast<const MethodVariantBase*>(v);
    if (mvb->getAccess() != Private || !sandboxDeniesPrivateAccess(mvb->getClassPriv(), class_ctx)) {
        return 0;
    }
    const char* cname = mvb->getClassPriv()->name.c_str();
    parse_error(*loc, "illegal call of a private constructor of class '%s' in the base class constructor call of "
        "class '%s': a private constructor of a class declared by trusted code cannot be called from a class "
        "declared by sandboxed code, for which it is private:internal; give class '%s' a constructor that is not "
        "private for its subclasses to call", cname, class_ctx->name.c_str(), cname);
    return -1;
}

int qore_class_private::parseCheckSandboxMethodAccess(const QoreProgramLocation* loc, const QoreMethod* m,
        const qore_class_private* class_ctx, bool base_call, const qore_class_private* objclass) {
    if (!m || !class_ctx) {
        return 0;
    }
    ClassAccess ma = qore_method_private::getAccess(*m);
    // a public method that the class of the object reaches only through the private inheritance of a class that
    // trusted code declared
    if (ma == Public) {
        const qore_class_private* oc = objclass ? objclass : class_ctx;
        if (class_ctx->isSandboxDeclared(true) && oc->sandboxPathAccess(*get(*m->getClass()), false) == 1) {
            parse_error(*loc, "illegal access to method '%s' of class '%s' in class '%s': a class declared by "
                "sandboxed code cannot use the methods that a class declared by trusted code inherits privately",
                m->getName(), m->getClass()->getName(), class_ctx->name.c_str());
            return -1;
        }
        return 0;
    }
    if (ma != Private || qore_method_private::get(*m)->isAbstract()) {
        return 0;
    }
    // an override calls the version of a base class: it is called on the object of the override, and only the variant
    // that the override overrides can be selected (see parseGetSandboxSuperVariant())
    if (base_call && parseGetSandboxSuperVariant(m, class_ctx)) {
        return 0;
    }
    return parseCheckSandboxPrivateAccess(loc, get(*m->getClass()), class_ctx, "method", m->getName());
}

//! returns true if the parameter types of the two signatures are the same
static bool sandbox_same_param_types(const AbstractFunctionSignature* a, const AbstractFunctionSignature* b) {
    if (a->numParams() != b->numParams()) {
        return false;
    }
    for (unsigned i = 0; i < a->numParams(); ++i) {
        if (!QoreTypeInfo::equal(a->getParamTypeInfo(i), b->getParamTypeInfo(i))) {
            return false;
        }
    }
    return true;
}

const AbstractQoreFunctionVariant* qore_class_private::parseGetSandboxSuperVariant(const QoreMethod* m,
        const qore_class_private* class_ctx) {
    if (!m || !class_ctx || m->isStatic() || get(*m->getClass())->isClassContext(class_ctx)) {
        return nullptr;
    }
    // only in the code of a variant of the method of the class context that overrides the method: the code of a
    // closure, of another method or of a constructor has no parse code variant, or the variant of another method
    const AbstractQoreFunctionVariant* cv = get_parse_code_variant();
    if (!cv) {
        return nullptr;
    }
    assert(dynamic_cast<const MethodVariantBase*>(cv));
    const MethodVariantBase* cmv = reinterpret_cast<const MethodVariantBase*>(cv);
    if (!cmv->getClassPriv()->isClassContext(class_ctx) || strcmp(cmv->method()->getName(), m->getName())) {
        return nullptr;
    }
    // the variant of the method with the parameter types of the variant that is parsed: the variant it overrides
    QoreFunction* bf = qore_method_private::get(*m)->getFunction();
    bf->resolvePendingSignatures();
    const AbstractFunctionSignature* cs = cv->getSignature();
    QoreFunctionIterator bi(*bf);
    while (bi.next()) {
        const MethodVariantBase* bv = reinterpret_cast<const MethodVariantBase*>(bi.getVariant());
        if (sandbox_same_param_types(cs, bv->getSignature())) {
            return bv;
        }
    }
    return nullptr;
}

int qore_class_private::sandboxPathAccess(const qore_class_private& target, bool restricted) const {
    // a walk of the paths with a stack of its own, not a recursion, which the depth of a hierarchy could make exhaust
    // the thread's stack (qore#8192, as for the walks of qore#7539); the parents of each class are pushed in reverse,
    // so that the paths are searched in the order of the recursion that the walk replaces
    struct Frame {
        const qore_class_private* cls;
        //! whether an edge of the path to the class is the private inheritance of a class that trusted code declared
        bool restricted;
    };
    HierarchyWalkStack<Frame> stack;
    stack.push({this, restricted});
    int rv = 0;
    while (!stack.empty()) {
        Frame f = stack.back();
        stack.pop();
        if (target.isClassContext(f.cls)) {
            if (!f.restricted) {
                return 2;
            }
            rv = 1;
            continue;
        }
        if (!f.cls->scl) {
            continue;
        }
        for (size_t i = f.cls->scl->size(); i; --i) {
            const BCNode* n = (*f.cls->scl)[i - 1];
            if (!n->sclass) {
                continue;
            }
            stack.push({get(*n->sclass),
                f.restricted || (n->getAccess() > Public && !f.cls->isSandboxDeclared(false))});
        }
    }
    return rv;
}

namespace {
//! the private variants that the variant search made now in this thread may select (see QoreSandboxSuperCall)
thread_local QoreSandboxSuperCall sandbox_super_call;
//! the private variants that the variant search of the call being parsed may select
thread_local QoreSandboxSuperCallPending sandbox_super_call_pending;
}

bool qore_class_private::isSandboxSuperCallVariant(const AbstractQoreFunctionVariant* v) {
    const QoreSandboxSuperCall& sc = sandbox_super_call;
    if (v == sc.variant && v) {
        return true;
    }
    if (!sc.constructor) {
        return false;
    }
    // a constructor of the base class, also of another copy of the declaration of the class (a class imported into
    // the Program)
    const MethodVariantBase* mvb = reinterpret_cast<const MethodVariantBase*>(v);
    return mvb->method() == sc.constructor || (!strcmp(mvb->method()->getName(), "constructor")
        && mvb->getClassPriv()->isClassContext(get(*sc.constructor->getClass())));
}

bool qore_class_private::runtimeTakeSandboxSuperCall(const AbstractQoreFunctionVariant* v, const QoreObject* self) {
    QoreSandboxSuperCall& sc = sandbox_super_call;
    if (!v || v != sc.variant || !self || self != sc.self) {
        return false;
    }
    // used up: no other call in the scope of the setting can use it
    sc.variant = nullptr;
    return true;
}

QoreSandboxSuperCall qore_class_private::setSandboxSuperCall(const QoreSandboxSuperCall& sc) {
    QoreSandboxSuperCall old = sandbox_super_call;
    sandbox_super_call = sc;
    return old;
}

QoreSandboxSuperCallPending qore_class_private::setSandboxSuperCallPending(const QoreSandboxSuperCallPending& p) {
    QoreSandboxSuperCallPending old = sandbox_super_call_pending;
    sandbox_super_call_pending = p;
    return old;
}

QoreSandboxSuperCall qore_class_private::getSandboxSuperCallPending(const void* node) {
    const QoreSandboxSuperCallPending& p = sandbox_super_call_pending;
    return node && p.node == node ? p.sc : QoreSandboxSuperCall();
}

void qore_class_private::initSandboxAccess() {
    // the sandbox of the code that the commit commits is attached to the Program (isRestrictedCode()), but code
    // parsed for restricted code by code that a trusting sandbox governs is restricted too (qore#7635)
    QoreProgram* p = spgm.load();
    sandbox_ctx = !sys && (isRestrictedCode() || (p && p == getProgram()
        && qore_program_private::get(*p)->commitParsedByRestrictedCaller()));
    if (!sandbox_ctx) {
        return;
    }
    for (const auto& i : members.getList()) {
        const QoreMemberInfo* mi = i.second;
        if (!mi->local() && mi->declaredNonPublic() && mi->getClass() && !mi->getClass()->isSandboxDeclared(false)) {
            sandbox_private_members = true;
            return;
        }
    }
}

bool qore_class_private::isSandboxSerializable() const {
    if (!scl || !QC_SANDBOXSERIALIZABLE) {
        return false;
    }
    for (const BCNode* bc : *scl) {
        if (bc->sclass && qore_class_private::get(*bc->sclass) == qore_class_private::get(*QC_SANDBOXSERIALIZABLE)) {
            return true;
        }
    }
    return false;
}

void qore_class_private::initSandboxSerialization() {
    QoreClassHierarchyIterator ci(*cls);
    while (ci.next()) {
        if (ci.isVirtual()) {
            continue;
        }
        const qore_class_private* qc = qore_class_private::get(ci.get());
        if (qc->sys || !qc->sandboxSerializationProtected()) {
            continue;
        }
        QoreClassMemberIterator mi(ci.get());
        while (mi.next()) {
            const QoreExternalNormalMember& m = mi.getMember();
            if (m.getAccess() == Public) {
                continue;
            }
            sandbox_serial_state = true;
            if (!m.isTransient()) {
                sandbox_deserial_refused = true;
                return;
            }
        }
    }
}

const qore_class_private* qore_class_private::sandboxSerialProtectedDecl(const char* mname, bool& internal) const {
    const QoreMemberInfo* mi = members.find(mname);
    if (!mi || !mi->declaredNonPublic()) {
        return nullptr;
    }
    internal = mi->isLocalInternal();
    // a local member is declared by this class
    const qore_class_private* decl = mi->getClass();
    if (!decl) {
        decl = this;
    }
    return decl->sandboxSerializationProtected() ? decl : nullptr;
}

bool qore_class_private::hasNonPublicState() const {
    QoreClassHierarchyIterator ci(*cls);
    while (ci.next()) {
        if (ci.isVirtual()) {
            continue;
        }
        {
            QoreClassMemberIterator mi(ci.get());
            while (mi.next()) {
                if (mi.getMember().getAccess() != Public) {
                    return true;
                }
            }
        }
        QoreClassStaticMemberIterator si(ci.get());
        while (si.next()) {
            if (si.getMember().getAccess() != Public) {
                return true;
            }
        }
    }
    return false;
}

void qore_class_private::execDestructor(QoreObject* self, RuntimeConfig& rc, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(self);
    //printd(5, "qore_class_private::execDestructor() %s::destructor() o: %p scl: %p sml: %p, self: %p, "
    //  destructor: %p, isSystemObject: %d\n", name.c_str(), self, scl, scl ? &scl->sml : 0, self, destructor,
    //  self->isSystemObject());

    // we use a new, blank exception sink to ensure all destructor code gets executed
    // in case there were already exceptions in the current exceptionsink
    ExceptionSink de;

    if (self->isSystemObject()) {
        {
            // the cancellation rule for destructors applies to each class in the hierarchy on its own; see
            // QoreDestructorCancelHelper
            QoreDestructorCancelHelper dch(isRestrictedDestructorCode());
            if (!dch.skip()) {
                if (destructor) {
                    destructor->priv->evalSystemDestructor(self, rc, &de);
                } else if (defaultDestructorReleasesPrivateData()) {
                    qore_object_ops(self).defaultSystemDestructor(classID, &de);
                }
                // otherwise the private data stays for the destructors of the base classes, and is released after
                // them, with the object's other private data, by qore_object_private::cleanup() (qore#8753)
            }
        }
        // execute superclass destructors
        if (scl) {
            scl->sml.execSystemDestructors(self, rc, &de);
        }
    } else {
        if (destructor || (sys && defaultDestructorReleasesPrivateData())) {
            // see above
            QoreDestructorCancelHelper dch(isRestrictedDestructorCode());
            if (!dch.skip()) {
                if (destructor) {
                    destructor->priv->evalDestructor(self, rc, &de);
                } else {
                    qore_object_ops(self).defaultSystemDestructor(classID, &de);
                }
            }
        }
        // execute superclass destructors
        if (scl) {
            scl->sml.execDestructors(self, rc, &de);
        }
    }

    assert(xsink || !de);
    if (xsink) {
        xsink->assimilate(de);
    }
}

void qore_class_private::execBaseClassDestructor(QoreObject* self, RuntimeConfig& rc, ExceptionSink* xsink) const {
    // we use a new, blank exception sink to ensure all destructor code gets executed
    // in case there were already exceptions in the current exceptionsink
    ExceptionSink de;
    //printd(5, "qore_class_private::execBaseClassDestructor() %s::destructor(), destructor: %p, sys: %d\n",
    //  name.c_str(), destructor, sys);
    // a class whose private data is released after the destructors has nothing to run (qore#8753)
    if (destructor || (sys && defaultDestructorReleasesPrivateData())) {
        // the cancellation rule for destructors is decided for this class; see QoreDestructorCancelHelper
        QoreDestructorCancelHelper dch(isRestrictedDestructorCode());
        if (!dch.skip()) {
            if (destructor) {
                destructor->priv->evalDestructor(self, rc, &de);
            } else {
                qore_object_ops(self).defaultSystemDestructor(classID, &de);
            }
        }
    }

    assert(xsink || !de);
    if (xsink) {
        xsink->assimilate(de);
    }
}

void qore_class_private::execBaseClassSystemDestructor(QoreObject* self, RuntimeConfig& rc,
        ExceptionSink* xsink) const {
    // we use a new, blank exception sink to ensure all destructor code gets executed
    // in case there were already exceptions in the current exceptionsink
    ExceptionSink de;
    // a class whose private data is released after the destructors has nothing to run (qore#8753)
    if (destructor || (sys && defaultDestructorReleasesPrivateData())) {
        // the cancellation rule for destructors is decided for this class; see QoreDestructorCancelHelper
        QoreDestructorCancelHelper dch(isRestrictedDestructorCode());
        if (!dch.skip()) {
            if (destructor) {
                destructor->priv->evalSystemDestructor(self, rc, &de);
            } else {
                qore_object_ops(self).defaultSystemDestructor(classID, &de);
            }
        }
    }

    assert(xsink || !de);
    if (xsink) {
        xsink->assimilate(de);
    }
}

void qore_class_private::execBaseClassCopy(QoreObject* self, QoreObject* old, RuntimeConfig& rc,
        ExceptionSink* xsink) const {
    if (copyMethod) {
        copyMethod->priv->evalBaseClassCopy(self, old, rc, xsink);
    }
}

QoreObject* QoreClass::execCopy(QoreObject* old, ExceptionSink* xsink) const {
    return priv->execCopy(old, xsink);
}

void qore_class_private::execBaseClassCopy(LexicalSemanticPolicy policy, QoreObject* self, QoreObject* old,
        RuntimeConfig& rc, ExceptionSink* xsink) const {
    if (copyMethod) copyMethod->priv->evalBaseClassCopy(policy, self, old, rc, xsink);
}

QoreObject* qore_class_private::execCopy(QoreObject* old, ExceptionSink* xsink) const {
    return execCopyImpl<false>({}, old, xsink);
}

QoreObject* qore_class_private::execCopy(LexicalSemanticPolicy policy, QoreObject* old, ExceptionSink* xsink) const {
    return execCopyImpl<true>(policy, old, xsink);
}

template <bool Lexical>
QoreObject* qore_class_private::execCopyImpl(LexicalSemanticPolicy policy, QoreObject* old, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(old);
    // Compiled calls can enter here directly, bypassing normal method dispatch.  Reject a deleted source
    // before allocating the copy; otherwise a failed copy can run a destructor on an uninitialized object.
    if (!old->isValid()) {
        qore_raise_deleted_object_for(xsink, old, "cannot call %s::copy() on an object that has "
            "already been deleted", old->getClassName());
        return nullptr;
    }
    qore_object_private* old_priv = qore_object_private::get(*old);
    // every copy is made here: it is decided as a direct call of a method through the object (getMethodForEval()),
    // which is refused once the Program that owns the object's class has been deleted, whether the class has a
    // functional domain or not, also when the class copied is a base class of the object's class (the reflection API)
    // (qore#8108); the common case is one pointer test, or three
    const qore_class_private* old_cls = qore_class_private::get(*old_priv->theclass);
    if (!old_cls->runtimeObjectCallOwnerLive() && old_cls->runtimeCheckObjectCallOwner("copy", xsink)) {
        return nullptr;
    }
    RuntimeConfig& rc = rc_get_current_ref();
    // check for illegal private calls
    if (copyMethod && copyMethod->isPrivate() && cls != getStackClass()) {
        xsink->raiseException("METHOD-IS-PRIVATE", "%s::copy() is private and cannot be accessed externally",
            memberDiagnosticName());
        return nullptr;
    }

    // a shared object is copied for sandboxed code only by a class that declares copy() (qore#7667); checked before
    // anything is made, so that a refused copy runs no code
    if (old_priv->isShared()) [[unlikely]] {
        if (old_priv->checkSharedCopy(*this, xsink)) {
            return nullptr;
        }
    }

    QoreProgram* object_pgm = cls->getProgram();
    if (!object_pgm) {
        object_pgm = old->getProgram();
    }
    ReferenceHolder<QoreObject> self(new QoreObject(cls, object_pgm, (QoreHashNode*)nullptr), xsink);
    qore_object_private* self_priv = qore_object_private::get(**self);
    // the copy holds the state of the source object, so it keeps the source's creation provenance, also when that is
    // none (an object of trusted code), instead of that of the code that copies it: copying does not give sandboxed
    // code an object of its own with the state of an object that its sandbox did not create (qore#7033); the copy is
    // not shared with any other code yet
    self_priv->setCopyProvenance(*old_priv);
    if (self_priv->copyData(xsink, *old_priv)) {
        return nullptr;
    }

    if (copyMethod) {
        if constexpr (Lexical) copyMethod->priv->evalCopy(policy, *self, old, rc, xsink);
        else copyMethod->priv->evalCopy(*self, old, rc, xsink);
    } else if (scl) { // execute superclass copy methods
        if constexpr (Lexical) scl->sml.execCopyMethods(policy, *self, old, rc, xsink);
        else scl->sml.execCopyMethods(*self, old, rc, xsink);
    }

    return *xsink ? nullptr : self.release();
}

bool qore_class_private::hasUserCopyMethod() const {
    if (copyMethod && copyMethod->isUser()) {
        return true;
    }
    // the copy methods of the base classes that run (see BCSMList::execCopyMethodsImpl())
    if (scl) {
        for (const class_virt_pair_t& i : scl->sml.view()) {
            if (!i.second) {
                const QoreMethod* m = i.first->priv->copyMethod;
                if (m && m->isUser()) {
                    return true;
                }
            }
        }
    }
    return false;
}

int qore_class_private::addBaseClassesToSubclass(QoreClass* child, bool is_virtual) {
    //printd(5, "qore_class_private::addBaseClassesToSubclass() this: %p '%s' sc: %p '%s' is_virtual: %d scl: %p\n",
    //  this, name.c_str(), sc, sc->getName(), is_virtual, scl);
    assert(child->priv->scl);
    return child->priv->linkBaseClass(cls, is_virtual, AncestryLinkMode::Parse, nullptr);
}

namespace {
//! A class whose base classes are being added to a subclass by BCList::addBaseClassesToSubclass()
struct AddBaseClassesFrame {
    //! the class: thisparent for the first frame, the class's own QoreClass for the others, as in the recursion
    QoreClass* cls;
    //! the class's private data
    qore_class_private* c;
    //! if it is inherited virtually by the subclass
    bool is_virtual;
    //! the index of its next base class
    size_t next;
};
}

int BCList::addBaseClassesToSubclass(QoreClass* thisparent, QoreClass* child, bool is_virtual) {
    std::unique_lock<std::mutex> al = qore_class_private::lockAncestryIfLinked(*child->priv);
    return addBaseClassesToSubclassIntern(thisparent, child, is_virtual);
}

int BCList::addBaseClassesToSubclassIntern(QoreClass* thisparent, QoreClass* child, bool is_virtual,
        BCSMList* target, AncestryErrorCapture* cap) {
    BCSMList& t = target ? *target : child->priv->scl->sml;
    // the classes of the hierarchy, from thisparent to the class whose base classes are being added; each is added to
    // the subclass after its own base classes, in the order of the recursion that this replaces:
    // BCNode::addBaseClassesToSubclass() -> qore_class_private::addBaseClassesToSubclass() for each base class, then
    // the base classes of the class itself from its class list (sml)
    assert(this == thisparent->priv->scl);
    HierarchyWalkStack<AddBaseClassesFrame> stack;
    // the subclass must not be an ancestor of a base class that the walk below adds: every such class is an ancestor
    // of thisparent, so the subclass is checked once against the hierarchy of thisparent, not against the hierarchy
    // of each class added, which made the walk quadratic in the depth of the hierarchy, and the initialization of
    // a deep hierarchy whose classes have no complete sml (as when the initialization of a base class failed)
    // cubic (qore#7964); a user class whose hierarchy has a cycle is refused before (BCNode::initializeHierarchy()),
    // so the cycle found here is that of a builtin class that gets a base class that it is an ancestor of, which
    // qore_class_private::linkBaseClass() refuses (qore#8504)
    if (!smlComplete() && findInHierarchy(*child->priv)) {
        // the location of the first base class of thisparent, as the check of each base class gave: a builtin class
        // has no location of its own
        const QoreProgramLocation* eloc = !empty() && (*this)[0]->loc ? (*this)[0]->loc : thisparent->priv->loc;
        if (cap) {
            cap->set(nullptr, eloc, std::string("circular reference in class hierarchy, '") + child->getName()
                + "' is an ancestor of itself");
            return -1;
        }
        if (eloc) {
            parse_error(*eloc, "circular reference in class hierarchy, '%s' is an ancestor of itself",
                child->getName());
        }
        return -1;
    }
    // each base class is walked once: a class reached again through another path of a diamond hierarchy has been
    // added to the subclass with its base classes already (BCSMList::add() keeps the first entry, also its virtual
    // flag), so that the walk is linear in the hierarchy, not in its paths (issue #6499)
    qcp_set_t visited;
    stack.push({thisparent, thisparent->priv, is_virtual, 0});
    while (!stack.empty()) {
        AddBaseClassesFrame& f = stack.back();
        BCList* l = f.c->scl;
        // a complete sml already holds every class that walking the base classes would add, in the same order and
        // with the same virtual flags (issue #6106)
        if (l && f.next < l->size() && !l->smlComplete()) {
            BCNode& n = *(*l)[f.next++];
            QORE_CLASS_HIERARCHY_STEP();
            // issue #2318 must check for duplicate base classes here; sclass may be 0 in case of a parse exception
            if (!n.sclass) {
                continue;
            }
            QORE_CLASS_HIERARCHY_WALK_STEP();
            if (!visited.insert(n.sclass->priv).second) {
                continue;
            }
            bool virt = f.is_virtual || n.is_virtual;
            stack.push({n.sclass->priv->cls, n.sclass->priv, virt, 0});
            continue;
        }
        // the base classes of the class have been added: the class list of the class, then the class itself, unless
        // it is thisparent, which the caller adds; the class list of a user class whose list is not complete holds the
        // classes that the walk of its base classes has just added, so it is not added again: each of its entries was
        // a duplicate, and adding them for each class of a deep hierarchy whose lists are not complete (as when the
        // initialization of a base class failed) was cubic in its depth (qore#7964)
        if (l && (l->smlComplete() || f.c->sys) && l->sml.addBaseClassesToSubclass(f.cls, child, f.is_virtual, &t,
                cap)) {
            return -1;
        }
        QoreClass* cls = f.cls;
        bool virt = f.is_virtual;
        stack.pop();
        if (!stack.empty()) {
            assert(child->priv->scl);
            if (t.add(child, cls, virt, cap)) {
                return -1;
            }
        }
    }
    return 0;
}

int qore_class_private::addUserMethod(const char* mname, MethodVariantBase* f, bool n_static, int64_t decl_seq) {
    // FIXME: set class name at parse time
    const char* tname = name.c_str();
    printd(5, "QoreClass::addUserMethod(%s, umv: %p, priv: %d, static: %d) this: %p %s\n", mname, f, f->isPrivate(),
        n_static, this, tname);

    std::unique_ptr<MethodVariantBase> func(f);

    if (sys || committed) {
        parseCheckSystemCommitted(static_cast<UserSignature*>(f->getSignature())->getParseLocation());
        return -1;
    }

    if (f->isAbstract()) {
        if (initialized) {
            parseException(*static_cast<UserSignature*>(f->getSignature())->getParseLocation(),
                "ILLEGAL-ABSTRACT-METHOD", "abstract %s::%s(): abstract methods cannot be added to a class once " \
                "the class has been committed", name.c_str(), mname);
            return -1;
        }
        if (n_static) {
            parseException(*static_cast<UserSignature*>(f->getSignature())->getParseLocation(),
                "ILLEGAL-ABSTRACT-METHOD", "abstract %s::%s(): abstract methods cannot be static", name.c_str(),
                mname);
            return -1;
        }
    }

    bool dst = !strcmp(mname, "destructor");
    bool con = dst ? false : !strcmp(mname, "constructor");

    // check for illegal static method
    if (n_static) {
        if ((con || dst || checkSpecialStaticIntern(mname))) {
            parseException(*static_cast<UserSignature*>(f->getSignature())->getParseLocation(),
                "ILLEGAL-STATIC-METHOD", "%s methods cannot be static", mname);
            return -1;
        }
    }

    bool cpy = dst || con ? false : !strcmp(mname, "copy");
    // check for illegal method overloads
    if (sys && (con || cpy)) {
        parseException(*static_cast<UserSignature*>(f->getSignature())->getParseLocation(), "ILLEGAL-METHOD-OVERLOAD",
            "class %s is builtin; %s methods in builtin classes cannot be overloaded; create a subclass instead",
            name.c_str(), mname);
        return -1;
    }

    // set flags for other special methods
    bool methGate, memGate, hasMemberNotification;
    if (dst || con || cpy) {
        methGate = memGate = hasMemberNotification = false;
        // issue #3126: cannot add abstract variants of special methods
        if (f->isAbstract() && (con || dst || cpy)) {
            parseException(*static_cast<UserSignature*>(f->getSignature())->getParseLocation(),
                "ILLEGAL-ABSTRACT-METHOD", "in class %s: %s() methods cannot be abstract", tname, mname);
            return -1;
        }
    } else {
        methGate = !strcmp(mname, "methodGate");
        memGate = methGate ? false : !strcmp(mname, "memberGate");
        hasMemberNotification = methGate || memGate ? false : !strcmp(mname, "memberNotification");
    }

    // we cannot initialize the class here
    QoreMethod* m = const_cast<QoreMethod*>(!n_static ? parseFindLocalMethod(mname) : parseFindLocalStaticMethod(mname));
    if (!n_static && m && (dst || cpy || methGate || memGate || hasMemberNotification)) {
        parseException(*static_cast<UserSignature*>(f->getSignature())->getParseLocation(), "ILLEGAL-METHOD-OVERLOAD",
            "a %s::%s() method has already been defined; cannot overload %s methods", tname, mname, mname);
        return -1;
    }

    // now we add the new variant to a method, creating the method if necessary

    if (!has_new_user_changes) {
        has_new_user_changes = true;
    }
    if (!has_sig_changes) {
        has_sig_changes = true;
    }

    bool is_new = false;
    // if the method does not exist, then create it
    if (!m) {
        is_new = true;
        MethodFunctionBase* mfb;
        if (con) {
            mfb = new ConstructorMethodFunction(cls);
            // selfid is set below for all non-static methods
            // set selfid immediately if adding a constructor variant
            //reinterpret_cast<UserConstructorVariant*>(f)->getUserSignature()->setSelfId(&selfid);
            assert(!f->isAbstract());
        } else if (dst) {
            mfb = new DestructorMethodFunction(cls);
            assert(!f->isAbstract());
        } else if (cpy) {
            mfb = new CopyMethodFunction(cls);
            assert(!f->isAbstract());
        } else if (n_static) {
            mfb = new StaticUserMethod(cls, mname);
        } else {
            mfb = new NormalUserMethod(cls, mname);
        }

        m = new QoreMethod(cls, mfb, n_static);
        // a method that the loader of an AOT image creates has the sequence of its declaration (issue #7169)
        if (decl_seq >= 0) {
            m->priv->decl_seq = static_cast<uint64_t>(decl_seq);
        }
    }

    // add this variant to the method
    if (m->priv->addUserVariant(func.release())) {
        if (is_new)
            delete m;
        return -1;
    }

    //printd(5, "qore_class_private::addUserMethod() %s %s::%s(%s) f: %p (%d) new: %d\n", privpub(f->getAccess()),
    //  tname, mname, f->getSignature()->getSignatureText(), f, ((QoreReferenceCounter*)f)->reference_count(),
    //  is_new);

    // set the pointer from the variant back to the owning method
    if (n_static) {
        f->setMethod(m);
    } else {
        f->setNormalUserMethod(m, &selfid);
    }

    // add the new method to the class if it's a new method
    if (is_new) {
        if (n_static) {
            shm[m->getName()] = m;
        } else {
            hm[m->getName()] = m;
        }
    }

    // add this variant to the abstract map if it's an abstract variant
    if (f->isAbstract()) {
        assert(!n_static);
        if (!f->hasBody()) {
            //printd(5, "qore_class_private::addUserMethod() this: %p adding abstract method variant %s::%s()\n",
            //  this, name.c_str(), mname);
            ahm.parseAddAbstractVariant(mname, f);
        } else {
            // this is a concrete method variant that must have an abstract implementation in a parent class
            f->clearAbstract();
            ahm.parseOverrideAbstractVariant(mname, f);
        }
    } else if (!n_static && !con && !dst)
        ahm.parseOverrideAbstractVariant(mname, f);

    qore_bump_method_dispatch_epoch();
    return 0;
}

void QoreClass::addMethod(const char* nme, q_method_t m, ClassAccess access, int64 flags, int64 domain,
        const QoreTypeInfo* returnTypeInfo, unsigned num_params, ...) {
    type_vec_t typeList;
    arg_vec_t defaultArgList;
    name_vec_t nameList;
    if (num_params) {
        va_list args;
        va_start(args, num_params);
        qore_process_params(num_params, typeList, defaultArgList, nameList, args);
        va_end(args);
    }

    priv->addBuiltinMethod(nme, BuiltinNormalMethodValueVariant::create(m, access, false, flags, domain, returnTypeInfo,
        typeList, defaultArgList, nameList));
}

void QoreClass::addConstMethod(const char* nme, q_method_t m, ClassAccess access, int64 flags, int64 domain,
        const QoreTypeInfo* returnTypeInfo, unsigned num_params, ...) {
    type_vec_t typeList;
    arg_vec_t defaultArgList;
    name_vec_t nameList;
    if (num_params) {
        va_list args;
        va_start(args, num_params);
        qore_process_params(num_params, typeList, defaultArgList, nameList, args);
        va_end(args);
    }

    priv->addBuiltinMethod(nme, BuiltinNormalMethodValueVariant::create(m, access, false, flags, domain, returnTypeInfo,
        typeList, defaultArgList, nameList, true));
}

void QoreClass::addMethod(const void* ptr, const char* nme, q_external_method_t m, ClassAccess access, int64 flags,
        int64 domain, const QoreTypeInfo* returnTypeInfo, const type_vec_t& typeList, const arg_vec_t& defaultArgList,
        const name_vec_t& nameList) {
    priv->addBuiltinMethod(nme, new BuiltinExternalNormalMethodValueVariant(ptr, m, access, false, flags, domain,
        returnTypeInfo, typeList, defaultArgList, nameList));
}

void QoreClass::addConstMethod(const void* ptr, const char* nme, q_external_method_t m, ClassAccess access,
        int64 flags, int64 domain, const QoreTypeInfo* returnTypeInfo, const type_vec_t& typeList,
        const arg_vec_t& defaultArgList, const name_vec_t& nameList) {
    priv->addBuiltinMethod(nme, new BuiltinExternalNormalMethodValueVariant(ptr, m, access, false, flags, domain,
        returnTypeInfo, typeList, defaultArgList, nameList, true));
}

void QoreClass::addStaticMethod(const char* nme, q_func_t m, ClassAccess access, int64 flags, int64 domain,
        const QoreTypeInfo* returnTypeInfo, unsigned num_params, ...) {
    type_vec_t typeList;
    arg_vec_t defaultArgList;
    name_vec_t nameList;
    if (num_params) {
        va_list args;
        va_start(args, num_params);
        qore_process_params(num_params, typeList, defaultArgList, nameList, args);
        va_end(args);
    }

    priv->addBuiltinStaticMethod(nme, new BuiltinStaticMethodValueVariant(m, access, false, flags, domain,
        returnTypeInfo, typeList, defaultArgList, nameList));
}

void QoreClass::addStaticMethod(const void* ptr, const char* nme, q_external_static_method_t m, ClassAccess access,
        int64 flags, int64 domain, const QoreTypeInfo* returnTypeInfo, const type_vec_t& typeList,
        const arg_vec_t& defaultArgList, const name_vec_t& nameList) {
    priv->addBuiltinStaticMethod(nme, new BuiltinExternalStaticMethodValueVariant(ptr, m, access, false, flags,
        domain, returnTypeInfo, typeList, defaultArgList, nameList));
}

void QoreClass::addConstructor(q_constructor_t m, ClassAccess access, int64 n_flags, int64 n_domain,
        unsigned num_params, ...) {
    type_vec_t typeList;
    arg_vec_t defaultArgList;
    name_vec_t nameList;
    if (num_params) {
        va_list args;
        va_start(args, num_params);
        qore_process_params(num_params, typeList, defaultArgList, nameList, args);
        va_end(args);
    }
    // the variant of a class with the flag runs the constructors of its base classes in the constructor (qore#8874)
    priv->addBuiltinConstructor(priv->ctor_runs_bcl
        ? new BuiltinConstructorRunningBaseClassesValueVariant(m, access, n_flags, n_domain, typeList, defaultArgList,
            nameList)
        : new BuiltinConstructorValueVariant(m, access, n_flags, n_domain, typeList, defaultArgList, nameList));
}

void QoreClass::addConstructor(const void* ptr, q_external_constructor_t m, ClassAccess access, int64 n_flags,
        int64 n_domain, const type_vec_t& typeList, const arg_vec_t& defaultArgList, const name_vec_t& nameList) {
    // see addConstructor(q_constructor_t, ...)
    priv->addBuiltinConstructor(priv->ctor_runs_bcl
        ? new BuiltinExternalConstructorRunningBaseClassesValueVariant(ptr, m, access, n_flags, n_domain, typeList,
            defaultArgList, nameList)
        : new BuiltinExternalConstructorValueVariant(ptr, m, access, n_flags, n_domain, typeList, defaultArgList,
            nameList));
}

void QoreClass::addAbstractMethod(const char *n_name, ClassAccess access, int64 n_flags,
        const QoreTypeInfo* returnTypeInfo, unsigned num_params, ...) {
    type_vec_t typeList;
    arg_vec_t defaultArgList;
    name_vec_t nameList;
    if (num_params) {
        va_list args;
        va_start(args, num_params);
        qore_process_params(num_params, typeList, defaultArgList, nameList, args);
        va_end(args);
    }
    //printd(5, "QoreClass::addAbstractMethodVariantExtended3() %s::%s() num_params: %d\n", getName(), n_name,
    //  num_params);

    priv->addBuiltinMethod(n_name, new BuiltinAbstractMethodVariant(access, n_flags, returnTypeInfo, typeList,
        defaultArgList, nameList));
}

void QoreClass::addConstAbstractMethod(const char* n_name, ClassAccess access, int64 n_flags,
        const QoreTypeInfo* returnTypeInfo, unsigned num_params, ...) {
    type_vec_t typeList;
    arg_vec_t defaultArgList;
    name_vec_t nameList;
    if (num_params) {
        va_list args;
        va_start(args, num_params);
        qore_process_params(num_params, typeList, defaultArgList, nameList, args);
        va_end(args);
    }
    //printd(5, "QoreClass::addConstAbstractMethod() %s::%s() num_params: %d\n", getName(), n_name, num_params);

    priv->addBuiltinMethod(n_name, new BuiltinAbstractMethodVariant(access, n_flags, returnTypeInfo, typeList,
        defaultArgList, nameList, true));
}

void QoreClass::addAbstractMethod(const char* n_name, ClassAccess access, int64 n_flags,
        const QoreTypeInfo* returnTypeInfo, const type_vec_t& typeList, const arg_vec_t& defaultArgList,
        const name_vec_t& nameList) {
    priv->addBuiltinMethod(n_name, new BuiltinAbstractMethodVariant(access, n_flags, returnTypeInfo, typeList,
        defaultArgList, nameList));
}

void QoreClass::addConstAbstractMethod(const char* n_name, ClassAccess access, int64 n_flags,
        const QoreTypeInfo* returnTypeInfo, const type_vec_t& typeList, const arg_vec_t& defaultArgList,
        const name_vec_t& nameList) {
    priv->addBuiltinMethod(n_name, new BuiltinAbstractMethodVariant(access, n_flags, returnTypeInfo, typeList,
        defaultArgList, nameList, true));
}

// sets a builtin function as class destructor - no duplicate checking is made
void QoreClass::setDestructor(q_destructor_t m) {
    // see setReleasePrivateDataAfterDestructors()
    assert(!priv->release_private_data_after_dtors.load(std::memory_order_relaxed));
    priv->addBuiltinDestructor(new BuiltinDestructorVariant(m));
}

// sets a builtin function as class destructor - no duplicate checking is made
void QoreClass::setDestructor(const void *ptr, q_external_destructor_t m) {
    // see setReleasePrivateDataAfterDestructors()
    assert(!priv->release_private_data_after_dtors.load(std::memory_order_relaxed));
    priv->addBuiltinDestructor(new BuiltinExternalDestructorVariant(ptr, m));
}

// sets a builtin function as class copy constructor - no duplicate checking is made
void QoreClass::setCopy(q_copy_t m) {
    priv->addBuiltinCopyMethod(new BuiltinCopyVariant(this, m));
}

// sets a builtin function as class copy constructor - no duplicate checking is made
void QoreClass::setCopy(const void* ptr, q_external_copy_t m) {
    priv->addBuiltinCopyMethod(new BuiltinExternalCopyVariant(ptr, this, m));
}

// sets the final flag
void QoreClass::setFinal() {
    qore_class_private::setFinal(*this);
}

void QoreClass::setDeprecated() {
    qore_class_private::setDeprecated(*this);
}

void QoreClass::setSerializer(q_serializer_t m) {
    priv->setSerializer(m);
}

void QoreClass::setDeserializer(q_deserializer_t m) {
    priv->setDeserializer(m);
}

q_serializer_t QoreClass::getSerializer() const {
    return priv->serializer;
}

q_deserializer_t QoreClass::getDeserializer() const {
    return priv->deserializer;
}

void QoreClass::setSystemConstructor(q_system_constructor_t m) {
    priv->setBuiltinSystemConstructor(new BuiltinSystemConstructor(this, m));
}

//! returns a list of the names of the methods in declaration order
/** the list is held while the names are made, and has room for every name before the first is made, so that a
    failed allocation (std::bad_alloc) loses neither the list nor a name (qore#8071)
*/
static QoreListNode* qore_get_method_name_list(const hm_method_t& hm) {
    std::vector<QoreMethod*> methods = qore_methods_in_declaration_order(hm);
    ReferenceHolder<QoreListNode> l(new QoreListNode(stringTypeInfo), nullptr);
    if (methods.empty()) {
        return l.release();
    }
    qore_list_private* lp = qore_list_private::get(**l);
    lp->reserve(methods.size());
    for (QoreMethod* m : methods) {
        // cannot grow the list: it has room for every name
        lp->pushIntern(new QoreStringNode(m->getNameStr()));
    }
    return l.release();
}

QoreListNode* QoreClass::getMethodList() const {
    return qore_get_method_name_list(priv->hm);
}

QoreListNode* QoreClass::getStaticMethodList() const {
    return qore_get_method_name_list(priv->shm);
}

int qore_class_private::parseInitPartial() {
    // A committed class cannot be changed, so it has nothing to initialize; it can be shared with other Programs and
    // run by their threads, and a later parse in another Program that reaches it - one that imports it, or parses a
    // subclass of it - must not write its parse state.  The same holds for parseInit(), parseResolveHierarchy(),
    // initializeMembers() and parseResolveAbstract().
    if (parse_init_partial_called || sys || committed) {
        return 0;
    }

    // the class names only its own type parameters (qore#7136)
    DeclarationTypeParamScopeHelper type_param_scope;

    int err = parseResolveHierarchy();

    if (initialize() && !err) {
        err = -1;
    }

    if (initializeMembers() && !err) {
        err = -1;
    }

    // the class could be initialized out of line during initialize9)
    if (parse_init_partial_called) {
        return err;
    }

    NamespaceParseContextHelper nspch(cls->priv->getDeclaringNamespace());
    QoreParseClassHelper qpch(cls);
    if (parseInitPartialIntern() && !err) {
        err = -1;
    }

    return err;
}

int qore_class_private::parseInitPartialIntern() {
    assert(!parse_init_partial_called);
    parse_init_partial_called = true;

    //printd(5, "class_private::parseInitPartialIntern() this: %p '%s' scl: %p user_changes: %d\n", this,
    //  name.c_str(), scl, has_new_user_changes);

    int err = 0;

    // initialize parents first for abstract method handling; this recurses to the base classes that are not yet
    // initialized, once for each level of inheritance, so a long chain stops while enough stack remains (issue #6047)
    if (scl && parse_check_stack(loc)) {
        err = -1;
    } else if (scl) {
        for (bclist_t::iterator i = scl->begin(), e = scl->end(); i != e; ++i) {
            if ((*i)->sclass) {
                if ((*i)->sclass->priv->parseInitPartial() && !err) {
                    err = -1;
                }

                //printd(5, "qore_class_private::parseInitPartialIntern() this: %p '%s' merging base class abstract
                //  methods from %p '%s'\n", this, name.c_str(), (*i)->sclass, (*i)->sclass->getName());

                // copy pending abstract changes from parent classes to the local class

                // the variants that the class was given by its parent classes before they made their keys from their
                // resolved types are keyed again (qore#7331)
                ahm.parseResolveSignatures(*this);

                // get parent's abstract method map; that of a builtin parent class whose data are not final can be
                // completed by another thread: a copy is merged (qore#7702)
                AbstractMethodMap copy;
                const AbstractMethodMap& mm = abstractMergeSource(*(*i)->sclass->priv, copy);

                // iterate parent's method map and merge parent changes to our method map
                for (amap_t::const_iterator ai = mm.begin(), ae = mm.end(); ai != ae; ++ai) {
                    amap_t::iterator vi = ahm.find(ai->first);
                    printd(5, "qore_class_private::parseInitPartialIntern() this: %p '%s' checking '%s::%s()' "
                        "found: %d\n", this, name.c_str(), (*i)->sclass->getName(), ai->first.c_str(), vi != ahm.end());
                    // see if there are pending normal variants...
                    hm_method_t::iterator mi = hm.find(ai->first);
                    printd(5, "qore_class_private::parseInitPartialIntern() this: %p '%s' looking for local "
                        "'%s': %d\n", this, name.c_str(), ai->first.c_str(), mi != hm.end());
                    MethodFunctionBase* f = mi == hm.end()
                        ? nullptr
                        : qore_method_private::get(*mi->second)->getFunction();
                    if (vi != ahm.end()) {
                        // the class's own variants implement the variants of every parent class (qore#7330)
                        vi->second->parseMergeBase(*(ai->second), f);
                        continue;
                    }
                    std::unique_ptr<AbstractMethod> m(new AbstractMethod(ahm.relaxed_match));
                    m->parseMergeBase(*(ai->second), f);
                    if (!m->empty()) {
                        ahm.insert(amap_t::value_type(ai->first, m.release()));
                    }
                    printd(5, "qore_class_private::parseInitPartialIntern() this: %p '%s' insert abstract method "
                        "variant %s::%s()\n", this, name.c_str(), name.c_str(), ai->first.c_str());
                }
            }
        }
    }

    return err;
}

int qore_class_private::parseInitConstants() {
    if (parse_init_constants_called || sys) {
        return 0;
    }
    parse_init_constants_called = true;

    if (has_new_user_changes) {
        // initialize constants
        if (constlist.parseInit()) {
            return -1;
        }
    }

    return 0;
}

int qore_class_private::parseInit() {
    // a committed class has nothing to initialize, and a parse in another Program sharing it must not write its parse
    // state while other threads run it (see parseInitPartial())
    if (committed) {
        return 0;
    }

    // the class names only its own type parameters (qore#7136)
    DeclarationTypeParamScopeHelper type_param_scope;

    // make sure initialize() is called first
    int err = initialize();

    //printd(5, "qore_class_private::parseInit() this: %p '%s' parse_init_called: %d parse_init_partial_called: %d\n",
    //  this, name.c_str(), parse_init_called, parse_init_partial_called);
    if (parse_init_called || sys) {
        return err;
    }

    parse_init_called = true;

    if (has_new_user_changes) {
        NamespaceParseContextHelper nspch(cls->priv->getDeclaringNamespace());
        QoreParseClassHelper qpch(cls);

        //printd(5, "qore_class_private::parseInit() this: %p '%s' set cls ctx\n", this, name.c_str());

        if (!parse_init_partial_called && parseInitPartialIntern() && !err) {
            err = -1;
        }

        // initialize methods
        for (hm_method_t::iterator i = hm.begin(), e = hm.end(); i != e; ++i) {
            if (i->second->priv->parseInit() && !err) {
                err = -1;
            }
        }

        // initialize static methods
        for (hm_method_t::iterator i = shm.begin(), e = shm.end(); i != e; ++i) {
            if (i->second->priv->parseInitStatic() && !err) {
                err = -1;
            }
        }
    }

    // issue #5591: a final method of a parent class must be reached through the whole hierarchy
    if (parseCheckFinalHierarchy() && !err) {
        err = -1;
    }

    // issue #8386: every @override method variant must match an accessible inherited variant
    if (parseCheckOverrideHierarchy() && !err) {
        err = -1;
    }

    // qore#6027: a generic parent class that is inherited through two paths has the same type arguments in both
    if (!err && parseCheckGenericParentInstantiations()) {
        err = -1;
    }

    // issue #5838: a variant that a call typed against a parent class can select must return a compatible type
    if (!err && parseCheckReturnTypeHierarchy()) {
        err = -1;
    }

    if (parseInitConstants() && !err) {
        err = -1;
    }

    if (!err) {
        parseWarnAmbiguousOverloads();
    }

    //printd(5, "qore_class_private::parseInit() this: %p cls: %p %s scl: %p\n", this, cls, name.c_str(), scl);
    return err;
}

namespace {

//! what walk_parent_classes() does after visiting a parent class
enum class ParentWalk {
    Skip,       //!< the parent class's own parent classes are not visited
    Descend,    //!< its parent classes are visited before the next parent class
    Stop,       //!< the walk ends
};

//! Visits the parent classes of \a qc depth-first, in the order of the recursion that it replaces (qore#7539)
/** For each parent class, in the order of each inheritance list, \a visit(const BCNode&, const qore_class_private&) is
    called (the class can be taken as a reference that is not const); with ParentWalk::Descend, the parent class's own
    parent classes are visited before the next one.  A visitor that takes a third argument,
    const qore_class_private&, is also given the class whose inheritance list has the parent class (the class that
    inherits it directly, qore#7410).  The walk
    has a stack of its own, not a recursion, as the depth of a hierarchy could exhaust the thread's stack.

    @param require_valid true to descend only into a hierarchy that is valid (BCList::valid)
*/
template <typename F>
void walk_parent_classes(const qore_class_private& qc, bool require_valid, F visit) {
    struct Frame {
        const BCList* list;
        size_t next;
        //! the class whose inheritance list is \a list
        const qore_class_private* child;
    };
    // in place for the common depth, so that a walk of a common hierarchy allocates nothing
    HierarchyWalkStack<Frame> stack;
    if (qc.scl && (!require_valid || qc.scl->valid)) {
        stack.push({qc.scl, 0, &qc});
    }
    while (!stack.empty()) {
        Frame& f = stack.back();
        if (f.next >= f.list->size()) {
            stack.pop();
            continue;
        }
        const BCNode* n = (*f.list)[f.next++];
        if (!n->sclass) {
            continue;
        }
        qore_class_private& pc = *qore_class_private::get(*n->sclass);
        ParentWalk r;
        if constexpr (std::is_invocable_v<F&, const BCNode&, qore_class_private&, const qore_class_private&>) {
            r = visit(*n, pc, *f.child);
        } else {
            r = visit(*n, pc);
        }
        if (r == ParentWalk::Stop) {
            return;
        }
        if (r == ParentWalk::Descend && pc.scl && (!require_valid || pc.scl->valid)) {
            // f is not used after this: the stack can be reallocated
            stack.push({pc.scl, 0, &pc});
        }
    }
}

bool is_special_method_name(const char* name) {
    return !strcmp(name, "constructor") || !strcmp(name, "destructor") || !strcmp(name, "copy")
        || !strcmp(name, "methodGate") || !strcmp(name, "memberGate") || !strcmp(name, "memberNotification");
}

void collect_base_method_names(const qore_class_private& qc, bool is_static, std::set<std::string>& names,
        std::unordered_set<qore_classid_t>& visited) {
    auto add_names = [&](const qore_class_private& c) {
        const hm_method_t& map = is_static ? c.shm : c.hm;
        for (const auto& i : map) {
            if (is_special_method_name(i.second->getName())) {
                continue;
            }
            names.insert(i.first);
        }
    };
    if (!visited.insert(qc.classID).second) {
        return;
    }
    add_names(qc);
    walk_parent_classes(qc, false, [&](const BCNode&, const qore_class_private& pc) {
        if (!visited.insert(pc.classID).second) {
            return ParentWalk::Skip;
        }
        add_names(pc);
        return ParentWalk::Descend;
    });
}

bool local_overrides_all_base_variants(MethodFunctionBase& local_func, MethodFunctionBase& base_func,
        bool relaxed_match, const QoreTypeInfo* receiver) {
    QoreFunctionIterator fiter(base_func);
    while (fiter.next()) {
        MethodVariantBase* base_variant = const_cast<MethodVariantBase*>(METHVB_const(fiter.getVariant()));
        if (local_func.parseHasVariantWithSignature(base_variant, relaxed_match, receiver)) {
            continue;
        }
        base_variant->parseResolveUserSignature();
        const AbstractFunctionSignature* base_sig = base_variant->getSignature();
        const char* base_sig_text = base_sig ? base_sig->getSignatureText() : nullptr;
        if (base_sig_text && *base_sig_text) {
            QoreFunctionIterator lifter(local_func);
            while (lifter.next()) {
                const AbstractQoreFunctionVariant* local_variant = lifter.getVariant();
                if (!local_variant) {
                    continue;
                }
                const_cast<AbstractQoreFunctionVariant*>(local_variant)->parseResolveUserSignature();
                const AbstractFunctionSignature* local_sig = local_variant->getSignature();
                const char* local_sig_text = local_sig ? local_sig->getSignatureText() : nullptr;
                if (local_sig_text && !strcmp(local_sig_text, base_sig_text)) {
                    base_sig_text = nullptr;
                    break;
                }
            }
            if (!base_sig_text) {
                continue;
            }
        }
        return false;
    }
    return true;
}

const QoreProgramLocation* get_method_warning_loc(const qore_class_private& qc, MethodFunctionBase& func) {
    if (func.numVariants()) {
        const AbstractQoreFunctionVariant* variant = func.first();
        if (variant) {
            const UserVariantBase* uvb = variant->getUserVariantBase();
            if (uvb && uvb->getUserSignature() && uvb->getUserSignature()->getParseLocation()) {
                return uvb->getUserSignature()->getParseLocation();
            }
        }
    }
    return qc.loc;
}

QoreString build_match_list(const std::vector<std::string>& matches) {
    QoreString desc;
    for (size_t i = 0; i < matches.size(); ++i) {
        if (i) {
            desc.concat(", ");
        }
        desc.concat("'");
        desc.concat(matches[i].c_str());
        desc.concat("'");
    }
    return desc;
}

std::vector<std::string> get_method_signature_list(const QoreMethod& method) {
    std::set<std::string> matches;
    MethodFunctionBase* func = qore_method_private::get(method)->getFunction();
    const QoreClass* mclass = method.getClass();
    const char* class_name = mclass ? mclass->getName() : "<unknown>";
    const char* method_name = method.getName();

    size_t added = 0;
    QoreFunctionIterator fiter(*func);
    while (fiter.next()) {
        const AbstractQoreFunctionVariant* variant = fiter.getVariant();
        const AbstractFunctionSignature* sig = variant ? variant->getSignature() : nullptr;
        if (sig && sig->getSignatureText()) {
            matches.insert(std::string(class_name) + "::" + method_name + "(" + sig->getSignatureText() + ")");
        } else {
            matches.insert(std::string(class_name) + "::" + method_name + "()");
        }
        ++added;
    }

    if (!added) {
        matches.insert(std::string(class_name) + "::" + method_name + "()");
    }

    return std::vector<std::string>(matches.begin(), matches.end());
}

void append_method_signatures(const QoreMethod& method, std::set<std::string>& matches) {
    const std::vector<std::string> sigs = get_method_signature_list(method);
    matches.insert(sigs.begin(), sigs.end());
}

QoreString build_method_overload_list(const QoreMethod& method) {
    const std::vector<std::string> sigs = get_method_signature_list(method);
    return build_match_list(sigs);
}

bool signatures_ambiguous(const AbstractFunctionSignature& a, const AbstractFunctionSignature& b, bool relaxed_match) {
    if (a.hasVarargs() != b.hasVarargs()) {
        return false;
    }

    if (a.numParams() != b.numParams()) {
        return false;
    }

    for (unsigned i = 0; i < a.numParams(); ++i) {
        const QoreTypeInfo* at = a.getParamTypeInfo(i);
        const QoreTypeInfo* bt = b.getParamTypeInfo(i);
        if (!at || !bt) {
            return true;
        }
        if (at == anyTypeInfo || bt == anyTypeInfo || at == autoTypeInfo || bt == autoTypeInfo) {
            return true;
        }

        bool match = relaxed_match
            ? (QoreTypeInfo::parseAccepts(at, bt) >= QTI_WILDCARD
                || QoreTypeInfo::parseAccepts(bt, at) >= QTI_WILDCARD)
            : (QoreTypeInfo::runtimeTypeMatch(at, bt) >= QTI_NEAR
                || QoreTypeInfo::runtimeTypeMatch(bt, at) >= QTI_NEAR);

        if (!match) {
            return false;
        }
    }

    return true;
}

QoreString build_base_class_list(const std::set<std::string>& bases) {
    QoreString desc;
    size_t i = 0;
    for (const auto& base_name : bases) {
        if (i) {
            desc.concat(", ");
        }
        desc.concat("'");
        desc.concat(base_name.c_str());
        desc.concat("'");
        ++i;
    }
    return desc;
}

// collects the methods of the parent classes that have final variants, with their names
void collect_final_methods(const qore_class_private& qc, bool is_static,
        std::vector<std::pair<std::string, const MethodFunctionBase*>>& finals,
        std::unordered_set<qore_classid_t>& visited) {
    walk_parent_classes(qc, false, [&](const BCNode&, const qore_class_private& pc) {
        if (!visited.insert(pc.classID).second) {
            return ParentWalk::Skip;
        }
        const hm_method_t& map = is_static ? pc.shm : pc.hm;
        for (const auto& mi : map) {
            if (is_special_method_name(mi.second->getName())) {
                continue;
            }
            const MethodFunctionBase* f = qore_method_private::get(*mi.second)->getFunction();
            if (f->hasFinal()) {
                finals.emplace_back(mi.first, f);
            }
        }
        return ParentWalk::Descend;
    });
}

// returns the first method of the given name found depth-first in the parent classes, as calls are resolved
const MethodFunctionBase* find_first_parent_method(const qore_class_private& qc, const std::string& name,
        bool is_static) {
    QORE_CLASS_HIERARCHY_STEP();
    const MethodFunctionBase* rv = nullptr;
    walk_parent_classes(qc, false, [&](const BCNode&, const qore_class_private& pc) {
        QORE_CLASS_HIERARCHY_STEP();
        const hm_method_t& map = is_static ? pc.shm : pc.hm;
        hm_method_t::const_iterator mi = map.find(name);
        if (mi != map.end()) {
            rv = qore_method_private::get(*mi->second)->getFunction();
            return ParentWalk::Stop;
        }
        return ParentWalk::Descend;
    });
    return rv;
}

// collects the non-static methods of the parent classes, with their names
void collect_parent_methods(const qore_class_private& qc,
        std::vector<std::pair<std::string, const MethodFunctionBase*>>& methods,
        std::unordered_set<qore_classid_t>& visited) {
    walk_parent_classes(qc, false, [&](const BCNode&, const qore_class_private& pc) {
        if (!visited.insert(pc.classID).second) {
            return ParentWalk::Skip;
        }
        for (const auto& mi : pc.hm) {
            if (is_special_method_name(mi.second->getName())) {
                continue;
            }
            methods.emplace_back(mi.first, qore_method_private::get(*mi.second)->getFunction());
        }
        return ParentWalk::Descend;
    });
}

} // namespace

int qore_class_private::parseCheckReturnTypeHierarchy() const {
    if (!scl) {
        return 0;
    }
    // with a single parent class, the parent class's check covers the variants of its hierarchy, so only the class's
    // own variants are checked; with more than one, a parent class's variants can be selected before another's
    bool single_parent = scl->size() == 1;
    // static methods are not dispatched by the object's class
    std::vector<std::pair<std::string, const MethodFunctionBase*>> methods;
    std::unordered_set<qore_classid_t> visited;
    collect_parent_methods(*this, methods, visited);
    // the first method of each name in the parent classes: the methods are collected in the order in which
    // find_first_parent_method() searches the parent classes, so this is the method that it finds, without searching
    // the hierarchy for each method (issue #6106)
    std::unordered_map<std::string, const MethodFunctionBase*> first_methods;
    if (!single_parent) {
        for (const auto& i : methods) {
            first_methods.emplace(i.first, i.second);
        }
    }
    for (const auto& i : methods) {
        hm_method_t::const_iterator mi = hm.find(i.first);
        if (single_parent && mi == hm.end()) {
            continue;
        }
        const MethodFunctionBase* start = mi != hm.end()
            ? qore_method_private::get(*mi->second)->getFunction()
            : first_methods[i.first];
        assert(start);
        if (start->checkReturnTypeResolution(*this, *i.second, single_parent)) {
            return -1;
        }
    }
    return 0;
}

namespace {

//! appends the functions of the given name that a call resolved in the class \a qc can select after its own, in the
//! order of an inheritance list: for each parent class in the order they are listed, the parent's own method, then
//! the methods of the parent's parents (as BCList::parseAddAncestors() builds the list)
void collect_hierarchy_functions(const qore_class_private& qc, const std::string& name, bool is_static, ilist_t& out,
        std::unordered_set<const qore_class_private*>& visited) {
    walk_parent_classes(qc, true, [&](const BCNode& n, qore_class_private& pcp, const qore_class_private& child) {
        // a class that the walk has seen again (a diamond, or a cycle that was not rejected yet) adds nothing: its
        // methods come first where it was seen first
        if (!visited.insert(&pcp).second) {
            return ParentWalk::Skip;
        }
        const QoreMethod* w = is_static ? pcp.parseFindLocalStaticMethod(name.c_str())
            : pcp.parseFindLocalMethod(name.c_str());
        if (w) {
            owner_set_t owners;
            if (n.access == Internal) {
                std::shared_ptr<InternalOwnerIndex> index = std::make_shared<InternalOwnerIndex>();
                owners = make_owner_set(index);
                // the class that inherits the parent class directly, not the class the walk started from (qore#7410)
                owners->add(index->get(&child));
            }
            out.push_back(INode(qore_method_private::get(*w)->getFunction(), n.access, owners));
        }
        return ParentWalk::Descend;
    });
}

} // namespace

#ifdef DEBUG
std::atomic<int64> qore_generic_parent_check_steps{0};
std::atomic<int64> qore_class_hierarchy_walk_steps{0};
std::atomic<int64> qore_live_internal_owner_sets{0};
#endif

namespace {

//! an instantiation of a generic class that a class inherits, and the direct parent class through which it does
struct GenericParentSeen {
    const QoreClass* base;
    const QoreTypeInfo* type;
    std::string via;
};

//! the name of a class type without the "object<>" of its type name: Box<int>
std::string generic_parent_name(const QoreTypeInfo* type) {
    std::string str = QoreTypeInfo::getName(type);
    if (str.compare(0, 7, "object<") == 0 && !str.empty() && str.back() == '>') {
        return str.substr(7, str.size() - 8);
    }
    return str;
}

//! the parent classes that a walk of collect_generic_parents() has expanded, with the name of the type arguments that
//! it was given for each (empty for none)
typedef std::set<std::pair<const qore_class_private*, std::string>> generic_parents_expanded_t;

//! collects the instantiations of the generic classes that \a cls inherits through all paths, in the order of the
//! parent classes; returns false and fills \a first and \a second if one class has two different instantiations
/** Each parent class is expanded once for the type arguments that the walk gives it (\a expanded): a class reached
    again through another path (a diamond) gives the instantiations that it gave when it was first reached, which are
    collected and compared already, so a walk takes steps linear in the parent class edges of the hierarchy, not in
    its paths, which a lattice of classes multiplies with each level (qore#6423).  Each level checks the stack: a
    hierarchy too deep for the thread's stack gives the parse error of the stack limit (\a stack_error is set, the
    instantiations are not compared; qore#7539).  Leaving them out changes neither
    the first two different instantiations found nor the paths that they are reported through: an instantiation that
    is reached again was compared with every other when it was first collected.  The type arguments are compared by
    name: a type parameter left in them is one of the class whose instantiations are checked, the same on every path,
    or one of a generic parent class inherited without type arguments, whose instantiations are never compared.
*/
bool collect_generic_parents(const qore_class_private& cls, const QoreTypeInfo* source, const std::string& via,
        std::vector<GenericParentSeen>& seen, std::unordered_set<const qore_class_private*>& path,
        generic_parents_expanded_t& expanded, GenericParentSeen*& first, GenericParentSeen& second,
        const QoreProgramLocation* loc, bool& stack_error) {
    if (!cls.scl || !cls.scl->valid) {
        return true;
    }
    if (parse_check_stack(loc)) {
        stack_error = true;
        return false;
    }
    for (auto& i : *cls.scl) {
        QORE_GENERIC_PARENT_CHECK_STEP();
        QoreClass* pc = i->sclass;
        if (!pc) {
            continue;
        }
        const qore_class_private* pcp = qore_class_private::get(*pc);
        // the direct parent of the class that is checked, through which the path goes
        const std::string pvia = via.empty() ? std::string(pc->getName()) : via;
        const QoreTypeInfo* subst = nullptr;
        if (i->type_info) {
            subst = source ? qore_substitute_type_params_if_needed(i->type_info, source) : i->type_info;
        }
        const QoreParameterizedClassTypeInfo* pti = subst ? QoreTypeInfo::getParameterizedClassType(subst) : nullptr;
        if (pti) {
            // type arguments that contain a type parameter are known when the class is instantiated
            const bool concrete = !qore_type_contains_type_parameter(subst);
            bool collected = false;
            for (auto& s : seen) {
                if (!qore_class_private::sameDeclaration(s.base, pti->getBaseClass())) {
                    continue;
                }
                // the instantiation was collected and compared with the others already
                if (!strcmp(QoreTypeInfo::getName(s.type), QoreTypeInfo::getName(subst))) {
                    collected = true;
                    break;
                }
                if (concrete && !qore_type_contains_type_parameter(s.type)) {
                    first = &s;
                    second = {pti->getBaseClass(), subst, pvia};
                    return false;
                }
            }
            if (!collected) {
                seen.push_back({pti->getBaseClass(), subst, pvia});
            }
        }
        // a class on the path is its own ancestor (an error reported by the parse of the hierarchy)
        if (path.count(pcp)) {
            continue;
        }
        // a parent class that the walk has expanded for the same type arguments gives nothing new
        if (!expanded.emplace(pcp, pti ? std::string(QoreTypeInfo::getName(subst)) : std::string()).second) {
            continue;
        }
        path.insert(pcp);
        const bool ok = collect_generic_parents(*pcp, pti ? subst : nullptr, pvia, seen, path, expanded, first,
            second, loc, stack_error);
        path.erase(pcp);
        if (!ok) {
            return false;
        }
    }
    return true;
}

} // namespace

int qore_class_private::parseCheckGenericParentInstantiations() const {
    if (!scl || !scl->valid) {
        return 0;
    }
    std::vector<GenericParentSeen> seen;
    std::unordered_set<const qore_class_private*> path;
    path.insert(this);
    generic_parents_expanded_t expanded;
    GenericParentSeen* first = nullptr;
    GenericParentSeen second;
    bool stack_error = false;
    if (collect_generic_parents(*this, nullptr, std::string(), seen, path, expanded, first, second, loc,
            stack_error)) {
        return 0;
    }
    // the parse error of the stack limit was raised
    if (stack_error) {
        return -1;
    }
    parse_error(*loc, "class '%s' inherits generic class '%s' with different type arguments: '%s' through '%s' and "
        "'%s' through '%s'", name.c_str(), second.base->getName(), generic_parent_name(first->type).c_str(),
        first->via.c_str(), generic_parent_name(second.type).c_str(), second.via.c_str());
    return -1;
}

int qore_class_private::parseCheckFinalHierarchy() const {
    // a hierarchy that was rejected (a class that is its own ancestor) has its parse error already
    if (!scl || !scl->valid) {
        return 0;
    }
    for (bool is_static : {false, true}) {
        std::vector<std::pair<std::string, const MethodFunctionBase*>> finals;
        std::unordered_set<qore_classid_t> visited;
        collect_final_methods(*this, is_static, finals, visited);
        const hm_method_t& map = is_static ? shm : hm;
        for (const auto& i : finals) {
            hm_method_t::const_iterator mi = map.find(i.first);
            const MethodFunctionBase* start;
            bool local = mi != map.end();
            if (local) {
                start = qore_method_private::get(*mi->second)->getFunction();
            } else {
                start = find_first_parent_method(*this, i.first, is_static);
            }
            // the parent class with the final method is a parent class, so a method of the name is always found
            assert(start);
            // the order in which the class's calls select a variant, from the hierarchy as it is now: the inheritance
            // list of the method was built when the method was added, and misses the methods of a parent's parents
            // if the parent had not resolved its own parent classes then (qore#5994)
            ilist_t hierarchy;
            hierarchy.push_back(INode(const_cast<MethodFunctionBase*>(start), Public));
            const qore_class_private& start_class = local ? *this
                : *qore_class_private::get(*const_cast<QoreClass*>(start->getClass()));
            std::unordered_set<const qore_class_private*> walked;
            walked.insert(&start_class);
            collect_hierarchy_functions(start_class, i.first, is_static, hierarchy, walked);
            if (start->checkFinalResolution(*this, *i.second, local, &hierarchy)) {
                return -1;
            }
        }
    }
    return 0;
}

bool MethodFunctionBase::hasOverrideVariant() const {
    for (vlist_t::const_iterator vi = vlist.begin(), ve = vlist.end(); vi != ve; ++vi) {
        if (METHVB_const(*vi)->isOverride()) {
            return true;
        }
    }
    return false;
}

int MethodFunctionBase::checkOverride(const std::vector<const MethodFunctionBase*>& ancestors, bool has_bases) const {
    int err = 0;
    const char* mname = getName();
    for (vlist_t::const_iterator vi = vlist.begin(), ve = vlist.end(); vi != ve; ++vi) {
        MethodVariantBase* cv = const_cast<MethodVariantBase*>(METHVB_const(*vi));
        if (!cv->isOverride()) {
            continue;
        }
        cv->parseResolveUserSignature();
        const AbstractFunctionSignature* csig = cv->getSignature();
        const UserSignature* usig = dynamic_cast<const UserSignature*>(csig);
        const QoreProgramLocation* loc = usig ? usig->getParseLocation() : &loc_builtin;
        if (!has_bases) {
            parse_error(*loc, "method '%s::%s(%s)' is declared @override, but class '%s' has no base classes",
                qc->getName(), mname, csig->getSignatureText(), qc->getName());
            err = -1;
            continue;
        }
        bool matched = false;
        unsigned csig_np = csig->numParams();
        bool csig_varargs = csig->hasVarargs();
        const UserSignature* cusig = csig->declaresTypeParameters() ? usig : nullptr;
        const qore_class_private& cls = *qore_class_private::get(*qc);
        for (const MethodFunctionBase* am : ancestors) {
            const QoreTypeInfo* receiver = cls.findParameterizedBaseTypeInfo(nullptr, am->getClass(), false);
            for (vlist_t::const_iterator avi = am->vlist.begin(), ave = am->vlist.end(); avi != ave; ++avi) {
                MethodVariantBase* bv = const_cast<MethodVariantBase*>(METHVB_const(*avi));
                if (bv->getAccess() == Internal && !bv->isAbstract()) {
                    continue;
                }
                bv->parseResolveUserSignature();
                const AbstractFunctionSignature* bsig = bv->getSignature();
                if (bsig->numParams() != csig_np || bsig->hasVarargs() != csig_varargs) {
                    continue;
                }
                const UserSignature* busig = bsig->declaresTypeParameters()
                    ? dynamic_cast<const UserSignature*>(bsig) : nullptr;
                QoreTypeParamInstantiation b_inst;
                if (cusig || busig) {
                    if (!cusig || !busig || cusig->getTypeParameterCount() != busig->getTypeParameterCount()) {
                        continue;
                    }
                    b_inst.owner = busig;
                    for (size_t i = 0, e = cusig->getTypeParameterCount(); i < e; ++i) {
                        b_inst.type_args.push_back(cusig->getTypeParameterType(i));
                    }
                    bool bounds_ok = true;
                    for (size_t i = 0, e = cusig->getTypeParameterCount(); i < e; ++i) {
                        const QoreTypeInfo* cb = cusig->getTypeParameterBoundTypeInfo(i);
                        const QoreTypeInfo* bb = qore_substitute_type_params_if_needed(
                            busig->getTypeParameterBoundTypeInfo(i), receiver, &b_inst);
                        if (!QoreTypeInfo::equal(cb, bb)) {
                            bounds_ok = false;
                            break;
                        }
                    }
                    if (!bounds_ok) {
                        continue;
                    }
                }
                bool sig_match = true;
                for (unsigned pi = 0; pi < csig_np; ++pi) {
                    const QoreTypeInfo* bti = bsig->getParamTypeInfo(pi);
                    if (receiver || busig) {
                        bti = qore_substitute_type_params_if_needed(bti, receiver, busig ? &b_inst : nullptr);
                    }
                    if (!QoreTypeInfo::isInputIdentical(csig->getParamTypeInfo(pi), bti)) {
                        sig_match = false;
                        break;
                    }
                }
                if (sig_match) {
                    matched = true;
                    break;
                }
            }
            if (matched) {
                break;
            }
        }
        if (!matched) {
            if (ancestors.empty()) {
                parse_error(*loc, "method '%s::%s(%s)' is declared @override, but no base class defines method '%s()'",
                    qc->getName(), mname, csig->getSignatureText(), mname);
            } else {
                parse_error(*loc, "method '%s::%s(%s)' is declared @override, but does not match any inherited "
                    "variant of '%s()'", qc->getName(), mname, csig->getSignatureText(), mname);
            }
            err = -1;
        }
    }
    return err;
}

int qore_class_private::parseCheckOverrideHierarchy() const {
    // a hierarchy that was rejected (a class that is its own ancestor) has its parse error already
    if (scl && !scl->valid) {
        return 0;
    }
    int err = 0;
    for (const auto& entry : hm) {
        const QoreMethod* qm = entry.second;
        if (!qm || is_special_method_name(entry.first.c_str())) {
            continue;
        }
        const MethodFunctionBase* func = qore_method_private::get(*qm)->getFunction();
        if (!func || !func->hasOverrideVariant()) {
            continue;
        }
        const char* mname = entry.first.c_str();
        std::vector<const MethodFunctionBase*> ancestors;
        if (scl) {
            std::unordered_set<const qore_class_private*> visited;
            visited.insert(this);
            walk_parent_classes(*this, true, [&](const BCNode& n, qore_class_private& pcp,
                    const qore_class_private& child) {
                // a private:internal inheritance edge is visible only to the direct child that declared it
                if (n.access == Internal && &child != this) {
                    return ParentWalk::Skip;
                }
                if (!visited.insert(&pcp).second) {
                    return ParentWalk::Skip;
                }
                if (const QoreMethod* bm = pcp.parseFindLocalMethod(mname)) {
                    ancestors.push_back(qore_method_private::get(*bm)->getFunction());
                }
                return ParentWalk::Descend;
            });
        }
        if (func->checkOverride(ancestors, scl != nullptr) && !err) {
            err = -1;
        }
    }
    return err;
}

void qore_class_private::parseWarnAmbiguousOverloads() {
    if (sys || !scl || !parse_check_parse_option(PO_REQUIRE_TYPES) || parse_check_parse_option(PO_IN_MODULE)) {
        return;
    }

    bool relaxed_match = ahm.relaxed_match;

    // warn when a local method hides base class overloads
    for (const auto& i : hm) {
        QoreMethod* local_method = i.second;
        if (is_special_method_name(local_method->getName())) {
            continue;
        }

        MethodFunctionBase* local_func = qore_method_private::get(*local_method)->getFunction();
        std::set<std::string> hidden_base_names;
        std::set<std::string> match_set;
        bool hides_variants = false;
        bool ambiguous_signatures = false;

        append_method_signatures(*local_method, match_set);

        for (auto& bci : *scl) {
            if (!bci->sclass) {
                continue;
            }
            const QoreMethod* base_method = bci->parseFindNormalMethod(local_method->getName(), this, true);
            if (!base_method) {
                continue;
            }

            MethodFunctionBase* base_func = qore_method_private::get(*base_method)->getFunction();
            if (base_func->numVariants() > 1
                && !local_overrides_all_base_variants(*local_func, *base_func, relaxed_match, cls->getTypeInfo())) {
                if (local_func->parseHasAmbiguousSignature(*base_func, relaxed_match)) {
                    ambiguous_signatures = true;
                }
                const QoreClass* base_class = base_method->getClass();
                if (base_class) {
                    hidden_base_names.insert(base_class->getName());
                }
                append_method_signatures(*base_method, match_set);
                hides_variants = true;
            }
        }

        if (hides_variants && ambiguous_signatures) {
            std::vector<std::string> matches(match_set.begin(), match_set.end());
            QoreString match_list = build_match_list(matches);
            QoreString base_list = build_base_class_list(hidden_base_names);
            QoreString local_list = build_method_overload_list(*local_method);
            QoreStringNode* desc = new QoreStringNode;
            if (local_func->numVariants() > 1) {
                desc->sprintf("method overloads %s hide overloaded variants from base class(es) %s; matches: %s; "
                    "calls will resolve to overloads %s; use a fully-qualified base class path in the call or "
                    "rename the object to remove ambiguity; consider adjusting one or more signatures to "
                    "disambiguate the overloads (for example, add distinct parameter types or remove default "
                    "arguments)", local_list.c_str(), base_list.c_str(), match_list.c_str(), local_list.c_str());
            } else {
                desc->sprintf("method %s hides overloaded variants from base class(es) %s; matches: %s; calls will "
                    "resolve to %s; use a fully-qualified base class path in the call or rename the object to "
                    "remove ambiguity; consider adjusting one or more signatures to disambiguate the overloads (for "
                    "example, add distinct parameter types or remove default arguments)", local_list.c_str(),
                    base_list.c_str(), match_list.c_str(), local_list.c_str());
            }
            qore_program_private::makeParseWarning(getProgram(), *get_method_warning_loc(*this, *local_func),
                QP_WARN_AMBIGUOUS_OVERLOAD, "AMBIGUOUS-OVERLOAD", desc);
        }
    }

    // warn when multiple base classes supply a method with the same name; only a name in the hierarchies of two
    // base classes can have two providers, and looking up each name of the hierarchy through each base class would
    // take time that grows with the square of the depth of the hierarchy for each class (issue #6106)
    if (scl->size() < 2) {
        return;
    }
    std::set<std::string> base_names;
    // the number of base classes with each name in their hierarchy
    std::unordered_map<std::string, unsigned> name_count;
    for (auto& bci : *scl) {
        if (!bci->sclass) {
            continue;
        }
        std::set<std::string> names;
        std::unordered_set<qore_classid_t> visited;
        collect_base_method_names(*bci->sclass->priv, false, names, visited);
        for (const auto& i : names) {
            ++name_count[i];
        }
        base_names.merge(names);
    }

    for (const auto& name_it : base_names) {
        if (hm.find(name_it) != hm.end() || name_count[name_it] < 2) {
            continue;
        }

        const QoreMethod* resolved_method = nullptr;
        std::set<std::string> provider_names;
        std::set<std::string> match_set;
        for (auto& bci : *scl) {
            if (!bci->sclass) {
                continue;
            }
            const QoreMethod* base_method = bci->parseFindNormalMethod(name_it.c_str(), this, true);
            if (!base_method) {
                continue;
            }
            if (!resolved_method) {
                resolved_method = base_method;
            }
            const QoreClass* method_class = base_method->getClass();
            if (method_class) {
                provider_names.insert(method_class->getName());
            }
            append_method_signatures(*base_method, match_set);
        }

        if (provider_names.size() > 1 && resolved_method) {
            std::vector<std::string> matches(match_set.begin(), match_set.end());
            QoreString match_list = build_match_list(matches);
            QoreString resolved_list = build_method_overload_list(*resolved_method);
            QoreStringNode* desc = new QoreStringNode;
            if (qore_method_private::get(*resolved_method)->getFunction()->numVariants() > 1) {
                desc->sprintf("method name '%s()' in class '%s' is ambiguous in calls; matches: %s; calls will "
                    "resolve to overloads %s; use a fully-qualified base class path in the call or rename the "
                    "object to remove ambiguity", name_it.c_str(), name.c_str(), match_list.c_str(),
                    resolved_list.c_str());
            } else {
                desc->sprintf("method name '%s()' in class '%s' is ambiguous in calls; matches: %s; calls will "
                    "resolve to %s; use a fully-qualified base class path in the call or rename the object to "
                    "remove ambiguity", name_it.c_str(), name.c_str(), match_list.c_str(), resolved_list.c_str());
            }
            qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_AMBIGUOUS_OVERLOAD,
                "AMBIGUOUS-OVERLOAD", desc);
        }
    }

    // no warnings for static methods; they are not inherited
}

int qore_class_private::parseResolveHierarchy() {
    // nothing is resolved again for a committed user class (see parseInitPartial()); builtin classes are resolved
    // when they are registered (see finalizeBuiltin())
    if (!parse_resolve_hierarchy && !(committed && !sys)) {
        parse_resolve_hierarchy = true;

        if (!scl) {
            return 0;
        }

        // the base classes are named in the class's own type parameters, also when the hierarchy is resolved on
        // demand while generic code is parsed (qore#7136)
        DeclarationTypeParamScopeHelper type_param_scope;

        qcp_set_t qcp_set = {this};
        // issue #2657: initialize class hierarchy first before initializing code and members
        return initializeHierarchy(qcp_set);
    }

    return 0;
}

//! returns true if resolving the abstract methods of the class \a qc gives it a method of its own of the name, which it
//! does not have yet (the test of AbstractMethodMap::parseInit(), qore#7411)
static bool parse_abstract_creates_method(const qore_class_private& qc, const char* mname) {
    if (qc.parse_resolve_abstract || qc.committed || qc.sys || !qc.scl || qc.parseFindLocalMethod(mname)) {
        return false;
    }
    amap_t::const_iterator i = qc.ahm.find(mname);
    if (i == qc.ahm.end()) {
        return false;
    }
    // the class gets a method of its own of the name when a parent class has a concrete variant of an abstract variant
    // of the name that the class has
    for (const vmap_t::value_type& vi : i->second->vlist) {
        ClassAccess va = Public;
        if (qc.scl->matchNonAbstractVariant(i->first, vi.second, va, qc.cls->getTypeInfo(), &qc)) {
            return true;
        }
    }
    return false;
}

bool qore_class_private::runtimeCallsOwnMethod(const QoreMethod& m, const qore_class_private& class_ctx) const {
    return (m.getAccess() == Internal && isClassContext(&class_ctx)) || inheritsClassContext(class_ctx);
}

bool qore_class_private::parseNeedsReceiverDispatch(const QoreClass& receiver, const QoreMethod* method) {
    if (!method || method->getAccess() != Internal) {
        return false;
    }
    const qore_class_private* owner = get(*method->getClass());
    qore_class_private* qc = get(const_cast<QoreClass&>(receiver));
    if (qc->isClassContext(owner)) {
        return false;
    }
    qc->initialize();
    return !qc->inheritsClassContext(*owner);
}

bool qore_class_private::parseCalledAsOwnMethod(const QoreMethod& m, const qore_class_private* class_ctx) {
    if (!class_ctx || !qore_class_private::get(*m.getClass())->sameClass(*class_ctx)) {
        return false;
    }
    const qore_method_private* mp = qore_method_private::get(m);
    return mp->getAccess() == Internal
        || (!m.isStatic() && mp->getFunction()->hasPrivateInternalVariants() && !mp->isAbstract());
}

bool qore_class_private::parseAbstractMethodPending(const char* mname) const {
    if (parse_resolve_abstract || committed || sys || !scl || parseFindLocalMethod(mname)) {
        return false;
    }
    // the class gets a method of its own of the name when it gets one itself, or when a parent class gets one: the
    // variants of a class that a parent class inherits with private:internal access are not reached from this class
    // by the test of the class itself, and the method that the parent class creates implements the abstract variants
    // of this class; the hierarchy is walked iteratively, each class once, so that the walk is linear in the hierarchy,
    // not in its paths, as in BCList::matchNonAbstractVariant() (issue #6499)
    std::vector<const qore_class_private*> stack{this};
    qcp_set_t visited;
    while (!stack.empty()) {
        const qore_class_private* qc = stack.back();
        stack.pop_back();
        if (!visited.insert(const_cast<qore_class_private*>(qc)).second) {
            continue;
        }
        QORE_CLASS_HIERARCHY_WALK_STEP();
        if (parse_abstract_creates_method(*qc, mname)) {
            return true;
        }
        if (qc->scl) {
            for (const BCNode* n : *qc->scl) {
                if (n->sclass) {
                    stack.push_back(qore_class_private::get(*n->sclass));
                }
            }
        }
    }
    return false;
}

const QoreTypeInfo* qore_class_private::parseAbstractMethodPendingReturnType(const char* mname,
        const type_vec_t& arg_types, const qore_class_private* class_ctx) const {
    assert(scl);
    // the method that resolving the abstract methods gives the class has the variants of the methods of the name of
    // all the classes of its hierarchy: the variant that the call is bound to is the one that the method of one of
    // them selects for the arguments, as it is the best of its own variants and of those of its parent classes, so the
    // type is that of the variants that they all select, if they have the same; the hierarchy is walked iteratively,
    // each class once (issue #6499)
    const QoreTypeInfo* rv = nullptr;
    bool found = false;
    // the classes to search, each with true if a path to it from the class is not public
    std::vector<std::pair<const qore_class_private*, bool>> stack;
    for (const BCNode* n : *scl) {
        if (n->sclass) {
            stack.emplace_back(qore_class_private::get(*n->sclass), n->access > Public);
        }
    }
    qcp_set_t visited;
    while (!stack.empty()) {
        std::pair<const qore_class_private*, bool> i = stack.back();
        stack.pop_back();
        const qore_class_private* qc = i.first;
        if (!visited.insert(const_cast<qore_class_private*>(qc)).second) {
            continue;
        }
        QORE_CLASS_HIERARCHY_WALK_STEP();
        const QoreMethod* m = qc->parseFindLocalMethod(mname);
        if (m && !m->isStatic()) {
            // the variants of a class reached through a path that is not public can be inaccessible in the method
            // that the class gets, and the return type of a method of a generic class names its type parameters,
            // which the specialization that the class inherits substitutes: the type is known once the call is bound
            if (i.second || qc->cls->hasTypeParameters()) {
                return nullptr;
            }
            bool runtime_possible;
            const AbstractQoreFunctionVariant* v = qore_method_private::get(*m)->getFunction()
                ->parseFindVariantNoDiagnostics(arg_types, class_ctx, nullptr, nullptr, nullptr, &runtime_possible);
            if (v) {
                const QoreTypeInfo* t = v->parseGetReturnTypeInfo();
                if (!found) {
                    rv = t;
                    found = true;
                } else if (!QoreTypeInfo::equal(rv, t)) {
                    return nullptr;
                }
            } else if (runtime_possible) {
                // a variant selected at run time can give the call another type
                return nullptr;
            }
        }
        if (qc->scl) {
            for (const BCNode* n : *qc->scl) {
                if (n->sclass) {
                    stack.emplace_back(qore_class_private::get(*n->sclass), i.second || n->access > Public);
                }
            }
        }
    }
    return rv;
}

void qore_class_private::resolveAbstractIntern() {
    assert(scl);
    // the methods that the parent classes have created by resolving abstract methods are in the inheritance lists
    // of the class's methods (qore#7307)
    parseUpdateAbstractAncestors(false);

    // the variants that the class was given by a parent class that made their keys from their resolved types
    // only after the class was initialized (a subclass initialized while its parent class is initialized: by a
    // default argument of a method of the parent class) are keyed again; the parent classes are initialized now
    // (qore#7331)
    ahm.parseResolveSignatures(*this);

    // the abstract variants that the parent classes have implemented since they were merged are not pending here
    // (qore#7206)
    ahm.parseDropResolvedInParents(*this, *scl);

    // search for new concrete variants of abstract variants last
    abstract_dispatch_changed = ahm.parseInit(*this, scl);
}

bool qore_class_private::parseResolveAbstract() {
    // nothing is resolved again for a committed user class (see parseInitPartial())
    if (!parse_resolve_abstract && !(committed && !sys)) {
        parse_resolve_abstract = true;

        if (!scl) {
            return false;
        }

        // recurses to the base classes whose abstract methods are not yet resolved (see initializeHierarchy())
        if (parse_check_stack(loc)) {
            return false;
        }
        bool parents_changed = scl->parseResolveAbstract();

        resolveAbstractIntern();
        abstract_dispatch_changed = abstract_dispatch_changed || parents_changed;
        // A concrete variant installed on a method precedes the inherited variants checked during parseInit().
        // Recheck the effective order here and in descendants that can inherit the changed method (qore#7425).
        if (abstract_dispatch_changed && !sys && !qore_program_ops(getProgram()).parseExceptionRaised()) {
            DeclarationTypeParamScopeHelper type_param_scope;
            parseCheckReturnTypeHierarchy();
        }
    }
    return !committed && abstract_dispatch_changed;
}

//! returns true if a parent class in \a scl or one of its ancestors has created a method by resolving an abstract
//! method (qore#7307)
static bool parent_created_abstract_method(const BCList& scl) {
    for (const BCNode* n : scl) {
        if (n->sclass && qore_class_private::get(*n->sclass)->abstract_method_created) {
            return true;
        }
    }
    return false;
}

//! returns true if the method of the name has an inheritance list
/** As in initializeHierarchy(), where none of the special methods of a parsed class has been assigned yet
    (checkSpecial()), and in insertBuiltinMethod(); for a class loaded from compiled code (\a aot), as in
    QoreAOTBinaryDeserializer::commitClassesPrepare()
*/
static bool has_ancestor_list(const char* mname, bool aot) {
    if (!strcmp(mname, "constructor") || !strcmp(mname, "destructor") || !strcmp(mname, "copy")) {
        return false;
    }
    return aot || (strcmp(mname, "methodGate") && strcmp(mname, "memberGate") && strcmp(mname, "memberNotification"));
}

void qore_class_private::parseUpdateAbstractAncestors(bool aot) {
    assert(scl);
    if (!parent_created_abstract_method(*scl)) {
        return;
    }
    // the subclasses build the lists of their methods again too
    abstract_method_created = true;
    // the access of the ancestors is computed once for the lists of the methods (qore#7410)
    AncestorAccessCache ancestor_access;
    for (auto& i : hm) {
        QoreMethod* m = i.second;
        MethodFunctionBase* f = qore_method_private::get(*m)->getFunction();
        // a parsed class's methods are all new (a committed class is not resolved again)
        if ((!aot && !f->committedEmpty()) || !has_ancestor_list(m->getName(), aot)) {
            continue;
        }
        f->clearAncestors();
        scl->parseAddAncestors(m, &ancestor_access);
    }
}

//! returns true if an ancestor of a class created at run time has created a method by resolving an abstract method
/** All the ancestors are checked, not only the parent classes as in parent_created_abstract_method(): an ancestor
    that created a method incremented its generation, which changed the sums of all its descendants
    (QoreClass::runtimeResolveAbstractMethods()), and each of them rebuilds its lists from its ancestors at its next
    resolution, whatever the order of the resolutions of the classes between them (qore#7993)
*/
static bool ancestor_created_abstract_method(const BCList& scl) {
    for (auto& i : scl.sml.view()) {
        if (qore_class_private::get(*i.first)->abstract_method_created) {
            return true;
        }
    }
    return false;
}

void qore_class_private::runtimeUpdateAbstractAncestors() {
    if (!scl || !ancestor_created_abstract_method(*scl)) {
        return;
    }
    // the inheritance lists of a published class are read without a lock (qore#7702)
    assert(!isReachable());
    // as in parseUpdateAbstractAncestors()
    abstract_method_created = true;
    AncestorAccessCache ancestor_access;
    for (auto& i : hm) {
        QoreMethod* m = i.second;
        // the special methods have no inheritance lists (insertBuiltinMethod())
        if (!has_ancestor_list(m->getName(), false)) {
            continue;
        }
        qore_method_private::get(*m)->getFunction()->clearAncestors();
#ifdef DEBUG
        qore_class_abstract_resolve_write();
        qore_class_abstract_resolve_test_hook(cls, 1);
#endif
        scl->addAncestors(m, &ancestor_access);
    }
}

void qore_class_private::recheckBuiltinMethodHierarchy() {
    initialize();

    if (!scl)
        return;

    for (hm_method_t::iterator i = hm.begin(), e = hm.end(); i != e; ++i)
        scl->addNewAncestors(i->second);

    for (hm_method_t::iterator i = shm.begin(), e = shm.end(); i != e; ++i)
        scl->addNewStaticAncestors(i->second);
}

const qore_class_private* qore_class_private_get_new_copy(const qore_class_private* qc) {
    assert(qc->new_copy);
    return qore_class_private::get(*qc->new_copy);
}

int qore_class_private::checkResolveCopy(ExceptionSink* xsink) const {
    // this class and the copies of its base classes, which resolveCopy() resolves with it
    std::vector<const qore_class_private*> work = {this};
    std::unordered_set<const qore_class_private*> seen = {this};
    while (!work.empty()) {
        const qore_class_private* qc = work.back();
        work.pop_back();
        if (qc->resolve_copy_done) {
            continue;
        }
        if (!qc->ancestryFinal()) {
            xsink->raiseException("CLASS-COPY-ERROR", "cannot resolve the copy of class '%s': it was copied while the "
                "ancestry of the class or of a parent class in its hierarchy was not complete, so the copy would not "
                "get the ancestors that the class gets afterwards; copy it again once its ancestry is complete",
                qc->name.c_str());
            return -1;
        }
        // the members and abstract methods of the later ancestors likewise (qore#7701, qore#7702)
        if (!qc->dataFinal()) {
            xsink->raiseException("CLASS-COPY-ERROR", "cannot resolve the copy of class '%s': it was copied while a "
                "parent class in its hierarchy was not complete, so the copy would not get the members and abstract "
                "methods that the class gets afterwards; copy it again once the parent class is complete",
                qc->name.c_str());
            return -1;
        }
        if (!qc->scl) {
            continue;
        }
        for (BCNode* n : *qc->scl) {
            if (!n->sclass) {
                continue;
            }
            const QoreClass* bc = n->sclass->priv->new_copy;
            if (!bc) {
                xsink->raiseException("CLASS-COPY-ERROR", "cannot resolve the copy of class '%s': its base class "
                    "'%s' has not been copied", qc->name.c_str(), n->sclass->getName());
                return -1;
            }
            if (seen.insert(bc->priv).second) {
                work.push_back(bc->priv);
            }
        }
    }
    return 0;
}

void qore_class_private::resolveCopy() {
    if (resolve_copy_done)
        return;

    // the caller checked the copy with checkResolveCopy() (qore#7704)
    assert(ancestryFinal());
    assert(dataFinal());
    resolve_copy_done = true;

    // resolve inheritance lists in methods
    for (hm_method_t::iterator i = hm.begin(), e = hm.end(); i != e; ++i)
        i->second->priv->func->resolveCopy();

    for (hm_method_t::iterator i = shm.begin(), e = shm.end(); i != e; ++i)
        i->second->priv->func->resolveCopy();

    if (scl) {
        // the copies of the base classes are resolved first, without the lock of the registry of ancestries, which
        // their own resolution can take (qore#7614)
        for (auto& i : *scl) {
            assert((*i).sclass->priv->new_copy);
            (*i).sclass->priv->new_copy->priv->resolveCopy();
        }
        // the ancestry of the class is final: it is registered with no parent class, so no other thread completing an
        // ancestry reads its base classes or its list of ancestors (qore#7704)
        assert(!ancestry_linked.load(std::memory_order_acquire));
        std::vector<QoreClass*> released;
        scl->resolveCopy(released);
        for (QoreClass* c : released) {
            qore_class_private::derefClass(*c, false, false, false);
        }
    }
}

int qore_class_private::checkExistingVarMember(const char* dname, const QoreMemberInfoBaseAccess* mi,
        const QoreMemberInfoBaseAccess* omi, const qore_class_private* qc, ClassAccess oaccess, bool var) const {
    //printd(5, "qore_class_private::checkExistingVarMember() name: %s priv: %d is_priv: %d sclass: %s\n", name.c_str(), priv, is_priv, sclass->getName());

    // here we know that the member or var already exists, so either it will be a
    // duplicate declaration, in which case it is ignored if it has no type info, or it is a
    // contradictory declaration, in which case a parse exception is raised

    // if the var was previously declared public
    if (mi->access != oaccess) {
        // raise an exception only if parse exceptions are enabled
        if (qore_program_ops(getProgram()).getParseExceptionSink()) {
            QoreStringNode* desc = new QoreStringNode;
            desc->sprintf("class '%s' ", name.c_str());
            desc->concat("cannot declare ");
            desc->sprintf("%s %s ", privpub(mi->access), var ? "static variable" : "member");
            desc->sprintf("'%s' when ", dname);
            if (qc == this)
                desc->concat("this class");
            else
                desc->sprintf("base class '%s'", qc->name.c_str());
            desc->sprintf(" already declared this %s as %s", var ? "variable" : "member", privpub(oaccess));
            qore_program_private::makeParseException(getProgram(), *mi->loc, "PARSE-ERROR", desc);
        }
        return -1;
    } else if ((mi && mi->parseHasTypeInfo()) || (omi && omi->parseHasTypeInfo())) {
        if (qore_program_ops(getProgram()).getParseExceptionSink()) {
            QoreStringNode* desc = new QoreStringNode;
            desc->sprintf("%s %s ", privpub(mi->access), var ? "static variable" : "member");
            desc->sprintf("'%s' was already declared in ", dname);
            if (qc == this)
                desc->concat("this class");
            else
                desc->sprintf("base class '%s'", qc->name.c_str());
            if (mi && mi->parseHasTypeInfo())
                desc->sprintf(" with a type definition");
            desc->concat(" and cannot be declared again");
            desc->sprintf(" in class '%s'", name.c_str());
            desc->concat(" if the declaration has a type definition");

            qore_program_private::makeParseException(getProgram(), *mi->loc, "PARSE-TYPE-ERROR", desc);
        }
        return -1;
    }

    return 0;
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreValue qore_class_private::evalPseudoMethodImpl(LexicalSemanticPolicy policy, const QoreValue n, const char* nme, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) const {
   QORE_TRACE("qore_class_private::evalPseudoMethod()");

   const QoreMethod* m = runtimeFindPseudoMethod(n, nme, xsink);
   if (!m)
      return QoreValue();

   //printd(5, "qore_class_private::evalPseudoMethod() %s::%s() found method %p class %s\n", priv->name, nme, w,
   //   w->getClassName());

   return qore_method_private::evalPseudoMethodWithPolicy<Lexical>(policy, *m, xsink, rc, nullptr, n, args);
}

QoreValue qore_class_private::evalPseudoMethod(const QoreValue n, const char* nme, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) const {
    return evalPseudoMethodImpl<false>({}, n, nme, args, rc, xsink);
}

QoreValue qore_class_private::evalPseudoMethod(LexicalSemanticPolicy policy, const QoreValue n, const char* nme, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) const {
    return evalPseudoMethodImpl<true>(policy, n, nme, args, rc, xsink);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreValue qore_class_private::evalPseudoMethodImpl(LexicalSemanticPolicy policy, const QoreMethod* m, const AbstractQoreFunctionVariant* variant,
        const QoreValue n, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) const {
    return qore_method_private::evalPseudoMethodWithPolicy<Lexical>(policy, *m, xsink, rc, variant, n, args);
}

QoreValue qore_class_private::evalPseudoMethod(const QoreMethod* m, const AbstractQoreFunctionVariant* variant,
        const QoreValue n, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) const {
    return evalPseudoMethodImpl<false>({}, m, variant, n, args, rc, xsink);
}

QoreValue qore_class_private::evalPseudoMethod(LexicalSemanticPolicy policy, const QoreMethod* m, const AbstractQoreFunctionVariant* variant,
        const QoreValue n, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) const {
    return evalPseudoMethodImpl<true>(policy, m, variant, n, args, rc, xsink);
}

bool qore_class_private::parseCheckPrivateClassAccess(const qore_class_private* opc) const {
    // see if shouldBeClass is a parent class of the class currently being parsed
    //ClassAccess access1 = Public;
    //printd(5, "qore_class_private::parseCheckPrivateClassAccess(%p '%s') pc: %p '%s' found: %p\n", this,
    //  name.c_str(), opc, opc ? opc->name.c_str() : "n/a", opc ? opc->getClass(*this, access1) : nullptr);

    if (!opc)
        return false;

    // the classes by identity, never by name and signature: a class with the name and the signature of another class
    // has no private access to it (qore#7036)
    const_cast<qore_class_private*>(opc)->parseResolveHierarchy();
    ClassAccess access = Public;
    return opc->getAccessClassIntern(*this, access, true) || (scl && scl->getAccessClass(*opc, access, true));
}

bool qore_class_private::runtimeCheckPrivateClassAccess(const qore_class_private* qc) const {
    if (!qc) {
        //printd(5, "runtimeCheckPrivateClassAccess() this: %p '%s' no runtime class context: failed\n", this, name.c_str());
        return false;
    }

    ClassAccess access = Public;
    //printd(5, "runtimeCheckPrivateClassAccess() qc: %p '%s' test: %p '%s' okl: %d okr: %d\n", qc, qc->name.c_str(), this, name.c_str(), qc->getClassIntern(*this, access, true), (scl && scl->getClass(*qc, access, true)));
    // the classes by identity, never by name and signature: a class with the name and the signature of another class
    // has no private access to it (qore#7036)
    return qc->getAccessClassIntern(*this, access, true) || (scl && scl->getAccessClass(*qc, access, true));
}

const QoreClass* qore_class_private::getContextBoundMethodClass(const QoreClass& obj_cls, const QoreClass& mcls,
        bool& priv, const qore_class_private& class_ctx) {
    ClassAccess access = Public;
    // the class context, by identity, in the hierarchy of the object's class (qore#7036)
    if (!obj_cls.priv->getAccessClassIntern(class_ctx, access, true)) {
        return nullptr;
    }
    // the method's class in the hierarchy of the class context, through its private:internal parent classes as well
    access = Public;
    const QoreClass* rv = class_ctx.getAccessClassIntern(*mcls.priv, access, true);
    priv = true;
    return rv;
}

bool qore_class_private::runtimeCheckMethodVariantAccess(const QoreMethod& m, const AbstractQoreFunctionVariant* v,
        const qore_class_private* class_ctx) {
    assert(v);
    ClassAccess va = METHV_const(v)->getAccess();
    if (va == Public) {
        return true;
    }
    // the class context of the call is checked again against the method's class, as CodeEvaluationHelper does it:
    // a context related only to the class of the object (another of its parent classes) has no access
    if (!class_ctx || !runtimeCheckPrivateClassAccess(*m.getClass(), class_ctx)) {
        return false;
    }
    // a private variant of a class that trusted code declared is private:internal for the code of a class that
    // sandboxed code declared (qore#6843)
    if (class_ctx->sandbox_ctx && sandboxDeniesPrivateAccess(get(*m.getClass()), class_ctx)) {
        return false;
    }
    // a private:internal variant only from the class that declares it (see IList::getFunction())
    return va != Internal || METHV_const(v)->getClassPriv()->sameClass(*class_ctx);
}

qore_type_result_e qore_class_private::parseCheckCompatibleClass(const qore_class_private& oc, bool& may_not_match) const {
    qore_type_result_e rv = parseCheckCompatibleClassIntern(oc, may_not_match);
    if (rv != QTI_NOT_EQUAL)
        return rv;
    if (injectedClass) {
        rv = injectedClass->parseCheckCompatibleClass(oc, may_not_match);
        if (rv != QTI_NOT_EQUAL)
            return rv;
    }
    if (oc.injectedClass) {
        qore_type_result_e rv = oc.injectedClass->parseCheckCompatibleClass(*this, may_not_match);
        if (!may_not_match && rv != QTI_NOT_EQUAL)
            may_not_match = true;
        return rv;
    }
    return QTI_NOT_EQUAL;
}

qore_type_result_e qore_class_private::parseCheckCompatibleClassIntern(const qore_class_private& oc, bool& may_not_match) const {
    // make sure both classes are initialized
    const_cast<qore_class_private*>(this)->initialize();
    const_cast<qore_class_private&>(oc).initialize();

#ifdef DEBUG_SKIP
    QoreString h1, h2;
    hash.toString(h1);
    oc.hash.toString(h2);
    printd(5, "qore_class_private::parseCheckCompatibleClass() %p '%s' (%d %s) == %p '%s' (%d %s)\n", this, name.c_str(), classID, h1.getBuffer(), &oc, oc.name.c_str(), oc.classID, h2.getBuffer());
#endif

    // the type compatibility of classes, as in runtimeCheckCompatibleClassIntern() (qore#7036)
    if (parseEqual(oc))
        return QTI_IDENT;

    ClassAccess access;
    if (!parseGetClass(oc, access)) {
        if (!oc.parseGetClass(*this, access))
            return QTI_NOT_EQUAL;
        may_not_match = true;
    }

    if (access == Public)
        return QTI_AMBIGUOUS;

    if (parseCheckPrivateClassAccess())
        return QTI_AMBIGUOUS;

    if (!parseCheckPrivateClassAccess()) {
        if (may_not_match)
            may_not_match = false;
        return QTI_NOT_EQUAL;
    }

    return QTI_AMBIGUOUS;
}

qore_type_result_e qore_class_private::runtimeCheckCompatibleClass(const qore_class_private& oc) const {
    qore_type_result_e rv = runtimeCheckCompatibleClassIntern(oc);
    if (rv != QTI_NOT_EQUAL)
        return rv;
    if (injectedClass) {
        rv = injectedClass->runtimeCheckCompatibleClassIntern(oc);
        if (rv != QTI_NOT_EQUAL)
            return rv;
    }
    return QTI_NOT_EQUAL;
}

qore_type_result_e qore_class_private::runtimeCheckCompatibleClassIntern(const qore_class_private& oc) const {
    // the type compatibility of classes: classes of different Programs with the same name and signature are the same
    // type; the private inheritance below is checked with runtimeCheckPrivateClassAccess(), by identity (qore#7036)
    if (equal(oc)) {
        return QTI_IDENT;
    }

    ClassAccess access = Public;
    if (!oc.scl || !oc.scl->getClass(*this, access, true)) {
        return QTI_NOT_EQUAL;
    }

    if (access == Public) {
        return QTI_AMBIGUOUS;
    }

    return runtimeCheckPrivateClassAccess(runtime_get_class_if_any()) ? QTI_AMBIGUOUS : QTI_NOT_EQUAL;
}

QoreValue qore_class_private::setKeyValue(const std::string& key, QoreValue val) {
    // ensure atomicity when reading from or writing to kvmap
    std::lock_guard<std::mutex> al(dataLock());

    kvmap_t::iterator i = kvmap.lower_bound(key);
    if (i != kvmap.end() && i->first == key) {
        QoreValue rv = i->second;
        i->second = val;
        return rv;
    }
    kvmap.insert(i, kvmap_t::value_type(key, val));
    return QoreValue();
}

QoreValue qore_class_private::setKeyValueIfNotSet(const std::string& key, QoreValue val) {
    // ensure atomicity when reading from or writing to kvmap
    std::lock_guard<std::mutex> al(dataLock());

    kvmap_t::iterator i = kvmap.lower_bound(key);
    if (i != kvmap.end() && i->first == key) {
        if (i->second) {
            return val;
        }
        i->second = val;
        return QoreValue();
    }
    kvmap.insert(i, kvmap_t::value_type(key, val));
    return QoreValue();
}

bool qore_class_private::setKeyValueIfNotSet(const std::string& key, const char* val) {
    // ensure atomicity when reading from or writing to kvmap
    std::lock_guard<std::mutex> al(dataLock());

    kvmap_t::iterator i = kvmap.lower_bound(key);
    if (i != kvmap.end() && i->first == key) {
        if (!i->second) {
            i->second = new QoreStringNode(val);
            return true;
        }
        return false;
    }
    kvmap.insert(i, kvmap_t::value_type(key, new QoreStringNode(val)));
    return true;
}

QoreValue qore_class_private::getReferencedKeyValue(const std::string& key) const {
    // ensure atomicity when reading from or writing to kvmap
    std::lock_guard<std::mutex> al(dataLock());

    kvmap_t::const_iterator i = kvmap.find(key);
    if (i == kvmap.end()) {
        return QoreValue();
    }
    return i->second.refSelf();
}

QoreValue qore_class_private::getReferencedKeyValue(const char* key) const {
    // ensure atomicity when reading from or writing to kvmap
    std::lock_guard<std::mutex> al(dataLock());

    kvmap_t::const_iterator i = kvmap.find(key);
    if (i == kvmap.end()) {
        return QoreValue();
    }
    return i->second.refSelf();
}

const ConstantEntry* qore_class_private::findConstantEntry(const char* name) const {
    const ConstantEntry* ce = constlist.findEntry(name);
    if (ce) {
        return ce;
    }
    return scl ? scl->findConstantEntry(name) : nullptr;
}

bool QoreClass::hasParentClass() const {
    return (bool)priv->scl;
}

const QoreMethod* QoreClass::getConstructor() const {
    return priv->constructor;
}

const QoreMethod* QoreClass::getSystemConstructor() const {
    return priv->system_constructor;
}

const QoreMethod* QoreClass::getDestructor() const {
    return priv->destructor;
}

const QoreMethod* QoreClass::getCopyMethod() const {
    return priv->copyMethod;
}

const QoreMethod* QoreClass::getMemberGateMethod() const {
    return priv->memberGate;
}

const QoreMethod* QoreClass::getMethodGate() const {
    return priv->methodGate;
}

const QoreMethod* QoreClass::getMemberNotificationMethod() const {
    return priv->memberNotification;
}

const QoreTypeInfo* QoreClass::getTypeInfo() const {
    return priv->getTypeInfo();
}

const QoreTypeInfo* QoreClass::getTypeInfo(const std::vector<const QoreTypeInfo*>& args,
        bool or_nothing) const {
    return priv->getTypeInfo(args, or_nothing);
}

void QoreClass::addTypeParameter(const char* name) {
    priv->addTypeParam(name);
}

void QoreClass::addTypeParameter(const char* name, const char* default_type) {
    priv->addTypeParam(name, default_type);
}

void QoreClass::addTypeParameter(const char* name, const char* default_type, const char* bound_type) {
    priv->addTypeParam(name, default_type, bound_type);
}

void QoreClass::setLegacyRawGenericCompatibility(bool raw_accepts_parameterized,
        bool raw_construction_defaults_to_auto) {
    priv->setLegacyRawGenericCompatibility(raw_accepts_parameterized, raw_construction_defaults_to_auto);
}

bool QoreClass::hasTypeParameters() const {
    return priv->hasTypeParams();
}

size_t QoreClass::getTypeParameterCount() const {
    return priv->getTypeParamCount();
}

size_t QoreClass::getTypeParameterRequiredCount() const {
    return priv->getTypeParamRequiredCount();
}

const char* QoreClass::getTypeParameterName(size_t index) const {
    return priv->getTypeParamName(index);
}

const char* QoreClass::getTypeParameterDefaultType(size_t index) const {
    return priv->getTypeParamDefaultType(index);
}

const char* QoreClass::getTypeParameterBoundType(size_t index) const {
    return priv->getTypeParamBoundType(index);
}

const QoreTypeInfo* QoreClass::getOrNothingTypeInfo() const {
    return priv->getOrNothingTypeInfo();
}

bool QoreClass::isPublicOrPrivateMember(const char* str, bool& priv_member) const {
    const qore_class_private* class_ctx = runtime_get_class_if_any();
    if (class_ctx && !priv->runtimeCheckPrivateClassAccess(class_ctx)) {
        class_ctx = nullptr;
    }
    const QoreMemberInfo* mi = priv->runtimeGetMemberInfo(str, class_ctx);
    if (mi) {
        priv_member = mi->access > Public;
    }
    return mi;
}

void QoreClass::recheckBuiltinMethodHierarchy() {
    priv->recheckBuiltinMethodHierarchy();
}

void QoreClass::addBuiltinConstant(const char* name, QoreValue value, ClassAccess access,
        const QoreTypeInfo* typeInfo) {
    // an object of a builtin constant is shared by every Program: no code can change its members (qore#6749)
    qore_object_mark_process_constant(value);
    priv->addBuiltinConstant(name, value, access, typeInfo);
}

void QoreClass::addBuiltinStaticVar(const char* name, QoreValue value, ClassAccess access,
        const QoreTypeInfo* typeInfo) {
    priv->addBuiltinStaticVar(name, value, access, typeInfo);
}

void QoreClass::addBuiltinStaticVarWithAccessors(const char* name, ClassAccess access, const QoreTypeInfo* typeInfo,
        q_static_var_get_t get, q_static_var_set_t set, const void* ptr, q_static_var_del_t del) {
    priv->addBuiltinStaticVarWithAccessors(name, access, typeInfo, get, set, ptr, del);
}

void QoreClass::rescanParents() {
    // rebuild parent class data
    if (priv->scl) {
        // the lists of ancestors of the class and of the classes that the rescan reaches are appended to, and can be
        // read by other threads: a replaced block is kept (qore#7614); the lock of the registry of ancestries is taken
        // if any class is registered with a parent class whose ancestry is not final, as the list of a registered
        // class that the rescan reaches can then be changed by another thread completing an ancestry.  The rescan
        // recurses through the virtual entries of every list that it visits, and a list that is rescanned can be out
        // of date, so the classes that it reaches are not known before it runs: any registered link takes the lock
        // (an O(1) check, complete for the classes registered before the rescan).  A class that gets registered while
        // the rescan runs is a class that gets base classes after it was inherited while another thread uses its
        // subclass, which the contract of initializeBuiltin() excludes (a class is not used by other threads before
        // its base classes are all added).
        std::unique_lock<std::mutex> al;
        if (qore_class_private::rescanNeedsAncestryLock()) {
            al = qore_class_private::lockAncestry();
        }
        SharedSmlAppendHelper shared_append;
        priv->scl->rescanParents(this);
#ifdef DEBUG
        // called with the lock of the registry of ancestries held if any class is registered with a parent class
        // whose ancestry is not final (rescanNeedsAncestryLock()): a hook that waits for another thread deadlocks if
        // that thread takes this lock (see qore_dbg_set_ancestry_publish_hook())
        if (void (*hook)(const QoreClass*) = ancestry_publish_hook.load(std::memory_order_acquire)) {
            hook(this);
        }
#endif
    }
}

void QoreClass::setPublicMemberFlag() {
    priv->has_public_memdecl = true;
}

void QoreClass::setGateAccessFlag() {
    priv->gate_access = true;
}

void QoreClass::setLanguage(const char* lang) {
    priv->lang = lang;
}

const char* QoreClass::getLanguage() const {
    return priv->lang.c_str();
}

void QoreClass::setRelaxedAbstractMatch() {
    priv->ahm.relaxed_match = true;
    // the class resolved by runtimeResolveAbstractMethods() is resolved again by its next call (qore#7993)
    priv->bumpAbstractGeneration();
}

bool QoreClass::getRelaxedAbstractMatch() const {
    return priv->ahm.relaxed_match;
}

uint64_t qore_class_private::abstractGenerationSum() const {
    uint64_t sum = abstract_gen.load(std::memory_order_acquire);
    if (scl) {
        // the ancestors as they are now (qore#7614): an ancestor added later is added by a base class added to the
        // class or to one of its ancestors, which increments a generation of the sum
        for (auto& i : scl->sml.view()) {
            sum += i.first->priv->abstract_gen.load(std::memory_order_acquire);
        }
    }
    return sum;
}

void QoreClass::runtimeResolveAbstractMethods() {
    // resolved once for each state of its hierarchy (qore#7993): the jni module calls this again for each copy of the
    // class that it adds to a Program (QoreClass(const QoreClass&), which shares the private data), from any thread; a
    // call for a class that was resolved with the generations that it and its ancestors have now writes nothing
    if (priv->abstract_resolved_gen.load(std::memory_order_acquire) == priv->abstractGenerationSum()) {
        return;
    }
    // the calls that resolve are serialized by the lock of the registry of the data of classes, which a resolution
    // can take with the lock of a Program held, and under which it takes only the lock of the registry of ancestries
    // (through the walk of the ancestors of the class) and leaf locks; never called while the data of classes are
    // completed (with the lock held)
    DataRegistry& r = data_registry();
#ifdef DEBUG
    assert(!data_completion_active);
    std::unique_lock<std::mutex> al(r.lck, std::try_to_lock);
    if (!al.owns_lock()) {
        qore_class_abstract_resolve_test_hook(priv->cls, 2);
        al.lock();
    }
    DataRegistryHeldMark held;
#else
    DataRegistryLock al(r);
#endif
    // the generations that the class is resolved with, taken before it is resolved: a change made meanwhile (a method
    // added in another thread) makes the next call resolve again; checked again: another thread can have resolved the
    // class meanwhile
    uint64_t gen = priv->abstractGenerationSum();
    if (priv->abstract_resolved_gen.load(std::memory_order_acquire) == gen) {
        return;
    }
#ifdef DEBUG
    AbstractResolveInsideHelper inside;
#endif
    // a published class (qore#6422), or a finalized one that a published subclass reaches, is resolved in a copy of
    // its map of abstract methods, without a change to its methods and their inheritance lists, which lookups and
    // calls read without a lock (qore#7702); before it is published, it is resolved completely, below, also while it
    // is still built (not finalized: it still gets parent classes and methods, which a subclass published meanwhile
    // reads, qore#7703)
    if (priv->isReachable() || (priv->builtin_finalized && priv->methodsShared())) {
        priv->resolveAbstractStaged();
        // written only if not set yet: the flag of a published class is read by the parse of the Programs that use it
        if (!priv->parse_resolve_abstract) {
            priv->parse_resolve_abstract = true;
        }
        priv->abstract_resolved_gen.store(gen, std::memory_order_release);
        return;
    }
    // a resolution that fails (std::bad_alloc) leaves the recorded generations as they were: the next call resolves
    // again; AbstractMethodMap::runtimeInit() keeps an abstract variant pending until it is replaced, adds a method
    // that it creates only once it is complete, and leaves the references balanced, but a failure inside
    // MethodFunctionBase::replaceAbstractVariant() on a method of the class, which is not transactional, can leave
    // its replacement partial.  The generation of the class is incremented by the resolution itself when it resolves
    // a variant (and possibly creates a method), which its subclasses' resolutions read: the class itself is resolved
    // with its own change
    if (priv->scl) {
        gen += priv->ahm.runtimeInit(*priv, priv->scl);
    }
    // mark as resolved so that parseResolveAbstract() in parseCommit() is a no-op;
    // this prevents concurrent modification of shared parent class data when
    // multiple Programs share JNI parent class pointers via BCNode::sclass
    priv->parse_resolve_abstract = true;
    priv->abstract_resolved_gen.store(gen, std::memory_order_release);
}

const QoreExternalNormalMember* QoreClass::findLocalMember(const char* name) const {
    return reinterpret_cast<const QoreExternalNormalMember*>(priv->members.find(name));
}

const QoreExternalStaticMember* QoreClass::findLocalStaticMember(const char* name) const {
    return reinterpret_cast<const QoreExternalStaticMember*>(priv->vars.find(name));
}

std::string QoreClass::getNamespacePath(bool anchored) const {
    std::string path;
    if (!priv || !priv->hasNamespace()) {
        return path;
    }
#ifdef DEBUG
    qore_class_ns_test_hook(this, 3);
#endif
    // the path is read under the lock that is taken before the namespace is destroyed: no Program is entered, and
    // the thread can be one that Qore does not know (qore#8155)
    bool found = false;
    priv->withNamespaceLocked([&path, &found](const qore_ns_private& n) {
        n.getPath(path);
        found = true;
    });
    if (!found) {
        return path;
    }
    if (!path.empty()) {
        path += "::";
    }
    if (anchored) {
        path.insert(0, "::");
    }
    path += getName();
    return path;
}

const char* QoreClass::getPath() const {
    return priv->path.c_str();
}

// the public API's type equality of classes (equal()); not private access (qore#7036)
bool QoreClass::isEqual(const QoreClass& cls) const {
    return priv->equal(*cls.priv);
}

BinaryNode* QoreClass::getBinaryHash() const {
    SimpleRefHolder<BinaryNode> b(new BinaryNode);
    char* hash = priv->getHash();
    assert(hash);
    b->append(hash, SH_SIZE);
    return b.release();
}

const QoreExternalConstant* QoreClass::findConstant(const char* name) const {
    return reinterpret_cast<const QoreExternalConstant*>(priv->findConstantEntry(name));
}

const QoreNamespace* QoreClass::getNamespace() const {
    // see the note in QoreClass::getProgram()
    if (!priv->hasNamespace()) {
        return nullptr;
    }
#ifdef DEBUG
    qore_class_ns_test_hook(this, 2);
#endif
    // read under the lock that is taken before the namespace is destroyed: no Program is entered, and the thread can
    // be one that Qore does not know (qore#8155); the caller keeps the namespace returned from being destroyed while
    // it uses it (see the API documentation)
    const QoreNamespace* rv = nullptr;
    priv->withNamespaceLocked([&rv](const qore_ns_private& n) {
        rv = n.ns;
    });
    return rv;
}

QoreValue QoreClass::setKeyValue(const std::string& key, QoreValue val) {
    return priv->setKeyValue(key, val);
}

QoreValue QoreClass::setKeyValueIfNotSet(const std::string& key, QoreValue val) {
    return priv->setKeyValueIfNotSet(key, val);
}

bool QoreClass::setKeyValueIfNotSet(const std::string& key, const char* val) {
    return priv->setKeyValueIfNotSet(key, val);
}

QoreValue QoreClass::getReferencedKeyValue(const std::string& key) const {
    return priv->getReferencedKeyValue(key);
}

AbstractQoreNode* QoreClass::getNewObjectExpression(QoreListNode* args) const {
    return new NewObjectCallNode(this, args);
}

int MethodFunctionBase::parseInit() {
    return QoreFunction::parseInit(qore_class_private::get(*qc)->getDeclaringNamespace());
}

void MethodFunctionBase::parseCommit() {
    QoreFunction::parseCommit();
}

void MethodFunctionBase::parseRollback() {
    QoreFunction::parseRollback();
}

// returns true if a parameter type can accept a value that another parameter type accepts
static bool final_param_types_intersect(const QoreTypeInfo* a, const QoreTypeInfo* b) {
    // an untyped parameter or one whose type is a type parameter can accept anything
    if (!QoreTypeInfo::hasType(a) || !QoreTypeInfo::hasType(b) || qore_type_contains_type_parameter(a)
        || qore_type_contains_type_parameter(b)) {
        return true;
    }
    // a reference parameter is bound only to a reference argument (\var), and a parameter of another type does not
    // accept one, so a call matches at most one of them, unless both accept no value (*reference<T> and *T)
    if (QoreTypeInfo::isReference(a) != QoreTypeInfo::isReference(b)) {
        return QoreTypeInfo::parseAccepts(a, nothingTypeInfo) != QTI_NOT_EQUAL
            && QoreTypeInfo::parseAccepts(b, nothingTypeInfo) != QTI_NOT_EQUAL;
    }
    return QoreTypeInfo::parseAccepts(a, b) != QTI_NOT_EQUAL || QoreTypeInfo::parseAccepts(b, a) != QTI_NOT_EQUAL;
}

// returns true if the parameter at the given position can be omitted
static bool final_param_optional(const AbstractFunctionSignature* sig, unsigned i) {
    if (sig->hasDefaultArg(i)) {
        return true;
    }
    const QoreTypeInfo* t = sig->getParamTypeInfo(i);
    return !QoreTypeInfo::hasType(t) || QoreTypeInfo::parseAccepts(t, nothingTypeInfo) != QTI_NOT_EQUAL;
}

// returns the minimum number of arguments that a signature accepts
static unsigned final_min_args(const AbstractFunctionSignature* sig) {
    unsigned n = sig->numParams();
    while (n && final_param_optional(sig, n - 1)) {
        --n;
    }
    return n;
}

//! Returns true if a call with arguments that the final variant accepts could select the other variant
/** True if both accept the same number of arguments for some call and the parameter types at each position before
    that number can accept a common value; the arguments after it are omitted, which both accept.  Overload
    resolution can then select the other variant for such a call: a variant that comes first in the inheritance list
    wins a tie, and a broader type (\c data for \c string, \c softint for \c int, \c auto) can score as well as
    the final variant's (issue #5591).
*/
static bool final_variant_may_be_bypassed(const AbstractFunctionSignature* other, const AbstractFunctionSignature* fsig) {
    unsigned omin = final_min_args(other);
    unsigned fmin = final_min_args(fsig);
    unsigned omax = other->hasVarargs() ? UINT_MAX : other->numParams();
    unsigned fmax = fsig->hasVarargs() ? UINT_MAX : fsig->numParams();
    unsigned c = QORE_MAX(omin, fmin);
    if (c > QORE_MIN(omax, fmax)) {
        return false;
    }
    for (unsigned i = 0; i < c; ++i) {
        // a position beyond a signature's parameters is an extra argument that its varargs accept
        const QoreTypeInfo* ot = i < other->numParams() ? other->getParamTypeInfo(i) : nullptr;
        const QoreTypeInfo* ft = i < fsig->numParams() ? fsig->getParamTypeInfo(i) : nullptr;
        if (!final_param_types_intersect(ot, ft)) {
            return false;
        }
    }
    return true;
}

//! Returns true if a named call that the variant \a fv accepts could select the other variant (qore#5990)
/** A named call is resolved on the class of the object, which takes the first variant that accepts the names and the
    arguments.  A call gives its first \c k arguments by position, which each variant binds to its first \c k
    parameters, and the rest by name, which each variant binds to its parameters of those names after the first \c k.
    The other variant can be selected for a call of \a fv with a name if, for some \c k, the parameter types at the
    first \c k positions can accept a common value, and a set of names that a call of \a fv can give (every required
    parameter of \a fv after the first \c k and none that it does not have there) is also one that the other variant
    accepts (it has a parameter of each name after its first \c k and no other required parameter there), with
    parameter types of the same name that can accept a common value.  The set with the required parameters of both
    variants is the smallest such set; if neither has a required parameter after the first \c k, a call with any one
    name of both can select it (a call without a name is a positional call; see final_variant_may_be_bypassed()).
*/
static bool named_variant_may_be_selected(const AbstractQoreFunctionVariant* other,
        const AbstractQoreFunctionVariant* fv) {
    if (!other->isNamedCallable() || !fv->isNamedCallable()) {
        return false;
    }
    const AbstractFunctionSignature* osig = other->getSignature();
    const AbstractFunctionSignature* fsig = fv->getSignature();
    // the position of the parameter of the name at or after the position \a k, or -1
    auto find_param = [](const AbstractFunctionSignature* sig, const char* name, unsigned k) -> int {
        for (unsigned i = k, e = sig->numParams(); i < e; ++i) {
            const char* n = sig->getName(i);
            if (n && *n && !strcmp(n, name)) {
                return static_cast<int>(i);
            }
        }
        return -1;
    };
    // the names after the first k parameters
    auto names_match = [&](unsigned k) -> bool {
        bool any_required = false;
        // every required parameter of fv must be a parameter of the other variant with a type that can accept a value
        // of fv's parameter type
        for (unsigned i = k, e = fsig->numParams(); i < e; ++i) {
            if (final_param_optional(fsig, i)) {
                continue;
            }
            const char* n = fsig->getName(i);
            int oi = n && *n ? find_param(osig, n, k) : -1;
            if (oi < 0 || !final_param_types_intersect(osig->getParamTypeInfo(oi), fsig->getParamTypeInfo(i))) {
                return false;
            }
            any_required = true;
        }
        // every required parameter of the other variant must be a parameter of fv
        for (unsigned i = k, e = osig->numParams(); i < e; ++i) {
            if (final_param_optional(osig, i)) {
                continue;
            }
            const char* n = osig->getName(i);
            int fi = n && *n ? find_param(fsig, n, k) : -1;
            if (fi < 0 || !final_param_types_intersect(osig->getParamTypeInfo(i), fsig->getParamTypeInfo(fi))) {
                return false;
            }
            any_required = true;
        }
        if (any_required) {
            return true;
        }
        // no required parameter: a call with one name that both have
        for (unsigned i = k, e = fsig->numParams(); i < e; ++i) {
            const char* n = fsig->getName(i);
            int oi = n && *n ? find_param(osig, n, k) : -1;
            if (oi >= 0 && final_param_types_intersect(osig->getParamTypeInfo(oi), fsig->getParamTypeInfo(i))) {
                return true;
            }
        }
        return false;
    };
    // the first k arguments given by position, bound to the first k parameters of both
    unsigned max_k = QORE_MIN(osig->numParams(), fsig->numParams());
    for (unsigned k = 0; k <= max_k; ++k) {
        if (k && !final_param_types_intersect(osig->getParamTypeInfo(k - 1), fsig->getParamTypeInfo(k - 1))) {
            break;
        }
        if (names_match(k)) {
            return true;
        }
    }
    return false;
}

int MethodFunctionBase::checkFinalVariant(const MethodFunctionBase* m, const MethodVariantBase* v) const {
    if (!v->isFinal()) {
        return 0;
    }

    const AbstractFunctionSignature* sig = v->getSignature();
    const AbstractFunctionSignature* vs = nullptr;
    int rc = parseCompareResolvedSignature(vlist, sig, vs);
    if (rc == QTI_NOT_EQUAL) {
        // issue #5591: a variant of the child class's method with another signature must not accept arguments that
        // the final variant accepts, as overload resolution can select it for them; a private:internal variant is
        // not inherited, so calls of the child class cannot select it
        if (v->getAccess() == Internal) {
            return 0;
        }
        const char* stat = isStatic() ? "static " : "";
        for (vlist_t::const_iterator i = vlist.begin(), e = vlist.end(); i != e; ++i) {
            MethodVariantBase* cv = const_cast<MethodVariantBase*>(METHVB_const(*i));
            if (cv->isAbstract() || cv->getAccess() == Internal) {
                continue;
            }
            cv->parseResolveUserSignature();
            const AbstractFunctionSignature* csig = cv->getSignature();
            // a variant that a positional call or a named call (qore#5990) of the final variant can select
            bool by_position = final_variant_may_be_bypassed(csig, sig);
            if (!by_position && !named_variant_may_be_selected(cv, v)) {
                continue;
            }
            const UserSignature* usig = dynamic_cast<const UserSignature*>(csig);
            const QoreProgramLocation* loc = usig ? usig->getParseLocation() : &loc_builtin;
            parse_error(*loc, "child class method %s%s::%s(%s) cannot overload parent class method final "
                "%s%s::%s(%s): %s", stat, qc->getName(), getName(), csig->getSignatureText(), stat,
                m->qc->getName(), getName(), sig->getSignatureText(), by_position
                    ? "it accepts arguments that the final method accepts, so a call could select it instead"
                    : "it accepts the names of the parameters of the final method and arguments that it accepts, so "
                        "a named call could select it instead");
            return -1;
        }
        return 0;
    }

    const char* stat = isStatic() ? "static " : "";
    // can only be overridden with a user variant
    assert(dynamic_cast<const UserSignature*>(vs));
    parse_error(*static_cast<const UserSignature*>(vs)->getParseLocation(), "child class method %s%s::%s(%s) " \
        "cannot override parent class method final %s%s::%s(%s)", stat, qc->getName(), getName(),
        vs->getSignatureText(), stat, m->qc->getName(), getName(), sig->getSignatureText());
    return -1;
}

int MethodFunctionBase::checkFinal() const {
    // only check if we have new pending variants in this method
    if (vlist.empty()) {
        //printd(5, "MethodFunctionBase::checkFinal() %s::%s() pending list is empty\n", qc->getName(), getName());
        return 0;
    }

    ilist_t::const_iterator i = ilist.begin(), e = ilist.end();
    ++i;
    for (; i != e; ++i) {
        const MethodFunctionBase* m = METHFB_const((*i).func);
        //printd(5, "MethodFunctionBase::checkFinal() base method %s::%s() has_final: %d against child %s::%s()\n",
        //  m->qc->getName(), getName(), m->has_final, qc->getName(), getName());
        if (m->has_final) {
            for (vlist_t::const_iterator i = m->vlist.begin(), e = m->vlist.end(); i != e; ++i) {
                if (checkFinalVariant(m, METHVB_const(*i)))
                    return -1;
            }
        }
    }
    // A child class may add a variant with another signature under the name of a final method of a parent class, as
    // long as no call of the final variant can select it (see checkFinalVariant()); a call that the final variant
    // cannot take then reaches the new variant of the child class, which is easily unintended (issue #7111).
    // Overriding a variant that a parent class already has under that name (the request handler pattern of
    // SoapHandler, whose final handleRequest() has a non-final variant beside it) is not reported: the parent class
    // designed the name for it.  The warning is in the language-traps category, which only the strict warnings
    // enable.
    [&]() {
        QoreProgram* pgm = getProgram();
        if (!pgm || !pgm->checkWarning(QP_WARN_LANGUAGE_TRAPS)) {
            return;
        }
        // the first final variant under this name in the parent classes; the first entry of ilist is this method
        const MethodFunctionBase* final_m = nullptr;
        const MethodVariantBase* final_v = nullptr;
        ilist_t::const_iterator ib = ilist.begin(), ie = ilist.end();
        if (ib == ie) {
            return;
        }
        ++ib;
        for (ilist_t::const_iterator i = ib; i != ie && !final_m; ++i) {
            const MethodFunctionBase* m = METHFB_const((*i).func);
            if (!m->has_final) {
                continue;
            }
            for (vlist_t::const_iterator vi = m->vlist.begin(), ve = m->vlist.end(); vi != ve; ++vi) {
                const MethodVariantBase* v = METHVB_const(*vi);
                // a private:internal variant is not inherited
                if (v->isFinal() && v->getAccess() != Internal) {
                    final_m = m;
                    final_v = v;
                    break;
                }
            }
        }
        if (!final_m) {
            return;
        }
        const char* stat = isStatic() ? "static " : "";
        for (vlist_t::const_iterator vi = vlist.begin(), ve = vlist.end(); vi != ve; ++vi) {
            MethodVariantBase* cv = const_cast<MethodVariantBase*>(METHVB_const(*vi));
            if (cv->isAbstract() || cv->getAccess() == Internal) {
                continue;
            }
            cv->parseResolveUserSignature();
            const AbstractFunctionSignature* csig = cv->getSignature();
            // a variant that overrides one that a parent class has under this name
            bool overrides = false;
            for (ilist_t::const_iterator i = ib; i != ie; ++i) {
                const AbstractFunctionSignature* vs = nullptr;
                if (parseCompareResolvedSignature(METHFB_const((*i).func)->vlist, csig, vs) != QTI_NOT_EQUAL) {
                    overrides = true;
                    break;
                }
            }
            if (overrides) {
                continue;
            }
            const UserSignature* usig = dynamic_cast<const UserSignature*>(csig);
            const QoreProgramLocation* loc = usig ? usig->getParseLocation() : &loc_builtin;
            std::string fsig = std::string(final_m->qc->getName()) + "::" + getName() + "("
                + final_v->getSignature()->getSignatureText() + ")";
            QoreDiagnosticMetadata metadata("NEW-VARIANT-UNDER-FINAL-NAME",
                "a call that the final method cannot take selects the new variant of the child class");
            metadata.addFact("class", qc->getName());
            metadata.addFact("method", getName());
            metadata.addFact("final_method", fsig.c_str());
            metadata.addSuggestion("give the new variant another name, or override a variant that a parent class has "
                "under this name");
            QoreStringNode* desc = new QoreStringNodeMaker("child class method %s%s::%s(%s) adds a variant under the "
                "name of parent class method final %s%s; a call that the final method cannot take selects it",
                stat, qc->getName(), getName(), csig->getSignatureText(), stat, fsig.c_str());
            qore_program_private::makeParseWarning(pgm, *loc, QP_WARN_LANGUAGE_TRAPS, "LANGUAGE-TRAP", desc, metadata);
        }
    }();
    return 0;
}


int MethodFunctionBase::checkFinalResolution(const qore_class_private& cls, const MethodFunctionBase& final_func,
        bool local, const ilist_t* hierarchy) const {
    const ilist_t& list = hierarchy ? *hierarchy : static_cast<const ilist_t&>(ilist);
    // the position of the final method in the order in which the class's calls select a variant
    size_t pos = 0;
    for (; pos < list.size(); ++pos) {
        if (list[pos].func == &final_func) {
            break;
        }
    }
    const char* stat = isStatic() ? "static " : "";
    const QoreProgramLocation* loc = cls.loc ? cls.loc : &loc_builtin;

    for (vlist_t::const_iterator fi = final_func.vlist.begin(), fe = final_func.vlist.end(); fi != fe; ++fi) {
        MethodVariantBase* fv = const_cast<MethodVariantBase*>(METHVB_const(*fi));
        if (!fv->isFinal() || fv->getAccess() == Internal) {
            continue;
        }
        fv->parseResolveUserSignature();
        const AbstractFunctionSignature* fsig = fv->getSignature();

        if (pos == list.size()) {
            parse_error(*loc, "class '%s' does not reach parent class method final %s%s::%s(%s): calls of '%s' in "
                "this class are resolved in %s::%s(), which a parent class listed before '%s' declares or inherits",
                cls.name.c_str(), stat, final_func.qc->getName(), getName(), fsig->getSignatureText(), getName(),
                qc->getName(), getName(), final_func.qc->getName());
            return -1;
        }

        // the variants of the methods before the final method win a tie with it; the class's own variants are
        // checked by checkFinal()
        for (size_t i = local ? 1 : 0; i < pos; ++i) {
            const MethodFunctionBase* g = METHFB_const(list[i].func);
            for (vlist_t::const_iterator gi = g->vlist.begin(), ge = g->vlist.end(); gi != ge; ++gi) {
                MethodVariantBase* gv = const_cast<MethodVariantBase*>(METHVB_const(*gi));
                if (gv->isAbstract() || gv->getAccess() == Internal) {
                    continue;
                }
                gv->parseResolveUserSignature();
                const AbstractFunctionSignature* gsig = gv->getSignature();
                // a variant that a positional call or a named call (qore#5990) of the final variant can select
                if (!final_variant_may_be_bypassed(gsig, fsig) && !named_variant_may_be_selected(gv, fv)) {
                    continue;
                }
                parse_error(*loc, "class '%s' does not reach parent class method final %s%s::%s(%s): method "
                    "%s%s::%s(%s), which a parent class listed before '%s' declares or inherits, accepts arguments "
                    "that the final method accepts and is selected before it", cls.name.c_str(), stat,
                    final_func.qc->getName(), getName(), fsig->getSignatureText(), stat, g->qc->getName(), getName(),
                    gsig->getSignatureText(), final_func.qc->getName());
                return -1;
            }
        }
    }
    return 0;
}

static const MethodVariantBase* find_method_variant_by_signature(const vlist_t& vlist,
        const AbstractFunctionSignature* sig) {
    for (vlist_t::const_iterator i = vlist.begin(), e = vlist.end(); i != e; ++i) {
        const MethodVariantBase* v = METHVB_const(*i);
        if (v->getSignature() == sig) {
            return v;
        }
    }
    return nullptr;
}

int MethodFunctionBase::checkConstOverrides() const {
    if (vlist.empty()) {
        return 0;
    }

    ilist_t::const_iterator i = ilist.begin(), e = ilist.end();
    ++i;
    for (; i != e; ++i) {
        const MethodFunctionBase* m = METHFB_const((*i).func);
        for (vlist_t::const_iterator vi = m->vlist.begin(), ve = m->vlist.end(); vi != ve; ++vi) {
            const MethodVariantBase* base_variant = METHVB_const(*vi);
            if (!base_variant->isConstMethod()) {
                continue;
            }

            const AbstractFunctionSignature* child_sig = nullptr;
            int rc = parseCompareResolvedSignature(vlist, base_variant->getSignature(), child_sig);
            if (rc == QTI_NOT_EQUAL) {
                continue;
            }

            const MethodVariantBase* child_variant = find_method_variant_by_signature(vlist, child_sig);
            if (!child_variant || child_variant->isConstMethod()) {
                continue;
            }

            const UserSignature* usig = dynamic_cast<const UserSignature*>(child_variant->getSignature());
            const QoreProgramLocation* loc = usig ? usig->getParseLocation() : &loc_builtin;
            parseException(*loc, "CONST-METHOD-ERROR",
                "child class method %s::%s(%s) cannot override const parent class method %s::%s(%s) "
                "without repeating const", qc->getName(), getName(),
                child_variant->getSignature()->getSignatureText(), m->qc->getName(), getName(),
                base_variant->getSignature()->getSignatureText());
            return -1;
        }
    }

    return 0;
}

//! Returns true if a value of the child variant's return type is always a value of the parent variant's return type
/** The compiled modes trust the return type of the variant that a call resolves to at parse time; a child class
    variant that the call selects at run time must therefore return the same type or a narrower one (covariant return
    types).  A conversion (a filter) changes the value, so a type that the parent's accepts only by converting it is
    not compatible.  A variant without a declared return type is not checked: its calls are not typed; nor is a return
    type with a type parameter of a generic class, which has its type only in an instantiation (issue #5838).
*/
// returns the class of a type that returns only objects of a single class (X), or also no value (*X)
static const QoreClass* unique_class(const QoreTypeInfo* ti) {
    const QoreClass* qc = QoreTypeInfo::getUniqueReturnClass(ti);
    return qc ? qc : QoreTypeInfo::getUniqueReturnClassOrNothing(ti);
}

// returns true if two types of the same name have the same declarations: a class, hashdecl or enum type, or a
// container of them; the copies of a declaration that a module exports to each Program that imports it are the same
static bool same_declarations(const QoreTypeInfo* a, const QoreTypeInfo* b) {
    if (a == b) {
        return true;
    }
    if (!QoreTypeInfo::hasType(a) || !QoreTypeInfo::hasType(b)) {
        return QoreTypeInfo::hasType(a) == QoreTypeInfo::hasType(b);
    }
    const QoreClass* ac = unique_class(a);
    const QoreClass* bc = unique_class(b);
    if (ac || bc) {
        // the copies of a class that a module exports are identified by name and signature, as the type system does;
        // an object's class is also checked at run time in every execution mode
        return ac && bc && qore_class_private::get(*ac)->equal(*qore_class_private::get(*bc));
    }
    const TypedHashDecl* ah = QoreTypeInfo::getUniqueReturnHashDecl(a);
    const TypedHashDecl* bh = QoreTypeInfo::getUniqueReturnHashDecl(b);
    if (ah || bh) {
        return ah && bh && typed_hash_decl_private::get(*ah)->equal(*typed_hash_decl_private::get(*bh));
    }
    const QoreEnumDecl* ae = QoreTypeInfo::getUniqueReturnEnum(a);
    const QoreEnumDecl* be = QoreTypeInfo::getUniqueReturnEnum(b);
    if (ae || be) {
        return ae && be && qore_enum_decl_private::get(*ae)->equal(*qore_enum_decl_private::get(*be));
    }
    // a container: the declarations of its elements
    const QoreTypeInfo* ael = QoreTypeInfo::getElementType(a);
    const QoreTypeInfo* bel = QoreTypeInfo::getElementType(b);
    if (ael || bel) {
        return ael && bel && same_declarations(ael, bel);
    }
    // another type of the same name: a builtin type
    return true;
}

// returns true if both types are the same type: also the copies of a declaration in different Programs
static bool same_declared_type(const QoreTypeInfo* a, const QoreTypeInfo* b) {
    // the names include the or-nothing marker and the type arguments
    return !strcmp(QoreTypeInfo::getName(a), QoreTypeInfo::getName(b)) && same_declarations(a, b);
}

static bool return_type_compatible(const QoreTypeInfo* parent_rt, const QoreTypeInfo* child_rt) {
    if (!QoreTypeInfo::hasType(parent_rt) || !QoreTypeInfo::hasType(child_rt) || parent_rt == child_rt) {
        return true;
    }
    // a parent class method that returns nothing gives a call typed against it no value to rely on, so a child class
    // method may return a value (a writer that returns what it wrote, a ping that returns its result)
    if (parent_rt == nothingTypeInfo) {
        return true;
    }
    // a type parameter of a generic class has its type only in an instantiation of the class: a child class method
    // returning another type than the parent's type parameter cannot return every type that an instantiation binds
    // to it, and the types of two type parameters can only be compared in an instantiation
    bool parent_tp = qore_type_contains_type_parameter(parent_rt);
    if (parent_tp || qore_type_contains_type_parameter(child_rt)) {
        return !parent_tp || qore_type_contains_type_parameter(child_rt);
    }
    // the same type: also the copies of a type that a module exports to each Program that imports it, which have the
    // same name and the same declaration
    if (QoreTypeInfo::isOutputIdentical(parent_rt, child_rt) || same_declared_type(parent_rt, child_rt)) {
        return true;
    }
    bool may_not_match = false;
    bool may_need_filter = false;
    qore_type_result_e r = QoreTypeInfo::parseAccepts(parent_rt, child_rt, may_not_match, may_need_filter);
    if (r != QTI_NOT_EQUAL && !may_not_match && !may_need_filter) {
        return true;
    }
    // a soft return type converts the value returned, so it is compared by the types it returns: a child class method
    // returning softlist<string> returns a list<string>, which a parent class method returning softlist<auto> returns
    return QoreTypeInfo::outputAccepts(parent_rt, child_rt);
}

// returns the return type of a variant of a method as a class sees it: the type arguments of the class's parent
// class instantiation are substituted for the type parameters of a generic parent class
static const QoreTypeInfo* class_return_type(const qore_class_private& cls, const MethodVariantBase* v) {
    const QoreTypeInfo* rt = v->getSignature()->getReturnTypeInfo();
    if (!qore_type_contains_type_parameter(rt) || qore_class_private::sameDeclaration(v->getClass(), cls.cls)) {
        return rt;
    }
    const QoreTypeInfo* receiver = cls.getConcreteParameterizedBaseTypeInfo(v->getClass(), false);
    return receiver ? qore_substitute_type_params_if_needed(rt, receiver) : rt;
}

int MethodFunctionBase::checkReturnTypeResolution(const qore_class_private& cls,
        const MethodFunctionBase& parent_func, bool own_only) const {
    // the position of the parent class method in the order in which the class's calls select a variant; the variants
    // of the methods before it win a tie with it, and all of them when calls do not reach it
    size_t pos = 0;
    for (; pos < ilist.size(); ++pos) {
        if (ilist[pos].func == &parent_func) {
            break;
        }
    }
    if (!pos) {
        return 0;
    }

    // returns true if the signature is that of an inherited variant of the parent class method other than \a pv:
    // the same parameter types, number of parameters and varargs, as an exact override of it has (qore#8272)
    auto overrides_other_parent_variant = [&parent_func](const MethodVariantBase* pv,
            const AbstractFunctionSignature* sig) -> bool {
        for (vlist_t::const_iterator i = parent_func.vlist.begin(), e = parent_func.vlist.end(); i != e; ++i) {
            MethodVariantBase* ov = const_cast<MethodVariantBase*>(METHVB_const(*i));
            // a private:internal variant is not inherited, so a child class variant does not override it
            if (ov == pv || ov->getAccess() == Internal) {
                continue;
            }
            ov->parseResolveUserSignature();
            const AbstractFunctionSignature* osig = ov->getSignature();
            if (osig->numParams() != sig->numParams() || osig->hasVarargs() != sig->hasVarargs()) {
                continue;
            }
            bool same = true;
            for (unsigned j = 0, n = osig->numParams(); j < n; ++j) {
                if (!QoreTypeInfo::equal(osig->getParamTypeInfo(j), sig->getParamTypeInfo(j))) {
                    same = false;
                    break;
                }
            }
            if (same) {
                return true;
            }
        }
        return false;
    };

    for (vlist_t::const_iterator pi = parent_func.vlist.begin(), pe = parent_func.vlist.end(); pi != pe; ++pi) {
        MethodVariantBase* pv = const_cast<MethodVariantBase*>(METHVB_const(*pi));
        // a private:internal variant is not inherited
        if (pv->getAccess() == Internal) {
            continue;
        }
        pv->parseResolveUserSignature();
        const AbstractFunctionSignature* psig = pv->getSignature();
        const QoreTypeInfo* prt = class_return_type(cls, pv);
        if (!QoreTypeInfo::hasType(prt)) {
            continue;
        }
        for (size_t i = 0, e = own_only ? 1 : pos; i < e; ++i) {
            const MethodFunctionBase* g = METHFB_const(ilist[i].func);
            // the variant of the method with the same signature, if any: it overrides the parent variant
            const AbstractFunctionSignature* override_sig = nullptr;
            if (parseCompareResolvedSignature(g->vlist, psig, override_sig) == QTI_NOT_EQUAL
                || (override_sig && (override_sig->numParams() != psig->numParams()
                    || override_sig->hasVarargs() != psig->hasVarargs()))) {
                override_sig = nullptr;
            }
            for (vlist_t::const_iterator gi = g->vlist.begin(), ge = g->vlist.end(); gi != ge; ++gi) {
                MethodVariantBase* gv = const_cast<MethodVariantBase*>(METHVB_const(*gi));
                if (gv->getAccess() == Internal) {
                    continue;
                }
                gv->parseResolveUserSignature();
                const AbstractFunctionSignature* gsig = gv->getSignature();
                // with an exact override of the parent variant, a variant that is the exact override of another
                // inherited variant of the parent class method is not reached by the parent variant's calls: the
                // method's variants have the same signatures as the parent class method's, so each wins the calls that
                // the parent variant that it overrides wins, and a call that the parent class resolves to the parent
                // variant selects its override (qore#8272).  It is checked against the variant that it overrides
                if (override_sig && gsig != override_sig && overrides_other_parent_variant(pv, gsig)) {
                    continue;
                }
                // a variant that a call of the parent variant cannot select, by position or by the names of its
                // parameters (qore#5990), is another method
                bool by_position = gsig == override_sig || final_variant_may_be_bypassed(gsig, psig);
                if (!by_position && !named_variant_may_be_selected(gv, pv)) {
                    continue;
                }
                const QoreTypeInfo* grt = class_return_type(cls, gv);
                if (return_type_compatible(prt, grt)) {
                    continue;
                }
                // the paths of the types when their names do not tell them apart
                bool same_name = !strcmp(QoreTypeInfo::getName(grt), QoreTypeInfo::getName(prt));
                const char* gname = same_name ? QoreTypeInfo::getPath(grt) : QoreTypeInfo::getName(grt);
                const char* pname = same_name ? QoreTypeInfo::getPath(prt) : QoreTypeInfo::getName(prt);
                QoreString desc;
                const QoreProgramLocation* loc;
                if (qore_class_private::sameDeclaration(gv->getClass(), cls.cls)) {
                    const UserSignature* usig = dynamic_cast<const UserSignature*>(gsig);
                    loc = usig ? usig->getParseLocation() : &loc_builtin;
                    desc.sprintf("child class method %s::%s(%s) returning %s cannot %s parent class method %s::%s(%s) "
                        "returning %s", gv->getClass()->getName(), getName(), gsig->getSignatureText(), gname,
                        gsig == override_sig ? "override" : "overload", parent_func.getClass()->getName(), getName(),
                        psig->getSignatureText(), pname);
                } else {
                    loc = cls.loc ? cls.loc : &loc_builtin;
                    desc.sprintf("class '%s' cannot inherit method %s::%s(%s) returning %s with parent class method "
                        "%s::%s(%s) returning %s: calls of '%s' in this class are resolved in %s::%s() first",
                        cls.name.c_str(), gv->getClass()->getName(), getName(), gsig->getSignatureText(), gname,
                        parent_func.getClass()->getName(), getName(), psig->getSignatureText(), pname, getName(),
                        gv->getClass()->getName(), getName());
                }
                if (gsig != override_sig) {
                    desc.concat(by_position
                        ? ": it accepts arguments that the parent class method accepts, so a call of the parent class "
                            "method can select it"
                        : ": it accepts the names of the parameters of the parent class method and arguments that it "
                            "accepts, so a named call of the parent class method can select it");
                }
                desc.concat("; the return type must be the parent class method's or a narrower type that it accepts "
                    "without a conversion (a call typed against the parent class trusts its return type)");
                parseException(*loc, "PARSE-TYPE-ERROR", "%s", desc.c_str());
                return -1;
            }
            // a method that overrides the parent variant takes all of its calls, so the methods after it are not
            // reached for them (a parent class declared through more than one inheritance path)
            if (override_sig) {
                break;
            }
        }
    }

    return 0;
}

int MethodFunctionBase::checkDomainOverrides() const {
    if (vlist.empty()) {
        return 0;
    }

    int rc = 0;
    ilist_t::const_iterator i = ilist.begin(), e = ilist.end();
    ++i;
    for (; i != e; ++i) {
        const MethodFunctionBase* m = METHFB_const((*i).func);
        for (vlist_t::const_iterator vi = m->vlist.begin(), ve = m->vlist.end(); vi != ve; ++vi) {
            const MethodVariantBase* base_variant = METHVB_const(*vi);
            // only the functional domains declared on user methods in Qore source must be repeated in an override
            if (!base_variant->isUser()) {
                continue;
            }
            int64 base_dom = base_variant->getUserVariantBase()->getDeclaredDomain();
            if (!base_dom) {
                continue;
            }

            const AbstractFunctionSignature* child_sig = nullptr;
            if (parseCompareResolvedSignature(vlist, base_variant->getSignature(), child_sig) == QTI_NOT_EQUAL) {
                continue;
            }

            const MethodVariantBase* child_variant = find_method_variant_by_signature(vlist, child_sig);
            if (!child_variant || !child_variant->isUser()) {
                continue;
            }
            int64 missing = base_dom & ~child_variant->getUserVariantBase()->getDeclaredDomain();
            if (!missing) {
                continue;
            }

            const UserSignature* usig = dynamic_cast<const UserSignature*>(child_variant->getSignature());
            const QoreProgramLocation* loc = usig ? usig->getParseLocation() : &loc_builtin;
            parseException(*loc, "DOMAIN-METHOD-ERROR",
                "child class method %s::%s(%s) overrides parent class method %s::%s(%s) [dom=%s] without declaring "
                "functional domain %s; an override must declare every functional domain of the method it overrides",
                qc->getName(), getName(), child_variant->getSignature()->getSignatureText(), m->qc->getName(),
                getName(), base_variant->getSignature()->getSignatureText(),
                qore_get_source_domain_names(base_dom).c_str(), qore_get_source_domain_names(missing).c_str());
            rc = -1;
        }
    }

    return rc;
}

void MethodFunctionBase::addBuiltinMethodVariant(MethodVariantBase* variant) {
    ClassAccess ma = variant->getAccess();
    if (access > ma) {
        access = ma;
    }
    if (!has_final && variant->isFinal()) {
        has_final = true;
    }
    if (is_abstract && !variant->isAbstract()) {
        is_abstract = false;
    }
    if (!has_private_internal_variants && ma == Internal) {
        has_private_internal_variants = true;
    }
    addBuiltinVariant(variant);
}

int MethodFunctionBase::parseAddUserMethodVariant(MethodVariantBase* variant) {
    int rc = addPendingVariant(variant);
    if (!rc) {
        ClassAccess ma = variant->getAccess();
        if (access > ma) {
            access = ma;
        }
        if (!has_final && variant->isFinal()) {
            has_final = true;
        }
        if (is_abstract && !variant->isAbstract()) {
            is_abstract = false;
        }
        if (!has_private_internal_variants && ma == Internal) {
            has_private_internal_variants = true;
        }
    }
    return rc;
}

static void do_variant_sig(QoreString& csig, const std::string& name, const MethodVariantBase* v, const char* mod) {
    if (v->isAbstract()) {
        csig.concat("abstract ");
    }
    switch (v->getAccess()) {
        case Public: csig.concat("pub "); break;
        case Private: csig.concat("priv "); break;
        case Internal: csig.concat("int "); break;
        case Inaccessible: assert(false); break;
    }
    if (mod) {
        csig.concat(mod);
        csig.concat(' ');
    }
    csig.concat(name);
    csig.concat('(');
    csig.concat(v->getSignature()->getSignatureText());
    csig.concat(')');
    // the declared return type is part of the signature, with namespace paths like the parameter types: code typed
    // with a class of one Program calls the methods of an object of the same class of another Program and takes the
    // return types of its own declarations (qore#7457); a return type that is not declared but implied by the parse
    // options (nothing under PO_REQUIRE_TYPES or PO_REQUIRE_PROTOTYPES) is left out, as is that of a constructor,
    // destructor or copy method, which declares none: the same declaration parsed with and without these options is
    // the same class
    const AbstractFunctionSignature* sig = v->getSignature();
    const QoreTypeInfo* rti = sig->getReturnTypeInfo();
    if (rti && !sig->returnTypeIsImplied() && name != "constructor" && name != "destructor" && name != "copy") {
        csig.concat(" -> ");
        csig.concat(QoreTypeInfo::getPath(rti));
    }
    csig.concat('\n');
}

void MethodFunctionBase::parseSignatures(QoreString& csig, const char* mod) const {
    for (vlist_t::const_iterator i = vlist.begin(), e = vlist.end(); i != e; ++i) {
        const MethodVariantBase* v = METHVB_const(*i);
        do_variant_sig(csig, name, v, mod);
    }
}

void MethodFunctionBase::parseCommitMethod() {
    parseCommit();
}

void MethodFunctionBase::parseRollbackMethod() {
    parseRollback();
}

void MethodFunctionBase::replaceAbstractVariantIntern(MethodVariantBase* variant) {
    assert(!variant->isAbstract());
    variant->ref();
    AbstractFunctionSignature& sig = *(variant->getSignature());
    bool relaxed_match = qore_class_private::get(*getClass())->ahm.relaxed_match;

    for (vlist_t::iterator i = vlist.begin(), e = vlist.end(); i != e; ++i) {
        (*i)->parseResolveUserSignature();
        // For an abstract entry the concrete implementation is the signature accepting its calls.
        const MethodVariantBase* entry = METHVB_const(*i);
        bool match = entry->isAbstract()
            ? variant->isSignatureIdentical(*entry->getSignature(), relaxed_match, nullptr, true)
                && method_contract_satisfied(entry, variant)
            : entry->isSignatureIdentical(sig, relaxed_match);
        if (match) {
            pending_save.push_back(*i);
            vlist.erase(i);
            vlist.push_back(variant);
            // the method has a concrete variant now: a call does not skip it as an abstract method, also when the
            // abstract variant that it replaces was its only variant (qore#7277)
            if (is_abstract) {
                is_abstract = false;
            }
            //printd(5, "MethodFunctionBase::replaceAbstractVariantIntern() this: %p replacing %p ::%s%s in vlist\n",
            //    this, variant, getName(), variant->getAbstractSignature());
            return;
        }
    }
    //printd(5, "MethodFunctionBase::replaceAbstractVariantIntern() this: %p adding %p ::%s%s to vlist\n", this,
    //    variant, getName(), variant->getAbstractSignature());
    vlist.push_back(variant);
    if (is_abstract) {
        is_abstract = false;
    }
}

ClassAccess MethodFunctionBase::getImplementedVariantAccess(const MethodVariantBase* v) const {
    ClassAccess va = v->getAccess();
    if (pending_save.empty() || v->isAbstract()) {
        return va;
    }
    bool relaxed_match = qore_class_private::get(*getClass())->ahm.relaxed_match;
    AbstractFunctionSignature& sig = *(const_cast<MethodVariantBase*>(v)->getSignature());
    for (const AbstractQoreFunctionVariant* i : pending_save) {
        const MethodVariantBase* av = METHVB_const(i);
        if (av->isAbstract() && va < av->getAccess() && av->isSignatureIdentical(sig, relaxed_match)) {
            va = av->getAccess();
        }
    }
    return va;
}

void MethodFunctionBase::replaceAbstractVariant(MethodVariantBase* variant, ClassAccess min_access) {
    replaceAbstractVariantIntern(variant);

    // the variant object is the parent class's: its access in this method is recorded here: the more restrictive of
    // the access given, that of an abstract variant of this method that it replaced, and its own (qore#7277)
    ClassAccess ma = variant->getAccess();
    {
        ClassAccess va = getImplementedVariantAccess(variant);
        if (va < min_access) {
            va = min_access;
        }
        if (va != ma) {
            implemented_access.emplace_back(variant, va);
        }
    }

    // the method has the access of its least restrictive variant, now without the abstract variant replaced: a public
    // abstract method that only a private variant of a parent class implements is private, as a method that the class
    // implements with a private variant of its own (qore#7206); a variant that implements an abstract variant of the
    // method has the more restrictive of both accesses, so that a private abstract method that a public variant of a
    // privately inherited class implements stays private (qore#7277)
    access = Internal;
    for (vlist_t::const_iterator i = vlist.begin(), e = vlist.end(); i != e; ++i) {
        ClassAccess va = METHVB_const(*i)->getAccess();
        if (hasImplementedVariantAccess()) {
            va = getVariantAccess(*i, va);
        }
        if (access > va) {
            access = va;
        }
    }

    if (!has_final && variant->isFinal()) {
        has_final = true;
    }
    // a private:internal variant of a parent class is not a private:internal variant of the method's own class: the
    // code of the class does not call the method first for it (runtimeFindCommittedMethodForEval()), as it cannot call
    // the variant (qore#7277)
    if (!has_private_internal_variants && ma == Internal && variant->getClass() == getClass()) {
        has_private_internal_variants = true;
    }
}

// if an identical signature is found to the passed variant, then it is removed from the abstract list
MethodVariantBase* MethodFunctionBase::parseHasVariantWithSignature(MethodVariantBase* v, bool relaxed_match,
        const QoreTypeInfo* receiver) const {
    v->parseResolveUserSignature();
    AbstractFunctionSignature& sig = *(v->getSignature());
    for (vlist_t::const_iterator i = vlist.begin(), e = vlist.end(); i != e; ++i) {
        (*i)->parseResolveUserSignature();
        MethodVariantBase* candidate = reinterpret_cast<MethodVariantBase*>(*i);
        if (candidate->isSignatureIdentical(sig, relaxed_match, receiver, v->isAbstract() && !candidate->isAbstract())
                && method_contract_satisfied(v, candidate)) {
            return candidate;
        }
    }
    return nullptr;
}

bool MethodFunctionBase::parseHasAmbiguousSignature(const MethodFunctionBase& other, bool relaxed_match) const {
    for (vlist_t::const_iterator li = vlist.begin(), le = vlist.end(); li != le; ++li) {
        (*li)->parseResolveUserSignature();
        const AbstractFunctionSignature* lsig = (*li)->getSignature();
        if (!lsig) {
            return true;
        }

        int compat_count = 0;
        for (vlist_t::const_iterator oi = other.vlist.begin(), oe = other.vlist.end(); oi != oe; ++oi) {
            (*oi)->parseResolveUserSignature();
            const AbstractFunctionSignature* osig = (*oi)->getSignature();
            if (!osig) {
                return true;
            }
            if (signatures_ambiguous(*lsig, *osig, relaxed_match)) {
                if (++compat_count > 1) {
                    return true;
                }
            }
        }
    }
    return false;
}

// runtime version - assumes signatures are already resolved
MethodVariantBase* MethodFunctionBase::runtimeHasVariantWithSignature(MethodVariantBase* v, bool relaxed_match) const {
    AbstractFunctionSignature& sig = *(v->getSignature());
    for (vlist_t::const_iterator i = vlist.begin(), e = vlist.end(); i != e; ++i) {
        MethodVariantBase* candidate = reinterpret_cast<MethodVariantBase*>(*i);
        if (candidate->isSignatureIdentical(sig, relaxed_match, nullptr, v->isAbstract() && !candidate->isAbstract())
                && method_contract_satisfied(v, candidate)) {
            return candidate;
        }
    }
    return nullptr;
}

QoreValue UserMethodVariant::evalMethod(QoreObject* self, CodeEvaluationHelper& ceh, ExceptionSink* xsink) const {
    //QORE_TRACE("UserMethodVariant::evalMethod()");
    // the sandboxed rule of non-public method calls (qore#7102), in the class context of the caller: outlined, so
    // that the frame of a method call has no more than before the rule while no code in the process is sandboxed
    if (qore_sandboxed_code_active()) {
        return evalCheckedMethod(self, ceh, xsink);
    }
    if (synchronized) {
        return evalSynchronizedMethod(self, ceh, xsink);
    }
    // the callers have returned already if setting up the call (CodeEvaluationHelper) raised an exception
    assert(!*xsink);
    // Inherited methods are copied into the child class, but user variants are
    // shared with the original declaring method. Execute the body in the
    // declaring class context so self-member access resolves private:internal
    // storage from the class where the body was parsed.
    return eval(qmethod->getName(), &ceh, self, xsink, getClassPriv());
}

QoreValue UserMethodVariant::evalCheckedMethod(QoreObject* self, CodeEvaluationHelper& ceh,
        ExceptionSink* xsink) const {
    if (qore_object_private::checkSandboxedMethodCall(self, getAccess(), qmethod->getName(), xsink)) {
        return QoreValue();
    }
    if (synchronized) {
        return evalSynchronizedMethod(self, ceh, xsink);
    }
    assert(!*xsink);
    return eval(qmethod->getName(), &ceh, self, xsink, getClassPriv());
}

QoreValue UserMethodVariant::evalSynchronizedMethod(QoreObject* self, CodeEvaluationHelper& ceh,
        ExceptionSink* xsink) const {
    assert(synchronized);
    VRMutexOptionalLockHelper vrmolh(self
        ? qore_object_private::get(*self)->getGate()
        : ceh.getClass()->getGate(), xsink);
    if (*xsink) {
        return QoreValue();
    }
    //printd(5, "UserMethodVariant::evalMethod() this: %p %s::%s() self: %p cctx: %p (%s)\n", this,
    //    getClassPriv()->name.c_str(), qmethod->getName(), self, runtime_get_class(),
    //    runtime_get_class() ? runtime_get_class()->name.c_str() : "n/a");
    // Inherited methods are copied into the child class, but user variants are
    // shared with the original declaring method. Execute the body in the
    // declaring class context so self-member access resolves private:internal
    // storage from the class where the body was parsed.
    return eval(qmethod->getName(), &ceh, self, xsink, getClassPriv());
}

thread_local QoreBaseClassConstructionFrame* QoreBaseClassConstructionFrame::current = nullptr;

int QoreBaseClassConstructionFrame::exec(QoreObject* self, const QoreClass* base, const QoreListNode* args,
        ExceptionSink* xsink) {
    // only the innermost frame of the thread: a constructor can construct other objects, also of its own class,
    // before it calls this, but their frames are gone by then, so a legitimate call is always for the object of the
    // innermost frame; a call for the object of an outer frame (from the construction of another object) is refused
    // (qore#8874)
    QoreBaseClassConstructionFrame* f = current;
    if (!f) {
        xsink->raiseException("BASE-CLASS-CONSTRUCTOR-ERROR", "cannot run the constructors of the base classes of "
            "an object of class '%s': the thread is not running a builtin constructor that runs the constructors of "
            "the base classes itself (QoreClass::setConstructorRunsBaseClassConstructors())", self->getClassName());
        return -1;
    }
    if (f->self != self) {
        xsink->raiseException("BASE-CLASS-CONSTRUCTOR-ERROR", "cannot run the constructors of the base classes of "
            "an object of class '%s': the construction of another object (of class '%s') is running; only the "
            "builtin constructor that constructs the object can make the call", self->getClassName(),
            f->cls.getName());
        return -1;
    }
    if (f->ran) {
        xsink->raiseException("BASE-CLASS-CONSTRUCTOR-ERROR", "the constructors of the base classes of class '%s' "
            "have already been run for the object that its constructor constructs", f->cls.getName());
        return -1;
    }
    // set first: whatever happens, they are not run again for the object, and the constructor's call does not raise
    // the error of a constructor that did not run them
    f->ran = true;

    if (base) {
        // the base class in the hierarchy of the class (a class of another Program has the same ID as its copy)
        const QoreClass* hbase = base->getID() == f->cls.getID() ? nullptr : f->cls.getClass(base->getID());
        if (!hbase) {
            xsink->raiseException("BASE-CLASS-CONSTRUCTOR-ERROR", "cannot give arguments to the constructor of class "
                "'%s' in the construction of an object of class '%s': it is not a base class of the class",
                base->getName(), f->cls.getName());
            return -1;
        }
        if (args && !args->empty() && !qore_class_private::get(*hbase)->constructor) {
            xsink->raiseException("BASE-CLASS-CONSTRUCTOR-ERROR", "cannot give arguments to the constructor of class "
                "'%s' in the construction of an object of class '%s': the class has no constructor",
                hbase->getName(), f->cls.getName());
            return -1;
        }
        // a class with a base class has the lists
        assert(f->bcl && f->bceal);
        // a virtual base class is constructed by the class whose private data it shares: it takes no arguments
        for (auto& i : f->bcl->sml.view()) {
            if (i.first->getID() == hbase->getID()) {
                if (i.second) {
                    xsink->raiseException("BASE-CLASS-CONSTRUCTOR-ERROR", "cannot give arguments to the constructor "
                        "of class '%s' in the construction of an object of class '%s': it is a virtual base class",
                        hbase->getName(), f->cls.getName());
                    return -1;
                }
                break;
            }
        }
        if (f->bceal->isConstructedOrGiven(hbase->getID())
            || qore_object_private::get(*self)->checkData(hbase->getID())) {
            xsink->raiseException("BASE-CLASS-CONSTRUCTOR-ERROR", "cannot give arguments to the constructor of class "
                "'%s' in the construction of an object of class '%s': it has already been constructed for the object "
                "or given arguments (by the base class argument list of another constructor of the object)",
                hbase->getName(), f->cls.getName());
            return -1;
        }
        if (f->bceal->addFromBuiltinConstructor(hbase->getID(), args, xsink)) {
            return -1;
        }
    }

    // a class without base classes has nothing to run
    if (!f->bcl) {
        f->ok = true;
        return 0;
    }
    // as the constructor's prelude runs them (ConstructorMethodVariant::constructorPreludeImpl())
    CodeContextHelper cch(xsink, CT_BUILTIN, "constructor", self, qore_class_private::get(f->cls));
    if (f->lexical) {
        f->bcl->execConstructors({}, self, f->bceal, f->rc, xsink);
    } else {
        f->bcl->execConstructors(self, f->bceal, f->rc, xsink);
    }
    if (*xsink) {
        return -1;
    }
    f->ok = true;
    return 0;
}

//! Checks the construction after a builtin constructor of a class that runs the constructors of its base classes
//! itself returned (qore#8874)
/** If the constructor returned without an exception and without having run them, or after a failed call whose
    exception it cleared, the construction fails

    @return true if the construction succeeded
*/
static bool qore_check_base_class_construction(
        const QoreBaseClassConstructionFrame& frame, const QoreClass& thisclass, ExceptionSink* xsink) {
    if (qore_constructor_has_event(xsink)) {
        return false;
    }
    if (!frame.done()) {
        xsink->raiseException("BASE-CLASS-CONSTRUCTOR-ERROR", "the constructor of class '%s' returned without "
            "running the constructors of its base classes (QoreObject::execBaseClassConstructors())",
            thisclass.getName());
        return false;
    }
    // the call failed, and the constructor cleared its exception: the base classes were not all constructed
    if (!frame.succeeded()) [[unlikely]] {
        xsink->raiseException("BASE-CLASS-CONSTRUCTOR-ERROR", "the constructor of class '%s' returned without an "
            "exception after the call that runs the constructors of its base classes failed "
            "(QoreObject::execBaseClassConstructors())", thisclass.getName());
        return false;
    }
    return true;
}

// the variant of a class with the flag runs every call here (BuiltinConstructorRunningBaseClassesValueVariant), so that
// the constructors of other classes test nothing (qore#8874)
bool BuiltinConstructorValueVariant::evalConstructorRunningBaseClassConstructors(
        const QoreClass& thisclass, QoreObject* self, const QoreListNode* args, BCList* bcl, BCEAList* bceal,
        RuntimeConfig& rc, bool lexical, ExceptionSink* xsink) const {
    CodeContextHelper cch(xsink, CT_BUILTIN, "constructor", self, qore_class_private::get(thisclass));
    // instead of the constructor's prelude: the constructor runs them with QoreObject::execBaseClassConstructors()
    QoreBaseClassConstructionFrame frame(self, thisclass, bcl, bceal, rc, lexical);
    constructor(self, args, rc, xsink);
    return qore_check_base_class_construction(frame, thisclass, xsink);
}

// see BuiltinConstructorValueVariant::evalConstructorRunningBaseClassConstructors()
bool BuiltinExternalConstructorValueVariant::evalConstructorRunningBaseClassConstructors(const QoreClass& thisclass,
        QoreObject* self, const QoreListNode* args, BCList* bcl, BCEAList* bceal, RuntimeConfig& rc, bool lexical,
        ExceptionSink* xsink) const {
    CodeContextHelper cch(xsink, CT_BUILTIN, "constructor", self, qore_class_private::get(thisclass));
    QoreBaseClassConstructionFrame frame(self, thisclass, bcl, bceal, rc, lexical);
    constructor(*qmethod, ptr, self, args, rc, xsink);
    return qore_check_base_class_construction(frame, thisclass, xsink);
}

bool BuiltinConstructorRunningBaseClassesValueVariant::evalConstructor(const QoreClass& thisclass, QoreObject* self,
        CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const {
    return evalConstructorRunningBaseClassConstructors(thisclass, self, ceh.getArgs(), bcl, bceal,
        ceh.getRuntimeConfig(), false, xsink);
}

bool BuiltinConstructorRunningBaseClassesValueVariant::evalLexicalConstructor(const QoreClass& thisclass,
        QoreObject* self, CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const {
    return evalConstructorRunningBaseClassConstructors(thisclass, self, ceh.getArgs(), bcl, bceal,
        ceh.getRuntimeConfig(), true, xsink);
}

bool BuiltinExternalConstructorRunningBaseClassesValueVariant::evalConstructor(const QoreClass& thisclass,
        QoreObject* self, CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const {
    return evalConstructorRunningBaseClassConstructors(thisclass, self, ceh.getArgs(), bcl, bceal,
        ceh.getRuntimeConfig(), false, xsink);
}

bool BuiltinExternalConstructorRunningBaseClassesValueVariant::evalLexicalConstructor(const QoreClass& thisclass,
        QoreObject* self, CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const {
    return evalConstructorRunningBaseClassConstructors(thisclass, self, ceh.getArgs(), bcl, bceal,
        ceh.getRuntimeConfig(), true, xsink);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE bool BuiltinConstructorValueVariant::evalConstructorImpl(LexicalSemanticPolicy policy, const QoreClass& thisclass, QoreObject* self,
        CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const {
    // a class with the flag has BuiltinConstructorRunningBaseClassesValueVariant variants (qore#8874)
    assert(!qore_class_private::get(thisclass)->ctor_runs_bcl);

    CodeContextHelper cch(xsink, CT_BUILTIN, "constructor", self, qore_class_private::get(thisclass));

    if (constructorPreludeImpl<Lexical>({}, thisclass, ceh, self, bcl, bceal, xsink))
        return false;

    constructor(self, ceh.getArgs(), ceh.getRuntimeConfig(), xsink);
    return !qore_constructor_has_event(xsink);
}

bool BuiltinConstructorValueVariant::evalConstructor(const QoreClass& thisclass, QoreObject* self,
        CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const {
    return evalConstructorImpl<false>({}, thisclass, self, ceh, bcl, bceal, xsink);
}

const BuiltinConstructorValueVariant* BuiltinConstructorValueVariant::getDirectBuiltinConstructor() const {
    // see the declaration: what the variant search and CodeEvaluationHelper check at run time for a call without
    // arguments, other than the functional domains, cannot refuse the variant
    if (signature.numParams() || signature.declaresTypeParameters() || signature.needsTypeParameterSubstitution()
            || (getFlags() & (QCF_NOOP | QCF_RUNTIME_NOOP | QCF_NO_DOMAIN_THROW))
            // (the external-information domain, which a call for a borrower restricted from it refuses, qore#7678)
            || (getFunctionality() & (QDOM_UNCONTROLLED_API | QDOM_EXTERNAL_INFO))
            || getAccess() != Public) {
        return nullptr;
    }
    return this;
}

bool BuiltinConstructorValueVariant::evalDirectConstructor(const QoreClass& thisclass, QoreObject* self,
        BCList* bcl, BCEAList* bceal, RuntimeConfig& rc, ExceptionSink* xsink) const {
    // as evalConstructorImpl(), which runs the constructor with the arguments of the call: there are none; a class with
    // the flag has BuiltinConstructorRunningBaseClassesValueVariant variants, which are not called here (qore#8874)
    assert(!qore_class_private::get(thisclass)->ctor_runs_bcl);

    CodeContextHelper cch(xsink, CT_BUILTIN, "constructor", self, qore_class_private::get(thisclass));

    if (constructorPreludeImpl<false>({}, thisclass, rc, self, bcl, bceal, xsink))
        return false;

    constructor(self, nullptr, rc, xsink);
    return !qore_constructor_has_event(xsink);
}

bool BuiltinConstructorValueVariant::evalConstructor(LexicalSemanticPolicy policy, const QoreClass& thisclass, QoreObject* self,
        CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const {
    return evalConstructorImpl<true>(policy, thisclass, self, ceh, bcl, bceal, xsink);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE bool BuiltinExternalConstructorValueVariant::evalConstructorImpl(LexicalSemanticPolicy policy, const QoreClass& thisclass, QoreObject* self,
        CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const {
    // a class with the flag has BuiltinExternalConstructorRunningBaseClassesValueVariant variants (qore#8874)
    assert(!qore_class_private::get(thisclass)->ctor_runs_bcl);

    CodeContextHelper cch(xsink, CT_BUILTIN, "constructor", self, qore_class_private::get(thisclass));

    if (constructorPreludeImpl<Lexical>({}, thisclass, ceh, self, bcl, bceal, xsink))
        return false;

    constructor(*qmethod, ptr, self, ceh.getArgs(), ceh.getRuntimeConfig(), xsink);
    return !qore_constructor_has_event(xsink);
}

bool BuiltinExternalConstructorValueVariant::evalConstructor(const QoreClass& thisclass, QoreObject* self,
        CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const {
    return evalConstructorImpl<false>({}, thisclass, self, ceh, bcl, bceal, xsink);
}

bool BuiltinExternalConstructorValueVariant::evalConstructor(LexicalSemanticPolicy policy, const QoreClass& thisclass, QoreObject* self,
        CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const {
    return evalConstructorImpl<true>(policy, thisclass, self, ceh, bcl, bceal, xsink);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE int ConstructorMethodVariant::constructorPreludeImpl(LexicalSemanticPolicy policy, const QoreClass& thisclass, RuntimeConfig& rc,
        QoreObject* self, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const {
    // as before qore#8874, so that the constructor calls, which inline the prelude, cost no more: the base class
    // argument list is executed out of line, and the loop over the base classes is inlined (it was inlined before as
    // well; with more callers of BCList::execConstructors(), the compiler no longer inlines it by itself)
    if (bcl) {
        const BCAList* bcal = getBaseClassArgumentList();
        if (bcal) {
            if constexpr (Lexical) bcal->execBaseClassConstructorArgs({}, thisclass, bceal, xsink);
            else bcal->execBaseClassConstructorArgs(thisclass, bceal, xsink);
            if (*xsink) {
                return -1;
            }
        }
        bcl->execConstructorsImpl<Lexical>({}, self, bceal, rc, xsink);
        if (*xsink) {
            return -1;
        }
    }

    return 0;
}

int ConstructorMethodVariant::constructorPrelude(const QoreClass& thisclass, CodeEvaluationHelper& ceh,
        QoreObject* self, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const {
    return constructorPreludeImpl<false>({}, thisclass, ceh, self, bcl, bceal, xsink);
}

int ConstructorMethodVariant::constructorPrelude(LexicalSemanticPolicy policy, const QoreClass& thisclass, CodeEvaluationHelper& ceh,
        QoreObject* self, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const {
    return constructorPreludeImpl<true>(policy, thisclass, ceh, self, bcl, bceal, xsink);
}

UserConstructorVariant::~UserConstructorVariant() {
    delete bcal;
}

void UserConstructorVariant::setBCAList(BCAList* n_bcal) {
    delete bcal;
    bcal = n_bcal;
}

//! Instantiates the argv variable of a constructor call for the arguments of its base class constructors
/** If argv cannot be instantiated (std::bad_alloc), it has released the list and is not on the stack
    (LocalVar::instantiate()): MEMORY-ALLOCATION-ERROR is raised in the call's frame, and the call's parameters and
    self are released by their helpers (qore#8470)

    @return 0 if argv was instantiated, -1 if not
*/
static QORE_INTERN_ALWAYS_INLINE int qore_instantiate_constructor_argv(const UserSignature& signature,
        QoreListNode* argv, ExceptionSink* xsink) {
    try {
        signature.argvid->instantiate(argv);
    } catch (const std::bad_alloc&) {
        qore_raise_allocation_failure(xsink, "the instantiation of $argv");
        return -1;
    }
    return 0;
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE bool UserConstructorVariant::evalConstructorImpl(LexicalSemanticPolicy policy, const QoreClass &thisclass, QoreObject* self,
        CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const {
    UserVariantExecHelper uveh(this, &ceh, xsink);
    if (!uveh)
        return false;

    CodeContextHelper cch(xsink, CT_USER, "constructor", self, qore_class_private::get(thisclass), false);

    // instantiate "self" before executing base class constructors in case base class constructor arguments reference
    // "self"; RAII so uninstantiateSelf() runs even on C++ exception unwind through evalIntern
    // (otherwise the orphaned self lvalue trips QoreLValue::removeValue's static_assignment assert
    // at later program teardown — or in release races a dispatcher worker holding the same object's ref)
    assert(signature.selfid);
    SelfInstantiationHelper self_helper(signature.selfid, self, xsink);
    // MEMORY-ALLOCATION-ERROR if self cannot be instantiated; the constructor does not run (qore#8470)
    if (!self_helper) {
        return false;
    }

    // Capture completion before argv and UVEH parameter cleanup can raise (#6086).
    bool completed = false;
    // the prelude does nothing without base classes; with them, argv is instantiated and the call's implicit arguments
    // are set for the base class constructors, whose arguments constructorPreludeImpl() evaluates: the implicit
    // arguments are set until then (qore#8550); the body sets its own.  The helper is scoped to the block rather than
    // held in a std::optional, so that the call keeps and tests no flag of its state (qore#8874: the cost of a
    // construction)
    int prelude_rc = 0;
    if (bcl) {
        ReferenceHolder<QoreListNode>& argv = uveh.getArgv();
        if (qore_instantiate_constructor_argv(signature, argv ? argv->listRefSelf() : nullptr, xsink)) {
            return false;
        }
        ArgvContextHelper argv_helper(argv ? argv->listRefSelf() : nullptr, xsink);
        prelude_rc = constructorPreludeImpl<Lexical>({}, thisclass, ceh, self, bcl, bceal, xsink);
    }
    if (!prelude_rc) {
        evalIntern("constructor", uveh.getArgv(), nullptr, xsink,
            QoreConstructorCompletion{completed}).discard(xsink);
    }

    // uninstantiate argv
    if (bcl)
        signature.argvid->uninstantiate(xsink);

    // self uninstantiation now handled by SelfInstantiationHelper RAII above
    return completed;
}

bool UserConstructorVariant::evalConstructor(const QoreClass &thisclass, QoreObject* self,
        CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const {
    return evalConstructorImpl<false>({}, thisclass, self, ceh, bcl, bceal, xsink);
}

const UserConstructorVariant* UserConstructorVariant::getDirectUserConstructor() const {
    // computed once: the variant is called only after it has been parse-initialized, which sets what it depends on
    int8_t rv = direct_call.load(std::memory_order_relaxed);
    if (rv < 0) {
        // a variant with lexical parameter policies checks its arguments with them (LexicalUserVariant::
        // prepareCallArguments()): it is called through CodeEvaluationHelper
        rv = (isStaticallyFastCallEligible() && !(getFlags() & QCF_NO_DOMAIN_THROW)
            && !dynamic_cast<const LexicalUserVariant<UserConstructorVariant>*>(this)) ? 1 : 0;
        direct_call.store(rv, std::memory_order_relaxed);
    }
    return rv ? this : nullptr;
}

namespace {
//! Uninstantiates the parameters of a direct constructor call, as ~UserVariantExecHelper() does
class QoreDirectConstructorParams {
public:
    QoreDirectConstructorParams(const UserSignature& sig, ExceptionSink* xsink) : sig(sig), xsink(xsink) {
    }

    ~QoreDirectConstructorParams() {
        for (unsigned i = 0; i < bound; ++i) {
            sig.lv[i]->uninstantiate(xsink);
        }
    }

    //! the number of parameters instantiated
    unsigned bound = 0;

private:
    const UserSignature& sig;
    ExceptionSink* xsink;
};
}

bool UserConstructorVariant::evalDirectConstructor(const QoreClass& thisclass, QoreObject* self, QoreListNode* args,
        bool take_args, BCList* bcl, BCEAList* bceal, RuntimeConfig& rc, QoreProgram* exec_pgm,
        ExceptionSink* xsink) const {
    // as UserVariantExecHelper(): the Program that the call runs in is entered, unless the expression of the
    // background operator makes the call itself (qore#7087), which is refused; then the frame boundary is set and the
    // parameters are instantiated
    ProgramThreadCountContextHelper ptcch(xsink, qore_check_background_direct_entry(pgm, true, xsink) ? nullptr
        : (exec_pgm ? exec_pgm : pgm), true);
    ThreadFrameBoundaryHelper tfbh(!*xsink);
    // declared after the helpers above, so that the parameters are uninstantiated before them, as in
    // UserVariantExecHelper
    QoreDirectConstructorParams params(signature, xsink);
    if (*xsink) {
        return false;
    }
    // as UserVariantBase::setupCall(): the arguments need no conversion (see qore_eval_direct_user_constructor()), so
    // each parameter takes its argument: the value itself from a temporary list that the call can edit, otherwise a
    // reference
    unsigned num_params = signature.numParams();
    assert((args ? args->size() : 0) == num_params);
    for (unsigned i = 0; i < num_params; ++i) {
        QoreValue val = take_args ? qore_list_private::get(*args)->takeExists(i) : args->retrieveEntry(i).refSelf();
        try {
            signature.lv[i]->instantiate(val, signature.getParamTypeInfo(i));
        } catch (const std::bad_alloc&) {
            // all or none: the parameter has released the value and is not on the stack (LocalVar::instantiate()),
            // and those before it are uninstantiated by their helper; the failure is raised in the call's frame, as
            // for any other error of the binding (qore#8470)
            qore_raise_allocation_failure(xsink, "the binding of a parameter");
            return false;
        }
        params.bound = i + 1;
    }

    // as evalConstructorImpl()
    CodeContextHelper cch(xsink, CT_USER, "constructor", self, qore_class_private::get(thisclass), false);

    assert(signature.selfid);
    SelfInstantiationHelper self_helper(signature.selfid, self, xsink);
    // MEMORY-ALLOCATION-ERROR if self cannot be instantiated; the constructor does not run (qore#8470)
    if (!self_helper) {
        return false;
    }

    bool completed = false;
    ReferenceHolder<QoreListNode> argv(xsink);
    // argv and the implicit arguments for base class constructors, set until their arguments are evaluated
    // (qore#8550): the call has no arguments beyond its parameters; the prelude does nothing without base classes, and
    // the helper is scoped to the block, as in evalConstructorImpl() (qore#8874)
    int prelude_rc = 0;
    if (bcl) {
        if (qore_instantiate_constructor_argv(signature, nullptr, xsink)) {
            return false;
        }
        ArgvContextHelper argv_helper(nullptr, xsink);
        prelude_rc = constructorPreludeImpl<false>({}, thisclass, rc, self, bcl, bceal, xsink);
    }
    if (!prelude_rc) {
        evalIntern("constructor", argv, nullptr, xsink, QoreConstructorCompletion{completed}).discard(xsink);
    }

    if (bcl)
        signature.argvid->uninstantiate(xsink);

    return completed;
}

bool UserConstructorVariant::evalConstructor(LexicalSemanticPolicy policy, const QoreClass &thisclass, QoreObject* self,
        CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const {
    return evalConstructorImpl<true>(policy, thisclass, self, ceh, bcl, bceal, xsink);
}

int UserConstructorVariant::parseInit(QoreFunction* f) {
    source_qf = f;
    MethodFunctionBase* mf = static_cast<MethodFunctionBase*>(f);
    const QoreClass& parent_class = *(mf->MethodFunctionBase::getClass());

    signature.resolve();
    assert(!signature.getReturnTypeInfo() || signature.getReturnTypeInfo() == nothingTypeInfo);

    // push return type on stack (no return value can be used)
    ParseCodeInfoHelper rtih("constructor", nothingTypeInfo);

    // the implicit arguments of the body are those of its own call; a read of them outside any operator that sets
    // them is noted (qore#5805)
    ParseFunctionBodyImplicitArgHelper pia(reads_implicit_args);

    int err = 0;

    if (bcal && !parent_class.hasParentClass()) {
        parse_error(*signature.getParseLocation(), "base constructor arguments given for class '%s' that has no " \
            "parent classes", parent_class.getName());
        delete bcal;
        bcal = nullptr;
        err = -1;
    }

    //printd(5, "UserConstructorVariant::parseInitConstructor() this: %p %s::constructor() params: %d\n", this,
    //    parent_class.getName(), signature.numParams());
    // For AOT-compiled methods, statements is null (pre-compiled code)
    if (statements) {
        if (statements->parseInitConstructor(parent_class.getTypeInfo(), this, bcal, parent_class) && !err) {
            err = -1;
        }
    }

    // recheck types against committed types if necessary
    if (recheck) {
        f->parseCheckDuplicateSignatureCommitted(&signature);
    }

    return err;
}

void BuiltinDestructorVariant::evalDestructor(const QoreClass &thisclass, QoreObject* self, RuntimeConfig& rc,
        ExceptionSink* xsink) const {
    CodeContextHelper cch(xsink, CT_BUILTIN, "destructor", self, qore_class_private::get(thisclass));

    AbstractPrivateData* private_data = self->getAndClearPrivateData(thisclass.getID(), xsink);
    //printd(5, "BuiltinDestructorVariant::evalDestructor() o: %p, v: %d, classid: %d, private: %p\n", self,
    //    self->isValid(), thisclass.getID(), private_data);
    if (!private_data)
        return;
    destructor(self, private_data, rc, xsink);
}

void BuiltinExternalDestructorVariant::evalDestructor(const QoreClass &thisclass, QoreObject* self,
        RuntimeConfig& rc, ExceptionSink* xsink) const {
    CodeContextHelper cch(xsink, CT_BUILTIN, "destructor", self, qore_class_private::get(thisclass));

    AbstractPrivateData* private_data = self->getAndClearPrivateData(thisclass.getID(), xsink);
    //printd(5, "BuiltinExternalDestructorVariant::evalDestructor() o: %p, v: %d, private: %p\n", self,
    //    self->isValid(), private_data);
    if (!private_data)
        return;
    destructor(thisclass, ptr, self, private_data, rc, xsink);
}

void UserCopyVariant::evalCopy(const QoreClass& thisclass, QoreObject* self, QoreObject* old,
        CodeEvaluationHelper& ceh, BCList* scl, ExceptionSink* xsink) const {
    evalCopyImpl<false>(thisclass, self, old, ceh, scl, xsink);
}

template <bool Lexical>
void UserCopyVariant::evalCopyImpl(const QoreClass& thisclass, QoreObject* self, QoreObject* old,
        CodeEvaluationHelper& ceh, BCList* scl, ExceptionSink* xsink) const {
    // there can only be max 1 param
    assert(signature.numParams() <= 1);

    QoreListNode* args = new QoreListNode(autoTypeInfo);
    args->push(old->refSelf(), nullptr);
    ceh.setArgs(args);

    UserVariantExecHelper uveh(this, &ceh, xsink);
    if (!uveh) {
        return;
    }

    CodeContextHelper cch(xsink, CT_USER, "copy", self, qore_class_private::get(thisclass));

    if (scl) {
        if constexpr (Lexical) {
            scl->sml.execCopyMethods(signature.getDeclarationPolicy(), self, old, ceh.getRuntimeConfig(), xsink);
        } else {
            scl->sml.execCopyMethods(self, old, ceh.getRuntimeConfig(), xsink);
        }
        if (*xsink) {
            return;
        }
    }

    evalIntern("copy", uveh.getArgv(), self, xsink).discard(xsink);
}

// the variant of a lexical copy method is instantiated from the header (LexicalUserVariant::evalCopy()), and the
// file is compiled on its own without the single compilation unit
template void UserCopyVariant::evalCopyImpl<true>(const QoreClass& thisclass, QoreObject* self, QoreObject* old,
        CodeEvaluationHelper& ceh, BCList* scl, ExceptionSink* xsink) const;
template void UserCopyVariant::evalCopyImpl<false>(const QoreClass& thisclass, QoreObject* self, QoreObject* old,
        CodeEvaluationHelper& ceh, BCList* scl, ExceptionSink* xsink) const;

int UserCopyVariant::parseInit(QoreFunction* f) {
    source_qf = f;
    MethodFunctionBase* mf = static_cast<MethodFunctionBase*>(f);
    const QoreClass& parent_class = *(mf->MethodFunctionBase::getClass());

    int err = signature.resolve();

    // make sure there is max one parameter in the copy method
    if (signature.numParams() > 1) {
        parse_error(*signature.getParseLocation(), "maximum of one parameter may be defined in class copy methods " \
            "(%d defined); this parameter will be assigned to the old object when the method is executed",
            signature.numParams());
        if (!err) {
            err = -1;
        }
    }

    // push return type on stack (no return value can be used)
    ParseCodeInfoHelper rtih("copy", nothingTypeInfo);

    // the implicit arguments of the body are those of its own call; a read of them outside any operator that sets
    // them is noted (qore#5805)
    ParseFunctionBodyImplicitArgHelper pia(reads_implicit_args);

    // For AOT-compiled methods, statements is null (pre-compiled code)
    if (statements) {
        if (statements->parseInitMethod(parent_class.getTypeInfo(), this) && !err) {
            err = -1;
        }
    }

    // see if there is a type specification for the sole parameter and make sure it matches the class if there is
    if (signature.numParams()) {
        const QoreTypeInfo* typeInfo = signature.getParamTypeInfo(0);
        if (typeInfo) {
            if (QoreTypeInfo::parseReturns(typeInfo, &parent_class) == QTI_NOT_EQUAL) {
                // raise parse exception if parse exceptions have not been suppressed
                if (qore_program_ops(getProgram()).getParseExceptionSink()) {
                    QoreStringNode* desc = new QoreStringNode("the copy constructor will be passed ");
                    QoreTypeInfo::describeTypeComparison(*desc, parent_class.getTypeInfo(),
                        ", but the object's parameter was defined expecting ", typeInfo);
                    desc->concat(" instead");
                    qore_program_private::makeParseException(getProgram(), *signature.getParseLocation(),
                        "PARSE-TYPE-ERROR", desc);
                }
                if (!err) {
                    err = -1;
                }
            }
        } else { // set to class' type
            signature.setFirstParamType(parent_class.getTypeInfo());
        }
    }

    // only 1 variant is possible, no need to recheck types
    return err;
}

void BuiltinCopyVariantBase::evalCopy(const QoreClass& thisclass, QoreObject* self, QoreObject* old,
        CodeEvaluationHelper& ceh, BCList* scl, ExceptionSink* xsink) const {
    evalCopyImpl<false>({}, thisclass, self, old, ceh, scl, xsink);
}

void BuiltinCopyVariantBase::evalLexicalCopy(LexicalSemanticPolicy policy, const QoreClass& thisclass,
        QoreObject* self, QoreObject* old, CodeEvaluationHelper& ceh, BCList* scl, ExceptionSink* xsink) const {
    evalCopyImpl<true>(policy, thisclass, self, old, ceh, scl, xsink);
}

template <bool Lexical>
void BuiltinCopyVariantBase::evalCopyImpl(LexicalSemanticPolicy policy, const QoreClass& thisclass,
        QoreObject* self, QoreObject* old, CodeEvaluationHelper& ceh, BCList* scl, ExceptionSink* xsink) const {
    CodeContextHelper cch(xsink, CT_BUILTIN, "copy", self, qore_class_private::get(thisclass));

    if (scl) {
        if constexpr (Lexical) scl->sml.execCopyMethods(policy, self, old, ceh.getRuntimeConfig(), xsink);
        else scl->sml.execCopyMethods(self, old, ceh.getRuntimeConfig(), xsink);
        if (*xsink) {
            return;
        }
    }

    qore_object_ops(old).evalCopyMethodWithPrivateData(thisclass, this, self, ceh.getRuntimeConfig(), xsink);
}

namespace {
//! A call of a builtin constructor or destructor made without a CodeEvaluationHelper (qore#7336)
/** Makes what CodeEvaluationHelper makes for the call of a builtin variant whose variant is known, without arguments,
    in a class without a Program context, in the same order, and restores it in the same order when it is destroyed:
    the call site is taken (or hidden, for a destructor) and the pending call of a call reference is taken, the
    object's creation context (sandbox provenance) is applied and checked for isolation, the stack is checked, the
    pending caller parse options are taken, the receiver type, the return type and the runtime flags of the variant are
    set, and the variant's frame is pushed on the call stack, with the same name, call type, location, statement and
    Program.  The checks of the variant search are made by the callers (see qore_eval_direct_builtin_constructor()).

    Keep this in sync with CodeEvaluationHelper::CodeEvaluationHelper(), CodeEvaluationHelper::initImpl() and
    CodeEvaluationHelper::~CodeEvaluationHelper() (lib/Function.cpp); see design/object-construction-cost.md
*/
class QoreDirectBuiltinCall : public QoreStackLocation {
public:
    //! takes the call site (\a hide_call_site: hides it, as for a destructor) and the pending call reference call
    QoreDirectBuiltinCall(RuntimeConfig& rc, const qore_class_private* qc, const QoreFunction* func,
            bool hide_call_site) : rc(rc), qc(qc), func(func),
            // the thread's data is looked up once for the whole call (qore#7336)
            td(get_thread_data_for_native_calls()),
            loc(hide_call_site ? hide_runtime_call_site(td, hidden_call_site_slot, hidden_call_site)
                : take_runtime_call_location(td)) {
        // Qore code must never be started on an async I/O thread answering a fast route, as
        // CodeEvaluationHelper::CodeEvaluationHelper() asserts for a call (a destructor's helper does not)
        if (!hide_call_site) {
            QORE_ASSERT_NOT_IN_FAST_ROUTE();
        }
        rc_take_call_reference_call(rc, nullptr);
    }

    //! sets up the call of \a variant on \a self; returns -1 with an exception raised if the call cannot be made
    int enter(QoreObject* self, const AbstractQoreFunctionVariant* variant, ExceptionSink* xsink) {
        assert(&rc == &rc_get_tls_ref());
        assert(!self->getInstantiatedTypeInfo());
#ifdef DEBUG
        qore_dbg_runtime_chosen_variant = false;
#endif
        provenance.set(self);
        if (provenance.getContext()) [[unlikely]] {
            // the receiver frame of a builtin method's call (qore#7039)
            qore_mark_builtin_receiver_frame(provenance, this);
            // the receiver's code is of another tenant than the trusted build that a tenant called (qore#6536)
            if (qore_sandbox_check_isolation(td, xsink, "calling a method")) {
                return -1;
            }
        }
        // the restrictions that an object of a class that inherits this builtin class records for its builtin
        // methods (qore#7039)
        if (qore_object_private::get(*self)->builtin_origin && builtin_origin.push(self, this, xsink))
                [[unlikely]] {
            return -1;
        }
#ifdef QORE_MANAGE_STACK
        if (check_stack(td, xsink)) {
            return -1;
        }
#endif
        // the pending caller options are taken by the call, as by any call
        {
            QoreCallerCode code;
            runtime_take_call_caller_parse_options(td, code);
        }
        old_receiver_type_info = runtime_set_receiver_type_info(td, self->getClass()->getTypeInfo());
        restore_receiver_type_info = true;
        old_return_type_info = saveReturnTypeInfo(td, variant->getSignature()->getReturnTypeInfo());
        restore_return_type_info = true;
        old_rtflags = QoreRuntimeFlags::get(rc);
        QoreRuntimeFlags::set(rc, static_cast<q_rt_flags_t>(variant->getFlags()));
        restore_rtflags = true;
        stack_loc = update_get_runtime_stack_builtin_location(td, this, stmt, pgm, old_runtime_loc, nullptr);
        restore_stack = true;
        return 0;
    }

    ~QoreDirectBuiltinCall() {
        if (restore_stack) {
            update_runtime_stack_location(td, stack_loc, old_runtime_loc);
        }
        if (restore_rtflags) {
            QoreRuntimeFlags::set(rc, old_rtflags);
        }
        if (restore_receiver_type_info) {
            runtime_set_receiver_type_info(td, old_receiver_type_info);
        }
        if (restore_return_type_info) {
            saveReturnTypeInfo(td, old_return_type_info);
        }
        if (hidden_call_site) {
            *hidden_call_site_slot = hidden_call_site;
        }
    }

    QoreDirectBuiltinCall(const QoreDirectBuiltinCall&) = delete;
    QoreDirectBuiltinCall& operator=(const QoreDirectBuiltinCall&) = delete;

    virtual QoreProgram* getProgram() const override {
        return pgm;
    }

    virtual const AbstractStatement* getStatement() const override {
        return stmt;
    }

    virtual const std::string& getCallName() const override {
        return call_name.get(qc, func);
    }

    virtual qore_call_t getCallType() const override {
        return CT_BUILTIN;
    }

    virtual const QoreProgramLocation& getLocation() const override {
        return loc ? *loc : loc_builtin;
    }

private:
    RuntimeConfig& rc;
    const qore_class_private* qc;
    const QoreFunction* func;
    //! the current thread's data (get_thread_data_for_native_calls())
    void* td;
    //! the call site hidden while the call runs, restored through the slot
    const QoreProgramLocation** hidden_call_site_slot = nullptr;
    const QoreProgramLocation* hidden_call_site = nullptr;
    const QoreProgramLocation* loc;
    QoreSandboxProvenanceHelper provenance;
    CodeEvaluationCallName call_name;
    QoreProgram* pgm = nullptr;
    const AbstractStatement* stmt = nullptr;
    const QoreStackLocation* stack_loc = nullptr;
    const QoreProgramLocation* old_runtime_loc = nullptr;
    const QoreTypeInfo* old_receiver_type_info = nullptr;
    const QoreTypeInfo* old_return_type_info = nullptr;
    q_rt_flags_t old_rtflags = 0;
    bool restore_stack = false;
    bool restore_rtflags = false;
    bool restore_receiver_type_info = false;
    bool restore_return_type_info = false;
    //! the builtin origin of the receiver (qore#7039): one byte, which a frame is allocated for only when it is
    //! needed; destroyed before provenance, which is declared before it
    QoreBuiltinOriginFrame builtin_origin;
};

//! A call of a user constructor made without a CodeEvaluationHelper (qore#7336)
/** Makes what CodeEvaluationHelper makes for the call of a user constructor whose variant is known and whose arguments
    need no conversion, in the same order, and restores it in the same order when it is destroyed: the call site and
    the pending call of a call reference are taken, the object's creation context (sandbox provenance) is applied and
    checked for isolation, the stack is checked, the pending caller parse options are taken, the Program context of the
    class is entered (the call Program context, the Program, and its parse options), the receiver type, the return type
    and the runtime flags of the variant are set, and the variant's frame is pushed on the call stack, with the same
    name, call type, location, statement and Program.  A call that enters a module's Program from another Program,
    which sets the module call's parse options override, is not made here (see qore_eval_direct_user_constructor()).

    Keep this in sync with CodeEvaluationHelper::CodeEvaluationHelper(), CodeEvaluationHelper::initImpl() and
    CodeEvaluationHelper::~CodeEvaluationHelper() (lib/Function.cpp); see design/object-construction-cost.md
*/
class QoreDirectUserCall : public QoreStackLocation {
public:
    //! takes the call site and the pending call reference call
    QoreDirectUserCall(RuntimeConfig& rc, const qore_class_private* qc, const QoreFunction* func)
            : rc(rc), qc(qc), func(func), td(get_thread_data_for_native_calls()), loc(take_runtime_call_location(td)) {
        // Qore code must never be started on an async I/O thread answering a fast route (see
        // CodeEvaluationHelper::CodeEvaluationHelper())
        QORE_ASSERT_NOT_IN_FAST_ROUTE();
        rc_take_call_reference_call(rc, nullptr, &call_ref_foreign);
    }

    //! sets up the call of \a variant on \a self in \a pgm_ctx, the Program of the class; returns -1 with an exception
    //! raised if the call cannot be made
    int enter(QoreObject* self, const AbstractQoreFunctionVariant* variant, QoreProgram* pgm_ctx,
            ExceptionSink* xsink) {
        assert(&rc == &rc_get_tls_ref());
        assert(!self->getInstantiatedTypeInfo());
#ifdef DEBUG
        qore_dbg_runtime_chosen_variant = false;
#endif
        provenance.set(self);
        // the receiver's code is of another tenant than the trusted build that a tenant called (qore#6536)
        if (provenance.getContext() && qore_sandbox_check_isolation(td, xsink, "calling a method")) {
            return -1;
        }
#ifdef QORE_MANAGE_STACK
        if (check_stack(td, xsink)) {
            return -1;
        }
#endif
        // the pending caller options are taken by the call, as by any call
        {
            QoreCallerCode code;
            runtime_take_call_caller_parse_options(td, code);
        }
        // the Program context of the class (see CodeEvaluationHelper::initImpl()); the caller has checked that the
        // call enters no module's Program from another one
        QoreProgram* old_pgm = pgm_ctx ? qore_get_call_program_context() : nullptr;
        if (pgm_ctx) {
            if (old_pgm) {
                old_call_program_context = get_set_program_call_context(old_pgm);
                restore_call_program_context = true;
            }
            // as CodeEvaluationHelper::initImpl(): a Program that is not a module's keeps its own restrictions
            // (qore#8053)
            QoreProgram* caller_pgm = (old_pgm && old_pgm != pgm_ctx) ? old_pgm : ::getProgram();
            if (caller_pgm && caller_pgm != pgm_ctx) {
                assert(!qore_program_is_module_inline(pgm_ctx));
                resume_module_own_access = runtime_suspend_module_own_access_override();
            }
            // the receiver: a call of the constructor of a lent object from the code it was lent to is a call of the
            // object as a capability (qore#7052), as in CodeEvaluationHelper::initImpl()
            ptcch.set(xsink, pgm_ctx, true, self);
            if (*xsink) {
                return -1;
            }
            exec_pgm = pgm_ctx;
            QoreParseOptions pgm_po = qore_program_private::getParseOptions(*pgm_ctx);
            if (pgm_ctx != old_pgm || runtime_get_parse_options() != pgm_po) {
                old_rc_po = rc.getParseOptions();
                rc.setParseOptions(pgm_po);
                swap_runtime_parse_options(pgm_po, old_runtime_stmt, old_runtime_ctx_loc, old_runtime_po);
                restore_runtime_ctx = true;
            }
        }
        old_receiver_type_info = runtime_set_receiver_type_info(td, self->getClass()->getTypeInfo());
        restore_receiver_type_info = true;
        old_return_type_info = saveReturnTypeInfo(td, variant->getSignature()->getReturnTypeInfo());
        restore_return_type_info = true;
        old_rtflags = QoreRuntimeFlags::get(rc);
        QoreRuntimeFlags::set(rc, static_cast<q_rt_flags_t>(variant->getFlags()));
        restore_rtflags = true;
        // the frame shows the caller's Program for a call that entered the class's Program
        stack_loc = update_get_runtime_stack_location(this, stmt, pgm, pgm_ctx ? old_pgm : nullptr);
        restore_stack = true;
        // see CodeEvaluationHelper::initImpl() (qore#9172)
        if (call_ref_foreign) [[unlikely]] {
            old_foreign_call_ref_frame = qore_enter_foreign_call_reference_frame(this);
            restore_foreign_call_ref_frame = true;
        }
        return 0;
    }

    ~QoreDirectUserCall() {
        if (restore_foreign_call_ref_frame) [[unlikely]] {
            qore_leave_foreign_call_reference_frame(old_foreign_call_ref_frame);
        }
        if (restore_stack) {
            update_runtime_stack_location(stack_loc);
        }
        if (restore_runtime_ctx) {
            rc.setParseOptions(old_rc_po);
            update_runtime_statement_location(old_runtime_stmt, old_runtime_ctx_loc, old_runtime_po);
        }
        // see CodeEvaluationHelper::~CodeEvaluationHelper()
        if (resume_module_own_access) {
            runtime_resume_module_own_access_override();
        }
        if (restore_rtflags) {
            QoreRuntimeFlags::set(rc, old_rtflags);
        }
        if (restore_call_program_context) {
            set_program_call_context(old_call_program_context);
        }
        if (restore_receiver_type_info) {
            runtime_set_receiver_type_info(td, old_receiver_type_info);
        }
        if (restore_return_type_info) {
            saveReturnTypeInfo(td, old_return_type_info);
        }
    }

    QoreDirectUserCall(const QoreDirectUserCall&) = delete;
    QoreDirectUserCall& operator=(const QoreDirectUserCall&) = delete;

    //! returns the Program that the call runs in (CodeEvaluationHelper::getExecutionProgram())
    QoreProgram* getExecutionProgram() const {
        return exec_pgm;
    }

    virtual QoreProgram* getProgram() const override {
        return pgm;
    }

    virtual const AbstractStatement* getStatement() const override {
        return stmt;
    }

    virtual const std::string& getCallName() const override {
        return call_name.get(qc, func);
    }

    virtual qore_call_t getCallType() const override {
        return CT_USER;
    }

    virtual const QoreProgramLocation& getLocation() const override {
        return loc ? *loc : loc_builtin;
    }

private:
    RuntimeConfig& rc;
    const qore_class_private* qc;
    const QoreFunction* func;
    //! the current thread's data (get_thread_data_for_native_calls())
    void* td;
    const QoreProgramLocation* loc;
    // destroyed after the Program context (in reverse order), as the bases of CodeEvaluationHelper
    QoreSandboxProvenanceHelper provenance;
    ProgramThreadCountContextHelper ptcch;
    CodeEvaluationCallName call_name;
    QoreProgram* pgm = nullptr;
    QoreProgram* exec_pgm = nullptr;
    const AbstractStatement* stmt = nullptr;
    const QoreStackLocation* stack_loc = nullptr;
    QoreProgram* old_call_program_context = nullptr;
    const AbstractStatement* old_runtime_stmt = nullptr;
    const QoreProgramLocation* old_runtime_ctx_loc = nullptr;
    QoreParseOptions old_runtime_po;
    QoreParseOptions old_rc_po;
    const QoreTypeInfo* old_receiver_type_info = nullptr;
    const QoreTypeInfo* old_return_type_info = nullptr;
    q_rt_flags_t old_rtflags = 0;
    bool restore_stack = false;
    bool restore_runtime_ctx = false;
    bool restore_rtflags = false;
    bool restore_call_program_context = false;
    bool restore_receiver_type_info = false;
    bool restore_return_type_info = false;
    //! see CodeEvaluationHelper::resume_module_own_access
    bool resume_module_own_access = false;
    //! see CodeEvaluationHelper::call_ref_foreign (qore#9172)
    bool call_ref_foreign = false;
    bool restore_foreign_call_ref_frame = false;
    const QoreStackLocation* old_foreign_call_ref_frame = nullptr;
};

//! Calls a user constructor without a CodeEvaluationHelper (qore#7336)
/** @return true if the call was made (\a completed is set as evalConstructor() returns it), false if the variant or the
    call is not one that QoreDirectUserCall makes, and the caller makes the call through CodeEvaluationHelper; then
    nothing has been changed

    What the variant search and CodeEvaluationHelper check at run time for the call of a user constructor, and how the
    call here keeps it:
    - the object must not be deleted: one that is is called through CodeEvaluationHelper, which raises the error
    - the variant: the one resolved at parse time, or, for a call without arguments and without one (the implicit
      constructor call of a base class), the function's only variant with no inherited variants, if it is public (the
      access check of the variant search, which a private constructor of a base class could fail)
    - the variant's own checks: see UserConstructorVariant::getDirectUserConstructor(); a variant that declares a
      functional domain, which the call checks against the caller, is not called here
    - the arguments: values that need no evaluation, one for each parameter, none of them a hash or a list (which
      UserVariantBase::setupCall() filters), each accepted by its parameter's type without a filter, exactly as
      CodeEvaluationHelper::prepareDefaultArgsImpl() tests it (QoreTypeInfo::acceptsRuntimeValueWithoutFilter()), or
      an object that the filter of its parameter's type, run with the same function
      (QoreTypeInfo::acceptInputParam()) before anything else is done for the call, accepts as it is: CodeEvaluationHelper
      then converts nothing and evaluates no default argument, and no argument is in excess
    - a generic receiver (an object with an instantiated type): called through CodeEvaluationHelper
    - the Program context of the class (qore_get_method_pgm_context()): entered by QoreDirectUserCall as
      CodeEvaluationHelper enters it, except for a call that enters a module's Program from another Program (the module
      call's parse options override): called through CodeEvaluationHelper
    - the sandbox isolation of the object's creation context, the stack, the call frame, the runtime flags:
      QoreDirectUserCall; the background-entry check, the Program entry and the frame boundary of
      UserVariantExecHelper: UserConstructorVariant::evalDirectConstructor()
    - the body: UserVariantBase::evalIntern(), as in evalConstructorImpl() (tiers, debugger, gate, cancellation)
*/
static bool qore_eval_direct_user_constructor(const ConstructorMethodFunction* f,
        const AbstractQoreFunctionVariant* variant, const QoreClass& thisclass, QoreObject* self,
        const QoreListNode* args, bool tmp_args, BCList* bcl, BCEAList* bceal, RuntimeConfig& rc,
        ExceptionSink* xsink, bool& completed) {
    unsigned nargs = args ? args->size() : 0;
    // the variant is resolved at run time: the variant search checks its functional domains (see below)
    const bool runtime_resolved = !variant;
    if (!variant) {
        if (nargs || !f->hasSingleCallVariant()) {
            return false;
        }
        variant = f->first();
        if (CONMV_const(variant)->getAccess() != Public) {
            return false;
        }
    }
    const UserConstructorVariant* uv = CONMV_const(variant)->getDirectUserConstructor();
    if (!uv || !self->isValid() || self->getInstantiatedTypeInfo()) {
        return false;
    }
    const UserSignature* sig = uv->getUserSignature();
    // the arguments of a named call bound at parse time are placed by CodeEvaluationHelper
    if (nargs != sig->numParams() || (args && qore_list_private::get(*args)->hasCallArgEvalMap())) {
        return false;
    }
    for (unsigned i = 0; i < nargs; ++i) {
        QoreValue n = args->retrieveEntry(i);
        if (n.needsEval()) {
            return false;
        }
        qore_type_t t = n.getType();
        if (t == NT_HASH || t == NT_LIST) {
            return false;
        }
        const QoreTypeInfo* pti = sig->getParamTypeInfo(i);
        if (!QoreTypeInfo::hasType(pti) || pti->acceptsRuntimeValueWithoutFilter(n)) {
            continue;
        }
        // an object is checked against a class type by the type's filter, which CodeEvaluationHelper runs for it
        // (prepareDefaultArgsImpl()): it is run here with the same function on a reference of the value, in a sink of
        // its own, before anything else is done for the call; an object that it refuses or replaces takes the general
        // path, which runs it again, raises its error and resolves the variant again; one that it accepts as it is
        // needs nothing more.  The filter of a class type depends on the value and the type only: the general path
        // runs it with the same class context, and before the code context of the call is set
        if (t != NT_OBJECT) {
            return false;
        }
        ExceptionSink filter_xsink;
        QoreValue v = n.refSelf();
        QoreTypeInfo::acceptInputParam(pti, i, sig->getName(i), v, &filter_xsink);
        bool same = !filter_xsink && v.getType() == NT_OBJECT && v.get<const QoreObject>() == n.get<const QoreObject>();
        v.discard(&filter_xsink);
        if (!same || filter_xsink) {
            filter_xsink.clear();
            return false;
        }
    }
    QoreSourceProgramHolder spgm_holder(xsink);
    QoreProgram* mpgm = qore_get_method_pgm_context(thisclass, spgm_holder);
    if (!*xsink && mpgm) {
        // a call that enters a module's Program from another Program sets the module call's parse options override
        // (CodeEvaluationHelper::initImpl()), which is not made here
        QoreProgram* old_pgm = qore_get_call_program_context();
        QoreProgram* caller_pgm = (old_pgm && old_pgm != mpgm) ? old_pgm : ::getProgram();
        if (caller_pgm && caller_pgm != mpgm && qore_program_is_module_inline(mpgm)) {
            return false;
        }
    }
    // a variant resolved at run time is checked against the functional domains that the runtime parse options of the
    // variant search allow, as runtimeFindVariantImpl() checks it: keep these checks in sync.  The search runs after
    // CodeEvaluationHelper::initImpl() has set the parse options of the class's Program, if it has one; the functionality
    // of a user variant includes the domain of its class, which it inherits from a builtin parent class, and a domain
    // that the variant declares, which getDirectUserConstructor() excludes.  A variant that the domains refuse takes
    // the general path, which raises the error
    if (runtime_resolved && !*xsink && qore_get_variant_denied_domains(variant, mpgm
            ? qore_program_private::getParseOptions(*mpgm) : runtime_get_parse_options())) {
        return false;
    }
    QoreDirectUserCall call(rc, qore_class_private::get(thisclass), f);
    // the Program of the class is being deleted (qore_get_method_pgm_context() raised the error)
    if (*xsink || call.enter(self, variant, mpgm, xsink)) {
        completed = false;
        return true;
    }
    // a temporary list with one reference gives its values to the parameters (see CodeEvaluationHelper)
    completed = uv->evalDirectConstructor(thisclass, self, const_cast<QoreListNode*>(args), tmp_args && args, bcl,
        bceal, rc, call.getExecutionProgram(), xsink);
    return true;
}

//! Calls a builtin constructor without arguments without a CodeEvaluationHelper (qore#7336)
/** @return true if the call was made (\a completed is set as evalConstructor() returns it), false if the variant or the
    call is not one that QoreDirectBuiltinCall makes, and the caller makes the call through CodeEvaluationHelper; then
    nothing has been changed

    What the variant search (QoreFunction::runtimeFindVariantImpl()) and CodeEvaluationHelper check at run time for
    the call of a builtin constructor without arguments, and how the call here keeps it:
    - the object must not be deleted (CodeEvaluationHelper::CodeEvaluationHelper()): one that is is called through
      CodeEvaluationHelper, which raises the error
    - the variant: a function with one variant only and no inherited variants, and the variant resolved at parse time,
      if any, is that one; the search could select no other
    - the parameters, the flags that the search tests (QCF_NOOP, QCF_RUNTIME_NOOP), the uncontrolled API domain
      (check_sandbox_uncontrolled_api()), the type parameters and the access of the variant: see
      BuiltinConstructorValueVariant::getDirectBuiltinConstructor(); a variant without parameters has no argument
      to convert or to default (CodeEvaluationHelper::prepareCallArgumentsImpl(), processDefaultArgs())
    - the functional domains of a variant resolved at run time (runtimeFindVariantImpl()): checked here with the same
      function and the same runtime parse options; a variant that they refuse is called through CodeEvaluationHelper,
      which raises the error (keep this in sync with runtimeFindVariantImpl() in lib/Function.cpp)
    - a generic receiver (an object with an instantiated type): called through CodeEvaluationHelper
    - the Program context of the class (qore_get_method_pgm_context()): a class with one is called through
      CodeEvaluationHelper
    - the sandbox isolation of the object's creation context, the stack, and the call frame: QoreDirectBuiltinCall
*/
static bool qore_eval_direct_builtin_constructor(const ConstructorMethodFunction* f,
        const AbstractQoreFunctionVariant* variant, const QoreClass& thisclass, QoreObject* self, BCList* bcl,
        BCEAList* bceal, RuntimeConfig& rc, ExceptionSink* xsink, bool& completed) {
    if (!f->hasSingleCallVariant()) {
        return false;
    }
    const AbstractQoreFunctionVariant* v = f->first();
    if (variant && variant != v) {
        return false;
    }
    const BuiltinConstructorValueVariant* bv = CONMV_const(v)->getDirectBuiltinConstructor();
    if (!bv || !self->isValid() || self->getInstantiatedTypeInfo()) {
        return false;
    }
    // a variant resolved at run time is checked against the functional domains that the runtime parse options allow,
    // as runtimeFindVariantImpl() checks it: keep these checks in sync
    if (!variant && qore_get_variant_denied_domains(v, runtime_get_parse_options())) {
        return false;
    }
    QoreSourceProgramHolder spgm_holder(xsink);
    if (qore_get_method_pgm_context(thisclass, spgm_holder)) {
        return false;
    }
    QoreDirectBuiltinCall call(rc, qore_class_private::get(thisclass), f, false);
    // the Program of the class is being deleted (qore_get_method_pgm_context() raised the error)
    if (*xsink || call.enter(self, v, xsink)) {
        completed = false;
        return true;
    }
    completed = bv->evalDirectConstructor(thisclass, self, bcl, bceal, rc, xsink);
    return true;
}
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE bool ConstructorMethodFunction::evalConstructorImpl(LexicalSemanticPolicy policy, const AbstractQoreFunctionVariant* variant,
        const QoreClass& thisclass, QoreObject* self, const QoreListNode* args, BCList* bcl, BCEAList* bceal,
        RuntimeConfig& rc, ExceptionSink* xsink, bool tmp_args) const {
    // setup call, save runtime position, and evaluate arguments; a temporary list gives its values to the call (see
    // QoreListNodeEvalOptionalRefHolder::evalIntern()), so that converting an argument needs no copy of the list,
    // which referenced every argument again
    assert(!tmp_args || !args || args->reference_count() == 1);
    // a builtin constructor called without arguments is called without a CodeEvaluationHelper (qore#7336)
    if constexpr (!Lexical) {
        bool completed;
        if (!qore_direct_object_calls_disabled()
                && ((!args && qore_eval_direct_builtin_constructor(this, variant, thisclass, self, bcl, bceal, rc,
                        xsink, completed))
                    || qore_eval_direct_user_constructor(this, variant, thisclass, self, args, tmp_args, bcl, bceal,
                        rc, xsink, completed))) {
            return completed;
        }
    }
    QoreSourceProgramHolder spgm_holder(xsink);
    QoreProgram* mpgm = qore_get_method_pgm_context(thisclass, spgm_holder);
    CodeEvaluationHelper ceh = tmp_args
        ? CodeEvaluationHelper(std::bool_constant<Lexical>{}, policy, xsink, rc, this, variant, "constructor", const_cast<QoreListNode*>(args), self,
            qore_class_private::get(thisclass), CT_UNUSED, false, nullptr, mpgm)
        : CodeEvaluationHelper(std::bool_constant<Lexical>{}, policy, xsink, rc, this, variant, "constructor", args, self,
            qore_class_private::get(thisclass), CT_UNUSED, false, nullptr, mpgm);
    if (*xsink) {
        printd(5, "ConstructorMethodFunction::evalConstructor() %s variant=%p args=%p nargs=%d EXCEPTION in CEH\n",
            thisclass.getName(), static_cast<const void*>(variant), static_cast<const void*>(args),
            args ? static_cast<int>(args->size()) : 0);
        return false;
    }

    if constexpr (Lexical) return CONMV_const(variant)->evalLexicalConstructor(thisclass, self, ceh, bcl, bceal, xsink);
    else return CONMV_const(variant)->evalConstructor(thisclass, self, ceh, bcl, bceal, xsink);
}

bool ConstructorMethodFunction::evalConstructor(
        const AbstractQoreFunctionVariant* variant,
        const QoreClass& thisclass, QoreObject* self, const QoreListNode* args, BCList* bcl, BCEAList* bceal,
        RuntimeConfig& rc, ExceptionSink* xsink, bool tmp_args) const {
    return evalConstructorImpl<false>({}, variant, thisclass, self, args, bcl, bceal, rc, xsink, tmp_args);
}

bool ConstructorMethodFunction::evalConstructor(
        LexicalSemanticPolicy policy, const AbstractQoreFunctionVariant* variant,
        const QoreClass& thisclass, QoreObject* self, const QoreListNode* args, BCList* bcl, BCEAList* bceal,
        RuntimeConfig& rc, ExceptionSink* xsink, bool tmp_args) const {
    return evalConstructorImpl<true>(policy, variant, thisclass, self, args, bcl, bceal, rc, xsink, tmp_args);
}

void CopyMethodFunction::evalCopy(const QoreClass& thisclass, QoreObject* self, QoreObject* old, BCList* scl,
        RuntimeConfig& rc, ExceptionSink* xsink) const {
    evalCopyImpl<false>({}, thisclass, self, old, scl, rc, xsink);
}

void CopyMethodFunction::evalCopy(LexicalSemanticPolicy policy, const QoreClass& thisclass, QoreObject* self,
        QoreObject* old, BCList* scl, RuntimeConfig& rc, ExceptionSink* xsink) const {
    evalCopyImpl<true>(policy, thisclass, self, old, scl, rc, xsink);
}

template <bool Lexical>
void CopyMethodFunction::evalCopyImpl(LexicalSemanticPolicy policy, const QoreClass& thisclass, QoreObject* self,
        QoreObject* old, BCList* scl, RuntimeConfig& rc, ExceptionSink* xsink) const {
    assert(vlist.singular());

    const AbstractQoreFunctionVariant* variant = first();
    qore_call_t ct = variant->getCallType();

    // setup call, save runtime position
    QoreSourceProgramHolder spgm_holder(xsink);
    CodeEvaluationHelper ceh(std::bool_constant<Lexical>{}, policy, xsink, rc, this, variant, "copy", (QoreListNode*)nullptr, self,
        qore_class_private::get(thisclass), ct, true, nullptr, qore_get_method_pgm_context(thisclass, spgm_holder));
    if (*xsink) return;

    if constexpr (Lexical) COPYMV_const(variant)->evalLexicalCopy(policy, thisclass, self, old, ceh, scl, xsink);
    else COPYMV_const(variant)->evalCopy(thisclass, self, old, ceh, scl, xsink);
}

void DestructorMethodFunction::evalDestructor(const QoreClass& thisclass, QoreObject* self, RuntimeConfig& rc,
        ExceptionSink* xsink) const {
    assert(vlist.singular());

    const AbstractQoreFunctionVariant* variant = first();
    qore_call_t ct = variant->getCallType();

    // setup call, save runtime position
    //printd(5, "DestructorMethodFunction::evalDestructor() %s::%s() o: %p, v: %d, ct: %d\n", getClassName(),
    //  getName(), self, self->isValid(),ct);
    QoreSourceProgramHolder spgm_holder(xsink);
    QoreProgram* pgm_ctx = qore_get_method_pgm_context(thisclass, spgm_holder);
    // a native destructor runs without the context of a Program that refuses runtime entry while code is parsed in it
    // (qore#6752); declared after the holder, so that the thread leaves the Program before the holder releases it
    // (a builtin variant is native code; a user variant, also of AOT-compiled code, has the call type CT_USER)
    QoreNativeDestructorProgramEntry native_entry;
    if (pgm_ctx && ct == CT_BUILTIN && native_entry.runWithoutContext(pgm_ctx, xsink)) {
        pgm_ctx = nullptr;
    }
    // a builtin destructor of a class without a Program context is called without a CodeEvaluationHelper
    // (qore#7336): QoreDirectBuiltinCall makes what CodeEvaluationHelper makes for it.  The variant is the class's
    // only one, so there is no variant search, and it has no parameters; the uncontrolled API domain (which
    // check_sandbox_uncontrolled_api() exempts for a destructor after a test of the sandbox), a deleted object (which
    // CodeEvaluationHelper refuses), a generic receiver, and a variant flagged QCF_NO_DOMAIN_THROW (which a debug
    // build's CodeEvaluationHelper verifies) are left to CodeEvaluationHelper
    if (!pgm_ctx && ct == CT_BUILTIN && !(variant->getFunctionality() & QDOM_UNCONTROLLED_API)
            && !(variant->getFlags() & QCF_NO_DOMAIN_THROW) && self->isValid() && !self->getInstantiatedTypeInfo()
            && !qore_direct_object_calls_disabled()) {
        // a destructor is called by no call expression: the call site is hidden (see below)
        QoreDirectBuiltinCall call(rc, qore_class_private::get(thisclass), this, true);
        // the Program of the class is being deleted (qore_get_method_pgm_context() raised the error)
        if (*xsink || call.enter(self, variant, xsink)) {
            return;
        }
        DESMV_const(variant)->evalDestructor(thisclass, self, rc, xsink);
        return;
    }
    // a destructor is called by no call expression: its frame is located where the code that runs it is, and it can
    // run between a call site and the frame that takes it, as when a temporary value is released
    CodeEvaluationHelper ceh(xsink, rc, this, variant, "destructor", (QoreListNode*)nullptr, self,
        qore_class_private::get(thisclass), ct, false, nullptr, pgm_ctx, nullptr, nullptr, 0, true);
    if (*xsink) return;

    DESMV_const(variant)->evalDestructor(thisclass, self, rc, xsink);
}

// if the variant was identified at parse time, then variant will not be NULL, otherwise if NULL then it is identified at run time
template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreValue NormalMethodFunction::evalMethodImpl(LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, QoreObject* self, const QoreListNode* args,
        const qore_class_private* cctx, QoreProgram* pgm_ctx,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation) const {
    //QORE_TRACE("NormalMethodFunction::evalMethod()");
    const char* cname = getClassName();
    const char* mname = getName();
    //printd(5, "NormalMethodFunction::evalMethod() %s::%s() v: %d\n", cname, mname, self->isValid());
    const qore_class_private* method_qc = qore_class_private::get(*qc);
    QoreSourceProgramHolder spgm_holder(xsink);
    CodeEvaluationHelper ceh(std::bool_constant<Lexical>{}, policy, xsink, rc, this, variant, mname, args, self, method_qc, CT_UNUSED, false, cctx,
        qore_get_method_pgm_context(*qc, spgm_holder, pgm_ctx), nullptr, explicit_type_param_instantiation);
    if (*xsink)
        return QoreValue();

    const MethodVariant* mv = METHV_const(variant);
    if (mv->isAbstract()) {
        xsink->raiseException("ABSTRACT-VARIANT-ERROR", "cannot call abstract variant %s::%s(%s) directly", cname,
            mname, mv->getSignature()->getSignatureText());
        return QoreValue();
    }
    //printd(5, "NormalMethodFunction::evalMethod() %s::%s(%s) (self: %s, v: %s) variant: %p, mv: %p priv: %d "
    //  "access: %d (%p %s)\n", getClassName(), mname, mv->getSignature()->getSignatureText(),
    //  self->getClass()->getName(), variant->getClass()->getName(), variant, mv, mv->isPrivate(),
    //  qore_class_private::runtimeCheckPrivateClassAccess(*mv->getClass()), runtime_get_class(),
    //  runtime_get_class() ? runtime_get_class()->name.c_str() : "n/a");
    // the sandboxed rule of non-public method calls (qore#7102), for every kind of variant
    if (qore_sandboxed_code_active() && qore_check_method_variant_call(self, mv, mname, xsink)) {
        return QoreValue();
    }

    if constexpr (Lexical) return mv->evalLexicalMethod(self, ceh, xsink);
    else return mv->evalMethod(self, ceh, xsink);
}

QoreValue NormalMethodFunction::evalMethodGivenArgs(ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, QoreObject* self, QoreListNode* args,
        const qore_class_private* cctx, QoreProgram* pgm_ctx) const {
    // as evalMethod(), with the temporary argument list, whose values the parameters take over
    const char* cname = getClassName();
    const char* mname = getName();
    const qore_class_private* method_qc = qore_class_private::get(*qc);
    QoreSourceProgramHolder spgm_holder(xsink);
    CodeEvaluationHelper ceh(xsink, rc, this, variant, mname, args, self, method_qc, CT_UNUSED, false, cctx,
        qore_get_method_pgm_context(*qc, spgm_holder, pgm_ctx));
    if (*xsink)
        return QoreValue();

    const MethodVariant* mv = METHV_const(variant);
    if (mv->isAbstract()) {
        xsink->raiseException("ABSTRACT-VARIANT-ERROR", "cannot call abstract variant %s::%s(%s) directly", cname,
            mname, mv->getSignature()->getSignatureText());
        return QoreValue();
    }
    // the sandboxed rule of non-public method calls (qore#7102), for every kind of variant
    if (qore_sandboxed_code_active() && qore_check_method_variant_call(self, mv, mname, xsink)) {
        return QoreValue();
    }
    return mv->evalMethod(self, ceh, xsink);
}

//! checks the object that a static method is called through (o.s()) after the arguments of the call, which can
//! have deleted it: the error of a method call, which names the class of the variant (qore_object_private::startCall();
//! issue #6056)
/** @return -1 if the error was raised, 0 if not
*/
static QORE_INTERN_NOINLINE int qore_check_static_call_receiver(QoreObject* self, const AbstractQoreFunctionVariant* variant,
        const char* mname, ExceptionSink* xsink) {
    if (self->isValid()) {
        return 0;
    }
    qore_object_private::get(*self)->raiseDeletedCall(qore_class_private::get(*METHV_const(variant)->getClass()),
        mname, xsink);
    return -1;
}

// raises the exception for a call of an abstract variant
/** Outlined from NormalMethodFunction::evalMethodTmpArgs(), whose frame is on the stack at every level of a recursion
    of a method (issue #5852)
*/
static QORE_INTERN_NOINLINE void raise_abstract_variant_call(ExceptionSink* xsink, const NormalMethodFunction* f,
        const MethodVariant* mv) {
    xsink->raiseException("ABSTRACT-VARIANT-ERROR", "cannot call abstract variant %s::%s(%s) directly",
        f->getClassName(), f->getName(), mv->getSignature()->getSignatureText());
}

// raises the error of a static method called through an object that its arguments deleted, as
// qore_method_private::evalStaticOnObject() raises it (issue #6056)
static QORE_INTERN_NOINLINE void qore_raise_deleted_static_call_after_args(QoreObject* self, const QoreMethod& m,
        const AbstractQoreFunctionVariant* variant, QoreListNode* args, const qore_class_private* cctx,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, const name_vec_t* arg_names,
        ExceptionSink* xsink) {
    const StaticMethodFunction* f = SMETHF(qore_method_private::get(m)->getFunction());
    const QoreClass* qc = f->getClass();
    RuntimeConfig& rc = rc_get_current_ref();
    QoreSourceProgramHolder spgm_holder(xsink);
    // as StaticMethodFunction::evalMethodTmpArgs() or, for a named call, StaticMethodFunction::evalMethodTmpArgsNamed(),
    // which the call runs: the variant is resolved with the arguments, raising the error of the resolution, with the
    // object as the receiver of the call
    if (arg_names) {
        variant = nullptr;
        CodeEvaluationHelper ceh(xsink, rc, f, variant, f->getName(), args, nullptr, qore_class_private::get(*qc),
            cctx, qore_get_method_pgm_context(*qc, spgm_holder), qore_get_object_receiver_type_info(self),
            explicit_type_param_instantiation, false, *arg_names, {});
        if (*xsink) {
            return;
        }
    } else {
        CodeEvaluationHelper ceh(xsink, rc, f, variant, f->getName(), args, nullptr, qore_class_private::get(*qc),
            CT_UNUSED, false, cctx, qore_get_method_pgm_context(*qc, spgm_holder),
            qore_get_object_receiver_type_info(self), explicit_type_param_instantiation);
        if (*xsink) {
            return;
        }
    }
    qore_object_private::get(*self)->raiseDeletedCall(qore_class_private::get(*METHV_const(variant)->getClass()),
        f->getName(), xsink);
}

void qore_raise_deleted_method_call_after_args(QoreObject* self, const QoreMethod& m,
        const AbstractQoreFunctionVariant* variant, QoreListNode* args, const qore_class_private* cctx,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, const name_vec_t* arg_names,
        ExceptionSink* xsink) {
    if (qore_method_private::get(m)->static_flag) {
        qore_raise_deleted_static_call_after_args(self, m, variant, args, cctx, explicit_type_param_instantiation,
            arg_names, xsink);
        return;
    }
    const NormalMethodFunction* f = NMETHF(qore_method_private::get(m)->getFunction());
    RuntimeConfig& rc = rc_get_current_ref();
    QoreSourceProgramHolder spgm_holder(xsink);
    {
        // as NormalMethodFunction::evalMethodTmpArgs(), which the call runs: the variant is resolved with the
        // arguments, raising the error of the resolution as the AST interpreter does before it enters the method's
        // code
        CodeEvaluationHelper ceh(CodeEvaluationHelper::DeletedByArgs(), xsink, rc, f, variant, f->getName(),
            args, self, qore_class_private::get(*f->getClass()), cctx,
            qore_get_method_pgm_context(*f->getClass(), spgm_holder), explicit_type_param_instantiation,
            arg_names);
        if (*xsink) {
            return;
        }
    }
    const MethodVariant* mv = METHV_const(variant);
    if (mv->isAbstract()) {
        raise_abstract_variant_call(xsink, f, mv);
        return;
    }
    // the error of the method's code, which names the class of the variant (CodeContextHelper)
    qore_object_private::get(*self)->raiseDeletedCall(qore_class_private::get(*mv->getClass()), f->getName(), xsink);
}

void qore_raise_deleted_missing_method_call_after_args(QoreObject* self, const char* name,
        const qore_class_private* class_ctx, ExceptionSink* xsink) {
    assert(!self->isValid());
    // the target that qore_eval_missing_method() chooses: a member holding a call reference, then a pseudo-method,
    // then methodGate()
    const qore_class_private* qcp = qore_class_private::get(*self->getClass());
    bool gate = qcp->methodGate && !qore_method_ops(qcp->methodGate).inMethod(self);
    if (gate) {
        // the class context that a read of the member would use (runtimeGetCallableMemberInfo() clears it if it
        // cannot access the private members of the object's class)
        const qore_class_private* member_ctx = class_ctx;
        QoreClass* pseudo_qc = nullptr;
        if (pseudo_classes_find_method(NT_OBJECT, name, pseudo_qc)) {
            gate = false;
        } else if (const QoreMemberInfo* mi = qcp->runtimeGetCallableMemberInfo(name, member_ctx)) {
            // the value of the member is gone with the object: a member that can hold a call reference is taken to
            // be the target, if the call can read it: qore_eval_missing_method() uses only a member accessible from
            // the call's class context, as a read of the member (runtimeGetCallableMemberInfo(), issue #6487), and
            // reads an internal member only from a class context with access to it (issue #6056)
            const QoreTypeInfo* mti = mi->getTypeInfo();
            if ((mi->access != Internal || mi->getClassContext(member_ctx))
                    && (!QoreTypeInfo::hasType(mti) || QoreTypeInfo::parseAcceptsReturns(mti, NT_RUNTIME_CLOSURE)
                        || QoreTypeInfo::parseAcceptsReturns(mti, NT_FUNCREF))) {
                gate = false;
            }
        }
    }
    if (gate) {
        // the error of the call of methodGate(), which its arguments, evaluated before it, deleted: raised when the
        // call starts, before its variant is resolved (CodeEvaluationHelper), naming the class of methodGate()
        qore_raise_deleted_object_for(xsink, self, "cannot call %s::%s() on an object that has already been deleted",
            qcp->methodGate->getClass()->getName(), qcp->methodGate->getName());
        return;
    }
    qore_raise_deleted_object_for(xsink, self, "cannot call %s::%s() on an object that has already been deleted",
        self->getClassName(), name);
}


QoreValue NormalMethodFunction::evalMethod(
        ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, QoreObject* self, const QoreListNode* args,
        const qore_class_private* cctx, QoreProgram* pgm_ctx,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation) const {
    return evalMethodImpl<false>({}, xsink, rc, variant, self, args, cctx, pgm_ctx, explicit_type_param_instantiation);
}

QoreValue NormalMethodFunction::evalMethod(
        LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, QoreObject* self, const QoreListNode* args,
        const qore_class_private* cctx, QoreProgram* pgm_ctx,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation) const {
    return evalMethodImpl<true>(policy, xsink, rc, variant, self, args, cctx, pgm_ctx, explicit_type_param_instantiation);
}

// if the variant was identified at parse time, then variant will not be NULL, otherwise if NULL then it is identified
// at run time
template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreValue NormalMethodFunction::evalMethodTmpArgsImpl(LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, QoreObject* self, QoreListNode* args,
        const qore_class_private* cctx, const QoreTypeParamInstantiation* explicit_type_param_instantiation,
        const AbstractQoreFunctionVariant** resolved_variant) const {
    //QORE_TRACE("NormalMethodFunction::evalMethodTmpArgs()");
    const char* mname = getName();
    //printd(5, "NormalMethodFunction::evalMethod() %s::%s() v: %d\n", cname, mname, self->isValid());

    const qore_class_private* method_qc = qore_class_private::get(*qc);
    QoreSourceProgramHolder spgm_holder(xsink);
    CodeEvaluationHelper ceh(std::bool_constant<Lexical>{}, policy, xsink, rc, this, variant, mname, args, self, method_qc, CT_UNUSED, false, cctx,
        qore_get_method_pgm_context(*qc, spgm_holder), nullptr, explicit_type_param_instantiation);
    if (*xsink)
        return QoreValue();

    // the variant is reported only if it can be reused for another call with arguments of the same types
    if (resolved_variant) {
        *resolved_variant = ceh.isVariantContentDependent() ? nullptr : variant;
    }
    const MethodVariant* mv = METHV_const(variant);
    if (mv->isAbstract()) {
        raise_abstract_variant_call(xsink, this, mv);
        return QoreValue();
    }
    //printd(5, "NormalMethodFunction::evalMethod() %s::%s(%s) (self: %s) variant: %p, mv: %p priv: %d access: %d "
    //  "(%p %s)\n",getClassName(), mname, mv->getSignature()->getSignatureText(), self->getClass()->getName(),
    //  variant, mv, mv->isPrivate(), qore_class_private::runtimeCheckPrivateClassAccess(*mv->getClass()),
    //  runtime_get_class(), runtime_get_class() ? runtime_get_class()->name.c_str() : "n/a");
    // the sandboxed rule of non-public method calls (qore#7102), for every kind of variant
    if (qore_sandboxed_code_active() && qore_check_method_variant_call(self, mv, mname, xsink)) {
        return QoreValue();
    }

    if constexpr (Lexical) return mv->evalLexicalMethod(self, ceh, xsink);
    else return mv->evalMethod(self, ceh, xsink);
}

QoreValue NormalMethodFunction::evalMethodTmpArgs(
        ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, QoreObject* self, QoreListNode* args,
        const qore_class_private* cctx, const QoreTypeParamInstantiation* explicit_type_param_instantiation,
        const AbstractQoreFunctionVariant** resolved_variant) const {
    return evalMethodTmpArgsImpl<false>({}, xsink, rc, variant, self, args, cctx, explicit_type_param_instantiation, resolved_variant);
}

QoreValue NormalMethodFunction::evalMethodTmpArgs(
        LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, QoreObject* self, QoreListNode* args,
        const qore_class_private* cctx, const QoreTypeParamInstantiation* explicit_type_param_instantiation,
        const AbstractQoreFunctionVariant** resolved_variant) const {
    return evalMethodTmpArgsImpl<true>(policy, xsink, rc, variant, self, args, cctx, explicit_type_param_instantiation, resolved_variant);
}

// if the variant was identified at parse time, then variant will not be NULL, otherwise if NULL then it is identified
// at run time
template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreValue NormalMethodFunction::evalPseudoMethodImpl(LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, const QoreValue n, const QoreListNode* args,
        const qore_class_private* cctx) const {
    //QORE_TRACE("NormalMethodFunction::evalPseudoMethod()");
    const char* mname = getName();
    //printd(5, "NormalMethodFunction::evalPseudoMethod() '%s' cctx: '%s'\n", mname,
    //    cctx ? cctx->name.c_str() : "n/a");
    const qore_class_private* method_qc = qc ? qore_class_private::get(*qc) : nullptr;
    QoreSourceProgramHolder spgm_holder(xsink);
    CodeEvaluationHelper ceh(std::bool_constant<Lexical>{}, policy, xsink, rc, this, variant, mname, args, nullptr, method_qc,
        CT_UNUSED, false, cctx, qc ? qore_get_method_pgm_context(*qc, spgm_holder) : nullptr);
    if (*xsink)
        return QoreValue();

    return METHV_const(variant)->evalPseudoMethod(n, ceh, xsink);
}

QoreValue NormalMethodFunction::evalPseudoMethod(
        ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, const QoreValue n, const QoreListNode* args,
        const qore_class_private* cctx) const {
    return evalPseudoMethodImpl<false>({}, xsink, rc, variant, n, args, cctx);
}

QoreValue NormalMethodFunction::evalPseudoMethod(
        LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, const QoreValue n, const QoreListNode* args,
        const qore_class_private* cctx) const {
    return evalPseudoMethodImpl<true>(policy, xsink, rc, variant, n, args, cctx);
}

// if the variant was identified at parse time, then variant will not be NULL, otherwise if NULL then it is identified
// at run time
template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreValue StaticMethodFunction::evalMethodImpl(LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, const QoreListNode* args, const qore_class_private* cctx,
        QoreProgram* pgm_ctx, const QoreTypeInfo* receiver_type_info,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, QoreObject* check_self) const {
    const char* mname = getName();
    QoreSourceProgramHolder spgm_holder(xsink);
    CodeEvaluationHelper ceh(std::bool_constant<Lexical>{}, policy, xsink, rc, this, variant, mname, args, nullptr, qore_class_private::get(*qc),
        CT_UNUSED, false, cctx, qore_get_method_pgm_context(*qc, spgm_holder, pgm_ctx), receiver_type_info,
        explicit_type_param_instantiation);
    if (*xsink) {
        return QoreValue();
    }
    // a call through an object whose arguments deleted it (issue #6056)
    if (check_self && qore_check_static_call_receiver(check_self, variant, mname, xsink)) {
        return QoreValue();
    }
    // issue #4964: set class ctx; a call that gives none (a variant resolved at run time) keeps the caller's, as
    // CodeEvaluationHelper does, so that a builtin static method sees its caller's class context (qore#7146)
    ObjectSubstitutionHelper osh(nullptr, qore_given_class_ctx(cctx), !cctx);
    if constexpr (Lexical) return METHV_const(variant)->evalLexicalMethod(nullptr, ceh, xsink);
    else return METHV_const(variant)->evalMethod(nullptr, ceh, xsink);
}

QoreValue StaticMethodFunction::evalMethod(
        ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, const QoreListNode* args, const qore_class_private* cctx,
        QoreProgram* pgm_ctx, const QoreTypeInfo* receiver_type_info,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, QoreObject* check_self) const {
    return evalMethodImpl<false>({}, xsink, rc, variant, args, cctx, pgm_ctx, receiver_type_info, explicit_type_param_instantiation,
        check_self);
}

QoreValue StaticMethodFunction::evalMethod(
        LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, const QoreListNode* args, const qore_class_private* cctx,
        QoreProgram* pgm_ctx, const QoreTypeInfo* receiver_type_info,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, QoreObject* check_self) const {
    return evalMethodImpl<true>(policy, xsink, rc, variant, args, cctx, pgm_ctx, receiver_type_info, explicit_type_param_instantiation,
        check_self);
}

QoreValue StaticMethodFunction::evalMethodGivenArgs(ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, QoreListNode* args, const qore_class_private* cctx,
        QoreProgram* pgm_ctx, const QoreTypeInfo* receiver_type_info) const {
    // as evalMethod(), with the temporary argument list, whose values the parameters take over
    const char* mname = getName();
    QoreSourceProgramHolder spgm_holder(xsink);
    CodeEvaluationHelper ceh(xsink, rc, this, variant, mname, args, nullptr, qore_class_private::get(*qc),
        CT_UNUSED, false, cctx, qore_get_method_pgm_context(*qc, spgm_holder, pgm_ctx), receiver_type_info);
    if (*xsink) {
        return QoreValue();
    }
    // issue #4964: set class ctx; a call that gives none (a variant resolved at run time) keeps the caller's, as
    // CodeEvaluationHelper does, so that a builtin static method sees its caller's class context (qore#7146)
    ObjectSubstitutionHelper osh(nullptr, qore_given_class_ctx(cctx), !cctx);
    return METHV_const(variant)->evalMethod(nullptr, ceh, xsink);
}

// if the variant was identified at parse time, then variant will not be NULL, otherwise if NULL then it is identified
// at run time
template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreValue StaticMethodFunction::evalMethodTmpArgsImpl(LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, QoreListNode* args, const qore_class_private* cctx,
        const QoreTypeInfo* receiver_type_info,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation,
        const AbstractQoreFunctionVariant** resolved_variant) const {
    const char* mname = getName();
    QoreSourceProgramHolder spgm_holder(xsink);
    CodeEvaluationHelper ceh(std::bool_constant<Lexical>{}, policy, xsink, rc, this, variant, mname, args, nullptr, qore_class_private::get(*qc),
        CT_UNUSED, false, cctx, qore_get_method_pgm_context(*qc, spgm_holder), receiver_type_info,
        explicit_type_param_instantiation);
    if (*xsink)
        return QoreValue();

    // the variant is reported only if it can be reused for another call with arguments of the same types
    if (resolved_variant) {
        *resolved_variant = ceh.isVariantContentDependent() ? nullptr : variant;
    }
    if constexpr (Lexical) return METHV_const(variant)->evalLexicalMethod(nullptr, ceh, xsink);
    else return METHV_const(variant)->evalMethod(nullptr, ceh, xsink);
}

QoreValue StaticMethodFunction::evalMethodTmpArgs(
        ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, QoreListNode* args, const qore_class_private* cctx,
        const QoreTypeInfo* receiver_type_info,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation,
        const AbstractQoreFunctionVariant** resolved_variant) const {
    return evalMethodTmpArgsImpl<false>({}, xsink, rc, variant, args, cctx, receiver_type_info, explicit_type_param_instantiation, resolved_variant);
}

QoreValue StaticMethodFunction::evalMethodTmpArgs(
        LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, QoreListNode* args, const qore_class_private* cctx,
        const QoreTypeInfo* receiver_type_info,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation,
        const AbstractQoreFunctionVariant** resolved_variant) const {
    return evalMethodTmpArgsImpl<true>(policy, xsink, rc, variant, args, cctx, receiver_type_info, explicit_type_param_instantiation, resolved_variant);
}

// a named call of a normal method resolved at run time by parameter name; "args" are evaluated by the call (const)
// or temporary values that the caller keeps; see NormalMethodFunction::evalMethod()
template <typename ArgList>
static QoreValue eval_normal_method_named(const NormalMethodFunction& f, ExceptionSink* xsink, RuntimeConfig& rc,
        QoreObject* self, ArgList args, const qore_class_private* cctx, QoreProgram* pgm_ctx,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, const name_vec_t& arg_names,
        LexicalSemanticPolicy policy) {
    const QoreClass* qc = f.getClass();
    const char* mname = f.getName();
    const AbstractQoreFunctionVariant* variant = nullptr;
    QoreSourceProgramHolder spgm_holder(xsink);
    CodeEvaluationHelper ceh(xsink, rc, &f, variant, mname, args, self, qore_class_private::get(*qc), cctx,
        qore_get_method_pgm_context(*qc, spgm_holder, pgm_ctx), nullptr, explicit_type_param_instantiation, false,
        arg_names, policy);
    if (*xsink) {
        return QoreValue();
    }
    const MethodVariant* mv = METHV_const(variant);
    if (mv->isAbstract()) {
        xsink->raiseException("ABSTRACT-VARIANT-ERROR", "cannot call abstract variant %s::%s(%s) directly",
            f.getClassName(), mname, mv->getSignature()->getSignatureText());
        return QoreValue();
    }
    // the sandboxed rule of non-public method calls (qore#7102), for every kind of variant
    if (qore_sandboxed_code_active() && qore_check_method_variant_call(self, mv, mname, xsink)) {
        return QoreValue();
    }
    // a legacy AST call runs a builtin variant with its own semantic policy
    return policy.isDefault() ? mv->evalMethod(self, ceh, xsink) : mv->evalLexicalMethod(self, ceh, xsink);
}

QoreValue NormalMethodFunction::evalMethodNamed(ExceptionSink* xsink, RuntimeConfig& rc, QoreObject* self,
        const QoreListNode* args, const qore_class_private* cctx,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, const name_vec_t& arg_names,
        LexicalSemanticPolicy policy, QoreProgram* pgm_ctx) const {
    return eval_normal_method_named(*this, xsink, rc, self, args, cctx, pgm_ctx, explicit_type_param_instantiation,
        arg_names, policy);
}

QoreValue NormalMethodFunction::evalMethodTmpArgsNamed(ExceptionSink* xsink, RuntimeConfig& rc, QoreObject* self,
        QoreListNode* args, const qore_class_private* cctx,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, const name_vec_t& arg_names,
        LexicalSemanticPolicy policy, QoreProgram* pgm_ctx) const {
    return eval_normal_method_named(*this, xsink, rc, self, args, cctx, pgm_ctx, explicit_type_param_instantiation,
        arg_names, policy);
}

// see NormalMethodFunction::evalPseudoMethodNamed()
template <typename ArgList>
static QoreValue eval_pseudo_method_named(const NormalMethodFunction& f, ExceptionSink* xsink, RuntimeConfig& rc,
        const QoreValue n, ArgList args, const qore_class_private* cctx, const name_vec_t& arg_names,
        LexicalSemanticPolicy policy) {
    const QoreClass* qc = f.getClass();
    const AbstractQoreFunctionVariant* variant = nullptr;
    QoreSourceProgramHolder spgm_holder(xsink);
    CodeEvaluationHelper ceh(xsink, rc, &f, variant, f.getName(), args, nullptr,
        qc ? qore_class_private::get(*qc) : nullptr, cctx, qc ? qore_get_method_pgm_context(*qc, spgm_holder) : nullptr,
        nullptr, nullptr, false, arg_names, policy);
    if (*xsink) {
        return QoreValue();
    }
    return METHV_const(variant)->evalPseudoMethod(n, ceh, xsink);
}

QoreValue NormalMethodFunction::evalPseudoMethodNamed(ExceptionSink* xsink, RuntimeConfig& rc, const QoreValue n,
        const QoreListNode* args, bool tmp_args, const qore_class_private* cctx, const name_vec_t& arg_names,
        LexicalSemanticPolicy policy) const {
    return tmp_args
        ? eval_pseudo_method_named(*this, xsink, rc, n, const_cast<QoreListNode*>(args), cctx, arg_names, policy)
        : eval_pseudo_method_named(*this, xsink, rc, n, args, cctx, arg_names, policy);
}

// a named call of a static method resolved at run time by parameter name; see eval_normal_method_named()
template <typename ArgList>
static QoreValue eval_static_method_named(const StaticMethodFunction& f, ExceptionSink* xsink, RuntimeConfig& rc,
        ArgList args, const qore_class_private* cctx, const QoreTypeInfo* receiver_type_info,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, const name_vec_t& arg_names,
        LexicalSemanticPolicy policy, QoreProgram* pgm_ctx, QoreObject* check_self) {
    const QoreClass* qc = f.getClass();
    const AbstractQoreFunctionVariant* variant = nullptr;
    QoreSourceProgramHolder spgm_holder(xsink);
    CodeEvaluationHelper ceh(xsink, rc, &f, variant, f.getName(), args, nullptr, qore_class_private::get(*qc), cctx,
        qore_get_method_pgm_context(*qc, spgm_holder, pgm_ctx), receiver_type_info, explicit_type_param_instantiation,
        false, arg_names, policy);
    if (*xsink) {
        return QoreValue();
    }
    // a call through an object whose arguments deleted it (issue #6056)
    if (check_self && qore_check_static_call_receiver(check_self, variant, f.getName(), xsink)) {
        return QoreValue();
    }
    // issue #4964: set class ctx; a call that gives none (a variant resolved at run time) keeps the caller's, as
    // CodeEvaluationHelper does, so that a builtin static method sees its caller's class context (qore#7146)
    ObjectSubstitutionHelper osh(nullptr, qore_given_class_ctx(cctx), !cctx);
    // a legacy AST call runs a builtin variant with its own semantic policy
    return policy.isDefault() ? METHV_const(variant)->evalMethod(nullptr, ceh, xsink)
        : METHV_const(variant)->evalLexicalMethod(nullptr, ceh, xsink);
}

QoreValue StaticMethodFunction::evalMethodNamed(ExceptionSink* xsink, RuntimeConfig& rc, const QoreListNode* args,
        const qore_class_private* cctx, const QoreTypeInfo* receiver_type_info,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, const name_vec_t& arg_names,
        LexicalSemanticPolicy policy, QoreProgram* pgm_ctx, QoreObject* check_self) const {
    return eval_static_method_named(*this, xsink, rc, args, cctx, receiver_type_info,
        explicit_type_param_instantiation, arg_names, policy, pgm_ctx, check_self);
}

QoreValue StaticMethodFunction::evalMethodTmpArgsNamed(ExceptionSink* xsink, RuntimeConfig& rc, QoreListNode* args,
        const qore_class_private* cctx, const QoreTypeInfo* receiver_type_info,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, const name_vec_t& arg_names,
        LexicalSemanticPolicy policy, QoreProgram* pgm_ctx, QoreObject* check_self) const {
    return eval_static_method_named(*this, xsink, rc, args, cctx, receiver_type_info,
        explicit_type_param_instantiation, arg_names, policy, pgm_ctx, check_self);
}

const qore_class_private* MethodVariantBase::getClassPriv() const {
    return qore_class_private::get(*(qmethod->getClass()));
}

#ifdef DEBUG
std::atomic<uint64_t> qore_variant_callable_check_exception_count{0};

//! counts an exception that escaped a variant callable check, and reports the first one of the process (qore#8463)
/** @param qmethod the method of the variant that was checked
    @param what the message of the exception, or a description of it
*/
static void qore_variant_callable_check_raised(const QoreMethod* qmethod, const char* what) noexcept {
    if (qore_variant_callable_check_exception_count.fetch_add(1, std::memory_order_relaxed)) {
        return;
    }
    // the report allocates: no exception (std::bad_alloc) may leave the variant search
    try {
        printd(0, "%s::%s(): an exception escaped the variant callable check of the class (%s); the variant is taken "
            "as one that cannot be called now (only the first such exception of the process is reported)\n",
            qmethod->getClass()->getName(), qmethod->getName(), what);
    } catch (...) {
    }
}
#endif

//! calls the check that the class registered with QoreClass::setVariantCallableCheck(), if any (qore#8285)
/** the check's type has no exception specification, so that the public header is the same for every C++ standard
    (qore#8463); an exception that escapes the check is caught here, and the variant is then taken as one that cannot
    be called now (fails closed: the search takes another variant, or calls this one so that its module raises its
    own error), as no exception can propagate from a variant search.  Debug builds count these exceptions and report
    the first one of the process, so that the author of a module sees that its check raises
*/
static bool qore_external_variant_callable_now(const QoreMethod* qmethod, const void* ptr) noexcept {
    assert(qmethod);
    const QoreClass* qc = qmethod->getClass();
    q_external_variant_callable_t f
        = qore_class_private::get(*qc)->variant_callable_check.load(std::memory_order_acquire);
    if (!f) {
        return true;
    }
    try {
        return f(*qc, ptr);
    } catch (const std::exception& e) {
#ifdef DEBUG
        qore_variant_callable_check_raised(qmethod, e.what());
#endif
        return false;
    } catch (...) {
#ifdef DEBUG
        qore_variant_callable_check_raised(qmethod, "not a std::exception");
#endif
        return false;
    }
}

bool BuiltinExternalNormalMethodValueVariant::isCallableNow() const {
    return qore_external_variant_callable_now(qmethod, ptr);
}

bool BuiltinExternalStaticMethodValueVariant::isCallableNow() const {
    return qore_external_variant_callable_now(qmethod, ptr);
}

bool BuiltinExternalConstructorValueVariant::isCallableNow() const {
    return qore_external_variant_callable_now(qmethod, ptr);
}

const char* MethodVariantBase::getAbstractSignature() {
    if (!asig_set) {
        std::string key;
        asig_resolved = getSignature()->addAbstractSignatureKey(key);
        asig.swap(key);
        asig_set = true;
    }
    return asig_remade ? resolved_asig.c_str() : asig.c_str();
}

void MethodVariantBase::parseResolveAbstractSignature() {
    assert(hasParseAbstractSignature());
    assert(!asig_remade);
    parseResolveUserSignature();
    std::string key;
    asig_resolved = getSignature()->addAbstractSignatureKey(key);
    // the signature is resolved now
    assert(asig_resolved);
    // asig is kept unchanged: maps can still have it as a key
    resolved_asig.swap(key);
    asig_remade = true;
}

thread_local constinit const QoreLexicalMethodRegistrationHelper* QoreLexicalMethodRegistrationHelper::active = nullptr;

QoreLexicalMethodRegistrationHelper::QoreLexicalMethodRegistrationHelper(const Entry* entries, size_t count)
        : entries(entries), count(count), previous(active) {
    active = this;
}

QoreLexicalMethodRegistrationHelper::~QoreLexicalMethodRegistrationHelper() {
    assert(active == this);
    active = previous;
}

q_method_t QoreLexicalMethodRegistrationHelper::find(q_method_t method) {
    for (auto* scope = active; scope; scope = scope->previous) {
        for (size_t i = 0; i < scope->count; ++i) {
            if (scope->entries[i].first == method) return scope->entries[i].second;
        }
    }
    return nullptr;
}

QoreObject* qore_lexical_reflection_copy(LexicalSemanticPolicy policy, const QoreClass& cls,
        QoreObject* object, ExceptionSink* xsink) {
    return qore_class_private::get(cls)->execCopy(policy, object, xsink);
}

QoreObject* qore_lexical_reflection_construct(LexicalSemanticPolicy policy, const QoreClass& cls,
        const QoreExternalMethodVariant* variant, const QoreListNode* args, const QoreTypeInfo* object_type,
        ExceptionSink* xsink) {
    QORE_DBG_RUNTIME_CHOSEN_VARIANT();
    if (qore_check_chosen_variant_args(reinterpret_cast<const AbstractQoreFunctionVariant*>(variant), args,
            cls.getName(), "constructor", xsink)) {
        return nullptr;
    }
    return qore_class_private::get(cls)->execConstructor(policy, xsink, rc_get_current_ref(),
        reinterpret_cast<const AbstractQoreFunctionVariant*>(variant), args, nullptr, false, object_type);
}

QoreValue qore_lexical_reflection_method(LexicalSemanticPolicy policy, QoreObject* self,
        const QoreMethod& method, const QoreClass* class_ctx, const QoreExternalMethodVariant* variant,
        const QoreListNode* args, ExceptionSink* xsink) {
    QORE_DBG_RUNTIME_CHOSEN_VARIANT();
    if (qore_check_chosen_variant_args(reinterpret_cast<const AbstractQoreFunctionVariant*>(variant), args,
            method.getClassName(), method.getName(), xsink)) {
        return QoreValue();
    }
    auto invoke = [&]() -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        if (variant) return qore_method_private::evalNormalVariant(policy, method, xsink, rc, self, variant, args);
        return qore_method_private::eval(policy, method, xsink, rc, self, args);
    };
    if (class_ctx) {
        ObjectSubstitutionHelper osh(nullptr, qore_class_private::get(*class_ctx));
        return invoke();
    }
    return invoke();
}

QoreValue qore_lexical_reflection_pseudo(LexicalSemanticPolicy policy, const QoreClass& cls,
        const QoreMethod* method, const QoreExternalMethodVariant* variant, QoreValue value,
        const QoreListNode* args, ExceptionSink* xsink) {
    QORE_DBG_RUNTIME_CHOSEN_VARIANT();
    assert(cls.isPseudoClass());
    if (qore_check_chosen_variant_args(reinterpret_cast<const AbstractQoreFunctionVariant*>(variant), args,
            cls.getName(), method ? method->getName() : nullptr, xsink)) {
        return QoreValue();
    }
    return qore_class_private::get(cls)->evalPseudoMethod(policy, method,
        reinterpret_cast<const AbstractQoreFunctionVariant*>(variant), value, args, rc_get_current_ref(), xsink);
}

BuiltinNormalMethodValueVariant* BuiltinNormalMethodValueVariant::create(q_method_t method,
        ClassAccess access, bool final, int64 flags, int64 functionality, const QoreTypeInfo* return_type,
        const type_vec_t& types, const arg_vec_t& defaults, const name_vec_t& names, bool const_method) {
    q_method_t lexical = qore_get_lexical_program_method(method);
    if (!lexical) lexical = QoreLexicalMethodRegistrationHelper::find(method);
    if (lexical) {
        return new LexicalForwardingMethodVariant(lexical, method, access, final, flags, functionality,
            return_type, types, defaults, names, const_method);
    }
    return new BuiltinNormalMethodValueVariant(method, access, final, flags, functionality, return_type,
        types, defaults, names, const_method);
}

QoreValue LexicalForwardingMethodVariant::evalLexicalMethod(QoreObject* self, CodeEvaluationHelper& ceh,
        ExceptionSink* xsink) const {
    CodeContextHelper cch(xsink, CT_BUILTIN, qmethod->getName(), self, getClassPriv());
    // the object was deleted before the call, as by its arguments (issue #5824)
    if (*xsink) {
        return QoreValue();
    }
    return qore_eval_builtin_call(xsink, [&]() -> QoreValue {
        ReferenceHolder<AbstractPrivateData> pd(qore_object_private::get(*self)->getReferencedPrivateData(
            qore_class_private::get(*getClass())->methodID, xsink), xsink);
        if (*xsink) return QoreValue();
        assert(pd);
        return lexical_method(self, *pd, ceh.getArgs(), ceh.getRuntimeConfig(), xsink);
    });
}

QoreValue BuiltinNormalMethodVariantBase::evalMethod(QoreObject* self, CodeEvaluationHelper& ceh,
        ExceptionSink* xsink) const {
    CodeContextHelper cch(xsink, CT_BUILTIN, qmethod->getName(), self, qore_class_private::get(*qmethod->getClass()));
    // the object was deleted before the call, as by its arguments (issue #5824)
    if (*xsink) {
        return QoreValue();
    }
    return qore_eval_builtin_call(xsink, [&]() -> QoreValue {
        return qore_object_private::evalBuiltinMethodWithPrivateData(*self, *qmethod, this, ceh.getArgs(),
            ceh.getRuntimeConfig(), xsink);
    });
}

QoreValue BuiltinNormalMethodVariantBase::evalPseudoMethod(const QoreValue n, CodeEvaluationHelper& ceh,
        ExceptionSink* xsink) const {
    CodeContextHelper cch(xsink, CT_BUILTIN, qmethod->getName(), nullptr, runtime_get_class());
    QoreValue arg = n;
    ValueHolder materialized(xsink);
    if (qmethod->getClass() != QC_PSEUDOVALUE) {
        arg = n.isEnum() ? n.getEnumBaseValue() : n;
        if (arg.isShortString()) {
            char buf[7];
            arg.getShortString(buf);
            materialized = QoreValue(new QoreStringNode(buf, arg.shortStringLen(), QCS_UTF8));
            arg = *materialized;
        }
    }
    return qore_eval_builtin_call(xsink, [&]() -> QoreValue {
        return evalImpl(nullptr, (AbstractPrivateData*)&arg, ceh.getArgs(), ceh.getRuntimeConfig(), xsink);
    });
}

std::vector<QoreMethod*> qore_methods_in_declaration_order(const hm_method_t& m) {
    std::vector<QoreMethod*> v;
    v.reserve(m.size());
    for (auto& i : m) {
        v.push_back(i.second);
    }
    std::sort(v.begin(), v.end(), [](const QoreMethod* a, const QoreMethod* b) {
        return qore_method_private::getDeclSeq(*a) < qore_method_private::getDeclSeq(*b);
    });
    return v;
}

class qmi_priv {
public:
    //! the methods in the order of their declaration
    std::vector<QoreMethod*> v;
    //! the index of the current method; the size of the vector before the first call to next()
    size_t i;
    bool started = false;

    DLLLOCAL qmi_priv(hm_method_t& n_m) : v(qore_methods_in_declaration_order(n_m)), i(0) {
    }

    DLLLOCAL bool next() {
        if (!started) {
            started = true;
            i = 0;
        } else if (i < v.size()) {
            ++i;
        }
        return i < v.size();
    }

    DLLLOCAL const QoreMethod* getMethod() const {
        assert(started && i < v.size());
        return v[i];
    }
};
#define HMI_CAST(p) (reinterpret_cast<qmi_priv*>(p))

QoreMethodIterator::QoreMethodIterator(const QoreClass& qc) : priv(new qmi_priv(qc.priv->hm)) {
}

QoreMethodIterator::~QoreMethodIterator() {
    delete HMI_CAST(priv);
}

bool QoreMethodIterator::next() {
    return HMI_CAST(priv)->next();
}

const QoreMethod* QoreMethodIterator::getMethod() const {
    return HMI_CAST(priv)->getMethod();
}

QoreStaticMethodIterator::QoreStaticMethodIterator(const QoreClass& qc) : priv(new qmi_priv(qc.priv->shm)) {
}

QoreStaticMethodIterator::~QoreStaticMethodIterator() {
    delete HMI_CAST(priv);
}

bool QoreStaticMethodIterator::next() {
    return HMI_CAST(priv)->next();
}

const QoreMethod* QoreStaticMethodIterator::getMethod() const {
    return HMI_CAST(priv)->getMethod();
}

// FIXME: eliminate this method; move injected fields to local, always copy classes with priv by reference
QoreMemberInfo::QoreMemberInfo(const QoreMemberInfo& old, const qore_class_private* cls) :
    QoreMemberInfoBaseAccess(old, old.access, !old.pending_init_next),
    accessors(old.accessors),
    cls_list(old.cls_list),
    cls_context_map(old.cls_context_map ? new cls_context_map_t(*old.cls_context_map) : nullptr),
    member_info_list(old.member_info_list ? new member_info_list_t(*old.member_info_list) : nullptr),
    decl_seq(old.decl_seq), is_local(old.is_local), decl_non_public(old.decl_non_public) {
    // the new class owner is in the initial position for a member that it declares; a member that it inherits keeps
    // the class that declares it, as its inheritance list and its context map do, or an object of a subclass of the
    // copy, which is a class imported into another Program, would have no storage entry for the code of the declaring
    // class (qore#6671)
    decl_cls = old.is_local ? cls : old.decl_cls;
    deferInitializerCopy(old);
}

QoreMemberInfo::QoreMemberInfo(const QoreMemberInfo& old, const qore_class_private* cls, ClassAccess cls_access) :
    QoreMemberInfoBaseAccess(old, (old.access == Internal) ? Inaccessible : QORE_MAX(old.access, cls_access),
        !old.pending_init_next),
    accessors(old.accessors),
    cls_list(old.cls_list),
    cls_context_map(old.cls_context_map ? new cls_context_map_t(*old.cls_context_map) : nullptr),
    member_info_list(old.member_info_list ? new member_info_list_t(*old.member_info_list) : nullptr), is_local(false),
    // a member that a class that trusted code declared inherits through private inheritance is not public for the
    // classes that sandboxed code declares and that inherit it (qore#6843)
    decl_non_public(old.declaredNonPublic() || (cls_access > Public && !cls->isSandboxDeclared(false))) {
    //printd(5, "QoreMemberInfo::QoreMemberInfo() copy cls: %p '%s' member_info_list: %p old.access: '%s' "
    //    "new.access: '%s' context_map: %p (%d) member_info_list: %p (%d)\n", cls, cls->name.c_str(),
    //    member_info_list, privpub(old.access), privpub(access), cls_context_map,
    //    cls_context_map ? cls_context_map->size() : nullptr, member_info_list,
    //    member_info_list ? member_info_list->size() : nullptr);
    // add inheriting class to class vector if accessible
    if (access < Inaccessible) {
        cls_list = std::make_shared<QoreMemberClassNode>(cls, std::move(cls_list));
        //printd(5, "QoreMemberInfo::QoreMemberInfo() added class %p '%s' to inheritance list\n", cls,
        //    cls->name.c_str());
    } else {
        // when importing internal members, add context access entries for the child classes; a member declared in the
        // class it is imported from has entries already when it hides a private:internal member of a base class with
        // the same name, but none for its own class, which is added here too, or the member of that class would be
        // neither initialized nor accessed in its own storage in an object of a subclass (issue #6402)
        if (!member_info_list || old.local()) {
            //printd(5, "QoreMemberInfo::QoreMemberInfo() adding context access for class %p '%s'\n",
            //    old.getLastClass(), old.getLastClass()->name.c_str());
            // add context to last class
            addContextAccess(old, old.getLastClass());
        } else {
            //printd(5, "QoreMemberInfo::QoreMemberInfo() copy member_info_list: %p old.access: '%s'\n",
            //    member_info_list, privpub(old.access));
        }
    }
    deferInitializerCopy(old);
}

void QoreMemberInfo::deferInitializerCopy(const QoreMemberInfo& old) {
    if (old.pending_init_next) {
        pending_init_next = old.pending_init_next;
        old.pending_init_next = this;
    }
}

QoreMemberInfo::~QoreMemberInfo() {
    if (pending_init_next) {
        QoreMemberInfo* prev = pending_init_next;
        while (prev->pending_init_next != this) {
            prev = prev->pending_init_next;
        }
        prev->pending_init_next = pending_init_next;
    }
    delete cls_context_map;
    delete member_info_list;
}

void QoreMemberInfo::finishInitializer(bool resolved) {
    while (pending_init_next != this) {
        QoreMemberInfo* copy = pending_init_next;
        pending_init_next = copy->pending_init_next;
        copy->pending_init_next = nullptr;
        assert(copy->exp.isNothing() && !copy->parseTypeInfo);
        copy->typeInfo = typeInfo;
        copy->initializer_filter = initializer_filter;
        copy->initializer_type_info = initializer_type_info;
        if (resolved) {
            copy->exp = exp.refSelf();
            copy->init_needs_object = init_needs_object;
        }
    }
    pending_init_next = nullptr;
}

void QoreMemberInfo::addContextAccess(const QoreMemberInfo& mi) {
    //printd(5, "QoreMemberInfo::addContextAccess() this: %p cls_context_map: %p (%d) mi.cls_context_map: %p (%d) "
    //    local: %d mi.local: %d\n", this, cls_context_map, cls_context_map ? cls_context_map->size() : nullptr,
    //    mi.cls_context_map, mi.cls_context_map ? mi.cls_context_map->size() : nullptr, local(), mi.local());
    if (!cls_context_map) {
        cls_context_map = new cls_context_map_t;
        assert(!member_info_list);
        member_info_list = new member_info_list_t;
    } else if (member_info_list->size()) {
        // see if we have already inherited this member
        if (getClass() == mi.getClass()) {
            //printd(5, "QoreMemberInfo::addContextAccess() this: %p already inherited member from class %p '%s'\n",
            //    this, mi.getClass(), mi.getClass()->name.c_str());
            return;
        }
    }

    // copy context map
    if (mi.cls_context_map) {
        mergeContextMap(mi);
        member_info_list->insert(member_info_list->begin(), mi.member_info_list->begin(), mi.member_info_list->end());
    }

    // add a mapping for imported local members
    addContextAccess(mi, mi.getClass());
}

void QoreMemberInfo::addContextAccess(const QoreMemberInfo& mi, const qore_class_private* qc) {
    //printd(5, "QoreMemberInfo::addContextAccess() this: %p cls_context_map: %p (%d) qc: %p '%s'\n", this,
    //    cls_context_map, cls_context_map ? cls_context_map->size() : 0, qc, qc->name.c_str());

    if (!cls_context_map) {
        cls_context_map = new cls_context_map_t;
        assert(!member_info_list);
        member_info_list = new member_info_list_t;
    }

#ifdef DEBUG
    bool inserted = false;
#endif
    // the classes where the member is accessible; the order does not matter, as each is mapped to the same storage
    std::vector<const qore_class_private*> classes;
    if (mi.decl_cls) {
        classes.push_back(mi.decl_cls);
    }
    for (const QoreMemberClassNode* node = mi.cls_list.get(); node; node = node->next.get()) {
        classes.push_back(node->cls);
    }
    // the class can be in our cls_context_map already when its class is inherited multiple times in the hierarchy:
    // the declaration is one member of the object, so that the storage of the other path is used for every class
    // context of the declaration (qore#6523)
    for (const qore_class_private* i : classes) {
        cls_context_map_t::const_iterator ci = cls_context_map->find(i);
        if (ci != cls_context_map->end()) {
            qc = ci->second;
            break;
        }
    }
    for (const qore_class_private* i : classes) {
        cls_context_map_t::iterator ci = cls_context_map->lower_bound(i);
        if (ci == cls_context_map->end() || ci->first != i) {
            //printd(5, "QoreMemberInfo::addContextAccess() this: %p inserting cls %p '%s' -> %p '%s'\n", this, i,
            //    i->name.c_str(), qc, qc->name.c_str());
            cls_context_map->insert(ci, cls_context_map_t::value_type(i, qc));
#ifdef DEBUG
            inserted = true;
#endif
        }
        assert(cls_context_map->find(i)->second == qc);
    }
#ifdef DEBUG
    if (inserted) {
        //printd(5, "QoreMemberInfo::addContextAccess() this: %p adding link to inherited member from class %p '%s'\n", this, qc, qc->name.c_str());
        member_info_list->insert(member_info_list->begin(), &mi);
    }
#endif
}

const QoreTypeInfo* QoreMemberInfo::getStorageTypeInfoIntern(const char* mem,
        const qore_class_private* storage_cls) const {
    // the member of the class that holds the storage is its own declaration, unless another declaration of the
    // hierarchy shares that storage
    const QoreMemberInfo* own = storage_cls->members.find(mem);
    return (own && own->getClass() == storage_cls) ? own->getTypeInfo() : getTypeInfo();
}

void QoreMemberInfo::addContextMap(const QoreMemberInfo& mi) {
    if (!mi.cls_context_map) {
        return;
    }
    mergeContextMap(mi);
}

void QoreMemberInfo::mergeContextMap(const QoreMemberInfo& mi) {
    if (!mi.cls_context_map) {
        return;
    }
    // the class contexts of this declaration of an accessible member use the standard object data: an entry of the
    // other map for one of them is not copied (qore#6523)
    std::set<const qore_class_private*> own_ctx;
    if (access < Inaccessible) {
        getDeclarationContexts(own_ctx);
    }
    // the entries of the other map, grouped by their storage: a class context accesses one declaration of the
    // member, and the declaration has one storage, so that a group is one declaration
    std::map<const qore_class_private*, std::vector<const qore_class_private*>> groups;
    for (auto& i : *mi.cls_context_map) {
        groups[i.second].push_back(i.first);
    }
    for (auto& g : groups) {
        // a declaration that this map has already (reached through another path of the hierarchy) keeps its storage
        // for the class contexts of every path
        const qore_class_private* storage = g.first;
        bool own = false;
        for (const qore_class_private* i : g.second) {
            if (own_ctx.count(i)) {
                own = true;
                break;
            }
            if (cls_context_map) {
                cls_context_map_t::const_iterator ci = cls_context_map->find(i);
                if (ci != cls_context_map->end()) {
                    storage = ci->second;
                    break;
                }
            }
        }
        if (own) {
            continue;
        }
        if (!cls_context_map) {
            cls_context_map = new cls_context_map_t;
            assert(!member_info_list);
            member_info_list = new member_info_list_t;
        }
        for (const qore_class_private* i : g.second) {
            // insert() keeps an entry that is already present
            cls_context_map->insert(cls_context_map_t::value_type(i, storage));
        }
    }
}

void QoreMemberInfo::dropDeclarationContexts() {
    assert(access < Inaccessible);
    if (!cls_context_map) {
        return;
    }
    std::set<const qore_class_private*> own_ctx;
    getDeclarationContexts(own_ctx);
    for (const qore_class_private* i : own_ctx) {
        cls_context_map->erase(i);
    }
}

void QoreMemberInfo::getDeclarationContexts(std::set<const qore_class_private*>& ctx) const {
    // the classes where the declaration is accessible
    if (decl_cls) {
        ctx.insert(decl_cls);
    }
    for (const QoreMemberClassNode* node = cls_list.get(); node; node = node->next.get()) {
        ctx.insert(node->cls);
    }
    // a member that is not accessible in this class has storage of its own: each class context that the declaration's
    // class context is mapped to uses it, as the class contexts of other paths merged into it (mergeDeclarationPath())
    if (access == Inaccessible && cls_context_map && decl_cls) {
        cls_context_map_t::const_iterator i = cls_context_map->find(decl_cls);
        if (i != cls_context_map->end()) {
            for (auto& j : *cls_context_map) {
                if (j.second == i->second) {
                    ctx.insert(j.first);
                }
            }
        }
    }
}

void QoreMemberInfo::mergeDeclarationPath(const QoreMemberInfo& mi, ClassAccess mi_access) {
    assert(!is_local);
    assert(access < Inaccessible || mi_access == Inaccessible);
    // the class contexts of the declaration through the other path
    std::set<const qore_class_private*> mi_ctx;
    mi.getDeclarationContexts(mi_ctx);

    if (access < Inaccessible) {
        // the member is accessible: every class context of the declaration uses the standard object data, and the
        // classes of the other path are classes where the member is accessible, so that a subclass that does not
        // inherit it accessibly maps them to its storage too
        if (mi_access < access) {
            access = mi_access;
        }
        std::set<const qore_class_private*> own_ctx;
        getDeclarationContexts(own_ctx);
        // the list is shared with the copies of the member in the base classes: new nodes are made after the first
        // one (the class of this member: the last class where it is accessible)
        assert(cls_list);
        std::shared_ptr<QoreMemberClassNode> rest = cls_list->next;
        bool added = false;
        for (const qore_class_private* i : mi_ctx) {
            if (!own_ctx.count(i)) {
                rest = std::make_shared<QoreMemberClassNode>(i, std::move(rest));
                added = true;
            }
        }
        if (added) {
            cls_list = std::make_shared<QoreMemberClassNode>(cls_list->cls, std::move(rest));
        }
        dropDeclarationContexts();
        // the entries of the other declarations of the member (private:internal members that it hides)
        mergeContextMap(mi);
        return;
    }

    // neither path makes the member accessible: the entries of the other map are merged, those of this declaration
    // with the storage of this path
    mergeContextMap(mi);
    // the class contexts of the other path that have no entry there (the member is accessible in the base class of
    // the other path) use the storage of this one (or the standard object data, as the class contexts of this path, if
    // they have no entry)
    if (!cls_context_map) {
        return;
    }
    cls_context_map_t::const_iterator s = cls_context_map->find(decl_cls);
    if (s == cls_context_map->end()) {
        return;
    }
    const qore_class_private* storage = s->second;
    for (const qore_class_private* i : mi_ctx) {
        // insert() keeps an entry that is already present
        cls_context_map->insert(cls_context_map_t::value_type(i, storage));
    }
}

void QoreMemberInfo::addContextAccessForClass(const qore_class_private* class_ctx,
        const qore_class_private* member_class_ctx) {
    if (!class_ctx || !member_class_ctx) {
        return;
    }

    if (!cls_context_map) {
        cls_context_map = new cls_context_map_t;
        assert(!member_info_list);
        member_info_list = new member_info_list_t;
    }

    cls_context_map_t::iterator i = cls_context_map->lower_bound(class_ctx);
    if (i == cls_context_map->end() || i->first != class_ctx) {
        cls_context_map->insert(i, cls_context_map_t::value_type(class_ctx, member_class_ctx));
    }
}

//! returns true if an ancestor of the class declares the member with an initialization expression (qore#526)
/** A member that redeclares such a member reads the value that the ancestor's initializer assigns, which runs first,
    from any level and any parent list: the nearest declaration need not have an initializer.  A private:internal
    member is kept in its class's own slot, so it does not count.  An ancestor that another ancestor inherits with
    private:internal access is not visible to the class, so it does not count either; the class's own parents are
    visible to it whatever their inheritance access.

    Known limitation: in a hierarchy where an ancestor is reached both through private:internal inheritance and
    through another path, the member is taken as initialized, while the runtime does not initialize it (the
    behavior before qore#526 is kept: no parse error)

    @param visited the ancestors already searched (a class can be reached on several paths)
    @param own_parents true for the parents of the class that redeclares the member
*/
static bool qore_ancestor_member_initialized(const qore_class_private* cls, const char* name,
        std::set<const qore_class_private*>& visited, bool own_parents) {
    if (!cls->scl) {
        return false;
    }
    for (const BCNode* node : *cls->scl) {
        if (!node->sclass || (!own_parents && node->access == Internal)) {
            continue;
        }
        const qore_class_private* parent = qore_class_private::get(*node->sclass);
        if (!visited.insert(parent).second) {
            continue;
        }
        const QoreMemberInfo* mi = parent->members.find(name);
        if (mi && mi->local() && !mi->exp.isNothing() && mi->getAccess() != Internal) {
            return true;
        }
        if (qore_ancestor_member_initialized(parent, name, visited, false)) {
            return true;
        }
    }
    return false;
}

int QoreMemberInfoBase::parseResolveDeclaredType() {
    if (typeInfo || !parseTypeInfo) {
        return 0;
    }
    int err = 0;
    typeInfo = QoreParseTypeInfo::resolveAndDelete(parseTypeInfo, loc, err);
    parseTypeInfo = nullptr;
    return err;
}

int QoreMemberInfo::parseInit(const char* name, LocalVar& selfid) {
    if (init) {
        return 0;
    }
    init = true;
    // An initializer can reenter inheritance resolution while its expression or type is being replaced.
    // Only the declaring member owns the parse node. Publish its resolved state to surviving copies on exit.
    pending_init_next = this;
    bool resolved = false;
    ON_BLOCK_EXIT([&] { finishInitializer(resolved); });

    int err = 0;
    if (!typeInfo) {
        typeInfo = QoreParseTypeInfo::resolveAndDelete(parseTypeInfo, loc, err);
        parseTypeInfo = nullptr;
    }
#ifdef DEBUG
    else assert(!parseTypeInfo);
#endif
    refreshInitializationFilter();

    if (exp) {
        printd(5, "QoreMemberInfo::parseInit() this: %p '%s' s'%s' %d\n", this, name, exp.getFullTypeName(),
            exp.getType());
        // the initializer is code of the class, whatever code makes the class parse it: it sees self and the
        // top-level local variables (qore#6268)
        DeclarationParseScopeHelper declaration_scope;
        SelfLocalVarParseHelper slvph(&selfid);
        // the initializer is initialized with the parse options and warnings of its declaration, as a constant's is:
        // the class can be initialized when they are no longer in effect (a file with %push-parse-options) (qore#6292)
        std::optional<ParseWarnHelper> pwh;
        if (has_decl_po) {
            pwh.emplace(decl_pwo);
        }
        QoreParseContext parse_context(&selfid);
        {
            // a member used in its own initialization expression has no value yet (qore#526); the expression can
            // be parsed on demand while another one is parsed
            QoreParseInitializerTargetBarrier init_barrier;
            // a member that redeclares one of an ancestor class whose initializer sets it reads that value, which is
            // assigned first; without such an initializer, the member has no value either
            const qore_class_private* mcls = getClass();
            std::set<const qore_class_private*> visited;
            bool ancestor_initialized = mcls && qore_ancestor_member_initialized(mcls, name, visited, true);
            QoreParseInitializerTarget init_target(ancestor_initialized ? nullptr : parse_get_class(), name);
            // records whether the expression needs the object, which it runs with (qore#8987)
            QoreParseObjectUseRecorder object_use;
            // the class names the declarations of the types of the initializer (issue #6419)
            QoreDerivedTypeCapture capture;
            if (parse_init_value(exp, parse_context) && !err) {
                err = -1;
            }
            capture.getBaseOwners(init_base_owners);
            init_needs_object = object_use.used();
            if (init_target.raiseUseError("member", name) && !err) {
                err = -1;
            }
        }
        const QoreTypeInfo* argTypeInfo = parse_context.typeInfo;
        if (parse_context.lvids) {
            parse_error(*loc, "illegal local variable declaration in member initialization expression");
            while (parse_context.lvids--) {
                pop_local_var();
            }
            if (!err) {
                err = -1;
            }
        }
        // get hard reference for assignment if applicable
        const QoreTypeInfo* assignmentTypeInfo = QoreTypeInfo::getHardReference(typeInfo);

        // throw a type exception only if parse exceptions are enabled
        if (!QoreTypeInfo::parseAccepts(assignmentTypeInfo, argTypeInfo)) {
            if (qore_program_ops(getProgram()).getParseExceptionSink()) {
                QoreStringNode* desc = new QoreStringNode("initialization expression for ");
                desc->sprintf("%s member '%s' returns ", privpub(access), name);
                QoreTypeInfo::describeTypeComparison(*desc, argTypeInfo, ", but the member was declared as ",
                    typeInfo);
                qore_program_private::makeParseException(getProgram(), *loc, "PARSE-TYPE-ERROR", desc);
            }
            if (!err) {
                err = -1;
            }
        }
    }
    resolved = !err;
    return err;
}

int QoreVarInfo::parseInit(const char* name) {
    if (QoreMemberInfoBaseAccess::init) {
        return 0;
    }
    QoreMemberInfoBaseAccess::init = true;

    const qore_class_private* owner = parse_get_class_priv();
    DeclarationTypeParamScopeHelper type_param_scope(owner ? owner->cls : nullptr, "static variable", name);

    int err = 0;
    if (!typeInfo) {
        typeInfo = QoreParseTypeInfo::resolveAndDelete(parseTypeInfo, loc, err);
        parseTypeInfo = nullptr;
    }
#ifdef DEBUG
    else assert(!parseTypeInfo);
#endif
    refreshInitializationFilter();

    val.set(typeInfo);

    if (exp) {
        // the initializer is code of the class, whatever code makes the class parse it (qore#6268)
        DeclarationParseScopeHelper declaration_scope;
        // the initializer is initialized with the parse options and warnings of its declaration, as a constant's is:
        // the class can be initialized when they are no longer in effect (a file with %push-parse-options) (qore#6292)
        std::optional<ParseWarnHelper> pwh;
        if (has_decl_po) {
            pwh.emplace(decl_pwo);
        }
        QoreParseContext parse_context;
        {
            // a static variable used in its own initialization expression has no value yet (qore#526); the
            // expression can be parsed on demand while another one is parsed
            QoreParseInitializerTargetBarrier init_barrier;
            QoreParseInitializerTarget init_target(this);
            // the class names the declarations of the types of the initializer (issue #6419)
            QoreDerivedTypeCapture capture;
            if (parse_init_value(exp, parse_context) && !err) {
                err = -1;
            }
            capture.getBaseOwners(init_base_owners);
            if (init_target.raiseUseError("class static variable", name) && !err) {
                err = -1;
            }
        }
        const QoreTypeInfo* argTypeInfo = parse_context.typeInfo;
        if (parse_context.lvids) {
            parse_error(*loc, "illegal local variable declaration in class static variable initialization " \
                "expression");
            while (parse_context.lvids--) {
                pop_local_var();
            }
            if (!err) {
                err = -1;
            }
        }
        // get hard reference for assignment if applicable
        const QoreTypeInfo* assignmentTypeInfo = QoreTypeInfo::getHardReference(typeInfo);

        // throw a type exception only if parse exceptions are enabled
        if (!QoreTypeInfo::parseAccepts(assignmentTypeInfo, argTypeInfo)) {
            if (qore_program_ops(getProgram()).getParseExceptionSink()) {
                QoreStringNode* desc = new QoreStringNode("initialization expression for ");
                desc->sprintf("%s class static variable '%s' returns ", privpub(access), name);
                QoreTypeInfo::describeTypeComparison(*desc, argTypeInfo, ", but the variable was declared as ",
                    typeInfo);
                qore_program_private::makeParseException(getProgram(), *loc, "PARSE-TYPE-ERROR", desc);
            }
            if (!err) {
                err = -1;
            }
        }
    }
    return err;
}

bool QoreVarInfo::isOwnerReleasedForCaller() const {
    qore_program_id_t owner_id = released_by_owner_id.load(std::memory_order_acquire);
    if (!owner_id) {
        return false;
    }
    const QoreProgram* pgm = getProgram();
    return !pgm || pgm->getProgramId() != owner_id;
}

int QoreVarInfo::checkOwnerReleased(const char* name, ExceptionSink* xsink) const {
    if (!isOwnerReleasedForCaller()) {
        return 0;
    }
    if (xsink) {
        xsink->raiseException("PROGRAM-ERROR", "cannot access static variable '%s::%s'; the Program object that owns "
            "class '%s' has already been deleted and therefore cannot be accessed at runtime", owner_class_name, name,
            owner_class_name);
    }
    return -1;
}

namespace {
//! A static variable whose initializer the current thread is running (qore#7876)
/** The frames of a thread form a stack: an initializer can read other variables, whose initializers then run in the
    same thread.  An initializer that reads its own variable reads its current value instead of running again.
*/
struct StaticVarInitFrame {
    const QoreVarInfo* var;
    StaticVarInitFrame* next;
};

//! the innermost static variable whose initializer the current thread is running
thread_local StaticVarInitFrame* static_var_init_frames = nullptr;

//! pushes the frame of a static variable whose initializer the current thread runs, and pops it when destroyed
class StaticVarInitScope {
public:
    explicit StaticVarInitScope(const QoreVarInfo* var) : frame{var, static_var_init_frames} {
        static_var_init_frames = &frame;
    }

    ~StaticVarInitScope() {
        assert(static_var_init_frames == &frame);
        static_var_init_frames = frame.next;
    }

    StaticVarInitScope(const StaticVarInitScope&) = delete;
    StaticVarInitScope& operator=(const StaticVarInitScope&) = delete;

    //! returns true if the current thread is running the initializer of \a var
    static bool running(const QoreVarInfo* var) {
        for (const StaticVarInitFrame* f = static_var_init_frames; f; f = f->next) {
            if (f->var == var) {
                return true;
            }
        }
        return false;
    }

private:
    StaticVarInitFrame frame;
};

#ifdef DEBUG
//! returns true if the copy of a failed initializer's exceptions must fail (debug builds, for tests)
bool static_var_init_fail_copy() {
    int count = static_var_init_failed_copies.load();
    while (count > 0) {
        if (static_var_init_failed_copies.compare_exchange_weak(count, count - 1)) {
            return true;
        }
    }
    return false;
}

void static_var_init_hook(const QoreVarInfo* var, int phase) {
    if (void (*hook)(const void*, int) = qore_static_var_init_hook.load(std::memory_order_acquire)) {
        hook(var, phase);
    }
}
#endif
}

void QoreVarInfo::setInitFailure(QoreException* e) {
    if (init_failure) {
        ExceptionSink xs;
        init_failure->del(&xs);
    }
    init_failure = e;
}

int QoreVarInfo::evalInit(const char* name, ExceptionSink* xsink, bool defer_pending) {
    printd(5, "QoreVarInfo::evalInit() %s committing %s var (exp: %s)\n", name, privpub(access), exp.getFullTypeName());

    if (eval_init.load(std::memory_order_acquire)) {
        return 0;
    }
    // an initializer that reads its own variable sees its current value instead of recursing
    if (StaticVarInitScope::running(this)) {
        return 0;
    }

    // a first access while another thread runs the initializer waits for it, and the initializer runs once
    // (qore#7880); a cycle of initializers in different threads raises THREAD-DEADLOCK, and the wait ends with the
    // cancellation of the thread, as for any lock
    uint64_t runs_seen = init_runs.load(std::memory_order_acquire);
#ifdef DEBUG
    // the access reports that it waits exactly when the gate is held by another thread: it tries the gate without
    // blocking first, as a check of the holder before a blocking entry races with the initializer's own entry
    // (qore#8138)
    if (init_gate.tryEnter() < 0) {
        static_var_init_hook(this, 2);
        if (init_gate.enter(xsink) < 0) {
            return -1;
        }
    }
#else
    if (init_gate.enter(xsink) < 0) {
        return -1;
    }
#endif
    ON_BLOCK_EXIT([this] () { init_gate.exit(); });
    if (eval_init.load(std::memory_order_acquire)) {
        return 0;
    }
    // the initializer that this access waited for failed: its exceptions are this access's too; a copy that cannot
    // be made leaves this access to run the initializer itself, as when the failed run kept no copy
    if (init_runs.load(std::memory_order_relaxed) != runs_seen && init_failure) {
        QoreException* copy = nullptr;
        try {
#ifdef DEBUG
            if (static_var_init_fail_copy()) {
                throw std::bad_alloc();
            }
#endif
            copy = new QoreException(*init_failure);
        } catch (std::bad_alloc&) {
        }
        if (copy) {
            qore_module_load_mark_user_code_ran();
            qore_es_private::get(*xsink)->insert(copy);
            return -1;
        }
    }

    // a variable whose value has been released (see clear()) is not initialized again: its value stays NOTHING, like
    // the values of the other variables of the class, as assignments are refused once the values have been released
    {
        QoreAutoVarRWReadLocker al(rwl);
        if (finalized) {
            return 0;
        }
    }

    // The initializer is evaluated into its own sink: the caller's sink is shared by every initializer committed
    // with this one, so classifying it would let one initializer's exception decide another's outcome.
    ExceptionSink init_xsink;
    // The variable is marked initialized only when its value is stored, under its write lock (qore#7876): a copy of
    // the variable (the import copy of its class) or a read in another thread made while the initializer runs sees
    // it uninitialized, and initializes it itself, instead of seeing it initialized without a value.  An initializer
    // that another thread runs at the same time is not waited for; the first value stored is the initial value.
    StaticVarInitScope init_scope(this);
#ifdef DEBUG
    static_var_init_hook(this, 3);
#endif
    // the run is counted when it ends, whatever its outcome; a waiting access compares the count (qore#7880)
    ON_BLOCK_EXIT([this] () { init_runs.fetch_add(1, std::memory_order_release); });
    if (exp) {
        // the initializer is code of the class that holds the variable: it runs in the class's Program, as the class's
        // member initializers do, also when the code of another Program reads the variable first and runs a deferred
        // initializer (qore#9153); at parse commit, the usual case, the thread runs in the class's Program already
        QoreDeclaringProgramHelper src_pgm_helper;
        QoreMemberInitProgramHolder entry;
        if (decl_cls && !QoreImplicitConstructorProgramHelper::inProgram(*decl_cls->cls, rc_get_tls_ref()))
                [[unlikely]] {
            if (decl_cls->enterSourceProgramForInit(src_pgm_helper, &init_xsink)
                    || decl_cls->enterProgramForMemberInit(entry, &init_xsink)) {
                assert(init_xsink);
                qore_module_load_mark_user_code_ran();
                xsink->assimilate(init_xsink);
                return -1;
            }
        }
        // the initializer runs with the parse options of the code that declares the variable, as a constant's does
        // (qore#6205) and as the code of a function runs with those of its declaration, not with those of the code
        // that triggers the evaluation: the statement that parses the declaring code, or the code that reads the
        // variable first; any override of that code is suspended, so that the value is not shaped by the code that
        // happens to initialize it.  Both the thread's options and those of the thread-local RuntimeConfig, which the
        // AST interpreter reads, are set
        struct StaticVarInitRcParseOptionsHelper {
            RuntimeConfig& rc;
            QoreParseOptions old_po;

            StaticVarInitRcParseOptionsHelper(RuntimeConfig& rc, const QoreParseOptions& po) : rc(rc),
                    old_po(rc.getParseOptions()) {
                rc.setParseOptions(po);
            }

            ~StaticVarInitRcParseOptionsHelper() {
                rc.setParseOptions(old_po);
            }
        };
        std::optional<LoadTimeParseOptionsHelper> init_po;
        std::optional<StaticVarInitRcParseOptionsHelper> init_rc_po;
        if (has_decl_po) {
            init_po.emplace(decl_pwo.parse_options);
            init_rc_po.emplace(rc_get_tls_ref(), decl_pwo.parse_options);
        }
        // the initializer is evaluated as a statement of its own (see design/temporary-lifetime.md)
        QoreScopedEvalHolder val(exp, true, &init_xsink);
        if (!init_xsink) {
            assignInitFiltered(name, val.takeReferencedValue(), &init_xsink, true);
        }
    } else {
        // the variable starts as NOTHING (see init())
        QoreAutoVarRWWriteLocker al(rwl);
        if (!eval_init.load(std::memory_order_relaxed) && !finalized) {
            val.set(getTypeInfo());
            eval_init.store(true, std::memory_order_release);
        }
    }
    if (!init_xsink) {
        setInitFailure(nullptr);
        return 0;
    }

    // a variable whose initialization failed has no value and stays uninitialized, so that every later read reports
    // the failure instead of returning a value that was never assigned
    if (defer_pending && qore_is_deferred_runtime_init_exception(&init_xsink)) {
        setInitFailure(nullptr);
        init_xsink.clear();
        return 0;
    }
    qore_module_load_mark_user_code_ran();
    // the exceptions are kept for the first accesses that waited for this run (qore#7880); a copy that cannot be made
    // leaves them without one, and they run the initializer themselves
    try {
        const QoreException* head = qore_es_private::get(init_xsink)->head;
        setInitFailure(head ? new QoreException(*head) : nullptr);
    } catch (std::bad_alloc&) {
        setInitFailure(nullptr);
    }
    xsink->assimilate(init_xsink);
    return -1;
}

int QoreVarInfo::assignInitFiltered(const char* name, QoreValue v, ExceptionSink* xsink, bool from_initializer) {
    ValueHolder holder(v, xsink);
    // the outcome must reflect only this initialization; deriving it from the sink state would report a spurious
    // failure whenever the caller's sink already held an unrelated exception
    ScopedTypeCheckSink ts(xsink);
    // a Qore initializer is always checked against a declared type, as with member initializers; the value of a
    // builtin class variable is supplied by its module, which is responsible for its type, and is only converted
    if ((!builtin_value && QoreTypeInfo::hasType(getInitializerTypeInfo()))
            || QoreTypeInfo::mayRequireFilter(getInitializerTypeInfo(), *holder)) {
        QoreTypeInfo::acceptInputMember(getInitializerTypeInfo(), name, *holder, *ts);
        if (ts.raised()) {
            return -1;
        }
    }
#ifdef DEBUG
    if (from_initializer) {
        static_var_init_hook(this, 0);
    }
#endif
    // stored under the write lock, as an assignment is, so that a reader or a copy of the variable never sees a
    // partly stored value (qore#7876); what is released is released after the lock
    AbstractQoreNode* left;
    {
        QoreAutoVarRWWriteLocker al(rwl);
#ifdef DEBUG
        if (from_initializer) {
            static_var_init_hook(this, 1);
        }
#endif
        if (from_initializer && (eval_init.load(std::memory_order_relaxed) || finalized)) {
            // initialized by another thread's initializer in the meantime, or its value released: this value is not
            // the initial value
            left = nullptr;
        } else if (from_initializer && val.assigned) {
            // the initializer assigned its own variable (its reads and writes of it do not run it again): its value
            // replaces that assignment, as an assignment does
            QoreValue nv = holder.release();
            left = val.assignAssume(nv);
            eval_init.store(true, std::memory_order_release);
        } else {
            // a slot with an optimized value type returns any value it cannot store
            left = assignInit(holder.release());
            if (from_initializer) {
                eval_init.store(true, std::memory_order_release);
            }
        }
    }
    discard(left, *ts);
    return ts.raised() ? -1 : 0;
}

QoreParseClassHelper::QoreParseClassHelper(QoreClass* new_cls, qore_ns_private* new_ns) {
    assert(!(new_ns && new_cls));
    assert(new_cls || new_ns);
    qore_class_private* new_cls_priv;
    if (new_cls) {
        new_cls_priv = qore_class_private::get(*new_cls);
        if (!new_ns) {
            // parse time: the parse lock of the Program of the class is held; the declaring namespace is read only on
            // the path with a class, so that a caller that gives only a namespace has no path that reads it through a
            // null class (qore#8155)
            new_ns = new_cls_priv->getDeclaringNamespace();
        }
    } else {
        new_cls_priv = nullptr;
    }
    thread_set_class_and_ns(new_cls_priv, new_ns, cls, ns);
    restore = (cls != new_cls_priv || ns != new_ns);
    //printd(5, "QoreParseClassHelper() this: %p '%s' nc: %p nn: %p oc: %p on: %p\n", this,
    //    new_cls ? new_cls->getName() : "n/a", new_cls_priv, new_ns, cls, ns);
}

QoreParseClassHelper::~QoreParseClassHelper() {
    if (restore) {
        thread_set_class_and_ns(cls, ns);
        //printd(5, "~QoreParseClassHelper() this: %p restoring c: %p '%s' n: %p\n", this, cls,
        //    cls ? cls->name.c_str() : "n/a", ns);
    } else {
        //printd(5, "~QoreParseClassHelper() this: %p no restore necessary\n", this);
    }
}

int QoreMemberMap::parseInit(LocalVar& selfid) {
    //printd(5, "QoreMemberMap::parseInit() this: %p init: %d\n", this, init);
    if (init) {
        return 0;
    }
    init = true;
    int err = 0;
    for (auto& i : *writerGen().list) {
        printd(5, "QoreMemberMap::parseInit() this: %p mem: '%s' (%p) type: %s (%d)\n", this, i.first,
            i.second, i.second->exp.getTypeName(), i.second->exp.getType());
        if (i.second) {
            if (i.second->parseInit(i.first, selfid) && !err) {
                err = -1;
            }
        }
    }
    return err;
}

#ifdef DEBUG
std::string QoreMemberMap::dbgCheckIndex() const {
    const MemberIndex* idx = index.load(std::memory_order_acquire);
    // the list of the current generation (qore#7701)
    const member_list_t& cur_list = getList();
    // a map whose members were built again has an index of them whatever their number, frozen or not: find() searches
    // the first generation without one (see makeIndex())
    bool rebuilt = !owned_gens.empty();
    if (rebuilt && !idx) {
        return "a map whose members were built again has no index";
    }
    if (!frozen) {
        // the index of a parse (issue #6106; see afterChange())
        if (!idx) {
            return "";
        }
        if (cur_list.size() < IndexThreshold && !rebuilt) {
            return "an unfrozen map with " + std::to_string(cur_list.size()) + " members has an index";
        }
        if (idx->size() != cur_list.size()) {
            return "the parse index has " + std::to_string(idx->size()) + " entries for "
                + std::to_string(cur_list.size()) + " members";
        }
        for (auto& i : cur_list) {
            if (find(i.first) != i.second) {
                return std::string("member '") + i.first + "' is not found as it is in the list";
            }
        }
        return "";
    }
    if (cur_list.size() >= IndexThreshold && !idx) {
        return "a frozen map with " + std::to_string(cur_list.size()) + " members has no index";
    }
    if (cur_list.size() < IndexThreshold && idx && !rebuilt) {
        return "a frozen map with " + std::to_string(cur_list.size()) + " members has an index";
    }
    bool internal = false;
    for (auto& i : cur_list) {
        if (i.second && (i.second->access == Internal || i.second->access == Inaccessible
                || i.second->getContextSize())) {
            internal = true;
        }
        if (find(i.first) != i.second) {
            return std::string("member '") + i.first + "' is not found as it is in the list";
        }
    }
    if (idx && idx->size() != cur_list.size()) {
        return "the index has " + std::to_string(idx->size()) + " entries for " + std::to_string(cur_list.size())
            + " members";
    }
    // a map whose members can be built again, or were, keeps the flag set (freeze(true), publishGeneration())
    if (internal != has_internal_entries && (internal || !internal_sticky)) {
        return std::string("the internal-member flag is ") + (has_internal_entries ? "set" : "not set")
            + " but the list says otherwise";
    }
    if (find("\x01no such member")) {
        return "a member that does not exist is found";
    }
    return "";
}
#endif

QoreMemberInfo* QoreMemberMap::findIndexed(const MemberIndex& idx, const char* name, size_t len) {
    QORE_CLASS_HIERARCHY_STEP();
    MemberIndex::const_iterator i = idx.find(std::string_view(name, len));
    return i == idx.end() ? nullptr : i->second;
}

void QoreMemberMap::moveAllTo(QoreClass* qc, ClassAccess access) {
    // a public member declaration, whatever it declares (or if it declares nothing), means that the class declares
    // its members, so that an undeclared member is refused (INVALID-MEMBER); this does not depend on which of the
    // member and static variable lists of the declaration are empty
    if (access == Public) {
        qore_class_private::get(*qc)->parseSetPublicMemberDeclaration();
    }
    for (auto& i : member_list) {
        qore_class_private::parseAddMember(*qc, i.first, access, i.second);
        i.second = nullptr;
    }
    clearList();
}

void QoreVarMap::parseCommitRuntimeInit(ExceptionSink* xsink) {
    if (init) {
        return;
    }
    init = true;
    assert(xsink);
    for (auto& i : member_list) {
        // initialize variable; one that reads a symbol linked later is evaluated by its first read
        if (i.second->evalInit(i.first, xsink, true)) {
            continue;
        }
    }
}

void QoreVarMap::moveAllTo(QoreClass* qc, ClassAccess access) {
    // see QoreMemberMap::moveAllTo()
    if (access == Public) {
        qore_class_private::get(*qc)->parseSetPublicMemberDeclaration();
    }
    for (auto& i : member_list) {
        qore_class_private::parseAddStaticVar(qc, i.first, access, i.second);
        i.second = nullptr;
    }
    member_list.clear();
}

QoreClassHolder::~QoreClassHolder() {
    if (c) {
        // release the class pointer (handle) reference in case the class is a wrapper
        qore_class_private::derefClass(*c, true, false, true);
    }
}

QoreBuiltinClass::QoreBuiltinClass(QoreProgram* pgm, const char* name, const char* path, int64 n_domain)
        : QoreClass(name, path, n_domain) {
    setSystem();
    // a class that a module creates for a Program at run time enforces what the module sets for it with
    // setEnforcedDomains(), never the default of a module initialization that happens to run on the thread (qore#7832)
    priv->enforced_dom = 0;
    // its base classes are added by the module that creates it (qore#7614)
    priv->openBuiltinAncestry();
    priv->spgm = pgm;
    priv->deref_source_program = false;
    // the class can be held only by its objects, which outlive the Program that it was created for if the module does
    // not add the class to a namespace of the Program (qore#7797)
    if (pgm) {
        pgm->depRef();
        priv->dep_source_program = true;
    }
}

void qore_class_set_delete_domain(QoreClass& cls, int64 dom) {
    qore_class_private::get(cls)->delete_domain |= dom;
}

QoreBuiltinClass::QoreBuiltinClass(const char* name, const char* path, int64 n_domain)
        : QoreClass(name, path, n_domain) {
    setSystem();
    // its base classes are added by the module that creates it (qore#7614)
    priv->openBuiltinAncestry();
}

QoreBuiltinClass::QoreBuiltinClass(const QoreBuiltinClass& old) : QoreClass(old) {
}

QoreBuiltinClass::QoreBuiltinClass() {
}

void QoreBuiltinClass::setModulePublic(bool v) {
    priv->pub = v;
}

QoreParseClass::QoreParseClass(const QoreProgramLocation* loc) {
    std::string path;
    std::string name = parse_pop_name(path);

    priv = new qore_class_private(this, std::move(name), std::move(path), QDOM_DEFAULT);
    priv->loc = loc;
    priv->parse_abr = (bool)(parse_get_parse_options() & PO_ALLOW_BARE_REFS);
}

class qore_parent_class_iterator_private {
public:
    DLLLOCAL qore_parent_class_iterator_private(const qore_class_private* qc) : qc(qc) {
        if (qc->scl) {
            i = qc->scl->end();
        }
    }

    DLLLOCAL bool next() {
        if (!qc->scl) {
            return false;
        }
        if (i == qc->scl->end()) {
            i = qc->scl->begin();
        } else {
            ++i;
        }
        if (i != qc->scl->end() && !(*i)->sclass && (*i)->tryResolveClass(qc->cls, false)) {
            i = qc->scl->end();
        }
        return i != qc->scl->end();
    }

    DLLLOCAL const QoreClass* getParentClass() const {
        assert(valid());
        return (*i)->sclass;
    }

    DLLLOCAL const QoreTypeInfo* getTypeInfo() const {
        assert(valid());
        return (*i)->type_info ? (*i)->type_info : (*i)->sclass->getTypeInfo();
    }

    DLLLOCAL ClassAccess getAccess() const {
        assert(valid());
        return (*i)->access;
    }

    DLLLOCAL bool valid() const {
        return qc->scl && i != qc->scl->end();
    }

private:
    const qore_class_private* qc;
    BCList::const_iterator i;
};

QoreParentClassIterator::QoreParentClassIterator(const QoreClass& cls)
        : priv(new qore_parent_class_iterator_private(qore_class_private::get(cls))) {
}

QoreParentClassIterator::~QoreParentClassIterator() = default;

bool QoreParentClassIterator::next() {
    return priv->next();
}

bool QoreParentClassIterator::valid() const {
    return priv->valid();
}

const QoreClass& QoreParentClassIterator::getParentClass() const {
    return *priv->getParentClass();
}

const QoreTypeInfo* QoreParentClassIterator::getTypeInfo() const {
    return priv->getTypeInfo();
}

ClassAccess QoreParentClassIterator::getAccess() const {
    return priv->getAccess();
}

class qore_class_constant_iterator : public PrivateIteratorBase<cnemap_t> {
public:
    DLLLOCAL qore_class_constant_iterator(const qore_class_private& qc)
            : PrivateIteratorBase<cnemap_t>(qc.constlist.cnemap) {
    }

    //! returns the constant
    DLLLOCAL const QoreExternalConstant* get() const {
        assert(valid());
        return reinterpret_cast<const QoreExternalConstant*>(i->second);
    }
};

QoreClassConstantIterator::QoreClassConstantIterator(const QoreClass& cls)
    : priv(new qore_class_constant_iterator(*qore_class_private::get(cls))) {
}

QoreClassConstantIterator::~QoreClassConstantIterator() = default;

bool QoreClassConstantIterator::next() {
    return priv->next();
}

bool QoreClassConstantIterator::valid() const {
    return priv->valid();
}

const QoreExternalConstant& QoreClassConstantIterator::get() const {
    return *priv->get();
}

class qore_class_member_iterator_private : public PrivateMemberIteratorBase<QoreMemberMap, QoreExternalNormalMember> {
public:
    DLLLOCAL qore_class_member_iterator_private(const qore_class_private& obj)
            : PrivateMemberIteratorBase<QoreMemberMap, QoreExternalNormalMember>(obj.members.getList()) {
    }

    DLLLOCAL bool next() {
        if (i == obj.end()) {
            i = obj.begin();
        } else {
            ++i;
        }
        while (i != obj.end() && !i->second->local()) {
            ++i;
        }
        return (i != obj.end());
    }
};

QoreClassMemberIterator::QoreClassMemberIterator(const QoreClass& cls) :
    priv(new qore_class_member_iterator_private(*qore_class_private::get(cls))) {
}

QoreClassMemberIterator::~QoreClassMemberIterator() = default;

bool QoreClassMemberIterator::next() {
    return priv->next();
}

bool QoreClassMemberIterator::valid() const {
    return priv->valid();
}

const QoreExternalNormalMember& QoreClassMemberIterator::getMember() const {
    return priv->getMember();
}

const char* QoreClassMemberIterator::getName() const {
    return priv->getName();
}

class qore_class_static_member_iterator_private
        : public PrivateMemberIteratorBase<QoreVarMap, QoreExternalStaticMember> {
public:
    DLLLOCAL qore_class_static_member_iterator_private(const qore_class_private& obj)
            : PrivateMemberIteratorBase<QoreVarMap, QoreExternalStaticMember>(obj.vars.member_list) {
    }
};

QoreClassStaticMemberIterator::QoreClassStaticMemberIterator(const QoreClass& cls) :
    priv(new qore_class_static_member_iterator_private(*qore_class_private::get(cls))) {
}

QoreClassStaticMemberIterator::~QoreClassStaticMemberIterator() = default;

bool QoreClassStaticMemberIterator::next() {
    return priv->next();
}

bool QoreClassStaticMemberIterator::valid() const {
    return priv->valid();
}

const QoreExternalStaticMember& QoreClassStaticMemberIterator::getMember() const {
    return priv->getMember();
}

const char* QoreClassStaticMemberIterator::getName() const {
    return priv->getName();
}

class qore_class_hierarchy_iterator {
public:
    DLLLOCAL qore_class_hierarchy_iterator(const qore_class_private& qc) : qc(qc),
            // the ancestors as they are when the iteration starts (qore#7614)
            v(qc.scl ? qc.scl->sml.view() : BCSMList::View(nullptr, 0)), i(v.end()) {
    }

    DLLLOCAL bool next() {
        if (!qc.scl) {
            if (do_class) {
                do_class = false;
                return false;
            }
            do_class = true;
            return true;
        }
        if (i == v.end()) {
            if (do_class) {
                do_class = false;
                return false;
            }
            i = v.begin();
        } else {
            ++i;
            if (i == v.end()) {
                if (!do_class) {
                    do_class = true;
                    return true;
                }
            }

        }
        return i != v.end();
    }

    DLLLOCAL const QoreClass& get() const {
        if (do_class) {
            return *qc.cls;
        }
        assert(valid());
        return *i->first;
    }

    DLLLOCAL bool valid() const {
        return do_class || (qc.scl && i != v.end());
    }

    DLLLOCAL bool isVirtual() const {
        if (do_class) {
            return false;
        }
        assert(valid());
        return i->second;
    }

private:
    const qore_class_private& qc;
    BCSMList::View v;
    BCSMList::const_iterator i;
    bool do_class = false;
};

QoreClassHierarchyIterator::QoreClassHierarchyIterator(const QoreClass& cls)
        : priv(new qore_class_hierarchy_iterator(*qore_class_private::get(cls))) {
}

QoreClassHierarchyIterator::~QoreClassHierarchyIterator() = default;

bool QoreClassHierarchyIterator::next() {
    return priv->next();
}

bool QoreClassHierarchyIterator::valid() const {
    return priv->valid();
}

const QoreClass& QoreClassHierarchyIterator::get() const {
    return priv->get();
}

bool QoreClassHierarchyIterator::isVirtual() const {
    return priv->isVirtual();
}

class qore_class_destructor_hierarchy_iterator {
public:
    DLLLOCAL qore_class_destructor_hierarchy_iterator(const qore_class_private* qc) : qc(qc),
            // the ancestors as they are when the iteration starts (qore#7614)
            v(qc->scl ? qc->scl->sml.view() : BCSMList::View(nullptr, 0)), i(v.rend()) {
    }

    DLLLOCAL bool next() {
        // handle classes with no base classes; in this case there is no base class list to iterate
        if (!qc->scl) {
            if (do_class) {
                do_class = false;
                return false;
            }
            do_class = true;
            return true;
        }
        if (!do_class && i == v.rend()) {
            do_class = true;
            return true;
        }
        if (do_class) {
            do_class = false;
        }

        if (i == v.rend()) {
            i = v.rbegin();
        } else {
            ++i;
        }
        return i != v.rend();
    }

    DLLLOCAL const QoreClass* get() const {
        if (do_class) {
            return qc->cls;
        }
        assert(valid());
        return i->first;
    }

    DLLLOCAL bool valid() const {
        return do_class || (qc->scl && i != v.rend());
    }

    DLLLOCAL bool isVirtual() const {
        if (do_class) {
            return false;
        }
        assert(valid());
        return i->second;
    }

private:
    const qore_class_private* qc;
    BCSMList::View v;
    BCSMList::const_reverse_iterator i;
    bool do_class = false;
};

QoreClassDestructorHierarchyIterator::QoreClassDestructorHierarchyIterator(const QoreClass* cls) : priv(new qore_class_destructor_hierarchy_iterator(qore_class_private::get(*cls))) {
}

QoreClassDestructorHierarchyIterator::~QoreClassDestructorHierarchyIterator() {
    delete priv;
}

bool QoreClassDestructorHierarchyIterator::next() {
    return priv->next();
}

bool QoreClassDestructorHierarchyIterator::valid() const {
    return priv->valid();
}

const QoreClass* QoreClassDestructorHierarchyIterator::get() const {
    return priv->get();
}

bool QoreClassDestructorHierarchyIterator::isVirtual() const {
    return priv->isVirtual();
}

bool MethodFunctionBase::hasInheritedPublicVariant() const {
    // a method has the variants of the methods of the same name of its ancestors (the inherited variants of the
    // language documentation); one of them that is public, on a public path, and that no variant of the method itself
    // overrides with the same signature, can be called from outside the class hierarchy: a private variant of the
    // same signature overrides it (qore#6062)
    for (IList::const_iterator i = ilist.begin() + 1, e = ilist.end(); i != e; ++i) {
        if (i->access() != Public) {
            continue;
        }
        const VList& ancestor_variants = static_cast<const MethodFunctionBase*>(i->func)->vlist;
        for (vlist_t::const_iterator vi = ancestor_variants.begin(), ve = ancestor_variants.end(); vi != ve; ++vi) {
            const MethodFunctionBase* af = static_cast<const MethodFunctionBase*>(i->func);
            ClassAccess va = METHVB_const(*vi)->getAccess();
            // the access of the variant in the ancestor's method (qore#7277)
            if (af->hasImplementedVariantAccess()) {
                va = af->getVariantAccess(*vi, va);
            }
            if (va != Public) {
                continue;
            }
            const AbstractFunctionSignature* vs;
            if (QoreFunction::parseCompareResolvedSignature(vlist, (*vi)->getSignature(), vs)
                    != QTI_IDENT) {
                return true;
            }
        }
    }
    return false;
}
