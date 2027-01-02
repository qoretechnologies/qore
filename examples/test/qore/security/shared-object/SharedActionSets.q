# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# The process-wide REST schema action sets that data provider modules build from their vendored schemas, and their
# operations and types, are shared objects: a tenant (a sandboxed Program) that gets one cannot change or delete it,
# whether the module builds it in a lazy shared value or in a lazy value of the data provider action catalog, and it
# still uses it (qore#7714); see shared-action-sets.qtest

%modern
%enable-all-warnings
%no-child-restrictions

%requires TogetherDataProvider
%requires ExaDataProvider

# the code of a tenant: a sandboxed Program, which is the first to need the modules' action sets
const TenantCode = "
%modern
%requires TogetherDataProvider
%requires ExaDataProvider

# the result of a change, or its exception
string sub try_it(code c) {
    try {
        c();
        return \"changed\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# what the tenant can do with an action set that a module keeps for every caller
string sub check_set(code get_set) {
    object set = get_set();
    list<hash<auto>> actions = set.getActionInfoList(\"Test\");
    # the first action that has options
    string action = (select actions, set.getOperation($1.action).getRequestType())[0].action;
    object op = set.getOperation(action);
    bool pending = op.isRequestTypePending();
    object request_type = op.getRequestType();
    string change_res = try_it(sub () { request_type.addField(new QoreDataField(\"tenant\", NOTHING, StringType)); });
    if (change_res == \"changed\") {
        bool seen_in_own = exists request_type.getField(\"tenant\");
        bool still_pending = op.isRequestTypePending();
        bool seen_by_same = exists op.getRequestType().getField(\"tenant\");
        change_res = sprintf(\"changed (pending: %y -> %y, own: %y, same tenant: %y)\",
            pending, still_pending, seen_in_own, seen_by_same);
    }
    object copy = set.copy();
    return sprintf(\"set shared: %y, operation shared: %y, request type shared: %y, actions: %y; \"
        \"the tenant changes the request type: %s; \"
        \"copies the set: shared: %y, its operation shared: %y; \"
        \"deletes the operation: %s; deletes the set: %s\",
        SandboxManager::isSharedObject(set), SandboxManager::isSharedObject(op),
        SandboxManager::isSharedObject(request_type), actions.size() > 0,
        change_res,
        SandboxManager::isSharedObject(copy), SandboxManager::isSharedObject(copy.getOperation(action)),
        try_it(sub () { delete op; }), try_it(sub () { delete set; }));
}

# returns the first action of the set that has a request type
string sub first_action(code get_set) {
    object set = get_set();
    list<hash<auto>> actions = set.getActionInfoList(\"Test\");
    return (select actions, set.getOperation($1.action).getRequestType())[0].action;
}

# returns True if this tenant sees the field added by another tenant on the action's request type
bool sub sees_tenant_field(code get_set, string action) {
    return exists get_set().getOperation(action).getRequestType().getField(\"tenant\");
}

# the tenant needs a deferred output type first: it is built for the tenant, and not kept in the shared operation
string sub tenant_output_type(code get_output_type) {
    object t = get_output_type();
    return sprintf(\"type: %y\", t.className());
}

string sub change_type(object t) {
    return try_it(sub () { t.addField(new QoreDataField(\"tenant\", NOTHING, StringType)); });
}

string sub together() {
    return check_set(object sub () { return TogetherDataProvider::TogetherSchema::getActionSet(); });
}

string sub exa() {
    return check_set(object sub () { return ExaDataProvider::ExaSchema::getActionSet(); });
}

string sub together_action() {
    return first_action(object sub () { return TogetherDataProvider::TogetherSchema::getActionSet(); });
}

string sub exa_action() {
    return first_action(object sub () { return ExaDataProvider::ExaSchema::getActionSet(); });
}

bool sub together_sees(string action) {
    return sees_tenant_field(object sub () { return TogetherDataProvider::TogetherSchema::getActionSet(); }, action);
}

bool sub exa_sees(string action) {
    return sees_tenant_field(object sub () { return ExaDataProvider::ExaSchema::getActionSet(); }, action);
}
";

Program sub make_tenant(string name) {
    Program p(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS | PO_STRONG_ENCAPSULATION);
    p.setSandboxManager(new SandboxManager());
    p.loadModule("DataProvider");
    p.parse(TenantCode, name);
    return p;
}

Program tenant = make_tenant("tenant");
Program tenant2 = make_tenant("tenant2");

printf("a lazy shared value (TogetherDataProvider): %s\n", tenant.callFunction("together"));
printf("a lazy value of the action catalog (ExaDataProvider): %s\n", tenant.callFunction("exa"));
# no later reader sees the tenant's change; trusted code builds and keeps the shared request type, which refuses changes
foreach hash<auto> item in ((
    {"label": "TogetherDataProvider", "set": TogetherDataProvider::TogetherSchema::getActionSet(),
        "act_fn": "together_action", "sees_fn": "together_sees"},
    {"label": "ExaDataProvider", "set": ExaDataProvider::ExaSchema::getActionSet(),
        "act_fn": "exa_action", "sees_fn": "exa_sees"},
)) {
    RestSchemaActions::RestSchemaActionSet set = item.set;
    string action = tenant2.callFunction(item.act_fn);
    bool seen_by_other = tenant2.callFunction(item.sees_fn, action);
    RestSchemaActions::RestSchemaActionOperation op = set.getOperation(action);
    bool pending_before_trusted = op.isRequestTypePending();
    object kept = op.getRequestType();
    printf("later readers of %s request type: other tenant: %y (still pending: %y), trusted: %y "
        "(still pending: %y, shared: %y); tenant changes kept type: %s\n",
        item.label, seen_by_other, pending_before_trusted, exists kept.getField("tenant"),
        op.isRequestTypePending(), SandboxManager::isSharedObject(kept), tenant.callFunction("change_type", kept));
}
# a deferred output type: the tenant needs it first, then trusted code, which keeps it in the shared operation
{
    RestSchemaActions::RestSchemaActionSet set = TogetherDataProvider::TogetherSchema::getActionSet();
    hash<auto> info = (select set.getActionInfoList("Test"), $1.get_output_type
        && set.getOperation($1.action).isResponseTypePending())[0];
    RestSchemaActions::RestSchemaActionOperation op = set.getOperation(info.action);
    printf("the tenant builds a deferred output type: %s, still pending: %y\n",
        tenant.callFunction("tenant_output_type", info.get_output_type), op.isResponseTypePending());
    object t = info.get_output_type();
    printf("trusted code builds it: still pending: %y, the type is shared: %y; the tenant changes it: %s\n",
        op.isResponseTypePending(), SandboxManager::isSharedObject(t), tenant.callFunction("change_type", t));
}

# the sets still work for every caller
printf("trusted code uses the sets: %y, %y\n",
    TogetherDataProvider::TogetherSchema::getActionSet().getActionInfoList("Test").size() > 0,
    ExaDataProvider::ExaSchema::getActionSet().getActionInfoList("Test").size() > 0);
