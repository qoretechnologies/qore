# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# decompresses the file given as the second argument with the function given as the first one, in a sandbox with the
# memory limit given as the third argument, and prints the error or "ok", then by how many kB the peak resident memory
# of the process grew ("grown: <kB>", Linux only); run by decompression-memory-limit.qtest (qore#10367)
%modern
%no-child-restrictions

*int sub get_peak() {
    if (!is_file("/proc/self/status")) {
        return NOTHING;
    }
    *list<*string> m = (ReadOnlyFile::readTextFile("/proc/self/status") =~ x/VmHWM:\s+([0-9]+) kB/);
    return m ? m[0].toInt() : NOTHING;
}

string func = shift ARGV;
binary input = ReadOnlyFile::readBinaryFile(shift ARGV);
SandboxManager sm();
sm.setMemoryLimit((shift ARGV).toInt());
Program p(PO_NO_CHILD_PO_RESTRICTIONS);
p.setSandboxManager(sm);
p.parse("%modern\nauto sub call(code c, *softlist<auto> args) { return call_function_args(c, args); }", "sandboxed");
# loads what a call needs
p.callFunction("call", int sub () { return 1; });
*int before = get_peak();
try {
    p.callFunction("call", int sub () {
        # LZ4 data has no size: the maximum is given
        return (func =~ /lz4/ ? call_function(func, input, 64 * 1024 * 1024) : call_function(func, input)).size();
    });
    printf("ok\n");
} catch (hash<ExceptionInfo> ex) {
    printf("%s\n", ex.err);
}
if (exists before) {
    printf("grown: %d\n", get_peak() - before);
}
