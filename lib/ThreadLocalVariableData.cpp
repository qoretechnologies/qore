/* -*- indent-tabs-mode: nil -*- */
/*
    ThreadLocalVariableData.cpp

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

#include "qore/Qore.h"
#include "qore/intern/ThreadLocalVariableData.h"
#include "qore/intern/LocalVar.h"
#include "qore/intern/QoreDataBreakpoint.h"

bool ThreadLocalVariableData::uninstantiateBelowTop(const LocalVar* local, ExceptionSink* xsink) {
    Block* b = curr;
    int p = b->pos;
    while (true) {
        while (!p) {
            b = b->prev;
            if (!b) {
                assert(false);
                return false;
            }
            p = b->pos;
        }
        --p;
        const LocalVarValue& var = b->var[p];
        if (var.frame_boundary) {
            assert(false);
            return false;
        }
        if (var.local_var == local) {
            break;
        }
    }

    // the data breakpoints of the variables whose entries move
    qore_data_watch_local_entry_removed(*this, b, p);

    // the value is released when the stack is complete again: its destructor can run code, which uses the stack
    ValueHolder value(b->var[p].removeForUninstantiate(), xsink);
    // no frame boundary is above the entry (see the search), so no record of a boundary marker changes; the lookup
    // cache only gives an entry that holds the variable that is looked up (validCacheEntry())
    while (true) {
        Block* next_block = b;
        int next = p + 1;
        if (next == QORE_THREAD_STACK_BLOCK && b != curr) {
            next_block = b->next;
            next = 0;
        }
        if (next_block == curr && next >= curr->pos) {
            break;
        }
        b->var[p].takeEntry(next_block->var[next]);
        b = next_block;
        p = next;
    }
    uninstantiateIntern();
    return true;
}

int ThreadLocalVariableData::getFrame(int frame, Block*& w, int& p) {
    assert(frame >= 0);

    if (!frame) {
        w = curr;
        p = w->pos;
        return 0;
    }

    // find requested frame
    int cframe = 0;

    w = curr;
    while (true) {
        p = w->pos;
        while (p) {
            --p;
            const LocalVarValue& var = w->var[p];
            if (var.frame_boundary) {
                if (frame == ++cframe)
                    return 0;
                continue;
            }
        }
        w = w->prev;
        if (!w)
            break;
    }
    return -1;
}

void qore_add_unavailable_local(QoreHashNode& h, const LocalVar& lv, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> v(new QoreHashNode(autoTypeInfo), xsink);
    v->setKeyValue("type", new QoreStringNode("local"), xsink);
    v->setKeyValue("unavailable", true, xsink);
    const QoreTypeInfo* ti = lv.getTypeInfo();
    if (QoreTypeInfo::hasType(ti)) {
        v->setKeyValue("declaredType", new QoreStringNode(QoreTypeInfo::getName(ti)), xsink);
    }
    h.setKeyValue(lv.getName(), v.release(), xsink);
}

void qore_raise_native_local_set_error(const char* name, ExceptionSink* xsink) {
    xsink->raiseException("AOT-FRAME-ERROR", "local variable '%s' cannot be set: the AOT-compiled "
        "code of its frame keeps it in native code, which would not see the value", name);
}

void ThreadLocalVariableData::getLocalVars(QoreHashNode& h, int frame, ExceptionSink* xsink, bool aot_code,
        const UnavailableLocals& omitted) {
    Block* w;
    int p;
    if (getFrame(frame, w, p))
        return;

    size_t emitted = 0;
    auto add_omitted_before = [&](const LocalVarValue* slot) {
        auto it = omitted.find(slot);
        if (it != omitted.end()) {
            for (const LocalVar* lv : it->second) {
                if (!(++emitted % 100) && qore_check_cancel(xsink, "AOT frame inspection")) {
                    break;
                }
                qore_add_unavailable_local(h, *lv, xsink);
                if (*xsink) {
                    break;
                }
            }
        }
    };
    while (true) {
        while (p) {
            --p;
            const LocalVarValue& var = w->var[p];
            if (!omitted.empty()) {
                add_omitted_before(&var);
                if (*xsink) {
                    return;
                }
            }
            if (var.frame_boundary)
                return;
            // Skip pre-instantiated block-scoped locals that were cleared at
            // block exit — they stay on the stack but are no longer active, and internal temporaries of the
            // runtime, which are not variables of the code
            if (var.block_cleared || var.hidden)
                continue;

            const LocalVar* lv = static_cast<const LocalVar*>(var.local_var);
            if (aot_code && lv && (lv->getAOTNativeStorage() & LocalVar::AOT_NATIVE_WRITES)) {
                qore_add_unavailable_local(h, *lv, xsink);
                continue;
            }
            ReferenceHolder<QoreHashNode> v(new QoreHashNode(autoTypeInfo), xsink);
            v->setKeyValue("type", new QoreStringNode("local"), xsink);
            v->setKeyValue("value", var.eval(xsink), xsink);
            if (var.local_var) {
                qore_set_local_var_debug_type(**v, static_cast<const LocalVar*>(var.local_var)->getTypeInfo(),
                    xsink);
            }
            h.setKeyValue(var.id, v.release(), xsink);
        }
        w = w->prev;
        if (!w)
            break;
        p = w->pos;
    }
    add_omitted_before(nullptr);
}

// returns 0 = OK, 1 = no such variable, -1 exception setting variable
int ThreadLocalVariableData::setVarValue(int frame, const char* name, const QoreValue& val, ExceptionSink* xsink,
        bool aot_code) {
    Block* w;
    int p;
    if (getFrame(frame, w, p))
        return 1;

    while (true) {
        while (p) {
            --p;
            const LocalVarValue& var = w->var[p];
            if (var.frame_boundary)
                return 1;
            if (var.hidden) {
                continue;
            }

            if (!strcmp(var.id, name)) {
                // AOT-compiled native code that keeps the variable in its own storage would not see the value
                if (aot_code && var.local_var && (static_cast<const LocalVar*>(var.local_var)->getAOTNativeStorage()
                        & LocalVar::AOT_NATIVE_STORAGE)) {
                    qore_raise_native_local_set_error(name, xsink);
                    return -1;
                }
                // the value is assigned as an assignment in the code assigns it: converted to the type of the
                // variable, or refused, as is a read-only variable; a store whose check records reference elements
                // is made again after they have been bound with no lvalue lock held (qore#7391)
                return qore_store_with_bind_retry_lazy(xsink, false, [&]() -> QoreValue { return val.refSelf(); },
                    [&var](LValueHelper& lvh) -> int {
                        return var.local_var
                            ? static_cast<const LocalVar*>(var.local_var)->getLValueForValue(var, lvh)
                            : var.getLValue(lvh, false, nullptr, nullptr);
                    },
                    [](LValueHelper& lvh, QoreValue v) -> int {
                        return lvh.assign(v, "<API assignment>");
                    });
            }
        }
        w = w->prev;
        if (!w)
            break;
        p = w->pos;
    }
    return 1;
}
