%modern
%allow-weak-references

# a list with one holder that is converted to an equal type stays the same list: the values of a list<date<absolute>>
# are those of a list<date> without a conversion, so only the type of the list changes, and the weak references to it
# show the values of the list, also after a later change through either of them (qore#9670).  Native code converts a
# value while the statement still holds it, so that it is copied there: only the interpreters run this program

list<string> sub day_texts(list<auto> l) {
    return map format_date("YYYY-MM-DD", $1), l;
}

list<date<absolute>> l1 = (2026-01-01, 2026-01-02);
list<auto> w1 := l1;
softlist<date> t1 = remove l1;
printf("converted: %y %y %s\n", day_texts(t1), day_texts(w1), w1.fullType());
# a change of the list
t1 += 2026-01-03;
printf("changed list: %y %y\n", day_texts(t1), day_texts(w1));
# a change through the weak reference
w1[0] = 2026-02-01;
printf("changed weak reference: %y %y\n", day_texts(t1), day_texts(w1));
