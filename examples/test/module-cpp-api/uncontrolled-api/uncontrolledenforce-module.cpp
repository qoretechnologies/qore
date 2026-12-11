/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file uncontrolledenforce-module.cpp a test binary module that declares the restriction classes that its runtime
    enforces (qore#7832)

    Test scaffolding for uncontrolled-api-restriction-classes.qtest: its init function declares that the module's
    runtime enforces the \c FILESYSTEM and \c NETWORK classes (qore_module_declare_enforced_domains()), after a refused
    declaration with an invalid class and before a refused second declaration.  It is built into the build tree and
    never installed.

    The module has, in the namespace \c UncontrolledEnforce:
    - the class \c EnfProbe of the uncontrolled-API domain: \c value() returns 45
    - the function \c enfCall() of the uncontrolled-API domain: returns 5
    - \c initResults(): the results of the declarations of the init function
    - \c scopeClass(name): creates the class of the domain \c UncontrolledEnfDyn::<name> in the current Program at run
      time, with QoreBuiltinClass(const char*, ...) in a QoreModuleEnforcementScope of the module; returns its classes
    - \c scopeUnknown(): a QoreModuleEnforcementScope of a module that is not loaded, and the classes of a class
      created in it
    - \c unscopedClassEnforced(): the classes of a class created at run time outside any scope
    - \c scopeLoadModule(module, name): creates a class in a QoreModuleEnforcementScope of the module and loads a user
      module in the scope, whose code creates classes in its own module context
    - the module command \c uc: refused by \c PO_NO_UNCONTROLLED_APIS, counted otherwise; \c commandCount()
    - the module command \c nested: issues the command \c uc to the \c uncontrolledprobe module while it is handled

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/
#include <qore/Qore.h>
#include <qore/QoreSandboxManager.h>

#include <atomic>
#include <cassert>
#include <string>

namespace {
qore_classid_t CID_ENFPROBE;

//! the namespace of the module, copied into each Program that loads it
QoreNamespace EnforceNs("UncontrolledEnforce");

//! the results of the declarations of the init function
int invalid_rc = 99;
std::string invalid_err;
int declare_rc = 99;
int twice_rc = 99;
std::string twice_err;
//! the module commands that were allowed
std::atomic<int64> uc_count{0};

//! returns the string argument \a i
const char* arg_str(const QoreListNode* args, size_t i) {
    return get_hard_value_param(args, i).get<const QoreStringNode>()->c_str();
}

//! returns the code of the exception in \a xsink and clears it
std::string take_err(ExceptionSink& xsink) {
    std::string rv;
    if (xsink) {
        const QoreValue err = xsink.getExceptionErr();
        if (err.getType() == NT_STRING) {
            rv = err.get<const QoreStringNode>()->c_str();
        }
        xsink.clear();
    }
    return rv;
}

void EnfProbe_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    self->setPrivate(method.getClass()->getID(), new AbstractPrivateData);
}

QoreValue EnfProbe_value(const QoreMethod& method, const void* ptr, QoreObject* self,
        AbstractPrivateData* private_data, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return 45;
}

QoreValue f_enfCall(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return 5;
}

QoreValue f_initResults(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    h->setKeyValue("invalid_rc", invalid_rc, xsink);
    h->setKeyValue("invalid_err", new QoreStringNode(invalid_err), xsink);
    h->setKeyValue("declare_rc", declare_rc, xsink);
    h->setKeyValue("twice_rc", twice_rc, xsink);
    h->setKeyValue("twice_err", new QoreStringNode(twice_err), xsink);
    h->setKeyValue("class_enforced", EnforceNs.findLocalClass("EnfProbe")->getEnforcedDomains(), xsink);
    return h.release();
}

//! creates a class of the uncontrolled-API domain in a namespace of the current Program, and returns its classes
int64 create_class(const char* ns_name, const char* name, ExceptionSink* xsink) {
    QoreProgram* pgm = getProgram();
    assert(pgm);
    QoreNamespace* ns = pgm->getRootNS()->findCreateNamespacePathAll(ns_name);
    if (ns->findLocalClass(name)) {
        xsink->raiseException("UNCONTROLLEDENFORCE-ERROR", "class '%s' exists", name);
        return -1;
    }
    // the path of the class, with its name
    std::string path = ns->getPath() + "::" + name;
    // a class that no Program owns, as module-python creates the classes of Python types
    QoreClass* qc = new QoreBuiltinClass(name, path.c_str(), QDOM_UNCONTROLLED_API);
    qc->addConstructor(nullptr, EnfProbe_constructor, Public, QCF_NO_FLAGS, QDOM_UNCONTROLLED_API);
    qc->addMethod(nullptr, "value", EnfProbe_value, Public, QCF_NO_FLAGS, QDOM_UNCONTROLLED_API, bigIntTypeInfo);
    int64 rv = qc->getEnforcedDomains();
    ns->addSystemClass(qc);
    return rv;
}

QoreValue f_scopeClass(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreModuleEnforcementScope scope("uncontrolledenforce", xsink);
    if (*xsink) {
        return QoreValue();
    }
    return create_class("UncontrolledEnfDyn", arg_str(args, 0), xsink);
}

QoreValue f_scopeUnknown(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    // an outer scope that applies the module's classes, and an inner one that cannot apply any: 0 in the inner one
    QoreModuleEnforcementScope outer("uncontrolledenforce", xsink);
    if (*xsink) {
        return QoreValue();
    }
    h->setKeyValue("outer", outer.getEnforcedDomains(), xsink);
    {
        ExceptionSink unknown;
        QoreModuleEnforcementScope inner("no-such-module", &unknown);
        h->setKeyValue("err", new QoreStringNode(take_err(unknown)), xsink);
        h->setKeyValue("inner", inner.getEnforcedDomains(), xsink);
        int64 dom = create_class("UncontrolledEnfDyn", arg_str(args, 0), xsink);
        h->setKeyValue("class_enforced", dom, xsink);
    }
    // a module that declared nothing
    {
        ExceptionSink none;
        QoreModuleEnforcementScope inner("uncontrolledprobe", &none);
        h->setKeyValue("none_err", new QoreStringNode(take_err(none)), xsink);
    }
    return h.release();
}

QoreValue f_unscopedClassEnforced(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return create_class("UncontrolledEnfDyn", arg_str(args, 0), xsink);
}

//! loads a user module in a QoreModuleEnforcementScope of the module: the classes that the user module's code creates
//! (in its own module context) do not take the declaration
QoreValue f_scopeLoadModule(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreModuleEnforcementScope scope("uncontrolledenforce", xsink);
    if (*xsink) {
        return QoreValue();
    }
    // a class created in the scope itself takes the declaration
    int64 own = create_class("UncontrolledEnfDyn", arg_str(args, 1),
        xsink);
    if (*xsink) {
        return QoreValue();
    }
    if (ModuleManager::runTimeLoadModule(arg_str(args, 0),
            getProgram(), xsink)) {
        return QoreValue();
    }
    return own;
}

QoreValue f_commandCount(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return uc_count.load();
}

void uncontrolledenforce_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    {
        ExceptionSink invalid;
        invalid_rc = qore_module_declare_enforced_domains(QDOM_PROCESS, &invalid);
        invalid_err = take_err(invalid);
    }
    declare_rc = qore_module_declare_enforced_domains(QDOM_FILESYSTEM | QDOM_NETWORK, &xsink);
    if (xsink) {
        return;
    }
    {
        ExceptionSink twice;
        twice_rc = qore_module_declare_enforced_domains(QDOM_FILESYSTEM, &twice);
        twice_err = take_err(twice);
    }

    QoreNamespace* ns = &EnforceNs;
    QoreClass* probe = new QoreClass("EnfProbe", "Qore::UncontrolledEnforce", QDOM_UNCONTROLLED_API);
    CID_ENFPROBE = probe->getID();
    probe->addConstructor(nullptr, EnfProbe_constructor, Public, QCF_NO_FLAGS, QDOM_UNCONTROLLED_API);
    probe->addMethod(nullptr, "value", EnfProbe_value, Public, QCF_NO_FLAGS, QDOM_UNCONTROLLED_API, bigIntTypeInfo);
    ns->addSystemClass(probe);

    ns->addBuiltinVariant(nullptr, "enfCall", f_enfCall, QCF_NO_FLAGS, QDOM_UNCONTROLLED_API, bigIntTypeInfo);
    ns->addBuiltinVariant(nullptr, "initResults", f_initResults, QCF_NO_FLAGS, QDOM_DEFAULT, hashTypeInfo);
    ns->addBuiltinVariant(nullptr, "scopeClass", f_scopeClass, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 1,
        stringTypeInfo, QORE_PARAM_NO_ARG, "a1");
    ns->addBuiltinVariant(nullptr, "scopeUnknown", f_scopeUnknown, QCF_NO_FLAGS, QDOM_DEFAULT, hashTypeInfo, 1,
        stringTypeInfo, QORE_PARAM_NO_ARG, "a2");
    ns->addBuiltinVariant(nullptr, "unscopedClassEnforced", f_unscopedClassEnforced, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, stringTypeInfo, QORE_PARAM_NO_ARG, "a3");
    ns->addBuiltinVariant(nullptr, "commandCount", f_commandCount, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    ns->addBuiltinVariant(nullptr, "scopeLoadModule", f_scopeLoadModule, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 2,
        stringTypeInfo, QORE_PARAM_NO_ARG, "a4", stringTypeInfo, QORE_PARAM_NO_ARG, "a5");
}

void uncontrolledenforce_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    qns->addNamespace(EnforceNs.copy());
}

void uncontrolledenforce_module_parse_cmd(const QoreString& cmd, ExceptionSink* xsink) {
    const QoreModuleCommandContext* ctx = QoreModuleCommandContext::get();
    assert(ctx);
    if (!ctx) {
        xsink->raiseException("UNCONTROLLEDENFORCE-COMMAND-ERROR", "no module command context");
        return;
    }
    if (cmd == "uc") {
        if (ctx->check(QoreParseOptions(PO_NO_UNCONTROLLED_APIS), false, "UNCONTROLLEDENFORCE-COMMAND-ERROR",
                "run an uncontrolled command", xsink)) {
            return;
        }
        ++uc_count;
        return;
    }
    if (cmd == "nested") {
        // a command that this handler issues to the probe module, which enforces nothing, for the same issuer
        MM.issueRuntimeCmd("uncontrolledprobe", getProgram(), QoreString("uc"), xsink);
        return;
    }
    if (cmd == "nested-barrier") {
        // the same, inside a policy barrier: the thread's walk does not find the issuer's sandbox there, only the
        // context of the outer command keeps its classes
        QoreSandboxPolicyBarrierHelper barrier;
        MM.issueRuntimeCmd("uncontrolledprobe", getProgram(), QoreString("uc"), xsink);
        return;
    }
    xsink->raiseException("UNCONTROLLEDENFORCE-COMMAND-ERROR", "unknown command '%s'", cmd.c_str());
}

void uncontrolledenforce_module_delete() {
}
}

extern "C" DLLEXPORT void uncontrolledenforce_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "uncontrolledenforce";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "test module that declares the restriction classes that its runtime enforces";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = uncontrolledenforce_module_init;
    mod_info.ns_init = uncontrolledenforce_module_ns_init;
    mod_info.del = uncontrolledenforce_module_delete;
    mod_info.parse_cmd = uncontrolledenforce_module_parse_cmd;
    mod_info.cmd_caller_aware = true;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}
