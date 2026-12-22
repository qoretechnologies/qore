# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore LinearDataProvider module definition

/*  LinearCreateCycleDataProvider.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the LinearDataProvider module
public namespace LinearDataProvider {

#! Data provider for creating Linear cycles via request API
public class LinearCreateCycleDataProvider inherits LinearDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "create-cycle",
            "desc": "Create a new cycle (sprint) in Linear",
            "type": "LinearCreateCycleDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Request type - the cycle data to create
        const LinearCycleCreateDataType RequestType = new LinearCycleCreateDataType();

        #! Response type - the created cycle
        const LinearCycleDataType ResponseType = new LinearCycleDataType();
    }

    #! Creates the object with a REST client
    constructor(LinearRestClient::LinearRestClientIo rest) : LinearDataProviderBase(rest) {
    }

    #! Creates the object with a connection
    constructor(LinearRestClient::LinearRestConnection conn) : LinearDataProviderBase(conn) {
    }

    #! Returns the provider name
    string getName() {
        return "create-cycle";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Create a new cycle (sprint) in Linear";
    }

    #! Makes a request and returns the response
    /** @param req the request data (cycle fields to create)
        @param request_options the request options

        @return the created cycle data
    */
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        @assert(req.teamId.val(), "teamId is required to create a cycle");
        @debug(log(LoggerLevel::DEBUG, "doRequestImpl: creating cycle for teamId=%y", req.teamId));
        hash<auto> data = doGraphQL(CreateCycleMutation, {"input": req});
        @assert(data.cycleCreate, "cycleCreate response cannot be null");
        if (!data.cycleCreate.success) {
            throw "CREATE-ERROR", "Failed to create cycle";
        }
        @assert(data.cycleCreate.cycle, "created cycle cannot be null on success");
        @debug(log(LoggerLevel::DEBUG, "doRequestImpl: created cycle id=%y", data.cycleCreate.cycle.id));
        return flattenConnections(data.cycleCreate.cycle);
    }

    #! Returns the description of a successful request message, if any
    /** @return the request type for this provider
    */
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() {
        return RequestType;
    }

    #! Returns the description of a response message, if this object represents a response message
    /** @return the response type for this response message
    */
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() {
        return ResponseType;
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace LinearDataProvider
