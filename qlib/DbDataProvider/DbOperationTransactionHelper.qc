# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DbOperationTransactionHelper class definition

/** DbOperationTransactionHelper.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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
# private class; commits or rolls back only transactions started by the current operation; a change in the transaction
# of an open search is committed with the end of the search
class DbOperationTransactionHelper {
    private {
        AbstractDatasource ds;
        bool in_trans;

        # the number of the transaction in progress, or 0
        int id;

        # the exceptions that were active already are not errors of this operation
        int exceptions = active_exception_count();

        # was the failed operation undone with a savepoint?
        bool undone = False;
    }

    constructor(AbstractTable table) {
        init(table.getDatasource());
    }

    constructor(AbstractDatasource ds) {
        init(ds);
    }

    private init(AbstractDatasource ds) {
        self.ds = ds;
        in_trans = ds.currentThreadInTransaction();
        id = in_trans ? ds.currentThreadTransactionId() : 0;
    }

    # to be called when the failed operation was undone with a savepoint: earlier changes are not affected
    setUndone() {
        undone = True;
    }

    destructor() {
        bool failed = active_exception_count() > exceptions;
        if (in_trans) {
            # the transaction of an open search is committed with the end of the search (qore#10446)
            if (!failed || !undone) {
                DbSearchTransaction::setWrite(ds, id, failed);
            }
            return;
        }
        if (ds.currentThreadInTransaction()) {
            if (failed) {
                ds.rollback();
            } else {
                ds.commit();
            }
        }
    }
}
}
