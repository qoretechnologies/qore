# Copyright (C) 2026 Qore Technologies, s.r.o.
# A type conversion that cannot allocate the memory that it needs raises MEMORY-ALLOCATION-ERROR, and each value has
# one owner: the elements that the conversion took out of their containers are back in them, and the value converted
# is released by the code that converts it (qore#8117).  Each case is run with each of its allocations (of a string's or
# a list's storage) failing in turn (dbg_fail_allocation(), debug builds), from the first one on, until the conversion
# needs no more; each run must fail with MEMORY-ALLOCATION-ERROR, leave the input unchanged and leave no hash without an
# owner (dbg_live_hash_count(), counted after the case's function has returned).  See conversion-alloc-failure.qtest
%modern

class C {
    public {
        hash<string, hash<string, softstring>> m;
    }
}

# new hashes for each call (not a constant of the program, which an extra reference would leave alive unnoticed), so
# that a hash with a reference too many is still alive when its case has returned
hash<auto> sub mk() {
    int one = 1;
    return {"a": {"x": one, "y": 2}, "b": {"x": 3}};
}

sub take(hash<string, hash<string, softstring>> p) {
}

sub take_list(list<list<softstring>> p) {
}

sub take_hash_list(list<hash<string, softstring>> p) {
}

hash<string, hash<string, softstring>> sub ret(hash<auto> h, int n) {
    dbg_fail_allocation(n, 0);
    return h;
}

# each case arms the failure of its n-th allocation just before its conversion, and returns the exception (if any) and
# whether the input is unchanged; the failure is disarmed in the try block too, so that an allocation after the
# conversion cannot fail outside it (the disarming call allocates in the AST interpreter)
hash<auto> sub case_assignment(int n) {
    hash<auto> h = mk();
    *string err;
    try {
        dbg_fail_allocation(n, 0);
        hash<string, hash<string, softstring>> t = h;
        dbg_fail_allocation(0);
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    dbg_fail_allocation(0);
    return {"err": err, "same": h == mk()};
}

hash<auto> sub case_cast(int n) {
    hash<auto> h = mk();
    *string err;
    try {
        dbg_fail_allocation(n, 0);
        auto t = cast<hash<string, hash<string, softstring>>>(h);
        dbg_fail_allocation(0);
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    dbg_fail_allocation(0);
    return {"err": err, "same": h == mk()};
}

hash<auto> sub case_parameter(int n) {
    hash<auto> h = mk();
    *string err;
    try {
        dbg_fail_allocation(n, 0);
        take(h);
        dbg_fail_allocation(0);
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    dbg_fail_allocation(0);
    return {"err": err, "same": h == mk()};
}

hash<auto> sub case_list_parameter(int n) {
    hash<auto> h = mk();
    list<auto> l = (h.a, h.b);
    *string err;
    try {
        dbg_fail_allocation(n, 0);
        take_hash_list(l);
        dbg_fail_allocation(0);
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    dbg_fail_allocation(0);
    return {"err": err, "same": l == (mk().a, mk().b)};
}

# the cast copies the list before it converts it (qore#8176)
hash<auto> sub case_list_cast(int n) {
    hash<auto> h = mk();
    list<auto> l = (h.a, h.b);
    *string err;
    try {
        dbg_fail_allocation(n, 0);
        auto t = cast<list<hash<string, softstring>>>(l);
        dbg_fail_allocation(0);
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    dbg_fail_allocation(0);
    return {"err": err, "same": l == (mk().a, mk().b)};
}

hash<auto> sub case_nested_list_parameter(int n) {
    list<auto> l = ((1, 2), (3,));
    *string err;
    try {
        dbg_fail_allocation(n, 0);
        take_list(l);
        dbg_fail_allocation(0);
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    dbg_fail_allocation(0);
    return {"err": err, "same": l == ((1, 2), (3,))};
}

hash<auto> sub case_member(int n) {
    hash<auto> h = mk();
    *string err;
    C c();
    try {
        dbg_fail_allocation(n, 0);
        c.m = h;
        dbg_fail_allocation(0);
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    dbg_fail_allocation(0);
    return {"err": err, "same": h == mk()};
}

hash<auto> sub case_return_value(int n) {
    hash<auto> h = mk();
    *string err;
    try {
        auto t = ret(h, n);
        dbg_fail_allocation(0);
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    dbg_fail_allocation(0);
    return {"err": err, "same": h == mk()};
}

# runs a case with each of its allocations failing in turn until it succeeds; with arguments, only the cases named
sub sweep(string label, code c) {
    if (ARGV && !inlist(label, ARGV)) {
        return;
    }
    for (int n = 1; n < 1000; ++n) {
        int before = dbg_live_hash_count();
        *string err;
        bool same;
        {
            hash<auto> r = c(n);
            err = r.err;
            same = r.same;
        }
        # counted when the case's values, and its result, are released
        int leaked = dbg_live_hash_count() - before;
        if (!err) {
            printf("%s: every allocation fails cleanly\n", label);
            return;
        }
        if (err != "MEMORY-ALLOCATION-ERROR" || !same || leaked) {
            printf("%s: allocation %d: %s, input %s, leaked hashes: %d\n", label, n, err,
                same ? "unchanged" : "CHANGED", leaked);
            return;
        }
    }
    printf("%s: the conversion never succeeded\n", label);
}

sweep("assignment", \case_assignment());
sweep("cast", \case_cast());
sweep("parameter", \case_parameter());
sweep("list parameter", \case_list_parameter());
sweep("list cast", \case_list_cast());
sweep("nested list parameter", \case_nested_list_parameter());
sweep("member", \case_member());
sweep("return value", \case_return_value());
