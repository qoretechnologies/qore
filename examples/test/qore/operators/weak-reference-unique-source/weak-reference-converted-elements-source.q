%modern
%allow-weak-references

# a list or a hash with one holder whose elements are converted for another type stays the same container: the weak
# references to it, and to the containers in it, designate the converted value (qore#9670).  Native code converts a
# value while the statement still holds it, so that it is copied there: only the interpreters run this program

# elements that are converted
hash<auto> h2 = {"a": "12", "b": 3};
hash<auto> w2 := h2;
hash<string, softint> t2 = remove h2;
t2.c = 4;
printf("converted values: %y %s\n", w2, w2.fullType());

list<auto> l2 = ("12", 3);
list<auto> wl2 := l2;
list<softint> tl2 = remove l2;
tl2 += 4;
printf("converted elements: %y %s\n", wl2, wl2.fullType());

# to a hash<auto!> and a list<auto!>
hash<string, int> h5 = {"a": 1};
hash<auto> w5 := h5;
hash<auto!> t5 = remove h5;
t5.b = "two";
printf("hash<auto!>: %y %s\n", w5, w5.fullType());

list<int> l5 = (1, 2);
list<auto> wl5 := l5;
list<auto!> tl5 = remove l5;
tl5 += "three";
printf("list<auto!>: %y %s\n", wl5, wl5.fullType());

# a designated container in a designated one
hash<auto> h7 = {"in": {"a": "1"}, "l": {"b": 2}};
hash<auto> w7 := h7;
hash<auto> wi7 := h7.in;
hash<string, hash<string, softint>> t7 = remove h7;
t7.in.c = 3;
t7.x = {"d": 4};
printf("both: %y %y %y\n", w7, wi7, t7);

list<auto> l8 = (("1", 2), (3,));
list<auto> wl8 := l8;
list<auto> wi8 := l8[0];
list<list<softint>> tl8 = remove l8;
push tl8[0], 5;
tl8 += list((6,));
printf("both lists: %y %y %y\n", wl8, wi8, tl8);

# a designated container two levels below a designated one
hash<auto> h9 = {"m": {"in": ("1", 2)}};
hash<auto> w9 := h9;
list<auto> wi9 := h9.m.in;
hash<string, hash<string, list<softint>>> t9 = remove h9;
push t9.m.in, 3;
printf("two levels: %y %y %y\n", w9, wi9, t9);

# an object in the container is destroyed with it
class Dtor {
    destructor() {
        print("destroyed\n");
    }
}
{
    hash<auto> h13 = {"a": new Dtor()};
    hash<auto> w13 := h13;
    hash<string, object> t13 = remove h13;
    printf("object: %y %y\n", keys w13, keys t13);
    remove t13.a;
    printf("after: %y %y\n", w13, t13);
}
