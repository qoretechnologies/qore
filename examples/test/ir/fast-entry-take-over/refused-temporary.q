%modern

# lists with objects as arguments: a value that the parameter's type refuses, and a callee that raises an exception before
# and after it writes the parameter; every object is released once (see fast-entry-take-over.qtest)

class T {
    private { string n; }
    constructor(string n) { self.n = n; }
    destructor() { printf("destroyed %s\n", n); }
}

class U inherits T {
    constructor(string n) : T(n) {}
}

class Other {
    destructor() { printf("destroyed other\n"); }
}

int sub write(list<T> l) {
    l = ();
    printf("written\n");
    return 0;
}

int sub fail(list<T> l, bool before) {
    if (before) {
        throw "BEFORE";
    }
    l = ();
    printf("written\n");
    throw "AFTER";
}

sub give(auto v) {
    try {
        write((new T("a"), v));
        printf("returned\n");
    } catch (hash<ExceptionInfo> ex) {
        printf("caught %s\n", ex.err =~ /^RUNTIME-(TYPE|OVERLOAD)-ERROR$/ ? "a type error" : ex.err);
    }
}

sub give_failing(auto v, bool before) {
    try {
        fail((new T("b"), v), before);
    } catch (hash<ExceptionInfo> ex) {
        printf("caught %s\n", ex.err =~ /^RUNTIME-(TYPE|OVERLOAD)-ERROR$/ ? "a type error" : ex.err);
    }
}

# the calls run again as native code after the first round; the last line lets the test count the lines before it
for (int i = 0; i < 3; ++i) {
    printf("round %d\n", i);
    give(new U("u"));
    give(5);
    give(new Other());
    give_failing(new U("v"), True);
    give_failing(new U("w"), False);
    give_failing("x", True);
}
printf("end\n");
