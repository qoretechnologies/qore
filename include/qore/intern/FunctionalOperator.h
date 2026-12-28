/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    FunctionalOperator.h

    Qore Programming Language

    Copyright (C) 2003 - 2024 Qore Technologies, s.r.o.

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

#ifndef _QORE_INTERN_FUNCTIONALOPERATOR_H

#define _QORE_INTERN_FUNCTIONALOPERATOR_H

class FunctionalOperatorInterface;

class FunctionalOperator {
public:
   enum FunctionalValueType { list, single, nothing };

   DLLLOCAL virtual ~FunctionalOperator() {
   }

   DLLLOCAL FunctionalOperatorInterface* getFunctionalIterator(FunctionalValueType& value_type, ExceptionSink* xsink) const;

   DLLLOCAL virtual FunctionalOperatorInterface* getFunctionalIteratorImpl(FunctionalValueType& value_type, ExceptionSink* xsink) const = 0;

   //! Returns true if a single value that the operator gives is its result (l[i], a slice), not a passed-on element
   /** A streaming operator processes the elements of a result, as those of the same value from any other source
       (qore#9904); the value that a map or select over a single value passes on is one element
   */
   DLLLOCAL virtual bool singleIsResult() const {
      return false;
   }

   //! Returns true if the iterator of the operator checks the limits of sandboxed code for the elements that it takes
   /** Exactly one operator of a chain counts the elements of the source (QoreElementCancelCheck): one that takes its
       elements from another operator leaves the count to that operator only if this function returns true there.
       There is no default, so every operator has to answer (qore#10378)
   */
   DLLLOCAL virtual bool countsElements() const = 0;

   //! Returns true if an operator with the given source has to count the elements itself
   /** @param source the operator that gives the elements, or nullptr if the source is no functional operator
   */
   DLLLOCAL static bool mustCount(const FunctionalOperator* source) {
      return !source || !source->countsElements();
   }
};

#endif
