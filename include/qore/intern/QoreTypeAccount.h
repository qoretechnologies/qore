/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreTypeAccount.h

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

#ifndef _QORE_INTERN_QORETYPEACCOUNT_H
#define _QORE_INTERN_QORETYPEACCOUNT_H

#include <atomic>
#include <cassert>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class QoreProgram;
class QoreSandboxManager;

//! What the code of one tenant, sandbox or Program has made that stays in the process, with its limits
/** Shared by all sandboxes with the same isolation domain, so that the number of Programs of a tenant does not multiply
    its limits; a sandbox without a domain has an account of its own, and so has a Program.  Programs that untrusted
    code makes, or that other code makes on its behalf, count in the account of that code (see
    qore_program_private::creator_type_accounts).

    Every holder has a reference.  An account of a domain that keep() was called for stays until the library cleanup, as
    what it counts does: a Program that is deleted and made again does not get new limits.  An account that counted
    nothing goes with its last holder.  Accounts never refer to each other.
*/
class QoreTypeAccount : public std::enable_shared_from_this<QoreTypeAccount> {
public:
    //! A number that is counted, with its limit
    struct Counter {
        std::atomic<int64_t> used{0};
        //! the limit, or -1 for none
        std::atomic<int64_t> max{-1};

        //! Adds \a n, which must not be negative, if the limit allows it; returns true if it was added
        DLLLOCAL bool add(int64_t n) {
            assert(n >= 0);
            int64_t u = used.load(std::memory_order_relaxed);
            do {
                int64_t m = max.load(std::memory_order_relaxed);
                // no overflow: both are at least 0 here
                if (m >= 0 && (u > m || n > m - u)) {
                    return false;
                }
            } while (!used.compare_exchange_weak(u, u + n, std::memory_order_relaxed));
            return true;
        }

        //! Takes back what add() added; takes no lock, so that it can be called in any thread and during the cleanup
        DLLLOCAL void remove(int64_t n) {
            used.fetch_sub(n, std::memory_order_relaxed);
        }
    };

    //! the types made for values, which are never freed
    Counter value_types;
    //! the types made for names in data, which are never freed
    Counter data_types;

    //! the isolation domain, or empty
    const std::string domain;

    DLLLOCAL explicit QoreTypeAccount(std::string domain = std::string()) : domain(std::move(domain)) {
    }

    DLLLOCAL QoreTypeAccount(const QoreTypeAccount&) = delete;
    DLLLOCAL QoreTypeAccount& operator=(const QoreTypeAccount&) = delete;

    //! Keeps the account of a domain until the library cleanup: it has counted something that stays, or has a limit set
    /** Takes no lock and allocates nothing; does nothing for an account without a domain, which no later sandbox or
        Program can get, and once the library cleanup has begun
    */
    DLLLOCAL void keep();

    //! Returns the account of the isolation domain, which is made if there is none; can throw std::bad_alloc
    DLLLOCAL static std::shared_ptr<QoreTypeAccount> getForDomain(const std::string& domain);

    //! Releases the accounts that keep() keeps; called by the library cleanup when no Qore code runs any more
    DLLLOCAL static void releaseKept();

private:
    //! set by the thread that sets \c self
    std::atomic<bool> kept{false};
    //! the reference that keeps the account; written once, and released by releaseKept()
    std::shared_ptr<QoreTypeAccount> self;
};

typedef std::vector<std::shared_ptr<QoreTypeAccount>> qore_type_accounts_t;

//! Adds the accounts of the sandbox \a sm to \a accounts, each one once: for a composition, those of its members
/** Takes the lock of the domain of each manager and the lock of the table of the domains, both only for short reads
    and with no other lock taken under them; can throw std::bad_alloc
*/
DLLLOCAL void qore_add_sandbox_type_accounts(const QoreSandboxManager* sm, qore_type_accounts_t& accounts);

//! Adds the accounts in which the code of the Program counts to \a accounts, each one once
/** Those of the code that made the Program, if that code is not trusted, and those of the Program's sandbox; its own
    account only if there are none.  Can throw std::bad_alloc
*/
DLLLOCAL void qore_add_program_type_accounts(const QoreProgram* pgm, qore_type_accounts_t& accounts);

//! Returns the accounts in which what the current code makes counts, each one once; can throw std::bad_alloc
/** Those of the sandbox that governs the code and those of the innermost untrusted Program on the stack (see
    qore_innermost_untrusted_program()); if there are none, that of the current Program.

    What the initialization of a module of the host makes counts for the module's own Program, whatever code loads the
    module, as every user of the module gets it.  A module that untrusted code chose itself (from a directory that it
    added, or by a path of its own) counts for that code, as its own source does

    Empty if no Program runs.  That is also so in a thread without Qore thread data, such as the background compile
    thread, which can make types when it substitutes type parameters in the code that it compiles
*/
DLLLOCAL qore_type_accounts_t qore_get_current_type_accounts();

//! Adds \a n to the counter \a counter of every account, or to none; returns true if it was added
/** An empty list is charged to nobody and returns true: the caller decides what that means (see
    qore_get_current_type_accounts())
*/
DLLLOCAL bool qore_charge_type_accounts(const qore_type_accounts_t& accounts,
        QoreTypeAccount::Counter QoreTypeAccount::* counter, int64_t n);

#endif
