#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

%modern
%disable-warning return-value-ignored
%requires reflection

# probe of qore#2152 (runtime hashdecls) run in every execution mode and as a qcc-compiled executable: it prints a
# line per check, which the test compares with the expected output

hash<auto> sub field(string name, string type) {
    return {"name": name, "type": new Type(type)};
}

sub mutate(reference<auto> r) {
    r = 5;
}

string sub caught(code c) {
    try {
        c();
        return "no-error";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

sub main() {
    int base = TypedHash::getRuntimeCount();

    # two schemas with the same label are distinct definitions
    TypedHash a = TypedHash::create((field("id", "int"), field("name", "string")), "Rec");
    TypedHash b = TypedHash::create((field("ts", "float"),), "Rec");
    hash<auto> ra = a.doCast({"id": 1, "name": "x"});
    hash<auto> rb = b.doCast({"ts": 2.5});
    printf("a=%y b=%y same=%y\n", ra, rb, a.isEqual(b));

    # a nested record: the member of the outer record has the type of the inner one
    TypedHash inner = TypedHash::create((field("n", "int"),), "Inner");
    TypedHash outer = TypedHash::create(({"name": "in", "type": inner.getType()}, field("k", "string")), "Outer");
    hash<auto> ro = outer.doCast({"in": inner.doCast({"n": 1}), "k": "v"});
    printf("outer=%y\n", ro);

    # four runtime schemas are alive, and the source location of one is the builtin location
    printf("count=%d\n", TypedHash::getRuntimeCount() - base);
    hash<SourceLocationInfo> loc = outer.getSourceLocation();
    printf("location=%y %d\n", loc.file, loc.line);

    # checks of writes, also through references
    printf("assign=%s\n", caught(sub () { hash<auto> h = ra; h.id = "bad"; }));
    printf("reference=%s\n", caught(sub () { hash<auto> h = ra; mutate(\h.name); }));
    printf("unknown-member=%s\n", caught(sub () { hash<auto> h = ra; h.zzz = 1; }));
    printf("nested-assign=%s\n", caught(sub () { hash<auto> h = ro; h.in.n = "bad"; }));
    printf("nested-unknown=%s\n", caught(sub () { hash<auto> h = ro; h.in.zzz = 1; }));

    # no source-declared hash is affected by the runtime ones
    hash<auto> plain = {"id": "any", "extra": 1};
    plain.id = 3;
    plain.extra = True;
    printf("plain=%y\n", plain);

    # rejected definitions
    printf("duplicate=%s\n", caught(sub () { TypedHash::create((field("x", "int"), field("x", "int"))); }));
    printf("no-name=%s\n", caught(sub () { TypedHash::create(({"type": new Type("int")},)); }));

    # no serialization by name
    printf("serialize=%s\n", caught(sub () { Serializable::serialize(ra); }));
    printf("serialize-handle=%s\n", caught(sub () { Serializable::serialize(a); }));
}

main();
