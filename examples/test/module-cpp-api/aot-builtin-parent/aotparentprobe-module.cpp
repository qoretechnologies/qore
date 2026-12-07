/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file aotparentprobe-module.cpp test binary module whose classes are created with paths that do not name them

    Test scaffolding for the base classes that an AOT image records (qore#8648): the module \c aotparentprobe is
    built into the build tree but never installed.  The path given to the QoreClass constructor is documented as the
    full path of the class, but a module can give another path, and the class is still found by its name in its
    namespace in every interpreted mode.  The module has, in the namespace \c AotParentProbe, which it creates with
    the path \c "::AotParentProbe" and adds to the \c Qore namespace (so its classes are at
    \c "::Qore::AotParentProbe::<name>"):
    - \c First, \c Second and \c Moved: created with the path of the namespace (\c "Qore::AotParentProbe"), as the
      \c uncontrolledprobe module did before qore#8643
    - \c Labeled: created with the full path of another class (\c "::Qore::AotParentProbe::First")
    - \c Correct: created with its own full path (\c "::Qore::AotParentProbe::Correct")

    Each class has a constructor that sets its member \c made_by to the name of the class, a public member of its own
    named after the class in lower case, whose initial value is the position of the class in the list above (from 1),
    and a method \c ident() that returns the name of the class.

    When the environment variable \c AOTPARENTPROBE_MOVED is set when the module is loaded, \c Moved is not created;
    the class \c Impostor is created instead, with the path where \c Moved is (\c "::Qore::AotParentProbe::Moved"),
    so that the path that an image records for \c Moved as a base class is the path of a class with another name.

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

#include <cassert>
#include <cstdlib>
#include <string>

namespace {
//! the namespace of the module, copied into each Program that loads it
QoreNamespace ProbeNs("AotParentProbe");

//! the private data of an object of a class of the module
class ProbeData : public AbstractPrivateData {
protected:
    virtual ~ProbeData() = default;
};

//! the constructor of every class: sets the private data and \c made_by to the name of the class (\a ptr)
void probe_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    assert(ptr);
    self->setPrivate(method.getClass()->getID(), new ProbeData);
    self->setValue("made_by", new QoreStringNode(static_cast<const char*>(ptr)), xsink);
}

void probe_destructor(const QoreClass& thisclass, const void* ptr, QoreObject* self,
        AbstractPrivateData* private_data, RuntimeConfig& rc, ExceptionSink* xsink) {
    private_data->deref(xsink);
}

//! the method ident() of every class: returns the name of the class (\a ptr)
QoreValue probe_ident(const QoreMethod& method, const void* ptr, QoreObject* self, AbstractPrivateData* private_data,
        const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    assert(ptr);
    return new QoreStringNode(static_cast<const char*>(ptr));
}

//! adds a class named \a name created with the path \a path, whose own member \a member has the value \a value
/** @param name the name of the class; a string literal, as the methods keep a pointer to it
*/
int add_probe_class(const char* name, const char* path, const char* member, int64 value, ExceptionSink& xsink) {
    // deleted if it cannot be set up; the namespace takes it over unconditionally
    QoreClassHolder holder(new QoreClass(name, path));
    QoreClass* cls = holder;
    cls->addConstructor(name, probe_constructor);
    cls->setDestructor(name, probe_destructor);
    cls->addMethod(name, "ident", probe_ident, Public, QCF_NO_FLAGS, QDOM_DEFAULT, stringTypeInfo);
    if (cls->addMember("made_by", Public, stringOrNothingTypeInfo, QoreValue(), &xsink)
            || cls->addMember(member, Public, bigIntTypeInfo, value, &xsink)) {
        return -1;
    }
    ProbeNs.addSystemClass(holder.release());
    return 0;
}

void aotparentprobe_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    // the classes are created once; each Program gets a copy of the namespace
    if (add_probe_class("First", "Qore::AotParentProbe", "first", 1, xsink)
            || add_probe_class("Second", "Qore::AotParentProbe", "second", 2, xsink)) {
        return;
    }
    // with the environment variable set, the class at the path of Moved has another name
    const char* moved = getenv("AOTPARENTPROBE_MOVED");
    if (moved && *moved) {
        if (add_probe_class("Impostor", "::Qore::AotParentProbe::Moved", "impostor", 3, xsink)) {
            return;
        }
    } else if (add_probe_class("Moved", "Qore::AotParentProbe", "moved", 3, xsink)) {
        return;
    }
    if (add_probe_class("Labeled", "::Qore::AotParentProbe::First", "labeled", 4, xsink)) {
        return;
    }
    add_probe_class("Correct", "::Qore::AotParentProbe::Correct", "correct", 5, xsink);
}

void aotparentprobe_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    qns->addNamespace(ProbeNs.copy());
}

void aotparentprobe_module_delete() {
}
}

extern "C" DLLEXPORT void aotparentprobe_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "aotparentprobe";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "test module with builtin classes created with paths that do not name them";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = aotparentprobe_module_init;
    mod_info.ns_init = aotparentprobe_module_ns_init;
    mod_info.del = aotparentprobe_module_delete;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}
