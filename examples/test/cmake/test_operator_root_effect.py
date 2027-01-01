#!/usr/bin/env python3
# Copyright 2026 Qore Technologies, s.r.o.; SPDX-License-Identifier: MIT
"""Compile and execute the real operator template classes with strict address diagnostics."""
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile
import unittest

import qore_build_flags

ROOT = Path(__file__).resolve().parents[3]
BUILD = Path(os.environ.get('QORE_TEST_BUILD_DIR', ROOT / 'build')).resolve()
INCLUDE = Path(os.environ.get('QORE_TEST_INCLUDE_DIR', ROOT / 'include')).resolve()
HEADER = 'qore/intern/QoreOperatorNode.h'
FIXTURE = ROOT / 'examples/test/cmake/operator_root_effect.cpp'
COMPILER = shlex.split(os.environ.get('CXX', 'c++'))


def is_gcc():
    """Returns True if the compiler is GCC: Clang defines __GNUC__ too"""
    macros = subprocess.run([*COMPILER, '-dM', '-E', '-x', 'c++', os.devnull], capture_output=True, text=True,
                            check=True).stdout.splitlines()
    return (any(line.startswith('#define __GNUC__ ') for line in macros)
            and not any(line.startswith('#define __clang__ ') for line in macros))


class OperatorRootEffectTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if os.environ.get('QORE_TEST_OUTPUT_DIR'):
            cls.output = Path(os.environ['QORE_TEST_OUTPUT_DIR']).resolve()
            cls.output.mkdir(parents=True)
        else:
            temporary = tempfile.TemporaryDirectory(prefix='qore-operator-effects-')
            cls.addClassCleanup(temporary.cleanup)
            cls.output = Path(temporary.name)
        cls.receipts = []
        source = (ROOT / 'lib/AbstractQoreNode.cpp').read_text()
        body = re.search(r'^int AbstractQoreNode::parseInit\([^\n]*\{\n.*?^\}', source, re.M | re.S)
        if body is None:
            raise AssertionError('missing actual default parse implementation')
        # ParseNode's inline parseInit is another vtable entry of these internal-header fixtures. Its lexical
        # helpers are hidden in libqore too, so include their real definitions, including their parse-only TLS.
        policy = re.search(r'^static thread_local LexicalParsePolicyHelper\* current_lexical_parse_policy = nullptr;'
            r'\n.*?^void ParseNode::bindSemanticPolicy\([^\n]*\{\n.*?^\}', source, re.M | re.S)
        if policy is None:
            raise AssertionError('missing actual lexical parse policy implementations')
        debug_entry = re.search(r'^#ifndef NDEBUG\nthread_local constinit const AbstractQoreNode\* '
            r'qore_parse_init_entry'
            r' = nullptr;\n#endif', (ROOT / 'lib/QoreLib.cpp').read_text(), re.M)
        if debug_entry is None:
            raise AssertionError('missing actual debug parse entry definition')
        narrowed = re.search(r'^void ParseNode::markNarrowedType\([^\n]*\{\n.*?^\}',
            (ROOT / 'lib/QoreLib.cpp').read_text(), re.M | re.S)
        if narrowed is None:
            raise AssertionError('missing actual narrowed type marking')
        (cls.output / 'operator-base-parse.inc').write_text(body.group(0) + '\n' + policy.group(0) + '\n'
            + debug_entry.group(0) + '\n' + narrowed.group(0) + '\n')
        text = (ROOT / 'include' / HEADER).read_text()
        original, count = re.subn(r'        if constexpr \(std::is_convertible_v<const T\*, const LValueOperatorNode\*>\) \{\n'
            r'            return true;\n        \} else \{\n'
            r'            return dynamic_cast<const LValueOperatorNode\*>\(this\) != nullptr;\n        \}',
            '        return dynamic_cast<const LValueOperatorNode*>(this);', text)
        if count != 4:
            raise AssertionError('expected all four operator template bodies')
        for name, data in [('baseline', original), ('fixed', text)]:
            path = cls.output / name / HEADER
            path.parent.mkdir(parents=True)
            path.write_text(data)

    @classmethod
    def invoke(cls, name, command):
        p = subprocess.run(command, capture_output=True, text=True)
        (cls.output / (name + '.stdout')).write_text(p.stdout)
        (cls.output / (name + '.stderr')).write_text(p.stderr)
        cls.receipts.append({'name': name, 'command': command, 'exit_code': p.returncode})
        (cls.output / 'commands.json').write_text(json.dumps(cls.receipts, indent=2) + '\n')
        return p

    def compile_command(self, header_dir):
        # This focused internal-header consumer checks the address diagnostic.
        # The RPM's normal compiler flags and complete package builds are separate gates.
        flags = shlex.split(os.environ.get('QORE_TEST_CXXFLAGS', '-O3 -g -DNDEBUG'))
        # Clang diagnoses unrelated mixed override annotations in the internal headers by default. This probe
        # checks the operator address diagnostic; the full build remains responsible for header warning policy.
        if not is_gcc():
            flags.append('-Wno-inconsistent-missing-override')
        # the program is linked with the build's libqore, so it targets its platform version, and the internal
        # headers include third-party headers from the build's include directories
        return [*COMPILER, *flags, *qore_build_flags.target_flags(BUILD), '-std=c++20', '-DHAVE_UNIX_CONFIG_H',
                '-Werror=address', '-I' + str(header_dir), '-I' + str(BUILD / 'include'), '-I' + str(INCLUDE),
                '-I' + str(BUILD), *qore_build_flags.include_flags(BUILD), '-I' + str(self.output)]

    # GCC's -Waddress diagnoses a comparison of an address that cannot be null, which the original template bodies
    # made; Clang has no such diagnostic for them, so it would compile the original bodies as well
    @unittest.skipUnless(is_gcc(), 'the -Waddress diagnostic of the original operator bodies is GCC\'s')
    def test_original_operator_classes_are_diagnosed(self):
        bad = self.invoke('baseline', [*self.compile_command(self.output / 'baseline'), '-c', str(FIXTURE),
            '-o', str(self.output / 'baseline.o')])
        self.assertNotEqual(0, bad.returncode)
        errors = [line for line in bad.stderr.splitlines() if 'error:' in line]
        self.assertEqual(8, len(errors), bad.stderr)
        self.assertTrue(all('[-Werror=address]' in line for line in errors), bad.stderr)

    def test_real_operator_classes(self):
        binary = self.output / 'operator-root-effect'
        good = self.invoke('fixed-compile', [*self.compile_command(self.output / 'fixed'), str(FIXTURE),
            '-L' + str(BUILD), '-Wl,-rpath,' + str(BUILD), '-lqore', '-o', str(binary)])
        self.assertEqual(0, good.returncode, good.stderr)
        self.assertEqual('', good.stderr)
        run = self.invoke('fixed-run', [str(binary)])
        self.assertEqual(0, run.returncode, run.stderr)
        self.assertEqual('PASS: 449 operator effect checks\n', run.stdout)
        self.assertEqual('', run.stderr)
        if os.environ.get('QORE_TEST_VALGRIND') == '1':
            vg = self.invoke('fixed-valgrind', ['valgrind', '--fair-sched=yes', '--error-exitcode=99',
                '--leak-check=full',
                '--show-leak-kinds=definite,indirect,possible', '--errors-for-leak-kinds=definite,indirect,possible',
                str(binary)])
            self.assertEqual(0, vg.returncode, vg.stderr)
            self.assertIn('ERROR SUMMARY: 0 errors', vg.stderr)
            for kind in ('definitely', 'indirectly', 'possibly'):
                self.assertRegex(vg.stderr, kind + r' lost:\s+0 bytes in 0 blocks')


if __name__ == '__main__':
    unittest.main()
