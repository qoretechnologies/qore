/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file Base64Transforms.h Defines the base64 encoding and decoding transformations */
/*
    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_INTERN_BASE64TRANSFORMS_H
#define _QORE_INTERN_BASE64TRANSFORMS_H

#include "qore/Transform.h"

//! Creates the base64 encoding and decoding transformations (issue #1605)
/** The transformations give the output of make_base64_string() and make_base64_url_string(), and of
    parse_base64_string() and parse_base64_url_string(), for the whole of the data that passes through them, however it
    is divided into blocks
*/
class Base64Transforms {
public:
    //! Returns a new transformation that encodes data in base64 as make_base64_string() does
    /** @param max_line_length the maximum length of a line of the output; a value > 0 separates the lines with CRLF
        characters
        @param url true to encode as make_base64_url_string() does (\a max_line_length is then ignored)
    */
    DLLLOCAL static Transform* getEncoder(int64 max_line_length, bool url);

    //! Returns a new transformation that decodes base64 data as parse_base64_string() does
    /** @param url true to decode as parse_base64_url_string() does
    */
    DLLLOCAL static Transform* getDecoder(bool url);
};

#endif
