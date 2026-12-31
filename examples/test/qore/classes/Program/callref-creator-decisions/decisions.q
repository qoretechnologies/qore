#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by callref-creator-decisions.qtest: prints the answers of every decision about the calling code for a builtin that
# is called through a call reference, as "creator|handlers|caller|target|decision=answer ..." lines.  Program IDs are
# given as names: host, creator, tenant, third, lib (a module)

%modern
# the host holds the DEBUGGER domain, which the Programs with a sandbox do not hold
%no-child-restrictions
%requires CallRefDecisions

# the library records the calls of lent objects' methods only once a Program with restrictions exists: with one from the
# start, no row depends on the rows before it
{
    Program restricted(PO_NEW_STYLE | PO_NO_FILESYSTEM | PO_NO_NETWORK | PO_NO_DATABASE);
    restricted.parse("sub f() {}", "restricted");
}

%ifdef QoreDebug

#! host code that makes the builtin call, for all Programs
class HostTarget {
    hash<auto> dbgCallerDecisions() {
        return dbg_caller_decisions();
    }

    #! calls the reference
    hash<auto> call(code c) {
        return c();
    }

    #! the call is made by an argument's default value: by code without a function of its own
    hash<auto> decideInDefault(hash<auto> answers = dbg_caller_decisions()) {
        return answers;
    }

    #! another thread makes the call: the call of the reference is not known there
    hash<auto> decideInThread() {
        Queue q();
        background sub () {
            try {
                q.push(dbg_caller_decisions());
            } catch (hash<ExceptionInfo> ex) {
                q.push({"error": ex.err});
            }
        }();
        return q.get(1m);
    }
}

#! has a reference as a member
class Holder {
    public {
        code f;
    }

    constructor(code f) {
        self.f = f;
    }
}

const Creators = ("unrestricted", "options", "sandboxed", "sandboxed later", "SQL allowed", "sandboxed, deleted",
    "sandboxed later, deleted", "SQL allowed, deleted");

const CreatorCode = "
code sub ref_function() { return \\dbg_caller_decisions(); }
code sub ref_static() { return \\DbgCallerDecisions::dbgCallerDecisionsStatic(); }
code sub ref_library() { return \\lib_decide(); }
code sub ref_pool() { return \\lib_decide_in_pool(); }
code sub ref_closure_pool() { return hash<auto> sub () { return lib_decide_in_pool(); }; }
code sub ref_context() { return \\lib_decide_in_context(); }
code sub ref_closure_context() { return hash<auto> sub () { return lib_decide_in_context(); }; }
code sub ref_closure_library() { return hash<auto> sub () { return lib_decide(); }; }
code sub ref_method(object o) { return \\o.dbgCallerDecisions(); }
code sub ref_closure_method(object o) { return hash<auto> sub () { return o.dbgCallerDecisions(); }; }
code sub ref_thread(object o) { return \\o.decideInThread(); }
code sub ref_closure_thread(object o) { return hash<auto> sub () { return o.decideInThread(); }; }
code sub ref_default(object o) { return \\o.decideInDefault(); }
code sub ref_closure_default(object o) { return hash<auto> sub () { return o.decideInDefault(); }; }
code sub ref_run(object p) { return \\p.run(); }
code sub ref_closure_run(object p) { return auto sub () { return p.run(); }; }
code sub ref_hash_member(hash<auto> h) { return \\h.f(); }
code sub ref_closure_hash_member(hash<auto> h) { return hash<auto> sub () { return h.f(); }; }
code sub ref_object_member(object o) { return \\o.f(); }
code sub ref_closure_object_member(object o) { return hash<auto> sub () { return o.f(); }; }
code sub ref_create() { return \\create_object(); }
code sub ref_closure_create() { return object sub (string cls) { return create_object(cls); }; }
object sub new_builtin() { return new DbgCallerDecisions(); }
hash<auto> sub own() { return dbg_caller_decisions(); }
code sub ref_own() { return \\own(); }
code sub ref_list() { return \\list(); }
code sub ref_closure() { return hash<auto> sub () { return dbg_caller_decisions(); }; }
hash<auto> sub through_object(object o, code c) { return o.call(c); }
code sub ref_library_calls(code c) { return hash<auto> sub () { return lib_call(c); }; }
code sub ref_after_exception(code failing, code c) {
    return hash<auto> sub () {
        try {
            failing();
            throw \"NO-ERROR\";
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != \"EXPECTED\") {
                rethrow;
            }
        }
        return lib_call(c);
    };
}
";

const CallerCode = "
class OwnTarget {
    hash<auto> dbgCallerDecisions() { return dbg_caller_decisions(); }
    fail() { throw \"EXPECTED\", \"ends the call of a reference\"; }
}
code sub ref_fail(object o) { return \\o.fail(); }
code sub ref_any(object o) { return \\o.dbgCallerDecisions(); }
code sub ref_function() { return \\dbg_caller_decisions(); }
hash<auto> sub create(code c) { return c(\"InitializedByDecisions\").answers; }
object sub new_target() { return new OwnTarget(); }
object sub new_builtin() { return new DbgCallerDecisions(); }
hash<auto> sub direct(code c) { return c(); }
hash<auto> sub argument(code c) { return c(dbg_caller_decisions())[0]; }
hash<auto> sub through_library(code c) { return lib_call(c); }
hash<auto> sub through_pool(code c) { return lib_call_in_pool(c); }
hash<auto> sub through_lent_pool(LentCaller lent, code c) { return lent.callInPool(c); }
hash<auto> sub through_lent_object(LentCaller lent, code c) { return lent.call(c); }
";

our hash<string, string> names;

SandboxManager sub new_sandbox(string domain, bool sql = False) {
    SandboxManager sm();
    sm.setIsolationDomain(domain);
    sm.setRawSqlAllowed(sql);
    return sm;
}

Program sub new_program(string name, string source, int po = PO_NEW_STYLE, *SandboxManager sm) {
    Program p(po);
    p.loadModule("CallRefDecisions");
    if (sm) {
        p.setSandboxManager(sm);
    }
    p.parse("%modern\n" + source, name);
    names{p.getProgramId()} = name;
    return p;
}

string sub get_text(string key, auto value) {
    if (key =~ /program(_id)?$/) {
        return value == -1 ? "none" : names{value} ?? "unknown";
    }
    if (value.typeCode() == NT_BOOLEAN) {
        return value ? "yes" : "no";
    }
    if (value.typeCode() == NT_STRING && value.size() == 6 && !binary(value)[0]) {
        # the domain of a call that sandboxes with different domains decide: the library's name for it starts with a
        # zero byte, so that no domain can have it
        return "mixed";
    }
    return value.val() ? string(value) : "-";
}

string sub get_line(hash<auto> h) {
    return foldl $1 + " " + $2, (map sprintf("%s=%s", $1.key, get_text($1.key, $1.value)), h.pairIterator());
}

#! gives the references of a creating Program, by the name of the target
/** @param objects the objects of the references, which do not hold them
    @param failing a reference of another Program whose target throws an exception
*/
hash<string, code> sub get_targets(Program creator, hash<string, object> objects, code failing) {
    hash<string, code> rv = {
        "builtin function": creator.callFunction("ref_function"),
        "builtin static method": creator.callFunction("ref_static"),
        "library function": creator.callFunction("ref_library"),
        "own closure, library function": creator.callFunction("ref_closure_library"),
        "library function, pool": creator.callFunction("ref_pool"),
        "own closure, library function, pool": creator.callFunction("ref_closure_pool"),
        "library function, call context": creator.callFunction("ref_context"),
        "own closure, library function, call context": creator.callFunction("ref_closure_context"),
        "own function": creator.callFunction("ref_own"),
        "own closure": creator.callFunction("ref_closure"),
        "builtin method, object of the creator": creator.callFunction("ref_method", objects.creator),
        "builtin method, object of the caller": creator.callFunction("ref_method", objects.caller),
        "builtin method, object of another": creator.callFunction("ref_method", objects.third),
        "builtin method, object of the host": creator.callFunction("ref_method", objects.host),
        # the same calls in a closure of the creating Program
        "own closure, builtin method, object of the caller":
            creator.callFunction("ref_closure_method", objects.caller),
        "own closure, builtin method, object of another":
            creator.callFunction("ref_closure_method", objects.third),
        "own closure, builtin method, object of the host":
            creator.callFunction("ref_closure_method", objects.host),
        "builtin function, reference of the library": lib_reference(),
        "method of the host": creator.callFunction("ref_method", objects.host_target),
        "own closure, method of the host": creator.callFunction("ref_closure_method", objects.host_target),
        "method of another": creator.callFunction("ref_method", objects.third_target),
        "own closure, method of another": creator.callFunction("ref_closure_method", objects.third_target),
        "method of a lent object": creator.callFunction("ref_method", objects.lent),
        "method of a lent object, after another call": creator.callFunction("ref_method", objects.lent_calls),
        "own closure, method of a lent object": creator.callFunction("ref_closure_method", objects.lent),
        "method of the host, another thread": creator.callFunction("ref_thread", objects.host_target),
        "own closure, method of the host, another thread":
            creator.callFunction("ref_closure_thread", objects.host_target),
        # code without a function of its own
        "default argument of the host": creator.callFunction("ref_default", objects.host_target),
        "own closure, default argument of the host": creator.callFunction("ref_closure_default", objects.host_target),
        "top-level code of the host": creator.callFunction("ref_run", objects.program),
        "own closure, top-level code of the host": creator.callFunction("ref_closure_run", objects.program),
        # references of the caller, called through a value that has them
        "hash member, reference of the caller": creator.callFunction("ref_hash_member", {"f": objects.holder.f}),
        "own closure, hash member, reference of the caller":
            creator.callFunction("ref_closure_hash_member", {"f": objects.holder.f}),
        "object member, reference of the caller": creator.callFunction("ref_object_member", objects.holder),
        "own closure, object member, reference of the caller":
            creator.callFunction("ref_closure_object_member", objects.holder),
    };
    # a reference of the host to the builtin, called by library code that the creator's closure calls
    rv."own closure, library, reference of the host"
        = creator.callFunction("ref_library_calls", \dbg_caller_decisions());
    # the same after the call of a reference of another Program ended with an exception
    rv."own closure, library, after an exception"
        = creator.callFunction("ref_after_exception", failing, \dbg_caller_decisions());
    return rv;
}

sub check_creator(string kind, bool handlers) {
    names = {
        get_thread_call_stack()[0].programid: "host",
        lib_program_id(): "lib",
    };
    int po = PO_NEW_STYLE | (kind == "options" ? PO_NO_EXTERNAL_INFO | PO_NO_FILESYSTEM : 0);
    bool sandboxed_before = !inlist(kind, ("unrestricted", "options")) && kind !~ /later/;
    Program creator = new_program("creator", CreatorCode, po,
        sandboxed_before ? new_sandbox("creator-domain", kind =~ /^SQL allowed/) : NOTHING);
    Program tenant = new_program("tenant", CallerCode, PO_NEW_STYLE | PO_NO_NETWORK, new_sandbox("tenant-domain"));
    Program third = new_program("third", CallerCode, PO_NEW_STYLE, new_sandbox("third-domain"));
    if (handlers) {
        creator.setThreadEntryHandler(int sub () { return 1; }, sub (auto token) {});
    }
    hash<string, object> objects = {
        "creator": creator.callFunction("new_builtin"),
        "caller": tenant.callFunction("new_builtin"),
        "third": third.callFunction("new_builtin"),
        "host": new DbgCallerDecisions(),
        "host_target": new HostTarget(),
        "lent": new LentCaller(),
        "third_target": third.callFunction("new_target"),
        "holder": new Holder(tenant.callFunction("ref_function")),
        "program": new_program("host", "return dbg_caller_decisions();"),
    };
    # calls a reference of another sandboxed Program first
    objects.lent_calls = new LentCaller(third.callFunction("ref_any", objects.host_target));
    # calls the references in its method, for the host and for the code that it is lent to
    LentCaller lent();
    hash<string, code> targets = get_targets(creator, objects, third.callFunction("ref_fail", objects.third_target));
    code list_ref = creator.callFunction("ref_list");
    hash<string, code> creating = {
        "member initializer": creator.callFunction("ref_create"),
        "own closure, member initializer": creator.callFunction("ref_closure_create"),
    };
    if (kind =~ /^sandboxed later/) {
        creator.setSandboxManager(new_sandbox("creator-domain"));
    }
    if (kind =~ /deleted$/) {
        delete creator;
    }
    foreach hash<auto> i in (targets.pairIterator()) {
        code c = i.value;
        hash<string, code> callers = {
            "host": hash<auto> sub () { return c(); },
            "library": hash<auto> sub () { return lib_call(c); },
            "tenant": hash<auto> sub () { return tenant.callFunction("direct", c); },
            "tenant, library": hash<auto> sub () { return tenant.callFunction("through_library", c); },
            "lent object": hash<auto> sub () { return lent.call(c); },
            "tenant, host closure": hash<auto> sub () {
                return tenant.callFunction("direct", hash<auto> sub () { return c(); });
            },
            "library, pool": hash<auto> sub () { return lib_call_in_pool(c); },
            "tenant, library, pool": hash<auto> sub () { return tenant.callFunction("through_pool", c); },
            "tenant, lent object, pool": hash<auto> sub () {
                return tenant.callFunction("through_lent_pool", lent, c);
            },
            "tenant, lent object": hash<auto> sub () { return tenant.callFunction("through_lent_object", lent, c); },
        };
        if (kind !~ /deleted$/) {
            # the thread has entered the creating Program already, but runs the host's code
            callers."creator, method of the host" = hash<auto> sub () {
                return creator.callFunction("through_object", objects.host_target, c);
            };
        }
        foreach hash<auto> j in (callers.pairIterator()) {
            string text;
            try {
                text = get_line(j.value());
            } catch (hash<ExceptionInfo> ex) {
                text = "error=" + ex.err;
            }
            printf("%s|%s|%s|%s|%s\n", kind, handlers ? "handlers" : "-", j.key, i.key, text);
        }
    }
    # an initializer of a member, which has no function of its own either
    foreach hash<auto> i in (creating.pairIterator()) {
        code c = i.value;
        hash<string, code> callers = {
            "host": hash<auto> sub () { return c("InitializedByDecisions").answers; },
            "tenant": hash<auto> sub () { return tenant.callFunction("create", c); },
        };
        foreach hash<auto> j in (callers.pairIterator()) {
            string text;
            try {
                text = get_line(j.value());
            } catch (hash<ExceptionInfo> ex) {
                text = "error=" + ex.err;
            }
            printf("%s|%s|%s|%s|%s\n", kind, handlers ? "handlers" : "-", j.key, i.key, text);
        }
    }
    # a builtin in an argument expression of the call of a reference is called by the code that calls the reference
    hash<string, code> argument_callers = {
        "host": hash<auto> sub () { return list_ref(dbg_caller_decisions())[0]; },
        "tenant": hash<auto> sub () { return tenant.callFunction("argument", list_ref); },
    };
    foreach hash<auto> i in (argument_callers.pairIterator()) {
        string text;
        try {
            text = get_line(i.value(){"caller_program", "caller_program_id", "caller_program_domain"});
        } catch (hash<ExceptionInfo> ex) {
            text = "error=" + ex.err;
        }
        printf("%s|%s|%s|argument of a builtin function|%s\n", kind, handlers ? "handlers" : "-", i.key, text);
    }
}

foreach string kind in (Creators) {
    check_creator(kind, False);
    check_creator(kind, True);
}
%endif
