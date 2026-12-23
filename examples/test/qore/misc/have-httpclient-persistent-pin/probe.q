# the probe of have-httpclient-persistent-pin.qtest: prints how the
# HAVE_HTTPCLIENT_PERSISTENT_PIN option is seen in this execution mode

%modern

%ifdef HAVE_HTTPCLIENT_PERSISTENT_PIN
const Ifdef = True;
%else
const Ifdef = False;
%endif

%ifndef HAVE_HTTPCLIENT_PERSISTENT_PIN
const Ifndef = True;
%else
const Ifndef = False;
%endif

%if defined(HAVE_HTTPCLIENT_PERSISTENT_PIN)
const IfDefined = True;
%else
const IfDefined = False;
%endif

string sub probe() {
    list<hash<auto>> l = select get_qore_option_list(), $1.constant == "HAVE_HTTPCLIENT_PERSISTENT_PIN";
    hash<auto> h = get_qore_option_hash(){"HAVE_HTTPCLIENT_PERSISTENT_PIN"} ?? {};
    # a Program created at run time sees the parse define too
    Program p(PO_NEW_STYLE);
    p.parse("bool sub get() {\n%ifdef HAVE_HTTPCLIENT_PERSISTENT_PIN\nreturn True;\n%else\nreturn False;\n%endif\n}",
        "child");
    return sprintf("ifdef: %y, ifndef: %y, if defined: %y, constant: %y, list: %y, hash: %y, child: %y, "
        "defined in child: %y", Ifdef, Ifndef, IfDefined, Option::HAVE_HTTPCLIENT_PERSISTENT_PIN, l, h,
        p.callFunction("get"), p.isDefined("HAVE_HTTPCLIENT_PERSISTENT_PIN"));
}

print(probe() + "\n");
