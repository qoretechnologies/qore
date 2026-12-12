/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_MongoCollection.h

    Qore mongodb module - MongoCollection class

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

#ifndef _QORE_MODULE_MONGODB_QC_MONGOCOLLECTION_H
#define _QORE_MODULE_MONGODB_QC_MONGOCOLLECTION_H

#include <qore/Qore.h>

#include <mongoc/mongoc.h>
#include "QC_MongoClient.h"

DLLEXPORT extern qore_classid_t CID_MONGOCOLLECTION;
DLLLOCAL extern QoreClass* QC_MONGOCOLLECTION;

DLLLOCAL void preinitMongoCollectionClass();
DLLLOCAL QoreClass* initMongoCollectionClass(QoreNamespace& ns);

//! MongoDB collection wrapper class
/** A collection holds a reference to its client, so that the driver's client, which the driver's collection uses,
    exists as long as the collection (and as long as the cursors of the collection, which hold the collection;
    qoretechnologies/qore#9278): the driver's collection is destroyed before the reference is released.  The
    driver's collection refers to the client only (not to the database it was taken from).
*/
class QoreMongoCollection : public AbstractPrivateData {
public:
    //! Create from an existing mongoc_collection_t
    DLLLOCAL QoreMongoCollection(mongoc_collection_t* coll, QoreMongoClient* c)
        : collection(coll), client(c) {
        if (collection) {
            QORE_MONGO_DBG_HANDLE(QMDH_COLLECTION, true);
        }
    }

    //! Destructor
    DLLLOCAL virtual ~QoreMongoCollection() {
        // no object of the module is destroyed in a driver call: it would release a Qore value under a client's lock
        // (qoretechnologies/qore#9298)
        assert(!qore_mongo_dbg_driver_calls);
        if (collection) {
            QoreMongoDriverCall driver_call(driverLock(), nullptr);
            // a nested take of the lock (never made by the module) is refused: the driver's object is left then
            if (driver_call) {
                QoreMongoLogScope log_scope(logMask());
                mongoc_collection_destroy(collection);
                QORE_MONGO_DBG_HANDLE(QMDH_COLLECTION, false);
            }
        }
        if (client) {
            client->deref(nullptr);
        }
    }

    //! Get the underlying mongoc_collection_t
    DLLLOCAL mongoc_collection_t* getCollection() const {
        return collection;
    }

    //! Get the collection name
    DLLLOCAL QoreStringNode* getName() const {
        if (!collection) {
            return nullptr;
        }
        // the name given to MongoDatabase::getCollection() or createCollection(), which was checked and converted to
        // UTF-8
        return new QoreStringNode(mongoc_collection_get_name(collection), QCS_UTF8);
    }

    //! Insert one document
    DLLLOCAL QoreHashNode* insertOne(const QoreHashNode* document, ExceptionSink* xsink) const;

    //! Insert many documents
    DLLLOCAL QoreHashNode* insertMany(const QoreListNode* documents, ExceptionSink* xsink) const;

    //! Find documents
    DLLLOCAL mongoc_cursor_t* find(const QoreHashNode* filter, const QoreHashNode* opts, ExceptionSink* xsink) const;

    //! Find one document
    DLLLOCAL QoreHashNode* findOne(const QoreHashNode* filter, ExceptionSink* xsink) const;

    //! Update one document
    DLLLOCAL QoreHashNode* updateOne(const QoreHashNode* filter, const QoreHashNode* update,
        const QoreHashNode* opts, ExceptionSink* xsink) const;

    //! Update many documents
    DLLLOCAL QoreHashNode* updateMany(const QoreHashNode* filter, const QoreHashNode* update,
        const QoreHashNode* opts, ExceptionSink* xsink) const;

    //! Replace one document
    DLLLOCAL QoreHashNode* replaceOne(const QoreHashNode* filter, const QoreHashNode* replacement,
        const QoreHashNode* opts, ExceptionSink* xsink) const;

    //! Delete one document
    DLLLOCAL QoreHashNode* deleteOne(const QoreHashNode* filter, ExceptionSink* xsink) const;

    //! Delete many documents
    DLLLOCAL QoreHashNode* deleteMany(const QoreHashNode* filter, ExceptionSink* xsink) const;

    //! Count documents
    DLLLOCAL int64_t countDocuments(const QoreHashNode* filter, ExceptionSink* xsink) const;

    //! Drop the collection
    DLLLOCAL bool drop(ExceptionSink* xsink);

    //! Run an aggregation pipeline
    DLLLOCAL mongoc_cursor_t* aggregate(const QoreListNode* pipeline, ExceptionSink* xsink) const;

    //! Returns the mask of the driver's error texts of the collection's client
    DLLLOCAL const qore_mongo_error_mask_t& getErrorMask() const {
        return client->getErrorMask();
    }

    //! Returns the lock of the driver calls of the client, or nullptr if there is no client
    DLLLOCAL QoreMongoClientLock* driverLock() const {
        return client ? &client->getDriverLock() : nullptr;
    }

    //! Returns the mask of the client, for a QoreMongoLogScope, or nullptr if there is no client
    DLLLOCAL const QoreMongoErrorMask* logMask() const {
        return client ? client->getErrorMask().get() : nullptr;
    }

    //! Reference self
    DLLLOCAL QoreMongoCollection* refSelf() const {
        ref();
        return const_cast<QoreMongoCollection*>(this);
    }

private:
    mongoc_collection_t* collection = nullptr;
    QoreMongoClient* client = nullptr;
};

#endif // _QORE_MODULE_MONGODB_QC_MONGOCOLLECTION_H
