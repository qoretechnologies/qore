# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
%modern

class Owner {
    public {
        list<date<absolute>> dates = ();
    }
}

sub appendDate(reference<list<date<absolute>>> dates, auto value) {
    push dates, value;
}

sub reject(string label, code change) {
    try {
        change();
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err == "RUNTIME-TYPE-ERROR") {
            return;
        }
        rethrow;
    }
    throw "TEST-ERROR", label + " accepted a date of the wrong subtype";
}

sub check(auto rel, auto abs) {
    list<date<absolute>> dates = (2020-01-01,);
    list<date<absolute>> copy = dates;
    reject("push", sub () { push dates, rel; });
    reject("unshift", sub () { unshift dates, rel; });
    reject("append", sub () { dates += rel; });
    reject("merge", sub () { dates += (rel, abs); });
    reject("splice", sub () { splice dates, 0, 1, rel; });
    reject("splice list", sub () { splice dates, 0, 1, (abs, rel); });
    reject("extract", sub () { auto old = extract dates, 0, 1, (rel,); });
    reject("splice function", sub () { auto changed = splice(dates, 0, 1, (rel,)); });
    reject("reference", sub () { appendDate(\dates, rel); });
    reject("index", sub () { dates[0] = rel; });
    reject("member", sub () { Owner owner(); push owner.dates, rel; });
    reject("optional", sub () { list<*date<relative>> l(); push l, abs; });
    reject("union list element", sub () {
        list<union<list<date<absolute>>, int>> l();
        list<date> v = (rel,);
        push l, v;
    });
    reject("union hash element", sub () {
        list<union<hash<string, date<absolute>>, int>> l();
        hash<string, date> v = {"a": rel};
        push l, v;
    });
    reject("optional list", sub () { *list<date<absolute>> l; push l, rel; });
    reject("inner list", sub () { list<list<date<absolute>>> l = (copy,); push l[0], rel; });
    reject("list element", sub () { list<list<date<absolute>>> l(); list<date> v = (rel,); push l, v; });
    reject("hash element", sub () {
        list<hash<string, date<absolute>>> l();
        hash<string, date> v = {"a": rel};
        push l, v;
    });
    if (dates != copy || dates.size() != 1 || !dates[0].absolute()) {
        throw "TEST-ERROR", "failed write changed the list";
    }
    # Keep a local index assignment outside the closures for the compiled store.
    list<date<relative>> local = (1D,);
    bool refused = False;
    try {
        local[0] = abs;
    } catch (hash<ExceptionInfo> ex) {
        refused = ex.err == "RUNTIME-TYPE-ERROR";
    }
    if (!refused || local[0].absolute()) {
        throw "TEST-ERROR", "local index accepted an absolute date";
    }

    list<union<date<absolute>, softfloat>> converted();
    push converted, rel;
    unshift converted, rel;
    converted += rel;
    converted += (rel,);
    splice converted, 0, 1, (rel,);
    converted[1] = rel;
    if (converted.size() != 4) {
        throw "TEST-ERROR", "unexpected length";
    }
    softfloat expected = rel;
    foreach auto v in (converted) {
        if (v.typeCode() != NT_FLOAT || v != expected) {
            throw "TEST-ERROR", sprintf("wrong conversion: %y", v);
        }
    }
    push converted, abs;
    list<*date<relative>> optional();
    push optional, NOTHING;
    push optional, rel;
    list<date> both();
    both += (rel, abs);
    if (converted[4] != abs || optional[0] !== NOTHING || optional[1] != rel || both != (rel, abs)) {
        throw "TEST-ERROR", "a valid value changed";
    }
    printf("OK\n");
}

check(5D, 2020-01-01);
