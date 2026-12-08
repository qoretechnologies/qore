%modern
# x += x on locals that hold a list, a hash or a string, which every execution mode must give as the AST interpreter
# gives it (qore#8937); see ../self-add-assign.qtest

sub fnAutoList() {
    auto l = (1, 2);
    l += l;
    printf("fn auto list: %y\n", l);
}

sub fnAutoHash() {
    auto h = {"a": 1, "b": (1, 2)};
    h += h;
    printf("fn auto hash: %y\n", h);
}

sub fnAutoNested() {
    auto l = ((1, 2), {"k": "v"}, "s");
    l += l;
    printf("fn auto nested: %y\n", l);
}

# the local is added to itself until it holds 2^3 times its elements
sub fnAutoLoop() {
    auto l = (1,);
    for (int i = 0; i < 3; ++i) {
        l += l;
    }
    printf("fn auto loop: %y\n", l);
}

# the copy that the operation makes leaves the other holder of the value as it was
sub fnAutoShared() {
    auto l = (1, 2);
    auto other = l;
    l += l;
    printf("fn auto shared: %y %y\n", l, other);
}

# the value added to itself is still changed in place afterwards: a list added to by another list
sub fnAutoThenOther() {
    auto l = (1, 2);
    l += l;
    l += (3,);
    printf("fn auto then other: %y\n", l);
}

# an untyped local that holds a reference changes the referenced list (qore_add_assign_through_reference())
sub fnAutoReference() {
    auto l = (1, 2);
    auto r = \l;
    r += l;
    printf("fn auto reference: %y\n", l);
    r += r;
    printf("fn auto reference self: %y\n", l);
}

sub fnTypedList() {
    list<auto> l = (1, 2);
    l += l;
    printf("fn typed list: %y\n", l);
}

sub fnTypedHash() {
    hash<auto> h = {"a": 1};
    h += h;
    printf("fn typed hash: %y\n", h);
}

sub fnAutoString() {
    auto s = "ab";
    s += s;
    printf("fn auto string: %y\n", s);
}

fnAutoList();
fnAutoHash();
fnAutoNested();
fnAutoLoop();
fnAutoShared();
fnAutoThenOther();
fnAutoReference();
fnTypedList();
fnTypedHash();
fnAutoString();

auto tl = (1, 2);
tl += tl;
printf("top auto list: %y\n", tl);
auto th = {"a": 1};
th += th;
printf("top auto hash: %y\n", th);
list<auto> ttl = (1, 2);
ttl += ttl;
printf("top typed list: %y\n", ttl);
