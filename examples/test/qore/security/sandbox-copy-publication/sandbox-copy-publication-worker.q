#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# the worker of sandbox-copy-publication.qtest: copies of objects made in every way by the code of sandboxes, and how
# a publication of this code, which no sandbox governs, judges them; prints the results as JSON

%modern
%requires DataProvider
%requires json
%requires reflection

# a class of the host with the default copy
class HostHolder inherits Serializable {
    public {
        auto v;
        string s = "host";
    }
}

# a class of the host with a copy method
class HostCopier {
    public {
        string s = "host";
        *object held;
    }

    copy(HostCopier old) {
        s = "copy method";
    }
}

# a class of the host that copies an object that it holds when it is copied
class HostDeep {
    public {
        HostHolder inner();
    }

    copy(HostDeep old) {
        inner = old.inner.copy();
    }
}

object sub host_make(string what) {
    switch (what) {
        case "holder": return new HostHolder();
        case "copier": return new HostCopier();
        case "deep": return new HostDeep();
        case "type": return new HashDataType("sandbox-copy-publication");
    }
    throw "TEST-ERROR", what;
}
object sub host_copy(object o) {
    return o.copy();
}
object sub host_reflection_copy(object o) {
    return Class::getClass(o).getCopyMethod().call(o);
}
data sub host_data() {
    return Serializable::serialize(new HostHolder());
}

const TenantSource = "%requires DataProvider
object sub own_type() { return new HashDataType('tenant'); }
object sub own_holder() { return new HostHolder(); }
object sub make(string what) { return host_make(what); }
object sub copy_of(object o) { return o.copy(); }
object sub copy_changed(object o) { object c = o.copy(); c.s = 'tenant'; return c; }
object sub copy_reflection(object o) { return host_reflection_copy(o); }
object sub copy_by_host(object o) { return host_copy(o); }
object sub copy_thread(object o) { Queue q(); background sub () { q.push(o.copy()); }(); return q.get(60s); }
code sub copy_closure() { return object sub (object o) { return o.copy(); }; }
hash<auto> sub copy_nested(object o) { return {'l': (1, {'o': o.copy()})}; }
object sub deserialized(data d) { return Serializable::deserialize(d); }
object sub detached(object o) { return SandboxManager::callDetached(\\host_copy(), o); }
code sub create_closure(string what) {
    return what == 'type' ? object sub (object o) { return new HashDataType('tenant'); }
        : object sub (object o) { return new HostHolder(); };
}
object sub call_it(code c, object o) { return c(o); }
object sub thread_it(code c, object o) {
    Queue q();
    background sub () { q.push(c(o)); }();
    return q.get(60s);
}
object sub detach_it(code c, object o) { return SandboxManager::callDetached(c, o); }
";

SandboxManager sub manager(bool trusted, *string domain) {
    SandboxManager sm();
    sm.setFilesystemDefaultPolicy(True);
    sm.setNetworkDefaultPolicy(True);
    if (trusted) {
        sm.setUncontrolledApiPolicy(True);
    }
    if (domain) {
        sm.setIsolationDomain(domain);
    }
    return sm;
}

Program sub tenant(int po, *SandboxManager sm) {
    Program p(PO_NEW_STYLE | po);
    foreach string f in (("host_make", "host_copy", "host_reflection_copy")) {
        p.importFunction(f);
    }
    p.importClass("HostHolder");
    if (sm) {
        p.setSandboxManager(sm);
    }
    p.parse(TenantSource, "tenant");
    return p;
}

string sub judge(code c) {
    try {
        c();
        return "accepted";
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != "SANDBOX-REGISTRATION-ERROR") {
            rethrow;
        }
        return ex.desc =~ /records the provenance of a sandbox/ ? "refused" : "refused: " + ex.desc;
    }
}

# how each of the methods that publish or check a value judges a new value that make gives
hash<string, string> sub judged(code make) {
    list<string> classes = ("HostHolder", "HostCopier", "HostDeep", "DataProvider::AbstractDataProviderType");
    hash<string, string> rv;
    try {
        make();
    } catch (hash<ExceptionInfo> ex) {
        return {"none": ex.err + ": " + ex.desc};
    }
    rv.check = judge(sub () { SandboxManager::checkPublication(make()); });
    rv.freeze = judge(sub () { SandboxManager::freezePublishedObjects(make(), classes); });
    rv.strict = judge(sub () { SandboxManager::freezePublishedObjects(make(), classes, True); });
    return rv;
}

hash<string, hash<string, string>> results;
SandboxManager trusted_manager = manager(True);
hash<string, Program> tenants = {
    "trusted": tenant(0, trusted_manager),
    # a restricted Program under the manager of the trusted one, whose objects it copies
    "restricted, same manager": tenant(PO_NO_FILESYSTEM, trusted_manager),
    "isolated": tenant(0, manager(True, "sandbox-copy-publication")),
    "restricted": tenant(PO_NO_FILESYSTEM, manager(True)),
    "untrusted": tenant(0, manager(False)),
    "no sandbox": tenant(PO_NO_FILESYSTEM),
};

foreach hash<auto> t in (tenants.pairIterator()) {
    Program p = t.value;
    results{t.key + ": created by a host function"} = judged(auto sub () { return p.callFunction("make", "type"); });
    results{t.key + ": created type"} = judged(auto sub () { return p.callFunction("own_type"); });
    results{t.key + ": created holder"} = judged(auto sub () { return p.callFunction("own_holder"); });
    foreach string creator in (("host", "trusted")) {
        code source = object sub (string what) {
            return creator == "host" ? host_make(what) : tenants.trusted.callFunction("make", what);
        };
        string pfx = t.key + ": " + creator + " object: ";
        foreach string what in (("holder", "copier", "deep", "type")) {
            results{pfx + "copy() " + what} = judged(auto sub () { return p.callFunction("copy_of", source(what)); });
        }
        foreach string f in (("copy_changed", "copy_by_host", "copy_thread", "copy_nested", "detached")) {
            results{pfx + f} = judged(auto sub () { return p.callFunction(f, source("holder")); });
        }
        results{pfx + "copy_reflection"} = judged(auto sub () {
            return p.callFunction("copy_reflection", source("copier"));
        });
        results{pfx + "closure called by the host"} = judged(auto sub () {
            code c = p.callFunction("copy_closure");
            return c(source("holder"));
        });
        # later copies of the tenant's copy
        results{pfx + "host's copy of the copy"} = judged(auto sub () {
            return host_copy(p.callFunction("copy_of", source("holder")));
        });
        results{pfx + "trusted's copy of the copy"} = judged(auto sub () {
            return tenants.trusted.callFunction("copy_of", p.callFunction("copy_of", source("holder")));
        });
        results{pfx + "trusted's detached copy of the copy"} = judged(auto sub () {
            return tenants.trusted.callFunction("detached", p.callFunction("copy_of", source("holder")));
        });
        # held by an object of the host
        results{pfx + "held by a host object"} = judged(auto sub () {
            HostHolder h();
            h.v = p.callFunction("copy_of", source("holder"));
            return h;
        });
        # the host's copy of the object that the tenant copied: the source is not changed
        results{pfx + "source"} = judged(auto sub () {
            object o = source("holder");
            p.callFunction("copy_of", o);
            return o;
        });
    }
    results{t.key + ": deserialized"} = judged(auto sub () { return p.callFunction("deserialized", host_data()); });
}

# a copy is judged as an object that the same code creates in the same way, whoever created the source; the origin of
# the source alone, which the copy records, decides the rest: the host's copy of it has the same
hash<string, hash<string, auto>> pairs;
hash<string, code> ways = {
    "called by its Program": object sub (Program p, Program q, code c, object o) {
        return p.callFunction("call_it", c, o);
    },
    "called by the host": object sub (Program p, Program q, code c, object o) { return c(o); },
    "called by": object sub (Program p, Program q, code c, object o) { return q.callFunction("call_it", c, o); },
    "in a thread of": object sub (Program p, Program q, code c, object o) {
        return q.callFunction("thread_it", c, o);
    },
    "detached by": object sub (Program p, Program q, code c, object o) {
        return q.callFunction("detach_it", c, o);
    },
};
foreach string what in (("type", "holder")) {
    hash<string, code> sources = {"host": object sub () { return host_make(what); }};
    foreach hash<auto> t in (tenants.pairIterator()) {
        Program p = t.value;
        sources{t.key} = object sub () { return p.callFunction("own_" + what); };
    }
    hash<string, hash<string, string>> by_host;
    foreach hash<auto> s in (sources.pairIterator()) {
        code source = s.value;
        by_host{s.key} = judged(auto sub () { return host_copy(source()); });
    }
    foreach hash<auto> way in (ways.pairIterator()) {
        code call = way.value;
        # the ways that name another Program that calls the code
        list<string> callers = way.key =~ / (by|of)$/ ? keys tenants : ("",);
        foreach hash<auto> t in (tenants.pairIterator()) {
            Program p = t.value;
            foreach string caller in (callers) {
                Program q = tenants{caller} ?? p;
                hash<string, string> created = judged(auto sub () {
                    return call(p, q, p.callFunction("create_closure", what), new HostHolder());
                });
                foreach hash<auto> s in (sources.pairIterator()) {
                    code source = s.value;
                    pairs{sprintf("%s of %s copied by %s, %s %s", what, s.key, t.key, way.key, caller)} = {
                        "copied": judged(auto sub () {
                            return call(p, q, p.callFunction("copy_closure"), source());
                        }),
                        "created": created,
                        "by_host": by_host{s.key},
                    };
                }
            }
        }
    }
}

printf("%s\n", make_json({"results": results, "pairs": pairs}));
