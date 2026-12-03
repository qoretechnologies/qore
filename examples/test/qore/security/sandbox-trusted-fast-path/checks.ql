# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The checks that classify the calling code, run by the workers of sandbox-trusted-fast-path.qtest in each context
# (qore#7374): included by the workers and parsed into the child Programs that they create; DataProvider must be loaded

#! an object of the code that runs the checks
class FastPathProbe {
    public {
        int a = 1;
    }
}

#! runs the code and returns "OK" or the error of the exception that it raised
string sub fp_try(code c) {
    try {
        c();
        return "OK";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

#! returns the answers of the checks for the calling code
/** @param obj an object that trusted code created
    @param c a closure that trusted code created
*/
hash<auto> sub fp_run_checks(object obj, code c) {
    FastPathProbe own();
    hash<auto> h = {
        "isProcessWideRegistrationAllowed": SandboxManager::isProcessWideRegistrationAllowed(),
        "isProcessWideRegistrationAllowedFor()": SandboxManager::isProcessWideRegistrationAllowedFor(),
        "isProcessWideRegistrationAllowedFor(obj)": SandboxManager::isProcessWideRegistrationAllowedFor(obj),
        "isProcessWideRegistrationAllowedFor(code)": SandboxManager::isProcessWideRegistrationAllowedFor(c),
        "isProcessWideRegistrationAllowedFor(list)": SandboxManager::isProcessWideRegistrationAllowedFor(
            (obj, c, {"o": own})),
        "createsSharedObjects": SandboxManager::createsSharedObjects(),
        "canShareObjects": SandboxManager::canShareObjects(),
        "isSandboxed": SandboxManager::isSandboxed(),
        "isRestricted": SandboxManager::isRestricted(),
        "isGoverned": SandboxManager::isGoverned(),
        "isTenantIsolated": SandboxManager::isTenantIsolated(),
        "isUncontrolledApiAllowed": SandboxManager::isUncontrolledApiAllowed(),
        "isTerminalIoAllowed": SandboxManager::isTerminalIoAllowed(),
        "getCallerIsolationDomain": SandboxManager::getCallerIsolationDomain(),
        "isObjectOwnedByCaller(obj)": SandboxManager::isObjectOwnedByCaller(obj),
        "isObjectOwnedByCaller(own)": SandboxManager::isObjectOwnedByCaller(own),
        "isFromSandboxedProgram(obj)": SandboxManager::isFromSandboxedProgram(obj),
        "isFromSandboxedProgram(own)": SandboxManager::isFromSandboxedProgram(own),
        "isFromRestrictedProgram(own)": SandboxManager::isFromRestrictedProgram(own),
        "getSandboxedProgramId(own)": SandboxManager::getSandboxedProgramId(own),
        "isCodeFromRestrictedProgram(code)": SandboxManager::isCodeFromRestrictedProgram(c),
        "isSharedObject(obj)": SandboxManager::isSharedObject(obj),
        "callerMayReadExternalInfo": SandboxManager::callerMayReadExternalInfo(),
        "callerMayReceiveHostSecrets": SandboxManager::callerMayReceiveHostSecrets(),
        "getGoverningPolicies": SandboxManager::getGoverningPolicies().size(),
    };
    h."checkProcessWideRegistration" = fp_try(sub () {
        SandboxManager::checkProcessWideRegistration("register a probe");
    });
    h."checkProcessWideRegistrationOf" = fp_try(sub () {
        SandboxManager::checkProcessWideRegistrationOf("register a probe", (obj, c));
    });
    h."checkObjectOwnedByCaller" = fp_try(sub () { SandboxManager::checkObjectOwnedByCaller(obj, "change"); });
    h."checkSharedObjectChange" = fp_try(sub () { SandboxManager::checkSharedObjectChange(obj, "change"); });
    h."callDetached" = fp_try(sub () { SandboxManager::callDetached(sub () {}); });
    # a new data provider type, its changes, and its copy, which belong to the code that makes them
    HashDataType t("fast-path");
    h."type: addField" = fp_try(sub () { t.addField(new QoreDataField("a", "a", StringType)); });
    h."type: setOption" = fp_try(sub () { t.setOptions({}); });
    HashDataType cp = cast<HashDataType>(t.copy());
    h."copy: addField" = fp_try(sub () { cp.addField(new QoreDataField("b", "b", IntType)); });
    # a frozen type is shared by every Program: code that creates shared objects still changes it
    t.freeze();
    h."frozen: isSharedObject" = SandboxManager::isSharedObject(t);
    h."frozen: addField" = fp_try(sub () { t.addField(new QoreDataField("c", "c", IntType)); });
    h."type: fields" = keys t.getFields();
    h."copy: fields" = keys cp.getFields();
    h."copy: isSharedObject" = SandboxManager::isSharedObject(cp);
    return h;
}
