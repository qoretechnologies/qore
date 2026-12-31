/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QoreLoggerAppenderWithLayout.h LoggerAppenderWithLayout class definition */
/*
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

#ifndef _QORE_MODULE_LOGGER_LOGGERAPPENDERWITHLAYOUT_H

#define _QORE_MODULE_LOGGER_LOGGERAPPENDERWITHLAYOUT_H

#include <atomic>
#include <memory>

// forward references
class QoreLoggerLayoutPattern;

//! The state of an appender that a copy takes over, referenced in one locked section of the original
struct QoreLoggerAppenderCopyState {
    ReferenceHolder<QoreListNode> filters;
    ReferenceHolder<QoreObject> queue;
    ReferenceHolder<QoreLoggerAppenderQueue> qqueue;
    //! the state of an appender with a layout
    ReferenceHolder<QoreObject> layout;
    ReferenceHolder<QoreLoggerLayoutPattern> llp;
    bool host_info = false;
    std::shared_ptr<QoreLocationReceiverView> location_view;

    DLLLOCAL QoreLoggerAppenderCopyState(ExceptionSink* xsink);
    DLLLOCAL ~QoreLoggerAppenderCopyState();
};

class QoreLoggerAppenderWithLayout : public QoreLoggerAppender {
public:
    DLLLOCAL QoreLoggerAppenderWithLayout(QoreObject* self, const QoreObject* layout, ExceptionSink* xsink);

    DLLLOCAL QoreLoggerAppenderWithLayout(QoreObject* self, const QoreStringNode* n, const QoreObject* layout,
            ExceptionSink* xsink);

    //! Creates the private data of a copy; see QoreLoggerAppender
    DLLLOCAL QoreLoggerAppenderWithLayout(ExceptionSink* xsink, QoreObject* self,
            const QoreLoggerAppenderWithLayout& old) : QoreLoggerAppender(xsink, self, old) {
    }

    DLLLOCAL void setLayout(ExceptionSink* xsink, const QoreObject* layout);

protected:
    //! Sets the layout; called with the lock held, once the layout was marked (qore#7882)
    /** @param new_llp the private data of a pattern layout, taken if the layout is set
        @param displaced set to the layout that the member held, which the caller releases after the lock (qore#7950)
    */
    /** @param view the view of the locations of the code that sets the layout, taken if the layout is set
    */
    DLLLOCAL void setLayoutLocked(ExceptionSink* xsink, const QoreObject* layout,
            ReferenceHolder<QoreLoggerLayoutPattern>& new_llp, ReferenceHolder<QoreObject>& displaced,
            std::shared_ptr<QoreLocationReceiverView>& view);

    //! Adds the layout; called with values_m held (qore#7848, qore#8061)
    DLLLOCAL virtual void addValuesForCheckLocked(QoreListNode& l) const override {
        if (layout) {
            l.push(layout->objectRefSelf(), nullptr);
        }
    }

public:

    DLLLOCAL QoreObject* getLayout();

    //! Formats the event with the layout
    /** @param builtin true if no Qore code is between the appender's processing of the event and this call
        (QoreLoggerAppender::post()): a layout pattern's location fields are then given as the code that set the layout
        sees them (qore#9255); false if Qore code calls it (the serializeImpl() method), which gets them as it sees
        them (qore#9613)
    */
    DLLLOCAL QoreValue serializeImpl(ExceptionSink* xsink, const QoreObject* event, QoreLoggerEvent* e, bool builtin);

protected:
    //! The layout object; referenced by the layout internal member, or here after the object is destroyed; changed
    //! only with values_m held (qore#8061)
    QoreLoggerVisitedField<QoreObject*> layout;
    QoreLoggerLayoutPattern* llp = nullptr;
    //! if the layout may format the values of the host (%h, %P, %E) for this appender
    /** Decided for the code that sets the layout (when the appender is created, or with setLayout()): not if it
        is restricted from external information, so an appender of such code gets no values of the host from a layout
        of the host (qore#7586)
    */
    std::atomic<bool> host_info{false};
    //! the view of the call-site locations of the code that set the layout, with which the layout formats the
    //! location of an event for this appender; read and changed with the lock held
    /** The formatting runs in the thread of the code that logs: an appender of code with a restricted view gets the
        locations that it would get from its own call stack, whatever code logs through it (qore#9255)
    */
    std::shared_ptr<QoreLocationReceiverView> location_view;

    DLLLOCAL virtual void getCopyStateLocked(QoreLoggerAppenderCopyState& state) const override;

    //! Sets the state in a copy
    /** The code that makes the copy counts as well as the code that set the layout of the original, so that a copy
        gives its code nothing that the code could not get from an appender of its own: the values of the host are
        formatted only if both may have them, and code that may not have the secrets of the host (sandboxed code, or
        code restricted from external information) gets the locations that it sees itself
    */
    DLLLOCAL virtual int setCopyState(QoreLoggerAppenderCopyState& state, ExceptionSink* xsink) override;

    using QoreLoggerAppender::derefIntern;
    DLLLOCAL virtual void derefIntern(ExceptionSink* xsink) override;

    DLLLOCAL virtual void takeRefsLocked() override {
        if (layout) {
            layout->ref();
        }
    }
};

#endif
