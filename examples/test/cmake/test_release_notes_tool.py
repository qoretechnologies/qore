#!/usr/bin/env python3
"""Validate the tool that moves entries of the language release notes to the pages of a release.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import importlib.util
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
TOOL = ROOT / 'doxygen/release-notes-tool.py'
CHECKER = ROOT / 'doxygen/check-release-notes.py'
sys.dont_write_bytecode = True


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


tool = load('release_notes_tool', TOOL)
checker = load('check_release_notes', CHECKER)

LANG = 'doxygen/lang'
MAIN = f'{LANG}/900_release_notes.dox.tmpl'
PORTING = f'{LANG}/901_porting_3_0.dox.tmpl'
FEATURES = f'{LANG}/902_new_features_3_0.dox.tmpl'
MODULES = f'{LANG}/903_module_changes_3_0.dox.tmpl'
FIXES = f'{LANG}/904_bug_fixes_3_0.dox.tmpl'

OLDER = '''    @section qore_2_2_1 Qore 2.2.1

    @par Release Summary
    Bugfix release

*/
'''

# the notes on one page, as on the other side of an import
SINGLE = '''/** @page release_notes Release Notes

    @tableofcontents

    @section qore_3_0_0 Qore 3.0.0

    @par Release Summary
    A major release.

    @subsection qore_3_0_0_compatibility Changes That Can Affect Backwards-Compatibility
    @par SqlUtil Refuses a List
    The text of the first change.

    @anchor some_anchor
    @par Parse Errors for Missing Returns
    @parblock
    The text of the second change.

    - with a list
    @endparblock

    @subsection qore_3_0_0_new_features New Features in Qore
    @par A New Class
    The text of a feature.

    @subsection qore_3_0_0_known_limitations Known Limitations
    - a limitation

    @subsection qore_3_0_0_updated_modules Updated Modules

    - @ref sqlutilintro "SqlUtil" module
      - first update
      - second update
    - @ref utilintro "Util" module
      - an update

    @subsection qore_3_0_0_new_user_modules New User Modules
    - @ref grokintro "GrokRestClient": REST client for Grok

    @subsection qore_3_0_0_bug_fixes Bug Fixes in Qore
    - fixed a crash of the garbage collector
    - fixed the parser
      of the language

''' + OLDER

SPLIT = {
    MAIN: '''/** @page release_notes Release Notes

    @tableofcontents

    @section qore_3_0_0 Qore 3.0.0

    @par Release Summary
    @parblock
    A major release:
    - @subpage porting_3_0
    - @subpage new_features_3_0
    - @subpage module_changes_3_0
    - @subpage bug_fixes_3_0
    @endparblock

    @subsection qore_3_0_0_compatibility Changes That Can Affect Backwards-Compatibility
    See @ref porting_3_0.

    @par A Highlight
    The text of a highlight.

    @subsection qore_3_0_0_new_features New Features in Qore
    See @ref new_features_3_0.

    @subsection qore_3_0_0_known_limitations Known Limitations
    - a limitation

    @subsection qore_3_0_0_updated_modules Updated Modules
    See @ref module_changes_3_0.

    @subsection qore_3_0_0_new_user_modules New User Modules
    See @ref module_changes_3_0.

    @subsection qore_3_0_0_bug_fixes Bug Fixes in Qore
    See @ref bug_fixes_3_0.

''' + OLDER,
    PORTING: '''/** @page porting_3_0 Porting to Qore 3.0

    @tableofcontents

    An introduction.

    @section porting_3_0_language Language and Parsing

    @anchor some_anchor
    @par Parse Errors for Missing Returns
    @parblock
    The text of the second change.

    - with a list
    @endparblock

    @section porting_3_0_sql Databases and SQL

    @anchor porting_3_0_list
    @par SqlUtil Refuses a List
    The text of the first change.

*/
''',
    FEATURES: '''/** @page new_features_3_0 All New Features in Qore 3.0

    @tableofcontents

    @section new_features_3_0_language Language and Types

    @par A New Class
    The text of a feature.

*/
''',
    MODULES: '''/** @page module_changes_3_0 Module Changes in Qore 3.0

    @tableofcontents

    @section module_changes_3_0_updated_sql Updated Modules: Databases

    - @ref sqlutilintro "SqlUtil" module
      - first update
      - second update

    @section module_changes_3_0_updated_formats Updated Modules: Files, Text and Data Formats

    - @ref utilintro "Util" module
      - an update

    @section module_changes_3_0_new_ai New Modules: AI

    - @ref grokintro "GrokRestClient": REST client for Grok

    @section module_changes_3_0_new_services New Modules: Business Services

    - @ref waveintro "WaveRestClient": REST client for Wave

*/
''',
    FIXES: '''/** @page bug_fixes_3_0 Bug Fixes in Qore 3.0

    @tableofcontents

    @section bug_fixes_3_0_language Language and Parsing

    - fixed the parser
      of the language

    @section bug_fixes_3_0_threads Threads, Programs and Runtime

    - fixed a crash of the garbage collector

*/
''',
}
SINGLE = SINGLE.replace('''"GrokRestClient": REST client for Grok
''', '''"GrokRestClient": REST client for Grok
    - @ref waveintro "WaveRestClient": REST client for Wave
''')


class ReleaseNotesToolTest(unittest.TestCase):
    """Each test has a repository whose main branch has the split pages and whose branch "other" has one page."""

    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix='qore-release-notes-tool-')
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        (self.root / LANG).mkdir(parents=True)
        for name in ('lib', 'qlib', 'modules'):
            (self.root / name).mkdir()
        self.git('init', '-q', '-b', 'main')
        self.git('config', 'user.name', 'Test')
        self.git('config', 'user.email', 'test@example.com')
        self.git('config', 'commit.gpgsign', 'false')
        self.write({MAIN: SINGLE})
        self.commit('one page')
        self.git('branch', 'other')
        self.write(SPLIT)
        self.commit('split')

    def git(self, *args):
        return subprocess.run(['git', '-C', str(self.root), *args], check=True, capture_output=True, text=True).stdout

    def write(self, files):
        for path, text in files.items():
            (self.root / path).write_text(text, encoding='utf-8')

    def commit(self, message):
        self.git('add', '-A')
        self.git('commit', '-q', '-m', message)

    def other(self, *changes, source=SINGLE):
        """Commits changes of the single page on the other branch."""
        for old, new in changes:
            self.assertEqual(1, source.count(old), old)
            source = source.replace(old, new)
        self.git('checkout', '-q', 'other')
        self.write({MAIN: source})
        self.commit('other')
        self.git('checkout', '-q', 'main')
        return source

    def read(self, path):
        return (self.root / path).read_text(encoding='utf-8')

    def pages(self):
        return {path: self.read(path) for path in SPLIT}

    def run_tool(self, *args, status=0):
        result = subprocess.run([sys.executable, '-I', str(TOOL), '--root', str(self.root), *args],
                                capture_output=True, text=True)
        self.assertEqual(status, result.returncode, result.stdout + result.stderr)
        return result.stdout + result.stderr

    def import_other(self, *args, status=0):
        before = self.pages()
        output = self.run_tool('import', 'HEAD', 'other', *args, status=status)
        if status:
            self.assertEqual(before, self.pages(), 'a failed import changed files')
        else:
            issues, _ = checker.inspect_files(self.root / MAIN)
            self.assertEqual([], [issue for issue in issues if 'needs a text' not in issue[2]])
        return output

    def test_split_has_all_entries(self):
        self.assertIn('0 missing, 0 new, 0 repeated', self.run_tool('compare', 'other', 'HEAD'))
        self.assertIn('0 missing, 0 new, 0 repeated', self.run_tool('compare', 'HEAD', 'WORKTREE'))

    def test_pages_are_read_as_written(self):
        for path, source in SPLIT.items():
            with self.subTest(path=path):
                notes = tool.Notes(self.root, tool.WORKTREE, 'qore_3_0_0')
                page = next(page for page in notes.pages if page.path == path)
                self.assertEqual(source, page.render())

    def test_add_by_rule(self):
        self.other(('''    @par A New Class''', '''    @par Another Class
    @parblock
    The first paragraph.

    The second one.
    @endparblock
    @par A New Class'''),
                   ('    @par SqlUtil Refuses a List\n', '''    @par SqlUtil Upserts and PostgreSQL Transactions
    The database text.

    @par SqlUtil Refuses a List
'''),
                   ('    - fixed the parser\n', '    - fixed a deadlock of the ThreadPool when threads end\n'
                    '    - fixed the parser\n'),
                   ('    - a limitation\n', '    - a limitation\n    - another limitation\n'))
        self.import_other()
        self.assertIn('''    The text of the first change.

    @par SqlUtil Upserts and PostgreSQL Transactions
    The database text.

*/''', self.read(PORTING))
        self.assertIn('    - fixed a crash of the garbage collector\n    - fixed a deadlock of the ThreadPool when threads '
                      'end\n\n*/', self.read(FIXES))
        self.assertIn('    The text of a feature.\n\n    @par Another Class\n    @parblock\n', self.read(FEATURES))
        # a subsection without a detail page stays on the main page
        self.assertIn('    - a limitation\n    - another limitation\n\n', self.read(MAIN))
        self.assertIn('0 missing, 0 new, 0 repeated', self.run_tool('compare', 'other', 'WORKTREE'))
        # a second import changes nothing
        before = self.pages()
        self.assertIn('0 files changed', self.import_other())
        self.assertEqual(before, self.pages())

    def test_unclear_area(self):
        entry = '    @par Something Else\n    A text without a hint.\n\n'
        self.other(('    @anchor some_anchor\n', entry + '    @anchor some_anchor\n'))
        output = self.import_other(status=1)
        self.assertIn('the area of this entry is not clear', output)
        self.assertIn('<area>: Something Else', output)
        self.assertRegex(output, r'porting_3_0_sql +Databases and SQL')
        output = self.import_other('--area', 'porting_3_0_nothing: Something Else', status=1)
        self.assertIn('unknown area "porting_3_0_nothing"', output)
        self.assertIn('expected "<area>: <start of the entry>"',
                      self.run_tool('import', 'HEAD', 'other', '--area', 'Something Else', status=2))
        area_map = self.root / 'map.txt'
        area_map.write_text('# a comment\n\nporting_3_0_sql: Something\nporting_3_0_language: Something Else\n'
                            'porting_3_0_sql: Not There\n', encoding='utf-8')
        output = self.import_other('--map', str(area_map))
        self.assertIn('added to porting_3_0_language: Something Else', output)
        self.assertIn('no entry needed this line of the map: porting_3_0_sql: Not There', output)

    def test_change(self):
        self.other(('The text of the first change.', 'A new text of the first change.'),
                   ('    - fixed the parser\n      of the language\n', '    - fixed the parser\n      of the whole language\n'))
        self.import_other()
        # the anchors of the current tree stay
        self.assertIn('    @anchor porting_3_0_list\n    @par SqlUtil Refuses a List\n    A new text of the first change.\n',
                      self.read(PORTING))
        self.assertIn('      of the whole language\n', self.read(FIXES))
        self.assertIn('0 missing, 0 new, 0 repeated', self.run_tool('compare', 'other', 'WORKTREE'))

    def test_change_on_both_sides(self):
        self.other(('The text of the first change.', 'A new text of the first change.'))
        self.write({PORTING: SPLIT[PORTING].replace('The text of the first change.', 'Our text of the first change.')})
        output = self.import_other(status=1)
        self.assertIn('both sides changed or removed this entry', output)
        self.assertIn('SqlUtil Refuses a List', output)
        self.assertIn('0 files changed', self.import_other('--done', 'SqlUtil Refuses a List'))

    def test_same_title_on_both_sides(self):
        self.other(('    @par A New Class', '    @par Shared Title\n    Their text.\n\n    @par A New Class'))
        self.write({FEATURES: SPLIT[FEATURES].replace('    @par A New Class', '    @par Shared Title\n    Our text.\n\n'
                                                      '    @par A New Class')})
        self.assertIn('another entry has the same title', self.import_other(status=1))

    def test_nested_changes_on_both_sides(self):
        self.other(('      - first update\n', '      - their update\n      - first update\n'),
                   ('      - second update\n', '      - second update, changed\n'))
        ours = SPLIT[MODULES].replace('      - second update\n', '      - second update\n      - our update\n')
        self.write({MODULES: ours})
        self.import_other()
        self.assertIn('''      - their update
      - first update
      - second update, changed
      - our update

''', self.read(MODULES))
        # the same nested bullet changed on both sides
        self.write({MODULES: ours.replace('second update', 'our second one')})
        self.assertIn('both sides changed', self.import_other(status=1))

    def test_nested_removal_on_both_sides(self):
        # one side removes a nested bullet, the other one adds one: the removal needs a decision
        self.other(('      - first update\n', ''))
        self.write({MODULES: SPLIT[MODULES].replace('      - second update\n', '      - second update\n      - our update\n')})
        output = self.import_other(status=1)
        self.assertIn('both sides changed or removed this entry', output)
        self.assertIn('SqlUtil', output)

    def test_modules(self):
        self.other(('    - @ref utilintro "Util" module\n', '    - @ref sqlutilintro "SqlUtil" 3.40 has a third update\n'
                    '    - @ref unknownintro "Unknown" module\n    - @ref utilintro "Util" module\n'),
                   ('    - @ref grokintro', '    - @ref voyageintro "VoyageRestClient": REST client for Voyage AI\n'
                    '    - @ref shopintro "ShopDataProvider": data provider for shops\n    - @ref grokintro'))
        output = self.import_other(status=1)
        self.assertEqual(1, output.count('is not clear'), output)
        self.import_other('--area', 'module_changes_3_0_updated_formats: Unknown')
        text = self.read(MODULES)
        areas = {name: text.split(f'@section module_changes_3_0_{name} ')[1].split('@section')[0]
                 for name in ('updated_sql', 'updated_formats', 'new_ai', 'new_services')}
        self.assertIn('a third update', areas['updated_sql'])
        self.assertIn('"Unknown"', areas['updated_formats'])
        self.assertIn('VoyageRestClient', areas['new_ai'])
        self.assertIn('ShopDataProvider', areas['new_services'])

    def test_removal(self):
        self.other(('    - fixed a crash of the garbage collector\n', ''))
        # another entry, as a section cannot be empty
        self.write({FIXES: SPLIT[FIXES].replace('    - fixed a crash', '    - fixed a deadlock\n    - fixed a crash')})
        self.assertIn('the other side removes this entry', self.import_other(status=1))
        self.import_other('--remove')
        self.assertNotIn('garbage collector', self.read(FIXES).split('@section')[2])
        self.assertIn('    - fixed a deadlock\n', self.read(FIXES))

    def test_other_text(self):
        for old, new, what in (('A major release.', 'A big release.', 'up to the first subsection'),
                               ('Bugfix release', 'Another text', 'after the last subsection')):
            with self.subTest(what=what):
                self.other((old, new))
                self.assertIn(what, self.import_other(status=1))
                self.import_other('--other-text-done')

    def test_dry_run(self):
        self.other(('The text of a feature.', 'A new text.'))
        before = self.pages()
        self.assertIn('1 files would be changed', self.import_other('--dry-run'))
        self.assertEqual(before, self.pages())

    def test_import_of_split_branch(self):
        """Branches that both have the split pages can be imported, too."""
        self.git('checkout', '-q', '-b', 'second')
        self.write({FIXES: SPLIT[FIXES].replace('    - fixed a crash', '    - fixed a deadlock of threads\n'
                                                '    - fixed a crash')})
        self.commit('second')
        self.git('checkout', '-q', 'main')
        self.run_tool('import', 'HEAD', 'second')
        self.assertIn('fixed a deadlock of threads', self.read(FIXES))
        self.assertIn('0 missing, 0 new, 0 repeated', self.run_tool('compare', 'second', 'WORKTREE'))

    def test_compare_finds_differences(self):
        self.write({FIXES: SPLIT[FIXES].replace('    - fixed a crash of the garbage collector\n',
                                                '    - new\n    - new\n')})
        output = self.run_tool('compare', 'HEAD', 'WORKTREE', status=1)
        self.assertIn('missing: - fixed a crash of the garbage collector', output)
        self.assertIn('repeated: - new', output)
        self.write({FIXES: SPLIT[FIXES].replace('    - fixed a crash', '    - new\n    - fixed a crash')})
        self.run_tool('compare', 'HEAD', 'WORKTREE', status=1)
        self.run_tool('compare', 'HEAD', 'WORKTREE', '--allow-new')

    def test_reference_texts(self):
        self.write({'qlib/Util.qm': '/** @section util_1_2 v1.2\n    @section util_paths The "Path" Functions\n*/\n',
                    f'{LANG}/100_types.dox.tmpl': '/** @page types Types\n    @anchor types_x\n    @anchor types_y\n'
                    '    @section types_y More Types\n*/\n'})
        self.commit('sources')
        lines = ['    - see @ref types, @ref util_1_2, @ref util_paths, @ref Qore::Thread::Queue::get(), @ref types_x and',
                 '      @ref util_1_2 "this".']
        unknown = []
        texts = tool.RefTexts(self.root)
        result = ' '.join(line.strip() for line in texts.add(lines, unknown))
        self.assertEqual('- see @ref types, @ref util_1_2 "Util 1.2", @ref util_paths "The Path Functions", '
                         '@ref Qore::Thread::Queue::get() "Queue::get()", @ref types_x and @ref util_1_2 "this".', result)
        self.assertEqual(['types_x'], unknown)
        self.assertEqual('More Types', texts.text('types_y'))
        # the text of a reference is no change of an entry
        self.assertEqual(tool.item_key(lines), tool.item_key(texts.add(lines)))
        # long lines are wrapped, but not between a command and its argument
        words = 'word ' * 21
        self.assertEqual([f'    - {words}and', '      \\c argument end'],
                         tool.wrap_long([f'    - {words}and \\c argument end']))
        # an import adds the texts
        self.other(('    - fixed the parser\n', '    - fixed a deadlock of threads (@ref util_1_2, @ref types_x)\n'
                    '    - fixed the parser\n'))
        output = self.import_other()
        self.assertIn('(@ref util_1_2 "Util 1.2", @ref types_x)', self.read(FIXES))
        self.assertIn('give the reference to types_x a text', output)
        self.assertIn('no text is known for the reference to types_x', self.run_tool('texts', status=1))

    def test_kinds_of_pages(self):
        """The tool and the checker know the same pages."""
        self.assertEqual({key: tuple(value) for key, value in tool.DETAIL_KINDS.items()}, checker.DETAIL_PAGES)

    def test_repository_areas(self):
        """The rules only name areas that the pages of the repository can have, and every page can be read."""
        if not checker.find_detail_pages(checker.DEFAULT_SOURCE):
            self.skipTest('no detail pages')
        result = subprocess.run([sys.executable, '-I', str(TOOL), 'areas'], capture_output=True, text=True)
        self.assertEqual(0, result.returncode, result.stderr)
        for suffix in ('language', 'sql', 'sandboxing'):
            self.assertIn(f'porting_3_0_{suffix} ', result.stdout)
        notes = tool.Notes(ROOT, tool.WORKTREE, tool.default_release(ROOT))
        for page in notes.pages:
            self.assertEqual(page.source, page.render())
        self.assertEqual([], tool.compare_entries(notes, notes)[2])


if __name__ == '__main__':
    unittest.main()
