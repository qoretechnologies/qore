# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o. SPDX-License-Identifier: MIT

#! Says if a value is valid, for a comparison with the modules: small and slow, without conversions and shortcuts
/** It knows the keywords that SchemaDocuments uses and refuses others.
*/
class SchemaReference {
    private {
        #! the schemas of the document
        hash<auto> schemas;

        #! an object with declared properties has no others, unless its schema allows them, as in the OpenApi3 module for
        #! a value that is sent
        bool closed;

        #! a text is taken for a date as it is, as the modules do for a value to be sent
        bool sent;
    }

    const Known = ("type", "format", "properties", "required", "items", "enum", "const", "allOf", "anyOf", "oneOf",
        "not", "$ref");

    constructor(hash<auto> schemas, bool closed, bool sent) {
        self.schemas = schemas;
        self.closed = closed;
        self.sent = sent;
    }

    #! Returns @ref True if the value is valid
    /** @throw SCHEMA-CIRCLE the schema leads back to itself for the same value, so that there is no answer
    */
    bool isValid(hash<auto> schema, auto value, hash<string, bool> open = {}, bool member = False) {
        if (*string ref = schema."$ref") {
            string name = (ref =~ x/([^\/]+)$/)[0];
            if (open{name}) {
                throw "SCHEMA-CIRCLE", name;
            }
            return isValid(schemas{name}, value, open + {name: True}, member);
        }
        if (*list<auto> unknown = select keys schema, !inlist($1, Known)) {
            throw "UNKNOWN-KEYWORD", sprintf("%y", unknown);
        }
        # every keyword is evaluated, so that the answer does not depend on their order
        list<bool> results = ();
        if (schema.type) {
            push results, isType(schema.type, value);
        }
        if (schema.hasKey("const")) {
            push results, isSame(schema."const", value);
        }
        if (schema."enum") {
            push results, (map True, schema."enum", isSame($1, value)).size() > 0;
        }
        if (schema.format && value.typeCode() == NT_STRING) {
            push results, sent || value =~ /^\d{4}-\d{2}-\d{2}$/;
        }
        if (value.typeCode() == NT_HASH) {
            results += map value.hasKey($1), schema.required ?? ();
            foreach hash<auto> i in (value.pairIterator()) {
                if (schema.properties{i.key}) {
                    push results, isValid(schema.properties{i.key}, i.value);
                } else if (closed && !member && schema.type == "object" && schema.properties) {
                    push results, False;
                }
            }
        }
        if (value.typeCode() == NT_LIST && schema.items) {
            results += map isValid(schema.items, $1), value;
        }
        results += map isValid($1, value, open, True), schema.allOf ?? ();
        if (schema.anyOf) {
            list<bool> l = map isValid($1, value, open, True), schema.anyOf;
            push results, (map True, l, $1).size() > 0;
        }
        if (schema.oneOf) {
            list<bool> l = map isValid($1, value, open, True), schema.oneOf;
            push results, (map True, l, $1).size() == 1;
        }
        if (schema."not") {
            push results, !isValid(schema."not", value, open, True);
        }
        return !(map True, results, !$1).size();
    }

    #! Returns the value and all of its forms with single values as lists, up to two levels at each place
    static list<auto> getForms(auto value) {
        list<auto!> parts = (value,);
        if (value.typeCode() == NT_LIST) {
            parts = ((),);
            foreach auto element in (value) {
                list<auto> forms = SchemaReference::getForms(element);
                list<auto!> next_parts = ();
                foreach list<auto> part in (parts) {
                    next_parts += map part + ($1,), forms;
                }
                parts = next_parts;
            }
            return parts;
        }
        if (value.typeCode() == NT_HASH) {
            parts = ({},);
            foreach hash<auto> i in (value.pairIterator()) {
                list<auto> forms = SchemaReference::getForms(i.value);
                list<auto!> next_parts = ();
                foreach hash<auto> part in (parts) {
                    next_parts += map part + {i.key: $1}, forms;
                }
                parts = next_parts;
            }
        }
        list<auto!> rv = ();
        foreach auto part in (parts) {
            rv += (part, (part,), ((part,),));
        }
        return rv;
    }

    private bool isType(string type, auto value) {
        switch (type) {
            case "object": return value.typeCode() == NT_HASH;
            case "array": return value.typeCode() == NT_LIST;
            case "string": return value.typeCode() == NT_STRING;
            case "boolean": return value.typeCode() == NT_BOOLEAN;
            case "integer": return value.typeCode() == NT_INT;
        }
        throw "UNKNOWN-TYPE", type;
    }

    private static bool isSame(auto a, auto b) {
        return a.typeCode() == b.typeCode() && a == b;
    }
}

#! Makes documents and values; the same seed gives the same ones on every host
class SchemaDocuments {
    private {
        int state;
    }

    const Names = ("a", "b", "c", "d");
    const Text = {"type": "string"};
    const Integer = {"type": "integer"};
    const Leaves = (
        Text, Integer, {"type": "boolean"}, {"type": "object"}, {"type": "array", "items": Text},
        {"type": "object", "properties": {"n": Text}}, {"type": "object", "properties": {"n": Text}, "required": ("n",)},
        {"type": "object", "properties": {"m": Integer}, "required": ("m",)},
        {"type": "object", "properties": {"n": Text, "m": Integer}, "required": ("n", "m")},
        {"type": "string", "format": "date"}, {"type": "string", "enum": ("abc", "x")},
    );
    const Nots = ({"enum": ("abc",)}, {"type": "array"}, {"type": "string"}, {"required": ("z",)}, {"const": "x"},
        {"const": "never"}, {"required": ("n",)});
    const Values = (
        "abc", "x", "2026-01-02", 1, True, {}, (), ("abc",), ("x",), ("x", ("abc",)), (("abc",),), (1, 2), {"k": "abc"},
        {"k": "x"}, {"n": "x"}, {"m": 1}, {"n": "x", "m": 1}, {"z": 1}, {"n": 1}, {"k": {"n": "x"}},
        {"k": "abc", "n": "x"}, ({"n": "x"}, {"n": "y"}), {"k": {"k": {"n": "x"}}},
    );

    constructor(int seed) {
        state = seed;
    }

    #! Returns the schemas of a document
    hash<auto> getSchemas() {
        hash<auto!> rv = map {$1: getSchema()}, Names;
        if (chance(60)) {
            # a list whose elements can be lists again, and a choice between it and a single value
            string kw = pick(("anyOf", "oneOf"));
            hash<auto> text = Text + {"not": pick(Nots)};
            rv.a = {"type": "array", "items": pick((text, {kw: mix(getRef("a"), text)},
                {kw: mix(getRef("a"), Text), "not": pick(Nots)}, {"allOf": (Text,), "not": pick(Nots)}))};
            hash<auto!> choice = {kw: mix(pick((getRef("a"), {"allOf": (Text, getRef("a"))}, {"allOf": (getRef("a"),)})),
                pick((text, Text, Integer, getRef(pick(Names)))))};
            if (chance(40)) {
                choice."not" = pick(Nots);
            }
            rv.b = choice;
            rv.c = {"type": "object", "properties": {"k": getRef("b")}};
        }
        return rv;
    }

    private hash<auto> getSchema(int depth = 0) {
        hash<auto!> rv = chance(40) ? pick(Leaves) : {};
        foreach string kw in (chance(80) ? (pick(("allOf", "anyOf", "oneOf")),) : ("anyOf", "allOf")) {
            rv{kw} = map getPart(depth), xrange(1 + random(3));
        }
        if (rv.type == "object" && chance(35)) {
            rv.properties = (rv.properties ?? {}) + {"k": getPart(depth)};
        } else if (rv.type == "array" && chance(60)) {
            rv.items = getPart(depth);
        }
        if (chance(12)) {
            rv."not" = pick(Nots + getRef(pick(Names)));
        }
        return rv;
    }

    private hash<auto> getPart(int depth) {
        if (chance(42)) {
            return getRef(pick(Names));
        }
        return depth > 1 || chance(65) ? pick(Leaves) : getSchema(depth + 1);
    }

    private static hash<auto> getRef(string name) {
        return {"$ref": "#/components/schemas/" + name};
    }

    private list<auto> mix(auto a, auto b) {
        return chance(50) ? (a, b) : (b, a);
    }

    private auto pick(list<auto> l) {
        return l[random(l.size())];
    }

    private bool chance(int percent) {
        return random(100) < percent;
    }

    private int random(int max) {
        # the numbers of the minimal standard generator
        state = state * 48271 % 2147483647;
        return (state / 97) % max;
    }
}
