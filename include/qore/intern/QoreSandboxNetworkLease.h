/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreSandboxNetworkLease.h

    Network fixture leases of a sandbox manager (qore#8854)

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

#ifndef _QORE_INTERN_QORESANDBOXNETWORKLEASE_H
#define _QORE_INTERN_QORESANDBOXNETWORKLEASE_H

#include <qore/Qore.h>
#include <qore/QoreSandboxManager.h>

#include "qore/intern/QoreForkHandlers.h"

#include <atomic>
#include <cstdint>
#include <memory>

#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

DLLLOCAL extern qore_classid_t CID_SANDBOXNETWORKLEASE;
DLLLOCAL extern QoreClass* QC_SANDBOXNETWORKLEASE;
DLLLOCAL QoreClass* initSandboxNetworkLeaseClass(QoreNamespace& ns);

//! Returns the time that the deadlines of network fixture leases are measured in: steady microseconds (qore#8854)
/** In a debug build of the library, dbg_sandbox_network_lease_clock_advance() moves it forward, so that a test can
    reach a deadline without waiting for it
*/
DLLLOCAL int64_t qore_sandbox_network_lease_now_us();

#ifdef DEBUG
//! Moves the clock of the lease deadlines forward by \a us microseconds; returns the total offset (debug builds;
//! dbg_sandbox_network_lease_clock_advance())
DLLLOCAL int64_t qore_dbg_sandbox_network_lease_clock_advance(int64_t us);
#endif

//! The state of a network fixture lease, shared by its grant in a manager, the copies of that manager and the lease
//! object (qore#8854)
/** Everything but the revocation flag is set when the lease is granted and never changed.  A check honors the grant
    only while the lease is active (see isActive()), so that a revocation, which sets the flag, applies at once to every
    manager that holds the grant, also to the copies of the manager made while the lease was active.
*/
struct QoreNetworkLeaseState {
    //! the address of the fixture as qore_net_security_private::leaseAddr() gives it (an IPv4-mapped IPv6 address is
    //! the IPv4 address); its port is 0
    struct sockaddr_storage addr = {};
    //! the port of the fixture
    int port = 0;
    //! the protocol of the fixture: QSEC_NET_TCP or QSEC_NET_UDP
    int proto = 0;
    //! the deadline in qore_sandbox_network_lease_now_us() time
    int64_t deadline_us = 0;
    //! the process that granted the lease: a forked child does not honor it
    QoreProcessIdentity process;
    //! the manager that granted the lease, only compared, never dereferenced: its revocations and reset() end the
    //! lease, those of a copy that shares it do not; the lease object holds a reference to the manager, so the manager
    //! of an active lease is never destroyed, and its address is never that of another manager
    const QoreNetworkSecurityManager* owner = nullptr;
    //! set once when the lease is revoked; never cleared
    mutable std::atomic<bool> revoked{false};

    //! Returns true if the lease is neither revoked nor expired, and was granted in this process
    DLLLOCAL bool isActive() const {
        return !revoked.load(std::memory_order_acquire) && process == QoreProcessIdentity::current()
            && qore_sandbox_network_lease_now_us() < deadline_us;
    }

    //! Returns true if the lease is active and allows a connection to the address (as leaseAddr() gives it) and port
    //! with the protocol
    DLLLOCAL bool allows(const struct sockaddr* addr, int port, int proto) const;

    //! Revokes the lease; returns true if this call revoked it
    DLLLOCAL bool revoke() const {
        return !revoked.exchange(true, std::memory_order_acq_rel);
    }
};

//! The private data of a SandboxNetworkLease object (qore#8854)
/** Holds a reference to the manager that granted the lease, so that a revocation can also remove the grant from its
    rules; the manager holds only the shared state of the lease, never this object, so there is no reference cycle.
    The lease is revoked when the object is destroyed.
*/
class QoreSandboxNetworkLease : public AbstractPrivateData {
public:
    //! creates the lease object for a lease granted on \a sm, which must be referenced for this object
    DLLLOCAL QoreSandboxNetworkLease(QoreSandboxManager* sm, std::shared_ptr<const QoreNetworkLeaseState> state)
            : sm(sm), state(std::move(state)) {
    }

    //! Revokes the lease and removes its grant from the rules of the manager that granted it
    /** Idempotent, from any thread; the grant is inert once revoked, so its removal, which copies the rules, is only a
        cleanup: if it cannot be allocated, the grant stays in the rules, revoked

        @return true if this call revoked the lease
    */
    DLLLOCAL bool revoke();

    //! Returns true if the lease is neither revoked nor expired
    DLLLOCAL bool isActive() const {
        return state->isActive();
    }

    //! Returns the manager that granted the lease
    DLLLOCAL QoreSandboxManager* getManager() const {
        return sm;
    }

    //! Revokes the lease and releases the manager when the last reference is released
    DLLLOCAL virtual void deref(ExceptionSink* xsink) override;

    //! Revokes the lease and releases the manager when the last reference is released
    DLLLOCAL virtual void deref() override;

protected:
    DLLLOCAL virtual ~QoreSandboxNetworkLease();

private:
    //! the manager that granted the lease (referenced)
    QoreSandboxManager* sm;
    //! the state of the lease
    std::shared_ptr<const QoreNetworkLeaseState> state;
};

//! Grants a network fixture lease on a manager for Qore code (SandboxManager::leaseNetworkFixture())
/** @param receiver the SandboxManager object whose method is called: the lease object is created for the code that
    calls the method (qore#9565)
    @param sm the manager
    @param fixture the fixture: \c address, \c port and \c proto must all be given (see SandboxNetworkFixture)
    @param timeout_ms the lifetime of the lease in milliseconds; must be positive

    @return the SandboxNetworkLease object, or nullptr if an exception was raised
*/
DLLLOCAL QoreObject* qore_sandbox_grant_network_lease(const QoreObject* receiver, QoreSandboxManager* sm,
        const QoreHashNode* fixture, int64 timeout_ms, ExceptionSink* xsink);

//! Raises an exception and returns -1 if the calling code may not create or use a network fixture lease (qore#8854)
/** Sandboxed code, and code whose functional domains are restricted, can never create, inspect or use a lease, not
    even of a manager that its own Program created
*/
DLLLOCAL int qore_sandbox_network_lease_check_caller(const char* what, ExceptionSink* xsink);

#endif // _QORE_INTERN_QORESANDBOXNETWORKLEASE_H
