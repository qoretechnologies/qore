#!/usr/bin/env python3
"""Every place of the standard modules that replaces environment variables in a text has been looked at

Environment variables are not replaced for restricted code (see ``Util::substitute_env_vars()``).  An object that keeps
a location of its creator and reads it later runs for the code that uses it then: the read is refused for code that a
sandbox governs, unless the creator gave the object the permission (see ``Util::EnvReferenceProof``).  So each place
that reads a location, or replaces the references in a text itself, belongs to one of these kinds, which
``location-reads.txt`` names, with the number of the places for each called function of a file:

* ``call``: the location is given with the call or request that reads it
* ``read``: the location is read while the object is created or set up; an object that a connection creates takes the
  connection's permission with ``EnvReferenceProof::readGranted()``; the object keeps no value of a variable
* ``use``: ``EnvReferenceProof`` gives the values to the code that uses them once; the object keeps the references
* ``value``: the object keeps the values, so other code that has the object can see them; ``VALUES`` has the reason for
  each of these places
* ``permission``: the object keeps the location and reads it with the permission that it took with
  ``EnvReferenceProof::takeGranted()``
* ``document``: the location comes from the content of a document
* ``refused``: the read has no permission and is refused for governed code: the ping of ``RestClient``, which runs only
  when the ``RestClientIo`` module cannot be loaded

A new place fails this test: decide which kind it is, let an object that reads later take the permission, add its rows
to ``qore/security/env-reference-permission.qtest`` and change the line in ``location-reads.txt``.

A member that keeps an ``EnvReferenceProof`` is ``private:internal`` and ``transient``: no other class can take the
proof from the object, and it is not serialized with it.

The check reads names: a function that is called by a name in a string is not seen, nor is a proof in a member of
another type.  A quote in a regular expression of a ``case`` or on several lines is taken for the start of a string.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from collections import Counter
from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[3]
QLIB = ROOT / "qlib"
LIST = Path(__file__).with_name("location-reads.txt")

KINDS = ("call", "read", "use", "value", "permission", "document", "refused")

#: the only places that keep values, with the reason
VALUES = {
    "ConnectionProvider/AbstractConnection.qc":
        "options with keep_env_refs of a connection class that does not replace references when it uses them",
    "ConnectionProvider/ConnectionSchemeCache.qc":
        "options with subst_env_vars and without keep_env_refs: their connection class does not replace references",
    "HttpClientIo/HttpClientIo.qm":
        "a CA file and a CA directory together: the client takes them by their names; only for code that may read the "
        "environment",
}

#: the functions that replace the references in the text that they are given, or read such a location
READS = re.compile(
    r"\b(FileLocationHandler\s*::\s*(?:get|start)\w*|substitute_(?:path_)?env_vars"
    r"|EnvReferenceProof\s*::\s*(?:read(?:File)?Location|useWith)"
    r"|GcpAuth\s*::\s*(?:getAccessToken(?:Info)?|getQuotaProject)|\w+Loader\s*::\s*fromUrl)\s*\(")
#: the modules that define them
DEFINING = ("FileLocationHandler/", "Util.qm", "GcpAuth.qm")
#: comments, the strings of documentation and descriptions, and regular expressions on one line after "=~" or "!~"
SKIPPED = re.compile(r"(?<=[=!]~)\s*(?:s/(?:[^/\\\n]|\\.)*|(?:x|m|tr)?)/(?:[^/\\\n]|\\.)*/"
                     r"|/\*.*?\*/|^\s*#[^\n]*|(?<=\s)#[^\n]*|\"(?:[^\"\\]|\\.)*\"|'(?:[^'\\]|\\.)*'", re.S | re.M)


#: a declaration of a variable or member of the type of the proof
PROOF = re.compile(r"^(?P<indent>\s*)(?P<modifiers>(?:(?:public|private(?::\w+)?|transient|static|const|our|my)\s+)*)"
                   r"\*?(?:Util::)?EnvReferenceProof\s+\w+\s*(?:;|=|\((?!.*\{\s*$))")
#: the start of a block of members, or of a class or hashdecl, whose members are public
BLOCK = re.compile(r"^\s*(?:(?P<access>public|private(?::\w+)?)\s*\{|[\w\s]*\b(?:class|hashdecl)\s)")


def code(text):
    """Returns the source without comments and strings"""
    return SKIPPED.sub(lambda m: "\n" * m.group().count("\n"), text)


def reads(text):
    """Returns the number of the calls of each function in a source"""
    return Counter("".join(m.group(1).split()) for m in READS.finditer(code(text)))


def found():
    """Returns the number of the calls for each file and function of the standard modules"""
    rv = {}
    for path in sorted(QLIB.rglob("*.q[mc]")):
        name = path.relative_to(QLIB).as_posix()
        if name.startswith(DEFINING):
            continue
        for function, count in reads(path.read_text(errors="replace")).items():
            rv[name, function] = count
    return rv


def open_proofs(text):
    """Returns the lines of the members of the proof's type that are not both private:internal and transient"""
    rv = []
    lines = code(text).split("\n")
    for number, line in enumerate(lines):
        match = PROOF.match(line)
        if not match:
            continue
        # the line that opens the block of the declaration: a function has local variables, everything else has members
        indent = len(match.group("indent"))
        opener = next((i for i in reversed(lines[:number]) if i.strip() and len(i) - len(i.lstrip()) < indent), "")
        modifiers = match.group("modifiers").split()
        access = [i for i in modifiers if i.startswith(("public", "private"))]
        block = BLOCK.match(opener)
        if not block and not access:
            continue
        if not access and block.group("access"):
            access = [block.group("access")]
        if access != ["private:internal"] or "transient" not in modifiers:
            rv.append(f"{number + 1}: {line.strip()}")
    return rv


def listed():
    """Returns the listed number for each file and function; the calls of one function can be of several kinds"""
    rv = Counter()
    kinds = {}
    for line in LIST.read_text().splitlines():
        if line and not line.startswith("#"):
            kind, count, name, function = line.split()
            if kind not in KINDS or kind in kinds.setdefault((name, function), []):
                raise ValueError(f"bad line in {LIST.name}: {line}")
            kinds[name, function].append(kind)
            if kind == "value" and (name not in VALUES or function != "substitute_env_vars"):
                raise ValueError(f"the kind \"value\" needs a reason in VALUES: {line}")
            if kind == "read" and function == "substitute_env_vars":
                raise ValueError(f"the replaced text is a value: {line}")
            rv[name, function] += int(count)
    for name in VALUES:
        if "value" not in kinds.get((name, "substitute_env_vars"), []):
            raise ValueError(f"VALUES names a file without a place of the kind \"value\": {name}")
    return rv


class LocationReadsTest(unittest.TestCase):
    maxDiff = None

    def test_every_place_is_listed(self):
        self.assertEqual(listed(), found())

    def test_proofs_are_kept_private(self):
        rv = {}
        for path in sorted(QLIB.rglob("*.q[mc]")):
            if lines := open_proofs(path.read_text(errors="replace")):
                rv[path.relative_to(QLIB).as_posix()] = lines
        self.assertEqual({}, rv)

    def test_open_proofs_are_found(self):
        def member(block, declaration):
            return open_proofs(
                f"public class A {{\n    {block} {{\n        #! doc\n        {declaration}\n    }}\n}}\n")

        good = "transient *EnvReferenceProof p;"
        self.assertEqual([], member("private:internal", good))
        self.assertEqual([], open_proofs("class A {\n    private:internal transient *EnvReferenceProof p;\n}\n"))
        self.assertEqual([], open_proofs("class A {\n    f() {\n        *EnvReferenceProof p = g();\n    }\n}\n"))
        self.assertEqual([], open_proofs("class A {\n    static *EnvReferenceProof make(string t) {\n    }\n}\n"))
        self.assertEqual(["4: *EnvReferenceProof p;"], member("private:internal", "*EnvReferenceProof p;"))
        for block in ("private", "public", "private:hierarchy"):
            self.assertEqual([f"4: {good}"], member(block, good))
        self.assertEqual(["2: transient *Util::EnvReferenceProof p;"],
            open_proofs("public class A {\n    transient *Util::EnvReferenceProof p;\n}\n"))
        self.assertEqual(["2: private transient EnvReferenceProof p();"],
            open_proofs("class A {\n    private transient EnvReferenceProof p();\n}\n"))

    def test_code_is_read_without_comments_and_strings(self):
        self.assertEqual({"substitute_env_vars": 1, "FileLocationHandler::getTextFileFromLocation": 1}, reads(
            "/** substitute_env_vars(a) */\n# substitute_env_vars(b)\nstring s = \"substitute_env_vars(\\\"c\\\")\";\n"
            "s = substitute_env_vars(s); # substitute_env_vars(d)\n"
            "x = FileLocationHandler::getTextFileFromLocation(s);\n"))

    def test_a_quote_in_a_regular_expression_after_an_operator_begins_no_string(self):
        self.assertEqual({"substitute_env_vars": 3}, reads(
            "if (str =~ /[<>\"]/ || a) {\n    s = substitute_env_vars(s);\n}\nt =~ s/\"\\//'/g;\n"
            "t = substitute_env_vars(t);\nif (u !~ /it's/) {\n    u = substitute_env_vars(u);\n}\n"))

    def test_a_call_on_two_lines_is_found(self):
        self.assertEqual({"FileLocationHandler::getTextFileFromLocation": 1, "FooLoader::fromUrl": 1}, reads(
            "x = FileLocationHandler::\n    getTextFileFromLocation\n    (s);\ny = FooLoader\n    ::fromUrl(s);\n"))

    def test_the_location_options_are_all_checked(self):
        # ConnectionSchemeCache names the options one by one where it decides whether to check them
        text = (QLIB / "ConnectionProvider/ConnectionSchemeCache.qc").read_text()
        options = re.search(r"const FileLocationOptions = \{(.*?)\};", text, re.S).group(1)
        check = re.search(r"if \(([^{]*)\) \{\s*ConnectionSchemeCache::checkLocations\(options\);", text).group(1)
        self.assertEqual(re.findall(r'"(\w+)":', options), re.findall(r"\boptions\.(\w+)", check))


if __name__ == "__main__":
    unittest.main()
