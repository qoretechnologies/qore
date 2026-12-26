/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreLoggerMasking.h

    Qore logger module

    Copyright (C) 2026 Qore Technologies s.r.o.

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
*/

#ifndef _QORE_LOGGER_MASKING_H
#define _QORE_LOGGER_MASKING_H

#include "qore/Qore.h"

//! Single-pass O(n) byte-level masking of Rules 1-3 (FTP/POP3 PASS, wire/prompt/post-USER pass,
//! and CLI/setting pass/password options) (qore#9755)
DLLLOCAL QoreValue qore_log_mask_pass_commands(const QoreStringNode* msg, ExceptionSink* xsink);

#endif // _QORE_LOGGER_MASKING_H
