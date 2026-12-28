# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file GraphQLValidator.qc GraphQL pre-execution document validation

/*  GraphQLHandler Copyright (C) 2026 Qore Technologies, s.r.o.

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
#! Validates a parsed GraphQL document against a schema before execution
/** Implements the executable-document validation rules: operation-name uniqueness and the
    lone-anonymous-operation rule; fragment-name uniqueness, fragment-spread target existence,
    fragment cycles, unused fragments, and valid type conditions; variable uniqueness, all
    variables defined-and-used and used-are-defined; field existence on the type in scope,
    leaf/composite selection correctness, valid and present arguments, valid directive locations,
    and field-selection merging (selections sharing a response key must be mergeable). It also
    enforces a configurable query-complexity (total selected fields and argument values) budget.

    Validation collects all errors and returns them together (rather than aborting at the first),
    so a single request reports every problem at once, except when fragment cycles, the maximum
    nesting depth, or the maximum query complexity are exceeded, in which case validation returns
    those errors immediately before expanding operations.
*/
public class GraphQLValidator {
    public {
        #! the default maximum query complexity (total selected fields and argument values after fragment expansion)
        const DefaultMaxComplexity = 10000;
        #! the maximum selection-set nesting depth the validator will recurse
        const MaxDepth = 64;
        #! the default maximum work units for the field-selection merging check
        const DefaultMaxMergeWork = 50000;
        #! saturation cap for tracked query complexity (avoids 64-bit integer overflow)
        const MaxTrackedComplexity = 1000000000000;
        #! directive names allowed on fields/fragments by this engine
        const ExecutableDirectives = {"skip": True, "include": True};
    }

    private {
        #! the schema
        GraphQLSchema schema;
        #! the working type map (schema + introspection types)
        hash<string, hash<GraphQLTypeDef>> all_types;
        #! the maximum query complexity
        int max_complexity;
        #! optional explicit override for the merge-check work limit (defaults to max(DefaultMaxMergeWork, max_complexity * 4))
        *int max_merge_work;
        #! the fragment definitions in the document, keyed by name
        hash<string, hash<GraphQLFragmentDefinition>> fragments;
        #! the accumulated validation errors
        list<auto> errors;
        #! the names of fragments referenced (used) anywhere
        hash<string, bool> used_fragments;
        #! variable names and expected type shapes (empty for uses in opaque values)
        hash<string, string> used_vars;
        #! the running field count for the complexity budget
        int complexity;
        #! memoized minimum field+directive+literal complexity per fragment definition (variable refs counted as 1)
        hash<string, int> fragment_min_complexity;
        #! memoized maximum field+directive+argument complexity per fragment definition (variable refs expanded)
        hash<string, int> fragment_max_complexity;
        #! memoized maximum selection-set nesting depth per fragment definition
        hash<string, int> fragment_depth;
        #! memoized flag: whether a fragment (directly or transitively) references a composite variable (value size > 1)
        hash<string, bool> fragment_has_comp_var;
        #! direct composite-variable references inside each fragment (sparse; only populated when size > 1)
        hash<string, list<string>> fragment_comp_vars;
        #! direct child fragment spreads inside each fragment that transitively reference a composite variable
        hash<string, list<string>> fragment_comp_spreads;
        #! memoized used variables per validated fragment definition
        hash<string, hash<string, string>> fragment_used_vars;
        #! saturation cap for complexity counts in this validation run
        int complexity_cap = MaxTrackedComplexity;
        #! saturation cap for argument/variable value counting (stops walking once the complexity limit is exceeded)
        int value_cap = DefaultMaxComplexity + 1;
        #! runtime variable values provided for the current validation run (optional)
        *hash<auto> current_variable_values;
        #! lazily computed runtime value-node cost per variable name (capped at value_cap)
        hash<string, int> runtime_var_costs;
        #! largest AST default-value cost per variable name across all operations (capped at value_cap)
        hash<string, int> max_default_var_costs;
        #! work counter for the field-selection merging check
        int merge_work = 0;
        #! work limit for the field-selection merging check
        int merge_work_limit = DefaultMaxMergeWork;
        #! set once the merge work limit has been reported
        bool merge_limit_exceeded = False;
        #! the current selection-set recursion depth (guards the validator's own stack)
        int depth = 0;
        #! set once the depth limit has been reported, to avoid repeated errors
        bool depth_exceeded = False;
    }

    #! creates the validator
    /** @param n_schema the schema to validate against
        @param n_all_types the working type map (schema types plus introspection types)
        @param n_max_complexity the maximum query complexity (total selected fields and argument
        values; default @ref DefaultMaxComplexity)
        @param n_max_merge_work optional explicit work limit for the field-selection merging check
        (default \c max(@ref DefaultMaxMergeWork, \a n_max_complexity * 4))
    */
    constructor(GraphQLSchema n_schema, hash<string, hash<GraphQLTypeDef>> n_all_types,
            *int n_max_complexity, *int n_max_merge_work) {
        schema = n_schema;
        all_types = n_all_types;
        max_complexity = n_max_complexity ?? DefaultMaxComplexity;
        max_merge_work = n_max_merge_work;
    }

    #! validates a document and returns the list of error hashes (empty if the document is valid)
    /** @param doc the parsed document
        @param variable_values optional runtime variable values so each variable reference in an
        argument or directive is charged its runtime value size in the complexity check; when a
        document declares multiple operations with default values for the same variable name and no
        runtime value is provided, the largest default across all operations is charged for repeated
        uses of that variable

        @return a list of error hashes (each with a \c message); empty if the document is valid
    */
    list<auto> validate(hash<GraphQLDocument> doc, *hash<auto> variable_values) {
        errors = ();
        fragments = {};
        used_fragments = {};
        complexity = 0;
        fragment_min_complexity = {};
        fragment_max_complexity = {};
        fragment_depth = {};
        fragment_has_comp_var = {};
        fragment_comp_vars = {};
        fragment_comp_spreads = {};
        fragment_used_vars = {};
        complexity_cap = max_complexity >= MaxTrackedComplexity
            ? (max_complexity == MAXINT ? MAXINT : max_complexity + 1)
            : MaxTrackedComplexity;
        value_cap = max_complexity <= 0
            ? 1
            : (max_complexity == MAXINT ? MAXINT : max_complexity + 1);
        current_variable_values = variable_values;
        runtime_var_costs = {};
        max_default_var_costs = {};
        merge_work = 0;
        merge_work_limit = exists max_merge_work
            ? max_merge_work
            : (max_complexity > MaxTrackedComplexity / 4
                ? MaxTrackedComplexity
                : (max_complexity > DefaultMaxMergeWork / 4 ? max_complexity * 4 : DefaultMaxMergeWork));
        merge_limit_exceeded = False;
        # reset the recursion-tracking state so a prior validation that hit MaxDepth does not
        # suppress the depth check on this (independent) document
        depth = 0;
        depth_exceeded = False;

        # collect operations and fragments, checking name uniqueness
        list<hash<GraphQLOperationDefinition>> operations();
        hash<string, bool> opNames();
        bool hasAnonymous = False;
        foreach hash<GraphQLNode> def in (doc.definitions) {
            switch (def.kind) {
                case NK_OPERATION: {
                    hash<GraphQLOperationDefinition> op = cast<hash<GraphQLOperationDefinition>>(def);
                    push operations, op;
                    if (exists op.name) {
                        if (opNames{op.name}) {
                            addError(sprintf("there can be only one operation named %y", op.name));
                        }
                        opNames{op.name} = True;
                    } else {
                        hasAnonymous = True;
                    }
                    break;
                }
                case NK_FRAGMENT_DEFINITION: {
                    hash<GraphQLFragmentDefinition> fd = cast<hash<GraphQLFragmentDefinition>>(def);
                    if (fragments{fd.name}) {
                        addError(sprintf("there can be only one fragment named %y", fd.name));
                    }
                    fragments{fd.name} = fd;
                    break;
                }
            }
        }
        # the lone-anonymous-operation rule
        if (hasAnonymous && operations.size() > 1) {
            addError("an anonymous operation must be the only operation in the document");
        }

        # validate fragment type conditions
        foreach hash<GraphQLFragmentDefinition> fd in (fragments.iterator()) {
            if (!all_types{fd.typeCondition}) {
                addError(sprintf("fragment %y has an undefined type condition %y", fd.name,
                    fd.typeCondition));
            }
        }

        # 1. detect fragment cycles in one linear iterative 3-color DFS; return immediately on cycle
        list<string> topo_order = ();
        if (detectFragmentCycles(\topo_order)) {
            return errors;
        }

        # 2. collect the largest default-value cost per variable name across all operations in one
        #    linear pass (only for variables without runtime values); the first use of a variable or
        #    list/object default in an operation costs nothing for its values (only 1 for the
        #    variable reference itself), and each further use costs its number of value nodes
        list<int> op_vd_dir_min = ();
        list<int> op_vd_dir_max = ();
        list<list<string>> op_vd_comp_vars = ();
        foreach hash<GraphQLOperationDefinition> op in (operations) {
            int vd_min = 0;
            int vd_max = 0;
            list<string> vd_cv = ();
            foreach hash<GraphQLNode> vdn in (op.variableDefinitions) {
                hash<GraphQLVariableDefinition> vd = cast<hash<GraphQLVariableDefinition>>(vdn);
                if (exists vd.defaultValue && !exists current_variable_values{vd.name}) {
                    int dc = countAstDefaultCost(vd.defaultValue, value_cap);
                    if (dc > 1 && (!exists max_default_var_costs{vd.name} || dc > max_default_var_costs{vd.name})) {
                        max_default_var_costs{vd.name} = dc;
                    }
                }
                if (vd.directives && vd_min <= max_complexity) {
                    hash<auto> dm = countDirectivesCost(vd.directives, value_cap - vd_min, \vd_cv);
                    vd_min = addSaturated(vd_min, dm.min);
                    vd_max = addSaturated(vd_max, dm.max);
                }
            }
            push op_vd_dir_min, vd_min;
            push op_vd_dir_max, vd_max;
            push op_vd_comp_vars, vd_cv;
        }

        # compute fragment complexity bounds (min/max) and depth once across all fragments in
        # topological order, iteratively, with no depth cut-off
        computeFragmentMetrics(topo_order);

        # check total complexity and nesting depth across all operations before expanding any operation
        int total_min_comp = 0;
        int total_max_comp = 0;
        list<list<string>> op_comp_vars = ();
        list<list<string>> op_comp_spreads = ();
        list<bool> op_has_comp_var = ();
        for (int oi = 0; oi < operations.size(); ++oi) {
            hash<GraphQLOperationDefinition> op = operations[oi];
            int init_min = op_vd_dir_min[oi];
            int init_max = op_vd_dir_max[oi];
            list<string> ocv = op_vd_comp_vars[oi];
            if (init_min <= max_complexity && op.directives) {
                hash<auto> dm = countDirectivesCost(op.directives, value_cap - init_min, \ocv);
                init_min = addSaturated(init_min, dm.min);
                init_max = addSaturated(init_max, dm.max);
            }
            list<string> ocs = ();
            hash<auto> om = computeSelectionSetMetrics(
                cast<hash<GraphQLSelectionSet>>(op.selectionSet), init_min, init_max, \ocv, \ocs);
            if (om.depth > MaxDepth && !depth_exceeded) {
                depth_exceeded = True;
                addError(sprintf("query exceeds the maximum nesting depth of %d", MaxDepth));
            }
            total_min_comp = addSaturated(total_min_comp, om.min_complexity);
            total_max_comp = addSaturated(total_max_comp, om.max_complexity);
            bool hcv = !ocv.empty() || !ocs.empty();
            push op_has_comp_var, hcv;
            push op_comp_vars, hcv ? ocv : ();
            push op_comp_spreads, hcv ? ocs : ();
        }

        if (total_min_comp > max_complexity) {
            complexity = total_min_comp;
        } else if (total_max_comp <= max_complexity || depth_exceeded) {
            complexity = total_max_comp;
        } else {
            # exact first-use-free evaluation: only runs when depth <= MaxDepth and
            # total_min_comp <= max_complexity < total_max_comp, so every visited leaf is a
            # composite variable reference counted in total_min_comp (<= max_complexity)
            complexity = total_min_comp;
            for (int oi = 0; oi < operations.size(); ++oi) {
                if (!op_has_comp_var[oi]) {
                    continue;
                }
                hash<string, bool> seen_var = {};
                if (chargeRepeatedCompositeVars(op_comp_vars[oi], op_comp_spreads[oi], \seen_var)) {
                    break;
                }
            }
        }
        if (complexity > max_complexity) {
            addError(sprintf("query complexity %d exceeds the maximum of %d", complexity, max_complexity));
        }
        if (depth_exceeded || complexity > max_complexity) {
            return errors;
        }

        # validate each operation
        foreach hash<GraphQLOperationDefinition> op in (operations) {
            validateOperation(op);
        }

        # unused fragments
        foreach string fname in (keys fragments) {
            if (!used_fragments{fname}) {
                addError(sprintf("fragment %y is never used", fname));
            }
        }

        return errors;
    }

    #! adds two non-negative complexity counts, saturating at complexity_cap without 64-bit overflow
    private int addSaturated(int a, int b) {
        if (a >= complexity_cap || b >= complexity_cap) {
            return complexity_cap;
        }
        if (b > complexity_cap - a) {
            return complexity_cap;
        }
        return a + b;
    }

    #! iteratively charges (var_size - 1) for each second and subsequent use of a composite variable
    #! in an operation (the first use is already counted as 1 in total_min_comp), returning True if
    #! max_complexity is exceeded
    private bool chargeRepeatedCompositeVars(list<string> init_vars, list<string> init_spreads,
            reference<hash<string, bool>> seen_var) {
        foreach string vname in (init_vars) {
            if (!seen_var{vname}) {
                seen_var{vname} = True;
            } else {
                int extra = getVariableValueSize(vname) - 1;
                if (extra > 0) {
                    complexity = addSaturated(complexity, extra);
                    if (complexity > max_complexity) {
                        return True;
                    }
                }
            }
        }
        if (!init_spreads) {
            return False;
        }
        list<string> stack = ();
        for (int i = init_spreads.size() - 1; i >= 0; --i) {
            push stack, init_spreads[i];
        }
        while (stack) {
            string fname = pop stack;
            *list<string> fvars = fragment_comp_vars{fname};
            if (fvars) {
                foreach string vname in (fvars) {
                    if (!seen_var{vname}) {
                        seen_var{vname} = True;
                    } else {
                        int extra = getVariableValueSize(vname) - 1;
                        if (extra > 0) {
                            complexity = addSaturated(complexity, extra);
                            if (complexity > max_complexity) {
                                return True;
                            }
                        }
                    }
                }
            }
            *list<string> fspreads = fragment_comp_spreads{fname};
            if (fspreads) {
                for (int i = fspreads.size() - 1; i >= 0; --i) {
                    push stack, fspreads[i];
                }
            }
        }
        return False;
    }

    #! computes complexity bounds (min/max), depth, and sparse composite-variable refs for all
    #! fragments in topological order in a single linear pass
    private computeFragmentMetrics(list<string> topo_order) {
        foreach string fname in (topo_order) {
            hash<GraphQLFragmentDefinition> fd = fragments{fname};
            int init_min = 0;
            int init_max = 0;
            list<string> fcv = ();
            if (fd.directives && max_complexity >= 0) {
                hash<auto> dm = countDirectivesCost(fd.directives, value_cap, \fcv);
                init_min = dm.min;
                init_max = dm.max;
            }
            list<string> fcs = ();
            hash<auto> fm = computeSelectionSetMetrics(
                cast<hash<GraphQLSelectionSet>>(fd.selectionSet), init_min, init_max, \fcv, \fcs);
            fragment_min_complexity{fname} = fm.min_complexity;
            fragment_max_complexity{fname} = fm.max_complexity;
            fragment_depth{fname} = fm.depth;
            bool hcv = !fcv.empty() || !fcs.empty();
            fragment_has_comp_var{fname} = hcv;
            if (fcv) {
                fragment_comp_vars{fname} = fcv;
            }
            if (fcs) {
                fragment_comp_spreads{fname} = fcs;
            }
        }
    }

    #! returns the value-node size of variable \a vname (capped at value_cap); runtime values take
    #! precedence over operation default values
    private int getVariableValueSize(string vname) {
        if (exists runtime_var_costs{vname}) {
            return runtime_var_costs{vname};
        }
        if (exists current_variable_values{vname}) {
            int c = countRuntimeValueCost(current_variable_values{vname}, value_cap);
            runtime_var_costs{vname} = c;
            return c;
        }
        if (exists max_default_var_costs{vname}) {
            return max_default_var_costs{vname};
        }
        return 1;
    }

    #! iteratively counts the value-node cost of a runtime variable value, stopping at \a limit
    private int countRuntimeValueCost(auto val, int limit) {
        if (limit <= 0) {
            return 0;
        }
        int cost = 0;
        list<auto> stack();
        push stack, val;
        while (stack) {
            auto cur = pop stack;
            if (cost >= limit) {
                return limit;
            }
            ++cost;
            if (cost >= limit) {
                return limit;
            }
            switch (cur.typeCode()) {
                case NT_LIST: {
                    int n = cur.size();
                    if (n >= limit - cost) {
                        return limit;
                    }
                    foreach auto item in (cur) {
                        push stack, item;
                    }
                    break;
                }
                case NT_HASH: {
                    int n = cur.size();
                    if (n >= limit - cost) {
                        return limit;
                    }
                    foreach auto item in (cur.iterator()) {
                        push stack, item;
                    }
                    break;
                }
            }
        }
        return cost;
    }

    #! iteratively counts the AST node cost of a variable default value, stopping at \a limit
    private int countAstDefaultCost(hash<GraphQLNode> root, int limit) {
        if (limit <= 0) {
            return 0;
        }
        int cost = 0;
        list<hash<GraphQLNode>> stack();
        push stack, root;
        while (stack) {
            hash<GraphQLNode> cur = pop stack;
            ++cost;
            if (cost >= limit) {
                return limit;
            }
            switch (cur.kind) {
                case NK_LIST: {
                    list<hash<GraphQLNode>> vals = cast<hash<GraphQLListValue>>(cur).values;
                    if (vals.size() >= limit - cost) {
                        return limit;
                    }
                    foreach hash<GraphQLNode> v in (vals) {
                        push stack, v;
                    }
                    break;
                }
                case NK_OBJECT: {
                    list<hash<GraphQLNode>> flds = cast<hash<GraphQLObjectValue>>(cur).fields;
                    if (flds.size() >= limit - cost) {
                        return limit;
                    }
                    foreach hash<GraphQLNode> fn in (flds) {
                        push stack, cast<hash<GraphQLObjectField>>(fn).value;
                    }
                    break;
                }
            }
        }
        return cost;
    }

    #! iteratively counts min and max value-node cost of an argument AST value node, stopping early
    #! only when min_cost reaches \a rem_min, and recording composite variable references in \a comp_vars
    private hash<auto> countAstValueCost(hash<GraphQLNode> root, int rem_min,
            reference<list<string>> comp_vars) {
        if (rem_min <= 0) {
            return {"min": 0, "max": 0};
        }
        int min_cost = 0;
        int max_cost = 0;
        list<hash<GraphQLNode>> stack();
        push stack, root;
        while (stack) {
            hash<GraphQLNode> cur = pop stack;
            switch (cur.kind) {
                case NK_VARIABLE: {
                    string vname = cast<hash<GraphQLVariable>>(cur).name;
                    ++min_cost;
                    int vc = getVariableValueSize(vname);
                    max_cost = addSaturated(max_cost, vc);
                    if (vc > 1) {
                        push comp_vars, vname;
                    }
                    if (min_cost >= rem_min) {
                        return {"min": rem_min, "max": max_cost};
                    }
                    break;
                }
                case NK_LIST: {
                    ++min_cost;
                    max_cost = addSaturated(max_cost, 1);
                    if (min_cost >= rem_min) {
                        return {"min": rem_min, "max": max_cost};
                    }
                    list<hash<GraphQLNode>> vals = cast<hash<GraphQLListValue>>(cur).values;
                    if (vals.size() >= rem_min - min_cost) {
                        return {"min": rem_min, "max": addSaturated(max_cost, vals.size())};
                    }
                    foreach hash<GraphQLNode> v in (vals) {
                        push stack, v;
                    }
                    break;
                }
                case NK_OBJECT: {
                    ++min_cost;
                    max_cost = addSaturated(max_cost, 1);
                    if (min_cost >= rem_min) {
                        return {"min": rem_min, "max": max_cost};
                    }
                    list<hash<GraphQLNode>> flds = cast<hash<GraphQLObjectValue>>(cur).fields;
                    if (flds.size() >= rem_min - min_cost) {
                        return {"min": rem_min, "max": addSaturated(max_cost, flds.size())};
                    }
                    foreach hash<GraphQLNode> fn in (flds) {
                        push stack, cast<hash<GraphQLObjectField>>(fn).value;
                    }
                    break;
                }
                default: {
                    ++min_cost;
                    max_cost = addSaturated(max_cost, 1);
                    if (min_cost >= rem_min) {
                        return {"min": rem_min, "max": max_cost};
                    }
                    break;
                }
            }
        }
        return {"min": min_cost, "max": max_cost};
    }

    #! counts the total min/max value-node cost of a list of arguments, stopping early when min reaches \a rem_min
    private hash<auto> countArgumentsCost(list<hash<GraphQLNode>> arguments, int rem_min,
            reference<list<string>> comp_vars) {
        if (rem_min <= 0) {
            return {"min": 0, "max": 0};
        }
        int total_min = 0;
        int total_max = 0;
        foreach hash<GraphQLNode> an in (arguments) {
            int rem = rem_min - total_min;
            if (rem <= 0) {
                return {"min": rem_min, "max": total_max};
            }
            hash<auto> c = countAstValueCost(cast<hash<GraphQLArgument>>(an).value, rem, \comp_vars);
            total_min += c.min;
            total_max = addSaturated(total_max, c.max);
            if (total_min >= rem_min) {
                return {"min": rem_min, "max": total_max};
            }
        }
        return {"min": total_min, "max": total_max};
    }

    #! counts the total min/max cost of directives (each directive costs 1 plus its argument values),
    #! stopping early when min reaches \a rem_min
    private hash<auto> countDirectivesCost(list<hash<GraphQLNode>> directives, int rem_min,
            reference<list<string>> comp_vars) {
        if (rem_min <= 0) {
            return {"min": 0, "max": 0};
        }
        int total_min = 0;
        int total_max = 0;
        foreach hash<GraphQLNode> dn in (directives) {
            hash<GraphQLDirective> d = cast<hash<GraphQLDirective>>(dn);
            # every directive costs 1 even without arguments
            ++total_min;
            total_max = addSaturated(total_max, 1);
            if (total_min >= rem_min) {
                return {"min": rem_min, "max": total_max};
            }
            if (!d.arguments) {
                continue;
            }
            int rem = rem_min - total_min;
            hash<auto> c = countArgumentsCost(d.arguments, rem, \comp_vars);
            total_min += c.min;
            total_max = addSaturated(total_max, c.max);
            if (total_min >= rem_min) {
                return {"min": rem_min, "max": total_max};
            }
        }
        return {"min": total_min, "max": total_max};
    }

    #! iteratively computes min/max field+directive+argument complexity, maximum selection-set nesting
    #! depth, and direct composite-variable/spread references
    private hash<auto> computeSelectionSetMetrics(hash<GraphQLSelectionSet> root,
            int init_min, int init_max, reference<list<string>> comp_vars,
            reference<list<string>> comp_spreads) {
        int total_min = init_min;
        int total_max = init_max;
        int max_d = 1;
        list<hash<auto>> stack = ({"ss": root, "d": 1},);
        while (stack) {
            hash<auto> frame = pop stack;
            hash<GraphQLSelectionSet> ss = frame.ss;
            int d = frame.d;
            if (d > max_d) {
                max_d = d;
            }
            foreach hash<GraphQLNode> sel in (ss.selections) {
                switch (sel.kind) {
                    case NK_FIELD: {
                        hash<GraphQLField> f = cast<hash<GraphQLField>>(sel);
                        total_min = addSaturated(total_min, 1);
                        total_max = addSaturated(total_max, 1);
                        if (total_min <= max_complexity && f.arguments) {
                            hash<auto> ac = countArgumentsCost(f.arguments, value_cap - total_min, \comp_vars);
                            total_min = addSaturated(total_min, ac.min);
                            total_max = addSaturated(total_max, ac.max);
                        }
                        if (total_min <= max_complexity && f.directives) {
                            hash<auto> dc = countDirectivesCost(f.directives, value_cap - total_min, \comp_vars);
                            total_min = addSaturated(total_min, dc.min);
                            total_max = addSaturated(total_max, dc.max);
                        }
                        if (exists f.selectionSet) {
                            push stack, {
                                "ss": cast<hash<GraphQLSelectionSet>>(f.selectionSet),
                                "d": d + 1,
                            };
                        }
                        break;
                    }
                    case NK_INLINE_FRAGMENT: {
                        hash<GraphQLInlineFragment> inf = cast<hash<GraphQLInlineFragment>>(sel);
                        total_min = addSaturated(total_min, 1);
                        total_max = addSaturated(total_max, 1);
                        if (total_min <= max_complexity && inf.directives) {
                            hash<auto> dc = countDirectivesCost(inf.directives, value_cap - total_min, \comp_vars);
                            total_min = addSaturated(total_min, dc.min);
                            total_max = addSaturated(total_max, dc.max);
                        }
                        push stack, {
                            "ss": cast<hash<GraphQLSelectionSet>>(inf.selectionSet),
                            "d": d + 1,
                        };
                        break;
                    }
                    case NK_FRAGMENT_SPREAD: {
                        hash<GraphQLFragmentSpread> fs = cast<hash<GraphQLFragmentSpread>>(sel);
                        total_min = addSaturated(total_min, 1);
                        total_max = addSaturated(total_max, 1);
                        if (total_min <= max_complexity && fs.directives) {
                            hash<auto> dc = countDirectivesCost(fs.directives, value_cap - total_min, \comp_vars);
                            total_min = addSaturated(total_min, dc.min);
                            total_max = addSaturated(total_max, dc.max);
                        }
                        if (exists fragment_min_complexity{fs.name}) {
                            total_min = addSaturated(total_min, fragment_min_complexity{fs.name});
                            total_max = addSaturated(total_max, fragment_max_complexity{fs.name});
                            if (fragment_has_comp_var{fs.name} && total_min <= max_complexity) {
                                push comp_spreads, fs.name;
                            }
                            if (exists fragment_depth{fs.name}) {
                                int fd = d + fragment_depth{fs.name};
                                if (fd > max_d) {
                                    max_d = fd;
                                }
                            }
                        }
                        break;
                    }
                }
            }
        }
        return {
            "min_complexity": total_min,
            "max_complexity": total_max,
            "depth": max_d,
        };
    }

    #! detects fragment cycles using a single linear iterative 3-color DFS and outputs topological order
    /** @param topo_order receives fragment names in dependency order (callees before callers) when acyclic
        @return @ref True if any fragment cycle was found
    */
    private bool detectFragmentCycles(reference<list<string>> topo_order) {
        hash<string, list<string>> frag_spreads = {};
        foreach hash<GraphQLFragmentDefinition> fd in (fragments.iterator()) {
            frag_spreads{fd.name} = collectUniqueSpreadNames(cast<hash<GraphQLSelectionSet>>(fd.selectionSet));
        }

        # 0/absent = unvisited (white), 1 = on stack (gray), 2 = finished (black)
        hash<string, int> color = {};
        bool has_cycle = False;
        foreach string start in (keys fragments) {
            if (color{start}) {
                continue;
            }
            color{start} = 1;
            list<string> path = (start,);
            hash<string, int> path_index = {start: 0};
            list<hash<auto>> stack = ({"name": start, "idx": 0},);
            while (stack) {
                int top_idx = stack.size() - 1;
                string cur = stack[top_idx].name;
                int idx = stack[top_idx].idx;
                list<string> nbrs = frag_spreads{cur};
                if (idx < nbrs.size()) {
                    string nxt = nbrs[idx];
                    stack[top_idx].idx = idx + 1;
                    if (!fragments{nxt}) {
                        continue;
                    }
                    int c = color{nxt} ?? 0;
                    if (c == 1) {
                        int ci = path_index{nxt};
                        list<string> cyc = path[ci..];
                        string path_desc = cyc.size() > 10
                            ? sprintf("%s -> ... (%d more) -> %s", cyc[0..9].join(" -> "), cyc.size() - 10, nxt)
                            : sprintf("%s -> %s", cyc.join(" -> "), nxt);
                        addError(sprintf("fragment %y forms a cycle: %s", nxt, path_desc));
                        return True;
                    } else if (c == 0) {
                        color{nxt} = 1;
                        path_index{nxt} = path.size();
                        push path, nxt;
                        push stack, {"name": nxt, "idx": 0};
                    }
                } else {
                    pop stack;
                    pop path;
                    remove path_index{cur};
                    color{cur} = 2;
                    push topo_order, cur;
                }
            }
        }
        return has_cycle;
    }

    #! iteratively collects unique fragment spread names referenced within a selection set
    private list<string> collectUniqueSpreadNames(hash<GraphQLSelectionSet> root) {
        list<string> out = ();
        hash<string, bool> seen = {};
        list<hash<GraphQLSelectionSet>> stack = (root,);
        while (stack) {
            hash<GraphQLSelectionSet> ss = pop stack;
            foreach hash<GraphQLNode> sel in (ss.selections) {
                switch (sel.kind) {
                    case NK_FRAGMENT_SPREAD: {
                        string name = cast<hash<GraphQLFragmentSpread>>(sel).name;
                        if (!seen{name}) {
                            seen{name} = True;
                            push out, name;
                        }
                        break;
                    }
                    case NK_FIELD: {
                        hash<GraphQLField> f = cast<hash<GraphQLField>>(sel);
                        if (exists f.selectionSet) {
                            push stack, cast<hash<GraphQLSelectionSet>>(f.selectionSet);
                        }
                        break;
                    }
                    case NK_INLINE_FRAGMENT:
                        push stack, cast<hash<GraphQLSelectionSet>>(
                            cast<hash<GraphQLInlineFragment>>(sel).selectionSet);
                        break;
                }
            }
        }
        return out;
    }

    #! validates a single operation
    private validateOperation(hash<GraphQLOperationDefinition> op) {
        *hash<GraphQLTypeDef> rootType = schema.getRootType(op.operation);
        if (!rootType) {
            addError(sprintf("the schema does not support %s operations", op.operation));
            return;
        }

        # variable definitions: uniqueness + input-type + directive check
        hash<string, string> declared();
        used_vars = {};
        if (op.directives) {
            validateDirectives(op.directives);
        }
        foreach hash<GraphQLNode> vdn in (op.variableDefinitions) {
            hash<GraphQLVariableDefinition> vd = cast<hash<GraphQLVariableDefinition>>(vdn);
            if (vd.directives) {
                validateDirectives(vd.directives);
            }
            if (declared{vd.name}) {
                addError(sprintf("there can be only one variable named %y", vd.name));
            }
            declared{vd.name} = replace(GraphQLSchema::typeRefToString(vd.type), "!", "");
            if (exists vd.defaultValue) {
                validateInput(vd.defaultValue, vd.type, sprintf("default of variable %y", vd.name));
            }
            string tname = GraphQLSchema::getNamedTypeName(vd.type);
            *hash<GraphQLTypeDef> td = all_types{tname};
            if (!td) {
                addError(sprintf("variable %y has an undefined type %y", vd.name, tname));
            } else if (td.kind != TYPE_SCALAR && td.kind != TYPE_ENUM && td.kind != TYPE_INPUT_OBJECT) {
                addError(sprintf("variable %y must be an input type, not %s %y", vd.name, td.kind,
                    tname));
            }
        }

        # walk the selection set, collecting used variables into the used_vars member
        hash<GraphQLSelectionSet> ss = cast<hash<GraphQLSelectionSet>>(op.selectionSet);
        hash<string, bool> visited = {};
        validateSelectionSet(rootType, ss, \visited);

        # field-selection-merging rule (spec 5.3.2): selections sharing a response key must be
        # mergeable (compatible response shapes; same field+arguments when on the same object type)
        hash<string, bool> collected_frags = {};
        list<auto> merge_entries = ();
        collectMergeFields(rootType.name, ss, \collected_frags, \merge_entries);
        fieldsInSetCanMerge(merge_entries, 0);

        # all used variables must be declared, and all declared variables must be used
        foreach string uv in (keys used_vars) {
            if (!declared{uv}) {
                addError(sprintf("variable %y is used but not declared", uv));
            } else if (used_vars{uv} && used_vars{uv} != declared{uv}) {
                addError(sprintf("variable %y of type %s cannot be used as %s", uv, declared{uv}, used_vars{uv}));
            }
        }
        foreach string dv in (keys declared) {
            if (!exists used_vars{dv}) {
                addError(sprintf("variable %y is declared but never used", dv));
            }
        }
    }

    #! validates a selection set against the type in scope, collecting variable usages
    /** @param typeDef the composite type in scope
        @param selectionSet the selection set
        @param visited fragment names on the current spread path (cycle guard)
    */
    private validateSelectionSet(hash<GraphQLTypeDef> typeDef, hash<GraphQLSelectionSet> selectionSet,
            reference<hash<string, bool>> visited) {
        # guard the validator's own recursion against deeply nested queries
        if (++depth > MaxDepth) {
            --depth;
            if (!depth_exceeded) {
                depth_exceeded = True;
                addError(sprintf("query exceeds the maximum nesting depth of %d", MaxDepth));
            }
            return;
        }
        on_exit --depth;
        foreach hash<GraphQLNode> sel in (selectionSet.selections) {
            switch (sel.kind) {
                case NK_FIELD:
                    validateField(typeDef, cast<hash<GraphQLField>>(sel), \visited);
                    break;
                case NK_INLINE_FRAGMENT: {
                    hash<GraphQLInlineFragment> inf = cast<hash<GraphQLInlineFragment>>(sel);
                    validateDirectives(inf.directives);
                    hash<GraphQLTypeDef> scope = typeDef;
                    if (exists inf.typeCondition) {
                        *hash<GraphQLTypeDef> ct = all_types{inf.typeCondition};
                        if (!ct) {
                            addError(sprintf("inline fragment has an undefined type condition %y",
                                inf.typeCondition));
                            break;
                        }
                        scope = ct;
                    }
                    validateSelectionSet(scope, cast<hash<GraphQLSelectionSet>>(inf.selectionSet),
                        \visited);
                    break;
                }
                case NK_FRAGMENT_SPREAD: {
                    hash<GraphQLFragmentSpread> fs = cast<hash<GraphQLFragmentSpread>>(sel);
                    validateDirectives(fs.directives);
                    used_fragments{fs.name} = True;
                    *hash<GraphQLFragmentDefinition> frag = fragments{fs.name};
                    if (!frag) {
                        addError(sprintf("unknown fragment %y", fs.name));
                        break;
                    }
                    if (visited{fs.name}) {
                        # cycle already reported by checkFragmentCycle; stop recursing
                        break;
                    }
                    *hash<GraphQLTypeDef> ct = all_types{frag.typeCondition};
                    if (ct) {
                        if (!exists fragment_used_vars{fs.name}) {
                            hash<string, string> saved_vars = used_vars;
                            used_vars = {};
                            if (frag.directives) {
                                validateDirectives(frag.directives);
                            }
                            visited{fs.name} = True;
                            {
                                on_exit remove visited{fs.name};
                                validateSelectionSet(ct, cast<hash<GraphQLSelectionSet>>(frag.selectionSet),
                                    \visited);
                            }
                            fragment_used_vars{fs.name} = used_vars;
                            used_vars = saved_vars;
                        }
                        foreach string var in (keys fragment_used_vars{fs.name}) {
                            expectVariable(var, fragment_used_vars{fs.name}{var});
                        }
                    }
                    break;
                }
            }
        }
    }

    #! Checks literal kinds before valueFromAst loses the distinction between enum and string.
    private validateInput(hash<GraphQLNode> node, hash<GraphQLNode> type, string ctx, int level = 0) {
        if (level > MaxDepth) {
            addError(sprintf("%s exceeds the maximum input nesting depth of %d", ctx, MaxDepth));
            return;
        }
        if (type.kind == NK_NON_NULL_TYPE) {
            if (node.kind == NK_NULL) {
                addError(sprintf("%s must not be null", ctx));
                return;
            }
            type = cast<hash<GraphQLNonNullType>>(type).type;
        }
        if (node.kind == NK_NULL) {
            return;
        }
        if (node.kind == NK_VARIABLE) {
            # Variable values are already coerced to their declared type at execution time.
            string name = cast<hash<GraphQLVariable>>(node).name;
            expectVariable(name, replace(GraphQLSchema::typeRefToString(type), "!", ""));
            return;
        }
        if (type.kind == NK_LIST_TYPE) {
            hash<GraphQLNode> inner = cast<hash<GraphQLListType>>(type).type;
            if (node.kind == NK_LIST) {
                foreach hash<GraphQLNode> item in (cast<hash<GraphQLListValue>>(node).values) {
                    validateInput(item, inner, ctx, level + 1);
                }
            } else {
                validateInput(node, inner, ctx, level + 1);
            }
            return;
        }
        string name = cast<hash<GraphQLNamedType>>(type).name;
        switch (name) {
            case "Int": {
                if (node.kind != NK_INT) {
                    addError(sprintf("%s must be an integer", ctx));
                } else {
                    int iv = cast<hash<GraphQLIntValue>>(node).value;
                    if (iv < -2147483648 || iv > 2147483647) {
                        addError(sprintf("%s is outside the 32-bit range of the Int scalar", ctx));
                    }
                }
                return;
            }
            case "Float": {
                if (node.kind == NK_INT) {
                    return;
                }
                if (node.kind == NK_FLOAT) {
                    float f = cast<hash<GraphQLFloatValue>>(node).value;
                    if (!f.nanp() && !f.infp()) {
                        return;
                    }
                }
                break;
            }
            case "String":
                if (node.kind == NK_STRING) {
                    return;
                }
                break;
            case "Boolean":
                if (node.kind == NK_BOOLEAN) {
                    return;
                }
                break;
            case "ID":
                if (node.kind == NK_INT || node.kind == NK_STRING) {
                    return;
                }
                break;
            default: {
                *hash<GraphQLTypeDef> td = all_types{name};
                if (td && td.kind == TYPE_INPUT_OBJECT && node.kind == NK_OBJECT) {
                    foreach hash<GraphQLNode> fn in (cast<hash<GraphQLObjectValue>>(node).fields) {
                        hash<GraphQLObjectField> f = cast<hash<GraphQLObjectField>>(fn);
                        if (td.inputFields{f.name}) {
                            validateInput(f.value, td.inputFields{f.name}.type, ctx, level + 1);
                        }
                    }
                }
                return;
            }
        }
        addError(sprintf("%s cannot use %s as %s", ctx, node.kind, name));
    }

    #! Keep the required type with each variable use when memoizing a fragment across operations.
    private expectVariable(string name, string expected) {
        if (expected && used_vars{name} && used_vars{name} != expected) {
            addError(sprintf("variable %y is used with incompatible types %s and %s", name,
                used_vars{name}, expected));
        }
        if (expected || !exists used_vars{name}) {
            used_vars{name} = expected;
        }
    }

    #! validates a single field selection
    private validateField(hash<GraphQLTypeDef> typeDef, hash<GraphQLField> field,
            reference<hash<string, bool>> visited) {
        validateDirectives(field.directives);
        collectArgumentVars(field.arguments);

        # meta-fields are always valid
        if (field.name == "__typename") {
            return;
        }
        *hash<GraphQLFieldDef> fieldDef = getFieldDef(typeDef, field.name);
        if (!fieldDef) {
            # union types only permit __typename and inline fragments directly
            addError(sprintf("cannot query field %y on type %y", field.name, typeDef.name));
            return;
        }

        # argument validation: names exist, required present, no duplicates
        hash<string, bool> seen();
        foreach hash<GraphQLNode> an in (field.arguments) {
            hash<GraphQLArgument> a = cast<hash<GraphQLArgument>>(an);
            if (seen{a.name}) {
                addError(sprintf("duplicate argument %y on field %y", a.name, field.name));
            }
            seen{a.name} = True;
            if (!fieldDef.args{a.name}) {
                addError(sprintf("unknown argument %y on field %y", a.name, field.name));
            } else {
                validateInput(a.value, fieldDef.args{a.name}.type, sprintf("argument %y", a.name));
            }
        }
        foreach hash<GraphQLInputValueDef> argDef in (fieldDef.args.iterator()) {
            if (argDef.type.kind == NK_NON_NULL_TYPE && !exists argDef.defaultValue
                    && !seen{argDef.name}) {
                addError(sprintf("field %y is missing required argument %y", field.name, argDef.name));
            }
        }

        # leaf vs composite selection-set correctness
        string tname = GraphQLSchema::getNamedTypeName(fieldDef.type);
        *hash<GraphQLTypeDef> ftd = all_types{tname};
        bool composite = ftd
            && (ftd.kind == TYPE_OBJECT || ftd.kind == TYPE_INTERFACE || ftd.kind == TYPE_UNION);
        if (composite) {
            if (!exists field.selectionSet) {
                addError(sprintf("field %y of type %y must have a selection set", field.name, tname));
            } else {
                validateSelectionSet(ftd, cast<hash<GraphQLSelectionSet>>(field.selectionSet),
                    \visited);
            }
        } else if (exists field.selectionSet) {
            addError(sprintf("field %y of leaf type %y must not have a selection set", field.name,
                tname));
        }
    }

    #! validates directive locations, uniqueness, and required arguments, and collects variables used
    private validateDirectives(list<hash<GraphQLNode>> directives) {
        hash<string, bool> seen_dir = {};
        foreach hash<GraphQLNode> dn in (directives) {
            hash<GraphQLDirective> d = cast<hash<GraphQLDirective>>(dn);
            if (!ExecutableDirectives{d.name}) {
                addError(sprintf("unknown or unsupported directive @%s", d.name));
            } else {
                if (seen_dir{d.name}) {
                    addError(sprintf("duplicate directive @%s", d.name));
                }
                seen_dir{d.name} = True;
                bool has_if = False;
                foreach hash<GraphQLNode> an in (d.arguments) {
                    if (cast<hash<GraphQLArgument>>(an).name == "if") {
                        validateInput(cast<hash<GraphQLArgument>>(an).value,
                            <GraphQLNonNullType>{"kind": NK_NON_NULL_TYPE,
                                "type": <GraphQLNamedType>{"kind": NK_NAMED_TYPE, "name": "Boolean"}},
                            "directive condition");
                        has_if = True;
                        break;
                    }
                }
                if (!has_if) {
                    addError(sprintf("directive @%s is missing required argument \"if\"", d.name));
                }
            }
            collectArgumentVars(d.arguments);
        }
    }

    #! records variable references (into the used_vars member) in a list of arguments
    private collectArgumentVars(list<hash<GraphQLNode>> arguments) {
        foreach hash<GraphQLNode> an in (arguments) {
            collectValueVars(cast<hash<GraphQLArgument>>(an).value);
        }
    }

    #! iteratively records variable references (into the used_vars member) in a value node
    private collectValueVars(hash<GraphQLNode> value) {
        list<hash<GraphQLNode>> stack();
        push stack, value;
        while (stack) {
            hash<GraphQLNode> cur = pop stack;
            switch (cur.kind) {
                case NK_VARIABLE:
                    expectVariable(cast<hash<GraphQLVariable>>(cur).name, "");
                    break;
                case NK_LIST:
                    foreach hash<GraphQLNode> v in (cast<hash<GraphQLListValue>>(cur).values) {
                        push stack, v;
                    }
                    break;
                case NK_OBJECT:
                    foreach hash<GraphQLNode> fn in (cast<hash<GraphQLObjectValue>>(cur).fields) {
                        push stack, cast<hash<GraphQLObjectField>>(fn).value;
                    }
                    break;
            }
        }
    }

    #! looks up a field definition on a type, including the introspection meta-fields
    private *hash<GraphQLFieldDef> getFieldDef(hash<GraphQLTypeDef> typeDef, string fieldName) {
        if (fieldName == "__schema" || fieldName == "__type") {
            *hash<GraphQLTypeDef> qt = schema.getQueryType();
            if (qt && typeDef.name == qt.name) {
                return GraphQLIntrospection::getMetaField(fieldName);
            }
        }
        return typeDef.fields{fieldName};
    }

    #! flattens a selection set into per-field merge entries, appending directly into \a out
    /** @param parentTypeName the name of the composite type the selection set is scoped to
        @param selectionSet the selection set
        @param collected_frags fragment names already collected in this selection set (prevents
        duplicate collection and cycles)
        @param out receives \c {key, field, parentType, fieldDef} hashes, one per field occurrence
    */
    private collectMergeFields(string parentTypeName, hash<GraphQLSelectionSet> selectionSet,
            reference<hash<string, bool>> collected_frags, reference<list<auto>> out) {
        if (merge_limit_exceeded) {
            return;
        }
        *hash<GraphQLTypeDef> parentType = all_types{parentTypeName};
        foreach hash<GraphQLNode> sel in (selectionSet.selections) {
            if (!chargeMergeWork()) {
                return;
            }
            switch (sel.kind) {
                case NK_FIELD: {
                    hash<GraphQLField> f = cast<hash<GraphQLField>>(sel);
                    *hash<GraphQLFieldDef> fd = parentType ? getFieldDef(parentType, f.name) : NOTHING;
                    push out, {
                        "key": f.alias ?? f.name,
                        "field": f,
                        "parentType": parentTypeName,
                        "fieldDef": fd,
                    };
                    break;
                }
                case NK_INLINE_FRAGMENT: {
                    hash<GraphQLInlineFragment> inf = cast<hash<GraphQLInlineFragment>>(sel);
                    string scope = inf.typeCondition ?? parentTypeName;
                    collectMergeFields(scope, cast<hash<GraphQLSelectionSet>>(inf.selectionSet),
                        \collected_frags, \out);
                    break;
                }
                case NK_FRAGMENT_SPREAD: {
                    hash<GraphQLFragmentSpread> fs = cast<hash<GraphQLFragmentSpread>>(sel);
                    if (collected_frags{fs.name}) {
                        break;
                    }
                    collected_frags{fs.name} = True;
                    *hash<GraphQLFragmentDefinition> frag = fragments{fs.name};
                    if (!frag) {
                        break;
                    }
                    collectMergeFields(frag.typeCondition,
                        cast<hash<GraphQLSelectionSet>>(frag.selectionSet), \collected_frags, \out);
                    break;
                }
            }
        }
    }

    #! charges one unit of merge-check work, reporting the error once when merge_work_limit is exceeded
    private bool chargeMergeWork() {
        if (++merge_work > merge_work_limit) {
            if (!merge_limit_exceeded) {
                merge_limit_exceeded = True;
                addError(sprintf("query field-merging check exceeds the maximum work limit of %d",
                    merge_work_limit));
            }
            return False;
        }
        return True;
    }

    #! checks that two merge entries on potentially the same concrete object select the same field and arguments
    private bool checkSameFieldAndArgs(hash<auto> a, hash<auto> b, string key) {
        hash<GraphQLField> fa = a.field;
        hash<GraphQLField> fb = b.field;
        if (fa.name != fb.name) {
            addError(sprintf("fields %y conflict because %y and %y are different "
                "fields; use different aliases to fetch both", key, fa.name, fb.name));
            return False;
        }
        if (!sameArguments(fa, fb)) {
            if (!merge_limit_exceeded) {
                addError(sprintf("fields %y conflict because they are given different "
                    "arguments; use different aliases to fetch both", key));
            }
            return False;
        }
        return True;
    }

    #! returns @ref True if the named type is a concrete GraphQL object type
    private bool isConcreteObjectType(string typeName) {
        *hash<GraphQLTypeDef> td = all_types{typeName};
        return td && td.kind == TYPE_OBJECT;
    }

    #! verifies that all fields sharing a response key in a (flattened) selection set can be merged,
    #! recursing into their merged sub-selection sets (linear in group size, bounded by merge_work_limit)
    private fieldsInSetCanMerge(list<auto> entries, int mdepth) {
        if (mdepth > MaxDepth || merge_limit_exceeded) {
            return;
        }
        # group the entries by response key, preserving insertion order
        hash<string, list<auto>> groups();
        foreach hash<auto> e in (entries) {
            push groups{e.key}, e;
        }
        foreach string key in (keys groups) {
            if (merge_limit_exceeded) {
                return;
            }
            list<auto> group = groups{key};
            bool mergeable = True;
            *hash<auto> first_shaped;
            hash<string, hash<auto>> first_by_obj = {};
            hash<string, int> first_by_obj_pos = {};
            *hash<auto> first_non_obj;
            int first_non_obj_pos = -1;

            # linear pass: compare each entry against the first shaped entry, and against the first
            # entry of its concrete object type (or first non-object parent)
            int pos = 0;
            foreach hash<auto> e in (group) {
                ++pos;
                if (++merge_work > merge_work_limit) {
                    if (!merge_limit_exceeded) {
                        merge_limit_exceeded = True;
                        addError(sprintf("query field-merging check exceeds the maximum work limit of %d",
                            merge_work_limit));
                    }
                    return;
                }
                if (exists e.fieldDef) {
                    if (exists first_shaped) {
                        if (!sameResponseShape(first_shaped, e)) {
                            addError(sprintf("fields %y conflict because they return conflicting types; "
                                "use different aliases on the fields to fetch both", key));
                            mergeable = False;
                            break;
                        }
                    } else {
                        first_shaped = e;
                    }
                }
                if (isConcreteObjectType(e.parentType)) {
                    if (exists first_by_obj{e.parentType}) {
                        if (!checkSameFieldAndArgs(first_by_obj{e.parentType}, e, key)) {
                            mergeable = False;
                            break;
                        }
                    } else {
                        first_by_obj{e.parentType} = e;
                        first_by_obj_pos{e.parentType} = pos;
                    }
                } else {
                    if (exists first_non_obj) {
                        if (!checkSameFieldAndArgs(first_non_obj, e, key)) {
                            mergeable = False;
                            break;
                        }
                    } else {
                        first_non_obj = e;
                        first_non_obj_pos = pos;
                    }
                }
            }
            # a non-object parent (interface/union) can resolve to any concrete object type, so compare
            # its representative against each distinct concrete object type's representative
            if (mergeable && exists first_non_obj) {
                foreach hash<auto> i in (first_by_obj.pairIterator()) {
                    bool ok = first_by_obj_pos{i.key} < first_non_obj_pos
                        ? checkSameFieldAndArgs(i.value, first_non_obj, key)
                        : checkSameFieldAndArgs(first_non_obj, i.value, key);
                    if (!ok) {
                        mergeable = False;
                        break;
                    }
                }
            }
            # recurse into the merged sub-selection sets of a mergeable group; share sub_frags across
            # the whole group so repeated spreads of the same fragment are collected once per level
            if (mergeable) {
                list<auto> merged();
                hash<string, bool> sub_frags = {};
                foreach hash<auto> e in (group) {
                    if (exists e.field.selectionSet && exists e.fieldDef) {
                        collectMergeFields(GraphQLSchema::getNamedTypeName(e.fieldDef.type),
                            cast<hash<GraphQLSelectionSet>>(e.field.selectionSet), \sub_frags, \merged);
                        if (merge_limit_exceeded) {
                            return;
                        }
                    }
                }
                if (merged) {
                    fieldsInSetCanMerge(merged, mdepth + 1);
                }
            }
        }
    }

    #! returns @ref True if two merge entries have compatible response shapes (spec SameResponseShape)
    private bool sameResponseShape(hash<auto> a, hash<auto> b) {
        # a meta-field/unknown field has no field definition; the field-existence rule reports that
        # separately, so treat the shape as compatible here
        if (!exists a.fieldDef || !exists b.fieldDef) {
            return True;
        }
        return typeShapesCompatible(a.fieldDef.type, b.fieldDef.type);
    }

    #! recursively compares two type references for response-shape compatibility
    private bool typeShapesCompatible(hash<GraphQLNode> ta, hash<GraphQLNode> tb) {
        # unwrap non-null wrappers in lockstep
        while (ta.kind == NK_NON_NULL_TYPE || tb.kind == NK_NON_NULL_TYPE) {
            if (ta.kind != tb.kind) {
                return False;
            }
            ta = cast<hash<GraphQLNonNullType>>(ta).type;
            tb = cast<hash<GraphQLNonNullType>>(tb).type;
        }
        # unwrap list wrappers in lockstep
        if (ta.kind == NK_LIST_TYPE || tb.kind == NK_LIST_TYPE) {
            if (ta.kind != tb.kind) {
                return False;
            }
            return typeShapesCompatible(cast<hash<GraphQLListType>>(ta).type,
                cast<hash<GraphQLListType>>(tb).type);
        }
        # named types: leaf (scalar/enum) types must be identical; two composite types are
        # shape-compatible (their fields are checked by the recursive merge of the merged subset)
        string na = GraphQLSchema::getNamedTypeName(ta);
        string nb = GraphQLSchema::getNamedTypeName(tb);
        *hash<GraphQLTypeDef> tda = all_types{na};
        *hash<GraphQLTypeDef> tdb = all_types{nb};
        bool leafA = tda && (tda.kind == TYPE_SCALAR || tda.kind == TYPE_ENUM);
        bool leafB = tdb && (tdb.kind == TYPE_SCALAR || tdb.kind == TYPE_ENUM);
        if (leafA || leafB) {
            return na == nb;
        }
        return True;
    }

    #! returns @ref True if two parent types could be the same concrete object at runtime
    /** True when the type names are equal, or when either is not an object type (so a field on an
        interface/union could resolve to the same object as a field declared elsewhere)
    */
    private bool canBeSameObject(string a, string b) {
        if (a == b) {
            return True;
        }
        *hash<GraphQLTypeDef> ta = all_types{a};
        *hash<GraphQLTypeDef> tb = all_types{b};
        return !(ta && ta.kind == TYPE_OBJECT) || !(tb && tb.kind == TYPE_OBJECT);
    }

    #! returns @ref True if two fields have identical argument sets (names and values)
    private bool sameArguments(hash<GraphQLField> fa, hash<GraphQLField> fb) {
        if (!fa.arguments && !fb.arguments) {
            return True;
        }
        if (fa.arguments.size() != fb.arguments.size()) {
            return False;
        }
        hash<auto> ma = argumentMap(fa.arguments);
        if (merge_limit_exceeded) {
            return False;
        }
        hash<auto> mb = argumentMap(fb.arguments);
        if (merge_limit_exceeded) {
            return False;
        }
        if (ma.size() != mb.size()) {
            return False;
        }
        foreach string name in (keys ma) {
            if (!exists mb{name} || !valuesEqual(ma{name}, mb{name})) {
                return False;
            }
        }
        return True;
    }

    #! maps argument names to their value AST nodes
    private hash<auto> argumentMap(list<hash<GraphQLNode>> arguments) {
        hash<auto> m();
        foreach hash<GraphQLNode> an in (arguments) {
            if (!chargeMergeWork()) {
                return {};
            }
            hash<GraphQLArgument> a = cast<hash<GraphQLArgument>>(an);
            m{a.name} = a.value;
        }
        return m;
    }

    #! iteratively compares two value AST nodes for structural equality (variables by name,
    #! literals by value, lists element-wise, input objects by field set), bounded by merge_work_limit
    private bool valuesEqual(hash<GraphQLNode> a, hash<GraphQLNode> b) {
        list<hash<auto>> stack = ({"a": a, "b": b},);
        while (stack) {
            if (!chargeMergeWork()) {
                return False;
            }
            hash<auto> pair = pop stack;
            hash<GraphQLNode> na = pair.a;
            hash<GraphQLNode> nb = pair.b;
            if (na.kind != nb.kind) {
                return False;
            }
            switch (na.kind) {
                case NK_VARIABLE:
                    if (cast<hash<GraphQLVariable>>(na).name != cast<hash<GraphQLVariable>>(nb).name) {
                        return False;
                    }
                    break;
                case NK_INT:
                    if (cast<hash<GraphQLIntValue>>(na).value != cast<hash<GraphQLIntValue>>(nb).value) {
                        return False;
                    }
                    break;
                case NK_FLOAT:
                    if (cast<hash<GraphQLFloatValue>>(na).value != cast<hash<GraphQLFloatValue>>(nb).value) {
                        return False;
                    }
                    break;
                case NK_STRING:
                    if (cast<hash<GraphQLStringValue>>(na).value != cast<hash<GraphQLStringValue>>(nb).value) {
                        return False;
                    }
                    break;
                case NK_BOOLEAN:
                    if (cast<hash<GraphQLBooleanValue>>(na).value != cast<hash<GraphQLBooleanValue>>(nb).value) {
                        return False;
                    }
                    break;
                case NK_ENUM:
                    if (cast<hash<GraphQLEnumValue>>(na).value != cast<hash<GraphQLEnumValue>>(nb).value) {
                        return False;
                    }
                    break;
                case NK_NULL:
                    break;
                case NK_LIST: {
                    list<hash<GraphQLNode>> la = cast<hash<GraphQLListValue>>(na).values;
                    list<hash<GraphQLNode>> lb = cast<hash<GraphQLListValue>>(nb).values;
                    if (la.size() != lb.size()) {
                        return False;
                    }
                    for (int i = 0; i < la.size(); ++i) {
                        push stack, {"a": la[i], "b": lb[i]};
                    }
                    break;
                }
                case NK_OBJECT: {
                    hash<GraphQLObjectValue> oa = cast<hash<GraphQLObjectValue>>(na);
                    hash<GraphQLObjectValue> ob = cast<hash<GraphQLObjectValue>>(nb);
                    if (oa.fields.size() != ob.fields.size()) {
                        return False;
                    }
                    hash<auto> ma = objectFieldMap(oa);
                    if (merge_limit_exceeded) {
                        return False;
                    }
                    hash<auto> mb = objectFieldMap(ob);
                    if (merge_limit_exceeded) {
                        return False;
                    }
                    if (ma.size() != mb.size()) {
                        return False;
                    }
                    foreach string name in (keys ma) {
                        if (!exists mb{name}) {
                            return False;
                        }
                        push stack, {"a": ma{name}, "b": mb{name}};
                    }
                    break;
                }
                default:
                    return False;
            }
        }
        return True;
    }

    #! maps an object value's field names to their value AST nodes
    private hash<auto> objectFieldMap(hash<GraphQLObjectValue> obj) {
        hash<auto> m();
        foreach hash<GraphQLNode> fn in (obj.fields) {
            if (!chargeMergeWork()) {
                return {};
            }
            hash<GraphQLObjectField> f = cast<hash<GraphQLObjectField>>(fn);
            m{f.name} = f.value;
        }
        return m;
    }

    #! records a validation error
    private addError(string message) {
        push errors, {"message": message};
    }
}
}
