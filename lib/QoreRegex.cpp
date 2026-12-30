/* -*-indent-tabs-mode: nil -*- */
/*
    QoreRegex.cpp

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
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreValueExceptionOps.h"

#include <cstring>
#include <memory>

QoreStringNode* qore_regex_subject_result(QoreStringNode* utf8, const QoreEncoding* encoding, ExceptionSink* xsink) {
    if (encoding == QCS_UTF8) {
        return utf8;
    }
    // the conversion tags the result by the rule of every part of a string (qore#9024, qore#8762)
    SimpleRefHolder<QoreStringNode> value(utf8);
    return value->convertEncoding(encoding, xsink);
}

QoreStringNode* qore_regex_capture(const char* bytes, size_t len, const QoreEncoding* encoding, ExceptionSink* xsink) {
    return qore_regex_subject_result(new QoreStringNode(bytes, len, QCS_UTF8), encoding, xsink);
}

void qore_regex_set_named_capture(QoreHashNode& groups, const char* utf8_name, QoreValue value, ExceptionSink* xsink) {
    if (QCS_DEFAULT == QCS_UTF8) {
        groups.setKeyValue(utf8_name, value, xsink);
    } else {
        groups.setKeyValue(QoreString(utf8_name, QCS_UTF8), value, xsink);
    }
}

QoreRegex::QoreRegex() : QoreRegexBase(new QoreString(QCS_UTF8)) {
}

QoreRegex::QoreRegex(const QoreString& s, int64 opts, ExceptionSink* xsink, JitPolicy jit_policy)
        : QoreRegexBase(PCRE2_UTF | (int)opts),
          global(opts & QRE_GLOBAL ? true : false) {
    if (check_re_options(options)) {
        xsink->raiseException("REGEX-OPTION-ERROR", QLLD " contains invalid option bits", opts);
        options = 0;
    }
    setPatternCache(s.c_str(), s.size());  // preserve pattern (including embedded NULs) for serialization
    parseRT(&s, xsink, jit_policy);
}

QoreRegex::QoreRegex(const char* s, int64 opts, ExceptionSink* xsink) : QoreRegexBase(PCRE2_UTF | (int)opts),
        global(opts & QRE_GLOBAL ? true : false) {
    if (check_re_options(options)) {
        xsink->raiseException("REGEX-OPTION-ERROR", QLLD " contains invalid option bits", opts);
        options = 0;
    }
    if (s) {
        setPatternCache(s);  // preserve pattern for AOT serialization
    }
    parseRT(s, xsink);
}

QoreRegex::QoreRegex(CachedTag, const QoreString& s, int64 opts, size_t subject_len, ExceptionSink* xsink)
        : QoreRegexBase(PCRE2_UTF | (int)opts),
          global(opts & QRE_GLOBAL ? true : false) {
    if (check_re_options(options)) {
        xsink->raiseException("REGEX-OPTION-ERROR", QLLD " contains invalid option bits", opts);
        options = 0;
        return;
    }
    TempEncodingHelper t(&s, QCS_UTF8, xsink);
    if (*xsink) {
        return;
    }
    cached_entry = getCachedRegex(t->c_str(), t->size(), options, subject_len, xsink);
    if (cached_entry) {
        p = cached_entry->p;
        jit_deferred = cached_entry->jit_deferred;
    }
}

QoreRegex::~QoreRegex() {
}

void QoreRegex::concat(char c) {
   str->concat(c);
}

void QoreRegex::parseRT(const QoreString* pattern, ExceptionSink* xsink, JitPolicy jit_policy) {
    // convert to UTF-8 if necessary
    TempEncodingHelper t(pattern, QCS_UTF8, xsink);
    if (*xsink) {
        return;
    }

    parseRT(t->c_str(), t->size(), xsink, jit_policy);
}

void QoreRegex::parseRT(const char* pattern, ExceptionSink* xsink, JitPolicy jit_policy) {
    parseRT(pattern, pattern ? std::strlen(pattern) : 0, xsink, jit_policy);
}

void QoreRegex::parseRT(const char* pattern, size_t pat_len, ExceptionSink* xsink, JitPolicy jit_policy) {
    int errorcode;
    PCRE2_SIZE eo;

    //printd(5, "QoreRegex::parseRT(%s) this=%p\n", t->c_str(), this);

    // \C matches one byte, which can be part of a character, and so gives a string that is not valid UTF-8: it is
    // refused when the pattern is compiled (qore#6554)
    bool can_jit = jit_policy != JitPolicy::Disabled && canJitCompile(pattern, pat_len);
    uint32_t compile_opts = options | PCRE2_NEVER_BACKSLASH_C | qore_pcre2_compile_options();
    if (!can_jit) {
        // Patterns that run on PCRE2's interpreter (such as those with backtracking control verbs) need
        // PCRE2_USE_OFFSET_LIMIT so qore_pcre2_interpreter_match() stays linear on subjects >= 5,000,000 bytes
        // (qore#8508, qore#9660).
        compile_opts |= PCRE2_USE_OFFSET_LIMIT;
    }
    p = pcre2_compile(reinterpret_cast<PCRE2_SPTR8>(pattern), pat_len,
        compile_opts, &errorcode, &eo, nullptr);
    if (!p) {
        PCRE2_UCHAR buffer[qore_pcre2_errorbuf_size];
        pcre2_get_error_message(errorcode, buffer, sizeof(buffer));
        //printd(5, "QoreRegex::parse() error parsing '%s': %s", pattern, (char* )err);
        xsink->raiseException("REGEX-COMPILATION-ERROR", "Regular expression compilation failed at %lu ('%s'): %s",
            eo, pattern, buffer);
        return;
    }
    limited.set(pattern, pat_len, compile_opts, can_jit);
    if (!can_jit) {
        return;
    }
    if (jit_policy == JitPolicy::Upfront || patternRequiresUpfrontJit(pattern, pat_len)) {
        compileJitNow();
    } else {
        jit_deferred = true;
    }
}

void QoreRegex::parse(q_get_loc_t get_loc) {
    ExceptionSink xsink;
    savePattern();
    parseRT(str, &xsink);
    delete str;
    str = nullptr;
    if (xsink.isEvent()) {
        // override the exception location with the real parse location in case of an error
        qore_exception_sink_ops(xsink).overrideLocation(*get_loc());
        qore_program_private::addParseException(getProgram(), xsink);
    }
}

bool QoreRegex::exec(const QoreString* target, ExceptionSink* xsink) const {
    TempEncodingHelper t(target, QCS_UTF8, xsink);
    if (!t)
        return false;

    return exec(t->c_str(), t->strlen(), xsink);
}

bool QoreRegex::exec(const char* str, size_t len) const {
    // internal callers matching short identifiers (ex: namespace and class name filters) have no
    // exception sink; a resource-limit failure can only mean "no match" for them
    return exec(str, len, nullptr);
}

bool QoreRegex::exec(const char* str, size_t len, ExceptionSink* xsink) const {
    if (checkCompiled(xsink)) {
        return false;
    }

    // the PCRE docs say that if we don't send an ovector here the library may have to malloc
    // memory, so, even though we don't need the results, we include the vector to avoid
    // extraneous malloc()s

    pcre2_match_data* md = pcre2_match_data_create_from_pattern(p, nullptr);
    ON_BLOCK_EXIT(pcre2_match_data_free, md);

    int rc = qore_regex_match(*this, reinterpret_cast<PCRE2_SPTR8>(str), len, 0, 0, md, nullptr, xsink);
    // rc == 0 means the ovector was not large enough, which should not happen when using
    // pcre2_match_data_create_from_pattern()
    assert(rc);
    //printd(5, "QoreRegex::exec(%s) this: %p pre_exec() rc=%d\n", str, this, rc);
    if (rc < 1) {
        if (jit_deferred && (rc == PCRE2_ERROR_MATCHLIMIT || rc == PCRE2_ERROR_DEPTHLIMIT
                || rc == PCRE2_ERROR_HEAPLIMIT || rc == PCRE2_ERROR_RECURSELOOP)) {
            if (const_cast<QoreRegex*>(this)->jitCompileDeferred()) {
                rc = qore_regex_match(*this, reinterpret_cast<PCRE2_SPTR8>(str), len, 0, PCRE2_NO_UTF_CHECK, md,
                    nullptr, xsink);
                assert(rc);
                if (rc >= 1) {
                    return true;
                }
            }
        }
        qore_pcre2_check_match_error(rc, xsink, str, len);
        return false;
    }
    return true;
}

// return type: *list<*string>
QoreListNode* QoreRegex::extractSubstrings(const QoreString* target, ExceptionSink* xsink) const {
    if (checkCompiled(xsink)) {
        return nullptr;
    }

    TempEncodingHelper t(target, QCS_UTF8, xsink);
    if (!t) {
        return nullptr;
    }
    const char* subject = t->c_str();
    const size_t subject_len = t->size();
    const QoreEncoding* subject_encoding = t.is_temp() ? target->getEncoding() : QCS_UTF8;

    uint32_t capture_count = 0;
    pcre2_pattern_info(p, PCRE2_INFO_CAPTURECOUNT, &capture_count);

    ReferenceHolder<QoreListNode> l(xsink);

    pcre2_match_data* md = pcre2_match_data_create_from_pattern(p, nullptr);
    ON_BLOCK_EXIT(pcre2_match_data_free, md);

    // the matches as PCRE2's global match loop finds them, also at the end of the subject (qore#8957)
    QoreRegexGlobalMatch matches(*this, subject, subject_len, md,
        jit_deferred ? const_cast<QoreRegex*>(this) : nullptr);
    matches.setOneCall();
    while (true) {
        // a global match over a large subject can iterate many times; stay cancellable
        if (qore_check_cancel(xsink, "regular expression match")) {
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

        const PCRE2_SIZE* ovector = pcre2_get_ovector_pointer(md);

        // a global match adds an element for each group of the pattern for every match, NOTHING for a group that
        // the match does not set (also one after the last group it sets, where rc ends), so that the elements of a
        // match are always at the same offsets of the list (qore#8957); a single match adds those up to the last
        // group that it sets
        const int groups = global ? static_cast<int>(capture_count) : rc - 1;
        for (int x = 1; x <= groups; ++x) {
            int pos = x * 2;
            if (!l) {
                l = new QoreListNode(stringOrNothingTypeInfo);
            }
            if (x >= rc || ovector[pos] == PCRE2_UNSET) {
                l->push(QoreValue(), xsink);
                continue;
            }
            QoreStringNode* tstr = qore_regex_capture(subject + ovector[pos], ovector[pos + 1] - ovector[pos],
                subject_encoding, xsink);
            if (!tstr) {
                return nullptr;
            }
            l->push(tstr, xsink);
        }

        if (!global || !capture_count) {
            break;
        }
    }

    return l.release();
}

// return type: list<string>
QoreListNode* QoreRegex::extractWithPattern(const QoreString& target, bool include_pattern,
        ExceptionSink* xsink, int limit) {
    if (checkCompiled(xsink)) {
        return nullptr;
    }

    TempEncodingHelper t(target, QCS_UTF8, xsink);
    if (!t) {
        assert(*xsink);
        return nullptr;
    }

    ReferenceHolder<QoreListNode> l(new QoreListNode(stringTypeInfo), xsink);
    pcre2_match_data* md = pcre2_match_data_create_from_pattern(p, nullptr);
    ON_BLOCK_EXIT(pcre2_match_data_free, md);

    // the separators are the matches as PCRE2's global match loop finds them (qore#8957); the first match checks
    // the subject for valid UTF-8, and the others do not check it again; a short one-shot split that deferred JIT
    // compilation passes itself as fallback so resource-limit errors retry with JIT (qore#9534)
    QoreRegexGlobalMatch matches(*this, t->c_str(), t->size(), md, jit_deferred ? this : nullptr);
    matches.setOneCall();
    while (true) {
        if (qore_check_cancel(xsink, "regular expression split")) {
            return nullptr;
        }
        size_t offset, len;
        int rc = matches.nextPiece(offset, len, include_pattern, xsink, limit > 0 && l->size() >= size_t(limit - 1));
        if (rc < 0) {
            return nullptr;
        }
        if (!rc) {
            break;
        }
        auto* piece = !offset && len == t->size() ? new QoreStringNode(target)
            : qore_regex_capture(t->c_str() + offset, len, target.getEncoding(), xsink);
        if (!piece) {
            return nullptr;
        }
        l->push(piece, xsink);
    }
    return l.release();
}

int64 QoreRegex::countMatches(const QoreString* target, ExceptionSink* xsink) const {
    if (checkCompiled(xsink)) {
        return 0;
    }

    TempEncodingHelper t(target, QCS_UTF8, xsink);
    if (!t) {
        return 0;
    }

    int64 count = 0;

    pcre2_match_data* md = pcre2_match_data_create_from_pattern(p, nullptr);
    ON_BLOCK_EXIT(pcre2_match_data_free, md);

    // the matches as PCRE2's global match loop finds them (qore#8957)
    QoreRegexGlobalMatch matches(*this, t->c_str(), t->size(), md,
        jit_deferred ? const_cast<QoreRegex*>(this) : nullptr);
    matches.setOneCall();
    while (true) {
        // a global match over a large subject can iterate many times; stay cancellable
        if (qore_check_cancel(xsink, "regular expression match count")) {
            return 0;
        }

        int rc = matches.next(xsink);
        if (rc < 0) {
            assert(*xsink);
            return 0;
        }
        if (!rc) {
            break;
        }
        ++count;
    }

    return count;
}

// returns *hash<string, *string> for non-global, *list<hash<string, *string>> for global
QoreValue QoreRegex::extractNamedGroups(const QoreString* target, ExceptionSink* xsink) const {
    if (checkCompiled(xsink)) {
        return QoreValue();
    }

    TempEncodingHelper t(target, QCS_UTF8, xsink);
    if (!t) {
        return QoreValue();
    }
    const char* subject = t->c_str();
    const size_t subject_len = t->size();
    const QoreEncoding* subject_encoding = t.is_temp() ? target->getEncoding() : QCS_UTF8;

    // get named capture group info from the compiled pattern
    uint32_t namecount = 0;
    pcre2_pattern_info(p, PCRE2_INFO_NAMECOUNT, &namecount);
    if (!namecount) {
        return QoreValue();  // no named groups in pattern
    }

    uint32_t name_entry_size = 0;
    PCRE2_SPTR nametable = nullptr;
    pcre2_pattern_info(p, PCRE2_INFO_NAMEENTRYSIZE, &name_entry_size);
    pcre2_pattern_info(p, PCRE2_INFO_NAMETABLE, &nametable);

    pcre2_match_data* md = pcre2_match_data_create_from_pattern(p, nullptr);
    ON_BLOCK_EXIT(pcre2_match_data_free, md);

    ReferenceHolder<QoreListNode> result_list(xsink);  // for global mode

    // the matches as PCRE2's global match loop finds them (qore#8957)
    QoreRegexGlobalMatch matches(*this, subject, subject_len, md,
        jit_deferred ? const_cast<QoreRegex*>(this) : nullptr);
    matches.setOneCall();
    while (true) {
        // a global match over a large subject can iterate many times; stay cancellable
        if (qore_check_cancel(xsink, "regular expression named group match")) {
            return QoreValue();
        }

        int rc = matches.next(xsink);
        if (rc < 0) {
            assert(*xsink);
            return QoreValue();
        }
        if (!rc) {
            break;
        }

        const PCRE2_SIZE* ovector = pcre2_get_ovector_pointer(md);

        // build hash from nametable
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(stringOrNothingTypeInfo), xsink);
        PCRE2_SPTR tabptr = nametable;
        for (uint32_t i = 0; i < namecount; ++i) {
            int n = (tabptr[0] << 8) | tabptr[1];
            const char* name = reinterpret_cast<const char*>(tabptr + 2);
            if (n < rc && ovector[2 * n] != (PCRE2_SIZE)-1) {
                qore_regex_set_named_capture(**h, name, qore_regex_capture(subject + ovector[2 * n],
                    ovector[2 * n + 1] - ovector[2 * n], subject_encoding, xsink), xsink);
            } else {
                qore_regex_set_named_capture(**h, name, QoreValue(), xsink);
            }
            if (*xsink) {
                return QoreValue();
            }
            tabptr += name_entry_size;
        }

        if (!global) {
            return h.release();
        }

        if (!result_list) {
            result_list = new QoreListNode(autoHashTypeInfo);
        }
        result_list->push(h.release(), xsink);
        if (*xsink) {
            return QoreValue();
        }
    }

    return result_list ? result_list.release() : QoreValue();
}

// return type: *list<hash<RegexMatchInfo>>
QoreListNode* QoreRegex::extractDetailed(const QoreString* target, ExceptionSink* xsink) const {
    if (checkCompiled(xsink)) {
        return nullptr;
    }

    TempEncodingHelper t(target, QCS_UTF8, xsink);
    if (!t) {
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

    pcre2_match_data* md = pcre2_match_data_create_from_pattern(p, nullptr);
    ON_BLOCK_EXIT(pcre2_match_data_free, md);

    ReferenceHolder<QoreListNode> result_list(xsink);

    // the matches as PCRE2's global match loop finds them (qore#8957)
    QoreRegexGlobalMatch matches(*this, subject, subject_len, md,
        jit_deferred ? const_cast<QoreRegex*>(this) : nullptr);
    matches.setOneCall();
    while (true) {
        // a global match over a large subject can iterate many times; stay cancellable
        if (qore_check_cancel(xsink, "regular expression detailed match")) {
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

        const PCRE2_SIZE* ovector = pcre2_get_ovector_pointer(md);

        // build RegexMatchInfo hash
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclRegexMatchInfo, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }

        // full match text
        h->setKeyValue("match", qore_regex_capture(subject + ovector[0], ovector[1] - ovector[0],
            subject_encoding, xsink), xsink);
        // offset and length
        h->setKeyValue("offset", static_cast<int64>(ovector[0]), xsink);
        h->setKeyValue("length", static_cast<int64>(ovector[1] - ovector[0]), xsink);
        if (*xsink) {
            return nullptr;
        }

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
            h->setKeyValue("groups", groups.release(), xsink);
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
            h->setKeyValue("named_groups", named.release(), xsink);
        }

        if (*xsink) {
            return nullptr;
        }

        if (!result_list) {
            result_list = new QoreListNode(hashdeclRegexMatchInfo->getTypeInfo());
        }
        result_list->push(h.release(), xsink);
        if (*xsink) {
            return nullptr;
        }

        if (!global) {
            break;
        }
    }

    return result_list.release();
}

QoreString* QoreRegex::getString() {
    QoreString* rs = str;
    str = nullptr;
    return rs;
}
