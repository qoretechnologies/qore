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
    # payload > 8 KiB to exercise both buffered overflow() and direct xsputn()
    string payload = strmul("line-0123456789-abcdef\n", 450);
    string target = dir + "/stream-test.txt";

    if (run_case == "stdout-target") {
        # Close stdout without sandbox: QoreFdOStream must move off fd 1 so a write to fd 1 gets EBADF
        # and cannot contaminate the opened output file.
        close_stdout();
        hash<auto> r = cpp_api_fd_streambuf_test(target, payload);
        push lines, sprintf("write_fd %d", r.write_fd);
        push lines, sprintf("read_fd %d", r.read_fd);
        push lines, sprintf("write_cloexec %d", r.write_cloexec ? 1 : 0);
        push lines, sprintf("read_cloexec %d", r.read_cloexec ? 1 : 0);
        push lines, sprintf("write_stdout_ebadf %d", r.write_stdout_ebadf ? 1 : 0);
        push lines, sprintf("content_eq %d", r.content == payload ? 1 : 0);
        push lines, sprintf("stdout_after %s", fd_is(1));
    } else if (run_case == "no-sandbox" || run_case == "sandboxed") {
        if (run_case == "sandboxed") {
            SandboxManager sm();
            sm.addFilesystemAllowedPath(dir, QSEC_READ | QSEC_WRITE | QSEC_CREATE);
            Program pgm(PO_NEW_STYLE);
            pgm.setSandboxManager(sm);
            pgm.parse("sub noop() {}", "activate");
        }
        close_stdout();
        *int before = Option::HAVE_LIBRARY_DEBUGGING
            ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
        hash<auto> r = cpp_api_fd_streambuf_test(target, payload);
        *int after = Option::HAVE_LIBRARY_DEBUGGING
            ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
        push lines, sprintf("write_fd %d", r.write_fd);
        push lines, sprintf("read_fd %d", r.read_fd);
        push lines, sprintf("write_cloexec %d", r.write_cloexec ? 1 : 0);
        push lines, sprintf("read_cloexec %d", r.read_cloexec ? 1 : 0);
        push lines, sprintf("write_stdout_ebadf %d", r.write_stdout_ebadf ? 1 : 0);
        push lines, sprintf("tell_unsupported %d", r.tell_unsupported ? 1 : 0);
        push lines, sprintf("write_seek_refused %d", r.write_seek_refused ? 1 : 0);
        foreach hash<auto> kv in (r.seek_checks.pairIterator()) {
            push lines, sprintf("seek_%s %d", kv.key, kv.value ? 1 : 0);
        }
        push lines, sprintf("write_ok %d", r.write_ok ? 1 : 0);
        push lines, sprintf("putback_ok %d", r.putback_ok ? 1 : 0);
        push lines, sprintf("content_eq %d", r.content == payload ? 1 : 0);
        push lines, sprintf("bad_flags_all_rejected %d", r.bad_flags_all_rejected ? 1 : 0);
        push lines, sprintf("bad_flags_none_created %d", r.bad_flags_none_created ? 1 : 0);
        push lines, sprintf("bad_flags_content_unchanged %d", r.bad_flags_content_unchanged ? 1 : 0);
        push lines, sprintf("missing_open %d", r.missing_open ? 1 : 0);
        push lines, sprintf("missing_errno %d", r.missing_errno);
        push lines, sprintf("stdout_after %s", fd_is(1));
        if (exists before && exists after) {
            push lines, sprintf("moves_delta %d", after - before);
        }
    }
} catch (hash<ExceptionInfo> ex) {
    push lines, sprintf("error %s: %s", ex.err, ex.desc);
}

File f();
f.open2(out_path, O_CREAT | O_WRONLY | O_TRUNC);
f.write(lines.join("\n") + "\n");
