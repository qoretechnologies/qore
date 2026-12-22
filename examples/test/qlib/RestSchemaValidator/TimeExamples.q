#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o. SPDX-License-Identifier: MIT

%modern
%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%requires OpenApi3
%requires Swagger
%requires json

hash<auto> defs = {
    "Day": {"type": "string", "format": "date"},
    "Timestamp": {"type": "string", "format": "date-time"},
    "Seconds": {"type": "integer", "format": "unix-time"},
    "Choice": {"type": "integer", "format": "unix-time", "enum": (1726733382,)},
    "Default": {"type": "integer", "format": "unix-time", "default": 1234567890},
    "Offset": {"type": "string", "format": "date-time", "example": "2024-01-02T03:04:05+05:00"},
};
hash<auto> base = {"info": {"title": "Times", "version": "1"}, "paths": {}};
OpenApi3Schema api = OpenApi3Loader::fromString(make_json(base + {
    "openapi": "3.1.0", "components": {"schemas": defs},
}), True);
Swagger::SwaggerSchema sw = Swagger::SwaggerLoader::fromString(make_json(base + {
    "swagger": "2.0", "definitions": defs,
}), True);
list<auto> results = ();
foreach hash<auto> s in ((api.components.schemas, sw.definitions)) {
    push results, (s.Seconds.getExampleValue(), s.Choice.getExampleValue(), s.Default.getExampleValue(),
        s.Day.getExampleValue().getEpochSeconds(), s.Timestamp.getExampleValue().getEpochSeconds(),
        s.Offset.getExampleValue().getEpochSeconds());
}
printf("%s\n", make_json({"hour": localtime(1726733382).format("HH"), "examples": results}));
