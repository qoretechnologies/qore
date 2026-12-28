# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# a REST class in code without %modern, where a method without a declared return type can return any value and a method
# can be called with more arguments than it declares

%new-style
%enable-all-warnings

%requires HttpServer
%requires RestHandler

class OldStyleRestClass inherits AbstractRestClass {
    string name() {
        return "old";
    }

    get(hash cx, any ah) {
        return RestHandler::makeResponse(200, "plain");
    }

    getUntyped(hash cx, any ah) {
        return RestHandler::makeResponse(200, "untyped");
    }

    hash getHash(hash cx, any ah) {
        return {"code": 200, "body": "hash"};
    }

    string getString(hash cx, any ah) {
        return "string";
    }

    # called also with the arguments of a request, which are ignored
    hash getNone() {
        return RestHandler::makeResponse(200, "none");
    }

    getNoneUntyped() {
        return RestHandler::makeResponse(200, "none untyped");
    }

    static hash getStaticNone() {
        return RestHandler::makeResponse(200, "static none");
    }

    hash getContext(hash cx) {
        return RestHandler::makeResponse(200, "context");
    }

    getUntypedParams(cx, ah) {
        return RestHandler::makeResponse(200, "untyped params");
    }

    hash getAll() {
        return RestHandler::makeResponse(200, "all " + elements argv);
    }

    # can never be called with the context
    hash getNumber(int i) {
        return RestHandler::makeResponse(200, "number");
    }
}

RestHandler handler();
handler.addClass(new OldStyleRestClass());
foreach string path in (("old", "old/untyped", "old?action=untyped", "old/hash", "old/string", "old?action=string",
    "old/none", "old/none?a=1", "old?action=none", "old/noneUntyped", "old?action=noneUntyped", "old/staticNone",
    "old?action=staticNone", "old/context", "old?action=context", "old/untypedParams", "old?action=untypedParams",
    "old?action=all", "old/number", "old?action=number")) {
    try {
        printf("%s: %s\n", path, handler.handleExternalRequest("GET", path));
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s %d\n", path, ex.err, ex.arg);
    }
}
