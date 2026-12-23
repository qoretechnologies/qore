#!/usr/bin/env qore
# Programs with constants whose values are nested deeply are deleted; see ../constant-teardown-deep.qtest
# environment: DEEP_LEVELS: the number of levels
%modern
%allow-weak-references

# the levels of the values
const Depth = (getenv("DEEP_LEVELS") ?? "2000").toInt();

# the stack of the thread that reads and deletes the constants of a child Program
const StackSize = 128 * 1024;

# the code of the child Programs: each constant's value is made at run time
const ChildSrc = "
class Obj {
    private { string name; auto held; }
    constructor(string name, auto held) { self.name = name; self.held = held; }
    destructor() { printf('%s: destroyed: %s\n', Kind, name); }
}

const Kind = get_kind();

auto sub wrap_hash(auto v, int n) {
    for (int i = 0; i < n; ++i) { v = {'a': v, 'b': 'x'}; }
    return v;
}

auto sub wrap_list(auto v, int n) {
    for (int i = 0; i < n; ++i) { v = ('x', v); }
    return v;
}

auto sub wrap_mixed(auto v, int n) {
    for (int i = 0; i < n; ++i) { v = i % 2 ? {'a': v, 'b': 1} : (1, v); }
    return v;
}

code sub capture(auto v) {
    return auto sub () { return v; };
}

auto sub wrap_closure(auto v, int n) {
    for (int i = 0; i < n; ++i) { v = capture((v,)); }
    return v;
}

auto sub wrap(auto v) {
    switch (Kind) {
        case 'hash': return wrap_hash(v, get_depth());
        case 'list': return wrap_list(v, get_depth());
        case 'mixed': return wrap_mixed(v, get_depth());
        case 'closure': return wrap_closure(v, get_depth());
    }
    throw 'KIND', Kind;
}

# an object that a variable holds too, see check(), and one that is found twice
our auto held;
const Held = new Obj('held by a variable too');
const Shared = new Obj('in two places');

# the objects in the deep values are destroyed in the order in which they are found: from the outside to the inside, and
# in the order of the elements
const Deep = {
    'first': new Obj('first'),
    'deep': wrap((new Obj('deep 1'), Shared, {'k': new Obj('deep 2')}, Held, new Obj('deep 3'))),
    'after': (new Obj('after 1'), wrap(new Obj('second deep')), new Obj('after 2')),
    'last': new Obj('last'),
};

string sub check() {
    held = Held;
    return Deep.keys().join(',');
}
";

# reads the constants of a child Program and deletes it; the output of the destructors comes before "deleted"
sub run_child(string kind, bool sandboxed, bool other_thread) {
    Program p(PO_NEW_STYLE | PO_ALLOW_WEAK_REFERENCES);
    if (sandboxed) {
        p.setSandboxManager(new SandboxManager());
    }
    p.importFunction("get_kind");
    p.importFunction("get_depth");
    child_kind = kind;
    p.parse(ChildSrc, "child");
    if (other_thread) {
        # the last reference is released in another thread, whose stack is small
        Queue q();
        q.push(p);
        remove p;
        int size = get_default_thread_stack_size();
        set_default_thread_stack_size(StackSize);
        on_exit set_default_thread_stack_size(size);
        Counter c(1);
        background sub () {
            on_exit c.dec();
            auto child = q.get();
            printf("%s: keys: %s\n", kind, child.callFunction("check"));
            delete child;
        }();
        c.waitForZero();
    } else {
        printf("%s: keys: %s\n", kind, p.callFunction("check"));
        delete p;
    }
    printf("%s: deleted, sandboxed: %y, in another thread: %y\n", kind, sandboxed, other_thread);
}

our string child_kind;

string sub get_kind() {
    return child_kind;
}

int sub get_depth() {
    return Depth;
}

foreach string kind in ("hash", "list", "mixed", "closure") {
    run_child(kind, False, False);
    run_child(kind, True, False);
    run_child(kind, False, True);
    run_child(kind, True, True);
}

# a constant of the script itself, whose Program is deleted at the end of the process
class Last {
    destructor() {
        printf("script: destroyed\n");
    }
}

auto sub make_own() {
    auto v = new Last();
    for (int i = 0; i < Depth; ++i) {
        v = i % 2 ? {"a": v, "b": 1} : (1, v);
    }
    return v;
}

const Own = make_own();
printf("script: %s\n", Own.type());
