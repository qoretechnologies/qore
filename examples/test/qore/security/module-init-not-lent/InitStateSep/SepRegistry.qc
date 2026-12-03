# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

public namespace InitStateSep {
#! the registry of the separated module
public class SepRegistry {
    public {
        #! created by the module's init closure
        static *InitState::Probe InitProbe;
    }

    static init() {
        InitProbe = new InitState::Probe();
    }

    static InitState::Probe getInit() {
        return InitProbe;
    }
}
}
