/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file callsiteprobe-module.cpp a test binary module that reports the Program of the code at a builtin call site

    Test scaffolding for qore#7028: <tt>CallSiteProbe::make()</tt> creates a builtin class for the calling Program
    with QoreBuiltinClass(QoreProgram*, ...), which keeps that Program as its source Program, as language bridge
    modules do, and returns an object of it.  The object's method \c report() and its static method \c sreport(), and
    the module function <tt>CallSiteProbe::report()</tt>, return what libqore tells a builtin about the code that
    called it, as does the constructor of the module's class <tt>CallSiteProbe::CtorProbe</tt> (<tt>seen()</tt>);
    <tt>CallSiteProbe::sandboxIds()</tt> returns what qore_sandbox_member_ids() gives for the code that calls it,
    <tt>CallSiteProbe::creatorSandbox()</tt> returns what qore_program_get_creator_sandbox() tells of a
    Program, and <tt>CallSiteProbe::watchTeardown()</tt> and <tt>CallSiteProbe::teardownSeen()</tt> what it tells in
    the Program's teardown, when the data that modules keep in the Program is released.  This module is built into
    the build tree and never installed.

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

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace {
//! the namespace of the module, copied into each Program that loads it
QoreNamespace ProbeNs("CallSiteProbe");

//! Pushed for a moment to read the innermost frame of the thread's call stack, as module-jni does
class CallSiteFrameProbe : public QoreExternalRuntimeStackLocationHelper {
public:
    //! returns the frame that was innermost when this location was pushed, or nullptr
    const QoreStackLocation* previous() const {
        return stack_next;
    }

    virtual const std::string& getCallName() const override {
        static const std::string name = "<call site probe>";
        return name;
    }

    virtual qore_call_t getCallType() const override {
        return CT_BUILTIN;
    }

    virtual const QoreProgramLocation& getLocation() const override {
        static const QoreExternalProgramLocationWrapper loc("<call site probe>", -1, -1);
        return loc.get();
    }
};

//! the ID of \a pgm, or -1 for no Program
int64 pgm_id(const QoreProgram* pgm) {
    return pgm ? static_cast<int64>(pgm->getProgramId()) : -1;
}

//! returns what libqore tells a builtin about the code that called it
QoreHashNode* report(ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    // the Program running on the thread
    rv->setKeyValue("current", pgm_id(getProgram()), xsink);
    // the Program context of the call
    rv->setKeyValue("call_context", pgm_id(qore_get_call_program_context()), xsink);
    // the Program that the innermost (builtin) frame records, and the frame below it
    {
        CallSiteFrameProbe probe;
        const QoreStackLocation* frame = probe.previous();
        rv->setKeyValue("frame_type", frame ? static_cast<int64>(frame->getCallType()) : -1, xsink);
        rv->setKeyValue("frame", pgm_id(frame ? frame->getProgram() : nullptr), xsink);
        const QoreStackLocation* next = frame ? frame->getNext() : nullptr;
        rv->setKeyValue("next", pgm_id(next ? next->getProgram() : nullptr), xsink);
    }
    // the caller Program (qore#6852)
    qore_program_id_t id;
    rv->setKeyValue("caller", qore_get_caller_program_id(id) ? -1 : static_cast<int64>(id), xsink);
#ifdef _QORE_HAS_BUILTIN_CALL_SITE_PROGRAM
    // the Program of the code at the call site of the innermost builtin call (qore#7028)
    rv->setKeyValue("call_site", pgm_id(qore_get_builtin_call_site_program()), xsink);
#endif
    return rv.release();
}

QoreValue m_report(const QoreMethod& method, const void* ptr, QoreObject* self, AbstractPrivateData* private_data,
        const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return report(xsink);
}

QoreValue s_report(const QoreMethod& method, const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    return report(xsink);
}

QoreValue f_report(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return report(xsink);
}

//! returns what qore_get_builtin_call_site_program() gives in a thread that is not a Qore thread: -1 for nullptr (fails
//! closed), -2 if the library has no such API
QoreValue f_unregistered_thread(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    int64 rv = -2;
#ifdef _QORE_HAS_BUILTIN_CALL_SITE_PROGRAM
    try {
        std::thread t([&rv] () {
            rv = pgm_id(qore_get_builtin_call_site_program());
        });
        t.join();
    } catch (std::system_error& e) {
        xsink->raiseException("CALL-SITE-PROBE-ERROR", "cannot start a thread: %s", e.what());
        return QoreValue();
    }
#endif
    return rv;
}

//! returns what qore_sandbox_member_ids() gives for the code that calls the function
/** With a policy barrier if the argument is true
*/
QoreValue f_sandbox_ids(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
#ifdef QORE_HAVE_SANDBOX_MEMBER_IDS
    std::unique_ptr<QoreSandboxPolicyBarrierHelper> barrier(get_param_value(args, 0).getAsBool()
        ? new QoreSandboxPolicyBarrierHelper : nullptr);
    ReferenceHolder<QoreListNode> rv(new QoreListNode(bigIntTypeInfo), xsink);
    for (uint64_t i : qore_sandbox_member_ids()) {
        rv->push(static_cast<int64>(i), xsink);
    }
    return rv.release();
#else
    xsink->raiseException("CALL-SITE-PROBE-ERROR", "the Qore library has no qore_sandbox_member_ids()");
    return QoreValue();
#endif
}

//! returns what qore_program_get_creator_sandbox() gives for a Program (qore#7028)
/** A hash with the keys \c creator and \c policy: for each manager, @ref nothing if there is none, otherwise a hash
    with the keys \c restricts (QoreSandboxManager::restricts()) and \c uncontrolled
    (QoreSandboxManager::getUncontrolledApiPolicy()); with \a no_policy, the policy manager is not asked for and the key
    is missing
*/
QoreValue f_creator_sandbox(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
#ifdef _QORE_HAS_PROGRAM_CREATOR_SANDBOX
    QoreObject* obj = HARD_QORE_VALUE_OBJECT(args, 0);
    bool no_policy = HARD_QORE_VALUE_BOOL(args, 1);
    ReferenceHolder<QoreProgram> pgm(static_cast<QoreProgram*>(obj->getReferencedPrivateData(CID_PROGRAM,
        xsink)), xsink);
    if (!pgm) {
        if (!*xsink) {
            xsink->raiseException("CALL-SITE-PROBE-ERROR", "the Program object has been deleted");
        }
        return QoreValue();
    }
    QoreSandboxManager* policy = nullptr;
    SimpleRefHolder<QoreSandboxManager> creator(qore_program_get_creator_sandbox(*pgm, no_policy ? nullptr : &policy));
    SimpleRefHolder<QoreSandboxManager> creator_policy(policy);
    auto desc = [xsink] (const QoreSandboxManager* sm) -> QoreValue {
        if (!sm) {
            return QoreValue();
        }
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
        h->setKeyValue("restricts", sm->restricts(), xsink);
        h->setKeyValue("uncontrolled", sm->getUncontrolledApiPolicy(), xsink);
        return h.release();
    };
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("creator", desc(*creator), xsink);
    if (!no_policy) {
        rv->setKeyValue("policy", desc(*creator_policy), xsink);
    }
    return rv.release();
#else
    xsink->raiseException("CALL-SITE-PROBE-ERROR", "the Qore library has no qore_program_get_creator_sandbox()");
    return QoreValue();
#endif
}

#ifdef _QORE_HAS_PROGRAM_CREATOR_SANDBOX
//! what the release of a Program's TeardownWatch saw: -1 not run, else a bit mask (1: creator, 2: policy, 4: the
//! creator restricts or refuses uncontrolled APIs)
std::mutex teardown_lock;
int64 teardown_seen = -1;

//! data that a Program keeps for the module, released in the Program's teardown with the data of every module
class TeardownWatch : public AbstractQoreProgramExternalData {
public:
    TeardownWatch(QoreProgram* pgm) : pgm(pgm) {
    }

    virtual AbstractQoreProgramExternalData* copy(QoreProgram* pgm) const override {
        // child Programs do not inherit it
        return nullptr;
    }

    //! records what qore_program_get_creator_sandbox() gives while the Program releases the data of its modules
    virtual void doDeref() override {
        QoreSandboxManager* policy = nullptr;
        SimpleRefHolder<QoreSandboxManager> creator(qore_program_get_creator_sandbox(pgm, &policy));
        SimpleRefHolder<QoreSandboxManager> creator_policy(policy);
        int64 seen = (*creator ? 1 : 0) | (*creator_policy ? 2 : 0)
            | ((*creator && ((*creator)->restricts() || !(*creator)->getUncontrolledApiPolicy())) ? 4 : 0);
        {
            std::lock_guard<std::mutex> guard(teardown_lock);
            teardown_seen = seen;
        }
        delete this;
    }

private:
    //! the Program, which runs its teardown when the data is released
    QoreProgram* pgm;
};
#endif

//! sets data in a Program whose release records what qore_program_get_creator_sandbox() gives in its teardown
QoreValue f_watch_teardown(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
#ifdef _QORE_HAS_PROGRAM_CREATOR_SANDBOX
    QoreObject* obj = HARD_QORE_VALUE_OBJECT(args, 0);
    ReferenceHolder<QoreProgram> pgm(static_cast<QoreProgram*>(obj->getReferencedPrivateData(CID_PROGRAM,
        xsink)), xsink);
    if (!pgm) {
        if (!*xsink) {
            xsink->raiseException("CALL-SITE-PROBE-ERROR", "the Program object has been deleted");
        }
        return QoreValue();
    }
    {
        std::lock_guard<std::mutex> guard(teardown_lock);
        teardown_seen = -1;
    }
    std::unique_ptr<TeardownWatch> data(new TeardownWatch(*pgm));
    pgm->setExternalData("callsiteprobe-teardown", data.get());
    data.release();
#else
    xsink->raiseException("CALL-SITE-PROBE-ERROR", "the Qore library has no qore_program_get_creator_sandbox()");
#endif
    return QoreValue();
}

//! returns what the last release of the data that watchTeardown() set saw (-1 if it has not been released)
QoreValue f_teardown_seen(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
#ifdef _QORE_HAS_PROGRAM_CREATOR_SANDBOX
    std::lock_guard<std::mutex> guard(teardown_lock);
    return teardown_seen;
#else
    return -1;
#endif
}

#ifdef _QORE_HAS_PROGRAM_LOST_SANDBOX
//! the Program that keepProgram() keeps with a dependency reference, also once it is deleted, and what
//! recordSandbox() recorded for it
std::mutex kept_lock;
QoreProgram* kept_pgm = nullptr;
std::vector<std::pair<std::string, int64>> kept_records;
#endif

//! keeps the memory of a Program for recordSandbox(), or none (no argument), and forgets what was recorded
QoreValue f_keep_program(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
#ifdef _QORE_HAS_PROGRAM_LOST_SANDBOX
    QoreProgram* pgm = nullptr;
    if (const QoreObject* obj = get_param_value(args, 0).getType() == NT_OBJECT
            ? get_param_value(args, 0).get<const QoreObject>() : nullptr) {
        ReferenceHolder<QoreProgram> p(static_cast<QoreProgram*>(const_cast<QoreObject*>(obj)
            ->getReferencedPrivateData(CID_PROGRAM, xsink)), xsink);
        if (!p) {
            if (!*xsink) {
                xsink->raiseException("CALL-SITE-PROBE-ERROR", "the Program object has been deleted");
            }
            return QoreValue();
        }
        pgm = *p;
        pgm->depRef();
    }
    {
        std::lock_guard<std::mutex> guard(kept_lock);
        std::swap(pgm, kept_pgm);
        kept_records.clear();
    }
    if (pgm) {
        pgm->depDeref();
    }
#else
    xsink->raiseException("CALL-SITE-PROBE-ERROR", "the Qore library has no qore_program_lost_sandbox()");
#endif
    return QoreValue();
}

//! removes the sandbox of its own from the kept Program
QoreValue f_remove_sandbox(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
#ifdef _QORE_HAS_PROGRAM_LOST_SANDBOX
    std::lock_guard<std::mutex> guard(kept_lock);
    if (kept_pgm) {
        kept_pgm->setSandboxManager(nullptr);
    }
#endif
    return QoreValue();
}

//! records under the name in the argument which sandboxes the kept Program has now: a bit mask (1: its own, 2: that of
//! its creator, 4: the policy of its creator, 8: it lost its sandbox)
QoreValue f_record_sandbox(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
#ifdef _QORE_HAS_PROGRAM_LOST_SANDBOX
    std::lock_guard<std::mutex> guard(kept_lock);
    if (kept_pgm) {
        QoreSandboxManagerHelper own(kept_pgm);
        QoreSandboxManager* policy = nullptr;
        SimpleRefHolder<QoreSandboxManager> creator(qore_program_get_creator_sandbox(kept_pgm, &policy));
        SimpleRefHolder<QoreSandboxManager> creator_policy(policy);
        kept_records.emplace_back(get_param_value(args, 0).get<const QoreStringNode>()->c_str(), (own ? 1 : 0)
            | (*creator ? 2 : 0) | (*creator_policy ? 4 : 0) | (qore_program_lost_sandbox(kept_pgm) ? 8 : 0));
    }
#endif
    return QoreValue();
}

//! returns what recordSandbox() recorded, as a hash of the masks by name
QoreValue f_sandbox_records(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
#ifdef _QORE_HAS_PROGRAM_LOST_SANDBOX
    std::lock_guard<std::mutex> guard(kept_lock);
    for (auto& i : kept_records) {
        rv->setKeyValue(i.first.c_str(), i.second, xsink);
    }
#endif
    return rv.release();
}

//! the state of waitForCancel(): whether its cancel callback is registered, and how often one was called
std::mutex cancel_lock;
std::condition_variable cancel_cond;
bool cancel_registered = false;
int64 cancel_calls = 0;
constexpr auto CancelWait = std::chrono::seconds(60);

//! waits, as a blocking operation of a module does, until the cancel callback that it registers is called
/** The callback is registered with the sandbox manager of the kept Program (keepProgram()), which the caller does not
    change meanwhile.  Returns false if that Program has none, or if nothing cancels the wait
*/
QoreValue f_wait_for_cancel(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreProgram* pgm = nullptr;
#ifdef _QORE_HAS_PROGRAM_LOST_SANDBOX
    {
        std::lock_guard<std::mutex> guard(kept_lock);
        pgm = kept_pgm;
    }
#endif
    if (!pgm) {
        return false;
    }
    QoreSandboxManagerHelper sm(pgm);
    if (!sm) {
        return false;
    }
    std::unique_lock<std::mutex> guard(cancel_lock);
    const int64 before = cancel_calls;
    sm->registerCancelCallback(&cancel_calls, []() {
        std::lock_guard<std::mutex> cb_guard(cancel_lock);
        ++cancel_calls;
        cancel_cond.notify_all();
        return true;
    });
    cancel_registered = true;
    cancel_cond.notify_all();
    const bool cancelled = cancel_cond.wait_for(guard, CancelWait, [before]() {
        return cancel_calls != before;
    });
    cancel_registered = false;
    guard.unlock();
    sm->unregisterCancelCallback(&cancel_calls);
    return cancelled;
}

//! waits until waitForCancel() waits in another thread; returns false if it does not
QoreValue f_wait_cancel_registered(const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    std::unique_lock<std::mutex> guard(cancel_lock);
    return cancel_cond.wait_for(guard, CancelWait, []() {
        return cancel_registered;
    });
}

//! returns how often a cancel callback of waitForCancel() was called
QoreValue f_cancel_calls(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    std::lock_guard<std::mutex> guard(cancel_lock);
    return cancel_calls;
}

//! the private data of a CtorProbe object: what its constructor reported
class CtorProbeData : public AbstractPrivateData {
public:
    CtorProbeData(QoreHashNode* seen) : seen(seen) {
    }

    //! returns a new reference to what the constructor reported
    QoreHashNode* getSeen() const {
        return seen->hashRefSelf();
    }

    virtual void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            seen->deref(xsink);
            delete this;
        }
    }

private:
    QoreHashNode* seen;
};

//! the class of the module's namespace whose constructor reports its call site
QoreClass* QC_CTORPROBE = nullptr;

//! CtorProbe::constructor(): records what the constructor's call reports
void ctorprobe_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> seen(report(xsink), xsink);
    if (*xsink) {
        return;
    }
    self->setPrivate(QC_CTORPROBE->getID(), new CtorProbeData(seen.release()));
}

//! CtorProbe::seen(): returns what the constructor's call reported
QoreValue ctorprobe_seen(const QoreMethod& method, const void* ptr, QoreObject* self, AbstractPrivateData* private_data,
        const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return static_cast<CtorProbeData*>(private_data)->getSeen();
}

//! returns an object of a builtin class created for the calling Program
QoreValue f_make(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    // the class keeps the calling Program as its source Program; the object holds the class
    QoreClassHolder cls(new QoreBuiltinClass(getProgram(), "OwnedProbe", "CallSiteProbe::OwnedProbe"));
    QoreClass* qc = cls;
    qc->addMethod(nullptr, "report", m_report, Public, QCF_NO_FLAGS, QDOM_DEFAULT, hashTypeInfo);
    qc->addStaticMethod(nullptr, "sreport", s_report, Public, QCF_NO_FLAGS, QDOM_DEFAULT, hashTypeInfo);
    qc->initializeBuiltin();
    ReferenceHolder<QoreObject> obj(new QoreObject(qc, nullptr), xsink);
    obj->setPrivate(qc->getID(), new AbstractPrivateData);
    return obj.release();
}

//! Returns True if the headers that the module was built with define _QORE_HAS_LENT_STATE_SERIALIZATION (qore#7983)
QoreValue f_lent_state_serialization(const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
#ifdef _QORE_HAS_LENT_STATE_SERIALIZATION
    return true;
#else
    return false;
#endif
}

void callsiteprobe_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    ProbeNs.addBuiltinVariant(nullptr, "make", f_make, QCF_NO_FLAGS, QDOM_DEFAULT, objectTypeInfo);
    ProbeNs.addBuiltinVariant(nullptr, "report", f_report, QCF_NO_FLAGS, QDOM_DEFAULT, hashTypeInfo);
    ProbeNs.addBuiltinVariant(nullptr, "unregisteredThread", f_unregistered_thread, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo);
    ProbeNs.addBuiltinVariant(nullptr, "sandboxIds", f_sandbox_ids, QCF_NO_FLAGS, QDOM_DEFAULT, listTypeInfo, 1,
        boolTypeInfo, QoreValue(false), "barrier");
    ProbeNs.addBuiltinVariant(nullptr, "creatorSandbox", f_creator_sandbox, QCF_NO_FLAGS, QDOM_DEFAULT, hashTypeInfo,
        2, QC_PROGRAM->getTypeInfo(), QORE_PARAM_NO_ARG, "pgm", boolTypeInfo, QORE_PARAM_NO_ARG, "no_policy");
    ProbeNs.addBuiltinVariant(nullptr, "watchTeardown", f_watch_teardown, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo,
        1, QC_PROGRAM->getTypeInfo(), QORE_PARAM_NO_ARG, "pgm");
    ProbeNs.addBuiltinVariant(nullptr, "keepProgram", f_keep_program, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo, 1,
        objectOrNothingTypeInfo, QORE_PARAM_NO_ARG, "p");
    ProbeNs.addBuiltinVariant(nullptr, "removeSandbox", f_remove_sandbox, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo);
    ProbeNs.addBuiltinVariant(nullptr, "recordSandbox", f_record_sandbox, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo,
        1, stringTypeInfo, QORE_PARAM_NO_ARG, "name");
    ProbeNs.addBuiltinVariant(nullptr, "sandboxRecords", f_sandbox_records, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashTypeInfo);
    ProbeNs.addBuiltinVariant(nullptr, "waitForCancel", f_wait_for_cancel, QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo);
    ProbeNs.addBuiltinVariant(nullptr, "waitCancelRegistered", f_wait_cancel_registered, QCF_NO_FLAGS, QDOM_DEFAULT,
        boolTypeInfo);
    ProbeNs.addBuiltinVariant(nullptr, "cancelCalls", f_cancel_calls, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    ProbeNs.addBuiltinVariant(nullptr, "teardownSeen", f_teardown_seen, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    ProbeNs.addBuiltinVariant(nullptr, "lentStateSerialization", f_lent_state_serialization, QCF_CONSTANT,
        QDOM_DEFAULT, boolTypeInfo);
    // QoreClass has a protected destructor; the namespace takes ownership
    QC_CTORPROBE = new QoreClass("CtorProbe", "CallSiteProbe::CtorProbe");
    QC_CTORPROBE->addConstructor(nullptr, ctorprobe_constructor);
    QC_CTORPROBE->addMethod(nullptr, "seen", ctorprobe_seen, Public, QCF_NO_FLAGS, QDOM_DEFAULT, hashTypeInfo);
    // a static method of a class of the module's namespace, which a call reference can name
    QC_CTORPROBE->addStaticMethod(nullptr, "sreport", s_report, Public, QCF_NO_FLAGS, QDOM_DEFAULT, hashTypeInfo);
    ProbeNs.addSystemClass(QC_CTORPROBE);
}

void callsiteprobe_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    qns->addNamespace(ProbeNs.copy());
}

void callsiteprobe_module_delete() {
}
}

extern "C" DLLEXPORT void callsiteprobe_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "callsiteprobe";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "test module that reports the Program of the code at a builtin call site";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = callsiteprobe_module_init;
    mod_info.ns_init = callsiteprobe_module_ns_init;
    mod_info.del = callsiteprobe_module_delete;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}
