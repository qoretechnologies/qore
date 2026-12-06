#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Child process for dataframe-std-descriptor.qtest (qore#8639).
# Arguments: <results_file> <case> <tmp_dir>

%modern
%no-child-restrictions

%requires dataframe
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

# Runs df.writeCSV(write_path) against a FIFO whose background reader opens reader_open_path (default fifo_path)
# O_RDONLY and closes immediately to trigger EPIPE. Propagates any reader exception to the caller without hanging
# even if the reader open fails or writeCSV() fails before opening.
string sub run_fifo_write_with_early_close_reader(DataFrame df, string write_path, string fifo_path,
        *string reader_open_path) {
    string open_target = reader_open_path ?? fifo_path;
    Counter reader_done(1);
    string reader_err = "";
    background sub () {
        on_exit reader_done.dec();
        try {
            File rf();
            rf.open2(open_target, O_RDONLY);
            rf.close();
        } catch (hash<ExceptionInfo> ex) {
            reader_err = ex.err + ": " + ex.desc;
            # Deterministically unblock main's blocking writeCSV() open(O_WRONLY) (or main's O_RDWR unblock if
            # writeCSV() also failed before open) by pairing on fifo_path and closing immediately so main sees EPIPE.
            try {
                File wake();
                wake.open2(fifo_path, O_RDONLY);
                wake.close();
            } catch () {
            }
        }
    }();
    string write_err = "";
    try {
        df.writeCSV(write_path);
    } catch (hash<ExceptionInfo> ex) {
        write_err = ex.err;
    }
    # If writeCSV() failed before opening fifo_path (or before the background thread reached open()), holding
    # fifo_path open O_RDWR until reader_done reaches zero deterministically unblocks open(O_RDONLY) in every
    # scheduling order so reader_done.waitForZero() cannot hang.
    {
        File unblock();
        on_exit {
            reader_done.waitForZero();
            unblock.close();
        }
        unblock.open2(fifo_path, O_RDWR);
    }
    if (reader_err.val()) {
        throw "FIFO-READER-ERROR", reader_err;
    }
    return write_err;
}

try {
    string csv_in = dir + "/in.csv";
    string csv_out = dir + "/out.csv";
    string pq_path = dir + "/data.parquet";
    {
        File f();
        f.open2(csv_in, O_CREAT | O_WRONLY | O_TRUNC);
        f.write("a,b\n1,hello\n2,world\n");
    }

    if (run_case == "stdout-target") {
        # Actually close fd 1 without sandbox so readCSV/writeCSV exercise the closed-fd-1 path
        close_stdout();
        *int before = Option::HAVE_LIBRARY_DEBUGGING
            ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
        DataFrame df = DataFrame::readCSV(csv_in);
        df.writeCSV(csv_out);
        *int after = Option::HAVE_LIBRARY_DEBUGGING
            ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
        push lines, sprintf("rows %d", df.numRows());
        push lines, sprintf("written_ok %d", ReadOnlyFile::readTextFile(csv_out) == "a,b\n1,hello\n2,world\n" ? 1 : 0);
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
            # If readCSV() fails or exits early, on_exit closes keep_rd so the FIFO reader count drops to 0 and main's
            # wf.write() fails immediately with EPIPE instead of hanging.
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
            if (bg_err.val()) {
                throw "READ-CSV-ERROR", bg_err;
            }
            if (write_err.val()) {
                throw "WRITE-FIFO-ERROR", write_err;
            }
            *int after = Option::HAVE_LIBRARY_DEBUGGING
                ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
            push lines, sprintf("rows %d", df.numRows());
            push lines, sprintf("fd1_during %s", fd1_during);
            push lines, sprintf("stdout_after %s", fd_is(1));
            if (exists before && exists after) {
                push lines, sprintf("moves_delta %d", after - before);
            }
        }
    } else if (run_case == "write-no-sandbox" || run_case == "write-sandbox") {
        if (run_case == "write-sandbox") {
            DataFrame df = DataFrame::readCSV(csv_in);
            SandboxManager sm();
            sm.addFilesystemAllowedPath(dir, QSEC_READ | QSEC_WRITE | QSEC_CREATE);
            Program pgm(PO_NEW_STYLE);
            pgm.setSandboxManager(sm);
            pgm.parse("sub noop() {}", "activate");
            close_stdout();
            *int before = Option::HAVE_LIBRARY_DEBUGGING
                ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
            df.writeCSV(csv_out);
            *int after = Option::HAVE_LIBRARY_DEBUGGING
                ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
            string written = ReadOnlyFile::readTextFile(csv_out);
            push lines, sprintf("written_ok %d", written == "a,b\n1,hello\n2,world\n" ? 1 : 0);
            push lines, sprintf("stdout_after %s", fd_is(1));
            if (exists before && exists after) {
                push lines, sprintf("moves_delta %d", after - before);
            }
        } else {
            # Release-observable check: write > 160 KiB CSV to a FIFO so writeCSV() holds its descriptor open
            # after open() + q_move_from_standard_descriptor() while we probe fd 1 after reading the first byte.
            string big_csv = dir + "/big.csv";
            {
                File bf();
                bf.open2(big_csv, O_CREAT | O_WRONLY | O_TRUNC);
                bf.write("a,b\n");
                string chunk = strmul("1,0123456789012345678901234567890123456789\n", 100);
                for (int i = 0; i < 40; ++i) {
                    bf.write(chunk);
                }
            }
            DataFrame df = DataFrame::readCSV(big_csv);
            string ref_csv = dir + "/ref.csv";
            df.writeCSV(ref_csv);
            int expected_size = hstat(ref_csv).size;
            string fifo = dir + "/write.fifo";
            if (mkfifo(fifo, 0600)) {
                throw "MKFIFO-ERROR", strerror();
            }
            # Open keep_wr (O_RDWR) and rf (O_RDONLY) BEFORE closing fd 1 so our harness fds are >= 3.
            # keep_wr keeps a writer open so rf.readBinary() does not see premature EOF before writeCSV() opens the
            # FIFO; on_exit closes keep_wr so that if writeCSV() fails or exits early, the writer count drops to 0
            # and rf.readBinary() returns EOF immediately instead of hanging.
            File keep_wr();
            keep_wr.open2(fifo, O_RDWR);
            File rf();
            rf.open2(fifo, O_RDONLY);
            close_stdout();
            *int before = Option::HAVE_LIBRARY_DEBUGGING
                ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
            Counter done(1);
            string bg_err = "";
            background sub () {
                on_exit {
                    keep_wr.close();
                    done.dec();
                }
                try {
                    df.writeCSV(fifo);
                } catch (hash<ExceptionInfo> ex) {
                    bg_err = ex.err + ": " + ex.desc;
                }
            }();
            *binary first = rf.readBinary(1);
            string fd1_during = fd_is_path(1, fifo);
            int total = first.size();
            if (total > 0) {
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
            }
            done.waitForZero();
            rf.close();
            keep_wr.close();
            if (bg_err.val()) {
                throw "WRITE-CSV-ERROR", bg_err;
            }
            *int after = Option::HAVE_LIBRARY_DEBUGGING
                ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
            push lines, sprintf("written_ok %d", total > 100000 ? 1 : 0);
            push lines, sprintf("fd1_during %s", fd1_during);
            push lines, sprintf("stdout_after %s", fd_is(1));
            if (exists before && exists after) {
                push lines, sprintf("moves_delta %d", after - before);
            }
        }
    } else if (run_case == "parquet-no-sandbox" || run_case == "parquet-sandbox") {
        DataFrame df = DataFrame::readCSV(csv_in);
        if (run_case == "parquet-sandbox") {
            SandboxManager sm();
            sm.addFilesystemAllowedPath(dir, QSEC_READ | QSEC_WRITE | QSEC_CREATE);
            Program pgm(PO_NEW_STYLE);
            pgm.setSandboxManager(sm);
            pgm.parse("sub noop() {}", "activate");
        }
        close_stdout();
        *int before = Option::HAVE_LIBRARY_DEBUGGING
            ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
        df.writeParquet(pq_path);
        DataFrame df2 = DataFrame::readParquet(pq_path);
        *int after = Option::HAVE_LIBRARY_DEBUGGING
            ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
        push lines, sprintf("rows %d", df2.numRows());
        push lines, sprintf("stdout_after %s", fd_is(1));
        if (exists before && exists after) {
            push lines, sprintf("moves_delta %d", after - before);
        }
    } else if (run_case == "error-paths") {
        # missing CSV raises DATAFRAME-IO-ERROR
        string read_err = "";
        try {
            DataFrame::readCSV(dir + "/missing.csv");
        } catch (hash<ExceptionInfo> ex) {
            read_err = ex.err;
        }
        push lines, sprintf("read_err %s", read_err);

        # writeCSV to /dev/full (Linux) must report write/close error as DATAFRAME-IO-ERROR and not remove /dev/full
        if (is_dev("/dev/full")) {
            DataFrame df = DataFrame::readCSV(csv_in);
            string write_err = "";
            try {
                df.writeCSV("/dev/full");
            } catch (hash<ExceptionInfo> ex) {
                write_err = ex.err;
            }
            push lines, sprintf("devfull_err %s", write_err);
            push lines, sprintf("devfull_still_exists %d", is_dev("/dev/full") ? 1 : 0);
        } else {
            push lines, "devfull_err SKIPPED";
            push lines, "devfull_still_exists 1";
        }

        # writeCSV to a FIFO whose reader closes early (EPIPE) must report DATAFRAME-IO-ERROR and NOT remove the FIFO
        # (works regardless of whether the test runs as root or non-root, and on macOS where /dev/full does not exist)
        string fifo_err = dir + "/err.fifo";
        if (mkfifo(fifo_err, 0600)) {
            throw "MKFIFO-ERROR", strerror();
        }
        string big_err_csv = dir + "/big_err.csv";
        {
            File bf();
            bf.open2(big_err_csv, O_CREAT | O_WRONLY | O_TRUNC);
            bf.write("a,b\n");
            string chunk = strmul("1,0123456789012345678901234567890123456789\n", 100);
            for (int i = 0; i < 40; ++i) {
                bf.write(chunk);
            }
        }
        DataFrame big_df = DataFrame::readCSV(big_err_csv);
        string fifo_write_err = run_fifo_write_with_early_close_reader(big_df, fifo_err, fifo_err);
        push lines, sprintf("fifo_err %s", fifo_write_err);
        *hash<StatInfo> fst = hstat(fifo_err);
        push lines, sprintf("fifo_still_exists %d", (exists fst && fst.type == "FIFO") ? 1 : 0);

        # writeCSV through a symlink to /dev/full must not remove the symlink or /dev/full
        if (is_dev("/dev/full")) {
            string sym_devfull = dir + "/sym_devfull.csv";
            symlink("/dev/full", sym_devfull);
            DataFrame df = DataFrame::readCSV(csv_in);
            string sym_devfull_err = "";
            try {
                df.writeCSV(sym_devfull);
            } catch (hash<ExceptionInfo> ex) {
                sym_devfull_err = ex.err;
            }
            *hash<StatInfo> slst = hlstat(sym_devfull);
            push lines, sprintf("sym_devfull_err %s", sym_devfull_err);
            push lines, sprintf("sym_devfull_is_symlink %d", (exists slst && slst.type == "SYMBOLIC-LINK") ? 1 : 0);
        } else {
            push lines, "sym_devfull_err SKIPPED";
            push lines, "sym_devfull_is_symlink 1";
        }

        # writeCSV through a symlink to a FIFO whose reader closes early must not remove the symlink or the FIFO
        string fifo_sym_target = dir + "/err_sym.fifo";
        if (mkfifo(fifo_sym_target, 0600)) {
            throw "MKFIFO-ERROR", strerror();
        }
        string sym_fifo = dir + "/sym_fifo.csv";
        symlink(fifo_sym_target, sym_fifo);
        string sym_fifo_err = run_fifo_write_with_early_close_reader(big_df, sym_fifo, fifo_sym_target);
        *hash<StatInfo> sym_fifo_lst = hlstat(sym_fifo);
        *hash<StatInfo> sym_fifo_tgt = hstat(fifo_sym_target);
        push lines, sprintf("sym_fifo_err %s", sym_fifo_err);
        push lines, sprintf("sym_fifo_is_symlink %d",
            (exists sym_fifo_lst && sym_fifo_lst.type == "SYMBOLIC-LINK") ? 1 : 0);
        push lines, sprintf("sym_fifo_target_exists %d",
            (exists sym_fifo_tgt && sym_fifo_tgt.type == "FIFO") ? 1 : 0);

        # Forced open failure in the background FIFO reader thread must propagate FIFO-READER-ERROR, not hang
        string fifo_rf = dir + "/reader_fail.fifo";
        if (mkfifo(fifo_rf, 0600)) {
            throw "MKFIFO-ERROR", strerror();
        }
        string reader_fail_err = "";
        try {
            run_fifo_write_with_early_close_reader(big_df, fifo_rf, fifo_rf, dir + "/missing.fifo");
        } catch (hash<ExceptionInfo> ex) {
            reader_fail_err = ex.err + ": " + ex.desc;
        }
        push lines, sprintf("reader_fail_err %s", reader_fail_err);
    } else if (run_case == "error-paths-symlink-reg") {
        # Run with QORE_CHARSET=ISO-8859-1 so writing a UTF-8 U+20AC character triggers DATAFRAME-ENCODING-ERROR
        # after the file has been opened. Pins lstat() vs stat() in writeCSV()'s cleanup:
        # - symlink to a regular file must NOT be unlinked (lstat sees S_ISLNK, not S_ISREG)
        # - direct regular file MUST be unlinked (positive control)
        string reg_target = dir + "/reg_target.csv";
        {
            File rf();
            rf.open2(reg_target, O_CREAT | O_WRONLY | O_TRUNC);
            rf.write("initial\n");
        }
        string sym_reg = dir + "/sym_reg.csv";
        symlink(reg_target, sym_reg);
        string direct_reg = dir + "/direct_reg.csv";
        string utf8_euro = binary_to_string(<61e282ac>, "UTF-8");
        DataFrame enc_df({"s": (utf8_euro,)});

        string sym_reg_err = "";
        try {
            enc_df.writeCSV(sym_reg);
        } catch (hash<ExceptionInfo> ex) {
            sym_reg_err = ex.err;
        }
        *hash<StatInfo> sym_lst = hlstat(sym_reg);
        *hash<StatInfo> reg_st = hstat(reg_target);
        push lines, sprintf("sym_reg_err %s", sym_reg_err);
        push lines, sprintf("sym_reg_is_symlink %d",
            (exists sym_lst && sym_lst.type == "SYMBOLIC-LINK") ? 1 : 0);
        push lines, sprintf("sym_reg_target_exists %d",
            (exists reg_st && reg_st.type == "REGULAR") ? 1 : 0);

        string direct_reg_err = "";
        try {
            enc_df.writeCSV(direct_reg);
        } catch (hash<ExceptionInfo> ex) {
            direct_reg_err = ex.err;
        }
        push lines, sprintf("direct_reg_err %s", direct_reg_err);
        push lines, sprintf("direct_reg_removed %d", !exists hlstat(direct_reg) ? 1 : 0);
    }
} catch (hash<ExceptionInfo> ex) {
    push lines, sprintf("error %s: %s", ex.err, ex.desc);
}

File f();
f.open2(out_path, O_CREAT | O_WRONLY | O_TRUNC);
f.write(lines.join("\n") + "\n");
