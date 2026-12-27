#!/usr/bin/env python3
"""Move entries of the Qore language release notes to the pages of the release and prove that none is lost.

The main page (doxygen/lang/900_release_notes.dox.tmpl) of a major release has only its most important changes; the
detail pages of the release hold every entry, grouped by area (see design/release-notes.md).

  release-notes-tool.py areas                    lists the areas of the detail pages
  release-notes-tool.py import BASE OTHER        brings the entries that OTHER adds or changes, compared with the
                                                 merge base of BASE and OTHER, to the pages of the current tree
  release-notes-tool.py compare OLD NEW          compares the entries of two revisions (WORKTREE: the current tree)
  release-notes-tool.py texts                    adds the missing texts of references whose target has a title

An import changes either all files or none: it ends with an error that names every entry that it cannot place, that
both sides changed, or that OTHER removed.  It does nothing for an entry that the tree has already, so it can be
repeated.  Entries are the same if they differ only in white space, in the anchors before them and in the texts of their
references.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import argparse
from collections import Counter
import difflib
import html
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
NOTES_DIR = 'doxygen/lang'
MAIN_PAGE = f'{NOTES_DIR}/900_release_notes.dox.tmpl'
WORKTREE = 'WORKTREE'

# the kinds of detail pages: (file number, name of the file and the page) -> the subsections of the main page whose
# entries the page holds, with the prefix of the area ids of each
DETAIL_KINDS = {
    ('901', 'porting'): {'compatibility': ''},
    ('902', 'new_features'): {'new_features': ''},
    ('903', 'module_changes'): {'updated_modules': 'updated_', 'new_user_modules': 'new_'},
    ('904', 'bug_fixes'): {'bug_fixes': ''},
}

SECTION = re.compile(r'^\s*[@\\]section\s+(\S+)\s*(.*)$')
SUBSECTION = re.compile(r'^\s*[@\\]subsection\s+(\S+)\s*(.*)$')
RELEASE = re.compile(r'^qore_(\d+)_(\d+)_(\d+)$')
ENTRY_START = re.compile(r'^( *)([@\\]par\b|[@\\]anchor\s|[-*]\s)')
REGION = re.compile(r'[@\\](end)?(parblock|code|verbatim|htmlonly|dot|msc)\b')
ANCHOR_LINE = re.compile(r'^\s*[@\\]anchor\s+(\S+)\s*$')
# a reference: the target is a symbol, which can have arguments, or an id; a text follows in quotes
REF = re.compile(r'([@\\]ref\s+)([\w:~<>-]+(?:\([^()\n]*\))?(?:\.[\w-]+)*)(\s+"[^"]*")?')
TITLE = re.compile(r'^\W*[@\\](?:page|section|subsection|subsubsection)\s+([\w:.-]+)\s+(\S.*?)\s*$')
MAX_LINE = 120
MAX_ENTRY_LINES = 4
ISSUE_LINK = re.compile(r'\(?(?:see |issues? )?<a href="https://github\.com/[^"]*/issues/\d+">[^<]*</a>\)?')

# Words that tell the area of an entry: (weight, pattern).  A match in the title (or the first words of a bullet)
# counts three times.  The best area is taken only if it is clearly better than the next one (see classify()).
TOPICS = {
    'sandboxing': (
        (4, r'sandbox\w*|restricted (?:code|from|programs?|callers?|handlers?|rest|classes)|PO_NO_\w+|tenants?'),
        (4, r'restricting|untrusted|code that is not trusted|functional[- ]domains?|QDOM_\w+|publi(?:shed objects?|cation)'),
        (2, r'trusted|lent|caller\'s restrictions|restrictions?|NETWORK-ACCESS-DENIED'),
    ),
    'sql': (
        (4, r'SqlUtil|Datasource\w*|SQLStatement|PostgreSQL|pgsql|MySQL|Oracle|Firebird|SQLite|sqlite3|SQL Server|DBI\w*'),
        (4, r'upserts?|Schemas? (?:align\w*|and table|drop\w*)|ColumnarResult|TableMapper|BulkSqlUtil|\w+SqlUtil(?:Base)?'),
        (2, r'SQL|transactions?|commit\w*|database|select options?'),
    ),
    'tls': (
        (4, r'TLS|SSL\w*|ssl_\w+|OpenSSL|certificates?|CA certificates?|peer verification|private keys?'),
    ),
    'urls': (
        (4, r'URLs?|URIs?|redirects?|parse_ur[li]\w*|query strings?|get_(?:safe|masked)_url|UrlParseMode|authority'),
        (2, r'percent-encod\w*|origins?|hosts? (?:in brackets|that can hold)'),
    ),
    'http_server': (
        (5, r'Http(?:Server|Listener)\w*|RestHandler|WebSocketHandler|ServerSentEventHandler|HTTP servers?'),
        (3, r'request handlers?|HTTP handlers?|listeners?|request bod(?:y|ies)|DataStreamRequestHandler'),
    ),
    'http': (
        (4, r'HTTPClient|HttpClientIo|RestClient(?:Io)?|HTTP clients?|WebSocketClient\w*|WebSocket|HTTP/[123](?:\.[01x])?'),
        (4, r'Sockets?|FtpClient|FTP|Server-Sent Events?|SSE|poll operations?|AsyncSocketIo|QUIC|getaddrinfo\w*'),
        (2, r'HTTP|headers?|proxy|connections?|IPv6|asynchronous I/O|resolver'),
    ),
    'strings': (
        (4, r'encodings?|UTF-\d+\w*|regular expressions?|regex\w*|sprintf\w*|INVALID-ENCODING|byte order mark|INVALID-ENCODING'),
        (4, r'strings? (?:not valid|with a NUL|operations?)|substitution|NUL character|base64|case conversion|transliterat\w*'),
        (2, r'strings?|characters?|format\w*|text|split|trim'),
    ),
    'dates': (
        (4, r'dates?|durations?|time ?zones?|arbitrary-precision|ISO 8601|midnight|UTC offset|division by zero|NaN'),
        (3, r'round\w*|pow|numbers?|floats?|float values|integer arithmetic|microseconds|years?|weeks?'),
    ),
    'files': (
        (4, r'File(?:InputStream|OutputStream|::\w+)?|ReadOnlyFile|Dir|pipes?|descriptors?|signals?|SIG[A-Z]+\d?|fork'),
        (4, r'child process(?:es)?|backquote|named pipes?|mkdir|stdin|stdout|stderr|umask|temporary directory'),
        (2, r'files?|paths?|directory|process(?:es)?|commands?'),
    ),
    'threads': (
        (4, r'ThreadPool|Queue|Counter|garbage collect\w*|deadlock\w*|thread-local|thread_local|cancell?\w*|AsyncIoController'),
        (4, r'ProgramControl|background|cycles?|recursive graph|Programs? (?:object|teardown|thread)|destructors?|memory leak|data races?'),
        (3, r'threads?|closures?|stack|Program(?:::\w+)?'),
        (1, r'crash\w*|memory'),
    ),
    'types': (
        (4, r'weak (?:references?|assignments?)|typed lists?|operators?|lvalues?|casts?|softlist|or[- ]nothing|slices?'),
        (3, r'hash(?:es)?|lists?|references?|implicit (?:index|arguments?)|elements?|containers?|NOTHING|buffer'),
        (2, r'types?|values?'),
    ),
    'language': (
        (4, r'parse[- ](?:errors?|options?|time|directives?|depth)|%?%modern|keywords?|overload\w*|namespaces?|hashdecls?'),
        (4, r'private:internal|initializers?|abstract|(?:static|private|public) methods?|call references?|%?%\w[\w-]*'),
        (3, r'class(?:es)?|methods?|constants?|members?|statements?|declarations?|modules? (?:export|declaration)\w*'),
        (2, r'parser?|variables?|inherit\w*'),
    ),
    'data_providers': (
        (5, r'data providers?|DataProvider\w*|ConnectionProvider|FileLocationHandler|file locations?|DPQL|\w+DataProvider|'
            r'File ?Pollers?|File Polling|FTP Pollers?|filesystem connections?'),
        (3, r'connection options?|REST schemas?|record types?|connection (?:url|scheme)s?|AbstractConnection|type cache'),
    ),
    'modules': (
        (4, r'\w+Util module|CsvUtil|FixedLengthUtil|Swagger|API (?:schemas?|documents?)|OpenApi3|Logger\w*|Mime|MailMessage|Pop3Client|SmtpClient|Util'),
        (4, r'yaml|linenoise|dataframe|ml|json|TOON|Qdx|QUnit|\w+RestClient'),
        (2, r'modules?'),
    ),
    'performance': (
        (5, r'AOT|JIT|IR|LLVM|execution modes?|qcc'),
        (3, r'faster|compil\w+|optimi[sz]\w+'),
    ),
    'data': (
        (4, r'serializ\w*|digests?|password|key derivation|streams?|Parquet|Arrow|buffers?'),
    ),
    'tools': (
        (5, r'debuggers?|debugging|qdbg\w*|qdp|qget|qdx|qpp|editors?|LSP|REPL|command[- ]line|GetOpt|breakpoints?|breakpoint'),
        (4, r'astparser|qschema|sqlutil --dump|DebugProgram'),
    ),
    'building': (
        (6, r'C\+\+ (?:API|headers?|code)|CMake|building|Qore did not compile|binary modules?|module API|RPMs?|Qore\w+::\w+'),
        (3, r'headers? files?|builds?|qpp|\w+Helper|ExceptionSink|ABI|macros?'),
    ),
}

# an area is clear if its score is at least MIN_SCORE and MIN_RATIO times the score of the next one
MIN_SCORE = 14
MIN_RATIO = 2.5

# the topics that count for a second one on pages without an area of the first
TOPIC_FALLBACK = {
    'http_server': 'http', 'tls': 'http', 'performance': 'language', 'data': 'types', 'tools': 'modules',
    'types': 'language', 'dates': 'data', 'modules': 'data_providers',
    'storage': 'services',
}

# the areas of the modules, by the name of the module and the description of its entry
MODULE_TOPICS = (
    ('tools', r'Debug\w*|Vsc\w+|QLS|Qdx|Qorize|QUnit|astparser|reflection|QoreRepl|QoreCode\w+|QoreHistory|LineCoverage|'
              r'QoreApiMetadata|ParseOptions|TerminalFormat|SandboxPublication|linenoise'),
    ('ai', r'AgUi|A2a\w+|Mcp\w+|QoreAgent\w+|QoreLlm\w+|QoreGuardrails|QoreRag\w+|QoreMedia\w+|QoreML\w+|QoreModel\w+|'
           r'QoreOcr\w+|QoreOnnx\w+|QoreSpeech\w+|QoreStructured\w+|QoreTokenizer\w+|QoreVision\w+|DataProviderML|'
           r'QoreAsyncJobUtils|LoggerSemanticSearch|(?:Anthropic|AssemblyAi|AwsTextract|AzureDocument\w+|AzureOpenAi|'
           r'Bedrock|Bfl|BgeM3\w*|Chroma|Cohere|Deepgram|DeepSeek|ElevenLabs|Exa|Firecrawl|Fireworks|Gemini\w*|'
           r'GoogleDocumentAi|Grok|Groq|HuggingFace|Jina|LlamaParse|Milvus|Mistral|Ollama|OpenAi|Perplexity|Pinecone|'
           r'Qdrant|SGLang|StabilityAi|Tavily|Together|Unstructured|VertexAi|Voyage|Weaviate)\w*'),
    ('sql', r'\w*SqlUtil\w*|Schema|SchemaReverse|DbDataProvider|DatasourceProvider|TableMapper|\w*DataFrame'),
    ('formats', r'AvroUtil|AwsEventStream|Csv\w+|Edifact\w+|FixedLength\w+|Hl7\w+|Json(?:File\w+|Ld|Patch)|Ndjson\w+|'
                r'Yaml(?:Document\w+|Schema|TagHandler)|ValueMask|DataStreamUtil|FsUtil|TextWrap|Mime|Util|MailMessage|'
                r'FileDataProvider|FilePoller|GeneratorDataProvider|Mapper'),
    ('schemas', r'AsyncApi\w*|GraphQL\w*|OpenApi3\w*|Swagger\w*|RestSchema\w+|Connect|ConnectDataProvider|'
                r'SearchIndexDataProvider'),
    ('http', r'AsyncSocketIo|DataStream\w+|Http\w+|Rest(?:Client\w*|Handler)|WebSocket\w+|WebUtil|ServerSentEvent\w+|'
             r'Ftp\w+|Imap\w+|Pop3\w+|Smtp\w+|Telnet\w+|JsonRpc\w+|YamlRpc\w+|UrlDownloader|MllpUtil|sshutil|Krb5Util|'
             r'ProducerClose'),
    ('core', r'ConnectionProvider|DataProvider|FileLocationHandler|ProviderIndex\w*|Logger\w*|QoreCrypto|'
             r'\w+LoggerAppender'),
    ('storage', r'(?:AwsS3|Dropbox|GoogleCloudStorage|GoogleDrive|OneDrive|SharePoint|Memcached|MongoDb|OpenSearch|'
                r'ElasticSearch|Redis)\w*|AzureAuth|GcpAuth|Aws\w+'),
    ('services', r'\w+(?:DataProvider|RestClient|WebSocketClient)|OneRecord\w+'),
)
MODULE_NAME = re.compile(r'^- (?:the )?(?:[@\\]ref\s+\S+\s+"([^"]+)"|[@\\]c\s+(\w+)|<tt>(\w+)</tt>)')


class NotesError(Exception):
    """An error that is reported without a stack trace."""


def markup_to_text(text):
    """Returns the text of an entry without its doxygen commands, links to issues and white space."""
    text = ISSUE_LINK.sub('', text)
    text = re.sub(r'[@\\]anchor\s+\S+', '', text)
    text = re.sub(r'[@\\](?:ref|subpage)\s+(\S+)(?:\s+"([^"]*)")?', lambda m: m.group(2) or m.group(1), text)
    text = re.sub(r'[@\\](?:end)?parblock\b|[@\\](?:par|c|a|p|e|em|b)\s+', ' ', text)
    text = re.sub(r'</?[a-zA-Z][^>]*>', '', text)
    text = html.unescape(text).replace('\\', '')
    text = re.sub(r'(?<![\w%])%(?=\w)', '', text).replace('%%', '%')
    return ' '.join(text.split())


def item_key(lines):
    """Returns text for comparisons: white space and the texts of references do not count."""
    return ' '.join(REF.sub(r'\1\2', ' '.join(' '.join(lines).split())).split())


class Entry:
    """One entry: a "@par" block or a bullet, with the anchors before it and the blank lines after it."""

    def __init__(self, lines):
        self.lines = list(lines)

    @property
    def lines(self):
        """The lines of the entry; assign a new list to change them."""
        return self._lines

    @lines.setter
    def lines(self, lines):
        self._lines = lines
        self._key = None

    @property
    def anchors(self):
        """The lines of the anchors in front of the entry."""
        count = 0
        while count < len(self.lines) and ANCHOR_LINE.match(self.lines[count]):
            count += 1
        return self.lines[:count]

    @property
    def body(self):
        """The lines of the entry without its anchors and the blank lines after it."""
        lines = self.lines[len(self.anchors):]
        while lines and not lines[-1].strip():
            lines = lines[:-1]
        return lines

    @property
    def key(self):
        """The text by which entries are compared (see item_key())."""
        if self._key is None:
            self._key = item_key(self.body)
        return self._key

    @property
    def is_par(self):
        return bool(re.match(r'\s*[@\\]par\b', self.body[0])) if self.body else False

    @property
    def title(self):
        """The title of a "@par" block, or the text of a bullet up to its nested bullets."""
        if self.is_par:
            return markup_to_text(self.body[0])
        return markup_to_text(' '.join(split_items(self.body)[0]))[2:]

    @property
    def text(self):
        return markup_to_text(' '.join(self.body))

    @property
    def module(self):
        """The name of the module of an entry of the module subsections, or None."""
        match = MODULE_NAME.match(' '.join(' '.join(self.body).split()))
        return next((name for name in match.groups() if name), None) if match else None


def split_entries(lines):
    """Splits the lines of a group in the lines before its first entry and its entries."""
    before = []
    entries = []
    current = None
    base = None
    depth = 0
    open_anchor = False
    for line in lines:
        match = ENTRY_START.match(line) if not depth else None
        if match and base is None:
            base = len(match.group(1))
        starts = bool(match) and len(match.group(1)) == base
        # the anchors before an entry belong to it, and a list after a "@par" block is a part of the block
        if starts and current is not None:
            bullet = match.group(2)[0] in '-*'
            if open_anchor or (bullet and any(re.match(r'\s*[@\\]par\b', text) for text in current)):
                starts = False
        if starts:
            current = [line]
            entries.append(current)
            open_anchor = bool(ANCHOR_LINE.match(line))
        elif current is None:
            before.append(line)
        else:
            current.append(line)
            if line.strip() and not ANCHOR_LINE.match(line):
                open_anchor = False
        for end, _ in REGION.findall(line):
            depth = max(0, depth - 1) if end else depth + 1
    return before, [Entry(entry) for entry in entries]


def split_items(lines):
    """Splits the lines of an entry in its own lines and the lists of lines of its nested bullets."""
    nested = [len(line) - len(line.lstrip()) for line in lines[1:] if re.match(r'\s*[-*]\s', line)]
    if not nested or REGION.search(' '.join(lines)):
        return lines, []
    base = min(nested)
    head = []
    items = []
    for line in lines:
        if line is not lines[0] and re.match(rf'^ {{{base}}}[-*]\s', line):
            items.append([line])
        elif items:
            items[-1].append(line)
        else:
            head.append(line)
    return head, items


class Group:
    """The entries of a subsection of the main page or of an area of a detail page."""

    def __init__(self, path, name, title, heading, lines, suffix):
        self.path = path
        self.name = name
        self.title = title
        self.heading = heading
        self.suffix = suffix
        self.before, self.entries = split_entries(lines)

    def lines(self):
        return [self.heading] + self.before + [line for entry in self.entries for line in entry.lines]


class NotesPage:
    """A page: lines that are kept as they are, and groups of entries."""

    def __init__(self, path, source):
        self.path = path
        self.parts = []
        self.source = source

    @property
    def groups(self):
        return [part for part in self.parts if isinstance(part, Group)]

    def render(self):
        lines = []
        for part in self.parts:
            lines += part.lines() if isinstance(part, Group) else part
        return '\n'.join(lines)


def page_end(lines):
    """Returns the index of the line that ends the comment of a page."""
    ends = [index for index, line in enumerate(lines) if line.strip() == '*/']
    return ends[-1] if ends else len(lines)


def read_main_page(source, release):
    """Reads the section of a release of the main page as groups, and everything else as it is."""
    page = NotesPage(MAIN_PAGE, source)
    lines = source.split('\n')
    end = page_end(lines)
    sections = [(index, SECTION.match(line).group(1)) for index, line in enumerate(lines) if SECTION.match(line)]
    start = next((index for index, name in sections if name == release), None)
    if start is None:
        raise NotesError(f'{MAIN_PAGE}: no section {release}')
    stop = next((index for index, _ in sections if index > start), end)
    subs = [index for index in range(start, stop) if SUBSECTION.match(lines[index])]
    page.parts.append(lines[:subs[0] if subs else stop])
    for pos, index in enumerate(subs):
        name, title = SUBSECTION.match(lines[index]).groups()
        last = subs[pos + 1] if pos + 1 < len(subs) else stop
        page.parts.append(Group(MAIN_PAGE, name, title, lines[index], lines[index + 1:last],
                                name[len(release) + 1:]))
    page.parts.append(lines[stop:])
    return page


def read_detail_page(path, source, page_id, suffixes):
    """Reads a detail page: each of its sections is an area with entries."""
    page = NotesPage(path, source)
    lines = source.split('\n')
    end = page_end(lines)
    starts = [index for index, line in enumerate(lines[:end]) if SECTION.match(line)]
    page.parts.append(lines[:starts[0] if starts else end])
    for pos, index in enumerate(starts):
        name, title = SECTION.match(lines[index]).groups()
        stop = starts[pos + 1] if pos + 1 < len(starts) else end
        area = name[len(page_id) + 1:]
        suffix = next((suffix for suffix, prefix in suffixes.items() if area.startswith(prefix)), None)
        page.parts.append(Group(path, name, title, lines[index], lines[index + 1:stop], suffix))
    page.parts.append(lines[end:])
    return page


def detail_pages(release):
    """Returns the possible detail pages of a release: path -> (page id, subsections)."""
    match = RELEASE.match(release)
    version = f'{match.group(1)}_{match.group(2)}' if match.group(3) == '0' else '_'.join(match.groups())
    return {f'{NOTES_DIR}/{number}_{name}_{version}.dox.tmpl': (f'{name}_{version}', suffixes)
            for (number, name), suffixes in DETAIL_KINDS.items()}


def git(root, *args, check=True):
    result = subprocess.run(['git', '-C', str(root), *args], capture_output=True, text=True, encoding='utf-8')
    if result.returncode and check:
        raise NotesError(f'git {" ".join(args)}: {result.stderr.strip()}')
    return result.stdout if not result.returncode else None


def read_source(root, rev, path):
    """Returns the text of a file in a revision or in the current tree, or None if it does not exist there."""
    if rev == WORKTREE:
        file = root / path
        return file.read_text(encoding='utf-8') if file.exists() else None
    if git(root, 'ls-tree', '--name-only', rev, '--', path).strip() != path:
        return None
    return git(root, 'show', f'{rev}:{path}')


class Notes:
    """The release notes of one release in a revision or in the current tree."""

    def __init__(self, root, rev, release):
        self.release = release
        source = read_source(root, rev, MAIN_PAGE)
        if source is None:
            raise NotesError(f'{rev}: no file {MAIN_PAGE}')
        self.main = read_main_page(source, release)
        self.details = []
        covered = set()
        for path, (page_id, suffixes) in detail_pages(release).items():
            source = read_source(root, rev, path)
            if source is not None:
                self.details.append(read_detail_page(path, source, page_id, suffixes))
                covered |= set(suffixes)
        # a subsection of the main page with a detail page has only new texts about entries of the detail page
        self.groups = [group for group in self.main.groups if group.suffix not in covered]
        self.groups += [group for page in self.details for group in page.groups]

    @property
    def pages(self):
        return [self.main] + self.details

    def entries(self):
        return [(group, entry) for group in self.groups for entry in group.entries]

    def rest(self):
        """The text of the main page outside of the subsections of the release."""
        return ['\n'.join(part).strip() for part in self.main.parts if not isinstance(part, Group)]

    def areas(self, suffix):
        return [group for group in self.groups if group.suffix == suffix]


def newest_release(source):
    for line in source.split('\n'):
        match = SECTION.match(line)
        if match and RELEASE.match(match.group(1)):
            return match.group(1)
    raise NotesError(f'{MAIN_PAGE}: no release section')


def default_release(root):
    """The newest release with detail pages, or the newest release."""
    source = (root / MAIN_PAGE).read_text(encoding='utf-8')
    for line in source.split('\n'):
        match = SECTION.match(line)
        if match and RELEASE.match(match.group(1)) \
                and any((root / path).exists() for path in detail_pages(match.group(1))):
            return match.group(1)
    return newest_release(source)


def topic_scores(entry):
    """Returns the score of each topic for the text of an entry."""
    title = entry.title if entry.is_par else ' '.join(entry.title.split()[:14])
    body = entry.text[len(title):]
    scores = Counter()
    for topic, patterns in TOPICS.items():
        for weight, pattern in patterns:
            regex = re.compile(rf'(?<![\w])(?:{pattern})(?![\w])', re.IGNORECASE if topic != 'http' else 0)
            scores[topic] += 3 * weight * min(2, len(regex.findall(title))) + weight * min(3, len(regex.findall(body)))
    return scores


def classify_module(entry, areas, groups):
    """Returns the area of an entry about a module, or None: that of its other entries, or by its name."""
    name = entry.module
    if not name:
        return None
    for group in groups:
        if any(other.module == name for other in group.entries):
            return group
    for topic, pattern in MODULE_TOPICS:
        if re.fullmatch(pattern, name):
            return areas.get(topic) or areas.get(TOPIC_FALLBACK.get(topic))
    return None


def classify(entry, suffix, groups):
    """Returns the group of an entry, or None if its area is not clear."""
    if len(groups) == 1:
        return groups[0]
    prefix = next(prefixes[suffix] for prefixes in DETAIL_KINDS.values() if suffix in prefixes)
    areas = {re.sub(r'^[a-z_]+?_\d+(?:_\d+)*_', '', group.name)[len(prefix):]: group for group in groups}
    if suffix in ('updated_modules', 'new_user_modules'):
        return classify_module(entry, areas, groups)
    scores = Counter()
    for topic, score in topic_scores(entry).items():
        while topic is not None and topic not in areas:
            topic = TOPIC_FALLBACK.get(topic)
        if topic is not None:
            scores[topic] += score
    ranked = scores.most_common(2)
    if not ranked or ranked[0][1] < MIN_SCORE or (len(ranked) > 1 and ranked[0][1] < MIN_RATIO * ranked[1][1]):
        return None
    return areas[ranked[0][0]]


class AreaMap:
    """The areas that the caller gives for entries: lines "<area>: <start of the title or text>"."""

    def __init__(self, lines=()):
        self.rules = []
        for number, line in enumerate(lines, 1):
            line = line.strip()
            if not line or line.startswith('#'):
                continue
            area, sep, start = line.partition(':')
            if not sep or not area.strip() or not start.strip():
                raise NotesError(f'line {number} of the map: expected "<area>: <start of the entry>": {line}')
            self.rules.append([area.strip(), ' '.join(start.split()), 0])

    def find(self, entry):
        """Returns the area of the longest rule that matches the entry, or None."""
        text = entry.title
        found = [rule for rule in self.rules if text.startswith(rule[1]) or entry.key.startswith(rule[1])]
        if not found:
            return None
        rule = max(found, key=lambda item: len(item[1]))
        rule[2] += 1
        return rule[0]

    def unused(self):
        return [f'{area}: {start}' for area, start, count in self.rules if not count]


def pair_changes(old, new, key, label):
    """Compares two lists: returns (added, changed pairs, removed), with items equal by key and paired by label."""
    old_count = Counter(key(item) for item in old)
    new_count = Counter(key(item) for item in new)

    def missing(items, count):
        """The items that are more often in items than count says, in their order."""
        left = Counter(count)
        result = []
        for item in items:
            if left[key(item)]:
                left[key(item)] -= 1
            else:
                result.append(item)
        return result

    removed = missing(old, new_count)
    added = missing(new, old_count)
    changed = []
    # first by the same title or module, then by the similarity of the text
    for same in (lambda a, b: label(a) is not None and label(a) == label(b),
                 lambda a, b: difflib.SequenceMatcher(None, key(a), key(b), autojunk=False).ratio() >= 0.6):
        for item in list(removed):
            match = max((other for other in added if same(item, other)), default=None,
                        key=lambda other: difflib.SequenceMatcher(None, key(item), key(other), autojunk=False).ratio())
            if match is not None:
                changed.append((item, match))
                removed.remove(item)
                added.remove(match)
    return added, changed, removed


def merge_entry(old, new, current):
    """Merges two changes of an entry whose nested bullets differ.  Returns its lines, or None for a conflict."""
    old_head, old_items = split_items(old.body)
    new_head, new_items = split_items(new.body)
    head, items = split_items(current.body)
    if not new_items or not items:
        return None
    if item_key(new_head) != item_key(old_head):
        if item_key(head) not in (item_key(old_head), item_key(new_head)):
            return None
        head = new_head
    added, changed, removed = pair_changes(old_items, new_items, item_key, lambda item: None)
    keys = [item_key(item) for item in items]
    for before, after in changed:
        if item_key(after) in keys:
            continue
        if item_key(before) not in keys:
            return None
        pos = keys.index(item_key(before))
        items[pos] = after
        keys[pos] = item_key(after)
    if removed:
        return None
    for item in added:
        if item_key(item) in keys:
            continue
        # after the item that it follows on the other side, if it is there
        pos = 0
        for other in new_items:
            if other is item:
                break
            if item_key(other) in keys:
                pos = keys.index(item_key(other)) + 1
        items.insert(pos, item)
        keys.insert(pos, item_key(item))
    # blank lines are only kept between items
    lines = head + [line for item in items for line in item]
    return lines


def short(entry):
    """The start of the text of an entry, in the form that a map takes."""
    text = entry.title
    if len(text) > 90:
        text = text[:90].rsplit(' ', 1)[0]
    return text


def append_entry(group, entry):
    """Adds an entry at the end of a group."""
    lines = list(entry.lines)
    while lines and not lines[-1].strip():
        lines.pop()
    # the last entry of the group keeps the blank lines before the next heading
    if group.entries:
        last = group.entries[-1]
        after = last.lines[len(last.anchors) + len(last.body):]
        last.lines = last.anchors + last.body + ([''] if entry.is_par else [])
    else:
        after = ['']
    group.entries.append(Entry(lines + (after or [''])))


class Import:
    """Brings the changes between two revisions to the notes of the current tree."""

    def __init__(self, old, new, tree, area_map, remove=False, texts=None):
        self.old = old
        self.new = new
        self.tree = tree
        self.map = area_map
        self.remove = remove
        self.texts = texts
        self.errors = []
        self.unclear = {}
        self.log = []

    def find(self, key):
        return next(((group, entry) for group, entry in self.tree.entries() if entry.key == key), None)

    def target(self, entry, suffix):
        """Returns the group for a new entry, or None after reporting an error."""
        groups = self.tree.areas(suffix)
        if not groups:
            self.errors.append(f'the current tree has no subsection or page for "{suffix}": {short(entry)}')
            return None
        name = self.map.find(entry)
        if name is not None:
            group = next((group for group in groups if group.name == name), None)
            if group is None:
                self.errors.append(f'the map gives the unknown area "{name}" for: {short(entry)}\n'
                                   + area_list(groups))
            return group
        group = classify(entry, suffix, groups)
        if group is None:
            self.errors.append(f'the area of this entry is not clear; give it with --area or --map:\n'
                               f'    <area>: {short(entry)}')
            self.unclear.update((group.name, group) for group in groups)
        return group

    def run(self):
        self.check_rest()
        for suffix in dict.fromkeys(group.suffix for group in self.old.groups + self.new.groups):
            old = [entry for group, entry in self.old.entries() if group.suffix == suffix]
            new = [entry for group, entry in self.new.entries() if group.suffix == suffix]
            modules = suffix in ('updated_modules', 'new_user_modules', 'new_builtin_modules')

            def label(entry, modules=modules):
                return entry.module if modules else entry.title if entry.is_par else None

            added, changed, removed = pair_changes(old, new, lambda entry: entry.key, label)
            raw = {entry.key: ' '.join(' '.join(entry.body).split()) for entry in old}
            for entry in new:
                if raw.get(entry.key, '') not in ('', ' '.join(' '.join(entry.body).split())):
                    self.log.append(f'note: only the texts of references changed, which is not imported: {short(entry)}')
            for before, after in changed:
                self.change(before, after)
            for entry in added:
                self.add(entry, suffix)
            for entry in removed:
                self.delete(entry)
        for line in self.map.unused():
            self.log.append(f'note: no entry needed this line of the map: {line}')

    def check_rest(self):
        """The text outside of the entries (release summaries, older releases) is not imported."""
        # with detail pages on one side only, the summary of the release differs in any case
        old, new, tree = self.old.rest(), self.new.rest(), self.tree.rest()
        for before, after, current, what in zip(old, new, tree, ('the text up to the first subsection',
                                                                 'the text after the last subsection')):
            if before != after and current != after:
                self.errors.append(f'the other side changes {what} of {self.tree.release} in {MAIN_PAGE}: apply this '
                                   'change by hand, then use --other-text-done')

    def add(self, entry, suffix):
        if self.find(entry.key):
            self.log.append(f'already there: {short(entry)}')
            return
        if entry.is_par:
            same = next((group for group, other in self.tree.entries()
                         if group.suffix == suffix and other.title == entry.title), None)
            if same:
                self.errors.append(f'{same.path}: another entry has the same title, so both sides added or changed '
                                   f'it: {short(entry)}')
                return
        group = self.target(entry, suffix)
        if group is not None:
            append_entry(group, Entry(self.with_texts(entry.lines, entry)))
            self.log.append(f'added to {group.name}: {short(entry)}')

    def change(self, before, after):
        if self.find(after.key):
            self.log.append(f'already changed: {short(after)}')
            return
        found = self.find(before.key)
        if found:
            group, entry = found
            lines = after.body
        else:
            group, entry, lines = self.merge(before, after)
            if entry is None:
                self.errors.append(f'both sides changed or removed this entry; change it by hand, then import again '
                                   f'with --done: {short(after)}')
                return
        after_lines = entry.lines[len(entry.anchors) + len(entry.body):]
        anchors = entry.anchors + [line for line in after.anchors
                                   if line.strip() not in [text.strip() for text in entry.anchors]]
        entry.lines = anchors + self.with_texts(lines, after) + after_lines
        self.log.append(f'changed in {group.name}: {short(after)}')

    def with_texts(self, lines, entry):
        """Adds the texts of references without one, and names the ones that need a text by hand."""
        if self.texts is None:
            return lines
        unknown = []
        lines = self.texts.add(lines, unknown)
        for target in unknown:
            self.log.append(f'note: give the reference to {target} a text in quotes in: {short(entry)}')
        return lines

    def merge(self, before, after):
        """Finds an entry that the current tree changed too, and merges changes of different nested bullets."""
        for group, entry in self.tree.entries():
            if (entry.is_par and entry.title == before.title) or (before.module and entry.module == before.module
                                                                  and split_items(entry.body)[1]):
                lines = merge_entry(before, after, entry)
                if lines is not None:
                    return group, entry, lines
        return None, None, None

    def delete(self, entry):
        found = self.find(entry.key)
        if not found:
            self.log.append(f'already removed or changed here: {short(entry)}')
        elif self.remove:
            found[0].entries.remove(found[1])
            self.log.append(f'removed from {found[0].name}: {short(entry)}')
        else:
            self.errors.append(f'the other side removes this entry; use --remove to remove it here too: {short(entry)}')


class RefTexts:
    """The texts for references without one: a reader must see words and not the id of the target.

    Doxygen shows the title of a page or section of the same manual, but the id of an anchor and of a target in another
    manual whose tag file is not there."""

    def __init__(self, root, notes=()):
        self.language = {}
        self.others = {}
        # an id that is also the id of an anchor has no title for doxygen
        self.anchors = set()
        self.used = {}
        for directory, patterns, titles in (
                ('doxygen/lang', ('*.dox.tmpl',), self.language), ('lib', ('*.qpp',), self.language),
                ('qlib', ('*.qm', '*.qc'), self.others), ('modules', ('*.dox.tmpl', '*.doxygen.tmpl', '*.qpp'), self.others),
                ('doxygen/lib', ('*.doxygen', '*.doxygen.tmpl', '*.dox', '*.dox.tmpl'), self.others)):
            for pattern in patterns:
                for path in sorted((root / directory).rglob(pattern)):
                    source = path.read_text(encoding='utf-8', errors='replace')
                    self.anchors.update(re.findall(r'[@\\]anchor\s+([\w.:-]+)', source))
                    for line in source.split('\n'):
                        match = TITLE.match(line)
                        if match:
                            titles.setdefault(match.group(1), self.title(path, match.group(2)))
        for source in notes:
            for match in REF.finditer(source):
                if match.group(3):
                    self.used.setdefault(match.group(2), match.group(3).strip()[1:-1])

    @staticmethod
    def title(path, title):
        """Returns the title of a section as text; the title of a version gets the name of the module."""
        title = markup_to_text(title).replace('"', '')
        match = re.fullmatch(r'(?:v|V|[Vv]ersion |Qore )?(\d+(?:\.\d+)+)(.*)', title)
        if match:
            name = path.stem if path.suffix in ('.qm', '.qc') else path.parts[path.parts.index('docs') - 1] \
                if 'docs' in path.parts else None
            if name:
                title = f'{name} {match.group(1)}{match.group(2)}'
        return title

    def text(self, target):
        """Returns the text for a reference without one, '' if it needs none, or None if there is no known one."""
        if target in self.language and target not in self.anchors:
            return ''
        if target in self.used:
            return self.used[target]
        if target in self.others:
            return self.others[target]
        if target in self.language:
            return self.language[target]
        if '::' in target or target.endswith(')'):
            name = re.sub(r'\([^()]*\)$', '()', target)
            return re.sub(r'^Qore::(?:(?:Thread|SQL|Reflection)::)?', '', name)
        return None

    def add(self, lines, unknown=None):
        """Returns the lines with texts for the references that need one, wrapped again where they are too long."""
        def replace(match):
            if match.group(3):
                return match.group(0)
            text = self.text(match.group(2))
            if text is None and unknown is not None:
                unknown.append(match.group(2))
            return f'{match.group(0)} "{text}"' if text else match.group(0)
        source = '\n'.join(lines)
        result = REF.sub(replace, source)
        return wrap_long(result.split('\n')) if result != source else lines


def wrap_long(lines):
    """Wraps the paragraphs and list items again that have a line of more than MAX_LINE characters."""
    result = []
    pos = 0
    region = False
    while pos < len(lines):
        line = lines[pos]
        command = re.match(r'\s*[@\\](?!(?:ref|c|a|p|e|em|b|n)\b)', line)
        if command or region or not line.strip():
            if re.search(r'[@\\](?:code|verbatim|htmlonly|dot|msc)\b', line):
                region = True
            if re.search(r'[@\\]end(?:code|verbatim|htmlonly|dot|msc)\b', line):
                region = False
            result.append(line)
            pos += 1
            continue
        end = pos + 1
        while end < len(lines) and lines[end].strip() and not re.match(r'\s*(?:-#|[-*])\s', lines[end]) \
                and not re.match(r'\s*[@\\](?!(?:ref|c|a|p|e|em|b|n)\b)', lines[end]):
            end += 1
        item = lines[pos:end]
        if max(len(text) for text in item) > MAX_LINE:
            wrapped = wrap_item(item)
            # an entry that is at its limit of lines keeps its long lines
            if len(wrapped) <= max(MAX_ENTRY_LINES, len(item)):
                item = wrapped
        result += item
        pos = end
    return result


def wrap_item(item):
    """Wraps one paragraph or list item; the quoted text of a reference and the argument of a command stay with it."""
    first = re.match(r'\s*(?:(?:-#|[-*])\s+)?', item[0]).group(0)
    rest = re.match(r'\s*', item[1]).group(0) if len(item) > 1 else ' ' * len(first)
    text = ' '.join(line.strip() for line in item)[len(first.strip()):].strip()
    text = REF.sub(lambda match: re.sub(r'\s', '\0', match.group(0)), text)
    # a command stays with its argument, as doxygen takes the next word on the line
    text = re.sub(r'([@\\](?:c|a|p|e|em|b)) ', '\\1\0', text)
    lines = [first]
    for word in text.split():
        word = word.replace('\0', ' ')
        used = lines[-1]
        if len(used) + len(word) + 1 > MAX_LINE and used.strip() not in ('', '-', '-#', '*'):
            lines.append(rest + word)
        else:
            lines[-1] = used + ('' if used.endswith(' ') or not used else ' ') + word
    return lines


def area_list(groups):
    return '\n'.join(f'      {group.name:40} {group.title}' for group in groups)


def compare_entries(old, new):
    """Returns the entries that are missing, new and repeated in the second of two notes."""
    old_count = Counter(entry.key for _, entry in old.entries())
    new_count = Counter(entry.key for _, entry in new.entries())
    missing = list((old_count - new_count).elements())
    added = list((new_count - old_count).elements())
    repeated = [key for key, count in new_count.items() if count > 1]
    return missing, added, repeated


def command_areas(args, release):
    tree = Notes(args.root, WORKTREE, release)
    for page in tree.details:
        print(page.path)
        print(area_list(page.groups))
    return 0


def command_compare(args, release):
    old = Notes(args.root, args.old, release)
    new = Notes(args.root, args.new, release)
    missing, added, repeated = compare_entries(old, new)
    for what, keys in (('missing', missing), ('new', added), ('repeated', repeated)):
        for key in keys:
            print(f'{what}: {key[:160]}')
    print(f'{len(old.entries())} entries in {args.old}, {len(new.entries())} in {args.new}: {len(missing)} missing, '
          f'{len(added)} new, {len(repeated)} repeated')
    return int(bool(missing or repeated or (added and not args.allow_new)))


def command_texts(args, release):
    tree = Notes(args.root, WORKTREE, release)
    texts = RefTexts(args.root, [page.source for page in tree.pages])
    unknown = []
    for page in tree.pages:
        for index, part in enumerate(page.parts):
            if isinstance(part, Group):
                part.before = texts.add(part.before, unknown)
                for entry in part.entries:
                    entry.lines = texts.add(entry.lines, unknown)
            elif index == 0 and page is not tree.main:
                page.parts[index] = texts.add(part, unknown)
        text = page.render()
        if text != page.source:
            (args.root / page.path).write_text(text, encoding='utf-8')
            print(f'changed {page.path}')
    for target in sorted(set(unknown)):
        print(f'error: no text is known for the reference to {target}; add one in quotes', file=sys.stderr)
    return int(bool(unknown))


def command_import(args, release):
    lines = list(args.area or [])
    if args.map:
        lines += Path(args.map).read_text(encoding='utf-8').split('\n')
    merge_base = git(args.root, 'merge-base', args.base, args.other).strip()
    old = Notes(args.root, merge_base, release)
    new = Notes(args.root, args.other, release)
    tree = Notes(args.root, WORKTREE, release)
    before = Counter(entry.key for _, entry in tree.entries())
    texts = RefTexts(args.root, [page.source for page in tree.pages])
    job = Import(old, new, tree, AreaMap(lines), args.remove, texts)
    job.run()
    errors = job.errors
    if args.other_text_done:
        errors = [error for error in errors if not error.startswith('the other side changes the text')]
    if args.done:
        done = tuple(' '.join(text.split()) for text in args.done)
        errors = [error for error in errors
                  if not (error.startswith('both sides') and error.split(': ', 1)[1].startswith(done))]
    for line in job.log:
        print(line)
    after = Counter(entry.key for _, entry in tree.entries())
    repeated = [key for key, count in after.items() if count > max(1, before[key])]
    errors += [f'the import would repeat an entry: {key[:120]}' for key in repeated]
    if errors:
        for error in errors:
            print(f'error: {error}', file=sys.stderr)
        if job.unclear:
            print('the areas are:\n' + area_list(job.unclear.values()), file=sys.stderr)
        print(f'{len(errors)} entries need a decision; no file was changed', file=sys.stderr)
        return 1
    count = 0
    for page in tree.pages:
        text = page.render()
        if text != page.source:
            count += 1
            if not args.dry_run:
                (args.root / page.path).write_text(text, encoding='utf-8')
    print(f'{len(job.log)} changes; {count} files {"would be " if args.dry_run else ""}changed')
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--root', type=Path, default=ROOT, help=argparse.SUPPRESS)
    parser.add_argument('--release', help='section id of the release (default: the newest one with detail pages)')
    commands = parser.add_subparsers(dest='command', required=True)
    commands.add_parser('areas', help='list the areas of the detail pages')
    commands.add_parser('texts', help='add the missing texts of references')
    compare = commands.add_parser('compare', help='compare the entries of two revisions')
    compare.add_argument('old')
    compare.add_argument('new')
    compare.add_argument('--allow-new', action='store_true', help='entries that only the second one has are no error')
    imports = commands.add_parser('import', help='import the entries of another branch')
    imports.add_argument('base', help='a revision of the current branch, such as HEAD')
    imports.add_argument('other', help='the branch or commit with the entries')
    imports.add_argument('--area', action='append', metavar='"AREA: START"',
                         help='the area of the entry whose title or text starts with START; can be repeated')
    imports.add_argument('--map', help='a file with such lines')
    imports.add_argument('--remove', action='store_true', help='remove the entries that the other side removes')
    imports.add_argument('--done', action='append', metavar='START',
                         help='an entry that both sides changed was changed by hand; can be repeated')
    imports.add_argument('--other-text-done', action='store_true',
                         help='changes of the other side outside of the entries were applied by hand')
    imports.add_argument('--dry-run', action='store_true', help='change no file')
    args = parser.parse_args()
    try:
        release = args.release or default_release(args.root)
        return globals()[f'command_{args.command}'](args, release)
    except (NotesError, OSError) as error:
        print(f'error: {error}', file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
