/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_logger.h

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

#ifndef _QORE_MODULE_LOGGER_QORE_LOGGER_H

#define _QORE_MODULE_LOGGER_QORE_LOGGER_H

#include "qore/Qore.h"

#include <atomic>
#include <set>
#include <type_traits>
#include <utility>
#include <vector>

#ifndef HOSTNAMEBUFSIZE
#define HOSTNAMEBUFSIZE 512
#endif

//! A field that the visitor of a logger class reads with the lock of its fields (values_m) held (qore#8061)
/** The field cannot be assigned: it is changed only by exchange() and update(), which take the lock that they are
    given, so that no setter can change it without that lock.  It is read without that lock by the code that the lock
    of the setters serializes, and by the visitor with values_m held.  Nothing that runs under the lock may throw, take
    another lock, call Qore code or release a value: the old value that exchange() returns is released by the caller
    after the lock.
*/
template <typename T>
class QoreLoggerVisitedField {
public:
    DLLLOCAL QoreLoggerVisitedField() = default;

    //! Creates the field with its value before the object is published (no lock is needed then)
    DLLLOCAL explicit QoreLoggerVisitedField(T v) : v(std::move(v)) {
    }

    QoreLoggerVisitedField(const QoreLoggerVisitedField&) = delete;
    QoreLoggerVisitedField& operator=(const QoreLoggerVisitedField&) = delete;

    //! Returns the value
    DLLLOCAL operator const T&() const {
        return v;
    }

    //! Returns the value
    DLLLOCAL const T& get() const {
        return v;
    }

    //! Accesses the value: the pointer for a pointer field, the value otherwise
    DLLLOCAL auto operator->() const {
        if constexpr (std::is_pointer_v<T>) {
            return v;
        } else {
            return &v;
        }
    }

    //! Returns an iterator to the first element of a container field
    DLLLOCAL auto begin() const {
        return v.begin();
    }

    //! Returns an iterator past the last element of a container field
    DLLLOCAL auto end() const {
        return v.end();
    }

    //! Returns the number of elements of a container field
    DLLLOCAL auto size() const {
        return v.size();
    }

    //! Sets the value with \a m held and returns the old value, which the caller releases after the lock
    DLLLOCAL T exchange(QoreThreadLock& m, T nv) {
        AutoLocker al(m);
        std::swap(v, nv);
        return nv;
    }

    //! Changes the value in place with \a m held; \a f must not throw, take a lock, call Qore code or release a value
    template <typename F>
    DLLLOCAL void update(QoreThreadLock& m, F&& f) {
        static_assert(std::is_nothrow_invocable_v<F&, T&>, "the change made with the lock held must not throw");
        AutoLocker al(m);
        f(v);
    }

private:
    T v{};
};

//! Checks a change of \a self, an object of a logger class, by the calling code (qore#8245)
/** Refuses restricted code a change of a shared object outside the object's own update scope (also of an object that
    SandboxManager::shareObject() shared, which no registration accepted: the state that the logger classes keep
    outside their members is protected only by such a check), then checks the change as one of an object that a
    process-wide registration accepted (qore_check_registered_object_change())

    @return 0 if the change is allowed, -1 if an exception was raised
*/
DLLLOCAL int qore_logger_check_change(const QoreObject* self, QoreRegisteredChangeKind kind, const QoreValue* values,
        size_t count, const char* what, ExceptionSink* xsink);

//! Marks the values that a setter of a logger class stores in a member of \a self (or keeps) before the setter takes
//! its own lock, as qore_registered_object_mark_store() requires (qore#7882)
/** The member write that the setter makes with its lock held then finds only objects that are marked and read
    already: no walk waits for a lock, runs a destructor or calls Qore code with the lock of the logger class held,
    which that code can need (a destructor that logs, for one).  The setter calls mark() before it takes its lock and
    registeredMeanwhile() with the lock held: if a registration accepted \a self in between, it releases the lock and
    calls mark() again.  Each value is marked on its own, so that for code that a sandbox governs, which the call checks
    instead, an object value whose contents are still to be read is read first.
*/
class QoreLoggerStoreMark {
public:
    DLLLOCAL QoreLoggerStoreMark(const QoreObject* self) : self(self) {
    }

    //! marks \a v; returns -1 with an exception raised if it cannot be marked (the setter does not store it)
    DLLLOCAL int mark(const QoreValue v, ExceptionSink* xsink) {
        if (!started) {
            was_registered = qore_object_is_registered(self);
            started = true;
        }
        return qore_registered_object_mark_store(self, v, xsink);
    }

    //! marks the elements of \a l (the objects that a list member of \a self holds now, which the setter stores
    //! again); returns -1 with an exception raised if they cannot be marked
    DLLLOCAL int markElements(const QoreListNode* l, ExceptionSink* xsink) {
        if (!started) {
            was_registered = qore_object_is_registered(self);
            started = true;
        }
        if (l) {
            ConstListIterator i(l);
            while (i.next()) {
                if (qore_registered_object_mark_store(self, i.getValue(), xsink)) {
                    return -1;
                }
            }
        }
        return 0;
    }

    //! returns true if a registration accepted \a self since the first mark: the setter releases its lock and starts
    //! again; called with the lock held
    DLLLOCAL bool registeredMeanwhile() {
        bool rv = !was_registered && qore_object_is_registered(self);
        started = false;
        return rv;
    }

private:
    const QoreObject* self;
    bool was_registered = false;
    bool started = false;
};

#ifdef DEBUG
//! Makes the visitor of the private data of a logger class say that its values cannot be read now while code runs
//! (dbg_logger_values_busy(), tests of the registration walks, qore#8061)
/** The visitors of the logger classes wait for the lock of the fields that they read, which no thread holds for long,
    and so never say that themselves: this gives the tests a visitor that does, as qore_private_data_values_busy()
    describes
*/
class QoreLoggerDbgValuesBusy {
public:
    //! runs \a code; while it runs, busy() returns true
    DLLLOCAL void run(const ResolvedCallReferenceNode* code, ExceptionSink* xsink) {
        ++count;
        ON_BLOCK_EXIT([this] () { --count; });
        code->execValue(nullptr, xsink).discard(xsink);
    }

    //! returns true while run() runs code; the visitor then returns nullptr
    DLLLOCAL bool busy() {
        if (count.load()) {
            qore_private_data_values_busy();
            return true;
        }
        return false;
    }

private:
    std::atomic<int> count{0};
};
#endif

//! Finds the method that an object of the class calls for the name, also when it is inherited with private:internal
/** QoreClass::findMethod() finds only the methods that the caller can access, and the methods of a class inherited
    with private:internal inheritance are not accessible to the caller of the lookup, so findMethod() returns nullptr
    for a class that inherits a class of this module (or a class that inherits one, such as \c RestClient) with
    private:internal inheritance, although the code of the inherited class calls the methods on its own object
    (qore#9310).  In that case the hierarchy is searched in the order of the lookup (the class, then its parent
    classes in their declaration order, depth first), regardless of access.

    @return the method, or nullptr if no class of the hierarchy has a method of the name; the caller checks it
*/
DLLLOCAL inline const QoreMethod* qore_logger_find_method(const QoreClass& cls, const char* name) {
    const QoreMethod* m = cls.findMethod(name);
    if (m) {
        return m;
    }
    // a class is visited once: the hierarchy can have diamonds; the stack makes the walk iterative
    std::set<qore_classid_t> seen;
    std::vector<const QoreClass*> stack;
    stack.push_back(&cls);
    while (!stack.empty()) {
        const QoreClass* c = stack.back();
        stack.pop_back();
        if (!seen.insert(c->getID()).second) {
            continue;
        }
        m = c->findLocalMethod(name);
        if (m) {
            return m;
        }
        // push the parents in reverse so that the first parent is visited first
        std::vector<const QoreClass*> parents;
        QoreParentClassIterator i(*c);
        while (i.next()) {
            parents.push_back(&i.getParentClass());
        }
        for (auto pi = parents.rbegin(); pi != parents.rend(); ++pi) {
            stack.push_back(*pi);
        }
    }
    return nullptr;
}

//! Calls the method of the object, or raises LOGGER-ERROR if there is none (it is never dereferenced as nullptr)
DLLLOCAL inline QoreValue qore_logger_eval_method(QoreObject* self, const QoreMethod* m, const char* name,
        const QoreListNode* args, ExceptionSink* xsink) {
    if (!m) {
        xsink->raiseException("LOGGER-ERROR", "class '%s' has no %s() method to call", self->getClassName(), name);
        return QoreValue();
    }
    return self->evalMethod(*m, args, xsink);
}

#ifdef DEBUG
enum QoreLoggerStaticHoldTarget {
    QLSH_LEVEL = 0,
    QLSH_EVENT = 1,
    QLSH_LAYOUT = 2,
};

//! Parks the first reader thread entering the target static-read lock while armed (qore#9070 deterministic race test)
DLLLOCAL void qore_logger_dbg_hold_read(QoreLoggerStaticHoldTarget target);
//! Signals that the target del() has arrived before acquiring its write/exclusive lock
DLLLOCAL void qore_logger_dbg_del_arrived(QoreLoggerStaticHoldTarget target);
//! Signals that the target del() has finished releasing its statics
DLLLOCAL void qore_logger_dbg_del_finished(QoreLoggerStaticHoldTarget target);
#endif

#endif
