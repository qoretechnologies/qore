/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    ThreadLocalVariableData.h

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

#ifndef _QORE_INTERN_THREADLOCALVARIABLEDATA_H
#define _QORE_INTERN_THREADLOCALVARIABLEDATA_H

#include <memory>
#include <new>
#include <unordered_map>
#include <utility>
#include <vector>

class LocalVar;

class ThreadLocalVariableData : public ThreadLocalData<LocalVarValue> {
private:
    // Record of where each frame boundary marker is stored for O(1) lookup at pop time
    struct FrameMarkerRecord {
        Block* block;   // block containing the marker
        int pos;        // position of the marker within the block
    };
    std::vector<FrameMarkerRecord> frame_marker_stack;

    //! An entry of the lookup cache of findMaybe(const LocalVar*): the entry of a variable on the stack (#7936)
    /** Most lookups of a local variable by its LocalVar (thread_find_lvar()) are for a local of the frame that runs,
        near the top of the stack; the search of the stack from its top costs about 6 instructions per entry that it
        passes.  findMaybe() therefore first tries the top LookupTopEntries entries of the stack, as the search does,
        and uses the cache only for a variable deeper in the stack.  The cache holds, for each variable that it has
        seen, the entry that a lookup found or that the variable was instantiated in.  It is only a hint: an entry is
        used only when validCacheEntry() accepts it, and a lookup that it fails searches the stack; no change of the
        stack updates or clears it, except the instantiation of a variable (noteInstantiated()).
    */
    struct LookupCacheEntry {
        //! the variable
        const LocalVar* local = nullptr;
        //! the block of the stack that held the variable's entry; compared, never dereferenced
        const Block* block = nullptr;
        //! the variable's entry in \a block; dereferenced only once \a block is the current block or the one before
        //! it
        LocalVarValue* var = nullptr;
    };

    //! the base 2 logarithm of the number of entries of the lookup cache
    /** 256 entries (6 KB on 64-bit platforms) hold the locals of the frames near the top of the stack of an HTTP
        server's request dispatch: about 80% of its lookups hit, against about 37% with 16 entries, whose slots the
        locals of a frame keep taking from each other (#7936).  The cache is allocated only for a thread and Program
        whose lookups go past the top entries of the stack (see lookup_cache)
    */
    static constexpr unsigned LookupCacheBits = 8;
    //! the number of entries of the lookup cache
    static constexpr unsigned LookupCacheSize = 1u << LookupCacheBits;

    //! the number of entries at the top of the stack that findMaybe() tries before the lookup cache
    /** A lookup of a variable among them costs what the search of the stack costs, less than a cache lookup (#7936)
    */
    static constexpr int LookupTopEntries = 4;

    //! the lookup cache of findMaybe(const LocalVar*), indexed by lookupCacheIndex() (#7936)
    /** Allocated by the first lookup that the top entries of the stack do not satisfy, so that a thread and Program
        whose lookups do not go deeper have no cache and pay no update of it at an instantiation; nullptr until then,
        or if it could not be allocated (lookups then search the stack).  An entry is set only while the cache
        exists, and every instantiation then updates it (noteInstantiated()), so that the cache gives the newest
        entry of a variable whenever it was created (see validCacheEntry())
    */
    std::unique_ptr<LookupCacheEntry[]> lookup_cache;

    //! returns the index of the entry of \a local in the lookup cache
    DLLLOCAL static unsigned lookupCacheIndex(const LocalVar* local) {
        // the high bits of a multiplicative hash: the low bits of the addresses of heap objects are mostly the same
        return static_cast<unsigned>((static_cast<uint64_t>(reinterpret_cast<uintptr_t>(local))
            * 0x9e3779b97f4a7c15ull) >> (64 - LookupCacheBits));
    }

    //! returns true if the lookup cache entry \a e gives the entry that a search of the stack would find for \a local
    /** The cached entry is accepted only if it is in the current block, below the top of the stack, or in the block
        before it, which the stack filled before it grew past it (so that the entry is in memory of the stack), and
        an entry of \a local and no frame boundary; it is then the newest entry of \a local, as any later
        instantiation of \a local has replaced the cache entry (noteInstantiated()), and so the entry that the
        search of the stack finds, which also does not stop at the frame boundary markers.  A cache entry that the
        stack left behind (its variable uninstantiated, its frame or block released, its entry reused) fails one of
        these checks, and is a miss.  The store at instantiation is what makes the entry the newest one: a frame can
        hold an entry of the same variable for each level of a recursion, as the IR interpreter's inline calls bind
        parameters on the stack without a frame boundary of their own.
    */
    DLLLOCAL bool validCacheEntry(const LookupCacheEntry& e, const LocalVar* local) const {
        if (e.local != local) {
            return false;
        }
        if (e.block == curr) {
            // below the top of the stack
            if (e.var >= curr->var + curr->pos) {
                return false;
            }
        } else if (e.block != curr->prev) {
            // the block before the current one is full, as the stack grew past it, and so holds no entry above the
            // top of the stack
            return false;
        }
        const LocalVarValue* var = e.var;
        // an entry reused by another variable, or a frame boundary marker, is not the variable's
        return var->local_var == local && !var->frame_boundary;
    }

    //! searches the stack from its top for the newest entry of \a local; returns nullptr if it has none
    /** @param e if not null, the lookup cache entry of \a local, which is set to the entry found if it is in the
        current block or the one before it
    */
    DLLLOCAL LocalVarValue* findMaybeScan(const LocalVar* local, LookupCacheEntry* e) {
        Block* w = curr;
        while (w) {
            int p = w->pos;
            while (p) {
                --p;
                LocalVarValue* var = &w->var[p];
                if (var->local_var == local && !var->frame_boundary) {
                    if (e && (w == curr || w == curr->prev)) {
                        *e = {local, w, var};
                    }
                    return var;
                }
            }
            w = w->prev;
        }
        return nullptr;
    }

public:
    //! A stable location on this thread's local stack, sampled after the caller instantiated its body locals.
    struct Position {
        const Block* block;
        int pos;

        const LocalVarValue* peek() {
            while (!pos && block->prev) {
                block = block->prev;
                pos = block->pos;
            }
            return pos ? &block->var[pos - 1] : nullptr;
        }
    };

    DLLLOCAL Position position() const {
        return {curr, curr->pos};
    }

    //! Declarations in reverse stack order immediately before each physical slot during frame inspection.
    using UnavailableLocals = std::unordered_map<const LocalVarValue*, std::vector<const LocalVar*>>;

    // clears and marks all variables as finalized on the stack
    DLLLOCAL void finalize(SafeDerefHelper& sdh) {
        ThreadLocalVariableData::iterator i(curr);
        while (i.next()) {
            sdh.deref(i.get().finalize());
        }
    }

    //! Collects values with declaration order for sorted finalization (issue #5168)
    DLLLOCAL void collectForFinalize(std::vector<std::pair<uint64_t, QoreValue>>& ordered_values) {
        ThreadLocalVariableData::iterator i(curr);
        while (i.next()) {
            LocalVarValue& var = i.get();
            uint64_t order = var.getDeclOrder();
            QoreValue val = var.finalize();
            if (val) {
                ordered_values.push_back(std::make_pair(order, val));
            }
        }
    }

    //! Returns the number of variables on the stack (frame boundaries are not counted)
    DLLLOCAL size_t getVarCount() const {
        // each block's entries, frame boundaries excluded; the current block can be empty while earlier ones are not
        size_t count = 0;
        for (const Block* b = curr; b; b = b->prev) {
            for (int p = 0; p < b->pos; ++p) {
                if (!b->var[p].frame_boundary) {
                    ++count;
                }
            }
        }
        return count;
    }

    // deletes everything on the stack
    DLLLOCAL void del(ExceptionSink* xsink) {
        //printd(5, "ThreadLocalVariableData::del() this: %p empty: %d prev: %p pos: %d\n", this, empty(), curr->prev, curr->pos);

        // then we uninstantiate
        while (curr->prev || curr->pos)
            uninstantiate(xsink);
    }

    //! returns the next entry of the stack
    /** @throw std::bad_alloc if a new block cannot be allocated; the stack is then unchanged
    */
    DLLLOCAL LocalVarValue* instantiate() {
        Block* b = curr;
        if (__builtin_expect(b->pos == QORE_THREAD_STACK_BLOCK, 0)) {
            // a spare block or a new one; out of line (qore#8106)
            b = nextBlock();
        }
        // an unsigned index: GCC computes the entry's address once then, not again for each use of it
        unsigned p = b->pos;
        b->pos = p + 1;
        return b->var + p;
    }

    //! returns the next entry of the stack, or nullptr if a new block cannot be allocated; the stack is then unchanged
    /** For a variable that takes a value (thread_instantiate_lvar(QoreValue, const LocalVar*)), whose caller
        releases the value then (failInstantiation(), qore#8324): the value is not prepared for the failure on the
        fast path
    */
    DLLLOCAL LocalVarValue* instantiateOrNull() noexcept {
        Block* b = curr;
        if (__builtin_expect(b->pos == QORE_THREAD_STACK_BLOCK, 0)) {
            b = nextBlockOrNull();
            if (!b) {
                return nullptr;
            }
        }
        unsigned p = b->pos;
        b->pos = p + 1;
        return b->var + p;
    }

    //! makes the next block the current one as nextBlock(); returns nullptr if it cannot be allocated
    DLLLOCAL QORE_INTERN_NOINLINE Block* nextBlockOrNull() noexcept;

    //! releases \a nval, the value of a variable whose entry could not be allocated, and throws std::bad_alloc
    [[noreturn]] DLLLOCAL static QORE_INTERN_NOINLINE QORE_INTERN_COLD void failInstantiation(QoreValue nval);

    DLLLOCAL void uninstantiate(ExceptionSink* xsink) {
        uninstantiateIntern();
        curr->var[curr->pos].uninstantiate(xsink);
    }

    //! uninstantiates \a local, a variable of the frame that runs, whose entry does not have to be the top one
    /** The IR interpreter instantiates a variable at its first use, so a variable of an enclosing scope can be above
        it, and an exception can leave a variable of a loop's head on the stack until its frame ends (qore#9916)

        @return true if entries above the variable's were moved: a pointer to one of them is not valid any more
    */
    DLLLOCAL bool uninstantiate(const LocalVar* local, ExceptionSink* xsink) {
        uninstantiateIntern();
        LocalVarValue& var = curr->var[curr->pos];
        if (__builtin_expect(var.local_var == local && !var.frame_boundary, 1)) {
            var.uninstantiate(xsink);
            return false;
        }
        ++curr->pos;
        return uninstantiateBelowTop(local, xsink);
    }

    //! removes the newest entry of \a local, which is below the top of the stack, and moves those above it down by one
    /** Searches the current frame only.  An entry that is not there is an error of the caller: an assertion in a debug
        build, otherwise nothing is removed.

        @return true if an entry was removed
    */
    DLLLOCAL QORE_INTERN_NOINLINE QORE_INTERN_COLD bool uninstantiateBelowTop(const LocalVar* local,
            ExceptionSink* xsink);

    DLLLOCAL void uninstantiateSelf() {
        uninstantiateIntern();
        curr->var[curr->pos].uninstantiateSelf();
    }

    //! uninstantiate() out of line, for the cleanup of popFrameBoundary(), which a frame that uninstantiated its locals
    //! itself never runs: the variable's release (LocalVarValue::del()) is not inlined into the callers of
    //! popFrameBoundary() (thread_pop_frame_boundary()), whose prologue would otherwise save more registers on every
    //! call, whichever way the inlining heuristics of the single compilation unit decide (qore#8342)
    DLLLOCAL QORE_INTERN_NOINLINE void uninstantiateCold(ExceptionSink* xsink) {
        uninstantiate(xsink);
    }

    DLLLOCAL void uninstantiateIntern() {
        if (__builtin_expect(!curr->pos, 0)) {
            // keeps the block left as a spare block; out of line (qore#8106)
            prevBlock();
        }
        --curr->pos;
    }

    DLLLOCAL LocalVarValue* find(const char* id) {
        LocalVarValue* rv = findMaybe(id);
        assert(rv);
        return rv;
    }

    // returns nullptr if not found; avoids assertions for lookup checks
    DLLLOCAL LocalVarValue* findMaybe(const char* id) {
        Block* w = curr;
        while (w) {
            int p = w->pos;
            while (p) {
                --p;
                LocalVarValue* var = &w->var[p];
                if (var->id == id && !var->frame_boundary)
                    return var;
            }
            w = w->prev;
        }
        return nullptr;
    }

    DLLLOCAL LocalVarValue* find(const LocalVar* local) {
        LocalVarValue* rv = findMaybe(local);
        assert(rv);
        return rv;
    }

    //! returns the newest entry of \a local on the stack, or nullptr if it has none
    /** The top LookupTopEntries entries of the stack are tried first, as the search of the stack does; then the
        entry is taken from the lookup cache when the cache entry of \a local passes validCacheEntry(), otherwise the
        stack is searched from its top (findMaybeScan()), as before the cache (#7936)
    */
    DLLLOCAL LocalVarValue* findMaybe(const LocalVar* local) {
        if (!local) {
            return nullptr;
        }
        {
            LocalVarValue* top = curr->var + curr->pos;
            const int n = curr->pos < LookupTopEntries ? curr->pos : LookupTopEntries;
            for (int i = 1; i <= n; ++i) {
                LocalVarValue* var = top - i;
                if (var->local_var == local && !var->frame_boundary) {
                    return var;
                }
            }
        }
        if (__builtin_expect(!lookup_cache, 0)) {
            // value-initialized: no entry
            lookup_cache.reset(new (std::nothrow) LookupCacheEntry[LookupCacheSize]());
            if (!lookup_cache) {
                return findMaybeScan(local, nullptr);
            }
        }
        LookupCacheEntry& e = lookup_cache[lookupCacheIndex(local)];
        if (validCacheEntry(e, local)) {
            // the cache gives what the search of the stack gives, at every hit
            assert(e.var == findMaybeScan(local, nullptr));
            return e.var;
        }
        return findMaybeScan(local, &e);
    }

    //! records the entry that a variable was instantiated in, at the top of the stack, in the lookup cache
    /** Called by the functions that instantiate a variable (thread_instantiate_lvar(),
        thread_try_instantiate_lvar()) with the entry that instantiateOrNull() returned: the newest entry of a variable
        is the one that findMaybe() returns, as the cache must (see validCacheEntry())
    */
    DLLLOCAL void noteInstantiated(const LocalVar* local, LocalVarValue* var) noexcept {
        assert(var == &curr->var[curr->pos - 1]);
        if (lookup_cache) {
            lookup_cache[lookupCacheIndex(local)] = {local, curr, var};
        }
    }

    //! pushes a frame boundary marker
    /** @throw std::bad_alloc if the record of the marker or its entry cannot be allocated; the stack is then unchanged
        (qore#8106)
    */
    DLLLOCAL void pushFrameBoundary() {
        // the record of the marker, for an O(1) lookup at pop time, is added first and the marker's entry next, either
        // of which can fail; the frame count is incremented once both are in place
        frame_marker_stack.push_back({nullptr, 0});
        LocalVarValue* v;
        try {
            v = instantiate();
        } catch (...) {
            frame_marker_stack.pop_back();
#ifdef DEBUG
            qore_dbg_note_stack_block_failure(QDSBF_LOCAL_FRAME_BOUNDARY);
#endif
            throw;
        }
        ++frame_count;
        v->setFrameBoundary();
        v->frame_marker_id = frame_count;  // Store the frame count this marker belongs to
        // instantiate() incremented curr->pos, so the marker is at curr->pos - 1
        frame_marker_stack.back() = {curr, (int)curr->pos - 1};
    }

    //! pops a frame boundary marker
    /** Inlined explicitly into thread_pop_frame_boundary(), whose inlining GCC otherwise decides by the size of
        the libqore unit (qore#5565, qore#6494; tools/hot-inlining.txt); the release of the locals that the frame left
        on the stack stays out of line (uninstantiateCold(), qore#8342)
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE void popFrameBoundary() {
        assert(frame_count >= 0);
        assert(!frame_marker_stack.empty());

        // Retrieve the recorded marker location (O(1) lookup via stack-based tracking)
        FrameMarkerRecord rec = frame_marker_stack.back();
        frame_marker_stack.pop_back();

        // Fast path: the frame left no uninstantiated locals above the boundary marker.
        // pushFrameBoundary() only set frame_boundary/frame_marker_id on an already-empty slot,
        // so popping it needs no LocalVarValue::del() call.
        if (__builtin_expect(curr == rec.block && curr->pos == rec.pos + 1, 1)) {
            curr->pos = rec.pos;
            assert(curr->var[rec.pos].frame_boundary);
            assert(curr->var[rec.pos].frame_marker_id == frame_count);
            assert(!curr->var[rec.pos].val.assigned);
            assert(!curr->var[rec.pos].val.static_assignment);
            curr->var[rec.pos].frame_boundary = false;
            --frame_count;
            return;
        }

        // Navigate back to the marker position, cleaning up any variables that
        // weren't properly uninstantiated by the function.
        //
        // Note: del() handles static_assignment variables (e.g. "self") safely
        // by calling unassignIgnore() instead of removeValue().
        //
        // curr->pos should be at or near the marker position since the function
        // should have uninstantiated most of its variables already.

        // Navigate to the marker position - same block case
        if (curr == rec.block) {
            // Same block - uninstantiate back to the marker
            while (curr->pos > rec.pos) {
#ifdef DEBUG
                qore_dbg_note_frame_boundary_leftover(false);
#endif
                uninstantiateCold(nullptr);
            }
        } else {
            // Different block - navigate back and clean up
            while (curr != rec.block || curr->pos > rec.pos) {
#ifdef DEBUG
                qore_dbg_note_frame_boundary_leftover(false);
#endif
                uninstantiateCold(nullptr);
            }
        }

        // Verify the marker is where we recorded it
        assert(curr == rec.block);
        assert(curr->pos == rec.pos);
        assert(curr->var[curr->pos].frame_boundary);
        assert(curr->var[curr->pos].frame_marker_id == frame_count);

        // Clear the marker in place
        curr->var[curr->pos].frame_boundary = false;
        --frame_count;
    }

    DLLLOCAL int getFrame(int frame, Block*& w, int& p);

    //! Adds the local variables of the frame to the hash, as get_local_vars() gives them
    /** @param aot_code true if the frame runs AOT-compiled native code (see
        ProgramThreadCountContextHelper::getContextFrame()): a variable that the code assigns in native storage only
        (LocalVar::AOT_NATIVE_WRITES) is then given without a value and with \c "unavailable" set (issue #5890)
    */
    DLLLOCAL void getLocalVars(QoreHashNode& h, int frame, ExceptionSink* xsink, bool aot_code,
        const UnavailableLocals& omitted);

    //! Sets the value of a local variable of the frame
    /** @param aot_code true if the frame runs AOT-compiled native code: a variable that the code keeps in native
        storage (LocalVar::AOT_NATIVE_STORAGE), which would not see the value, raises \c AOT-FRAME-ERROR then (issue
        #5890)

        @return 0 = OK, 1 = no such variable, -1 exception setting variable
    */
    DLLLOCAL int setVarValue(int frame, const char* name, const QoreValue& val, ExceptionSink* xsink,
            bool aot_code = false);
};

#endif
