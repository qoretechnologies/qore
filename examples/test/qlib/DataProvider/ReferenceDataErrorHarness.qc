# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

%modern
%requires HttpServerUtil
%requires HttpServer
%requires DataProvider
%requires QUnit
%requires json
%requires ../../TestConnectionCount.qm

class ReferenceReplies inherits AbstractHttpRequestHandler {
    public {
        Queue paths();
    }
    private {
        int status;
        auto initial;
    }

    constructor(int code, auto first_page) {
        status = code;
        initial = first_page;
    }

    hash handleRequest(hash cx, hash hdr, *data body) {
        if (TestConnectionCount::foreignTcpRequest(cx)) {
            return <HttpResponseInfo>{"code": 404};
        }
        paths.push(cx.raw_path);
        if (exists initial) {
            auto page = remove initial;
            return makeResponse(200, make_json(page), {"Content-Type": "application/json"});
        }
        return makeResponse(status, make_json({"message": "fixture refusal", "error": "fixture refusal"}),
            {"Content-Type": "application/json"});
    }
}

#! Include in a module's own qtest and register rows in its constructor before main().
# The factory takes the server URL and must pin every request to that URL. Use a fresh
# client for each outcome so a cached empty response cannot hide a request failure.
class ReferenceDataErrorHarness inherits QUnit::Test {
    constructor(string name) : Test(name, "1.0", \ARGV) {
    }

    registerReference(string name, code factory, string kind, auto empty_page, *hash<auto> options,
            auto first_page, *string next_query) {
        addTestCase(name + " refused", sub () {
            check(factory, kind, options, 403);
        });
        addTestCase(name + " safe", sub () {
            check(factory, kind, options, 403, NOTHING, NOTHING, True);
        });
        addTestCase(name + " empty", sub () {
            check(factory, kind, options, 200, empty_page);
        });
        if (exists first_page) {
            addTestCase(name + " later page", sub () {
                check(factory, kind, options, 500, first_page, next_query);
            });
        }
    }

    private check(code factory, string kind, *hash<auto> options, int status, auto page,
            *string next_query, bool safe = False) {
        ReferenceReplies replies(status, page);
        HttpServer server(<HttpServerOptionInfo>{});
        on_exit server.stop();
        server.setDefaultHandler("references", replies);
        int port = server.addListener(<HttpListenerOptionInfo>{"node": "127.0.0.1", "service": 0}).port;
        AbstractDataProvider provider = factory("http://127.0.0.1:" + port);
        if (safe) {
            assertNothing(provider.getReferenceDataSafe(kind, options));
        } else if (status == 200) {
            auto result = provider.getReferenceData(kind, options);
            assertTrue(!exists result || (result.typeCode() == NT_LIST && !result.size()));
        } else {
            *hash<ExceptionInfo> failure;
            try {
                provider.getReferenceData(kind, options);
            } catch (hash<ExceptionInfo> ex) {
                failure = ex;
            }
            assertEq("REFERENCE-DATA-ERROR", failure.err);
            assertRegex("HTTP " + status, failure.desc);
            assertTrue(sprintf("%y %y", failure.desc, failure.arg).find("fixture refusal") >= 0);
        }
        assertEq(status == 500 ? 2 : 1, replies.paths.size());
        if (next_query) {
            replies.paths.get();
            assertTrue(replies.paths.get().find(next_query) >= 0);
        }
    }
}
