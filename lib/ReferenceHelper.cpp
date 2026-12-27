/*
    ReferenceHelper.cpp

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

#include <qore/Qore.h>
#include "qore/intern/qore_type_safe_ref_helper_priv.h"
#include "qore/intern/QoreObjectIntern.h"
#include "qore/intern/QoreHashNodeIntern.h"

#include <new>

QoreTypeSafeReferenceHelper::QoreTypeSafeReferenceHelper(ExceptionSink* xsink)
        : priv(new qore_type_safe_ref_helper_priv_t(xsink)) {
}

QoreTypeSafeReferenceHelper::QoreTypeSafeReferenceHelper(const ReferenceNode* ref, ExceptionSink* xsink)
        : priv(new qore_type_safe_ref_helper_priv_t(ref, xsink)) {
}

int qore_type_safe_ref_helper_priv_t::resolveAgain(LValueHelper& lvh) const {
    size_t first_step = 0;
    switch (bind_base) {
        case BindBase::Reference:
            if (lvh.set(*ref) || !lvh) {
                return -1;
            }
            break;
        case BindBase::Object: {
            assert(!bind_steps.empty());
            const std::pair<std::string, bool>& step = bind_steps[0];
            // as setObjKey() resolves it
            lvh.setObjectContext(qore_object_private::get(*base_obj));
            if (lvh.doObjLValue(base_obj, step.first.c_str(), step.second)) {
                return -1;
            }
            first_step = 1;
            break;
        }
        case BindBase::None:
            assert(false);
            return -1;
    }
    // the keys are moved to as moveToHashObjKey() moved to them
    for (size_t i = first_step, e = bind_steps.size(); i < e; ++i) {
        const std::pair<std::string, bool>& step = bind_steps[i];
        if (step.second) {
            lvh.startRemovalPath();
        }
        QoreValue v = lvh.getValue();
        int rc = v.getType() == NT_OBJECT
            ? lvh.doObjLValue(v.get<QoreObject>(), step.first.c_str(), step.second)
            : lvh.doHashLValue(lvh.getType(), step.first.c_str(), step.second);
        if (rc) {
            return -1;
        }
    }
    lvh.disableRemovalScanSkip();
    return lvh ? 0 : -1;
}

QORE_INTERN_NOINLINE QORE_INTERN_COLD int qore_type_safe_ref_helper_priv_t::resolveAfterRemoval() {
    // an exception that the caller has not handled is not mixed with those of the lvalue: it is resolved when the
    // helper is used after that
    if (removal == Removal::Lost || *lvalue.vl.xsink) {
        return -1;
    }
    assert(removal == Removal::Resolve);
    assert(bind_base != BindBase::None);
    // the removal left the helper without a lock and a value, but with the member notifications of the path to the
    // object, which are run when the helper ends (LValueHelper::finishForCallback())
    assert(!lvalue);
    removal = Removal::Lost;
    if (resolveAgain(lvalue) || *lvalue.vl.xsink) {
        // the entries that led to the lvalue are removed, nothing has been written, and the locks are released
        lvalue.rollbackVivification();
        qore_auto_vlock_ops(&lvalue.vl).dropMemberNotifications();
        lvalue.finishForCallback();
        return -1;
    }
    // the path is the one of the removal, whose notifications are noted already: each receiver is notified once (see
    // qore_avl_private::add())
    removal = Removal::None;
    return 0;
}

QORE_INTERN_NOINLINE QORE_INTERN_COLD int qore_type_safe_ref_helper_priv_t::assignWithBindRetry(QoreValue val) {
    assert(bind_base != BindBase::None);
    ExceptionSink* xsink = lvalue.vl.xsink;
    QoreBindRetry retry;
    // the helper outlives the retry: the retry is removed from it however the assignment ends
    class BindRetryScope {
    public:
        BindRetryScope(qore_type_safe_ref_helper_priv_t& priv, QoreBindRetry& retry) : priv(priv) {
            priv.lvalue.setBindRetry(retry);
        }

        ~BindRetryScope() {
            priv.lvalue.clearBindRetry();
        }

    private:
        qore_type_safe_ref_helper_priv_t& priv;
    };

    // a check that records reference elements stores nothing, and the store is made again after they have been bound
    // with no lvalue lock held
    int rc = 0;
    {
        BindRetryScope scope(*this, retry);
        rc = lvalue.assignNative(val, "<reference>");
    }
    while (rc && retry.isPending()) {
        // the helper is reset, which releases its locks, and stays empty if the lvalue cannot be resolved again
        lvalue.~LValueHelper();
        new (&lvalue) LValueHelper(xsink);
        if (!retry.again()) {
            return -1;
        }
        // the lvalue is resolved again as the helper resolved it: through the reference, and with the keys that it
        // moved to
        if (resolveAgain(lvalue)) {
            return -1;
        }
        BindRetryScope scope(*this, retry);
        rc = lvalue.assignNative(retry.takeValue(), "<reference>");
    }
    return rc;
}

QoreTypeSafeReferenceHelper::~QoreTypeSafeReferenceHelper() {
    delete priv;
}

int QoreTypeSafeReferenceHelper::set(const ReferenceNode* ref) {
    // the reference used before is not resolved again
    priv->removal = qore_type_safe_ref_helper_priv_t::Removal::None;
    int rc = priv->lvalue.set(*ref);
    // the lvalue can be resolved again for a store made again after reference elements have been bound (qore#7391)
    if (!rc) {
        priv->setReference(ref);
    }
    return rc;
}

int QoreTypeSafeReferenceHelper::reset(const ReferenceNode* ref, ExceptionSink* xsink) {
    if (priv) {
        delete priv;
    }
    priv = new qore_type_safe_ref_helper_priv_t(ref, xsink);
    return *xsink ? -1 : 0;
}

AbstractQoreNode* QoreTypeSafeReferenceHelper::getUnique() {
    return priv->getUnique(priv->lvalue.vl.xsink);
}

int QoreTypeSafeReferenceHelper::assign(QoreValue val) {
    return priv->assign(val);
}

const QoreValue QoreTypeSafeReferenceHelper::getValue() const {
    if (priv->checkRemoval()) [[unlikely]] {
        return QoreValue();
    }
    return priv->getValue();
}

QoreTypeSafeReferenceHelper::operator bool() const {
    return !priv->checkRemoval() && priv->lvalue;
}

qore_type_t QoreTypeSafeReferenceHelper::getType() const {
    if (priv->checkRemoval()) [[unlikely]] {
        return NT_NOTHING;
    }
    return priv->getType();
}

const char* QoreTypeSafeReferenceHelper::getTypeName() const {
    if (priv->checkRemoval()) [[unlikely]] {
        return QoreValue().getTypeName();
    }
    return priv->getTypeName();
}

int QoreTypeSafeReferenceHelper::setObjKey(QoreObject* obj, const char* key, bool for_remove) {
    priv->lvalue.setObjectContext(qore_object_private::get(*obj));
    // the lvalue can be resolved again for a store made again after reference elements have been bound (qore#7391)
    priv->setObjectBase(obj, key, for_remove);
    return priv->doObjLValue(obj, key, for_remove);
}

int QoreTypeSafeReferenceHelper::moveToHashObjKey(const char* key, bool for_remove) {
    if (priv->checkRemoval()) [[unlikely]] {
        return -1;
    }
    if (for_remove) {
        // the path information of the hash is recorded for removal (qore#6435)
        priv->lvalue.startRemovalPath();
    }
    // the lvalue can be resolved again for a store made again after reference elements have been bound (qore#7391)
    priv->addBindStep(key, for_remove);
    QoreValue v = priv->getValue();
    if (v.getType() == NT_OBJECT) {
        return priv->doObjLValue(v.get<QoreObject>(), key, for_remove);
    }
    return priv->doHashLValue(priv->getType(), key, for_remove);
}

QoreValue QoreTypeSafeReferenceHelper::removeHashObjKey(const char* key) {
    if (priv->checkRemoval()) [[unlikely]] {
        return QoreValue();
    }
    // see LValueHelper::startContainerRemoval(): the scan is skipped if the removal took out no scannable value
    priv->lvalue.startContainerRemoval();
    QoreValue v = priv->getValue();
    if (v.getType() == NT_OBJECT) {
        qore_object_private* o = qore_object_private::get(*v.get<QoreObject>());
        const QoreVarRWLock* lock = qore_auto_vlock_ops(&priv->lvalue.vl).getRWL();
        const qore_class_private* cls = qore_class_private::get(*o->theclass);
        // the member is taken after the lock of the lvalue has been released (qore#9672), which leaves the helper
        // empty: the lvalue is resolved again when the helper is used again, except after a gate or an accessor of the
        // member has run, and except when the lock is that of the object itself (qore#7107)
        const bool resolve = lock && lock != &o->rml
            && priv->bind_base != qore_type_safe_ref_helper_priv_t::BindBase::None
            && !cls->findAccessorMember(key) && !(cls->member_write_gate && !cls->members.find(key));
        QoreValue rv = qore_object_private::takeMember(*v.get<QoreObject>(), priv->lvalue, key);
        // also after an exception: the lvalue is only empty if it was released
        if (resolve && !priv->lvalue) {
            priv->removal = qore_type_safe_ref_helper_priv_t::Removal::Resolve;
        }
        return rv;
    } else if (v.getType() == NT_HASH) {
        priv->lvalue.ensureUnique();
        // ensureUnique() can replace the referenced lvalue with a copy; reload it instead of
        // mutating the stale shared value captured before copy-on-write.
        QoreHashNode* h = priv->getValue().get<QoreHashNode>();
        ValueHolder rv(h->takeKeyValue(key), priv->lvalue.vl.xsink);
        if (needs_scan(*rv)) {
            if (!qore_hash_private::needsScan(*h)) {
                priv->lvalue.setDelta(-1);
            }
        }
        return rv.release();
    }
    priv->lvalue.vl.xsink->raiseException("REMOVE-KEY-ERROR", new QoreStringNodeMaker("Cannot remove a key from type "
        "\"%s\"; expecting \"hash\" or \"object\"", v.getFullTypeName()));
    return QoreValue();
}

const QoreTypeInfo* QoreTypeSafeReferenceHelper::getReferenceTypeInfo() const {
    if (priv->checkRemoval()) [[unlikely]] {
        return nullptr;
    }
    return priv->lvalue.typeInfo;
}

AutoVLock& QoreTypeSafeReferenceHelper::getVLock() const {
    priv->checkRemoval();
    return priv->lvalue.vl;
}

bool QoreTypeSafeReferenceHelper::isLocked() const {
    return !priv->checkRemoval() && (bool)priv->lvalue.vl;
}

void QoreTypeSafeReferenceHelper::close() {
    delete priv;
    priv = nullptr;
}

ExceptionSink* QoreTypeSafeReferenceHelper::getExceptionSink() const {
    return priv->lvalue.vl.xsink;
}
