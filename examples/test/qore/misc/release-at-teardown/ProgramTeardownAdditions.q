%modern
%no-child-restrictions

# cases of ProgramTeardownAdditions.qtest (qore#9792): the first argument is the case, the second the path of the module
# that a destructor loads while the data of its Program is released
string load = sprintf("load_module('%s');", ARGV[1]);
string src = "class D { private { string name; bool load; } constructor(string n, bool l = False) { name = n; load = l; }\n"
    "    destructor() { if (load) { " + load + " } printf(\"%s\\n\", name); } }\n";
switch (ARGV[0]) {
    case "variables":
        map src += sprintf("our D v%d('v%02d', %y);\n", $1, $1, !$1), xrange(12);
        break;
    case "namespaces":
        # each of them can be released first
        map src += sprintf("namespace Own%d { our D v; }\nOwn%d::v = new D('n%02d', True);\n", $1, $1, $1), xrange(12);
        break;
    case "statics":
        map src += sprintf("class S%02d { public { static D v('s%02d', %y); } }\n", $1, $1, !$1), xrange(12);
        break;
}
Program p(PO_NEW_STYLE);
p.parse(src, "child");
p.run();
delete p;
printf("alive\n");
