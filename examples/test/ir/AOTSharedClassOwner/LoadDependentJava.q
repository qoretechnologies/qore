%modern
# Copyright 2026 Qore Technologies, s.r.o.
# loads the modules given, in their order, and calls the method of each of them that it knows (see
# AOTSharedClassOwner.qtest)
const Calls = {
    "SharedJavaA": "SharedJavaA::Lists::add((\"a\",))",
    "DependentJava": "DependentJava::Lists::add((\"a\", \"b\", \"c\"))",
    "DependentJavaClient": "DependentJavaClient::Lists::add((\"a\", \"b\"))",
};
string code;
foreach string name in (ARGV) {
    code += sprintf("%%requires %s\n", name);
}
foreach string name in (ARGV) {
    code += sprintf("printf(\"%%d\\n\", %s);\n", Calls{name});
}
Program p(PO_NEW_STYLE);
p.parse(code, "calls");
p.run();
