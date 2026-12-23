# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# The cases of the ConnectionProviderDomains-<n>.qtest tests: each runs one part of them, so that each takes a short
# time, and together they run every case (see addPartCase())

#! ConnectionProvider declares the functional domains of its own code, and its members do not hand them to restricted callers
/** ConnectionProvider declares \c NETWORK, \c FILESYSTEM, \c EXTERNAL_INFO, \c THREAD_INFO, \c EMBEDDED_LOGIC,
    \c REFLECTION, \c PROCESS_CONTROL, \c THREAD_CONTROL and \c THREAD_CLASS in its module header, so a Program
    restricted from them (alone, together, with \c PO_LOCKDOWN without \c PO_NO_MODULES or with the options of a
    sandboxed Qorus interface), with or without a SandboxManager, loads it first or reuses it.  The members whose
    module code creates the clients of its FTP, HTTP and file system connections (\c get(), \c getAsync(),
    \c getPollImpl(), \c getDataProvider(), also of the \c filepoller and \c ftppoller subtypes, \c ping(),
    \c startPollConnect(), \c startPollRequest()) refuse code restricted from their domain with \c PERMISSION-DENIED,
    also through other library code and through a call resolved at run time, unless the host lent it the connection
    and the borrower calls it itself: library code acting for the borrower gets nothing for it, with a lent
    connection, a copy that the borrower makes, a connection that module code created in its initialization or a
    connection that the host created and library code holds; the refusal says that the connection was not lent to the
    caller; a refused ping does not change the state of the connection; the Class object of a connection scheme is of
    no use to code restricted from reflection; a connection of a provider module is lent; an unrestricted Program
    after a restricted first load gets the clients (qore#6954).

    A module that a Program has loaded is not checked again when another Program loads it, so each case runs in a
    child process of its own (\c connection-provider-domains/cp-domains-child.q); each execution mode runs in two parts,
    one loading ConnectionProvider from source and one from its AOT image.
*/
class ConnectionProviderDomainsBase inherits QUnit::Test {
    private {
        string qore_bin;
        string libqore_dir;
        string qlib_dir;
        string case_dir;
        string child;
        string binary_dir;
        string src_dir;
        *RefusedTcpPort refused;
        int closed_port;

        #! the part of the cases that this test runs (see addPartCase())
        int part;

        TmpDir tmp("qore-cp-domains-");

        const Orders = ("restricted-first", "sandboxed-first", "unrestricted-first");

        #! the restrictions of the cases, with the domains of the checks that they restrict
        const Restrictions = {
            "NETWORK": ("NETWORK",),
            "FILESYSTEM": ("FILESYSTEM",),
            "EXTERNAL_INFO": ("EXTERNAL_INFO",),
            "THREAD_INFO": ("THREAD_INFO",),
            "EMBEDDED_LOGIC": ("EMBEDDED_LOGIC",),
            "REFLECTION": ("REFLECTION",),
            "THREAD_CLASS": ("THREAD_CLASS",),
            "ALL": ("NETWORK", "FILESYSTEM", "EXTERNAL_INFO", "THREAD_INFO", "EMBEDDED_LOGIC", "REFLECTION",
                "THREAD_CLASS"),
            # PO_LOCKDOWN does not restrict embedded logic
            "LOCKDOWN": ("NETWORK", "FILESYSTEM", "EXTERNAL_INFO", "THREAD_INFO", "REFLECTION", "THREAD_CLASS"),
            # the parse options of a sandboxed Qorus interface: PO_LOCKDOWN with modules and thread classes, without
            # uncontrolled APIs
            "QORUS": ("NETWORK", "FILESYSTEM", "EXTERNAL_INFO", "THREAD_INFO", "REFLECTION"),
        };

        #! the checks of each domain, in the order of the child (cp-domains-child.q)
        const DomainChecks = {
            "NETWORK": ("n.http.get", "n.ftp.get", "n.http.poll", "n.http.startpoll", "n.http.ping",
                "n.http.ping.status", "n.helper.get", "n.call_method", "n.http.async", "n.ftp.async", "n.http.dp",
                "n.http.dp.subtype", "n.http.pollreq", "n.init.lib.get", "n.lent.http.get", "n.lent.ftp.get",
                "n.lent.http.startpoll", "n.lent.http.async", "n.lent.http.dp", "n.lent.lib.get", "n.copy.lib.get",
                "n.new.http", "n.held.get", "n.held.async", "n.held.dp", "n.held.ping", "n.held.poll",
                "n.held.pollreq", "n.ftp.dp.ftppoller", "n.lent.ftp.dp.ftppoller"),
            "FILESYSTEM": ("f.fs.get", "f.fs.poll", "f.fs.ping", "f.fs.ping.status", "f.helper.get",
                "f.lent.fs.get", "f.lent.lib.get", "f.new.fs", "f.fs.dp", "f.fs.dp.filepoller",
                "f.lent.fs.dp", "f.lent.fs.dp.filepoller"),
            "REFLECTION": ("r.scheme", "r.cls", "r.subtypes"),
            "THREAD_CLASS": ("c.new.fs", "c.monitor"),
            "EXTERNAL_INFO": ("x.provider.url", "x.provider.get"),
            "THREAD_INFO": ("x.provider.url", "x.provider.get"),
            "EMBEDDED_LOGIC": ("x.provider.url", "x.provider.get"),
        };
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        qore_bin = TestInterpreter::qore_interpreter();
        libqore_dir = ENV.QORE_LIBDIR ?? dirname(qore_bin);
        qlib_dir = realpath(get_script_dir() + "/../../../../../qlib");
        case_dir = normalize_dir(get_script_dir()) + "/connection-provider-domains";
        child = case_dir + "/cp-domains-child.q";

        binary_dir = tmp.path + "/binary-modules";
        mkdir(binary_dir);
        # the binary modules that ConnectionProvider and the modules that it loads require
        load_module("ConnectionProvider");
        load_module("FilePoller");
        foreach hash<auto> m in (get_module_hash().iterator()) {
            if (!m.user && m.filename) {
                symlink(m.filename, binary_dir + "/" + basename(m.filename));
            }
        }
        # ConnectionProvider's source alone, without its AOT image
        src_dir = tmp.path + "/cp-source";
        mkdir(src_dir);
        copyTree(qlib_dir + "/ConnectionProvider", src_dir + "/ConnectionProvider");

        refused = new RefusedTcpPort();
        closed_port = refused.port;

        addPartCase(1, "ConnectionProvider source (ast)", \testConnectionProvider(), ("source", "ast"));
        addPartCase(2, "ConnectionProvider qmod (ast)", \testConnectionProvider(), ("qmod", "ast"));
        addPartCase(3, "ConnectionProvider source (ir)", \testConnectionProvider(), ("source", "ir"));
        addPartCase(4, "ConnectionProvider qmod (ir)", \testConnectionProvider(), ("qmod", "ir"));
        addPartCase(5, "ConnectionProvider source (jit)", \testConnectionProvider(), ("source", "jit"));
        addPartCase(6, "ConnectionProvider qmod (jit)", \testConnectionProvider(), ("qmod", "jit"));
        addPartCase(7, "ConnectionProvider source (tiered)", \testConnectionProvider(), ("source", "tiered"));
        addPartCase(8, "ConnectionProvider qmod (tiered)", \testConnectionProvider(), ("qmod", "tiered"));

        set_return_value(main());
    }

    globalTearDown() {
        if (refused) {
            refused.close();
            remove refused;
        }
    }

    #! adds the case if it is in the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! copies the source files of a directory tree, without its AOT images
    private copyTree(string from, string to) {
        mkdir(to);
        Dir d();
        d.chdir(from);
        foreach string f in (d.listFiles()) {
            if (f =~ /\.qmod$/) {
                continue;
            }
            File o();
            o.open2(to + "/" + f, O_CREAT | O_TRUNC | O_WRONLY);
            o.write(ReadOnlyFile::readTextFile(from + "/" + f));
            o.close();
        }
        foreach string sub_dir in (d.listDirs()) {
            copyTree(from + "/" + sub_dir, to + "/" + sub_dir);
        }
    }

    private static string shellQuote(string str) {
        return "'" + replace(str, "'", "'\\''") + "'";
    }

    #! runs the child; returns its standard output, and its standard error in \a err
    private string run(string src, string mode, string restriction, string order, *reference<string> err) {
        string mod_dir = (src == "source" ? src_dir + ":" : "") + case_dir + ":" + qlib_dir + ":" + binary_dir;
        string err_path = sprintf("%s/%s-%s-%s-%s.err", tmp.path, src, mode, restriction, order);
        string cmd = sprintf("env QORE_MODULE_DIR_ONLY=1 LD_LIBRARY_PATH=%s DYLD_LIBRARY_PATH=%s QORE_LIBDIR=%s "
            "QORE_MODULE_DIR=%s QORE_CONNECTION_PROVIDERS=Q6954CpProvider %s -b --enable-debug %s %s %s %s %d 2>%s",
            shellQuote(libqore_dir), shellQuote(libqore_dir), shellQuote(libqore_dir), shellQuote(mod_dir),
            shellQuote(qore_bin), shellQuote(child), mode, restriction, order, closed_port, shellQuote(err_path));
        string out = backquote(cmd);
        err = ReadOnlyFile::readTextFile(err_path) ?? "";
        return out;
    }

    #! returns the result of a check of a restricted Program (\a prog \c "p") or of a sandboxed one (\c "s")
    private static string result(string prog, string check, hash<string, bool> dom) {
        switch (check) {
            # the module's code creates no client, ping or poll operation for code restricted from its domain with
            # a connection that it was not lent, also through other library code and a call resolved at run time,
            # and a refused ping does not change the state of the connection; a lent connection gives its clients
            # to the borrower that calls it
            case "n.http.ping.status":
            case "f.fs.ping.status":
                return "unchanged";
            case "n.lent.http.get": return "HTTPClient";
            case "n.lent.ftp.get": return "FtpClient";
            case "n.lent.http.startpoll": return "SocketPollOperation";
            case "n.lent.http.async": return "HttpClientConnectionManager";
            case "n.lent.http.dp": return "HttpClientDataProvider";
            # the sandbox's file system policy, which does not allow the directory, applies to a lent connection
            case "f.lent.fs.get":
                return prog == "s" ? "FILESYSTEM-ACCESS-DENIED" : "Dir";
            # under a sandbox, which governs the DataProvider module code that checks the provider's options, a
            # restriction of REFLECTION refuses the check of its boolean "lock" option first (Reflection::Type), as
            # DataProvider does not declare the domain yet (qore#6954, the DataProvider part of step 2)
            case "f.lent.fs.dp":
                if (prog == "s") {
                    return dom.REFLECTION ? "INVALID-FUNCTION-ACCESS" : "FILESYSTEM-ACCESS-DENIED";
                }
                return "FileDataProvider";
            # the poller's data provider is created for the borrower without file system access (its poller is not
            # started here)
            case "f.lent.fs.dp.filepoller": return "FileDelayedPollerDataProvider";
            # the FTP poller's data provider of a lent connection connects to its (closed) port; the sandbox's network
            # policy refuses the connection
            case "n.lent.ftp.dp.ftppoller":
                return prog == "s" ? "NETWORK-ACCESS-DENIED" : "SOCKET-CONNECT-ERROR";
            # the Class object of a scheme is of no use to code restricted from reflection
            case "r.scheme": return "HTTP connection";
            case "r.cls": return "INVALID-FUNCTION-ACCESS";
            case "r.subtypes": return "filepoller";
            # code restricted from a domain cannot create a connection of the domain
            case "n.new.http":
            case "f.new.fs":
                return "PERMISSION-DENIED";
            case "c.new.fs": return dom.FILESYSTEM ? "PERMISSION-DENIED" : "FilesystemConnection";
            case "c.monitor": return "1";
            # a connection of a provider module that resolves names for the calling code is lent to a restricted
            # Program, as library code creates it; under a sandbox, which governs the module's code that it calls, the
            # connection is the sandboxed code's own, and gives no client of a domain that the sandbox restricts
            case "x.provider.url": return "http://127.0.0.1:1";
            case "x.provider.get": return prog == "s" && dom.NETWORK ? "PERMISSION-DENIED (not lent)" : "HTTPClient";
        }
        # library code acting for the borrower gets nothing for it: with a lent connection, a copy that the borrower
        # makes, a connection that module code created in its initialization, or a connection that the host created
        # and library code holds
        return "PERMISSION-DENIED (not lent)";
    }

    #! returns the output that the child gives for a restriction
    private string expected(string src, string restriction) {
        list<string> l = ();
        if (restriction == "MODULES") {
            # a Program that may not load modules cannot load ConnectionProvider either: %requires is refused when it
            # is parsed
            l += ("p.load=PARSE-EXCEPTION", "s.load=PARSE-EXCEPTION");
        } else {
            l += ("p.load=loaded", "s.load=loaded");
            hash<string, bool> dom = map {$1: True}, Restrictions{restriction};
            foreach string prog in (("p", "s")) {
                hash<string, bool> done;
                foreach hash<auto> i in (DomainChecks.pairIterator()) {
                    if (!dom{i.key}) {
                        continue;
                    }
                    foreach string c in (i.value) {
                        if (done{c}) {
                            continue;
                        }
                        done{c} = True;
                        push l, sprintf("%s.%s=%s", prog, c, result(prog, c, dom));
                    }
                }
            }
        }
        # an unrestricted Program gets the clients, whichever Program loaded ConnectionProvider first
        l += (
            "u.n.http.get=HTTPClient",
            "u.n.helper.get=HTTPClient",
            "u.n.http.startpoll=SocketPollOperation",
            "u.n.http.async=HttpClientConnectionManager",
            "u.n.http.dp=HttpClientDataProvider",
            "u.n.http.pollreq=HttpRequestPollOperation",
            "u.n.lent.lib.get=HTTPClient",
            "u.n.held.get=HTTPClient",
            "u.n.held.async=HttpClientConnectionManager",
            "u.f.fs.get=Dir",
            "u.f.fs.dp=FileDataProvider",
            "u.f.fs.dp.filepoller=FileDelayedPollerDataProvider",
            # the FTP poller's data provider is created, and connects to the connection's (closed) port
            "u.n.ftp.dp.ftppoller=SOCKET-CONNECT-ERROR",
            "u.r.subtypes=filepoller",
            "u.x.provider.get=HTTPClient",
            "cp=" + src,
        );
        return l.join("\n") + "\n";
    }

    testConnectionProvider(string src, string mode) {
        if (src == "qmod" && !is_file(qlib_dir + "/ConnectionProvider/ConnectionProvider.qmod")) {
            testSkip("ConnectionProvider.qmod was not built; this case requires the AOT image of ConnectionProvider");
        }
        foreach string restriction in (keys Restrictions + ("MODULES",)) {
            foreach string order in (Orders) {
                string err;
                string out = run(src, mode, restriction, order, \err);
                string label = sprintf("%s %s %s %s", src, mode, restriction, order);
                string exp = expected(src, restriction);
                if (out != exp) {
                    label += "; stderr: " + err.substr(0, 4000);
                }
                assertEq(exp, out, label);
            }
        }
    }
}
