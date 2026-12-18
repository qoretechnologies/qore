/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_MongoDatabase.h

    Qore mongodb module - MongoDatabase class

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

#ifndef _QORE_MODULE_MONGODB_QC_MONGODATABASE_H
#define _QORE_MODULE_MONGODB_QC_MONGODATABASE_H

#include <qore/Qore.h>

#include <mongoc/mongoc.h>
#include "QC_MongoClient.h"

DLLEXPORT extern qore_classid_t CID_MONGODATABASE;
DLLLOCAL extern QoreClass* QC_MONGODATABASE;

DLLLOCAL void preinitMongoDatabaseClass();
DLLLOCAL QoreClass* initMongoDatabaseClass(QoreNamespace& ns);

//! MongoDB database wrapper class
/** A database holds a reference to its client, so that the driver's client, which the driver's database uses, exists
    as long as the database (qoretechnologies/qore#9278): the driver's database is destroyed before the reference is
    released.
*/
class QoreMongoDatabase : public AbstractPrivateData {
public:
    //! Create from an existing mongoc_database_t
    DLLLOCAL QoreMongoDatabase(mongoc_database_t* db, QoreMongoClient* c)
        : database(db), client(c) {
    }

    //! Destructor
    DLLLOCAL virtual ~QoreMongoDatabase() {
        // no object of the module is destroyed in a driver call: it would release a Qore value under a client's lock
        // (qoretechnologies/qore#9298)
        assert(!qore_mongo_dbg_driver_calls);
        if (database) {
            QoreMongoDriverCall driver_call(driverLock(), nullptr);
            // a nested take of the lock (never made by the module) is refused: the driver's object is left then
            if (driver_call) {
                QoreMongoLogScope log_scope(logMask());
                mongoc_database_destroy(database);
                QORE_MONGO_DBG_HANDLE(QMDH_DATABASE, false);
            }
        }
        if (client) {
            client->deref(nullptr);
        }
    }

    //! Get the underlying mongoc_database_t
    DLLLOCAL mongoc_database_t* getDatabase() const {
        return database;
    }

    //! Get the database name
    DLLLOCAL QoreStringNode* getName() const {
        if (!database) {
            return nullptr;
        }
        // the name given to MongoClient::getDatabase(), which was checked and converted to UTF-8
        return new QoreStringNode(mongoc_database_get_name(database), QCS_UTF8);
    }

    //! Get a collection handle; nullptr with an exception if the wait for the client's lock was cancelled
    DLLLOCAL mongoc_collection_t* getCollection(const char* name, ExceptionSink* xsink) const {
        if (!database) {
            return nullptr;
        }
        // the driver's log messages in the call are about this client (qoretechnologies/qore#8944)
        QoreMongoLogScope log_scope(logMask());
        QoreMongoDriverCall driver_call(driverLock(), xsink);
        if (!driver_call) {
            return nullptr;
        }
        return mongoc_database_get_collection(database, name);
    }

    //! List collection names
    DLLLOCAL QoreListNode* listCollectionNames(ExceptionSink* xsink) const {
        if (!database) {
            xsink->raiseException("MONGODB-DATABASE-ERROR", "database not initialized");
            return nullptr;
        }
        bson_error_t error;
        QoreMongoLogScope log_scope(logMask());
        char** names;
        {
            QoreMongoDriverCall driver_call(driverLock(), xsink);
            if (!driver_call) {
                return nullptr;
            }
            names = mongoc_database_get_collection_names_with_opts(database, nullptr, &error);
        }
        // the names and the error are made into Qore values after the lock is released (see QoreMongoClientLock)
        if (!names) {
            client->getErrorMask()->raise(xsink, "MONGODB-DATABASE-ERROR", "failed to list collections", error);
            return nullptr;
        }
        // the names from the server are UTF-8 text, checked where they enter the program
        // the names are freed also if their conversion raises std::bad_alloc
        QoreBsonStrvHolder names_holder(names);
        return mongo_utf8_string_list(names, "MongoDatabase::listCollectionNames()", "collection name", xsink);
    }

    //! Create a collection
    DLLLOCAL mongoc_collection_t* createCollection(const char* name, ExceptionSink* xsink) const {
        if (!database) {
            xsink->raiseException("MONGODB-DATABASE-ERROR", "database not initialized");
            return nullptr;
        }
        bson_error_t error;
        QoreMongoLogScope log_scope(logMask());
        mongoc_collection_t* coll;
        {
            QoreMongoDriverCall driver_call(driverLock(), xsink);
            if (!driver_call) {
                return nullptr;
            }
            coll = mongoc_database_create_collection(database, name, nullptr, &error);
        }
        // the error is raised after the lock is released (see QoreMongoClientLock)
        if (!coll) {
            QoreStringMaker what("failed to create collection '%s'", name);
            client->getErrorMask()->raise(xsink, "MONGODB-DATABASE-ERROR", what.c_str(), error);
        }
        return coll;
    }

    //! Drop the database
    DLLLOCAL bool drop(ExceptionSink* xsink) {
        if (!database) {
            xsink->raiseException("MONGODB-DATABASE-ERROR", "database not initialized");
            return false;
        }
        bson_error_t error;
        QoreMongoLogScope log_scope(logMask());
        bool dropped;
        {
            QoreMongoDriverCall driver_call(driverLock(), xsink);
            if (!driver_call) {
                return false;
            }
            dropped = mongoc_database_drop(database, &error);
        }
        // the error is raised after the lock is released (see QoreMongoClientLock)
        if (!dropped) {
            client->getErrorMask()->raise(xsink, "MONGODB-DATABASE-ERROR", "failed to drop database", error);
            return false;
        }
        return true;
    }

    //! Run a command
    DLLLOCAL QoreHashNode* runCommand(const QoreHashNode* command, ExceptionSink* xsink) const;

    //! Returns the lock of the driver calls of the client, or nullptr if there is no client
    DLLLOCAL QoreMongoClientLock* driverLock() const {
        return client ? &client->getDriverLock() : nullptr;
    }

    //! Returns the mask of the client, for a QoreMongoLogScope, or nullptr if there is no client
    DLLLOCAL const QoreMongoErrorMask* logMask() const {
        return client ? client->getErrorMask().get() : nullptr;
    }

    //! Get the client reference
    DLLLOCAL QoreMongoClient* getClient() const {
        return client;
    }

    //! Reference self
    DLLLOCAL QoreMongoDatabase* refSelf() const {
        ref();
        return const_cast<QoreMongoDatabase*>(this);
    }

private:
    mongoc_database_t* database = nullptr;
    QoreMongoClient* client = nullptr;
};

#endif // _QORE_MODULE_MONGODB_QC_MONGODATABASE_H
