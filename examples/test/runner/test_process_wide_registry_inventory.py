#!/usr/bin/env python3
"""Every process-wide registry, and every found or marked getter that hands one out, has a class (qore#8245).

A process-wide registry (a setting, a table of factories, a logger, a callback, a cache) is shared by every caller of
the process, and so by every tenant of a host that runs tenants in sandboxed Programs.  Code that a sandbox governs
cannot change one: each place that changes one calls a process-wide registration check (the C++ functions
qore_check_process_wide_registration(), qore_check_process_wide_registration_of() and
qore_process_wide_registration_of_allowed(), the Qore methods SandboxManager::checkProcessWideRegistration(),
SandboxManager::checkProcessWideRegistrationOf(), SandboxManager::isProcessWideRegistrationAllowed(),
SandboxManager::isProcessWideRegistrationAllowedFor() and SandboxManager::markProcessWideRegistrationOf(); and the publication, which makes the same check of the caller and
the value before it marks the value: qore_freeze_published_objects() and qore_freeze_published_objects_intern() in C++,
SandboxManager::freezePublishedObjects() and SandboxManager::checkPublication() in Qore), another check that refuses sandboxed, restricted or untrusted
callers or callers restricted from process control (CPP_CHECKS and QORE_CHECKS below: in C++ for example
qore_caller_is_restricted(), qore_caller_is_sandboxed(), qore_caller_is_restricted_or_untrusted() and
qore_check_process_control(), in Qore SandboxManager::isSandboxed(), SandboxManager::isRestricted() and
SandboxManager::isGoverned(); and the checks of the functional domains in their first argument, ARG_CHECKS, when that
argument names process control or no domain constant at all), or calls a helper that does one of them.  What a registry
stores is also seen by every caller that reads it back: an object that a getter hands out live can be changed through
the reference, so each registry is classed by what it stores and how it hands it out, and the getters that hand a
registered value out are listed with the registry's class.

These tests scan the C++ sources of the library and of the modules (include, lib, modules/*/src: files ending in .cpp,
.h, .hpp, .c, .mm and .qpp) and the standard modules (qlib: .qm and .qc) for every function or method whose code calls
one of the checks, one of the helpers that process-wide-registries.txt next to this file lists (a bare call of a helper
method counts in its class and in the classes that inherit it; a helper of Qore code counts in Qore code, one of C++
code in C++ code, one of a qpp file in both), one of the gates of the Qore modules that call a process-wide
registration check, directly or through listed helpers (whose callers are scanned as a helper's: such a gate hides none
of its callers; a gate that calls only another check, and a C++ gate, are not followed and hide theirs), or
qore_registered_object_hand_out() (the marker that a getter calls when it hands a registered object out), and fail for
each one that the list does not have, for each call that is in no definition that the scan recognizes (the scanner
must then learn the construct; the initializer of a member of a class is the definition Class::member), for each entry
of the list that the scan no longer finds or that is not in its file, and for an unknown kind or class.  A line of the
list is:

    <kind> <class> <path> <name> [<registry>]

where <name> is a function, Class::method (one line for all of its overloads), Class::member for the initializer of a
member, or module::<key> for a closure that a module block assigns (module::init), and <kind> is:

    entry     a definition that changes a process-wide registry (or reads it for its caller, such as a lookup that
              refuses sandboxed callers)
    unchecked a definition that changes a process-wide registry and calls no check: listed by hand, as the scan does not
              find it (the tests check that its file defines it), with a comment at the end of its line that gives
              the reason or the issue ("# <reason>"); a definition that calls a check or a listed helper itself is an
              entry, and the tests fail for an unchecked line whose definition does, so that the change that adds the
              check changes the kind (one that the scan finds only through a followed gate may stay unchecked); an
              entry that the scan does not find may stay listed as an entry only if it is the initializer of a static
              member, Class::member, which runs once, in the module's initialization
    getter    a definition that hands a registered value out to its caller
    reader    a public method of a registry's class that reads what the registry stores but hands out nothing that it
              stores (plain data, a copy or a new object); its class is "-"
    helper    a definition that makes the check for the definitions that call it (its callers are scanned as well
              and listed themselves); its class is "-"
    gate      a definition that refuses sandboxed callers access to process-wide state that is not a registry (the
              terminal, for example), that decides only how it behaves for them, or that checks functional domains
              other than process control that it is given (a domain check whose domain is not a constant); its class
              is "-"
    share     a definition that marks an object of a shared-trusted-mutable registry as a shared object
              (SandboxManager::shareObject()) or publishes what such a registry stores
              (SandboxManager::freezePublishedObjects(), directly, through a helper of the list that calls it or
              through another share line); its class is "-",
              and it names its registry, which must be shared-trusted-mutable (shared_trusted_problems())

and <class>, for an entry, an unchecked entry or a getter, is what the registry stores and how it hands it out:

    data-only             plain data (numbers, strings, settings, hashes and lists of them): nothing that a caller
                          can change through a reference
    never-handed-out      objects or code that no getter hands out to a caller
    frozen-on-publish     objects that are frozen (made read-only for every caller) when they are registered, so
                          that a getter can hand them out live.  The tests enforce it (publication_problems()): each
                          entry and unchecked line is a store that publishes what it stores (it calls
                          SandboxManager::freezePublishedObjects(), the C++ qore_freeze_published_objects(), a helper
                          of the list that calls one of them, or another store of such a registry that publishes: a
                          method by its qualified name, also with namespace qualifiers, a function by its name; in
                          Qore code, a method of the store's own class that it calls by its bare name counts as part of
                          the store) or says at the end of its line that it "# stores no object", with the reason.  The
                          stores are matched by name: all overloads of a name count as one store
    copied-on-hand-out    objects that a getter copies before it hands them out
    shared-trusted-mutable
                          objects that trusted code marks as shared objects (SandboxManager::shareObject()) when it
                          creates them, so that only trusted code changes, deletes, copies or serializes them, and that
                          a getter hands out live; whatever trusted code stores in them is published or marked when it
                          is stored.  The tests enforce it (shared_trusted_problems()): the registry has a share line
                          whose definition calls SandboxManager::shareObject() (where its objects are created), and
                          each of its entry and unchecked lines is a store whose definition calls
                          SandboxManager::shareObject(), SandboxManager::freezePublishedObjects(), a share line's
                          definition or another such store of the registry, or says at the end of its line that it
                          "# stores no object" (a removal or a lock), with the reason
    handed-out-live:<g>   objects that a getter hands out live today; <g> is the group of registries that one step of
                          qore#8245's migration moves to one of the classes above:
                              a  DataProvider factories and types: DataProvider::registerFactory() and registerType(),
                                 the type cache (DataProviderTypeCache, DataProviderTypeEntry) and the type caches of
                                 the providers
                              b  the async I/O loggers: set_async_io_logger(), AsyncIoController::setLogger() and the
                                 loggers of AsyncSocketIoController
                              c  set_app_registry() and set_module_option()
                              d  app and action infos (DataProviderActionCatalog, the provider index's caches),
                                 connection schemes (ConnectionSchemeCache), the codecs of RestSchemaActions and the
                                 file location handlers (FileLocationHandler)
                              e  the LLM, RAG, media and speech provider factories
                              f  every other registry that hands out live objects (Edifact and HL7 v2 schemas, the
                                 global AsyncSocketIoController, lazy shared values, ...)

A class may end with "+code" when the registry stores code (a call reference or closure, or an object that holds one):
the bound object and captures of the code are live state that the callback rule of qore#8245 covers.

A line's <registry> is the class of a method or the file of a function unless the line names it; the lines of one
registry agree (registry_problems()): its entry, unchecked and getter lines have one class, it has an entry or an
unchecked line, and a registry that hands out what it stores (not data-only or never-handed-out) has a getter.  A line
names its registry when a registry's definitions are in more than one class or file, or when one class or file has more
than one registry.

A getter that calls none of the checks and does not mark what it hands out cannot be found by the scan: the getters of
the registries that are not data-only are listed with the kind "getter" all the same, and the tests check only that
they are in their files (and that they are not data-only: a data-only getter hands out nothing that a caller can
change, and is listed only when the scan finds it).  A public method of the Qore class of a registry that hands out
what it stores, that reads a static member that an entry of the class changes and that returns a value that can hold
an object or code is found by the tests all the same (registry_readers()), and must be listed as a getter or as a
reader; a getter of another kind (a C++ getter, or one in another class) must be added to the list by hand.

So that a getter listed by hand cannot be dropped from the list unnoticed, its definition carries the marker comment
"# process-wide registry getter (qore#8245)" ("//" in place of "#" in C++ and qpp files) on the line directly above its
header or, for a documented definition, directly above its doc comment, which another comment between them would
detach from the definition (qpp and astparser read a doc comment only directly above a definition); the tests fail for
a marked definition that the list does not have as a getter, for a getter of the list whose definitions lack the
marker, and for a marker that is neither directly above a definition nor above its doc comment
(getter_marker_problems()).  A new getter gets both.

The scan has limits that a reviewer of a change to a registry keeps in mind: it recognizes only the checks named in
CPP_CHECKS and QORE_CHECKS (not the checks of a functional domain other than process control, the checks of one object,
or the functions that return information about the caller; a domain check whose first argument names another domain does
not count even if it also has a variable, as in DOM_NETWORK | dom, which may name process control); it follows the
callers of helpers and of the gates of the Qore modules that call a registration check, directly or through listed
helpers, but not those of other gates; it matches calls by name; native code is trusted (a definition that only the C++
API reaches, such as QoreModuleManager::addStandardModulePaths(), makes no check and is not listed); it does not read
the sources of the parser and scanner (lib/parser.ypp, lib/scanner.lpp: the module path directives there ask
QoreModuleManager::mayChangeModulePath()), the files of the main directory or headers without a suffix; and it reads
code with a light parser: a call in a brace initializer of a C++ constructor's initializer list, in a C++20 requires
clause or in an Objective-C method is reported as unattributable or given to the definition around it, and
registry_readers() sees only the static members whose type has no parentheses.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[3]
LIST = Path(__file__).resolve().parent / "process-wide-registries.txt"

KINDS = {"entry", "getter", "unchecked", "reader", "helper", "gate", "share"}

#! the kinds of the definitions of a registry, whose lines have a class
REGISTRY_KINDS = {"entry", "getter", "unchecked"}
CLASSES = {"data-only", "never-handed-out", "frozen-on-publish", "copied-on-hand-out", "shared-trusted-mutable"} | {
    "handed-out-live:%s" % g for g in "abcdef"}

#! the process-wide registration checks in C++ sources
#! (the publication, qore_freeze_published_objects() and its internal form, checks the caller and the value as
#! qore_check_process_wide_registration_of() does before it marks anything: a registry that publishes what it stores
#! calls it in place of the registration check)
CPP_REGISTRATION_CHECKS = ("qore_check_process_wide_registration", "qore_check_process_wide_registration_of",
                           "qore_process_wide_registration_of_allowed", "qore_freeze_published_objects",
                           "qore_freeze_published_objects_intern")

#! the checks and the hand-out marker in C++ sources: the registration checks, the checks that refuse sandboxed,
#! restricted or untrusted callers or callers restricted from process control, and the marker
#!
#! Not scanned: the checks of a single functional domain other than process control (see ARG_CHECKS), which guard what
#! code may do with its own resources, not a shared registry; the ownership and sharing checks of objects
#! (qore_caller_owns_object(), qore_caller_may_share_objects(),
#! ...), which guard one object; and the functions that return information about the caller (its sandbox, tenant,
#! isolation domain or Program) instead of deciding for it
CPP_CHECKS = CPP_REGISTRATION_CHECKS + (
    "qore_caller_is_restricted", "qore_caller_is_sandboxed", "qore_caller_is_untrusted",
    "qore_caller_is_restricted_or_untrusted", "qore_caller_has_restricted_code",
    "qore_caller_is_untrusted_module_loader", "qore_method_caller_is_untrusted",
    "qore_calling_code_is_sandboxed", "qore_calling_code_is_restricted", "qore_calling_code_is_untrusted",
    "qore_calling_class_is_restricted", "qore_builtin_caller_is_sandboxed", "qore_receiver_caller_is_restricted",
    "qore_receiver_caller_is_sandboxed", "qore_granted_caller_is_sandboxed", "qore_check_process_control",
    "qore_caller_restricts_process_control", "qore_registered_object_hand_out", "qore_caller_restricts_domain",
    "qore_caller_lent_to_restricts_domain")

#! the process-wide registration checks in Qore sources (SandboxManager's static methods)
#! (the publication, freezePublishedObjects() and its check without marks, checkPublication(), checks the caller and
#! the value as checkProcessWideRegistrationOf() does: a registry that publishes what it stores calls one of them in
#! place of the registration check; calls are matched by name, so DataProvider's wrappers of the same names count too)
QORE_REGISTRATION_CHECKS = ("checkProcessWideRegistration", "checkProcessWideRegistrationOf",
                            "isProcessWideRegistrationAllowed", "isProcessWideRegistrationAllowedFor",
                            "freezePublishedObjects", "checkPublication",
                            "markProcessWideRegistrationOf")

#! the checks in Qore sources (SandboxManager's static methods): the registration checks and the checks that refuse
#! sandboxed, restricted or untrusted callers or callers restricted from process control
#!
#! Not scanned, as in C++: the checks of a single functional domain other than process control (see ARG_CHECKS);
#! the checks of where one value comes from (isFromSandboxedProgram(), isFromRestrictedProgram(),
#! isCodeFromRestrictedProgram()), which guard what code does with that value; and the methods that return
#! information about the caller
QORE_CHECKS = QORE_REGISTRATION_CHECKS + (
    "isSandboxed", "isRestricted", "isGoverned", "isUncontrolledApiAllowed", "isCallerRestricted", "isLentToRestricted",
    "check_caller_domain_access", "check_creator_domain_access", "checkCallerClientDomains", "checkPublication")

#! the domain constants that include process control, in Qore and in C++
PROCESS_DOMAINS = {"DOM_PROCESS_CONTROL", "QDOM_PROCESS", "QDOM_ALL"}

#! the checks of the functional domains given in their first argument, which count only for process control: when
#! the argument names a domain constant that includes it, or names no domain constant at all (a variable or an
#! expression, which may be process control); one whose argument names only other domains does not count (the other
#! functional domains guard what code may do with its own resources)
ARG_CHECKS = {"isCallerRestricted", "isLentToRestricted", "check_caller_domain_access", "check_creator_domain_access",
              "checkCallerClientDomains", "qore_caller_restricts_domain", "qore_caller_lent_to_restricts_domain"}

QORE_SUFFIXES = {".qm", ".qc"}

#! the files that implement the checks
EXCLUDED = {"lib/QC_SandboxManager.qpp", "lib/QoreSandboxManager.cpp"}

SUFFIXES = {".cpp", ".h", ".hpp", ".c", ".mm", ".qpp", ".qm", ".qc"}

KEYWORDS = {"if", "for", "foreach", "while", "switch", "catch", "do", "else", "try", "sub", "return", "sizeof",
            "on_exit", "on_error", "on_success", "case", "new", "cast", "throw", "lambda", "elif", "in"}

#! a class header: its name (after an export macro) and the rest (its base classes)
CLASS_HEADER = re.compile(r"(?:^|[\s;])(?:qclass|class|struct)\s+(?:(?:DLLLOCAL|DLLEXPORT)\s+)?([A-Za-z_]\w*)(.*)",
                          re.S)
#! a Qore module block
MODULE_HEADER = re.compile(r"(?:^|\n)\s*module\s+\w+\s*$")
#! a closure that a module block assigns to a key (init = sub () {...})
MODULE_CLOSURE = re.compile(r"^\s*(\w+)\s*=\s*sub\s*\(.*\)\s*$", re.S)
#! C++ qualifiers after the parameters of a function
#! balanced parentheses, nested up to three levels deep
PARENS = r"\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\)"
CPP_TRAILER = re.compile(r"(?:\b(?:const|override|final|volatile)|\bnoexcept\s*(?:%s)?|&&?"
                         r"|->\s*(?:decltype\s*%s|[\w:<>,\s*&]+))\s*$" % (PARENS, PARENS))
NAME = re.compile(r"([A-Za-z_~]\w*(?:::[A-Za-z_~]\w*)*)\s*$")


def sources():
    """Returns the files that the scan reads, as (relative path, path)."""
    tops = [ROOT / "include", ROOT / "lib", ROOT / "qlib"] + sorted((ROOT / "modules").glob("*/src"))
    for top in tops:
        for path in sorted(top.rglob("*")):
            rel = path.relative_to(ROOT).as_posix()
            if path.is_file() and path.suffix in SUFFIXES and rel not in EXCLUDED and "/test/" not in rel:
                yield rel, path


#! the start of a Qore regular expression literal after =~ or !~, up to its opening delimiter
REGEX = re.compile(r"\s*(x|s|tr|m)?([/{])")
#! the start of a Qore regular expression literal after "case" (/.../ and m{...} only, as in the scanner)
CASE_REGEX = re.compile(r"\s*(?:(m)(\{)|()(/))")
#! the code before a regular expression literal: =~, !~ or "case" (read in the stripped text, so that one in a comment
#! or a string does not count; a member called "case" is not the keyword)
REGEX_BEFORE = re.compile(r"(?:[=!]~|(?<![\w$.])case)$")


def regex_end(text, j, delimiter, parts):
    """Returns the offset after a regular expression literal whose first part begins at offset j, after its opening
    delimiter ("/" or "{"); raises ValueError for one that the text does not end, which the scanner refuses."""
    n = len(text)
    for part in range(parts):
        if delimiter == "{" and part:
            # the "{" of the second part, after any whitespace
            while j < n and text[j].isspace():
                j += 1
            if j >= n or text[j] != "{":
                raise ValueError("a brace-delimited regular expression without its second part at offset %d" % j)
            j += 1
        depth = 0
        while True:
            if j >= n:
                raise ValueError("an unterminated regular expression at offset %d" % j)
            c = text[j]
            if c == "\\":
                j += 2
                continue
            j += 1
            if delimiter == "/":
                if c == "/":
                    break
            elif c == "{":
                depth += 1
            elif c == "}":
                if not depth:
                    break
                depth -= 1
    return j


# Runs that cannot start a comment or a string or end a regex introducer. Stop at
# the last character of "case" and "=~" / "!~" so the next iteration checks for a literal.
QORE_RUN = re.compile(r"""[^#/'"~e]+""")


def strip(text, qore, comments=None):
    """Returns text with comments and the contents of string literals replaced by spaces (newlines are kept); the
    offsets of each comment (start, end) are appended to the comments list, if one is given."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        # $# is Qore's implicit index, not a comment
        if (qore and c == "#" and not (i and text[i - 1] == "$")) or (not qore and text.startswith("//", i)):
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            if comments is not None:
                comments.append((i, j))
            i = j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            if comments is not None:
                comments.append((i, j))
            i = j
        elif qore and i and text[i - 1] in "~e\n" and (before := REGEX_BEFORE.search("".join(out[-6:])[-6:])) \
                and (REGEX.match(text, i) if before.group(0)[-1] == "~" else CASE_REGEX.match(text, i)):
            # a regular expression literal after =~ or !~: /.../, m/.../, x/.../, s/.../.../, tr/.../.../, and the
            # brace forms of the scanner (m{...}, x{...}, s{...}{...}, tr{...}{...}: braces nest, and whitespace can
            # separate the two parts); after "case": /.../ and m{...}; the whole literal is blanked, its delimiters
            # too, so that no brace in it counts as a block
            if before.group(0)[-1] == "~":
                m = REGEX.match(text, i)
                prefix, delimiter = m.group(1), m.group(2)
            else:
                m = CASE_REGEX.match(text, i)
                prefix, delimiter = m.group(1), m.group(2) or m.group(4)
            j = regex_end(text, m.end(), delimiter, 2 if prefix in ("s", "tr") else 1)
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            i = j
        elif c in "\"'":
            # a Qore string in single quotes interprets no escape sequence; a Qore character literal (c'x') does
            escapes = not qore or c == '"' or (i and text[i - 1] == "c"
                                               and not (i > 1 and re.match(r"\w", text[i - 2])))
            j = i + 1
            while j < n and text[j] != c and not (text[j] == "\n" and not qore):
                j += 2 if escapes and text[j] == "\\" else 1
            j = min(j, n)
            out.append(c + re.sub(r"[^\n]", " ", text[i + 1:j]) + (c if j < n and text[j] == c else ""))
            i = j + 1 if j < n and text[j] == c else j
        elif qore and (run := QORE_RUN.match(text, i)):
            out.append(run.group())
            i = run.end()
        else:
            out.append(c)
            i += 1
    return "".join(out)


def definition_name(header):
    """Returns the name of the function or method whose header (the code before its "{") is given, or None."""
    h = header.strip()
    # a statement (foreach ... in (...), } else if (...), on_exit if (...)), not a definition
    first = re.match(r"[A-Za-z_]\w*", h)
    if first and first.group(0) in KEYWORDS:
        return None
    h = re.sub(r"\[[^\[\]]*\]\s*$", "", h).strip()
    while True:
        m = CPP_TRAILER.search(h)
        # a qualifier after the parameters (noexcept(...) ends with a ")" itself)
        if not m or not m.start() or (h.endswith(")") and not h[m.start():].startswith(("noexcept", "->"))):
            break
        h = h[:m.start()].strip()
    # a constructor's base class or member initializers: the header ends at the ")" before the ":"
    depth = 0
    for k, c in enumerate(h):
        if c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
            if not depth and re.match(r"\s*:(?!:)", h[k + 1:]):
                h = h[:k + 1]
                break
    if not h.endswith(")"):
        return None
    depth = 0
    for k in range(len(h) - 1, -1, -1):
        if h[k] == ")":
            depth += 1
        elif h[k] == "(":
            depth -= 1
            if not depth:
                m = NAME.search(h[:k])
                if not m or m.group(1).split("::")[-1] in KEYWORDS:
                    return None
                # an assignment or an initializer, not a definition
                if "=" in h[:m.start()].split("\n")[-1]:
                    return None
                return m.group(1)
    return None


def is_member_brace(header):
    """Returns True if the "{" after the header starts the brace initializer of a member or base class of a C++
    constructor (X() : a(1), b{...} {}), and not the constructor's body."""
    h = header.rstrip()
    if not h or not (h[-1].isalnum() or h[-1] in "_>"):
        return False
    depth = 0
    for k, c in enumerate(h):
        if c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
            if not depth and re.match(r"\s*(?:noexcept\s*)?:(?!:)", h[k + 1:]):
                return definition_name(h) is not None
    return False


QUALIFIER = re.compile(r"((?:\w+::)+)$")


def arguments(code, start):
    """Returns the text between the parenthesis at start and the parenthesis that closes it."""
    depth = 0
    for i in range(start, len(code)):
        if code[i] == "(":
            depth += 1
        elif code[i] == ")":
            depth -= 1
            if not depth:
                return code[start + 1:i]
    return code[start + 1:]


def depths(text):
    """Returns the nesting depth of parentheses, brackets and braces before each character of text."""
    rv, depth = [], 0
    for c in text:
        if c in ")]}":
            depth -= 1
        rv.append(depth)
        if c in "([{":
            depth += 1
    return rv


def calls(code, callees):
    """Returns the call sites in code of the callees: {offset: (callee, qualifying class, classes)}.

    callees maps a function or method name to the classes whose method it is (None for a bare function or a check):
    a method is called as Class::name(...) anywhere, or as name(...) in the class (classes is then given, for the
    caller to check).
    """
    rv = {}
    names = sorted(callees, key=len, reverse=True)
    # a call of a method of another object (obj.name(), ptr->name()) does not count; self.name(), $.name() and
    # this->name() are bare calls
    for m in re.finditer(r"(?:(?<=\bself\.)|(?<=\$\.)|(?<=\bthis->)|(?<![\w.>$]))(%s)\s*\("
                         % "|".join(re.escape(name) for name in names), code):
        name = m.group(1)
        classes = callees[name]
        # a check that counts only with a given argument: one whose argument names other domains does not count, one
        # whose domain is not a constant (a variable) does
        if classes is None and name in ARG_CHECKS:
            args = arguments(code, m.end() - 1)
            first = args[:next((k for k, d in enumerate(depths(args)) if not d and args[k] == ","), len(args))]
            consts = set(re.findall(r"\bQ?DOM_\w+", first))
            if consts and not consts & PROCESS_DOMAINS:
                continue
        qm = QUALIFIER.search(code, max(0, m.start() - 200), m.start())
        qual = qm.group(1).rstrip(":").split("::")[-1] if qm else None
        if classes is None:
            rv[m.start()] = (name, qual, None)
        elif qual:
            # the helper's class, or a class that inherits it
            if inherits(qual, classes):
                rv[m.start()] = (name, qual, None)
        else:
            rv[m.start()] = (name, None, classes)
    return rv


#! {class: {base class}} of every class that the scan has read (by the last component of their names)
BASES = {}


def base_names(rest):
    """Returns the base classes in the rest of a class header ("inherits A, B" or ": public A, private B", also after
    the "final" of a C++ class).

    A name is a word or words joined by "::": the single colon of a Qore access modifier (private:internal,
    private:hierarchy) separates two words, which are dropped with the other access modifiers, so that the modifier is
    not taken for the base class."""
    m = re.match(r"\s*(?:final\b\s*)?(?:inherits\b|:(?!:))(.*)$", rest, re.S)
    if not m:
        return set()
    names = set()
    for part in m.group(1).split(","):
        words = [w for w in re.findall(r"[A-Za-z_]\w*(?:::\w+)*", part)
                 if w not in ("public", "private", "protected", "virtual", "internal", "hierarchy")]
        if words:
            names.add(words[0].split("::")[-1])
    return names


def definitions_in(code, bases):
    """Returns [(start, end, name)] for the functions and methods defined in code (without comments and strings), and
    adds the base classes of the classes that it defines to bases ({class: {base}}).

    name is Class::method for a method (of the innermost class around it), module::<key> for a closure that a Qore
    module block assigns to a key (its init closure), and the name in the source otherwise.  A brace in parentheses (a
    default argument, a closure passed as an argument) is not a block: what is in it belongs to the block around it.
    """
    defs = []
    stack = []
    start = 0
    depth = 0
    for token in re.finditer(r"[{}();\[\]]", code):
        i, c = token.start(), token.group()
        if c == "{" and depth <= 0:
            header = code[start:i]
            # the header goes on after the brace initializer of a member
            if (stack and stack[-1][0] == "init") or is_member_brace(header):
                stack.append(("init", None, i))
                continue
            cm = CLASS_HEADER.search(header)
            name = None if cm and not header.strip().endswith(")") else definition_name(header)
            if cm and not name:
                stack.append(("class", cm.group(1), i))
                bases.setdefault(cm.group(1), set()).update(base_names(cm.group(2)))
            elif MODULE_HEADER.search(header):
                stack.append(("module", None, i))
            elif stack and stack[-1][0] == "module" and MODULE_CLOSURE.match(header):
                stack.append(("func", "module::" + MODULE_CLOSURE.match(header).group(1), i))
            elif name:
                cls = next((n for k, n, _ in reversed(stack) if k == "class"), None)
                stack.append(("func", name if "::" in name or not cls else "%s::%s" % (cls, name), i))
            else:
                stack.append(("block", None, i))
            start = i + 1
            depth = 0
        elif c == "}" and depth <= 0:
            if stack:
                kind, name, begin = stack.pop()
                if kind == "init":
                    continue
                if kind == "func":
                    defs.append((begin, i, name))
            start = i + 1
            depth = 0
        elif c in "([":
            depth += 1
        elif c in ")]":
            depth -= 1
        elif c == ";" and depth <= 0:
            # the initializer of a member of a class (a static member that a call initializes)
            if stack and any(k == "class" for k, _, _ in stack):
                inner = [k for k, _, _ in stack]
                inner = inner[len(inner) - 1 - inner[::-1].index("class"):]
                m = MEMBER_INIT.match(code[start:i]) if "func" not in inner and "module" not in inner else None
                if m:
                    cls = next(n for k, n, _ in reversed(stack) if k == "class")
                    defs.append((start + m.end(), i, "%s::%s" % (cls, m.group(1))))
            start = i + 1
    return defs


#! a member of a class with an initializer: "[modifiers] <type> <name> = <expression>"
MEMBER_INIT = re.compile(r"\s*(?:(?:public|private(?::\w+)?|static|const|final|transient)\s+)*\*?[\w:]+(?:<[^;=]*>)?\s+"
                         r"(\w+)\s*=")


#! a Qore class header with base classes (in the source, before comments are removed)
QORE_INHERITS = re.compile(r"\bclass\s+(\w+)\s+inherits\s+([^{;]*)\{")


def read_bases(files):
    """Adds the base classes of the classes in the files to BASES, before any file is scanned: a bare or qualified
    call of a helper method in a class that inherits the helper's class is found only if the classes between them are
    known, and they can be in any file (a header with no call sites)."""
    for _, path in files:
        if path.suffix not in QORE_SUFFIXES:
            if CPP_CLASS.search(path.read_text(encoding="utf-8", errors="replace")):
                read_code(path)
        else:
            text = path.read_text(encoding="utf-8", errors="replace")
            if "inherits" in text:
                for m in QORE_INHERITS.finditer(text):
                    BASES.setdefault(m.group(1), set()).update(base_names("inherits " + m.group(2)))


def inherits(cls, classes):
    """True if the class or one of its base classes (in the classes that the scan has read) is one of the classes."""
    seen = set()
    todo = [cls]
    while todo:
        c = todo.pop()
        if c in classes:
            return True
        if c not in seen:
            seen.add(c)
            todo.extend(BASES.get(c, ()))
    return False


_code = {}

#! a C++ class or struct definition (with or without base classes)
CPP_CLASS = re.compile(r"\b(?:class|struct)\b")


def read_code(path, with_defs=True):
    """Returns the code of the file without comments and the contents of string literals, and its definitions (None
    if not with_defs); the base classes of the classes that the file defines are added to BASES with its definitions.

    The code of a file is read once for each state of the file (its modification time and size), so that a file that a
    test writes again is read again; its base classes are added again each time, as a test restores BASES when it
    ends.
    """
    st = path.stat()
    key = (path, st.st_mtime_ns, st.st_size)
    if key not in _code:
        code = strip(path.read_text(encoding="utf-8", errors="replace"), path.suffix in QORE_SUFFIXES)
        _code[key] = (code, None, None)
    code, defs, bases = _code[key]
    if not with_defs:
        return code, None
    if defs is None:
        bases = {}
        defs = definitions_in(code, bases)
        _code[key] = (code, defs, bases)
    for cls, names in bases.items():
        BASES.setdefault(cls, set()).update(names)
    return code, defs


#! a name for the call sites that are in no definition that the scan recognizes
UNATTRIBUTED = "<no definition>"


def scan_file(rel, path, callees):
    """Returns {(path, definition): line} for the definitions in the file that call the callees.

    A call site that is in no definition that the scan recognizes is returned with the definition UNATTRIBUTED, so
    that it is reported, not missed.
    """
    code = read_code(path, False)[0]
    sites = calls(code, callees)
    if not sites:
        return {}
    defs = read_code(path)[1]
    found = {}
    for pos in sorted(sites):
        line_start = code.rfind("\n", 0, pos) + 1
        # the definition of a callee itself
        if re.match(r"\s*(?:(?:DLLEXPORT|DLLLOCAL)\s+)?(?:static\s+)?(?:int|bool|void)\s+$", code[line_start:pos]):
            continue
        # the definition of a callee itself: its header, up to the "{" of a definition of that name
        name = sites[pos][0]
        if any(d[0] > pos and d[2].split("::")[-1] == name and not re.search(r"[;{}]", code[pos:d[0]])
               for d in defs):
            continue
        # the innermost definition around the call
        around = [d for d in defs if d[0] < pos < d[1]]
        if not around:
            found.setdefault((rel, UNATTRIBUTED), code.count("\n", 0, pos) + 1)
            continue
        name = max(around, key=lambda d: d[0])[2]
        classes = sites[pos][2]
        # a bare call of a helper method: in its class or in a class that inherits it
        if classes is not None and ("::" not in name or not inherits(name.split("::")[-2], classes)):
            continue
        found.setdefault((rel, name), code.count("\n", 0, pos) + 1)
    return found


def read_list():
    """Returns {(path, name): (kind, class, line number, registry)}.

    The registry is the one that the line names, else the class of a method or the file of a function.
    """
    rv = {}
    for n, line in enumerate(LIST.read_text(encoding="utf-8").split("\n"), 1):
        fields = line.split("#", 1)[0].split()
        # a line without four or five fields is reported by test_kinds_and_classes
        if len(fields) in (4, 5):
            kind, cls, path, name = fields[:4]
            registry = fields[4] if len(fields) == 5 else (name.rpartition("::")[0] or path)
            rv[(path, name)] = (kind, cls, n, registry)
    return rv


_scans = {}

#! the gates of qore_gates_that_check() for the gates and helpers of a list
_gates = {}


def scan(listed=None):
    """Returns {(path, definition): line} for every definition that calls a check, a listed helper, a gate of a Qore
    module that calls a registration check, or the marker."""
    if listed is None:
        listed = read_list()
    gate_key = frozenset((k, v[0]) for k, v in listed.items() if v[0] in ("gate", "helper"))
    if gate_key not in _gates:
        _gates[gate_key] = qore_gates_that_check(listed)
    key = frozenset({k for k, v in listed.items() if v[0] == "helper"} | _gates[gate_key])
    if key not in _scans:
        _scans[key] = scan_helpers(key)
    return _scans[key]


def add_callee(callees, key):
    """Adds the helper key, (path, name), to the callees of the code that can call it: {True: {name: classes}} for
    Qore code, {False: ...} for C++ code (a helper defined in a qpp file is called by both); returns the name if the
    callees changed, else None."""
    cls, _, method = key[1].rpartition("::")
    cls = cls.split("::")[-1] if cls else None
    suffix = Path(key[0]).suffix
    changed = None
    for qore in (True, False):
        if suffix != ".qpp" and (suffix in QORE_SUFFIXES) != qore:
            continue
        known = callees[qore].get(method, set())
        if known is None:
            continue
        if cls is None:
            callees[qore][method] = None
            changed = method
        elif cls not in known:
            callees[qore][method] = known | {cls}
            changed = method
    return changed


def file_callees(callees, qore):
    """Returns the callees of a file: the helpers of its language and its checks."""
    return dict(callees[qore], **{name: None for name in (QORE_CHECKS if qore else CPP_CHECKS)})


def scan_helpers(helper_keys):
    """Returns {(path, definition): line} for every definition that calls a check, one of the helpers or the marker.

    The helpers are found until no more are: a pass after the first scans only the files whose text has the name of a
    helper that the pass before found (or found in another class), as the calls in the other files are the same.
    """
    files = list(sources())
    read_bases(files)
    texts = {}
    # the helpers that Qore code calls (defined in Qore or as qpp functions and methods) and those that C++ code calls
    # (defined in C++ or qpp)
    callees = {True: {}, False: {}}
    # {path: {(path, definition): line}}
    per_file = {}
    # the names of the helpers found or changed in the last pass; None in the first pass, which scans every file
    names = None
    while True:
        for rel, path in files:
            if rel not in texts:
                texts[rel] = path.read_text(encoding="utf-8", errors="replace")
            if names is not None and not any(name in texts[rel] for name in names):
                continue
            callees_here = file_callees(callees, path.suffix in QORE_SUFFIXES)
            if not any(name in texts[rel] for name in callees_here):
                continue
            per_file[rel] = scan_file(rel, path, callees_here)
        found = {}
        for rv in per_file.values():
            found.update(rv)
        names = {name for name in (add_callee(callees, key) for key in found if key in helper_keys) if name}
        if not names:
            return found


def unchecked_without_reason(lines):
    """Returns ["line <n>: <line>"] for the unchecked lines of the list that give no reason in a comment at their
    end."""
    return ["line %d: %s" % (n, line) for n, line in enumerate(lines, 1)
            if line.split() and line.split()[0] == "unchecked"
            and not line.partition("#")[2].strip("# \t")]


def directly_checked(listed, keys, paths=None):
    """Returns the keys, {(path, name)}, whose definitions call a check or a helper of the list themselves (not
    through a gate)."""
    read_bases([(p, paths[p]) for p in sorted(paths)] if paths else list(sources()))
    callees = {True: {}, False: {}}
    for key in (k for k, v in listed.items() if v[0] == "helper"):
        add_callee(callees, key)
    rv = set()
    for path in sorted({k[0] for k in keys}):
        found = scan_file(path, paths[path] if paths else ROOT / path,
                          file_callees(callees, Path(path).suffix in QORE_SUFFIXES))
        rv |= {k for k in found if k in keys}
    return rv


#! the return types of a method that cannot hold an object or code
PLAIN_TYPE = re.compile(r"^\*?(?:int|softint|string|softstring|bool|softbool|float|number|date|binary|nothing|"
                        r"(?:hash|list|softlist)<(?:string|int|bool|float|date|"
                        r"string,(?:int|string|bool|float|date|list<string>|hash<string,bool>))>)$")

#! the modifiers of a Qore method before its return type
MODIFIERS = {"public", "static", "synchronized", "final", "abstract", "deprecated"}


def qore_gates_that_check(listed, paths=None):
    """Returns {(path, name)}: the gates of the Qore modules that call a process-wide registration check, directly or
    through helpers of the list in the Qore modules that do (a helper that calls such a helper does too).

    Such a gate could make the check for the definitions that call it (as a helper does), so the scan finds its
    callers as well: such a gate hides none of its callers.  A gate that calls only another check, and a C++ gate, are
    not followed, nor is a gate through another gate (the gates that make the checks of one object, which call a
    registry's gate, are not process-wide): a gate that a registry's code calls instead of a check must be a helper.
    """
    candidates = {k for k, v in listed.items() if v[0] in ("gate", "helper") and Path(k[0]).suffix in QORE_SUFFIXES}
    callees = {name: None for name in QORE_REGISTRATION_CHECKS}
    found = set()
    # until no gate or helper is found that calls a helper found before
    while True:
        new = set()
        for path in sorted({k[0] for k in candidates}):
            new.update(k for k in scan_file(path, paths[path] if paths else ROOT / path, callees) if k in candidates)
        added = new - found
        if not added:
            break
        found |= added
        for key in added:
            if listed[key][0] != "helper":
                continue
            cls, _, method = key[1].rpartition("::")
            cls = cls.split("::")[-1] if cls else None
            if cls is None:
                callees[method] = None
            elif method not in callees or callees[method] is not None:
                callees[method] = (callees.get(method) or set()) | {cls}
    return {k for k in found if listed[k][0] == "gate"}


def registry_readers(listed, paths=None):
    """Returns {(path, Class::method)}: the public methods of the Qore classes of registries that hand out what they
    store that read a static member that an entry of the class changes and that return a value that can hold an object
    or code.

    Such a method can hand out what the registry stores, whether or not it calls a check: it must be listed, as a
    getter or as a reader.
    """
    classes = {}
    for (path, name), (kind, cls, n, registry) in listed.items():
        owner = name.rpartition("::")[0]
        if kind in REGISTRY_KINDS and owner and Path(path).suffix in QORE_SUFFIXES:
            classes.setdefault((path, owner), []).append((name, kind, cls))
    rv = set()
    for (path, owner), members in classes.items():
        if all(cls.split("+")[0] in ("data-only", "never-handed-out") for name, kind, cls in members):
            continue
        code, defs = read_code(paths[path] if paths else ROOT / path)
        bodies = {name: code[start:end] for start, end, name in defs if name.rpartition("::")[0] == owner}
        statics = set(re.findall(r"\bstatic\s+[\w:<>,\s*]+?\s(\w+)\s*[=;]", code))
        changed = {v for name, kind, cls in members if kind != "getter" and name in bodies
                   for v in statics if re.search(r"\b%s\b" % v, bodies[name])}
        for start, end, name in defs:
            if name.rpartition("::")[0] != owner:
                continue
            header = " ".join(code[max(code.rfind(c, 0, start - 1) for c in ";{}") + 1:start].split())
            m = re.match(r"^(.*?)\b\w+\s*\(", header)
            if not m or any(w.startswith("private") for w in m.group(1).split()):
                continue
            rtype = "".join(w for w in m.group(1).split() if w not in MODIFIERS)
            if not rtype or PLAIN_TYPE.match(rtype):
                continue
            if any(re.search(r"\b%s\b" % v, code[start:end]) for v in changed):
                rv.add((path, name))
    return rv


def registry_problems(listed):
    """Returns the registries of the list whose lines do not agree: every entry, unchecked entry and getter of a
    registry has its class, a registry has an entry or an unchecked entry, and one that hands out what it stores has a
    getter."""
    registries = {}
    for (path, name), (kind, cls, n, registry) in listed.items():
        if kind in REGISTRY_KINDS:
            registries.setdefault(registry, []).append((n, kind, cls))
    problems = []
    for registry, lines in sorted(registries.items()):
        lines.sort()
        classes = {}
        for n, kind, cls in lines:
            classes.setdefault(cls, []).append(n)
        if len(classes) > 1:
            problems.append("registry %s: %s" % (registry, "; ".join(
                "line%s %s: %s" % ("s" if len(ns) > 1 else "", ", ".join(map(str, ns)), cls)
                for cls, ns in sorted(classes.items(), key=lambda c: c[1][0]))))
            continue
        if all(kind == "getter" for _, kind, _ in lines):
            problems.append("registry %s: no entry (line%s %s)" % (registry, "s" if len(lines) > 1 else "",
                                                                    ", ".join(str(n) for n, _, _ in lines)))
            continue
        cls = lines[0][2]
        if cls.split("+")[0] not in ("data-only", "never-handed-out") and \
                not any(kind == "getter" for _, kind, _ in lines):
            problems.append("registry %s: no getter hands out what line %d stores (%s)" % (registry, lines[0][0], cls))
    return problems


#! the class of the registries whose objects trusted code marks as shared when it creates them
SHARED_TRUSTED = "shared-trusted-mutable"

#! the calls that mark or publish an object, for shared_trusted_problems()
PUBLICATION_CALLS = ("SandboxManager::shareObject", "SandboxManager::freezePublishedObjects")

#! the C++ calls that publish an object (qore#6945), for publication_problems(): a helper of the list that calls one
#! publishes for its callers
NATIVE_PUBLICATION_CALLS = ("qore_freeze_published_objects", "qore_freeze_published_objects_intern")

#! the calls that publish (register and freeze) an object: the publication of a frozen-on-publish store
#! (publication_problems()); SandboxManager::shareObject() only marks it as shared, which does not freeze it for code
#! that a trusted (governed) sandbox governs nor register it
FREEZE_CALLS = ("SandboxManager::freezePublishedObjects",) + NATIVE_PUBLICATION_CALLS

#! the comment of an entry of a shared-trusted-mutable registry that stores no object
STORES_NO_OBJECT = "stores no object"


def list_comments():
    """Returns {(path, name): comment} for the lines of the list with a comment at their end."""
    rv = {}
    for line in LIST.read_text(encoding="utf-8").split("\n"):
        fields, _, comment = line.partition("#")
        fields = fields.split()
        if len(fields) in (4, 5) and comment.strip("# \t"):
            rv[(fields[2], fields[3])] = comment.strip("# \t")
    return rv


def definition_code(path, name, paths=None):
    """Returns the code (without comments and strings) of the definitions of the name in the file, all overloads
    together, or None if the file defines none."""
    p = paths[path] if paths else ROOT / path
    if not p.is_file():
        return None
    code, defs = read_code(p)
    parts = [code[start:end] for start, end, n in defs if n == name]
    return "\n".join(parts) if parts else None


def calls_any(code, names):
    """True if code calls one of the names (Class::name, or a bare name, also as a method of another object)."""
    if not names:
        return False
    return re.search(r"(?<![\w:])(?:%s)\s*\(" % "|".join(re.escape(n) for n in sorted(names, key=len, reverse=True)),
                     code) is not None


def calls_any_qualified(code, names):
    """True if code calls one of the qualified names (Class::name), also with namespace qualifiers before it
    (Ns::Class::name); a bare call of the method or a call on another object (x.name()) does not count."""
    if not names:
        return False
    return re.search(r"(?<![\w:.])(?:\w+::)*(?:%s)\s*\(" % "|".join(re.escape(n) for n in sorted(names, key=len,
                                                                                                 reverse=True)),
                     code) is not None


def store_code(path, name, paths=None):
    """Returns the code of a store's definitions (all overloads together) with, in Qore code, that of the methods of
    its class in its file that it calls by their bare names, to any depth (such a call is a call of the method of its
    own class; in C++ and qpp code it is a call of a C++ function), or None if the file defines none."""
    p = paths[path] if paths else ROOT / path
    if "::" not in name or p.suffix not in QORE_SUFFIXES:
        return definition_code(path, name, paths)
    if not p.is_file():
        return None
    code, defs = read_code(p)
    cls, method = name.rsplit("::", 1)
    methods = {}
    for start, end, n in defs:
        if "::" in n and n.rsplit("::", 1)[0] == cls:
            methods.setdefault(n.rsplit("::", 1)[1], []).append(code[start:end])
    if method not in methods:
        return None
    seen = {method}
    parts = list(methods[method])
    i = 0
    while i < len(parts):
        for callee in re.findall(r"(?<![\w:.>])(\w+)\s*\(", parts[i]):
            if callee in methods and callee not in seen:
                seen.add(callee)
                parts.extend(methods[callee])
        i += 1
    return "\n".join(parts)


def shared_trusted_problems(listed, comments, paths=None):
    """Returns the problems of the shared-trusted-mutable registries and of the share lines.

    A share line names a registry of that class and its definition marks or publishes (calls
    SandboxManager::shareObject(), SandboxManager::freezePublishedObjects() or the definition of another share line);
    such a registry has a share line whose definition calls SandboxManager::shareObject() (where its objects are
    created), and each of its entry and unchecked lines is a store that marks or publishes what it stores (it calls a
    publication call, a share line's definition or another such store of the registry) or says that it stores no
    object."""
    registries = {reg for kind, cls, _, reg in listed.values()
                  if kind in REGISTRY_KINDS and cls.split("+")[0] == SHARED_TRUSTED}
    shares = {key: v for key, v in listed.items() if v[0] == "share"}
    problems = []
    # the share lines that mark or publish, to a fixed point (a share line may call another)
    codes = {key: definition_code(key[0], key[1], paths) for key in shares}
    for key, (_, _, n, reg) in sorted(shares.items(), key=lambda kv: kv[1][2]):
        if reg not in registries:
            problems.append("line %d: share line %s names registry %s, which is not %s" % (n, key[1], reg,
                                                                                             SHARED_TRUSTED))
        if codes[key] is None:
            problems.append("line %d: %s is not defined in %s" % (n, key[1], key[0]))
    marking = set()
    names = set(PUBLICATION_CALLS)
    # a helper of the list that publishes (it calls a publication call itself), called by its qualified name
    names |= {key[1] for key, v in listed.items() if v[0] == "helper"
              and calls_any(definition_code(key[0], key[1], paths) or "", PUBLICATION_CALLS)}
    changed = True
    while changed:
        changed = False
        for key, code in codes.items():
            if key not in marking and code is not None and calls_any(code, names):
                marking.add(key)
                # called by its bare name (a method of the same class) or by its qualified name (a static call)
                names |= {key[1], key[1].split("::")[-1]}
                changed = True
    for key, (_, _, n, _) in sorted(shares.items(), key=lambda kv: kv[1][2]):
        if codes[key] is not None and key not in marking:
            problems.append("line %d: share line %s neither marks nor publishes (it calls none of %s or the other "
                            "share lines)" % (n, key[1], ", ".join(PUBLICATION_CALLS)))
    for reg in sorted(registries):
        creators = [key for key, v in shares.items() if v[3] == reg and codes[key] is not None
                    and calls_any(codes[key], ("SandboxManager::shareObject",))]
        if not creators:
            problems.append("registry %s: no share line marks its objects as shared objects where they are created "
                            "(a definition that calls SandboxManager::shareObject())" % reg)
        stores = {key: v for key, v in listed.items() if v[3] == reg and v[0] in ("entry", "unchecked")}
        pending = {key for key in stores if not comments.get(key, "").startswith(STORES_NO_OBJECT)}
        store_codes = {key: definition_code(key[0], key[1], paths) for key in pending}
        reg_names = set(names)
        changed = True
        while changed:
            changed = False
            for key in sorted(pending):
                code = store_codes[key]
                if code is not None and calls_any(code, reg_names):
                    pending.discard(key)
                    reg_names |= {key[1], key[1].split("::")[-1]}
                    changed = True
        for key in sorted(pending, key=lambda k: stores[k][2]):
            problems.append("line %d: %s stores in registry %s without marking or publishing what it stores (and "
                            "its line does not say \"# %s\")" % (stores[key][2], key[1], reg, STORES_NO_OBJECT))
    return problems


#! the class of the registries whose objects are frozen when they are registered
FROZEN_ON_PUBLISH = "frozen-on-publish"

#! the groups of handed-out-live registries whose migration step of qore#8245 has landed: a registry of such a group
#! that publishes what it stores cannot be listed as handed out live again (publication_problems()); a registry of a
#! group still to migrate may publish ahead of its step (as the Hl7v2 schema registry marked its schemas); each step
#! adds its group: group f, which more than one step migrates, is added by its first step (3f, the EDIFACT and HL7 v2
#! schema registries), as no other registry of the group publishes what it stores
MIGRATED_GROUPS = {"a", "e", "f"}


def publishing_names(listed, comments, paths=None, calls=PUBLICATION_CALLS + NATIVE_PUBLICATION_CALLS):
    """Returns the names whose call publishes or marks what a store stores: the calls (by default the publication
    calls, also the C++ ones; FREEZE_CALLS for the names that publish by freezing), the helpers of the list that call
    one (by their qualified names), and, to a fixed point, the share lines and the stores of the
    shared-trusted-mutable registries that call one of them (by their own names, as they are called as methods)."""
    names = set(calls)
    names |= {key[1] for key, v in listed.items() if v[0] == "helper"
              and calls_any(definition_code(key[0], key[1], paths) or "", calls)}
    candidates = {key: definition_code(key[0], key[1], paths) for key, v in listed.items()
                  if v[0] == "share" or (v[0] in ("entry", "unchecked") and v[1].split("+")[0] == SHARED_TRUSTED
                                         and not comments.get(key, "").startswith(STORES_NO_OBJECT))}
    done = set()
    changed = True
    while changed:
        changed = False
        for key, code in candidates.items():
            if key not in done and code is not None and calls_any(code, names):
                done.add(key)
                names.add(key[1].split("::")[-1])
                changed = True
    return names


def publishing_stores(listed, comments, names, paths=None):
    """Returns the names of the stores (entry and unchecked lines) of the frozen-on-publish and shared-trusted-mutable
    registries that publish what they store, to a fixed point: a store publishes if its code (store_code()) calls one
    of \\a names or another such store, a method by its qualified name (calls_any_qualified()) and a function by its
    name, so that a store that sets the value through another publishing store (Qore::AsyncIoController::setLogger(),
    a qpp method that calls a C++ function store) publishes too."""
    candidates = {key: store_code(key[0], key[1], paths) for key, v in listed.items()
                  if v[0] in ("entry", "unchecked")
                  and v[1].split("+")[0] in (FROZEN_ON_PUBLISH, SHARED_TRUSTED)
                  and not comments.get(key, "").startswith(STORES_NO_OBJECT)}
    stores = set()
    changed = True
    while changed:
        changed = False
        for key, code in candidates.items():
            if key[1] not in stores and code is not None and delegates(code, names, stores):
                stores.add(key[1])
                changed = True
    return stores


def calls_any_function(code, names):
    """True if code calls one of the function names as a function: not qualified and not on an object (x.name(),
    x->name())."""
    if not names:
        return False
    return re.search(r"(?<![\w:.>])(?:%s)\s*\(" % "|".join(re.escape(n) for n in sorted(names, key=len, reverse=True)),
                     code) is not None


def delegates(code, names, stores):
    """True if code calls one of \\a names or one of \\a stores (publishing_stores()): a method by its qualified name,
    a function by its name (calls_any_function())."""
    return calls_any(code, names) or calls_any_qualified(code, {n for n in stores if "::" in n}) \
        or calls_any_function(code, {n for n in stores if "::" not in n})


def publication_problems(listed, comments, paths=None):
    """Returns the problems of the publication of what the registries store (qore#8245).

    - each store (entry or unchecked line) of a frozen-on-publish registry publishes what it stores: its code, with the
      methods of its own class that it calls by their bare names in Qore code (store_code()), calls one of the names
      that freeze (publishing_names() with FREEZE_CALLS: SandboxManager::freezePublishedObjects(), the C++
      publication or what calls one of them; SandboxManager::shareObject() alone does not publish) or a store of
      publishing_stores() with those names (delegates()), unless its line says that it "# stores no object"
    - a store that publishes itself (its own definitions call one of publishing_names(); a call of another
      registry's store publishes in that registry) belongs to a frozen-on-publish or shared-trusted-mutable
      registry, so that the class of a registry follows its code, or to a handed-out-live registry of a group that is
      still to migrate (not in MIGRATED_GROUPS)
    - a line that says that it "# stores no object" publishes nothing
    - each class with a store of a shared-trusted-mutable registry that stores an object has a share line of its own
      that calls SandboxManager::shareObject(), where its objects are created

    Limits: the check matches a publishing call by its name only.  It does not check which value the call publishes
    (a store that publishes another value than the one that it stores passes), that the call comes before the store
    or on every path to it (a call after the store, in a branch or in dead code passes), that the call is made by the
    store itself rather than in a closure that it only creates, which overload is called, or the namespace of a call
    by a bare name (a local function of the same name passes).  The runtime tests of each registry enforce the
    publication (for the async I/O loggers: examples/test/qore/security/sandbox-async-io-logger-publication.qtest,
    which checks that a set logger is frozen with each setter, and that a refused one marks nothing)."""
    names = publishing_names(listed, comments, paths)
    freezing = publishing_names(listed, comments, paths, FREEZE_CALLS)
    freezing_stores = publishing_stores(listed, comments, freezing, paths)
    problems = []
    for key, (kind, cls, n, reg) in sorted(listed.items(), key=lambda kv: kv[1][2]):
        if kind not in ("entry", "unchecked"):
            continue
        code = definition_code(key[0], key[1], paths)
        if code is None:
            continue
        base = cls.split("+")[0]
        no_object = comments.get(key, "").startswith(STORES_NO_OBJECT)
        # a store's own publication call; a call of another registry's store publishes in that registry, so it
        # counts only for the store's own publication, below
        publishes = calls_any(code, names)
        if no_object:
            if publishes:
                problems.append("line %d: %s says that it \"# %s\" but publishes or marks what it stores" %
                                (n, key[1], STORES_NO_OBJECT))
            continue
        if base == FROZEN_ON_PUBLISH and not (calls_any(code, freezing)
                                              or delegates(store_code(key[0], key[1], paths), freezing,
                                                           freezing_stores)):
            problems.append("line %d: %s stores in %s registry %s without publishing what it stores" %
                            (n, key[1], FROZEN_ON_PUBLISH, reg))
        elif publishes and base not in (FROZEN_ON_PUBLISH, SHARED_TRUSTED) \
                and not (base.startswith("handed-out-live:") and base.split(":", 1)[1] not in MIGRATED_GROUPS):
            problems.append("line %d: %s publishes what it stores in registry %s, whose class is %s, not %s or %s" %
                            (n, key[1], reg, cls, FROZEN_ON_PUBLISH, SHARED_TRUSTED))
    # the classes of the stores of the shared-trusted-mutable registries, and their creation sites
    creators = {}
    for key, v in listed.items():
        if v[0] == "share" and "::" in key[1]:
            code = definition_code(key[0], key[1], paths)
            if code is not None and calls_any(code, ("SandboxManager::shareObject",)):
                creators.setdefault((v[3], key[0], key[1].rsplit("::", 1)[0]), []).append(v[2])
    seen = set()
    for key, (kind, cls, n, reg) in sorted(listed.items(), key=lambda kv: kv[1][2]):
        if kind not in ("entry", "unchecked") or cls.split("+")[0] != SHARED_TRUSTED or "::" not in key[1] \
                or comments.get(key, "").startswith(STORES_NO_OBJECT):
            continue
        owner = key[1].rsplit("::", 1)[0]
        if (reg, key[0], owner) in seen:
            continue
        seen.add((reg, key[0], owner))
        if (reg, key[0], owner) not in creators:
            problems.append("line %d: class %s stores objects in registry %s but has no share line that marks its "
                            "objects as shared objects where they are created (calls SandboxManager::shareObject())"
                            % (n, owner, reg))
    return problems


def member_initializers(path):
    """Returns the members of classes whose initializer the file (relative to the repository) defines (Class::member):
    an initializer of a static member runs once, when the module is initialized."""
    p = ROOT / path
    if not p.is_file():
        return set()
    code, defs = read_code(p)
    return {name for start, _, name in defs if code[start] != "{"}


#! the text of the comment that marks a getter in its source, on the line above its definition
GETTER_MARKER = "process-wide registry getter (qore#8245)"


def marker_line(suffix):
    """Returns the line (without indentation) that marks a getter in a file with the suffix."""
    return ("# " if suffix in QORE_SUFFIXES else "// ") + GETTER_MARKER


#! what can come before the header of a C++ definition after the end of the code before it: an access specifier
ACCESS = re.compile(r"(?:public|protected|private)\s*:")


def header_line(code, start, qore):
    """Returns the number of the line where the header of the definition whose "{" is at start begins.

    Blank lines (and so comments), C++ preprocessor directives and access specifiers before it are skipped.
    """
    pos = max(code.rfind(c, 0, start) for c in ";{}") + 1
    while True:
        pos += len(code[pos:start]) - len(code[pos:start].lstrip())
        if not qore and code.startswith("#", pos):
            pos = code.find("\n", pos) + 1
            continue
        m = ACCESS.match(code, pos) if not qore else None
        if m and m.end() <= start:
            pos = m.end()
            continue
        return code.count("\n", 0, pos) + 1


def skip_doc_comment(lines, n, prefix):
    """Returns the number of the first line from line n (1-based) of the lines that is not in a doc comment: lines that
    begin with the prefix ("#!" or "//!") and "/** ... */" blocks."""
    while n <= len(lines):
        text = lines[n - 1].strip()
        if text.startswith(prefix):
            n += 1
        elif text.startswith("/**") and not text.startswith("/**/"):
            # the block ends on the line with the first "*/" after its "/**"
            rest = text[3:]
            while "*/" not in rest:
                n += 1
                if n > len(lines):
                    return n
                rest = lines[n - 1]
            n += 1
        else:
            break
    return n


def ends_doc_comment(lines, n, prefix, comments):
    """Returns True if line n (1-based) of the lines, or the last line before it that is not blank, is the last line of
    a doc comment: a line that begins with a comment that begins with the prefix ("#!" or "//!"), or that ends with a
    "/** ... */" comment; comments are the offsets (start, end) of the comments of the text of the lines (see strip()),
    so that a "/*" or "*/" in a string or in another comment does not count."""
    while n >= 1 and not lines[n - 1].strip():
        n -= 1
    if n < 1:
        return False
    begin = sum(len(line) + 1 for line in lines[:n - 1])
    line = lines[n - 1]
    first = begin + len(line) - len(line.lstrip())
    last = begin + len(line.rstrip())
    text = "\n".join(lines)
    for start, end in comments:
        if start == first and text.startswith(prefix, start):
            return True
        if end == last and text.startswith("/**", start) and not text.startswith("/**/", start):
            return True
    return False


def getter_markers(path):
    """Returns ({definition: [marker line]}, [marker line]): the definitions that the getter markers of the file mark,
    and the markers that mark no definition.

    A marker marks the definition whose header begins on the next line, or after the doc comment of the definition
    ("#!" or "//!" lines and "/** ... */" blocks, with nothing else between them and the header): a comment between a
    doc comment and its definition would detach the doc comment from it in the documentation (qpp reads a definition
    with its doc comment, and astparser ends a doc comment at another comment).  A comment that has the text of the
    marker in another form marks nothing.
    """
    raw = path.read_text(encoding="utf-8", errors="replace")
    if GETTER_MARKER not in raw:
        return {}, []
    lines = raw.split("\n")
    marker = marker_line(path.suffix)
    stray = [n for n, line in enumerate(lines, 1) if GETTER_MARKER in line and line.strip() != marker]
    qore = path.suffix in QORE_SUFFIXES
    code, defs = read_code(path)
    comments = []
    strip(raw, qore, comments)
    starts = {}
    for start, _, name in defs:
        # a definition with a body (not the initializer of a member)
        if code[start] == "{":
            starts.setdefault(header_line(code, start, qore), []).append(name)
    bound = {}
    for n, line in enumerate(lines, 1):
        if line.strip() != marker:
            continue
        prefix = "#!" if qore else "//!"
        target = skip_doc_comment(lines, n + 1, prefix)
        # a marker below a doc comment is between the doc comment and its definition
        if target not in starts or ends_doc_comment(lines, n - 1, prefix, comments):
            stray.append(n)
            continue
        for name in starts[target]:
            bound.setdefault(name, []).append(n)
    return bound, sorted(stray)


def getter_marker_problems(listed, files):
    """Returns the problems of the getter markers of the files ([(path, Path)]) against the list: a marker that marks
    no definition, a marked definition that the list does not have as a getter, and a getter of the list in one of the
    files that has a definition without a marker."""
    problems = []
    marked = {}
    for rel, path in files:
        bound, stray = getter_markers(path)
        problems += ["%s:%d: a getter marker that is not on the line above the header of a definition or above its "
                     "doc comment" % (rel, n) for n in stray]
        for name, lines in bound.items():
            marked[(rel, name)] = lines
    for (rel, name), lines in sorted(marked.items()):
        if listed.get((rel, name), ("",))[0] != "getter":
            problems.append("%s:%d: %s is marked as a getter, and the list does not have it as one" % (rel, lines[0],
                                                                                                        name))
    paths = dict(files)
    for (rel, name), (kind, _, n, _) in sorted(listed.items()):
        if kind != "getter" or rel not in paths:
            continue
        code, defs = read_code(paths[rel])
        count = sum(1 for start, _, d in defs if d == name and code[start] == "{")
        if len(marked.get((rel, name), ())) < count:
            problems.append("line %d: getter %s %s: %d of its %d definitions have the marker" % (
                n, rel, name, len(marked.get((rel, name), ())), count))
    return problems


_definitions = {}


def definitions(path):
    """Returns the names of the functions and methods that the file (relative to the repository) defines."""
    if path not in _definitions:
        p = ROOT / path
        _definitions[path] = {name for _, _, name in read_code(p)[1]} if p.is_file() else set()
    return _definitions[path]


def valid_class(kind, cls):
    """True if the class is valid for the kind."""
    if kind not in REGISTRY_KINDS:
        # a share line names its registry: its class is "-"
        return cls == "-"
    # a data-only registry stores no code
    return cls[:-5] in CLASSES - {"data-only"} if cls.endswith("+code") else cls in CLASSES


class ProcessWideRegistryInventoryTest(unittest.TestCase):
    def setUp(self):
        # the classes of the texts that a test scans are known only in the test: they do not change the base classes
        # that the scan of the sources uses, whatever the order of the tests
        self.saved_bases = {cls: set(bases) for cls, bases in BASES.items()}

    def tearDown(self):
        BASES.clear()
        BASES.update(self.saved_bases)

    def scan_text(self, name, text, callees):
        """Scans a file with the given name and text in a temporary directory."""
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / name
            path.write_text(text, encoding="utf-8")
            return scan_file(name, path, callees)

    def test_scan_finds_entries(self):
        found = scan()
        self.assertGreater(len(found), 200, "the scan finds the definitions of the process-wide registries")
        # a check, a check through a chain of helpers, and the hand-out marker
        for key in (("lib/ql_misc.qpp", "set_signal_handler"),
                    ("qlib/DataProvider/DataProvider.qc", "DataProvider::registerFactory"),
                    ("qlib/DataProvider/DataProviderTypeCache.qc", "DataProviderTypeCache::registerType"),
                    ("lib/QC_LazySharedValue.qpp", "LazySharedValue::get")):
            self.assertIn(key, found)

    def test_scanner(self):
        checks = {name: None for name in QORE_CHECKS}
        # $# is not a comment; a string with a brace or a "#" does not change the nesting
        rv = self.scan_text("a.qc", "class A {\n    f() {\n        map $#, (1,);\n        string s = \"{#\";\n"
                            "    }\n    g() {\n        SandboxManager::isSandboxed();\n    }\n}\n", checks)
        self.assertEqual({("a.qc", "A::g"): 7}, rv)
        # a closure belongs to the method around it; a constructor with a base class constructor call
        rv = self.scan_text("b.qc", "class B inherits A {\n    constructor(int x) : A(x) {\n"
                            "        code c = sub () { SandboxManager::isSandboxed(); };\n    }\n}\n", checks)
        self.assertEqual({("b.qc", "B::constructor"): 3}, rv)
        # qpp flags with a ";" in them, and the C++ check
        rv = self.scan_text("c.qpp", "/** doc; with {braces} */\nnothing f(code c) [dom=PROCESS;flags=NAMED_ARGS] {\n"
                            "    if (qore_check_process_wide_registration_of(\"x\", nullptr, 0, xsink)) {\n"
                            "        return QoreValue();\n    }\n}\n",
                            {name: None for name in CPP_CHECKS})
        self.assertEqual({("c.qpp", "f"): 3}, rv)
        # a regular expression literal with a brace in it
        rv = self.scan_text("f.qc", "class F {\n    f(string p) {\n        list<string> v = (p =~ x/\\{([^\\}]*)}/g);\n"
                            "    }\n    g() {\n        SandboxManager::isSandboxed();\n    }\n}\n", checks)
        self.assertEqual({("f.qc", "F::g"): 6}, rv)
        # the brace forms of regular expression literals and m/.../, with a quote in them that is not a string: nested
        # and escaped braces, and whitespace between the two parts of a substitution or transliteration
        rv = self.scan_text("h.qc", "class H {\n    f(string p) {\n        bool b = (p =~ m{\"a{2,3}\\}});\n"
                            "        b = (p =~ m/\"/);\n        p =~ s{\"\\{}  {x}g;\n        p =~ tr{\"}\n{x};\n"
                            "        list<string> l = (p =~ x{(\"+)});\n        SandboxManager::isSandboxed();\n"
                            "    }\n}\n", checks)
        self.assertEqual({("h.qc", "H::f"): 9}, rv)
        # regular expression literals with unbalanced braces in statements, and after "case" with a quote and a "#" in
        # them: the definitions after them keep their names
        rv = self.scan_text("k.qc", "class K {\n    f(string p) {\n        p =~ s/{/x/;\n        bool b = p =~ /\\{/;\n"
                            "        b = p =~ m{\\{};\n        switch (p) {\n            case /\"/: break;\n"
                            "            case m{#}: break;\n        }\n    }\n"
                            "    static *code x = SandboxManager::isSandboxed();\n    g() {\n"
                            "        SandboxManager::isSandboxed();\n    }\n}\nint h() {\n"
                            "    return SandboxManager::isSandboxed();\n}\n", checks)
        self.assertEqual({("k.qc", "K::x"): 11, ("k.qc", "K::g"): 13, ("k.qc", "h"): 17}, rv)
        # the body of a C++ constructor after the brace initializers of its members, also nested ones
        rv = self.scan_text("n.cpp", "struct N {\n    N(int x = 1) : a{x, {2, 3}}, b(4), c<int>{5} {\n"
                            "        qore_caller_is_sandboxed();\n    }\n    void f() {\n"
                            "        qore_caller_is_sandboxed();\n    }\n};\n", {"qore_caller_is_sandboxed": None})
        self.assertEqual({("n.cpp", "N::N"): 3, ("n.cpp", "N::f"): 6}, rv)
        # a comment that ends with "case" or =~ before a doc comment: no regular expression starts there
        rv = self.scan_text("l.qc", "class L {\n    # in any case\n    /** \"a/b\" */\n    f() {\n    }\n"
                            "    # p =~\n    /** {x/} */\n    g() {\n"
                            "        SandboxManager::isSandboxed();\n    }\n}\n", checks)
        self.assertEqual({("l.qc", "L::g"): 9}, rv)
        # a member called "case" before a division: no regular expression starts there
        rv = self.scan_text("m.qc", "class M {\n    f(auto o) {\n        int v = o.case / 2;\n    }\n    g() {\n"
                            "        int v = 1 / 2;\n        SandboxManager::isSandboxed();\n    }\n}\n", checks)
        self.assertEqual({("m.qc", "M::g"): 7}, rv)
        # a regular expression literal that the text does not end
        for text in ("p =~ m{a{b}", "p =~ s{a}", "p =~ s{a} x", "p =~ /a"):
            with self.assertRaises(ValueError, msg=text):
                strip(text, True)
        # a foreach statement is not a definition: the method around it keeps its class
        rv = self.scan_text("e.qc", "class E {\n    f() {\n        foreach auto x in (l) {\n        }\n    }\n"
                            "    g() {\n        SandboxManager::isSandboxed();\n    }\n}\n", checks)
        self.assertEqual({("e.qc", "E::g"): 7}, rv)
        # the definition of a helper is not a call
        rv = self.scan_text("r.qc", "class R {\n    private:internal checkChange(string p, *bool r) {\n    }\n}\n",
                            {"checkChange": {"R"}})
        self.assertEqual({}, rv)
        # a helper's bare call counts only in its class, a qualified call anywhere
        helper = {"checkChange": {"R"}}
        rv = self.scan_text("d.qc", "class R {\n    set() {\n        checkChange();\n    }\n}\n"
                            "class O {\n    set() {\n        checkChange();\n    }\n"
                            "    other() {\n        R::checkChange();\n    }\n}\n", helper)
        self.assertEqual({("d.qc", "R::set"): 3, ("d.qc", "O::other"): 11}, rv)
        # a subclass calls an inherited helper bare
        rv = self.scan_text("g.qc", "class S inherits public R {\n    set() {\n        checkChange();\n    }\n}\n",
                            helper)
        self.assertEqual({("g.qc", "S::set"): 3}, rv)
        # a helper called through self; a method of another object with the helper's name does not count
        rv = self.scan_text("m.qc", "class R {\n    set() {\n        self.checkChange();\n    }\n"
                            "    other(Foo f) {\n        f.checkChange();\n    }\n}\n", helper)
        self.assertEqual({("m.qc", "R::set"): 3}, rv)
        # synchronized methods; braces in default arguments
        rv = self.scan_text("h.qc", "class H {\n    synchronized static f() {\n        SandboxManager::isSandboxed();\n"
                            "    }\n    static g(hash<auto> o = {}, hash<X> x = <X>{}) {\n"
                            "        SandboxManager::isSandboxed();\n    }\n}\n", checks)
        self.assertEqual({("h.qc", "H::f"): 3, ("h.qc", "H::g"): 6}, rv)
        # a closure passed as an argument belongs to the method around it
        rv = self.scan_text("i.qc", "class I {\n    f() {\n        call(sub () {\n            if (x) {\n"
                            "                SandboxManager::isSandboxed();\n            }\n        });\n    }\n}\n",
                            checks)
        self.assertEqual({("i.qc", "I::f"): 5}, rv)
        # a module's init closure
        rv = self.scan_text("j.qm", "module J {\n    version = \"1.0\";\n    init = sub () {\n"
                            "        if (SandboxManager::isSandboxed()) {\n            return;\n        }\n    };\n}\n",
                            checks)
        self.assertEqual({("j.qm", "module::init"): 4}, rv)
        # C++ qualifiers after the parameters; an export macro before a class name
        cpp = {name: None for name in CPP_CHECKS}
        rv = self.scan_text("k.cpp", "class DLLLOCAL K : public Base {\n    int f() const override {\n"
                            "        return qore_caller_is_restricted();\n    }\n    void g() const noexcept(true) {\n"
                            "        qore_caller_is_sandboxed();\n    }\n};\n", cpp)
        self.assertEqual({("k.cpp", "K::f"): 3, ("k.cpp", "K::g"): 6}, rv)
        # a helper called through $. or this->, or qualified with a class that inherits it
        rv = self.scan_text("n.qc", "class S inherits R {\n    set() {\n        $.checkChange();\n    }\n}\n"
                            "class O {\n    set() {\n        S::checkChange();\n    }\n}\n", helper)
        self.assertEqual({("n.qc", "S::set"): 3, ("n.qc", "O::set"): 8}, rv)
        rv = self.scan_text("o.cpp", "class R {\n    int f() {\n        return this->checkChange();\n    }\n};\n",
                            helper)
        self.assertEqual({("o.cpp", "R::f"): 3}, rv)
        # C++ trailing return types and nested noexcept
        rv = self.scan_text("p.cpp", "auto f(int a) -> decltype(a) {\n    return qore_caller_is_sandboxed();\n}\n"
                            "void g() noexcept(noexcept(h())) {\n    qore_caller_is_sandboxed();\n}\n", cpp)
        self.assertEqual({("p.cpp", "f"): 2, ("p.cpp", "g"): 5}, rv)
        # the initializer of a static member, in a member block of the class
        rv = self.scan_text("s.qc", "class T {\n    private:internal {\n        static *code sink = T::getSink();\n"
                            "        static int n;\n    }\n    static *code getSink() {\n        return NOTHING;\n"
                            "    }\n}\n",
                            {"getSink": {"T"}})
        self.assertEqual({("s.qc", "T::sink"): 3}, rv)
        # a call in no definition that the scan recognizes is reported, not missed
        rv = self.scan_text("l.qc", "SandboxManager::isSandboxed();\n", checks)
        self.assertEqual({("l.qc", UNATTRIBUTED): 1}, rv)
        # also a bare call of a helper method
        rv = self.scan_text("q.cpp", "struct R {\n    bool operator()(int a) const {\n        return checkChange();\n"
                            "    }\n};\n", helper)
        self.assertEqual({("q.cpp", UNATTRIBUTED): 3}, rv)
        # a Qore string in single quotes has no escape sequence, a character literal has; neither hides what follows
        rv = self.scan_text("t.qc", "class T {\n    f() {\n        string s = replace(x, '\\', '\\\\');\n"
                            "        int c = c'\\'';\n    }\n    g() {\n        SandboxManager::isSandboxed();\n"
                            "    }\n}\n",
                            checks)
        self.assertEqual({("t.qc", "T::g"): 7}, rv)
        # a check of the domains in its first argument counts for process control or a domain that is not a constant,
        # not for other domains (also when a later argument names process control)
        domain_checks = dict(checks, check_creator_domain_access=None)
        rv = self.scan_text("u.qc", "class U {\n    a() {\n        SandboxManager::isCallerRestricted(DOM_NETWORK);\n"
                            "    }\n    b() {\n        SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL);\n"
                            "    }\n"
                            "    c(int dom) {\n        SandboxManager::isLentToRestricted(dom);\n    }\n"
                            "    d() {\n        check_creator_domain_access(DOM_NETWORK, f(DOM_PROCESS_CONTROL));\n"
                            "    }\n"
                            "    e() {\n"
                            "        check_creator_domain_access(DOM_NETWORK | DOM_PROCESS_CONTROL, \"x\");\n"
                            "    }\n}\n", domain_checks)
        self.assertEqual({("u.qc", "U::b"): 6, ("u.qc", "U::c"): 9, ("u.qc", "U::e"): 15}, rv)
        rv = self.scan_text("v.cpp", "bool f() {\n    return qore_caller_restricts_domain(QDOM_NETWORK);\n}\n"
                            "bool g() {\n    return qore_caller_restricts_domain(QDOM_ALL);\n}\n"
                            "bool h(int64 d) {\n    return qore_caller_lent_to_restricts_domain(d);\n}\n", cpp)
        self.assertEqual({("v.cpp", "g"): 5, ("v.cpp", "h"): 8}, rv)

    def test_every_call_is_attributed(self):
        # a check that the scan cannot attribute to a definition would be missed: the scanner must learn the construct
        unattributed = ["%s line %d" % (k[0], v) for k, v in sorted(scan().items()) if k[1] == UNATTRIBUTED]
        self.assertEqual([], unattributed, "calls of the checks or of the helpers that are in no definition that the "
                         "scan recognizes")

    def test_every_definition_is_listed(self):
        listed = read_list()
        unlisted = ["%s %s (line %d)" % (k[0], k[1], v) for k, v in sorted(scan(listed).items())
                    if k not in listed and k[1] != UNATTRIBUTED]
        self.assertEqual([], unlisted, "definitions that change, check or hand out a process-wide registry and that "
                         "%s does not list with a kind and a class (see this test's description)" % LIST.name)

    def test_list_is_current(self):
        listed = read_list()
        found = scan(listed)
        stale = ["line %d: %s %s" % (v[2], k[0], k[1]) for k, v in sorted(listed.items())
                 if k not in found and not (v[0] == "entry" and k[1] in member_initializers(k[0]))
                 and (v[0] not in ("getter", "unchecked", "reader", "share")
                      or (v[0] == "getter" and v[1].split("+")[0] in ("data-only", "never-handed-out"))
                      or k[1] not in definitions(k[0]))]
        self.assertEqual([], stale, "entries of %s that the scan does not find (a getter, unchecked entry, reader "
                         "or share line "
                         "that the scan does not find: that its file does not define, or a getter of a registry that "
                         "is data-only or never handed out; an entry that the scan does not find that is not the "
                         "initializer of a static member)" % LIST.name)

    def test_unchecked_entries(self):
        # an unchecked line gives its reason, and is not a definition that calls a check: the change that adds the
        # check changes the kind
        no_reason = unchecked_without_reason(LIST.read_text(encoding="utf-8").split("\n"))
        self.assertEqual([], no_reason, "unchecked lines of %s without a comment that gives the reason ('# <reason>')"
                         % LIST.name)
        listed = read_list()
        unchecked = {k for k, v in listed.items() if v[0] == "unchecked"}
        checked = ["line %d: %s %s" % (listed[k][2], k[0], k[1]) for k in sorted(directly_checked(listed, unchecked))]
        self.assertEqual([], checked, "unchecked lines of %s whose definitions call a check or a listed helper: "
                         "they are entries" % LIST.name)

    def test_bases_read_before_scan(self):
        # a call of an inherited helper method is found even if a class between the caller's and the helper's is
        # defined in a file that is scanned after the caller's file, or that has no call sites
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            files = {"lib/a.cpp": "class H {\n    void helpA() {\n        qore_caller_is_sandboxed();\n    }\n};\n",
                     "lib/b_derived.cpp": "class D : public M {\n    void setX() {\n        helpA();\n    }\n};\n",
                     "lib/c_mid.h": "class M : public H {\n    void other() {\n    }\n};\n"}
            (root / "lib").mkdir()
            for rel, text in files.items():
                (root / rel).write_text(text, encoding="utf-8")
            with mock.patch.object(sys.modules[__name__], "sources",
                                   lambda: [(rel, root / rel) for rel in sorted(files)]):
                found = scan_helpers(frozenset({("lib/a.cpp", "H::helpA")}))
        self.assertIn(("lib/b_derived.cpp", "D::setX"), found)

    def test_bases_of_final_classes(self):
        # the "final" of a C++ class comes before its base classes (qore#9565)
        self.assertEqual({"A", "B"}, base_names(" final : public A, private B "))
        self.assertEqual({"A"}, base_names(" : public A "))
        self.assertEqual(set(), base_names(" final "))

    def test_unchecked_without_reason(self):
        lines = ["entry data-only a.qc A::set r",
                 "unchecked data-only a.qc A::b r",
                 "unchecked data-only a.qc A::c r  #   ",
                 "unchecked data-only a.qc A::d r  ##",
                 "unchecked data-only a.qc A::e r  # any caller may clear it (qore#1)",
                 "unchecked data-only a.qc A::f r  ## a reason"]
        self.assertEqual(["line 2: " + lines[1], "line 3: " + lines[2], "line 4: " + lines[3]],
                         unchecked_without_reason(lines))

    def test_directly_checked(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "u.qc"
            path.write_text("class U {\n    static setA() {\n"
                            "        SandboxManager::checkProcessWideRegistration(\"a\");\n    }\n"
                            "    static setB() {\n        helpU();\n    }\n    static setC() {\n"
                            "        gateU();\n    }\n    static setD() {\n    }\n    static helpU() {\n"
                            "        SandboxManager::isSandboxed();\n    }\n    static gateU() {\n"
                            "        SandboxManager::checkProcessWideRegistration(\"u\");\n    }\n}\n",
                            encoding="utf-8")
            listed = {("u.qc", "U::helpU"): ("helper", "-", 1, None), ("u.qc", "U::gateU"): ("gate", "-", 2, None)}
            keys = {("u.qc", "U::set%s" % c) for c in "ABCD"}
            # a check and a helper count; a gate (even one whose callers the scan follows) and no call do not
            self.assertEqual({("u.qc", "U::setA"), ("u.qc", "U::setB")},
                             directly_checked(listed, keys, {"u.qc": path}))

    def test_publication(self):
        self.assertEqual([], publication_problems(read_list(), list_comments()),
                         "registries whose publication the list does not match (qore#8245)")

    def test_publication_rules(self):
        with tempfile.TemporaryDirectory() as tmp:
            qc = Path(tmp) / "p.qc"
            qc.write_text("class P {\n"
                          "    set(auto v) {\n        SandboxManager::freezePublishedObjects(v, (\"P\",));\n"
                          "        h.v = v;\n    }\n"
                          "    constructor(auto v) {\n        init(v);\n    }\n"
                          "    private init(auto v) {\n        set(v);\n    }\n"
                          "    setBare(auto v) {\n        h.v = v;\n    }\n"
                          "    setOther(auto v) {\n        other.set(v);\n    }\n"
                          "    setPlain(auto v) {\n        Ns::Plain::set(v);\n    }\n"
                          "    setNative(auto v) {\n        Qore::N::set(v);\n    }\n"
                          "    setMethodLike(auto v) {\n        obj.n_set(v);\n        h.v = v;\n    }\n"
                          "}\n"
                          "class Plain {\n    set(auto v) {\n        h.v = v;\n    }\n}\n"
                          "class R {\n    set(auto v) {\n        Ns::P::set(v);\n    }\n"
                          "    setBare(auto v) {\n        set(v);\n    }\n}\n",
                          encoding="utf-8")
            cpp = Path(tmp) / "n.cpp"
            cpp.write_text("static int n_publish(QoreValue v, ExceptionSink* xsink) {\n"
                           "    return qore_freeze_published_objects_intern(v, nullptr, 0, false, false, nullptr, "
                           "xsink);\n}\n"
                           "static int n_check(QoreValue v, ExceptionSink* xsink) {\n"
                           "    return qore_check_process_wide_registration_of(\"x\", &v, 1, xsink);\n}\n"
                           "void n_set(QoreValue v, ExceptionSink* xsink) {\n"
                           "    if (n_publish(v, xsink)) {\n        return;\n    }\n    store = v;\n}\n"
                           "void n_set_unpublished(QoreValue v, ExceptionSink* xsink) {\n"
                           "    if (n_check(v, xsink)) {\n        return;\n    }\n    store = v;\n}\n"
                           "void n_set_member(QoreValue v, ExceptionSink* xsink) {\n"
                           "    other->n_set(v, xsink);\n    store = v;\n}\n",
                           encoding="utf-8")
            nqpp = Path(tmp) / "n.qpp"
            nqpp.write_text("qclass N [arg=void* x];\n"
                            "static nothing N::set(auto v) {\n    n_set(v, xsink);\n}\n"
                            "static nothing N::pub(auto v) {\n    qore_freeze_published_objects(v, xsink);\n}\n"
                            "static nothing N::setQpp(auto v) {\n    pub(v);\n    store = v;\n}\n",
                            encoding="utf-8")
            paths = {"p.qc": qc, "n.cpp": cpp, "n.qpp": nqpp}
            fop = FROZEN_ON_PUBLISH + "+code"
            listed = {
                ("n.cpp", "n_publish"): ("helper", "-", 1, None),
                ("n.cpp", "n_check"): ("helper", "-", 2, None),
                ("n.cpp", "n_set"): ("entry", fop, 3, "n"),
                ("n.cpp", "n_set_unpublished"): ("entry", fop, 4, "n"),
                ("p.qc", "P::set"): ("entry", fop, 5, "p"),
                ("p.qc", "P::constructor"): ("entry", fop, 6, "p"),
                ("p.qc", "P::setBare"): ("entry", fop, 7, "p"),
                ("p.qc", "P::setOther"): ("entry", fop, 8, "p"),
                ("p.qc", "P::setPlain"): ("entry", fop, 9, "p"),
                ("p.qc", "Plain::set"): ("entry", "never-handed-out+code", 10, "plain"),
                ("p.qc", "R::set"): ("entry", fop, 11, "p"),
                ("p.qc", "R::setBare"): ("entry", fop, 12, "p"),
            }
            # published: directly, through a C++ helper that calls the C++ publication, through a private method of
            # its own class called by its bare name, and through another publishing store called by its qualified
            # name with a namespace qualifier; not published: a bare store, a store that calls only a helper that
            # checks, a call of a publishing store's method on another object, a delegation to a store that does not
            # publish
            self.assertEqual([
                "line 4: n_set_unpublished stores in %s registry n without publishing what it stores"
                % FROZEN_ON_PUBLISH,
                "line 7: P::setBare stores in %s registry p without publishing what it stores" % FROZEN_ON_PUBLISH,
                "line 8: P::setOther stores in %s registry p without publishing what it stores" % FROZEN_ON_PUBLISH,
                "line 9: P::setPlain stores in %s registry p without publishing what it stores" % FROZEN_ON_PUBLISH,
            ], publication_problems(listed, {}, paths))
            # a qpp method that delegates to a C++ store that publishes through the helper, called with Qore:: by a
            # Qore store
            listed[("n.qpp", "N::set")] = ("entry", fop, 13, "n")
            listed[("p.qc", "P::setNative")] = ("entry", fop, 14, "p")
            # a qpp method's bare call is a C++ call, not one of its class's methods; a function store called on an
            # object (x.n_set(), x->n_set()) is not the function
            listed[("n.qpp", "N::setQpp")] = ("entry", fop, 15, "n")
            listed[("p.qc", "P::setMethodLike")] = ("entry", fop, 16, "p")
            listed[("n.cpp", "n_set_member")] = ("entry", fop, 17, "n")
            self.assertEqual([
                "line 4: n_set_unpublished stores in %s registry n without publishing what it stores"
                % FROZEN_ON_PUBLISH,
                "line 7: P::setBare stores in %s registry p without publishing what it stores" % FROZEN_ON_PUBLISH,
                "line 8: P::setOther stores in %s registry p without publishing what it stores" % FROZEN_ON_PUBLISH,
                "line 9: P::setPlain stores in %s registry p without publishing what it stores" % FROZEN_ON_PUBLISH,
                "line 15: N::setQpp stores in %s registry n without publishing what it stores" % FROZEN_ON_PUBLISH,
                "line 16: P::setMethodLike stores in %s registry p without publishing what it stores"
                % FROZEN_ON_PUBLISH,
                "line 17: n_set_member stores in %s registry n without publishing what it stores" % FROZEN_ON_PUBLISH,
            ], publication_problems(listed, {}, paths))
            # the helper that publishes no longer does: every store that relies on it fails
            cpp.write_text(cpp.read_text(encoding="utf-8").replace("qore_freeze_published_objects_intern",
                                                                   "qore_check_publication_intern"),
                           encoding="utf-8")
            problems = publication_problems(listed, {}, paths)
            self.assertIn("line 3: n_set stores in %s registry n without publishing what it stores"
                          % FROZEN_ON_PUBLISH, problems)
            self.assertIn("line 13: N::set stores in %s registry n without publishing what it stores"
                          % FROZEN_ON_PUBLISH, problems)
            self.assertIn("line 14: P::setNative stores in %s registry p without publishing what it stores"
                          % FROZEN_ON_PUBLISH, problems)

    def test_publication_freezes(self):
        # a frozen-on-publish store that only marks what it stores as shared, directly or through a helper, does not
        # publish it (qore#8245 3f review S5); one that calls a helper that freezes does
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "r.qc"
            path.write_text("class R {\n    shareOnly(auto v) {\n        SandboxManager::shareObject(v);\n"
                            "        h.v = v;\n    }\n"
                            "    static markIt(auto v) {\n        SandboxManager::shareObject(v);\n    }\n"
                            "    viaMarkingHelper(auto v) {\n        R::markIt(v);\n        h.v = v;\n    }\n"
                            "    static freezeIt(auto v) {\n"
                            "        SandboxManager::freezePublishedObjects(v, (\"R\",));\n"
                            "        SandboxManager::shareObject(v);\n    }\n"
                            "    viaFreezingHelper(auto v) {\n        R::freezeIt(v);\n        h.v = v;\n    }\n"
                            "}\n",
                            encoding="utf-8")
            paths = {"r.qc": path}
            listed = {
                ("r.qc", "R::shareOnly"): ("entry", FROZEN_ON_PUBLISH, 1, "r"),
                ("r.qc", "R::markIt"): ("helper", "-", 2, None),
                ("r.qc", "R::viaMarkingHelper"): ("entry", FROZEN_ON_PUBLISH, 3, "r"),
                ("r.qc", "R::freezeIt"): ("helper", "-", 4, None),
                ("r.qc", "R::viaFreezingHelper"): ("entry", FROZEN_ON_PUBLISH, 5, "r"),
            }
            self.assertEqual([
                "line 1: R::shareOnly stores in frozen-on-publish registry r without publishing what it stores",
                "line 3: R::viaMarkingHelper stores in frozen-on-publish registry r without publishing what it "
                "stores"],
                publication_problems(listed, {}, paths))

    def test_shared_trusted_registries(self):
        self.assertEqual([], shared_trusted_problems(read_list(), list_comments()),
                         "%s registries whose objects are not marked where they are created, or whose stores do not "
                         "mark or publish what they store" % SHARED_TRUSTED)

    def test_shared_trusted_rules(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "s.qc"
            path.write_text("class S {\n    constructor() {\n        SandboxManager::shareObject(self);\n    }\n"
                            "    private publishIt(auto v) {\n"
                            "        SandboxManager::freezePublishedObjects(v, (\"S\",));\n    }\n"
                            "    private wrap(auto v) {\n        publishIt(v);\n    }\n"
                            "    set(auto v) {\n        wrap(v);\n        h.v = v;\n    }\n"
                            "    setOuter(auto v) {\n        other.set(v);\n    }\n"
                            "    setBare(auto v) {\n        h.v = v;\n    }\n"
                            "    remove() {\n        remove h.v;\n    }\n"
                            "    static S create() {\n        S s();\n        SandboxManager::shareObject(s);\n"
                            "        return s;\n    }\n"
                            "    static setQualified() {\n        h.v = S::create();\n    }\n"
                            "    static setOther() {\n        h.v = Other::create();\n    }\n"
                            "    static setViaStore() {\n        S::setQualified();\n    }\n"
                            "    noMark() {\n    }\n}\n",
                            encoding="utf-8")
            paths = {"s.qc": path}
            listed = {
                ("s.qc", "S::constructor"): ("share", "-", 1, "s"),
                ("s.qc", "S::publishIt"): ("share", "-", 2, "s"),
                ("s.qc", "S::wrap"): ("share", "-", 3, "s"),
                ("s.qc", "S::set"): ("entry", SHARED_TRUSTED, 4, "s"),
                ("s.qc", "S::setOuter"): ("entry", SHARED_TRUSTED, 5, "s"),
                ("s.qc", "S::setBare"): ("entry", SHARED_TRUSTED, 6, "s"),
                ("s.qc", "S::remove"): ("entry", SHARED_TRUSTED, 7, "s"),
                ("s.qc", "S::noMark"): ("share", "-", 8, "s"),
                ("s.qc", "S::get"): ("getter", SHARED_TRUSTED, 9, "s"),
                ("s.qc", "S::create"): ("share", "-", 10, "s"),
                ("s.qc", "S::setQualified"): ("entry", SHARED_TRUSTED, 11, "s"),
                ("s.qc", "S::setOther"): ("entry", SHARED_TRUSTED, 12, "s"),
                ("s.qc", "S::setViaStore"): ("entry", SHARED_TRUSTED, 13, "s"),
            }
            comments = {("s.qc", "S::remove"): "stores no object: a removal"}
            # a store through a chain of share lines and through another store counts, also a static call of a share
            # line by its qualified name (S::create()) and of another store by its qualified name
            # (S::setQualified()); a bare store, a call of a method of another class with the name of a share line
            # (Other::create()) and a share line that marks nothing do not; a removal that says so is not a store
            self.assertEqual([
                "line 8: share line S::noMark neither marks nor publishes (it calls none of "
                "SandboxManager::shareObject, SandboxManager::freezePublishedObjects or the other share lines)",
                "line 6: S::setBare stores in registry s without marking or publishing what it stores (and its line "
                "does not say \"# stores no object\")",
                "line 12: S::setOther stores in registry s without marking or publishing what it stores (and its line "
                "does not say \"# stores no object\")"], shared_trusted_problems(listed, comments, paths))
            # no creation site
            del listed[("s.qc", "S::constructor")]
            del listed[("s.qc", "S::noMark")]
            del listed[("s.qc", "S::setBare")]
            del listed[("s.qc", "S::create")]
            del listed[("s.qc", "S::setQualified")]
            del listed[("s.qc", "S::setOther")]
            del listed[("s.qc", "S::setViaStore")]
            self.assertEqual(["registry s: no share line marks its objects as shared objects where they are created "
                              "(a definition that calls SandboxManager::shareObject())"],
                             shared_trusted_problems(listed, comments, paths))
            # a share line of a registry of another class
            listed[("s.qc", "S::constructor")] = ("share", "-", 1, "t")
            self.assertIn("line 1: share line S::constructor names registry t, which is not %s" % SHARED_TRUSTED,
                          shared_trusted_problems(listed, comments, paths))

    def test_registries_agree(self):
        self.assertEqual([], registry_problems(read_list()), "registries whose lines do not agree (a line names the "
                         "registry that it belongs to as its fifth field)")

    def test_registry_rules(self):
        listed = {
            ("a.qc", "A::set"): ("entry", "handed-out-live:f", 1, "A"),
            ("a.qc", "A::get"): ("getter", "handed-out-live:f", 2, "A"),
            # another class in the same registry
            ("a.qc", "A::setOption"): ("entry", "data-only", 3, "A"),
            # a getter of a registry without entries
            ("b.cpp", "b_get"): ("getter", "handed-out-live:f", 4, "b.cpp"),
            # a registry that hands out what it stores, without a getter
            ("c.qc", "C::set"): ("unchecked", "handed-out-live:e+code", 5, "C"),
            # entries and getters of one registry in two files
            ("d.qc", "D::set"): ("entry", "never-handed-out+code", 6, "d"),
            ("e.qc", "e_clear"): ("unchecked", "never-handed-out+code", 7, "d"),
            ("e.qc", "e_get"): ("getter", "handed-out-live:a", 8, "d"),
        }
        self.assertEqual([
            "registry A: lines 1, 2: handed-out-live:f; line 3: data-only",
            "registry C: no getter hands out what line 5 stores (handed-out-live:e+code)",
            "registry b.cpp: no entry (line 4)",
            "registry d: lines 6, 7: never-handed-out+code; line 8: handed-out-live:a",
        ], registry_problems(listed))

    def test_gate_callers_are_scanned(self):
        # the callers of a gate of a Qore module that calls a registration check, directly or through listed helpers,
        # are found as a helper's; a gate that calls only another check, and a C++ gate, are not followed
        listed = read_list()
        gates = qore_gates_that_check(listed)
        self.assertIn(("qlib/ProviderIndexUtil/ProviderIndexUtil.qc", "ProviderIndexUtil::mayUseGlobalLogger"), gates)
        found = scan(listed)
        self.assertIn(("qlib/ProviderIndexUtil/ProviderIndexUtil.qc", "ProviderIndexUtil::getGlobalLogger"), found)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "z.qc"
            path.write_text("class Z {\n    static checkZ() {\n"
                            "        SandboxManager::checkProcessWideRegistration(\"z\");\n    }\n"
                            "    static setZ(int v) {\n        checkZ();\n    }\n    static other() {\n"
                            "        SandboxManager::isSandboxed();\n    }\n}\n", encoding="utf-8")
            listed = {("z.qc", "Z::checkZ"): ("gate", "-", 1, None), ("z.qc", "Z::other"): ("gate", "-", 2, None)}
            # a gate that calls a registration check is followed; one that calls another check is not
            self.assertEqual({("z.qc", "Z::checkZ")}, qore_gates_that_check(listed, {"z.qc": path}))
            self.assertEqual({("z.qc", "Z::setZ"): 6},
                             self.scan_text("z.qc", path.read_text(encoding="utf-8"), {"checkZ": {"Z"}}))
            path = Path(tmp) / "y.qc"
            path.write_text("class Z {\n    static helpZ() {\n        helpY();\n    }\n    static helpY() {\n"
                            "        SandboxManager::checkProcessWideRegistration(\"z\");\n    }\n"
                            "    static gateZ() {\n        helpZ();\n    }\n    static gateY() {\n"
                            "        gateZ();\n    }\n}\n", encoding="utf-8")
            listed = {("y.qc", "Z::helpZ"): ("helper", "-", 1, None), ("y.qc", "Z::helpY"): ("helper", "-", 2, None),
                      ("y.qc", "Z::gateZ"): ("gate", "-", 3, None), ("y.qc", "Z::gateY"): ("gate", "-", 4, None)}
            # a gate that calls a helper that calls one that calls a registration check is followed; one that calls
            # such a gate is not
            self.assertEqual({("y.qc", "Z::gateZ")}, qore_gates_that_check(listed, {"y.qc": path}))

    def test_getters_are_marked(self):
        # every getter of the list has the marker in its source, and every marker marks a getter of the list: a
        # getter that calls no check is found only by its marker, so one dropped from the list is found
        problems = getter_marker_problems(read_list(), list(sources()))
        self.assertEqual([], problems, "getter markers ('%s' or '%s' on the line above the header of the "
                         "definition or above its doc comment) and getters of %s that do not agree"
                         % (marker_line(".qc"), marker_line(".cpp"), LIST.name))

    def test_getter_markers(self):
        mq = marker_line(".qc")
        mc = marker_line(".cpp")
        with tempfile.TemporaryDirectory() as tmp:
            files = {
                "z.qc": "class Z {\n    %s\n    static *Foo get() {\n        return m;\n    }\n"
                        "    static *Foo other() {\n        return m;\n    }\n    %s\n\n"
                        "    static *Foo far() {\n        return m;\n    }\n    %s\n"
                        "    static *Foo extra() {\n        return m;\n    }\n    %s\n    const X = 1;\n}\n"
                        % (mq, mq, mq, mq),
                "y.qpp": "%s\n//! returns it\n/** doc\n\n    more doc\n*/\nauto y_get() [dom=PROCESS] {\n"
                         "    return QoreValue();\n}\n%s\n//! other\nint y_other() {\n    return 0;\n}\n" % (mc, mq),
                # above a doc comment; below one; above a doc comment that another comment separates from the
                # definition; below one after a blank line; below a doc comment with "/*" in its text; and below
                # comments that are no doc comments, after a string and a comment with "/**" in them
                "w.qc": "class W {\n    %s\n    #! brief\n    /** doc\n\n        more\n    */\n"
                        "    static *Foo a() {\n        return m;\n    }\n    #! brief\n    %s\n"
                        "    static *Foo b() {\n        return m;\n    }\n    %s\n    /** doc */\n    # other\n"
                        "    static *Foo c() {\n        return m;\n    }\n    #! brief\n\n    %s\n"
                        "    static *Foo d() {\n        return m;\n    }\n    /** reads dir/*.qc */\n    %s\n"
                        "    static *Foo e() {\n        return m;\n    }\n    const S = \"/** x\";\n    # tail */\n"
                        "    %s\n    static *Foo f() {\n        return m;\n    }\n    # see /** here\n    /* plain */\n"
                        "    %s\n    static *Foo g() {\n        return m;\n    }\n}\n" % (mq, mq, mq, mq, mq, mq, mq),
                "x.cpp": "class X {\npublic:\n    %s\n    DLLLOCAL QoreValue get() {\n        return v;\n    }\n};\n"
                         "#ifdef FOO\n%s\nQoreValue x_get() {\n    return v;\n}\n#endif\n" % (mc, mc),
            }
            paths = []
            for name, text in files.items():
                path = Path(tmp) / name
                path.write_text(text, encoding="utf-8")
                paths.append((name, path))
            listed = {
                ("z.qc", "Z::get"): ("getter", "handed-out-live:f", 1, "Z"),
                ("z.qc", "Z::other"): ("getter", "handed-out-live:f", 2, "Z"),
                ("z.qc", "Z::far"): ("getter", "handed-out-live:f", 3, "Z"),
                ("y.qpp", "y_get"): ("getter", "handed-out-live:f", 4, "y.qpp"),
                ("w.qc", "W::a"): ("getter", "handed-out-live:f", 7, "W"),
                ("w.qc", "W::b"): ("getter", "handed-out-live:f", 8, "W"),
                ("w.qc", "W::f"): ("getter", "handed-out-live:f", 9, "W"),
                ("w.qc", "W::g"): ("getter", "handed-out-live:f", 10, "W"),
                ("x.cpp", "X::get"): ("getter", "handed-out-live:f", 5, "X"),
                ("x.cpp", "x_get"): ("getter", "handed-out-live:f", 6, "x.cpp"),
            }
            saved = dict(BASES)
            try:
                problems = getter_marker_problems(listed, paths)
            finally:
                BASES.clear()
                BASES.update(saved)
        stray = "a getter marker that is not on the line above the header of a definition or above its doc comment"
        self.assertEqual([
            # a marker that is not on the line above a header: after a blank line, and above a constant
            "z.qc:9: " + stray,
            "z.qc:18: " + stray,
            # a marker in the comment syntax of the other language
            "y.qpp:10: " + stray,
            # a marker between a doc comment and its definition, and above a doc comment that another comment
            # separates from its definition
            "w.qc:12: " + stray,
            "w.qc:16: " + stray,
            # a marker below a doc comment after a blank line, and below a doc comment with "/*" in its text
            "w.qc:24: " + stray,
            "w.qc:29: " + stray,
            # marked, and not a getter of the list
            "z.qc:14: Z::extra is marked as a getter, and the list does not have it as one",
            # getters of the list without the marker
            "line 8: getter w.qc W::b: 0 of its 1 definitions have the marker",
            "line 3: getter z.qc Z::far: 0 of its 1 definitions have the marker",
            "line 2: getter z.qc Z::other: 0 of its 1 definitions have the marker",
        ], problems)

    def test_readers_are_listed(self):
        listed = read_list()
        unlisted = ["%s %s" % k for k in sorted(registry_readers(listed)) if k not in listed]
        self.assertEqual([], unlisted, "public methods of a registry's class that read what its entries change and "
                         "return a value that can hold an object or code, and that %s does not list: list each as a "
                         "getter, or as a reader when it hands out nothing that the registry stores" % LIST.name)

    def test_reader_scan(self):
        code = ("class R {\n    private {\n        static hash<string, Foo> map;\n        static int count;\n    }\n"
                "    static register(string n, Foo f) {\n        SandboxManager::checkProcessWideRegistration(\"x\");\n"
                "        map{n} = f;\n        ++count;\n    }\n    static *Foo get(string n) {\n"
                "        return map{n};\n    }\n    static int size() {\n        return count;\n    }\n"
                "    static auto peek() {\n        return count;\n    }\n    private static Foo getImpl() {\n"
                "        return map.firstValue();\n    }\n    static Bar other() {\n        return new Bar();\n"
                "    }\n}\n")
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "r.qc"
            path.write_text(code, encoding="utf-8")
            listed = {("r.qc", "R::register"): ("entry", "handed-out-live:f", 1, "R")}
            # a public method that returns an object of the registry; also one that may return anything; not one that
            # returns plain data, a private one, or one that reads nothing that an entry changes
            self.assertEqual({("r.qc", "R::get"), ("r.qc", "R::peek")}, registry_readers(listed, {"r.qc": path}))

    def test_kinds_and_classes(self):
        lines = [line.split("#", 1)[0].split() for line in LIST.read_text(encoding="utf-8").split("\n")]
        lines = [line for line in lines if line]
        bad = [" ".join(line) for line in lines if len(line) not in (4, 5) or line[0] not in KINDS
               or not valid_class(line[0], line[1])
               or (len(line) == 5 and line[0] not in REGISTRY_KINDS | {"share"})
               or (line[0] == "share" and len(line) != 5)]
        self.assertEqual([], bad, "lines of %s with an unknown kind, a class that is not valid for it, a registry "
                         "for a kind that has none or a share line without its registry" % LIST.name)
        keys = [(line[2], line[3]) for line in lines if len(line) in (4, 5)]
        self.assertEqual([], sorted({"%s %s" % k for k in keys if keys.count(k) > 1}), "duplicate entries")


if __name__ == "__main__":
    unittest.main()
