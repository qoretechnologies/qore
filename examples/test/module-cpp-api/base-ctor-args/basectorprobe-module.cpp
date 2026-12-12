/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file basectorprobe-module.cpp test binary module for QoreClass::setConstructorRunsBaseClassConstructors()

    Test scaffolding for a builtin constructor that runs the constructors of its base classes itself, with arguments
    (QoreObject::execBaseClassConstructors(), qore#8874): the module \c basectorprobe is built into the build tree but
    never installed.  It has, in the namespace \c BaseCtorProbe:
    - \c Root: a builtin class with private data, a destructor and the constructors <tt>Root()</tt> and
      <tt>Root(int i)</tt> (which raises \c ROOT-ERROR for a negative \c i, before it sets its private data); its
      constructors and its destructor log what they do
    - \c Plain: a builtin class without a constructor or private data
    - \c Mid: a subclass of \c Root without the flag, whose constructor <tt>Mid()</tt> logs it
    - \c Other: a builtin class that is no base class of \c Child
    - \c Child: a subclass of \c Root and \c Plain with the flag: its constructors <tt>Child()</tt> (as
      <tt>Child("none")</tt>) and <tt>Child(string mode, ...)</tt> call QoreObject::execBaseClassConstructors()
      according to \c mode (see child_constructor()), then log <tt>Child(mode)</tt> and set their private data
    - \c Direct: a subclass of \c Root with the flag and one constructor <tt>Direct()</tt> of the q_constructor_t
      form without parameters (called directly, BuiltinConstructorValueVariant::evalDirectConstructor()): it gives
      Root the argument 7
    - \c Simple: a subclass of \c Root with the flag and one constructor <tt>Simple(int i)</tt> of the
      q_constructor_t form: it gives Root the argument \c i
    - \c Far: a subclass of \c Mid with the flag; its constructor <tt>Far(int i)</tt> gives the indirect base class
      Root the argument \c i
    - \c Child2: a subclass of \c Child with the flag; its constructor <tt>Child2(string mode)</tt> gives Root the
      argument 5 (\c "root") or Child the arguments <tt>("args", 6)</tt> (\c "child")
    - \c VirtChild: a class with the flag and \c Root as a builtin virtual base class; its constructor
      <tt>VirtChild()</tt> gives Root the argument 1 (BASE-CLASS-CONSTRUCTOR-ERROR)
    - \c Lone: a class with the flag without base classes; its constructor <tt>Lone(string mode)</tt> makes the
      call without arguments (\c "call"), gives Root an argument (\c "base": BASE-CLASS-CONSTRUCTOR-ERROR) or makes no
      call (\c "skip": BASE-CLASS-CONSTRUCTOR-ERROR), then logs <tt>Lone(mode)</tt>
    - \c NoCtor: a subclass of \c Root with the flag and without a constructor (its static method \c flags() is
      the one of \c Root)
    - \c Soft: a class whose constructor <tt>Soft(softbool b)</tt> logs <tt>Soft(True)</tt> or <tt>Soft(False)</tt>:
      the conversion of the argument follows the lexical semantic policy of the call (\c "abc" is \c False with
      %strict-bool-eval)
    - \c SoftDirect and \c SoftExt: classes with the flag and \c Soft as their base class, of the q_constructor_t
      form and of the external form; their constructors <tt>SoftDirect()</tt> and <tt>SoftExt()</tt> make the call
      without arguments (so \c Soft gets the arguments of a base class argument list of a %Qore subclass), then log
      <tt>SoftDirect()</tt> or <tt>SoftExt()</tt>

    The static methods of \c Root:
    - \c takeLog(): returns the log and clears it
    - \c live(): the number of private data objects of the module that exist
    - \c execOn(object o): calls QoreObject::execBaseClassConstructors() for \c o outside of its construction
    - \c lateFlag(): calls QoreClass::setConstructorRunsBaseClassConstructors() for the published class \c Root and
      returns its result (a debug build asserts)
    - \c lateOrder(): creates a class, adds a constructor to it, then calls
      QoreClass::setConstructorRunsBaseClassConstructors() for it and returns its result (a debug build asserts); the
      class is deleted
    - \c flagOn(object o): calls QoreClass::setConstructorRunsBaseClassConstructors() for the class of \c o (a %Qore
      class) and returns its result (a debug build asserts)
    - \c flags(): the result of QoreClass::constructorRunsBaseClassConstructors() for \c Root and \c Child
    - \c flagOf(object o): the result of QoreClass::constructorRunsBaseClassConstructors() for the class of \c o
    - \c constructOnUser(object o, bool root_first = False): creates a builtin class with the flag whose base class
      is the class of \c o (a Qore subclass of \c Root; with \c root_first, \c Root is its first base class and the
      class of \c o its second one), in a namespace of its own; constructs an object of it, whose constructor gives Root
      the argument 9 and logs <tt>OnUser()</tt>, releases the object and deletes the class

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
#include <thread>
#include <vector>

namespace {
//! the namespace of the module, copied into each Program that loads it
QoreNamespace ProbeNs("BaseCtorProbe");

//! the classes of the module
QoreClass* root_cls = nullptr;
QoreClass* child_cls = nullptr;
QoreClass* plain_cls = nullptr;
QoreClass* other_cls = nullptr;
QoreClass* mid_cls = nullptr;
QoreClass* soft_cls = nullptr;

//! the number of private data objects that exist
std::atomic<int64> live_count{0};

//! the log of the constructors and destructors
std::mutex log_lock;
std::vector<std::string> event_log;

void log_event(std::string&& event) {
    std::lock_guard<std::mutex> guard(log_lock);
    event_log.push_back(std::move(event));
}

//! the private data of an object of a class of the module
class ProbeData : public AbstractPrivateData {
public:
    ProbeData() {
        ++live_count;
    }

protected:
    virtual ~ProbeData() {
        --live_count;
    }
};

//! Root(): logs it and sets the private data of Root
void root_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    log_event("Root()");
    self->setPrivate(method.getClass()->getID(), new ProbeData);
}

//! Root(int i): logs it, raises ROOT-ERROR for a negative i, else sets the private data of Root
void root_int_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    int64 i = HARD_QORE_VALUE_INT(args, 0);
    log_event("Root(" + std::to_string(i) + ")");
    if (i < 0) {
        xsink->raiseException("ROOT-ERROR", "the constructor of Root fails for %lld", static_cast<long long>(i));
        return;
    }
    self->setPrivate(method.getClass()->getID(), new ProbeData);
}

//! the destructor of Root: logs it and releases its private data
void root_destructor(const QoreClass& thisclass, const void* ptr, QoreObject* self, AbstractPrivateData* private_data,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    log_event("Root destructor");
    private_data->deref(xsink);
}

//! Mid(): logs it and sets the private data of Mid
void mid_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    log_event("Mid()");
    self->setPrivate(method.getClass()->getID(), new ProbeData);
}

//! Other(): sets the private data of Other
void other_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    self->setPrivate(method.getClass()->getID(), new ProbeData);
}

//! the object whose construction with Child("outer") is running (one thread constructs it)
QoreObject* outer_self = nullptr;
//! the arguments for Root of the object recorded in outer_self
QoreListNode* outer_args = nullptr;

//! returns the arguments after the mode, or nullptr if there are none
QoreListNode* rest_args(const QoreListNode* args) {
    return args && args->size() > 1 ? args->copyListFrom(1) : nullptr;
}

//! the constructors of Child: runs the constructors of the base classes according to the mode (the first argument,
//! "none" if there is none), with the rest of the arguments:
/** - \c "none": with no arguments for any base class
    - \c "args": with the rest of the arguments for Root
    - \c "skip": does not run them (BASE-CLASS-CONSTRUCTOR-ERROR is raised when the constructor returns)
    - \c "twice": runs them, then calls QoreObject::execBaseClassConstructors() again (BASE-CLASS-CONSTRUCTOR-ERROR)
    - \c "wrong": with the rest of the arguments for Other, which is no base class (BASE-CLASS-CONSTRUCTOR-ERROR)
    - \c "plain": with the rest of the arguments for Plain, which has no constructor (BASE-CLASS-CONSTRUCTOR-ERROR if
      there are any)
    - \c "throw-after": with the rest of the arguments for Root, then raises CHILD-ERROR
    - \c "nested": constructs another Child with <tt>Child("args", 2)</tt> and releases it, then runs them with the
      rest of the arguments for Root
    - \c "preset": sets the private data of Root, then runs them with the rest of the arguments for Root
      (BASE-CLASS-CONSTRUCTOR-ERROR: Root has been constructed for the object)
    - \c "outer": records the object, constructs <tt>Child("exec-outer")</tt>, which tries to run them for this
      object with the rest of the arguments for Root while its own construction is the innermost one (refused: only
      the constructor of the object can make the call), and releases it
    - \c "exec-outer": tries to run them for the object recorded by \c "outer" with the rest of the arguments for
      Root, then runs them for itself without arguments
    - \c "swallow": runs them with the rest of the arguments for Root and clears the exception of the call if it
      fails (the construction fails with BASE-CLASS-CONSTRUCTOR-ERROR then)
    - \c "swallow-other": runs them giving \c Other, which is not a base class, the rest of the arguments, and clears
      the exception of the call
    - \c "self": runs them giving \c Child itself the rest of the arguments
    - \c "thread": runs them in another thread (a registered foreign thread), which raises
      BASE-CLASS-CONSTRUCTOR-ERROR there, then logs the error of the thread and runs them with the rest of the
      arguments for Root
*/
void child_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    std::string mode = "none";
    if (args && args->size()) {
        mode = args->retrieveEntry(0).get<const QoreStringNode>()->c_str();
    }
    ReferenceHolder<QoreListNode> rest(rest_args(args), xsink);

    if (mode == "none") {
        if (self->execBaseClassConstructors(nullptr, nullptr, xsink)) {
            return;
        }
    } else if (mode == "args") {
        if (self->execBaseClassConstructors(root_cls, *rest, xsink)) {
            return;
        }
    } else if (mode == "skip") {
        // the base classes are not constructed
    } else if (mode == "twice") {
        if (self->execBaseClassConstructors(nullptr, nullptr, xsink)
                || self->execBaseClassConstructors(nullptr, nullptr, xsink)) {
            return;
        }
    } else if (mode == "wrong") {
        if (self->execBaseClassConstructors(other_cls, *rest, xsink)) {
            return;
        }
    } else if (mode == "plain") {
        if (self->execBaseClassConstructors(plain_cls, *rest, xsink)) {
            return;
        }
    } else if (mode == "throw-after") {
        if (self->execBaseClassConstructors(root_cls, *rest, xsink)) {
            return;
        }
        xsink->raiseException("CHILD-ERROR", "the constructor of Child fails after the base classes were constructed");
        return;
    } else if (mode == "nested") {
        {
            ReferenceHolder<QoreListNode> nested_args(new QoreListNode(autoTypeInfo), xsink);
            nested_args->push(new QoreStringNode("args"), xsink);
            nested_args->push(2, xsink);
            ReferenceHolder<QoreObject> nested(child_cls->execConstructor(*nested_args, xsink), xsink);
            if (*xsink) {
                return;
            }
        }
        if (self->execBaseClassConstructors(root_cls, *rest, xsink)) {
            return;
        }
    } else if (mode == "outer") {
        assert(!outer_self);
        outer_self = self;
        outer_args = *rest;
        {
            ReferenceHolder<QoreListNode> inner_args(new QoreListNode(autoTypeInfo), xsink);
            inner_args->push(new QoreStringNode("exec-outer"), xsink);
            ReferenceHolder<QoreObject> inner(child_cls->execConstructor(*inner_args, xsink), xsink);
        }
        outer_self = nullptr;
        outer_args = nullptr;
        if (*xsink) {
            return;
        }
    } else if (mode == "exec-outer") {
        if (!outer_self) {
            xsink->raiseException("CHILD-ERROR", "no construction with Child(\"outer\") is running");
            return;
        }
        if (outer_self->execBaseClassConstructors(root_cls, outer_args, xsink)
                || self->execBaseClassConstructors(nullptr, nullptr, xsink)) {
            return;
        }
    } else if (mode == "self") {
        if (self->execBaseClassConstructors(child_cls, *rest, xsink)) {
            return;
        }
    } else if (mode == "swallow" || mode == "swallow-other") {
        // a constructor that ignores the failure of the call
        if (self->execBaseClassConstructors(mode == "swallow" ? root_cls : other_cls, *rest, xsink)) {
            log_event("swallowed: " + std::string(xsink->getExceptionErr().get<const QoreStringNode>()->c_str()));
            xsink->clear();
        }
    } else if (mode == "thread") {
        // the call in another thread, which is not running the constructor; its error is logged
        std::string thread_err;
        std::thread t([self, &thread_err]() {
            if (q_register_foreign_thread() < 0) {
                thread_err = "registration failed";
                return;
            }
            {
                ExceptionSink tsink;
                if (self->execBaseClassConstructors(nullptr, nullptr, &tsink)) {
                    QoreValue err = tsink.getExceptionErr();
                    thread_err = err.getType() == NT_STRING ? err.get<const QoreStringNode>()->c_str() : "?";
                } else {
                    thread_err = "no error";
                }
                tsink.clear();
            }
            q_deregister_foreign_thread();
        });
        t.join();
        log_event("thread: " + thread_err);
        if (self->execBaseClassConstructors(root_cls, *rest, xsink)) {
            return;
        }
    } else if (mode == "preset") {
        self->setPrivate(root_cls->getID(), new ProbeData);
        if (self->execBaseClassConstructors(root_cls, *rest, xsink)) {
            return;
        }
    } else {
        xsink->raiseException("CHILD-ERROR", "unknown mode '%s'", mode.c_str());
        return;
    }
    log_event("Child(" + mode + ")");
    self->setPrivate(method.getClass()->getID(), new ProbeData);
}

//! returns a list with the integer \a i
QoreListNode* int_args(int64 i, ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> l(new QoreListNode(autoTypeInfo), xsink);
    l->push(i, xsink);
    return l.release();
}

//! Direct(): the q_constructor_t form without parameters: gives Root the argument 7
void direct_constructor(QoreObject* self, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> base_args(int_args(7, xsink), xsink);
    if (self->execBaseClassConstructors(root_cls, *base_args, xsink)) {
        return;
    }
    log_event("Direct()");
}

//! Simple(int i): the q_constructor_t form: gives Root the argument i
void simple_constructor(QoreObject* self, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> base_args(int_args(HARD_QORE_VALUE_INT(args, 0), xsink), xsink);
    if (self->execBaseClassConstructors(root_cls, *base_args, xsink)) {
        return;
    }
    log_event("Simple()");
}

//! Soft(softbool b): logs the argument as converted for the call
void soft_constructor(QoreObject* self, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    log_event(std::string("Soft(") + (HARD_QORE_VALUE_BOOL(args, 0) ? "True" : "False") + ")");
}

//! SoftDirect(): the q_constructor_t form: makes the call without arguments
void soft_direct_constructor(QoreObject* self, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    if (self->execBaseClassConstructors(nullptr, nullptr, xsink)) {
        return;
    }
    log_event("SoftDirect()");
}

//! SoftExt(): the external form: makes the call without arguments
void soft_ext_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    if (self->execBaseClassConstructors(nullptr, nullptr, xsink)) {
        return;
    }
    log_event("SoftExt()");
}

//! Far(int i): gives the indirect base class Root the argument i
void far_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> base_args(int_args(HARD_QORE_VALUE_INT(args, 0), xsink), xsink);
    if (self->execBaseClassConstructors(root_cls, *base_args, xsink)) {
        return;
    }
    log_event("Far()");
}

//! Child2(string mode): gives Root the argument 5 ("root") or Child the arguments ("args", 6) ("child")
void child2_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    HARD_QORE_VALUE_PARAM(mode_str, const QoreStringNode, args, 0);
    std::string mode = mode_str->c_str();
    if (mode == "root") {
        ReferenceHolder<QoreListNode> base_args(int_args(5, xsink), xsink);
        if (self->execBaseClassConstructors(root_cls, *base_args, xsink)) {
            return;
        }
    } else if (mode == "child") {
        ReferenceHolder<QoreListNode> base_args(new QoreListNode(autoTypeInfo), xsink);
        base_args->push(new QoreStringNode("args"), xsink);
        base_args->push(6, xsink);
        if (self->execBaseClassConstructors(child_cls, *base_args, xsink)) {
            return;
        }
    } else {
        xsink->raiseException("CHILD2-ERROR", "unknown mode '%s'", mode.c_str());
        return;
    }
    log_event("Child2(" + mode + ")");
}

//! VirtChild(): gives its virtual base class Root the argument 1
void virt_child_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> base_args(int_args(1, xsink), xsink);
    if (self->execBaseClassConstructors(root_cls, *base_args, xsink)) {
        return;
    }
    log_event("VirtChild()");
}

//! Lone(string mode): a class without base classes
void lone_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    HARD_QORE_VALUE_PARAM(mode_str, const QoreStringNode, args, 0);
    std::string mode = mode_str->c_str();
    if (mode == "call") {
        if (self->execBaseClassConstructors(nullptr, nullptr, xsink)) {
            return;
        }
    } else if (mode == "base") {
        ReferenceHolder<QoreListNode> base_args(int_args(1, xsink), xsink);
        if (self->execBaseClassConstructors(root_cls, *base_args, xsink)) {
            return;
        }
    } else if (mode != "skip") {
        xsink->raiseException("LONE-ERROR", "unknown mode '%s'", mode.c_str());
        return;
    }
    log_event("Lone(" + mode + ")");
}

//! the constructor of the class of Root::constructOnUser(): gives Root the argument 9
void on_user_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> base_args(int_args(9, xsink), xsink);
    if (self->execBaseClassConstructors(root_cls, *base_args, xsink)) {
        return;
    }
    log_event("OnUser()");
}

//! Root::takeLog(): returns the log and clears it
QoreValue probe_take_log(const QoreMethod& method, const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    std::vector<std::string> events;
    {
        std::lock_guard<std::mutex> guard(log_lock);
        events.swap(event_log);
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(stringTypeInfo), xsink);
    for (const std::string& event : events) {
        rv->push(new QoreStringNode(event), xsink);
    }
    return rv.release();
}

//! Root::live(): the number of private data objects that exist
QoreValue probe_live(const QoreMethod& method, const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    return live_count.load();
}

//! Root::execOn(object o): QoreObject::execBaseClassConstructors() for an object outside of its construction
QoreValue probe_exec_on(const QoreMethod& method, const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    HARD_QORE_VALUE_PARAM(obj, QoreObject, args, 0);
    obj->execBaseClassConstructors(nullptr, nullptr, xsink);
    return QoreValue();
}

//! Root::lateFlag(): QoreClass::setConstructorRunsBaseClassConstructors() for the published class Root
QoreValue probe_late_flag(const QoreMethod& method, const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    return static_cast<int64>(root_cls->setConstructorRunsBaseClassConstructors());
}

//! Root::lateOrder(): QoreClass::setConstructorRunsBaseClassConstructors() for a class with a constructor
QoreValue probe_late_order(const QoreMethod& method, const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    QoreClassHolder holder(new QoreClass("LateOrder", "::BaseCtorProbeLate::LateOrder"));
    QoreClass* late = holder;
    late->addBaseClass(root_cls);
    late->addConstructor(nullptr, mid_constructor);
    int64 rc_flag = late->setConstructorRunsBaseClassConstructors();
    if (late->constructorRunsBaseClassConstructors()) {
        xsink->raiseException("BASECTORPROBE-ERROR", "the flag of LateOrder was set");
    }
    return rc_flag;
}

//! Root::flagOn(object o): QoreClass::setConstructorRunsBaseClassConstructors() for the class of \a o
QoreValue probe_flag_on(const QoreMethod& method, const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    HARD_QORE_VALUE_PARAM(obj, QoreObject, args, 0);
    QoreClass* qc = const_cast<QoreClass*>(obj->getClass());
    int64 rc_flag = qc->setConstructorRunsBaseClassConstructors();
    if (qc->constructorRunsBaseClassConstructors()) {
        xsink->raiseException("BASECTORPROBE-ERROR", "the flag of %s was set", qc->getName());
    }
    return rc_flag;
}

//! Root::flags(): QoreClass::constructorRunsBaseClassConstructors() for Root and Child
QoreValue probe_flags(const QoreMethod& method, const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(boolTypeInfo), xsink);
    rv->setKeyValue("Root", root_cls->constructorRunsBaseClassConstructors(), xsink);
    rv->setKeyValue("Child", child_cls->constructorRunsBaseClassConstructors(), xsink);
    return rv.release();
}

//! Root::flagOf(object o): QoreClass::constructorRunsBaseClassConstructors() for the class of \a o
QoreValue probe_flag_of(const QoreMethod& method, const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    HARD_QORE_VALUE_PARAM(obj, QoreObject, args, 0);
    return obj->getClass()->constructorRunsBaseClassConstructors();
}

//! Root::constructOnUser(object o): constructs an object of a builtin class with the flag whose base class is the
//! class of \a o, and whose constructor gives Root the argument 9
QoreValue probe_construct_on_user(const QoreMethod& method, const void* ptr, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    HARD_QORE_VALUE_PARAM(obj, QoreObject, args, 0);
    bool root_first = get_param_value(args, 1).getAsBool();
    QoreClass* user_cls = const_cast<QoreClass*>(obj->getClass());
    // the class lives in a namespace of its own, which deletes it when the object has been released
    QoreNamespace tmp_ns("BaseCtorProbeOnUser");
    QoreClassHolder holder(new QoreClass("OnUser", "::BaseCtorProbeOnUser::OnUser"));
    QoreClass* on_user = holder;
    if (root_first) {
        on_user->addBaseClass(root_cls);
    }
    on_user->addBaseClass(user_cls);
    if (on_user->setConstructorRunsBaseClassConstructors()) {
        xsink->raiseException("BASECTORPROBE-ERROR", "the flag of OnUser was refused");
        return QoreValue();
    }
    on_user->addConstructor(nullptr, on_user_constructor);
    tmp_ns.addSystemClass(holder.release());
    ReferenceHolder<QoreObject> o(on_user->execConstructor(nullptr, xsink), xsink);
    return QoreValue();
}

//! returns a new class of the module named \a name
QoreClass* make_class(const char* name) {
    return new QoreClass(name, (std::string("::Qore::BaseCtorProbe::") + name).c_str());
}

//! sets the flag of a class before its constructors are added; returns -1 with an exception if it was refused
int set_flag(QoreClass* qc, ExceptionSink& xsink) {
    int rc = qc->setConstructorRunsBaseClassConstructors();
    assert(!rc);
    if (rc) {
        xsink.raiseException("BASECTORPROBE-ERROR", "the flag of %s was refused", qc->getName());
    }
    return rc;
}

void basectorprobe_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    QoreClassHolder root_holder(make_class("Root"));
    QoreClass* root = root_holder;
    root->addConstructor(nullptr, root_constructor);
    root->addConstructor(nullptr, root_int_constructor, Public, QCF_NO_FLAGS, QDOM_DEFAULT, {bigIntTypeInfo},
        {QoreValue()}, {"i"});
    root->setDestructor(nullptr, root_destructor);
    root->addStaticMethod(nullptr, "takeLog", probe_take_log, Public, QCF_NO_FLAGS, QDOM_DEFAULT, listTypeInfo);
    root->addStaticMethod(nullptr, "live", probe_live, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    root->addStaticMethod(nullptr, "execOn", probe_exec_on, Public, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo,
        {objectTypeInfo}, {QoreValue()}, {"o"});
    root->addStaticMethod(nullptr, "lateFlag", probe_late_flag, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    root->addStaticMethod(nullptr, "lateOrder", probe_late_order, Public, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo);
    root->addStaticMethod(nullptr, "flagOn", probe_flag_on, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo,
        {objectTypeInfo}, {QoreValue()}, {"o"});
    root->addStaticMethod(nullptr, "flags", probe_flags, Public, QCF_NO_FLAGS, QDOM_DEFAULT, hashTypeInfo);
    root->addStaticMethod(nullptr, "flagOf", probe_flag_of, Public, QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo,
        {objectTypeInfo}, {QoreValue()}, {"o"});
    root->addStaticMethod(nullptr, "constructOnUser", probe_construct_on_user, Public, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo, {objectTypeInfo, boolTypeInfo}, {QoreValue(), QoreValue(false)}, {"o", "root_first"});
    root_cls = root;
    ProbeNs.addSystemClass(root_holder.release());

    QoreClassHolder plain_holder(make_class("Plain"));
    plain_cls = plain_holder;
    ProbeNs.addSystemClass(plain_holder.release());

    QoreClassHolder mid_holder(make_class("Mid"));
    QoreClass* mid = mid_holder;
    mid->addBaseClass(root);
    mid->addConstructor(nullptr, mid_constructor);
    mid_cls = mid;
    ProbeNs.addSystemClass(mid_holder.release());

    QoreClassHolder other_holder(make_class("Other"));
    other_cls = other_holder;
    other_cls->addConstructor(nullptr, other_constructor);
    ProbeNs.addSystemClass(other_holder.release());

    QoreClassHolder child_holder(make_class("Child"));
    QoreClass* child = child_holder;
    child->addBaseClass(root);
    child->addBaseClass(plain_cls);
    // before the constructors are added
    if (set_flag(child, xsink)) {
        return;
    }
    child->addConstructor(nullptr, child_constructor);
    child->addConstructor(nullptr, child_constructor, Public, QCF_USES_EXTRA_ARGS, QDOM_DEFAULT, {stringTypeInfo},
        {QoreValue()}, {"mode"});
    child_cls = child;
    ProbeNs.addSystemClass(child_holder.release());

    // the q_constructor_t form, called directly (one variant without parameters) or with CodeEvaluationHelper
    QoreClassHolder direct_holder(make_class("Direct"));
    QoreClass* direct = direct_holder;
    direct->addBaseClass(root);
    if (set_flag(direct, xsink)) {
        return;
    }
    direct->addConstructor(direct_constructor);
    QoreClassHolder simple_holder(make_class("Simple"));
    QoreClass* simple = simple_holder;
    simple->addBaseClass(root);
    if (set_flag(simple, xsink)) {
        return;
    }
    simple->addConstructor(simple_constructor, Public, QCF_NO_FLAGS, QDOM_DEFAULT, 1, bigIntTypeInfo,
        QORE_PARAM_NO_ARG, "i");
    QoreClassHolder far_holder(make_class("Far"));
    QoreClass* far = far_holder;
    far->addBaseClass(mid_cls);
    if (set_flag(far, xsink)) {
        return;
    }
    far->addConstructor(nullptr, far_constructor, Public, QCF_NO_FLAGS, QDOM_DEFAULT, {bigIntTypeInfo},
        {QoreValue()}, {"i"});
    QoreClassHolder child2_holder(make_class("Child2"));
    QoreClass* child2 = child2_holder;
    child2->addBaseClass(child_cls);
    if (set_flag(child2, xsink)) {
        return;
    }
    child2->addConstructor(nullptr, child2_constructor, Public, QCF_NO_FLAGS, QDOM_DEFAULT, {stringTypeInfo},
        {QoreValue()}, {"mode"});
    QoreClassHolder virt_holder(make_class("VirtChild"));
    QoreClass* virt = virt_holder;
    virt->addBuiltinVirtualBaseClass(root);
    if (set_flag(virt, xsink)) {
        return;
    }
    virt->addConstructor(nullptr, virt_child_constructor);
    QoreClassHolder lone_holder(make_class("Lone"));
    QoreClass* lone = lone_holder;
    if (set_flag(lone, xsink)) {
        return;
    }
    lone->addConstructor(nullptr, lone_constructor, Public, QCF_NO_FLAGS, QDOM_DEFAULT, {stringTypeInfo},
        {QoreValue()}, {"mode"});
    QoreClassHolder no_ctor_holder(make_class("NoCtor"));
    QoreClass* no_ctor = no_ctor_holder;
    no_ctor->addBaseClass(root);
    // the flag makes it a builtin class; it has no constructor
    if (set_flag(no_ctor, xsink)) {
        return;
    }
    no_ctor->addStaticMethod(nullptr, "flags", probe_flags, Public, QCF_NO_FLAGS, QDOM_DEFAULT, hashTypeInfo);

    // the lexical semantic policy of a base class argument list for a base class that the constructor gives no
    // arguments to
    QoreClassHolder soft_holder(make_class("Soft"));
    soft_cls = soft_holder;
    soft_cls->addConstructor(soft_constructor, Public, QCF_NO_FLAGS, QDOM_DEFAULT, 1, softBoolTypeInfo,
        QORE_PARAM_NO_ARG, "b");
    ProbeNs.addSystemClass(soft_holder.release());
    QoreClassHolder soft_direct_holder(make_class("SoftDirect"));
    QoreClass* soft_direct = soft_direct_holder;
    soft_direct->addBaseClass(soft_cls);
    if (set_flag(soft_direct, xsink)) {
        return;
    }
    soft_direct->addConstructor(soft_direct_constructor);
    QoreClassHolder soft_ext_holder(make_class("SoftExt"));
    QoreClass* soft_ext = soft_ext_holder;
    soft_ext->addBaseClass(soft_cls);
    if (set_flag(soft_ext, xsink)) {
        return;
    }
    soft_ext->addConstructor(nullptr, soft_ext_constructor);
    ProbeNs.addSystemClass(direct_holder.release());
    ProbeNs.addSystemClass(simple_holder.release());
    ProbeNs.addSystemClass(far_holder.release());
    ProbeNs.addSystemClass(child2_holder.release());
    ProbeNs.addSystemClass(virt_holder.release());
    ProbeNs.addSystemClass(lone_holder.release());
    ProbeNs.addSystemClass(no_ctor_holder.release());
    ProbeNs.addSystemClass(soft_direct_holder.release());
    ProbeNs.addSystemClass(soft_ext_holder.release());
}

void basectorprobe_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    qns->addNamespace(ProbeNs.copy());
}

void basectorprobe_module_delete() {
}
}

extern "C" DLLEXPORT void basectorprobe_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "basectorprobe";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "test module for builtin constructors that run the constructors of their base classes";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = basectorprobe_module_init;
    mod_info.ns_init = basectorprobe_module_ns_init;
    mod_info.del = basectorprobe_module_delete;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}
