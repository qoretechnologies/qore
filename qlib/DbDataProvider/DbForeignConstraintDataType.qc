# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DbForeignConstraintDataType class definition

/* DbForeignConstraintDataType.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the DbDataProvider module
public namespace DbDataProvider {
#! The type definition for one foreign constraint
public class DbForeignConstraintDataType inherits HashDataType {
    #! Creates the type
    constructor() {
        # add members
        addField(new QoreDataField("columns", "the list of columns making up the foreign constraint",
            new Type("softlist<string>")));
        addField(new QoreDataField("table", "if the table the constraint depends on", StringType));
        # this field is optional; when it is not present, the target columns are taken from the "columns" field
        addField(new QoreDataField("target_columns", "this value is only necessary if the columns in the foreign "
            "table have different names than in the current table; if so, it must be assigned to a single column "
            "name or a list of column names in the foreign table; if this key is present then the same number of "
            "columns must appear in this option and in the columns option", new Type("*softlist<string>")));
    }
}
}
