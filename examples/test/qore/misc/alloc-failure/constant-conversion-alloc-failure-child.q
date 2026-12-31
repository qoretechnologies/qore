# Copyright (C) 2026 Qore Technologies, s.r.o.
# Loads compiled modules whose constants and hashdecl member have a long list, with each of the allocations of a list's
# storage of that size failing in turn (debug builds): the load raises MEMORY-ALLOCATION-ERROR, and with enough memory
# the value has its declared type.  See constant-conversion-alloc-failure.qtest
#
# arguments: <directory of the modules> <module>...
%modern

const Expressions = {
    "ClassLiteral": "C10028::Value",
    "ClassCall": "C10028::Value",
    "ClassReference": "C10028::Value",
    "HashDeclMember": "(new hash<H10028>()).value",
};

#! the size from which allocations fail: less than the storage of a list of 3,000 values
const MinSize = 16000;

nothing sub check(string dir, string name) {
    for (int n = 1; n < 100; ++n) {
        Program p(PO_NEW_STYLE);
        *string err;
        dbg_fail_allocation(n, MinSize);
        try {
            p.loadModule(dir + "/" + name + ".qmod");
            dbg_fail_allocation(0);
        } catch (hash<ExceptionInfo> ex) {
            dbg_fail_allocation(0);
            err = ex.err + ": " + ex.desc;
        }
        if (err) {
            # the error can be reported with the error code of the module's load
            if (err !~ /MEMORY-ALLOCATION-ERROR/) {
                printf("%s: allocation %d: %s\n", name, n, err);
                return;
            }
            continue;
        }
        p.parse("auto sub get() { return " + (Expressions{name} ?? "Value10028") + "; }", "get");
        auto value = p.callFunction("get");
        auto list_value = value.typeCode() == NT_HASH ? value.a : value;
        printf("%s: %s, %d %s values, %s\n", name, value.fullType(), list_value.size(), list_value[7].type(),
            n == 1 ? "NO allocation failed" : "every allocation fails cleanly");
        return;
    }
    printf("%s: the load never succeeded\n", name);
}

string dir = shift ARGV;
map check(dir, $1), ARGV;
