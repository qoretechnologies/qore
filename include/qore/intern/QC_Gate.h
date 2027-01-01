/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
  QC_Gate.h

  Thread Gate object

  Qore Programming Language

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

#ifndef _QORE_CLASS_GATE_H

#define _QORE_CLASS_GATE_H

#include <qore/Qore.h>
#include <qore/AbstractPrivateData.h>
#include "qore/intern/VRMutex.h"

DLLEXPORT extern qore_classid_t CID_GATE;
DLLLOCAL extern QoreClass* QC_GATE;

DLLLOCAL QoreClass *initGateClass(QoreNamespace& ns);
// rmutex class is deprecated and will be removed in the next major release
//DLLLOCAL QoreClass *initRMutexClass();

class QoreGate : public VRMutex, public AbstractDestructorPrivateData {
public:
   //! Wakes the waiting threads of an object whose destructor is not run (its constructor failed, for example)
   DLLLOCAL virtual void objectReleased(ExceptionSink* xsink) override {
      destructor(xsink);
   }

protected:
   DLLLOCAL virtual ~QoreGate() {}
   DLLLOCAL const char* getName() const override { return "Gate"; }
};

#endif // _QORE_CLASS_GATE_H
