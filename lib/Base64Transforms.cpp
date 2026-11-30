/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file Base64Transforms.cpp Defines the base64 encoding and decoding transformations */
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

#include "qore/Qore.h"
#include "qore/intern/QoreLibIntern.h"
#include "qore/intern/Base64Transforms.h"

#include <new>
#include <string>

namespace {
//! The output of a base64 transformation that has not been written to the destination buffer yet
/** A transformation writes its output for each block of input here first, and the output is written to the
    destination buffers of the calls of apply() as they have room (TransformOutputStream and TransformInputStream drain
    it with empty input)
*/
class Base64PendingOutput {
public:
    //! Writes as much of the pending output as fits to \a dst; returns the number of bytes written
    int64 drain(void* dst, int64 dst_len) {
        size_t avail = out.size() - pos;
        if (!avail || dst_len <= 0) {
            return 0;
        }
        size_t n = avail < static_cast<size_t>(dst_len) ? avail : static_cast<size_t>(dst_len);
        memcpy(dst, out.data() + pos, n);
        pos += n;
        if (pos == out.size()) {
            out.clear();
            pos = 0;
        }
        return static_cast<int64>(n);
    }

    //! Drops the output not written yet
    void clear() {
        out.clear();
        pos = 0;
    }

    //! The output not yet written; appended to while a block is transformed
    std::string out;

private:
    //! the offset of the first byte of \a out not written yet
    size_t pos = 0;
};

//! Encodes data in base64 as make_base64_string() and make_base64_url_string() do, in blocks
class Base64EncoderTransform : public Transform {
public:
    Base64EncoderTransform(size_t max_line_length, bool url) : max_line_length(url ? 0 : max_line_length),
            url(url) {
    }

    std::pair<int64, int64> apply(const void* src, int64 src_len, void* dst, int64 dst_len,
            ExceptionSink* xsink) override {
        if (failed) {
            // a block whose output could not be allocated was encoded only in part
            xsink->outOfMemory();
            return {0, 0};
        }
        char* out = static_cast<char*>(dst);
        int64 wc = pending.drain(out, dst_len);
        int64 rc = 0;
        try {
            if (src) {
                const unsigned char* p = static_cast<const unsigned char*>(src);
                // the input is encoded in slices that fill the room left in the destination buffer, so that only
                // the output of a slice is kept: four characters for three bytes, and the line breaks
                while (rc < src_len && wc < dst_len) {
                    int64 n = (dst_len - wc) / 4 * 3;
                    if (n < 3) {
                        n = 3;
                    }
                    if (n > src_len - rc) {
                        n = src_len - rc;
                    }
                    encode(p + rc, static_cast<size_t>(n));
                    rc += n;
                    wc += pending.drain(out + wc, dst_len - wc);
                }
            } else if (!finished) {
                // the end of the input: the last group, with its padding
                finish();
                finished = true;
                wc += pending.drain(out + wc, dst_len - wc);
            }
        } catch (std::bad_alloc&) {
            failed = true;
            pending.clear();
            xsink->outOfMemory();
            return {0, 0};
        }
        return {rc, wc};
    }

private:
    //! the maximum length of a line of the output, or 0 for no line breaks
    size_t max_line_length;
    //! true for the base64url alphabet without padding (RFC-4648)
    bool url;
    //! true once the end of the input has been encoded
    bool finished = false;
    //! true once the output of a block could not be allocated
    bool failed = false;
    //! the input bytes of the group of three that is not complete yet
    unsigned char carry[3] = {0, 0, 0};
    //! the number of bytes in \a carry
    unsigned ncarry = 0;
    //! the length of the current line of the output
    size_t line_length = 0;
    //! the output not written yet
    Base64PendingOutput pending;

    //! Appends the base64 character of a 6-bit value, and a line break if the line is full (as base64_concat() does)
    void put(unsigned char v) {
        char c = table64[v];
        if (url) {
            if (c == '+') {
                c = '-';
            } else if (c == '/') {
                c = '_';
            }
            pending.out += c;
            return;
        }
        pending.out += c;
        ++line_length;
        if (max_line_length && line_length == max_line_length) {
            pending.out += "\r\n";
            line_length = 0;
        }
    }

    //! Encodes a complete group of three bytes
    void putGroup(unsigned char b0, unsigned char b1, unsigned char b2) {
        put(b0 >> 2);
        put(((b0 & 3) << 4) | (b1 >> 4));
        put(((b1 & 15) << 2) | (b2 >> 6));
        put(b2 & 63);
    }

    void encode(const unsigned char* p, size_t len) {
        // complete the group that the last block left
        while (ncarry && len) {
            carry[ncarry++] = *p++;
            --len;
            if (ncarry == 3) {
                ncarry = 0;
                putGroup(carry[0], carry[1], carry[2]);
            }
        }
        const unsigned char* end = p + (len - len % 3);
        while (p < end) {
            putGroup(p[0], p[1], p[2]);
            p += 3;
        }
        len %= 3;
        while (len--) {
            carry[ncarry++] = *p++;
        }
    }

    //! Encodes the last group of one or two bytes with its padding
    void finish() {
        if (ncarry == 1) {
            put(carry[0] >> 2);
            put((carry[0] & 3) << 4);
            if (!url) {
                pending.out += "==";
            }
        } else if (ncarry == 2) {
            put(carry[0] >> 2);
            put(((carry[0] & 3) << 4) | (carry[1] >> 4));
            put((carry[1] & 15) << 2);
            if (!url) {
                pending.out += '=';
            }
        }
        ncarry = 0;
    }
};

//! Decodes base64 data as parse_base64_string() and parse_base64_url_string() do, in blocks
/** The decoder follows the parse of parse_base64_intern() character by character: CR and LF characters are skipped
    before each character of a group and before the padding, a '=' character after the second or the third character
    of a group ends the data (as does the end of the input there in base64url), and a NUL character ends the data where
    a group starts; the end of the input inside a group is an error at the offset of the end
*/
class Base64DecoderTransform : public Transform {
public:
    Base64DecoderTransform(bool url) : url(url) {
    }

    std::pair<int64, int64> apply(const void* src, int64 src_len, void* dst, int64 dst_len,
            ExceptionSink* xsink) override {
        if (failed) {
            // the error is raised again, so that the data decoded before it is never taken for the whole data
            xsink->raiseException("BASE64-PARSE-ERROR", "the base64 data cannot be decoded after an earlier error in "
                "the data");
            return {0, 0};
        }
        char* out = static_cast<char*>(dst);
        int64 wc = pending.drain(out, dst_len);
        int64 rc = 0;
        try {
            if (src) {
                const char* p = static_cast<const char*>(src);
                // the input is decoded in slices that fill the room left in the destination buffer, so that only
                // the output of a slice is kept: a byte for each character at most
                while (rc < src_len && wc < dst_len) {
                    int64 n = dst_len - wc;
                    if (n < 4) {
                        n = 4;
                    }
                    if (n > src_len - rc) {
                        n = src_len - rc;
                    }
                    decode(p + rc, static_cast<size_t>(n), xsink);
                    if (*xsink) {
                        return fail();
                    }
                    rc += n;
                    wc += pending.drain(out + wc, dst_len - wc);
                }
            } else if (!finished) {
                finished = true;
                finish(xsink);
                if (*xsink) {
                    return fail();
                }
                wc += pending.drain(out + wc, dst_len - wc);
            }
        } catch (std::bad_alloc&) {
            xsink->outOfMemory();
            return fail();
        }
        return {rc, wc};
    }

private:
    //! the position in a group of four characters
    enum State {
        //! the first character of a group is next; the end of the data is allowed here
        EXPECT1,
        //! the second character is next
        EXPECT2,
        //! after the second character (and any line breaks): '=' ends the data
        AFTER2,
        //! the third character is next
        EXPECT3,
        //! after the third character (and any line breaks): '=' ends the data
        AFTER3,
        //! the fourth character is next
        EXPECT4,
        //! the data has ended ('=', a NUL character, or an error): the rest of the input is ignored
        DONE,
    };

    //! true for the base64url alphabet (RFC-4648)
    bool url;
    //! true once the end of the input has been seen
    bool finished = false;
    //! true once an error has been raised: every later call raises an error
    bool failed = false;
    //! the position in the current group
    State state = EXPECT1;
    //! the 6-bit values of the current group read so far
    unsigned char v[3] = {0, 0, 0};
    //! the offset of the next input byte from the start of the input
    size_t offset = 0;
    //! the output not written yet
    Base64PendingOutput pending;

    //! Marks the decoder failed and drops its output; returns the result of the call that failed
    std::pair<int64, int64> fail() {
        failed = true;
        state = DONE;
        pending.clear();
        return {0, 0};
    }

    //! Returns the 6-bit value of a base64 character, or -1 if it is not one (as get_base64_value() does)
    int value(char c) const {
        if (c >= 'A' && c <= 'Z') {
            return c - 'A';
        }
        if (c >= 'a' && c <= 'z') {
            return c - 'a' + 26;
        }
        if (c >= '0' && c <= '9') {
            return c - '0' + 52;
        }
        if (url) {
            if (c == '-') {
                return 62;
            }
            if (c == '_') {
                return 63;
            }
        } else {
            if (c == '+') {
                return 62;
            }
            if (c == '/') {
                return 63;
            }
        }
        return -1;
    }

    void decode(const char* p, size_t len, ExceptionSink* xsink) {
        for (size_t i = 0; i < len && state != DONE; ++i, ++offset) {
            char c = p[i];
            // '=' (or the end of the data in base64url) directly after the second or third character ends the data
            if (state == AFTER2 || state == AFTER3) {
                // line breaks can come before the padding as before every character (qore#8164)
                if (c == '\n' || c == '\r') {
                    continue;
                }
                if (c == '=' || (url && !c)) {
                    state = DONE;
                    return;
                }
                state = (state == AFTER2) ? EXPECT3 : EXPECT4;
            }
            if (c == '\n' || c == '\r') {
                continue;
            }
            if (!c) {
                // a NUL character is the end of the string to parse_base64_string()
                if (state == EXPECT1) {
                    state = DONE;
                    return;
                }
                qore_base64_raise_premature_end(xsink, offset);
                state = DONE;
                return;
            }
            int b = value(c);
            if (b < 0) {
                qore_base64_raise_invalid_char(xsink, c, url);
                state = DONE;
                return;
            }
            switch (state) {
                case EXPECT1:
                    v[0] = static_cast<unsigned char>(b);
                    state = EXPECT2;
                    break;
                case EXPECT2:
                    v[1] = static_cast<unsigned char>(b);
                    pending.out += static_cast<char>((v[0] << 2) | (v[1] >> 4));
                    state = AFTER2;
                    break;
                case EXPECT3:
                    v[2] = static_cast<unsigned char>(b);
                    pending.out += static_cast<char>(((v[1] & 15) << 4) | (v[2] >> 2));
                    state = AFTER3;
                    break;
                case EXPECT4:
                    pending.out += static_cast<char>(((v[2] & 3) << 6) | b);
                    state = EXPECT1;
                    break;
                default:
                    assert(false);
                    break;
            }
        }
    }

    //! The end of the input: an error inside a group, except directly after its second or third character in base64url
    void finish(ExceptionSink* xsink) {
        switch (state) {
            case EXPECT1:
            case DONE:
                break;
            case AFTER2:
            case AFTER3:
                if (url) {
                    break;
                }
                qore_base64_raise_premature_end(xsink, offset);
                break;
            default:
                qore_base64_raise_premature_end(xsink, offset);
                break;
        }
        state = DONE;
    }
};
}

Transform* Base64Transforms::getEncoder(int64 max_line_length, bool url) {
    // make_base64_string() breaks lines only for a maximum line length > 0
    return new Base64EncoderTransform(max_line_length > 0 ? static_cast<size_t>(max_line_length) : 0, url);
}

Transform* Base64Transforms::getDecoder(bool url) {
    return new Base64DecoderTransform(url);
}
