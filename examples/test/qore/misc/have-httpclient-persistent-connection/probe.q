# the probe of have-httpclient-persistent-connection.qtest: prints how the
# HAVE_HTTPCLIENT_PERSISTENT_CONNECTION option is seen in this execution mode

%modern

%ifdef HAVE_HTTPCLIENT_PERSISTENT_CONNECTION
const Ifdef = True;
%else
const Ifdef = False;
%endif

%ifndef HAVE_HTTPCLIENT_PERSISTENT_CONNECTION
const Ifndef = True;
%else
const Ifndef = False;
%endif

%if defined(HAVE_HTTPCLIENT_PERSISTENT_CONNECTION)
const IfDefined = True;
%else
const IfDefined = False;
%endif

# the name that the option had before it was released is not defined
%ifdef HAVE_HTTPCLIENT_PERSISTENT_PIN
const OldIfdef = True;
%else
const OldIfdef = False;
%endif

#! returns True if the constant exists
bool sub has_constant(string name) {
    try {
        Program p(PO_NEW_STYLE);
        p.parse("auto sub get() { return Option::" + name + "; }", "constant");
        return True;
    } catch (hash<ExceptionInfo> ex) {
        return False;
    }
}

string sub probe() {
    list<hash<auto>> l = select get_qore_option_list(), $1.constant == "HAVE_HTTPCLIENT_PERSISTENT_CONNECTION";
    hash<auto> h = get_qore_option_hash(){"HAVE_HTTPCLIENT_PERSISTENT_CONNECTION"} ?? {};
    # a Program created at run time sees the parse define too
    Program p(PO_NEW_STYLE);
    p.parse("bool sub get() {\n%ifdef HAVE_HTTPCLIENT_PERSISTENT_CONNECTION\nreturn True;\n%else\nreturn False;\n%endif\n}",
        "child");
    return sprintf("ifdef: %y, ifndef: %y, if defined: %y, constant: %y, list: %y, hash: %y, child: %y, "
        "defined in child: %y", Ifdef, Ifndef, IfDefined, Option::HAVE_HTTPCLIENT_PERSISTENT_CONNECTION, l, h,
        p.callFunction("get"), p.isDefined("HAVE_HTTPCLIENT_PERSISTENT_CONNECTION"));
}

string sub probe_old() {
    list<hash<auto>> l = select get_qore_option_list(), $1.constant == "HAVE_HTTPCLIENT_PERSISTENT_PIN"
        || $1.option == "httpclient persistent pin";
    Program p(PO_NEW_STYLE);
    # the lookup of the constant finds the current name
    return sprintf("old name: ifdef: %y, constants: %y, list: %y, hash: %y, defined in child: %y", OldIfdef,
        (has_constant("HAVE_HTTPCLIENT_PERSISTENT_CONNECTION"), has_constant("HAVE_HTTPCLIENT_PERSISTENT_PIN")), l,
        get_qore_option_hash().hasKey("HAVE_HTTPCLIENT_PERSISTENT_PIN"), p.isDefined("HAVE_HTTPCLIENT_PERSISTENT_PIN"));
}

print(probe() + "\n" + probe_old() + "\n");
