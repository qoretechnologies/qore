/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
  ql_compression.h

  Qore Programming Language

  Copyright (C) 2003 - 2026 David Nichols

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

#ifndef QORE_QL_COMPRESSION_H

#define QORE_QL_COMPRESSION_H

#include "qore/intern/QoreSandboxMemory.h"

DLLLOCAL void init_compression_functions(QoreNamespace& ns);

//! The memory of a decoder: what a compression library allocates for itself counts against the sandbox's memory limit
/** How much a decoder needs can depend on what the compressed data declares, such as the size of its window, so each
    request is checked before it is allocated.  A request that does not fit raises \c SANDBOX-MEMORY-LIMIT and fails in
    the library, whose own error must not be raised then: see refused().

    An object must live as long as the decoder that uses it.
*/
class QoreDecoderMemory {
public:
    DLLLOCAL QoreDecoderMemory(ExceptionSink* xsink) : xsink(xsink) {
    }

    //! Sets the exception sink for the calls that follow, for a decoder that is used by several calls
    DLLLOCAL void setSink(ExceptionSink* new_xsink) {
        xsink = new_xsink;
        denied = false;
    }

    //! Returns true if a request was refused, and an exception has been raised for it
    DLLLOCAL bool refused() const {
        return denied;
    }

    //! The allocation functions in the forms of the libraries, with this object as the opaque pointer
    DLLLOCAL static void* alloc(void* self, size_t size);
    DLLLOCAL static void* allocZlib(void* self, unsigned items, unsigned size);
    DLLLOCAL static void* allocBzip2(void* self, int items, int size);
    DLLLOCAL static void release(void* self, void* ptr);

private:
    ExceptionSink* xsink;
    bool denied = false;
};

//! The working memory of a Zstd decoder, which has no allocation functions in the stable API of the library
/** The decoder reserves a window of the size that the data declares.  prepare() allows only windows that fit the
    sandbox's memory limit, and sync() charges what the decoder really has.
*/
class QoreZstdDecoderMemory {
public:
    //! The largest size of a frame header
    static constexpr size_t MaxHeaderSize = 18;

    //! The format that a frame has according to its first bytes
    enum class Format {
        //! the present format, or a frame that is skipped
        Current,
        //! a format from before Zstd 0.8
        Old,
        //! no Zstd frame
        Unknown,
    };

    DLLLOCAL ~QoreZstdDecoderMemory() {
        sb.release();
    }

    //! Returns the format of the frame that begins with the given bytes, of which there can be fewer than needed
    /** The first bytes of a frame in the present format are recognized as such, however few they are; an old format is
        recognized from four bytes on, as in the library.
    */
    DLLLOCAL static Format getFormat(const unsigned char* data, size_t size);

    //! Returns the size of the header of a frame in the present format, or 0 if more bytes are needed to know it
    DLLLOCAL static size_t getHeaderSize(const unsigned char* data, size_t size);

    //! Raises an exception for a frame in an old format if a memory limit applies
    /** The library may be able to read such frames with decoders that take any window that a frame declares, and
        does not tell what they allocate.

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL static int checkFormat(Format format, ExceptionSink* xsink);

    //! Limits the window of a frame; must be called when the whole header is there, just before the decoder gets it
    /** The decoder accepts the setting only before the first byte of a frame
    */
    DLLLOCAL void prepare(void* dstream);

    //! Charges the present memory of the decoder
    DLLLOCAL void sync(const void* dstream);

    //! Raises SANDBOX-MEMORY-LIMIT if the error of the decoder means that a window was not allowed by prepare()
    /** @return true if an exception was raised
    */
    DLLLOCAL bool checkError(size_t rc, ExceptionSink* xsink) const;

private:
    QoreSandboxChargeRecord sb;
    //! the largest window that prepare() allowed, as a power of 2; 0 = the default of the library
    int window_log = 0;
};

//! Raises DECOMPRESSION-LIMIT-EXCEEDED for decompressed data that exceeds the given maximum size
DLLLOCAL void qore_raise_decompression_limit_exceeded(const char* alg, size_t max_size, ExceptionSink* xsink);

//! Raises DECOMPRESSION-LIMIT-ERROR if the given maximum decompressed size is negative
/** @return 0 for OK, -1 if an exception was raised
*/
DLLLOCAL int qore_check_decompression_max_size(int64 max_size, ExceptionSink* xsink);

// Decompression functions with an optional maximum decompressed size (0 = no limit); they raise
// DECOMPRESSION-LIMIT-EXCEEDED as soon as the decompressed data would exceed the maximum
// Brotli, Zstd, and LZ4 are required since Qore 3.0
DLLLOCAL BinaryNode* qore_unbrotli_to_binary(const BinaryNode* b, size_t max_size, ExceptionSink* xsink);
DLLLOCAL QoreStringNode* qore_unbrotli_to_string(const BinaryNode* b, const QoreEncoding* enc, size_t max_size,
    ExceptionSink* xsink);

DLLLOCAL BinaryNode* qore_unzstd_to_binary(const BinaryNode* b, size_t max_size, ExceptionSink* xsink);
DLLLOCAL QoreStringNode* qore_unzstd_to_string(const BinaryNode* b, const QoreEncoding* enc, size_t max_size,
    ExceptionSink* xsink);

DLLLOCAL BinaryNode* qore_inflate_raw_to_binary(const BinaryNode* b, size_t max_size, ExceptionSink* xsink);
DLLLOCAL QoreStringNode* qore_inflate_raw_to_string(const BinaryNode* b, const QoreEncoding* enc, size_t max_size,
    ExceptionSink* xsink);

#endif
