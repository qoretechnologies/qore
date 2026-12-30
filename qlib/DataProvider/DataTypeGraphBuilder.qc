# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DataTypeGraphBuilder class definition


/** DataTypeGraphBuilder.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the DataProvider module
public namespace DataProvider {
#! Identifies types, so that code that follows the types that a type refers to finds each type once
/** The type of a member of a @ref hashdecl "hashdecl" is a new object each time that it is read, so a hashdecl that
    refers to itself, directly or through other hashdecls, has no end of type objects.  The types that only a hashdecl
    describes are the same type here if they have the same hashdecl and the same name, as in a
    @ref DataProvider::DataTypeGraphBuilder "DataTypeGraphBuilder"; every other type is only the same as itself.

    @par Example:
    @code{.py}
sub count_types(AbstractDataProviderType type, DataTypeIdentities ids, reference<hash<string, int>> counts) {
    if (counts{ids.get(type)}++) {
        return;
    }
    map count_types($1.getType(), ids, \counts), type.getFields().iterator();
}
    @endcode

    @note An object can be used by several threads at the same time

    @since DataProvider 3.69
*/
public class DataTypeIdentities {
    private {
        #! The types of hashdecls that were identified
        hash<Priv::TypeIdentities> identities = <Priv::TypeIdentities>{};

        #! Serializes the calls, as each one can add a hashdecl
        Mutex lck();
    }

    #! Returns a string that identifies the type among the types that this object identifies
    /** @param type the type to identify

        @return the identity of the type, which is only valid with others of the same object
    */
    string get(AbstractDataProviderType type) {
        AutoLock al(lck);
        *hash<Priv::TypeIdentities> outer = Priv::type_identities;
        Priv::type_identities = identities;
        on_exit {
            identities = Priv::type_identities;
            Priv::type_identities = outer;
        }
        return Priv::get_described_identity(type);
    }
}

#! Describes types with one type table, in which each type with fields and each union type is described once
/** Each type with fields and each union type that an added type refers to, directly or through other types, is
    described once in the type table under a key, and every reference to it is a description that gives the key in
    @ref DataProvider::DataTypeInfo::type_ref "type_ref"; other types are described in place.  Types added later share
    the table: a type that an earlier type already refers to is not described again, so the descriptions of many
    types, such as the option types of all actions of an application, take as much as the distinct types do.

    The keys are \c "1", \c "2", ... in the order in which the types are first referred to, and types and fields
    described in place have an empty \c unique_key, so the same types added in the same order are always described
    identically.

    @ref DataProvider::AbstractDataProviderType::getInfoGraph() "AbstractDataProviderType::getInfoGraph()" describes
    one type with a table of its own.

    @par Example:
    @code{.py}
DataTypeGraphBuilder builder();
hash<string, hash<DataTypeInfo>> options = map {$1.key: builder.add($1.value.type)}, action.options.pairIterator();
hash<string, hash<DataTypeInfo>> types = builder.getTypes();
# restore an option type
AbstractDataProviderType t = AbstractDataProviderType::getFromGraph(<DataTypeGraphInfo>{
    "type": options.customer,
    "types": types,
});
    @endcode

    The types that only a @ref hashdecl "hashdecl" describes, such as those of the members of other hashdecls, are the
    same type if they have the same hashdecl and the same name; every other type is only the same as itself.

    @note Only one type graph can be described at a time in a thread

    @since DataProvider 3.11
*/
public class DataTypeGraphBuilder {
    private {
        #! The key of each type in the graph, by its identity
        hash<string, string> key_map = {};

        #! The identities of the types of hashdecls in the graph
        hash<Priv::TypeIdentities> identities = <Priv::TypeIdentities>{};

        #! The descriptions of the types with fields and the union types, by key
        hash<string, hash<DataTypeInfo>> types = {};

        #! The keys of the types that the description of each type refers to, by key; see getDescription()
        hash<string, hash<string, bool>> type_refs = {};

        #! If simplified type names are returned
        *bool simple;
    }

    #! Creates the object
    /** @param simple if @ref True, the descriptions have simplified type names in \c types_accepted and
        \c types_returned
    */
    constructor(*bool simple) {
        self.simple = simple;
    }

    #! Adds a type to the graph and returns its description
    /** Every type with fields and every union type that the type refers to, directly or through other types, and
        that the table does not describe yet, is described in the table

        @param type the type to describe

        @return the description of the type: a reference if it is a type with fields or a union type, otherwise the
        description of the type, which refers to the types it is made of

        @note A type whose example needs too many values is described without an example; see
        @ref DataProvider::AbstractDataProviderType::getExampleValue() "AbstractDataProviderType::getExampleValue()"

        @throw DATA-TYPE-GRAPH-ERROR a type graph is already being described in this thread

        @since DataProvider 3.49 the number of values made for the examples in one description has a limit
    */
    hash<DataTypeInfo> add(AbstractDataProviderType type) {
        if (tgraph) {
            throw "DATA-TYPE-GRAPH-ERROR", "a type graph is already being described in this thread";
        }
        tgraph = <TypeGraphState>{
            "key_map": key_map,
        };
        on_exit remove tgraph;
        *hash<Priv::TypeIdentities> outer_identities = Priv::type_identities;
        Priv::type_identities = identities;
        on_exit Priv::type_identities = outer_identities;
        # a type's own method can add a type while the type is described; the descriptions kept for that description
        # have no references to the table
        *hash<string, hash<DataTypeInfo>> outer_descriptions = Priv::imap;
        remove Priv::imap;
        on_exit if (outer_descriptions) {
            Priv::imap = outer_descriptions;
        } else {
            remove Priv::imap;
        }
        # the examples of all fields in the table have one count
        bool first_example = Priv::open_examples();
        on_exit if (first_example) {
            remove Priv::exmade;
        }
        # the table is only extended when every new type is described
        hash<string, hash<DataTypeInfo>> new_types = {};
        hash<DataTypeInfo> rv = type.getInfo(simple);
        while (tgraph.queue) {
            hash<TypeGraphItem> item = shift tgraph.queue;
            tgraph.build = item.uh;
            new_types{item.key} = item.type.getInfo(simple);
        }
        key_map = tgraph.key_map;
        identities = Priv::type_identities;
        types += new_types;
        return rv;
    }

    #! Returns the descriptions of the types with fields and the union types, by key
    hash<string, hash<DataTypeInfo>> getTypes() {
        return types;
    }

    #! Returns a type graph description of a description returned by add()
    /** @param type a description returned by add()

        @return a type graph description with the type table of all types added
    */
    hash<DataTypeGraphInfo> getGraph(hash<DataTypeInfo> type) {
        return <DataTypeGraphInfo>{
            "type": type,
            "types": types,
        };
    }

    #! Returns a description returned by add() with the part of the type table that it needs
    /** The description can be restored alone, with
        @ref DataProvider::AbstractDataProviderType::get(hash<DataTypeInfo>) "AbstractDataProviderType::get()", or be
        serialized by itself: \c type_graph gives the types that it refers to, directly or through other types.  The
        descriptions of the types are shared in memory with those of the table; in serialized form each description
        has its own copy.

        A type that is already in the table keeps its first description: a change made to a type after it was added is
        not in the descriptions that this object gives.

        @param type a description returned by add() of the same object; the keys of the types are only valid in one
        object, so with a description from another object the types can be wrong if this object has the same keys

        @return the description with \c type_graph, or the description as it is if it refers to no type

        @par Example:
        @code{.py}
DataTypeGraphBuilder builder();
hash<string, hash<DataTypeInfo>> info = map {$1.key: builder.getDescription(builder.add($1.value))},
    types.pairIterator();
AbstractDataProviderType type = AbstractDataProviderType::get(info.order);
        @endcode

        @throw DATA-TYPE-GRAPH-ERROR the description refers to a type that is not in the type table of this object

        @since DataProvider 3.60
    */
    hash<DataTypeInfo> getDescription(hash<DataTypeInfo> type) {
        hash<string, bool> found = {};
        DataTypeGraphBuilder::addRefs(type, \found);
        if (!found) {
            return type;
        }
        hash<string, hash<DataTypeInfo>> graph = {};
        list<string> todo = keys found;
        while (todo) {
            string key = shift todo;
            *hash<DataTypeInfo> info = types{key};
            if (!info) {
                throw "DATA-TYPE-GRAPH-ERROR", sprintf("the description of type %y refers to type %y, which is not in "
                    "the type table", type.name, key);
            }
            graph{key} = info;
            if (!exists type_refs{key}) {
                hash<string, bool> refs = {};
                DataTypeGraphBuilder::addRefs(info, \refs);
                type_refs{key} = refs;
            }
            foreach string ref in (keys type_refs{key}) {
                if (!found{ref}) {
                    found{ref} = True;
                    push todo, ref;
                }
            }
        }
        type.type_graph = graph;
        return type;
    }

    #! Adds the keys of the types that a description refers to, except through the types it refers to
    /** @param info the description
        @param refs the keys found, with the value @ref True
    */
    private:internal static addRefs(hash<DataTypeInfo> info, reference<hash<string, bool>> refs) {
        if (info.type_ref) {
            refs{info.type_ref} = True;
            return;
        }
        foreach hash<DataFieldInfo> field in (info.fields.iterator()) {
            DataTypeGraphBuilder::addRefs(field.type, \refs);
        }
        if (info.element_type) {
            DataTypeGraphBuilder::addRefs(info.element_type, \refs);
        }
        if (info.default_field_type_info) {
            DataTypeGraphBuilder::addRefs(info.default_field_type_info, \refs);
        }
        foreach hash<DataTypeInfo> union_type in (info.union_types) {
            DataTypeGraphBuilder::addRefs(union_type, \refs);
        }
    }
}
}
