/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
  ql_math.h

  Qore Programming language

  Copyright (C) 2003 - 2023 David Nichols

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

#ifndef QORE_LIB_MATH_H

#define QORE_LIB_MATH_H

DLLLOCAL void init_math_functions(QoreNamespace& ns);

DLLLOCAL QoreNumberNode* qore_decimal_op(const QoreNumberNode& lhs, const QoreNumberNode& rhs, char op,
        ExceptionSink* xsink);

DLLLOCAL double qore_decimal_float_op(double a, double b, char op, ExceptionSink* xsink);
DLLLOCAL QoreValue qore_try_decimal_float_op(QoreValue left, QoreValue right, char op, ExceptionSink* xsink);

DLLLOCAL QoreValue qore_decimal_buffer_op(QoreValue lhs, QoreValue rhs, char op, ExceptionSink* xsink);

#endif
