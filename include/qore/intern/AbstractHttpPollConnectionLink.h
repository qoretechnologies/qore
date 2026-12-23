/* -*- indent-tabs-mode: nil -*- */
/*
    AbstractHttpPollConnectionLink.h

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_INTERN_ABSTRACTHTTPPOLLCONNECTIONLINK_H
#define _QORE_INTERN_ABSTRACTHTTPPOLLCONNECTIONLINK_H

#include <qore/AbstractHttpPollConnection.h>
#include <qore/QoreReferenceCounter.h>
#include <qore/QoreThreadLock.h>

#include <vector>

//! A weak, checked back-link from a poll operation to the connection that it works for (qore#9092)
/** A poll operation is used by the I/O thread of an async I/O controller after the last reference of its connection
    has been released, and a connection that the operation holds a reference of would be kept alive by the operation
    that it holds in turn (a reference cycle).  So the operation holds this link, which the connection clears when it is
    destroyed (~AbstractHttpPollConnectionPriv()); the operation takes a reference of the connection from it under its
    lock, for each use, and the reference is released when the use ends.

    The link is reference counted: the connection holds one reference, each operation that works for it another.

    @since %Qore 3.0
*/
class AbstractHttpPollConnectionLink {
public:
    //! Creates the link of \a conn
    DLLLOCAL explicit AbstractHttpPollConnectionLink(AbstractHttpPollConnectionPriv* conn) : conn(conn) {
    }

    //! Returns the connection with a reference of its own that the caller must release, or @c nullptr
    /** The connection is not returned if it was disarmed, destroyed, or its last reference is gone (it is being
        destroyed then).  The reference must be released without holding any lock that the destructor of a connection
        takes.
    */
    DLLLOCAL AbstractHttpPollConnectionPriv* getRef();

    //! Like getRef(), and disarms the link: the connection is not returned again
    DLLLOCAL AbstractHttpPollConnectionPriv* takeRef();

    //! Disarms the link: the connection is not returned again
    DLLLOCAL void disarm() {
        AutoLocker al(lock);
        conn = nullptr;
    }

    //! Records the object of a notifier that waits for the connection to be ready, for the registration checks (qore#9868)
    /** The connection holds the reference; it calls clearReadyNotifiers() before it releases it

        @throw std::bad_alloc nothing is recorded
    */
    DLLLOCAL void addReadyNotifier(QoreObject* notifier_obj) {
        AutoLocker al(lock);
        ready_notifiers.push_back(notifier_obj);
    }

    //! Called when the connection gives its notifiers up, before it releases them
    DLLLOCAL void clearReadyNotifiers() {
        AutoLocker al(lock);
        ready_notifiers.clear();
    }

    //! Adds a new reference to the object of each waiting notifier to \a values
    DLLLOCAL void getValuesForCheck(QoreListNode& values);

    DLLLOCAL void ref() {
        refs.ROreference();
    }

    DLLLOCAL void deref() {
        if (refs.ROdereference()) {
            delete this;
        }
    }

private:
    DLLLOCAL ~AbstractHttpPollConnectionLink() = default;

    //! Protects \a conn and \a ready_notifiers; a leaf lock: nothing else is locked while it is held, and the connection's own lock is not
    QoreThreadLock lock;
    //! The connection, or @c nullptr once it is disarmed or destroyed
    AbstractHttpPollConnectionPriv* conn;
    //! The objects of AbstractHttpPollConnectionPriv::ready_notifiers, which the connection references
    std::vector<QoreObject*> ready_notifiers;
    QoreReferenceCounter refs;
};

//! Whether a connection may be closed for being idle, for the link of the connection (qore#9092)
/** The connection is used through a reference taken from the link, as AbstractHttpPollConnectionPriv::idleCloseAllowed()
    does for a back-pointer; returns true if there is no connection.
*/
DLLLOCAL inline bool qore_http_poll_idle_close_allowed(AbstractHttpPollConnectionLink* link,
        AbstractHttpPollConnectionPriv::active_stream_count_t active_streams, const void* op, ExceptionSink* xsink) {
    AbstractHttpPollConnectionPriv* c = link ? link->getRef() : nullptr;
    if (!c) {
        return true;
    }
    bool rv = c->tryBeginIdleClose(active_streams, op);
    c->deref(xsink);
    return rv;
}

//! Gives the values that a connection holds to the registration checks (qore#9868)
/** They are the objects of the notifiers that wait for it to be ready.  A connection of a derived C++ class, whose values
    are not known here, is refused; the objects of the %Qore connection classes hold their values in members.
*/
DLLLOCAL QoreListNode* qore_http_poll_connection_check_values(AbstractPrivateData* pd);

#endif
