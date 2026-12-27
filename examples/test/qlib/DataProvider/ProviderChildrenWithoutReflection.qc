# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The cases of the ProviderChildrenWithoutReflection-<n>.qtest tests: each runs one part of them (see addPartCase()).
#
# Data providers create their child providers by class objects of the reflection module.  A Program that runs a tenant's
# code may not use reflection itself (PO_NO_REFLECTION), but a provider that the host lends to it gives it the same
# children as to the host, also those of the children.
#
# The modules are found in qlib, so a new module is tested as well: every module with a class of its name that creates
# children.  Its provider is created with invented options and is connected to this host at most: a module whose
# provider cannot be created with only the URL of a local address, or that uses another server then, needs an entry in
# ModuleOptions with the local URL.

#! The code of the tenant
const TenantCode = "
string sub child(AbstractDataProvider dp, string name) {
    try {
        return dp.getChildProviderEx(name).className();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
";

#! The restrictions of a Program that runs a tenant's code
const Restricted = (PO_LOCKDOWN & ~(PO_NO_MODULES | PO_NO_THREAD_CLASSES | PO_NO_NETWORK | PO_NO_DATABASE))
    | PO_NO_UNCONTROLLED_APIS | PO_NO_EMBEDDED_LOGIC | PO_NO_THREAD_CONTROL | PO_NO_PROCESS_CONTROL
    | PO_NO_INHERIT_USER_CLASSES | PO_NO_INHERIT_USER_FUNC_VARIANTS | PO_NO_INHERIT_GLOBAL_VARS
    | PO_NO_INHERIT_USER_HASHDECLS | PO_NO_INHERIT_PROGRAM_DATA;

#! A URL that no request is sent to: nothing connects to it when a provider is created
const LocalUrl = "http://127.0.0.1:1";

#! Replaced with the address of a listening socket, for the providers that connect when they are created
const Listener = "listener:0";

const TokenOptions = {"token": "invented"};

#! The options of the providers that cannot be created with only a URL
const ModuleOptions = {
    "AwsRestClientDataProvider": {
        "url": LocalUrl, "aws_keyid": "i", "aws_secret": "s", "aws_region": "us-east-1", "aws_service": "s3",
    },
    "AwsS3DataProvider": {"aws_keyid": "i", "aws_secret": "s", "aws_region": "us-east-1"},
    "AwsTextractDataProvider": {"aws_keyid": "i", "aws_secret": "s"},
    "AzureDocumentIntelligenceDataProvider": {"url": LocalUrl, "apikey": "i"},
    "BflDataProvider": {"apikey": "i"},
    "BigCommerceDataProvider": {"bigcommercerestclient_options": {"url": LocalUrl}},
    "ChargebeeDataProvider": {"api_key": "i", "site": "s"},
    "CdsRestDataProvider": {
        "url": LocalUrl, "oauth2_client_id": "i", "oauth2_client_secret": "s",
        "cdsrestclient_options": TokenOptions + {"url": LocalUrl},
    },
    "Cin7CoreDataProvider": {"account_id": "i", "apikey": "i"},
    "ClickFunnelsDataProvider": {"clickfunnelsrestclient_options": {"url": LocalUrl}},
    "ConvertApiDataProvider": {"convertapirestclient_options": {"apikey": "i"}},
    "CustomerIoDataProvider": {"app_api_key": "i", "site_id": "s", "tracking_api_key": "t"},
    "DeelDataProvider": {"deelrestclient_options": {"apikey": "i"}},
    "DiscordDataProvider": {
        "oauth2_client_id": "i", "oauth2_client_secret": "s", "token": "invented",
        "restclient_options": {"url": LocalUrl},
    },
    "DropboxDataProvider": {
        "oauth2_client_id": "i", "oauth2_client_secret": "s", "restclient_options": TokenOptions,
    },
    "FtpClientDataProvider": {"url": "ftp://127.0.0.1:1"},
    "GoogleDocumentAiDataProvider": {"gcp_project_id": "p"},
    "ImapClientDataProvider": {"url": "imap://127.0.0.1:1", "username": "u", "password": "p"},
    "InstantlyDataProvider": {"apikey": "i"},
    "JotformDataProvider": {"apikey": "i"},
    "LemlistDataProvider": {"apikey": "i"},
    "LinkedInDataProvider": {"restclient_options": TokenOptions},
    "LinkedInOrganizationsDataProvider": {"restclient_options": TokenOptions},
    "MailgunDataProvider": {"apikey": "i"},
    "MemcachedDataProvider": {"url": "memcached://" + Listener},
    "MewsRestDataProvider": {"restclient_options": {"url": LocalUrl, "client_token": "c", "access_token": "a"}},
    "PdfCoDataProvider": {"pdfcorestclient_options": {"apikey": "i"}},
    "Pop3ClientDataProvider": {"url": "pop3://127.0.0.1:1", "username": "u", "password": "p"},
    "RedisDataProvider": {"url": "redis://" + Listener},
    "ShipStationDataProvider": {"api_key": "i", "api_secret": "s"},
    "ShippoDataProvider": {"apikey": "i"},
    "StabilityAiDataProvider": {"token": "i"},
    "TableauDataProvider": {
        "tableaurestclient_options": {"url": LocalUrl, "token_name": "n", "token_secret": "s"},
    },
    "UnleashedDataProvider": {"api_id": "i", "apikey": "i"},
    "UnstructuredDataProvider": {"apikey": "i"},
    "VertexAiDataProvider": {"gcp_project_id": "p"},
    "WooCommerceDataProvider": {"store_url": LocalUrl, "consumer_key": "k", "consumer_secret": "s"},
    "ZohoBooksDataProvider": {"zohobooksrestclient_options": TokenOptions},
    "ZohoInventoryDataProvider": {"zohoinventoryrestclient_options": TokenOptions},
    "ZohoInvoiceDataProvider": {"zohoinvoicerestclient_options": TokenOptions},
};

#! The modules that are not tested, with the reason; the list may only shrink: a listed module that works is an error
const Exceptions = {
    "DataProvider": "the base module: its class is no data provider",
    "DbDataProvider": "it has the tables of a database as children",
    "GoogleCalendarDataProvider": "it is created for a calendar by GoogleDataProvider",
    "GoogleCloudStorageDataProvider": "it has the buckets of the server as children",
    "MongoDbDataProvider": "it has the collections of the server as children, and needs the mongodb module",
    "ProviderIndexUtil": "its class is no data provider",
    "SalesforceRestDataProvider": "it has the objects of the server as children",
    "ServerSentEventClient": "its class is no data provider",
};

#! The children that a tenant may not get from a provider that is lent to it, with the error that it gets then
/** The child for a generic call of the REST API needs the client of the provider, which most providers read by
    reflection: a tenant may not do that with an object of the host
*/
const RefusedChildren = {"__call__": "INVALID-CHILD-PROVIDER"};

class ProviderChildrenWithoutReflectionBase inherits QUnit::Test {
    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;

        #! the number of parts
        const Parts = 8;

        #! accepts connections and answers nothing
        Socket listener();
        string listener_address;

        #! the depth of the children that are compared below the children of the provider
        const Depth = 2;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;

        addPartCase(1, "the lists of modules", \listsTest());
        addPartCase(1, "the children of the providers, part 1", \childrenTest(), 0);
        addPartCase(2, "the children of the providers, part 2", \childrenTest(), 1);
        addPartCase(3, "the children of the providers, part 3", \childrenTest(), 2);
        addPartCase(4, "the children of the providers, part 4", \childrenTest(), 3);
        addPartCase(5, "the children of the providers, part 5", \childrenTest(), 4);
        addPartCase(6, "the children of the providers, part 6", \childrenTest(), 5);
        addPartCase(7, "the children of the providers, part 7", \childrenTest(), 6);
        addPartCase(8, "the children of the providers, part 8", \childrenTest(), 7);

        set_return_value(main());
    }

    globalSetUp() {
        listener.bind("127.0.0.1:0", True);
        listener.listen();
        listener_address = "127.0.0.1:" + listener.getSocketInfo().port;
    }

    globalTearDown() {
        listener.close();
    }

    #! adds a case if it is in the part that this test runs: each case is in one part, and each part is a test
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! Returns the modules in qlib that have a class of the name of the module and create objects by class objects
    private list<string> getModules() {
        string qlib = normalize_dir(get_script_dir() + "/../../../../qlib");
        list<string> rv = ();
        Dir d();
        d.chdir(qlib);
        foreach string mod in (sort(d.listDirs())) {
            string path = qlib + "/" + mod;
            if (!is_file(path + "/" + mod + ".qm")) {
                continue;
            }
            bool has_class = False;
            bool creates = False;
            Dir md();
            md.chdir(path);
            foreach string file in (md.listFiles("\\.q[cm]$")) {
                string src = ReadOnlyFile::readTextFile(path + "/" + file);
                has_class = has_class || src.regex("(^|\\n) *(public )?class " + mod + "\\b");
                creates = creates || src =~ /\.newObject(Args)?\(/;
            }
            if (has_class && creates) {
                push rv, mod;
            }
        }
        return rv;
    }

    listsTest() {
        list<string> modules = getModules();
        assertGt(100, modules.size());
        hash<string, bool> known = map {$1: True}, modules;
        # an entry of a module that does not exist or creates no children is not needed
        assertEq((), (map $1, keys ModuleOptions + keys Exceptions, !known{$1}));
        assertEq((), (map $1, keys Exceptions, ModuleOptions{$1}));
    }

    childrenTest(int index) {
        Program p = makeProgram();
        int count = 0;
        # all problems are shown at once, by the path of the provider
        hash<string, string> problems = {};
        foreach string mod in (getModules()) {
            if ($# % Parts != index) {
                continue;
            }
            *string problem;
            *AbstractDataProvider dp = createProvider(mod, \problem);
            int children = dp ? compareChildren(p, dp, mod, Depth, \problems) : 0;
            if (dp && !children) {
                problem = "no children";
            }
            if (Exceptions{mod}) {
                if (!problem) {
                    problems{mod} = "the module can be tested: remove it from Exceptions";
                }
            } else if (problem) {
                problems{mod} = problem;
            }
            count += children;
        }
        assertEq({}, problems);
        assertGt(0, count);
    }

    #! Creates the provider of a module, or returns the reason why it cannot be created
    private *AbstractDataProvider createProvider(string mod, reference<*string> problem) {
        try {
            load_module(mod);
        } catch (hash<ExceptionInfo> ex) {
            problem = sprintf("%s: %s", ex.err, ex.desc);
            return;
        }
        Class cls = Class::forName(mod);
        # with the options of the module, or else with a URL, without options and with a client
        list<list<auto>> tries = ();
        list<auto> args = ();
        hash<auto> opts = ModuleOptions{mod} ?? {"url": LocalUrl};
        if (opts.url) {
            opts.url = replace(opts.url, Listener, listener_address);
        }
        push args, opts;
        push tries, args;
        if (!ModuleOptions{mod}) {
            push tries, ();
            args = ();
            push args, new RestClientIo({"url": LocalUrl});
            push tries, args;
        }
        foreach args in (tries) {
            try {
                object obj = cls.newObjectArgs(args);
                if (obj instanceof AbstractDataProvider) {
                    delete problem;
                    return cast<AbstractDataProvider>(obj);
                }
                problem = "the class is no data provider";
            } catch (hash<ExceptionInfo> ex) {
                # the first reason is the one of the options of the module
                problem = problem ?? sprintf("%s: %s", ex.err, ex.desc);
            }
        }
        return NOTHING;
    }

    #! Compares the children that the host and the tenant get, and returns the number of children compared
    private int compareChildren(Program p, AbstractDataProvider dp, string path, int depth,
            reference<hash<string, string>> differences) {
        *list<string> names;
        try {
            names = dp.getChildProviderNames();
        } catch (hash<ExceptionInfo> ex) {
            # the names are read from the server
            return 0;
        }
        int rv = 0;
        foreach string name in (names) {
            ++rv;
            string child_path = path + "/" + name;
            *AbstractDataProvider child;
            string expected;
            try {
                child = dp.getChildProviderEx(name);
                expected = child.className();
            } catch (hash<ExceptionInfo> ex) {
                expected = ex.err;
            }
            string actual = p.callFunction("child", dp, name);
            if (actual != expected && actual != RefusedChildren{name}) {
                differences{child_path} = sprintf("host: %s, tenant: %s", expected, actual);
            }
            if (child && depth) {
                rv += compareChildren(p, child, child_path, depth - 1, \differences);
            }
        }
        return rv;
    }

    #! Returns a restricted Program with a sandbox
    private Program makeProgram() {
        Program p(PO_MODERN | PO_NO_CHILD_PO_RESTRICTIONS | Restricted);
        SandboxManager sm();
        sm.setEnforcementLevel(QSEL_TENANT_ISOLATION);
        sm.setFilesystemDefaultPolicy(False);
        sm.setNetworkDefaultPolicy(False);
        sm.addNetworkAllowedIPRange("127.0.0.1/32");
        p.setSandboxManager(sm);
        map p.loadModule($1), ("ConnectionProvider", "DataProvider");
        p.setParseOptions(PO_NO_MODULES);
        p.disableParseOptions(PO_NO_CHILD_PO_RESTRICTIONS);
        p.parse(TenantCode, "tenant");
        return p;
    }
}
