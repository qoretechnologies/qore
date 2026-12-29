/* -*- indent-tabs-mode: nil -*- */
/*
    ThreadClosureVariableStack.cpp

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
#include "qore/intern/ThreadClosureVariableStack.h"
#include "qore/intern/LocalVar.h"

void ThreadClosureVariableStack::uninstantiateBelowTop(const char* id, ExceptionSink* xsink) {
    Block* b = curr;
    int p = b->pos;
    while (true) {
        while (!p) {
            b = b->prev;
            if (!b) {
                assert(false);
                return;
            }
            p = b->pos;
        }
        --p;
        const ClosureVarValue* cvv = b->var[p].cvv;
        if (!cvv) {
            // the boundary of the frame
            assert(false);
            return;
        }
        if (cvv->id == id) {
            break;
        }
    }

    // released when the stack is complete again; see releaseEntry()
    const ClosureStackEntry entry = b->var[p];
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
        b->var[p] = next_block->var[next];
        b = next_block;
        p = next;
    }
    uninstantiateIntern();
    releaseEntry(entry, xsink);
}

int ThreadClosureVariableStack::getFrame(int frame, Block*& w, int& p) {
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
            // Access the ClosureVarValue pointer from the ClosureStackEntry
            const ClosureVarValue* var = w->var[p].cvv;
            if (!var) {
                if (frame == ++cframe) {
                    return 0;
                }
                continue;
            }
        }
        w = w->prev;
        if (!w) {
            break;
        }
    }
    return -1;
}

void ThreadClosureVariableStack::getLocalVars(QoreHashNode& h, int frame, ExceptionSink* xsink) {
    Block* w;
    int p;
    if (getFrame(frame, w, p)) {
        return;
    }

    while (true) {
        while (p) {
            --p;
            // Access the ClosureVarValue pointer from the ClosureStackEntry
            const ClosureVarValue* var = w->var[p].cvv;
            if (!var) {
                return;
            }

            ReferenceHolder<QoreHashNode> v(new QoreHashNode(autoTypeInfo), xsink);
            v->setKeyValue("type", new QoreStringNode("closure"), xsink);
            v->setKeyValue("value", var->eval(xsink), xsink);
            qore_set_local_var_debug_type(**v, var->typeInfo, xsink);
            h.setKeyValue(var->id, v.release(), xsink);
        }
        w = w->prev;
        if (!w) {
            break;
        }
        p = w->pos;
    }
}

// returns 0 = OK, 1 = no such variable, -1 exception setting variable
int ThreadClosureVariableStack::setVarValue(int frame, const char* name, const QoreValue& val, ExceptionSink* xsink) {
    Block* w;
    int p;
    if (getFrame(frame, w, p)) {
        return 1;
    }

    while (true) {
        while (p) {
            --p;
            // Access the ClosureVarValue pointer from the ClosureStackEntry
            const ClosureVarValue* var = w->var[p].cvv;
            if (!var) {
                return 1;
            }

            if (!strcmp(var->id, name)) {
                // a store whose check records reference elements is made again after they have been bound with no
                // lvalue lock held (qore#7391)
                return qore_store_with_bind_retry_lazy(xsink, false, [&]() -> QoreValue { return val.refSelf(); },
                    [var](LValueHelper& lvh) -> int {
                        return var->getLValue(lvh, false);
                    },
                    [](LValueHelper& lvh, QoreValue v) -> int {
                        return lvh.assign(v, "<API assignment>");
                    });
            }
        }
        w = w->prev;
        if (!w) {
            break;
        }
        p = w->pos;
    }
    return 1;
}
