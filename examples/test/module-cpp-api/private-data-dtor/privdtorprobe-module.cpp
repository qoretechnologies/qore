/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file privdtorprobe-module.cpp test binary module for QoreClass::setReleasePrivateDataAfterDestructors()

    Test scaffolding for the release of the private data of a builtin class after the destructors of the object have
    run (qore#8753): the module \c privdtorprobe is built into the build tree but never installed.  It has, in the
    namespace \c PrivDtorProbe:
    - \c DtorBase: a builtin class with private data of its own and a destructor, which calls the method \c name() of
      the object (the method of the object's class: a subclass overrides it) and logs its result, or the exception
      that the call raised, which it leaves raised; its own \c name() returns \c "base"
    - \c Kept: a subclass of \c DtorBase without a destructor, made with
      QoreClass::setReleasePrivateDataAfterDestructors(): its \c name() returns \c "kept", from its private data
    - \c Released: as \c Kept, but without the flag: its private data is released by its default destructor, before
      the destructor of \c DtorBase runs

    The static methods of \c DtorBase:
    - \c live(): the number of private data objects of the module that exist
    - \c takeLog(): returns the log of the destructor of \c DtorBase and clears it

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

#include <atomic>
#include <cassert>
#include <mutex>
#include <string>
#include <vector>

namespace {
//! the namespace of the module, copied into each Program that loads it
QoreNamespace ProbeNs("PrivDtorProbe");

//! the number of private data objects that exist
std::atomic<int64> live_count{0};

//! the log of the destructor of DtorBase
std::mutex log_lock;
std::vector<std::string> dtor_log;

void log_event(std::string&& event) {
    std::lock_guard<std::mutex> guard(log_lock);
    dtor_log.push_back(std::move(event));
}

//! the private data of an object of a class of the module; holds the name of its class
class ProbeData : public AbstractPrivateData {
public:
    ProbeData(const char* name) : name(name) {
        ++live_count;
    }

    const char* getName() const {
        return name;
    }

protected:
    virtual ~ProbeData() {
        --live_count;
    }

private:
    const char* name;
};

//! the constructor of every class: sets the private data of the class, which holds the name of the class (\a ptr)
void probe_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    assert(ptr);
    self->setPrivate(method.getClass()->getID(), new ProbeData(static_cast<const char*>(ptr)));
}

//! the destructor of DtorBase: calls name() on the object and logs the result or the exception, which stays raised
void base_destructor(const QoreClass& thisclass, const void* ptr, QoreObject* self, AbstractPrivateData* private_data,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    // released also if the call raises an exception
    ReferenceHolder<AbstractPrivateData> holder(private_data, xsink);
    ValueHolder name(self->evalMethod("name", nullptr, xsink), xsink);
    if (*xsink) {
        const QoreValue err = xsink->getExceptionErr();
        log_event(std::string("DtorBase destructor: ") + (err.getType() == NT_STRING
            ? err.get<const QoreStringNode>()->c_str() : "exception"));
        return;
    }
    log_event(std::string("DtorBase destructor: ") + (name->getType() == NT_STRING
        ? name->get<const QoreStringNode>()->c_str() : "no name"));
}

//! the method name() of every class: returns the name of the class from the private data of the class
QoreValue probe_name(const QoreMethod& method, const void* ptr, QoreObject* self, AbstractPrivateData* private_data,
        const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return new QoreStringNode(static_cast<ProbeData*>(private_data)->getName());
}

//! DtorBase::live(): the number of private data objects that exist
QoreValue probe_live(const QoreMethod& method, const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    return live_count.load();
}

//! DtorBase::takeLog(): returns the log of the destructor of DtorBase and clears it
QoreValue probe_take_log(const QoreMethod& method, const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    std::vector<std::string> events;
    {
        std::lock_guard<std::mutex> guard(log_lock);
        events.swap(dtor_log);
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(stringTypeInfo), xsink);
    for (const std::string& event : events) {
        rv->push(new QoreStringNode(event), xsink);
    }
    return rv.release();
}

//! returns a subclass of \a base named \a name without a destructor; with the flag if \a keep
QoreClass* make_subclass(QoreClass* base, const char* name, bool keep) {
    QoreClassHolder holder(new QoreClass(name, (std::string("::Qore::PrivDtorProbe::") + name).c_str()));
    QoreClass* cls = holder;
    cls->addBaseClass(base);
    cls->addConstructor(name, probe_constructor);
    cls->addMethod(name, "name", probe_name, Public, QCF_NO_FLAGS, QDOM_DEFAULT, stringTypeInfo);
    if (keep) {
        cls->setReleasePrivateDataAfterDestructors();
    }
    return holder.release();
}

void privdtorprobe_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    QoreClassHolder base_holder(new QoreClass("DtorBase", "::Qore::PrivDtorProbe::DtorBase"));
    QoreClass* base = base_holder;
    base->addConstructor("base", probe_constructor);
    base->setDestructor(nullptr, base_destructor);
    base->addMethod("base", "name", probe_name, Public, QCF_NO_FLAGS, QDOM_DEFAULT, stringTypeInfo);
    base->addStaticMethod(nullptr, "live", probe_live, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    base->addStaticMethod(nullptr, "takeLog", probe_take_log, Public, QCF_NO_FLAGS, QDOM_DEFAULT, listTypeInfo);
    ProbeNs.addSystemClass(base_holder.release());

    ProbeNs.addSystemClass(make_subclass(base, "Kept", true));
    ProbeNs.addSystemClass(make_subclass(base, "Released", false));
}

void privdtorprobe_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    qns->addNamespace(ProbeNs.copy());
}

void privdtorprobe_module_delete() {
}
}

extern "C" DLLEXPORT void privdtorprobe_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "privdtorprobe";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "test module for the release of private data after the destructors of an object";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = privdtorprobe_module_init;
    mod_info.ns_init = privdtorprobe_module_ns_init;
    mod_info.del = privdtorprobe_module_delete;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}
