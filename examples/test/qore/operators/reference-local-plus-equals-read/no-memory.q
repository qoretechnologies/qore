# memory that cannot be allocated for the value that a += gives to an untyped local raises MEMORY-ALLOCATION-ERROR in
# the statement, where a try block catches it, and the local keeps its value (qore#9670), also a list or string
# that another variable holds, too, which the operation has to copy; for a debug library
%modern
%allow-weak-references

const Elements = 20000;
#! only the storage of a list with that many elements fails
const Bytes = 100000;

sub arm(int n) {
    # debug-builtin-guard: the test skips without library debugging
    call_function("dbg_fail_allocation", n, Bytes);
}

list<int> sub make() {
    return map $1, xrange(0, Elements);
}

string sub any_used(int n) {
    list<int> l = make();
    any x;
    arm(n);
    try {
        auto y = (x += l);
        arm(0);
        return sprintf("%d %d", y.size(), x.size());
    } catch (hash<ExceptionInfo> ex) {
        arm(0);
        return sprintf("%s %y", ex.err, x);
    }
}

string sub any_unused(int n) {
    list<int> l = make();
    any x;
    arm(n);
    try {
        x += l;
        arm(0);
        return x.size().toString();
    } catch (hash<ExceptionInfo> ex) {
        arm(0);
        return sprintf("%s %y", ex.err, x);
    }
}

string sub nn_used(int n) {
    list<int> l = make();
    auto! x;
    arm(n);
    try {
        auto y = (x += l);
        arm(0);
        return sprintf("%d %d", y.size(), x.size());
    } catch (hash<ExceptionInfo> ex) {
        arm(0);
        return sprintf("%s %y", ex.err, x);
    }
}

string sub weak_used(int n) {
    list<int> l = make();
    auto w := l;
    auto x;
    arm(n);
    try {
        auto y = (x += l);
        arm(0);
        return sprintf("%d %d %d", y.size(), x.size(), w.size());
    } catch (hash<ExceptionInfo> ex) {
        arm(0);
        return sprintf("%s %y %d", ex.err, x, w.size());
    }
}

string sub weak_outside_intern(int n) {
    list<int> l = make();
    auto w := l;
    auto x;
    arm(n);
    auto y = (x += l);
    arm(0);
    return sprintf("%d %d %d", y.size(), x.size(), w.size());
}

string sub weak_outside(int n) {
    try {
        return weak_outside_intern(n);
    } catch (hash<ExceptionInfo> ex) {
        arm(0);
        return ex.err;
    }
}

# a container or string that another variable holds, too, is copied by the operation
string sub shared_any(int n) {
    any x = make();
    any other = x;
    list<int> l = make();
    arm(n);
    try {
        auto y = (x += l);
        arm(0);
        return sprintf("%d %d %d", y.size(), x.size(), other.size());
    } catch (hash<ExceptionInfo> ex) {
        arm(0);
        return sprintf("%s %d %d", ex.err, x.size(), other.size());
    }
}

string sub shared_auto(int n) {
    auto x = make();
    auto other = x;
    list<int> l = make();
    arm(n);
    try {
        auto y = (x += l);
        arm(0);
        return sprintf("%d %d %d", y.size(), x.size(), other.size());
    } catch (hash<ExceptionInfo> ex) {
        arm(0);
        return sprintf("%s %d %d", ex.err, x.size(), other.size());
    }
}

string sub shared_unused(int n) {
    any x = make();
    any other = x;
    list<int> l = make();
    arm(n);
    try {
        x += l;
        arm(0);
        return sprintf("%d %d", x.size(), other.size());
    } catch (hash<ExceptionInfo> ex) {
        arm(0);
        return sprintf("%s %d %d", ex.err, x.size(), other.size());
    }
}

string sub shared_string(int n) {
    auto x = strmul("a", 200000);
    auto other = x;
    string l = strmul("b", 200000);
    arm(n);
    try {
        auto y = (x += l);
        arm(0);
        return sprintf("%d %d %d", y.size(), x.size(), other.size());
    } catch (hash<ExceptionInfo> ex) {
        arm(0);
        return sprintf("%s %d %d", ex.err, x.size(), other.size());
    }
}

# each allocation of such a storage fails in turn, until none fails; their number depends on the execution mode
sub check(string name, code test) {
    int failures;
    while (failures < 10) {
        string rv = test(failures + 1);
        if (rv !~ /^MEMORY-ALLOCATION-ERROR/) {
            printf("%s: %s: %s\n", name, failures ? "failed first" : "no failure", rv);
            return;
        }
        if (!failures++) {
            printf("%s: %s\n", name, rv);
        }
    }
    printf("%s: too many failures\n", name);
}

for (int i = 0; i < 2; ++i) {
    check("any", \any_used());
    check("any, value not used", \any_unused());
    check("auto!", \nn_used());
    check("weak", \weak_used());
    check("weak, outside", \weak_outside());
    check("shared", \shared_any());
    check("shared auto", \shared_auto());
    check("shared, value not used", \shared_unused());
    check("shared string", \shared_string());
}
