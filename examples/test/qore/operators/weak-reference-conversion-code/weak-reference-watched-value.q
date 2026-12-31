%modern
%allow-weak-references
%allow-debugger

# a data breakpoint of a debugger copies the value that it watches, with the lock held that the readers of designated
# lists and hashes take, and gives up its references to the objects in the value: the last use of such a reference can
# look for a cycle, which takes the locks of other objects, and is made with no lock held (qore#9670)

# from here on every read of a list or a hash can meet a change through a weak reference
our list<auto> other = (1, 2, 3);
our auto other_ref := other;

class Node {
    public {
        *Node next;
        list<auto> values = ();
    }

    constructor() {
        # a cycle, so that a reference that is given up starts a scan
        next = self;
        values = (self, 1);
    }
}

our list<auto> watched = (new Node(), 1);
our hash<auto> watched_hash = {"o": new Node(), "l": (new Node(), 1), "n": 1};

class Recorder inherits DebugProgram {
    public {
        list<string> events = ();
    }

    onAttach(ProgramControl p, reference rs, reference rts) {
        rs = DebugStep;
    }
    onDetach(ProgramControl p, reference rs, reference rts) {
    }
    onStep(ProgramControl p, int b, *int s, *int bp, reference flow, reference rs, reference rts) {
        rs = DebugStep;
    }
    onFunctionEnter(ProgramControl p, int s, reference rs, reference rts) {
        rs = DebugStep;
    }
    onFunctionExit(ProgramControl p, int s, reference result, reference rs, reference rts) {
        rs = DebugStep;
    }
    onException(ProgramControl p, int s, hash<auto> ex, reference dismiss, reference rs, reference rts) {
    }
    onExit(ProgramControl p, int s, reference result, reference rs, reference rts) {
    }
    onDataBreakpoint(ProgramControl p, int s, list<hash<DataBreakpointHit>> hits, reference rs, reference rts) {
        rs = DebugStep;
        events += map $1.target.var, hits;
    }
}

sub change() {
    watched[1] = 2;
    int n = 1;
    n++;
    watched[0].values += 1;
    n++;
    watched_hash.l += 2;
    n++;
    watched[0] = new Node();
    n++;
    watched_hash.o = new Node();
    n++;
}

Recorder dbg();
ProgramControl pgm = ProgramControl::getProgram();
dbg.addProgram(pgm);
list<int> ids = map dbg.addDataBreakpoint(pgm, <DataBreakpointTarget>{"var": $1}), ("watched", "watched_hash");
change();
printf("changes seen: %y\n", dbg.events);
map dbg.setDataBreakpointEnabled(pgm, $1, False), ids;
map dbg.setDataBreakpointEnabled(pgm, $1, True), ids;
dbg.events = ();
change();
printf("after they were off and on: %y\n", dbg.events);
map dbg.removeDataBreakpoint(pgm, $1), ids;
dbg.removeProgram(pgm);
printf("%y %y\n", other_ref, watched[1]);
