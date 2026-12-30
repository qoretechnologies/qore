#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# the child process of util-eval-callers.qtest: code restricted from embedded logic gives strings with %EVAL= to
# Util::parse_to_qore_value() directly and through the qlib modules that parse its strings, and uses a connection whose
# option string its unrestricted creator gave (qore#6954)

# Copyright (C) 2026 Qore Technologies, s.r.o.

# args: <exec mode> <path of a readable file>
# prints one "<check>=<result>" line per check

%modern
%no-child-restrictions

%requires Util
%requires DataProvider
%requires FileLocationHandler
%requires RestClient

const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT};

#! the code of the restricted Program
const Code = "%modern
%requires Util
%requires DataProvider
%requires FileLocationHandler
%requires RestClient

# the error of a call, with the functional domain named in its description, or its value
string sub attempt(code c) {
    try {
        return sprintf(\"%y\", c());
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + (ex.desc =~ /EMBEDDED_LOGIC/ ? \":EMBEDDED_LOGIC\" : \": \" + ex.desc);
    }
}

string sub t(string c, hash<auto> a) {
    switch (c) {
        case \"direct\": return attempt(auto sub () { return parse_to_qore_value(\"%EVAL=1+2\"); });
        case \"direct.hash\": return attempt(auto sub () { return parse_to_qore_value(\"{a=(%EVAL=1+2)}\"); });
        case \"call_function\":
            return attempt(auto sub () { return call_function(\"Util::parse_to_qore_value\", \"%EVAL=1+2\"); });
        case \"yaml\": return attempt(auto sub () { return parse_to_qore_value_with_yaml(\"%EVAL=1+2\"); });
        case \"rest.headers\": return attempt(auto sub () {
            RestClient::RestConnection conn(\"q6954\", \"q6954\", \"http://127.0.0.1:1\", {},
                {\"headers\": \"%EVAL={\\\"X-Q6954\\\": \\\"borrower\\\"}\"});
            return conn.getRealOptions().headers;
        });
        case \"dataprovider.factory\": return attempt(auto sub () {
            return DataProvider::DataProvider::getFactoryObjectFromString(\"q6954nofactory{a=(%EVAL=1+2)}\");
        });
        case \"dpql\": return attempt(auto sub () {
            DataProvider::DpqlParser p();
            return p.parse(\"{a=(%EVAL=1+2)}\");
        });
        case \"location.option\": return attempt(auto sub () {
            return FileLocationHandler::FileLocationHandler::getTextFileFromLocation(\"file://\" + a.file
                + \"{q6954=(%EVAL=1+2)}\");
        });
        case \"lent.creator_headers\": return attempt(auto sub () { return a.conn.getRealOptions().headers; });
        case \"str\": return attempt(auto sub () { return parse_to_qore_value(\"%STR=%EVAL=1+2\"); });
    }
    throw \"Q6954-ERROR\", c;
}
";

# the REST headers and the file location options are first and last, so that their expected lines are not next to
# the others
const Checks = ("rest.headers", "direct", "direct.hash", "call_function", "yaml", "dataprovider.factory", "dpql",
    "lent.creator_headers", "str", "location.option");

string mode = ARGV[0];
string file = ARGV[1];

# a connection that its unrestricted creator configures with an option string that it fixes: parsed when the
# connection is created, by its creator, then lent to the restricted Program
RestClient::RestConnection conn("q6954", "q6954", "http://127.0.0.1:1", {},
    {"headers": "X-Q6954=creator"});

Program p(PO_NEW_STYLE | PO_NO_EMBEDDED_LOGIC);
p.setExecMode(Modes{mode});
p.parse(Code, "restricted");
list<string> out = map $1 + "=" + p.callFunction("t", $1, {"file": file, "conn": conn}), Checks;

# the same for the unrestricted code of the host: the forms are read by CommandLineValues only
Program u(PO_NEW_STYLE);
u.setExecMode(Modes{mode});
u.parse(Code, "unrestricted");
out += map "u." + $1 + "=" + u.callFunction("t", $1, {"file": file, "conn": conn}), ("direct", "direct.hash");
printf("%s\n", out.join("\n"));
