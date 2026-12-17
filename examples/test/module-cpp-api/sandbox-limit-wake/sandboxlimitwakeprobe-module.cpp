/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file sandboxlimitwakeprobe-module.cpp the test module of the wakeup by a limit that a thread crosses itself
    (qore#9440)

    Test scaffolding: the module \c sandboxlimitwakeprobe is built into the build tree but never installed.  It
    waits in an event loop of its own, as a binary module that uses a library's event loop does, with the
    cancellation wakeup descriptor of the public protocol (QoreCancelWakeupHelper), and charges memory to the
    sandbox with the public q_sb_malloc() between the registration and its wait.  When the charge crosses the
    sandbox's memory limit, the descriptor must be readable: the limit is a request that the thread made itself, and
    a request made after the registration wakes the wait.  It uses the public API only.

    Namespace \c SandboxLimitWakeProbe:
    - <tt>chargeThenWait(int bytes, int timeout_ms): hash<auto></tt>: registers the wakeup descriptor, charges
      \a bytes with q_sb_malloc(), and waits for the descriptor for up to \a timeout_ms; returns
      <tt>{"registered": bool, "woken": bool, "charged": bool}</tt>; when the descriptor is readable, it calls
      qore_cancel_wakeup_check(), whose exception (the limit's) is raised after the hash is built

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

#include <cerrno>
#include <poll.h>

static QoreNamespace* module_ns = nullptr;

namespace {
//! Frees what q_sb_malloc() charged, also when the function returns early
class SandboxCharge {
public:
    explicit SandboxCharge(size_t bytes) : p(q_sb_malloc(bytes, nullptr)) {
    }

    ~SandboxCharge() {
        q_sb_free(p);
    }

    bool charged() const {
        return p != nullptr;
    }

    SandboxCharge(const SandboxCharge&) = delete;
    SandboxCharge& operator=(const SandboxCharge&) = delete;

private:
    void* p;
};
}

static QoreValue f_charge_then_wait(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    int64 bytes = args->retrieveEntry(0).getAsBigInt();
    int64 timeout_ms = args->retrieveEntry(1).getAsBigInt();
    if (bytes < 0 || timeout_ms < 0 || timeout_ms > 600000) {
        xsink->raiseException("SANDBOX-LIMIT-WAKE-PROBE-ERROR", "invalid arguments: bytes %lld timeout_ms %lld",
            bytes, timeout_ms);
        return QoreValue();
    }
    bool registered = false;
    bool woken = false;
    bool charged = false;
    {
        QoreCancelWakeupHelper cwh(xsink, "sandbox limit wake probe");
        if (*xsink) {
            return QoreValue();
        }
        registered = cwh.fd() >= 0;
        // the module's own work between the registration and its wait: memory charged to the sandbox
        SandboxCharge charge((size_t)bytes);
        charged = charge.charged();
        if (registered) {
            struct pollfd pfd = {cwh.fd(), POLLIN, 0};
            int prc;
            do {
                prc = poll(&pfd, 1, (int)timeout_ms);
            } while (prc < 0 && errno == EINTR);
            woken = prc > 0 && (pfd.revents & POLLIN);
            if (woken) {
                // raises the request, which ends the wait
                qore_cancel_wakeup_check(xsink, "sandbox limit wake probe");
            }
        }
    }
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    h->setKeyValue("registered", registered, xsink);
    h->setKeyValue("woken", woken, xsink);
    h->setKeyValue("charged", charged, xsink);
    return h.release();
}

static void sandboxlimitwakeprobe_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    module_ns = new QoreNamespace("SandboxLimitWakeProbe");
    module_ns->addBuiltinVariant("chargeThenWait", f_charge_then_wait, QCF_NO_FLAGS, QDOM_DEFAULT, hashTypeInfo, 2,
        bigIntTypeInfo, QORE_PARAM_NO_ARG, "bytes", bigIntTypeInfo, QORE_PARAM_NO_ARG, "timeout_ms");
}

static void sandboxlimitwakeprobe_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    rns->addNamespace(module_ns->copy());
}

static void sandboxlimitwakeprobe_module_delete() {
    delete module_ns;
    module_ns = nullptr;
}

extern "C" DLLEXPORT void sandboxlimitwakeprobe_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "sandboxlimitwakeprobe";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "test module for the wakeup by a sandbox limit that a thread crosses itself";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = sandboxlimitwakeprobe_module_init;
    mod_info.ns_init = sandboxlimitwakeprobe_module_ns_init;
    mod_info.del = sandboxlimitwakeprobe_module_delete;
    mod_info.license = QL_MIT;
}
