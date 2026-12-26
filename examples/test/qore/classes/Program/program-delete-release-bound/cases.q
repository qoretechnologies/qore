#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# The cases of program-delete-release-bound.qtest: each deletes a Program whose code stores new values each time that
# its values are released (qore#9751).  Lines on stderr: "+pass" for each run of a destructor or handler that stores a
# new value, "+..." for other events.  The host goes on after each deletion and deletes another Program.

%modern
%enable-all-warnings

#! the code of the Programs deleted
const Code = "
class LocalRenewer {
    destructor() {
        stderr.printf(\"+pass\\n\");
        renew();
    }
}
# the state of a chain of renewers, which each one passes on: the global variables are cleared before the
# thread-local data of the deletion is released
class RenewState {
    public {
        bool refused = False;
    }
}
class DataRenewer {
    private {
        RenewState state;
    }
    constructor(RenewState state) {
        self.state = state;
    }
    destructor() {
        if (state.refused) {
            return;
        }
        stderr.printf(\"+pass\\n\");
        # held until the save is known to be refused: a refused object does nothing when it is destroyed (a refused
        # argument would be destroyed before the catch block runs)
        DataRenewer next(state);
        try {
            save_thread_data(\"renewed\", next);
            # the save is refused silently (qore#9751): detect it so the chain ends
            if (get_thread_data(\"renewed\") != next) {
                state.refused = True;
            }
        } catch (hash<ExceptionInfo> ex) {
            state.refused = True;
            stderr.printf(\"+refused %s\\n\", ex.err);
        }
    }
}
class NestedSaver {
    private {
        RenewState state;
    }
    constructor(RenewState state) {
        self.state = state;
    }
    destructor() {
        if (state.refused) {
            return;
        }
        NestedOuter next(state);
        try {
            save_thread_data(\"nested\", next);
            # the save is refused silently (qore#9751): detect it so the chain ends
            if (get_thread_data(\"nested\") != next) {
                state.refused = True;
            }
        } catch (hash<ExceptionInfo> ex) {
            state.refused = True;
            stderr.printf(\"+refused %s\\n\", ex.err);
        }
    }
}
class NestedOuter {
    private {
        RenewState state;
    }
    constructor(RenewState state) {
        self.state = state;
    }
    destructor() {
        if (state.refused) {
            return;
        }
        stderr.printf(\"+pass\\n\");
        Program q(PO_NEW_STYLE);
        q.parse(\"our auto v;\", \"nested\");
        q.setGlobalVarValue(\"v\", new NestedSaver(state));
        delete q;
    }
}
auto v;
sub renew() {
    v = new LocalRenewer();
}
sub renew_resource(string name) {
    stderr.printf(\"+pass\\n\");
    set_thread_resource(\\renew_resource(), name);
}
sub set_resource() {
    set_thread_resource(\\renew_resource(), \"renewed\");
}
sub save_nested() {
    save_thread_data(\"nested\", new NestedOuter(new RenewState()));
}
our Program member;
Program sub make_member(string code) {
    member = new Program(PO_NEW_STYLE);
    member.parse(code, \"member\");
    member.callFunction(\"save_data\");
    return member;
}
sub save_data() {
    save_thread_data(\"renewed\", new DataRenewer(new RenewState()));
}
";

#! the code of a Program whose global variable's destructor deletes another Program
const OuterCode = "
our auto inner;
class Deleter {
    destructor() {
        delete inner;
    }
}
our Deleter d;
sub set(object p) {
    inner = p;
    d = new Deleter();
}
";

#! creates a Program with the code of the cases
/** An independent Program has thread-local data of its own, which its deletion releases; a child Program shares that of
    this Program
*/
Program sub make(string code = Code, bool independent = False) {
    Program p(PO_NEW_STYLE, independent);
    p.parse(code, "child");
    return p;
}

#! deletes the Program and reports the exception of the deletion, if any
sub delete_program(Program p) {
    try {
        delete p;
        stderr.printf("+deleted\n");
    } catch (hash<ExceptionInfo> ex) {
        stderr.printf("+delete: %s: %s\n", ex.err, ex.desc);
    }
}

const Cases = {
    "local-renews": sub () {
        Program p = make();
        p.callFunction("renew");
        delete_program(p);
    },
    "nested": sub () {
        Program p = make();
        p.callFunction("renew");
        Program o = make(OuterCode);
        o.callFunction("set", p);
        remove p;
        delete_program(o);
    },
    "resource-renews": sub () {
        Program p = make();
        p.callFunction("set_resource");
        delete_program(p);
    },
    "nested-delete": sub () {
        Program p = make(Code, True);
        p.callFunction("save_nested");
        delete_program(p);
    },
    "data-renews": sub () {
        Program p = make(Code, True);
        p.callFunction("save_data");
        delete_program(p);
    },
    "family-data-renews": sub () {
        # the data of a Program that shares the thread-local data of the Program deleted, and outlives it
        Program p = make(Code, True);
        Program m = p.callFunction("make_member", Code);
        delete_program(p);
        delete_program(m);
    },
};

string name = shift ARGV;
Cases{name}();
# the host goes on: another Program is created, runs and is deleted
{
    Program other = make("string sub ok() { return \"ok\"; }");
    stderr.printf("+other %s\n", other.callFunction("ok"));
}
stderr.printf("+host goes on\n");
stdout.print("end\n");
