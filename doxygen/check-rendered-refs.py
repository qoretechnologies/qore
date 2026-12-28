#!/usr/bin/env python3
"""Find unprocessed Doxygen links and Markdown markup in rendered documentation, including subpages, and
documentation that Doxygen leaves out.

With --doxyfile, checks instead that every class, hashdecl, enum and documentation group declared in the *.dox.h files
that the Doxyfile has as input is in the rendered documentation, whose directory must have been empty before the
Doxygen run (Doxygen leaves the pages of earlier runs there).  With --sources, checks that no documentation comment
of the given sources has an unpaired backtick: Doxygen takes a backtick for the start of a code span, also with
MARKDOWN_SUPPORT = NO, reads over the end of the comment looking for its end, and silently drops the class or the
method that the comment documents.  It also checks that no quoted string takes in markup: Doxygen
shows commands and tags in a string as text, or drops them (anchors, sections, tables).  Mostly a quote before the
string has no partner: Doxygen does not end a string at a quote after a backslash, also when the backslash is escaped,
but at the next quote without one, or at the last quote of the comment.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import argparse
from html.parser import HTMLParser
from pathlib import Path
import re
import sys


COMMAND = re.compile(r"[@\\](?:ref|subpage)\s+([\w:.#/-]+)(\s+\")?")
MARKDOWN_LINK = re.compile(r'!?\[[^\[\]]+\]\(\s*[^\s)]+(?:\s+"[^"]*")?\s*\)')
INLINE_MARKDOWN = re.compile(r"(?<!`)`[^`\n]+`(?!`)|(?<!\*)\*\*[^*\n]+\*\*(?!\*)")
FENCED_MARKDOWN = re.compile(r"(?<!`)```[A-Za-z0-9_+.-]*(?!`)")
MARKUP = re.compile("|".join((MARKDOWN_LINK.pattern, INLINE_MARKDOWN.pattern, FENCED_MARKDOWN.pattern)))
BLOCK_ELEMENTS = {"address", "article", "aside", "blockquote", "dd", "div", "dl", "dt",
                  "fieldset", "figcaption", "figure", "footer", "form", "h1", "h2", "h3",
                  "h4", "h5", "h6", "header", "hr", "li", "main", "nav", "ol", "p",
                  "section", "table", "tbody", "td", "th", "thead", "tr", "ul"}
VOID_ELEMENTS = {"area", "base", "br", "col", "embed", "hr", "img", "input",
                 "link", "meta", "param", "source", "track", "wbr"}
LITERAL_ELEMENTS = {"code", "pre", "tt", "script", "style"}

# C++ comments and literals; a comment starts only outside of a literal and the other way around
CXX_COMMENT_OR_LITERAL = re.compile(
    r"/\*.*?(?:\*/|\Z)|//[^\n]*|"
    r'"(?:\\.|[^"\\\n])*"|' r"'(?:\\.|[^'\\\n])*'", re.DOTALL)
DECLARATION = re.compile(r"\bnamespace\s+([\w:]+)\s*\{|(?:\btemplate\s*<[^{};]*?>\s*)?"
                         r"\b(class|struct|enum)\s+(\w+)[^{};()]*\{|[{}]")
GROUP = re.compile(r"[@\\]defgroup\s+(\w+)")
PAGE_TITLE = re.compile(r"<title>[^<]*?: ([\w:]+)(?:&lt;[^<]*)? (?:Class|Struct)(?: Template)? Reference</title>")
ENUM_LINK = re.compile(r'>enum(?:&#160;|\s)+(?:class\s+)?(?:<[^>]*>)*([\w:]+)')

# documentation comments of Qore and qpp sources: "/** ... */" and runs of "#!" or "//!" lines, at the start of a line
DOC_COMMENT = re.compile(r"^[ \t]*/\*\*.*?\*/|(?:^[ \t]*(?:#|//)![^\n]*(?:\n|\Z))+", re.DOTALL | re.MULTILINE)
CODE_SPAN = re.compile(r"\\`|[@\\](code|verbatim|htmlonly)\b.*?[@\\]end\1\b|(?<!`)(`{1,2})(?!`)", re.DOTALL)

# what Doxygen reads as one token when it looks for quoted strings in a comment: a literal block, a reference with its
# label, an HTML tag with its attributes, a quote in single quotes, an escaped character, or a string, which ends at the
# first quote that is not after a backslash, or at the last quote if there is none
QUOTE_TOKEN = re.compile(
    r"""[@\\](code|verbatim|htmlonly|dot|msc)\b.*?[@\\]end\1\b"""
    r"""|[@\\](?:ref|subpage)\s+[^\s"]+[ \t]+"(?:\\.|[^"\\])*\\*\""""
    r"""|</?[A-Za-z](?:[^<>"]|"[^"]*")*>|'\\?"'|\\.|(?P<string>"(?:[^"]|(?<=\\)")*")""", re.DOTALL)
# the markup that a string can take in: Doxygen shows it as text there, or drops it
MARKUP_IN_STRING = re.compile(
    r"\\[\\@]|(?P<command>[@\\](?:[abcep]|anchor|code|copydoc|deprecated|em|endcode|htmlonly|image|li|link|note|page"
    r"|par|param|ref|return|returns|section|see|since|subpage|subsection|subsubsection|throw|throws|verbatim|warning)"
    r"(?=\s|\{|$))|(?P<tag></?(?:tt|b|i|em|strong|code|pre|a|table|tr|td|th|ul|ol|li|p)\b[^<>]*(?:>|\Z))")

class ReferenceChecker(HTMLParser):
    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.stack = []
        self.findings = []
        self.prose = []

    def flush_prose(self):
        # Doxygen auto-links a URL even when it leaves surrounding Markdown
        # untouched, splitting one visible link across multiple HTML text nodes.
        text = ''.join(data for data, _ in self.prose)
        index = offset = local_offset = 0
        line = self.prose[0][1] if self.prose else 0
        for match in MARKUP.finditer(text):
            while offset + len(self.prose[index][0]) <= match.start():
                offset += len(self.prose[index][0])
                index += 1
                local_offset = 0
                line = self.prose[index][1]
            start = match.start() - offset
            line += self.prose[index][0].count("\n", local_offset, start)
            local_offset = start
            self.findings.append((line, ' '.join(match.group().split())))
        self.prose.clear()

    def handle_starttag(self, tag, attrs):
        if tag in BLOCK_ELEMENTS:
            self.flush_prose()
        if tag in VOID_ELEMENTS:
            return
        classes = (dict(attrs).get("class") or "").split()
        parent_literal = bool(self.stack and self.stack[-1][1])
        literal = (tag in LITERAL_ELEMENTS or bool(set(classes) & {"fragment", "line", "tt"})
                   or parent_literal)
        inline_literal = literal and (self.stack[-1][2] if parent_literal else
                                      tag in {"code", "tt"} or (tag == "span" and "tt" in classes))
        if literal and not parent_literal:
            if inline_literal:
                # Ignore the literal's contents but retain surrounding prose:
                # **a <code>field</code> value** is still unprocessed Markdown.
                self.prose.append(("{code}", self.getpos()[0]))
            else:
                self.flush_prose()
        self.stack.append((tag, literal, inline_literal))

    def handle_startendtag(self, tag, attrs):
        self.handle_starttag(tag, attrs)
        if tag not in VOID_ELEMENTS:
            self.handle_endtag(tag)

    def handle_endtag(self, tag):
        if tag in BLOCK_ELEMENTS or (self.stack and self.stack[-1][1] and not self.stack[-1][2]):
            self.flush_prose()
        for index in range(len(self.stack) - 1, -1, -1):
            if self.stack[index][0] == tag:
                del self.stack[index:]
                break

    def handle_data(self, data):
        if self.stack and self.stack[-1][1]:
            return
        self.prose.append((data, self.getpos()[0]))
        for match in COMMAND.finditer(data):
            target, quoted_label = match.groups()
            # Allow prose about the directive itself, e.g. "resolve @ref tags".
            # Links with labels, qualified symbols or module intro targets are unambiguous.
            if quoted_label or "::" in target or target.endswith("intro"):
                line = self.getpos()[0] + data[:match.start()].count("\n")
                self.findings.append((line, match.group().strip()))


def check_html(html):
    checker = ReferenceChecker()
    checker.feed(html)
    checker.close()
    checker.flush_prose()
    return sorted(checker.findings)


def html_files(roots):
    """Follow composed-documentation symlinks once, without directory cycles."""
    pending = list(roots)
    seen = set()
    while pending:
        path = pending.pop()
        resolved = path.resolve()
        if resolved in seen:
            continue
        seen.add(resolved)
        if path.is_dir():
            pending.extend(path.iterdir())
        elif path.suffix.lower() == ".html" and path.is_file():
            yield path


def unpaired_backticks(text):
    """Returns the line numbers of the backticks in documentation comments that no later backtick pairs with."""
    lines = []
    for comment in DOC_COMMENT.finditer(text):
        body = comment.group()
        pos = 0
        while (match := CODE_SPAN.search(body, pos)):
            pos = match.end()
            if not match.group(2):
                continue
            end = re.compile(rf"(?<!`){match.group(2)}(?!`)").search(body, pos)
            if not end:
                lines.append(text.count("\n", 0, comment.start() + match.start()) + 1)
                break
            pos = end.end()
    return lines


def swallowed_markup(string, literal):
    r"""Returns the first markup in a quoted string that Doxygen does not process there, or None.

    A tag in a literal string, the argument of a \c command, is meant as it is written (\c "<code>: <text>"), but not
    after a quote with a backslash, which can be the one that was meant as the end of the string.
    """
    for match in MARKUP_IN_STRING.finditer(string):
        if match.group("command") or (match.group("tag") and
                                      (not literal or '\\"' in string[:match.start()])):
            return match.group()
    return None


def shifted_quotes(text):
    """Returns the (line number, markup) of the quoted strings in documentation comments that take in markup."""
    found = []
    for comment in DOC_COMMENT.finditer(text):
        body = comment.group()
        for token in QUOTE_TOKEN.finditer(body):
            literal = body[:token.start()].rstrip().endswith(("\\c", "@c"))
            if token.group("string") and (markup := swallowed_markup(token.group(), literal)):
                # the strings after the first one of a comment are shifted, too
                found.append((text.count("\n", 0, comment.start() + token.start()) + 1, markup))
                break
    return found


def doxyfile_inputs(text):
    """Returns the *.dox.h files that the last INPUT line of a Doxyfile names."""
    lines = re.findall(r"^INPUT[ \t]*=(.*)$", text.replace("\\\n", " "), re.MULTILINE)
    names = re.findall(r'"([^"]*)"|(\S+)', lines[-1]) if lines else []
    return [Path(quoted or plain) for quoted, plain in names if (quoted or plain).endswith(".dox.h")]


def declarations(text):
    """Returns the (kind, qualified name) of the classes, structs, enums and groups declared in a *.dox.h file."""
    found = [("group", name) for comment in CXX_COMMENT_OR_LITERAL.findall(text) if comment.startswith("/")
             for name in GROUP.findall(comment)]
    code = CXX_COMMENT_OR_LITERAL.sub(lambda match: " " if match.group().startswith("/") else '""', text)
    scope = []
    for match in DECLARATION.finditer(code):
        namespace, kind, name = match.groups()
        if match.group() == "}":
            if scope:
                scope.pop()
            continue
        if kind:
            found.append((kind, "::".join([part for part in scope if part] + [name])))
        scope.append(namespace or name or "")
    return found


def group_page(name):
    """Returns the file name of the page of a group (CASE_SENSE_NAMES = NO)."""
    return "group__" + re.sub("[A-Z]", lambda match: "_" + match.group().lower(), name.replace("_", "__")) + ".html"


def missing_documentation(inputs, roots):
    """Returns the (file, kind, name) of the declarations in the inputs that the rendered documentation lacks."""
    pages = set()
    classes = set()
    enums = set()
    for path in html_files(roots):
        pages.add(path.name)
        html = path.read_text(encoding="utf-8", errors="replace")
        if match := PAGE_TITLE.search(html):
            classes.add(match.group(1))
        enums.update(name.split("::")[-1] for name in ENUM_LINK.findall(html))
    missing = []
    for source in inputs:
        for kind, name in declarations(source.read_text(encoding="utf-8", errors="replace")):
            present = (group_page(name) in pages if kind == "group"
                       else name.split("::")[-1] in enums if kind == "enum" else name in classes)
            if not present:
                missing.append((source, kind, name))
    return missing


def check_sources(paths):
    failures = 0
    for path in paths:
        text = path.read_text(encoding="utf-8", errors="replace")
        for line, markup in shifted_quotes(text):
            print(f'{path}:{line}: Doxygen reads the markup {" ".join(markup.split())} as part of a quoted string that '
                  'starts in this line of a documentation comment: it does not end a string at a double quote after a '
                  r'backslash; write <tt>\\</tt> for a backslash, without quotes, &quot; for a double quote without a '
                  'partner, and no markup in quotes', file=sys.stderr)
            failures += 1
        for line in unpaired_backticks(text):
            print(f"{path}:{line}: unpaired backtick in a documentation comment: Doxygen drops the documented "
                  "declaration; name the character in words", file=sys.stderr)
            failures += 1
    print(f"Checked {len(paths)} source files; {failures} faults in documentation comments")
    return 1 if failures else 0


def check_declarations(parser, doxyfile, roots):
    inputs = doxyfile_inputs(doxyfile.read_text(encoding="utf-8"))
    if not inputs:
        parser.error(f"no *.dox.h input in {doxyfile}")
    missing = missing_documentation(inputs, roots)
    for source, kind, name in missing:
        print(f"{source}: {kind} {name} is not in the rendered documentation", file=sys.stderr)
    print(f"Checked the declarations of {len(inputs)} files; {len(missing)} missing in the documentation")
    return 1 if missing else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("paths", type=Path, nargs="+", help="HTML files or documentation roots, or source files")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--doxyfile", type=Path, help="check that the declarations in its input are documented")
    mode.add_argument("--sources", action="store_true", help="check the documentation comments of source files")
    args = parser.parse_args()
    for path in args.paths:
        if not path.exists():
            parser.error(f"documentation path does not exist: {path}")
    if args.sources:
        return check_sources(args.paths)
    if args.doxyfile:
        return check_declarations(parser, args.doxyfile, args.paths)
    count = failures = 0
    for path in html_files(args.paths):
        count += 1
        html = path.read_text(encoding="utf-8", errors="replace")
        if not COMMAND.search(html) and not any(token in html for token in ("](", "`", "**")):
            continue
        for line, command in check_html(html):
            print(f"{path}:{line}: unprocessed documentation markup: {command}", file=sys.stderr)
            failures += 1
    if not count:
        parser.error("no rendered HTML files found")
    print(f"Checked {count} HTML files; {failures} unprocessed documentation markup occurrences")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
