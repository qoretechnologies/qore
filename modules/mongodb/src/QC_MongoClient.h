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

#include <memory>
#include <new>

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
    /** @throw std::bad_alloc if memory cannot be allocated: the guards of init() free what it created, and the call of
        the constructor raises MEMORY-ALLOCATION-ERROR (qore#7466)
    */
    DLLLOCAL QoreMongoClient(const char* uri_string, ExceptionSink* xsink) {
        init(uri_string, xsink);
    }

    //! Destructor
    DLLLOCAL virtual ~QoreMongoClient() {
        // the driver's log messages while it ends the client's sessions are about this client
        QoreMongoLogScope log_scope(mask.get());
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
        QoreMongoLogScope log_scope(mask.get());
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
        QoreMongoLogScope log_scope(mask.get());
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
    }

    //! the sandbox of the code that created the client, which governs each of its connections as well as the
    //! sandbox of the code that uses it (qoretechnologies/qore#6911)
    QoreSandboxCapture creation;
    mongoc_client_t* client = nullptr;
    mongoc_uri_t* uri = nullptr;
    //! the mask of the driver's error texts, shared with the client's databases, collections and cursors
    qore_mongo_error_mask_t mask;
};

#endif // _QORE_MODULE_MONGODB_QC_MONGOCLIENT_H
