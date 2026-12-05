#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the worker of module-isolation.qtest: loads the isomod test modules named in its arguments in that order (a name or
# the path of a module file), then prints for each module a line with its name, the result of its version() and of
# its isolated(), whether Qore isolates a module that declares it in this process (isolation_expected() of a module
# that is not isolated), the results of its default_encoding() and string_encoding(), and of its stack_guard(), how it
# sees the guard of the stack protector compared to the executable (qore#8558); a module that cannot be
# loaded gives a line with its name, "error" and the error code and description

%new-style
%require-types
%strict-args
%enable-all-warnings

const Namespaces = {
    "isomoda": "IsoModA",
    "isomodb": "IsoModB",
    "isomodc": "IsoModC",
    "isomodd": "IsoModD",
    "isomode": "IsoModE",
};

#! the modules that declare QORE_MODULE_ISOLATED_DEPENDENCIES
const Isolated = ("isomodb", "isomodd", "isomode");

#! the modules loaded, by name
hash<string, bool> loaded;
#! the load errors, by name
hash<string, string> errors;
list<string> names;

foreach string mod in (ARGV) {
    # the name of the module (ex: isomodb for a file isomodb-api-2.4.qmod)
    string name = (basename(mod) =~ x/^(isomod[a-e])/)[0] ?? basename(mod);
    names += name;
    try {
        load_module(mod);
        loaded{name} = True;
    } catch (hash<ExceptionInfo> ex) {
        errors{name} = sprintf("%s: %s", ex.err, replace(ex.desc, "\n", " "));
    }
}

# a module that is not isolated
*string plain = (select keys loaded, !inlist($1, Isolated))[0];
*bool expected = plain ? call_function(Namespaces{plain} + "::isolation_expected") : NOTHING;
printf("default %s\n", get_default_encoding());
foreach string name in (names) {
    if (errors{name}) {
        printf("%s error %s\n", name, errors{name});
        continue;
    }
    string ns = Namespaces{name};
    printf("%s %d %y %y %s %s %s\n", name, call_function(ns + "::version"), call_function(ns + "::isolated"),
        expected, call_function(ns + "::default_encoding"), call_function(ns + "::string_encoding"),
        call_function(ns + "::stack_guard"));
}
