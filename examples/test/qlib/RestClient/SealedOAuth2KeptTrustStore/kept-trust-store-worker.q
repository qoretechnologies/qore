#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the checks of SealedOAuth2KeptTrustStore.qtest: Programs that may not read external information create sealed OAuth2
# credentials without CA certificates, for which RestClient makes and keeps one trust store in the process, and the
# host publishes a type that reaches the class, or registers a class that is based on it; RestClient is library code
# here (the module path of the environment); arguments: the case (a key of Cases) and a file with a CA certificate in
# PEM format; prints one "<name>=<result>" line per check; there is one case per process, as the store is made once in
# a process

%modern
%no-child-restrictions

%requires reflection

const CallerSource = "%requires RestClient
%requires reflection

const ClassName = 'RestClient::SealedOAuth2Credentials';
const Opts = {'client_id': 'id', 'client_secret': 'secret', 'token_url': 'https://auth.example.com/token'};

our *SealedOAuth2Credentials creds;

auto sub attempt(code call) {
    try {
        return call();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

string sub create() {
    return attempt(string sub () {
        creds = new SealedOAuth2Credentials(Opts);
        return 'ok';
    });
}

*SealedOAuth2Credentials sub get_creds() {
    return creds;
}

string sub remove_creds() {
    delete creds;
    return exists creds ? 'exists' : 'deleted';
}

# tries to get or change what the module keeps
hash<auto> sub access() {
    Class cls = Class::forName(ClassName);
    object obj = creds;
    return {
        'member': attempt(auto sub () { return obj.trust_store; }),
        'member-reflection': attempt(auto sub () { return cls.getNormalMember('trust_store').getValue(obj); }),
        'store-read': attempt(auto sub () { return cls.getStaticMember('restricted_trust_store').getValue(); }),
        'store-change': attempt(auto sub () {
            cls.getStaticMember('restricted_trust_store').setValue(NOTHING);
            return 'changed';
        }),
        'call-read': attempt(auto sub () { return cls.getStaticMember('default_trust_store_call').getValue(); }),
        'call-change': attempt(auto sub () {
            cls.getStaticMember('default_trust_store_call').setValue(NOTHING);
            return 'changed';
        }),
        'method': attempt(auto sub () { return call_static_method(ClassName, 'getDefaultTrustStore'); }),
    };
}

# even if it had the object, it could not delete it
string sub delete_store(SSLTrustStore store) {
    return attempt(string sub () {
        delete store;
        return 'deleted';
    });
}
";

const HostSource = "%requires RestClient
%requires RestClientIo
%requires reflection

const ClassName = 'RestClient::SealedOAuth2Credentials';

string sub publish() {
    try {
        SandboxManager::checkPublication(new Type(ClassName));
        return 'ok';
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + ': ' + ex.desc;
    }
}

# as the deferred registration of an application checks a connection scheme with a class based on RestClientIo
bool sub is_allowed() {
    return SandboxManager::isProcessWideRegistrationAllowedFor({
        'cls': Class::forName('RestClientIo::RestClientIo'),
    });
}

auto sub get_static(string name) {
    return Class::forName(ClassName).getStaticMember(name).getValue();
}

nothing sub set_static(string name, auto value) {
    Class::forName(ClassName).getStaticMember(name).setValue(value);
}

SSLTrustStore sub get_store(object creds) {
    return Class::forName(ClassName).getNormalMember('trust_store').getValue(creds);
}
";

const Cases = {
    "tenant-first": \tenant_first(),
    "tenant-loads-module": \tenant_loads_module(),
    "host-first": \host_first(),
    "no-external-info": \no_external_info(),
    "trusted-first": \trusted_first(),
    "fails-first": \fails_first(),
    "concurrent": \concurrent(),
    "access": \access(),
};

#! the number of threads of the "concurrent" case
const Threads = 8;

our string pem;

nothing sub out(string name, auto value) {
    printf("%s=%s\n", name, value);
}

Program sub make_host() {
    Program p(PO_MODERN);
    p.parse(HostSource, "kept-trust-store-host");
    return p;
}

#! returns a Program that may not read external information, in the sandbox of an isolation domain if one is given
/** @param domain the isolation domain; no sandbox if not given
    @param trusted the Program has a trusted sandbox, which governs it and restricts nothing
*/
Program sub make_caller(*string domain, *bool trusted) {
    Program p(PO_MODERN | PO_NO_EXTERNAL_INFO);
    if (trusted) {
        SandboxManager sm();
        sm.setUncontrolledApiPolicy(True);
        sm.setFilesystemDefaultPolicy(True);
        sm.setNetworkDefaultPolicy(True);
        p.setSandboxManager(sm);
    } else if (domain) {
        SandboxManager sm();
        sm.setNetworkDefaultPolicy(True);
        sm.setEnforcementLevel(QSEL_TENANT_ISOLATION);
        sm.setIsolationDomain(domain);
        p.setSandboxManager(sm);
    }
    p.parse(CallerSource, "kept-trust-store-caller");
    return p;
}

#! a first and a second caller create credentials, and the host publishes the type after each
nothing sub create_and_publish(Program host, Program first, Program second) {
    out("first", first.callFunction("create"));
    out("publish-after-first", host.callFunction("publish"));
    out("allowed-after-first", host.callFunction("is_allowed"));
    out("second", second.callFunction("create"));
    out("publish-after-second", host.callFunction("publish"));
    out("allowed-after-second", host.callFunction("is_allowed"));
    string id = host.callFunction("get_static", "restricted_trust_store").uniqueHash();
    out("one-store", id == host.callFunction("get_store", first.callFunction("get_creds")).uniqueHash()
        && id == host.callFunction("get_store", second.callFunction("get_creds")).uniqueHash());
}

nothing sub tenant_first() {
    Program host = make_host();
    create_and_publish(host, make_caller("tenant-first"), make_caller("tenant-second"));
}

nothing sub tenant_loads_module() {
    Program first = make_caller("tenant-first");
    create_and_publish(make_host(), first, make_caller("tenant-second"));
}

nothing sub host_first() {
    Program host = make_host();
    out("publish-first", host.callFunction("publish"));
    out("allowed-first", host.callFunction("is_allowed"));
    out("store-before", exists host.callFunction("get_static", "restricted_trust_store"));
    create_and_publish(host, make_caller("tenant-first"), make_caller("tenant-second"));
}

nothing sub no_external_info() {
    Program host = make_host();
    create_and_publish(host, make_caller(), make_caller("tenant-second"));
}

nothing sub trusted_first() {
    Program host = make_host();
    create_and_publish(host, make_caller(NOTHING, True), make_caller("tenant-second"));
}

#! no CA certificate can be read for the first caller
nothing sub fails_first() {
    Program host = make_host();
    Program first = make_caller("tenant-first");
    setenv("SSL_CERT_FILE", pem + ".no-such-file");
    out("failed", first.callFunction("create"));
    out("store-after-failure", exists host.callFunction("get_static", "restricted_trust_store"));
    out("publish-after-failure", host.callFunction("publish"));
    setenv("SSL_CERT_FILE", pem);
    create_and_publish(host, first, make_caller("tenant-second"));
}

#! several tenants need the store at once; the first is held in the call that makes it
nothing sub concurrent() {
    Program host = make_host();
    list<Program> callers = map make_caller("tenant-" + $1), xrange(Threads);
    Mutex lck = host.callFunction("get_static", "restricted_trust_store_lock");
    code build = host.callFunction("get_static", "default_trust_store_call");

    Queue entered();
    Queue resume();
    Sequence calls();
    host.callFunction("set_static", "default_trust_store_call", auto sub () {
        calls.next();
        entered.push(True);
        resume.get();
        return build();
    });

    Queue results();
    foreach Program p in (callers) {
        background sub (Program caller) {
            # a thread that ends also wakes the main thread, in case the module does not use the capability
            on_exit entered.push(False);
            results.push(caller.callFunction("create"));
        }(p);
    }
    # the first thread is in the call, and no other thread has ended
    out("first-in-call", entered.get());
    # the store is made with the lock held, so that no other thread can make one
    bool locked = lck.trylock() != 0;
    if (!locked) {
        lck.unlock();
    }
    out("lock-held", locked);
    # one for each thread, so that none waits forever if the module calls it more than once
    map resume.push(True), xrange(Threads);
    out("created", (select (map results.get(), xrange(Threads)), $1 == "ok").size());
    out("calls", calls.getCurrent());

    host.callFunction("set_static", "default_trust_store_call", build);
    hash<string, bool> ids = map {host.callFunction("get_store", $1.callFunction("get_creds")).uniqueHash(): True},
        callers;
    out("stores", ids.size());
    out("publish", host.callFunction("publish"));
}

#! a tenant can neither read nor change what the module keeps
nothing sub access() {
    Program host = make_host();
    Program tenant = make_caller("tenant-first");
    out("first", tenant.callFunction("create"));
    SSLTrustStore store = host.callFunction("get_static", "restricted_trust_store");
    string id = store.uniqueHash();
    hash<auto> h = tenant.callFunction("access");
    map out($1.key, $1.value), h.pairIterator();
    out("delete-store", tenant.callFunction("delete_store", store));
    out("delete-creds", tenant.callFunction("remove_creds"));
    out("unchanged", id == host.callFunction("get_static", "restricted_trust_store").uniqueHash()
        && host.callFunction("get_static", "restricted_trust_store").size() == 1);
    Program second = make_caller("tenant-second");
    out("second", second.callFunction("create"));
    out("one-store", id == host.callFunction("get_store", second.callFunction("get_creds")).uniqueHash());
}

pem = ARGV[1];
setenv("SSL_CERT_FILE", pem);
Cases{ARGV[0]}();
