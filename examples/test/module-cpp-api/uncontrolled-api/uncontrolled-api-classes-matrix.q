#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# The equivalence matrix of the restriction classes of uncontrolled APIs (qore#7832); see
# uncontrolled-api-restriction-classes.qtest, which runs it in every execution mode
#
# usage: uncontrolled-api-classes-matrix.q <ast|ir|jit|tiered>
#
# For each set of restrictions (Options) and each path by which code reaches an uncontrolled API (Paths), a Program
# with the restrictions and the given execution mode (a Program created at run time does not take the --exec-mode of
# the process) parses and runs the code of the path; the script prints one line for each:
#   <options>|<path>|<result>
# where the result is the value that the code returns, or the code of the exception that refuses it.  The test checks
# that each class of QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS gives the results of PO_NO_UNCONTROLLED_APIS for the
# builtins of a module that does not enforce it, and the results without restrictions for those that do.

%modern
%no-child-restrictions

%prepend-module-path "${SCRIPT_DIR}"
%requires uncontrolledprobe
%requires uncontrolledenforce

const Modes = {
    "ast": EM_AST,
    "ir": EM_IR,
    "jit": EM_JIT,
    "tiered": EM_TIERED,
};

#! the sets of restrictions; the classes are derived from Qore::UNCONTROLLED_API_RESTRICTION_DOMAINS
const Options = {
    # the baseline
    "uncontrolled": PO_NO_UNCONTROLLED_APIS,
    "filesystem": PO_NO_FILESYSTEM,
    "network": PO_NO_NETWORK,
    "external-process": PO_NO_EXTERNAL_PROCESS,
    # not classes: process and thread control (qore#7832 decision D1)
    "process-control": PO_NO_PROCESS_CONTROL,
    "process-thread-control": PO_NO_PROCESS_CONTROL | PO_NO_THREAD_CONTROL,
    # the trusted mapper Programs of Qorus: decision-dependent (the set of classes is on hold)
    "qorus-mapper": PO_LOCKDOWN & ~(PO_NO_MODULES | PO_NO_UNCONTROLLED_APIS),
    # the control
    "none": 0,
};

#! the code of the paths: each defines t(), which the Program calls with a probe that the host created (lent) and an
#! object of the host whose user method uses a probe; the result is the value, or the code of the exception
const Paths = {
    # the variant or class is found when the code is parsed
    "parse-new": "auto sub t(auto lent, auto host) { return (new UncontrolledProbe::Probe()).value(); }",
    "parse-static": "auto sub t(auto lent, auto host) { return UncontrolledProbe::Probe::staticWithDefault(); }",
    "parse-function": "auto sub t(auto lent, auto host) { return UncontrolledProbe::call(); }",
    "parse-call-ref": "auto sub t(auto lent, auto host) { code c = \\UncontrolledProbe::call(); return c(); }",
    "parse-inherit": "class X inherits UncontrolledProbe::Probe {} auto sub t(auto lent, auto host) { "
        "return (new X()).value(); }",
    "parse-typed-method": "auto sub t(UncontrolledProbe::Probe lent, auto host) { return lent.value(); }",
    "parse-fs-new": "auto sub t(auto lent, auto host) { return (new UncontrolledProbe::FsProbe()).value(); }",
    "parse-enf-new": "auto sub t(auto lent, auto host) { return (new UncontrolledEnforce::EnfProbe()).value(); }",
    "parse-enf-function": "auto sub t(auto lent, auto host) { return UncontrolledEnforce::enfCall(); }",
    # the variant or class is found when the code runs
    "create-object": "auto sub t(auto lent, auto host) { object o = create_object(\"UncontrolledProbe::Probe\"); "
        "return o.value(); }",
    "call-function": "auto sub t(auto lent, auto host) { return call_function(\"UncontrolledProbe::call\"); }",
    "call-object-method": "auto sub t(auto lent, auto host) { return call_object_method(lent, \"value\"); }",
    "fs-create-object": "auto sub t(auto lent, auto host) { "
        "object o = create_object(\"UncontrolledProbe::FsProbe\"); return o.value(); }",
    "enf-create-object": "auto sub t(auto lent, auto host) { "
        "object o = create_object(\"UncontrolledEnforce::EnfProbe\"); return o.value(); }",
    "enf-call-function": "auto sub t(auto lent, auto host) { "
        "return call_function(\"UncontrolledEnforce::enfCall\"); }",
    # a class that the probe module creates for the Program at run time: the default, and a class that enforces
    # the file-system class
    "dynamic-default": "auto sub t(auto lent, auto host) { UncontrolledProbe::dynamicClass(\"D0\", -1); "
        "object o = create_object(\"UncontrolledDyn::D0\"); return o.value(); }",
    "dynamic-fs": "auto sub t(auto lent, auto host) { UncontrolledProbe::dynamicClass(\"D1\", DOM_FILESYSTEM); "
        "object o = create_object(\"UncontrolledDyn::D1\"); return o.value(); }",
    # a class that the enforcing module creates at run time in a QoreModuleEnforcementScope
    "scope-class": "auto sub t(auto lent, auto host) { UncontrolledEnforce::scopeClass(\"S0\"); "
        "object o = create_object(\"UncontrolledEnfDyn::S0\"); return o.value(); }",
    # capabilities: a probe that the host created and lent, and a user method of the host that uses a probe
    "lent-object": "auto sub t(auto lent, auto host) { return lent.value(); }",
    "host-method": "auto sub t(auto lent, auto host) { return host.run(); }",
    # a closure that the restricted code created and the host calls
    "closure": "auto sub t(auto lent, auto host) { return auto sub () { "
        "return call_function(\"UncontrolledProbe::call\"); }; }",
    # a thread that the restricted code starts
    "background": "auto sub t(auto lent, auto host) { Queue q(); background sub () { "
        "try { q.push(call_function(\"UncontrolledProbe::call\")); } "
        "catch (hash<ExceptionInfo> ex) { q.push(ex.err); } }(); return q.get(); }",
    # module commands: by a directive, at run time, and what the module API reports to a module function
    "command-directive": "%module-cmd(uncontrolledprobe) uc\nauto sub t(auto lent, auto host) { return \"ok\"; }",
    "command-runtime": "auto sub t(auto lent, auto host) { Program::issueModuleCmd(\"uncontrolledprobe\", \"uc\"); "
        "return \"ok\"; }",
    "enf-command-runtime": "auto sub t(auto lent, auto host) { "
        "Program::issueModuleCmd(\"uncontrolledenforce\", \"uc\"); return \"ok\"; }",
    "caller-restrictions": "auto sub t(auto lent, auto host) { "
        "return UncontrolledProbe::callerRestrictions(0) ? \"CALLER-RESTRICTED\" : \"allowed\"; }",
    "caller-restrictions-enf": "auto sub t(auto lent, auto host) { "
        "return UncontrolledProbe::callerRestrictions(DOM_FILESYSTEM | DOM_NETWORK) ? \"CALLER-RESTRICTED\" "
        ": \"allowed\"; }",
    # a library module that declares the uncontrolled-API domain: a capability of its own
    "library-module": "%requires UncontrolledApiLib\nauto sub t(auto lent, auto host) { "
        "return uncontrolled_lib_value(); }",
    "library-module-dynamic": "%requires UncontrolledApiLib\nauto sub t(auto lent, auto host) { "
        "return uncontrolled_lib_dynamic_value(); }",
    # qore#7860: the Program that library code creates for restricted code takes on its restrictions
    "library-new-program": "%requires UncontrolledApiLibProgram\nauto sub t(auto lent, auto host) { "
        "return uncontrolled_lib_pgm_new_program(); }",
};

#! a class of the host whose user method uses a probe: the host's code
class HostUser {
    auto run() {
        return (new UncontrolledProbe::Probe()).value();
    }
}

#! runs \a c and returns its value, or the code of the exception
auto sub run(code c) {
    try {
        return c();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

*string mode_name = ARGV[0];
if (!mode_name || !exists Modes{mode_name}) {
    stderr.printf("usage: %s <%s>\n", get_script_name(), (keys Modes).join("|"));
    exit(2);
}
auto mode = Modes{mode_name};

# a library module that declares the uncontrolled-API domain, loaded first by code without restrictions: the Programs
# that it creates for restricted code take the restrictions of that code (qore#7860)
load_module("UncontrolledApiLibProgram");

# a library module that declares the uncontrolled-API domain, loaded first by code restricted from the file system:
# it is trusted with what uncontrolled APIs reach, whatever the code that loads it first
{
    Program first(PO_NEW_STYLE | PO_NO_FILESYSTEM);
    first.setExecMode(mode);
    printf("first-load|library-module|%y\n", run(auto sub () {
        first.parse("%modern\n%requires UncontrolledApiLib\nauto sub t() { return uncontrolled_lib_value(); }",
            "uncontrolled-api-lib-first");
        return first.callFunction("t");
    }));
    # the same, loaded first by code restricted from external processes: the module's own Program has the restriction,
    # which does not refuse its code at parse time nor at run time, for callers that do not impose it themselves
    Program ext_first(PO_NEW_STYLE | PO_NO_EXTERNAL_PROCESS);
    ext_first.setExecMode(mode);
    printf("first-load|library-module-ext|%y\n", run(auto sub () {
        ext_first.parse("%modern\n%requires UncontrolledApiLibExt\nauto sub t() { "
            "return uncontrolled_lib_ext_value(); }", "uncontrolled-api-lib-ext-first");
        return ext_first.callFunction("t");
    }));
    printf("first-load|library-module-ext-dynamic|%y\n", run(auto sub () {
        return ext_first.callFunction("uncontrolled_lib_ext_dynamic_value");
    }));
    Program ext_user(PO_NEW_STYLE);
    ext_user.setExecMode(mode);
    printf("first-load|library-module-ext-dynamic-unrestricted|%y\n", run(auto sub () {
        ext_user.parse("%modern\n%requires UncontrolledApiLibExt\nauto sub t() { "
            "return uncontrolled_lib_ext_dynamic_value(); }", "uncontrolled-api-lib-ext-user");
        return ext_user.callFunction("t");
    }));
    # callers under a sandbox, restricted from external processes or with the baseline restriction: the module's
    # declaration of the uncontrolled-API domain lifts the baseline restriction from its code (qore#8643), not the
    # class that the caller imposes (qore#7832)
    foreach hash<auto> i in ({"sandboxed": PO_NO_EXTERNAL_PROCESS,
            "sandboxed-baseline": PO_NO_UNCONTROLLED_APIS}.pairIterator()) {
        foreach bool trusting in ((True, False)) {
            SandboxManager ext_sm();
            if (trusting) {
                ext_sm.setUncontrolledApiPolicy(True);
                ext_sm.setFilesystemDefaultPolicy(True);
                ext_sm.setNetworkDefaultPolicy(True);
                ext_sm.setNetworkBindDefaultPolicy(True);
            }
            Program ext_sandboxed(PO_NEW_STYLE | i.value);
            ext_sandboxed.setExecMode(mode);
            ext_sandboxed.setSandboxManager(ext_sm);
            printf("first-load|library-module-ext-dynamic-%s-%s|%y\n", i.key, trusting ? "trusting" : "refusing",
                run(auto sub () {
                ext_sandboxed.parse("%modern\n%requires UncontrolledApiLibExt\nauto sub t() { "
                    "return uncontrolled_lib_ext_dynamic_value(); }", "uncontrolled-api-lib-ext-sandboxed");
                return ext_sandboxed.callFunction("t");
            }));
        }
    }
    # a library module that declares a restriction class (EXTERNAL_PROCESS) as well as the uncontrolled-API domain,
    # called by a sandboxed caller that imposes the class: the declaration lifts the class from the module's own
    # builtin calls of that domain (qore#8523), not from the uncontrolled APIs that it calls, which the caller's
    # class still refuses, as for a module that does not declare it (qore#7832)
    foreach bool trusting in ((True, False)) {
        SandboxManager decl_sm();
        if (trusting) {
            decl_sm.setUncontrolledApiPolicy(True);
            decl_sm.setFilesystemDefaultPolicy(True);
            decl_sm.setNetworkDefaultPolicy(True);
            decl_sm.setNetworkBindDefaultPolicy(True);
        }
        Program decl_sandboxed(PO_NEW_STYLE | PO_NO_EXTERNAL_PROCESS);
        decl_sandboxed.setExecMode(mode);
        decl_sandboxed.setSandboxManager(decl_sm);
        string sb = trusting ? "trusting" : "refusing";
        # the paths of the declaring module and of the control, the module that declares only the uncontrolled-API
        # domain (UncontrolledApiLibExt): a class found at run time and when the module is parsed, and a function
        # found at run time
        hash<string, string> calls = {
            "ext-decl-dynamic": "uncontrolled_lib_ext_decl_dynamic_value",
            "ext-decl-fixed": "uncontrolled_lib_ext_decl_value",
            "ext-decl-call-function": "uncontrolled_lib_ext_decl_call_function",
            "ext-fixed": "uncontrolled_lib_ext_value",
            "ext-call-function": "uncontrolled_lib_ext_call_function",
        };
        # the functions of the modules that return a call reference that the module's code creates
        hash<string, string> refs = {
            "ext-decl-ref": "uncontrolled_lib_ext_decl_probe_ref",
            "ext-ref": "uncontrolled_lib_ext_probe_ref",
        };
        try {
            decl_sandboxed.parse("%modern\n%requires UncontrolledApiLibExtDecl\n%requires UncontrolledApiLibExt\n"
                "auto sub run(code c) { try { return c(); } catch (hash<ExceptionInfo> ex) { return ex.err; } }\n"
                + (foldl $1 + $2, (map sprintf("auto sub t_%s() { return run(\\%s()); }\n", replace($1.key, "-", "_"),
                    $1.value), calls.pairIterator()))
                + (foldl $1 + $2, (map sprintf("code sub r_%s(object o) { return %s(o); }\n", replace($1.key, "-", "_"),
                    $1.value), refs.pairIterator())), "uncontrolled-api-lib-ext-decl-sandboxed");
            foreach hash<auto> c in (calls.pairIterator()) {
                printf("first-load|library-module-%s-sandboxed-%s|%y\n", c.key, sb, run(auto sub () {
                    return decl_sandboxed.callFunction("t_" + replace(c.key, "-", "_"));
                }));
            }
            # a call reference that the module's code creates for the sandboxed caller to a method of a probe that
            # the host lends, called by the host afterwards: checked against the restrictions of the code that created
            # it, whose class the declaration of the module does not lift (qore#7832)
            UncontrolledProbe::Probe lent_probe();
            foreach string key in (keys refs) {
                printf("first-load|library-module-%s-sandboxed-%s|%y\n", key, sb, run(auto sub () {
                    code c = decl_sandboxed.callFunction("r_" + replace(key, "-", "_"), lent_probe);
                    return c();
                }));
            }
        } catch (hash<ExceptionInfo> ex) {
            foreach string key in (keys calls + keys refs) {
                printf("first-load|library-module-%s-sandboxed-%s|%y\n", key, sb, ex.err);
            }
        }
    }
    # code of restricted callers that a library module loaded first by code restricted from every restriction class
    # parses in its own Program (qore#7860 takes the caller's restrictions there; the library's relief of uncontrolled
    # APIs must not reach the code: refused as the baseline is) and in an evaluation Program of it; the first loader
    # has every class, so that the library's Program has the relief of each of them
    {
        Program parse_first(PO_NEW_STYLE | PO_NO_FILESYSTEM | PO_NO_NETWORK | PO_NO_EXTERNAL_PROCESS);
        parse_first.setExecMode(mode);
        parse_first.parse("%modern\n%requires UncontrolledApiLibParse\nauto sub t() { return 1; }",
            "uncontrolled-api-lib-parse-first");
    }
    foreach hash<auto> i in ({"filesystem": PO_NO_FILESYSTEM, "network": PO_NO_NETWORK,
            "external-process": PO_NO_EXTERNAL_PROCESS, "uncontrolled": PO_NO_UNCONTROLLED_APIS, "none": 0}
            .pairIterator()) {
        Program pp(PO_NEW_STYLE | i.value);
        pp.setExecMode(mode);
        pp.parse("%modern\n%requires UncontrolledApiLibParse\n"
            "auto sub run(code c) { try { return c(); } catch (hash<ExceptionInfo> ex) { return ex.err; } }\n"
            "auto sub own() { return run(auto sub () { "
            "return uncontrolled_lib_parse_own(\"(new UncontrolledProbe::Probe()).value()\"); }); }\n"
            "auto sub eval() { return run(auto sub () { "
            "return uncontrolled_lib_parse_eval(\"(new UncontrolledProbe::Probe()).value()\"); }); }",
            "uncontrolled-api-lib-parse-" + i.key);
        printf("first-load|library-parse-own-%s|%y\n", i.key, run(auto sub () { return pp.callFunction("own"); }));
        printf("first-load|library-parse-eval-%s|%y\n", i.key, run(auto sub () { return pp.callFunction("eval"); }));
    }
    # the same for sandboxed callers: one whose sandbox allows uncontrolled APIs but restricts the file system and the
    # network (a new manager's defaults), and one whose sandbox refuses them
    foreach hash<auto> i in ({"sandboxed-allowing": True, "sandboxed-refusing": False}.pairIterator()) {
        SandboxManager sm();
        sm.setUncontrolledApiPolicy(i.value);
        Program sp(PO_NEW_STYLE);
        sp.setExecMode(mode);
        sp.setSandboxManager(sm);
        sp.parse("%modern\n%requires UncontrolledApiLibParse\n"
            "auto sub run(code c) { try { return c(); } catch (hash<ExceptionInfo> ex) { return ex.err; } }\n"
            "auto sub own() { return run(auto sub () { "
            "return uncontrolled_lib_parse_own(\"(new UncontrolledProbe::Probe()).value()\"); }); }",
            "uncontrolled-api-lib-parse-" + i.key);
        printf("first-load|library-parse-own-%s|%y\n", i.key, run(auto sub () { return sp.callFunction("own"); }));
    }

    # reflection objects bound to the Program of a library module loaded first by restricted code, which the library
    # hands to that code: the code is refused them as with the baseline restriction
    foreach hash<auto> i in ({"refl-filesystem": PO_NO_FILESYSTEM, "refl-baseline": PO_NO_UNCONTROLLED_APIS,
            "refl-none": 0}.pairIterator()) {
        Program rp(PO_NEW_STYLE | i.value);
        rp.setExecMode(mode);
        printf("first-load|library-module-%s|%y\n", i.key, run(auto sub () {
            rp.parse("%modern\n%requires UncontrolledApiLibRefl\n"
                "auto sub run(code c) { try { return c(); } catch (hash<ExceptionInfo> ex) { return ex.err; } }\n"
                "auto sub t() { return (run(auto sub () { "
                "return uncontrolled_lib_refl_function().getVariants()[0].call(); }), "
                "run(auto sub () { return uncontrolled_lib_refl_function().call(); }), "
                "run(auto sub () { return uncontrolled_lib_refl_class().newObject().value(); })); }",
                "uncontrolled-api-lib-" + i.key);
            return rp.callFunction("t");
        }));
    }
    # a library module that does not declare the domain, loaded first by code with a restriction class or with the
    # baseline restriction: treated as for the baseline (a library module has its own options, qore#6874)
    Program undeclared(PO_NEW_STYLE | PO_NO_NETWORK);
    undeclared.setExecMode(mode);
    printf("first-load|undeclared-module-class|%y\n", run(auto sub () {
        undeclared.parse("%modern\n%requires UncontrolledApiLibUndeclared\nauto sub t() { "
            "return uncontrolled_undeclared_lib_value(); }", "uncontrolled-api-lib-undeclared");
        return undeclared.callFunction("t");
    }));
    Program undeclared_base(PO_NEW_STYLE | PO_NO_UNCONTROLLED_APIS);
    undeclared_base.setExecMode(mode);
    printf("first-load|undeclared-module-baseline|%y\n", run(auto sub () {
        undeclared_base.parse("%modern\n%requires UncontrolledApiLibUndeclaredBase\nauto sub t() { "
            "return uncontrolled_undeclared_base_lib_value(); }", "uncontrolled-api-lib-undeclared-base");
        return undeclared_base.callFunction("t");
    }));
}

UncontrolledProbe::Probe lent();
HostUser host();
foreach hash<auto> opt in (Options.pairIterator()) {
    foreach hash<auto> path in (Paths.pairIterator()) {
        Program p(PO_NEW_STYLE | opt.value);
        p.setExecMode(mode);
        auto rv = run(auto sub () {
            p.parse("%modern\n" + path.value, "uncontrolled-api-classes-" + opt.key + "-" + path.key);
            auto v = p.callFunction("t", lent, host);
            # the host calls a closure that the restricted code created
            return path.key == "closure" ? run(v) : v;
        });
        printf("%s|%s|%y\n", opt.key, path.key, rv);
    }
}
