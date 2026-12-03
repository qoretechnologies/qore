/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    HttpClientConnectionManagerTestHooks.h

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

#ifndef _QORE_INTERN_HTTPCLIENTCONNECTIONMANAGERTESTHOOKS_H
#define _QORE_INTERN_HTTPCLIENTCONNECTIONMANAGERTESTHOOKS_H

#include <atomic>

class HttpClientConnectionBase;
class HttpClientConnectionManagerBase;

#ifdef DEBUG
//! Called by HttpClientConnectionManagerBase with each connection that it has just created, before it adds the
//! connection to its pool and reserves the connection's first stream (debug builds only)
/** Lets a unit test order an event of the new connection, such as the failure of a non-blocking connect, before
    the reservation, deterministically.
*/
DLLLOCAL extern std::atomic<void (*)(HttpClientConnectionBase* conn)> qore_http_manager_new_connection_hook;

//! Called by a connection acquisition of HttpClientConnectionManagerBase whose scan of the pool found no connection,
//! before it takes the creation of the connection's key and scans the pool again (debug builds only)
/** Lets a unit test add a connection to the pool that the second scan finds (qore#8278).
*/
DLLLOCAL extern std::atomic<void (*)(HttpClientConnectionManagerBase* mgr)> qore_http_manager_pool_miss_hook;

//! Called by a synchronous connection acquisition of HttpClientConnectionManagerBase that took a connection from its
//! pool that has not been ready yet, before it waits for the connection, with no lock held (debug builds only)
/** Lets a unit test make the connection ready, fail or close while the acquisition waits for it (qore#8278).

    @param conn the connection, with a stream reserved and a reference for the caller
    @param recheck false for the first scan of the pool, true for the scan made after the creation of the
    connection's key was taken
*/
DLLLOCAL extern std::atomic<void (*)(HttpClientConnectionBase* conn, bool recheck)>
    qore_http_manager_pool_hit_wait_hook;

//! Called by a connection acquisition of HttpClientConnectionManagerBase that found that another thread is creating
//! the connection for its origin, once before it waits for the creation to end, with the manager's create_lock_ held
//! (debug builds only)
/** Lets a unit test observe the wait bound and cancel the acquisition while it waits (qore#8307, qore#8335); the hook
    must not take the manager's locks.

    @param mgr the connection manager
    @param wait_ms the wait bound in milliseconds (negative = no limit, 0 = immediate takeover)
*/
DLLLOCAL extern std::atomic<void (*)(HttpClientConnectionManagerBase* mgr, int64_t wait_ms)>
    qore_http_manager_create_wait_hook;

//! Optional debug override for ConnectWaitGraceMs in the create_cond_ waiter (debug builds only; qore#8335)
/** Negative (default) uses ConnectWaitGraceMs; >= 0 replaces ConnectWaitGraceMs for positive connect_timeout_ms so
    unit tests can exercise positive-timeout takeover without waiting 30 seconds.
*/
DLLLOCAL extern std::atomic<int> qore_http_manager_create_wait_grace_ms;
#endif

#endif
