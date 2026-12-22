/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreRegex.h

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

/*
  PCRE-based matching (Perl-compatible regular expression matching)
  see: http://www.pcre.org for more information on this library

  NOTE: all regular expression matching is done with UTF-8 encoding, so character set
  encodings are converted if necessary
 */

#ifndef _QORE_QOREREGEX_H

#define _QORE_QOREREGEX_H

#include "qore/intern/QoreRegexBase.h"

#include <functional>

struct QoreProgramLocation;

class QoreRegex : public QoreRegexBase, public QoreReferenceCounter {
public:
    // function pointer to allow the parse location for parse errors to be generated on demand
    typedef std::function<const QoreProgramLocation* ()> q_get_loc_t;

    //! Subject byte-length threshold below which a one-shot splitRegex() defers PCRE2 JIT compilation.
    /** A single pcre2_jit_compile() call costs ~26k instructions, which cannot be amortized over a
        short one-shot split (qore#9534).  Subjects at or above this length compile PCRE2 JIT upfront.
    */
    static constexpr size_t ONESHOT_JIT_THRESHOLD = 256;

    //! Controls PCRE2 JIT compilation strategy for QoreRegex::parseRT() (qore#9534)
    enum class JitPolicy : uint8_t {
        Upfront,   //!< Compile JIT upfront (default for reusable regexes and long one-shot splits)
        Deferred,  //!< Skip upfront JIT for short one-shot splits unless the pattern contains (*...); compile lazily
                   //!< on interpreter resource-limit / recursion-loop errors
        Disabled,  //!< Never compile JIT (e.g. splitRegex() with limit == 1, which runs zero matches)
    };

    DLLLOCAL QoreRegex();

    // used at run-time, does not change str
    DLLLOCAL QoreRegex(const QoreString& str, int64 options, ExceptionSink* xsink,
            JitPolicy jit_policy = JitPolicy::Upfront);

    // used at run-time, does not change str; str must be in UTF-8 encoding
    DLLLOCAL QoreRegex(const char* str, int64 options, ExceptionSink* xsink);

    DLLLOCAL ~QoreRegex();

    DLLLOCAL void concat(char c);
    // called at parse time; the get_loc lambda is only called if an error occurs parsing the regular expression
    // this allows the source location to only be created if it's needed due to the error
    DLLLOCAL void parse(q_get_loc_t get_loc);
    DLLLOCAL void parseRT(const QoreString* pattern, ExceptionSink* xsink,
            JitPolicy jit_policy = JitPolicy::Upfront);
    // pattern must be in UTF-8 encoding
    DLLLOCAL void parseRT(const char* pattern, ExceptionSink* xsink,
            JitPolicy jit_policy = JitPolicy::Upfront);
    DLLLOCAL bool exec(const QoreString* target, ExceptionSink* xsink) const;
    //! Matches without an exception sink; PCRE2 resource-limit failures are reported as "no match"
    DLLLOCAL bool exec(const char* str, size_t len) const;
    //! Matches; raises @c REGEX-ERROR through \a xsink if PCRE2 cannot decide the match
    DLLLOCAL bool exec(const char* str, size_t len, ExceptionSink* xsink) const;
    DLLLOCAL QoreListNode* extractSubstrings(const QoreString* target, ExceptionSink* xsink) const;
    DLLLOCAL QoreListNode* extractWithPattern(const QoreString& target, bool include_pattern,
            ExceptionSink* xsink, int limit = -1);
    DLLLOCAL int64 countMatches(const QoreString* target, ExceptionSink* xsink) const;
    DLLLOCAL QoreValue extractNamedGroups(const QoreString* target, ExceptionSink* xsink) const;
    DLLLOCAL QoreListNode* extractDetailed(const QoreString* target, ExceptionSink* xsink) const;
    // caller owns QoreString returned
    DLLLOCAL QoreString* getString();

    DLLLOCAL void setGlobal() {
        global = true;
    }

    DLLLOCAL bool isGlobal() const {
        return global;
    }

    DLLLOCAL void ref() const {
        ROreference();
    }

    DLLLOCAL void deref() {
        if (ROdereference())
            delete this;
    }

    DLLLOCAL QoreRegex* refSelf() const {
        ref();
        return const_cast<QoreRegex*>(this);
    }

    //! Returns the compiled PCRE2 pattern for callers that drive matching incrementally.
    /** Required by lazy iterators (e.g. StringRegexSplitIterator) that call pcre2_match()
        directly from an offset.  Never returns nullptr for a successfully-constructed regex.
     */
    DLLLOCAL pcre2_code* getPattern() const {
        return p;
    }

private:
    bool global = false;
};

#endif // _QORE_QOREREGEX_H
