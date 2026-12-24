#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# prints the results of the lent Program callable cases (qore#8690) for a caller Program that is restricted from
# external information, with or without a sandbox
# args: <sandboxed|restricted> <execution mode of the caller Program or "default">

%modern

const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

#! the code of the host Programs, which may read external information
const HostCode = "%requires reflection
string sub uid_now() {
    try {
        return sprintf(\"uid %s\", getuid().type());
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
sub push_uid(Queue q) { q.push(uid_now()); }
# a timer callback without arguments: it reports to the Queue that the caller gave (qore#8690)
our *Queue timer_q;
sub set_timer_q(Queue q) { timer_q = q; }
sub push_uid_timer() { timer_q.push(uid_now()); }
class H {
    constructor() {}
    static string uid_now() { return ::uid_now(); }
    string uid() { return ::uid_now(); }
    # a call reference to a method of this object, made by name
    code mref() { return self.getCallReference(\"uid\"); }
    # a call reference to the static method that the name resolves to through this object, made by name
    code smref() { return self.getCallReference(\"uid_now\"); }
}
# a call reference to a method of an object made by name: refused in a lent call, as it cannot carry the record
our *H keep_h;
code sub obj_ref() { if (!keep_h) { keep_h = new H(); } return keep_h.mref(); }
code sub obj_static_ref() { if (!keep_h) { keep_h = new H(); } return keep_h.smref(); }
# a call reference to a method of an object made by name in a lent call: made, without the record, only for a method
# of the borrower's own class, which runs as the borrower's code; a builtin method would run as hp's code, and a
# static method of hp's class that the name resolves to through an object of another class is hp's code: refused
our *Queue keep_q;
code sub builtin_obj_ref() {
    if (!keep_q) {
        keep_q = new Queue();
        keep_q.push(1);
    }
    return keep_q.getCallReference(\"size\");
}
code sub caller_obj_ref(object o, string name = \"who\") { return o.getCallReference(name); }
code sub builtin_obj_static_ref() {
    if (!keep_q) {
        keep_q = new Queue();
        keep_q.push(1);
    }
    return keep_q.getCallReference(\"H::uid_now\");
}
# a call reference that hp's own code makes by name in a lent call: it carries the record of the call
code sub own_ref() { return get_call_reference(\"uid_now\"); }
# an object that hp's own code makes by name in a lent call: refused, as it cannot carry the record
object sub own_object() { return create_object(\"H\"); }
# objects that hp's own code makes with the reflection API in a lent call: refused, as by name
object sub refl_new() { return Class::forName(\"H\").newObject(); }
object sub refl_new_args() { return Class::forName(\"H\").newObjectArgs(); }
object sub refl_call_ctor() { return Class::forName(\"H\").callConstructor(); }
object sub refl_ctor_method() { return Class::forName(\"H\").getConstructorMethod().call(); }
object sub refl_ctor_method_args() { return Class::forName(\"H\").getConstructorMethod().callArgs(); }
object sub refl_ctor_variant() { return Class::forName(\"H\").getConstructorVariant().call(); }
object sub refl_ctor_variant_args() { return Class::forName(\"H\").getConstructorVariant().callArgs(); }
# an object of a builtin class made with the reflection API: library code, which acts for its caller
object sub refl_builtin() { return Class::forName(\"Qore::Thread::Queue\").newObject(); }
# an object of hp's class in the data of a deserialization: refused, as by name
class HS inherits Serializable {
    string uid() { return ::uid_now(); }
}
binary sub ser() { return Serializable::serialize(new HS()); }
object sub deser(binary b) { return Serializable::deserialize(b); }
# a by-name reference that hp keeps in a global variable: it carries the record of the lent call that made it
our *code kept_ref;
sub keep_ref() { kept_ref = get_call_reference(\"uid_now\"); }
# an object that hp's own code makes with new: a hand-out
object sub new_object() { return new H(); }
# a closure that hp's own code makes: a hand-out, which runs as hp's code
code sub mk_closure() { return string sub () { return uid_now(); }; }
# a call reference that hp's own code makes with the \\ operator: a hand-out too
code sub mk_ref() { return \\uid_now(); }
# calls back the caller's code
auto sub call_back(code f) { return f(); }
# gets a call reference from another Program by name
code sub ref_in(Program other, string name) { return other.callFunction(\"get_call_reference\", name); }
# adds a timer that runs the given code
sub add_timer(code f) { AsyncIoController::addTimer(now_us(), f); }
# reflection handles to hp's functions made by name (qore#8690)
object sub refl_func(string name) { return Function::forName(name); }
auto sub refl_find(string re) { return Function::findAllRegex(re); }
# the same handles made with the methods of a Namespace (qore#8690)
auto sub refl_ns(string how, string name) {
    Namespace ns = Namespace::forName(name =~ /::/ ? \"::Qore\" : \"::\");
    name = replace(name, \"Qore::\", \"\");
    switch (how) {
        case \"getFunction\": return ns.getFunction(name);
        case \"getFunctions\": return (select ns.getFunctions(), $1.getName() == name)[0];
        case \"getVariant\": return ns.getVariant(name);
        case \"getVariantArgs\": return ns.getVariantArgs(name, ());
        case \"getVariants\": return ns.getVariants()[0];
    }
    throw \"UNKNOWN\", how;
}
# hp's own state, which the host did not hand out: closures and objects in a global variable and in the data of the
# thread, and callbacks that the host published in the process-wide registries (qore#8690)
our code g_closure;
our *H g_obj;
sub setup_state() {
    g_closure = string sub () { return uid_now(); };
    g_obj = new H();
    set_app_registry(\"lent-probe-key\", g_closure);
    set_module_option(\"lent-probe\", \"cb\", g_closure);
    set_module_option(\"lent-probe\", \"data\", \"plain\");
}
sub setup_td() {
    save_thread_data({\"td_code\": string sub () { return uid_now(); }, \"td_obj\": new H(), \"td_data\": \"plain\"});
}
# a cleanup of hp's own: canceling the thread does not interrupt it, whoever called hp (qore#8690)
string sub cleanup(Queue ready, Queue go) {
    return defer_thread_cancel(string sub () {
        ready.push(gettid());
        try {
            go.get();
            return \"finished\";
        } catch (hash<ExceptionInfo> ex) {
            return \"interrupted: \" + ex.err;
        }
    });
}
bool sub td_has(string key) { return exists get_thread_data(key); }
";

const CallerCode = "
# a class of the caller's own: its methods run as the caller's code, which is restricted from external information
class CO {
    string who() { return CO::swho(); }
    static string swho() {
        try {
            return sprintf(\"the caller's method: uid %s\", call_function(\"getuid\").type());
        } catch (hash<ExceptionInfo> ex) {
            return \"the caller's method: \" + ex.err;
        }
    }
}
# a class of the caller's own with a builtin parent class, whose variants run in the Program of the object
class CQ inherits Queue {
    int size(int n) { return n; }
}
# a class of the caller's own with a parent class imported from this (trusted) Program, whose methods run as this
# Program's code
class TIC inherits TI {
    string own() { return \"own\"; }
}

# runs a callable on another thread and returns its result or error
auto sub on_thread(code c) {
    Queue q();
    background sub () {
        try {
            q.push(c());
        } catch (hash<ExceptionInfo> ex) {
            q.push(ex.err);
        }
    }();
    return q.get(60000);
}

auto sub try_call(code c) {
    try {
        return c();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# the references that the caller gets from hp, which trusted code calls later
code sub by_name_ref(Program hp) { return hp.callFunction(\"get_call_reference\", \"uid_now\"); }
code sub program_ref(Program hp) { return hp.getCallReference(\"uid_now\"); }

# has hp run its cleanup
string sub run_cleanup(Program hp, Queue ready, Queue go) { return hp.callFunction(\"cleanup\", ready, go); }

# fetches a global variable of hp that holds a call reference and calls it
auto sub fetch_ref(Program hp, string name) {
    return try_call(auto sub () {
        code c = hp.getGlobalVariable(name);
        return c();
    });
}

hash<auto> sub run(Program hp, Program hp2, code handout, binary ser_data) {
    hash<auto> rv;
    rv.\"direct\" = hp.callFunction(\"uid_now\");
    # a call reference that a builtin makes from a name in a lent call
    code r = hp.callFunction(\"get_call_reference\", \"uid_now\");
    rv.\"by-name ref\" = try_call(r);
    rv.\"by-name ref, other thread\" = on_thread(r);
    code ra = hp.callFunctionArgs(\"get_call_reference\", (\"uid_now\",));
    rv.\"by-name ref (callFunctionArgs)\" = try_call(ra);
    code rs = hp.callFunction(\"get_call_reference\", \"H::uid_now\");
    rv.\"by-name static method ref\" = try_call(rs);
    rv.\"by-name static method ref, other thread\" = on_thread(rs);
    # the same reference made in a nested lent call (hp calls hp2 for the caller)
    code rn = hp.callFunction(\"ref_in\", hp2, \"uid_now\");
    rv.\"nested lent call ref\" = try_call(rn);
    rv.\"reference made by name by hp's code in a lent call\" = try_call(hp.callFunction(\"own_ref\"));
    rv.\"by-name ref to a method of an object\" = try_call(auto sub () { return hp.callFunction(\"obj_ref\")(); });
    rv.\"by-name ref to a static method through an object\" = try_call(auto sub () {
        return hp.callFunction(\"obj_static_ref\")();
    });
    rv.\"by-name ref to a method of an object of a builtin class\" = try_call(auto sub () {
        return hp.callFunction(\"builtin_obj_ref\")();
    });
    rv.\"by-name ref to a method of an object of the caller's class\" = try_call(auto sub () {
        CO co();
        return hp.callFunction(\"caller_obj_ref\", co)();
    });
    rv.\"by-name ref to a static method of the caller's class through its object\" = try_call(auto sub () {
        CO co();
        return hp.callFunction(\"caller_obj_ref\", co, \"swho\")();
    });
    rv.\"by-name ref to a method of the caller's class, called on another thread\" = try_call(auto sub () {
        CO co();
        return on_thread(hp.callFunction(\"caller_obj_ref\", co));
    });
    rv.\"by-name ref to a method of the caller's class with a builtin parent class\" = try_call(auto sub () {
        CQ cq();
        return hp.callFunction(\"caller_obj_ref\", cq, \"size\")();
    });
    # the methods of a class that this Program imported from a trusted Program run as that Program's code
    rv.\"by-name ref to a method of an imported class\" = try_call(auto sub () {
        TI ti();
        return hp.callFunction(\"caller_obj_ref\", ti, \"m\")();
    });
    rv.\"by-name ref to a method of the caller's class with an imported parent class\" = try_call(auto sub () {
        TIC tic();
        return hp.callFunction(\"caller_obj_ref\", tic, \"own\")();
    });
    rv.\"by-name ref to a host static method through an object of a builtin class\" = try_call(auto sub () {
        return hp.callFunction(\"builtin_obj_static_ref\")();
    });
    rv.\"by-name ref to a host static method through an object of the caller's class\" = try_call(auto sub () {
        CO co();
        return hp.callFunction(\"caller_obj_ref\", co, \"H::uid_now\")();
    });
    # a call reference that the Program object gives, called by the caller
    rv.\"Program::getCallReference() ref\" = try_call(hp.getCallReference(\"uid_now\"));
    # objects of hp's class made by name: refused, as they cannot carry the record
    rv.\"create_object() of a host class\" = try_call(auto sub () {
        return hp.callFunction(\"create_object\", \"H\").uid();
    });
    rv.\"create_object_args() of a host class\" = try_call(auto sub () {
        return hp.callFunction(\"create_object_args\", \"H\").uid();
    });
    rv.\"create_object() by hp's code in a lent call\" = try_call(auto sub () {
        return hp.callFunction(\"own_object\").uid();
    });
    # an object of a builtin class made by name: library code, which acts for its caller
    rv.\"create_object() of a builtin class\" = try_call(auto sub () {
        return hp.callFunction(\"create_object\", \"Qore::Thread::Queue\").className();
    });
    # objects of hp's class made with the reflection API in a lent call: refused, as by name
    foreach string f in ((\"refl_new\", \"refl_new_args\", \"refl_call_ctor\", \"refl_ctor_method\",
            \"refl_ctor_method_args\", \"refl_ctor_variant\", \"refl_ctor_variant_args\")) {
        rv{\"reflection by hp's code in a lent call: \" + f} = try_call(auto sub () {
            return hp.callFunction(f).uid();
        });
    }
    rv.\"reflection by hp's code in a lent call: builtin class\" = try_call(auto sub () {
        return hp.callFunction(\"refl_builtin\").className();
    });
    # an object of hp's class in the data of a deserialization by hp's code in a lent call
    rv.\"deserialization by hp's code in a lent call\" = try_call(auto sub () {
        return hp.callFunction(\"deser\", ser_data).uid();
    });
    # a reference that hp's code keeps in a lent call, fetched by the borrower of that call
    hp.callFunction(\"keep_ref\");
    rv.\"kept ref, fetched by its borrower\" = try_call(auto sub () {
        code c = hp.getGlobalVariable(\"kept_ref\");
        return c();
    });
    # a timer that hp's code adds in the lent call fires after the call returned: it runs as part of the call
    Queue q();
    Queue go();
    hp.callFunction(\"add_timer\", sub () { go.get(60000); q.push(handout()); });
    go.push(True);
    rv.\"timer added by hp's code, after the call\" = q.get(60000);
    # a timer whose callback calls a by-name reference
    code pu = hp.callFunction(\"get_call_reference\", \"push_uid\");
    hp.callFunction(\"add_timer\", sub () { go.get(60000); pu(q); });
    go.push(True);
    rv.\"timer added by hp's code, by-name ref\" = q.get(60000);
    # Program::callStaticMethod() of a builtin class does not enter hp: the timer is the caller's own, which runs the
    # hand-out as hp's code
    hp.callStaticMethod(\"Qore::AsyncIoController\", \"addTimer\", now_us(), sub () { q.push(handout()); });
    rv.\"timer added with Program::callStaticMethod()\" = q.get(60000);
    # a by-name reference is the callback of a timer, added with Program::callStaticMethod() or by the caller itself:
    # the reference carries the record of the lent call that made it, so the callback runs as part of that call,
    # whoever adds the timer (the two routes of qore#8690)
    hp.callFunction(\"set_timer_q\", q);
    code tmr = hp.callFunction(\"get_call_reference\", \"push_uid_timer\");
    hp.callStaticMethod(\"Qore::AsyncIoController\", \"addTimer\", now_us(), tmr);
    rv.\"timer added with Program::callStaticMethod(), by-name ref as the callback\" = q.get(60000);
    AsyncIoController::addTimer(now_us(), tmr);
    rv.\"timer added by the caller, by-name ref as the callback\" = q.get(60000);
    # the state of hp that the host did not hand out, fetched by name through the builtins of hp in a lent call: the
    # values that Program::getGlobalVariable() and Program::getGlobalVars() refuse are refused here too (qore#8690)
    hp.callFunction(\"setup_td\");
    rv.\"get_global_vars() by name in hp, a closure\" = try_call(auto sub () {
        return hp.callFunction(\"get_global_vars\").g_closure();
    });
    rv.\"get_global_vars() by name in hp, an object\" = try_call(auto sub () {
        return hp.callFunction(\"get_global_vars\").g_obj.uid();
    });
    rv.\"get_thread_data() by name in hp, a closure\" = try_call(auto sub () {
        code c = hp.callFunction(\"get_thread_data\", \"td_code\");
        return c();
    });
    rv.\"get_thread_data() by name in hp, data\" = try_call(auto sub () {
        return hp.callFunction(\"get_thread_data\", \"td_data\");
    });
    rv.\"get_all_thread_data() by name in hp, an object\" = try_call(auto sub () {
        return hp.callFunction(\"get_all_thread_data\").td_obj.uid();
    });
    # the closure is the second key: nothing is removed, so \"td_data\" is still there for the case below
    rv.\"remove_thread_data() by name in hp, data and a closure\" = try_call(auto sub () {
        return hp.callFunction(\"remove_thread_data\", (\"td_data\", \"td_code\")).td_data;
    });
    rv.\"remove_thread_data() by name in hp, a closure\" = try_call(auto sub () {
        return hp.callFunction(\"remove_thread_data\", (\"td_code\",)).td_code();
    });
    rv.\"remove_thread_data() by name in hp, data\" = try_call(auto sub () {
        return hp.callFunction(\"remove_thread_data\", (\"td_data\",)).td_data;
    });
    # the process-wide registries answer through hp as they answer the borrower itself: nothing for a sandboxed
    # borrower, and what the borrower reads directly for one restricted by parse options only
    rv.\"get_app_registry() by name in hp: as the borrower's own call\" = try_call(auto sub () {
        return hp.callFunction(\"get_app_registry\", \"lent-probe-key\").type()
            == get_app_registry(\"lent-probe-key\").type();
    });
    rv.\"get_module_option() by name in hp, a callback: as the borrower's own call\" = try_call(auto sub () {
        return hp.callFunction(\"get_module_option\", \"lent-probe\", \"cb\").type()
            == get_module_option(\"lent-probe\", \"cb\").type();
    });
    rv.\"get_module_option() by name in hp, data: as the borrower's own call\" = try_call(auto sub () {
        return hp.callFunction(\"get_module_option\", \"lent-probe\", \"data\").type()
            == get_module_option(\"lent-probe\", \"data\").type();
    });
    # a parse define of hp that holds hp's code, fetched with a static method of the Program class in hp
    rv.\"Program::getAllDefines() by call_static_method() in hp\" = try_call(auto sub () {
        hash<auto> d = hp.callFunctionArgs(\"call_static_method\", (\"Program\", \"getAllDefines\"));
        return d.D_CODE();
    });
    # reflection handles of hp's declarations found by a pattern and used by the borrower
    rv.\"GlobalVar::findAllRegex() by call_static_method() in hp, getValue()\" = try_call(auto sub () {
        list<auto> l = hp.callFunctionArgs(\"call_static_method\",
            (\"Qore::Reflection::GlobalVar\", \"findAllRegex\", \"^g_closure$\"));
        code c = l[0].getValue();
        return c();
    });
    rv.\"Class::findAllRegex() by call_static_method() in hp, a static method\" = try_call(auto sub () {
        list<auto> l = hp.callFunctionArgs(\"call_static_method\",
            (\"Qore::Reflection::Class\", \"findAllRegex\", \"^H$\"));
        return l[0].getStaticMethod(\"uid_now\").call();
    });
    # a reflection handle to hp's code made in a lent call carries no record: refused, as an object of hp's class is
    # (qore#8690); a handle to a builtin function is library code, which acts for its caller
    rv.\"reflection Function::forName() of a host function by hp's code in a lent call\" = try_call(auto sub () {
        return hp.callFunction(\"refl_func\", \"uid_now\").getName();
    });
    rv.\"reflection Function::forName() of a host function by call_static_method() in hp\" = try_call(auto sub () {
        return hp.callFunction(\"call_static_method\", \"Qore::Reflection::Function\", \"forName\",
            \"uid_now\").getName();
    });
    rv.\"reflection Function::findAllRegex() of a host function by hp's code in a lent call\" = try_call(auto sub () {
        return hp.callFunction(\"refl_find\", \"^uid_now$\").size();
    });
    rv.\"reflection Function::forName() of a builtin function by hp's code in a lent call\" = try_call(auto sub () {
        return hp.callFunction(\"refl_func\", \"Qore::type\").getName();
    });
    foreach string how in ((\"getFunction\", \"getFunctions\", \"getVariant\", \"getVariantArgs\", \"getVariants\")) {
        rv{\"reflection Namespace::\" + how + \"() with a host function by hp's code in a lent call\"} =
            try_call(auto sub () { return hp.callFunction(\"refl_ns\", how, \"uid_now\").className(); });
    }
    foreach string how in ((\"getFunction\", \"getFunctions\")) {
        rv{\"reflection Namespace::\" + how + \"() with a builtin function by hp's code in a lent call\"} =
            try_call(auto sub () { return hp.callFunction(\"refl_ns\", how, \"Qore::type\").getName(); });
    }
    # hp's own hand-outs run as hp's code (by design)
    rv.\"closure made by hp in a lent call\" = try_call(hp.callFunction(\"mk_closure\"));
    rv.\"\\\\ reference made by hp in a lent call\" = try_call(hp.callFunction(\"mk_ref\"));
    rv.\"object made with new by hp in a lent call\" = try_call(auto sub () {
        return hp.callFunction(\"new_object\").uid();
    });
    rv.\"hand-out closure\" = try_call(handout);
    # the caller's own builtin call in a callback from hp's code takes no record of hp: its timer runs the hand-out
    # as hp's code
    hp.callFunction(\"call_back\", sub () {
        AsyncIoController::addTimer(now_us(), sub () { q.push(handout()); });
    });
    rv.\"caller's own timer in a callback\" = q.get(60000);
    return rv;
}
";

string kind = shift ARGV;
string mode = shift ARGV;

# a class of this trusted Program that the restricted callers import: its methods run as this Program's code
class TI {
    string m() {
        return sprintf("uid %s", getuid().type());
    }
}

Program hp(PO_NEW_STYLE);
hp.parse(HostCode, "hp");
Program hp2(PO_NEW_STYLE);
hp2.parse(HostCode, "hp2");
# a closure that hp hands out to the caller outside of a lent call
code handout = hp.callFunction("mk_closure");
# the state of hp that the host published and did not hand out (qore#8690)
hp.callFunction("setup_state");
# a parse define that holds code of hp
hp.define("D_CODE", handout);

Program p(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
SandboxManager mgr();
if (kind == "sandboxed") {
    p.setSandboxManager(mgr);
}
if (Modes{mode}) {
    p.setExecMode(Modes{mode});
}
p.importClass("TI");
p.parse(CallerCode, "caller");
# serialized data of an object of hp's class, made outside of a lent call
binary ser_data = hp.callFunction("ser");
hash<auto> rv = p.callFunction("run", hp, hp2, handout, ser_data);
foreach hash<auto> i in (rv.pairIterator()) {
    printf("%s: %s\n", i.key, i.value);
}
# deserialization by hp's code outside of a lent call: no record, the object answers for hp
printf("trusted deserialization: %s\n", hp.callFunction("deser", ser_data).uid());
# the reference that hp kept in the caller's lent call, fetched by another restricted Program: it carries the record
# of the caller's call, so it is refused (it would answer for that caller)
Program p2(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
if (kind == "sandboxed") {
    p2.setSandboxManager(new SandboxManager());
}
if (Modes{mode}) {
    p2.setExecMode(Modes{mode});
}
p2.importClass("TI");
p2.parse(CallerCode, "caller2");
printf("kept ref, fetched by another borrower: %s\n", p2.callFunction("fetch_ref", hp, "kept_ref"));
# references that the restricted caller got, called later by trusted code on this thread and on another
code r = p.callFunction("by_name_ref", hp);
printf("by-name ref, called by trusted code: %s\n", r());
Queue tq();
background tq.push(r());
printf("by-name ref, called by trusted code on another thread: %s\n", tq.get(60000));
code g = p.callFunction("program_ref", hp);
printf("Program::getCallReference() ref, called by trusted code: %s\n", g());
# a reference that the Program object gave to trusted code, called by the restricted caller (decided by the caller)
code tg = hp.getCallReference("uid_now");
printf("trusted Program::getCallReference() ref, called by the caller: %s\n", p.callFunction("try_call", tg));
# a by-name reference that trusted code got in a call of hp of its own: no lent call, nothing carried
code tr = hp.callFunction("get_call_reference", "uid_now");
printf("trusted by-name ref: %s\n", tr());
# a by-name reference to a method of an object that trusted code got in a call of hp of its own
code tm = hp.callFunction("obj_ref");
printf("trusted by-name ref to a method of an object: %s\n", tm());
# the refused remove_thread_data() removed nothing: the closure is still in the data of the thread
printf("data left by the refused remove_thread_data(): %s\n", hp.callFunction("td_has", "td_code"));
# the builtins of hp called in a call of hp of its own (no lent call) give its state: the rule is the lent call's
hp.callFunction("setup_td");
printf("trusted reflection Function::forName() by name in hp: %s\n", hp.callFunction("refl_func", "uid_now").call());
foreach string how in (("getFunction", "getFunctions", "getVariant", "getVariantArgs")) {
    printf("trusted reflection Namespace::%s() by name in hp: %s\n", how,
        hp.callFunction("refl_ns", how, "uid_now").call());
}
printf("trusted Program::getAllDefines() by call_static_method() in hp: %s\n",
    hp.callFunctionArgs("call_static_method", ("Program", "getAllDefines"))."D_CODE"());
printf("trusted get_global_vars() by name in hp: %s\n", hp.callFunction("get_global_vars").g_closure());
printf("trusted get_thread_data() by name in hp: %s\n", hp.callFunction("get_thread_data", "td_code")());
printf("trusted get_app_registry() by name in hp: %s\n", hp.callFunction("get_app_registry", "lent-probe-key")());
printf("trusted get_module_option() by name in hp: %s\n", hp.callFunction("get_module_option", "lent-probe", "cb")());
# hp's cleanup is not interrupted by a cancellation of its thread, whether trusted code or the caller called hp
foreach string who in (("trusted code", "the caller")) {
    Queue ready();
    Queue go();
    Queue res();
    background sub () {
        try {
            res.push(who == "the caller" ? p.callFunction("run_cleanup", hp, ready, go)
                : hp.callFunction("cleanup", ready, go));
        } catch (hash<ExceptionInfo> ex) {
            res.push(ex.err);
        }
    }();
    cancel_thread(ready.get(60s));
    go.push(True);
    printf("cleanup of hp called by %s, canceled: %s\n", who, res.get(60s));
}
