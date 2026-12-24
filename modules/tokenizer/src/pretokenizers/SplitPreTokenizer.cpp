/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    SplitPreTokenizer.cpp

    Regex-based split pre-tokenizer

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include "SplitPreTokenizer.h"
#include "utils/qore_helpers.h"
#include "utils/TokenizerError.h"

#include <cctype>
#include <cstdio>
#include <string_view>

namespace QoreTokenizer {

//! Escapes an ASCII literal so it matches verbatim as a PCRE2 pattern
/** Escapes every ASCII non-word character (so regex metacharacters become
    literals); multibyte UTF-8 bytes (>= 0x80) and word characters are left
    untouched.  Used for the \c {"String": "..."} literal pattern form.
*/
static std::string escapeLiteral(const std::string& lit) {
    std::string out;
    out.reserve(lit.size() * 2);
    for (unsigned char c : lit) {
        if (c < 0x80 && !(qore_isalnum(c) || c == '_')) {
            out.push_back('\\');
        }
        out.push_back(static_cast<char>(c));
    }
    return out;
}

//! Returns the byte length of the UTF-8 character starting at \a pos (>= 1)
static size_t utf8CharLen(const std::string& s, size_t pos) {
    if (pos >= s.size()) {
        return 1;
    }
    unsigned char c = static_cast<unsigned char>(s[pos]);
    if (c < 0x80) {
        return 1;
    }
    if ((c & 0xE0) == 0xC0) {
        return 2;
    }
    if ((c & 0xF0) == 0xE0) {
        return 3;
    }
    if ((c & 0xF8) == 0xF0) {
        return 4;
    }
    return 1; // invalid lead byte: advance one byte to make forward progress
}

static std::string extractPattern(const QoreHashNode* config, const std::string& path, ExceptionSink* xsink) {
    QoreValue pv = config->getKeyValue("pattern");
    if (pv.isNullOrNothing()) {
        xsink->raiseException("PRETOKENIZER-CONFIG-ERROR",
            "Split pre-tokenizer requires 'pattern' key");
        return "";
    }
    const QoreHashNode* ph = safeGetHash(pv);
    if (!ph && pv.getType() != NT_STRING) {
        xsink->raiseException("PRETOKENIZER-CONFIG-ERROR", "%s.pattern must be a string or a hash; got type '%s' "
            "instead", path.c_str(), pv.getFullTypeName());
        return "";
    }
    if (ph) {
        // {"Regex": "pattern_string"} or {"String": "literal"}
        QoreValue rv = ph->getKeyValue("Regex");
        if (!rv.isNullOrNothing()) {
            return configString(rv, "Split pattern 'Regex'", xsink);
        }
        rv = ph->getKeyValue("String");
        if (!rv.isNullOrNothing()) {
            std::string str = configString(rv, "Split pattern 'String'", xsink);
            return *xsink ? std::string() : escapeLiteral(str);
        }
    }
    // Plain string
    return configString(pv, "configuration value 'pattern'", xsink);
}

SplitPreTokenizer::SplitPreTokenizer(const QoreHashNode* config, ExceptionSink* xsink, const std::string& path) {
    std::string pat = extractPattern(config, path, xsink);
    if (*xsink) {
        return;
    }

    // PCRE2_UTF: codepoint-correct matching over UTF-8 input.
    // PCRE2_UCP: \w, \d, \s, \p{...} use full Unicode properties.
    // These together make HuggingFace Split patterns (\p{L}, \p{N}, (?i:...),
    // lookarounds) work as written — std::regex (ECMAScript) supports none of them.
    int errornumber = 0;
    PCRE2_SIZE erroroffset = 0;
    // the pattern is given with its length, so a pattern with a NUL character (ex: a String pattern splitting on
    // NUL characters) is used whole
    re = pcre2_compile(reinterpret_cast<PCRE2_SPTR>(pat.data()), pat.size(),
        PCRE2_UTF | PCRE2_UCP, &errornumber, &erroroffset, nullptr);
    if (!re) {
        PCRE2_UCHAR buf[256];
        pcre2_get_error_message(errornumber, buf, sizeof(buf));
        xsink->raiseException("PRETOKENIZER-CONFIG-ERROR",
            "invalid Split regex pattern at offset %d: %s",
            static_cast<int>(erroroffset), reinterpret_cast<const char*>(buf));
        return;
    }

    // Attach JIT code if the platform and pattern support it; failures are ignored because PCRE2
    // falls back to the interpreter when no JIT code is present.  This is not just a speed-up:
    // PCRE2's interpreter disables its required-code-unit start-of-match optimization once the
    // remaining subject reaches 5,000,000 code units (REQ_CU_MAX * 1000 in pcre2_match.c), after
    // which an unanchored pattern is retried at every offset -- quadratic in the text length.  The
    // JIT has no such cutoff.  pcre2_jit_compile() modifies the pcre2_code block, so it must run
    // here, before the pretokenizer is visible to other threads.  No JIT code is made when PCRE2 JIT is disabled
    // for the process (automatically under any Valgrind tool, or explicitly with QORE_PCRE2_NO_JIT=1; set
    // QORE_PCRE2_NO_JIT=0 to force JIT on under Valgrind); the interpreter is then used, with the cost above on very
    // large texts.
    // Also skip JIT for patterns with backtracking control verbs on PCRE2 < 10.50 (PCRE2 #1039/#1050, qore#9660);
    // such patterns then use PCRE2's interpreter and share the large-text (>= 5,000,000 bytes) cost noted above.
    // Keep in sync with pcre2_version_before_10_50() and pattern_has_backtracking_control_verb() in
    // lib/QoreRegexBase.cpp.
    auto pcre2_before_10_50 = []() -> bool {
        static const bool cached = []() -> bool {
            char buf[64] = {};
            if (pcre2_config(PCRE2_CONFIG_VERSION, buf) < 0) {
                return true;
            }
            const char* p = buf;
            unsigned major = 0;
            if (*p < '0' || *p > '9') {
                return true;
            }
            while (*p >= '0' && *p <= '9') {
                major = major * 10 + static_cast<unsigned>(*p++ - '0');
            }
            if (*p++ != '.' || *p < '0' || *p > '9') {
                return true;
            }
            unsigned minor = 0;
            while (*p >= '0' && *p <= '9') {
                minor = minor * 10 + static_cast<unsigned>(*p++ - '0');
            }
            return major < 10 || (major == 10 && minor < 50);
        }();
        return cached;
    };
    auto has_control_verb = [](const std::string& s) -> bool {
        size_t pos = 0;
        while ((pos = s.find("(*", pos)) != std::string::npos) {
            pos += 2;
            std::string_view rest(s.data() + pos, s.size() - pos);
            if (rest.starts_with("SKIP") || rest.starts_with("PRUNE") || rest.starts_with("COMMIT")
                    || rest.starts_with("THEN") || rest.starts_with("ACCEPT") || rest.starts_with("FAIL")
                    || rest.starts_with("MARK") || rest.starts_with(":")
                    || rest.starts_with("F)") || rest.starts_with("F:")) {
                return true;
            }
        }
        return false;
    };
    if (qore_pcre2_jit_enabled() && !(pcre2_before_10_50() && has_control_verb(pat))) {
        pcre2_jit_compile(re, PCRE2_JIT_COMPLETE);
    }

    QoreValue bv = config->getKeyValue("behavior");
    std::string bs = bv.isNullOrNothing() ? "" : configString(bv, "configuration value 'behavior'", xsink);
    if (*xsink) {
        return;
    }
    behavior = bs.empty() ? "Removed" : std::move(bs);
}

SplitPreTokenizer::~SplitPreTokenizer() {
    if (re) {
        pcre2_code_free(re);
    }
}

std::vector<PreToken> SplitPreTokenizer::pretokenize(const std::string& text) const {
    std::vector<PreToken> result;
    if (text.empty() || !re) {
        return result;
    }

    pcre2_match_data* md = pcre2_match_data_create_from_pattern(re, nullptr);
    if (!md) {
        return result;
    }
    ON_BLOCK_EXIT(pcre2_match_data_free, md);

    PCRE2_SPTR subject = reinterpret_cast<PCRE2_SPTR>(text.c_str());
    PCRE2_SIZE subject_len = text.size();
    PCRE2_SIZE offset = 0;
    size_t last_end = 0;

    // For the "MergedWithNext" behavior a matched delimiter is held back and
    // prepended to the following emitted segment; pending_prefix is empty in all
    // other behaviors (a Split has a single behavior for every match).
    std::string pending_prefix;
    size_t pending_start = 0;
    auto emitSegment = [&](const std::string& seg, size_t start, size_t end) {
        if (!pending_prefix.empty()) {
            result.push_back({pending_prefix + seg, pending_start, end});
            pending_prefix.clear();
        } else {
            result.push_back({seg, start, end});
        }
    };

    while (offset <= subject_len) {
        int rc = pcre2_match(re, subject, subject_len, offset, 0, md, nullptr);
        if (rc == PCRE2_ERROR_NOMATCH) {
            // no further matches: any remaining text is emitted as the trailing segment
            break;
        }
        if (rc < 0) {
            // any other error (a match or depth limit, no memory for the JIT stack, or text that is not valid UTF-8)
            // is raised; the text is never cut silently at the error (qore#6617).  All text is checked and
            // converted to UTF-8 where it enters the tokenizer (qoreUtf8StdString(), qore#6604), so valid input
            // does not get here with a UTF-8 error: the pre-tokenizers before this one split only at character
            // boundaries, the offset is advanced by whole characters, and the normalizers preserve UTF-8.
            PCRE2_UCHAR buf[256];
            pcre2_get_error_message(rc, buf, sizeof(buf));
            char desc[512];
            snprintf(desc, sizeof(desc), "Split pre-tokenizer: regular expression match error at byte offset %zu "
                "of the text: %s", static_cast<size_t>(offset), reinterpret_cast<const char*>(buf));
            throw TokenizerError("PRETOKENIZER-MATCH-ERROR", desc);
        }
        PCRE2_SIZE* ov = pcre2_get_ovector_pointer(md);
        size_t match_start = ov[0];
        size_t match_end = ov[1];
        size_t match_len = match_end - match_start;

        // Emit any unmatched text before this match as its own segment.
        if (match_start > last_end) {
            emitSegment(text.substr(last_end, match_start - last_end), last_end, match_start);
        }

        // Handle the matched (delimiter) text according to the configured behavior.
        if (behavior == "Isolated") {
            emitSegment(text.substr(match_start, match_len), match_start, match_end);
        } else if (behavior == "MergedWithNext") {
            // Hold the delimiter back; it prepends to the next emitted segment.
            if (pending_prefix.empty()) {
                pending_start = match_start;
            }
            pending_prefix += text.substr(match_start, match_len);
        } else if (behavior == "MergedWithPrevious") {
            if (!result.empty()) {
                result.back().text += text.substr(match_start, match_len);
                result.back().end = match_end;
            } else {
                emitSegment(text.substr(match_start, match_len), match_start, match_end);
            }
        }
        // "Removed": drop the matched (delimiter) text.

        last_end = match_end;

        // Advance the search position. Guard against zero-length matches (which
        // would otherwise loop forever) by stepping one full UTF-8 character so
        // the next search starts on a codepoint boundary (required by PCRE2_UTF).
        if (match_end > offset) {
            offset = match_end;
        } else {
            offset = match_end + utf8CharLen(text, match_end);
        }
    }

    // Emit any trailing unmatched text (flushing a pending MergedWithNext prefix).
    if (last_end < text.size()) {
        emitSegment(text.substr(last_end), last_end, text.size());
    } else if (!pending_prefix.empty()) {
        // A delimiter matched at the very end with nothing after it.
        result.push_back({pending_prefix, pending_start, text.size()});
    }

    return result;
}

} // namespace QoreTokenizer
