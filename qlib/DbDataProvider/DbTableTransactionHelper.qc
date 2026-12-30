# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DbTableTransactionHelper class definition

/** DbTableTransactionHelper.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
# private class; helps manage transactions in DbTableDataProvider methods
class DbTableTransactionHelper {
    private {
        AbstractTable table;
    }

    constructor(AbstractTable table) {
        self.table = table;
    }

    auto methodGate(string method) {
        # commits on success if we are not already in a transaction
        DbOperationTransactionHelper trans(table.getDatasource());
        return call_object_method_args(table, method, argv);
    }
}
}