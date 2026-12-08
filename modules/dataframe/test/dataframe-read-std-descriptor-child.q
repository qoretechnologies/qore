#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Child process for dataframe-read-std-descriptor.qtest (qore#8639).
# Arguments: <results_file> <case> <tmp_dir>

%modern
%no-child-restrictions

%requires dataframe
%requires cppapiuser

string out_path = ARGV[0];
string run_case = ARGV[1];
string dir = ARGV[2];

list<string> lines = ();

# runs of the debug hook that readCSV() calls between its two passes; it runs only on the seekable path, which needs
# QoreFdStreambuf::seekoff() to report a position, so a count of 1 proves that the seek path ran (qore#8639)
int pass1_hook_runs = 0;

sub set_pass1_hook() {
    if (Option::HAVE_LIBRARY_DEBUGGING) {
        call_function("DataFrame::dbg_csv_set_pass1_hook", sub () { ++pass1_hook_runs; });
    }
}

sub clear_pass1_hook() {
    if (Option::HAVE_LIBRARY_DEBUGGING) {
        call_function("DataFrame::dbg_csv_set_pass1_hook", NOTHING);
    }
}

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

# Like fd_is(), but distinguishes whether fd currently refers to `path` ("target") vs a transient unrelated fd
# opened briefly by another thread (such as glibc malloc reading /proc/sys/vm/overcommit_memory).
string sub fd_is_path(int fd, string path) {
    *hash<auto> h = cpp_api_fd_stat(fd);
    if (!h) {
        return "closed";
    }
    hash<StatInfo> target = hstat(path);
    if (h.dev == target.dev && h.inode == target.inode) {
        return "target";
    }
    hash<StatInfo> null_info = hstat("/dev/null");
    return (h.dev == null_info.dev && h.inode == null_info.inode) ? "null" : "transient";
}

try {
    string csv_in = dir + "/in.csv";
    string pq_path = dir + "/data.parquet";
    {
        File f();
        f.open2(csv_in, O_CREAT | O_WRONLY | O_TRUNC);
        f.write("a,b\n1,hello\n2,world\n");
    }

    if (run_case == "read-seekable") {
        close_stdout();
        *int before = Option::HAVE_LIBRARY_DEBUGGING
            ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
        set_pass1_hook();
        DataFrame df = DataFrame::readCSV(csv_in);
        clear_pass1_hook();
        *int after = Option::HAVE_LIBRARY_DEBUGGING
            ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
        push lines, sprintf("rows %d", df.numRows());
        if (Option::HAVE_LIBRARY_DEBUGGING) {
            push lines, sprintf("pass1_hook_runs %d", pass1_hook_runs);
        }
        push lines, sprintf("stdout_after %s", fd_is(1));
        if (exists before && exists after) {
            push lines, sprintf("moves_delta %d", after - before);
        }
    } else if (run_case == "read-no-sandbox" || run_case == "read-sandbox") {
        if (run_case == "read-sandbox") {
            SandboxManager sm();
            sm.addFilesystemAllowedPath(dir, QSEC_READ | QSEC_WRITE | QSEC_CREATE);
            Program pgm(PO_NEW_STYLE);
            pgm.setSandboxManager(sm);
            pgm.parse("sub noop() {}", "activate");
            close_stdout();
            *int before = Option::HAVE_LIBRARY_DEBUGGING
                ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
            DataFrame df = DataFrame::readCSV(csv_in);
            *int after = Option::HAVE_LIBRARY_DEBUGGING
                ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
            push lines, sprintf("rows %d", df.numRows());
            push lines, sprintf("stdout_after %s", fd_is(1));
            if (exists before && exists after) {
                push lines, sprintf("moves_delta %d", after - before);
            }
        } else {
            # Release-observable check: open the FIFO with separate O_RDONLY|O_NONBLOCK (keep_rd) and O_WRONLY (wf)
            # descriptors BEFORE closing fd 1 (so our harness fds are >= 3), then close fd 1 and run readCSV(fifo) in
            # a background thread with > 128 KiB payload. Writing > pipe buffer only completes once readCSV() has
            # finished open() + q_move_from_standard_descriptor() and is actively reading; probing fd 1 before
            # wf.close() proves readCSV() did not occupy fd 1 (works in Release).
            string fifo = dir + "/read.fifo";
            if (mkfifo(fifo, 0600)) {
                throw "MKFIFO-ERROR", strerror();
            }
            File keep_rd();
            keep_rd.open2(fifo, O_RDONLY | O_NONBLOCK);
            File wf();
            wf.open2(fifo, O_WRONLY);
            close_stdout();
            *int before = Option::HAVE_LIBRARY_DEBUGGING
                ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
            Counter done(1);
            set_pass1_hook();
            *DataFrame df;
            string bg_err = "";
            background sub () {
                on_exit {
                    keep_rd.close();
                    done.dec();
                }
                try {
                    df = DataFrame::readCSV(fifo);
                } catch (hash<ExceptionInfo> ex) {
                    bg_err = ex.err + ": " + ex.desc;
                }
            }();
            string write_err = "";
            string fd1_during = "";
            try {
                wf.write("a,b\n");
                string chunk = strmul("1,0123456789012345678901234567890123456789\n", 100);
                for (int i = 0; i < 40; ++i) {
                    wf.write(chunk);
                }
                fd1_during = fd_is_path(1, fifo);
            } catch (hash<ExceptionInfo> ex) {
                write_err = ex.err + ": " + ex.desc;
            }
            wf.close();
            done.waitForZero();
            keep_rd.close();
            clear_pass1_hook();
            if (bg_err.val()) {
                throw "READ-CSV-ERROR", bg_err;
            }
            if (write_err.val()) {
                throw "WRITE-FIFO-ERROR", write_err;
            }
            *int after = Option::HAVE_LIBRARY_DEBUGGING
                ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
            push lines, sprintf("rows %d", df.numRows());
            if (Option::HAVE_LIBRARY_DEBUGGING) {
                push lines, sprintf("pass1_hook_runs %d", pass1_hook_runs);
            }
            push lines, sprintf("fd1_during %s", fd1_during);
            push lines, sprintf("stdout_after %s", fd_is(1));
            if (exists before && exists after) {
                push lines, sprintf("moves_delta %d", after - before);
            }
        }
    } else if (run_case == "parquet-read-no-sandbox" || run_case == "parquet-read-sandbox") {
        # Prepare Parquet file before closing fd 1 (writeParquet is owned by #8548)
        DataFrame src = DataFrame::readCSV(csv_in);
        src.writeParquet(pq_path);
        if (run_case == "parquet-read-sandbox") {
            SandboxManager sm();
            sm.addFilesystemAllowedPath(dir, QSEC_READ | QSEC_WRITE | QSEC_CREATE);
            Program pgm(PO_NEW_STYLE);
            pgm.setSandboxManager(sm);
            pgm.parse("sub noop() {}", "activate");
        }
        close_stdout();
        *int before = Option::HAVE_LIBRARY_DEBUGGING
            ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
        DataFrame df = DataFrame::readParquet(pq_path);
        *int after = Option::HAVE_LIBRARY_DEBUGGING
            ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
        push lines, sprintf("rows %d", df.numRows());
        push lines, sprintf("stdout_after %s", fd_is(1));
        if (exists before && exists after) {
            push lines, sprintf("moves_delta %d", after - before);
        }
    } else if (run_case == "read-error-paths") {
        string csv_err = "";
        try {
            DataFrame::readCSV(dir + "/does-not-exist.csv");
        } catch (hash<ExceptionInfo> ex) {
            csv_err = ex.err;
        }
        push lines, sprintf("csv_err %s", csv_err);

        string pq_err = "";
        try {
            DataFrame::readParquet(dir + "/does-not-exist.parquet");
        } catch (hash<ExceptionInfo> ex) {
            pq_err = ex.err;
        }
        push lines, sprintf("parquet_err %s", pq_err);
    } else {
        throw "TEST-ERROR", sprintf("unknown case %y", run_case);
    }
} catch (hash<ExceptionInfo> ex) {
    push lines, sprintf("error %s: %s", ex.err, ex.desc);
}

File rf();
rf.open2(out_path, O_CREAT | O_WRONLY | O_TRUNC);
rf.write(lines.join("\n") + "\n");
rf.close();
