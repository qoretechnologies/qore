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
class QoreTypeOwner;
class qore_class_private;

//! The references that a Program holds to the constants of classes: class -> number of references
typedef std::unordered_map<const qore_class_private*, int> class_const_holds_t;

//! The references to the parent classes of a class that a Program took from elsewhere
/** A Program that shares or imports a class reaches the constants and the static variables of the parent classes
    through it, also those of parent classes that it does not have itself.  The list of ancestors of the class keeps the
    parent classes, but not their constants and variables, which end with the last reference in
    qore_class_private::const_refs and qore_class_private::data_refs.  The entry of the class in the Program's class
    list therefore holds these references for each parent class at every level, and gives them back where it gives back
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

    //! Takes the references to all parent classes of \a cls at every level, each class once
    /** The caller holds a reference to \a cls.  A reference to constants or variables that have been released already
        is not taken.

        @throw std::bad_alloc nothing is taken then
    */
    DLLLOCAL void take(const qore_class_private& cls);

    //! Finds the ancestors in \a next, the list that replaces that of \a cls, that are not in the current one
    /** Makes room for them, so that takeLate() cannot fail; takes no reference

        @throw std::bad_alloc nothing is changed then
    */
    DLLLOCAL void prepareLate(const qore_class_private& cls, const BCSMList& next,
            std::vector<qore_class_private*>& late);

    //! Takes the references to the classes that prepareLate() found; allocates nothing
    DLLLOCAL void takeLate(const std::vector<qore_class_private*>& late) noexcept;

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

    //! Appends the classes referenced to \a owners; see QoreTypeOwner::getTypeOwnerHeldRefs()
    DLLLOCAL void getTypeOwnerHeldRefs(std::vector<QoreTypeOwner*>& owners) const;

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

    //! takes the references to the given classes; there is room for them
    DLLLOCAL void takeRefs(const std::vector<qore_class_private*>& classes) noexcept;
};

//! Holds references to parent classes until an entry takes them over, and gives them back otherwise
/** The release allocates nothing if a sink is given (qore#7841)
*/
class QoreClassParentRefsHolder {
public:
    //! @param xsink as for qore_class_private::deref()
    DLLLOCAL QoreClassParentRefsHolder(const qore_class_private& cls, ExceptionSink* xsink) : xsink(xsink) {
        refs.take(cls);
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
