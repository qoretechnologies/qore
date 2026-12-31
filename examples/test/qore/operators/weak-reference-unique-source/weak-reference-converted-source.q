%modern
%allow-weak-references

# a list or a hash with one holder that is converted to another type stays the same container: the weak references to
# it designate the converted value, in every execution mode (qore#9670)

hash<string, int> sub int_hash(hash<string, int> h) {
    return h;
}

list<int> sub int_list(list<int> l) {
    return l;
}

hash<string, softint> sub soft_hash(hash<auto> h) {
    return new hash<string, softint>(h);
}

# assignments
hash<auto> h1 = {"a": 1};
hash<auto> w1 := h1;
hash<string, int> t1 = remove h1;
t1.b = 2;
printf("hash assignment: %y %s\n", w1, w1.fullType());

list<auto> l1 = (1, 2);
list<auto> wl1 := l1;
list<int> tl1 = remove l1;
tl1 += 3;
printf("list assignment: %y %s\n", wl1, wl1.fullType());

# new
hash<auto> h3 = {"a": "12"};
hash<auto> w3 := h3;
hash<string, softint> t3 = new hash<string, softint>(remove h3);
t3.b = 2;
printf("new hash: %y %s\n", w3, w3.fullType());

# the converted value is given to a variable without a type of its own, so nothing converts it once more
hash<auto> h13 = {"a": "1"};
hash<auto> w13 := h13;
auto t13 = new hash<string, softint>(remove h13);
printf("new hash without a target type: %y %s %y %s\n", t13, t13.fullType(), w13, w13.fullType());

list<auto> l3 = ("12", 3);
list<auto> wl3 := l3;
list<softint> tl3 = cast<list<softint>>(remove l3);
tl3 += 4;
printf("cast list: %y %s\n", wl3, wl3.fullType());

# cast
hash<auto> h4 = {"a": 1};
hash<auto> w4 := h4;
hash<string, int> t4 = cast<hash<string, int>>(remove h4);
t4.b = 2;
printf("cast: %y %s\n", w4, w4.fullType());

# a designated container in one that is not
hash<auto> h6 = {"in": {"a": "1"}, "l": {"b": 2}};
hash<auto> w6 := h6.in;
hash<string, hash<string, softint>> t6 = remove h6;
t6.in.c = 3;
printf("inner hash: %y %y\n", w6, t6);

# parameters and return values
hash<auto> h10 = {"a": 1};
hash<auto> w10 := h10;
hash<string, int> t10 = int_hash(remove h10);
t10.b = 2;
printf("parameter: %y\n", w10);

list<auto> l10 = (1,);
list<auto> wl10 := l10;
list<int> tl10 = int_list(remove l10);
tl10 += 2;
printf("list parameter: %y\n", wl10);

# a value that cannot be converted
hash<auto> h11 = {"a": 1, "b": "text"};
hash<auto> w11 := h11;
try {
    hash<string, int> t11 = h11;
    printf("not reached: %y\n", t11);
} catch (hash<ExceptionInfo> ex) {
    printf("refused: %s %y %y\n", ex.err, h11, w11);
}

# a container that another variable holds too is copied
hash<auto> h12 = {"a": 1};
hash<auto> w12 := h12;
hash<string, int> t12 = h12;
t12.b = 2;
printf("shared: %y %y %y\n", h12, w12, t12);

printf("soft: %y\n", soft_hash({"a": "5"}));

# a function that keeps its argument gets the caller's containers, not copies: a weak reference to a container in the
# registered value is valid for as long as the value is registered
hash<auto> h14 = {"in": {"a": 1}};
hash<auto> w14 := h14.in;
set_app_registry("weak-reference-converted-source", h14);
delete h14;
printf("registered: %y %y\n", get_app_registry("weak-reference-converted-source"), w14);
set_app_registry("weak-reference-converted-source", NOTHING);
