/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_container_free.h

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

#ifndef _QORE_INTERN_QORE_CONTAINER_FREE_H
#define _QORE_INTERN_QORE_CONTAINER_FREE_H

//! The nesting depth of lists and hashes whose entries are freed recursively
/** A thread's stack may be much smaller than the data it frees, so the entries of more deeply nested lists and
    hashes are freed by a loop with an explicit stack.
*/
#define QORE_CONTAINER_FREE_RECURSION_DEPTH 16

//! The nesting depth of the lists and hashes whose entries this thread is freeing recursively (see
//! qore_container_free_helper)
DLLLOCAL extern constinit thread_local unsigned qore_container_free_depth;

//! Frees the entries of a list or hash whose reference count has reached zero
/** QoreListNode::derefImpl() and QoreHashNode::derefImpl() free their entries themselves while the nesting depth
    of the lists and hashes being freed in the thread is below QORE_CONTAINER_FREE_RECURSION_DEPTH.  A deeper
    container is freed with its nested lists and hashes by a loop, which frees the entries in the same depth-first
    order as the recursion, so that objects are destroyed in the same order.

    A reference to a pseudo-method (RunTimePseudoMethodReferenceNode) holds the value of the method, which can hold
    further such references; it is freed in the same way, as a container with one entry.
*/
class qore_container_free_helper {
public:
    //! Frees the entries of the container unless the caller has to free them recursively
    /** @param container a list, a hash or a reference to a pseudo-method whose reference count has reached zero
        @param xsink for exceptions raised while freeing the entries
    */
    DLLLOCAL qore_container_free_helper(AbstractQoreNode* container, ExceptionSink* xsink);

    DLLLOCAL ~qore_container_free_helper();

    qore_container_free_helper(const qore_container_free_helper&) = delete;
    qore_container_free_helper& operator=(const qore_container_free_helper&) = delete;

    //! Returns true if the caller has to free the entries of the container and finish freeing it
    DLLLOCAL bool freeEntries() const {
        return recursive;
    }

    //! Frees an entry of a list or hash that is being freed
    /** An entry that is a list, a hash or a reference to a pseudo-method and whose reference count reaches zero is freed
        by the loop that frees its container, if any.
    */
    DLLLOCAL static void freeEntry(QoreValue& entry, ExceptionSink* xsink);

private:
    bool recursive;
};

//! The weak reference count of a list or hash (qore#7163)
/** A list or hash holds one weak reference to itself until it is freed.  A weak reference (":=") keeps a freed list
    or hash node allocated, and code can take a reference of its own to it through one of its weak holders (reading
    or copying the weak reference).

    If any weak holder besides the container itself remains when its free starts (QoreListNode::derefImpl(),
    QoreHashNode::derefImpl()), the holders together take one reference to it (\c weak_hold), before its entries are
    freed directly or by free_nested_containers(): a reference taken through a weak holder from then on, also by a
    destructor of an entry, does not bring the count to zero while the holders hold theirs.  The free ends by
    releasing the container's own weak reference, and the last weak holder releases the holders' reference
    (QoreListNode::weakDeref(), QoreHashNode::weakDeref()): the node is then deleted by the release of its last
    reference, whichever that is, with a single counter deciding it.

    Code that holds a reference to a freed container after its weak holders released theirs can give it a weak holder
    again: the weak reference count then rises from zero, and the holders take a reference again
    (QoreListNode::weakRef(), QoreHashNode::weakRef()).

    Without other weak holders, nothing can take a reference to the container, which is deleted when its free ends.
*/
class QoreContainerWeakRefs : public QoreReferenceCounter {
public:
    //! Returns true if weak holders besides the container itself hold a weak reference to it
    DLLLOCAL bool hasHolders() const {
        return references.load() > 1;
    }

    //! Takes a weak reference; returns true if the count was zero (a freed container whose holders released theirs)
    DLLLOCAL bool refFromZero() const {
        return !references.fetch_add(1);
    }
};

#endif
