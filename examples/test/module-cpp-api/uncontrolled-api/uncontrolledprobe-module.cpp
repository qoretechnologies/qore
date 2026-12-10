/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file uncontrolledprobe-module.cpp a test binary module with builtins of the uncontrolled-API functional domain

    Test scaffolding for the run-time refusal of uncontrolled APIs to code that a sandbox governs (qore#5741): the core
    has no builtin class of the domain (QDOM_UNCONTROLLED_API) that %Qore code can inherit, so this module provides one,
    the way the jni and python modules provide Java and Python classes.  It is built into the build tree and never
    installed.

    The module has, in the namespace \c UncontrolledProbe:
    - the class \c SideEffect (no restricted domain): its constructor counts the objects created (\c count()), which
      makes a default argument expression that creates one (<tt>new SideEffect()</tt>) visible when it is evaluated;
      \c probeDestructors() counts the runs of the destructor of \c Probe
    - the class \c Probe, of the uncontrolled-API domain: a constructor, \c value() (returns 42),
      <tt>withDefault(SideEffect s = new SideEffect())</tt> (returns 1), the static
      <tt>staticWithDefault(SideEffect s = new SideEffect())</tt> (returns 2), and a destructor
    - the function <tt>call(SideEffect s = new SideEffect())</tt> of the uncontrolled-API domain (returns 3)
    - the function <tt>callNamed(SideEffect s)</tt> of the uncontrolled-API domain (returns 3), which can be called
      with named arguments (QCF_NAMED_ARGS)
    - the classes \c FieldProbe, of the uncontrolled-API domain, \c FsFieldProbe, of the filesystem domain, and
      \c InfoFieldProbe, of the external-information domain, whose builtin code serves member accesses, as the
      fields of the Java classes of the jni module are (qore#8026): the declared member \c field (int) held in
      external storage (QoreClass::addBuiltinMemberWithAccessors()), a member write gate for undeclared members
      (QoreClass::setMemberWriteGate()) and the static variable \c sfield (int) held in external storage
      (QoreClass::addBuiltinStaticVarWithAccessors()); <tt>SideEffect::fieldCalls()</tt> returns the number of calls
      of that code, of all of these classes; the builtin class \c FieldProbeChild inherits \c FieldProbe
      and so its member, write gate and domain
    - a class handler of the namespace (QoreNamespace::setClassHandler(); set by the module command
      \c class-handler) that creates a class whose name starts with
      \c Handled when code names it (with the static method \c f() of the uncontrolled-API domain, which returns 1),
      as the jni module creates a Java class, which runs the class's static initializers; it refuses the lookup as the
      jni module does to a Program whose code may not use uncontrolled APIs, judged by the Program's parse options
      and own sandbox, the sandbox of the code that created it or added code to it
      (qore_program_get_creator_sandbox()) and the governing sandbox (qore_sandbox_allows_uncontrolled_apis());
      <tt>SideEffect::handlerCreations()</tt> returns the number of classes it created and
      <tt>SideEffect::handlerSeen()</tt> what the last lookup saw (\c HandlerSeen; -1 after
      <tt>SideEffect::resetHandlerSeen()</tt> until a lookup is made; qore#8243)
    - the function <tt>judge(Program p)</tt>, which returns what a lookup of the class handler in \c p would see in the
      calling thread (\c HandlerSeen), and <tt>parseFile(Program p, string path)</tt>, which parses a file in \c p
      with QoreProgram::parseFile(); <tt>setShared(*Program p)</tt> keeps a Program (or releases it with no
      argument) that <tt>getShared()</tt> returns to code of any Program (qore#8243)

    For the restriction classes of uncontrolled APIs (qore#7832; see uncontrolled-api-restriction-classes.qtest):
    - \c Probe enforces no class (the module declares none); the class \c FsProbe of the domain enforces
      \c FILESYSTEM (QoreClass::setEnforcedDomains()): \c value() returns 43
    - \c initResults(): what the checks of the module's init function found
    - \c dynamicClass(name, enforced): creates the class of the domain \c UncontrolledDyn::<name> in the current
      Program at run time, with QoreBuiltinClass(QoreProgram*, ...) (enforced < 0: the default)
    - \c declareNow(dom): calls qore_module_declare_enforced_domains() outside the init function
    - \c callerRestrictions(enforced), \c refusedOptions(), \c programRefuses(), \c callerClasses(),
      \c classRefused(path), \c classEnforced(path): the module API of qore#7832
    - the class \c Snapshot: a QoreCallerRestrictionSnapshot of the code that creates it
    - \c foreignThread(): a snapshot and the caller's classes on a thread that Qore does not know
    - \c parseInCurrentProgram(code, func): parses code in the current Program and calls its function \c func
    - the module commands \c uc (refused by \c PO_NO_UNCONTROLLED_APIS, counted otherwise), \c snapshot (records
      the classes of a snapshot of the issuer) and \c snapshot-thread (the same on a thread that Qore does not know);
      \c commandResults()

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
#include <cstring>
#include <string>
#include <system_error>
#include <thread>

namespace {
//! the number of SideEffect objects created
std::atomic<int64> side_effects{0};
//! the number of runs of the destructor of Probe
std::atomic<int64> probe_destructors{0};
//! the number of calls of the member accessors, member write gates and static variable accessors of the field probes
std::atomic<int64> field_calls{0};

//! the number of classes that the class handler created
std::atomic<int64> handler_creations{0};
//! what the last lookup of the class handler saw: a combination of HandlerSeen values
std::atomic<int64> handler_seen{0};

//! what a lookup of the class handler saw
enum HandlerSeen : int64 {
    //! the sandbox of the code that created the Program or added code to it does not trust its code
    //! (qore_program_get_creator_sandbox())
    HS_CREATOR = 1,
    //! the governing sandbox does not allow uncontrolled APIs
    HS_GOVERNING = 2,
    //! the Program has PO_NO_UNCONTROLLED_APIS or a sandbox of its own that does not trust its code
    HS_PROGRAM = 4,
    //! the policy manager of the sandbox of the code that created the Program or added code to it does not trust its
    //! code (the policy manager that qore_program_get_creator_sandbox() returns)
    HS_CREATOR_POLICY = 8,
};

qore_classid_t CID_SIDEEFFECT;
qore_classid_t CID_PROBE;
qore_classid_t CID_FSPROBE;
qore_classid_t CID_SNAPSHOT;

//! the results of the checks of the module's init function (qore#7832)
int fs_set_before_publish = 99;
int fs_set_after_publish = 99;
int probe_set_invalid = 99;
std::string late_declare_err;

//! the module commands that were allowed, and the classes of the last snapshot of an issuer
std::atomic<int64> uc_count{0};
std::atomic<int64> snapshot_classes{-1};
std::atomic<int64> snapshot_sandboxed{-1};

//! the private data of a FieldProbe, FsFieldProbe or InfoFieldProbe object: the external storage of its members
class FieldProbeData : public AbstractPrivateData {
public:
    FieldProbeData() = default;

    //! the value of the declared member \c field
    std::atomic<int64> field{1};
    //! the last value that the write gate stored, as an integer
    std::atomic<int64> gated{0};

protected:
    virtual ~FieldProbeData() = default;
};

//! the external storage of the static variable \c sfield of a field probe class
struct StaticFieldProbeVar {
    std::atomic<int64> value{2};
};

//! the storage of FieldProbe::sfield, FsFieldProbe::sfield and InfoFieldProbe::sfield; live as long as the process,
//! as the classes can be destroyed after the module's static objects at exit
StaticFieldProbeVar* const uncontrolled_sfield = new StaticFieldProbeVar;
StaticFieldProbeVar* const fs_sfield = new StaticFieldProbeVar;
StaticFieldProbeVar* const info_sfield = new StaticFieldProbeVar;

QoreValue field_probe_get(QoreObject* self, AbstractPrivateData* data, const char* member, const void* ptr,
        ExceptionSink* xsink) {
    ++field_calls;
    return static_cast<FieldProbeData*>(data)->field.load();
}

void field_probe_set(QoreObject* self, AbstractPrivateData* data, const char* member, const void* ptr,
        QoreValue value, ExceptionSink* xsink) {
    ++field_calls;
    static_cast<FieldProbeData*>(data)->field = value.getAsBigInt();
}

QoreValue field_probe_write_gate(QoreObject* self, AbstractPrivateData* data, const char* member, QoreValue value,
        QoreMemberWriteOp operation, ExceptionSink* xsink) {
    ++field_calls;
    auto* probe = static_cast<FieldProbeData*>(data);
    if (operation == QoreMemberWriteOp::Assign) {
        probe->gated = value.getAsBigInt();
        return QoreValue();
    }
    return probe->gated.exchange(0);
}

QoreValue static_field_probe_get(const QoreClass& cls, const void* ptr, ExceptionSink* xsink) {
    ++field_calls;
    return static_cast<const StaticFieldProbeVar*>(ptr)->value.load();
}

void static_field_probe_set(const QoreClass& cls, const void* ptr, QoreValue val, ExceptionSink* xsink) {
    ++field_calls;
    // the accessor takes ownership of the value
    ValueHolder holder(val, xsink);
    const_cast<StaticFieldProbeVar*>(static_cast<const StaticFieldProbeVar*>(ptr))->value = holder->getAsBigInt();
}

void FieldProbe_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    self->setPrivate(method.getClass()->getID(), new FieldProbeData);
}

void FieldProbe_destructor(const QoreClass& thisclass, const void* ptr, QoreObject* self,
        AbstractPrivateData* private_data, RuntimeConfig& rc, ExceptionSink* xsink) {
    private_data->deref(xsink);
}

QoreValue SideEffect_fieldCalls(const QoreMethod& method, const void* ptr, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    return field_calls.load();
}

//! returns the full path of the class of the module with the given name, which the QoreClass constructor takes: a
//! compiled module that inherits the class refers to it by this path (qore#8643)
std::string probe_class_path(const char* name) {
    return std::string("::Qore::UncontrolledProbe::") + name;
}

//! creates a field probe class of the functional domain \a domain
QoreClass* make_field_probe_class(const char* name, int64 domain, StaticFieldProbeVar* sfield) {
    QoreClass* cls = new QoreClass(name, probe_class_path(name).c_str(), domain);
    cls->addConstructor(nullptr, FieldProbe_constructor, Public, QCF_NO_FLAGS, domain);
    cls->setDestructor(nullptr, FieldProbe_destructor);
    cls->addBuiltinMemberWithAccessors("field", Public, bigIntTypeInfo, field_probe_get, field_probe_set);
    cls->setMemberWriteGate(field_probe_write_gate);
    cls->addBuiltinStaticVarWithAccessors("sfield", Public, bigIntTypeInfo, static_field_probe_get,
        static_field_probe_set, sfield);
    return cls;
}

//! the namespace of the module, copied into each Program that loads it
QoreNamespace ProbeNs("UncontrolledProbe");

//! the private data of a Probe object
class ProbeData : public AbstractPrivateData {
public:
    ProbeData() = default;

    //! the value that Probe::value() returns
    const int64 value = 42;

protected:
    virtual ~ProbeData() = default;
};

void SideEffect_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    ++side_effects;
}

QoreValue SideEffect_count(const QoreMethod& method, const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    return side_effects.load();
}

QoreValue SideEffect_handlerCreations(const QoreMethod& method, const void* ptr, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    return handler_creations.load();
}

QoreValue SideEffect_handlerSeen(const QoreMethod& method, const void* ptr, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    return handler_seen.load();
}

QoreValue SideEffect_resetHandlerSeen(const QoreMethod& method, const void* ptr, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    handler_seen = -1;
    return QoreValue();
}

QoreValue Handled_f(const QoreMethod& method, const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    return 1;
}

//! true if the manager does not trust the code that it governs with uncontrolled APIs
bool manager_refuses(const QoreSandboxManager* mgr) {
    return mgr && !mgr->trustsUncontrolledApis();
}

//! what the code of the Program may not use uncontrolled APIs by, as the jni module judges it before it loads a class
int64 handler_judge(QoreProgram* pgm) {
    int64 seen = 0;
    if (pgm->getParseOptions64() & PO_NO_UNCONTROLLED_APIS) {
        seen |= HS_PROGRAM;
    } else {
        QoreSandboxManagerHelper own(pgm);
        if (manager_refuses(own.get())) {
            seen |= HS_PROGRAM;
        }
    }
    QoreSandboxManager* policy = nullptr;
    SimpleRefHolder<QoreSandboxManager> creator(qore_program_get_creator_sandbox(pgm, &policy));
    SimpleRefHolder<QoreSandboxManager> creator_policy(policy);
    if (manager_refuses(*creator)) {
        seen |= HS_CREATOR;
    }
    if (manager_refuses(*creator_policy)) {
        seen |= HS_CREATOR_POLICY;
    }
    if (!qore_sandbox_allows_uncontrolled_apis(QoreSandboxManagerHelper::All)) {
        seen |= HS_GOVERNING;
    }
    return seen;
}

//! creates a class whose name starts with "Handled" when code names it, unless the code may not use uncontrolled APIs
QoreClass* probe_class_handler(QoreNamespace* ns, const char* cname) {
    if (strncmp(cname, "Handled", 7)) {
        return nullptr;
    }
    QoreProgram* pgm = ns->getProgram();
    assert(pgm);
    int64 seen = handler_judge(pgm);
    handler_seen = seen;
    if (seen) {
        return nullptr;
    }
    ++handler_creations;
    // the full path of the class, which the QoreClass constructor takes
    std::string path = ns->getPath(true) + "::" + cname;
    // deleted if the method cannot be added; the namespace takes it over unconditionally
    QoreClassHolder qc(new QoreClass(cname, path.c_str(), QDOM_UNCONTROLLED_API));
    static_cast<QoreClass*>(qc)->addStaticMethod(nullptr, "f", Handled_f, Public, QCF_NO_FLAGS,
        QDOM_UNCONTROLLED_API, bigIntTypeInfo);
    QoreClass* rv = qc.release();
    ns->addSystemClass(rv);
    return rv;
}

//! the Program object that setShared() keeps (referenced), or nullptr; set and read by the test's own thread
QoreObject* shared_program = nullptr;

QoreValue f_setShared(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreObject* obj = get_param_value(args, 0).get<QoreObject>();
    if (obj) {
        obj->ref();
    }
    QoreObject* old = shared_program;
    shared_program = obj;
    if (old) {
        old->deref(xsink);
    }
    return QoreValue();
}

QoreValue f_getShared(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    if (!shared_program) {
        return QoreValue();
    }
    shared_program->ref();
    return shared_program;
}

//! returns the Program of a Program object argument (referenced), or nullptr with an exception
QoreProgram* program_arg(const QoreListNode* args, ExceptionSink* xsink) {
    QoreObject* obj = args->retrieveEntry(0).get<QoreObject>();
    return reinterpret_cast<QoreProgram*>(obj->getReferencedPrivateData(CID_PROGRAM, xsink));
}

QoreValue f_judge(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    ReferenceHolder<QoreProgram> pgm(program_arg(args, xsink), xsink);
    if (!pgm) {
        return QoreValue();
    }
    return handler_judge(*pgm);
}

QoreValue f_parseFile(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    ReferenceHolder<QoreProgram> pgm(program_arg(args, xsink), xsink);
    if (!pgm) {
        return QoreValue();
    }
    const QoreStringNode* path = args->retrieveEntry(1).get<const QoreStringNode>();
    pgm->parseFile(path->c_str(), xsink);
    return QoreValue();
}

QoreValue SideEffect_probeDestructors(const QoreMethod& method, const void* ptr, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    return probe_destructors.load();
}

void Probe_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    self->setPrivate(CID_PROBE, new ProbeData);
}

void Probe_destructor(const QoreClass& thisclass, const void* ptr, QoreObject* self, AbstractPrivateData* private_data,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    ++probe_destructors;
    private_data->deref(xsink);
}

QoreValue Probe_value(const QoreMethod& method, const void* ptr, QoreObject* self, AbstractPrivateData* private_data,
        const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    assert(private_data);
    return static_cast<ProbeData*>(private_data)->value;
}

QoreValue Probe_withDefault(const QoreMethod& method, const void* ptr, QoreObject* self,
        AbstractPrivateData* private_data, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return 1;
}

QoreValue Probe_staticWithDefault(const QoreMethod& method, const void* ptr, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    return 2;
}

QoreValue f_call(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return 3;
}

QoreValue FsProbe_value(const QoreMethod& method, const void* ptr, QoreObject* self, AbstractPrivateData* private_data,
        const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return 43;
}

void FsProbe_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    self->setPrivate(CID_FSPROBE, new ProbeData);
}

QoreValue f_initResults(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    h->setKeyValue("fs_set_before_publish", fs_set_before_publish, xsink);
    h->setKeyValue("fs_set_after_publish", fs_set_after_publish, xsink);
    h->setKeyValue("probe_set_invalid", probe_set_invalid, xsink);
    h->setKeyValue("late_declare_err", new QoreStringNode(late_declare_err), xsink);
    return h.release();
}

QoreValue f_declareNow(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return qore_module_declare_enforced_domains(HARD_QORE_VALUE_INT(args, 0), xsink);
}

void Dyn_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    self->setPrivate(method.getClass()->getID(), new AbstractPrivateData);
}

QoreValue Dyn_value(const QoreMethod& method, const void* ptr, QoreObject* self, AbstractPrivateData* private_data,
        const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return 44;
}

//! creates a class of the uncontrolled-API domain in the current Program at run time, as module-jni creates the
//! classes of Java classes
QoreValue f_dynamicClass(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    const QoreStringNode* name = get_hard_value_param(args, 0).get<const QoreStringNode>();
    int64 enforced = HARD_QORE_VALUE_INT(args, 1);
    QoreProgram* pgm = getProgram();
    assert(pgm);
    QoreNamespace* ns = pgm->getRootNS()->findCreateNamespacePathAll("UncontrolledDyn");
    if (ns->findLocalClass(name->c_str())) {
        xsink->raiseException("UNCONTROLLEDPROBE-ERROR", "class '%s' exists", name->c_str());
        return QoreValue();
    }
    // the path of the class, with its name
    std::string path = ns->getPath() + "::" + name->c_str();
    QoreClass* qc = new QoreBuiltinClass(pgm, name->c_str(), path.c_str(), QDOM_UNCONTROLLED_API);
    int64 stamped = qc->getEnforcedDomains();
    int set_rc = enforced >= 0 ? qc->setEnforcedDomains(enforced) : 0;
    qc->addConstructor(nullptr, Dyn_constructor, Public, QCF_NO_FLAGS, QDOM_UNCONTROLLED_API);
    qc->addMethod(nullptr, "value", Dyn_value, Public, QCF_NO_FLAGS, QDOM_UNCONTROLLED_API, bigIntTypeInfo);
    ns->addSystemClass(qc);
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    h->setKeyValue("stamped", stamped, xsink);
    h->setKeyValue("set", set_rc, xsink);
    h->setKeyValue("enforced", qc->getEnforcedDomains(), xsink);
    // a class in a namespace cannot be changed
    h->setKeyValue("set_after_publish", qc->setEnforcedDomains(0), xsink);
    h->setKeyValue("enforced_after", qc->getEnforcedDomains(), xsink);
    return h.release();
}

QoreValue f_callerRestrictions(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    int64 enforced = HARD_QORE_VALUE_INT(args, 0);
    QoreModuleCommandRestrictions r = enforced < 0 ? QoreModuleCommandRestrictions::getCallerRestrictions()
        : QoreModuleCommandRestrictions::getCallerRestrictions(enforced);
    return r.hasAny(QoreParseOptions(PO_NO_UNCONTROLLED_APIS));
}

QoreValue f_refusedOptions(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return qore_uncontrolled_api_refused_options(HARD_QORE_VALUE_INT(args, 0), HARD_QORE_VALUE_INT(args, 1));
}

QoreValue f_programRefuses(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return qore_program_refuses_uncontrolled_apis(getProgram(), HARD_QORE_VALUE_INT(args, 0));
}

QoreValue f_programRefusesNull(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return qore_program_refuses_uncontrolled_apis(nullptr, 0);
}

QoreValue f_callerClasses(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return qore_caller_uncontrolled_api_restricted_classes();
}

//! returns the class with the given path in the current Program, or raises an exception
const QoreClass* find_class(const QoreListNode* args, ExceptionSink* xsink) {
    const QoreStringNode* path = get_hard_value_param(args, 0).get<const QoreStringNode>();
    const QoreClass* qc = getProgram()->findClass(path->c_str(), xsink);
    if (!qc && !*xsink) {
        xsink->raiseException("UNCONTROLLEDPROBE-ERROR", "class '%s' not found", path->c_str());
    }
    return qc;
}

QoreValue f_classRefused(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    const QoreClass* qc = find_class(args, xsink);
    return qc ? QoreValue(qore_class_uncontrolled_api_refused_classes(*qc)) : QoreValue();
}

QoreValue f_classEnforced(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    const QoreClass* qc = find_class(args, xsink);
    return qc ? QoreValue(qc->getEnforcedDomains()) : QoreValue();
}

QoreValue f_moduleEnforced(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return qore_module_get_enforced_domains(get_hard_value_param(args, 0).get<const QoreStringNode>()->c_str());
}

QoreValue f_commandResults(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    h->setKeyValue("count", uc_count.load(), xsink);
    h->setKeyValue("snapshot_classes", snapshot_classes.load(), xsink);
    h->setKeyValue("snapshot_sandboxed", snapshot_sandboxed.load(), xsink);
    return h.release();
}

//! the private data of a Snapshot object: a snapshot of the code that created it
class SnapshotData : public AbstractPrivateData {
public:
    QoreCallerRestrictionSnapshot snapshot;

protected:
    virtual ~SnapshotData() = default;
};

void Snapshot_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    self->setPrivate(CID_SNAPSHOT, new SnapshotData);
}

const QoreCallerRestrictionSnapshot& get_snapshot(AbstractPrivateData* private_data) {
    assert(private_data);
    return static_cast<SnapshotData*>(private_data)->snapshot;
}

QoreValue Snapshot_restricts(const QoreMethod& method, const void* ptr, QoreObject* self,
        AbstractPrivateData* private_data, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return get_snapshot(private_data).restricts(HARD_QORE_VALUE_INT(args, 0));
}

QoreValue Snapshot_classes(const QoreMethod& method, const void* ptr, QoreObject* self,
        AbstractPrivateData* private_data, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    const QoreCallerRestrictionSnapshot& s = get_snapshot(private_data);
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    h->setKeyValue("code", s.getCodeRestrictedDomains(), xsink);
    h->setKeyValue("caller", s.getCallerRestrictedDomains(), xsink);
    h->setKeyValue("lent_to", s.getLentToRestrictedDomains(), xsink);
    h->setKeyValue("all", s.getRestrictedClasses(), xsink);
    h->setKeyValue("sandboxed", s.isSandboxed(), xsink);
    h->setKeyValue("capture", s.getSandboxCapture() != nullptr, xsink);
    // a copy shares the state
    QoreCallerRestrictionSnapshot copy(s);
    h->setKeyValue("copy_all", copy.getRestrictedClasses(), xsink);
    return h.release();
}

QoreValue Snapshot_checkFile(const QoreMethod& method, const void* ptr, QoreObject* self,
        AbstractPrivateData* private_data, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return get_snapshot(private_data).checkFilesystemAccess(
        get_hard_value_param(args, 0).get<const QoreStringNode>()->c_str(), QSEC_READ, xsink);
}

QoreValue Snapshot_checkProcess(const QoreMethod& method, const void* ptr, QoreObject* self,
        AbstractPrivateData* private_data, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return get_snapshot(private_data).checkProcess(HARD_QORE_VALUE_INT(args, 0), "start a process", xsink);
}

//! calls allowsProcess() on a thread that Qore does not know
QoreValue Snapshot_allowsProcessOnThread(const QoreMethod& method, const void* ptr, QoreObject* self,
        AbstractPrivateData* private_data, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    // the thread uses a copy, which it can use after the object is gone
    QoreCallerRestrictionSnapshot copy(get_snapshot(private_data));
    int64 dom = HARD_QORE_VALUE_INT(args, 0);
    bool allowed = false;
    bool restricts = false;
    std::string reason;
    std::thread t([&]() {
        allowed = copy.allowsProcess(dom, &reason);
        restricts = copy.restricts(QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS);
    });
    t.join();
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    h->setKeyValue("allowed", allowed, xsink);
    h->setKeyValue("restricts", restricts, xsink);
    h->setKeyValue("reason", new QoreStringNode(reason), xsink);
    return h.release();
}

//! parses code in the current Program and calls a function of it, as a template engine of a binary module parses
//! the code that it is given in the Program of the code that calls it
QoreValue f_parseInCurrentProgram(const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    QoreProgram* pgm = getProgram();
    assert(pgm);
    // added to the code that the Program has (a Program can be parsed with parse() only once)
    pgm->parsePending(get_hard_value_param(args, 0).get<const QoreStringNode>()->c_str(), "uncontrolled-parse", xsink);
    if (*xsink) {
        return QoreValue();
    }
    pgm->parseCommit(xsink);
    if (*xsink) {
        return QoreValue();
    }
    return pgm->callFunction(get_hard_value_param(args, 1).get<const QoreStringNode>()->c_str(), nullptr, xsink);
}

//! returns qore_sandbox_refuses_uncontrolled_api_classes() for the Policy purpose
QoreValue f_sandboxRefuses(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return qore_sandbox_refuses_uncontrolled_api_classes(HARD_QORE_VALUE_INT(args, 0),
        QoreSandboxManagerHelper::Policy);
}

//! takes a snapshot and asks for the caller's classes on a thread that Qore does not know: every class (fail closed)
QoreValue f_foreignThread(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    int64 classes = -1;
    int64 caller = -1;
    bool sandboxed = false;
    try {
        std::thread t([&]() {
            QoreCallerRestrictionSnapshot s;
            classes = s.getRestrictedClasses();
            sandboxed = s.isSandboxed();
            caller = qore_caller_uncontrolled_api_restricted_classes();
        });
        t.join();
    } catch (const std::system_error& e) {
        xsink->raiseException("UNCONTROLLEDPROBE-THREAD-ERROR", "cannot start a thread: %s", e.what());
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    h->setKeyValue("snapshot", classes, xsink);
    h->setKeyValue("sandboxed", sandboxed, xsink);
    h->setKeyValue("caller", caller, xsink);
    return h.release();
}

//! returns qore_sandbox_refuses_uncontrolled_api_classes() for the Policy purpose on a thread that Qore does not know
QoreValue f_sandboxRefusesOnForeignThread(const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    const int64 enforced = HARD_QORE_VALUE_INT(args, 0);
    bool refuses = false;
    try {
        std::thread t([&]() {
            refuses = qore_sandbox_refuses_uncontrolled_api_classes(enforced, QoreSandboxManagerHelper::Policy);
        });
        t.join();
    } catch (const std::system_error& e) {
        xsink->raiseException("UNCONTROLLEDPROBE-THREAD-ERROR", "cannot start a thread: %s", e.what());
        return QoreValue();
    }
    return refuses;
}

void uncontrolledprobe_module_parse_cmd(const QoreString& cmd, ExceptionSink* xsink) {
    const QoreModuleCommandContext* ctx = QoreModuleCommandContext::get();
    assert(ctx);
    if (!ctx) {
        xsink->raiseException("UNCONTROLLEDPROBE-COMMAND-ERROR", "no module command context");
        return;
    }
    if (cmd == "uc") {
        // an uncontrolled operation: refused to an issuer restricted with PO_NO_UNCONTROLLED_APIS, as module-jni's and
        // module-python's handlers refuse theirs
        if (ctx->check(QoreParseOptions(PO_NO_UNCONTROLLED_APIS), false, "UNCONTROLLEDPROBE-COMMAND-ERROR",
                "run an uncontrolled command", xsink)) {
            return;
        }
        ++uc_count;
        return;
    }
    if (cmd == "snapshot") {
        QoreCallerRestrictionSnapshot s(*ctx);
        snapshot_classes = s.getRestrictedClasses();
        snapshot_sandboxed = s.isSandboxed() ? 1 : 0;
        return;
    }
    if (cmd == "snapshot-thread") {
        // a snapshot of the issuer taken on a thread that Qore does not know: every class (fail closed)
        int64 classes = -1;
        bool sandboxed = false;
        std::thread t([&]() {
            QoreCallerRestrictionSnapshot s(*ctx);
            classes = s.getRestrictedClasses();
            sandboxed = s.isSandboxed();
        });
        t.join();
        snapshot_classes = classes;
        snapshot_sandboxed = sandboxed ? 1 : 0;
        return;
    }
    if (cmd == "class-handler") {
        // the module command "class-handler" sets the class handler of the namespace of the current Program, as the
        // jni module sets its handler when a package is imported; the namespace is attached to the root namespace
        // then; it changes the target Program's name resolution, so it is refused to restricted issuers, as %Qore
        // refuses the commands of a module that does not judge its callers
        if (ctx->isRestricted()) {
            xsink->raiseException("UNCONTROLLEDPROBE-COMMAND-ERROR", "restricted code may not set the class handler");
            return;
        }
        QoreNamespace* qns = getProgram()->getQoreNS();
        QoreNamespace* pns = qns ? qns->findLocalNamespace("UncontrolledProbe") : nullptr;
        if (!pns) {
            xsink->raiseException("UNCONTROLLEDPROBE-COMMAND-ERROR",
                "the UncontrolledProbe namespace is not attached");
            return;
        }
        pns->setClassHandler(probe_class_handler);
        return;
    }
    xsink->raiseException("UNCONTROLLEDPROBE-COMMAND-ERROR", "unknown command '%s'", cmd.c_str());
}

//! returns the default argument list with one argument: an expression that creates a SideEffect object
arg_vec_t side_effect_default(const QoreClass& side_effect) {
    arg_vec_t defaults;
    defaults.push_back(QoreValue(side_effect.getNewObjectExpression()));
    return defaults;
}

void uncontrolledprobe_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    // the module's classes are created once; each Program gets a copy of the namespace
    QoreNamespace* ns = &ProbeNs;

    QoreClass* side_effect = new QoreClass("SideEffect", probe_class_path("SideEffect").c_str());
    CID_SIDEEFFECT = side_effect->getID();
    side_effect->addConstructor(nullptr, SideEffect_constructor);
    side_effect->addStaticMethod(nullptr, "count", SideEffect_count, Public, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo);
    side_effect->addStaticMethod(nullptr, "probeDestructors", SideEffect_probeDestructors, Public, QCF_NO_FLAGS,
        QDOM_DEFAULT, bigIntTypeInfo);
    side_effect->addStaticMethod(nullptr, "fieldCalls", SideEffect_fieldCalls, Public, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo);
    side_effect->addStaticMethod(nullptr, "handlerCreations", SideEffect_handlerCreations, Public, QCF_NO_FLAGS,
        QDOM_DEFAULT, bigIntTypeInfo);
    side_effect->addStaticMethod(nullptr, "handlerSeen", SideEffect_handlerSeen, Public, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo);
    side_effect->addStaticMethod(nullptr, "resetHandlerSeen", SideEffect_resetHandlerSeen, Public, QCF_NO_FLAGS,
        QDOM_DEFAULT, nothingTypeInfo);
    ns->addSystemClass(side_effect);

    QoreClass* field_probe = make_field_probe_class("FieldProbe", QDOM_UNCONTROLLED_API, uncontrolled_sfield);
    ns->addSystemClass(field_probe);
    // a builtin subclass that inherits the member, the write gate and the domain of FieldProbe
    QoreClass* field_probe_child = new QoreClass("FieldProbeChild", probe_class_path("FieldProbeChild").c_str());
    field_probe_child->addBuiltinBaseClass(field_probe);
    ns->addSystemClass(field_probe_child);
    QoreClass* fs_field_probe = make_field_probe_class("FsFieldProbe", QDOM_FILESYSTEM, fs_sfield);
    ns->addSystemClass(fs_field_probe);
    QoreClass* info_field_probe = make_field_probe_class("InfoFieldProbe", QDOM_EXTERNAL_INFO, info_sfield);
    ns->addSystemClass(info_field_probe);

    const type_vec_t side_effect_param = {side_effect->getTypeInfo()};
    const name_vec_t side_effect_name = {"s"};

    QoreClass* probe = new QoreClass("Probe", probe_class_path("Probe").c_str(), QDOM_UNCONTROLLED_API);
    CID_PROBE = probe->getID();
    probe->addConstructor(nullptr, Probe_constructor, Public, QCF_NO_FLAGS, QDOM_UNCONTROLLED_API);
    probe->setDestructor(nullptr, Probe_destructor);
    probe->addMethod(nullptr, "value", Probe_value, Public, QCF_NO_FLAGS, QDOM_UNCONTROLLED_API, bigIntTypeInfo);
    probe->addMethod(nullptr, "withDefault", Probe_withDefault, Public, QCF_NO_FLAGS, QDOM_UNCONTROLLED_API,
        bigIntTypeInfo, side_effect_param, side_effect_default(*side_effect), side_effect_name);
    probe->addStaticMethod(nullptr, "staticWithDefault", Probe_staticWithDefault, Public, QCF_NO_FLAGS,
        QDOM_UNCONTROLLED_API, bigIntTypeInfo, side_effect_param, side_effect_default(*side_effect),
        side_effect_name);
    ns->addSystemClass(probe);

    // the variadic parameters: the type, the default value (the variant takes over the reference) and the name
    QoreSimpleValue call_default(QoreValue(side_effect->getNewObjectExpression()));
    ns->addBuiltinVariant(nullptr, "call", f_call, QCF_NO_FLAGS, QDOM_UNCONTROLLED_API, bigIntTypeInfo, 1,
        side_effect->getTypeInfo(), call_default, "s");
    // the same function for calls with named arguments, which a variant opts in to (qore#7832)
    ns->addBuiltinVariant(nullptr, "callNamed", f_call, QCF_NAMED_ARGS, QDOM_UNCONTROLLED_API, bigIntTypeInfo, 1,
        side_effect->getTypeInfo(), QORE_PARAM_NO_ARG, "s");

    ns->addBuiltinVariant(nullptr, "judge", f_judge, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 1,
        objectTypeInfo, QORE_PARAM_NO_ARG, "p");
    ns->addBuiltinVariant(nullptr, "setShared", f_setShared, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo, 1,
        objectOrNothingTypeInfo, QORE_PARAM_NO_ARG, "p");
    ns->addBuiltinVariant(nullptr, "getShared", f_getShared, QCF_NO_FLAGS, QDOM_DEFAULT, objectOrNothingTypeInfo);
    ns->addBuiltinVariant(nullptr, "parseFile", f_parseFile, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo, 2,
        objectTypeInfo, QORE_PARAM_NO_ARG, "p", stringTypeInfo, QORE_PARAM_NO_ARG, "path");

    // qore#7832: a class whose runtime enforces the file-system restriction class, set before it is published
    QoreClass* fs_probe = new QoreClass("FsProbe", "Qore::UncontrolledProbe", QDOM_UNCONTROLLED_API);
    CID_FSPROBE = fs_probe->getID();
    probe_set_invalid = fs_probe->setEnforcedDomains(QDOM_PROCESS);
    fs_set_before_publish = fs_probe->setEnforcedDomains(QDOM_FILESYSTEM);
    fs_probe->addConstructor(nullptr, FsProbe_constructor, Public, QCF_NO_FLAGS, QDOM_UNCONTROLLED_API);
    fs_probe->addMethod(nullptr, "value", FsProbe_value, Public, QCF_NO_FLAGS, QDOM_UNCONTROLLED_API,
        bigIntTypeInfo);
    ns->addSystemClass(fs_probe);
    fs_set_after_publish = fs_probe->setEnforcedDomains(0);

    // the module has created builtins: it cannot declare classes any more
    {
        ExceptionSink late;
        qore_module_declare_enforced_domains(0, &late);
        if (late) {
            const QoreValue err = late.getExceptionErr();
            if (err.getType() == NT_STRING) {
                late_declare_err = err.get<const QoreStringNode>()->c_str();
            }
            late.clear();
        }
    }

    QoreClass* snapshot = new QoreClass("Snapshot", "Qore::UncontrolledProbe");
    CID_SNAPSHOT = snapshot->getID();
    snapshot->addConstructor(nullptr, Snapshot_constructor);
    const type_vec_t int_param = {bigIntTypeInfo};
    const type_vec_t string_param = {stringTypeInfo};
    snapshot->addMethod(nullptr, "restricts", Snapshot_restricts, Public, QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo,
        int_param);
    snapshot->addMethod(nullptr, "classes", Snapshot_classes, Public, QCF_NO_FLAGS, QDOM_DEFAULT, hashTypeInfo);
    snapshot->addMethod(nullptr, "checkFile", Snapshot_checkFile, Public, QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo,
        string_param);
    snapshot->addMethod(nullptr, "checkProcess", Snapshot_checkProcess, Public, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, int_param);
    snapshot->addMethod(nullptr, "allowsProcessOnThread", Snapshot_allowsProcessOnThread, Public, QCF_NO_FLAGS,
        QDOM_DEFAULT, hashTypeInfo, int_param);
    ns->addSystemClass(snapshot);

    ns->addBuiltinVariant(nullptr, "initResults", f_initResults, QCF_NO_FLAGS, QDOM_DEFAULT, hashTypeInfo);
    ns->addBuiltinVariant(nullptr, "declareNow", f_declareNow, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 1,
        bigIntTypeInfo, QORE_PARAM_NO_ARG, "a1");
    ns->addBuiltinVariant(nullptr, "dynamicClass", f_dynamicClass, QCF_NO_FLAGS, QDOM_DEFAULT, hashTypeInfo, 2,
        stringTypeInfo, QORE_PARAM_NO_ARG, "a2", bigIntTypeInfo, QORE_PARAM_NO_ARG, "a3");
    ns->addBuiltinVariant(nullptr, "callerRestrictions", f_callerRestrictions, QCF_NO_FLAGS, QDOM_DEFAULT,
        boolTypeInfo, 1, bigIntTypeInfo, QORE_PARAM_NO_ARG, "a4");
    ns->addBuiltinVariant(nullptr, "refusedOptions", f_refusedOptions, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 2,
        bigIntTypeInfo, QORE_PARAM_NO_ARG, "a5", bigIntTypeInfo, QORE_PARAM_NO_ARG, "a6");
    ns->addBuiltinVariant(nullptr, "programRefuses", f_programRefuses, QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo, 1,
        bigIntTypeInfo, QORE_PARAM_NO_ARG, "a7");
    ns->addBuiltinVariant(nullptr, "programRefusesNull", f_programRefusesNull, QCF_NO_FLAGS, QDOM_DEFAULT,
        boolTypeInfo);
    ns->addBuiltinVariant(nullptr, "callerClasses", f_callerClasses, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    ns->addBuiltinVariant(nullptr, "classRefused", f_classRefused, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 1,
        stringTypeInfo, QORE_PARAM_NO_ARG, "a8");
    ns->addBuiltinVariant(nullptr, "classEnforced", f_classEnforced, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 1,
        stringTypeInfo, QORE_PARAM_NO_ARG, "a9");
    ns->addBuiltinVariant(nullptr, "moduleEnforced", f_moduleEnforced, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 1,
        stringTypeInfo, QORE_PARAM_NO_ARG, "a10");
    ns->addBuiltinVariant(nullptr, "commandResults", f_commandResults, QCF_NO_FLAGS, QDOM_DEFAULT, hashTypeInfo);
    ns->addBuiltinVariant(nullptr, "foreignThread", f_foreignThread, QCF_NO_FLAGS, QDOM_DEFAULT, hashTypeInfo);
    ns->addBuiltinVariant(nullptr, "parseInCurrentProgram", f_parseInCurrentProgram, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoTypeInfo, 2, stringTypeInfo, QORE_PARAM_NO_ARG, "code", stringTypeInfo, QORE_PARAM_NO_ARG, "func");
    ns->addBuiltinVariant(nullptr, "sandboxRefuses", f_sandboxRefuses, QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo, 1,
        bigIntTypeInfo, QORE_PARAM_NO_ARG, "a11");
    ns->addBuiltinVariant(nullptr, "sandboxRefusesOnForeignThread", f_sandboxRefusesOnForeignThread, QCF_NO_FLAGS,
        QDOM_DEFAULT, boolTypeInfo, 1, bigIntTypeInfo, QORE_PARAM_NO_ARG, "enforced");
}

void uncontrolledprobe_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    qns->addNamespace(ProbeNs.copy());
}

void uncontrolledprobe_module_delete() {
}
}

extern "C" DLLEXPORT void uncontrolledprobe_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "uncontrolledprobe";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "test module with builtins of the uncontrolled-API functional domain";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = uncontrolledprobe_module_init;
    mod_info.ns_init = uncontrolledprobe_module_ns_init;
    mod_info.parse_cmd = uncontrolledprobe_module_parse_cmd;
    mod_info.del = uncontrolledprobe_module_delete;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
    // built in the tree with the current headers (see QoreModuleInfo::cmd_caller_aware)
    mod_info.cmd_caller_aware = true;
}
