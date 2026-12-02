#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
%modern
%requires DebugLinenoiseCmdLine
%requires QUnit
%exec-class StartupCommandFilesTest

class StartupCommandFilesTest inherits QUnit::Test {
    constructor() : Test("debugger startup command files", "1.0") {
        addTestCase("default startup file and caller permissions", \startupFiles());
        set_return_value(main());
    }

    private startupFiles() {
        # The parent supplies its temporary directory for the fixture and for debugger discovery.
        assertTrue(ARGV[0].val());
        string startup = ARGV[0] + DirSep + DebugLinenoiseCommandLine::defaultInitFileName;
        Program caller(PO_NEW_STYLE | PO_NO_FILESYSTEM);
        caller.parse("sub check(hash<auto> options) { DebugLinenoiseCommandLine::getStartupCommandFiles(options); }",
            "startup-files-caller");

        # Explicit filenames and no_init only assemble the command list.
        hash<auto> explicit = {"init_file": "custom", "execute": ("after",)};
        assertEq(("custom", "after"), DebugLinenoiseCommandLine::getStartupCommandFiles(explicit));
        caller.callFunction("check", explicit);
        caller.callFunction("check", {"no_init": True});

        *string refusal;
        foreach bool present in ((False, True)) {
            if (present) {
                File file();
                file.open2(startup, O_WRONLY | O_CREAT | O_EXCL);
                file.close();
            }
            list<string> expected = present ? (startup, "after") : ("after",);
            assertEq(expected, DebugLinenoiseCommandLine::getStartupCommandFiles({"execute": ("after",)}));
            try {
                caller.callFunction("check", {});
                fail("default startup file lookup must require file-system access");
            } catch (hash<ExceptionInfo> ex) {
                assertEq("INVALID-FUNCTION-ACCESS", ex.err);
                assertRegex("FILESYSTEM", ex.desc);
                if (present) {
                    assertEq(refusal, ex.desc);
                } else {
                    refusal = ex.desc;
                }
            }
        }
    }
}
