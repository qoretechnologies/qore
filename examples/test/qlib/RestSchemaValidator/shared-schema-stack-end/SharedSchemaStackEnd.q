#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# run by shared-schema-stack-end.qtest: calls that end as the stack of their caller is used up

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../../qlib"
%requires DataProvider
%requires RestSchemaValidator
%requires OpenApi3
%requires Swagger

#! the callers of each call: each has another frame, so that the end of the stack is met in other places of the call
const Callers = 16;

#! the depths that are tried for each caller, up to the last one at which an empty call fits
const Depths = 25;

#! more than the depth at which the largest stack ends
const MaxDepth = 1000000;

#! the difference of the last depths of two callers is usually smaller
const Near = 30;

const Thing = {"type": "object", "properties": {
    "id": {"type": "string", "readOnly": True},
    "name": {"type": "string"},
}};

const SwaggerDoc = {
    "swagger": "2.0",
    "info": {"title": "Things", "version": "1"},
    "definitions": {"Thing": Thing},
    "paths": {"/things": {"get": {"responses": {"200": {
        "description": "a thing", "schema": {"$ref": "#/definitions/Thing"},
    }}}}},
};

const OpenApi3Doc = {
    "openapi": "3.0.3",
    "info": {"title": "Things", "version": "1"},
    "servers": ({"url": "https://things.example.com/v1"},),
    "components": {"schemas": {"Thing": Thing}},
    "paths": {"/things": {"get": {"responses": {"200": {
        "description": "a thing",
        "content": {"application/json": {"schema": {"$ref": "#/components/schemas/Thing"}}},
    }}}}},
};

auto sub nest(int depth, code f) {
    return depth ? nest(depth - 1, f) : f();
}

#! each caller adds other frames below the call: up to three of each of four sizes
auto sub shift(int caller, int depth, code f) {
    int frames = caller % 4;
    switch (caller / 4) {
        case 0: return shift_plain(frames, depth, f);
        case 1: return shift_list(frames, depth, f);
        case 2: return shift_call(frames, depth, f);
        default: return shift_iterator(frames, depth, f);
    }
}

auto sub shift_plain(int frames, int depth, code f) {
    return frames ? shift_plain(frames - 1, depth, f) : nest(depth, f);
}

auto sub shift_list(int frames, int depth, code f) {
    list<int> l = (frames, depth, 3);
    int a = l[0];
    int b = l[1];
    int c = a + b;
    return a ? shift_list(c - b - 1, b, f) : nest(b, f);
}

auto sub shift_call(int frames, int depth, code f) {
    return frames ? call_function(\shift_call(), frames - 1, depth, f) : nest(depth, f);
}

auto sub shift_iterator(int frames, int depth, code f) {
    return (map frames ? shift_iterator(frames - 1, depth, f) : nest(depth, f), (1,))[0];
}

#! returns True if the call ended normally, and False if the stack was used up
bool sub fits(int caller, int depth, code f) {
    try {
        shift(caller, depth, f);
        return True;
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != "STACK-LIMIT-EXCEEDED") {
            rethrow;
        }
        return False;
    }
}

#! returns a schema and a call that reads it, or that builds its types
hash<auto> sub get_call(string name) {
    SwaggerSchema s2("", SwaggerDoc);
    OpenApi3Schema s3("", OpenApi3Doc);
    object so = s3.getSchemaObjectAt("#/components/schemas/Thing");
    AbstractDataProviderType response = s2.definitions.Thing.getDataType();
    hash<string, hash<auto>> calls = {
        "Swagger type": {"schema": s2, "call": auto sub () { return s2.getType("/own", "integer"); }},
        "Swagger response type": {"schema": s2, "call": auto sub () { return s2.getResponseDataType(response); }},
        "OpenAPI 3 type": {"schema": s3, "call": auto sub () { return s3.getType("/own", "integer"); }},
        "field": {"schema": s3, "call": auto sub () { return so.getField("/own", "name"); }},
        "data type": {"schema": s3, "call": auto sub () { return so.getDataType(); }},
        "publication": {"schema": s2, "call": auto sub () { return s2.runPublication(int sub () { return 1; }); }},
        "type build": {"schema": s2, "call": auto sub () {
            return s2.runTypeBuild(*AbstractDataProviderType sub () { return NOTHING; });
        }},
    };
    hash<auto> rv = calls{name};
    # the types are in the caches
    rv.call();
    return rv;
}

#! the lock and the record that the last call of a thread left
hashdecl Left {
    int lock = 0;
    int record = 0;
    int ends = 0;
}

#! the depth at which an empty call fitted for the last caller
our int last_depth = 0;

#! the schemas whose lock a call left held: another thread cannot destroy them
our list<hash<auto>> kept = ();

sub run_caller(string name, int caller, reference<hash<Left>> left) {
    hash<auto> h = get_call(name);
    code empty = auto sub () { return NOTHING; };
    # the last depth differs little from the one of the caller before
    int depth = 0;
    int limit = MaxDepth;
    if (last_depth > Near && fits(caller, last_depth - Near, empty) && !fits(caller, last_depth + Near, empty)) {
        depth = last_depth - Near;
        limit = last_depth + Near;
    }
    while (depth < limit) {
        int mid = (depth + limit + 1) / 2;
        if (fits(caller, mid, empty)) {
            depth = mid;
        } else {
            limit = mid - 1;
        }
    }
    last_depth = depth;
    for (int i = max(0, depth - Depths); i <= depth; ++i) {
        if (!fits(caller, i, h.call)) {
            ++left.ends;
        }
        bool lock = h.schema.isTypeBuildActive();
        bool record = DataProvider::holdsSchemaLock();
        if (lock) {
            ++left.lock;
        }
        if (record) {
            ++left.record;
        }
        if (lock || record) {
            # the lock is released, with an error on stderr, when the thread ends
            kept += h;
            return;
        }
    }
}

foreach string name in (("Swagger type", "Swagger response type", "OpenAPI 3 type", "field", "data type", "publication",
    "type build")) {
    hash<Left> left();
    for (int caller = 0; caller < Callers; ++caller) {
        Queue done();
        background sub () {
            hash<Left> l();
            *hash<ExceptionInfo> err;
            try {
                run_caller(name, caller, \l);
            } catch (hash<ExceptionInfo> ex) {
                err = ex;
            }
            done.push({"left": l, "err": err ? err.err + ": " + err.desc : NOTHING});
        }();
        hash<auto> r = done.get();
        if (r.err) {
            printf("%s: %s\n", name, r.err);
        }
        left.lock += r.left.lock;
        left.record += r.left.record;
        left.ends += r.left.ends;
    }
    printf("%s: %s, lock left by %d callers, record left by %d\n", name,
        left.ends >= Callers ? "the stack ended in the call" : "NOT TESTED", left.lock, left.record);
}
