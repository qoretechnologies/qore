# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DataProviderContextHelper class definition

/** DataProviderContextHelper.qc Copyright 2019 - 2024 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the DataProvider module
public namespace DataProvider {
#! Data provider context helper
public class DataProviderContextHelper {
    public {}

    private:internal {
        int _scope_token = 0;
        # keeps a reference to the value until the helper itself is destroyed so unwinding never runs its destructor
        *AbstractDataProvider _val;
    }

    constructor(*AbstractDataProvider prov) {
        _val = prov;
        if (!exists Priv::ProvCtxSlot) {
            Priv::ProvCtxSlot = SandboxManager::registerScopedThreadValueSlot("prov_ctx");
        }
        _scope_token = SandboxManager::enterScopedThreadValue(self, Priv::ProvCtxSlot, prov);
    }

    destructor() {
        if (_scope_token) {
            SandboxManager::leaveScopedThreadValue(self, Priv::ProvCtxSlot, _scope_token);
            _scope_token = 0;
        }
    }

    copy() {
        throw "DATA-PROVIDER-CONTEXT-COPY-ERROR", "objects of class DataProviderContextHelper cannot be copied";
    }

    static *AbstractDataProvider get() {
        return exists Priv::ProvCtxSlot ? SandboxManager::getScopedThreadValue(Priv::ProvCtxSlot) : NOTHING;
    }
}
}

namespace Priv {
our *int ProvCtxSlot;
}
