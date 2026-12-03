# Copyright (C) 2026 Qore Technologies, s.r.o.
# remove and delete through a reference to a member of self, from a function that has no object of its own (qore#8094)
%modern

sub remove_it(reference<*int> r) {
    auto v = remove r;
    printf("removed: %y\n", v);
}

sub delete_it(reference<*int> r) {
    delete r;
}

# the reference is held by a variable that a closure binds
sub remove_bound(reference<*int> r) {
    code f = sub () { auto v = remove r; printf("bound removed: %y\n", v); };
    f();
}

# a reference to the reference
sub remove_nested(reference<*int> r) {
    remove_it(\r);
}

# a member of a hash member, through the reference
sub remove_key(reference<hash<auto>> r) {
    auto v = remove r.k;
    printf("key removed: %y\n", v);
}

our *int g = 7;

class C {
    private {
        *int i = 1;
        *int j = 2;
        *int k = 3;
        *int l = 4;
        hash<auto> h = {"k": 5, "m": 6};
    }

    run() {
        remove_it(\i);
        printf("i: %y\n", i);
        delete_it(\j);
        printf("j: %y\n", j);
        remove_bound(\k);
        printf("k: %y\n", k);
        remove_nested(\l);
        printf("l: %y\n", l);
        remove_key(\h);
        printf("h: %y\n", h);
        # a member removed through a reference made in another object's method is that object's
        C other();
        other.removeFrom(self);
        printf("i after other: %y\n", i);
    }

    removeFrom(C c) {
        c.setI(8);
        remove_it(\i);
        printf("other i: %y\n", i);
    }

    setI(int v) {
        i = v;
    }
}

C c();
c.run();
# a global through a reference, as before
remove_it(\g);
printf("g: %y\n", g);
