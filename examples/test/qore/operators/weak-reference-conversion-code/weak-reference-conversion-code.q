%modern
%allow-weak-references

# the conversion of a value that is stored through a weak reference to a list or a hash runs the member initializers of
# a hashdecl, or reads an iterator, with no lock held: such code can wait for another thread that reads a list that a
# weak reference designates, and can read and change the target itself; it runs once for each hash that is made
# (qore#9670)

#! a list that a weak reference designates and that no store of this program changes
our list<auto> other = (1, 2, 3);
our auto other_ref := other;

#! how often the initializer of Info::n ran
our int runs;
#! called by the initializer of Info::n
our *code hook;

#! reads the list in another thread and waits for it
/** The time is only there to end the program if the thread cannot read the list
*/
string sub read_in_other_thread() {
    Queue q();
    background sub () {
        int sum;
        foreach int i in (other_ref) {
            sum += i;
        }
        q.push(sum + other_ref.size());
    }();
    try {
        return "read " + q.get(20s);
    } catch (hash<ExceptionInfo> ex) {
        return "no answer: " + ex.err;
    }
}

int sub init() {
    int n = ++runs;
    if (hook) {
        call_function_args(hook, ());
    }
    return n;
}

hashdecl Info {
    int a;
    int n = init();
}

hashdecl Other {
    int a;
    int n = init();
    string kind = "other";
}

hashdecl Extra {
    int a;
    auto x;
    int n = init();
}

hashdecl Outer {
    hash<Info> info();
    list<hash<Info>> infos;
    int n = init();
}

hashdecl WithReference {
    int a;
    *reference<int> r;
    int n = init();
}

hashdecl Failing {
    int a;
    int n = fail();
}

int sub fail() {
    throw "INIT-ERROR", "the initializer failed";
}

#! runs \a store with an initializer that waits for another thread, and prints the number of runs and the result
sub row(string name, code store, code result) {
    runs = 0;
    list<string> answers;
    hook = sub () {
        push answers, read_in_other_thread();
    };
    try {
        store();
        printf("%s: %y runs: %d %y\n", name, result(), runs, answers);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s: %s runs: %d %y result: %y\n", name, ex.err, ex.desc, runs, answers, result());
    }
    remove hook;
}

list<auto> sub plain(int a = 1) {
    hash<auto> h = {"a": a};
    list<auto> l = (h,);
    return l;
}

sub stores() {
    hash<string, list<hash<Info>>> h = {};
    auto w := h;
    row("assignment", sub () { w.k = plain(); }, auto sub () { return h; });
    row("assignment of a new key in a new list", sub () { w.k2 = plain(2) + plain(3); }, auto sub () { return h.k2; });
    row("+= to a list in the hash", sub () { w.k += plain(4); }, auto sub () { return h.k; });
    row("+= of a hash", sub () { w += {"m": plain(5), "n": plain(6)}; }, auto sub () { return h{"m", "n"}; });
    row("+= to no value", sub () { w.z += plain(7); }, auto sub () { return h.z; });
    row("list assignment", sub () { (w.p, w.q) = (plain(8), plain(9)); }, auto sub () { return h{"p", "q"}; });

    list<list<hash<Info>>> l = ();
    auto wl := l;
    row("push", sub () { push wl, plain(10); }, auto sub () { return l; });
    row("unshift", sub () { unshift wl, plain(11); }, auto sub () { return l; });
    row("splice", sub () { splice wl, 1, 0, (plain(12), plain(13)); }, auto sub () { return l; });
    row("extract", sub () { extract wl, 0, 3, (plain(14),); }, auto sub () { return l; });
    row("+= to a list", sub () { wl += (plain(15), plain(16)); }, auto sub () { return l; });
    row("assignment of an element", sub () { wl[0] = plain(17); }, auto sub () { return l[0]; });

    hash<string, list<hash<Outer>>> o = {};
    auto wo := o;
    hash<auto> inner = {"infos": plain(18)};
    list<auto> outer = (inner,);
    row("a hashdecl in a hashdecl", sub () { wo.k = outer; }, auto sub () { return o; });

    # 100 elements: the initializer runs once for each
    list<auto> many = map ("a": $1), xrange(100);
    runs = 0;
    w.many = many;
    printf("100 elements: %d %d runs: %d first: %y last: %y\n", h.many.size(), many.size(), runs, h.many.first(),
        h.many.last());
    # the operand is not changed
    printf("operand: %y %y\n", many.first(), many.last());
    runs = 0;
    wl += (many, many);
    printf("+= with 200 elements: runs: %d\n", runs);
}

# the code reads and changes the target
sub target_in_code() {
    hash<string, list<hash<Info>>> h = {};
    auto w := h;
    list<auto> seen;
    runs = 0;
    hook = sub () {
        push seen, w.keys();
        w{"by code " + runs} = ();
    };
    w.k = plain() + plain(2);
    printf("target read and changed by the code: %y seen: %y\n", h, seen);
    remove hook;
}

# the type of the target changes while the code runs: the values are converted again for the new type
sub changed_type() {
    # a hash that is made with a value has the type of that value
    hash<auto> h = {};
    h.l = new list<list<hash<Info>>>();
    auto w := h;
    runs = 0;
    hook = sub () {
        if (runs == 1) {
            w.l = new list<list<hash<Other>>>();
        }
    };
    push w.l, plain();
    printf("type changed once: %y %s runs: %d\n", h.l, h.l[0].type() == "list" ? h.l[0][0].kind : "-", runs);

    # a target that changes with each round: the store ends with an error, and nothing is stored
    runs = 0;
    hook = sub () {
        w.l = (runs % 2) ? new list<list<hash<Info>>>() : new list<list<hash<Other>>>();
    };
    try {
        push w.l, plain();
        printf("type changed always: stored\n");
    } catch (hash<ExceptionInfo> ex) {
        printf("type changed always: %s: %y runs: %d\n", ex.err, h.l, runs);
    }
    remove hook;
}

# a reference and an initializer in one value
sub with_reference() {
    hash<string, list<hash<WithReference>>> h = {};
    auto w := h;
    int target = 5;
    hash<auto> e = {"a": 1, "r": \target};
    list<auto> v = (e, {"a": 2});
    row("a reference and an initializer", sub () { w.k = v; }, auto sub () {
        return map ("a": $1.a, "n": $1.n, "r": exists $1.r), h.k;
    });
    h.k[0].r = 6;
    printf("through the reference: %d\n", target);
}

# lists that weak references designate, in the value that is stored
sub designated_operand() {
    hash<string, list<list<hash<Info>>>> h = {};
    auto w := h;
    list<auto> inner = plain(20);
    auto wi := inner;
    list<auto> v = (inner,);
    row("a designated list in the operand", sub () { w.k = v; }, auto sub () { return h; });
    push wi, {"a": 23};
    printf("the operand afterwards: %y the target: %y\n", inner, h.k);

    # the code changes the operand: what is stored is the operand as it was
    list<auto> again = plain(21) + plain(22);
    auto wa := again;
    runs = 0;
    hook = sub () {
        splice wa, 1;
    };
    w.k = (again,);
    remove hook;
    printf("the operand changed by the code: %y the target: %y\n", again, h.k);
}

class CountingIterator inherits AbstractIterator {
    private {
        int i = 0;
        int max;
        auto value;
    }

    public {
        int nexts;
        list<string> answers;
    }

    constructor(int max, auto value) {
        self.max = max;
        self.value = value;
    }

    bool valid() {
        return i > 0 && i <= max;
    }

    bool next() {
        ++nexts;
        push answers, read_in_other_thread();
        return ++i <= max;
    }

    auto getValue() {
        return value;
    }
}

#! an iterator whose first step runs \a call
class ChangingIterator inherits CountingIterator {
    private {
        code call;
    }

    constructor(code call) : CountingIterator(2, 7) {
        self.call = call;
    }

    bool next() {
        if (!nexts) {
            call();
        }
        return CountingIterator::next();
    }
}

# another thread changes the operand itself while the value is made from it: the value has the contents of its start
sub operand_changed_by_other_thread() {
    hash<string, list<hash<Info>>> h = {};
    auto w := h;
    foreach string op in (("=", "+=")) {
        list<auto> operand = plain(1) + plain(2) + plain(3);
        auto ow := operand;
        runs = 0;
        hook = sub () {
            if (runs != 1) {
                return;
            }
            Queue q();
            background sub () {
                ow[2].a = 99;
                push ow, plain(4)[0];
                q.push(True);
            }();
            q.get(20s);
        };
        if (op == "=") {
            w.k = operand;
        } else {
            w += {"k": operand};
        }
        remove hook;
        printf("operand changed meanwhile %s: %y operand: %y\n", op, (map $1.a, h.k), (map $1.a, operand));
    }
}

#! an iterator whose last step cancels the thread
class CancellingIterator inherits CountingIterator {
    constructor() : CountingIterator(2, 7) {
    }

    bool next() {
        bool rv = CountingIterator::next();
        if (!rv) {
            # only another thread can cancel this one; the wait for it is no cancellation point
            defer_thread_cancel(sub () {
                int tid = gettid();
                Queue q();
                background sub () {
                    cancel_thread(tid);
                    q.push(True);
                }();
                q.get(20s);
            });
        }
        return rv;
    }
}

# the thread is cancelled after the value is made, when the operand is compared with its copy: nothing is stored
sub cancelled_comparison() {
    foreach string op in (("=", "+=")) {
        hash<string, list<list<int>>> h = {"k": ((0,),)};
        auto w := h;
        CancellingIterator it();
        # more elements than are compared without looking for a cancellation; only a list that a weak reference
        # designates is copied and then compared
        list<auto> operand = ((map $1, xrange(1500)), it);
        auto ow := operand[0];
        try {
            on_exit clear_thread_cancel();
            if (op == "=") {
                w.k = operand;
            } else {
                w += {"k": operand};
            }
            print("no error\n");
        } catch (hash<ExceptionInfo> ex) {
            printf("cancelled comparison %s: %s: %s: %y\n", op, ex.err,
                ex.desc =~ /conversion of a copied value/ ? "comparison" : ex.desc, h);
        }
        # the operand is as before, and the next store works
        printf("  operand: %d %s\n", operand[0].size(), operand[1].className());
        operand[1] = new CountingIterator(2, 7);
        w.k = operand;
        printf("  next store: %d %y, the weak reference: %d\n", h.k[0].size(), h.k[1], ow.size());
    }
}

#! an iterator with one member: += adds the member to a hash, and what the iterator gives to a list of lists
class MemberIterator inherits AbstractIterator {
    public {
        auto m;
        # not members of the object, which += would add as well
        static int i = 0;
        static int nexts = 0;
    }

    constructor(auto m) {
        self.m = m;
        i = nexts = 0;
    }

    bool next() {
        ++nexts;
        return ++i <= 3;
    }

    auto getValue() {
        return i;
    }

    bool valid() {
        return i > 0 && i <= 3;
    }
}

#! the initializer that the conversion of an object's member runs replaces the hash by a list, which takes the object
sub object_operand() {
    hash<auto> h = {};
    h.t = new hash<string, list<hash<Info>>>();
    auto w := h;
    MemberIterator it(plain());
    runs = 0;
    hook = sub () {
        w.t = new list<list<int>>();
    };
    try {
        w.t += it;
        printf("+= of an object, a list meanwhile: %y runs: %d nexts: %d\n", h.t, runs, MemberIterator::nexts);
    } catch (hash<ExceptionInfo> ex) {
        printf("+= of an object, a list meanwhile: %s: %s runs: %d nexts: %d\n", ex.err, ex.desc, runs,
            MemberIterator::nexts);
    }
    remove hook;
}

sub iterators() {
    hash<string, list<int>> h = {};
    auto w := h;
    CountingIterator it(2, 7);
    try {
        w.k = it;
        printf("iterator: %y nexts: %d %y\n", h, it.nexts, it.answers);
    } catch (hash<ExceptionInfo> ex) {
        printf("iterator: %s: %s nexts: %d\n", ex.err, ex.desc, it.nexts);
    }

    hash<string, list<list<int>>> hl = {};
    auto wl := hl;
    CountingIterator it2(1, 8);
    try {
        wl.k = (it2, (1,));
        printf("iterator as an element: %y nexts: %d\n", hl, it2.nexts);
    } catch (hash<ExceptionInfo> ex) {
        printf("iterator as an element: %s: %s nexts: %d\n", ex.err, ex.desc, it2.nexts);
    }

    # the type of the target changes: the iterator is not read again, and what it gave is converted for the new type
    foreach auto l in ((new list<list<float>>(), new list<list<string>>())) {
        hash<auto> hc = {};
        hc.l = new list<list<int>>();
        auto wc := hc;
        ChangingIterator it4(sub () { wc.l = l; });
        try {
            push wc.l, it4;
            printf("iterator and a changed type: %y nexts: %d\n", hc.l, it4.nexts);
        } catch (hash<ExceptionInfo> ex) {
            printf("iterator and a changed type: %s: %s %y nexts: %d\n", ex.err, ex.desc, hc.l, it4.nexts);
        }
    }

    # values that the iterator gives need an initializer
    hash<string, list<hash<Info>>> hi = {};
    auto wi := hi;
    runs = 0;
    hash<auto> e = {"a": 3};
    CountingIterator it3(2, e);
    try {
        wi.k = it3;
        printf("iterator with hashes: %y runs: %d nexts: %d\n", hi, runs, it3.nexts);
    } catch (hash<ExceptionInfo> ex) {
        printf("iterator with hashes: %s: %s nexts: %d\n", ex.err, ex.desc, it3.nexts);
    }
}

int sub use_infos(reference<list<hash<Info>>> r) {
    return r.size();
}

int sub use_extras(reference<list<hash<Extra>>> r) {
    return r.size();
}

int sub use_ints(reference<list<int>> r) {
    return r.size();
}

#! a reference that is bound to a type converts the value of its lvalue and writes it back
sub references() {
    hash<auto> h = {};
    h.k = plain(21);
    auto w := h;
    row("a typed reference", sub () { use_infos(\w.k); }, auto sub () { return h; });
    row("a typed reference again", sub () { use_infos(\w.k); }, auto sub () { return h; });

    # the initializer gives the lvalue another value, once: the reference is bound to that one
    h.k = plain(22);
    runs = 0;
    hook = sub () {
        if (runs == 1) {
            w.k = plain(23) + plain(24);
        }
    };
    try {
        int size = use_infos(\w.k);
        printf("the referenced value changed by the code: %d %y runs: %d\n", size, h, runs);
    } catch (hash<ExceptionInfo> ex) {
        printf("the referenced value changed by the code: %s: %s %y runs: %d\n", ex.err, ex.desc, h, runs);
    }

    # the initializer changes the list itself, through a weak reference to it, once
    h.k = plain(26);
    auto wk := h.k;
    runs = 0;
    hook = sub () {
        if (runs == 1) {
            push wk, plain(27)[0];
        }
    };
    try {
        int size = use_infos(\w.k);
        printf("the referenced value changed in place by the code: %d %y runs: %d\n", size, h.k, runs);
    } catch (hash<ExceptionInfo> ex) {
        printf("the referenced value changed in place by the code: %s: %s %y runs: %d\n", ex.err, ex.desc, h.k, runs);
    }

    # or one of its hashes, through a weak reference that it makes itself
    h.k = plain(28);
    auto wk2 := h.k;
    runs = 0;
    hook = sub () {
        if (runs == 1) {
            auto element := wk2[0];
            element.a = 29;
        }
    };
    try {
        int size = use_infos(\w.k);
        printf("a hash of the referenced value changed by the code: %d %y runs: %d\n", size, h.k, runs);
    } catch (hash<ExceptionInfo> ex) {
        printf("a hash of the referenced value changed by the code: %s: %s %y runs: %d\n", ex.err, ex.desc, h.k, runs);
    }

    # or designates another list with a weak reference in the value
    list<auto> first = ("first",);
    list<auto> second = ("second",);
    hash<auto!> with_list = {"a": 41};
    h.k = (with_list,);
    remove with_list;
    auto wk3 := h.k;
    wk3[0].x := first;
    runs = 0;
    hook = sub () {
        if (runs == 1) {
            wk3[0].x := second;
        }
    };
    try {
        int size = use_extras(\w.k);
        printf("a weak reference in the referenced value changed by the code: %d %y runs: %d\n", size, h.k, runs);
    } catch (hash<ExceptionInfo> ex) {
        printf("a weak reference in the referenced value changed by the code: %s: %s %y runs: %d\n", ex.err, ex.desc,
            h.k, runs);
    }

    # a list with very many paths to one that a weak reference designates is compared once
    list<auto!> ends = (1,);
    hash<auto!> paths = {"a": ends, "b": ends};
    for (int i = 0; i < 40; ++i) {
        paths = {"a": paths, "b": paths};
    }
    remove ends;
    h.k = ({"a": 42, "x": paths},);
    remove paths;
    auto wpaths := h.k[0].x;
    for (int i = 0; i <= 40; ++i) {
        wpaths := wpaths.a;
    }
    runs = 0;
    remove hook;
    try {
        int size = use_extras(\w.k);
        wpaths[0] = 2;
        auto end = h.k[0].x;
        for (int i = 0; i <= 40; ++i) {
            end = end.a;
        }
        printf("a referenced value with many paths: %d %d %y in the target: %y runs: %d\n", size, h.k[0].a, wpaths,
            end, runs);
    } catch (hash<ExceptionInfo> ex) {
        printf("a referenced value with many paths: %s: %s runs: %d\n", ex.err, ex.desc, runs);
    }

    # and each time
    h.k = plain(25);
    runs = 0;
    hook = sub () { w.k = plain(100 + runs); };
    try {
        use_infos(\w.k);
        printf("the referenced value changed each time: %y\n", h);
    } catch (hash<ExceptionInfo> ex) {
        printf("the referenced value changed each time: %s: %s %y runs: %d\n", ex.err, ex.desc, h, runs);
    }
    remove hook;

    CountingIterator it(2, 7);
    h.i = it;
    try {
        printf("a typed reference to an iterator: %d %y nexts: %d\n", use_ints(\w.i), h.i, it.nexts);
    } catch (hash<ExceptionInfo> ex) {
        printf("a typed reference to an iterator: %s: %s nexts: %d\n", ex.err, ex.desc, it.nexts);
    }
}

#! a value with a list that a weak reference designates and that the conversion leaves as it is
hash<auto!> sub with_list() {
    list<auto> x = (7, 8);
    hash<auto!> element = {"a": 1, "x": x};
    list<auto!> l = (element,);
    return {"k": l};
}

#! the list itself is stored, not a copy: the weak reference stays valid, and a change through it reaches the target
sub kept_lists() {
    code print = sub (string name, *list<auto> x, auto target) {
        printf("%s: %y in the target: %y\n", name, x, target);
    };
    {
        hash<auto!> h = with_list();
        auto wx := h.k[0].x;
        hash<string, list<hash<Extra>>> t = {};
        auto w := t;
        w.k = remove h.k;
        wx[0] = 9;
        print("a list kept by an assignment", wx, t.k[0].x);
    }
    {
        hash<auto!> h = with_list();
        auto wx := h.k[0].x;
        hash<string, list<list<hash<Extra>>>> t = {"l": ()};
        auto w := t;
        push w.l, remove h.k;
        wx[0] = 9;
        print("a list kept by push", wx, t.l[0][0].x);
    }
    {
        hash<auto!> h = with_list();
        auto wx := h.k[0].x;
        hash<string, list<list<hash<Extra>>>> t = {"l": ()};
        auto w := t;
        list<auto!> l = (remove h.k,);
        w.l += remove l;
        wx[0] = 9;
        print("a list kept by += of a list", wx, t.l[0][0].x);
    }
    {
        hash<auto!> h = with_list();
        auto wx := h.k[0].x;
        hash<string, list<hash<Extra>>> t = {};
        auto w := t;
        w += remove h;
        wx[0] = 9;
        print("a list kept by += of a hash", wx, t.k[0].x);
    }
    {
        hash<auto!> h = with_list();
        auto w := h;
        auto wx := h.k[0].x;
        use_extras(\w.k);
        wx[0] = 9;
        print("a list kept by a typed reference", wx, h.k[0].x);
    }
    {
        # a weak reference in the value, to a list of the value
        hash<auto!> h = with_list();
        h.k[0].y = 5;
        list<auto!> l = (h.k[0].x,);
        remove h;
        hash<auto!> element = {"a": 2, "x": {"list": l[0]}};
        remove l;
        element.x.weak := element.x.list;
        auto wx := element.x.list;
        hash<string, list<hash<Extra>>> t = {};
        auto w := t;
        list<auto!> source = (remove element,);
        w.k = remove source;
        wx[0] = 9;
        print("a weak reference in the value", wx, t.k[0].x);
    }
    {
        # the initializer changes the list after the value was copied: the value from before is stored
        hash<auto!> h = with_list();
        auto wx := h.k[0].x;
        hash<string, list<hash<Extra>>> t = {};
        auto w := t;
        hook = sub () { wx[1] = 0; };
        w.k = h.k;
        remove hook;
        print("a list changed by the code", wx, t.k[0].x);
    }
}

sub errors() {
    hash<string, list<hash<Failing>>> h = {};
    auto w := h;
    try {
        w.k = plain();
    } catch (hash<ExceptionInfo> ex) {
        printf("failing initializer: %s: %s: %y\n", ex.err, ex.desc, h);
    }
    hash<string, list<hash<Info>>> hi = {};
    auto wi := hi;
    runs = 0;
    foreach auto v in (((plain()[0], {"a": "text"}), ({"a": "text"}, plain()[0]), (plain()[0], 5),
        (plain()[0], {"x": 1}))) {
        try {
            wi.k = v;
            printf("no error: %y\n", hi);
        } catch (hash<ExceptionInfo> ex) {
            printf("type error: %s: %s: %y runs: %d\n", ex.err, ex.desc, hi, runs);
        }
        try {
            hash<string, list<hash<Info>>> direct = {};
            direct.k = v;
        } catch (hash<ExceptionInfo> ex) {
            printf("  a store without a weak reference: %s: %s\n", ex.err, ex.desc);
        }
    }
    # a member that is refused before any code runs is left out, and the other members are stored
    hash<string, list<hash<Info>>> t0 = {};
    auto wt0 := t0;
    runs = 0;
    try {
        wt0 += {"k": plain(1), "l": 5, "m": plain(2)};
        printf("no error: %y\n", t0);
    } catch (hash<ExceptionInfo> ex) {
        printf("+= with a member refused at once: %s: %s: %y runs: %d\n", ex.err, ex.desc, t0, runs);
    }
    # the values of a hash that += adds are converted before any is stored if this runs code, so a member that is
    # refused then leaves the hash as it was
    hash<string, list<hash<Info>>> t = {};
    auto wt := t;
    runs = 0;
    try {
        wt += {"k": plain(), "l": (plain()[0], {"a": "text"}), "m": plain()};
        printf("no error: %y\n", t);
    } catch (hash<ExceptionInfo> ex) {
        printf("+= with a refused member: %s: %s: %y runs: %d\n", ex.err, ex.desc, t, runs);
    }
}

stores();
target_in_code();
changed_type();
with_reference();
designated_operand();
operand_changed_by_other_thread();
cancelled_comparison();
iterators();
object_operand();
references();
kept_lists();
errors();
