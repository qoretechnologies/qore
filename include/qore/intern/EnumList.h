/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    EnumList.h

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

#ifndef _QORE_INTERN_ENUMLIST_H

#define _QORE_INTERN_ENUMLIST_H

#include <qore/safe_dslist>
#include <qore/hash_map_include.h>
#include <qore/QoreEnumDecl.h>

#include <string>

// forward declarations
class qore_ns_private;

typedef HASH_MAP<const char*, QoreEnumDecl*, qore_hash_str, eqstr> hm_qen_t;

class EnumListIterator;
class ConstEnumListIterator;

class EnumList {
    friend class EnumListIterator;
    friend class ConstEnumListIterator;

private:
    hm_qen_t hm;        // hash_map for name lookups

    DLLLOCAL void deleteAll();

    DLLLOCAL void remove(hm_qen_t::iterator i);

    DLLLOCAL void addInternal(QoreEnumDecl* ed);

    //! Adds a new copy of an enum, which the list owns; the copy is released if it cannot be added
    DLLLOCAL void addCopy(QoreEnumDecl* ed);

public:
    DLLLOCAL EnumList() {}
    DLLLOCAL ~EnumList();
    DLLLOCAL EnumList(const EnumList& old, const QoreParseOptions& po, qore_ns_private* ns);

    //! Adds copies of the exported enums of \a old for the namespace \a ns that neither this list nor \a target has
    /** see ConstantList::mergeUserPublic() (qore#9292)
    */
    DLLLOCAL void mergeUserPublic(const EnumList& old, qore_ns_private* ns, const EnumList& target);

    //! Makes room for the enums of \a merged, so that takeMerged() cannot fail; can throw std::bad_alloc
    DLLLOCAL void reserveMerged(const EnumList& merged);

    //! Moves the enums of \a merged, none of which the list has, to the list; reserveMerged() must have been called
    DLLLOCAL void takeMerged(EnumList& merged) noexcept;

    //! Copies the system enums of \a source that the list does not have; returns the number of enums imported
    DLLLOCAL int importSystemEnums(const EnumList& source, qore_ns_private* ns, ExceptionSink* xsink);

    DLLLOCAL int add(QoreEnumDecl* ed);

    //! returns the enums with their names in the order in which they were declared (issue #7171)
    DLLLOCAL std::vector<std::pair<const char*, QoreEnumDecl*>> getInDeclarationOrder() const;

    DLLLOCAL QoreEnumDecl* find(const char* name);
    DLLLOCAL const QoreEnumDecl* find(const char* name) const;

    DLLLOCAL int parseInit();

    DLLLOCAL void reset();
    DLLLOCAL void namespaceDeleted(const qore_ns_private* ns);
    //! Takes an enum out of the list, if the list has it, and adds it with its reference to \a removed
    DLLLOCAL void parseTake(const char* name, std::vector<QoreEnumDecl*>& removed);

    //! Moves the enums that a parse declares in a namespace to the namespace's list
    /** A public enum that an imported namespace inherited from the parent Program and that the parse declares again
        as public is kept; it is exported by the Program from then on, as its own declaration (qore#8948)

        @param n the list of the enums declared
        @param ns the namespace that the enums are added to
        @param pending_names the names of the enums added, for the rollback of the parse
        @param pending_exports the names of the inherited enums that are exported from then on, for the rollback of
        the parse
    */
    DLLLOCAL void assimilate(EnumList& n, qore_ns_private& ns,
        std::vector<std::string>* pending_names = nullptr, std::vector<std::string>* pending_exports = nullptr);
    //! Merges the enums of a namespace that is added at run time (qore_ns_private::runtimeAssimilate())
    /** No parse is running: a declaration that conflicts with one of the namespace is not added, but left in \a n,
        which is kept with the namespace (qore_ns_private::retained_ns), and no parse error is raised (qore#7530)
    */
    DLLLOCAL void runtimeAssimilate(EnumList& n, qore_ns_private& ns);
    DLLLOCAL QoreHashNode* getInfo();

    DLLLOCAL bool empty() const {
        return hm.empty();
    }

    DLLLOCAL size_t size() const {
        return hm.size();
    }
};

class EnumListIterator {
protected:
    //! the enums with their names, in the order in which they were declared (issue #7171)
    std::vector<std::pair<const char*, QoreEnumDecl*>> v;
    size_t i = 0;
    bool started = false;

public:
    DLLLOCAL EnumListIterator(EnumList& n_hd) : v(n_hd.getInDeclarationOrder()) {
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

    DLLLOCAL const char* getName() const {
        assert(started && i < v.size());
        return v[i].first;
    }

    DLLLOCAL QoreEnumDecl* get() const {
        assert(started && i < v.size());
        return v[i].second;
    }

    DLLLOCAL bool isPublic() const;

    DLLLOCAL bool isUserPublic() const;
};

class ConstEnumListIterator {
protected:
    //! the enums with their names, in the order in which they were declared (issue #7171)
    std::vector<std::pair<const char*, QoreEnumDecl*>> v;
    size_t i = 0;
    bool started = false;

public:
    DLLLOCAL ConstEnumListIterator(const EnumList& n_hd) : v(n_hd.getInDeclarationOrder()) {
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

    DLLLOCAL const char* getName() const {
        assert(started && i < v.size());
        return v[i].first;
    }

    DLLLOCAL const QoreEnumDecl* get() const {
        assert(started && i < v.size());
        return v[i].second;
    }

    DLLLOCAL bool isPublic() const;

    DLLLOCAL bool isUserPublic() const;
};

#endif
