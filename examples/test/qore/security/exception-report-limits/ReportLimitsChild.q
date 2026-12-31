#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# the child of exception-report-limits.qtest: raises one unhandled error in a thread of its own; all values are small
# ones that are used in many places, so their text has a few MB at most for any library; the third argument is 1 for
# code that works on after a limit is due, instead of raising its error

%modern

our string source = "%modern
sub fail(string what, *bool premise) {
    switch (what) {
        case 'small': throw 'LIMIT-ERR', 'the text', {'l': (1, 'two'), 'again': (1, 'two')};
        case 'shared': {
            list<string> l = (strmul('x', 1000), 'end');
            throw 'LIMIT-ERR', 'the text', (map l, xrange(3000));
        }
        case 'chain': {
            list<string> l = (strmul('x', 1000), 'end');
            on_exit throw 'NEXT-ERR', 'the next text', (map l, xrange(3000));
            throw 'LIMIT-ERR', 'the text', (map l, xrange(3000));
        }
        case 'desc': {
            list<string> l = (strmul('x', 1000), 'end');
            throw 'LIMIT-ERR', (map l, xrange(3000));
        }
        case 'text': throw 'LIMIT-ERR', strmul('a\u00e9', 700000);
        case 'text1': throw 'LIMIT-ERR', 'x' + strmul('a\u00e9', 700000);
        case 'text2': throw 'LIMIT-ERR', 'xx' + strmul('a\u00e9', 700000);
        case 'name-utf8':
        case 'name-end': throw 'LIMIT-ERR', 'the text';
        case 'invalid': throw 'LIMIT-ERR', 'the text', (binary_to_string(binary(strmul('a', 1500000)) + <ff>), 1);
        # a list that is too deep before a text that is cut
        case 'deep-long': {
            auto v = 'inner';
            for (int i = 0; i < 300; ++i) {
                v = (v,);
            }
            throw 'LIMIT-ERR', 'the text', (v, strmul('a', 1500000));
        }
        case 'key': throw 'LIMIT-ERR', 'the text', {strmul('k', 1500000): 1, 'after': 2};
        # with a limit inside of a character of two code units
        case 'utf16': throw 'LIMIT-ERR', convert_encoding(strmul('a\u{1f600}', 200000), 'UTF-16LE');
        case 'deep': {
            auto v = 'inner';
            for (int i = 0; i < 300; ++i) {
                v = (v,);
            }
            throw 'LIMIT-ERR', 'the text', v;
        }
        case 'stack': recurse(1100);
        # a limit that is due from here on: the interrupt, the time or the memory
        case 'interrupt':
        case 'time':
        case 'memory': {
            list<string> l = (strmul('x', 1000), 'end');
            list<list<string>> arg = (map l, xrange(3000));
            reach_limit(what);
            if (premise) {
                list<auto> work = ();
                for (int i = 0; i < 1000000; ++i) {
                    push work, i;
                }
            }
            throw 'LIMIT-ERR', 'the text', arg;
        }
    }
}
sub recurse(int i) {
    if (!i) {
        throw 'LIMIT-ERR', 'the text';
    }
    recurse(i - 1);
}
sub " + strmul("n", 5000) + "() { fail('name-end'); }
sub go(string what, *bool premise) {
    if (what == 'name') {
        background " + strmul("n", 5000) + "();
        return;
    }
    background fail(what, premise);
}";

our SandboxManager sm();
our bool sandboxed = ARGV[0] == "sandboxed";

# trusted code, which no limit stops: the limit is due when it returns
sub reach_limit(string what) {
    switch (what) {
        case "interrupt": sm.requestInterrupt(); break;
        # the time of the call ends while this waits
        case "time": if (sandboxed) { try { sleep(20s); } catch () { } } break;
        case "memory": sm.setMemoryLimit(1); break;
    }
}

Program p(PO_MODERN | PO_NO_CHILD_PO_RESTRICTIONS);
if (sandboxed) {
    p = new Program(PO_MODERN | PO_NO_CHILD_PO_RESTRICTIONS | PO_NO_EXTERNAL_INFO);
    p.setSandboxManager(sm);
}
p.importFunction("reach_limit");
# the name of the source is not ASCII in one case
p.parse(source, ARGV[1] == "name-utf8" ? "\u00e9-reporter" : "reporter");
if (sandboxed) {
    # for the calls that start from here on: a call without a limit is not timed, and its values are not counted
    switch (ARGV[1]) {
        case "time": sm.setWallTimeLimit(1000); break;
        case "memory": sm.setMemoryLimit(100 * 1024 * 1024); break;
    }
}
# 1101 calls need up to 8 KB each, depending on the compiler: more than the stack that a thread has by default
if (ARGV[1] == "stack" && Option::HAVE_MANAGE_STACK) {
    set_default_thread_stack_size(32 * 1024 * 1024);
}
p.callFunction("go", ARGV[1], ARGV[2].toBool());
# the process ends when the thread has ended
