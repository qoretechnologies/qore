/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    WeakListReferenceNode.h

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

#ifndef _QORE_INTERN_WEAKLISTREFERENCENODE_H

#define _QORE_INTERN_WEAKLISTREFERENCENODE_H

class WeakListReferenceNode : public AbstractQoreNode {
public:
    //! \a sandbox_made: true if the weak reference is made from another one that code that a sandbox governs made
    /** \a counted: false if the weak reference is counted as one that designates the list only from startCount() on
    */
    DLLLOCAL WeakListReferenceNode(QoreListNode* l, bool sandbox_made = false, bool counted = true)
            : AbstractQoreNode(NT_WEAKREF_LIST, false, true), l(l),
            sandbox_made(sandbox_made || qore_weak_reference_by_sandbox()), counted(counted) {
        l->weakRef();
        if (counted) {
            qore_weak_holder(l, 1);
        }
    }

    DLLLOCAL WeakListReferenceNode(const WeakListReferenceNode& old) : AbstractQoreNode(old), l(old.l),
            sandbox_made(old.sandbox_made), counted(true) {
        assert(old.counted);
        l->weakRef();
        qore_weak_holder(l, 1);
    }

    //! Counts a weak reference that was made uncounted (see ObjectIndexMap::startCounts())
    /** The caller holds a reference to this node; only the deserialization that made it calls this
    */
    DLLLOCAL void startCount() {
        assert(!counted);
        qore_weak_holder(l, 1);
        counted = true;
    }

    //! Returns a new reference to the list, or a new empty list that cannot be changed if its last reference was released
    /** A weak reference does not keep the entries of its list: once the last reference to the list has been released,
        its free can be in progress in another thread, and the list is never referenced again (qore#7198); the list
        that is returned then has its type, reads as empty, and changing it raises \c LIST-ERROR.

        Every value read through a weak reference that the reader can keep is read with this call.
    */
    DLLLOCAL QoreListNode* lock() const;

    //! Returns the list without a reference, for reads that keep nothing of it while it is known to be referenced
    /** The list can be freed by another thread at any time unless the caller knows that it is referenced; its type
        (getTypeInfo()) and its address (for identity) are always safe to read, and its size is the size that it has
        at some point of its free (0 once its free has ended); its entries are not.
    */
    DLLLOCAL QoreListNode* borrow() const {
        return l;
    }

    //! Returns the type of the list, which does not change when it is freed
    DLLLOCAL const QoreTypeInfo* getTypeInfo() const {
        return l->getTypeInfo();
    }

    //! Returns true if code that a sandbox governs made the weak reference, or the one that it was made from
    /** A registration of host code, and a later change of a registered value by it, refuses such a weak reference: the
        sandboxed code can hold the list as well (qore#9599).
    */
    DLLLOCAL bool isSandboxMade() const {
        return sandbox_made;
    }

    //! lets the weak reference, which only the caller holds, designate \a n instead, which is pinned (qore#9670)
    DLLLOCAL void retarget(QoreListNode* n) {
        n->weakRef();
        qore_weak_holder(n, 1);
        QoreListNode* old = l;
        l = n;
        qore_weak_holder(old, -1);
        old->weakDeref();
    }

protected:
    QoreListNode* l;
    //! see isSandboxMade(); decided when the weak reference is made, and kept by its copies
    const bool sandbox_made;
    //! false while the list does not count this weak reference; in the padding after sandbox_made
    bool counted;

    static QoreString& nstr;

    DLLLOCAL virtual bool derefImpl(ExceptionSink* xsink) {
        // before the weak reference is released, which can delete the list
        if (counted) {
            qore_weak_holder(l, -1);
        }
        l->weakDeref();
        return true;
    }

    DLLLOCAL virtual ~WeakListReferenceNode() = default;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
        assert(needs_deref);
        return lock();
    }

    DLLLOCAL virtual bool getAsBoolImpl() const;

    DLLLOCAL virtual int getAsString(QoreString &str, int foff, ExceptionSink* xsink) const;

    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const;

    DLLLOCAL virtual AbstractQoreNode* realCopy() const {
        return new WeakListReferenceNode(*this);
    }

    DLLLOCAL virtual bool is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const;

    DLLLOCAL virtual bool is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const;

    DLLLOCAL virtual const char* getTypeName() const {
        return "weak list reference";
    }
};

static_assert(sizeof(WeakListReferenceNode) == sizeof(AbstractQoreNode) + 2 * sizeof(void*),
    "the mark of a counted weak reference must not make the node larger");

#endif
