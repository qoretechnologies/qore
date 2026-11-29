%modern
# the cases of temp-scope-mark-removal.qtest (qore#6569): the release of a temp scope of the IR interpreter whose
# expression gives a value that was a temp of the enclosing scope (foldl and the conditional operator: the value kept
# is one of the operands, which the iteration pushed before the scope's mark)

# Copyright (C) 2026 Qore Technologies, s.r.o.

our list<string> log;

class D {
    public {
        string n;
    }

    constructor(string n) {
        self.n = n;
    }

    destructor() {
        log += "~" + n;
    }
}

#! the greatest string of a list: the value kept by each iteration is one of its operands
auto sub greatest(list<string> l) {
    return foldl ($1 > $2 ? $1 : $2), l;
}

#! the same with the operands swapped
auto sub greatest2(list<string> l) {
    return foldl ($2 > $1 ? $2 : $1), l;
}

#! nested conditional operators
auto sub nested(list<string> l) {
    return foldl ($1 > $2 ? ($1 > "b" ? $1 : $2) : ($2 > "a" ? $2 : $1)), l;
}

#! a foldl in the expression of a foldl
auto sub inner(list<list<string>> ll) {
    return foldl ((foldl ($1 > $2 ? $1 : $2), $2) > $1 ? (foldl ($1 > $2 ? $1 : $2), $2) : $1), ll;
}

#! a foldl in the expression of a map
auto sub mapped(list<list<string>> ll) {
    return map (foldl ($1 > $2 ? $1 : $2), $1), ll;
}

#! the values are objects: the destructors run when the AST interpreter runs them
auto sub objects(list<string> l) {
    list<D> dl = map new D($1), l;
    D d = foldl ($1.n > $2.n ? $1 : $2), dl;
    log += "foldl " + d.n;
    remove dl;
    log += "removed";
    return d.n;
}

#! objects made by the expression
auto sub made(list<string> l) {
    return foldl ($1 > $2 ? (new D($1)).n : (new D($2)).n), l;
}

#! a long list: each iteration's release of its scope is complete, so that the frame's cleanup does not grow
auto sub long(int n) {
    list<string> l = map sprintf("s%05d", $1), xrange(n);
    return foldl ($1 > $2 ? $1 : $2), l;
}

list<string> l = ("b", "a", "c");
list<list<string>> ll = (("a", "d"), ("c", "b"));
printf("greatest: %y\n", greatest(l));
printf("greatest2: %y\n", greatest2(l));
printf("nested: %y\n", nested(l));
printf("inner: %y\n", inner(ll));
printf("mapped: %y\n", mapped(ll));
printf("objects: %y %y\n", objects(l), log);
log = ();
printf("made: %y %y\n", made(l), log);
printf("long: %y\n", long(5000));
# the same at the top level, which tiered execution runs on the IR tier
printf("top level: %y\n", foldl ($1 > $2 ? $1 : $2), l);
