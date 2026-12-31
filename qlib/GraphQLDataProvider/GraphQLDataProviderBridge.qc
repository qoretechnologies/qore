# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file GraphQLDataProviderBridge.qc generates a GraphQL schema and resolvers from a DataProvider

/*  GraphQLDataProvider Copyright (C) 2026 Qore Technologies, s.r.o.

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

public namespace GraphQLHandler {
#! A child provider that is left out of a generated GraphQL schema, or a field without a type of its own
/** @see @ref GraphQLHandler::DataProviderGraphQLSchema::getSkippedChildren()

    @since %GraphQLDataProvider 1.1
*/
public hashdecl GraphQLSkippedChildInfo {
    #! the name of the child provider; no value for a field of the provider's own record
    *string name;

    #! the field that has the \c JSON custom scalar, with the GraphQL names of the fields that lead to it, for example
    #! \c "a.b", or \c "a[].b" in a list; no value if the child provider is left out
    *string field;

    #! the kind of the reason: one of the \c SKIPPED_* constants of
    #! @ref GraphQLHandler::DataProviderGraphQLSchema "DataProviderGraphQLSchema"
    string code;

    #! the reason as text
    string desc;
}

#! Generates a GraphQL schema and resolvers automatically from a @ref dataproviderintro "DataProvider"
/** This bridge maps a data provider's record type and capabilities onto a GraphQL schema:
    - the record type's fields become a GraphQL object type (Qore types are mapped to GraphQL
      scalars; non-scalar fields are exposed as \c String)
    - if the provider supports reading, a \c search query field is generated that returns a list
      of records (with an optional DPQL \c where filter and \c limit / \c offset arguments)
    - if the provider supports creating records, a \c create mutation field is generated whose
      arguments are the record's fields
    - if the provider supports updating, a \c update mutation field is generated taking a
      \c set input object (the columns to assign) and a DPQL \c where filter; it returns the
      number of records affected
    - if the provider supports deleting, a \c delete mutation field is generated taking a DPQL
      \c where filter; it returns the number of records affected
    - if the provider supports upserting, an \c upsert mutation field is generated returning the
      record id

    @par DPQL filters
    The \c where arguments accept a <a href="https://qoretechnologies.com">DPQL</a> (Data
    Provider Query Language) expression string, for example \c "@status == \"active\" && @age >= 18".
    Filters are validated against the record's field schema and the provider's supported operators
    before execution. For safety, the \c where argument on \c update and \c delete is non-null, so
    the GraphQL schema itself forbids an unconditional (whole-table) mutation; use a tautology such
    as \c "@id != null" to deliberately match all records.

    @par Security
    DPQL template references (e.g. \c $qore-expr:{...}, \c $env:...) are rejected in filter
    expressions by default, since they can resolve to arbitrary runtime values. Pass
    \c {"allow_templates": True} to the constructor only when filter input is fully trusted, and
    never register permissive template callbacks for a client-facing deployment.

    @note Update and delete operate via the provider's native DPQL where-condition support. Bulk
    \c createMany / \c upsertMany operations are generated when the provider advertises
    \c supports_bulk_create / \c supports_bulk_upsert. By default \c update and \c delete return
    the affected-row count; pass \c {"return_records": True} to the constructor to instead return
    the affected records (read via a non-atomic follow-up search). The @ref getSdl() output
    documents exactly what was generated.

    @note \c search applies the \c limit and \c offset arguments client-side (the bridge stops
    iterating after \c offset + \c limit records) rather than pushing them into the provider's
    search options, because not all providers accept those options. For very large result sets a
    provider that supports server-side paging should be queried through a more specific interface;
    a DPQL \c where filter still narrows the result set at the provider.

    @par Example:
    @code{.py}
# generate a transport-agnostic executor from any data provider
GraphQLExecutor executor = DataProviderGraphQLSchema::createExecutor(my_data_provider);
# expose it over HTTP with a GraphQLHandler (from the GraphQLHandler module)
GraphQLHandler gh(executor);
    @endcode
*/
public class DataProviderGraphQLSchema {
    public {
        #! the default maximum number of records returned by a generated \c search field
        const DefaultSearchLimit = 1000;

        #! the maximum number of operations accepted by a \c updateMany / \c deleteMany mutation
        const MaxMutationBatchSize = 1000;

        #! maps a typed-filter operator field to the DPQL operator it requires the provider to support
        const FilterOpToDpql = {
            "eq": "==",
            "ne": "!=",
            "gt": ">",
            "gte": ">=",
            "lt": "<",
            "lte": "<=",
            "in": "in",
            "nin": "notIn",
            "like": "like",
        };

        #! a child provider was left out because it cannot be opened
        const SKIPPED_NOT_ACCESSIBLE = "not-accessible";

        #! a child provider was left out because it has no record type
        const SKIPPED_NO_RECORD_TYPE = "no-record-type";

        #! a child provider was left out because two fields of its record, or of an object in it, have the same GraphQL
        #! name
        const SKIPPED_FIELD_NAMES = "field-names";

        #! a child provider was left out because its GraphQL name is also that of another child provider, or of the
        #! \c search field
        const SKIPPED_CHILD_NAME = "child-name";

        #! a child provider was left out because one of its types would have the name of a type that the schema already
        #! has for the provider itself or for a child provider before it, or a field has the \c JSON custom scalar
        #! because its type would have the name of another type of the same record
        const SKIPPED_TYPE_NAME = "type-name";
    }

    private {
        #! the source data provider
        DataProvider::AbstractDataProvider provider;
        #! the provider's static info (capability flags, supported expressions)
        hash<DataProviderInfo> info;
        #! the provider's record type (field name -> field)
        *hash<string, AbstractDataField> record_type;
        #! the generated GraphQL object type name for the provider's record
        string record_type_name;
        #! maps the (sanitized) GraphQL field/argument name to the provider's native field name
        hash<string, string> field_name_map();
        #! whether DPQL template references are permitted in filter expressions
        bool allow_templates = False;
        #! whether update/delete mutations return the affected records (instead of a count)
        bool return_records = False;
        #! the maximum nested-type generation depth before falling back to a JSON scalar
        int max_type_depth = 8;
        #! the greatest number of GraphQL types generated for the types of the fields of a record
        int max_generated_types = 10000;
        #! the deepest level at which object types are generated for the record that is being mapped
        int object_type_depth = 0;
        #! generated nested object type definitions, keyed by type name (de-duplicated)
        hash<string, string> extra_type_defs();
        #! generated nested input-object type definitions, keyed by type name (de-duplicated)
        /** GraphQL forbids using an output object type in input position, so non-scalar fields
            appearing in create/update/upsert arguments get a parallel \c input type generated here
        */
        hash<string, string> extra_input_defs();
        #! custom scalar names that must be declared and coerced (DateTime, Base64, JSON)
        hash<string, bool> needed_scalars();
        #! output field resolvers for fields whose GraphQL name differs from the provider field
        #! name, keyed by object type name then GraphQL field name
        hash<auto> output_field_resolvers();
        #! the child providers that are left out
        list<hash<GraphQLSkippedChildInfo>> skipped_children = ();
        #! the parts of type names for the parts of a path that are no field names; see getTypeName()
        const TypeNameParts = {"*": "Child", "[]": "Item"};
        #! the names of the types: the path of the field or the record that has the type by the name; see getTypeName()
        hash<string, string> type_paths = {};
        #! the names in \c type_paths that were added for the current child provider
        list<string> child_type_names = ();
        #! if an object has types of its own, by its path; see hasOwnTypes()
        hash<string, bool> own_types = {};
        #! the path of the current child provider
        *string child_path;
        #! the name of the current child provider
        *string child_name;
        #! if child providers are part of the schema (greater than 0)
        int max_provider_depth = 1;
        #! the greatest number of names of child providers in one text
        const MaxNamesInText = 10;
        #! the generated SDL
        string sdl;
        #! the generated resolver map
        hash<auto> resolvers;
    }

    #! builds the bridge for the given data provider
    /** @param n_provider the data provider to expose over GraphQL
        @param opts optional options:
        - \c allow_templates (bool): permit DPQL template references in filter expressions
          (default @ref False)
        - \c return_records (bool): generate \c update and \c delete mutations that return the
          affected records (instead of an affected-row count); the records are read via a
          non-atomic follow-up search (default @ref False)
        - \c max_type_depth (int): the maximum nesting depth of generated types; deeper values have the \c JSON
          custom scalar (default 8, at least 1)
        - \c max_generated_types (int): the maximum number of object types generated for the types of the fields of a
          record, and of input types as well (default 10000); a type that several fields refer to is generated for each
          path to it.  Types are generated level by level, as long as all the types of a level are within the limit;
          objects in deeper levels have the \c JSON custom scalar.  The object types of the record's own fields are
          always generated.  The limit applies to the provider and to each child provider on its own; there is no
          limit for all of them together.  At least 1
        - \c max_provider_depth (int): 0 for a schema without the child providers of the provider; with any greater
          value the child providers of the provider itself are in the schema, and never their own child providers
          (default 1, at least 0)

        @note An object with the \c JSON custom scalar can be given with the GraphQL names of its fields or with the
        provider's own names.  As for an object with a generated type, a name that no field has is an error, and so are
        two names for one field; an object whose type accepts other fields keeps them as they are given.

        The child providers are mapped in the binary order of their names, whatever the order in which the provider
        gives them; a name that is given more than once counts once.  A child provider that cannot be mapped is left
        out; see @ref getSkippedChildren().

        @throw GRAPHQL-SCHEMA-ERROR the provider does not expose a record type, two fields of its record or of an
        object in it with a generated type have the same GraphQL name, or one of the options \c max_type_depth,
        \c max_generated_types and \c max_provider_depth is not an integer or is too small
    */
    constructor(DataProvider::AbstractDataProvider n_provider, *hash<auto> opts) {
        provider = n_provider;
        info = provider.getInfo();
        record_type = provider.getRecordType();
        if (!record_type) {
            throw GRAPHQL_SCHEMA_ERROR, sprintf("data provider %y does not expose a record type "
                "and cannot be mapped to a GraphQL schema", provider.getName());
        }
        record_type_name = sanitizeName(provider.getName()) + "Record";
        if (exists opts.allow_templates) {
            allow_templates = opts.allow_templates;
        }
        if (exists opts.return_records) {
            return_records = opts.return_records;
        }
        max_type_depth = getLimit(opts, "max_type_depth", max_type_depth);
        max_generated_types = getLimit(opts, "max_generated_types", max_generated_types);
        max_provider_depth = getLimit(opts, "max_provider_depth", max_provider_depth, 0);
        generate();
    }

    #! returns the value of an option that is a limit
    private static int getLimit(*hash<auto> opts, string name, int default_value, int min = 1) {
        auto value = opts{name};
        if (!exists value) {
            return default_value;
        }
        if (value.typeCode() != NT_INT || value < min) {
            throw GRAPHQL_SCHEMA_ERROR, sprintf("the option %y must be an integer of at least %d; got %y (type %y)",
                name, min, value, value.type());
        }
        return value;
    }

    #! returns the generated SDL schema
    string getSdl() {
        return sdl;
    }

    #! returns the child providers that are left out of the schema, and the fields that have no type of their own
    /** A child provider is left out if it cannot be opened, if it has no record type, if two fields of its record or of
        an object in it have the same GraphQL name, or if its own GraphQL name is not unique: of several child providers
        whose GraphQL names differ at most in the case of the first letter, all are left out, as each of them would have
        the same type names.  A child provider is also left out if one of its types would have the name of a type that
        the schema already has: type names are made of the names of the child provider and the field, so the type of
        the field \c "b" of the child provider \c "a" has the same name as the type of the child provider \c "aB".
        Child providers are mapped in the binary order of their names, so \c "a" stays and \c "aB" is left out, whatever
        the order in which the provider gives them.

        Two fields of one record can have types with the same name as well: the field \c "b" of the object \c "a", and
        the object \c "aB".  The second one stays in the schema with the \c JSON custom scalar, for output and for input,
        and is listed with its place in \c field; the same applies to a field whose type would have the name of a type
        for operations, for example \c "set" and the input type for updates.  Its values are given as for the objects in
        levels without generated types.

        @par Example:
        @code{.py}
DataProviderGraphQLSchema schema(provider);
map log(LoggerLevel::WARN, "table %y is not in the GraphQL schema: %s", $1.name, $1.desc),
    schema.getSkippedChildren(), !$1.field;
        @endcode

        @return the child providers that are left out and the fields with the reasons, in the binary order of the names
        of the child providers after the fields of the provider itself; an empty list if there are none

        @note The names and the texts are for the program that makes the schema: they can name tables and fields that
        clients are not meant to know, and the text of an error of the provider.  They are neither in the schema nor in
        a response.

        @since %GraphQLDataProvider 1.1
    */
    list<hash<GraphQLSkippedChildInfo>> getSkippedChildren() {
        return skipped_children;
    }

    #! returns the generated resolver map
    hash<auto> getResolvers() {
        return resolvers;
    }

    #! returns a @ref GraphQLExecutor built from the generated schema, resolvers, and scalar coercers
    GraphQLExecutor getExecutor() {
        return new GraphQLExecutor(new GraphQLSchema(sdl), resolvers, buildScalarCoercers());
    }

    #! builds a @ref GraphQLExecutor that executes against the given data provider
    /** @param provider the data provider to expose
        @param opts optional bridge options (see the constructor)

        @return a ready-to-use @ref GraphQLExecutor
    */
    static GraphQLExecutor createExecutor(DataProvider::AbstractDataProvider provider, *hash<auto> opts) {
        return (new DataProviderGraphQLSchema(provider, opts)).getExecutor();
    }

    #! generates the SDL and resolvers from the provider
    private generate() {
        # map record fields to GraphQL field definitions, building the gql-name -> provider-name map
        list<string> fieldLines();
        # input field lines (for create arguments, the record Input type, and bulk operations):
        # non-scalar fields here map to generated input-object types, never output object types
        list<string> inputFieldLines();
        list<string> setLines();
        list<string> whereLines();
        hash<string, bool> usedFilterKinds();
        object_type_depth = getObjectTypeDepth(record_type);
        # the names of the types that are generated below for the record
        list<string> suffixes = ();
        if (info.supports_search_expressions) {
            suffixes += "WhereInput";
            if (info.supports_update) {
                suffixes += ("SetInput", "UpdateOp");
            }
            if (info.supports_delete) {
                suffixes += "DeleteOp";
            }
        }
        if ((info.supports_create && info.supports_bulk_create)
            || (info.supports_upsert && info.supports_bulk_upsert)) {
            suffixes += "Input";
        }
        takeTypeNames(record_type_name, (map record_type_name + $1, suffixes));
        foreach string fname in (keys record_type) {
            string gqlName = sanitizeName(fname);
            # distinct provider field names must not collide to the same GraphQL name, or one
            # would silently shadow the other in the generated schema and field-name round-trip
            if (exists field_name_map{gqlName} && field_name_map{gqlName} != fname) {
                throw GRAPHQL_SCHEMA_ERROR, sprintf("data provider %y has fields %y and %y that "
                    "both map to the GraphQL field name %y; rename one to expose this provider "
                    "over GraphQL", provider.getName(), field_name_map{gqlName}, fname, gqlName);
            }
            field_name_map{gqlName} = fname;
            # if the GraphQL field name was sanitized, register an output resolver that reads the
            # provider's native field name from the record hash
            if (gqlName != fname) {
                output_field_resolvers{record_type_name}{gqlName} = makeFieldReader(fname);
            }
            string nameHint = record_type_name + "." + gqlName;
            push fieldLines, sprintf("  %s: %s", gqlName, mapFieldType(record_type{fname}, nameHint, False));
            push inputFieldLines, sprintf("  %s: %s", gqlName,
                mapInputFieldType(record_type{fname}, nameHint, False));
            # SetInput fields are always optional (a partial update assigns only supplied columns)
            push setLines, sprintf("  %s: %s", gqlName, mapInputFieldType(record_type{fname}, nameHint, True));
            # WhereInput: only simple scalar fields get a typed per-scalar filter
            *string fkind = scalarFilterKind(record_type{fname}.getType());
            if (exists fkind) {
                usedFilterKinds{fkind} = True;
                push whereLines, sprintf("  %s: %sFilter", gqlName, fkind);
            }
        }
        # the comma-separated argument list for create/upsert (shares the input field mapping)
        string createArgs = inputFieldLines.join(", ");

        # DPQL where-filtering requires the provider to support advanced search expressions;
        # update/delete are only generated when filtering is available
        bool can_filter = info.supports_search_expressions;
        bool gen_update = info.supports_update && can_filter;
        bool gen_delete = info.supports_delete && can_filter;
        string whereInputName = record_type_name + "WhereInput";

        list<string> defs();
        push defs, sprintf("type %s {\n%s\n}", record_type_name, fieldLines.join("\n"));

        # the filter argument fragment (typed WhereInput + raw DPQL string escape hatch)
        string filterArgs = sprintf("filter: %s, where: String", whereInputName);

        # Query
        list<string> queryFields();
        if (info.supports_read) {
            queryFields += can_filter
                ? sprintf("  search(%s, limit: Int, offset: Int): [%s!]!", filterArgs, record_type_name)
                : sprintf("  search(limit: Int, offset: Int): [%s!]!", record_type_name);
        }
        # child-provider traversal (gap 5): each direct child provider with a record type is
        # exposed as a read-only Query field returning its records; if the child advertises write
        # capabilities, prefixed create/update/delete/upsert mutations are also generated
        hash<auto> child_resolvers();
        hash<auto> child_mut_resolvers();
        list<string> child_mutation_fields();
        if (max_provider_depth >= 1) {
            # in binary order: which one of two child providers stays must not depend on the order in which the provider
            # gives them, as a database gives its tables in any order, or in that of its collation
            # a name that is given more than once counts once
            hash<string, bool> given_names = {};
            foreach string cn in (provider.getChildProviderNames() ?? ()) {
                given_names{cn} = True;
            }
            list<string> child_names = sort(keys given_names);
            # the child providers by the name used in their type names, in which the first letter is a capital
            hash<auto> same_names = {};
            foreach string cn in (child_names) {
                same_names{capitalize(sanitizeName(cn))}{cn} = True;
            }
            # the text for the child providers with the same name, made once for all of them
            hash<string, string> same_texts = {};
            foreach string cn in (child_names) {
                string childField = sanitizeName(cn);
                string same_name = capitalize(childField);
                if (same_names{same_name}.size() > 1) {
                    if (!same_texts.hasKey(same_name)) {
                        same_texts{same_name} = getSameNamesText(keys same_names{same_name});
                    }
                    skipChild(cn, SKIPPED_CHILD_NAME, same_texts{same_name});
                    continue;
                }
                if (info.supports_read && childField == "search") {
                    skipChild(cn, SKIPPED_CHILD_NAME, "the GraphQL name \"search\" is that of the field for the "
                        "records of the provider itself");
                    continue;
                }
                *AbstractDataProvider cp;
                string error = "the provider gives no child provider with this name";
                try {
                    cp = provider.getChildProvider(cn);
                } catch (hash<ExceptionInfo> ex) {
                    error = sprintf("%s: %s", ex.err, ex.desc);
                }
                if (!cp) {
                    skipChild(cn, SKIPPED_NOT_ACCESSIBLE, error);
                    continue;
                }
                *hash<string, AbstractDataField> crt;
                error = "the child provider has no record type";
                try {
                    crt = cp.getRecordType();
                } catch (hash<ExceptionInfo> ex) {
                    error = sprintf("%s: %s", ex.err, ex.desc);
                }
                if (!crt) {
                    skipChild(cn, SKIPPED_NO_RECORD_TYPE, error);
                    continue;
                }
                hash<DataProviderInfo> cinfo = cp.getInfo();
                string path = record_type_name + ".*." + childField;
                string childTypeName = getTypeName(path);
                int record_depth = object_type_depth;
                int child_depth = getObjectTypeDepth(crt);
                # the object type of the child's record is level 0 here, and the types of its fields are level 1
                object_type_depth = child_depth + 1;
                # nothing of a child that is left out stays in the schema: all its types have names in child_type_names
                child_type_names = ();
                hash<string, bool> scalars = needed_scalars;
                int skipped = skipped_children.size();
                child_path = path;
                child_name = cn;
                # child mutations (gated on the child provider's own capabilities). The child
                # provider is re-fetched per call (it may be request-scoped), so the resolvers
                # build a fresh child spec via makeChildSpec(). update/delete use the raw DPQL
                # "where" selector (validated against the child schema) rather than a typed filter,
                # keeping the per-provider filter-operator gating unambiguous.
                hash<auto> cm;
                try {
                    takeTypeNames(path, cinfo.supports_update && cinfo.supports_search_expressions
                        ? (childTypeName, childTypeName + "SetInput")
                        : (childTypeName,));
                    buildObjectType(path, crt, 0);
                    object_type_depth = child_depth;
                    cm = generateChildMutations(cn, childField, childTypeName, crt, cinfo, provider, allow_templates,
                        return_records);
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.err != GRAPHQL_SCHEMA_ERROR) {
                        rethrow;
                    }
                    splice skipped_children, skipped;
                    skipChild(cn, ex.arg == SKIPPED_TYPE_NAME ? SKIPPED_TYPE_NAME : SKIPPED_FIELD_NAMES, ex.desc);
                    foreach string name in (child_type_names) {
                        remove type_paths{name};
                        remove extra_type_defs{name};
                        remove extra_input_defs{name};
                        remove output_field_resolvers{name};
                    }
                    needed_scalars = scalars;
                    object_type_depth = record_depth;
                    continue;
                }
                object_type_depth = record_depth;
                queryFields += sprintf("  %s(limit: Int, offset: Int): [%s!]!", childField, childTypeName);
                string cnCapture = cn;
                AbstractDataProvider parentP = provider;
                child_resolvers{childField} = auto sub (auto parent, hash<auto> args, auto ctx) {
                    return DataProviderGraphQLSchema::searchChild(parentP, cnCapture, args);
                };
                child_mutation_fields += cm.fields;
                child_mut_resolvers += cm.resolvers;
                defs += cm.defs;
            }
        }
        if (!queryFields) {
            queryFields += "  _empty: Boolean";
        }
        push defs, sprintf("type Query {\n%s\n}", queryFields.join("\n"));

        # update/delete return the affected records when requested, otherwise the affected count
        string mutationReturn = return_records ? sprintf("[%s!]!", record_type_name) : "Int!";
        # bulk operations (bulk create/upsert build on the corresponding single-record capability)
        bool gen_bulk_create = info.supports_create && info.supports_bulk_create;
        bool gen_bulk_upsert = info.supports_upsert && info.supports_bulk_upsert;
        string recordInputName = record_type_name + "Input";

        # Mutation
        list<string> mutationFields();
        if (info.supports_create) {
            mutationFields += sprintf("  create(%s): %s", createArgs, record_type_name);
        }
        if (gen_update) {
            mutationFields += sprintf("  update(set: %sSetInput!, %s): %s",
                record_type_name, filterArgs, mutationReturn);
        }
        if (gen_delete) {
            mutationFields += sprintf("  delete(%s): %s", filterArgs, mutationReturn);
        }
        # batched update/delete: each operation carries its own selector (and set); the result is a
        # list of per-operation results (counts, or affected records when return_records is set)
        if (gen_update) {
            mutationFields += sprintf("  updateMany(ops: [%sUpdateOp!]!): [%s]!",
                record_type_name, mutationReturn);
        }
        if (gen_delete) {
            mutationFields += sprintf("  deleteMany(ops: [%sDeleteOp!]!): [%s]!",
                record_type_name, mutationReturn);
        }
        if (info.supports_upsert) {
            mutationFields += sprintf("  upsert(%s): String!", createArgs);
        }
        if (gen_bulk_create) {
            mutationFields += sprintf("  createMany(records: [%s!]!): Int!", recordInputName);
        }
        if (gen_bulk_upsert) {
            mutationFields += sprintf("  upsertMany(records: [%s!]!): [String!]!", recordInputName);
        }
        # child-provider mutations (generated above during child traversal)
        mutationFields += child_mutation_fields;
        if (mutationFields) {
            push defs, sprintf("type Mutation {\n%s\n}", mutationFields.join("\n"));
        }

        # the SetInput type is only referenced by update
        if (gen_update) {
            push defs, sprintf("input %sSetInput {\n%s\n}", record_type_name, setLines.join("\n"));
            # the UpdateOp type carries a per-operation set + selector for updateMany
            push defs, sprintf("input %sUpdateOp {\n  set: %sSetInput!\n  filter: %s\n  where: String\n}",
                record_type_name, record_type_name, whereInputName);
        }
        # the DeleteOp type carries a per-operation selector for deleteMany
        if (gen_delete) {
            push defs, sprintf("input %sDeleteOp {\n  filter: %s\n  where: String\n}",
                record_type_name, whereInputName);
        }
        # the record Input type is referenced by the bulk operations (uses the input field mapping
        # so non-scalar fields reference generated input types, not output object types)
        if (gen_bulk_create || gen_bulk_upsert) {
            push defs, sprintf("input %s {\n%s\n}", recordInputName, inputFieldLines.join("\n"));
        }

        # the typed filter input types (only when filtering is available)
        if (can_filter) {
            # per-scalar filter input types actually used by the record's fields, with operators
            # gated on what the provider supports
            foreach string fkind in (keys usedFilterKinds) {
                push defs, filterTypeSdl(fkind);
            }
            # the record's WhereInput, with recursive logical combinators
            push whereLines, sprintf("  _and: [%s!]", whereInputName);
            push whereLines, sprintf("  _or: [%s!]", whereInputName);
            push whereLines, sprintf("  _not: %s", whereInputName);
            push defs, sprintf("input %s {\n%s\n}", whereInputName, whereLines.join("\n"));
        }

        # nested object types generated from non-scalar record fields
        foreach string nested in (extra_type_defs.values()) {
            push defs, nested;
        }
        # nested input-object types generated from non-scalar create/update/upsert argument fields
        foreach string nested in (extra_input_defs.values()) {
            push defs, nested;
        }
        # custom scalar declarations (DateTime, Base64, JSON) used by the generated types
        foreach string sc in (keys needed_scalars) {
            push defs, sprintf("scalar %s", sc);
        }

        sdl = defs.join("\n\n");

        # Build resolvers as closures over an immutable "spec" value (NOT over the bridge object):
        # the bridge instance may be a temporary (e.g. from createExecutor()) destroyed at scope
        # exit, so the resolvers must not depend on its lifetime. The spec holds the provider
        # reference and the metadata the static resolver helpers need.
        # determine whether the provider supports server-side limit/offset paging
        *hash<auto> searchOpts;
        try {
            searchOpts = provider.getSearchOptions();
        } catch (hash<ExceptionInfo> ex) {
            # provider does not support search options; fall back to client-side paging
        }
        hash<auto> spec = {
            "provider": provider,
            "record_type": record_type,
            "expressions": info.expressions,
            "name_map": field_name_map,
            "allow_templates": allow_templates,
            "return_records": return_records,
            "push_paging": exists searchOpts.limit && exists searchOpts.offset,
            "requires_tx": info.transaction_management,
        };

        hash<auto> queryResolvers();
        if (info.supports_read) {
            queryResolvers.search = auto sub (auto parent, hash<auto> args, auto ctx) {
                return DataProviderGraphQLSchema::execSearch(spec, args);
            };
        }
        # child-provider Query resolvers
        queryResolvers += child_resolvers;
        resolvers = {"Query": queryResolvers};
        # output field resolvers for record/nested fields whose GraphQL name was sanitized
        foreach string tname in (keys output_field_resolvers) {
            resolvers{tname} = (resolvers{tname} ?? {}) + output_field_resolvers{tname};
        }

        hash<auto> mutationResolvers();
        if (info.supports_create) {
            mutationResolvers.create = auto sub (auto parent, hash<auto> args, auto ctx) {
                return DataProviderGraphQLSchema::execCreate(spec, args);
            };
        }
        if (gen_update) {
            mutationResolvers.update = auto sub (auto parent, hash<auto> args, auto ctx) {
                return DataProviderGraphQLSchema::execUpdate(spec, args);
            };
        }
        if (gen_delete) {
            mutationResolvers.delete = auto sub (auto parent, hash<auto> args, auto ctx) {
                return DataProviderGraphQLSchema::execDelete(spec, args);
            };
        }
        if (gen_update) {
            mutationResolvers.updateMany = auto sub (auto parent, hash<auto> args, auto ctx) {
                return DataProviderGraphQLSchema::execUpdateMany(spec, args);
            };
        }
        if (gen_delete) {
            mutationResolvers.deleteMany = auto sub (auto parent, hash<auto> args, auto ctx) {
                return DataProviderGraphQLSchema::execDeleteMany(spec, args);
            };
        }
        if (info.supports_upsert) {
            mutationResolvers.upsert = auto sub (auto parent, hash<auto> args, auto ctx) {
                return DataProviderGraphQLSchema::execUpsert(spec, args);
            };
        }
        if (gen_bulk_create) {
            mutationResolvers.createMany = auto sub (auto parent, hash<auto> args, auto ctx) {
                return DataProviderGraphQLSchema::execCreateMany(spec, args);
            };
        }
        if (gen_bulk_upsert) {
            mutationResolvers.upsertMany = auto sub (auto parent, hash<auto> args, auto ctx) {
                return DataProviderGraphQLSchema::execUpsertMany(spec, args);
            };
        }
        # child-provider mutation resolvers (each builds its own child spec at call time)
        mutationResolvers += child_mut_resolvers;
        if (mutationResolvers) {
            resolvers.Mutation = mutationResolvers;
        }
    }

    #! executes a search against the provider, applying the optional filter and limit/offset paging
    static list<auto> execSearch(hash<auto> spec, hash<auto> args) {
        AbstractDataProvider p = spec.provider;
        int limit = args.limit ?? DefaultSearchLimit;
        int offset = args.offset ?? 0;
        *string dpql = DataProviderGraphQLSchema::buildEffectiveDpql(spec, args);
        if (dpql.val()) {
            DataProviderGraphQLSchema::validateWhere(spec, dpql);
        }

        # if the provider supports server-side paging, push limit/offset into the search options and
        # return all returned records; otherwise page client-side
        if (spec.push_paging) {
            hash<auto> sopts = {"limit": limit, "offset": offset};
            AbstractDataProviderRecordIterator pit = dpql.val()
                ? p.searchRecords(dpql, sopts)
                : p.searchRecords(NOTHING, sopts);
            list<auto> pout();
            map pout += $1, pit;
            return pout;
        }

        AbstractDataProviderRecordIterator it = dpql.val() ? p.searchRecords(dpql, {}) : p.searchRecords();
        list<auto> out();
        int idx = 0;
        int taken = 0;
        while (it.next()) {
            if (idx++ < offset) {
                continue;
            }
            if (taken >= limit) {
                break;
            }
            push out, it.getValue();
            ++taken;
        }
        return out;
    }

    #! creates a record from the GraphQL arguments
    static *hash<auto> execCreate(hash<auto> spec, hash<auto> args) {
        AbstractDataProvider p = spec.provider;
        return p.createRecord(DataProviderGraphQLSchema::toProviderRec(spec, args));
    }

    #! updates records matching the filter; returns the affected records or the affected count
    static auto execUpdate(hash<auto> spec, hash<auto> args) {
        # returning records is non-atomic (mutate + re-read); wrap it in a transaction when the
        # provider supports transaction management so the returned records are consistent
        if (spec.return_records && spec.requires_tx) {
            AbstractDataProvider p = spec.provider;
            p.beginTransaction();
            try {
                auto rv = DataProviderGraphQLSchema::updateRecordsCore(spec, args);
                p.commit();
                return rv;
            } catch (hash<ExceptionInfo> ex) {
                p.rollback();
                rethrow;
            }
        }
        return DataProviderGraphQLSchema::updateRecordsCore(spec, args);
    }

    #! performs a single update (no transaction handling); returns the affected count or, when
    #! \c return_records is set, the affected records (re-read after the update)
    /** @param spec the resolver spec
        @param args the arguments of the update
        @param prefix the place of the arguments in those of the mutation, for errors
    */
    static auto updateRecordsCore(hash<auto> spec, hash<auto> args, string prefix = "") {
        string dpql = DataProviderGraphQLSchema::requireSelector(spec, args, "update");
        AbstractDataProvider p = spec.provider;
        hash<auto> set = DataProviderGraphQLSchema::toProviderRec(spec, args.set, prefix + "set");
        if (!spec.return_records) {
            return p.updateRecords(set, dpql, {});
        }
        p.updateRecords(set, dpql, {});
        return DataProviderGraphQLSchema::collectMatching(p, dpql);
    }

    #! deletes records matching the filter; returns the affected records or the affected count
    static auto execDelete(hash<auto> spec, hash<auto> args) {
        if (spec.return_records && spec.requires_tx) {
            AbstractDataProvider p = spec.provider;
            p.beginTransaction();
            try {
                auto rv = DataProviderGraphQLSchema::deleteRecordsCore(spec, args);
                p.commit();
                return rv;
            } catch (hash<ExceptionInfo> ex) {
                p.rollback();
                rethrow;
            }
        }
        return DataProviderGraphQLSchema::deleteRecordsCore(spec, args);
    }

    #! performs a single delete (no transaction handling); returns the affected count or, when
    #! \c return_records is set, the affected records (captured before the delete)
    static auto deleteRecordsCore(hash<auto> spec, hash<auto> args) {
        string dpql = DataProviderGraphQLSchema::requireSelector(spec, args, "delete");
        AbstractDataProvider p = spec.provider;
        if (!spec.return_records) {
            return p.deleteRecords(dpql, {});
        }
        list<auto> captured = DataProviderGraphQLSchema::collectMatching(p, dpql);
        p.deleteRecords(dpql, {});
        return captured;
    }

    #! applies a batch of update operations, each with its own selector and \c set; returns a list
    #! of per-operation results (affected counts, or affected records when \c return_records is set)
    /** @note The DataProvider API has no native bulk update primitive, so this performs one
        @ref DataProvider::AbstractDataProvider::updateRecords() "updateRecords()" call per
        operation. When the provider supports transaction management the whole batch is wrapped in a
        single transaction, so a failure in any operation rolls back the entire batch.

        @throw GRAPHQL-EXECUTION-ERROR the batch exceeds @ref MaxMutationBatchSize, or an operation
        is missing a selector
    */
    static list<auto> execUpdateMany(hash<auto> spec, hash<auto> args) {
        list<auto> ops = args.ops;
        DataProviderGraphQLSchema::checkBatchSize(ops, "updateMany");
        if (spec.requires_tx) {
            AbstractDataProvider p = spec.provider;
            p.beginTransaction();
            try {
                list<auto> rv = map DataProviderGraphQLSchema::updateRecordsCore(spec, $1,
                    sprintf("ops[%d].", $#)), ops;
                p.commit();
                return rv;
            } catch (hash<ExceptionInfo> ex) {
                p.rollback();
                rethrow;
            }
        }
        return map DataProviderGraphQLSchema::updateRecordsCore(spec, $1, sprintf("ops[%d].", $#)), ops;
    }

    #! applies a batch of delete operations, each with its own selector; returns a list of
    #! per-operation results (affected counts, or affected records when \c return_records is set)
    /** @note As with @ref execUpdateMany(), there is no native bulk delete; this performs one
        @ref DataProvider::AbstractDataProvider::deleteRecords() "deleteRecords()" call per
        operation, wrapped in a single transaction when the provider supports transaction management.

        @throw GRAPHQL-EXECUTION-ERROR the batch exceeds @ref MaxMutationBatchSize, or an operation
        is missing a selector
    */
    static list<auto> execDeleteMany(hash<auto> spec, hash<auto> args) {
        list<auto> ops = args.ops;
        DataProviderGraphQLSchema::checkBatchSize(ops, "deleteMany");
        if (spec.requires_tx) {
            AbstractDataProvider p = spec.provider;
            p.beginTransaction();
            try {
                list<auto> rv = map DataProviderGraphQLSchema::deleteRecordsCore(spec, $1), ops;
                p.commit();
                return rv;
            } catch (hash<ExceptionInfo> ex) {
                p.rollback();
                rethrow;
            }
        }
        return map DataProviderGraphQLSchema::deleteRecordsCore(spec, $1), ops;
    }

    #! enforces the maximum mutation-batch size
    /** @throw GRAPHQL-EXECUTION-ERROR the batch exceeds @ref MaxMutationBatchSize
    */
    static checkBatchSize(list<auto> ops, string op) {
        if (ops.size() > MaxMutationBatchSize) {
            throw GRAPHQL_EXECUTION_ERROR, sprintf("%s batch of %d operations exceeds the maximum "
                "of %d", op, ops.size(), MaxMutationBatchSize);
        }
    }

    #! creates a batch of records, returning the number created
    static int execCreateMany(hash<auto> spec, hash<auto> args) {
        AbstractDataProvider p = spec.provider;
        list<auto> rows = map DataProviderGraphQLSchema::toProviderRec(spec, $1, "records", $#),
            args.records;
        p.createRecordsBulk(rows);
        return rows.size();
    }

    #! upserts a batch of records, returning the list of record ids
    static list<auto> execUpsertMany(hash<auto> spec, hash<auto> args) {
        AbstractDataProvider p = spec.provider;
        list<auto> rows = map DataProviderGraphQLSchema::toProviderRec(spec, $1, "records", $#),
            args.records;
        return p.upsertRecordsBulk(rows) ?? ();
    }

    #! materializes all records matching a DPQL filter (used when returning affected records)
    static list<auto> collectMatching(AbstractDataProvider p, string dpql) {
        list<auto> out();
        AbstractDataProviderRecordIterator it = p.searchRecords(dpql, {});
        map out += $1, it;
        return out;
    }

    #! returns the text for child providers with the same GraphQL name, with the first of their names
    private static string getSameNamesText(list<string> names) {
        list<string> first = select names, $# < MaxNamesInText;
        string more = names.size() > first.size() ? sprintf(" and %d more", names.size() - first.size()) : "";
        return sprintf("the child providers %s%s have the same GraphQL name",
            AbstractDataProvider::getErrorNames(first), more);
    }

    #! notes a child provider that is left out of the schema
    private skipChild(*string name, string code, string desc, *string field) {
        push skipped_children, <GraphQLSkippedChildInfo>{
            "name": name,
            "field": field,
            "code": code,
            "desc": desc,
        };
    }

    #! generates the create/update/delete/upsert mutation fields and resolvers for a child provider
    /** Child write operations are gated on the child provider's own capability flags. \c update and
        \c delete take the raw DPQL \c where selector (validated against the child schema), not a
        typed filter, so per-provider filter-operator gating stays unambiguous. Each resolver builds
        a fresh child spec at call time via @ref makeChildSpec() (the child provider may be
        request-scoped).

        @return a hash with \c fields (the Mutation field SDL lines), \c resolvers (keyed by field
        name), and \c defs (any generated \c input type SDL, e.g. the child \c SetInput)
    */
    private hash<auto> generateChildMutations(string cn, string childField, string childTypeName,
            hash<string, AbstractDataField> crt, hash<DataProviderInfo> cinfo,
            AbstractDataProvider parentP, bool c_allow_templates, bool c_return_records) {
        list<string> mut_fields();
        hash<auto> mut_resolvers();
        list<string> set_defs();

        bool c_can_filter = cinfo.supports_search_expressions;
        string cMutReturn = c_return_records ? sprintf("[%s!]!", childTypeName) : "Int!";

        # child input field lines (create/upsert args) and set lines (update); non-scalar fields
        # reuse the shared input-type generation (nested input types are de-duplicated globally)
        list<string> cInputLines();
        list<string> cSetLines();
        foreach string cfn in (keys crt) {
            string cgql = sanitizeName(cfn);
            string hint = child_path + "." + cgql;
            cInputLines += sprintf("%s: %s", cgql, mapInputFieldType(crt{cfn}, hint, False));
            cSetLines += sprintf("  %s: %s", cgql, mapInputFieldType(crt{cfn}, hint, True));
        }
        string cCreateArgs = cInputLines.join(", ");

        string cnCapture = cn;
        if (cinfo.supports_create) {
            mut_fields += sprintf("  %sCreate(%s): %s", childField, cCreateArgs, childTypeName);
            mut_resolvers{childField + "Create"} = auto sub (auto parent, hash<auto> args, auto ctx) {
                return DataProviderGraphQLSchema::execCreate(DataProviderGraphQLSchema::makeChildSpec(
                    parentP, cnCapture, c_allow_templates, c_return_records), args);
            };
        }
        if (cinfo.supports_update && c_can_filter) {
            mut_fields += sprintf("  %sUpdate(set: %sSetInput!, where: String): %s",
                childField, childTypeName, cMutReturn);
            set_defs += sprintf("input %sSetInput {\n%s\n}", childTypeName, cSetLines.join("\n"));
            mut_resolvers{childField + "Update"} = auto sub (auto parent, hash<auto> args, auto ctx) {
                return DataProviderGraphQLSchema::execUpdate(DataProviderGraphQLSchema::makeChildSpec(
                    parentP, cnCapture, c_allow_templates, c_return_records), args);
            };
        }
        if (cinfo.supports_delete && c_can_filter) {
            mut_fields += sprintf("  %sDelete(where: String): %s", childField, cMutReturn);
            mut_resolvers{childField + "Delete"} = auto sub (auto parent, hash<auto> args, auto ctx) {
                return DataProviderGraphQLSchema::execDelete(DataProviderGraphQLSchema::makeChildSpec(
                    parentP, cnCapture, c_allow_templates, c_return_records), args);
            };
        }
        if (cinfo.supports_upsert) {
            mut_fields += sprintf("  %sUpsert(%s): String!", childField, cCreateArgs);
            mut_resolvers{childField + "Upsert"} = auto sub (auto parent, hash<auto> args, auto ctx) {
                return DataProviderGraphQLSchema::execUpsert(DataProviderGraphQLSchema::makeChildSpec(
                    parentP, cnCapture, c_allow_templates, c_return_records), args);
            };
        }
        return {"fields": mut_fields, "resolvers": mut_resolvers, "defs": set_defs};
    }

    #! builds a resolver spec for a child provider, re-fetched fresh from its parent
    /** @param parentP the parent data provider
        @param childName the child provider name
        @param allow_templates whether DPQL template references are permitted
        @param return_records whether update/delete return the affected records

        @return a spec hash compatible with the static exec* resolver helpers
    */
    static hash<auto> makeChildSpec(AbstractDataProvider parentP, string childName,
            bool allow_templates, bool return_records) {
        AbstractDataProvider cp = parentP.getChildProvider(childName);
        hash<DataProviderInfo> cinfo = cp.getInfo();
        *hash<auto> searchOpts;
        try {
            searchOpts = cp.getSearchOptions();
        } catch (hash<ExceptionInfo> ex) {
            # child does not support search options; fall back to client-side paging
        }
        return {
            "provider": cp,
            "record_type": cp.getRecordType(),
            "expressions": cinfo.expressions,
            "allow_templates": allow_templates,
            "return_records": return_records,
            "push_paging": exists searchOpts.limit && exists searchOpts.offset,
            "requires_tx": cinfo.transaction_management,
        };
    }

    #! searches a child provider's records, applying limit/offset paging
    static list<auto> searchChild(AbstractDataProvider parentP, string childName, hash<auto> args) {
        AbstractDataProvider cp = parentP.getChildProvider(childName);
        AbstractDataProviderRecordIterator it = cp.searchRecords();
        int limit = args.limit ?? DefaultSearchLimit;
        int offset = args.offset ?? 0;
        list<auto> out();
        int idx = 0;
        int taken = 0;
        while (it.next()) {
            if (idx++ < offset) {
                continue;
            }
            if (taken >= limit) {
                break;
            }
            push out, it.getValue();
            ++taken;
        }
        return out;
    }

    #! builds the effective DPQL for a mutation, requiring at least one selector (mass-mutation guard)
    /** @throw GRAPHQL-EXECUTION-ERROR no \c filter or \c where selector was provided, or the
        resulting filter is invalid
    */
    static string requireSelector(hash<auto> spec, hash<auto> args, string op) {
        *string dpql = DataProviderGraphQLSchema::buildEffectiveDpql(spec, args);
        if (!dpql.val()) {
            throw GRAPHQL_EXECUTION_ERROR, sprintf("%s requires a \"filter\" or \"where\" condition "
                "to select the records to affect", op);
        }
        DataProviderGraphQLSchema::validateWhere(spec, dpql);
        return dpql;
    }

    #! combines the typed \c filter argument (compiled to DPQL) and the raw \c where DPQL string
    /** @return the effective DPQL expression, or @ref NOTHING if no selector was provided
    */
    static *string buildEffectiveDpql(hash<auto> spec, hash<auto> args) {
        list<string> parts();
        if (args.filter.typeCode() == NT_HASH) {
            string fdpql = DataProviderGraphQLSchema::whereInputToDpql(spec, args.filter);
            if (fdpql.val()) {
                parts += fdpql;
            }
        }
        if (args.where.val()) {
            parts += args.where;
        }
        if (!parts) {
            return NOTHING;
        }
        if (parts.size() == 1) {
            return parts[0];
        }
        return "(" + parts.join(") && (") + ")";
    }

    #! compiles a WhereInput value to a DPQL expression string
    /** @param spec the resolver spec (for the gql->provider name map)
        @param filter the coerced WhereInput hash

        @return the DPQL expression (empty string if the filter is empty)
    */
    static string whereInputToDpql(hash<auto> spec, hash<auto> filter) {
        hash<auto> name_map = spec.name_map;
        list<string> clauses();
        foreach string key in (keys filter) {
            switch (key) {
                case "_and": {
                    # combine non-empty sub-clauses with AND; empty sub-filters contribute nothing
                    # (so that {_and: [{}]} does NOT degenerate to "()" and bypass the guard)
                    list<string> subs = select
                        (map DataProviderGraphQLSchema::whereInputToDpql(spec, $1), filter._and),
                        $1.val();
                    if (subs) {
                        clauses += subs.size() == 1 ? subs[0] : "(" + subs.join(") && (") + ")";
                    }
                    break;
                }
                case "_or": {
                    list<string> subs = select
                        (map DataProviderGraphQLSchema::whereInputToDpql(spec, $1), filter._or),
                        $1.val();
                    if (subs) {
                        clauses += "(" + subs.join(") || (") + ")";
                    }
                    break;
                }
                case "_not": {
                    string not_dpql = DataProviderGraphQLSchema::whereInputToDpql(spec, filter._not);
                    # an empty inner filter contributes nothing (avoids a match-everything "!()")
                    if (not_dpql.val()) {
                        clauses += "!(" + not_dpql + ")";
                    }
                    break;
                }
                default: {
                    # a per-field filter; the field must be a known (mapped) record field
                    *string provName = name_map{key};
                    if (!exists provName) {
                        throw GRAPHQL_EXECUTION_ERROR, sprintf("unknown filter field %y", key);
                    }
                    clauses += DataProviderGraphQLSchema::filterFieldToDpql(provName, filter{key});
                    break;
                }
            }
        }
        return (select clauses, $1.val()).join(" && ");
    }

    #! compiles a single field's per-scalar filter to DPQL conditions (AND-ed)
    static string filterFieldToDpql(string provName, hash<auto> ops) {
        string ref = DataProviderGraphQLSchema::quoteFieldRef(provName);
        list<string> conds();
        foreach string op in (keys ops) {
            switch (op) {
                case "eq": conds += sprintf("%s == %s", ref, renderDpqlValue(ops.eq)); break;
                case "ne": conds += sprintf("%s != %s", ref, renderDpqlValue(ops.ne)); break;
                case "gt": conds += sprintf("%s > %s", ref, renderDpqlValue(ops.gt)); break;
                case "gte": conds += sprintf("%s >= %s", ref, renderDpqlValue(ops.gte)); break;
                case "lt": conds += sprintf("%s < %s", ref, renderDpqlValue(ops.lt)); break;
                case "lte": conds += sprintf("%s <= %s", ref, renderDpqlValue(ops.lte)); break;
                case "in": conds += sprintf("%s in %s", ref, renderDpqlValue(ops.in)); break;
                case "nin": conds += sprintf("%s not in %s", ref, renderDpqlValue(ops.nin)); break;
                case "like": conds += sprintf("%s like %s", ref, renderDpqlValue(ops.like)); break;
            }
        }
        return conds.join(" && ");
    }

    #! renders a runtime value as a DPQL literal
    static string renderDpqlValue(auto v) {
        switch (v.typeCode()) {
            case NT_STRING: {
                string s = v;
                s =~ s/\\/\\\\/g;
                s =~ s/"/\\"/g;
                return "\"" + s + "\"";
            }
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
                return v.toString();
            case NT_BOOLEAN:
                return v ? "true" : "false";
            case NT_DATE:
                # DPQL date literals are unquoted ISO-8601 (matching DpqlSerializer); "IF" yields
                # the full ISO form with timezone that the DPQL tokenizer accepts
                return v.format("IF");
            case NT_LIST:
                return "(" + (map renderDpqlValue($1), v).join(", ") + ")";
            case NT_NOTHING:
            case NT_NULL:
                return "null";
            default:
                return renderDpqlValue(v.toString());
        }
    }

    #! renders a DPQL field reference to a record field, quoting names that are not simple identifiers
    /** A field name is one key: a dot in it is escaped, as a dot in a field reference separates the parts of a
        path (@ref DataProvider::DpqlSerializer::fieldReferenceForKey() "DpqlSerializer::fieldReferenceForKey()")
    */
    static string quoteFieldRef(string name) {
        return DpqlSerializer::fieldReferenceForKey(name);
    }

    #! returns the per-scalar filter input-type kind for a type, or @ref NOTHING if not filterable
    /** Only simple scalar fields get a typed filter. Object, list, binary, and free-form hash
        fields are not typed-filterable. Date fields get a \c DateTimeFilter whose operands are the
        \c DateTime custom scalar (ISO-8601 on the wire, rendered as native DPQL date literals).
    */
    private *string scalarFilterKind(AbstractDataProviderType t) {
        # real lists and object types are not typed-filterable
        if (DataProviderGraphQLSchema::getListElementType(t) || t.getFields()) {
            return NOTHING;
        }
        switch (t.getBaseTypeCode()) {
            case NT_INT:
                return "Int";
            case NT_FLOAT:
            case NT_NUMBER:
                return "Float";
            case NT_BOOLEAN:
                return "Boolean";
            case NT_STRING:
                return "String";
            case NT_DATE:
                return "DateTime";
            default:
                # binary, hashes: no typed filter
                return NOTHING;
        }
    }

    #! returns the SDL for the per-scalar filter input type, emitting only the operators the
    #! provider advertises in \c info.expressions (gap 8); the full standard set if unadvertised
    private string filterTypeSdl(string kind) {
        # candidate operator fields per scalar kind
        list<string> candidates;
        switch (kind) {
            case "Int":
            case "Float":
                candidates = ("eq", "ne", "gt", "gte", "lt", "lte", "in", "nin");
                break;
            case "DateTime":
                # ordered comparisons make sense for dates; "like" does not
                candidates = ("eq", "ne", "gt", "gte", "lt", "lte", "in", "nin");
                # the DateTime operands require the custom scalar to be declared and coerced
                registerScalar("DateTime");
                break;
            case "Boolean":
                candidates = ("eq", "ne");
                break;
            default:
                # String (and anything mapped to String)
                candidates = ("eq", "ne", "in", "nin", "like");
                break;
        }
        # gate on the provider's advertised operators when present
        list<string> ops = info.expressions
            ? (select candidates, info.expressions{FilterOpToDpql{$1}})
            : candidates;
        # always keep at least equality so the filter type is non-empty (valid GraphQL input type)
        if (!ops) {
            ops = ("eq",);
        }
        list<string> lines();
        foreach string op in (ops) {
            switch (op) {
                case "in":
                case "nin":
                    lines += sprintf("  %s: [%s!]", op, kind);
                    break;
                case "like":
                    lines += "  like: String";
                    break;
                default:
                    lines += sprintf("  %s: %s", op, kind);
                    break;
            }
        }
        return sprintf("input %sFilter {\n%s\n}", kind, lines.join("\n"));
    }

    #! upserts a record from the GraphQL arguments, returning the record id
    static string execUpsert(hash<auto> spec, hash<auto> args) {
        AbstractDataProvider p = spec.provider;
        return p.upsertRecord(DataProviderGraphQLSchema::toProviderRec(spec, args));
    }

    #! validates a DPQL filter expression against the record schema and rejects template references
    /** @param spec the resolver spec (record type, supported expressions, allow_templates flag)
        @param dpql_where the DPQL filter string

        @throw GRAPHQL-EXECUTION-ERROR the filter is invalid, references unknown fields/operators,
        or (unless \c allow_templates is set) contains a template reference
    */
    static validateWhere(hash<auto> spec, string dpql_where) {
        # validate against the record fields (3rd arg) AND gate operators against the provider's
        # advertised server-side search expressions (4th arg, server_expressions) so a filter
        # cannot use an operator the provider does not actually support
        list<hash<DpqlDiagnostic>> diags = DataProvider::validateDpqlExpression(dpql_where,
            spec.record_type, spec.expressions, spec.expressions);
        list<auto> errs = select diags, $1.severity == "error";
        if (errs) {
            throw GRAPHQL_EXECUTION_ERROR, sprintf("invalid filter expression: %s",
                (map $1.message, errs).join("; "));
        }
        if (!spec.allow_templates) {
            # parse with the same expression set used for validation, then walk the entire tree
            hash<DataProviderExpression> exp =
                DataProvider::parseDpqlExpression(dpql_where, spec.expressions);
            if (DataProviderGraphQLSchema::containsTemplateRef(exp)) {
                throw GRAPHQL_EXECUTION_ERROR, "template references are not permitted in filter "
                    "expressions";
            }
        }
    }

    #! converts a hash of GraphQL argument values to a provider record, recursively round-tripping
    #! sanitized GraphQL field names back to the provider's native names (including nested objects
    #! and lists of objects)
    /** @param spec the resolver spec (record type)
        @param gqlArgs the GraphQL argument values of the record
        @param path the place of the record in the arguments, or that of the list with the record, for errors
        @param index the index of the record, if it is in a list

        @return the record with the provider's native field names

        @throw GRAPHQL-EXECUTION-ERROR a name in an object is not the name of a field, or it does not stand for one
        field only
    */
    static hash<auto> toProviderRec(hash<auto> spec, hash<auto> gqlArgs, string path = "", *int index) {
        try {
            return DataProviderGraphQLSchema::toProviderRecFields(spec.record_type, gqlArgs);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != GRAPHQL_EXECUTION_ERROR) {
                rethrow;
            }
        }
        # the places of the values are only made for an error: the same error is raised again, with its place
        return DataProviderGraphQLSchema::toProviderRecFields(spec.record_type, gqlArgs,
            exists index ? sprintf("%s[%d]", path, index) : path);
    }

    #! recursively maps GraphQL input values to provider field names, driven by the provider's field
    #! schema (so nested object and list-of-object arguments round-trip their sanitized names too)
    /** @param fields the provider field schema (gql names are derived from these via
        @ref sanitizeName()); if @ref NOTHING the input is passed through unchanged
        @param gqlArgs the coerced GraphQL input hash (keyed by sanitized GraphQL names); an object that is a \c JSON
        value in the schema can also have the provider's own field names, as in the \c JSON values that are returned
        @param path the place of the object in the arguments, for errors; empty for the arguments themselves, and not
        given if an error needs no place
        @param other_fields if the object can have fields that are not in \a fields; they are returned as they are

        @return a hash keyed by the provider's native field names

        @throw GRAPHQL-EXECUTION-ERROR a name is not the name of a field, or it does not stand for one field only
    */
    static hash<auto> toProviderRecFields(*hash<string, AbstractDataField> fields, hash<auto> gqlArgs,
            *string path, bool other_fields = False) {
        if (!fields) {
            return gqlArgs;
        }
        # the names in the arguments by field; a JSON value can have the provider's own names
        hash<string, string> names();
        foreach string fname in (keys fields) {
            if (gqlArgs.hasKey(fname)) {
                names{fname} = fname;
            }
        }
        # the names that are not the provider's own name of a field
        hash<auto> others = gqlArgs - (keys fields);
        if (others) {
            hash<string, string> gql_names();
            # the GraphQL names that several fields have
            hash<string, bool> ambiguous();
            foreach string fname in (keys fields) {
                # a field with a GraphQL name as its own name has no other name
                if (fname =~ /^[_A-Za-z][_0-9A-Za-z]*\z/) {
                    continue;
                }
                string name = DataProviderGraphQLSchema::sanitizeName(fname);
                if (gql_names.hasKey(name)) {
                    ambiguous{name} = True;
                } else {
                    gql_names{name} = fname;
                }
            }
            foreach string name in (keys others) {
                *string fname = gql_names{name};
                if (exists fname && !ambiguous{name} && !gqlArgs.hasKey(fname)) {
                    names{fname} = name;
                    remove others{name};
                    continue;
                }
                if (other_fields) {
                    continue;
                }
                string error_name = AbstractDataProvider::getErrorName(name);
                string place = path.val() ? AbstractDataProvider::getErrorName(path) : "the arguments";
                if (!exists fname) {
                    throw GRAPHQL_EXECUTION_ERROR, sprintf("unknown field %s in %s", error_name, place);
                }
                if (ambiguous{name}) {
                    throw GRAPHQL_EXECUTION_ERROR, sprintf("the name %s in %s stands for more than one field: %s",
                        error_name, place, AbstractDataProvider::getErrorNames((select keys fields,
                            DataProviderGraphQLSchema::sanitizeName($1) == name)));
                }
                throw GRAPHQL_EXECUTION_ERROR, sprintf("the names %s and %s in %s stand for the same field",
                    AbstractDataProvider::getErrorName(fname), error_name, place);
            }
        }
        hash<auto> out();
        foreach string fname in (keys fields) {
            *string name = names{fname};
            if (exists name) {
                out{fname} = DataProviderGraphQLSchema::convertInputValue(fields{fname}.getType(), gqlArgs{name},
                    exists path ? (path.val() ? path + "." + name : name) : NOTHING);
            }
        }
        return out + others;
    }

    #! recursively converts a single GraphQL input value to its provider representation, descending
    #! into nested object types and lists of objects to round-trip field names
    /** @param t the type of the value
        @param v the value
        @param path the place of the value in the arguments, for errors; not given if an error needs no place

        @return the value with the provider's native field names

        @throw GRAPHQL-EXECUTION-ERROR a name in an object is not the name of a field, or it does not stand for one
        field only
    */
    static auto convertInputValue(AbstractDataProviderType t, auto v, *string path) {
        if (!exists v) {
            return v;
        }
        # a real list type has an element type; recurse into each element
        *AbstractDataProviderType et = DataProviderGraphQLSchema::getListElementType(t);
        if (et && v.typeCode() == NT_LIST) {
            return exists path
                ? (map DataProviderGraphQLSchema::convertInputValue(et, $1, sprintf("%s[%d]", path, $#)), v)
                : (map DataProviderGraphQLSchema::convertInputValue(et, $1), v);
        }
        *hash<string, AbstractDataField> fields = t.getFields();
        if (fields && v.typeCode() == NT_HASH) {
            return DataProviderGraphQLSchema::toProviderRecFields(fields, v, path,
                DataProviderGraphQLSchema::hasOtherFields(t));
        }
        return v;
    }

    #! returns @ref True if a value of a type with fields can have other fields as well
    /** The type of a record or a hashdecl tells it; the values of any other type with fields, such as a file, are
        checked by the type itself, so the provider gets their other fields
    */
    private static bool hasOtherFields(AbstractDataProviderType t) {
        if (t instanceof HashDataType) {
            return exists cast<HashDataType>(t).getDefaultOtherFieldType();
        }
        return !(t instanceof HashDeclDataType);
    }

    #! recursively determines whether a parsed DPQL expression contains a template reference
    /** @param node a parsed DPQL node (@ref DataProvider::DataProviderExpression, @ref DataProvider::DataProviderFieldReference,
        @ref DataProvider::DataProviderTemplateReference, or a literal value)

        @return @ref True if a template reference appears anywhere in the expression tree
    */
    static bool containsTemplateRef(auto node) {
        switch (node.typeCode()) {
            case NT_HASH:
                # a DataProviderTemplateReference is identified by its "tmpl_context" member
                if (inlist("tmpl_context", keys node)) {
                    return True;
                }
                # recurse into every member value (not just expression args) so a template
                # reference nested in any node shape is detected
                foreach auto v in (node.values()) {
                    if (containsTemplateRef(v)) {
                        return True;
                    }
                }
                return False;
            case NT_LIST:
                foreach auto v in (node) {
                    if (containsTemplateRef(v)) {
                        return True;
                    }
                }
                return False;
            default:
                return False;
        }
    }

    #! returns the element type of a real list type, or @ref NOTHING for any other type
    /** Other types also report isList(): "soft" scalar types accept a list, and an optional object can be compared with
        an optional list; the base type tells what the values are
    */
    private static *AbstractDataProviderType getListElementType(AbstractDataProviderType t) {
        if (t.getBaseTypeCode() == NT_LIST) {
            return t.getElementType();
        }
    }

    #! maps a data provider field to a GraphQL type string
    /** @param field the data provider field
        @param name_hint the suggested name for a generated GraphQL type
        @param force_optional if @ref True, the type is never marked non-null (used for the
        \c SetInput type where every field is optional)
    */
    private string mapFieldType(AbstractDataField field, string name_hint, bool force_optional) {
        return mapFieldTypeAtDepth(field, name_hint, 0, force_optional);
    }

    #! maps a field to a GraphQL type reference at the given nesting depth
    private string mapFieldTypeAtDepth(AbstractDataField field, string name_hint, int depth,
            bool force_optional) {
        string base = mapType(field.getType(), name_hint, depth);
        if (!force_optional && field.isMandatory()) {
            base += "!";
        }
        return base;
    }

    #! returns the deepest level at which object types are generated for the fields of a record
    /** The level is found before any type is generated, so that it depends neither on the order of the fields nor on
        their number of nested types

        @param record the fields of the record

        @return the deepest level with at most \c max_generated_types object types in it and in the levels above it; 0,
        the level of the types of the record's own fields, if there is no other
    */
    private int getObjectTypeDepth(hash<string, AbstractDataField> record) {
        int max_depth = max_type_depth;
        # the number of the object types in the levels before the current one
        int count = 0;
        # the number of the object types found in each level
        hash<string, int> counts = {};
        # the fields to read in each level; a type is counted before its fields are added
        hash<auto> levels = {};
        push levels."0", record;
        for (int depth = 0; depth <= max_depth && levels; ++depth) {
            string key = depth.toString();
            # an object type in nested lists is found some levels before its own
            if (depth && count + (counts{key} ?? 0) > max_generated_types) {
                return depth - 1;
            }
            foreach hash<auto> fields in (remove levels{key}) {
                foreach AbstractDataField field in (fields.iterator()) {
                    AbstractDataProviderType t = field.getType();
                    # as in mapType(): a list's element type is one level deeper, and so are an object's fields
                    int level = depth;
                    while (level <= max_depth) {
                        *AbstractDataProviderType et = DataProviderGraphQLSchema::getListElementType(t);
                        if (!et) {
                            break;
                        }
                        t = et;
                        ++level;
                    }
                    if (level > max_depth) {
                        continue;
                    }
                    *hash<string, AbstractDataField> type_fields = t.getFields();
                    if (!type_fields) {
                        continue;
                    }
                    string level_key = level.toString();
                    int level_count = (counts{level_key} ?? 0) + 1;
                    if (level && count + level_count > max_generated_types) {
                        if (level == depth) {
                            return depth - 1;
                        }
                        max_depth = level - 1;
                        continue;
                    }
                    counts{level_key} = level_count;
                    push levels{(level + 1).toString()}, type_fields;
                }
            }
            count += counts{key} ?? 0;
        }
        return max_depth;
    }

    #! recursively maps a data provider type to a GraphQL type reference, generating nested object
    #! types and registering custom scalars (\c DateTime, \c Base64, \c JSON) as needed
    /** @param t the data provider type
        @param name_hint the path that gives the name if a nested object type must be generated; see getTypeName()
        @param depth the current nesting depth; past @ref max_type_depth the type collapses to the
        \c JSON custom scalar (guards against unbounded/recursive types)
    */
    private string mapType(AbstractDataProviderType t, string name_hint, int depth) {
        if (depth > max_type_depth) {
            registerScalar("JSON");
            return "JSON";
        }
        # a real list type has a single element type
        *AbstractDataProviderType et = DataProviderGraphQLSchema::getListElementType(t);
        if (et) {
            return sprintf("[%s!]", mapType(et, name_hint + ".[]", depth + 1));
        }
        *hash<string, AbstractDataField> fields = t.getFields();
        if (fields) {
            if (depth > object_type_depth || !hasOwnTypes(name_hint)) {
                registerScalar("JSON");
                return "JSON";
            }
            return buildObjectType(name_hint, fields, depth);
        }
        return mapScalarType(t);
    }

    #! maps a leaf (scalar) data provider type to a GraphQL scalar name, registering any required
    #! custom scalar (\c DateTime, \c Base64, \c JSON); shared by the output and input type mappers
    private string mapScalarType(AbstractDataProviderType t) {
        switch (t.getBaseTypeCode()) {
            case NT_INT:
                return "Int";
            case NT_FLOAT:
            case NT_NUMBER:
                return "Float";
            case NT_BOOLEAN:
                return "Boolean";
            case NT_STRING:
                return "String";
            case NT_DATE:
                registerScalar("DateTime");
                return "DateTime";
            case NT_BINARY:
                registerScalar("Base64");
                return "Base64";
            case NT_HASH:
                # a free-form hash with no declared fields
                registerScalar("JSON");
                return "JSON";
            default:
                return "String";
        }
    }

    #! maps a data provider field to a GraphQL type string for use in input position (create/update/
    #! upsert arguments), generating nested \c input types for non-scalar fields
    private string mapInputFieldType(AbstractDataField field, string name_hint, bool force_optional) {
        return mapInputFieldTypeAtDepth(field, name_hint, 0, force_optional);
    }

    #! maps a field to a GraphQL input type reference at the given nesting depth
    private string mapInputFieldTypeAtDepth(AbstractDataField field, string name_hint, int depth,
            bool force_optional) {
        string base = mapInputType(field.getType(), name_hint, depth);
        if (!force_optional && field.isMandatory()) {
            base += "!";
        }
        return base;
    }

    #! recursively maps a data provider type to a GraphQL input type reference, generating nested
    #! \c input object types (rather than output object types) and registering custom scalars
    /** GraphQL requires a distinct \c input type for object values used as arguments; this mirrors
        @ref mapType() but emits \c input types so create/update/upsert arguments are valid.
    */
    private string mapInputType(AbstractDataProviderType t, string name_hint, int depth) {
        if (depth > max_type_depth) {
            registerScalar("JSON");
            return "JSON";
        }
        *AbstractDataProviderType et = DataProviderGraphQLSchema::getListElementType(t);
        if (et) {
            return sprintf("[%s!]", mapInputType(et, name_hint + ".[]", depth + 1));
        }
        *hash<string, AbstractDataField> fields = t.getFields();
        if (fields) {
            if (depth > object_type_depth || !hasOwnTypes(name_hint)) {
                registerScalar("JSON");
                return "JSON";
            }
            return buildInputType(name_hint, fields, depth);
        }
        return mapScalarType(t);
    }

    #! returns the name of the generated type for a path
    /** @param path the names that lead to the value, separated by dots: the name of the record type first, then GraphQL
        field names, \c "*" for a child provider and \c "[]" for an element of a list
        @param input if the name of the input type is returned; the names of the types that it is in also have
        \c "Input"

        Two paths can give the same name, for example \c "r.a.b" and \c "r.aB".
    */
    private static string getTypeName(string path, bool input = False) {
        list<string> l = path.split(".");
        string rv = l[0];
        for (int i = 1; i < l.size(); ++i) {
            rv += TypeNameParts{l[i]} ?? capitalize(l[i]);
            # the record of a child provider has no input type
            if (input && l[i] != "*" && l[i - 1] != "*" && l[i + 1] != "[]") {
                rv += "Input";
            }
        }
        return rv;
    }

    #! takes names for types, if none of them is taken; otherwise the field with the given path has no types of its own
    private bool takeTypeNames(string path, list<string> names) {
        *string name = (select names, type_paths.hasKey($1))[0];
        if (!name) {
            map type_paths{$1} = path, names;
            if (child_path) {
                child_type_names += names;
            }
            return True;
        }
        string owner = type_paths{name};
        if (child_path && owner != child_path && owner.find(child_path + ".") != 0) {
            throw GRAPHQL_SCHEMA_ERROR, sprintf("the GraphQL type name %y is already that of a type of the provider "
                "itself or of another child provider", name), SKIPPED_TYPE_NAME;
        }
        # the place without the record
        string field = replace(path.substr((child_path ?? record_type_name).size() + 1), ".[]", "[]");
        skipChild(child_name, SKIPPED_TYPE_NAME, sprintf("the field %y has the type JSON, as the GraphQL type name %y "
            "is already that of another type of the record", field, name), field);
        return False;
    }

    #! returns True if the object with the given path has types of its own, for output and for input
    /** This is decided once, for both types, so that a value that is read can be written.
    */
    private bool hasOwnTypes(string path) {
        if (!own_types.hasKey(path)) {
            own_types{path} = takeTypeNames(path, (getTypeName(path), getTypeName(path, True)));
        }
        return own_types{path};
    }

    #! generates (once) a nested GraphQL object type for a hash of fields and returns its name
    /** @throw GRAPHQL-SCHEMA-ERROR two fields have the same GraphQL name; the input type of the same fields is
        generated after this one
    */
    private string buildObjectType(string path, hash<string, AbstractDataField> fields, int depth) {
        string type_name = getTypeName(path);
        if (!exists extra_type_defs{type_name}) {
            # register a placeholder first so a recursive type does not loop indefinitely
            extra_type_defs{type_name} = "";
            list<string> lines();
            # the fields by their GraphQL names
            hash<string, string> names = {};
            foreach string fn in (keys fields) {
                string gqlfn = sanitizeName(fn);
                if (names.hasKey(gqlfn)) {
                    throw GRAPHQL_SCHEMA_ERROR, sprintf("the type %y of data provider %y has fields %y and %y that "
                        "both map to the GraphQL field name %y; rename one to expose this provider over GraphQL",
                        type_name, provider.getName(), names{gqlfn}, fn, gqlfn);
                }
                names{gqlfn} = fn;
                lines += sprintf("  %s: %s", gqlfn,
                    mapFieldTypeAtDepth(fields{fn}, path + "." + gqlfn, depth + 1, False));
                # if the GraphQL field name was sanitized, the default resolver would read the wrong
                # key from the record hash, so register a resolver that reads the provider's name
                if (gqlfn != fn) {
                    output_field_resolvers{type_name}{gqlfn} = makeFieldReader(fn);
                }
            }
            extra_type_defs{type_name} = sprintf("type %s {\n%s\n}", type_name, lines.join("\n"));
        }
        return type_name;
    }

    #! generates (once) a nested GraphQL \c input object type for a hash of fields and returns its
    #! name; nested non-scalar fields recurse into further \c input types
    /** Input-side field-name round-tripping is handled structurally by @ref toProviderRecFields()
        (driven by the provider record type), so no per-field resolver registration is needed here.
    */
    private string buildInputType(string path, hash<string, AbstractDataField> fields, int depth) {
        string type_name = getTypeName(path, True);
        if (!exists extra_input_defs{type_name}) {
            # register a placeholder first so a recursive type does not loop indefinitely
            extra_input_defs{type_name} = "";
            list<string> lines();
            foreach string fn in (keys fields) {
                string gqlfn = sanitizeName(fn);
                lines += sprintf("  %s: %s", gqlfn,
                    mapInputFieldTypeAtDepth(fields{fn}, path + "." + gqlfn, depth + 1, False));
            }
            extra_input_defs{type_name} = sprintf("input %s {\n%s\n}", type_name, lines.join("\n"));
        }
        return type_name;
    }

    #! returns a resolver that reads the given (provider) field name from the parent record
    static code makeFieldReader(string field_name) {
        return auto sub (auto parent, hash<auto> args, auto ctx) {
            return parent.typeCode() == NT_HASH ? parent{field_name} : NOTHING;
        };
    }

    #! records that a custom scalar must be declared in the SDL and coerced at runtime
    private registerScalar(string name) {
        needed_scalars{name} = True;
    }

    #! capitalizes the first character of a string
    static string capitalize(string s) {
        return s.empty() ? s : s[0].upr() + s.substr(1);
    }

    #! builds the custom-scalar coercer map for the scalars used by the generated schema
    private hash<auto> buildScalarCoercers() {
        hash<auto> c();
        if (needed_scalars.DateTime) {
            c.DateTime = {
                # input: ISO-8601 string -> Qore date; output: Qore date -> ISO-8601 string
                "input": auto sub (auto v) { return v.typeCode() == NT_DATE ? v : date(v); },
                "output": auto sub (auto v) {
                    return v.typeCode() == NT_DATE ? v.format("YYYY-MM-DDTHH:mm:SS") : v;
                },
            };
        }
        if (needed_scalars.Base64) {
            c.Base64 = {
                "input": auto sub (auto v) {
                    return v.typeCode() == NT_BINARY ? v : parse_base64_string(v);
                },
                "output": auto sub (auto v) {
                    return v.typeCode() == NT_BINARY ? make_base64_string(v) : v;
                },
            };
        }
        # the JSON scalar passes structured values through unchanged (no coercer)
        return c;
    }

    #! converts an arbitrary name to a valid GraphQL name (\c /[_A-Za-z][_0-9A-Za-z]*/)
    static string sanitizeName(string name) {
        string out = name;
        # replace any character that is not a valid GraphQL name character with an underscore
        out =~ s/[^_0-9A-Za-z]/_/g;
        # a name may not start with a digit
        if (out =~ /^[0-9]/) {
            out = "_" + out;
        }
        if (!out.val()) {
            out = "_";
        }
        return out;
    }
}
}
