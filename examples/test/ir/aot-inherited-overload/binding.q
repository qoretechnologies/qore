# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
%modern
%include dispatch.qc

# Keep the calls at top level where --ir-dump shows whether they have a bound variant (qore#9765).
string s = ARGV[0] ?? "y";
int i = s.size();
bool c = i > 0;
printf("%s %s %s %s %s\n", Child::reply(i, "x" + s), Child::reply(i, s[0..0]),
    Child::reply(i, c ? "x" + s : s), Child::reply(i, "x" + i), Child::reply(i, "a" + s + "b"));
