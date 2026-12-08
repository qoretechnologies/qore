#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The child process of stdDescriptorTest() in thread-name-other-cloexec.qtest (qore#8692), started with its standard
# descriptors on /dev/null (Linux, debug build): native code (the "cppapiuser" test module) closes descriptor 1, then
# the name of another thread is read.  The descriptor of the read (/proc/self/task/<tid>/comm) is the first descriptor
# created, so it gets the closed number, and must be moved above 2 (qore_move_internal_descriptor()), which
# dbg_std_descriptor_move_last() records.  Writes the results to the file given as "<key> <value>" lines.
#
# arguments: the results file

%modern

# the "cppapiuser" test module is built into the build tree and is not installed; the parent's module path has it
%requires cppapiuser

# the results file is opened while descriptor 1 is open, so that it does not take the number
File out();
out.open2(ARGV[0], O_CREAT | O_WRONLY | O_TRUNC);

#! writes a result line
sub result(string k, auto v) {
    out.printf("%s %s\n", k, v);
}

# a thread that names itself and waits until the name was read
Counter named(1);
Counter done(1);
int tid = background sub () {
    # the waiting thread is released however the naming ends
    bool released;
    on_exit {
        if (!released) {
            named.dec();
        }
    }
    set_thread_name("std-other");
    released = True;
    named.dec();
    done.waitForZero();
}();
on_exit {
    done.dec();
    thread_join(tid);
}
named.waitForZero();
# a first read while the standard descriptors are open, so that a descriptor that the process creates when it first
# reads a name is not one that the case counts
result("warmup-name", get_thread_name(tid));
call_function("dbg_std_descriptor_move_last");

# native code closes descriptor 1, which the parent opened on /dev/null
{
    hash<auto> c = cpp_api_fd_write_and_close(1, "/dev/null", "");
    if (!c.same_file || c.close_rc) {
        exit(2);
    }
}
result("closed", cpp_api_fd_flags(1));

# the descriptor of the read, seen while it is open (the child that the hook starts only lists nothing)
*hash<auto> h = call_function("dbg_thread_name_query_child", tid, ("/bin/sh", "-c", "true"));
result("name", h.name ?? "-");
result("fd", h.fd ?? "-");
result("moved", call_function("dbg_std_descriptor_move_last").from);
# without the hook
result("plain-name", get_thread_name(tid));
result("plain-moved", call_function("dbg_std_descriptor_move_last").from);
result("after", cpp_api_fd_flags(1));
