/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    ThreadClosureVariableStack.h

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

#ifndef _QORE_INTERN_THREADCLOSUREVARIABLESTACK_H
#define _QORE_INTERN_THREADCLOSUREVARIABLESTACK_H

#include <utility>
#include <vector>

//! Stack entry for closure variables, storing both the pointer and per-entry declaration order (issue #5168)
/** The declaration order is stored per-stack-entry rather than on the shared ClosureVarValue object
    because ClosureVarValue objects can be shared across multiple threads and pushed multiple times.
    Storing the order on the shared object would cause race conditions and incorrect destruction ordering.
*/
struct ClosureStackEntry {
    ClosureVarValue* cvv;
    uint64_t decl_order;
    //! true for the entry of the frame that created the variable; see ClosureVarValue::frameExclusive()
    bool owner;

    DLLLOCAL ClosureStackEntry() : cvv(nullptr), decl_order(0), owner(false) {
    }

    DLLLOCAL ClosureStackEntry(ClosureVarValue* c, uint64_t order, bool n_owner) : cvv(c), decl_order(order),
            owner(n_owner) {
    }

    //! Returns true if this entry is a frame boundary marker
    DLLLOCAL bool isFrameBoundary() const {
        return cvv == nullptr;
    }
};

class ThreadClosureVariableStack : public ThreadLocalData<ClosureStackEntry> {
private:
    DLLLOCAL void instantiateIntern(ClosureVarValue* cvar, uint64_t order, bool owner = false) {
        //printd(5, "ThreadClosureVariableStack::instantiateIntern(%p = '%s') this: %p pgm: %p\n", cvar ? cvar->id : "null", cvar ? cvar->id : "null", this, getProgram());

        Block* b = curr;
        if (__builtin_expect(b->pos == QORE_THREAD_STACK_BLOCK, 0)) {
            // a spare block or a new one, which can throw std::bad_alloc; out of line (qore#8106)
            b = nextBlock();
        }
        // an unsigned index, as in ThreadLocalVariableData::instantiate()
        unsigned p = b->pos;
        b->pos = p + 1;
        b->var[p] = ClosureStackEntry(cvar, order, owner);
    }

    //! Releases the reference held by an entry that was just popped
    /** The release can run code (a destructor), which uses the stack: nothing that refers to a slot of the stack is used
        across it.

        @param entry a copy of the entry
        @param xsink for Qore-language exceptions
    */
    DLLLOCAL static void releaseEntry(const ClosureStackEntry entry, ExceptionSink* xsink) {
        if (entry.owner) {
            // the object the variable holds loses the real reference the frame lent it before the frame gives up the
            // variable: afterwards the variable's reference to it can be part of a cycle
            entry.cvv->revokeFrameReference(xsink);
            // must be visible before the reference is released: frameExclusive() reads the count first
            entry.cvv->frame_owned.store(false, std::memory_order_relaxed);
        }
        // the creating frame's reference is a real reference; releasing it makes any scan deferred while it was held
        entry.cvv->deref(xsink, entry.owner);
    }

public:
    // clears and marks all variables as finalized on the stack
    DLLLOCAL void finalize(SafeDerefHelper& sdh) {
        //printd(5, "ThreadClosureVariableStack::finalize() this: %p\n", this);
        ThreadClosureVariableStack::iterator i(curr);
        while (i.next()) {
            ClosureStackEntry& entry = i.get();
            if (entry.cvv) {
                //printd(5, "ThreadClosureVariableStack::finalize() this: %p %p %s\n", this, entry.cvv, entry.cvv->id);
                sdh.deref(entry.cvv->finalize());
            }
        }
    }

    //! Collects values with declaration order for sorted finalization (issue #5168)
    /** Uses the per-entry declaration order stored in ClosureStackEntry rather than the order
        stored on the shared ClosureVarValue object, ensuring thread-safe destruction ordering.
    */
    DLLLOCAL void collectForFinalize(std::vector<std::pair<uint64_t, QoreValue>>& ordered_values) {
        ThreadClosureVariableStack::iterator i(curr);
        while (i.next()) {
            ClosureStackEntry& entry = i.get();
            if (entry.cvv) {  // skip frame boundaries (nullptr entries)
                // Use per-entry order, not the shared object's order (thread-safety fix)
                uint64_t order = entry.decl_order;
                QoreValue val = entry.cvv->finalize();
                if (val) {
                    ordered_values.push_back(std::make_pair(order, val));
                }
            }
        }
    }

    // deletes everything on the stack
    DLLLOCAL void del(ExceptionSink* xsink) {
        while (curr->prev || curr->pos) {
            uninstantiateIntern();
            // a copy; see releaseEntry()
            const ClosureStackEntry entry = curr->var[curr->pos];
            if (entry.cvv) {
                releaseEntry(entry, xsink);
            }
        }
    }

    //! Publishes newly created storage; an existing capture uses instantiate() without acquiring a frame reference.
    DLLLOCAL ClosureVarValue* instantiateNew(ClosureVarValue* cvar, uint64_t order) {
        // no other thread can see the variable yet
        cvar->frame_owned.store(true, std::memory_order_relaxed);
        // The frame's reference is never part of a cycle, so it is a real reference: while the frame holds it, no
        // cycle through the variable can be collected, and a scan started at the variable is deferred to the
        // frame's release (RObject::checkDeferScan()).  See design/closure-bound-locals.md.
        cvar->rrefs.store(1, std::memory_order_relaxed);
        // For the same reason the object the variable holds is marked with a real reference while the frame holds the
        // variable, as a plain local variable's value is: a scan started at the object is deferred as well.
        cvar->lendFrameReference();
        try {
            instantiateIntern(cvar, order, true);
        } catch (...) {
            // A new stack block can fail to allocate before the entry is published. Undo the frame's ownership.
            ClosureStackEntry entry(cvar, order, true);
            releaseEntry(entry, nullptr);
            throw;
        }
        return cvar;
    }

    DLLLOCAL void instantiate(ClosureVarValue* cvar, uint64_t order) {
        instantiateIntern(cvar, order);
    }

    DLLLOCAL void uninstantiateIntern() {
#if 0
        if (!curr->pos) {
            printd(0, "ThreadClosureVariableStack::uninstantiate() this: %p pos: %d %p %s\n", this,
                curr->prev->pos - 1, curr->prev->var[curr->prev->pos - 1].cvv->id,
                curr->prev->var[curr->prev->pos - 1].cvv->id);
        } else {
            printd(0, "ThreadClosureVariableStack::uninstantiate() this: %p pos: %d %p %s\n", this,
                curr->pos - 1, curr->var[curr->pos - 1].cvv->id, curr->var[curr->pos - 1].cvv->id);
        }
#endif
        if (__builtin_expect(!curr->pos, 0)) {
            // keeps the block left as a spare block; out of line (qore#8106)
            prevBlock();
        }
        --curr->pos;
    }

    DLLLOCAL void uninstantiate(ExceptionSink* xsink) {
        uninstantiateIntern();
        assert(curr->var[curr->pos].cvv);
        releaseEntry(curr->var[curr->pos], xsink);
    }

    //! uninstantiates the variable \a id of the frame that runs, whose entry does not have to be the top one
    /** See ThreadLocalVariableData::uninstantiate(const LocalVar*, ExceptionSink*) (qore#9916)
    */
    DLLLOCAL void uninstantiate(const char* id, ExceptionSink* xsink) {
        uninstantiateIntern();
        const ClosureStackEntry& entry = curr->var[curr->pos];
        if (__builtin_expect(entry.cvv && entry.cvv->id == id, 1)) {
            releaseEntry(entry, xsink);
            return;
        }
        ++curr->pos;
        uninstantiateBelowTop(id, xsink);
    }

    //! removes the newest entry of \a id, which is below the top of the stack, and moves those above it down by one
    /** Searches the current frame only.  An entry that is not there is an error of the caller: an assertion in a debug
        build, otherwise nothing is removed
    */
    DLLLOCAL QORE_INTERN_NOINLINE QORE_INTERN_COLD void uninstantiateBelowTop(const char* id, ExceptionSink* xsink);

    //! Returns the ClosureVarValue for the given id on the cvstack, or nullptr if not found.
    /** Unlike find(), this method does not assert if the entry is not found.
        Used when the cvstack search should be attempted first but may not have the entry
        (e.g., when a closure outlives its enclosing function and the cvstack entries have been popped).
    */
    DLLLOCAL ClosureVarValue* try_find(const char* id) {
        Block* w = curr;
        while (w) {
            int p = w->pos;
            while (p) {
                --p;
                ClosureVarValue* rv = w->var[p].cvv;
                if (rv && rv->id == id) {
                    return rv;
                }
            }
            w = w->prev;
        }
        return nullptr;
    }

    //! Frame-aware variant: only searches CVVs pushed AFTER the topmost frame
    //! boundary (i.e., within the current function frame). Returns nullptr if
    //! the id was only pushed in an outer frame.
    /** Needed by qore_rt_instantiate_local to detect same-frame idempotent
        re-instantiation while still pushing a fresh CVV for recursive calls
        that share the same LocalVar name pointer across frames. A plain
        try_find() walks ALL frames, which makes recursive calls reuse the
        outer frame's CVV — causing pop-order confusion on inner-frame exit.
    */
    DLLLOCAL ClosureVarValue* try_find_in_current_frame(const char* id) {
        Block* w = curr;
        while (w) {
            int p = w->pos;
            while (p) {
                --p;
                ClosureVarValue* rv = w->var[p].cvv;
                if (!rv) {
                    // frame boundary — stop searching
                    return nullptr;
                }
                if (rv->id == id) {
                    return rv;
                }
            }
            w = w->prev;
        }
        return nullptr;
    }

    //! Returns true if the given ClosureVarValue is already on the cvstack (pointer equality)
    DLLLOCAL bool hasCvv(const ClosureVarValue* target) const {
        Block* w = curr;
        while (w) {
            int p = w->pos;
            while (p) {
                --p;
                if (w->var[p].cvv == target) {
                    return true;
                }
            }
            w = w->prev;
        }
        return false;
    }

    DLLLOCAL ClosureVarValue* find(const char* id) {
        printd(5, "ThreadClosureVariableStack::find() this: %p id: %p\n", this, id);
        Block* w = curr;
        while (true) {
            int p = w->pos;
            while (p) {
                --p;
                ClosureVarValue* rv = w->var[p].cvv;
                //printd(5, "ThreadClosureVariableStack::find(%p '%s') this: %p checking %p '%s'\n", id, id, this, rv ? rv->id : nullptr, rv ? rv->id : "n/a");
                if (rv && rv->id == id) {
                    //printd(5, "ThreadClosureVariableStack::find(%p '%s') this: %p returning: %p\n", id, id, this, rv);
                    return rv;
                }
            }
            w = w->prev;
#ifdef DEBUG
            if (!w) {
                printd(0, "ThreadClosureVariableStack::find() this: %p no closure-bound local variable '%s' (%p) on stack (pgm: %p) p: %d curr->prev: %p\n", this, id, id, getProgram(), p, curr->prev);
                w = curr;
                while (w) {
                    p = w->pos;
                    while (p) {
                        --p;
                        ClosureVarValue* cvv = w->var[p].cvv;
                        printd(0, "var p: %d: %s (%p)\n", p, cvv ? cvv->id : "frame boundary", cvv ? cvv->id : nullptr);
                    }
                    w = w->prev;
                }
            }
#endif
            assert(w);
        }
        // to avoid a warning on most compilers - note that this generates a warning on aCC!
        return nullptr;
    }

    //! pushes a frame boundary marker
    /** @throw std::bad_alloc if a new block cannot be allocated; the stack is then unchanged (qore#8106)
    */
    DLLLOCAL void pushFrameBoundary() {
        // the frame count is incremented once the marker is in place
        instantiateIntern(nullptr, 0);
        ++frame_count;
        //printd(5, "ThreadClosureVariableStack::pushFrameBoundary(): fc:%d\n", frame_count);
    }

    DLLLOCAL void popFrameBoundary() {
        assert(frame_count >= 0);
        --frame_count;
        //printd(5, "ThreadClosureVariableStack::popFrameBoundary(): fc:%d\n", frame_count);
        if (__builtin_expect(curr->pos > 0 && !curr->var[curr->pos - 1].cvv, 1)) {
            assert(!curr->var[curr->pos - 1].decl_order);
            assert(!curr->var[curr->pos - 1].owner);
            --curr->pos;
            return;
        }
        while (curr->prev || curr->pos) {
            uninstantiateIntern();
            // a copy; see releaseEntry()
            const ClosureStackEntry entry = curr->var[curr->pos];
            if (!entry.cvv) {
                return;
            }
#ifdef DEBUG
            qore_dbg_note_frame_boundary_leftover(true);
#endif
            releaseEntry(entry, nullptr);
        }
        assert(false);
    }

    //! Returns the number of variables on the stack (frame boundaries are not counted)
    DLLLOCAL size_t getVarCount() const {
        size_t count = 0;
        for (const Block* b = curr; b; b = b->prev) {
            for (int p = 0; p < b->pos; ++p) {
                if (!b->var[p].isFrameBoundary()) {
                    ++count;
                }
            }
        }
        return count;
    }

    DLLLOCAL int getFrame(int frame, Block*& w, int& p);

    DLLLOCAL void getLocalVars(QoreHashNode& h, int frame, ExceptionSink* xsink);

    // returns 0 = OK, 1 = no such variable, -1 exception setting variable
    DLLLOCAL int setVarValue(int frame, const char* name, const QoreValue& val, ExceptionSink* xsink);
};

#endif
