/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    WeakReferenceNode.h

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

#ifndef _QORE_INTERN_WEAKREFERENCENODE_H

#define _QORE_INTERN_WEAKREFERENCENODE_H

class WeakReferenceNode : public AbstractQoreNode {
public:
    DLLLOCAL WeakReferenceNode(QoreObject* obj) : AbstractQoreNode(NT_WEAKREF, false, true), obj(obj) {
        obj->tRef();
    }

    DLLLOCAL WeakReferenceNode(const WeakReferenceNode& old) : AbstractQoreNode(old), obj(old.obj) {
        obj->tRef();
    }

    DLLLOCAL QoreObject* operator*() const {
       return obj;
    }

    DLLLOCAL QoreObject* operator->() const {
       return obj;
    }

    DLLLOCAL QoreObject* get() const {
        return obj;
    }

protected:
    QoreObject* obj;

    static QoreString& nstr;

    DLLLOCAL virtual bool derefImpl(ExceptionSink* xsink) {
        obj->tDeref();
        return true;
    }

    DLLLOCAL virtual ~WeakReferenceNode() = default;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
        assert(needs_deref);
        needs_deref = false;
        // Return NOTHING if the target object has been deleted
        if (!obj->isValid()) {
            return QoreValue();
        }
        qore_mark_weak_object_borrow(obj);
        return obj;
    }

    DLLLOCAL virtual bool getAsBoolImpl() const {
        // Weak reference is only true if the target object is still valid
        return obj->isValid() && obj->getAsBoolImpl();
    }

    DLLLOCAL virtual int getAsString(QoreString &str, int foff, ExceptionSink* xsink) const {
        // Return "null" if the target object has been deleted
        if (!obj->isValid()) {
            str.concat("null");
            return 0;
        }
        return obj->getAsString(str, foff, xsink);
    }

    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const {
        // Return "null" if the target object has been deleted
        if (!obj->isValid()) {
            del = true;
            return new QoreString("null");
        }
        return obj->getAsString(del, foff, xsink);
    }

    DLLLOCAL virtual AbstractQoreNode* realCopy() const {
        return new WeakReferenceNode(*this);
    }

    DLLLOCAL virtual bool is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const {
        return obj->is_equal_soft(v, xsink);
    }

    DLLLOCAL virtual bool is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const {
        return obj->is_equal_hard(v, xsink);
    }

    DLLLOCAL virtual const char* getTypeName() const {
        return "weak reference";
    }
};

//! returns true if the value is a weak reference to an object
/** Inline tag and node type tests, without QoreValue::getType(), for the paths that test every value they read
    (qore#6594)
*/
DLLLOCAL inline bool qore_value_is_object_weak_reference(const QoreValue& v) {
    if (!v.isPlainPointer()) {
        return false;
    }
    const AbstractQoreNode* n = v.getPtr();
    return n && n->getType() == NT_WEAKREF;
}

//! Returns the value of a member that a read of the member by its name in a method gives, referenced for the caller
/** A weak reference to an object reads as its object, also when the object has been destroyed, as a read of the
    member through \c self. does: \c exists gives @ref True for it and a method call on it raises
    \c OBJECT-ALREADY-DELETED (qore#9601); the evaluation of the weak reference (WeakReferenceNode::evalImpl()) gives
    no value for a destroyed object.  Any other value that needs an evaluation is evaluated (a reference, issue 3523,
    or a weak reference to a hash or a list, which reads as its container, or as an empty one once it was freed).

    @param val the value of the member, referenced; it is released or taken over here
    @param xsink for exceptions raised by the evaluation
*/
DLLLOCAL inline QoreValue qore_read_member_value(ValueHolder& val, ExceptionSink* xsink) {
    // an ordinary value is read with no further test; a weak reference needs evaluation
    if (!val->needsEval()) [[likely]] {
        return val.release();
    }
    if (qore_value_is_object_weak_reference(*val)) {
        QoreObject* obj = val->get<WeakReferenceNode>()->get();
        obj->ref();
        return obj;
    }
    return val->eval(xsink);
}

#endif
