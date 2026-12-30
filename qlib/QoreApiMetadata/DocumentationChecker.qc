# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file DocumentationChecker.qc check for missing documentation comments

/*  DocumentationChecker.qc Copyright 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/

#! @cond nodoc
public namespace QoreApiMetadata {
#! @endcond

#! Rule: a public declaration has no documentation comment
public const DOCRULE_COMMENT = "comment";
#! Rule: a parameter has no <tt>\@param</tt> text
public const DOCRULE_PARAM = "param";
#! Rule: a <tt>\@param</tt> name is not in the signature
public const DOCRULE_PARAM_NAME = "param-name";
#! Rule: a return value has no description
public const DOCRULE_RETURN = "return";
#! Rule: a <tt>\@throw</tt> tag has no exception name or no text
public const DOCRULE_THROW = "throw";
#! Rule: a method that can override a method of a class in another module has no documentation comment
public const DOCRULE_OVERRIDE = "override";
#! Rule: a constructor without parameters, a destructor, or a copy method has no documentation comment
public const DOCRULE_CONSTRUCTOR = "constructor";
#! Rule: an exception thrown in the body has no <tt>\@throw</tt> tag
public const DOCRULE_THROW_NAME = "throw-name";

#! The rules that are checked by default
public const DefaultDocumentationRules = (
    DOCRULE_COMMENT, DOCRULE_PARAM, DOCRULE_PARAM_NAME, DOCRULE_RETURN, DOCRULE_THROW,
);

#! All documentation rules
public const DocumentationRules = DefaultDocumentationRules + (
    DOCRULE_OVERRIDE, DOCRULE_CONSTRUCTOR, DOCRULE_THROW_NAME,
);

#! Something that is missing in the documentation of a public declaration
public hashdecl DocumentationFinding {
    #! The path of the source file as it was given
    string file;
    #! The line of the declaration, starting with 1
    int line;
    #! The kind of the declaration, such as \c "class", \c "method" or \c "enum value"
    string kind;
    #! The name of the declaration with its namespaces and class
    string name;
    #! The rule that the declaration does not follow; see @ref QoreApiMetadata::DocumentationRules "DocumentationRules"
    string rule;
    #! The name of the parameter or exception, if the finding is about one
    *string item;
    #! The description of what is missing, for display after the kind and the name
    string message;
}

#! The result of a documentation check
public hashdecl DocumentationReport {
    #! The number of source files
    int files = 0;
    #! The number of public declarations that were checked
    int checked = 0;
    #! The number of methods that only the \c override rule reports, if the \c comment rule is checked without it
    int unknown_overrides = 0;
    #! What is missing, in the order of the files and their lines
    list<hash<DocumentationFinding>> findings = ();
}

#! A finding with the information that is needed to decide about it when all files are known
hashdecl DocumentationCandidate {
    #! The finding
    hash<DocumentationFinding> finding;
    #! The namespace of the declaration; empty for the root namespace
    string ns;
    #! The path of the class of a method that has no comment
    *string class_name;
    #! The name of a method that has no comment
    *string method_name;
    #! The types of the parameters of a method that has no comment
    *list<string> parameter_types;
}

#! Finds public declarations in %Qore source files without documentation comments, and incomplete comments
/** This is the check of \c qdx \c --check.

    @par Example
    @code{.py}
DocumentationChecker checker();
checker.addFile("MyModule.qm");
hash<DocumentationReport> report = checker.getReport();
map printf("%s:%d: %s %s %s\n", $1.file, $1.line, $1.kind, $1.name, $1.message), report.findings;
    @endcode

    Classes, hashdecls, enums, typedefs, constants, and functions are checked if they and their namespaces are declared
    \c public, with the public methods, members, and constants of the classes, the fields of the hashdecls, and the
    values of the enums.  A namespace is public if one of the files declares it so.  Code between <tt>\@cond</tt> and
    <tt>\@endcond</tt> and declarations with <tt>\@internal</tt> or <tt>\@private</tt> in their comments are not
    checked.  Comments are assigned to declarations as described for
    @ref QoreApiMetadata::AstMetadataExtractor "AstMetadataExtractor".

    @par Rules
    |!Rule|!Default|!Reports
    |\c comment|yes|a declaration without a documentation comment
    |\c param|yes|a parameter without a <tt>\@param</tt> text
    |\c param-name|yes|a <tt>\@param</tt> name that is not in the signature
    |\c return|yes|a method or function with a return type other than \c nothing, without a <tt>\@return</tt> text, \
        and with a description that does not start with "Return" or "Returns"
    |\c throw|yes|a <tt>\@throw</tt> tag without an exception name or without a text
    |\c override|no|a method without a comment in a class with a base class that is not in the files, as the method \
        can override a method that has a comment
    |\c constructor|no|a constructor without parameters, a destructor, or a copy method without a comment
    |\c throw-name|no|a \c throw statement with a literal exception name in the body and without a <tt>\@throw</tt> \
        tag for the name; statements in \c try blocks and in closures are ignored

    A method without a comment is not reported if a base class in the files has a comment for a method with the same
    name and the same parameter types.  Base classes and types are found by their names as %Qore finds them: a name
    with namespaces is the one with this path below any namespace, and a name without namespaces is one in the
    namespace of the class or else in another one.  Types that are not in the files are the same if their names are
    written the same, so a method is reported if one name has namespaces and the other one does not.  A typedef and its
    type count as different types.

    The rules for parameters and return values do not apply to a comment with <tt>\@copydoc</tt>,
    <tt>\@copydetails</tt>, or <tt>\@overload</tt>.

    @note The exceptions that a function can throw are not in its signature and can come from any code that it calls, so
    the check cannot find all missing <tt>\@throw</tt> tags.

    @since %QoreApiMetadata 1.1
*/
public class DocumentationChecker inherits AstMetadataExtractor {
    private:internal {
        #! The rules to check
        hash<string, bool> rules;

        #! The symbols for conditional parsing
        *list<string> defines;

        #! The number of source files
        int files = 0;

        #! The number of checked declarations in each namespace
        hash<string, int> checked = {};

        #! The namespaces that are declared public
        hash<string, bool> public_namespaces = {};

        #! The names of the base classes of each class as they are in the source, by the path of the class
        hash<string, hash<string, bool>> base_classes = {};

        #! The paths of the classes with each unqualified name, in the order of the files
        hash<string, hash<string, bool>> class_paths = {};

        #! The paths of the classes, hashdecls, enums and typedefs with each unqualified name
        hash<string, hash<string, bool>> type_paths = {};

        #! The parameter types of the methods that have comments, by the path of the class and the name of the method
        hash<string, hash<string, list<list<string>>>> documented_methods = {};

        #! What was found
        list<hash<DocumentationCandidate>> candidates = ();

        #! The path of the current file
        string file;

        #! The source of the current file
        hash<AstSourceInfo> src;

        #! The zero-based numbers of the lines between \@cond and \@endcond in the current file
        hash<string, bool> hidden_lines;

        #! The regular expression for a name in a type
        const TypeName = "(?:::)?\\w+(?:::\\w+)*";

        #! The kinds of declarations that are types
        const TypeKinds = ("class", "hashdecl", "enum", "typedef");

        #! The names of the kinds of declarations by the types of the syntax tree nodes
        const Kinds = {
            "class_declaration": "class",
            "hashdecl_declaration": "hashdecl",
            "enum_declaration": "enum",
            "typedef_declaration": "typedef",
            "constant_declaration": "constant",
            "function_declaration": "function",
            "method_declaration": "method",
            "constructor_declaration": "constructor",
            "destructor_declaration": "destructor",
            "copy_method": "copy method",
            "member_declaration": "member",
            "hashdecl_member": "field",
            "enum_member": "enum value",
        };
    }

    #! Creates the object
    /** @param rules the rules to check; see @ref QoreApiMetadata::DocumentationRules "DocumentationRules"
        @param defines the symbols for conditional parsing (<tt>%%ifdef</tt>)

        @throw DOCUMENTATION-RULE-ERROR unknown rule
    */
    constructor(list<string> rules = DefaultDocumentationRules, *list<string> defines) {
        foreach string rule in (rules) {
            if (!inlist(rule, DocumentationRules)) {
                throw "DOCUMENTATION-RULE-ERROR", sprintf("unknown documentation rule %y; expecting one of: %s", rule,
                    DocumentationRules.join(", "));
            }
        }
        self.rules = map {$1: True}, rules;
        self.defines = defines;
    }

    #! Checks a source file
    /** @param path the path of the file

        @throw PARSE-ERROR the file has syntax errors; nothing in it was checked
    */
    addFile(string path) {
        addSource(ReadOnlyFile::readTextFile(path), path);
    }

    #! Checks source code
    /** @param source the source code
        @param path the name for the source in the findings

        @throw PARSE-ERROR the source has syntax errors; nothing in it was checked
    */
    addSource(string source, string path) {
        AstParser parser();
        # as for the documentation: only the code for the given symbols
        parser.setConditionalParsing(True);
        if (defines) {
            parser.setDefines(defines);
        }
        *AstTree tree = parser.parseString(source);
        if (!tree || parser.getErrorCount()) {
            *hash<auto> diagnostic = parser.getDiagnostics()[0];
            throw "PARSE-ERROR", sprintf("cannot parse %y%s", path, diagnostic.message
                ? sprintf(": %s", diagnostic.message)
                : "");
        }

        file = path;
        src = AstMetadataExtractor::getSourceInfo(tree, source);
        hidden_lines = getHiddenLines();
        ++files;
        checkNamespace(tree.getNodesInfo(), "");
    }

    #! Returns the result for all files
    /** @return the result
    */
    hash<DocumentationReport> getReport() {
        hash<DocumentationReport> report({"files": files});
        map report.checked += $1.value, checked.pairIterator(), isPublicNamespace($1.key);
        foreach hash<DocumentationCandidate> candidate in (candidates) {
            if (!isPublicNamespace(candidate.ns)) {
                continue;
            }
            hash<DocumentationFinding> finding = candidate.finding;
            if (candidate.method_name) {
                *string rule = getMethodRule(candidate.class_name, candidate.method_name,
                    candidate.parameter_types);
                if (rule == DOCRULE_OVERRIDE && rules{DOCRULE_COMMENT} && !rules{rule}) {
                    ++report.unknown_overrides;
                }
                if (!rule) {
                    continue;
                }
                finding.rule = rule;
            }
            if (rules{finding.rule}) {
                report.findings += finding;
            }
        }
        return report;
    }

    #! Returns the lines of the current file that are between \@cond and \@endcond
    private:internal hash<string, bool> getHiddenLines() {
        hash<string, bool> rv = {};
        # the first line of each open section
        list<int> open = ();
        foreach hash<auto> comment in (src.comments.iterator()) {
            foreach string line in (comment.text.split("\n")) {
                if (hasCommand(line, "cond")) {
                    push open, comment.first + $#;
                } else if (open && hasCommand(line, "endcond")) {
                    map rv{$1} = True, xrange(pop open, comment.first + $#);
                }
            }
        }
        # a section without an end
        if (open) {
            map rv{$1} = True, xrange(open[0], src.lines.size());
        }
        return rv;
    }

    #! Returns True if a namespace and all namespaces around it are declared public
    private:internal bool isPublicNamespace(string ns) {
        while (ns) {
            if (!public_namespaces{ns}) {
                return False;
            }
            ns = AstMetadataExtractor::namespacePath(ns) ?? "";
        }
        return True;
    }

    #! Returns the rule for a method without a comment, or nothing if a base class has a comment for it
    /** @param class_name the path of the class
        @param method_name the name of the method
        @param types the types of the parameters of the method

        @return the rule, if any
    */
    private:internal *string getMethodRule(string class_name, string method_name, list<string> types) {
        bool unknown = False;
        hash<string, bool> seen{class_name} = True;
        list<string> todo = (class_name,);
        while (todo) {
            string path = shift todo;
            foreach string name in (keys base_classes{path}) {
                *string base = findType(class_paths, name, path);
                if (!base) {
                    unknown = True;
                    continue;
                }
                if (seen{base}) {
                    continue;
                }
                seen{base} = True;
                foreach list<string> documented_types in (documented_methods{base}{method_name}) {
                    if (hasSameTypes(types, class_name, documented_types, base)) {
                        return NOTHING;
                    }
                }
                push todo, base;
            }
        }
        return unknown ? DOCRULE_OVERRIDE : DOCRULE_COMMENT;
    }

    #! Returns True if the methods of two classes have the same parameter types
    /** @param types the parameter types of the first method as they are in the source, without white space
        @param class_name the path of the class of the first method
        @param other_types the parameter types of the second method
        @param other_class_name the path of the class of the second method
    */
    private:internal bool hasSameTypes(list<string> types, string class_name, list<string> other_types,
            string other_class_name) {
        if (types.size() != other_types.size()) {
            return False;
        }
        foreach string type in (types) {
            string other = other_types[$#];
            # the names in the types, such as "hash", "string" and "N::T" in "hash<string,*N::T>", are compared below
            if (regex_subst(type, TypeName, "T", RE_Global) != regex_subst(other, TypeName, "T", RE_Global)) {
                return False;
            }
            list<string> other_names = getTypeNames(other);
            foreach string name in (getTypeNames(type)) {
                if (!isSameType(name, class_name, other_names[$#], other_class_name)) {
                    return False;
                }
            }
        }
        return True;
    }

    #! Returns the names in a type
    private:internal static list<string> getTypeNames(string type) {
        return regex_extract(type, "(" + TypeName + ")", RE_Global) ?? ();
    }

    #! Returns True if two names in the parameter types of methods are the same type
    private:internal bool isSameType(string name, string class_name, string other_name, string other_class_name) {
        *string path = findType(type_paths, name, class_name);
        *string other_path = findType(type_paths, other_name, other_class_name);
        # names of types that are not in the files are the same only if they are written the same
        return path || other_path ? path === other_path : name == other_name;
    }

    #! Finds a type in the files as the parser finds it
    /** @param types the paths of the types by their unqualified names
        @param name the name of the type as it is in the source
        @param class_name the path of the class where the name is used

        @return the path of the type; no value if it is not in the files
    */
    private:internal static *string findType(hash<string, hash<string, bool>> types, string name,
            string class_name) {
        hash<string, bool> paths = types{AstMetadataExtractor::baseName(name)} ?? {};
        # "::A" is in the root namespace
        if (name =~ /^::/) {
            string path = name.substr(2);
            return paths{path} ? path : NOTHING;
        }
        if (name !~ /::/) {
            # the namespace of the class comes first
            *string ns = AstMetadataExtractor::namespacePath(class_name);
            string path = ns ? ns + "::" + name : name;
            if (paths{path}) {
                return path;
            }
        }
        # the first namespace of the name can be in any other one; the one with the fewest around it comes first
        *string rv;
        int depth;
        foreach string path in (keys paths) {
            if (path != name && !path.endsWith("::" + name)) {
                continue;
            }
            int path_depth = path.split("::").size();
            if (!rv || path_depth < depth) {
                rv = path;
                depth = path_depth;
            }
        }
        return rv;
    }

    #! Checks the declarations in a namespace
    private:internal checkNamespace(*list<auto> nodes, string ns) {
        foreach hash<auto> node in (nodes) {
            bool is_public = getAccess(node) == "public";
            string name = getName(node);
            if (node.type == "namespace_declaration") {
                string path = ns;
                # "public namespace A::B" makes both public
                foreach string part in (name.split("::")) {
                    path = path ? path + "::" + part : part;
                    if (is_public) {
                        public_namespaces{path} = True;
                    }
                }
                checkNamespace(node.children, path);
                continue;
            }
            if (!Kinds{node.type}) {
                continue;
            }
            if (inlist(Kinds{node.type}, TypeKinds)) {
                type_paths{AstMetadataExtractor::baseName(name)}{getPath(ns, name)} = True;
            }
            if (node.type == "class_declaration") {
                addClass(node, getPath(ns, name));
            }
            bool checked = is_public && checkDeclaration(node, ns, name);
            # the comments of the methods of all classes are needed for the methods that override them
            if (node.type == "class_declaration") {
                checkMembers(node.children, ns, name, checked);
            } else if (checked) {
                checkMembers(node.children, ns, name, True);
            }
        }
    }

    #! Returns the path of a type
    private:internal static string getPath(string ns, string name) {
        return ns ? ns + "::" + name : name;
    }

    #! Stores the base classes of a class
    /** @param node the syntax tree node of the class
        @param class_name the path of the class
    */
    private:internal addClass(hash<auto> node, string class_name) {
        class_paths{AstMetadataExtractor::baseName(class_name)}{class_name} = True;
        hash<string, bool> bases = base_classes{class_name} ?? {};
        if (*hash<auto> superclasses = AstMetadataExtractor::findChildByType(node, "superclass_list")) {
            foreach hash<auto> superclass in (superclasses.children) {
                if (superclass.type == "superclass") {
                    # the name can have an access modifier, namespaces and type arguments
                    string base = AstMetadataExtractor::nodeText(superclass, src.lines);
                    base =~ s/<.*$//s;
                    bases{(base =~ x/((?:::)?\w+(?:::\w+)*)\s*$/)[0]} = True;
                }
            }
        }
        base_classes{class_name} = bases;
    }

    #! Checks the members of a type
    /** @param nodes the syntax tree nodes in the type
        @param ns the namespace of the type
        @param type_name the name of the type
        @param is_public False if the type is not checked, and only the comments of the methods are registered
    */
    private:internal checkMembers(*list<auto> nodes, string ns, string type_name, bool is_public) {
        foreach hash<auto> node in (nodes) {
            if (node.type == "member_group") {
                *hash<auto> access = AstMetadataExtractor::findChildByType(node, "access_modifier");
                checkMembers(node.children, ns, type_name, is_public && (access.text ?? "public") == "public");
                continue;
            }
            if (!Kinds{node.type}) {
                continue;
            }
            string name = getName(node);
            if (node.type == "method_declaration" && getDoc(node)) {
                documented_methods{getPath(ns, type_name)}{name} += (getParameterTypes(node),);
            }
            if (is_public && (getAccess(node) ?? "public") == "public") {
                checkDeclaration(node, ns, name, type_name);
            }
        }
    }

    #! Checks a public declaration
    /** @param node the syntax tree node
        @param ns the namespace
        @param name the name of the declaration
        @param type_name the name of the type that the declaration is a member of, if any

        @return False if the declaration is excluded from the documentation
    */
    private:internal bool checkDeclaration(hash<auto> node, string ns, string name, *string type_name) {
        if (hidden_lines{node.loc.start_line}) {
            return False;
        }
        *string doc = getDoc(node);
        if (doc && hasCommand(doc, "internal|private")) {
            return False;
        }
        checked{ns} = (checked{ns} ?? 0) + 1;

        string kind = Kinds{node.type};
        bool is_code = inlist(kind, ("function", "method", "constructor", "copy method"));
        hash<DocumentationFinding> info({
            "file": file,
            "line": node.loc.start_line + 1,
            "kind": kind,
            "name": (select (ns, type_name, name), $1).join("::") + (is_code || kind == "destructor" ? "()" : ""),
        });
        if (doc) {
            if (is_code) {
                checkCode(node, ns, info, doc);
            }
            return True;
        }

        info.rule = DOCRULE_COMMENT;
        info.message = "has no documentation comment";
        hash<DocumentationCandidate> candidate({"ns": ns});
        switch (kind) {
            case "method":
                candidate.class_name = getPath(ns, type_name);
                candidate.method_name = name;
                candidate.parameter_types = getParameterTypes(node);
                break;
            case "constructor":
                if (getParameters(node)) {
                    break;
                }
            # fall down to the next case
            case "destructor":
            case "copy method":
                info.rule = DOCRULE_CONSTRUCTOR;
                break;
        }
        candidate.finding = info;
        candidates += candidate;
        return True;
    }

    #! Checks the comment of a function or method
    private:internal checkCode(hash<auto> node, string ns, hash<DocumentationFinding> info, string doc) {
        # the parser of the comments knows only the forms of the tags with "@" and without a direction
        doc =~ s/^([\s*#!\/]*)\\(param|returns?|retval|throws?|exception)\b/$1@$2/gm;
        doc =~ s/@param\s*\[[\s,inout]*\]/@param /g;
        hash<auto> parsed = DocCommentParser::parse(doc);

        # the text of the parameters and the return value is in another comment
        if (!hasCommand(doc, "copydoc|copydetails|overload")) {
            checkParameters(node, ns, info, parsed.params);

            *hash<auto> return_type = AstMetadataExtractor::findChildByField(node, "return_type");
            if (return_type && !parsed.return_description && parsed.description !~ /^returns?\b/i) {
                string type = AstMetadataExtractor::nodeText(return_type, src.lines);
                if (type != "nothing") {
                    addFinding(ns, info, DOCRULE_RETURN, sprintf("has no @return text for the type %y", type));
                }
            }
        }

        if (hasCommand(doc, "(throws?|exception)[ \\t]*(\\*/)?$")) {
            addFinding(ns, info, DOCRULE_THROW, "has a @throw tag without an exception name");
        }
        hash<string, bool> documented = {};
        foreach hash<ThrowInfo> throw_info in (parsed.throws) {
            documented{throw_info.name} = True;
            if (!throw_info.description) {
                addFinding(ns, info, DOCRULE_THROW, sprintf("has no text for @throw %s", throw_info.name),
                    throw_info.name);
            }
        }
        if (rules{DOCRULE_THROW_NAME}) {
            hash<string, bool> thrown = {};
            collectThrows(\thrown, node.children);
            map addFinding(ns, info, DOCRULE_THROW_NAME, sprintf("throws %y without a @throw tag for it", $1), $1),
                keys thrown, !documented{$1};
        }
    }

    #! Checks the \@param tags of a function or method
    private:internal checkParameters(hash<auto> node, string ns, hash<DocumentationFinding> info, hash<auto> docs) {
        # one tag can describe several parameters
        hash<string, string> texts = {};
        foreach hash<auto> doc in (docs.pairIterator()) {
            map texts{$1} = doc.value, doc.key.split(",");
        }

        list<string> names = getParameters(node);
        # the parameter of a copy method is always the original object
        if (info.kind != "copy method") {
            foreach string name in (names) {
                if (!texts{name}) {
                    addFinding(ns, info, DOCRULE_PARAM, sprintf("has no @param text for %y", name), name);
                }
            }
        }
        foreach string name in (keys texts) {
            if (!inlist(name, names) && (name != "..." || !hasMoreArguments(node))) {
                addFinding(ns, info, DOCRULE_PARAM_NAME, sprintf("has @param %s, which is not a parameter", name),
                    name);
            }
        }
    }

    #! Adds a finding about a declaration
    private:internal addFinding(string ns, hash<DocumentationFinding> info, string rule, string message,
            *string item) {
        info.rule = rule;
        info.message = message;
        info.item = item;
        candidates += <DocumentationCandidate>{"finding": info, "ns": ns};
    }

    #! Returns the names of the parameters of a function or method
    private:internal list<string> getParameters(hash<auto> node) {
        # a copy method has its parameters without a list
        hash<auto> parent = AstMetadataExtractor::findChildByType(node, "parameter_list") ?? node;
        list<string> rv();
        map rv += getName($1), parent.children, $1.type == "parameter";
        return rv;
    }

    #! Returns the types of the parameters of a method as they are in the source, without white space
    private:internal list<string> getParameterTypes(hash<auto> node) {
        hash<auto> parent = AstMetadataExtractor::findChildByType(node, "parameter_list") ?? node;
        list<string> rv();
        foreach hash<auto> param in (parent.children) {
            if (param.type == "parameter") {
                *hash<auto> type = AstMetadataExtractor::findChildByField(param, "type");
                string text = type ? AstMetadataExtractor::nodeText(type, src.lines) : "auto";
                text =~ s/\s+//g;
                push rv, text;
            }
        }
        return rv;
    }

    #! Returns True if a function or method takes arguments after its parameters
    private:internal bool hasMoreArguments(hash<auto> node) {
        *hash<auto> params = AstMetadataExtractor::findChildByType(node, "parameter_list");
        if (params && AstMetadataExtractor::nodeText(params, src.lines) =~ /[(,]\s*\.\.\.[\s,]*\)/) {
            return True;
        }
        *hash<auto> body = AstMetadataExtractor::findChildByType(node, "block");
        return body && AstMetadataExtractor::nodeText(body, src.lines) =~ /\bargv\b/;
    }

    #! Collects the literal exception names in throw statements that are not in a try block or closure
    private:internal collectThrows(reference<hash<string, bool>> names, *list<auto> nodes) {
        foreach hash<auto> node in (nodes) {
            if (node.type == "closure_expression") {
                continue;
            }
            if (node.type == "try_statement") {
                collectThrows(\names, select node.children, $1.field != "body");
                continue;
            }
            if (node.type == "throw_statement"
                    && (*hash<auto> err = AstMetadataExtractor::findChildByField(node, "error"))) {
                if (*string name = (AstMetadataExtractor::nodeText(err, src.lines) =~ x/^["']([\w-]+)["']$/)[0]) {
                    names{name} = True;
                }
            }
            collectThrows(\names, node.children);
        }
    }

    #! Returns True if a line of a comment starts with a documentation command
    /** Commands in the text are not commands of the comment, such as <tt>\\@cond</tt> with a backslash before it

        @param comment the comment or a line of it
        @param command the regular expression for the name of the command
    */
    private:internal static bool hasCommand(string comment, string command) {
        return regex(comment, "^[\\s*#!/]*[@\\\\](?:" + command + ")(?!\\w)", RE_MultiLine);
    }

    #! Returns the documentation comment of a declaration
    private:internal *string getDoc(hash<auto> node) {
        return AstMetadataExtractor::findDocComment(src, {
            "line": node.loc.start_line,
            "character": node.loc.start_column,
        });
    }

    #! Returns the name of a declaration
    private:internal string getName(hash<auto> node) {
        switch (node.type) {
            case "constructor_declaration": return "constructor";
            case "destructor_declaration": return "destructor";
            case "copy_method": return "copy";
        }
        *hash<auto> name = AstMetadataExtractor::findChildByField(node, "name");
        return name ? AstMetadataExtractor::nodeText(name, src.lines) : "";
    }

    #! Returns the access modifier of a declaration, if any
    private:internal *string getAccess(hash<auto> node) {
        *hash<auto> modifiers = AstMetadataExtractor::findChildByType(node, "modifiers");
        foreach hash<auto> modifier in (modifiers.children) {
            if (*hash<auto> access = AstMetadataExtractor::findChildByType(modifier, "access_modifier")) {
                return access.text;
            }
        }
        return NOTHING;
    }
}

#! @cond nodoc
} # namespace QoreApiMetadata
#! @endcond
