# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file AstMetadataExtractor.qc Source-level metadata extraction via astparser

/*  AstMetadataExtractor.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Symbol kind constants from astparser (ASTSymbolKind enum)
const ASYK_Namespace = 3;
const ASYK_Class = 5;
const ASYK_Method = 6;
const ASYK_Field = 8;
const ASYK_Constructor = 9;
const ASYK_Enum = 10;
const ASYK_Interface = 11;  # used for hashdecls
const ASYK_Function = 12;
const ASYK_Variable = 13;
const ASYK_Constant = 14;
const ASYK_TypeAlias = 19;  # used for typedef

#! Comment kind constants from astparser (ASTCommentKind enum)
const ACK_Line = 0;
const ACK_Block = 1;
const ACK_DocLine = 2;
const ACK_DocBlock = 3;

#! The source text of a file with its comments, for finding the documentation comments of declarations
hashdecl AstSourceInfo {
    #! The lines of the source
    list<string> lines = ();
    #! The comments that are alone on their lines, by the zero-based number of the last line of each
    hash<string, hash<auto>> comments = {};
}

#! Extracts structured metadata from Qore source files using the astparser module
/** The description of a declaration comes from the documentation comments before it (<tt>#!</tt> lines and
    <tt>/&#42;&#42;</tt> blocks), for all kinds of declarations: classes, methods, members, class constants, hashdecls
    and their fields, enums and their values, constants, and functions.  As in the generated documentation, blank
    lines, other <tt>#</tt> comments and parse directives between the comment and the declaration do not matter; any
    code between them does, so that one comment describes one declaration.  A comment at the end of a line of code,
    such as <tt>#!&lt;</tt>, is not used, and in particular does not describe the next declaration.
*/
public class AstMetadataExtractor {
    #! Extract metadata from a source file
    /** @param path file path to parse
        @param options optional hash with:
        - \c defines: list of define symbols for conditional parsing
        @return NamespaceInfo tree
    */
    static hash<NamespaceInfo> extractFromFile(string path, *hash<auto> options) {
        AstParser parser();
        AstMetadataExtractor::applyOptions(parser, options);
        *AstTree tree = parser.parseFile(path);
        if (!exists tree) {
            return AstMetadataExtractor::emptyRoot();
        }
        string source_text = ReadOnlyFile::readTextFile(path);
        return AstMetadataExtractor::extractFromTree(parser, tree, path, options,
            AstMetadataExtractor::getSourceInfo(tree, source_text));
    }

    #! Extract metadata from a source string
    /** @param source Qore source code
        @param options optional hash with:
        - \c defines: list of define symbols for conditional parsing
        - \c uri: virtual URI for the source (default: "string.q")
        @return NamespaceInfo tree
    */
    static hash<NamespaceInfo> extractFromString(string source, *hash<auto> options) {
        AstParser parser();
        AstMetadataExtractor::applyOptions(parser, options);
        *AstTree tree = parser.parseString(source);
        if (!exists tree) {
            return AstMetadataExtractor::emptyRoot();
        }
        string uri = options.uri ?? "string.q";
        return AstMetadataExtractor::extractFromTree(parser, tree, uri, options,
            AstMetadataExtractor::getSourceInfo(tree, source));
    }

    #! Apply options to the parser
    private static applyOptions(AstParser parser, *hash<auto> options) {
        if (exists options.defines) {
            foreach auto d in (options.defines) {
                parser.addDefine(string(d));
            }
        }
    }

    #! Extract metadata from a parsed tree
    private static hash<NamespaceInfo> extractFromTree(AstParser parser, AstTree tree,
            string uri, *hash<auto> options, hash<AstSourceInfo> src) {
        AstTreeSearcher searcher();

        # get all symbols
        *list<auto> symbols = searcher.findSymbols(tree, uri);
        if (!exists symbols) {
            return AstMetadataExtractor::emptyRoot();
        }

        # collect items into flat buckets keyed by namespace path ("" = root)
        hash<string, list<hash<ClassInfo>>> ns_classes;
        hash<string, list<hash<FunctionInfo>>> ns_functions;
        hash<string, list<hash<ConstantInfo>>> ns_constants;
        hash<string, list<hash<HashdeclInfo>>> ns_hashdecls;
        hash<string, list<hash<EnumInfo>>> ns_enums;

        *string src_file;
        if (exists options.source_file) {
            src_file = string(options.source_file);
        }

        # the CST nodes of the type declarations by their positions; findSymbols() reports enums as ASYK_Constant
        hash<string, hash<auto>> type_nodes = {};
        AstMetadataExtractor::collectTypeNodes(\type_nodes, tree.getNodesInfo());

        # findTypeMembers() finds a type by its unqualified name, so the members of types with the same unqualified
        # name in different namespaces must be read from the declaration of each
        hash<string, int> type_names = {};
        foreach hash<auto> sym in (symbols) {
            if (sym.kind == ASYK_Namespace || sym.kind == ASYK_Class || sym.kind == ASYK_Interface
                    || exists type_nodes{AstMetadataExtractor::positionKey(sym.location.range.start)}) {
                ++type_names{AstMetadataExtractor::baseName(string(sym.name))};
            }
        }

        foreach hash<auto> sym in (symbols) {
            int kind = int(sym.kind);
            # methods and members are extracted with their classes
            if (kind == ASYK_Method || kind == ASYK_Constructor || kind == ASYK_Field) {
                continue;
            }
            string name = string(sym.name);
            hash<auto> range = sym.location.range;
            int line = int(range.start.line);

            # A declaration wrapped in namespace blocks does not receive the doc
            # comment written above it -- the parser gives it to the outermost
            # NAMESPACE -- so recover it from the source.  See
            # findDeferredDocComment().
            *string doc = AstMetadataExtractor::findDocComment(src, range.start)
                ?? AstMetadataExtractor::findDeferredDocComment(src.lines, line);

            *hash<auto> parsed_doc;
            if (exists doc && doc.length()) {
                parsed_doc = DocCommentParser::parse(doc);
            }

            *string ns_path = AstMetadataExtractor::namespacePath(name);
            string ns_key = ns_path ?? "";
            *hash<auto> type_node = type_nodes{AstMetadataExtractor::positionKey(range.start)};
            *list<auto> members;
            if (exists type_node) {
                members = AstMetadataExtractor::getTypeMembers(searcher, tree, uri, name, range, options, src,
                    type_names{AstMetadataExtractor::baseName(name)} > 1);
            }

            switch (kind) {
                case ASYK_Class: {
                    hash<ClassInfo> ci = AstMetadataExtractor::extractClassInfo(
                        name, parsed_doc, src_file, type_node, members, src);
                    if (!exists ns_classes{ns_key}) {
                        ns_classes{ns_key} = ();
                    }
                    ns_classes{ns_key} += ci;
                    break;
                }
                case ASYK_Function: {
                    # get detailed info for this function
                    *list<auto> detailed = searcher.findScopeSymbolsDetailed(
                        tree, uri, line, 0);
                    *hash<auto> func_detail;
                    if (exists detailed) {
                        foreach hash<auto> d in (detailed) {
                            if (string(d.name)
                                    == AstMetadataExtractor::baseName(name)
                                    && int(d.kind) == ASYK_Function) {
                                func_detail = d;
                                break;
                            }
                        }
                    }
                    hash<FunctionInfo> fi =
                        AstMetadataExtractor::buildFunctionInfo(
                            name, doc, parsed_doc, func_detail, src_file);
                    fi.source_line = line;
                    if (!exists ns_functions{ns_key}) {
                        ns_functions{ns_key} = ();
                    }
                    ns_functions{ns_key} += fi;
                    break;
                }
                case ASYK_Constant: {
                    if (exists type_node) {
                        ns_enums{ns_key} += AstMetadataExtractor::extractEnumInfo(name, parsed_doc, src_file,
                            members, src);
                        break;
                    }
                    hash<ConstantInfo> ci =
                        AstMetadataExtractor::buildConstantInfo(
                            name, doc, parsed_doc, src_file);
                    if (!exists ns_constants{ns_key}) {
                        ns_constants{ns_key} = ();
                    }
                    ns_constants{ns_key} += ci;
                    break;
                }
                case ASYK_Interface: {
                    hash<HashdeclInfo> hi =
                        AstMetadataExtractor::extractHashdeclInfo(
                            name, parsed_doc, src_file, type_node, members, src);
                    if (!exists ns_hashdecls{ns_key}) {
                        ns_hashdecls{ns_key} = ();
                    }
                    ns_hashdecls{ns_key} += hi;
                    break;
                }
                case ASYK_Enum: {
                    ns_enums{ns_key} += AstMetadataExtractor::extractEnumInfo(name, parsed_doc, src_file,
                        members, src);
                    break;
                }
            }
        }

        # build namespace tree from flat buckets
        return AstMetadataExtractor::buildNamespaceTree(
            ns_classes, ns_functions, ns_constants, ns_hashdecls, ns_enums);
    }

    #! Build namespace tree from flat namespace-keyed collections
    private static hash<NamespaceInfo> buildNamespaceTree(
            *hash<string, list<hash<ClassInfo>>> ns_classes,
            *hash<string, list<hash<FunctionInfo>>> ns_functions,
            *hash<string, list<hash<ConstantInfo>>> ns_constants,
            *hash<string, list<hash<HashdeclInfo>>> ns_hashdecls,
            *hash<string, list<hash<EnumInfo>>> ns_enums) {
        # collect all namespace paths
        hash<string, bool> all_paths;
        foreach string k in (keys ns_classes) {
            all_paths{k} = True;
        }
        foreach string k in (keys ns_functions) {
            all_paths{k} = True;
        }
        foreach string k in (keys ns_constants) {
            all_paths{k} = True;
        }
        foreach string k in (keys ns_hashdecls) {
            all_paths{k} = True;
        }
        foreach string k in (keys ns_enums) {
            all_paths{k} = True;
        }

        # build NamespaceInfo for each path, sorted longest-first so children
        # are built before parents
        hash<string, hash<NamespaceInfo>> ns_map;
        list<string> paths = ();
        if (all_paths) {
            paths = sort(keys all_paths,
                int sub (string a, string b) {
                    return b.length() <=> a.length();
                });
        }

        foreach string path in (paths) {
            if (path == "") {
                continue;
            }
            string base = AstMetadataExtractor::baseName(path);
            hash<NamespaceInfo> ns({
                "name": base,
                "full_name": path,
            });
            if (exists ns_classes{path}) {
                ns.classes = ns_classes{path};
            }
            if (exists ns_functions{path}) {
                ns.functions = ns_functions{path};
            }
            if (exists ns_constants{path}) {
                ns.constants = ns_constants{path};
            }
            if (exists ns_hashdecls{path}) {
                ns.hashdecls = ns_hashdecls{path};
            }
            if (exists ns_enums{path}) {
                ns.enums = ns_enums{path};
            }
            ns_map{path} = ns;
        }

        # link children to parents
        foreach string path in (paths) {
            if (path == "") {
                continue;
            }
            *string parent_path = AstMetadataExtractor::namespacePath(path);
            if (exists parent_path && exists ns_map{parent_path}) {
                ns_map{parent_path}.namespaces += ns_map{path};
            }
        }

        # build root
        hash<NamespaceInfo> root = AstMetadataExtractor::emptyRoot();
        if (exists ns_classes{""}) {
            root.classes = ns_classes{""};
        }
        if (exists ns_functions{""}) {
            root.functions = ns_functions{""};
        }
        if (exists ns_constants{""}) {
            root.constants = ns_constants{""};
        }
        if (exists ns_hashdecls{""}) {
            root.hashdecls = ns_hashdecls{""};
        }
        if (exists ns_enums{""}) {
            root.enums = ns_enums{""};
        }

        # add top-level namespaces (those without a parent in the map)
        foreach string path in (keys ns_map) {
            *string parent_path = AstMetadataExtractor::namespacePath(path);
            if (!exists parent_path || !exists ns_map{parent_path}) {
                root.namespaces += ns_map{path};
            }
        }

        return root;
    }

    #! Create an empty root namespace
    private static hash<NamespaceInfo> emptyRoot() {
        return <NamespaceInfo>{
            "name": "",
            "full_name": "",
        };
    }

    #! Get the base (unqualified) name from a possibly qualified name
    private static string baseName(string name) {
        int pos = name.rfind("::");
        if (pos >= 0) {
            return name.substr(pos + 2);
        }
        return name;
    }

    #! Get the namespace path from a qualified name (everything before the last ::)
    private static *string namespacePath(string name) {
        int pos = name.rfind("::");
        if (pos >= 0) {
            return name.substr(0, pos);
        }
        return NOTHING;
    }

    #! Extract class info including members
    private static hash<ClassInfo> extractClassInfo(string name, *hash<auto> parsed_doc, *string source_file,
            *hash<auto> class_node, *list<auto> members, hash<AstSourceInfo> src) {
        string base = AstMetadataExtractor::baseName(name);

        *string class_desc;
        if (exists parsed_doc) {
            class_desc = string(parsed_doc.description);
        }
        hash<ClassInfo> ci({
            "name": base,
            "full_name": name,
            "namespace_path": AstMetadataExtractor::namespacePath(name),
            "description": class_desc,
            "source_file": source_file,
        });

        if (exists class_node) {
            hash<auto> type_info =
                AstMetadataExtractor::extractTypeParameterInfo(class_node, src.lines);
            ci.type_parameters = cast<list<string>>(type_info.type_parameters);
            ci.type_parameter_defaults =
                cast<hash<string, string>>(type_info.type_parameter_defaults);
            ci.type_parameter_bounds =
                cast<hash<string, string>>(type_info.type_parameter_bounds);
            AstMetadataExtractor::applyClassCompatibilityInfo(\ci, class_node);
        }

        if (exists members) {
            foreach hash<auto> m in (members) {
                int mkind = int(m.kind);
                switch (mkind) {
                    case ASYK_Method:
                    case ASYK_Constructor:
                    # destructors
                    case ASYK_Function: {
                        hash<MethodInfo> mi = AstMetadataExtractor::buildMethodInfo(m, name, src);
                        if (m.isStatic) {
                            ci.static_methods += mi;
                        } else {
                            ci.instance_methods += mi;
                        }
                        break;
                    }
                    case ASYK_Field: {
                        string f_type = "auto";
                        if (exists m.typeName) {
                            f_type = string(m.typeName);
                        }
                        string f_access = "public";
                        if (exists m.access) {
                            f_access = string(m.access);
                        }
                        hash<MemberInfo> fi({
                            "name": string(m.name),
                            "type_name": f_type,
                            "access": f_access,
                            "is_static": m.isStatic ? True : False,
                        });
                        AstMetadataExtractor::setMemberDescription(\fi.description, m, src);
                        ci.members += TypeMetadata::enrichMember(fi);
                        break;
                    }
                    case ASYK_Constant: {
                        hash<ConstantInfo> cst({
                            "name": string(m.name),
                            "full_name": name + "::" + string(m.name),
                        });
                        AstMetadataExtractor::setMemberDescription(\cst.description, m, src);
                        ci.constants += cst;
                        break;
                    }
                }
            }
        }

        return TypeMetadata::enrichClass(ci);
    }

    #! Build a MethodInfo from a type member detail hash
    private static hash<MethodInfo> buildMethodInfo(hash<auto> m, string class_name,
            hash<AstSourceInfo> src) {
        string method_name = string(m.name);
        string full_name = class_name + "::" + method_name;

        # build params
        list<hash<ParameterInfo>> params = ();
        if (exists m.params) {
            foreach hash<auto> p in (m.params) {
                string p_name = string(p.name);
                string p_type = "auto";
                if (exists p.typeName) {
                    p_type = string(p.typeName);
                }
                *string p_default;
                if (exists p.defaultVal) {
                    p_default = string(p.defaultVal);
                }
                hash<ParameterInfo> pi({
                    "name": p_name,
                    "type_name": p_type,
                    "default_value": p_default,
                });
                params += TypeMetadata::enrichParameter(pi);
            }
        }

        # parse method doc comment if available
        *hash<auto> method_doc;
        if (*string doc = AstMetadataExtractor::findDocComment(src, m.location.range.start)) {
            method_doc = DocCommentParser::parse(doc);
            # match param descriptions
            foreach hash<ParameterInfo> p in (\params) {
                if (exists method_doc.params{p.name}) {
                    p.description = string(method_doc.params{p.name});
                }
            }
        }

        # build signature
        *string ret_type;
        if (exists m.returnType) {
            ret_type = string(m.returnType);
        }
        string sig = AstMetadataExtractor::buildSignature(
            ret_type, method_name, params);
        bool is_const_method = exists m.isConstMethod && m.isConstMethod ? True : False;
        if (is_const_method) {
            sig += " const";
        }

        # extract doc fields into typed locals
        *string meth_desc;
        *string meth_ret_desc;
        *list<hash<ThrowInfo>> meth_throws;
        *string meth_since;
        *list<string> meth_see;
        bool meth_depr = False;
        *string meth_depr_reason;
        if (exists method_doc) {
            meth_desc = string(method_doc.description);
            if (exists method_doc.return_description) {
                meth_ret_desc = string(method_doc.return_description);
            }
            if (exists method_doc.throws) {
                meth_throws = cast<list<hash<ThrowInfo>>>(method_doc.throws);
            }
            if (exists method_doc.since) {
                meth_since = string(method_doc.since);
            }
            if (method_doc.see_also.size()) {
                meth_see = cast<list<string>>(method_doc.see_also);
            }
            if (exists method_doc.deprecated) {
                meth_depr = True;
                if (method_doc.deprecated.typeCode() == NT_STRING) {
                    meth_depr_reason = string(method_doc.deprecated);
                }
            }
        }

        string meth_access = "public";
        if (exists m.access) {
            meth_access = string(m.access);
        }

        hash<MethodInfo> info({
            "name": method_name,
            "full_name": full_name,
            "signature": sig,
            "return_type": ret_type,
            "description": meth_desc,
            "return_description": meth_ret_desc,
            "params": params,
            "named_callable": AstMetadataExtractor::isNamedCallable(params),
            "named_parameters": AstMetadataExtractor::extractNamedParams(params),
            "throws": meth_throws,
            "access": meth_access,
            "is_static": m.isStatic ? True : False,
            "is_const_method": is_const_method,
            "is_deprecated": meth_depr,
            "deprecated_reason": meth_depr_reason,
            "since": meth_since,
            "see_also": meth_see,
            "source_line": int(m.location.range.start.line),
        });
        return TypeMetadata::enrichMethod(info);
    }

    #! Build a FunctionInfo from symbol data
    private static hash<FunctionInfo> buildFunctionInfo(string name, *string doc,
            *hash<auto> parsed_doc, *hash<auto> detail, *string source_file) {
        string base = AstMetadataExtractor::baseName(name);

        list<hash<ParameterInfo>> params = ();
        *string return_type;

        if (exists detail) {
            if (exists detail.returnType) {
                return_type = string(detail.returnType);
            }
            if (exists detail.params) {
                foreach hash<auto> p in (detail.params) {
                    string p_name = string(p.name);
                    string p_type = "auto";
                    if (exists p.typeName) {
                        p_type = string(p.typeName);
                    }
                    *string p_default;
                    if (exists p.defaultVal) {
                        p_default = string(p.defaultVal);
                    }
                    hash<ParameterInfo> pi({
                        "name": p_name,
                        "type_name": p_type,
                        "default_value": p_default,
                    });
                    # match param description from doc
                    if (exists parsed_doc
                            && exists parsed_doc.params{p_name}) {
                        pi.description =
                            string(parsed_doc.params{p_name});
                    }
                    params += TypeMetadata::enrichParameter(pi);
                }
            }
        }

        string sig = AstMetadataExtractor::buildSignature(return_type, base, params);

        *string func_desc;
        *string func_ret_desc;
        *string func_since;
        *list<string> func_see;
        *list<hash<ThrowInfo>> func_throws;
        bool func_depr = False;
        if (exists parsed_doc) {
            func_desc = string(parsed_doc.description);
            if (exists parsed_doc.return_description) {
                func_ret_desc = string(parsed_doc.return_description);
            }
            if (exists parsed_doc.since) {
                func_since = string(parsed_doc.since);
            }
            if (parsed_doc.see_also.size()) {
                func_see = cast<list<string>>(parsed_doc.see_also);
            }
            if (exists parsed_doc.throws) {
                func_throws = cast<list<hash<ThrowInfo>>>(parsed_doc.throws);
            }
            if (exists parsed_doc.deprecated) {
                func_depr = True;
            }
        }

        hash<FunctionInfo> info({
            "name": base,
            "full_name": name,
            "namespace_path": AstMetadataExtractor::namespacePath(name),
            "signature": sig,
            "return_type": return_type,
            "description": func_desc,
            "return_description": func_ret_desc,
            "params": params,
            "named_callable": AstMetadataExtractor::isNamedCallable(params),
            "named_parameters": AstMetadataExtractor::extractNamedParams(params),
            "throws": func_throws,
            "is_deprecated": func_depr,
            "since": func_since,
            "see_also": func_see,
            "source_file": source_file,
        });
        return TypeMetadata::enrichFunction(info);
    }

    #! Build a ConstantInfo from symbol data
    private static hash<ConstantInfo> buildConstantInfo(string name, *string doc,
            *hash<auto> parsed_doc, *string source_file) {
        *string const_desc;
        if (exists parsed_doc) {
            const_desc = string(parsed_doc.description);
        }
        return <ConstantInfo>{
            "name": AstMetadataExtractor::baseName(name),
            "full_name": name,
            "description": const_desc,
            "source_file": source_file,
        };
    }

    #! Extract hashdecl info including members
    private static hash<HashdeclInfo> extractHashdeclInfo(string name, *hash<auto> parsed_doc, *string source_file,
            *hash<auto> hashdecl_node, *list<auto> members, hash<AstSourceInfo> src) {
        string base = AstMetadataExtractor::baseName(name);

        *string hd_desc;
        if (exists parsed_doc) {
            hd_desc = string(parsed_doc.description);
        }
        hash<HashdeclInfo> hi({
            "name": base,
            "full_name": name,
            "namespace_path": AstMetadataExtractor::namespacePath(name),
            "description": hd_desc,
            "source_file": source_file,
        });

        if (exists hashdecl_node) {
            hash<auto> type_info =
                AstMetadataExtractor::extractTypeParameterInfo(hashdecl_node, src.lines);
            hi.type_parameters = cast<list<string>>(type_info.type_parameters);
            hi.type_parameter_defaults =
                cast<hash<string, string>>(type_info.type_parameter_defaults);
            hi.type_parameter_bounds =
                cast<hash<string, string>>(type_info.type_parameter_bounds);
            *hash<auto> superclass_list =
                AstMetadataExtractor::findChildByType(hashdecl_node, "superclass_list");
            if (exists superclass_list) {
                *hash<auto> superclass =
                    AstMetadataExtractor::findChildByType(superclass_list, "superclass");
                if (exists superclass) {
                    hi.parent_name = AstMetadataExtractor::nodeText(superclass, src.lines);
                }
            }
        }

        if (exists members) {
            foreach hash<auto> m in (members) {
                string m_type = "auto";
                if (exists m.typeName) {
                    m_type = string(m.typeName);
                }
                hash<MemberInfo> mi({
                    "name": string(m.name),
                    "type_name": m_type,
                });
                AstMetadataExtractor::setMemberDescription(\mi.description, m, src);
                hi.members += TypeMetadata::enrichMember(mi);
            }
        }

        return TypeMetadata::enrichHashdecl(hi);
    }

    #! Extract formal type parameter metadata from a class or hashdecl CST node
    private static hash<auto> extractTypeParameterInfo(hash<auto> declaration_node,
            *list<string> source_lines) {
        list<string> params = ();
        hash<string, string> defaults = {};
        hash<string, string> bounds = {};
        *hash<auto> type_params =
            AstMetadataExtractor::findChildByField(declaration_node,
                "type_parameters");
        if (!exists type_params || !exists type_params.children) {
            return {
                "type_parameters": params,
                "type_parameter_defaults": defaults,
                "type_parameter_bounds": bounds,
            };
        }

        foreach hash<auto> param in (type_params.children) {
            if (!exists param.type || string(param.type) != "type_parameter") {
                continue;
            }
            *hash<auto> name_node =
                AstMetadataExtractor::findChildByField(param, "name");
            if (!exists name_node) {
                continue;
            }
            string name = AstMetadataExtractor::nodeText(name_node, source_lines);
            params += name;

            *hash<auto> default_node =
                AstMetadataExtractor::findChildByField(param, "default");
            if (exists default_node) {
                defaults{name} = AstMetadataExtractor::nodeText(default_node, source_lines);
            }

            *hash<auto> bound_node =
                AstMetadataExtractor::findChildByField(param, "bound");
            if (exists bound_node) {
                bounds{name} = AstMetadataExtractor::nodeText(bound_node, source_lines);
            }
        }

        return {
            "type_parameters": params,
            "type_parameter_defaults": defaults,
            "type_parameter_bounds": bounds,
        };
    }

    #! Apply generic raw-compatibility metadata from a class CST node
    private static applyClassCompatibilityInfo(reference<hash<ClassInfo>> result,
            hash<auto> class_node) {
        *hash<auto> attrs =
            AstMetadataExtractor::findChildByType(class_node,
                "class_compatibility_attributes");
        if (!exists attrs || !exists attrs.children) {
            return;
        }

        foreach hash<auto> attr in (attrs.children) {
            if (!exists attr.type
                    || string(attr.type) != "class_compatibility_attribute") {
                continue;
            }
            *hash<auto> name_node =
                AstMetadataExtractor::findChildByField(attr, "name");
            if (!exists name_node) {
                continue;
            }
            switch (AstMetadataExtractor::nodeText(name_node)) {
                case "legacy_raw":
                    result.raw_accepts_parameterized = True;
                    result.raw_construction_defaults_to_auto = True;
                    break;
                case "legacy_raw_accepts":
                    result.raw_accepts_parameterized = True;
                    break;
                case "legacy_raw_construct":
                    result.raw_construction_defaults_to_auto = True;
                    break;
            }
        }
    }

    #! Returns the first child with the given CST field name
    private static *hash<auto> findChildByField(hash<auto> node, string field) {
        if (!exists node.children) {
            return NOTHING;
        }
        foreach hash<auto> child in (node.children) {
            if (exists child.field && string(child.field) == field) {
                return child;
            }
        }
        return NOTHING;
    }

    #! Returns the first direct child with the given CST node type
    private static *hash<auto> findChildByType(hash<auto> node, string type) {
        if (!exists node.children) {
            return NOTHING;
        }
        foreach hash<auto> child in (node.children) {
            if (exists child.type && string(child.type) == type) {
                return child;
            }
        }
        return NOTHING;
    }

    #! Split source text into lines for location-based CST text extraction
    private static list<string> sourceLines(string source_text) {
        return source_text.split("\n");
    }

    #! Returns the source text and its comments
    private static hash<AstSourceInfo> getSourceInfo(AstTree tree, string source_text) {
        hash<AstSourceInfo> src({"lines": AstMetadataExtractor::sourceLines(source_text)});
        foreach hash<auto> comment in (tree.getComments()) {
            # the comment positions start at 1
            int first = comment.loc.firstLine - 1;
            int last = comment.loc.lastLine - 1;
            # a comment that has code before or after it on its lines does not describe the next declaration
            list<string> comment_lines = comment.text.split("\n");
            if (trim(src.lines[first]).equalPartial(trim(comment_lines[0]))
                    && trim(src.lines[last]) == trim(comment_lines.last())) {
                src.comments{last} = {"first": first, "kind": comment.kind, "text": comment.text};
            }
        }
        return src;
    }

    #! Returns the documentation comment of a declaration
    /** This finds the comments of all kinds of declarations; see
        @ref QoreApiMetadata::AstMetadataExtractor "AstMetadataExtractor" for the rules, which are those of \c qdx.
        A comment above the namespace blocks around a declaration is found by findDeferredDocComment().

        @param src the source of the declaration
        @param start the zero-based start position of the declaration

        @return the documentation comments immediately before the declaration, joined with line breaks, or
        @ref nothing if there are none
    */
    private static *string findDocComment(hash<AstSourceInfo> src, hash<auto> start) {
        # only the first declaration on a line is described by the comment on the lines above it; the start column is
        # a byte offset
        string line = src.lines[start.line];
        string prefix = trim(binary_to_string(binary(line).substr(0, start.character), line.encoding()));
        if (prefix && prefix !~ /^((public|private(:internal|:hierarchy)?|static)\s*)+$/) {
            # a block comment directly before the declaration on its line
            return (prefix =~ x/(\/\*\*(?!<)(?:(?!\*\/).)*\*\/)$/)[0];
        }

        list<string> docs = ();
        for (int i = start.line - 1; i >= 0; --i) {
            string text = trim(src.lines[i]);
            # blank lines and parse directives are skipped
            if (!text || text[0] == "%") {
                continue;
            }
            *hash<auto> comment = src.comments{i};
            if (!comment || comment.kind == ACK_Block) {
                break;
            }
            i = comment.first;
            if (comment.kind == ACK_Line) {
                continue;
            }
            # "#!<" describes the declaration before the comment
            if (comment.text =~ /^(#!|\/\*\*)</) {
                break;
            }
            # the text of another subject, such as the file or a group of declarations
            if (comment.text =~
                    /^(#!|\/\*\*)\s*[@\\](file|mainpage|page|subpage|defgroup|addtogroup|name|[{}])(\W|$)/) {
                break;
            }
            # the markers of a conditional section are not documentation
            if (comment.text =~ /^#!\s*[@\\](cond|endcond)\b/) {
                continue;
            }
            unshift docs, comment.text;
        }
        return docs ? docs.join("\n") : NOTHING;
    }

    #! Sets the description of a member of a type from its documentation comment, if any
    private static setMemberDescription(reference<*string> result, hash<auto> member, hash<AstSourceInfo> src) {
        if (*string doc = AstMetadataExtractor::findDocComment(src, member.location.range.start)) {
            string description = DocCommentParser::parse(doc).description;
            if (description) {
                result = description;
            }
        }
    }

    #! Returns the hash key for a zero-based source position
    private static string positionKey(hash<auto> start) {
        return start.line + ":" + start.character;
    }

    #! Collects the CST nodes of all type declarations, in namespaces and classes also, by their positions
    private static collectTypeNodes(reference<hash<string, hash<auto>>> type_nodes, *list<auto> nodes) {
        foreach hash<auto> n in (nodes) {
            switch (n.type) {
                case "class_declaration":
                case "hashdecl_declaration":
                case "enum_declaration":
                    type_nodes{n.loc.start_line + ":" + n.loc.start_column} = n;
                    break;
                case "namespace_declaration":
                case "member_group":
                    break;
                default:
                    continue;
            }
            AstMetadataExtractor::collectTypeNodes(\type_nodes, n.children);
        }
    }

    #! Returns the members of a type
    /** @param searcher the searcher for the tree
        @param tree the tree of the source
        @param uri the URI of the source
        @param name the name of the type
        @param range the range of the declaration of the type in the source
        @param options the extraction options
        @param src the source
        @param ambiguous if other types or namespaces in the source have the same unqualified name

        @return the members, with their positions in the source
    */
    private static *list<auto> getTypeMembers(AstTreeSearcher searcher, AstTree tree, string uri, string name,
            hash<auto> range, *hash<auto> options, hash<AstSourceInfo> src, bool ambiguous) {
        string base = AstMetadataExtractor::baseName(name);
        if (ambiguous) {
            # parse the declaration alone, at its position in the source
            string source = strmul("\n", range.start.line) + strmul(" ", range.start.character)
                + AstMetadataExtractor::sourceText({
                    "loc": {
                        "start_line": range.start.line,
                        "start_column": range.start.character,
                        "end_line": range.end.line,
                        "end_column": range.end.character,
                    },
                }, src.lines);
            AstParser parser();
            AstMetadataExtractor::applyOptions(parser, options);
            *AstTree type_tree = parser.parseString(source);
            if (type_tree) {
                tree = type_tree;
            }
        }
        return searcher.findTypeMembers(tree, uri, base, False);
    }

    #! A doc comment separated from its declaration only by namespace declarations
    /** Qore's own convention wraps a documented declaration in one or more namespace
        blocks, with the comment written above the whole group:

        @code
        #! The base class for Qorus services
        /** ... *<!-- -->/
        public namespace OMQ {
        public namespace UserApi {
        public namespace Service {
        public class QorusService inherits ServiceApi {
        @endcode

        The parser attaches that comment to the OUTERMOST namespace, so the class
        reports no \c docComment of its own and reached the metadata with no
        description at all.  That is why hovering a Qorus base class -- \c QorusService,
        \c QorusWorkflow, \c QorusJob, every step base class, and the \c ServiceApi /
        \c JobApi / \c WorkflowApi trio -- showed nothing but the name the reader
        already had under the cursor.

        Qorus's doxygen filter defers doc comments past namespace declarations for
        exactly this reason, so the generated API documentation has always shown these
        descriptions; only the metadata was missing them.  This applies the same rule,
        which is what makes the two agree.

        The comment is claimed only when the chain is unbroken -- the comment, then
        nothing but namespace openings (blank lines aside), then the declaration -- so a
        namespace carrying its own documentation ahead of other content is unaffected,
        and only the FIRST declaration inside a namespace group can claim one.

        @param source_lines the declaration's source file, split into lines
        @param line the 0-based line the declaration starts on

        @return the raw comment text, in the same form the parser supplies, or
            @ref nothing if there is no such comment
    */
    private static *string findDeferredDocComment(*list<string> source_lines, int line) {
        if (!exists source_lines || line <= 0 || line >= source_lines.size()) {
            return NOTHING;
        }

        # walk back over the namespace openings; at least one must be present, or the
        # declaration simply has no comment and there is nothing to recover
        int i = line - 1;
        bool saw_namespace = False;
        while (i >= 0) {
            string txt = trim(source_lines[i]);
            if (!txt.val()) {
                --i;
                continue;
            }
            if (txt.regex("^(public[[:space:]]+)?namespace[[:space:]]+[A-Za-z_]")) {
                saw_namespace = True;
                --i;
                continue;
            }
            break;
        }
        if (!saw_namespace || i < 0) {
            return NOTHING;
        }

        # `i` must now be the last line of a comment block
        int end = i;
        int start = i;
        if (source_lines[start].find("*/") >= 0) {
            while (start >= 0 && source_lines[start].find("/**") < 0) {
                --start;
            }
            if (start < 0) {
                return NOTHING;
            }
        }
        # take any contiguous "#" comment lines above the block as part of it
        int c = start - 1;
        while (c >= 0 && trim(source_lines[c]).regex("^#")) {
            --c;
        }
        start = c + 1;

        # only a DOC comment counts; a plain remark above a namespace is not one
        string first = trim(source_lines[start]);
        if (!first.regex("^(#!|/\\*\\*)")) {
            return NOTHING;
        }

        string rv = source_lines[start];
        for (int k = start + 1; k <= end; ++k) {
            rv += "\n" + source_lines[k];
        }
        return rv;
    }

    #! Extract exact source text for a CST node location
    private static *string sourceText(hash<auto> node, *list<string> source_lines) {
        if (!exists source_lines || !exists node.loc) {
            return NOTHING;
        }
        int start_line = int(node.loc.start_line);
        int start_column = int(node.loc.start_column);
        int end_line = int(node.loc.end_line);
        int end_column = int(node.loc.end_column);

        if (start_line < 0 || end_line < start_line
                || start_line >= source_lines.size()
                || end_line >= source_lines.size()) {
            return NOTHING;
        }

        if (start_line == end_line) {
            return source_lines[start_line].substr(start_column,
                end_column - start_column);
        }

        string rv = source_lines[start_line].substr(start_column);
        for (int i = start_line + 1; i < end_line; ++i) {
            rv += "\n" + source_lines[i];
        }
        rv += "\n" + source_lines[end_line].substr(0, end_column);
        return rv;
    }

    #! Returns the source text for a CST node, reconstructing it from children when needed
    private static string nodeText(hash<auto> node, *list<string> source_lines) {
        if (exists node.text) {
            return string(node.text);
        }
        *string exact = AstMetadataExtractor::sourceText(node, source_lines);
        if (exists exact) {
            return exact;
        }

        if (exists node.type && string(node.type) == "scoped_identifier"
                && exists node.children) {
            list<string> parts = ();
            foreach hash<auto> child in (node.children) {
                parts += AstMetadataExtractor::nodeText(child, source_lines);
            }
            return parts.join("::");
        }

        if (exists node.type && string(node.type) == "generic_type"
                && exists node.children && node.children.size() > 0) {
            string base = AstMetadataExtractor::nodeText(node.children[0], source_lines);
            list<string> args = ();
            for (int i = 1; i < node.children.size(); ++i) {
                args += AstMetadataExtractor::nodeText(node.children[i], source_lines);
            }
            return base + "<" + args.join(", ") + ">";
        }

        string rv = "";
        if (exists node.children) {
            foreach hash<auto> child in (node.children) {
                rv += AstMetadataExtractor::nodeText(child, source_lines);
            }
        }
        return rv;
    }

    #! Extract enum info including values
    private static hash<EnumInfo> extractEnumInfo(string name, *hash<auto> parsed_doc, *string source_file,
            *list<auto> members, hash<AstSourceInfo> src) {
        string base = AstMetadataExtractor::baseName(name);

        *string enum_desc;
        if (exists parsed_doc) {
            enum_desc = string(parsed_doc.description);
        }
        hash<EnumInfo> ei({
            "name": base,
            "full_name": name,
            "namespace_path": AstMetadataExtractor::namespacePath(name),
            "description": enum_desc,
            "source_file": source_file,
        });

        if (exists members) {
            foreach hash<auto> m in (members) {
                hash<EnumValueInfo> vi({
                    "name": string(m.name),
                });
                AstMetadataExtractor::setMemberDescription(\vi.description, m, src);
                ei.values += vi;
            }
        }

        return ei;
    }

    #! Build a human-readable signature string
    private static string buildSignature(*string return_type, string name,
            list<hash<ParameterInfo>> params) {
        string sig = "";
        if (exists return_type && return_type.length()) {
            sig += return_type + " ";
        }
        sig += name + "(";
        for (int i = 0; i < params.size(); ++i) {
            if (i > 0) {
                sig += ", ";
            }
            hash<ParameterInfo> p = params[i];
            sig += p.type_name + " " + p.name;
            if (exists p.default_value) {
                sig += " = " + p.default_value;
            }
        }
        sig += ")";
        return sig;
    }

    #! Return parameter names that are valid in named-argument calls
    private static list<string> extractNamedParams(list<hash<ParameterInfo>> params) {
        list<string> names = ();
        foreach hash<ParameterInfo> p in (params) {
            if (p.type_name == "..." || p.name == "...") {
                break;
            }
            if (p.name.length()) {
                names += p.name;
            }
        }
        return names;
    }

    #! Source variants are named-callable unless they are varargs-only
    private static bool isNamedCallable(list<hash<ParameterInfo>> params) {
        return params.size() != 1 || (params[0].type_name != "..." && params[0].name != "...");
    }
}

#! @cond nodoc
} # namespace QoreApiMetadata
#! @endcond
