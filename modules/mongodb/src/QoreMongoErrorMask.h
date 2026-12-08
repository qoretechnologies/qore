/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreMongoErrorMask.h

    Qore Programming Language mongodb Module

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

#ifndef _QORE_MONGODB_ERROR_MASK_H
#define _QORE_MONGODB_ERROR_MASK_H

#include <qore/Qore.h>

#include <mongoc/mongoc.h>

#include <memory>
#include <string>
#include <vector>

//! The text that replaces a masked value in an error description
#define QORE_MONGO_MASK "***"

//! Masks the values of a client's URI in the error texts of the MongoDB C driver
/** The driver's error texts can contain values of the URI that the client was created with, credentials among them;
    every error text that the module passes on is masked with the URI's mask first.

    The credentials of a URI are the password of its user information and the values of the options that carry
    credentials (\c tlsCertificateKeyFilePassword and its deprecated name \c sslClientCertificateKeyPassword, and
    \c authMechanismProperties, whose properties can be tokens); each of them is replaced wherever it occurs in the
    text, as given in the URI and percent-decoded, ignoring ASCII case.

    An error of the parsing of the URI is masked further, as a URI that the driver cannot parse can have a
    credential anywhere: the URI's other values (its scheme, its user information and the values of all its options)
    are replaced wherever they occur, and so is each quoted part of the text that occurs in the URI, except an
    option's name (of a quoted <tt>name=value</tt>, only the value is replaced).

    A mask is not changed after its creation and can be shared by the objects of a client.
*/
class QoreMongoErrorMask {
public:
    //! Creates the mask of a URI
    /** @param uri_string the URI as given
        @param uri the parsed URI, or nullptr if it could not be parsed

        @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL QoreMongoErrorMask(const char* uri_string, const mongoc_uri_t* uri);

    //! Returns the description of a driver error: the masked text with the error's domain and code
    /** @param what the operation that failed (not masked)
        @param error the driver's error
        @param uri_parse true if the error is one of the parsing of the URI

        @return a new string with a reference for the caller
    */
    DLLLOCAL QoreStringNode* describe(const char* what, const bson_error_t& error, bool uri_parse = false) const;

    //! Returns the masked text
    /** @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL std::string mask(const char* text, bool uri_parse = false) const;

    //! Raises an exception with the masked description of a driver error
    DLLLOCAL void raise(ExceptionSink* xsink, const char* err, const char* what, const bson_error_t& error,
            bool uri_parse = false) const {
        xsink->raiseException(err, describe(what, error, uri_parse));
    }

private:
    //! the credentials, each as given and percent-decoded
    std::vector<std::string> secrets;
    //! the other values of the URI, each as given and percent-decoded, for the errors of its parsing
    std::vector<std::string> uri_values;
    //! the names of the options of the URI, in lower case
    std::vector<std::string> option_names;
    //! the URI as given and percent-decoded, in lower case
    std::string uri_lc, uri_decoded_lc;

    //! Adds a value to a list, as given and percent-decoded
    DLLLOCAL static void add(std::vector<std::string>& list, const std::string& value);

    //! Returns true if the text occurs in the URI, ignoring ASCII case
    DLLLOCAL bool inUri(const std::string& text) const;

    //! Returns true if the text is the name of an option of the URI, ignoring ASCII case
    DLLLOCAL bool isOptionName(const std::string& text) const;
};

//! The shared mask of a client
typedef std::shared_ptr<const QoreMongoErrorMask> qore_mongo_error_mask_t;

//! Registers the mask of a client, so that the driver's log messages are masked with it while the client exists
/** @throw std::bad_alloc if memory cannot be allocated
*/
DLLLOCAL void qore_mongo_register_error_mask(const qore_mongo_error_mask_t& mask);

//! Returns a log message of the driver masked with the credentials of every client that exists
/** @throw std::bad_alloc if memory cannot be allocated
*/
DLLLOCAL std::string qore_mongo_mask_log_message(const char* message);

//! Returns the description of a driver error: the masked text with the error's domain and code
/** @param mask the mask of the client, or nullptr if there is none: then only the error's domain and code are given
*/
DLLLOCAL QoreStringNode* qore_mongo_error_desc(const QoreMongoErrorMask* mask, const char* what,
        const bson_error_t& error);

#endif
