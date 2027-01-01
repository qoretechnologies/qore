/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreClassList.h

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

#ifndef _QORE_QORECLASSLIST_H

#define _QORE_QORECLASSLIST_H

#include <qore/common.h>

#include <qore/QoreClass.h>

#include "qore/intern/QoreClassParentRefs.h"

#include <cstdlib>
#include <cstring>

//! An entry of a class list, with the references to the data of the class that the Program owning the list holds
/** The references are given back with release(); an entry can only be moved, which leaves one without a class
*/
struct cl_rec_t {
    QoreClass* cls = nullptr;
    bool priv = false;
    //! true if the entry holds a reference to the class's constants; see qore_class_private::const_refs
    bool consts = true;
    //! true if the entry holds a reference to the values of the class's static variables; see qore_class_private::var_refs
    bool vars = true;
    //! true if the entry holds a reference to the class's static variables; see qore_class_private::data_refs
    bool data = true;
    //! the references to the parent classes, if the class is not declared by the owner of the list
    QoreClassParentRefs parents;

    DLLLOCAL cl_rec_t() {
    }

    DLLLOCAL cl_rec_t(QoreClass* c, bool p, bool v = true) : cls(c), priv(p), vars(v) {
    }

    DLLLOCAL cl_rec_t(cl_rec_t&& old) noexcept : cls(old.cls), priv(old.priv), consts(old.consts), vars(old.vars),
            data(old.data), parents(std::move(old.parents)) {
        old.cls = nullptr;
    }

    //! the entry must not have a class
    DLLLOCAL cl_rec_t& operator=(cl_rec_t&& old) noexcept {
        assert(!cls);
        cls = old.cls;
        priv = old.priv;
        consts = old.consts;
        vars = old.vars;
        data = old.data;
        parents = std::move(old.parents);
        old.cls = nullptr;
        return *this;
    }

    cl_rec_t(const cl_rec_t&) = delete;
    cl_rec_t& operator=(const cl_rec_t&) = delete;

    //! Gives back the references to the constants of the class and of its parent classes, if the entry holds them
    DLLLOCAL void clearConstants(ConstantReleaseList& l);
    DLLLOCAL void clearConstants(ExceptionSink* xsink);

    //! Gives back all references that are left, the ones to the class first; the entry has no class afterwards
    /** @param xsink as for qore_class_private::deref()
    */
    DLLLOCAL void release(ExceptionSink* xsink = nullptr);
};

// we use a vector map as the number of classes is generally relatively small
//#include <qore/vector_map>
//typedef vector_map_t<const char*, cl_rec_t> hm_qc_t;

///*
#ifdef HAVE_QORE_HASH_MAPX
//#warning compiling with hash_map
#include <qore/hash_map_include.h>
#include "qore/intern/xxhash.h"

typedef HASH_MAP<const char*, cl_rec_t, qore_hash_str, eqstr> hm_qc_t;
#else
#include <map>
typedef std::map<const char*, cl_rec_t, ltstr> hm_qc_t;
#endif
//*/

class QoreNamespaceList;

class ClassListIterator;
class ConstClassListIterator;

class QoreClassList {
    friend class ClassListIterator;
    friend class ConstClassListIterator;

private:
    hm_qc_t hm;        // hash_map for name lookups
    //! set when the constants of the classes have been released; a class added afterwards releases its reference
    bool ns_const : 1;
    //! set when the Program owning the list releases the values of the static variables of its classes
    /** Set when the Program's data is being cleared (see setVarsReleased()), and by clear() and deleteClassData().
        A copy of a class from a list with this flag set does not share the values (see qore_class_private::var_refs),
        nor does a class added to it.
    */
    bool ns_vars : 1;

    //! releases the classes; \a xsink as for qore_class_private::deref()
    DLLLOCAL void deleteAll(ExceptionSink* xsink = nullptr);

    //! adds copies of the classes of \a old to the list (see the copy constructor)
    DLLLOCAL void copyFrom(const QoreClassList& old, const QoreParseOptions& po, ExceptionSink& xsink);

    //! releases the references of a class added to the list after its data was released
    /** A class can be added while the Program's data is released or afterwards (by a runtime module load in a
        destructor, for example): its references to the constants and to the values of the static variables are then
        released here, as the list no longer releases them; its reference to the static variables (data_refs) is
        released with the rest of the list's
    */
    DLLLOCAL void releaseAdded(cl_rec_t& rec);

    //! inserts the entry of a copy of a class, which then holds the copy; can throw std::bad_alloc before that
    /** The entry takes over the copy's reference to the values, if it has one (see
        qore_class_private::takeWrapperVarRef()); the caller then calls finishInternal() with it

        @param ot the copy
        @param priv the entry's flag
        @param xsink the sink of the release of the references to the parent classes if the entry cannot be inserted
    */
    DLLLOCAL cl_rec_t& insertInternal(QoreClass* ot, bool priv, ExceptionSink& xsink);

    //! finishes adding a copy with insertInternal(); \a vars is true if the copy may share the values of its static
    //! variables, or the entry releases its reference to them at once; can throw std::bad_alloc
    DLLLOCAL void finishInternal(cl_rec_t& rec, bool vars);

    //! returns true if a copy of the class in the given entry of this list may share the values of its static variables
    /** see qore_class_private::var_refs
    */
    DLLLOCAL bool sharesVars(const cl_rec_t& rec) const;

public:
    DLLLOCAL QoreClassList() : ns_const(false), ns_vars(false) {}
    DLLLOCAL ~QoreClassList();
    DLLLOCAL QoreClassList(const QoreClassList& old, const QoreParseOptions& po, qore_ns_private* ns);

    //! adds copies of the public user classes of \a old that \a src, the namespace whose class list \a old is,
    //! exports (see qore_ns_private::isExportedClass()) and that neither this list nor \a target has (qore#9292)
    /** see ConstantList::mergeUserPublic(); the copies are added as they would be to \a target, whose data can have
        been released

        @param old the classes of the module's namespace
        @param src the module's namespace, or nullptr to add also the classes that it does not export
        @param target the list that the copies are moved to by takeMerged()
        @param xsink the sink of the release of a copy that cannot be added, made before any copy (qore#7841)
    */
    DLLLOCAL void mergeUserPublic(const QoreClassList& old, const qore_ns_private* src, const QoreClassList& target,
            ExceptionSink& xsink);

    //! moves the classes of \a merged, none of which the list has, to the list (qore#9292)
    DLLLOCAL void takeMerged(QoreClassList& merged) noexcept;

    //! releases the classes of a merge that is not made; allocates nothing, as its sink is given (qore#9292)
    DLLLOCAL void releaseMerged(ExceptionSink& xsink) {
        deleteAll(&xsink);
    }

    DLLLOCAL size_t size() const {
        return hm.size();
    }

    // returns the number of classes imported
    DLLLOCAL int importSystemClasses(const QoreClassList& source, qore_ns_private* ns, ExceptionSink* xsink);

    DLLLOCAL int add(QoreClass* ot);

    //! an entry of the list allocated before the class that it is for is made (see reserve(); qore#7840)
    typedef hm_qc_t::node_type reserved_t;

    //! allocates an entry for a class that addReserved() adds; can throw std::bad_alloc
    /** So that a class can be added after it is made without an allocation that could fail and leave it in no
        container (qore#7840)
    */
    DLLLOCAL reserved_t reserve();

    //! adds a class with an entry allocated by reserve(); the class must not be in the list
    /** Allocates nothing: the entry takes over \a parents, the references to the parent classes of the class, and the
        reference to the values of the static variables that the class holds (see
        qore_class_private::takeWrapperVarRef()).  The caller then calls finishAdd() for the class, which
        can raise an exception (std::bad_alloc) when the class is in the list already.
    */
    DLLLOCAL void addReserved(reserved_t&& entry, QoreClass* oc, QoreClassParentRefs&& parents);

    //! finishes adding a class with addReserved(): releases the references of the class that the list does not hold
    //! if the Program's data has been released (see releaseAdded())
    DLLLOCAL void finishAdd(QoreClass& oc);

    //! returns the entry of the class with the given name, or nullptr; for the tests of the debug builds
    DLLLOCAL const cl_rec_t* findEntry(const char* name) const;
    DLLLOCAL QoreClass* find(const char* name);
    DLLLOCAL const QoreClass* find(const char* name) const;
    //! resolves the copies of the classes of a copied namespace (qore_class_private::resolveCopy())
    /** Nothing is resolved if a copy cannot be (qore_class_private::checkResolveCopy(): a class copied while a parent
        class in its hierarchy was still getting base classes; qore#7704)

        @return 0 if the copies were resolved, -1 if \c CLASS-COPY-ERROR was raised
    */
    DLLLOCAL int resolveCopy(ExceptionSink* xsink);
    DLLLOCAL void parseResolveHierarchy();
    DLLLOCAL void parseResolveClassMembers();
    DLLLOCAL int parseInit();
    DLLLOCAL void parseResolveAbstract();
    //! Resets the parse state of the classes; those with pending changes are added to \a changed instead
    DLLLOCAL void parseRollback(std::vector<QoreClass*>& changed);
    //! Takes a class out of the list, if the list has it, and adds its entry with its references to \a removed
    DLLLOCAL void parseTake(const char* name, std::vector<cl_rec_t>& removed);
    DLLLOCAL void parseCommit();
    DLLLOCAL void parseCommitRuntimeInit(ExceptionSink* xsink);
    DLLLOCAL void reset();

    //! Invalidates the parent-namespace back-pointer of every class declared by the given namespace
    /** Called from qore_ns_private::purge() before the list drops its class references, so that a
        class which outlives the namespace does not keep a dangling pointer to it.
    */
    DLLLOCAL void namespaceDeleted(const qore_ns_private* ns);
    //! Moves the classes that a parse declares in a namespace to the namespace's list
    /** A public class that an imported namespace inherited from the parent Program and that the parse declares again
        as public is kept; it is exported by the Program from then on, as its own declaration (qore#8948)

        @param n the list of the classes declared
        @param ns the namespace that the classes are added to
        @param pending_names the names of the classes added, for the rollback of the parse
        @param pending_exports the names of the inherited classes that are exported from then on, for the rollback
        of the parse
    */
    DLLLOCAL void assimilate(QoreClassList& n, qore_ns_private& ns,
        std::vector<std::string>* pending_names = nullptr, std::vector<std::string>* pending_exports = nullptr);

    //! Sets whether a class of the list that the Program inherited or imported is exported by the Program
    /** @param name the name of the class
        @param exported true if the Program exports the class as its own declaration

        @return true if the class is in the list and the setting was changed
    */
    DLLLOCAL bool setExported(const char* name, bool exported);
    //! Merges the classes of a namespace that is added at run time (qore_ns_private::runtimeAssimilate())
    /** No parse is running: a declaration that conflicts with one of the namespace is not added, but left in \a n,
        which is kept with the namespace (qore_ns_private::retained_ns), and no parse error is raised (qore#7530)
    */
    DLLLOCAL void runtimeAssimilate(QoreClassList& n, qore_ns_private& ns);
    DLLLOCAL QoreHashNode* getInfo();

    //DLLLOCAL QoreValue findConstant(const char* cname, const QoreTypeInfo*& typeInfo, bool& found);

    //DLLLOCAL AbstractQoreNode* parseResolveBareword(const QoreProgramLocation* loc, const char* name, const QoreTypeInfo*& typeInfo);

    DLLLOCAL bool empty() const {
        return hm.empty();
    }

    // clears static class vars
    //! releases the static variable values of the classes; \a pgm is the Program owning the list, if any
    DLLLOCAL void clear(ExceptionSink* xsink, const QoreProgram* pgm);
    DLLLOCAL void clearConstants(ConstantReleaseList& l);
    //! Adds the references to constants that the entries of the list hold to \a holds
    DLLLOCAL void countConstantHolds(class_const_holds_t& holds) const;
    //! Appends references to the values of the constants of the classes whose constants clearConstants() would clear
    /** @param l the values
        @param holds the references of all class lists of the Program; see qore_class_private::collectConstantValues()
    */
    DLLLOCAL void collectConstantValues(std::vector<QoreValue>& l, class_const_holds_t& holds) const;
    DLLLOCAL void clearConstants(ExceptionSink* xsink);
    //! releases the class data held by the Program whose namespace is deleted; see qore_class_private::deleteClassData()
    DLLLOCAL void deleteClassData(const QoreProgram* pgm, ExceptionSink* xsink);

    //! appends the values of the static variables of the classes that are not builtin classes to \a rv, referenced,
    //! for the value-aware registration checks of a Program (qore#6948)
    /** Each value is read under the read lock of its variable.

        @return 0 for OK, -1 if a variable keeps its value in the storage of a module, which cannot be read here (the
        Program is then refused: fails closed)

        @throw std::bad_alloc if the list cannot grow
    */
    DLLLOCAL int getStaticVarValuesForCheck(QoreListNode& rv) const;

    //! marks the list as owned by a Program that is releasing the values of the static variables of its classes
    /** Called for all of the Program's class lists before any value is released, so that a Program created from it
        while the values are released (by a destructor) does not share them; see qore_class_private::var_refs
    */
    DLLLOCAL void setVarsReleased() {
        ns_vars = true;
    }

    //! marks the classes of the list whose source Program is \a pgm as closed by its teardown; see
    //! qore_class_private::source_closed
    DLLLOCAL void markSourceClosed(const QoreProgram* pgm);
};

class ClassListIterator {
protected:
    hm_qc_t& cl;
    hm_qc_t::iterator i;

public:
    DLLLOCAL ClassListIterator(QoreClassList& n_cl) : cl(n_cl.hm), i(cl.end()) {
    }

    DLLLOCAL bool next() {
        if (i == cl.end())
            i = cl.begin();
        else
            ++i;
        return i != cl.end();
    }

    DLLLOCAL const char* getName() const {
        return i->first;
    }

    DLLLOCAL QoreClass* get() const {
        return i->second.cls;
    }

    DLLLOCAL bool isPublic() const;

    DLLLOCAL bool isUserPublic() const;
};

class ConstClassListIterator {
protected:
    const hm_qc_t& cl;
    hm_qc_t::const_iterator i;

public:
    DLLLOCAL ConstClassListIterator(const QoreClassList& n_cl) : cl(n_cl.hm), i(cl.end()) {
    }

    DLLLOCAL bool next() {
        if (i == cl.end())
            i = cl.begin();
        else
            ++i;
        return i != cl.end();
    }

    DLLLOCAL const char* getName() const {
        return i->first;
    }

    DLLLOCAL const QoreClass* get() const {
        return i->second.cls;
    }

    DLLLOCAL bool isPublic() const;

    DLLLOCAL bool isUserPublic() const;
};

#endif // _QORE_QORECLASSLIST_H
