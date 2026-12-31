/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    AbstractThreadResource.h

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

#ifndef _QORE_INTERN_ABSTRACTTHREADRESOURCE_H

#define _QORE_INTERN_ABSTRACTTHREADRESOURCE_H

#include <qore/AbstractThreadResource.h>
#include <qore/AbstractPrivateData.h>
#include <qore/qore_thread.h>

//! see qore_thread_intern.h; declared here so this inline header needs no heavy include
DLLLOCAL bool qore_exception_release_at_hard_cap() noexcept;

DLLEXPORT extern qore_classid_t CID_ABSTRACTTHREADRESOURCE;
DLLLOCAL extern QoreClass* QC_ABSTRACTTHREADRESOURCE;
DLLLOCAL QoreClass* initAbstractThreadResourceClass(QoreNamespace& ns);

//! this class is used by the AbstractThreadResource Qore class to execute the cleanup method
class AbstractQoreThreadResource : public AbstractThreadResource, public AbstractDestructorPrivateData {
protected:
   QoreObject& obj;

public:
   DLLLOCAL AbstractQoreThreadResource(QoreObject& n_obj) : obj(n_obj) {
      obj.tRef();
   }

   DLLLOCAL virtual ~AbstractQoreThreadResource() {
      obj.tDeref();
   }

   DLLLOCAL virtual void cleanup(ExceptionSink* xsink) override {
      // at the hard cap of a runaway exception release a script cleanup() is not run (it could raise and extend the
      // release without end); the thread resource is already removed by the destructor.  A builtin cleanup() runs no
      // Qore code and is still run.
      // This guard is reached when a thread exits with an unhandled exception whose argument holds still-set thread
      // resources: releasing that argument deletes each one by its last deref, and AbstractQoreThreadResource::
      // destructor() runs cleanup() during the release.  Each cleanup() can raise, so the release reaches the hard
      // cap; cleanup() is a method, not a destructor, so the soft-cap destructor skip does not bound it - only this
      // guard does, leaving the remaining non-builtin cleanups out so the release can end (proven by the
      // thread-resource-chain case of examples/test/qore/misc/exception-release.qtest: exactly
      // QORE_EXCEPTION_RELEASE_HARD_MAX cleanups run).  In that natural refcount->0 deletion the object's data is
      // still valid, so cleanup() runs its body normally; the issue #3551 handling below is for an explicit delete of
      // a still-set resource, where evalMethod() instead raises OBJECT-ALREADY-DELETED on the already-deleted object
      if (qore_exception_release_at_hard_cap()) {
         const QoreMethod* m = obj.getClass()->findMethod("cleanup");
         if (!m || !m->isBuiltin()) {
             return;
         }
      }
      obj.evalMethod("cleanup", 0, xsink).discard(xsink);
      // issue #3551: if the first exception is "OBJECT-ALREADY-DELETED", then ignore
      if (*xsink) {
          const QoreValue err = xsink->getExceptionErr();
          QoreStringValueHelper err_str(err);
          if (err.getType() == NT_STRING && !strcmp(err_str->c_str(), "OBJECT-ALREADY-DELETED")) {
              xsink->clear();
          }
      }
   }

   //! Removes the thread resource of an object that ends without its destructor, for example as its constructor failed
   /** cleanup() is not called: no method of the object can be called any more
   */
   DLLLOCAL virtual void objectReleased(ExceptionSink* xsink) override {
      remove_thread_resource(this);
   }

   DLLLOCAL virtual QoreProgram* getProgram() override {
      return obj.getProgram();
   }

   //! Returns the ID of the Program that cleanup() runs in, or 0; see qore_class_private::getCleanupProgramId()
   DLLLOCAL qore_program_id_t getCleanupProgramId(ExceptionSink* xsink) const;
};

#endif
