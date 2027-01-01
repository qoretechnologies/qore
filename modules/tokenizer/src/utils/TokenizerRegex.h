/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    TokenizerRegex.h

    Matches of regular expressions that can be cancelled

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#ifndef _QORE_TOKENIZER_REGEX_H
#define _QORE_TOKENIZER_REGEX_H

#include "utils/TokenizerError.h"

#include <qore/Qore.h>

#include <memory>
#include <string>

#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>

namespace QoreTokenizer {

//! Compiles a pattern so that TokenizerRegexMatch can cancel its matches
/** A callout at the start of the pattern is called for each position where a match is tried.  It changes neither the
    matches nor the numbers of the groups.  Option settings such as \c (*UTF) must stay at the start of a pattern, so a
    pattern that begins with \c "(*" gets no callout.

    @param pattern the pattern
    @param options the PCRE2 compile options
    @param errorcode the PCRE2 error code if the pattern is invalid
    @param erroroffset the byte offset of the error in \a pattern

    @return the code or nullptr if the pattern is invalid
*/
inline pcre2_code* compileTokenizerRegex(const std::string& pattern, uint32_t options, int& errorcode,
        PCRE2_SIZE& erroroffset) {
    const std::string source = pattern.compare(0, 2, "(*") ? "(?C1)" + pattern : pattern;
    pcre2_code* code = pcre2_compile(reinterpret_cast<PCRE2_SPTR>(source.data()), source.size(), options, &errorcode,
        &erroroffset, nullptr);
    if (!code) {
        const size_t prefix = source.size() - pattern.size();
        erroroffset = erroroffset > prefix ? erroroffset - prefix : 0;
    }
    return code;
}

//! The matches of one pattern in one text
/** A cancellation of the thread or an interrupt of the program ends a match that tries many positions, and a text with
    many matches: it is checked each 100 positions.  PCRE2's match limit bounds the work at one position.
*/
class TokenizerRegexMatch {
public:
    //! Creates the match data; isValid() returns false if there is no memory for them
    explicit TokenizerRegexMatch(const pcre2_code* code) : code(code),
            md(pcre2_match_data_create_from_pattern(code, nullptr), pcre2_match_data_free),
            context(pcre2_match_context_create(nullptr), pcre2_match_context_free) {
        if (context) {
            pcre2_set_callout(context.get(), callout, this);
        }
    }

    TokenizerRegexMatch(const TokenizerRegexMatch&) = delete;
    TokenizerRegexMatch& operator=(const TokenizerRegexMatch&) = delete;

    bool isValid() const {
        return md && context;
    }

    //! Finds the next match; returns the value of \c pcre2_match()
    /** @throw TokenizerCancelled the thread was cancelled or the program interrupted
    */
    int match(const std::string& text, PCRE2_SIZE offset, uint32_t options = 0) {
        int rc = pcre2_match(code, reinterpret_cast<PCRE2_SPTR>(text.data()), text.size(), offset, options, md.get(),
            context.get());
        if (rc == PCRE2_ERROR_CALLOUT) {
            throw TokenizerCancelled(std::move(cancelled));
        }
        return rc;
    }

    //! Returns the offsets of the last match
    const PCRE2_SIZE* offsets() const {
        return pcre2_get_ovector_pointer(md.get());
    }

private:
    const pcre2_code* code;
    std::unique_ptr<pcre2_match_data, decltype(&pcre2_match_data_free)> md;
    std::unique_ptr<pcre2_match_context, decltype(&pcre2_match_context_free)> context;
    //! the exception of the cancellation
    std::shared_ptr<ExceptionSink> cancelled;
    //! the number of positions tried in the text
    size_t positions = 0;

    //! Called by PCRE2, whose frames no C++ exception may cross
    static int callout(pcre2_callout_block*, void* data) noexcept {
        auto& self = *static_cast<TokenizerRegexMatch*>(data);
        if (++self.positions % 100) {
            return 0;
        }
        ExceptionSink xsink;
        if (!qore_check_cancel(&xsink, "matching a regular expression of a tokenizer")) {
            return 0;
        }
        self.cancelled = std::make_shared<ExceptionSink>();
        self.cancelled->assimilate(xsink);
        return PCRE2_ERROR_CALLOUT;
    }
};

} // namespace QoreTokenizer

#endif // _QORE_TOKENIZER_REGEX_H
