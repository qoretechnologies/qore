# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

public namespace PcrTransSep {
public string sub who() {
    return "A->" + PcrShadow::who();
}
}
