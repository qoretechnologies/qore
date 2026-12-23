#!/usr/bin/env python3
"""Generate a reproducible Qore program comparing list writes with scalar union assignment.

Run python3 ufuzz.py > dates.q in a scratch directory, then run dates.q in
each execution mode and compile it with qcc -O0 and -O3. A failure names the
union, input and operator. Based on the random union probe for qore#9739.
"""
import random

SEED = 9775
DATES = ("date<absolute>", "date<relative>", "*date<absolute>", "*date<relative>")
OTHERS = ("softint", "softfloat", "softstring", "softbool", "softnumber", "int",
          "string", "binary", "*int", "*string", "float", "bool", "date")
WRITES = (
    "push l, v;",
    "unshift l, v;",
    "l += v;",
    "l += (v,);",
    "splice l, 0, 0, v;",
    "splice l, 0, 0, (v,);",
    "l[0] = v;",
)


def unions():
    rng = random.Random(SEED)
    seen = set()
    while len(seen) < 64:
        members = [rng.choice(DATES), *rng.sample(OTHERS, rng.randint(1, 3))]
        if len({m.lstrip("*").removeprefix("soft").split("<")[0] for m in members}) != len(members):
            continue
        if sum(m.startswith("soft") for m in members) > 1:
            continue
        rng.shuffle(members)
        name = rng.choice(("", "*")) + "union<" + ", ".join(members) + ">"
        if name not in seen:
            seen.add(name)
            yield name


def main():
    print("""%modern
string sub result(code op) {
    try {
        auto v = op();
        return sprintf("%s %y", v.type(), v);
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != "RUNTIME-TYPE-ERROR") {
            rethrow;
        }
        return ex.err;
    }
}
sub compareWrite(string label, auto v, string expected, code op) {
    string actual = result(op);
    if (expected != actual) {
        throw "TEST-ERROR", sprintf("%s with %y expected %s, got %s", label, v, expected, actual);
    }
}""")
    for i, union in enumerate(unions()):
        print(f"sub check{i}(auto v) {{")
        print(f"    string expected = result(auto sub () {{ {union} x = v; return x; }});")
        for write in WRITES:
            print(f'    compareWrite("{union} {write}", v, expected, auto sub () {{')
            print(f"        list<{union}> l(); {write} return l[0];")
            print("    });")
        print("}")
        print(f"check{i}(2020-01-01); check{i}(5D);")
    print('printf("OK\\n");')


if __name__ == "__main__":
    main()
