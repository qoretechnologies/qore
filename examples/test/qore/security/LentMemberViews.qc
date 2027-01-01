# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The classes of lent objects, the forms of a change through a weak reference and the borrowers' programs that
# lent-member-changes.qtest and lent-member-changes-alloc.qr use

#! A class whose objects are lent: only their owner stores code or objects in the public members (qore#9701)
public class Lent inherits Serializable {
    public {
        # values of more than one type, so that the lists and hashes accept any value
        auto a = {"k": {"n": 1, "t": "x"}, "l": (1, "2")};
        hash<auto> h = {"x": 1, "sub": {"y": 1, "t": "x"}};
        list<auto> l = (3, "1", 2);
        # an iterator that is stored here is read, and its values are
        list<hash<auto>> lh = ();
        auto o;
        int i = 5;
        string s = "abc";
        transient *code cb;
        # set by the constructors of the class and of its subclass
        *object from_ctor;
        *object from_sub_ctor;
    }
    private {
        auto prv;
    }
    private:internal {
        auto intern;
    }

    constructor() {
        SandboxManager::restrictBorrowedMemberChanges(self);
        from_ctor = new Mutex();
    }

    private:internal deserializeMembers(hash<auto> m) {
        SandboxManager::restrictBorrowedMemberChanges(self);
        self += m;
        o = {"made": new Mutex()};
    }

    #! code of the class can store what it makes in the members that only the class can write
    setPrivate() {
        prv = new Mutex();
        intern = sub () {};
    }

    mergePrivate(auto v) {
        self += {"prv": v};
    }

    mergeBoth(auto v) {
        self += {"prv": 1, "a": v};
    }

    bool hasPrivate() {
        return prv instanceof Mutex && intern.callp();
    }

    #! code of the class that stores a value of its caller in a public member
    setPublic(auto v) {
        a = v;
    }
}

#! A lent class whose constructor runs code that sets the members
public class Viewer {
    public {
        auto o;
        hash<auto> h = {"n": 1, "t": "x"};
    }

    constructor(*code init) {
        SandboxManager::restrictBorrowedMemberChanges(self);
        if (init) {
            init(self);
        }
    }
}

#! gives itself to other code in its constructor and in its copy method, which end in the given way then
public class ViewerGiving inherits Viewer {
    public {
        *string end;
        int fail_n = 0;
        #! the kind of the allocation that fails: 1: the storage of a string or a list, -1: a member of a hash
        int fail_kind = 1;

        static Queue given();
    }

    constructor(*code init, *ReleaseThrows arg) : Viewer(init) {
        given.push(self);
    }

    copy(ViewerGiving old) {
        given.push(self);
        switch (end) {
            case "throw":
                throw "TEST-COPY";
            case "alloc":
                # debug-builtin-guard: givenNotPreparedTest(), which sets this end, skips without debugging functions
                call_function("dbg_fail_allocation", fail_n, fail_kind);
                break;
        }
    }
}

#! an argument whose release raises an exception
public class ReleaseThrows {
    destructor() {
        throw "TEST-RELEASE";
    }
}

#! gives itself to other code in its constructor, which ends in the given way then
public class ViewerFailing inherits Viewer {
    public {
        static Queue given();
        #! the allocation that fails and its kind, as in ViewerGiving
        static int fail_n = 0;
        static int fail_kind = 1;
    }

    constructor(code init, string end) : Viewer(init) {
        given.push(self);
        switch (end) {
            case "throw":
                throw "TEST-CONSTRUCTOR";
            case "exit":
                thread_exit;
            case "alloc":
                # debug-builtin-guard: failedConstructorNotPreparedTest() skips without debugging functions
                call_function("dbg_fail_allocation", fail_n, fail_kind);
                break;
            case "alloc-throw":
                # the exception is made before, as the allocation that fails is to be one of the preparation
                try {
                    throw "TEST-CONSTRUCTOR";
                } catch () {
                    # debug-builtin-guard: failedConstructorNotPreparedTest() skips without debugging functions
                    call_function("dbg_fail_allocation", fail_n, fail_kind);
                    rethrow;
                }
        }
    }
}

#! changes through weak references that members of the lent object hold
const ViewForms = {
    "assigned": "w := o.o; w.x = new Mutex()",
    "in an own hash": "s = {'t': 1, 'u': 'x'}; s.v := o.o; s.v.x = new Mutex()",
    "nested": "w := o.o.sub; w.y = new Mutex()",
    "in a member's hash": "w := o.h.view; w.x = new Mutex()",
    "in a copy of the hash": "s = o.h; s.view.x = new Mutex()",
    "in a copy, assigned": "s = o.h; w := s.view; w.x = new Mutex()",
    "behind another one": "s = o.o; s.next.z = new Mutex()",
    "behind another one, assigned": "s = o.o; w := s.next; w.z = new Mutex()",
    "in the member itself": "o.o.x = new Mutex()",
    "in the member's hash itself": "o.h.view.x = new Mutex()",
    "list": "s = o.h; push s.list, new Mutex()",
    "by reference": "reference<auto> r = \\o.h.view; r.x = new Mutex()",
};

const Helpers = "
our int n_runs;
sub planted() { ++n_runs; }
class OM { meth() { ++n_runs; } }
our OM om;
sub init() { om = new OM(); n_runs = 0; }
sub set_ref(reference<auto> r, auto v) { r = v; }
object sub make(string cls) { return create_object(cls); }
object sub dup(object o) { return o.copy(); }
object sub deser(binary b) { return Serializable::deserialize(b); }
int sub runs() { return n_runs; }
string sub setMember(object o, string m, auto v) {
    try { o{m} = v; } catch (hash<ExceptionInfo> ex) { return ex.err; }
    return 'done';
}
string sub storeNew(object o) {
    try { o.a = new Mutex(); } catch (hash<ExceptionInfo> ex) { return ex.err; }
    return 'done';
}
string sub setData(object o) {
    try { o.a = {'d': 1}; } catch (hash<ExceptionInfo> ex) { return ex.err; }
    return 'done';
}
string sub callSetter(code setter, object o, auto v) {
    try { setter(o, v); } catch (hash<ExceptionInfo> ex) { return ex.err; }
    return 'done';
}
auto sub getClosure() { return sub () { ++n_runs; }; }
";

#! the base class of the tests: makes the programs of the borrowers
class LentMemberTest inherits QUnit::Test {
    private {
        const Refused = "SANDBOX-OBJECT-ACCESS-ERROR";
        const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};
    }

    constructor(string name, string version, *reference<list<string>> args) : QUnit::Test(name, version, args) {
    }

    private Program tenant(string code_str, string mode = "ir", *SandboxManager sm) {
        Program p(new ParseOptions(("new-style", "allow-weak-references", "allow-opaque-references")));
        p.setSandboxManager(sm ?? new SandboxManager());
        p.setExecMode(Modes{mode});
        p.parse("%modern\n%allow-weak-references\n%allow-opaque-references\n" + Helpers + code_str, "tenant");
        p.callFunction("init");
        return p;
    }

    private string getFunc(string name, string type, string body) {
        return sprintf("string sub %s(%s o) { try { %s; } catch (hash<ExceptionInfo> ex) { return ex.err; } "
            "return 'done'; }\n", name, type, body);
    }

    private Program viewTenant() {
        string src = "our auto s; our auto w;\n";
        foreach string name in (keys ViewForms) {
            src += getFunc("v_" + $#, "auto", ViewForms{name});
        }
        return tenant(src);
    }

    private bool holdsObject(auto v) {
        if (v.typeCode() == NT_OBJECT) {
            return True;
        }
        if (v.typeCode() == NT_HASH || v.typeCode() == NT_LIST) {
            foreach auto e in (v.iterator()) {
                if (holdsObject(e)) {
                    return True;
                }
            }
        }
        return False;
    }
}
