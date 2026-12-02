%modern
# folds over iterators whose expression reads the element through a Phi (($2 ?? $1).n, $2 ?: $1): the element must be
# released after the accumulator that the expression's value replaced, as the AST interpreter releases its argument
# list after the expression's temporaries; see fold-element-phi-order.qtest (qore#8258).  Each case logs the creation
# and the release of every object and prints one line

our list<string> log;

class H {
    public {
        string n;
    }

    constructor(string nn) {
        n = nn;
    }

    destructor() {
        log += "rel " + n;
    }
}

#! an iterator whose getValue() creates a new object, so that only the iteration holds the element
class It inherits AbstractIterator {
    public {
        int i = 0;
        string p;
        int count;
    }

    constructor(string pp, int c = 3) {
        p = pp;
        count = c;
    }

    bool next() {
        ++i;
        return i <= count;
    }

    auto getValue() {
        log += "new " + p + i;
        return new H(p + i);
    }

    bool valid() {
        return i > 0 && i <= count;
    }
}

#! returns the name of the accumulator: the first element's (an object), or the string built so far
string sub acc(auto a) {
    return a instanceof H ? a.n : a;
}

#! a temporary object of the expression, released with the expression's temporaries
string sub tmp(string n) {
    return (new H(n)).n.substr(0, 0);
}

#! raises at the element whose name is given
string sub check(H h, string at) {
    if (h.n == at) {
        throw "BODY";
    }
    return h.n;
}

sub run(string label, code c) {
    log = ();
    auto v;
    try {
        v = c();
    } catch (hash<ExceptionInfo> ex) {
        log += "catch " + ex.err;
    }
    printf("%s: %s; value %y\n", label, log.join("; "), v);
}

auto sub foldl_coalesce() {
    return foldl ($1 instanceof H ? $1.n : $1) + ($2 ?? $1).n, new It("a");
}

auto sub foldl_elvis() {
    return foldl ($1 instanceof H ? $1.n : $1) + ($2 ?: $1).n, new It("b");
}

auto sub foldl_direct() {
    return foldl ($1 instanceof H ? $1.n : $1) + $2.n, new It("c");
}

auto sub foldl_call() {
    return foldl acc($1) + ($2 ?? $1).n, new It("d");
}

auto sub foldl_temp() {
    return foldl acc($1) + ($2 ?? $1).n + tmp("t" + $2.n), new It("e");
}

auto sub foldl_two() {
    return foldl acc($1) + ($2 ?? $1).n + ($2 ?: $1).n, new It("f");
}

auto sub foldl_list() {
    list<auto> l = (new H("g1"), new H("g2"), new H("g3"));
    return foldl acc($1) + ($2 ?? $1).n, l;
}

auto sub foldl_raise() {
    return foldl acc($1) + check(($2 ?? $1), "h3"), new It("h");
}

auto sub foldl_four() {
    return foldl acc($1) + ($2 ?? $1).n, new It("l", 4);
}

#! the issue's example: the fold's value is assigned to a local
auto sub foldl_local() {
    auto r = foldl ($1 instanceof H ? $1.n : $1) + ($2 ?? $1).n, new It("m");
    log += "done";
    return r;
}

sub main() {
    run("foldl_coalesce", \foldl_coalesce());
    run("foldl_elvis", \foldl_elvis());
    run("foldl_direct", \foldl_direct());
    run("foldl_call", \foldl_call());
    run("foldl_temp", \foldl_temp());
    run("foldl_two", \foldl_two());
    run("foldl_list", \foldl_list());
    run("foldl_raise", \foldl_raise());
    run("foldl_four", \foldl_four());
    run("foldl_local", \foldl_local());
}

# three times: the second and third calls can run code that the first compiled (tiered mode)
for (int i = 0; i < 3; ++i) {
    main();
}
