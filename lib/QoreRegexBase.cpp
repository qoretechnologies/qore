/*
    QoreRegexBase.cpp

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
#include "qore/intern/QoreRegexBase.h"
#include "qore/intern/IconvHelper.h"
#include "qore/intern/QoreValgrind.h"
#include "qore/intern/qore_thread_intern.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <unordered_map>

namespace {
struct QorePcre2Version {
    int major;
    int minor;
};

//! Minimum runtime PCRE2 version whose JIT engine is free of the pre-10.43 wrong-match bugs (qore#9996)
constexpr QorePcre2Version qore_pcre2_min_jit_version{10, 43};

bool qore_pcre2_parse_version(const char* str, int& major, int& minor) {
    if (!str) {
        return false;
    }
    char* end1 = nullptr;
    long maj = std::strtol(str, &end1, 10);
    if (!end1 || end1 == str || *end1 != '.' || maj < 0) {
        return false;
    }
    char* end2 = nullptr;
    long min = std::strtol(end1 + 1, &end2, 10);
    if (!end2 || end2 == end1 + 1 || min < 0) {
        return false;
    }
    major = static_cast<int>(maj);
    minor = static_cast<int>(min);
    return true;
}

const char* qore_pcre2_runtime_version_str() {
    static constinit QoreLazyValue<std::string> ver([]() -> std::string {
        PCRE2_UCHAR buf[64];
        int rc = pcre2_config(PCRE2_CONFIG_VERSION, buf);
        if (rc < 0) {
            return std::string();
        }
        buf[sizeof(buf) - 1] = '\0';
        return std::string(reinterpret_cast<const char*>(buf));
    });
    return ver.get().c_str();
}

bool qore_pcre2_runtime_version_supports_jit() {
    static constinit QoreLazyValue<bool> supported([]() -> bool {
        int major = 0;
        int minor = 0;
        if (!qore_pcre2_parse_version(qore_pcre2_runtime_version_str(), major, minor)) {
            return false;
        }
        return major > qore_pcre2_min_jit_version.major
            || (major == qore_pcre2_min_jit_version.major && minor >= qore_pcre2_min_jit_version.minor);
    });
    return supported.get();
}
}

// read once, at the first call; set QORE_PCRE2_NO_JIT before starting Qore, including embedded runtimes
bool qore_pcre2_jit_enabled() {
    static constinit QoreLazyValue<bool> enabled_setting([]() -> bool {
        // PCRE2 versions older than 10.43 have JIT wrong-match bugs even on simple patterns such as
        // (a|)\w*.+ on "a" as well as possessive quantifiers and atomic groups; disable JIT completely
        // when linked at runtime against PCRE2 < 10.43 (qore#9996).
        if (!qore_pcre2_runtime_version_supports_jit()) {
            return false;
        }
        QoreEnvironmentValue value_holder("QORE_PCRE2_NO_JIT");
        const char* value = value_holder.c_str();
        if (value) {
            if (!std::strcmp(value, "1")) {
                return false;
            }
            // An explicit "0" forces PCRE2 JIT on even under Valgrind (for example, to memcheck
            // Qore's JIT-only paths against a PCRE2 built with --enable-valgrind).
            if (!std::strcmp(value, "0")) {
                return true;
            }
        }
        // PCRE2's JIT SIMD fast-forward engine (upstream src/pcre2_jit_simd_inc.h, disabled only when
        // PCRE2 itself is built with --enable-valgrind / SUPPORT_VALGRIND) performs aligned vector loads
        // past the subject end within the aligned block and masks off the trailing bytes.  Distribution
        // libpcre2 packages are built without SUPPORT_VALGRIND, so Valgrind memcheck reports false-positive
        // uninitialised-value errors on spare buffer capacity with unsymbolized JIT frames (qore#8475).
        // Fall back to PCRE2's interpreter automatically when running under any Valgrind tool.
        return !qore_running_under_valgrind();
    });
    const bool enabled = enabled_setting.get();
    return enabled;
}

namespace {

struct RegexCacheKey {
    std::string pattern;          //!< Exact UTF-8 bytes passed to pcre2_compile()
    uint32_t base_compile_opts;   //!< Base PCRE2 compile-option bitmask (uniquely determines compile_opts)

    bool operator==(const RegexCacheKey& o) const {
        return base_compile_opts == o.base_compile_opts && pattern == o.pattern;
    }
};

struct RegexCacheKeyHash {
    size_t operator()(const RegexCacheKey& k) const {
        size_t h = std::hash<std::string>{}(k.pattern);
        return h ^ (static_cast<size_t>(k.base_compile_opts) * 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2));
    }
};

struct RegexThreadCache {
    struct Slot {
        std::shared_ptr<QoreRegexBase::CachedPcre2Entry> entry;
        uint64_t stamp = 0;
    };
    std::unordered_map<RegexCacheKey, Slot, RegexCacheKeyHash> map;
    uint64_t clock = 0;
};

static size_t pcre2_compiled_footprint(const pcre2_code* code) {
    size_t code_size = 0;
    size_t jit_size = 0;
    pcre2_pattern_info(code, PCRE2_INFO_SIZE, &code_size);
    pcre2_pattern_info(code, PCRE2_INFO_JITSIZE, &jit_size);
    return code_size + jit_size;
}

//! The calling thread's PCRE2 match context, JIT stack, and runtime regex cache.
/** A JIT stack must not be used by two threads at the same time, so each thread owns one; the match
    context exists to carry it.

    This is deliberately a trivially-destructible aggregate: it therefore has no thread-exit
    destructor of its own and its storage stays valid for the entire life of the thread.  The
    pointers are released by qore_pcre2_thread_cleanup below, which does have a destructor; keeping
    the two separate means a regular expression evaluated after that cleanup has run (for example
    from an object destructor executed during thread teardown, which on glibc happens after C++
    thread_local destructors) safely falls back to PCRE2's defaults and compiles patterns without
    the cache instead of using freed state.
 */
struct qore_pcre2_thread_data {
    pcre2_match_context* mc = nullptr;
    pcre2_jit_stack* js = nullptr;
    RegexThreadCache* regex_cache = nullptr;
    //! set when the context could not be created or has already been released; no (re)allocation
    bool disabled = false;
    //! set when the runtime regex cache could not be created or has already been released
    bool cache_disabled = false;
};

thread_local qore_pcre2_thread_data q_pcre2_td;

//! Releases the calling thread's match context, JIT stack, and runtime regex cache when the thread terminates
class qore_pcre2_thread_cleanup {
public:
    ~qore_pcre2_thread_cleanup() {
        q_pcre2_td.disabled = true;
        q_pcre2_td.cache_disabled = true;
        delete q_pcre2_td.regex_cache;
        q_pcre2_td.regex_cache = nullptr;
        // the context is released first; it refers to the JIT stack
        if (q_pcre2_td.mc) {
            pcre2_match_context_free(q_pcre2_td.mc);
            q_pcre2_td.mc = nullptr;
        }
        if (q_pcre2_td.js) {
            pcre2_jit_stack_free(q_pcre2_td.js);
            q_pcre2_td.js = nullptr;
        }
    }
};

//! Returns the calling thread's runtime regex cache, or nullptr while the process ends or on allocation failure
RegexThreadCache* qore_pcre2_thread_regex_cache() {
    if (q_pcre2_td.regex_cache || q_pcre2_td.cache_disabled) {
        return q_pcre2_td.regex_cache;
    }

    static thread_local qore_pcre2_thread_cleanup cleanup;
    (void)cleanup;

    RegexThreadCache* c = new (std::nothrow) RegexThreadCache;
    if (!c) {
        q_pcre2_td.cache_disabled = true;
        return nullptr;
    }
    q_pcre2_td.regex_cache = c;
    return c;
}

//! Returns the size of all code of an entry, also of that for matchLimited()
size_t cached_entry_footprint(const QoreRegexBase::CachedPcre2Entry& entry) {
    size_t rv = 0;
    for (const pcre2_code* code : {static_cast<const pcre2_code*>(entry.p),
            static_cast<const pcre2_code*>(entry.limited.start_code.load(std::memory_order_acquire)),
            static_cast<const pcre2_code*>(entry.limited.stop_code.load(std::memory_order_acquire)),
            static_cast<const pcre2_code*>(entry.limited.window_code.load(std::memory_order_acquire))}) {
        rv += code ? pcre2_compiled_footprint(code) : 0;
    }
    return rv;
}

void evict_cached_regex_entry(const QoreRegexBase::CachedPcre2Entry* target) {
    RegexThreadCache* cache = q_pcre2_td.regex_cache;
    if (!cache || !target) {
        return;
    }
    for (auto it = cache->map.begin(); it != cache->map.end(); ++it) {
        if (it->second.entry.get() == target) {
            cache->map.erase(it);
            return;
        }
    }
}

//! Returns PCRE2's default match limit
static uint32_t qore_pcre2_default_match_limit() {
    static constinit QoreLazyValue<uint32_t> match_limit([]() -> uint32_t {
        uint32_t limit = 0;
        return pcre2_config(PCRE2_CONFIG_MATCHLIMIT, &limit) < 0 || !limit ? 10000000 : limit;
    });
    return match_limit.get();
}

//! The match limit of the thread's match context: PCRE2's own one is used when a match needs more steps
/** A match that reaches it is made again so that it can be cancelled (QoreRegexBase::matchLong()).  The limit counts
    for each attempt, so all attempts together on a subject that is shorter than qore_regex_long_subject take a second
    or two at most.  It is always set, so an ordinary match costs nothing more, and one that is made again has lost no
    more than the time of these steps for each attempt.
*/
static uint32_t qore_regex_first_match_limit() {
    return std::min<uint32_t>(2000, qore_pcre2_default_match_limit());
}

//! The match limit of an attempt between two checks for a cancellation: it takes a few milliseconds
static uint32_t qore_regex_checked_match_limit() {
    return std::min<uint32_t>(400000, qore_pcre2_default_match_limit());
}

//! Returns the calling thread's match context, creating it on first use
/** Returns nullptr if the context could not be created or has already been released at thread exit;
    pcre2_match() then applies its own defaults, which is correct, just without our JIT stack.
 */
pcre2_match_context* qore_pcre2_thread_match_context() {
    if (q_pcre2_td.mc || q_pcre2_td.disabled) {
        return q_pcre2_td.mc;
    }

    // registers the thread-exit cleanup on first use
    static thread_local qore_pcre2_thread_cleanup cleanup;
    (void)cleanup;

    pcre2_match_context* mc = pcre2_match_context_create(nullptr);
    if (!mc) {
        // do not retry on every match
        q_pcre2_td.disabled = true;
        return nullptr;
    }
    // the JIT stack is optional; without one the JIT uses a 32 KB buffer on the machine stack
    q_pcre2_td.js = pcre2_jit_stack_create(qore_pcre2_jit_stack_start_size, qore_pcre2_jit_stack_max_size,
        nullptr);
    if (q_pcre2_td.js) {
        pcre2_jit_stack_assign(mc, nullptr, q_pcre2_td.js);
    }
    pcre2_set_match_limit(mc, qore_regex_first_match_limit());
    q_pcre2_td.mc = mc;
    return mc;
}
}

//! Returns true if \a pattern contains any PCRE2 backtracking control verb
/** Covers (*SKIP), (*PRUNE), (*COMMIT), (*THEN), (*ACCEPT), (*FAIL), (*F), (*MARK), and (*:NAME)
    (including named (*VERB:NAME) forms).  Patterns without "(*" return false in a single scan; non-backtracking
    (*...) options/assertions such as (*UTF), (*CRLF), (*LIMIT_DEPTH=...), and (*atomic:...) return false and keep
    JIT (qore#9660).

    Keep in sync with modules/tokenizer/src/pretokenizers/SplitPreTokenizer.cpp.
*/
static bool pattern_has_backtracking_control_verb(const char* pattern, size_t len) {
    if (!pattern) {
        return true;
    }
    std::string_view sv(pattern, len);
    size_t pos = 0;
    while ((pos = sv.find("(*", pos)) != std::string_view::npos) {
        pos += 2;
        std::string_view rest = sv.substr(pos);
        if (rest.starts_with("SKIP")
                || rest.starts_with("PRUNE")
                || rest.starts_with("COMMIT")
                || rest.starts_with("THEN")
                || rest.starts_with("ACCEPT")
                || rest.starts_with("FAIL")
                || rest.starts_with("MARK")
                || rest.starts_with(":")
                || rest.starts_with("F)")
                || rest.starts_with("F:")) {
            return true;
        }
    }
    return false;
}

#ifdef DEBUG
//! the number of subject bytes that the matches of the current thread had PCRE2 check for valid UTF-8
static thread_local int64 regex_utf_check_bytes = 0;

int64 q_get_regex_utf_check_bytes() {
    return regex_utf_check_bytes;
}

//! the number of PCRE2 JIT compilations performed by the current thread
static thread_local int64 regex_jit_compile_count = 0;

int64 q_get_regex_jit_compile_count() {
    return regex_jit_compile_count;
}

const char* q_get_pcre2_version() {
    return qore_pcre2_runtime_version_str();
}
#endif

bool qore_pcre2_pattern_can_jit(const char* pattern, size_t len, uint32_t compile_options) {
    if (!qore_pcre2_jit_enabled()) {
        return false;
    }
    // Fall back conservatively to the interpreter when the compiled source is unavailable.
    if (!pattern) {
        return false;
    }
    // The JIT is wrong or slow with backtracking control verbs in every version of PCRE2 (qore#9660): before 10.50,
    // its single-character optimizations can give another result than the interpreter (PCRE2 #1039/#1050); 10.50
    // leaves them out for such a pattern, which then takes quadratic time on a subject over 500,000 bytes that does
    // not contain the pattern's required code unit, while the interpreter stays linear.  The JIT can also retry past
    // the required start offset of an anchored pattern after (*SKIP), e.g. a(*SKIP)(*FAIL)| on "ab" (qore#9259,
    // qore#9534).
    if (pattern_has_backtracking_control_verb(pattern, len)) {
        return false;
    }
    // PCRE2 10.43+ JIT can miscompile variable-length lookbehinds (e.g. 1(?<=1a?$) on "1a",
    // x(?<=x(?:yz)?$) on "xyz"; qore#9996).  Every PCRE2 lookbehind construct begins with "(?<"
    // ((?<=...), (?<!...), (?<*...)) or "(*" ((*plb:...), (*positive_lookbehind:...), (*nlb:...),
    // (*negative_lookbehind:...), (*naplb:...), (*non_atomic_positive_lookbehind:...)); patterns
    // containing neither cannot contain a lookbehind and need no second compile.
    std::string_view sv(pattern, len);
    const bool has_lb_prefix = sv.find("(?<") != std::string_view::npos;
    const bool has_verb_prefix = sv.find("(*") != std::string_view::npos;
    if (!has_lb_prefix && !has_verb_prefix) {
        return true;
    }
#if defined(PCRE2_MAJOR) && defined(PCRE2_MINOR) \
        && (PCRE2_MAJOR > 10 || (PCRE2_MAJOR == 10 && PCRE2_MINOR >= 43))
    pcre2_compile_context* cc = pcre2_compile_context_create(nullptr);
    if (!cc) {
        return false;
    }
    ON_BLOCK_EXIT(pcre2_compile_context_free, cc);
    pcre2_set_max_varlookbehind(cc, 0);
    int errorcode = 0;
    PCRE2_SIZE erroroffset = 0;
    pcre2_code* probe = pcre2_compile(reinterpret_cast<PCRE2_SPTR8>(pattern), len, compile_options,
        &errorcode, &erroroffset, cc);
    if (!probe) {
        // The pattern already compiled with the default variable-length lookbehind limit, so failing
        // when max_varlookbehind is 0 means the pattern uses a variable-length lookbehind (or OOM,
        // failing closed to the interpreter).
        return false;
    }
    pcre2_code_free(probe);
    return true;
#else
    // Built with PCRE2 < 10.43 headers (without pcre2_set_max_varlookbehind()) and linked at runtime
    // against PCRE2 >= 10.43: conservatively skip JIT for any lookbehind ((?<=, (?<!, (?<*, or (*...)
    // pattern while still keeping JIT on for named captures (?<name>...).
    if (has_verb_prefix || sv.find("(?<=") != std::string_view::npos
            || sv.find("(?<!") != std::string_view::npos
            || sv.find("(?<*") != std::string_view::npos) {
        return false;
    }
    return true;
#endif
}

bool QoreRegexBase::canJitCompile(const char* pattern, size_t len) const {
    return qore_pcre2_pattern_can_jit(pattern, len,
        static_cast<uint32_t>(options) | PCRE2_NEVER_BACKSLASH_C | qore_pcre2_compile_options());
}

bool QoreRegexBase::patternRequiresUpfrontJit(const char* pattern, size_t len) {
    // Fall back conservatively to upfront JIT when the compiled source is unavailable.
    if (!pattern) {
        return true;
    }
    // Embedded limit verbs ((*LIMIT_MATCH=...), (*LIMIT_DEPTH=...), (*LIMIT_HEAP=...)) and other PCRE2 (*...) special
    // constructs can produce different match results or limits between PCRE2's interpreter and JIT (qore#9534).
    // Compile JIT upfront (still respecting canJitCompile(), so patterns with backtracking control verbs stay on the
    // interpreter) so short one-shot splitRegex() matches develop, regex(), StringRegexSplitIterator, and >= 256-byte
    // subjects identically.
    return std::string_view(pattern, len).find("(*") != std::string_view::npos;
}

int QoreRegexGlobalMatch::handleMatchError(int rc, ExceptionSink* xsink) {
    // PCRE2's interpreter enforces MATCHLIMIT more strictly than JIT, enforces DEPTHLIMIT/HEAPLIMIT which JIT
    // ignores, and reports RECURSELOOP (-52) where JIT reports MATCHLIMIT (-47). When a short one-shot splitRegex()
    // deferred JIT compilation, lazily compile JIT and retry the exact same match so results and error codes match
    // JIT identically (qore#9534).
    if (jit_fallback && (rc == PCRE2_ERROR_MATCHLIMIT || rc == PCRE2_ERROR_DEPTHLIMIT
            || rc == PCRE2_ERROR_HEAPLIMIT || rc == PCRE2_ERROR_RECURSELOOP)) {
        QoreRegexBase* fallback = jit_fallback;
        jit_fallback = nullptr;
        // without JIT code, a match that reached the first match limit of the thread's match context goes on with
        // PCRE2's own one (QoreRegexBase::matchLong())
        if (qore_pcre2_jit_compile_deferred(fallback) || rc == PCRE2_ERROR_MATCHLIMIT) {
            // The interpreter already validated UTF-8 before hitting the limit / recursion loop.
            utf_checked = true;
            rc = qore_regex_match(re, reinterpret_cast<PCRE2_SPTR8>(subject), length, start,
                options | PCRE2_NO_UTF_CHECK, md, &scan, xsink);
            assert(rc);
            if (rc >= 1) {
                return rc;
            }
        }
    }
    done = true;
    if (qore_pcre2_check_match_error(rc, xsink, subject, length)) {
        assert(!xsink || *xsink);
        return -1;
    }
    return 0;
}

static bool compile_jit_code(pcre2_code* code) {
    assert(code);
#ifdef DEBUG
    ++regex_jit_compile_count;
#endif
    // ignore errors in callers that fall back to the interpreter; return whether JIT code was attached
    return pcre2_jit_compile(code, PCRE2_JIT_COMPLETE) == 0;
}

bool QoreRegexBase::compileJitNow() {
    assert(p);
    return compile_jit_code(p);
}

int QoreRegexBase::notCompiled(ExceptionSink* xsink) const {
    if (xsink) {
        xsink->raiseException("REGEX-COMPILATION-ERROR", "the regular expression '%s' cannot be used, as it could not "
            "be compiled", pattern_cache.c_str());
    }
    return -1;
}

void QoreRegexBase::jitCompile(const char* pattern, size_t len) {
    assert(p);
    if (!canJitCompile(pattern, len)) {
        return;
    }
    compileJitNow();
}

bool QoreRegexBase::jitCompileDeferred() {
    assert(p);
    if (!jit_deferred) {
        return false;
    }
    jit_deferred = false;
    if (cached_entry) {
        cached_entry->jit_deferred = false;
    }
    bool ok = compileJitNow();
    if (ok && cached_entry && cached_entry_footprint(*cached_entry) > RUNTIME_CACHE_MAX_COMPILED_SIZE) {
        evict_cached_regex_entry(cached_entry.get());
    }
    return ok;
}

std::shared_ptr<QoreRegexBase::CachedPcre2Entry> QoreRegexBase::getCachedRegex(const char* pattern, size_t len,
        int opts, size_t subject_len, ExceptionSink* xsink) {
    if (!pattern) {
        pattern = "";
        len = 0;
    }
    // Compute the base PCRE2 compile-option bitmask (UTF/UCP/caseless/multiline/dotall/extended/anchored/ungreedy,
    // PCRE2_NEVER_BACKSLASH_C, and qore_pcre2_compile_options()).  Together with the exact pattern bytes this uniquely
    // determines can_jit and compile_opts, so cache hits skip qore_pcre2_pattern_can_jit().
    uint32_t base_compile_opts = static_cast<uint32_t>(opts) | PCRE2_NEVER_BACKSLASH_C | qore_pcre2_compile_options();

    // Patterns are compiled without the cache while the process ends (or when above the pattern length cap).
    RegexThreadCache* cache = (len <= RUNTIME_CACHE_MAX_PATTERN_LEN) ? qore_pcre2_thread_regex_cache() : nullptr;
    RegexCacheKey key;
    if (cache) {
        key.pattern.assign(pattern, len);
        key.base_compile_opts = base_compile_opts;
        auto it = cache->map.find(key);
        if (it != cache->map.end()) {
            it->second.stamp = ++cache->clock;
            std::shared_ptr<CachedPcre2Entry> ent = it->second.entry;
            ++ent->hits;
            // Promote deferred JIT on 2nd hit or when a long subject arrives (no-op when JIT is disabled)
            if (ent->jit_deferred && (ent->hits >= 2 || subject_len >= ONESHOT_JIT_THRESHOLD)) {
                ent->jit_deferred = false;
                compile_jit_code(ent->p);
                // Re-check compiled footprint after JIT attachment; drop from cache if over the cap while the
                // current call keeps its own shared_ptr.
                if (cached_entry_footprint(*ent) > RUNTIME_CACHE_MAX_COMPILED_SIZE) {
                    cache->map.erase(it);
                }
            }
            return ent;
        }
    }

    bool can_jit = qore_pcre2_pattern_can_jit(pattern, len, base_compile_opts);
    uint32_t compile_opts = can_jit ? base_compile_opts : (base_compile_opts | PCRE2_USE_OFFSET_LIMIT);

    int errorcode;
    PCRE2_SIZE eo;
    pcre2_code* raw_code = pcre2_compile(reinterpret_cast<PCRE2_SPTR8>(pattern), len, compile_opts,
        &errorcode, &eo, nullptr);
    if (!raw_code) {
        PCRE2_UCHAR buffer[qore_pcre2_errorbuf_size];
        pcre2_get_error_message(errorcode, buffer, sizeof(buffer));
        xsink->raiseException("REGEX-COMPILATION-ERROR", "Regular expression compilation failed at %lu ('%s'): %s",
            eo, pattern, buffer);
        return nullptr;
    }

    std::unique_ptr<pcre2_code, decltype(&pcre2_code_free)> owned_code(raw_code, &pcre2_code_free);
    auto ent = std::make_shared<CachedPcre2Entry>();
    ent->p = owned_code.release();
    ent->hits = 1;
    ent->limited.set(pattern, len, compile_opts, can_jit);
    if (can_jit) {
        if (subject_len >= ONESHOT_JIT_THRESHOLD || patternRequiresUpfrontJit(pattern, len)) {
            compile_jit_code(ent->p);
        } else {
            ent->jit_deferred = true;
        }
    }

    if (cache && pcre2_compiled_footprint(ent->p) <= RUNTIME_CACHE_MAX_COMPILED_SIZE) {
        if (cache->map.size() >= RUNTIME_CACHE_MAX_ENTRIES) {
            auto victim = cache->map.begin();
            for (auto it = std::next(victim); it != cache->map.end(); ++it) {
                if (it->second.stamp < victim->second.stamp) {
                    victim = it;
                }
            }
            cache->map.erase(victim);
        }
        cache->map.emplace(std::move(key), RegexThreadCache::Slot{ent, ++cache->clock});
    }
    return ent;
}

bool qore_pcre2_jit_compile_deferred(QoreRegexBase* re) {
    return re && re->jitCompileDeferred();
}

#ifdef DEBUG
QoreHashNode* qore_pcre2_debug_regex_cache_stats(ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    int64 entries = 0;
    int64 total_bytes = 0;
    int64 max_entry_bytes = 0;
    if (RegexThreadCache* cache = q_pcre2_td.regex_cache) {
        entries = static_cast<int64>(cache->map.size());
        for (const auto& kv : cache->map) {
            int64 sz = kv.second.entry ? static_cast<int64>(cached_entry_footprint(*kv.second.entry)) : 0;
            total_bytes += sz;
            if (sz > max_entry_bytes) {
                max_entry_bytes = sz;
            }
        }
    }
    h->setKeyValue("entries", entries, xsink);
    h->setKeyValue("total_bytes", total_bytes, xsink);
    h->setKeyValue("max_entry_bytes", max_entry_bytes, xsink);
    return h.release();
}
#endif

uint32_t qore_pcre2_compile_options() {
    static constinit QoreLazyValue<uint32_t> compile_options([]() -> uint32_t {
        uint32_t jit = 0;
        // the interpreter runs the matches without the JIT, or with a PCRE2 library that has none
        if (!qore_pcre2_jit_enabled() || pcre2_config(PCRE2_CONFIG_JIT, &jit) < 0 || !jit) {
            return PCRE2_USE_OFFSET_LIMIT;
        }
        return 0;
    });
    return compile_options.get();
}

//! Returns the offset of the last occurrence of \a cu or \a cu2 in [\a from, \a length) of \a subject
/** @return the offset, or PCRE2_UNSET if neither is there
*/
static PCRE2_SIZE qore_pcre2_last_code_unit(PCRE2_SPTR8 subject, PCRE2_SIZE from, PCRE2_SIZE length, uint8_t cu,
        uint8_t cu2) {
#ifdef HAVE_MEMRCHR
    // glibc's memrchr() reads many bytes at a time; the other case is looked for only after the last code unit
    const void* p = memrchr(subject + from, cu, length - from);
    PCRE2_SIZE last = p ? static_cast<PCRE2_SIZE>(static_cast<PCRE2_SPTR8>(p) - subject) : PCRE2_UNSET;
    if (cu2 != cu) {
        PCRE2_SIZE after = last == PCRE2_UNSET ? from : last + 1;
        p = memrchr(subject + after, cu2, length - after);
        if (p) {
            last = static_cast<PCRE2_SIZE>(static_cast<PCRE2_SPTR8>(p) - subject);
        }
    }
    return last;
#else
    for (PCRE2_SIZE i = length; i > from;) {
        --i;
        if (subject[i] == cu || subject[i] == cu2) {
            return i;
        }
    }
    return PCRE2_UNSET;
#endif
}

//! Finds the last start offset at which a match of the pattern can start: that of its required code unit
/** The code unit counts in either case, if it is a letter: the pattern does not tell whether it is caseless.

    @param code the pattern; with \a scan, it is the same for all matches of the sequence
    @param last the offset of the last occurrence at or after \a startoffset, or PCRE2_UNSET if there is none, so that
    no match can start at or after \a startoffset

    @return false if the pattern has no required code unit; \a last is not set then
*/
static bool qore_pcre2_last_start(const pcre2_code* code, PCRE2_SPTR8 subject, PCRE2_SIZE length,
        PCRE2_SIZE startoffset, QorePcre2SubjectScan* scan, PCRE2_SIZE& last) {
    uint32_t all_options = 0, last_type = 0, last_cu = 0;
    if (pcre2_pattern_info(code, PCRE2_INFO_ALLOPTIONS, &all_options)
            || pcre2_pattern_info(code, PCRE2_INFO_LASTCODETYPE, &last_type) || last_type != 1
            || pcre2_pattern_info(code, PCRE2_INFO_LASTCODEUNIT, &last_cu) || last_cu > 0xff
            // the other case of a code unit above 127 is a Unicode one only in this mode, which Qore does not use
            || (last_cu > 127 && (all_options & PCRE2_UCP) && !(all_options & PCRE2_UTF))) {
        return false;
    }
    uint8_t cu = static_cast<uint8_t>(last_cu);
    // the other case of an ASCII letter, which PCRE2's default character tables give a caseless pattern
    uint8_t cu2 = (cu >= 'a' && cu <= 'z') || (cu >= 'A' && cu <= 'Z') ? cu ^ 0x20 : cu;

    if (scan && scan->code == code && scan->subject == subject && scan->length == length
            && startoffset >= scan->from) {
        last = scan->last;
        if (last != PCRE2_UNSET && last < startoffset) {
            last = PCRE2_UNSET;
        }
        return true;
    }
    last = qore_pcre2_last_code_unit(subject, startoffset, length, cu, cu2);
    if (scan) {
        scan->code = code;
        scan->subject = subject;
        scan->length = length;
        scan->from = startoffset;
        scan->last = last;
    }
    return true;
}

//! Returns the result of a match for which there is no start offset
/** A subject that is not valid UTF-8 still gives PCRE2's error, which PCRE2 gives before it matches: with a match limit
    of 0, it then stops at its first step (one attempt of the pattern could take time quadratic in the size of the
    subject itself, as /\w+\w+@/)
*/
static int qore_pcre2_no_start(const pcre2_code* code, PCRE2_SPTR8 subject, PCRE2_SIZE length, PCRE2_SIZE startoffset,
        uint32_t options, pcre2_match_data* md, pcre2_match_context* mc) {
    if (options & PCRE2_NO_UTF_CHECK) {
        return PCRE2_ERROR_NOMATCH;
    }
    options |= PCRE2_ANCHORED | PCRE2_NO_JIT;
    if (!mc) {
        // without a match context; a match at the start offset would be the match
        return pcre2_match(code, subject, length, startoffset, options, md, mc);
    }
    pcre2_set_match_limit(mc, 0);
    int rc = pcre2_match(code, subject, length, startoffset, options, md, mc);
    pcre2_set_match_limit(mc, qore_regex_first_match_limit());
    return qore_pcre2_invalid_utf_error(rc) ? rc : PCRE2_ERROR_NOMATCH;
}

//! Runs a match with PCRE2's interpreter, which looks for the pattern's required code unit itself only on a subject
//! shorter than qore_pcre2_req_cu_cliff after the start offset (see QorePcre2SubjectScan)
/** On a longer subject, the match fails at once if the required code unit (in either case, if it is a letter: the
    pattern does not tell whether it is caseless) is not in the subject after the start offset, and otherwise does not
    start after its last occurrence (an offset limit, if the pattern was compiled with @ref PCRE2_USE_OFFSET_LIMIT): a
    match at such a start would need the code unit after it, as PCRE2's interpreter finds on a shorter subject.
    Neither changes the result of a match (the attempts that are not made cannot match, and a backtracking verb such
    as (*COMMIT) in them could only fail the match too), only the time that it takes (qore#8508).

    @param mc the match context, or nullptr for PCRE2's defaults
*/
static __attribute__((noinline)) int qore_pcre2_interpreter_match(const pcre2_code* code, PCRE2_SPTR8 subject,
        PCRE2_SIZE length, PCRE2_SIZE startoffset, uint32_t options, pcre2_match_data* md, pcre2_match_context* mc,
        QorePcre2SubjectScan* scan) {
    options |= PCRE2_NO_JIT;
    if (startoffset >= length || length - startoffset < qore_pcre2_req_cu_cliff
            || (options & (PCRE2_ANCHORED | PCRE2_PARTIAL_SOFT | PCRE2_PARTIAL_HARD))) {
        return pcre2_match(code, subject, length, startoffset, options, md, mc);
    }
    uint32_t all_options = 0;
    PCRE2_SIZE last;
    if (pcre2_pattern_info(code, PCRE2_INFO_ALLOPTIONS, &all_options) || (all_options & PCRE2_ANCHORED)
            || !qore_pcre2_last_start(code, subject, length, startoffset, scan, last)) {
        return pcre2_match(code, subject, length, startoffset, options, md, mc);
    }
    if (last == PCRE2_UNSET) {
        return qore_pcre2_no_start(code, subject, length, startoffset, options, md, mc);
    }
    // the interpreter finds the code unit itself for the starts from which the rest of the subject is shorter
    if (!mc || !(all_options & PCRE2_USE_OFFSET_LIMIT) || length - last <= qore_pcre2_req_cu_cliff) {
        return pcre2_match(code, subject, length, startoffset, options, md, mc);
    }
    pcre2_set_offset_limit(mc, last);
    int rc = pcre2_match(code, subject, length, startoffset, options, md, mc);
    pcre2_set_offset_limit(mc, PCRE2_UNSET);
    return rc;
}

//! The matches of qore_pcre2_match() other than one with the JIT on a subject shorter than qore_pcre2_req_cu_cliff
//! after the start offset: out of line, so that qore_pcre2_match() stays small enough to be inlined
static __attribute__((noinline)) int qore_pcre2_match_other(const pcre2_code* code, PCRE2_SPTR8 subject,
        PCRE2_SIZE length, PCRE2_SIZE startoffset, uint32_t options, pcre2_match_data* md,
        QorePcre2SubjectScan* scan) {
    // carries the match limit, and the offset limit of a match on a large subject
    pcre2_match_context* mc = qore_pcre2_thread_match_context();
    if (!qore_pcre2_jit_enabled()) {
        // also covers patterns with JIT code attached by an embedding application
        return qore_pcre2_interpreter_match(code, subject, length, startoffset, options, md, mc, scan);
    }
    // a pattern without JIT code (one that the JIT could not compile, or that was compiled without it) is matched by
    // the interpreter
    size_t jit_size = 0;
    if (!pcre2_pattern_info(code, PCRE2_INFO_JITSIZE, &jit_size) && !jit_size) {
        return qore_pcre2_interpreter_match(code, subject, length, startoffset, options, md, mc, scan);
    }
    int rc = pcre2_match(code, subject, length, startoffset, options, md, mc);
    if (rc == PCRE2_ERROR_JIT_STACKLIMIT) {
        rc = qore_pcre2_interpreter_match(code, subject, length, startoffset, options, md, mc, scan);
    }
    return rc;
}

//! Counts the bytes that a match checks for UTF-8 in a debug build
/** Qore compiles every pattern with PCRE2_UTF; without PCRE2_NO_UTF_CHECK, PCRE2 checks the subject from the start
    offset to its end
*/
static inline void qore_regex_count_utf_check([[maybe_unused]] PCRE2_SIZE length,
        [[maybe_unused]] PCRE2_SIZE startoffset, [[maybe_unused]] uint32_t options) {
#ifdef DEBUG
    if (!(options & PCRE2_NO_UTF_CHECK) && startoffset < length) {
        regex_utf_check_bytes += static_cast<int64>(length - startoffset);
    }
#endif
}

int qore_pcre2_match(const pcre2_code* code, PCRE2_SPTR8 subject, PCRE2_SIZE length,
        PCRE2_SIZE startoffset, uint32_t options, pcre2_match_data* md, QorePcre2SubjectScan* scan) {
    qore_regex_count_utf_check(length, startoffset, options);
    if (!qore_pcre2_jit_enabled() || (startoffset < length && length - startoffset >= qore_pcre2_req_cu_cliff)) {
        return qore_pcre2_match_other(code, subject, length, startoffset, options, md, scan);
    }
    pcre2_match_context* mc = qore_pcre2_thread_match_context();
    int rc = pcre2_match(code, subject, length, startoffset, options, md, mc);
    if (rc == PCRE2_ERROR_JIT_STACKLIMIT) {
        // the pattern needs more backtracking stack than qore_pcre2_jit_stack_max_size; the
        // interpreter uses heap frames bounded by PCRE2's heap limit instead, so retry with it
        rc = qore_pcre2_interpreter_match(code, subject, length, startoffset, options, md, mc, scan);
    }
    return rc;
}

//! The size of a subject on which QoreRegexBase::matchLimited() tries all start offsets at once
constexpr PCRE2_SIZE qore_regex_short_subject = 256;
//! The steps of an attempt times the size of the subject before the attempt is made with callouts: a step can read the
//! whole subject
constexpr size_t qore_regex_attempt_work = 1000000;
//! The number of steps that each attempt can make without callouts
constexpr uint32_t qore_regex_min_steps = 100;

//! The same for a pattern that is too large for a callout before each item: an attempt is not made again then
constexpr size_t qore_regex_large_attempt_work = 10000000000;
//! The number of steps that each attempt of such a pattern can make: a list of words needs one or more for each word
constexpr uint32_t qore_regex_large_min_steps = 100000;
//! The number of the callout at the start of a pattern
#define QORE_REGEX_START_CALLOUT "1"

namespace {
//! What the callouts of QoreRegexBase::matchLimited() need
struct QoreRegexCalloutData {
    ExceptionSink* xsink;
    //! where the last attempt started
    PCRE2_SIZE start;
    //! the work done since the thread was cancelled; see qore_check_work_cancel()
    size_t cancelled_work = 0;
    //! the bytes of the rest of the subject that count as one part of the work of an attempt
    size_t part_size = 100;
};
}

//! The number of start offsets that QoreRegexBase::matchLong() tries before it looks for a cancellation the first time
constexpr PCRE2_SIZE qore_regex_first_window = 256;
//! The same when an attempt has many steps
constexpr PCRE2_SIZE qore_regex_max_slow_window = 1024;
//! The number of start offsets that it can always try at once, if they take no time
/** On a large subject, it is a part of the subject, as each window can read the whole rest of it once
*/
constexpr PCRE2_SIZE qore_regex_max_window = 65536;

//! The bytes that an attempt without a check for a cancellation can read: this takes about two seconds
/** Each step can read the rest of the subject
*/
constexpr size_t qore_regex_unchecked_work = 20000000000;

//! The value of QoreRegexCalloutData::part_size when an attempt needed more steps than the first limit
/** Such attempts take much longer than it takes to read the subject
*/
constexpr size_t qore_regex_slow_part_size = 10;

//! Checks the limits and the cancellation of the thread after the given work, in parts of 100 bytes
/** @return 0 to go on, or -1 if an exception was raised
*/
static int qore_regex_check(QoreRegexCalloutData& data, size_t parts) {
    return qore_check_walk_limits(data.xsink, "regular expression match", parts)
        || qore_check_work_cancel(*data.xsink, "regular expression match", parts, data.cancelled_work) ? -1 : 0;
}

//! Checks the limits and the cancellation of the thread before an attempt or an item of the pattern
/** A match is no cancellation point, so that code that cleans up on a cancelled thread can use it: only one that goes
    on for long after the thread was cancelled ends with THREAD-CANCELLED

    @return 0 to go on; another value ends the match with this value
*/
static int qore_regex_callout(pcre2_callout_block* block, void* ptr) {
    QoreRegexCalloutData* data = static_cast<QoreRegexCalloutData*>(ptr);
    data->start = block->start_match;
    // an attempt or an item can read the rest of the subject
    const size_t parts = 1 + (block->subject_length - std::min(block->current_position, block->subject_length))
        / data->part_size;
    return qore_regex_check(*data, parts) ? PCRE2_ERROR_CALLOUT : 0;
}

//! Returns true if a match that starts further on in the subject finds the matches that one from the start would find
/** Not with \\G and not with a backtracking verb.  With a newline convention other than LF, which a verb at the start
    of the pattern or the build of the PCRE2 library sets, PCRE2 does not start an attempt between CR and LF
*/
static bool qore_regex_can_start_anywhere(const std::string& pattern) {
    static constinit QoreLazyValue<bool> newline_lf([]() -> bool {
        uint32_t newline = 0;
        return !pcre2_config(PCRE2_CONFIG_NEWLINE, &newline) && newline == PCRE2_NEWLINE_LF;
    });
    return newline_lf.get() && pattern.find("(*") == std::string::npos && pattern.find("\\G") == std::string::npos;
}

//! Returns true if matches that each try a part of the start offsets find what one match finds that tries all of them
/** Not with \\G and NOTEMPTY_ATSTART, which mean the start offset of the match, and not with a backtracking verb, with
    which an attempt can decide about the start offsets after it
*/
static bool qore_regex_can_divide(const std::string& pattern) {
    return !pattern_has_backtracking_control_verb(pattern.c_str(), pattern.size())
        && pattern.find("\\G") == std::string::npos && pattern.find("(*NOTEMPTY_ATSTART)") == std::string::npos;
}

//! Returns true if a callout at the start of the pattern always tells where the attempt started
/** Not if a pattern that calls itself as a whole has \\K, which sets the start that a later callout gets
*/
static bool qore_regex_callout_has_start(const std::string& pattern) {
    return pattern.find("\\K") == std::string::npos || (pattern.find("(?R") == std::string::npos
        && pattern.find("(?0") == std::string::npos && pattern.find("\\g") == std::string::npos);
}

//! Returns true if PCRE2's interpreter runs the code
static bool qore_regex_is_interpreted(const pcre2_code* code) {
    size_t jit_size = 0;
    return !qore_pcre2_jit_enabled() || pcre2_pattern_info(code, PCRE2_INFO_JITSIZE, &jit_size) || !jit_size;
}

//! Returns the size of the settings at the start of the pattern, such as (*CRLF), which nothing can stand before
static size_t qore_regex_settings_size(const std::string& pattern) {
    size_t rv = 0;
    while (!pattern.compare(rv, 2, "(*")) {
        const size_t end = pattern.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_=", rv + 2);
        if (end == std::string::npos || pattern[end] != ')'
                || pattern_has_backtracking_control_verb(pattern.c_str() + rv, end + 1 - rv)) {
            break;
        }
        rv = end + 1;
    }
    return rv;
}

const pcre2_code* QoreRegexBase::getLimitedCode(std::atomic<pcre2_code*>& code) const {
    pcre2_code* rv = code.load(std::memory_order_acquire);
    if (rv) {
        return rv;
    }
    int errorcode = 0;
    PCRE2_SIZE erroroffset = 0;
    const LimitedCodes& codes = getLimitedCodes();
    if (&code == &codes.start_code) {
        // PCRE2 passes over a callout when it looks for the characters with which a match can start.  The first
        // alternative of a pattern is tried in every attempt
        std::string source = codes.source;
        source.insert(qore_regex_settings_size(source), "(?C" QORE_REGEX_START_CALLOUT ")");
        rv = pcre2_compile(reinterpret_cast<PCRE2_SPTR8>(source.data()), source.size(),
            codes.options | PCRE2_USE_OFFSET_LIMIT, &errorcode, &erroroffset, nullptr);
    } else {
        rv = pcre2_compile(reinterpret_cast<PCRE2_SPTR8>(codes.source.data()), codes.source.size(),
            codes.options | PCRE2_USE_OFFSET_LIMIT | (&code == &codes.stop_code ? PCRE2_AUTO_CALLOUT : 0), &errorcode,
            &erroroffset, nullptr);
    }
    if (!rv) {
        return nullptr;
    }
    if (codes.can_jit) {
        // without JIT code, the interpreter runs the pattern
        pcre2_jit_compile(rv, PCRE2_JIT_COMPLETE);
    }
    pcre2_code* other = nullptr;
    if (!code.compare_exchange_strong(other, rv, std::memory_order_acq_rel, std::memory_order_acquire)) {
        // another thread was faster
        pcre2_code_free(rv);
        return other;
    }
    // this object keeps the entry when the cache drops it
    if (cached_entry && cached_entry_footprint(*cached_entry) > RUNTIME_CACHE_MAX_COMPILED_SIZE) {
        evict_cached_regex_entry(cached_entry.get());
    }
    return rv;
}

//! Returns true if the start of the last attempt that a callout got is a start offset for another match
/** Not with \\K, which sets the start of the match: a callout that comes after it, as in a pattern that calls itself,
    gets that one from JIT code
*/
static bool qore_regex_can_restart(const std::string& pattern) {
    return qore_regex_can_start_anywhere(pattern) && pattern.find("\\K") == std::string::npos;
}

int QoreRegexBase::matchLimited(PCRE2_SPTR8 subject, PCRE2_SIZE length, PCRE2_SIZE start, uint32_t options,
        pcre2_match_data* md, QorePcre2SubjectScan* scan, ExceptionSink* xsink) const {
    assert(p && xsink);
    pcre2_match_context* mc = qore_pcre2_thread_match_context();
    const PCRE2_SIZE rest = start < length ? length - start : 0;
    const LimitedCodes& codes = getLimitedCodes();
    const std::string& source = codes.source;
    // a pattern of characters only reads at most its own size at each start offset
    if (!mc || (rest * source.size() <= qore_regex_attempt_work
            && source.find_first_of("*+{?(\\") == std::string::npos)) {
        return matchUnlimited(subject, length, start, options, md, scan);
    }

    // PCRE2's JIT looks for a character that each match needs only in a subject that is not large, and with a callout
    // at the start of the pattern it reads a run of characters again at each start offset
    PCRE2_SIZE last;
    if (rest >= qore_regex_long_subject && !(options & (PCRE2_PARTIAL_SOFT | PCRE2_PARTIAL_HARD))
            && qore_pcre2_last_start(p, subject, length, start, scan, last) && last == PCRE2_UNSET) {
        return qore_pcre2_no_start(p, subject, length, start, options, md, mc);
    }

    QoreRegexCalloutData data{xsink, start};
    // runs the code with a match limit and with the callouts, and leaves nothing behind for the next match
    auto run = [&](const pcre2_code* code, size_t steps) -> int {
        pcre2_set_match_limit(mc, static_cast<uint32_t>(steps));
        pcre2_set_callout(mc, qore_regex_callout, &data);
        int rc = pcre2_match(code, subject, length, start, options, md, mc);
        if (rc == PCRE2_ERROR_JIT_STACKLIMIT && steps == qore_pcre2_default_match_limit()) {
            rc = pcre2_match(code, subject, length, start, options | PCRE2_NO_JIT, md, mc);
        }
        pcre2_set_callout(mc, nullptr, nullptr);
        pcre2_set_match_limit(mc, qore_regex_first_match_limit());
        return rc;
    };
    // the steps of an attempt, so that all of them read no more than the given number of bytes
    auto get_steps = [rest](size_t work, uint32_t min_steps) -> size_t {
        return std::clamp<size_t>(work / std::max<size_t>(rest, 1), min_steps, qore_pcre2_default_match_limit());
    };

    size_t jit_size = 0;
    const bool is_short = rest <= qore_regex_short_subject;
    if (is_short || (!pcre2_pattern_info(p, PCRE2_INFO_JITSIZE, &jit_size) && jit_size
            && qore_regex_can_start_anywhere(source))) {
        if (const pcre2_code* code = is_short ? p : getLimitedCode(codes.start_code)) {
            int rc = run(code, get_steps(qore_regex_attempt_work, qore_regex_min_steps));
            if (rc != PCRE2_ERROR_MATCHLIMIT && rc != PCRE2_ERROR_JIT_STACKLIMIT && rc != PCRE2_ERROR_DEPTHLIMIT
                && rc != PCRE2_ERROR_HEAPLIMIT) {
                return rc;
            }
            if (data.start > start && qore_regex_can_restart(source)) {
                // there is no match before the attempt that reached the limit; the first call has checked the whole
                // subject, and an empty match is excluded at its start offset only
                start = data.start;
                options = (options & ~PCRE2_NOTEMPTY_ATSTART) | PCRE2_NO_UTF_CHECK;
            }
        }
    }

    if (const pcre2_code* code = getLimitedCode(codes.stop_code)) {
        return run(code, qore_pcre2_default_match_limit());
    }
    // too large with a callout before each item
    const pcre2_code* code = getLimitedCode(codes.start_code);
    return code ? run(code, get_steps(qore_regex_large_attempt_work, qore_regex_large_min_steps))
        : PCRE2_ERROR_MATCHLIMIT;
}

int QoreRegexBase::matchUnlimited(PCRE2_SPTR8 subject, PCRE2_SIZE length, PCRE2_SIZE start, uint32_t options,
        pcre2_match_data* md, QorePcre2SubjectScan* scan) const {
    int rc = qore_pcre2_match(p, subject, length, start, options, md, scan);
    pcre2_match_context* mc;
    if (rc == PCRE2_ERROR_MATCHLIMIT && (mc = qore_pcre2_thread_match_context())) {
        pcre2_set_match_limit(mc, qore_pcre2_default_match_limit());
        rc = qore_pcre2_match(p, subject, length, start, options, md, scan);
        pcre2_set_match_limit(mc, qore_regex_first_match_limit());
    }
    return rc;
}

//! Returns the last start offset of a match whose last one should be \a last; \a end is the last possible one
static PCRE2_SIZE qore_regex_window_end(PCRE2_SPTR8 subject, PCRE2_SIZE length, PCRE2_SIZE end, PCRE2_SIZE last) {
    // whether a match can start between CR and LF is left to PCRE2, which looks at the newline setting
    if (last < end && last + 1 < length && subject[last] == '\r' && subject[last + 1] == '\n') {
        ++last;
    }
    // no match starts at the end of the subject only: with binary data that ends with bytes that are not valid
    // UTF-8, it can find an empty match there that a match from further on does not find
    return last + 1 == length && end == length ? end : last;
}

//! Returns the start offset of the match that goes on after a match with the last start offset \a last
static PCRE2_SIZE qore_regex_next_start(PCRE2_SPTR8 subject, PCRE2_SIZE length, PCRE2_SIZE last, bool is_utf) {
    ++last;
    while (is_utf && last < length && (subject[last] & 0xc0) == 0x80) {
        ++last;
    }
    return last;
}

int QoreRegexBase::matchLong(PCRE2_SPTR8 subject, PCRE2_SIZE length, PCRE2_SIZE start, uint32_t options,
        pcre2_match_data* md, QorePcre2SubjectScan* scan, ExceptionSink* xsink, bool many_steps) const {
    assert(p);
    pcre2_match_context* mc = qore_pcre2_thread_match_context();
    if (!xsink || !mc) {
        return matchUnlimited(subject, length, start, options, md, scan);
    }
    const LimitedCodes& codes = getLimitedCodes();
    const bool use_windows = codes.use_windows.load(std::memory_order_acquire) && !(options & PCRE2_ANCHORED);
    if (use_windows && !many_steps && length - start > qore_regex_first_window + 1) {
        // most matches of a global match are found here: the first window, with nothing else around it; it does not
        // reach the end of the subject, also if it ends between CR and LF
        const PCRE2_SIZE last = qore_regex_window_end(subject, length, length, start + qore_regex_first_window - 1);
        qore_regex_count_utf_check(length, start, options);
        pcre2_set_offset_limit(mc, last);
        const int rc = pcre2_match(codes.window_code.load(std::memory_order_relaxed), subject, length, start, options,
            md, mc);
        pcre2_set_offset_limit(mc, PCRE2_UNSET);
        if (rc >= 0) {
            return rc;
        }
        if (rc == PCRE2_ERROR_NOMATCH) {
            // an empty match is excluded at the start offset of the first match only
            options = (options & ~PCRE2_NOTEMPTY_ATSTART) | PCRE2_NO_UTF_CHECK;
            start = qore_regex_next_start(subject, length, last, codes.options & PCRE2_UTF);
        }
    }

    assert(start <= length);
    QoreRegexCalloutData data{xsink, start};
    PCRE2_SIZE offset_limit = PCRE2_UNSET;
    // runs the code with a match limit, and leaves nothing behind for the next match
    auto run = [&](const pcre2_code* code, uint32_t steps) -> int {
        // no offset limit for a pattern that was compiled without PCRE2_USE_OFFSET_LIMIT: it stays unset then
        pcre2_set_match_limit(mc, steps);
        pcre2_set_offset_limit(mc, offset_limit);
        pcre2_set_callout(mc, qore_regex_callout, &data);
        const uint32_t no_jit = qore_pcre2_jit_enabled() ? 0 : PCRE2_NO_JIT;
        qore_regex_count_utf_check(length, start, options);
        int rc = pcre2_match(code, subject, length, start, options | no_jit, md, mc);
        if (rc == PCRE2_ERROR_JIT_STACKLIMIT) {
            rc = pcre2_match(code, subject, length, start, options | PCRE2_NO_JIT, md, mc);
        }
        pcre2_set_callout(mc, nullptr, nullptr);
        pcre2_set_offset_limit(mc, PCRE2_UNSET);
        pcre2_set_match_limit(mc, qore_regex_first_match_limit());
        if (!qore_pcre2_invalid_utf_error(rc)) {
            // the whole subject has been checked
            options |= PCRE2_NO_UTF_CHECK;
        }
        return rc;
    };
    // an attempt with many steps, with a callout before each item if the pattern is not too large for that
    auto run_attempt = [&](const pcre2_code* other) -> int {
        const pcre2_code* code = getLimitedCode(codes.stop_code);
        return run(code ? code : other, qore_pcre2_default_match_limit());
    };

    // the steps before an attempt is made with callouts
    auto get_steps = [&]() -> uint32_t {
        const size_t most = qore_regex_unchecked_work / std::max<size_t>(length - std::min(start, length), 1);
        return static_cast<uint32_t>(std::clamp<size_t>(most, qore_regex_first_match_limit(),
            qore_regex_checked_match_limit()));
    };

    uint32_t all_options = 0;
    const bool anchored = pcre2_pattern_info(p, PCRE2_INFO_ALLOPTIONS, &all_options)
        || ((all_options | options) & PCRE2_ANCHORED);
    PCRE2_SIZE end = length;
    if (!anchored && qore_pcre2_last_start(p, subject, length, start, scan, end) && end == PCRE2_UNSET) {
        return qore_pcre2_no_start(p, subject, length, start, options, md, mc);
    }

    const pcre2_code* code = use_windows || (!anchored && qore_regex_can_divide(codes.source))
        ? getLimitedCode(codes.window_code) : nullptr;
    if (!code) {
        // all attempts in one match: there is only one, or the next one depends on those before it and has a callout
        code = anchored ? nullptr : getLimitedCode(codes.start_code);
        if (code) {
            // PCRE2 looks for a character that each match needs only in the last 5,000,000 bytes (qore#8508)
            offset_limit = end;
        } else {
            code = p;
        }
        int rc = PCRE2_ERROR_MATCHLIMIT;
        if (code != p && !many_steps) {
            rc = run(code, qore_regex_first_match_limit());
        }
        if (rc == PCRE2_ERROR_MATCHLIMIT) {
            data.part_size = qore_regex_slow_part_size;
            rc = run(code, get_steps());
        }
        return rc == PCRE2_ERROR_MATCHLIMIT ? run_attempt(code) : rc;
    }

    // goes on after the given start offset
    auto start_after = [&](PCRE2_SIZE last) {
        // an empty match is excluded at the start offset of the first match only
        options &= ~PCRE2_NOTEMPTY_ATSTART;
        start = qore_regex_next_start(subject, length, last, all_options & PCRE2_UTF);
    };

    if (!use_windows && !qore_regex_is_interpreted(code)) {
        // not if only the pattern itself asks for UTF-8, as with (*UTF): the kept options do not say so
        if (!((all_options ^ codes.options) & PCRE2_UTF)) {
            codes.use_windows.store(true, std::memory_order_release);
        }
    } else if (!use_windows && qore_regex_callout_has_start(codes.source)) {
        // PCRE2's interpreter looks for the next start up to the end of the subject, not up to the offset limit, so
        // windows would read the subject again and again; it does not have the disadvantage of a callout at the start
        // of the pattern.  The callout tells which attempt needs many steps: the code that can be cancelled at any
        // time goes on there.  It tries twice as many start offsets each time, as each match of binary data reads the
        // rest of the subject once to find what is not valid UTF-8
        if (const pcre2_code* start_code = getLimitedCode(codes.start_code)) {
            uint32_t steps = qore_regex_first_match_limit();
            if (many_steps) {
                data.part_size = qore_regex_slow_part_size;
                steps = get_steps();
            }
            PCRE2_SIZE slow_window = 1;
            while (true) {
                offset_limit = end;
                int rc = run(start_code, steps);
                if (rc != PCRE2_ERROR_MATCHLIMIT) {
                    return rc;
                }
                if (data.start > start) {
                    start = data.start;
                    options &= ~PCRE2_NOTEMPTY_ATSTART;
                }
                if (data.part_size != qore_regex_slow_part_size) {
                    // the same start offset again with more steps, which count for more
                    data.part_size = qore_regex_slow_part_size;
                    steps = get_steps();
                    continue;
                }
                const PCRE2_SIZE last = offset_limit = end - start < slow_window ? end
                    : qore_regex_window_end(subject, length, end, start + slow_window - 1);
                slow_window *= 2;
                rc = run_attempt(start_code);
                if (rc != PCRE2_ERROR_NOMATCH || last >= end) {
                    return rc;
                }
                start_after(last);
                if (start > end) {
                    return rc;
                }
            }
        }
    }

    // a window of start offsets for each match; its size depends on the time that the one before took
    PCRE2_SIZE window = qore_regex_first_window;
    uint32_t steps = many_steps ? qore_regex_checked_match_limit() : qore_regex_first_match_limit();
    int64 least = std::numeric_limits<int64>::max();
    while (true) {
        const PCRE2_SIZE rest = length - start;
        const bool is_last = end - start < window;
        offset_limit = is_last ? end : qore_regex_window_end(subject, length, end, start + window - 1);
        const auto begin = std::chrono::steady_clock::now();
        int rc = run(code, steps);
        if (rc == PCRE2_ERROR_MATCHLIMIT) {
            // the same start offsets again with more steps, then less of them, until the attempt is found
            if (steps < qore_regex_checked_match_limit()) {
                steps = qore_regex_checked_match_limit();
                window = std::min(window, qore_regex_first_window);
                continue;
            }
            if (window > 1) {
                window = std::max<PCRE2_SIZE>(window / 16, 1);
                continue;
            }
            rc = run_attempt(code);
        }
        if (rc != PCRE2_ERROR_NOMATCH || is_last) {
            return rc;
        }
        // an attempt that needs more steps than the first limit takes much longer than it takes to read the subject
        const size_t part_size = steps == qore_regex_checked_match_limit() ? qore_regex_slow_part_size : data.part_size;
        if (qore_regex_check(data, window * (1 + rest / part_size))) {
            return PCRE2_ERROR_CALLOUT;
        }
        start_after(offset_limit);
        if (start > end) {
            return rc;
        }
        // a window takes the time to read a part of the subject once, however small it is, and the time of its attempts
        const int64 us = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - begin).count();
        least = std::min(least, us);
        if (us < 1000) {
            window *= 8;
        } else if (us < 10000 || us / 3 < least) {
            window *= 2;
        } else if (us > 50000) {
            window = std::max<PCRE2_SIZE>(window / 2, 1);
        }
        window = std::min(window, steps == qore_regex_checked_match_limit() ? qore_regex_max_slow_window
            : std::max(qore_regex_max_window, rest / 16));
    }
}

int qore_pcre2_check_match_error(int rc, ExceptionSink* xsink, const char* subject, size_t len) {
    assert(rc < 1);
    if (qore_pcre2_expected_match_error(rc)) {
        return 0;
    }

    // the exception of the limit has been raised (see QoreRegexBase::matchLimited())
    if (rc == PCRE2_ERROR_CALLOUT) {
        assert(!xsink || *xsink);
        return -1;
    }

    if (xsink) {
        PCRE2_UCHAR buffer[qore_pcre2_errorbuf_size];
        const char* msg = pcre2_get_error_message(rc, buffer, sizeof(buffer)) < 0
            ? "unknown error"
            : reinterpret_cast<const char*>(buffer);
        if (qore_pcre2_invalid_utf_error(rc)) {
            // a match cannot tell whether such a subject matches (qore#6554)
            if (subject) {
                bool incomplete = false;
                size_t offset = IconvHelper::validUtf8Prefix(subject, len, incomplete);
                xsink->raiseException("INVALID-ENCODING", "regular expression match: the subject string is not valid "
                    "UTF-8: invalid byte sequence at byte offset %zu (PCRE2 error %d: %s)", offset, rc, msg);
            } else {
                xsink->raiseException("INVALID-ENCODING", "regular expression match: the subject string is not valid "
                    "UTF-8 (PCRE2 error %d: %s)", rc, msg);
            }
            return -1;
        }
        switch (rc) {
            case PCRE2_ERROR_MATCHLIMIT:
            case PCRE2_ERROR_DEPTHLIMIT:
            case PCRE2_ERROR_HEAPLIMIT:
                xsink->raiseException("REGEX-ERROR", "the regular expression engine gave up before it could "
                    "determine a result; the pattern requires too much backtracking for this subject string "
                    "(PCRE2 error %d: %s)", rc, msg);
                break;
            default:
                xsink->raiseException("REGEX-ERROR", "regular expression matching failed with PCRE2 error %d: %s",
                    rc, msg);
                break;
        }
    }
    return -1;
}

void QoreRegexBase::setCaseInsensitive() {
    options |= PCRE2_CASELESS;
}

void QoreRegexBase::setDotAll() {
    options |= PCRE2_DOTALL;
}

void QoreRegexBase::setExtended() {
    options |= PCRE2_EXTENDED;
}

void QoreRegexBase::setMultiline() {
    options |= PCRE2_MULTILINE;
}

void QoreRegexBase::setUnicode() {
    options |= PCRE2_UCP;
}

void QoreRegexBase::setUngreedy() {
    options |= PCRE2_UNGREEDY;
}
