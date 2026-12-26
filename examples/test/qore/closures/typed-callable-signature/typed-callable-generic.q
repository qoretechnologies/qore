# Copyright 2026 Qore Technologies, s.r.o.
# qore#10190: the signature belongs to the closure's instantiation, even after the creating call returns.
%modern

class Box<T> {
    public { T v; }
    constructor(T value) { v = value; }
    auto value() { return T sub () { return v; }; }
    code<Box<T>()> getter() { return Box<T> sub () { return self; }; }
    code<T(Box<T>)> reader() { return T sub (Box<T> b) { return b.v; }; }
}

code<Box<T>()> sub getter<T>(Box<T> b) {
    return Box<T> sub () { return b; };
}

auto sub delayed<T>() {
    return Box<T> sub (Box<T> b, int unused = 0) { return b; };
}

Box<int> i(42);
Box<string> s("word");
code<Box<int>()> gi = i.getter();
code<Box<string>()> gs = s.getter();
code<int(Box<int>)> read = i.reader();
printf("%d %s %d\n", read(gi()), gs().v, getter<int>(i)().v);

# The default argument makes this a compatible signature without an exact match.
auto a = delayed<int>();
auto b = delayed<string>();
code<Box<int>(Box<int>)> ci = a;
code<Box<string>(Box<string>)> cs = b;
printf("%d %s\n", ci(i).v, cs(s).v);
try {
    code<Box<int>(Box<int>)> wrong = b;
    printf("accepted: %y\n", wrong);
} catch (hash<ExceptionInfo> ex) {
    printf("%s\n", ex.err);
}

# A bare T can take NOTHING before binding, but an int argument cannot be omitted.
auto sub required<T>() { return int sub (T v) { return 1; }; }
try {
    code<int()> missing = required<int>();
    printf("accepted: %y\n", missing);
} catch (hash<ExceptionInfo> ex) {
    printf("%s\n", ex.err);
}

# A plain T in the shared signature must not hide a wrong return type.
try {
    code<int()> wrong = s.value();
    printf("accepted: %y\n", wrong);
} catch (hash<ExceptionInfo> ex) {
    printf("%s\n", ex.err);
}
