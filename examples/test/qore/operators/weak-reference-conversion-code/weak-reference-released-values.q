%modern
%allow-weak-references

# what a store through a weak reference to a list or a hash replaces or refuses is released with no lock held: the
# destructor of an object can wait for another thread that reads a list that a weak reference designates (qore#9670)

#! a list that a weak reference designates and that no store of this program changes
our list<auto> other = (1, 2, 3);
our auto other_ref := other;

#! what the destructors gave
our list<string> answers;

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

class Waiting {
    public {
        string name;
        *Waiting self_ref;
    }

    constructor(string name, bool cycle = False) {
        self.name = name;
        if (cycle) {
            self_ref = self;
        }
    }

    destructor() {
        string answer = read_in_other_thread();
        if (name =~ /^throw/) {
            push answers, name + ": " + answer;
            throw "DESTRUCTOR-ERROR", name;
        }
        push answers, name + ": " + answer;
    }
}

sub row(string name, code store) {
    answers = ();
    try {
        store();
        printf("%s: %y\n", name, answers);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s: %s: %y\n", name, ex.err, ex.desc, answers);
    }
}

#! an operand of another type that holds the last reference to an object
list<auto> sub operand(string name) {
    list<auto> l = (new Waiting(name),);
    return l;
}

#! a closure that holds the last reference to an object in a variable that it captures
code sub holder(string name) {
    Waiting o(name);
    return string sub () { return o.name; };
}

sub replaced() {
    hash<auto> h = {};
    auto w := h;
    w.o = new Waiting("value");
    row("value replaced", sub () { w.o = 1; });
    w.o = operand("element");
    row("list replaced", sub () { w.o = 1; });
    w.o = new Waiting("throws");
    row("exception of a destructor", sub () { w.o = 1; });
    w.o = new Waiting("cycle", True);
    row("object with a cycle", sub () { w.o = 1; });
    w.o = new Waiting("removed");
    row("remove", sub () { remove w.o; });
    w.o = new Waiting("deleted");
    row("delete", sub () { delete w.o; });
    list<auto> l = ();
    auto wl := l;
    wl += operand("popped");
    row("pop", sub () { pop wl; });
    wl += operand("spliced");
    row("splice", sub () { splice wl, 0, 1; });
    wl += operand("extracted");
    row("extract", sub () { extract wl, 0, 1; });
    w.o = holder("captured");
    row("closure replaced", sub () { w.o = 1; });
    printf("%y %y\n", h, l);
}

sub refused() {
    hash<string, list<int>> h = {"k": (1,)};
    auto w := h;
    row("assignment refused", sub () { w.k = operand("assigned"); });
    list<list<int>> l = ((1,),);
    auto wl := l;
    row("push refused", sub () { push wl, operand("pushed"); });
    row("unshift refused", sub () { unshift wl, operand("unshifted"); });
    row("splice refused", sub () { splice wl, 0, 0, operand("spliced in"); });
    row("extract refused", sub () { extract wl, 0, 0, operand("extracted in"); });
    row("+= refused", sub () { wl += operand("added"); });
    row("+= of a hash refused", sub () { w += {"x": operand("merged")}; });
    row("+= of an object to a number", sub () { w.k[0] += new Waiting("operand"); });
    printf("%y %y\n", h, l);
}

#! an object that is used as the key of a hash, which is the empty string
auto sub key(string name) {
    return new Waiting(name);
}

#! the values of the keys and of the indexes of the path of a store
sub path_values() {
    hash<auto> h = {};
    auto w := h;
    row("key of an assignment", sub () { w{key("assigned key")} = 1; });
    row("key of +=", sub () { w{key("added key")} += 1; });
    row("key in the path", sub () { w{key("first key")}{key("second key")} = 1; });
    printf("%y\n", h);
}

# an object that a value released here is not the last reference to
sub shared_object() {
    list<auto> l = ();
    auto wl := l;
    Waiting o("shared", True);
    wl += (o, o);
    row("a reference that is not the last", sub () { wl = (); pop wl; });
    row("the object", sub () { delete o; });
}

replaced();
refused();
path_values();
shared_object();
