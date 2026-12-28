#!/usr/bin/env qore
# Values that are nested deeply through references to pseudo-methods are released; see
# ../method-reference-deep-release.qtest
# environment: DEEP_LEVELS: the number of levels
%modern

# the levels of the values
const Depth = (getenv("DEEP_LEVELS") ?? "2000").toInt();

# the code of the child Programs
const ChildSrc = "
our list<string> events;

class Obj {
    private { string name; }
    constructor(string name) { self.name = name; }
    destructor() { events += name; }
}

# the reference holds the list or hash, which holds the inner value between two objects
auto sub wrap_list(auto v, int i) {
    list<auto> l = (new Obj('before ' + i), v, new Obj('after ' + i));
    return \\l.size();
}

auto sub wrap_hash(auto v, int i) {
    hash<auto> h = {'a': new Obj('before ' + i), 'b': v, 'c': new Obj('after ' + i)};
    return \\h.size();
}

auto sub make(string kind, int levels) {
    auto v = (new Obj('core'),);
    for (int i = 0; i < levels; ++i) {
        switch (kind) {
            case 'list': v = wrap_list(v, i); break;
            case 'hash': v = wrap_hash(v, i); break;
            case 'mixed': v = i % 2 ? wrap_list(v, i) : wrap_hash(v, i); break;
            # a reference that holds a reference; making one takes time in proportion to the levels already there
            case 'direct': v = \\v.type(); break;
        }
    }
    return v;
}

# the objects are destroyed from the outside to the inside before the inner value, and in the other order after it
list<string> sub expected(string kind, int levels) {
    list<string> rv();
    if (kind != 'direct') {
        for (int i = levels - 1; i >= 0; --i) { push rv, 'before ' + i; }
    }
    push rv, 'core';
    if (kind != 'direct') {
        for (int i = 0; i < levels; ++i) { push rv, 'after ' + i; }
    }
    return rv;
}

string sub check(string kind, int levels, string how) {
    events = ();
    auto v = make(kind, levels);
    if (events) {
        return 'destroyed too early';
    }
    switch (how) {
        case 'variable': remove v; break;
        # a second reference to the value is released first, then the last one
        case 'shared': { auto w = v; remove v; if (events) { return 'destroyed too early'; } remove w; break; }
        # the value is the entry of a list and of a hash
        case 'entry': { list<auto> l = ({'k': (v,)}, 1); remove v; if (events) { return 'destroyed too early'; }
            remove l; break; }
    }
    list<string> e = expected(kind, levels);
    if (events == e) {
        return 'in order: ' + events.size();
    }
    return sprintf('other order: %d objects, expected %d; first: %y', events.size(), e.size(), events[0..5]);
}
";

# runs the code in a thread with a stack of 256 KB, where a recursive release has no room for 2000 levels; an exception in
# the thread is raised here
string sub in_thread(code f) {
    int size = get_default_thread_stack_size();
    set_default_thread_stack_size(256 * 1024);
    on_exit set_default_thread_stack_size(size);
    Queue q();
    background sub () {
        try {
            q.push({"rv": f()});
        } catch (hash<ExceptionInfo> ex) {
            q.push({"ex": ex});
        }
    }();
    hash<auto> h = q.get();
    if (h.ex) {
        throw h.ex.err, h.ex.desc;
    }
    return h.rv;
}

foreach bool sandboxed in (False, True) {
    Program p(PO_NEW_STYLE);
    if (sandboxed) {
        p.setSandboxManager(new SandboxManager());
    }
    p.parse(ChildSrc, "child");
    foreach string kind in ("list", "hash", "mixed") {
        foreach string how in ("variable", "shared", "entry") {
            printf("%s, %s, sandboxed: %y: %s\n", kind, how, sandboxed,
                in_thread(string sub () { return p.callFunction("check", kind, Depth, how); }));
        }
    }
    printf("direct, sandboxed: %y: %s\n", sandboxed,
        in_thread(string sub () { return p.callFunction("check", "direct", Depth, "variable"); }));
}
