/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_DebugProgram.h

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

#ifndef _QORE_CLASS_DEBUGPROGRAM_H

#define _QORE_CLASS_DEBUGPROGRAM_H

DLLEXPORT extern qore_classid_t CID_DEBUGPROGRAM;
DLLLOCAL extern QoreClass* QC_DEBUGPROGRAM;
DLLLOCAL QoreClass *initDebugProgramClass(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_JumpTargetInfo(QoreNamespace& ns);

// the hashdecls of the data breakpoints (qore#5565)
DLLLOCAL extern const TypedHashDecl* hashdeclDataBreakpointTarget;
DLLLOCAL extern const TypedHashDecl* hashdeclDataBreakpointHit;
DLLLOCAL extern const TypedHashDecl* hashdeclDataBreakpointInfo;
DLLLOCAL TypedHashDecl* init_hashdecl_DataBreakpointTarget(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_DataBreakpointHit(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_DataBreakpointInfo(QoreNamespace& ns);

#include <qore/QoreDebugProgram.h>
#include <qore/ReferenceArgumentHelper.h>
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/QoreValueExceptionOps.h"

#include <optional>

// class needed to handle calls from C++ to Qore script instance
class QoreDebugProgramWithQoreObject: public QoreDebugProgram, public AbstractDestructorPrivateData {
private:
   QoreObject* qo;

   DLLLOCAL void callMethod(const char* name, QoreProgram *pgm, int paramCount, QoreValue* params, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink, ExceptionSink &xsink2) {
      // a Program whose last reference has been released is being removed from the debugger; nothing is called
      QoreObject* pgm_obj = qore_program_private::getProgramControl(pgm);
      if (!pgm_obj) {
         return;
      }
      ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), &xsink2);
      args->push(pgm_obj, nullptr);
      for (int i=0; i<paramCount; i++) {
         //printd(5, "QoreDebugProgramWithCoreObject::callMethod(%s) this: %p, param: %d/%d, type: %s\n", name, this, i, paramCount, params[i]?params[i]->getTypeName():"n/a");
         args->push(params[i], nullptr);
      }
      // LocalVar will sanitize and discard non-node values so we cannot use the ReferenceHolder
      ReferenceArgumentHelper rsah(rs, &xsink2);
      args->push(rsah.getArg(), nullptr); // caller owns ref
      int sid = rts ? pgm->getStatementId(rts) : 0;
      ReferenceArgumentHelper rtsah(sid, &xsink2);
      args->push(rtsah.getArg(), nullptr); // caller owns ref
      printd(5, "QoreDebugProgramWithCoreObject::callMethod(%s) this: %p, pgm: %p, param#: %d, rs: %d, rts: %d, xsink2: %d\n", name, this, pgm, paramCount, rs, sid, xsink2.isEvent());
      // the cancellations that the code of the debugger raises, and whether a cancellation was pending before the
      // callback; see below
      unsigned cancel_raise_count = qore_get_cancel_raise_count();
      bool cancel_pending = qore_is_thread_cancel_requested();
      {
         // the code of the debugger runs with the cancellation of the thread deferred, so that it always completes
         // and the debugged code is cancelled where it would be without the debugger: a cancellation point in the
         // debugger's code (a loop, a lock or a wait, such as the wait of a stopped thread for its clients) does not
         // raise it, and a thread that is cancelled while it is stopped stays stopped until a client resumes it or
         // the debugger releases it (qore#5794).  Restricted code never runs with the cancellation deferred, as with
         // defer_thread_cancel() (qore#7737)
         assert(qo->getProgram());
         std::optional<QoreCancelDeferralHelper> cdh;
         if (!qore_program_is_restricted(qo->getProgram())) {
            cdh.emplace();
         }
         // a debugger callback is not a call made by the debugged code that runs on the thread, which does not
         // allow debugging: it is made on behalf of the debugger, with the options of the debugger object's Program
         QoreCallbackCallerHelper caller(qo->getProgram());
         qo->evalMethod(name, *args, &xsink2);
      }
      QoreValue rsv(rsah.getOutputValue());
      rs = (DebugRunStateEnum) rsv.getAsBigInt();
      rsv.discard(&xsink2);

      QoreValue rtsv(rtsah.getOutputValue());
      sid = rtsv.getAsBigInt();
      rtsv.discard(&xsink2);
      if (sid <= 0) {
         rts = nullptr;
      } else {
         rts = pgm->resolveStatementId(sid);
      }

      //printd(5, "QoreDebugProgramWithCoreObject::callMethod(%s) this: %p, pgm: %p, rs: %d\n", name, this, pgm, rs);
      /* catch all exceptions from debug code, optionally we could assimilate on demand or create exception handler
       * but developer can try/catch by himself to handle it
       */
      // a debugger ends the thread, as when it ends the program, with THREAD-CANCELLED, which the thread raises at the
      // statement, function or event that the callback was made for; the other exceptions of the code of the
      // debugger do not change the program
      // a thread that raises an exception already, such as the exception that the callback was made for, cannot
      // raise THREAD-CANCELLED as well, as the program could catch the other exception and keep running: the end of
      // the thread is then requested as a cancellation of the thread scoped to the program, which the next
      // cancellation point of the thread raises, whatever the order of the debugger's commands (qore#5987)
      if (xsink && xsink2.isException()) {
         // the error code and description can be inline short strings, which have no node (issue #7038)
         if (QoreStringDataHelper(xsink2.getExceptionErr()) == "THREAD-CANCELLED") {
            if (!*xsink) {
               xsink->assimilate(xsink2);
            } else {
               // a pending request (as the one with which terminateProgram() cancels the threads, or one of the host
               // code, which is not scoped to the program) is kept as it is
               if (!qore_is_thread_cancel_requested()) {
                  QoreStringDataHelper desc(xsink2.getExceptionDesc());
                  qore_request_current_thread_cancel(desc.c_str(), pgm->getProgramId());
               }
               // handled here: not reported as an unhandled exception of the thread
               xsink2.clear();
            }
         }
      }
      // a cancellation that arrived while the code of the debugger ran with the cancellation deferred, which it
      // would otherwise have raised there, or a cancellation (or an interrupt) that the code of the debugger raised
      // and did not give to the debugged code (it handled the exception; sandboxed debugger code runs without the
      // deferral), is raised for the debugged code here, at the statement, function or event that the callback was
      // made for, if it is still pending, so that it is not lost, also when debugging has ended and no other
      // cancellation point follows; the callback is no cancellation point otherwise (a cancellation pending before
      // it is raised where the debugged code raises it without a debugger).  A thread that raises an exception
      // already, such as the cancellation that the callback was made for, raises nothing more
      if (xsink && !*xsink && (qore_get_cancel_raise_count() != cancel_raise_count
            || (!cancel_pending && qore_is_thread_cancel_requested()))) {
         qore_check_cancel(xsink, "debugger callback");
      }
   }

public:
   DLLLOCAL QoreDebugProgramWithQoreObject(QoreObject* n_qo): qo(n_qo) {
      qore_debug_program_private::setCallbackObject(this, n_qo);
      //printd(5, "QoreDebugProgramWithCoreObject::QoreDebugProgramWithCoreObject() this: %p, qo: %p\n", this, n_qo);
   }
   //! Detaches the Programs, as the destructor of the class does, for an object whose destructor is not run
   /** its constructor failed, for example
   */
   DLLLOCAL virtual void objectReleased(ExceptionSink* xsink) override {
      qore_debug_program_private::objectDeleted(this, xsink);
   }
   DLLLOCAL virtual void refForCallback() override {
      qo->ref();
   }
   DLLLOCAL virtual void derefForCallback(ExceptionSink* xsink) override {
      qo->deref(xsink);
   }
   DLLLOCAL virtual void onAttach(QoreProgram *pgm, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink) override {
      //printd(5, "QoreDebugProgramWithCoreObject::onAttach() this: %p, pgm: %p\n", this, pgm);
      ExceptionSink xsink2;
      callMethod("onAttach", pgm, 0, 0, rs, rts, xsink, xsink2);
   }
   DLLLOCAL virtual void onDetach(QoreProgram *pgm, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink) override {
      printd(5, "QoreDebugProgramWithCoreObject::onDetach() this: %p, pgm: %p\n", this, pgm);
      ExceptionSink xsink2;
      callMethod("onDetach", pgm, 0, 0, rs, rts, xsink, xsink2);
   }
   DLLLOCAL virtual void onStep(QoreProgram *pgm, const StatementBlock *blockStatement, const AbstractStatement *statement, unsigned bkptId, int &flow, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink) override {
      ExceptionSink xsink2;
      QoreValue params[4];
      params[0] = pgm->getStatementId(blockStatement);
      params[1] = statement ? QoreValue(pgm->getStatementId(statement)) : QoreValue();
      /*
      if (!params[0]->getAsInt())
         printd(5, "QoreDebugProgramWithCoreObject::onStep::blockStatement:%s:%d-%d:%s\n", blockStatement->loc.getFile(), blockStatement->loc.start_line, blockStatement->loc.end_line, typeid(blockStatement).name());
      if (statement && !params[1]->getAsInt()) {
         printd(5, "QoreDebugProgramWithCoreObject::onStep::statement:%s:%d-%d:%s\n", statement->loc.getFile(), statement->loc.start_line, statement->loc.end_line, typeid(statement).name());
      }*/
      params[2] = bkptId > 0 ? QoreValue(bkptId) : QoreValue();
      // LocalVar will sanitize and discard non-node values so we cannot use the ReferenceHolder
      ReferenceArgumentHelper rah(flow, &xsink2);
      params[3] = rah.getArg(); // caller owns ref
      callMethod("onStep", pgm, 4, params, rs, rts, xsink, xsink2);
      QoreValue v(rah.getOutputValue());
      flow = v.getAsBigInt();
      v.discard(&xsink2);
   }
   DLLLOCAL virtual void onFunctionEnter(QoreProgram *pgm, const StatementBlock *blockStatement, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink) override {
      ExceptionSink xsink2;
      QoreValue params[1];
      params[0] = pgm->getStatementId(blockStatement);
      /*
      if (!params[0]->getAsInt())
         printd(5, "QoreDebugProgramWithCoreObject::onFunctionEnter::blockStatement:%s:%d-%d:%s\n", blockStatement->loc.getFile(), blockStatement->loc.start_line, blockStatement->loc.end_line, typeid(blockStatement).name());
      */
      callMethod("onFunctionEnter", pgm, 1, params, rs, rts, xsink, xsink2);
   }
   DLLLOCAL virtual void onFunctionExit(QoreProgram *pgm, const StatementBlock *blockStatement, QoreValue& returnValue, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink) override {
      ExceptionSink xsink2;
      QoreValue params[2];
      params[0] = pgm->getStatementId(blockStatement);
      /*
      if (!params[0]->getAsInt())
         printd(5, "QoreDebugProgramWithCoreObject::onFunctionExit::blockStatement:%s:%d-%d:%s\n", blockStatement->loc.getFile(), blockStatement->loc.start_line, blockStatement->loc.end_line, typeid(blockStatement).name());
      */
      //printd(5, "QoreDebugProgramWithCoreObject::onFunctionExit() getRetValue#0: type: %d, in: %p\n", returnValue.type, returnValue.getInternalNode());
      ReferenceArgumentHelper rah(returnValue, &xsink2);
      params[1] = rah.getArg(); // caller owns ref
      callMethod("onFunctionExit", pgm, 2, params, rs, rts, xsink, xsink2);
      returnValue = rah.getOutputValue(); // caller owns ref
      //printd(5, "QoreDebugProgramWithCoreObject::onFunctionExit() getRetValue#3: type: %d, in: %p\n", returnValue.type, returnValue.getInternalNode());
   }
   DLLLOCAL virtual void onException(QoreProgram *pgm, const AbstractStatement *statement, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink) override {
      ExceptionSink xsink2;
      QoreValue params[3];
      params[0] = pgm->getStatementId(statement);
      /*
      if (!params[0]->getAsInt())
         printd(5, "QoreDebugProgramWithCoreObject::onException::statement:%s:%d-%d:%s\n", statement->loc.getFile(), statement->loc.start_line, statement->loc.end_line, typeid(statement).name());
      */
      QoreException* except = qore_exception_sink_ops(xsink).getException();
      {
         // a debugger is the host's tool: it is given the locations in full (qore#7507)
         QoreHashNode* h = except->makeExceptionObjectFor(false);
         // the ID of the exception, which is the same in each event of the exception, also after a rethrow (#5906)
         qore_hash_private::get(*h)->setKeyValueIntern("debug_id", except->getDebugId());
         params[1] = h;
      }
      // LocalVar will sanitize and discard non-node values so we cannot use the ReferenceHolder
      ReferenceArgumentHelper rah(QoreValue(false), &xsink2);
      params[2] = rah.getArg(); // caller owns ref
      callMethod("onException", pgm, 3, params, rs, rts, xsink, xsink2);
      QoreValue v(rah.getOutputValue());
      if (v.getAsBool()) {
         xsink->clear();  // dismiss exception
      }
      v.discard(&xsink2);
   }
   //! calls DebugProgram::onWarning() (qore#7789)
   DLLLOCAL virtual void onWarning(QoreProgram* pgm, const char* err, const char* desc, const QoreHashNode* info,
         ExceptionSink* xsink) override {
      // a Program whose last reference has been released is being removed from the debugger; nothing is called
      QoreObject* pgm_obj = qore_program_private::getProgramControl(pgm);
      if (!pgm_obj) {
         return;
      }
      ExceptionSink xsink2;
      ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), &xsink2);
      args->push(pgm_obj, nullptr);
      args->push(new QoreStringNode(err), nullptr);
      args->push(new QoreStringNode(desc), nullptr);
      args->push(info ? info->hashRefSelf() : new QoreHashNode(autoTypeInfo), nullptr);
      {
         // as for the other callbacks (see callMethod()): the code of the debugger runs with the cancellation of the
         // thread deferred, unless it is restricted, and with the options of the debugger object's Program
         assert(qo->getProgram());
         std::optional<QoreCancelDeferralHelper> cdh;
         if (!qore_program_is_restricted(qo->getProgram())) {
            cdh.emplace();
         }
         QoreCallbackCallerHelper caller(qo->getProgram());
         qo->evalMethod("onWarning", *args, &xsink2);
      }
      // raised to the code that added the Program to the debugger; discarded at a debugger event (no xsink)
      if (xsink && xsink2) {
         xsink->assimilate(xsink2);
      } else {
         xsink2.clear();
      }
   }

   //! calls DebugProgram::onDataBreakpoint() (qore#5565)
   DLLLOCAL virtual void onDataBreakpoint(QoreProgram* pgm, const AbstractStatement* statement,
         const QoreListNode* hits, DebugRunStateEnum& rs, const AbstractStatement*& rts, ExceptionSink* xsink) override {
      // a Program whose last reference has been released is being removed from the debugger; nothing is called (and
      // the list is not referenced, as callMethod() takes the parameters only when it calls the method)
      ExceptionSink xsink2;
      {
         // the object returned is referenced
         ReferenceHolder<QoreObject> pgm_obj(qore_program_private::getProgramControl(pgm), &xsink2);
         if (!pgm_obj) {
            return;
         }
      }
      QoreValue params[2];
      params[0] = pgm->getStatementId(statement);
      params[1] = hits->listRefSelf();
      callMethod("onDataBreakpoint", pgm, 2, params, rs, rts, xsink, xsink2);
   }

   //! calls DebugProgram::onDataBreakpointExpired() (qore#5565)
   DLLLOCAL virtual void onDataBreakpointExpired(QoreProgram* pgm, const QoreListNode* ids, ExceptionSink* xsink)
         override {
      // a Program whose last reference has been released is being removed from the debugger; nothing is called
      QoreObject* pgm_obj = qore_program_private::getProgramControl(pgm);
      if (!pgm_obj) {
         return;
      }
      ExceptionSink xsink2;
      {
         ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), &xsink2);
         args->push(pgm_obj, nullptr);
         args->push(ids->listRefSelf(), nullptr);
         // as for the other callbacks (see callMethod()): the code of the debugger runs with the cancellation of the
         // thread deferred, unless it is restricted, and with the options of the debugger object's Program
         assert(qo->getProgram());
         std::optional<QoreCancelDeferralHelper> cdh;
         if (!qore_program_is_restricted(qo->getProgram())) {
            cdh.emplace();
         }
         QoreCallbackCallerHelper caller(qo->getProgram());
         qo->evalMethod("onDataBreakpointExpired", *args, &xsink2);
      }
      // the thread does not stop: the exceptions of the debugger are not raised to the debugged code
      xsink2.clear();
   }

   //! calls DebugProgram::onDataBreakpointForeignChange() (qore#5565)
   DLLLOCAL virtual void onDataBreakpointForeignChange(QoreProgram* pgm, const AbstractStatement* statement,
         const QoreListNode* hits, ExceptionSink* xsink) override {
      // a Program whose last reference has been released is being removed from the debugger; nothing is called
      QoreObject* pgm_obj = qore_program_private::getProgramControl(pgm);
      if (!pgm_obj) {
         return;
      }
      ExceptionSink xsink2;
      {
         ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), &xsink2);
         args->push(pgm_obj, nullptr);
         args->push(pgm->getStatementId(statement), nullptr);
         args->push(hits->listRefSelf(), nullptr);
         // as for onDataBreakpointExpired()
         assert(qo->getProgram());
         std::optional<QoreCancelDeferralHelper> cdh;
         if (!qore_program_is_restricted(qo->getProgram())) {
            cdh.emplace();
         }
         QoreCallbackCallerHelper caller(qo->getProgram());
         qo->evalMethod("onDataBreakpointForeignChange", *args, &xsink2);
      }
      // the thread does not stop: the exceptions of the debugger are not raised to the debugged code
      xsink2.clear();
   }

   DLLLOCAL virtual void onExit(QoreProgram *pgm, const StatementBlock *blockStatement, QoreValue& returnValue, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink) override {
      ExceptionSink xsink2;
      QoreValue params[2];
      params[0] = pgm->getStatementId(blockStatement);
      /*
      if (!params[0]->getAsInt())
         printd(5, "QoreDebugProgramWithCoreObject::onExit::blockStatement:%s:%d-%d:%s\n", blockStatement->loc.getFile(), blockStatement->loc.start_line, blockStatement->loc.end_line, typeid(blockStatement).name());
      */
      //printd(5, "QoreDebugProgramWithCoreObject::onExit() getRetValue#0: type: %d, in: %p\n", returnValue.type, returnValue.getInternalNode());
      ReferenceArgumentHelper rah(returnValue, &xsink2);
      params[1] = rah.getArg(); // caller owns ref
      // the end of the Program's run (its top-level block) goes to onRunExit(), whose default calls onExit(); the
      // end of a thread gives no statement (#3401)
      callMethod(qore_program_private::isTopLevelBlock(pgm, blockStatement) ? "onRunExit" : "onExit", pgm, 2, params,
         rs, rts, xsink, xsink2);
      returnValue = rah.getOutputValue(); // caller owns ref
      //printd(5, "QoreDebugProgramWithCoreObject::onExit() getRetValue#3: type: %d, in: %p\n", returnValue.type, returnValue.getInternalNode());
   }
};


#endif // _QORE_CLASS_DEBUGPROGRAM_H
