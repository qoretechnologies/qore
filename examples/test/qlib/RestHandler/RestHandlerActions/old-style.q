# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# a REST class in code without %modern, where a method without a declared return type can return any value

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
}

RestHandler handler();
handler.addClass(new OldStyleRestClass());
foreach string path in (("old", "old/untyped", "old?action=untyped", "old/hash", "old/string", "old?action=string")) {
    try {
        printf("%s: %s\n", path, handler.handleExternalRequest("GET", path));
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s %d\n", path, ex.err, ex.arg);
    }
}
