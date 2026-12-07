#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The child process of stdDescriptorTest() in dataframe-pinned-write.qtest (qore#8548), started with its standard
# descriptors on /dev/null: native code (the "cppapiuser" test module) closes descriptor 1, then DataFrame::writeCSV()
# and DataFrame::writeParquet() write a FIFO, a new file and an existing file.  No descriptor of a write may take the
# closed number: the file would become the standard output of the process while it is written, and the output of
# other threads would go into it.  Writes the results to the file given as "<key> <value>" lines.
#
# A write to a FIFO shows the descriptors of the write while it runs: once the reader has read the first data, the
# writer can write at most what the pipe holds before it must wait for the reader, far from the end of the data, so
# its descriptors are open when descriptor 1 is checked.  The writes of regular files close their descriptors before
# they return; they are checked to succeed and to leave descriptor 1 closed.
#
# arguments: the directory of the files, the results file

%modern

%requires dataframe
# the "cppapiuser" test module is built into the build tree and is not installed; the parent's module path has it
%requires cppapiuser

const Timeout = 60s;

string dir = ARGV[0];
string out_path = ARGV[1];

# the results file is opened while descriptor 1 is open, so that it does not take the number
File out();
out.open2(out_path, O_CREAT | O_WRONLY | O_TRUNC);

#! writes a result line
sub result(string k, auto v) {
    out.printf("%s %s\n", k, v);
}

#! writes the frame given in the format given
sub write_frame(DataFrame::DataFrame df, string fmt, string path) {
    if (fmt == "csv") {
        df.writeCSV(path);
    } else {
        df.writeParquet(path);
    }
}

# unique values, so that the Parquet file is large too
DataFrame::DataFrame df({"v": map sprintf("value-%08d-%s", $1, ($1 * 7919).toString() + "abcdefghijklmnopqrstuvwxyz"),
    xrange(120000)});

# the reference files, written while descriptor 1 is open, which also makes the process create what it creates when
# it first writes
hash<string, binary> ref;
foreach string fmt in ("csv", "parquet") {
    string path = dir + "/ref." + fmt;
    write_frame(df, fmt, path);
    ref{fmt} = ReadOnlyFile::readBinaryFile(path);
    result(fmt + "-ref-size", ref{fmt}.size());
    # the existing file that a write replaces
    File f();
    f.open2(dir + "/existing." + fmt, O_CREAT | O_WRONLY | O_TRUNC);
    f.write("original\n");
}

# the readers open the FIFOs for reading and writing before the writers start, which does not wait for a writer: a
# writer opens a FIFO without waiting for a reader, and a FIFO that no process reads is an error; they are opened while
# descriptor 1 is open, so that they do not take the number
hash<string, File> rw;
foreach string fmt in ("csv", "parquet") {
    string fifo = dir + "/out." + fmt + ".fifo";
    if (mkfifo(fifo, 0600)) {
        result(fmt + "-mkfifo", strerror());
        exit(3);
    }
    rw{fmt} = new File();
    rw{fmt}.open2(fifo, O_RDWR);
}

# native code closes descriptor 1, which the parent opened on /dev/null
{
    hash<auto> c = cpp_api_fd_write_and_close(1, "/dev/null", "");
    if (!c.same_file || c.close_rc) {
        exit(2);
    }
}
result("closed", cpp_api_fd_flags(1));

foreach string fmt in ("csv", "parquet") {
    # the FIFO: descriptor 1 is checked while the writer has its descriptors open
    Queue res();
    background sub () {
        try {
            write_frame(df, fmt, dir + "/out." + fmt + ".fifo");
            res.push("none");
        } catch (hash<ExceptionInfo> ex) {
            res.push(ex.err + ": " + ex.desc);
        }
    }();
    binary data = rw{fmt}.readBinary(16, Timeout);
    result(fmt + "-fifo-during", cpp_api_fd_flags(1));
    # the rest is read until the size of the reference file: the reader holds the FIFO open for writing too, so it
    # does not see the end of the file
    while (data.size() < ref{fmt}.size()) {
        data += rw{fmt}.readBinary(ref{fmt}.size() - data.size(), Timeout);
    }
    result(fmt + "-fifo-result", res.get(Timeout));
    result(fmt + "-fifo-data", data == ref{fmt} ? "True" : "False");
    result(fmt + "-fifo-after", cpp_api_fd_flags(1));

    # a new file and an existing file
    foreach string name in ("new", "existing") {
        string path = dir + "/" + name + "." + fmt;
        try {
            write_frame(df, fmt, path);
            result(fmt + "-" + name + "-write", "none");
        } catch (hash<ExceptionInfo> ex) {
            result(fmt + "-" + name + "-write", ex.err);
        }
        result(fmt + "-" + name + "-data", ReadOnlyFile::readBinaryFile(path) == ref{fmt} ? "True" : "False");
        result(fmt + "-" + name + "-after", cpp_api_fd_flags(1));
    }
}
