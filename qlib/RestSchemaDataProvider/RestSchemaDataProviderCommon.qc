# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore RestSchemaDataProvider module definition

/* RestSchemaDataProviderCommon.qc Copyright 2024 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the RestSchemaDataProvider module
public namespace RestSchemaDataProvider {
#! The REST schema data provider common base class
public class RestSchemaDataProviderCommon inherits DataProvider::AbstractDataProvider {
    private {
        #! The REST schema (Swagger or OpenAPI 3.0)
        AbstractRestSchemaValidator schema;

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

    #! Returns the REST schema
    AbstractRestSchemaValidator getSchema() {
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

    #! Returns True if the schema is a Swagger schema
    bool isSwagger() {
        return schema instanceof SwaggerSchema;
    }

    #! Returns True if the schema is an OpenAPI 3.0 schema
    bool isOpenApi3() {
        return schema instanceof OpenApi3Schema;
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
