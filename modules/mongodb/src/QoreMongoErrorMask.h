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

//! The text of a driver error of a client whose URI is ambiguous (QoreMongoErrorMask::isAmbiguous()), which
//! replaces the driver's text
#define QORE_MONGO_AMBIGUOUS_URI "the user information of the URI is ambiguous; percent-encode '@', '/', '?', ',' " \
    "and ';' in user names and passwords"

//! The text that replaces every log message of the driver while a client with an ambiguous URI exists
#define QORE_MONGO_AMBIGUOUS_LOG "(a message of the MongoDB driver is not shown: the user information of a " \
    "client's URI is ambiguous)"

//! The length of the longest error text of the driver: a longer text is cut to it (\c bson_error_t::message)
constexpr size_t QORE_MONGO_ERROR_TEXT_MAX = sizeof(bson_error_t::message) - 1;

//! Masks the values of a client's URI in the error texts of the MongoDB C driver
/** The driver's error texts can contain values of the URI that the client was created with, credentials among them;
    every error text that the module passes on is masked with the URI's mask first.

    The credentials of a URI are the password of its user information and the values of the options that carry
    credentials (\c tlsCertificateKeyFilePassword and its deprecated name \c sslClientCertificateKeyPassword, and
    \c authMechanismProperties, whose properties can be tokens); each of them is replaced wherever it occurs in the
    text, as given in the URI, percent-decoded and escaped as in a JSON string, ignoring ASCII case.  The driver cuts
    its error texts to \c QORE_MONGO_ERROR_TEXT_MAX bytes, which can leave the start of a credential at the end of
    the text, and its structured log shortens texts to a length that can be configured and marks them with a final
    \c "...": the end of a text of that length or longer (a log message that contains such a text) and the end of a
    text before a final \c "..." are replaced too, as long as the longest credential (rounded up), whatever they are,
    so that a text that ends with a guess cannot be used to check it.  The values of the \c authMechanismProperties
    properties that never carry secrets (\c SERVICE_NAME, \c SERVICE_REALM, \c SERVICE_HOST,
    \c CANONICALIZE_HOST_NAME, \c ENVIRONMENT and \c TOKEN_RESOURCE) are not credentials; the values of all other
    properties are, and so are the names of the properties that the driver does not know (a driver before 2.0.0,
    and any driver for a URI without \c authMechanism, reads a token with a \c "," as two properties, the second
    named with a part of the token), and, after a value with a \c ":" (or in an option with a \c "&" or a backslash,
    once decoded), the rest of the option (a driver before 2.0.0 reads it as a part of that value).  User names are not
    credentials.

    An error of the parsing of the URI is masked further, as a URI that the driver cannot parse can have a
    credential anywhere: the URI's other values (its scheme, its user information and the values of all its options)
    are replaced wherever they occur, and so is each quoted part of the text that occurs in the URI, except an
    option's name (of a quoted <tt>name=value</tt>, only the value is replaced).

    A URI whose text is ambiguous (isAmbiguous()) can have a part of its password in any part of the driver's
    reading of it, and so in any text of the driver: then no text of the driver is given, neither in the errors of
    the client (describe() gives the operation and \c QORE_MONGO_AMBIGUOUS_URI, with the error's domain and code)
    nor in the driver's log, of which every message, of every client in the process, is replaced by
    \c QORE_MONGO_AMBIGUOUS_LOG while the client (or any of its databases, collections or cursors, which share the
    mask) exists, from before the driver parses its URI; a structured log entry then gives its level, its component
    and that text only.  Percent-encoding '@', '/', '?', ',' and ';' in user names and passwords avoids this.  For
    another URI, the text between the first \c ":" after the scheme and the first \c "@" is a credential as a whole
    and in each part between \c "/", \c "?", \c ",", \c "&", \c ";", \c "=" and \c ":", and so are the name and
    the value of an option that the driver does not know (text that it read as an option, such as a part of a
    credential after a \c "&" that is not percent-encoded).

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

    //! Returns true if the text of a URI is ambiguous: a password can be read as any part of it
    /** A 2.x driver ends the user information at the first \c "@" of the text, and a 1.x driver at the first
        \c "@" before the first \c "/" (it reads none if there is none); a 1.x driver separates options with \c "&"
        only.  A text is ambiguous if (a) it has more than one \c "@", (d) the text between \c "://" and its first
        \c "@" has a \c "/", \c "?" or \c ",", which no user information has unescaped, or (e) it has a \c ";";
        a missing text is ambiguous.
    */
    DLLLOCAL static bool isAmbiguousText(const char* text);

    //! Returns true if a URI is ambiguous: its text is (isAmbiguousText()), or (c) it has an \c "@", but the
    //! driver's parse of it has no user name and no password
    /** @param text the URI as given
        @param uri the driver's parse of it, or nullptr if there is none (yet)
    */
    DLLLOCAL static bool isAmbiguous(const char* text, const mongoc_uri_t* uri);

    //! Returns true if the name (in any case) is that of a URI option of libmongoc 1.26.0 to 2.5.10; maskParsedUri()
    //! gives no other option, as its value could be a credential (of a later driver, for example)
    DLLLOCAL static bool isKnownOption(const std::string& name);

    //! Returns true if the URI of the mask is ambiguous (isAmbiguous())
    DLLLOCAL bool isAmbiguous() const {
        return ambiguous;
    }

    //! Returns a URI that the driver parsed, made from what the driver read, with its credentials replaced by
    //! \c QORE_MONGO_MASK
    /** The URI is not the text that was given but the driver's reading of it (qoretechnologies/qore#8944): its
        scheme, user name, hosts, database and options as the driver keeps them (the options and their names as it
        stores them, ex: \c appname for \c appName), each percent-encoded but for the unreserved characters.  The
        password is replaced, and so are the values of the credential options (\c tlsCertificateKeyFilePassword and
        \c sslClientCertificateKeyPassword, as the driver keeps them), the value of each property of
        \c authMechanismProperties but those that never carry secrets, and a property whose name the driver does not
        know, name and value; any other credential that the driver keeps is replaced too.  As the URI is made from the
        driver's own reading, a text that the driver reads as a credential is never given, however it was written
        (escapes, percent-encoding, separators in values; text that the driver ignores is not given either, nor are
        readPreferenceTags, readConcernLevel and compressors, which it keeps outside its options).  Text that can
        hold a secret that the user meant to give is replaced too: a public property value with a ':', ',', '&' or
        '\', and a user name with a ':' or '\'.  A URI is given as its scheme only when it is ambiguous
        (isAmbiguous(): a password can then be read as any part of it), or when a host, the database or a value that
        would be given has an '@', a '\' or a ';' (so is one with a legitimate '@' or ';' in an option value, such as
        appName).

        @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL static std::string maskParsedUri(const mongoc_uri_t* uri);

    //! Returns a URI text with its credentials replaced: the driver parses it, and maskParsedUri() gives it; a text
    //! that the driver cannot parse gives only \c QORE_MONGO_MASK (after \c mongodb:// or \c mongodb+srv:// for a
    //! text with that scheme), and an empty text is empty
    /** @param uri the URI as given

        @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL static std::string maskUri(const std::string& uri);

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

    //! Marks the credentials in a text
    /** @param text_lc the text in lower case
        @param covered a flag for each byte of the text, set for each byte of a credential

        @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL void coverCredentials(const std::string& text_lc, std::vector<bool>& covered) const;

    //! Returns the text with each run of marked bytes replaced by \c QORE_MONGO_MASK
    /** @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL static std::string applyCover(const std::string& text, const std::vector<bool>& covered);

    //! Raises an exception with the masked description of a driver error
    DLLLOCAL void raise(ExceptionSink* xsink, const char* err, const char* what, const bson_error_t& error,
            bool uri_parse = false) const {
        xsink->raiseException(err, describe(what, error, uri_parse));
    }

private:
    //! if the URI is ambiguous: no text of the driver is given
    bool ambiguous;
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

    //! adds the credentials of a mechanism properties value (authMechanismProperties, or the properties that the
    //! driver makes of gssapiServiceName): the value of each property that is not public, the name of each property
    //! that the driver does not know, a part without a ':', and the rest of the value after a value with a ':' (or in
    //! a value with a '&' or '\' once decoded)
    DLLLOCAL void addMechanismProperties(const std::string& value);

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

//! Returns true if a client with an ambiguous URI exists (QoreMongoErrorMask::isAmbiguous()): then no log message
//! of the driver is given, of any client, but a fixed text
DLLLOCAL bool qore_mongo_ambiguous_client_exists();

//! Returns a log message of the driver masked with the credentials of every client that exists
/** The credentials of all clients are marked in the text before any is replaced, so that a credential that contains
    another client's is replaced whole.

    @throw std::bad_alloc if memory cannot be allocated
*/
DLLLOCAL std::string qore_mongo_mask_log_message(const std::string& message);

//! Returns a log message of the driver masked with the credentials of every client that exists
/** @throw std::bad_alloc if memory cannot be allocated
*/
DLLLOCAL std::string qore_mongo_mask_log_message(const char* message);

//! Returns the description of a driver error: the masked text with the error's domain and code
/** @param mask the mask of the client, or nullptr if there is none: then only the error's domain and code are given
*/
DLLLOCAL QoreStringNode* qore_mongo_error_desc(const QoreMongoErrorMask* mask, const char* what,
        const bson_error_t& error);

//! Returns true if the driver's structured log would be written unmasked: the library that the module runs with has
//! a structured log (libmongoc 1.30.0 or later, whose default handler writes warnings, more with MONGODB_LOG_*), and
//! the module was built with older headers, without its handler of it (qore_mongo_set_structured_log_handler())
/** @param runtime_major the major version of the library the module runs with (mongoc_get_major_version())
    @param runtime_minor its minor version (mongoc_get_minor_version())
    @param built_with_structured_log true if the module was built with headers of libmongoc 1.30.0 or later
*/
DLLLOCAL bool qore_mongo_structured_log_unmasked(int runtime_major, int runtime_minor, bool built_with_structured_log);

//! Returns true if the module was built with the headers of libmongoc 1.30.0 or later, so that it sets its handler of
//! the driver's structured log (qore_mongo_set_structured_log_handler())
DLLLOCAL bool qore_mongo_built_with_structured_log();

#endif
