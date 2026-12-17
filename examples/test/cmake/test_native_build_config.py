#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Check recorded compiler flags and native AOT linking with real tools."""

from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest

import test_aot_prefix_maps as aot


ROOT = Path(__file__).resolve().parents[3]


class RecordedCFlagsTest(unittest.TestCase):
    def test_c_string_and_shell_argument_roundtrip(self):
        with tempfile.TemporaryDirectory(prefix="qore-recorded-flags-") as temporary:
            root = Path(temporary)
            retained = ["-O2", "-fPIC", "-mmacosx-version-min=13.0", '-DNAME="two words"',
                        "-I/path with spaces", "-DQUOTE=one'two", "-DSEMI=a;b", r"-DBACK=a\b",
                        "-DVALUE=-ffile-prefix-map=keep"]
            outputs = []
            for name in ("first checkout", "second longer checkout"):
                flags = shlex.join(retained + [f"-f{kind}-prefix-map=/{name}=."
                                               for kind in ("file", "debug", "macro")])
                script = root / "flags.cmake"
                script.write_text(f'''include("{ROOT}/cmake/QoreRecordedCFlags.cmake")
set(original [==[{flags}]==])
qore_record_cflags(recorded "${{original}}")
file(WRITE "{root}/flags.h" "#define FLAGS \\\"${{recorded}}\\\"\\n")
file(WRITE "{root}/original" "${{original}}")
''')
                subprocess.run(["cmake", "-P", str(script)], check=True, capture_output=True)
                self.assertEqual(flags, (root / "original").read_text())
                (root / "main.c").write_text('#include <stdio.h>\n#include "flags.h"\n'
                                             'int main(void) { puts(FLAGS); return 0; }\n')
                subprocess.run(["cc", str(root / "main.c"), "-o", str(root / "probe")],
                               check=True, capture_output=True)
                recorded = subprocess.check_output([str(root / "probe")], text=True).strip()
                self.assertEqual(retained, shlex.split(recorded))
                outputs.append((root / "flags.h").read_bytes())
            self.assertEqual(*outputs)

    def test_empty_flags_and_malformed_quoting(self):
        with tempfile.TemporaryDirectory(prefix="qore-recorded-flags-") as temporary:
            script = Path(temporary) / "flags.cmake"
            for flags, valid in (("", True), ("   \n\t", True), ('-DNAME="unterminated', False),
                                 ("-Iunfinished\\", False)):
                script.write_text(f'''include("{ROOT}/cmake/QoreRecordedCFlags.cmake")
qore_record_cflags(recorded [==[{flags}]==])
if(NOT recorded STREQUAL "")
    message(FATAL_ERROR "Expected empty recorded flags")
endif()
''')
                result = subprocess.run(["cmake", "-P", str(script)], text=True, capture_output=True)
                self.assertEqual(valid, result.returncode == 0, result.stderr)
                if not valid:
                    self.assertIn("Unterminated quote or escape", result.stderr)


class NativeLinkConfigTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        aot.AotPrefixMapsTest.setUpClass()
        if sys.platform != "linux" or not shutil.which("readelf"):
            raise unittest.SkipTest("Native ELF configuration tests require Linux and readelf")

    setUp = aot.AotPrefixMapsTest.setUp
    run_tool = aot.AotPrefixMapsTest.run_tool

    def configure_link(self, enabled):
        config = self.root / "aot-link.conf"
        # Older configurations without the new setting retain development RPATHs.
        config.write_text("cxx=c++\n" + ("emit_rpath=0\n" if not enabled else ""))
        self.env["QORE_AOT_LINK_CONF"] = str(config)

    def assert_rpath(self, path, enabled):
        dynamic = self.run_tool("readelf", "-d", path)
        self.assertEqual(enabled, "(RUNPATH)" in dynamic or "(RPATH)" in dynamic, dynamic)
        if not enabled:
            # Removing the dynamic tag after linking would leave the path in .dynstr.
            strings = self.run_tool("readelf", "--string-dump=.dynstr", path)
            self.assertNotIn(str(aot.QCC.parent), strings)

    def test_final_modules_and_executables_with_quoted_paths(self):
        output_dir = self.root / "output with 'quote, comma; dollar$()"
        output_dir.mkdir()
        module = self.root / "ReproProbe.qm"
        module.write_text(aot.HEADER + 'public int sub answer() { return 42; }\n')
        script = self.root / "main.qr"
        script.write_text('%modern\nprintf("42\\n");\n')
        for enabled in (False, True):
            self.configure_link(enabled)
            output = output_dir / "ReproProbe.qmod"
            self.run_tool(aot.QCC, "-m", "-o", output, module)
            # a module has no runpath, whatever the policy: libqore, which loads it, is always loaded before it, and a
            # runpath would name the build tree's directory in an installed module (qore#9453)
            self.assert_rpath(output, False)
            self.env["QORE_MODULE_DIR"] = str(output_dir)
            self.assertEqual("42\n", self.run_tool(aot.QORE, "-l", "ReproProbe", "-e", "printf(\"%d\\n\", answer());"))
            self.assert_relocated_module_loads(output)
            exe = output_dir / "program"
            self.run_tool(aot.QCC, "-o", exe, script)
            self.assert_rpath(exe, enabled)
            self.assertEqual("42\n", self.run_tool(exe))

    def assert_relocated_module_loads(self, module):
        """Checks that a copy of the module loads from another directory, as an installed module does (qore#9453)"""
        relocated = self.root / "relocated modules"
        relocated.mkdir(exist_ok=True)
        copy = relocated / module.name
        shutil.copy2(module, copy)
        env = dict(self.env)
        try:
            self.env["QORE_MODULE_DIR"] = str(relocated)
            self.assertEqual("42\n", self.run_tool(aot.QORE, "-l", "ReproProbe", "-e",
                                                    "printf(\"%d\\n\", answer());"))
        finally:
            self.env.clear()
            self.env.update(env)
            copy.unlink()

    def test_object_link_uses_build_header_sidecar_and_rpath_policy(self):
        self.configure_link(False)
        source = self.root / "main.q"
        source.write_text('%modern\nint sub main() { printf("42\\n"); return 0; }\n')
        objects = self.root / "objects"
        objects.mkdir()
        self.run_tool(aot.QCC, "-c", f"--output-dir={objects}", source)
        inputs = list(objects.glob("*.qo"))
        self.assertEqual(1, len(inputs))
        exe = self.root / "linked program"
        output = self.run_tool(aot.QCC, "-v", "-o", exe, *inputs)
        if (aot.QCC.parent / "qcc-build-paths.conf").is_file():
            self.assertIn(str(aot.QCC.parent / "include"), output)
            relative = (aot.QCC.parent / "qcc-build-paths.conf").read_text().splitlines()[1]
            self.assertIn(str(aot.QCC.parent / relative), output)
        self.assert_rpath(exe, False)
        self.assertEqual("42\n", self.run_tool(exe))

        if (aot.QCC.parent / "qcc-build-paths.conf").is_file():
            # An unrelated build root with a separate source/include directory
            # must work without the original paths compiled into qcc.
            relocated = self.root / "relocated build"
            relocated.mkdir()
            (relocated / "libqore.so").symlink_to(aot.QCC.parent / "libqore.so")
            (relocated / "include").symlink_to(aot.QCC.parent / "include", target_is_directory=True)
            headers = self.root / "separate headers"
            headers.symlink_to(ROOT / "include", target_is_directory=True)
            (relocated / "qcc-build-paths.conf").write_text("qcc-build-paths-v1\n../separate headers\n")
            self.env["QORE_LIBDIR"] = str(relocated)
            output = self.run_tool(aot.QCC, "-v", "-o", exe, *inputs)
            self.assertIn(str(relocated / "../separate headers"), output)
            self.assertNotIn("include dir: " + str(ROOT / "include"), output)
            self.assert_rpath(exe, False)
            self.assertEqual("42\n", self.run_tool(exe))

    def test_multiple_module_objects_with_quoted_paths(self):
        # a module linked from objects has no runpath either, with the policy that gives executables one (qore#9453)
        self.configure_link(True)
        source = self.root / "ReproProbe"
        source.mkdir()
        (source / "ReproProbe.qm").write_text(aot.HEADER)
        (source / "answer.qc").write_text('public int sub answer() { return 42; }\n')
        objects = self.root / "objects"
        objects.mkdir()
        inputs = []
        for name in ("ReproProbe.qm", "answer.qc"):
            output = objects / (name + ".qo")
            self.run_tool(aot.QCC, "-c", f"--context={source}", "-o", output, source / name)
            inputs.append(output)
        output_dir = self.root / "multi's output, spaces"
        output_dir.mkdir()
        output = output_dir / "ReproProbe.qmod"
        self.run_tool(aot.QCC, "-m", "--from-objects", f"--context={source}", "-o", output, *inputs)
        self.assert_rpath(output, False)
        self.env["QORE_MODULE_DIR"] = str(output_dir)
        self.assertEqual("42\n", self.run_tool(aot.QORE, "-l", "ReproProbe", "-e", "printf(\"%d\\n\", answer());"))
        self.assert_relocated_module_loads(output)

    def test_explicit_runtime_path_is_kept(self):
        """A runpath that the link configuration gives on purpose is kept in a module (qore#9453)

        qcc itself gives a module no runpath, whatever the policy; a runpath in the configured linker options, as a
        packager can give one, is the module's only runpath, and the qcc directory is not in the module.
        """
        intentional = "/opt/qore-intentional-runpath"
        module = self.root / "ReproProbe.qm"
        module.write_text(aot.HEADER + 'public int sub answer() { return 42; }\n')
        # the context directory of a module's sources has the module's name
        source = self.root / "sources" / "ReproProbe"
        source.mkdir(parents=True)
        (source / "ReproProbe.qm").write_text(aot.HEADER)
        (source / "answer.qc").write_text('public int sub answer() { return 42; }\n')
        output_dir = self.root / "explicit"
        output_dir.mkdir()
        config = self.root / "aot-link.conf"
        for enabled in (False, True):
            config.write_text("cxx=c++\n" + ("" if enabled else "emit_rpath=0\n")
                              + f"dynamic_libs='-Wl,-rpath,{intentional}'\n")
            self.env["QORE_AOT_LINK_CONF"] = str(config)
            flat = output_dir / "ReproProbe.qmod"
            self.run_tool(aot.QCC, "-m", "-o", flat, module)
            objects = self.root / f"objects-{enabled}"
            objects.mkdir()
            inputs = []
            for name in ("ReproProbe.qm", "answer.qc"):
                output = objects / (name + ".qo")
                self.run_tool(aot.QCC, "-c", f"--context={source}", "-o", output, source / name)
                inputs.append(output)
            linked = output_dir / "linked" / "ReproProbe.qmod"
            linked.parent.mkdir(exist_ok=True)
            self.run_tool(aot.QCC, "-m", "--from-objects", f"--context={source}", "-o", linked, *inputs)
            for path in (flat, linked):
                dynamic = self.run_tool("readelf", "-d", path)
                runpaths = re.findall(r"\((?:RUNPATH|RPATH)\)\s+Library r(?:un)?path: \[(.*)\]", dynamic)
                self.assertEqual([intentional], runpaths, f"{path} (emit_rpath={enabled}): {dynamic}")
                strings = self.run_tool("readelf", "--string-dump=.dynstr", path)
                self.assertNotIn(str(aot.QCC.parent), strings)
                self.env["QORE_MODULE_DIR"] = str(path.parent)
                self.assertEqual("42\n", self.run_tool(aot.QORE, "-l", "ReproProbe", "-e",
                                                        "printf(\"%d\\n\", answer());"))

    def test_http_retry_before_connection_close_callback(self):
        source = self.root / "http-close-race.cpp"
        source.write_text(r'''#include <qore/Qore.h>
#include <qore/HttpClientConnection.h>
#include <qore/HttpClientConnectionManager.h>
#include <cstring>

class ClosingConnection : public HttpClientConnectionBase {
public:
    explicit ClosingConnection(const char* error, bool reused) : error(error) {
        if (reused) {
            setServedRequest();
        }
    }
    QoreHashNode* submitRequest(const char*, const char*, const QoreHashNode*, const void*, size_t,
            ExceptionSink* xsink, HttpClientEventSink*) override {
        // The protocol poll operation can report closure before its callback updates the pooled connection.
        xsink->raiseException(error, "protocol closed before connection-state callback");
        return nullptr;
    }
private:
    const char* error;
};

class RetryManager : public HttpClientConnectionManagerBase {
public:
    RetryManager(ExceptionSink* xsink, const char* error, bool reused)
        : HttpClientConnectionManagerBase(Options(), xsink), connection(new ClosingConnection(error, reused)) {
    }
    ~RetryManager() override {
        ExceptionSink xsink;
        connection->deref(&xsink);
    }
    HttpClientConnectionBase* acquireConnectionRef(const char*, const char*, int, ExceptionSink*) override {
        ++acquired;
        // the caller gets a reference of its own
        connection->ref();
        return connection;
    }
    void releaseConnection(HttpClientConnectionBase*) override {
        ++released;
    }
    void closeAndEvict(HttpClientConnectionBase*, ExceptionSink*) override {
        ++evicted;
    }
    HttpClientConnectionBase* createConnection(const std::string&, const char*, int, bool,
            ExceptionSink* xsink, bool) override {
        xsink->raiseException("TEST-ERROR", "unexpected connection creation");
        return nullptr;
    }
    int acquired = 0;
    int released = 0;
    int evicted = 0;
private:
    ClosingConnection* connection;
};

int main() {
    qore_init(QL_MIT);
    bool ok = true;
    for (const char* error : {"HTTP1-CONNECTION-CLOSED", "HTTP2-CONNECTION-CLOSED", "SOCKET-CLOSED",
            "HTTP1-CAPACITY-ERROR"}) {
        for (const char* method : {"GET", "HEAD", "POST"}) {
            for (bool reused : {false, true}) {
                ExceptionSink xsink;
                RetryManager manager(&xsink, error, reused);
                bool closed = strcmp(error, "HTTP1-CAPACITY-ERROR");
                // a request that a closed connection refused at its submit was never sent, so it is repeated once on
                // a new connection whatever its method (RFC 9110 section 9.2.2, qore#7385)
                int expected = closed && reused ? 2 : 1;
                ReferenceHolder<QoreHashNode> result(manager.request(method, "http", "127.0.0.1", 1, "/",
                    nullptr, nullptr, 0, 100, &xsink), &xsink);
                bool passed = !result && xsink && manager.acquired == expected && manager.released == expected
                    && manager.evicted == (closed ? expected : 0);
                if (!passed) {
                    fprintf(stderr, "%s %s reused=%d: acquire=%d release=%d evict=%d expected=%d\n",
                        error, method, reused, manager.acquired, manager.released, manager.evicted, expected);
                }
                ok = ok && passed;
                xsink.clear();
            }
        }
    }
    qore_cleanup();
    return ok ? 0 : 1;
}
''')
        output = self.root / "http-close-race"
        self.run_tool("c++", "-std=c++20", f"-I{aot.QCC.parent}/include", f"-I{ROOT}/include",
                      source, f"-L{aot.QCC.parent}", "-lqore", "-o", output)
        self.run_tool(output)

    def test_http_virtual_acquire_with_warning_sink(self):
        source = self.root / "http-acquire.cpp"
        source.write_text(r'''#include <qore/Qore.h>
#include <qore/HttpClientConnectionManager.h>
#include <qore/intern/HttpClientEventSink.h>
#include <chrono>
#include <thread>

class HookManager : public HttpClientConnectionManagerBase {
public:
    HookManager(ExceptionSink* xsink) : HttpClientConnectionManagerBase(Options(), xsink) {}
    HttpClientConnectionBase* acquireConnectionRef(const char* scheme, const char* host, int port,
            ExceptionSink* xsink) override {
        if (nested) {
            return HttpClientConnectionManagerBase::acquireConnectionRef(scheme, host, port, xsink);
        }
        ++acquired;
        // A nested request with no warning sink must not report its connect to the outer request.
        nested = true;
        ReferenceHolder<QoreHashNode> result(request("GET", scheme, host, port, "/nested",
            nullptr, nullptr, 0, 100, xsink), xsink);
        nested = false;
        xsink->clear();
        xsink->raiseException("ACQUIRE-ERROR", "refused by manager");
        return nullptr;
    }
    HttpClientConnectionBase* createConnection(const std::string&, const char*, int, bool,
            ExceptionSink* xsink, bool) override {
        ++created;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        xsink->raiseException("TEST-ERROR", "connection refused");
        return nullptr;
    }
    bool nested = false;
    int acquired = 0;
    int created = 0;
};

int main() {
    qore_init(QL_MIT);
    bool ok = true;
    {
        ExceptionSink xsink;
        HookManager manager(&xsink);
        HttpClientEventSink sink(1);
        Queue* warnings = new Queue;
        sink.setWarningQueue(&xsink, 1, 0, warnings, QoreValue());
        ReferenceHolder<QoreHashNode> result(manager.request("GET", "http", "127.0.0.1", 1, "/",
            nullptr, nullptr, 0, 100, &xsink, &sink), &xsink);
        ok = !result && xsink && manager.acquired == 1 && manager.created == 1;
        xsink.clear();
        QoreChannel* channel = nullptr;
        auto id = manager.requestStreaming("GET", "http", "127.0.0.1", 1, "/",
            nullptr, nullptr, 0, channel, &xsink, &sink);
        ok = ok && id == -1 && xsink && !channel && manager.acquired == 2 && manager.created == 2;
        ok = ok && !warnings->size();
        sink.clearWarningQueue(&xsink);
        xsink.clear();
    }
    qore_cleanup();
    return ok ? 0 : 1;
}
''')
        output = self.root / "http-acquire"
        self.run_tool("c++", "-std=c++20", f"-I{aot.QCC.parent}/include", f"-I{ROOT}/include",
                      source, f"-L{aot.QCC.parent}", "-lqore", "-o", output)
        self.run_tool(output)

    def test_http_streaming_compatibility_overload(self):
        source = self.root / "http-abi.cpp"
        source.write_text(r'''#include <qore/Qore.h>
#include <qore/HttpClientConnectionManager.h>
#include <cstring>

int main() {
    qore_init(QL_MIT);
    bool ok = true;
    {
        ExceptionSink xsink;
        HttpClientConnectionManagerBase::Options options;
        HttpClientConnectionManagerBase manager(options, &xsink);
        ok = !xsink;
        manager.closeAll(&xsink);
        ok = ok && !xsink;
        QoreChannel* channel = nullptr;
        auto result = manager.requestStreaming("GET", "http", "127.0.0.1", 1, "/",
            nullptr, nullptr, 0, channel, &xsink);
        ok = ok && result == -1 && xsink && !channel;
        if (xsink) {
            ok = ok && !strcmp(xsink.getExceptionErr().get<const QoreStringNode>()->c_str(),
                "HTTPCLIENT-SHUTDOWN");
            xsink.clear();
        }
        bool reused = false;
        result = manager.requestStreaming("GET", "http", "127.0.0.1", 1, "/",
            nullptr, nullptr, 0, channel, &xsink, nullptr, &reused);
        ok = ok && result == -1 && xsink && !channel && !reused;
        if (xsink) {
            ok = ok && !strcmp(xsink.getExceptionErr().get<const QoreStringNode>()->c_str(),
                "HTTPCLIENT-SHUTDOWN");
            xsink.clear();
        }
    }
    qore_cleanup();
    return ok ? 0 : 1;
}
''')
        output = self.root / "http-abi"
        # Build-generated headers precede public source headers as in qcc's SDK discovery.
        self.run_tool("c++", "-std=c++20", f"-I{aot.QCC.parent}/include", f"-I{ROOT}/include",
                      source, f"-L{aot.QCC.parent}", "-lqore", "-o", output)
        self.run_tool(output)


if __name__ == "__main__":
    unittest.main()
