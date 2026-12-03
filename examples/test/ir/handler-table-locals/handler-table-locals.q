%modern
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the locals that only the on_exit handlers of a function reference, with the handler table protocol
# (QORE_JIT_OBE_TABLE_BUDGET=0) and without it: object, string and int locals, at the function's level, in a block and
# in a loop, on the normal path and with an exception that leaves the function through the handlers, and a function
# compiled in the batch of its caller (qore#8018)

string log;

class D {
    private {
        string n;
    }

    constructor(string n) {
        self.n = n;
    }

    destructor() {
        log += "~" + n;
    }

    string get() {
        return n;
    }
}

sub thrower(int n) {
    if (n > 0) {
        throw "X";
    }
}

# an object local that only the handler references
string sub object_handler_only(int n) {
    D k = new D("k");
    on_exit {
        log += "x" + k.get();
    }
    log += "a";
    thrower(n);
    return "r";
}

# an object local assigned again before the handler reads it
string sub object_reassigned(int n) {
    D k = new D("k");
    on_exit {
        log += "x" + k.get();
    }
    k = new D("t" + n);
    thrower(n);
    return k.get();
}

# a string local
string sub string_local(int n) {
    string k = "k";
    on_exit {
        log += "x" + k;
    }
    k = "t" + n;
    thrower(n);
    return k;
}

# an int local
string sub int_local(int n) {
    int k = 1;
    on_exit {
        log += "x" + k;
    }
    k = n + 10;
    thrower(n);
    return k.toString();
}

# the locals of a block
string sub block_locals(int n) {
    if (n >= 0) {
        D k = new D("k");
        string s = "s";
        on_exit {
            log += "x" + k.get() + s;
        }
        k = new D("t" + n);
        s += n;
        thrower(n);
    }
    return "r";
}

# the locals of a loop's body, whose handler runs at the end of each iteration
string sub loop_locals(int n) {
    string r;
    for (int i = 0; i < 2; ++i) {
        D k = new D("k" + i);
        on_exit {
            log += "x" + k.get();
        }
        thrower(n);
        r += k.get();
    }
    return r;
}

# two object locals and a handler, as in the report: compiled in the batch of batch_caller()
string sub two_objects(int n) {
    D k = new D("k");
    D j = new D("j");
    on_exit {
        log += "x" + k.get() + j.get();
    }
    log += "a";
    k = new D("t" + n);
    log += "b" + j.get();
    j = new D("i" + n);
    thrower(n);
    k = new D("u" + n);
    log += "c";
    k = new D("w" + n);
    log += "d" + k.get();
    return k.get() + j.get();
}

string sub batch_caller(int n) {
    try {
        return two_objects(n);
    } catch (hash<ExceptionInfo> ex) {
        log += "<caught " + ex.err + ">";
    }
    return "e";
}

const Cases = {
    "object handler only": \object_handler_only(),
    "object reassigned": \object_reassigned(),
    "string local": \string_local(),
    "int local": \int_local(),
    "block locals": \block_locals(),
    "loop locals": \loop_locals(),
    "batch caller": \batch_caller(),
};

for (int iter = 0; iter < 3; ++iter) {
    foreach hash<auto> c in (Cases.pairIterator()) {
        for (int n = 0; n < 2; ++n) {
            log = "";
            string r;
            try {
                r = c.value(n);
            } catch (hash<ExceptionInfo> ex) {
                r = "caught " + ex.err;
            }
            printf("%s %d: %s %s\n", c.key, n, r, log);
        }
    }
}
