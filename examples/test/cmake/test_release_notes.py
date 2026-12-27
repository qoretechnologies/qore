#!/usr/bin/env python3
"""Validate the structure checker of the Qore language release notes.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import importlib.util
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
CHECKER = ROOT / 'doxygen/check-release-notes.py'
sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location('check_release_notes', CHECKER)
checker = importlib.util.module_from_spec(spec)
spec.loader.exec_module(checker)

GOOD = '''/** @page release_notes Release Notes

    @tableofcontents

    @section qore_3_1_0 Qore 3.1.0

    @par Release Summary
    @parblock
    Major release; highlights:
    - faster
    @endparblock

    @subsection qore_3_1_0_compatibility Changes That Can Affect Backwards-Compatibility
    @anchor qore_3_1_0_some_change
    @par A Changed Behavior
    @parblock
    The first paragraph.

    The second paragraph.
    @code{.py}
string s = "x";

my code
    @endcode
    @endparblock

    @par A Short Change
    One paragraph after a heading without a block.

    @subsection qore_3_1_0_new_features New Features in Qore
    - a new feature
      continued

      with a nested paragraph
    - another feature

    @subsection qore_3_1_0_updated_modules Updated Modules
    - @ref restclientintro "RestClient" module
      - an update

    @subsection qore_3_1_0_bug_fixes Bug Fixes in Qore
    - fixed a bug

    @section qore_3_0_0 Qore 3.0.0

    @par Release Summary
    Bugfix release

    @subsection qore_3_0_0_bug_fixes Bug Fixes in Qore
    - fixed a bug

    @section qore_0947 Qore 0.9.4.7

    @par Release Summary

    Bugfix release; see details below

    @subsection qore_0947_bug_fixesd Bug Fixes in Qore
    - a legacy section keeps its historical subsection id

    unchecked legacy paragraph
*/
'''

DETAIL = '''/** @page porting_3_1 Porting to Qore 3.1

    @tableofcontents

    An introduction.

    -# first step
       of two
    -# second step

    @section porting_3_1_language Language

    @anchor porting_3_1_x
    @par A Changed Behavior
    The text:
    - a detail
    - another one
    @par Another Change
    Text.

    @section porting_3_1_sql Databases

    - a fix
      - a nested bullet
    - a second fix

*/
'''


def messages(source):
    return [message for _, message in checker.inspect_source(source)]


class ReleaseNotesStructureTest(unittest.TestCase):
    def test_valid_structure(self):
        self.assertEqual([], checker.inspect_source(GOOD))
        # backslash commands are equivalent to at-sign commands
        self.assertEqual([], checker.inspect_source(GOOD.replace('@', '\\').replace('\\ref', '@ref')))

    def test_text_before_summary(self):
        source = GOOD.replace('    @section qore_3_1_0 Qore 3.1.0\n',
                              '    @section qore_3_1_0 Qore 3.1.0\n\n    A stray note about a fix.\n')
        issues = checker.inspect_source(source)
        self.assertEqual(1, len(issues), issues)
        self.assertIn('qore_3_1_0: the section must begin with "@par Release Summary"', issues[0][1])
        self.assertEqual(source.split('\n').index('    A stray note about a fix.') + 1, issues[0][0])

    def test_text_before_summary_in_legacy_section(self):
        source = GOOD.replace('    @section qore_0947 Qore 0.9.4.7\n',
                              '    @section qore_0947 Qore 0.9.4.7\n    @note a note\n')
        self.assertEqual(['qore_0947: the section must begin with "@par Release Summary"; release notes go in the '
                          'summary or in a subsection, never before the summary'], messages(source))

    def test_missing_summary(self):
        source = GOOD.replace('''    @par Release Summary
    Bugfix release
''', '')
        self.assertEqual(1, len(messages(source)))
        self.assertIn('qore_3_0_0: the section must begin', messages(source)[0])

    def test_text_after_summary(self):
        for summary_end in ('    @endparblock\n', '    Bugfix release\n'):
            with self.subTest(summary_end=summary_end):
                source = GOOD.replace(summary_end, summary_end + '\n    An appended paragraph.\n', 1)
                issues = messages(source)
                self.assertEqual(1, len(issues), issues)
                self.assertIn('text after the release summary and before the first subsection', issues[0])

    def test_loose_paragraph_in_subsection(self):
        source = GOOD.replace('    @subsection qore_3_1_0_bug_fixes Bug Fixes in Qore\n',
                              '    @subsection qore_3_1_0_bug_fixes Bug Fixes in Qore\n    A loose fix.\n\n')
        self.assertEqual(['qore_3_1_0: qore_3_1_0_bug_fixes: loose paragraph; every entry must be a bullet ("- ...") '
                          'or a "@par Title" block'], messages(source))
        # a second paragraph of a @par without @parblock is detached from its heading
        source = GOOD.replace('One paragraph after a heading without a block.\n',
                              'One paragraph after a heading without a block.\n\n    A detached paragraph.\n')
        self.assertEqual(1, len(messages(source)))
        self.assertIn('qore_3_1_0_compatibility: loose paragraph', messages(source)[0])
        # an anchor must label an entry
        source = GOOD.replace('    - fixed a bug\n\n    @section qore_3_0_0',
                              '    - fixed a bug\n\n    @anchor qore_3_1_0_x\n    A loose fix.\n\n    @section qore_3_0_0')
        self.assertEqual(1, len(messages(source)))
        self.assertIn('qore_3_1_0_bug_fixes: loose paragraph', messages(source)[0])

    def test_unterminated_region(self):
        source = GOOD.replace('    @endcode\n    @endparblock\n', '    @endcode\n', 1)
        issues = checker.inspect_source(source)
        self.assertEqual(1, len(issues), issues)
        self.assertEqual('@parblock without @endparblock in its section or subsection', issues[0][1])
        self.assertEqual(source.split('\n').index('    @parblock', 10) + 1, issues[0][0])
        source = GOOD.replace('    @endparblock\n', '', 1)
        self.assertEqual(['@parblock without @endparblock in its section or subsection'], messages(source))

    def test_subsection_ids_and_order(self):
        source = GOOD.replace('qore_3_1_0_updated_modules Updated', 'qore_3_1_0_modules Updated')
        self.assertEqual(1, len(messages(source)))
        self.assertIn('subsection "qore_3_1_0_modules" is not one of the standard subsections', messages(source)[0])
        source = GOOD.replace('qore_3_1_0_updated_modules Updated', 'qore_3_0_0_updated_modules Updated')
        self.assertIn('is not one of the standard subsections', messages(source)[0])
        # bug_fixes before updated_modules, and then the real bug_fixes repeats it
        source = GOOD.replace('qore_3_1_0_new_features New', 'qore_3_1_0_bug_fixes New')
        issues = checker.inspect_source(source)
        self.assertEqual(2, len(issues), issues)
        lines = source.split('\n')
        self.assertEqual([lines.index('    @subsection qore_3_1_0_updated_modules Updated Modules') + 1,
                          lines.index('    @subsection qore_3_1_0_bug_fixes Bug Fixes in Qore') + 1],
                         [number for number, _ in issues])
        self.assertIn('"qore_3_1_0_updated_modules" is out of order or repeated', issues[0][1])
        self.assertIn('"qore_3_1_0_bug_fixes" is out of order or repeated', issues[1][1])
        source = GOOD.replace('qore_3_1_0_compatibility Changes', 'qore_3_1_0_new_features Changes')
        self.assertEqual(1, len(messages(source)))
        self.assertIn('subsection "qore_3_1_0_new_features" is out of order or repeated', messages(source)[0])

    def test_quote_trap(self):
        source = GOOD.replace('    - fixed a bug\n\n    @section qore_3_0_0',
                              '    - a field such as <tt>"C:\\\\data\\\\"</tt> is read\n\n    @section qore_3_0_0')
        issues = checker.inspect_source(source)
        self.assertEqual(1, len(issues), issues)
        self.assertIn('a backslash before a double quote', issues[0][1])
        self.assertEqual([], checker.inspect_source(source.replace('\\\\"', '&quot;')))

    def test_empty_code_span(self):
        for word in ('.qm', '?:', '()', '[*]', '...'):
            for command in ('\\c', '@c'):
                with self.subTest(word=word, command=command):
                    source = GOOD.replace('    - fixed a bug\n\n    @section qore_3_0_0',
                                          f'    - the {command} {word} file\n\n    @section qore_3_0_0')
                    issues = checker.inspect_source(source)
                    self.assertEqual(1, len(issues), issues)
                    self.assertIn('renders an empty code span', issues[0][1])
                    self.assertEqual([], checker.inspect_source(source.replace(f'{command} {word}',
                                                                                f'<tt>{word}</tt>')))
        # words that \c renders
        for word in ('*int', '-1', '"x"', '%Qore', 'qore_wrap_dox()'):
            with self.subTest(word=word):
                source = GOOD.replace('    - fixed a bug\n', f'    - fixed \\c {word}\n', 1)
                self.assertEqual([], checker.inspect_source(source))

    def test_entry_length(self):
        def lengthen(text, n):
            return text + ''.join(f'\n      line {i}' for i in range(n))
        # a list item of 4 lines is accepted, one of 5 is not
        for n, expected in ((3, 0), (4, 1)):
            with self.subTest(item_lines=n + 1):
                source = GOOD.replace('    - fixed a bug\n\n    @section qore_3_0_0',
                                      lengthen('    - fixed a bug', n) + '\n\n    @section qore_3_0_0')
                issues = messages(source)
                self.assertEqual(expected, len(issues), issues)
                if expected:
                    self.assertIn('qore_3_1_0: list item of 5 lines; an entry has at most 4 lines', issues[0])
        # nested items are counted separately
        nested = '    - fixed a bug\n' + ''.join(f'      - nested {i}\n' for i in range(8))
        source = GOOD.replace('    - fixed a bug\n\n    @section qore_3_0_0', nested + '\n    @section qore_3_0_0')
        self.assertEqual([], checker.inspect_source(source))
        # a paragraph of a @par entry, also in a @parblock or in the release summary
        para = '\n'.join(f'    sentence {i}' for i in range(5))
        for old, new in (('    One paragraph after a heading without a block.', para),
                         ('    The first paragraph.', para),
                         ('    Major release; highlights:', para)):
            with self.subTest(old=old):
                issues = messages(GOOD.replace(old, para, 1))
                self.assertEqual(1, len(issues), issues)
                self.assertIn('paragraph of 5 lines', issues[0])
        # a wrapped line that starts with inline markup continues the entry and counts (qore#7920): a paragraph and a
        # list item of 5 lines whose continuation lines start with @ref, \c, \a or @p are too long, as with words
        for markup in ('@ref x "x"', '\\c code', '\\a arg', '@p arg', '\\e word', '\\b word', '\\em word'):
            with self.subTest(markup=markup):
                para = '    sentence 0\n' + '\n'.join(f'    {markup} {i}' for i in range(1, 5))
                issues = messages(GOOD.replace('    One paragraph after a heading without a block.', para, 1))
                self.assertEqual(1, len(issues), issues)
                self.assertIn('paragraph of 5 lines', issues[0])
                item = '    - fixed a bug\n' + ''.join(f'      {markup} {i}\n' for i in range(1, 5))
                issues = messages(GOOD.replace('    - fixed a bug\n\n    @section qore_3_0_0', item + '\n    @section qore_3_0_0'))
                self.assertEqual(1, len(issues), issues)
                self.assertIn('list item of 5 lines', issues[0])
                # 4 lines are accepted
                para4 = '    sentence 0\n' + '\n'.join(f'    {markup} {i}' for i in range(1, 4))
                self.assertEqual([], checker.inspect_source(GOOD.replace(
                    '    One paragraph after a heading without a block.', para4, 1)))
        # a structural command still ends a paragraph: a @par after 4 lines starts the next entry
        split = '\n'.join(f'    sentence {i}' for i in range(4)) + '\n\n    @par Another Change\n    One line.'
        self.assertEqual([], checker.inspect_source(GOOD.replace(
            '    One paragraph after a heading without a block.', split, 1)))
        # a command whose name only starts like an inline one is not inline (\code, @param, @parblock)
        self.assertIsNone(checker.INLINE_COMMAND.match('    \\code{.py}'))
        self.assertIsNone(checker.INLINE_COMMAND.match('    @param x'))
        self.assertIsNone(checker.INLINE_COMMAND.match('    @parblock'))
        self.assertTrue(checker.INLINE_COMMAND.match('    @ref x'))
        self.assertTrue(checker.INLINE_COMMAND.match('    \\c x'))
        # code blocks are not counted, and older sections are not checked
        code = '    @code{.py}\n' + ''.join(f'x = {i};\n' for i in range(10)) + '    @endcode\n'
        old_code = '    @code{.py}\nstring s = "x";\n\nmy code\n    @endcode\n'
        self.assertIn(old_code, GOOD)
        self.assertEqual([], checker.inspect_source(GOOD.replace(old_code, code, 1)))
        legacy = GOOD.replace('    - a legacy section keeps its historical subsection id',
                              lengthen('    - a legacy section keeps its historical subsection id', 8))
        self.assertEqual([], checker.inspect_source(legacy))

    def test_escape_literal(self):
        for lit in ('\\c "\\r\\n"', '\\c "\\n"', '\\c "1\\r\\nDELE 2"', '@c "a\\tb"'):
            with self.subTest(lit=lit):
                source = GOOD.replace('    - fixed a bug\n', f'    - fixed {lit} handling\n', 1)
                issues = checker.inspect_source(source)
                self.assertEqual(1, len(issues), issues)
                self.assertIn('renders wrongly', issues[0][1])
        # the recommended form and plain \c literals are accepted
        for ok in ('<tt>&quot;\\\\r\\\\n&quot;</tt>', '\\c "abc"', '\\c "%y"'):
            with self.subTest(ok=ok):
                self.assertEqual([], checker.inspect_source(GOOD.replace('    - fixed a bug\n', f'    - fixed {ok}\n', 1)))

    def test_no_sections(self):
        self.assertEqual(['no release sections found'], messages('/** @page release_notes Release Notes */'))

    def test_entry_limits(self):
        cases = {
            'compatibility': ('Changes That Can Affect Backwards-Compatibility',
                              '    @par Change {0}\n    The text of change {0}.\n\n', 'porting_3_1'),
            'new_features': ('New Features in Qore', '    @par Feature {0}\n    The text.\n', 'new_features_3_1'),
            'updated_modules': ('Updated Modules', '    - module {0}\n      - an update\n', 'module_changes_3_1'),
            'new_user_modules': ('New User Modules', '    - module {0}\n', 'module_changes_3_1'),
            'new_builtin_modules': ('New Builtin Modules', '    - module {0}\n', None),
        }
        for suffix, (title, entry, page) in cases.items():
            limit = checker.MAX_ENTRIES[suffix]
            head = f"""/** @page release_notes Release Notes

    @section qore_3_1_0 Qore 3.1.0

    @par Release Summary
    A release.

    @subsection qore_3_1_0_{suffix} {title}
"""
            for count in (limit, limit + 1):
                with self.subTest(suffix=suffix, count=count):
                    source = head + ''.join(entry.format(i) for i in range(count)) + '*/\n'
                    issues = checker.inspect_source(source)
                    if count == limit:
                        self.assertEqual([], issues)
                        continue
                    self.assertEqual(1, len(issues), issues)
                    self.assertEqual(8, issues[0][0])
                    self.assertIn(f'has {count} entries, more than {limit}', issues[0][1])
                    if page:
                        self.assertIn(f'create the page {page} ', issues[0][1])
        # an older release has no limits
        source = source.replace('3_1_0', '2_9_0')
        self.assertEqual([], checker.inspect_source(source))

    def test_bug_fix_limits(self):
        def source(count, link=''):
            return GOOD.replace('    - fixed a bug\n', link + '    - fixed a bug\n' * count, 1)
        self.assertEqual([], messages(source(checker.MAX_BUG_FIXES_WITHOUT_PAGE)))
        issues = messages(source(checker.MAX_BUG_FIXES_WITHOUT_PAGE + 1))
        self.assertEqual(1, len(issues), issues)
        self.assertIn('create the page bug_fixes_3_1 (doxygen/lang/904_bug_fixes_3_1.dox.tmpl)', issues[0])

    def test_word_limit(self):
        long = GOOD.replace('    - faster\n', '    - faster\n' * (checker.MAX_SECTION_WORDS + 1), 1)
        issues = messages(long)
        self.assertEqual(1, len(issues), issues)
        self.assertRegex(issues[0], r'qore_3_1_0: the section has \d+ words, more than')
        # commands and the targets of links are not words
        self.assertEqual(3, checker.count_words(['- @ref some_id "two words" \\c x']))

    def test_limits_from_3_0_0(self):
        # the limits apply to Qore 3.0.0, whose notes were split, but not to earlier releases
        long = GOOD.replace('Bugfix release\n\n    @subsection qore_3_0_0_bug_fixes',
                            'word ' * (checker.MAX_SECTION_WORDS + 1)
                            + '\n\n    @subsection qore_3_0_0_bug_fixes')
        found = [issue for issue in messages(long) if 'words, more than' in issue]
        self.assertEqual(1, len(found), found)
        self.assertIn('qore_3_0_0: the section has', found[0])
        old = long.replace('qore_3_0_0', 'qore_2_2_1').replace('Qore 3.0.0', 'Qore 2.2.1')
        self.assertEqual([], [issue for issue in messages(old) if 'words, more than' in issue])

    def test_detail_page_links(self):
        details = ('bug_fixes_3_1',)
        link = '    The most important fixes. See\n    @ref bug_fixes_3_1 for all.\n\n'
        good = GOOD.replace('    - faster\n', '    - faster\n    - @subpage bug_fixes_3_1\n').replace(
            '    - fixed a bug\n', link + '    - fixed a bug\n', 1)
        self.assertEqual([], checker.inspect_source(good, details))
        # with a page, the limit is lower, and the message names the page
        count = checker.MAX_ENTRIES['bug_fixes'] + 1
        issues = [m for _, m in checker.inspect_source(good.replace('    - fixed a bug\n', '    - fixed a bug\n' * count,
                                                                    1), details)]
        self.assertEqual(1, len(issues), issues)
        self.assertIn('move the less important ones to the page bug_fixes_3_1 '
                      '(doxygen/lang/904_bug_fixes_3_1.dox.tmpl)', issues[0])
        issues = [m for _, m in checker.inspect_source(good.replace(link, ''), details)]
        self.assertEqual(1, len(issues), issues)
        self.assertIn('must begin with a paragraph that links to the page with all entries (@ref bug_fixes_3_1)',
                      issues[0])
        issues = [m for _, m in checker.inspect_source(good.replace('@subpage', '@ref'), details)]
        self.assertEqual(['the section must link to its detail page with "@subpage bug_fixes_3_1"'], issues)
        # without the page, the paragraph is a loose one
        self.assertIn('loose paragraph', messages(good)[0])
        issues = [m for _, m in checker.inspect_source(GOOD, ('porting_9_0',))]
        self.assertEqual(['the detail page porting_9_0 belongs to no release section'], issues)

    def test_detail_page(self):
        def inspect(source):
            issues, entries = checker.inspect_detail_page(source, 'porting_3_1')
            return [message for _, message in issues], entries
        issues, entries = inspect(DETAIL)
        self.assertEqual([], issues)
        self.assertEqual(['@par A Changed Behavior The text: - a detail - another one', '@par Another Change Text.',
                          '- a fix - a nested bullet', '- a second fix'], [text for _, text in entries])
        cases = (
            ('@page porting_3_1', '@page porting', 'the first line must be "/** @page porting_3_1 <title>"'),
            ('    @tableofcontents\n', '', 'no @tableofcontents'),
            ('@section porting_3_1_sql', '@section sql', 'must begin with "porting_3_1_"'),
            ('@section porting_3_1_sql', '@section porting_3_1_language', 'is repeated'),
            ('    - a fix\n      - a nested bullet\n    - a second fix\n', '', 'has no entries'),
            ('    - a fix\n', '    A loose text.\n\n    - a fix\n', 'loose paragraph'),
            ('    - a second fix\n', '    - a second fix\n' + '      more\n' * 4, 'list item of 5 lines'),
            ('    - a second fix\n', '    - a \\c "\\r" fix\n', 'renders wrongly'),
            ('    The text:\n', '    @parblock\n    The text:\n', '@parblock without @endparblock'),
        )
        for old, new, message in cases:
            with self.subTest(message=message):
                self.assertIn(old, DETAIL)
                issues, _ = inspect(DETAIL.replace(old, new))
                self.assertTrue(any(message in issue for issue in issues), issues)
        issues, _ = inspect('/** @page porting_3_1 Title\n    @tableofcontents\n*/\n')
        self.assertIn('no sections', issues[0])

    def test_reference_texts(self):
        """A reference whose target has no title in the language manual needs a text."""
        good = ('@ref qore_0947', '@ref known_page', '@ref known_page.', '@ref some_anchor "a text"',
                '@ref some_anchor\n      "a text"', '@ref Qore::Queue::get() "Queue::get()"')
        bad = (('some_anchor', '(see @ref some_anchor).'), ('Qore::Queue::get()', '@ref Qore::Queue::get()'),
               ('some_anchor', '@ref some_anchor and "a quoted word"'), ('some_anchor', '@ref\n      some_anchor'))
        def inspect(text):
            main = GOOD.replace('    - fixed a bug\n', f'    - fixed {text}\n', 1)
            page = DETAIL.replace('    - a second fix\n', f'    - fixed {text}\n')
            titles = ('known_page', 'qore_0947')
            return ([message for _, message in checker.inspect_source(main, (), titles)],
                    [message for _, message in checker.inspect_detail_page(page, 'porting_3_1', titles)[0]])
        for text in good:
            with self.subTest(text=text):
                self.assertEqual(([], []), inspect(text))
        for target, text in bad:
            with self.subTest(text=text):
                for issues in inspect(text):
                    self.assertEqual(1, len(issues), issues)
                    self.assertIn(f'the reference to {target} needs a text in quotes', issues[0])
        # an id that is also an anchor has no title
        self.assertEqual({'b'}, checker.find_titles('    @anchor a\n    @section a A\n    @subsection b B\n    @section c\n'))
        # the notes of older releases keep their references
        self.assertEqual([], messages(GOOD.replace('see details below', 'see @ref some_anchor')))

    def test_detail_files(self):
        with tempfile.TemporaryDirectory() as directory:
            main = Path(directory) / '900_release_notes.dox.tmpl'
            page = Path(directory) / '901_porting_3_1.dox.tmpl'
            main.write_text(GOOD.replace('    - faster\n', '    - faster\n    - @subpage porting_3_1\n').replace(
                'Backwards-Compatibility\n', 'Backwards-Compatibility\n    See @ref porting_3_1.\n\n'), encoding='utf-8')
            page.write_text(DETAIL, encoding='utf-8')
            # other files of the manual are not detail pages
            (Path(directory) / '910_other_3_1.dox.tmpl').write_text('text', encoding='utf-8')
            issues, count = checker.inspect_files(main)
            self.assertEqual(([], 2), (issues, count))
            page.write_text(DETAIL.replace('    - a second fix\n', '    - a fix\n        - a nested bullet\n'),
                            encoding='utf-8')
            issues, _ = checker.inspect_files(main)
            self.assertEqual(1, len(issues), issues)
            self.assertIn('the same entry is also in 901_porting_3_1.dox.tmpl:', issues[0][2])

    def test_pages_are_built(self):
        """Every page of the notes is a source of the manual, and the check of the build covers all of them."""
        cmake = (ROOT / 'CMakeLists.txt').read_text(encoding='utf-8')
        for path in checker.find_detail_pages(checker.DEFAULT_SOURCE).values():
            self.assertIn(f'    doxygen/lang/{path.name}\n', cmake)
        self.assertRegex(cmake, r'check-release-notes\.py\n\s*COMMENT')

    def test_command_line(self):
        with tempfile.TemporaryDirectory() as directory:
            good = Path(directory) / 'good.dox.tmpl'
            bad = Path(directory) / 'bad.dox.tmpl'
            good.write_text(GOOD, encoding='utf-8')
            bad.write_text(GOOD.replace('    @par Release Summary\n    Bugfix release\n', '    Stray.\n'),
                           encoding='utf-8')
            result = subprocess.run([sys.executable, '-I', str(CHECKER), str(good)], capture_output=True, text=True)
            self.assertEqual(0, result.returncode, result.stderr)
            self.assertIn('0 release-note structure errors', result.stdout)
            result = subprocess.run([sys.executable, '-I', str(CHECKER), str(good), str(bad)], capture_output=True,
                                    text=True)
            self.assertEqual(1, result.returncode)
            self.assertIn(f'{bad}:', result.stderr)
            self.assertNotIn(f'{good}:', result.stderr)
            result = subprocess.run([sys.executable, '-I', str(CHECKER), str(Path(directory) / 'missing')],
                                    capture_output=True, text=True)
            self.assertEqual(1, result.returncode)

    def test_repository_release_notes(self):
        result = subprocess.run([sys.executable, '-I', str(CHECKER)], capture_output=True, text=True)
        self.assertEqual(0, result.returncode, result.stderr)


if __name__ == '__main__':
    unittest.main()
