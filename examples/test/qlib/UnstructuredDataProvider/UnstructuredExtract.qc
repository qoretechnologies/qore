# Copyright (C) 2026 Qore Technologies, s.r.o.

#! A loopback mock of the Transform API
class MockTransformHandler inherits AbstractHttpRequestHandler {
    public {
        #! The API key that the mock accepts
        const ApiKey = "mock-key";

        #! The location of an accepted job, query included
        const JobPath = "/api/v2/jobs/job-8146?output=elements&sig=a%2Fb";

        #! An obviously fake password and signature of the malformed job locations
        const LocPass = "fake-loc-pass-9001";
        const LocSig = "fake-loc-sig-9001";

        #! A result envelope
        const Result = {
            "id": "job-8146",
            "status": "completed",
            "profile": "balanced",
            "format_version": "2.0",
            "markdown": NOTHING,
            "metadata": {"page_count": 2},
            "extracted_data": (
                {
                    "data": {"invoice_number": "DEMO-001", "total": 10.5},
                    "field_metadata": {
                        "/invoice_number": {"citation": {"locators": ({"type": "element", "element_id": "e1"},)}},
                    },
                },
            ),
            "elements": (),
            "source": NOTHING,
        };
    }

    private {
        *string child_pid_file;
        #! What the mock answers
        string mode = "sync";
        #! The requests received
        list<hash<auto>> requests;
        #! The number of polls answered while the job is pending
        int pending_polls = 2;
        #! The absolute origin of the mock, for absolute locations
        string origin;
        #! Released when a blocked request may be answered
        Queue release();
        #! Signaled when a request is received
        Queue received();
        #! Guards the state; not held while a request is blocked
        Mutex lck();
        #! Called with the number of the poll before each poll is answered
        *code<nothing(int)> on_poll;
    }

    setOrigin(string origin) {
        self.origin = origin;
    }

    configure(string mode, int pending_polls = 2, *code<nothing(int)> on_poll) {
        AutoLock al(lck);
        self.mode = mode;
        self.pending_polls = pending_polls;
        self.on_poll = on_poll;
        requests = ();
        received.clear();
    }

    list<hash<auto>> getRequests() {
        AutoLock al(lck);
        return requests;
    }

    #! Waits for the next request to be received
    waitReceived() {
        # bounded, so that a request that never arrives fails the test instead of hanging it
        received.get(1m);
    }

    #! Releases a blocked request
    releaseBlocked() {
        release.push(True);
    }

    constructor(*string pid_file) {
        child_pid_file = pid_file;
    }

    hash<HttpResponseInfo> handleRequest(hash<auto> cx, hash<auto> hdr, *data body) {
        *int pid = child_pid_file && is_file(child_pid_file)
            ? trim(ReadOnlyFile::readTextFile(child_pid_file)).toInt() : NOTHING;
        if (!TestConnectionCount::ownsClient(cx."peer-info", cx."socket-info", pid)) {
            return AbstractHttpRequestHandler::makeResponse({}, 404, binary());
        }
        string m;
        int n;
        {
            AutoLock al(lck);
            requests += {
                "method": hdr.method,
                "path": cx.raw_path,
                "headers": hdr,
                "body": body,
            };
            m = mode;
            n = (select requests, $1.method == "GET").size();
        }
        received.push(True);
        if (hdr."unstructured-api-key" != ApiKey) {
            return reply(401, {"code": "unauthorized", "message": "API key is invalid"});
        }
        if (m == "ping") {
            return reply(200, {"jobs": (), "total_count": 0});
        }
        if (m == "unauthorized") {
            return reply(401, {"code": "unauthorized"});
        }
        if (m == "general") {
            return reply(200, {"elt_list": ()}, {"X-Num-Pages": "7"});
        }
        if (m == "parse") {
            return reply(200, {"id": "p1", "metadata": {"page_count": 3}, "status": "completed",
                "source": {"file_id": "f1", "expires_at": "2026-12-17T00:00:00Z"},
                "markdown": "# Report", "failed_pages": ({"page_number": 2},),
                "elements": ({"type": "NarrativeText", "element_id": "e1", "text": "Report", "metadata": {}},)});
        }
        if (m == "parse_job" && hdr.method == "GET") {
            return reply(200, {"id": "job-8146", "status": "completed", "page_count": 5,
                "source": {"file_id": "f1"}, "result": {"id": "p1", "markdown": "# Report"}});
        }
        if (m == "delete") {
            return reply(202, {"status": "accepted"});
        }
        if (m =~ /^error-/ || (m =~ /^poll-/ && hdr.method == "GET")) {
            list<string> fields = m.split("-");
            return reply(int(fields[1]), {"code": fields[2]}, {"Retry-After": "17"});
        }
        if (hdr.method == "POST") {
            switch (m) {
                case "sync": return reply(200, Result);
                case "warnings": return reply(200, Result + {
                    "status": "completed_with_warnings",
                    "warnings": ({"code": "low_confidence", "message": "page 2 was hard to read"},),
                    "failed_pages": ({"page": 2, "code": "ocr_failed", "message": "unreadable"},),
                    "extracted_data": Result.extracted_data + ({"data": {"invoice_number": "DEMO-002",
                        "total": 20.5}},),
                });
                case "invalid_schema": return reply(400, {"code": "invalid_schema",
                    "message": "schema root must be an object"});
                case "invalid_input": return reply(400, {"code": "invalid_input", "message": "bad request"});
                case "balance": return reply(402, {"code": "insufficient_balance", "message": "top up",
                    "balance_usd": 1.5, "jobs_still_running": 0, "job_id": NOTHING});
                case "quota": return reply(403, {"code": "quota_exceeded", "message": "monthly quota exceeded"});
                case "forbidden": return reply(403, {"code": "forbidden", "message": "no access"});
                case "block": {
                    # answered only when the test releases it
                    release.get();
                    return reply(200, Result);
                }
                case "absolute": return reply(202, {"id": "job-8146", "status": "queued", "source": NOTHING},
                    {"Location": origin + JobPath});
                case "foreign": return reply(202, {"id": "job-8146", "status": "queued", "source": NOTHING},
                    {"Location": "http://203.0.113.1:9" + JobPath});
                case "unstructuredhttp": {
                    string loc = origin;
                    loc =~ s/^https?:/unstructuredhttp:/i;
                    return reply(202, {"id": "job-8146", "status": "queued", "source": NOTHING},
                        {"Location": loc + JobPath});
                }
                case "unstructured": {
                    string loc = origin;
                    loc =~ s/^https?:/unstructured:/i;
                    return reply(202, {"id": "job-8146", "status": "queued", "source": NOTHING},
                        {"Location": loc + JobPath});
                }
                # a location on another origin with a placeholder password that the origin check does not see
                case "foreign-password": return reply(202, {"id": "job-8146", "status": "queued", "source": NOTHING},
                    {"Location": "http://user:SECRET#x@203.0.113.1:9" + JobPath});
                case "poll_url": return reply(202, {"id": "job-8146", "status": "queued", "source": NOTHING,
                    "poll_url": JobPath});
                # relative to the extract endpoint
                case "relative": return reply(202, {"id": "job-8146", "status": "queued", "source": NOTHING},
                    {"Location": "jobs/job-8146?output=elements&sig=a%2Fb"});
                case "nolocation": return reply(202, {"id": "job-8146", "status": "queued", "source": NOTHING});
                # malformed locations with credentials: a line break, and no scheme
                case "crlf": return reply(202, {"id": "job-8146", "status": "queued", "source": NOTHING,
                    "poll_url": "http://fake-user:" + LocPass + "@127.0.0.1:9/api/v2/jobs/j?sig=" + LocSig
                        + "\r\nX-Injected: 1"});
                case "scheme_relative": return reply(202, {"id": "job-8146", "status": "queued", "source": NOTHING,
                    "poll_url": "//fake-user:" + LocPass + "@127.0.0.1:9/api/v2/jobs/j?sig=" + LocSig});
                # an absolute location on the origin of the mock with user information
                case "userinfo_location": return reply(202, {"id": "job-8146", "status": "queued", "source": NOTHING},
                    {"Location": replace(origin, "://", "://fake-user:" + LocPass + "@") + JobPath});
                default: return reply(202, {"id": "job-8146", "status": "queued", "source": NOTHING},
                    {"Location": JobPath});
            }
        }
        # a poll of the job
        if (cx.raw_path != JobPath && cx.raw_path != "/api/v2/jobs/job-8146") {
            return reply(404, {"code": "not_found", "message": "no such job"});
        }
        if (on_poll) {
            on_poll(n);
        }
        switch (m) {
            # the first two polls fail transiently, then the job completes
            case "transient":
                if (n == 1) {
                    return reply(502, {"code": "parse_job_failed", "message": "the job may still exist"});
                }
                if (n == 2) {
                    return reply(503, {"code": "authorization_unavailable", "message": "try again"});
                }
                break;
            case "unavailable":
                return reply(503, {"code": "authorization_unavailable", "message": "try again"});
            case "expired":
                return reply(410, {"code": "result_expired", "message": "the result has expired"});
            case "forbidden_poll":
                return reply(403, {"code": "forbidden", "message": "not your job"});
            # a poll answered with a body that is not JSON: an error of the poll that is not an error response
            case "bad_poll":
                return AbstractHttpRequestHandler::makeResponse(200, "{not json", {"Content-Type": MimeTypeJson});
            # a poll answered only when the test releases it
            case "block_poll":
                release.get();
                break;
        }
        if (m == "pending" || n <= pending_polls) {
            # alternate the two answers of a running job
            return (n % 2)
                ? reply(202, {"id": "job-8146", "status": "processing"})
                : reply(200, {"id": "job-8146", "status": "processing", "file_id": "f", "request_source": "api",
                    "result": NOTHING});
        }
        if (m == "failed") {
            return reply(200, {"id": "job-8146", "status": "failed", "file_id": "f", "request_source": "api",
                "error": {"code": "internal_error", "message": "boom"}});
        }
        return reply(200, {"id": "job-8146", "status": "completed", "file_id": "f", "request_source": "api",
            "result": Result});
    }

    private static hash<HttpResponseInfo> reply(int code, hash<auto> body, *hash<auto> hdr) {
        return AbstractHttpRequestHandler::makeResponse(code, make_json(body),
            {"Content-Type": MimeTypeJson} + hdr);
    }
}

#! Gives access to the search for a deployment that accepts the key
class KnownUrlProbe inherits UnstructuredRestConnection {
    constructor(string url) : UnstructuredRestConnection("known-url-probe", "known-url-probe", url, {},
            {"apikey": "test-key"}) {
    }

    bool adopt(UnstructuredRestClientIo client) {
        return adoptWorkingApiUrl(client);
    }
}

#! Counts the clients that are made for other deployments, and makes none
class OtherOriginProbe inherits UnstructuredRestClientIo {
    public {
        int copies = 0;
    }

    constructor(string url) : UnstructuredRestClientIo({"url": url, "apikey": "test-key"}) {
    }

    RestClient::AbstractRestClient copyForOtherOrigin(string new_url) {
        ++copies;
        throw "OTHER-ORIGIN", new_url;
    }
}

class PingProbe inherits UnstructuredRestClient::UnstructuredRestConnection {
    static check(UnstructuredRestClient::UnstructuredRestClientIo client) {
        UnstructuredRestConnection::pingApi(client);
    }
}

class HostedChunker inherits QoreRagUtils::UnstructuredChunker {
    constructor(UnstructuredRestClient::UnstructuredRestClientIo client)
            : QoreRagUtils::UnstructuredChunker(<QoreRagUtils::ChunkerConfig>{
                "strategy": "unstructured", "options": {"api_key": MockTransformHandler::ApiKey},
            }) {
        rest_client = client;
    }
}

#! Gives the origin of a Transform API URL as the client computes it (a URL that a client makes requests to always
#! has one)
class OriginClient inherits UnstructuredRestClient::UnstructuredRestClientIo {
    static string origin(string url) {
        return UnstructuredRestClientIo::getUrlOrigin(url);
    }
}

#! A clock that advances only when the client sleeps, so that a bounded wait ends deterministically
class TestClock {
    public {
        date now = 2026-11-30T12:00:00;
        list<int> sleeps = ();
    }

    date get() {
        return now;
    }

    nothing sleep(timeout delay) {
        sleeps += int(delay);
        now += milliseconds(int(delay));
    }
}

#! Tests the extract action of the UnstructuredIo app (qore#8146)
class UnstructuredExtractBase inherits QUnit::Test {
    public {
        const Schema = {
            "type": "object",
            "properties": {
                "invoice_number": {"type": "string"},
                "total": {"type": "number"},
            },
        };

        const SchemaString = "{\"type\": \"object\", \"properties\": {\"total\": {\"type\": \"number\"}}}";

        #! The first bytes of a PDF document
        const Pdf = binary("%PDF-1.4\n%fixture\n");

        const Source = "%modern
%requires DataProvider
%requires UnstructuredDataProvider
string sub direct(string url, hash<auto> req) {
    try {
        AbstractDataProvider dp = create_object(\"UnstructuredDataProvider::UnstructuredExtractDataProvider\",
            {\"url\": url, \"apikey\": \"mock-key\"});
        dp.doRequest(req);
        return \"ok\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
string sub lent(AbstractDataProvider dp, hash<auto> req) {
    try {
        dp.doRequest(req);
        return \"ok\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
";
    }

    private {
        HttpServer server;
        MockTransformHandler handler;
        string url;
        TmpDir tmp("qore-8146-");
    }

    private {
        int part;
    }

    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        handler = new MockTransformHandler(tmp.path + "/example.pid");
        server = new HttpServer(<HttpServerOptionInfo>{"logger": new Logger("transform-mock",
            LoggerLevel::getLevelInfo())});
        server.setDefaultHandler("transform", handler);
        url = sprintf("http://127.0.0.1:%d", server.addListener(<HttpListenerOptionInfo>{"node": "127.0.0.1",
            "service": 0}).port);
        handler.setOrigin(url);

        addPartCase(1, "parse submission and action", \parseTest());
        addPartCase(1, "parse output errors retain accepted job context", \parseOutputErrorTest());
        addPartCase(1, "hosted partition, chunker and ping", \hostedTest());
        addPartCase(1, "Transform jobs and deletion", \jobsTest());
        addPartCase(1, "Transform submission and poll errors", \transformErrorsTest());
        addPartCase(1, "parse cancellation", \parseCancelTest());
        addPartCase(1, "action registration", \registrationTest());
        addPartCase(1, "Transform API URL", \transformUrlTest());
        addPartCase(1, "sync 200 with a multipart upload", \syncTest());
        addPartCase(1, "schema as a hash and as a string", \schemaShapeTest());
        addPartCase(1, "parse_id JSON request", \parseIdTest());
        addPartCase(1, "file_path", \filePathTest());
        addPartCase(1, "data provider from a connection", \connectionTest());
        addPartCase(2, "202 and polling of the full location", \asyncTest());
        addPartCase(2, "202 with an absolute or relative location and with poll_url", \asyncLocationTest());
        addPartCase(2, "202 with an unsafe or no location", \unsafeLocationTest());
        addPartCase(2, "the URLs in exceptions have their credentials masked", \maskedUrlTest());
        addPartCase(2, "a Transform API URL with user information polls an absolute location", \userInfoUrlTest());
        addPartCase(2, "a job location with user information is refused", \userInfoLocationTest());
        addPartCase(2, "completed_with_warnings and several documents", \warningsTest());
        addPartCase(2, "HTTP error mapping", \errorMappingTest());
        addPartCase(2, "failed job", \failedJobTest());
        addPartCase(2, "bad options are refused before a request", \badOptionTest());
        addPartCase(3, "bounded wait: polling times out", \pollTimeoutTest());
        addPartCase(3, "bounded wait: a blocked request times out", \blockedRequestTest());
        addPartCase(3, "transient poll errors are polled again", \transientPollTest());
        addPartCase(3, "polls unavailable until the bound: timeout with the job", \unavailablePollTest());
        addPartCase(3, "final poll errors have the job", \finalPollErrorTest());
        addPartCase(3, "a result fetched at the bound is kept", \resultAtDeadlineTest());
        addPartCase(3, "the server wait leaves time for the upload", \preferWaitTest());
        addPartCase(3, "file_path must be a regular file", \regularFileTest());
        addPartCase(3, "a request of strings", \stringRequestTest());
        addPartCase(3, "the example with a schema file and a bound", \exampleTest());
        addPartCase(3, "max_wait and poll_interval as int and float through the action", \waitOptionTypesTest());
        addPartCase(3, "max_wait and poll_interval through the client", \clientWaitOptionTypesTest());
        addPartCase(3, "a waiting thread is cancelled", \cancelTest());
        addPartCase(3, "file_path is refused for restricted callers", \sandboxTest());
        set_return_value(main());
    }

    globalTearDown() {
        delete server;
    }

    #! Returns a client of the mock with no real sleeps, and with the given clock if any
    private UnstructuredRestClient::UnstructuredRestClientIo getClient(*TestClock clock) {
        UnstructuredRestClient::UnstructuredRestClientIo client({"url": url, "apikey": MockTransformHandler::ApiKey});
        if (clock) {
            client.setClock(\clock.get());
            client.setSleeper(\clock.sleep());
        } else {
            client.setSleeper(nothing sub (timeout delay) {});
        }
        return client;
    }

    private AbstractDataProvider getProvider(UnstructuredRestClient::UnstructuredRestClientIo client) {
        return new UnstructuredDataProvider::UnstructuredExtractDataProvider(client);
    }

    #! Returns the parts of a multipart request, keyed by name
    private static hash<string, hash<auto>> getParts(hash<auto> req) {
        string boundary = ((req.headers."_qore_orig_content_type" ?? req.headers."content-type") =~ x/boundary="?([^";]+)"?/)[0];
        hash<MessageInfo> msg = MultiPartMessage::parseBody(boundary, req.body);
        hash<string, hash<auto>> rv;
        foreach hash<auto> part in (msg.part) {
            string name = (part.hdr."content-disposition" =~ x/name="([^"]+)"/)[0];
            rv{name} = part;
        }
        return rv;
    }

    parseTest() {
        handler.configure("parse");
        UnstructuredRestClient::UnstructuredRestClientIo client = getClient();
        assertEq("# Report", client.parseData({"file_id": "f1"}).markdown);
        hash<auto> parts = getParts(handler.getRequests()[0]);
        assertEq("markdown", parts.output.body.toString());
        assertEq("f1", parts.file_id.body.toString());
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx(
            UnstructuredDataProvider::AppName, "parse");
        assertEq("/parse", action.path);
        assertFalse(action.options.schema.required ?? False);
        assertFalse(exists action.options.parse_id);
        foreach string field in ("job_id", "page_count", "expires_at", "failed_pages", "source", "elements",
                "markdown", "degraded_pages") {
            assertTrue(exists action.output_type.getFields(){field}, field);
        }
        UnstructuredDataProvider::UnstructuredDataProvider root(client);
        hash<auto> rv = root.getChildProviderEx("parse").doRequest({"file_data": Pdf, "filename": "report.pdf",
            "output": "elements", "include": ("coordinates", "table_html"), "schema": Schema,
            "profile": "best", "prompt": "Invoice", "advanced_options": {"test": True}});
        assertEq("p1", rv.job_id);
        assertEq(3, rv.page_count);
        assertEq("2026-12-17T00:00:00Z", rv.source.expires_at);
        assertEq(rv.source.expires_at, rv.expires_at);
        assertEq(2, rv.failed_pages[0].page_number);
        hash<auto> req = handler.getRequests()[1];
        assertEq("/api/v2/parse?include=coordinates&include=table_html", req.path);
        parts = getParts(req);
        assertEq(Pdf, binary(parts.input.body));
        assertEq("report.pdf", parts.filename.body.toString());
        assertEq("elements", parts.output.body.toString());
        assertEq(Schema, parse_json(parts.schema.body.toString()));
        assertEq("Invoice", parts.prompt.body.toString());
        assertEq({"test": True}, parse_json(parts.advanced_options.body.toString()));
        foreach hash<auto> opt in ({"typo": 1}, {"output": "html"}, {"include": ("coordinates",)},
                {"profile": "fast"}, {"file_data": Pdf}, {"advanced_options": 123}) {
            assertEq("UNSTRUCTURED-INVALID-REQUEST", getException(sub () {
                client.parseData({"file_id": "f1"} + opt);
            }).err);
        }
        assertEq(2, handler.getRequests().size());
        handler.configure("foreign");
        assertEq("UNSTRUCTURED-EXTRACT-ERROR", getException(sub () { client.parseData({"file_id": "f1"}); }).err);
        assertEq(1, handler.getRequests().size());
        handler.configure("sync");
        assertEq("UNSTRUCTURED-EXTRACT-ERROR", getException(sub () { client.parseData({"file_id": "f1"}); }).err);
        handler.configure("parse_job");
        rv = root.getChildProviderEx("parse").doRequest({"file_id": "f1"});
        assertEq("job-8146", rv.job_id);
        assertEq("p1", rv.id);
        hash<auto> parsed = client.parseData({"file_id": "f1"});
        assertEq("job-8146", parsed.job_id);
        assertEq("p1", parsed.id);
        hash<auto> resumed = client.waitJob("job-8146");
        assertEq("job-8146", resumed.job_id);
        assertEq("p1", resumed.id);
        assertEq("f1", rv.source.file_id);
        assertEq("# Report", rv.markdown);
        assertEq(5, rv.page_count);
        assertEq(MockTransformHandler::JobPath, handler.getRequests()[1].path);
    }

    parseOutputErrorTest() {
        handler.configure("parse_job");
        UnstructuredRestClient::UnstructuredRestClientIo client = getClient();
        hash<ExceptionInfo> ex = getException(sub () {
            client.parseData({"file_id": "f1", "output": "elements"});
        });
        assertEq("UNSTRUCTURED-EXTRACT-ERROR", ex.err);
        assertEq(MockTransformHandler::JobPath, ex.arg.poll_url);
        assertEq("job-8146", ex.arg.job_id);
    }

    hostedTest() {
        UnstructuredRestClient::UnstructuredRestClientIo client({"apikey": MockTransformHandler::ApiKey,
            "transform_url": url});
        assertTrue(client.isHosted());
        foreach string endpoint in (UnstructuredRestClient::UnstructuredRestConnection::KnownApiUrls) {
            UnstructuredRestClient::UnstructuredRestClientIo candidate({"url": endpoint,
                "apikey": MockTransformHandler::ApiKey});
            assertTrue(candidate.isHosted());
            assertEq(UnstructuredRestClient::UnstructuredRestClientBase::DefaultTransformUrl,
                candidate.getTransformUrl());
        }
        handler.configure("ping");
        PingProbe::check(client);
        assertEq("GET", handler.getRequests()[0].method);
        assertEq("/api/v2/jobs?limit=1", handler.getRequests()[0].path);
        handler.configure("unauthorized");
        assertEq(401, getException(sub () { PingProbe::check(client); }).arg.status_code);
        assertEq(1, handler.getRequests().size());
        handler.configure("parse");
        assertEq("e1", client.partition("invoice.pdf", "application/pdf", Pdf, {"strategy": "hi_res"})[0].element_id);
        assertEq("best", getParts(handler.getRequests()[0]).profile.body.toString());
        assertEq("Report", client.partitionText("Report")[0].text);
        string path = tmp.path + "/report.pdf";
        File f();
        f.open2(path, O_CREAT | O_WRONLY | O_TRUNC);
        f.write(Pdf);
        f.close();
        assertEq("NarrativeText", client.partitionFile(path, "application/pdf")[0].type);
        HostedChunker chunker(client);
        assertEq("Report", chunker.chunk("Report")[0].content);
        UnstructuredDataProvider::UnstructuredPartitionTextDataProvider dp(client);
        assertEq(3, dp.doRequest({"text": "Report"}).page_count);
        assertEq("UNSTRUCTURED-INVALID-REQUEST", getException(sub () {
            client.partitionText("text", {"languages": ("en",)});
        }).err);
        assertEq(5, handler.getRequests().size());
        foreach hash<auto> req in (handler.getRequests()) {
            assertEq("/api/v2/parse", req.path);
            assertEq("elements", getParts(req).output.body.toString());
        }
        handler.configure("parse");
        client.partitionText("Report", {"strategy": "auto", "coordinates": True,
            "pdf_infer_table_structure": True});
        assertEq("/api/v2/parse?include=coordinates&include=table_html", handler.getRequests()[0].path);
        assertEq("balanced", getParts(handler.getRequests()[0]).profile.body.toString());
        assertEq("UNSTRUCTURED-INVALID-REQUEST", getException(sub () {
            client.partitionText("Report", {"strategy": "ocr_only"});
        }).err);
        # Transform takes the type of a document from the extension of its name, not from its MIME type
        foreach hash<auto> i in ({
            "": "input.txt",
            "text/plain": "input.txt",
            "text/html": "input.html",
            "Text/HTML; charset=utf-8": "input.html",
            "text/markdown": "input.md",
            "text/x-markdown": "input.md",
            "application/xhtml+xml": "input.html",
            "text/csv": "input.csv",
            "text/x-unknown": "input.txt",
        }.pairIterator()) {
            handler.configure("parse");
            *hash<auto> opts = i.key ? {"content_type": i.key} : NOTHING;
            client.partitionText("Report", opts);
            client.partitionTextWithInfo("Report", opts);
            dp.doRequest({"text": "Report"} + opts);
            assertEq(3, handler.getRequests().size());
            foreach hash<auto> req in (handler.getRequests()) {
                hash<auto> parts = getParts(req);
                assertEq(i.value, parts.filename.body.toString(), i.key);
                assertRegex("filename=\"" + i.value + "\"", parts.input.hdr."content-disposition", i.key);
            }
        }
        # a document whose name has no extension gets that of its MIME type or of its content
        UnstructuredDataProvider::UnstructuredPartitionFileDataProvider file_dp(client);
        binary docx = binary("PK");
        foreach hash<auto> i in ((
            {"name": "document.pdf", "req": {"file_data": Pdf}},
            {"name": "document.pdf", "req": {"file_data": Pdf, "content_type": "application/pdf"}},
            {"name": "report.pdf", "req": {"file_data": Pdf, "filename": "report"}},
            {"name": "Report v1.2.pdf", "req": {"file_data": Pdf, "filename": "Report v1.2"}},
            {"name": "report.dat", "req": {"file_data": Pdf, "filename": "report.dat"}},
            {"name": "document.docx", "req": {"file_data": docx, "content_type":
                "application/vnd.openxmlformats-officedocument.wordprocessingml.document"}},
            {"name": "document.html", "req": {"file_data": docx, "content_type": "text/html;charset=utf-8"}},
            {"name": "document", "req": {"file_data": docx, "content_type": "application/x-unknown"}},
        )) {
            handler.configure("parse");
            file_dp.doRequest(i.req);
            client.parseData(i.req);
            assertEq(2, handler.getRequests().size());
            foreach hash<auto> req in (handler.getRequests()) {
                assertRegex("filename=\"" + i.name + "\"", getParts(req).input.hdr."content-disposition",
                    sprintf("%y", i.req - "file_data"));
            }
        }
        # all known deployments have the same Transform host, which has rejected the key already (qore#9257)
        foreach string url in (UnstructuredRestConnection::KnownApiUrls) {
            KnownUrlProbe probe(url);
            OtherOriginProbe origin(url);
            assertTrue(origin.isHosted(), url);
            assertFalse(probe.adopt(origin), url);
            assertEq(0, origin.copies, "the rejected key is not sent to the same host again");
        }

        handler.configure("success");
        client.extractData({"schema": Schema, "file_data": Pdf, "filename": "report"});
        assertRegex("filename=\"report.pdf\"", getParts(handler.getRequests()[0]).input.hdr."content-disposition");

        handler.configure("parse");
        hash<auto> source = client.parseData({"file_data": Pdf}).source;
        assertTrue(source.file_id.val(), "the document can be deleted");
        assertEq(source, client.partitionWithInfo("report.pdf", "application/pdf", Pdf).source);

        # a lent client of a self-hosted deployment reaches the origin of its own URL for sandboxed code, and no other;
        # UnstructuredTransformSandbox.qtest checks the clients of hosted deployments (qore#9737)
        {
            SandboxManager sm();
            sm.setNetworkDefaultPolicy(True);
            Program p(PO_NEW_STYLE);
            p.setSandboxManager(sm);
            p.parse("%requires UnstructuredRestClient
string sub parse_doc(object c) {
    try {
        c.partition('a.txt', 'text/plain', 'x');
        return 'ok';
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + ': ' + ex.desc;
    }
}
string sub extract_doc(object c) {
    try {
        c.extractData({'schema': {'type': 'object', 'properties': {}}, 'file_data': <aa>});
        return 'ok';
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + ': ' + ex.desc;
    }
}", "borrower");
            # nothing leaves the host: the Transform URL that the option gives is one of this test's server
            UnstructuredRestClientIo lent({"url": "http://localhost.invalid", "apikey": "test-key",
                "transform_url": url});
            handler.configure("parse");
            assertRegex("^PERMISSION-DENIED: ", p.callFunction("extract_doc", lent));
            assertEq(0, handler.getRequests().size());
            handler.configure("general");
            assertEq("ok", p.callFunction("parse_doc", getClient()));
            assertEq(1, handler.getRequests().size());
        }

        # an option without a value is not given
        handler.configure("parse");
        assertEq("Report", client.partitionText("Report", {"languages": NOTHING})[0].text);

        handler.configure("error-415-unsupported_file_type");
        assertEq("UNSTRUCTURED-UNSUPPORTED-FILE-TYPE", getException(sub () { client.partitionText("a"); }).err);
        handler.configure("general");
        assertEq(7, getClient().partitionTextWithInfo("text", {"content_type": "text/html"}).page_count);
        assertEq("/general/v0/general", handler.getRequests()[0].path);
        assertRegex("filename=\"input.txt\"", getParts(handler.getRequests()[0]).files.hdr."content-disposition",
            "a self-hosted deployment gets the MIME type");
        handler.configure("general");
        getClient().partition("report", "application/pdf", Pdf);
        assertRegex("filename=\"report\"", getParts(handler.getRequests()[0]).files.hdr."content-disposition",
            "and the name as it is");
    }

    jobsTest() {
        TestClock clock();
        UnstructuredRestClient::UnstructuredRestClientIo client = getClient(clock);
        # The fake clock advances only on sleep. Keep two polls, but leave the real
        # HTTP transport enough time to receive the accepted job before its deadline.
        handler.configure("pending");
        hash<ExceptionInfo> ex = getException(sub () {
            client.extractData({"schema": Schema, "file_data": Pdf}, {"max_wait": 2m, "poll_interval": 1m});
        });
        assertEq("UNSTRUCTURED-EXTRACT-TIMEOUT", ex.err);
        assertEq("job-8146", ex.arg.job_id);
        handler.configure("transient", 0);
        assertEq("job-8146", client.waitJob(ex.arg.job_id).id);
        assertEq(3, handler.getRequests().size());
        assertEq("completed", client.getJob("job-8146").status);
        handler.configure("pending");
        assertEq("UNSTRUCTURED-EXTRACT-TIMEOUT", getException(sub () {
            client.parseData({"file_id": "f1"}, {"max_wait": 2m, "poll_interval": 1m});
        }).err);
        handler.configure("expired");
        assertEq("UNSTRUCTURED-EXTRACT-RESULT-EXPIRED", getException(sub () { client.getJob("job-8146"); }).err);
        assertEq(404, getException(sub () { client.getJob("absent"); }).arg.status_code);
        handler.configure("delete");
        assertEq(202, client.deleteJob("job-8146"));
        assertEq(202, client.deleteUpload("f1"));
        assertEq(("DELETE", "DELETE"), map $1.method, handler.getRequests());
        assertEq(("/api/v2/jobs/job-8146", "/api/v2/upload/f1"), map $1.path, handler.getRequests());
        assertEq("UNSTRUCTURED-INVALID-REQUEST", getException(sub () { client.deleteJob("../jobs"); }).err);
        handler.configure("error-409-job_not_terminal");
        assertEq("UNSTRUCTURED-JOB-CONFLICT", getException(sub () { client.deleteJob("job-8146"); }).err);
    }

    transformErrorsTest() {
        UnstructuredRestClient::UnstructuredRestClientIo client = getClient();
        foreach hash<auto> pair in ({
            "409-parse_expired": "UNSTRUCTURED-PARSE-EXPIRED",
            "413-file_too_large": "UNSTRUCTURED-FILE-TOO-LARGE",
            "415-unsupported_file_type": "UNSTRUCTURED-UNSUPPORTED-FILE-TYPE",
            "422-could_not_parse": "UNSTRUCTURED-COULD-NOT-PARSE",
            "422-document_unreadable": "UNSTRUCTURED-DOCUMENT-UNREADABLE",
            "422-document_encrypted": "UNSTRUCTURED-DOCUMENT-ENCRYPTED",
        }.pairIterator()) {
            foreach string prefix in ("error-", "poll-") {
                handler.configure(prefix + pair.key);
                assertEq(pair.value, getException(sub () { client.parseData({"file_id": "f1"}); }).err);
                assertEq(pair.value, getException(sub () {
                    client.extractData({"schema": Schema, "parse_id": "p1"});
                }).err);
            }
        }
        handler.configure("error-503-unavailable");
        hash<ExceptionInfo> ex = getException(sub () { client.parseData({"file_id": "f1"}); });
        assertEq("UNSTRUCTURED-SERVICE-UNAVAILABLE", ex.err);
        assertEq("17", ex.arg.retry_after.toString());
    }

    parseCancelTest() {
        cancelTest(True);
    }

    registrationTest() {
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx(UnstructuredDataProvider::AppName,
            "extract");
        assertEq("/extract", action.path);
        assertEq("Extract structured data", action.display_name);
        assertEq(DPAT_API, action.action_code);
        assertFalse(action.mutates_state);
        assertTrue(action.options.schema.required);
        foreach string opt in ("schema", "file_data", "file_path", "filename", "prompt") {
            assertTrue(action.options{opt}.preselected, opt);
        }
        foreach string opt in ("parse_id", "profile", "max_wait", "poll_interval") {
            assertTrue(exists action.options{opt}, opt);
            assertFalse(action.options{opt}.preselected ?? False, opt);
        }
        assertEq(("balanced", "best"), map $1.value, action.options.profile.allowed_values);
        assertEq("page", DataProviderActionCatalog::getActionBilling(UnstructuredDataProvider::AppName,
            "extract").unit);
        assertEq(("data", "field_metadata", "documents", "status", "warnings", "failed_pages", "id", "page_count"),
            keys action.output_type.getFields());

        # the provider is a child of the root provider
        UnstructuredDataProvider::UnstructuredDataProvider root(getClient());
        assertTrue(inlist("extract", root.getChildProviderNames()));
        AbstractDataProvider dp = root.getChildProviderEx("extract");
        assertEq("extract", dp.getName());
        assertTrue(dp.getInfo().supports_request);
    }

    transformUrlTest() {
        assertEq("https://transform.unstructured.io",
            UnstructuredRestClient::UnstructuredRestClientBase::getTransformUrlFor("https://api.transform.unstructured.io"));
        assertEq("https://transform.unstructured.io",
            UnstructuredRestClient::UnstructuredRestClientBase::getTransformUrlFor("https://api.transform.unstructured.io/"));
        assertEq("https://transform.unstructured.io",
            UnstructuredRestClient::UnstructuredRestClientBase::getTransformUrlFor("unstructured://api.transform.unstructured.io"));
        assertEq("https://transform.unstructured.io",
            UnstructuredRestClient::UnstructuredRestClientBase::getTransformUrlFor("https://api.unstructuredapp.io"));
        # a URL of another deployment serves the extract API itself
        assertEq("https://unstructured.example.com",
            UnstructuredRestClient::UnstructuredRestClientBase::getTransformUrlFor("https://unstructured.example.com/"));
        assertEq("http://unstructured.local:8000",
            UnstructuredRestClient::UnstructuredRestClientBase::getTransformUrlFor(
                "http://unstructured.local:8000/"));
        assertEq("http://unstructured.local:8000",
            UnstructuredRestClient::UnstructuredRestClientBase::getTransformUrlFor(
                "unstructuredhttp://unstructured.local:8000/"));

        UnstructuredRestClient::UnstructuredRestClientIo client({"url": "https://api.transform.unstructured.io", "apikey": "k"});
        assertEq("https://transform.unstructured.io", client.getTransformUrl());
        UnstructuredRestClient::UnstructuredRestClientIo explicit({"url": "https://api.transform.unstructured.io", "apikey": "k",
            "transform_url": "https://transform.example.com"});
        assertEq("https://transform.example.com", explicit.getTransformUrl());
        # a copy keeps the option
        UnstructuredRestClient::UnstructuredRestClientIo copy = cast<UnstructuredRestClient::UnstructuredRestClientIo>(explicit.copyWithUrl("https://other.example.com"));
        assertEq("https://transform.example.com", copy.getTransformUrl());
    }

    syncTest() {
        handler.configure("sync");
        hash<auto> rv = getProvider(getClient()).doRequest({
            "schema": Schema,
            "file_data": Pdf,
            "prompt": "Use the total that includes tax.",
            "profile": "best",
        });
        assertEq({"invoice_number": "DEMO-001", "total": 10.5}, rv.data);
        assertEq(MockTransformHandler::Result.extracted_data[0].field_metadata, rv.field_metadata);
        assertEq("completed", rv.status);
        assertEq("job-8146", rv.id);
        assertEq(2, rv.page_count);
        assertEq(1, rv.documents.size());
        assertEq(rv.data, rv.documents[0].data);
        assertNothing(rv.warnings);
        assertNothing(rv.failed_pages);

        list<hash<auto>> reqs = handler.getRequests();
        assertEq(1, reqs.size());
        hash<auto> req = reqs[0];
        assertEq("POST", req.method);
        assertEq("/api/v2/extract", req.path);
        assertEq(MockTransformHandler::ApiKey, req.headers."unstructured-api-key");
        # the default bound of 15 minutes less the margin
        assertEq("wait=895", req.headers.prefer);
        assertRegex("^multipart/form-data", req.headers."_qore_orig_content_type" ?? req.headers."content-type");
        hash<string, hash<auto>> parts = getParts(req);
        assertEq(("input", "schema", "prompt", "profile"), keys parts);
        assertEq(Pdf, binary(parts.input.body));
        # a PDF given without a name is named for its type
        assertRegex("filename=\"document.pdf\"", parts.input.hdr."content-disposition");
        assertEq("application/pdf", parts.input.hdr."content-type");
        assertEq(Schema, parse_json(parts.schema.body.toString()));
        assertEq("Use the total that includes tax.", parts.prompt.body.toString());
        assertEq("best", parts.profile.body.toString());

        # the result envelope from the client
        hash<auto> result = getClient().extractData({"schema": Schema, "file_data": Pdf, "filename": "inv.png"});
        assertEq(MockTransformHandler::Result.extracted_data, result.extracted_data);
        parts = getParts(handler.getRequests()[1]);
        assertRegex("filename=\"inv.png\"", parts.input.hdr."content-disposition");
        assertEq("image/png", parts.input.hdr."content-type");
    }

    schemaShapeTest() {
        handler.configure("sync");
        AbstractDataProvider dp = getProvider(getClient());
        # a hash is serialized to JSON
        dp.doRequest({"schema": Schema, "file_data": Pdf});
        # a string is sent as given
        dp.doRequest({"schema": SchemaString, "file_data": Pdf});
        list<hash<auto>> reqs = handler.getRequests();
        assertEq(2, reqs.size());
        assertEq(make_json(Schema), getParts(reqs[0]).schema.body.toString());
        assertEq(SchemaString, getParts(reqs[1]).schema.body.toString());
        # without a profile or prompt, neither part is sent
        assertEq(("input", "schema"), keys getParts(reqs[1]));
    }

    parseIdTest() {
        handler.configure("sync");
        AbstractDataProvider dp = getProvider(getClient());
        dp.doRequest({"parse_id": "parse-1", "schema": Schema, "prompt": "Be precise."});
        # a schema string is sent as an object
        dp.doRequest({"parse_id": "parse-2", "schema": SchemaString});
        list<hash<auto>> reqs = handler.getRequests();
        assertEq(2, reqs.size());
        assertEq("/api/v2/extract", reqs[0].path);
        assertRegex("^application/json", reqs[0].headers."content-type");
        assertEq({"parse_id": "parse-1", "schema": Schema, "prompt": "Be precise."},
            parse_json(reqs[0].body.toString()));
        assertEq({"parse_id": "parse-2", "schema": parse_json(SchemaString)}, parse_json(reqs[1].body.toString()));

        # the JSON request of a parse takes no profile and no file name
        assertThrows("UNSTRUCTURED-EXTRACT-ERROR", \dp.doRequest(), {"parse_id": "p", "schema": Schema,
            "profile": "best"});
        assertThrows("UNSTRUCTURED-EXTRACT-ERROR", \dp.doRequest(), {"parse_id": "p", "schema": Schema,
            "filename": "x.pdf"});
        assertEq(2, handler.getRequests().size());
    }

    filePathTest() {
        handler.configure("sync");
        string path = tmp.path + "/invoice-8146.pdf";
        File f();
        f.open2(path, O_CREAT | O_WRONLY | O_TRUNC);
        f.write(Pdf);
        f.close();
        hash<auto> rv = getProvider(getClient()).doRequest({"schema": Schema, "file_path": path});
        assertEq("DEMO-001", rv.data.invoice_number);
        hash<string, hash<auto>> parts = getParts(handler.getRequests()[0]);
        assertEq(Pdf, binary(parts.input.body));
        assertRegex("filename=\"invoice-8146.pdf\"", parts.input.hdr."content-disposition");
    }

    connectionTest() {
        foreach string conn_url in ((url, regex_subst(url, "^http://", "unstructuredhttp://"))) {
            handler.configure("sync");
            UnstructuredRestClient::UnstructuredRestConnection conn("unstructured-8146", "test", conn_url, {},
                {"apikey": MockTransformHandler::ApiKey});
            AbstractDataProvider dp = conn.getDataProvider().getChildProviderEx("extract");
            hash<auto> rv = dp.doRequest({"schema": Schema, "file_data": Pdf, "max_wait": 60});
            assertEq("DEMO-001", rv.data.invoice_number, conn_url);
            list<hash<auto>> reqs = handler.getRequests();
            assertEq(1, reqs.size(), conn_url);
            assertEq("wait=55", reqs[0].headers.prefer, conn_url);
        }

        # plain-HTTP unstructuredhttp:// connection polling an absolute http:// job location
        {
            handler.configure("absolute", 1);
            TestClock clock();
            string conn_url = regex_subst(url, "^http://", "unstructuredhttp://");
            UnstructuredRestClient::UnstructuredRestConnection conn("unstructured-8868", "test", conn_url, {},
                {"apikey": MockTransformHandler::ApiKey});
            UnstructuredRestClient::UnstructuredRestClientIo client =
                cast<UnstructuredRestClient::UnstructuredRestClientIo>(conn.getAsync());
            client.setClock(\clock.get());
            client.setSleeper(\clock.sleep());
            hash<auto> rv = getProvider(client).doRequest({"schema": Schema, "file_data": Pdf, "max_wait": 120,
                "poll_interval": 2});
            assertEq("DEMO-001", rv.data.invoice_number, "unstructuredhttp:// async absolute poll");
            assertEq(3, handler.getRequests().size(), "unstructuredhttp:// async absolute poll request count");
        }
    }

    asyncTest() {
        handler.configure("async", 3);
        TestClock clock();
        UnstructuredRestClient::UnstructuredRestClientIo client = getClient(clock);
        hash<auto> rv = getProvider(client).doRequest({"schema": Schema, "file_data": Pdf, "max_wait": 120,
            "poll_interval": 2});
        assertEq("DEMO-001", rv.data.invoice_number);
        assertEq("completed", rv.status);
        list<hash<auto>> reqs = handler.getRequests();
        # one submission and four polls: three while the job is running and the one that completes it
        assertEq(5, reqs.size());
        assertEq("POST", reqs[0].method);
        foreach hash<auto> poll in (reqs[1..]) {
            assertEq("GET", poll.method);
            # the complete location, query included, is polled
            assertEq(MockTransformHandler::JobPath, poll.path);
            assertEq(MockTransformHandler::ApiKey, poll.headers."unstructured-api-key");
        }
        assertEq((2000, 2000, 2000), clock.sleeps);
    }

    asyncLocationTest() {
        foreach string mode in ("absolute", "poll_url", "relative") {
            handler.configure(mode, 1);
            hash<auto> rv = getProvider(getClient()).doRequest({"schema": Schema, "file_data": Pdf});
            assertEq("DEMO-001", rv.data.invoice_number, mode);
            list<hash<auto>> reqs = handler.getRequests();
            assertEq(3, reqs.size(), mode);
            assertEq((MockTransformHandler::JobPath, MockTransformHandler::JobPath), map $1.path, reqs[1..], mode);
        }
    }

    unsafeLocationTest() {
        # a location on another origin is not polled: the API key would be sent there
        handler.configure("foreign");
        assertThrows("UNSTRUCTURED-EXTRACT-ERROR", "another origin", \getProvider(getClient()).doRequest(),
            {"schema": Schema, "file_data": Pdf});
        assertEq(1, handler.getRequests().size());
        # the values of the query of the location, which can hold credentials (a signature), are masked in the message
        handler.configure("foreign");
        try {
            getProvider(getClient()).doRequest({"schema": Schema, "file_data": Pdf});
            fail("the location on another origin is refused");
        } catch (hash<ExceptionInfo> ex) {
            assertEq("UNSTRUCTURED-EXTRACT-ERROR", ex.err, ex.desc);
            assertEq(-1, ex.desc.find("a%2Fb"), "the query value is not in the message: " + ex.desc);
            assertNeq(-1, ex.desc.find("203.0.113.1:9/api/v2/jobs/job-8146?output=<masked>&sig=<masked>"),
                "the message names the location with its query values masked: " + ex.desc);
        }
        assertEq(1, handler.getRequests().size());

        # the location is given with its password masked
        handler.configure("foreign-password");
        try {
            getProvider(getClient()).doRequest({"schema": Schema, "file_data": Pdf});
            fail("expected an exception");
        } catch (hash<ExceptionInfo> ex) {
            assertEq("UNSTRUCTURED-EXTRACT-ERROR", ex.err, ex.desc);
            assertRegex("another origin.*<masked>", ex.desc);
            assertEq(-1, ex.desc.find("SECRET"), ex.desc);
        }
        assertEq(1, handler.getRequests().size());

        handler.configure("nolocation");
        assertThrows("UNSTRUCTURED-EXTRACT-ERROR", "without a poll location", \getProvider(getClient()).doRequest(),
            {"schema": Schema, "file_data": Pdf});
        assertEq(1, handler.getRequests().size());

        # Same-origin unstructuredhttp:// Location on an HTTP Transform API is refused (only http/https are valid
        # HTTP Location schemes; Qore connection schemes are never accepted from a server response)
        handler.configure("unstructuredhttp");
        {
            *string err;
            *string desc;
            try {
                getProvider(getClient()).doRequest({"schema": Schema, "file_data": Pdf});
            } catch (hash<ExceptionInfo> ex) {
                err = ex.err;
                desc = ex.desc;
            }
            assertEq("UNSTRUCTURED-EXTRACT-ERROR", err);
            assertRegex("another origin", desc);
        }
        assertEq(1, handler.getRequests().size());

        # Symmetrically, same-origin unstructured:// Location on an HTTPS Transform API is also refused
        {
            MockTransformHandler tls_handler();
            HttpServer tls_server(<HttpServerOptionInfo>{
                "logger": new Logger("transform-tls-mock", LoggerLevel::getLevelInfo()),
            });
            tls_server.setDefaultHandler("transform", tls_handler);
            int tls_port = tls_server.addListener(<HttpListenerOptionInfo>{
                "node": "127.0.0.1",
                "service": 0,
                "cert": new SSLCertificate(TestCertificates::CertPem),
                "key": new SSLPrivateKey(TestCertificates::KeyPem),
            }).port;
            on_exit tls_server.stop();
            string tls_origin = sprintf("https://127.0.0.1:%d", tls_port);
            tls_handler.setOrigin(tls_origin);
            UnstructuredRestClientIo tls_client({
                "url": sprintf("unstructured://127.0.0.1:%d", tls_port),
                "apikey": "mock-key",
                "ssl_verify_cert": False,
                "http_version": "1.1",
            });
            on_exit tls_client.close();
            # Positive control: standard https:// same-origin Location succeeds
            tls_handler.configure("absolute", 1);
            hash<auto> ok_rv = getProvider(tls_client).doRequest({"schema": Schema, "file_data": Pdf});
            assertEq("DEMO-001", ok_rv.data.invoice_number);
            assertEq(3, tls_handler.getRequests().size());
            # Negative test: Qore-internal unstructured:// Location is refused symmetrically with unstructuredhttp://
            tls_handler.configure("unstructured");
            *string err;
            *string desc;
            try {
                getProvider(tls_client).doRequest({"schema": Schema, "file_data": Pdf});
            } catch (hash<ExceptionInfo> ex) {
                err = ex.err;
                desc = ex.desc;
            }
            assertEq("UNSTRUCTURED-EXTRACT-ERROR", err);
            assertRegex("another origin", desc);
            assertEq(1, tls_handler.getRequests().size());
        }
    }

    #! The password and the query values of a job location or of the Transform API URL in an exception are masked
    maskedUrlTest() {
        # malformed locations
        foreach string mode in ("crlf", "scheme_relative") {
            handler.configure(mode);
            hash<ExceptionInfo> ex = getException(sub () {
                getProvider(getClient()).doRequest({"schema": Schema, "file_data": Pdf});
            });
            checkMasked(mode, "UNSTRUCTURED-EXTRACT-ERROR", "malformed job location", ex,
                (MockTransformHandler::LocPass, MockTransformHandler::LocSig), ("fake-user:<masked>@", "sig=<masked>"));
        }

        # a Transform API URL without an origin
        hash<ExceptionInfo> ex = getException(sub () {
            OriginClient::origin("fake-user:" + MockTransformHandler::LocPass + "@no-scheme/x?sig="
                + MockTransformHandler::LocSig);
        });
        checkMasked("no origin", "UNSTRUCTURED-EXTRACT-ERROR", "has no origin", ex,
            (MockTransformHandler::LocPass, MockTransformHandler::LocSig), ("fake-user:<masked>@", "sig=<masked>"));
        # a URL without a scheme has no origin
        foreach string url in ("fake-user@no-scheme/x", "no-scheme.example:8443/x", "fake-user:"
                + MockTransformHandler::LocPass + "@no-scheme.example:80/x") {
            assertThrows("UNSTRUCTURED-EXTRACT-ERROR", "has no origin", \OriginClient::origin(), (url,), url);
        }

        # the bound expires while the job runs: the message gives its location
        # Three virtual intervals leave time for the real POST before the clock advances.
        handler.configure("pending");
        TestClock clock();
        ex = getException(sub () {
            getProvider(getClient(clock)).doRequest({"schema": Schema, "file_data": Pdf, "max_wait": 180,
                "poll_interval": 60});
        });
        checkMasked("timeout", "UNSTRUCTURED-EXTRACT-TIMEOUT", "may still be running", ex, ("a%2Fb",),
            ("sig=<masked>",));
        assertEq(MockTransformHandler::JobPath, ex.arg.poll_url, "the argument has the location to follow the job");

        # a poll that the server does not answer within the bound: the message gives the location
        handler.configure("block_poll");
        {
            on_exit handler.releaseBlocked();
            ex = getException(sub () {
                getProvider(getClient()).doRequest({"schema": Schema, "file_data": Pdf, "max_wait": 4.5});
            });
        }
        checkMasked("poll timeout", "UNSTRUCTURED-EXTRACT-TIMEOUT", "may still be running", ex, ("a%2Fb",),
            ("sig=<masked>",));

        # a poll that fails without an error response: the message gives the location
        handler.configure("bad_poll");
        ex = getException(sub () {
            getProvider(getClient()).doRequest({"schema": Schema, "file_data": Pdf});
        });
        checkMasked("poll error", "UNSTRUCTURED-EXTRACT-POLL-ERROR", "polling the Transform job", ex, ("a%2Fb",),
            ("sig=<masked>",));
        assertEq(MockTransformHandler::JobPath, ex.arg.poll_url, "the argument has the location to follow the job");
    }

    #! The user information of the Transform API URL is not part of its origin: an absolute location on its origin is
    #! polled
    userInfoUrlTest() {
        # the origin of a URL with user information
        assertEq("http://127.0.0.1:8000", OriginClient::origin("http://fake-user:fake-pass-9001@127.0.0.1:8000/x"));
        assertEq("https://h.test:443", OriginClient::origin("unstructured://fake-user:fake-pass-9001@H.test/x"));
        assertEq("http://h.test:80", OriginClient::origin("unstructuredhttp://fake-user:fake-pass-9001@H.test/x"));
        assertEq("https://h.test:443", OriginClient::origin("https://h.test"));
        handler.configure("absolute", 1);
        UnstructuredRestClient::UnstructuredRestClientIo client({
            "url": replace(url, "http://", "http://fake-user:fake-pass-9001@"),
            "apikey": MockTransformHandler::ApiKey,
        });
        client.setSleeper(nothing sub (timeout delay) {});
        hash<auto> rv = getProvider(client).doRequest({"schema": Schema, "file_data": Pdf});
        assertEq("DEMO-001", rv.data.invoice_number);
        list<hash<auto>> reqs = handler.getRequests();
        assertEq(3, reqs.size());
        assertEq((MockTransformHandler::JobPath, MockTransformHandler::JobPath), map $1.path, reqs[1..]);
    }

    #! A job location with user information is refused, whether the Transform API URL has user information or not:
    #! it is not polled, and the message does not give its password
    userInfoLocationTest() {
        hash<string, UnstructuredRestClient::UnstructuredRestClientIo> clients = {
            "plain URL": getClient(),
            "URL with user information": new UnstructuredRestClient::UnstructuredRestClientIo({
                "url": replace(url, "http://", "http://fake-user:fake-pass-9001@"),
                "apikey": MockTransformHandler::ApiKey,
            }),
        };
        foreach hash<auto> i in (clients.pairIterator()) {
            i.value.setSleeper(nothing sub (timeout delay) {});
            handler.configure("userinfo_location");
            hash<ExceptionInfo> ex = getException(sub () {
                getProvider(i.value).doRequest({"schema": Schema, "file_data": Pdf});
            });
            checkMasked(i.key, "UNSTRUCTURED-EXTRACT-ERROR", "job location with credentials", ex,
                (MockTransformHandler::LocPass,), ());
            # the submission only: the location is not polled
            assertEq(1, handler.getRequests().size(), i.key);
        }
    }

    #! Returns the exception that a call throws
    private hash<ExceptionInfo> getException(code c) {
        try {
            c();
        } catch (hash<ExceptionInfo> ex) {
            return ex;
        }
        throw "TEST-ERROR", "no exception was thrown";
    }

    #! Checks the error and the message of an exception: no secret is in its message, and the masked forms are
    private checkMasked(string label, string err, string text, hash<ExceptionInfo> ex, list<string> secrets,
            list<string> masked) {
        assertEq(err, ex.err, label + ": " + ex.desc);
        assertNeq(-1, ex.desc.find(text), label + ": " + ex.desc);
        foreach string secret in (secrets) {
            assertEq(-1, ex.desc.find(secret), label + ": the message has no secret: " + ex.desc);
        }
        foreach string m in (masked) {
            assertNeq(-1, ex.desc.find(m), label + ": the message has " + m + ": " + ex.desc);
        }
    }

    warningsTest() {
        handler.configure("warnings");
        hash<auto> rv = getProvider(getClient()).doRequest({"schema": Schema, "file_data": Pdf});
        assertEq("completed_with_warnings", rv.status);
        assertEq(({"code": "low_confidence", "message": "page 2 was hard to read"},), rv.warnings);
        assertEq(({"page": 2, "code": "ocr_failed", "message": "unreadable"},), rv.failed_pages);
        assertEq({"invoice_number": "DEMO-001", "total": 10.5}, rv.data);
        assertEq(2, rv.documents.size());
        assertEq({"invoice_number": "DEMO-002", "total": 20.5}, rv.documents[1].data);
        assertNothing(rv.documents[1].field_metadata);
    }

    errorMappingTest() {
        hash<string, list<string>> cases = {
            "invalid_schema": ("UNSTRUCTURED-INVALID-SCHEMA", "invalid_schema"),
            "invalid_input": ("UNSTRUCTURED-INVALID-REQUEST", "invalid_input"),
            "balance": ("UNSTRUCTURED-INSUFFICIENT-BALANCE", "insufficient_balance"),
            "quota": ("UNSTRUCTURED-QUOTA-EXCEEDED", "quota_exceeded"),
        };
        AbstractDataProvider dp = getProvider(getClient());
        foreach hash<auto> c in (cases.pairIterator()) {
            handler.configure(c.key);
            try {
                dp.doRequest({"schema": Schema, "file_data": Pdf});
                assertTrue(False, c.key + ": no exception");
            } catch (hash<ExceptionInfo> ex) {
                assertEq(c.value[0], ex.err, c.key);
                assertEq(c.value[1], ex.arg.code, c.key);
                assertRegex(c.value[1], ex.desc, c.key);
                assertEq(ex.arg.body.message, ex.arg.message, c.key);
                # the document is not repeated in the exception
                assertNothing(ex.arg.request_body, c.key);
            }
        }
        handler.configure("balance");
        try {
            dp.doRequest({"schema": Schema, "file_data": Pdf});
        } catch (hash<ExceptionInfo> ex) {
            assertEq(402, ex.arg.status_code);
            assertEq(1.5, ex.arg.body.balance_usd);
        }
        # a 403 that is not a quota error is the REST error
        handler.configure("forbidden");
        assertThrows("REST-RESPONSE-ERROR", \dp.doRequest(), {"schema": Schema, "file_data": Pdf});
        # and an invalid key too
        AbstractDataProvider bad_key = new UnstructuredDataProvider::UnstructuredExtractDataProvider(new UnstructuredRestClient::UnstructuredRestClientIo({"url": url,
            "apikey": "wrong"}));
        assertThrows("REST-RESPONSE-ERROR", \bad_key.doRequest(), {"schema": Schema, "file_data": Pdf});
    }

    failedJobTest() {
        handler.configure("failed", 1);
        try {
            getProvider(getClient()).doRequest({"schema": Schema, "file_data": Pdf});
            assertTrue(False, "no exception");
        } catch (hash<ExceptionInfo> ex) {
            assertEq("UNSTRUCTURED-EXTRACT-FAILED", ex.err);
            assertEq("failed", ex.arg.status);
            assertEq({"code": "internal_error", "message": "boom"}, ex.arg.error);
            assertEq("job-8146", ex.arg.job_id);
            assertEq(MockTransformHandler::JobPath, ex.arg.poll_url);
        }
    }

    badOptionTest() {
        handler.configure("sync");
        AbstractDataProvider dp = getProvider(getClient());
        UnstructuredRestClient::UnstructuredRestClientIo client = getClient();
        # no document source, and two
        assertThrows("UNSTRUCTURED-EXTRACT-ERROR", "exactly one", \dp.doRequest(), {"schema": Schema});
        assertThrows("UNSTRUCTURED-EXTRACT-ERROR", "exactly one", \dp.doRequest(), {"schema": Schema,
            "file_data": Pdf, "parse_id": "p"});
        assertThrows("UNSTRUCTURED-EXTRACT-ERROR", "exactly one", \dp.doRequest(), {"schema": Schema,
            "file_data": Pdf, "file_path": "/nonexistent-8146.pdf"});
        # no schema
        assertThrows("UNSTRUCTURED-EXTRACT-ERROR", "schema", \client.extractData(), {"file_data": Pdf});
        # a schema that is not a JSON object
        assertThrows("UNSTRUCTURED-EXTRACT-ERROR", "not valid JSON", \dp.doRequest(), {"schema": "{not json",
            "file_data": Pdf});
        assertThrows("UNSTRUCTURED-EXTRACT-ERROR", "JSON Schema object", \dp.doRequest(), {"schema": "[1, 2]",
            "file_data": Pdf});
        assertThrows("UNSTRUCTURED-EXTRACT-ERROR", "JSON Schema object", \dp.doRequest(), {"schema": 1,
            "file_data": Pdf});
        # an unknown profile
        assertThrows("UNSTRUCTURED-EXTRACT-ERROR", "unknown extraction profile", \client.extractData(),
            {"schema": Schema, "file_data": Pdf, "profile": "fast"});
        # a bound that is not positive
        assertThrows("UNSTRUCTURED-EXTRACT-ERROR", "max_wait", \dp.doRequest(), {"schema": Schema,
            "file_data": Pdf, "max_wait": 0});
        assertThrows("UNSTRUCTURED-EXTRACT-ERROR", "poll_interval", \dp.doRequest(), {"schema": Schema,
            "file_data": Pdf, "poll_interval": -1});
        # an unknown field of the client's request
        assertThrows("UNSTRUCTURED-EXTRACT-ERROR", "unknown", \client.extractData(), {"schema": Schema,
            "file_data": Pdf, "pages": "1-2"});
        # a schema and a prompt over the API's limit
        string big = strmul("x", UnstructuredRestClient::UnstructuredRestClientIo::ExtractMaxTextSize + 1);
        assertThrows("UNSTRUCTURED-EXTRACT-ERROR", "at most", \client.extractData(), {"schema": {"description": big},
            "file_data": Pdf});
        assertThrows("UNSTRUCTURED-EXTRACT-ERROR", "at most", \client.extractData(), {"schema": Schema,
            "file_data": Pdf, "prompt": big});
        # nothing was sent
        assertEq((), handler.getRequests());
    }

    pollTimeoutTest() {
        # the job never ends; the clock advances only when the client sleeps, so the timeout is deterministic
        handler.configure("pending");
        TestClock clock();
        UnstructuredRestClient::UnstructuredRestClientIo client = getClient(clock);
        try {
            getProvider(client).doRequest({"schema": Schema, "file_data": Pdf, "max_wait": 10,
                "poll_interval": 1});
            assertTrue(False, "no exception");
        } catch (hash<ExceptionInfo> ex) {
            assertEq("UNSTRUCTURED-EXTRACT-TIMEOUT", ex.err);
            assertEq("job-8146", ex.arg.job_id);
            assertEq(MockTransformHandler::JobPath, ex.arg.poll_url);
            assertEq("processing", ex.arg.last_status);
        }
        list<hash<auto>> reqs = handler.getRequests();
        # the bound less the margin
        assertEq("wait=5", reqs[0].headers.prefer);
        # one poll at each second of the bound
        assertEq(10, (select reqs, $1.method == "GET").size());
        assertEq(10, clock.sleeps.size());
        assertEq(10000, foldl $1 + $2, clock.sleeps);
    }

    blockedRequestTest() {
        # the connection is made before the bounded request, as the time to make it counts for the bound too
        UnstructuredRestClient::UnstructuredRestClientIo client = getClient();
        handler.configure("sync");
        assertEq("DEMO-001", getProvider(client).doRequest({"schema": Schema, "file_data": Pdf}).data.invoice_number);
        # the submission is not answered within the bound, which is so short that no wait is asked for
        handler.configure("block");
        on_exit handler.releaseBlocked();
        assertThrows("UNSTRUCTURED-EXTRACT-TIMEOUT", \getProvider(client).doRequest(), {"schema": Schema,
            "file_data": Pdf, "max_wait": 4.5});
        # the client can give up before the server has recorded the request
        handler.waitReceived();
        hash<auto> req = handler.getRequests()[0];
        # the server was asked to answer at once
        assertEq("wait=0", req.headers.prefer);
    }

    transientPollTest() {
        # a 502 and a 503 while the job runs are polled again, and the job's result is returned
        handler.configure("transient", 0);
        TestClock clock();
        hash<auto> rv = getProvider(getClient(clock)).doRequest({"schema": Schema, "file_data": Pdf,
            "max_wait": 120, "poll_interval": 3});
        assertEq("DEMO-001", rv.data.invoice_number);
        list<hash<auto>> reqs = handler.getRequests();
        assertEq(4, reqs.size());
        assertEq((MockTransformHandler::JobPath, MockTransformHandler::JobPath, MockTransformHandler::JobPath),
            map $1.path, reqs[1..]);
        # each retry waits the poll interval
        assertEq((3000, 3000), clock.sleeps);
    }

    unavailablePollTest() {
        # the polls fail with 503 until the bound expires: the error has the job, so it can be followed
        handler.configure("unavailable");
        TestClock clock();
        try {
            getProvider(getClient(clock)).doRequest({"schema": Schema, "file_data": Pdf, "max_wait": 20,
                "poll_interval": 5});
            assertTrue(False, "no exception");
        } catch (hash<ExceptionInfo> ex) {
            assertEq("UNSTRUCTURED-EXTRACT-TIMEOUT", ex.err);
            assertEq("job-8146", ex.arg.job_id);
            assertEq(MockTransformHandler::JobPath, ex.arg.poll_url);
            assertEq(503, ex.arg.last_error.status_code);
            assertEq("authorization_unavailable", ex.arg.last_error.code);
            assertRegex("HTTP 503", ex.desc);
        }
        # one poll at each interval of the bound
        assertEq(4, (select handler.getRequests(), $1.method == "GET").size());
        assertEq((5000, 5000, 5000, 5000), clock.sleeps);
    }

    finalPollErrorTest() {
        # 410: the result expired; final, and the error has the job
        hash<string, list<auto>> cases = {
            "expired": ("UNSTRUCTURED-EXTRACT-RESULT-EXPIRED", 410, "result_expired"),
            "forbidden_poll": ("UNSTRUCTURED-EXTRACT-POLL-ERROR", 403, "forbidden"),
        };
        foreach hash<auto> c in (cases.pairIterator()) {
            handler.configure(c.key);
            TestClock clock();
            try {
                getProvider(getClient(clock)).doRequest({"schema": Schema, "file_data": Pdf});
                assertTrue(False, c.key + ": no exception");
            } catch (hash<ExceptionInfo> ex) {
                assertEq(c.value[0], ex.err, c.key);
                assertEq(c.value[1], ex.arg.status_code, c.key);
                assertEq(c.value[2], ex.arg.code, c.key);
                assertEq("job-8146", ex.arg.job_id, c.key);
                assertEq(MockTransformHandler::JobPath, ex.arg.poll_url, c.key);
            }
            # not polled again
            assertEq(1, (select handler.getRequests(), $1.method == "GET").size(), c.key);
            assertEq((), clock.sleeps, c.key);
        }
    }

    resultAtDeadlineTest() {
        # the completed job is fetched by a poll that ends after the bound: its result is returned
        TestClock clock();
        handler.configure("async", 1, sub (int n) {
            if (n == 2) {
                clock.now += 10m;
            }
        });
        hash<auto> rv = getProvider(getClient(clock)).doRequest({"schema": Schema, "file_data": Pdf,
            "max_wait": 60, "poll_interval": 1});
        assertEq("DEMO-001", rv.data.invoice_number);
        assertEq(3, handler.getRequests().size());

        # a job that is still running when the bound expires is a timeout
        TestClock clock2();
        handler.configure("pending", 0, sub (int n) {
            if (n == 2) {
                clock2.now += 10m;
            }
        });
        assertThrows("UNSTRUCTURED-EXTRACT-TIMEOUT", \getProvider(getClient(clock2)).doRequest(),
            {"schema": Schema, "file_data": Pdf, "max_wait": 60, "poll_interval": 1});
        assertEq(2, (select handler.getRequests(), $1.method == "GET").size());
    }

    preferWaitTest() {
        # the time to upload the document at the assumed rate is kept back from the server's wait
        assertEq(895, UnstructuredRestClient::UnstructuredRestClientIo::getExtractPreferWait(15 * 60 * 1000, 100));
        assertEq(795, UnstructuredRestClient::UnstructuredRestClientIo::getExtractPreferWait(15 * 60 * 1000,
            100 * 1024 * 1024));
        assertEq(900, UnstructuredRestClient::UnstructuredRestClientIo::getExtractPreferWait(60 * 60 * 1000, 0));
        assertEq(0, UnstructuredRestClient::UnstructuredRestClientIo::getExtractPreferWait(10 * 1000,
            10 * 1024 * 1024));

        # on the wire: a 3 MiB document leaves 3 more seconds of the default bound
        handler.configure("sync");
        getProvider(getClient()).doRequest({"schema": Schema,
            "file_data": Pdf + binary(strmul(" ", 3 * 1024 * 1024))});
        assertEq("wait=892", handler.getRequests()[0].headers.prefer);
    }

    #! A request whose values are all strings is a hash of strings; the action adds values of other types to it
    stringRequestTest() {
        string path = tmp.path + "/strings-8146.pdf";
        File f();
        f.open2(path, O_CREAT | O_WRONLY | O_TRUNC);
        f.write(Pdf);
        f.close();
        handler.configure("sync");
        AbstractDataProvider dp = getProvider(getClient());
        hash<string, string> req = {"schema": SchemaString, "file_path": path};
        assertEq("DEMO-001", dp.doRequest(req).data.invoice_number);
        # with the bound added afterwards to a hash of other types
        hash<auto!> req2 = {"schema": SchemaString, "file_path": path};
        req2.max_wait = 240.0;
        assertEq("DEMO-001", dp.doRequest(req2).data.invoice_number);
        list<hash<auto>> reqs = handler.getRequests();
        assertEq(2, reqs.size());
        assertEq(Pdf, binary(getParts(reqs[0]).input.body));
        assertEq("wait=235", reqs[1].headers.prefer);
    }

    #! Runs examples/unstructured-extract.qr against the mock with the given options; returns the exit code and output
    private hash<auto> runExample(list<string> args) {
        string root = get_script_dir() + "/../../../..";
        # the example uses the modules of this source tree; the module directories of the test run stay after them,
        # as they hold the binary modules (json, ...) of a build that is not installed
        string module_dir = root + "/qlib";
        if (ENV.QORE_MODULE_DIR) {
            module_dir += ":" + ENV.QORE_MODULE_DIR;
        }
        # exec keeps the published shell PID for the client process.
        string pid_file = tmp.path + "/example.pid";
        on_exit unlink(pid_file);
        string cmd = sprintf("echo $$ > %s && QORE_MODULE_DIR=%s exec %s %s", shellQuote(pid_file), shellQuote(module_dir),
            shellQuote(TestInterpreter::qore_interpreter()), shellQuote(root + "/examples/unstructured-extract.qr"));
        foreach string arg in (args) {
            cmd += " " + shellQuote(arg);
        }
        int rc;
        string output = backquote(cmd + " 2>&1", \rc);
        return {"rc": rc, "output": output};
    }

    private static string shellQuote(string str) {
        return "'" + replace(str, "'", "'\\''") + "'";
    }

    #! The example with a schema file and a float bound: its request starts as a hash of strings (qore#8146)
    exampleTest() {
        string doc = tmp.path + "/example-8146.pdf";
        string schema = tmp.path + "/example-8146-schema.json";
        File f();
        f.open2(doc, O_CREAT | O_WRONLY | O_TRUNC);
        f.write(Pdf);
        f.close();
        f.open2(schema, O_CREAT | O_WRONLY | O_TRUNC);
        f.write(SchemaString);
        f.close();

        foreach list<string> wait in ((), ("-w", "60.5"), ("-w", "240")) {
            handler.configure("sync");
            hash<auto> rv = runExample(("-k", MockTransformHandler::ApiKey, "-u", url, "-s", schema) + wait
                + (doc,));
            assertEq(0, rv.rc, rv.output);
            assertTrue(rv.output =~ /^status: completed$/m, rv.output);
            assertRegex("\"invoice_number\": \"DEMO-001\"", rv.output, rv.output);
            list<hash<auto>> reqs = handler.getRequests();
            assertEq(1, reqs.size(), rv.output);
            hash<string, hash<auto>> parts = getParts(reqs[0]);
            assertEq(Pdf, binary(parts.input.body));
            assertEq(parse_json(SchemaString), parse_json(parts.schema.body.toString()));
        }

        # the bound is passed on even when it is 0, and the action refuses it before a request
        handler.configure("sync");
        hash<auto> rv = runExample(("-k", MockTransformHandler::ApiKey, "-u", url, "-s", schema, "-w", "0", doc));
        assertEq(1, rv.rc, rv.output);
        assertRegex("UNSTRUCTURED-EXTRACT-ERROR: 'max_wait' must be a positive number of seconds", rv.output,
            rv.output);
        assertEq(0, handler.getRequests().size());
    }

    #! max_wait and poll_interval are seconds, as an int or a float, through the action
    waitOptionTypesTest() {
        # max_wait, poll_interval, the Prefer wait and the sleep between polls
        list<list<auto>> cases = (
            (30, 2, "wait=25", 2000),
            (30.5, 2.5, "wait=25", 2500),
            (60.0, 1, "wait=55", 1000),
            (45, 0.25, "wait=40", 250),
            # numeric strings are accepted as well
            ("20", "3", "wait=15", 3000),
        );
        foreach list<auto> c in (cases) {
            handler.configure("async", 1);
            TestClock clock();
            hash<auto> rv = getProvider(getClient(clock)).doRequest({"schema": Schema, "file_data": Pdf,
                "max_wait": c[0], "poll_interval": c[1]});
            string label = sprintf("max_wait %y, poll_interval %y", c[0], c[1]);
            assertEq("DEMO-001", rv.data.invoice_number, label);
            assertEq(c[2], handler.getRequests()[0].headers.prefer, label);
            assertEq((c[3],), clock.sleeps, label);
        }
        # not a number
        AbstractDataProvider dp = getProvider(getClient());
        assertThrows("TYPE-VALUE-ERROR", "max_wait", \dp.doRequest(), {"schema": Schema, "file_data": Pdf,
            "max_wait": "soon"});
    }

    #! The client takes timeouts: milliseconds as an int, or a relative date
    clientWaitOptionTypesTest() {
        list<list<auto>> cases = (
            (30000, 2500, "wait=25", 2500),
            (30s, 2500ms, "wait=25", 2500),
            (2m, 1, "wait=115", 1),
        );
        foreach list<auto> c in (cases) {
            handler.configure("async", 1);
            TestClock clock();
            hash<auto> rv = getClient(clock).extractData({"schema": Schema, "file_data": Pdf},
                {"max_wait": c[0], "poll_interval": c[1]});
            string label = sprintf("max_wait %y, poll_interval %y", c[0], c[1]);
            assertEq("DEMO-001", rv.extracted_data[0].data.invoice_number, label);
            assertEq(c[2], handler.getRequests()[0].headers.prefer, label);
            assertEq((c[3],), clock.sleeps, label);
        }
    }

    regularFileTest() {
        handler.configure("sync");
        AbstractDataProvider dp = getProvider(getClient());
        list<string> paths = (tmp.path,);
        string fifo = tmp.path + "/fifo-8146";
        assertEq(0, mkfifo(fifo));
        paths += fifo;
        if (is_readable("/dev/zero")) {
            paths += "/dev/zero";
        }
        foreach string path in (paths) {
            assertThrows("UNSTRUCTURED-EXTRACT-ERROR", "not a regular file", \dp.doRequest(), {"schema": Schema,
                "file_path": path}, path);
        }
        # nothing was read or sent
        assertEq((), handler.getRequests());
    }

    cancelTest(bool parse = False) {
        # the thread waits between polls; the interval is far longer than the test
        handler.configure("pending");
        Queue result();
        UnstructuredRestClient::UnstructuredRestClientIo client({"url": url, "apikey": MockTransformHandler::ApiKey});
        int tid = background sub () {
            try {
                if (parse) {
                    client.parseData({"file_id": "f1"}, {"poll_interval": 1h, "max_wait": 2h});
                } else {
                    client.extractData({"schema": Schema, "file_data": Pdf}, {"poll_interval": 1h, "max_wait": 2h});
                }
                result.push("ok");
            } catch (hash<ExceptionInfo> ex) {
                result.push(ex.err);
            }
        }();
        # the submission and the first poll
        handler.waitReceived();
        handler.waitReceived();
        cancel_thread(tid);
        assertEq("THREAD-CANCELLED", result.get(1m));
        assertEq(2, handler.getRequests().size());
    }

    sandboxTest() {
        string path = tmp.path + "/secret-8146.pdf";
        File f();
        f.open2(path, O_CREAT | O_WRONLY | O_TRUNC);
        f.write(Pdf);
        f.close();
        hash<auto> req = {"schema": Schema, "file_path": path};
        handler.configure("sync");
        foreach string kind in ("nofs", "sandbox") {
            string err = kind == "nofs" ? "PERMISSION-DENIED" : "FILESYSTEM-ACCESS-DENIED";
            Program p = getProgram(kind);
            assertEq(err, p.callFunction("direct", url, req), kind + " direct");
            AbstractDataProvider dp = getProvider(getClient());
            assertEq(err, p.callFunction("lent", dp, req), kind + " lent");
            if (kind == "nofs") {
                # inline data is not a path (the sandbox also denies the network by default)
                assertEq("ok", p.callFunction("lent", dp, {"schema": Schema, "file_data": Pdf}), kind + " inline");
            }
        }
        # only the request with inline data was sent
        assertEq(1, handler.getRequests().size());
        # an unrestricted caller reads the file
        assertEq("ok", getProgram("unrestricted").callFunction("direct", url, req));
        assertEq(2, handler.getRequests().size());
        assertEq(Pdf, binary(getParts(handler.getRequests()[1]).input.body));
    }

    private Program getProgram(string kind) {
        Program p;
        switch (kind) {
            case "nofs":
                p = new Program(PO_NEW_STYLE | PO_NO_FILESYSTEM);
                break;
            case "sandbox": {
                SandboxManager sm();
                sm.setFilesystemDefaultPolicy(False);
                p = new Program(PO_NEW_STYLE);
                p.setSandboxManager(sm);
                break;
            }
            default:
                p = new Program(PO_NEW_STYLE);
                break;
        }
        p.parse(Source, kind);
        return p;
    }
}
