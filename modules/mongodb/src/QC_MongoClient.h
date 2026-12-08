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

#include "QoreMongoErrorMask.h"
#include "QoreMongoStream.h"
#include "bson_conversion.h"

DLLEXPORT extern qore_classid_t CID_MONGOCLIENT;
DLLLOCAL extern QoreClass* QC_MONGOCLIENT;

DLLLOCAL void preinitMongoClientClass();
DLLLOCAL QoreClass* initMongoClientClass(QoreNamespace& ns);

//! MongoDB client wrapper class
class QoreMongoClient : public AbstractPrivateData {
public:
    //! Create a MongoDB client from a URI string
    DLLLOCAL QoreMongoClient(const char* uri_string, ExceptionSink* xsink) {
        bson_error_t error;
        uri = mongoc_uri_new_with_error(uri_string, &error);
        // the driver's error texts can contain the URI's values, credentials among them: every text passed on is
        // masked with the URI's mask (qoretechnologies/qore#8944)
        mask = std::make_shared<const QoreMongoErrorMask>(uri_string, uri);
        qore_mongo_register_error_mask(mask);
        if (!uri) {
            mask->raise(xsink, "MONGODB-CLIENT-ERROR", "failed to parse MongoDB URI", error, true);
            return;
        }
        // libmongoc reads the TLS files the URI names when the client is created, on behalf of the calling program,
        // so its sandbox must allow them
        if (qore_mongo_check_uri_tls_files(uri, xsink)) {
            mongoc_uri_destroy(uri);
            uri = nullptr;
            return;
        }
        // the authentication mechanisms that make the driver connect by itself are refused to sandboxed code when
        // the client is created, before any connection (qoretechnologies/qore#6911)
        if (creation.isSandboxed()) {
            const char* reason = qore_mongo_driver_connection_reason(uri);
            if (!reason) {
                // GSSAPI is allowed only with an unrestricted network policy (qoretechnologies/qore#6912)
                QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
                ExceptionSink gss_xsink;
                reason = qore_mongo_gssapi_reason(uri, smh.get(), &gss_xsink);
                gss_xsink.clear();
            }
            if (reason) {
                xsink->raiseException("NETWORK-ACCESS-DENIED", "the sandbox of the calling program does not allow "
                    "%s: its connections cannot be checked against the sandbox's network policy", reason);
                mongoc_uri_destroy(uri);
                uri = nullptr;
                return;
            }
        }
        client = mongoc_client_new_from_uri(uri);
        if (!client) {
            mongoc_uri_destroy(uri);
            uri = nullptr;
            xsink->raiseException("MONGODB-CLIENT-ERROR", "failed to create MongoDB client");
            return;
        }
        // Set up interruptible streams for sandbox support
        qore_mongo_setup_interruptible_streams(client, &creation);
        // Set the application name, but only when the URI does not already carry one: libmongoc
        // refuses to set it twice and logs an ERROR for the attempt, and the name in the URI is the
        // user's own - Atlas reports it in the cluster's monitoring, so it must not be overwritten
        if (!mongoc_uri_get_option_as_utf8(uri, MONGOC_URI_APPNAME, nullptr)) {
            mongoc_client_set_appname(client, "qore-mongodb");
        }
    }

    //! Destructor
    DLLLOCAL virtual ~QoreMongoClient() {
        if (client) {
            mongoc_client_destroy(client);
        }
        if (uri) {
            mongoc_uri_destroy(uri);
        }
    }

    //! Get the underlying mongoc_client_t
    DLLLOCAL mongoc_client_t* getClient() const {
        return client;
    }

    //! Get a database handle
    DLLLOCAL mongoc_database_t* getDatabase(const char* name) const {
        return client ? mongoc_client_get_database(client, name) : nullptr;
    }

    //! List database names
    DLLLOCAL QoreListNode* listDatabaseNames(ExceptionSink* xsink) const {
        if (!client) {
            xsink->raiseException("MONGODB-CLIENT-ERROR", "client not connected");
            return nullptr;
        }
        bson_error_t error;
        char** names = mongoc_client_get_database_names_with_opts(client, nullptr, &error);
        if (!names) {
            mask->raise(xsink, "MONGODB-CLIENT-ERROR", "failed to list databases", error);
            return nullptr;
        }
        // the names from the server are UTF-8 text, checked where they enter the program
        QoreListNode* list = mongo_utf8_string_list(names, "MongoClient::listDatabaseNames()", "database name",
            xsink);
        bson_strfreev(names);
        return list;
    }

    //! Ping the server
    DLLLOCAL bool ping(ExceptionSink* xsink) const {
        if (!client) {
            xsink->raiseException("MONGODB-CLIENT-ERROR", "client not connected");
            return false;
        }
        bson_t* cmd = BCON_NEW("ping", BCON_INT32(1));
        bson_t reply;
        bson_error_t error;
        bool result = mongoc_client_command_simple(client, "admin", cmd, nullptr, &reply, &error);
        bson_destroy(cmd);
        bson_destroy(&reply);
        if (!result) {
            mask->raise(xsink, "MONGODB-CLIENT-ERROR", "ping failed", error);
        }
        return result;
    }

    //! Get the URI string
    DLLLOCAL QoreStringNode* getUri() const {
        if (!uri) {
            return nullptr;
        }
        // the URI given to the constructor, which was checked and converted to UTF-8
        return new QoreStringNode(mongoc_uri_get_string(uri), QCS_UTF8);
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
    //! the sandbox of the code that created the client, which governs each of its connections as well as the
    //! sandbox of the code that uses it (qoretechnologies/qore#6911)
    QoreSandboxCapture creation;
    mongoc_client_t* client = nullptr;
    mongoc_uri_t* uri = nullptr;
    //! the mask of the driver's error texts, shared with the client's databases, collections and cursors
    qore_mongo_error_mask_t mask;
};

#endif // _QORE_MODULE_MONGODB_QC_MONGOCLIENT_H
