#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# an object is given to a parameter through a weakly assigned local, whose object has one other holder: a global
# variable; weak-object-arguments.qtest runs it in every execution mode, where its output must be that of the AST
# interpreter; the destructor prints its line where the object is destroyed; the argument is the number of rounds

%modern
%allow-weak-references
%allow-opaque-references
%disable-all-warnings

class Item {
    public {
        int n;
    }

    constructor(int n) {
        self.n = n;
    }

    destructor() {
        printf("destroyed %d\n", n);
    }

    int get() {
        return n;
    }
}

#! the only strong holder of the object while a row runs
our *Item held;

sub drop() {
    remove held;
    print("dropped\n");
}

#! the parameter is only read
auto sub f_read(auto o) {
    int n = o.n;
    printf("read %d\n", n);
    return n;
}

#! the last holder goes away, then the parameter is read
auto sub f_read_drop(auto o) {
    drop();
    int n = o.n;
    printf("read %d\n", n);
    return n;
}

#! the last holder goes away, then the parameter is returned
auto sub f_give_back(auto o) {
    drop();
    return o;
}

#! the parameter is written
auto sub f_write(auto o) {
    printf("read %d\n", o.n);
    o = 7;
    printf("written %d\n", o);
    return o;
}

#! the last holder goes away, then the parameter is written
auto sub f_write_drop(auto o) {
    drop();
    printf("read %d\n", o.n);
    o = 7;
    printf("written %d\n", o);
    return o;
}

#! the parameter is captured
auto sub f_capture(auto o) {
    code c = int sub () { return o.n; };
    drop();
    return c();
}

#! a method of the parameter is called
auto sub f_call(auto o) {
    drop();
    return o.get();
}

#! the last holder goes away, then an exception is raised
auto sub f_raise(auto o) {
    drop();
    if (o.n > 0) {
        throw "ROW", sprintf("raised %d", o.n);
    }
    return 0;
}

#! the parameter is only read
auto sub f_read_s(auto o, string s) {
    int n = o.n;
    printf("read %d\n", n);
    return n;
}

#! the last holder goes away, then the parameter is read
auto sub f_read_drop_s(auto o, string s) {
    drop();
    int n = o.n;
    printf("read %d\n", n);
    return n;
}

#! the last holder goes away, then the parameter is returned
auto sub f_give_back_s(auto o, string s) {
    drop();
    return o;
}

#! the parameter is written
auto sub f_write_s(auto o, string s) {
    printf("read %d\n", o.n);
    o = 7;
    printf("written %d\n", o);
    return o;
}

#! the last holder goes away, then the parameter is written
auto sub f_write_drop_s(auto o, string s) {
    drop();
    printf("read %d\n", o.n);
    o = 7;
    printf("written %d\n", o);
    return o;
}

#! the parameter is captured
auto sub f_capture_s(auto o, string s) {
    code c = int sub () { return o.n; };
    drop();
    return c();
}

#! a method of the parameter is called
auto sub f_call_s(auto o, string s) {
    drop();
    return o.get();
}

#! the last holder goes away, then an exception is raised
auto sub f_raise_s(auto o, string s) {
    drop();
    if (o.n > 0) {
        throw "ROW", sprintf("raised %d", o.n);
    }
    return 0;
}

#! two parameters get the same object
auto sub f_two(auto a, auto b) {
    drop();
    a = a.n + 1;
    return a + b.n;
}

#! a parameter is given to another function
auto sub f_nested(auto o) {
    return f_read_drop(o);
}

#! a list parameter is written
int sub f_list(list<int> l) {
    l += 3;
    return l.size();
}

class Calls {
    auto m_read(auto o, string s) {
        int n = o.n;
        printf("read %d\n", n);
        return n;
    }

    static auto s_read(auto o, string s) {
        int n = o.n;
        printf("read %d\n", n);
        return n;
    }

    auto m_read_drop(auto o, string s) {
        drop();
        int n = o.n;
        printf("read %d\n", n);
        return n;
    }

    static auto s_read_drop(auto o, string s) {
        drop();
        int n = o.n;
        printf("read %d\n", n);
        return n;
    }

    auto m_give_back(auto o, string s) {
        drop();
        return o;
    }

    static auto s_give_back(auto o, string s) {
        drop();
        return o;
    }

    auto m_write(auto o, string s) {
        printf("read %d\n", o.n);
        o = 7;
        printf("written %d\n", o);
        return o;
    }

    static auto s_write(auto o, string s) {
        printf("read %d\n", o.n);
        o = 7;
        printf("written %d\n", o);
        return o;
    }

    auto m_write_drop(auto o, string s) {
        drop();
        printf("read %d\n", o.n);
        o = 7;
        printf("written %d\n", o);
        return o;
    }

    static auto s_write_drop(auto o, string s) {
        drop();
        printf("read %d\n", o.n);
        o = 7;
        printf("written %d\n", o);
        return o;
    }

    auto m_capture(auto o, string s) {
        code c = int sub () { return o.n; };
        drop();
        return c();
    }

    static auto s_capture(auto o, string s) {
        code c = int sub () { return o.n; };
        drop();
        return c();
    }

    auto m_call(auto o, string s) {
        drop();
        return o.get();
    }

    static auto s_call(auto o, string s) {
        drop();
        return o.get();
    }

    auto m_raise(auto o, string s) {
        drop();
        if (o.n > 0) {
            throw "ROW", sprintf("raised %d", o.n);
        }
        return 0;
    }

    static auto s_raise(auto o, string s) {
        drop();
        if (o.n > 0) {
            throw "ROW", sprintf("raised %d", o.n);
        }
        return 0;
    }

}

#! the end of a row: the object must live as long as the global variable holds it, and no longer
sub finish(string row, auto rv) {
    printf("%s back %s\n", row, rv.typeCode() == NT_OBJECT ? "object " + rv.n : sprintf("%y", rv));
    remove rv;
    print(held ? "held\n" : "not held\n");
    remove held;
    print("released\n");
}

sub row_function_read(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f_read(w);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("function_read", rv);
}

sub row_function_read_s(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f_read_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("function_read_s", rv);
}

sub row_method_read(int id) {
    *string s = "s";
    Calls c();
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = c.m_read(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("method_read", rv);
}

sub row_static_read(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = Calls::s_read(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("static_read", rv);
}

sub row_closure_read(int id) {
    *string s = "s";
    code f = auto sub (auto o, string s) {
        int n = o.n;
        printf("read %d\n", n);
        return n;
    };
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("closure_read", rv);
}

sub row_function_read_drop(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f_read_drop(w);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("function_read_drop", rv);
}

sub row_function_read_drop_s(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f_read_drop_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("function_read_drop_s", rv);
}

sub row_method_read_drop(int id) {
    *string s = "s";
    Calls c();
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = c.m_read_drop(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("method_read_drop", rv);
}

sub row_static_read_drop(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = Calls::s_read_drop(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("static_read_drop", rv);
}

sub row_closure_read_drop(int id) {
    *string s = "s";
    code f = auto sub (auto o, string s) {
        drop();
        int n = o.n;
        printf("read %d\n", n);
        return n;
    };
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("closure_read_drop", rv);
}

sub row_function_give_back(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f_give_back(w);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("function_give_back", rv);
}

sub row_function_give_back_s(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f_give_back_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("function_give_back_s", rv);
}

sub row_method_give_back(int id) {
    *string s = "s";
    Calls c();
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = c.m_give_back(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("method_give_back", rv);
}

sub row_static_give_back(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = Calls::s_give_back(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("static_give_back", rv);
}

sub row_closure_give_back(int id) {
    *string s = "s";
    code f = auto sub (auto o, string s) {
        drop();
        return o;
    };
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("closure_give_back", rv);
}

sub row_function_write(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f_write(w);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("function_write", rv);
}

sub row_function_write_s(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f_write_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("function_write_s", rv);
}

sub row_method_write(int id) {
    *string s = "s";
    Calls c();
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = c.m_write(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("method_write", rv);
}

sub row_static_write(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = Calls::s_write(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("static_write", rv);
}

sub row_closure_write(int id) {
    *string s = "s";
    code f = auto sub (auto o, string s) {
        printf("read %d\n", o.n);
        o = 7;
        printf("written %d\n", o);
        return o;
    };
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("closure_write", rv);
}

sub row_function_write_drop(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f_write_drop(w);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("function_write_drop", rv);
}

sub row_function_write_drop_s(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f_write_drop_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("function_write_drop_s", rv);
}

sub row_method_write_drop(int id) {
    *string s = "s";
    Calls c();
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = c.m_write_drop(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("method_write_drop", rv);
}

sub row_static_write_drop(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = Calls::s_write_drop(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("static_write_drop", rv);
}

sub row_closure_write_drop(int id) {
    *string s = "s";
    code f = auto sub (auto o, string s) {
        drop();
        printf("read %d\n", o.n);
        o = 7;
        printf("written %d\n", o);
        return o;
    };
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("closure_write_drop", rv);
}

sub row_function_capture(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f_capture(w);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("function_capture", rv);
}

sub row_function_capture_s(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f_capture_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("function_capture_s", rv);
}

sub row_method_capture(int id) {
    *string s = "s";
    Calls c();
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = c.m_capture(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("method_capture", rv);
}

sub row_static_capture(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = Calls::s_capture(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("static_capture", rv);
}

sub row_closure_capture(int id) {
    *string s = "s";
    code f = auto sub (auto o, string s) {
        code c = int sub () { return o.n; };
        drop();
        return c();
    };
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("closure_capture", rv);
}

sub row_function_call(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f_call(w);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("function_call", rv);
}

sub row_function_call_s(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f_call_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("function_call_s", rv);
}

sub row_method_call(int id) {
    *string s = "s";
    Calls c();
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = c.m_call(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("method_call", rv);
}

sub row_static_call(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = Calls::s_call(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("static_call", rv);
}

sub row_closure_call(int id) {
    *string s = "s";
    code f = auto sub (auto o, string s) {
        drop();
        return o.get();
    };
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("closure_call", rv);
}

sub row_function_raise(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f_raise(w);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("function_raise", rv);
}

sub row_function_raise_s(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f_raise_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("function_raise_s", rv);
}

sub row_method_raise(int id) {
    *string s = "s";
    Calls c();
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = c.m_raise(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("method_raise", rv);
}

sub row_static_raise(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = Calls::s_raise(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("static_raise", rv);
}

sub row_closure_raise(int id) {
    *string s = "s";
    code f = auto sub (auto o, string s) {
        drop();
        if (o.n > 0) {
            throw "ROW", sprintf("raised %d", o.n);
        }
        return 0;
    };
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("closure_raise", rv);
}

sub row_two(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f_two(w, w);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("two", rv);
}

sub row_nested(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    auto rv;
    try {
        rv = f_nested(w);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("nested", rv);
}

sub row_loop_read(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    for (int i = 0; i < 2; ++i) {
        try {
            printf("loop_read %y\n", f_read_s(w, s));
        } catch (hash<ExceptionInfo> ex) {
            printf("loop_read %s: %s\n", ex.err, ex.desc);
        }
    }
    finish("loop_read", 0);
}

sub row_loop_write(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    for (int i = 0; i < 2; ++i) {
        try {
            printf("loop_write %y\n", f_write_s(w, s));
        } catch (hash<ExceptionInfo> ex) {
            printf("loop_write %s: %s\n", ex.err, ex.desc);
        }
    }
    finish("loop_write", 0);
}

sub row_loop_capture(int id) {
    *string s = "s";
    held = new Item(id);
    auto w := held;
    for (int i = 0; i < 2; ++i) {
        try {
            printf("loop_capture %y\n", f_capture_s(w, s));
        } catch (hash<ExceptionInfo> ex) {
            printf("loop_capture %s: %s\n", ex.err, ex.desc);
        }
    }
    finish("loop_capture", 0);
}

sub row_opaque_read_drop(int id) {
    *string s = "s";
    held = new Item(id);
    auto w;
    w @= held;
    auto rv;
    try {
        rv = f_read_drop_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("opaque_read_drop", rv);
}

sub row_captured_read_drop(int id) {
    *string s = "s";
    held = new Item(id);
    auto w;
    w := held;
    code seen = string sub () {
        try {
            return string(w.get());
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
    };
    auto rv;
    try {
        rv = f_read_drop_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    printf("captured %s\n", seen());
    finish("captured_read_drop", rv);
}

sub row_later_read_drop(int id) {
    *string s = "s";
    held = new Item(id);
    auto w;
    w = held;
    auto rv;
    try {
        rv = f_read_drop_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    if (held) {
        w := held;
    } else {
        w = 0;
    }
    finish("later_read_drop", rv);
}

sub row_branch_read_drop(int id) {
    *string s = "s";
    held = new Item(id);
    auto w;
    if (id % 2) {
        w := held;
    } else {
        w = held;
    }
    auto rv;
    try {
        rv = f_read_drop_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    w = 0;
    finish("branch_read_drop", rv);
}

sub row_opaque_write_drop(int id) {
    *string s = "s";
    held = new Item(id);
    auto w;
    w @= held;
    auto rv;
    try {
        rv = f_write_drop_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("opaque_write_drop", rv);
}

sub row_captured_write_drop(int id) {
    *string s = "s";
    held = new Item(id);
    auto w;
    w := held;
    code seen = string sub () {
        try {
            return string(w.get());
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
    };
    auto rv;
    try {
        rv = f_write_drop_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    printf("captured %s\n", seen());
    finish("captured_write_drop", rv);
}

sub row_later_write_drop(int id) {
    *string s = "s";
    held = new Item(id);
    auto w;
    w = held;
    auto rv;
    try {
        rv = f_write_drop_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    if (held) {
        w := held;
    } else {
        w = 0;
    }
    finish("later_write_drop", rv);
}

sub row_branch_write_drop(int id) {
    *string s = "s";
    held = new Item(id);
    auto w;
    if (id % 2) {
        w := held;
    } else {
        w = held;
    }
    auto rv;
    try {
        rv = f_write_drop_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    w = 0;
    finish("branch_write_drop", rv);
}

sub row_opaque_capture(int id) {
    *string s = "s";
    held = new Item(id);
    auto w;
    w @= held;
    auto rv;
    try {
        rv = f_capture_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("opaque_capture", rv);
}

sub row_captured_capture(int id) {
    *string s = "s";
    held = new Item(id);
    auto w;
    w := held;
    code seen = string sub () {
        try {
            return string(w.get());
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
    };
    auto rv;
    try {
        rv = f_capture_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    printf("captured %s\n", seen());
    finish("captured_capture", rv);
}

sub row_later_capture(int id) {
    *string s = "s";
    held = new Item(id);
    auto w;
    w = held;
    auto rv;
    try {
        rv = f_capture_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    if (held) {
        w := held;
    } else {
        w = 0;
    }
    finish("later_capture", rv);
}

sub row_branch_capture(int id) {
    *string s = "s";
    held = new Item(id);
    auto w;
    if (id % 2) {
        w := held;
    } else {
        w = held;
    }
    auto rv;
    try {
        rv = f_capture_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    w = 0;
    finish("branch_capture", rv);
}

sub row_opaque_give_back(int id) {
    *string s = "s";
    held = new Item(id);
    auto w;
    w @= held;
    auto rv;
    try {
        rv = f_give_back_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("opaque_give_back", rv);
}

sub row_captured_give_back(int id) {
    *string s = "s";
    held = new Item(id);
    auto w;
    w := held;
    code seen = string sub () {
        try {
            return string(w.get());
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
    };
    auto rv;
    try {
        rv = f_give_back_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    printf("captured %s\n", seen());
    finish("captured_give_back", rv);
}

sub row_later_give_back(int id) {
    *string s = "s";
    held = new Item(id);
    auto w;
    w = held;
    auto rv;
    try {
        rv = f_give_back_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    if (held) {
        w := held;
    } else {
        w = 0;
    }
    finish("later_give_back", rv);
}

sub row_branch_give_back(int id) {
    *string s = "s";
    held = new Item(id);
    auto w;
    if (id % 2) {
        w := held;
    } else {
        w = held;
    }
    auto rv;
    try {
        rv = f_give_back_s(w, s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    w = 0;
    finish("branch_give_back", rv);
}

#! gives a closure its argument
auto sub f_callback(code f, *string s) {
    return f(s);
}

#! methods that give their object to a function, from the method and from a closure given as an argument
class Owner inherits Item {
    constructor(int n) : Item(n) {
    }

    auto self_read_drop(*string s) {
        return f_read_drop_s(self, s);
    }

    auto callback_read_drop(*string s) {
        return f_callback(auto sub (*string t) { return f_read_drop_s(self, t); }, s);
    }

    auto weak_self_read_drop(*string s) {
        auto op := self;
        return f_callback(auto sub (*string t) { return f_read_drop_s(op, t); }, s);
    }

    auto self_write_drop(*string s) {
        return f_write_drop_s(self, s);
    }

    auto callback_write_drop(*string s) {
        return f_callback(auto sub (*string t) { return f_write_drop_s(self, t); }, s);
    }

    auto weak_self_write_drop(*string s) {
        auto op := self;
        return f_callback(auto sub (*string t) { return f_write_drop_s(op, t); }, s);
    }

    auto self_capture(*string s) {
        return f_capture_s(self, s);
    }

    auto callback_capture(*string s) {
        return f_callback(auto sub (*string t) { return f_capture_s(self, t); }, s);
    }

    auto weak_self_capture(*string s) {
        auto op := self;
        return f_callback(auto sub (*string t) { return f_capture_s(op, t); }, s);
    }

    auto self_give_back(*string s) {
        return f_give_back_s(self, s);
    }

    auto callback_give_back(*string s) {
        return f_callback(auto sub (*string t) { return f_give_back_s(self, t); }, s);
    }

    auto weak_self_give_back(*string s) {
        auto op := self;
        return f_callback(auto sub (*string t) { return f_give_back_s(op, t); }, s);
    }

}

sub row_self_read_drop(int id) {
    *string s = "s";
    Owner o(id);
    held = o;
    remove o;
    auto rv;
    try {
        rv = held.self_read_drop(s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("self_read_drop", rv);
}

sub row_callback_read_drop(int id) {
    *string s = "s";
    Owner o(id);
    held = o;
    remove o;
    auto rv;
    try {
        rv = held.callback_read_drop(s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("callback_read_drop", rv);
}

sub row_weak_self_read_drop(int id) {
    *string s = "s";
    Owner o(id);
    held = o;
    remove o;
    auto rv;
    try {
        rv = held.weak_self_read_drop(s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("weak_self_read_drop", rv);
}

sub row_self_write_drop(int id) {
    *string s = "s";
    Owner o(id);
    held = o;
    remove o;
    auto rv;
    try {
        rv = held.self_write_drop(s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("self_write_drop", rv);
}

sub row_callback_write_drop(int id) {
    *string s = "s";
    Owner o(id);
    held = o;
    remove o;
    auto rv;
    try {
        rv = held.callback_write_drop(s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("callback_write_drop", rv);
}

sub row_weak_self_write_drop(int id) {
    *string s = "s";
    Owner o(id);
    held = o;
    remove o;
    auto rv;
    try {
        rv = held.weak_self_write_drop(s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("weak_self_write_drop", rv);
}

sub row_self_capture(int id) {
    *string s = "s";
    Owner o(id);
    held = o;
    remove o;
    auto rv;
    try {
        rv = held.self_capture(s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("self_capture", rv);
}

sub row_callback_capture(int id) {
    *string s = "s";
    Owner o(id);
    held = o;
    remove o;
    auto rv;
    try {
        rv = held.callback_capture(s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("callback_capture", rv);
}

sub row_weak_self_capture(int id) {
    *string s = "s";
    Owner o(id);
    held = o;
    remove o;
    auto rv;
    try {
        rv = held.weak_self_capture(s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("weak_self_capture", rv);
}

sub row_self_give_back(int id) {
    *string s = "s";
    Owner o(id);
    held = o;
    remove o;
    auto rv;
    try {
        rv = held.self_give_back(s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("self_give_back", rv);
}

sub row_callback_give_back(int id) {
    *string s = "s";
    Owner o(id);
    held = o;
    remove o;
    auto rv;
    try {
        rv = held.callback_give_back(s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("callback_give_back", rv);
}

sub row_weak_self_give_back(int id) {
    *string s = "s";
    Owner o(id);
    held = o;
    remove o;
    auto rv;
    try {
        rv = held.weak_self_give_back(s);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("weak_self_give_back", rv);
}

#! the exception leaves the function that made the call
sub leave(int id) {
    held = new Item(id);
    auto w := held;
    *string s = "s";
    f_raise_s(w, s);
}

sub row_leave(int id) {
    try {
        leave(id);
    } catch (hash<ExceptionInfo> ex) {
        printf("leave %s: %s\n", ex.err, ex.desc);
    }
    finish("leave", 0);
}

#! a list that a weak reference designates, which another variable holds, is not changed by the callee
sub row_list(int id) {
    list<int> l = (id, id);
    list<int> w := l;
    printf("list %d %y\n", f_list(w), l);
}

int rounds = ARGV[0].toInt();
for (int i = 1; i <= rounds; ++i) {
    row_function_read(i);
    row_function_read_s(i);
    row_method_read(i);
    row_static_read(i);
    row_closure_read(i);
    row_function_read_drop(i);
    row_function_read_drop_s(i);
    row_method_read_drop(i);
    row_static_read_drop(i);
    row_closure_read_drop(i);
    row_function_give_back(i);
    row_function_give_back_s(i);
    row_method_give_back(i);
    row_static_give_back(i);
    row_closure_give_back(i);
    row_function_write(i);
    row_function_write_s(i);
    row_method_write(i);
    row_static_write(i);
    row_closure_write(i);
    row_function_write_drop(i);
    row_function_write_drop_s(i);
    row_method_write_drop(i);
    row_static_write_drop(i);
    row_closure_write_drop(i);
    row_function_capture(i);
    row_function_capture_s(i);
    row_method_capture(i);
    row_static_capture(i);
    row_closure_capture(i);
    row_function_call(i);
    row_function_call_s(i);
    row_method_call(i);
    row_static_call(i);
    row_closure_call(i);
    row_function_raise(i);
    row_function_raise_s(i);
    row_method_raise(i);
    row_static_raise(i);
    row_closure_raise(i);
    row_two(i);
    row_nested(i);
    row_loop_read(i);
    row_loop_write(i);
    row_loop_capture(i);
    row_opaque_read_drop(i);
    row_captured_read_drop(i);
    row_later_read_drop(i);
    row_branch_read_drop(i);
    row_opaque_write_drop(i);
    row_captured_write_drop(i);
    row_later_write_drop(i);
    row_branch_write_drop(i);
    row_opaque_capture(i);
    row_captured_capture(i);
    row_later_capture(i);
    row_branch_capture(i);
    row_opaque_give_back(i);
    row_captured_give_back(i);
    row_later_give_back(i);
    row_branch_give_back(i);
    row_self_read_drop(i);
    row_callback_read_drop(i);
    row_weak_self_read_drop(i);
    row_self_write_drop(i);
    row_callback_write_drop(i);
    row_weak_self_write_drop(i);
    row_self_capture(i);
    row_callback_capture(i);
    row_weak_self_capture(i);
    row_self_give_back(i);
    row_callback_give_back(i);
    row_weak_self_give_back(i);
    row_leave(i);
    row_list(i);
}
