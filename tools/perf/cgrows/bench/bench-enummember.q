%modern
%requires EnumIdentityB
# enum member identity loops (qore#8633): L=eqs (=== of a member with itself), eqd (=== of two members of one enum),
# eqx (=== of the same member from two declarations: the member of the module's own declaration and the member of the
# copy that this Program makes when it imports the enum; True after qore#8633, False before it, so a delta of eqx
# against a build without the fix includes the cost of a True result), eqy (=== of two different members from the two
# declarations: False in every build); N iterations; the modules are bench/modules/EnumIdentityA.qm
# and EnumIdentityB.qm (copies of those of examples/test/qore/enums/enum-import-identity, see cgmin.sh)
int sub f(int a) { return a + 1; }
int sub run_eq(int n, auto a, auto b) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += (a === b ? 1 : 0);
    }
    return t;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "eqs": run_eq(n, EnumIdentity::E::A, EnumIdentity::E::A); break;
    case "eqd": run_eq(n, EnumIdentity::E::A, EnumIdentity::E::B); break;
    case "eqx": run_eq(n, EnumIdentity::get_a(), EnumIdentity::E::A); break;
    case "eqy": run_eq(n, EnumIdentity::get_a(), EnumIdentity::E::B); break;
}
