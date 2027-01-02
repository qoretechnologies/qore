/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreWeakContainer.h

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

#ifndef _QORE_INTERN_QOREWEAKCONTAINER_H

#define _QORE_INTERN_QOREWEAKCONTAINER_H

#include "qore/Qore.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreHashNodeIntern.h"

//! returns true if a holder of the list \a l that needs a view of it that does not change must take a copy of it
/** A reference is enough for such a view only as long as every change of the container makes a copy of it first, as a
    change of a container with more than one holder does.  This is not so for a container that a weak reference
    designates: true is returned if the container
    - is designated by a weak reference now (weakShared()), or
    - was ever pinned (isPinned()), also when no weak reference to it exists any more, as the mark is never cleared.  A
      weak assignment does not designate such a container as it is while something else holds it
      (qore_weak_source_container(), LValueHelper::pinWeakSource()); the copy keeps the view right without relying on
      that at each place that makes a weak reference.

    The caller takes a reference to the container before the call and keeps it for as long as it uses the view: when
    false is returned, a weak assignment made later in any thread finds the container shared and designates another
    one.

    Both tests are needed: a weak assignment in another thread raises the count of the weak references before it reads
    the reference count of the container, and pins the container after that, so the count can be seen when the pin is
    not made yet.  A pin made before is seen because the caller read its reference under the lock of the variable or
    object that holds the container, which a weak assignment from there holds for writing until the container is
    pinned, or through a weak reference, which is made after the pin.

    That no weak reference to any container exists in the process (qore_weak_container_holders) is not sufficient to
    leave out the tests, as the second one does not depend on it.
*/
DLLLOCAL inline bool qore_stable_view_needs_copy(const QoreListNode& l) {
    return qore_list_private::weakShared(l) || qore_list_private::isPinned(l);
}

//! returns true if a holder of the hash \a h that needs a view of it that does not change must take a copy of it
/** See qore_stable_view_needs_copy(const QoreListNode&)
*/
DLLLOCAL inline bool qore_stable_view_needs_copy(const QoreHashNode& h) {
    return qore_hash_private::weakShared(h) || qore_hash_private::isPinned(h);
}

//! returns true if \a v is a list or a hash, also one held through an opaque reference, that a holder that needs a view
//! of it that does not change must take a copy of; false for a value of any other type
/** See qore_stable_view_needs_copy(const QoreListNode&)
*/
DLLLOCAL inline bool qore_stable_view_needs_copy(const QoreValue& v) {
    switch (v.getType()) {
        case NT_LIST:
            return qore_stable_view_needs_copy(*v.get<const QoreListNode>());
        case NT_HASH:
            return qore_stable_view_needs_copy(*v.get<const QoreHashNode>());
        default:
            return false;
    }
}

#endif
