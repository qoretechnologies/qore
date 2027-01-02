/*
    HashDeclList.cpp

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

#include <qore/Qore.h>
#include "qore/intern/HashDeclList.h"
#include "qore/intern/QoreClassList.h"
#include "qore/intern/QoreNamespaceList.h"
#include "qore/intern/typed_hash_decl_private.h"
#include "qore/intern/QoreNamespaceIntern.h"

#include <cassert>

void HashDeclList::remove(hm_qth_t::iterator i) {
    TypedHashDecl* thd = i->second;
    //printd(5, "hdL::remove() this: %p '%s' (%p)\n", this, hd->getName(), hd);
    hm.erase(i);
    typed_hash_decl_private::get(*thd)->deref();
}

void HashDeclList::deleteAll() {
    for (hm_qth_t::iterator i = hm.begin(), e = hm.end(); i != e; ++i) {
        typed_hash_decl_private::get(*i->second)->deref();
    }

    hm.clear();
}

HashDeclList::~HashDeclList() {
    deleteAll();
}

void HashDeclList::addInternal(TypedHashDecl* hd) {
    //printd(5, "hdL::addInternal() this: %p '%s' (%p)\n", this, hd->getName(), hd);

    assert(!find(hd->getName()));
    hm[hd->getName()] = hd;
}

void HashDeclList::addCopy(TypedHashDecl* hd) {
    try {
        QORE_CLASS_COPY_FAULT_POINT();
        addInternal(hd);
    } catch (...) {
        typed_hash_decl_private::get(*hd)->deref();
        throw;
    }
}

int HashDeclList::add(TypedHashDecl* hd) {
    //printd(5, "hdL::add() this: %p '%s' (%p)\n", this, hd->getName(), hd);
    // issue #3518: ensure that hashdecls always have a namespace set before adding to the namespace hashdecl list
    assert(typed_hash_decl_private::get(*hd)->getNamespace());

    if (find(hd->getName())) {
        return -1;
    }

    hm[hd->getName()] = hd;
    return 0;
}

TypedHashDecl* HashDeclList::find(const char* name) {
    hm_qth_t::iterator i = hm.find(name);
    return i != hm.end() ? i->second : nullptr;
}

const TypedHashDecl* HashDeclList::find(const char* name) const {
    hm_qth_t::const_iterator i = hm.find(name);
    return i != hm.end() ? i->second : nullptr;
}

HashDeclList::HashDeclList(const HashDeclList& old, const QoreParseOptions& po, qore_ns_private* ns) {
    // the destructor is not called if the constructor throws, so the hashdecls added are released here
    try {
        for (auto& i : old.hm) {
            //printd(5, "HashDeclList::HashDeclList() this: %p hd: %p '%s' po & PO_NO_INHERIT_USER_HASHDECLS: %s sys: %s pub: %s\n", this, i.second, i.second->getName(), po & PO_NO_INHERIT_USER_HASHDECLS ? "true": "false", i.second->isSystem() ? "true": "false", typed_hash_decl_private::get(*i.second)->isPublic() ? "true": "false");
            if (!i.second->isSystem()) {
                if (po & PO_NO_INHERIT_USER_HASHDECLS
                    || (!typed_hash_decl_private::get(*i.second)->isPublic() && !q_inherit_all_user_code)) {
                    continue;
                }
            } else if (po & PO_NO_INHERIT_SYSTEM_HASHDECLS) {
                continue;
            }

            //printd(5, "HashDeclList::HashDeclList() this: %p copying '%s' %p to target\n", this, i.second->getName(), i.second);
            TypedHashDecl* hd = new TypedHashDecl(*i.second);
            typed_hash_decl_private* p = typed_hash_decl_private::get(*hd);
            p->setNamespaceCopy(ns, *typed_hash_decl_private::get(*i.second));
            // the Program that the namespace is copied into does not export the public user hashdecls that it
            // inherited, as it does not export the classes that it inherited (qore#9051); the copy is the list's own
            if (p->isUserPublic()) {
                p->setInherited();
            }
            addCopy(hd);
        }
        // Update local parent pointers to point to hashdecls in this list (not the source list)
        // Cross-namespace parents will be resolved later by resolveExternalParentHashDecls()
        updateLocalParentPointers();
    } catch (...) {
        deleteAll();
        throw;
    }
}

HashDeclParentUpdate::HashDeclParentUpdate(TypedHashDecl* hd, const TypedHashDecl* parent) : hd(hd), parent(parent) {
    typed_hash_decl_private::get(*parent)->ref();
}

HashDeclParentUpdate::HashDeclParentUpdate(HashDeclParentUpdate&& old) noexcept : hd(old.hd), parent(old.parent) {
    old.parent = nullptr;
}

HashDeclParentUpdate::~HashDeclParentUpdate() {
    if (parent) {
        qore_release_parent_hashdecl(const_cast<typed_hash_decl_private*>(typed_hash_decl_private::get(*parent)));
    }
}

void HashDeclParentUpdate::apply() noexcept {
    typed_hash_decl_private::get(*hd)->swapParentHashDecl(parent);
}

void HashDeclList::reserveMerged(const HashDeclList& merged) {
    // an empty list takes the whole container
    if (!hm.empty() && !merged.hm.empty()) {
        QORE_CLASS_COPY_FAULT_POINT();
        hm.reserveMore(merged.hm.size());
    }
}

void HashDeclList::takeMerged(HashDeclList& merged) noexcept {
    if (hm.empty()) {
        hm.swap(merged.hm);
        return;
    }
    assert(hm.size() + merged.hm.size() <= hm.capacity());
    for (auto& i : merged.hm) {
        assert(!find(i.first));
        hm.append(i);
    }
    merged.hm.clear();
}

void HashDeclList::mergeUserPublic(const HashDeclList& old, qore_ns_private* ns, const HashDeclList& target,
        std::vector<HashDeclParentUpdate>& parents) {
    for (auto& i : old.hm) {
        if (!typed_hash_decl_private::get(*i.second)->isUserPublic()) {
            continue;
        }

        if (target.find(i.first) || find(i.first)) {
            continue;
        }
        TypedHashDecl* hd = new TypedHashDecl(*i.second);
        typed_hash_decl_private::get(*hd)->setNamespace(ns);
        // %requires-merged copies must not be marked public in the receiving
        // program — otherwise a diamond merge fires when the requiring module
        // is itself %require'd elsewhere: the merged copy would be re-merged
        // via the second path while \c orig stays the same as the original
        // source's, but the duplicate-check at scan time still raises
        // \c "duplicate hashdecl" because two paths converge through different
        // intermediate namespaces.  Forcing private here mirrors the historical
        // behavior the codebase relied on (the copy ctor used to hard-code
        // \c pub=false; now it preserves \c old.pub for explicit
        // \ref Program::importHashDecl() — the merge path enforces the
        // \"default-private\" semantic explicitly).
        if (typed_hash_decl_private::get(*hd)->isPublic()) {
            typed_hash_decl_private::get(*hd)->setPrivate();
        }
        addCopy(hd);
    }
    // Update local parent pointers to point to hashdecls in the target list and in this list (not the source list)
    // Cross-namespace parents will be resolved later by resolveExternalParentHashDecls()
    auto find_parent = [this, &target](const typed_hash_decl_private* hdp) -> const TypedHashDecl* {
        const TypedHashDecl* rv = target.findLocalParent(hdp);
        return rv ? rv : findLocalParent(hdp);
    };
    for (auto& i : hm) {
        typed_hash_decl_private* hdp = typed_hash_decl_private::get(*i.second);
        if (const TypedHashDecl* parent = find_parent(hdp)) {
            QORE_CLASS_COPY_FAULT_POINT();
            hdp->setParentHashDecl(parent);
        }
    }
    // the hashdecls of the target list are not changed until the merge is made
    for (auto& i : target.hm) {
        typed_hash_decl_private* hdp = typed_hash_decl_private::get(*i.second);
        const TypedHashDecl* parent = find_parent(hdp);
        if (parent && parent != hdp->getParentHashDecl()) {
            QORE_CLASS_COPY_FAULT_POINT();
            parents.emplace_back(i.second, parent);
        }
    }
}

int HashDeclList::importSystemHashDecls(const HashDeclList& source, qore_ns_private* ns, ExceptionSink* xsink) {
    int cnt = 0;
    for (auto& i : source.hm) {
        if (i.second->isSystem()) {
            hm_qth_t::const_iterator ci = hm.find(i.second->getName());
            if (ci != hm.end()) {
                // a hashdecl of a binary module that the Program loaded itself, imported from the parent that has
                // the module too, is the hashdecl to import (qore#8863)
                if (qore_import_is_own_module_definition(i.second->getModuleName(), ci->second->getModuleName())) {
                    continue;
                }
                xsink->raiseException("IMPORT-SYSTEM-API-ERROR", "cannot import system hashdecl %s::%s due to the " \
                    "presence of an existing hashdecl with the same name in the target namespace", ns->name.c_str(),
                    ci->second->getName());
                break;
            }
            //printd(5, "HashDeclList::importSystemClasses() this: %p importing %p %s::'%s'\n", this, i->second,
            //  ns->name.c_str(), i->second->getName());
            TypedHashDecl* hd = new TypedHashDecl(*i.second);
            typed_hash_decl_private::get(*hd)->setNamespace(ns);
            addInternal(hd);
            ++cnt;
        }
    }
    // Update local parent pointers to point to hashdecls in this list (not the source list)
    // Cross-namespace parents are resolved by the caller using resolveExternalParentHashDecls()
    updateLocalParentPointers();
    return cnt;
}

int HashDeclList::parseInit() {
    int err = 0;
    // by index: hashdecls can be appended meanwhile, which are initialized already
    for (size_t i = 0, e = hm.size(); i < e; ++i) {
        if (typed_hash_decl_private::get(*((hm.begin() + i)->second))->parseInit() && !err) {
            err = -1;
        }
    }
    return err;
}

void HashDeclList::reset() {
    deleteAll();
}

void HashDeclList::namespaceDeleted(const qore_ns_private* ns) {
    for (auto& i : hm) {
        typed_hash_decl_private::get(*i.second)->namespaceDeleted(ns);
    }
}

void HashDeclList::assimilate(HashDeclList& n, qore_ns_private& ns,
        std::vector<std::string>* pending_names) {
    hm_qth_t::iterator i = n.hm.begin();
    while (i != n.hm.end()) {
        if (ns.classList.find(i->first)) {
            parse_error(*typed_hash_decl_private::get(*i->second)->getParseLocation(), "class '%s' has already " \
                "been defined in namespace '%s'", i->first, ns.name.c_str());
            n.remove(i);
        } else if (ns.hashDeclList.find(i->first)) {
            parse_error(*typed_hash_decl_private::get(*i->second)->getParseLocation(), "hashdecl '%s' has already " \
                "been defined in namespace '%s'", i->first, ns.name.c_str());
            n.remove(i);
        } else if (find(i->first)) {
            parse_error(*typed_hash_decl_private::get(*i->second)->getParseLocation(), "hashdecl '%s' is already " \
                "pending in namespace '%s'", i->first, ns.name.c_str());
            n.remove(i);
        } else {
            //printd(5, "HashDeclList::assimilate() this: %p adding: %p '%s::%s'\n", this, i->second, ns.name.c_str(),
            //  i->second->getName());

            // "move" data to new list
            hm[i->first] = i->second;
            typed_hash_decl_private::get(*(i->second))->setNamespace(&ns);
            // track the new hashdecl name for rollback support
            if (pending_names) {
                pending_names->push_back(i->first);
            }
            n.hm.erase(i);
        }
        i = n.hm.begin();
    }
}

void HashDeclList::runtimeAssimilate(HashDeclList& n, qore_ns_private& ns) {
    // the hashdecls that are added; one that conflicts with a declaration of the namespace stays in the list that is
    // merged, which is kept with the namespace that was added, as the other declarations of that namespace can use its
    // type (qore_ns_private::runtimeAssimilate(), qore#7530)
    std::vector<const char*> added;
    for (hm_qth_t::iterator i = n.hm.begin(), e = n.hm.end(); i != e; ++i) {
        if (!ns.classList.find(i->first) && !ns.hashDeclList.find(i->first) && !find(i->first)) {
            added.push_back(i->first);
        }
    }
    for (const char* name : added) {
        hm_qth_t::iterator i = n.hm.find(name);
        assert(i != n.hm.end());
        TypedHashDecl* hd = i->second;
        n.hm.erase(i);
        // "move" data to new list
        hm[hd->getName()] = hd;
        typed_hash_decl_private::get(*hd)->setNamespace(&ns);
    }
}

bool HashDeclListIterator::isPublic() const {
    return typed_hash_decl_private::get(*i->second)->isPublic();
}

bool HashDeclListIterator::isUserPublic() const {
    return typed_hash_decl_private::get(*i->second)->isUserPublic();
}

bool ConstHashDeclListIterator::isPublic() const {
    return typed_hash_decl_private::get(*i->second)->isPublic();
}

bool ConstHashDeclListIterator::isUserPublic() const {
    return typed_hash_decl_private::get(*i->second)->isUserPublic();
}

void HashDeclList::parseTake(const char* name, std::vector<TypedHashDecl*>& removed) {
    hm_qth_t::iterator i = hm.find(name);
    if (i != hm.end()) {
        removed.push_back(i->second);
        hm.erase(i);
    }
}

const TypedHashDecl* HashDeclList::findLocalParent(const typed_hash_decl_private* hdp) const {
    // parent_path contains the full namespace path (e.g., "DataProvider::DisplayDescInfo")
    const char* parent_path = hdp->getParentHashDeclName();
    if (!parent_path) {
        return nullptr;
    }
    // Extract the simple name from the full path for local lookup
    // The hashDeclList uses simple names as keys
    const char* simple_name = strrchr(parent_path, ':');
    simple_name = simple_name ? simple_name + 1 : parent_path;

    // Look up the parent by simple name in this list
    const TypedHashDecl* parent = find(simple_name);
    // Verify the full path matches to avoid name collisions
    // Only use it if this is actually the same hashdecl (same namespace path)
    return parent && !strcmp(parent_path, typed_hash_decl_private::get(*parent)->getPath()) ? parent : nullptr;
}

void HashDeclList::updateLocalParentPointers() {
    for (auto& i : hm) {
        typed_hash_decl_private* hdp = typed_hash_decl_private::get(*i.second);
        if (const TypedHashDecl* new_parent = findLocalParent(hdp)) {
            hdp->setParentHashDecl(new_parent);
        }
        // If parent not found locally or path doesn't match, keep the original pointer.
        // Cross-namespace parents will be resolved by resolveExternalParentHashDecls()
        // after the entire namespace tree is constructed.
    }
}

void HashDeclList::resolveExternalParentHashDecls(qore_root_ns_private* root) {
    assert(root);
    for (auto& i : hm) {
        typed_hash_decl_private* hdp = typed_hash_decl_private::get(*i.second);
        const char* parent_path = hdp->getParentHashDeclName();
        if (parent_path) {
            // Check if the current parent pointer needs to be resolved
            const TypedHashDecl* current_parent = hdp->getParentHashDecl();
            bool needs_resolution = false;

            if (!current_parent) {
                // Parent pointer is null but parent name is set - needs resolution
                needs_resolution = true;
            } else {
#ifdef DEBUG
                // the namespace of the parent is read next (qore#8591)
                qore_decl_path_test_hook(hdp->getName(), 17);
#endif
                // the parent can be a hashdecl of another Program (a copy imported from it keeps its parent), which
                // destroys its namespace tree in another thread when it is deleted: the root of the parent's namespace
                // is read under the lock that the root namespace of that Program takes to clear the namespace before
                // the tree is destroyed (qore#8591); a parent whose namespace has been cleared is not in this tree
                bool other_tree = true;
                typed_hash_decl_private::get(*current_parent)->withNamespaceLocked(
                    [&other_tree, root, hdp](const qore_ns_private& n) {
#ifdef DEBUG
                        // the namespace of the parent has been read, and its root is read next (qore#8591)
                        qore_decl_path_test_hook(hdp->getName(), 18);
#endif
                        other_tree = n.getRoot() != root;
                    });
                if (other_tree) {
                    // Parent is in a different namespace tree - needs resolution
                    needs_resolution = true;
                }
            }

            if (needs_resolution) {
                // Look up the parent by full path in our namespace tree
                const qore_ns_private* found_ns = nullptr;
                const TypedHashDecl* new_parent = qore_root_ns_private::runtimeFindHashDeclByPath(
                    *root->rns, parent_path, found_ns);
                if (new_parent) {
                    hdp->setParentHashDecl(new_parent);
                }
                // If not found in our tree, keep the original pointer (if any).
                // This can happen for cross-program references where the parent
                // is in a different Program (e.g., a module's namespace).
            }
        }
    }
}
