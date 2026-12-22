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

# the same with the copy of the operand in one round and a reference to bind in another one; a store through a strong
# reference that puts off a bind reads the accessors again (qore#7391)
RefOperand ref_operand();
ref_operand.r = \global_value;
hash<string, hash<string, reference<softint>>> typed = {"sub": {}};
static_var_reference("static through a reference, bind", True, typed, ref_operand);
