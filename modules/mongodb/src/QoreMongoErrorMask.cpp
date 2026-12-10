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
#include <cassert>
#include <cstdio>
#include <cstring>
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
// none: a driver before 2.0.0 does not check the names, and a token with a ',' gives a property whose name is a part
// of the token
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

bool isPublicMechanismProperty(const std::string& name) {
    std::string name_lc = lowerCase(name);
    for (const char* prop : public_mechanism_properties) {
        if (name_lc == prop) {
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

QoreMongoErrorMask::QoreMongoErrorMask(const char* uri_string, const mongoc_uri_t* uri) {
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

    // the password as the driver reads it, which the mask of the parsed URI also has: the user information ends at
    // the first '@' of the text, also after a '?' that is not percent-encoded in the password (the driver rejects an
    // unencoded '/' or '@' there); this mask is used for the warnings that the driver logs while it parses the URI
    size_t driver_at = str.find('@', scheme_end);
    if (driver_at != std::string::npos) {
        size_t colon = str.find(':', scheme_end);
        if (colon != std::string::npos && colon + 1 < driver_at) {
            add(secrets, str.substr(colon + 1, driver_at - colon - 1));
        }
    }

    // adds the value of a credential option, and of a mechanism property option the value of each property: what
    // follows the first ':' of each comma-separated property
    auto addCredential = [this](const std::string& name_lc, const std::string& value) {
        add(secrets, value);
        if (name_lc != mechanism_properties_option) {
            return;
        }
        for (const std::string& props : {value, percentDecode(value)}) {
            size_t pstart = 0;
            while (pstart <= props.size()) {
                size_t pend = props.find(',', pstart);
                if (pend == std::string::npos) {
                    pend = props.size();
                }
                std::string prop = props.substr(pstart, pend - pstart);
                size_t colon = prop.find(':');
                if (colon != std::string::npos && !isPublicMechanismProperty(prop.substr(0, colon))) {
                    add(secrets, prop.substr(colon + 1));
                    // the name of a property that the driver does not know can be a part of a token
                    if (!isKnownMechanismProperty(prop.substr(0, colon))) {
                        add(secrets, prop.substr(0, colon));
                    }
                }
                pstart = pend + 1;
            }
        }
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
            if (!name_lc.empty()) {
                option_names.push_back(lowerCase(option.substr(0, eq)));
                option_names.push_back(name_lc);
            }
            if (eq != std::string::npos) {
                std::string value = option.substr(eq + 1);
                add(uri_values, value);
                if (isCredentialOption(name_lc)) {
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
            if (eq != std::string::npos) {
                std::string name_lc = lowerCase(percentDecode(option.substr(0, eq)));
                if (isCredentialOption(name_lc)) {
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
            bson_destroy(&props);
        }
    }
}

std::string QoreMongoErrorMask::maskUri(const std::string& str) {
    std::string rv;
    rv.reserve(str.size());

    // the scheme; a text without one is a URI that the driver could not have parsed: nothing is known of its parts
    size_t scheme_end = str.find("://");
    if (scheme_end == std::string::npos) {
        return str.empty() ? str : QORE_MONGO_MASK;
    }
    scheme_end += 3;

    // the user information, as the driver reads it: up to the first '@' (a password can have a '?' that is not
    // percent-encoded; the driver rejects an unencoded '/' or '@' in it, which this masks all the same); the password
    // is all that follows the first ':' of it
    size_t at = str.find('@', scheme_end);
    // the part of the text before this offset is in rv
    size_t copied = 0;
    size_t hosts_start = scheme_end;
    if (at != std::string::npos) {
        size_t colon = str.find(':', scheme_end);
        if (colon != std::string::npos && colon + 1 < at) {
            rv.append(str, 0, colon + 1);
            rv += QORE_MONGO_MASK;
            copied = at;
        }
        hosts_start = at;
    }
    // the hosts and the database
    size_t options_start = str.find('?', hosts_start);
    size_t authority_end = options_start == std::string::npos ? str.size() : options_start;
    rv.append(str, copied, authority_end - copied);
    if (options_start == std::string::npos) {
        return rv;
    }

    // the options, with their separators as given; the driver separates them with '&' only (a ';' is part of a value)
    rv += '?';
    size_t start = options_start + 1;
    while (start <= str.size()) {
        size_t end = str.find('&', start);
        if (end == std::string::npos) {
            end = str.size();
        }
        std::string option = str.substr(start, end - start);
        size_t eq = option.find('=');
        std::string name_lc = lowerCase(percentDecode(option.substr(0, eq)));
        if (eq == std::string::npos || eq + 1 == option.size() || !isCredentialOption(name_lc)) {
            rv += option;
        } else {
            rv.append(option, 0, eq + 1);
            if (name_lc != mechanism_properties_option) {
                rv += QORE_MONGO_MASK;
            } else {
                // each comma-separated property: the value of one that never carries secrets is kept
                std::string props = option.substr(eq + 1);
                size_t pstart = 0;
                while (pstart <= props.size()) {
                    size_t pend = props.find(',', pstart);
                    if (pend == std::string::npos) {
                        pend = props.size();
                    }
                    std::string prop = props.substr(pstart, pend - pstart);
                    size_t colon = prop.find(':');
                    if (colon == std::string::npos
                            // the driver splits the properties after decoding them: a name with an encoded ':' or ','
                            // holds a value or another property
                            || percentDecode(prop.substr(0, colon)).find_first_of(":,") != std::string::npos
                            // a name that the driver does not know can be a part of a token that has a ','
                            || !isKnownMechanismProperty(percentDecode(prop.substr(0, colon)))) {
                        if (!prop.empty()) {
                            rv += QORE_MONGO_MASK;
                        }
                    } else if ((isPublicMechanismProperty(percentDecode(prop.substr(0, colon)))
                                // the driver separates the properties after decoding them: a public value with an
                                // encoded ',' can hold another property, which is masked with it
                                && lowerCase(prop).find("%2c") == std::string::npos)
                            || colon + 1 == prop.size()) {
                        rv += prop;
                    } else {
                        rv.append(prop, 0, colon + 1);
                        rv += QORE_MONGO_MASK;
                    }
                    if (pend < props.size()) {
                        rv += ',';
                    }
                    pstart = pend + 1;
                }
            }
        }
        if (end < str.size()) {
            rv += str[end];
        }
        start = end + 1;
    }
    return rv;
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

void qore_mongo_register_error_mask(const qore_mongo_error_mask_t& mask) {
    std::lock_guard<std::mutex> lock(mask_registry_lock);
    // the masks of the clients that no longer exist are removed
    mask_registry.erase(std::remove_if(mask_registry.begin(), mask_registry.end(),
        [](const std::weak_ptr<const QoreMongoErrorMask>& m) { return m.expired(); }), mask_registry.end());
    mask_registry.push_back(mask);
}

std::string qore_mongo_mask_log_message(const std::string& message) {
    std::string message_lc = lowerCase(message);
    // the credentials of every client are marked in the text before any is replaced, so that one client's credential
    // cannot split another's that contains it
    std::vector<bool> covered(message.size(), false);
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

std::string qore_mongo_mask_log_message(const char* message) {
    return qore_mongo_mask_log_message(std::string(message ? message : ""));
}
