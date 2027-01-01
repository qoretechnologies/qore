/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreClassParentRefs.h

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

#ifndef _QORE_INTERN_QORECLASSPARENTREFS_H

#define _QORE_INTERN_QORECLASSPARENTREFS_H

#include <qore/common.h>
#include <qore/QoreValue.h>

#include <cassert>
#include <unordered_map>
#include <utility>
#include <vector>

class BCSMList;
class ConstantReleaseList;
class ExceptionSink;
class qore_class_private;

//! The references that a Program holds to the constants of classes
struct class_const_holds_t {
    //! class -> number of references
    std::unordered_map<const qore_class_private*, int> counts;
    //! the classes in \a counts in the order in which they were added
    std::vector<const qore_class_private*> classes;

    //! Adds a reference to the constants of \a qc; returns the number of references
    DLLLOCAL int add(const qore_class_private* qc) {
        int& count = counts[qc];
        if (!count) {
            classes.push_back(qc);
        }
        return ++count;
    }

    //! Adds the references that the classes hold to the constants of their parent classes for the Program
    /** A class holds one to those of each parent class until its own constants are released (see
        qore_class_private::holdParentData()): if the Program holds all references to the constants of the class, it
        holds these too

        @return the classes whose constants the Program holds alone, each before its parent classes
    */
    DLLLOCAL std::vector<const qore_class_private*> addParents();
};

//! The references to the parent classes of a class that a Program took from elsewhere
/** A Program that shares or imports a class reaches the constants and the static variables of the parent classes
    through it, also those of parent classes that it does not have itself.  The list of ancestors of the class keeps the
    parent classes, but not their constants and variables, which end with the last reference in
    qore_class_private::const_refs and qore_class_private::data_refs.

    A class that is shared normally holds these references itself (qore_class_private::holdParentData()), and there is
    nothing here.  If it cannot, and for the import copy of a class, the entry of the class in the Program's class list
    holds them for each parent class that no other parent class found holds, and gives them back where it gives back
    those of the class itself.

    The values of the static variables of a parent class are not shared (qore_class_private::var_refs): they are
    released with the data of the Program that declares the class, and an access raises an exception afterwards; the
    variables themselves must exist for this check.

    Static builtin classes are left out, as their data ends with the process.

    The references must be given back with release() before the object is destroyed; the destructor only asserts this,
    so that no reference is given back at a place that depends on how the object is moved.
*/
class QoreClassParentRefs {
public:
    DLLLOCAL QoreClassParentRefs() = default;

    DLLLOCAL QoreClassParentRefs(QoreClassParentRefs&& old) noexcept {
        refs.swap(old.refs);
    }

    DLLLOCAL QoreClassParentRefs& operator=(QoreClassParentRefs&& old) noexcept {
        assert(refs.empty());
        refs.swap(old.refs);
        return *this;
    }

    QoreClassParentRefs(const QoreClassParentRefs&) = delete;
    QoreClassParentRefs& operator=(const QoreClassParentRefs&) = delete;

    DLLLOCAL ~QoreClassParentRefs() {
        assert(refs.empty());
    }

    //! Takes the references to the parent classes of \a cls that are needed to hold the data of all of them
    /** The caller holds a reference to \a cls.  A reference to constants or variables that have been released already
        is not taken.

        @param cls the class
        @param shared true if the entry is one of \a cls itself and holds references to its constants and static
        variables: nothing is taken then if the class holds the data of its parent classes itself; false for an import
        copy of \a cls
        @param xsink as for qore_class_private::deref()

        @throw std::bad_alloc nothing is taken then
    */
    DLLLOCAL void take(const qore_class_private& cls, bool shared, ExceptionSink* xsink);

    //! Returns true if a reference to constants is held
    DLLLOCAL bool holdsConstants() const {
        for (const Ref& r : refs) {
            if (r.consts) {
                return true;
            }
        }
        return false;
    }

    //! Gives back the references to the constants; see qore_class_private::clearConstants()
    DLLLOCAL void clearConstants(ConstantReleaseList& l);
    DLLLOCAL void clearConstants(ExceptionSink* xsink);

    //! Adds the references to constants to \a holds
    DLLLOCAL void countConstantHolds(class_const_holds_t& holds) const;

    //! Appends the values of the constants that clearConstants() would clear to \a l
    //! (see qore_class_private::collectConstantValues())
    DLLLOCAL void collectConstantValues(std::vector<QoreValue>& l, class_const_holds_t& holds) const;

    //! Gives back the references to the static variables; see qore_class_private::releaseClassData()
    DLLLOCAL void releaseData(ExceptionSink* xsink);

    //! Gives back all references that are left; \a xsink as for qore_class_private::deref()
    DLLLOCAL void release(ExceptionSink* xsink);

private:
    struct Ref {
        qore_class_private* cls;
        //! true if a reference to the constants is held; see qore_class_private::const_refs
        bool consts;
        //! true if a reference to the static variables is held; see qore_class_private::data_refs
        bool data;
    };

    std::vector<Ref> refs;
};

//! The references to the constants and static variables of the ancestors that a class got after it was in use
/** For the class itself (see qore_class_private::late_parents), unlike QoreClassParentRefs, which is for the entry of a
    class in a class list.  The ancestors themselves are not referenced here: the list of ancestors of the class
    references each of them until the class is deleted; if a list that is built again leaves one out, the reference to
    its data is given up as well (dropMissing()).  A reference to them here would
    have to be one of those that the class holds as the owner of its types (QoreTypeOwner::getTypeOwnerHeldRefs()),
    which are released with the class when it is retired, or given up while only the members of its group hold it, so
    that nothing else may release them.

    All functions are called with the lock of the registry of ancestries, or when no other thread can complete the
    class any more.  The references must be given back with release() while the class still has the list of ancestors
    that references the classes.
*/
class QoreClassLateParentRefs {
public:
    DLLLOCAL QoreClassLateParentRefs() = default;

    QoreClassLateParentRefs(const QoreClassLateParentRefs&) = delete;
    QoreClassLateParentRefs& operator=(const QoreClassLateParentRefs&) = delete;

    DLLLOCAL ~QoreClassLateParentRefs() {
        assert(refs.empty());
    }

    //! Finds the ancestors in \a next, the list that replaces that of \a cls, that are not in the current one
    /** Makes room for them, so that take() cannot fail, and in \a gone, so that dropMissing() cannot; takes no
        reference

        @throw std::bad_alloc nothing is changed then
    */
    DLLLOCAL void prepare(const qore_class_private& cls, const BCSMList& next,
            std::vector<qore_class_private*>& late, QoreClassLateParentRefs& gone);

    //! Takes the references to the data of the classes that prepare() found; allocates nothing
    /** A reference to constants or variables that have been released already is not taken
    */
    DLLLOCAL void take(const std::vector<qore_class_private*>& late) noexcept;

    //! Moves the references for the classes that the new list of ancestors of \a cls does not have to \a gone
    /** A list that is built again can have another class with the same ID, for example an import copy that a parent
        class listed earlier got meanwhile.  The caller releases \a gone without the lock of the registry, as this can
        run code, and before the references of the replaced list, which keep the classes until then.  prepare() has
        made the room
    */
    DLLLOCAL void dropMissing(const qore_class_private& cls, QoreClassLateParentRefs& gone) noexcept;

    //! Gives back all references; exceptions raised by destructors are reported when the last one was given back
    DLLLOCAL void release();

private:
    struct Ref {
        qore_class_private* cls;
        //! true if a reference to the constants is held; see qore_class_private::const_refs
        bool consts;
        //! true if a reference to the static variables is held; see qore_class_private::data_refs
        bool data;
    };

    std::vector<Ref> refs;
};

//! Holds references to parent classes until an entry takes them over, and gives them back otherwise
/** The release allocates nothing if a sink is given (qore#7841)
*/
class QoreClassParentRefsHolder {
public:
    //! see QoreClassParentRefs::take() for the arguments
    DLLLOCAL QoreClassParentRefsHolder(const qore_class_private& cls, bool shared, ExceptionSink* xsink)
            : xsink(xsink) {
        refs.take(cls, shared, xsink);
    }

    DLLLOCAL ~QoreClassParentRefsHolder() {
        refs.release(xsink);
    }

    QoreClassParentRefsHolder(const QoreClassParentRefsHolder&) = delete;
    QoreClassParentRefsHolder& operator=(const QoreClassParentRefsHolder&) = delete;

    //! Returns the references, which the caller takes over
    DLLLOCAL QoreClassParentRefs&& take() noexcept {
        return std::move(refs);
    }

private:
    QoreClassParentRefs refs;
    ExceptionSink* xsink;
};

#endif
