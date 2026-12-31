/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QoreLogger.h Logger class definition */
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

#ifndef _QORE_MODULE_LOGGER_LOGGER_H

#define _QORE_MODULE_LOGGER_LOGGER_H

#include "qore_logger.h"
// the appenders of a logger (AppenderInfo); included here so that the header is complete after qore/Qore.h, as a
// build of separate units needs (qore#9040)
#include "QoreLoggerInterface.h"
#include "QoreLoggerAppender.h"

#include <vector>

class QoreLoggerStoreMark;

//! an appender of a Logger
/** While the Logger object exists, the reference to the appender object is held by its \c appenders internal member,
    where the deterministic garbage collector can follow it (see design/dgc.md, Pattern A), so that a cycle through an
    appender referencing its logger is collected; when the Logger object is destroyed, its private data, which can be
    referenced longer (by a child logger), takes over the reference
*/
struct AppenderInfo {
    //! the appender object; referenced only after the Logger object is destroyed, see above
    QoreObject* app;
    //! the appender's private data for optimized calls, if any; referenced
    QoreLoggerAppender* a;

    DLLLOCAL AppenderInfo(QoreObject* app, QoreLoggerAppender* a) : app(app), a(a) {
    }

    //! releases the references held
    /** @param owns_app true if the reference to the appender object is held here
    */
    DLLLOCAL void deref(ExceptionSink* xsink, bool owns_app) {
        assert(app);
        if (owns_app) {
            app->deref(xsink);
        }
#ifdef DEBUG
        app = nullptr;
#endif
        if (a) {
            a->deref(xsink);
#ifdef DEBUG
            a = nullptr;
#endif
        }
    }
};

struct AppenderCallInfo {
    QoreObject* app;
    QoreLoggerAppender* a;

    DLLLOCAL AppenderCallInfo(const AppenderInfo& ai) : app(ai.app->objectRefSelf()), a(ai.a) {
        if (a) {
            a->ref();
        }
    }

    DLLLOCAL AppenderCallInfo(AppenderCallInfo&& old) : app(old.app), a(old.a) {
        old.app = nullptr;
        old.a = nullptr;
    }

    DLLLOCAL ~AppenderCallInfo() = default;

    DLLLOCAL void deref(ExceptionSink* xsink) {
        if (app) {
            app->deref(xsink);
#ifdef DEBUG
            app = nullptr;
#endif
        }
        if (a) {
            a->deref(xsink);
#ifdef DEBUG
            a = nullptr;
#endif
        }
    }

private:
    AppenderCallInfo(const AppenderCallInfo&) = delete;
    AppenderCallInfo& operator=(const AppenderCallInfo&) = delete;
};

class QoreLogger : public QoreLoggerInterface, public AbstractDestructorPrivateData {
public:
    //! Logger additivity
    /** If set to true then child loggers will inherit the appenders of their ancestors by default
    */
    bool additivity = true;

    //! The name of this Logger instance.
    SimpleRefHolder<QoreStringNode> name;

    //! For the deserializer
    DLLLOCAL QoreLogger(QoreObject* self, bool additivity, const QoreStringNode* name) : QoreLoggerInterface(self),
            additivity(additivity), name(name ? name->stringRefSelf() : nullptr), self(self) {
    }

    DLLLOCAL QoreLogger(QoreObject* self) : QoreLoggerInterface(self), self(self) {
    }

    using QoreLoggerInterface::deref;
    //! Releases a reference; the last one releases the logger and its reference to its parent logger
    /** The parent loggers that the release of a chain releases in turn are released in a loop, not by a call for
        each of them, in the order of such calls: the levels from the logger to its parents, then the appenders from
        the last parent released back to the logger
    */
    DLLLOCAL virtual void deref(ExceptionSink* xsink) override {
        if (!ROdereference()) {
            return;
        }
        // the loggers whose last reference was released, in the order of the chain
        std::vector<QoreLogger*> released;
        QoreLogger* l = this;
        while (true) {
            if (l->currentLevel) {
                l->currentLevel->deref(xsink);
            }
            // no visitor can reach the object at its last reference; the fields are taken out as every write of them
            // is made (see QoreLoggerVisitedField), and released after the lock
            QoreLogger* p = l->takeParentAtRelease();
            bool last = p && p->ROdereference();
            try {
                released.push_back(l);
            } catch (std::bad_alloc&) {
                // without memory for the list, the rest of the chain is released by a call
                if (last) {
                    p->ref();
                    p->deref(xsink);
                    last = false;
                }
                l->releaseAppenders(xsink);
                delete l;
                break;
            }
            if (!last) {
                break;
            }
            l = p;
        }
        for (auto i = released.rbegin(), e = released.rend(); i != e; ++i) {
            (*i)->releaseAppenders(xsink);
            delete *i;
        }
    }

    //! Called when the Logger object is destroyed; takes over the references to the appender objects
    /** The \c appenders internal member that references the appender objects is released with the object, but the
        private data can be referenced longer (by a child logger) and keeps using the appenders
    */
    DLLLOCAL void destructor(ExceptionSink* xsink);

    //! Does the same for an object that is deleted without its destructor (its constructor failed, for example)
    DLLLOCAL virtual void objectReleased(ExceptionSink* xsink) override {
        destructor(xsink);
    }

    DLLLOCAL QoreStringNode* getName() const;

    DLLLOCAL QoreValue getParent(ExceptionSink* xsink);

    DLLLOCAL void setParent(ExceptionSink* xsink, ReferenceHolder<QoreObject>& parent,
            ReferenceHolder<QoreLogger>& p);

    DLLLOCAL void setLevel(ExceptionSink* xsink, ReferenceHolder<QoreObject>& holder,
            ReferenceHolder<QoreLoggerLevel>& l);

    DLLLOCAL void setParentIntern(ExceptionSink* xsink, QoreObject* parent);

    //! Registers the fork handler of the lock of the parent chains; called when the module is initialized
    DLLLOCAL static void init(ExceptionSink* xsink);

    //! Removes the fork handler of the lock of the parent chains; called when the module is deleted
    DLLLOCAL static void del();
    DLLLOCAL void setLevelIntern(ExceptionSink* xsink, QoreObject* level);
    DLLLOCAL void setLevelIntern(ExceptionSink* xsink, ReferenceHolder<QoreObject>& holder,
            ReferenceHolder<QoreLoggerLevel>& l, ValueHolder& displaced);

    DLLLOCAL QoreValue getLevel(ExceptionSink* xsink, bool effective = true);

    DLLLOCAL QoreValue decLevel(ExceptionSink* xsink);

    DLLLOCAL QoreValue incLevel(ExceptionSink* xsink);

    DLLLOCAL void setAdditivity(bool enable);

    DLLLOCAL bool getAdditivity() const;

    DLLLOCAL void callAppenders(ExceptionSink* xsink, const QoreObject* event, QoreLoggerEvent* e);

    DLLLOCAL void addAppender(ExceptionSink* xsink, const QoreObject* appender,
            ReferenceHolder<QoreLoggerAppender>& a);

    DLLLOCAL void removeAppender(ExceptionSink* xsink, const QoreObject* appender);

    DLLLOCAL void removeAllAppenders(ExceptionSink* xsink);

    DLLLOCAL QoreListNode* getAppenders(ExceptionSink* xsink);

    //! Returns the Qore values that the private data holds, for the value-aware registration checks (qore#7848)
    /** Takes the lock of the fields that it reads (values_m), which no thread holds for long, and not the lock of the
        setters, which can be held while Qore code runs: the values are read whatever that code does (qore#8061)

        @return a new list of the values (referenced), or nullptr if they cannot be read (an appender or parent object
        that was deleted, which the logger still uses: refused, fails closed)
    */
    DLLLOCAL QoreListNode* getValuesForCheck();

    DLLLOCAL void log(ExceptionSink* xsink, const QoreLoggerLevel* level, const QoreStringNode* message,
            const QoreListNode* args, size_t offset);

    DLLLOCAL void logEvent(ExceptionSink* xink, const QoreObject* event, QoreLoggerEvent* e);

    DLLLOCAL bool isEnabledFor(ExceptionSink* xsink, const QoreLoggerLevel* level);

    //! Returns the location of the call of the calling builtin, as the calling code sees it (qore#9255)
    DLLLOCAL static QoreHashNode* getLocation(ExceptionSink* xsink);

    //! Returns a new LoggerEvent object for the given event created by this logger
    DLLLOCAL QoreObject* newEventObject(QoreLoggerEvent* ev, ExceptionSink* xsink);

protected:
    //! Pointer to the current object
    QoreObject* self;

    //! The assigned Logger level. If @ref nothing, the parent level is used
    QoreLoggerLevel* currentLevel = nullptr;

    //! The parent logger. Unassigned if this is the root logger; changed only with values_m held (qore#8061)
    QoreLoggerVisitedField<QoreLogger*> parent;

    //! Appender list; the appender objects are referenced by the \c appenders internal member, see AppenderInfo;
    //! changed only with values_m held (qore#8061)
    typedef std::vector<AppenderInfo> app_vec_t;
    QoreLoggerVisitedField<app_vec_t> appenders;

    //! True if the references to the appender objects are held by the list (after the Logger object is destroyed)
    bool owns_apps = false;

    //! Sets the \c appenders internal member to the appender objects in the list; must be called with the lock held
    /** The member is written before the list changes: a write that is refused (a shared logger changed by
        restricted code) leaves the logger as it was (qore#7950)

        @param displaced set to the list that the member held, which the caller releases after the lock, so that the
        write releases nothing that runs code (the destructor of an appender)
        @param skip an appender of the list that the member leaves out (one that is removed)
        @param add an appender that the member has at the end (one that is added)

        @return 0 if the member was written, -1 if an exception was raised
    */
    DLLLOCAL int setAppenderMember(ExceptionSink* xsink, ValueHolder& displaced, const QoreObject* skip = nullptr,
            const QoreObject* add = nullptr);

    //! Marks the appenders that the appenders internal member holds now with \a sm, before the lock is taken: a
    //! change of the list stores them again (qore#7882)
    DLLLOCAL int markAppenders(QoreLoggerStoreMark& sm, ExceptionSink* xsink);

    //! The lock to protect object manipulation; also taken by the const getAdditivity()
    mutable QoreRWLock lock;

    //! The lock of the fields that the visitor of the registration walks reads: \c appenders and \c parent (qore#8061)
    /** Innermost: a setter, which holds \c lock, takes it only to change those fields, after it wrote the internal
        member that holds the new value (which marks the value if the logger is registered); it calls no Qore code, frees
        nothing that runs code, takes no other lock and raises no exception with it held.  getValuesForCheck() takes it
        alone, so it waits only for such a change
    */
    mutable QoreThreadLock values_m;

#ifdef DEBUG
public:
    //! Makes getValuesForCheck() say that the values cannot be read now (tests, qore#8061)
    QoreLoggerDbgValuesBusy dbg_values_busy;

    //! Runs \a code with the lock that the setters take held for writing; the visitor of the registration walks does
    //! not wait for it (tests, qore#7882, qore#8061)
    DLLLOCAL void dbgWithLock(const ResolvedCallReferenceNode* code, ExceptionSink* xsink) {
        QoreAutoRWWriteLocker awl(lock);
        code->execValue(nullptr, xsink).discard(xsink);
    }

    //! Returns true if the lock that the setters take is free now: the current thread does not hold it, nor does
    //! another (tests: the code that a marking walk runs, qore#7882)
    DLLLOCAL bool dbgLockFree() {
        if (lock.trywrlock()) {
            return false;
        }
        lock.unlock();
        return true;
    }
protected:
#endif

    DLLLOCAL QoreLoggerLevel* getLoggerLevel(ExceptionSink* xsink, bool effective = true);

    DLLLOCAL void logIntern(ExceptionSink* xsink, const QoreLoggerLevel* level, const QoreStringNode* message,
            const QoreListNode* args, size_t offset, const QoreHashNode* location,
            const QoreCallStackFramePids* location_pids, bool check_throwable);

    DLLLOCAL void logIntern(ExceptionSink* xsink, const QoreLoggerLevel* level, const QoreStringNode* message,
            const QoreListNode* args, size_t offset, const QoreHashNode* location,
            const QoreCallStackFramePids* location_pids, bool check_throwable, const DateTimeNode* timestamp);

    //! Releases the appenders at the last reference of the logger
    DLLLOCAL void releaseAppenders(ExceptionSink* xsink) {
        app_vec_t apps = appenders.exchange(values_m, app_vec_t());
        for (auto& i : apps) {
            i.deref(xsink, owns_apps);
        }
    }

    //! Logs the message with this logger and passes it to the parent loggers in a loop
    /** @param check_throwable if the last argument can be the throwable of the message, which the first logger that
        logs the message decides
    */
    DLLLOCAL void logChain(ExceptionSink* xsink, const QoreLoggerLevel* level, const QoreStringNode* message,
            const QoreListNode* args, size_t offset, const QoreHashNode* location,
            const QoreCallStackFramePids* location_pids, bool check_throwable, const DateTimeNode* timestamp);

    //! Changes the parent; \a displaced gets the parent object and \a old_parent the parent logger that the logger
    //! had, which the caller releases after its locks
    DLLLOCAL void setParentIntern(ExceptionSink* xsink, ReferenceHolder<QoreObject>& parent,
            ReferenceHolder<QoreLogger>& p, ValueHolder& displaced, ReferenceHolder<QoreLogger>& old_parent);

    //! Takes the parent logger out at the last reference of the logger
    DLLLOCAL QoreLogger* takeParentAtRelease();

    //! Returns true if this logger is in the chain that starts at \a l; called with the chain's lock held
    DLLLOCAL bool chainHolds(const QoreLogger* l) const;
};

//! the private data visitor of the Logger class (qore#7848)
DLLLOCAL QoreListNode* qore_logger_check_values(AbstractPrivateData* pd);

#endif
