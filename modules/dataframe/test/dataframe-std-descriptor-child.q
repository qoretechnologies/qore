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
        }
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
    } else if (run_case == "write-no-sandbox" || run_case == "write-sandbox") {
        DataFrame df = DataFrame::readCSV(csv_in);
        if (run_case == "write-sandbox") {
            SandboxManager sm();
            sm.addFilesystemAllowedPath(dir, QSEC_READ | QSEC_WRITE | QSEC_CREATE);
            Program pgm(PO_NEW_STYLE);
            pgm.setSandboxManager(sm);
            pgm.parse("sub noop() {}", "activate");
        }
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

        # writeCSV to /dev/full (Linux) must report write/close error as DATAFRAME-IO-ERROR
        if (is_dev("/dev/full")) {
            DataFrame df = DataFrame::readCSV(csv_in);
            string write_err = "";
            try {
                df.writeCSV("/dev/full");
            } catch (hash<ExceptionInfo> ex) {
                write_err = ex.err;
            }
            push lines, sprintf("devfull_err %s", write_err);
        } else {
            push lines, "devfull_err SKIPPED";
        }
    }
} catch (hash<ExceptionInfo> ex) {
    push lines, sprintf("error %s: %s", ex.err, ex.desc);
}

File f();
f.open2(out_path, O_CREAT | O_WRONLY | O_TRUNC);
f.write(lines.join("\n") + "\n");
