# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# child of backquote-closed-std-descriptors.qtest (qore#8661): native code (the cppapiuser test module) closes the
# standard descriptors given after the library was initialized, then the output of commands is captured with the
# backquote operator and backquote(); the results are written to the file given as the first argument, one per line:
#   <key> <value as %y>
# arguments: <result file> <descriptors to close: "0", "1", "2", "0,1", "0,2" or "all">

%modern
%no-child-restrictions

# the "cppapiuser" test module is built into the build tree and is not installed; the parent's module path has it
%requires cppapiuser

string out = ARGV[0];
list<int> closed = ARGV[1] == "all" ? (0, 1, 2) : (map $1.toInt(), ARGV[1].split(","));

hash<auto> rv;
# native code closes the standard descriptors, which the parent opened on /dev/null
foreach int fd in (closed) {
    hash<auto> c = cpp_api_fd_write_and_close(fd, "/dev/null", "");
    if (!c.same_file || c.close_rc) {
        rv.error = sprintf("descriptor %d could not be closed: %y", fd, c);
    }
}

if (!rv.error) {
    try {
        # the operator: the command's standard output is captured
        rv.op = `printf operator-output`;
        # backquote() with the exit code of the command
        int code = -1;
        rv.func = backquote("printf function-output; exit 3", \code);
        rv.code = code;
        # a command that writes more than a pipe buffer: the whole output is read
        rv.size = backquote("i=0; while [ $i -lt 2000 ]; do printf 0123456789012345678901234567890123456789; "
            "i=$((i + 1)); done").size();
    } catch (hash<ExceptionInfo> ex) {
        rv.error = sprintf("%s: %s: %s", get_ex_pos(ex), ex.err, ex.desc);
    }
}

# a debug library holds a command at its pipe (dbg_backquote_hold()): the numbers of the pipe's own descriptors are
# reported as "<read end>,<write end>"
if (!rv.error && Option::HAVE_LIBRARY_DEBUGGING) {
    try {
        call_function("dbg_backquote_hold");
        Queue q();
        background sub () {
            try {
                q.push(backquote("printf held-output"));
            } catch (hash<ExceptionInfo> ex) {
                # a backquote() that fails before the hold point releases the hold, so that the waiter returns
                call_function("dbg_backquote_release");
                q.push(sprintf("%s: %s", ex.err, ex.desc));
            }
        }();
        *hash<auto> pipe;
        {
            on_exit call_function("dbg_backquote_release");
            pipe = call_function("dbg_backquote_wait_held");
        }
        rv.held = q.get();
        rv.pipe = pipe ? (foldl $1 + "," + $2, (map $1.toString(), pipe.fds)) : "none";
    } catch (hash<ExceptionInfo> ex) {
        rv.error = sprintf("%s: %s: %s", get_ex_pos(ex), ex.err, ex.desc);
    }
}

# the result file is opened last, as it may take a closed standard descriptor number
File f();
f.open2(out, O_CREAT | O_TRUNC | O_WRONLY);
foreach hash<auto> i in (rv.pairIterator()) {
    f.printf("%s %y\n", i.key, i.value);
}
f.close();
