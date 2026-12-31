# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# constant hash values of hashdecls with type arguments keep their hashdecls in compiled code; see
# aot-generic-hash-value.qtest

%modern

%requires ./AotGenericHashValueModule.qm

hashdecl Plain {
    int i;
}

hashdecl Box<T> {
    T v;
}

namespace N {
    hashdecl Box<T> {
        T v;
        int extra = 1;
    }
}

# the members use a hashdecl with type arguments that is declared after them
hashdecl Holder {
    hash<Later<int>> m = new hash<Later<int>>({"v": 7});
}

class HolderClass {
    public {
        hash<Later<string>> m = new hash<Later<string>>({"v": "c"});
        static hash<Later<int>> s = new hash<Later<int>>({"v": 8});
    }
}

hashdecl Later<T> {
    T v;
}

const Values = {
    "plain": <Plain>{"i": 1},
    "int": new hash<Box<int>>({"v": 2}),
    "string": new hash<Box<string>>({"v": "s"}),
    "hashdecl": new hash<Box<Plain>>({"v": <Plain>{"i": 3}}),
    "namespace": new hash<N::Box<int>>({"v": 4}),
};

sub show(string label, auto v) {
    printf("%s: %s %y\n", label, v.fullType(), v);
}

# a value of the hashdecl takes only values of the type of its type argument
string sub assign(auto h) {
    try {
        h.v = {"wrong": True};
        return "assigned";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

foreach hash<auto> i in ((Values.pairIterator())) {
    show(i.key, i.value);
    if (i.key != "plain") {
        printf("%s: %s\n", i.key, assign(i.value));
    }
}
show("member", (<Holder>{}).m);
printf("member: %s\n", assign((<Holder>{}).m));
show("class member", (new HolderClass()).m);
printf("class member: %s\n", assign((new HolderClass()).m));
show("static variable", HolderClass::s);
show("module", aot_generic_values().first);
printf("module: %s\n", assign(aot_generic_values().first));
show("module, builtin", aot_generic_values().second);
