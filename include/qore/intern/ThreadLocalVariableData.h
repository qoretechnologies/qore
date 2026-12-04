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
    /** For a variable that takes a value (thread_instantiate_lvar(QoreValue)), whose caller releases the value then
        (failInstantiation(), qore#8324): the value is not prepared for the failure on the fast path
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

    DLLLOCAL LocalVarValue* findMaybe(const LocalVar* local) {
        if (!local) {
            return nullptr;
        }
        Block* w = curr;
        while (w) {
            int p = w->pos;
            while (p) {
                --p;
                LocalVarValue* var = &w->var[p];
                if (var->local_var == local && !var->frame_boundary) {
                    return var;
                }
            }
            w = w->prev;
        }
        return nullptr;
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
