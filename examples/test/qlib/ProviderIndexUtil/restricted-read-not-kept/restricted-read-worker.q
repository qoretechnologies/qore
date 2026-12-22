#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The worker of ProviderIndexUtilRestrictedReadNotKept.qtest; the index directory is QORE_PROVIDER_INDEX_DIR, and the
# module path is the repository's qlib directory, so that ProviderIndexUtil is library code, as in a deployment.
# Prints one "<name>: <result>" line per result.  Modes:
# - publish <kind>: publishes the test index: "routing-canonical" (a routing index without a metadata cache, and the
#   canonical index file, as published without MessagePack), "cache" (a routing index and its metadata cache), or
#   "canonical-only" (only the canonical index file, as published by earlier versions); without MessagePack support,
#   the index of "cache" has no metadata cache but the canonical index file, like that of "routing-canonical"
# - read <case>: sandboxed code reads the index first, then the host: "restricted" (restricted from external
#   information, the file system allowed), "nocap" (the module has no capability to read the index for sandboxed
#   code, as it is loaded with PO_NO_UNCONTROLLED_APIS, and the host reads the routing index first), "nocap-first"
#   (the same, with the sandboxed code reading the index first), "nocap-other" (the same as "nocap", with the
#   factory info and the action summaries), "nocap-partial" (the same as "nocap", with the action summaries, after
#   the host has read the metadata of the test app's action)
# - limit: the size limit of the canonical index file, and the index that the host reads with it, before and after
#   the environment variable is changed
# - write-canonical: whether a published index has the canonical index file, before and after the environment
#   variable is changed
# - has-dir: whether an index directory is configured, for the host and for sandboxed code restricted from external
#   information, and the error of a DataProvider lookup of an unknown app for that code
# The modes that publish an index also print whether the worker has MessagePack support.

%modern
%no-child-restrictions

%requires yaml

const App = "QoreTestOrders";
# a second app, so that the metadata of the test app can be read without that of the whole index
const OtherApp = "QoreTestCustomers";

string mode = ARGV[0];
string dir = ENV.QORE_PROVIDER_INDEX_DIR;

if (mode == "read" && ARGV[1] =~ /^nocap/) {
    load_module_masked("ProviderIndexUtil", 0, PO_NO_UNCONTROLLED_APIS);
} else {
    load_module("ProviderIndexUtil");
}

#! returns the code of an error
*string sub error_code(*string err) {
    return exists err ? (err =~ x/^([-A-Z0-9_]+)/)[0] : NOTHING;
}

#! publishes the test index
sub publish(bool canonical) {
    hash<auto> actions = {
        App: {"create-order": {"app": App, "action": "create-order", "desc": "creates an order"}},
        OtherApp: {"list-customers": {"app": OtherApp, "action": "list-customers", "desc": "lists customers"}},
    };
    hash<auto> maps = {
        "factorymap": {},
        # the index records the info of its factories, of which it has none
        "factoryinfomap": {},
        "appmap": {App: {"QoreTestModule": True}, OtherApp: {"QoreTestModule": True}},
        "schememap": {},
        "appinfomap": {App: {"name": App, "desc": "orders"}, OtherApp: {"name": OtherApp, "desc": "customers"}},
    };
    call_static_method("ProviderIndexUtil", "writeDataProviderIndexByApp", maps, keys actions,
        *hash<auto> sub (string app) { return actions{app}; }, 0s, {}, canonical);
}

#! removes the metadata cache of the published index
sub remove_cache() {
    foreach string fn in (glob(dir + DirSep + "*.msgpack")) {
        unlink(fn);
    }
}

#! the description of the test app as the host reads it
*string sub host_desc() {
    return call_static_method("ProviderIndexUtil", "tryGetAppInfo", App).desc;
}

switch (mode) {
    case "publish": {
        string kind = ARGV[1];
        publish(kind != "cache");
        string routing = dir + DirSep + "qore-routing-index.yaml";
        if (kind == "routing-canonical") {
            # the routing index without its metadata cache, with the checksum on its last line
            string text = ReadOnlyFile::readTextFile(routing);
            int pos = text.rfind("\n", text.length() - 2) + 1;
            hash<auto> body = parse_yaml(text.substr(0, pos));
            remove body.metadata_cache_sha256;
            remove body.metadata_cache_version;
            string yaml = make_yaml(body, BlockStyle);
            yaml += sprintf("routing_sha256: \"%s\"\n", digest("sha256", yaml).toHex());
            {
                File f();
                f.open2(routing, O_CREAT | O_WRONLY | O_TRUNC);
                f.write(yaml);
            }
            remove_cache();
        } else if (kind == "canonical-only") {
            unlink(routing);
            remove_cache();
        }
        printf("published: %s\n", kind);
        printf("messagepack: %y\n", call_static_method("ProviderIndexUtil", "hasMessagePack"));
        break;
    }

    case "read": {
        string kind = ARGV[1];
        Program p(kind == "restricted" ? PO_MODERN | PO_NO_EXTERNAL_INFO : PO_MODERN);
        p.loadModule("ProviderIndexUtil");
        p.parse("%modern
*string sub app_desc() { return ProviderIndexUtil::tryGetAppInfo(\"QoreTestOrders\").desc; }
*string sub read_error() { return ProviderIndexUtil::getIndexReadError(); }
bool sub factory_info() { return ProviderIndexUtil::hasIndexedFactoryInfo(); }
*list<string> sub summaries() {
    return map $1.action, ProviderIndexUtil::tryGetActionSummariesForApp(\"QoreTestOrders\");
}
", "sandboxed");
        SandboxManager sm();
        if (kind == "restricted") {
            sm.setFilesystemDefaultPolicy(True);
        }
        p.setSandboxManager(sm);
        if (kind == "nocap" || kind == "nocap-other" || kind == "nocap-partial") {
            # the routing index is read for the process by the host
            call_static_method("ProviderIndexUtil", "getIndexedFactories");
        }
        if (kind == "nocap-partial") {
            # the host reads the metadata of the test app's action, then the sandboxed code the action summaries
            printf("host action: %y\n", call_static_method("ProviderIndexUtil", "tryGetActionMetadata", App,
                "create-order").action);
            printf("sandboxed summaries: %y\n", p.callFunction("summaries"));
            printf("host summaries: %y\n", map $1.action, call_static_method("ProviderIndexUtil",
                "tryGetActionSummariesForApp", App));
            printf("host error: %y\n", error_code(call_static_method("ProviderIndexUtil", "getIndexReadError")));
            break;
        }
        if (kind == "nocap-other") {
            # the factory info and the action summaries, read first by the sandboxed code
            printf("sandboxed factory info: %y\n", p.callFunction("factory_info"));
            printf("sandboxed summaries: %y\n", p.callFunction("summaries"));
            printf("host factory info: %y\n", call_static_method("ProviderIndexUtil", "hasIndexedFactoryInfo"));
            printf("host summaries: %y\n", map $1.action, call_static_method("ProviderIndexUtil",
                "tryGetActionSummariesForApp", App));
            printf("host error: %y\n", error_code(call_static_method("ProviderIndexUtil", "getIndexReadError")));
            break;
        }
        printf("sandboxed: %y\n", p.callFunction("app_desc"));
        printf("sandboxed error: %y\n", error_code(p.callFunction("read_error")));
        printf("host: %y\n", host_desc());
        printf("host error: %y\n", error_code(call_static_method("ProviderIndexUtil", "getIndexReadError")));
        break;
    }

    case "has-dir": {
        printf("host has dir: %y\n", call_static_method("ProviderIndexUtil", "hasConfiguredIndexDir"));
        Program p(PO_MODERN | PO_NO_EXTERNAL_INFO);
        p.loadModule("DataProvider");
        p.parse("%modern
auto sub has_dir() {
    try {
        return ProviderIndexUtil::hasConfiguredIndexDir();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
# the error of a lookup of an unknown app, which the module makes knowing whether an index is configured
auto sub lookup() {
    try {
        DpqlActionSession session();
        session.handleAction(\"dpql-set-context\", {\"provider\": \"@QoreTestNoSuchApp/ping\"});
        return \"found\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + (ex.desc =~ /without a configured provider index/ ? \" (no index)\" : \"\");
    }
}
", "sandboxed");
        SandboxManager sm();
        sm.setFilesystemDefaultPolicy(True);
        p.setSandboxManager(sm);
        printf("sandboxed has dir: %y\n", p.callFunction("has_dir"));
        printf("sandboxed lookup: %y\n", p.callFunction("lookup"));
        break;
    }

    case "limit": {
        int size = hstat(dir + DirSep + "qore-data-index.yaml").size;
        int max = call_static_method("ProviderIndexUtil", "getMaxCanonicalIndexSize");
        printf("limit: %s\n", max == size ? "size" : (max == size - 1 ? "size - 1" : string(max)));
        printf("host: %y\n", host_desc());
        printf("host error: %y\n", error_code(call_static_method("ProviderIndexUtil", "getIndexReadError")));
        setenv("QORE_PROVIDER_INDEX_MAX_CANONICAL_BYTES", "1");
        max = call_static_method("ProviderIndexUtil", "getMaxCanonicalIndexSize");
        printf("limit after setenv: %s\n", max == size ? "size" : (max == size - 1 ? "size - 1" : string(max)));
        break;
    }

    case "write-canonical": {
        string canonical = dir + DirSep + "qore-data-index.yaml";
        publish(False);
        printf("messagepack: %y\n", call_static_method("ProviderIndexUtil", "hasMessagePack"));
        printf("canonical: %y\n", is_file(canonical));
        setenv("QORE_PROVIDER_INDEX_CANONICAL_YAML", ENV.QORE_PROVIDER_INDEX_CANONICAL_YAML ? "0" : "1");
        publish(False);
        printf("canonical after setenv: %y\n", is_file(canonical));
        break;
    }
}
