/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    AbstractIteratorHelper.h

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

#ifndef _QORE_ABSTRACTITERATORHELPER_H

#define _QORE_ABSTRACTITERATORHELPER_H

#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/RuntimeConfig.h"
#include "qore/QoreIteratorBase.h"

class AbstractIteratorHelper {
public:
    QoreObject* obj = nullptr;
    const QoreMethod* nextMethod = nullptr;
    const QoreExternalMethodVariant* nextVariant = nullptr;
    const QoreMethod* getValueMethod = nullptr;
    const QoreExternalMethodVariant* getValueVariant = nullptr;
    // When non-null, the iterator's C++ private data is a QoreIteratorBase
    // that exposes native iteration; next()/getValue() can bypass the Qore
    // method dispatch and call directly into the iterator's C++ methods.
    // This cuts per-element overhead by ~5-10x for map/select/foldl/foreach
    // over C++-native iterators (RangeIterator, StringSplitIterator, etc.).
    QoreIteratorBase* native_iter = nullptr;
    bool valid = false;

    DLLLOCAL AbstractIteratorHelper(ExceptionSink* xsink, const char* op, QoreObject* o, bool fwd = true,
            bool get_value = true) {
        bool priv;
        const QoreClass* qc = o->getClass()->getClass(fwd ? *QC_ABSTRACTITERATOR : *QC_ABSTRACTBIDIRECTIONALITERATOR,
            priv);
        if (!qc)
            return;

        const qore_class_private* class_ctx = runtime_get_class();
        if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*o->getClass(), class_ctx))
            class_ctx = nullptr;
        obj = o;
        const qore_class_private* cls = qore_class_private::get(*o->getClass());
        // get the "next" and "getValue" methods: the methods that calls of them on the object make
        ClassAccess next_access;
        nextMethod = cls->runtimeFindCommittedMethod(fwd ? "next" : "prev", next_access, class_ctx);
        // method must be found because we have an instance of AbstractIterator/AbstractBidirectionalIterator
        assert(nextMethod);
        ClassAccess value_access = Public;
        if (get_value) {
            getValueMethod = cls->runtimeFindCommittedMethod("getValue", value_access, class_ctx);
            // method must be found because we have an instance of AbstractIterator
            assert(getValueMethod);
        }
        // a method that the caller cannot call is skipped for the method of the name that it can call, as for a call
        // of the method: without a class context that can access the private methods of the class (qore#6704), or
        // from a class context that cannot access the class of a private method found (qore#6759); one test in the
        // common case (Public is 0)
        if (next_access | value_access) {
            findCallableMethods(cls, fwd, next_access, value_access, class_ctx);
        }
        // a public method found through private inheritance that the context's own hierarchy overrides (qore#6798)
        if (next_access == Public) {
            nextMethod = cls->runtimeCheckPublicContextOverride(fwd ? "next" : "prev", nextMethod, next_access,
                class_ctx);
        }
        if (get_value && value_access == Public) {
            getValueMethod = cls->runtimeCheckPublicContextOverride("getValue", getValueMethod, value_access,
                class_ctx);
        }
        nextVariant = getCheckVariant(xsink, op, nextMethod, o);
        if (!nextVariant)
            return;
        if (get_value) {
            getValueVariant = getCheckVariant(xsink, op, getValueMethod, o);
            if (!getValueVariant)
                return;
        }
        // Fast-path detection: forward iterators only (nativeNext matches
        // next(); the prev() path still goes through method dispatch).
        // Probing the priv data by the *specific* class's ID is the only
        // reliable way — there is no single CID for the abstract-iterator
        // family, so we use the concrete class ID from `o->getClass()`.
        // The helper stashes a raw pointer to the priv; correctness relies
        // on `obj` outliving the helper (always true by call-site contract —
        // the helper is a stack variable within functional-operator scope
        // and obj is ref'd for that duration).
        if (fwd) {
            ExceptionSink probe_xsink;
            AbstractPrivateData* raw_priv = o->getReferencedPrivateData(
                o->getClass()->getID(), &probe_xsink);
            if (probe_xsink) {
                probe_xsink.clear();
            } else if (raw_priv) {
                QoreIteratorBase* ib = dynamic_cast<QoreIteratorBase*>(raw_priv);
                if (ib && ib->supportsNativeIteration()) {
                    native_iter = ib;
                }
                raw_priv->deref(xsink);
            }
        }
        valid = true;
    }

    DLLLOCAL operator bool() const {
        return valid;
    }

    DLLLOCAL bool next(ExceptionSink* xsink) {
        if (native_iter) {
            return native_iter->nativeNext(xsink);
        }
        assert(nextMethod);
        assert(nextVariant);
        RuntimeConfig& rc = rc_get_current_ref();
        ValueHolder rv(qore_method_private::evalNormalVariant(*nextMethod, xsink, rc, obj, nextVariant, 0), xsink);
        return rv->getAsBool();
    }

    DLLLOCAL QoreValue getValue(ExceptionSink* xsink) {
        if (native_iter) {
            return native_iter->nativeGetValue(xsink);
        }
        assert(getValueMethod);
        assert(getValueVariant);
        RuntimeConfig& rc = rc_get_current_ref();
        return qore_method_private::evalNormalVariant(*getValueMethod, xsink, rc, obj, getValueVariant, 0);
    }

    //! replaces the iterator methods that the caller cannot call with the methods of their names that it calls, if
    //! any (qore#6704, qore#6759)
    DLLLOCAL QORE_INTERN_NOINLINE void findCallableMethods(const qore_class_private* cls, bool fwd,
            ClassAccess next_access, ClassAccess value_access, const qore_class_private* class_ctx) {
        if (next_access > Public) {
            nextMethod = cls->runtimeFindCallableCommittedMethod(fwd ? "next" : "prev", nextMethod, next_access,
                class_ctx, QCCM_NORMAL);
        }
        if (value_access > Public) {
            getValueMethod = cls->runtimeFindCallableCommittedMethod("getValue", getValueMethod, value_access,
                class_ctx, QCCM_NORMAL);
        }
    }

    // finds a method with no arguments for a call on \a o, which a variant callable check that takes the object of the
    // call gets (qore#8566)
    DLLLOCAL static const QoreExternalMethodVariant* getCheckVariant(ExceptionSink* xsink, const char* op,
            const QoreMethod* m, const QoreObject* o) {
        const qore_class_private* class_ctx = runtime_get_class();
        // the calling code is both the code whose declared domains are checked and the caller (qore#8523), decided
        // as for a variant found by argument types: the domains that the module of its Program declares relieve only
        // the module's own code, with the domains that the decision read (qore#8634, qore#8778)
        const QoreCallerCode code = runtime_caller_code_program(::getProgram());
        const MethodVariantBase* variant = reinterpret_cast<const MethodVariantBase*>(
            qore_method_private::get(*m)->getFunction()->runtimeFindVariant(xsink, (QoreListNode*)nullptr, false,
                class_ctx, nullptr, nullptr, nullptr, nullptr, nullptr, &code, &code, nullptr, nullptr, nullptr, o)
        );
        // this could throw an exception if the variant is builtin and has functional flags not allowed in the current
        // pgm, for example
        assert(xsink);
        if (*xsink)
            return nullptr;
        // we must have a variant here because we have an instance of AbstractIterator
        assert(variant);
        // the search takes any class of calling code for one that can use private inheritance: if it found a public
        // variant of a class that the class of the method inherits privately, and the calling code has no access to
        // the object's class, the variant is searched again as for code outside of a class
        if (class_ctx && o && !variant->isPrivate() && isInheritedPrivately(*m->getClass(), *variant)
                && !qore_class_private::runtimeCheckPrivateClassAccess(*o->getClass(), class_ctx)) {
            variant = reinterpret_cast<const MethodVariantBase*>(
                qore_method_private::get(*m)->getFunction()->runtimeFindVariant(xsink, (QoreListNode*)nullptr, false,
                    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &code, &code, nullptr, nullptr, nullptr, o)
            );
            if (*xsink) {
                return nullptr;
            }
            assert(variant);
        }
        if (variant->isPrivate()) {
            // check for access to the class holding the private method
            if (!qore_class_private::runtimeCheckPrivateClassAccess(*(variant->method()->getClass()), class_ctx)) {
                QoreString opstr(op);
                opstr.toupr();
                opstr.concat("-ITERATOR-ERROR");
                xsink->raiseException(opstr.getBuffer(), "cannot access private %s::%s() iterator method with the %s",
                    variant->method()->getClass()->getName(), m->getName(), op);
                return nullptr;
            }
        }
        return reinterpret_cast<const QoreExternalMethodVariant*>(variant);
    }

    //! returns true if \a qc inherits the class of \a variant, and only through private inheritance
    DLLLOCAL static bool isInheritedPrivately(const QoreClass& qc, const MethodVariantBase& variant) {
        const QoreClass* vc = variant.method()->getClass();
        if (vc == &qc) {
            return false;
        }
        bool priv = false;
        return qc.getClass(*vc, priv) && priv;
    }

    /*
    DLLLOCAL QoreObject* getReferencedObject() const {
        obj->ref();
        return obj;
    }
    */
};

//! Iterates the lines of records that can continue on the next line; keeps the line on which a record starts
/** The line iterator has no line number any more when it has ended, as it does when a quoted field is never closed.
*/
class LineRecordIteratorHelper : public AbstractIteratorHelper {
public:
    using AbstractIteratorHelper::AbstractIteratorHelper;

    //! Moves to the next line of the current record
    /** @return false if there is no other line or if an exception was raised
    */
    DLLLOCAL bool nextLine(ExceptionSink* xsink) {
        if (!moved) {
            first_line = getLineNumber();
            moved = true;
        }
        if (next(xsink)) {
            return true;
        }
        ended = !*xsink;
        return false;
    }

    //! Returns the number of the line in which an error was found, or -1 if the iterator gives none
    /** @return the current line, or the first line of the record if the iterator ended in the record and so has no
        current line (its number is 0 then)
    */
    DLLLOCAL int64 getErrorLineNumber() {
        int64 line = ended ? 0 : getLineNumber();
        return line || !moved ? line : first_line;
    }

private:
    //! the number of the first line of the record; only set when the iterator moves to its second line
    int64 first_line = -1;
    //! whether the iterator has moved from the first line of the record
    bool moved = false;
    //! whether the iterator ended in the record
    bool ended = false;

    //! Returns the number of the current line, or -1 if the iterator gives none
    /** This method can be called while an exception is active
    */
    DLLLOCAL int64 getLineNumber() {
        ExceptionSink xsink2;
        ValueHolder line_num(obj->evalMethod("index", nullptr, &xsink2), &xsink2);
        int64 rv = !xsink2 && line_num->getType() == NT_INT ? line_num->getAsBigInt() : -1;
        xsink2.clear();
        return rv;
    }
};

#endif
