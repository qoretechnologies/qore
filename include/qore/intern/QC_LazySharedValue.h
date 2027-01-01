/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
  QC_LazySharedValue.h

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

  Note that the Qore library is released under a choice of three open-source
  licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
  information.
*/

#ifndef _QORE_CLASS_LAZYSHAREDVALUE_H
#define _QORE_CLASS_LAZYSHAREDVALUE_H

#include <qore/AbstractPrivateData.h>
#include <qore/QoreThreadLock.h>
#include <qore/QoreCondition.h>

#include "qore/intern/QoreForkHandlers.h"

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <string>
#include <vector>

class QoreSandboxContext;
class qore_object_private;

DLLLOCAL extern qore_classid_t CID_LAZYSHAREDVALUE;
DLLLOCAL extern QoreClass* QC_LAZYSHAREDVALUE;
DLLLOCAL extern qore_classid_t CID_LAZYSHAREDMAP;
DLLLOCAL extern QoreClass* QC_LAZYSHAREDMAP;

DLLLOCAL QoreClass* initLazySharedValueClass(QoreNamespace& ns);

//! the values that the private data of a LazySharedValue or LazySharedMap holds, for the value-aware registration
//! checks (qore#7745)
DLLLOCAL QoreListNode* qore_lazy_shared_check_values(AbstractPrivateData* pd);
DLLLOCAL QoreClass* initLazySharedMapClass(QoreNamespace& ns);

#ifdef DEBUG
//! Waits until the thread waits for a lazy shared value that another thread builds; returns false on timeout (DEBUG
//! builds only, for the tests of the cycle check of the waits; qore#7684)
DLLLOCAL bool qore_lazy_shared_dbg_wait_waiting(int tid, int64 timeout_ms);
#endif

//! The build state of one value of a LazySharedValue or of one key of a LazySharedMap (qore#7684)
/** The state and the value are changed with the lock of the object that holds the entry; the TID of the thread that
    builds the value is also read without it, by the cycle check of the waits of other threads
*/
struct QoreLazySharedEntry {
    //! the TID of the thread that builds the value, or 0
    std::atomic<int> builder_tid{0};
    //! the process in which the value is being built: a build of another process (before a fork) is not one of this
    //! process
    QoreProcessIdentity builder_process;
    //! true once the value is published
    bool built = false;
    //! the value once it is published
    QoreValue value;
    //! the key of the entry of a LazySharedMap (UTF-8), for the removal of a failed build
    std::string key;
};

//! A failed build of a process-shared value: its exception is raised again, without another build, for the code that a
//! sandbox governs until the pause ends (qore#7002)
struct QoreLazySharedFailure {
    //! the error code and the description of the exception
    std::string err;
    std::string desc;
    //! when the pause ends
    std::chrono::steady_clock::time_point until;
    //! the length of the pause; it doubles with every failure that follows until the value is built
    std::chrono::milliseconds pause{0};
};

//! The private data shared by LazySharedValue and LazySharedMap: the builder, its trusted build capability, the lock
//! and the condition of the builds (qore#7684)
class QoreLazySharedBase : public AbstractScannablePrivateData {
public:
    //! Creates the object; raises SANDBOX-CAPABILITY-ERROR if the builder is a bound callback or a capability
    /** The object is process-shared if the creating code may create a trusted build of the builder (see
        SandboxManager::createTrustedBuildCall()): its value is built as trusted code; otherwise it is private: its
        value is built as a call of the builder, in the context of the code that created it (qore#7684)
    */
    /** @param require_shared if true, raises SANDBOX-CAPABILITY-ERROR instead of creating a private object
    */
    DLLLOCAL QoreLazySharedBase(const ResolvedCallReferenceNode* builder, bool require_shared, ExceptionSink* xsink);

    DLLLOCAL virtual void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            cleanup(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual void deref() override {
        ExceptionSink xsink;
        deref(&xsink);
    }

    //! true if the object was created
    DLLLOCAL operator bool() const {
        return initialized;
    }

    //! true if the value is built as trusted code for every caller, false for a private value
    DLLLOCAL bool isProcessShared() const {
        return process_shared;
    }

    //! Attaches the owning QoreObject so the garbage collector scans the builder and published values
    DLLLOCAL void attachScanHolder(QoreObject& self, qore_classid_t cid);

    //! Detaches the owning QoreObject when the object is destroyed
    DLLLOCAL void detachScanHolder();

    //! Reports the builder and published values to the garbage collector without blocking on builds
    DLLLOCAL virtual bool scanValues(QorePrivateDataScanner& scanner) override;

    //! returns a new list of the builder and the published values, referenced, or nullptr for lack of memory
    //! (qore#7745)
    /** Taken under the lock of the build state, which no thread holds while it runs a builder or waits
    */
    DLLLOCAL QoreListNode* getValuesForCheck() const;

protected:
    //! the builder, run directly when the trusted build barrier would hide nothing of the caller
    ResolvedCallReferenceNode* builder = nullptr;
    //! the builder as a trusted build capability (SandboxManager::createTrustedBuildCall()); nullptr for a private
    //! value
    ResolvedCallReferenceNode* build_cap = nullptr;
    //! true if the object was constructed successfully
    bool initialized = false;
    //! true if the object is process-shared (fixed at construction; stays true after build_cap is released)
    bool process_shared = false;
    //! the owning object registered for garbage-collector scanning (weak tRef), or nullptr
    qore_object_private* scan_holder = nullptr;
    //! the class ID registered with QoreObject::addPrivateDataScan()
    qore_classid_t scan_cid = 0;
    //! the trusting sandboxes that governed the code that created a process-shared value (referenced), or nullptr
    /** The build is detached from them (QoreSandboxDetachHelper): what the builder creates does not record them, so
        that the published value does not bring their interrupts and limits to every caller (qore#7745); nullptr if no
        sandbox governed the creating code, or one with an isolation domain did (nothing is detached then)
    */
    QoreSandboxContext* detach_ctx = nullptr;
    //! the sandboxes whose detached creations the process-shared commit freezes when code that a sandbox
    //! governs is behind the value (deep_publish; qore#8574), referenced, or nullptr
    /** The sandboxes that governed the creating code (detach_ctx) if such code created the value, otherwise those that
        the builder's provenance records, otherwise those that govern the code of the sandboxed Program whose code the
        builder runs; only the objects that they created detached are frozen, and those that another tenant's sandbox
        created are only registered.  nullptr if none is known (no detached build, a Program that only its flag
        sandboxes, or a failed allocation): then a commit whose value holds a detached object of a selected class is
        refused (fails closed; see QoreSandboxCreatorMatcher)
    */
    QoreSandboxContext* publisher_ctx = nullptr;
    //! true if code that a sandbox governs created a process-shared value: the value is checked in depth when it is
    //! published (members, captured values, builtin private data), also when the build is not detached (qore#7745);
    //! also for a builder whose provenance records a sandbox or whose code is of a sandboxed Program (qore#7838)
    bool deep_publish = false;
    //! the IDs of the classes whose objects the process-shared commit of the value freezes
    //! (LazySharedValue::setPublicationClasses(); qore#6945); set with the lock held while no build runs, so a build
    //! reads it without the lock
    std::vector<qore_classid_t> publication_cids;
    //! true once the publication classes are set: they are set only once (qore#6945)
    bool publication_set = false;
    //! true if code that no sandbox governs created a process-shared value: then only such code sets its publication
    //! classes (qore#6945)
    bool created_by_host = false;
    //! true if code that a sandbox governs created a process-shared value: then only the code of the Program that
    //! created it (creator_pgm_id) sets its publication classes (qore#6945)
    bool created_by_sandboxed = false;
    //! the ID of the Program whose code created a process-shared value, if created_by_sandboxed
    qore_program_id_t creator_pgm_id = 0;
    //! the lock of the build state
    mutable QoreThreadLock l;
    //! signaled when a build ends
    QoreCondition cond;

    DLLLOCAL virtual ~QoreLazySharedBase() {
    }

    //! Releases the values and the builder when the object is destroyed
    DLLLOCAL virtual void cleanup(ExceptionSink* xsink);

    //! Adds the published values to \a l, referenced; called with the lock held (qore#7745)
    DLLLOCAL virtual void addValuesForCheck(QoreListNode& l) const = 0;

    //! Reports the published values to the garbage collector; called with the lock held
    DLLLOCAL virtual bool scanValuesLocked(QorePrivateDataScanner& scanner) const = 0;

    //! Called with the lock held when a build succeeds; returns true if \a entry is still active in the container
    DLLLOCAL virtual bool isEntryActiveLocked(const std::shared_ptr<QoreLazySharedEntry>& entry) const = 0;

    //! Called with the lock held when a build succeeds; returns true if builder and build_cap can now be released
    DLLLOCAL virtual bool shouldReleaseBuilderLocked() = 0;

    //! Returns the value of \a entry, building it on this thread or waiting for the thread that builds it
    /** Called with the lock held; the lock is held again when it returns.

        @param entry the entry of the value
        @param args the arguments of the builder
        @param timeout_ms the most to wait for another thread's build, 0 for no limit
        @param what what is built, for exceptions
        @param rv set to the referenced built value when returning 1
        @param released_builder set to the builder to deref outside the lock if it can now be released
        @param released_build_cap set to the build capability to deref outside the lock if it can now be released
        @param xsink for exceptions

        @return 1 with \a rv set if the value is built, 0 if the thread that built the value failed and the caller must
        look up the entry again, -1 if an exception was raised
    */
    DLLLOCAL int getIntern(SafeLocker& sl, const std::shared_ptr<QoreLazySharedEntry>& entry, const QoreListNode* args,
            int64 timeout_ms, const char* what, QoreValue& rv,
            ResolvedCallReferenceNode*& released_builder, ResolvedCallReferenceNode*& released_build_cap,
            ExceptionSink* xsink);

    //! Called with the lock held when the build of \a entry failed, before the waiters are woken
    DLLLOCAL virtual void buildFailed(const std::shared_ptr<QoreLazySharedEntry>& entry) = 0;

private:
    //! the pause after the first failure of a build, and the longest one
    static constexpr std::chrono::milliseconds MIN_PAUSE{1000};
    static constexpr std::chrono::milliseconds MAX_PAUSE{10000};
    //! the most failures kept: the callers of a map can give any key
    static constexpr size_t MAX_FAILURES = 256;
    //! the most bytes kept of a key (of a longer one, its digest is kept), an error code and a description: the memory
    //! belongs to no sandbox
    static constexpr size_t MAX_FAILURE_KEY = 64;
    static constexpr size_t MAX_FAILURE_ERR = 128;
    static constexpr size_t MAX_FAILURE_DESC = 1024;

    //! the last failed builds of values that are not built, by the key that getFailureKey() gives (empty
    //! for a LazySharedValue), only for a process-shared object (qore#7002)
    std::map<std::string, QoreLazySharedFailure> failures;

    //! Returns the key itself, or the digest of a long one; false if there is none, and nothing is kept for the key
    DLLLOCAL static bool getFailureKey(const std::string& key, std::string& rv);

    //! Removes the failure of a key whose value is built; the lock is held
    DLLLOCAL void removeFailure(const std::string& key);

    //! Keeps the failure of the build of the key, unless it can be one of the calling code only; the lock is held
    DLLLOCAL void keepFailure(const std::string& key, ExceptionSink* xsink);

    //! Raises the exception of the failed build of the key again if its pause has not ended; the lock is held
    /** @return true if the exception was raised
    */
    DLLLOCAL bool raiseKeptFailure(const std::string& key, ExceptionSink* xsink) const;
};

//! The private data of a LazySharedValue
class QoreLazySharedValue : public QoreLazySharedBase {
public:
    DLLLOCAL QoreLazySharedValue(const ResolvedCallReferenceNode* builder, bool require_shared, ExceptionSink* xsink)
            : QoreLazySharedBase(builder, require_shared, xsink) {
        // allocated after the base constructor, whose references only cleanup() releases: a failed allocation is
        // raised, and the caller releases the object with deref(), which runs cleanup() (a throw from here would run
        // only the destructor, which releases none of them)
        try {
            entry = std::make_shared<QoreLazySharedEntry>();
        } catch (std::bad_alloc&) {
            xsink->outOfMemory();
        }
    }

    // process-wide registry getter (qore#8245)
    //! Returns the value, building it the first time
    DLLLOCAL QoreValue get(int64 timeout_ms, ExceptionSink* xsink) {
        // the published value is read without the lock
        if (built.load(std::memory_order_acquire)) [[likely]] {
            return entry->value.refSelf();
        }
        return getSlow(timeout_ms, xsink);
    }

    //! Returns true if the value is built
    DLLLOCAL bool isBuilt() const {
        return built.load(std::memory_order_acquire);
    }

    //! Sets the classes whose objects the process-shared commit of the value freezes (qore#6945)
    /** Raises LAZYSHAREDVALUE-PUBLICATION-ERROR if the value is built or being built; \a cids is moved
    */
    DLLLOCAL int setPublicationClasses(std::vector<qore_classid_t>& cids, ExceptionSink* xsink);

protected:
    //! the entry of the value
    std::shared_ptr<QoreLazySharedEntry> entry;

    DLLLOCAL void addValuesForCheck(QoreListNode& l) const override {
        if (entry->built) {
            l.push(entry->value.refSelf(), nullptr);
        }
    }

    DLLLOCAL bool scanValuesLocked(QorePrivateDataScanner& scanner) const override {
        return entry && entry->built && scanner.scan(entry->value);
    }

    DLLLOCAL bool isEntryActiveLocked(const std::shared_ptr<QoreLazySharedEntry>&) const override {
        return true;
    }

    DLLLOCAL bool shouldReleaseBuilderLocked() override {
        return true;
    }
    //! set once the value is published
    std::atomic<bool> built{false};

    DLLLOCAL QoreValue getSlow(int64 timeout_ms, ExceptionSink* xsink);

    DLLLOCAL virtual void buildFailed(const std::shared_ptr<QoreLazySharedEntry>& entry) override {
    }

    DLLLOCAL virtual void cleanup(ExceptionSink* xsink) override;
};

//! The private data of a LazySharedMap
class QoreLazySharedMap : public QoreLazySharedBase {
public:
    DLLLOCAL QoreLazySharedMap(const ResolvedCallReferenceNode* builder, int64 max_size, bool require_shared,
            ExceptionSink* xsink) : QoreLazySharedBase(builder, require_shared, xsink), max_size(max_size) {
    }

    //! Returns the value of the key, building it the first time
    DLLLOCAL QoreValue get(const QoreStringNode* key, int64 timeout_ms, ExceptionSink* xsink);

    //! Returns true if the value of the key is built
    DLLLOCAL bool isBuilt(const QoreStringNode* key, ExceptionSink* xsink) const;

    //! Returns the number of entries (built, or being built)
    DLLLOCAL int64 size() const;

protected:
    //! the entries by key (UTF-8)
    std::map<std::string, std::shared_ptr<QoreLazySharedEntry>> entries;

    DLLLOCAL void addValuesForCheck(QoreListNode& l) const override {
        for (const auto& i : entries) {
            if (i.second->built) {
                l.push(i.second->value.refSelf(), nullptr);
            }
        }
    }

    DLLLOCAL bool scanValuesLocked(QorePrivateDataScanner& scanner) const override {
        for (const auto& i : entries) {
            if (i.second->built && scanner.scan(i.second->value)) {
                return true;
            }
        }
        return false;
    }

    DLLLOCAL bool isEntryActiveLocked(const std::shared_ptr<QoreLazySharedEntry>& entry) const override {
        auto i = entries.find(entry->key);
        return i != entries.end() && i->second == entry;
    }

    DLLLOCAL bool shouldReleaseBuilderLocked() override {
        if (max_size <= 0 || static_cast<int64>(entries.size()) < max_size) {
            return false;
        }
        int64 built_in_map = 0;
        for (const auto& i : entries) {
            if (i.second->built) {
                ++built_in_map;
            }
        }
        return built_in_map >= max_size;
    }

    //! the most entries, 0 for no limit
    int64 max_size;

    DLLLOCAL virtual void buildFailed(const std::shared_ptr<QoreLazySharedEntry>& entry) override;

    DLLLOCAL virtual void cleanup(ExceptionSink* xsink) override;
};

#endif // _QORE_CLASS_LAZYSHAREDVALUE_H
