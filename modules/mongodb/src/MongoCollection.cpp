/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    MongoCollection.cpp

    Qore mongodb module - MongoCollection class implementation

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
*/

#include "QC_MongoCollection.h"
#include "QC_ObjectId.h"
#include "bson_conversion.h"

#include <cstdlib>
#include <memory>

// CID_MONGOCOLLECTION and QC_MONGOCOLLECTION are defined in QC_MongoCollection.cpp (generated from .qpp)

// The Qore arguments of a call are converted to BSON before the client's lock is taken, and the driver's reply is
// converted to Qore values (and its error raised) after the lock is released: a conversion can release a Qore value
// (the target of a weak reference) and so run Qore code, which must never run while the lock is held (see
// QoreMongoClientLock; qoretechnologies/qore#9298)

namespace {
//! Converts an optional hash argument: an empty document for no hash; nullptr with an exception on an error
bson_t* qore_mongo_opt_hash_to_bson(const QoreHashNode* h, ExceptionSink* xsink) {
    return h ? qore_hash_to_bson(h, xsink) : bson_new();
}

//! Converts an optional options hash: nullptr for no hash (and on an error, with an exception)
bson_t* qore_mongo_opts_to_bson(const QoreHashNode* h, ExceptionSink* xsink) {
    return h ? qore_hash_to_bson(h, xsink) : nullptr;
}
}

QoreHashNode* QoreMongoCollection::insertOne(const QoreHashNode* document, ExceptionSink* xsink) const {
    // the driver's log messages in the call are about this client (qoretechnologies/qore#8944)
    QoreMongoLogScope log_scope(logMask());
    if (!collection) {
        xsink->raiseException("MONGODB-COLLECTION-ERROR", "collection not initialized");
        return nullptr;
    }

    QoreBsonHolder doc(qore_hash_to_bson(document, xsink));
    if (*xsink) {
        return nullptr;
    }

    // Check if document already has an _id, if not add one
    bson_iter_t iter;
    bson_oid_t oid;
    bool have_oid = false;
    bool had_id = bson_iter_init_find(&iter, doc.get(), "_id");
    if (!had_id) {
        bson_oid_init(&oid, nullptr);
        have_oid = true;
        bson_append_oid(doc.get(), "_id", 3, &oid);
    } else if (BSON_ITER_HOLDS_OID(&iter)) {
        // Copy existing OID if it's an OID type
        bson_oid_copy(bson_iter_oid(&iter), &oid);
        have_oid = true;
    }

    QoreBsonReply reply;
    bson_error_t error;
    bool result;
    {
        // every call of the driver holds the client's lock (qoretechnologies/qore#9298)
        QoreMongoDriverCall driver_call(driverLock(), xsink);
        if (!driver_call) {
            return nullptr;
        }
        result = mongoc_collection_insert_one(collection, doc.get(), nullptr, reply.get(), &error);
    }

    if (!result) {
        client->getErrorMask()->raise(xsink, "MONGODB-COLLECTION-ERROR", "insertOne failed", error);
        return nullptr;
    }

    QoreHashNode* rv = bson_to_qore_hash(reply.get(), xsink);

    // Add insertedId to the result
    if (rv && have_oid) {
        rv->setKeyValue("insertedId", new QoreObject(QC_OBJECTID, getProgram(), new QoreObjectId(oid)), xsink);
    }

    return rv;
}

QoreHashNode* QoreMongoCollection::insertMany(const QoreListNode* documents, ExceptionSink* xsink) const {
    // the driver's log messages in the call are about this client (qoretechnologies/qore#8944)
    QoreMongoLogScope log_scope(logMask());
    if (!collection) {
        xsink->raiseException("MONGODB-COLLECTION-ERROR", "collection not initialized");
        return nullptr;
    }

    size_t n_documents = documents->size();
    if (n_documents == 0) {
        xsink->raiseException("MONGODB-COLLECTION-ERROR", "documents list is empty");
        return nullptr;
    }

    // Convert all documents to BSON
    std::vector<QoreBsonHolder> docs;
    docs.reserve(n_documents);
    // the pointers as void* (bson_t has an alignment attribute, which is ignored in a template argument)
    std::vector<const void*> bson_docs;
    bson_docs.reserve(n_documents);
    for (size_t i = 0; i < n_documents; i++) {
        QoreValue v = documents->retrieveEntry(i);
        if (v.getType() != NT_HASH) {
            xsink->raiseException("MONGODB-COLLECTION-ERROR", "document at index %zd is not a hash", i);
            return nullptr;
        }
        docs.emplace_back(qore_hash_to_bson(v.get<const QoreHashNode>(), xsink));
        if (*xsink) {
            return nullptr;
        }
        bson_docs.push_back(docs.back().get());
    }

    QoreBsonReply reply;
    bson_error_t error;
    bool result;
    {
        // every call of the driver holds the client's lock (qoretechnologies/qore#9298)
        QoreMongoDriverCall driver_call(driverLock(), xsink);
        if (!driver_call) {
            return nullptr;
        }
        result = mongoc_collection_insert_many(collection, reinterpret_cast<const bson_t**>(bson_docs.data()),
            n_documents, nullptr, reply.get(), &error);
    }

    if (!result) {
        client->getErrorMask()->raise(xsink, "MONGODB-COLLECTION-ERROR", "insertMany failed", error);
        return nullptr;
    }

    return bson_to_qore_hash(reply.get(), xsink);
}

mongoc_cursor_t* QoreMongoCollection::find(const QoreHashNode* filter, const QoreHashNode* opts,
        ExceptionSink* xsink) const {
    // the driver's log messages in the call are about this client (qoretechnologies/qore#8944)
    QoreMongoLogScope log_scope(logMask());
    if (!collection) {
        xsink->raiseException("MONGODB-COLLECTION-ERROR", "collection not initialized");
        return nullptr;
    }

    QoreBsonHolder query(qore_mongo_opt_hash_to_bson(filter, xsink));
    if (*xsink) {
        return nullptr;
    }
    QoreBsonHolder options(qore_mongo_opts_to_bson(opts, xsink));
    if (*xsink) {
        return nullptr;
    }

    // every call of the driver holds the client's lock (qoretechnologies/qore#9298)
    QoreMongoDriverCall driver_call(driverLock(), xsink);
    if (!driver_call) {
        return nullptr;
    }
    return mongoc_collection_find_with_opts(collection, query.get(), options.get(), nullptr);
}

QoreHashNode* QoreMongoCollection::findOne(const QoreHashNode* filter, ExceptionSink* xsink) const {
    // the driver's log messages in the call are about this client (qoretechnologies/qore#8944)
    QoreMongoLogScope log_scope(logMask());
    if (!collection) {
        xsink->raiseException("MONGODB-COLLECTION-ERROR", "collection not initialized");
        return nullptr;
    }

    QoreBsonHolder query(qore_mongo_opt_hash_to_bson(filter, xsink));
    if (*xsink) {
        return nullptr;
    }

    // Set limit to 1
    QoreBsonHolder opts(bson_new());
    BSON_APPEND_INT64(opts.get(), "limit", 1);

    // the document found, copied from the driver's cursor (which is destroyed under the lock), so that it is
    // converted after the lock is released
    QoreBsonHolder found;
    bson_error_t error;
    bool failed;
    {
        // every call of the driver holds the client's lock (qoretechnologies/qore#9298)
        QoreMongoDriverCall driver_call(driverLock(), xsink);
        if (!driver_call) {
            return nullptr;
        }
        mongoc_cursor_t* cursor = mongoc_collection_find_with_opts(collection, query.get(), opts.get(), nullptr);
        const bson_t* doc;
        if (mongoc_cursor_next(cursor, &doc)) {
            found.reset(bson_copy(doc));
        }
        failed = mongoc_cursor_error(cursor, &error);
        mongoc_cursor_destroy(cursor);
    }

    if (failed) {
        client->getErrorMask()->raise(xsink, "MONGODB-COLLECTION-ERROR", "findOne failed", error);
        return nullptr;
    }

    return found ? bson_to_qore_hash(found.get(), xsink) : nullptr;
}

namespace {
//! the driver's update calls (update_one, update_many, replace_one)
typedef bool (*qore_mongo_update_func_t)(mongoc_collection_t*, const bson_t*, const bson_t*, const bson_t*, bson_t*,
    bson_error_t*);
}

//! an update of documents: \a filter, \a update and \a opts are converted before the lock is taken
static QoreHashNode* qore_mongo_update(const QoreMongoCollection& coll, mongoc_collection_t* collection,
        qore_mongo_update_func_t func, const char* what, const QoreHashNode* filter, const QoreHashNode* update,
        const QoreHashNode* opts, ExceptionSink* xsink) {
    QoreBsonHolder selector(qore_hash_to_bson(filter, xsink));
    if (*xsink) {
        return nullptr;
    }
    QoreBsonHolder upd(qore_hash_to_bson(update, xsink));
    if (*xsink) {
        return nullptr;
    }
    QoreBsonHolder options(qore_mongo_opts_to_bson(opts, xsink));
    if (*xsink) {
        return nullptr;
    }

    QoreBsonReply reply;
    bson_error_t error;
    bool result;
    {
        // every call of the driver holds the client's lock (qoretechnologies/qore#9298)
        QoreMongoDriverCall driver_call(coll.driverLock(), xsink);
        if (!driver_call) {
            return nullptr;
        }
        result = func(collection, selector.get(), upd.get(), options.get(), reply.get(), &error);
    }

    if (!result) {
        QoreStringMaker desc("%s failed", what);
        coll.getErrorMask()->raise(xsink, "MONGODB-COLLECTION-ERROR", desc.c_str(), error);
        return nullptr;
    }

    return bson_to_qore_hash(reply.get(), xsink);
}

QoreHashNode* QoreMongoCollection::updateOne(const QoreHashNode* filter, const QoreHashNode* update,
        const QoreHashNode* opts, ExceptionSink* xsink) const {
    // the driver's log messages in the call are about this client (qoretechnologies/qore#8944)
    QoreMongoLogScope log_scope(logMask());
    if (!collection) {
        xsink->raiseException("MONGODB-COLLECTION-ERROR", "collection not initialized");
        return nullptr;
    }
    return qore_mongo_update(*this, collection, mongoc_collection_update_one, "updateOne", filter, update, opts,
        xsink);
}

QoreHashNode* QoreMongoCollection::updateMany(const QoreHashNode* filter, const QoreHashNode* update,
        const QoreHashNode* opts, ExceptionSink* xsink) const {
    // the driver's log messages in the call are about this client (qoretechnologies/qore#8944)
    QoreMongoLogScope log_scope(logMask());
    if (!collection) {
        xsink->raiseException("MONGODB-COLLECTION-ERROR", "collection not initialized");
        return nullptr;
    }
    return qore_mongo_update(*this, collection, mongoc_collection_update_many, "updateMany", filter, update, opts,
        xsink);
}

QoreHashNode* QoreMongoCollection::replaceOne(const QoreHashNode* filter, const QoreHashNode* replacement,
        const QoreHashNode* opts, ExceptionSink* xsink) const {
    // the driver's log messages in the call are about this client (qoretechnologies/qore#8944)
    QoreMongoLogScope log_scope(logMask());
    if (!collection) {
        xsink->raiseException("MONGODB-COLLECTION-ERROR", "collection not initialized");
        return nullptr;
    }
    return qore_mongo_update(*this, collection, mongoc_collection_replace_one, "replaceOne", filter, replacement,
        opts, xsink);
}

namespace {
//! the driver's delete calls (delete_one, delete_many)
typedef bool (*qore_mongo_delete_func_t)(mongoc_collection_t*, const bson_t*, const bson_t*, bson_t*,
    bson_error_t*);
}

//! a delete of documents: \a filter is converted before the lock is taken
static QoreHashNode* qore_mongo_delete(const QoreMongoCollection& coll, mongoc_collection_t* collection,
        qore_mongo_delete_func_t func, const char* what, const QoreHashNode* filter, ExceptionSink* xsink) {
    QoreBsonHolder selector(qore_hash_to_bson(filter, xsink));
    if (*xsink) {
        return nullptr;
    }

    QoreBsonReply reply;
    bson_error_t error;
    bool result;
    {
        // every call of the driver holds the client's lock (qoretechnologies/qore#9298)
        QoreMongoDriverCall driver_call(coll.driverLock(), xsink);
        if (!driver_call) {
            return nullptr;
        }
        result = func(collection, selector.get(), nullptr, reply.get(), &error);
    }

    if (!result) {
        QoreStringMaker desc("%s failed", what);
        coll.getErrorMask()->raise(xsink, "MONGODB-COLLECTION-ERROR", desc.c_str(), error);
        return nullptr;
    }

    return bson_to_qore_hash(reply.get(), xsink);
}

QoreHashNode* QoreMongoCollection::deleteOne(const QoreHashNode* filter, ExceptionSink* xsink) const {
    // the driver's log messages in the call are about this client (qoretechnologies/qore#8944)
    QoreMongoLogScope log_scope(logMask());
    if (!collection) {
        xsink->raiseException("MONGODB-COLLECTION-ERROR", "collection not initialized");
        return nullptr;
    }
    return qore_mongo_delete(*this, collection, mongoc_collection_delete_one, "deleteOne", filter, xsink);
}

QoreHashNode* QoreMongoCollection::deleteMany(const QoreHashNode* filter, ExceptionSink* xsink) const {
    // the driver's log messages in the call are about this client (qoretechnologies/qore#8944)
    QoreMongoLogScope log_scope(logMask());
    if (!collection) {
        xsink->raiseException("MONGODB-COLLECTION-ERROR", "collection not initialized");
        return nullptr;
    }
    return qore_mongo_delete(*this, collection, mongoc_collection_delete_many, "deleteMany", filter, xsink);
}

int64_t QoreMongoCollection::countDocuments(const QoreHashNode* filter, ExceptionSink* xsink) const {
    // the driver's log messages in the call are about this client (qoretechnologies/qore#8944)
    QoreMongoLogScope log_scope(logMask());
    if (!collection) {
        xsink->raiseException("MONGODB-COLLECTION-ERROR", "collection not initialized");
        return -1;
    }

    QoreBsonHolder query(qore_mongo_opt_hash_to_bson(filter, xsink));
    if (*xsink) {
        return -1;
    }

    bson_error_t error;
    int64_t count;
    {
        // every call of the driver holds the client's lock (qoretechnologies/qore#9298)
        QoreMongoDriverCall driver_call(driverLock(), xsink);
        if (!driver_call) {
            return -1;
        }
        count = mongoc_collection_count_documents(collection, query.get(), nullptr, nullptr, nullptr, &error);
    }

    if (count < 0) {
        client->getErrorMask()->raise(xsink, "MONGODB-COLLECTION-ERROR", "countDocuments failed", error);
    }

    return count;
}

bool QoreMongoCollection::drop(ExceptionSink* xsink) {
    // the driver's log messages in the call are about this client (qoretechnologies/qore#8944)
    QoreMongoLogScope log_scope(logMask());
    if (!collection) {
        xsink->raiseException("MONGODB-COLLECTION-ERROR", "collection not initialized");
        return false;
    }

    bson_error_t error;
    bool dropped;
    {
        // every call of the driver holds the client's lock (qoretechnologies/qore#9298)
        QoreMongoDriverCall driver_call(driverLock(), xsink);
        if (!driver_call) {
            return false;
        }
        dropped = mongoc_collection_drop(collection, &error);
    }

    if (!dropped) {
        client->getErrorMask()->raise(xsink, "MONGODB-COLLECTION-ERROR", "drop failed", error);
        return false;
    }

    return true;
}

mongoc_cursor_t* QoreMongoCollection::aggregate(const QoreListNode* pipeline, ExceptionSink* xsink) const {
    // the driver's log messages in the call are about this client (qoretechnologies/qore#8944)
    QoreMongoLogScope log_scope(logMask());
    if (!collection) {
        xsink->raiseException("MONGODB-COLLECTION-ERROR", "collection not initialized");
        return nullptr;
    }

    // Build pipeline array
    QoreBsonHolder pipe(bson_new());
    size_t n = pipeline->size();
    for (size_t i = 0; i < n; i++) {
        QoreValue v = pipeline->retrieveEntry(i);
        if (v.getType() != NT_HASH) {
            xsink->raiseException("MONGODB-COLLECTION-ERROR", "pipeline stage at index %zd is not a hash", i);
            return nullptr;
        }
        QoreBsonHolder stage(qore_hash_to_bson(v.get<const QoreHashNode>(), xsink));
        if (*xsink) {
            return nullptr;
        }
        QoreStringMaker idx("%zd", i);
        bson_append_document(pipe.get(), idx.c_str(), -1, stage.get());
    }

    // every call of the driver holds the client's lock (qoretechnologies/qore#9298)
    QoreMongoDriverCall driver_call(driverLock(), xsink);
    if (!driver_call) {
        return nullptr;
    }
    return mongoc_collection_aggregate(collection, MONGOC_QUERY_NONE, pipe.get(), nullptr, nullptr);
}
