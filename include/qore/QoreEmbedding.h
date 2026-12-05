/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreEmbedding.h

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


#ifndef _QORE_QOREEMBEDDING_H
#define _QORE_QOREEMBEDDING_H

/** @file QoreEmbedding.h
    Declarations for applications that embed the %Qore library; binary modules must not use them
*/

#include <qore/common.h>

//! defined if qore_embedder_mark_thread_clean() is available (qore#8257)
#define _QORE_HAS_EMBEDDER_MARK_THREAD_CLEAN 1

//! Marks the calling thread of the embedding application as a clean root for host attestations (qore#8257)
/** For the embedding application only: binary modules must not call it, and in particular never for a thread that
    runs callbacks of another language runtime (Python, Java, JavaScript), whose code would then be attested.

    The main thread (the thread that initialized the library) is a clean root already; any other thread is not
    known to be clean unless it was started from an attested call chain.  An application thread that the application
    registered with q_register_foreign_thread() and on which only the application's own code runs can be marked
    clean with this call, before any Qore code has run on it.

    Only a foreign thread (registered with q_register_foreign_thread()) whose origin is not known yet can be marked: a
    thread that the library started (with q_start_thread(), for a binary module, for example) has the origin of the
    code that started it, which this call never changes.  The library cannot enforce the rule that binary modules do
    not call it against native code that ignores it: native code in the process is trusted, and code that is hostile
    to the host is out of the threat model of the host attestation.

    @return 0 if the thread was marked; -1 if it was refused: the thread is not registered with the library, is not a
    foreign thread, its origin is known already (it was marked before), or Qore code has run on it, or is running on
    it now

    @since %Qore 3.0
*/
DLLEXPORT int qore_embedder_mark_thread_clean();

#endif
