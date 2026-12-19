/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_MongoClient.h

    Qore mongodb module - MongoClient class

    Copyright (C) 2025 - 2026 Qore Technologies, s.r.o.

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
*/

#ifndef _QORE_MODULE_MONGODB_QC_MONGOCLIENT_H
#define _QORE_MODULE_MONGODB_QC_MONGOCLIENT_H

#include <qore/Qore.h>

#include <mongoc/mongoc.h>

#include <atomic>
#include <memory>
#include <new>

#include "QoreMongoErrorMask.h"
#include "QoreMongoStream.h"
#include "bson_conversion.h"

DLLEXPORT extern qore_classid_t CID_MONGOCLIENT;
DLLLOCAL extern QoreClass* QC_MONGOCLIENT;

DLLLOCAL void preinitMongoClientClass();
DLLLOCAL QoreClass* initMongoClientClass(QoreNamespace& ns);

//! The kinds of the driver's handles that the module's objects hold, for the counts of a debug build
enum qore_mongo_dbg_handle_e {
    QMDH_CLIENT = 0,
    QMDH_DATABASE = 1,
    QMDH_COLLECTION = 2,
    QMDH_CURSOR = 3,
};

#ifdef DEBUG
//! (debug builds) counts a handle that an object of the module takes (\a created) or destroys, and logs the
//! destruction, so that the tests can check which handles exist and the order of their destruction
//! (qoretechnologies/qore#9278)
DLLLOCAL void qore_mongo_dbg_handle(qore_mongo_dbg_handle_e kind, bool created);

//! (debug builds) returns the number of handles of each kind that the module's objects hold
DLLLOCAL QoreHashNode* qore_mongo_dbg_live_handles();

//! (debug builds) returns the kinds of the handles destroyed since the last call, in the order of their destruction
DLLLOCAL QoreListNode* qore_mongo_dbg_take_destructions();
#define QORE_MONGO_DBG_HANDLE(kind, created) qore_mongo_dbg_handle(kind, created)
#else
#define QORE_MONGO_DBG_HANDLE(kind, created)
#endif

//! The lock of the driver calls of a client (qoretechnologies/qore#9298)
/** libmongoc's \c mongoc_client_t may be used by one thread at a time, and so may the databases, collections and
    cursors taken from it: every call of the driver made through a client, or through an object taken from it, holds
    the client's lock (QoreMongoDriverCall), so that the calls of several threads on one client are made one after the
    other, and a cursor is never destroyed under a call that uses it.

    No Qore value is released, and so no Qore code runs, while the lock is held (qoretechnologies/qore#9298): the
    Qore arguments of a call are converted to BSON before the lock is taken (the conversion can release the target of
    a weak reference, whose destructor can be Qore code that calls the module), a reply of the driver is converted to
    Qore values after the lock is released, and the documents of a cursor, which the driver's cursor holds, are
    converted under the lock to new values only (bson_to_qore_hash() creates every value that it releases on an
    error, and an ObjectId object has no Qore destructor); every destructor of the module releases the lock before it
    releases its reference to the next object (a cursor's collection, a collection's or database's client).  Debug
    builds assert each direction (qore_mongo_dbg_driver_calls): no Qore argument is converted and no object of the
    module is destroyed in a driver call, and no reply, name list or error of the driver is made into Qore values in
    one, but for the documents of a cursor (qore_mongo_dbg_cursor_conversions).

    The lock is not recursive: a call of the driver on a client inside another call of the driver on it in the same
    thread would use the driver's objects in the middle of a call, which is not safe; as no Qore code runs in a call,
    no path of the module makes one, and a nested take of the lock is refused (acquire()).  A
    thread that waits for it can be cancelled or interrupted (QoreCondition::waitWithInterrupt()): the wait ends with the
    exception, and the lock is not taken.  The holder of the lock can be blocked in the driver's network I/O, which
    a cancellation or interrupt ends (the module's streams wait with qore_cancellable_poll()), and the call releases
    the lock when it returns, also with an exception.  No other lock is held while it is taken (the driver's log handlers take the error-mask registry's lock in a call, not the
    other way round), so there is no lock-order inversion.
*/
class QoreMongoClientLock {
public:
    //! Takes the lock: 0 if taken, -1 with an exception in \a xsink if the wait was cancelled or interrupted
    /** @param xsink for the exception of a cancelled or interrupted wait; nullptr: the wait cannot be interrupted
        (for a destructor)

        A thread that holds the lock cannot take it again: -1 is returned, with a \c MONGODB-LOCK-ERROR exception in
        \a xsink (the call is not made, and the thread does not deadlock waiting for itself); a destructor (no
        \a xsink) asserts in a debug build, and in a release build does not destroy the driver's object, which is
        leaked, rather than destroying it in the middle of a call (QoreMongoDriverCall).  No path reaches a nested
        take: no Qore code runs while the lock is held (see the class)
    */
    DLLLOCAL int acquire(ExceptionSink* xsink) {
        int tid = q_gettid();
        AutoLocker al(m);
        if (owner == tid) {
            // no path of the module makes a nested call (see the class): a nested call would be a programming error
            assert(xsink);
            if (xsink) {
                xsink->raiseException("MONGODB-LOCK-ERROR", "a call of the MongoDB driver on a client was made inside "
                    "another call of the driver on it in the same thread; the call is refused");
            }
            return -1;
        }
        while (owner != -1) {
#ifdef DEBUG
            ++waiters;
            waiters_cond.broadcast();
#endif
            int rc;
            if (xsink) {
                rc = cond.waitWithInterrupt(&m, xsink);
            } else {
                cond.wait(&m);
                rc = QORE_COND_RESULT_SUCCESS;
            }
#ifdef DEBUG
            --waiters;
            // the module's tests make a wakeup end as a cancellation would after the signal was taken
            // (dbgFailWakeups())
            if (xsink && rc == QORE_COND_RESULT_SUCCESS && fail_wakeups > 0) {
                --fail_wakeups;
                xsink->raiseException("MONGODB-DEBUG-ERROR", "a wakeup of a wait for the lock of a client ended as a "
                    "cancellation (debug test hook)");
            }
#endif
            if (xsink && (rc == QORE_COND_RESULT_INTERRUPTED || *xsink)) {
                // the wait can end with a cancellation or interrupt after this thread took the signal of a release
                // (QoreCondition::waitWithInterrupt()): it is passed on to the next waiter, which would otherwise wait
                // with the lock free (qoretechnologies/qore#9298)
                if (owner == -1) {
                    cond.signal();
                }
                return -1;
            }
        }
        owner = tid;
        return 0;
    }

    //! Releases the lock
    /** One waiter is woken: the lock is taken by one thread, and a waiter that does not take it after its wakeup
        passes the wakeup on (acquire()), so that no waiter is left waiting with the lock free; a broadcast would wake
        every waiter for each release.
    */
    DLLLOCAL void release() {
        AutoLocker al(m);
        assert(owner == q_gettid());
        owner = -1;
        cond.signal();
    }

#ifdef DEBUG
    //! (debug builds) waits until \a n threads wait for the lock, for the module's tests
    DLLLOCAL int dbgWaitForWaiters(int n, ExceptionSink* xsink) {
        AutoLocker al(m);
        while (waiters < n) {
            if (waiters_cond.waitWithInterrupt(&m, xsink) == QORE_COND_RESULT_INTERRUPTED || *xsink) {
                return -1;
            }
        }
        return 0;
    }

    //! (debug builds) the next \a n wakeups of interruptible waits for the lock end as cancellations would after the
    //! signal was taken, for the module's tests
    DLLLOCAL void dbgFailWakeups(int n) {
        AutoLocker al(m);
        fail_wakeups = n;
    }
#endif

private:
    QoreThreadLock m;
    QoreCondition cond;
    //! the thread that holds the lock, or -1
    int owner = -1;
#ifdef DEBUG
    //! the number of threads that wait for the lock, and its condition
    int waiters = 0;
    QoreCondition waiters_cond;
    //! the number of wakeups that end as cancellations (dbgFailWakeups())
    int fail_wakeups = 0;
#endif
};

//! Holds the lock of a client (QoreMongoClientLock) for a call of the driver, while it exists
class QoreMongoDriverCall {
public:
    //! Takes the lock; false (operator bool()) with an exception in \a xsink if the wait was cancelled or interrupted,
    //! or if this thread holds the lock already (QoreMongoClientLock::acquire())
    /** @param lock the lock, or nullptr (nothing is taken)
        @param xsink for the exception of a cancelled or interrupted wait; nullptr: the wait cannot be interrupted
        (for a destructor)
    */
    DLLLOCAL QoreMongoDriverCall(QoreMongoClientLock* lock, ExceptionSink* xsink) : lock(lock) {
        if (lock && lock->acquire(xsink)) {
            this->lock = nullptr;
            failed = true;
        }
#ifdef DEBUG
        if (this->lock) {
            ++qore_mongo_dbg_driver_calls;
        }
#endif
    }

    //! Releases the lock
    DLLLOCAL ~QoreMongoDriverCall() {
        if (lock) {
#ifdef DEBUG
            --qore_mongo_dbg_driver_calls;
#endif
            lock->release();
        }
    }

    QoreMongoDriverCall(const QoreMongoDriverCall&) = delete;
    QoreMongoDriverCall& operator=(const QoreMongoDriverCall&) = delete;

    //! True if the lock was taken (or there is none); false if the wait was cancelled or interrupted or the take was
    //! nested
    DLLLOCAL explicit operator bool() const {
        return !failed;
    }

private:
    QoreMongoClientLock* lock;
    bool failed = false;
};

//! Holds a handle of the driver (a database, collection or cursor) until the module's object that takes it exists
/** If the handle is not released to its object (an exception such as \c std::bad_alloc while the object is made),
    it is destroyed under the client's lock (qoretechnologies/qore#9278).  The holder is made after the call that took
    the handle has released the lock.  In a debug build, the handle is counted from the holder on (the module's
    tests check that the holder destroys a handle that no object took).

    @tparam T the type of the handle
    @tparam DESTROY the driver's function that destroys it
*/
template <typename T, void (*DESTROY)(T*)>
class QoreMongoHandleHolder {
public:
    //! Holds the handle
    /** @param h the handle
        @param lock the lock of the handle's client
        @param mask the mask of the driver's log messages of the client
        @param kind the kind of the handle, for the counts of a debug build
    */
    DLLLOCAL QoreMongoHandleHolder(T* h, QoreMongoClientLock* lock, const QoreMongoErrorMask* mask,
            qore_mongo_dbg_handle_e kind) : h(h), lock(lock), mask(mask), kind(kind) {
        if (h) {
            QORE_MONGO_DBG_HANDLE(kind, true);
        }
    }

    //! Destroys the handle if it was not released
    DLLLOCAL ~QoreMongoHandleHolder() {
        if (h) {
            QoreMongoDriverCall driver_call(lock, nullptr);
            if (driver_call) {
                QoreMongoLogScope log_scope(mask);
                DESTROY(h);
                QORE_MONGO_DBG_HANDLE(kind, false);
            }
        }
    }

    QoreMongoHandleHolder(const QoreMongoHandleHolder&) = delete;
    QoreMongoHandleHolder& operator=(const QoreMongoHandleHolder&) = delete;

    //! Returns the handle
    DLLLOCAL T* get() const {
        return h;
    }

    //! Releases the handle to the object that takes it
    DLLLOCAL T* release() {
        T* rv = h;
        h = nullptr;
        return rv;
    }

private:
    T* h;
    QoreMongoClientLock* lock;
    const QoreMongoErrorMask* mask;
    //! the kind of the handle, for the counts of a debug build
    [[maybe_unused]] qore_mongo_dbg_handle_e kind;
};

#ifdef DEBUG
//! (debug builds) makes the next \a n allocations of the module's objects that take a driver's handle raise
//! \c std::bad_alloc after \a skip allocations (qore_mongo_dbg_object_allocation()), for the module's tests
DLLLOCAL void qore_mongo_dbg_fail_object_allocations(int n, int skip);

//! (debug builds) returns true if this allocation must fail (qore_mongo_dbg_fail_object_allocations())
DLLLOCAL bool qore_mongo_dbg_object_allocation_fails();
#endif

//! Raises \c std::bad_alloc in a debug build when the module's tests make this allocation fail
//! (MongoClient::dbgFailObjectAllocations()); nothing in a release build
/** Each factory of an object that takes a driver's handle calls it before each of its allocations: before the private
    data's (the handle holder destroys the handle then) and before the object's (the private data destroys it then).
*/
DLLLOCAL inline void qore_mongo_dbg_object_allocation() {
#ifdef DEBUG
    if (qore_mongo_dbg_object_allocation_fails()) {
        throw std::bad_alloc();
    }
#endif
}

//! MongoDB client wrapper class
class QoreMongoClient : public AbstractPrivateData {
public:
    //! Create a MongoDB client from a URI string
    /** @throw std::bad_alloc if memory cannot be allocated: the guards of init() free what it created, and the call of
        the constructor raises MEMORY-ALLOCATION-ERROR (qore#7466)
    */
    DLLLOCAL QoreMongoClient(const char* uri_string, ExceptionSink* xsink) {
        init(uri_string, xsink);
        // counted after init(): a std::bad_alloc from init() leaves the constructor, and the destructor does not run
#ifdef DEBUG
        ++dbg_live;
#endif
    }

    //! Destructor
    DLLLOCAL virtual ~QoreMongoClient() {
        // no object of the module is destroyed in a driver call: it would release a Qore value under a client's lock
        // (qoretechnologies/qore#9298)
        assert(!qore_mongo_dbg_driver_calls);
        // no object taken from the client exists any more (each holds a reference to it), but the lock is taken as for
        // every call of the driver
        QoreMongoDriverCall driver_call(&driver_lock, nullptr);
        // the driver's log messages while it ends the client's sessions are about this client
        QoreMongoLogScope log_scope(mask.get());
        // a nested take of the lock (never made by the module: no call of the client can be in progress when its
        // last reference is released) is refused: the driver's client is left then
        if (client && driver_call) {
            mongoc_client_destroy(client);
            QORE_MONGO_DBG_HANDLE(QMDH_CLIENT, false);
        }
        if (uri) {
            mongoc_uri_destroy(uri);
        }
#ifdef DEBUG
        // the driver's client is destroyed: the count is for the module's tests
        --dbg_live;
#endif
    }

    //! Get the underlying mongoc_client_t
    DLLLOCAL mongoc_client_t* getClient() const {
        return client;
    }

    //! Returns the lock of the driver calls of the client and of the objects taken from it
    DLLLOCAL QoreMongoClientLock& getDriverLock() const {
        return driver_lock;
    }

    //! Get a database handle
    DLLLOCAL mongoc_database_t* getDatabase(const char* name, ExceptionSink* xsink) const {
        if (!client) {
            return nullptr;
        }
        // the driver's log messages in the call are about this client (qoretechnologies/qore#8944)
        QoreMongoLogScope log_scope(mask.get());
        QoreMongoDriverCall driver_call(&driver_lock, xsink);
        if (!driver_call) {
            return nullptr;
        }
        return mongoc_client_get_database(client, name);
    }

    //! List database names
    DLLLOCAL QoreListNode* listDatabaseNames(ExceptionSink* xsink) const {
        if (!client) {
            xsink->raiseException("MONGODB-CLIENT-ERROR", "client not connected");
            return nullptr;
        }
        QoreMongoLogScope log_scope(mask.get());
        bson_error_t error;
        char** names;
        {
            QoreMongoDriverCall driver_call(&driver_lock, xsink);
            if (!driver_call) {
                return nullptr;
            }
            names = mongoc_client_get_database_names_with_opts(client, nullptr, &error);
        }
        // the names (which the call returned to the caller) and the error are made into Qore values after the lock is
        // released (see QoreMongoClientLock)
        if (!names) {
            mask->raise(xsink, "MONGODB-CLIENT-ERROR", "failed to list databases", error);
            return nullptr;
        }
        // the names from the server are UTF-8 text, checked where they enter the program
        // the names are freed also if their conversion raises std::bad_alloc
        QoreBsonStrvHolder names_holder(names);
        return mongo_utf8_string_list(names, "MongoClient::listDatabaseNames()", "database name", xsink);
    }

    //! Ping the server
    DLLLOCAL bool ping(ExceptionSink* xsink) const {
        if (!client) {
            xsink->raiseException("MONGODB-CLIENT-ERROR", "client not connected");
            return false;
        }
        QoreMongoLogScope log_scope(mask.get());
        QoreBsonHolder cmd(BCON_NEW("ping", BCON_INT32(1)));
        QoreBsonReply reply;
        bson_error_t error;
        bool result;
        {
            QoreMongoDriverCall driver_call(&driver_lock, xsink);
            if (!driver_call) {
                return false;
            }
            result = mongoc_client_command_simple(client, "admin", cmd.get(), nullptr, reply.get(), &error);
        }
        // the error is raised after the lock is released (see QoreMongoClientLock)
        if (!result) {
            mask->raise(xsink, "MONGODB-CLIENT-ERROR", "ping failed", error);
        }
        return result;
    }

    //! Returns the URI with its credentials masked
    /** @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL QoreStringNode* getUri() const {
        if (!uri) {
            return nullptr;
        }
        // the URI as the driver read it, with its credentials replaced: made from the driver's parse, so that a text
        // that the driver reads as a credential is never given, however it was written (qoretechnologies/qore#8944)
        return new QoreStringNode(QoreMongoErrorMask::maskParsedUri(uri), QCS_UTF8);
    }

    //! Returns the mask of the driver's error texts
    DLLLOCAL const qore_mongo_error_mask_t& getErrorMask() const {
        return mask;
    }

    //! Reference self
    DLLLOCAL QoreMongoClient* refSelf() const {
        ref();
        return const_cast<QoreMongoClient*>(this);
    }

private:
    //! frees a parsed URI
    struct UriDeleter {
        void operator()(mongoc_uri_t* u) const {
            mongoc_uri_destroy(u);
        }
    };

    //! frees a client
    struct ClientDeleter {
        void operator()(mongoc_client_t* c) const {
            mongoc_client_destroy(c);
        }
    };

    //! creates the client; the URI and the client are kept only if every step succeeds
    /** @throw std::bad_alloc if memory cannot be allocated; nothing is leaked then
    */
    DLLLOCAL void init(const char* uri_string, ExceptionSink* xsink) {
        // the driver's error texts and log messages can contain the URI's values, credentials among them: every text
        // passed on is masked with the URI's mask (qoretechnologies/qore#8944).  An ambiguous URI (a part of its
        // password could be read as any part of it) is refused, before the driver parses it or, if it is ambiguous
        // only in the driver's parse, before any other check; the error gives no text of the URI or the driver.  A URI
        // with a host that the sandbox of the calling program (of the thread or of the code that creates the client)
        // does not allow is refused before the client's mask is registered
        std::unique_ptr<mongoc_uri_t, UriDeleter> new_uri;
        {
            QoreSandboxManagerHelper policy_smh(QoreSandboxManagerHelper::Policy);
            ReferenceHolder<QoreSandboxManager> creation_policy(creation.getPolicyManagerRef(), xsink);
            std::vector<QoreSandboxManager*> policies = {policy_smh.get(), *creation_policy};
            new_uri.reset(QoreMongoErrorMask::parseClientUri(uri_string, policies, mask, xsink));
        }
        if (!new_uri) {
            return;
        }
        // the driver's log messages while the client is created are about it; the scope ends after the client is
        // destroyed on an error
        QoreMongoLogScope log_scope(mask.get());
        // libmongoc reads the TLS files the URI names when the client is created, on behalf of the calling program,
        // so its sandbox must allow them
        if (qore_mongo_check_uri_tls_files(new_uri.get(), xsink)) {
            return;
        }
        // the authentication mechanisms that make the driver connect by itself are refused to sandboxed code when
        // the client is created, before any connection (qoretechnologies/qore#6911)
        if (creation.isSandboxed()) {
            const char* reason = qore_mongo_driver_connection_reason(new_uri.get());
            if (!reason) {
                // GSSAPI is allowed only with an unrestricted network policy (qoretechnologies/qore#6912)
                QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
                ExceptionSink gss_xsink;
                reason = qore_mongo_gssapi_reason(new_uri.get(), smh.get(), &gss_xsink);
                gss_xsink.clear();
            }
            if (reason) {
                xsink->raiseException("NETWORK-ACCESS-DENIED", "the sandbox of the calling program does not allow "
                    "%s: its connections cannot be checked against the sandbox's network policy", reason);
                return;
            }
        }
        std::unique_ptr<mongoc_client_t, ClientDeleter> new_client(mongoc_client_new_from_uri(new_uri.get()));
        if (!new_client) {
            xsink->raiseException("MONGODB-CLIENT-ERROR", "failed to create MongoDB client");
            return;
        }
        // the driver's structured log is masked as its other log messages are (qoretechnologies/qore#8944)
        if (!qore_mongo_set_structured_log_handler(new_client.get(), mask.get())) {
            xsink->raiseException("MONGODB-CLIENT-ERROR", "failed to create MongoDB client: its log could not be "
                "set up");
            return;
        }
        // Set up interruptible streams for sandbox support
        qore_mongo_setup_interruptible_streams(new_client.get(), &creation);
        // Set the application name, but only when the URI does not already carry one: libmongoc
        // refuses to set it twice and logs an ERROR for the attempt, and the name in the URI is the
        // user's own - Atlas reports it in the cluster's monitoring, so it must not be overwritten
        if (!mongoc_uri_get_option_as_utf8(new_uri.get(), MONGOC_URI_APPNAME, nullptr)) {
            mongoc_client_set_appname(new_client.get(), "qore-mongodb");
        }
        uri = new_uri.release();
        client = new_client.release();
        QORE_MONGO_DBG_HANDLE(QMDH_CLIENT, true);
    }

    //! the sandbox of the code that created the client, which governs each of its connections as well as the
    //! sandbox of the code that uses it (qoretechnologies/qore#6911)
    QoreSandboxCapture creation;
    mongoc_client_t* client = nullptr;
    mongoc_uri_t* uri = nullptr;
    //! the mask of the driver's error texts, shared with the client's databases, collections and cursors
    qore_mongo_error_mask_t mask;
    //! the lock of the driver calls of the client and of the objects taken from it (qoretechnologies/qore#9298)
    mutable QoreMongoClientLock driver_lock;

public:
#ifdef DEBUG
    //! (debug builds) the number of clients that exist, for the module's tests
    static inline std::atomic<int> dbg_live{0};
#endif
};

#endif // _QORE_MODULE_MONGODB_QC_MONGOCLIENT_H
