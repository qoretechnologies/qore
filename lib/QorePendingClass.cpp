/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QorePendingClass.cpp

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

// The pending class types of include/qore/QorePendingClass.h (qore#7703); see qore/intern/QorePendingClassIntern.h
// and design/pending-class-type.md

#include <qore/Qore.h>
#include <qore/QorePendingClass.h>

#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/QoreTypeInfo.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/QorePendingClassIntern.h"
#include "qore/intern/QoreNeverDestroyed.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <set>
#include <string>
#include <string_view>
#include <typeinfo>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {
//! The pending classes, guarded by the lock of the registry
struct QorePendingClassRegistry {
    //! guards the containers below, and the copies, the binding records and the states of every pending class and the
    //! lists of the pending classes of the Programs; taken with the complex types lock held
    //! (qore_pending_class_track_copied_specs(), qore_pending_class_collect_named_locked(), QorePendingClass::bind());
    //! its holders take no other lock and call no module code
    std::mutex m;
    //! the pending classes by their placeholder classes, until the private data of the placeholder class is freed
    /** The class object of a placeholder class is freed before its private data (qore_class_private::derefLast()),
        whose destructor removes the entry (qore_pending_placeholder_destroyed()): a key is compared, never
        dereferenced; the placeholder class is reached through qore_pending_class_private::placeholder_priv
    */
    std::unordered_map<const QoreClass*, qore_pending_class_private*> by_placeholder;
    //! the scope (the Program, or nullptr for the global scope) and the path of a pending class
    /** The path is a view of qore_pending_class_private::path, which lives while the entry is in by_path; the Program
        is compared as an integer (a total order, which the built-in < of unrelated pointers is not), never
        dereferenced, and its entries are removed when it releases its pending classes, before it can be freed
    */
    using path_key_t = std::pair<uintptr_t, std::string_view>;
    //! the pending classes that reserve their path in their scope, by scope and path (see
    //! qore_pending_class_private::indexed): a path is unique among them in its scope
    std::map<path_key_t, qore_pending_class_private*> by_path;
    //! true once library cleanup has freed the global pending classes
    bool freed = false;
    //! the number of copies registered with the pending classes, read without the lock to skip the pruning of the
    //! derived types retired when there is none (qore_pending_class_untrack_copied_types())
    std::atomic<size_t> copy_count{0};
    //! the placeholder classes not freed and the Program-scoped pending classes, for the tests
    std::atomic<int64> placeholders{0};
    std::atomic<int64> scoped{0};
    //! the placeholder classes that the retirements of the classes bound collected and skipped, for the tests
    std::atomic<int64> collected{0};
    std::atomic<int64> skipped{0};
    //! a child of fork() gets the lock free
    QoreForkStdMutex fork_handler{m, QFLR_PENDING_CLASSES, "pending_classes"};
};

QorePendingClassRegistry& pending_class_registry() {
    // not destroyed: the types of the pending classes are used until library cleanup
    static QorePendingClassRegistry* r = new QorePendingClassRegistry;
    return *r;
}

// created during static initialization, so that its fork handler is not registered while another registered lock is
// held (see design/fork-handlers.md)
[[maybe_unused]] QorePendingClassRegistry& pending_class_registry_init = pending_class_registry();

//! returns true if \a qc is a placeholder class
bool is_placeholder(const QoreClass* qc) {
    return qc && qore_class_private::get(*qc)->pending_placeholder;
}

//! returns the Program that a class belongs to: the Program it was created for, which is cleared when it is added to
//! a namespace, or the Program of its namespace
QoreProgram* class_program(const qore_class_private* p) {
    if (QoreProgram* pgm = p->spgm.load(std::memory_order_acquire)) {
        return pgm;
    }
    return p->getNamespaceProgram();
}

//! the depth to which qore_type_unbound_pending_class_path() follows the element types of container types
constexpr int QORE_PENDING_CLASS_PATH_MAX_DEPTH = 8;

const char* unbound_pending_class_path(const QoreTypeInfo* ti, int depth) {
    if (!QoreTypeInfo::hasType(ti) || depth > QORE_PENDING_CLASS_PATH_MAX_DEPTH) {
        return nullptr;
    }
    for (const QoreAcceptSpec& as : ti->getAcceptSpecs()) {
        switch (as.spec.getTypeSpec()) {
            case QTS_CLASS: {
                const QoreClass* qc = as.spec.getClass();
                if (is_placeholder(qc)) {
                    return qc->getPath();
                }
                break;
            }
            case QTS_COMPLEXLIST:
            case QTS_COMPLEXSOFTLIST:
            case QTS_COMPLEXHASH:
                if (const char* path = unbound_pending_class_path(as.spec.getElementType(), depth + 1)) {
                    return path;
                }
                break;
            default:
                break;
        }
    }
    return nullptr;
}
}

//! The library's data of a pending class
/** Reference-counted by the references of the QorePendingClass object (ref(), deref()), and by the registry (a global
    pending class, until library cleanup) or by its Program (a Program-scoped one, until the Program has released its
    declarations and code); with them it holds a reference to its placeholder class.  It is kept in the registry while
    its placeholder class lives (a placeholder class that survives the release, named by a declaration that survives
    its Program, can still be bound and its class retired): it is deleted when both its references and its placeholder
    class are released.
*/
class qore_pending_class_private {
public:
    //! the path of the class, as given
    const std::string path;
    //! the name of the class: the last element of its path
    const std::string name;
    //! the Program that the pending class is scoped to, or nullptr; never dereferenced, and compared only while closed
    //! is false
    QoreProgram* const pgm;
    //! the placeholder class, whose types are the types of the pending class; valid while the pending class holds
    //! a reference to it (placeholder_ref)
    QoreClass* placeholder = nullptr;
    //! the private data of the placeholder class; valid while the pending class is in the registry, also once its
    //! class object is freed (see QorePendingClassRegistry::by_placeholder)
    qore_class_private* placeholder_priv = nullptr;
    //! true while the pending class holds a reference to its placeholder class; guarded by the registry's lock
    bool placeholder_ref = false;
    //! true while the private data is in the registry; guarded by the registry's lock
    bool registered = false;
    //! true once its references are released; guarded by the registry's lock
    bool released = false;
    //! true once its Program has released it (qore_program_release_pending_classes()): the Program can be freed, and
    //! pgm is not compared any more; guarded by the registry's lock
    bool closed = false;
    //! true while the pending class reserves its path in its scope (QorePendingClassRegistry::by_path): from the start
    //! of its creation until it is bound, the module has released its references to it, its Program has released it
    //! or library cleanup has freed the registry, whichever comes first; guarded by the registry's lock
    bool indexed = false;
    //! the class that the types are bound to; stored (release) after the specs are bound
    std::atomic<const QoreClass*> bound{nullptr};
    //! the declaration of the class bound to a Program-scoped pending class, until it is retired: its retirement
    //! orphans the pointers of the types and of their copies to it (qore_pending_class_collect_named_locked());
    //! compared, never read; guarded by the registry's lock
    QoreTypeOwner* bound_owner = nullptr;
    //! the number of references
    std::atomic<int> refs{1};
    //! the public object
    QorePendingClass* face = nullptr;
    //! the copies of the specs of the types in compound types, with the compound types; guarded by the registry's lock
    std::vector<std::pair<const QoreTypeInfo*, const QoreTypeSpec*>> copies;

    DLLLOCAL qore_pending_class_private(std::string&& path, std::string&& name, QoreProgram* pgm)
            : path(std::move(path)), name(std::move(name)), pgm(pgm) {
    }

    //! deleted with its references and its placeholder class, or when its creation fails
    DLLLOCAL ~qore_pending_class_private() {
        // its path is released before it is deleted (unindexLocked())
        assert(!indexed);
        if (placeholder_ref) {
            releasePlaceholder(placeholder);
        }
        delete face;
    }

    qore_pending_class_private(const qore_pending_class_private&) = delete;
    qore_pending_class_private& operator=(const qore_pending_class_private&) = delete;

    //! creates the public object (which the private data deletes) and the placeholder class
    DLLLOCAL void init() {
        face = new QorePendingClass(this);
        QoreClass* qc = new QoreClass(name.c_str(), path.c_str());
        qore_class_private* p = qore_class_private::get(*qc);
        // a builtin class that belongs to no binary module, and that is complete: it has no methods, members or base
        // classes, so no object is ever of it
        p->sys = true;
        p->not_module_decl = true;
        p->committed = true;
        p->initialized = true;
        p->hierarchy_initialized = true;
        p->pending_placeholder = true;
        p->spgm = nullptr;
        placeholder = qc;
        placeholder_priv = p;
        placeholder_ref = true;
        ++pending_class_registry().placeholders;
        if (pgm) {
            // a mortal declaration of its Program: freed, or retired and freed after the compound types made from its
            // types are orphaned, as a class that a module added to a namespace of the Program (qore#7540)
            p->program_local.store(true, std::memory_order_release);
            static_cast<const QoreClassTypeInfo*>(qc->getTypeInfo())->setPendingPlaceholder(qc);
            static_cast<const QoreClassTypeInfo*>(qc->getOrNothingTypeInfo())->setPendingPlaceholder(qc);
            // always retired when it is released: it is freed only after the threads that can read its types have
            // passed a quiescent point
            AutoLocker al(qore_complex_type_lock());
            qore_type_note_derived_key_locked(qc);
        }
    }

    //! validates \a cls for binding; sets \a target to the class that its type names
    /** @param will_be_global the class will be published in a namespace of no Program (checkBind())
        @param at_bind the class is checked by bind(): it must be published (a scoped one in a namespace of the
        pending class's Program)
    */
    DLLLOCAL int check(const QoreClass* cls, ExceptionSink* xsink, const QoreClass*& target, bool will_be_global,
            bool at_bind) const;

    //! returns true if the Program of a scoped pending class has released it
    DLLLOCAL bool isClosed() const {
        QorePendingClassRegistry& r = pending_class_registry();
        std::lock_guard<std::mutex> lock(r.m);
        return closed;
    }

    DLLLOCAL int bind(const QoreClass* cls, ExceptionSink* xsink);

    DLLLOCAL void ref() {
        refs.fetch_add(1, std::memory_order_relaxed);
    }

    DLLLOCAL void deref() {
        // above two references, the count is only decremented
        int cur = refs.load(std::memory_order_relaxed);
        while (cur > 2) {
            if (refs.compare_exchange_weak(cur, cur - 1, std::memory_order_acq_rel, std::memory_order_relaxed)) {
                return;
            }
        }
        // the last two are released under the registry's lock: the object is not deleted while it is held (its
        // deletion follows a release of its last reference, which takes the lock first, in release(), or happens
        // under it), so the path can be released after the decrement
        bool last;
        {
            QorePendingClassRegistry& r = pending_class_registry();
            std::lock_guard<std::mutex> lock(r.m);
            int old = refs.fetch_sub(1, std::memory_order_acq_rel);
            assert(old > 0);
            if (old == 2) {
                // one reference is left: while the path is reserved, the registry or the Program holds that one
                // (they release the path before they release their reference), so the module holds none any more
                unindexLocked(r);
            }
            last = old == 1;
        }
        if (last) {
            release();
        }
    }

    //! returns the key of the pending class in QorePendingClassRegistry::by_path
    DLLLOCAL QorePendingClassRegistry::path_key_t pathKey() const {
        return QorePendingClassRegistry::path_key_t(reinterpret_cast<uintptr_t>(pgm), std::string_view(path));
    }

    //! releases the reservation of the path, if any; the caller holds the registry's lock; allocates nothing
    DLLLOCAL void unindexLocked(QorePendingClassRegistry& r) noexcept {
        if (indexed) {
            indexed = false;
            r.by_path.erase(pathKey());
        }
    }

    //! releases the reservation of the path, if any; takes the registry's lock
    DLLLOCAL void releasePath() {
        QorePendingClassRegistry& r = pending_class_registry();
        std::lock_guard<std::mutex> lock(r.m);
        unindexLocked(r);
    }

    //! releases the reference to a placeholder class
    DLLLOCAL static void releasePlaceholder(QoreClass* qc) {
        if (qc) {
            qore_class_private::get(*qc)->deref(true, true, true);
        }
    }

private:
    //! binds the class specs of \a ti that name the placeholder to \a target; the caller holds the registry's lock
    DLLLOCAL void bindSpecs(const QoreTypeInfo* ti, const QoreClass* target) {
        for (const QoreAcceptSpec& as : ti->getAcceptSpecs()) {
            bindSpec(as.spec, target);
        }
        for (const QoreReturnSpec& rs : ti->return_vec) {
            bindSpec(rs.spec, target);
        }
    }

    DLLLOCAL void bindSpec(const QoreTypeSpec& spec, const QoreClass* target) {
        if (spec.getTypeSpec() == QTS_CLASS && spec.getClass() == placeholder) {
            spec.bindPendingClass(target);
        }
    }

    //! called with the last reference: deletes the public object and releases the placeholder class; the private data
    //! is deleted now if it is not in the registry, or when its placeholder class is freed
    DLLLOCAL void release() {
        QoreClass* qc = nullptr;
        bool del;
        {
            QorePendingClassRegistry& r = pending_class_registry();
            std::lock_guard<std::mutex> lock(r.m);
            released = true;
            // released with the first of the references of the module and of the owner to be released
            assert(!indexed);
            if (placeholder_ref) {
                placeholder_ref = false;
                qc = placeholder;
            }
            del = !registered;
            if (pgm) {
                --r.scoped;
            }
        }
        delete face;
        face = nullptr;
        // outside the locks: the release can retire the placeholder, which takes the type locks, or free it, which
        // deletes this object if it is registered (qore_pending_placeholder_destroyed())
        releasePlaceholder(qc);
        if (del) {
            delete this;
        }
    }

    friend class QorePendingClass;
    friend void qore_free_pending_classes();
};

int qore_pending_class_private::check(const QoreClass* cls, ExceptionSink* xsink, const QoreClass*& target,
        bool will_be_global, bool at_bind) const {
    // the Program of a scoped pending class can have been freed: its pointer is not compared then
    if (pgm && isClosed()) {
        xsink->raiseException("PENDING-CLASS-ERROR", "cannot bind pending class '%s': its Program has been deleted",
            path.c_str());
        return -1;
    }
    if (!cls) {
        xsink->raiseException("PENDING-CLASS-ERROR", "cannot bind pending class '%s': no class given", path.c_str());
        return -1;
    }
    // the class's members read here (ns, spgm, program_local, its types) are those of a class that the calling module
    // owns and publishes itself: they change only when the module publishes it, which it does not do concurrently
    // with its own checks; a placeholder's flag never changes after it is created
    const qore_class_private* p = qore_class_private::get(*cls);
    if (p->pending_placeholder) {
        xsink->raiseException("PENDING-CLASS-ERROR", "cannot bind pending class '%s' to the placeholder class of a "
            "pending class", path.c_str());
        return -1;
    }
    if (!p->sys) {
        xsink->raiseException("PENDING-CLASS-ERROR", "cannot bind pending class '%s' to class '%s', which is not a "
            "builtin class", path.c_str(), cls->getPath());
        return -1;
    }
    if (path != cls->getPath() || name != cls->getName()) {
        xsink->raiseException("PENDING-CLASS-ERROR", "cannot bind pending class '%s' to class '%s' (name '%s'): the "
            "path and the name of the class must be those of the pending class, spelled the same way", path.c_str(),
            cls->getPath(), cls->getName());
        return -1;
    }
    QoreProgram* cls_pgm = class_program(p);
    if (pgm) {
        if (will_be_global) {
            xsink->raiseException("PENDING-CLASS-ERROR", "cannot bind pending class '%s' of a Program to class '%s', "
                "which is to be published in a namespace of no Program", path.c_str(), cls->getPath());
            return -1;
        }
        if (cls_pgm != pgm) {
            xsink->raiseException("PENDING-CLASS-ERROR", "cannot bind pending class '%s' of a Program to class '%s', "
                "which is %s", path.c_str(), cls->getPath(), cls_pgm ? "a class of another Program"
                : "not a class of a Program");
            return -1;
        }
        // bound, the class must be published in the Program's namespace, which makes it a mortal declaration of the
        // Program, whose retirement orphans the types of the pending class
        if (at_bind && !p->program_local.load(std::memory_order_acquire)) {
            xsink->raiseException("PENDING-CLASS-ERROR", "cannot bind pending class '%s' of a Program to class '%s', "
                "which is not published in a namespace of the Program yet; publish it before bind()", path.c_str(),
                cls->getPath());
            return -1;
        }
    } else if (p->program_local.load(std::memory_order_acquire) || p->getNamespaceProgram()
            || (cls_pgm && !will_be_global)) {
        // a class created for a Program (QoreBuiltinClass(QoreProgram*, ...)) belongs to it until it is added to a
        // namespace of no Program, which clears its Program: it can be bound to a global pending class then, or
        // validated before as a class that will be published so (will_be_global)
        xsink->raiseException("PENDING-CLASS-ERROR", "cannot bind global pending class '%s' to class '%s', which is "
            "a class of a Program (created for it, or in a namespace of it); use a pending class of that Program "
            "(qore_create_program_pending_class()), or a class of no Program (one that will be published in a "
            "namespace of no Program: checkBind() with will_be_global)", path.c_str(), cls->getPath());
        return -1;
    }
    // the types of the pending class are plain class types: the class's must be too
    const QoreTypeInfo* ti = cls->getTypeInfo();
    const QoreTypeInfo* oti = cls->getOrNothingTypeInfo();
    if (!ti || !oti || typeid(*ti) != typeid(QoreClassTypeInfo) || typeid(*oti) != typeid(QoreClassOrNothingTypeInfo)
            || ti->getFirstAcceptSpec().spec.getClass() != oti->getFirstAcceptSpec().spec.getClass()) {
        xsink->raiseException("PENDING-CLASS-ERROR", "cannot bind pending class '%s' to class '%s', whose type is "
            "not a plain class type", path.c_str(), cls->getPath());
        return -1;
    }
    target = ti->getFirstAcceptSpec().spec.getClass();
    assert(target);
    const QoreClass* old = bound.load(std::memory_order_acquire);
    if (old && old != target) {
        xsink->raiseException("PENDING-CLASS-ERROR", "cannot bind pending class '%s' to class '%s' (class ID %d): it "
            "is already bound to another class (class ID %d)", path.c_str(), cls->getPath(), target->getID(),
            old->getID());
        return -1;
    }
    return 0;
}

int qore_pending_class_private::bind(const QoreClass* cls, ExceptionSink* xsink) {
    // a pending class whose Program has released it is not bound: the Program is deleted, and the class with it
    if (pgm && isClosed()) {
        return 0;
    }
    const QoreClass* target = nullptr;
    // the checks of checkBind(), as the class is now: a class published as checkBind() was told passes them
    if (check(cls, xsink, target, false, true)) {
        return -1;
    }
    // the scope of the class, as checkBind() was told it would be
    assert(pgm ? class_program(qore_class_private::get(*cls)) == pgm
        : !class_program(qore_class_private::get(*cls)));
    const QoreClass* other = nullptr;
    {
        // the complex types lock first: a union or wildcard type copies the specs of the types under it
        // (qore_pending_class_track_copied_specs()), so that a copy reads either the placeholder, and is registered,
        // or the class; neither lock is held by code that calls module code
        AutoLocker al(qore_complex_type_lock());
        if (pgm) {
            // the class is retired, not freed, when it is released, so that its retirement orphans the pointers of the
            // types and of their copies to it (qore_pending_class_collect_named_locked()); recorded by checkBind(),
            // so that this allocates nothing
            try {
                qore_type_note_derived_key_locked(target);
            } catch (const std::bad_alloc&) {
                // only without a successful checkBind(): nothing is changed
                xsink->outOfMemory();
                return -1;
            }
        }
        QorePendingClassRegistry& r = pending_class_registry();
        std::lock_guard<std::mutex> lock(r.m);
        // released by its Program since the check: not bound (see above)
        if (closed) {
            return 0;
        }
        const QoreClass* old = bound.load(std::memory_order_relaxed);
        if (old == target) {
            return 0;
        }
        if (old) {
            // bound to another class by another thread since the check: only if the module binds a pending class to
            // two classes at once
            other = old;
        } else {
            // no allocation from here on: the specs of the types and their copies name the class first, then the
            // binding is published (release), so that a thread that finds it bound finds them bound
            bindSpecs(placeholder->getTypeInfo(), target);
            bindSpecs(placeholder->getOrNothingTypeInfo(), target);
            for (auto& i : copies) {
                i.second->bindPendingClass(target);
            }
            if (pgm) {
                bound_owner = &qore_class_private::get(*const_cast<QoreClass*>(target))->type_owner;
            }
            bound.store(target, std::memory_order_release);
            // the path is free in its scope once the pending class is bound (allocates nothing)
            unindexLocked(r);
        }
    }
    if (other) {
        xsink->raiseException("PENDING-CLASS-ERROR", "cannot bind pending class '%s' to class '%s' (class ID %d): it "
            "is already bound to another class (class ID %d)", path.c_str(), cls->getPath(), target->getID(),
            other->getID());
        return -1;
    }
    return 0;
}

const QoreTypeInfo* QorePendingClass::getTypeInfo(bool or_nothing) const {
    assert(priv->placeholder);
    return or_nothing ? priv->placeholder->getOrNothingTypeInfo() : priv->placeholder->getTypeInfo();
}

int QorePendingClass::checkBind(const QoreClass* cls, ExceptionSink* xsink) const {
    return checkBind(cls, xsink, false);
}

int QorePendingClass::checkBind(const QoreClass* cls, ExceptionSink* xsink, bool will_be_global) const {
    const QoreClass* target = nullptr;
    if (priv->check(cls, xsink, target, will_be_global, false)) {
        return -1;
    }
    if (priv->pgm) {
        // what bind() records is allocated now, so that bind() allocates nothing; harmless if bind() does not follow:
        // the class is retired instead of freed
        try {
            AutoLocker al(qore_complex_type_lock());
            qore_type_note_derived_key_locked(target);
        } catch (const std::bad_alloc&) {
            xsink->outOfMemory();
            return -1;
        }
    }
    return 0;
}

int QorePendingClass::bind(QoreClass* cls, ExceptionSink* xsink) {
    return priv->bind(cls, xsink);
}

bool QorePendingClass::isBound() const {
    return priv->bound.load(std::memory_order_acquire) != nullptr;
}

const QoreClass* QorePendingClass::getClass() const {
    return priv->bound.load(std::memory_order_acquire);
}

QoreProgram* QorePendingClass::getProgram() const {
    // nullptr once the Program has released the pending class: it can have been freed
    return priv->pgm && !priv->isClosed() ? priv->pgm : nullptr;
}

const char* QorePendingClass::getPath() const {
    return priv->path.c_str();
}

const char* QorePendingClass::getName() const {
    return priv->name.c_str();
}

void QorePendingClass::ref() const {
    priv->ref();
}

void QorePendingClass::deref() {
    // can delete this object
    priv->deref();
}

//! returns the reason why a pending class cannot be created now in the scope of \a pp, or nullptr; the caller holds the
//! registry's lock
static const char* pending_class_refused_locked(const QorePendingClassRegistry& r, const qore_program_private* pp) {
    if (r.freed) {
        // created after library cleanup (by a C++ static destructor)
        return "the library has been cleaned up";
    }
    if (pp && pp->pending_classes_closed) {
        return "its Program is being deleted";
    }
    return nullptr;
}

static QorePendingClass* qore_create_pending_class_intern(QoreProgram* pgm, const char* path, ExceptionSink* xsink) {
    size_t len = path ? strlen(path) : 0;
    if (!len || (len >= 2 && !strcmp(path + len - 2, "::"))) {
        xsink->raiseException("PENDING-CLASS-ERROR", "cannot create a pending class with the path '%s': a path "
            "ending with the name of the class is required", path ? path : "");
        return nullptr;
    }
    const char* name = path;
    for (const char* p = strstr(path, "::"); p; p = strstr(p + 2, "::")) {
        name = p + 2;
    }

    qore_program_private* pp = pgm ? qore_program_private::get(*pgm) : nullptr;
    QorePendingClassRegistry& r = pending_class_registry();
    std::unique_ptr<qore_pending_class_private> holder;
    try {
        holder.reset(new qore_pending_class_private(std::string(path), std::string(name), pgm));
    } catch (const std::bad_alloc&) {
        xsink->outOfMemory();
        return nullptr;
    }

    // the path is reserved in its scope first, atomically with the check that no other pending class reserves it: a
    // refused creation creates no placeholder class, and of two threads that create the same path at once, one gets
    // the pending class and the other a refusal
    {
        std::unique_lock<std::mutex> lock(r.m);
        const char* refused = pending_class_refused_locked(r, pp);
        bool duplicate = false;
        if (!refused) {
            QorePendingClassRegistry::path_key_t key = holder->pathKey();
            auto i = r.by_path.lower_bound(key);
            if (i != r.by_path.end() && i->first == key) {
                duplicate = true;
            } else {
                try {
                    r.by_path.emplace_hint(i, key, holder.get());
                } catch (const std::bad_alloc&) {
                    // nothing is changed
                    lock.unlock();
                    xsink->outOfMemory();
                    return nullptr;
                }
                holder->indexed = true;
            }
        }
        if (refused || duplicate) {
            lock.unlock();
            if (duplicate) {
                xsink->raiseException("PENDING-CLASS-ERROR", "cannot create pending class '%s': %s has a pending "
                    "class with this path that is not bound yet; use that one, or create a new one once it is bound or "
                    "its references are released", path, pgm ? "its Program" : "the global scope");
            } else {
                xsink->raiseException("PENDING-CLASS-ERROR", "cannot create pending class '%s': %s", path, refused);
            }
            return nullptr;
        }
    }

    // from here on, a failure releases the reservation of the path, and the private data its placeholder class
    try {
        holder->init();
        std::unique_lock<std::mutex> lock(r.m);
        // library cleanup or the deletion of the Program can have started while the placeholder class was created
        if (const char* refused = pending_class_refused_locked(r, pp)) {
            holder->unindexLocked(r);
            lock.unlock();
            xsink->raiseException("PENDING-CLASS-ERROR", "cannot create pending class '%s': %s", path, refused);
            // the private data releases its placeholder class
            return nullptr;
        }
        if (pp) {
            pp->pending_classes.push_back(holder.get());
        }
        try {
            r.by_placeholder.emplace(holder->placeholder, holder.get());
        } catch (...) {
            if (pp) {
                pp->pending_classes.pop_back();
            }
            throw;
        }
        holder->registered = true;
        // the reference of the registry or of the Program
        holder->refs.store(2, std::memory_order_relaxed);
        if (pp) {
            ++r.scoped;
        }
        return holder.release()->face;
    } catch (const std::bad_alloc&) {
        // the lock taken in the block above is released by now
        holder->releasePath();
        xsink->outOfMemory();
        return nullptr;
    } catch (...) {
        // any other exception: the reservation is released before the private data is deleted
        holder->releasePath();
        throw;
    }
}

QorePendingClass* qore_create_pending_class(const char* path, ExceptionSink* xsink) {
    return qore_create_pending_class_intern(nullptr, path, xsink);
}

QorePendingClass* qore_create_program_pending_class(QoreProgram* pgm, const char* path, ExceptionSink* xsink) {
    if (!pgm) {
        xsink->raiseException("PENDING-CLASS-ERROR", "cannot create a pending class of a Program: no Program given");
        return nullptr;
    }
    return qore_create_pending_class_intern(pgm, path, xsink);
}

void qore_pending_class_track_copied_specs(const QoreTypeInfo* ti) {
    QorePendingClassRegistry& r = pending_class_registry();
    // the specs that name a placeholder, and the other class specs (which can name a class bound to a Program-scoped
    // pending class), collected first
    std::vector<const QoreTypeSpec*> specs;
    std::vector<const QoreTypeSpec*> class_specs;
    auto collect = [&](const QoreTypeSpec& spec) {
        if (spec.getTypeSpec() != QTS_CLASS) {
            return;
        }
        if (is_placeholder(spec.getClass())) {
            specs.push_back(&spec);
        } else {
            class_specs.push_back(&spec);
        }
    };
    for (const QoreAcceptSpec& as : ti->getAcceptSpecs()) {
        collect(as.spec);
    }
    for (const QoreReturnSpec& rs : ti->return_vec) {
        collect(rs.spec);
    }
    if (specs.empty() && class_specs.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(r.m);
    // the copies of the specs of pending classes, with the room for them made first, so that a failure registers none
    // of them
    std::vector<std::pair<qore_pending_class_private*, const QoreTypeSpec*>> todo;
    todo.reserve(specs.size());
    for (const QoreTypeSpec* spec : specs) {
        auto i = r.by_placeholder.find(spec->getClass());
        // a placeholder class whose pending class is freed (at library cleanup) is never bound
        if (i == r.by_placeholder.end()) {
            continue;
        }
        qore_pending_class_private* p = i->second;
        if (p->copies.capacity() - p->copies.size() < specs.size()) {
            // geometric growth; enough for every copy of this type
            p->copies.reserve(std::max<size_t>(8, 2 * p->copies.size() + specs.size()));
        }
        todo.emplace_back(p, spec);
    }
    // a copy of the spec of a Program-scoped pending class bound to its class: the compound type names the class, and
    // is orphaned from it when it is retired
    if (!class_specs.empty()) {
        try {
            for (auto& i : r.by_placeholder) {
                qore_pending_class_private* p = i.second;
                if (!p->bound_owner) {
                    continue;
                }
                const QoreClass* b = p->bound.load(std::memory_order_relaxed);
                for (const QoreTypeSpec* spec : class_specs) {
                    if (spec->getClass() == b) {
                        qore_type_note_named_locked(p->bound_owner, ti);
                        break;
                    }
                }
            }
        } catch (...) {
            // the compound type is freed by the caller: no record of it is left
            qore_type_unnote_named_locked(ti, nullptr);
            throw;
        }
    }
    for (auto& i : todo) {
        // a copy is bound now if its pending class is bound (not possible while the complex types lock is held, which
        // the binding takes, but kept for a caller that does not hold it); every copy is kept for the retirement of
        // the class bound
        if (const QoreClass* target = i.first->bound.load(std::memory_order_relaxed)) {
            i.second->bindPendingClass(target);
        }
        i.first->copies.emplace_back(ti, i.second);
        ++r.copy_count;
    }
}

//! Removes the copies made by the compound types for which \a is_removed returns true from the pending classes
template <typename F>
static void qore_pending_class_untrack_copies_if(F is_removed) noexcept {
    QorePendingClassRegistry& r = pending_class_registry();
    if (!r.copy_count.load(std::memory_order_relaxed)) {
        return;
    }
    std::lock_guard<std::mutex> lock(r.m);
    for (auto& i : r.by_placeholder) {
        auto& copies = i.second->copies;
        size_t before = copies.size();
        copies.erase(std::remove_if(copies.begin(), copies.end(),
            [&is_removed](const std::pair<const QoreTypeInfo*, const QoreTypeSpec*>& c) {
                return is_removed(c.first);
            }), copies.end());
        r.copy_count -= before - copies.size();
    }
}

void qore_pending_class_untrack_copied_types(const std::vector<QoreTypeInfo*>& types) {
    if (types.empty()) {
        return;
    }
    qore_pending_class_untrack_copies_if([&types](const QoreTypeInfo* ti) {
        return std::find(types.begin(), types.end(), ti) != types.end();
    });
}

void qore_pending_class_untrack_copied_type(const QoreTypeInfo* ti) noexcept {
    qore_pending_class_untrack_copies_if([ti](const QoreTypeInfo* t) {
        return t == ti;
    });
}

void qore_pending_class_collect_named_locked(QoreTypeOwner* retiring, std::set<const QoreTypeInfo*>& named,
        std::vector<const QoreClass*>& held) {
    QorePendingClassRegistry& r = pending_class_registry();
    std::lock_guard<std::mutex> lock(r.m);
    for (auto& i : r.by_placeholder) {
        qore_pending_class_private* p = i.second;
        if (p->bound_owner != retiring) {
            continue;
        }
        // the room is made first, so that a failure changes nothing
        held.reserve(held.size() + 1);
        // the placeholder class is kept while the types are orphaned without the locks: a retired placeholder is
        // freed only when its retirement reference is its last one (qore_type_retirement_free())
        qore_class_private* pp = p->placeholder_priv;
        if (!pp->refs.optRef()) {
            // its count is zero: the complex types lock, which the caller holds, tells the two cases apart
            if (pp->type_owner.type_owner_freeing) {
                // qore_type_retirement_free() is freeing it: its class object can be freed already (the key is not
                // dereferenced), and the entry is removed once this lock is released; its types and the compound
                // types that copied their specs are freed with it, and no thread reads them any more
                p->bound_owner = nullptr;
                ++r.skipped;
                continue;
            }
            // its last reference was released, and it is being retired (or is about to be) by
            // qore_type_owner_released(), which keeps it: its class object lives, it lives on retired after the
            // class bound is freed, and its types and their copies must be orphaned from the class like those of a
            // live placeholder.  This holds because only the placeholder of a Program-scoped pending class can be
            // found here (bound_owner is set only for one), and such a placeholder is a mortal declaration whose key
            // is a derived-type key from its creation (init()), so it is always retired, never freed directly, when
            // its last reference is released.  The retirement handles a reference taken now: a placeholder that has
            // references when its retirement takes the lock is kept by them, and the release of a reference taken
            // once it is retired leaves the decision to the retiring thread
            assert(pp->program_local.load(std::memory_order_acquire));
            pp->refs.ROreference();
        }
        // the class object lives while the reference is held: released by the caller, also if this function throws
        held.push_back(p->placeholder_priv->cls);
        ++r.collected;
        // the types of the pending class and their copies name the class retiring: they are orphaned from it with the
        // derived types that name it
        named.insert(p->placeholder_priv->getTypeInfo());
        named.insert(p->placeholder_priv->getOrNothingTypeInfo());
        for (auto& c : p->copies) {
            named.insert(c.first);
        }
        // the class is not compared any more: its address can be reused once it is freed
        p->bound_owner = nullptr;
    }
}

void qore_pending_class_release_held(const std::vector<const QoreClass*>& held) {
    for (const QoreClass* qc : held) {
        qore_class_private::get(*const_cast<QoreClass*>(qc))->deref(false, false, false);
    }
}

const char* qore_type_unbound_pending_class_path(const QoreTypeInfo* ti) {
    return unbound_pending_class_path(ti, 0);
}

#ifdef DEBUG
namespace {
constexpr int QORE_DBG_PENDING_HOLD_POINTS = 3;

//! The holds of qore_dbg_pending_placeholder_hold_arm(), by point (QoreDbgPendingHoldPoint)
struct QoreDbgPendingPlaceholderHolds {
    std::mutex m;
    std::condition_variable cond;
    //! the points that are armed: changed with the lock, read without it where the code passes a point, so that a point
    //! that no test armed does nothing: it takes no lock and starts no wait
    std::atomic<bool> armed[QORE_DBG_PENDING_HOLD_POINTS] = {false, false, false};
    bool held[QORE_DBG_PENDING_HOLD_POINTS] = {false, false, false};
    bool released[QORE_DBG_PENDING_HOLD_POINTS] = {false, false, false};
    //! a thread waits in qore_dbg_pending_placeholder_wait_held() for the point (quiescent: see its caller)
    bool waiting[QORE_DBG_PENDING_HOLD_POINTS] = {false, false, false};
};

QoreDbgPendingPlaceholderHolds& qore_dbg_pending_placeholder_holds() {
    // never destroyed: code run at exit can still reach it (qore#8450)
    static QoreNeverDestroyedLocal<QoreDbgPendingPlaceholderHolds> h;
    return h.get();
}

//! holds the calling thread at the point, if armed, until qore_dbg_pending_placeholder_release()
void qore_dbg_pending_placeholder_hold_point(int point) {
    QoreDbgPendingPlaceholderHolds& h = qore_dbg_pending_placeholder_holds();
    if (!h.armed[point].load(std::memory_order_acquire)) {
        return;
    }
    std::unique_lock<std::mutex> lock(h.m);
    if (!h.armed[point]) {
        return;
    }
    // one hold per arming
    h.armed[point] = false;
    h.held[point] = true;
    h.cond.notify_all();
    h.cond.wait(lock, [&h, point] () { return h.released[point]; });
    h.held[point] = false;
    h.released[point] = false;
    h.cond.notify_all();
}
}

void qore_dbg_pending_placeholder_hold_arm(int point) {
    assert(point >= 0 && point < QORE_DBG_PENDING_HOLD_POINTS);
    QoreDbgPendingPlaceholderHolds& h = qore_dbg_pending_placeholder_holds();
    std::lock_guard<std::mutex> lock(h.m);
    h.armed[point] = true;
    h.released[point] = false;
}

bool qore_dbg_pending_placeholder_wait_held(int point) {
    assert(point >= 0 && point < QORE_DBG_PENDING_HOLD_POINTS);
    QoreDbgPendingPlaceholderHolds& h = qore_dbg_pending_placeholder_holds();
    std::unique_lock<std::mutex> lock(h.m);
    h.waiting[point] = true;
    h.cond.notify_all();
    h.cond.wait(lock, [&h, point] () { return h.held[point] || !h.armed[point]; });
    h.waiting[point] = false;
    return h.held[point];
}

bool qore_dbg_pending_placeholder_wait_waiter(int point, int timeout_ms) {
    assert(point >= 0 && point < QORE_DBG_PENDING_HOLD_POINTS);
    QoreDbgPendingPlaceholderHolds& h = qore_dbg_pending_placeholder_holds();
    std::unique_lock<std::mutex> lock(h.m);
    return h.cond.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&h, point] () { return h.waiting[point]; });
}

void qore_dbg_pending_placeholder_release(int point) {
    assert(point >= 0 && point < QORE_DBG_PENDING_HOLD_POINTS);
    QoreDbgPendingPlaceholderHolds& h = qore_dbg_pending_placeholder_holds();
    std::lock_guard<std::mutex> lock(h.m);
    h.armed[point] = false;
    if (h.held[point]) {
        h.released[point] = true;
    }
    h.cond.notify_all();
}

void qore_dbg_pending_placeholder_retiring(const QoreTypeOwner* owner) {
    if (!qore_dbg_pending_placeholder_holds().armed[QORE_DBG_PENDING_HOLD_RETIRING].load(std::memory_order_acquire)) {
        return;
    }
    bool placeholder = false;
    {
        QorePendingClassRegistry& r = pending_class_registry();
        std::lock_guard<std::mutex> lock(r.m);
        for (auto& i : r.by_placeholder) {
            if (static_cast<const QoreTypeOwner*>(&i.second->placeholder_priv->type_owner) == owner) {
                placeholder = true;
                break;
            }
        }
    }
    if (placeholder) {
        qore_dbg_pending_placeholder_hold_point(QORE_DBG_PENDING_HOLD_RETIRING);
    }
}
#endif

#ifdef DEBUG
void qore_dbg_pending_orphaning_hold() {
    // the caller has types that are retired and not in the retirement list yet: a wait frees the retired types that no
    // thread reads when it ends, and with them classes that these types can name, so a wait starts only if a test armed
    // the point (qore#9864)
    if (!qore_dbg_pending_placeholder_holds().armed[QORE_DBG_PENDING_HOLD_ORPHANING].load(std::memory_order_acquire)) {
        return;
    }
    QoreTypeQuiescentWaitHelper qwh;
    qore_dbg_pending_placeholder_hold_point(QORE_DBG_PENDING_HOLD_ORPHANING);
}
#endif

void qore_pending_placeholder_destroyed(const qore_class_private* p) {
#ifdef DEBUG
    // its class object is freed, and its entry is still in the registry (see QorePendingClassRegistry::by_placeholder)
    qore_dbg_pending_placeholder_hold_point(QORE_DBG_PENDING_HOLD_FREE);
#endif
    // the records that name the types, which are freed
    qore_type_unnote_named(p->getTypeInfo(), p->getOrNothingTypeInfo());
    qore_pending_class_private* del = nullptr;
    QorePendingClassRegistry& r = pending_class_registry();
    {
        std::lock_guard<std::mutex> lock(r.m);
        auto i = r.by_placeholder.find(p->cls);
        if (i != r.by_placeholder.end()) {
            qore_pending_class_private* priv = i->second;
            r.by_placeholder.erase(i);
            priv->registered = false;
            // released already with the references, which keep the placeholder class
            assert(!priv->indexed);
            priv->unindexLocked(r);
            // the copies name compound types that are retired with the placeholder; not read any more
            r.copy_count -= priv->copies.size();
            std::vector<std::pair<const QoreTypeInfo*, const QoreTypeSpec*>>().swap(priv->copies);
            if (priv->released) {
                del = priv;
            }
        }
    }
    --r.placeholders;
    delete del;
}

void qore_program_release_pending_classes(qore_program_private* pp) {
    std::vector<qore_pending_class_private*> l;
    {
        QorePendingClassRegistry& r = pending_class_registry();
        std::lock_guard<std::mutex> lock(r.m);
        pp->pending_classes_closed = true;
        l.swap(pp->pending_classes);
        for (qore_pending_class_private* p : l) {
            // the Program can be freed from now on: its paths are released, so that a later Program at the same
            // address finds none of them
            p->closed = true;
            p->unindexLocked(r);
        }
    }
    for (qore_pending_class_private* p : l) {
        p->deref();
    }
}

void qore_free_pending_classes() {
    std::vector<qore_pending_class_private*> globals;
    std::vector<QoreClass*> placeholders;
    std::vector<qore_pending_class_private*> unreferenced;
    {
        QorePendingClassRegistry& r = pending_class_registry();
        std::lock_guard<std::mutex> lock(r.m);
        r.freed = true;
        for (auto& i : r.by_placeholder) {
            qore_pending_class_private* p = i.second;
            p->registered = false;
            p->indexed = false;
            p->bound_owner = nullptr;
            r.copy_count -= p->copies.size();
            p->copies.clear();
            if (p->placeholder_ref) {
                // every placeholder that a pending class still holds is freed now
                p->placeholder_ref = false;
                placeholders.push_back(p->placeholder);
            }
            if (p->released) {
                // its references are released: only its placeholder class kept it
                unreferenced.push_back(p);
            } else if (!p->pgm) {
                globals.push_back(p);
            }
        }
        r.by_placeholder.clear();
        // every path is released: no pending class can be created any more
        r.by_path.clear();
    }
    for (QoreClass* qc : placeholders) {
        qore_pending_class_private::releasePlaceholder(qc);
    }
    for (qore_pending_class_private* p : unreferenced) {
        delete p;
    }
    // the references of the registry: the private data of a global pending class whose QorePendingClass object is
    // still referenced stays until that reference is released
    for (qore_pending_class_private* p : globals) {
        p->deref();
    }
}

void qore_dbg_pending_class_counts(int64& placeholders, int64& scoped, int64& collected, int64& skipped,
        int64& copies) {
    QorePendingClassRegistry& r = pending_class_registry();
    placeholders = r.placeholders.load();
    scoped = r.scoped.load();
    collected = r.collected.load();
    skipped = r.skipped.load();
    copies = static_cast<int64>(r.copy_count.load());
}
