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
#include <utility>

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

// a value that occurs in no text of the driver: random letters and digits with a '~' at least every third character,
// so that each part of five or more characters has a '~', which no text of the driver has; a part of it found in a
// text is therefore a part of the value (see containsPart())
std::string makeSentinel() {
    static const char chars[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    std::random_device rd;
    std::mt19937_64 gen(rd());
    std::string rv = "Sn";
    for (int i = 0; i < 8; ++i) {
        rv += '~';
        rv += chars[gen() % (sizeof(chars) - 1)];
        rv += chars[gen() % (sizeof(chars) - 1)];
    }
    return rv;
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

// true if the text contains any part of the value of \a min or more characters, ignoring ASCII case
bool containsPart(const std::string& text, const std::string& value, size_t min = 5) {
    std::string t(text), v(value);
    for (char& c : t) {
        c = qore_tolower(static_cast<unsigned char>(c));
    }
    for (char& c : v) {
        c = qore_tolower(static_cast<unsigned char>(c));
    }
    for (size_t start = 0; start + min <= v.size(); ++start) {
        if (t.find(v.substr(start, min)) != std::string::npos) {
            return true;
        }
    }
    return false;
}

// true if the text ends with a start of the value (of at least one character), ignoring ASCII case
bool endsWithStart(const std::string& text, const std::string& value) {
    for (size_t len = std::min(value.size(), text.size()); len; --len) {
        size_t i = 0;
        while (i < len && qore_tolower(static_cast<unsigned char>(text[text.size() - len + i]))
                == qore_tolower(static_cast<unsigned char>(value[i]))) {
            ++i;
        }
        if (i == len) {
            return true;
        }
    }
    return false;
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
#if MONGOC_CHECK_VERSION(2, 5, 9) || (MONGOC_MAJOR_VERSION == 1 && MONGOC_CHECK_VERSION(1, 30, 16))
    // libmongoc 1.30.16 and 2.5.9 give only the canonical option's name, without the values of the options
    require(desc.find("canonical name 'tlscertificatekeyfilepassword'") != std::string::npos,
        "the canonical option's name is masked: " + desc);
#else
    require(desc.find("sslclientcertificatekeypassword=" QORE_MONGO_MASK) != std::string::npos,
        "the deprecated option's name is masked: " + desc);
    require(desc.find("tlscertificatekeyfilepassword=" QORE_MONGO_MASK) != std::string::npos,
        "the canonical option's name or value is not masked: " + desc);
#endif

    str = withSentinel("<S>://host/");
    Uri uri3(str);
    require(!uri3.uri, "an invalid scheme is accepted");
    QoreMongoErrorMask mask3(str.c_str(), nullptr);
    desc = describe(mask3, "parse", uri3.error, true);
#if MONGOC_CHECK_VERSION(2, 1, 0)
    require(desc.find("\"mongodb://\"") != std::string::npos, "the expected scheme is masked: " + desc);
#else
    // libmongoc before 2.1.0 quotes the expected scheme with single quotes
    require(desc.find("'mongodb://'") != std::string::npos, "the expected scheme is masked: " + desc);
#endif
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

    // a text the length of the buffer can have been cut: its end is masked, as long as the longest credential
    // rounded up to 64 characters (the credentials of mask3 are shorter)
    std::string long_text(sizeof(bson_error_t::message) - 1, 'a');
    desc = describe(mask3, "x", makeError(long_text), false);
    require(desc == "x: " + long_text.substr(0, long_text.size() - 64) + "*** (domain 1, code 2)",
        "unexpected long description: " + desc);
    // a shorter text is not cut
    long_text.pop_back();
    desc = describe(mask3, "x", makeError(long_text), false);
    require(desc == "x: " + long_text + " (domain 1, code 2)", "unexpected description of a text that is not cut");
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

// a credential that the driver's cut leaves partly at the end of a text of the longest length is masked: the text is
// swept across the cut, so that each start of the credential ends the text once (qoretechnologies/qore#8944)
void cutCredentials() {
    std::string key = sentinel + "k";
    std::string str = "mongodb://host/?tlsCertificateKeyFilePassword=" + key;
    Uri uri(str);
    require(uri.uri != nullptr, std::string("the URI does not parse: ") + uri.error.message);
    QoreMongoErrorMask mask(str.c_str(), uri.uri);
    const std::string prefix = "server says [";
    unsigned cut = 0;
    for (size_t n = QORE_MONGO_ERROR_TEXT_MAX - prefix.size() - key.size() - 2;
            n <= QORE_MONGO_ERROR_TEXT_MAX - prefix.size(); ++n) {
        // the error text as the driver gives it: cut to the length of its buffer
        bson_error_t error = makeError(prefix + std::string(n, 'e') + key + "]");
        std::string text(error.message);
        std::string desc = describe(mask, "ping failed", error, false);
        std::string label = "cut after " + std::to_string(n) + " characters";
        // the masked text: between the operation and the domain
        size_t end = desc.rfind(" (domain ");
        require(end != std::string::npos, label + ": no domain");
        std::string masked = desc.substr(sizeof("ping failed: ") - 1, end - (sizeof("ping failed: ") - 1));
        require(!endsWithStart(masked, key), label + ": the text ends with the start of the credential");
        require(!containsPart(masked, key), label + ": the text has a part of the credential");
        if (text.size() == QORE_MONGO_ERROR_TEXT_MAX) {
            ++cut;
            require(masked.size() >= 3 && masked.compare(masked.size() - 3, 3, QORE_MONGO_MASK) == 0,
                label + ": the end of a cut text is not replaced: " + withoutSentinel(masked));
        }
    }
    require(cut >= key.size() - 1, "too few texts were cut: " + std::to_string(cut));

    // the end of a cut text is masked whatever it is: a text that ends with the start of the credential gives the
    // same result as one that ends with other characters, so that a guess at the end of a text cannot be checked
    for (size_t k = 1; k < key.size(); ++k) {
        std::string pad(QORE_MONGO_ERROR_TEXT_MAX - k, 'e');
        std::string with_start = pad + key.substr(0, k);
        std::string with_other = pad + std::string(k, key[0] == 'z' ? 'y' : 'z');
        std::string label = "a cut text that ends with " + std::to_string(k) + " characters";
        std::string masked = mask.mask(with_start.c_str());
        require(masked == mask.mask(with_other.c_str()), label + " of the credential is masked differently: "
            + withoutSentinel(masked));
        require(!containsPart(masked, key), label + ": a part of the credential remains");
        // the guess is checked against the start with one more character
        std::string guess = pad.substr(1) + key.substr(0, k) + (key[k] == 'z' ? 'y' : 'z');
        require(mask.mask(guess.c_str()) == mask.mask((pad.substr(1) + key.substr(0, k + 1)).c_str()),
            label + ": a right and a wrong guess are masked differently");
    }

    // a text that was shortened and marked with "...", which the structured log does at any length (its
    // MONGODB_LOG_MAX_DOCUMENT_LENGTH): the end before the "..." is masked
    for (size_t k = 1; k < key.size(); ++k) {
        std::string label = "a shortened text that ends with " + std::to_string(k) + " characters of the credential";
        for (size_t pad : {size_t(0), size_t(40), size_t(200), size_t(QORE_MONGO_ERROR_TEXT_MAX)}) {
            std::string log = "{ \"note\" : \"" + std::string(pad, '#') + key.substr(0, k) + "...";
            std::string masked = mask.mask(log.c_str());
            // a text of the length of a cut text has its end masked with the "..."
            bool cut_end = log.size() >= QORE_MONGO_ERROR_TEXT_MAX;
            require(cut_end
                    ? masked.size() >= 3 && masked.compare(masked.size() - 3, 3, QORE_MONGO_MASK) == 0
                    : masked.size() >= 6 && masked.compare(masked.size() - 6, 6, QORE_MONGO_MASK "...") == 0,
                label + " after " + std::to_string(pad) + ": the end is not replaced: " + withoutSentinel(masked));
            require(!containsPart(masked, key), label + ": a part of the credential remains");
        }
    }
    std::string masked;

    // a shorter text can have no cut credential: its end is not masked
    std::string short_text = "x " + key.substr(0, 4);
    masked = mask.mask(short_text.c_str());
    require(masked == short_text, "the end of a short text is masked: " + withoutSentinel(masked));

    // a client without credentials masks no end of a cut text
    std::string plain_str = "mongodb://user@host/?appname=x";
    Uri plain_uri(plain_str);
    require(plain_uri.uri != nullptr, std::string("the URI does not parse: ") + plain_uri.error.message);
    QoreMongoErrorMask plain_mask(plain_str.c_str(), plain_uri.uri);
    std::string long_text(QORE_MONGO_ERROR_TEXT_MAX, 'e');
    require(plain_mask.mask(long_text.c_str()) == long_text, "a cut text is masked without credentials");
    require(plain_mask.mask("a b...") == std::string("a b..."), "a shortened text is masked without credentials");
}

// the masks of all clients are applied to a log message at once: a credential that contains another client's is
// masked whole (qoretechnologies/qore#8944)
void nestedCredentials() {
    std::string a = sentinel + "a";
    std::string b = "pre" + a + "post~x9~";
    std::string str_a = "mongodb://u:" + a + "@host/";
    std::string str_b = "mongodb://host/?tlsCertificateKeyFilePassword=" + b;
    Uri uri_a(str_a), uri_b(str_b);
    require(uri_a.uri && uri_b.uri, "the URIs do not parse");
    qore_mongo_error_mask_t mask_a = std::make_shared<const QoreMongoErrorMask>(str_a.c_str(), uri_a.uri);
    qore_mongo_error_mask_t mask_b = std::make_shared<const QoreMongoErrorMask>(str_b.c_str(), uri_b.uri);
    qore_mongo_register_error_mask(mask_a);
    qore_mongo_register_error_mask(mask_b);
    std::string message = "Couldn't send \"endSessions\": server says [" + b + "]";
    std::string masked = qore_mongo_mask_log_message(message.c_str());
    require(masked == "Couldn't send \"endSessions\": server says [***]",
        "a nested credential is not masked whole: " + withoutSentinel(masked));
    require(!containsPart(masked, b), "the log message has a part of the outer credential");
}

// a credential is masked also as escaped in a JSON string, as the driver's structured log gives commands and replies
void jsonEscapedCredentials() {
    std::string key = sentinel + "q";
    // the password has a quote and a backslash: %22 and %5C
    std::string str = "mongodb://host/?tlsCertificateKeyFilePassword=" + key + "%22%5Cz";
    Uri uri(str);
    require(uri.uri != nullptr, std::string("the URI does not parse: ") + uri.error.message);
    QoreMongoErrorMask mask(str.c_str(), uri.uri);
    std::string text = "{\"errmsg\": \"[" + key + "\\\"\\\\z]\"}";
    std::string masked = mask.mask(text.c_str());
    require(masked == "{\"errmsg\": \"[***]\"}", "the JSON-escaped credential is not masked: "
        + withoutSentinel(masked));
}

// the values of the authMechanismProperties properties that are never secrets are not masked; the others are, in the
// mask of the parsed URI and in that of the URI as given
void mechanismProperties() {
    // public properties: the driver accepts them for GSSAPI
    std::string str = "mongodb://u@host/?authMechanism=GSSAPI&authMechanismProperties=SERVICE_NAME:visiblesvc,"
        "CANONICALIZE_HOST_NAME:true,SERVICE_REALM:visiblerealm";
    Uri uri(str);
    require(uri.uri != nullptr, std::string("the GSSAPI URI does not parse: ") + uri.error.message);
    std::string text = "service visiblesvc canonicalize true realm visiblerealm";
    for (const mongoc_uri_t* parsed : {static_cast<const mongoc_uri_t*>(uri.uri),
            static_cast<const mongoc_uri_t*>(nullptr)}) {
        QoreMongoErrorMask mask(str.c_str(), parsed);
        std::string masked = mask.mask(text.c_str());
        require(masked == text, std::string("a public mechanism property is masked (")
            + (parsed ? "parsed" : "as given") + "): " + masked);
    }

    // a secret property: the session token of MONGODB-AWS, and a property that the module does not know
    std::string token = sentinel + "t";
    std::string other = sentinel + "o";
    str = "mongodb://host/?authMechanism=MONGODB-AWS&authMechanismProperties=AWS_SESSION_TOKEN:" + token;
    Uri aws(str);
    require(aws.uri != nullptr, std::string("the MONGODB-AWS URI does not parse: ") + aws.error.message);
    text = "token " + token;
    for (const mongoc_uri_t* parsed : {static_cast<const mongoc_uri_t*>(aws.uri),
            static_cast<const mongoc_uri_t*>(nullptr)}) {
        QoreMongoErrorMask mask(str.c_str(), parsed);
        std::string masked = mask.mask(text.c_str());
        require(masked == "token ***", std::string("the session token is not masked (")
            + (parsed ? "parsed" : "as given") + "): " + withoutSentinel(masked));
    }
    str = "mongodb://u@host/?authMechanismProperties=UNKNOWN_PROP:" + other;
    QoreMongoErrorMask mask(str.c_str(), nullptr);
    std::string masked = mask.mask(("other " + other).c_str());
    require(masked == "other ***", "an unknown property is not masked: " + withoutSentinel(masked));
}

// the URI that MongoClient::getUri() gives: the credentials are replaced by its structure, everything else is kept
void maskedUris() {
    const std::pair<std::string, std::string> cases[] = {
        {"mongodb://host", "mongodb://host"},
        {"mongodb://user:pw@host:27017/db?authSource=admin", "mongodb://user:***@host:27017/db?authSource=admin"},
        // a short password that occurs elsewhere in the URI: only the password is replaced
        {"mongodb://host:host@host/host?appName=host", "mongodb://host:***@host/host?appName=host"},
        {"mongodb://user@host:27017/", "mongodb://user@host:27017/"},
        {"mongodb://user:@host/", "mongodb://user:@host/"},
        // the user information ends at the first '@', as the driver reads it (password "p", host "w@host"); a '?' in a
        // password that is not percent-encoded is part of it; an '@' in the database is not; the driver rejects a '/'
        // that is not percent-encoded in a password, which is masked all the same
        {"mongodb://user:p@w@host/", "mongodb://user:***@w@host/"},
        {"mongodb://u:pa?ss@host/", "mongodb://u:***@host/"},
        {"mongodb://u:p?w@host?tls=false", "mongodb://u:***@host?tls=false"},
        {"mongodb://u:p/w@host/", "mongodb://u:***@host/"},
        {"mongodb://u:pw@host/db@x", "mongodb://u:***@host/db@x"},
        // IPv6 hosts: their ':' is not a password separator
        {"mongodb://[::1]:27017/", "mongodb://[::1]:27017/"},
        {"mongodb://u@[::1]:27017/", "mongodb://u@[::1]:27017/"},
        {"mongodb://u:pw@[::1]:27017/", "mongodb://u:***@[::1]:27017/"},
        {"mongodb://user:p%40w@h1,h2:27018/?replicaSet=rs", "mongodb://user:***@h1,h2:27018/?replicaSet=rs"},
        {"mongodb+srv://u:pw@cluster.example.com/", "mongodb+srv://u:***@cluster.example.com/"},
        {"mongodb://host/?tls=true&tlsCertificateKeyFilePassword=kp&appName=a",
            "mongodb://host/?tls=true&tlsCertificateKeyFilePassword=***&appName=a"},
        // names in any case and percent-encoded; the driver separates options with '&' only: a ';' is part of a value
        {"mongodb://host/?TLSCERTIFICATEKEYFILEPASSWORD=kp&sslClientCertificateKeyPassword=kp2",
            "mongodb://host/?TLSCERTIFICATEKEYFILEPASSWORD=***&sslClientCertificateKeyPassword=***"},
        {"mongodb://host/?tlsCertificateKeyFilePassword=abc;defgh&appName=a",
            "mongodb://host/?tlsCertificateKeyFilePassword=***&appName=a"},
        {"mongodb://host/?authMechanismProperties=AWS_SESSION_TOKEN:abc;defghi",
            "mongodb://host/?authMechanismProperties=AWS_SESSION_TOKEN:***"},
        {"mongodb://host/?tlsCertificateKeyFilePassword=a=b", "mongodb://host/?tlsCertificateKeyFilePassword=***"},
        {"mongodb://host/?tlsCertificateKeyFile%50assword=kp", "mongodb://host/?tlsCertificateKeyFile%50assword=***"},
        {"mongodb://host/?tlsCertificateKeyFilePassword=", "mongodb://host/?tlsCertificateKeyFilePassword="},
        {"mongodb://host/?tlsCertificateKeyFilePassword", "mongodb://host/?tlsCertificateKeyFilePassword"},
        // authMechanismProperties: public properties are kept, all others are replaced, also one without a ':'
        {"mongodb://u@host/?authMechanism=GSSAPI&authMechanismProperties=SERVICE_NAME:svc,"
            "CANONICALIZE_HOST_NAME:true,SERVICE_REALM:realm",
            "mongodb://u@host/?authMechanism=GSSAPI&authMechanismProperties=SERVICE_NAME:svc,"
            "CANONICALIZE_HOST_NAME:true,SERVICE_REALM:realm"},
        {"mongodb://host/?authMechanism=MONGODB-AWS&authMechanismProperties=AWS_SESSION_TOKEN:tok,service_name:s",
            "mongodb://host/?authMechanism=MONGODB-AWS&authMechanismProperties=AWS_SESSION_TOKEN:***,service_name:s"},
        {"mongodb://host/?authMechanismProperties=secret,ENVIRONMENT:azure,X:",
            "mongodb://host/?authMechanismProperties=***,ENVIRONMENT:azure,***"},
        // a property that the driver does not know is replaced with its name: a driver before 2.0.0 reads a token
        // with a ',' as two properties, the second named with a part of the token
        {"mongodb://host/?authMechanism=MONGODB-AWS&authMechanismProperties=AWS_SESSION_TOKEN:to~k1,en~k2:x",
            "mongodb://host/?authMechanism=MONGODB-AWS&authMechanismProperties=AWS_SESSION_TOKEN:***,***"},
        {"mongodb://host/?authMechanismProperties=SERVICE%5FNAME:svc,TOKEN%3Avalue",
            "mongodb://host/?authMechanismProperties=SERVICE%5FNAME:svc,***"},
        // the driver separates the properties after decoding them: an encoded ',' in a public value can start a
        // secret property
        {"mongodb://host/?authMechanismProperties=SERVICE_NAME:x%2CAWS_SESSION_TOKEN:secret",
            "mongodb://host/?authMechanismProperties=SERVICE_NAME:***"},
        // an encoded ':' or ',' in a name: the driver reads the value or another property in it
        {"mongodb://u:pw@h/?authMechanism=MONGODB-AWS&authMechanismProperties=AWS_SESSION_TOKEN%3Asecret:x",
            "mongodb://u:***@h/?authMechanism=MONGODB-AWS&authMechanismProperties=***"},
        {"mongodb://h/?authMechanismProperties=FOO:a,SERVICE_REALM%2CAWS_SESSION_TOKEN%3Atok:z",
            "mongodb://h/?authMechanismProperties=***,***"},
        // an empty query
        {"mongodb://user:pw@host/?", "mongodb://user:***@host/?"},
        // a text without a scheme is replaced whole
        {"user:pw@host", "***"},
        {"", ""},
    };
    for (const auto& c : cases) {
        std::string masked = QoreMongoErrorMask::maskUri(c.first);
        require(masked == c.second, "maskUri(\"" + c.first + "\") gives \"" + masked + "\", expected \"" + c.second
            + "\"");
    }
}

// the mask of a URI that is not parsed yet (for the driver's warnings while it parses it) has the credentials as the
// driver reads them: a password up to the first '@' and a credential option's value up to the next '&'
void unparsedCredentials() {
    const std::pair<std::string, std::string> cases[] = {
        {"mongodb://u:pa?ss~x@host/", "pa?ss~x"},
        {"mongodb://u:p/w~xy@host/", "p/w~xy"},
        {"mongodb://host/?tlsCertificateKeyFilePassword=abc;defgh&appName=a", "abc;defgh"},
        {"mongodb://host/?authMechanismProperties=AWS_SESSION_TOKEN:tok;tail", "tok;tail"},
        // the name of a property that the driver does not know: a part of a token with a ','
        {"mongodb://host/?authMechanismProperties=AWS_SESSION_TOKEN:to~k1,en~k2:va~l3", "en~k2"},
        // the options start after the user information, which can have a '?'
        {"mongodb://u:p?w@h/?tlsCertificateKeyFilePassword=s2~xyz", "s2~xyz"},
    };
    for (const auto& c : cases) {
        QoreMongoErrorMask mask(c.first.c_str(), nullptr);
        std::string masked = mask.mask(("text [" + c.second + "] end").c_str());
        require(masked == "text [***] end", "the unparsed mask of \"" + c.first + "\" gives \"" + masked + "\"");
    }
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
        cutCredentials();
        nestedCredentials();
        jsonEscapedCredentials();
        mechanismProperties();
        maskedUris();
        unparsedCredentials();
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
