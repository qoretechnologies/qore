/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreMongoErrorMask.cpp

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

#include "QoreMongoErrorMask.h"
#include "qore/intern/QoreNeverDestroyed.h"

#include <algorithm>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>

namespace {
// the options whose values are credentials, in lower case
constexpr const char* credential_options[] = {
    "tlscertificatekeyfilepassword",
    "sslclientcertificatekeypassword",
    "authmechanismproperties",
};

constexpr const char* mechanism_properties_option = "authmechanismproperties";
// the legacy option whose value the driver reads as the properties "SERVICE_NAME:<value>" of authMechanismProperties
// (when that option is not given): "svc,AWS_SESSION_TOKEN:tok" sets a session token (libmongoc 1.26 to 2.6; no other
// option is read as properties)
constexpr const char* gssapi_service_name_option = "gssapiservicename";
constexpr const char gssapi_service_name_prefix[] = "SERVICE_NAME:";

// the authMechanismProperties properties whose values are never secrets, in lower case: names of services, realms and
// hosts, flags and the names of environments and resources; the values of all others are credentials
constexpr const char* public_mechanism_properties[] = {
    "service_name",
    "service_realm",
    "service_host",
    "canonicalize_host_name",
    "environment",
    "token_resource",
};

// the other authMechanismProperties properties that the driver knows, in lower case; a property of another name is
// none: a driver before 2.0.0, and any driver for a URI without authMechanism, does not check the names, and a token
// with a ',' gives a property whose name is a part of the token
constexpr const char* secret_mechanism_properties[] = {
    "aws_session_token",
};

// the text that the driver appends to a text it shortened
constexpr const char shortened_marker[] = "...";
constexpr size_t shortened_marker_len = sizeof(shortened_marker) - 1;

char lower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

std::string lowerCase(const std::string& str) {
    std::string rv(str);
    std::transform(rv.begin(), rv.end(), rv.begin(), lower);
    return rv;
}

int hexValue(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    c = lower(c);
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return -1;
}

// percent-decodes the text; an invalid sequence is kept as it is
std::string percentDecode(const std::string& str) {
    std::string rv;
    rv.reserve(str.size());
    for (size_t i = 0; i < str.size(); ++i) {
        if (str[i] == '%' && i + 2 < str.size()) {
            int hi = hexValue(str[i + 1]);
            int lo = hexValue(str[i + 2]);
            if (hi >= 0 && lo >= 0) {
                rv += static_cast<char>((hi << 4) | lo);
                i += 2;
                continue;
            }
        }
        rv += str[i];
    }
    return rv;
}

// returns the value escaped as in a JSON string
std::string jsonEscape(const std::string& str) {
    std::string rv;
    rv.reserve(str.size());
    for (char c : str) {
        switch (c) {
            case '"': rv += "\\\""; break;
            case '\\': rv += "\\\\"; break;
            case '\b': rv += "\\b"; break;
            case '\f': rv += "\\f"; break;
            case '\n': rv += "\\n"; break;
            case '\r': rv += "\\r"; break;
            case '\t': rv += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
                    rv += buf;
                } else {
                    rv += c;
                }
                break;
        }
    }
    return rv;
}

// marks each occurrence of the value in the text, ignoring ASCII case
void cover(const std::string& text_lc, const std::string& value, std::vector<bool>& covered) {
    if (value.empty() || value.size() > text_lc.size()) {
        return;
    }
    std::string value_lc = lowerCase(value);
    for (size_t pos = text_lc.find(value_lc); pos != std::string::npos; pos = text_lc.find(value_lc, pos + 1)) {
        std::fill(covered.begin() + pos, covered.begin() + pos + value_lc.size(), true);
    }
}

// the granularity of the part before a cut that is masked: the length of the longest credential rounded up to it, so
// that the masked part gives little of that length away
constexpr size_t cut_cover_granularity = 64;

// marks the part of the text that ends at \a end and that can hold the start of a credential that the driver cut
// there: as long as the longest credential (rounded up), whatever the text is, so that the result does not tell
// whether the text ends with the start of a credential, which would let a text that ends with a guess be checked
// character by character
void coverCut(size_t end, size_t longest, std::vector<bool>& covered) {
    if (!longest) {
        return;
    }
    size_t len = std::min(end, (longest + cut_cover_granularity - 1) / cut_cover_granularity
        * cut_cover_granularity);
    std::fill(covered.begin() + (end - len), covered.begin() + end, true);
}

void coverRange(size_t start, size_t end, std::vector<bool>& covered) {
    std::fill(covered.begin() + start, covered.begin() + end, true);
}

// the masks of the clients, for the driver's log messages, which name no client; never destroyed: the driver can log
// at exit, after the destruction of objects at namespace scope (#8450)
QoreNeverDestroyed<std::mutex> mask_registry_lock_storage;
std::mutex& mask_registry_lock = mask_registry_lock_storage.value;
QoreNeverDestroyed<std::vector<std::weak_ptr<const QoreMongoErrorMask>>> mask_registry_storage;
std::vector<std::weak_ptr<const QoreMongoErrorMask>>& mask_registry = mask_registry_storage.value;

bool isCredentialOption(const std::string& name_lc) {
    for (const char* option : credential_options) {
        if (name_lc == option) {
            return true;
        }
    }
    return false;
}

//! true if a mechanism properties value has, once decoded, a character that the property parser of a driver before
//! 2.0.0 (mongoc_uri_parse_auth_mechanism_properties() with scan_to_unichar(), libmongoc 1.26.0 and 1.30.14) reads
//! as more than a character: '&', a terminator of names and values (a value then takes the rest of the option), and
//! '\', which escapes the character after it
bool qore_mongo_mechanism_properties_special(const std::string& value) {
    return percentDecode(value).find_first_of("&\\") != std::string::npos;
}

//! destroys a BSON document that the driver initialized in a variable of the caller, also when an exception leaves
//! the scope
class BsonDestroyGuard {
public:
    explicit BsonDestroyGuard(bson_t* doc) : doc(doc) {
    }

    ~BsonDestroyGuard() {
        bson_destroy(doc);
    }

    BsonDestroyGuard(const BsonDestroyGuard&) = delete;
    BsonDestroyGuard& operator=(const BsonDestroyGuard&) = delete;

private:
    bson_t* doc;
};

bool isPublicMechanismProperty(const std::string& name) {
    std::string name_lc = lowerCase(name);
    for (const char* prop : public_mechanism_properties) {
        if (name_lc == prop) {
            return true;
        }
    }
    return false;
}

//! the names of the URI options of libmongoc 1.26.0 to 2.5.10, in lower case
const char* const known_uri_options[] = {
    "appname", "authmechanism", "authmechanismproperties", "authsource", "canonicalizehostname", "compressors",
    "connecttimeoutms", "directconnection", "enableoverloadretargeting", "gssapiservicename", "heartbeatfrequencyms",
    "journal", "loadbalanced", "localthresholdms", "maxadaptiveretries", "maxidletimems", "maxpoolsize",
    "maxstalenessseconds", "minpoolsize", "readconcernlevel", "readpreference", "readpreferencetags", "replicaset",
    "retryreads", "retrywrites", "safe", "servermonitoringmode", "serverselectiontimeoutms", "serverselectiontryonce",
    "slaveok", "socketcheckintervalms", "sockettimeoutms", "srvmaxhosts", "srvservicename", "ssl",
    "sslallowinvalidcertificates", "sslallowinvalidhostnames", "sslcertificateauthorityfile",
    "sslclientcertificatekeyfile", "sslclientcertificatekeypassword", "tls", "tlsallowinvalidcertificates",
    "tlsallowinvalidhostnames", "tlscafile", "tlscertificatekeyfile", "tlscertificatekeyfilepassword",
    "tlsdisablecertificaterevocationcheck", "tlsdisableocspendpointcheck", "tlsinsecure", "w", "waitqueuemultiple",
    "waitqueuetimeoutms", "wtimeoutms", "zlibcompressionlevel",
};

//! if the name (in lower case) is that of a URI option that the driver knows; another name is text that the driver
//! read as an option, such as a part of a credential after a '&' that is not percent-encoded
bool isKnownUriOption(const std::string& name_lc) {
    for (const char* option : known_uri_options) {
        if (name_lc == option) {
            return true;
        }
    }
    return false;
}

//! if the name is that of a property that the driver knows; the name of another can be a part of a credential
bool isKnownMechanismProperty(const std::string& name) {
    if (isPublicMechanismProperty(name)) {
        return true;
    }
    std::string name_lc = lowerCase(name);
    for (const char* prop : secret_mechanism_properties) {
        if (name_lc == prop) {
            return true;
        }
    }
    return false;
}
}

bool QoreMongoErrorMask::isKnownOption(const std::string& name) {
    return isKnownUriOption(lowerCase(name));
}

bool QoreMongoErrorMask::isAmbiguousText(const char* text) {
    if (!text) {
        return true;
    }
    // (e) a ';', which a driver before 2.0.0 does not read as a separator of options
    if (strchr(text, ';')) {
        return true;
    }
    const char* at = strchr(text, '@');
    if (!at) {
        return false;
    }
    // (a) more than one '@'
    if (strchr(at + 1, '@')) {
        return true;
    }
    // (d) a '/', '?' or ',' between "://" and the '@'
    const char* start = strstr(text, "://");
    start = (start && start < at) ? start + 3 : text;
    for (const char* p = start; p < at; ++p) {
        if (*p == '/' || *p == '?' || *p == ',') {
            return true;
        }
    }
    return false;
}

bool QoreMongoErrorMask::isAmbiguous(const char* text, const mongoc_uri_t* uri) {
    if (isAmbiguousText(text)) {
        return true;
    }
    // (c) an '@', but no user name and no password in the driver's parse
    return uri && strchr(text, '@') && !mongoc_uri_get_username(uri) && !mongoc_uri_get_password(uri);
}

QoreMongoErrorMask::QoreMongoErrorMask(const char* uri_string, const mongoc_uri_t* uri)
        : ambiguous(isAmbiguous(uri_string, uri)) {
    std::string str(uri_string ? uri_string : "");
    uri_lc = lowerCase(str);
    uri_decoded_lc = lowerCase(percentDecode(str));

    // the scheme, or the whole text if it has none
    size_t scheme_end = str.find("://");
    if (scheme_end == std::string::npos) {
        add(uri_values, str);
        scheme_end = 0;
    } else {
        add(uri_values, str.substr(0, scheme_end));
        scheme_end += 3;
    }

    // the user information: before the last '@' of the part before the options; the password follows the first ':'
    // of the user information, and in a text with more than one '@' also each part between them
    size_t options_start = str.find('?', scheme_end);
    std::string authority = str.substr(scheme_end,
        options_start == std::string::npos ? std::string::npos : options_start - scheme_end);
    size_t at = authority.rfind('@');
    if (at != std::string::npos) {
        std::string userinfo = authority.substr(0, at);
        add(uri_values, userinfo);
        size_t colon = userinfo.find(':');
        if (colon != std::string::npos) {
            add(secrets, userinfo.substr(colon + 1));
            add(uri_values, userinfo.substr(0, colon));
        }
        size_t first_at = userinfo.find('@');
        if (first_at != std::string::npos) {
            // a password with an '@' that is not percent-encoded, or user information that ends at the first '@'
            add(secrets, userinfo.substr(first_at + 1));
            std::string first = userinfo.substr(0, first_at);
            colon = first.find(':');
            if (colon != std::string::npos) {
                add(secrets, first.substr(colon + 1));
            }
        }
    }

    // the password as a 2.x driver reads it, which the mask of the parsed URI also has: the user information ends at
    // the first '@' of the text, also after a '?' that is not percent-encoded in the password (a 1.x driver looks for
    // the '@' before the first '/' only; the text from the first ':' to the first '@' is masked whole all the same);
    // this mask is used for the warnings that the driver logs while it parses the URI
    size_t driver_at = str.find('@', scheme_end);
    if (driver_at != std::string::npos) {
        size_t colon = str.find(':', scheme_end);
        if (colon != std::string::npos && colon + 1 < driver_at) {
            std::string region = str.substr(colon + 1, driver_at - colon - 1);
            add(secrets, region);
            // and each part of it between the characters that a driver can read as separators, so that a part of it
            // that the driver gives on its own is masked too
            size_t tstart = 0;
            while (tstart <= region.size()) {
                size_t tend = region.find_first_of("/?,&;=:", tstart);
                if (tend == std::string::npos) {
                    tend = region.size();
                }
                if (tend > tstart) {
                    add(secrets, region.substr(tstart, tend - tstart));
                }
                tstart = tend + 1;
            }
        }
    }

    // adds the value of a credential option, and of a mechanism property option the value of each property: what
    // follows the first ':' of each comma-separated property
    auto addCredential = [this](const std::string& name_lc, const std::string& value) {
        if (name_lc == gssapi_service_name_option) {
            // only the properties after the first one, the service name, which is not a secret
            addMechanismProperties(gssapi_service_name_prefix + value);
            return;
        }
        add(secrets, value);
        if (name_lc != mechanism_properties_option) {
            return;
        }
        addMechanismProperties(value);
    };

    // the options
    if (options_start != std::string::npos) {
        std::string options = str.substr(options_start + 1);
        size_t start = 0;
        while (start <= options.size()) {
            size_t end = options.find_first_of("&;", start);
            if (end == std::string::npos) {
                end = options.size();
            }
            std::string option = options.substr(start, end - start);
            size_t eq = option.find('=');
            std::string name_lc = lowerCase(percentDecode(option.substr(0, eq)));
            // an option that the driver does not know, name and value, is masked as a credential: it is text that
            // the driver read as an option, such as a part of a credential after a '&' or ';' that is not
            // percent-encoded, which the driver gives in its errors and warnings
            bool known = isKnownUriOption(name_lc);
            if (!name_lc.empty()) {
                if (known) {
                    option_names.push_back(lowerCase(option.substr(0, eq)));
                    option_names.push_back(name_lc);
                } else {
                    add(secrets, option.substr(0, eq));
                }
            }
            if (eq != std::string::npos) {
                std::string value = option.substr(eq + 1);
                add(uri_values, value);
                if (!known && !value.empty()) {
                    add(secrets, value);
                }
                if (isCredentialOption(name_lc) || name_lc == gssapi_service_name_option) {
                    addCredential(name_lc, value);
                }
            }
            start = end + 1;
        }
    }
    // the value of a credential option as the driver reads it: the options start at the first '?' after the user
    // information that ends at the first '@' (a password can have a '?'), and a value ends at the next '&' (a ';' is
    // part of it); the reading above takes the first '?' and a ';' as separators too
    size_t driver_options = str.find('?', driver_at == std::string::npos ? scheme_end : driver_at);
    if (driver_options != std::string::npos) {
        std::string options = str.substr(driver_options + 1);
        size_t start = 0;
        while (start <= options.size()) {
            size_t end = options.find('&', start);
            if (end == std::string::npos) {
                end = options.size();
            }
            std::string option = options.substr(start, end - start);
            size_t eq = option.find('=');
            std::string name_lc = lowerCase(percentDecode(option.substr(0, eq)));
            if (!name_lc.empty() && !isKnownUriOption(name_lc)) {
                add(secrets, option.substr(0, eq));
                if (eq != std::string::npos && eq + 1 < option.size()) {
                    add(secrets, option.substr(eq + 1));
                }
            }
            if (eq != std::string::npos) {
                if (isCredentialOption(name_lc) || name_lc == gssapi_service_name_option) {
                    addCredential(name_lc, option.substr(eq + 1));
                }
            }
            start = end + 1;
        }
    }

    // the values of the parsed URI, which the driver percent-decoded
    if (uri) {
        if (const char* password = mongoc_uri_get_password(uri)) {
            add(secrets, password);
        }
        for (const char* option : {MONGOC_URI_TLSCERTIFICATEKEYFILEPASSWORD,
                MONGOC_URI_SSLCLIENTCERTIFICATEKEYPASSWORD}) {
            if (const char* value = mongoc_uri_get_option_as_utf8(uri, option, nullptr)) {
                add(secrets, value);
            }
        }
        bson_t props;
        if (mongoc_uri_get_mechanism_properties(uri, &props)) {
            // destroyed on every path, also when add() raises std::bad_alloc, as the API requires (libmongoc 1.26 to
            // 2.6 initialize it statically over the URI's own document, so that nothing would leak today)
            BsonDestroyGuard props_guard(&props);
            bson_iter_t iter;
            if (bson_iter_init(&iter, &props)) {
                while (bson_iter_next(&iter)) {
                    if (BSON_ITER_HOLDS_UTF8(&iter) && !isPublicMechanismProperty(bson_iter_key(&iter))) {
                        uint32_t len = 0;
                        const char* value = bson_iter_utf8(&iter, &len);
                        add(secrets, std::string(value, len));
                    }
                    // the name of a property that the driver does not know can be a part of a token
                    if (!isKnownMechanismProperty(bson_iter_key(&iter))) {
                        add(secrets, bson_iter_key(&iter));
                    }
                }
            }
        }
    }
}

void QoreMongoErrorMask::addMechanismProperties(const std::string& value) {
    // a '&' or '\' once decoded: a driver before 2.0.0 reads the value of a property up to the end of the option (see
    // qore_mongo_mask_mechanism_properties())
    bool special = qore_mongo_mechanism_properties_special(value);
    for (const std::string& props : {value, percentDecode(value)}) {
        size_t pstart = 0;
        while (pstart <= props.size()) {
            size_t pend = props.find(',', pstart);
            if (pend == std::string::npos) {
                pend = props.size();
            }
            std::string prop = props.substr(pstart, pend - pstart);
            size_t colon = prop.find(':');
            if (colon == std::string::npos) {
                // a part of a token with a ',' (a driver before 2.0.0 leaves it out, a driver from 2.0.0 on
                // refuses the URI)
                if (!prop.empty()) {
                    add(secrets, prop);
                }
            } else if (!isPublicMechanismProperty(prop.substr(0, colon))) {
                add(secrets, prop.substr(colon + 1));
                // the name of a property that the driver does not know can be a part of a token
                if (!isKnownMechanismProperty(prop.substr(0, colon))) {
                    add(secrets, prop.substr(0, colon));
                }
                // a driver before 2.0.0 reads a value with a ':' (or in an option with a '&' or '\') up to the end of
                // the option, the properties after it included
                if (special || prop.find(':', colon + 1) != std::string::npos) {
                    add(secrets, props.substr(pstart + colon + 1));
                }
            }
            pstart = pend + 1;
        }
    }
}

namespace {
//! percent-encodes every byte of a text but the unreserved characters of RFC 3986 (letters, digits, "-._~"), and
//! those of keep
std::string qore_mongo_uri_encode(const char* str, size_t len, const char* keep = "") {
    static const char hex[] = "0123456789ABCDEF";
    std::string rv;
    rv.reserve(len);
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = static_cast<unsigned char>(str[i]);
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.'
                || c == '_' || c == '~' || (c && strchr(keep, c))) {
            rv += static_cast<char>(c);
        } else {
            rv += '%';
            rv += hex[c >> 4];
            rv += hex[c & 0xf];
        }
    }
    return rv;
}

std::string qore_mongo_uri_encode(const char* str) {
    return qore_mongo_uri_encode(str, strlen(str));
}

//! if a text that the driver parsed has an '@', a '\' or a ';': text after the end of a user information that the
//! driver ended at an earlier '@' than the user meant (the rest of a password with an '@' that is not
//! percent-encoded, or after an escaped '@' that a 2.x driver does not read as one), the '@' of a user information
//! that a 1.x driver did not read, or a value that a 1.x driver did not end at a ';' (it separates options with '&'
//! only), which can hold the options after it
bool qore_mongo_uri_suspect(const char* str, size_t len) {
    return memchr(str, '@', len) || memchr(str, '\\', len) || memchr(str, ';', len);
}

bool qore_mongo_uri_suspect(const char* str) {
    return qore_mongo_uri_suspect(str, strlen(str));
}

//! appends the value of a parsed option or credential that is not a credential itself: its text, encoded; a value
//! of another type than a string, a number or a boolean is replaced; a text with an '@', a '\' or a ';' sets
//! suspect
void qore_mongo_uri_append_value(std::string& rv, const bson_iter_t& iter, bool& suspect) {
    char buf[64];
    switch (bson_iter_type(&iter)) {
        case BSON_TYPE_UTF8: {
            uint32_t len = 0;
            const char* value = bson_iter_utf8(&iter, &len);
            if (qore_mongo_uri_suspect(value, len)) {
                suspect = true;
            }
            rv += qore_mongo_uri_encode(value, len);
            break;
        }
        case BSON_TYPE_INT32:
            snprintf(buf, sizeof buf, "%d", static_cast<int>(bson_iter_int32(&iter)));
            rv += buf;
            break;
        case BSON_TYPE_INT64:
            snprintf(buf, sizeof buf, "%lld", static_cast<long long>(bson_iter_int64(&iter)));
            rv += buf;
            break;
        case BSON_TYPE_BOOL:
            rv += bson_iter_bool(&iter) ? "true" : "false";
            break;
        default:
            rv += QORE_MONGO_MASK;
            break;
    }
}

//! appends the authMechanismProperties of a parsed URI: the value of a public property, the name of a property that
//! the driver knows with its value replaced, and a property that it does not know replaced whole, name and value; a
//! public value with an '@' or a ';' sets suspect
void qore_mongo_uri_append_properties(std::string& rv, const bson_t* props, bool& suspect) {
    bson_iter_t iter;
    if (!bson_iter_init(&iter, props)) {
        rv += QORE_MONGO_MASK;
        return;
    }
    bool first = true;
    while (bson_iter_next(&iter)) {
        if (!first) {
            rv += ',';
        }
        first = false;
        const char* name = bson_iter_key(&iter);
        if (!isKnownMechanismProperty(name)) {
            rv += QORE_MONGO_MASK ":" QORE_MONGO_MASK;
            continue;
        }
        rv += qore_mongo_uri_encode(name);
        rv += ':';
        // a public value with a ':', ',', '&' or '\' can hold what a driver before 2.0.0 reads after it as a part of
        // it (a value with a ':' or '&' takes the rest of the option, and a '\' escapes the separator after it): the
        // secret that the user meant to give after it, so it is replaced
        uint32_t len = 0;
        const char* value = BSON_ITER_HOLDS_UTF8(&iter) ? bson_iter_utf8(&iter, &len) : nullptr;
        if (isPublicMechanismProperty(name) && value && !memchr(value, ':', len) && !memchr(value, ',', len)
                && !memchr(value, '&', len) && !memchr(value, '\\', len)) {
            qore_mongo_uri_append_value(rv, iter, suspect);
        } else {
            rv += QORE_MONGO_MASK;
        }
    }
}

//! frees a URI of the driver
struct QoreMongoUriDeleter {
    void operator()(mongoc_uri_t* uri) const {
        mongoc_uri_destroy(uri);
    }
};
}

std::string QoreMongoErrorMask::maskParsedUri(const mongoc_uri_t* uri) {
    std::string rv;
    const char* srv = mongoc_uri_get_srv_hostname(uri);
    const char* scheme = srv ? "mongodb+srv://" : "mongodb://";
    rv += scheme;

    // a URI whose text is ambiguous (isAmbiguous()) is given as its scheme only: a password can then be read as any
    // part of the URI; the URI is also given as its scheme only when a host, the database or a value that would be
    // given has an '@', a '\' or a ';' (the driver's own reading of such a URI, as for an escaped '@' that a 2.x
    // driver does not read as one, or a value with a ';', which a driver before 2.0.0 does not end there)
    const char* text = mongoc_uri_get_string(uri);
    if (!text || isAmbiguous(text, uri)) {
        return std::string(scheme) + QORE_MONGO_MASK;
    }
    const char* username = mongoc_uri_get_username(uri);
    const char* password = mongoc_uri_get_password(uri);
    bool suspect = false;

    // the user information: the user name, which is not a credential, and the password replaced
    if (username || password) {
        if (username) {
            // a user name with a ':' or a '\' is one that a driver read from a user information with an escaped ':'
            // (a 1.x driver reads "u\:secret" as the user name), which can hold the password that the user meant to
            // give: it is replaced
            if (strpbrk(username, ":\\")) {
                rv += QORE_MONGO_MASK;
            } else {
                rv += qore_mongo_uri_encode(username);
            }
        }
        if (password) {
            rv += ":" QORE_MONGO_MASK;
        }
        rv += '@';
    }

    // the hosts as the driver read them (an IPv6 address in brackets, with its port)
    if (srv) {
        if (qore_mongo_uri_suspect(srv)) {
            suspect = true;
        }
        rv += qore_mongo_uri_encode(srv);
    } else {
        bool first = true;
        for (const mongoc_host_list_t* host = mongoc_uri_get_hosts(uri); host; host = host->next) {
            if (!first) {
                rv += ',';
            }
            first = false;
            if (qore_mongo_uri_suspect(host->host_and_port)) {
                suspect = true;
            }
            rv += qore_mongo_uri_encode(host->host_and_port, strlen(host->host_and_port), "[]:");
        }
    }
    rv += '/';
    if (const char* db = mongoc_uri_get_database(uri)) {
        if (qore_mongo_uri_suspect(db)) {
            suspect = true;
        }
        rv += qore_mongo_uri_encode(db);
    }

    // the options as the driver read them, with the names it stores them under; a credential option is replaced, and
    // so is the value of any other credential that the driver keeps
    std::vector<std::string> options;
    bson_iter_t iter;
    const bson_t* credentials = mongoc_uri_get_credentials(uri);
    if (credentials && bson_iter_init(&iter, credentials)) {
        while (bson_iter_next(&iter)) {
            const char* key = bson_iter_key(&iter);
            std::string key_lc = lowerCase(key);
            if (key_lc == "username" || key_lc == "password") {
                continue;
            }
            std::string opt = qore_mongo_uri_encode(key);
            opt += '=';
            if (key_lc == mechanism_properties_option && BSON_ITER_HOLDS_DOCUMENT(&iter)) {
                bson_t props;
                uint32_t len = 0;
                const uint8_t* data = nullptr;
                bson_iter_document(&iter, &len, &data);
                if (data && bson_init_static(&props, data, len)) {
                    qore_mongo_uri_append_properties(opt, &props, suspect);
                } else {
                    opt += QORE_MONGO_MASK;
                }
            } else if (key_lc == "authmechanism" || key_lc == "authsource") {
                qore_mongo_uri_append_value(opt, iter, suspect);
            } else {
                opt += QORE_MONGO_MASK;
            }
            options.push_back(opt);
        }
    }
    const bson_t* opts = mongoc_uri_get_options(uri);
    if (opts && bson_iter_init(&iter, opts)) {
        while (bson_iter_next(&iter)) {
            const char* key = bson_iter_key(&iter);
            std::string key_lc = lowerCase(key);
            // readPreferenceTags, readConcernLevel and compressors are not kept in the options by the driver (it keeps
            // them in its read preferences, read concern and compressors; libmongoc 1.26.0 to 2.5.10), so they are not
            // given; a value of another type than a string, a number or a boolean is replaced; an option of a name
            // that is not known here (such as a credential option of a later driver) is not given at all
            if (!isKnownOption(key)) {
                continue;
            }
            std::string opt = qore_mongo_uri_encode(key);
            opt += '=';
            if (isCredentialOption(key_lc)) {
                opt += QORE_MONGO_MASK;
            } else {
                qore_mongo_uri_append_value(opt, iter, suspect);
            }
            options.push_back(opt);
        }
    }
    if (suspect) {
        return std::string(scheme) + QORE_MONGO_MASK;
    }
    for (size_t i = 0; i < options.size(); ++i) {
        rv += i ? '&' : '?';
        rv += options[i];
    }
    return rv;
}

std::string QoreMongoErrorMask::maskUri(const std::string& str) {
    if (str.empty()) {
        return str;
    }
    bson_error_t error;
    std::unique_ptr<mongoc_uri_t, QoreMongoUriDeleter> uri(mongoc_uri_new_with_error(str.c_str(), &error));
    if (!uri) {
        // a URI that the driver cannot parse: nothing of it is known, so nothing of it is given but its scheme, if
        // it is one of the driver's
        if (!str.compare(0, 10, "mongodb://")) {
            return "mongodb://" QORE_MONGO_MASK;
        }
        if (!str.compare(0, 14, "mongodb+srv://")) {
            return "mongodb+srv://" QORE_MONGO_MASK;
        }
        return QORE_MONGO_MASK;
    }
    return maskParsedUri(uri.get());
}

void QoreMongoErrorMask::add(std::vector<std::string>& list, const std::string& value) {
    std::string decoded = percentDecode(value);
    // escaped as in a JSON string: the driver's structured log gives commands and replies as JSON text
    for (const std::string& v : {value, decoded, jsonEscape(value), jsonEscape(decoded)}) {
        if (!v.empty() && std::find(list.begin(), list.end(), v) == list.end()) {
            list.push_back(v);
        }
    }
}

void QoreMongoErrorMask::coverCredentials(const std::string& text_lc, std::vector<bool>& covered) const {
    assert(covered.size() == text_lc.size());
    for (const std::string& secret : secrets) {
        cover(text_lc, secret, covered);
    }
    // a text that the driver can have cut can end with the start of a credential: a text of the length of the
    // driver's error buffer (or longer, as a log message that contains a cut text), and the end of a text before the
    // "..." that marks a text that was shortened, which the structured log does at any length that it is configured
    // with (MONGODB_LOG_MAX_DOCUMENT_LENGTH; qoretechnologies/qore#8944)
    size_t longest = 0;
    for (const std::string& secret : secrets) {
        longest = std::max(longest, secret.size());
    }
    size_t end = text_lc.size();
    if (end >= QORE_MONGO_ERROR_TEXT_MAX) {
        coverCut(end, longest, covered);
    }
    if (end >= shortened_marker_len && !text_lc.compare(end - shortened_marker_len, shortened_marker_len,
            shortened_marker)) {
        coverCut(end - shortened_marker_len, longest, covered);
    }
}

std::string QoreMongoErrorMask::applyCover(const std::string& str, const std::vector<bool>& covered) {
    assert(covered.size() == str.size());
    std::string rv;
    rv.reserve(str.size());
    for (size_t i = 0; i < str.size(); ++i) {
        if (!covered[i]) {
            rv += str[i];
            continue;
        }
        rv += QORE_MONGO_MASK;
        while (i + 1 < str.size() && covered[i + 1]) {
            ++i;
        }
    }
    return rv;
}

bool QoreMongoErrorMask::inUri(const std::string& text) const {
    std::string text_lc = lowerCase(text);
    return uri_lc.find(text_lc) != std::string::npos || uri_decoded_lc.find(text_lc) != std::string::npos;
}

bool QoreMongoErrorMask::isOptionName(const std::string& text) const {
    return std::find(option_names.begin(), option_names.end(), lowerCase(text)) != option_names.end();
}

std::string QoreMongoErrorMask::mask(const char* text, bool uri_parse) const {
    std::string str(text ? text : "");
    std::string str_lc = lowerCase(str);
    std::vector<bool> covered(str.size(), false);

    coverCredentials(str_lc, covered);

    if (uri_parse) {
        for (const std::string& value : uri_values) {
            cover(str_lc, value, covered);
        }
        // each quoted part that occurs in the URI, except an option's name
        for (size_t pos = 0; pos < str.size(); ++pos) {
            char quote = str[pos];
            if (quote != '"' && quote != '\'') {
                continue;
            }
            size_t start = pos + 1;
            size_t end = str.find(quote, start);
            if (end == std::string::npos) {
                end = str.size();
            }
            std::string part = str.substr(start, end - start);
            if (!part.empty() && inUri(part) && !isOptionName(part)) {
                size_t eq = part.find('=');
                if (eq != std::string::npos && eq && isOptionName(part.substr(0, eq))) {
                    coverRange(start + eq + 1, end, covered);
                } else {
                    coverRange(start, end, covered);
                }
            }
            pos = end;
        }
    }

    return applyCover(str, covered);
}

QoreStringNode* QoreMongoErrorMask::describe(const char* what, const bson_error_t& error, bool uri_parse) const {
    if (ambiguous) {
        // no text of the driver: a part of the password can be anywhere in it
        QoreStringNode* desc = new QoreStringNode(QCS_UTF8);
        desc->sprintf("%s: %s (domain %u, code %u)", what, QORE_MONGO_AMBIGUOUS_URI, error.domain, error.code);
        return desc;
    }
    try {
        std::string masked = mask(error.message, uri_parse);
        QoreStringNode* desc = new QoreStringNode(QCS_UTF8);
        desc->sprintf("%s: %s (domain %u, code %u)", what, masked.c_str(), error.domain, error.code);
        return desc;
    } catch (std::bad_alloc&) {
        return qore_mongo_error_desc(nullptr, what, error);
    }
}

QoreStringNode* qore_mongo_error_desc(const QoreMongoErrorMask* mask, const char* what, const bson_error_t& error) {
    if (mask) {
        return mask->describe(what, error);
    }
    QoreStringNode* desc = new QoreStringNode(QCS_UTF8);
    desc->sprintf("%s (domain %u, code %u)", what, error.domain, error.code);
    return desc;
}

size_t qore_mongo_registered_mask_count() {
    std::lock_guard<std::mutex> lock(mask_registry_lock);
    return std::count_if(mask_registry.begin(), mask_registry.end(),
        [](const std::weak_ptr<const QoreMongoErrorMask>& m) { return !m.expired(); });
}

void qore_mongo_register_error_mask(const qore_mongo_error_mask_t& mask) {
    std::lock_guard<std::mutex> lock(mask_registry_lock);
    // the masks of the clients that no longer exist are removed
    mask_registry.erase(std::remove_if(mask_registry.begin(), mask_registry.end(),
        [](const std::weak_ptr<const QoreMongoErrorMask>& m) { return m.expired(); }), mask_registry.end());
    mask_registry.push_back(mask);
}

namespace {
//! the mask of the innermost QoreMongoLogScope of this thread, or nullptr
thread_local const QoreMongoErrorMask* qore_mongo_log_scope_mask = nullptr;

//! frees a URI of the driver
struct QoreMongoParsedUriDeleter {
    void operator()(mongoc_uri_t* uri) const {
        mongoc_uri_destroy(uri);
    }
};
}

QoreMongoLogScope::QoreMongoLogScope(const QoreMongoErrorMask* mask) : prev(qore_mongo_log_scope_mask) {
    qore_mongo_log_scope_mask = mask;
}

QoreMongoLogScope::~QoreMongoLogScope() {
    qore_mongo_log_scope_mask = prev;
}

std::string QoreMongoErrorMask::maskLog(const std::string& message) const {
    std::vector<bool> covered(message.size(), false);
    coverCredentials(lowerCase(message), covered);
    return applyCover(message, covered);
}

bool QoreMongoErrorMask::checkUriHosts(const mongoc_uri_t* uri, QoreSandboxManager& policy) {
    if (const char* srv = mongoc_uri_get_srv_hostname(uri)) {
        return policy.network().checkHostname(srv, 0, QSEC_NET_TCP);
    }
    for (const mongoc_host_list_t* host = mongoc_uri_get_hosts(uri); host; host = host->next) {
        // a Unix domain socket is refused under a sandbox: no network policy applies to it, and the module's stream
        // cannot connect to one in any case (its host is resolved as a network host)
        if (host->family == AF_UNIX) {
            return false;
        }
        struct sockaddr_storage addr;
        memset(&addr, 0, sizeof addr);
        socklen_t len = 0;
        struct sockaddr_in* in4 = reinterpret_cast<struct sockaddr_in*>(&addr);
        struct sockaddr_in6* in6 = reinterpret_cast<struct sockaddr_in6*>(&addr);
        if (inet_pton(AF_INET, host->host, &in4->sin_addr) == 1) {
            in4->sin_family = AF_INET;
            in4->sin_port = htons(host->port);
            len = sizeof *in4;
        } else if (inet_pton(AF_INET6, host->host, &in6->sin6_addr) == 1) {
            in6->sin6_family = AF_INET6;
            in6->sin6_port = htons(host->port);
            len = sizeof *in6;
        }
        if (len) {
            // the denial is the URI's, with a fixed text: the policy's exception is not passed on
            ExceptionSink check_xsink;
            // the caller of this function refuses the URI
            QoreAccessProbe probe(check_xsink);
            bool allowed = policy.checkNetworkAccess(host->host, reinterpret_cast<const struct sockaddr*>(&addr),
                len, QSEC_NET_TCP, &check_xsink);
            check_xsink.clear();
            if (!allowed) {
                return false;
            }
        } else if (!policy.network().checkHostname(host->host, host->port, QSEC_NET_TCP)) {
            return false;
        }
    }
    return true;
}

mongoc_uri_t* QoreMongoErrorMask::parseClientUri(const char* uri_string,
        const std::vector<QoreSandboxManager*>& policies, std::shared_ptr<const QoreMongoErrorMask>& mask,
        ExceptionSink* xsink) {
    // refused before the driver parses it: the driver then logs nothing about it
    if (isAmbiguousText(uri_string)) {
        xsink->raiseException("MONGODB-CLIENT-ERROR", QORE_MONGO_REFUSED_URI);
        return nullptr;
    }
    std::shared_ptr<const QoreMongoErrorMask> text_mask = std::make_shared<const QoreMongoErrorMask>(uri_string,
        nullptr);
    bson_error_t error;
    std::unique_ptr<mongoc_uri_t, QoreMongoParsedUriDeleter> uri;
    {
        // the warnings that the driver logs while it parses the URI are masked with its mask only
        QoreMongoLogScope scope(text_mask.get());
        uri.reset(mongoc_uri_new_with_error(uri_string, &error));
    }
    if (!uri) {
        text_mask->raise(xsink, "MONGODB-CLIENT-ERROR", "failed to parse MongoDB URI", error, true);
        return nullptr;
    }
    // the mask of the parsed URI, which has the values that the driver decoded
    std::shared_ptr<const QoreMongoErrorMask> parsed_mask = std::make_shared<const QoreMongoErrorMask>(uri_string,
        uri.get());
    // ambiguous in the driver's parse only (an '@' without user information): refused before the client is created
    // and before any other check that could give a value that the driver read
    if (parsed_mask->isAmbiguous()) {
        xsink->raiseException("MONGODB-CLIENT-ERROR", QORE_MONGO_REFUSED_URI);
        return nullptr;
    }
    // code that may not connect to a host of the URI does not register a mask: the masks of the clients mask the
    // driver's log messages that no client's scope gives, of every client
    for (QoreSandboxManager* policy : policies) {
        if (policy && !checkUriHosts(uri.get(), *policy)) {
            QoreAccessDeciderHelper decider(*policy);
            qore_raise_access_refusal(xsink, QoreAccessKind::Network, QORE_MONGO_DENIED_HOST);
            return nullptr;
        }
    }
    qore_mongo_register_error_mask(parsed_mask);
    mask = parsed_mask;
    return uri.release();
}

std::string qore_mongo_mask_log_message(const std::string& message) {
    std::string message_lc = lowerCase(message);
    // the credentials of every client are marked in the text before any is replaced, so that one client's credential
    // cannot split another's that contains it
    std::vector<bool> covered(message.size(), false);
    // a message about one client, in a scope of its mask: masked with its mask only, so that no other client's
    // credentials change it
    if (const QoreMongoErrorMask* scope_mask = qore_mongo_log_scope_mask) {
        scope_mask->coverCredentials(message_lc, covered);
        return QoreMongoErrorMask::applyCover(message, covered);
    }
    {
        std::lock_guard<std::mutex> lock(mask_registry_lock);
        for (const std::weak_ptr<const QoreMongoErrorMask>& m : mask_registry) {
            if (qore_mongo_error_mask_t mask = m.lock()) {
                mask->coverCredentials(message_lc, covered);
            }
        }
    }
    return QoreMongoErrorMask::applyCover(message, covered);
}

bool qore_mongo_built_with_structured_log() {
#if MONGOC_CHECK_VERSION(1, 30, 0)
    return true;
#else
    return false;
#endif
}

bool qore_mongo_structured_log_unmasked(int runtime_major, int runtime_minor, bool built_with_structured_log) {
    return !built_with_structured_log && (runtime_major > 1 || (runtime_major == 1 && runtime_minor >= 30));
}

std::string qore_mongo_mask_log_message(const char* message) {
    return qore_mongo_mask_log_message(std::string(message ? message : ""));
}
