#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Child process for fd-streambuf-std-descriptor.qtest (qore#8639).
# Arguments: <results_file> <case> <tmp_dir>

%modern
%no-child-restrictions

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
    # > 16 KiB payload to exercise QoreFdStreambuf overflow, xsputn direct write, underflow, and putback
    string payload = strmul("0123456789abcdef\n", 1024);
    string fpath = dir + "/streambuf-test.txt";

    if (run_case == "stdout-target") {
        hash<auto> r = cpp_api_fd_streambuf_test(fpath, payload);
        printf("STDOUT_MARKER_OK\n");
        flush();
        push lines, sprintf("write_fd %d", r.write_fd);
        push lines, sprintf("read_fd %d", r.read_fd);
        push lines, sprintf("write_ok %d", r.write_ok ? 1 : 0);
        push lines, sprintf("putback_ok %d", r.putback_ok ? 1 : 0);
        push lines, sprintf("content_eq %d", r.content == payload ? 1 : 0);
        push lines, sprintf("missing_open %d", r.missing_open ? 1 : 0);
        push lines, sprintf("missing_errno %d", r.missing_errno);
    } else {
        if (run_case == "sandboxed") {
            SandboxManager sm();
            sm.addFilesystemAllowedPath(dir, QSEC_READ | QSEC_WRITE | QSEC_CREATE);
            Program p(PO_NEW_STYLE);
            p.setSandboxManager(sm);
            p.parse("sub noop() {}", "activate");
        }
        close_stdout();
        *int before_moves = Option::HAVE_LIBRARY_DEBUGGING
            ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;

        hash<auto> r = cpp_api_fd_streambuf_test(fpath, payload);

        *int after_moves = Option::HAVE_LIBRARY_DEBUGGING
            ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;

        push lines, sprintf("write_fd %d", r.write_fd);
        push lines, sprintf("read_fd %d", r.read_fd);
        push lines, sprintf("write_ok %d", r.write_ok ? 1 : 0);
        push lines, sprintf("putback_ok %d", r.putback_ok ? 1 : 0);
        push lines, sprintf("content_eq %d", r.content == payload ? 1 : 0);
        push lines, sprintf("missing_open %d", r.missing_open ? 1 : 0);
        push lines, sprintf("missing_errno %d", r.missing_errno);
        push lines, sprintf("stdout_after %s", fd_is(1));
        if (exists before_moves && exists after_moves) {
            push lines, sprintf("moves_delta %d", after_moves - before_moves);
        }
    }
} catch (hash<ExceptionInfo> ex) {
    push lines, sprintf("error %s: %s", ex.err, ex.desc);
}

File f();
f.open2(out_path, O_CREAT | O_WRONLY | O_TRUNC);
f.write(lines.join("\n") + "\n");
