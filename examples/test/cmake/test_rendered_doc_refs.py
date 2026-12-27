#!/usr/bin/env python3
"""Regression tests for silent Doxygen link rendering failures and for declarations that Doxygen drops.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import importlib.util
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest


sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[3]
QPP = Path(os.environ.get("QORE_QPP_EXECUTABLE", ROOT / "build/qpp")).resolve()
CHECKER = ROOT / "doxygen/check-rendered-refs.py"
spec = importlib.util.spec_from_file_location("rendered_refs", CHECKER)
refs = importlib.util.module_from_spec(spec)
spec.loader.exec_module(refs)


class RenderedReferencesTest(unittest.TestCase):
    def test_labels_symbols_intro_targets_and_line_numbers(self):
        html = '<p>text<br>\n@ref target "A label"\n\\ref Name::method\n@subpage peerintro</p>'
        self.assertEqual([(2, '@ref target "'), (3, r'\ref Name::method'),
                          (4, '@subpage peerintro')], refs.check_html(html))

    def test_literal_examples_and_directive_descriptions(self):
        for element in ('code', 'pre', 'tt', 'script', 'style'):
            self.assertEqual([], refs.check_html(
                f'<{element}>@ref target "label"</{element}>'))
        for classes in ('fragment', 'line', 'tt', 'other fragment'):
            self.assertEqual([], refs.check_html(
                f'<div class="{classes}"><span>@ref target "label"</span></div>'))
        self.assertEqual([], refs.check_html('<p>Resolve doxygen @ref tags in descriptions.</p>'))
        self.assertEqual([(1, '@ref target "')], refs.check_html(
            '<code>@ref example "label"</code><br/><p>@ref target "label"</p>'))
        self.assertEqual([(1, '@ref target "')], refs.check_html(
            '<p class>@ref target &quot;label&quot;</p>'))

    def test_markdown_links_split_by_autolinks_and_literal_boundaries(self):
        html = '<p>Intro\n[PROJ coordinate\ntransformation library](<a href="https://proj.org">https://proj.org</a>)</p>'
        self.assertEqual([(2, '[PROJ coordinate transformation library](https://proj.org)')],
                         refs.check_html(html))
        for target in ('https://example.com', 'http://example.com', '../peer/index.html#intro',
                       '#intro', 'guide.html'):
            with self.subTest(target=target):
                self.assertEqual(1, len(refs.check_html(f'<p>[Label]({target})</p>')))
                self.assertEqual([], refs.check_html(f'<p><a href="{target}">Label</a></p>'))
        for element in ('code', 'pre', 'tt', 'script', 'style'):
            self.assertEqual([], refs.check_html(f'<{element}>[Example](https://example.com)</{element}>'))
        self.assertEqual([], refs.check_html('<div class="fragment"><span>[Example](https://example.com)</span></div>'))
        self.assertEqual([], refs.check_html('<p>[Separate</p><p>blocks](https://example.com)</p>'))
        self.assertEqual([(1, '[Before{code}after](https://example.com)')],
                         refs.check_html('<p>[Before<code>literal</code>after](https://example.com)</p>'))
        self.assertEqual([], refs.check_html('<p>[Before<pre>literal</pre>after](https://example.com)</p>'))
        self.assertEqual([(1, '[Last](https://example.com)')], refs.check_html('[Last](https://example.com)'))

    def test_inline_markdown_and_explicit_literal_markup(self):
        self.assertEqual([(1, '`field`'), (2, '**required**')],
                         refs.check_html('<p>`field`\n**required**</p>'))
        self.assertEqual([(1, '`Namespace::method()`')], refs.check_html(
            '<p>`<a href="method.html">Namespace::method()</a>`</p>'))
        for element in ('code', 'pre', 'tt', 'script', 'style'):
            self.assertEqual([], refs.check_html(f'<{element}>`field` **required** ```cpp</{element}>'))
        self.assertEqual([], refs.check_html('<p><tt>field</tt> is <b>required</b>.</p>'))
        self.assertEqual([], refs.check_html('<span class="tt">`field` **required**</span>'))
        for element in ('code', 'tt', 'span class="tt"'):
            close = element.split()[0]
            self.assertEqual([(1, '**A {code} value**')], refs.check_html(
                f'<p>**A <{element}>`field` **literal**</{close}> value**</p>'))
        self.assertEqual([], refs.check_html('<p><b>A <tt>field</tt> value</b></p>'))
        self.assertEqual([], refs.check_html('<p>`separate</p><p>blocks`</p>'))
        self.assertEqual([(1, '```cpp'), (2, '```')], refs.check_html('<p>```cpp</p>\n<p>```</p>'))
        self.assertEqual([(2, '`first`'), (3, '`second`'), (4, '**third**')],
                         refs.check_html('<p>intro\n`first`\n`sec<a href="x">ond</a>`\n**third**</p>'))

    def test_cli_subpages_symlinks_and_missing_input(self):
        with tempfile.TemporaryDirectory(prefix='qore-rendered-refs-') as directory:
            root = Path(directory)
            (root / 'index.html').write_text('<a href="guide.html">Guide</a>')
            (root / 'guide.html').write_text('<p>@ref peerintro "Peer module"</p>')
            (root / 'alias').symlink_to(root, target_is_directory=True)
            result = subprocess.run([sys.executable, str(CHECKER), str(root)],
                                    text=True, capture_output=True, timeout=10)
            self.assertEqual(1, result.returncode)
            self.assertIn('guide.html:1:', result.stderr)
            self.assertIn('Checked 2 HTML files; 1 unprocessed', result.stdout)
            (root / 'guide.html').write_text('<p>[Peer](../Peer/html/index.html#peerintro)</p>')
            result = subprocess.run([sys.executable, str(CHECKER), str(root)],
                                    text=True, capture_output=True, timeout=10)
            self.assertEqual(1, result.returncode)
            self.assertIn('[Peer](../Peer/html/index.html#peerintro)', result.stderr)
            for markup in ('`field_name`', '**required**'):
                (root / 'guide.html').write_text(f'<p>{markup}</p>')
                result = subprocess.run([sys.executable, str(CHECKER), str(root)],
                                        text=True, capture_output=True, timeout=10)
                self.assertEqual(1, result.returncode)
                self.assertIn(markup, result.stderr)
            (root / 'guide.html').write_text('<a href="index.html#peerintro">Peer module</a>')
            result = subprocess.run([sys.executable, str(CHECKER), str(root)],
                                    text=True, capture_output=True, timeout=10)
            self.assertEqual(0, result.returncode, result.stderr)
            result = subprocess.run([sys.executable, str(CHECKER), str(root / 'missing')],
                                    text=True, capture_output=True, timeout=10)
            self.assertEqual(2, result.returncode)
            self.assertIn('does not exist', result.stderr)
            empty = root / 'empty'
            empty.mkdir()
            result = subprocess.run([sys.executable, str(CHECKER), str(empty)],
                                    text=True, capture_output=True, timeout=10)
            self.assertEqual(2, result.returncode)
            self.assertIn('no rendered HTML files', result.stderr)

    def test_real_doxygen_raw_html_and_safe_syntax(self):
        doxygen = os.environ.get('DOXYGEN_EXECUTABLE') or shutil.which('doxygen')
        if not doxygen:
            self.skipTest('Doxygen is required for the rendered documentation test')
        with tempfile.TemporaryDirectory(prefix='qore-doxygen-refs-') as directory:
            root = Path(directory)
            (root / 'pages.dox').write_text(r'''/** @mainpage Example
@section peerintro Peer introduction
@subpage guide
*/
/** @page guide Guide
@htmlonly @ref peerintro "Peer module" @endhtmlonly
@ref peerintro "A complete single-line link label"
[External reference](https://example.com)
`field_name` and **required**
An example: **A \c field_name value**
```cpp
int example = 42;
```
<tt>\\</tt> or <tt>/</tt>; HL7 sequence <tt>\\F\\</tt>.
@ref peerintro "After backslashes"
@par Config keys
From @ref peerintro "Reference below the paragraph title".
@code
// @ref peerintro "Intentional example"
@endcode
*/
''')
            config = root / 'Doxyfile'
            config.write_text(f'''PROJECT_NAME = Example
INPUT = "{root / 'pages.dox'}"
OUTPUT_DIRECTORY = "{root / 'output'}"
GENERATE_LATEX = NO
QUIET = YES
MARKDOWN_SUPPORT = NO
WARN_AS_ERROR = FAIL_ON_WARNINGS
''')
            result = subprocess.run([doxygen, str(config)], text=True,
                                    capture_output=True, timeout=30)
            self.assertEqual(0, result.returncode, result.stdout + result.stderr)
            self.assertEqual('', result.stderr)
            html = (root / 'output/html/guide.html').read_text()
            self.assertEqual(7, len(refs.check_html(html)))
            for label in ('A complete single-line link label', 'After backslashes',
                          'Reference below the paragraph title'):
                self.assertRegex(html, rf'href="[^"]*#peerintro"[^>]*>{label}</a>')
            self.assertRegex(html, r'<(?:code|span class="tt")>\\F\\</(?:code|span)>')
            source = root / 'pages.dox'
            source.write_text(source.read_text().replace(
                '@htmlonly @ref peerintro "Peer module" @endhtmlonly',
                '@ref peerintro "Peer module"').replace(
                '[External reference](https://example.com)',
                '<a href="https://example.com">External reference</a>').replace(
                '`field_name` and **required**', '<tt>field_name</tt> and <b>required</b>').replace(
                r'**A \c field_name value**', '<b>A <tt>field_name</tt> value</b>').replace(
                '```cpp\nint example = 42;\n```', '@code{.cpp}\nint example = 42;\n@endcode'))
            result = subprocess.run([doxygen, str(config)], text=True,
                                    capture_output=True, timeout=30)
            self.assertEqual(0, result.returncode, result.stdout + result.stderr)
            self.assertEqual('', result.stderr)
            safe_html = (root / 'output/html/guide.html').read_text()
            self.assertEqual([], refs.check_html(safe_html))
            self.assertRegex(safe_html, r'<(?:code|span class="tt")>field_name</(?:code|span)>')
            self.assertIn('<b>required</b>', safe_html)
            self.assertRegex(safe_html, r'href="https://example.com"[^>]*>External reference</a>')
            # A quoted backslash also silently consumes the following link commands.
            source.write_text(r'''/** @mainpage Example
@section peerintro Peer introduction
@subpage guide
*/
/** @page guide Guide
Directory separator: "\" or "/". @ref peerintro "After backslashes"
*/
''')
            result = subprocess.run([doxygen, str(config)], text=True,
                                    capture_output=True, timeout=30)
            self.assertEqual(0, result.returncode, result.stdout + result.stderr)
            self.assertEqual('', result.stderr)
            self.assertTrue(refs.check_html((root / 'output/html/guide.html').read_text()))

    def test_unpaired_backticks(self):
        # each comment documents a class; the lines are where Doxygen finds the start of an unfinished code span
        for comment, lines in (
                ('text', []), ('<tt>^_`|~</tt>', [1]), (r'\c "`", a', [1]), ('a\n(<tt>``</tt>)', [2]),
                ('a `b` c', []), ('a `b\nc` d', []), ('`a``b', [1]), ('``a`b', [1]), ('``a`b``', []), (r'\`', []),
                ('a <tt>```</tt> b', []), ('``` a ` b', [1]), ('@code\n`\n@endcode', []),
                ('@verbatim ` @endverbatim', []), ('@htmlonly ` @endhtmlonly', []), ('@code\n`\n@endcode\n`', [4])):
            with self.subTest(comment=comment):
                self.assertEqual(lines, refs.unpaired_backticks(f'/** {comment}\n*/\nclass A {{\n}}\n'))
        # only documentation comments count, each on its own
        self.assertEqual([], refs.unpaired_backticks('/* ` */\n# `\nstring s = "`";\n'))
        self.assertEqual([1, 3], refs.unpaired_backticks('#! a `\nint i;\n    #! b `\nint j;\n'))
        self.assertEqual([], refs.unpaired_backticks('#! a `b\n#! c`\nint i;\n'))

    # texts with a double quote that shifts the quotes after it, so that a string takes in markup, and texts without one
    SHIFTED = (r'a \c "\\" b', r'a \c "/\\" b', r'a \c "\\\\" b', r'a "C:\\" b', r'a <tt>"\\"</tt> b', r'a \c \\", b',
               r'a \"text" b', r'a \c "\" b', r'a \c "x\" b', 'a 5" b', 'a <tt>()"</tt> b')
    # texts with markup in quotes, which shift nothing, and the markup that Doxygen shows as text
    QUOTED_MARKUP = ((r'a "see \c word" b', r'\c word'), ('a "since <i>t</i>" b', '&lt;i&gt;t&lt;/i&gt;'))
    UNSHIFTED = (r'a <tt>\\</tt> b', r'a \c \\ b', r'a \c "\\a" b', r'a \c "\"" b', r'a \c "\"a\"" b',
                 r'a \c "x==\"a\"" b', r'a \"text\" b', r"a \c '\"' b", r"a \c '\\' b", r'a <tt>\\&quot;</tt> b',
                 r'a \c "text" b', '@code\nx = "\\\\";\n@endcode', r'@verbatim "\\" @endverbatim',
                 r'a <a href="x\\">l</a> b', r'a \c "\",\"" b', r'a \c "\";\"" b', r'a \c "\" hello\"" b',
                 r'a \c "<b>x</b>" b', r'a \c "<code>: <text>" b', r'a "the \@ref x" b', 'a <tt>()&quot;</tt> b',
                 r'a @ref tgt "x \"y\"" b')
    AFTER = ' @ref tgt "Label" and \\c code'

    def test_shifted_quotes(self):
        def lines(text):
            return [line for line, _ in refs.shifted_quotes(text)]

        for text in self.SHIFTED:
            with self.subTest(text=text):
                self.assertEqual([2], lines(f'/** first\n    {text}{self.AFTER}\n*/\n'))
                # a quote without a partner takes in nothing when no quote is after it
                self.assertEqual([], lines(f'/** first\n    {text} \\c code\n*/\n'))
        for text, _ in self.QUOTED_MARKUP:
            with self.subTest(text=text):
                self.assertEqual([2], lines(f'/** first\n    {text}\n*/\n'))
        for text in self.UNSHIFTED:
            with self.subTest(text=text):
                self.assertEqual([], lines(f'/** first\n    {text}{self.AFTER}\n*/\n'))
        # the quotes of code and of other comments do not count, and each comment is reported once
        self.assertEqual([], lines('string s = "\\\\"; # "\\\\" \\c x "a"\nstring t = "a";\n'))
        self.assertEqual([], lines('/** \\c "\\\\" */\nint i;\n/** \\c "a" */\n'))
        self.assertEqual([(1, '\\c'), (3, '\\b')], refs.shifted_quotes(
            '#! \\c "\\\\", \\c "a"\nint i;\n/** \\c "\\\\" \\b x "a" \\c "\\\\" \\c "b" */\n'))
        # a string without markup loses nothing
        self.assertEqual([], lines('/** \\"a\\" of 5" or 6" */\n'))
        # an escaped quote ends the string if there is no other one; the string is the text up to the last quote
        self.assertEqual([1], lines('/** \\c "\\\\" and \\c x \\"a\\" */\n'))
        self.assertEqual([], lines('/** \\c "\\\\" and \\"a\\" \\c x */\n'))
        # a tag in a literal string counts after a quote that was meant as its end
        self.assertEqual([(1, '<b>')], refs.shifted_quotes('/** \\c "\\\\" <b>x</b> "a" */\n'))
        # an HTML tag that is cut by the end of the string is lost, too
        self.assertEqual([(1, '<a href="')], refs.shifted_quotes('/** 5" and <a href="x">y</a> */\n'))

    def test_shifted_quotes_as_doxygen_reads_them(self):
        quoted_markup = dict(self.QUOTED_MARKUP)
        texts = self.SHIFTED + self.UNSHIFTED + tuple(quoted_markup)
        with tempfile.TemporaryDirectory(prefix='qore-doxygen-quotes-') as directory:
            root = Path(directory)
            source = root / 'pages.dox'
            source.write_text('/** @page target Target\n@section tgt Section\n*/\n' + ''.join(
                f'/** @page p{i} Page\n{text}{self.AFTER}\n\n@anchor anchor{i}\n"q" @ref tgt "Second"\n*/\n'
                for i, text in enumerate(texts)))
            html, _ = self.run_doxygen(root, [source])
            for i, text in enumerate(texts):
                with self.subTest(text=text):
                    page = (html / f'p{i}.html').read_text()
                    complete = f'id="anchor{i}"' in page and '>Label</a>' in page and '>Second</a>' in page
                    self.assertEqual(text not in self.SHIFTED, complete)
                    if text in quoted_markup:
                        self.assertIn(quoted_markup[text], page)

    def test_sources_option(self):
        with tempfile.TemporaryDirectory(prefix='qore-doc-sources-') as directory:
            source = Path(directory) / 'A.qm'

            def check(text):
                source.write_text(text)
                return subprocess.run([sys.executable, '-I', str(CHECKER), '--sources', str(source)], text=True,
                                      capture_output=True, timeout=10)

            result = check('# comment\n/** \\c "\\\\" or \\c "/"\n*/\nint i;\n')
            self.assertEqual(1, result.returncode)
            self.assertIn(f'{source}:2: Doxygen reads the markup \\c as part of a quoted string', result.stderr)
            self.assertIn(r'write <tt>\\</tt> for a backslash', result.stderr)
            self.assertIn('Checked 1 source files; 1 faults', result.stdout)
            result = check('/** a ` character\n*/\nint i;\n')
            self.assertEqual(1, result.returncode)
            self.assertIn(f'{source}:1: unpaired backtick', result.stderr)
            result = check('/** <tt>\\\\</tt> or \\c "/"\n*/\nint i;\n')
            self.assertEqual((0, ''), (result.returncode, result.stderr))
            self.assertIn('Checked 1 source files; 0 faults', result.stdout)

    def test_declarations(self):
        self.assertEqual([
            ('group', 'my_group'), ('class', 'Qore::A'), ('struct', 'Qore::Thread::S'), ('class', 'Qore::T'),
            ('enum', 'Qore::E'), ('class', 'Other::B')], refs.declarations('''//! class Comment {
namespace Qore {
/** @defgroup my_group My Group
    class InComment { }; it's "text
*/
class A : public X {
public:
    const C = "class InString { /*";
    const D = ("}": '"');
    hash<auto> f(hash<auto> h = {});
};
namespace Thread {
struct S { int i; };
}
template <typename V, typename W> class T : public A<V> {
};
enum E : string { X = "}", };
}
namespace Other { class B { }; }
class Forward;
'''))

    def test_doxyfile_inputs(self):
        self.assertEqual([Path('a b/x.dox.h'), Path('y.dox.h')], refs.doxyfile_inputs(
            'INPUT = old.dox.h\nINPUT_ENCODING = UTF-8\nINPUT = p.dox "a b/x.dox.h" \\\n  y.dox.h\n'))
        self.assertEqual([], refs.doxyfile_inputs('QUIET = YES\n'))

    def write_doxyfile(self, path, inputs, output):
        """Writes a Doxyfile with the configuration of the language manual; returns the Doxygen executable"""
        doxygen = os.environ.get('DOXYGEN_EXECUTABLE') or shutil.which('doxygen')
        if not doxygen:
            self.skipTest('Doxygen is required for the rendered documentation test')
        text = (ROOT / 'doxygen/lang/Doxyfile.in').read_text()
        text = re.sub(r'^(HTML_HEADER|HTML_FOOTER|HTML_EXTRA\w*|PROJECT_LOGO)\b.*$', '', text, flags=re.M)
        text = re.sub(r'@[A-Z_]+@', '', text)
        files = ' '.join(f'"{path}"' for path in inputs)
        path.write_text(f'''{text}
INPUT = {files}
OUTPUT_DIRECTORY = "{output}"
STRIP_FROM_PATH = "{path.parent}"
GENERATE_TAGFILE =
HAVE_DOT = NO
SEARCHENGINE = NO
''')
        return doxygen

    def run_doxygen(self, root, inputs):
        """Runs Doxygen with the configuration of the language manual; returns its HTML directory and its warnings"""
        doxygen = self.write_doxyfile(root / 'Doxyfile', inputs, root / 'docs')
        result = subprocess.run([doxygen, str(root / 'Doxyfile')], cwd=root, text=True, capture_output=True,
                                timeout=600)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        return root / 'docs/html', result.stderr

    def check_doxyfile(self, root):
        return subprocess.run([sys.executable, '-I', str(CHECKER), '--doxyfile', str(root / 'Doxyfile'),
                               str(root / 'docs/html')], text=True, capture_output=True, timeout=300)

    def test_dropped_class_fails_the_check(self):
        with tempfile.TemporaryDirectory(prefix='qore-doxygen-dropped-') as directory:
            root = Path(directory)
            source = root / 'a.dox.h'
            template = '''//! main namespace
namespace Qore {
/** @defgroup my_Group My Group
*/
//! first
/** Allowed: <tt>^_%s|~</tt>
*/
class FirstClass {
};
//! template
/** text */
template <typename T> class Second {
};
//! info
/** text */
struct my_Info {
    //! member
    int i;
};
//! codes
/** text */
enum Codes {
    A = 1,
};
}
'''
            source.write_text(template % '')
            _, warnings = self.run_doxygen(root, [source])
            result = self.check_doxyfile(root)
            self.assertEqual(0, result.returncode, result.stdout + result.stderr + warnings)
            self.assertIn('Checked the declarations of 1 files; 0 missing', result.stdout)

            shutil.rmtree(root / 'docs')
            source.write_text(template % '`')
            self.run_doxygen(root, [source])
            result = self.check_doxyfile(root)
            self.assertEqual(1, result.returncode, result.stdout + result.stderr)
            self.assertIn(f'{source}: class Qore::FirstClass is not in the rendered documentation', result.stderr)

            # each kind of declaration is looked for
            html = root / 'docs/html'
            for path in html.glob('*.html'):
                path.unlink()
            (html / 'index.html').write_text('<p>empty</p>')
            result = self.check_doxyfile(root)
            for name in ('group my_Group', 'class Qore::FirstClass', 'class Qore::Second', 'struct Qore::my_Info',
                         'enum Qore::Codes'):
                self.assertIn(f'{source}: {name} is not in', result.stderr)
            self.assertIn('5 missing', result.stdout)

            (root / 'Doxyfile').write_text('INPUT = pages.dox\n')
            result = self.check_doxyfile(root)
            self.assertEqual(2, result.returncode)
            self.assertIn('no *.dox.h input', result.stderr)

    def test_docs_targets_check_their_own_run(self):
        # The docs-lang* targets of CMakeLists.txt, with the real Doxygen, several times in one build directory: Doxygen
        # leaves the pages of an earlier run in place, and they must not stand for a class that this run dropped.
        cmake = shutil.which('cmake')
        if not cmake:
            self.skipTest('CMake is required for the test of the documentation targets')
        text = (ROOT / 'CMakeLists.txt').read_text()
        setup = re.search(r'^ *set\(QORE_DOC_CHECK_DECLARATIONS COMMAND.*?(?=^ *add_custom_target)', text, re.M | re.S)
        targets = re.findall(r'^ *add_custom_target\((docs-lang[\w-]*)\n(.*?)^    \)\n', text, re.M | re.S)
        self.assertIsNotNone(setup)
        self.assertEqual(['docs-lang', 'docs-lang-final', 'docs-lang-final-fast'], [name for name, _ in targets])
        good = ''.join(f'//! brief\n/** text */\nclass {name} {{\n}};\n' for name in ('Kept', 'Dropped'))
        dropped = good.replace('/** text */\nclass Dropped', '/** a ` character */\nclass Dropped')
        self.assertNotEqual(good, dropped)
        with tempfile.TemporaryDirectory(prefix='qore-doxygen-targets-') as directory:
            root = Path(directory)
            source, build = root / 'source', root / 'build'
            (source / 'doxygen').mkdir(parents=True)
            (build / 'doxygen').mkdir(parents=True)
            shutil.copy(CHECKER, source / 'doxygen')
            header = build / 'a.dox.h'
            for name in ('initial', 'final'):
                doxygen = self.write_doxyfile(build / f'doxygen/Doxyfile.lang.{name}', [header], build / 'docs/lang')
            (source / 'qdx.py').write_text('')
            # a run that is stopped half way has written some of the pages when it ends
            stop = root / 'stop'
            (source / 'doxygen.py').write_text(f'''import pathlib, subprocess, sys
subprocess.run([{doxygen!r}, *sys.argv[1:]], check=True)
if pathlib.Path({str(stop)!r}).exists():
    pathlib.Path({str(build / 'docs/lang/html/annotated.html')!r}).unlink()
    sys.exit("stopped")
''')
            python = Path(sys.executable).as_posix()
            commands = '\n'.join(f'add_custom_target({name}\n{body})' for name, body in targets)
            commands = re.sub(r'^ *DEPENDS .*$', '', commands, flags=re.M)
            (source / 'CMakeLists.txt').write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(DocsTargets NONE)
set(Python3_EXECUTABLE "{python}")
set(DOXYGEN_EXECUTABLE "{python}" "${{CMAKE_SOURCE_DIR}}/doxygen.py")
set(QORE_QDX_COMMAND "{python}" "${{CMAKE_SOURCE_DIR}}/qdx.py")
{setup.group()}
{commands}
''')
            result = subprocess.run([cmake, '-S', str(source), '-B', str(build)], text=True, capture_output=True,
                                    timeout=120)
            self.assertEqual(0, result.returncode, result.stdout + result.stderr)

            def render(target, text, stopped=False):
                header.write_text('//! main namespace\nnamespace Qore {\n' + text + '}\n')
                if stopped:
                    stop.touch()
                result = subprocess.run([cmake, '--build', str(build), '--target', target], text=True,
                                        capture_output=True, timeout=120)
                stop.unlink(missing_ok=True)
                output = result.stdout + result.stderr
                pages = sorted(path.name for path in (build / 'docs/lang/html').glob('class_qore_1_1_*.html'))
                return result.returncode, output, pages

            page, kept = 'class_qore_1_1_dropped.html', 'class_qore_1_1_kept.html'

            def passes(target):
                code, output, pages = render(target, good)
                self.assertEqual(0, code, output)
                self.assertIn('; 0 missing in the documentation', output)
                self.assertEqual([page, kept], pages)

            def fails(target):
                code, output, pages = render(target, dropped)
                self.assertNotEqual(0, code, output)
                self.assertIn('class Qore::Dropped is not in the rendered documentation', output)
                self.assertIn('; 1 missing in the documentation', output)
                self.assertEqual([kept], pages)

            def stops(target, text):
                code, output, pages = render(target, text, stopped=True)
                self.assertNotEqual(0, code, output)
                self.assertIn('stopped', output)
                self.assertNotIn('missing in the documentation', output)
                self.assertIn(kept, pages)

            for target, _ in targets:
                with self.subTest(target=target):
                    passes(target)
                    fails(target)
                    passes(target)
                    stops(target, good)
                    fails(target)
                    stops(target, dropped)
                    passes(target)
            # the final pass after the first one, in the same directory
            passes('docs-lang')
            fails('docs-lang-final')

    def test_every_builtin_declaration_is_documented(self):
        # the classes of the C++ sources of the library and the bundled modules, as qpp writes them for Doxygen
        if not QPP.is_file():
            self.skipTest('Build qpp or set QORE_QPP_EXECUTABLE to check the documentation of the builtin classes')
        sources = sorted([*ROOT.glob('lib/*.qpp'), *ROOT.glob('modules/*/src/*.qpp')])
        with tempfile.TemporaryDirectory(prefix='qore-doxygen-builtin-') as directory:
            root = Path(directory)
            inputs = []
            for source in sources:
                output = root / source.relative_to(ROOT).parent / f'{source.stem}.dox.h'
                output.parent.mkdir(parents=True, exist_ok=True)
                subprocess.run([str(QPP), f'--output={root / "out.cpp"}', f'--dox-output={output}',
                                f'--metadata={root / "out.json"}', f'--javadoc={root / "java"}', str(source)],
                               check=True, capture_output=True, timeout=60)
                inputs.append(output)
            _, warnings = self.run_doxygen(root, inputs)
            result = self.check_doxyfile(root)
            self.assertEqual(0, result.returncode, result.stdout + result.stderr)
            self.assertIn(f'Checked the declarations of {len(sources)} files; 0 missing', result.stdout)
            # the warning that Doxygen gives when it reads over the end of a comment
            self.assertEqual([], [line for line in warnings.splitlines() if 'Found end of C comment inside' in line])

    def test_documentation_comments_of_the_sources(self):
        paths = [path for pattern in ('lib/*.qpp', 'modules/**/*.qpp', 'qlib/**/*.qm', 'qlib/**/*.qc',
                                      'modules/**/*.qm', 'modules/**/*.qc', 'doxygen/**/*.dox.tmpl',
                                      'modules/**/*.dox.tmpl') for path in ROOT.glob(pattern)]
        self.assertGreater(len(paths), 1000)
        failures = [f'{path.relative_to(ROOT)}:{line}' for path in paths
                    for text in [path.read_text(encoding='utf-8', errors='replace')]
                    for line in refs.unpaired_backticks(text) + [line for line, _ in refs.shifted_quotes(text)]]
        self.assertEqual([], failures)


if __name__ == '__main__':
    unittest.main()
