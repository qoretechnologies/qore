# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DataProviderDataContextHelper class definition

/** DataProviderDataContextHelper.qc Copyright 2019 - 2024 Qore Technologies, s.r.o.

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
public class DataProviderDataContextHelper {
    public {}

    private:internal {
        int _scope_token = 0;
        # keeps a reference to the value until the helper itself is destroyed so unwinding never runs its destructor
        auto _val;
    }

    constructor(auto dat) {
        _val = dat;
        if (!exists Priv::DataCtxSlot) {
            Priv::DataCtxSlot = SandboxManager::registerScopedThreadValueSlot("data_ctx");
        }
        _scope_token = SandboxManager::enterScopedThreadValue(self, Priv::DataCtxSlot, dat);
    }

    destructor() {
        if (_scope_token) {
            SandboxManager::leaveScopedThreadValue(self, Priv::DataCtxSlot, _scope_token);
            _scope_token = 0;
        }
    }

    copy() {
        throw "DATA-PROVIDER-CONTEXT-COPY-ERROR", "objects of class DataProviderDataContextHelper cannot be copied";
    }

    static auto get() {
        return exists Priv::DataCtxSlot ? SandboxManager::getScopedThreadValue(Priv::DataCtxSlot) : NOTHING;
    }

    #! Returns the options of a provider with the values of the action that it is made for
    /** A provider with a path gets no options from its parent when it is made for an action.  It takes the values of
        the options that it declares from the context, so it works as the form of the action says.

        @param declared the options that the provider declares; only these are taken from the context
        @param options the options that the provider was created with; they go before the values of the context.  A
        declared option without a value or with an empty one is not given

        @return the options, or @ref NOTHING if there are none.  A declared option that is empty (@ref NULL or an empty
        string) is left out

        @par Example
        @code{.py}
constructor(RestClientIo::RestClientIo rest, *hash<auto> options) {
    options = DataProviderDataContextHelper::getOptions(ConstructorOptions, options);
    folder = options.folder;
}
        @endcode

        @since DataProvider 3.70
    */
    static *hash<auto> getOptions(hash<auto> declared, *hash<auto> options) {
        *hash<auto> values = DataProviderDataContextHelper::getHash();
        hash<auto> rv = {};
        foreach string key in (keys declared) {
            foreach auto value in ((options{key}, values{key})) {
                if (exists value && value !== NULL && value !== "") {
                    rv{key} = value;
                    break;
                }
            }
        }
        # the options that are not declared are for the caller to check
        foreach hash<auto> i in (options.pairIterator()) {
            if (exists i.value && !declared.hasKey(i.key)) {
                rv{i.key} = i.value;
            }
        }
        return rv ? rv : NOTHING;
    }

    static *hash<auto> getHash() {
        auto val = exists Priv::DataCtxSlot ? SandboxManager::getScopedThreadValue(Priv::DataCtxSlot) : NOTHING;
        return val.typeCode() == NT_HASH ? val : NOTHING;
    }
}
}

namespace Priv {
our *int DataCtxSlot;
}
