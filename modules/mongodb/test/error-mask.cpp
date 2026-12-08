/* Copyright (C) 2026 Qore Technologies, s.r.o.
 * SPDX-License-Identifier: MIT
 */
// The driver's error texts are masked with the values of the client's URI before the module passes them on
// (issue #8944): the credentials everywhere, and for an error of the parsing of the URI its other values too
#include "QoreMongoErrorMask.h"

#include <cstdio>
#include <cstring>
#include <random>
#include <stdexcept>
#include <string>

namespace {

unsigned checks = 0;

std::string withoutSentinel(std::string text);

// a failure's message never shows the sentinel
void require(bool condition, const std::string& message) {
    ++checks;
    if (!condition) {
        throw std::runtime_error(withoutSentinel(message));
    }
}

// a value that occurs in no text of the driver
std::string makeSentinel() {
    std::random_device rd;
    std::mt19937_64 gen(rd());
    char buf[32];
    std::snprintf(buf, sizeof(buf), "Snt%016llx", static_cast<unsigned long long>(gen()));
    return buf;
}

const std::string sentinel = makeSentinel();

bool containsNoCase(const std::string& text, const std::string& value) {
    std::string t(text), v(value);
    for (char& c : t) {
        c = qore_tolower(static_cast<unsigned char>(c));
    }
    for (char& c : v) {
        c = qore_tolower(static_cast<unsigned char>(c));
    }
    return t.find(v) != std::string::npos;
}

// replaces each occurrence of the sentinel with "<S>", ignoring ASCII case
std::string withoutSentinel(std::string text) {
    std::string lc(text), s(sentinel);
    for (char& c : lc) {
        c = qore_tolower(static_cast<unsigned char>(c));
    }
    for (char& c : s) {
        c = qore_tolower(static_cast<unsigned char>(c));
    }
    for (size_t pos = lc.rfind(s); pos != std::string::npos; pos = pos ? lc.rfind(s, pos - 1) : std::string::npos) {
        text.replace(pos, s.size(), "<S>");
    }
    return text;
}

// replaces each "<S>" in the template with the sentinel
std::string withSentinel(const char* tmpl) {
    std::string rv(tmpl);
    for (size_t pos = rv.find("<S>"); pos != std::string::npos; pos = rv.find("<S>", pos + sentinel.size())) {
        rv.replace(pos, 3, sentinel);
    }
    return rv;
}

// owns a parsed URI
class Uri {
public:
    explicit Uri(const std::string& str) {
        std::memset(&error, 0, sizeof(error));
        uri = mongoc_uri_new_with_error(str.c_str(), &error);
    }
    ~Uri() {
        if (uri) {
            mongoc_uri_destroy(uri);
        }
    }
    Uri(const Uri&) = delete;
    Uri& operator=(const Uri&) = delete;

    mongoc_uri_t* uri;
    bson_error_t error;
};

// the description of an error as the client gives it
std::string describe(const QoreMongoErrorMask& mask, const char* what, const bson_error_t& error, bool uri_parse) {
    QoreStringNode* desc = mask.describe(what, error, uri_parse);
    std::string rv(desc->c_str());
    desc->deref();
    return rv;
}

bson_error_t makeError(const std::string& message, uint32_t domain = 1, uint32_t code = 2) {
    bson_error_t error;
    std::memset(&error, 0, sizeof(error));
    error.domain = domain;
    error.code = code;
    std::snprintf(error.message, sizeof(error.message), "%s", message.c_str());
    return error;
}

// URIs that the driver cannot parse, with the sentinel in a credential or in a value the error echoes
void parseErrors() {
    const char* uris[] = {
        "<S>://host/",
        "mongodb://host/?tls=<S>",
        "mongodb://host/?tlsInsecure=<S>",
        "mongodb://host/?sslClientCertificateKeyPassword=<S>&tlsCertificateKeyFilePassword=other",
        "mongodb://host/?tlsCertificateKeyFilePassword=other&sslClientCertificateKeyPassword=<S>",
        "mongodb://host/?sslclientcertificatekeypassword=<S>&tlscertificatekeyfilepassword=<S>x",
        "mongodb://host/?tlsCertificateKeyFilePassword=<S>%zz",
        "mongodb://host/?tlsCertificateKeyFilePassword=<S>%2",
        "mongodb://host/?authMechanismProperties=AWS_SESSION_TOKEN:<S>%zz",
        "mongodb://host/?authMechanism=MONGODB-AWS&authMechanismProperties=AWS_SESSION_TOKEN:<S>,<S>B:x",
        "mongodb://host/?authMechanism=MONGODB-AWS&authMechanismProperties=<S>",
        "mongodb://user:<S>@host/?authMechanism=MONGODB-X509",
        "mongodb://user:<S>@host:<S>/",
        "mongodb://user:<S>%zz@host/",
        "mongodb://user:<S>@/",
        "mongodb://user:<S>@host/?authMechanism=<S>",
        "mongodb://<S>:<S>@host/?authSource=",
        "mongodb+srv://user:<S>@host1,host2/",
        "mongodb://host/?tls=true&ssl=<S>",
        "mongodb://host/?w=<S>&tls=x",
        "mongodb://user:<S>@host/?tls=\"<S>",
        "mongodb://user:<S>@host/?tls='<S>",
    };
    unsigned failed = 0;
    for (const char* tmpl : uris) {
        std::string str = withSentinel(tmpl);
        Uri uri(str);
        if (uri.uri) {
            continue;
        }
        ++failed;
        QoreMongoErrorMask mask(str.c_str(), nullptr);
        std::string desc = describe(mask, "failed to parse MongoDB URI", uri.error, true);
        require(!containsNoCase(desc, sentinel), std::string("a parse error has the sentinel: ") + tmpl);
        char suffix[64];
        std::snprintf(suffix, sizeof(suffix), "(domain %u, code %u)", uri.error.domain, uri.error.code);
        require(desc.find(suffix) != std::string::npos, std::string("a parse error has no domain and code: ")
            + tmpl);
        require(desc.find("failed to parse MongoDB URI: ") == 0, std::string("a parse error has no prefix: ") + tmpl);
    }
    require(failed >= 18, "too few URIs failed to parse: " + std::to_string(failed));
}

// the masked parse errors keep what is not the URI's values: option names and the driver's own words
void parseErrorsKeepNames() {
    std::string str = withSentinel("mongodb://host/?tls=<S>");
    Uri uri(str);
    require(!uri.uri, "an invalid tls value is accepted");
    QoreMongoErrorMask mask(str.c_str(), nullptr);
    std::string desc = describe(mask, "parse", uri.error, true);
    require(desc.find("\"tls\"") != std::string::npos, "the option name is masked: " + desc);
    require(desc.find("Unsupported value") != std::string::npos, "the driver's text is masked: " + desc);

    str = withSentinel("mongodb://host/?sslClientCertificateKeyPassword=<S>&tlsCertificateKeyFilePassword=other");
    Uri uri2(str);
    require(!uri2.uri, "conflicting key passwords are accepted");
    QoreMongoErrorMask mask2(str.c_str(), nullptr);
    desc = describe(mask2, "parse", uri2.error, true);
    require(desc.find("sslclientcertificatekeypassword=" QORE_MONGO_MASK) != std::string::npos,
        "the deprecated option's name is masked: " + desc);
    require(desc.find("tlscertificatekeyfilepassword=" QORE_MONGO_MASK) != std::string::npos,
        "the canonical option's name or value is not masked: " + desc);

    str = withSentinel("<S>://host/");
    Uri uri3(str);
    require(!uri3.uri, "an invalid scheme is accepted");
    QoreMongoErrorMask mask3(str.c_str(), nullptr);
    desc = describe(mask3, "parse", uri3.error, true);
    require(desc.find("\"mongodb://\"") != std::string::npos, "the expected scheme is masked: " + desc);
}

// the credentials of a parsed URI are masked in any error text of the client, as given and percent-decoded and in
// any case; the other values of the URI are not
void runtimeErrors() {
    std::string pw = sentinel + "p";
    std::string key = sentinel + "k";
    std::string legacy_key = sentinel + "l";
    std::string token = sentinel + "t";
    std::string str = "mongodb://user:" + pw + "%40x@host/?appname=visible&tlsCertificateKeyFilePassword=" + key
        + "&authMechanism=MONGODB-AWS&authMechanismProperties=AWS_SESSION_TOKEN:" + token;
    Uri uri(str);
    require(uri.uri != nullptr, std::string("the URI does not parse: ") + uri.error.message);
    QoreMongoErrorMask mask(str.c_str(), uri.uri);

    std::string upper(pw);
    for (char& c : upper) {
        c = qore_toupper(static_cast<unsigned char>(c));
    }
    std::string text = "auth " + pw + "@x then " + pw + "%40x and " + upper + "@X, key " + key + " token " + token
        + " app visible";
    std::string desc = describe(mask, "ping failed", makeError(text, 7, 11), false);
    require(!containsNoCase(desc, sentinel), "a runtime error has the sentinel: " + desc);
    require(desc == "ping failed: auth *** then *** and ***, key *** token *** app visible (domain 7, code 11)",
        "unexpected runtime description: " + desc);

    // the deprecated name of the key password
    str = "mongodb://host/?sslClientCertificateKeyPassword=" + legacy_key;
    Uri uri2(str);
    require(uri2.uri != nullptr, std::string("the URI does not parse: ") + uri2.error.message);
    QoreMongoErrorMask mask2(str.c_str(), uri2.uri);
    desc = describe(mask2, "x", makeError("[" + legacy_key + "]"), false);
    require(desc == "x: [***] (domain 1, code 2)", "unexpected description: " + desc);

    // overlapping credentials are masked as one
    str = "mongodb://u:" + sentinel + "ab@host/?tlsCertificateKeyFilePassword=b" + sentinel;
    Uri uri3(str);
    require(uri3.uri != nullptr, std::string("the URI does not parse: ") + uri3.error.message);
    QoreMongoErrorMask mask3(str.c_str(), uri3.uri);
    desc = describe(mask3, "x", makeError("<b" + sentinel + "ab>"), false);
    require(desc == "x: <***> (domain 1, code 2)", "unexpected overlap description: " + desc);

    // an error text without credentials is unchanged
    desc = describe(mask3, "x", makeError("No suitable servers found"), false);
    require(desc == "x: No suitable servers found (domain 1, code 2)", "unexpected description: " + desc);

    // a text the length of the buffer
    std::string long_text(sizeof(bson_error_t::message) - 1, 'a');
    desc = describe(mask3, "x", makeError(long_text), false);
    require(desc == "x: " + long_text + " (domain 1, code 2)", "unexpected long description");
}

// the driver's log messages are masked with the credentials of every client that exists
void logMessages() {
    std::string a = sentinel + "a";
    std::string b = sentinel + "b";
    std::string message = "x " + a + " y " + b + " z";
    std::string str_a = "mongodb://u:" + a + "@host/";
    std::string str_b = "mongodb://host/?tlsCertificateKeyFilePassword=" + b;
    Uri uri_a(str_a), uri_b(str_b);
    require(uri_a.uri && uri_b.uri, "the URIs do not parse");
    qore_mongo_error_mask_t mask_a = std::make_shared<const QoreMongoErrorMask>(str_a.c_str(), uri_a.uri);
    qore_mongo_error_mask_t mask_b = std::make_shared<const QoreMongoErrorMask>(str_b.c_str(), uri_b.uri);
    qore_mongo_register_error_mask(mask_a);
    qore_mongo_register_error_mask(mask_b);
    std::string masked = qore_mongo_mask_log_message(message.c_str());
    require(masked == "x *** y *** z", "unexpected log message with two clients: " + masked);
    // a client that no longer exists masks nothing
    mask_a.reset();
    masked = qore_mongo_mask_log_message(message.c_str());
    require(masked == "x " + a + " y *** z", "unexpected log message after a client is gone: " + masked);
    // a registration removes the masks of the clients that no longer exist
    mask_b.reset();
    qore_mongo_error_mask_t mask_c = std::make_shared<const QoreMongoErrorMask>("mongodb://host/", nullptr);
    qore_mongo_register_error_mask(mask_c);
    masked = qore_mongo_mask_log_message(message.c_str());
    require(masked == message, "unexpected log message after the clients are gone: " + masked);
    masked = qore_mongo_mask_log_message(nullptr);
    require(masked.empty(), "a missing log message is not empty");
}

// with no mask, only the domain and code are given
void noMask() {
    QoreStringNode* desc = qore_mongo_error_desc(nullptr, "cursor error", makeError(sentinel, 3, 4));
    std::string str(desc->c_str());
    desc->deref();
    require(str == "cursor error (domain 3, code 4)", "unexpected description without a mask: " + str);
}

}

int main() {
    qore_init(QL_MIT, nullptr, false, QLO_DISABLE_SIGNAL_HANDLING);
    mongoc_init();
    int status = 0;
    try {
        parseErrors();
        parseErrorsKeepNames();
        runtimeErrors();
        noMask();
        logMessages();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL after %u checks: %s\n", checks, error.what());
        status = 1;
    }
    mongoc_cleanup();
    qore_cleanup();
    if (!status) {
        std::printf("PASS: %u error mask checks\n", checks);
    }
    return status;
}
