#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Child process for astparser-std-descriptor.qtest (qore#8639).
# Arguments: <results_file> <case> <tmp_dir>

%modern
%no-child-restrictions

%requires astparser
%requires cppapiuser

string out_path = ARGV[0];
string run_case = ARGV[1];
string dir = ARGV[2];

list<string> lines = ();

sub close_stdout() {
    hash<auto> c = cpp_api_fd_write_and_close(1, "/dev/null", "");
    if (!c.same_file || c.close_rc) {
        exit(2);
    }
}

string sub fd_is(int fd) {
    if (cpp_api_fd_flags(fd) < 0) {
        return "closed";
    }
    hash<StatInfo> null_info = hstat("/dev/null");
    *hash<auto> h = cpp_api_fd_stat(fd);
    return (h && h.dev == null_info.dev && h.inode == null_info.inode) ? "null" : "other";
}

try {
    string src_path = dir + "/sample.q";
    string tree_path = dir + "/tree.txt";
    {
        File f();
        f.open2(src_path, O_CREAT | O_WRONLY | O_TRUNC);
        f.write("int sub add(int a, int b) { return a + b; }\n");
    }

    if (run_case == "stdout-target") {
        # Actually close fd 1 without sandbox so parseFile/printTree exercise the closed-fd-1 path
        close_stdout();
        *int before = Option::HAVE_LIBRARY_DEBUGGING
            ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
        AstParser p();
        *AstTree t = p.parseFile(src_path);
        t.printTree(tree_path);
        *int after = Option::HAVE_LIBRARY_DEBUGGING
            ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
        push lines, sprintf("parsed %d", exists t ? 1 : 0);
        push lines, sprintf("tree_nonempty %d", ReadOnlyFile::readTextFile(tree_path).val() ? 1 : 0);
        push lines, sprintf("stdout_after %s", fd_is(1));
        if (exists before && exists after) {
            push lines, sprintf("moves_delta %d", after - before);
        }
    } else if (run_case == "parse-no-sandbox" || run_case == "parse-sandbox") {
        AstParser p();
        if (run_case == "parse-sandbox") {
            SandboxManager sm();
            sm.addFilesystemAllowedPath(dir, QSEC_READ | QSEC_WRITE | QSEC_CREATE);
            Program pgm(PO_NEW_STYLE);
            pgm.setSandboxManager(sm);
            pgm.parse("sub noop() {}", "activate");
            close_stdout();
            *int before = Option::HAVE_LIBRARY_DEBUGGING
                ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
            *AstTree t = p.parseFile(src_path);
            *int after = Option::HAVE_LIBRARY_DEBUGGING
                ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
            push lines, sprintf("parsed %d", exists t ? 1 : 0);
            push lines, sprintf("stdout_after %s", fd_is(1));
            if (exists before && exists after) {
                push lines, sprintf("moves_delta %d", after - before);
            }
        } else {
            # Release-observable check: open the FIFO O_RDWR BEFORE closing fd 1 so our harness fd is >= 3.
            string fifo = dir + "/parse.fifo";
            if (mkfifo(fifo, 0600)) {
                throw "MKFIFO-ERROR", strerror();
            }
            File wf();
            wf.open2(fifo, O_RDWR);
            close_stdout();
            *int before = Option::HAVE_LIBRARY_DEBUGGING
                ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
            Counter done(1);
            *AstTree t;
            string bg_err = "";
            background sub () {
                on_exit done.dec();
                try {
                    t = p.parseFile(fifo);
                } catch (hash<ExceptionInfo> ex) {
                    bg_err = ex.err + ": " + ex.desc;
                }
            }();
            wf.write("int sub add(int a, int b) { return a + b; }\n");
            string comment_chunk = strmul("# 0123456789abcdef0123456789abcdef0123456789abcdef\n", 100);
            for (int i = 0; i < 35; ++i) {
                wf.write(comment_chunk);
            }
            string fd1_during = fd_is(1);
            wf.close();
            done.waitForZero();
            if (bg_err.val()) {
                throw "PARSE-FILE-ERROR", bg_err;
            }
            *int after = Option::HAVE_LIBRARY_DEBUGGING
                ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
            push lines, sprintf("parsed %d", exists t ? 1 : 0);
            push lines, sprintf("fd1_during %s", fd1_during);
            push lines, sprintf("stdout_after %s", fd_is(1));
            if (exists before && exists after) {
                push lines, sprintf("moves_delta %d", after - before);
            }
        }
    } else if (run_case == "print-no-sandbox" || run_case == "print-sandbox") {
        AstParser p();
        if (run_case == "print-sandbox") {
            *AstTree t = p.parseFile(src_path);
            SandboxManager sm();
            sm.addFilesystemAllowedPath(dir, QSEC_READ | QSEC_WRITE | QSEC_CREATE);
            Program pgm(PO_NEW_STYLE);
            pgm.setSandboxManager(sm);
            pgm.parse("sub noop() {}", "activate");
            close_stdout();
            *int before = Option::HAVE_LIBRARY_DEBUGGING
                ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
            t.printTree(tree_path);
            *int after = Option::HAVE_LIBRARY_DEBUGGING
                ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
            string tree_txt = ReadOnlyFile::readTextFile(tree_path);
            push lines, sprintf("tree_nonempty %d", tree_txt.val() ? 1 : 0);
            push lines, sprintf("stdout_after %s", fd_is(1));
            if (exists before && exists after) {
                push lines, sprintf("moves_delta %d", after - before);
            }
        } else {
            # Release-observable check: parse a source whose printTree() output exceeds 128 KiB and write to a FIFO
            # so printTree() holds its descriptor open while we probe fd 1 after reading the first byte.
            string big_src = dir + "/big.q";
            {
                File sf();
                sf.open2(big_src, O_CREAT | O_WRONLY | O_TRUNC);
                for (int i = 0; i < 200; ++i) {
                    sf.write(sprintf("int sub f_%d(int a, int b) { int c = a + b; return c * 2; }\n", i));
                }
            }
            *AstTree t = p.parseFile(big_src);
            string ref_tree = dir + "/ref_tree.txt";
            t.printTree(ref_tree);
            int expected_size = hstat(ref_tree).size;
            string fifo = dir + "/print.fifo";
            if (mkfifo(fifo, 0600)) {
                throw "MKFIFO-ERROR", strerror();
            }
            # Open the FIFO O_RDWR BEFORE closing fd 1 so our harness fd is >= 3.
            File rf();
            rf.open2(fifo, O_RDWR);
            close_stdout();
            *int before = Option::HAVE_LIBRARY_DEBUGGING
                ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
            Counter done(1);
            string bg_err = "";
            background sub () {
                on_exit done.dec();
                try {
                    t.printTree(fifo);
                } catch (hash<ExceptionInfo> ex) {
                    bg_err = ex.err + ": " + ex.desc;
                }
            }();
            *binary first = rf.readBinary(1);
            string fd1_during = fd_is(1);
            int total = first.size();
            while (total < expected_size) {
                int want = expected_size - total;
                if (want > 16384) {
                    want = 16384;
                }
                *binary b = rf.readBinary(want);
                if (!b.size()) {
                    break;
                }
                total += b.size();
            }
            done.waitForZero();
            rf.close();
            if (bg_err.val()) {
                throw "PRINT-TREE-ERROR", bg_err;
            }
            *int after = Option::HAVE_LIBRARY_DEBUGGING
                ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
            push lines, sprintf("tree_nonempty %d", total > 100000 ? 1 : 0);
            push lines, sprintf("fd1_during %s", fd1_during);
            push lines, sprintf("stdout_after %s", fd_is(1));
            if (exists before && exists after) {
                push lines, sprintf("moves_delta %d", after - before);
            }
        }
    } else if (run_case == "error-paths") {
        AstParser p();
        *AstTree missing = p.parseFile(dir + "/missing.q");
        push lines, sprintf("missing_null %d", !exists missing ? 1 : 0);
        push lines, sprintf("parse_err_count %d", p.getErrorCount());

        *AstTree t = p.parseFile(src_path);
        string print_err = "";
        try {
            t.printTree(dir + "/no-such-dir/tree.txt");
        } catch (hash<ExceptionInfo> ex) {
            print_err = ex.err;
        }
        push lines, sprintf("print_err %s", print_err);
    }
} catch (hash<ExceptionInfo> ex) {
    push lines, sprintf("error %s: %s", ex.err, ex.desc);
}

File f();
f.open2(out_path, O_CREAT | O_WRONLY | O_TRUNC);
f.write(lines.join("\n") + "\n");
