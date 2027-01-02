/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QoreLogger.cpp Logger class definition */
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

#include "qore_logger.h"
#include "QC_Logger.h"

#include "qore/intern/QoreNeverDestroyed.h"

namespace {
//! Serializes the writes of the parent pointer of every logger, so that the check for a cycle sees a chain that no
//! other change alters meanwhile
/** Every write of QoreLogger::parent is made with it held: the change in setParentIntern() and the exchange at the last
    reference (takeParentAtRelease()); a logger is created without a parent.  It is held only for the walk of a chain
    and the exchange of one pointer: with it held, only the lock of the logger's fields (values_m) is taken, whose
    holders take no other lock, no reference is released and no code runs.  The lock order is the logger's own write
    lock (when setParent() makes the change), then this lock, then values_m.  The "parent" member of the object is
    written without it.  A child process created with fork() can use it: it has a fork handler of the rank of the
    module's leaf locks (QoreLogger::init())
*/
QoreNeverDestroyed<QoreThreadLock> logger_chain_m_storage;
QoreThreadLock& logger_chain_m = logger_chain_m_storage.value;
QoreForkHandlerRegistration* logger_chain_fork_reg = nullptr;

//! The references taken while a message or an event is passed to the parent loggers
/** A message is passed to the parent loggers in a loop: each logger that it reaches stays referenced until the message
    has been passed on to the end of the chain, and the references are released in the reverse order, as a call made
    for each parent in turn would release them
*/
class QoreLoggerChainRefs {
public:
    QoreLoggerChainRefs(ExceptionSink* xsink) : xsink(xsink) {
    }

    ~QoreLoggerChainRefs() {
        for (auto i = refs.rbegin(), e = refs.rend(); i != e; ++i) {
            i->deref(xsink);
        }
    }

    QoreLoggerChainRefs(const QoreLoggerChainRefs&) = delete;
    QoreLoggerChainRefs& operator=(const QoreLoggerChainRefs&) = delete;

    //! Keeps the reference \a l until the end of the chain; released at once if it cannot be kept
    bool push(QoreLogger* l) {
        try {
            refs.push_back(l);
            return true;
        } catch (std::bad_alloc&) {
            l->deref(xsink);
            xsink->outOfMemory();
            return false;
        }
    }

    //! Keeps the reference \a h until the end of the chain; released at once if it cannot be kept
    bool push(QoreHashNode* h) {
        try {
            refs.push_back(h);
            return true;
        } catch (std::bad_alloc&) {
            h->deref(xsink);
            xsink->outOfMemory();
            return false;
        }
    }

private:
    //! a reference to a logger or to the throwable hash of a message
    struct Ref {
        Ref(QoreLogger* l) : l(l), h(nullptr) {
        }

        Ref(QoreHashNode* h) : l(nullptr), h(h) {
        }

        void deref(ExceptionSink* xsink) {
            if (l) {
                l->deref(xsink);
            } else {
                h->deref(xsink);
            }
        }

        QoreLogger* l;
        QoreHashNode* h;
    };

    ExceptionSink* xsink;
    std::vector<Ref> refs;
};
}

void QoreLogger::init(ExceptionSink* xsink) {
    assert(!logger_chain_fork_reg);
    logger_chain_fork_reg = qore_register_fork_handler(QFR_MODULE_LEAF, "logger_chain", qore_fork_prepare_thread_lock,
        qore_fork_parent_thread_lock, qore_fork_child_thread_lock, &logger_chain_m);
    if (!logger_chain_fork_reg) {
        xsink->outOfMemory();
    }
}

void QoreLogger::del() {
    qore_unregister_fork_handler(logger_chain_fork_reg);
    logger_chain_fork_reg = nullptr;
}

void QoreLogger::setParent(ExceptionSink* xsink, ReferenceHolder<QoreObject>& parent,
        ReferenceHolder<QoreLogger>& p) {
    // the parent is marked before the lock is taken (qore#7882); the parent that the member held and the parent logger
    // that the logger referenced are released after the lock (see setParentIntern())
    ValueHolder displaced(xsink);
    ReferenceHolder<QoreLogger> old_parent(xsink);
    QoreLoggerStoreMark sm(self);
    while (true) {
        if (sm.mark(*parent, xsink)) {
            return;
        }
        QoreAutoRWWriteLocker awl(lock);
        if (sm.registeredMeanwhile()) {
            continue;
        }
        setParentIntern(xsink, parent, p, displaced, old_parent);
        return;
    }
}

void QoreLogger::setLevel(ExceptionSink* xsink, ReferenceHolder<QoreObject>& level,
        ReferenceHolder<QoreLoggerLevel>& l) {
    // the level is marked before the lock is taken (qore#7882); the level that the member held is released after
    // the lock (see setLevelIntern())
    ValueHolder displaced(xsink);
    QoreLoggerStoreMark sm(self);
    while (true) {
        if (sm.mark(*level, xsink)) {
            return;
        }
        QoreAutoRWWriteLocker awl(lock);
        if (sm.registeredMeanwhile()) {
            continue;
        }
        setLevelIntern(xsink, level, l, displaced);
        return;
    }
}

//! Returns the logger name
QoreStringNode* QoreLogger::getName() const {
    return name ? name->stringRefSelf() : nullptr;
}

//! Returns the parent logger, if any
QoreValue QoreLogger::getParent(ExceptionSink* xsink) {
    return self->getReferencedMemberNoMethod("parent", QC_LOGGER, xsink);
}

//! Returns the logging level object
QoreValue QoreLogger::getLevel(ExceptionSink* xsink, bool effective) {
    if (!effective) {
        return self->getReferencedMemberNoMethod("currentLevel", QC_LOGGER, xsink);
    }

    ReferenceHolder<QoreLogger> lholder(xsink);
    QoreSafeRWReadLocker al(lock);
    QoreLogger* l = this;
    ValueHolder rv(xsink);
    while (true) {
        rv = l->self->getReferencedMemberNoMethod("currentLevel", QC_LOGGER, xsink);
        if (*xsink) {
            return QoreValue();
        }
        if (rv) {
            break;
        }

        l = l->parent;
        if (!l) {
            xsink->raiseException("LOGGER-ERROR", "Cannot get effective level");
            return QoreValue();
        }
        l->ref();
        al.handoffTo(l->lock);
        lholder = l;
    }
    return rv.release();
}

QoreLoggerLevel* QoreLogger::getLoggerLevel(ExceptionSink* xsink, bool effective) {
    if (!effective) {
        currentLevel->ref();
        return currentLevel;
    }

    ReferenceHolder<QoreLogger> lholder(xsink);
    QoreSafeRWReadLocker al(lock);
    QoreLogger* l = this;
    while (true) {
        if (l->currentLevel) {
            l->currentLevel->ref();
            return l->currentLevel;
        }
        // try to get the parent's level
        l = l->parent;
        if (!l) {
            xsink->raiseException("LOGGER-ERROR", "Cannot get effective level");
            break;
        }
        l->ref();
        al.handoffTo(l->lock);
        lholder = l;
    }
    return nullptr;
}

//! Decrement logger level
QoreValue QoreLogger::decLevel(ExceptionSink* xsink) {
    // the level that the member held, released after the lock (see setLevelIntern())
    ValueHolder displaced(xsink);
    QoreAutoRWWriteLocker awl(lock);

    if (!currentLevel) {
        return QoreValue();
    }

    bool found = true;
    ReferenceHolder<QoreObject> lvl(QoreLoggerLevel::getNextLowerLevel(xsink, currentLevel->getValue(), &found),
        xsink);
    if (*xsink) {
        return QoreValue();
    }
    if (lvl) {
        ReferenceHolder<QoreLoggerLevel> l(lvl->getReferencedPrivateData<QoreLoggerLevel>(CID_LOGGERLEVEL, xsink),
            xsink);
        if (*xsink) {
            return QoreValue();
        }
        setLevelIntern(xsink, lvl, l, displaced);
    }
    return self->getReferencedMemberNoMethod("currentLevel", QC_LOGGER, xsink);
}

//! Increment logger level
QoreValue QoreLogger::incLevel(ExceptionSink* xsink) {
    // the level that the member held, released after the lock (see setLevelIntern())
    ValueHolder displaced(xsink);
    QoreAutoRWWriteLocker awl(lock);

    if (!currentLevel) {
        return QoreValue();
    }

    bool found = true;
    ReferenceHolder<QoreObject> lvl(QoreLoggerLevel::getNextHigherLevel(xsink, currentLevel->getValue(), &found),
        xsink);
    if (*xsink) {
        return QoreValue();
    }
    if (lvl) {
        ReferenceHolder<QoreLoggerLevel> l(lvl->getReferencedPrivateData<QoreLoggerLevel>(CID_LOGGERLEVEL, xsink),
            xsink);
        if (*xsink) {
            return QoreValue();
        }
        setLevelIntern(xsink, lvl, l, displaced);
    }
    return self->getReferencedMemberNoMethod("currentLevel", QC_LOGGER, xsink);
}

//! Sets the additivity flag; when additivity is active, events are passed to parent loggers.
void QoreLogger::setAdditivity(bool enable) {
    QoreAutoRWWriteLocker awl(lock);
    additivity = enable;
}

//! Returns the additivity flag.
bool QoreLogger::getAdditivity() const {
    QoreAutoRWReadLocker al(lock);
    return additivity;
}

//! Forwards the given logging event to all linked appenders
void QoreLogger::callAppenders(ExceptionSink* xsink, const QoreObject* event, QoreLoggerEvent* e) {
    std::vector<AppenderCallInfo> calls;
    {
        QoreAutoRWReadLocker arl(lock);
        calls.reserve(appenders.size());
        for (auto& i : appenders) {
            calls.emplace_back(i);
        }
    }

    for (auto& i : calls) {
        if (i.a) {
            // make direct optimized call
            i.a->post(xsink, event, e);
        } else {
            // make compat / Qore call
            ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
            args->push(event->objectRefSelf(), xsink);
            i.app->evalMethod("post", *args, xsink).discard(xsink);
        }
        if (*xsink) {
            break;
        }
    }

    for (auto& i : calls) {
        i.deref(xsink);
    }
}

//! Adds an appender to the appender list
void QoreLogger::addAppender(ExceptionSink* xsink, const QoreObject* appender,
        ReferenceHolder<QoreLoggerAppender>& a) {
    // make optimized call if possible
    const QoreMethod* m = qore_logger_find_method(*appender->getClass(), "post");
    bool use_appender = m && m->isBuiltin();

    // the list that the member held, released after the lock (see setAppenderMember())
    ValueHolder displaced(xsink);
    QoreLoggerStoreMark sm(self);
    while (true) {
        // the new appender list is marked before the lock is taken, once the change is known to be made: the
        // appender, and the appenders that the list holds now (qore#7882)
        {
            QoreAutoRWReadLocker arl(lock);
            for (auto& i : appenders) {
                if (i.app == appender) {
                    xsink->raiseException("LOGGER-ERROR", "Appender already exists in list");
                    return;
                }
            }
        }
        if (sm.mark(QoreValue(const_cast<QoreObject*>(appender)), xsink) || markAppenders(sm, xsink)) {
            return;
        }
        QoreAutoRWWriteLocker awl(lock);
        if (sm.registeredMeanwhile()) {
            continue;
        }
        for (auto& i : appenders) {
            if (i.app == appender) {
                xsink->raiseException("LOGGER-ERROR", "Appender already exists in list");
                return;
            }
        }
        // the capacity of the list is made before the member is written, so that adding the appender to it cannot
        // fail once the member has it (amortized: doubled when full); a larger list is made beside the current one,
        // which the visitor of the registration walks can read meanwhile, and swapped in below (qore#8061)
        app_vec_t grown;
        bool grow = appenders.size() == appenders->capacity();
        if (grow) {
            grown.reserve(appenders->empty() ? 4 : appenders.size() * 2);
            grown.assign(appenders.begin(), appenders.end());
        }
        // the reference to the appender object is held by the appenders internal member: the member is written
        // first, so that a write that is refused (the object is shared or registered, or was deleted) leaves the
        // appender list as it was, with no appender that no reference keeps (qore#7882, qore#7950)
        if (setAppenderMember(xsink, displaced, nullptr, appender)) {
            return;
        }
        appenders.update(values_m, [&](app_vec_t& v) noexcept {
            if (grow) {
                v.swap(grown);
            }
            assert(v.size() < v.capacity());
            v.push_back(AppenderInfo(const_cast<QoreObject*>(appender), use_appender ? a.release() : nullptr));
        });
        return;
    }
}

int QoreLogger::markAppenders(QoreLoggerStoreMark& sm, ExceptionSink* xsink) {
    ValueHolder cur(self->getReferencedMemberNoMethod("appenders", QC_LOGGER, xsink), xsink);
    if (*xsink) {
        return -1;
    }
    return sm.markElements(cur->getType() == NT_LIST ? cur->get<const QoreListNode>() : nullptr, xsink);
}

int QoreLogger::setAppenderMember(ExceptionSink* xsink, ValueHolder& displaced, const QoreObject* skip,
        const QoreObject* add) {
    ReferenceHolder<QoreListNode> l(new QoreListNode(QC_LOGGERAPPENDER->getTypeInfo()), xsink);
    for (auto& i : appenders) {
        if (i.app != skip && l->push(i.app->objectRefSelf(), xsink)) {
            // the list could not be made (ex: no memory): the member is not written
            return -1;
        }
    }
    if (add && l->push(add->objectRefSelf(), xsink)) {
        return -1;
    }
    // the list that the member holds is kept, so that the write releases nothing that runs code (the destructor of an
    // appender): the write then fails only if it is refused, and changes nothing then (qore#7950)
    displaced = self->getReferencedMemberNoMethod("appenders", QC_LOGGER, xsink);
    if (*xsink) {
        return -1;
    }
    return self->setMemberValue("appenders", QC_LOGGER, l.release(), xsink);
}

//! Removes the appender from the list
void QoreLogger::removeAppender(ExceptionSink* xsink, const QoreObject* appender) {
    // the appender is released after the lock, so that its destructor, if it runs, does not run with the lock held
    ReferenceHolder<QoreObject> removed(xsink);
    // the list that the member held, released after the lock (see setAppenderMember())
    ValueHolder displaced(xsink);
    QoreLoggerStoreMark sm(self);
    while (true) {
        // the appenders that the new list holds are marked before the lock is taken (qore#7882)
        if (markAppenders(sm, xsink)) {
            return;
        }
        QoreAutoRWWriteLocker awl(lock);
        if (sm.registeredMeanwhile()) {
            continue;
        }
        for (app_vec_t::const_iterator i = appenders.begin(), e = appenders.end(); i != e; ++i) {
            if ((*i).app == appender) {
                // the member is written first: a write that is refused leaves the list as it was, and the appender
                // stays (qore#7882, qore#7950)
                ReferenceHolder<QoreObject> app((*i).app->objectRefSelf(), xsink);
                if (setAppenderMember(xsink, displaced, appender)) {
                    break;
                }
                removed = app.release();
                // the entry leaves the list with the lock of the visitor's fields held, and its references are
                // released after it (qore#8061)
                AppenderInfo ai = *i;
                appenders.update(values_m, [i](app_vec_t& v) noexcept {
                    v.erase(i);
                });
                ai.deref(xsink, owns_apps);
                break;
            }
        }
        return;
    }
}

//! Clears the appender list by removing all appenders
void QoreLogger::removeAllAppenders(ExceptionSink* xsink) {
    // the appenders are released after the lock, so that their destructors, if they run, do not run with the lock
    // held
    ValueHolder removed(xsink);
    {
        QoreAutoRWWriteLocker awl(lock);
        ValueHolder old(self->getReferencedMemberNoMethod("appenders", QC_LOGGER, xsink), xsink);
        if (*xsink) {
            return;
        }
        // the member is written first: the appenders stay if the write is refused (qore#7882, qore#7950)
        if (self->setMemberValue("appenders", QC_LOGGER, new QoreListNode(QC_LOGGERAPPENDER->getTypeInfo()),
                xsink)) {
            return;
        }
        removed = old.release();
        // the list is emptied with the lock of the visitor's fields held, and the references of its entries are
        // released after it (qore#8061)
        app_vec_t old_apps = appenders.exchange(values_m, app_vec_t());
        for (auto& i : old_apps) {
            i.deref(xsink, owns_apps);
        }
    }
}

void QoreLogger::destructor(ExceptionSink* xsink) {
    QoreAutoRWWriteLocker awl(lock);
    if (!owns_apps) {
        for (auto& i : appenders) {
            i.app->ref();
        }
        owns_apps = true;
    }
}

//! Returns the appender list
QoreListNode* QoreLogger::getAppenders(ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(QC_LOGGERAPPENDER->getTypeInfo()), xsink);
    // a read: other readers, and the visitor of the registration walks (qore#7882), are not kept waiting
    QoreAutoRWReadLocker arl(lock);
    for (auto& i : appenders) {
        // a list that cannot be made (ex: no memory) gives no result (qore#7950)
        if (rv->push(i.app->objectRefSelf(), xsink)) {
            return nullptr;
        }
    }
    return rv.release();
}

//! Logs a message using the provided logging level
void QoreLogger::log(ExceptionSink* xsink, const QoreLoggerLevel* level, const QoreStringNode* message,
        const QoreListNode* args, size_t offset) {
    // the Programs of the call site decide which appenders' code sees the location (qore#9255)
    QoreCallStackFramePids loc_pids;
    ReferenceHolder<QoreHashNode> loc(qore_get_parent_caller_location_pids(0, loc_pids), xsink);
    logIntern(xsink, level, message, args, offset, *loc, &loc_pids, true);
}

//! Logs an already prepared logging event object.
/** The event is passed to the parent loggers in a loop (see QoreLoggerChainRefs), not by a call for each parent, so
    that a long chain of parents does not use the thread's stack
*/
void QoreLogger::logEvent(ExceptionSink* xsink, const QoreObject* event, QoreLoggerEvent* e) {
    QoreLoggerChainRefs refs(xsink);
    QoreLogger* l = this;
    while (true) {
        if (l->isEnabledFor(xsink, e->getLoggerLevel())) {
            l->callAppenders(xsink, event, e);
        }
        if (*xsink) {
            return;
        }

        // the flag is read under the lock, as setAdditivity() writes it
        QoreLogger* p = nullptr;
        bool additive;
        {
            QoreAutoRWReadLocker al(l->lock);
            additive = l->additivity;
            if (additive && l->parent) {
                p = l->parent;
                p->ref();
            }
        }
        if (!additive) {
            return;
        }
        // Forward the event upstream if additivity is turned on
        if (p) {
            if (!refs.push(p)) {
                return;
            }
            l = p;
            continue;
        }
        ValueHolder pv(l->self->getReferencedMemberNoMethod("parent", QC_LOGGER, xsink), xsink);
        if (!pv) {
            return;
        }
        ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
        args->push(event->objectRefSelf(), xsink);
        pv->get<QoreObject>()->evalMethod("logEvent", *args, xsink).discard(xsink);
        return;
    }
}

//! Checks whether this Logger is enabled for a given Level passed as parameter.
bool QoreLogger::isEnabledFor(ExceptionSink* xsink, const QoreLoggerLevel* level) {
    if (!level) {
        return false;
    }
    ReferenceHolder<QoreLoggerLevel> thislevel(getLoggerLevel(xsink), xsink);
    if (!thislevel || *xsink) {
        return false;
    }
    return level->isGreaterOrEqual(*thislevel);
}

//! Returns the call location where the log function was called from
QoreHashNode* QoreLogger::getLocation(ExceptionSink* xsink) {
    // as get_parent_caller_location() gives it to the calling code (qore#9255)
    QoreCallStackFramePids pids;
    ReferenceHolder<QoreHashNode> loc(qore_get_parent_caller_location_pids(0, pids), xsink);
    return qore_get_location_for_caller(*loc, pids, xsink);
}

// private methods
void QoreLogger::setParentIntern(ExceptionSink* xsink, QoreObject* parent) {
    ReferenceHolder<QoreObject> holder(parent, xsink);
    ReferenceHolder<QoreLogger> p(xsink);
    // scan for circular reference
    if (parent) {
        p = parent->getReferencedPrivateData<QoreLogger>(CID_LOGGER, xsink);
        if (*xsink) {
            return;
        }
    }
    // the parent that the member held, and the parent logger that the logger referenced, released after the change
    ValueHolder displaced(xsink);
    ReferenceHolder<QoreLogger> old_parent(xsink);
    setParentIntern(xsink, holder, p, displaced, old_parent);
}

bool QoreLogger::chainHolds(const QoreLogger* l) const {
    // every logger of the chain is referenced by the logger before it, whose parent pointer cannot change meanwhile
    for (; l; l = l->parent) {
        if (l == this) {
            return true;
        }
    }
    return false;
}

void QoreLogger::setParentIntern(ExceptionSink* xsink, ReferenceHolder<QoreObject>& holder,
        ReferenceHolder<QoreLogger>& p, ValueHolder& displaced, ReferenceHolder<QoreLogger>& old_parent) {
    // the new parent makes a cycle if this logger is in its chain: the new parent itself or one of its parents
    bool cycle;
    {
        AutoLocker al(logger_chain_m);
        cycle = chainHolds(*p);
    }
    if (cycle) {
        xsink->raiseException("LOGGER-ERROR", "Circular logger chain");
        return;
    }
    // the member is written first, without the chain's lock (the write can wait for other threads): a write that is
    // refused (a shared logger changed by restricted code) leaves the logger as it was (qore#7950); the parent that it
    // holds is kept, so that the write releases nothing that runs code (the destructor of the parent), and released by
    // the caller after the lock
    displaced = self->getReferencedInternalMemberValue("parent", QC_LOGGER, xsink);
    if (*xsink || self->setInternalMemberValue("parent", QC_LOGGER, holder.release(), xsink)) {
        return;
    }
    // the chain is checked again with the pointer: another change made meanwhile can have put this logger in the chain
    // of the new parent; the walk reads only the pointers, so a member that is written before its pointer changes
    // does not matter to it.  The pointer is changed with the lock of the visitor's fields held, and the parent
    // logger that it pointed to is released by the caller after the locks (qore#8061)
    {
        AutoLocker al(logger_chain_m);
        cycle = chainHolds(*p);
        if (!cycle) {
            old_parent = parent.exchange(values_m, p.release());
        }
    }
    if (cycle) {
        // the member gets the parent that it held back; the new parent that it holds now is released by the caller
        ValueHolder written(self->getReferencedInternalMemberValue("parent", QC_LOGGER, xsink), xsink);
        if (!*xsink && !self->setInternalMemberValue("parent", QC_LOGGER, displaced.release(), xsink)) {
            displaced = written.release();
            xsink->raiseException("LOGGER-ERROR", "Circular logger chain");
        }
    }
}

QoreLogger* QoreLogger::takeParentAtRelease() {
    AutoLocker al(logger_chain_m);
    return parent.exchange(values_m, nullptr);
}

void QoreLogger::setLevelIntern(ExceptionSink* xsink, QoreObject* level) {
    ReferenceHolder<QoreObject> holder(level, xsink);
    ReferenceHolder<QoreLoggerLevel> l(xsink);
    if (level) {
        l = level->getReferencedPrivateData<QoreLoggerLevel>(CID_LOGGERLEVEL, xsink);
        if (*xsink) {
            return;
        }
    }
    // the level that the member held, released when the change is made
    ValueHolder displaced(xsink);
    setLevelIntern(xsink, holder, l, displaced);
}

void QoreLogger::setLevelIntern(ExceptionSink* xsink, ReferenceHolder<QoreObject>& level,
        ReferenceHolder<QoreLoggerLevel>& l, ValueHolder& displaced) {
    // the member is written first: a write that is refused (a shared logger changed by restricted code) leaves the
    // logger as it was (qore#7950); the level that it holds is kept, so that the write releases nothing that runs
    // code, and released by the caller after the lock
    displaced = self->getReferencedInternalMemberValue("currentLevel", QC_LOGGER, xsink);
    if (*xsink || self->setInternalMemberValue("currentLevel", QC_LOGGER, level.release(), xsink)) {
        return;
    }
    if (currentLevel) {
        currentLevel->deref(xsink);
    }
    currentLevel = l.release();
}

QoreObject* QoreLogger::newEventObject(QoreLoggerEvent* ev, ExceptionSink* xsink) {
    ReferenceHolder<QoreObject> event(new QoreObject(QC_LOGGEREVENT, getProgram(), ev), xsink);
    // the event references its logger with its logger internal member, as one made with the LoggerEvent constructor;
    // its private data only keeps a pointer to the logger object
    if (event->setMemberValue("logger", QC_LOGGEREVENT, self->objectRefSelf(), xsink) || ev->bind(*event, xsink)) {
        return nullptr;
    }
    return event.release();
}

void QoreLogger::logIntern(ExceptionSink* xsink, const QoreLoggerLevel* level, const QoreStringNode* message,
        const QoreListNode* args, size_t offset, const QoreHashNode* location,
        const QoreCallStackFramePids* location_pids, bool check_throwable) {
    SimpleRefHolder<DateTimeNode> ts(DateTimeNode::makeNow());
    logIntern(xsink, level, message, args, offset, location, location_pids, check_throwable, *ts);
}

void QoreLogger::logIntern(ExceptionSink* xsink, const QoreLoggerLevel* level, const QoreStringNode* message,
        const QoreListNode* args, size_t offset, const QoreHashNode* location,
        const QoreCallStackFramePids* location_pids, bool check_throwable, const DateTimeNode* timestamp) {
    printd(5, "QoreLogger::logIntern() level: %p msg: '%s' args: %p loc: %p c: %d t: %p", level, message->c_str(),
        args, location, check_throwable, timestamp);
    logChain(xsink, level, message, args, offset, location, location_pids, check_throwable, timestamp);
}

void QoreLogger::logChain(ExceptionSink* xsink, const QoreLoggerLevel* level, const QoreStringNode* message,
        const QoreListNode* args, size_t offset, const QoreHashNode* location,
        const QoreCallStackFramePids* location_pids, bool check_throwable, const DateTimeNode* timestamp) {
    QoreLoggerChainRefs refs(xsink);
    // the throwable of the message, which the first logger that logs it decides
    bool throwable_known = false;
    const QoreHashNode* throwable = nullptr;
    QoreLogger* l = this;
    while (true) {
        if (l->isEnabledFor(xsink, level)) {
            // the first logger that logs the message decides the throwable, which its parents use
            if (!throwable_known) {
                throwable_known = true;
                if (check_throwable && args && (args->size() - offset)) {
                    // is the last argument hash<ExceptionInfo>?
                    const QoreValue a = args->retrieveEntry(args->size() - 1);
                    if (a.getType() == NT_HASH && a.getFullTypeInfo() == hashdeclExceptionInfo->getTypeInfo()) {
                        QoreHashNode* h = a.get<const QoreHashNode>()->hashRefSelf();
                        if (!refs.push(h)) {
                            return;
                        }
                        throwable = h;
                    }
                }
            }
            ReferenceHolder<QoreLoggerEvent> ev(new QoreLoggerEvent(l->self, *l->name, nullptr, level, message, args,
                offset, location, location_pids, q_gettid(), timestamp, throwable), xsink);
            ev->ref();
            ReferenceHolder<QoreObject> event(l->newEventObject(*ev, xsink), xsink);
            if (*xsink) {
                return;
            }
            l->callAppenders(xsink, *event, *ev);
            if (*xsink) {
                return;
            }
        }
        QoreLogger* p = nullptr;
        {
            QoreAutoRWReadLocker al(l->lock);
            if (l->parent && l->additivity) {
                p = l->parent;
                p->ref();
            }
        }
        // Forward the event upstream if additivity is turned on
        if (!p || !refs.push(p)) {
            return;
        }
        l = p;
    }
}

QoreListNode* QoreLogger::getValuesForCheck() {
    // the appenders, the parent and the level are the internal members too, which the check also walks; the values
    // are given here as the private data holds them, and a deleted appender or parent, whose private data the logger
    // keeps using although the walk cannot read it, refuses the logger (qore#7848)
    try {
#ifdef DEBUG
        if (dbg_values_busy.busy()) {
            return nullptr;
        }
#endif
        ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), nullptr);
        // the lock of the fields that are read, which no thread holds for long: the setters' lock, which can be held
        // while Qore code runs, is not taken, so that the values are read whatever that code does (qore#8061)
        AutoLocker al(values_m);
        for (const AppenderInfo& ai : appenders) {
            // an appender object that was deleted is not checked by the walk, but its private data, which the logger
            // keeps using, still runs its filters and layout: refused (fails closed)
            if (!ai.app->isValid()) {
                return nullptr;
            }
            rv->push(ai.app->objectRefSelf(), nullptr);
        }
        if (parent) {
            // likewise a parent logger whose object was deleted, which the logger keeps forwarding to
            if (!parent->self || !parent->self->isValid()) {
                return nullptr;
            }
            rv->push(parent->self->objectRefSelf(), nullptr);
        }
        return rv.release();
    } catch (std::bad_alloc&) {
        return nullptr;
    }
}

QoreListNode* qore_logger_check_values(AbstractPrivateData* pd) {
    return static_cast<QoreLogger*>(pd)->getValuesForCheck();
}
