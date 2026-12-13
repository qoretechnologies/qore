/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_MongoCursor.h

    Qore mongodb module - MongoCursor class

    Copyright (C) 2025 Qore Technologies, s.r.o.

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

#ifndef _QORE_MODULE_MONGODB_QC_MONGOCURSOR_H
#define _QORE_MODULE_MONGODB_QC_MONGOCURSOR_H

#include <qore/Qore.h>

#include <mongoc/mongoc.h>

#include "QoreMongoErrorMask.h"
#include "QC_MongoCollection.h"

DLLEXPORT extern qore_classid_t CID_MONGOCURSOR;
DLLLOCAL extern QoreClass* QC_MONGOCURSOR;

DLLLOCAL void preinitMongoCursorClass();
DLLLOCAL QoreClass* initMongoCursorClass(QoreNamespace& ns);
//! Returns a new MongoCursor object for a cursor of a collection, which the object takes; the object holds a
//! reference to the collection (qoretechnologies/qore#9278)
/** @throw std::bad_alloc if memory cannot be allocated; the cursor is destroyed then
*/
DLLLOCAL QoreObject* qore_new_mongo_cursor_object(QoreProgram* pgm, mongoc_cursor_t* cursor,
    QoreMongoCollection* collection, const QoreTypeInfo* docTypeInfo = autoHashTypeInfo);

//! MongoDB cursor wrapper class
/** A cursor holds a reference to its collection, which holds one to its client, so that the driver's client, which
    the cursor uses, exists as long as the cursor (qoretechnologies/qore#9278): the driver's cursor is destroyed
    first, and the collection (and with it the client, if nothing else holds it) after it.  The references are
    atomic (AbstractPrivateData), and none points back, so that no cycle keeps the objects.
*/
class QoreMongoCursor : public AbstractPrivateData {
public:
    //! Create from an existing mongoc_cursor_t
    /** @param c the cursor
        @param coll the cursor's collection, referenced for the cursor, which releases the reference
    */
    DLLLOCAL QoreMongoCursor(mongoc_cursor_t* c, QoreMongoCollection* coll) : cursor(c), collection(coll),
            mask(coll->getErrorMask()) {
        assert(collection);
        assert(mask);
        if (cursor) {
            QORE_MONGO_DBG_HANDLE(QMDH_CURSOR, true);
        }
    }

    //! Destructor: the driver's cursor is destroyed before the reference to the collection (and so to the client) is
    //! released
    DLLLOCAL virtual ~QoreMongoCursor() {
        // no object of the module is destroyed in a driver call: it would release a Qore value under a client's lock
        // (qoretechnologies/qore#9298)
        assert(!qore_mongo_dbg_driver_calls);
        if (cursor) {
            // the lock of the client (qoretechnologies/qore#9298); the wait cannot be interrupted here
            QoreMongoDriverCall driver_call(driverLock(), nullptr);
            // a nested take of the lock (never made by the module) is refused: the driver's object is left then
            if (driver_call) {
                QoreMongoLogScope log_scope(mask.get());
                mongoc_cursor_destroy(cursor);
                QORE_MONGO_DBG_HANDLE(QMDH_CURSOR, false);
            }
        }
        collection->deref(nullptr);
    }

    //! Get the underlying mongoc_cursor_t
    DLLLOCAL mongoc_cursor_t* getCursor() const {
        return cursor;
    }

    //! Get the next document from the cursor
    DLLLOCAL QoreHashNode* next(ExceptionSink* xsink);

    //! Check if there are more documents
    DLLLOCAL bool more(ExceptionSink* xsink) const;

    //! Get all remaining documents as a list
    DLLLOCAL QoreListNode* toList(ExceptionSink* xsink);

    //! Close the cursor: it waits for a call of the cursor in another thread to end, as it holds the client's lock
    //! (qoretechnologies/qore#9298); a later call raises an exception
    /** @param xsink for the exception of a cancelled or interrupted wait for the lock (the cursor stays open then)
    */
    DLLLOCAL void close(ExceptionSink* xsink) {
        QoreMongoDriverCall driver_call(driverLock(), xsink);
        if (!driver_call) {
            return;
        }
        if (cursor) {
            QoreMongoLogScope log_scope(mask.get());
            mongoc_cursor_destroy(cursor);
            QORE_MONGO_DBG_HANDLE(QMDH_CURSOR, false);
            cursor = nullptr;
        }
    }

    //! Returns the lock of the driver calls of the cursor's client
    DLLLOCAL QoreMongoClientLock* driverLock() const {
        return collection->driverLock();
    }

private:
    mongoc_cursor_t* cursor = nullptr;
    //! the cursor's collection, referenced: it holds the client that the driver's cursor uses
    QoreMongoCollection* collection;
    //! the mask of the driver's error texts of the cursor's client
    qore_mongo_error_mask_t mask;
};

#endif // _QORE_MODULE_MONGODB_QC_MONGOCURSOR_H
