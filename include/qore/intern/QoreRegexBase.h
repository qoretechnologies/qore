/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreRegexBase.h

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

#ifndef _QORE_REGEXBASE_H

#define _QORE_REGEXBASE_H

#define PCRE2_CODE_UNIT_WIDTH 8

// base class for regex and regex substitution classes
#include <pcre2.h>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <memory>
#include <string>

class ExceptionSink;

// declared in qore_thread_intern.h
DLLLOCAL bool qore_sandbox_governs_call();

//! Size of error buffer for PCRE2 error messages
constexpr size_t qore_pcre2_errorbuf_size = 512;

//! Initial size of the per-thread PCRE2 JIT stack
constexpr size_t qore_pcre2_jit_stack_start_size = 32 * 1024;

//! Maximum size of the per-thread PCRE2 JIT stack
/** The JIT falls back to the interpreter (@ref PCRE2_ERROR_JIT_STACKLIMIT) if a match needs more
    backtracking stack than this.
 */
constexpr size_t qore_pcre2_jit_stack_max_size = 1024 * 1024;

//! Returns true for the PCRE2 match return code that means "no match": @ref PCRE2_ERROR_NOMATCH
/** A subject that is not valid UTF-8 (@ref PCRE2_ERROR_UTF8_ERR1 through @ref PCRE2_ERROR_UTF8_ERR21) is not "no match":
    a match cannot tell whether such a string matches, and a check that rejects a string that matches a pattern would
    accept it, so every regular expression operation raises an exception for it (see qore_pcre2_check_match_error(),
    qore#6553, qore#6554).

    Resource-limit codes (@ref PCRE2_ERROR_MATCHLIMIT, @ref PCRE2_ERROR_DEPTHLIMIT,
    @ref PCRE2_ERROR_HEAPLIMIT) are not covered either; they mean the engine gave up without deciding the match.
 */
static inline bool qore_pcre2_expected_match_error(int rc) {
    return rc == PCRE2_ERROR_NOMATCH;
}

//! Returns true for the PCRE2 match return codes that report a subject that is not valid UTF-8
/** @ref PCRE2_ERROR_UTF8_ERR1 through @ref PCRE2_ERROR_UTF8_ERR21: the subject is tagged as UTF-8 but has invalid
    byte sequences.  No operation takes them as no match: a substitution would give the subject back unchanged, invalid
    bytes included, as if nothing in it had matched (qore#6553), and a check that rejects a matching string would
    accept it; see qore_pcre2_check_match_error().
 */
static inline bool qore_pcre2_invalid_utf_error(int rc) {
    // PCRE2_ERROR_UTF8_ERR1 = -3 (highest), PCRE2_ERROR_UTF8_ERR21 = -23 (lowest) — see pcre2.h
    return rc <= PCRE2_ERROR_UTF8_ERR1 && rc >= PCRE2_ERROR_UTF8_ERR21;
}

//! The size of the remaining subject from which PCRE2's interpreter does not look for the code unit that a match needs
/** PCRE2's interpreter fails a match at once if the last literal code unit that every match of the pattern contains
    (its required code unit, @ref PCRE2_INFO_LASTCODEUNIT) is not in the subject after the start of the match, but it
    looks for it only while the subject from the start of the match is shorter than REQ_CU_MAX * 1000 = 5,000,000 code
    units for an unanchored pattern (pcre2_match.c); on a longer subject, it tries a match at every start offset, which
    can take time quadratic in the size of the subject (qore#8508)
*/
constexpr PCRE2_SIZE qore_pcre2_req_cu_cliff = 5000000;

//! The state of a sequence of matches of a pattern on a subject (a global match) for qore_pcre2_match()
/** For a match that PCRE2's interpreter runs on a subject of @ref qore_pcre2_req_cu_cliff or more bytes after its
    start offset, qore_pcre2_match() looks for the last occurrence of the pattern's required code unit itself: a match
    must start before it, so there is no match if there is none, and otherwise the match stops there (with an offset
    limit, if the pattern was compiled with @ref PCRE2_USE_OFFSET_LIMIT, see qore_pcre2_compile_options()), as PCRE2's
    interpreter does on a shorter subject.  The occurrence is found once for a sequence of matches whose start offsets
    do not decrease: each match of a global match would otherwise look for it again.

    Only for one pattern and one subject, which must not change while it is used.
*/
struct QorePcre2SubjectScan {
    //! the pattern, or nullptr if nothing has been looked for
    const pcre2_code* code = nullptr;
    //! the subject
    PCRE2_SPTR8 subject = nullptr;
    //! the size of the subject
    PCRE2_SIZE length = 0;
    //! the start offset from which the required code unit was looked for
    PCRE2_SIZE from = 0;
    //! the offset of the last occurrence of the required code unit at or after \a from, or PCRE2_UNSET if none
    PCRE2_SIZE last = PCRE2_UNSET;
};

//! Executes a PCRE2 match with the calling thread's match context.
/** The thread's match context carries a heap-allocated JIT stack, which both keeps the JIT's
    backtracking stack off the machine stack (PCRE2 otherwise uses a 32 KB machine-stack buffer)
    and allows it to grow to @ref qore_pcre2_jit_stack_max_size.

    If the JIT still runs out of stack (@ref PCRE2_ERROR_JIT_STACKLIMIT), the match is transparently
    retried with the interpreter, which uses heap frames bounded by PCRE2's heap limit instead.

    PCRE2 JIT is disabled automatically under any Valgrind tool (or when \c QORE_PCRE2_NO_JIT=1 is set), and can be
    forced on under Valgrind with \c QORE_PCRE2_NO_JIT=0 (see qore_pcre2_jit_enabled()). This process setting is read
    once before the first regex operation and does not affect Qore's LLVM JIT.

    A match that PCRE2's interpreter runs (QORE_PCRE2_NO_JIT=1, a pattern without JIT code, the retry above) with
    @ref qore_pcre2_req_cu_cliff or more bytes of the subject after its start offset makes no attempt if the subject
    has no code unit that a match needs after it, and, if the pattern was compiled with @ref PCRE2_USE_OFFSET_LIMIT
    (see qore_pcre2_compile_options()), none after its last one, as PCRE2's interpreter does on a shorter subject
    (qore#8508): see QorePcre2SubjectScan.  The time that one attempt takes still depends on the pattern.

    @param code the compiled pattern
    @param subject the subject string
    @param length the length of the subject string in bytes
    @param startoffset the byte offset in the subject where matching starts
    @param options match options (ex: @ref PCRE2_NO_UTF_CHECK)
    @param md the match data block
    @param scan the state of a sequence of matches of \a code on \a subject (a global match), or nullptr for a single
    match

    @return the pcre2_match() return code
 */
DLLLOCAL int qore_pcre2_match(const pcre2_code* code, PCRE2_SPTR8 subject, PCRE2_SIZE length,
        PCRE2_SIZE startoffset, uint32_t options, pcre2_match_data* md, QorePcre2SubjectScan* scan = nullptr);

//! Returns the options that Qore adds to those of a pattern when it compiles it with pcre2_compile()
/** @ref PCRE2_USE_OFFSET_LIMIT when PCRE2's interpreter runs the matches (QORE_PCRE2_NO_JIT=1, or a PCRE2 library
    without the JIT), so that a match on a large subject can stop where no match can start any more (see
    QorePcre2SubjectScan); with the JIT, the option would cost every match (about 5% of the instructions of short
    matches), and the pattern does not take it.  It is not one of the options of the pattern
    (QoreRegexBase::getOptions()) that AOT images keep.
*/
DLLLOCAL uint32_t qore_pcre2_compile_options();

#ifdef DEBUG
//! Returns the number of subject bytes that the matches of the current thread had PCRE2 check for valid UTF-8
/** A match without @ref PCRE2_NO_UTF_CHECK checks the subject from the start offset to its end, so tests use this
    to verify that a global match checks its subject once instead of once per match.
*/
DLLLOCAL int64 q_get_regex_utf_check_bytes();

//! Returns the number of PCRE2 JIT compilations performed by the current thread
/** Tests use this to verify that short one-shot splitRegex() calls skip upfront pcre2_jit_compile() and only
    compile lazily when an interpreter resource limit is hit (qore#9534).
*/
DLLLOCAL int64 q_get_regex_jit_compile_count();

//! Returns the runtime PCRE2 version string reported by pcre2_config(PCRE2_CONFIG_VERSION) (qore#9996)
DLLLOCAL const char* q_get_pcre2_version();
#endif

class QoreRegexBase;

//! The size of the rest of a subject from which a match without a sandbox looks for a cancellation before each attempt
/** An attempt can read the whole rest of the subject, so the time grows with the square of its size
*/
constexpr PCRE2_SIZE qore_regex_long_subject = 64 * 1024;

//! Runs a match of the pattern of \a re in a call that no sandbox governs
/** An ordinary match is that of qore_pcre2_match(); one that takes long ends when the thread is cancelled: see
    QoreRegexBase::matchLong(), which has the same arguments and results

    @param jit_deferred true if the caller compiles the JIT code of the pattern and repeats the match when it ends with
    PCRE2_ERROR_MATCHLIMIT
*/
static inline int qore_regex_host_match(const QoreRegexBase& re, PCRE2_SPTR8 subject, PCRE2_SIZE length,
        PCRE2_SIZE startoffset, uint32_t options, pcre2_match_data* md, QorePcre2SubjectScan* scan,
        ExceptionSink* xsink, bool jit_deferred = false);

//! Runs a match of the pattern of \a re, which stops at a limit of the sandbox that governs the thread
/** The match is that of qore_pcre2_match(), with the same arguments and results.  In a call that a sandbox governs,
    it also checks the limits (see QoreRegexBase::matchLimited()).

    @param re the regular expression, whose pattern must be compiled
    @param xsink the exception sink for the exception of a limit, or nullptr: no limit is checked then

    @return the pcre2_match() return code; PCRE2_ERROR_CALLOUT if a limit was reached: its exception has been raised
*/
static inline int qore_regex_match(const QoreRegexBase& re, PCRE2_SPTR8 subject, PCRE2_SIZE length,
        PCRE2_SIZE startoffset, uint32_t options, pcre2_match_data* md, QorePcre2SubjectScan* scan,
        ExceptionSink* xsink);

//! Lazily compiles PCRE2 JIT code for a one-shot regex whose initial JIT compilation was deferred (qore#9534)
/** @return true if JIT code was successfully attached and the match should be retried
*/
DLLLOCAL bool qore_pcre2_jit_compile_deferred(QoreRegexBase* re);

//! Raises a Qore exception for PCRE2 match errors that do not simply mean "no match".
/** Must only be called with a return code < 1 from qore_pcre2_match().

    @param rc the pcre2_match() return code
    @param xsink if not nullptr, the exception sink for the @c REGEX-ERROR exception

    @return 0 if \a rc means no match (see qore_pcre2_expected_match_error()), -1 if it is an error, in which case an
    exception has been raised if \a xsink is not nullptr: that of the limit for PCRE2_ERROR_CALLOUT (see
    qore_regex_match()), \c INVALID-ENCODING for a subject that is not valid UTF-8
    (see qore_pcre2_invalid_utf_error()), \c REGEX-ERROR for the others
 */
DLLLOCAL int qore_pcre2_check_match_error(int rc, ExceptionSink* xsink, const char* subject = nullptr,
        size_t len = 0);

#define check_re_options(a) (a & ~(PCRE2_CASELESS|PCRE2_DOTALL|PCRE2_EXTENDED|PCRE2_MULTILINE|PCRE2_UTF|PCRE2_UCP|PCRE2_UNGREEDY|PCRE2_DOLLAR_ENDONLY|PCRE2_ANCHORED|PCRE2_DUPNAMES))

//! The matches of a pattern on a subject, one after the other, as PCRE2 and Perl find them (a global match)
/** Implements the global match loop of Perl's \c //g and \c s///g with PCRE2, for every core loop over the matches
    of a pattern: the extraction functions and operators, the count, the split functions, the iterators and the
    substitutions (qore#8957); it differs from the loop of PCRE2's pcre2demo.c only where that loop's results differ
    from Perl's (see below):
    - the first match is tried at the start of the subject, also when it is empty, and a match is tried at the end of
      the subject after a non-empty match that ends there, so an empty match there is found;
    - after an empty match, the next match is looked for from the same offset with @ref PCRE2_NOTEMPTY_ATSTART, so
      a non-empty match that starts there is found (ex: \c (|a) on \c "aa" finds \c "", \c "a", \c "", \c "a" and
      \c ""), and otherwise the first match after it, which PCRE2 looks for one character further on (a CR LF pair
      when the pattern's newline convention makes it one newline and the pattern has no explicit CR or LF); this
      match is not anchored, so that the JIT runs it (PCRE2 runs an anchored match with the interpreter), and the
      matches are Perl's also where pcre2demo.c's anchored match and its own advance give others: a pattern with
      \c \\G, or compiled with @ref PCRE2_ANCHORED, finds no match after an empty match that is not at the same
      offset (ex: \c \\G(a?) on \c "aab" finds \c "a", \c "a" and \c ""), \c (*COMMIT) applies to the search
      after an empty match, and with a CR LF newline convention, a pattern with an explicit CR or LF can match the LF
      of a CR LF pair after an empty match before it (ex: \c (*CRLF)(\\n?) on \c "\r\n" finds \c "", \c "\n" and
      \c "");
    - the matches end after an empty match at the end of the subject, so no match is found twice;
    - a match whose start is after its end or before the offset at which its successful match attempt started
      (@ref pcre2_get_startchar()) raises a \c REGEX-ERROR exception: only \c \\K in a lookaround assertion gives
      one, which PCRE2 10.38 and later refuse when the pattern is compiled, and which before 10.38 would give the
      same match again and again (\c \\K in a lookbehind assertion), or a match with a negative length (\c \\K in
      a lookahead assertion); a \c \\K in a lookaround assertion that leaves the match where it is (ex:
      \c (?<=a\\K)b) does not.

    The subject is checked for valid UTF-8 by the first match, and not again by the others
    (@ref PCRE2_NO_UTF_CHECK).

    The pattern must be compiled with @ref PCRE2_UTF (every Qore pattern is), and the subject and the match data must
    not change while the object is used.
*/
class QoreRegexGlobalMatch {
public:
    //! Creates the object for the matches of \a re on \a subject
    /** @param re the regular expression, whose pattern is compiled (with @ref PCRE2_UTF); must exist as long as the
        object
        @param subject the subject (valid UTF-8, which the first match checks)
        @param length the size of the subject in bytes
        @param md the match data block for the results of the matches
        @param jit_fallback if non-null, a single-threaded one-shot regex whose initial JIT compilation was deferred
        for a short subject; if the interpreter hits a resource limit (@ref PCRE2_ERROR_MATCHLIMIT,
        @ref PCRE2_ERROR_DEPTHLIMIT, or @ref PCRE2_ERROR_HEAPLIMIT) or recursion loop (@ref PCRE2_ERROR_RECURSELOOP),
        JIT code is compiled on demand and the match is retried out of line so results and error codes match the JIT
        path identically without increasing the hot-path size of next() (qore#9534)
    */
    DLLLOCAL QoreRegexGlobalMatch(const QoreRegexBase& re, const char* subject, size_t length, pcre2_match_data* md,
            QoreRegexBase* jit_fallback = nullptr);

    //! Asks once if a sandbox governs the call, for an object that is used in one call only
    /** Otherwise each match asks, as an iterator can be made in one call and used in another one
    */
    DLLLOCAL void setOneCall() {
        checks_limits = qore_sandbox_governs_call();
    }

    //! Finds the next match
    /** @param xsink if not nullptr, the exception sink for an error of the match (see qore_pcre2_check_match_error())

        @return the pcre2_match() return code of the match (> 0: its ovector is in the match data) if there is one, 0
        if there are no more matches, -1 for an error (an exception has been raised if \a xsink is not nullptr); after
        0 or -1, there are no more matches
    */
    DLLLOCAL int next(ExceptionSink* xsink) {
        if (done) {
            return 0;
        }
        const uint32_t opts = options | (utf_checked ? PCRE2_NO_UTF_CHECK : 0);
        int rc = checks_limits
            ? qore_regex_match(re, reinterpret_cast<PCRE2_SPTR8>(subject), length, start, opts, md, &scan, xsink)
            : qore_regex_host_match(re, reinterpret_cast<PCRE2_SPTR8>(subject), length, start, opts, md, &scan,
                xsink, jit_fallback);
        // rc == 0 means that the ovector was not large enough, which cannot happen with a match data block from
        // pcre2_match_data_create_from_pattern()
        assert(rc);
        if (rc < 1) [[unlikely]] {
            if (qore_pcre2_expected_match_error(rc)) {
                done = true;
                return 0;
            }
            rc = handleMatchError(rc, xsink);
            if (rc < 1) {
                return rc;
            }
        }
        // a match means that the subject is valid UTF-8
        utf_checked = true;

        const PCRE2_SIZE* ovector = pcre2_get_ovector_pointer(md);
        // \K in a lookaround assertion, which PCRE2 refuses from 10.38 when the pattern is compiled, can put the start
        // of a match after its end (in a lookahead assertion) or before the offset at which the successful match
        // attempt started (in a lookbehind assertion), which can be before the start offset: PCRE2 before 10.38
        // would then give a match with a negative length, or the same match again and again; such a match is
        // refused, as PCRE2 10.38 and later refuse the pattern (qore#8957); \K elsewhere only moves the start of a
        // match forward from the start of its attempt, and a lookbehind assertion without \K does not move it
        const PCRE2_SIZE attempt = pcre2_get_startchar(md);
        if (ovector[0] > ovector[1] || ovector[0] < attempt) [[unlikely]] {
            done = true;
            if (xsink) {
                xsink->raiseException("REGEX-ERROR", "the match attempt at byte offset %zu gave a match that starts %s "
                    "(\\K in a lookaround assertion, which PCRE2 10.38 and later refuse when the pattern is compiled)",
                    static_cast<size_t>(attempt),
                    ovector[0] > ovector[1] ? "after its end" : "before the start of its match attempt");
            }
            return -1;
        }
        // every match advances: a match starts at or after the start offset (after the start of its attempt), and
        // after an empty match, PCRE2_NOTEMPTY_ATSTART excludes the only match that would not advance
        assert(ovector[0] >= start && (!(options & PCRE2_NOTEMPTY_ATSTART) || ovector[1] > start));
        if (ovector[0] == ovector[1]) {
            // an empty match: the matches end at the end of the subject, and otherwise the next match is a
            // non-empty match at the same offset or the first match after it
            if (ovector[1] == length) {
                done = true;
            } else {
                options = PCRE2_NOTEMPTY_ATSTART;
            }
        } else {
            options = 0;
        }
        start = ovector[1];
        return rc;
    }

    //! Returns the next split piece as a byte range, using the global matches as separators
    /** Returns 1 for a piece, 0 at the end and -1 on error.  At the split limit, take the remaining bytes
        without looking for another separator.
    */
    DLLLOCAL int nextPiece(size_t& offset, size_t& len, bool with_separator, ExceptionSink* xsink,
            bool remainder = false) {
        // An empty subject has no pieces. A separator ending at the end of the subject ends the last
        // piece, even if the pattern could also match the empty string there (qore#8957, qore#9259).
        if (done || start == length) {
            return 0;
        }
        offset = start;
        int rc = remainder ? 0 : next(xsink);
        if (rc < 0) {
            return -1;
        }
        if (!rc) {
            done = true;
            len = length - offset;
        } else {
            len = pcre2_get_ovector_pointer(md)[with_separator ? 1 : 0] - offset;
        }
        return 1;
    }

    //! Returns true if there are no more matches: next() returned 0 or -1, or its last match was the last one
    DLLLOCAL bool isDone() const {
        return done;
    }

private:
    //! Out-of-line slow path for non-NOMATCH errors in next(): retries deferred JIT on resource-limit and recursion-
    //! loop errors and reports remaining errors via qore_pcre2_check_match_error(). Kept out of line so next() stays
    //! small enough to inline into QoreRegex::extractWithPattern() (qore#9534).
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((noinline, cold))
#endif
    DLLLOCAL int handleMatchError(int rc, ExceptionSink* xsink);

    //! false if no sandbox governs the only call that uses the object
    bool checks_limits = true;
    //! the regular expression
    const QoreRegexBase& re;
    //! the subject
    const char* subject;
    //! the size of the subject in bytes
    size_t length;
    //! the match data block
    pcre2_match_data* md;
    //! optional one-shot regex eligible for lazy JIT compilation on interpreter resource limits (qore#9534)
    QoreRegexBase* jit_fallback = nullptr;
    //! the state of the matches on the subject, which look for the code unit that a match needs once (qore#8508)
    QorePcre2SubjectScan scan;
    //! the start offset of the next match
    PCRE2_SIZE start = 0;
    //! the options of the next match: 0, or PCRE2_NOTEMPTY_ATSTART after an empty match
    uint32_t options = 0;
    //! true if a match has checked the subject for valid UTF-8
    bool utf_checked = false;
    //! true if there are no more matches
    bool done = false;
};

//! Returns an owned UTF-8 match buffer in the encoding of the original subject.
DLLLOCAL QoreStringNode* qore_regex_subject_result(QoreStringNode* utf8, const QoreEncoding* encoding,
        ExceptionSink* xsink);

//! Copies the bytes of a PCRE2 capture and converts the result back to the subject encoding.
DLLLOCAL QoreStringNode* qore_regex_capture(const char* bytes, size_t len, const QoreEncoding* encoding,
        ExceptionSink* xsink);

//! Inserts a group under its PCRE2 UTF-8 name, using the process encoding for the hash key.
DLLLOCAL void qore_regex_set_named_capture(QoreHashNode& groups, const char* utf8_name, QoreValue value,
        ExceptionSink* xsink);

#ifdef DEBUG
//! Debug-only: returns runtime regex cache stats for the calling thread (entries, total_bytes, max_entry_bytes)
DLLLOCAL QoreHashNode* qore_pcre2_debug_regex_cache_stats(ExceptionSink* xsink);
#endif

class QoreRegexBase {
public:
    //! Subject byte-length threshold below which a one-shot runtime regex defers PCRE2 JIT compilation (qore#9534, qore#10340)
    static constexpr size_t ONESHOT_JIT_THRESHOLD = 256;

    //! Maximum number of compiled runtime regex entries cached per thread (qore#10340)
    static constexpr size_t RUNTIME_CACHE_MAX_ENTRIES = 32;

    //! Maximum pattern byte length eligible for the per-thread runtime regex cache (qore#10340)
    static constexpr size_t RUNTIME_CACHE_MAX_PATTERN_LEN = 1024;

    //! Maximum compiled footprint (PCRE2_INFO_SIZE + PCRE2_INFO_JITSIZE) eligible to stay in the cache (qore#10340)
    static constexpr size_t RUNTIME_CACHE_MAX_COMPILED_SIZE = 32768;

    //! Controls PCRE2 JIT compilation strategy for runtime regex compilation (qore#9534)
    enum class JitPolicy : uint8_t {
        Upfront,   //!< Compile JIT upfront (default for reusable regexes and long one-shot matches)
        Deferred,  //!< Skip upfront JIT for short one-shot matches unless the pattern contains (*...); compile lazily
                   //!< on interpreter resource-limit / recursion-loop errors
        Disabled,  //!< Never compile JIT (e.g. splitRegex() with limit == 1, which runs zero matches)
    };

    //! What matchLimited() needs to compile a pattern again with other options, and the code that it has compiled
    struct LimitedCodes {
        //! the pattern in UTF-8
        std::string source;
        //! the options given to pcre2_compile()
        uint32_t options = 0;
        //! true if the JIT may run the pattern
        bool can_jit = false;
        //! the pattern with a callout at its start, compiled when it is needed first
        mutable std::atomic<pcre2_code*> start_code{nullptr};
        //! the pattern with a callout before each item, compiled when it is needed first
        mutable std::atomic<pcre2_code*> stop_code{nullptr};
        //! the pattern for a match with an offset limit, compiled when it is needed first
        mutable std::atomic<pcre2_code*> window_code{nullptr};
        //! true if \c window_code is there and has JIT code, and the pattern can be matched in windows
        /** Kept, as the matches of a global match on a large subject would look at the pattern again each time
        */
        mutable std::atomic<bool> use_windows{false};

        DLLLOCAL LimitedCodes() = default;

        DLLLOCAL ~LimitedCodes() {
            // each accepts nullptr
            pcre2_code_free(start_code.load(std::memory_order_relaxed));
            pcre2_code_free(stop_code.load(std::memory_order_relaxed));
            pcre2_code_free(window_code.load(std::memory_order_relaxed));
        }

        LimitedCodes(const LimitedCodes&) = delete;
        LimitedCodes& operator=(const LimitedCodes&) = delete;

        //! Saves the pattern; called when it is compiled
        DLLLOCAL void set(const char* pattern, size_t len, uint32_t opts, bool jit) {
            source.assign(pattern, len);
            options = opts;
            can_jit = jit;
        }
    };

    //! Cached compiled PCRE2 pattern entry owned by the per-thread runtime regex cache (qore#10340)
    struct CachedPcre2Entry {
        pcre2_code* p = nullptr;
        bool jit_deferred = false;
        uint32_t hits = 0;
        //! the code for matchLimited()
        LimitedCodes limited;

        DLLLOCAL ~CachedPcre2Entry() {
            if (p) {
                pcre2_code_free(p);
            }
        }
    };

    DLLLOCAL QoreRegexBase() {
    }

    DLLLOCAL QoreRegexBase(int options) : options(options) {
    }

    DLLLOCAL QoreRegexBase(QoreString* str, int options = PCRE2_UTF) : str(str), options(options) {
    }

    DLLLOCAL ~QoreRegexBase() {
        if (p && !cached_entry) {
            pcre2_code_free(p);
        }
        delete str;
    }

    DLLLOCAL void setCaseInsensitive();
    DLLLOCAL void setDotAll();
    DLLLOCAL void setExtended();
    DLLLOCAL void setMultiline();
    DLLLOCAL void setUnicode();
    DLLLOCAL void setUngreedy();

    //! Returns the regex options flags
    DLLLOCAL int getOptions() const { return options; }

    //! OR additional option bits into the options bitmask (for AOT deserialization)
    DLLLOCAL void addOptions(int opts) { options |= opts; }

    //! Returns the original pattern string (preserved for AOT serialization), or nullptr if it was not saved
    /** An empty pattern (as in <tt>s =~ //</tt>) was saved and is returned as an empty string (#7623)
    */
    DLLLOCAL const char* getPatternCStr() const {
        return has_pattern_cache ? pattern_cache.c_str() : nullptr;
    }

    //! Returns true if the original pattern bytes were saved
    DLLLOCAL bool hasPatternCache() const {
        return has_pattern_cache;
    }

    //! Returns the exact saved pattern bytes (including any embedded NUL bytes)
    DLLLOCAL const std::string& getPatternString() const {
        return pattern_cache;
    }

    //! Saves the pattern string before it's deleted during compilation
    DLLLOCAL void savePattern() {
        if (str && !has_pattern_cache) {
            setPatternCache(str->c_str(), str->size());
        }
    }

    //! Saves the given pattern string for AOT serialization
    DLLLOCAL void setPatternCache(const char* pattern) {
        pattern_cache = pattern;
        has_pattern_cache = true;
    }

    //! Saves the given pattern bytes (including any embedded NUL bytes) for serialization
    DLLLOCAL void setPatternCache(const char* pattern, size_t len) {
        pattern_cache.assign(pattern, len);
        has_pattern_cache = true;
    }

    //! Attaches JIT-compiled code to the pattern, if the platform and the pattern support it.
    /** Must be called immediately after a successful pcre2_compile() and before the object is
        published to other threads; pcre2_jit_compile() modifies the pcre2_code block, so it must
        not race with pcre2_match().

        Failures are ignored on purpose: PCRE2 falls back to the interpreter when a pattern has no
        JIT code attached, so an unsupported platform or pattern construct only costs performance.

        PCRE2's JIT is wrong or slow with backtracking control verbs such as \c (*SKIP) or \c (*PRUNE)
        (qore#9259, qore#9534, qore#9660).  When @a pattern is unavailable (\c nullptr) or contains such
        a verb within its @a len compiled bytes (length-aware to cover embedded NULs), JIT compilation
        is skipped so the interpreter runs the pattern (see canJitCompile()).

        PCRE2's interpreter switches off its required-code-unit start-of-match optimization once the
        remaining subject reaches REQ_CU_MAX * 1000 (5,000,000) code units for unanchored patterns
        (see the "HOWEVER" comment in pcre2_match.c); qore_pcre2_match() does that search itself for
        the matches that the interpreter runs (see QorePcre2SubjectScan, qore#8508).  A pattern compiled
        while the JIT is enabled does not take @ref PCRE2_USE_OFFSET_LIMIT, so when the interpreter
        runs it (the JIT could not compile it, or the retry after the JIT stack limit), the search
        only fails at once a match on a subject without the required code unit after the start offset.

        @param pattern the compiled UTF-8 pattern bytes, or \c nullptr if unavailable
        @param len the length of @a pattern in bytes
     */
    DLLLOCAL void jitCompile(const char* pattern = nullptr, size_t len = 0);

    //! Returns true if PCRE2 JIT is enabled and allowed for this pattern and options
    DLLLOCAL bool canJitCompile(const char* pattern, size_t len) const;

    //! Returns true if a short one-shot splitRegex() pattern must compile JIT upfront rather than deferring to the
    //! interpreter (e.g. patterns containing PCRE2 (*...) limit verbs, qore#9534)
    DLLLOCAL static bool patternRequiresUpfrontJit(const char* pattern, size_t len);

    //! Looks up or compiles a runtime regex in the bounded per-thread LRU cache (qore#10340)
    /** Keyed by the exact UTF-8 pattern bytes and the base PCRE2 compile-option bitmask (which uniquely determines
        the exact \c pcre2_compile() flags).  Defers JIT compilation on the first use of short subjects
        (< @ref ONESHOT_JIT_THRESHOLD) unless @ref patternRequiresUpfrontJit() requires upfront JIT, and promotes to
        JIT on the second hit or on a long subject.  Entries whose compiled footprint
        (\c PCRE2_INFO_SIZE + \c PCRE2_INFO_JITSIZE) exceeds @ref RUNTIME_CACHE_MAX_COMPILED_SIZE are not kept in
        the cache (and are dropped if deferred JIT pushes them over the cap).  Patterns are compiled without the
        cache while the process ends.  Under \c QORE_PCRE2_NO_JIT / Valgrind, caches the non-JIT compiled code and
        skips JIT cleanly.
    */
    DLLLOCAL static std::shared_ptr<CachedPcre2Entry> getCachedRegex(const char* pattern, size_t len,
            int opts, size_t subject_len, ExceptionSink* xsink);

    //! Compiles deferred PCRE2 JIT code on demand for a single-threaded one-shot regex (qore#9534)
    /** @return true if JIT code was successfully attached to @a p
    */
    DLLLOCAL bool jitCompileDeferred();

    //! Returns true if the pattern was compiled
    /** The parser keeps the object of a pattern that could not be compiled until the parse ends with the recorded
        error, and code can run before that (ex: a function that the initializer of a constant calls)
    */
    DLLLOCAL bool isCompiled() const {
        return p;
    }

    //! Checks that the pattern was compiled; must be called before the pattern is used
    /** @param xsink if not nullptr, the exception sink for the \c REGEX-COMPILATION-ERROR exception

        @return 0 if the pattern was compiled, -1 if not
    */
    DLLLOCAL int checkCompiled(ExceptionSink* xsink) const {
        return p ? 0 : notCompiled(xsink);
    }

    //! Returns the compiled pattern, or nullptr if it could not be compiled
    DLLLOCAL const pcre2_code* getCode() const {
        return p;
    }

    //! Runs a match in a call that a sandbox governs and checks the limits while it runs (see qore_regex_match())
    /** PCRE2 does not return before it has found a match or that there is none: it tries each start offset, and an
        attempt at one can read the rest of the subject many times, so the time is not bounded by the size of the
        subject.  Its match limit counts the steps of one attempt only.

        - A pattern with a callout at its start runs with a lower match limit: the function that it calls before each
          attempt checks the limits.  PCRE2 still skips the start offsets where no match can start.
        - An attempt that needs more steps runs again with a pattern that calls a function before each of its items
          (@ref PCRE2_AUTO_CALLOUT), where the limits are checked; it is several times slower.  The matches are the
          same.
        - So does a pattern for which a start offset is more than the place where the attempts start (\c \\G, a
          backtracking verb), or that PCRE2's interpreter runs, except on a short subject.
        - A pattern that is too large for a callout before each item runs with that at its start only, and with a match
          limit that keeps an attempt short: an attempt that needs more steps ends with the error of that limit.

        Both patterns are compiled when they are needed first.
    */
    DLLLOCAL int matchLimited(PCRE2_SPTR8 subject, PCRE2_SIZE length, PCRE2_SIZE startoffset, uint32_t options,
            pcre2_match_data* md, QorePcre2SubjectScan* scan, ExceptionSink* xsink) const;

    //! Runs a match that can take long in a call that no sandbox governs, so that a cancellation of the thread ends it
    /** The thread's match context has a low match limit; the match that reaches it, and a match on a subject of
        @ref qore_regex_long_subject or more bytes, comes here:
        - the pattern is matched at a number of start offsets at once, then the thread looks for a cancellation, and so
          on; the number depends on the time that it takes;
        - an attempt that needs many steps is made with a callout before each item and with PCRE2's own match limit, or
          without these callouts if the pattern is too large for them;
        - a pattern with \\G or a backtracking verb, and one that is anchored, is matched at all start offsets at once,
          until an attempt needs many steps;
        - a pattern that PCRE2's interpreter runs is matched at all start offsets at once with a callout at its start,
          and only an attempt that needs many steps is made alone.

        For the others, a callout at the start of the pattern would be simpler, but with it PCRE2's JIT reads a run of
        characters that the pattern starts with again at each start offset.

        The results, also the error of PCRE2's own match limit, are those of a match without callouts.

        @param xsink the exception sink for the exception of the cancellation, or nullptr: the match is not cancelled
        @param many_steps true if the match has already reached the first match limit
    */
    DLLLOCAL int matchLong(PCRE2_SPTR8 subject, PCRE2_SIZE length, PCRE2_SIZE startoffset, uint32_t options,
            pcre2_match_data* md, QorePcre2SubjectScan* scan, ExceptionSink* xsink, bool many_steps = false) const;

protected:
    //! Runs a match with PCRE2's own match limit and without callouts
    DLLLOCAL int matchUnlimited(PCRE2_SPTR8 subject, PCRE2_SIZE length, PCRE2_SIZE startoffset, uint32_t options,
            pcre2_match_data* md, QorePcre2SubjectScan* scan) const;

    //! Returns the code for matchLimited(), which is kept with the compiled pattern
    DLLLOCAL const LimitedCodes& getLimitedCodes() const {
        return cached_entry ? cached_entry->limited : limited;
    }

    //! Returns the pattern compiled with callouts, or nullptr if it cannot be compiled with them
    /** @param code the member of LimitedCodes to return: \c start_code, \c stop_code or \c window_code
    */
    DLLLOCAL const pcre2_code* getLimitedCode(std::atomic<pcre2_code*>& code) const;

    //! Compiles PCRE2 JIT code unconditionally onto @a p; returns true on success
    DLLLOCAL bool compileJitNow();

    pcre2_code* p = nullptr;
    std::shared_ptr<CachedPcre2Entry> cached_entry;
    //! the code for matchLimited() of a pattern that is not in the cache; see getLimitedCodes()
    LimitedCodes limited;
    QoreString* str = nullptr;
    int options = PCRE2_UTF;
    std::string pattern_cache;  //!< preserved for AOT serialization
    //! true if \a pattern_cache holds the pattern, which can be empty
    bool has_pattern_cache = false;
    //! true if a single-threaded one-shot regex deferred JIT compilation and may compile lazily on limit errors
    bool jit_deferred = false;

    //! Raises the exception of checkCompiled(); returns -1
    DLLLOCAL int notCompiled(ExceptionSink* xsink) const;
};

inline QoreRegexGlobalMatch::QoreRegexGlobalMatch(const QoreRegexBase& re, const char* subject, size_t length,
        pcre2_match_data* md, QoreRegexBase* jit_fallback)
        : re(re), subject(subject), length(length), md(md), jit_fallback(jit_fallback) {
}

static inline int qore_regex_host_match(const QoreRegexBase& re, PCRE2_SPTR8 subject, PCRE2_SIZE length,
        PCRE2_SIZE startoffset, uint32_t options, pcre2_match_data* md, QorePcre2SubjectScan* scan,
        ExceptionSink* xsink, bool jit_deferred) {
    if (startoffset + qore_regex_long_subject > length) [[likely]] {
        int rc = qore_pcre2_match(re.getCode(), subject, length, startoffset, options, md, scan);
        if (rc != PCRE2_ERROR_MATCHLIMIT || jit_deferred) [[likely]] {
            return rc;
        }
        return re.matchLong(subject, length, startoffset, options, md, scan, xsink, true);
    }
    return re.matchLong(subject, length, startoffset, options, md, scan, xsink);
}

static inline int qore_regex_match(const QoreRegexBase& re, PCRE2_SPTR8 subject, PCRE2_SIZE length,
        PCRE2_SIZE startoffset, uint32_t options, pcre2_match_data* md, QorePcre2SubjectScan* scan,
        ExceptionSink* xsink) {
    if (xsink && qore_sandbox_governs_call()) [[unlikely]] {
        return re.matchLimited(subject, length, startoffset, options, md, scan, xsink);
    }
    return qore_regex_host_match(re, subject, length, startoffset, options, md, scan, xsink);
}

#endif
