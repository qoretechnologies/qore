# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# run by weak-reference-accessor.qtest in every execution mode and as a qcc executable (qore#9641)

# prints the number of getter calls that each statement makes through a strong and through a weak reference: += of an
# object to a hash that is changed through a weak reference is made again with a copy of the object's members, and the
# members and the static variable that its path read with accessors are not read again

%modern
%allow-weak-references
%requires cppapiuser

class Operand {
    public {
        int m = 7;
    }
}

class RefOperand {
    public {
        auto r;
    }
}

our auto global_value = "1";

class Holder {
    public {
        auto w;
    }
}

sub row(string name, bool weak, code op) {
    MemberAccessorProbe p();
    Holder holder();
    p.any = holder;
    hash<auto> cont = {"sub": {"a": 1}, "l": ({"a": 1},)};
    if (weak) {
        holder.w := cont;
    } else {
        holder.w = cont;
    }
    list<int> before = p.counts();
    op(p);
    list<int> after = p.counts();
    printf("%s %s: gets=%d sets=%d %y\n", name, weak ? "weak" : "strong", after[0] - before[0], after[1] - before[1],
        weak ? cont : holder.w);
}

# two accessors on the path: the first one gives the object that has the second one
sub two(string name, bool weak, code op) {
    MemberAccessorProbe p();
    MemberAccessorProbe p2();
    Holder holder();
    p.any = p2;
    p2.any = holder;
    hash<auto> cont = {"sub": {"a": 1}};
    if (weak) {
        holder.w := cont;
    } else {
        holder.w = cont;
    }
    list<int> outer = p.counts();
    list<int> inner = p2.counts();
    op(p);
    printf("%s %s: gets=%d,%d sets=%d,%d %y\n", name, weak ? "weak" : "strong", p.counts()[0] - outer[0],
        p2.counts()[0] - inner[0], p.counts()[1] - outer[1], p2.counts()[1] - inner[1], weak ? cont : holder.w);
}

# a static variable with accessors at the start of the path
sub static_var(bool weak) {
    Holder holder();
    hash<auto> cont = {"sub": {"a": 1}};
    if (weak) {
        holder.w := cont;
    } else {
        holder.w = cont;
    }
    MemberAccessorProbe::sany = holder;
    list<int> before = MemberAccessorProbe::staticCounts("sany");
    MemberAccessorProbe::sany.w.sub += new Operand();
    list<int> after = MemberAccessorProbe::staticCounts("sany");
    MemberAccessorProbe::sany = NOTHING;
    printf("static %s: gets=%d sets=%d %y\n", weak ? "weak" : "strong", after[0] - before[0], after[1] - before[1],
        weak ? cont : holder.w);
}

# a reference in the value of the first accessor leads to a static variable with accessors
sub static_var_reference(string name, bool weak, auto cont, object operand) {
    Holder holder();
    if (weak) {
        holder.w := cont;
    } else {
        holder.w = cont;
    }
    MemberAccessorProbe::sany = holder;
    MemberAccessorProbe p();
    p.any = {"q": \MemberAccessorProbe::sany};
    list<int> before = p.counts();
    list<int> static_before = MemberAccessorProbe::staticCounts("sany");
    p.any.q.w.sub += operand;
    list<int> after = p.counts();
    list<int> static_after = MemberAccessorProbe::staticCounts("sany");
    MemberAccessorProbe::sany = NOTHING;
    printf("%s %s: gets=%d,%d sets=%d,%d %y\n", name, weak ? "weak" : "strong", after[0] - before[0],
        static_after[0] - static_before[0], after[1] - before[1], static_after[1] - static_before[1],
        keys (weak ? cont.sub : holder.w.sub));
}

# the bind of the reference that the object holds calls the getter of the member that it designates, which replaces the
# hash with a list: the list is given the object, not the copy of its members
our Holder global_holder;
our bool armed = False;

class Reentrant inherits MemberAccessorProbe {
    auto reenter(string op) {
        if (armed) {
            armed = False;
            global_holder.w.i = cast<list<auto!>>(());
        }
    }
}

sub replaced(bool weak) {
    hash<string, reference<softint>> i = {};
    hash<auto!> cont = {};
    cont.i = i;
    global_holder = new Holder();
    if (weak) {
        global_holder.w := cont;
    } else {
        global_holder.w = cont;
    }
    Reentrant p();
    p.any = 1;
    RefOperand o();
    o.r = \p.any;
    armed = True;
    global_holder.w.i += o;
    printf("replaced %s: armed=%y %s of %s\n", weak ? "weak" : "strong", armed, global_holder.w.i.type(),
        global_holder.w.i[0].type());
}

foreach bool weak in (False, True) {
    row("nested hash", weak, sub (MemberAccessorProbe p) { p.any.w.sub += new Operand(); });
    row("list element", weak, sub (MemberAccessorProbe p) { p.any.w.l[0] += new Operand(); });
    row("hash", weak, sub (MemberAccessorProbe p) { p.any.w += new Operand(); });
    row("assignment", weak, sub (MemberAccessorProbe p) { p.any.w.sub.x = 1; });
    two("two accessors, object", weak, sub (MemberAccessorProbe p) { p.any.any.w.sub += new Operand(); });
    two("two accessors, hash", weak, sub (MemberAccessorProbe p) { p.any.any.w.sub += {"m": 7}; });
    static_var(weak);
    static_var_reference("static through a reference", weak, cast<hash<auto!>>({"sub": {"a": 1}}), new Operand());
    replaced(weak);
}

# the same with the copy of the operand in one round and a reference to bind in another one
RefOperand ref_operand();
ref_operand.r = \global_value;
hash<string, hash<string, reference<softint>>> typed = {"sub": {}};
static_var_reference("static through a reference, bind", True, typed, ref_operand);

int sub read_bound(reference<softint> r) {
    return r;
}

# A static variable can lead through references to more static variables, then to an instance accessor (qore#9684).
# Pad shorter paths with ordinary hashes so all three lengths exercise exactly the same expressions.
sub chain(int depth, bool weak, string name, code op, hash<auto> expected, *string error = NOTHING) {
    Holder holder();
    hash<auto> cont = {"n": 1, "l": (1, 2), "sub": {"a": 1}};
    hash<string, hash<string, reference<softint>>> bind_target = {"sub": {}};
    if (weak) {
        if (name == "bind") {
            holder.w := bind_target;
        } else {
            holder.w := cont;
        }
    } else {
        holder.w = name == "bind" ? bind_target : cont;
    }
    MemberAccessorProbe p();
    p.any = holder;
    MemberAccessorProbe::setStaticRaw("sany", {"q": \MemberAccessorProbe::sany2});
    MemberAccessorProbe::setStaticRaw("sany2", depth == 1 ? {"q": {"q": p}} : {"q": \MemberAccessorProbe::sany3});
    MemberAccessorProbe::setStaticRaw("sany3", depth == 2 ? {"q": p} : {"q": \MemberAccessorProbe::sany4});
    MemberAccessorProbe::setStaticRaw("sany4", p);
    list<string> names = ("sany", "sany2", "sany3", "sany4");
    list<auto> before = map MemberAccessorProbe::staticCounts($1), names;
    list<int> instance = p.counts();
    *string caught;
    try {
        op();
    } catch (hash<ExceptionInfo> ex) {
        caught = ex.err;
    }
    auto result = weak ? (name == "bind" ? bind_target : cont) : holder.w;
    if (name == "bind") {
        result = {"sub": {"r": read_bound(result.sub.r)}};
    }
    if (caught != error || result != expected) {
        printf("%s %d %y: error=%y value=%y\n", name, depth, weak, caught, result);
    }
    for (int i = 0; i < names.size(); ++i) {
        list<int> after = MemberAccessorProbe::staticCounts(names[i]);
        int gets = after[0] - before[i][0];
        int sets = after[1] - before[i][1];
        if (gets != (i <= depth ? 1 : 0) || sets != (i == depth && name != "read" && name != "bad" ? 1 : 0)) {
            printf("%s %d %y %s: gets=%d sets=%d\n", name, depth, weak, names[i], gets, sets);
        }
        MemberAccessorProbe::setStaticRaw(names[i], NOTHING);
    }
    if (p.counts()[0] - instance[0] != (name == "fail" ? 0 : 1) || p.counts()[1] != instance[1]) {
        printf("%s %d %y: instance counts %y -> %y\n", name, depth, weak, instance, p.counts());
    }
}

foreach bool weak in (False, True) {
    for (int depth = 1; depth <= 3; ++depth) {
        hash<auto> original = {"n": 1, "l": (1, 2), "sub": {"a": 1}};
        chain(depth, weak, "read", sub () {
            if (MemberAccessorProbe::sany.q.q.q.any.w.n != 1) { throw "READ-ERROR"; }
        }, original);
        chain(depth, weak, "assign", sub () { MemberAccessorProbe::sany.q.q.q.any.w.n = 5; },
            {"n": 5, "l": (1, 2), "sub": {"a": 1}});
        chain(depth, weak, "+=", sub () { MemberAccessorProbe::sany.q.q.q.any.w.sub += new Operand(); },
            {"n": 1, "l": (1, 2), "sub": {"a": 1, "m": 7}});
        chain(depth, weak, "bind", sub () { MemberAccessorProbe::sany.q.q.q.any.w.sub += ref_operand; },
            {"sub": {"r": 1}});
        chain(depth, weak, "++", sub () { MemberAccessorProbe::sany.q.q.q.any.w.n++; },
            {"n": 2, "l": (1, 2), "sub": {"a": 1}});
        chain(depth, weak, "splice", sub () { splice MemberAccessorProbe::sany.q.q.q.any.w.l, 0, 1; },
            {"n": 1, "l": (2,), "sub": {"a": 1}});
        chain(depth, weak, "delete", sub () { delete MemberAccessorProbe::sany.q.q.q.any.w.n; },
            {"l": (1, 2), "sub": {"a": 1}});
        chain(depth, weak, "bad", sub () { MemberAccessorProbe::sany.q.q.q.bad++; }, original, "RUNTIME-TYPE-ERROR");
        chain(depth, weak, "fail", sub () { MemberAccessorProbe::sany.q.q.q.fail = 1; }, original, "ACCESSOR-SET-ERROR");
    }
}
printf("static chains checked\n");
