#!/usr/bin/env python3
"""Check the structure of the Qore language release notes (doxygen/lang/900_release_notes.dox.tmpl and detail pages).

Every release section must begin with its "@par Release Summary" and contain nothing else before its first
subsection; from Qore 3.0.0 on, the subsections must be the standard ones in the standard order, and every entry
in them must be a bullet or a "@par" block.  From Qore 3.0.0 on, the main page has only the most important changes of a
release: the number of entries of each subsection and the words of a section are limited, and the other entries are on
the detail pages of the release (901_porting_X_Y.dox.tmpl and so on), which are checked too.  See
design/release-notes.md.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import argparse
from pathlib import Path
import re
import sys

DEFAULT_SOURCE = Path(__file__).resolve().parent / 'lang/900_release_notes.dox.tmpl'

# the subsections of a release section, in the order in which they must appear
SUBSECTIONS = (
    'compatibility',
    'new_features',
    'deprecated',
    'known_limitations',
    'updated_modules',
    'new_builtin_modules',
    'new_user_modules',
    'bug_fixes',
)

# the first release whose sections must use the standard subsections and entry forms
STRICT_FROM = (3, 0, 0)

# the first release whose section on the main page has a limited size
LIMITS_FROM = (3, 0, 0)

# the maximum number of lines of a list item (without its nested items) or of a paragraph in the sections of a release
# from STRICT_FROM on: an entry summarizes a change and links to its documentation
MAX_ENTRY_LINES = 4

# the detail pages of a release: file number, name of the file and the page, and title -> the subsections of the main
# page whose entries the page holds
DETAIL_PAGES = {
    ('901', 'porting'): ('compatibility',),
    ('902', 'new_features'): ('new_features',),
    ('903', 'module_changes'): ('updated_modules', 'new_user_modules'),
    ('904', 'bug_fixes'): ('bug_fixes',),
}

# the maximum number of entries of each subsection of the main page, and of words of the section of a release
MAX_ENTRIES = {
    'compatibility': 20,
    'new_features': 25,
    'deprecated': 10,
    'known_limitations': 10,
    'updated_modules': 15,
    'new_builtin_modules': 15,
    'new_user_modules': 15,
    'bug_fixes': 10,
}
# a release without a page for its bug fixes lists all of them on the main page
MAX_BUG_FIXES_WITHOUT_PAGE = 40
MAX_SECTION_WORDS = 3000

SECTION = re.compile(r'^\s*[@\\]section\s+(qore_\S+)')
SUBSECTION = re.compile(r'^\s*[@\\]subsection\s+(\S+)')
SUMMARY = re.compile(r'^\s*[@\\]par\s+Release Summary\s*$')
PAR = re.compile(r'^\s*[@\\]par\b')
ANCHOR = re.compile(r'^\s*[@\\]anchor\s+\S+\s*$')
BULLET = re.compile(r'^\s*(?:[-*]|-#)\s')

# the commands that are markup inside a sentence: a line that starts with one of them continues the paragraph or the
# list item (qore#7920); any other command at the start of a line (@par, @parblock, @code, @section, @anchor, ...)
# ends it
INLINE_COMMAND = re.compile(r'^\s*[@\\](ref|c|a|p|e|em|b|link|endlink|tt|n|li)(?![A-Za-z0-9_])')
PAGE = re.compile(r'^/\*\*\s*[@\\]page\s+(\S+)\s+\S')
ANY_SECTION = re.compile(r'^\s*[@\\]section\s+(\S+)')
DETAIL_FILE = re.compile(r'^(\d+)_(.+?)_(\d+(?:_\d+)+)\.dox\.tmpl$')
VERSION = re.compile(r'^qore_(\d+)_(\d+)(?:_(\d+))?$')
# region commands whose content is not checked for entry forms: "start": "end"
REGIONS = {
    'parblock': 'endparblock',
    'code': 'endcode',
    'verbatim': 'endverbatim',
    'htmlonly': 'endhtmlonly',
    'dot': 'enddot',
    'msc': 'endmsc',
}
REGION_START = re.compile(r'[@\\](' + '|'.join(REGIONS) + r')\b')
# a reference with its text in quotes, if any, which can be on the next line, and the commands that give an id a title
REF = re.compile(r'[@\\]ref\s+([\w:~<>-]+(?:\([^()\n]*\))?(?:\.[\w-]+)*)(\s+")?')
TITLE = re.compile(r'^\W*[@\\](?:page|section|subsection|subsubsection)\s+(\S+)\s+\S', re.MULTILINE)
ANCHOR_ID = re.compile(r'[@\\]anchor\s+([\w.:-]+)')
PARBLOCK = re.compile(r'[@\\](end)?parblock\b')
# a backslash before a double quote is read by doxygen as an escaped quote, which leaves the quotes of the
# paragraph unbalanced, so that the following markup (such as "</tt>") is taken as quoted text
QUOTE_TRAP = re.compile(r'\\\\"')
# doxygen's \c and @c take a word, and render nothing for a word that starts with one of these characters: the
# word is then plain text after an empty code span
EMPTY_CODE = re.compile(r'[@\\]c[ \t]+[.?(\[]')
# doxygen reads \n in text as a line break and \r as an unknown command, also in a \c "..." literal
ESCAPE_LITERAL = re.compile(r'[@\\]c[ \t]+"[^"\s]*\\[rnt]')


def section_version(name):
    """Returns the version of a release section as a tuple, or None for a legacy section id."""
    match = VERSION.match(name)
    if not match:
        return None
    return tuple(int(part or 0) for part in match.groups())


def version_suffix(version):
    """Returns the end of the names of the detail pages of a release: 3_0 for 3.0.0, 3_0_1 for 3.0.1."""
    return '_'.join(str(part) for part in (version if version[2] else version[:2]))


def detail_page_for(version, suffix):
    """Returns (page id, file name) of the detail page for the entries of a subsection, or None."""
    for (number, name), suffixes in DETAIL_PAGES.items():
        if suffix in suffixes:
            page_id = f'{name}_{version_suffix(version)}'
            return page_id, f'{number}_{page_id}.dox.tmpl'
    return None


def count_words(lines):
    """Returns the number of words that a reader sees: commands, targets of links and HTML tags do not count."""
    text = ' '.join(lines)
    text = re.sub(r'[@\\](?:ref|subpage)\s+(\S+)(?:\s+"([^"]*)")?', lambda m: m.group(2) or m.group(1), text)
    text = re.sub(r'[@\\](?:section|subsection|anchor)\s+\S+', ' ', text)
    text = re.sub(r'[@\\][A-Za-z]+', ' ', text)
    text = re.sub(r'</?[a-zA-Z][^>]*>', '', text)
    return sum(1 for word in text.split() if re.search(r'\w', word))


def indent(line):
    return len(line) - len(line.lstrip(' \t'))


def split_sections(lines):
    """Returns a list of (name, start line index, end line index) for each release section."""
    starts = [(index, SECTION.match(line).group(1)) for index, line in enumerate(lines) if SECTION.match(line)]
    end = len(lines)
    for index, line in enumerate(lines):
        if line.strip() == '*/':
            end = index
    sections = []
    for pos, (start, name) in enumerate(starts):
        stop = starts[pos + 1][0] if pos + 1 < len(starts) else end
        sections.append((name, start, stop))
    return sections


def skip_region(lines, index, stop, issues):
    """Returns the index of the line after the region starting on line index; reports a region not ended by stop."""
    match = REGION_START.search(lines[index])
    end_cmd = REGIONS[match.group(1)]
    end = re.compile(r'[@\\]' + end_cmd + r'\b')
    if end.search(lines[index], match.end()):
        return index + 1
    for pos in range(index + 1, stop):
        if end.search(lines[pos]):
            return pos + 1
    issues.append((index + 1, f'@{match.group(1)} without @{end_cmd} in its section or subsection'))
    return stop


def check_preamble(name, lines, start, stop, issues):
    """Checks that a section begins with its release summary, and returns the index of its first subsection."""
    first_sub = next((pos for pos in range(start + 1, stop) if SUBSECTION.match(lines[pos])), stop)
    pos = start + 1
    while pos < first_sub and not lines[pos].strip():
        pos += 1
    if pos >= first_sub or not SUMMARY.match(lines[pos]):
        issues.append((pos + 1, f'{name}: the section must begin with "@par Release Summary"; release notes go in '
                       'the summary or in a subsection, never before the summary'))
        return first_sub
    pos += 1
    while pos < first_sub and not lines[pos].strip():
        pos += 1
    if pos < first_sub and re.match(r'^\s*[@\\]parblock\b', lines[pos]):
        pos = skip_region(lines, pos, first_sub, issues)
    else:
        # a summary without @parblock is one paragraph
        while pos < first_sub and lines[pos].strip():
            pos += 1
    for extra in range(pos, first_sub):
        if lines[extra].strip():
            issues.append((extra + 1, f'{name}: text after the release summary and before the first subsection; '
                           'put it in the summary\'s @parblock or in a subsection'))
            break
    return first_sub


def move_advice(version, suffix, details):
    """Returns the text that says where the entries go that are too many on the main page."""
    page = detail_page_for(version, suffix)
    if page is None:
        return 'group related entries or shorten the list'
    page_id, file_name = page
    if page_id in details:
        return (f'move the less important ones to the page {page_id} (doxygen/lang/{file_name}); a new highlight '
                'replaces or joins a less important one')
    return (f'create the page {page_id} (doxygen/lang/{file_name}) with all entries of the subsection, and keep only '
            'the most important ones here (see design/release-notes.md)')


def is_page_link(lines, pos, stop, page_id):
    """True if the paragraph on line pos links to a detail page"""
    text = []
    while pos < stop and lines[pos].strip():
        text.append(lines[pos])
        pos += 1
    return bool(re.search(rf'[@\\]ref\s+{re.escape(page_id)}(?![A-Za-z0-9_])', ' '.join(text)))


def check_subsections(name, lines, first_sub, stop, issues, details=()):
    """Checks the subsection ids and order and the form and number of the entries of a section."""
    version = section_version(name)
    last = -1
    pos = first_sub
    while pos < stop:
        match = SUBSECTION.match(lines[pos])
        if not match:
            pos += 1
            continue
        sub_id = match.group(1)
        suffix = sub_id[len(name) + 1:] if sub_id.startswith(name + '_') else None
        if suffix not in SUBSECTIONS:
            issues.append((pos + 1, f'{name}: subsection "{sub_id}" is not one of the standard subsections: '
                           + ', '.join(f'{name}_{sub}' for sub in SUBSECTIONS)))
        else:
            order = SUBSECTIONS.index(suffix)
            if order <= last:
                issues.append((pos + 1, f'{name}: subsection "{sub_id}" is out of order or repeated; the order is: '
                               + ', '.join(SUBSECTIONS)))
            last = max(last, order)
        sub_stop = next((p for p in range(pos + 1, stop) if SUBSECTION.match(lines[p])), stop)
        start = pos + 1
        page = detail_page_for(version, suffix)
        if page and page[0] in details:
            # a subsection with a detail page begins with a paragraph that links to it
            while start < sub_stop and not lines[start].strip():
                start += 1
            if start < sub_stop and not BULLET.match(lines[start]) and not is_command_line(lines[start]) \
                    and is_page_link(lines, start, sub_stop, page[0]):
                while start < sub_stop and lines[start].strip():
                    start += 1
            else:
                issues.append((pos + 1, f'{name}: {sub_id}: the subsection must begin with a paragraph that links to '
                               f'the page with all entries (@ref {page[0]})'))
        check_entries(name, sub_id, lines, start, sub_stop, issues)
        count = len(list_entries(lines, start, sub_stop))
        limit = MAX_ENTRIES.get(suffix)
        if suffix == 'bug_fixes' and page[0] not in details:
            limit = MAX_BUG_FIXES_WITHOUT_PAGE
        if version >= LIMITS_FROM and limit is not None and count > limit:
            issues.append((pos + 1, f'{name}: {sub_id} has {count} entries, more than {limit}; '
                           + move_advice(version, suffix, details)))
        pos = sub_stop


def list_entries(lines, start, stop):
    """Returns (line number, text) for each entry of a subsection or area, with the white space normalized.

    An entry is a "@par" block with its lists, or a bullet with its nested bullets."""
    entries = []
    current = []
    in_par = False
    region = 0
    base = None
    for index in range(start, stop):
        line = lines[index]
        if not region and (PAR.match(line) or BULLET.match(line)):
            base = indent(line) if base is None else base
            if indent(line) == base and (PAR.match(line) or not in_par):
                in_par = bool(PAR.match(line))
                current = []
                entries.append((index + 1, current))
        if line.strip() and not ANCHOR.match(line):
            current.append(line)
        region += sum(-1 if end else 1 for end in PARBLOCK.findall(line))
    return [(number, ' '.join(' '.join(text).split())) for number, text in entries]


def check_entries(name, sub_id, lines, start, stop, issues):
    """Checks that every paragraph of a subsection is a bullet entry or a @par block."""
    base = None
    pos = start
    while pos < stop:
        line = lines[pos]
        if not line.strip():
            pos += 1
            continue
        if REGION_START.search(line) and not PAR.match(line):
            pos = skip_region(lines, pos, stop, issues)
            continue
        if base is None:
            base = indent(line)
        para_start = pos
        # a paragraph is a run of non-blank lines; regions inside it are skipped as a whole
        while pos < stop and lines[pos].strip():
            if REGION_START.search(lines[pos]):
                pos = skip_region(lines, pos, stop, issues)
            else:
                pos += 1
        first = lines[para_start]
        # anchors label the entry that follows them
        anchored = para_start
        while anchored + 1 < pos and ANCHOR.match(lines[anchored]):
            anchored += 1
        if ANCHOR.match(first):
            first = lines[anchored]
        if BULLET.match(first) or PAR.match(first) or indent(first) > base:
            continue
        issues.append((para_start + 1, f'{name}: {sub_id}: loose paragraph; every entry must be a bullet ("- ...") '
                       'or a "@par Title" block'))


def is_command_line(line):
    """True if the line starts with a command that is not inline markup (see INLINE_COMMAND)"""
    return line.lstrip().startswith(('@', '\\')) and not INLINE_COMMAND.match(line)


def check_lengths(name, lines, start, stop, issues):
    """Checks that no list item or paragraph of a section is longer than MAX_ENTRY_LINES lines."""
    pos = start + 1
    while pos < stop:
        line = lines[pos]
        if not line.strip() or (is_command_line(line) and not BULLET.match(line)):
            if REGION_START.search(line) and not re.match(r'\s*[@\\]parblock\b', line):
                pos = skip_region(lines, pos, stop, [])
            else:
                pos += 1
            continue
        first = pos
        bullet = BULLET.match(line)
        base = indent(line)
        pos += 1
        # the text of an item ends at a blank line, a command, or a nested or following item
        while pos < stop and lines[pos].strip() and not BULLET.match(lines[pos]) \
                and not is_command_line(lines[pos]) and (not bullet or indent(lines[pos]) > base):
            pos += 1
        if pos - first > MAX_ENTRY_LINES:
            what = 'list item' if bullet else 'paragraph'
            issues.append((first + 1, f'{name}: {what} of {pos - first} lines; an entry has at most {MAX_ENTRY_LINES} '
                           'lines: summarize the change and link (@ref) to its documentation'))


def find_titles(source):
    """Returns the ids of the pages and sections in the text of a source, which have a title.

    Doxygen shows no title for an id that is also the id of an anchor."""
    return set(TITLE.findall(source)) - set(ANCHOR_ID.findall(source))


def language_titles(main_page):
    """Returns the ids with a title of the language manual that the main page belongs to."""
    titles = set()
    directories = ((main_page.parent, '*.dox.tmpl'), (main_page.parent / '../../lib', '*.qpp'))
    for directory, pattern in directories:
        for path in directory.glob(pattern):
            titles |= find_titles(path.read_text(encoding='utf-8', errors='replace'))
    return titles


def check_references(lines, start, stop, titles, issues):
    """Checks that the references whose target has no title in the language manual have a text."""
    source = '\n'.join(lines[start:stop])
    for match in REF.finditer(source):
        if not match.group(2) and match.group(1) not in titles:
            number = start + source.count('\n', 0, match.start()) + 1
            issues.append((number, f'the reference to {match.group(1)} needs a text in quotes (@ref {match.group(1)} '
                           '"text"): the reader would see the id, as the target is no page or section of the language '
                           'manual; "doxygen/release-notes-tool.py texts" adds the known texts'))


def check_markup(lines):
    """Returns a list of (line number, message) for the markup that doxygen reads in another way than intended."""
    issues = []
    for number, line in enumerate(lines, 1):
        if QUOTE_TRAP.search(line):
            issues.append((number, 'a backslash before a double quote (\\\\") unbalances doxygen\'s quotes and breaks '
                           'the markup that follows; rephrase or use &quot;'))
        if ESCAPE_LITERAL.search(line):
            issues.append((number, 'a \\c "..." literal with a \\r, \\n or \\t escape renders wrongly (doxygen reads \\n as '
                           'a line break); write <tt>&quot;\\\\r\\\\n&quot;</tt> instead'))
        if EMPTY_CODE.search(line):
            issues.append((number, '\\c before a word starting with ".", "?", "(" or "[" renders an empty code span; '
                           'use <tt>...</tt>'))
    return issues


def inspect_source(source, details=(), titles=()):
    """Returns a list of (line number, message) for each structural problem of the main page of the release notes.

    details has the ids of the detail pages that exist, and titles the ids of the other pages and sections of the
    language manual."""
    lines = source.split('\n')
    titles = find_titles(source).union(titles, details)
    issues = check_markup(lines)
    sections = split_sections(lines)
    if not sections:
        issues.append((1, 'no release sections found'))
    expected = {}
    for name, start, stop in sections:
        first_sub = check_preamble(name, lines, start, stop, issues)
        version = section_version(name)
        if version is None or version < STRICT_FROM:
            continue
        check_subsections(name, lines, first_sub, stop, issues, details)
        check_lengths(name, lines, start, stop, issues)
        if version >= LIMITS_FROM:
            check_references(lines, start, stop, titles, issues)
        words = count_words(lines[start:stop])
        if version >= LIMITS_FROM and words > MAX_SECTION_WORDS:
            issues.append((start + 1, f'{name}: the section has {words} words, more than {MAX_SECTION_WORDS}; keep only '
                           'the most important changes here and move the other entries to the detail pages of the '
                           'release (see design/release-notes.md)'))
        for suffixes in DETAIL_PAGES.values():
            page_id = detail_page_for(version, suffixes[0])[0]
            expected[page_id] = (start, stop)
    for page_id in details:
        if page_id not in expected:
            issues.append((1, f'the detail page {page_id} belongs to no release section'))
            continue
        start, stop = expected[page_id]
        if not re.search(rf'[@\\]subpage\s+{re.escape(page_id)}(?![A-Za-z0-9_])', '\n'.join(lines[start:stop])):
            issues.append((start + 1, f'the section must link to its detail page with "@subpage {page_id}"'))
    return sorted(issues)


def inspect_detail_page(source, page_id, titles=()):
    """Checks a detail page.

    Returns a list of (line number, message) for each structural problem, and its entries (see list_entries())."""
    lines = source.split('\n')
    issues = check_markup(lines)
    match = PAGE.match(lines[0])
    if not match or match.group(1) != page_id:
        issues.append((1, f'the first line must be "/** @page {page_id} <title>", as the file name says'))
    end = max((index for index, line in enumerate(lines) if line.strip() == '*/'), default=len(lines))
    starts = [index for index, line in enumerate(lines[:end]) if ANY_SECTION.match(line)]
    first = starts[0] if starts else end
    if not any(line.strip() in ('@tableofcontents', '\\tableofcontents') for line in lines[:first]):
        issues.append((1, f'{page_id}: no @tableofcontents before the first section'))
    if not starts:
        issues.append((1, f'{page_id}: no sections; each area is a "@section {page_id}_<area> <title>"'))
    seen = set()
    entries = []
    for pos, start in enumerate(starts):
        stop = starts[pos + 1] if pos + 1 < len(starts) else end
        name = ANY_SECTION.match(lines[start]).group(1)
        if not name.startswith(page_id + '_'):
            issues.append((start + 1, f'{page_id}: the id of section "{name}" must begin with "{page_id}_"'))
        if name in seen:
            issues.append((start + 1, f'{page_id}: section "{name}" is repeated'))
        seen.add(name)
        check_entries(page_id, name, lines, start + 1, stop, issues)
        entries += list_entries(lines, start + 1, stop)
        if not entries or entries[-1][0] <= start:
            issues.append((start + 1, f'{page_id}: section "{name}" has no entries'))
    check_lengths(page_id, lines, 0, end, issues)
    check_references(lines, 0, end, find_titles(source).union(titles), issues)
    return sorted(issues), entries


def find_detail_pages(main_page):
    """Returns the files of the detail pages beside the main page: page id -> path."""
    numbers = {(number, name) for number, name in DETAIL_PAGES}
    pages = {}
    for path in sorted(main_page.parent.glob('9*.dox.tmpl')):
        match = DETAIL_FILE.match(path.name)
        if match and (match.group(1), match.group(2)) in numbers:
            pages[f'{match.group(2)}_{match.group(3)}'] = path
    return pages


def inspect_files(main_page):
    """Returns a list of (path, line number, message) for the main page and its detail pages, and their number."""
    details = find_detail_pages(main_page)
    source = main_page.read_text(encoding='utf-8')
    titles = language_titles(main_page)
    issues = [(main_page, *issue) for issue in inspect_source(source, tuple(details), titles)]
    seen = {}
    for page_id, path in details.items():
        source = path.read_text(encoding='utf-8')
        page_issues, entries = inspect_detail_page(source, page_id, titles)
        issues += [(path, *issue) for issue in page_issues]
        for number, text in entries:
            if text in seen:
                issues.append((path, number, f'the same entry is also in {seen[text]}; remove one of them'))
            else:
                seen[text] = f'{path.name}:{number}'
    return issues, 1 + len(details)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('sources', nargs='*', type=Path, default=[DEFAULT_SOURCE],
                        help='main page(s) of release notes to check, each with the detail pages beside it '
                        '(default: %(default)s)')
    args = parser.parse_args()
    failures = 0
    count = 0
    for source in args.sources:
        try:
            issues, files = inspect_files(source)
        except OSError as error:
            issues, files = [(source, 0, str(error))], 1
        count += files
        for path, number, issue in issues:
            print(f'{path}:{number}: {issue}', file=sys.stderr)
            failures += 1
    print(f'Checked {count} release notes sources; {failures} release-note structure errors')
    return int(bool(failures))


if __name__ == '__main__':
    sys.exit(main())
