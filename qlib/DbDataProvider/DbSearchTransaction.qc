# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DbSearchTransaction class definition

/** DbSearchTransaction.qc Copyright 2026 Qore Technologies, s.r.o.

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
*/

# private namespace
namespace Priv {
# private class; the changes that data providers made in the transaction of an open search
class DbSearchWrites {
    public {
        # the entry is found with the object itself: what a class of the caller returns cannot name another datasource
        AbstractDatasource ds;

        # the changes made
        int count = 0;

        # did one of them fail?
        bool failed = False;

        # did the transaction end with the failure?
        bool lost = False;
    }

    constructor(AbstractDatasource ds) {
        self.ds = ds;
    }
}

# private class; the transaction of a search: who began it, and how it ends
/*  A search with an implicit transaction ends it with a rollback, unless a write of a data provider was made in it: the
    write found a transaction in progress and did not commit, so the search commits in its place (qore#10446).

    The transaction is identified by the number that the datasource gives it, which is never used again: the search
    does not end a transaction that the caller began after the end of its own.  A datasource class that gives no number
    has no entry for the writes to find.
*/
class DbSearchTransaction {
    private:internal {
        # the changes made in the transactions of open searches; the key is the number of the transaction, which more
        # than one datasource can have
        static hash<string, list<DbSearchWrites>> writes;

        # protects "writes" for the whole process: no method of a datasource is called with this lock, as it can be one
        # of a class of the caller that waits, or that changes something itself
        static Mutex lock();

        # the datasource of the statement, if known
        *AbstractDatasource ds;

        AbstractSQLStatement stmt;

        # does the end of the search end the transaction?
        bool release;

        # has the statement been executed?
        bool executed = False;

        # does the statement use a transaction? a description of its columns takes one, but does not execute it
        bool begun = False;

        # the thread that began to use the statement
        int tid = 0;

        # the number of the transaction that the search ends, or 0
        int id = 0;
    }

    # release: the thread had no transaction before the statement was made, and the search ends its own
    constructor(*AbstractDatasource ds, AbstractSQLStatement stmt, bool release) {
        self.ds = ds;
        self.stmt = stmt;
        self.release = release;
        claim();
    }

    # does the end of the search end the transaction?
    bool releases() {
        return release;
    }

    *AbstractDatasource getDatasource() {
        return ds;
    }

    # to be called before the statement is used: it would be executed again, from the first row, in a new transaction
    check() {
        if (executed) {
            if (!stmt.active()) {
                throw "SEARCH-TRANSACTION-ENDED", "The transaction of this search was ended with a commit or a "
                    "rollback while the search was open, so no more records can be read; read all records first, or "
                    "commit after the end of the search";
            }
            return;
        }
        if (begun && !isCurrent()) {
            # the transaction of the description was ended; no record was read, so the search begins now
            removeEntry();
            begun = False;
            id = 0;
        }
        if (!begun && release && stmt.currentThreadInTransaction()) {
            # the statement is executed in the transaction of the caller
            release = False;
        }
    }

    # to be called after the statement was used: takes note of the transaction that its execution began
    claim() {
        if (!executed && stmt.active()) {
            executed = True;
        }
        if (begun || !(stmt.active() || (release && stmt.currentThreadInTransaction()))) {
            return;
        }
        begun = True;
        tid = gettid();
        if (release && ds && (id = ds.currentThreadTransactionId())) {
            DbSearchWrites entry(ds);
            string key = id.toString();
            AutoLock al(lock);
            # the entry exists already if another object of the same search gave the statement to this one
            if (!getEntry(ds, id)) {
                if (!writes{key}) {
                    writes{key} = new list<DbSearchWrites>();
                }
                push writes{key}, entry;
            }
        }
    }

    # the transaction belongs to the caller, or to another object of the search if "keep_entry" is set
    giveUp(bool keep_entry = False) {
        release = False;
        if (!keep_entry) {
            removeEntry();
        }
        id = 0;
    }

    # to be called when the use of the statement raised an exception; returns True if the search has ended with it
    /*  Another thread gets an error, as it does not own the transaction; this does not end the search of its owner. */
    bool failed() {
        claim();
        if (!release || !begun || tid != gettid()) {
            return False;
        }
        # the database can have ended the transaction with the error, or refuse to commit it
        if (id) {
            bool lost = ds.currentThreadTransactionId() != id;
            AutoLock al(lock);
            if (*DbSearchWrites entry = getEntry(ds, id)) {
                entry.failed = True;
                entry.lost = lost;
            }
        }
        return True;
    }

    # ends the transaction if the search began it and it is still the current one
    end() {
        if (!release) {
            return;
        }
        # not a second time, also not after an error: the next transaction would be the caller's
        release = False;
        *DbSearchWrites made;
        {
            # code whose time limit is over gets no lock: the transaction is ended all the same
            on_error if (begun && tid == gettid() && isCurrent()) {
                stmt.rollback();
            }
            made = removeEntry();
        }
        if (!begun) {
            return;
        }
        if (tid != gettid()) {
            # the datasource refuses it, as the transaction belongs to another thread
            if (stmt.active()) {
                stmt.rollback();
            }
            return;
        }
        if (!isCurrent()) {
            # ended by the caller, or with the connection
            if (made.lost && made.count) {
                throwLost(made.count);
            }
            return;
        }
        if (!made.count) {
            stmt.rollback();
            return;
        }
        if (made.failed) {
            on_exit throwLost(made.count);
            stmt.rollback();
            return;
        }
        on_error {
            # the lock is released also if the driver keeps the transaction after the error
            if (ds.currentThreadTransactionId() == id) {
                stmt.rollback();
            }
        }
        stmt.commit();
    }

    # takes note of a write made in a transaction that was in progress; "id" is its number before the write
    static setWrite(AbstractDatasource ds, int id, bool failed) {
        if (!id) {
            return;
        }
        bool lost = failed && ds.currentThreadTransactionId() != id;
        AutoLock al(lock);
        *DbSearchWrites entry = getEntry(ds, id);
        if (!entry) {
            return;
        }
        if (!failed) {
            ++entry.count;
            return;
        }
        entry.failed = True;
        if (lost) {
            entry.lost = True;
        }
    }

    # is the transaction that the statement uses still in progress in this thread?
    private:internal bool isCurrent() {
        if (id) {
            return ds.currentThreadTransactionId() == id;
        }
        return executed ? stmt.active() : stmt.currentThreadInTransaction();
    }

    private:internal *DbSearchWrites removeEntry() {
        if (id) {
            AbstractDatasource source = ds;
            int num = id;
            # also in a cancelled thread, which gets no lock: the transaction must be ended
            return defer_thread_cancel(*DbSearchWrites sub () {
                AutoLock al(lock);
                *DbSearchWrites entry = getEntry(source, num);
                if (entry) {
                    string key = num.toString();
                    writes{key} = select writes{key}, $1 != entry;
                    if (!writes{key}) {
                        remove writes{key};
                    }
                }
                return entry;
            });
        }
    }

    # must be called with the lock
    private:internal static *DbSearchWrites getEntry(AbstractDatasource ds, int id) {
        foreach DbSearchWrites entry in (writes{id.toString()}) {
            if (entry.ds == ds) {
                return entry;
            }
        }
    }

    private:internal static throwLost(int count) {
        throw "SEARCH-CHANGES-LOST", sprintf("The changes of up to %d operation%s made while this search was open were "
            "not stored: they were part of the transaction of the search, which was rolled back as a later operation in it "
            "failed", count, count == 1 ? "" : "s");
    }
}
}
