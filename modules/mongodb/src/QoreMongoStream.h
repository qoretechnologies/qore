/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreMongoStream.h

    Qore mongodb module - Interruptible stream wrapper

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

#ifndef _QORE_MODULE_MONGODB_QOREMONGOSTREAM_H
#define _QORE_MODULE_MONGODB_QOREMONGOSTREAM_H

#include <qore/Qore.h>
#include <qore/QoreSandboxManager.h>

#include <mongoc/mongoc.h>

class QoreMongoErrorMask;

//! Stream initiator function for interruptible MongoDB streams
/** Connects a socket of the module's own and returns a stream on it (with libmongoc's TLS stream stacked on it for
    TLS connections) whose waits use qore_cancellable_poll(), so every blocking wait of the connection - connect,
    TLS handshake, reads, writes and libmongoc's stream polls - ends as soon as the thread is cancelled or its
    Program is interrupted, without a periodic timeout.  It should be set on the MongoDB client using
    mongoc_client_set_stream_initiator().

    @param uri The MongoDB URI
    @param host The host to connect to
    @param user_data User data (unused)
    @param error Error structure for reporting errors

    @return A new stream or nullptr on error
*/
DLLLOCAL mongoc_stream_t* qore_mongo_stream_initiator(
    const mongoc_uri_t* uri,
    const mongoc_host_list_t* host,
    void* user_data,
    bson_error_t* error);

//! Checks that the sandbox of the calling program allows the files named by the TLS options of a URI to be read
/** libmongoc reads the CA file and the client certificate key file itself, when a client is created and for each
    connection, so the sandbox check is made before either.

    @param uri the parsed MongoDB URI
    @param xsink the \c FILESYSTEM-ACCESS-DENIED or \c SANDBOX-PATH-ERROR exception of a denied file is raised here

    @return the URI option whose file is denied, or nullptr if every file is allowed or no sandbox is active
*/
DLLLOCAL const char* qore_mongo_check_uri_tls_files(const mongoc_uri_t* uri, ExceptionSink* xsink);

//! Returns why the URI makes the driver open connections of its own, which the sandbox cannot check, or nullptr
/** Some authentication mechanisms make libmongoc connect to other hosts by itself, through no stream that the module
    creates: MONGODB-AWS without credentials (the environment's credential, container and instance metadata
    endpoints) and MONGODB-OIDC with an ENVIRONMENT (the token endpoints of the cloud environment); code that a sandbox
    governs is refused them (qoretechnologies/qore#6911)
*/
DLLLOCAL const char* qore_mongo_driver_connection_reason(const mongoc_uri_t* uri);

//! Returns why a sandbox does not allow the URI's GSSAPI authentication, or nullptr
/** When \a client_created_in_sandbox is true, GSSAPI is unconditionally refused (Kerberos uses process credentials
    and contacts KDCs directly). When false (a host-created client lent to sandboxed code), GSSAPI is allowed only
    when the borrowing sandbox's network policy is unrestricted (qoretechnologies/qore#6912).
*/
DLLLOCAL const char* qore_mongo_gssapi_reason(const mongoc_uri_t* uri, QoreSandboxManager* sm,
        bool client_created_in_sandbox, ExceptionSink* xsink);

//! Configure libmongoc logging for the Qore MongoDB module
DLLLOCAL void qore_mongo_set_log_handler();

//! Gives the client the module's handler of the driver's structured log, which masks the client's own credentials
/** libmongoc's structured log (turned on with the \c MONGODB_LOG_* environment variables) does not go through the
    handler of qore_mongo_set_log_handler(); the module's handler masks each text of an entry with the mask of the
    client, which the options of the client's structured log give it, and writes the entry where libmongoc's
    default handler would (qoretechnologies/qore#8944): no other client's credentials change its entries.  The
    structured log exists from libmongoc 1.30.0 on: with an older driver, which has none, nothing is set and \c true
    is returned.

    @param client the client
    @param mask the client's mask, which exists as long as the client does

    @return true if the handler was set, false if not (the client must not be used then)
*/
DLLLOCAL bool qore_mongo_set_structured_log_handler(mongoc_client_t* client, const QoreMongoErrorMask* mask);

//! Set up interruptible streams for a MongoDB client
/** This function configures the given MongoDB client to use interruptible
    streams for all I/O operations.

    @param client The MongoDB client to configure
*/
DLLLOCAL void qore_mongo_setup_interruptible_streams(mongoc_client_t* client, const QoreSandboxCapture* creation);

#endif // _QORE_MODULE_MONGODB_QOREMONGOSTREAM_H
