/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
  QC_Expression.h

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

#ifndef _QORE_CLASS_EXPRESSION_H
#define _QORE_CLASS_EXPRESSION_H

#include "qore/intern/qore_program_private.h"

#include <optional>

class QoreExpression : public AbstractPrivateData {
public:
    DLLLOCAL QoreExpression(QoreProgram& qore_pgm, const QoreStringNode& source, const QoreStringNode& label, ExceptionSink* xsink)
        : pgm(qore_program_private::get(qore_pgm)) {
        pgm->depRef();
        // code restricted from external information cannot compile an expression into another Program that is not
        // restricted from it: the expression's code, written by the restricted code, would run as the Program's code
        // and could hand out code of the Program that answers for its host (qore#7693; fails closed)
        if (qore_program_check_code_creation(&qore_pgm, "create an expression", xsink)) {
            exp = nullptr;
            return;
        }
        // the destructor does not run if the constructor throws: the reference is released here then
        try {
            exp = pgm->createExpression(source, label, xsink);
        } catch (...) {
            pgm->depDeref();
            throw;
        }
    }

    DLLLOCAL ~QoreExpression() {
        if (exp) {
            pgm->deleteExpression(exp);
        }
        pgm->depDeref();
    }

    DLLLOCAL QoreValue eval(ExceptionSink* xsink) const {
        // a call of user code: an expression can evaluate itself more than once without any other call
        if (check_user_call(xsink)) {
            return QoreValue();
        }
        ValueHolder rv(xsink);
        {
            // the expression's code answers the requests of information of the host as a caller restricted from
            // external information would (qore#7678)
            QoreLentProgramInfoHelper lent_info(pgm->pgm, xsink);
            if (*xsink) {
                return QoreValue();
            }
            // the code that evaluates the expression answers for the changes of the Program that it makes (qore#9790)
            std::optional<QoreProgramEntryRecordHelper> entry;
            {
                // an object that Program::getExpression() returned has the Program of the expression as its own, which
                // the call of the method set as the call Program context: the calling code is judged with its own
                QoreFunctionCallProgramContextHelper caller_context(getProgram(), nullptr);
                entry.emplace(getProgram());
            }
            rv = pgm->evalExpression(exp, xsink);
        }
        // code that the expression gives (a closure that it creates, a call reference, an object), called later
        // outside the call, would answer for the host: refused to code restricted from external information, as the
        // values that it fetches by name are (qore#7693)
        if (rv && qore_program_check_fetched_code_value(pgm->pgm, *rv, "Expression::eval()", xsink)) {
            return QoreValue();
        }
        return rv.release();
    }

    DLLLOCAL QoreProgram* getProgram() const {
        return pgm ? pgm->pgm : nullptr;
    }

protected:
    qore_program_private* pgm;
    q_exp_t exp = nullptr;
};

DLLLOCAL inline QoreListNode* qore_expression_check_values(AbstractPrivateData* pd) {
    QoreProgram* pgm = static_cast<QoreExpression*>(pd)->getProgram();
    return pgm ? qore_program_check_values(pgm) : nullptr;
}

DLLEXPORT extern qore_classid_t CID_EXPRESSION;
DLLEXPORT extern QoreClass* QC_EXPRESSION;
DLLLOCAL QoreClass *initExpressionClass(QoreNamespace& ns);

#endif
