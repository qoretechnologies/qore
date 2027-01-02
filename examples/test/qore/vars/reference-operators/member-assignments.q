#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# += and -= on members that are declared as a reference whose target type has no integer form (auto, an or-nothing type,
# a union, and a reference without a target type): the value that the reference names decides, as on a local variable
# of the type.  A float, number, string, list or hash is not converted to an integer.  Each row is made in the places
# of the list Places with one result; a place with another result is named.  -= with an integer on a member declared
# reference<*string> or reference<*list<auto>> is a parse error, as on a *string or *list<auto>, so those types have
# only += here.  See ../reference-operators.qtest

%modern

our auto GlobalValue;

const Places = ("bare name", "statement", "self", "static", "static with the class", "hashdecl", "local");

hashdecl AutoHolder {
    reference<auto> r;
}

class AutoMember {
    public {
        reference<auto> r;
        static reference<auto> s;
    }

    constructor(reference<auto> x) {
        r = \x;
    }

    static set(reference<auto> x) {
        s = \x;
    }

    auto plus(string place, auto v) {
        switch (place) {
            case "bare name":
                return r += v;
            case "statement":
                r += v;
                return GlobalValue;
            case "self":
                return self.r += v;
            case "static":
                return s += v;
            case "static with the class":
                return AutoMember::s += v;
            case "hashdecl": {
                hash<AutoHolder> h = <AutoHolder>{"r": \GlobalValue};
                return h.r += v;
            }
            case "local": {
                reference<auto> l = \GlobalValue;
                return l += v;
            }
        }
        throw "TEST-ERROR", place;
    }

    auto minus(string place, auto v) {
        switch (place) {
            case "bare name":
                return r -= v;
            case "statement":
                r -= v;
                return GlobalValue;
            case "self":
                return self.r -= v;
            case "static":
                return s -= v;
            case "static with the class":
                return AutoMember::s -= v;
            case "hashdecl": {
                hash<AutoHolder> h = <AutoHolder>{"r": \GlobalValue};
                return h.r -= v;
            }
            case "local": {
                reference<auto> l = \GlobalValue;
                return l -= v;
            }
        }
        throw "TEST-ERROR", place;
    }
}

hashdecl PlainHolder {
    reference r;
}

class PlainMember {
    public {
        reference r;
        static reference s;
    }

    constructor(reference x) {
        r = \x;
    }

    static set(reference x) {
        s = \x;
    }

    auto plus(string place, auto v) {
        switch (place) {
            case "bare name":
                return r += v;
            case "statement":
                r += v;
                return GlobalValue;
            case "self":
                return self.r += v;
            case "static":
                return s += v;
            case "static with the class":
                return PlainMember::s += v;
            case "hashdecl": {
                hash<PlainHolder> h = <PlainHolder>{"r": \GlobalValue};
                return h.r += v;
            }
            case "local": {
                reference l = \GlobalValue;
                return l += v;
            }
        }
        throw "TEST-ERROR", place;
    }

    auto minus(string place, auto v) {
        switch (place) {
            case "bare name":
                return r -= v;
            case "statement":
                r -= v;
                return GlobalValue;
            case "self":
                return self.r -= v;
            case "static":
                return s -= v;
            case "static with the class":
                return PlainMember::s -= v;
            case "hashdecl": {
                hash<PlainHolder> h = <PlainHolder>{"r": \GlobalValue};
                return h.r -= v;
            }
            case "local": {
                reference l = \GlobalValue;
                return l -= v;
            }
        }
        throw "TEST-ERROR", place;
    }
}

hashdecl OptIntHolder {
    reference<*int> r;
}

class OptIntMember {
    public {
        reference<*int> r;
        static reference<*int> s;
    }

    constructor(reference<*int> x) {
        r = \x;
    }

    static set(reference<*int> x) {
        s = \x;
    }

    auto plus(string place, auto v) {
        switch (place) {
            case "bare name":
                return r += v;
            case "statement":
                r += v;
                return GlobalValue;
            case "self":
                return self.r += v;
            case "static":
                return s += v;
            case "static with the class":
                return OptIntMember::s += v;
            case "hashdecl": {
                hash<OptIntHolder> h = <OptIntHolder>{"r": \GlobalValue};
                return h.r += v;
            }
            case "local": {
                reference<*int> l = \GlobalValue;
                return l += v;
            }
        }
        throw "TEST-ERROR", place;
    }

    auto minus(string place, auto v) {
        switch (place) {
            case "bare name":
                return r -= v;
            case "statement":
                r -= v;
                return GlobalValue;
            case "self":
                return self.r -= v;
            case "static":
                return s -= v;
            case "static with the class":
                return OptIntMember::s -= v;
            case "hashdecl": {
                hash<OptIntHolder> h = <OptIntHolder>{"r": \GlobalValue};
                return h.r -= v;
            }
            case "local": {
                reference<*int> l = \GlobalValue;
                return l -= v;
            }
        }
        throw "TEST-ERROR", place;
    }
}

hashdecl OptFloatHolder {
    reference<*float> r;
}

class OptFloatMember {
    public {
        reference<*float> r;
        static reference<*float> s;
    }

    constructor(reference<*float> x) {
        r = \x;
    }

    static set(reference<*float> x) {
        s = \x;
    }

    auto plus(string place, auto v) {
        switch (place) {
            case "bare name":
                return r += v;
            case "statement":
                r += v;
                return GlobalValue;
            case "self":
                return self.r += v;
            case "static":
                return s += v;
            case "static with the class":
                return OptFloatMember::s += v;
            case "hashdecl": {
                hash<OptFloatHolder> h = <OptFloatHolder>{"r": \GlobalValue};
                return h.r += v;
            }
            case "local": {
                reference<*float> l = \GlobalValue;
                return l += v;
            }
        }
        throw "TEST-ERROR", place;
    }

    auto minus(string place, auto v) {
        switch (place) {
            case "bare name":
                return r -= v;
            case "statement":
                r -= v;
                return GlobalValue;
            case "self":
                return self.r -= v;
            case "static":
                return s -= v;
            case "static with the class":
                return OptFloatMember::s -= v;
            case "hashdecl": {
                hash<OptFloatHolder> h = <OptFloatHolder>{"r": \GlobalValue};
                return h.r -= v;
            }
            case "local": {
                reference<*float> l = \GlobalValue;
                return l -= v;
            }
        }
        throw "TEST-ERROR", place;
    }
}

hashdecl OptNumberHolder {
    reference<*number> r;
}

class OptNumberMember {
    public {
        reference<*number> r;
        static reference<*number> s;
    }

    constructor(reference<*number> x) {
        r = \x;
    }

    static set(reference<*number> x) {
        s = \x;
    }

    auto plus(string place, auto v) {
        switch (place) {
            case "bare name":
                return r += v;
            case "statement":
                r += v;
                return GlobalValue;
            case "self":
                return self.r += v;
            case "static":
                return s += v;
            case "static with the class":
                return OptNumberMember::s += v;
            case "hashdecl": {
                hash<OptNumberHolder> h = <OptNumberHolder>{"r": \GlobalValue};
                return h.r += v;
            }
            case "local": {
                reference<*number> l = \GlobalValue;
                return l += v;
            }
        }
        throw "TEST-ERROR", place;
    }

    auto minus(string place, auto v) {
        switch (place) {
            case "bare name":
                return r -= v;
            case "statement":
                r -= v;
                return GlobalValue;
            case "self":
                return self.r -= v;
            case "static":
                return s -= v;
            case "static with the class":
                return OptNumberMember::s -= v;
            case "hashdecl": {
                hash<OptNumberHolder> h = <OptNumberHolder>{"r": \GlobalValue};
                return h.r -= v;
            }
            case "local": {
                reference<*number> l = \GlobalValue;
                return l -= v;
            }
        }
        throw "TEST-ERROR", place;
    }
}

hashdecl OptStringHolder {
    reference<*string> r;
}

class OptStringMember {
    public {
        reference<*string> r;
        static reference<*string> s;
    }

    constructor(reference<*string> x) {
        r = \x;
    }

    static set(reference<*string> x) {
        s = \x;
    }

    auto plus(string place, auto v) {
        switch (place) {
            case "bare name":
                return r += v;
            case "statement":
                r += v;
                return GlobalValue;
            case "self":
                return self.r += v;
            case "static":
                return s += v;
            case "static with the class":
                return OptStringMember::s += v;
            case "hashdecl": {
                hash<OptStringHolder> h = <OptStringHolder>{"r": \GlobalValue};
                return h.r += v;
            }
            case "local": {
                reference<*string> l = \GlobalValue;
                return l += v;
            }
        }
        throw "TEST-ERROR", place;
    }
}

hashdecl OptListHolder {
    reference<*list<auto>> r;
}

class OptListMember {
    public {
        reference<*list<auto>> r;
        static reference<*list<auto>> s;
    }

    constructor(reference<*list<auto>> x) {
        r = \x;
    }

    static set(reference<*list<auto>> x) {
        s = \x;
    }

    auto plus(string place, auto v) {
        switch (place) {
            case "bare name":
                return r += v;
            case "statement":
                r += v;
                return GlobalValue;
            case "self":
                return self.r += v;
            case "static":
                return s += v;
            case "static with the class":
                return OptListMember::s += v;
            case "hashdecl": {
                hash<OptListHolder> h = <OptListHolder>{"r": \GlobalValue};
                return h.r += v;
            }
            case "local": {
                reference<*list<auto>> l = \GlobalValue;
                return l += v;
            }
        }
        throw "TEST-ERROR", place;
    }
}

hashdecl UnionHolder {
    reference<union<int, float, number, string>> r;
}

class UnionMember {
    public {
        reference<union<int, float, number, string>> r;
        static reference<union<int, float, number, string>> s;
    }

    constructor(reference<union<int, float, number, string>> x) {
        r = \x;
    }

    static set(reference<union<int, float, number, string>> x) {
        s = \x;
    }

    auto plus(string place, auto v) {
        switch (place) {
            case "bare name":
                return r += v;
            case "statement":
                r += v;
                return GlobalValue;
            case "self":
                return self.r += v;
            case "static":
                return s += v;
            case "static with the class":
                return UnionMember::s += v;
            case "hashdecl": {
                hash<UnionHolder> h = <UnionHolder>{"r": \GlobalValue};
                return h.r += v;
            }
            case "local": {
                reference<union<int, float, number, string>> l = \GlobalValue;
                return l += v;
            }
        }
        throw "TEST-ERROR", place;
    }

    auto minus(string place, auto v) {
        switch (place) {
            case "bare name":
                return r -= v;
            case "statement":
                r -= v;
                return GlobalValue;
            case "self":
                return self.r -= v;
            case "static":
                return s -= v;
            case "static with the class":
                return UnionMember::s -= v;
            case "hashdecl": {
                hash<UnionHolder> h = <UnionHolder>{"r": \GlobalValue};
                return h.r -= v;
            }
            case "local": {
                reference<union<int, float, number, string>> l = \GlobalValue;
                return l -= v;
            }
        }
        throw "TEST-ERROR", place;
    }
}

# a softstring converts the difference back to a string; the row shows the variable itself
our softstring SoftValue = "5";

class SoftMember {
    public {
        reference<softstring> r;
    }

    constructor(reference<softstring> x) {
        r = \x;
    }

    string change() {
        SoftValue = "5";
        r -= 2;
        string rv = show(SoftValue);
        self.r -= 2;
        rv += " " + show(SoftValue);
        r += 2;
        return rv + " " + show(SoftValue);
    }
}

string sub show(auto v) {
    switch (v.type()) {
        case "list":
            return sprintf("list:[%s]", join(",", v));
        case "hash":
            return sprintf("hash:{%s}", join(",", keys v));
    }
    return sprintf("%s:%s", v.type(), string(v));
}

# makes the operation in every place, three times each: with QORE_IR_THRESHOLD=1 and QORE_JIT_THRESHOLD=1, the later
# calls run as native code in the jit mode
sub row(string label, auto start, auto operand, code op) {
    *string first;
    foreach string place in (Places) {
        for (int i = 1; i <= 3; ++i) {
            GlobalValue = start;
            string value = show(op(place, operand));
            string stored = show(GlobalValue);
            if (value != stored) {
                printf("%s: %s, call %d: VALUE %s, STORED %s\n", label, place, i, value, stored);
            }
            if (!exists first) {
                first = value;
            } else if (value != first) {
                printf("%s: %s, call %d DIFFERS: %s\n", label, place, i, value);
            }
        }
    }
    printf("%s: %s\n", label, first);
}

GlobalValue = 3;
AutoMember a(\GlobalValue);
AutoMember::set(\GlobalValue);
row("auto, int +=", 3, 1, \a.plus());
row("auto, float +=", 3.5, 1, \a.plus());
row("auto, number +=", 3.5n, 1, \a.plus());
row("auto, string +=", "3", 1, \a.plus());
row("auto, list +=", (1, 2), 3, \a.plus());
row("auto, hash +=", {"a": 1}, {"b": 2}, \a.plus());
row("auto, int -=", 3, 1, \a.minus());
row("auto, float -=", 3.5, 1, \a.minus());
row("auto, number -=", 3.5n, 1, \a.minus());
row("auto, string -=", "3", 1, \a.minus());
row("auto, hash -=", {"a": 1, "b": 2}, "a", \a.minus());

GlobalValue = 3;
PlainMember p(\GlobalValue);
PlainMember::set(\GlobalValue);
row("reference, int +=", 3, 1, \p.plus());
row("reference, float +=", 3.5, 1, \p.plus());
row("reference, number +=", 3.5n, 1, \p.plus());
row("reference, string +=", "3", 1, \p.plus());
row("reference, list +=", (1, 2), 3, \p.plus());
row("reference, hash +=", {"a": 1}, {"b": 2}, \p.plus());
row("reference, int -=", 3, 1, \p.minus());
row("reference, float -=", 3.5, 1, \p.minus());
row("reference, number -=", 3.5n, 1, \p.minus());
row("reference, string -=", "3", 1, \p.minus());
row("reference, hash -=", {"a": 1, "b": 2}, "a", \p.minus());

GlobalValue = 3;
OptIntMember oi(\GlobalValue);
OptIntMember::set(\GlobalValue);
row("*int +=", 3, 1, \oi.plus());
row("*int -=", 3, 1, \oi.minus());

GlobalValue = 3.5;
OptFloatMember of(\GlobalValue);
OptFloatMember::set(\GlobalValue);
row("*float +=", 3.5, 1, \of.plus());
row("*float -=", 3.5, 1, \of.minus());

GlobalValue = 3.5n;
OptNumberMember on(\GlobalValue);
OptNumberMember::set(\GlobalValue);
row("*number +=", 3.5n, 1, \on.plus());
row("*number -=", 3.5n, 1, \on.minus());

GlobalValue = "3";
OptStringMember os(\GlobalValue);
OptStringMember::set(\GlobalValue);
row("*string +=", "3", 1, \os.plus());

GlobalValue = (1, 2);
OptListMember ol(\GlobalValue);
OptListMember::set(\GlobalValue);
row("*list +=", (1, 2), 3, \ol.plus());

GlobalValue = 3;
UnionMember u(\GlobalValue);
UnionMember::set(\GlobalValue);
row("union, int +=", 3, 1, \u.plus());
row("union, int -=", 3, 1, \u.minus());
row("union, float +=", 3.5, 1, \u.plus());
row("union, float -=", 3.5, 1, \u.minus());
row("union, number +=", 3.5n, 1, \u.plus());
row("union, number -=", 3.5n, 1, \u.minus());
row("union, string +=", "3", 1, \u.plus());
row("union, string -=", "3", 1, \u.minus());

SoftMember sm(\SoftValue);
printf("softstring: %s\n", sm.change());
