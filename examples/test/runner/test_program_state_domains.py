#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""The builtin APIs that reach the code, data or settings of another Program are in the EMBEDDED_LOGIC domain
(qore#9125).

Code restricted with PO_NO_EMBEDDED_LOGIC may not use another Program's code, data or settings.  The builtin APIs
that would let it are tagged with the EMBEDDED_LOGIC functional domain, which the parser and the run-time variant
search refuse to such code.  These checks keep the tagging complete, by construction:

1. the classes whose every method reaches the state of a Program declare the qpp class property
   "method_dom=EMBEDDED_LOGIC", which tags each of their methods unless the method declares
   "[dom_exempt=EMBEDDED_LOGIC: <reason>]"; the methods so exempted are exactly those of EXEMPT below, so that a new
   exemption is reviewed;
2. the debugger classes have EMBEDDED_LOGIC in their class domains, and the classes of rules 1 and 2 declare the qpp
   class property "delete_dom=EMBEDDED_LOGIC", so that such code cannot delete their objects;
3. every qpp function or method of the library and of the binary modules that takes or returns a Program, a
   ProgramControl or an Expression, and every method of a class whose private data is a Program, has the domain (its
   own, its class's or its class's method_dom) or is in EXEMPT or SWEEP_ALLOWED;
4. no public function, and no method of a public class that a subclass can call or override (any method but a
   private:internal one), of a module in qlib/ calls an API of the domain on a Program, a ProgramControl or an
   Expression that its caller gives it (a parameter of such a type or an untyped one, a member of the class or of a base
   class in the module that a subclass can set (any member but a private:internal one) of such a type or untyped, or
   what another such parameter or member of a type that is not scalar leads to: an element p{k} or p[i], a member p.x or
   a method's value p.get(), which a subclass of the value's class can override, directly or through a local of a state
   type, auto or untyped, or through the functions and methods of the same file that it passes it to (a call qualified
   with a class that the scan knows, Class::name(...), is a call of such an API only if the class declares it or
   inherits a class that does: the call is resolved to a method of that class); the value of a
   method of the class or of a base class in the module that a subclass can override (any but a private:internal or
   static one) that returns such a type or an untyped value counts as such a member): code restricted
   from the domain can subclass a public class of the module and set such a member or call such a method, and such code
   would let a caller restricted from the domain reach that API through the module, whose own code is not
   restricted.  This holds whatever domains the module declares, since the declaration of a module relieves only its own
   use of the domain; a function or method that declares the domain itself, and a normal method or constructor of a
   class that inherits a class of the domain (whose objects such a caller cannot create, and which rule 6 keeps the
   modules from giving it), cannot be called by such a caller and do not count; a static method of such a class
   declares the domain itself.  A Program that the caller gives
   so, and that the code stores in a member of a state type, or of a type that can hold one (untyped, auto or object),
   on which its class calls an API of the domain, counts as a use at the assignment.  Values are not followed through
   other files, closures, globals or containers that the code builds and reads back.  A site that must stay is listed in
   PROXY_ALLOWED with the reason why the Program that the caller gives is safe;
5. a module in qlib/ whose code calls an API of the domain on a variable, parameter or member of a Program, a
   ProgramControl or an Expression, or creates an Expression, declares the domain in its module declaration (or is in
   MODULE_DOMAIN_ALLOWED with the reason): a call that is resolved at run time (on a receiver of an optional or
   unknown type, or with an argument of an unknown type) is checked against the restrictions of a sandboxed caller
   less the domains that the module declares, so the module would fail for a caller restricted from the domain; which
   calls are resolved at run time is not checked, so every use counts.  The declaration relieves only the module's
   own Programs: rule 4 refuses a Program that a caller gives whatever the module declares;
6. no public function of a module in qlib/, and no public class of one, gives its caller an object of a class of the
   domain (one that inherits a class of rule 2) that the module creates (new X(...), create_object("X", ...) with the
   class name as a literal, a member or local declared X m(...), or one assigned such a value): through a member that
   a subclass can see (any but a private:internal one) that the class assigns it to, through a function or a method
   that a subclass can call (any but a private:internal one) that returns it in any of its return statements (return
   new X(...), return m for such a member or local, a value that contains one, such as {"d": m} or (m,), or the value
   of a call of a function or method of the same file of any visibility that returns one, followed to a fixed point,
   also through a local assigned that value), through a method that passes it to a method of the class that a subclass
   can override (any but a private:internal, static or final one), through a definition that passes it to a callable
   that its caller gives (a call of a parameter, or call_function() or call_function_args() with one), or through one
   that assigns it to a reference parameter: the class domain is checked when the object is created, and the module's
   code creates it, so a caller restricted from the domain would get a debugger or a ProgramControl, whose methods are
   not checked again.  An object that the caller gives is one that it has already, and does not count; neither does the
   value of a call that is only the receiver of a call, a member access or an index (f().getId()).  A call
   Class::name() is of the method of that class (with another qualifier, a namespace, of the function), and a bare
   name() in a method is of the method of the class or of a base class of the same file that defines one, before a
   function.  A class of the domain (also its static methods), the normal methods and the members of a class whose
   constructors declare the domain (but not its static methods), and a function or method that declares the domain do
   not count (see rule 4), but a definition that gives the value of one of them does, as a caller's missing
   PO_ALLOW_DEBUGGER is not checked through module code and the class domain of an object that the module creates is
   checked against the module.  Not followed: a value that the code stores in a container or a global and reads back
   elsewhere, or in a container that it keeps in a local and returns (auto x = (1, f()); return x;), other files,
   closures, parameters that a definition passes on to another one (a callable or a reference that the caller gives
   and a helper uses), calls through an object (obj.m()) or a call reference, and create_object() with a class name
   that is not a literal.  The definitions that no caller can call (a function that is not public, a method of a class
   that is not public or a private:internal one) count only through the definitions that a caller can call and that
   give their value.  A site that must stay is listed in DOMAIN_OBJECT_ALLOWED with the reason.

Usage: test_program_state_domains.py [-v]
"""

from pathlib import Path
import re
import sys
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_process_wide_registry_inventory as inv  # noqa: E402

ROOT = Path(__file__).resolve().parents[3]

DOMAIN = "EMBEDDED_LOGIC"

#! the classes whose every method has the domain unless it is exempted: {class: qpp file}
METHOD_DOM_CLASSES = {
    "Program": "lib/QC_Program.qpp",
    "Expression": "lib/QC_Expression.qpp",
}

#! the classes that have the domain in their class domains: {class: qpp file}
CLASS_DOM_CLASSES = {
    "ProgramControl": "lib/QC_ProgramControl.qpp",
    "DebugProgram": "lib/QC_DebugProgram.qpp",
    "Breakpoint": "lib/QC_Breakpoint.qpp",
}

#! the methods exempted from the domain: {(class, method, static): reason}; they reach none of the code, data or
#! settings of the Program
EXEMPT = {
    ("Program", "copy", False): "always raises an exception",
    ("Program", "destructor", False): "releases the object",
    ("Program", "getParseOptions", False): "the parse options of the Program",
    ("Program", "getFullParseOptions", False): "the parse options of the Program",
    ("Program", "getParseOptionStringList", False): "the parse options of the Program",
    ("Program", "getScriptDir", False): "script path metadata",
    ("Program", "getScriptName", False): "script path metadata",
    ("Program", "getScriptPath", False): "script path metadata",
    ("Program", "getTimeZone", False): "the time zone of the Program",
    ("Program", "getTempDir", False): "the temporary directory setting (EXTERNAL_INFO)",
    ("Program", "getExecMode", False): "the execution mode of the Program",
    ("Program", "getProgramId", False): "the identity of the Program",
    ("Program", "getThreadList", False): "thread information",
    ("Program", "getThreadCount", False): "thread information",
    ("Program", "getFeatureList", False): "the features of the Program",
    ("Program", "getCapabilityMask", False): "the capabilities of the Program",
    ("Program", "getJitOptimizationLevel", False): "the JIT optimization level",
    ("Program", "getCallerCapabilityMask", True): "the calling code, not a Program object",
    ("Program", "issueModuleCmd", True): "the current Program, not a Program object",
    ("Program", "getCapabilityMask", True): "the current Program, not a Program object",
    ("Program", "hasParseOption", True): "the current Program, not a Program object",
    ("Program", "getFullParseOptions", True): "the current Program, not a Program object",
    ("Program", "getAllDefines", True): "the current Program, not a Program object",
    ("Program", "getJitOptimizationLevel", True): "the current Program, not a Program object",
    ("Program", "setJitOptimizationLevel", True): "the current Program, not a Program object",
    ("Expression", "eval", False): "runs the code that the creator of the expression parsed, as a call reference",
}

#! the qpp functions and methods that the sweep finds that do not need the domain: {(class or None, name): reason}
SWEEP_ALLOWED = {
    ("SandboxManager", "callGoverned"): "runs the code of the caller in the sandbox of the Program, which only narrows "
                                        "what that code may do; reaches none of the code or data of the Program "
                                        "(UNCONTROLLED_API)",
    ("SandboxManager", "callGovernedComposed"): "runs the code of the caller in the sandbox of the Program composed "
                                                "with its own, which only narrows what that code may do; reaches none "
                                                "of the code or data of the Program",
}

#! the public module functions and methods that call an API of the domain on a Program, a ProgramControl or an
#! Expression that the caller gives: {(qlib path, definition, parameter): reason}; the code of each site gives the
#! reason in a comment as well
PROXY_ALLOWED = {
    ("qlib/WebUtil.qm", "StaticTextTemplateBase::checkTemplateSandboxUnchanged", "t"):
        "the Program is the template's own (TextTemplateBase::getProgram()), only read to compare its sandbox manager "
        "with the accepted one: code restricted from the domain cannot create a TextTemplateBase or a subclass of it "
        "(its constructor declares the domain), so a template that it has was given to it",
    ("qlib/QoreModelRegistry/ModelExecutableAdapter.qc", "ModelExecutableAdapter::constructor", "model"):
        "the class calls run() on the model only with arguments, which Program::run() does not take: the module's "
        "strict argument rules refuse the call before it reaches a Program",
    ("qlib/QoreModelRegistry/ModelExecutableAdapter.qc", "ModelExecutableAdapter::predict", "model"):
        "run() is called on the model with an argument, which Program::run() does not take: the module's strict "
        "argument rules refuse the call before it reaches a Program",
    ("qlib/QoreModelRegistry/ModelExecutableAdapter.qc", "ModelExecutableAdapter::run", "model"):
        "run() is called on the model with two arguments, which Program::run() does not take: the module's strict "
        "argument rules refuse the call before it reaches a Program",
}

#! the public classes and methods of the modules that give their caller an object of a class of the domain (rule 6):
#! {(qlib path, class or definition, member or "return"): reason}
DOMAIN_OBJECT_ALLOWED = {}

#! the modules whose code calls an API of the domain without declaring it: {module path: reason}
MODULE_DOMAIN_ALLOWED = {
    "qlib/DebugProgramControl.qm": "a debugger of the Programs that the host registers with it: code restricted from "
                                   "the domain may not inspect or control them through it",
    "qlib/LineCoverage.qm": "a debugger: its Recorder inherits DebugProgram, which code restricted from the domain "
                            "cannot create, and create_recorder(), which creates one for its caller, declares the "
                            "domains of a debugger (rule 6); it calls the APIs of the domain only on the "
                            "ProgramControl objects that the recorder's own caller gives it and of debugger events",
}

#! the types of the objects whose APIs reach the state of a Program
STATE_TYPES = ("Program", "ProgramControl", "Expression")

#! a qpp class declaration: the name and the bracketed properties, which can span lines
QCLASS = re.compile(r"^qclass\s+([A-Za-z_]\w*)(?:<[^>]*>)?\s*\[(.*?)\];", re.M | re.S)

#! the start of a qpp method declaration (at the start of a line): modifiers and return type, class and name
QPP_METHOD = re.compile(r"^(?P<pre>(?:(?:static|abstract|private|public|final|private:internal|synchronized)\s+)*"
                        r"(?:[\w*<>,:\[\]]+(?:<[^\n()]*>)?\s+)?)(?P<cls>[A-Za-z_]\w*)::(?P<name>\w+)\(", re.M)

#! the start of a qpp function declaration (at the start of a line): return type and name
QPP_FUNCTION = re.compile(r"^(?P<pre>[\w*<>,:\[\]]+(?:<[^\n()]*>)?\s+)(?P<name>[a-z_]\w*)\(", re.M)

#! a parameter or return type naming one of the state types (not QoreProgram and the like)
STATE_TYPE = re.compile(r"(?:^|[\s(,*])(?:Qore::)?(%s)(?:\[|\s|$)" % "|".join(STATE_TYPES))


def properties(text):
    """Returns {name: value} for a qpp property list ("a=b; c; d=e")."""
    rv = {}
    for part in text.split(";"):
        part = part.strip()
        if not part:
            continue
        k, _, v = part.partition("=")
        rv[k.strip()] = v.strip()
    return rv


def domains(value):
    """Returns the set of the domains in a qpp domain list."""
    return {d.strip().upper() for d in value.split(",") if d.strip()}


def exempt_domains(value):
    """Returns the set of the domains of a dom_exempt value ("<domains>: <reason>")."""
    return domains(value.split(":", 1)[0])


def close_paren(text, start):
    """Returns the offset after the ")" that closes the "(" before start, or -1."""
    depth, angle, i, n = 1, 0, start, len(text)
    while i < n:
        c = text[i]
        if c == "<":
            angle += 1
        elif c == ">" and angle:
            angle -= 1
        elif c == "(" and not angle:
            depth += 1
        elif c == ")" and not angle:
            depth -= 1
            if not depth:
                return i + 1
        i += 1
    return -1


def declarations(text, path="<text>"):
    """Returns the classes and the declarations of a qpp file.

    Returns ({class: properties}, [decl]); a decl is a dict with the keys path, line, cls (None for a function), name,
    static, params, ret and props.  A declaration is a signature at the start of a line that is followed by an
    optional attribute list and the body ("{") or, for an abstract method, ";"; a call in a code example is not.
    """
    classes = {m.group(1): properties(m.group(2)) for m in QCLASS.finditer(text)}
    decls = []
    for regex, is_method in ((QPP_METHOD, True), (QPP_FUNCTION, False)):
        for m in regex.finditer(text):
            pre = m.group("pre")
            if not is_method and re.match(r"(?:qclass|const|namespace|hashdecl|typedef|return|static|DLLLOCAL|"
                                          r"DLLEXPORT|extern|template|class|struct|enum|using|if|else|case)\b", pre):
                continue
            end = close_paren(text, m.end())
            if end < 0:
                continue
            tail = re.match(r"\s*(?:\[([^\]]*)\])?\s*([{;])", text[end:])
            if not tail or (tail.group(2) == ";" and "abstract" not in pre):
                continue
            # a C++ function: a parameter with a C++ pointer or reference type, or a C++ return type
            params = text[m.end():end - 1]
            if not is_method and (re.search(r"\w\s*[*&]\s*\w", params) or "ExceptionSink" in params
                                  or re.search(r"\b(?:void|QoreValue|bool\s*\*|DLLLOCAL)\b", pre)):
                continue
            decls.append({
                "path": path,
                "line": text.count("\n", 0, m.start()) + 1,
                "cls": m.group("cls") if is_method else None,
                "name": m.group("name"),
                "static": bool(re.search(r"\bstatic\b", pre)),
                "params": params,
                "ret": pre,
                "props": properties(tail.group(1) or ""),
            })
    return classes, decls


def effective_domains(decl, classes):
    """Returns the functional domains of a declaration: its own, its class's and its class's method_dom (less those
    that it is exempted from)."""
    rv = domains(decl["props"].get("dom", ""))
    if decl["cls"]:
        cprops = classes.get(decl["cls"], {})
        rv |= domains(cprops.get("dom", ""))
        rv |= domains(cprops.get("method_dom", "")) - exempt_domains(decl["props"].get("dom_exempt", ""))
    return rv


def qpp_files():
    """Returns the qpp files of the library and of the binary modules."""
    return sorted(ROOT.glob("lib/*.qpp")) + sorted(ROOT.glob("modules/*/src/**/*.qpp"))


def read_qpp(files=None):
    """Returns ({class: properties}, [decl]) for all qpp files."""
    classes, decls = {}, []
    for f in files if files is not None else qpp_files():
        c, d = declarations(f.read_text(encoding="utf-8", errors="replace"), f.relative_to(ROOT).as_posix())
        classes.update(c)
        decls += d
    return classes, decls


def class_problems(classes):
    """Returns the problems of the class declarations of rules 1 and 2."""
    problems = []
    for cls, path in METHOD_DOM_CLASSES.items():
        if cls not in classes:
            problems.append("%s: class %s not found" % (path, cls))
        elif DOMAIN not in domains(classes[cls].get("method_dom", "")):
            problems.append("%s: class %s does not declare method_dom=%s" % (path, cls, DOMAIN))
    for cls, path in CLASS_DOM_CLASSES.items():
        if cls not in classes:
            problems.append("%s: class %s not found" % (path, cls))
        elif DOMAIN not in domains(classes[cls].get("dom", "")):
            problems.append("%s: class %s does not have %s in its class domains" % (path, cls, DOMAIN))
    # the objects of the classes of both rules: code restricted from the domain cannot delete them (rule 2b)
    for cls, path in list(METHOD_DOM_CLASSES.items()) + list(CLASS_DOM_CLASSES.items()):
        if cls in classes and DOMAIN not in domains(classes[cls].get("delete_dom", "")):
            problems.append("%s: class %s does not declare delete_dom=%s" % (path, cls, DOMAIN))
    return problems


def exempt_problems(classes, decls, exempt=None):
    """Returns the problems of the exemptions of rule 1: each exemption must be in EXEMPT and each entry of EXEMPT
    must be an exemption."""
    exempt = EXEMPT if exempt is None else exempt
    found = {}
    for d in decls:
        if d["cls"] and DOMAIN in exempt_domains(d["props"].get("dom_exempt", "")):
            found[(d["cls"], d["name"], d["static"])] = d
    problems = []
    for key, d in sorted(found.items()):
        if key not in exempt:
            problems.append("%s:%d: %s%s::%s() is exempted from %s but is not in the reviewed list (EXEMPT)"
                            % (d["path"], d["line"], "static " if key[2] else "", key[0], key[1], DOMAIN))
    for key in sorted(set(exempt) - set(found)):
        problems.append("EXEMPT lists %s%s::%s(), which is not exempted from %s"
                        % ("static " if key[2] else "", key[0], key[1], DOMAIN))
    return problems


def sweep_problems(classes, decls, exempt=None, allowed=None):
    """Returns the problems of rule 3: each qpp function or method that takes or returns a state type, or that is a
    method of a class whose private data is a Program, must have the domain."""
    exempt = EXEMPT if exempt is None else exempt
    allowed = SWEEP_ALLOWED if allowed is None else allowed
    program_classes = {c for c, p in classes.items() if re.match(r"\s*QoreProgram\s*\*", p.get("arg", ""))}
    problems = []
    for d in decls:
        why = None
        if d["cls"] in program_classes:
            why = "a method of a class whose private data is a Program"
        elif any(STATE_TYPE.search(p.split("=")[0]) for p in d["params"].split(",")):
            why = "takes a Program, a ProgramControl or an Expression"
        elif STATE_TYPE.search(d["ret"]) and d["name"] not in ("constructor",):
            why = "returns a Program, a ProgramControl or an Expression"
        if not why or DOMAIN in effective_domains(d, classes):
            continue
        if (d["cls"], d["name"], d["static"]) in exempt or (d["cls"], d["name"]) in allowed:
            continue
        problems.append("%s:%d: %s%s() %s but does not have the %s domain" % (d["path"], d["line"],
                        (d["cls"] + "::") if d["cls"] else "", d["name"], why, DOMAIN))
    return problems


def tagged_methods(classes, decls):
    """Returns {state type: names of its methods that have the domain}."""
    rv = {t: set() for t in STATE_TYPES}
    for d in decls:
        if d["cls"] in rv and d["name"] not in ("constructor", "destructor", "copy") \
                and DOMAIN in effective_domains(d, classes):
            rv[d["cls"]].add(d["name"])
    return rv


def argument_api_classes(classes, decls):
    """Returns {name: {class}} for the functions and methods of argument_apis(): the classes that declare a method of
    that name of the domain that takes a Program, a ProgramControl or an Expression (None for a function)."""
    rv = {}
    for d in decls:
        if d["name"] not in ("constructor", "copy", "destructor") and DOMAIN in effective_domains(d, classes) \
                and any(STATE_TYPE.search(p.split("=")[0]) for p in d["params"].split(",")):
            rv.setdefault(d["name"], set()).add(d["cls"])
    return rv


def argument_apis(classes, decls):
    """Returns the names of the functions and methods of the domain that take a Program, a ProgramControl or an
    Expression as an argument (also those of the binary modules, such as the reflection APIs)."""
    return {d["name"] for d in decls if d["name"] not in ("constructor", "copy", "destructor")
            and DOMAIN in effective_domains(d, classes)
            and any(STATE_TYPE.search(p.split("=")[0]) for p in d["params"].split(","))}


# ---- rule 4: the public functions and methods of the modules in qlib/ ----

#! the classes of the domain, whose subclasses' methods have it
DOMAIN_CLASSES = set(CLASS_DOM_CLASSES)

#! the parameter types of a value that can be one of the state types
UNTYPED = {"", "auto", "*auto", "object", "*object"}


def split_top(text, sep=","):
    """Splits text at the separators that are not in parentheses, brackets, braces or angle brackets."""
    parts, depth, cur = [], 0, []
    for c in text:
        if c in "([{<":
            depth += 1
        elif c in ")]}>":
            depth -= 1
        if c == sep and not depth:
            parts.append("".join(cur))
            cur = []
        else:
            cur.append(c)
    parts.append("".join(cur))
    return [p for p in (x.strip() for x in parts) if p]


def state_params(params):
    """Returns {name: type} for the parameters that can hold a state type that the caller gives: a parameter of a
    state type (the type without "*" and "Qore::"), or an untyped one (type "")."""
    rv = {}
    for p in split_top(params):
        p = p.split("=", 1)[0].strip()
        if p == "...":
            continue
        words = p.split()
        name = words[-1].lstrip("$")
        ptype = " ".join(words[:-1]).replace("Qore::", "")
        if ptype.lstrip("*") in STATE_TYPES:
            rv[name] = ptype.lstrip("*")
        elif ptype in UNTYPED:
            rv[name] = ""
    return rv


def header_before(code, start):
    """Returns the header of the definition whose body starts at start: the code back to the ";", "{" or "}" before it
    that is not in parentheses."""
    depth = 0
    i = start - 1
    while i >= 0:
        c = code[i]
        if c in ")]":
            depth += 1
        elif c in "([":
            depth -= 1
        elif c in ";{}" and depth <= 0:
            break
        i -= 1
    return code[i + 1:start]


def params_of(header):
    """Returns the parameter list of a definition header (the text in the parentheses before the body)."""
    h = re.sub(r"\[[^\[\]]*\]\s*$", "", header.strip()).strip()
    # a constructor's base class arguments: the header ends at the ")" before the ":"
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
        return ""
    depth = 0
    for k in range(len(h) - 1, -1, -1):
        if h[k] == ")":
            depth += 1
        elif h[k] == "(":
            depth -= 1
            if not depth:
                return h[k + 1:-1]
    return ""


def all_params(params):
    """Returns the names of all parameters of a parameter list, in order."""
    rv = []
    for p in split_top(params):
        p = p.split("=", 1)[0].strip()
        if p != "...":
            rv.append(p.split()[-1].lstrip("$"))
    return rv


#! a call of a function or method in the same file: name(...), Class::name(...), self.name(...), $.name(...); the
#! groups are the last qualifier (the class or namespace before the name, if any) and the name
CALL = re.compile(r"(?:(?<=\bself\.)|(?<=\$\.)|(?<![\w.$]))(?:(?:\w+::)*(\w+)::)?(\w+)\s*\(")


def qualified_elsewhere(qualifier, name, tagged, class_bases):
    """True if a call qualifier::name(...) is not a call of the API of the domain of that name that takes a state type
    (see argument_api_classes()): the qualifier is a class that the scan knows (a class of the modules or of the
    library) that neither declares such an API of that name nor inherits a class that does, so the call is resolved
    to a method of that class (such as AbstractDataProviderType::get(), which is not PluginRegistry::get()).  A call
    without a qualifier, or with one that is not a known class (a namespace, such as Qore::), counts."""
    declaring = tagged.get("arg_classes", {}).get(name)
    if not qualifier or declaring is None:
        return False
    known = set(class_bases or ()) | tagged.get("qpp_classes", set())
    if qualifier not in known or qualifier in declaring:
        return False
    saved = inv.BASES
    inv.BASES = class_bases or {}
    try:
        return not inv.inherits(qualifier, declaring)
    finally:
        inv.BASES = saved


def definition_uses(code, start, end, header, tagged, member_names=None, member_carriers=None, member_getters=None,
                    class_bases=None):
    """Returns (params, names, uses, passes) for the definition whose body is code[start:end].

    params lists the names of its parameters in order; names maps each variable that can hold a state type that the
    caller gives (a parameter, or a local variable assigned from one) to its type; uses lists (offset, variable, use)
    for each call of a tagged method or construction of an Expression on one; passes lists (offset, variable, callee,
    position) for each call that passes one as an argument.  member_names and member_carriers are the members of the
    class of a method that a subclass can set (see class_visible_members()), which count as its parameters do; a
    parameter or a local variable of the same name hides a member.  member_getters are the methods of the class that a
    subclass can override and that return a state type or an untyped value ({method: type}, "" for an untyped one;
    see class_visible_getters()): the value of a call of one on the object (name(...), self.name(...)) counts as such a
    member, as a subclass can override the method to return the Program of its caller.  class_bases ({class: {base}},
    of all the files that the scan reads) gives the classes of the modules for the qualifier of a call (see
    qualified_elsewhere()).
    """
    params = all_params(params_of(header))
    names = state_params(params_of(header))
    # the other parameters, which can lead to a Program that the caller gives (an element of a container, a member of
    # an object or what a method of an object returns)
    carriers = carrier_params(params_of(header)) - set(names)
    # a member is referred to with or without "self." or "$." (removed with the offsets kept)
    body = re.sub(r"(?:\bself\.|\$\.)(?=\w)", lambda m: " " * len(m.group(0)), code[start:end])
    # the value of a call of a getter that a subclass can override: the call is replaced by a name of the same length
    # (the getter's name padded with "_"), which counts as a member of the getter's type
    getter_values = {}
    if member_getters:
        def getter_value(m):
            token = m.group(1) + "_" * (len(m.group(0)) - len(m.group(1)))
            getter_values[token] = member_getters[m.group(1)]
            return token
        body = re.sub(r"(?<![\w.$:])(%s)\s*\([^;()]*\)" % "|".join(map(re.escape, sorted(member_getters))),
                      getter_value, body)
        member_names = dict(member_names or {})
        member_names.update(getter_values)
    if member_names or member_carriers:
        hidden = set(params) | set(re.findall(r"(?:%s)\s+(\w+)\s*[=;]" % VALUE_TYPE, body))
        for k, v in (member_names or {}).items():
            if k not in hidden:
                names.setdefault(k, v)
        carriers |= {k for k in (member_carriers or ()) if k not in hidden and k not in names}
    if not names and not carriers:
        return params, names, [], []
    # the local variables that a parameter, or what one leads to, is assigned to
    changed = True
    while changed:
        changed = False
        roots = sorted(set(names) | carriers)
        for m in re.finditer(r"(?:(%s)\s+|(?<![\w.$:]))(\w+)\s*=(?!=)\s*\$?(%s)\b(\s*[.\[{])?"
                             % (VALUE_TYPE, "|".join(map(re.escape, roots))), body):
            decl, var, src, chain = m.group(1), m.group(2), m.group(3), m.group(4)
            if var in names or var in carriers:
                continue
            dtype = (decl or "").replace("Qore::", "").lstrip("*")
            if dtype in STATE_TYPES:
                names[var] = dtype
            elif not chain and src in names and dtype in UNTYPED | {""}:
                names[var] = names[src]
            elif chain and dtype in UNTYPED | {""}:
                # what a parameter leads to, of a type that is not known: it can be a Program
                names[var] = ""
            elif dtype not in SCALAR_TYPES:
                carriers.add(var)
            else:
                continue
            changed = True
    uses = []
    # a call of a tagged method on what a parameter leads to: p{k}.m(), p[i].m(), p.x.m(), p.get().m()
    roots = sorted(set(names) | carriers)
    if roots:
        alt = "|".join(map(re.escape, sorted(set().union(*(v for k, v in tagged.items() if k in STATE_TYPES)))))
        if alt:
            for m in re.finditer(r"(?<![\w.$])\$?(%s)"
                                 r"((?:\s*(?:\{[^;{}]*\}|\[[^;\[\]]*\]|\.\s*\w+(?:\s*\([^;()]*\))?))+)"
                                 r"\s*\.\s*(%s)\s*\(" % ("|".join(map(re.escape, roots)), alt), body):
                uses.append((m.start(), m.group(1), m.group(3)))
    for var, vtype in names.items():
        methods = set().union(*(v for k, v in tagged.items() if k in STATE_TYPES)) if not vtype \
            else tagged.get(vtype, set())
        if methods:
            uses += [(m.start(), var, m.group(1))
                     for m in re.finditer(r"(?<![\w.$])%s\s*\.\s*(%s)\s*\(" % (re.escape(var),
                                          "|".join(map(re.escape, sorted(methods)))), body)]
    # the construction of an Expression (new Expression(...) or a declaration Expression e(...)) on a Program that the
    # caller gives, or on what a parameter or a member leads to
    for m in re.finditer(r"(?:\bnew\s+(?:Qore::)?Expression|(?<![\w.:$])(?:Qore::)?Expression\s+\w+)\s*\(", body):
        args = split_top(inv.arguments(body, m.end() - 1))
        first = args[0].strip() if args else ""
        plain = re.fullmatch(r"\$?(\w+)", first)
        chain = re.match(r"\$?(\w+)\s*[.\[{]", first)
        if plain and names.get(plain.group(1)) in ("", "Program"):
            uses.append((m.start(), plain.group(1), "new Expression"))
        elif chain and (chain.group(1) in names or chain.group(1) in carriers):
            uses.append((m.start(), chain.group(1), "new Expression"))
    passes = []
    for m in CALL.finditer(body):
        qualifier, callee = m.group(1), m.group(2)
        if callee in inv.KEYWORDS:
            continue
        for pos, arg in enumerate(split_top(inv.arguments(body, m.end() - 1))):
            # a parameter, or what one leads to (an element, a member, a method's value)
            root = re.match(r"\$?(\w+)\s*[.\[{]", arg)
            if root and root.group(1) in (set(names) | carriers):
                arg = root.group(1)
            if arg in names or arg in carriers:
                passes.append((m.start(), arg, callee, pos))
                # an API of the domain that takes a Program, a ProgramControl or an Expression as an argument (the
                # other variants of such an API take other types, so only a value that can be a Program counts); a
                # call qualified with a class that has no such API calls a method of that class
                if arg in names and callee in tagged.get("args", ()) \
                        and not qualified_elsewhere(qualifier, callee, tagged, class_bases):
                    uses.append((m.start(), arg, "arg:" + callee))
    # the value of a getter is reported as its call
    if getter_values:
        label = {k: k.rstrip("_") + "()" for k in getter_values}
        uses = [(o, label.get(v, v), u) for o, v, u in uses]
        passes = [(o, label.get(v, v), c, pos) for o, v, c, pos in passes]
    return params, names, uses, passes


#! a member (or variable) declared with a state type: the type and the name
STATE_MEMBER = re.compile(r"(?<![\w.:$])\*?(?:Qore::)?(%s)\s+(\w+)\s*[;=]" % "|".join(STATE_TYPES))


def carrier_params(params):
    """Returns the names of the parameters of a parameter list whose type is not a scalar type (they can hold or lead
    to a Program: an untyped parameter, a container or an object)."""
    rv = set()
    for p in split_top(params):
        p = p.split("=", 1)[0].strip()
        if p == "...":
            continue
        words = p.split()
        ptype = " ".join(words[:-1]).replace("Qore::", "").lstrip("*")
        if ptype not in SCALAR_TYPES:
            rv.add(words[-1].lstrip("$"))
    return rv


def hash_params(params):
    """Returns the names of the parameters of a parameter list that are hashes (typed or not)."""
    rv = set()
    for p in split_top(params):
        p = p.split("=", 1)[0].strip()
        if p == "...":
            continue
        words = p.split()
        ptype = " ".join(words[:-1]).replace("Qore::", "").lstrip("*")
        if ptype == "hash" or ptype.startswith("hash<"):
            rv.add(words[-1].lstrip("$"))
    return rv


#! a class definition: its name, up to the "{" of its body
CLASS_DEF = re.compile(r"(?<![\w.:$])class\s+(\w+)\b[^{;]*\{")

#! the access of a block of member declarations that a subclass cannot see
INTERNAL_BLOCK = re.compile(r"private\s*:\s*internal")


def visible_members(code):
    """Returns {class: (names, carriers)} for the classes defined in code: names maps the members that a subclass can
    set (those of the public and private blocks, not of the private:internal ones) that can hold a state type to the
    type ("" for an untyped one), and carriers lists those of the other types that are not scalar, which can lead to
    one."""
    rv = {}
    for cm in CLASS_DEF.finditer(code):
        start = cm.end() - 1
        end = close_brace(code, start)
        names, carriers = {}, set()
        depth = 0
        k = start + 1
        while k < end:
            c = code[k]
            if c == "{":
                if depth == 0:
                    head = code[max(start + 1, code.rfind(";", start + 1, k) + 1, code.rfind("}", start + 1, k) + 1):k]
                    bm = MEMBER_BLOCK.search(head + "{")
                    if bm and not INTERNAL_BLOCK.search(head):
                        bend = close_brace(code, k)
                        for decl in split_top(code[k + 1:bend], ";"):
                            decl = decl.split("=", 1)[0].strip()
                            words = decl.split()
                            if words and words[0] == "static":
                                words = words[1:]
                            if not words or not re.fullmatch(r"\$?\w+", words[-1]):
                                continue
                            name = words[-1].lstrip("$")
                            mtype = " ".join(words[:-1]).replace("Qore::", "")
                            if mtype.lstrip("*") in STATE_TYPES:
                                names[name] = mtype.lstrip("*")
                            elif mtype in UNTYPED:
                                names[name] = ""
                            elif mtype.lstrip("*") not in SCALAR_TYPES:
                                carriers.add(name)
                        k = bend + 1
                        continue
                depth += 1
            elif c == "}":
                depth -= 1
            k += 1
        rv.setdefault(cm.group(1), ({}, set()))
        rv[cm.group(1)][0].update(names)
        rv[cm.group(1)][1].update(carriers)
    return rv


def class_visible_members(cls, members, bases):
    """Returns (names, carriers) of the members that a subclass of cls can set, its own and those of its base classes
    that the scan has read (members: see visible_members(); bases: {class: {base}})."""
    names, carriers = {}, set()
    seen = set()
    todo = [cls]
    while todo:
        c = todo.pop()
        if c in seen:
            continue
        seen.add(c)
        n, cr = members.get(c, ({}, set()))
        for k, v in n.items():
            names.setdefault(k, v)
        carriers |= cr
        todo += [b.split("::")[-1] for b in bases.get(c, ())]
    return names, carriers - set(names)


#! the modifiers of a method definition before its return type
MODIFIERS = {"public", "private", "static", "abstract", "final", "synchronized", "deprecated", "internal",
             "hierarchy", "private:internal", "private:hierarchy"}


def return_type(header, name):
    """Returns the return type of the definition of name in its header ("" if it has none), without "*" and the
    namespace path."""
    m = re.search(r"(?:^|[\s;{}])([\w:*<>,]+(?:<[^()]*>)?)\s+%s\s*\(" % re.escape(name), header)
    if not m or m.group(1) in MODIFIERS or m.group(1).rstrip(":") in MODIFIERS:
        return ""
    return re.sub(r"<.*$", "", m.group(1)).lstrip("*").split("::")[-1]


#! an abstract method declaration: the header and the name
ABSTRACT_METHOD = re.compile(r"(?<![\w.:$])abstract\s+[^;{}()]*?(\w+)\s*\([^;{}]*\)\s*;")


def visible_getters(code):
    """Returns {class: {method: type}} for the methods of the classes defined in code that a subclass can override (any
    but a private:internal or a static one, also an abstract one) and that return a state type, or an untyped value
    (type "": without a return type, auto or object)."""
    rv = {}
    found = []
    for start, end, name in inv.definitions_in(code, {}):
        if "::" in name:
            found.append((name.split("::")[0], name.split("::")[-1], header_before(code, start)))
    for cm in CLASS_DEF.finditer(code):
        end = close_brace(code, cm.end() - 1)
        for m in ABSTRACT_METHOD.finditer(code, cm.end(), end):
            found.append((cm.group(1), m.group(1), m.group(0)))
    for cls, meth, header in found:
        if meth in ("constructor", "destructor", "copy") or INTERNAL_BLOCK.search(header) \
                or re.search(r"\bstatic\b", header):
            continue
        rtype = return_type(header, meth)
        if rtype in STATE_TYPES:
            rv.setdefault(cls, {})[meth] = rtype
        elif rtype in ("", "auto", "object"):
            rv.setdefault(cls, {})[meth] = ""
    return rv


def class_visible_getters(cls, getters, bases):
    """Returns {method: type} of the getters that a subclass of cls can override (see visible_getters()), its own and
    those of its base classes that the scan has read."""
    rv = {}
    seen = set()
    todo = [cls]
    while todo:
        c = todo.pop()
        if c in seen:
            continue
        seen.add(c)
        for k, v in getters.get(c, {}).items():
            rv.setdefault(k, v)
        todo += [b.split("::")[-1] for b in bases.get(c, ())]
    return rv


#! the bracketed properties of a definition header, before a base class constructor list
HEADER_ATTRS = re.compile(r"\[([^\[\]]*)\]\s*(?::(?!:)[^{]*)?$")


def header_declares_domain(header):
    """True if a definition header declares the domain."""
    attrs = HEADER_ATTRS.search(header.strip())
    return bool(attrs) and DOMAIN in domains(properties(attrs.group(1)).get("dom", ""))


def ctor_domain_classes(code):
    """Returns the classes defined in code that have constructors and whose every constructor declares the domain:
    code restricted from the domain cannot create an object of such a class or of a subclass."""
    ctors = {}
    for cm in CLASS_DEF.finditer(code):
        end = close_brace(code, cm.end() - 1)
        for m in re.finditer(r"(?<![\w.:$])constructor\s*\(", code[cm.end():end]):
            # the header: to the "{" of the body that is not in parentheses
            k = cm.end() + m.start()
            depth = 0
            while k < end and not (code[k] == "{" and depth == 0):
                if code[k] in "([":
                    depth += 1
                elif code[k] in ")]":
                    depth -= 1
                k += 1
            ctors.setdefault(cm.group(1), []).append(header_declares_domain(code[cm.end() + m.start():k]))
    return {cls for cls, decl in ctors.items() if all(decl)}


#! the start of a block of member declarations
MEMBER_BLOCK = re.compile(r"(?<![\w.:$])(?:public|private(?:\s*:\s*(?:internal|hierarchy))?)\s*\{")


def untyped_members(code):
    """Returns the names of the members declared in the member blocks of code without a type or with a type that can
    hold any of the state types (auto, object)."""
    rv = set()
    for m in MEMBER_BLOCK.finditer(code):
        end = close_brace(code, m.end() - 1)
        for decl in split_top(code[m.end():end], ";"):
            decl = decl.split("=", 1)[0].strip()
            words = decl.split()
            if not words or words[0] == "static" or not re.fullmatch(r"\$?\w+", words[-1]):
                continue
            if " ".join(words[:-1]) in UNTYPED:
                rv.add(words[-1].lstrip("$"))
    return rv


def close_brace(code, start):
    """Returns the offset of the "}" that closes the "{" at start (the end of code if there is none)."""
    depth = 0
    for k in range(start, len(code)):
        if code[k] == "{":
            depth += 1
        elif code[k] == "}":
            depth -= 1
            if not depth:
                return k
    return len(code)


def member_uses(code, defs, tagged):
    """Returns {class: {member: method}} for the members of a state type, or of a type that can hold one (untyped,
    auto or object), on which a definition of the class calls an API of the domain (the first such method found)."""
    types = {}
    for m in STATE_MEMBER.finditer(code):
        types.setdefault(m.group(2), set()).add(m.group(1))
    # a member that can hold any of the state types ("")
    for name in untyped_members(code):
        types.setdefault(name, set()).add("")
    any_state = set().union(*(v for k, v in tagged.items() if k in STATE_TYPES))
    rv = {}
    for start, end, name in defs:
        if "::" not in name:
            continue
        cls = name.split("::")[0]
        body = code[start:end]
        for var, vtypes in types.items():
            methods = set().union(*(any_state if not t else tagged.get(t, set()) for t in vtypes))
            if not methods:
                continue
            m = re.search(r"(?:(?<=\bself\.)|(?<=\$\.)|(?<![\w.$]))%s\s*\.\s*(%s)\s*\(" % (re.escape(var),
                          "|".join(map(re.escape, sorted(methods)))), body)
            if m:
                rv.setdefault(cls, {}).setdefault(var, m.group(1))
    return rv


def stored_sites(body, cls_members, names, hparams):
    """Returns [(offset, source, use)] for each assignment in body of a variable that can hold a state type that the
    caller gives (names), or of an element, a member or a method's value of another parameter (hparams), to a member
    of cls_members ({member: method})."""
    # the variables (and members) that a hash parameter is assigned to
    hparams = set(hparams)
    changed = bool(hparams)
    while changed:
        changed = False
        for m in re.finditer(r"(?:(?<=\bself\.)|(?<=\$\.)|(?<![\w.$]))(\w+)\s*=(?!=)\s*\$?(%s)\b(?!\s*[.{(\[])"
                             % "|".join(map(re.escape, sorted(hparams))), body):
            if m.group(1) not in hparams:
                hparams.add(m.group(1))
                changed = True
    rv = []
    for member, method in cls_members.items():
        for m in re.finditer(r"(?:(?<=\bself\.)|(?<=\$\.)|(?<![\w.$]))%s\s*=(?!=)\s*([\w$]+)\s*([.{\[])?"
                             % re.escape(member), body):
            src = m.group(1).lstrip("$")
            if (src in names and not m.group(2)) or (src in hparams and m.group(2)):
                rv.append((m.start(), src, "stores it in member %s, on which its class calls %s()" % (member,
                                                                                                    method)))
    return rv


#! a type in a declaration
VALUE_TYPE = r"\*?(?:Qore::)?[A-Za-z_][\w:]*(?:<[^<>;=()]*(?:<[^<>;=()]*>)?[^<>;=()]*>)?"

#! the types that cannot hold or lead to a Program
SCALAR_TYPES = {"string", "int", "bool", "float", "number", "date", "binary", "softint", "softstring", "softbool",
                "softfloat", "softnumber", "softdate"}


def proxy_sites(code, path, tagged, bases=None, members=None, ctor_classes=None, getters=None):
    """Returns the proxy sites of a Qore source file (without comments and strings): [(path, line, definition,
    parameter, use)], for each call of a method in tagged, or construction of an Expression, on a parameter of a
    public function or method that can hold a state type that the caller gives, or on a local variable assigned from
    one, and for each call that passes one to a function or method of the file that does so with that argument (by
    the name of the callee, through any number of calls).  A method of a public class that a subclass can call or
    override counts as public, and the members that a subclass can set (members: see visible_members(), of all the
    files that the scan reads; those of code if not given) count as its parameters, as do the values of its methods
    that a subclass can override (getters: see visible_getters(), of all the files; those of code if not given)."""
    bases = inv.BASES if bases is None else bases
    members = visible_members(code) if members is None else members
    getters = visible_getters(code) if getters is None else getters
    ctor_classes = ctor_domain_classes(code) if ctor_classes is None else ctor_classes
    public_classes = set(re.findall(r"\bpublic\s+(?:(?:abstract|final)\s+)*class\s+(\w+)", code))
    local_bases = {}
    defs = []
    spans = inv.definitions_in(code, local_bases)
    all_bases_early = {k: set(v) for k, v in bases.items()}
    for k, v in local_bases.items():
        all_bases_early.setdefault(k, set()).update(v)
    for start, end, name in spans:
        header = header_before(code, start)
        mnames, mcarriers, mgetters = {}, set(), {}
        if "::" in name and not re.search(r"\bstatic\b", header):
            mnames, mcarriers = class_visible_members(name.split("::")[0], members, all_bases_early)
            mgetters = class_visible_getters(name.split("::")[0], getters, all_bases_early)
        defs.append((start, name, header) + definition_uses(code, start, end, header, tagged, mnames, mcarriers,
                                                            mgetters, all_bases_early))
    members = member_uses(code, spans, tagged)
    ends = {start: end for start, end, _ in spans}
    all_bases = dict(bases)
    for k, v in local_bases.items():
        all_bases.setdefault(k, set()).update(v)

    # {callee name: {position}}: the arguments that a definition of that name (in any class) uses as above
    unsafe = {}
    changed = True
    while changed:
        changed = False
        for start, name, header, params, names, uses, passes in defs:
            short = name.split("::")[-1]
            bad = {v for _, v, _ in uses} | {v for _, v, callee, pos in passes if pos in unsafe.get(callee, ())}
            for pos, pname in enumerate(params):
                if pname in bad and pos not in unsafe.setdefault(short, set()):
                    unsafe[short].add(pos)
                    changed = True

    rv = []
    for start, name, header, params, names, uses, passes in defs:
        stored = []
        if "::" in name and name.split("::")[0] in members:
            stored = stored_sites(code[start:ends[start]], members[name.split("::")[0]],
                                  names or state_params(params_of(header)),
                                  carrier_params(params_of(header)) - set(state_params(params_of(header))))
        if not names and not stored and not uses and not passes:
            continue
        if "::" in name:
            cls = name.split("::")[0]
            # a subclass can call or override every method but a private:internal one
            if cls not in public_classes or INTERNAL_BLOCK.search(header):
                continue
            # the class domain refuses a caller restricted from the domain an object of the class and a subclass
            # that it creates, and rule 6 keeps the modules from giving it one that they create, and so its normal
            # methods and those that only a subclass can call do not count; a public static method has no
            # object, so it declares the domain itself.  Such a caller cannot create an object of a class whose
            # constructors declare the domain (or of a subclass), so its normal methods do not count either, but it
            # can define a subclass, whose static methods can call the static methods of the class
            static = re.search(r"\bstatic\b", header)
            saved = inv.BASES
            inv.BASES = all_bases
            try:
                if inv.inherits(cls, DOMAIN_CLASSES) and (not static or re.search(r"\bprivate\b", header)):
                    continue
                if not static and inv.inherits(cls, ctor_classes):
                    continue
            finally:
                inv.BASES = saved
        elif not (re.search(r"\bpublic\b", header) and re.search(r"\bsub\b", header)):
            continue
        if header_declares_domain(header):
            continue
        sites = list(uses) + stored + [(off, var, "passes it to %s()" % callee) for off, var, callee, pos in passes
                                       if pos in unsafe.get(callee, ())]
        for off, param, use in sorted(sites):
            rv.append((path, code.count("\n", 0, start + off) + 1, name, param, use))
    return rv


def qore_sources():
    """Returns the Qore sources of the modules in qlib/ and in the binary modules (not their tests)."""
    files = sorted(ROOT.glob("qlib/**/*.qm")) + sorted(ROOT.glob("qlib/**/*.qc"))
    files += sorted(p for p in ROOT.glob("modules/*/**/*.q[mc]") if "/test/" not in p.as_posix())
    return files


def proxy_problems(tagged, allowed=None):
    """Returns the problems of rule 4 for the Qore sources of the modules."""
    allowed = PROXY_ALLOWED if allowed is None else allowed
    files = qore_sources()
    codes = {}
    bases = {}
    for f in files:
        code = inv.strip(f.read_text(encoding="utf-8", errors="replace"), True)
        codes[f] = code
        inv.definitions_in(code, bases)
    members = {}
    getters = {}
    ctor_classes = set()
    for code in codes.values():
        ctor_classes |= ctor_domain_classes(code)
        for k, v in visible_members(code).items():
            members.setdefault(k, ({}, set()))
            members[k][0].update(v[0])
            members[k][1].update(v[1])
        for k, v in visible_getters(code).items():
            getters.setdefault(k, {}).update(v)
    problems = []
    found = set()
    for f, code in codes.items():
        rel = f.relative_to(ROOT).as_posix()
        for path, line, name, param, use in proxy_sites(code, rel, tagged, bases, members, ctor_classes, getters):
            key = (path, name, param)
            found.add(key)
            if key in allowed:
                continue
            if use.startswith("passes ") or use.startswith("stores "):
                what = use
            elif use.startswith("arg:"):
                what = "passes it to %s()" % use[4:]
            else:
                what = "calls %s() on it" % use
            problems.append("%s:%d: %s() takes '%s' from its caller (a parameter, or a member that a subclass can "
                            "set) and %s, an API of the %s domain, so a caller restricted from the domain could use "
                            "the API through the module (whatever domains the module declares); declare the domain "
                            "on %s(), make the method or the member private:internal, or list the site in "
                            "PROXY_ALLOWED with the reason" % (path, line, name, param, what, DOMAIN, name))
    for key in sorted(set(allowed) - found):
        problems.append("PROXY_ALLOWED lists %s %s(%s), which the scan no longer finds" % key)
    return problems


#! a create_object() call with a literal class name (in the code before strings are blanked)
CREATE_OBJECT = re.compile(r'\bcreate_object[ \t]*\([ \t]*"((?:\w+::)*\w+)"[ \t]*,?')


def rule6_code(text):
    """Returns a Qore source text without comments and strings for rule 6: a create_object() call with a literal class
    name is first rewritten as "new X(", padded to the same length, so that it counts as a creation."""
    return inv.strip(CREATE_OBJECT.sub(lambda m: ("new %s(" % m.group(1)).ljust(len(m.group(0))), text), True)


#! a call of a function or a method (also with a class or namespace): name(...), Class::name(...)
CALLEE = re.compile(r"(?<![\w.$:])((?:\w+::)*\w+)\s*\(")


def domain_object_sites(code, path, bases, ctor_classes):
    """Returns the sites of rule 6 in a Qore source file (without comments and strings; see rule6_code()): [(path,
    line, class or definition, the member, "return", "arg:<method>", "callback:<param>" or "ref:<param>", what)] for
    each member that a subclass of a public class can see that holds an object of a class of the domain that the
    module creates, each public function and each method of such a class that a subclass can call that returns one
    (also inside a value, or as the value of a call of a definition of the file that returns one), that passes one to
    a callable that its caller gives or assigns one to a reference parameter, and each such method that passes one to
    a method of the class that a subclass can override.

    bases: {class: {base}} of all the files that the scan reads; ctor_classes: the classes whose constructors declare
    the domain (see ctor_domain_classes()), of all the files."""
    saved = inv.BASES
    inv.BASES = bases
    try:
        def domain_class(name):
            name = name.lstrip("*").split("::")[-1]
            return bool(name) and inv.inherits(name, DOMAIN_CLASSES)

        def created_in(body):
            """{name: class} of the names that the body assigns a new object of a class of the domain, or declares
            with a constructor call"""
            rv = {}
            for m in re.finditer(r"(?:(?<=\bself\.)|(?<=\$\.)|(?<![\w.$]))(\w+)\s*=(?!=)\s*new\s+([\w:]+)\s*\(", body):
                if domain_class(m.group(2)):
                    rv.setdefault(m.group(1), m.group(2).split("::")[-1])
            # a member or local declared with a constructor call: X m(...);
            for m in re.finditer(r"(?<![\w.:$])\*?([\w:]+)\s+(\w+)\s*\([^;{}]*\)\s*;", body):
                if domain_class(m.group(1)) and m.group(1) not in ("return", "new"):
                    rv.setdefault(m.group(2), m.group(1).split("::")[-1])
            return rv

        def holds(expr, created):
            """the class of a domain object that the expression is or contains: a new object of a class of the domain
            or a name in created (not the receiver of a call, member access or index)"""
            n = re.search(r"\bnew\s+([\w:]+)\s*\(", expr)
            if n and domain_class(n.group(1)):
                return n.group(1).split("::")[-1]
            for m in re.finditer(r"(?<![\w.$:])(\w+)\b(?!\s*(?:[.(\[{]|::))", expr):
                if m.group(1) in created:
                    return created[m.group(1)]
            return None

        public_classes = set(re.findall(r"\bpublic\s+(?:(?:abstract|final)\s+)*class\s+(\w+)", code))
        exempt = {c for c in public_classes if domain_class(c) or inv.inherits(c, ctor_classes)}
        rv = []
        # the members of each class that hold an object of a class of the domain that the class creates:
        # {class: {member: class of the object}}
        created_by = {}
        for cm in CLASS_DEF.finditer(code):
            start = cm.end() - 1
            created_by.setdefault(cm.group(1), {}).update(created_in(code[start:close_brace(code, start)]))
        for cm in CLASS_DEF.finditer(code):
            cls = cm.group(1)
            if cls not in public_classes or cls in exempt:
                continue
            start = cm.end() - 1
            end = close_brace(code, start)
            created = created_by.get(cls, {})
            for m in MEMBER_BLOCK.finditer(code, start + 1, end):
                head = code[max(code.rfind(";", start + 1, m.start()), code.rfind("}", start + 1, m.start()),
                                start) + 1:m.end()]
                bend = close_brace(code, m.end() - 1)
                # the member blocks of the class itself, not of a nested definition
                if INTERNAL_BLOCK.search(head) or inv.depths(code[start + 1:m.start()])[-1:] not in ([0], []):
                    continue
                for decl in split_top(code[m.end():bend], ";"):
                    init = decl.split("=", 1)
                    words = init[0].split("(", 1)[0].split()
                    if words and words[0] == "static":
                        words = words[1:]
                    if not words or not re.fullmatch(r"\$?\w+", words[-1]):
                        continue
                    name = words[-1].lstrip("$")
                    newv = re.match(r"\s*new\s+([\w:]+)", init[1]) if len(init) > 1 else None
                    what = newv.group(1).split("::")[-1] if newv and domain_class(newv.group(1)) \
                        else created.get(name)
                    if what:
                        off = m.end() + code[m.end():bend].find(name)
                        rv.append((path, code.count("\n", 0, off) + 1, cls, name,
                                   "a member that a subclass can see holds an object of %s" % what))
        spans = inv.definitions_in(code, {})
        # the methods of each class that a subclass can override: {class: {method}}
        overridable = {}
        for dstart, dend, name in spans:
            if "::" not in name:
                continue
            cls, meth = name.split("::")[0], name.split("::")[-1]
            header = header_before(code, dstart)
            if meth in ("constructor", "destructor", "copy") or INTERNAL_BLOCK.search(header) \
                    or re.search(r"\b(?:static|final)\b", header):
                continue
            overridable.setdefault(cls, set()).add(meth)

        def can_override(cls, seen=None):
            seen = set() if seen is None else seen
            if cls in seen:
                return set()
            seen.add(cls)
            rv = set(overridable.get(cls, ()))
            for b in bases.get(cls, ()):
                rv |= can_override(b, seen)
            return rv

        def ancestors(cls):
            """the class and its base classes, nearest first"""
            rv, todo = [], [cls]
            while todo:
                c = todo.pop(0)
                if c not in rv:
                    rv.append(c)
                    todo.extend(sorted(bases.get(c, ())))
            return rv

        # every definition of the file that can give a domain object: (start, name, header, class or None, body
        # with "self." and "$." blanked); one that declares the domain, or a method of a class of the domain, is not
        # reported itself, but a definition that gives its value is, as a caller's missing PO_ALLOW_DEBUGGER is not
        # checked through module code, and the class domain of an object that module code creates is checked against
        # the module
        defs = []
        # the methods that each class of the file defines: {class: {method}}
        methods = {}
        for dstart, dend, name in spans:
            header = header_before(code, dstart)
            cls = name.split("::")[0] if "::" in name else None
            if cls:
                methods.setdefault(cls, set()).add(name.split("::")[-1])
                if name.split("::")[-1] in ("constructor", "destructor", "copy"):
                    continue
            dbody = re.sub(r"(?:\bself\.|\$\.)(?=\w)", lambda m: " " * len(m.group(0)), code[dstart:dend])
            defs.append((dstart, name, header, cls, dbody))

        # the definitions (of any visibility) that return a domain object: {name: class of the object}, followed
        # through the calls of the file's own functions and methods to a fixed point
        producers = {}

        def resolve(callee, cls):
            """the name in producers of the definition that a call of callee in a method of cls (None in a function)
            calls, or None: Class::name() is the method of that class (a qualifier that is not a class is a
            namespace, so the call is of the function), and a bare name() in a method is the method of the class or
            of a base class that defines it, if any, before a function"""
            parts = callee.split("::")
            if len(parts) > 1:
                key = "::".join(parts[-2:])
                if key in producers:
                    return key
                if parts[-2] in bases or parts[-2] in methods:
                    return None
                return parts[-1] if parts[-1] in producers else None
            for c in ancestors(cls) if cls else ():
                if callee in methods.get(c, ()):
                    key = "%s::%s" % (c, callee)
                    return key if key in producers else None
            return callee if callee in producers else None

        def receiver(text, aend):
            """True if the value of the call that ends at aend in text is the receiver of a call, member access or
            index"""
            return aend > 0 and bool(re.match(r"\s*(?:[.\[{]|::)", text[aend:]))

        def produced(expr, cls):
            """(class, callee, whole) for a call in the expression of a definition in producers whose value is not
            the receiver of a call, member access or index (whole: the call is the whole expression), or (None, None,
            False)"""
            for c in CALLEE.finditer(expr):
                if re.search(r"\bnew\s*$", expr[:c.start()]):
                    continue
                key = resolve(c.group(1), cls)
                if not key:
                    continue
                aend = close_paren(expr, c.end())
                if receiver(expr, aend):
                    continue
                return producers[key], key, not expr[:c.start()].strip() and aend > 0 and not expr[aend:].strip()
            return None, None, False

        def created_for(cls, dbody):
            """{name: class} of the names that hold a domain object in the body: those of created_in(), the members
            that the class creates, and the names assigned the value of a definition in producers"""
            created = dict(created_by.get(cls, {})) if cls else {}
            created.update(created_in(dbody))
            for m in re.finditer(r"(?:(?<=\bself\.)|(?<=\$\.)|(?<![\w.$]))(\w+)\s*=(?!=)\s*((?:\w+::)*\w+)\s*\(",
                                 dbody):
                key = resolve(m.group(2), cls)
                if key and m.group(2) != "new" and not receiver(dbody, close_paren(dbody, m.end())):
                    created.setdefault(m.group(1), producers[key])
            return created

        def contained(expr, created, cls):
            """(class, kind) of the domain object that the expression is ("is") or contains ("contains"), or that a
            definition in producers that it calls returns ("call:<name>" for the whole expression, "callin:<name>" in
            it), or (None, None)"""
            n = re.match(r"\s*new\s+([\w:]+)\s*\(", expr)
            if n and domain_class(n.group(1)):
                return n.group(1).split("::")[-1], "is"
            v = re.fullmatch(r"\s*(\w+)\s*", expr)
            if v and v.group(1) in created:
                return created[v.group(1)], "is"
            what = holds(expr, created)
            if what:
                return what, "contains"
            what, key, whole = produced(expr, cls)
            if what:
                return what, ("call:" if whole else "callin:") + key
            return None, None

        def returned(cls, dbody, created):
            """(class, kind) of contained() for the first return statement of the body that gives a domain object
            (every return statement counts), or (None, None)"""
            for r in re.finditer(r"\breturn\b([^;]*);", dbody):
                what, kind = contained(r.group(1), created, cls)
                if what:
                    return what, kind
            return None, None

        changed = True
        while changed:
            changed = False
            for dstart, name, header, cls, dbody in defs:
                if name in producers:
                    continue
                what = returned(cls, dbody, created_for(cls, dbody))[0]
                if what:
                    producers[name] = what
                    changed = True

        for dstart, name, header, cls, dbody in defs:
            if INTERNAL_BLOCK.search(header) or header_declares_domain(header):
                continue
            if cls:
                static = re.search(r"\bstatic\b", header)
                if cls not in public_classes or domain_class(cls) \
                        or (not static and inv.inherits(cls, ctor_classes)):
                    continue
            elif not (re.search(r"\bpublic\b", header) and re.search(r"\bsub\b", header)):
                continue
            created = created_for(cls, dbody)
            line = code.count("\n", 0, dstart) + 1
            what, kind = returned(cls, dbody, created)
            if what:
                rv.append((path, line, name, "return",
                           "returns an object of %s" % what if kind == "is"
                           else "returns a value that contains an object of %s" % what if kind == "contains"
                           else "returns an object of %s that %s() returns" % (what, kind[5:])
                           if kind.startswith("call:")
                           else "returns a value that contains an object of %s that %s() returns" % (what,
                                                                                                     kind[7:])))
            # a domain object passed to a callable that the caller gives (a call of a parameter, or call_function()
            # or call_function_args() with one)
            pdecls = split_top(params_of(header))
            params = all_params(params_of(header))
            for c in re.finditer(r"(?<![\w.$:])(\w+)\s*\(", dbody):
                callee, aend = c.group(1), close_paren(dbody, c.end())
                args = dbody[c.end():aend - 1 if aend > 0 else len(dbody)]
                if callee in ("call_function", "call_function_args"):
                    first = split_top(args)
                    if not first or first[0] not in params:
                        continue
                    callee, args = first[0], ",".join(first[1:])
                elif callee not in params:
                    continue
                what = None
                for a in split_top(args):
                    what = contained(a, created, cls)[0]
                    if what:
                        break
                if what:
                    rv.append((path, line, name, "callback:" + callee,
                               "passes an object of %s to %s, a callable that the caller gives" % (what, callee)))
                    break
            # a domain object assigned to a reference parameter
            for p in pdecls:
                words = p.split("=", 1)[0].split()
                if len(words) < 2 or not re.match(r"\*?reference\b", words[0]):
                    continue
                pname = words[-1].lstrip("$")
                for a in re.finditer(r"(?<![\w.$:])%s\s*=(?!=)([^;]*);" % re.escape(pname), dbody):
                    what = contained(a.group(1), created, cls)[0]
                    if what:
                        rv.append((path, line, name, "ref:" + pname,
                                   "assigns an object of %s to the reference parameter %s" % (what, pname)))
                        break
            if cls:
                targets = can_override(cls)
                for c in re.finditer(r"(?<![\w.$:])(\w+)\s*\(", dbody):
                    if c.group(1) not in targets:
                        continue
                    aend = close_paren(dbody, c.end())
                    args = dbody[c.end():aend - 1 if aend > 0 else len(dbody)]
                    what = None
                    for a in split_top(args) or [args]:
                        what = contained(a, created, cls)[0]
                        if what:
                            break
                    if what:
                        rv.append((path, line, name, "arg:" + c.group(1),
                                   "passes an object of %s to %s(), which a subclass can override" % (what,
                                                                                                      c.group(1))))
                        break
        return rv
    finally:
        inv.BASES = saved


def domain_object_problems(allowed=None):
    """Returns the problems of rule 6 for the Qore sources of the modules."""
    allowed = DOMAIN_OBJECT_ALLOWED if allowed is None else allowed
    codes = {}
    bases = {}
    for f in qore_sources():
        code = rule6_code(f.read_text(encoding="utf-8", errors="replace"))
        codes[f] = code
        inv.definitions_in(code, bases)
    ctor_classes = set()
    for code in codes.values():
        ctor_classes |= ctor_domain_classes(code)
    problems = []
    found = set()
    for f, code in codes.items():
        rel = f.relative_to(ROOT).as_posix()
        for path, line, name, member, what in domain_object_sites(code, rel, bases, ctor_classes):
            key = (path, name, member)
            found.add(key)
            if key in allowed:
                continue
            problems.append("%s:%d: %s: %s, so a caller restricted from the %s domain gets it through the module, "
                            "which created it (the class domain is checked only when the object is created); declare "
                            "the domain on the constructors of the class or on the function or method, make the "
                            "member or the method private:internal, or list the site in DOMAIN_OBJECT_ALLOWED with "
                            "the reason"
                            % (path, line, name, what, DOMAIN))
    for key in sorted(set(allowed) - found):
        problems.append("DOMAIN_OBJECT_ALLOWED lists %s %s (%s), which the scan no longer finds" % key)
    return problems


#! a module declaration and the domains that it declares (one or more string literals)
MODULE_DECL = re.compile(r"^module\s+\w+\s*\{(.*?)^\}", re.M | re.S)
MODULE_DOMAINS = re.compile(r"\bdomains\s*=\s*((?:\"[^\"]*\"\s*)+);")


def module_declared_domains(text):
    """Returns the domains that the module declaration in text declares, or None if text has none."""
    m = MODULE_DECL.search(text)
    if not m:
        return None
    d = MODULE_DOMAINS.search(m.group(1))
    if not d:
        return set()
    return domains("".join(re.findall(r'"([^"]*)"', d.group(1))))


def module_domain_sites(code, tagged):
    """Returns [(offset, receiver, method)] for the calls in code (without comments and strings) of a tagged method on
    a variable, parameter or member declared with a state type (optional or not) in the same file, and for each
    construction of an Expression."""
    names = {}
    for m in re.finditer(r"(?<![\w.:$])\*?(?:Qore::)?(%s)\s+(\w+)\b" % "|".join(STATE_TYPES), code):
        names.setdefault(m.group(2), set()).add(m.group(1))
    rv = []
    for var, types in names.items():
        methods = set().union(*(tagged.get(t, set()) for t in types))
        if not methods:
            continue
        rv += [(m.start(), var, m.group(1))
               for m in re.finditer(r"(?:(?<=\bself\.)|(?<=\$\.)|(?<![\w.$]))%s\s*\.\s*(%s)\s*\(" % (re.escape(var),
                                    "|".join(map(re.escape, sorted(methods)))), code)]
    rv += [(m.start(), "", "new Expression") for m in re.finditer(r"\bnew\s+(?:Qore::)?Expression\s*\(", code)]
    return sorted(rv)


def module_of(path, texts):
    """Returns the path of the module file (the .qm with a module declaration) of a source file, or None."""
    if path.endswith(".qm") and module_declared_domains(texts[path]) is not None:
        return path
    d = path.rsplit("/", 1)[0]
    for p in sorted(texts):
        if p.rsplit("/", 1)[0] == d and p.endswith(".qm") and module_declared_domains(texts[p]) is not None:
            return p
    return None


def module_domain_problems(tagged, texts=None, allowed=None):
    """Returns the problems of rule 5 for the sources {path: text} (default: the Qore sources of the modules)."""
    allowed = MODULE_DOMAIN_ALLOWED if allowed is None else allowed
    if texts is None:
        texts = {f.relative_to(ROOT).as_posix(): f.read_text(encoding="utf-8", errors="replace")
                 for f in qore_sources()}
    problems = []
    found = set()
    for path in sorted(texts):
        sites = module_domain_sites(inv.strip(texts[path], True), tagged)
        if not sites:
            continue
        mod = module_of(path, texts)
        if mod is None or DOMAIN in module_declared_domains(texts[mod]):
            continue
        found.add(mod)
        if mod in allowed:
            continue
        code = inv.strip(texts[path], True)
        off, var, use = sites[0]
        what = use if use.startswith("new ") else "%s.%s()" % (var, use)
        problems.append("%s:%d: %s calls an API of the %s domain, which module %s does not declare, so the call "
                        "fails for a sandboxed caller restricted from the domain if it is resolved at run time; add "
                        "%s to the domains of the module declaration with a comment that names the Programs that "
                        "the module creates itself and uses it for, or list the module in MODULE_DOMAIN_ALLOWED with "
                        "the reason" % (path, code.count("\n", 0, off) + 1, what, DOMAIN, mod, DOMAIN))
    for mod in sorted(set(allowed) - found):
        problems.append("MODULE_DOMAIN_ALLOWED lists %s, which does not call an API of the domain without declaring "
                        "it" % mod)
    return problems


#! the table of the cases of the Qore test of the domain
CASES = "examples/test/qore/security/program-embedded-logic/method-cases.txt"

#! the Qore test of the reflection APIs of the domain
REFLECTION_TEST = "examples/test/qore/security/program-embedded-logic-reflection.qtest"

#! the classes of the domain
ALL_CLASSES = tuple(METHOD_DOM_CLASSES) + tuple(CLASS_DOM_CLASSES)


def read_cases(text):
    """Returns {(kind, class, name)} for the lines of the table of cases; "exempt" and "static-exempt" are given as
    ("exempt", class, name, static)."""
    rv = set()
    for line in text.splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        kind, cls, name = line.split()[:3]
        if kind in ("exempt", "static-exempt"):
            rv.add(("exempt", cls, name, kind == "static-exempt"))
        elif kind == "abstract":
            rv.add(("method", cls, name))
        else:
            rv.add((kind, cls, name))
    return rv


def case_problems(classes, decls, cases, exempt=None):
    """Returns the problems of the table of cases: each method of the classes of the domain that has the domain, each
    function of the library that has it and each exemption of EXEMPT needs a line, and each line must be one."""
    exempt = EXEMPT if exempt is None else exempt
    want = set()
    for d in decls:
        if d["name"] in ("copy", "destructor"):
            continue
        if d["cls"] in ALL_CLASSES and DOMAIN in effective_domains(d, classes):
            kind = "ctor" if d["name"] == "constructor" else ("static" if d["static"] else "method")
            want.add((kind, d["cls"], d["name"]))
        elif d["cls"] is None and d["path"].startswith("lib/") and DOMAIN in effective_domains(d, classes):
            want.add(("func", "-", d["name"]))
    want |= {("exempt", c, n, st) for c, n, st in exempt if n not in ("copy", "destructor")}
    problems = ["%s: no case for %s" % (CASES, " ".join(str(x) for x in key)) for key in sorted(want - cases, key=str)]
    problems += ["%s: the case %s is not an API of the domain or an exemption" % (CASES, " ".join(str(x) for x in key))
                 for key in sorted(cases - want, key=str)]
    return problems


def reflection_problems(classes, decls, text):
    """Returns the reflection APIs of the domain (the qpp declarations of the binary modules) that the reflection test
    does not name as Class::method."""
    return ["%s: no case for %s::%s()" % (REFLECTION_TEST, d["cls"], d["name"]) for d in decls
            if d["path"].startswith("modules/reflection/") and DOMAIN in effective_domains(d, classes)
            and ("%s::%s" % (d["cls"], d["name"])) not in text]


class ProgramStateDomainsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.classes, cls.decls = read_qpp()

    def test_classes(self):
        self.assertTrue(self.decls, "no qpp declarations found")
        self.assertEqual([], class_problems(self.classes))

    def test_exemptions(self):
        self.assertEqual([], exempt_problems(self.classes, self.decls))

    def test_exempt_reasons(self):
        for key, reason in EXEMPT.items():
            self.assertTrue(reason.strip(), "EXEMPT %s has no reason" % (key,))

    def test_sweep(self):
        self.assertEqual([], sweep_problems(self.classes, self.decls))

    def test_known_methods_tagged(self):
        tagged = tagged_methods(self.classes, self.decls)
        # methods that reach the state of a Program (spot checks of the sweep)
        for m in ("callFunction", "callStaticMethod", "getGlobalVariable", "setGlobalVarValue", "getCallReference",
                  "parse", "run", "importFunction", "define", "deserialize", "getExpression", "getSandboxManager"):
            self.assertIn(m, tagged["Program"])
        for m in ("getProgramId", "getParseOptions", "getScriptPath"):
            self.assertNotIn(m, tagged["Program"])
        for m in ("getGlobalVariable", "createEvalProgram", "getProgramId"):
            self.assertIn(m, tagged["ProgramControl"])
        self.assertEqual(set(), tagged["Expression"])

    def test_cases(self):
        cases = read_cases((ROOT / CASES).read_text(encoding="utf-8"))
        self.assertEqual([], case_problems(self.classes, self.decls, cases))

    def test_reflection_cases(self):
        text = (ROOT / REFLECTION_TEST).read_text(encoding="utf-8")
        self.assertEqual([], reflection_problems(self.classes, self.decls, text))

    def test_proxies(self):
        tagged = tagged_methods(self.classes, self.decls)
        tagged["args"] = argument_apis(self.classes, self.decls)
        tagged["arg_classes"] = argument_api_classes(self.classes, self.decls)
        tagged["qpp_classes"] = {d["cls"] for d in self.decls if d["cls"]}
        self.assertEqual(set(tagged["args"]), set(tagged["arg_classes"]))
        for name in ("load_user_module_with_program", "forName", "findAllRegex", "addProgram", "assignProgram",
                     "loadUserModuleWithProgram"):
            self.assertIn(name, tagged["args"])
        self.assertEqual([], proxy_problems(tagged))

    def test_domain_objects(self):
        self.assertEqual([], domain_object_problems())
        for reason in DOMAIN_OBJECT_ALLOWED.values():
            self.assertTrue(reason.strip())

    def test_module_domains(self):
        tagged = tagged_methods(self.classes, self.decls)
        self.assertEqual([], module_domain_problems(tagged))
        for reason in MODULE_DOMAIN_ALLOWED.values():
            self.assertTrue(reason.strip())


# ---- negative tests of the checks on source fragments ----

FRAGMENT = """
//! a test class
/** a test class
*/
qclass Program [arg=QoreProgram* p; method_dom=EMBEDDED_LOGIC];

//! runs a function
/** runs a function
*/
auto Program::callFunction(string name, ...) {
    return QoreValue();
}

//! returns the ID
/** returns the ID
*/
int Program::getProgramId() [flags=CONSTANT; dom_exempt=EMBEDDED_LOGIC: the identity of the Program only] {
    return 0;
}
"""


#! a module whose code calls an API of the domain on a Program that it creates; DOMAINS is replaced
MODULE_FRAGMENT = """%modern
module M {
    version = "1.0";
    DOMAINS
}

class Loader {
    private {
        Program p;
    }

    constructor() {
        p = new Program(PO_NEW_STYLE);
        # p.callFunction("x") in a comment is not a call
        p.parse("sub f() {}", "f");
    }
}
"""

#! a source file of the same module that calls an API of the domain
MODULE_FRAGMENT_QC = """
class Runner {
    auto run(*Qore::Program q) {
        return q.callFunction("f");
    }
}
"""


class ModuleDomainsCheckTest(unittest.TestCase):
    tagged = {"Program": {"callFunction", "parse"}, "ProgramControl": {"getGlobalVariable"}, "Expression": set()}

    def texts(self, decl, qc=False):
        rv = {"qlib/M/M.qm": MODULE_FRAGMENT.replace("DOMAINS", decl)}
        if qc:
            rv["qlib/M/M.qm"] = rv["qlib/M/M.qm"].replace("p.parse(", "p.getProgramId(")
            rv["qlib/M/Runner.qc"] = MODULE_FRAGMENT_QC
        return rv

    def test_declared_domains(self):
        self.assertEqual({"EMBEDDED_LOGIC", "NETWORK"},
                         module_declared_domains('module M {\n    domains = "NETWORK,"\n'
                                                 '        "EMBEDDED_LOGIC";\n}\n'))
        self.assertEqual(set(), module_declared_domains('module M {\n    version = "1";\n}\n'))
        self.assertIsNone(module_declared_domains("class C {}\n"))

    def test_undeclared_flagged(self):
        # a call on a receiver of an exact type counts as well: whether a call is resolved at run time is not checked
        problems = module_domain_problems(self.tagged, self.texts(""), {})
        self.assertEqual(1, len(problems))
        self.assertRegex(problems[0], r"^qlib/M/M\.qm:15: p\.parse\(\) calls an API of the EMBEDDED_LOGIC domain")

    def test_declared_ok(self):
        self.assertEqual([], module_domain_problems(self.tagged, self.texts('domains = "EMBEDDED_LOGIC";'), {}))
        self.assertEqual([], module_domain_problems(self.tagged, self.texts('domains = "NETWORK,embedded_logic";'),
                                                    {}))

    def test_other_domain_flagged(self):
        problems = module_domain_problems(self.tagged, self.texts('domains = "NETWORK";'), {})
        self.assertEqual(1, len(problems))

    def test_source_file_of_module(self):
        # the call is in a .qc file of the module, whose declaration is in the .qm file
        problems = module_domain_problems(self.tagged, self.texts("", True), {})
        self.assertEqual(1, len(problems))
        self.assertRegex(problems[0], r"^qlib/M/Runner\.qc:4: q\.callFunction\(\) .* module qlib/M/M\.qm ")
        self.assertEqual([], module_domain_problems(self.tagged, self.texts('domains = "EMBEDDED_LOGIC";', True),
                                                    {}))

    def test_member_and_expression_flagged(self):
        texts = {"qlib/E.qm": 'module E {\n    version = "1";\n}\nclass C {\n    private {\n        ProgramControl c;\n'
                              '    }\n    auto f() {\n        return self.c.getGlobalVariable("g");\n    }\n}\n'}
        problems = module_domain_problems(self.tagged, texts, {})
        self.assertEqual(1, len(problems))
        self.assertRegex(problems[0], r"^qlib/E\.qm:9: c\.getGlobalVariable\(\) calls")
        texts = {"qlib/E.qm": 'module E {\n    version = "1";\n}\nauto sub f() { return new Expression("1", "x"); }\n'}
        problems = module_domain_problems(self.tagged, texts, {})
        self.assertEqual(1, len(problems))
        self.assertRegex(problems[0], r"^qlib/E\.qm:4: new Expression calls")

    def test_untagged_method_and_other_types_ignored(self):
        texts = {"qlib/E.qm": 'module E {\n    version = "1";\n}\nsub f(Program p, Queue q, ProgramX r) { '
                              'p.getProgramId(); q.parse(); r.callFunction(); }\n'}
        self.assertEqual([], module_domain_problems(self.tagged, texts, {}))

    def test_allowed(self):
        allowed = {"qlib/M/M.qm": "reason"}
        self.assertEqual([], module_domain_problems(self.tagged, self.texts(""), allowed))
        problems = module_domain_problems(self.tagged, self.texts('domains = "EMBEDDED_LOGIC";'), allowed)
        self.assertEqual(["MODULE_DOMAIN_ALLOWED lists qlib/M/M.qm, which does not call an API of the domain without "
                          "declaring it"], problems)


class ProgramStateDomainsCheckTest(unittest.TestCase):
    def read(self, text):
        return declarations(text, "lib/QC_Program.qpp")

    def test_fragment_ok(self):
        classes, decls = self.read(FRAGMENT)
        exempt = {("Program", "getProgramId", False): "identity"}
        self.assertEqual([], exempt_problems(classes, decls, exempt))
        self.assertEqual([], sweep_problems(classes, decls, exempt, {}))
        self.assertEqual({"callFunction"}, tagged_methods(classes, decls)["Program"])

    def test_cases_missing_and_extra(self):
        classes, decls = self.read(FRAGMENT)
        exempt = {("Program", "getProgramId", False): "identity"}
        cases = {("method", "Program", "callFunction"), ("exempt", "Program", "getProgramId", False)}
        self.assertEqual([], case_problems(classes, decls, cases, exempt))
        problems = case_problems(classes, decls, {("exempt", "Program", "getProgramId", False)}, exempt)
        self.assertEqual(["%s: no case for method Program callFunction" % CASES], problems)
        problems = case_problems(classes, decls, cases | {("method", "Program", "getProgramId")}, exempt)
        self.assertEqual(["%s: the case method Program getProgramId is not an API of the domain or an exemption"
                          % CASES], problems)
        self.assertEqual({("method", "Program", "x"), ("exempt", "Program", "y", True), ("ctor", "Program",
                          "constructor")},
                         read_cases("# c\n\nmethod Program x 1, 2\nstatic-exempt Program y\n"
                                    "ctor Program constructor\n"))

    def test_untagged_method_on_tagged_class(self):
        # the class default is dropped: callFunction() loses the domain
        classes, decls = self.read(FRAGMENT.replace("; method_dom=EMBEDDED_LOGIC", ""))
        problems = sweep_problems(classes, decls, {("Program", "getProgramId", False): "identity"}, {})
        self.assertTrue(any("callFunction() a method of a class whose private data is a Program" in p
                            for p in problems), problems)
        self.assertTrue(any("does not declare method_dom" in p for p in class_problems(classes)))

    def test_delete_dom_missing(self):
        # the classes as declared have the delete domain; one that drops it is flagged
        classes, _ = read_qpp()
        self.assertEqual([], [p for p in class_problems(classes) if "delete_dom" in p])
        for cls in ("Program", "Expression", "ProgramControl", "DebugProgram", "Breakpoint"):
            changed = {k: dict(v) for k, v in classes.items()}
            changed[cls].pop("delete_dom", None)
            self.assertEqual(["%s: class %s does not declare delete_dom=%s"
                              % ({**METHOD_DOM_CLASSES, **CLASS_DOM_CLASSES}[cls], cls, DOMAIN)],
                             [p for p in class_problems(changed) if "delete_dom" in p], cls)

    def test_exemption_not_pinned(self):
        classes, decls = self.read(FRAGMENT.replace("auto Program::callFunction(string name, ...) {",
                                                    "auto Program::callFunction(string name, ...) "
                                                    "[dom_exempt=EMBEDDED_LOGIC: no] {"))
        problems = exempt_problems(classes, decls, {("Program", "getProgramId", False): "identity"})
        self.assertEqual(1, len(problems), problems)
        self.assertIn("Program::callFunction() is exempted", problems[0])
        # and a pinned entry that is no exemption
        problems = exempt_problems(classes, decls, {("Program", "getProgramId", False): "identity",
                                                    ("Program", "callFunction", False): "x",
                                                    ("Program", "run", False): "x"})
        self.assertEqual(["EXEMPT lists Program::run(), which is not exempted from EMBEDDED_LOGIC"], problems)

    def test_untagged_function_taking_program(self):
        classes, decls = self.read("""
//! loads a module into a Program
/** loads a module
*/
nothing load_it(string name, Qore::Program[QoreProgram] program) [dom=MODULES; flags=NAMED_ARGS] {
}
""")
        problems = sweep_problems(classes, decls, {}, {})
        self.assertEqual(1, len(problems), problems)
        self.assertIn("load_it() takes a Program", problems[0])
        classes, decls = self.read("""
//! loads a module into a Program
/** loads a module
*/
nothing load_it(string name, Qore::Program[QoreProgram] program) [dom=MODULES,EMBEDDED_LOGIC] {
}
""")
        self.assertEqual([], sweep_problems(classes, decls, {}, {}))

    def test_cpp_function_not_swept(self):
        classes, decls = self.read("""
static QoreValue helper(QoreProgram* pgm, ExceptionSink* xsink) {
    return QoreValue();
}
""")
        self.assertEqual([], sweep_problems(classes, decls, {}, {}))

    def proxies(self, source):
        return proxy_sites(inv.strip(source, True), "qlib/Probe.qm",
                           {"Program": {"callFunction", "getGlobalVariable"}, "ProgramControl": set(),
                            "Expression": set()}, {})

    def test_proxy_parameter(self):
        sites = self.proxies("""
module Probe {
    version = "1.0";
    desc = "probe";
    author = "x";
    url = "x";
    domains = "EMBEDDED_LOGIC";
}
public namespace Probe {
public auto sub call_it(Program p, string f) {
    return p.callFunction(f);
}
public auto sub call_untyped(p) {
    auto x = p;
    return x.getGlobalVariable("g");
}
public auto sub call_own(string f) {
    Program p();
    return p.callFunction(f);
}
auto sub private_call(Program p) {
    return p.callFunction("f");
}
public auto sub declared(Program p) [dom=EMBEDDED_LOGIC] {
    return p.callFunction("f");
}
public class C {
    run(Program p) {
        p.callFunction("f");
    }
    private:internal hidden(Program p) {
        p.callFunction("f");
    }
}
class Hidden {
    run(Program p) {
        p.callFunction("f");
    }
}
}
""")
        # the module declares the domain: a call on a parameter is still a proxy; the calls on a Program that the
        # code created, in a function that is not public, in one that declares the domain, and in a private:internal
        # method or a class that is not public are not
        self.assertEqual([("call_it", "p", "callFunction"), ("call_untyped", "x", "getGlobalVariable"),
                          ("C::run", "p", "callFunction")],
                         [(s[2], s[3], s[4]) for s in sites])

    def test_proxy_module_domain_does_not_relieve(self):
        # a module that declares the domain: a call on a Program that the caller gives is flagged, one on a Program
        # that the code created is not
        module = """
module Probe {
    version = "1.0";
    desc = "probe";
    author = "x";
    url = "x";
    domains = "EMBEDDED_LOGIC";
}
"""
        self.assertEqual([("given", "p", "callFunction")],
                         [(s[2], s[3], s[4]) for s in self.proxies(module + """
public auto sub given(Program p) {
    return p.callFunction("f");
}
""")])
        self.assertEqual([], self.proxies(module + """
public auto sub created() {
    Program p(PO_NEW_STYLE);
    p.parse("auto sub f() { return 1; }", "f");
    return p.callFunction("f");
}
"""))

    def test_proxy_through_private_helper(self):
        sites = self.proxies("""
public class T {
    static string add(Program p, string src) {
        return T::addIntern(p, src);
    }
    static string addSafe(Program p, string src) {
        return T::other(src, p);
    }
    private:internal static string addIntern(Program p, string src) {
        return T::deeper(1, p);
    }
    private:internal static string deeper(int x, Program p) {
        return p.callFunction("f");
    }
    private:internal static string other(string src, Program p) {
        return src;
    }
}
""")
        self.assertEqual([("T::add", "p", "passes it to addIntern()")], [(s[2], s[3], s[4]) for s in sites])

    def test_proxy_allowed_stale(self):
        # an entry of PROXY_ALLOWED that the scan does not find fails
        with mock.patch(__name__ + ".qore_sources", return_value=[]):
            problems = proxy_problems({"Program": {"callFunction"}}, {("qlib/X.qm", "f", "p"): "reason"})
        self.assertEqual(["PROXY_ALLOWED lists qlib/X.qm f(p), which the scan no longer finds"], problems)

    def test_proxy_argument_api(self):
        # a Program that the caller gives passed to an API of the domain that takes one
        sites = proxy_sites(inv.strip("""
public sub load_into(string mod, Program p) {
    load_user_module_with_program(mod, p);
}
public auto sub var_of(Program p) {
    return GlobalVar::forName(p, "g");
}
public auto sub own_var() {
    Program p(PO_NEW_STYLE);
    return GlobalVar::forName(p, "g");
}
public sub other(Program p) {
    log(p);
}
""", True), "qlib/Probe.qm", {"Program": set(), "args": {"load_user_module_with_program", "forName"}}, {})
        self.assertEqual([("load_into", "p", "arg:load_user_module_with_program"), ("var_of", "p", "arg:forName")],
                         [(s[2], s[3], s[4]) for s in sites])

    def test_proxy_argument_api_qualified(self):
        # a call qualified with a class that the scan knows calls a method of that class: an API of the domain of the
        # same name counts only if the class declares it or inherits a class that does (qore#9125, qore#8966)
        code = inv.strip("""
public class Types {
    static auto get(auto v) { return v; }
    static auto restore(auto v) { return Types::get(v); }
}
public class MyRegistry inherits PluginRegistry {
}
public class InternalRegistry inherits private:internal PluginRegistry {
    static auto c3(Program p) { return InternalRegistry::get(p); }
}
public class HierarchyRegistry inherits private:hierarchy Reflection::PluginRegistry, Types {
}
public class PrivateRegistry inherits private PluginRegistry {
}
public class PublicRegistry inherits Types, public Reflection::PluginRegistry {
}
public class InternalTypes inherits private:internal Types {
}
public class HierarchyTypes inherits private:hierarchy Types {
}
public class PrivateTypes inherits private Types {
}
public class PublicTypes inherits public Types {
}
public auto sub own(auto v) {
    return Types::get(v);
}
public auto sub registry(Program p) {
    return PluginRegistry::get(p);
}
public auto sub namespaced(Program p) {
    return Reflection::PluginRegistry::get(p);
}
public auto sub subclass(Program p) {
    return MyRegistry::get(p);
}
public auto sub in_namespace(Program p) {
    return Reflection::get(p);
}
public auto sub hierarchy(Program p) {
    return HierarchyRegistry::get(p);
}
public auto sub private_base(Program p) {
    return PrivateRegistry::get(p);
}
public auto sub public_base(Program p) {
    return PublicRegistry::get(p);
}
public auto sub internal_types(auto v) {
    return InternalTypes::get(v);
}
public auto sub hierarchy_types(auto v) {
    return HierarchyTypes::get(v);
}
public auto sub private_types(auto v) {
    return PrivateTypes::get(v);
}
public auto sub public_types(auto v) {
    return PublicTypes::get(v);
}
public auto sub unqualified(auto v) {
    return get(v);
}
""", True)
        bases = {}
        inv.definitions_in(code, bases)
        tagged = {"Program": set(), "args": {"get"}, "arg_classes": {"get": {"PluginRegistry"}},
                  "qpp_classes": {"PluginRegistry", "Queue"}}
        sites = [(s[2], s[3], s[4]) for s in proxy_sites(code, "qlib/Probe.qm", tagged, bases, {}, set(), {})]
        # the access modifier of a base class (private:internal, private:hierarchy, private, public) is not the base
        # class: a call qualified with a class that inherits the API class with one counts, and one qualified with a
        # class that inherits another class with one does not
        self.assertEqual({"PluginRegistry"}, bases["InternalRegistry"])
        self.assertEqual({"PluginRegistry", "Types"}, bases["HierarchyRegistry"])
        self.assertEqual({"PluginRegistry"}, bases["PrivateRegistry"])
        self.assertEqual({"Types", "PluginRegistry"}, bases["PublicRegistry"])
        for cls in ("InternalTypes", "HierarchyTypes", "PrivateTypes", "PublicTypes"):
            self.assertEqual({"Types"}, bases[cls], cls)
        self.assertEqual([("InternalRegistry::c3", "p", "arg:get"), ("registry", "p", "arg:get"),
                          ("namespaced", "p", "arg:get"), ("subclass", "p", "arg:get"),
                          ("in_namespace", "p", "arg:get"), ("hierarchy", "p", "arg:get"),
                          ("private_base", "p", "arg:get"), ("public_base", "p", "arg:get"),
                          ("unqualified", "v", "arg:get")], sites)
        for cls in ("InternalRegistry", "HierarchyRegistry", "PrivateRegistry", "PublicRegistry"):
            self.assertFalse(qualified_elsewhere(cls, "get", tagged, bases), cls)
        for cls in ("InternalTypes", "HierarchyTypes", "PrivateTypes", "PublicTypes"):
            self.assertTrue(qualified_elsewhere(cls, "get", tagged, bases), cls)
        # a builtin class without the API is known too
        self.assertTrue(qualified_elsewhere("Queue", "get", tagged, bases))
        self.assertFalse(qualified_elsewhere("PluginRegistry", "get", tagged, bases))
        self.assertFalse(qualified_elsewhere(None, "get", tagged, bases))
        # an API that the table does not give classes for counts by its name
        self.assertFalse(qualified_elsewhere("Types", "forName", tagged, bases))
        # without the classes of the APIs, every call of the name counts
        del tagged["arg_classes"]
        self.assertIn(("own", "v", "arg:get"),
                      [(s[2], s[3], s[4]) for s in proxy_sites(code, "qlib/Probe.qm", tagged, bases, {}, set(), {})])

    def test_proxy_member(self):
        # a Program that the caller gives in a parameter or in a key of a hash parameter, stored in a member on which
        # the class calls an API of the domain
        sites = self.proxies("""
public class Holder {
    private:internal {
        *Program pgm;
        *Program other;
        hash<auto> opts;
    }
    constructor(*hash<auto> options) {
        opts = options ?? {};
        if (opts.program) {
            pgm = opts.program;
        } else {
            pgm = new Program(PO_NEW_STYLE);
        }
    }
    setProgram(Program p) {
        self.pgm = p;
    }
    setOther(Program p) {
        other = p;
    }
    setOwn() {
        pgm = new Program(PO_NEW_STYLE);
    }
    setDeclared(Program p) [dom=EMBEDDED_LOGIC] {
        pgm = p;
    }
    private:internal setPrivate(Program p) {
        pgm = p;
    }
    auto run() {
        return pgm.callFunction("f");
    }
}
class Hidden {
    private {
        Program pgm;
    }
    constructor(Program p) {
        pgm = p;
    }
    auto run() {
        return pgm.callFunction("f");
    }
}
""")
        # the member "other" is never used with an API of the domain; the Program that the class creates, a method
        # that declares the domain, a private:internal method and a class that is not public are not proxies
        self.assertEqual([("Holder::constructor", "opts", "stores it in member pgm, on which its class calls "
                           "callFunction()"),
                          ("Holder::setProgram", "p", "stores it in member pgm, on which its class calls "
                           "callFunction()")],
                         [(s[2], s[3], s[4]) for s in sites])

    def test_proxy_auto_local_and_elements(self):
        # a Program that the caller gives in an element of a container, a member of an object or what a method of an
        # object returns, through an auto or untyped local, or called directly
        sites = self.proxies("""
public auto sub auto_local(hash<auto> opts) {
    auto p = opts.program;
    return p.callFunction("f");
}
public auto sub untyped_local(opts) {
    x = opts{"program"};
    return x.callFunction("f");
}
public auto sub list_element(list<auto> l) {
    *Program p = l[0];
    return p.getGlobalVariable("g");
}
public auto sub element_direct(hash<string, Program> h, string k) {
    return h{k}.callFunction("f");
}
public auto sub object_method(Holder h) {
    return h.getProgram().callFunction("f");
}
public auto sub object_member(Holder h) {
    auto p = h.pgm;
    return p.callFunction("f");
}
public auto sub to_helper(hash<auto> opts) {
    return helper(opts.program);
}
public auto sub scalar(hash<auto> opts) {
    # a typed local of a scalar type cannot hold a Program
    string name = opts.name;
    Program p(PO_NEW_STYLE);
    return p.callFunction(name);
}
auto sub helper(auto p) {
    return p.callFunction("f");
}
public auto sub declared(hash<auto> opts) [dom=EMBEDDED_LOGIC] {
    auto p = opts.program;
    return p.callFunction("f");
}
""")
        self.assertEqual([("auto_local", "p", "callFunction"), ("untyped_local", "x", "callFunction"),
                          ("list_element", "p", "getGlobalVariable"), ("element_direct", "h", "callFunction"),
                          ("object_method", "h", "callFunction"), ("object_member", "p", "callFunction"),
                          ("to_helper", "opts", "passes it to helper()")],
                         [(s[2], s[3], s[4]) for s in sites])

    def test_proxy_expression(self):
        sites = self.proxies("""
public auto sub expr(Program p) {
    return (new Expression(p, "1", "e")).eval();
}
""")
        self.assertEqual([("expr", "p", "new Expression")], [(s[2], s[3], s[4]) for s in sites])

    def test_proxy_subclass_visible(self):
        # code restricted from the domain can subclass a public class: a method that a subclass can call (any but a
        # private:internal one) is an entry point, and a member that a subclass can set (any but a private:internal
        # one), or a method that it can override on such a member, gives the caller's Program
        sites = self.proxies("""
public class Manager {
    private {
        hash<string, Container> toh;
        *Program given;
        auto untyped_member;
        int count;
    }
    private:internal {
        hash<string, Container> own;
        Program own_pgm;
    }
    auto render(string name) {
        Program tp = toh{name}.getProgram();
        return tp.callFunction("f");
    }
    auto renderOwn(string name) {
        Program tp = own{name}.getProgram();
        return tp.callFunction("f");
    }
    auto runGiven() {
        return given.callFunction("f");
    }
    auto runUntyped() {
        return untyped_member.getGlobalVariable("g");
    }
    auto runOwn() {
        return own_pgm.callFunction("f");
    }
    private runProgram(Program p) {
        p.callFunction("f");
    }
    private:internal runInternal(Program p) {
        p.callFunction("f");
    }
    private static addIntern(Program p) {
        p.callFunction("f");
    }
    private static addDeclared(Program p) [dom=EMBEDDED_LOGIC] {
        p.callFunction("f");
    }
    auto shadowed(string name) {
        Program given = new Program(PO_NEW_STYLE);
        return given.callFunction("f");
    }
}
public class Sub inherits Manager {
    auto subRun() {
        return given.callFunction("f");
    }
}
public class Creator {
    private {
        Program child;
    }
    constructor() [dom=EMBEDDED_LOGIC] {
    }
    int main() {
        return child.callFunction("f");
    }
    static helper(Program p) {
        p.callFunction("f");
    }
}
public class CreatorSub inherits Creator {
    int run() {
        return child.callFunction("f");
    }
}
public class Injected {
    private {
        Program child;
    }
    constructor(string name) [dom=FILESYSTEM,EMBEDDED_LOGIC] : Base(name) {
    }
    int main() {
        return child.callFunction("f");
    }
}
""")
        # the members and methods that only the class can see, a static method that declares the domain, a local
        # that hides a member, and the normal methods of classes whose constructors declare the domain are not
        # proxies; a static method of such a class is
        self.assertEqual([("Manager::render", "tp", "callFunction"),
                          ("Manager::runGiven", "given", "callFunction"),
                          ("Manager::runUntyped", "untyped_member", "getGlobalVariable"),
                          ("Manager::runProgram", "p", "callFunction"),
                          ("Manager::addIntern", "p", "callFunction"),
                          ("Sub::subRun", "given", "callFunction"),
                          ("Creator::helper", "p", "callFunction")],
                         [(s[2], s[3], s[4]) for s in sites])

    def test_proxy_domain_subclass(self):
        # a normal method of a class that inherits a class of the domain does not count, nor does a private static
        # method, which only a subclass, which such a caller cannot define, calls; a public static method, which has
        # no object, does unless it declares the domain
        bases = {"Dbg": {"DebugProgram"}}
        sites = proxy_sites(inv.strip("""
public class Dbg inherits DebugProgram {
    run(Program p) {
        p.callFunction("f");
    }
    static set(Program p) {
        p.callFunction("f");
    }
    static setDeclared(Program p) [dom=EMBEDDED_LOGIC] {
        p.callFunction("f");
    }
    private static helper(Program p) {
        p.callFunction("f");
    }
}
""", True), "qlib/Probe.qm", {"Program": {"callFunction"}}, bases)
        self.assertEqual([("Dbg::set", "p", "callFunction")], [(s[2], s[3], s[4]) for s in sites])

    def test_proxy_untyped_member(self):
        # a Program that the caller gives, stored in an untyped, auto or object member on which the class calls an
        # API of the domain
        sites = self.proxies("""
public class Holder {
    private:internal {
        auto pp;
        untyped;
        *object obj;
        auto unused;
        int count = 0;
        hash<auto> h = {"a": 1};
        static auto shared;
    }
    constructor(auto p) {
        pp = p;
    }
    setUntyped(p) {
        untyped = p;
    }
    setObject(Program p) {
        obj = p;
    }
    setUnused(auto p) {
        unused = p;
    }
    setDeclared(auto p) [dom=EMBEDDED_LOGIC] {
        pp = p;
    }
    setCount(int c) {
        count = c;
    }
    auto run() {
        return pp.getGlobalVariable("g");
    }
    auto runUntyped() {
        return untyped.callFunction("f");
    }
    auto runObject() {
        return obj.callFunction("f");
    }
}
""")
        # the member "unused" is never used with an API of the domain, and a method that declares the domain is not
        # a proxy
        self.assertEqual([("Holder::constructor", "p", "stores it in member pp, on which its class calls "
                           "getGlobalVariable()"),
                          ("Holder::setUntyped", "p", "stores it in member untyped, on which its class calls "
                           "callFunction()"),
                          ("Holder::setObject", "p", "stores it in member obj, on which its class calls "
                           "callFunction()")],
                         [(s[2], s[3], s[4]) for s in sites])


    def test_proxy_getter(self):
        # the value of a method that a subclass can override (RM1, RM2 of the review of qore#9125 fu1): a subclass
        # overrides it to return the Program of its caller; a private:internal or static method cannot be overridden
        sites = self.proxies("""
public class C {
    private:internal {
        Program own;
    }
    Program getProg() {
        return own;
    }
    auto getAny() {
        return own;
    }
    abstract Program getAbstract();
    private:internal Program getInternal() {
        return own;
    }
    static Program getStatic() {
        return new Program(PO_NEW_STYLE);
    }
    string getName() {
        return "x";
    }
    auto direct() {
        return getProg().callFunction("f");
    }
    auto viaSelf() {
        return self.getProg().callFunction("f");
    }
    auto viaLocal() {
        Program pp = getProg();
        return pp.callFunction("f");
    }
    auto viaAuto() {
        auto pp = getAny();
        return pp.getGlobalVariable("g");
    }
    auto viaAbstract() {
        return getAbstract().callFunction("f");
    }
    auto internalGetter() {
        return getInternal().callFunction("f");
    }
    auto staticGetter() {
        return getStatic().callFunction("f");
    }
    auto scalarGetter() {
        return getName();
    }
    auto declared() [dom=EMBEDDED_LOGIC] {
        return getProg().callFunction("f");
    }
}
public class Sub inherits C {
    auto inherited() {
        return getProg().callFunction("f");
    }
}
""")
        self.assertEqual([("C::direct", "getProg()", "callFunction"),
                          ("C::viaSelf", "getProg()", "callFunction"),
                          ("C::viaLocal", "pp", "callFunction"),
                          ("C::viaAuto", "pp", "getGlobalVariable"),
                          ("C::viaAbstract", "getAbstract()", "callFunction"),
                          ("Sub::inherited", "getProg()", "callFunction")],
                         [(s[2], s[3], s[4]) for s in sites])

    def test_proxy_expression_forms(self):
        # an Expression created on a member that a subclass can set, also in a declaration, on what a member leads to
        # and on the value of a getter that a subclass can override (RM12 of the review of qore#9125 fu1); on a
        # Program that the code creates or a private:internal member it is not a proxy
        sites = self.proxies("""
public class E {
    private {
        Program mp;
        hash<string, Container> toh;
    }
    private:internal {
        Program own;
    }
    Program getProg() {
        return mp;
    }
    auto created() {
        return new Expression(mp, "l", "1");
    }
    auto declared() {
        Expression e(mp, "l", "1");
        return e;
    }
    auto chained(string n) {
        return new Expression(toh{n}.getProgram(), "l", "1");
    }
    auto getter() {
        return new Expression(getProg(), "l", "1");
    }
    auto ownMember() {
        return new Expression(own, "l", "1");
    }
    auto ownProgram() {
        Program p(PO_NEW_STYLE);
        Expression e(p, "l", "1");
        return e;
    }
}
""")
        self.assertEqual([("E::created", "mp", "new Expression"),
                          ("E::declared", "mp", "new Expression"),
                          ("E::chained", "toh", "new Expression"),
                          ("E::getter", "getProg()", "new Expression")],
                         [(s[2], s[3], s[4]) for s in sites])

    def test_domain_objects(self):
        # rule 6: a public class that gives its caller an object of a class of the domain, which the module created
        bases = {"Dbg": {"DebugProgram"}, "DbgSub": {"Dbg"}, "Session": set(), "Gated": set(), "Hidden": set(),
                 "Plain": set(), "Holder": set()}
        sites = domain_object_sites(inv.strip("""
public class Dbg inherits DebugProgram {
}
public class DbgSub inherits Dbg {
}
public class Session {
    public {
        Dbg dpc;
        auto untyped;
        int count;
        Dbg given;
        Dbg declared(1);
    }
    private {
        *DbgSub sub;
        object made = new DbgSub();
    }
    private:internal {
        Dbg own;
    }
    constructor(Dbg g) {
        dpc = new Dbg();
        untyped = new DbgSub();
        own = new Dbg();
        given = g;
    }
    Dbg getDpc() {
        return own;
    }
    Dbg getGiven() {
        return given;
    }
    auto make() {
        return new DbgSub();
    }
    private:internal Dbg getOwn() {
        return own;
    }
    Dbg getDeclared() [dom=DEBUGGER,EMBEDDED_LOGIC] {
        return own;
    }
    int getCount() {
        return count;
    }
}
public class Gated {
    public {
        Dbg dpc;
    }
    constructor() [dom=DEBUGGER,EMBEDDED_LOGIC] {
        dpc = new Dbg();
    }
    Dbg getDpc() {
        return dpc;
    }
}
class Hidden {
    public {
        Dbg dpc;
    }
}
public class Plain {
    public {
        Program p;
    }
}
""", True), "qlib/Probe.qm", bases, {"Gated"})
        # an object that the caller gives (given, getGiven()) or that no code creates (sub), the members that only the
        # class sees, a method that declares the domain, a class whose constructors declare the domain, a class that
        # is not public, a class of the domain itself and a Program (whose methods are checked against their caller,
        # rule 4) do not count
        self.assertEqual([("Session", "dpc"), ("Session", "untyped"), ("Session", "declared"), ("Session", "made"),
                          ("Session::getDpc", "return"), ("Session::make", "return")],
                         [(s[2], s[3]) for s in sites])

    def test_domain_object_routes(self):
        # rule 6: public functions, a static method of a class whose constructors declare the domain, a value that
        # contains a domain object, a method that passes one to a method that a subclass can override, and
        # create_object() with a literal class name (qore#9125)
        bases = {"Dbg": {"DebugProgram"}, "Gated": set(), "Pass": set(), "PassBase": set(), "Pass2": {"PassBase"}}
        code = rule6_code("""
public class Dbg inherits DebugProgram {
    static Dbg make() {
        return new Dbg();
    }
}
public namespace N {
    public object sub create_dbg(*hash<auto> opts) {
        return new Dbg();
    }
    public object sub create_dbg_dom() [dom=DEBUGGER,EMBEDDED_LOGIC] {
        return new Dbg();
    }
    object sub create_dbg_private() {
        return new Dbg();
    }
    public hash<auto> sub dbg_hash() {
        Dbg d();
        return {"d": d};
    }
    public list<auto> sub dbg_list() {
        auto d = new Dbg();
        return (1, d);
    }
    public auto sub dbg_ternary(bool b) {
        Dbg d();
        return b ? d : NOTHING;
    }
    public object sub dbg_dynamic() {
        return create_object("N::Dbg", 1);
    }
    public int sub dbg_id() {
        Dbg d();
        return d.getId();
    }
    public object sub other_dynamic() {
        return create_object("Mutex");
    }
}
public class Gated {
    constructor() [dom=DEBUGGER,EMBEDDED_LOGIC] {
    }
    static Dbg make() {
        return new Dbg();
    }
    Dbg get() {
        return new Dbg();
    }
}
public class Pass {
    run() {
        Dbg d();
        handle(d);
        keep(d);
        stay(d);
        fixed(d);
    }
    handle(Dbg x) {
    }
    private:internal keep(Dbg x) {
    }
    static stay(Dbg x) {
    }
    final fixed(Dbg x) {
    }
}
public class PassBase {
    hook(auto x) {
    }
}
public class Pass2 inherits PassBase {
    go() {
        hook(new Dbg());
    }
    go2() {
        hook(1);
    }
}
""")
        sites = domain_object_sites(code, "qlib/Probe.qm", bases, {"Gated"})
        # a function that declares the domain or is not public, a method of a class of the domain (whose static
        # methods are checked at run time), a normal method of a class whose constructors declare the domain, a
        # call on the object, a create_object() of another class, and a method that a subclass cannot override do
        # not count
        self.assertEqual([("create_dbg", "return"), ("dbg_hash", "return"),
                          ("dbg_list", "return"), ("dbg_ternary", "return"), ("dbg_dynamic", "return"),
                          ("Gated::make", "return"), ("Pass::run", "arg:handle"), ("Pass2::go", "arg:hook")],
                         [(s[2], s[3]) for s in sites])
        self.assertEqual(["returns an object of Dbg", "returns a value that contains an object of Dbg",
                          "returns a value that contains an object of Dbg",
                          "returns a value that contains an object of Dbg", "returns an object of Dbg",
                          "returns an object of Dbg", "passes an object of Dbg to handle(), which a subclass can "
                          "override", "passes an object of Dbg to hook(), which a subclass can override"],
                         [s[4] for s in sites])

    def test_domain_object_calls(self):
        # rule 6 follows the calls of the file's own definitions of any visibility, every return statement, the
        # callables that the caller gives and reference parameters (qore#9125)
        bases = {"Dbg": {"DebugProgram"}, "Hid": set(), "Pub": set(), "PubSub": {"Pub"}}
        code = rule6_code("""
public class Dbg inherits DebugProgram {
}
class Hid {
    static Dbg mk() {
        return new Dbg();
    }
}
public namespace N {
    object sub priv_make() {
        return new Dbg();
    }
    object sub priv_chain() {
        return priv_make();
    }
    object sub priv_dom() [dom=DEBUGGER,EMBEDDED_LOGIC] {
        return new Dbg();
    }
    public object sub wrapper() {
        return priv_make();
    }
    # a helper that calls one defined after it
    object sub priv_fwd_a() {
        return priv_fwd_b();
    }
    object sub priv_fwd_b() {
        return new Dbg();
    }
    public object sub forward() {
        return priv_fwd_a();
    }
    public object sub chained() {
        return priv_chain();
    }
    public object sub hidden_static() {
        return Hid::mk();
    }
    public object sub via_local() {
        auto r = priv_make();
        return r;
    }
    public object sub in_value() {
        return {"r": N::priv_make()};
    }
    public object sub alias() {
        return wrapper();
    }
    public object sub dom_helper() {
        return priv_dom();
    }
    public int sub receiver() {
        return priv_make().getId();
    }
    public auto sub early(bool b) {
        if (b) {
            return NOTHING;
        }
        Dbg d();
        return d;
    }
    public sub with_cb(code cb) {
        cb(new Dbg());
    }
    public sub with_cb_value(code cb) {
        cb(1, priv_make());
    }
    public sub with_call_function(code cb) {
        Dbg d();
        call_function(cb, d);
    }
    public sub with_cb_int(code cb) {
        cb(1);
    }
    public sub with_ref(reference<auto> r) {
        r = new Dbg();
    }
    public sub with_ref_int(reference<auto> r) {
        r = 1;
    }
}
public class Pub {
    private Dbg helper() {
        return new Dbg();
    }
    private:internal Dbg ihelper() {
        return new Dbg();
    }
    Dbg get() {
        return helper();
    }
    Dbg iget() {
        return ihelper();
    }
}
public class PubSub inherits Pub {
    Dbg sget() {
        return helper();
    }
}
""")
        sites = domain_object_sites(code, "qlib/Probe.qm", bases, set())
        # a helper that declares the domain counts only through a definition that gives its value without
        # declaring the domain; a call whose value is the receiver of a call and a callable or a reference that the
        # definition gives no domain object do not count; a non-public helper does not count by itself, only through
        # the public definitions that give its value
        self.assertEqual([("wrapper", "return"), ("forward", "return"), ("chained", "return"),
                          ("hidden_static", "return"), ("via_local", "return"), ("in_value", "return"),
                          ("alias", "return"), ("dom_helper", "return"), ("early", "return"),
                          ("with_cb", "callback:cb"), ("with_cb_value", "callback:cb"),
                          ("with_call_function", "callback:cb"), ("with_ref", "ref:r"), ("Pub::helper", "return"),
                          ("Pub::get", "return"), ("Pub::iget", "return"), ("PubSub::sget", "return")],
                         [(s[2], s[3]) for s in sites])
        self.assertEqual(["returns an object of Dbg that priv_make() returns",
                          "returns an object of Dbg that priv_fwd_a() returns",
                          "returns an object of Dbg that priv_chain() returns",
                          "returns an object of Dbg that Hid::mk() returns", "returns an object of Dbg",
                          "returns a value that contains an object of Dbg that priv_make() returns",
                          "returns an object of Dbg that wrapper() returns",
                          "returns an object of Dbg that priv_dom() returns", "returns an object of Dbg",
                          "passes an object of Dbg to cb, a callable that the caller gives",
                          "passes an object of Dbg to cb, a callable that the caller gives",
                          "passes an object of Dbg to cb, a callable that the caller gives",
                          "assigns an object of Dbg to the reference parameter r", "returns an object of Dbg",
                          "returns an object of Dbg that Pub::helper() returns",
                          "returns an object of Dbg that Pub::ihelper() returns",
                          "returns an object of Dbg that Pub::helper() returns"],
                         [s[4] for s in sites])

    def test_domain_object_call_resolution(self):
        # rule 6: a static method of a class of the domain is followed but not reported, call_function_args() and
        # optional reference parameters count, and a comparison with a reference parameter, a local assigned through
        # the receiver of a call, Class::name() of a class that has no such producer and a bare name() of a method of
        # the class or a base class do not (qore#9125)
        # Ext: a class of another file
        bases = {"Dbg": {"DebugProgram"}, "Other": set(), "Own": set(), "OwnSub": {"Own"}, "NotOwn": set(),
                 "Ext": set()}
        code = rule6_code("""
public class Dbg inherits DebugProgram {
    static Dbg make() {
        return new Dbg();
    }
}
class Other {
    static int priv_make() {
        return 1;
    }
}
public namespace N {
    object sub priv_make() {
        return new Dbg();
    }
    public object sub via_domain_static() {
        return Dbg::make();
    }
    public sub with_call_function_args(code cb) {
        call_function_args(cb, (priv_make(),));
    }
    public sub with_opt_ref(*reference<auto> r) {
        r = new Dbg();
    }
    public sub cmp_ref(reference<auto> r) {
        Dbg d();
        if (r == d) {
            r = 1;
        }
    }
    public int sub recv_local() {
        int id = priv_make().getId();
        return id;
    }
    public auto sub other_static() {
        return Other::priv_make();
    }
    public auto sub ext_static() {
        return Ext::priv_make();
    }
    public auto sub ns_call() {
        return N::priv_make();
    }
}
public class Own {
    private int priv_make() {
        return 1;
    }
    auto own() {
        return priv_make();
    }
}
public class OwnSub inherits Own {
    auto sub_own() {
        return priv_make();
    }
}
public class NotOwn {
    auto fn() {
        return priv_make();
    }
}
""")
        sites = domain_object_sites(code, "qlib/Probe.qm", bases, set())
        self.assertEqual([("via_domain_static", "return"), ("with_call_function_args", "callback:cb"),
                          ("with_opt_ref", "ref:r"), ("ns_call", "return"), ("NotOwn::fn", "return")],
                         [(s[2], s[3]) for s in sites])
        self.assertEqual(["returns an object of Dbg that Dbg::make() returns",
                          "passes an object of Dbg to cb, a callable that the caller gives",
                          "assigns an object of Dbg to the reference parameter r",
                          "returns an object of Dbg that priv_make() returns",
                          "returns an object of Dbg that priv_make() returns"],
                         [s[4] for s in sites])

    def test_domain_object_allowed_stale(self):
        with mock.patch(__name__ + ".qore_sources", return_value=[]):
            self.assertEqual(["DOMAIN_OBJECT_ALLOWED lists qlib/X.qm C (m), which the scan no longer finds"],
                             domain_object_problems({("qlib/X.qm", "C", "m"): "reason"}))

if __name__ == "__main__":
    unittest.main()
