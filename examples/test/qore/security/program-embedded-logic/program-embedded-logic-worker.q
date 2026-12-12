#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the worker of program-embedded-logic.qtest (qore#9125): code restricted with PO_NO_EMBEDDED_LOGIC is refused the
# APIs of the EMBEDDED_LOGIC functional domain on a Program, Expression or debugger object that the host gives it, in
# each form of call: a typed call (refused when the code is parsed), an untyped call, call_object_method() and a call
# or method reference (refused when the call is made); code without the option is not refused, and the methods that
# are exempted from the domain are allowed to restricted code; the cases are the lines of method-cases.txt; takes the
# execution mode of the Programs that it creates as its argument, prints a line for each check that fails and ends
# with "checks=<n> failures=<n>"

%modern
%allow-debugger
%allow-injection
%no-child-restrictions

const Modes = {
    "ast": EM_AST,
    "ir": EM_IR,
    "jit": EM_JIT,
    "tiered": EM_TIERED,
};

#! the options of the Programs of the code that is checked, and of the Programs of the host that it is given
const BaseOptions = PO_MODERN | PO_ALLOW_DEBUGGER | PO_ALLOW_INJECTION;

#! the code of the Programs of the host that the checked code is given
const TargetSource = "
our int g = 1;
int sub f() { return 1; }
class C { static int m() { return 1; } }
hashdecl H { int a = 1; }
ProgramControl sub get_pc() { return ProgramControl::getProgram(); }
";

#! a debugger of the host that is given to the checked code
class HostDebug inherits DebugProgram {
    onAttach(ProgramControl pgm, reference rs, reference rts) {}
    onDetach(ProgramControl pgm, reference rs, reference rts) {}
    onStep(ProgramControl pgm, int block, *int sid, *int bid, reference flow, reference rs, reference rts) {}
    onFunctionEnter(ProgramControl pgm, int sid, reference rs, reference rts) {}
    onFunctionExit(ProgramControl pgm, int sid, reference value, reference rs, reference rts) {}
    onException(ProgramControl pgm, int sid, hash<auto> ex, reference dismiss, reference rs, reference rts) {}
    onExit(ProgramControl pgm, int sid, reference value, reference rs, reference rts) {}
}

#! the forms of each kind of case: {kind: {form: format}}; the arguments of a format are the class, the method or
#! function, the arguments and the arguments after a comma
const Forms = {
    "method": {
        "typed": "return p.%s(%s);",
        "untyped": "return p.%s(%s);",
        "call_object_method": "return call_object_method(p, \"%s\"%s);",
        "reference": "code c = \\p.%s(); return c(%s);",
    },
    "abstract": {
        "typed": "return p.%s(%s);",
        "untyped": "return p.%s(%s);",
        "call_object_method": "return call_object_method(p, \"%s\"%s);",
        "reference": "code c = \\p.%s(); return c(%s);",
    },
    "exempt": {
        "typed": "return p.%s(%s);",
        "untyped": "return p.%s(%s);",
    },
    "static": {
        "typed": "return %s::%s(%s);",
        "reference": "code c = get_call_reference(\"%s::%s\"); return c(%s);",
    },
    "static-exempt": {
        "typed": "return %s::%s(%s);",
        "reference": "code c = get_call_reference(\"%s::%s\"); return c(%s);",
    },
    "ctor": {
        "typed": "return new %s(%s);",
        "create_object": "return create_object(\"%s\"%s);",
    },
    "func": {
        "typed": "return %s(%s);",
        "call_function": "return call_function(\"%s\"%s);",
        "reference": "code c = get_call_reference(\"%s\"); return c(%s);",
    },
};

ExecMode mode = Modes{ARGV[0] ?? ""} ?? EM_AST;
int checks;
int failures;

Program sub new_target() {
    Program p(BaseOptions);
    p.setExecMode(mode);
    p.parse(TargetSource, "target");
    return p;
}

#! the objects that the host gives the checked code
hash<auto> sub objects(Program target) {
    return {
        "pc": target.callFunction("get_pc"),
        "pgm": new_target(),
        "bp": new Breakpoint(),
        "q": new Queue(),
        "tz": new TimeZone("UTC"),
        "sm": new SandboxManager(),
        "po": new ParseOptions(PO_NO_NETWORK),
        "obj": new Mutex(),
        "bin": Serializable::serialize(1),
        "info": Serializable::serializeToData(1),
        "dbt": <DataBreakpointTarget>{"var": "g"},
    };
}

#! the object of the class of a case that the host gives the checked code
auto sub receiver(string cls, Program target, hash<auto> o) {
    switch (cls) {
        case "Program": return target;
        case "ProgramControl": return o.pc;
        case "DebugProgram": return new HostDebug();
        case "Breakpoint": return new Breakpoint();
        case "Expression": return new Expression(target, "1", "e");
    }
    throw "TEST-ERROR", sprintf("unknown class %y", cls);
}

#! the abstract classes of the cases, whose constructors the checked code calls through a subclass that it declares
const AbstractSubclasses = {
    "DebugProgram": "class ChildDebug inherits DebugProgram {
    onAttach(ProgramControl pgm, reference rs, reference rts) {}
    onDetach(ProgramControl pgm, reference rs, reference rts) {}
    onStep(ProgramControl pgm, int block, *int sid, *int bid, reference flow, reference rs, reference rts) {}
    onFunctionEnter(ProgramControl pgm, int sid, reference rs, reference rts) {}
    onFunctionExit(ProgramControl pgm, int sid, reference value, reference rs, reference rts) {}
    onException(ProgramControl pgm, int sid, hash<auto> ex, reference dismiss, reference rs, reference rts) {}
    onExit(ProgramControl pgm, int sid, reference value, reference rs, reference rts) {}
}
",
};

#! returns the source of the code of a case in a form
string sub source(string kind, string cls, string name, string args, string form) {
    string fmt = Forms{kind}{form};
    string prelude;
    if (kind == "ctor" && AbstractSubclasses{cls}) {
        prelude = AbstractSubclasses{cls};
        cls = "ChildDebug";
    }
    string after = args != "" ? ", " + args : "";
    string body;
    switch (form) {
        case "call_object_method":
        case "create_object":
        case "call_function":
            body = sprintf(fmt, kind == "func" ? name : (kind == "ctor" ? cls : name), after);
            break;
        default:
            if (kind == "static" || kind == "static-exempt") {
                body = sprintf(fmt, cls, name, args);
            } else if (kind == "ctor") {
                body = sprintf(fmt, cls, args);
            } else {
                body = sprintf(fmt, name, args);
            }
    }
    string ptype = (form == "typed" && (kind == "method" || kind == "abstract" || kind == "exempt")) ? cls
        : "auto";
    return sprintf("%sauto sub t(%s p, hash<auto> o) { auto r1; auto r2; auto r3; %s }", prelude ?? "", ptype,
        body);
}

#! runs the code of a case in a new Program; returns the phase that it ended in ("parse", "call" or "ok") and the
#! exception
hash<auto> sub run(bool restricted, string src, auto recv, hash<auto> o) {
    Program c(BaseOptions | (restricted ? PO_NO_EMBEDDED_LOGIC : 0));
    c.setExecMode(mode);
    try {
        c.parse(src, "case");
    } catch (hash<ExceptionInfo> ex) {
        return {"phase": "parse", "ex": ex};
    }
    try {
        c.callFunction("t", recv, o);
    } catch (hash<ExceptionInfo> ex) {
        return {"phase": "call", "ex": ex};
    }
    return {"phase": "ok"};
}

#! True if the exception refuses the EMBEDDED_LOGIC domain
bool sub refused(*hash<auto> ex) {
    return ex && ex.desc =~ /functional domain: .*EMBEDDED_LOGIC/;
}

sub fail(string what, hash<auto> r) {
    ++failures;
    printf("FAIL %s: %s%s\n", what, r.phase, r.ex ? sprintf(": %s: %s", r.ex.err, r.ex.desc) : "");
}

sub check(string kind, string cls, string name, string args) {
    foreach string form in (keys Forms{kind}) {
        string src = source(kind, cls, name, args, form);
        foreach bool restricted in ((True, False)) {
            Program target = new_target();
            hash<auto> o = objects(target);
            auto recv = cls == "-" ? NOTHING : receiver(cls, target, o);
            hash<auto> r = run(restricted, src, recv, o);
            ++checks;
            string what = sprintf("%s %s %s(%s) %s %s", kind, cls, name, args, form,
                restricted ? "restricted" : "unrestricted");
            bool exempt = kind =~ /exempt/;
            if (restricted && kind == "abstract" && form != "typed") {
                # a call resolved at run time reaches the implementation in the class of the host, which is the
                # host's code (as a function that the host imports into the Program is)
                if (r.phase != "ok") {
                    fail(what + " (expected the implementation of the host to run)", r);
                }
            } else if (restricted && kind == "ctor" && AbstractSubclasses{cls}) {
                # a subclass of a class of the domain that the code declares is refused when it is parsed
                if (r.phase != "parse" || r.ex.err != "ILLEGAL-CLASS-DEFINITION") {
                    fail(what + " (expected the subclass to be refused at parse)", r);
                }
            } else if (restricted && !exempt) {
                # refused when the code is parsed for a typed call, when the call is made otherwise
                string phase = (form == "typed") ? "parse" : "call";
                if (r.phase != phase || !refused(r.ex)) {
                    fail(what + sprintf(" (expected a refusal at %s)", phase), r);
                }
            } else if (r.phase == "parse" || refused(r.ex)) {
                # allowed: other errors of the call (such as an argument that the method does not accept) do not
                # matter, only that the code parses and the domain is not refused
                fail(what + " (expected no refusal)", r);
            }
        }
    }
}

int lines;
foreach string line in (ReadOnlyFile::readTextFile(get_script_dir() + "method-cases.txt").split("\n")) {
    line = trim(line);
    if (!line || line[0] == "#") {
        continue;
    }
    *list<string> m = (line =~ x/^(\S+)\s+(\S+)\s+(\S+)\s*(.*)$/);
    if (!m) {
        throw "TEST-ERROR", sprintf("invalid line %y", line);
    }
    ++lines;
    check(m[0], m[1], m[2], m[3]);
}
printf("lines=%d checks=%d failures=%d\n", lines, checks, failures);
