/*
    QoreRegexSubst.cpp

    regular expression substitution node definition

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

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#include <qore/Qore.h>
#include "qore/intern/QoreRegexSubst.h"
#include "qore/intern/qore_encoding_private.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/qore_string_private.h"

#include <cctype>
#include <cstdlib>
#include <strings.h>

// constructor used when parsing
QoreRegexSubst::QoreRegexSubst()
        : QoreRegexBase(new QoreString(QCS_UTF8)), newstr(new QoreString(QCS_UTF8)) {
    //printd(5, "QoreRegexSubst::QoreRegexSubst() this=%p\n", this);
}

// constructor when used at run-time
QoreRegexSubst::QoreRegexSubst(const QoreString* pstr, int opts, ExceptionSink *xsink)
        : QoreRegexBase(PCRE2_UTF | (int)opts) {
    if (check_re_options(opts)) {
        xsink->raiseException("REGEX-OPTION-ERROR", "%d contains invalid option bits", opts);
    } else {
        options |= opts;
    }

    parseRT(pstr, xsink);
}

QoreRegexSubst::QoreRegexSubst(const char* pstr, int opts, ExceptionSink *xsink)
        : QoreRegexBase(PCRE2_UTF | (int)opts) {
    if (check_re_options(opts)) {
        xsink->raiseException("REGEX-OPTION-ERROR", "%d contains invalid option bits", opts);
    } else {
        options |= opts;
    }

    parseRT(pstr, xsink);
}

QoreRegexSubst::QoreRegexSubst(CachedTag, const QoreString* pstr, int opts, size_t subject_len,
        ExceptionSink* xsink)
        : QoreRegexBase(PCRE2_UTF | (int)opts) {
    if (check_re_options(opts)) {
        xsink->raiseException("REGEX-OPTION-ERROR", "%d contains invalid option bits", opts);
        return;
    }
    options |= opts;
    TempEncodingHelper t(pstr, QCS_UTF8, xsink);
    if (*xsink) {
        return;
    }
    cached_entry = getCachedRegex(t->c_str(), t->size(), options, subject_len, xsink);
    if (cached_entry) {
        p = cached_entry->p;
        jit_deferred = cached_entry->jit_deferred;
    }
}

QoreRegexSubst::~QoreRegexSubst() {
    //printd(5, "QoreRegexSubst::~QoreRegexSubst() this=%p\n", this);
    delete newstr;
}

void QoreRegexSubst::concatSource(char c) {
    str->concat(c);
}

void QoreRegexSubst::concatTarget(char c) {
    newstr->concat(c);
}

// returns 0 for OK, -1 if parse error raised
int QoreRegexSubst::parseRT(const QoreString* pstr, ExceptionSink* xsink) {
    // convert to UTF-8 if necessary
    TempEncodingHelper t(pstr, QCS_UTF8, xsink);
    if (*xsink) {
        return -1;
    }
    return parseRT(t->c_str(), t->size(), xsink);
}

// returns 0 for OK, -1 if parse error raised
int QoreRegexSubst::parseRT(const char* pstr, ExceptionSink* xsink) {
    return parseRT(pstr, strlen(pstr), xsink);
}

int QoreRegexSubst::parseRT(const char* pstr, size_t len, ExceptionSink* xsink) {
    int errorcode;
    PCRE2_SIZE eo;

    //printd(5, "QoreRegexSubst::parseRT(%s) this: %p\n", t->c_str(), this);

    // \C matches one byte, which can be part of a character, and so gives a string that is not valid UTF-8: it is
    // refused when the pattern is compiled (qore#6554)
    bool can_jit = canJitCompile(pstr, len);
    uint32_t compile_opts = options | PCRE2_NEVER_BACKSLASH_C | qore_pcre2_compile_options();
    if (!can_jit) {
        // Patterns that run on PCRE2's interpreter need PCRE2_USE_OFFSET_LIMIT so qore_pcre2_interpreter_match()
        // stays linear on subjects >= 5,000,000 bytes (qore#8508, qore#9660).
        compile_opts |= PCRE2_USE_OFFSET_LIMIT;
    }
    p = pcre2_compile(reinterpret_cast<PCRE2_SPTR8>(pstr), len, compile_opts, &errorcode, &eo, nullptr);
    if (!p) {
        PCRE2_UCHAR buffer[qore_pcre2_errorbuf_size];
        pcre2_get_error_message(errorcode, buffer, sizeof(buffer));
        //printd(5, "QoreRegex::parse() error parsing '%s': %s", pattern, (char* )err);
        xsink->raiseException("REGEX-COMPILATION-ERROR", "Regular expression compilation failed at %lu ('%s'): %s",
            eo, pstr, buffer);
        return -1;
    }
    limited.set(pstr, len, compile_opts, can_jit);
    if (can_jit) {
        compileJitNow();
    }
    return 0;
}

int QoreRegexSubst::parse() {
    //printd(5, "QoreRegexSubst() this=%p: str='%s', divider=%d\n", this, str->c_str(), divider);
    ExceptionSink xsink;
    savePattern();
    parseRT(str, &xsink);
    if (xsink.isEvent()) {
        qore_program_private::addParseException(getProgram(), xsink);
        return -1;
    }

    //printd(5, "QoreRegexSubst::parse() this=%p: pstr=%s, newstr=%s, global=%s\n", this, pstr->c_str(), newstr->c_str(), global ? "true" : "false");

    delete str;
    str = nullptr;
    return 0;
}

// case conversion mode for \U, \L, \u, \l, \E in replacement strings
enum CaseMode { CM_NONE, CM_UPPER, CM_LOWER };

// helper: apply case conversion to a string and concatenate to output
static void concat_case(ExceptionSink& xsink, QoreString* cstr, const char* text, size_t len,
        CaseMode case_mode, bool& next_upper, bool& next_lower) {
    if (!len) {
        return;
    }
    if (case_mode == CM_NONE && !next_upper && !next_lower) {
        cstr->concat(text, len);
        return;
    }

    QoreString src(text, len, QCS_UTF8);
    if (next_upper || next_lower) {
        // \u or \l: apply to first character only, pass rest through with current case_mode
        unsigned first_len;
        src.getUnicodePointFromBytePos(0, first_len, &xsink);
        if (xsink) {
            return;
        }
        QoreString first_char(text, first_len, QCS_UTF8);
        QoreString tmp(QCS_UTF8);
        if (next_upper) {
            do_toupper(tmp, first_char, &xsink);
        } else {
            do_tolower(tmp, first_char, &xsink);
        }
        if (!xsink) {
            cstr->concat(tmp.c_str(), tmp.size());
        }
        next_upper = false;
        next_lower = false;
        // apply ongoing case_mode to remainder
        if (first_len < len) {
            bool nu = false, nl = false;
            concat_case(xsink, cstr, text + first_len, len - first_len, case_mode, nu, nl);
        }
        return;
    }

    // \U or \L mode: convert entire text
    QoreString tmp(QCS_UTF8);
    if (case_mode == CM_UPPER) {
        do_toupper(tmp, src, &xsink);
    } else {
        do_tolower(tmp, src, &xsink);
    }
    if (!xsink) {
        cstr->concat(tmp.c_str(), tmp.size());
    }
}

// helper: apply case conversion to a single char and concatenate
static void concat_case_char(ExceptionSink& xsink, QoreString* cstr, char ch,
        CaseMode case_mode, bool& next_upper, bool& next_lower) {
    concat_case(xsink, cstr, &ch, 1, case_mode, next_upper, next_lower);
}

// static function
int QoreRegexSubst::concat(ExceptionSink& xsink, QoreString* cstr, PCRE2_SIZE* ovector, int olen, const char* ptr,
        size_t len, const char* target, int rc, const QoreEncoding* result_encoding) {
    CaseMode case_mode = CM_NONE;
    bool next_upper = false;
    bool next_lower = false;

    const char* end = ptr + len;
    unsigned iterations = 0;
    while (ptr < end) {
        if (!(iterations++ % 100) && qore_check_cancel(&xsink, "regular expression replacement")) {
            return -1;
        }
        if (*ptr == '\\') {
            ++ptr;
            if (end - ptr >= 3 && isoctaldigit(*ptr) && isoctaldigit(*(ptr + 1)) && isoctaldigit(*(ptr + 2))) {
                // Consecutive octal escapes are bytes in the subject's resolved byte order
                // (for an LE-BOM generic UTF-16/UTF-32 subject, decoded as LE while the result is written BE).
                QoreString bytes(result_encoding);
                do {
                    unsigned val = (*ptr - '0') * 64 + (ptr[1] - '0') * 8 + (ptr[2] - '0');
                    if (val > 255) {
                        xsink.raiseException("REGEX-OCTAL-ERROR", "octal constant \\%c%c%c is too large "
                            "(decimal %u; must be < 256)", *ptr, ptr[1], ptr[2], val);
                        return -1;
                    }
                    bytes.concat(static_cast<char>(val));
                    ptr += 3;
                    if (end - ptr < 4 || *ptr != '\\' || !isoctaldigit(ptr[1]) || !isoctaldigit(ptr[2])
                            || !isoctaldigit(ptr[3])) {
                        break;
                    }
                    if (!(iterations++ % 100) && qore_check_cancel(&xsink, "regular expression replacement")) {
                        return -1;
                    }
                    ++ptr;
                } while (true);
                if (result_encoding == QCS_UTF8) {
                    concat_case(xsink, cstr, bytes.c_str(), bytes.size(), case_mode, next_upper, next_lower);
                } else {
                    QoreString utf8(QCS_UTF8);
                    // Convert directly without QoreString::convertEncoding()'s leading U+FEFF stripping,
                    // since octal escape bytes can be a literal U+FEFF inserted into the result (qore#9027).
                    if (qore_string_private::convert_encoding_intern(bytes.c_str(), bytes.size(), result_encoding,
                            utf8, QCS_UTF8, &xsink)) {
                        return -1;
                    }
                    concat_case(xsink, cstr, utf8.c_str(), utf8.size(), case_mode, next_upper, next_lower);
                }
            } else if (*(ptr) == '\\' || *(ptr) == '$') {
                concat_case_char(xsink, cstr, *(ptr++), case_mode, next_upper, next_lower);
            } else if (*ptr == 'a') {
                concat_case_char(xsink, cstr, (char)7, case_mode, next_upper, next_lower);
                ++ptr;
            } else if (*ptr == 'b') {
                concat_case_char(xsink, cstr, (char)8, case_mode, next_upper, next_lower);
                ++ptr;
            } else if (*ptr == 'e') {
                concat_case_char(xsink, cstr, (char)27, case_mode, next_upper, next_lower);
                ++ptr;
            } else if (*ptr == 'f') {
                concat_case_char(xsink, cstr, (char)12, case_mode, next_upper, next_lower);
                ++ptr;
            } else if (*ptr == 'n') {
                concat_case_char(xsink, cstr, (char)10, case_mode, next_upper, next_lower);
                ++ptr;
            } else if (*ptr == 'r') {
                concat_case_char(xsink, cstr, (char)13, case_mode, next_upper, next_lower);
                ++ptr;
            } else if (*ptr == 't') {
                concat_case_char(xsink, cstr, (char)9, case_mode, next_upper, next_lower);
                ++ptr;
            } else if (*ptr == 'v') {
                concat_case_char(xsink, cstr, (char)11, case_mode, next_upper, next_lower);
                ++ptr;
            } else if (*ptr == 'U') {
                // \U = uppercase until \E
                case_mode = CM_UPPER;
                ++ptr;
            } else if (*ptr == 'L') {
                // \L = lowercase until \E
                case_mode = CM_LOWER;
                ++ptr;
            } else if (*ptr == 'u') {
                // \u = uppercase next character
                next_upper = true;
                next_lower = false;
                ++ptr;
            } else if (*ptr == 'l') {
                // \l = lowercase next character
                next_lower = true;
                next_upper = false;
                ++ptr;
            } else if (*ptr == 'E') {
                // \E = end case conversion
                case_mode = CM_NONE;
                ++ptr;
            } else {
                cstr->concat('\\');
            }
        } else if (*ptr == '$' && ptr + 1 < end && qore_isdigit(ptr[1])) {
            int num = 0;
            ++ptr;
            do {
                if (!(iterations++ % 100) && qore_check_cancel(&xsink, "regular expression replacement")) {
                    return -1;
                }
                // Stop accumulating once the reference cannot fit the capture vector.
                if (num < olen) {
                    num = num * 10 + (*ptr - '0');
                }
                ++ptr;
            } while (ptr < end && qore_isdigit(*ptr));
            int pos = num * 2;
            if (pos >= 0 && pos < olen && num < rc && ovector[pos] != -1) {
                concat_case(xsink, cstr, target + ovector[pos], ovector[pos + 1] - ovector[pos],
                    case_mode, next_upper, next_lower);
            }
        } else {
            size_t char_len = 1;
            if (static_cast<unsigned char>(*ptr) >= 0x80 && (case_mode != CM_NONE || next_upper || next_lower)) {
                char_len = q_get_char_len(QCS_UTF8, ptr, end - ptr, &xsink);
                if (xsink) {
                    return -1;
                }
            }
            concat_case(xsink, cstr, ptr, char_len, case_mode, next_upper, next_lower);
            ptr += char_len;
        }
        if (xsink) {
            return -1;
        }
    }
    return 0;
}

#define SUBST_OVECSIZE 30
#define SUBST_LASTELEM 20
// called directly for run-time evaluation
QoreStringNode* QoreRegexSubst::exec(const QoreString* target, const QoreString* nstr, ExceptionSink* xsink) const {
    if (checkCompiled(xsink)) {
        return nullptr;
    }

    TempEncodingHelper t(target, QCS_UTF8, xsink);
    if (*xsink) {
        return nullptr;
    }
    const char* subject = t->c_str();
    const size_t subject_len = t->size();
    const QoreEncoding* subject_encoding = t.is_temp() ? target->getEncoding() : QCS_UTF8;
    // Octal escapes in the replacement insert bytes into the middle of the result; for a generic UTF-16/UTF-32
    // subject, tag those bytes with the subject's explicit byte order (from a leading BOM if present, else
    // big-endian) so converting them to UTF-8 does not treat a leading U+FEFF or U+FFFE as a BOM (qore#9027).
    const QoreEncoding* octal_encoding = subject_encoding;
    if (t.is_temp()) {
        const qore_encoding_private* ep = qore_encoding_private::get(*subject_encoding);
        if (ep->isGenericUnicode()) {
            size_t bom_len = 0;
            const QoreEncoding* bom_enc = ep->getBomEncoding(subject_encoding, target->c_str(), target->size(),
                bom_len);
            octal_encoding = bom_enc ? bom_enc : ep->getFragmentEncoding(subject_encoding);
        }
    }

    SimpleRefHolder<QoreStringNode> tstr(new QoreStringNode(nullptr, QCS_UTF8));

    TempEncodingHelper replacement;
    // the end of the last match: the subject is copied to the result from there
    PCRE2_SIZE copied = 0;
    bool matched = false;

    pcre2_match_data* md = pcre2_match_data_create_from_pattern(p, nullptr);
    ON_BLOCK_EXIT(pcre2_match_data_free, md);

    // the matches as PCRE2's global match loop finds them, as for the other regular expression functions: a global
    // substitution also replaces empty matches, also at the end of the subject (qore#8957); the first match checks
    // the subject for valid UTF-8 (a subject that is not is not given back unchanged as if nothing matched,
    // qore#6553), and the others do not check it again
    QoreRegexGlobalMatch matches(*this, subject, subject_len, md,
        jit_deferred ? const_cast<QoreRegexSubst*>(this) : nullptr);
    matches.setOneCall();
    while (true) {
        // a global substitution over a large subject can iterate many times; stay cancellable
        if (qore_check_cancel(xsink, "regular expression substitution")) {
            return nullptr;
        }

        int rc = matches.next(xsink);
        if (rc < 0) {
            assert(*xsink);
            return nullptr;
        }
        if (!rc) {
            break;
        }
        matched = true;

        PCRE2_SIZE* ovector = pcre2_get_ovector_pointer(md);
        // a match does not start before the end of the previous one (see QoreRegexGlobalMatch::next())
        assert(ovector[0] >= copied && ovector[1] >= ovector[0]);
        if (ovector[0] > copied) {
            tstr->concat(subject + copied, ovector[0] - copied);
        }

        // The replacement and captured bytes share PCRE2's UTF-8 working encoding.
        if (nstr && !replacement && !replacement.set(nstr, QCS_UTF8, xsink)) {
            return nullptr;
        }
        if (concat(*xsink, *tstr, ovector, SUBST_LASTELEM, replacement ? replacement->c_str() : "",
                replacement ? replacement->size() : 0, subject, rc, octal_encoding)) {
            assert(*xsink);
            return nullptr;
        }

        copied = ovector[1];

        if (!global) {
            break;
        }
    }

    if (!matched) {
        // Preserve the exact input bytes, including redundant shift sequences in a stateful encoding.
        return new QoreStringNode(*target);
    }
    tstr->concat(subject + copied, subject_len - copied);

    //printd(5, "QoreRegexSubst::exec() this=%p: returning '%s'\n", this, tstr->c_str());
    return qore_regex_subject_result(tstr.release(), subject_encoding, xsink);
}

// called for run-time evaluation of parse-time-created objects
QoreStringNode* QoreRegexSubst::exec(const QoreString* target, ExceptionSink* xsink) const {
    return exec(target, newstr, xsink);
}

QoreStringNode* QoreRegexSubst::execWithCallback(const QoreString* target,
        const ResolvedCallReferenceNode* callback, ExceptionSink* xsink) const {
    if (checkCompiled(xsink)) {
        return nullptr;
    }

    TempEncodingHelper t(target, QCS_UTF8, xsink);
    if (*xsink) {
        return nullptr;
    }
    const char* subject = t->c_str();
    const size_t subject_len = t->size();
    const QoreEncoding* subject_encoding = t.is_temp() ? target->getEncoding() : QCS_UTF8;

    // get named capture group info
    uint32_t namecount = 0;
    uint32_t name_entry_size = 0;
    PCRE2_SPTR nametable = nullptr;
    pcre2_pattern_info(p, PCRE2_INFO_NAMECOUNT, &namecount);
    if (namecount) {
        pcre2_pattern_info(p, PCRE2_INFO_NAMEENTRYSIZE, &name_entry_size);
        pcre2_pattern_info(p, PCRE2_INFO_NAMETABLE, &nametable);
    }

    SimpleRefHolder<QoreStringNode> tstr(new QoreStringNode(nullptr, QCS_UTF8));
    // the end of the last match: the subject is copied to the result from there
    PCRE2_SIZE copied = 0;
    bool matched = false;

    pcre2_match_data* md = pcre2_match_data_create_from_pattern(p, nullptr);
    ON_BLOCK_EXIT(pcre2_match_data_free, md);

    // the matches as in exec(): PCRE2's global match loop (qore#8957)
    QoreRegexGlobalMatch matches(*this, subject, subject_len, md,
        jit_deferred ? const_cast<QoreRegexSubst*>(this) : nullptr);
    matches.setOneCall();
    while (true) {
        // a global substitution over a large subject can iterate many times; stay cancellable
        if (qore_check_cancel(xsink, "regular expression substitution with callback")) {
            return nullptr;
        }

        int rc = matches.next(xsink);
        if (rc < 0) {
            assert(*xsink);
            return nullptr;
        }
        if (!rc) {
            break;
        }
        matched = true;

        PCRE2_SIZE* ovector = pcre2_get_ovector_pointer(md);
        // a match does not start before the end of the previous one (see QoreRegexGlobalMatch::next())
        assert(ovector[0] >= copied && ovector[1] >= ovector[0]);

        // copy text before match
        if (ovector[0] > copied) {
            tstr->concat(subject + copied, ovector[0] - copied);
        }

        // build RegexMatchInfo hash for callback
        ReferenceHolder<QoreHashNode> match_info(new QoreHashNode(hashdeclRegexMatchInfo, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }

        match_info->setKeyValue("match", qore_regex_capture(subject + ovector[0],
            ovector[1] - ovector[0], subject_encoding, xsink), xsink);
        match_info->setKeyValue("offset", static_cast<int64>(ovector[0]), xsink);
        match_info->setKeyValue("length", static_cast<int64>(ovector[1] - ovector[0]), xsink);

        // captured groups
        if (rc > 1) {
            ReferenceHolder<QoreListNode> groups(new QoreListNode(stringOrNothingTypeInfo), xsink);
            for (int x = 1; x < rc; ++x) {
                int pos = x * 2;
                if (ovector[pos] == (PCRE2_SIZE)-1) {
                    groups->push(QoreValue(), xsink);
                } else {
                    groups->push(qore_regex_capture(subject + ovector[pos],
                        ovector[pos + 1] - ovector[pos], subject_encoding, xsink), xsink);
                }
            }
            match_info->setKeyValue("groups", groups.release(), xsink);
        }

        // named groups
        if (namecount) {
            ReferenceHolder<QoreHashNode> named(new QoreHashNode(stringOrNothingTypeInfo), xsink);
            PCRE2_SPTR tabptr = nametable;
            for (uint32_t i = 0; i < namecount; ++i) {
                int n = (tabptr[0] << 8) | tabptr[1];
                const char* name = reinterpret_cast<const char*>(tabptr + 2);
                if (n < rc && ovector[2 * n] != (PCRE2_SIZE)-1) {
                    qore_regex_set_named_capture(**named, name, qore_regex_capture(subject + ovector[2 * n],
                        ovector[2 * n + 1] - ovector[2 * n], subject_encoding, xsink), xsink);
                } else {
                    qore_regex_set_named_capture(**named, name, QoreValue(), xsink);
                }
                if (*xsink) {
                    return nullptr;
                }
                tabptr += name_entry_size;
            }
            match_info->setKeyValue("named_groups", named.release(), xsink);
        }

        if (*xsink) {
            return nullptr;
        }

        // call the callback
        ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
        args->push(match_info.release(), xsink);
        ValueHolder rv(const_cast<ResolvedCallReferenceNode*>(callback)->invoke(*args, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }

        // use the callback's return value as the replacement
        QoreStringValueHelper replacement(*rv);
        tstr->concat(*replacement, xsink);
        if (*xsink) {
            return nullptr;
        }

        copied = ovector[1];

        if (!global) {
            break;
        }
    }

    if (!matched) {
        // Preserve the exact input bytes, including redundant shift sequences in a stateful encoding.
        return new QoreStringNode(*target);
    }
    tstr->concat(subject + copied, subject_len - copied);

    return qore_regex_subject_result(tstr.release(), subject_encoding, xsink);
}

void QoreRegexSubst::setGlobal() {
    global = true;
}

QoreString* QoreRegexSubst::getPattern() const {
    return str;
}
