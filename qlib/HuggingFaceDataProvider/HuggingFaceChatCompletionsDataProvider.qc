# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore HuggingFaceDataProvider module definition

/* HuggingFaceChatCompletionsDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the HuggingFaceDataProvider module
public namespace HuggingFaceDataProvider {
#! Chat completions action provider for Hugging Face Inference API
public class HuggingFaceChatCompletionsDataProvider inherits HuggingFaceDataProviderCommon {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "chat-completions",
            "type": "HuggingFaceChatCompletionsDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_request": True,
        };
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys});
        const RequestType = HuggingFaceChatCompletionsRequestDataType;
        const ResponseType = HuggingFaceChatCompletionsResponseDataType;
    }

    private {
        #! Hub REST client for reference data lookups (datasets and spaces)
        *RestClientIo::RestClientIo hub_rest;
    }

    constructor(RestClientIo::RestClientIo rest, *RestClientIo::RestClientIo hub_rest)
            : HuggingFaceDataProviderCommon(rest) {
        self.hub_rest = hub_rest;
    }
    constructor(*hash<auto> options) : HuggingFaceDataProviderCommon(options) {}

    #! Sets the logger of the data provider and of its REST clients (inference and Hub)
    /** Each client gets the logger only if the calling code may give it to it (see
        @ref Logger::LoggerWrapper::mayGiveLoggerTo() "LoggerWrapper::mayGiveLoggerTo()"), and keeps its logger
        otherwise; a client that was given to the data provider gets the logger too, for all of its users

        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change the logger
        of a data provider that its sandbox did not create (see
        @ref Logger::LoggerWrapper::setLogger() "LoggerWrapper::setLogger()")
    */
    setLogger(*LoggerInterface logger) {
        # the owner check, then the REST clients (each read once here), which get the logger only if the caller may
        # give it to them, and the logger of the provider, which its child providers get: all or nothing
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest, hub_rest));
    }

    string getName() { return ProviderInfo.name; }
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() { return RequestType; }
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() { return ResponseType; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    #! Returns reference data; uses the inference router for models, Hub client for other types
    /** A type that is not handled here has no reference data in this data provider: the method of the parent class is not
        called, so a type that is added there must be added here too, with the client that its requests need
    */
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        switch (type) {
            # query the inference router directly for actually-deployed models
            case "models": return getChatCompatibleModels();
            # the client is given with the call: "rest" stays the client of all other requests, also of other threads
            case "datasets": return getReferenceDatasets(hub_rest);
            case "spaces": return getReferenceSpaces(hub_rest);
        }
    }

    #! Returns only models available on the Inference API router
    private *list<hash<AllowedValueInfo>> getChatCompatibleModels() {
        list<hash<AllowedValueInfo>> rv;
        try {
            # query the inference router's own /models endpoint for actually-deployed models
            hash<auto> response = doRestCommand("GET", "models");
            *list<auto> models = response.body.data ?? response.body;
            foreach hash<auto> model in (models) {
                string model_id = model.id;
                string display = model_id;
                if (model.owned_by) {
                    display = sprintf("%s (by %s)", model_id, model.owned_by);
                }
                rv += <AllowedValueInfo>{
                    "display_name": display,
                    "short_desc": display,
                    "desc": display,
                    "value": model_id,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::ERROR, "getChatCompatibleModels: %s", log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        # force non-streaming for this provider
        hash<auto> body = req - "stream";
        body.stream = False;
        hash<auto> rv = doRestCommand("POST", "chat/completions", body).body;
        # add convenience output_text field
        if (rv.choices && rv.choices[0].message.content) {
            rv.output_text = rv.choices[0].message.content;
        }
        return rv;
    }
}
}
