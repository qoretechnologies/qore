# -*- mode: qore; indent-tabs-mode: nil -*-
# the code of the Program that debugs a program of its own in the paused-source cases of LibraryMemberRefusal.qc:
# parsed by refusal-child.q in a Program with the restrictions of the case (qore#8205)

# Copyright (C) 2026 Qore Technologies, s.r.o.

const CX = {"id": 1};

#! a debugger that keeps its events and answers and runs the programs that it is given
class SourceDpc inherits DebugProgramControl {
    public {
        Queue events();
        Queue answers();
        #! counts the runs of programs that have not ended
        Counter ended();
    }

    constructor() : DebugProgramControl("refusal-test") {
    }

    sendDataImpl(hash<auto> cx, auto data) {
        answers.push(data);
    }

    broadcastDataImpl(auto data) {
        events.push(data);
    }

    private *int runAndDetach(Program pgm) {
        on_exit ended.dec();
        return DebugProgramControl::runAndDetach(pgm);
    }

    int launch(Program pgm) {
        ended.inc();
        return launchProgram(pgm);
    }
}

#! the source of the program's code that loops forever
const LoopCode = "int n = 1;\nwhile (True) {\n    ++n;\n}\n";

#! runs a program in the debugger to its first statement and ends it
/** @return \c event: the source line that the stop of the thread gives, and \c thread: the source line that the
    thread/source command gives, or its error
*/
hash<auto> sub paused_source(SourceDpc d, Program pgm) {
    d.registerConnection(CX);
    on_exit {
        d.processCommand(CX, {"cmd": "program/" + pgm.getProgramId() + "/terminate"});
        # the thread that stops where it leaves the program continues without a client
        d.unregisterConnection(CX);
        d.ended.waitForZero();
    }
    d.launch(pgm);
    hash<auto> rv;
    while (True) {
        auto e = d.events.get(60000);
        if (e.cmd != DebugEventCmd::Interrupt) {
            continue;
        }
        if (e.func == "attach") {
            d.processCommand(CX, {"cmd": "thread/go/step", "tid": e.tid});
            continue;
        }
        if (e.func == "step") {
            rv.event = e.linecode;
            d.processCommand(CX, {"cmd": "thread/source", "tid": e.tid, "linesbefore": 0, "linesafter": 0});
            hash<auto> a;
            do {
                a = d.answers.get(60000);
            } while (a.cmd != "thread/source");
            rv.thread = a.type == DebugResponseType::Error
                ? sprintf("%s: %s", a.result.err, a.result.desc)
                : a.result.code;
            return rv;
        }
    }
}

#! debugs a program that this code parses with the given file name
hash<auto> sub own_program(string path) {
    Program p(PO_NEW_STYLE);
    p.parse(LoopCode, path);
    SourceDpc d();
    d.addProgram(p.getProgram());
    return paused_source(d, p);
}

#! debugs a program that the debugger creates from text with the given file name
hash<auto> sub text_program(string path) {
    SourceDpc d();
    Program p = d.createProgram(path, NOTHING, (), "%modern\n" + LoopCode);
    return paused_source(d, p);
}
