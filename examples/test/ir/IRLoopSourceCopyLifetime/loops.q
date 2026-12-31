#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The fixture of IRLoopSourceCopyLifetime.qtest: counted loops over lists that a weak reference designated before,
# whose entries native code reads through a copy (qore_rt_list_loop_source()); the copy is held from the read of the
# size until the loop has ended: for and while loops over a parameter and over a local assigned a list, nested, left
# with break, return and an exception, run again in each round of an outer loop, over a list of floats; and two loops
# over a list that holds an object, which is destroyed when the list goes out of scope, as in the AST interpreter.  Each
# round of run() gives the same text, so that the rounds run in tiered mode on every tier give it too.  Only "break" and
# the division leave a loop that reads without checks; with return and throw in the body the reads keep their checks.

%modern
%allow-weak-references

const Size = 5000;
const Rounds = 12;

our list<string> Log = ();

int sub sum_for(list<int> l) {
    int t = 0;
    for (int i = 0; i < l.size(); ++i) {
        t += l[i];
    }
    return t;
}

int sub sum_while(list<int> l) {
    int t = 0;
    int i = 0;
    while (i < l.size()) {
        t += l[i];
        ++i;
    }
    return t;
}

int sub sum_local(list<int> src) {
    list<int> l = src;
    int t = 0;
    for (int i = 0; i < l.size(); ++i) {
        t += l[i];
    }
    return t;
}

int sub sum_nested(list<int> l) {
    int t = 0;
    for (int j = 0; j < 3; ++j) {
        for (int i = 0; i < l.size(); ++i) {
            t += l[i];
        }
    }
    return t;
}

int sub sum_break(list<int> l, int stop) {
    int t = 0;
    for (int i = 0; i < l.size(); ++i) {
        if (i == stop) {
            break;
        }
        t += l[i];
    }
    return t;
}

int sub sum_return(list<int> l, int stop) {
    int t = 0;
    for (int i = 0; i < l.size(); ++i) {
        if (i == stop) {
            return t;
        }
        t += l[i];
    }
    return -1;
}

int sub sum_throw(list<int> l, int stop) {
    int t = 0;
    for (int i = 0; i < l.size(); ++i) {
        if (i == stop) {
            throw "STOP", sprintf("%d", t);
        }
        t += l[i];
    }
    return -1;
}

int sub sum_div(list<int> l, int stop) {
    int t = 0;
    for (int i = 0; i < l.size(); ++i) {
        t += l[i] / (stop - i);
    }
    return t;
}

# the loop of sum_while() runs again in each round of the loop here
int sub sum_calls(list<int> l) {
    int t = 0;
    for (int j = 0; j < 3; ++j) {
        t += sum_while(l);
    }
    return t;
}

float sub sum_float(list<float> l) {
    float t = 0.0;
    for (int i = 0; i < l.size(); ++i) {
        t += l[i];
    }
    return t;
}

class D {
    public {
        string n;
    }

    constructor(string n) {
        self.n = n;
    }

    destructor() {
        push Log, "destroyed " + n;
    }
}

sub touch(reference<list<auto>> r) {
}

# a list that a weak reference designated: the loop reads it with checks, as its variable is a weak source
sub objects_weak() {
    {
        list<auto> ol = (new D("weak"),);
        {
            auto wo := ol;
        }
        int t = 0;
        for (int i = 0; i < ol.size(); ++i) {
            t += ol[i].n.size();
        }
        push Log, sprintf("objects %d", t);
    }
    push Log, "after weak block";
}

# a local of a block, also passed by reference before the loop, whose loop only counts to its size: the object is
# destroyed when the block ends; the size of a list that can hold an object is not read before the loop, so the row
# only checks the lifetime
sub objects_block() {
    {
        list<auto> ol = (new D("block"),);
        touch(\ol);
        int n = 0;
        while (n < ol.size()) {
            ++n;
        }
        push Log, sprintf("count %d", n);
    }
    push Log, "after block";
}

string sub run(list<int> a, list<float> fa) {
    Log = ();
    push Log, sprintf("for %d", sum_for(a));
    push Log, sprintf("while %d", sum_while(a));
    push Log, sprintf("local %d", sum_local(a));
    push Log, sprintf("nested %d", sum_nested(a));
    push Log, sprintf("break %d", sum_break(a, 100));
    push Log, sprintf("return %d", sum_return(a, 100));
    try {
        sum_throw(a, 100);
    } catch (hash<ExceptionInfo> ex) {
        push Log, sprintf("throw %s %s", ex.err, ex.desc);
    }
    try {
        sum_div(a, 100);
    } catch (hash<ExceptionInfo> ex) {
        push Log, sprintf("div %s", ex.err);
    }
    push Log, sprintf("calls %d", sum_calls(a));
    push Log, sprintf("float %.1f", sum_float(fa));
    objects_weak();
    objects_block();
    return Log.join("\n") + "\n";
}

list<int> a = ();
list<float> fa = ();
for (int i = 0; i < Size; ++i) {
    push a, i;
    push fa, i * 0.5;
}
# weak references designate the lists and end: the arguments then share the lists, which the loops read from copies
# in native code
{
    auto w := a;
    auto wf := fa;
}
string first = run(a, fa);
for (int r = 1; r < Rounds; ++r) {
    string text = run(a, fa);
    if (text != first) {
        printf("round %d:\n%s", r, text);
    }
}
print(first);
