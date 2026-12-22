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
int checks = 0;
int failures = 0;
int dispatch_chunks = 0;

Program sub new_target() {
    Program p(BaseOptions);
    p.setExecMode(mode);
    p.parse(TargetSource, "target");
    return p;
}

#! immutable helper objects shared across checks
const StaticObjects = {
    "tz": new TimeZone("UTC"),
    "po": new ParseOptions(PO_NO_NETWORK),
    "bin": Serializable::serialize(1),
    "info": Serializable::serializeToData(1),
    "dbt": <DataBreakpointTarget>{"var": "g"},
};

#! the objects that the host gives the checked code; only constructs per-check objects that the case references
hash<auto> sub objects(Program target, *ProgramControl cached_pc, bool needs_pc, bool needs_pgm,
        *Program shared_pgm, bool fresh_mutables) {
    hash<auto> o = StaticObjects;
    if (needs_pc) {
        o.pc = cached_pc ?? target.callFunction("get_pc");
    }
    if (needs_pgm) {
        o.pgm = shared_pgm ?? new_target();
    }
    if (fresh_mutables) {
        o.bp = new Breakpoint();
        o.q = new Queue();
        o.sm = new SandboxManager();
        o.obj = new Mutex();
    }
    return o;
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

#! returns the body, parameter type, and standalone source of a case in a form
hash<auto> sub source_parts(string kind, string cls, string name, string args, string form, string fn) {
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
    string func_src = sprintf("auto sub %s(%s p, hash<auto> o) { auto r1; auto r2; auto r3; %s }\n", fn, ptype,
        body);
    return {
        "ptype": ptype,
        "body": body,
        "full_src": (prelude ?? "") + func_src,
    };
}

#! runs the code of a case in a new Program; returns the phase that it ended in ("parse", "call" or "ok") and the
#! exception; builds the host objects only if parsing succeeds
hash<auto> sub run_standalone(hash<auto> c, *Program shared_target, *ProgramControl shared_pc,
        *Program shared_pgm) {
    Program p(BaseOptions | (c.restricted ? PO_NO_EMBEDDED_LOGIC : 0));
    p.setExecMode(mode);
    try {
        p.parse(c.full_src, "case");
    } catch (hash<ExceptionInfo> ex) {
        return {"phase": "parse", "ex": ex};
    }
    Program target = shared_target ?? new_target();
    hash<auto> o = objects(target, shared_target ? shared_pc : NOTHING, c.needs_pc, c.needs_pgm, shared_pgm,
        c.needs_mutables);
    auto recv = c.cls == "-" ? NOTHING : receiver(c.cls, target, o);
    try {
        p.callFunction(c.fn, recv, o);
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

sub verify(hash<auto> c, hash<auto> r) {
    ++checks;
    if (r.ex && r.ex.err == "TEST-ERROR") {
        fail(c.what + " (internal test error)", r);
        return;
    }
    if (c.restricted && c.kind == "abstract" && c.form != "typed") {
        # a call resolved at run time reaches the implementation in the class of the host, which is the
        # host's code (as a function that the host imports into the Program is)
        if (r.phase != "ok") {
            fail(c.what + " (expected the implementation of the host to run)", r);
        }
    } else if (c.restricted && c.kind == "ctor" && AbstractSubclasses{c.cls}) {
        # a subclass of a class of the domain that the code declares is refused when it is parsed
        if (r.phase != "parse" || r.ex.err != "ILLEGAL-CLASS-DEFINITION") {
            fail(c.what + " (expected the subclass to be refused at parse)", r);
        }
    } else if (c.restricted && !c.exempt) {
        # refused when the code is parsed for a typed call, when the call is made otherwise
        string phase = (c.form == "typed") ? "parse" : "call";
        if (r.phase != phase || !refused(r.ex)) {
            fail(c.what + sprintf(" (expected a refusal at %s)", phase), r);
        }
    } else if (r.phase == "parse" || refused(r.ex)) {
        # allowed: other errors of the call (such as an argument that the method does not accept) do not
        # matter, only that the code parses and the domain is not refused
        fail(c.what + " (expected no refusal)", r);
    }
}

#! maximum cases per dispatch function so every chunk stays well within the LLVM JIT instruction limit
const MaxCasesPerChunk = 40;

#! runs a batch of cases expected to parse cleanly in one Program, chunked into dispatch functions of at most
#! MaxCasesPerChunk cases per parameter type so every chunk compiles natively in JIT and tiered modes; warms each
#! chunk with id -1 before its first case so call-time refusals execute from native code; falls back to per-case
#! Programs if parsing fails and reports the batch error if every standalone case passes
sub run_batch(bool restricted, list<hash<auto>> batch, string prelude, Program shared_target,
        ProgramControl shared_pc, *Program shared_pgm) {
    if (!batch) {
        return;
    }
    hash<string, list<string>> cases_by_chunk = {};
    hash<string, int> count_by_ptype = {};
    hash<string, string> chunk_by_id = {};
    foreach hash<auto> c in (batch) {
        int num = count_by_ptype{c.ptype} ?? 0;
        count_by_ptype{c.ptype} = num + 1;
        string k = sprintf("%s_%d", c.ptype, num / MaxCasesPerChunk);
        chunk_by_id{c.id} = k;
        if (!cases_by_chunk{k}) {
            cases_by_chunk{k} = ();
        }
        push cases_by_chunk{k}, sprintf("        case %d: { ran = True; %s }\n", c.id, c.body);
    }
    dispatch_chunks += cases_by_chunk.size();
    string src = prelude;
    foreach hash<auto> i in (cases_by_chunk.pairIterator()) {
        string ptype = (i.key =~ x/^(.*)_/)[0];
        src += sprintf("auto sub dispatch_%s(int id, %s p, hash<auto> o, reference ran) {\n"
            "    auto r1; auto r2; auto r3;\n"
            "    switch (id) {\n"
            "        case -1: return;\n"
            "%s"
            "        default: throw \"TEST-ERROR\", sprintf(\"missing case id %%d\", id);\n"
            "    }\n"
            "}\n", i.key, ptype, i.value.join(""));
    }
    Program p(BaseOptions | (restricted ? PO_NO_EMBEDDED_LOGIC : 0));
    p.setExecMode(mode);
    try {
        p.parse(src, restricted ? "restricted-batch" : "unrestricted-batch");
    } catch (hash<ExceptionInfo> ex) {
        # isolate the case(s) that failed to parse; if all cases parse standalone, report the broken batch
        int before_failures = failures;
        foreach hash<auto> c in (batch) {
            bool fresh = !restricted && c.cls == "Program" && c.kind == "method";
            verify(c, run_standalone(c, fresh ? NOTHING : shared_target, fresh ? NOTHING : shared_pc,
                restricted ? shared_pgm : NOTHING));
        }
        if (failures == before_failures) {
            fail(sprintf("%s-batch parse (fallback found no failing case)",
                restricted ? "restricted" : "unrestricted"), {"phase": "parse", "ex": ex});
        }
        return;
    }
    hash<string, bool> warmed = {};
    foreach hash<auto> c in (batch) {
        bool fresh = !restricted && c.cls == "Program" && c.kind == "method";
        Program target = fresh ? new_target() : shared_target;
        hash<auto> o = objects(target, fresh ? NOTHING : shared_pc, c.needs_pc, c.needs_pgm,
            restricted ? shared_pgm : NOTHING, c.needs_mutables);
        auto recv = c.cls == "-" ? NOTHING : receiver(c.cls, target, o);
        string chunk = chunk_by_id{c.id};
        string dfn = "dispatch_" + chunk;
        if (!warmed{chunk}) {
            warmed{chunk} = True;
            bool warm_ran = False;
            p.callFunction(dfn, -1, recv, o, \warm_ran);
        }
        bool ran = False;
        try {
            p.callFunction(dfn, c.id, recv, o, \ran);
            if (!ran) {
                ++checks;
                fail(c.what + " (case body did not run)", {"phase": "ok"});
                continue;
            }
            verify(c, {"phase": "ok"});
        } catch (hash<ExceptionInfo> ex) {
            if (!ran && ex.err != "TEST-ERROR") {
                ++checks;
                fail(c.what + " (case body did not run)", {"phase": "call", "ex": ex});
                continue;
            }
            verify(c, {"phase": "call", "ex": ex});
        }
    }
}

int lines;
int seq;
list<hash<auto>> standalone_cases = ();
list<hash<auto>> restricted_batch = ();
list<hash<auto>> unrestricted_batch = ();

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
    string kind = m[0];
    string cls = m[1];
    string name = m[2];
    string args = m[3];
    bool exempt = kind =~ /exempt/;
    bool needs_pc = cls == "ProgramControl" || (args =~ /\bo\.pc\b/);
    bool needs_pgm = args =~ /\bo\.pgm\b/;
    bool needs_mutables = args =~ /\bo\.(bp|q|sm|obj)\b/;
    foreach string form in (keys Forms{kind}) {
        foreach bool restricted in ((True, False)) {
            int id = ++seq;
            string fn = sprintf("t_%d", id);
            hash<auto> parts = source_parts(kind, cls, name, args, form, fn);
            bool expect_parse_fail = restricted
                && ((kind == "ctor" && AbstractSubclasses{cls}) || (!exempt && form == "typed"));
            bool mutates_caller = !restricted && kind == "func" && name == "parse";
            hash<auto> c = {
                "id": id,
                "kind": kind,
                "cls": cls,
                "name": name,
                "args": args,
                "form": form,
                "restricted": restricted,
                "exempt": exempt,
                "what": sprintf("%s %s %s(%s) %s %s", kind, cls, name, args, form,
                    restricted ? "restricted" : "unrestricted"),
                "fn": fn,
                "ptype": parts.ptype,
                "body": parts.body,
                "full_src": parts.full_src,
                "needs_pc": needs_pc,
                "needs_pgm": needs_pgm,
                "needs_mutables": needs_mutables,
            };
            if (expect_parse_fail || mutates_caller) {
                push standalone_cases, c;
            } else if (restricted) {
                push restricted_batch, c;
            } else {
                push unrestricted_batch, c;
            }
        }
    }
}

# restricted checks never mutate the host target (calls are refused before running, or are read-only / empty
# host callbacks), so they share one host target and one o.pgm target; unrestricted non-Program-method checks
# share a separate host target, while unrestricted Program methods each get a fresh target
Program restricted_target = new_target();
ProgramControl restricted_pc = restricted_target.callFunction("get_pc");
Program restricted_pgm_arg = new_target();
Program unrestricted_target = new_target();
ProgramControl unrestricted_pc = unrestricted_target.callFunction("get_pc");

foreach hash<auto> c in (standalone_cases) {
    verify(c, run_standalone(c, c.restricted ? restricted_target : unrestricted_target,
        c.restricted ? restricted_pc : unrestricted_pc, c.restricted ? restricted_pgm_arg : NOTHING));
}
run_batch(True, restricted_batch, "", restricted_target, restricted_pc, restricted_pgm_arg);
run_batch(False, unrestricted_batch, AbstractSubclasses.values().join(""), unrestricted_target,
    unrestricted_pc, NOTHING);

printf("chunks=%d\n", dispatch_chunks);
printf("lines=%d checks=%d failures=%d\n", lines, checks, failures);
