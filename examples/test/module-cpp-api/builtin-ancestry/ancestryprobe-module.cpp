/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file ancestryprobe-module.cpp test binary module that creates builtin classes at run time in the order of qore#7614

    Test scaffolding for the completion of the ancestry of builtin subclasses (qore#7614): the module
    \c ancestryprobe is built into the build tree but never installed.  Like the jni module, which creates the Qore
    classes of Java classes lazily, its functions create builtin classes at run time with the C++ API in an order where
    a subclass is created while its parent class is still getting base classes: class \c A is created; while its base
    classes are added, \c B is created with \c A as a parent class, initialized and registered; then \c A gets more
    base classes and is initialized and registered.  Each function returns a hash of the results of its checks, which
    the test compares with the expected values:
    - <tt>AncestryProbe::gap(bool virt)</tt>: the ancestry of \c B and of \c C (created with \c B as a parent class in
      the gap), and an object of \c B: \c instanceof, the private data of a later ancestor and of its own parent class
      (virtual inheritance: set by \c B and shared with its virtual ancestors), a method of a later ancestor and the
      destructor of a later ancestor (non-virtual inheritance: set by the later ancestor's constructor)
    - <tt>AncestryProbe::order(bool gap)</tt>: the order of the ancestors of \c B (non-virtual inheritance), and the
      order in which the destructors and copy methods of the ancestors run for an object of \c B; with \c gap false,
      \c B is created after \c A is complete (the reference)
    - <tt>AncestryProbe::twoOpenParents()</tt>: \c B inherits two classes that are both still getting base classes
    - <tt>AncestryProbe::rescan()</tt>: QoreClass::rescanParents() on \c B before and after \c A is complete
    - <tt>AncestryProbe::deletedSubclass()</tt>: \c B and \c C are deleted before \c A gets its later base classes
    - <tt>AncestryProbe::neverClosed()</tt>: \c A is never initialized and its reference is released; \c B keeps the
      ancestors that \c A had and stays registered with it, not final (debug builds:
      \c qore_dbg_class_ancestry_final()), and a subclass of \c B made then is not final either
    - <tt>AncestryProbe::rescanReaders(int n)</tt>: QoreClass::rescanParents() grows the list of a closed class while
      another thread reads it (with the test hook, as for concurrentReaders())
    - <tt>AncestryProbe::rescanPlainReaders(int n)</tt>: as rescanReaders(), with the parent class a plain QoreClass that
      gets base classes after it was inherited, so that the rescan does not lock the registry of ancestries
    - <tt>AncestryProbe::rescanDeep()</tt>: a rescan that reaches a registered class three levels down through
      out-of-date lists takes the lock of the registry (checked with \c qore_dbg_ancestry_registry_locked())
    - <tt>AncestryProbe::concurrentReaders(int n)</tt>: \c A gets \a n later base classes while another thread reads
      the ancestors of \c B; in a debug build, the reader takes a snapshot of the ancestors before \c A is complete and
      reads it, and the new list, while the completion holds the new list published (the libqore test hook
      \c qore_dbg_set_ancestry_publish_hook(), looked up with \c dlsym())
    - <tt>AncestryProbe::gapProgram(code cb)</tt>: the classes are created in a namespace of the calling Program;
      \c cb is called in the gap with the path of \c B (to import \c B into another Program and to parse a subclass
      of it there); <tt>AncestryProbe::checkObject(object o)</tt> checks an object of such a class afterwards; the
      hash has the path of \c B and the names of the later ancestors too
    - <tt>AncestryProbe::lateReplaced(Program target, code cb)</tt>: \c C inherits \c A and \c B; \c B gets a later
      base class, and then \c A gets the import copy of that class from \a target, which has the same class ID: the
      list of \c C keeps the copy instead; \c cb is called at each stage with its name and the path of the later class
    - <tt>AncestryProbe::copyFault(Program target, Program source, string path, *string new_name, bool inject,
      int step)</tt>: imports a class with a fault (std::bad_alloc) at the numbered point \a step of its copy, with the
      libqore debug function \c qore_dbg_class_copy_fault(), which returns the state of the source class before and
      after the import (qore#7708)
    - <tt>AncestryProbe::copyFaultGap(Program target, int step)</tt>: as copyFault(), for a builtin class with managed
      user data, a system constructor, methods, a member and a static variable, imported while its parent class is
      still getting base classes, after a first import without a fault (whose copies the \c new_copy pointers of
      the source class must point to again after a failed import)
    - <tt>AncestryProbe::staticVarCopy(Program target, Program source, string path, string var, auto value,
      int step)</tt>: as copyFault(), while the copy of the static variable \a var tries to assign \a value to the
      source variable when its value is copied, with the libqore debug functions
      \c qore_dbg_set_static_var_copy_hook(), \c qore_dbg_class_static_var() and
      \c qore_dbg_static_var_try_replace() (qore#7843)
    - <tt>AncestryProbe::staticVarInit(Program target, Program source, string path, string var, string func)</tt>:
      calls \a func, whose first read of the static variable \a var runs its deferred initializer; the class is
      imported into \a target after the initializer is evaluated and before its value is stored, and the store is
      checked to hold the write lock of the variable, with the libqore debug functions
      \c qore_dbg_set_static_var_init_hook() and \c qore_dbg_static_var_write_locked() (qore#7876)
    - <tt>AncestryProbe::importReleasedFault(Program target, Program source, string path, int step)</tt>: imports a
      class into a Program whose constants and static variable values are released, with a fault at the numbered
      point \a step, with the libqore debug function \c qore_dbg_class_import_released_fault() (qore#7840)
    - <tt>AncestryProbe::copyListFault(Program source, *string ns_path, int mode, int step)</tt>: copies the
      classes of a namespace of \a source as the copy of a namespace does (in the way that \a mode gives), with a fault
      (std::bad_alloc) at the numbered point \a step of the copy, with the libqore debug function
      \c qore_dbg_class_list_copy_fault(), which returns the state of the classes before and after the copy
      (qore#7841)
    - <tt>AncestryProbe::copyResolve()</tt>: the classes of a scenario are copied and the copies are resolved as the
      copy of a whole namespace does, with the libqore debug function \c qore_dbg_copy_and_resolve_classes(), while
      the parent class of a class is still getting base classes and once it is complete (qore#7704)
    - <tt>AncestryProbe::lateMembers(bool virt)</tt>: \c A gets a later ancestor with a member with an initial value,
      and a member of its own after it is closed and before it is registered (as the jni module adds the fields of a
      Java class); the members of \c A, \c B and \c C (created in the gap) and their objects (qore#7701)
    - <tt>AncestryProbe::lateAbstract(string mode)</tt>: the abstract methods of \c A, \c B and \c C when \c A gets a
      later interface with an abstract method (\c "interface"), a later class that implements the abstract method of
      an earlier interface (\c "implementer"), or the method that implements it after it is closed, followed by
      QoreClass::runtimeResolveAbstractMethods(), as the jni module does (\c "jni", and \c "jni-resolve" where \c B
      resolves its abstract methods with it in the gap as well) (qore#7702)
    - <tt>AncestryProbe::memberReaders(int n)</tt>: \c A gets \a n later ancestors, each with a member, while another
      thread reads the members of \c B; in a debug build, the reader holds an iterator of the members of \c B made
      before \c A is complete and reads it, the new members and an object of \c B while the completion holds the new
      members published (the libqore test hook \c qore_dbg_set_member_publish_hook()) (qore#7701)
    - <tt>AncestryProbe::openIntermediate(bool a_first)</tt>, <tt>AncestryProbe::twoOpenParentsMembers(bool
      a1_first)</tt>: the members of a subclass of an open class that inherits an open class, and of a subclass of
      two open classes, completed in either order (qore#7701)
    - <tt>AncestryProbe::contextStorageRace()</tt>: the list of the members that a class context has a storage of
      in an object of \c B, built by another thread while \c A is completed, is not cached (qore#7701)
    - <tt>AncestryProbe::abandonedParent()</tt>: a parent class that is not registered but finalized with
      QoreClass::finalizeBuiltinWithoutRegistration() completes the members of its subclass (qore#7701)
    - <tt>AncestryProbe::lateAccessor()</tt>, <tt>AncestryProbe::copyAccessorRace(Program target, code cb)</tt>: a
      later ancestor with a member with accessors, read by B and C, and by an import copy of B made while another
      thread completes A (qore#7701)
    - <tt>AncestryProbe::gapObject()</tt>: an object of B created in the gap, used once A is complete (qore#7701)
    - <tt>AncestryProbe::hiddenMember(string mode)</tt>: a member of B that A declares private:internal and an
      ancestor of A declares as well, built again as in a B created once A is complete (qore#7701)
    - <tt>AncestryProbe::retiredCopy(code cb)</tt>: an import copy of B made in the gap is retired before A is
      complete (qore#7701)
    - <tt>AncestryProbe::copyInGap(Program target, code cb, bool abstract)</tt>: \c B is imported into \a target by
      \a cb in the gap; the copy gets the members and abstract methods of the later ancestors of \c A once \c A is
      complete (qore#7701, qore#7702)
    - <tt>AncestryProbe::abstractResolveWait(Program p1, Program p2)</tt>,
      <tt>AncestryProbe::abstractResolveOnce(list<Program> pgms, int calls)</tt>,
      <tt>AncestryProbe::abstractResolveConcurrent(list<Program> pgms)</tt>: threads copy a class (sharing its private
      data, as the jni module adds a class to a Program) and resolve the abstract methods of the copies at the same
      time; the resolutions are serialized, and a resolved class whose methods did not change is not written again
      (qore#7993)
    - <tt>AncestryProbe::abstractResolveAddSystemWait(Program p1, Program p2)</tt>,
      <tt>AncestryProbe::abstractResolveAddSystemConcurrent(list<Program> pgms, int calls)</tt>: threads add copies
      of a class to their Programs (QoreNamespace::addSystemClass()) while the copies are resolved and a method of
      the class is called; the flags of a system class are not written again (qore#7993)
    - <tt>AncestryProbe::classNamespaceRace(int point)</tt>, <tt>AncestryProbe::classNamespaceEntered()</tt>,
      <tt>AncestryProbe::classNamespaceMethodCall()</tt>, <tt>AncestryProbe::classNamespaceWriterWait()</tt>,
      <tt>AncestryProbe::classNamespaceConcurrent(int threads, int rounds, int reads)</tt>: the namespace of copies
      of a class (sharing its private data) is read while the Program whose namespace declared the class is destroyed;
      a reader must not use the namespace destroyed (qore#8155)
    - <tt>AncestryProbe::abstractResolveParentLater(Program pgm)</tt>: a class resolved while its parent class lacks
      the implementation of an abstract method is resolved again by the resolution of a copy once the parent class has
      it (qore#7993)
    - <tt>AncestryProbe::abstractResolveChain(Program pgm, string shape, bool publish_first)</tt>,
      <tt>AncestryProbe::abstractResolveBaseLater(Program pgm)</tt>,
      <tt>AncestryProbe::abstractResolveRelaxed(Program pgm)</tt>: a class is resolved again once an
      ancestor created a method (chains of three and four levels and a diamond, by one copy of each class, the lowest
      first), once a base class is added to an ancestor, and once its relaxed matching is set (qore#7993)
    - <tt>AncestryProbe::abstractResolveFault(int step, bool own, bool retry)</tt>: a resolution that fails at a fault
      point leaves the abstract variant pending, no method half added, and the references balanced, for a class
      resolved again or destroyed (qore#7993)
    - <tt>AncestryProbe::memberMapFaults()</tt>: the changes of member maps whose members were built again, with the
      build of their new index failing (qore#7701)
    - <tt>AncestryProbe::lateAccessorFault()</tt>: a member with accessors added to a finalized class, as the jni
      module adds the fields of a Java class, with the build of the new index failing (qore#7701)
    - <tt>AncestryProbe::openAccessorFault()</tt>: a member with accessors added to a class that is not finalized,
      with the update of its index failing (qore#7701)
    - <tt>AncestryProbe::lateAbstractCases(string shape, bool published, bool local, bool sub)</tt>: the abstract
      method of a later interface of \c A that another parent class of \c B implements, reached or not by a call of
      \c B, with or without a method of \c B of its own, for \c B published in the gap or not, or not published
      with a published subclass (qore#7702)
    - <tt>AncestryProbe::abstractPublishWait()</tt>: a thread that publishes \c B waits for the completion of the
      abstract methods of \c B, which found it not published, to end (qore#7702)
    - <tt>AncestryProbe::abstractParentDropped()</tt>: the reference to one of the two open parent classes of \c B
      is released before it is complete; \c B stays registered with it (qore#7702)
    - <tt>AncestryProbe::parentReleasedCompleted()</tt>: the open parent class of \c B, released by its owner, is
      kept by \c B and completes \c B when it is completed (qore#8487)
    - <tt>AncestryProbe::abstractCompleteWait(Program pgm)</tt>: the completion of the abstract methods of a published
      \c B waits, with the lock of the registry of the data held, for a thread that calls methods of \c B and for a
      thread that holds the parse lock of \a pgm and waits for the lock to read the abstract methods of \c B
      (\c qore_dbg_set_abstract_complete_hook(); qore#7702)
    - <tt>AncestryProbe::abstractStagedIdempotent(Program pgm, int calls)</tt>: the completion and the resolutions of
      a published class write none of its methods and inheritance lists, and resolve once (qore#7702)
    - <tt>AncestryProbe::abstractResolveShared(bool deferred)</tt>: a class that a published subclass reaches is
      resolved again, when it is registered or after it and its subclass are complete, without a change to its
      methods (qore#7702)
    - <tt>AncestryProbe::abstractBaseLaterShared(int mode)</tt>: a class added to an open class (or to its open
      parent class) that a published subclass reaches is resolved when it is registered without a change to its
      methods (qore#7702)
    - <tt>AncestryProbe::lateAbstractAccess(bool published, bool own)</tt>: a later abstract method that another
      parent class of \c B, inherited privately, implements with the access of the abstract declaration, or with a
      method of \c B of its own that has another signature (qore#7702, qore#7277)
    - <tt>AncestryProbe::copyAbstractRace(Program target, code cb, int point)</tt>: an import copy of \c B made while
      another thread completes \c A with a later interface gets its abstract methods (qore#7702)
    - <tt>AncestryProbe::lateAbstractStress(list<Program> pgms, int rounds, int iterations)</tt>: threads use a
      published \c B while its abstract methods are completed, with no test hook, for ThreadSanitizer (qore#7702)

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

#include <dlfcn.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <vector>
#include <cassert>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

// A module must release the class even when it still has a registered subclass (qore#8497).
static_assert(!std::is_destructible<QoreBuiltinClass>::value, "a module must not delete a builtin class");
static_assert(std::has_virtual_destructor<QoreBuiltinClass>::value, "derived class cleanup must be virtual");

namespace {
//! the namespace of the module
QoreNamespace* module_ns = nullptr;
//! the sequence of the names of the classes created
std::atomic<int64> class_seq{0};
//! the number of times the destructor of a later ancestor has run
std::atomic<int64> late_destructor_count{0};

//! the value that the private data of a later ancestor holds
constexpr int64 LateValue = 42;

//! the private data of the classes created as later ancestors
class LateData : public AbstractPrivateData {
public:
    int64 value = LateValue;
};

void late_constructor(const QoreMethod& method, const void*, QoreObject* self, const QoreListNode*, RuntimeConfig&,
        ExceptionSink*) {
    self->setPrivate(method.getClass()->getID(), new LateData);
}

void late_destructor(QoreObject*, AbstractPrivateData* data, RuntimeConfig&, ExceptionSink* xsink) {
    ++late_destructor_count;
    data->deref(xsink);
}

QoreValue late_value(QoreObject*, AbstractPrivateData* data, const QoreListNode*, RuntimeConfig&, ExceptionSink*) {
    return static_cast<LateData*>(data)->value;
}

//! the log of the destructors and copy methods of the classes of order(), by the roles of the classes
std::mutex order_lock;
std::vector<std::string> order_log;
//! the roles of the classes of order() and twoOpenParents(), by class ID
std::map<qore_classid_t, std::string> roles;

void order_log_add(const std::string& entry) {
    std::lock_guard<std::mutex> al(order_lock);
    order_log.push_back(entry);
}

void order_constructor(const QoreMethod& method, const void*, QoreObject* self, const QoreListNode*, RuntimeConfig&,
        ExceptionSink*) {
    self->setPrivate(method.getClass()->getID(), new LateData);
}

void order_destructor(const QoreClass&, const void* ptr, QoreObject*, AbstractPrivateData* data, RuntimeConfig&,
        ExceptionSink* xsink) {
    order_log_add(std::string("destructor ") + static_cast<const char*>(ptr));
    data->deref(xsink);
}

void order_copy(const QoreClass& thisclass, const void* ptr, QoreObject* self, QoreObject*, AbstractPrivateData*,
        RuntimeConfig&, ExceptionSink*) {
    order_log_add(std::string("copy ") + static_cast<const char*>(ptr));
    self->setPrivate(thisclass.getID(), new LateData);
}

//! returns the roles of the class and of its ancestors in the order of the class's list of ancestors
QoreListNode* roles_of(const QoreClass& qc) {
    ReferenceHolder<QoreListNode> l(new QoreListNode(stringTypeInfo), nullptr);
    QoreClassHierarchyIterator i(qc);
    std::lock_guard<std::mutex> al(order_lock);
    while (i.next()) {
        auto ri = roles.find(i.get().getID());
        l->push(new QoreStringNode(ri == roles.end() ? std::string("?") : ri->second), nullptr);
    }
    return l.release();
}

//! the classes of a scenario, which are deleted with its namespace
/** The namespace has no root namespace: the classes registered in it are finalized as a module's classes are
    (QoreNamespace::addSystemClass()), and are reachable only from the scenario; with a namespace of the calling
    Program, the classes are registered in it and live with it
*/
class Scenario {
public:
    Scenario() : ns(new QoreNamespace("AncestryProbeScenario")), owned(true) {
    }

    explicit Scenario(QoreNamespace* pgm_ns) : ns(pgm_ns), owned(false) {
    }

    ~Scenario() {
        if (owned) {
            delete ns;
        }
    }

    Scenario(const Scenario&) = delete;
    Scenario& operator=(const Scenario&) = delete;

    //! returns a new builtin class whose base classes are still to be added
    QoreClass* create(const char* prefix) {
        std::string name = prefix + std::to_string(++class_seq);
        std::string path = "AncestryProbeScenario::" + name;
        return new QoreBuiltinClass(name.c_str(), path.c_str());
    }

    //! returns a new class that is a later ancestor: it sets private data in its constructor, frees it in its
    //! destructor and has a method that returns a value of the private data; registered when returned
    QoreClass* createLate(QoreClass* parent) {
        QoreClass* qc = create("Late");
        if (parent) {
            qc->addBaseClass(parent, true);
        }
        qc->addConstructor(nullptr, late_constructor);
        qc->setDestructor(late_destructor);
        qc->addMethod("lateValue", late_value, Public, QCF_CONSTANT, QDOM_DEFAULT, bigIntTypeInfo);
        add(qc);
        return qc;
    }

    //! returns a new class for order(), whose destructor and copy method log the role \a role; with \a parent as its
    //! non-virtual parent class if not nullptr; registered when returned unless \a open
    QoreClass* createOrdered(const char* role, QoreClass* parent, bool open = false) {
        QoreClass* qc = create("O");
        {
            std::lock_guard<std::mutex> al(order_lock);
            roles[qc->getID()] = role;
        }
        if (parent) {
            qc->addBaseClass(parent, false);
        }
        qc->addConstructor(nullptr, order_constructor);
        qc->setDestructor(role, order_destructor);
        qc->setCopy(role, order_copy);
        if (!open) {
            add(qc);
        }
        return qc;
    }

    //! registers the class, which finalizes it
    void add(QoreClass* qc) {
        ns->addSystemClass(qc);
    }

    //! returns the path of a class registered in the namespace
    std::string path(const QoreClass* qc) const {
        return std::string(ns->getName()) + "::" + qc->getName();
    }

private:
    QoreNamespace* ns;
    bool owned;
};

//! returns true if \a qc has \a ancestor among its ancestors
bool has_ancestor(const QoreClass* qc, const QoreClass* ancestor) {
    return qc->getClass(ancestor->getID()) != nullptr;
}

//! AncestryProbe::gap(bool virt): the ancestry of a subclass created while its parent class gets base classes
QoreValue f_gap(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    bool virt = HARD_QORE_VALUE_BOOL(args, 0);
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;

    // the ancestors that A has when B inherits it, and those that A gets afterwards
    QoreClass* early = s.create("Early");
    s.add(early);
    QoreClass* late_parent = s.createLate(nullptr);
    QoreClass* late = s.createLate(late_parent);
    QoreClass* plain = s.create("Plain");
    s.add(plain);

    // A is created and gets its first base class
    QoreClass* a = s.create("A");
    a->addBaseClass(early, virt);

    // while A's base classes are added, B is created with A as a parent class, initialized and registered
    QoreClass* b = s.create("B");
    b->addBaseClass(a, virt);
    if (virt) {
        // the constructors of virtual base classes are not run: B sets the private data, which its virtual ancestors
        // share (qore_object_private::addVirtualPrivateData() with the ancestors in B's list)
        b->addConstructor(nullptr, late_constructor);
        b->setDestructor(late_destructor);
    }
    b->initializeBuiltin();
    s.add(b);
    // C is created with B as a parent class in the gap
    QoreClass* c = s.create("C");
    c->addBaseClass(b, virt);
    c->initializeBuiltin();
    s.add(c);
    rv->setKeyValue("b_late_before", has_ancestor(b, late), nullptr);

    // A gets its later base classes and is initialized and registered
    a->addBaseClass(late, virt);
    a->addBaseClass(plain, false);
    a->initializeBuiltin();
    s.add(a);

    rv->setKeyValue("b_early", has_ancestor(b, early), nullptr);
    rv->setKeyValue("b_late", has_ancestor(b, late), nullptr);
    rv->setKeyValue("b_late_parent", has_ancestor(b, late_parent), nullptr);
    rv->setKeyValue("b_plain", has_ancestor(b, plain), nullptr);
    rv->setKeyValue("c_late", has_ancestor(c, late), nullptr);
    rv->setKeyValue("c_late_parent", has_ancestor(c, late_parent), nullptr);
    rv->setKeyValue("c_plain", has_ancestor(c, plain), nullptr);
    rv->setKeyValue("c_a", has_ancestor(c, a), nullptr);

    // the hierarchy iterator visits each later ancestor
    {
        int64 late_seen = 0;
        QoreClassHierarchyIterator i(*b);
        while (i.next()) {
            const QoreClass& qc = i.get();
            if (&qc == late || &qc == late_parent || &qc == plain) {
                ++late_seen;
            }
        }
        rv->setKeyValue("b_iterated_late", late_seen, nullptr);
    }

    // an object of B: with non-virtual inheritance, its constructor runs the constructor of the later ancestor, which
    // sets private data that needs the later ancestor in the ancestry of B (qore_object_private::
    // addVirtualPrivateData()); without it, a debug build fails an assertion, so the object is only created if the
    // ancestry is complete; with virtual inheritance, B's constructor sets the private data, which the later ancestors
    // share if they are in the ancestry of B
    if (has_ancestor(b, late) && (!virt || has_ancestor(b, late_parent))) {
        int64 dcount = late_destructor_count.load();
        {
            ReferenceHolder<QoreObject> obj(b->execConstructor(nullptr, xsink), xsink);
            if (*xsink) {
                return QoreValue();
            }
            rv->setKeyValue("obj_instanceof_late", obj->validInstanceOf(*late), nullptr);
            rv->setKeyValue("obj_instanceof_plain", obj->validInstanceOf(*plain), nullptr);
            {
                AbstractPrivateData* pd = obj->getReferencedPrivateData(late->getID(), xsink);
                rv->setKeyValue("obj_late_data", pd ? static_cast<LateData*>(pd)->value : -1, nullptr);
                if (pd) {
                    pd->deref(xsink);
                }
            }
            if (virt) {
                AbstractPrivateData* pd = obj->getReferencedPrivateDataIfExists(late_parent->getID());
                rv->setKeyValue("obj_late_parent_data", pd ? static_cast<LateData*>(pd)->value : -1, nullptr);
                if (pd) {
                    pd->deref(xsink);
                }
            }
            ValueHolder v(obj->evalMethod("lateValue", nullptr, xsink), xsink);
            if (*xsink) {
                return QoreValue();
            }
            rv->setKeyValue("obj_late_value", v->getAsBigInt(), nullptr);
            obj->doDelete(xsink);
        }
        rv->setKeyValue("late_destructors", late_destructor_count.load() - dcount, nullptr);
    }
    return rv.release();
}

//! AncestryProbe::order(bool gap): the order of the ancestors and of their destructors and copy methods
/** Non-virtual inheritance: B inherits A; A inherits E1 (which inherits E0), then L1 (which inherits L0) and L2; with
    \a gap, B is created after A gets E1 and before it gets L1 and L2.  A build from scratch has the list
    E0, E1, L0, L1, L2, A: the destructors run in the reverse order, the copy methods in this order.
*/
QoreValue f_order(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    bool gap = HARD_QORE_VALUE_BOOL(args, 0);
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* e0 = s.createOrdered("E0", nullptr);
    QoreClass* e1 = s.createOrdered("E1", e0);
    QoreClass* l0 = s.createOrdered("L0", nullptr);
    QoreClass* l1 = s.createOrdered("L1", l0);
    QoreClass* l2 = s.createOrdered("L2", nullptr);
    QoreClass* a = s.createOrdered("A", nullptr, true);
    a->addBaseClass(e1, false);
    QoreClass* b = nullptr;
    auto make_b = [&]() {
        b = s.create("B");
        {
            std::lock_guard<std::mutex> al(order_lock);
            roles[b->getID()] = "B";
        }
        b->addBaseClass(a, false);
        b->initializeBuiltin();
        s.add(b);
    };
    if (gap) {
        make_b();
    }
    a->addBaseClass(l1, false);
    a->addBaseClass(l2, false);
    a->initializeBuiltin();
    s.add(a);
    if (!gap) {
        make_b();
    }
    rv->setKeyValue("ancestors", roles_of(*b), nullptr);
    {
        std::lock_guard<std::mutex> al(order_lock);
        order_log.clear();
    }
    {
        ReferenceHolder<QoreObject> obj(b->execConstructor(nullptr, xsink), xsink);
        if (*xsink) {
            return QoreValue();
        }
        ValueHolder copy(obj->evalMethod("copy", nullptr, xsink), xsink);
        if (*xsink) {
            return QoreValue();
        }
        obj->doDelete(xsink);
        if (copy->getType() == NT_OBJECT) {
            copy->get<QoreObject>()->doDelete(xsink);
        }
    }
    ReferenceHolder<QoreListNode> dlog(new QoreListNode(stringTypeInfo), xsink);
    ReferenceHolder<QoreListNode> clog(new QoreListNode(stringTypeInfo), xsink);
    {
        std::lock_guard<std::mutex> al(order_lock);
        // the destructors of the original object, which is deleted first
        bool first_destructors = true;
        for (const std::string& e : order_log) {
            if (!e.compare(0, 5, "copy ")) {
                clog->push(new QoreStringNode(e.substr(5)), nullptr);
            } else if (first_destructors) {
                dlog->push(new QoreStringNode(e.substr(11)), nullptr);
                if (dlog->size() == 6) {
                    first_destructors = false;
                }
            }
        }
    }
    rv->setKeyValue("destructors", dlog.release(), nullptr);
    rv->setKeyValue("copies", clog.release(), nullptr);
    return rv.release();
}

//! AncestryProbe::twoOpenParents(): a class that inherits two classes that are still getting base classes
QoreValue f_two_open_parents(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* l1 = s.createOrdered("L1", nullptr);
    QoreClass* l2 = s.createOrdered("L2", nullptr);
    QoreClass* a1 = s.createOrdered("A1", nullptr, true);
    QoreClass* a2 = s.createOrdered("A2", nullptr, true);
    QoreClass* b = s.create("B");
    {
        std::lock_guard<std::mutex> al(order_lock);
        roles[b->getID()] = "B";
    }
    b->addBaseClass(a1, true);
    b->addBaseClass(a2, true);
    b->initializeBuiltin();
    s.add(b);
    a1->addBaseClass(l1, true);
    a1->initializeBuiltin();
    s.add(a1);
    // B is still registered with A2: it has what A1 got, but not what A2 gets
    rv->setKeyValue("after_a1", roles_of(*b), nullptr);
    a2->addBaseClass(l2, true);
    a2->initializeBuiltin();
    s.add(a2);
    rv->setKeyValue("after_a2", roles_of(*b), nullptr);
    return rv.release();
}

//! AncestryProbe::rescan(): QoreClass::rescanParents() on a class whose parent class gets base classes, and after
QoreValue f_rescan(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* early = s.create("Early");
    s.add(early);
    QoreClass* late = s.createLate(nullptr);
    QoreClass* a = s.create("A");
    a->addBaseClass(early, true);
    QoreClass* b = s.create("B");
    b->addBaseClass(a, true);
    b->initializeBuiltin();
    s.add(b);
    // B is registered with A: the rescan holds the lock of the registry of ancestries
    b->rescanParents();
    rv->setKeyValue("b_early", has_ancestor(b, early), nullptr);
    a->addBaseClass(late, true);
    a->initializeBuiltin();
    s.add(a);
    b->rescanParents();
    rv->setKeyValue("b_late", has_ancestor(b, late), nullptr);
    return rv.release();
}

//! AncestryProbe::deletedSubclass(): subclasses deleted before their parent class gets its later base classes
QoreValue f_deleted_subclass(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* early = s.create("Early");
    s.add(early);
    QoreClass* late = s.createLate(nullptr);

    QoreClass* a = s.create("A");
    a->addBaseClass(early, true);
    {
        // B and C are created as the jni module creates a class that it then fails to complete: they are deleted
        // before A gets its later base classes
        QoreClassHolder b(s.create("B"));
        static_cast<QoreClass*>(b)->addBaseClass(a, true);
        static_cast<QoreClass*>(b)->initializeBuiltin();
        QoreClassHolder c(s.create("C"));
        static_cast<QoreClass*>(c)->addBaseClass(b, true);
        static_cast<QoreClass*>(c)->initializeBuiltin();
        // C is deleted first, then B
    }
    {
        // D is deleted with A open, after B's sibling E is registered with A
        QoreClassHolder d(s.create("D"));
        static_cast<QoreClass*>(d)->addBaseClass(a, true);
        static_cast<QoreClass*>(d)->initializeBuiltin();
    }
    QoreClass* e = s.create("E");
    e->addBaseClass(a, true);
    e->initializeBuiltin();
    s.add(e);

    a->addBaseClass(late, true);
    a->initializeBuiltin();
    s.add(a);
    rv->setKeyValue("a_late", has_ancestor(a, late), nullptr);
    rv->setKeyValue("e_late", has_ancestor(e, late), nullptr);
    return rv.release();
}

typedef bool (*final_query_t)(const QoreClass*);
typedef bool (*linked_query_t)(const QoreClass*, const QoreClass*);

//! returns the libqore function that tells if the ancestry of a class is final (debug builds only), or nullptr
final_query_t get_final_query() {
    return reinterpret_cast<final_query_t>(dlsym(RTLD_DEFAULT, "qore_dbg_class_ancestry_final"));
}

//! returns the libqore function that tells if a class is registered with a parent class (debug builds only), or
//! nullptr
linked_query_t get_linked_query() {
    return reinterpret_cast<linked_query_t>(dlsym(RTLD_DEFAULT, "qore_dbg_class_ancestry_linked"));
}

//! AncestryProbe::neverClosed(): a parent class that is never initialized
QoreValue f_never_closed(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* early = s.create("Early");
    s.add(early);
    QoreClass* late = s.createLate(nullptr);

    QoreClass* b;
    QoreClass* c;
    // A outlives the release of its reference below: it is referenced by the list of ancestors of B
    QoreClass* a_cls;
    {
        QoreClassHolder a(s.create("A"));
        a_cls = a;
        static_cast<QoreClass*>(a)->addBaseClass(early, true);
        b = s.create("B");
        b->addBaseClass(a, true);
        b->initializeBuiltin();
        s.add(b);
        c = s.create("C");
        c->addBaseClass(b, true);
        c->initializeBuiltin();
        s.add(c);
        // A gets a later base class but is never initialized nor registered: its ancestry is never final, so B and C
        // keep the ancestors that A had
        static_cast<QoreClass*>(a)->addBaseClass(late, true);
        // the reference to A is released here; B holds a reference to its private data in its list of ancestors, so
        // A is not destroyed, and B stays registered with it
    }
    rv->setKeyValue("b_early", has_ancestor(b, early), nullptr);
    rv->setKeyValue("b_late", has_ancestor(b, late), nullptr);
    rv->setKeyValue("c_early", has_ancestor(c, early), nullptr);
    rv->setKeyValue("c_late", has_ancestor(c, late), nullptr);
    // a subclass of B made now is registered with B, which is not final; it walks the hierarchy of B through the
    // current base classes of A, as the list of B is not complete, so it gets the later base class of A
    QoreClass* d = s.create("D");
    d->addBaseClass(b, true);
    d->initializeBuiltin();
    s.add(d);
    rv->setKeyValue("d_early", has_ancestor(d, early), nullptr);
    rv->setKeyValue("d_late", has_ancestor(d, late), nullptr);
    if (final_query_t is_final = get_final_query()) {
        rv->setKeyValue("b_final", is_final(b), nullptr);
        rv->setKeyValue("c_final", is_final(c), nullptr);
        rv->setKeyValue("d_final", is_final(d), nullptr);
        rv->setKeyValue("early_final", is_final(early), nullptr);
    }
    if (linked_query_t is_linked = get_linked_query()) {
        rv->setKeyValue("b_linked_a", is_linked(b, a_cls), nullptr);
        rv->setKeyValue("c_linked_b", is_linked(c, b), nullptr);
        rv->setKeyValue("d_linked_b", is_linked(d, b), nullptr);
        rv->setKeyValue("b_linked_early", is_linked(b, early), nullptr);
    }
    // A is destroyed with its private data, after B, C and D are destroyed with the namespace of the scenario
    return rv.release();
}

//! the states of the handshake of concurrentReaders()
enum class ReaderState {
    Start,
    HaveView,
    Published,
    ReaderDone,
    Abort,
};

//! the handshake of concurrentReaders() with the test hook of libqore
struct ReaderHandshake {
    std::mutex m;
    std::condition_variable cv;
    ReaderState state = ReaderState::Start;
    const QoreClass* target = nullptr;

    void set(ReaderState s) {
        std::lock_guard<std::mutex> al(m);
        // a handshake that was aborted stays aborted
        if (state != ReaderState::Abort) {
            state = s;
        }
        cv.notify_all();
    }

    //! waits for the state \a s; returns false if the handshake was aborted
    bool wait(ReaderState s) {
        std::unique_lock<std::mutex> al(m);
        cv.wait(al, [&] { return state == s || state == ReaderState::Abort; });
        return state != ReaderState::Abort;
    }
};

ReaderHandshake* reader_handshake = nullptr;

//! the test hook: called with the list of ancestors of a subclass published and the registry locked
void ancestry_publish_hook(const QoreClass* qc) {
    ReaderHandshake* h = reader_handshake;
    if (!h || qc != h->target) {
        return;
    }
    h->set(ReaderState::Published);
    h->wait(ReaderState::ReaderDone);
}

typedef void (*hook_setter_t)(void (*)(const QoreClass*));

//! returns the libqore function that sets the test hook (debug builds only), or nullptr
hook_setter_t get_hook_setter() {
    return reinterpret_cast<hook_setter_t>(dlsym(RTLD_DEFAULT, "qore_dbg_set_ancestry_publish_hook"));
}

//! sets the test hook and clears it, and ends the reader thread, also if an exception is thrown
class ReaderGuard {
public:
    ReaderGuard(hook_setter_t setter, ReaderHandshake& h) : setter(setter), h(h) {
        reader_handshake = &h;
        if (setter) {
            setter(ancestry_publish_hook);
        }
    }

    ~ReaderGuard() {
        // the reader is not left waiting for a state that will not come
        h.set(ReaderState::Abort);
        if (reader.joinable()) {
            reader.join();
        }
        if (setter) {
            setter(nullptr);
        }
        reader_handshake = nullptr;
    }

    ReaderGuard(const ReaderGuard&) = delete;
    ReaderGuard& operator=(const ReaderGuard&) = delete;

    std::thread reader;

private:
    hook_setter_t setter;
    ReaderHandshake& h;
};

//! the results of a reader thread of read_while()
struct ReaderResult {
    //! the number of classes of the snapshot taken before the change, read after it
    int64 old_seen = -1;
    //! the number of classes of a snapshot taken after the change
    int64 new_seen = -1;
    //! the number of the classes of \a lates found by ID after the change
    int64 found = -1;
    //! 1 if the lock of the registry of ancestries was held while the hook waited, 0 if not, -1 if not known
    int64 registry_locked = -1;
};

typedef bool (*locked_query_t)();

//! returns the libqore function that tells if the lock of the registry of ancestries is held (debug builds only), or
//! nullptr
locked_query_t get_locked_query() {
    return reinterpret_cast<locked_query_t>(dlsym(RTLD_DEFAULT, "qore_dbg_ancestry_registry_locked"));
}

//! runs \a change while a reader thread holds a snapshot of the ancestors of \a target taken before it; when the
//! test hook of libqore is called for \a target (in a debug build), the reader reads that snapshot, a new one and the
//! classes of \a lates by ID while the hook waits; returns true if the hook was available
bool read_while(const QoreClass* target, const std::vector<QoreClass*>& lates, ReaderResult& r,
        const std::function<void()>& change) {
    hook_setter_t setter = get_hook_setter();
    ReaderHandshake h;
    h.target = target;
    ReaderGuard g(setter, h);
    g.reader = std::thread([&]() {
        // a snapshot of the ancestors of the target before the change
        QoreClassHierarchyIterator old_view(*target);
        if (!setter) {
            return;
        }
        h.set(ReaderState::HaveView);
        if (!h.wait(ReaderState::Published)) {
            return;
        }
        // the change is published and waits in the hook: the old snapshot is still readable, and a new one has the
        // classes added
        int64 seen = 0;
        while (old_view.next()) {
            ++seen;
        }
        r.old_seen = seen;
        seen = 0;
        QoreClassHierarchyIterator new_view(*target);
        while (new_view.next()) {
            ++seen;
        }
        r.new_seen = seen;
        int64 found = 0;
        for (QoreClass* qc : lates) {
            if (target->getClass(qc->getID())) {
                ++found;
            }
        }
        r.found = found;
        // the thread waiting in the hook holds the lock if the change takes it
        if (locked_query_t is_locked = get_locked_query()) {
            r.registry_locked = is_locked() ? 1 : 0;
        }
        h.set(ReaderState::ReaderDone);
    });
    if (setter && !h.wait(ReaderState::HaveView)) {
        return false;
    }
    change();
    return setter != nullptr;
}

//! AncestryProbe::concurrentReaders(int n): later ancestors are added while another thread reads the ancestors
QoreValue f_concurrent_readers(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    int64 n = HARD_QORE_VALUE_INT(args, 0);
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    std::vector<QoreClass*> lates;
    lates.reserve(n);
    for (int64 i = 0; i < n; ++i) {
        QoreClass* qc = s.create("L");
        s.add(qc);
        lates.push_back(qc);
    }
    QoreClass* a = s.create("A");
    QoreClass* b = s.create("B");
    b->addBaseClass(a, true);
    b->initializeBuiltin();
    s.add(b);

    ReaderResult r;
    // the writer: A gets its base classes after B inherited it, and is initialized, which completes B
    bool hook = read_while(b, lates, r, [&]() {
        for (QoreClass* qc : lates) {
            a->addBaseClass(qc, true);
        }
        a->initializeBuiltin();
        s.add(a);
    });

    int64 found = 0;
    for (QoreClass* qc : lates) {
        if (has_ancestor(b, qc)) {
            ++found;
        }
    }
    rv->setKeyValue("found", found, nullptr);
    rv->setKeyValue("hook", hook, nullptr);
    rv->setKeyValue("old_seen", r.old_seen, nullptr);
    rv->setKeyValue("new_seen", r.new_seen, nullptr);
    rv->setKeyValue("found_in_hook", r.found, nullptr);
    rv->setKeyValue("registry_locked", r.registry_locked, nullptr);
    return rv.release();
}

//! AncestryProbe::rescanReaders(int n): QoreClass::rescanParents() appends to the list of a closed class, growing it,
//! while another thread reads it
/** B is closed and registered; A, its virtual parent class, is never closed and gets \a n base classes afterwards,
    which B does not get, as A never completes; rescanning the parent classes of B adds them to its list
*/
QoreValue f_rescan_readers(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    int64 n = HARD_QORE_VALUE_INT(args, 0);
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    std::vector<QoreClass*> lates;
    lates.reserve(n);
    for (int64 i = 0; i < n; ++i) {
        QoreClass* qc = s.create("L");
        s.add(qc);
        lates.push_back(qc);
    }
    QoreClass* early = s.create("Early");
    s.add(early);
    QoreClassHolder a(s.create("A"));
    static_cast<QoreClass*>(a)->addBaseClass(early, true);
    QoreClass* b = s.create("B");
    b->addBaseClass(a, true);
    b->initializeBuiltin();
    s.add(b);
    for (QoreClass* qc : lates) {
        static_cast<QoreClass*>(a)->addBaseClass(qc, true);
    }
    rv->setKeyValue("before", (int64)(has_ancestor(b, lates[0]) ? 1 : 0), nullptr);

    ReaderResult r;
    bool hook = read_while(b, lates, r, [&]() {
        b->rescanParents();
    });

    int64 found = 0;
    for (QoreClass* qc : lates) {
        if (has_ancestor(b, qc)) {
            ++found;
        }
    }
    rv->setKeyValue("found", found, nullptr);
    rv->setKeyValue("hook", hook, nullptr);
    rv->setKeyValue("old_seen", r.old_seen, nullptr);
    rv->setKeyValue("new_seen", r.new_seen, nullptr);
    rv->setKeyValue("found_in_hook", r.found, nullptr);
    rv->setKeyValue("registry_locked", r.registry_locked, nullptr);
    return rv.release();
}

//! AncestryProbe::rescanPlainReaders(int n): QoreClass::rescanParents() without the lock of the registry of ancestries
//! grows the list of a closed class while another thread reads it
/** E is a plain QoreClass (not a QoreBuiltinClass: it is considered to have all its base classes when it is created),
    which gets \a n base classes after X inherited it; X is not registered with any class, so rescanning its parent
    classes (as the jni module does) does not lock the registry; it adds them to its list
*/
QoreValue f_rescan_plain_readers(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    int64 n = HARD_QORE_VALUE_INT(args, 0);
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    std::vector<QoreClass*> lates;
    lates.reserve(n);
    for (int64 i = 0; i < n; ++i) {
        QoreClass* qc = s.create("L");
        s.add(qc);
        lates.push_back(qc);
    }
    QoreClass* early = s.create("Early");
    s.add(early);
    std::string ename = "E" + std::to_string(++class_seq);
    std::string epath = "AncestryProbeScenario::" + ename;
    QoreClass* e = new QoreClass(ename.c_str(), epath.c_str());
    e->addBaseClass(early, true);
    s.add(e);
    QoreClass* x = s.create("X");
    x->addBaseClass(e, true);
    x->initializeBuiltin();
    s.add(x);
    for (QoreClass* qc : lates) {
        e->addBaseClass(qc, true);
    }
    rv->setKeyValue("before", (int64)(has_ancestor(x, lates[0]) ? 1 : 0), nullptr);
    if (linked_query_t is_linked = get_linked_query()) {
        rv->setKeyValue("x_linked_e", is_linked(x, e), nullptr);
    }

    ReaderResult r;
    bool hook = read_while(x, lates, r, [&]() {
        x->rescanParents();
    });

    int64 found = 0;
    for (QoreClass* qc : lates) {
        if (has_ancestor(x, qc)) {
            ++found;
        }
    }
    rv->setKeyValue("found", found, nullptr);
    rv->setKeyValue("hook", hook, nullptr);
    rv->setKeyValue("old_seen", r.old_seen, nullptr);
    rv->setKeyValue("new_seen", r.new_seen, nullptr);
    rv->setKeyValue("found_in_hook", r.found, nullptr);
    rv->setKeyValue("registry_locked", r.registry_locked, nullptr);
    return rv.release();
}

//! AncestryProbe::rescanDeep(): QoreClass::rescanParents() of a class whose out-of-date ancestors reach a class that
//! is registered with an open parent class three levels down: the rescan takes the lock of the registry
/** Plain QoreClasses C <- A <- X <- Y (each gets its base class after its subclass inherited it, so the lists are out
    of date), then Y gets an open QoreBuiltinClass P as a base class and is registered with it; C's rescan recurses to
    Y, whose list the completion of P replaces with the lock held
*/
QoreValue f_rescan_deep(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    auto plain = [&s](const char* prefix) {
        std::string name = prefix + std::to_string(++class_seq);
        std::string path = "AncestryProbeScenario::" + name;
        QoreClass* qc = new QoreClass(name.c_str(), path.c_str());
        s.add(qc);
        return qc;
    };
    QoreClass* y = plain("Y");
    QoreClass* x = plain("X");
    QoreClass* a = plain("A");
    QoreClass* c = plain("C");
    c->addBaseClass(a, true);
    a->addBaseClass(x, true);
    x->addBaseClass(y, true);
    QoreClass* p = s.create("P");
    y->addBaseClass(p, true);
    if (linked_query_t is_linked = get_linked_query()) {
        rv->setKeyValue("y_linked_p", is_linked(y, p), nullptr);
        rv->setKeyValue("c_linked_a", is_linked(c, a), nullptr);
    }
    rv->setKeyValue("c_y_before", has_ancestor(c, y), nullptr);
    ReaderResult r;
    std::vector<QoreClass*> found_in;
    found_in.push_back(y);
    bool hook = read_while(c, found_in, r, [&]() {
        c->rescanParents();
    });
    rv->setKeyValue("c_y", has_ancestor(c, y), nullptr);
    rv->setKeyValue("c_p", has_ancestor(c, p), nullptr);
    // P is closed: Y is completed
    p->initializeBuiltin();
    s.add(p);
    rv->setKeyValue("y_p", has_ancestor(y, p), nullptr);
    rv->setKeyValue("hook", hook, nullptr);
    rv->setKeyValue("registry_locked", r.registry_locked, nullptr);
    return rv.release();
}

//! the classes of the last gapProgram() call, for checkObject()
const QoreClass* gap_late = nullptr;
const QoreClass* gap_late_parent = nullptr;

//! AncestryProbe::gapProgram(code cb): the classes are created in a namespace of the calling Program, and \a cb is
//! called in the gap with the path of B
QoreValue f_gap_program(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    HARD_QORE_VALUE_PARAM(cb, const ResolvedCallReferenceNode, args, 0);
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    QoreNamespace* ns = getProgram()->getRootNS()->findCreateNamespacePath("AncestryProbeGap");
    Scenario s(ns);
    QoreClass* early = s.create("Early");
    s.add(early);
    QoreClass* late_parent = s.createLate(nullptr);
    QoreClass* late = s.createLate(late_parent);
    QoreClass* a = s.create("A");
    a->addBaseClass(early, true);
    QoreClass* b = s.create("B");
    b->addBaseClass(a, true);
    b->addConstructor(nullptr, late_constructor);
    b->setDestructor(late_destructor);
    b->initializeBuiltin();
    s.add(b);
    gap_late = late;
    gap_late_parent = late_parent;
    {
        ReferenceHolder<QoreListNode> cb_args(new QoreListNode(autoTypeInfo), xsink);
        cb_args->push(new QoreStringNode(s.path(b)), xsink);
        ValueHolder v(cb->invoke(*cb_args, xsink), xsink);
    }
    // A is completed also if the callback raised an exception
    a->addBaseClass(late, true);
    a->initializeBuiltin();
    s.add(a);
    if (*xsink) {
        return QoreValue();
    }
    rv->setKeyValue("b_late", has_ancestor(b, late), nullptr);
    rv->setKeyValue("b_path", new QoreStringNode(s.path(b)), nullptr);
    rv->setKeyValue("late_name", new QoreStringNode(late->getName()), nullptr);
    rv->setKeyValue("late_parent_name", new QoreStringNode(late_parent->getName()), nullptr);
    return rv.release();
}

QoreProgram* get_program(QoreObject* obj, ExceptionSink* xsink);

//! AncestryProbe::lateReplaced(Program target, code cb): a later ancestor that a class loses again to an import copy
/** The list of ancestors of \c C, which inherits \c A and then \c B, has one entry for each class ID, that of the first
    base class that has it.  \a cb(string stage, string path) is called with the path of the later class: with
    \c "import", to import it into \a target as \c LateCopy; with \c "first", when \c C has got it from \c B; with
    \c "b", when \c B is registered as well; and with \c "second", when \c C has got the copy from \c A in its place
*/
QoreValue f_late_replaced(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    ReferenceHolder<QoreProgram> target(get_program(HARD_QORE_VALUE_OBJECT(args, 0), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    HARD_QORE_VALUE_PARAM(cb, const ResolvedCallReferenceNode, args, 1);
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s(getProgram()->getRootNS()->findCreateNamespacePath("AncestryProbeLateReplaced"));
    QoreClass* late = s.create("Late");
    s.add(late);
    auto call = [&](const char* stage) {
        if (*xsink) {
            return;
        }
        ReferenceHolder<QoreListNode> cb_args(new QoreListNode(autoTypeInfo), xsink);
        cb_args->push(new QoreStringNode(stage), xsink);
        cb_args->push(new QoreStringNode(s.path(late)), xsink);
        ValueHolder v(cb->invoke(*cb_args, xsink), xsink);
    };
    call("import");
    const QoreClass* copy = *xsink ? nullptr : target->findClass("LateCopy", xsink);
    if (!copy) {
        if (!*xsink) {
            xsink->raiseException("ANCESTRY-PROBE-ERROR", "class 'LateCopy' not found in the target Program");
        }
        return QoreValue();
    }
    rv->setKeyValue("copy_same_id", copy != late && copy->getID() == late->getID(), xsink);
    QoreClass* a = s.create("A");
    QoreClass* b = s.create("B");
    QoreClass* c = s.create("C");
    c->addBaseClass(a, true);
    c->addBaseClass(b, true);
    c->initializeBuiltin();
    s.add(c);
    // the classes are completed also if a callback raised an exception
    b->addBaseClass(late, true);
    b->initializeBuiltin();
    rv->setKeyValue("first_late", c->getClass(late->getID()) == late, xsink);
    call("first");
    s.add(b);
    call("b");
    a->addBaseClass(const_cast<QoreClass*>(copy), true);
    a->initializeBuiltin();
    rv->setKeyValue("second_copy", c->getClass(late->getID()) == copy, xsink);
    call("second");
    s.add(a);
    if (*xsink) {
        return QoreValue();
    }
    return rv.release();
}

//! AncestryProbe::checkObject(object o): the ancestry of the class of an object of a class of gapProgram()
QoreValue f_check_object(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    QoreObject* obj = HARD_QORE_VALUE_OBJECT(args, 0);
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    if (!gap_late) {
        xsink->raiseException("ANCESTRY-PROBE-ERROR", "gapProgram() has not been called");
        return QoreValue();
    }
    const QoreClass* cls = obj->getClass();
    rv->setKeyValue("class_late", cls->getClass(gap_late->getID()) != nullptr, nullptr);
    rv->setKeyValue("class_late_parent", cls->getClass(gap_late_parent->getID()) != nullptr, nullptr);
    rv->setKeyValue("instanceof_late", obj->validInstanceOf(gap_late->getID()), nullptr);
    {
        AbstractPrivateData* pd = obj->getReferencedPrivateDataIfExists(gap_late->getID());
        rv->setKeyValue("late_data", pd ? static_cast<LateData*>(pd)->value : -1, nullptr);
        if (pd) {
            pd->deref(xsink);
        }
    }
    {
        AbstractPrivateData* pd = obj->getReferencedPrivateDataIfExists(gap_late_parent->getID());
        rv->setKeyValue("late_parent_data", pd ? static_cast<LateData*>(pd)->value : -1, nullptr);
        if (pd) {
            pd->deref(xsink);
        }
    }
    if (cls->getClass(gap_late->getID())) {
        ValueHolder v(obj->evalMethod("lateValue", nullptr, xsink), xsink);
        if (*xsink) {
            return QoreValue();
        }
        rv->setKeyValue("late_value", v->getAsBigInt(), nullptr);
    }
    return rv.release();
}

typedef QoreHashNode* (*copy_fault_t)(QoreProgram*, QoreProgram*, const char*, const char*, bool, int,
    ExceptionSink*);

//! returns the libqore function that imports a class with a fault of its copy (debug builds only), or nullptr
copy_fault_t get_copy_fault() {
    return reinterpret_cast<copy_fault_t>(dlsym(RTLD_DEFAULT, "qore_dbg_class_copy_fault"));
}

//! the number of the managed user data objects of copyFaultGap() that exist
std::atomic<int64> user_data_live{0};

//! the managed user data of the class copied by copyFaultGap(): each copy is a new object, freed by doDeref()
class CountedUserData : public AbstractQoreClassUserData {
public:
    CountedUserData() {
        ++user_data_live;
    }

    ~CountedUserData() override {
        --user_data_live;
    }

    AbstractQoreClassUserData* copy() const override {
        return new CountedUserData;
    }

    void doDeref() override {
        delete this;
    }
};

void copy_system_constructor(QoreObject*, int, va_list) {
}

QoreValue copy_method(QoreObject*, AbstractPrivateData*, const QoreListNode*, RuntimeConfig&, ExceptionSink*) {
    return QoreValue(1);
}

QoreValue copy_static_method(const QoreListNode*, RuntimeConfig&, ExceptionSink*) {
    return QoreValue(2);
}

//! returns the Program of a Program object, referenced
QoreProgram* get_program(QoreObject* obj, ExceptionSink* xsink) {
    return static_cast<QoreProgram*>(obj->getReferencedPrivateData(CID_PROGRAM, xsink));
}

//! AncestryProbe::copyFault(Program target, Program source, string path, *string new_name, bool inject, int step):
//! imports the class \a path of \a source into \a target with the fault point \a step of the copy armed (qore#7708);
//! returns the hash of qore_dbg_class_copy_fault(), or nothing in a release build
QoreValue f_copy_fault(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    copy_fault_t copy_fault = get_copy_fault();
    if (!copy_fault) {
        return QoreValue();
    }
    ReferenceHolder<QoreProgram> target(get_program(HARD_QORE_VALUE_OBJECT(args, 0), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    ReferenceHolder<QoreProgram> source(get_program(HARD_QORE_VALUE_OBJECT(args, 1), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    HARD_QORE_VALUE_PARAM(path, const QoreStringNode, args, 2);
    QoreValue nn = get_param_value(args, 3);
    const char* new_name = nn.getType() == NT_STRING ? nn.get<const QoreStringNode>()->c_str() : nullptr;
    bool inject = HARD_QORE_VALUE_BOOL(args, 4);
    int step = static_cast<int>(HARD_QORE_VALUE_INT(args, 5));
    return copy_fault(*target, *source, path->c_str(), new_name, inject, step, xsink);
}

typedef QoreHashNode* (*import_released_fault_t)(QoreProgram*, QoreProgram*, const char*, int, ExceptionSink*);

//! AncestryProbe::importReleasedFault(Program target, Program source, string path, int step): returns the hash of
//! qore_dbg_class_import_released_fault(), or nothing in a release build (qore#7840)
QoreValue f_import_released_fault(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    import_released_fault_t import_released_fault = reinterpret_cast<import_released_fault_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_class_import_released_fault"));
    if (!import_released_fault) {
        return QoreValue();
    }
    ReferenceHolder<QoreProgram> target(get_program(HARD_QORE_VALUE_OBJECT(args, 0), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    ReferenceHolder<QoreProgram> source(get_program(HARD_QORE_VALUE_OBJECT(args, 1), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    HARD_QORE_VALUE_PARAM(path, const QoreStringNode, args, 2);
    int step = static_cast<int>(HARD_QORE_VALUE_INT(args, 3));
    return import_released_fault(*target, *source, path->c_str(), step, xsink);
}


typedef void (*static_var_copy_hook_setter_t)(void (*)(const void*));
typedef const void* (*class_static_var_t)(const QoreClass*, const char*);
typedef bool (*static_var_try_replace_t)(const void*, QoreValue, ExceptionSink*);

//! the state of staticVarCopy(): the source variable whose copy the hook acts on, and what it did
struct StaticVarCopyState {
    static_var_try_replace_t try_replace = nullptr;
    std::atomic<const void*> var{nullptr};
    //! the value that the hook tries to assign; set before the hook is armed and released after it is disarmed
    QoreValue value;
    std::atomic<int> calls{0};
    std::atomic<int> replaced{0};
};

StaticVarCopyState static_var_copy;

//! the copy hook of staticVarCopy(): called by every copy of a static variable with the read lock of the source
//! variable held; tries to assign the source variable as another thread's code would
void static_var_copy_hook(const void* var) {
    if (var != static_var_copy.var.load(std::memory_order_acquire)) {
        return;
    }
    ++static_var_copy.calls;
    ExceptionSink xsink;
    if (static_var_copy.try_replace(var, static_var_copy.value, &xsink)) {
        ++static_var_copy.replaced;
    }
    // the destructor of a value replaced (only without the lock) runs here; its exceptions are not the test's
    xsink.clear();
}

//! AncestryProbe::staticVarCopy(Program target, Program source, string path, string var, auto value, int step):
//! imports the class \a path of \a source into \a target as copyFault() does, while the copy of its static variable
//! \a var tries to assign \a value to the source variable with the read lock of the source variable held: an
//! assignment by another thread made at the time the value is copied (qore#7843)
/** Returns the hash of copyFault() with \c hook_calls (the number of copies of the variable made) and \c replaced
    (the number of those during which the source variable could be assigned), or nothing in a release build
*/
QoreValue f_static_var_copy(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    copy_fault_t copy_fault = get_copy_fault();
    auto set_hook = reinterpret_cast<static_var_copy_hook_setter_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_set_static_var_copy_hook"));
    auto find_var = reinterpret_cast<class_static_var_t>(dlsym(RTLD_DEFAULT, "qore_dbg_class_static_var"));
    auto try_replace = reinterpret_cast<static_var_try_replace_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_static_var_try_replace"));
    if (!copy_fault || !set_hook || !find_var || !try_replace) {
        return QoreValue();
    }
    ReferenceHolder<QoreProgram> target(get_program(HARD_QORE_VALUE_OBJECT(args, 0), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    ReferenceHolder<QoreProgram> source(get_program(HARD_QORE_VALUE_OBJECT(args, 1), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    HARD_QORE_VALUE_PARAM(path, const QoreStringNode, args, 2);
    HARD_QORE_VALUE_PARAM(var_name, const QoreStringNode, args, 3);
    int step = static_cast<int>(HARD_QORE_VALUE_INT(args, 5));
    const QoreClass* qc = source->findClass(path->c_str(), xsink);
    if (!qc) {
        if (!*xsink) {
            xsink->raiseException("STATIC-VAR-COPY-ERROR", "class '%s' not found", path->c_str());
        }
        return QoreValue();
    }
    const void* var = find_var(qc, var_name->c_str());
    if (!var) {
        xsink->raiseException("STATIC-VAR-COPY-ERROR", "class '%s' has no static variable '%s'", path->c_str(),
            var_name->c_str());
        return QoreValue();
    }

    // armed for the import only; the value is released after the hook is disarmed, also if the import fails
    struct HookArm {
        static_var_copy_hook_setter_t set_hook;
        ExceptionSink* xsink;

        HookArm(static_var_copy_hook_setter_t set_hook, static_var_try_replace_t try_replace, const void* var,
                QoreValue value, ExceptionSink* xsink) : set_hook(set_hook), xsink(xsink) {
            static_var_copy.try_replace = try_replace;
            static_var_copy.value = value.refSelf();
            static_var_copy.calls = 0;
            static_var_copy.replaced = 0;
            static_var_copy.var.store(var, std::memory_order_release);
            set_hook(static_var_copy_hook);
        }

        ~HookArm() {
            set_hook(nullptr);
            static_var_copy.var.store(nullptr, std::memory_order_release);
            static_var_copy.value.discard(xsink);
            static_var_copy.value = QoreValue();
        }

        HookArm(const HookArm&) = delete;
        HookArm& operator=(const HookArm&) = delete;
    };
    ReferenceHolder<QoreHashNode> rv(xsink);
    {
        HookArm arm(set_hook, try_replace, var, get_param_value(args, 4), xsink);
        rv = copy_fault(*target, *source, path->c_str(), nullptr, false, step, xsink);
    }
    if (!rv) {
        return QoreValue();
    }
    rv->setKeyValue("hook_calls", static_cast<int64>(static_var_copy.calls.load()), xsink);
    rv->setKeyValue("replaced", static_cast<int64>(static_var_copy.replaced.load()), xsink);
    return rv.release();
}

typedef void (*static_var_init_hook_setter_t)(void (*)(const void*, int));
typedef bool (*static_var_write_locked_t)(const void*);

//! the state of staticVarInit(): the variable whose first-run initialization the hook acts on, and what it saw
struct StaticVarInitState {
    copy_fault_t copy_fault = nullptr;
    static_var_write_locked_t write_locked = nullptr;
    std::atomic<const void*> var{nullptr};
    //! the Programs and the class of the import made by the hook; set before the hook is armed
    QoreProgram* target = nullptr;
    QoreProgram* source = nullptr;
    const char* path = nullptr;
    //! the hash of the import made in phase 0, or nullptr
    QoreHashNode* import = nullptr;
    //! the exceptions of the import
    ExceptionSink import_xsink;
    int phase0 = 0;
    int phase1 = 0;
    //! the number of phase 1 calls made with the write lock of the variable held by the thread
    int phase1_locked = 0;
};

StaticVarInitState static_var_init;

//! the initialization hook of staticVarInit(): imports the class while the initializer's value is not stored yet
//! (phase 0), and records whether the value is stored with the write lock of the variable held (phase 1)
void static_var_init_hook(const void* var, int phase) {
    if (var != static_var_init.var.load(std::memory_order_acquire)) {
        return;
    }
    if (!phase) {
        if (!static_var_init.phase0++ && !static_var_init.import_xsink) {
            static_var_init.import = static_var_init.copy_fault(static_var_init.target, static_var_init.source,
                static_var_init.path, nullptr, false, 0, &static_var_init.import_xsink);
        }
        return;
    }
    // the phases of the wait for another thread's initializer (qore#7880) are not this probe's
    if (phase != 1) {
        return;
    }
    ++static_var_init.phase1;
    if (static_var_init.write_locked(var)) {
        ++static_var_init.phase1_locked;
    }
}

//! AncestryProbe::staticVarInit(Program target, Program source, string path, string var, string func): calls
//! \a func in \a source, which reads the static variable \a var of class \a path first, while its initializer is
//! deferred to its first read; when the initializer's value is evaluated and not stored yet, the class is imported
//! into \a target as copyFault() does (qore#7876)
/** Returns a hash with \c import (the hash of copyFault() for the import, or nothing if it was not made), \c phase0
    and \c phase1 (the numbers of the calls of the initialization hook before and while the value was stored),
    \c phase1_locked (the number of the latter made with the write lock of the variable held) and \c result (the
    return value of \a func), or nothing in a release build
*/
QoreValue f_static_var_init(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    copy_fault_t copy_fault = get_copy_fault();
    auto set_hook = reinterpret_cast<static_var_init_hook_setter_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_set_static_var_init_hook"));
    auto find_var = reinterpret_cast<class_static_var_t>(dlsym(RTLD_DEFAULT, "qore_dbg_class_static_var"));
    auto write_locked = reinterpret_cast<static_var_write_locked_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_static_var_write_locked"));
    if (!copy_fault || !set_hook || !find_var || !write_locked) {
        return QoreValue();
    }
    ReferenceHolder<QoreProgram> target(get_program(HARD_QORE_VALUE_OBJECT(args, 0), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    ReferenceHolder<QoreProgram> source(get_program(HARD_QORE_VALUE_OBJECT(args, 1), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    HARD_QORE_VALUE_PARAM(path, const QoreStringNode, args, 2);
    HARD_QORE_VALUE_PARAM(var_name, const QoreStringNode, args, 3);
    HARD_QORE_VALUE_PARAM(func, const QoreStringNode, args, 4);
    const QoreClass* qc = source->findClass(path->c_str(), xsink);
    if (!qc) {
        if (!*xsink) {
            xsink->raiseException("STATIC-VAR-INIT-ERROR", "class '%s' not found", path->c_str());
        }
        return QoreValue();
    }
    const void* var = find_var(qc, var_name->c_str());
    if (!var) {
        xsink->raiseException("STATIC-VAR-INIT-ERROR", "class '%s' has no static variable '%s'", path->c_str(),
            var_name->c_str());
        return QoreValue();
    }

    // armed for the call only; the state is reset when the hook is disarmed, also if the call fails
    struct HookArm {
        static_var_init_hook_setter_t set_hook;

        HookArm(static_var_init_hook_setter_t set_hook, copy_fault_t copy_fault, static_var_write_locked_t write_locked,
                QoreProgram* target, QoreProgram* source, const char* path, const void* var) : set_hook(set_hook) {
            static_var_init.copy_fault = copy_fault;
            static_var_init.write_locked = write_locked;
            static_var_init.target = target;
            static_var_init.source = source;
            static_var_init.path = path;
            static_var_init.import = nullptr;
            static_var_init.phase0 = 0;
            static_var_init.phase1 = 0;
            static_var_init.phase1_locked = 0;
            static_var_init.var.store(var, std::memory_order_release);
            set_hook(static_var_init_hook);
        }

        ~HookArm() {
            set_hook(nullptr);
            static_var_init.var.store(nullptr, std::memory_order_release);
            static_var_init.target = nullptr;
            static_var_init.source = nullptr;
            static_var_init.path = nullptr;
        }

        HookArm(const HookArm&) = delete;
        HookArm& operator=(const HookArm&) = delete;
    };
    ValueHolder result(xsink);
    ReferenceHolder<QoreHashNode> import(xsink);
    {
        HookArm arm(set_hook, copy_fault, write_locked, *target, *source, path->c_str(), var);
        result = source->callFunction(func->c_str(), nullptr, xsink);
        import = static_var_init.import;
        static_var_init.import = nullptr;
    }
    xsink->assimilate(static_var_init.import_xsink);
    if (*xsink) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("import", import.release(), xsink);
    rv->setKeyValue("phase0", static_cast<int64>(static_var_init.phase0), xsink);
    rv->setKeyValue("phase1", static_cast<int64>(static_var_init.phase1), xsink);
    rv->setKeyValue("phase1_locked", static_cast<int64>(static_var_init.phase1_locked), xsink);
    rv->setKeyValue("result", result.release(), xsink);
    return rv.release();
}

//! the state of staticVarWaitArm(): the variables whose initializers the hook holds at their start (qore#7880)
struct StaticVarWaitState {
    std::mutex m;
    std::condition_variable cond;
    std::vector<const void*> vars;
    //! false: an initializer that starts waits until another thread waits for an initializer of the variables;
    //! true: until the initializers of all the variables have started
    bool barrier = false;
    //! the number of accesses that must wait before an initializer that starts goes on (without \c barrier)
    int min_waits = 1;
    int starts = 0;
    int waits = 0;
    int timeouts = 0;
};

StaticVarWaitState static_var_wait;

//! the initialization hook of staticVarWaitArm()
void static_var_wait_hook(const void* var, int phase) {
    if (phase != 2 && phase != 3) {
        return;
    }
    std::unique_lock<std::mutex> l(static_var_wait.m);
    if (std::find(static_var_wait.vars.begin(), static_var_wait.vars.end(), var) == static_var_wait.vars.end()) {
        return;
    }
    if (phase == 2) {
        ++static_var_wait.waits;
        static_var_wait.cond.notify_all();
        return;
    }
    ++static_var_wait.starts;
    static_var_wait.cond.notify_all();
    // the initializer goes on when the other thread waits, or when all the initializers started; a library that does
    // not wait never gets there, and the timeout is reported
    auto ready = [] () {
        return static_var_wait.barrier
            ? static_var_wait.starts >= static_cast<int>(static_var_wait.vars.size())
            : static_var_wait.waits >= static_var_wait.min_waits;
    };
    if (!static_var_wait.cond.wait_for(l, std::chrono::seconds(10), ready)) {
        ++static_var_wait.timeouts;
    }
}

//! AncestryProbe::staticVarWaitArm(Program pgm, string path, list<string> vars, bool barrier, int waiters = 1): arms
//! the initialization hook for the static variables \a vars of class \a path in \a pgm: an initializer of one of them
//! that starts waits until \a waiters accesses in other threads wait for it (or, with \a barrier, until the
//! initializers of all of them started), at most 10 seconds (qore#7880); returns True if armed, or nothing in a release
//! build
QoreValue f_static_var_wait_arm(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    auto set_hook = reinterpret_cast<static_var_init_hook_setter_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_set_static_var_init_hook"));
    auto find_var = reinterpret_cast<class_static_var_t>(dlsym(RTLD_DEFAULT, "qore_dbg_class_static_var"));
    if (!set_hook || !find_var) {
        return QoreValue();
    }
    ReferenceHolder<QoreProgram> pgm(get_program(HARD_QORE_VALUE_OBJECT(args, 0), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    HARD_QORE_VALUE_PARAM(path, const QoreStringNode, args, 1);
    HARD_QORE_VALUE_PARAM(names, const QoreListNode, args, 2);
    const QoreClass* qc = pgm->findClass(path->c_str(), xsink);
    if (!qc) {
        if (!*xsink) {
            xsink->raiseException("STATIC-VAR-WAIT-ERROR", "class '%s' not found", path->c_str());
        }
        return QoreValue();
    }
    std::vector<const void*> vars;
    ConstListIterator i(names);
    while (i.next()) {
        QoreStringValueHelper name(i.getValue());
        const void* var = find_var(qc, name->c_str());
        if (!var) {
            xsink->raiseException("STATIC-VAR-WAIT-ERROR", "class '%s' has no static variable '%s'", path->c_str(),
                name->c_str());
            return QoreValue();
        }
        vars.push_back(var);
    }
    {
        std::lock_guard<std::mutex> l(static_var_wait.m);
        static_var_wait.vars = std::move(vars);
        static_var_wait.barrier = HARD_QORE_VALUE_BOOL(args, 3);
        static_var_wait.min_waits = static_cast<int>(HARD_QORE_VALUE_INT(args, 4));
        static_var_wait.starts = 0;
        static_var_wait.waits = 0;
        static_var_wait.timeouts = 0;
    }
    set_hook(static_var_wait_hook);
    return true;
}

//! AncestryProbe::staticVarFailNextCopies(int count): makes the next \a count copies of a failed initializer's
//! exceptions for an access that waited for it fail as if no memory could be allocated, with the libqore debug function
//! \c qore_dbg_fail_next_static_var_init_copies(); returns True, or nothing in a release build (qore#7880)
QoreValue f_static_var_fail_next_copies(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    auto fail_copies = reinterpret_cast<void (*)(int)>(dlsym(RTLD_DEFAULT,
        "qore_dbg_fail_next_static_var_init_copies"));
    if (!fail_copies) {
        return QoreValue();
    }
    fail_copies(static_cast<int>(HARD_QORE_VALUE_INT(args, 0)));
    return true;
}

//! AncestryProbe::staticVarWaitDisarm(): disarms the hook of staticVarWaitArm() and returns a hash with \c starts (the
//! initializers of the variables that started), \c waits (the accesses that waited for another thread's initializer)
//! and \c timeouts (the initializers that the hook held 10 seconds), or nothing in a release build (qore#7880)
QoreValue f_static_var_wait_disarm(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    auto set_hook = reinterpret_cast<static_var_init_hook_setter_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_set_static_var_init_hook"));
    if (!set_hook) {
        return QoreValue();
    }
    set_hook(nullptr);
    std::lock_guard<std::mutex> l(static_var_wait.m);
    static_var_wait.vars.clear();
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("starts", static_cast<int64>(static_var_wait.starts), xsink);
    rv->setKeyValue("waits", static_cast<int64>(static_var_wait.waits), xsink);
    rv->setKeyValue("timeouts", static_cast<int64>(static_var_wait.timeouts), xsink);
    return rv.release();
}

typedef QoreHashNode* (*copy_list_fault_t)(QoreProgram*, const char*, int, int, ExceptionSink*);

//! AncestryProbe::copyListFault(Program source, *string ns_path, int mode, int step): copies the classes of a namespace
//! of \a source as the copy of a namespace does, with the fault point \a step of the copy armed (qore#7841); returns
//! the hash of qore_dbg_class_list_copy_fault(), or nothing in a release build
QoreValue f_copy_list_fault(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    copy_list_fault_t copy_list_fault = reinterpret_cast<copy_list_fault_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_class_list_copy_fault"));
    if (!copy_list_fault) {
        return QoreValue();
    }
    ReferenceHolder<QoreProgram> source(get_program(HARD_QORE_VALUE_OBJECT(args, 0), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    QoreValue path = get_param_value(args, 1);
    const char* ns_path = path.getType() == NT_STRING ? path.get<const QoreStringNode>()->c_str() : nullptr;
    int mode = static_cast<int>(HARD_QORE_VALUE_INT(args, 2));
    int step = static_cast<int>(HARD_QORE_VALUE_INT(args, 3));
    return copy_list_fault(*source, ns_path, mode, step, xsink);
}

//! AncestryProbe::copyFaultGap(Program target, int step): a builtin class B with managed user data, a system
//! constructor, methods, a static method, a member and a static variable, whose parent class A is still getting base
//! classes, is created in a namespace of the calling Program and imported into \a target twice while A is open: once
//! without a fault, then with the fault point \a step of the copy armed (qore#7708); A is completed afterwards
/** Returns the hash of qore_dbg_class_copy_fault() for the second import with the number of the managed user data
    objects before (\c user_data_before) and after it (\c user_data_after), and \c b_linked (if B is registered with
    A), or nothing in a release build
*/
QoreValue f_copy_fault_gap(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    copy_fault_t copy_fault = get_copy_fault();
    if (!copy_fault) {
        return QoreValue();
    }
    ReferenceHolder<QoreProgram> target(get_program(HARD_QORE_VALUE_OBJECT(args, 0), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    int step = static_cast<int>(HARD_QORE_VALUE_INT(args, 1));
    QoreProgram* pgm = getProgram();
    QoreNamespace* ns = pgm->getRootNS()->findCreateNamespacePath("AncestryProbeCopy");
    Scenario s(ns);
    QoreClass* early = s.create("Early");
    s.add(early);
    QoreClass* late = s.createLate(nullptr);
    QoreClass* a = s.create("A");
    a->addBaseClass(early, true);
    QoreClass* b = s.create("B");
    b->addBaseClass(a, true);
    b->setManagedUserData(new CountedUserData);
    b->setSystemConstructor(copy_system_constructor);
    b->addConstructor(nullptr, late_constructor);
    b->setDestructor(late_destructor);
    b->addMethod("copyMethod", copy_method, Public, QCF_CONSTANT, QDOM_DEFAULT, bigIntTypeInfo);
    b->addMethod("copyMethod2", copy_method, Public, QCF_CONSTANT, QDOM_DEFAULT, bigIntTypeInfo);
    b->addStaticMethod("copyStaticMethod", copy_static_method, Public, QCF_CONSTANT, QDOM_DEFAULT, bigIntTypeInfo);
    b->addMember("copyMember", Public, bigIntTypeInfo, QoreValue(3));
    b->addBuiltinStaticVar("copyVar", new QoreStringNode("copy"), Public, stringTypeInfo);
    b->initializeBuiltin();
    s.add(b);
    std::string path = s.path(b);
    // the first copy sets the new_copy pointers that the failed one must restore
    std::string pre_name = std::string("Pre") + b->getName();
    ReferenceHolder<QoreHashNode> pre(copy_fault(*target, pgm, path.c_str(), pre_name.c_str(), false, 0, xsink),
        xsink);
    ReferenceHolder<QoreHashNode> rv(xsink);
    int64 before = user_data_live.load();
    if (!*xsink) {
        rv = copy_fault(*target, pgm, path.c_str(), b->getName(), false, step, xsink);
    }
    int64 after = user_data_live.load();
    // A is completed also if the import raised an exception
    a->addBaseClass(late, true);
    a->initializeBuiltin();
    s.add(a);
    if (*xsink) {
        return QoreValue();
    }
    rv->setKeyValue("user_data_before", before, xsink);
    // the copy of the system constructor made by the first import, which a failed one leaves the function of the
    // system constructor of B pointing to
    rv->setKeyValue("pre_system_constructor_copy", pre->getKeyValue("system_constructor_copy").refSelf(), xsink);
    rv->setKeyValue("pre_system_constructor_copy_found",
        pre->getKeyValue("system_constructor_copy_found").refSelf(), xsink);
    rv->setKeyValue("user_data_after", after, xsink);
    rv->setKeyValue("b_late", has_ancestor(b, late), xsink);
    return rv.release();
}

typedef int (*copy_resolve_t)(const QoreClass* const*, size_t, void (*)(const QoreClass*, const QoreClass*, void*),
    void*, ExceptionSink*);

//! returns the libqore function that copies classes and resolves the copies (debug builds only), or nullptr
copy_resolve_t get_copy_resolve() {
    return reinterpret_cast<copy_resolve_t>(dlsym(RTLD_DEFAULT, "qore_dbg_copy_and_resolve_classes"));
}

//! what copyResolve() checks in the copies of a resolution
struct CopyResolveCheck {
    const QoreClass* b = nullptr;
    const QoreClass* late = nullptr;
    const QoreClass* late_parent = nullptr;
    bool b_late = false;
    bool b_late_parent = false;
};

void copy_resolve_check(const QoreClass* orig, const QoreClass* copy, void* arg) {
    CopyResolveCheck& c = *static_cast<CopyResolveCheck*>(arg);
    if (orig == c.b) {
        c.b_late = has_ancestor(copy, c.late);
        c.b_late_parent = has_ancestor(copy, c.late_parent);
    }
}

//! copies the classes of copyResolve() and resolves the copies; adds the results to \a rv with the prefix \a prefix:
//! \c error (the error of the exception raised, if any) and \c b_late, \c b_late_parent (if the copy of B has the
//! later ancestors of A)
void copy_resolve(copy_resolve_t copy_and_resolve, const std::vector<const QoreClass*>& classes,
        CopyResolveCheck& c, const std::string& prefix, QoreHashNode& rv, ExceptionSink* xsink) {
    c.b_late = false;
    c.b_late_parent = false;
    ExceptionSink xs;
    std::string error;
    if (copy_and_resolve(classes.data(), classes.size(), copy_resolve_check, &c, &xs)) {
        QoreValue err = xs.getExceptionErr();
        error = err.getType() == NT_STRING ? err.get<const QoreStringNode>()->c_str() : "?";
        xs.clear();
    }
    rv.setKeyValue(prefix + "_error", new QoreStringNode(error), xsink);
    rv.setKeyValue(prefix + "_b_late", c.b_late, xsink);
    rv.setKeyValue(prefix + "_b_late_parent", c.b_late_parent, xsink);
}

//! AncestryProbe::copyResolve(): the classes of a scenario are copied and the copies resolved as the copy of a whole
//! namespace does (qore#7704): while A, the parent class of B, is still getting base classes (\c open_*), and once A
//! is complete (\c complete_*); returns nothing in a release build
QoreValue f_copy_resolve(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    copy_resolve_t copy_and_resolve = get_copy_resolve();
    if (!copy_and_resolve) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* early = s.create("Early");
    s.add(early);
    QoreClass* late_parent = s.createLate(nullptr);
    QoreClass* late = s.createLate(late_parent);
    QoreClass* a = s.create("A");
    a->addBaseClass(early, true);
    QoreClass* b = s.create("B");
    b->addBaseClass(a, true);
    b->initializeBuiltin();
    s.add(b);
    CopyResolveCheck c;
    c.b = b;
    c.late = late;
    c.late_parent = late_parent;
    std::vector<const QoreClass*> classes = {early, late_parent, late, a, b};
    // A is open: the copy of A is a snapshot that never gets the later base classes of A, and the copy of B is
    // registered with A
    copy_resolve(copy_and_resolve, classes, c, "open", **rv, xsink);
    a->addBaseClass(late, true);
    a->initializeBuiltin();
    s.add(a);
    rv->setKeyValue("b_late", has_ancestor(b, late), xsink);
    // A is complete: the copies have the ancestors of the classes that they are copies of
    copy_resolve(copy_and_resolve, classes, c, "complete", **rv, xsink);
    return rv.release();
}

//! returns true if the member map of \a qc has a member with the name \a name (its own or an inherited one:
//! QoreClass::findLocalMember() searches the class's member map, which has the inherited members too)
bool class_has_member(const QoreClass& qc, const char* name) {
    return qc.findLocalMember(name) != nullptr;
}

//! returns the number of the members that \a qc declares (QoreClassMemberIterator skips the inherited ones, but
//! walks the whole member map)
int64 class_member_count(const QoreClass& qc) {
    int64 n = 0;
    QoreClassMemberIterator i(qc);
    while (i.next()) {
        ++n;
    }
    return n;
}

//! returns the value of the member \a name of \a obj as an integer, -1 if it has no value
int64 object_member_int(QoreObject& obj, const char* name, ExceptionSink* xsink) {
    ValueHolder v(obj.getReferencedMemberNoMethod(name, xsink), xsink);
    return v->isNothing() ? -1 : v->getAsBigInt();
}

//! returns the error of the exception that QoreClass::runtimeCheckInstantiateClass() raises for \a qc, or an empty
//! string if the class can be instantiated
QoreStringNode* instantiate_error(const QoreClass& qc) {
    ExceptionSink xs;
    if (!qc.runtimeCheckInstantiateClass(&xs)) {
        return new QoreStringNode;
    }
    QoreValue err = xs.getExceptionErr();
    QoreStringNode* rv = new QoreStringNode(err.getType() == NT_STRING ? err.get<const QoreStringNode>()->c_str()
        : "?");
    xs.clear();
    return rv;
}

//! adds to \a rv, with the prefix \a prefix: for each member of \a names, \c <prefix>_has_<name> (if the member map
//! of \a qc has it) and \c <prefix>_obj_<name> (its value in a new object of \a qc, -1 if none); \c <prefix>_error is
//! the error of the exception raised if an object cannot be created, or an empty string; no object is created if the
//! class cannot be instantiated (a debug build asserts that it can when an object is created)
void check_members(QoreClass& qc, const std::string& prefix, const std::vector<const char*>& names, QoreHashNode& rv,
        ExceptionSink* xsink) {
    for (const char* n : names) {
        rv.setKeyValue(prefix + "_has_" + n, class_has_member(qc, n), xsink);
    }
    {
        ReferenceHolder<QoreStringNode> err(instantiate_error(qc), xsink);
        if (!err->empty()) {
            rv.setKeyValue(prefix + "_error", err.release(), xsink);
            return;
        }
    }
    ExceptionSink xs;
    ReferenceHolder<QoreObject> obj(qc.execConstructor(nullptr, &xs), &xs);
    std::string error;
    if (xs) {
        QoreValue err = xs.getExceptionErr();
        error = err.getType() == NT_STRING ? err.get<const QoreStringNode>()->c_str() : "?";
        xs.clear();
    } else {
        for (const char* n : names) {
            rv.setKeyValue(prefix + "_obj_" + n, object_member_int(**obj, n, xsink), xsink);
        }
        obj->doDelete(xsink);
    }
    rv.setKeyValue(prefix + "_error", new QoreStringNode(error), xsink);
}


//! adds the state of the member map and of the accessor check of \a qc to \a rv with the prefix \a prefix (debug
//! builds: qore_dbg_class_member_index_error(), qore_dbg_class_member_map_state(); qore#7701): \c <prefix>_index_error,
//! \c <prefix>_generations, \c <prefix>_indexed, \c <prefix>_accessor_error, \c <prefix>_has_member_accessors,
//! \c <prefix>_data_final, \c <prefix>_may_have_accessors and \c <prefix>_has_public_memdecl; nothing in a release
//! build
void add_map_state(QoreHashNode& rv, const std::string& prefix, const QoreClass* qc, ExceptionSink* xsink) {
    typedef QoreStringNode* (*index_error_t)(const QoreClass*);
    typedef QoreHashNode* (*map_state_t)(const QoreClass*);
    index_error_t index_error = reinterpret_cast<index_error_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_class_member_index_error"));
    map_state_t map_state = reinterpret_cast<map_state_t>(dlsym(RTLD_DEFAULT, "qore_dbg_class_member_map_state"));
    if (!index_error || !map_state) {
        return;
    }
    rv.setKeyValue(prefix + "_index_error", index_error(qc), xsink);
    ReferenceHolder<QoreHashNode> st(map_state(qc), xsink);
    ConstHashIterator i(*st);
    while (i.next()) {
        rv.setKeyValue(prefix + "_" + i.getKey(), i.get().refSelf(), xsink);
    }
}

//! AncestryProbe::lateMembers(bool virt): the members of the later ancestors of a class that a subclass inherited
//! while the class got base classes (qore#7701)
/** A gets a later ancestor with a member with an initial value, and a member of its own after it is closed and before
    it is registered, as the jni module adds the fields of a Java class after initializeBuiltin(); B and C (a subclass
    of B) are created in the gap
*/
QoreValue f_late_members(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    bool virt = HARD_QORE_VALUE_BOOL(args, 0);
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* early = s.create("Early");
    early->addMember("earlyMember", Public, bigIntTypeInfo, QoreValue(1), xsink);
    s.add(early);
    QoreClass* late = s.create("LateM");
    late->addMember("lateMember", Public, bigIntTypeInfo, QoreValue(LateValue), xsink);
    s.add(late);
    QoreClass* a = s.create("A");
    a->addMember("aMember", Public, bigIntTypeInfo, QoreValue(2), xsink);
    a->addBaseClass(early, virt);
    QoreClass* b = s.create("B");
    b->addBaseClass(a, virt);
    b->addMember("bMember", Public, bigIntTypeInfo, QoreValue(3), xsink);
    b->initializeBuiltin();
    s.add(b);
    QoreClass* c = s.create("C");
    c->addBaseClass(b, virt);
    c->initializeBuiltin();
    s.add(c);
    if (*xsink) {
        return QoreValue();
    }
    rv->setKeyValue("b_late_before", class_has_member(*b, "lateMember"), xsink);
    a->addBaseClass(late, virt);
    a->initializeBuiltin();
    // A is closed: it gets a member of its own before it is registered (the jni module's populateQoreClass())
    if (a->addMember("aField", Public, bigIntTypeInfo, QoreValue(5), xsink)) {
        return QoreValue();
    }
    s.add(a);
    std::vector<const char*> names = {"earlyMember", "aMember", "lateMember", "aField"};
    check_members(*a, "a", names, **rv, xsink);
    names.push_back("bMember");
    check_members(*b, "b", names, **rv, xsink);
    check_members(*c, "c", names, **rv, xsink);
    // the data of B and C are final once A is complete (debug builds: qore_dbg_class_data_final())
    if (final_query_t is_final = reinterpret_cast<final_query_t>(dlsym(RTLD_DEFAULT, "qore_dbg_class_data_final"))) {
        rv->setKeyValue("b_data_final", is_final(b), xsink);
        rv->setKeyValue("c_data_final", is_final(c), xsink);
    }
    // the members of B and C were built again: their maps, smaller than the size from which a map is indexed, have an
    // index of the new members, which their lookups use; the accessor checks agree with the classes' flags
    add_map_state(**rv, "a", a, xsink);
    add_map_state(**rv, "b", b, xsink);
    add_map_state(**rv, "c", c, xsink);
    return rv.release();
}

QoreValue abstract_impl(QoreObject*, AbstractPrivateData*, const QoreListNode*, RuntimeConfig&, ExceptionSink*) {
    return QoreValue(LateValue);
}

//! AncestryProbe::lateAbstract(string mode): the abstract methods of the later ancestors of a class that a subclass
//! inherited while the class got base classes (qore#7702)
/** \a mode:
    - \c "interface": A gets a later interface with an abstract method: A, B and C are abstract
    - \c "implementer": A inherits an interface with an abstract method and gets a later class that implements it:
      A, B and C can be instantiated
    - \c "jni": A inherits an interface with an abstract method; it is closed, gets a method that implements it and
      resolves its abstract methods (QoreClass::runtimeResolveAbstractMethods()), and is registered, as the jni module
      creates classes: A, B and C can be instantiated
    - \c "jni-resolve": as \c "jni", with B and C resolving their abstract methods in the gap as well
*/
QoreValue f_late_abstract(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    HARD_QORE_VALUE_PARAM(mode_str, const QoreStringNode, args, 0);
    std::string mode = mode_str->c_str();
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    bool jni = mode == "jni" || mode == "jni-resolve";
    bool resolve = mode == "jni-resolve";
    Scenario s;
    // an interface with an abstract method
    QoreClass* iface = s.create("I");
    iface->addAbstractMethod("m", Public, QCF_NO_FLAGS, bigIntTypeInfo);
    s.add(iface);
    QoreClass* early = s.create("Early");
    s.add(early);
    QoreClass* impl = nullptr;
    if (mode == "implementer") {
        impl = s.create("Impl");
        impl->addMethod("m", abstract_impl, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
        s.add(impl);
    }
    QoreClass* a = s.create("A");
    a->addBaseClass(early, true);
    if (mode != "interface") {
        // the interface is an early ancestor
        a->addBaseClass(iface, true);
    }
    QoreClass* b = s.create("B");
    b->addBaseClass(a, true);
    b->initializeBuiltin();
    if (resolve) {
        b->runtimeResolveAbstractMethods();
    }
    s.add(b);
    QoreClass* c = s.create("C");
    c->addBaseClass(b, true);
    c->initializeBuiltin();
    if (resolve) {
        c->runtimeResolveAbstractMethods();
    }
    s.add(c);
    rv->setKeyValue("b_error_before", instantiate_error(*b), xsink);
    if (mode == "interface") {
        a->addBaseClass(iface, true);
    } else if (impl) {
        a->addBaseClass(impl, true);
    }
    a->initializeBuiltin();
    if (jni) {
        // A is closed: it gets the method that implements the abstract method and resolves its abstract methods
        // before it is registered (the jni module's populateQoreClass() and runtimeResolveAbstractMethods())
        a->addMethod("m", abstract_impl, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
        a->runtimeResolveAbstractMethods();
    }
    s.add(a);
    rv->setKeyValue("a_error", instantiate_error(*a), xsink);
    rv->setKeyValue("b_error", instantiate_error(*b), xsink);
    rv->setKeyValue("c_error", instantiate_error(*c), xsink);
    // an object can be created where the class can be instantiated (a debug build asserts that it can when an object
    // is created)
    for (std::pair<const char*, QoreClass*> i : {std::make_pair("a", a), std::make_pair("b", b),
            std::make_pair("c", c)}) {
        {
            ReferenceHolder<QoreStringNode> err(instantiate_error(*i.second), xsink);
            if (!err->empty()) {
                rv->setKeyValue(std::string(i.first) + "_created", false, xsink);
                continue;
            }
        }
        ExceptionSink xs;
        ReferenceHolder<QoreObject> obj(i.second->execConstructor(nullptr, &xs), &xs);
        rv->setKeyValue(std::string(i.first) + "_created", !xs, xsink);
        if (xs) {
            xs.clear();
            continue;
        }
        obj->doDelete(xsink);
    }
    return rv.release();
}

//! the test hook of memberReaders(): called after the new members of a subclass are published, with the lock of the
//! completion held (see qore_dbg_set_member_publish_hook())
void member_publish_hook(const QoreClass* qc) {
    ReaderHandshake* h = reader_handshake;
    if (!h || qc != h->target) {
        return;
    }
    h->set(ReaderState::Published);
    h->wait(ReaderState::ReaderDone);
}

//! returns the libqore function that sets the test hook of the publication of the members of a subclass completed
//! (debug builds only), or nullptr
hook_setter_t get_member_hook_setter() {
    return reinterpret_cast<hook_setter_t>(dlsym(RTLD_DEFAULT, "qore_dbg_set_member_publish_hook"));
}

//! the results of the reader thread of memberReaders()
struct MemberReaderResult {
    //! the number of members declared by the class of the iterator made before the change, read after it
    int64 old_seen = -1;
    //! the number of members declared by the class of an iterator made after the change
    int64 new_seen = -1;
    //! the number of the later members found by name after the change
    int64 found = -1;
    //! the number of the later members of an object created after the change with their initial values
    int64 obj_found = -1;
    //! true if the reader failed with an exception
    bool failed = false;
};

//! AncestryProbe::memberReaders(int n): A gets \a n later ancestors, each with a member with an initial value, while
//! another thread reads the members of B, a subclass created in the gap (qore#7701)
QoreValue f_member_readers(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    int64 n = HARD_QORE_VALUE_INT(args, 0);
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    std::vector<QoreClass*> lates;
    std::vector<std::string> names;
    lates.reserve(n);
    names.reserve(n);
    for (int64 i = 0; i < n; ++i) {
        QoreClass* qc = s.create("L");
        names.push_back("late" + std::to_string(i));
        if (qc->addMember(names.back().c_str(), Public, bigIntTypeInfo, QoreValue(i), xsink)) {
            return QoreValue();
        }
        s.add(qc);
        lates.push_back(qc);
    }
    QoreClass* a = s.create("A");
    QoreClass* b = s.create("B");
    b->addBaseClass(a, true);
    if (b->addMember("bMember", Public, bigIntTypeInfo, QoreValue(-5), xsink)) {
        return QoreValue();
    }
    b->initializeBuiltin();
    s.add(b);

    hook_setter_t setter = get_member_hook_setter();
    QoreProgram* pgm = getProgram();
    MemberReaderResult r;
    {
        ReaderHandshake h;
        h.target = b;
        // the member hook is set and cleared by the guard; the ancestry hook is not used
        struct MemberHookGuard {
            MemberHookGuard(hook_setter_t setter) : setter(setter) {
                if (setter) {
                    setter(member_publish_hook);
                }
            }
            ~MemberHookGuard() {
                if (setter) {
                    setter(nullptr);
                }
            }
            MemberHookGuard(const MemberHookGuard&) = delete;
            MemberHookGuard& operator=(const MemberHookGuard&) = delete;
            hook_setter_t setter;
        } hook_guard(setter);
        ReaderGuard g(nullptr, h);
        g.reader = std::thread([&]() {
          // an exception (std::bad_alloc) ends the reader, which then does not leave the completion waiting
          try {
            // an iterator of the members of B before the change, positioned on its first member (B's own member, after
            // the inherited ones, which it walks)
            QoreClassMemberIterator old_it(*b);
            bool old_valid = old_it.next();
            if (!setter) {
                return;
            }
            h.set(ReaderState::HaveView);
            if (!h.wait(ReaderState::Published)) {
                return;
            }
            // the new members are published and the completion waits in the hook: the old iterator is still
            // readable, and new lookups see the new members
            int64 seen = old_valid ? 1 : 0;
            while (old_valid && old_it.next()) {
                ++seen;
            }
            r.old_seen = seen;
            r.new_seen = class_member_count(*b);
            int64 found = 0;
            for (const std::string& name : names) {
                if (b->findLocalMember(name.c_str())) {
                    ++found;
                }
            }
            r.found = found;
            // an object created now gets the members with their initial values; the thread is registered as a Qore
            // thread and enters the Program of the caller for it
            QoreForeignThreadHelper foreign;
            if (!foreign) {
                h.set(ReaderState::ReaderDone);
                return;
            }
            ExceptionSink xs;
            {
                QoreExternalProgramContextHelper pch(&xs, pgm);
                ReferenceHolder<QoreObject> obj(xs ? nullptr : b->execConstructor(nullptr, &xs), &xs);
                if (!xs) {
                    int64 obj_found = 0;
                    for (int64 i = 0; i < (int64)names.size(); ++i) {
                        if (object_member_int(**obj, names[i].c_str(), &xs) == i) {
                            ++obj_found;
                        }
                    }
                    r.obj_found = obj_found;
                    obj->doDelete(&xs);
                }
            }
            xs.clear();
            h.set(ReaderState::ReaderDone);
          } catch (...) {
            r.failed = true;
            h.set(ReaderState::Abort);
          }
        });
        if (!setter || h.wait(ReaderState::HaveView)) {
            for (QoreClass* qc : lates) {
                a->addBaseClass(qc, true);
            }
            a->initializeBuiltin();
            s.add(a);
        }
    }
    int64 found = 0;
    for (const std::string& name : names) {
        if (class_has_member(*b, name.c_str())) {
            ++found;
        }
    }
    rv->setKeyValue("found", found, xsink);
    rv->setKeyValue("hook", setter != nullptr, xsink);
    rv->setKeyValue("old_seen", r.old_seen, xsink);
    rv->setKeyValue("new_seen", r.new_seen, xsink);
    rv->setKeyValue("found_in_hook", r.found, xsink);
    rv->setKeyValue("obj_found_in_hook", r.obj_found, xsink);
    rv->setKeyValue("reader_failed", r.failed, xsink);
    return rv.release();
}

//! AncestryProbe::copyInGap(Program target, code cb, bool abstract): B is imported into \a target by \a cb in the gap
//! (qore#7701, qore#7702)
/** The classes are created in a namespace of the calling Program; \a cb is called in the gap with the path of B, to
    import it into \a target as \c "DataB"; A then gets a later ancestor with a member with an initial value, and with
    \a abstract, a later interface with an abstract method.  Returns the members of the copy and of an object of it
    (check_members() with the prefix \c "copy"), and the error of its instantiation check (\c copy_instantiate_error)
*/
QoreValue f_copy_in_gap(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    ReferenceHolder<QoreProgram> target(get_program(HARD_QORE_VALUE_OBJECT(args, 0), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    HARD_QORE_VALUE_PARAM(cb, const ResolvedCallReferenceNode, args, 1);
    bool abstract = HARD_QORE_VALUE_BOOL(args, 2);
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    QoreNamespace* ns = getProgram()->getRootNS()->findCreateNamespacePath(abstract ? "AncestryProbeDataAbstract"
        : "AncestryProbeData");
    Scenario s(ns);
    QoreClass* early = s.create("Early");
    s.add(early);
    QoreClass* late = s.create("LateM");
    late->addMember("lateMember", Public, bigIntTypeInfo, QoreValue(LateValue), xsink);
    s.add(late);
    QoreClass* iface = nullptr;
    if (abstract) {
        iface = s.create("I");
        iface->addAbstractMethod("m", Public, QCF_NO_FLAGS, bigIntTypeInfo);
        s.add(iface);
    }
    QoreClass* a = s.create("A");
    a->addBaseClass(early, true);
    QoreClass* b = s.create("B");
    b->addBaseClass(a, true);
    b->addMember("bMember", Public, bigIntTypeInfo, QoreValue(3), xsink);
    b->initializeBuiltin();
    s.add(b);
    {
        ReferenceHolder<QoreListNode> cb_args(new QoreListNode(autoTypeInfo), xsink);
        cb_args->push(new QoreStringNode(s.path(b)), xsink);
        ValueHolder v(cb->invoke(*cb_args, xsink), xsink);
    }
    // A is completed also if the callback raised an exception
    a->addBaseClass(late, true);
    if (iface) {
        a->addBaseClass(iface, true);
    }
    a->initializeBuiltin();
    s.add(a);
    if (*xsink) {
        return QoreValue();
    }
    const QoreClass* copy = target->findClass("DataB", xsink);
    if (!copy) {
        if (!*xsink) {
            xsink->raiseException("ANCESTRY-PROBE-ERROR", "class 'DataB' not found in the target Program");
        }
        return QoreValue();
    }
    rv->setKeyValue("copy_instantiate_error", instantiate_error(*copy), xsink);
    check_members(*const_cast<QoreClass*>(copy), "copy", {"bMember", "lateMember"}, **rv, xsink);
    // the maps and the accessor checks of B and of its import copy, both built again (debug builds)
    add_map_state(**rv, "b", b, xsink);
    add_map_state(**rv, "copy", copy, xsink);
    return rv.release();
}

//! AncestryProbe::memberMapFaults(): the changes of member maps whose members were built again, with the build of
//! their new index failing (debug builds: qore_dbg_member_map_faults(); qore#7701); returns nothing in a release build
QoreValue f_member_map_faults(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    typedef QoreHashNode* (*faults_t)();
    faults_t faults = reinterpret_cast<faults_t>(dlsym(RTLD_DEFAULT, "qore_dbg_member_map_faults"));
    if (!faults) {
        return QoreValue();
    }
    QoreHashNode* rv = faults();
    if (!rv) {
        xsink->raiseException("ANCESTRY-PROBE-ERROR", "qore_dbg_member_map_faults() ran out of memory");
    }
    return rv;
}
//! AncestryProbe::openIntermediate(bool a_first): C inherits B, which is open and inherits A, which is open too; A
//! and B get later ancestors with members, and B gets a member of its own after it is closed, then they are
//! registered, A first if \a a_first, else B first (qore#7701)
QoreValue f_open_intermediate(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    bool a_first = HARD_QORE_VALUE_BOOL(args, 0);
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* early = s.create("Early");
    early->addMember("earlyMember", Public, bigIntTypeInfo, QoreValue(1), xsink);
    s.add(early);
    QoreClass* late_a = s.create("LateA");
    late_a->addMember("lateA", Public, bigIntTypeInfo, QoreValue(LateValue), xsink);
    s.add(late_a);
    QoreClass* late_b = s.create("LateB");
    late_b->addMember("lateB", Public, bigIntTypeInfo, QoreValue(43), xsink);
    s.add(late_b);
    QoreClass* a = s.create("A");
    a->addBaseClass(early, true);
    QoreClass* b = s.create("B");
    b->addBaseClass(a, true);
    QoreClass* c = s.create("C");
    c->addBaseClass(b, true);
    c->addMember("cMember", Public, bigIntTypeInfo, QoreValue(3), xsink);
    c->initializeBuiltin();
    s.add(c);
    if (*xsink) {
        return QoreValue();
    }
    auto complete_a = [&]() {
        a->addBaseClass(late_a, true);
        a->initializeBuiltin();
        s.add(a);
    };
    auto complete_b = [&]() -> int {
        b->addBaseClass(late_b, true);
        b->initializeBuiltin();
        if (b->addMember("bField", Public, bigIntTypeInfo, QoreValue(5), xsink)) {
            return -1;
        }
        s.add(b);
        return 0;
    };
    if (a_first) {
        complete_a();
        // C waits for B, which is not complete
        rv->setKeyValue("c_lateA_between", class_has_member(*c, "lateA"), xsink);
        if (complete_b()) {
            return QoreValue();
        }
    } else {
        if (complete_b()) {
            return QoreValue();
        }
        // B and C wait for A, which is not complete
        rv->setKeyValue("c_lateA_between", class_has_member(*c, "lateA"), xsink);
        rv->setKeyValue("b_lateA_between", class_has_member(*b, "lateA"), xsink);
        complete_a();
    }
    std::vector<const char*> names = {"earlyMember", "lateA", "lateB", "bField"};
    check_members(*b, "b", names, **rv, xsink);
    names.push_back("cMember");
    check_members(*c, "c", names, **rv, xsink);
    return rv.release();
}

//! AncestryProbe::twoOpenParentsMembers(bool a1_first): B inherits A1 and A2, which are both open; each gets a later
//! ancestor with a member, and they are registered, A1 first if \a a1_first, else A2 first (qore#7701)
QoreValue f_two_open_parents_members(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    bool a1_first = HARD_QORE_VALUE_BOOL(args, 0);
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* l1 = s.create("L");
    l1->addMember("l1", Public, bigIntTypeInfo, QoreValue(1), xsink);
    s.add(l1);
    QoreClass* l2 = s.create("L");
    l2->addMember("l2", Public, bigIntTypeInfo, QoreValue(2), xsink);
    s.add(l2);
    QoreClass* a1 = s.create("A");
    QoreClass* a2 = s.create("A");
    QoreClass* b = s.create("B");
    b->addBaseClass(a1, true);
    b->addBaseClass(a2, true);
    b->initializeBuiltin();
    s.add(b);
    if (*xsink) {
        return QoreValue();
    }
    auto complete = [&](QoreClass* a, QoreClass* l) {
        a->addBaseClass(l, true);
        a->initializeBuiltin();
        s.add(a);
    };
    if (a1_first) {
        complete(a1, l1);
    } else {
        complete(a2, l2);
    }
    // B waits for the other parent class
    rv->setKeyValue("between_l1", class_has_member(*b, "l1"), xsink);
    rv->setKeyValue("between_l2", class_has_member(*b, "l2"), xsink);
    if (a1_first) {
        complete(a2, l2);
    } else {
        complete(a1, l1);
    }
    check_members(*b, "b", {"l1", "l2"}, **rv, xsink);
    return rv.release();
}

typedef int64 (*storage_count_t)(const QoreClass*, const QoreClass*);

//! AncestryProbe::contextStorageRace(): the members that the class context of a later ancestor has a storage of in
//! an object of B are looked up by another thread, which builds the list before A is complete and decides whether to
//! keep it after (qore#7701)
/** The lookup is made with the libqore debug function \c qore_dbg_class_context_storage_count(); its test hook
    (\c qore_dbg_set_context_storage_hook()) makes it wait between the build of the list and the decision to cache it,
    while A is completed; the list built from the old members of B must not be cached.  Returns nothing in a release
    build
*/
QoreValue f_context_storage_race(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    hook_setter_t setter = reinterpret_cast<hook_setter_t>(dlsym(RTLD_DEFAULT, "qore_dbg_set_context_storage_hook"));
    storage_count_t count = reinterpret_cast<storage_count_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_class_context_storage_count"));
    if (!setter || !count) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    // A declares a private:internal member, and a later ancestor a public member of the same name: the member of B
    // that holds them gets the storage of the class context of the later ancestor when its members are built again
    // (the private:internal members of a class context itself are found in its own members, whatever B has)
    QoreClass* late = s.create("LateI");
    if (late->addMember("q", Public, bigIntTypeInfo, QoreValue(7), xsink)) {
        return QoreValue();
    }
    s.add(late);
    QoreClass* a = s.create("A");
    if (a->addMember("q", Internal, bigIntTypeInfo, QoreValue(1), xsink)) {
        return QoreValue();
    }
    QoreClass* b = s.create("B");
    b->addBaseClass(a, true);
    b->initializeBuiltin();
    s.add(b);

    int64 during = -1;
    bool failed = false;
    {
        ReaderHandshake h;
        h.target = b;
        struct HookGuard {
            HookGuard(hook_setter_t setter) : setter(setter) {
                setter(member_publish_hook);
            }
            ~HookGuard() {
                setter(nullptr);
            }
            HookGuard(const HookGuard&) = delete;
            HookGuard& operator=(const HookGuard&) = delete;
            hook_setter_t setter;
        } hook_guard(setter);
        ReaderGuard g(nullptr, h);
        g.reader = std::thread([&]() {
            try {
                QoreForeignThreadHelper foreign;
                // the lookup waits in the hook (member_publish_hook(): Published, then ReaderDone) after it has
                // built the list
                during = count(b, late);
            } catch (...) {
                failed = true;
                h.set(ReaderState::Abort);
            }
        });
        // the lookup has built the list from the members of B before A is complete
        if (h.wait(ReaderState::Published)) {
            a->addBaseClass(late, true);
            a->initializeBuiltin();
            s.add(a);
            // the lookup decides whether to cache the list now
            h.set(ReaderState::ReaderDone);
        }
    }
    rv->setKeyValue("during", during, xsink);
    rv->setKeyValue("reader_failed", failed, xsink);
    rv->setKeyValue("b_has_q", class_has_member(*b, "q"), xsink);
    // a lookup now finds the member of the later ancestor: the list built from the old members was not cached
    rv->setKeyValue("after", count(b, late), xsink);
    // the reference: the same classes, with the first lookup made once A is complete
    {
        QoreClass* late2 = s.create("LateI");
        late2->addMember("q", Public, bigIntTypeInfo, QoreValue(7), xsink);
        s.add(late2);
        QoreClass* a2 = s.create("A");
        a2->addMember("q", Internal, bigIntTypeInfo, QoreValue(1), xsink);
        QoreClass* b2 = s.create("B");
        b2->addBaseClass(a2, true);
        b2->initializeBuiltin();
        s.add(b2);
        a2->addBaseClass(late2, true);
        a2->initializeBuiltin();
        s.add(a2);
        rv->setKeyValue("fresh", count(b2, late2), xsink);
    }
    return rv.release();
}

//! AncestryProbe::abandonedParent(): A is closed, gets a member and is abandoned (not registered in a namespace), as
//! the jni module abandons a class whose name another class took meanwhile; it is finalized with
//! QoreClass::finalizeBuiltinWithoutRegistration() where libqore has it (qore#7701)
QoreValue f_abandoned_parent(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* late = s.create("LateM");
    late->addMember("lateMember", Public, bigIntTypeInfo, QoreValue(LateValue), xsink);
    s.add(late);
    QoreClass* b = s.create("B");
    typedef int64 (*dep_count_t)(const QoreProgram*);
    dep_count_t dep_count = reinterpret_cast<dep_count_t>(dlsym(RTLD_DEFAULT, "qore_dbg_program_dep_count"));
    QoreProgram* pgm = getProgram();
    {
        // A is created for the calling Program, as the jni module creates its classes: it takes a dependency
        // reference to it; A outlives the release of this reference: the list of ancestors of B references it
        std::string aname = "A" + std::to_string(++class_seq);
        std::string apath = "AncestryProbeScenario::" + aname;
        int64 dep_before = dep_count ? dep_count(pgm) : -1;
        QoreClassHolder a(new QoreBuiltinClass(pgm, aname.c_str(), apath.c_str()));
        QoreClass* ac = a;
        if (dep_count) {
            rv->setKeyValue("dep_created", dep_count(pgm) - dep_before, xsink);
        }
        b->addBaseClass(ac, true);
        b->initializeBuiltin();
        s.add(b);
        ac->addBaseClass(late, true);
        ac->initializeBuiltin();
        if (ac->addMember("aField", Public, bigIntTypeInfo, QoreValue(5), xsink)) {
            return QoreValue();
        }
#ifdef _QORE_HAS_QORECLASS_FINALIZE_WITHOUT_REGISTRATION
        ac->finalizeBuiltinWithoutRegistration();
        // the dependency reference to the Program is released
        if (dep_count) {
            rv->setKeyValue("dep_finalized", dep_count(pgm) - dep_before, xsink);
        }
        // a second call does nothing
        ac->finalizeBuiltinWithoutRegistration();
        if (dep_count) {
            rv->setKeyValue("dep_again", dep_count(pgm) - dep_before, xsink);
        }
        rv->setKeyValue("api", true, xsink);
#else
        rv->setKeyValue("api", false, xsink);
#endif
        check_members(*ac, "a", {"lateMember", "aField"}, **rv, xsink);
    }
    check_members(*b, "b", {"lateMember", "aField"}, **rv, xsink);
    return rv.release();
}

//! the value that the getter of the accessor members of the probe returns
constexpr int64 AccessorValue = 77;

QoreValue accessor_get(QoreObject*, AbstractPrivateData*, const char*, const void*, ExceptionSink*) {
    return QoreValue(AccessorValue);
}

void accessor_set(QoreObject*, AbstractPrivateData*, const char*, const void*, QoreValue, ExceptionSink*) {
}

//! the number of calls of the release function of the module data of lateAccessorFault()
std::atomic<int> fault_accessor_releases{0};

//! the release function of the module data of the accessors of lateAccessorFault()
void fault_accessor_release(const void*) {
    ++fault_accessor_releases;
}

//! AncestryProbe::lateAccessorFault(): a member with accessors is added to a class that is finalized (its members
//! are frozen), as the jni module adds the fields of a Java class, with the build of the new index of the members
//! failing (debug builds: qore_dbg_arm_member_index_fault(); qore#7701); returns nothing in a release build
/** The class has private members only.  Returns \c threw (the addition raised std::bad_alloc),
    \c releases_after_fault (the calls of the release function of the module data then: 1, as the member and its
    accessors are freed), \c found_after_fault, the state of the class's member map then (add_map_state(), prefix
    \c fault), \c plain_threw and \c plain_found (a public member without accessors added with the same fault),
    the state then (prefix \c plain), \c retry_rc, \c retry_found, \c releases_after_retry (the addition of the
    member with accessors without the fault) and the state then (prefix \c retry)
*/
QoreValue f_late_accessor_fault(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    typedef void (*arm_t)(int);
    arm_t arm = reinterpret_cast<arm_t>(dlsym(RTLD_DEFAULT, "qore_dbg_arm_member_index_fault"));
    if (!arm) {
        return QoreValue();
    }
#ifdef _QORE_HAS_QORECLASS_FINALIZE_WITHOUT_REGISTRATION
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    std::string name = "AccFault" + std::to_string(++class_seq);
    std::string path = "AncestryProbeScenario::" + name;
    QoreClassHolder c(new QoreBuiltinClass(name.c_str(), path.c_str()));
    QoreClass* qc = c;
    // enough members that the addition below builds an index of the members (QoreMemberMap::IndexThreshold, 8),
    // whose build the fault point fails
    for (int i = 0; i < 8; ++i) {
        std::string mname = "plain" + std::to_string(i);
        if (qc->addMember(mname.c_str(), Private, bigIntTypeInfo, QoreValue(1), xsink)) {
            return QoreValue();
        }
    }
    // the members are frozen; the class is not reachable, so a module can still add members to it
    qc->finalizeBuiltinWithoutRegistration();
    fault_accessor_releases = 0;
    static int data;
    bool threw = false;
    arm(1);
    try {
        qc->addBuiltinMemberWithAccessors("acc", Public, bigIntOrNothingTypeInfo, accessor_get, accessor_set, &data,
            fault_accessor_release, xsink);
    } catch (std::bad_alloc&) {
        threw = true;
    }
    arm(0);
    if (*xsink) {
        return QoreValue();
    }
    rv->setKeyValue("threw", threw, xsink);
    rv->setKeyValue("releases_after_fault", static_cast<int64>(fault_accessor_releases.load()), xsink);
    rv->setKeyValue("found_after_fault", class_has_member(*qc, "acc"), xsink);
    add_map_state(**rv, "fault", qc, xsink);
    if (!threw) {
        // the fault point was not reached: the member was added, and adding it again is not allowed
        return rv.release();
    }
    // a public member without accessors, with the same fault: freed, and the class still declares no public member
    bool plain_threw = false;
    arm(1);
    try {
        qc->addMember("plainLate", Public, bigIntTypeInfo, QoreValue(2), xsink);
    } catch (std::bad_alloc&) {
        plain_threw = true;
    }
    arm(0);
    if (*xsink) {
        return QoreValue();
    }
    rv->setKeyValue("plain_threw", plain_threw, xsink);
    rv->setKeyValue("plain_found", class_has_member(*qc, "plainLate"), xsink);
    add_map_state(**rv, "plain", qc, xsink);
    int rc = qc->addBuiltinMemberWithAccessors("acc", Public, bigIntOrNothingTypeInfo, accessor_get, accessor_set,
        &data, fault_accessor_release, xsink);
    rv->setKeyValue("retry_rc", static_cast<int64>(rc), xsink);
    rv->setKeyValue("retry_found", class_has_member(*qc, "acc"), xsink);
    rv->setKeyValue("releases_after_retry", static_cast<int64>(fault_accessor_releases.load()), xsink);
    add_map_state(**rv, "retry", qc, xsink);
    return rv.release();
#else
    return QoreValue();
#endif
}

//! AncestryProbe::openAccessorFault(): a member with accessors is added to a class that is not finalized, with the
//! update of the index of its members failing (debug builds: qore_dbg_arm_member_index_fault(); qore#7701); returns
//! nothing in a release build
/** The map of a class that is not finalized keeps a member whose index update fails (it drops its index, and its
    lookups search the list): the member is kept with its accessors, whose module data are not released, and the class
    has the flags of a class with members with accessors and of a class with a public member (its other members are
    private).  Returns \c threw, \c found_after_fault,
    \c releases_after_fault and the state of the class's member map and accessor check (add_map_state(), prefix
    \c open)
*/
QoreValue f_open_accessor_fault(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    typedef void (*arm_t)(int);
    arm_t arm = reinterpret_cast<arm_t>(dlsym(RTLD_DEFAULT, "qore_dbg_arm_member_index_fault"));
    if (!arm) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    std::string name = "AccOpenFault" + std::to_string(++class_seq);
    std::string path = "AncestryProbeScenario::" + name;
    QoreClassHolder c(new QoreBuiltinClass(name.c_str(), path.c_str()));
    QoreClass* qc = c;
    // enough members that the map has an index (QoreMemberMap::IndexThreshold, 8), which the addition below updates
    for (int i = 0; i < 8; ++i) {
        std::string mname = "plain" + std::to_string(i);
        if (qc->addMember(mname.c_str(), Private, bigIntTypeInfo, QoreValue(1), xsink)) {
            return QoreValue();
        }
    }
    fault_accessor_releases = 0;
    static int data;
    bool threw = false;
    arm(1);
    try {
        qc->addBuiltinMemberWithAccessors("acc", Public, bigIntOrNothingTypeInfo, accessor_get, accessor_set, &data,
            fault_accessor_release, xsink);
    } catch (std::bad_alloc&) {
        threw = true;
    }
    arm(0);
    if (*xsink) {
        return QoreValue();
    }
    rv->setKeyValue("threw", threw, xsink);
    rv->setKeyValue("found_after_fault", class_has_member(*qc, "acc"), xsink);
    rv->setKeyValue("releases_after_fault", static_cast<int64>(fault_accessor_releases.load()), xsink);
    add_map_state(**rv, "open", qc, xsink);
    return rv.release();
}

//! returns a new registered class that has the private data of a later ancestor (a constructor) and a member with
//! accessors, as the jni module declares the fields of a Java class
QoreClass* create_accessor_class(Scenario& s) {
    QoreClass* qc = s.create("LateAcc");
    qc->addConstructor(nullptr, late_constructor);
    qc->setDestructor(late_destructor);
    qc->addBuiltinMemberWithAccessors("acc", Public, bigIntOrNothingTypeInfo, accessor_get, accessor_set);
    s.add(qc);
    return qc;
}

//! AncestryProbe::lateAccessor(): a later ancestor of A has a member with accessors; B and C, created in the gap,
//! read it through the accessors once A is complete (qore#7701)
QoreValue f_late_accessor(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* late = create_accessor_class(s);
    QoreClass* a = s.create("A");
    QoreClass* b = s.create("B");
    b->addBaseClass(a, false);
    b->initializeBuiltin();
    s.add(b);
    QoreClass* c = s.create("C");
    c->addBaseClass(b, false);
    c->initializeBuiltin();
    s.add(c);
    a->addBaseClass(late, false);
    a->initializeBuiltin();
    s.add(a);
    check_members(*a, "a", {"acc"}, **rv, xsink);
    check_members(*b, "b", {"acc"}, **rv, xsink);
    check_members(*c, "c", {"acc"}, **rv, xsink);
    // the accessor checks of the classes, whose members have accessors (debug builds)
    add_map_state(**rv, "a", a, xsink);
    add_map_state(**rv, "b", b, xsink);
    add_map_state(**rv, "c", c, xsink);
    return rv.release();
}

//! AncestryProbe::gapObject(): an object of B created in the gap is used once A is complete (qore#7701)
QoreValue f_gap_object(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* early = s.create("Early");
    early->addMember("earlyMember", Public, bigIntTypeInfo, QoreValue(1), xsink);
    s.add(early);
    QoreClass* late = s.create("LateM");
    late->addMember("lateMember", Public, bigIntOrNothingTypeInfo, QoreValue(LateValue), xsink);
    s.add(late);
    QoreClass* a = s.create("A");
    a->addBaseClass(early, false);
    QoreClass* b = s.create("B");
    b->addBaseClass(a, false);
    b->addMember("bMember", Public, bigIntTypeInfo, QoreValue(3), xsink);
    b->initializeBuiltin();
    s.add(b);
    if (*xsink) {
        return QoreValue();
    }
    // the object of the gap
    ReferenceHolder<QoreObject> obj(b->execConstructor(nullptr, xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    a->addBaseClass(late, false);
    a->initializeBuiltin();
    s.add(a);
    // it keeps the members that it was created with; the member of the later ancestor was not initialized in it, and
    // can be assigned
    rv->setKeyValue("gap_bMember", object_member_int(**obj, "bMember", xsink), xsink);
    rv->setKeyValue("gap_lateMember", object_member_int(**obj, "lateMember", xsink), xsink);
    obj->setValue("lateMember", QoreValue((int64)5), xsink);
    if (*xsink) {
        return QoreValue();
    }
    rv->setKeyValue("gap_lateMember_assigned", object_member_int(**obj, "lateMember", xsink), xsink);
    obj->doDelete(xsink);
    // a new object gets it
    check_members(*b, "b", {"earlyMember", "lateMember", "bMember"}, **rv, xsink);
    return rv.release();
}

typedef QoreHashNode* (*member_state_t)(const QoreClass*, const char*);

//! AncestryProbe::hiddenMember(string mode): B declares a member that A declares private:internal and that an
//! ancestor of A declares as well; the member of B, built again, is the same as in a B created once A is complete
//! (qore#7701)
/** \a mode: \c "open": B is created while A gets base classes, and A gets a later ancestor that declares the member;
    \c "closed": A inherits an early ancestor that declares the member, and B is created after A is closed and before
    it is registered (the jni module's populate window), when the member of A has the parent declaration of the early
    ancestor.  Returns the context state of the members of B (\c b_<member>_context_size,
    \c b_<member>_parent_members) and of the reference (\c ref_...), with the debug function
    \c qore_dbg_class_member_state(), and the public member of objects of both; nothing in a release build
*/
QoreValue f_hidden_member(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    member_state_t state = reinterpret_cast<member_state_t>(dlsym(RTLD_DEFAULT, "qore_dbg_class_member_state"));
    if (!state) {
        return QoreValue();
    }
    HARD_QORE_VALUE_PARAM(mode_str, const QoreStringNode, args, 0);
    bool closed = !strcmp(mode_str->c_str(), "closed");
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    auto make = [&](bool gap, const char* prefix) -> int {
        // the ancestor that declares the members as well: early in the closed mode, later in the open mode
        QoreClass* anc = s.create("AncH");
        if (anc->addMember("h", Public, bigIntTypeInfo, QoreValue(9), xsink)
                || anc->addMember("h2", Public, bigIntTypeInfo, QoreValue(8), xsink)) {
            return -1;
        }
        s.add(anc);
        QoreClass* a = s.create("A");
        if (a->addMember("h", Internal, bigIntTypeInfo, QoreValue(1), xsink)) {
            return -1;
        }
        if (closed) {
            a->addBaseClass(anc, false);
        }
        QoreClass* b = s.create("B");
        auto make_b = [&]() -> int {
            b->addBaseClass(a, false);
            if (b->addMember("h", Public, bigIntTypeInfo, QoreValue(3), xsink)
                    || b->addMember("h2", Internal, bigIntTypeInfo, QoreValue(4), xsink)) {
                return -1;
            }
            b->initializeBuiltin();
            s.add(b);
            return 0;
        };
        if (!closed) {
            if (gap && make_b()) {
                return -1;
            }
            a->addBaseClass(anc, false);
        }
        a->initializeBuiltin();
        // the populate window of the closed mode: A is closed and gets a member before it is registered
        if (closed && gap && make_b()) {
            return -1;
        }
        if (a->addMember("aField", Public, bigIntTypeInfo, QoreValue(5), xsink)) {
            return -1;
        }
        s.add(a);
        if (!gap && make_b()) {
            return -1;
        }
        std::string p(prefix);
        for (const char* m : {"h", "h2"}) {
            ReferenceHolder<QoreHashNode> h(state(b, m), xsink);
            if (h) {
                rv->setKeyValue(p + "_" + m + "_context_size", h->getKeyValue("context_size").refSelf(), xsink);
                rv->setKeyValue(p + "_" + m + "_parent_members", h->getKeyValue("parent_members").refSelf(), xsink);
            }
        }
        // the public members only: a read of a private:internal member from outside the class asserts in a debug
        // build
        check_members(*b, p, {"h", "aField"}, **rv, xsink);
        return 0;
    };
    if (make(true, "b") || make(false, "ref")) {
        return QoreValue();
    }
    return rv.release();
}

typedef int64 (*link_count_t)();

//! AncestryProbe::retiredCopy(code cb): \a cb imports B in the gap into a Program, which names a type derived from the
//! copy and is deleted, so that the copy is retired rather than freed; A is completed afterwards (qore#7701)
/** Returns the number of the links of the registry of the data before the import (\c links_before), after \a cb
    (\c links_after_cb) and after A is complete (\c links_after), with \c qore_dbg_data_link_count(); nothing in a
    release build
*/
QoreValue f_retired_copy(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    link_count_t links = reinterpret_cast<link_count_t>(dlsym(RTLD_DEFAULT, "qore_dbg_data_link_count"));
    if (!links) {
        return QoreValue();
    }
    HARD_QORE_VALUE_PARAM(cb, const ResolvedCallReferenceNode, args, 0);
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    QoreNamespace* ns = getProgram()->getRootNS()->findCreateNamespacePath("AncestryProbeRetired");
    Scenario s(ns);
    QoreClass* late = s.create("LateM");
    late->addMember("lateMember", Public, bigIntTypeInfo, QoreValue(LateValue), xsink);
    s.add(late);
    QoreClass* a = s.create("A");
    QoreClass* b = s.create("B");
    b->addBaseClass(a, true);
    b->initializeBuiltin();
    s.add(b);
    rv->setKeyValue("links_before", links(), xsink);
    {
        ReferenceHolder<QoreListNode> cb_args(new QoreListNode(autoTypeInfo), xsink);
        cb_args->push(new QoreStringNode(s.path(b)), xsink);
        ValueHolder v(cb->invoke(*cb_args, xsink), xsink);
    }
    rv->setKeyValue("links_after_cb", links(), xsink);
    // A is completed also if the callback raised an exception: a retired copy is not completed
    a->addBaseClass(late, true);
    a->initializeBuiltin();
    s.add(a);
    if (*xsink) {
        return QoreValue();
    }
    rv->setKeyValue("links_after", links(), xsink);
    rv->setKeyValue("b_has_lateMember", class_has_member(*b, "lateMember"), xsink);
    return rv.release();
}

//! the state of copyAccessorRace()
struct CopyRaceState {
    std::mutex m;
    std::condition_variable cv;
    const QoreClass* target = nullptr;
    //! the point of the copy constructor (see qore_dbg_set_class_copy_hook()) at which the copy waits
    int point = 0;
    //! 0: waiting, 1: the copy waits in the hook, 2: A is complete, -1: aborted
    int state = 0;

    void set(int s) {
        std::lock_guard<std::mutex> al(m);
        if (state != -1) {
            state = s;
        }
        cv.notify_all();
    }

    bool wait(int s) {
        std::unique_lock<std::mutex> al(m);
        cv.wait(al, [&] { return state == s || state == -1; });
        return state != -1;
    }
};

CopyRaceState* copy_race = nullptr;

void copy_race_hook(const QoreClass* old, int point) {
    CopyRaceState* r = copy_race;
    if (!r || old != r->target || point != r->point) {
        return;
    }
    // the copy reads the state of B only once A is complete, by the other thread
    r->set(1);
    r->wait(2);
}

typedef void (*class_hook_setter_t)(void (*)(const QoreClass*, int));

//! AncestryProbe::copyAccessorRace(Program target, code cb, int point): B is imported into \a target as \c "AccB" by
//! \a cb while another thread completes A, whose later ancestor has a member with accessors: the copy waits in the
//! test hook of the copy (\c qore_dbg_set_class_copy_hook()) at the point \a point until A is complete: 1 after its
//! initializer list copied the flag of the accessors, 2 after it copied the list of ancestors (qore#7701, qore#7614);
//! nothing in a release build
QoreValue f_copy_accessor_race(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    class_hook_setter_t setter = reinterpret_cast<class_hook_setter_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_set_class_copy_hook"));
    if (!setter) {
        return QoreValue();
    }
    ReferenceHolder<QoreProgram> target(get_program(HARD_QORE_VALUE_OBJECT(args, 0), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    HARD_QORE_VALUE_PARAM(cb, const ResolvedCallReferenceNode, args, 1);
    int point = static_cast<int>(HARD_QORE_VALUE_INT(args, 2));
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    // A and its later ancestor in a namespace of no Program, which the other thread registers A in; B in a namespace
    // of the calling Program, to import it
    Scenario s;
    QoreNamespace* ns = getProgram()->getRootNS()->findCreateNamespacePath("AncestryProbeAccessor");
    Scenario sb(ns);
    QoreClass* late = create_accessor_class(s);
    QoreClass* a = s.create("A");
    QoreClass* b = sb.create("B");
    b->addBaseClass(a, false);
    b->initializeBuiltin();
    sb.add(b);

    CopyRaceState r;
    r.target = b;
    r.point = point;
    bool failed = false;
    bool completed = false;
    {
        struct Guard {
            Guard(class_hook_setter_t setter, CopyRaceState& r) : setter(setter), r(r) {
                copy_race = &r;
                setter(copy_race_hook);
            }
            ~Guard() {
                r.set(-1);
                if (worker.joinable()) {
                    worker.join();
                }
                setter(nullptr);
                copy_race = nullptr;
            }
            Guard(const Guard&) = delete;
            Guard& operator=(const Guard&) = delete;
            class_hook_setter_t setter;
            CopyRaceState& r;
            std::thread worker;
        } g(setter, r);
        g.worker = std::thread([&]() {
            try {
                QoreForeignThreadHelper foreign;
                if (!r.wait(1)) {
                    return;
                }
                a->addBaseClass(late, false);
                a->initializeBuiltin();
                s.add(a);
                completed = true;
                r.set(2);
            } catch (...) {
                failed = true;
                r.set(-1);
            }
        });
        ReferenceHolder<QoreListNode> cb_args(new QoreListNode(autoTypeInfo), xsink);
        cb_args->push(new QoreStringNode(sb.path(b)), xsink);
        ValueHolder v(cb->invoke(*cb_args, xsink), xsink);
    }
    if (*xsink) {
        return QoreValue();
    }
    rv->setKeyValue("worker_failed", failed, xsink);
    rv->setKeyValue("a_complete", completed, xsink);
    check_members(*b, "b", {"acc"}, **rv, xsink);
    rv->setKeyValue("b_late", has_ancestor(b, late), xsink);
    const QoreClass* copy = target->findClass("AccB", xsink);
    if (!copy) {
        if (!*xsink) {
            xsink->raiseException("ANCESTRY-PROBE-ERROR", "class 'AccB' not found in the target Program");
        }
        return QoreValue();
    }
    // the copy has the later ancestor (its private data is set by the constructor of the ancestor) and its member
    rv->setKeyValue("copy_late", has_ancestor(copy, late), xsink);
    if (has_ancestor(copy, late)) {
        check_members(*const_cast<QoreClass*>(copy), "copy", {"acc"}, **rv, xsink);
    }
    return rv.release();
}

typedef void (*abstract_resolve_hook_setter_t)(void (*)(const QoreClass*, int));
typedef void (*abstract_resolve_counters_t)(int64*, int64*, int64*);

//! the counters of the resolutions of the abstract methods of classes (qore#7993); debug builds only
struct AbstractResolveCounters {
    int64 inside = 0;
    int64 writes = 0;
    int64 resolutions = 0;
};

abstract_resolve_counters_t get_abstract_resolve_counters() {
    return reinterpret_cast<abstract_resolve_counters_t>(dlsym(RTLD_DEFAULT, "qore_dbg_abstract_resolve_counters"));
}

AbstractResolveCounters read_abstract_resolve_counters(abstract_resolve_counters_t f) {
    AbstractResolveCounters c;
    f(&c.inside, &c.writes, &c.resolutions);
    return c;
}

//! frees the private data of an object of \c C of the jni recipe of qore#7993
void recipe_destructor(QoreObject*, AbstractPrivateData* data, RuntimeConfig&, ExceptionSink* xsink) {
    data->deref(xsink);
}

//! the classes of the jni recipe of qore#7993: builtin \c I declares the abstract method \c m(), builtin \c C
//! implements it, \c P inherits \c C and \c I (its resolution creates \c P::m() for the variant of \c C), and \c X
//! inherits \c P and has methods of its own
struct AbstractRecipe {
    QoreClass* p = nullptr;

    explicit AbstractRecipe(Scenario& s) {
        QoreClass* i = s.create("I");
        i->initializeBuiltin();
        i->addAbstractMethod("m", Public, QCF_NO_FLAGS, bigIntTypeInfo, 0);
        s.add(i);
        QoreClass* c = s.create("C");
        c->initializeBuiltin();
        // its private data, which m() returns a value of
        c->addConstructor(nullptr, late_constructor);
        c->setDestructor(recipe_destructor);
        c->addMethod("m", late_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
        s.add(c);
        p = s.create("P");
        p->addBaseClass(c, false);
        p->addBaseClass(i, false);
        p->initializeBuiltin();
        p->runtimeResolveAbstractMethods();
        s.add(p);
    }

    //! returns a new subclass \a X of \c P with the methods \c x1() and \c x2(), not registered; resolved if
    //! \a resolve, as the jni module resolves a class before it registers it
    QoreClass* createX(Scenario& s, bool resolve) {
        QoreClass* x = s.create("X");
        x->addBaseClass(p, false);
        x->initializeBuiltin();
        x->addMethod("x1", late_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
        x->addMethod("x2", late_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
        if (resolve) {
            x->runtimeResolveAbstractMethods();
        }
        return x;
    }

    //! returns a new subclass \a X of \c P and of \a e, a class that is still getting base classes (returned in
    //! \a e, not registered), resolved, with a method added after its resolution (which resolves it again when it is
    //! registered, before it is published) and registered; then \a e gets a later base class, so that the next
    //! resolution of \c X, published, runs again, in a copy of its map of abstract methods (qore#7702)
    QoreClass* createPublishedX(Scenario& s, QoreClass*& e) {
        QoreClass* early = s.create("Early");
        s.add(early);
        e = s.create("E");
        e->addBaseClass(early, false);
        QoreClass* x = s.create("X");
        x->addBaseClass(p, false);
        x->addBaseClass(e, false);
        x->initializeBuiltin();
        x->addMethod("x1", late_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
        x->runtimeResolveAbstractMethods();
        x->addMethod("late", late_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
        s.add(x);
        QoreClass* later = s.create("LaterBase");
        s.add(later);
        e->addBaseClass(later, false);
        return x;
    }
};

//! completes and registers the open class of AbstractRecipe::createPublishedX() when it goes out of scope
struct OpenParentCompleter {
    OpenParentCompleter(Scenario& s, QoreClass* e) : s(s), e(e) {
    }

    ~OpenParentCompleter() {
        e->initializeBuiltin();
        s.add(e);
    }

    OpenParentCompleter(const OpenParentCompleter&) = delete;
    OpenParentCompleter& operator=(const OpenParentCompleter&) = delete;

    Scenario& s;
    QoreClass* e;
};

//! copies \a x as the jni module adds a class to a Program (the copy shares the private data of the class) and
//! resolves the abstract methods of the copy with \a pgm as the current Program
void copy_and_resolve(const QoreClass* x, QoreProgram* pgm) {
    QoreProgramContextHelper pch(pgm);
    QoreClassHolder copy(new QoreClass(*x));
    static_cast<QoreClass*>(copy)->runtimeResolveAbstractMethods();
}

//! returns the Programs of a list of Program objects, referenced, or an empty vector with an exception raised
std::vector<QoreProgram*> get_programs(const QoreListNode* l, ExceptionSink* xsink) {
    std::vector<QoreProgram*> rv;
    ConstListIterator li(l);
    while (li.next()) {
        QoreValue v = li.getValue();
        if (v.getType() != NT_OBJECT) {
            xsink->raiseException("ANCESTRY-PROBE-ERROR", "expecting a list of Program objects");
            break;
        }
        QoreProgram* pgm = get_program(v.get<QoreObject>(), xsink);
        if (*xsink) {
            break;
        }
        rv.push_back(pgm);
    }
    if (*xsink) {
        for (QoreProgram* pgm : rv) {
            pgm->deref(xsink);
        }
        rv.clear();
    }
    return rv;
}

//! releases the Programs of get_programs()
class ProgramListHolder {
public:
    ProgramListHolder(std::vector<QoreProgram*>&& v, ExceptionSink* xsink) : v(std::move(v)), xsink(xsink) {
    }
    ~ProgramListHolder() {
        for (QoreProgram* pgm : v) {
            pgm->deref(xsink);
        }
    }
    ProgramListHolder(const ProgramListHolder&) = delete;
    ProgramListHolder& operator=(const ProgramListHolder&) = delete;

    std::vector<QoreProgram*> v;

private:
    ExceptionSink* xsink;
};

//! runs \a fn in one thread for each Program of \a pgms, all started together (each thread waits until all of them
//! are ready); returns the number of the threads whose \a fn threw an exception
int64 run_together(const std::vector<QoreProgram*>& pgms, const std::function<void(QoreProgram*)>& fn) {
    std::mutex m;
    std::condition_variable cond;
    size_t ready = 0;
    bool go = false;
    std::atomic<int64> failures{0};
    // the threads are released and joined also if starting one of them fails
    struct Joiner {
        std::vector<std::thread> v;
        std::mutex& m;
        std::condition_variable& cond;
        bool& go;
        Joiner(std::mutex& m, std::condition_variable& cond, bool& go) : m(m), cond(cond), go(go) {
        }
        ~Joiner() {
            {
                std::lock_guard<std::mutex> l(m);
                go = true;
                cond.notify_all();
            }
            for (std::thread& t : v) {
                t.join();
            }
        }
        Joiner(const Joiner&) = delete;
        Joiner& operator=(const Joiner&) = delete;
    } j(m, cond, go);
    j.v.reserve(pgms.size());
    for (QoreProgram* pgm : pgms) {
        j.v.emplace_back([&, pgm]() {
            try {
                QoreForeignThreadHelper foreign;
                {
                    std::unique_lock<std::mutex> l(m);
                    ++ready;
                    cond.notify_all();
                    cond.wait(l, [&]() { return go; });
                }
                fn(pgm);
            } catch (...) {
                ++failures;
            }
        });
    }
    {
        std::unique_lock<std::mutex> l(m);
        cond.wait(l, [&]() { return ready == pgms.size(); });
        go = true;
        cond.notify_all();
    }
    return failures.load();
}

//! the state of AncestryProbe::abstractResolveWait()
struct AbstractWaitState {
    std::mutex m;
    std::condition_variable cond;
    //! the private data of the class resolved (the hook is called with the class of the private data)
    const QoreClass* target = nullptr;
    abstract_resolve_counters_t counters = nullptr;
    std::thread::id first;
    std::thread::id second;
    //! true once the first thread waits in the hook (phase 1)
    bool first_paused = false;
    //! the phase in which the hook saw the second thread first, or 0
    int second_phase = 0;
    //! the number of threads in a resolution then
    int64 inside_at_second = -1;
    //! the number of times the hook saw the second thread in phase 1
    int second_phase1_calls = 0;
    //! the number of times the hook saw the first thread in phase 1
    int first_phase1_calls = 0;
    //! set to end all waits (an error)
    bool abort = false;

    void hook(const QoreClass* qc, int phase) {
        std::unique_lock<std::mutex> l(m);
        if (qc != target) {
            return;
        }
        std::thread::id id = std::this_thread::get_id();
        if (id == first) {
            if (phase != 1) {
                return;
            }
            if (++first_phase1_calls > 1) {
                return;
            }
            // the first thread waits in its resolution, between the clearing and the rebuilding of an inheritance
            // list, until the second thread either waits for the lock (phase 2) or resolves at the same time
            // (phase 1)
            first_paused = true;
            cond.notify_all();
            cond.wait(l, [this]() { return second_phase || abort; });
            return;
        }
        if (id == second) {
            if (phase == 1) {
                ++second_phase1_calls;
            }
            if (!second_phase) {
                second_phase = phase;
                int64 w, r;
                counters(&inside_at_second, &w, &r);
                cond.notify_all();
            }
        }
    }
};

AbstractWaitState* abstract_wait = nullptr;

void abstract_wait_hook(const QoreClass* qc, int phase) {
    if (AbstractWaitState* st = abstract_wait) {
        st->hook(qc, phase);
    }
}

//! AncestryProbe::abstractResolveWait(Program p1, Program p2): two threads copy \c X of the jni recipe of qore#7993
//! (not resolved) and resolve the copies with their own Programs; the first one is paused in its resolution, between
//! the clearing and the rebuilding of an inheritance list of \c X, by the test hook
//! \c qore_dbg_set_abstract_resolve_hook(), until the second one either waits for it (phase 2) or resolves at the
//! same time (phase 1); returns what the hook saw and the change of the counters of the resolutions, or nothing in a
//! release build
QoreValue f_abstract_resolve_wait(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    abstract_resolve_hook_setter_t setter = reinterpret_cast<abstract_resolve_hook_setter_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_set_abstract_resolve_hook"));
    abstract_resolve_counters_t counters = get_abstract_resolve_counters();
    if (!setter || !counters) {
        return QoreValue();
    }
    ReferenceHolder<QoreProgram> p1(get_program(HARD_QORE_VALUE_OBJECT(args, 0), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    ReferenceHolder<QoreProgram> p2(get_program(HARD_QORE_VALUE_OBJECT(args, 1), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    AbstractRecipe recipe(s);
    // registered without a resolution: each copy has to resolve it
    QoreClass* x = recipe.createX(s, false);
    s.add(x);

    AbstractWaitState st;
    st.target = x;
    st.counters = counters;
    AbstractResolveCounters before = read_abstract_resolve_counters(counters);
    bool failed = false;
    {
        struct Guard {
            Guard(abstract_resolve_hook_setter_t setter, AbstractWaitState& st) : setter(setter), st(st) {
                abstract_wait = &st;
                setter(abstract_wait_hook);
            }
            ~Guard() {
                {
                    std::lock_guard<std::mutex> l(st.m);
                    st.abort = true;
                    st.cond.notify_all();
                }
                for (std::thread* t : {&t1, &t2}) {
                    if (t->joinable()) {
                        t->join();
                    }
                }
                setter(nullptr);
                abstract_wait = nullptr;
            }
            Guard(const Guard&) = delete;
            Guard& operator=(const Guard&) = delete;
            abstract_resolve_hook_setter_t setter;
            AbstractWaitState& st;
            std::thread t1;
            std::thread t2;
        } g(setter, st);
        auto run = [&](QoreProgram* pgm) {
            try {
                QoreForeignThreadHelper foreign;
                copy_and_resolve(x, pgm);
            } catch (...) {
                std::lock_guard<std::mutex> l(st.m);
                failed = true;
                st.abort = true;
                st.cond.notify_all();
            }
        };
        {
            // the thread IDs are set before the threads can call the hook
            std::unique_lock<std::mutex> l(st.m);
            g.t1 = std::thread(run, *p1);
            st.first = g.t1.get_id();
            st.cond.wait(l, [&st]() { return st.first_paused || st.abort; });
            if (!st.abort) {
                g.t2 = std::thread(run, *p2);
                st.second = g.t2.get_id();
            }
        }
        g.t1.join();
        if (g.t2.joinable()) {
            g.t2.join();
        }
    }
    AbstractResolveCounters after = read_abstract_resolve_counters(counters);
    rv->setKeyValue("failed", failed, xsink);
    rv->setKeyValue("first_paused", st.first_paused, xsink);
    rv->setKeyValue("second_phase", static_cast<int64>(st.second_phase), xsink);
    rv->setKeyValue("inside_at_second", st.inside_at_second, xsink);
    rv->setKeyValue("second_phase1_calls", static_cast<int64>(st.second_phase1_calls), xsink);
    rv->setKeyValue("resolutions", after.resolutions - before.resolutions, xsink);
    rv->setKeyValue("inside_after", after.inside, xsink);
    rv->setKeyValue("x_abstract", x->isAbstract(), xsink);
    return rv.release();
}

//! AncestryProbe::abstractResolveOnce(list<Program> pgms, int calls): \c X of the jni recipe of qore#7993 is
//! resolved and registered; one thread for each Program then copies it and resolves the copy with its Program
//! \a calls times (all threads start together); then \c Y, resolved, gets an abstract variant of \c m() of its own
//! before it is registered, and is resolved twice; returns the change of the counters of the resolutions of each step
//! and the state of the classes, or nothing in a release build
QoreValue f_abstract_resolve_once(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    abstract_resolve_counters_t counters = get_abstract_resolve_counters();
    if (!counters) {
        return QoreValue();
    }
    HARD_QORE_VALUE_PARAM(pl, const QoreListNode, args, 0);
    int64 calls = HARD_QORE_VALUE_INT(args, 1);
    ProgramListHolder pgms(get_programs(pl, xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    AbstractRecipe recipe(s);
    AbstractResolveCounters c0 = read_abstract_resolve_counters(counters);
    QoreClass* x = recipe.createX(s, true);
    AbstractResolveCounters c1 = read_abstract_resolve_counters(counters);
    s.add(x);
    // the first resolution of X: its inheritance lists are built again with P::m()
    rv->setKeyValue("first_resolutions", c1.resolutions - c0.resolutions, xsink);
    rv->setKeyValue("first_writes", c1.writes - c0.writes, xsink);

    // the copies
    int64 failures = run_together(pgms.v, [&](QoreProgram* pgm) {
        for (int64 i = 0; i < calls; ++i) {
            copy_and_resolve(x, pgm);
        }
    });
    AbstractResolveCounters c2 = read_abstract_resolve_counters(counters);
    rv->setKeyValue("failures", failures, xsink);
    // the copies of a resolved class resolve nothing and write nothing
    rv->setKeyValue("copy_resolutions", c2.resolutions - c1.resolutions, xsink);
    rv->setKeyValue("copy_writes", c2.writes - c1.writes, xsink);
    rv->setKeyValue("x_abstract", x->isAbstract(), xsink);

    // a method added after the first resolution: Y gets an abstract variant of m() of its own, which P::m()
    // implements; the next call resolves Y again, and the one after it does nothing
    QoreClass* y = recipe.createX(s, true);
    y->addAbstractMethod("m", Public, QCF_NO_FLAGS, bigIntTypeInfo, 0);
    rv->setKeyValue("y_abstract_before", y->isAbstract(), xsink);
    AbstractResolveCounters c3 = read_abstract_resolve_counters(counters);
    y->runtimeResolveAbstractMethods();
    AbstractResolveCounters c4 = read_abstract_resolve_counters(counters);
    y->runtimeResolveAbstractMethods();
    AbstractResolveCounters c5 = read_abstract_resolve_counters(counters);
    s.add(y);
    rv->setKeyValue("late_resolutions", c4.resolutions - c3.resolutions, xsink);
    rv->setKeyValue("late_again_resolutions", c5.resolutions - c4.resolutions, xsink);
    rv->setKeyValue("late_again_writes", c5.writes - c4.writes, xsink);
    rv->setKeyValue("y_abstract", y->isAbstract(), xsink);
    rv->setKeyValue("inside_after", c5.inside, xsink);
    return rv.release();
}

//! AncestryProbe::abstractResolveConcurrent(list<Program> pgms): \c X of the jni recipe of qore#7993 is resolved,
//! gets the method \c late() and is registered, so that it has to be resolved again; one thread for each Program
//! then copies it and resolves the copy with its Program, all at once (with no test hook, also in a release build);
//! returns the number of failed threads, the state of \c X and, in a debug build, the change of the number of
//! resolutions
QoreValue f_abstract_resolve_concurrent(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    abstract_resolve_counters_t counters = get_abstract_resolve_counters();
    HARD_QORE_VALUE_PARAM(pl, const QoreListNode, args, 0);
    ProgramListHolder pgms(get_programs(pl, xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    AbstractRecipe recipe(s);
    QoreClass* x = recipe.createX(s, true);
    x->addMethod("late", late_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    s.add(x);
    AbstractResolveCounters c0;
    if (counters) {
        c0 = read_abstract_resolve_counters(counters);
    }
    int64 failures = run_together(pgms.v, [&](QoreProgram* pgm) {
        copy_and_resolve(x, pgm);
    });
    rv->setKeyValue("failures", failures, xsink);
    rv->setKeyValue("x_abstract", x->isAbstract(), xsink);
    rv->setKeyValue("x_has_late", x->findLocalMethod("late") != nullptr, xsink);
    if (counters) {
        AbstractResolveCounters c1 = read_abstract_resolve_counters(counters);
        // one resolution: the first copy's; the others find the class resolved under the lock
        rv->setKeyValue("resolutions", c1.resolutions - c0.resolutions, xsink);
        rv->setKeyValue("inside_after", c1.inside, xsink);
    }
    return rv.release();
}

typedef int64 (*class_system_writes_t)();

class_system_writes_t get_class_system_writes() {
    return reinterpret_cast<class_system_writes_t>(dlsym(RTLD_DEFAULT, "qore_dbg_class_system_writes"));
}

//! adds a copy of \a x (sharing its private data) to the namespace \c AbstractResolveSystem of \a pgm, with the
//! parse lock of the Program held; with \a resolve, the copy is resolved first, as the jni module adds a class to a
//! Program
void add_copy_to_program(const QoreClass* x, QoreProgram* pgm, bool resolve) {
    QoreProgramContextHelper pch(pgm);
    ProgramRuntimeExternalParseContextHelper ppch(pgm);
    if (!ppch) {
        throw std::runtime_error("the Program is deleted");
    }
    QoreClassHolder copy(new QoreClass(*x));
    if (resolve) {
        static_cast<QoreClass*>(copy)->runtimeResolveAbstractMethods();
    }
    QoreNamespace* ns = pgm->getRootNS()->findCreateNamespacePath("AbstractResolveSystem");
    // the namespace owns the copy once it is added
    ns->addSystemClass(copy.release());
}

//! calls m() of \a obj, an object of \c X of the jni recipe of qore#7993, \a n times; returns the number of calls that
//! did not return the value of the private data of \c C
int64 call_m(QoreObject* obj, int64 n) {
    int64 bad = 0;
    for (int64 i = 0; i < n; ++i) {
        ExceptionSink xsink;
        ValueHolder v(obj->evalMethod("m", nullptr, &xsink), &xsink);
        if (xsink || v->getType() != NT_INT || v->getAsBigInt() != LateValue) {
            ++bad;
        }
        xsink.clear();
    }
    return bad;
}

//! the state of AncestryProbe::abstractResolveAddSystemWait()
struct AddSystemWaitState {
    std::mutex m;
    std::condition_variable cond;
    const QoreClass* target = nullptr;
    std::thread::id first;
    bool first_paused = false;
    //! set by the second thread once it called m()
    bool second_done = false;
    //! set by the first thread once its copy is added (with or without a pause)
    bool first_done = false;
    bool abort = false;

    void hook(const QoreClass* qc, int phase) {
        std::unique_lock<std::mutex> l(m);
        if (qc != target || phase != 1 || std::this_thread::get_id() != first || first_paused) {
            return;
        }
        // the first thread waits in its resolution of the class, between the clearing and the rebuilding of an
        // inheritance list, until the second thread has added its copy of the class to its Program and called a
        // method of the class
        first_paused = true;
        cond.notify_all();
        cond.wait(l, [this]() { return second_done || abort; });
    }
};

AddSystemWaitState* add_system_wait = nullptr;

void add_system_wait_hook(const QoreClass* qc, int phase) {
    if (AddSystemWaitState* st = add_system_wait) {
        st->hook(qc, phase);
    }
}

//! AncestryProbe::abstractResolveAddSystemWait(Program p1, Program p2): \c X of the jni recipe of qore#7993 is
//! registered while a parent class of it is still getting base classes, which it gets after \c X is published
//! (AbstractRecipe::createPublishedX()); a first thread adds a copy of it to \a p1 and is paused in the resolution of
//! the copy, made in a copy of the map of abstract methods of \c X (test hook
//! \c qore_dbg_set_abstract_resolve_hook(), qore#7702); meanwhile a second thread calls m() of an object of \c X,
//! then adds a copy to \a p2 (without resolving it, as a module that does not resolve abstract methods adds a class),
//! which waits for the lock that the resolution holds; returns whether the second thread called m() while the first
//! one was
//! paused, the number of the writes of QoreClass::setSystem() and of the bad results of m(), or nothing in a release
//! build
QoreValue f_abstract_resolve_add_system_wait(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    abstract_resolve_hook_setter_t setter = reinterpret_cast<abstract_resolve_hook_setter_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_set_abstract_resolve_hook"));
    class_system_writes_t system_writes = get_class_system_writes();
    if (!setter || !system_writes) {
        return QoreValue();
    }
    ReferenceHolder<QoreProgram> p1(get_program(HARD_QORE_VALUE_OBJECT(args, 0), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    ReferenceHolder<QoreProgram> p2(get_program(HARD_QORE_VALUE_OBJECT(args, 1), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    AbstractRecipe recipe(s);
    QoreClass* e = nullptr;
    QoreClass* x = recipe.createPublishedX(s, e);
    // E is completed when the function returns, which completes X
    OpenParentCompleter completer(s, e);
    ReferenceHolder<QoreObject> obj(x->execConstructor(nullptr, xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }

    AddSystemWaitState st;
    st.target = x;
    int64 writes_before = system_writes();
    bool failed = false;
    int64 bad_m = -1;
    bool done_while_paused = false;
    {
        struct Guard {
            Guard(abstract_resolve_hook_setter_t setter, AddSystemWaitState& st) : setter(setter), st(st) {
                add_system_wait = &st;
                setter(add_system_wait_hook);
            }
            ~Guard() {
                {
                    std::lock_guard<std::mutex> l(st.m);
                    st.abort = true;
                    st.cond.notify_all();
                }
                for (std::thread* t : {&t1, &t2}) {
                    if (t->joinable()) {
                        t->join();
                    }
                }
                setter(nullptr);
                add_system_wait = nullptr;
            }
            Guard(const Guard&) = delete;
            Guard& operator=(const Guard&) = delete;
            abstract_resolve_hook_setter_t setter;
            AddSystemWaitState& st;
            std::thread t1;
            std::thread t2;
        } g(setter, st);
        auto fail = [&]() {
            std::lock_guard<std::mutex> l(st.m);
            failed = true;
            st.abort = true;
            st.cond.notify_all();
        };
        {
            std::unique_lock<std::mutex> l(st.m);
            g.t1 = std::thread([&]() {
                try {
                    QoreForeignThreadHelper foreign;
                    add_copy_to_program(x, *p1, true);
                    std::lock_guard<std::mutex> l(st.m);
                    st.first_done = true;
                    st.cond.notify_all();
                } catch (...) {
                    fail();
                }
            });
            st.first = g.t1.get_id();
            // the first thread pauses in its resolution, or ends without one (an error that the result shows)
            st.cond.wait(l, [&st]() { return st.first_paused || st.first_done || st.abort; });
        }
        if (!st.abort && st.first_paused) {
            g.t2 = std::thread([&]() {
                try {
                    QoreForeignThreadHelper foreign;
                    // the calls of the methods of the class take no lock: they are made while the first thread
                    // resolves its copy of the class, published (qore#7702)
                    int64 bad = call_m(*obj, 10);
                    {
                        std::lock_guard<std::mutex> l(st.m);
                        bad_m = bad;
                        // the first thread is still paused: the second one did not wait for it
                        done_while_paused = st.first_paused && !st.abort;
                        st.second_done = true;
                        st.cond.notify_all();
                    }
                    // not resolved; the copy of a class whose data are not final takes the lock of the registry of
                    // the data, as a leaf: it waits for the resolution of the first thread (qore#7702)
                    add_copy_to_program(x, *p2, false);
                } catch (...) {
                    fail();
                }
            });
            g.t2.join();
        }
        g.t1.join();
    }
    rv->setKeyValue("failed", failed, xsink);
    rv->setKeyValue("first_paused", st.first_paused, xsink);
    rv->setKeyValue("done_while_paused", done_while_paused, xsink);
    // the copies of a system class are added without a write of its flags
    rv->setKeyValue("system_writes", system_writes() - writes_before, xsink);
    rv->setKeyValue("bad_m", bad_m, xsink);
    rv->setKeyValue("x_abstract", x->isAbstract(), xsink);
    return rv.release();
}

//! AncestryProbe::abstractResolveAddSystemConcurrent(list<Program> pgms, int calls): \c X of the jni recipe of
//! qore#7993 is registered with a method added after its first resolution; one thread for each Program then adds a
//! copy of it to its Program (resolving the copy, with the parse lock of the Program held) and calls m() of an object
//! of \c X \a calls times, all at once, with no test hook (also in a release build); returns the number of failed
//! threads and of bad results of m(), and, in a debug build, the number of the writes of QoreClass::setSystem() and
//! of the resolutions
QoreValue f_abstract_resolve_add_system_concurrent(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    class_system_writes_t system_writes = get_class_system_writes();
    abstract_resolve_counters_t counters = get_abstract_resolve_counters();
    HARD_QORE_VALUE_PARAM(pl, const QoreListNode, args, 0);
    int64 calls = HARD_QORE_VALUE_INT(args, 1);
    ProgramListHolder pgms(get_programs(pl, xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    AbstractRecipe recipe(s);
    QoreClass* e = nullptr;
    QoreClass* x = recipe.createPublishedX(s, e);
    OpenParentCompleter completer(s, e);
    ReferenceHolder<QoreObject> obj(x->execConstructor(nullptr, xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    int64 writes_before = system_writes ? system_writes() : 0;
    AbstractResolveCounters c0;
    if (counters) {
        c0 = read_abstract_resolve_counters(counters);
    }
    std::atomic<int64> bad_m{0};
    int64 failures = run_together(pgms.v, [&](QoreProgram* pgm) {
        add_copy_to_program(x, pgm, true);
        bad_m += call_m(*obj, calls);
    });
    rv->setKeyValue("failures", failures, xsink);
    rv->setKeyValue("bad_m", bad_m.load(), xsink);
    rv->setKeyValue("x_abstract", x->isAbstract(), xsink);
    if (system_writes) {
        rv->setKeyValue("system_writes", system_writes() - writes_before, xsink);
    }
    if (counters) {
        AbstractResolveCounters c1 = read_abstract_resolve_counters(counters);
        rv->setKeyValue("resolutions", c1.resolutions - c0.resolutions, xsink);
    }
    return rv.release();
}

//! AncestryProbe::abstractResolveParentLater(Program pgm): builtin \c I declares the abstract method \c m(); \c P
//! inherits \c I and gets its methods later, as the jni module populates a class that a subclass created recursively
//! inherits: \c X inherits \c P and is resolved and registered while \c P has no \c m(); then \c P gets \c m(), is
//! resolved and registered, and a copy of \c X is resolved with \a pgm, as the jni module adds \c X to a Program; the
//! resolution of the copy resolves \c X again with the \c m() of its parent class (qore#7993); returns the state of
//! \c X before and after, and the value that \c m() returns for an object of \c X
QoreValue f_abstract_resolve_parent_later(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    abstract_resolve_counters_t counters = get_abstract_resolve_counters();
    ReferenceHolder<QoreProgram> pgm(get_program(HARD_QORE_VALUE_OBJECT(args, 0), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* i = s.create("I");
    i->initializeBuiltin();
    i->addAbstractMethod("m", Public, QCF_NO_FLAGS, bigIntTypeInfo, 0);
    s.add(i);
    QoreClass* p = s.create("P");
    p->addBaseClass(i, false);
    p->initializeBuiltin();
    p->addConstructor(nullptr, late_constructor);
    p->setDestructor(recipe_destructor);
    QoreClass* x = s.create("X");
    x->addBaseClass(p, false);
    x->initializeBuiltin();
    x->runtimeResolveAbstractMethods();
    s.add(x);
    rv->setKeyValue("x_abstract_before", x->isAbstract(), xsink);
    // P gets m() once X is published
    p->addMethod("m", late_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    p->runtimeResolveAbstractMethods();
    s.add(p);
    rv->setKeyValue("p_abstract", p->isAbstract(), xsink);
    AbstractResolveCounters c0;
    if (counters) {
        c0 = read_abstract_resolve_counters(counters);
    }
    copy_and_resolve(x, *pgm);
    // a second copy finds X resolved
    copy_and_resolve(x, *pgm);
    if (counters) {
        AbstractResolveCounters c1 = read_abstract_resolve_counters(counters);
        rv->setKeyValue("copy_resolutions", c1.resolutions - c0.resolutions, xsink);
    }
    rv->setKeyValue("x_abstract", x->isAbstract(), xsink);
    // an abstract class has no objects
    if (x->isAbstract()) {
        return rv.release();
    }
    ReferenceHolder<QoreObject> obj(x->execConstructor(nullptr, xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    ValueHolder v(obj->evalMethod("m", nullptr, xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    rv->setKeyValue("x_m", v.release(), xsink);
    return rv.release();
}

//! the value of the methods \c m(int) of the subclasses of AncestryProbe::abstractResolveChain(), which differs from
//! the value of the private data of \c H (LateValue)
constexpr int64 OwnValue = -1;

QoreValue own_value(QoreObject*, AbstractPrivateData*, const QoreListNode*, RuntimeConfig&, ExceptionSink*) {
    return OwnValue;
}

//! calls \a method of an object of \a qc with the arguments \a args; returns the value or the error of the call as a
//! string
QoreValue call_on_new_object(const QoreClass* qc, const char* method, const QoreListNode* args) {
    ExceptionSink xsink;
    ReferenceHolder<QoreObject> obj(qc->execConstructor(nullptr, &xsink), &xsink);
    ValueHolder v(&xsink);
    if (!xsink) {
        v = obj->evalMethod(method, args, &xsink);
    }
    if (xsink) {
        QoreValue err = xsink.getExceptionErr();
        QoreValue desc = xsink.getExceptionDesc();
        QoreStringNode* rv = new QoreStringNode(err.getType() == NT_STRING ? err.get<const QoreStringNode>()->c_str()
            : "exception");
        if (desc.getType() == NT_STRING) {
            rv->concat(": ");
            rv->concat(desc.get<const QoreStringNode>()->c_str());
        }
        xsink.clear();
        return rv;
    }
    return v.release();
}

//! AncestryProbe::abstractResolveChain(Program pgm, string shape, bool publish_first): builtin \c G inherits \c I (with the abstract
//! method \c m(int)) and \c H, which gets its methods later; subclasses of \c G implement \c m(int) and are resolved
//! and registered: \c shape \c "three": \c X inherits \c G, \c Y inherits \c X; \c "four": also \c Z inherits
//! \c Y; \c "diamond": \c X1 and \c X2 inherit \c G, \c D inherits \c X1 and \c X2.  Then \c H gets \c m(int)
//! and \c m(string), and \c G is resolved (it creates \c G::m()); copies of the subclasses are resolved once each,
//! the lowest class first (\c Y, \c X; \c Z, \c Y, \c X; \c D, \c X1, \c X2), then once each again.  The lowest
//! class must be resolved again by its first copy, whatever the order, with the methods of \c H and \c G in the
//! inheritance list of its \c m() (qore#7993).  Returns the value of \c m("x") for an object of the lowest class,
//! which only that list reaches (\c H::m(string)), and the value of \c m(1) (its own \c m(int)).  With
//! \a publish_first, the subclasses are registered when they are created, so that the copies resolve published
//! classes, whose inheritance lists are not built again (qore#7702); otherwise they are registered after the first
//! copies
QoreValue f_abstract_resolve_chain(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    abstract_resolve_counters_t counters = get_abstract_resolve_counters();
    ReferenceHolder<QoreProgram> pgm(get_program(HARD_QORE_VALUE_OBJECT(args, 0), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    HARD_QORE_VALUE_PARAM(shape_str, const QoreStringNode, args, 1);
    std::string shape = shape_str->c_str();
    bool publish_first = HARD_QORE_VALUE_BOOL(args, 2);
    if (shape != "three" && shape != "four" && shape != "diamond") {
        xsink->raiseException("ANCESTRY-PROBE-ERROR", "unknown shape '%s'", shape.c_str());
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* i = s.create("I");
    i->initializeBuiltin();
    i->addAbstractMethod("m", Public, QCF_NO_FLAGS, bigIntTypeInfo, 1, bigIntTypeInfo, QORE_PARAM_NO_ARG, "i");
    s.add(i);
    QoreClass* h = s.create("H");
    h->initializeBuiltin();
    h->addConstructor(nullptr, late_constructor);
    h->setDestructor(recipe_destructor);
    QoreClass* g = s.create("G");
    g->addBaseClass(i, false);
    g->addBaseClass(h, false);
    g->initializeBuiltin();
    g->runtimeResolveAbstractMethods();
    // the subclasses in the order of their creation, registered after the first copies unless \a publish_first
    std::vector<QoreClass*> created;
    // a subclass with its own m(int), which returns OwnValue: m("x") can only match H::m(string), through the
    // inheritance list of m()
    auto make = [&](const char* prefix, std::initializer_list<QoreClass*> parents) {
        QoreClass* c = s.create(prefix);
        for (QoreClass* p : parents) {
            c->addBaseClass(p, false);
        }
        c->initializeBuiltin();
        c->addConstructor(nullptr, late_constructor);
        c->setDestructor(recipe_destructor);
        c->addMethod("m", own_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 1, bigIntTypeInfo,
            QORE_PARAM_NO_ARG, "i");
        c->runtimeResolveAbstractMethods();
        if (publish_first) {
            s.add(c);
        } else {
            created.push_back(c);
        }
        return c;
    };
    // the subclasses, in the order of their copies: the lowest class first
    std::vector<QoreClass*> order;
    if (shape == "diamond") {
        QoreClass* x1 = make("X", {g});
        QoreClass* x2 = make("X", {g});
        QoreClass* d = make("D", {x1, x2});
        order = {d, x1, x2};
    } else {
        QoreClass* x = make("X", {g});
        QoreClass* y = make("Y", {x});
        if (shape == "four") {
            QoreClass* z = make("Z", {y});
            order = {z, y, x};
        } else {
            order = {y, x};
        }
    }
    // H gets its methods, and G is resolved with them: it creates G::m()
    h->addMethod("m", late_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 1, bigIntTypeInfo,
        QORE_PARAM_NO_ARG, "i");
    h->addMethod("m", late_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 1, stringTypeInfo,
        QORE_PARAM_NO_ARG, "s");
    s.add(h);
    g->runtimeResolveAbstractMethods();
    s.add(g);
    rv->setKeyValue("g_abstract", g->isAbstract(), xsink);
    AbstractResolveCounters c0;
    if (counters) {
        c0 = read_abstract_resolve_counters(counters);
    }
    // one copy of each, the lowest class first
    for (QoreClass* c : order) {
        copy_and_resolve(c, *pgm);
    }
    AbstractResolveCounters c_copies;
    if (counters) {
        c_copies = read_abstract_resolve_counters(counters);
    }
    // the subclasses that are not published yet are registered now, the parent classes first
    for (QoreClass* c : created) {
        s.add(c);
    }
    AbstractResolveCounters c_registered;
    if (counters) {
        c_registered = read_abstract_resolve_counters(counters);
    }
    QoreClass* low = order.front();
    ReferenceHolder<QoreListNode> sargs(new QoreListNode(autoTypeInfo), xsink);
    sargs->push(new QoreStringNode("x"), xsink);
    rv->setKeyValue("low_m_string", call_on_new_object(low, "m", *sargs), xsink);
    ReferenceHolder<QoreListNode> iargs(new QoreListNode(autoTypeInfo), xsink);
    iargs->push(static_cast<int64>(1), xsink);
    rv->setKeyValue("low_m_int", call_on_new_object(low, "m", *iargs), xsink);
    // all resolved: the copies resolve nothing
    for (QoreClass* c : order) {
        copy_and_resolve(c, *pgm);
    }
    if (counters) {
        AbstractResolveCounters c1 = read_abstract_resolve_counters(counters);
        // the resolutions of the first copies, of the registration of the subclasses not published yet, and of the
        // second copies
        rv->setKeyValue("copy_resolutions", c_copies.resolutions - c0.resolutions, xsink);
        rv->setKeyValue("register_resolutions", c_registered.resolutions - c_copies.resolutions, xsink);
        rv->setKeyValue("again_resolutions", c1.resolutions - c_registered.resolutions, xsink);
    }
    rv->setKeyValue("low_abstract", low->isAbstract(), xsink);
    return rv.release();
}

//! AncestryProbe::abstractResolveBaseLater(Program pgm): \c P inherits \c A, which still gets base classes, and
//! \c I (with the abstract method \c m()); \c X inherits \c P and is resolved and registered (abstract); then \c A
//! gets the base class \c H, which implements \c m(), and is registered; the resolution of a copy of \c X resolves
//! \c X again (qore#7993); returns the state of \c X and the value of \c m() for an object of \c X
QoreValue f_abstract_resolve_base_later(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    abstract_resolve_counters_t counters = get_abstract_resolve_counters();
    ReferenceHolder<QoreProgram> pgm(get_program(HARD_QORE_VALUE_OBJECT(args, 0), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* i = s.create("I");
    i->initializeBuiltin();
    i->addAbstractMethod("m", Public, QCF_NO_FLAGS, bigIntTypeInfo, 0);
    s.add(i);
    QoreClass* h = s.create("H");
    h->initializeBuiltin();
    h->addConstructor(nullptr, late_constructor);
    h->setDestructor(recipe_destructor);
    h->addMethod("m", late_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    s.add(h);
    // A gets its base class later
    QoreClass* a = s.create("A");
    QoreClass* p = s.create("P");
    p->addBaseClass(a, false);
    p->addBaseClass(i, false);
    p->initializeBuiltin();
    s.add(p);
    QoreClass* x = s.create("X");
    x->addBaseClass(p, false);
    x->initializeBuiltin();
    x->runtimeResolveAbstractMethods();
    s.add(x);
    rv->setKeyValue("x_abstract_before", x->isAbstract(), xsink);
    a->addBaseClass(h, false);
    a->initializeBuiltin();
    s.add(a);
    AbstractResolveCounters c0;
    if (counters) {
        c0 = read_abstract_resolve_counters(counters);
    }
    copy_and_resolve(x, *pgm);
    copy_and_resolve(x, *pgm);
    if (counters) {
        AbstractResolveCounters c1 = read_abstract_resolve_counters(counters);
        rv->setKeyValue("copy_resolutions", c1.resolutions - c0.resolutions, xsink);
    }
    rv->setKeyValue("x_abstract", x->isAbstract(), xsink);
    if (!x->isAbstract()) {
        rv->setKeyValue("x_m", call_on_new_object(x, "m", nullptr), xsink);
    }
    return rv.release();
}

//! AncestryProbe::abstractResolveRelaxed(Program pgm): \c X inherits \c I (with the abstract method \c m() returning
//! \c int) and \c C, whose \c m() returns \c any, which only the relaxed matching of abstract variants accepts; \c X is
//! resolved (abstract), then QoreClass::setRelaxedAbstractMatch() is called for it, and the resolution of a copy of
//! \c X resolves \c X again (qore#7993); returns the state of \c X and the value of \c m() for an object of \c X
QoreValue f_abstract_resolve_relaxed(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    abstract_resolve_counters_t counters = get_abstract_resolve_counters();
    ReferenceHolder<QoreProgram> pgm(get_program(HARD_QORE_VALUE_OBJECT(args, 0), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* i = s.create("I");
    i->initializeBuiltin();
    i->addAbstractMethod("m", Public, QCF_NO_FLAGS, bigIntTypeInfo, 0);
    s.add(i);
    QoreClass* c = s.create("C");
    c->initializeBuiltin();
    c->addConstructor(nullptr, late_constructor);
    c->setDestructor(recipe_destructor);
    c->addMethod("m", late_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, anyTypeInfo);
    s.add(c);
    QoreClass* x = s.create("X");
    x->addBaseClass(c, false);
    x->addBaseClass(i, false);
    x->initializeBuiltin();
    x->runtimeResolveAbstractMethods();
    rv->setKeyValue("x_abstract_before", x->isAbstract(), xsink);
    x->setRelaxedAbstractMatch();
    s.add(x);
    AbstractResolveCounters c0;
    if (counters) {
        c0 = read_abstract_resolve_counters(counters);
    }
    copy_and_resolve(x, *pgm);
    copy_and_resolve(x, *pgm);
    if (counters) {
        AbstractResolveCounters c1 = read_abstract_resolve_counters(counters);
        rv->setKeyValue("copy_resolutions", c1.resolutions - c0.resolutions, xsink);
    }
    rv->setKeyValue("x_abstract", x->isAbstract(), xsink);
    if (!x->isAbstract()) {
        rv->setKeyValue("x_m", call_on_new_object(x, "m", nullptr), xsink);
    }
    return rv.release();
}

typedef int (*abstract_resolve_fault_t)(int);

//! returns whether the class \a qc has a normal method named \a name of its own, also one that has no variant yet
//! (QoreClass::findLocalMethod() finds only a method with variants)
static bool has_local_method(const QoreClass& qc, const char* name) {
    QoreMethodIterator i(qc);
    while (i.next()) {
        if (!strcmp(i.getMethod()->getName(), name)) {
            return true;
        }
    }
    return false;
}

//! AncestryProbe::abstractResolveFault(int step, bool own, bool retry): \c P inherits \c C (with \c m()) and \c I (with
//! the abstract method \c m()); with \a own, \c P has an \c m(string) of its own, in which its resolution replaces the
//! abstract variant, otherwise its resolution creates \c P::m();
//! the resolution of \c P fails (std::bad_alloc) at its fault point \a step (libqore debug function
//! \c qore_dbg_set_abstract_resolve_fault()); with \a retry, \c P is then resolved again and registered, otherwise it
//! is destroyed (qore#7993); returns whether the fault point was reached, whether the resolution failed, whether
//! \c P had a method \c m() of its own (with or without variants) and was abstract after the failure, and, with
//! \a retry, the state of \c P (also whether it has a method \c m() of its own) and the value of \c m() for an object
//! of \c P; nothing in a release build
QoreValue f_abstract_resolve_fault(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    abstract_resolve_fault_t set_fault = reinterpret_cast<abstract_resolve_fault_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_set_abstract_resolve_fault"));
    if (!set_fault) {
        return QoreValue();
    }
    int step = static_cast<int>(HARD_QORE_VALUE_INT(args, 0));
    bool own = HARD_QORE_VALUE_BOOL(args, 1);
    bool retry = HARD_QORE_VALUE_BOOL(args, 2);
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* i = s.create("I");
    i->initializeBuiltin();
    i->addAbstractMethod("m", Public, QCF_NO_FLAGS, bigIntTypeInfo, 0);
    s.add(i);
    QoreClass* c = s.create("C");
    c->initializeBuiltin();
    c->addConstructor(nullptr, late_constructor);
    c->setDestructor(recipe_destructor);
    c->addMethod("m", late_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    s.add(c);
    QoreClassHolder p(s.create("P"));
    QoreClass* pc = p;
    pc->addBaseClass(c, false);
    pc->addBaseClass(i, false);
    pc->initializeBuiltin();
    if (own) {
        // a method of its own that does not implement the abstract variant: the resolution replaces it in that
        // method with the variant of C
        pc->addMethod("m", own_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 1, stringTypeInfo,
            QORE_PARAM_NO_ARG, "s");
    }
    bool faulted = false;
    set_fault(step);
    try {
        pc->runtimeResolveAbstractMethods();
    } catch (std::bad_alloc&) {
        faulted = true;
    }
    int reached = set_fault(0);
    rv->setKeyValue("reached", reached >= step, xsink);
    rv->setKeyValue("faulted", faulted, xsink);
    // the state that the failure left: whether P has a method m() of its own, also one with no variant yet, and one
    // with variants (findLocalMethod()), and whether it is still abstract
    rv->setKeyValue("p_local_m_after_fault", has_local_method(*pc, "m"), xsink);
    rv->setKeyValue("p_committed_m_after_fault", static_cast<bool>(pc->findLocalMethod("m")), xsink);
    rv->setKeyValue("p_abstract_after_fault", pc->isAbstract(), xsink);
    if (!retry) {
        // destroyed with the state that the failure left
        return rv.release();
    }
    pc->runtimeResolveAbstractMethods();
    s.add(p.release());
    rv->setKeyValue("p_abstract", pc->isAbstract(), xsink);
    rv->setKeyValue("p_local_m", has_local_method(*pc, "m"), xsink);
    rv->setKeyValue("p_committed_m", static_cast<bool>(pc->findLocalMethod("m")), xsink);
    if (!pc->isAbstract()) {
        rv->setKeyValue("p_m", call_on_new_object(pc, "m", nullptr), xsink);
    }
    return rv.release();
}

//! releases a Program created by the probe with QoreProgram::waitForTerminationAndDeref(), which destroys its
//! namespaces
class OwnedProgram {
public:
    OwnedProgram(ExceptionSink* xsink) : pgm(new QoreProgram), xsink(xsink) {
    }

    ~OwnedProgram() {
        release();
    }

    OwnedProgram(const OwnedProgram&) = delete;
    OwnedProgram& operator=(const OwnedProgram&) = delete;

    //! destroys the Program, if it has not been destroyed already
    void release() {
        if (pgm) {
            QoreProgram* p = pgm;
            pgm = nullptr;
            p->waitForTerminationAndDeref(xsink);
        }
    }

    QoreProgram* get() const {
        return pgm;
    }

private:
    QoreProgram* pgm;
    ExceptionSink* xsink;
};

//! the private data of an object of \c NsRaceClass
class NsRaceData : public AbstractPrivateData {
};

//! the constructor of \c NsRaceClass: sets the private data that its method takes
void ns_race_constructor(const QoreMethod& method, const void*, QoreObject* self, const QoreListNode*, RuntimeConfig&,
        ExceptionSink*) {
    self->setPrivate(method.getClass()->getID(), new NsRaceData);
}

//! the destructor of \c NsRaceClass
void ns_race_destructor(QoreObject*, AbstractPrivateData* data, RuntimeConfig&, ExceptionSink* xsink) {
    data->deref(xsink);
}

//! the method \c NsRaceClass::m(): returns 1
QoreValue ns_race_m(QoreObject*, AbstractPrivateData*, const QoreListNode*, RuntimeConfig&, ExceptionSink*) {
    return QoreValue(static_cast<int64>(1));
}

//! the static method \c NsRaceClass::sm(): returns 2
QoreValue ns_race_sm(const QoreListNode*, RuntimeConfig&, ExceptionSink*) {
    return QoreValue(static_cast<int64>(2));
}

//! creates the class \c NsRace::NsRaceClass in a namespace of \a pgm, at run time: the namespace of the Program
//! declares it, and it is destroyed with the Program (qore#8155); returns the class, owned by the namespace
QoreClass* create_ns_race_class(QoreProgram* pgm) {
    QoreNamespace* ns = pgm->getRootNS()->findCreateNamespacePathAll("NsRace");
    QoreClass* qc = new QoreBuiltinClass("NsRaceClass", "NsRace::NsRaceClass");
    qc->addConstructor(nullptr, ns_race_constructor);
    qc->setDestructor(ns_race_destructor);
    qc->addMethod("m", ns_race_m, Public, QCF_CONSTANT, QDOM_DEFAULT, bigIntTypeInfo);
    qc->addStaticMethod("sm", ns_race_sm, Public, QCF_CONSTANT, QDOM_DEFAULT, bigIntTypeInfo);
    ns->addSystemClass(qc);
    return qc;
}

//! the state of classNamespaceRace()
struct NsRaceState {
    std::mutex m;
    std::condition_variable cv;
    //! the copy of the class whose reader waits in the hook
    const QoreClass* target = nullptr;
    //! the point of the hook (see qore_dbg_set_class_ns_hook()) at which the reader waits
    int point = 0;
    //! 0: waiting, 1: the reader waits in the hook, 2: the namespace is destroyed, -1: aborted
    int state = 0;

    void set(int s) {
        std::lock_guard<std::mutex> al(m);
        if (state != -1) {
            state = s;
        }
        cv.notify_all();
    }

    bool wait(int s) {
        std::unique_lock<std::mutex> al(m);
        cv.wait(al, [&] { return state == s || state == -1; });
        return state != -1;
    }
};

std::atomic<NsRaceState*> ns_race{nullptr};

void ns_race_hook(const QoreClass* cls, int point) {
    NsRaceState* r = ns_race.load(std::memory_order_acquire);
    if (!r || cls != r->target || point != r->point) {
        return;
    }
    // the reader has read the namespace of the class; it uses it only once the namespace has been destroyed
    r->set(1);
    r->wait(2);
}

typedef void (*class_ns_hook_setter_t)(void (*)(const QoreClass*, int));

//! AncestryProbe::classNamespaceRace(int point): a Program declares a class in one of its namespaces, which another
//! Program has a copy of (sharing the private data of the class); a thread reads the namespace of the copy and waits
//! in the test hook of the readers (\c qore_dbg_set_class_ns_hook()) at the point \a point (1: getProgram(),
//! 2: getNamespace(), 3: getNamespacePath()) while the declaring Program is destroyed with its namespaces; the reader
//! must not use the namespace destroyed (qore#8155); nothing in a release build
QoreValue f_class_namespace_race(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    class_ns_hook_setter_t setter = reinterpret_cast<class_ns_hook_setter_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_set_class_ns_hook"));
    if (!setter) {
        return QoreValue();
    }
    int point = static_cast<int>(HARD_QORE_VALUE_INT(args, 0));
    if (point < 1 || point > 3) {
        xsink->raiseException("ANCESTRY-PROBE-ERROR", "point %d is not 1, 2 or 3", point);
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    // the Program with the copy outlives the declaring Program
    OwnedProgram other(xsink);
    OwnedProgram declaring(xsink);
    QoreClass* qc = create_ns_race_class(declaring.get());
    QoreClass* copy = qc->copy();
    other.get()->getRootNS()->addSystemClass(copy);

    rv->setKeyValue("program_before", copy->getProgram() == declaring.get(), xsink);
    rv->setKeyValue("namespace_before", copy->getNamespace() != nullptr, xsink);
    rv->setKeyValue("path_before", new QoreStringNode(copy->getNamespacePath()), xsink);

    NsRaceState r;
    r.target = copy;
    r.point = point;
    bool paused = false;
    QoreProgram* pgm_read = nullptr;
    const QoreNamespace* ns_read = nullptr;
    std::string path_read;
    {
        // the reader is released and joined, and the hook removed, also if the test fails
        struct Guard {
            Guard(class_ns_hook_setter_t setter, NsRaceState& r) : setter(setter), r(r) {
                ns_race.store(&r, std::memory_order_release);
                setter(ns_race_hook);
            }
            ~Guard() {
                r.set(-1);
                if (reader.joinable()) {
                    reader.join();
                }
                setter(nullptr);
                ns_race.store(nullptr, std::memory_order_release);
            }
            Guard(const Guard&) = delete;
            Guard& operator=(const Guard&) = delete;

            class_ns_hook_setter_t setter;
            NsRaceState& r;
            std::thread reader;
        } g(setter, r);

        g.reader = std::thread([&]() {
            QoreForeignThreadHelper foreign;
            switch (point) {
                case 1:
                    pgm_read = copy->getProgram();
                    break;
                case 2:
                    ns_read = copy->getNamespace();
                    break;
                default:
                    path_read = copy->getNamespacePath();
                    break;
            }
        });
        paused = r.wait(1);
        if (paused) {
            // the declaring Program destroys its namespaces, including the one that declared the class
            declaring.release();
            r.set(2);
        }
    }
    rv->setKeyValue("paused", paused, xsink);
    switch (point) {
        case 1:
            rv->setKeyValue("result_null", pgm_read == nullptr, xsink);
            break;
        case 2:
            rv->setKeyValue("result_null", ns_read == nullptr, xsink);
            break;
        default:
            // the path is kept when the namespace is destroyed (qore#8784)
            rv->setKeyValue("path_read", new QoreStringNode(path_read), xsink);
            break;
    }
    rv->setKeyValue("program_after_null", copy->getProgram() == nullptr, xsink);
    rv->setKeyValue("namespace_after_null", copy->getNamespace() == nullptr, xsink);
    rv->setKeyValue("path_after", new QoreStringNode(copy->getNamespacePath()), xsink);
    return rv.release();
}

//! the state of classNamespaceEntered()
struct NsEnteredState {
    std::mutex m;
    std::condition_variable cv;
    //! the class that declared the class whose namespace the reader reads
    const QoreClass* target = nullptr;
    //! the Program whose teardown is watched
    const QoreProgram* pgm = nullptr;
    //! 1 once a root namespace of a Program has waited for the readers (hook point 6)
    unsigned waited = 0;
    //! true once the deleting thread has destroyed the Program
    bool deleted = false;
    //! 0: waiting, 1: the reader waits in the hook, 2: the reader can go on, -1: aborted
    int state = 0;
    //! the order of the events: the reader's use of the namespace, and the end of the teardown
    int seq = 0;
    int reader_seq = 0;
    int deleted_seq = 0;
    //! the order of the root namespace's acquisition of the write lock (hook point 8)
    int barrier_seq = 0;

    void set(int s) {
        std::lock_guard<std::mutex> al(m);
        if (state != -1) {
            state = s;
        }
        cv.notify_all();
    }

    bool wait(int s) {
        std::unique_lock<std::mutex> al(m);
        cv.wait(al, [&] { return state == s || state == -1; });
        return state != -1;
    }
};

std::atomic<NsEnteredState*> ns_entered{nullptr};

void ns_entered_hook(const QoreClass* cls, int point) {
    NsEnteredState* r = ns_entered.load(std::memory_order_acquire);
    if (!r) {
        return;
    }
    if (cls != r->target || point != 4) {
        return;
    }
    // the reader holds the read lock of the root namespace of the declaring Program; it uses the namespace once the
    // root namespace waits for it, or has been destroyed
    r->set(1);
    r->wait(2);
    std::lock_guard<std::mutex> al(r->m);
    r->reader_seq = ++r->seq;
}

void ns_root_hook(const QoreProgram* pgm, int point) {
    NsEnteredState* r = ns_entered.load(std::memory_order_acquire);
    if (!r || pgm != r->pgm) {
        return;
    }
    std::lock_guard<std::mutex> al(r->m);
    if (point == 6) {
        // the root namespace of the declaring Program waits for the readers of the namespaces of its classes
        r->waited = 1;
    } else if (point == 8) {
        // it has the write lock: no reader holds the read lock any more
        r->barrier_seq = ++r->seq;
    }
    r->cv.notify_all();
}

typedef void (*root_ns_hook_setter_t)(void (*)(const QoreProgram*, int));

//! AncestryProbe::classNamespaceEntered(): a Program declares a class in one of its namespaces, which another Program
//! has a copy of; a thread outside the declaring Program looks up a static method of the copy, which takes the read
//! lock of the runtime namespace of the declaring Program's root namespace, and waits in the test hook of the readers
//! (\c qore_dbg_set_class_ns_hook(), point 4) while another thread destroys the Program: the root namespace must wait
//! for the reader (point 6) before it is destroyed (qore#8155); it clears the namespace of the class before it waits,
//! so the reader finds the namespace gone when it continues and, as the Program has been deleted, no static method
//! (qore#8592); nothing in a release build
QoreValue f_class_namespace_entered(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    class_ns_hook_setter_t setter = reinterpret_cast<class_ns_hook_setter_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_set_class_ns_hook"));
    root_ns_hook_setter_t root_setter = reinterpret_cast<root_ns_hook_setter_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_set_root_ns_hook"));
    if (!setter || !root_setter) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    // the Program with the copy outlives the declaring Program
    OwnedProgram other(xsink);
    OwnedProgram declaring(xsink);
    QoreClass* qc = create_ns_race_class(declaring.get());
    QoreClass* copy = qc->copy();
    other.get()->getRootNS()->addSystemClass(copy);

    NsEnteredState r;
    r.target = qc;
    r.pgm = declaring.get();
    bool paused = false;
    bool static_found = false;
    {
        // the threads are released and joined, and the hooks removed, also if the test fails
        struct Guard {
            Guard(class_ns_hook_setter_t setter, root_ns_hook_setter_t root_setter, NsEnteredState& r)
                    : setter(setter), root_setter(root_setter), r(r) {
                ns_entered.store(&r, std::memory_order_release);
                setter(ns_entered_hook);
                root_setter(ns_root_hook);
            }
            ~Guard() {
                r.set(-1);
                if (reader.joinable()) {
                    reader.join();
                }
                if (deleter.joinable()) {
                    deleter.join();
                }
                setter(nullptr);
                root_setter(nullptr);
                ns_entered.store(nullptr, std::memory_order_release);
            }
            Guard(const Guard&) = delete;
            Guard& operator=(const Guard&) = delete;

            class_ns_hook_setter_t setter;
            root_ns_hook_setter_t root_setter;
            NsEnteredState& r;
            std::thread reader;
            std::thread deleter;
        } g(setter, root_setter, r);

        // the copy is read in a thread whose current Program is not the declaring Program
        g.reader = std::thread([&]() {
            QoreForeignThreadHelper foreign;
            static_found = copy->findStaticMethod("sm") != nullptr;
        });
        paused = r.wait(1);
        if (paused) {
            // the declaring Program is destroyed in another thread, whose root namespace waits for the reader
            g.deleter = std::thread([&]() {
                {
                    QoreForeignThreadHelper foreign;
                    declaring.release();
                }
                std::lock_guard<std::mutex> al(r.m);
                r.deleted = true;
                r.deleted_seq = ++r.seq;
                r.cv.notify_all();
            });
            {
                std::unique_lock<std::mutex> al(r.m);
                r.cv.wait(al, [&] { return r.waited || r.deleted; });
            }
            r.set(2);
        }
    }
    std::lock_guard<std::mutex> al(r.m);
    rv->setKeyValue("paused", paused, xsink);
    rv->setKeyValue("teardown_waited", r.waited != 0, xsink);
    rv->setKeyValue("used_before_teardown_end", r.reader_seq && r.reader_seq < r.deleted_seq, xsink);
    rv->setKeyValue("used_before_write_lock", r.reader_seq && r.reader_seq < r.barrier_seq, xsink);
    rv->setKeyValue("static_found", static_found, xsink);
    rv->setKeyValue("path_after", new QoreStringNode(copy->getNamespacePath()), xsink);
    return rv.release();
}

//! the state of classNamespaceWriterWait()
struct NsWriterState {
    std::mutex m;
    std::condition_variable cv;
    const QoreClass* target = nullptr;
    //! true once the reader is about to take the read lock (hook point 7)
    bool reading = false;
    int seq = 0;
    int released_seq = 0;
    int done_seq = 0;
};

std::atomic<NsWriterState*> ns_writer{nullptr};

void ns_writer_hook(const QoreClass* cls, int point) {
    NsWriterState* r = ns_writer.load(std::memory_order_acquire);
    if (!r || cls != r->target || point != 7) {
        return;
    }
    std::lock_guard<std::mutex> al(r->m);
    r->reading = true;
    r->cv.notify_all();
}

typedef void (*runtime_ns_write_lock_t)(QoreProgram*, bool);

//! AncestryProbe::classNamespaceWriterWait(): a Program declares a class in one of its namespaces, which another
//! Program has a copy of; while this thread holds the runtime namespace write lock of the declaring Program
//! (\c qore_dbg_program_runtime_ns_write_lock()), a thread outside that Program looks up a static method of the copy:
//! the lookup must wait for the writer, as a lookup in the Program does (qore#8155); nothing in a release build
QoreValue f_class_namespace_writer_wait(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    class_ns_hook_setter_t setter = reinterpret_cast<class_ns_hook_setter_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_set_class_ns_hook"));
    runtime_ns_write_lock_t write_lock = reinterpret_cast<runtime_ns_write_lock_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_program_runtime_ns_write_lock"));
    if (!setter || !write_lock) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    OwnedProgram other(xsink);
    OwnedProgram declaring(xsink);
    QoreClass* qc = create_ns_race_class(declaring.get());
    QoreClass* copy = qc->copy();
    other.get()->getRootNS()->addSystemClass(copy);

    NsWriterState r;
    r.target = qc;
    bool found = false;
    {
        // the reader is joined and the lock and the hook released, also if the test fails
        struct Guard {
            Guard(class_ns_hook_setter_t setter, runtime_ns_write_lock_t write_lock, QoreProgram* pgm, NsWriterState& r)
                    : setter(setter), write_lock(write_lock), pgm(pgm) {
                ns_writer.store(&r, std::memory_order_release);
                setter(ns_writer_hook);
                write_lock(pgm, true);
                locked = true;
            }
            ~Guard() {
                if (locked) {
                    write_lock(pgm, false);
                }
                if (reader.joinable()) {
                    reader.join();
                }
                setter(nullptr);
                ns_writer.store(nullptr, std::memory_order_release);
            }
            Guard(const Guard&) = delete;
            Guard& operator=(const Guard&) = delete;

            //! releases the write lock
            void unlock() {
                write_lock(pgm, false);
                locked = false;
            }

            class_ns_hook_setter_t setter;
            runtime_ns_write_lock_t write_lock;
            QoreProgram* pgm;
            bool locked = false;
            std::thread reader;
        } g(setter, write_lock, declaring.get(), r);

        g.reader = std::thread([&]() {
            QoreForeignThreadHelper foreign;
            found = copy->findStaticMethod("sm") != nullptr;
            std::lock_guard<std::mutex> al(r.m);
            r.done_seq = ++r.seq;
        });
        {
            std::unique_lock<std::mutex> al(r.m);
            r.cv.wait(al, [&] { return r.reading || r.done_seq; });
            // the writer releases the lock now: a reader that waits for it ends after this
            r.released_seq = ++r.seq;
        }
        g.unlock();
    }
    std::lock_guard<std::mutex> al(r.m);
    rv->setKeyValue("found", found, xsink);
    rv->setKeyValue("waited_for_writer", r.done_seq > r.released_seq, xsink);
    return rv.release();
}

//! AncestryProbe::classNamespaceMethodCall(): a Program declares a class in one of its namespaces, which another
//! Program has a copy of; a thread of the other Program calls a method of an object of the copy by name and waits in
//! the test hook of the readers (\c qore_dbg_set_class_ns_hook(), point 5) after the call has tested that the Program
//! that owns the class is not deleted, while the declaring Program is destroyed: the call must be refused with
//! \c PROGRAM-ERROR, as it is once the Program is destroyed (qore#8155); nothing in a release build
QoreValue f_class_namespace_method_call(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    class_ns_hook_setter_t setter = reinterpret_cast<class_ns_hook_setter_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_set_class_ns_hook"));
    if (!setter) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    // the Program with the copy outlives the declaring Program
    OwnedProgram other(xsink);
    OwnedProgram declaring(xsink);
    QoreClass* qc = create_ns_race_class(declaring.get());
    QoreClass* copy = qc->copy();
    other.get()->getRootNS()->addSystemClass(copy);
    ReferenceHolder<QoreObject> obj(xsink);
    {
        QoreExternalProgramContextHelper pch(xsink, other.get());
        if (*xsink) {
            return QoreValue();
        }
        obj = copy->execConstructor(nullptr, xsink);
        if (*xsink) {
            return QoreValue();
        }
        ValueHolder before(obj->evalMethod("m", nullptr, xsink), xsink);
        if (*xsink) {
            return QoreValue();
        }
        rv->setKeyValue("result_before", before.release(), xsink);
    }

    // the state of the reader: 0: waiting, 1: in the hook, 2: can go on, -1: aborted
    NsRaceState r;
    r.target = qc;
    r.point = 5;
    bool paused = false;
    int64 result_after = -1;
    std::string err_after;
    {
        struct Guard {
            Guard(class_ns_hook_setter_t setter, NsRaceState& r) : setter(setter), r(r) {
                ns_race.store(&r, std::memory_order_release);
                setter(ns_race_hook);
            }
            ~Guard() {
                r.set(-1);
                if (reader.joinable()) {
                    reader.join();
                }
                setter(nullptr);
                ns_race.store(nullptr, std::memory_order_release);
            }
            Guard(const Guard&) = delete;
            Guard& operator=(const Guard&) = delete;

            class_ns_hook_setter_t setter;
            NsRaceState& r;
            std::thread reader;
        } g(setter, r);

        QoreObject* o = *obj;
        QoreProgram* opgm = other.get();
        g.reader = std::thread([&r, o, opgm, &result_after, &err_after]() {
            QoreForeignThreadHelper foreign;
            ExceptionSink rxsink;
            {
                QoreExternalProgramContextHelper pch(&rxsink, opgm);
                if (!rxsink) {
                    ValueHolder v(o->evalMethod("m", nullptr, &rxsink), &rxsink);
                    if (!rxsink) {
                        result_after = v->getAsBigInt();
                    }
                }
            }
            if (rxsink) {
                QoreValue err = rxsink.getExceptionErr();
                if (err.getType() == NT_STRING) {
                    err_after = err.get<const QoreStringNode>()->c_str();
                }
                rxsink.clear();
            }
        });
        paused = r.wait(1);
        if (paused) {
            declaring.release();
            r.set(2);
        }
    }
    rv->setKeyValue("paused", paused, xsink);
    rv->setKeyValue("result_after", result_after, xsink);
    rv->setKeyValue("err_after", new QoreStringNode(err_after), xsink);
    {
        QoreExternalProgramContextHelper pch(xsink, other.get());
        if (*xsink) {
            return QoreValue();
        }
        obj = nullptr;
    }
    return rv.release();
}

//! the path of the class of create_ns_race_class(), which its copies keep when its namespace is destroyed (qore#8784)
static constexpr const char* NS_RACE_CLASS_PATH = "NsRace::NsRaceClass";

//! AncestryProbe::classNamespaceConcurrent(int threads, int rounds, int reads): in each round, a Program declares a
//! class in one of its namespaces; \a threads threads add copies of the class to Programs of their own
//! (QoreNamespace::addSystemClass(), sharing its private data) and read the namespace of their copies \a reads times
//! (getProgram(), getNamespace(), getNamespacePath()) while the declaring Program is destroyed with its namespaces
//! (qore#8155); returns the number of reads that found the namespace, of the threads that failed, of the reads that
//! found another path than the one of the class, and whether every copy found no namespace, but still the path
//! (qore#8784), once the Program was destroyed
QoreValue f_class_namespace_concurrent(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    int threads = static_cast<int>(HARD_QORE_VALUE_INT(args, 0));
    int rounds = static_cast<int>(HARD_QORE_VALUE_INT(args, 1));
    int reads = static_cast<int>(HARD_QORE_VALUE_INT(args, 2));
    if (threads < 1 || rounds < 1 || reads < 1) {
        xsink->raiseException("ANCESTRY-PROBE-ERROR", "threads, rounds and reads must be positive");
        return QoreValue();
    }
    std::atomic<int64> found{0};
    std::atomic<int64> failures{0};
    //! the reads that found another path than the one of the class
    std::atomic<int64> wrong_paths{0};
    bool all_null_after = true;
    //! the reads of a thread unknown to Qore (getNamespace() and getNamespacePath() read under the class's lock)
    std::atomic<int64> unregistered_found{0};
    bool unregistered_null_after = true;
    for (int round = 0; round < rounds; ++round) {
        // the Programs with the copies outlive the declaring Program
        std::vector<std::unique_ptr<OwnedProgram>> others;
        for (int i = 0; i < threads; ++i) {
            others.emplace_back(new OwnedProgram(xsink));
        }
        OwnedProgram declaring(xsink);
        QoreClass* qc = create_ns_race_class(declaring.get());
        std::vector<QoreClass*> copies(threads, nullptr);
        std::mutex m;
        std::condition_variable cond;
        int ready = 0;
        bool go = false;
        bool deleted = false;
        bool unregistered_after_ok = false;
        {
            // the threads are released and joined also if starting one of them fails
            struct Joiner {
                std::vector<std::thread> v;
                std::mutex& m;
                std::condition_variable& cond;
                bool& go;
                //! set when the threads are released, so that the reader that waits for the deletion is not left
                //! waiting if the round fails
                bool* deleted = nullptr;
                Joiner(std::mutex& m, std::condition_variable& cond, bool& go) : m(m), cond(cond), go(go) {
                }
                ~Joiner() {
                    {
                        std::lock_guard<std::mutex> l(m);
                        go = true;
                        if (deleted) {
                            *deleted = true;
                        }
                        cond.notify_all();
                    }
                    for (std::thread& t : v) {
                        t.join();
                    }
                }
                Joiner(const Joiner&) = delete;
                Joiner& operator=(const Joiner&) = delete;
            } j(m, cond, go);
            j.deleted = &deleted;
            j.v.reserve(threads + 1);
            for (int i = 0; i < threads; ++i) {
                QoreProgram* pgm = others[i]->get();
                j.v.emplace_back([&, i, pgm]() {
                    // a thread that fails is counted as ready, so that the round is not left waiting for it
                    bool counted = false;
                    try {
                        QoreForeignThreadHelper foreign;
                        // the copies are added at the same time
                        QoreClass* copy = qc->copy();
                        pgm->getRootNS()->addSystemClass(copy);
                        copies[i] = copy;
                        {
                            std::unique_lock<std::mutex> l(m);
                            ++ready;
                            counted = true;
                            cond.notify_all();
                            cond.wait(l, [&]() { return go; });
                        }
                        // and read while the declaring Program is destroyed
                        for (int n = 0; n < reads; ++n) {
                            if (copy->getProgram()) {
                                ++found;
                            }
                            if (copy->getNamespace()) {
                                ++found;
                            }
                            if (copy->getNamespacePath() != NS_RACE_CLASS_PATH) {
                                ++wrong_paths;
                            }
                        }
                    } catch (...) {
                        ++failures;
                        if (!counted) {
                            std::lock_guard<std::mutex> l(m);
                            ++ready;
                            cond.notify_all();
                        }
                    }
                });
            }
            {
                std::unique_lock<std::mutex> l(m);
                cond.wait(l, [&]() { return ready == threads; });
            }
            // a thread that Qore does not know reads a copy as well, then once more after the Program is destroyed
            if (QoreClass* copy = copies[0]) {
                j.v.emplace_back([&, copy]() {
                    {
                        std::unique_lock<std::mutex> l(m);
                        cond.wait(l, [&]() { return go; });
                    }
                    for (int n = 0; n < reads; ++n) {
                        if (copy->getProgram()) {
                            ++unregistered_found;
                        }
                        if (copy->getNamespace()) {
                            ++unregistered_found;
                        }
                        if (copy->getNamespacePath() != NS_RACE_CLASS_PATH) {
                            ++wrong_paths;
                        }
                    }
                    {
                        std::unique_lock<std::mutex> l(m);
                        cond.wait(l, [&]() { return deleted; });
                    }
                    bool ok = !copy->getProgram() && !copy->getNamespace()
                        && copy->getNamespacePath() == NS_RACE_CLASS_PATH;
                    std::lock_guard<std::mutex> l(m);
                    unregistered_after_ok = ok;
                });
            }
            {
                std::lock_guard<std::mutex> l(m);
                go = true;
                cond.notify_all();
            }
            declaring.release();
            {
                std::lock_guard<std::mutex> l(m);
                deleted = true;
                cond.notify_all();
            }
        }
        if (copies[0] && !unregistered_after_ok) {
            unregistered_null_after = false;
        }
        for (QoreClass* copy : copies) {
            if (!copy || copy->getProgram() || copy->getNamespace()
                    || copy->getNamespacePath() != NS_RACE_CLASS_PATH) {
                all_null_after = false;
            }
        }
        if (*xsink) {
            return QoreValue();
        }
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("found", found.load(), xsink);
    rv->setKeyValue("failures", failures.load(), xsink);
    rv->setKeyValue("wrong_paths", wrong_paths.load(), xsink);
    rv->setKeyValue("all_null_after", all_null_after, xsink);
    rv->setKeyValue("unregistered_found", unregistered_found.load(), xsink);
    rv->setKeyValue("unregistered_null_after", unregistered_null_after, xsink);
    return rv.release();
}
}

namespace {
// qore#7702: the completion of the abstract methods of a published class, which changes only its map of abstract
// methods, under the lock of the registry of the data, which their readers take while its data are not final

typedef void (*abstract_staged_counters_t)(int64*, int64*);
typedef int64 (*method_ancestor_count_t)(const QoreClass*, const char*);
typedef void (*abstract_complete_hook_setter_t)(void (*)(const QoreClass*, int));

//! the counters of the staged resolutions of qore#7702 (debug builds only)
struct AbstractStagedCounters {
    //! variants implemented by a parent class that a call of the class does not reach (case 4)
    int64 unreached = 0;
    //! resolutions of a published class whose data are final that left its map unchanged
    int64 refused = 0;
};

abstract_staged_counters_t get_abstract_staged_counters() {
    return reinterpret_cast<abstract_staged_counters_t>(dlsym(RTLD_DEFAULT, "qore_dbg_abstract_staged_counters"));
}

AbstractStagedCounters read_abstract_staged_counters(abstract_staged_counters_t f) {
    AbstractStagedCounters c;
    if (f) {
        f(&c.unreached, &c.refused);
    }
    return c;
}

method_ancestor_count_t get_method_ancestor_count() {
    return reinterpret_cast<method_ancestor_count_t>(dlsym(RTLD_DEFAULT, "qore_dbg_method_ancestor_count"));
}

//! the value of \c J::m() of AncestryProbe::lateAbstractCases()
constexpr int64 JValue = 7;

QoreValue j_value(QoreObject*, AbstractPrivateData*, const QoreListNode*, RuntimeConfig&, ExceptionSink*) {
    return JValue;
}

//! returns the description of the exception that QoreClass::runtimeCheckInstantiateClass() raises for \a qc, or an
//! empty string
QoreStringNode* instantiate_desc(const QoreClass& qc) {
    ExceptionSink xs;
    if (!qc.runtimeCheckInstantiateClass(&xs)) {
        return new QoreStringNode;
    }
    QoreValue desc = xs.getExceptionDesc();
    QoreStringNode* rv = new QoreStringNode(desc.getType() == NT_STRING
        ? desc.get<const QoreStringNode>()->c_str() : "?");
    xs.clear();
    return rv;
}

//! gives \a qc a constructor that sets its private data and a destructor that releases it: a builtin method is called
//! with the private data of its class, which an object must have
void add_private_data(QoreClass* qc) {
    qc->addConstructor(nullptr, late_constructor);
    qc->setDestructor(recipe_destructor);
}

//! makes an object of \a qc without the instantiation check, as a module can make one of a class that a language
//! that implements its abstract methods inherits (a debug build checks the abstract methods of a class whose data are
//! final otherwise)
QoreObject* new_object_unchecked(const QoreClass* qc, ExceptionSink* xsink) {
    return qc->execConstructor(*qc, nullptr, true, xsink);
}

//! calls \a method of an object of \a qc made without the instantiation check; returns the value or the error of the
//! call as a string
QoreValue call_on_unchecked_object(const QoreClass* qc, const char* method) {
    ExceptionSink xs;
    ReferenceHolder<QoreObject> obj(new_object_unchecked(qc, &xs), &xs);
    ValueHolder v(&xs);
    if (!xs) {
        v = obj->evalMethod(method, nullptr, &xs);
        obj->doDelete(&xs);
    }
    if (xs) {
        QoreValue err = xs.getExceptionErr();
        QoreStringNode* rv = new QoreStringNode(err.getType() == NT_STRING ? err.get<const QoreStringNode>()->c_str()
            : "exception");
        xs.clear();
        return rv;
    }
    return v.release();
}

//! AncestryProbe::lateAbstractCases(string shape, bool published, bool local, bool sub): \c B inherits \c A, which
//! gets the interface \c I (with the abstract method \c m()) after \c B is created, and \c J, which implements
//! \c m(); \c B is registered in the gap (\a published) or finalized without registration, so that it is not
//! published when \c A is completed; with \a sub (and not \a published), the subclass \c C of \c B is published
//! in the gap, so that code in other threads can look up the methods of \c B through \c C (qore#7702)
/** \a shape \c "reached": \c J is the first parent class of \c B, so that a call of \c m() on an object of \c B finds
    \c J::m() (case 3); \c "unreached": \c A is the first one, so that the lookup of \c m() finds \c I::m(), which has
    only the abstract variant, first (case 4).  With \a local, \c B has an \c m() of its own (case 1, as the jni
    module adds the inherited default methods of a Java class), and \c I also declares the abstract method \c n(),
    which nothing implements.  Returns the instantiation error and its description for \c B, the value of \c m() (or
    the error of the call) for an object of \c B, whether \c B has a method \c m() of its own, whether its \c m() is
    the same and has the same inheritance list as before the completion, and the change of the counter of the
    variants that a call does not reach
*/
QoreValue f_late_abstract_cases(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    HARD_QORE_VALUE_PARAM(shape_str, const QoreStringNode, args, 0);
    std::string shape = shape_str->c_str();
    bool published = HARD_QORE_VALUE_BOOL(args, 1);
    bool local = HARD_QORE_VALUE_BOOL(args, 2);
    bool sub = HARD_QORE_VALUE_BOOL(args, 3);
    if (shape != "reached" && shape != "unreached") {
        xsink->raiseException("ANCESTRY-PROBE-ERROR", "unknown shape '%s'", shape.c_str());
        return QoreValue();
    }
    abstract_staged_counters_t counters = get_abstract_staged_counters();
    method_ancestor_count_t ancestor_count = get_method_ancestor_count();
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* iface = s.create("I");
    iface->addAbstractMethod("m", Public, QCF_NO_FLAGS, bigIntTypeInfo);
    if (local) {
        iface->addAbstractMethod("n", Public, QCF_NO_FLAGS, bigIntTypeInfo);
    }
    s.add(iface);
    QoreClass* j = s.create("J");
    add_private_data(j);
    j->addMethod("m", j_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    s.add(j);
    QoreClass* early = s.create("Early");
    s.add(early);
    QoreClass* a = s.create("A");
    add_private_data(a);
    a->addBaseClass(early, true);
    // B, owned here until it is registered or destroyed, before the classes of the scenario
    QoreClassHolder bh(s.create("B"));
    add_private_data(bh);
    QoreClass* b = bh;
    if (shape == "reached") {
        b->addBaseClass(j, false);
        b->addBaseClass(a, false);
    } else {
        b->addBaseClass(a, false);
        b->addBaseClass(j, false);
    }
    b->initializeBuiltin();
    if (local) {
        b->addMethod("m", own_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    }
    // the subclass of B, in a namespace of its own, destroyed before B
    Scenario sub_s;
    QoreClass* c = nullptr;
    if (published) {
        s.add(bh.release());
    } else {
        b->finalizeBuiltinWithoutRegistration();
        if (sub) {
            c = sub_s.create("C");
            add_private_data(c);
            c->addBaseClass(b, false);
            c->initializeBuiltin();
            sub_s.add(c);
        }
    }
    const QoreMethod* m_before = b->findLocalMethod("m");
    int64 count_before = ancestor_count ? ancestor_count(b, "m") : -1;
    AbstractStagedCounters c0 = read_abstract_staged_counters(counters);
    a->addBaseClass(iface, true);
    a->initializeBuiltin();
    s.add(a);
    AbstractStagedCounters c1 = read_abstract_staged_counters(counters);
    rv->setKeyValue("b_error", instantiate_error(*b), xsink);
    rv->setKeyValue("b_desc", instantiate_desc(*b), xsink);
    rv->setKeyValue("b_own_m", b->findLocalMethod("m") != nullptr, xsink);
    rv->setKeyValue("b_m_same", b->findLocalMethod("m") == m_before, xsink);
    if (c) {
        rv->setKeyValue("c_error", instantiate_error(*c), xsink);
        rv->setKeyValue("c_m", call_on_unchecked_object(c, "m"), xsink);
    }
    if (ancestor_count) {
        rv->setKeyValue("b_m_ancestors_same", ancestor_count(b, "m") == count_before, xsink);
    }
    if (counters) {
        rv->setKeyValue("unreached", c1.unreached - c0.unreached, xsink);
    }
    // the call is made on an object made without the instantiation check, as a module can make one
    rv->setKeyValue("b_m", call_on_unchecked_object(b, "m"), xsink);
    return rv.release();
}

//! the state of AncestryProbe::abstractPublishWait()
struct PublishWaitState {
    std::mutex m;
    std::condition_variable cond;
    //! the class completed and published
    const QoreClass* target = nullptr;
    //! true once the completion of the class waits in the hook, with the lock of the registry of the data held
    bool paused = false;
    //! true once the thread that publishes the class waits for the lock of the registry (phase 3)
    bool publisher_waits = false;
    //! true once the thread that publishes the class is done
    bool publisher_done = false;
    //! true if the class was published while its completion waited in the hook
    bool published_in_completion = false;
    //! set to end all waits (an error)
    bool abort = false;

    void set(bool PublishWaitState::* flag) {
        std::lock_guard<std::mutex> l(m);
        this->*flag = true;
        cond.notify_all();
    }

    //! waits for \a flag; returns false if aborted
    bool wait(bool PublishWaitState::* flag) {
        std::unique_lock<std::mutex> l(m);
        cond.wait(l, [&]() { return this->*flag || abort; });
        return !abort;
    }
};

PublishWaitState* publish_wait = nullptr;

//! the hook of the completion of the members of a class (called with the lock of the registry held): the completion
//! of the target waits until the thread that publishes it waits for the lock, or is done (an error: the class was
//! published while it was completed)
void publish_wait_member_hook(const QoreClass* qc) {
    PublishWaitState* st = publish_wait;
    if (!st || qc != st->target) {
        return;
    }
    std::unique_lock<std::mutex> l(st->m);
    st->paused = true;
    st->cond.notify_all();
    st->cond.wait(l, [st]() { return st->publisher_waits || st->publisher_done || st->abort; });
    st->published_in_completion = st->publisher_done;
}

//! the hook of the abstract methods: phase 3 when the thread that publishes the target waits for the lock
void publish_wait_abstract_hook(const QoreClass* qc, int phase) {
    PublishWaitState* st = publish_wait;
    if (!st || qc != st->target || phase != 3) {
        return;
    }
    st->set(&PublishWaitState::publisher_waits);
}

//! AncestryProbe::abstractPublishWait(): \c B inherits \c A, which gets the interface \c I (with the abstract method
//! \c m()) after \c B is created, and \c J, which implements \c m() (\c A first, so that a call of \c m() does not
//! reach \c J::m()); \c B is finalized without registration, so that it is not published when \c A is completed,
//! and another thread publishes it (adds it to a namespace) while the completion of \c B, which found it not
//! published and so resolves it completely, waits with the lock of the registry of the data held (qore#7702)
/** Returns whether the publishing thread waited for the lock, whether it published \c B during the completion, and
    the state of \c B; or nothing in a release build
*/
QoreValue f_abstract_publish_wait(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    hook_setter_t member_setter = get_member_hook_setter();
    abstract_complete_hook_setter_t abstract_setter = reinterpret_cast<abstract_complete_hook_setter_t>(
        dlsym(RTLD_DEFAULT, "qore_dbg_set_abstract_complete_hook"));
    if (!member_setter || !abstract_setter) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* iface = s.create("I");
    iface->addAbstractMethod("m", Public, QCF_NO_FLAGS, bigIntTypeInfo);
    s.add(iface);
    QoreClass* j = s.create("J");
    add_private_data(j);
    j->addMethod("m", j_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    s.add(j);
    QoreClass* early = s.create("Early");
    s.add(early);
    QoreClass* a = s.create("A");
    add_private_data(a);
    a->addBaseClass(early, true);
    // B is published by the other thread in a namespace of its own, destroyed before the classes of the scenario
    Scenario pub_s;
    QoreClassHolder bh(pub_s.create("B"));
    add_private_data(bh);
    QoreClass* b = bh;
    b->addBaseClass(a, false);
    b->addBaseClass(j, false);
    b->initializeBuiltin();
    b->finalizeBuiltinWithoutRegistration();

    PublishWaitState st;
    st.target = b;
    bool publisher_failed = false;
    {
        struct Guard {
            Guard(hook_setter_t ms, abstract_complete_hook_setter_t as, PublishWaitState& st) : ms(ms), as(as),
                    st(st) {
                publish_wait = &st;
                ms(publish_wait_member_hook);
                as(publish_wait_abstract_hook);
            }
            ~Guard() {
                {
                    std::lock_guard<std::mutex> l(st.m);
                    st.abort = true;
                    st.cond.notify_all();
                }
                if (publisher.joinable()) {
                    publisher.join();
                }
                ms(nullptr);
                as(nullptr);
                publish_wait = nullptr;
            }
            Guard(const Guard&) = delete;
            Guard& operator=(const Guard&) = delete;
            hook_setter_t ms;
            abstract_complete_hook_setter_t as;
            PublishWaitState& st;
            std::thread publisher;
        } g(member_setter, abstract_setter, st);
        // the thread that publishes B once its completion waits in the hook
        g.publisher = std::thread([&]() {
            try {
                QoreForeignThreadHelper foreign;
                if (!st.wait(&PublishWaitState::paused)) {
                    return;
                }
                pub_s.add(bh.release());
                st.set(&PublishWaitState::publisher_done);
            } catch (...) {
                std::lock_guard<std::mutex> l(st.m);
                publisher_failed = true;
                st.abort = true;
                st.cond.notify_all();
            }
        });
        a->addBaseClass(iface, true);
        a->initializeBuiltin();
        s.add(a);
        g.publisher.join();
    }
    rv->setKeyValue("publisher_failed", publisher_failed, xsink);
    rv->setKeyValue("paused", st.paused, xsink);
    rv->setKeyValue("publisher_waited", st.publisher_waits, xsink);
    rv->setKeyValue("published_in_completion", st.published_in_completion, xsink);
    rv->setKeyValue("b_error", instantiate_error(*b), xsink);
    rv->setKeyValue("b_own_m", b->findLocalMethod("m") != nullptr, xsink);
    rv->setKeyValue("b_m", call_on_unchecked_object(b, "m"), xsink);
    return rv.release();
}

//! AncestryProbe::abstractParentDropped(): \c B inherits the open classes \c A1, with the abstract method \c p(), and
//! \c A2, which gets the interface \c I (with the abstract method \c q()) after \c B is created; the reference to
//! \c A1 is released before it is complete, then \c A2 is completed (qore#7702)
/** \c A1 is not destroyed: \c B references its private data in its list of ancestors.  Returns the state of \c B:
    its instantiation error and its description, and whether its data are final (debug builds only)
*/
QoreValue f_abstract_parent_dropped(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* iface = s.create("I");
    iface->addAbstractMethod("q", Public, QCF_NO_FLAGS, bigIntTypeInfo);
    s.add(iface);
    QoreClass* early = s.create("Early");
    s.add(early);
    QoreClass* a2 = s.create("A2");
    add_private_data(a2);
    a2->addBaseClass(early, true);
    QoreClass* b;
    {
        // A1 outlives the release of its reference: B references its private data in its list of ancestors, and
        // stays registered with it
        QoreClassHolder a1(s.create("A1"));
        static_cast<QoreClass*>(a1)->addBaseClass(early, true);
        static_cast<QoreClass*>(a1)->addAbstractMethod("p", Public, QCF_NO_FLAGS, bigIntTypeInfo);
        b = s.create("B");
        add_private_data(b);
        b->addBaseClass(a1, false);
        b->addBaseClass(a2, false);
        b->initializeBuiltin();
        s.add(b);
    }
    a2->addBaseClass(iface, true);
    a2->initializeBuiltin();
    s.add(a2);
    rv->setKeyValue("b_error", instantiate_error(*b), xsink);
    rv->setKeyValue("b_desc", instantiate_desc(*b), xsink);
    if (final_query_t is_final = reinterpret_cast<final_query_t>(dlsym(RTLD_DEFAULT, "qore_dbg_class_data_final"))) {
        rv->setKeyValue("b_final", is_final(b), xsink);
    }
    return rv.release();
}

typedef int64 (*class_ref_count_t)(const QoreClass*);
typedef bool (*class_has_sub_t)(const QoreClass*);

//! AncestryProbe::parentReleasedCompleted(): \c B inherits the open class \c A, which gets the later base class \c L
//! (with the member \c lateMember and the abstract method \c q()) after \c B is registered; the owner of \c A releases
//! its reference before \c A is complete, then \c A is completed (qore#8487)
/** \c B references \c A through its list of ancestors: \c A is not destroyed by the release, and \c B, registered with
    it, is completed when \c A is.  Returns the number of the references to \c A before and after the release (debug
    builds), whether \c A has registered subclasses before and after its completion (debug builds), and the state of
    \c B before and after the completion of \c A: whether its data are final (debug builds), whether it has \c L as an
    ancestor and the member \c lateMember (debug builds), and its instantiation error and its description
*/
QoreValue f_parent_released_completed(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    class_ref_count_t ref_count = reinterpret_cast<class_ref_count_t>(dlsym(RTLD_DEFAULT, "qore_dbg_class_ref_count"));
    class_has_sub_t has_sub = reinterpret_cast<class_has_sub_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_class_has_registered_subclass"));
    final_query_t is_final = reinterpret_cast<final_query_t>(dlsym(RTLD_DEFAULT, "qore_dbg_class_data_final"));
    member_state_t member_state = reinterpret_cast<member_state_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_class_member_state"));
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* early = s.create("Early");
    s.add(early);
    QoreClass* late = s.create("L");
    late->addMember("lateMember", Public, bigIntTypeInfo, QoreValue(LateValue), xsink);
    late->addAbstractMethod("q", Public, QCF_NO_FLAGS, bigIntTypeInfo);
    s.add(late);
    QoreClass* b = s.create("B");
    add_private_data(b);
    // A outlives the release of its reference below: B references it in its list of ancestors
    QoreClass* a;
    {
        QoreClassHolder ah(s.create("A"));
        a = ah;
        add_private_data(a);
        a->addBaseClass(early, true);
        b->addBaseClass(a, false);
        b->initializeBuiltin();
        s.add(b);
        a->addBaseClass(late, true);
        if (ref_count) {
            rv->setKeyValue("a_refs_before", ref_count(a), xsink);
        }
        // the owner of A releases it before it is complete
    }
    if (ref_count) {
        rv->setKeyValue("a_refs_after", ref_count(a), xsink);
    }
    if (has_sub) {
        rv->setKeyValue("a_has_sub", has_sub(a), xsink);
    }
    if (is_final) {
        rv->setKeyValue("b_final_before", is_final(b), xsink);
    }
    rv->setKeyValue("b_late_before", has_ancestor(b, late), xsink);
    rv->setKeyValue("b_error_before", instantiate_error(*b), xsink);
    // A is completed: B, registered with it, is completed
    a->initializeBuiltin();
    a->finalizeBuiltinWithoutRegistration();
    if (has_sub) {
        rv->setKeyValue("a_has_sub_after", has_sub(a), xsink);
    }
    if (is_final) {
        rv->setKeyValue("b_final", is_final(b), xsink);
    }
    rv->setKeyValue("b_late", has_ancestor(b, late), xsink);
    if (member_state) {
        ReferenceHolder<QoreHashNode> h(member_state(b, "lateMember"), xsink);
        rv->setKeyValue("b_late_member", static_cast<bool>(h), xsink);
    }
    rv->setKeyValue("b_error", instantiate_error(*b), xsink);
    rv->setKeyValue("b_desc", instantiate_desc(*b), xsink);
    // A is destroyed with its private data when B is destroyed with the namespace of the scenario
    return rv.release();
}

//! AncestryProbe::linkCircular(): the open builtin class \c A gets \c B, which inherits \c A: a circular hierarchy
//! (qore#8504)
/** \c B registers with \c A, whose ancestry is not final; \c A then gets \c B as a base class, which is refused.
    Returns whether \c A is registered with \c B and has it among its ancestors, whether \c A took a reference to
    \c B, and, once \c A is complete, whether \c B is still registered with \c A and the instantiation errors of
    \c A and \c B; the parse error is raised by the next parse of the Program of the caller.  \c A and \c B are
    released with the namespace of the scenario: a hierarchy that kept \c B in \c A would keep both with a reference
    cycle.  Returns nothing in a release build
*/
QoreValue f_link_circular(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    class_ref_count_t ref_count = reinterpret_cast<class_ref_count_t>(dlsym(RTLD_DEFAULT, "qore_dbg_class_ref_count"));
    linked_query_t is_linked = get_linked_query();
    if (!ref_count || !is_linked) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* early = s.create("Early");
    s.add(early);
    QoreClass* a = s.create("A");
    a->addBaseClass(early, true);
    QoreClass* b = s.create("B");
    b->addBaseClass(a, false);
    b->initializeBuiltin();
    s.add(b);
    int64 refs = ref_count(b);
    // the parse error of the refused base class is a pending parse exception of the Program of the caller, raised by
    // its next parse
    a->addBaseClass(b, false);
    rv->setKeyValue("a_linked_b", is_linked(a, b), xsink);
    rv->setKeyValue("a_has_b", has_ancestor(a, b), xsink);
    rv->setKeyValue("a_referenced_b", ref_count(b) > refs, xsink);
    a->initializeBuiltin();
    s.add(a);
    rv->setKeyValue("b_linked_a", is_linked(b, a), xsink);
    rv->setKeyValue("a_instantiate_error", instantiate_error(*a), xsink);
    rv->setKeyValue("b_instantiate_error", instantiate_error(*b), xsink);
    return rv.release();
}

//! adds \a parent to \a x and records, with the prefix \a prefix, whether \a x is registered with it, whether the
//! list of ancestors of \a x has it for its class ID (\c _kept), and whether \a x took a reference to it (with its
//! list or with the node of the base class)
void link_and_record(QoreClass* x, const QoreClass* parent, const std::string& prefix, class_ref_count_t ref_count,
        linked_query_t is_linked, QoreHashNode* rv, ExceptionSink* xsink) {
    int64 refs = ref_count(parent);
    x->addBaseClass(const_cast<QoreClass*>(parent), false);
    rv->setKeyValue(prefix + "_linked", is_linked(x, parent), xsink);
    rv->setKeyValue(prefix + "_kept", x->getClass(parent->getID()) == parent, xsink);
    rv->setKeyValue(prefix + "_referenced", ref_count(parent) > refs, xsink);
}

//! AncestryProbe::linkImportCopy(Program target, code import, code release, bool copy_first, bool diamond,
//! bool user_x): a class that inherits a class and its import copy, which share a class ID (qore#8504)
/** \c B inherits the open \c A and is imported into \a target by \a import, called with the path of \c B (as
    <tt>p.importClass(path, "LinkB")</tt>) and, if \a diamond, the path of \c C (below): the copy is registered with
    \c A, as \c B is.  The class \c X then inherits the copy \c LinkB and either \c B itself or, if \a diamond,
    \c C, a subclass of \c B; \c X gets the copy first if \a copy_first.  \c X is a builtin class, or, if \a user_x,
    a class that is not builtin (<tt>QoreClass(name, path, QDOM_DEFAULT)</tt>, as the AOT loader creates the classes
    of a module), which takes its base classes through the same QoreClass::addBaseClass().  Its list of ancestors has
    one entry for the class ID of \c B and of the copy: the class of the ID added first.  Returns, with the prefixes
    \c orig (\c B or \c C) and \c copy, whether \c X is registered with each, whether its list has it, and whether
    \c X took a reference to it.  Then \a release is called, to release \a target and with it the copy unless \c X
    references it, and \c A is completed, which builds the lists of ancestors of \c B, \c C and \c X again from
    their base classes; then \c node0 and \c node1 give the class that each base class node of \c X names:
    \c "orig", \c "copy", \c "b" (\c B, if \a diamond) or \c "other".  A builtin \c X is initialized before the
    release, a user \c X only when it is registered after \c A is complete (QoreClass::initializeBuiltin() is for
    builtin classes).  A class that inherits \c B and the copy directly is refused when it is initialized, with a
    parse error in the Program of the caller (it inherits one class twice).  Returns nothing in a release build
*/
QoreValue f_link_import_copy(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    class_ref_count_t ref_count = reinterpret_cast<class_ref_count_t>(dlsym(RTLD_DEFAULT, "qore_dbg_class_ref_count"));
    linked_query_t is_linked = get_linked_query();
    if (!ref_count || !is_linked) {
        return QoreValue();
    }
    QoreProgram* target = get_program(HARD_QORE_VALUE_OBJECT(args, 0), xsink);
    if (*xsink) {
        return QoreValue();
    }
    HARD_QORE_VALUE_PARAM(import_cb, const ResolvedCallReferenceNode, args, 1);
    HARD_QORE_VALUE_PARAM(release_cb, const ResolvedCallReferenceNode, args, 2);
    bool copy_first = HARD_QORE_VALUE_BOOL(args, 3);
    bool diamond = HARD_QORE_VALUE_BOOL(args, 4);
    bool user_x = HARD_QORE_VALUE_BOOL(args, 5);
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s(getProgram()->getRootNS()->findCreateNamespacePath("AncestryProbeLinkCopy"));
    QoreClass* early = s.create("Early");
    s.add(early);
    QoreClass* a = s.create("A");
    a->addBaseClass(early, true);
    QoreClass* b = s.create("B");
    b->addBaseClass(a, false);
    b->initializeBuiltin();
    s.add(b);
    QoreClass* orig = b;
    if (diamond) {
        orig = s.create("C");
        orig->addBaseClass(b, false);
        orig->initializeBuiltin();
        s.add(orig);
    }
    QoreClass* x = nullptr;
    const QoreClass* copy = nullptr;
    {
        // the Program is released before the callback that releases its object
        ReferenceHolder<QoreProgram> tgt(target, xsink);
        ReferenceHolder<QoreListNode> cb_args(new QoreListNode(autoTypeInfo), xsink);
        cb_args->push(new QoreStringNode(s.path(b)), xsink);
        cb_args->push(diamond ? QoreValue(new QoreStringNode(s.path(orig))) : QoreValue(), xsink);
        ValueHolder v(import_cb->invoke(*cb_args, xsink), xsink);
        copy = *xsink ? nullptr : target->findClass("LinkB", xsink);
        if (copy) {
            rv->setKeyValue("copy_same_id", copy->getID() == b->getID(), xsink);
            rv->setKeyValue("copy_linked_a", is_linked(copy, a), xsink);
            if (user_x) {
                // as the AOT loader creates a class (QoreAOTBinaryDeserializer): not a builtin class
                std::string name = "UserX" + std::to_string(b->getID());
                x = new QoreClass(name.c_str(), ("AncestryProbeLinkCopy::" + name).c_str(), QDOM_DEFAULT);
            } else {
                x = s.create("X");
            }
            if (copy_first) {
                link_and_record(x, copy, "copy", ref_count, is_linked, *rv, xsink);
                link_and_record(x, orig, "orig", ref_count, is_linked, *rv, xsink);
            } else {
                link_and_record(x, orig, "orig", ref_count, is_linked, *rv, xsink);
                link_and_record(x, copy, "copy", ref_count, is_linked, *rv, xsink);
            }
            if (!user_x) {
                x->initializeBuiltin();
                s.add(x);
            }
        } else if (!*xsink) {
            xsink->raiseException("ANCESTRY-PROBE-ERROR", "class 'LinkB' not found in the target Program");
        }
    }
    if (!*xsink) {
        ValueHolder v(release_cb->invoke(nullptr, xsink), xsink);
    }
    // A is completed also after an exception
    a->initializeBuiltin();
    s.add(a);
    // the classes that the base class nodes of X name after the completion of A, which built the list of X again
    // from them; the copy is only compared, as it is released unless X references it
    if (x && !*xsink) {
        int n = 0;
        QoreParentClassIterator i(*x);
        while (i.next()) {
            const QoreClass* pc = &i.getParentClass();
            const char* role = pc == orig ? "orig" : (pc == copy ? "copy" : (pc == b ? "b" : "other"));
            rv->setKeyValue("node" + std::to_string(n++), new QoreStringNode(role), xsink);
        }
        rv->setKeyValue("nodes", n, xsink);
    }
    if (user_x && x) {
        // registered, and so initialized, only now, also after an exception
        s.add(x);
    }
    if (*xsink) {
        return QoreValue();
    }
    rv->setKeyValue("x_instantiate_error", instantiate_error(*x), xsink);
    rv->setKeyValue("x_has_b", has_ancestor(x, b), xsink);
    rv->setKeyValue("x_has_early", has_ancestor(x, early), xsink);
    return rv.release();
}

//! the state of AncestryProbe::abstractCompleteWait()
struct CompleteWaitState {
    std::mutex m;
    std::condition_variable cond;
    //! the class completed
    const QoreClass* target = nullptr;
    //! the thread that reads the abstract methods of the class with the parse lock of a Program held
    std::thread::id parse_reader;
    //! the number of calls of the hook in phase 0 for the class
    int phase0_calls = 0;
    //! true while the completion waits in the hook in phase 0
    bool paused = false;
    //! true once the reader that calls methods is done
    bool caller_done = false;
    //! true once the reader with the parse lock waits for the lock of the registry (phase 2)
    bool parse_reader_waits = false;
    //! true once the reader with the parse lock holds it
    bool parse_locked = false;
    //! true if another thread waited for the lock of the registry for the class during the completion
    bool other_waited = false;
    //! set to end all waits (an error)
    bool abort = false;

    void set(bool CompleteWaitState::* flag) {
        std::lock_guard<std::mutex> l(m);
        this->*flag = true;
        cond.notify_all();
    }

    //! waits for \a flag; returns false if aborted
    bool wait(bool CompleteWaitState::* flag) {
        std::unique_lock<std::mutex> l(m);
        cond.wait(l, [&]() { return this->*flag || abort; });
        return !abort;
    }

    void hook(const QoreClass* qc, int phase) {
        std::unique_lock<std::mutex> l(m);
        if (qc != target) {
            return;
        }
        if (phase == 2) {
            if (std::this_thread::get_id() == parse_reader) {
                parse_reader_waits = true;
            } else {
                // the reader that calls methods must not wait for the lock: the completion would wait for it
                other_waited = true;
                abort = true;
            }
            cond.notify_all();
            return;
        }
        if (phase != 0 || ++phase0_calls > 1) {
            return;
        }
        // the completion holds the lock of the registry: it waits until one reader has called methods of the class
        // and the other one, which holds the parse lock of a Program, waits for the lock
        paused = true;
        cond.notify_all();
        cond.wait(l, [this]() { return (caller_done && parse_reader_waits) || abort; });
        paused = false;
    }
};

CompleteWaitState* complete_wait = nullptr;

void complete_wait_hook(const QoreClass* qc, int phase) {
    if (CompleteWaitState* st = complete_wait) {
        st->hook(qc, phase);
    }
}

//! returns the value of the method \a method of \a obj as an integer, or -1 with an exception
int64 call_int(QoreObject& obj, const char* method) {
    ExceptionSink xs;
    ValueHolder v(obj.evalMethod(method, nullptr, &xs), &xs);
    if (xs || v->getType() != NT_INT) {
        xs.clear();
        return -1;
    }
    return v->getAsBigInt();
}

//! AncestryProbe::abstractCompleteWait(Program pgm): \c B, published while \c A gets base classes, has its abstract
//! methods completed while two threads use it; the completion waits in the test hook
//! \c qore_dbg_set_abstract_complete_hook() (phase 0, with the lock of the registry of the data held) until one thread
//! has made an object of \c B and called a method of \c B and a method of \c A, and the other one, which holds the
//! parse lock of \a pgm and has created a subclass of \c B, waits for the lock to read the abstract methods of \c B
//! (qore#7702); returns what the threads saw, or nothing in a release build
QoreValue f_abstract_complete_wait(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    abstract_complete_hook_setter_t setter = reinterpret_cast<abstract_complete_hook_setter_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_set_abstract_complete_hook"));
    abstract_resolve_counters_t counters = get_abstract_resolve_counters();
    method_ancestor_count_t ancestor_count = get_method_ancestor_count();
    if (!setter || !counters || !ancestor_count) {
        return QoreValue();
    }
    ReferenceHolder<QoreProgram> pgm(get_program(HARD_QORE_VALUE_OBJECT(args, 0), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* iface = s.create("I");
    iface->addAbstractMethod("m", Public, QCF_NO_FLAGS, bigIntTypeInfo);
    s.add(iface);
    QoreClass* a = s.create("A");
    add_private_data(a);
    a->addMethod("av", abstract_impl, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    QoreClass* b = s.create("B");
    add_private_data(b);
    b->addBaseClass(a, false);
    b->initializeBuiltin();
    b->addMethod("bv", own_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    s.add(b);
    const QoreMethod* bv_before = b->findLocalMethod("bv");
    int64 bv_count_before = ancestor_count(b, "bv");
    rv->setKeyValue("b_error_before", instantiate_error(*b), xsink);

    CompleteWaitState st;
    st.target = b;
    AbstractResolveCounters w0 = read_abstract_resolve_counters(counters);
    bool caller_failed = false;
    bool parse_failed = false;
    int64 caller_av = -1;
    int64 caller_bv = -1;
    bool caller_bv_same = false;
    bool caller_bv_count_same = false;
    std::string parse_error = "?";
    bool parse_waited = false;
    {
        struct Guard {
            Guard(abstract_complete_hook_setter_t setter, CompleteWaitState& st) : setter(setter), st(st) {
                complete_wait = &st;
                setter(complete_wait_hook);
            }
            ~Guard() {
                {
                    std::lock_guard<std::mutex> l(st.m);
                    st.abort = true;
                    st.cond.notify_all();
                }
                for (std::thread* t : {&caller, &parse_reader}) {
                    if (t->joinable()) {
                        t->join();
                    }
                }
                setter(nullptr);
                complete_wait = nullptr;
            }
            Guard(const Guard&) = delete;
            Guard& operator=(const Guard&) = delete;
            abstract_complete_hook_setter_t setter;
            CompleteWaitState& st;
            std::thread caller;
            std::thread parse_reader;
        } g(setter, st);
        // the reader that calls methods of B while the completion holds the lock of the registry
        g.caller = std::thread([&]() {
            try {
                QoreForeignThreadHelper foreign;
                if (!st.wait(&CompleteWaitState::paused)) {
                    return;
                }
                ExceptionSink xs;
                {
                    QoreExternalProgramContextHelper pch(&xs, *pgm);
                    ReferenceHolder<QoreObject> obj(xs ? nullptr : new_object_unchecked(b, &xs), &xs);
                    if (!xs) {
                        caller_av = call_int(**obj, "av");
                        caller_bv = call_int(**obj, "bv");
                        obj->doDelete(&xs);
                    }
                }
                xs.clear();
                caller_bv_same = b->findLocalMethod("bv") == bv_before;
                caller_bv_count_same = ancestor_count(b, "bv") == bv_count_before;
                st.set(&CompleteWaitState::caller_done);
            } catch (...) {
                std::lock_guard<std::mutex> l(st.m);
                caller_failed = true;
                st.abort = true;
                st.cond.notify_all();
            }
        });
        {
            // the thread ID is set before the thread can call the hook
            std::lock_guard<std::mutex> l(st.m);
            g.parse_reader = std::thread([&]() {
                try {
                    QoreForeignThreadHelper foreign;
                    QoreProgramContextHelper pch(*pgm);
                    ProgramRuntimeExternalParseContextHelper ppch(*pgm);
                    if (!ppch) {
                        throw std::runtime_error("the Program is deleted");
                    }
                    st.set(&CompleteWaitState::parse_locked);
                    if (!st.wait(&CompleteWaitState::paused)) {
                        return;
                    }
                    // a subclass of B is created with the parse lock held, as a module creates the class of a Program;
                    // then the abstract methods of B are read: the reader waits for the lock that the completion holds
                    {
                        QoreClassHolder x(s.create("X"));
                        static_cast<QoreClass*>(x)->addBaseClass(b, false);
                        static_cast<QoreClass*>(x)->initializeBuiltin();
                        ReferenceHolder<QoreStringNode> err(instantiate_error(*b), nullptr);
                        parse_error = err->c_str();
                    }
                    std::lock_guard<std::mutex> l(st.m);
                    parse_waited = st.parse_reader_waits;
                } catch (...) {
                    std::lock_guard<std::mutex> l(st.m);
                    parse_failed = true;
                    st.abort = true;
                    st.cond.notify_all();
                }
            });
            st.parse_reader = g.parse_reader.get_id();
        }
        // A is completed while the reader holds the parse lock of the Program
        if (st.wait(&CompleteWaitState::parse_locked)) {
            a->addBaseClass(iface, true);
            a->initializeBuiltin();
            s.add(a);
        }
        g.caller.join();
        g.parse_reader.join();
    }
    AbstractResolveCounters w1 = read_abstract_resolve_counters(counters);
    rv->setKeyValue("caller_failed", caller_failed, xsink);
    rv->setKeyValue("parse_failed", parse_failed, xsink);
    rv->setKeyValue("other_waited", st.other_waited, xsink);
    rv->setKeyValue("phase0_calls", static_cast<int64>(st.phase0_calls), xsink);
    rv->setKeyValue("caller_av", caller_av, xsink);
    rv->setKeyValue("caller_bv", caller_bv, xsink);
    rv->setKeyValue("caller_bv_same", caller_bv_same, xsink);
    rv->setKeyValue("caller_bv_count_same", caller_bv_count_same, xsink);
    rv->setKeyValue("parse_waited", parse_waited, xsink);
    rv->setKeyValue("parse_error", new QoreStringNode(parse_error), xsink);
    rv->setKeyValue("writes", w1.writes - w0.writes, xsink);
    rv->setKeyValue("b_error", instantiate_error(*b), xsink);
    return rv.release();
}

//! AncestryProbe::abstractStagedIdempotent(Program pgm, int calls): \c B, published and resolved
//! (QoreClass::runtimeResolveAbstractMethods()) while \c A gets base classes, has its abstract methods completed once
//! \c A gets the later class \c Impl, which implements the abstract method \c m() of the early interface \c I of
//! \c A (\c A creates \c A::m() when it is resolved); then \c B and \a calls copies of \c B are resolved
//! (qore#7702); returns the change of the counters of the resolutions, whether the method of \c B and its inheritance
//! list are the same, the state of \c B and the value of \c m() for an object of \c B, or nothing in a release build
QoreValue f_abstract_staged_idempotent(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    abstract_resolve_counters_t counters = get_abstract_resolve_counters();
    method_ancestor_count_t ancestor_count = get_method_ancestor_count();
    if (!counters) {
        return QoreValue();
    }
    ReferenceHolder<QoreProgram> pgm(get_program(HARD_QORE_VALUE_OBJECT(args, 0), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    int64 calls = HARD_QORE_VALUE_INT(args, 1);
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* iface = s.create("I");
    iface->addAbstractMethod("m", Public, QCF_NO_FLAGS, bigIntTypeInfo);
    s.add(iface);
    QoreClass* impl = s.create("Impl");
    add_private_data(impl);
    impl->addMethod("m", abstract_impl, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    s.add(impl);
    QoreClass* a = s.create("A");
    add_private_data(a);
    a->addBaseClass(iface, true);
    QoreClass* b = s.create("B");
    add_private_data(b);
    b->addBaseClass(a, false);
    b->initializeBuiltin();
    b->addMethod("bv", own_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    b->runtimeResolveAbstractMethods();
    s.add(b);
    const QoreMethod* bv_before = b->findLocalMethod("bv");
    int64 bv_count_before = ancestor_count ? ancestor_count(b, "bv") : -1;
    // A gets the implementation and is resolved before it is registered: it creates A::m() (A is not published yet)
    a->addBaseClass(impl, false);
    a->initializeBuiltin();
    a->runtimeResolveAbstractMethods();
    AbstractResolveCounters c0 = read_abstract_resolve_counters(counters);
    // the completion of B, published, writes nothing of B
    s.add(a);
    AbstractResolveCounters c1 = read_abstract_resolve_counters(counters);
    rv->setKeyValue("complete_writes", c1.writes - c0.writes, xsink);
    b->runtimeResolveAbstractMethods();
    AbstractResolveCounters c2 = read_abstract_resolve_counters(counters);
    for (int64 i = 0; i < calls; ++i) {
        copy_and_resolve(b, *pgm);
        b->runtimeResolveAbstractMethods();
    }
    AbstractResolveCounters c3 = read_abstract_resolve_counters(counters);
    rv->setKeyValue("first_resolutions", c2.resolutions - c1.resolutions, xsink);
    rv->setKeyValue("first_writes", c2.writes - c1.writes, xsink);
    rv->setKeyValue("again_resolutions", c3.resolutions - c2.resolutions, xsink);
    rv->setKeyValue("again_writes", c3.writes - c2.writes, xsink);
    rv->setKeyValue("bv_same", b->findLocalMethod("bv") == bv_before, xsink);
    if (ancestor_count) {
        rv->setKeyValue("bv_count_same", ancestor_count(b, "bv") == bv_count_before, xsink);
    }
    rv->setKeyValue("b_own_m", b->findLocalMethod("m") != nullptr, xsink);
    rv->setKeyValue("b_error", instantiate_error(*b), xsink);
    rv->setKeyValue("b_m", call_on_unchecked_object(b, "m"), xsink);
    rv->setKeyValue("inside_after", c3.inside, xsink);
    return rv.release();
}

//! AncestryProbe::abstractResolveShared(bool deferred): a class \c A that the published subclass \c B reaches is
//! resolved again with QoreClass::runtimeResolveAbstractMethods() after its ancestors changed (qore#7702)
/** \c A inherits the interface \c I (with the abstract method \c m()) first and \c Impl (which implements \c m())
    second, so that the lookup of \c m() on an object of \c A finds \c I::m(): only a method created in \c A would
    reach \c Impl::m().

    Without \a deferred, \c A, resolved before it gets \c Impl, is resolved again when it is registered (its
    generation changed): before its subclass is completed with its map of abstract methods.  With \a deferred, \c I
    is the later base class of the open \c P, the first parent class of \c A: \c A is finalized without registration
    while \c P is open, and resolved again after \c P is registered, which completes \c A and then \c B, and drops the
    links of the registry to them.

    Returns the change of the resolution counters for the registration of \c A (without \a deferred) or for the
    resolution after the completion (with it), whether \c A has a method \c m() of its own, the instantiation errors
    of \c A and \c B and the value or error of a call of \c m() on an object of \c B, or nothing in a release build
*/
QoreValue f_abstract_resolve_shared(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    abstract_resolve_counters_t counters = get_abstract_resolve_counters();
    abstract_staged_counters_t staged = get_abstract_staged_counters();
    if (!counters || !staged) {
        return QoreValue();
    }
    bool deferred = HARD_QORE_VALUE_BOOL(args, 0);
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* iface = s.create("I");
    iface->addAbstractMethod("m", Public, QCF_NO_FLAGS, bigIntTypeInfo);
    s.add(iface);
    QoreClass* impl = s.create("Impl");
    add_private_data(impl);
    impl->addMethod("m", abstract_impl, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    s.add(impl);
    QoreClass* p = deferred ? s.create("P") : nullptr;
    QoreClass* a = s.create("A");
    add_private_data(a);
    if (deferred) {
        a->addBaseClass(p, false);
        a->addBaseClass(impl, false);
    } else {
        a->addBaseClass(iface, false);
    }
    QoreClass* b = s.create("B");
    add_private_data(b);
    b->addBaseClass(a, false);
    b->initializeBuiltin();
    s.add(b);
    // A is resolved, as the jni module resolves a class that it creates, before it is complete
    a->runtimeResolveAbstractMethods();
    if (!deferred) {
        a->addBaseClass(impl, false);
        AbstractResolveCounters c0 = read_abstract_resolve_counters(counters);
        AbstractStagedCounters s0 = read_abstract_staged_counters(staged);
        s.add(a);
        AbstractResolveCounters c1 = read_abstract_resolve_counters(counters);
        AbstractStagedCounters s1 = read_abstract_staged_counters(staged);
        rv->setKeyValue("resolutions", c1.resolutions - c0.resolutions, xsink);
        rv->setKeyValue("writes", c1.writes - c0.writes, xsink);
        rv->setKeyValue("unreached", s1.unreached - s0.unreached, xsink);
        rv->setKeyValue("refused", s1.refused - s0.refused, xsink);
    } else {
        a->initializeBuiltin();
        a->finalizeBuiltinWithoutRegistration();
        rv->setKeyValue("b_error_before", instantiate_error(*b), xsink);
        p->addBaseClass(iface, false);
        s.add(p);
        AbstractResolveCounters c0 = read_abstract_resolve_counters(counters);
        AbstractStagedCounters s0 = read_abstract_staged_counters(staged);
        a->runtimeResolveAbstractMethods();
        AbstractResolveCounters c1 = read_abstract_resolve_counters(counters);
        AbstractStagedCounters s1 = read_abstract_staged_counters(staged);
        rv->setKeyValue("resolutions", c1.resolutions - c0.resolutions, xsink);
        rv->setKeyValue("writes", c1.writes - c0.writes, xsink);
        rv->setKeyValue("unreached", s1.unreached - s0.unreached, xsink);
        rv->setKeyValue("refused", s1.refused - s0.refused, xsink);
    }
    rv->setKeyValue("a_own_m", a->findLocalMethod("m") != nullptr, xsink);
    rv->setKeyValue("a_error", instantiate_error(*a), xsink);
    rv->setKeyValue("b_error", instantiate_error(*b), xsink);
    rv->setKeyValue("b_m", call_on_unchecked_object(b, "m"), xsink);
    return rv.release();
}

//! AncestryProbe::abstractBaseLaterShared(int mode): a class \c Q added to an open class that the published class
//! \c B reaches is resolved when it is registered without a change to its methods (qore#7702)
/** \c Q inherits the interface \c I (with the abstract method \c m()) first and, after it is resolved with
    QoreClass::runtimeResolveAbstractMethods(), \c Impl (which implements \c m()) second, so that the lookup of
    \c m() on an object of \c Q finds \c I::m(): only a method created in \c Q would reach \c Impl::m().  \c Q is
    registered (and resolved again, as its generation changed) before the class that it was added to: the published
    \c B reaches \c Q through it then.

    \a mode: 0: \c Q is added to the open \c A after its subclass \c B was published; 1: \c A inherits the open \c P
    and is published with \c B, and \c Q is added to \c P; 2: \c Q is added to \c A after \c B was closed (registered
    with \c A in the registry of ancestries) but before it was published; 3: as 0, with
    QoreClass::addBuiltinBaseClass(); 4: as 2, with QoreClass::addBuiltinBaseClass(); 5: as 0, with
    QoreClass::addBuiltinVirtualBaseClass(); 6: as 0, with \c Q a generic class (type parameter \c T) added with
    QoreClass::addParameterizedBuiltinVirtualBaseClass() as <tt>Q<int></tt>, whose raw construction makes
    <tt>Q<auto></tt> (QoreClass::setLegacyRawGenericCompatibility()), so that \c m() is called on an object of an
    instantiation of \c Q; 7: as 4, with the subclass \c M of
    \c Q added to \c A instead of \c Q, so that \c Q is the parent class of the class added, which the
    publication of \c B reaches only through the list of base classes of \c M (\c M is registered after \c Q).
    Returns the change of the resolution counters for the registration of \c Q, whether \c Q has a method \c m()
    of its own before and after it, the change of the counters for the registration of the class that \c Q (or
    \c M) was added to and whether it (and, in mode 7, \c M: \c m_own_m) has a method \c m() of its own after it,
    the instantiation errors of \c Q and \c B and the values or errors of calls of \c m() on objects of \c Q and
    \c B, or nothing in a release build
*/
QoreValue f_abstract_base_later_shared(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    abstract_resolve_counters_t counters = get_abstract_resolve_counters();
    abstract_staged_counters_t staged = get_abstract_staged_counters();
    if (!counters || !staged) {
        return QoreValue();
    }
    int64 mode = HARD_QORE_VALUE_INT(args, 0);
    bool parent = mode == 1;
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* iface = s.create("I");
    iface->addAbstractMethod("m", Public, QCF_NO_FLAGS, bigIntTypeInfo);
    s.add(iface);
    QoreClass* impl = s.create("Impl");
    add_private_data(impl);
    impl->addMethod("m", abstract_impl, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    s.add(impl);
    QoreClass* p = parent ? s.create("P") : nullptr;
    QoreClass* a = s.create("A");
    add_private_data(a);
    if (parent) {
        a->addBaseClass(p, false);
    }
    QoreClass* q = s.create("Q");
    add_private_data(q);
    if (mode == 6) {
        q->addTypeParameter("T");
        // an object made without type arguments is one of Q<auto>, so that m() can be called on an instantiation
        q->setLegacyRawGenericCompatibility(false, true);
    }
    q->addBaseClass(iface, false);
    // the class added to A or P: Q, or its subclass M (mode 7)
    QoreClass* added = q;
    if (mode == 7) {
        added = s.create("M");
        add_private_data(added);
        added->addBaseClass(q, false);
    }
    QoreClass* b = s.create("B");
    add_private_data(b);
    b->addBaseClass(a, false);
    b->initializeBuiltin();
    if (mode == 2) {
        a->addBaseClass(q, false);
    } else if (mode == 4 || mode == 7) {
        a->addBuiltinBaseClass(added);
    }
    s.add(b);
    if (parent) {
        a->initializeBuiltin();
        s.add(a);
    }
    if (mode == 3) {
        a->addBuiltinBaseClass(q);
    } else if (mode == 5) {
        a->addBuiltinVirtualBaseClass(q);
    } else if (mode == 6) {
        a->addParameterizedBuiltinVirtualBaseClass(q->getTypeInfo(type_vec_t{bigIntTypeInfo}));
    } else if (mode != 2 && mode != 4 && mode != 7) {
        (parent ? p : a)->addBaseClass(q, false);
    }
    // Q is resolved, as the jni module resolves a class that it creates, before it is complete
    q->runtimeResolveAbstractMethods();
    q->addBaseClass(impl, false);
    rv->setKeyValue("q_own_m_before", q->findLocalMethod("m") != nullptr, xsink);
    AbstractResolveCounters c0 = read_abstract_resolve_counters(counters);
    AbstractStagedCounters s0 = read_abstract_staged_counters(staged);
    s.add(q);
    AbstractResolveCounters c1 = read_abstract_resolve_counters(counters);
    AbstractStagedCounters s1 = read_abstract_staged_counters(staged);
    rv->setKeyValue("resolutions", c1.resolutions - c0.resolutions, xsink);
    rv->setKeyValue("writes", c1.writes - c0.writes, xsink);
    rv->setKeyValue("unreached", s1.unreached - s0.unreached, xsink);
    rv->setKeyValue("refused", s1.refused - s0.refused, xsink);
    rv->setKeyValue("q_own_m_after", q->findLocalMethod("m") != nullptr, xsink);
    if (added != q) {
        s.add(added);
    }
    s.add(parent ? p : a);
    AbstractResolveCounters c2 = read_abstract_resolve_counters(counters);
    rv->setKeyValue("open_resolutions", c2.resolutions - c1.resolutions, xsink);
    rv->setKeyValue("open_writes", c2.writes - c1.writes, xsink);
    rv->setKeyValue("open_own_m", (parent ? p : a)->findLocalMethod("m") != nullptr, xsink);
    if (added != q) {
        rv->setKeyValue("m_own_m", added->findLocalMethod("m") != nullptr, xsink);
    }
    rv->setKeyValue("q_error", instantiate_error(*q), xsink);
    rv->setKeyValue("q_m", call_on_unchecked_object(q, "m"), xsink);
    rv->setKeyValue("b_error", instantiate_error(*b), xsink);
    rv->setKeyValue("b_m", call_on_unchecked_object(b, "m"), xsink);
    return rv.release();
}

//! AncestryProbe::lateAbstractAccess(bool published, bool own): \c B inherits \c J privately first, which implements
//! \c m(), and \c A, which gets the later interface \c I with the abstract method \c m(); \c B is published in the
//! gap or finalized without registration (qore#7702, qore#7277)
/** Without \a own, \c m() is declared \c private:internal: the variant of \c J that implements it has the access of
    the abstract declaration in \c B (\c J is not reached publicly), which only a method created in \c B gives it.
    With \a own, \c m() is public and \c B has a method \c m(int) of its own: a call of \c m() from outside \c B
    finds it and skips the private entry of \c J::m() in its inheritance list, so only the public variant that
    \c B::m() would get reaches \c J's.  \c B, not published, gets that variant; published, \c m() stays abstract in
    \c B.  Returns the instantiation error of \c B, whether it has a method \c m() of its own, the value or error of a
    call of \c m() on an object of \c B from outside the class and the change of the counter of the variants that a
    staged resolution left pending (debug builds only)
*/
QoreValue f_late_abstract_access(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    bool published = HARD_QORE_VALUE_BOOL(args, 0);
    bool own = HARD_QORE_VALUE_BOOL(args, 1);
    abstract_staged_counters_t counters = get_abstract_staged_counters();
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    Scenario s;
    QoreClass* iface = s.create("I");
    iface->addAbstractMethod("m", own ? Public : Internal, QCF_NO_FLAGS, bigIntTypeInfo);
    s.add(iface);
    QoreClass* j = s.create("J");
    add_private_data(j);
    j->addMethod("m", j_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    s.add(j);
    QoreClass* a = s.create("A");
    add_private_data(a);
    // B, owned here until it is registered or destroyed, before the classes of the scenario
    QoreClassHolder bh(s.create("B"));
    add_private_data(bh);
    QoreClass* b = bh;
    b->addBaseClass(j, Private, false);
    b->addBaseClass(a, false);
    b->initializeBuiltin();
    if (own) {
        b->addMethod("m", own_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 1, bigIntTypeInfo,
            QORE_PARAM_NO_ARG, "i");
    }
    if (published) {
        s.add(bh.release());
    } else {
        b->finalizeBuiltinWithoutRegistration();
    }
    AbstractStagedCounters c0 = read_abstract_staged_counters(counters);
    a->addBaseClass(iface, false);
    a->initializeBuiltin();
    s.add(a);
    AbstractStagedCounters c1 = read_abstract_staged_counters(counters);
    rv->setKeyValue("b_error", instantiate_error(*b), xsink);
    rv->setKeyValue("b_own_m", b->findLocalMethod("m") != nullptr, xsink);
    rv->setKeyValue("b_m", call_on_unchecked_object(b, "m"), xsink);
    if (counters) {
        rv->setKeyValue("unreached", c1.unreached - c0.unreached, xsink);
    }
    return rv.release();
}

//! AncestryProbe::copyAbstractRace(Program target, code cb, int point): \c B is imported into \a target as
//! \c "AbsB" by \a cb while another thread completes \c A with the later interface \c I (with the abstract method
//! \c m()): the copy waits in the test hook of the copy (\c qore_dbg_set_class_copy_hook()) at the point \a point
//! until \c A is complete (qore#7702): 1 after its initializer list, 2 after it copied the list of ancestors; returns
//! the instantiation errors of \c B and of the copy, or nothing in a release build
QoreValue f_copy_abstract_race(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    class_hook_setter_t setter = reinterpret_cast<class_hook_setter_t>(dlsym(RTLD_DEFAULT,
        "qore_dbg_set_class_copy_hook"));
    if (!setter) {
        return QoreValue();
    }
    ReferenceHolder<QoreProgram> target(get_program(HARD_QORE_VALUE_OBJECT(args, 0), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    HARD_QORE_VALUE_PARAM(cb, const ResolvedCallReferenceNode, args, 1);
    int point = static_cast<int>(HARD_QORE_VALUE_INT(args, 2));
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    // A and the interface in a namespace of no Program, which the other thread registers A in; B in a namespace of the
    // calling Program, to import it
    Scenario s;
    QoreNamespace* ns = getProgram()->getRootNS()->findCreateNamespacePath("AncestryProbeAbstractRace");
    Scenario sb(ns);
    QoreClass* iface = s.create("I");
    iface->addAbstractMethod("m", Public, QCF_NO_FLAGS, bigIntTypeInfo);
    s.add(iface);
    QoreClass* a = s.create("A");
    QoreClass* b = sb.create("B");
    b->addBaseClass(a, false);
    b->initializeBuiltin();
    sb.add(b);

    CopyRaceState r;
    r.target = b;
    r.point = point;
    bool failed = false;
    bool completed = false;
    {
        struct Guard {
            Guard(class_hook_setter_t setter, CopyRaceState& r) : setter(setter), r(r) {
                copy_race = &r;
                setter(copy_race_hook);
            }
            ~Guard() {
                r.set(-1);
                if (worker.joinable()) {
                    worker.join();
                }
                setter(nullptr);
                copy_race = nullptr;
            }
            Guard(const Guard&) = delete;
            Guard& operator=(const Guard&) = delete;
            class_hook_setter_t setter;
            CopyRaceState& r;
            std::thread worker;
        } g(setter, r);
        g.worker = std::thread([&]() {
            try {
                QoreForeignThreadHelper foreign;
                if (!r.wait(1)) {
                    return;
                }
                a->addBaseClass(iface, false);
                a->initializeBuiltin();
                s.add(a);
                completed = true;
                r.set(2);
            } catch (...) {
                failed = true;
                r.set(-1);
            }
        });
        ReferenceHolder<QoreListNode> cb_args(new QoreListNode(autoTypeInfo), xsink);
        cb_args->push(new QoreStringNode(sb.path(b)), xsink);
        ValueHolder v(cb->invoke(*cb_args, xsink), xsink);
    }
    if (*xsink) {
        return QoreValue();
    }
    rv->setKeyValue("worker_failed", failed, xsink);
    rv->setKeyValue("a_complete", completed, xsink);
    rv->setKeyValue("b_error", instantiate_error(*b), xsink);
    const QoreClass* copy = target->findClass("AbsB", xsink);
    if (!copy) {
        if (!*xsink) {
            xsink->raiseException("ANCESTRY-PROBE-ERROR", "class 'AbsB' not found in the target Program");
        }
        return QoreValue();
    }
    rv->setKeyValue("copy_error", instantiate_error(*copy), xsink);
    return rv.release();
}

//! AncestryProbe::lateAbstractStress(list<Program> pgms, int rounds, int iterations): in each round, \c B is
//! published while \c A gets base classes, and one thread for each Program, started together, uses \c B
//! \a iterations times while another thread registers \c A, which got a later interface with an abstract method
//! and a later class that implements another one: a method call on an object of \c B, a copy of \c B resolved with the
//! Program (QoreClass::runtimeResolveAbstractMethods()), the instantiation check and QoreClass::isAbstract()
//! (qore#7702); the method calls are made on an object of \c B made before (the code of \c A does not run while \c A is
//! registered: qore#7703); for ThreadSanitizer, with no test hook (also in a release build); returns the number of
//! failed threads
//! and of rounds in which \c B was not abstract in the end
QoreValue f_late_abstract_stress(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    HARD_QORE_VALUE_PARAM(pl, const QoreListNode, args, 0);
    int64 rounds = HARD_QORE_VALUE_INT(args, 1);
    int64 iterations = HARD_QORE_VALUE_INT(args, 2);
    ProgramListHolder pgms(get_programs(pl, xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    int64 failures = 0;
    int64 bad_rounds = 0;
    int64 bad_calls = 0;
    for (int64 round = 0; round < rounds; ++round) {
        Scenario s;
        QoreClass* iface = s.create("I");
        iface->addAbstractMethod("m", Public, QCF_NO_FLAGS, bigIntTypeInfo);
        s.add(iface);
        QoreClass* iface2 = s.create("I2");
        iface2->addAbstractMethod("n", Public, QCF_NO_FLAGS, bigIntTypeInfo);
        s.add(iface2);
        QoreClass* impl = s.create("Impl");
        add_private_data(impl);
        impl->addMethod("n", abstract_impl, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
        s.add(impl);
        QoreClass* a = s.create("A");
        add_private_data(a);
        a->addBaseClass(iface2, true);
        a->addMethod("av", abstract_impl, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
        QoreClass* b = s.create("B");
        add_private_data(b);
        b->addBaseClass(a, false);
        b->initializeBuiltin();
        b->addMethod("bv", own_value, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
        b->runtimeResolveAbstractMethods();
        s.add(b);
        QoreClass* c = s.create("C");
        c->addBaseClass(b, false);
        c->initializeBuiltin();
        s.add(c);
        // A gets its later base classes and methods (its resolution creates A::n()) before the readers start: what
        // happens to A while a subclass is published is qore#7703; the readers run while A is registered, which
        // completes the abstract methods of B and C
        a->addBaseClass(iface, true);
        a->addBaseClass(impl, false);
        a->initializeBuiltin();
        a->runtimeResolveAbstractMethods();
        // an object of B made before the readers start: the code of A (its constructor, destructor and methods)
        // does not run while A is registered, which writes its flags (the use of a class whose parent class is not
        // complete is qore#7703); the readers call B::bv() on it
        ReferenceHolder<QoreObject> obj(new_object_unchecked(b, xsink), xsink);
        if (*xsink) {
            return QoreValue();
        }
        std::atomic<int64> bad{0};
        std::vector<QoreProgram*> threads = pgms.v;
        // one more participant of run_together() registers A while the readers run
        threads.push_back(nullptr);
        failures += run_together(threads, [&](QoreProgram* pgm) {
            if (!pgm) {
                s.add(a);
                return;
            }
            for (int64 i = 0; i < iterations; ++i) {
                {
                    ExceptionSink xs;
                    QoreExternalProgramContextHelper pch(&xs, pgm);
                    if (xs || call_int(**obj, "bv") != OwnValue) {
                        ++bad;
                    }
                    xs.clear();
                }
                copy_and_resolve(b, pgm);
                copy_and_resolve(c, pgm);
                ReferenceHolder<QoreStringNode> err(instantiate_error(*c), nullptr);
                b->isAbstract();
            }
        });
        bad_calls += bad.load();
        obj->doDelete(xsink);
        obj = nullptr;
        if (*xsink) {
            return QoreValue();
        }
        if (!b->isAbstract() || !c->isAbstract()) {
            ++bad_rounds;
        }
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("failures", failures, xsink);
    rv->setKeyValue("bad_rounds", bad_rounds, xsink);
    rv->setKeyValue("bad_calls", bad_calls, xsink);
    return rv.release();
}
}

static void ancestryprobe_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    module_ns = new QoreNamespace("AncestryProbe");
    module_ns->addBuiltinVariant("gap", f_gap, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo, 1, boolTypeInfo,
        QORE_PARAM_NO_ARG, "virt");
    module_ns->addBuiltinVariant("order", f_order, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo, 1, boolTypeInfo,
        QORE_PARAM_NO_ARG, "gap");
    module_ns->addBuiltinVariant("twoOpenParents", f_two_open_parents, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo);
    module_ns->addBuiltinVariant("rescan", f_rescan, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo);
    module_ns->addBuiltinVariant("deletedSubclass", f_deleted_subclass, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo);
    module_ns->addBuiltinVariant("neverClosed", f_never_closed, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo);
    module_ns->addBuiltinVariant("concurrentReaders", f_concurrent_readers, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashTypeInfo, 1, bigIntTypeInfo, QORE_PARAM_NO_ARG, "n");
    module_ns->addBuiltinVariant("rescanReaders", f_rescan_readers, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo, 1,
        bigIntTypeInfo, QORE_PARAM_NO_ARG, "n");
    module_ns->addBuiltinVariant("rescanPlainReaders", f_rescan_plain_readers, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashTypeInfo, 1, bigIntTypeInfo, QORE_PARAM_NO_ARG, "n");
    module_ns->addBuiltinVariant("rescanDeep", f_rescan_deep, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo);
    module_ns->addBuiltinVariant("gapProgram", f_gap_program, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo, 1,
        codeTypeInfo, QORE_PARAM_NO_ARG, "cb");
    module_ns->addBuiltinVariant("lateReplaced", f_late_replaced, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo, 2,
        objectTypeInfo, QORE_PARAM_NO_ARG, "target", codeTypeInfo, QORE_PARAM_NO_ARG, "cb");
    module_ns->addBuiltinVariant("checkObject", f_check_object, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo, 1,
        objectTypeInfo, QORE_PARAM_NO_ARG, "o");
    module_ns->addBuiltinVariant("copyFault", f_copy_fault, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashOrNothingTypeInfo,
        6, objectTypeInfo, QORE_PARAM_NO_ARG, "target", objectTypeInfo, QORE_PARAM_NO_ARG, "source", stringTypeInfo,
        QORE_PARAM_NO_ARG, "path", stringOrNothingTypeInfo, QORE_PARAM_NO_ARG, "new_name", boolTypeInfo,
        QORE_PARAM_NO_ARG, "inject", bigIntTypeInfo, QORE_PARAM_NO_ARG, "step");
    module_ns->addBuiltinVariant("copyFaultGap", f_copy_fault_gap, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo, 2, objectTypeInfo, QORE_PARAM_NO_ARG, "target", bigIntTypeInfo, QORE_PARAM_NO_ARG,
        "step");
    module_ns->addBuiltinVariant("staticVarCopy", f_static_var_copy, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo, 6, objectTypeInfo, QORE_PARAM_NO_ARG, "target", objectTypeInfo, QORE_PARAM_NO_ARG,
        "source", stringTypeInfo, QORE_PARAM_NO_ARG, "path", stringTypeInfo, QORE_PARAM_NO_ARG, "var",
        anyTypeInfo, QORE_PARAM_NO_ARG, "value", bigIntTypeInfo, QORE_PARAM_NO_ARG, "step");
    module_ns->addBuiltinVariant("staticVarInit", f_static_var_init, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo, 5, objectTypeInfo, QORE_PARAM_NO_ARG, "target", objectTypeInfo, QORE_PARAM_NO_ARG,
        "source", stringTypeInfo, QORE_PARAM_NO_ARG, "path", stringTypeInfo, QORE_PARAM_NO_ARG, "var",
        stringTypeInfo, QORE_PARAM_NO_ARG, "func");
    module_ns->addBuiltinVariant("staticVarWaitArm", f_static_var_wait_arm, QCF_NO_FLAGS, QDOM_DEFAULT,
        boolOrNothingTypeInfo, 5, objectTypeInfo, QORE_PARAM_NO_ARG, "pgm", stringTypeInfo, QORE_PARAM_NO_ARG, "path",
        listTypeInfo, QORE_PARAM_NO_ARG, "vars", boolTypeInfo, QORE_PARAM_NO_ARG, "barrier", bigIntTypeInfo,
        QoreSimpleValue(QoreValue(static_cast<int64>(1))), "waiters");
    module_ns->addBuiltinVariant("staticVarFailNextCopies", f_static_var_fail_next_copies, QCF_NO_FLAGS, QDOM_DEFAULT,
        boolOrNothingTypeInfo, 1, bigIntTypeInfo, QORE_PARAM_NO_ARG, "count");
    module_ns->addBuiltinVariant("staticVarWaitDisarm", f_static_var_wait_disarm, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo);
    module_ns->addBuiltinVariant("importReleasedFault", f_import_released_fault, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo, 4, objectTypeInfo, QORE_PARAM_NO_ARG, "target", objectTypeInfo, QORE_PARAM_NO_ARG,
        "source", stringTypeInfo, QORE_PARAM_NO_ARG, "path", bigIntTypeInfo, QORE_PARAM_NO_ARG, "step");
    module_ns->addBuiltinVariant("copyListFault", f_copy_list_fault, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo, 4, objectTypeInfo, QORE_PARAM_NO_ARG, "source", stringOrNothingTypeInfo,
        QORE_PARAM_NO_ARG, "ns_path", bigIntTypeInfo, QORE_PARAM_NO_ARG, "mode", bigIntTypeInfo, QORE_PARAM_NO_ARG,
        "step");
    module_ns->addBuiltinVariant("copyResolve", f_copy_resolve, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashOrNothingTypeInfo);
    module_ns->addBuiltinVariant("lateMembers", f_late_members, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo, 1,
        boolTypeInfo, QORE_PARAM_NO_ARG, "virt");
    module_ns->addBuiltinVariant("lateAbstract", f_late_abstract, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo, 1,
        stringTypeInfo, QORE_PARAM_NO_ARG, "mode");
    module_ns->addBuiltinVariant("memberReaders", f_member_readers, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo, 1,
        bigIntTypeInfo, QORE_PARAM_NO_ARG, "n");
    module_ns->addBuiltinVariant("openIntermediate", f_open_intermediate, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashTypeInfo, 1, boolTypeInfo, QORE_PARAM_NO_ARG, "a_first");
    module_ns->addBuiltinVariant("twoOpenParentsMembers", f_two_open_parents_members, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashTypeInfo, 1, boolTypeInfo, QORE_PARAM_NO_ARG, "a1_first");
    module_ns->addBuiltinVariant("contextStorageRace", f_context_storage_race, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo);
    module_ns->addBuiltinVariant("abandonedParent", f_abandoned_parent, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo);
    module_ns->addBuiltinVariant("lateAccessor", f_late_accessor, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo);
    module_ns->addBuiltinVariant("gapObject", f_gap_object, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo);
    module_ns->addBuiltinVariant("hiddenMember", f_hidden_member, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo, 1, stringTypeInfo, QORE_PARAM_NO_ARG, "mode");
    module_ns->addBuiltinVariant("retiredCopy", f_retired_copy, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashOrNothingTypeInfo,
        1, codeTypeInfo, QORE_PARAM_NO_ARG, "cb");
    module_ns->addBuiltinVariant("copyAccessorRace", f_copy_accessor_race, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo, 3, objectTypeInfo, QORE_PARAM_NO_ARG, "target", codeTypeInfo, QORE_PARAM_NO_ARG,
        "cb", bigIntTypeInfo, QORE_PARAM_NO_ARG, "point");
    module_ns->addBuiltinVariant("copyInGap", f_copy_in_gap, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo, 3,
        objectTypeInfo, QORE_PARAM_NO_ARG, "target", codeTypeInfo, QORE_PARAM_NO_ARG, "cb", boolTypeInfo,
        QORE_PARAM_NO_ARG, "abstract");
    module_ns->addBuiltinVariant("abstractResolveWait", f_abstract_resolve_wait, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo, 2, objectTypeInfo, QORE_PARAM_NO_ARG, "p1", objectTypeInfo, QORE_PARAM_NO_ARG,
        "p2");
    module_ns->addBuiltinVariant("abstractResolveOnce", f_abstract_resolve_once, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo, 2, listTypeInfo, QORE_PARAM_NO_ARG, "pgms", bigIntTypeInfo, QORE_PARAM_NO_ARG,
        "calls");
    module_ns->addBuiltinVariant("abstractResolveConcurrent", f_abstract_resolve_concurrent, QCF_NO_FLAGS,
        QDOM_DEFAULT, autoHashTypeInfo, 1, listTypeInfo, QORE_PARAM_NO_ARG, "pgms");
    module_ns->addBuiltinVariant("abstractResolveParentLater", f_abstract_resolve_parent_later, QCF_NO_FLAGS,
        QDOM_DEFAULT, autoHashOrNothingTypeInfo, 1, objectTypeInfo, QORE_PARAM_NO_ARG, "pgm");
    module_ns->addBuiltinVariant("abstractResolveChain", f_abstract_resolve_chain, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashTypeInfo, 3, objectTypeInfo, QORE_PARAM_NO_ARG, "pgm", stringTypeInfo, QORE_PARAM_NO_ARG, "shape",
        boolTypeInfo, QORE_PARAM_NO_ARG, "publish_first");
    module_ns->addBuiltinVariant("abstractResolveBaseLater", f_abstract_resolve_base_later, QCF_NO_FLAGS,
        QDOM_DEFAULT, autoHashTypeInfo, 1, objectTypeInfo, QORE_PARAM_NO_ARG, "pgm");
    module_ns->addBuiltinVariant("abstractResolveRelaxed", f_abstract_resolve_relaxed, QCF_NO_FLAGS,
        QDOM_DEFAULT, autoHashTypeInfo, 1, objectTypeInfo, QORE_PARAM_NO_ARG, "pgm");
    module_ns->addBuiltinVariant("abstractResolveFault", f_abstract_resolve_fault, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo, 3, bigIntTypeInfo, QORE_PARAM_NO_ARG, "step", boolTypeInfo, QORE_PARAM_NO_ARG,
        "own", boolTypeInfo, QORE_PARAM_NO_ARG, "retry");
    module_ns->addBuiltinVariant("abstractResolveAddSystemWait", f_abstract_resolve_add_system_wait, QCF_NO_FLAGS,
        QDOM_DEFAULT, autoHashOrNothingTypeInfo, 2, objectTypeInfo, QORE_PARAM_NO_ARG, "p1", objectTypeInfo,
        QORE_PARAM_NO_ARG, "p2");
    module_ns->addBuiltinVariant("abstractResolveAddSystemConcurrent", f_abstract_resolve_add_system_concurrent,
        QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo, 2, listTypeInfo, QORE_PARAM_NO_ARG, "pgms", bigIntTypeInfo,
        QORE_PARAM_NO_ARG, "calls");
    module_ns->addBuiltinVariant("classNamespaceRace", f_class_namespace_race, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo, 1, bigIntTypeInfo, QORE_PARAM_NO_ARG, "point");
    module_ns->addBuiltinVariant("classNamespaceEntered", f_class_namespace_entered, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo);
    module_ns->addBuiltinVariant("classNamespaceMethodCall", f_class_namespace_method_call, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo);
    module_ns->addBuiltinVariant("classNamespaceWriterWait", f_class_namespace_writer_wait, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo);
    module_ns->addBuiltinVariant("classNamespaceConcurrent", f_class_namespace_concurrent, QCF_NO_FLAGS,
        QDOM_DEFAULT, autoHashTypeInfo, 3, bigIntTypeInfo, QORE_PARAM_NO_ARG, "threads", bigIntTypeInfo,
        QORE_PARAM_NO_ARG, "rounds", bigIntTypeInfo, QORE_PARAM_NO_ARG, "reads");
    module_ns->addBuiltinVariant("memberMapFaults", f_member_map_faults, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo);
    module_ns->addBuiltinVariant("openAccessorFault", f_open_accessor_fault, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo);
    module_ns->addBuiltinVariant("lateAccessorFault", f_late_accessor_fault, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo);
    module_ns->addBuiltinVariant("lateAbstractCases", f_late_abstract_cases, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashTypeInfo, 4, stringTypeInfo, QORE_PARAM_NO_ARG, "shape", boolTypeInfo, QORE_PARAM_NO_ARG, "published",
        boolTypeInfo, QORE_PARAM_NO_ARG, "local", boolTypeInfo, QORE_PARAM_NO_ARG, "sub");
    module_ns->addBuiltinVariant("linkCircular", f_link_circular, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo);
    module_ns->addBuiltinVariant("linkImportCopy", f_link_import_copy, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo, 6, objectTypeInfo, QORE_PARAM_NO_ARG, "target", codeTypeInfo,
        QORE_PARAM_NO_ARG, "import", codeTypeInfo, QORE_PARAM_NO_ARG, "release", boolTypeInfo,
        QORE_PARAM_NO_ARG, "copy_first", boolTypeInfo, QORE_PARAM_NO_ARG, "diamond", boolTypeInfo,
        QORE_PARAM_NO_ARG, "user_x");
    module_ns->addBuiltinVariant("parentReleasedCompleted", f_parent_released_completed, QCF_NO_FLAGS,
        QDOM_DEFAULT, autoHashTypeInfo);
    module_ns->addBuiltinVariant("abstractPublishWait", f_abstract_publish_wait, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo);
    module_ns->addBuiltinVariant("abstractParentDropped", f_abstract_parent_dropped, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashTypeInfo);
    module_ns->addBuiltinVariant("abstractCompleteWait", f_abstract_complete_wait, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo, 1, objectTypeInfo, QORE_PARAM_NO_ARG, "pgm");
    module_ns->addBuiltinVariant("abstractStagedIdempotent", f_abstract_staged_idempotent, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo, 2, objectTypeInfo, QORE_PARAM_NO_ARG, "pgm", bigIntTypeInfo, QORE_PARAM_NO_ARG,
        "calls");
    module_ns->addBuiltinVariant("abstractResolveShared", f_abstract_resolve_shared, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo, 1, boolTypeInfo, QORE_PARAM_NO_ARG, "deferred");
    module_ns->addBuiltinVariant("abstractBaseLaterShared", f_abstract_base_later_shared, QCF_NO_FLAGS,
        QDOM_DEFAULT, autoHashOrNothingTypeInfo, 1, bigIntTypeInfo, QORE_PARAM_NO_ARG, "mode");
    module_ns->addBuiltinVariant("lateAbstractAccess", f_late_abstract_access, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashTypeInfo, 2, boolTypeInfo, QORE_PARAM_NO_ARG, "published", boolTypeInfo, QORE_PARAM_NO_ARG, "own");
    module_ns->addBuiltinVariant("copyAbstractRace", f_copy_abstract_race, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo, 3, objectTypeInfo, QORE_PARAM_NO_ARG, "target", codeTypeInfo, QORE_PARAM_NO_ARG,
        "cb", bigIntTypeInfo, QORE_PARAM_NO_ARG, "point");
    module_ns->addBuiltinVariant("lateAbstractStress", f_late_abstract_stress, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashTypeInfo, 3, listTypeInfo, QORE_PARAM_NO_ARG, "pgms", bigIntTypeInfo, QORE_PARAM_NO_ARG, "rounds",
        bigIntTypeInfo, QORE_PARAM_NO_ARG, "iterations");
}

static void ancestryprobe_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    qns->addNamespace(module_ns->copy());
}

static void ancestryprobe_module_delete() {
    delete module_ns;
    module_ns = nullptr;
}

extern "C" DLLEXPORT void ancestryprobe_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "ancestryprobe";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "test module that creates builtin classes at run time while their parent classes get base classes";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = ancestryprobe_module_init;
    mod_info.ns_init = ancestryprobe_module_ns_init;
    mod_info.del = ancestryprobe_module_delete;
    mod_info.license = QL_MIT;
}
