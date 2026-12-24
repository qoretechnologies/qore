/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file callrefprobe-module.cpp test binary module for the values that a module's call references name

    Test scaffolding for qore_call_reference_set_values_visitor(): the module \c callrefprobe is built into the build
    tree but never installed.  The class \c CallRefProbe::Maker has the static method \c make(kind, value), which
    returns a call reference that holds \a value and returns it when it is called; \a kind is one of:
    - \c "named": the visitor of its class names the value
    - \c "none": the visitor returns no list
    - \c "busy": the visitor reports that a lock is held
    - \c "derived": a class derived from the one of \c "named", which registers no visitor
    - \c "plain": a class that registers no visitor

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

#include <cstring>

#ifndef QORE_HAVE_CALL_REFERENCE_VALUE_CHECK
#error QORE_HAVE_CALL_REFERENCE_VALUE_CHECK is not defined
#endif

namespace {
//! the namespace of the module, copied into each Program that loads it
QoreNamespace ProbeNs("CallRefProbe");

//! a call reference that holds a value, whose class registers no visitor
class PlainRef : public ResolvedCallReferenceNode {
public:
    //! takes the reference of \a val
    PlainRef(QoreValue val) : val(val) {
    }

    QoreValue execValue(const QoreListNode* args, ExceptionSink* xsink) const override {
        return val.refSelf();
    }

    QoreFunction* getFunction() const override {
        return nullptr;
    }

    //! returns a new list with the value
    QoreListNode* getValues() const {
        ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), nullptr);
        rv->push(val.refSelf(), nullptr);
        return rv.release();
    }

    //! replaces the value as a module's own code does, which no check is told of; takes the reference of \a v
    void setValue(QoreValue v, ExceptionSink* xsink) {
        QoreValue old = val;
        val = v;
        old.discard(xsink);
    }

protected:
    bool derefImpl(ExceptionSink* xsink) override {
        val.discard(xsink);
        return ResolvedCallReferenceNode::derefImpl(xsink);
    }

private:
    QoreValue val;
};

class NamedRef : public PlainRef {
public:
    using PlainRef::PlainRef;
};

class NoneRef : public PlainRef {
public:
    using PlainRef::PlainRef;
};

class BusyRef : public PlainRef {
public:
    using PlainRef::PlainRef;
};

//! has no visitor of its own: the one of its base class does not apply
class DerivedRef : public NamedRef {
public:
    using NamedRef::NamedRef;
};

QoreListNode* named_values(const ResolvedCallReferenceNode* ref) {
    return static_cast<const NamedRef*>(ref)->getValues();
}

QoreListNode* none_values(const ResolvedCallReferenceNode* ref) {
    return nullptr;
}

QoreListNode* busy_values(const ResolvedCallReferenceNode* ref) {
    qore_private_data_values_busy();
    return nullptr;
}

QoreValue maker_make(const QoreMethod& method, const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    const char* kind = get_param_value(args, 0).get<const QoreStringNode>()->c_str();
    ValueHolder val(get_param_value(args, 1).refSelf(), xsink);
    if (!strcmp(kind, "named")) {
        return new NamedRef(val.release());
    }
    if (!strcmp(kind, "none")) {
        return new NoneRef(val.release());
    }
    if (!strcmp(kind, "busy")) {
        return new BusyRef(val.release());
    }
    if (!strcmp(kind, "derived")) {
        return new DerivedRef(val.release());
    }
    if (!strcmp(kind, "plain")) {
        return new PlainRef(val.release());
    }
    xsink->raiseException("CALLREFPROBE-ERROR", "unknown kind '%s'", kind);
    return QoreValue();
}

QoreValue maker_set(const QoreMethod& method, const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    PlainRef* ref = dynamic_cast<PlainRef*>(get_param_value(args, 0).getInternalNode());
    if (!ref) {
        xsink->raiseException("CALLREFPROBE-ERROR", "the call reference is not one of this module");
        return QoreValue();
    }
    ref->setValue(get_param_value(args, 1).refSelf(), xsink);
    return QoreValue();
}

void callrefprobe_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    qore_call_reference_set_values_visitor(typeid(NamedRef), named_values);
    qore_call_reference_set_values_visitor(typeid(NoneRef), none_values);
    // replaced by the second registration
    qore_call_reference_set_values_visitor(typeid(BusyRef), none_values);
    qore_call_reference_set_values_visitor(typeid(BusyRef), busy_values);

    QoreClassHolder holder(new QoreClass("Maker", "::Qore::CallRefProbe::Maker"));
    QoreClass* cls = holder;
    cls->addStaticMethod(nullptr, "make", maker_make, Public, QCF_NO_FLAGS, QDOM_DEFAULT, codeTypeInfo,
        type_vec_t{stringTypeInfo, autoTypeInfo}, arg_vec_t{QoreValue(), QoreValue()}, name_vec_t{"kind", "value"});
    cls->addStaticMethod(nullptr, "set", maker_set, Public, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo,
        type_vec_t{codeTypeInfo, autoTypeInfo}, arg_vec_t{QoreValue(), QoreValue()}, name_vec_t{"ref", "value"});
    ProbeNs.addSystemClass(holder.release());
}

void callrefprobe_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    qns->addNamespace(ProbeNs.copy());
}

void callrefprobe_module_delete() {
}
}

extern "C" DLLEXPORT void callrefprobe_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "callrefprobe";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "test module for the values that call references of a module name";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = callrefprobe_module_init;
    mod_info.ns_init = callrefprobe_module_ns_init;
    mod_info.del = callrefprobe_module_delete;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}
