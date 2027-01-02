# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore OpenApi3DataProvider module definition

/* OpenApi3DataProviderCommon.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the OpenApi3DataProvider module
public namespace OpenApi3DataProvider {
#! The OpenAPI 3 data provider common base class
public class OpenApi3DataProviderCommon inherits DataProvider::AbstractDataProvider {
    private {
        #! The OpenAPI 3 schema
        OpenApi3Schema schema;

        #! The REST client object for API calls
        *RestClient::AbstractRestClient rest;
    }

    #! Creates the object
    constructor() {
    }

    #! Creates the object
    constructor(RestClient::AbstractRestClient rest) {
        self.rest = rest;
    }

    #! Accepts a LoggerInterface object for logging (or clears it)
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }

    #! Returns the OpenAPI 3 schema
    OpenApi3Schema getSchema() {
        return schema;
    }

    #! Returns the REST client
    *RestClient::AbstractRestClient tryGetRestClient() {
        return rest;
    }

    #! Sets the REST client
    /** @param rest the client for the requests of all users of the data provider

        @throw SANDBOX-OBJECT-ACCESS-ERROR the calling code is sandboxed, or acts for sandboxed code, and does not own
        the data provider (see @ref sandbox_object_ownership; qore#9686)
        @throw SHARED-OBJECT-ERROR the provider is shared (see @ref Qore::SandboxManager::shareObject()
        "SandboxManager::shareObject()"), and the caller may not change it

        @note The client is not compared with the mark of a sign-in: a provider that has one gets only a client of the
        same sign-in (see @ref DataProvider::AbstractDataProvider::setConnectionSignIn()).
    */
    setRestClient(RestClient::AbstractRestClient rest) {
        SandboxManager::checkObjectOwnedByCaller(self, "change the REST client of");
        self.rest = rest;
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_CLIENT;
    }

    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        return rest
            ? rest.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True) : False;
    }
}
}
