# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# declarations of the type "any" with a weak (:=) or opaque (@=) assignment (see ../any-weak-declaration.qtest)

%modern
%allow-weak-references
%allow-opaque-references

class C {
    public {
        int v = 1;
    }
}

C o();

# top-level declarations
any w := o;
any p @= o;
printf("top-level: w=%s:%d p=%s:%d\n", w.className(), w.v, p.className(), p.v);

# declarations in a function, also with a value after other whitespace
string sub f(C obj) {
    any w2 :=   obj;
    any p2
        @= obj;
    return sprintf("w2=%s:%d p2=%s:%d", w2.className(), w2.v, p2.className(), p2.v);
}
printf("function: %s\n", f(o));

# the weak reference does not keep the object
sub weak_release() {
    any w3;
    {
        C tmp();
        w3 := tmp;
    }
    try {
        printf("released: %y\n", w3.v);
    } catch (hash<ExceptionInfo> ex) {
        printf("released: %s\n", ex.err);
    }
}
weak_release();

# the any operator still parses
printf("any operator: %y\n", any (1, 2));
