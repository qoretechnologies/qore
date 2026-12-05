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
            # Release-observable check: open the write end of a FIFO BEFORE closing fd 1 (so our harness fd is >= 3),
            # then close fd 1 and run readCSV(fifo) in a background thread with > 128 KiB payload. Writing > pipe
            # buffer only completes once readCSV() has finished open() + q_move_from_standard_descriptor() and is
            # actively reading; probing fd 1 before wf.close() proves readCSV() did not occupy fd 1 (works in Release).
            string fifo = dir + "/read.fifo";
            if (mkfifo(fifo, 0600)) {
                throw "MKFIFO-ERROR", strerror();
            }
            File wf();
            wf.open2(fifo, O_RDWR);
            close_stdout();
            *int before = Option::HAVE_LIBRARY_DEBUGGING
                ? call_function("dbg_std_descriptor_move_counts")[1] : NOTHING;
            Counter done(1);
            *DataFrame df;
            string bg_err = "";
            background sub () {
                on_exit done.dec();
                try {
                    df = DataFrame::readCSV(fifo);
                } catch (hash<ExceptionInfo> ex) {
                    bg_err = ex.err + ": " + ex.desc;
                }
            }();
            wf.write("a,b\n");
            string chunk = strmul("1,0123456789012345678901234567890123456789\n", 100);
            for (int i = 0; i < 40; ++i) {
                wf.write(chunk);
            }
            string fd1_during = fd_is(1);
            wf.close();
            done.waitForZero();
            if (bg_err.val()) {
                throw "READ-CSV-ERROR", bg_err;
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
                    df.writeCSV(fifo);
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
        Counter reader_done(1);
        background sub () {
            on_exit reader_done.dec();
            File rf();
            rf.open2(fifo_err, O_RDONLY);
            rf.close();
        }();
        string fifo_write_err = "";
        try {
            big_df.writeCSV(fifo_err);
        } catch (hash<ExceptionInfo> ex) {
            fifo_write_err = ex.err;
        }
        reader_done.waitForZero();
        push lines, sprintf("fifo_err %s", fifo_write_err);
        *hash<StatInfo> fst = hstat(fifo_err);
        push lines, sprintf("fifo_still_exists %d", (exists fst && fst.type == "FIFO") ? 1 : 0);
    }
} catch (hash<ExceptionInfo> ex) {
    push lines, sprintf("error %s: %s", ex.err, ex.desc);
}

File f();
f.open2(out_path, O_CREAT | O_WRONLY | O_TRUNC);
f.write(lines.join("\n") + "\n");
