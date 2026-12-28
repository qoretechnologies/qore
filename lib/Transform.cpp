/* -*- indent-tabs-mode: nil -*- */
/*
  Transform.cpp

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

#include "qore/Qore.h"
#include "qore/Transform.h"
#include "qore/intern/EncodingConvertor.h"
#include "qore/intern/QoreInUseMark.h"

#define TRANSFORM_OUTPUT_BUFFER_SIZE 1024
#define TRANSFORM_INPUT_BUFFER_SIZE 4096

size_t Transform::outputBufferSize() {
   return TRANSFORM_OUTPUT_BUFFER_SIZE;
}

size_t Transform::inputBufferSize() {
   return TRANSFORM_INPUT_BUFFER_SIZE;
}

std::pair<int64, int64> Transform::applyShared(const void* src, int64 srcLen, void* dst, int64 dstLen,
      ExceptionSink* xsink) {
   QoreInUseHelper call(in_use, "STREAM-IN-USE-ERROR", "Transform", xsink);
   return call ? apply(src, srcLen, dst, dstLen, xsink) : std::pair<int64, int64>(0, 0);
}

Transform* q_get_encoding_conversion_transform(const QoreEncoding* src, const QoreEncoding* dst, const char* cls,
      const char* meth, const char* what, ExceptionSink* xsink) {
   assert(xsink);
   assert(meth && what);
   SimpleRefHolder<EncodingConvertor> t(new EncodingConvertor(src, dst, xsink, qore_encoding_errors_t::RAISE, cls,
      what));
   if (*xsink) {
      return nullptr;
   }
   t->setMethod(meth);
   return t.release();
}
