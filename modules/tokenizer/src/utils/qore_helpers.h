/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_helpers.h

    Safe helper functions for Qore C++ API value access

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#ifndef _QORE_TOKENIZER_QORE_HELPERS_H
#define _QORE_TOKENIZER_QORE_HELPERS_H

#include "qore/Qore.h"
#include "qore/qore_thread.h"
#include "qore/QoreSandboxManager.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace QoreTokenizer {

//! Safely gets a hash value from a QoreValue (returns nullptr if not a hash or null)
inline const QoreHashNode* safeGetHash(QoreValue v) {
    if (v.isNullOrNothing() || v.getType() != NT_HASH) {
        return nullptr;
    }
    return v.get<const QoreHashNode>();
}

//! Refuses a regular expression that a configuration has itself, if a sandbox governs the caller
/** The code of a module that restricted code calls counts as restricted, too; a host that makes a tokenizer from a
    configuration of its own does it under its own policy (\c SandboxManager::callWithSystemPolicy()).

    @param component the component with the expression (ex: \c "Split")
    @param path the place of the expression in tokenizer.json (ex: \c "pre_tokenizer.pattern.Regex")
    @param xsink for the \c SANDBOX-ACCESS-ERROR exception

    @return 0 for OK, -1 if an exception was raised
*/
inline int checkOwnExpression(const char* component, const std::string& path, ExceptionSink* xsink) {
    if (qore_sandbox_allows_uncontrolled_apis(QoreSandboxManagerHelper::Policy)) {
        return 0;
    }
    xsink->raiseException("SANDBOX-ACCESS-ERROR", "HFTokenizer::constructor(): a sandbox does not allow a "
        "configuration with a regular expression of its own; the \"%s\" component has one in \"%s\"; use "
        "{\"String\": ...} there for a literal text, a component that needs no expression (ex: \"ByteLevel\"), or a "
        "tokenizer that the host has made", component, path.c_str());
    return -1;
}

//! Safely gets a list value from a QoreValue
inline const QoreListNode* safeGetList(QoreValue v) {
    if (v.isNullOrNothing() || v.getType() != NT_LIST) {
        return nullptr;
    }
    return v.get<const QoreListNode>();
}

//! Gets the hash in an element of a list
/** @param v the element
    @param i the index of the element
    @param before the text before the index in the description of the element (ex: \c "the message at index ")
    @param after the text after the index
    @param where the Qore method that takes the list, for the exception
    @param out the hash; nullptr if the element has no value
    @param xsink for a \c TOKENIZER-ERROR exception if the element has a value of another type

    @return 0 for OK, -1 if an exception was raised
*/
inline int getElementHash(QoreValue v, size_t i, const char* before, const char* after, const char* where,
        const QoreHashNode*& out, ExceptionSink* xsink) {
    out = safeGetHash(v);
    if (!out && !v.isNullOrNothing()) {
        xsink->raiseException("TOKENIZER-ERROR", "%s: %s%zu%s must be a hash; got type '%s' instead", where, before, i,
            after, v.getFullTypeName());
        return -1;
    }
    return 0;
}

//! Returns a copy of all bytes of a Qore string, including any NUL characters; an empty string for nullptr
/** A NUL character is valid text, so a Qore string is always copied with its length, never as a C string, which
    would cut it at the first NUL character.
*/
inline std::string qoreStdString(const QoreString* s) {
    return s ? std::string(s->c_str(), s->size()) : std::string();
}

//! Gives the text of a Qore string as UTF-8, checked where it enters the tokenizer (qore#6604)
/** The tokenizer works on UTF-8 text: its vocabularies, regular expressions (PCRE2 in UTF mode) and Unicode
    normalizers all expect UTF-8.  The text is first checked in its own encoding with q_check_text_encoding(), and
    text in another encoding is then converted to UTF-8, so that the same text gives the same tokens in any
    encoding and bytes that are not valid text never reach the pipeline (PCRE2 refuses a subject that is not valid
    UTF-8, which skipped the Split step).

    @param s the string; nullptr gives an empty string
    @param out the UTF-8 text, including any NUL characters
    @param where the Qore method that takes the text, for the exception (ex: \c "HFTokenizer::encode()")
    @param what what the text is, for the exception (ex: \c "text")
    @param xsink for an \c INVALID-ENCODING exception or the exception of the conversion

    @return 0 for OK, -1 if an exception was raised
*/
inline int qoreUtf8StdString(const QoreString* s, std::string& out, const char* where, const char* what,
        ExceptionSink* xsink) {
    if (!s) {
        out.clear();
        return 0;
    }
    if (q_check_text_encoding(s->getEncoding(), s->c_str(), s->size(), where, what, xsink)) {
        return -1;
    }
    TempEncodingHelper utf8(s, QCS_UTF8, xsink);
    if (!utf8) {
        return -1;
    }
    out.assign(utf8->c_str(), utf8->size());
    return 0;
}

//! Gives a string value as checked UTF-8 text as qoreUtf8StdString() does; a value that is not a string gives an
//! empty string, as with safeGetStdString()
inline int safeGetUtf8StdString(QoreValue v, std::string& out, const char* where, const char* what,
        ExceptionSink* xsink) {
    if (v.isNullOrNothing() || v.getType() != NT_STRING) {
        out.clear();
        return 0;
    }
    // a value of a hash or list can be an inline short string
    QoreStringValueHelper str(v);
    return qoreUtf8StdString(*str, out, where, what, xsink);
}

//! The method named in the exception for configuration text that is not valid: the configuration of the model and
//! of the components is given to the constructor
constexpr const char* ConfigWhere = "HFTokenizer::constructor()";

//! Gets a string value of the configuration as checked UTF-8 text, as safeGetUtf8StdString() does (qore#6604)
/** The strings of the configuration (vocabulary tokens, merges, patterns, replacement strings, special tokens) are
    matched against or inserted into the UTF-8 text that is tokenized, so a string in another encoding is converted to
    UTF-8 (ex: from a configuration parsed from ISO-8859-1 JSON text, or built by hand), and one that is not valid in
    its encoding raises \c INVALID-ENCODING.

    @param v the value; a value that is not a string gives an empty string
    @param what what the text is, for the exception (ex: \c "merge")
    @param xsink for an \c INVALID-ENCODING exception or the exception of the conversion

    @return the UTF-8 text; an empty string if an exception was raised (check \a xsink)
*/
inline std::string configString(QoreValue v, const char* what, ExceptionSink* xsink) {
    std::string out;
    if (safeGetUtf8StdString(v, out, ConfigWhere, what, xsink)) {
        return {};
    }
    return out;
}

//! Gets the string value of a configuration key as checked UTF-8 text, as configString() does
/** @param h the configuration hash
    @param key the key, named in the exception (<tt>"configuration value '<key>'"</tt>)
    @param xsink for an \c INVALID-ENCODING exception or the exception of the conversion

    @return the UTF-8 text; an empty string if the value is not a string or if an exception was raised (check
    \a xsink)
*/
inline std::string configStringKey(const QoreHashNode* h, const char* key, ExceptionSink* xsink) {
    QoreValue v = h->getKeyValue(key);
    if (v.getType() != NT_STRING) {
        return {};
    }
    QoreStringMaker what("configuration value '%s'", key);
    return configString(v, what.c_str(), xsink);
}

//! Gets a key of a configuration hash as checked UTF-8 text (qore#6604)
/** A hash key is in the default encoding (parse_json() converts the keys of the JSON text to it); a key that is a
    token (a vocabulary token, a special token) is converted to UTF-8, the text that is tokenized.  With a UTF-8
    default encoding the key is checked and taken as it is.

    @param key the key, in the default encoding
    @param what what the key is, for the exception (ex: \c "vocabulary token")
    @param out the UTF-8 text
    @param xsink for an \c INVALID-ENCODING exception or the exception of the conversion

    @return 0 for OK, -1 if an exception was raised
*/
inline int configKey(const char* key, const char* what, std::string& out, ExceptionSink* xsink) {
    size_t len = strlen(key);
    if (q_check_text_encoding(QCS_DEFAULT, key, len, ConfigWhere, what, xsink)) {
        return -1;
    }
    if (QCS_DEFAULT == QCS_UTF8) {
        out.assign(key, len);
        return 0;
    }
    QoreString str(key, len, QCS_DEFAULT);
    TempEncodingHelper utf8(str, QCS_UTF8, xsink);
    if (!utf8) {
        return -1;
    }
    out.assign(utf8->c_str(), utf8->size());
    return 0;
}

//! Safely gets a string value from a QoreValue, including any NUL characters.
inline std::string safeGetStdString(QoreValue v) {
    if (v.isNullOrNothing() || v.getType() != NT_STRING) {
        return {};
    }
    QoreStringValueHelper s(v);
    return qoreStdString(*s);
}

//! Safely gets a string from a hash key (returns empty string if not found or not a string)
inline std::string safeGetStringKey(const QoreHashNode* h, const char* key) {
    return safeGetStdString(h->getKeyValue(key));
}

//! Safely gets a bool from a hash key (returns default_val if not found)
inline bool safeGetBoolKey(const QoreHashNode* h, const char* key, bool default_val = false) {
    QoreValue v = h->getKeyValue(key);
    if (v.isNullOrNothing()) {
        return default_val;
    }
    return v.getAsBool();
}

//! Safely gets an int from a hash key (returns default_val if not found)
inline int64 safeGetIntKey(const QoreHashNode* h, const char* key, int64 default_val = 0) {
    QoreValue v = h->getKeyValue(key);
    if (v.isNullOrNothing()) {
        return default_val;
    }
    return v.getAsBigInt();
}

//! The maximum nesting depth of the \c Sequence components of a configuration
/** without a limit, a deeply nested configuration exhausts the stack; none of 19 published tokenizer.json files that
    were checked has a \c Sequence component in another one
*/
constexpr unsigned MaxSequenceDepth = 100;

//! The maximum number of components in the \c Sequence components of a configuration
/** Hashes and lists are shared, so a small configuration can use each of its parts many times, and a component is made
    for each use (qore#9717); published tokenizer.json files have fewer than 20
*/
constexpr unsigned MaxSequenceComponents = 1000;

//! The maximum size of the configurations of these components, which each component copies
constexpr size_t MaxSequenceSize = 100000000;

//! A \c Sequence component that is being created: checks its nesting depth and the number of all components
class SequenceScope {
public:
    /** @param parent the \c Sequence component around this one or nullptr
        @param err the exception code
        @param what the kind of the component, for the exception (ex: \c "normalizer")
    */
    SequenceScope(SequenceScope* parent, const char* err, const char* what)
            : root(parent ? parent->root : this), parent(parent), depth(parent ? parent->depth + 1 : 1), err(err),
            what(what) {
    }

    //! Returns the place in tokenizer.json of the component that is being created, for messages
    /** @param scope the \c Sequence component around it or nullptr
        @param key the key of the outermost component (ex: \c "normalizer")
        @param list the key of the list of a \c Sequence component (ex: \c "normalizers")

        @return the place (ex: \c "normalizer.normalizers[1]")
    */
    static std::string getPath(const SequenceScope* scope, const char* key, const char* list) {
        std::string path;
        for (; scope; scope = scope->parent) {
            assert(scope->count);
            path = std::string(".") + list + "[" + std::to_string(scope->count - 1) + "]" + path;
        }
        return key + path;
    }

    // the scopes of inner components refer to this one
    SequenceScope(const SequenceScope&) = delete;
    SequenceScope& operator=(const SequenceScope&) = delete;

    //! Checks the nesting depth and the thread's stack; returns 0 for OK, -1 if an exception was raised
    int checkDepth(ExceptionSink* xsink) const {
        if (depth > MaxSequenceDepth) {
            xsink->raiseException(err, "Sequence %s components are nested more than %u levels deep", what,
                MaxSequenceDepth);
            return -1;
        }
        return q_check_stack(xsink);
    }

    //! Counts a component of the sequence and the size of its configuration
    /** @param config the configuration of the component

        @return 0 for OK, -1 if an exception was raised
    */
    int addComponent(const QoreHashNode* config, ExceptionSink* xsink) {
        ++count;
        if (++root->components > MaxSequenceComponents) {
            xsink->raiseException(err, "Sequence %s components have more than %u components", what,
                MaxSequenceComponents);
            return -1;
        }
        // the components of a sequence are counted when it is created
        if (safeGetStringKey(config, "type") != "Sequence" && addSize(config, xsink)) {
            return -1;
        }
        return qore_check_cancel(xsink, "creating a tokenizer") ? -1 : 0;
    }

private:
    //! Counts the size of a value: its strings and binary data, and 100 bytes for each value
    /** does not call itself, as the nesting of the value is not limited; the size limit also limits the work for a
        value that contains another one many times
    */
    int addSize(QoreValue v, ExceptionSink* xsink) {
        std::vector<QoreValue> todo = {v};
        unsigned count = 0;
        while (!todo.empty()) {
            if (!(++count % 1024) && qore_check_cancel(xsink, "creating a tokenizer")) {
                return -1;
            }
            v = todo.back();
            todo.pop_back();
            size_t n = 0;
            switch (v.getType()) {
                case NT_STRING: n = QoreStringDataHelper(v).size(); break;
                case NT_BINARY: n = v.get<const BinaryNode>()->size(); break;
                case NT_LIST: {
                    const QoreListNode* l = v.get<const QoreListNode>();
                    // the limit also keeps the product in range
                    n = std::min(l->size(), MaxSequenceSize) * ValueSize;
                    if (n <= MaxSequenceSize - root->size) {
                        for (size_t i = 0; i < l->size(); ++i) {
                            todo.push_back(l->retrieveEntry(i));
                        }
                    }
                    break;
                }
                case NT_HASH: {
                    const QoreHashNode* h = v.get<const QoreHashNode>();
                    n = std::min(h->size(), MaxSequenceSize) * ValueSize;
                    if (n <= MaxSequenceSize - root->size) {
                        ConstHashIterator hi(h);
                        while (n <= MaxSequenceSize - root->size && hi.next()) {
                            n += strlen(hi.getKey());
                            todo.push_back(hi.get());
                        }
                    }
                    break;
                }
                default: break;
            }
            if (n > MaxSequenceSize - root->size) {
                xsink->raiseException(err, "the configurations of Sequence %s components have more than %zu bytes",
                    what, MaxSequenceSize);
                return -1;
            }
            root->size += n;
        }
        return 0;
    }

    //! the size that is counted for each value
    static constexpr size_t ValueSize = 100;

    //! the outermost scope, which has the number of components and the size of their configurations
    SequenceScope* root;
    //! the scope of the \c Sequence component around this one or nullptr
    const SequenceScope* parent;
    unsigned depth;
    //! the number of components of this one that were added
    size_t count = 0;
    unsigned components = 0;
    size_t size = 0;
    const char* err;
    const char* what;
};

//! Safely gets a hash from a hash key
inline const QoreHashNode* safeGetHashKey(const QoreHashNode* h, const char* key) {
    return safeGetHash(h->getKeyValue(key));
}

//! Safely gets a list from a hash key
inline const QoreListNode* safeGetListKey(const QoreHashNode* h, const char* key) {
    return safeGetList(h->getKeyValue(key));
}

} // namespace QoreTokenizer

#endif // _QORE_TOKENIZER_QORE_HELPERS_H
