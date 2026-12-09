#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the worker of program-embedded-logic-delete.qtest (qore#9125): code restricted with PO_NO_EMBEDDED_LOGIC cannot
# delete a Program, an Expression or a ProgramControl that the host gives it, with the delete operator, by deleting
# the hash key, list element or object member that holds it, by deleting the thread data that holds it, or (in a
# library debug build) with the C++ API that deletes an object member, as a binary module does, and can still release
# it; code without the option can delete it;
# takes the execution mode of the Programs that it creates as its argument and prints one "<case>=ok" line per check,
# or "<case>=<the difference>"

%modern
%allow-debugger
%no-child-restrictions

const Modes = {
    "ast": EM_AST,
    "ir": EM_IR,
    "jit": EM_JIT,
    "tiered": EM_TIERED,
};

const Refused = "INVALID-FUNCTION-ACCESS:EMBEDDED_LOGIC";

#! the code of the Programs that are given the objects
const ChildSource = "
class Holder {
    public {
        auto v;
    }
}

auto sub run(code c) {
    try {
        return c();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + (ex.desc =~ /EMBEDDED_LOGIC/ ? \":EMBEDDED_LOGIC\" : \": \" + ex.desc);
    }
}

auto sub del_typed_program(Program p) { return run(auto sub () { delete p; return \"deleted\"; }); }
auto sub del_typed_pc(ProgramControl p) { return run(auto sub () { delete p; return \"deleted\"; }); }
auto sub del_typed_expression(Expression p) { return run(auto sub () { delete p; return \"deleted\"; }); }
auto sub del_untyped(auto p) { return run(auto sub () { delete p; return \"deleted\"; }); }
auto sub del_hash_key(auto p) {
    hash<auto> h = {\"p\": p};
    return run(auto sub () { delete h.p; return \"deleted\"; });
}
auto sub del_member(auto p) {
    Holder o();
    o.v = p;
    return run(auto sub () { delete o.v; return \"deleted\"; });
}
auto sub del_list(auto p) {
    list<auto> l = (p,);
    return run(auto sub () { delete l[0]; return \"deleted\"; });
}
auto sub del_thread_data(auto p) {
    save_thread_data(\"p\", p);
    on_exit remove_thread_data(\"p\");
    return run(auto sub () { delete_thread_data(\"p\"); return \"deleted\"; });
}

our auto kept;
sub keep(auto p) { kept = p; }
auto sub release() { return run(auto sub () { remove kept; return \"released\"; }); }
";

ExecMode mode = Modes{ARGV[0] ?? ""} ?? EM_AST;

sub check(string name, auto expected, auto actual) {
    printf("%s=%s\n", name, expected === actual ? "ok" : sprintf("expected %y, got %y", expected, actual));
}

Program sub new_program(int po, string src) {
    Program p(PO_MODERN | PO_ALLOW_DEBUGGER | po);
    p.setExecMode(mode);
    p.parse(src, "pgm");
    return p;
}

#! the objects of the classes that are given to the code: {name: closure that creates one}
hash<string, code> objects = {
    "program": object sub () { return new_program(0, "int sub f() { return 1; }"); },
    "pc": object sub () {
        return new_program(0, "ProgramControl sub pc() { return ProgramControl::getProgram(); }").callFunction("pc");
    },
    "expression": object sub () { return new Expression(new_program(0, ""), "1", "e"); },
};

#! True if the object is not deleted (a deleted object is no value for a class type)
bool sub valid(auto o) {
    return o instanceof object;
}

%ifdef QoreDebug
#! the code that deletes an object member with QoreObject::deleteMemberValue(), as a binary module does; only a
#! library debug build has dbg_object_delete_member_value()
const DebugChildSource = "
auto sub del_member_api(auto p) {
    Holder o();
    o.v = p;
    return run(auto sub () { dbg_object_delete_member_value(o, \"v\"); return \"deleted\"; });
}
";
%endif

#! the functions of the code that delete an object: {function: the objects that it is given}
hash<string, list<string>> deleters = {
    "del_typed_program": ("program",),
    "del_typed_pc": ("pc",),
    "del_typed_expression": ("expression",),
    "del_untyped": ("program", "pc", "expression"),
    "del_hash_key": ("program", "pc", "expression"),
    "del_member": ("program", "pc", "expression"),
    "del_list": ("program", "pc", "expression"),
    "del_thread_data": ("program", "pc", "expression"),
};
%ifdef QoreDebug
deleters.del_member_api = ("program", "pc", "expression");
%endif
string child_source = ChildSource;
%ifdef QoreDebug
child_source += DebugChildSource;
%endif

foreach bool restricted in ((True, False)) {
    Program c = new_program(restricted ? PO_NO_EMBEDDED_LOGIC : 0, child_source);
    string label = restricted ? "restricted" : "unrestricted";
    foreach hash<auto> i in (deleters.pairIterator()) {
        foreach string obj in (i.value) {
            object o = objects{obj}();
            string name = sprintf("%s.%s.%s", label, i.key, obj);
            check(name, restricted ? Refused : "deleted", c.callFunction(i.key, o));
            # the host's object is deleted only by code without the option
            check(name + ".valid", restricted, valid(o));
        }
    }
    # the code releases the last reference of an object that it cannot delete
    foreach string obj in (keys objects) {
        object o = objects{obj}();
        c.callFunction("keep", o);
        remove o;
        check(sprintf("%s.release.%s", label, obj), "released", c.callFunction("release"));
    }
}
