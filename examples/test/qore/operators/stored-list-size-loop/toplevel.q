# loops in top-level code and in functions over a top-level list of ints (which has global scope) up to its size, with
# an object released in the loop or in an outer loop whose destructor changes the list (shift, pop, a new value), or
# with no release; the same loop over a list of the function's own is the control of the compiled form
# the first argument: "changed" for the rows with the release, else the rows without it

list<int> l;
# the change of the destructor: 0 none, 1 shift, 2 pop, 3 a new value
int change = 0;

class ListChanger {
    destructor() {
        switch (change) {
            case 1: shift l; break;
            case 2: pop l; break;
            case 3: l = (7,); break;
        }
    }
}

int sub size_in_function(list<int> fl) {
    int r = 0;
    for (int i = 0; i < fl.size(); ++i) {
        r += fl[i];
    }
    return r;
}

# the loop in a function over the top-level list, with the release in the loop
string sub in_function_loop(int c, bool release) {
    l = (1, 2, 3, 4, 5, 6);
    change = c;
    auto o = new ListChanger();
    int r = 0;
    int n = 0;
    for (int i = 0; i < l.size(); ++i) {
        r += l[i];
        ++n;
        if (i == 1 && release) {
            o = NOTHING;
        }
    }
    change = 0;
    return sprintf("%d reads=%d", r, n);
}

# the loop in a function over the top-level list, with the release in an outer loop after the inner loop
string sub outer_function_loop(int c, bool release) {
    l = (1, 2, 3, 4, 5, 6);
    change = c;
    auto o = new ListChanger();
    int r = 0;
    int n = 0;
    for (int j = 0; j < 2; ++j) {
        for (int i = 0; i < l.size(); ++i) {
            r += l[i];
            ++n;
        }
        if (j == 0 && release) {
            o = NOTHING;
        }
    }
    change = 0;
    return sprintf("%d reads=%d", r, n);
}

bool release = ARGV[0] == "changed";
string out;
for (int pass = 0; pass < 4; ++pass) {
    out = "";
    for (int c = 1; c <= 3; ++c) {
        # the release in the loop itself
        {
            l = (1, 2, 3, 4, 5, 6);
            change = c;
            auto o = new ListChanger();
            int r = 0;
            int n = 0;
            try {
                for (int i = 0; i < l.size(); ++i) {
                    r += l[i];
                    ++n;
                    if (i == 1 && release) {
                        o = NOTHING;
                    }
                }
                out += sprintf("in_loop_%d.%s=%d reads=%d\n", c, release ? "changed" : "unchanged", r, n);
            } catch (hash<ExceptionInfo> ex) {
                out += sprintf("in_loop_%d.%s=%s\n", c, release ? "changed" : "unchanged", ex.err);
            }
            change = 0;
        }
        # the release in an outer loop, after the inner loop
        {
            l = (1, 2, 3, 4, 5, 6);
            change = c;
            auto o = new ListChanger();
            int r = 0;
            int n = 0;
            try {
                for (int j = 0; j < 2; ++j) {
                    for (int i = 0; i < l.size(); ++i) {
                        r += l[i];
                        ++n;
                    }
                    if (j == 0 && release) {
                        o = NOTHING;
                    }
                }
                out += sprintf("outer_loop_%d.%s=%d reads=%d\n", c, release ? "changed" : "unchanged", r, n);
            } catch (hash<ExceptionInfo> ex) {
                out += sprintf("outer_loop_%d.%s=%s\n", c, release ? "changed" : "unchanged", ex.err);
            }
            change = 0;
        }
    }
    for (int c = 1; c <= 3; ++c) {
        foreach string f in (("in_function_loop", "outer_function_loop")) {
            string r;
            try {
                r = call_function(f, c, release);
            } catch (hash<ExceptionInfo> ex) {
                r = ex.err;
            }
            out += sprintf("%s_%d.%s=%s\n", f, c, release ? "changed" : "unchanged", r);
        }
    }
    out += sprintf("in_function=%d\n", size_in_function((1, 2, 3, 4, 5, 6)));
}
print(out);
