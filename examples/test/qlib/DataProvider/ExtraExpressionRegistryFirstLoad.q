#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the child script of ExtraExpressionRegistry.qtest (qore#9497): sandboxed code loads DataProvider first, and the
# module's initialization still registers its expression implementations

%modern

const SandboxedCode = "%requires DataProvider
auto sub t() {
    return AbstractDataProvider::getExtraExpressionInfo().make_json.name + \" \"
        + AbstractDataProvider::evalGenericExpression({}, <DataProviderExpression>{\"exp\": \"make_json\",
            \"args\": ({\"a\": 1},)});
}";

const HostCode = "%requires DataProvider
list<string> sub k() {
    return keys AbstractDataProvider::getExtraExpressionImplementations();
}";

Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS, True);
p.setSandboxManager(new SandboxManager());
p.parse(SandboxedCode, "sandboxed");
printf("sandboxed: %s\n", p.callFunction("t"));
Program h(PO_NEW_STYLE);
h.parse(HostCode, "host");
printf("host: %s\n", h.callFunction("k").join(","));
