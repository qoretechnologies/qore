/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
  Transform.h

  Qore Programming Language

  Copyright (C) 2016 - 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_TRANSFORM_H
#define _QORE_TRANSFORM_H

#include "qore/AbstractPrivateData.h"

#include <atomic>

/**
 * @brief Interface for private data of transformations.
 */
class Transform : public AbstractPrivateData {
public:
   /**
    * @brief Applies the transformation.
    * @param src pointer to source data or nullptr for flushing when no more input data is available
    * @param srcLen the number of bytes in the src buffer
    * @param dst pointer to destination buffer
    * @param dstLen the number of bytes that can be written to dst
    * @param xsink the exception sink
    * @return a pair (rc, wc) where rc is the number of bytes read from src and wc is the number of bytes written to dst
    */
   virtual std::pair<int64, int64> apply(const void* src, int64 srcLen, void* dst, int64 dstLen,
         ExceptionSink* xsink) = 0;

   //! Applies a transformation that other objects can use, too
   /** One object can be given to several streams, which can be used in different threads.  A call that is made while
       another one runs raises \c STREAM-IN-USE-ERROR.  The parameters and the return value are those of apply().
   */
   DLLLOCAL std::pair<int64, int64> applyShared(const void* src, int64 srcLen, void* dst, int64 dstLen,
         ExceptionSink* xsink);

   //! returns the default output buffer size for the object
   DLLLOCAL virtual size_t outputBufferSize();

   //! returns the default input buffer size for the object
   DLLLOCAL virtual size_t inputBufferSize();

protected:
   /**
    * @brief Constructor.
    */
   Transform() = default;

private:
   //! true while applyShared() runs
   std::atomic<bool> in_use{false};

   Transform(const Transform &) = delete;
   Transform(Transform &&) = delete;
   Transform &operator=(const Transform &) = delete;
   Transform &operator=(Transform &&) = delete;
};

class QoreEncoding;

//! defined when q_get_encoding_conversion_transform() is available
#define _QORE_HAS_ENCODING_CONVERSION_TRANSFORM 1

//! Returns a new transform that converts text from one encoding to another as it is given, in blocks
/** The text is converted as by the \c EncodingConversionInputStream class of %Qore: the state of the conversion is
    kept between the blocks of input (a character cut off by the end of a block, which is converted with the next
    block, the byte order of a byte order mark at the start of UTF-16 or UTF-32 input, which is removed, and the
    shift state of a stateful encoding such as ISO-2022-JP or UTF-7), so that the input is converted once, in memory
    bounded by the transform's buffers.  Transform::apply() takes the input that its buffer has room for and gives
    the output converted so far; when it takes and gives nothing, it needs more input; at the end of the input, it is
    called with a null source pointer until it gives no more output.

    Input that is not valid in the source encoding (a byte sequence that is not a character of the encoding, or a
    character or shift sequence cut off by the end of the input) raises \c INVALID-ENCODING in Transform::apply() at
    the first such sequence, with the description
    <tt>"<cls>::<meth>(): the <what> is not valid <encoding>: invalid byte sequence at byte offset <offset>"</tt>,
    where the offset is in all the input given to the transform; a character that the target encoding cannot hold
    raises \c ENCODING-CONVERSION-ERROR with its byte offset in the input.

    @param src the encoding of the input
    @param dst the encoding of the output
    @param cls the name of the class for the \c INVALID-ENCODING exception, or nullptr for none; it must outlive the
    transform (ex: a string literal)
    @param meth the name of the method or function for the \c INVALID-ENCODING exception; it must outlive the
    transform
    @param what what the input is (ex: \c "JSON text") for the \c INVALID-ENCODING exception; it must outlive the
    transform
    @param xsink if the conversion cannot be made, \c ENCODING-CONVERSION-ERROR is raised here

    @return the transform, which the caller owns (it is released with AbstractPrivateData::deref()), or nullptr if an
    exception was raised

    @see the feature macro \c _QORE_HAS_ENCODING_CONVERSION_TRANSFORM

    @since %Qore 3.0
*/
DLLEXPORT Transform* q_get_encoding_conversion_transform(const QoreEncoding* src, const QoreEncoding* dst,
        const char* cls, const char* meth, const char* what, ExceptionSink* xsink);

#endif // _QORE_TRANSFORM_H
