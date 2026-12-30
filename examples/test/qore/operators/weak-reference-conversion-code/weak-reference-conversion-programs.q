%modern
%allow-weak-references

# the conversion of a value that is stored through a weak reference runs a member initializer of another Program with no
# lock held, whichever of the two Programs makes the store (qore#9670)

#! a list that a weak reference designates and that no store of this program changes
our list<auto> other = (1, 2, 3);
our auto other_ref := other;

#! what the initializers gave
our list<string> answers;

#! reads the list in another thread and waits for it
/** The time is only there to end the program if the thread cannot read the list
*/
string sub read_in_other_thread(string name) {
    Queue q();
    background sub () {
        int sum;
        foreach int i in (other_ref) {
            sum += i;
        }
        q.push(sum + other_ref.size());
    }();
    try {
        return name + ": read " + q.get(20s);
    } catch (hash<ExceptionInfo> ex) {
        return name + ": no answer: " + ex.err;
    }
}

int sub init(string name) {
    push answers, read_in_other_thread(name);
    return answers.size();
}

hashdecl ParentInfo {
    int a;
    int n = init("parent");
}

const ChildCode = "
%modern
%allow-weak-references

hashdecl ChildInfo {
    int a;
    int n = init('child');
}

our hash<string, list<hash<ParentInfo>>> target = {};
our auto target_ref := target;

sub store(auto value) {
    target_ref.k = value;
}

auto sub get() {
    return target;
}

hash<string, list<hash<ChildInfo>>> sub make() {
    hash<string, list<hash<ChildInfo>>> rv = {};
    return rv;
}
";

Program p(PO_NEW_STYLE);
p.importFunction("init");
p.importHashDecl("ParentInfo");
p.parse(ChildCode, "child");
p.run();

list<auto> v = map ("a": $1), (1, 2);

# the store is made by the child, the initializer is the parent's
p.callFunction("store", v);
printf("store of the child: %y %y\n", p.callFunction("get"), answers);

# the store is made by the parent, the initializer is the child's
answers = ();
auto h = p.callFunction("make");
auto w := h;
w.k = v;
printf("store of the parent: %y %y\n", h, answers);

# the child has ended: its declaration is kept by the value
delete p;
answers = ();
try {
    w.l = v;
    printf("after the end of the child: %y\n", h.l);
} catch (hash<ExceptionInfo> ex) {
    printf("after the end of the child: %s\n", ex.err);
}
