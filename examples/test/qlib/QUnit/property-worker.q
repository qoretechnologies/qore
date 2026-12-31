# Copyright (C) 2026 Qore Technologies, s.r.o.
%modern
%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%requires QUnit
%requires PropertyGen
%exec-class PropertyWorker

class PropertyWorker inherits QUnit::Test {
    constructor() : Test("property worker", "1.0", \ARGV) {
        addTestCase("sequence", \sequenceTest());
        addTestCase("threshold", \threshold());
        addTestCase("unstable", \unstable());
        addTestCase("skip", \skipTrial());
        addTestCase("generator", \generatorError());
        addTestCase("site", \exceptionSite());
        set_return_value(main());
    }

    sequenceTest() {
        list<int> seen = ();
        assertProperty("values", sub (int i) {
            push seen, i;
            assertTrue(i >= 0);
            assertTrue(i <= 1000);
        }, ((77,),), PropertyGen::ints(0, 1000));
        printf("sequence=%s\n", join(",", seen));
    }

    threshold() {
        assertProperty("bounds", sub (int i) {
            if (i < 500) {
                assertTrue(False, "second failure");
            }
            assertEq(0, i, "original failure");
        }, PropertyGen::ints(0, 1000));
    }

    exceptionSite() {
        assertProperty("sites", sub (int i) {
            if (i < 500) {
                throw "PLANTED", "different site";
            }
            throw "PLANTED", "original site";
        }, PropertyGen::ints(0, 1000));
    }

    unstable() {
        int calls = 0;
        assertProperty("once", bool sub (int i) { return ++calls > 1; }, PropertyGen::ints());
    }

    skipTrial() {
        assertProperty("skip trial", sub (int i) { testSkip("skipped inside property"); }, PropertyGen::ints());
    }

    generatorError() {
        assertProperty("broken", bool sub (int i) { return True; },
            int sub (PropertyGen::Source src) { throw "BAD-GENERATOR", "failed before trial"; });
    }
}
