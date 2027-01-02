# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file SymbolMerger.qc Merge metadata from multiple extraction pipelines

/*  SymbolMerger.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Merges metadata from reflection, astparser, and qpp doc index pipelines
/** Priority for documentation:
    - astparser (source-level) is preferred first
    - qpp doc index (builtin docs from .meta.json) as fallback
    - reflection provides structure but no documentation

    Priority for structural information (types, params, access):
    - reflection is authoritative
    - astparser fills in where reflection is missing
*/
public class SymbolMerger {
    #! Merge metadata from all pipelines
    /** @param reflection_meta structural metadata from reflection
        @param ast_meta optional source-level metadata from astparser
        @param doc_index optional qpp .meta.json index from QppDocIndex
        @param checkpoint optional callback called without arguments between symbols when enriching the
        reflection tree. An exception from it stops the merge and propagates to the caller.
        @return enriched NamespaceInfo tree with documentation merged in
    */
    static hash<NamespaceInfo> merge(hash<NamespaceInfo> reflection_meta,
            *hash<NamespaceInfo> ast_meta,
            *hash<string, hash<auto>> doc_index, *code checkpoint) {
        # flatten AST metadata into qualified-name-keyed lookup tables
        hash<string, hash<auto>> ast_classes();
        hash<string, hash<auto>> ast_functions();
        hash<string, hash<auto>> ast_constants();
        hash<string, hash<auto>> ast_hashdecls();
        hash<string, hash<auto>> ast_enums();
        hash<string, hash<auto>> ast_methods();
        hash<string, string> ast_namespace_docs = {};

        if (exists ast_meta) {
            SymbolMerger::flattenNamespace(ast_meta, \ast_classes,
                \ast_functions, \ast_constants, \ast_hashdecls, \ast_enums,
                \ast_methods, \ast_namespace_docs);
        }

        if (!exists doc_index) {
            doc_index = {};
        }

        # walk the reflection tree and enrich with docs
        return SymbolMerger::enrichNamespace(reflection_meta, ast_classes,
            ast_functions, ast_constants, ast_hashdecls, ast_enums,
            ast_methods, ast_namespace_docs, doc_index, checkpoint);
    }

    #! Returns the pseudo-classes of the basic types from a qpp doc index
    /** Pseudo-classes, such as \c \<string\> for strings, are not in the namespaces that reflection extracts; their
        methods can be called on all values of their types, and the methods of \c \<value\> on all values.

        @param doc_index the qpp .meta.json index from QppDocIndex

        @return the pseudo-classes with their documentation, named like \c "<string>"

        @par Example:
        @code{.py}
hash<string, hash<auto>> doc_index = QppDocIndex::buildFromDirectory(metadata_dir);
# the methods that can be called on strings, such as "size"
list<string> string_methods = map $1.name, (select SymbolMerger::extractPseudoClasses(doc_index),
    $1.name == "<string>")[0].instance_methods;
        @endcode

        @since %Qore 3.0
    */
    static list<hash<ClassInfo>> extractPseudoClasses(hash<string, hash<auto>> doc_index) {
        list<hash<ClassInfo>> result = ();
        foreach hash<auto> i in (doc_index.pairIterator()) {
            hash<auto> qpp = i.value;
            if (!i.key.equalPartial("<") || i.key.find("::") >= 0 || qpp.symbol_type != "class") {
                continue;
            }
            hash<ClassInfo> ci({
                "name": i.key,
                "full_name": i.key,
                "is_final": qpp.is_final ? True : False,
            });
            if (qpp.parents) {
                ci.parents = cast<list<string>>(map string($1), qpp.parents);
            }
            if (exists qpp.description) {
                *hash<auto> parsed = DocCommentParser::parse(string(qpp.description));
                if (exists parsed && parsed.description.length()) {
                    ci.description = string(parsed.description);
                }
            }
            foreach hash<auto> m in (qpp.instance_methods) {
                ci.instance_methods += SymbolMerger::makeQppMethod(ci.name, m);
            }
            foreach hash<auto> m in (qpp.static_methods) {
                ci.static_methods += SymbolMerger::makeQppMethod(ci.name, m);
            }
            result += ci;
        }
        return result;
    }

    #! Returns the metadata of a method from its qpp metadata, with its documentation
    private static hash<MethodInfo> makeQppMethod(string class_name, hash<auto> qpp) {
        hash<MethodInfo> mi({
            "name": qpp.name,
            "full_name": class_name + "::" + qpp.name,
            "signature": qpp.signature ?? "",
            "return_type": qpp.return_type,
            "return_type_info": qpp.return_type_info,
            "named_callable": qpp.named_callable ? True : False,
            "access": qpp.access ?? "public",
            "is_static": qpp.is_static ? True : False,
            "is_abstract": qpp.is_abstract ? True : False,
        });
        if (qpp.named_parameters) {
            mi.named_parameters = cast<list<string>>(map string($1), qpp.named_parameters);
        }
        foreach hash<auto> p in (qpp.params) {
            hash<ParameterInfo> pi({
                "name": p.name,
                "type_name": p.type_name ?? "auto",
                "type_info": p.type_info,
            });
            if (exists p.default_value) {
                pi.default_value = string(p.default_value);
            }
            mi.params += pi;
        }
        SymbolMerger::applyQppMethodDocs(\mi, qpp);
        return mi;
    }

    #! Flatten a NamespaceInfo tree into qualified-name-keyed hashes
    private static flattenNamespace(hash<NamespaceInfo> ns,
            reference<hash<string, hash<auto>>> classes,
            reference<hash<string, hash<auto>>> functions,
            reference<hash<string, hash<auto>>> constants,
            reference<hash<string, hash<auto>>> hashdecls,
            reference<hash<string, hash<auto>>> enums,
            reference<hash<string, hash<auto>>> methods,
            reference<hash<string, string>> namespace_docs) {
        if (ns.description) {
            namespace_docs{ns.full_name} = ns.description;
        }
        foreach hash<ClassInfo> c in (ns.classes) {
            classes{c.full_name} = c;
            # also index methods
            foreach hash<MethodInfo> m in (c.instance_methods + c.static_methods) {
                if (exists methods{m.full_name}) {
                    # the methods are indexed by name, so the line of one of several variants is not known
                    remove m.source_line;
                }
                methods{m.full_name} = m;
            }
        }
        foreach hash<FunctionInfo> f in (ns.functions) {
            functions{f.full_name} = f;
        }
        foreach hash<ConstantInfo> c in (ns.constants) {
            constants{c.full_name} = c;
        }
        foreach hash<HashdeclInfo> h in (ns.hashdecls) {
            hashdecls{h.full_name} = h;
        }
        foreach hash<EnumInfo> e in (ns.enums) {
            enums{e.full_name} = e;
        }
        # recurse into child namespaces
        foreach hash<NamespaceInfo> child in (ns.namespaces) {
            SymbolMerger::flattenNamespace(child, \classes, \functions,
                \constants, \hashdecls, \enums, \methods, \namespace_docs);
        }
    }

    #! Enrich a namespace tree with documentation from AST and doc index
    private static hash<NamespaceInfo> enrichNamespace(
            hash<NamespaceInfo> ns,
            hash<string, hash<auto>> ast_classes,
            hash<string, hash<auto>> ast_functions,
            hash<string, hash<auto>> ast_constants,
            hash<string, hash<auto>> ast_hashdecls,
            hash<string, hash<auto>> ast_enums,
            hash<string, hash<auto>> ast_methods,
            hash<string, string> ast_namespace_docs,
            hash<string, hash<auto>> doc_index, *code checkpoint) {
        hash<NamespaceInfo> result = ns;
        if (*string desc = ast_namespace_docs{ns.full_name}) {
            result.description = desc;
        }

        # enrich classes
        list<hash<ClassInfo>> enriched_classes = ();
        foreach hash<ClassInfo> c in (ns.classes) {
            if (checkpoint) {
                checkpoint();
            }
            enriched_classes +=
                SymbolMerger::enrichClass(c, ast_classes, ast_methods,
                    doc_index, checkpoint);
        }
        result.classes = enriched_classes;

        # enrich functions
        list<hash<FunctionInfo>> enriched_funcs = ();
        foreach hash<FunctionInfo> f in (ns.functions) {
            if (checkpoint) {
                checkpoint();
            }
            enriched_funcs +=
                SymbolMerger::enrichFunction(f, ast_functions, doc_index);
        }
        result.functions = enriched_funcs;

        # enrich constants
        list<hash<ConstantInfo>> enriched_consts = ();
        foreach hash<ConstantInfo> c in (ns.constants) {
            if (checkpoint) {
                checkpoint();
            }
            enriched_consts +=
                SymbolMerger::enrichConstant(c, ast_constants, doc_index);
        }
        result.constants = enriched_consts;

        # enrich hashdecls
        list<hash<HashdeclInfo>> enriched_hds = ();
        foreach hash<HashdeclInfo> h in (ns.hashdecls) {
            if (checkpoint) {
                checkpoint();
            }
            enriched_hds +=
                SymbolMerger::enrichHashdecl(h, ast_hashdecls, doc_index);
        }
        result.hashdecls = enriched_hds;

        # enrich enums
        list<hash<EnumInfo>> enriched_enums = ();
        foreach hash<EnumInfo> e in (ns.enums) {
            if (checkpoint) {
                checkpoint();
            }
            enriched_enums +=
                SymbolMerger::enrichEnum(e, ast_enums, doc_index);
        }
        result.enums = enriched_enums;

        # recurse into child namespaces
        list<hash<NamespaceInfo>> enriched_ns = ();
        foreach hash<NamespaceInfo> child in (ns.namespaces) {
            if (checkpoint) {
                checkpoint();
            }
            enriched_ns += SymbolMerger::enrichNamespace(child, ast_classes,
                ast_functions, ast_constants, ast_hashdecls, ast_enums,
                ast_methods, ast_namespace_docs, doc_index, checkpoint);
        }
        result.namespaces = enriched_ns;

        return result;
    }

    #! Enrich a class with documentation
    private static hash<ClassInfo> enrichClass(hash<ClassInfo> ci,
            hash<string, hash<auto>> ast_classes,
            hash<string, hash<auto>> ast_methods,
            hash<string, hash<auto>> doc_index, *code checkpoint) {
        hash<ClassInfo> result = ci;

        # try AST class docs first
        if (exists ast_classes{ci.full_name}) {
            hash<auto> ast = ast_classes{ci.full_name};
            SymbolMerger::applyClassGenericMetadata(\result, ast);
            if (!exists result.description && exists ast.description) {
                result.description = string(ast.description);
            }
            if (!exists result.source_file && exists ast.source_file) {
                result.source_file = string(ast.source_file);
            }
        }

        # try doc_index class docs as fallback
        if (!exists result.description && exists doc_index{ci.full_name}) {
            hash<auto> qpp = doc_index{ci.full_name};
            SymbolMerger::applyClassGenericMetadata(\result, qpp);
            if (exists qpp.description) {
                *hash<auto> parsed =
                    DocCommentParser::parse(string(qpp.description));
                if (exists parsed && parsed.description.length()) {
                    result.description = string(parsed.description);
                }
            }
        }
        if (exists doc_index{ci.full_name}) {
            SymbolMerger::applyClassGenericMetadata(\result,
                doc_index{ci.full_name});
        }

        # enrich methods
        list<hash<MethodInfo>> enriched_inst = ();
        foreach hash<MethodInfo> m in (ci.instance_methods) {
            if (checkpoint) {
                checkpoint();
            }
            enriched_inst +=
                SymbolMerger::enrichMethod(m, ast_methods, doc_index);
        }
        result.instance_methods = enriched_inst;

        list<hash<MethodInfo>> enriched_static = ();
        foreach hash<MethodInfo> m in (ci.static_methods) {
            if (checkpoint) {
                checkpoint();
            }
            enriched_static +=
                SymbolMerger::enrichMethod(m, ast_methods, doc_index);
        }
        result.static_methods = enriched_static;

        return result;
    }

    #! Enrich a method with documentation
    private static hash<MethodInfo> enrichMethod(hash<MethodInfo> mi,
            hash<string, hash<auto>> ast_methods,
            hash<string, hash<auto>> doc_index) {
        hash<MethodInfo> result = mi;

        # try AST method docs first
        if (exists ast_methods{mi.full_name}) {
            hash<auto> ast = ast_methods{mi.full_name};
            if (!exists result.description && exists ast.description) {
                result.description = string(ast.description);
            }
            if (!exists result.return_description
                    && exists ast.return_description) {
                result.return_description =
                    string(ast.return_description);
            }
            if (!exists result.throws && exists ast.throws) {
                result.throws =
                    cast<list<hash<ThrowInfo>>>(ast.throws);
            }
            if (!exists result.since && exists ast.since) {
                result.since = string(ast.since);
            }
            if (!exists result.see_also && exists ast.see_also) {
                result.see_also = cast<list<string>>(ast.see_also);
            }
            if (!exists result.source_line && exists ast.source_line) {
                result.source_line = ast.source_line;
            }
            if (!result.is_const_method && exists ast.is_const_method) {
                result.is_const_method = ast.is_const_method ? True : False;
            }
            # enrich param descriptions from AST
            SymbolMerger::enrichParamDescriptions(\result.params, ast);
        }

        # try doc_index as fallback
        if (!exists result.description && exists doc_index{mi.full_name}) {
            hash<auto> qpp = doc_index{mi.full_name};
            SymbolMerger::applyQppMethodDocs(\result, qpp);
        }

        return result;
    }

    #! Apply qpp doc index documentation to a method
    private static applyQppMethodDocs(reference<hash<MethodInfo>> result,
            hash<auto> qpp) {
        if (exists qpp.description) {
            hash<auto> parsed =
                DocCommentParser::parse(string(qpp.description));
            if (exists parsed) {
                if (parsed.description.length()) {
                    result.description = string(parsed.description);
                }
                if (!exists result.return_description
                        && exists parsed.return_description) {
                    result.return_description =
                        string(parsed.return_description);
                }
                if (!exists result.throws && parsed.throws.size()) {
                    result.throws =
                        cast<list<hash<ThrowInfo>>>(parsed.throws);
                }
                if (!exists result.since && exists parsed.since) {
                    result.since = string(parsed.since);
                }
                if (!exists result.see_also
                        && parsed.see_also.size()) {
                    result.see_also =
                        cast<list<string>>(parsed.see_also);
                }
                if (!result.is_deprecated && exists parsed.deprecated) {
                    result.is_deprecated = True;
                    if (parsed.deprecated.typeCode() == NT_STRING) {
                        result.deprecated_reason =
                            string(parsed.deprecated);
                    }
                }
                # enrich param descriptions
                SymbolMerger::enrichParamDescriptionsFromParsedDoc(
                    \result.params, parsed);
            }
        }
        if (!result.is_const_method && exists qpp.is_const_method) {
            result.is_const_method = qpp.is_const_method ? True : False;
        }
    }

    #! Enrich parameter descriptions from AST method data
    private static enrichParamDescriptions(
            reference<list<hash<ParameterInfo>>> params,
            hash<auto> source) {
        if (!exists source.params) {
            return;
        }
        # source.params may be a list<ParameterInfo> with descriptions
        if (source.params.typeCode() == NT_LIST) {
            foreach hash<auto> sp in (source.params) {
                if (exists sp.description) {
                    # find matching param by name
                    foreach hash<ParameterInfo> p in (\params) {
                        if (p.name == sp.name && !exists p.description) {
                            p.description = string(sp.description);
                            break;
                        }
                    }
                }
            }
        }
    }

    #! Enrich parameter descriptions from a parsed doc comment
    private static enrichParamDescriptionsFromParsedDoc(
            reference<list<hash<ParameterInfo>>> params,
            hash<auto> parsed_doc) {
        if (!exists parsed_doc.params || !parsed_doc.params.size()) {
            return;
        }
        foreach hash<ParameterInfo> p in (\params) {
            if (!exists p.description
                    && exists parsed_doc.params{p.name}) {
                p.description = string(parsed_doc.params{p.name});
            }
        }
    }

    #! Enrich a function with documentation
    private static hash<FunctionInfo> enrichFunction(hash<FunctionInfo> fi,
            hash<string, hash<auto>> ast_functions,
            hash<string, hash<auto>> doc_index) {
        hash<FunctionInfo> result = fi;

        # try AST function docs first
        if (exists ast_functions{fi.full_name}) {
            hash<auto> ast = ast_functions{fi.full_name};
            if (!exists result.description && exists ast.description) {
                result.description = string(ast.description);
            }
            if (!exists result.return_description
                    && exists ast.return_description) {
                result.return_description =
                    string(ast.return_description);
            }
            if (!exists result.source_file && exists ast.source_file) {
                result.source_file = string(ast.source_file);
            }
            SymbolMerger::enrichParamDescriptions(\result.params, ast);
        }

        # try doc_index as fallback — functions use qualified name
        if (!exists result.description) {
            *hash<auto> qpp = SymbolMerger::findInDocIndex(
                doc_index, fi.full_name, "function");
            if (exists qpp && exists qpp.description) {
                hash<auto> parsed =
                    DocCommentParser::parse(string(qpp.description));
                if (exists parsed && parsed.description.length()) {
                    result.description = string(parsed.description);
                }
                if (!exists result.return_description
                        && exists parsed.return_description) {
                    result.return_description =
                        string(parsed.return_description);
                }
                SymbolMerger::enrichParamDescriptionsFromParsedDoc(
                    \result.params, parsed);
            }
        }

        return result;
    }

    #! Enrich a constant with documentation
    private static hash<ConstantInfo> enrichConstant(hash<ConstantInfo> ci,
            hash<string, hash<auto>> ast_constants,
            hash<string, hash<auto>> doc_index) {
        hash<ConstantInfo> result = ci;

        # try AST constant docs first
        if (exists ast_constants{ci.full_name}) {
            hash<auto> ast = ast_constants{ci.full_name};
            if (!exists result.description && exists ast.description) {
                result.description = string(ast.description);
            }
        }

        # try doc_index as fallback
        if (!exists result.description) {
            *hash<auto> qpp = SymbolMerger::findInDocIndex(
                doc_index, ci.full_name, "constant");
            if (exists qpp && exists qpp.description) {
                hash<auto> parsed =
                    DocCommentParser::parse(string(qpp.description));
                if (exists parsed && parsed.description.length()) {
                    result.description = string(parsed.description);
                }
            }
        }

        return result;
    }

    #! Enrich a hashdecl with documentation
    private static hash<HashdeclInfo> enrichHashdecl(hash<HashdeclInfo> hi,
            hash<string, hash<auto>> ast_hashdecls,
            hash<string, hash<auto>> doc_index) {
        hash<HashdeclInfo> result = hi;

        # try AST hashdecl docs first
        if (exists ast_hashdecls{hi.full_name}) {
            hash<auto> ast = ast_hashdecls{hi.full_name};
            SymbolMerger::applyHashdeclGenericMetadata(\result, ast);
            if (!exists result.description && exists ast.description) {
                result.description = string(ast.description);
            }
            hash<string, string> descriptions = map {$1.name: $1.description}, ast.members, $1.description;
            foreach hash<MemberInfo> m in (\result.members) {
                if (!exists m.description) {
                    m.description = descriptions{m.name};
                }
            }
        }

        # try doc_index as fallback — try full name and base name
        if (!exists result.description) {
            *hash<auto> qpp = SymbolMerger::findInDocIndex(
                doc_index, hi.full_name, "hashdecl");
            if (!exists qpp) {
                # qpp hashdecls often have no namespace path
                qpp = SymbolMerger::findInDocIndex(
                    doc_index, hi.name, "hashdecl");
            }
            if (exists qpp) {
                SymbolMerger::applyHashdeclGenericMetadata(\result, qpp);
            }
            if (exists qpp && exists qpp.description) {
                hash<auto> parsed =
                    DocCommentParser::parse(string(qpp.description));
                if (exists parsed && parsed.description.length()) {
                    result.description = string(parsed.description);
                }
            }
            # enrich member descriptions from qpp
            if (exists qpp && exists qpp.members) {
                foreach hash<auto> qm in (qpp.members) {
                    foreach hash<MemberInfo> m in (\result.members) {
                        if (m.name == qm.name && !exists m.description
                                && exists qm.description) {
                            hash<auto> mdoc =
                                DocCommentParser::parse(
                                    string(qm.description));
                            if (exists mdoc
                                    && mdoc.description.length()) {
                                m.description =
                                    string(mdoc.description);
                            }
                            break;
                        }
                    }
                }
            }
        }

        return result;
    }

    #! Applies generic class metadata from AST or qpp metadata
    private static applyClassGenericMetadata(reference<hash<ClassInfo>> result,
            hash<auto> source) {
        *list<string> params =
            SymbolMerger::getTypeParameters(source);
        if (exists params && params.size() && !result.type_parameters.size()) {
            result.type_parameters = params;
        }

        *hash<string, string> defaults =
            SymbolMerger::getStringHashField(source, "type_parameter_defaults");
        if (exists defaults && defaults.size()
                && !result.type_parameter_defaults.size()) {
            result.type_parameter_defaults = defaults;
        }

        *hash<string, string> bounds =
            SymbolMerger::getStringHashField(source, "type_parameter_bounds");
        if (exists bounds && bounds.size()
                && !result.type_parameter_bounds.size()) {
            result.type_parameter_bounds = bounds;
        }

        if (exists source.raw_accepts_parameterized
                && source.raw_accepts_parameterized) {
            result.raw_accepts_parameterized = True;
        }
        if (exists source.raw_construction_defaults_to_auto
                && source.raw_construction_defaults_to_auto) {
            result.raw_construction_defaults_to_auto = True;
        }
    }

    #! Applies generic hashdecl metadata from AST or qpp metadata
    private static applyHashdeclGenericMetadata(
            reference<hash<HashdeclInfo>> result, hash<auto> source) {
        *list<string> params =
            SymbolMerger::getTypeParameters(source);
        if (exists params && params.size() && !result.type_parameters.size()) {
            result.type_parameters = params;
        }

        *hash<string, string> defaults =
            SymbolMerger::getStringHashField(source, "type_parameter_defaults");
        if (exists defaults && defaults.size()
                && !result.type_parameter_defaults.size()) {
            result.type_parameter_defaults = defaults;
        }

        *hash<string, string> bounds =
            SymbolMerger::getStringHashField(source, "type_parameter_bounds");
        if (exists bounds && bounds.size()
                && !result.type_parameter_bounds.size()) {
            result.type_parameter_bounds = bounds;
        }
    }

    #! Reads type parameter names from the current or legacy qpp metadata key
    private static *list<string> getTypeParameters(hash<auto> source) {
        if (exists source.type_parameters) {
            return cast<list<string>>(source.type_parameters);
        }
        if (exists source.type_params) {
            return cast<list<string>>(source.type_params);
        }
        return NOTHING;
    }

    #! Reads a hash<string, string> metadata field when present
    private static *hash<string, string> getStringHashField(hash<auto> source,
            string field) {
        if (!exists source{field}) {
            return NOTHING;
        }
        return cast<hash<string, string>>(source{field});
    }

    #! Enrich an enum with documentation
    private static hash<EnumInfo> enrichEnum(hash<EnumInfo> ei,
            hash<string, hash<auto>> ast_enums,
            hash<string, hash<auto>> doc_index) {
        hash<EnumInfo> result = ei;

        # try AST enum docs first
        if (exists ast_enums{ei.full_name}) {
            hash<auto> ast = ast_enums{ei.full_name};
            if (!exists result.description && exists ast.description) {
                result.description = string(ast.description);
            }
            hash<string, string> descriptions = map {$1.name: $1.description}, ast.values, $1.description;
            foreach hash<EnumValueInfo> v in (\result.values) {
                if (!exists v.description) {
                    v.description = descriptions{v.name};
                }
            }
        }

        # try doc_index as fallback
        if (!exists result.description) {
            *hash<auto> qpp = SymbolMerger::findInDocIndex(
                doc_index, ei.full_name, "enum");
            if (exists qpp && exists qpp.description) {
                hash<auto> parsed =
                    DocCommentParser::parse(string(qpp.description));
                if (exists parsed && parsed.description.length()) {
                    result.description = string(parsed.description);
                }
            }
            # enrich value descriptions from qpp
            if (exists qpp && exists qpp.values) {
                foreach hash<auto> qv in (qpp.values) {
                    foreach hash<EnumValueInfo> v in (\result.values) {
                        if (v.name == qv.name && !exists v.description
                                && exists qv.description) {
                            hash<auto> vdoc =
                                DocCommentParser::parse(
                                    string(qv.description));
                            if (exists vdoc
                                    && vdoc.description.length()) {
                                v.description =
                                    string(vdoc.description);
                            }
                            break;
                        }
                    }
                }
            }
        }

        return result;
    }

    #! Find a symbol in the doc index by full name, trying variations
    private static *hash<auto> findInDocIndex(
            hash<string, hash<auto>> doc_index,
            string name, string symbol_type) {
        # direct lookup
        if (exists doc_index{name}
                && doc_index{name}.symbol_type == symbol_type) {
            return doc_index{name};
        }
        # try without leading "Qore::" prefix (qpp may not include it)
        if (name =~ /^Qore::/) {
            string short_name = name.substr(6);
            if (exists doc_index{short_name}
                    && doc_index{short_name}.symbol_type == symbol_type) {
                return doc_index{short_name};
            }
        }
        return NOTHING;
    }
}

#! @cond nodoc
} # namespace QoreApiMetadata
#! @endcond
