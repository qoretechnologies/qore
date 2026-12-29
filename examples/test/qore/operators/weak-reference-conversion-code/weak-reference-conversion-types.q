%modern
%allow-weak-references
%allow-opaque-references

# what a store through a weak reference does with the lists and hashes of the value is the same whether a member
# initializer of the target's hashdecl is a constant or runs code: with code, the value is converted from a copy, with
# no lock held, and the lists and hashes that the conversion leaves as they are take the place of their copies
# (qore#9670)

#! run once by the next member initializer
our *code while_converted;

int sub init() {
    if (while_converted) {
        code c = while_converted;
        remove while_converted;
        c();
    }
    return 5;
}

#! a weak reference that an initializer takes
our auto taken;

hashdecl Plain {
    int a;
    hash<string, list<auto>> m;
    auto x;
    hash h;
    list s;
    softlist<hash<auto>> sl;
    int n = 5;
}

hashdecl Coded {
    int a;
    hash<string, list<auto>> m;
    auto x;
    hash h;
    list s;
    softlist<hash<auto>> sl;
    int n = init();
}

#! a value whose first element has a list below \c m, whose values are converted, and one below \c x, which are not
hash<auto!> sub value() {
    list<auto> l = (7, 8);
    hash<auto!> m = {"l": l};
    remove l;
    list<auto> l1 = (1, 2);
    hash<auto!> element = {"a": 1, "m": m, "x": {"l": l1}};
    remove m;
    remove l1;
    list<auto!> k = (element,);
    remove element;
    return {"k": k};
}

#! calls the code, which makes a change, and returns the error or "OK"
string sub attempt(code change) {
    try {
        change();
        return "OK";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

sub kept_lists() {
    {
        hash<auto!> h = value();
        auto wm := h.k[0].m.l;
        auto wx := h.k[0].x.l;
        hash<string, list<hash<Plain>>> t = {};
        auto w := t;
        w.k = h.k;
        printf("assignment, Plain, source kept: %s %s in the target: %y %y\n", attempt(sub () { wm[0] = 9; }),
            attempt(sub () { wx[0] = 9; }), t.k[0].m, t.k[0].x);
    }
    {
        hash<auto!> h = value();
        auto wm := h.k[0].m.l;
        auto wx := h.k[0].x.l;
        hash<string, list<hash<Plain>>> t = {};
        auto w := t;
        w.k = remove h.k;
        printf("assignment, Plain, source removed: %s %s in the target: %y %y\n", attempt(sub () { wm[0] = 9; }),
            attempt(sub () { wx[0] = 9; }), t.k[0].m, t.k[0].x);
    }
    {
        hash<auto!> h = value();
        auto wm := h.k[0].m.l;
        auto wx := h.k[0].x.l;
        hash<string, list<hash<Coded>>> t = {};
        auto w := t;
        w.k = h.k;
        printf("assignment, Coded, source kept: %s %s in the target: %y %y\n", attempt(sub () { wm[0] = 9; }),
            attempt(sub () { wx[0] = 9; }), t.k[0].m, t.k[0].x);
    }
    {
        hash<auto!> h = value();
        auto wm := h.k[0].m.l;
        auto wx := h.k[0].x.l;
        hash<string, list<hash<Coded>>> t = {};
        auto w := t;
        w.k = remove h.k;
        printf("assignment, Coded, source removed: %s %s in the target: %y %y\n", attempt(sub () { wm[0] = 9; }),
            attempt(sub () { wx[0] = 9; }), t.k[0].m, t.k[0].x);
    }
    {
        hash<auto!> h = value();
        auto wm := h.k[0].m.l;
        auto wx := h.k[0].x.l;
        hash<string, list<list<hash<Plain>>>> t = {"k": ()};
        auto w := t;
        push w.k, h.k;
        printf("push, Plain, source kept: %s %s in the target: %y %y\n", attempt(sub () { wm[0] = 9; }),
            attempt(sub () { wx[0] = 9; }), t.k[0][0].m, t.k[0][0].x);
    }
    {
        hash<auto!> h = value();
        auto wm := h.k[0].m.l;
        auto wx := h.k[0].x.l;
        hash<string, list<list<hash<Plain>>>> t = {"k": ()};
        auto w := t;
        push w.k, remove h.k;
        printf("push, Plain, source removed: %s %s in the target: %y %y\n", attempt(sub () { wm[0] = 9; }),
            attempt(sub () { wx[0] = 9; }), t.k[0][0].m, t.k[0][0].x);
    }
    {
        hash<auto!> h = value();
        auto wm := h.k[0].m.l;
        auto wx := h.k[0].x.l;
        hash<string, list<list<hash<Coded>>>> t = {"k": ()};
        auto w := t;
        push w.k, h.k;
        printf("push, Coded, source kept: %s %s in the target: %y %y\n", attempt(sub () { wm[0] = 9; }),
            attempt(sub () { wx[0] = 9; }), t.k[0][0].m, t.k[0][0].x);
    }
    {
        hash<auto!> h = value();
        auto wm := h.k[0].m.l;
        auto wx := h.k[0].x.l;
        hash<string, list<list<hash<Coded>>>> t = {"k": ()};
        auto w := t;
        push w.k, remove h.k;
        printf("push, Coded, source removed: %s %s in the target: %y %y\n", attempt(sub () { wm[0] = 9; }),
            attempt(sub () { wx[0] = 9; }), t.k[0][0].m, t.k[0][0].x);
    }
    {
        hash<auto!> h = value();
        auto wm := h.k[0].m.l;
        auto wx := h.k[0].x.l;
        hash<string, list<list<hash<Plain>>>> t = {"k": ()};
        auto w := t;
        unshift w.k, h.k;
        printf("unshift, Plain, source kept: %s %s in the target: %y %y\n", attempt(sub () { wm[0] = 9; }),
            attempt(sub () { wx[0] = 9; }), t.k[0][0].m, t.k[0][0].x);
    }
    {
        hash<auto!> h = value();
        auto wm := h.k[0].m.l;
        auto wx := h.k[0].x.l;
        hash<string, list<list<hash<Plain>>>> t = {"k": ()};
        auto w := t;
        unshift w.k, remove h.k;
        printf("unshift, Plain, source removed: %s %s in the target: %y %y\n", attempt(sub () { wm[0] = 9; }),
            attempt(sub () { wx[0] = 9; }), t.k[0][0].m, t.k[0][0].x);
    }
    {
        hash<auto!> h = value();
        auto wm := h.k[0].m.l;
        auto wx := h.k[0].x.l;
        hash<string, list<list<hash<Coded>>>> t = {"k": ()};
        auto w := t;
        unshift w.k, h.k;
        printf("unshift, Coded, source kept: %s %s in the target: %y %y\n", attempt(sub () { wm[0] = 9; }),
            attempt(sub () { wx[0] = 9; }), t.k[0][0].m, t.k[0][0].x);
    }
    {
        hash<auto!> h = value();
        auto wm := h.k[0].m.l;
        auto wx := h.k[0].x.l;
        hash<string, list<list<hash<Coded>>>> t = {"k": ()};
        auto w := t;
        unshift w.k, remove h.k;
        printf("unshift, Coded, source removed: %s %s in the target: %y %y\n", attempt(sub () { wm[0] = 9; }),
            attempt(sub () { wx[0] = 9; }), t.k[0][0].m, t.k[0][0].x);
    }
    {
        hash<auto!> h = value();
        auto wm := h.k[0].m.l;
        auto wx := h.k[0].x.l;
        hash<string, list<list<hash<Plain>>>> t = {"k": ()};
        auto w := t;
        splice w.k, 0, 0, (h.k,);
        printf("splice, Plain, source kept: %s %s in the target: %y %y\n", attempt(sub () { wm[0] = 9; }),
            attempt(sub () { wx[0] = 9; }), t.k[0][0].m, t.k[0][0].x);
    }
    {
        hash<auto!> h = value();
        auto wm := h.k[0].m.l;
        auto wx := h.k[0].x.l;
        hash<string, list<list<hash<Plain>>>> t = {"k": ()};
        auto w := t;
        splice w.k, 0, 0, (remove h.k,);
        printf("splice, Plain, source removed: %s %s in the target: %y %y\n", attempt(sub () { wm[0] = 9; }),
            attempt(sub () { wx[0] = 9; }), t.k[0][0].m, t.k[0][0].x);
    }
    {
        hash<auto!> h = value();
        auto wm := h.k[0].m.l;
        auto wx := h.k[0].x.l;
        hash<string, list<list<hash<Coded>>>> t = {"k": ()};
        auto w := t;
        splice w.k, 0, 0, (h.k,);
        printf("splice, Coded, source kept: %s %s in the target: %y %y\n", attempt(sub () { wm[0] = 9; }),
            attempt(sub () { wx[0] = 9; }), t.k[0][0].m, t.k[0][0].x);
    }
    {
        hash<auto!> h = value();
        auto wm := h.k[0].m.l;
        auto wx := h.k[0].x.l;
        hash<string, list<list<hash<Coded>>>> t = {"k": ()};
        auto w := t;
        splice w.k, 0, 0, (remove h.k,);
        printf("splice, Coded, source removed: %s %s in the target: %y %y\n", attempt(sub () { wm[0] = 9; }),
            attempt(sub () { wx[0] = 9; }), t.k[0][0].m, t.k[0][0].x);
    }
    {
        hash<auto!> h = value();
        auto wm := h.k[0].m.l;
        auto wx := h.k[0].x.l;
        hash<string, list<hash<Plain>>> t = {};
        int i;
        auto w := t;
        (w.k, i) = (h.k, 1);
        printf("list assignment, Plain, source kept: %s %s in the target: %y %y\n", attempt(sub () { wm[0] = 9; }),
            attempt(sub () { wx[0] = 9; }), t.k[0].m, t.k[0].x);
    }
    {
        hash<auto!> h = value();
        auto wm := h.k[0].m.l;
        auto wx := h.k[0].x.l;
        hash<string, list<hash<Plain>>> t = {};
        int i;
        auto w := t;
        (w.k, i) = (remove h.k, 1);
        printf("list assignment, Plain, source removed: %s %s in the target: %y %y\n", attempt(sub () { wm[0] = 9; }),
            attempt(sub () { wx[0] = 9; }), t.k[0].m, t.k[0].x);
    }
    {
        hash<auto!> h = value();
        auto wm := h.k[0].m.l;
        auto wx := h.k[0].x.l;
        hash<string, list<hash<Coded>>> t = {};
        int i;
        auto w := t;
        (w.k, i) = (h.k, 1);
        printf("list assignment, Coded, source kept: %s %s in the target: %y %y\n", attempt(sub () { wm[0] = 9; }),
            attempt(sub () { wx[0] = 9; }), t.k[0].m, t.k[0].x);
    }
    {
        hash<auto!> h = value();
        auto wm := h.k[0].m.l;
        auto wx := h.k[0].x.l;
        hash<string, list<hash<Coded>>> t = {};
        int i;
        auto w := t;
        (w.k, i) = (remove h.k, 1);
        printf("list assignment, Coded, source removed: %s %s in the target: %y %y\n", attempt(sub () { wm[0] = 9; }),
            attempt(sub () { wx[0] = 9; }), t.k[0].m, t.k[0].x);
    }
}

#! holds the target of a store
class Holder {
    public {
        hash<string, list<hash<Plain>>> plain = {};
        hash<string, list<hash<Coded>>> coded = {};
        #! gets a value from the destructor
        Queue destroyed;
    }

    constructor(Queue destroyed) {
        self.destroyed = destroyed;
    }

    destructor() {
        destroyed.push(True);
    }
}

#! an opaque reference in the value stays one, so that the holder is not collected with it, and a strong one is found
sub cycles() {
    foreach string name in ("Plain", "Coded") {
        foreach bool opaque in (True, False) {
            Queue destroyed();
            int size;
            {
                Holder holder(destroyed);
                list<auto> l = (holder,);
                hash<auto!> x = {};
                if (opaque) {
                    x.l @= l;
                } else {
                    x.l = l;
                }
                hash<auto!> element = {"a": 1};
                element.x = x;
                remove x;
                list<auto!> k = (element,);
                remove element;
                auto wl := l;
                if (name == "Plain") {
                    auto w := holder.plain;
                    w.k = remove k;
                } else {
                    auto w := holder.coded;
                    w.k = remove k;
                }
                size = wl.size();
            }
            printf("%s, %s: %d destroyed: %y\n", name, opaque ? "opaque" : "strong", size, destroyed.size());
        }
    }
}

#! gives one value and changes the target meanwhile
class ChangingIterator inherits AbstractIterator {
    private {
        code change;
        int pos = 0;
    }

    constructor(code change) {
        self.change = change;
    }

    bool next() {
        if (pos++) {
            return False;
        }
        change();
        return True;
    }

    bool valid() {
        return pos == 1;
    }

    auto getValue() {
        return 3;
    }
}

#! an iterator that changes the type of the target is read once; a list beside it is converted for the new type
sub iterator() {
    list<auto> l = (7, 8);
    list<auto!> v = (NOTHING, l);
    auto wl := v[1];
    hash<auto> h = {};
    h.k = new list<list<list<int>>>();
    auto w := h;
    v[0] = new ChangingIterator(sub () { w.k = new list<list<list<float>>>(); });
    try {
        push w.k, v;
        wl[0] = 9;
        printf("an iterator and a list: %s %y source %y\n", h.k.fullType(), h.k, v[1]);
    } catch (hash<ExceptionInfo> ex) {
        printf("an iterator and a list: %s: %s source %y\n", ex.err, ex.desc, v[1]);
    }
}

#! members whose types strip the type of a value, or wrap it in a list, at each level, and a hash that a weak reference
#! in the value designates
sub other_members() {
    {
        list<auto> l = (7, 8);
        hash<string, list<auto>> h = {"l": l};
        list<list<auto>> s = (l,);
        hash<auto> p = {"p": 1};
        hash<auto!> element = {"a": 1, "h": h, "s": s, "sl": p};
        remove l;
        remove h;
        remove s;
        remove p;
        auto wh := element.h.l;
        auto ws := element.s[0];
        auto wp := element.sl;
        hash<string, list<hash<Plain>>> t = {};
        auto w := t;
        w.k = (element,);
        printf("Plain, other members: %s %s %s in the target: %y %y %y\n", attempt(sub () { wh[0] = 9; }),
            attempt(sub () { ws[0] = 9; }), attempt(sub () { wp.p = 9; }), t.k[0].h, t.k[0].s, t.k[0].sl);
    }
    {
        list<int> l = (7, 8);
        hash<string, list<int>> m = {"l": l};
        hash<auto!> x = {"m": m};
        remove l;
        remove m;
        x.w := x.m;
        hash<auto!> element = {"a": 1};
        element.x = remove x;
        auto wl := element.x.m.l;
        hash<string, list<hash<Plain>>> t = {};
        auto w := t;
        w.k = (element,);
        printf("Plain, a weak reference to a hash of the value: %s in the target: %y\n",
            attempt(sub () { wl[0] = 9; }), t.k[0].x);
    }
    {
        list<auto> l = (7, 8);
        hash<string, list<auto>> h = {"l": l};
        list<list<auto>> s = (l,);
        hash<auto> p = {"p": 1};
        hash<auto!> element = {"a": 1, "h": h, "s": s, "sl": p};
        remove l;
        remove h;
        remove s;
        remove p;
        auto wh := element.h.l;
        auto ws := element.s[0];
        auto wp := element.sl;
        hash<string, list<hash<Coded>>> t = {};
        auto w := t;
        w.k = (element,);
        printf("Coded, other members: %s %s %s in the target: %y %y %y\n", attempt(sub () { wh[0] = 9; }),
            attempt(sub () { ws[0] = 9; }), attempt(sub () { wp.p = 9; }), t.k[0].h, t.k[0].s, t.k[0].sl);
    }
    {
        list<int> l = (7, 8);
        hash<string, list<int>> m = {"l": l};
        hash<auto!> x = {"m": m};
        remove l;
        remove m;
        x.w := x.m;
        hash<auto!> element = {"a": 1};
        element.x = remove x;
        auto wl := element.x.m.l;
        hash<string, list<hash<Coded>>> t = {};
        auto w := t;
        w.k = (element,);
        printf("Coded, a weak reference to a hash of the value: %s in the target: %y\n",
            attempt(sub () { wl[0] = 9; }), t.k[0].x);
    }
}

#! an initializer takes a weak reference to a list or a hash of the value, which none designates before
/** The target must not share it: a write through the weak reference changes the source only, as after a store that runs
    no code.  A list below a hash that the target keeps as it is ("x") is shared if the reference was taken before the
    hash was stored, as in any store, and so also if it was taken during the store
*/
sub taken_while_converted() {
    hash<string, code> takes = {
        "a list below a typed hash": sub (auto wk) { taken := wk[0].m.l; },
        "a typed hash": sub (auto wk) { taken := wk[0].m; },
        "a hash": sub (auto wk) { taken := wk[0].h; },
        "a list": sub (auto wk) { taken := wk[0].s; },
        "a list below a hash": sub (auto wk) { taken := wk[0].x.l; },
    };
    foreach string name in (keys takes) {
        foreach bool before in (True, False) {
            hash<auto> h = {};
            h.k = ({"a": 1, "m": {"l": (7, 8)}, "h": {"p": (1, 2)}, "s": (3, 4), "x": {"l": (5, 6)}},);
            hash<string, list<hash<Coded>>> t = {};
            auto wk := h.k;
            auto w := t;
            code take = takes{name};
            if (!before) {
                # nothing below the list is designated when the store starts
                while_converted = sub () { take(\wk); };
            }
            w.k = h.k;
            if (before) {
                take(\wk);
            }
            string rc = attempt(sub () {
                if (taken.typeCode() == NT_LIST) {
                    taken[0] = 9;
                } else {
                    taken.new_key = (9,);
                }
            });
            printf("%s, taken %s the store: %s in the source: %y in the target: %y\n", name,
                before ? "after" : "during", rc, h.k[0], t.k[0]);
            remove taken;
        }
    }
}

hashdecl HoldsPlain {
    list<hash<Plain>> l;
}

hashdecl HoldsCoded {
    list<hash<Coded>> l;
}

#! the element that a store gives the target can be removed from it: the target counts the values that need a scan
sub removed_from_target() {
    {
        hash<auto!> h = value();
        auto wx := h.k[0].x.l;
        hash<HoldsPlain> t();
        auto w := t;
        w.l = h.k;
        auto x = remove t.l[0].x;
        printf("removed from the target, Plain: %y %y %y\n", x, wx, t.l);
    }
    {
        hash<auto!> h = value();
        auto wx := h.k[0].x.l;
        hash<HoldsCoded> t();
        auto w := t;
        w.l = h.k;
        auto x = remove t.l[0].x;
        printf("removed from the target, Coded: %y %y %y\n", x, wx, t.l);
    }
}

#! the error of an element that follows one whose initializer runs names the hashdecl whose member is assigned
sub error_texts() {
    list<auto> bad = ({"a": 1}, {"a": {"b": 1}});
    hash<HoldsPlain> p();
    auto wp := p;
    hash<HoldsCoded> c();
    auto wc := c;
    foreach code change in ((sub () { wp.l = bad; }, sub () { p.l = bad; }, sub () { wc.l = bad; },
        sub () { c.l = bad; })) {
        try {
            change();
            printf("no error\n");
        } catch (hash<ExceptionInfo> ex) {
            printf("%s: %s\n", ex.err, ex.desc);
        }
    }
    printf("nothing stored: %y %y\n", p, c);
}

kept_lists();
other_members();
taken_while_converted();
cycles();
iterator();
removed_from_target();
error_texts();
printf("end\n");
