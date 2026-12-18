/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    lvalue_ref.h

    POSIX thread library for Qore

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

#ifndef _QORE_INTERN_LVALUE_REF_H
#define _QORE_INTERN_LVALUE_REF_H

class RSetHelper;
class ClosureVarValue;

//! sets for its scope that the reference being checked is bound to a parameter of a call (qore#8736)
/** The check of a reference argument reads the referenced lvalue in the caller's code, before the callee runs: a
    reference whose class context applies only in the code of its class (lvalue_ref::cls_own_use_only) is then checked
    without a class context, as for a use in a function of another class context
*/
class QoreReferenceParamBindHelper {
public:
    DLLLOCAL QoreReferenceParamBindHelper(bool set) : old(active) {
        if (set) {
            active = true;
        }
    }

    DLLLOCAL ~QoreReferenceParamBindHelper() {
        active = old;
    }

    //! true while a reference argument with a class context of its own code only is checked
    DLLLOCAL static thread_local constinit bool active;

private:
    bool old;

    QoreReferenceParamBindHelper(const QoreReferenceParamBindHelper&) = delete;
    QoreReferenceParamBindHelper& operator=(const QoreReferenceParamBindHelper&) = delete;
};

class lvalue_ref {
public:
    QoreValue vexp{};
    //! holds a reference to a mortal derived type: a reference can outlive its Program (issue #6419)
    QoreTypeRefSlot typeInfo;
    QoreObject* self;
    //! the Program of the lvalue, with a dependency reference (QoreProgram::depRef())
    /** The dependency reference keeps the Program allocated after it has been deleted, and so its address from being
        given to another Program, while the reference exists: its use enters the Program, which refuses the entry
        once it is being deleted (see QoreReferenceProgramHelper)
    */
    QoreProgram* pgm;
    const void* lvalue_id;
    const qore_class_private* cls;
    //! weak references to the reference node, which keep it allocated after its last reference is released
    QoreReferenceCounter weak_refs;
    //! true if the reference path can reach an object member (self, class context, or hash/object dereference)
    bool has_member_path;
    //! true if \a cls is applied only where the reference is used in the code of \a cls itself
    /** Set for a reference that the code of \a cls made to a member of another object (not through \c self) whose
        first member step does not name a member that \a cls declares: the access that \a cls has to it only by
        inheritance from the class that declares it is not carried to code of another class context, where the
        reference is checked without a class context (qore#8736)
    */
    bool cls_own_use_only;

    DLLLOCAL lvalue_ref(QoreValue lvexp, const QoreTypeInfo* typeInfo, QoreObject* self, const void* lvid, const qore_class_private* cls);

    DLLLOCAL lvalue_ref(const lvalue_ref& old);

    //! returns the class context of a use of the reference in the class context \a use_cls
    /** A use while the reference is bound to a parameter of a call is not a use in the code of \a cls: the check of
        the binding runs before the callee's code (see QoreReferenceParamBindHelper)
    */
    DLLLOCAL const qore_class_private* getUseClass(const qore_class_private* use_cls) const;

    DLLLOCAL ~lvalue_ref() {
        //printd(5, "lvalue_ref::~lvalue_ref() this: %p vexp: %p self: %p pgm: %p\n", this, vexp, self, pgm);
        if (self)
            self->tDeref();
        vexp.discard(nullptr);
        if (pgm) {
            pgm->depDeref();
        }
    }

    DLLLOCAL void del(ExceptionSink* xsink) {
        //printd(5, "lvalue_ref::del() this: %p vexp: %p self: %p pgm: %p\n", this, vexp, self, pgm);
        if (vexp) {
            vexp.discard(xsink);
            vexp = QoreValue();
        }
    }

    DLLLOCAL const QoreTypeInfo* getLValueTypeInfo() const {
        return QoreTypeInfo::getUniqueReturnComplexReference(typeInfo);
    }

    // returns true if a lock error has occurred and the transaction should be aborted or restarted; the rsection lock is held when this function is called
    DLLLOCAL bool scanReference(RSetHelper& rsh);

    // returns true if the object needs to be scanned for recursive references (ie could contain an object or closure or a container containing one of those)
    DLLLOCAL bool needsScan();

    DLLLOCAL static lvalue_ref* get(const ReferenceNode* r) {
        return r->priv;
    }

    //! Increments the weak reference count of a reference node
    DLLLOCAL static void weakRef(ReferenceNode* r) {
        r->priv->weak_refs.ROreference();
    }

    //! Decrements the weak reference count of a reference node and deletes it when no references remain
    DLLLOCAL static void weakDeref(ReferenceNode* r) {
        if (r->priv->weak_refs.ROdereference()) {
            delete r;
        }
    }

    DLLLOCAL static bool scanNode(RSetHelper& rsh, QoreValue vexp);
};

//! Returns whether binding a reference to a parameter of type \c reference<target_ti> leaves its lvalue as it is
/** QoreTypeSpec::acceptInputImpl() reads the referenced value and assigns it back with the parameter's referenced type
    to apply that type; this returns 1 when that read and assignment are known to change nothing and to raise nothing,
    so that they can be skipped (qore#7264):
    - \a target_ti is \c hash<auto>, \c *hash<auto>, \c list<auto> or \c *list<auto>, whose acceptance of a value
      of their own type neither converts nor rejects it (see the QTS_COMPLEXHASH and QTS_COMPLEXLIST cases of
      QoreTypeSpec::acceptInputImpl()), and which LValueHelper::assign() stores as it is;
    - the reference's lvalue is a closure-bound variable itself (a local variable or a closure variable, not an
      element, a key or a member of one), which is not read-only, holds no reference (its type is not a reference
      type, so it cannot change, see ClosureVarValue::getReference()), and whose type is \a target_ti, so that its
      value is one that \a target_ti accepted;
    - resolving the reference raises nothing (qore_reference_resolution_check())

    @return 1 if the read and assignment can be skipped, 0 if not, -1 if resolving the reference raised an exception in
    \a xsink (the exception that the resolution with LValueHelper would raise)
*/
DLLLOCAL int qore_reference_binding_keeps_value(const ReferenceNode* r, const QoreTypeInfo* target_ti,
        ExceptionSink* xsink);

//! The storage that holds the lvalue of a reference (qore_reference_root(); qore#9043)
enum class QoreReferenceRoot : unsigned char {
    //! a closure-bound variable (a local variable that a reference or a closure made thread-safe), or an element, a
    //! key or a member of its value
    Variable,
    //! a member of the object of the reference (\c self), or an element or a key of one
    Object,
    //! any other storage: a global, thread-local or static class variable, or the temporary variable of a builtin
    Other,
};

//! Returns the storage that holds the lvalue of a reference, through the references that its lvalue expression
//! holds, for the walk that marks a registered graph (qore#9043)
/** @param cvv set to the variable for QoreReferenceRoot::Variable; if that variable holds a reference itself, the
    caller follows it
    @param obj set to the object for QoreReferenceRoot::Object
    @param desc set to the description of the storage for QoreReferenceRoot::Other
*/
DLLLOCAL QoreReferenceRoot qore_reference_root(const ReferenceNode* ref, const ClosureVarValue*& cvv,
        QoreObject*& obj, const char*& desc);

#endif
