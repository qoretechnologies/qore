/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreRegexInterface.h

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

#ifndef _QORE_REGEX_INTERFACE_H
#define _QORE_REGEX_INTERFACE_H

class QoreString;
class QoreStringNode;
class QoreListNode;
class ExceptionSink;

#include <qore/common.h>

#include <memory>

#define QRE_CASELESS           0x00000008u  /* C       */
#define QRE_MULTILINE          0x00000400u  /* C       */
#define QRE_DOTALL             0x00000020u  /* C       */
#define QRE_EXTENDED           0x00000080u  /* C       */
#define QRE_ANCHORED           0x80000000u
#define QRE_DOLLAR_ENDONLY     0x00000010u  /*   J M D */
#define QRE_NOTBOL             0x00000001u
#define QRE_NOTEOL             0x00000002u
#define QRE_UNGREEDY           0x00040000u  /* C       */
#define QRE_DUPNAMES           0x00000040u  /* C       */
#define QRE_NOTEMPTY           0x00000004u  /* ) These two must be kept */
#define QRE_UTF                0x00080000u  /* C J M D */
#define QRE_UCP                0x00020000u  /* C J M D */

#define QRE_UTF8 QRE_UTF


// note that the following constant is > 32 bits
#define QRE_GLOBAL            0x100000000LL

//! Returns true if PCRE2 regular expressions may be JIT-compiled, false if the interpreter must be used
/** PCRE2 JIT compilation is disabled when the runtime PCRE2 library is older than 10.43 (older PCRE2 JIT engines
    have wrong-match bugs even on simple patterns; qore#9996), when the \c QORE_PCRE2_NO_JIT environment variable is
    set to exactly \c 1 when the process starts, or automatically when the process runs under any Valgrind tool
    (memcheck, callgrind, helgrind, drd, massif, etc.; automatic detection is always available on Linux and requires
    \c <valgrind/valgrind.h> at build time on other platforms), unless \c QORE_PCRE2_NO_JIT is explicitly set to
    \c 0 on PCRE2 10.43 or later to force JIT on (for example, when checking Qore's JIT-only paths against a PCRE2
    built with \c --enable-valgrind).  The setting is read once, at the first call, and does not change afterwards.

    %Qore's own regular expressions follow this setting; a module that compiles PCRE2 patterns itself must check
    @ref qore_pcre2_pattern_can_jit() before calling \c pcre2_jit_compile(), so that one decision controls all PCRE2
    JIT code in the process.

    @return true if PCRE2 JIT compilation is enabled for the process, false if it is disabled

    @note this function does not report on %Qore's LLVM JIT, which is controlled separately

    @since %Qore 3.0
*/
DLLEXPORT bool qore_pcre2_jit_enabled();

//! Returns true if a specific PCRE2 pattern may be JIT-compiled, false if it must run on PCRE2's interpreter
/** Checks @ref qore_pcre2_jit_enabled() first (disabling JIT on runtime PCRE2 older than 10.43, under Valgrind, or
    when \c QORE_PCRE2_NO_JIT=1).  On PCRE2 10.43 and later, also skips JIT for anchored patterns containing
    \c (*SKIP (qore#9259, qore#9534) and for patterns containing a variable-length lookbehind (detected via a second
    \c pcre2_compile() with \c pcre2_set_max_varlookbehind(cc, 0) only when the pattern contains \c "(?<" or \c "(*";
    when built with PCRE2 headers older than 10.43 against a newer runtime library, skips JIT for any pattern
    containing \c "(?<=", \c "(?<!", or \c "(*"; qore#9996).

    Every place in %Qore and its modules that calls \c pcre2_jit_compile() must gate on this function.

    @param pattern the UTF-8 pattern bytes, or \c nullptr (returns false conservatively)
    @param len the length of @a pattern in bytes
    @param compile_options the exact PCRE2 compile option flags passed to \c pcre2_compile()

    @return true if the pattern is safe to pass to \c pcre2_jit_compile(), false to use the interpreter

    @since %Qore 3.0
*/
DLLEXPORT bool qore_pcre2_pattern_can_jit(const char* pattern, size_t len, uint32_t compile_options);

class QoreRegexInterface {
public:
    DLLEXPORT QoreRegexInterface(ExceptionSink* xsink, const QoreString& pattern);
    DLLEXPORT QoreRegexInterface(ExceptionSink* xsink, const QoreString& pattern, int64 opts);

    DLLEXPORT QoreRegexInterface(ExceptionSink* xsink, const char* pattern);
    DLLEXPORT QoreRegexInterface(ExceptionSink* xsink, const char* pattern, int64 opts);

    DLLEXPORT ~QoreRegexInterface();

    DLLEXPORT bool match(const QoreString& target, ExceptionSink* xsink) const;

    DLLEXPORT QoreListNode* extractSubstrings(const QoreString& target, ExceptionSink* xsink) const;

private:
    class qore_regex_private* priv;
};

class QoreRegexSubstInterface {
public:
    DLLEXPORT QoreRegexSubstInterface(ExceptionSink* xsink, const QoreString& pattern);

    //! Constructs with PCRE2 options; pass QRE_GLOBAL to perform global (replace-all) substitution
    DLLEXPORT QoreRegexSubstInterface(ExceptionSink* xsink, const QoreString& pattern, int64 opts);

    DLLEXPORT QoreRegexSubstInterface(ExceptionSink* xsink, const char* pattern);

    //! Constructs with PCRE2 options; pass QRE_GLOBAL to perform global (replace-all) substitution
    DLLEXPORT QoreRegexSubstInterface(ExceptionSink* xsink, const char* pattern, int64 opts);

    DLLEXPORT ~QoreRegexSubstInterface();

    //! Replace every match instead of only the first
    DLLEXPORT void setGlobal();

    DLLEXPORT QoreStringNode* subst(const QoreString& target, const QoreString& newstr, ExceptionSink* xsink) const;

    // replaces with an empty string
    DLLEXPORT QoreStringNode* subst(const QoreString& target, ExceptionSink* xsink) const;

private:
    class qore_regex_subst_private* priv;
};

#endif