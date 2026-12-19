#!/usr/bin/env python3
"""Keep imported documentation out of navigation while retaining cross-references.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from html.parser import HTMLParser
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET


ROOT = Path(__file__).resolve().parents[3]
CMAKE = os.environ.get('CMAKE_EXECUTABLE', 'cmake')
DOXYGEN = os.environ.get('DOXYGEN_EXECUTABLE') or shutil.which('doxygen')
TEMPLATES = (
    'doxygen/Doxyfile.in',
    'doxygen/lang/Doxyfile.in', 'doxygen/lang/Doxyfile.tmpl',
    'doxygen/lib/Doxyfile.in', 'doxygen/lib/Doxyfile.tmpl',
    'doxygen/modules/Doxyfile.in', 'doxygen/modules/Doxyfile.cmake.in',
    'doxygen/qlib/Doxyfile.in', 'doxygen/qlib/Doxyfile.tmpl',
    'doxygen/qlib/Doxyfile.cmake.tmpl',
)


class Links(HTMLParser):
    def __init__(self, text):
        super().__init__()
        self.hrefs = []
        self.feed(text)

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if tag == 'a' and 'href' in attrs:
            self.hrefs.append(attrs['href'])


class ModuleDocNavigationTest(unittest.TestCase):
    def run_command(self, command, cwd):
        result = subprocess.run(command, cwd=cwd, capture_output=True, text=True, timeout=60)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertEqual('', result.stderr)

    def test_templates_disable_imported_page_and_group_indexes(self):
        for template in TEMPLATES:
            for setting in ('EXTERNAL_PAGES', 'EXTERNAL_GROUPS'):
                with self.subTest(template=template, setting=setting):
                    values = re.findall(rf'^{setting}\s*=\s*(\S+)',
                                        (ROOT / template).read_text(), re.MULTILINE)
                    self.assertEqual(['NO'], values)

    def test_templates_render_one_graph_per_dot_process(self):
        # qore#9010: batched dot runs make graph_legend.svg non-reproducible with Doxygen 1.17; templates that CMake
        # or qdx configures carry the setting through a placeholder that is only set for Doxygen 1.17 or later
        forms = {'.in': '@QORE_DOXYGEN_DOT_BATCH@', '.cmake.tmpl': '{dot_batch_size}',
                 '.tmpl': 'DOT_BATCH_SIZE         = 1'}
        for template in TEMPLATES:
            with self.subTest(template=template):
                expected = next(line for suffix, line in forms.items() if template.endswith(suffix))
                text = (ROOT / template).read_text()
                lines = [line for line in text.splitlines() if 'DOT_BATCH_SIZE' in line and not line.startswith('#')
                         or line in forms.values()]
                self.assertEqual([expected], lines)

    def dot_batch_configuration(self, directory, settings, template='@QORE_DOXYGEN_DOT_BATCH@\n'):
        root = Path(directory)
        (root / 'Doxyfile.in').write_text(template)
        (root / 'configure.cmake').write_text(f'''include("{ROOT}/cmake/QoreMacros.cmake")
{settings}
_qore_doxygen_dot_batch_size(size)
file(WRITE "{root}/size" "${{size}}")
qore_configure_module_doxygen("{root}/Doxyfile.in" "{root}/Doxyfile")
''')
        self.run_command([CMAKE, '-P', 'configure.cmake'], root)
        return (root / 'size').read_text(), (root / 'Doxyfile').read_text()

    def test_dot_batch_size_requires_doxygen_1_17(self):
        with tempfile.TemporaryDirectory(prefix='qore dot batch ') as directory:
            root = Path(directory)
            fake = root / 'fake doxygen'
            fake.write_text('#!/bin/sh\necho "$FAKE_DOXYGEN_VERSION"\n')
            fake.chmod(0o755)
            for settings, expected in (
                    ('set(DOXYGEN_VERSION 1.15.0)', ''),
                    ('set(DOXYGEN_VERSION 1.16.1)', ''),
                    ('set(DOXYGEN_VERSION 1.17.0)', '1'),
                    ('set(DOXYGEN_VERSION 1.17)', '1'),
                    ('set(DOXYGEN_VERSION 2.0.0)', '1'),
                    # DOXYGEN_VERSION takes precedence over the executable
                    (f'set(DOXYGEN_VERSION 1.16.0)\nset(DOXYGEN_EXECUTABLE "{fake}")\n'
                     'set(ENV{FAKE_DOXYGEN_VERSION} "1.17.0")', ''),
                    # without DOXYGEN_VERSION, the executable reports its version
                    (f'set(DOXYGEN_EXECUTABLE "{fake}")\nset(ENV{{FAKE_DOXYGEN_VERSION}} "1.17.0 (abc123)")', '1'),
                    (f'set(DOXYGEN_EXECUTABLE "{fake}")\nset(ENV{{FAKE_DOXYGEN_VERSION}} "1.9.8")', ''),
                    # unknown or unusable Doxygen: omit the setting, which older versions warn about
                    (f'set(DOXYGEN_EXECUTABLE "{fake}")\nset(ENV{{FAKE_DOXYGEN_VERSION}} "unknown")', ''),
                    (f'set(DOXYGEN_EXECUTABLE "{root}/missing")', ''),
                    ('set(DOXYGEN_EXECUTABLE DOXYGEN_EXECUTABLE-NOTFOUND)', ''),
                    ('', '')):
                with self.subTest(settings=settings):
                    size, config = self.dot_batch_configuration(directory, settings)
                    self.assertEqual(expected, size)
                    self.assertEqual('DOT_BATCH_SIZE         = 1\n' if expected else '\n', config)

    def test_external_template_without_dot_batch_placeholder(self):
        # A module can bring its own template predating the SDK placeholder (#9034).
        template = 'PROJECT_NAME = "@module_name@"\n# DOT_BATCH_SIZE = 8\n'
        settings = 'set(module_name Example)\n'
        configured = template.replace('@module_name@', 'Example')
        with tempfile.TemporaryDirectory(prefix='external module ') as directory:
            for version in ('', '1.16', '1.17', '1.18'):
                with self.subTest(version=version):
                    _, config = self.dot_batch_configuration(
                        directory, settings + f'set(DOXYGEN_VERSION "{version}")', template)
                    self.assertEqual(configured, config[:len(configured)])
                    self.assertEqual(['DOT_BATCH_SIZE         = 1'] if version in ('1.17', '1.18') else [],
                                     config[len(configured):].strip().splitlines())
            explicit = '  DOT_BATCH_SIZE = 1\n'
            _, config = self.dot_batch_configuration(directory, settings + 'set(DOXYGEN_VERSION 1.17)',
                                                     template + explicit)
            self.assertEqual(configured + explicit, config)

    def test_dot_batch_size_caches_doxygen_version(self):
        with tempfile.TemporaryDirectory(prefix='qore dot batch cache ') as directory:
            root = Path(directory)
            count_file = root / 'count.txt'
            fake1 = root / 'fake-doxygen-1'
            fake1.write_text(f'#!/bin/sh\necho x >> "{count_file}"\necho "1.17.0"\n')
            fake1.chmod(0o755)
            fake2 = root / 'fake-doxygen-2'
            fake2.write_text(f'#!/bin/sh\necho y >> "{count_file}"\necho "1.16.1"\n')
            fake2.chmod(0o755)
            (root / 'check.cmake').write_text(f'''include("{ROOT}/cmake/QoreMacros.cmake")
set(DOXYGEN_EXECUTABLE "{fake1}")
_qore_doxygen_dot_batch_size(s1)
_qore_doxygen_dot_batch_size(s2)
_qore_doxygen_dot_batch_size(s3)
set(DOXYGEN_EXECUTABLE "{fake2}")
_qore_doxygen_dot_batch_size(s4)
_qore_doxygen_dot_batch_size(s5)
file(WRITE "{root}/out.txt" "${{s1}},${{s2}},${{s3}},${{s4}},${{s5}}")
''')
            self.run_command([CMAKE, '-P', 'check.cmake'], root)
            self.assertEqual('1,1,1,,', (root / 'out.txt').read_text())
            self.assertEqual(['x', 'y'], count_file.read_text().splitlines())

    @unittest.skipUnless(DOXYGEN, 'Doxygen is required')
    def test_templates_have_no_obsolete_settings(self):
        # Doxygen warns about each setting that it no longer has, which fails a documentation build that treats
        # warnings as errors; doxygen -x reads a configuration file and reports them
        for template in TEMPLATES:
            with self.subTest(template=template):
                result = subprocess.run([DOXYGEN, '-x', str(ROOT / template)], capture_output=True, text=True,
                                        timeout=60)
                self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                self.assertNotIn('has become obsolete', result.stderr)

    @unittest.skipUnless(DOXYGEN, 'Doxygen is required')
    def test_external_references_resolve_without_importing_navigation(self):
        for destination in ('https://example.invalid/foreign', '../../foreign/html'):
            with self.subTest(destination=destination), tempfile.TemporaryDirectory(
                    prefix='qore module navigation ') as directory:
                root = Path(directory)
                source = root / 'source'
                (source / 'docs').mkdir(parents=True)
                shutil.copyfile(ROOT / 'doxygen/footer_template.html', source / 'docs/footer_template.html')
                (root / 'foreign.h').write_text('''/** @page foreign_guide Foreign Guide
@section foreignintro Foreign Introduction
Imported guide body.
*/
/** @defgroup foreign_group Foreign Group
Imported group body.
*/
/** Imported API class. */
class ForeignApi {};
''')
                (root / 'foreign.Doxyfile').write_text(f'''INPUT = "{root}/foreign.h"
GENERATE_HTML = NO
GENERATE_LATEX = NO
GENERATE_TAGFILE = "{root}/foreign.tag"
QUIET = YES
WARN_AS_ERROR = YES
''')
                self.run_command([DOXYGEN, 'foreign.Doxyfile'], root)
                (source / 'local.h').write_text('''/** @mainpage Local Module

@tableofcontents

@section localintro Local Introduction

See @ref foreignintro "Imported module", @ref ForeignApi "Imported API",
and @ref foreign_group "Imported group".

- @subpage local_guide
*/
/** @page local_guide Local Guide
Local guide body.
*/
/** @page local_reference Local Reference
Local reference body.
*/
/** @defgroup local_group Local Group
Local group body.
*/
''')
                (root / 'configure.cmake').write_text(f'''cmake_minimum_required(VERSION 3.14)
include("{ROOT}/cmake/QoreMacros.cmake")
set(CMAKE_SOURCE_DIR "{source}")
set(CMAKE_BINARY_DIR "{root}")
set(module_name local)
set(CURRENT_MODULE_NAME local)
set(VERSION_MAJOR 1)
set(VERSION_MINOR 0)
set(VERSION_PATCH 0)
set(_dox_input "\\\"{source}/local.h\\\"")
set(_dox_output "{root}/output")
set(QORE_DOXYGEN_TAGFILE "{root}/foreign.tag")
set(QORE_DOXYGEN_TAG_URL "{destination}")
qore_configure_module_doxygen("{ROOT}/doxygen/Doxyfile.in" "{root}/Doxyfile")
file(APPEND "{root}/Doxyfile" "\\nWARN_AS_ERROR = YES\\n")
''')
                self.run_command([CMAKE, '-P', 'configure.cmake'], root)
                self.run_command([DOXYGEN, 'Doxyfile'], root)
                html = root / 'output/html'
                navigation = ('navtreedata.js', 'index.js', 'pages.js', 'modules.js', 'topics.js')
                nav = '\n'.join((html / name).read_text() for name in navigation if (html / name).exists())
                self.assertIn('local_reference.html', nav)
                self.assertIn('group__local__group.html', nav)
                self.assertIn('local_reference.html', (html / 'pages.html').read_text())
                for filename in (*navigation, 'pages.html', 'modules.html', 'topics.html'):
                    path = html / filename
                    if path.exists():
                        text = path.read_text()
                        self.assertNotIn(destination, text, filename)
                        self.assertNotIn('Foreign Guide', text, filename)
                        self.assertNotIn('Foreign Group', text, filename)
                targets = {compound.findtext('name'): compound.findtext('filename')
                           for compound in ET.parse(root / 'foreign.tag').findall('compound')}
                links = Links((html / 'index.html').read_text()).hrefs
                self.assertIn('local_guide.html', links)
                self.assertTrue((html / 'local_guide.html').is_file())
                for name, anchor in (('foreign_guide', '#foreignintro'), ('ForeignApi', ''), ('foreign_group', '')):
                    filename = targets[name]
                    if not filename.endswith('.html'):
                        filename += '.html'
                    self.assertIn(f'{destination}/{filename}{anchor}', links)


if __name__ == '__main__':
    unittest.main()
