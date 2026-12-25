/* Copyright (C) 2026 Qore Technologies, s.r.o.
 * SPDX-License-Identifier: MIT
 */
// The driver's error texts are masked with the values of the client's URI before the module passes them on
// (issue #8944): the credentials everywhere, and for an error of the parsing of the URI its other values too
#include "QoreMongoErrorMask.h"

#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <strings.h>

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
    require(!containsNoCase(desc, sentinel), "the invalid tls description has the sentinel: " + desc);
    // libmongoc 1.30.17+ omits the option name ("Unsupported value for URI option"); older releases include "\"tls\""
    if (std::string(uri.error.message).find("\"tls\"") != std::string::npos) {
        require(desc.find("\"tls\"") != std::string::npos, "the option name is masked: " + desc);
    }
    require(desc.find("Unsupported value") != std::string::npos, "the driver's text is masked: " + desc);

    // Always verify option-name preservation and value redaction on a synthetic driver error containing "\"tls\""
    // even when the installed libmongoc omits the option name from its own parse error.
    bson_error_t synth_err = {};
    synth_err.domain = uri.error.domain;
    synth_err.code = uri.error.code;
    std::string synth_msg = std::string("Unsupported value for \"tls\": ") + sentinel;
    std::snprintf(synth_err.message, sizeof(synth_err.message), "%s", synth_msg.c_str());
    std::string synth_desc = describe(mask, "parse", synth_err, true);
    require(!containsNoCase(synth_desc, sentinel), "synthetic tls error has the sentinel: " + synth_desc);
    require(synth_desc.find("\"tls\"") != std::string::npos, "synthetic tls option name is masked: " + synth_desc);
    require(synth_desc.find("Unsupported value") != std::string::npos,
        "synthetic tls driver text is masked: " + synth_desc);

    str = withSentinel("mongodb://host/?sslClientCertificateKeyPassword=<S>&tlsCertificateKeyFilePassword=other");
    Uri uri2(str);
    require(!uri2.uri, "conflicting key passwords are accepted");
    QoreMongoErrorMask mask2(str.c_str(), nullptr);
    desc = describe(mask2, "parse", uri2.error, true);
    // libmongoc 1.30.16 and 2.5.9 give only the canonical option's name, without the values of the options (their
    // NEWS: "Redact URI values in errors and logs"; 1.30.15 and 2.5.8 give both options with their values); either
    // text is accepted, not chosen by the version, as a patch release of another series can have either
    require(!containsNoCase(desc, sentinel), "the conflict's description has the sentinel: " + desc);
    if (desc.find("canonical name 'tlscertificatekeyfilepassword'") == std::string::npos) {
        require(desc.find("sslclientcertificatekeypassword=" QORE_MONGO_MASK) != std::string::npos,
            "the deprecated option's name is masked: " + desc);
        require(desc.find("tlscertificatekeyfilepassword=" QORE_MONGO_MASK) != std::string::npos,
            "the canonical option's name or value is not masked: " + desc);
    }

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
// getUri(): the URI as the driver read it, with its credentials replaced (QoreMongoErrorMask::maskUri() parses it and
// gives what maskParsedUri() makes of it); each row: the URI, the credential texts that must not be given, and texts
// that must be (compared in lower case, as the driver keeps option names in lower case)
struct MaskedUriCase {
    const char* uri;
    std::vector<std::string> secrets;
    std::vector<std::string> kept;
};

bool containsCi(const std::string& text, const std::string& part) {
    return containsNoCase(text, part);
}

void maskedUris() {
    const MaskedUriCase cases[] = {
        {"mongodb://host", {}, {"mongodb://host"}},
        {"mongodb://user:pw~x1@host:27017/db?authSource=admin", {"pw~x1"},
            {"mongodb://user:***@host:27017/db", "authsource=admin"}},
        // a short password that occurs elsewhere in the URI: only the password is replaced
        {"mongodb://host:host@host/host?appName=host", {}, {"mongodb://host:***@host", "/host", "appname=host"}},
        {"mongodb://user@host:27017/", {}, {"mongodb://user@host:27017/"}},
        {"mongodb://u:pa~ss9@[::1]:27017/", {"pa~ss9"}, {"mongodb://u:***@[::1]:27017/"}},
        {"mongodb://user:p%40w~q7@h1,h2:27018/?replicaSet=rs", {"w~q7", "p@w"}, {"user:***@", "replicaset=rs"}},
        {"mongodb://host/?tls=true&tlsCertificateKeyFilePassword=kp~zz1&appName=a", {"kp~zz1"},
            {"tlscertificatekeyfilepassword=***", "appname=a"}},
        {"mongodb://host/?TLSCERTIFICATEKEYFILEPASSWORD=kp~zz2", {"kp~zz2"}, {"=***"}},
        {"mongodb://host/?sslClientCertificateKeyPassword=kp~zz3", {"kp~zz3"}, {"=***"}},
        // a ';', which a driver before 2.0.0 does not read as a separator of options: the URI is given as its scheme
        // only, as a value can hold the options after it
        {"mongodb://host/?tlsCertificateKeyFilePassword=abc;defgh&appName=a", {"abc;defgh", "defgh"},
            {"mongodb://***"}},
        {"mongodb://h/?appName=x;tlsCertificateKeyFilePassword=se~ka", {"se~ka"}, {"mongodb://***"}},
        {"mongodb://h/?authSource=a;authMechanismProperties=AWS_SESSION_TOKEN:se~kb", {"se~kb"}, {"mongodb://***"}},
        {"mongodb://h/?replicaSet=r;tlsCertificateKeyFilePassword=se~kc", {"se~kc"}, {"mongodb://***"}},
        {"mongodb://h/?tlsCAFile=f;tlsCertificateKeyFilePassword=se~kd", {"se~kd"}, {"mongodb://***"}},
        {"mongodb://h/?gssapiServiceName=s;tlsCertificateKeyFilePassword=se~ke", {"se~ke"}, {"mongodb://***"}},
        // a value with a ';' in the driver's parse (here percent-encoded) is not given either
        {"mongodb://h/?appName=x%3Bse~kf", {"se~kf"}, {"mongodb://***"}},
        // a '\' in a host, the database or a value in the driver's parse (here percent-encoded), and a user name with
        // a ':' (here percent-encoded): the URI is given as its scheme only, or the user name replaced
        {"mongodb://h/?appName=a%5Cbq~w", {"bq~w"}, {"mongodb://***"}},
        {"mongodb://h/d%5Cdq~v", {"dq~v"}, {"mongodb://***"}},
        {"mongodb://us%3Axq~z@h/", {"xq~z"}, {"mongodb://***@h"}},
        {"mongodb://u@host/?authMechanism=GSSAPI&authMechanismProperties=SERVICE_NAME:svc,"
            "CANONICALIZE_HOST_NAME:true,SERVICE_REALM:realm", {},
            {"authmechanism=GSSAPI", "SERVICE_NAME:svc", "SERVICE_REALM:realm"}},
        {"mongodb://host/?authMechanism=MONGODB-AWS&authMechanismProperties=AWS_SESSION_TOKEN:to~k0", {"to~k0"},
            {"AWS_SESSION_TOKEN:***"}},
        // a property that the driver does not know is replaced whole: a token with a ',' is two properties for a
        // driver before 2.0.0, and for any driver without authMechanism
        {"mongodb://host/?authMechanismProperties=AWS_SESSION_TOKEN:to~k1,en~k2:x", {"to~k1", "en~k2"}, {}},
        // what a driver reads as a value with a ':' or a '&', or after a '\', is all a credential
        {"mongodb://h/?authMechanismProperties=AWS_SESSION_TOKEN:a~1:b~2,SERVICE_NAME:xy~3", {"a~1", "b~2"}, {}},
        {"mongodb://h/?authMechanismProperties=AWS_SESSION_TOKEN:to~k3%26x,SERVICE_NAME:y", {"to~k3"}, {}},
        {"mongodb://h/?authMechanismProperties=AWS_SESSION_TOKEN:to~k4\\,SERVICE_NAME:y", {"to~k4"}, {}},
        {"mongodb://h/?authMechanismProperties=AWS_SESSION_TOKEN%3Ato~k5:x,SERVICE_NAME:y", {"to~k5"}, {}},
        {"mongodb://h/?gssapiServiceName=svc,AWS_SESSION_TOKEN:to~k6", {"to~k6"}, {"SERVICE_NAME:svc"}},
        // an option value with '@' and no user information: the driver may have ended a user information there, so
        // the URI is given as its scheme only
        {"mongodb://h/?appName=a@b&authMechanismProperties=AWS_SESSION_TOKEN:to~k7", {"to~k7", "appname"},
            {"mongodb://***"}},
        {"mongodb://h/db?tlsCertificateKeyFilePassword=pw~k8&appName=a@b", {"pw~k8", "appname"}, {"mongodb://***"}},
        {"mongodb://h/?authMechanismProperties=AWS_SESSION_TOKEN:to~k9&appName=a@b", {"to~k9", "appname"},
            {"mongodb://***"}},
        // a '\' escapes the '&' and the '@' after it for a 1.x driver: what follows is then a part of the value that
        // it reads (a 2.x driver ends the value there); the parts that the driver reads as credentials are checked
        // below whatever the driver
        {"mongodb://h/?authMechanismProperties=AWS_SESSION_TOKEN:to~ka\\&appName=ta~il", {"to~ka"}, {}},
        {"mongodb://h/?tlsCertificateKeyFilePassword=pw~kb\\&appName=ta~ib", {"pw~kb"}, {}},
        {"mongodb://u:pw~kc\\@re~st@h/", {"pw~kc"}, {}},
        // a part without ':' and a public property after it: one property of a name that a 1.x driver does not
        // know
        {"mongodb://h/?authMechanismProperties=AWS_SESSION_TOKEN:to~kd,Zb~1,SERVICE_NAME:xs~2", {"to~kd", "Zb~1"},
            {}},
        // a 2.x driver ends the user information at its first '@' (a 1.x driver at the first '@' before the first
        // '/'): the rest of a password with an '@' that is not percent-encoded (or after an escaped '@' that a 2.x
        // driver does not read as one) is read as hosts, the database or options, wherever its ',', '/' or '?' put
        // it: a URI with more than one '@' is given as its scheme only
        {"mongodb://user:p@ss~ab12@host/", {"ss~ab12"}, {"mongodb://***"}},
        {"mongodb://u:pw\\@ta~il@h/", {"ta~il"}, {"mongodb://***"}},
        {"mongodb://u:p@ab~cd,ef@h/", {"ab~cd", "ef"}, {"mongodb://***"}},
        {"mongodb://u:p@ab~cd,h2,ef@h/", {"ab~cd", "h2"}, {"mongodb://***"}},
        {"mongodb://u:p@ss~1/x~y@h", {"ss~1", "x~y"}, {"mongodb://***"}},
        {"mongodb://u:p@h/?appName=x~y@real/", {"x~y"}, {"mongodb://***"}},
        // a 1.x driver ends the user information at the first '@' before the first '/', and reads none if there is
        // none: a password with a '/' (or a '?' or a ',') is read as hosts, the database and options, its '@' in an
        // ignored or a credential option; a URI with a '/', '?' or ',' before its '@', or with an '@' and no user
        // information in the driver's parse, is given as its scheme only
        {"mongodb://u:123/se~ka?zzunknown=x@h", {"se~ka"}, {"mongodb://***"}},
        {"mongodb://u:123/se~ka?tlsCertificateKeyFilePassword=x@h", {"se~ka"}, {"mongodb://***"}},
        {"mongodb://u:1,se~kb/se~kc?zz=@h", {"se~kb", "se~kc"}, {"mongodb://***"}},
        {"mongodb://u:27017,se~kb:27018/se~kc?appName=se~kd&zz=y@h/", {"se~kb", "se~kc", "se~kd"},
            {"mongodb://***"}},
        // the two rules on their own: a '?' before the '@', which every driver reads as a part of the password, and an
        // '@' with an empty user information
        {"mongodb://u:pw~qa?x@h/", {"pw~qa"}, {"mongodb://***"}},
        {"mongodb://@h/", {}, {"mongodb://***"}},
        // a public value with a ':', ',', '&' or '\' can hold what a 1.x driver reads after it: it is replaced
        {"mongodb://h/?authMechanismProperties=SERVICE_NAME:a:b,AWS_SESSION_TOKEN:to~kz", {"to~kz"}, {}},
        {"mongodb://h/?gssapiServiceName=a:b,AWS_SESSION_TOKEN:to~ky", {"to~ky"}, {}},
        {"mongodb://h/?authMechanismProperties=SERVICE_NAME:a%26b,AWS_SESSION_TOKEN:to~kx", {"to~kx"}, {}},
        {"mongodb://h/?authMechanismProperties=SERVICE_NAME:a\\,AWS_SESSION_TOKEN:to~kw", {"to~kw"}, {}},
        // a user name with an escaped ':' (1.x) can hold the password
        {"mongodb://u\\:se~cr@h/", {"se~cr"}, {}},
        // a text that the driver cannot parse is given as its scheme only
        {"mongodb://user:pw~ke@host:notaport/", {"pw~ke", "notaport", "user"}, {"mongodb://***"}},
        {"user:pw~kf@host", {"pw~kf"}, {"***"}},
    };
    for (const MaskedUriCase& c : cases) {
        std::string masked = QoreMongoErrorMask::maskUri(c.uri);
        for (const std::string& secret : c.secrets) {
            require(!containsCi(masked, secret), std::string("maskUri(\"") + c.uri + "\") gives a credential: \""
                + masked + "\"");
        }
        // a URI that this driver does not parse (ex: libmongoc 2.x refuses an '@' in an option value without user
        // information) is given as its scheme only
        Uri uri(c.uri);
        if (!uri.uri) {
            require(masked == "mongodb://***" || masked == "mongodb+srv://***" || masked == "***",
                std::string("maskUri(\"") + c.uri + "\"), which the driver does not parse, gives \"" + masked + "\"");
            continue;
        }
        for (const std::string& kept : c.kept) {
            require(containsCi(masked, kept), std::string("maskUri(\"") + c.uri + "\") gives \"" + masked
                + "\", without \"" + kept + "\"");
        }
    }
    require(QoreMongoErrorMask::maskUri("").empty(), "the mask of an empty URI is not empty");
}

// the driver's log messages as the module gives them: its log handler gives each message masked with
// qore_mongo_mask_log_message(), which this handler calls in the same way (at every level, also the debug ones that
// the module gives with QORE_MONGODB_VERBOSE)
std::vector<std::string> captured_logs;

void captureLog(mongoc_log_level_t, const char*, const char* message, void*) {
    captured_logs.push_back(qore_mongo_mask_log_message(message));
}

// frees a parsed URI
struct ParsedUriDeleter {
    void operator()(mongoc_uri_t* uri) const {
        mongoc_uri_destroy(uri);
    }
};

// the texts that a client gives for a URI, parsed as MongoClient's constructor parses it
// (QoreMongoErrorMask::parseClientUri()): the description of the exception of a refused URI or of a parse error,
// the driver's log messages while it parses the URI, and getUri(); accepted is set if the URI is accepted
std::vector<std::string> clientTexts(const std::string& str, bool& accepted) {
    captured_logs.clear();
    std::vector<std::string> texts;
    ExceptionSink xsink;
    qore_mongo_error_mask_t mask;
    std::unique_ptr<mongoc_uri_t, ParsedUriDeleter> uri(QoreMongoErrorMask::parseClientUri(str.c_str(), {}, mask,
        &xsink));
    accepted = uri != nullptr;
    if (!accepted) {
        require(static_cast<bool>(xsink), "a URI is neither accepted nor refused: " + str);
        QoreStringDataHelper desc(xsink.getExceptionDesc());
        texts.push_back(desc ? std::string(desc.c_str(), desc.size()) : std::string());
        xsink.clear();
    } else {
        require(!xsink && mask, "an accepted URI has an exception or no mask: " + str);
        texts.push_back(QoreMongoErrorMask::maskParsedUri(uri.get()));
    }
    texts.insert(texts.end(), captured_logs.begin(), captured_logs.end());
    captured_logs.clear();
    return texts;
}

// an option that the module does not know is not given by getUri(), name or value: a later driver's credential
// option would otherwise be given; the drivers of today keep no such option, so one is added to a parsed URI's
// options, as a later driver would keep it
void unknownOptions() {
    require(QoreMongoErrorMask::isKnownOption("appName") && QoreMongoErrorMask::isKnownOption("TLSCAFILE"),
        "a known option is not known");
    require(!QoreMongoErrorMask::isKnownOption("zzFuturePassword"), "an unknown option is known");
    Uri uri("mongodb://h/?appName=a&replicaSet=rs");
    require(uri.uri != nullptr, "the URI does not parse");
    bson_t* opts = const_cast<bson_t*>(mongoc_uri_get_options(uri.uri));
    require(BSON_APPEND_UTF8(opts, "zzfuturepassword", "va~lq2"), "the option cannot be added");
    std::string masked = QoreMongoErrorMask::maskParsedUri(uri.uri);
    require(!containsNoCase(masked, "va~lq2") && !containsNoCase(masked, "zzfuturepassword"),
        "getUri() gives an unknown option: " + masked);
    require(masked.find("appname=a") != std::string::npos && masked.find("replicaset=rs") != std::string::npos,
        "getUri() does not give the known options: " + masked);

    // the name and the value of an option that the driver does not know are credentials in the error and log masks,
    // in a URI that the driver parses and in one that it does not
    for (const char* str : {"mongodb://h/?zzopt=va~lue9&appName=a", "mongodb://h/?zzopt=va~lue9&tls=notabool"}) {
        Uri parsed(str);
        QoreMongoErrorMask mask(str, parsed.uri);
        for (const char* part : {"va~lue9", "VA~LUE9", "zzopt"}) {
            std::string text = mask.mask((std::string("x ") + part + " y").c_str());
            require(text == "x *** y", std::string("the mask of \"") + str + "\" gives \"" + text + "\"");
        }
    }
}

// a password with a '/' and then a '?', '&' or '=' before the only '@': a 1.x driver reads no user information, and
// the parts of the password as the database, option names and option values, which it gives in its errors and
// warnings; such an ambiguous URI is refused before the driver parses it, with a fixed text, and the driver logs
// nothing about it
void ambiguousClientTexts() {
    const char* uris[] = {
        "mongodb://u:1/x?ab~c1@127.0.0.1",
        "mongodb://u:1/x?zz=1&ab~c1@h",
        "mongodb://u:1/x?ab~c1=1@127.0.0.1",
        "mongodb://u:1/x?compressors=ab~c1@127.0.0.1",
        "mongodb://u:1/x?readPreferenceTags=ab~c1@127.0.0.1",
        "mongodb://u:1/x?appName=ab~c1&zz=y@127.0.0.1/",
        "mongodb://u:1/x?w=ab~c1@127.0.0.1",
        "mongodb://u:1/x?tls=ab~c1@127.0.0.1",
        "mongodb://u:1234/?tlsCAFile=/etc/ab~c1@127.0.0.1",
        "mongodb://127.0.0.1:1/?appName=a;ab~c1",
    };
    for (const char* str : uris) {
        require(QoreMongoErrorMask::isAmbiguousText(str), std::string("not ambiguous: ") + str);
        bool accepted;
        std::vector<std::string> texts = clientTexts(str, accepted);
        require(!accepted, std::string("an ambiguous URI is accepted: ") + str);
        require(texts.size() == 1 && texts[0] == QORE_MONGO_REFUSED_URI, std::string("the refusal of \"") + str
            + "\" is not the fixed text alone: " + texts[0]);
    }
    // a mask of an ambiguous URI (which no client has) gives no text of the driver in an error
    Uri uri("mongodb://u:1/x?appName=ab~c1&zz=y@127.0.0.1/");
    QoreMongoErrorMask mask("mongodb://u:1/x?appName=ab~c1&zz=y@127.0.0.1/", uri.uri);
    require(mask.isAmbiguous(), "the mask of an ambiguous URI is not ambiguous");
    std::string desc = describe(mask, "ping failed", makeError("server error with ab~c1", 3, 4), false);
    require(desc == "ping failed: " QORE_MONGO_AMBIGUOUS_URI " (domain 3, code 4)",
        "a later error of an ambiguous client: " + desc);
    // the rules
    const std::pair<const char*, bool> rules[] = {
        {"mongodb://u:p@h/", false}, {"mongodb://h/?appName=a", false}, {"mongodb://u:p@a@h/", true},
        {"mongodb://u:p/x@h/", true}, {"mongodb://u:p?x@h/", true}, {"mongodb://u:p,x@h/", true},
        {"mongodb://h/?appName=a;b", true}, {"mongodb://u:p;x@h/", true}, {"mongodb://u:p&x=y@h/", false},
        {"mongodb://h/?appName=a@b", true}, {"mongodb://h1,h2/?appName=a", false},
    };
    for (const auto& r : rules) {
        require(QoreMongoErrorMask::isAmbiguousText(r.first) == r.second, std::string("ambiguity of ") + r.first);
    }
}

// the driver's log messages about one client (in a QoreMongoLogScope of its mask, as the module calls the driver for
// it) are masked with that client's credentials only: another client's password cannot change them; a message
// outside a scope is masked with the credentials of every client, and its client's mask masks its structured log
// entries (QoreMongoErrorMask::maskLog())
void clientLogScopes() {
    std::string tenant_str = "mongodb://u:Unsupported@127.0.0.1:1/";
    std::string host_str = "mongodb://u:ho~st9@127.0.0.1:1/?zzhostopt=1";
    Uri tenant_uri(tenant_str), host_uri(host_str);
    require(tenant_uri.uri && host_uri.uri, "the URIs do not parse");
    qore_mongo_error_mask_t tenant = std::make_shared<const QoreMongoErrorMask>(tenant_str.c_str(), tenant_uri.uri);
    qore_mongo_error_mask_t host = std::make_shared<const QoreMongoErrorMask>(host_str.c_str(), host_uri.uri);
    qore_mongo_register_error_mask(tenant);
    qore_mongo_register_error_mask(host);
    std::string message = "Unsupported URI option \"zzhostopt\" ho~st9";
    {
        QoreMongoLogScope scope(host.get());
        std::string masked = qore_mongo_mask_log_message(message);
        require(masked == "Unsupported URI option \"***\" ***", "a message about one client is masked with "
            "another's credentials: " + masked);
        {
            // scopes nest
            QoreMongoLogScope inner(tenant.get());
            masked = qore_mongo_mask_log_message(message);
            require(masked == "*** URI option \"zzhostopt\" ho~st9", "a message in a nested scope: " + masked);
        }
        masked = qore_mongo_mask_log_message(message);
        require(masked == "Unsupported URI option \"***\" ***", "the scope is not restored: " + masked);
    }
    // a client's credential that contains another of its credentials is masked whole in a message about it
    {
        std::string inner = "in~ner7";
        std::string outer = "pre" + inner + "post~x9~";
        std::string str = "mongodb://u:" + inner + "@127.0.0.1:1/?tlsCertificateKeyFilePassword=" + outer;
        Uri uri(str);
        require(uri.uri != nullptr, "the URI does not parse");
        QoreMongoErrorMask nested(str.c_str(), uri.uri);
        QoreMongoLogScope scope(&nested);
        std::string masked = qore_mongo_mask_log_message("x " + outer + " y " + inner + " z");
        require(masked == "x *** y *** z", "nested credentials of a client: " + masked);
    }
    // outside a scope: every client's credentials
    std::string masked = qore_mongo_mask_log_message(message);
    require(masked == "*** URI option \"***\" ***", "a message outside a scope: " + masked);
    // a structured log entry's text, with its client's mask
    masked = host->maskLog(message);
    require(masked == "Unsupported URI option \"***\" ***", "a structured log text of a client: " + masked);
    masked = tenant->maskLog(message);
    require(masked == "*** URI option \"zzhostopt\" ho~st9", "a structured log text of another client: " + masked);
    // the warnings that the driver logs while it parses a client's URI are masked with that URI's mask only
    captured_logs.clear();
    bool accepted;
    std::vector<std::string> texts = clientTexts("mongodb://127.0.0.1:1/?Unsupported=1&zzother=1", accepted);
    require(accepted, "a URI with unknown options is refused");
    bool warned = false;
    for (size_t i = 1; i < texts.size(); ++i) {
        // the tenant's password does not mask the driver's own words; the unknown options are masked
        if (texts[i].find("URI option") != std::string::npos) {
            warned = true;
            require(texts[i].find("zzother") == std::string::npos, "an unknown option is not masked: " + texts[i]);
        }
    }
    require(warned || texts.size() == 1, "no warning of the unknown options was checked");
}

// a URI with a host that a sandbox of the calling program does not allow is refused (NETWORK-ACCESS-DENIED, a
// fixed text) before the client's mask is registered: code that may not connect anywhere registers no mask, which
// would mask the driver's log messages that no client's scope gives
void sandboxedHosts() {
    QoreSandboxManager* deny = new QoreSandboxManager();
    deny->network().setDefaultPolicy(false);
    QoreSandboxManager* allow = new QoreSandboxManager();
    allow->network().setDefaultPolicy(true);
    for (const char* str : {"mongodb://u:e@127.0.0.1:1/", "mongodb://u:e@db.example.invalid:1/",
            "mongodb://u:e@[::1]:1/", "mongodb://u:e@127.0.0.1:1,db.example.invalid:2/",
            "mongodb://u:e@%2Ftmp%2Fm.sock/", "mongodb://u:e@%2Ftmp%2Fm.sock,127.0.0.1:1/",
            // the host of an SRV URI is checked as a host name (its records are looked up by the driver)
            "mongodb+srv://u:e@db.example.invalid/"}) {
        size_t before = qore_mongo_registered_mask_count();
        ExceptionSink xsink;
        qore_mongo_error_mask_t mask;
        std::unique_ptr<mongoc_uri_t, ParsedUriDeleter> uri(QoreMongoErrorMask::parseClientUri(str, {nullptr, deny},
            mask, &xsink));
        require(!uri && !mask, std::string("a URI with a denied host is accepted: ") + str);
        QoreStringDataHelper err(xsink.getExceptionErr());
        QoreStringDataHelper desc(xsink.getExceptionDesc());
        require(err && std::string(err.c_str(), err.size()) == "NETWORK-ACCESS-DENIED" && desc
            && std::string(desc.c_str(), desc.size()) == QORE_MONGO_DENIED_HOST,
            std::string("the refusal of a denied host is not the fixed text: ") + str);
        xsink.clear();
        require(qore_mongo_registered_mask_count() == before, std::string("a mask is registered for a denied host: ")
            + str);
        // under a sandbox that allows everything: the mask is registered, but for a Unix domain socket, which is
        // never allowed under a sandbox
        bool unix_socket = strstr(str, "%2F") != nullptr;
        std::unique_ptr<mongoc_uri_t, ParsedUriDeleter> allowed(QoreMongoErrorMask::parseClientUri(str, {allow},
            mask, &xsink));
        if (unix_socket) {
            require(!allowed, std::string("a Unix domain socket is allowed under a sandbox: ") + str);
            QoreStringDataHelper uerr(xsink.getExceptionErr());
            QoreStringDataHelper udesc(xsink.getExceptionDesc());
            require(uerr && std::string(uerr.c_str(), uerr.size()) == "NETWORK-ACCESS-DENIED" && udesc
                && std::string(udesc.c_str(), udesc.size()) == QORE_MONGO_DENIED_HOST,
                std::string("the refusal of a Unix domain socket is not the fixed text: ") + str);
            xsink.clear();
            require(qore_mongo_registered_mask_count() == before, std::string("a mask is registered: ") + str);
        } else {
            require(allowed && mask && !xsink, std::string("a URI with an allowed host is refused: ") + str);
            require(qore_mongo_registered_mask_count() == before + 1, std::string("no mask is registered: ") + str);
        }
        // without a sandbox, every URI is accepted
        mask.reset();
        std::unique_ptr<mongoc_uri_t, ParsedUriDeleter> unsandboxed(QoreMongoErrorMask::parseClientUri(str, {nullptr},
            mask, &xsink));
        require(unsandboxed && mask && !xsink, std::string("a URI is refused without a sandbox: ") + str);
    }
    deny->deref(nullptr);
    allow->deref(nullptr);
}

// a deterministic corpus of URIs built from atoms and the separators and escapes that the driver reads specially; the
// oracle is the input as it was generated, not the driver's parse: every atom that the generator put in a credential
// position (the password, what follows an '@' in the user information, a credential option, the value or the name of
// a property in authMechanismProperties, and any atom after a ':', a ',', a '&', a '\' or an escape of them in a
// property value) is a credential, and no part of 4 characters of it may be in maskUri(), whatever the driver makes of
// the URI; the only atoms that are not are the value that the generator gave to a public property (after
// ",SERVICE_NAME:" in authMechanismProperties) and the atoms that continue it (with no separator, or an '@', '=' or
// ';' between them); a URI that the driver does not parse gives its scheme only
void maskedUriCorpus() {
    const std::vector<std::string> joins = {"", ",", ":", "%26", "%5C", "\\", "%2C", "%3A", "@", "\\&", "&",
        ",SERVICE_NAME:", ",Zb", "%40", "\\@", "=", ";"};
    const std::vector<std::string> value_atoms = {"qx1~zj", "zq2~xj", "jx3~qz"};
    // the joins that continue the value of the atom before them
    const std::set<std::string> continuing_joins = {"", "@", "%40", "=", ";"};
    // a value and the atoms that are credentials in it, when it is given to a property option
    struct CorpusValue {
        std::string value;
        std::vector<std::string> credentials;
    };
    std::vector<CorpusValue> values;
    for (const std::string& j1 : joins) {
        for (const std::string& j2 : joins) {
            CorpusValue v{value_atoms[0] + j1 + value_atoms[1] + j2 + value_atoms[2], {value_atoms[0]}};
            // the first atom is a credential (a value or a name of a property); the next is the value of a public
            // property after ",SERVICE_NAME:", a part of the value of the atom before it after a continuing join, and
            // else a credential
            bool is_public = false;
            const std::string* join[] = {&j1, &j2};
            for (size_t i = 1; i < 3; ++i) {
                const std::string& j = *join[i - 1];
                is_public = (j == ",SERVICE_NAME:") || (is_public && continuing_joins.count(j));
                if (!is_public) {
                    v.credentials.push_back(value_atoms[i]);
                }
            }
            values.push_back(v);
        }
    }
    // the password, the text after an escaped '@' in the user information, and the text between the first and the
    // last '@' of a user information with an '@' that is not escaped, with a ',', a '/' or a '?' before it: a 2.x
    // driver ends the user information at its first '@' (a 1.x driver at the first '@' before the first '/', or reads
    // none), and reads the rest as hosts, the database or options
    const std::vector<std::string> prefixes = {"mongodb://h/", "mongodb://u:qq9~xx@h/db",
        "mongodb://u:qq9~xx\\@zz8~jj@h/", "mongodb://h/?appName=a@b&", "mongodb://u:pp1~aa@pp2~bb,pp3~cc@h/",
        "mongodb://u:pp1~aa@pp2~bb/pp3~cc@h/", "mongodb://u:pp1~aa@h/?appName=pp4~dd@h2/?",
        "mongodb://u:pp1~aa@pp2~bb,h2/pp3~cc?appName=pp4~dd@h/?",
        // a password with a '/', a '?' or a ',' and one '@': all of the text between "://" and the '@' is the user
        // information (a 1.x driver finds no '@' before the first '/', and reads none)
        "mongodb://u:pp5~ee/pp6~ff@h/", "mongodb://u:pp5~ee?pp6~ff@h/", "mongodb://u:pp5~ee,pp6~ff@h/",
        "mongodb://u:123/pp5~ee?zzunknown=x@h/&", "mongodb://u:123/pp5~ee?tlsCertificateKeyFilePassword=x@h/&",
        "mongodb://u:27017,pp6~ff:27018/pp5~ee?appName=pp7~gg&zz=y@h/&",
        // a password with a '/' and then a '?', '&' or '=' before the only '@', which a 1.x driver reads as the
        // database, option names and option values and gives in its errors and warnings
        "mongodb://u:1/pq1~aa?pq2~bb@h/?", "mongodb://u:1/pq1~aa?zz=1&pq2~bb@h/?", "mongodb://u:1/pq1~aa?pq2~bb=1@h/?",
        "mongodb://u:1/pq1~aa?compressors=pq2~bb@h/?", "mongodb://u:1/pq1~aa?readPreferenceTags=pq2~bb@h/?",
        "mongodb://u:1/pq1~aa?appName=pq2~bb&pq3~cc=x@h/?"};
    // the atoms of the prefixes, all credentials
    const std::vector<std::string> prefix_atoms = {"qq9~xx", "zz8~jj", "pp1~aa", "pp2~bb", "pp3~cc", "pp4~dd",
        "pp5~ee", "pp6~ff", "pp7~gg", "pq1~aa", "pq2~bb", "pq3~cc"};
    // the options, and if their values are mechanism properties (else the whole value is a credential)
    const std::vector<std::pair<std::string, bool>> options = {{"authMechanismProperties=AWS_SESSION_TOKEN:", true},
        {"authMechanismProperties=", true}, {"tlsCertificateKeyFilePassword=", false},
        {"gssapiServiceName=svc,AWS_SESSION_TOKEN:", true},
        {"authMechanism=MONGODB-AWS&authMechanismProperties=AWS_SESSION_TOKEN:", true}};
    const std::vector<std::string> suffixes = {"", "&appName=a@b", "&appName=pub-name"};
    size_t accepted = 0, refused = 0, total = 0;
    for (const std::string& prefix : prefixes) {
        for (const auto& option : options) {
            for (const CorpusValue& value : values) {
                std::vector<std::string> atoms = option.second ? value.credentials : value_atoms;
                atoms.insert(atoms.end(), prefix_atoms.begin(), prefix_atoms.end());
                for (const std::string& suffix : suffixes) {
                    std::string str = prefix + (prefix.back() == '&' || prefix.back() == '?' ? "" : "?") + option.first
                        + value.value + suffix;
                    ++total;
                    // getUri(), the description of the exception of a refused URI or of a parse error, and the
                    // driver's log messages while it parses; an ambiguous URI is refused with the fixed text alone
                    bool is_accepted;
                    std::vector<std::string> texts = clientTexts(str, is_accepted);
                    if (!is_accepted) {
                        require(QoreMongoErrorMask::maskUri(str) == "mongodb://***",
                            "the mask of a URI that a client does not accept is not its scheme only: " + str);
                    } else {
                        ++accepted;
                    }
                    if (QoreMongoErrorMask::isAmbiguousText(str.c_str())) {
                        ++refused;
                        require(!is_accepted && texts.size() == 1 && texts[0] == QORE_MONGO_REFUSED_URI,
                            "an ambiguous URI of the corpus is not refused with the fixed text alone: " + str);
                    }
                    for (const std::string& text : texts) {
                        for (const std::string& atom : atoms) {
                            for (size_t k = 0; k + 4 <= atom.size(); ++k) {
                                require(!containsCi(text, atom.substr(k, 4)), "a text of the client gives a part of a "
                                    "credential (" + atom.substr(k, 4) + ") of \"" + str + "\": \"" + text + "\"");
                            }
                        }
                    }
                }
            }
        }
    }
    // most URIs of the corpus are ambiguous (a password with separators, an '@' in an option value), or refused by
    // the driver; a driver that parses none would test nothing
    require(accepted > total / 50, "too few URIs of the corpus were accepted: " + std::to_string(accepted) + " of "
        + std::to_string(total));
    std::printf("corpus: %zu URIs, %zu accepted, %zu refused as ambiguous, with libmongoc %s\n", total, accepted,
        refused, mongoc_get_version());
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
        // a part of a token with a ',' and without a ':'
        {"mongodb://host/?authMechanismProperties=AWS_SESSION_TOKEN:ab~c1,de~fgh", "de~fgh"},
        // the properties that the driver makes of gssapiServiceName
        {"mongodb://host/?gssapiServiceName=svc,AWS_SESSION_TOKEN:to~k9x", "to~k9x"},
        // a '&' or '\' once decoded: a value takes the rest of the option (a driver before 2.0.0)
        {"mongodb://host/?authMechanismProperties=AWS_SESSION_TOKEN:tA~1%26tB~2,SERVICE_NAME:tC~3",
            "tA~1&tB~2,SERVICE_NAME:tC~3"},
        {"mongodb://host/?authMechanismProperties=AWS_SESSION_TOKEN:tA~1\\,SERVICE_NAME:tC~3",
            "tA~1\\,SERVICE_NAME:tC~3"},
        // a value with a ':' takes the rest of the option (a driver before 2.0.0)
        {"mongodb://host/?authMechanismProperties=AWS_SESSION_TOKEN:tA~1:tB~2,SERVICE_NAME:tC~3",
            "tA~1:tB~2,SERVICE_NAME:tC~3"},
        // the options start after the user information, which can have a '?'
        {"mongodb://u:p?w@h/?tlsCertificateKeyFilePassword=s2~xyz", "s2~xyz"},
        // each part of the password between the characters that a driver can read as separators
        {"mongodb://u:ab~c1=de~f2&gh~i3@h/", "de~f2"},
        {"mongodb://u:ab~c1=de~f2&gh~i3@h/", "GH~I3"},
        {"mongodb://u:ab~c1:de~f2@h/", "ab~c1"},
    };
    for (const auto& c : cases) {
        QoreMongoErrorMask mask(c.first.c_str(), nullptr);
        std::string masked = mask.mask(("text [" + c.second + "] end").c_str());
        require(masked == "text [***] end", "the unparsed mask of \"" + c.first + "\" gives \"" + masked + "\"");
    }
}

// the mask of a parsed URI alone (the driver's properties): the name of a property that the driver does not know is
// masked; a URI without authMechanism, which every driver accepts with such a name
void parsedCredentials() {
    Uri uri("mongodb://host/?authMechanismProperties=AWS_SESSION_TOKEN:to~k1,en~k2:va~l3");
    require(uri.uri != nullptr, std::string("the URI does not parse: ") + uri.error.message);
    QoreMongoErrorMask mask("", uri.uri);
    for (const char* secret : {"to~k1", "en~k2", "va~l3"}) {
        std::string masked = mask.mask((std::string("text [") + secret + "] end").c_str());
        require(masked == "text [***] end", std::string("the parsed mask of ") + secret + " gives \"" + masked + "\"");
    }
}

// a module built without the handler of the structured log (headers before 1.30.0) and run with a library that has
// one (1.30.0 or later) would leave the driver's structured log unmasked: the module refuses to load then
void structuredLogMismatch() {
    struct Case {
        int major;
        int minor;
        bool built;
        bool unmasked;
    };
    const Case cases[] = {
        {1, 26, false, false}, {1, 29, false, false}, {1, 30, false, true}, {1, 31, false, true}, {2, 0, false, true},
        {2, 5, false, true}, {1, 30, true, false}, {2, 5, true, false}, {3, 0, false, true},
    };
    for (const Case& c : cases) {
        require(qore_mongo_structured_log_unmasked(c.major, c.minor, c.built) == c.unmasked,
            "the structured log of libmongoc " + std::to_string(c.major) + "." + std::to_string(c.minor)
            + (c.built ? " with" : " without") + " the module's handler");
    }
    // the library that this test runs with, and the headers it was built with: never unmasked, as the module is
    // built with the headers of the library it runs with here
    require(qore_mongo_built_with_structured_log() == MONGOC_CHECK_VERSION(1, 30, 0),
        "the module's build flag does not follow the headers it was built with");
    require(!qore_mongo_structured_log_unmasked(mongoc_get_major_version(), mongoc_get_minor_version(),
        qore_mongo_built_with_structured_log()), "the structured log of this build is unmasked");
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
    mongoc_log_set_handler(captureLog, nullptr);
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
        maskedUriCorpus();
        ambiguousClientTexts();
        clientLogScopes();
        sandboxedHosts();
        unknownOptions();
        unparsedCredentials();
        parsedCredentials();
        structuredLogMismatch();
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
