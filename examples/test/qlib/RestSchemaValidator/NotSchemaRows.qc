# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o. SPDX-License-Identifier: MIT

#! Schemas with "not" and values of each kind, for each module that checks values with "not"
/** The results come from the text of JSON Schema.  Every value matches a keyword that the version of the schema does
    not have, and a format that is not checked.  A value for which the result of the "not" is not known is refused
    with an error that says so; each such value is listed on its own as "undecided".
*/
class NotSchemaRows {
    public {
        const Valid = "ok";
        const Invalid = "SCHEMA-VALIDATION-ERROR";
        #! The value is refused as it is not known if it matches the schema of a "not"
        const Undecided = "undecided";

        #! The schemas that the rows refer to
        const Schemas = {
            "text": {"type": "string"},
            "person": {"type": "object", "properties": {"name": {"type": "string"}}, "required": ("name",)},
            "even": {"type": "integer", "multipleOf": 2},
        };

        #! Alternatives of which one excludes a property of the other one
        const ExcludedProperty = (
            {"type": "object", "properties": {"mode": {"type": "string"}, "note": {"not": {}}}},
            {"type": "object", "properties": {"note": {"type": "string"}}, "required": ("note",)},
        );

        #! An object that needs at least one of two properties
        const OneOfTwo = {
            "type": "object",
            "properties": {"size": {"type": "integer"}, "width": {"type": "integer"}, "name": {"type": "string"}},
            "not": {"not": {"anyOf": ({"required": ("size",)}, {"required": ("width",)})}},
        };

        #! Rows with the name, the schema, the values that are valid, those that are not and those that are not decided
        const Rows = (
            # a schema with a type
            ("text", {"not": {"type": "string"}}, (5, 2.5, True, ("a",), {"a": 1}), ("abc", "", "5")),
            ("integer", {"not": {"type": "integer"}}, ("5", 2.5, True, (5,)), (5, 0, -1)),
            ("number", {"not": {"type": "number"}}, ("5", True, (5,)), (5, 2.5)),
            ("boolean", {"not": {"type": "boolean"}}, ("true", 1, 0), (True, False)),
            ("list", {"not": {"type": "array", "items": {"type": "integer"}}}, ("a", 1, True, ("a", "b"), {"a": 1}),
                ((1, 2), ())),
            ("null", {"not": {"type": "null"}}, ("a", 0, False), (NOTHING,)),
            ("null allowed", {"type": "string", "nullable": True, "not": {"enum": ("a",)}}, (NOTHING, "b"), ("a",)),
            ("object", {"type": "object", "not": {"type": "object", "properties": {"a": {"type": "string"}},
                "required": ("a",)}}, ({"b": 1}, {"a": 1}), ({"a": "x"},)),

            # a schema without a type accepts every value of another kind than that of its keywords
            ("empty", {"not": {}}, (), ("a", 5, True, (1,), {"a": 1})),
            ("true", {"not": True}, (), ("a", 5, True, (1,), {"a": 1}, {})),
            ("false", {"not": False}, ("a", 5, True, (1,), {"a": 1}, {}), ()),
            ("not of the empty schema in", {"not": {"not": {}}}, ("a", 5, {}), ()),
            ("not of true in", {"not": {"not": True}}, ("a", 5, {}), ()),
            ("excluded property", {"oneOf": ExcludedProperty}, ({"note": "x"}, {"mode": "a"},
                {"mode": "a", "note": "x"}), ({"note": 5}, {"mode": 5})),
            ("property excluded with true", {"type": "object", "properties": {"note": {"not": True},
                "mode": {"type": "string"}}}, ({}, {"mode": "a"}),
                ({"note": "x"}, {"note": {}})),
            ("length", {"not": {"maxLength": 3}}, ("abcd",), ("abc", 5, True, (1, 2))),
            ("pattern", {"not": {"pattern": "^x"}}, ("ab",), ("xy", 5)),
            # "$" is the end of the text, also after a line break
            ("pattern to the end", {"not": {"pattern": "^a$"}}, ("a\n", "b"), ("a",)),
            ("pattern to the end, two line breaks", {"not": {"pattern": "^a\n\n$"}}, ("a", "a\n"), ("a\n\n",)),
            ("pattern with another end", {"not": {"pattern": "^(?!a$)"}}, ("a",), ("a\n", "b")),
            ("pattern with the character $", {"not": {"pattern": "^[$]\\$\n$"}}, ("$$", "$$\n\n"), ("$$\n",)),
            ("pattern with $ in a class", {"not": {"pattern": "^[^b$]\n$"}}, ("$\n", "b\n", "a\n\n"), ("a\n",)),
            ("pattern with ] in a class", {"not": {"pattern": "^[]$]$"}}, ("a", "$\n"), ("$", "]")),
            ("pattern with a named class", {"not": {"pattern": "^[[:alpha:]$]$"}}, ("1", "a\n"), ("a", "$")),
            ("pattern with a text and the end", {"not": {"pattern": "a\\\\$"}}, ("a\\\n", "a$\n"), ("a\\",)),
            ("pattern with the text a$", {"not": {"pattern": "a\\$"}}, ("a\\\n", "a"), ("a$\n", "a$")),
            ("pattern with two ends", {"not": {"pattern": "a$|b$"}}, ("a\n", "b\n", "c"), ("a", "b")),
            ("empty pattern", {"not": {"pattern": ""}}, (), ("", "a", "a\n")),
            ("pattern with a comment", {"not": {"pattern": "a(?#$)$"}}, ("b", "a\n"), ("a",)),
            ("pattern with a quoted text", {"not": {"pattern": "^\\Q$\\E$"}}, ("a", "$\n"), ("$",)),
            ("pattern with free spaces", {"not": {"pattern": "(?x) a $"}}, ("b", "a\n"), ("a",)),
            # with this option, "$" is the end of each line
            ("pattern for lines", {"not": {"pattern": "(?m)^a$"}}, ("b", "ab\n"), ("a", "a\n", "a\nb")),
            ("minimum", {"not": {"minimum": 10}}, (9, 9.5), (10, 11, "a")),
            ("list length", {"not": {"minItems": 2}}, ((1,),), ((1, 2), "a", 5)),
            ("unique elements", {"not": {"uniqueItems": True}}, ((1, 1), ({"a": 1}, {"a": 1})), ((1, 2), "a")),
            ("elements", {"not": {"items": {"type": "string"}}}, ((1,), ("a", 1)), (("a", "b"), "a")),
            ("required", {"not": {"required": ("a",)}}, ({"b": 1},), ({"a": 1}, "a")),

            # the values of an enumeration, also as the text of another value
            ("enum", {"not": {"enum": ("a", "b")}}, ("c", 5, True, ("a",)), ("a", "b")),
            ("enum of numeric texts", {"not": {"enum": ("5", "1")}}, (5, 1, True), ("5",)),
            ("enum of numbers", {"not": {"enum": (5, 1)}}, ("5", True), (5,)),
            ("const", {"not": {"const": "5"}}, (5, "a"), ("5",)),

            # beside other keywords and in compositions
            ("own type", {"type": "string", "not": {"enum": ("a",)}}, ("b",), ("a", 5)),
            ("own enum", {"type": "string", "enum": ("a", "b"), "not": {"enum": ("a",)}}, ("b",), ("a", "c")),
            ("own list", {"type": "array", "items": {"type": "integer"}, "not": {"minItems": 2}}, ((1,), ()), ((1,
                2),)),
            ("anyOf beside", {"anyOf": ({"type": "string"}, {"type": "integer"}), "not": {"type": "string",
                "enum": ("a",)}}, ("b", 5), ("a", True)),
            ("oneOf beside", {"oneOf": ({"type": "string"}, {"type": "integer"}), "not": {"type": "integer"}}, ("b",),
                (1, True)),
            ("allOf beside", {"allOf": ({"type": "string"},), "not": {"type": "string", "enum": ("a",)}}, ("b",),
                ("a", 5)),
            ("in anyOf", {"anyOf": ({"type": "string", "not": {"enum": ("a",)}}, {"type": "integer"})}, ("b", 5),
                ("a", True)),
            # "not" rules out one of two alternatives
            ("in oneOf", {"oneOf": ({"type": "string", "not": {"enum": ("a",)}}, {"type": "string"})}, ("a",), ("b",)),
            ("anyOf in", {"not": {"anyOf": ({"type": "string"}, {"type": "integer"})}}, (True, 2.5), ("a", 5)),
            ("oneOf in", {"not": {"oneOf": ({"type": "string"}, {"maxLength": 1})}}, ("a",), ("ab", 5)),
            ("property", {"type": "object", "properties": {"p": {"type": "string", "not": {"enum": ("a",)}}}},
                ({"p": "b"}, {}), ({"p": "a"},)),
            ("element", {"type": "array", "items": {"not": {"type": "string"}}}, ((1, 2),), ((1, "a"),)),
            ("combinations of properties", {"type": "object", "not": {"anyOf": (
                {"type": "object", "required": ("a", "b")}, {"type": "object", "required": ("a", "c")})}}, ({"a": 1},
                    {"b": 1, "c": 1}), ({"a": 1, "b": 1}, {"a": 1, "c": 1})),

            # references
            ("reference", {"not": {"$ref": "#/components/schemas/text"}}, (5,), ("a",)),
            ("reference to an object", {"type": "object", "not": {"$ref": "#/components/schemas/person"}},
                ({"a": 1}, {"name": 1}), ({"name": "a"},)),

            # parts without a type
            ("parts without a type", {"type": "object", "not": {"anyOf": (
                {"properties": {"o": {"minProperties": 1}}, "required": ("o",)},
                {"properties": {"l": {"minItems": 1}}, "required": ("l",)})}},
                ({"o": {}}, {"l": ()}, {"x": 1}), ({"o": {"a": 1}}, {"l": (1,)}, {"o": {}, "l": (1,)})),
            ("part with alternatives", {"type": "object", "not": {"properties": {"a": {"oneOf": ({"type": "string"},
                {"type": "array", "items": {"type": "string"}})}}}}, ({"a": 1}, {"a": (1,)}), ({"a": ("x",)},
                    {"b": 1}, {"a": "x"})),
            ("multipleOf", {"not": {"multipleOf": 2}}, (3, 5.0, 2.5, 20000000001, 20000000001.0, 20000000001n,
                -20000000001), ("a", 4, 4.0, 0, 20000000002, 20000000002.0, 20000000002n, -20000000002),
                (1000000000000000000000000000001n, 1e31, -1e31)),
            ("multipleOf, large", {"not": {"multipleOf": 1000000000000}}, (1000000000001, 999999999999),
                (1000000000000, 3000000000000)),
            ("multipleOf, decimal", {"not": {"multipleOf": 0.01}}, (0.125, 0.125n, 10000000.0001, 1000000000.001),
                (0.07, 1.1, 0.07n, 5, 1234567890.12, 1234567890.12n)),
            ("minProperties", {"not": {"minProperties": 1}}, ({},), ("a", {"a": 1})),
            ("maxProperties", {"not": {"maxProperties": 1}}, ({"a": 1, "b": 1},), ("a", {"a": 1})),
            ("reference to a multiple", {"not": {"$ref": "#/components/schemas/even"}}, (3,), (4,)),
            ("property with a multiple", {"type": "object", "not": {"type": "object", "properties": {
                "a": {"type": "integer", "multipleOf": 2}}}}, ({"a": 3},), ({"a": 4},)),
            # a single value is no list
            ("property with a list", {"type": "object", "not": {"type": "object", "properties": {
                "a": {"type": "array", "items": {"type": "integer"}}}}}, ({"a": 1}, {"a": "x"}), ({"a": (1,)},)),
            # formats
            ("date", {"not": {"type": "string", "format": "date"}}, (5, "2026-02-30", "x"), ("2026-02-28",)),
            ("time", {"not": {"type": "string", "format": "date-time"}}, (5, "2026-02-28"),
                ("2026-02-28T10:00:00Z",)),
            ("range", {"not": {"type": "integer", "format": "int32"}}, ("a", 2.5, 3000000000), (5,)),
            # a date without a format is a text, but its characters depend on how it is written; see DateRows
            ("property with a date value, text", {"type": "object", "not": {"properties": {
                "a": {"type": "string"}}}}, (), ({"a": 2026-02-28T10:00:00Z},)),
            ("texts for days in an enum", {"type": "object", "not": {"not": {"enum": ({"a": "2026-02-28"},)}}},
                ({"a": "2026-02-28"},), ({"a": "x"},)),

            # other keywords
            ("contains", {"not": {"type": "array", "contains": {"type": "integer"}}}, (("a",),), ((1,),)),
            ("propertyNames", {"not": {"type": "object", "propertyNames": {"pattern": "^a"}}}, ({"b": 1},),
                ({"a": 1},)),
            ("dependentRequired", {"not": {"type": "object", "dependentRequired": {"a": ("b",)}}}, ({"a": 1},),
                ({"a": 1, "b": 1},)),
            # every value matches a keyword that no version has
            ("unknown keyword", {"not": {"type": "string", "unknown": 1}}, (5,), ("a",)),
            ("annotations", {"not": {"type": "string", "title": "t", "description": "d", "default": "x",
                "example": "x", "x-extension": 1}}, (5,), ("a",)),
            ("format", {"not": {"type": "string", "format": "email"}}, (5, "no address"), ("a@example.com",)),
            ("contains in a property", {"type": "object", "not": {"type": "object", "properties": {
                "a": {"type": "array", "contains": {"type": "integer"}}}}}, ({"a": ("x",)},), ({"b": 1},
                    {"a": (1,)})),
            # 5.0 is an integer, but its check outside of a "not" refuses it
            ("integral number", {"not": {"type": "integer"}}, (2.5,), (5, 5.0)),
            # a property without a value is null in a request or response
            ("null in a property", {"not": {"required": ("a",)}}, ({"b": NOTHING},), ({"a": NOTHING},)),
            ("number of properties", {"not": {"minProperties": 1}}, ({},), ({"b": NOTHING},)),
        );

        #! Rows with a "not" in the "not"
        const NestedRows = (
            ("text", {"not": {"not": {"type": "string"}}}, ("abc",), (5, True)),
            ("enum", {"type": "string", "not": {"type": "string", "not": {"enum": ("a",)}}}, ("a",), ("b",)),
            ("object", {"type": "object", "not": {"type": "object", "not": {"type": "object", "properties": {
                "a": {"type": "string"}}, "required": ("a",)}}}, ({"a": "x"},), ({"b": 1}, {"a": 1})),
            ("three levels", {"type": "object", "not": {"type": "object", "not": {"type": "object", "not": {
                "type": "object", "required": ("a",)}}}}, ({"b": 1},), ({"a": 1},)),
            ("multiple", {"not": {"not": {"type": "integer", "multipleOf": 2}}}, (4, 20000000002),
                ("a", 3, 20000000001)),
            ("multiple, large", {"not": {"not": {"multipleOf": 1000000000000}}}, (3000000000000,), (1000000000001,)),
            ("multiple, decimal", {"not": {"not": {"multipleOf": 0.01}}}, (0.07, 1234567890.12),
                (0.125, 1000000000.001)),
            ("pattern to the end", {"not": {"not": {"pattern": "^a$"}}}, ("a",), ("a\n",)),
            ("pattern with another end", {"not": {"not": {"pattern": "^(?!a$)"}}}, ("a\n",), ("a",)),
            ("pattern with ] in a class", {"not": {"not": {"pattern": "^[]$]$"}}}, ("$", "]"), ("$\n",)),
            ("pattern with a named class", {"not": {"not": {"pattern": "^[[:alpha:]$]$"}}}, ("a", "$"), ("a\n",)),
            ("pattern with a text and the end", {"not": {"not": {"pattern": "a\\\\$"}}}, ("a\\",), ("a\\\n",)),
            ("pattern for lines", {"not": {"not": {"pattern": "(?m)^a$"}}}, ("a", "a\n"), ("b",)),
            ("contains", {"not": {"not": {"type": "array", "contains": {"type": "integer"}}}}, ((1,),),
                ({}, NOTHING, "a", ("a",))),
            ("integral number", {"not": {"not": {"type": "integer"}}}, (5, 5.0), ("a", 2.5)),
            ("one of two properties", OneOfTwo, ({"size": 1}, {"width": 1}, {"size": 1, "width": 1}),
                ({}, {"name": "x"})),
            ("one of two properties, no type", {"not": OneOfTwo.not}, ({"size": 1}, "a", 5, (1,), NOTHING),
                ({}, {"name": "x"})),
            ("one of two properties, three levels", {"type": "object", "not": {"not": OneOfTwo.not}},
                ({}, {"name": "x"}), ({"size": 1}, {"width": 1})),
            ("contains, three levels", {"not": {"not": {"not": {"contains": {"type": "integer"}}}}}, (("a",),),
                ("a", 5, (1,))),
        );

        #! Date values in a property without a format, whose text is not known when they are sent
        /** Rows with the name, the schema, the value, the results of OpenApi3 if the value is sent and received, and
            those of AsyncApi, which accepts such a value if it is sent.  A received value is judged as a time and, at
            midnight, also as a day.
        */
        const DateRows = (
            ("time", {"type": "object", "not": {"properties": {"a": {"type": "string", "format": "date-time"}}}},
                {"a": 2026-02-28T10:00:00Z}, (Undecided, Invalid), (Valid, Invalid)),
            ("day in an enum", {"type": "object", "not": {"not": {"enum": ({"a": "2026-02-28"},)}}},
                {"a": 2026-02-28T10:00:00Z}, (Undecided, Invalid), (Valid, Invalid)),
            ("midnight as a day", {"type": "object", "not": {"properties": {"a": {"type": "string",
                "format": "date"}}}}, {"a": 2026-02-28Z}, (Undecided, Undecided), (Valid, Undecided)),
        );

        #! Values that are sent in another form than they are given
        /** Rows with the name, the schema, the value, the JSON text that is sent, schemas that match this text, and
            schemas that do not match it
        */
        const SentRows = (
            ("date as a date", {"type": "string", "format": "date"}, 2026-01-02Z, "\"2026-01-02\"",
                ({"type": "string"}, {"type": "string", "format": "date"}, {"enum": ("2026-01-02",)},
                    {"maxLength": 10}),
                ({"type": "integer"}, {"type": "string", "format": "date-time"}, {"enum": ("2026-01-02T00:00:00Z",)},
                    {"minLength": 11}, {"not": {"type": "string"}}, {"not": {"format": "date"}})),
            ("date as a time", {"type": "string", "format": "date-time"}, 2026-01-02T10:00:00Z,
                "\"2026-01-02T10:00:00+00:00\"",
                ({"type": "string"}, {"type": "string", "format": "date-time"},
                    {"enum": ("2026-01-02T10:00:00+00:00",)}),
                ({"type": "integer"}, {"type": "string", "format": "date"}, {"const": "2026-01-02"},
                    {"maxLength": 10}, {"not": {"type": "string"}})),
            ("date as seconds", {"type": "integer", "format": "unix-time"}, 2026-01-02T00:00:00Z, "1767312000",
                ({"type": "integer"}, {"type": "number"}, {"enum": (1767312000,)}, {"minimum": 1767312000}),
                ({"type": "string"}, {"type": "string", "format": "date-time"}, {"type": "string", "format": "date"},
                    {"enum": ("1767312000",)}, {"maximum": 5}, {"not": {"type": "integer"}})),
            ("binary value as base64", {"type": "string", "format": "byte"}, <616263>, "\"YWJj\"",
                ({"type": "string"}, {"enum": ("YWJj",)}, {"minLength": 4}),
                ({"type": "integer"}, {"enum": ("abc",)}, {"maxLength": 3}, {"not": {"type": "string"}})),
            ("text as base64", {"type": "string", "format": "byte"}, "abc", "\"YWJj\"",
                ({"type": "string"}, {"enum": ("YWJj",)}, {"minLength": 4}),
                ({"enum": ("abc",)}, {"maxLength": 3}, {"pattern": "^a"})),
            ("single text", {"type": "array", "items": {"type": "string"}}, "a", "[\"a\"]",
                ({"type": "array"}, {"items": {"type": "string"}, "type": "array"}, {"enum": (("a",),)}),
                ({"type": "string"}, {"enum": ("a",)}, {"minItems": 2}, {"not": {"type": "array"}})),
            ("single date", {"type": "array", "items": {"type": "string", "format": "date"}}, 2026-01-02Z,
                "[\"2026-01-02\"]",
                ({"type": "array", "items": {"type": "string", "format": "date"}}, {"enum": (("2026-01-02",),)}),
                ({"type": "string"}, {"type": "array", "items": {"type": "string", "format": "date-time"}})),
            ("single object", {"type": "array", "items": {"type": "object"}}, {"a": 1}, "[{\"a\":1}]",
                ({"type": "array"}, {"items": {"type": "object", "required": ("a",)}, "type": "array"}),
                ({"type": "object"}, {"type": "array", "items": {"type": "string"}})),
            ("integral number", {"type": "number"}, 5.0, "5", ({"type": "integer"}, {"enum": (5,)}),
                ({"type": "string"}, {"minimum": 6}, {"not": {"type": "integer"}})),
            ("number", {"type": "number"}, 2.5n, "2.5", ({"type": "number"}, {"enum": (2.5,)}),
                ({"type": "integer"}, {"type": "string"}, {"minimum": 3})),
            ("text", {"type": "string"}, "5", "\"5\"", ({"type": "string"}, {"enum": ("5",)}),
                ({"type": "integer"}, {"enum": (5,)})),
        );

        #! Schemas around the schema of a row and around its "not"; "S" is the schema and "N" the one of the "not"
        const Places = {
            "direct": {"S": True, "not": "N"},
            "property": {"type": "object", "properties": {"p": {"S": True, "not": "N"}}},
            "not of the object": {"type": "object", "properties": {"p": {"S": True}},
                "not": {"type": "object", "properties": {"p": "N"}}},
            "element": {"type": "array", "items": {"S": True, "not": "N"}},
            "not of the list": {"type": "array", "items": {"S": True}, "not": {"type": "array", "items": "N"}},
            "property in a list": {"type": "array", "items": {"type": "object", "properties": {
                "p": {"S": True, "not": "N"}}}},
            "beside allOf": {"allOf": ({"S": True},), "not": "N"},
            "in allOf": {"allOf": ({"S": True, "not": "N"},)},
            "second in allOf": {"allOf": ({"S": True}, {"not": "N"})},
            "first in allOf": {"allOf": ({"not": "N"}, {"S": True})},
            "same schema in allOf": {"S": True, "allOf": ({"S": True},), "not": "N"},
            "member of allOf": {"S": True, "allOf": ({"not": "N"},)},
            "beside oneOf": {"oneOf": ({"S": True},), "not": "N"},
            "in oneOf": {"oneOf": ({"S": True, "not": "N"},)},
            "alternative": {"S": True, "oneOf": ({"not": "N"},)},
            "in anyOf": {"anyOf": ({"S": True, "not": "N"}, {"type": "boolean"})},
            "property in allOf": {"type": "object", "allOf": (
                {"type": "object", "properties": {"p": {"S": True}}},
                {"type": "object", "not": {"type": "object", "properties": {"p": "N"}}})},
            "property of two members": {"type": "object", "allOf": (
                {"type": "object", "properties": {"p": {"S": True}}},
                {"type": "object", "properties": {"p": {"not": "N"}}})},
            "element of two members": {"type": "array", "allOf": (
                {"type": "array", "items": {"S": True}}, {"type": "array", "items": {"not": "N"}})},
        };

        #! A list without an integer matches both alternatives; the first one refuses a list with an integer
        const ExcludedAlternative = {"oneOf": ({"type": "array", "not": {"contains": {"type": "integer"}}},
            {"type": "array"})};

        #! A "not" that is not decided: the reference is not one to the schemas of the document beside an "$id"
        const UndecidedNot = {"not": {"$id": "https://example.com/s", "$ref": "#/components/schemas/text"}};

        #! Schemas with an alternative that is not decided and one that accepts only texts
        const UndecidedAlternatives = {
            "text": {"type": "string"},
            "one": {"oneOf": (UndecidedNot, {"type": "string"})},
            "any": {"anyOf": (UndecidedNot, {"type": "string"})},
        };
    }

    #! Returns the result for an error: one that says that a "not" is not decided is not the same as another refusal
    static string getResult(hash<ExceptionInfo> ex) {
        return NotSchemaCheck::getUndecided(ex) ? Undecided : ex.err;
    }

    #! Puts the schemas of a row into one of the places; without a second schema, there is no "not"
    static auto build(auto place, hash<auto> schema, *hash<auto> not_schema) {
        if (place.typeCode() == NT_LIST) {
            return map NotSchemaRows::build($1, schema, not_schema), place;
        }
        if (place.typeCode() != NT_HASH) {
            return place === "N" ? not_schema : place;
        }
        hash<auto!> rv = {};
        rv += place.S ? schema : {};
        foreach hash<auto> i in ((place - "S").pairIterator()) {
            if (i.key != "not" || not_schema) {
                rv{i.key} = NotSchemaRows::build(i.value, schema, not_schema);
            }
        }
        return rv;
    }

    #! Puts a value into one of the places
    static auto buildValue(string place, auto value) {
        switch (place) {
            case "property":
            case "not of the object":
            case "property in allOf":
            case "property of two members": return {"p": value};
            case "element":
            case "not of the list":
            case "element of two members": return (value,);
            case "property in a list": return ({"p": value},);
        }
        return value;
    }

    #! Returns the part of a value that buildValue() put into one of the places
    static auto getPart(string place, auto value) {
        auto rv = value.typeCode() == NT_LIST && place =~ / list|^element/ ? value[0] : value;
        return rv.typeCode() == NT_HASH && place =~ /^property|^not of the object/ ? rv.p : rv;
    }

    #! Schemas for a document that is restored from the data of an older version
    const OlderSchemas = {
        "list": {"allOf": ({"type": "array", "items": {"type": "integer"}},)},
        "text": {"type": "string", "minLength": 2, "oneOf": ({"maxLength": 3}, {"minLength": 5}),
            "anyOf": ({"minLength": 1},)},
        "object": {"type": "object", "properties": {"a": {"type": "integer"}}, "required": ("a",)},
        "excluded": {"type": "string", "not": {"enum": ("a",)}},
        "excluded list": {"allOf": ({"type": "array", "not": {"minItems": 2}},)},
    };

    #! Rows for these schemas: name of the schema, value, and result
    const OlderRows = (
        ("list", (1, 2), Valid),
        ("list", ("a",), Invalid),
        ("text", "abc", Valid),
        ("text", "abcd", Invalid),
        ("object", {"a": 1}, Valid),
        ("object", {"b": 1}, Invalid),
        # the data has no source for a "not", so that it refuses nothing
        ("excluded", "a", Valid),
        ("excluded", 1, Invalid),
        ("excluded list", (1, 2), Valid),
    );

    #! Restores a document from the data that a version without the sources of a "not" serialized
    /** @param document the document
        @param members the names of the members that such a version does not have

        @return the restored document
    */
    static object restoreOlder(Serializable document, list<string> members) {
        hash<SerializationInfo> data = document.serializeToData();
        hash<string, bool> removed = {};
        foreach string index in (keys data._index) {
            if (!data._index{index}.hasKey("_class_data")) {
                continue;
            }
            foreach string path in (keys data._index{index}._class_data) {
                foreach string member in (members) {
                    if (data._index{index}._class_data{path}.hasKey(member)) {
                        remove data._index{index}._class_data{path}{member};
                        removed{member} = True;
                    }
                }
            }
        }
        if (removed.size() != members.size()) {
            throw "TEST-ERROR", sprintf("of the members %y, the serialized data has only %y", members, keys removed);
        }
        return Serializable::deserialize(data);
    }

    #! Checks the values that are sent in another form, and the texts that are sent for them when they are received
    /** @param load returns the schemas of a document
        @param check returns the result of the check of a value, with the schema, if the value is sent, and a reference
        to the value
        @param places the places, see @ref Places

        @return "sent": the number of values that are sent as the row says, by place; "results": the number of results;
        "wrong": the descriptions of the wrong results
    */
    static hash<auto> runSent(code load, code check, list<string> places = keys Places) {
        hash<string, int> counts = map {$1: 0}, places;
        list<string> wrong = ();
        list<string> unsent = ();
        int results = 0;
        code report = sub (string label, string expected, string result) {
            ++results;
            if (result != expected) {
                push wrong, label + ": " + result;
            }
        };
        foreach hash<auto> place in (Places{places}.pairIterator()) {
            hash<auto!> schemas = {};
            foreach list<auto> row in (SentRows) {
                string name = "r" + $#;
                schemas{name} = NotSchemaRows::build(place.value, row[1]);
                map schemas{name + "n" + $#} = NotSchemaRows::build(place.value, row[1], $1), row[4] + row[5];
                map schemas{name + "o" + $#} = {"not": $1}, row[4] + row[5];
            }
            hash<auto> loaded = load(schemas);
            foreach list<auto> row in (SentRows) {
                string name = "r" + $#;
                auto sent = buildValue(place.key, row[2]);
                string plain = check(loaded{name}, True, \sent);
                bool expected = plain == Valid
                    && make_json(sent) == make_json(buildValue(place.key, parse_json(row[3])));
                if (expected) {
                    ++counts{place.key};
                } else {
                    push unsent, sprintf("%s, %s: %s", row[0], place.key, plain == Valid ? make_json(sent) : plain);
                }
                foreach hash<auto> not_schema in (row[4] + row[5]) {
                    string label = sprintf("%s, %s, not %y", row[0], place.key, not_schema);
                    string result = $# < row[4].size() ? Invalid : Valid;
                    # a value can be converted more than once in an "allOf"; what is sent then decides
                    auto part = getPart(place.key, parse_json(make_json(sent)));
                    if (expected || (plain == Valid && check(loaded{name + "o" + $#}, False, \part) == Valid)) {
                        auto value = buildValue(place.key, row[2]);
                        report(label + ", sent", expected ? result : Valid,
                            check(loaded{name + "n" + $#}, True, \value));
                    }
                    # the same text, received
                    auto value = buildValue(place.key, parse_json(row[3]));
                    if (check(loaded{name}, False, \value) == Valid) {
                        value = buildValue(place.key, parse_json(row[3]));
                        report(label + ", received", result, check(loaded{name + "n" + $#}, False, \value));
                    }
                }
            }
        }
        return {"sent": counts, "results": results, "wrong": wrong, "unsent": unsent};
    }

    #! Calls the code with the description, the schema, the value and the result of each row
    static run(list<auto> rows, code check) {
        foreach list<auto> row in (rows) {
            foreach auto value in (row[2]) {
                check(sprintf("%s: %y is valid", row[0], value), row[1], value, Valid);
            }
            foreach auto value in (row[3]) {
                check(sprintf("%s: %y is not valid", row[0], value), row[1], value, Invalid);
            }
            foreach auto value in (row[4]) {
                check(sprintf("%s: %y is not decided", row[0], value), row[1], value, Undecided);
            }
        }
    }
}
