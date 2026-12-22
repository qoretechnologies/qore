# -*- mode: qore; indent-tabs-mode: nil -*-
#! Bounded polling of an existing Document AI operation
# Copyright 2026 Qore Technologies, s.r.o. SPDX-License-Identifier: MIT

public namespace GoogleDocumentAiDataProvider {
#! Waits for an existing job while preserving its identity and final outcome
public class GoogleDocumentAiWaitOperationDataProvider inherits GoogleDocumentAiDataProviderCommon {
    public {
        const ProviderInfo = <DataProviderInfo>{"name": "wait-for-operation",
            "type": "GoogleDocumentAiWaitOperationDataProvider", "supports_request": True,
            "constructor_options": ConstructorOptions};
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys});
    }

    private {
        #! The request type, built on first use; see requestType()
        static *HashDataType request_type;
        #! The response type, built on first use; see responseType()
        static *AbstractDataProviderType response_type;
    }

    private {
        #! The clock that the wait deadline is measured with (test seam); see setClock()
        *code<date()> clock;
        #! The sleeper between status requests (test seam); see setSleeper()
        *code<nothing(timeout)> sleeper;
    }

    private {
        #! The ID of the builder of the types; see initializeTypes()
        static int types_id = DataProviderActionCatalog::registerLazyValue(
            \GoogleDocumentAiWaitOperationDataProvider::buildTypes());
    }

    #! Creates the helper over the existing authenticated transport
    /** @param rest authenticated client
        @param project_id resource project
        @param region resource location; defaults to US
        @param sa_json_path optional credential file override
    */
    constructor(GoogleDocumentAiRestClientIo rest, string project_id, *string region, *string sa_json_path)
            : GoogleDocumentAiDataProviderCommon(rest, project_id, region, sa_json_path) {}
    #! Creates the helper from connection options
    /** @param options options declared by ConstructorOptions */
    constructor(*hash<auto> options) : GoogleDocumentAiDataProviderCommon(options) {}

    #! Sets a deterministic clock for tests before the provider is shared
    /** The wait deadline is measured with this clock; by default it is @ref Qore::now_us() "now_us()"

        @param c callback returning the current time

        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create the provider
    */
    setClock(code<date()> c) {
        SandboxManager::checkObjectOwnedByCaller(self, "change the clock of");
        clock = c;
    }

    #! Sets a deterministic sleeper for tests before the provider is shared
    /** @param s callback receiving the bounded wait between status requests

        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create the provider
    */
    setSleeper(code<nothing(timeout)> s) {
        SandboxManager::checkObjectOwnedByCaller(self, "change the sleeper of");
        sleeper = s;
    }

    #! Returns the request type, which is built on first use
    /** It is built from the vendored API description, so loading the module does not parse it
    */
    static HashDataType requestType() {
        initializeTypes();
        return request_type;
    }

    #! Returns the response type, which is built on first use
    /** It is built from the vendored API description, so loading the module does not parse it
    */
    static AbstractDataProviderType responseType() {
        initializeTypes();
        return response_type;
    }

    #! Initializes helper types after inventory publication
    private static initializeTypes() {
        if (!request_type) {
            hash<auto> types = DataProviderActionCatalog::getLazyValue(types_id);
            # the request type is set last: it tells that both are set
            response_type = types.response;
            request_type = types.request;
        }
    }

    #! Builds the types; see initializeTypes()
    private static hash<auto> buildTypes() {
        HashDataType request("GoogleDocumentAiWaitOperationRequest");
        request.addQoreFields({
            "operation_id": {"type": AbstractDataProviderTypeMap."string", "required": True,
                "display_name": "Operation ID", "desc": "Operation ID or full resource name returned when starting the job."},
            "api_version": {"type": AbstractDataProviderTypeMap."*string", "display_name": "API version",
                "desc": "Use the API version that started the operation.", "default_value": "v1", "allowed_values": (
                    <AllowedValueInfo>{"value": "v1", "display_name": "Stable (v1)"},
                    <AllowedValueInfo>{"value": "v1beta3", "display_name": "Beta (v1beta3)"})},
            "operation_timeout": {"type": AbstractDataProviderTypeMap."*timeout", "display_name": "Wait timeout",
                "desc": "Maximum time to wait; timeout errors retain the operation name and last observed status.",
                "default_value": 5m},
            "poll_interval": {"type": AbstractDataProviderTypeMap."*timeout", "display_name": "Poll interval",
                "desc": "Delay between status requests.", "default_value": 1500ms},
        });
        list<AbstractDataProviderType> outcomes = map OpenApi3::OpenApi3HashDataType::forResponse(
            $1.getSchema().getTypeForReference("GoogleLongrunningOperation")), GoogleDocumentAiSchema::getActionSets();
        return {"request": request, "response": new QoreUnionDataType(outcomes)};
    }

    string getName() { return ProviderInfo.name; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
    private *AbstractDataProviderType getRequestTypeImpl() { return requestType(); }
    private *AbstractDataProviderType getResponseTypeImpl() { return responseType(); }

    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        timeout overall = req.operation_timeout ?? 5m;
        if (overall <= 0 || (exists req.poll_interval && req.poll_interval <= 0)) {
            throw "GOOGLE-DOCUMENTAI-OPERATION-TIMEOUT", "overall timeout and poll interval must be positive";
        }
        code<date()> now = clock ?? \Qore::now_us();
        date start = now();
        string base = GoogleDocumentAiResources::prefix(project_id, region) + "/operations/";
        string id;
        try { id = GoogleDocumentAiResources::id(req.operation_id, base, rest, int(overall)); }
        catch (hash<ExceptionInfo> ex) {
            if (ex.err =~ /TIMEOUT/) {
                throw "GOOGLE-DOCUMENTAI-OPERATION-TIMEOUT", "resource resolution exceeded the wait deadline",
                    {"job_id": req.operation_id, "last_status": NOTHING};
            }
            rethrow;
        }
        string resource = req.operation_id.find("/") >= 0 ? req.operation_id : base + id;
        string path = "/" + (req.api_version ?? "v1") + "/projects/" + encode_url(project_id, True)
            + "/locations/" + encode_url(region, True) + "/operations/" + encode_url(id, True);
        GoogleDocumentAiRestClientIo client = rest;
        *hash<auto> last_status;
        QoreAsyncJobUtils::AsyncJobPoller poller(hash<auto> sub (string job) {
            int remaining = max(1, int(overall) - get_duration_milliseconds(now() - start));
            auto body;
            try {
                body = client.restDoRequestWithTimeout("GET", path, NOTHING, NOTHING, remaining).body;
                if (body.typeCode() == NT_HASH && body.name.typeCode() == NT_STRING) {
                    remaining = max(1, int(overall) - get_duration_milliseconds(now() - start));
                    if (GoogleDocumentAiResources::id(body.name, base, client, remaining) != id) {
                        throw "GOOGLE-DOCUMENTAI-OPERATION-ERROR", "operation status has a different identity",
                            {"job_id": job};
                    }
                }
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err =~ /TIMEOUT/) {
                    throw "GOOGLE-DOCUMENTAI-OPERATION-TIMEOUT", "operation status request exceeded the wait deadline",
                        {"job_id": job, "last_status": last_status};
                }
                rethrow;
            }
            if (body.typeCode() != NT_HASH || body.name.typeCode() != NT_STRING || body.name.find("/") < 0
                    || (body.hasKey("done") && body.done.typeCode() != NT_BOOLEAN)
                    || (body.hasKey("error") && body.error.typeCode() != NT_HASH)
                    || (body.hasKey("response") && body.response.typeCode() != NT_HASH)
                    || (body.hasKey("error") && body.hasKey("response"))
                    || (!body.done && (body.hasKey("error") || body.hasKey("response")))) {
                throw "GOOGLE-DOCUMENTAI-OPERATION-ERROR", "malformed operation status", {"job_id": job};
            }
            last_status = body;
            return body;
        }, bool sub (hash<auto> status) { return status.done ?? False; }, "Document AI operation",
            "GOOGLE-DOCUMENTAI-OPERATION-TIMEOUT");
        poller.setClock(now);
        if (sleeper) {
            poller.setSleeper(sleeper);
        }
        # Final service errors are data, alongside successful outcomes and per-document batch statuses.
        # This preserves the complete job record for workflow branching and failure analysis.
        int remaining = int(overall) - get_duration_milliseconds(now() - start);
        if (remaining <= 0) {
            throw "GOOGLE-DOCUMENTAI-OPERATION-TIMEOUT", "resource resolution exceeded the wait deadline",
                {"job_id": resource, "last_status": NOTHING};
        }
        return poller.poll(resource, remaining, req.poll_interval);
    }
}
}
