# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# The cases of the UtilDomains-<n>.qtest tests: each runs one part of them, so that each takes a short time, and
# together they run every case (see addPartCase())

#! Util declares the functional domains of its own code, and its members do not hand them to restricted callers
/** Util declares \c NETWORK, \c FILESYSTEM, \c EXTERNAL_INFO, \c EMBEDDED_LOGIC and \c REFLECTION in its module
    header, so a Program restricted from them (alone, together, or with \c PO_LOCKDOWN without \c PO_NO_MODULES) can
    load it first; its members that would hand a domain to a restricted caller declare it (\c [dom=NETWORK]:
    get_free_port(), get_file_from_ftp(), get_file_from_sftp(), get_file_from_http()) or check the calling code
    (\c PERMISSION-DENIED: get_local_file(), the \c file URLs of get_file_from_url(), the key files of
    get_file_from_sftp(), tmp_location() and \c %EVAL= in parse_to_qore_value()), the same whether the restricted
    Program or the host loaded Util first, also when the call is made by other library code for the caller or by a
    method of an object that the host lent; a capability that library code created in its initialization still gets
    the temporary directory.  An unrestricted Program that uses Util after a restricted Program loaded it first gets
    the host's data and capabilities (qore#6954).

    A module that a Program has loaded is not checked again when another Program loads it, so each case runs in a
    child process of its own (\c util-domains/util-domains-child.q); part 1 loads Util from its source, part 2 from
    its AOT image.
*/
class UtilDomainsBase inherits QUnit::Test {
    private {
        string qore_bin;
        string libqore_dir;
        string qlib_dir;
        string case_dir;
        string child;
        string binary_dir;
        string src_dir;
        string data_dir;
        string tmp_dir;
        string cwd_x;
        int closed_port;

        #! the part of the cases that this test runs (see addPartCase())
        int part;

        TmpDir tmp("qore-util-domains-");

        const Modes = ("ast", "ir", "jit");
        const Orders = ("restricted-first", "unrestricted-first");

        #! the restrictions of the cases, with the domains that they restrict
        const Restrictions = {
            "NETWORK": ("NETWORK",),
            "FILESYSTEM": ("FILESYSTEM",),
            "EXTERNAL_INFO": ("EXTERNAL_INFO",),
            "EMBEDDED_LOGIC": ("EMBEDDED_LOGIC",),
            "REFLECTION": ("REFLECTION",),
            "ALL": ("NETWORK", "FILESYSTEM", "EXTERNAL_INFO", "EMBEDDED_LOGIC", "REFLECTION"),
            # PO_LOCKDOWN does not restrict embedded logic
            "LOCKDOWN": ("NETWORK", "FILESYSTEM", "EXTERNAL_INFO", "REFLECTION"),
            # the parse options of a sandboxed Qorus interface: PO_LOCKDOWN with modules and thread classes, without
            # uncontrolled APIs
            "QORUS": ("NETWORK", "FILESYSTEM", "EXTERNAL_INFO", "REFLECTION"),
        };

        #! the dummy value of the environment variable that the cases read
        const DummyValue = "q6954-dummy-value";

        #! the content of the file that the cases read
        const FileContent = "q6954-data";
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        qore_bin = TestInterpreter::qore_interpreter();
        libqore_dir = ENV.QORE_LIBDIR ?? dirname(qore_bin);
        qlib_dir = realpath(get_script_dir() + "/../../../../../qlib");
        case_dir = normalize_dir(get_script_dir()) + "/util-domains";
        child = case_dir + "/util-domains-child.q";

        binary_dir = tmp.path + "/binary-modules";
        mkdir(binary_dir);
        # the binary modules that Util and the modules that it loads require
        load_module("HttpClientIo");
        load_module("FileLocationHandler");
        foreach hash<auto> m in (get_module_hash().iterator()) {
            if (!m.user && m.filename) {
                symlink(m.filename, binary_dir + "/" + basename(m.filename));
            }
        }
        # Util's source alone, without its AOT image
        src_dir = tmp.path + "/util-source";
        mkdir(src_dir);
        File f();
        f.open2(src_dir + "/Util.qm", O_CREAT | O_TRUNC | O_WRONLY);
        f.write(ReadOnlyFile::readTextFile(qlib_dir + "/Util.qm"));
        f.close();

        data_dir = tmp.path + "/data";
        mkdir(data_dir);
        f.open2(data_dir + "/f.txt", O_CREAT | O_TRUNC | O_WRONLY);
        f.write(FileContent);
        f.close();
        tmp_dir = tmp.path + "/tmpdir";
        mkdir(tmp_dir);
        tmp_dir = realpath(tmp_dir);
        cwd_x = normalize_dir(getcwd() + "/x");
        closed_port = get_free_port("127.0.0.1");

        addPartCase(1, "Util from its source", \testUtil(), "source");
        addPartCase(2, "Util from its AOT image", \testUtil(), "qmod");

        set_return_value(main());
    }

    #! adds the case if it is in the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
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
            "QORE_MODULE_DIR=%s TMPDIR=%s Q6954_DATA_DIR=%s Q6954_UTIL_VAR=%s %s -b --enable-debug %s %s %s %s %s %d "
            "2>%s", shellQuote(libqore_dir), shellQuote(libqore_dir), shellQuote(libqore_dir), shellQuote(mod_dir),
            shellQuote(tmp_dir), shellQuote(data_dir), DummyValue, shellQuote(qore_bin), shellQuote(child), mode,
            restriction, order, shellQuote(data_dir), closed_port, shellQuote(err_path));
        string out = backquote(cmd);
        err = ReadOnlyFile::readTextFile(err_path) ?? "";
        return out;
    }

    #! returns the output that the child gives for a restriction
    private string expected(string src, string restriction, string order) {
        # a Program restricted from uncontrolled APIs that loads the helper module first: the module's
        # initialization cannot create its capability (by name, so the module loads), and the operation fails closed
        bool no_capability = order == "restricted-first" && inlist(restriction, ("LOCKDOWN", "QORUS"));
        list<string> l = ();
        if (restriction == "MODULES") {
            # a Program that may not load modules cannot load Util either: %requires is refused when it is parsed
            push l, "load=PARSE-EXCEPTION";
        } else {
            push l, "load=loaded";
            hash<string, bool> dom = map {$1: True}, Restrictions{restriction};
            if (dom.NETWORK) {
                l += map sprintf("n.parse.%s=PARSE-EXCEPTION:NETWORK", $1),
                    ("get_free_port", "get_file_from_ftp", "get_file_from_sftp", "get_file_from_http");
                # the members that declare NETWORK are refused at run time, also through other module code and a
                # call reference that it created; a lent object's method has the network that the host lends
                l += (
                    "n.call_function=INVALID-FUNCTION-ACCESS",
                    "n.helper.port_ref=INVALID-FUNCTION-ACCESS",
                    "n.url.ftp=INVALID-FUNCTION-ACCESS",
                    "n.url.sftp=INVALID-FUNCTION-ACCESS",
                    "n.url.http=INVALID-FUNCTION-ACCESS",
                    "n.helper.port=INVALID-FUNCTION-ACCESS",
                    "n.lent.port=int",
                );
            }
            bool normalized;
            if (dom.FILESYSTEM) {
                l += (
                    "f.get_local_file=PERMISSION-DENIED",
                    "f.url.file=PERMISSION-DENIED",
                    "f.url.file.var=PERMISSION-DENIED",
                    "f.url.file.default_path=PERMISSION-DENIED",
                    "f.sftp.key=" + (dom.NETWORK ? "INVALID-FUNCTION-ACCESS" : "PERMISSION-DENIED"),
                    "f.helper.local=PERMISSION-DENIED",
                    # the borrower's path: the code that the object was lent to counts
                    "f.lent.local=PERMISSION-DENIED",
                    "f.tmp_location=PERMISSION-DENIED",
                    "f.helper.tmp=PERMISSION-DENIED",
                    # the capability that library code created in its initialization gets the host's temporary
                    # directory; so does a lent object, which lends the file system, but in its method the borrower
                    # still decides whether the environment is read (SandboxManager::callerMayReadExternalInfo())
                    "f.helper.tmp_capability=" + (no_capability ? "Q6954-ERROR" : tmp_dir),
                    "f.lent.tmp=" + (dom.EXTERNAL_INFO ? "/tmp" : tmp_dir),
                    # a lockdown Program that loaded Util first: Util loads FileLocationHandler into its own
                    # Program, which still has the restrictions that Util does not declare, and FileLocationHandler
                    # does not declare its domains yet (qore#6954 step 2), so it cannot be loaded there
                    "f.placeholder=" + ((order == "restricted-first"
                        ? {"LOCKDOWN": "ILLEGAL-CLASS-INSTANTIATION", "QORUS": "PARSE-EXCEPTION"}{restriction}
                        : NOTHING) ?? "PERMISSION-DENIED"),
                    "x.normalize_dir=./x",
                );
                normalized = True;
            }
            if (dom.EXTERNAL_INFO) {
                l += (
                    "e.substitute=<empty>",
                    "e.tmp_location=" + (dom.FILESYSTEM ? "PERMISSION-DENIED" : "/tmp"),
                    "e.own_env=null",
                );
                if (!normalized) {
                    push l, "x.normalize_dir=./x";
                }
            }
            if (dom.EMBEDDED_LOGIC) {
                l += (
                    "l.eval=PERMISSION-DENIED",
                    "l.eval.hash=PERMISSION-DENIED",
                    "l.eval.yaml=PERMISSION-DENIED",
                    "l.helper.eval=PERMISSION-DENIED",
                    "l.lent.eval=PERMISSION-DENIED",
                    "l.str=x",
                    "l.plain={a: 1}",
                );
            }
            if (dom.FILESYSTEM) {
                # the directory that the host set for the Program, as it was set
                push l, "f.tmp_location.program_dir=" + data_dir;
            }
            if (restriction == "REFLECTION") {
                push l, "r.http=body";
            }
        }
        # an unrestricted Program gets the host's data and capabilities, whichever Program loaded Util first
        l += (
            "u.f.get_local_file=" + FileContent,
            "u.l.eval=int",
            "u.n.helper.port=int",
            "u.e.tmp_location=" + tmp_dir,
            "u.e.substitute=" + DummyValue,
            "u.x.normalize_dir=" + cwd_x,
            "ssh2=not loaded",
            "util=" + src,
        );
        return l.join("\n") + "\n";
    }

    testUtil(string src) {
        if (src == "qmod" && !is_file(qlib_dir + "/Util.qmod")) {
            testSkip("Util.qmod was not built; this case requires the AOT image of Util");
        }
        foreach string mode in (Modes) {
            foreach string restriction in (keys Restrictions + ("MODULES",)) {
                foreach string order in (Orders) {
                    string err;
                    string out = run(src, mode, restriction, order, \err);
                    string label = sprintf("%s %s %s %s", src, mode, restriction, order);
                    string exp = expected(src, restriction, order);
                    if (out != exp) {
                        label += "; stderr: " + err.substr(0, 4000);
                    }
                    assertEq(exp, out, label);
                }
            }
        }
    }
}
