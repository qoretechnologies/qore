# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore QoreStringDataTypeBase class definition

/** QoreStringDataTypeBase.qc Copyright 2023 - 2025 Qore Technologies, s.r.o.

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

#! contains all public definitions in the DataProvider module
public namespace DataProvider {
#! Class to enable flexible type handling in the current thread and restore the state in the destructor
public class FlexibleTypeHandlingHelper {
    private:internal {
        int _scope_token = 0;
    }

    #! Sets flexible type handling
    constructor() {
        if (!exists Priv::FlexibleTypeSlot) {
            Priv::FlexibleTypeSlot = SandboxManager::registerScopedThreadValueSlot("flexible_type");
        }
        _scope_token = SandboxManager::enterScopedThreadValue(self, Priv::FlexibleTypeSlot, True);
    }

    #! Restores the old state of the flexible type handling flag
    destructor() {
        if (_scope_token) {
            SandboxManager::leaveScopedThreadValue(self, Priv::FlexibleTypeSlot, _scope_token);
            _scope_token = 0;
        }
    }

    copy() {
        throw "DATA-PROVIDER-CONTEXT-COPY-ERROR", "objects of class FlexibleTypeHandlingHelper cannot be copied";
    }
}
}

# private / internal namespace
namespace Priv {
our *int FlexibleTypeSlot;

bool sub getFlexibleTypeHandling() {
    return exists FlexibleTypeSlot ? (SandboxManager::getScopedThreadValue(FlexibleTypeSlot) ?? False) : False;
}
}
