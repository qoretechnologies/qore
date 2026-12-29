%modern
%allow-weak-references

# a constant default value of a hashdecl member is converted for the type of the member when a hash is made: the member
# initializers that this runs hold no lock when the hash is made for a store through a weak reference (qore#9670)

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

#! the default value of "infos" is a constant, which is converted for the type of the member
hashdecl WithDefault {
    int a;
    list<hash<Info>> infos = ({"a": 20},);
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

sub constant_default() {
    hash<string, list<hash<WithDefault>>> h = {};
    auto w := h;
    row("a constant default value", sub () { w.k = plain(26); }, auto sub () { return h; });
    row("a constant default value, +=", sub () { w.k += plain(27); }, auto sub () { return h; });
}

constant_default();
