#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o. SPDX-License-Identifier: MIT

%modern
%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%requires OpenApi3
%requires Swagger
%requires json

const T = 1726733382;
hash<auto> seconds = {"type": "integer", "format": "unix-time"};
hash<auto> record = {"type": "object", "properties": {"t": seconds}};
hash<auto> defs = {
    "Object": record + {"example": {"t": T}},
    "Nested": {"type": "object", "properties": {"o": record}, "example": {"o": {"t": T}}},
    "Records": {"type": "array", "items": record, "example": ({"t": T},)},
    "Extra": {"type": "object", "additionalProperties": seconds, "example": {"k": T}},
    "Both": {"allOf": (record, {"type": "object", "properties": {"u": seconds}}), "example": {"t": T, "u": T + 1}},
    "Day": {"type": "string", "format": "date"},
    "Timestamp": {"type": "string", "format": "date-time"},
    "Seconds": seconds,
    "Choice": {"type": "integer", "format": "unix-time", "enum": (1726733382,)},
    "Default": {"type": "integer", "format": "unix-time", "default": 1234567890},
    "Offset": {"type": "string", "format": "date-time", "example": "2024-01-02T03:04:05+05:00"},
};
hash<auto> base = {"info": {"title": "Times", "version": "1"}, "paths": {}};
hash<auto> ref = {"type": "object", "example": {"t": T}};
OpenApi3Schema api = OpenApi3Loader::fromString(make_json(base + {
    "openapi": "3.1.0", "components": {"schemas": defs + {
        "Ref": ref + {"properties": {"t": {"$ref": "#/components/schemas/Seconds"}}},
        "Array": {"type": "array", "items": seconds, "example": (T, T + 1)},
        "Matrix": {"type": "array", "items": {"type": "array", "items": seconds}, "example": ((T, T + 1),)},
        "One": {"oneOf": (seconds, {"type": "boolean"}), "example": T},
        "Any": {"anyOf": (seconds, {"type": "boolean"}), "example": T},
    }},
}), True);
Swagger::SwaggerSchema sw = Swagger::SwaggerLoader::fromString(make_json(base + {
    "swagger": "2.0", "definitions": defs + {
        "Ref": ref + {"properties": {"t": {"$ref": "#/definitions/Seconds"}}},
    },
    "paths": {"/x": {"get": {"parameters": (seconds + {"name": "t", "in": "query"},),
        "responses": {"200": {"description": "ok"}}}}},
}), True);
list<auto> nested = ();
list<auto> results = ();
foreach hash<auto> s in ((api.components.schemas, sw.definitions)) {
    hash<auto> rows = {};
    foreach string key in (("Object", "Nested", "Records", "Extra", "Both", "Ref")) {
        rows{key} = s{key}.getExampleValue();
    }
    push nested, rows;
    push results, (s.Seconds.getExampleValue(), s.Choice.getExampleValue(), s.Default.getExampleValue(),
        s.Day.getExampleValue().getEpochSeconds(), s.Timestamp.getExampleValue().getEpochSeconds(),
        s.Offset.getExampleValue().getEpochSeconds());
}
hash<auto> params = sw.paths.match("/x").getOperation("get", "/x").getParameters();
printf("%s\n", make_json({"hour": localtime(T).format("HH"), "examples": results, "nested": nested,
    "array": api.components.schemas.Array.getExampleValue(), "matrix": api.components.schemas.Matrix.getExampleValue(),
    "one": api.components.schemas.One.getExampleValue(), "any": api.components.schemas.Any.getExampleValue(),
    "parameter": params.t.getExampleValue()}));
