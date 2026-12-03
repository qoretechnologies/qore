# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# the program run by reference-reads.qtest in every execution mode and as qcc-compiled executables: each case reads
# values through references (to locals, closure-bound locals, globals, members, hash keys, list elements, references,
# locals of other Programs, weak references), and prints what it read, or the exception that the read raised

%modern
%allow-weak-references
%disable-all-warnings

class RefReadHolder {
    public {
        int i = 1;
        hash<auto> h = {"k": 1};
        list<auto> l = (1, 2);
    }

    #! reads a member through a reference created in the method
    int readMember() {
        return read_int(\i);
    }

    #! reads a local of the method through a reference: the read has no object context of the method
    string readLocal() {
        string s = "m";
        string rv;
        for (int n = 0; n < 3; ++n) {
            s += n;
            rv += read_string(\s);
        }
        return rv;
    }

    #! reads a local of the method through a reference in a method of another object
    string readLocalOther(RefReadHolder other) {
        string s = "o";
        return other.readRef(\s) + ":" + i;
    }

    #! reads a reference given to the method and a member afterwards
    string readRef(reference<string> r) {
        return r + "-" + h.k;
    }

    #! reads a hash key of a member through a reference
    int readMemberKey() {
        return read_int(\h.k);
    }
}

our int g_int = 7;
our hash<auto> g_hash = {"g": 1};

#! prints a result line
sub out(string name, auto v) {
    printf("%s => %s %y\n", name, v.fullType(), v);
}

#! prints the exception a case raised
sub out_ex(string name, hash<ExceptionInfo> ex) {
    printf("%s => %s: %s\n", name, ex.err, (ex.desc.split("\n"))[0]);
}

#! runs a case, printing its result or the exception it raised
sub run(string name, code c) {
    try {
        out(name, c());
    } catch (hash<ExceptionInfo> ex) {
        out_ex(name, ex);
    }
}

# the readers: each reads the referenced value
auto sub read_auto(reference<auto> r) {
    return r;
}

int sub read_int(reference<int> r) {
    return r;
}

string sub read_string(reference<string> r) {
    return r;
}

auto sub read_key(reference<hash<auto>> r, string k) {
    return r{k};
}

int sub read_size(reference<auto> r) {
    return r.size();
}

#! reads the value through a reference to the reference given, \a d times deep
auto sub read_chain(reference<auto> r, int d) {
    if (!d) {
        return r;
    }
    return read_chain(\r, d - 1);
}

#! reads the value through each reference of a list
list<auto> sub read_list_refs(list<auto> l) {
    list<auto> rv = ();
    for (int i = 0; i < l.size(); ++i) {
        push rv, read_auto(\l[i]);
    }
    return rv;
}

# reads of locals, in loops, so that the tiered mode compiles the readers
sub local_cases() {
    {
        int i = 1;
        int sum;
        for (int n = 0; n < 50; ++n) {
            i = n;
            sum += read_int(\i);
        }
        out("local-int-loop", sum);
    }
    {
        string s = "a";
        out("local-string", read_string(\s));
        s = "b";
        out("local-string-changed", read_string(\s));
    }
    {
        hash<auto> h = {"a": 1, "b": (1, 2)};
        out("local-hash", read_auto(\h));
        out("local-hash-key", read_key(\h, "b"));
        out("local-hash-missing-key", read_key(\h, "x"));
        out("local-hash-missing-key-not-created", h.hasKey("x"));
        out("local-hash-same", read_auto(\h) == h);
    }
    {
        list<auto> l = (1, "two", 3.0);
        out("local-list", read_auto(\l));
        out("local-list-size", read_size(\l));
    }
    {
        auto x;
        out("local-nothing", read_auto(\x));
        x = NULL;
        out("local-null", read_auto(\x));
    }
    {
        RefReadHolder o();
        RefReadHolder r = read_auto(\o);
        out("local-object-same", r == o);
        delete o;
        out("local-object-deleted", read_auto(\o));
    }
    {
        code c = int sub (int x) { return x * 2; };
        code rc = read_auto(\c);
        out("local-closure-call", rc(21));
    }
    {
        # the same reference read many times in one function
        hash<auto> h = {"k": 1};
        int n;
        for (int i = 0; i < 20; ++i) {
            n += read_key(\h, "k");
            h.k = i;
        }
        out("local-hash-key-loop", n);
    }
}

# reads of locals bound by closures, which change them between the reads
sub closure_cases() {
    {
        int i = 1;
        code inc = sub () { ++i; };
        list<int> l;
        for (int n = 0; n < 5; ++n) {
            inc();
            push l, read_int(\i);
        }
        out("closure-bound-local", l);
    }
    {
        hash<auto> h = {"c": 1};
        code read = auto sub () { return read_auto(\h); };
        h.d = 2;
        out("closure-variable-in-closure", read());
    }
    {
        string s = "x";
        # a closure that reads a local of its creator through a reference after the creator changed it
        code reader = string sub () { return read_string(\s); };
        s = "y";
        out("closure-read-after-change", reader());
    }
}

# reads of other lvalues: globals, members, hash keys, list elements
sub path_cases() {
    out("global-int", read_int(\g_int));
    out("global-hash", read_auto(\g_hash));
    out("global-hash-key", read_auto(\g_hash.g));
    {
        RefReadHolder o();
        out("member-int", read_int(\o.i));
        out("member-hash-key", read_auto(\o.h.k));
        out("member-list-element", read_auto(\o.l[1]));
        out("method-member", o.readMember());
        out("method-member-key", o.readMemberKey());
        out("method-local", o.readLocal());
        RefReadHolder o2();
        o2.h.k = 2;
        out("method-local-other-object", o.readLocalOther(o2));
    }
    {
        hash<auto> h = {"k": {"n": 1}};
        out("hash-key", read_auto(\h.k));
        out("hash-key-nested", read_auto(\h.k.n));
        out("hash-key-missing", read_auto(\h.missing));
        out("hash-key-missing-not-created", h.hasKey("missing"));
    }
    {
        list<auto> l = (1, (2, 3));
        out("list-element", read_auto(\l[1]));
        out("list-element-nested", read_auto(\l[1][0]));
        out("list-element-past-end", read_auto(\l[5]));
        out("list-element-past-end-size", l.size());
    }
}

# reads through references to references, and references held in containers
sub reference_cases() {
    {
        hash<auto> h = {"r": 1};
        out("reference-to-reference", read_chain(\h, 1));
        out("reference-chain-5", read_chain(\h, 5));
        # deeper than the references the thread keeps without an allocation
        out("reference-chain-40", read_chain(\h, 40));
        int i = 3;
        out("reference-chain-200", read_chain(\i, 200));
    }
    {
        int a = 1;
        string b = "b";
        list<auto> l = (\a, \b);
        a = 2;
        out("references-in-list", read_list_refs(l));
        hash<auto> h = {"a": \a};
        out("reference-in-hash", read_auto(\h.a));
        out("reference-in-hash-call", call_function_args(\read_auto(), (h.a,)));
    }
    {
        hash<auto> h = {"w": 1};
        reference<hash<auto>> r = \h;
        out("reference-variable", read_auto(\r));
        h.w = 2;
        out("reference-variable-changed", r);
    }
}

# reads through weak references, which keep their semantics
sub weak_cases() {
    {
        hash<auto> h = {"w": 1};
        hash<auto> wh := h;
        out("weak-hash", read_auto(\wh));
        list<auto> l = (1, 2);
        list<auto> wl := l;
        out("weak-list", read_auto(\wl));
        RefReadHolder o();
        RefReadHolder wo := o;
        out("weak-object-same", read_auto(\wo) == o);
        delete o;
        # the deleted object is read as it is (instanceof does not match a deleted object, which is no value for the
        # object type: qore#7760)
        out("weak-object-deleted-is-object", type(read_auto(\wo)) == Type::Object);
    }
}

# circular references raise an exception when they are read
sub circular_cases() {
    run("circular-self", auto sub () { auto a = 1; reference r = \a; a = \r; return read_auto(\a); });
    run("circular-self-direct", auto sub () { auto a = 1; reference r = \a; a = \r; return a; });
    run("circular-self-reference", auto sub () { auto a = 1; reference r = \a; a = \r; return r; });
    run("circular-two", auto sub () {
        auto a = 1;
        auto b = 2;
        reference ra = \a;
        reference rb = \b;
        a = \rb;
        b = \ra;
        return read_auto(\a);
    });
    run("circular-through-chain", auto sub () {
        auto a = 1;
        reference r = \a;
        a = \r;
        # resolved deeper than the references kept without an allocation
        return read_chain(\a, 30);
    });
    # a reference held in a container is not resolved again when the container is read
    run("circular-in-list", auto sub () {
        list<auto!> l = (1,);
        reference r = \l;
        l[0] = \r;
        # the element is a reference to the list, which reads as the list
        auto v = read_auto(\l[0]);
        return v.fullType() + " " + v.size();
    });
    run("circular-in-hash", auto sub () {
        hash<auto!> h = {"a": 1};
        reference r = \h;
        h.a = \r;
        auto v = read_auto(\h.a);
        return v.fullType() + " " + v.size();
    });
    # the thread reads references as before after the exceptions
    {
        hash<auto> h = {"after": 1};
        out("circular-after", read_auto(\h));
        out("circular-after-chain", read_chain(\h, 20));
    }
}

# references to locals of another Program, which is entered to read them, also after it has been deleted
sub program_cases() {
    Program p(PO_NEW_STYLE);
    p.importFunction("read_auto");
    p.parse("auto sub run() { hash<auto> x = {\"a\": 1}; return read_auto(\\x); }\n"
        "reference<auto> sub get_ref() { hash<auto> x = {\"a\": 1}; code c = sub () { x.b = 1; }; "
        "return \\x; }\n"
        "auto sub read_given(reference<auto> r) { return r; }\n"
        "list<auto> sub get_args() { hash<auto> x = {\"l\": 1}; return (\\x,); }\n", "child");
    out("other-program-local", p.callFunction("run"));
    reference<auto> r = p.callFunction("get_ref");
    out("other-program-reference", read_auto(\r));
    out("other-program-reference-direct", r);
    {
        hash<auto> h = {"parent": 1};
        out("other-program-reads-parent-local", p.callFunction("read_given", \h));
    }
    list<auto> args = p.callFunction("get_args");
    out("other-program-args-list", call_function_args(\read_auto(), args));
    delete p;
    try {
        out("deleted-program-reference", read_auto(\r));
    } catch (hash<ExceptionInfo> ex) {
        out_ex("deleted-program-reference", ex);
    }
    try {
        out("deleted-program-reference-direct", r);
    } catch (hash<ExceptionInfo> ex) {
        out_ex("deleted-program-reference-direct", ex);
    }
    try {
        out("deleted-program-args-list", call_function_args(\read_auto(), args));
    } catch (hash<ExceptionInfo> ex) {
        out_ex("deleted-program-args-list", ex);
    }
}

# a recursion that reads through a reference that it passes on reaches the stack limit, which raises one exception;
# the thread then reads references as before
auto sub stack_read(reference<auto> r, int d) {
    auto v = r;
    return stack_read(\r, d + 1);
}

auto sub stack_read_local(reference<auto> r, int d) {
    hash<auto> h = {"d": d};
    auto v = r;
    return stack_read_local(\h, d + 1);
}

sub stack_cases() {
    foreach string name in (("stack-limit-chain", "stack-limit-local")) {
        try {
            hash<auto> h = {"s": 1};
            if (name == "stack-limit-chain") {
                stack_read(\h, 0);
            } else {
                stack_read_local(\h, 0);
            }
            printf("%s => no exception\n", name);
        } catch (hash<ExceptionInfo> ex) {
            # the description gives the stack size, which depends on the execution mode
            printf("%s => %s\n", name, ex.err);
        }
        hash<auto> h = {"x": 1};
        out(name + "-after", read_auto(\h));
    }
}

# reads and writes through references to a closure-bound local from several threads at once
const Threads = 4;
const Iterations = 2000;

sub reader_thread(reference<int> r, Counter start, Counter done, reference<hash<auto>> res, int id) {
    start.waitForZero();
    int last = -1;
    bool ok = True;
    for (int n = 0; n < Iterations; ++n) {
        # each read gives a value at least the one read before, as the threads only increment it; the reference given
        # is read directly and through a reference to it
        int v = (n % 2) ? r : read_int(\r);
        if (v < last) {
            ok = False;
        }
        last = v;
        r += 1;
    }
    res{"t" + id} = ok;
    done.dec();
}

sub inc(reference<int> r) {
    r += 1;
}

sub thread_cases() {
    int x = 0;
    hash<auto> res;
    Counter start(1);
    Counter done(Threads);
    for (int i = 0; i < Threads; ++i) {
        background reader_thread(\x, start, done, \res, i);
    }
    start.dec();
    done.waitForZero();
    out("threads-sum", x);
    out("threads-reads-monotonic", (foldl $1 && $2, res.values()));
    out("threads-count", res.size());

    # a closure that threads run reads and increments the variable of its creator through references
    int y = 0;
    hash<auto> res2;
    Counter start2(1);
    Counter done2(Threads);
    code worker = sub (int id) {
        start2.waitForZero();
        int last = -1;
        bool ok = True;
        for (int n = 0; n < Iterations; ++n) {
            int v = read_int(\y);
            if (v < last) {
                ok = False;
            }
            last = v;
            inc(\y);
        }
        res2{"t" + id} = ok;
        done2.dec();
    };
    for (int i = 0; i < Threads; ++i) {
        background worker(i);
    }
    start2.dec();
    done2.waitForZero();
    out("threads-closure-sum", y);
    out("threads-closure-reads-monotonic", (foldl $1 && $2, res2.values()));
}

# reads in destructors, also one that runs while an exception propagates
class RefReadDtor {
    private {
        string name;
    }

    constructor(string name) {
        self.name = name;
    }

    destructor() {
        hash<auto> h = {"d": 1};
        out(name, read_auto(\h));
        int i = 2;
        out(name + "-int", read_int(\i));
    }
}

sub destructor_cases() {
    {
        RefReadDtor d("destructor-scope");
    }
    RefReadDtor d2("destructor-delete");
    delete d2;
    try {
        RefReadDtor d3("destructor-exception");
        throw "REF-READ-TEST", "x";
    } catch (hash<ExceptionInfo> ex) {
        printf("destructor-exception-caught => %s\n", ex.err);
    }
}

# reads through references to globals of the Program that the thread runs, which are read without the context of
# the reference unless the global is imported, thread_local, or holds a reference or weak reference (qore#8263)
our int g_loop;
our int g_later = 1;
our int g_thread_write = 1;
our auto g_any = 1;
our auto g_unset;
our *int g_opt_int;
our int g_int_unset;
our hash<auto> g_exported = {"e": 1};
our hash<auto> g_alias_src = {"a": 1};
our hash<auto> g_ro_src = {"ro": 1};
our auto g_holds_ref;
our auto g_holds_ref_target = {"t": 1};
our auto g_weak_hash;
our auto g_weak_object;
our int g_counter;
our int g_assigned;
our int g_ctor_count = 0;
our auto g_plain_obj;
our auto g_self;
our auto g_switch;
our hash<auto> g_switch_target = {"s": 1};
our hash<auto> g_stack = {"gs": 1};
thread_local int t_local = 1;

#! a class whose constructor counts its calls
class RefReadCounted {
    constructor() {
        ++g_ctor_count;
    }
}

#! reads the reference twice, giving the types read
string sub read_twice_type(reference<auto> r) {
    string a = type(r);
    string b = type(r);
    return a + "," + b;
}

#! reads the reference, runs the code given, and reads it again
list<auto> sub read_twice_after(reference<auto> r, code c) {
    auto a = r;
    c();
    return (a, r);
}

#! a recursion that reads a global through a reference until the stack limit
auto sub stack_read_global(reference<auto> r, int d) {
    auto v = r;
    return stack_read_global(\g_stack, d + 1);
}

namespace RefReadNs {
    our hash<auto> g_ns;
}

#! reads the reference after the code given ran
auto sub read_after(reference<auto> r, code c) {
    c();
    return r;
}

#! reads the int reference after the code given ran
int sub read_int_after(reference<int> r, code c) {
    c();
    return r;
}

class RefReadGlobalReader {
    #! reads globals through references in a method: the read has no object context of the method
    int read() {
        return read_int(\g_later) + read_int(\g_loop);
    }
}

sub global_cases() {
    {
        int sum;
        for (int n = 0; n < 50; ++n) {
            g_loop = n;
            sum += read_int(\g_loop);
        }
        out("global-int-loop", sum);
    }
    out("global-read-after-change", read_int_after(\g_later, sub () { g_later = 9; }));
    out("global-read-after-change-auto", read_after(\g_later, sub () { g_later = 10; }));
    out("global-read-after-thread-write", read_int_after(\g_thread_write, sub () {
        Counter c(1);
        code w = sub () { g_thread_write = 11; c.dec(); };
        background w();
        c.waitForZero();
    }));
    out("global-in-method", (new RefReadGlobalReader()).read());
    RefReadNs::g_ns = {"ns": 1};
    out("global-namespace", read_auto(\RefReadNs::g_ns));
    out("global-root-namespace", read_int(\::g_later));
    # the type of the parameter is enforced as before
    g_any = "str";
    run("global-wrong-type", int sub () { return read_int(\g_any); });
    g_any = 1;
    run("global-wrong-type-after-change", int sub () { return read_int_after(\g_any, sub () { g_any = "x"; }); });
    out("global-unset", read_auto(\g_unset));
    out("global-unset-or-nothing", read_auto(\g_opt_int));
    out("global-int-unset", read_auto(\g_int_unset));
    run("global-int-unset-int-param", int sub () { return read_int(\g_int_unset); });
    g_unset = 1;
    delete g_unset;
    out("global-deleted", read_auto(\g_unset));
    out("global-null", read_after(\g_unset, sub () { g_unset = NULL; }));
    # a global that holds a reference, which is followed in the context of the reference
    g_holds_ref = \g_holds_ref_target;
    out("global-holds-reference", read_auto(\g_holds_ref));
    g_holds_ref_target.u = 2;
    out("global-holds-reference-changed", read_auto(\g_holds_ref));
    {
        hash<auto> h = {"lr": 1};
        g_holds_ref = \h;
        out("global-holds-local-reference", read_auto(\g_holds_ref));
    }
    # a global that holds a value when the reference is read first and a reference when it is read again: each read
    # checks what the global holds
    g_switch = 1;
    out("global-value-then-reference", read_twice_after(\g_switch, sub () { g_switch = \g_switch_target; }));
    # a global that holds a weak reference
    {
        hash<auto> h = {"w": 1};
        g_weak_hash := h;
        out("global-weak-hash", read_auto(\g_weak_hash));
        RefReadHolder o();
        g_weak_object := o;
        out("global-weak-object-same", read_auto(\g_weak_object) == o);
        delete o;
        out("global-weak-object-deleted", read_auto(\g_weak_object));
    }
    # a reference whose lvalue is a declaration with a constructor call evaluates the declaration (runs the
    # constructor) at each read, as before (the variable that it assigns is not read here: an executable compiled
    # with qcc reads it as NOTHING afterwards, before qore#8263 too)
    out("global-decl-new-object", read_twice_type(\our RefReadCounted g_decl_obj()));
    out("global-decl-new-object-count", g_ctor_count);
    # a plain global that holds an object is read without running code, beside a declaration whose reference is
    # read in the same function: only the reads of the declaration run its constructor (in a qcc executable, the
    # declaration's node is a global reference whose evaluation runs the constructor: qore#8263 with qore#8291)
    g_plain_obj = new RefReadCounted();
    out("global-plain-object", read_twice_type(\g_plain_obj));
    out("global-plain-object-count", g_ctor_count);
    out("global-decl-new-object-again", read_twice_type(\our RefReadCounted g_decl_obj2()));
    out("global-plain-object-after-decl", read_twice_type(\g_plain_obj));
    out("global-decl-new-object-again-count", g_ctor_count);
    # a global that holds a reference to itself (the description of the exception gives the stack size, which depends
    # on the execution mode)
    g_self = \g_self;
    try {
        out("global-self-reference", read_auto(\g_self));
    } catch (hash<ExceptionInfo> ex) {
        printf("global-self-reference => %s\n", ex.err);
    }
    out("global-self-reference-after", read_int(\g_later));
    # a recursion that reads a global through references reaches the stack limit, after which the reads are as before
    try {
        stack_read_global(\g_stack, 0);
        printf("global-stack-limit => no exception\n");
    } catch (hash<ExceptionInfo> ex) {
        printf("global-stack-limit => %s\n", ex.err);
    }
    out("global-stack-limit-after", read_auto(\g_stack));
    # a thread_local variable is read in each thread
    {
        out("thread-local", read_int(\t_local));
        Counter c(1);
        int tv;
        code w = sub () { t_local = 5; tv = read_int(\t_local); c.dec(); };
        background w();
        c.waitForZero();
        out("thread-local-other-thread", tv);
        out("thread-local-unchanged", read_int(\t_local));
    }
    # globals imported into another Program, also under another name and read-only, are read through the variable
    # of this Program; a reference to a global of the other Program is read in it
    {
        Program p(PO_NEW_STYLE);
        p.importFunction("read_auto");
        p.importGlobalVariable("g_exported");
        p.importGlobalVariable("g_alias_src", "g_alias");
        p.importGlobalVariable("g_ro_src", True);
        p.parse("our hash<auto> g_child = {\"c\": 1};\n"
            "auto sub read_exported() { return read_auto(\\g_exported); }\n"
            "auto sub read_alias() { return read_auto(\\g_alias); }\n"
            "auto sub read_ro() { return read_auto(\\g_ro_src); }\n"
            "auto sub read_child() { return read_auto(\\g_child); }\n"
            "reference<auto> sub get_child_ref() { return \\g_child; }\n"
            "sub set_child(int v) { g_child.v = v; }\n"
            "auto sub read_given(reference<auto> r) { return r; }\n", "child");
        p.run();
        out("imported-global", p.callFunction("read_exported"));
        g_exported.f = 2;
        out("imported-global-changed", p.callFunction("read_exported"));
        out("imported-global-alias", p.callFunction("read_alias"));
        g_alias_src.b = 2;
        out("imported-global-alias-changed", p.callFunction("read_alias"));
        out("imported-global-read-only", p.callFunction("read_ro"));
        out("child-global", p.callFunction("read_child"));
        reference<auto> r = p.callFunction("get_child_ref");
        out("child-global-reference", read_auto(\r));
        out("child-global-reference-direct", r);
        p.callFunction("set_child", 3);
        out("child-global-reference-changed", read_auto(\r));
        out("parent-global-in-child", p.callFunction("read_given", \g_later));
        out("parent-imported-global-in-child", p.callFunction("read_given", \g_exported));
        delete p;
        try {
            out("deleted-program-global-reference", read_auto(\r));
        } catch (hash<ExceptionInfo> ex) {
            out_ex("deleted-program-global-reference", ex);
        }
        out("imported-global-after-delete", g_exported);
    }
    # reads and writes through references to a global from several threads at once, and assignments of another
    # global that the threads read through references
    {
        g_counter = 0;
        g_assigned = 0;
        hash<auto> res;
        Counter start(1);
        Counter done(Threads + 1);
        code worker = sub (int id) {
            start.waitForZero();
            int last = -1;
            bool ok = True;
            for (int n = 0; n < Iterations; ++n) {
                int v = read_int(\g_counter);
                if (v < last) {
                    ok = False;
                }
                last = v;
                inc(\g_counter);
                if (read_int(\g_assigned) < 0) {
                    ok = False;
                }
            }
            res{"t" + id} = ok;
            done.dec();
        };
        code assigner = sub () {
            start.waitForZero();
            for (int n = 0; n < Iterations; ++n) {
                g_assigned = n;
            }
            done.dec();
        };
        for (int i = 0; i < Threads; ++i) {
            background worker(i);
        }
        background assigner();
        start.dec();
        done.waitForZero();
        out("threads-global-sum", g_counter);
        out("threads-global-reads-monotonic", (foldl $1 && $2, res.values()));
        out("threads-global-count", res.size());
        out("threads-global-assigned", g_assigned);
    }
}

local_cases();
closure_cases();
path_cases();
reference_cases();
weak_cases();
circular_cases();
program_cases();
stack_cases();
thread_cases();
destructor_cases();
global_cases();
