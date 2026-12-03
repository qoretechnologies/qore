#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The C++ API of the read-only copy of the environment at library initialization (qore#8215), from a binary module's
# view: qore_get_startup_environment() and qore_get_startup_environment_value() give the environment that the process
# was started with, also after it was changed.  Run by startup-environment-api.qtest in an environment that it
# controls (env -i); prints only the values of the test's own variables.

%modern
%no-child-restrictions

%requires cppapiuser

#! the prefix of the test's own variables
const Prefix = "QORE_TEST_STARTUP_ENV_API_";

# the environment is changed before the copy is read for the first time: it was made when the library was initialized
setenv(Prefix + "A", "changed");
unsetenv(Prefix + "B");
setenv(Prefix + "NEW", "added");

foreach string name in (("A", "B", "C", "NEW")) {
    printf("%s=%y\n", name, cpp_api_startup_env_value(Prefix + name));
}

hash<auto> info = cpp_api_startup_env_info();
printf("macro=%y same=%y null-name=%y\n", info.macro, info.same, info.null_name);

hash<auto> cpp = cpp_api_startup_env();
printf("type=%s equal=%y\n", cpp.fullType(), cpp == get_startup_environment());
printf("own=%y\n", sort(select keys cpp, $1.equalPartial(Prefix)).join(","));
