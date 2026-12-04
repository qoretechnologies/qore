# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# The cases of the ConnectionProviderDomains-<n>.qtest tests: each runs one part of them, so that each takes a short
# time, and together they run every case (see addPartCase())

#! ConnectionProvider declares the functional domains of its own code, and its members do not hand them to restricted callers
/** ConnectionProvider declares \c NETWORK, \c FILESYSTEM, \c EXTERNAL_INFO, \c THREAD_INFO, \c EMBEDDED_LOGIC,
    \c REFLECTION, \c PROCESS_CONTROL, \c THREAD_CONTROL and \c THREAD_CLASS in its module header, so a Program
    restricted from them (alone, together, with \c PO_LOCKDOWN without \c PO_NO_MODULES or with the options of a
    sandboxed Qorus interface), with or without a SandboxManager, loads it first or reuses it.  The members whose
    module code creates the clients of its FTP, HTTP and file system connections (\c get(), \c getPollImpl(),
    \c ping(), \c startPollConnect()) refuse code restricted from their domain with \c PERMISSION-DENIED, also through
    other library code and through a call resolved at run time, unless the host lent it the connection; a refused
    ping does not change the state of the connection; the Class object of a connection scheme is of no use to code
    restricted from reflection; a connection of a provider module is lent; an unrestricted Program after a restricted
    first load gets the clients (qore#6954).

    A module that a Program has loaded is not checked again when another Program loads it, so each case runs in a
    child process of its own (\c connection-provider-domains/cp-domains-child.q); part 1 loads ConnectionProvider from
    its source, part 2 from its AOT image.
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
        int closed_port;

        #! the part of the cases that this test runs (see addPartCase())
        int part;

        TmpDir tmp("qore-cp-domains-");

        const Modes = ("ast", "ir", "jit");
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
                "n.http.ping.status", "n.helper.get", "n.call_method", "n.lent.http.get", "n.lent.ftp.get",
                "n.lent.http.startpoll", "n.new.http"),
            "FILESYSTEM": ("f.fs.get", "f.fs.poll", "f.fs.ping", "f.fs.ping.status", "f.helper.get",
                "f.lent.fs.get", "f.new.fs"),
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

        closed_port = get_free_port("127.0.0.1");

        addPartCase(1, "ConnectionProvider from its source", \testConnectionProvider(), "source");
        addPartCase(2, "ConnectionProvider from its AOT image", \testConnectionProvider(), "qmod");

        set_return_value(main());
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
            case "n.http.ping.status":
            case "f.fs.ping.status":
                return "unchanged";
            case "n.lent.http.get": return "HTTPClient";
            case "n.lent.ftp.get": return "FtpClient";
            case "n.lent.http.startpoll": return "SocketPollOperation";
            # the sandbox's file system policy, which does not allow the directory, applies to a lent connection
            case "f.lent.fs.get": return prog == "s" ? "FILESYSTEM-ACCESS-DENIED" : "Dir";
            # the Class object of a scheme is of no use to code restricted from reflection
            case "r.scheme": return "HTTP connection";
            case "r.cls": return "INVALID-FUNCTION-ACCESS";
            case "r.subtypes": return "filepoller";
            # code restricted from the file system cannot create a file system connection
            case "c.new.fs": return dom.FILESYSTEM ? "PERMISSION-DENIED" : "FilesystemConnection";
            case "c.monitor": return "1";
            # a connection of a provider module that resolves names for the calling code is lent to a restricted
            # Program, as library code creates it; under a sandbox, which governs the module's code that it calls, the
            # connection is the sandboxed code's own, and gives no client of a domain that the sandbox restricts
            case "x.provider.url": return "http://127.0.0.1:1";
            case "x.provider.get": return prog == "s" && dom.NETWORK ? "PERMISSION-DENIED" : "HTTPClient";
        }
        return "PERMISSION-DENIED";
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
            "u.f.fs.get=Dir",
            "u.r.subtypes=filepoller",
            "u.x.provider.get=HTTPClient",
            "cp=" + src,
        );
        return l.join("\n") + "\n";
    }

    testConnectionProvider(string src) {
        if (src == "qmod" && !is_file(qlib_dir + "/ConnectionProvider/ConnectionProvider.qmod")) {
            testSkip("ConnectionProvider.qmod was not built; this case requires the AOT image of ConnectionProvider");
        }
        foreach string mode in (Modes) {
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
}
