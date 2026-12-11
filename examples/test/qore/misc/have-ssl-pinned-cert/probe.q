# the probe of have-ssl-pinned-cert.qtest: prints how the HAVE_SSL_PINNED_CERT option is seen in this execution mode

%modern

%ifdef HAVE_SSL_PINNED_CERT
const Ifdef = True;
%else
const Ifdef = False;
%endif

%ifndef HAVE_SSL_PINNED_CERT
const Ifndef = True;
%else
const Ifndef = False;
%endif

%if defined(HAVE_SSL_PINNED_CERT)
const IfDefined = True;
%else
const IfDefined = False;
%endif

string sub probe() {
    list<hash<auto>> l = select get_qore_option_list(), $1.constant == "HAVE_SSL_PINNED_CERT";
    hash<auto> h = get_qore_option_hash(){"HAVE_SSL_PINNED_CERT"} ?? {};
    # a Program created at run time sees the parse define too
    Program p(PO_NEW_STYLE);
    p.parse("bool sub get() {\n%ifdef HAVE_SSL_PINNED_CERT\nreturn True;\n%else\nreturn False;\n%endif\n}", "child");
    return sprintf("ifdef: %y, ifndef: %y, if defined: %y, constant: %y, list: %y, hash: %y, child: %y, "
        "defined in child: %y", Ifdef, Ifndef, IfDefined, Option::HAVE_SSL_PINNED_CERT, l, h, p.callFunction("get"),
        p.isDefined("HAVE_SSL_PINNED_CERT"));
}

print(probe() + "\n");
