/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreJson.cpp

    JSON (JavaScript Object Notation) parsing and serialization

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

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

    Note: the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2.1, and GPL 2 or later; see README-LICENSE
    for more information.

    This code was previously maintained in the external json module
    (module-json, src/ql_json.qpp), then briefly in the library (lib/QoreJson.cpp)
    so that builtin binary modules could parse and generate JSON from C++.  It is
    back in the module now that the module C++ API mechanism makes that possible
    without promoting the codec into libqore -- see design/module-cpp-api.md and
    design/json-module-migration.md.
*/

#include <qore/Qore.h>
#include "QoreJson.h"
#include <qore/QoreSandboxManager.h>

#include <cassert>
#include <cerrno>
#include <charconv>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <string>

// RFC 4627 JSON specification
// qore only supports JSON with UTF-8

// ctype functions require an argument representable as unsigned char (or EOF); a signed char with
// the high bit set -- any UTF-8 continuation byte -- is undefined behavior, so every ctype call
// below casts to unsigned char

// returns 0 for OK
static int cmp_rest_token(const char*& p, const char* tok) {
    p++;
    while (*tok)
        if ((*(p++)) != (*(tok++)))
            return -1;
    if (!*p || *p == ',' || *p == ']' || *p == '}')
        return 0;
    if (qore_isblank(*p) || (*p) == '\r' || (*p) == '\n') {
        ++p;
        return 0;
    }
    return -1;
}

static void skip_whitespace(const char*& buf, int& line_number) {
    while (*buf) {
        if (qore_isblank(*buf) || (*buf) == '\r') {
            ++buf;
            continue;
        }
        if ((*buf) == '\n') {
            ++line_number;
            ++buf;
            continue;
        }
        break;
    }
}

// '"' has already been read and the buffer is set to this character
static int get_json_string_token(QoreString& str, const char*& buf, int& line_number,
        QoreSandboxManager* sm, ExceptionSink* xsink) {
    // increment buffer to first character of string
    buf++;
    // iteration counter for periodic interrupt checks (sandbox only); a single string token is
    // bounded only by the size of the document, so this loop needs its own cancellation point --
    // the container loops in get_json_object()/get_json_array() only check once per element
    unsigned iteration = 0;
    while (*buf) {
        if (sm && (++iteration % JSON_INTERRUPT_CHECK_INTERVAL) == 0) {
            if (qore_check_cancel(xsink, "parsing JSON string")) {
                return -1;
            }
        }
        if (*buf == '"') {
            buf++;
            return 0;
        }
        if (*buf == '\\') {
            buf++;
            // an escape sequence at the end of the text is a premature end of the string; the terminating null
            // character is not passed
            if (!*buf) {
                break;
            }
            if (*buf == '"' || *buf == '/' || *buf == '\\') {
                str.concat(*buf);
                ++buf;
                continue;
            }
            if (*buf == 'a') {
                str.concat('\a');
            } else if (*buf == 'b') {
                str.concat('\b');
            } else if (*buf == 'f') {
                str.concat('\f');
            } else if (*buf == 'n') {
                str.concat('\n');
            } else if (*buf == 'r') {
                str.concat('\r');
            } else if (*buf == 't') {
                str.concat('\t');
            } else if (*buf == 'v') {
                str.concat('\v');
            } else if (*buf == 'u') { // expect a unicode character specification (possibly a surrogate pair)
                ++buf;
                // check for 4 hex digits
                if (qore_isxdigit(*buf) && qore_isxdigit(*(buf + 1))
                    && qore_isxdigit(*(buf + 2)) && qore_isxdigit(*(buf + 3))) {
                    char unicode[5];
                    strncpy(unicode, buf, 4);
                    unicode[4] = '\0';
                    unsigned code = strtoul(unicode, 0, 16);
                    buf += 3;
                    // combine a UTF-16 surrogate pair: astral-plane characters (> U+FFFF) are encoded in
                    // JSON as a high surrogate \uD800-DBFF followed by a low surrogate \uDC00-DFFF
                    if (code >= 0xD800 && code <= 0xDBFF) {
                        // the fixed-offset reads below are bounded by && short-circuit evaluation:
                        // *(buf + N) is only dereferenced when buf+1..buf+(N-1) all matched non-NUL
                        // characters, so at most the NUL terminator is read, never past it (same idiom
                        // as the 4-hex-digit check above for the first \u unit)
                        if (*(buf + 1) == '\\' && *(buf + 2) == 'u'
                            && qore_isxdigit(*(buf + 3)) && qore_isxdigit(*(buf + 4))
                            && qore_isxdigit(*(buf + 5)) && qore_isxdigit(*(buf + 6))) {
                            char low_unicode[5];
                            strncpy(low_unicode, buf + 3, 4);
                            low_unicode[4] = '\0';
                            unsigned low = strtoul(low_unicode, 0, 16);
                            if (low < 0xDC00 || low > 0xDFFF) {
                                xsink->raiseException("JSON-PARSE-ERROR", "invalid JSON string: high surrogate "
                                    "\\u%04X followed by \\u%04X, which is not a low surrogate, at line %d",
                                    code, low, line_number);
                                return -1;
                            }
                            code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                            buf += 6;
                        } else {
                            xsink->raiseException("JSON-PARSE-ERROR", "invalid JSON string: unpaired high "
                                "surrogate \\u%04X at line %d", code, line_number);
                            return -1;
                        }
                    } else if (code >= 0xDC00 && code <= 0xDFFF) {
                        xsink->raiseException("JSON-PARSE-ERROR", "invalid JSON string: unpaired low surrogate "
                            "\\u%04X at line %d", code, line_number);
                        return -1;
                    }
                    if (str.concatUnicode(code, xsink)) {
                        break;
                    }
                } else {
                    // a \u that is not followed by four hexadecimal digits is kept as it is, and the text after it
                    // (where buf is) is parsed: it can be the end of the text, the closing quote or any character
                    str.concat("\\u");
                    continue;
                }
            } else { // otherwise just concatenate the characters
                str.concat('\\');
                str.concat(*buf);
            }
            ++buf;
            continue;
        }
        if (*buf == '\n') {
            line_number++;
        }
        str.concat(*buf);
        ++buf;
    }
    xsink->raiseException("JSON-PARSE-ERROR", "premature end of input at line %d while parsing JSON string",
        line_number);
    return -1;
}

int json_get_nesting_limit(int max_depth, const QoreSandboxManager* sm) {
    return sm && max_depth > JSON_MAX_NESTING_DEPTH ? JSON_MAX_NESTING_DEPTH : max_depth;
}

const char* json_get_nesting_hint(int limit, const QoreSandboxManager* sm) {
    return sm && limit >= JSON_MAX_NESTING_DEPTH
        ? "the \"max_depth\" option cannot raise it in a sandbox"
        : "it can be raised with the \"max_depth\" option";
}

int json_get_max_depth_option(const QoreHashNode* options, const char* err, int& max_depth, ExceptionSink* xsink) {
    QoreValue v = options->getKeyValue("max_depth");
    if (v.isNothing()) {
        return 0;
    }
    if (v.getType() != NT_INT || v.getAsBigInt() < 1 || v.getAsBigInt() > INT_MAX) {
        xsink->raiseException(err, "'max_depth' option must be an integer between 1 and %d", INT_MAX);
        return -1;
    }
    max_depth = static_cast<int>(v.getAsBigInt());
    return 0;
}

int json_get_parse_options(const QoreHashNode* options, const char* err, int& max_depth, ExceptionSink* xsink) {
    ConstHashIterator i(options);
    while (i.next()) {
        if (strcmp(i.getKey(), "max_depth")) {
            xsink->raiseException(err, "unknown option '%s'; the option supported is 'max_depth'", i.getKey());
            return -1;
        }
    }
    return json_get_max_depth_option(options, err, max_depth, xsink);
}

int json_get_write_options(const QoreHashNode* options, const char* err, int& format, const QoreEncoding** enc,
        int& max_depth, ExceptionSink* xsink) {
    ConstHashIterator i(options);
    while (i.next()) {
        const char* key = i.getKey();
        QoreValue v = i.get();
        if (!strcmp(key, "format")) {
            if (v.isNothing()) {
                continue;
            }
            if (v.getType() != NT_INT) {
                xsink->raiseException(err, "'format' option must be an integer");
                return -1;
            }
            format = v.getAsBigInt() & JGF_ADD_FORMATTING ? JGF_ADD_FORMATTING : JGF_NONE;
        } else if (enc && !strcmp(key, "encoding")) {
            if (v.isNothing()) {
                continue;
            }
            if (v.getType() != NT_STRING) {
                xsink->raiseException(err, "'encoding' option must be a string");
                return -1;
            }
            // a short string is stored in the value itself, without a string node
            QoreStringValueHelper name(v);
            *enc = QEM.findCreate(*name);
        } else if (strcmp(key, "max_depth")) {
            xsink->raiseException(err, "unknown option '%s'; the options supported are 'format',%s and 'max_depth'",
                key, enc ? " 'encoding'" : "");
            return -1;
        }
    }
    return json_get_max_depth_option(options, err, max_depth, xsink);
}

static QoreValue get_json_value(const char*& buf, int& line_number, const QoreEncoding* enc, bool& empty,
        int depth, int max_depth, const char* hint, QoreSandboxManager* sm, ExceptionSink* xsink);

// '{' has already been read and the buffer is set to this character
static QoreHashNode* get_json_object(const char*& buf, int& line_number, const QoreEncoding* enc,
        int depth, int max_depth, const char* hint, QoreSandboxManager* sm, ExceptionSink* xsink) {
    // the depth is limited in every Program
    if (depth >= max_depth) {
        xsink->raiseException("JSON-PARSE-ERROR", "maximum nesting depth (%d) exceeded at line %d%s%s", max_depth,
            line_number, hint ? "; " : "", hint ? hint : "");
        return nullptr;
    }
    // each nested object or array uses stack space
    if (q_check_stack(xsink)) {
        return nullptr;
    }
    // increment buffer to first character of object description
    buf++;
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);

    // get either string or '}'
    skip_whitespace(buf, line_number);

    if (*buf == '}') {
        buf++;
        return h.release();
    }

    // Iteration counter for periodic interrupt checks (sandbox only)
    unsigned iteration = 0;

    while (*buf) {
        // Periodic interrupt check in sandbox mode
        if (sm && (++iteration % JSON_INTERRUPT_CHECK_INTERVAL) == 0) {
            if (qore_check_cancel(xsink, "parsing JSON object")) {
                return nullptr;
            }
        }

        if (*buf != '"') {
            //printd(5, "*buf='%c'\n", *buf);
            if (h->size()) {
                xsink->raiseException("JSON-PARSE-ERROR", "unexpected text encountered at line %d while parsing JSON "
                    "object (expecting '\"' for key string)", line_number);
            } else {
                xsink->raiseException("JSON-PARSE-ERROR", "unexpected text encountered at line %d while parsing JSON "
                    "object (expecting '\" or '}'')", line_number);
            }
            break;
        }

        // get key
        QoreString str(enc);
        if (get_json_string_token(str, buf, line_number, sm, xsink)) {
            break;
        }
        // a key with a NUL character (\u0000) cannot be a hash key; the input cannot be parsed to a hash
        if (QoreHashNode::checkKey(str.c_str(), str.size(), "JSON-PARSE-ERROR", "JSON object key", xsink)) {
            break;
        }

        //printd(5, "get_json_object() key=%s\n", str.c_str());

        skip_whitespace(buf, line_number);
        if (*buf != ':') {
            //printd(5, "*buf='%c'\n", *buf);
            xsink->raiseException("JSON-PARSE-ERROR", "unexpected text encountered at line %d while parsing JSON "
                "object (expecting ':')", line_number);
            break;
        }
        buf++;
        skip_whitespace(buf, line_number);

        // get value
        bool empty = false;
        QoreValue val = get_json_value(buf, line_number, enc, empty, depth + 1, max_depth, hint, sm, xsink);
        if (*xsink) {
            break;
        }
        if (empty) {
            xsink->raiseException("JSON-PARSE-ERROR", "premature end of input at line %d while parsing JSON object "
                "(expecting JSON value)", line_number);
            break;
        }
        // the key is converted to the default encoding
        if (h->setKeyValue(str, val, xsink) || *xsink) {
            break;
        }

        skip_whitespace(buf, line_number);
        if (*buf == '}') {
            buf++;
            return h.release();
        }

        if (*buf != ',') {
            xsink->raiseException("JSON-PARSE-ERROR", "unexpected text encountered at line %d while parsing JSON "
                "object (expecting ',' or '}')", line_number);
            break;
        }
        ++buf;

        skip_whitespace(buf, line_number);
    }
    // the input ended before the object was closed, after '{' or ','
    if (!*xsink) {
        xsink->raiseException("JSON-PARSE-ERROR", "premature end of input at line %d while parsing JSON object "
            "(expecting '\"' or '}')", line_number);
    }
    return 0;
}

// '[' has already been read and the buffer is set to this character
static AbstractQoreNode* get_json_array(const char*& buf, int& line_number, const QoreEncoding* enc,
        int depth, int max_depth, const char* hint, QoreSandboxManager* sm, ExceptionSink* xsink) {
    // the depth is limited in every Program
    if (depth >= max_depth) {
        xsink->raiseException("JSON-PARSE-ERROR", "maximum nesting depth (%d) exceeded at line %d%s%s", max_depth,
            line_number, hint ? "; " : "", hint ? hint : "");
        return nullptr;
    }
    // each nested object or array uses stack space
    if (q_check_stack(xsink)) {
        return nullptr;
    }
    // increment buffer to first character of array description
    ++buf;
    ReferenceHolder<QoreListNode> l(new QoreListNode(autoTypeInfo), xsink);

    skip_whitespace(buf, line_number);
    if (*buf == ']') {
        ++buf;
        return l.release();
    }

    // Iteration counter for periodic interrupt checks (sandbox only)
    unsigned iteration = 0;

    while (*buf) {
        // Periodic interrupt check in sandbox mode
        if (sm && (++iteration % JSON_INTERRUPT_CHECK_INTERVAL) == 0) {
            if (qore_check_cancel(xsink, "parsing JSON array")) {
                return nullptr;
            }
        }
        //printd(5, "before get_json_value() buf=%s\n", buf);
        bool empty = false;
        QoreValue val = get_json_value(buf, line_number, enc, empty, depth + 1, max_depth, hint, sm, xsink);
        if (*xsink) {
            break;
        }
        if (empty) {
            xsink->raiseException("JSON-PARSE-ERROR", "premature end of input at line %d while parsing JSON array "
                "(expecting JSON value)", line_number);
            break;
        }
        //printd(5, "after get_json_value() buf=%s\n", buf);
        l->push(val, xsink);

        skip_whitespace(buf, line_number);
        if (*buf == ']') {
            buf++;
            return l.release();
        }

        if (*buf != ',') {
            //printd(5, "*buf='%c'\n", *buf);
            xsink->raiseException("JSON-PARSE-ERROR", "unexpected text encountered at line %d while parsing JSON "
                "array (expecting ',' or ']')", line_number);
            return 0;
        }
        ++buf;

        skip_whitespace(buf, line_number);
    }
    // the input ended before the array was closed, after '[' or ','
    if (!*xsink) {
        xsink->raiseException("JSON-PARSE-ERROR", "premature end of input at line %d while parsing JSON array "
            "(expecting JSON value or ']')", line_number);
    }
    return 0;
}

//! Returns true if the character can follow a JSON number: the end of the text, a separator or whitespace
static bool is_json_number_terminator(char c) {
    return !c || c == ',' || c == '}' || c == ']' || c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

//! Parses a JSON number at @a buf, which starts with a digit or \c '-' (RFC 8259 section 6)
/** The number is <tt>[ minus ] int [ frac ] [ exp ]</tt>, where \c int is \c 0 or a digit other than \c 0 followed
    by digits, \c frac is \c '.' followed by at least one digit, and \c exp is \c 'e' or \c 'E', an optional sign
    and at least one digit; anything else, such as a leading zero, a missing digit or a second fraction, raises
    \c JSON-PARSE-ERROR.  A number with a fraction or an exponent is a \c float, and an integer is an \c int, or a
    \c number if it is outside the range of an \c int, so that its value is kept.

    @param buf the position of the number, which is set after the number on success
    @param line_number the current line, for errors
    @param xsink for errors

    @return the value, or no value with an exception in @a xsink
*/
static QoreValue get_json_number(const char*& buf, int line_number, ExceptionSink* xsink) {
    const char* p = buf;
    bool is_float = false;
    if (*p == '-') {
        ++p;
    }
    if (!qore_isdigit(*p)) {
        xsink->raiseException("JSON-PARSE-ERROR", "expected a digit after '-' in a number on line %d", line_number);
        return QoreValue();
    }
    if (*p == '0') {
        ++p;
        if (qore_isdigit(*p)) {
            xsink->raiseException("JSON-PARSE-ERROR", "unexpected digit '%c' after a leading zero in a number on line "
                "%d", *p, line_number);
            return QoreValue();
        }
    } else {
        while (qore_isdigit(*p)) {
            ++p;
        }
    }
    if (*p == '.') {
        is_float = true;
        ++p;
        if (!qore_isdigit(*p)) {
            xsink->raiseException("JSON-PARSE-ERROR", "expected a digit after the decimal point in a number on line %d",
                line_number);
            return QoreValue();
        }
        while (qore_isdigit(*p)) {
            ++p;
        }
    }
    if (*p == 'e' || *p == 'E') {
        is_float = true;
        ++p;
        if (*p == '+' || *p == '-') {
            ++p;
        }
        if (!qore_isdigit(*p)) {
            xsink->raiseException("JSON-PARSE-ERROR", "expected a digit in the exponent of a number on line %d",
                line_number);
            return QoreValue();
        }
        while (qore_isdigit(*p)) {
            ++p;
        }
    }
    if (!is_json_number_terminator(*p)) {
        xsink->raiseException("JSON-PARSE-ERROR", "unexpected character '%c' in a number on line %d", *p,
            line_number);
        return QoreValue();
    }
    std::string str(buf, p - buf);
    buf = p;
    if (is_float) {
        return QoreValue(q_strtod(str.c_str()));
    }
    errno = 0;
    long long i = strtoll(str.c_str(), nullptr, 10);
    if (errno == ERANGE) {
        // outside the range of an int: a number keeps its value
        return new QoreNumberNode(str.c_str());
    }
    return static_cast<int64>(i);
}

static QoreValue get_json_value(const char*& buf, int& line_number, const QoreEncoding* enc, bool& empty,
        int depth, int max_depth, const char* hint, QoreSandboxManager* sm, ExceptionSink* xsink) {
    assert(!empty);
    // skip whitespace
    skip_whitespace(buf, line_number);
    if (!*buf) {
        empty = true;
        return QoreValue();
    }

    // can expect: 't'rue, 'f'alse, 'n'ull, '{', '[', '"'string...", or a number
    if (*buf == '{') {
        return get_json_object(buf, line_number, enc, depth, max_depth, hint, sm, xsink);
    }

    if (*buf == '[') {
        return get_json_array(buf, line_number, enc, depth, max_depth, hint, sm, xsink);
    }

    if (*buf == '"') {
        QoreStringNodeHolder str(new QoreStringNode(enc));
        return get_json_string_token(*(*str), buf, line_number, sm, xsink) ? 0 : str.release();
    }

    if (qore_isdigit(*buf) || (*buf) == '-') {
        return get_json_number(buf, line_number, xsink);
    }

    if ((*buf) == 't') {
        if (!cmp_rest_token(buf, "rue"))
            return true;
    } else if ((*buf) == 'f') {
        if (!cmp_rest_token(buf, "alse"))
            return false;
    } else if ((*buf) == 'n') {
        if (!cmp_rest_token(buf, "ull"))
            return nothing();
    }
    //printd(5, "buf=%s\n", buf);

    xsink->raiseException("JSON-PARSE-ERROR", "invalid input at line %d; unable to parse JSON value", line_number);
    return QoreValue();
}

// the limits of one serialization
struct JsonWriteLimits {
    // the governing sandbox, if any
    QoreSandboxManager* sm;
    // how many levels deep lists and hashes may be nested
    int max_depth;
    // if the caller can raise the limit with an option
    bool has_option;

    DLLLOCAL JsonWriteLimits(QoreSandboxManager* sm, int max_depth, bool has_option = false)
            : sm(sm), max_depth(json_get_nesting_limit(max_depth, sm)), has_option(has_option) {
    }

    // checks a list or hash that has "depth" others around it; returns 0 for OK, -1 if an exception was raised
    DLLLOCAL int check(int depth, ExceptionSink* xsink) const {
        if (depth < max_depth) {
            return 0;
        }
        QoreStringMaker desc("maximum nesting depth (%d) exceeded during serialization", max_depth);
        if (has_option) {
            desc.sprintf("; %s", json_get_nesting_hint(max_depth, sm));
        }
        xsink->raiseException("JSON-SERIALIZATION-ERROR", "%s", desc.c_str());
        return -1;
    }
};

static int do_json_value(QoreString* str, QoreValue v, int format, int depth, const JsonWriteLimits& limits,
        ExceptionSink* xsink);

static int do_json_list(ExceptionSink* xsink, QoreString* str, const QoreListNode* l, int format,
        int depth, const JsonWriteLimits& limits, unsigned offset = 0) {
    assert(l);
    QoreSandboxManager* sm = limits.sm;
    // each nested list or hash uses stack space
    if (q_check_stack(xsink)) {
        return -1;
    }
    str->concat("[");
    ConstListIterator li(l);
    // Iteration counter for periodic interrupt checks (sandbox only)
    unsigned iteration = 0;
    while (li.next()) {
        if (li.index() < offset) {
            continue;
        }
        // Periodic interrupt check in sandbox mode
        if (sm && (++iteration % JSON_INTERRUPT_CHECK_INTERVAL) == 0) {
            if (qore_check_cancel(xsink, "serializing JSON list")) {
                return -1;
            }
        }
        if (format >= 0) {
            str->concat('\n');
            str->addch(' ', format + 2);
        }
        // values are written directly to the output, so a deeply nested value is not copied at each level
        if (do_json_value(str, li.getValue(), format < 0 ? format : format + 2, depth + 1, limits, xsink)) {
            return -1;
        }
        if (!li.last()) {
            str->concat(",");
        }
    }
    if (!l->empty() && format >= 0) {
        str->concat('\n');
        str->addch(' ', format);
    }
    str->concat("]");
    return 0;
}

#ifdef DEBUG
// the cancellation of the reverse pass of do_json_string_intern() at a given check, for the module's tests: the n-th
// check of the pass requests an interrupt of the sandbox that is calling, so that the check finds it (0: off)
static thread_local int64 json_dbg_reverse_interrupt_at = 0;

void json_dbg_interrupt_reverse_pass(int64 check) {
    json_dbg_reverse_interrupt_at = check;
}

static void json_dbg_reverse_pass_hook(QoreSandboxManager* sm, unsigned check) {
    if (json_dbg_reverse_interrupt_at && check == static_cast<unsigned>(json_dbg_reverse_interrupt_at)) {
        json_dbg_reverse_interrupt_at = 0;
        sm->requestInterrupt();
    }
}
#endif

// returns the letter of the short JSON escape of a control character, or 0 if it has none and is written as "\u00XX":
// RFC 8259 has \b, \t, \n, \f and \r only (BEL and VT were written as "\a" and "\v", which no JSON parser
// has to accept; qore#9494)
static char json_short_escape(unsigned char c) {
    switch (c) {
        case 8: return 'b'; // BS
        case 9: return 't'; // HT
        case 10: return 'n'; // LF
        case 12: return 'f'; // FF
        case 13: return 'r'; // CR
    }
    return 0;
}

// escapes the control characters of the text of "str" that starts at byte "start", each in place, as the code did before
// qore#9240, and writes the closing quote: used when a multi-byte character has a byte below 32, where the text cannot
// be moved from the back (see do_json_string_intern()); JSON is written in such an encoding (UTF-16*, UTF-32*,
// UCS-2*, UCS-4, whose characters are all longer than one byte, so that nothing would be escaped) only in UTF-8 and
// converted (see json_needs_utf8()), so no encoding that reaches here is known to have such a character; a string
// with a character of one byte and a character with such a byte would take time quadratic in the number of control
// characters here
static int do_json_string_escape_in_place(ExceptionSink* xsink, QoreString* str, qore_size_t start,
        QoreSandboxManager* sm) {
    // iteration counter for periodic interrupt checks (sandbox only); the scan below is bounded
    // only by the length of the string being serialized, and each iteration does encoding-aware
    // character-length work, so it needs its own cancellation point
    unsigned iteration = 0;
    qore_size_t i = start;

    // http://tools.ietf.org/html/rfc4627
    // encode all control characters in the string concatenated
    while (i < str->size()) {
        if (sm && (++iteration % JSON_INTERRUPT_CHECK_INTERVAL) == 0) {
            if (qore_check_cancel(xsink, "serializing JSON string")) {
                return -1;
            }
        }
        // see if we have a single-byte character; do not try to look at bytes within multi-byte characters
        qore_size_t cl = q_get_char_len(str->getEncoding(), str->c_str() + i, str->size() - i, xsink);
        if (*xsink)
            return -1;
        if (cl > 1) {
            i += cl;
            continue;
        }

        unsigned char c = (*str)[i];
        if (c < 32) {
            // only the short escapes of RFC 8259; BEL and VT have none ("\a" and "\v" are not JSON; qore#9494)
            switch (c) {
                case 8: str->replace(i, 1, "\\b"); ++i; break; // BS
                case 9: str->replace(i, 1, "\\t"); ++i; break; // HT
                case 10: str->replace(i, 1, "\\n"); ++i; break; // LF
                case 12: str->replace(i, 1, "\\f"); ++i; break; // FF
                case 13: str->replace(i, 1, "\\r"); ++i; break; // CR
                default: {
                    // c < 32 here, so the escape is always exactly "\uXXXX" (6 chars + NUL)
                    char buf[7];
                    snprintf(buf, sizeof(buf), "\\u%04x", static_cast<int>(c));
                    str->replace(i, 1, buf); i += 5;
                    break;
                }
            }
        }
        ++i;
    }

    str->concat('"');
    return 0;
}

static int do_json_string_intern(ExceptionSink* xsink, QoreString* str, const QoreString* vstr, int format,
        QoreSandboxManager* sm) {
    str->concat('"');
    const qore_size_t start = str->size();
    // the whole string is written: a NUL character is escaped as \u0000 below; the string was passed as a C string
    // and cut at its first NUL character
    str->concatEscape(vstr, '"', '\\', xsink);
    if (*xsink) {
        return -1;
    }

    const QoreEncoding* enc = str->getEncoding();
    // The control characters are escaped in time linear in the length of the string (an escape written in place
    // moved the rest of the string each time, which took time quadratic in their number; qore#9240): the text is
    // walked once to count the bytes that the escapes add, the string grows to its final size (in a sandbox in steps
    // of a quarter, with a check after each), and the text is moved to its place from the back.  No second buffer is
    // made, so the peak memory is the output, as it was when each escape was written in place.  The text can be
    // moved from the back when every byte below 32 is a character of its own, which the walk checks for any
    // encoding: a multi-byte character with such a byte takes do_json_string_escape_in_place(), which walks the text
    // again from the start and escapes in place (no known encoding that reaches here has one: the wide encodings are
    // written in UTF-8 and converted, see json_needs_utf8())

    // iteration counter for periodic interrupt checks (sandbox only); the scan below is bounded
    // only by the length of the string being serialized, and each iteration does encoding-aware
    // character-length work, so it needs its own cancellation point
    unsigned iteration = 0;

    const char* buf = str->c_str();
    const qore_size_t end = str->size();
    // the position of the first control character (end if none), and the bytes that the escapes add
    qore_size_t first = end, extra = 0;

    // http://tools.ietf.org/html/rfc4627
    // encode all control characters in the string concatenated
    qore_size_t i = start;
    while (i < end) {
        if (sm && (++iteration % JSON_INTERRUPT_CHECK_INTERVAL) == 0) {
            if (qore_check_cancel(xsink, "serializing JSON string")) {
                return -1;
            }
        }
        // see if we have a single-byte character; do not try to look at bytes within multi-byte characters
        qore_size_t cl = q_get_char_len(enc, buf + i, end - i, xsink);
        if (*xsink)
            return -1;
        if (cl > 1) {
            // a byte below 32 in a multi-byte character is not escaped, so the text cannot be walked from the back
            for (qore_size_t j = 0; j < cl; ++j) {
                if (static_cast<unsigned char>(buf[i + j]) < 32) {
                    return do_json_string_escape_in_place(xsink, str, start, sm);
                }
            }
            i += cl;
            continue;
        }

        unsigned char c = static_cast<unsigned char>(buf[i]);
        if (c < 32) {
            if (first == end) {
                first = i;
            }
            // "\\X" is two characters, "\\uXXXX" six (see json_short_escape())
            extra += json_short_escape(c) ? 1 : 5;
        }
        ++i;
    }

    if (extra) {
        const qore_size_t total = end + extra;
        if (sm) {
            // the string grows by a quarter at a time, as it does when text is appended to it, with a check after
            // each step, so that the sandbox memory limit raises when the string passes it, not after a single
            // allocation of the final size (which is a quarter more than the output)
            qore_size_t size = end;
            while (size < total) {
                size += size / 4 + 16;
                if (size > total) {
                    size = total;
                }
                str->reserve(size);
                if (qore_check_cancel(xsink, "serializing JSON string")) {
                    return -1;
                }
            }
        } else {
            str->reserve(total);
        }
        // the buffer is owned and has room for "total" bytes after reserve(); the text from "first" on moves up
        // from the back, so each byte is read before the escapes that are written after it overwrite it
        char* p = const_cast<char*>(str->getBuffer());
        static const char hex[] = "0123456789abcdef";
        qore_size_t dst = total;
        // this pass is bounded only by the length of the string, as the scan above is, so it has its own cancellation
        // point, before either branch of the loop: a run of bytes that need no escape is as long as one that does
        unsigned reverse_iteration = 0;
        for (qore_size_t k = end; k > first;) {
            if (sm && (++reverse_iteration % JSON_INTERRUPT_CHECK_INTERVAL) == 0) {
#ifdef DEBUG
                json_dbg_reverse_pass_hook(sm, reverse_iteration / JSON_INTERRUPT_CHECK_INTERVAL);
#endif
                if (qore_check_cancel(xsink, "serializing JSON string")) {
                    // the text before "first" has not been touched: it is what the string keeps, with its terminator
                    // (the part from "first" on is partly moved and no longer text)
                    str->terminate(first);
                    return -1;
                }
            }
            unsigned char c = static_cast<unsigned char>(p[--k]);
            if (c >= 32) {
                p[--dst] = static_cast<char>(c);
                continue;
            }
            char letter = json_short_escape(c);
            if (letter) {
                p[--dst] = letter;
            } else {
                // "\\u00XX"
                p[--dst] = hex[c & 15];
                p[--dst] = hex[c >> 4];
                p[--dst] = '0';
                p[--dst] = '0';
                p[--dst] = 'u';
            }
            p[--dst] = '\\';
        }
        assert(dst == first);
        str->terminate(total);
    }

    str->concat('"');
    return 0;
}

static int do_json_string(ExceptionSink* xsink, QoreString* str, const QoreString* vstr, int format,
        QoreSandboxManager* sm) {
   TempEncodingHelper t(vstr, str->getEncoding(), xsink);
   if (*xsink)
      return -1;

   return do_json_string_intern(xsink, str, *t, format, sm);
}

static int do_json_value(QoreString* str, QoreValue v, int format, int depth, const JsonWriteLimits& limits,
        ExceptionSink* xsink) {
    QoreSandboxManager* sm = limits.sm;
    // a value read through the language unwraps itself, but walking a container gives the stored
    // representation, so a value assigned with ':=' or '@=' arrives here as the reference itself; the target of a
    // weak reference is read with a reference of its own, as another thread can free its list or hash while it is
    // written (qore#7231)
    ValueHolder target(xsink);
    switch (v.getType()) {
        case NT_WEAKREF:
        case NT_WEAKREF_HASH:
        case NT_WEAKREF_LIST:
            target = v.resolveIndirectRef();
            v = *target;
            break;
        default:
            // the target of an opaque reference is held by the container that holds the reference
            if (v.isOpaque()) {
                v = v.resolveIndirect();
            }
            break;
    }

    if (v.isNullOrNothing()) {
        str->concat("null");
        return 0;
    }

    qore_type_t vtype = v.getType();

    if (vtype == NT_LIST) {
        if (limits.check(depth, xsink)) {
            return -1;
        }
        return do_json_list(xsink, str, v.get<const QoreListNode>(), format, depth, limits);
    }

    if (vtype == NT_HASH) {
        if (limits.check(depth, xsink)) {
            return -1;
        }
        // each nested list or hash uses stack space
        if (q_check_stack(xsink)) {
            return -1;
        }
        const QoreHashNode* h = v.get<const QoreHashNode>();
        str->concat("{");
        ConstHashIterator hi(h);
        // Iteration counter for periodic interrupt checks (sandbox only)
        unsigned iteration = 0;
        while (hi.next()) {
            // Periodic interrupt check in sandbox mode
            if (sm && (++iteration % JSON_INTERRUPT_CHECK_INTERVAL) == 0) {
                if (qore_check_cancel(xsink, "serializing JSON object")) {
                    return -1;
                }
            }
            if (format != -1) {
                str->concat('\n');
                str->addch(' ', format + 2);
            }
            QoreString tmpkey(hi.getKey());
            if (do_json_string(xsink, str, &tmpkey, format, sm)) {
                return -1;
            }
            str->concat(':');
            if (format >= 0) {
                str->concat(' ');
            }
            // values are written directly to the output, so a deeply nested value is not copied at each level
            if (do_json_value(str, hi.get(), format == -1 ? format : format + 2, depth + 1, limits, xsink)) {
                return -1;
            }
            if (!hi.last()) {
                str->concat(",");
            }
        }
        if (!h->empty() && format >= 0) {
            str->concat('\n');
            str->addch(' ', format);
        }
        str->concat("}");
        return 0;
    }

    if (vtype == NT_STRING) {
        QoreStringNodeValueHelper s(v);
        return do_json_string(xsink, str, *s, format, sm);
    }

    if (vtype == NT_INT) {
        str->sprintf("%lld", v.getAsBigInt());
        return 0;
    }

    if (vtype == NT_FLOAT) {
        double f = v.getAsFloat();
        // check for nan, +/-inf and serialize as null
        if (std::isnan(f) || std::isinf(f)) {
            str->concat("null");
        } else {
            // Keep the integer spelling used by %.25g so that parse_json() still reads an int or number.
            // Otherwise use the shortest round-trip representation, independent of the locale (#10327).
            char buf[32];  // sign and up to 25 integer digits, or 17 significant digits and an exponent
            auto end = buf + sizeof(buf);
            auto result = std::abs(f) < 1e25 && std::trunc(f) == f
                ? std::to_chars(buf, end, f, std::chars_format::fixed, 0)
                : std::to_chars(buf, end, f);
            assert(result.ec == std::errc());
            str->concat(buf, result.ptr - buf);
        }
        return 0;
    }

    if (vtype == NT_NUMBER) {
        const QoreNumberNode* n = v.get<const QoreNumberNode>();
        if (!n->ordinary()) {
            str->concat("null");
        } else if (n->getDecimalString(*str, 0, -1, xsink)) {
            return -1;
        }
        return 0;
    }

    if (vtype == NT_BOOLEAN) {
        str->concat(v.getAsBool() ? "true" : "false");
        return 0;
    }

    if (vtype == NT_DATE) {
        const DateTimeNode* date = v.get<const DateTimeNode>();
        // ensure that all date/time values are reported in the current time zone
        // for simplicity's sake (particularly because json does not have a native date/time format)
        qore_tm info;
        date->getInfo(currentTZ(), info);

        // this will be serialized as a string
        str->concat('"');
        if (date->isRelative()) {
            str->concat('P');
            if (date->hasValue()) {
                if (info.year) {
                    str->sprintf("%dY", info.year);
                }
                if (info.month) {
                    str->sprintf("%dM", info.month);
                }
                if (info.day) {
                    str->sprintf("%dD", info.day);
                }

                bool has_t = false;
                if (info.hour) {
                    str->sprintf("T%dH", info.hour);
                    has_t = true;
                }
                if (info.minute) {
                    if (!has_t) {
                        str->concat('T');
                        has_t = true;
                    }
                    str->sprintf("%dM", info.minute);
                }
                if (info.second) {
                    if (!has_t) {
                        str->concat('T');
                        has_t = true;
                    }
                    str->sprintf("%dS", info.second);
                }
                if (info.us) {
                    if (!has_t) {
                        str->concat('T');
                        has_t = true;
                    }
                    str->sprintf("%du", info.us);
                }
            } else {
                str->concat("0D");
            }
        } else {
#ifndef SECS_PER_MINUTE
#define SECS_PER_MINUTE          60
#endif
#ifndef SECS_PER_HOUR
#define SECS_PER_HOUR            (SECS_PER_MINUTE * 60)
#endif
            // issue #2655 include a 'T' between the date and time as per ISO-8601
            str->sprintf("%04d-%02d-%02dT%02d:%02d:%02d.%06d", info.year, info.month, info.day, info.hour,
                info.minute, info.second, info.us);
            if (!info.utc_secs_east) {
                str->concat('Z');
            } else {
                // issue #2655 do not include a space before the UTC offset
                str->concat(info.utc_secs_east < 0 ? '-' : '+');
                if (info.utc_secs_east < 0) {
                    info.utc_secs_east = -info.utc_secs_east;
                }
                int h = info.utc_secs_east / SECS_PER_HOUR;
                // the remaining seconds after hours
                int r = info.utc_secs_east % SECS_PER_HOUR;
                // minutes
                int m = r / SECS_PER_MINUTE;
                // we have already output the hour sign above
                str->sprintf("%02d:%02d", h < 0 ? -h : h, m);
                // see if there are any seconds
                int s = info.utc_secs_east - h * SECS_PER_HOUR - m * SECS_PER_MINUTE;
                if (s) {
                    str->sprintf(":%02d", s);
                }
            }
        }
        str->concat('"');
        return 0;
    }

    if (vtype == NT_BINARY) {
        str->concat('\"');
        str->concatBase64(v.get<const BinaryNode>());
        str->concat('\"');
        return 0;
    }

    xsink->raiseException("JSON-SERIALIZATION-ERROR", "don't know how to serialize type '%s'", v.getFullTypeName());
    return -1;
}

QoreValue parse_json(const QoreString* str, ExceptionSink* xsink, const char* where, const char* what,
        int max_depth, bool has_option) {
    const QoreEncoding* enc = str->getEncoding();
    size_t skip = 0;
    if (str->size() >= 2) {
        const unsigned char* data = reinterpret_cast<const unsigned char*>(str->c_str());
        bool be = data[0] == 0xFE && data[1] == 0xFF;
        bool le = data[0] == 0xFF && data[1] == 0xFE;
        if (enc->isAsciiCompat()) {
            // in text in an encoding compatible with ASCII, the bytes of a UTF-16 byte order mark at the start are
            // skipped, as before; they are not checked
            if (be || le) {
                skip = 2;
            }
        } else if (enc == QCS_UTF16 && (be || le)) {
            // the byte order mark of text in the generic UTF-16 encoding gives its byte order
            enc = le ? QCS_UTF16LE : QCS_UTF16BE;
            skip = 2;
        }
    }
    // the text is valid in its encoding where it enters the program (qore#6604); the offset is that in the text
    qore_offset_t invalid = q_get_invalid_text_offset(enc, str->c_str() + skip, str->size() - skip);
    if (invalid >= 0) {
        xsink->raiseException("INVALID-ENCODING", "%s: the %s is not valid %s: invalid byte sequence at byte offset "
            QLLD, where, what, enc->getCode(), static_cast<int64>(invalid + skip));
        return QoreValue();
    }
    // the parser works on the bytes of the text: in a multi-byte encoding other than UTF-8, a byte of a character can
    // be an ASCII character (the second byte of Shift_JIS "ソ", 83 5C, is "\\"; UTF-16), so the text is converted
    TempEncodingHelper utf8;
    // the text after the bytes skipped, if any, when it is converted, in the encoding of its byte order
    QoreString rest(enc);
    if (enc != QCS_UTF8 && (enc->isMultiByte() || !enc->isAsciiCompat())) {
        // text in a multi-byte encoding other than UTF-8, in an encoding that is not compatible with ASCII (EBCDIC,
        // UTF-16, UTF-32) or in a stateful encoding (ISO-2022-JP, UTF-7)
        const QoreString* src = str;
        if (skip) {
            rest.concat(str->c_str() + skip, str->size() - skip);
            src = &rest;
        }
        if (!utf8.set(src, QCS_UTF8, xsink)) {
            return QoreValue();
        }
        str = *utf8;
        skip = 0;
    }

    int line_number = 1;
    const char* buf = str->c_str() + skip;
    // the end of the text: a NUL byte in the text is not its end (issue #6718)
    const char* end = str->c_str() + str->size();
    const unsigned char* data = reinterpret_cast<const unsigned char*>(buf);
    if (str->size() - skip >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) { // Skip UTF-8 BOM.
        buf += 3;
    }

    // nesting and interrupt limits of the governing sandbox; not a policy check
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::All);

    // ignore empty values; return NOTHIN in this case
    bool empty = false;
    int limit = json_get_nesting_limit(max_depth, smh.get());
    // for the text of an exception: how a caller that has the option can raise the limit
    const char* hint = has_option ? json_get_nesting_hint(limit, smh.get()) : nullptr;
    ValueHolder rv(get_json_value(buf, line_number, str->getEncoding(), empty, 0,
        limit, hint, smh.get(), xsink), xsink);
    // a value that is false, such as null, 0 or false, is checked too; so is an empty value: the text up to its end
    // is whitespace, and a NUL byte is not JSON whitespace (RFC 8259 section 2), so that the text after a NUL byte is
    // extra text as any other (issue #6718)
    if (!*xsink && buf < end) {
        // check for excess text after JSON data
        skip_whitespace(buf, line_number);
        if (buf < end) {
            xsink->raiseException("JSON-PARSE-ERROR", "extra text after JSON data on line %d", line_number);
            return QoreValue();
        }
    }
    return rv.release();
}

// returns true if JSON in the given encoding is written in UTF-8 and converted: the structure, the quotes and the
// escapes are written as ASCII bytes, which are not characters of an encoding that is not compatible with ASCII
// (QoreEncoding::isAsciiCompat(): UTF-16*, UTF-32*, UCS-2*, UCS-4, EBCDIC, the stateful encodings such as ISO-2022-JP
// and UTF-7, and Shift_JIS and the other double-byte encodings whose second bytes can be ASCII characters), where the
// text was not valid and its control characters were not escaped (qore#9494)
static bool json_needs_utf8(const QoreEncoding* enc) {
    return enc && enc != QCS_UTF8 && !enc->isAsciiCompat();
}

QoreStringNode* make_json(QoreValue data, int format, const QoreEncoding* enc, ExceptionSink* xsink, int max_depth,
        bool has_option) {
    if (json_needs_utf8(enc)) {
        QoreStringNodeHolder utf8(make_json(data, format, QCS_UTF8, xsink, max_depth, has_option));
        if (!utf8) {
            return nullptr;
        }
        // the UTF-8 text grows in steps with sandbox checks; the converted text is allocated at once (in UTF-32 up to
        // four times the size of the UTF-8 text), as by convert_encoding()
        return utf8->convertEncoding(enc, xsink);
    }
    QoreStringNodeHolder str(new QoreStringNode(enc ? enc : QCS_UTF8));
    // nesting and interrupt limits of the governing sandbox; not a policy check
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::All);
    JsonWriteLimits limits(smh.get(), max_depth, has_option);
    if (do_json_value(*str, data, format & JGF_ADD_FORMATTING ? 0 : -1, 0, limits, xsink)) {
        return nullptr;
    }
    return str.release();
}

int json_serialize_value(QoreString& str, QoreValue data, int indent, ExceptionSink* xsink, int depth,
        int max_depth) {
    if (json_needs_utf8(str.getEncoding())) {
        // written in UTF-8 and converted (qore#9494)
        QoreString utf8(QCS_UTF8);
        if (json_serialize_value(utf8, data, indent, xsink, depth, max_depth)) {
            return -1;
        }
        str.concat(&utf8, xsink);
        return *xsink ? -1 : 0;
    }
    // nesting and interrupt limits of the governing sandbox; not a policy check
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::All);
    JsonWriteLimits limits(smh.get(), max_depth);
    size_t start = str.size();
    if (do_json_value(&str, data, indent, depth, limits, xsink)) {
        // the caller's string does not keep a part of the value
        str.terminate(start);
        return -1;
    }
    return 0;
}

int json_serialize_list(QoreString& str, const QoreListNode* l, int indent, ExceptionSink* xsink,
        unsigned offset, int depth, int max_depth) {
    assert(l);
    if (json_needs_utf8(str.getEncoding())) {
        // written in UTF-8 and converted (qore#9494)
        QoreString utf8(QCS_UTF8);
        if (json_serialize_list(utf8, l, indent, xsink, offset, depth, max_depth)) {
            return -1;
        }
        str.concat(&utf8, xsink);
        return *xsink ? -1 : 0;
    }
    // nesting and interrupt limits of the governing sandbox; not a policy check
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::All);
    JsonWriteLimits limits(smh.get(), max_depth);
    size_t start = str.size();
    if (limits.check(depth, xsink) || do_json_list(xsink, &str, l, indent, depth, limits, offset)) {
        // the caller's string does not keep a part of the list
        str.terminate(start);
        return -1;
    }
    return 0;
}
