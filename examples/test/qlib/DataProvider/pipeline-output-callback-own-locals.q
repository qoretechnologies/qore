#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the script of PipelineOutputCallbackOwnLocals.qtest: runs a state with a pipeline whose output callback runs further
# states with pipelines of their own, and prints each record with the name of the call whose pipeline gave it

%modern
%requires DataProvider

class PassThrough inherits DataProvider::AbstractDataProcessor {
    string className() { return "PassThrough"; }
    private submitImpl(code<nothing(auto)> enqueue, auto _data) { enqueue(_data); }
    private bool supportsBulkApiImpl() { return False; }
}

class Runner {
    private {
        Mutex lck();
        list<string> out = ();
    }

    #! runs the pipeline of a state, whose callback captures this call's locals
    runState(string name, int depth) {
        string call = name;
        string state = name + "/state";
        int tails = depth;
        list<int> seen = ();
        Mutex seen_lck();
        if (depth) {
            hash<PipelineOptionInfo> opts = <PipelineOptionInfo>{"name": name};
            opts.output_callback = sub (auto rec) {
                # the arguments of the calls are of known types, so that compiled code makes the calls directly
                int id = rec.id;
                if (tails) {
                    runTailState(call, id, tails);
                }
                {
                    AutoLock al(seen_lck);
                    push seen, id;
                }
                add(sprintf("%s: record %d of %s", call, id, state));
            };
            DataProviderPipeline pipeline(opts);
            pipeline.append(0, new PassThrough());
            map pipeline.submit({"id": $1}), (1, 2, 3);
            pipeline.waitDone();
        }
        add(sprintf("%s: records %y", call, sort(seen)));
    }

    #! runs the state that follows a record
    private runTailState(string name, int id, int tails) {
        string next = sprintf("%s/%d", name, id);
        runState(next, tails - 1);
    }

    private add(string line) {
        AutoLock al(lck);
        push out, line;
    }

    list<string> getOutput() {
        return out;
    }
}

Runner r();
for (int round = 0; round < 3; ++round) {
    r.runState("root", 2);
}
map printf("%s\n", $1), r.getOutput();
