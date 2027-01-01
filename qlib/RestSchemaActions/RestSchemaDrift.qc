# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore RestSchemaActions module definition

/*  RestSchemaDrift.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the RestSchemaActions module
public namespace RestSchemaActions {
/** @defgroup RestSchemaDriftKinds REST Schema Drift Kinds
    Classifies one difference between the schema an application was built against and a candidate
    replacement.  The kind is what decides whether an update can be adopted or has to stop for review.
*/
#/@{
#! An exported operation is no longer declared by the schema
public const RSD_OPERATION_REMOVED = "operation-removed";

#! An exported operation's \c operationId changed
/** The operation is still there, but something about it was renamed upstream.  This never renames an
    action - action identity is owned by the manifest - but it is worth knowing about, because a rename
    often accompanies a change in meaning.
*/
public const RSD_OPERATION_RENAMED = "operation-renamed";

#! The schema declares an operation the manifest does not export
/** Reported only for paths the application already exports, so that a new method on a familiar resource
    is noticed; a new endpoint elsewhere is not drift, it is simply out of scope.
*/
public const RSD_OPERATION_ADDED = "operation-added";

#! An option the application exports no longer exists
public const RSD_OPTION_REMOVED = "option-removed";

#! The schema declares an option the action did not previously have
public const RSD_OPTION_ADDED = "option-added";

#! An option moved to a different transport location
public const RSD_OPTION_MOVED = "option-moved";

#! An option's type changed
public const RSD_OPTION_TYPE_CHANGED = "option-type-changed";

#! An option became required, or stopped being required
public const RSD_OPTION_REQUIREDNESS_CHANGED = "option-requiredness-changed";

#! An option's allowed values changed
/** The allowed values of the option itself, of the elements of its list, or of a member of an object in its value
*/
public const RSD_OPTION_VALUES_CHANGED = "option-values-changed";

#! An object in an option's value has a new required member, or a member of it became required
/** @since %RestSchemaActions 1.10
*/
public const RSD_OPTION_MEMBER_REQUIRED = "option-member-required";

#! An object in an option's value no longer has a member
/** @since %RestSchemaActions 1.11
*/
public const RSD_OPTION_MEMBER_REMOVED = "option-member-removed";

#! A member of an object in an option's value, or the values of a map in it, have another type
/** @since %RestSchemaActions 1.11
*/
public const RSD_OPTION_MEMBER_TYPE_CHANGED = "option-member-type-changed";

#! The request body content type changed
public const RSD_CONTENT_TYPE_CHANGED = "content-type-changed";

#! The response published as the action's output changed
public const RSD_RESPONSE_CHANGED = "response-changed";

#! Only documentation changed
public const RSD_DOCUMENTATION_CHANGED = "documentation-changed";

#! An overlay entry no longer names anything the operation declares
public const RSD_OVERLAY_ORPHANED = "overlay-orphaned";

#! Drift kinds that are safe to adopt without changing the manifest
/** An addition or a documentation change cannot invalidate an action that already works; everything else
    changes a contract somebody may be relying on.

    @note This is what a kind normally means.  A new option that is required is not compatible, as no
    existing call gives it, and some differences of the other kinds are; @ref RestSchemaDriftInfo::compatible says it
    for each difference.
*/
public const RestSchemaCompatibleDrift = {
    RSD_OPERATION_ADDED: True,
    RSD_OPTION_ADDED: True,
    RSD_DOCUMENTATION_CHANGED: True,
};
#/@}

#! One difference between two schemas, as it affects an exported action
public hashdecl RestSchemaDriftInfo {
    #! What kind of difference this is
    /** @see @ref RestSchemaDriftKinds
    */
    string kind;

    #! The action affected
    string action;

    #! The option affected, if the difference is about one
    *string option;

    #! A description of the difference, suitable for a review report
    string desc;

    #! The value in the schema the application was built against
    auto old_value;

    #! The value in the candidate schema
    auto new_value;

    #! Whether this difference can be adopted without changing the manifest
    bool compatible;
}

#! Compares an action set against a candidate schema and reports what changed
/** "Staying aligned with an API" has to mean a reproducible reviewed update, not an uncontrolled runtime
    one.  This class produces the report that makes such a review possible: given the action set an
    application ships and a newer schema, it says exactly what would change about every exported action.

    Compatible additions can then be adopted with little effort, while a breaking change stops the update
    until somebody has looked at it.

    @par Example:
    @code{.py}
list<hash<RestSchemaDriftInfo>> drift = RestSchemaDrift::compare(MyApp::ActionSet, new_schema);
if (*list<hash<RestSchemaDriftInfo>> breaking = RestSchemaDrift::getBreaking(drift)) {
    printf("%s\n", RestSchemaDrift::getReport(breaking));
    exit(1);
}
    @endcode
*/
public class RestSchemaDrift {
    #! Compares an action set against a candidate schema
    /** @param action_set the action set the application ships
        @param new_schema the candidate schema

        @return every difference affecting an exported action, in manifest order

        @note An operation that fails to resolve at all against the candidate schema is reported as
        @ref RSD_OPERATION_REMOVED "removed" rather than throwing, so that one broken operation does not
        hide the rest of the report.  An error that ends the work of the thread, such as a time limit, an interrupt or
        a cancellation, says nothing about the operation and is raised.
    */
    static list<hash<RestSchemaDriftInfo>> compare(RestSchemaActionSet action_set,
            AbstractRestSchemaValidator new_schema) {
        list<hash<RestSchemaDriftInfo>> rv = ();
        # the actions of an API share most of their types, so what one action finds equal is not compared again
        RestSchemaRequestTypeComparison request_types();
        RestSchemaResponseTypeComparison response_types();
        foreach string action in (action_set.getActionNames()) {
            RestSchemaActionOperation old_op = action_set.getOperationEx(action);
            hash<RestSchemaActionInfo> info = old_op.getInfo();

            # an action with a host source gains an option from it, so the candidate operation has to be
            # built with the same declaration; without it the action would not resolve at all and the
            # report would call it withdrawn
            *hash<RestSchemaHostSourceInfo> host_source = old_op.getHostSource();

            RestSchemaActionOperation new_op;
            try {
                new_op = new RestSchemaActionOperation(new_schema, info, host_source);
            } catch (hash<ExceptionInfo> ex) {
                # the operation was not built to its end, which does not say that it was removed
                if (is_reader_failure(ex.err)) {
                    rethrow;
                }
                # an operationId change is drift in its own right, not a failure to resolve, so it is
                # retried without the check to see whether the operation is otherwise still there
                if (info.operation_id.val()) {
                    hash<RestSchemaActionInfo> relaxed = info;
                    remove relaxed.operation_id;
                    try {
                        new_op = new RestSchemaActionOperation(new_schema, relaxed, host_source);
                        rv += <RestSchemaDriftInfo>{
                            "kind": RSD_OPERATION_RENAMED,
                            "action": action,
                            "desc": sprintf("the schema now declares operationId %y for \"%s %s\"; the "
                                "manifest expects %y", new_op.getOperation().operationId, info.method.upr(),
                                info.path, info.operation_id),
                            "old_value": info.operation_id,
                            "new_value": new_op.getOperation().operationId,
                            "compatible": False,
                        };
                    } catch (hash<ExceptionInfo> ex2) {
                        if (is_reader_failure(ex2.err)) {
                            rethrow;
                        }
                        rv += RestSchemaDrift::removed(action, info, ex2.desc);
                        continue;
                    }
                } else {
                    rv += RestSchemaDrift::removed(action, info, ex.desc);
                    continue;
                }
            }
            rv += RestSchemaDrift::compareOperation(action, old_op, new_op, request_types, response_types);
        }
        return rv;
    }

    #! Returns only the differences that cannot be adopted without review
    static *list<hash<RestSchemaDriftInfo>> getBreaking(list<hash<RestSchemaDriftInfo>> drift) {
        return (map $1, drift, !$1.compatible) ?: NOTHING;
    }

    #! Returns a human-readable report of the given differences
    /** @param drift the differences to report

        @return a report suitable for printing during a schema update
    */
    static string getReport(*list<hash<RestSchemaDriftInfo>> drift) {
        if (!drift) {
            return "no drift detected\n";
        }
        # grouped by action, because that is the unit somebody reviews
        hash<string, list<hash<RestSchemaDriftInfo>>> by_action = {};
        map by_action{$1.action} += $1, drift;

        string rv = sprintf("%d difference(s) affecting %d action(s):\n", drift.size(), by_action.size());
        foreach hash<auto> i in (by_action.pairIterator()) {
            rv += sprintf("\n%s:\n", i.key);
            foreach hash<RestSchemaDriftInfo> d in (i.value) {
                rv += sprintf("  [%s] %s%s\n", d.compatible ? "ok" : "BREAKING", d.option.val()
                    ? d.option + ": "
                    : "", d.desc);
            }
        }
        return rv;
    }

    #! Returns a drift entry for an operation that no longer resolves
    private static hash<RestSchemaDriftInfo> removed(string action, hash<RestSchemaActionInfo> info,
            string reason) {
        return <RestSchemaDriftInfo>{
            "kind": RSD_OPERATION_REMOVED,
            "action": action,
            "desc": sprintf("\"%s %s\" no longer resolves: %s", info.method.upr(), info.path, reason),
            "old_value": sprintf("%s %s", info.method.upr(), info.path),
            "compatible": False,
        };
    }

    #! Compares one operation resolved against both schemas
    private static list<hash<RestSchemaDriftInfo>> compareOperation(string action,
            RestSchemaActionOperation old_op, RestSchemaActionOperation new_op,
            RestSchemaRequestTypeComparison request_types, RestSchemaResponseTypeComparison response_types) {
        list<hash<RestSchemaDriftInfo>> rv = ();

        *hash<string, AbstractDataField> old_fields = old_op.getRequestFields();
        *hash<string, AbstractDataField> new_fields = new_op.getRequestFields();
        hash<string, hash<RestSchemaFlatFieldInfo>> old_flat = old_op.getFlatMap();
        hash<string, hash<RestSchemaFlatFieldInfo>> new_flat = new_op.getFlatMap();

        foreach hash<auto> i in (old_fields.pairIterator()) {
            *AbstractDataField nf = new_fields{i.key};
            if (!nf) {
                rv += <RestSchemaDriftInfo>{
                    "kind": RSD_OPTION_REMOVED,
                    "action": action,
                    "option": i.key,
                    "desc": sprintf("option %y is no longer declared", i.key),
                    "old_value": i.value.getType().getName(),
                    "compatible": False,
                };
                continue;
            }
            rv += RestSchemaDrift::compareField(action, i.key, i.value, nf, old_flat{i.key}, new_flat{i.key},
                request_types);
        }
        foreach string name in (keys new_fields) {
            if (!exists old_fields{name}) {
                bool required = RestSchemaDrift::isRequired(new_fields{name});
                rv += <RestSchemaDriftInfo>{
                    "kind": RSD_OPTION_ADDED,
                    "action": action,
                    "option": name,
                    "desc": sprintf("option %y is new%s", name, required ? " and required" : ""),
                    "new_value": new_fields{name}.getType().getName(),
                    # no existing caller gives the option, and a default in the schema does not fill it in
                    "compatible": !required,
                };
            }
        }

        # an overlay entry that no longer resolves would silently drop a deliberate presentation choice;
        # building the operation against the new schema already refuses that, so reaching here means every
        # entry still resolves -- except where the overlay names a field that is now gone, which the
        # option-removed entries above report
        rv += RestSchemaDrift::compareRequestContentTypes(action, old_op, new_op);
        rv += RestSchemaDrift::compareResponses(action, old_op, new_op, response_types);
        return rv;
    }

    #! Compares one option across schemas
    private static list<hash<RestSchemaDriftInfo>> compareField(string action, string name,
            AbstractDataField old_field, AbstractDataField new_field, *hash<RestSchemaFlatFieldInfo> old_loc,
            *hash<RestSchemaFlatFieldInfo> new_loc, RestSchemaRequestTypeComparison request_types) {
        list<hash<RestSchemaDriftInfo>> rv = ();

        if (old_loc.loc != new_loc.loc || old_loc.wire_name != new_loc.wire_name) {
            rv += <RestSchemaDriftInfo>{
                "kind": RSD_OPTION_MOVED,
                "action": action,
                "option": name,
                "desc": sprintf("option %y moved from %s %y to %s %y", name, old_loc.loc, old_loc.wire_name,
                    new_loc.loc, new_loc.wire_name),
                "old_value": sprintf("%s:%s", old_loc.loc, old_loc.wire_name),
                "new_value": sprintf("%s:%s", new_loc.loc, new_loc.wire_name),
                "compatible": False,
            };
        }

        string old_type = old_field.getType().getName();
        string new_type = new_field.getType().getName();
        if (old_type != new_type) {
            rv += <RestSchemaDriftInfo>{
                "kind": RSD_OPTION_TYPE_CHANGED,
                "action": action,
                "option": name,
                "desc": sprintf("option %y changed type from %y to %y", name, old_type, new_type),
                "old_value": old_type,
                "new_value": new_type,
                "compatible": False,
            };
        }

        bool old_req = RestSchemaDrift::isRequired(old_field);
        bool new_req = RestSchemaDrift::isRequired(new_field);
        if (old_req != new_req) {
            rv += <RestSchemaDriftInfo>{
                "kind": RSD_OPTION_REQUIREDNESS_CHANGED,
                "action": action,
                "option": name,
                "desc": sprintf("option %y is now %s", name, new_req ? "required" : "optional"),
                "old_value": old_req,
                "new_value": new_req,
                # a newly required option breaks callers that omit it; relaxing one does not
                "compatible": !new_req,
            };
        }

        rv += RestSchemaDrift::compareValues(action, name, "allowed values",
            RestSchemaDrift::getFieldValues(old_field), RestSchemaDrift::getFieldValues(new_field));

        # values that the manifest gives for the elements are the only ones that the action offers, unless the list is
        # open; otherwise the values that the schema allows count, which are in the type of the elements
        bool own_values = (old_field.getElementAllowedValues() && !old_field.getElementAllowedValuesCreatable())
            || (new_field.getElementAllowedValues() && !new_field.getElementAllowedValuesCreatable());
        if (own_values) {
            rv += RestSchemaDrift::compareValues(action, name, "allowed values of the list elements",
                (map $1.value, old_field.getElementAllowedValues()),
                (map $1.value, new_field.getElementAllowedValues()));
        }

        foreach hash<RestSchemaTypeDifference> diff
                in (request_types.compare(name, old_field.getType(), new_field.getType())) {
            if (diff.of_elements) {
                if (!own_values) {
                    rv += RestSchemaDrift::compareValues(action, name, diff.desc, diff.old_value, diff.new_value);
                }
                continue;
            }
            rv += <RestSchemaDriftInfo>{
                "kind": diff.kind,
                "action": action,
                "option": name,
                "desc": diff.desc,
                "old_value": diff.old_value,
                "new_value": diff.new_value,
                "compatible": diff.compatible,
            };
        }

        if (old_field.getDescription() != new_field.getDescription()) {
            rv += <RestSchemaDriftInfo>{
                "kind": RSD_DOCUMENTATION_CHANGED,
                "action": action,
                "option": name,
                "desc": sprintf("option %y documentation changed", name),
                "compatible": True,
            };
        }
        return rv;
    }

    #! Returns the values that an option can have, or @ref nothing if it accepts every value of its type
    /** The field has a list only if its schema or the manifest gives one for the whole value; the values that the
        alternatives of a union allow are in the type.  An open list of the manifest does not restrict anything.
    */
    private static *list<auto> getFieldValues(AbstractDataField field) {
        if (field.getAllowedValues() && !field.getAllowedValuesCreatable()) {
            return map $1.value, field.getAllowedValues();
        }
        return RestSchemaTypeComparison::getValues(field.getType());
    }

    #! Compares two lists of allowed values of an option
    /** @param action the name of the action
        @param name the name of the option
        @param what what the values are, for the description
        @param old_values the values that were allowed; @ref nothing if every value was accepted
        @param new_values the values that are allowed now; @ref nothing if every value is accepted

        @return the difference, if any
    */
    private static list<hash<RestSchemaDriftInfo>> compareValues(string action, string name, string what,
            *list<auto> old_values, *list<auto> new_values) {
        if (old_values == new_values) {
            return ();
        }
        return (<RestSchemaDriftInfo>{
            "kind": RSD_OPTION_VALUES_CHANGED,
            "action": action,
            "option": name,
            "desc": sprintf("option %y %s changed from %y to %y", name, what, old_values, new_values),
            "old_value": old_values,
            "new_value": new_values,
            # the new list has to accept what the old one accepted
            "compatible": RestSchemaTypeComparison::includesValues(new_values, old_values),
        },);
    }

    #! Returns whether a call has to give the option
    /** An option whose type also accepts no value, such as a nullable one, is required by its attribute only
    */
    private static bool isRequired(AbstractDataField field) {
        return field.getType().isMandatory() || (field.getAttributes().required ?? False);
    }

    #! Compares the request content types accepted by an operation
    private static list<hash<RestSchemaDriftInfo>> compareRequestContentTypes(string action,
            RestSchemaActionOperation old_op, RestSchemaActionOperation new_op) {
        # an operation with no request body declares no content types at all
        # the "consumes" member of an operation without request content types is not assigned
        *hash<string, bool> old_consumes = old_op.getOperation().consumes;
        *hash<string, bool> new_consumes = new_op.getOperation().consumes;
        list<string> old_ct = old_consumes ? sort(keys old_consumes) : ();
        list<string> new_ct = new_consumes ? sort(keys new_consumes) : ();
        if (old_ct == new_ct) {
            return ();
        }
        return (<RestSchemaDriftInfo>{
            "kind": RSD_CONTENT_TYPE_CHANGED,
            "action": action,
            "desc": sprintf("request content types changed from %y to %y", old_ct, new_ct),
            "old_value": old_ct,
            "new_value": new_ct,
            "compatible": False,
        },);
    }

    #! Compares the response published as the action's output
    private static list<hash<RestSchemaDriftInfo>> compareResponses(string action,
            RestSchemaActionOperation old_op, RestSchemaActionOperation new_op,
            RestSchemaResponseTypeComparison response_types) {
        list<hash<RestSchemaDriftInfo>> rv = ();
        if (old_op.getResponseCode() != new_op.getResponseCode()) {
            rv += <RestSchemaDriftInfo>{
                "kind": RSD_RESPONSE_CHANGED,
                "action": action,
                "desc": sprintf("the response published as the output changed from %y to %y",
                    old_op.getResponseCode(), new_op.getResponseCode()),
                "old_value": old_op.getResponseCode(),
                "new_value": new_op.getResponseCode(),
                "compatible": False,
            };
        }
        *AbstractDataProviderType old_type = old_op.getResponseType();
        *AbstractDataProviderType new_type = new_op.getResponseType();
        # a response type need not have fields
        *hash<string, AbstractDataField> old_fields = old_type ? old_type.getFields() : NOTHING;
        *hash<string, AbstractDataField> new_fields = new_type ? new_type.getFields() : NOTHING;
        # the names of the fields say what changed only if both outputs are objects, or if there is no other output
        bool compare_names = RestSchemaDrift::isObjectOrNothing(old_type)
            && RestSchemaDrift::isObjectOrNothing(new_type);
        if (compare_names) {
            *list<string> old_out = exists old_fields ? sort(keys old_fields) : NOTHING;
            *list<string> new_out = exists new_fields ? sort(keys new_fields) : NOTHING;
            if (old_out != new_out) {
                *list<string> removed = map $1, old_out, !(new_out ?? ()).contains($1);
                rv += <RestSchemaDriftInfo>{
                    "kind": RSD_RESPONSE_CHANGED,
                    "action": action,
                    "desc": sprintf("the output fields changed; removed: %y, added: %y", removed,
                        (map $1, new_out, !(old_out ?? ()).contains($1))),
                    "old_value": old_out,
                    "new_value": new_out,
                    # a response that gained fields still satisfies everyone reading the old ones
                    "compatible": !removed,
                };
            }
        }
        map rv += <RestSchemaDriftInfo>{
            "kind": RSD_RESPONSE_CHANGED,
            "action": action,
            "desc": $1.desc,
            "old_value": $1.old_value,
            "new_value": $1.new_value,
            "compatible": $1.compatible,
        }, response_types.compare("", old_type, new_type, compare_names);
        return rv;
    }

    #! Returns whether the output is an object, or there is none
    private static bool isObjectOrNothing(*AbstractDataProviderType type) {
        return AbstractDataProviderType::isNothingType(type)
            || (!(type instanceof QoreUnionDataType) && type.getBaseTypeName() == "hash");
    }
}

# one difference between two types; private to the module
hashdecl RestSchemaTypeDifference {
    # the kind of difference, for an option; see @ref RestSchemaDriftKinds
    *string kind;

    # the description, or for the elements of an option's list what the values are
    string desc;

    # the values before and after
    auto old_value;
    auto new_value;

    # whether the difference is in the allowed values of the elements of an option's list, which the caller classifies
    bool of_elements = False;

    bool compatible = False;
}

# two types at the same place in the old and in the new schema, whose contents are still to be compared
hashdecl RestSchemaTypePair {
    # the place, such as "filter.items[].id"
    string path;

    AbstractDataProviderType old_type;
    AbstractDataProviderType new_type;

    # what is known about the place: a combination of the TypePlace* constants
    int place;
}

# only lists were passed on the way to the place
const TypePlaceOnlyLists = 1;

# the types are those of the elements of a list or of the values of a map, so there is no field that is required or not
const TypePlaceElements = 2;

# the caller has compared the names of the members of the two objects
const TypePlaceNamesCompared = 4;

# a type and its key; see RestSchemaTypeComparison::getKey()
hashdecl RestSchemaTypeKey {
    AbstractDataProviderType type;
    string key;
}

# compares types of an old and a new schema, including the types of members and list elements
/* INVARIANT: the comparison ends for types that refer to themselves, directly or through others: a pair of types is
   queued once in a comparison (see enqueue()), and a schema has a finite number of types.

   The queue gives the shortest path of each difference; a type that is used at several places of a value is reported at
   the first one.

   A pair must not be taken for another one, or the differences of one of them are lost: the key of a pair says
   everything that decides which differences are reported for it, so the contents of both types and the place, as far as
   the place counts.

   The keys come from the addresses of objects, so the tables must keep the objects alive: the address of a deleted type
   can be the address of another one later.
*/
class RestSchemaTypeComparison {
    private {
        # the pairs found equal, including all that they refer to, by earlier comparisons
        hash<string, hash<RestSchemaTypePair>> equal();

        # the keys of the contents of types by the hash of the type
        hash<string, hash<RestSchemaTypeKey>> keys_by_type();

        # the pairs that this comparison has seen
        hash<string, hash<RestSchemaTypePair>> seen;

        # whether a difference was left to the caller, so the pairs seen are not all equal although none was found
        bool left_to_caller;

        # the pairs still to be compared
        list<hash<RestSchemaTypePair>> queue;

        # the differences found
        list<hash<RestSchemaTypeDifference>> found;
    }

    #! Returns the differences between two types
    /** @param path the name of the place of the types
        @param old_type the type in the old schema
        @param new_type the type in the new schema
        @param names_compared whether the caller compares the names of the members of the two types itself

        @return the differences, in the order of the schema
    */
    list<hash<RestSchemaTypeDifference>> compare(string path, *AbstractDataProviderType old_type,
            *AbstractDataProviderType new_type, bool names_compared = False) {
        seen = {};
        queue = ();
        found = ();
        left_to_caller = False;
        on_exit {
            seen = {};
            queue = ();
            found = ();
        }
        compareTypes(path, old_type, new_type,
            TypePlaceOnlyLists | (names_compared ? TypePlaceNamesCompared : 0));
        for (int i = 0; i < queue.size(); ++i) {
            hash<RestSchemaTypePair> pair = queue[i];
            if (isObject(pair.old_type)) {
                compareMembers(pair);
            } else {
                compareTypes(pair.path + "[]", pair.old_type.getElementType(), pair.new_type.getElementType(),
                    TypePlaceElements | (pair.place & TypePlaceOnlyLists));
            }
        }
        if (!found && !left_to_caller) {
            equal += seen;
        }
        return found;
    }

    # compares the types at one place, and queues the objects and lists in them
    private abstract compareTypes(string path, *AbstractDataProviderType old_type,
        *AbstractDataProviderType new_type, int place);

    # compares the members of two objects
    private abstract compareMembers(hash<RestSchemaTypePair> pair);

    # queues two objects or two lists, unless they are known
    /* the place must have only the parts that count for the differences in the two types
    */
    private enqueue(string path, AbstractDataProviderType old_type, AbstractDataProviderType new_type, int place) {
        string types = getKey(old_type) + ":" + getKey(new_type);
        string key = sprintf("%s:%d", types, place);
        if (seen{key} || equal{key}) {
            return;
        }
        # an output that refers to itself: its differences are reported for the output, the names by the caller
        if (seen{sprintf("%s:%d", types, place | TypePlaceNamesCompared)}) {
            return;
        }
        hash<RestSchemaTypePair> pair = <RestSchemaTypePair>{
            "path": path,
            "old_type": old_type,
            "new_type": new_type,
            "place": place,
        };
        seen{key} = pair;
        push queue, pair;
    }

    # returns a key for the contents of a type
    /* The optional and the mandatory form of an object type are different objects that mostly have the same field
       objects; without this a type that refers to itself through an optional member would be reported twice.

       Types can share some of their field objects, such as those of a common base in "allOf", so all of them count,
       and so does the type of the other members.
    */
    private string getKey(AbstractDataProviderType type) {
        string id = get_object_unique_hash(type);
        if (*string key = keys_by_type{id}.key) {
            return key;
        }
        *hash<string, AbstractDataField> fields = type.getFields();
        string rv = id;
        if (fields) {
            # the length makes the end of a name certain
            rv = SHA1((foldl $1 + $2, (map sprintf("%d:%s:%s;", $1.key.size(), $1.key,
                get_object_unique_hash($1.value)), fields.pairIterator())) + getMapKey(type));
        }
        keys_by_type{id} = <RestSchemaTypeKey>{"type": type, "key": rv};
        return rv;
    }

    # returns a key for the type of the values of a map; the name says everything about a plain type without a list
    private static string getMapKey(AbstractDataProviderType type) {
        *AbstractDataProviderType values = RestSchemaTypeComparison::getMapType(type);
        if (!values) {
            return "";
        }
        return RestSchemaTypeComparison::isPlain(values) && !RestSchemaTypeComparison::getValues(values)
            ? values.getName()
            : get_object_unique_hash(values);
    }

    # returns the type of the members that an object does not declare, which are the values of a map
    /* it is missing if the object can have no other members
    */
    private static *AbstractDataProviderType getMapType(AbstractDataProviderType type) {
        return type instanceof HashDataType ? cast<HashDataType>(type).getDefaultOtherFieldType() : NOTHING;
    }

    # returns whether an object declares nothing about its members
    private static bool isFreeObject(AbstractDataProviderType type) {
        if (type.getFields()) {
            return False;
        }
        *AbstractDataProviderType values = RestSchemaTypeComparison::getMapType(type);
        return !(type instanceof HashDataType) || (values && !values.hasType());
    }

    # returns the values that the schema allows, or nothing if it allows every value of the type
    /* Objects and lists among the alternatives have no such values, and do not hide those of the others.

       The constraints of a type have the values as text; they are returned in the type of the values, as those of an
       option are.
    */
    static *list<auto> getValues(AbstractDataProviderType type) {
        if (!(type instanceof QoreUnionDataType)) {
            return RestSchemaTypeComparison::getTypedValues(type);
        }
        hash<string, auto> rv();
        foreach AbstractDataProviderType alternative in (RestSchemaTypeComparison::getAlternatives(type)) {
            if (RestSchemaTypeComparison::isObject(alternative) || alternative.getBaseTypeName() == "list") {
                continue;
            }
            *list<auto> values = RestSchemaTypeComparison::getTypedValues(alternative);
            # one alternative that accepts every value is enough
            if (!values) {
                return RestSchemaTypeComparison::getTypedValues(type);
            }
            map rv{AbstractDataProviderType::getEnumValueKey($1) ?? $1.toString()} = $1, values;
        }
        return rv ? rv.values() : RestSchemaTypeComparison::getTypedValues(type);
    }

    # returns the values in the constraints of the type itself, which have them as text, in the type of the values
    private static *list<auto> getTypedValues(AbstractDataProviderType type) {
        *list<string> values = type.getConstraints().enum_values;
        if (!values) {
            return;
        }
        switch (type.getBaseTypeName()) {
            case "int":
                return map $1.toInt(), values;
            case "float":
            case "number":
                return map $1.toNumber(), values;
            case "bool":
                return map parse_boolean($1), values;
        }
        return values;
    }

    # returns whether all values of a list are in another one; without a list every value is allowed
    static bool includesValues(*list<auto> all, *list<auto> values) {
        return !all || (values && !(map True, values, !all.contains($1)));
    }

    # returns whether the type, or an alternative of a union, accepts every value
    private static bool isAnyType(AbstractDataProviderType type) {
        return (map True, RestSchemaTypeComparison::getAlternatives(type), !$1.hasType()) ? True : False;
    }

    # returns whether two types are plain ones with the same name, which says everything but the allowed values
    private static bool isSamePlainType(AbstractDataProviderType old_type, AbstractDataProviderType new_type) {
        return old_type.getName() == new_type.getName() && old_type.className() == new_type.className()
            && RestSchemaTypeComparison::isPlain(old_type) && RestSchemaTypeComparison::isPlain(new_type);
    }

    # returns the alternatives of a union, including those of unions in it, or the type itself
    /* an alternative without a value is left out; AbstractDataProviderType::isMandatory() tells about it
    */
    private static list<AbstractDataProviderType> getAlternatives(AbstractDataProviderType type) {
        if (!(type instanceof QoreUnionDataType)) {
            string base = type.getBaseTypeName();
            return base == "nothing" || base == "null" ? () : (type,);
        }
        list<AbstractDataProviderType> rv = ();
        map rv += RestSchemaTypeComparison::getAlternatives($1), cast<QoreUnionDataType>(type).getUnionTypes();
        return rv;
    }

    # returns whether the type has no members, elements or alternatives; most types of a schema are such plain ones
    private static bool isPlain(AbstractDataProviderType type) {
        return !(type instanceof QoreUnionDataType) && !(type instanceof HashDataType) && !type.getFields()
            && !type.getElementType();
    }

    # returns whether the type, which is not a union, is an object
    private static bool isObject(AbstractDataProviderType type) {
        return type.getBaseTypeName() == "hash";
    }

    # returns the name of the type without the mark of an optional one
    private static string getPlainName(AbstractDataProviderType type) {
        string rv = type.getName();
        rv =~ s/^\*//;
        return rv;
    }

    # finds the alternatives that correspond to each other
    /* The names of alternatives without a schema of their own are not unique, and an alternative can be added before
       others or get another name; so the best match is taken first: the same name and contents, then the same name with
       the most members in common, then one that has all members of the other.  If as many old as new ones are left
       then, they were replaced, and are paired in their order: the name of the union can be the same, so this is what
       shows the difference.

       Alternatives with the same members often differ in the one value that a member such as "type" can have.

       @param old_types alternatives that are all objects or all lists
       @param new_types alternatives of the same kind

       @return the index in new_types by the index in old_types; those without a counterpart are missing
    */
    private static hash<string, int> pairAlternatives(list<AbstractDataProviderType> old_types,
            list<AbstractDataProviderType> new_types) {
        hash<string, int> rv();
        if (old_types.size() == 1 && new_types.size() == 1) {
            rv."0" = 0;
            return rv;
        }
        list<hash<string, string>> old_contents = map RestSchemaTypeComparison::getContents($1), old_types;
        list<hash<string, string>> new_contents = map RestSchemaTypeComparison::getContents($1), new_types;
        # the alternatives still to be paired, by name and in the order of the schema
        hash<string, list<int>> old_names();
        hash<string, list<int>> new_names();
        map old_names{RestSchemaTypeComparison::getPlainName($1)} += ($#,), old_types;
        map new_names{RestSchemaTypeComparison::getPlainName($1)} += ($#,), new_types;
        hash<string, bool> used();
        foreach bool same in ((True, False)) {
            foreach hash<auto> i in (old_names.pairIterator()) {
                bool unique = i.value.size() == 1 && new_names{i.key}.size() == 1;
                foreach int o in (i.value) {
                    if (exists rv{o}) {
                        continue;
                    }
                    *int best;
                    int best_common = 0;
                    foreach int n in (new_names{i.key}) {
                        if (used{n}) {
                            continue;
                        }
                        if (same ? !RestSchemaTypeComparison::isEqual(old_contents[o], new_contents[n]) : !unique
                                && RestSchemaTypeComparison::isOther(old_contents[o], new_contents[n])) {
                            continue;
                        }
                        int common = RestSchemaTypeComparison::getCommon(old_contents[o], new_contents[n]);
                        if (!exists best || common > best_common) {
                            best = n;
                            best_common = common;
                        }
                    }
                    # alternatives that share only a name that is not unique have nothing to do with each other
                    if (exists best && (same || best_common || unique)) {
                        rv{o} = best;
                        used{best} = True;
                    }
                }
            }
        }
        foreach hash<string, string> contents in (old_contents) {
            int o = $#;
            if (!contents || exists rv{o}) {
                continue;
            }
            foreach hash<string, string> other in (new_contents) {
                int common = (map True, keys contents, exists other{$1}).size();
                if (!used{$#} && common && !RestSchemaTypeComparison::isOther(contents, other)
                        && (common == contents.size() || common == other.size())) {
                    rv{o} = $#;
                    used{$#} = True;
                    break;
                }
            }
        }
        if (old_types.size() == new_types.size()) {
            list<int> old_left = (map $#, old_types, !exists rv{$#}) ?? ();
            list<int> new_left = (map $#, new_types, !used{$#}) ?? ();
            map rv{$1} = new_left[$#], old_left;
        }
        return rv;
    }

    # returns what tells alternatives with the same name apart: the members with their allowed values, or the type of
    # the elements
    private static hash<string, string> getContents(AbstractDataProviderType type) {
        if (RestSchemaTypeComparison::isObject(type)) {
            hash<string, string> rv();
            foreach hash<auto> i in (type.getFields().pairIterator()) {
                *list<auto> values = RestSchemaTypeComparison::getValues(i.value.getType());
                rv{i.key} = values ? sprintf("%d:%y", values.size(), sort(values)) : "";
            }
            return rv;
        }
        *AbstractDataProviderType element_type = type.getElementType();
        return element_type ? {element_type.getName(): ""} : {};
    }

    # returns whether two alternatives have the same members with the same allowed values; their order does not count
    private static bool isEqual(hash<string, string> old_contents, hash<string, string> new_contents) {
        return old_contents.size() == new_contents.size()
            && !(map True, old_contents.pairIterator(), new_contents{$1.key} !== $1.value);
    }

    # returns how much two alternatives have in common; the same allowed values of a member say more than its name
    private static int getCommon(hash<string, string> old_contents, hash<string, string> new_contents) {
        int rv = 0;
        foreach hash<auto> i in (old_contents.pairIterator()) {
            if (exists new_contents{i.key}) {
                rv += i.value.val() && new_contents{i.key} == i.value ? 1000 : 1;
            }
        }
        return rv;
    }

    # returns whether a member can have only one value in each of two alternatives, and not the same one
    private static bool isOther(hash<string, string> old_contents, hash<string, string> new_contents) {
        return (map True, old_contents.pairIterator(), $1.value =~ /^1:/ && new_contents{$1.key} =~ /^1:/
            && $1.value != new_contents{$1.key}) ? True : False;
    }

    # returns the path of an alternative; the name is given only if there are several of its kind
    private static string getAlternativePath(string path, AbstractDataProviderType type, int count) {
        return count > 1 ? sprintf("%s<%s>", path, RestSchemaTypeComparison::getPlainName(type)) : path;
    }

    # compares the types of the values of two maps
    /* An object without such a type can have no other members than the declared ones.  The type is missing or accepts
       everything in an object that is no map, so an object that only becomes open or closed is not reported.
    */
    private compareMaps(hash<RestSchemaTypePair> pair) {
        *AbstractDataProviderType old_type = RestSchemaTypeComparison::getMapType(pair.old_type);
        *AbstractDataProviderType new_type = RestSchemaTypeComparison::getMapType(pair.new_type);
        string path = pair.path + "{}";
        if (old_type && new_type) {
            compareTypes(path, old_type, new_type, TypePlaceElements);
        } else if (old_type && old_type.hasType()) {
            addRemovedMember(path, old_type);
        }
    }

    # adds a member that the new type does not have
    private abstract addRemovedMember(string path, AbstractDataProviderType old_type);

    # returns the path of a member
    private static string getMemberPath(string path, string name) {
        return path.val() ? path + "." + name : name;
    }
}

# compares what a caller gives: finds what makes the service refuse a request that it used to accept
class RestSchemaRequestTypeComparison inherits RestSchemaTypeComparison {
    private compareTypes(string path, *AbstractDataProviderType old_type, *AbstractDataProviderType new_type,
            int place) {
        if (!old_type || !new_type) {
            return;
        }
        # the caller compares the type of the option itself, whose name includes the types of list elements
        bool nested = !(place & TypePlaceOnlyLists);
        if (RestSchemaTypeComparison::isSamePlainType(old_type, new_type)) {
            compareValues(path, old_type, new_type, place);
            return;
        }

        list<AbstractDataProviderType> old_alt = RestSchemaTypeComparison::getAlternatives(old_type);
        list<AbstractDataProviderType> new_alt = RestSchemaTypeComparison::getAlternatives(new_type);
        hash<string, list<AbstractDataProviderType>> old_kinds();
        hash<string, list<AbstractDataProviderType>> new_kinds();
        map old_kinds{$1.getBaseTypeName()} += ($1,), old_alt;
        map new_kinds{$1.getBaseTypeName()} += ($1,), new_alt;
        bool changed = sort(keys old_kinds) != sort(keys new_kinds);
        foreach string kind in ("hash", "list") {
            list<AbstractDataProviderType> old_types = old_kinds{kind} ?? ();
            list<AbstractDataProviderType> new_types = new_kinds{kind} ?? ();
            hash<string, int> pairs = RestSchemaTypeComparison::pairAlternatives(old_types, new_types);
            if (pairs.size() != old_types.size() || pairs.size() != new_types.size()) {
                changed = True;
            }
            foreach hash<auto> i in (pairs.pairIterator()) {
                AbstractDataProviderType new_kind = new_types[i.value];
                enqueue(RestSchemaTypeComparison::getAlternativePath(path, new_kind, new_types.size()),
                    old_types[i.key.toInt()], new_kind,
                    kind == "hash" ? 0 : place & TypePlaceOnlyLists);
            }
        }
        # another type of an option is breaking, also if it accepts more
        if (nested && changed) {
            addTypeChange(path, old_type, new_type);
            # this says enough
            return;
        }
        # a member that becomes required has a difference of its own; an element or a value of a map has only its type
        if (nested && (place & TypePlaceElements) && !old_type.isMandatory() && new_type.isMandatory()) {
            addTypeChange(path, old_type, new_type);
        }
        compareValues(path, old_type, new_type, place);
    }

    # adds a changed type of a member, which is breaking
    private addTypeChange(string path, AbstractDataProviderType old_type, AbstractDataProviderType new_type) {
        found += <RestSchemaTypeDifference>{
            "kind": RSD_OPTION_MEMBER_TYPE_CHANGED,
            "desc": sprintf("the member %y changed type from %y to %y", path, old_type.getName(),
                new_type.getName()),
            "old_value": old_type.getName(),
            "new_value": new_type.getName(),
        };
    }

    # compares the values that a member of an object, or an element of the option's list, can have
    private compareValues(string path, AbstractDataProviderType old_type, AbstractDataProviderType new_type,
            int place) {
        # the caller compares the values of the option itself
        if (place == TypePlaceOnlyLists) {
            return;
        }
        *list<auto> old_values = RestSchemaTypeComparison::getValues(old_type);
        *list<auto> new_values = RestSchemaTypeComparison::getValues(new_type);
        if (old_values != new_values) {
            bool nested = !(place & TypePlaceOnlyLists);
            found += <RestSchemaTypeDifference>{
                "kind": RSD_OPTION_VALUES_CHANGED,
                "desc": nested
                    ? sprintf("the member %y allowed values changed from %y to %y", path, old_values, new_values)
                    : "allowed values of the list elements",
                "old_value": old_values,
                "new_value": new_values,
                "of_elements": !nested,
                # the new list has to accept what the old one accepted
                "compatible": RestSchemaTypeComparison::includesValues(new_values, old_values),
            };
        }
    }

    private compareMembers(hash<RestSchemaTypePair> pair) {
        *hash<string, AbstractDataField> old_fields = pair.old_type.getFields();
        *hash<string, AbstractDataField> new_fields = pair.new_type.getFields();
        # an object that declares nothing accepts every member
        if (!RestSchemaTypeComparison::isFreeObject(pair.new_type)) {
            foreach hash<auto> i in (old_fields.pairIterator()) {
                if (!new_fields{i.key}) {
                    addRemovedMember(RestSchemaTypeComparison::getMemberPath(pair.path, i.key), i.value.getType());
                }
            }
        }
        foreach hash<auto> i in (new_fields.pairIterator()) {
            string path = RestSchemaTypeComparison::getMemberPath(pair.path, i.key);
            *AbstractDataField old_field = old_fields{i.key};
            AbstractDataProviderType type = i.value.getType();
            if (type.isMandatory() && !(old_field && old_field.getType().isMandatory())) {
                found += <RestSchemaTypeDifference>{
                    "kind": RSD_OPTION_MEMBER_REQUIRED,
                    "desc": sprintf("the member %y %s", path, old_field ? "is now required" : "is new and required"),
                    "old_value": old_field ? old_field.getType().getName() : NOTHING,
                    "new_value": type.getName(),
                };
            }
            if (old_field) {
                compareTypes(path, old_field.getType(), type, 0);
            }
        }
        compareMaps(pair);
    }

    private addRemovedMember(string path, AbstractDataProviderType old_type) {
        found += <RestSchemaTypeDifference>{
            "kind": RSD_OPTION_MEMBER_REMOVED,
            "desc": sprintf("the member %y is no longer declared", path),
            "old_value": old_type.getName(),
        };
    }
}

# compares what a caller reads: finds values that a reader of the old output does not expect
class RestSchemaResponseTypeComparison inherits RestSchemaTypeComparison {
    private compareTypes(string path, *AbstractDataProviderType old_type, *AbstractDataProviderType new_type,
            int place) {
        bool old_none = AbstractDataProviderType::isNothingType(old_type);
        bool new_none = AbstractDataProviderType::isNothingType(new_type);
        if (old_none || new_none) {
            if (old_none != new_none && !((place & TypePlaceNamesCompared)
                    && (old_none ? new_type : old_type).getFields())) {
                addTypeChange(path, old_none ? NOTHING : old_type, new_none ? NOTHING : new_type, old_none);
            }
            return;
        }
        # the name of a plain type says also whether there is always a value
        if (RestSchemaTypeComparison::isSamePlainType(old_type, new_type)) {
            compareValues(path, old_type, new_type);
            return;
        }
        # a type without restrictions accepts everything and promises nothing
        bool old_any = RestSchemaTypeComparison::isAnyType(old_type);
        bool new_any = RestSchemaTypeComparison::isAnyType(new_type);
        if (old_any || new_any) {
            if (old_any != new_any) {
                addTypeChange(path, old_type, new_type, old_any);
            }
            # a type without restrictions can have a list of allowed values
            if (old_any) {
                compareValues(path, old_type, new_type);
            }
            return;
        }

        if (old_type.isMandatory() != new_type.isMandatory()) {
            found += <RestSchemaTypeDifference>{
                "desc": sprintf("%s %s", RestSchemaResponseTypeComparison::getPlace(path), new_type.isMandatory()
                    ? "now always has a value"
                    : "can now be without a value"),
                "old_value": old_type.getName(),
                "new_value": new_type.getName(),
                "compatible": new_type.isMandatory(),
            };
        }

        # every value of the new type must be one that the old type describes
        list<AbstractDataProviderType> old_alt = RestSchemaTypeComparison::getAlternatives(old_type);
        list<AbstractDataProviderType> new_alt = RestSchemaTypeComparison::getAlternatives(new_type);
        hash<string, list<AbstractDataProviderType>> old_kinds();
        hash<string, list<AbstractDataProviderType>> new_kinds();
        map old_kinds{$1.getBaseTypeName()} += ($1,), old_alt;
        map new_kinds{$1.getBaseTypeName()} += ($1,), new_alt;

        bool changed = False;
        bool compatible = True;
        foreach hash<auto> i in (new_kinds.pairIterator()) {
            *list<AbstractDataProviderType> old_types = old_kinds{i.key};
            if (!old_types) {
                changed = True;
                # an integer is a number
                if (i.key != "int" || !(old_kinds.float || old_kinds.number)) {
                    compatible = False;
                }
                continue;
            }
            if (i.key != "hash" && i.key != "list") {
                continue;
            }
            hash<string, int> pairs = RestSchemaTypeComparison::pairAlternatives(old_types, i.value);
            foreach hash<auto> p in (pairs.pairIterator()) {
                AbstractDataProviderType old_kind = old_types[p.key.toInt()];
                enqueue(RestSchemaTypeComparison::getAlternativePath(path, old_kind, old_types.size()), old_kind,
                    i.value[p.value], place & TypePlaceNamesCompared);
            }
            if (pairs.size() < old_types.size()) {
                changed = True;
            }
            # an old object without declared members describes every object
            if (pairs.size() < i.value.size()) {
                changed = True;
                if (i.key != "hash" || !(map True, old_types, !$1.getFields())) {
                    compatible = False;
                }
            }
        }
        if (map True, keys old_kinds, !new_kinds{$1}) {
            changed = True;
        }
        if (changed) {
            addTypeChange(path, old_type, new_type, compatible);
        }
        # a breaking change of the type says enough
        if (compatible) {
            compareValues(path, old_type, new_type);
        }
    }

    # compares the values that the output can have
    private compareValues(string path, AbstractDataProviderType old_type, AbstractDataProviderType new_type) {
        *list<auto> old_values = RestSchemaTypeComparison::getValues(old_type);
        *list<auto> new_values = RestSchemaTypeComparison::getValues(new_type);
        if (old_values != new_values) {
            found += <RestSchemaTypeDifference>{
                "desc": sprintf("%s allowed values changed from %y to %y",
                    RestSchemaResponseTypeComparison::getPlace(path), old_values, new_values),
                "old_value": old_values,
                "new_value": new_values,
                # a reader of the old list expects no other values
                "compatible": RestSchemaTypeComparison::includesValues(old_values, new_values),
            };
        }
    }

    private compareMembers(hash<RestSchemaTypePair> pair) {
        *hash<string, AbstractDataField> new_fields = pair.new_type.getFields();
        foreach hash<auto> i in (pair.old_type.getFields().pairIterator()) {
            string path = RestSchemaTypeComparison::getMemberPath(pair.path, i.key);
            if (!new_fields{i.key}) {
                if (pair.place & TypePlaceNamesCompared) {
                    left_to_caller = True;
                } else {
                    addRemovedMember(path, i.value.getType());
                }
                continue;
            }
            compareTypes(path, i.value.getType(), new_fields{i.key}.getType(), 0);
        }
        compareMaps(pair);
    }

    private addRemovedMember(string path, AbstractDataProviderType old_type) {
        found += <RestSchemaTypeDifference>{
            "desc": sprintf("%s is no longer declared", RestSchemaResponseTypeComparison::getPlace(path)),
            "old_value": old_type.getName(),
        };
    }

    # adds a changed type
    private addTypeChange(string path, *AbstractDataProviderType old_type, *AbstractDataProviderType new_type,
            bool compatible) {
        *string old_name = old_type ? old_type.getName() : NOTHING;
        *string new_name = new_type ? new_type.getName() : NOTHING;
        found += <RestSchemaTypeDifference>{
            "desc": sprintf("%s changed type from %y to %y", RestSchemaResponseTypeComparison::getPlace(path),
                old_name, new_name),
            "old_value": old_name,
            "new_value": new_name,
            "compatible": compatible,
        };
    }

    # returns the text for a place in the output
    private static string getPlace(string path) {
        return path.val() ? sprintf("the output field %y", path) : "the output";
    }
}
}
