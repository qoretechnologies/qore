/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QorePollOperationValues.h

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

#ifndef _QORE_INTERN_QOREPOLLOPERATIONVALUES_H
#define _QORE_INTERN_QOREPOLLOPERATIONVALUES_H

#include "qore/AbstractPrivateData.h"
#include "qore/QoreThreadLock.h"

#include <atomic>
#include <mutex>
#include <vector>

class AbstractAsyncAction;
class InputStream;
class QoreListNode;
class QoreObject;
class SocketPollOperationBase;

//! A poll operation of the library that gives the Qore values that it holds to the registration checks (qore#9732)
/** An operation class derives from this class as well as from its poll operation class.  It is internal: binary modules
    derive from the public poll operation classes, whose layout and virtual methods therefore do not change, and an
    operation of a type that is neither known to hold no values nor derived from this class is refused (see
    qore_poll_operation_check_values()).

    See design/module-sandboxing-audit-guide.md
*/
class QorePollOperationValues {
public:
    //! Adds a new reference to each value that the operation holds to \a values
    /** The \c "sock" and \c "goal" values of a SocketPollOperationMembers base are given by the caller, and the members
        of the operation's object are read with the object.

        Called from any thread, while other threads run the operation: each value is read with the lock that protects
        it, taken with QorePollOperationValueLock, and no reference is released while a lock is held.  A field that only
        the I/O thread uses, without a lock, must not be read here: if it can hold a value, the operation is refused.

        @param values the list to add the values to

        @return 0 if all values were given, -1 if they cannot be read (the check then refuses the operation)

        @throw std::bad_alloc is handled by the caller
    */
    DLLLOCAL virtual int getValuesForCheck(QoreListNode& values) const = 0;

protected:
    DLLLOCAL ~QorePollOperationValues() = default;
};

//! Holds a lock of a poll operation while its values are read (qore#9732)
/** Waits for the lock, unless the check must not wait (qore_private_data_visit_waits()), as its thread can hold the
    lock of an object: a lock that is held is then reported as busy (qore_private_data_values_busy()) and not taken
*/
class DLLLOCAL QorePollOperationValueLock {
public:
    DLLLOCAL explicit QorePollOperationValueLock(QoreThreadLock& l);

    DLLLOCAL ~QorePollOperationValueLock() {
        if (lock) {
            lock->unlock();
        }
    }

    //! true if the lock was taken; otherwise the values cannot be read now
    DLLLOCAL explicit operator bool() const {
        return lock != nullptr;
    }

    DLLLOCAL QorePollOperationValueLock(const QorePollOperationValueLock&) = delete;
    DLLLOCAL QorePollOperationValueLock& operator=(const QorePollOperationValueLock&) = delete;

private:
    QoreThreadLock* lock = nullptr;
};

//! Holds a mutex while the values that it protects are read; as QorePollOperationValueLock, for a std::mutex
class DLLLOCAL QoreMutexValueLock {
public:
    DLLLOCAL explicit QoreMutexValueLock(std::mutex& m);

    //! true if the lock was taken; otherwise the values cannot be read now
    DLLLOCAL explicit operator bool() const {
        return lock.owns_lock();
    }

private:
    std::unique_lock<std::mutex> lock;
};

//! Returns true if a stream that an I/O thread reads holds no Qore values (qore#9742)
/** These are the streams of the library that such a thread can read: they hold strings, binary data and descriptors.
    A stream of any other type, as one of a binary module, can hold values that are not known here.
*/
DLLLOCAL bool qore_input_stream_holds_no_values(const InputStream* is);

//! Counts a stream that a session sends for as long as the session has it, if its values are not known (qore#9742)
/** It is made before the stream is stored and is a member declared before the reference to the stream, so that the
    count is raised before a check can miss the stream, and lowered only once the reference has been released, or taken
    by a session that releases it after its lock: the socket does not lead to the stream any more then
*/
class UnknownStreamValues {
public:
    DLLLOCAL UnknownStreamValues() = default;

    DLLLOCAL UnknownStreamValues(const InputStream* is, std::atomic<int>& count)
            : count(qore_input_stream_holds_no_values(is) ? nullptr : &count) {
        if (this->count) {
            this->count->fetch_add(1, std::memory_order_acq_rel);
        }
    }

    DLLLOCAL UnknownStreamValues(UnknownStreamValues&& old) noexcept : count(old.count) {
        old.count = nullptr;
    }

    DLLLOCAL ~UnknownStreamValues() {
        if (count) {
            count->fetch_sub(1, std::memory_order_acq_rel);
        }
    }

    UnknownStreamValues(const UnknownStreamValues&) = delete;
    UnknownStreamValues& operator=(const UnknownStreamValues&) = delete;

private:
    std::atomic<int>* count = nullptr;
};

//! The object of the stream that a poll operation reads or writes (qore#9732)
/** The operation releases it when it is aborted, in any thread, while a registration check can read it: the reference
    is therefore read and given up under a lock of its own, a leaf lock.  No reference is released with it held.
*/
class PollOperationStreamObject {
public:
    //! Takes over the reference to the object; nullptr if the operation was created with a stream without its object
    DLLLOCAL explicit PollOperationStreamObject(QoreObject* obj) : obj(obj), has_object(obj != nullptr) {
    }

    //! Releases the object, if it was not released yet
    DLLLOCAL void release(ExceptionSink* xsink);

    //! Adds the object to \a values; returns -1 if the values of the stream are not known, as it has no object
    /** Nothing is added once the object was released: the operation has released its stream then
    */
    DLLLOCAL int getValuesForCheck(QoreListNode& values) const;

    DLLLOCAL PollOperationStreamObject(const PollOperationStreamObject&) = delete;
    DLLLOCAL PollOperationStreamObject& operator=(const PollOperationStreamObject&) = delete;

private:
    mutable QoreThreadLock l;
    QoreObject* obj;
    const bool has_object;
};

//! Adds the values of an operation that another operation runs, and that has no object of its own, to \a values
/** Call it with a reference to \a op, and without the lock of the other operation

    @return 0 if all values were given, -1 if they cannot be read
*/
DLLLOCAL int qore_poll_operation_add_inner_values(const SocketPollOperationBase* op, QoreListNode& values);

//! The values visitor of the builtin poll operation classes (qpp class property \c values_visitor; qore#9732)
/** Gives the values of an operation that derives from QorePollOperationValues and of the operations of the library that
    hold no other values than their socket.  An operation of any other type is refused, also one that a binary module
    derives from such an operation, as it can hold values that are not known here.

    The classes are not registrable: their methods store values that are not checked against a registered object, so
    only the checks of code that no sandbox governs read them.

    @return a new list of the values; nullptr if they cannot be read
*/
DLLLOCAL QoreListNode* qore_poll_operation_check_values(AbstractPrivateData* pd);

//! An action of an asynchronous request that gives the Qore values that it holds to the registration checks (qore#9868)
/** An action class of the library derives from this class as well as from AbstractAsyncAction.  It is internal, as
    QorePollOperationValues is: the public action classes do not change, and an action of a type that does not derive
    from this class is refused (see QoreAsyncActionCheckRefs::getValuesForCheck()).
*/
class QoreAsyncActionValues {
public:
    //! Adds a new reference to each value that the action holds to \a values
    /** Called from any thread with a reference to the action, while the I/O thread can execute it, and without a lock of
        the operation that holds the action.  No reference is released while a lock of the action is held.

        @param values the list to add the values to

        @return 0 if all values were given, -1 if they cannot be read (the check then refuses the operation)

        @throw std::bad_alloc is handled by the caller
    */
    DLLLOCAL virtual int getValuesForCheck(QoreListNode& values) const = 0;

protected:
    DLLLOCAL ~QoreAsyncActionValues() = default;
};

//! The actions of an operation whose values a registration check reads (qore#9868)
/** The references are taken with the lock of the operation that protects its actions, and the values are read after it:
    the lock of an action is held while the action gives data to the session of its connection, so it is never taken
    with a lock of the operation held.  A last reference is released by a callback worker, as the release of an action
    completes its request (see qore_async_action_deref_off_thread()).
*/
class QoreAsyncActionCheckRefs {
public:
    DLLLOCAL QoreAsyncActionCheckRefs() = default;

    DLLLOCAL ~QoreAsyncActionCheckRefs();

    //! Takes a reference to the action, which can be nullptr
    DLLLOCAL void add(AbstractAsyncAction* action);

    //! Adds the values of the actions to \a values; returns -1 if those of one of them cannot be read
    DLLLOCAL int getValuesForCheck(QoreListNode& values) const;

    DLLLOCAL QoreAsyncActionCheckRefs(const QoreAsyncActionCheckRefs&) = delete;
    DLLLOCAL QoreAsyncActionCheckRefs& operator=(const QoreAsyncActionCheckRefs&) = delete;

private:
    std::vector<AbstractAsyncAction*> actions;
};

//! Releases a reference to an action; the last one is released by a callback worker
/** For a thread that holds a temporary reference and must not complete the request of the action or release what it
    holds; see qore_socket_poll_op_deref_off_thread()
*/
DLLLOCAL void qore_async_action_deref_off_thread(AbstractAsyncAction* action);

#endif
