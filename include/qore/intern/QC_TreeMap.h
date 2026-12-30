/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_TreeMap.h

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_QC_TREEMAP_H
#define _QORE_QC_TREEMAP_H

#include <qore/Qore.h>
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/QoreSandboxMemory.h"

#include <map>
#include <mutex>
#include <string>

// forward declarations for DGC support
class RObject;
class RSetHelper;

DLLEXPORT extern qore_classid_t CID_TREEMAP;
DLLLOCAL extern QoreClass* QC_TREEMAP;

DLLLOCAL QoreClass* initTreeMapClass(QoreNamespace& ns);

static inline bool isPathEnd(char c) {
    return c == '/' || c == '?';
}

static inline size_t getFirstPathSegmentLength(const std::string& path) {
    size_t prefixLen = path.find_first_of("/?");
    return prefixLen == std::string::npos ? path.length() : prefixLen;
}

static inline bool isPrefix(const std::string& prefix, const std::string& str) {
    return str.length() >= prefix.length() && !str.compare(0, prefix.length(), prefix);
}

static inline bool isPathPrefix(const std::string& prefix, const std::string& path) {
    return isPrefix(prefix, path) && (path.length() == prefix.length() || isPathEnd(path[prefix.length()]));
}

class TreeMapData : public AbstractPrivateData {
public:
    DLLLOCAL TreeMapData() {
        // no code runs with the lock held, so no thread holds it while it calls fork() (qore#10075)
        qore_rwlock_ops(rwl).setInternal(true);
    }

    // called from destructor - does not call decScanPrivateData (object being destroyed)
    DLLLOCAL void destructor(ExceptionSink* xsink);

    // override deref to ensure destructor is called when reference count drops to 0
    DLLLOCAL virtual void deref(ExceptionSink* xsink) {
        if (ROdereference()) {
            destructor(xsink);
            delete this;
        }
    }

    DLLLOCAL void put(QoreObject* self, const QoreStringNode* key, const QoreValue value, ExceptionSink* xsink);

    // DGC support - scans stored values for circular references
    DLLLOCAL bool scanMembers(RObject& obj, RSetHelper& rsh);

    //! Returns a referenced list of all values currently stored in the map, for sandbox value checks (qore#6948)
    DLLLOCAL QoreListNode* getValuesForCheck() const {
        ExceptionSink xs;
        ON_BLOCK_EXIT_OBJ(xs, &ExceptionSink::clear);
        QoreAutoRWReadLocker al(rwl);
        try {
            ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), &xs);
            for (const auto& i : data) {
                rv->push(i.second.refSelf(), nullptr);
            }
            return rv.release();
        } catch (std::bad_alloc&) {
            return nullptr;
        }
    }

    // return value must be dereferenced by the caller
    DLLLOCAL QoreValue get(const QoreStringNode* key, const ReferenceNode* unmatched, ExceptionSink* xsink) const {
        TempEncodingHelper keyStr(key, QCS_DEFAULT, xsink);
        if (!keyStr) {
            return QoreValue();
        }
        // a path with a NUL character cannot be a key of the map
        if (QoreHashNode::checkKey(keyStr->c_str(), keyStr->size(), xsink)) {
            return QoreValue();
        }

        // the reference is assigned after the lock is released: the assignment can release the value that the lvalue
        // held, whose destructor can use the map or call fork()
        ValueHolder rv(xsink);
        ValueHolder rest(xsink);
        {
            QoreAutoRWReadLocker al(rwl);
            std::string path(keyStr->c_str());

            Map::const_iterator b = data.begin();
            Map::const_iterator it = data.upper_bound(path);

            size_t prefixLen = getFirstPathSegmentLength(path);
            while (it != b && !(--it)->first.compare(0, prefixLen, path, 0, prefixLen)) {
                if (isPathPrefix(it->first, path)) {
                    if (unmatched) {
                        size_t l = it->first.length();
                        if (isPathEnd(path[l])) {
                            l++;
                        }
                        rest = key->substr(l, xsink);
                        if (*xsink) {
                            return QoreValue();
                        }
                    }
                    rv = it->second.refSelf();
                    break;
                }
            }
        }
        if (unmatched) {
            QoreTypeSafeReferenceHelper ref(unmatched, xsink);
            if (!ref || ref.assign(rest.release())) {
                return QoreValue();
            }
        }
        return rv.release();
    }

    //! returns a hash of all the values, typed with \a valueTypeInfo, the type of the values; nullptr if there are none
    DLLLOCAL QoreHashNode* getAll(const QoreTypeInfo* valueTypeInfo) const;

    // return value must be dereferenced
    DLLLOCAL QoreValue take(QoreObject* self, const QoreStringNode* key, ExceptionSink* xsink);

#ifdef DEBUG
    //! returns the lock of the map (used by unit tests)
    DLLLOCAL QoreRWLock& dbgGetRWLock() {
        return rwl;
    }
#endif

private:
    typedef std::map<std::string, QoreValue> Map;
    //! changed only with rwl's write lock and the lock of qore_cache_stripe_lock() for this map held, in this order, so
    //! that a child of fork() gets it complete (qore#10075)
    Map data;
    mutable QoreRWLock rwl;
    //! the sandbox memory charge of the entries, changed under the write lock, and the bytes that they use
    /** As for a hash, the call that adds an entry to a map without a charge pays for all of it
    */
    QoreSandboxChargeRecord sb;
    size_t sb_bytes = 0;

    //! Returns the bytes that an entry of the map uses: an estimate, the same when it is added and when it is removed
    DLLLOCAL static size_t getEntryBytes(const std::string& key) {
        // the entry with the links of the tree, and the text of a key that is not stored in the string itself
        return sizeof(Map::value_type) + 4 * sizeof(void*)
            + (key.size() < sizeof(std::string) / 2 ? 0 : key.size() + 1);
    }

    // issue #5028: maintain a count of all scanable objects in the treemap for DGC
    /* While the count is not zero, the TreeMap object's private data scan count includes the map.  The object's
       count is changed under the map's write lock, in the same critical section as the transition of this count
       that requires it: changed after the lock is released, a take could decrement it before the put that made
       this count non-zero has incremented it.  This orders the map's lock before the object's rlck, which is safe
       because rlck is a leaf lock: no code acquires a TreeMap lock while holding it, and the collector only ever
       tries the map's lock (see scanMembers()).
    */
    int scan_count = 0;
};

DLLLOCAL QoreListNode* qore_treemap_check_values(AbstractPrivateData* pd);

#endif
