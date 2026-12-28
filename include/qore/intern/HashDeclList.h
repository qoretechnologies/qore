/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    HashDeclList.h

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

#ifndef _QORE_INTERN_HASHDECLLIST_H

#define _QORE_INTERN_HASHDECLLIST_H

#include <cstdlib>
#include <cstring>
#include <vector>

// we use a vector map as the number of hashdecls is generally relatively small
#include <qore/vector_map>
typedef vector_map_t<const char*, TypedHashDecl*> hm_qth_t;
/*
#ifdef HAVE_QORE_HASH_MAP
#include <qore/hash_map_include.h>
#include "qore/intern/xxhash.h"

typedef HASH_MAP<const char*, TypedHashDecl*, qore_hash_str, eqstr> hm_qth_t;
#else
#include <map>
typedef std::map<const char*, TypedHashDecl*, ltstr> hm_qth_t;
#endif
*/

class QoreNamespaceList;
class typed_hash_decl_private;

class HashDeclListIterator;
class ConstHashDeclListIterator;

//! The parent that a hashdecl gets once the hashdecls that a merge adds are in its list (qore#9292)
/** Holds a reference to the parent, and to the parent that the hashdecl had after apply(), which is released when the
    object is destroyed
*/
class HashDeclParentUpdate {
public:
    //! references \a parent, whose path is the one that \a hd has for its parent
    DLLLOCAL HashDeclParentUpdate(TypedHashDecl* hd, const TypedHashDecl* parent);
    DLLLOCAL HashDeclParentUpdate(HashDeclParentUpdate&& old) noexcept;
    DLLLOCAL ~HashDeclParentUpdate();
    HashDeclParentUpdate(const HashDeclParentUpdate&) = delete;
    HashDeclParentUpdate& operator=(const HashDeclParentUpdate&) = delete;
    HashDeclParentUpdate& operator=(HashDeclParentUpdate&&) = delete;

    //! gives the hashdecl its parent
    DLLLOCAL void apply() noexcept;

private:
    TypedHashDecl* hd;
    const TypedHashDecl* parent;
};

class HashDeclList {
    friend class HashDeclListIterator;
    friend class ConstHashDeclListIterator;

private:
    hm_qth_t hm;        // hash_map for name lookups

    DLLLOCAL void deleteAll();

    DLLLOCAL void remove(hm_qth_t::iterator i);

    DLLLOCAL void addInternal(TypedHashDecl* ot);

    //! Adds a new copy of a hashdecl, which the list owns; the copy is released if it cannot be added
    DLLLOCAL void addCopy(TypedHashDecl* hd);

public:
    DLLLOCAL HashDeclList() {}
    DLLLOCAL ~HashDeclList();
    DLLLOCAL HashDeclList(const HashDeclList& old, const QoreParseOptions& po, qore_ns_private* ns);

    //! Adds copies of the exported hashdecls of \a old for the namespace \a ns that neither this list nor \a target
    //! has (qore#9292)
    /** see ConstantList::mergeUserPublic()

        @param old the hashdecls of the module's namespace
        @param ns the namespace of \a target
        @param target the list that the copies are moved to by takeMerged()
        @param parents the parents that hashdecls of \a target get when the copies are moved, for
        HashDeclParentUpdate::apply()
    */
    DLLLOCAL void mergeUserPublic(const HashDeclList& old, qore_ns_private* ns, const HashDeclList& target,
            std::vector<HashDeclParentUpdate>& parents);

    //! Makes room for the hashdecls of \a merged, so that takeMerged() cannot fail; can throw std::bad_alloc
    DLLLOCAL void reserveMerged(const HashDeclList& merged);

    //! Moves the hashdecls of \a merged, none of which the list has, to the list; reserveMerged() must have been
    //! called
    DLLLOCAL void takeMerged(HashDeclList& merged) noexcept;

    // returns the number of hashdecls imported
    DLLLOCAL int importSystemHashDecls(const HashDeclList& source, qore_ns_private* ns, ExceptionSink* xsink);

    DLLLOCAL int add(TypedHashDecl* ot);

    DLLLOCAL TypedHashDecl* find(const char* name);
    DLLLOCAL const TypedHashDecl* find(const char* name) const;

    DLLLOCAL int parseInit();

    DLLLOCAL void reset();

    //! Invalidates the parent-namespace back-pointer of every hashdecl declared by the namespace
    /** Called from qore_ns_private::purge() before the list drops its references; see
        QoreClassList::namespaceDeleted().
    */
    DLLLOCAL void namespaceDeleted(const qore_ns_private* ns);
    //! Takes a hashdecl out of the list, if the list has it, and adds it with its reference to \a removed
    DLLLOCAL void parseTake(const char* name, std::vector<TypedHashDecl*>& removed);

    DLLLOCAL void assimilate(HashDeclList& n, qore_ns_private& ns,
        std::vector<std::string>* pending_names = nullptr);
    //! Merges the hashdecls of a namespace that is added at run time (qore_ns_private::runtimeAssimilate())
    /** No parse is running: a declaration that conflicts with one of the namespace is not added, but left in \a n,
        which is kept with the namespace (qore_ns_private::retained_ns), and no parse error is raised (qore#7530)
    */
    DLLLOCAL void runtimeAssimilate(HashDeclList& n, qore_ns_private& ns);
    DLLLOCAL QoreHashNode* getInfo();

    DLLLOCAL bool empty() const {
        return hm.empty();
    }

    DLLLOCAL size_t size() const {
        return hm.size();
    }

    //! Updates parentHashDecl pointers after copying to point to hashdecls in this list
    /** Phase 1 of parent pointer resolution - handles same-namespace parents only.
        This is safe to call during namespace copy construction because it only looks
        up parents in this HashDeclList, not in the broader namespace tree.

        Cross-namespace parents are resolved later by resolveExternalParentHashDecls()
        after the entire namespace tree is constructed.

        @note Classes use a different mechanism (new_copy pointers) and don't need
        cross-namespace resolution because parent classes in other namespaces
        (system/module classes) live in persistent namespaces.
    */
    DLLLOCAL void updateLocalParentPointers();

    //! Returns the hashdecl of this list that is the parent of the given hashdecl by its path, or nullptr
    DLLLOCAL const TypedHashDecl* findLocalParent(const typed_hash_decl_private* hdp) const;

    //! Resolves cross-namespace parent hashdecl pointers using the root namespace
    /** Phase 2 of parent pointer resolution - handles cross-namespace parents.
        This must be called after the entire namespace tree is constructed, as it
        uses getRoot() to traverse the namespace tree.

        This resolves cases where a hashdecl inherits from a parent in a different
        namespace. After copy, the parent pointer may reference the source tree;
        this method updates it to reference the equivalent hashdecl in the new tree.

        @param root the root namespace to use for lookups
    */
    DLLLOCAL void resolveExternalParentHashDecls(qore_root_ns_private* root);
};

class HashDeclListIterator {
protected:
    hm_qth_t& hd;
    hm_qth_t::iterator i;

public:
    DLLLOCAL HashDeclListIterator(HashDeclList& n_hd) : hd(n_hd.hm), i(hd.end()) {
    }

    DLLLOCAL bool next() {
        if (i == hd.end()) {
            i = hd.begin();
        } else {
            ++i;
        }
        return i != hd.end();
    }

    DLLLOCAL const char* getName() const {
        return i->first;
    }

    DLLLOCAL TypedHashDecl* get() const {
        return i->second;
    }

    DLLLOCAL bool isPublic() const;

    DLLLOCAL bool isUserPublic() const;
};

class ConstHashDeclListIterator {
protected:
    const hm_qth_t& hd;
    hm_qth_t::const_iterator i;

public:
    DLLLOCAL ConstHashDeclListIterator(const HashDeclList& n_hd) : hd(n_hd.hm), i(hd.end()) {
    }

    DLLLOCAL bool next() {
        if (i == hd.end()) {
            i = hd.begin();
        } else {
            ++i;
        }
        return i != hd.end();
    }

    DLLLOCAL const char* getName() const {
        return i->first;
    }

    DLLLOCAL const TypedHashDecl* get() const {
        return i->second;
    }

    DLLLOCAL bool isPublic() const;

    DLLLOCAL bool isUserPublic() const;
};

#endif
