#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# uses global variables, classes, hashdecls and enums that have the names of builtin ones; run by aot-root-names.qtest

%modern

%requires ./AotRootNames.qm

our string ENV = "own ENV";
our int ARGV = 5;
our hash<auto> QORE_ARGV = {"a": 1};

class Queue {
    public {
        static code own_ref = \::Queue::sname();
        static string text = "own static";
        const C = "own const";
    }

    string name() {
        return "own Queue";
    }

    static string sname() {
        return "own static method";
    }
}

class SubQueue inherits ::Queue {
    string subName() {
        return ::Queue::name() + "+";
    }
}

hashdecl StatInfo {
    string own = "own StatInfo";
}

hashdecl SubStatInfo inherits ::StatInfo {
    int more = 1;
}

enum DateUnit {
    Second = 77,
}

namespace N {
    our string ENV;

    class Queue {
        string name() {
            return "N Queue";
        }
    }
}

# the initializers of members and the defaults of parameters
class Holder {
    public {
        string env = ::ENV;
        *::Queue q = new ::Queue();
        hash<::StatInfo> h = <::StatInfo>{};
        code static_ref = \::Queue::sname();
    }

    string get(string v = ::ENV) {
        return v;
    }
}

*::Queue sub or_nothing(bool make) {
    return make ? new ::Queue() : NOTHING;
}

# has the name of a builtin function
string sub getcwd() {
    return "own function";
}

string sub get_env() {
    return ::ENV;
}

sub set_env(string v) {
    ::ENV = v;
}

sub change_lvalues() {
    ::ENV += "+";
    ::ARGV += 2;
    ++::ARGV;
    ::QORE_ARGV.b = 2;
    remove ::QORE_ARGV.a;
    N::ENV += "!";
    ::Queue::text += "+";
}

sub change_by_reference(reference<string> r) {
    r += "&";
}

sub main() {
    N::ENV = "N ENV";
    printf("globals: %y, %y, %y, %y\n", get_env(), ::ARGV, ::QORE_ARGV, N::ENV);
    set_env("changed");
    printf("assigned: %y, %y, %y\n", get_env(), N::ENV, Qore::ENV.typeCode() == NT_HASH);
    change_lvalues();
    printf("changed: %y, %y, %y, %y, %y\n", ::ENV, ::ARGV, ::QORE_ARGV, N::ENV, ::Queue::text);
    change_by_reference(\::ENV);
    change_by_reference(\N::ENV);
    printf("by reference: %y, %y\n", ::ENV, N::ENV);
    code read_env = string sub () { return ::ENV + N::ENV; };
    printf("in a closure: %y\n", read_env());
    printf("builtin: %y, %y\n", Qore::ARGV.typeCode() == NT_LIST, Qore::QORE_ARGV.typeCode() == NT_LIST);

    ::Queue q();
    printf("class: %y, %y, %y, %y\n", q.name(), ::Queue::sname(), ::Queue::C, new SubQueue().subName());
    printf("class in a namespace: %y\n", new N::Queue().name());
    Qore::Thread::Queue bq();
    bq.push(1);
    printf("builtin class: %y\n", bq.size());
    auto x = q;
    printf("instanceof: %y, %y\n", x instanceof ::Queue, x instanceof Qore::Thread::Queue);
    code c = \q.name();
    code sc = \::Queue::sname();
    printf("method references: %y, %y\n", c(), sc());
    ::Queue y = x;
    printf("declared types: %y, %y, %y\n", y.name(), or_nothing(True).name(), or_nothing(False) ?? "nothing");

    hash<::StatInfo> h();
    printf("hashdecl: %y, %y\n", h.own, <::StatInfo>{"own": "x"}.own);
    list<hash<::StatInfo>> l = (h,);
    printf("in a list: %y\n", l[0].own);
    hash<SubStatInfo> sh();
    printf("parent hashdecl: %y, %y\n", sh.own, sh.more);
    ::DateUnit unit = ::DateUnit::Second;
    printf("enum: %y, %y\n", unit.toInt(), Qore::DateUnit::Second == cast<Qore::DateUnit>("second"));

    Holder holder();
    printf("members: %y, %y, %y, %y\n", holder.env, holder.q.name(), holder.h.own, holder.get());

    code member_ref = holder.static_ref;
    code static_ref = ::Queue::own_ref;
    printf("method references in initializers: %y, %y\n", member_ref(), static_ref());

    code function_ref = \::getcwd();
    printf("functions: %y, %y, %y\n", ::getcwd(), function_ref(), Qore::getcwd() != "own function");

    ::Mutex m();
    hash<::DirStatInfo> mh();
    printf("module: %y, %y, %y, %y\n", m.name(), ::Mutex::sname(), ::Mutex::text, mh.own);
    printf("in the module: %y\n", AotRootNames::get_module_values());
}

main();
