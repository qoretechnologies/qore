/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file privdtorprobe-module.cpp test binary module for QoreClass::setReleasePrivateDataAfterDestructors() and
    AbstractDestructorPrivateData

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
    - \c KeptSub: a subclass of \c Kept without a destructor, the flag or a \c name() of its own (the object's
      \c name() is the one of \c Kept): its private data is released by its default destructor, and the private data
      of \c Kept stays, as \c Kept is a base class with the flag
    - \c Other: a builtin class without a base class, a destructor or the flag, with private data of its own and a
      method \c other() that returns \c "Other" from it: for a class that inherits both it and \c Kept
    - \c Told: a subclass of \c Other with a destructor and private data that inherits AbstractDestructorPrivateData.
      The constructor's argument is the description of an exception that objectReleased() raises, or an empty string for
      none.  Its destructor and objectReleased() write to the log, the latter with the number of private data objects
      of the module that exist and whether it is a cancellation point that ends; the static method \c log() writes a
      string to the log

    The static methods of \c DtorBase:
    - \c live(): the number of private data objects of the module that exist
    - \c takeLog(): returns the log of the destructor of \c DtorBase and clears it
    - \c makeSystem(string name): returns an object of the class \c Kept, \c Released or \c KeptSub created
      without a Program (a system object, whose destructors run as system destructors), with the private data of each
      of its classes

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
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace {
//! the namespace of the module, copied into each Program that loads it
QoreNamespace ProbeNs("PrivDtorProbe");

//! the number of private data objects that exist
std::atomic<int64> live_count{0};

//! the classes of the module, for DtorBase::makeSystem()
QoreClass* base_cls = nullptr;
QoreClass* kept_cls = nullptr;
QoreClass* kept_sub_cls = nullptr;
QoreClass* released_cls = nullptr;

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

//! the private data of an object of the class Told
class ToldData : public ProbeData, public AbstractDestructorPrivateData {
public:
    ToldData(const char* error) : ProbeData("Told"), error(error) {
    }

    virtual void objectReleased(ExceptionSink* xsink) override {
        std::string event = "Told released, " + std::to_string(live_count.load()) + " live";
        if (*xsink) {
            event += ", exception";
        }
        // no exception is raised: the result alone is logged
        if (qore_check_cancel(nullptr, "objectReleased()")) {
            event += ", canceled";
        }
        log_event(std::move(event));
        if (!error.empty()) {
            xsink->raiseException("TOLD-ERROR", "%s", error.c_str());
        }
    }

private:
    const std::string error;
};

//! the constructor of Told
void told_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    HARD_QORE_VALUE_PARAM(error, const QoreStringNode, args, 0);
    self->setPrivate(method.getClass()->getID(), new ToldData(error->c_str()));
}

//! the destructor of Told
void told_destructor(const QoreClass& thisclass, const void* ptr, QoreObject* self, AbstractPrivateData* private_data,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    log_event("Told destructor");
    private_data->deref(xsink);
}

//! Told::log(): writes a string to the log
QoreValue told_log(const QoreMethod& method, const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    HARD_QORE_VALUE_PARAM(event, const QoreStringNode, args, 0);
    log_event(event->c_str());
    return QoreValue();
}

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

//! DtorBase::makeSystem(): an object of Kept, Released or KeptSub without a Program, with the private data of its
//! classes
QoreValue probe_make_system(const QoreMethod& method, const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    HARD_QORE_VALUE_PARAM(name, const QoreStringNode, args, 0);
    // the classes of the object, the most derived first
    std::vector<QoreClass*> classes;
    if (!strcmp(name->c_str(), "Kept")) {
        classes = {kept_cls, base_cls};
    } else if (!strcmp(name->c_str(), "Released")) {
        classes = {released_cls, base_cls};
    } else if (!strcmp(name->c_str(), "KeptSub")) {
        classes = {kept_sub_cls, kept_cls, base_cls};
    } else {
        xsink->raiseException("PRIVDTORPROBE-ERROR", "unknown class '%s'", name->c_str());
        return QoreValue();
    }
    // without a Program: a system object
    ReferenceHolder<QoreObject> obj(new QoreObject(classes[0], nullptr), xsink);
    assert(obj->isSystemObject());
    for (QoreClass* cls : classes) {
        obj->setPrivate(cls->getID(), new ProbeData(cls->getName()));
    }
    return obj.release();
}

//! returns a subclass of \a base named \a name without a destructor; with the flag if \a keep, and with its own
//! \c name() if \a with_name
QoreClass* make_subclass(QoreClass* base, const char* name, bool keep, bool with_name = true) {
    QoreClassHolder holder(new QoreClass(name, (std::string("::Qore::PrivDtorProbe::") + name).c_str()));
    QoreClass* cls = holder;
    cls->addBaseClass(base);
    cls->addConstructor(name, probe_constructor);
    if (with_name) {
        cls->addMethod(name, "name", probe_name, Public, QCF_NO_FLAGS, QDOM_DEFAULT, stringTypeInfo);
    }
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
    base->addStaticMethod(nullptr, "makeSystem", probe_make_system, Public, QCF_NO_FLAGS, QDOM_DEFAULT,
        objectTypeInfo, {stringTypeInfo}, {QoreValue()}, {"name"});
    base_cls = base;
    ProbeNs.addSystemClass(base_holder.release());

    kept_cls = make_subclass(base, "Kept", true);
    ProbeNs.addSystemClass(kept_cls);
    released_cls = make_subclass(base, "Released", false);
    ProbeNs.addSystemClass(released_cls);
    kept_sub_cls = make_subclass(kept_cls, "KeptSub", false, false);
    ProbeNs.addSystemClass(kept_sub_cls);

    QoreClassHolder other_holder(new QoreClass("Other", "::Qore::PrivDtorProbe::Other"));
    QoreClass* other = other_holder;
    other->addConstructor("Other", probe_constructor);
    other->addMethod("Other", "other", probe_name, Public, QCF_NO_FLAGS, QDOM_DEFAULT, stringTypeInfo);
    ProbeNs.addSystemClass(other_holder.release());

    QoreClassHolder told_holder(new QoreClass("Told", "::Qore::PrivDtorProbe::Told"));
    QoreClass* told = told_holder;
    told->addBaseClass(other);
    told->addConstructor(nullptr, told_constructor, Public, QCF_NO_FLAGS, QDOM_DEFAULT, {stringTypeInfo},
        {QoreValue()}, {"error"});
    told->setDestructor(nullptr, told_destructor);
    told->addStaticMethod(nullptr, "log", told_log, Public, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo,
        {stringTypeInfo}, {QoreValue()}, {"event"});
    ProbeNs.addSystemClass(told_holder.release());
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
