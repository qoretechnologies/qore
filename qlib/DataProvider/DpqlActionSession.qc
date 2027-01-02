# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DPQL action session class definition

/* DpqlActionSession.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the DataProvider namespace
public namespace DataProvider {

#! Exact exception error codes guaranteed to pass through @ref DpqlActionSession without being wrapped in
#! \c CONTEXT-ERROR, in addition to any code matching \c -(ACCESS|REGISTRATION)-DENIED$ or \c -SANDBOX-ERROR$
/** @see DpqlPreservesSandboxDenials

    @since DataProvider 3.14
*/
public const DpqlSandboxDenialErrorCodes = {
    "ACCESS-DENIED": True,
    "APP-SANDBOX-ACCESS-DENIED": True,
    "DATA-PROVIDER-REGISTRATION-DENIED": True,
    "DATASOURCE-ACCESS-DENIED": True,
    "DB-SANDBOX-ERROR": True,
    "EMBEDDER-RATE-LIMIT-ACCESS-DENIED": True,
    "FILE-LOCATION-REGISTRATION-DENIED": True,
    "FILESYSTEM-ACCESS-DENIED": True,
    "KRB5-SANDBOX-ERROR": True,
    "NETWORK-ACCESS-DENIED": True,
    "PERMISSION-DENIED": True,
    "PROCESS-ACCESS-DENIED": True,
    "PROVIDER-INDEX-REGISTRATION-DENIED": True,
    "SANDBOX-ACCESS-ERROR": True,
    "SANDBOX-BARRIER-ERROR": True,
    "SANDBOX-CALL-GOVERNED-ERROR": True,
    "SANDBOX-CAPABILITY-ERROR": True,
    "SANDBOX-CONFINEMENT-ERROR": True,
    "SANDBOX-ERROR": True,
    "SANDBOX-ISOLATION-ERROR": True,
    "SANDBOX-MEMORY-LIMIT": True,
    "SANDBOX-OBJECT-ACCESS-ERROR": True,
    "SANDBOX-PATH-ERROR": True,
    "SANDBOX-REGISTRATION-ERROR": True,
    "SANDBOX-STANDARD-DESCRIPTOR-ERROR": True,
    "SANDBOX-TIMEOUT": True,
    "SANDBOX-TIMEZONE-LIMIT": True,
    "TEMPLATE-SANDBOX-ERROR": True,
    "YAML-TAG-REGISTRATION-DENIED": True,
};

# returns True if err is a typed sandbox or security policy denial exception code: one of
# DpqlSandboxDenialErrorCodes, or a code matching -(ACCESS|REGISTRATION)-DENIED$ or -SANDBOX-ERROR$ (qore#8594); such
# a denial is raised unchanged by DPQL action sessions and by the record creation, update and delete methods of
# AbstractDataProvider (qore#8947, qore#9135)
/* takes auto because hash<ExceptionInfo>.err is auto: a string parameter would raise RUNTIME-TYPE-ERROR if a provider
   throws a non-string error value, and False for a non-string value avoids implicit string conversion
*/
bool sub dp_is_sandbox_denial_error(auto err) {
    if (err.typeCode() != NT_STRING) {
        return False;
    }
    return DpqlSandboxDenialErrorCodes{err} || (err =~ /-(ACCESS|REGISTRATION)-DENIED$/)
        || (err =~ /-SANDBOX-ERROR$/);
}

# returns True if err means that the work of the thread was ended (see AbstractDataProviderType::isCheckEnded()): the
# thread was cancelled, for example; such an error says nothing about the operation that it ended
/* takes auto as dp_is_sandbox_denial_error() does
*/
bool sub dp_is_ended_error(auto err) {
    return err.typeCode() == NT_STRING && AbstractDataProviderType::isCheckEnded(err);
}

# returns True if err is raised unchanged by the operations that give other errors a code of their own
bool sub dp_raise_unchanged(auto err) {
    return dp_is_sandbox_denial_error(err) || dp_is_ended_error(err);
}

#! Indicates that @ref DpqlActionSession preserves typed sandbox and security policy denial exceptions
/** When @ref True "True", any exception raised during app-action connection resolution, scheme lookup,
    provider acquisition, or child-provider traversal in @ref DpqlActionSession whose string \c err code is in
    @ref DpqlSandboxDenialErrorCodes (namely \c ACCESS-DENIED, \c APP-SANDBOX-ACCESS-DENIED,
    \c DATA-PROVIDER-REGISTRATION-DENIED, \c DATASOURCE-ACCESS-DENIED, \c DB-SANDBOX-ERROR,
    \c EMBEDDER-RATE-LIMIT-ACCESS-DENIED, \c FILE-LOCATION-REGISTRATION-DENIED, \c FILESYSTEM-ACCESS-DENIED,
    \c KRB5-SANDBOX-ERROR, \c NETWORK-ACCESS-DENIED, \c PERMISSION-DENIED, \c PROCESS-ACCESS-DENIED,
    \c PROVIDER-INDEX-REGISTRATION-DENIED, \c SANDBOX-ACCESS-ERROR, \c SANDBOX-BARRIER-ERROR,
    \c SANDBOX-CALL-GOVERNED-ERROR, \c SANDBOX-CAPABILITY-ERROR, \c SANDBOX-CONFINEMENT-ERROR, \c SANDBOX-ERROR,
    \c SANDBOX-ISOLATION-ERROR, \c SANDBOX-MEMORY-LIMIT, \c SANDBOX-OBJECT-ACCESS-ERROR, \c SANDBOX-PATH-ERROR,
    \c SANDBOX-REGISTRATION-ERROR, \c SANDBOX-STANDARD-DESCRIPTOR-ERROR, \c SANDBOX-TIMEOUT,
    \c SANDBOX-TIMEZONE-LIMIT, \c TEMPLATE-SANDBOX-ERROR, and \c YAML-TAG-REGISTRATION-DENIED) or matches
    \c -(ACCESS|REGISTRATION)-DENIED$ or \c -SANDBOX-ERROR$ reaches DPQL callers with its original exception code
    and description unchanged; ordinary provider failures still raise \c CONTEXT-ERROR.

    @note the connection of an app action with a connection scheme is resolved with the ConnectionProvider module,
    which the session loads into the Program if nothing loaded it before (also for code that is restricted from
    loading modules, as for the factory modules; qore#8620); a denial of that load is preserved as any other

    @see DpqlSandboxDenialErrorCodes

    @since DataProvider 3.14
*/
public const DpqlPreservesSandboxDenials = True;

#! Action-based DPQL language session for Creator WebSocket integration
/** This class provides an action-first interface for DPQL parsing, validation,
    completions, and context management. It is transport-agnostic and intended
    for use in Creator WS handlers and existing DPQL WebSocket modules.

    @note When resolving \c \@app/action specs via \c dpql-set-context under a sandbox, only already-registered
    applications and applications listed in a host-configured provider index (\c QORE_PROVIDER_INDEX_DIR) are
    resolved; when no provider index is configured, sandboxed code does not load data provider modules on demand,
    and an unloaded application raises \c CONTEXT-ERROR explaining that its module is not loaded.

    @note A session has one context and is not made for use by several threads at the same time.
*/
public class DpqlActionSession {
    private:internal {
        #! The greatest number of type descriptions made for the fields of one answer
        /** Half of them, as many as getInfo() makes for one description, can be used for the first field, and half of
            those that are left for each field after it
        */
        const MaxAnswerTypes = 2 * Priv::MaxTypeParts;
    }

    public {
        #! Default token format
        const string DefaultTokenFormat = "token-span";

        #! Default field format
        const string DefaultFieldFormat = "map";

        #! Supported token formats
        const hash<string, bool> TokenFormats = {
            "token-span": True,
            "dpql": True,
        };

        #! Supported field formats
        const hash<string, bool> FieldFormats = {
            "map": True,
            "list": True,
        };
    }

    private {
        #! Current provider
        *AbstractDataProvider provider;

        #! Current record type fields
        *hash<string, AbstractDataField> fields;

        #! Current expression map (merged: base + provider-specific)
        *hash<string, hash<DataProviderExpressionInfo>> expressions;

        #! Base expressions always available regardless of provider context
        /** Set via the constructor \c base_expressions option or @ref setBaseExpressions().
            These are merged with provider-specific expressions when context is set;
            provider expressions take priority over base expressions for the same key.

            When no provider context is set, these expressions are still available for
            completions and parsing.
        */
        *hash<string, hash<DataProviderExpressionInfo>> base_expressions;

        #! Provider-specific expressions (from getExpressionsWithOptions()), before merging with base
        /** These are the server-supported operators/functions. In search contexts, only these
            expressions can be used with field references.

            @since DataProvider 3.4
        */
        *hash<string, hash<DataProviderExpressionInfo>> provider_expressions;

        #! Whether this session is in a search expression context (where_cond for find/update/delete)
        /** When True, search expression validation rules are enforced:
            - Field references can only be used with server-supported operators
            - At least one condition must reference a record field
            - Local-only operators cannot contain field references

            @since DataProvider 3.4
        */
        bool search_context = False;

        #! Current record type label
        string record_type = "record";

        #! Current provider spec
        *string provider_spec;

        #! Token format
        string token_format = DefaultTokenFormat;

        #! Field format
        string field_format = DefaultFieldFormat;

        #! Optional logger
        *LoggerInterface logger;
    }

    #! Creates a new session
    /** @param opts optional options:
        - \c token_format: "token-span" or "dpql"
        - \c field_format: "map" or "list"
        - \c logger: optional LoggerInterface
        - \c base_expressions: optional expression map always available regardless of provider context;
          when a provider context is set, provider expressions are merged on top of these (provider
          takes priority for duplicate keys)

        @since DataProvider 3.4
    */
    constructor(*hash<auto> opts) {
        if (opts) {
            if (opts.token_format) {
                if (opts.token_format.typeCode() != NT_STRING
                        || AbstractDataProvider::isEncodingInvalid(opts.token_format)
                        || !TokenFormats{opts.token_format}) {
                    throw "INVALID-ARGUMENT", sprintf("Unsupported token_format %s",
                        AbstractDataProvider::getErrorValue(opts.token_format));
                }
                token_format = opts.token_format;
            }
            if (opts.field_format) {
                if (opts.field_format.typeCode() != NT_STRING
                        || AbstractDataProvider::isEncodingInvalid(opts.field_format)
                        || !FieldFormats{opts.field_format}) {
                    throw "INVALID-ARGUMENT", sprintf("Unsupported field_format %s",
                        AbstractDataProvider::getErrorValue(opts.field_format));
                }
                field_format = opts.field_format;
            }
            if (opts.logger) {
                logger = opts.logger;
            }
            if (opts.base_expressions) {
                base_expressions = cast<hash<string, hash<DataProviderExpressionInfo>>>(
                    opts.base_expressions);
                # Initialize expressions with base so they're available before setContext
                expressions = base_expressions;
            }
        }
    }

    #! Sets the logger
    /**
        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change
        the logger of an object that its sandbox did not create (see
        @ref Qore::SandboxManager::checkObjectOwnedByCaller() "SandboxManager::checkObjectOwnedByCaller()")
    */
    setLogger(*LoggerInterface l) {
        # the state can be shared with other owners (issue 7035); also the setLoggerOf() call of trusted code that
        # gives a session that it created for sandboxed code the host's logger (qore#9623)
        Logger::LoggerWrapper::checkLoggerChange(self, l);
        logger = l;
        # the logger is passed on only to an object that the caller may change (issue 7035); the provider is read once,
        # so that the provider that is checked is the one that gets the logger (qore#9623)
        *AbstractDataProvider p = provider;
        if (p && Logger::LoggerWrapper::mayGiveLoggerTo(p, l, self)) {
            Logger::LoggerWrapper::setLoggerOf(p, l, self);
        }
    }

    #! Handles a DPQL action
    /** For \c dpql-set-context with an \c \@app/action provider spec, sandboxed callers resolve only
        already-registered applications or applications listed in a host-configured provider index; without a
        configured index, sandboxed code does not load data provider modules on demand and raises \c CONTEXT-ERROR.

        If \c dpql-set-context ends with an error before the context is changed, the session keeps the context that it
        had.  An error in the destructor of the old provider is raised after the change: the session has the new context
        then.  The session gives up the old provider and does not delete it: a provider that is also used elsewhere,
        such as one that its factory keeps, stays valid.

        The type of a field that needs too many type descriptions (see
        @ref DataProvider::AbstractDataProviderType::getInfo() "AbstractDataProviderType::getInfo()") has a shortened
        description in the answer to \c dpql-set-context, with
        @ref DataProvider::DataTypeInfo::shortened "shortened" set; the session itself uses the complete type.  Such a
        description in the \c fields argument of another action is refused with \c TYPE-ARG-ERROR, unless it has the
        path of a registered type: the field must be left out there, or \c fields as a whole, so that the fields of the
        context are used.

        At most 20000 type descriptions are made for the fields of one answer, also counting those made for a type
        that is then shortened, and one more for each field.  A field can have half of those that are left, so large
        types can be shortened, and which ones depends on the size and the order of the fields: the fields are
        described in the order of the provider's record type.  A type that refers to no other type is always complete.
        The complete type of a field is that of the field in the record type of the provider (see
        @ref DataProvider::AbstractDataProvider::getRecordType() "AbstractDataProvider::getRecordType()").

        The logger of the session is given to the new provider when the context is accepted.
    */
    hash<auto> handleAction(string action, *hash<auto> args) {
        if (exists args.kind && args.kind !== "condition" && args.kind !== "query") {
            throw "INVALID-PARAMETER", "Parameter 'kind' must be condition or query";
        }
        switch (action) {
            case "dpql-plan":
                if (exists args.kind && args.kind != "query") {
                    throw "INVALID-PARAMETER", "Planning requires a query";
                }
                return handlePlan(args);

            case "dpql-set-context":
                return handleSetContext(args);

            case "dpql-parse":
                return handleParse(args);

            case "dpql-get-completions":
                return handleCompletions(args);

            case "dpql-get-tokens":
                return handleTokenize(args);

            case "dpql-format":
                return handleFormat(args);

            case "dpql-validate":
                return handleValidate(args);

            case "dpql-eval":
                if (args.kind == "query") {
                    throw "INVALID-PARAMETER", "Evaluation requires an expression";
                }
                return handleEval(args);

            case "dpql-serialize":
                return handleSerialize(args);

            case "dpql-get-signature-help":
                return handleSignatureHelp(args);
        }

        throw "INVALID-ACTION", sprintf("Unsupported action %y", action);
    }

    #! Returns the provider spec
    *string getProviderSpec() {
        return provider_spec;
    }

    #! Returns current fields
    *hash<string, AbstractDataField> getFields() {
        return fields;
    }

    #! Returns current expressions
    *hash<string, hash<DataProviderExpressionInfo>> getExpressions() {
        return expressions;
    }

    #! Returns base expressions
    /** @since DataProvider 3.4
    */
    *hash<string, hash<DataProviderExpressionInfo>> getBaseExpressions() {
        return base_expressions;
    }

    #! Sets base expressions that are always available regardless of provider context
    /** @param exprs the base expression map; these are merged with provider-specific expressions
        when context is set (provider takes priority for duplicate keys)

        @since DataProvider 3.4
    */
    setBaseExpressions(*hash<string, hash<DataProviderExpressionInfo>> exprs) {
        base_expressions = exprs;
        # If no provider context is set, update expressions immediately
        if (!provider) {
            expressions = base_expressions;
        } else {
            # Re-merge with current provider expressions
            expressions = base_expressions + expressions;
        }
    }

    #! Returns current provider
    *AbstractDataProvider getProvider() {
        return provider;
    }

    #! Returns provider-specific expressions (server-supported operators)
    /** These are the expressions returned by the provider's \c getExpressionsWithOptions()
        method, before merging with base expressions.

        @return the provider expression map, or @ref nothing if no provider context is set

        @since DataProvider 3.4
    */
    *hash<string, hash<DataProviderExpressionInfo>> getProviderExpressions() {
        return provider_expressions;
    }

    #! Returns whether this session is in a search expression context
    /** @since DataProvider 3.4
    */
    bool isSearchContext() {
        return search_context;
    }

    #! Sets whether this session is in a search expression context
    /** When set to True, search expression validation rules are enforced during
        parse and validate operations.

        @param val True to enable search context validation

        @since DataProvider 3.4
    */
    setSearchContext(bool val) {
        search_context = val;
    }

    private hash<auto> handleSetContext(*hash<auto> args) {
        if (!args || !args.provider) {
            throw "MISSING-PARAMETER", "Missing 'provider' parameter";
        }
        if (args.options && args.options.typeCode() != NT_HASH) {
            throw "INVALID-PARAMETER", "Parameter 'options' must be a hash";
        }
        if (args.recordOptions && args.recordOptions.typeCode() != NT_HASH) {
            throw "INVALID-PARAMETER", "Parameter 'recordOptions' must be a hash";
        }
        string rtype = args.recordType ?? "record";
        if (rtype != "record" && rtype != "create" && rtype != "update") {
            throw "INVALID-PARAMETER", "Parameter 'recordType' must be record, create, or update";
        }

        AbstractDataProvider next_provider = getProviderFromSpec(args.provider, args.subtype);
        # the answer is complete before the context is changed, so the session keeps its context after an error
        *hash<string, AbstractDataField> next_fields = getRecordType(next_provider, rtype, args.options,
            args.recordOptions);
        *hash<string, hash<DataProviderExpressionInfo>> next_provider_expressions
            = next_provider.getExpressionsWithOptions(args.options);
        # Merge base expressions with provider expressions; provider takes priority
        *hash<string, hash<DataProviderExpressionInfo>> next_expressions
            = base_expressions + next_provider_expressions;
        hash<auto> rv = {
            "provider": args.provider,
            "recordType": rtype,
            "recordRequiresSearchOptions": next_provider.recordRequiresSearchOptions(),
            "fields": formatFields(next_fields),
            "expressions": getExpressionInfo(next_expressions),
        };

        # the provider of a refused context keeps the logger that it had, as it can be used elsewhere; the logger, read
        # once, is passed on only to an object that the caller may change (issue 6842, qore#9623)
        *LoggerInterface l = logger;
        if (l && Logger::LoggerWrapper::mayGiveLoggerTo(next_provider, l, self)) {
            Logger::LoggerWrapper::setLoggerOf(next_provider, l, self);
        }

        *AbstractDataProvider prev_provider = provider;
        provider = next_provider;
        fields = next_fields;
        # Store provider expressions separately for search context validation
        provider_expressions = next_provider_expressions;
        expressions = next_expressions;
        record_type = rtype;
        provider_spec = args.provider;
        # released and not deleted: a factory can return a provider that it keeps
        remove prev_provider;

        return rv;
    }

    private hash<auto> handlePlan(*hash<auto> args) {
        string text = getRequiredStringArg(args, "text");
        if (!provider) {
            throw "NO-CONTEXT", "A provider must be set before planning";
        }
        *hash<DataProviderQueryOptions> opts;
        if (exists args.query_options) {
            opts = cast<hash<DataProviderQueryOptions>>(args.query_options);
        }
        hash<DataProviderQueryPlan> plan = provider.planDpqlQuery(text, opts, args.options);
        # Never return the execution descriptor, which can include raw values and provider options.
        return {"executable": plan.executable, "steps": plan.steps, "problems": plan.problems,
            "warnings": plan.warnings};
    }

    private hash<auto> handleTokenize(*hash<auto> args) {
        string text = getRequiredStringArg(args, "text");
        list<hash<DpqlTokenInfo>> tokens = args.kind == "query"
            ? DataProvider::getDpqlQueryTokens(text, expressions)
            : DataProvider::getDpqlTokens(text, expressions);
        return {
            "tokens": formatTokens(tokens),
        };
    }

    private hash<auto> handleParse(*hash<auto> args) {
        string text = getRequiredStringArg(args, "text");
        *hash<string, AbstractDataField> use_fields = getFieldsOverride(args) ?? fields;
        if (args.kind == "query") {
            DpqlParser parser(expressions ?? DataProviderGenericExpressions, use_fields);
            hash<DpqlQueryParseResult> parsed = parser.parseQueryWithInfo(text);
            if (parsed.success && exists parsed.query && use_fields) {
                parsed.diagnostics += parser.validateQuery(parsed.query, use_fields,
                    search_context ? provider_expressions : NOTHING);
                if (select parsed.diagnostics, $1.severity == "error") {
                    parsed.success = False;
                }
            }
            return {"success": parsed.success, "diagnostics": parsed.diagnostics,
                "tokens": formatTokens(parsed.tokens), "query": parsed.query};
        }
        hash<DpqlParseResult> result = DataProvider::parseDpqlExpressionWithInfo(
            text, expressions, use_fields);
        if (use_fields && result.success) {
            list<hash<DpqlDiagnostic>> diags = validateParsedExpression(result.expression, use_fields);
            if (diags) {
                if (result.diagnostics) {
                    result.diagnostics += diags;
                } else {
                    result.diagnostics = diags;
                }
                # as in parsing, a warning does not make the expression fail
                if (select diags, $1.severity == "error") {
                    result.success = False;
                }
            }
        }
        hash<auto> rv = {
            "success": result.success,
            "diagnostics": result.diagnostics,
            "tokens": formatTokens(result.tokens),
            "expression": result.expression,
        };
        return rv;
    }

    #! Validates an expression that has been parsed against the given fields
    /** As @ref DataProvider::DataProvider::validateDpqlExpression() "DataProvider::validateDpqlExpression()" does,
        without parsing the text again: the diagnostics of parsing are already in the parse result, so they would be
        reported twice

        @param exp the parsed expression
        @param use_fields the fields to validate against

        @return the validation diagnostics, including the search expression rules in a search context
    */
    private list<hash<DpqlDiagnostic>> validateParsedExpression(hash<DataProviderExpression> exp,
            hash<string, AbstractDataField> use_fields) {
        DpqlParser parser(expressions ?? DataProviderGenericExpressions, use_fields);
        list<hash<DpqlDiagnostic>> diags = parser.validate(exp, use_fields);
        if (search_context && provider_expressions) {
            diags += parser.validateSearchExpression(exp, provider_expressions);
        }
        return diags;
    }

    private hash<auto> handleValidate(*hash<auto> args) {
        string text = getRequiredStringArg(args, "text");
        *hash<string, AbstractDataField> use_fields = getFieldsOverride(args) ?? fields;
        if (args.kind == "query") {
            return {"diagnostics": DataProvider::validateDpqlQuery(text, use_fields, expressions,
                search_context ? provider_expressions : NOTHING)};
        }
        if (!use_fields) {
            throw "NO-CONTEXT", "Context must be set before validation";
        }
        list<hash<DpqlDiagnostic>> diags = DataProvider::validateDpqlExpression(text, use_fields, expressions,
            search_context ? provider_expressions : NOTHING);
        return {
            "diagnostics": diags,
        };
    }

    #! Verifies a DPQL expression end to end and dry-runs it against a sample record
    /** Combines syntactic parsing, provider-aware validation, server-side push-down
        classification, and an in-memory evaluation against a sample record so a caller
        (e.g. a design tool) can confirm a generated expression is actually executable
        for the target provider without running a real backend query.

        @param args supports:
        - \c text: (required) the DPQL expression text
        - \c fields: (optional) record-type field override; otherwise the context fields
          set with \c dpql-set-context are used
        - \c record: (optional) a sample record (hash) to evaluate the expression against;
          if not given and a provider context is set, the provider's example record is used
        - \c template_context: (optional) hash of template values used during evaluation

        @return a hash with:
        - \c success: @ref True "True" when the expression parses, has no error-severity
          diagnostics, and either evaluates locally or is fully pushed down to the provider
        - \c diagnostics: combined parse and provider-aware validation diagnostics
        - \c expression: the parsed expression (if parsing succeeded)
        - \c pushdown: when a search-context provider is set, \c {"fully_pushdownable": bool}
          indicating whether the whole expression can be executed server-side
        - \c evaluation: the dry-run result, \c {"executed": bool, "record": ..., "result": ...}
          on success or \c {"executed": False, "record": ..., "error": {...}} on failure
    */
    private hash<auto> handleEval(*hash<auto> args) {
        string text = getRequiredStringArg(args, "text");
        *hash<string, AbstractDataField> use_fields = getFieldsOverride(args) ?? fields;
        *hash<auto> template_context;
        if (exists args.template_context) {
            if (args.template_context.typeCode() != NT_HASH) {
                throw "INVALID-PARAMETER", sprintf("Parameter 'template_context' must be a hash, got %s",
                    args.template_context.type());
            }
            template_context = args.template_context;
        }

        # 1. parse, then provider-aware validation when a record type is known
        hash<DpqlParseResult> result = DataProvider::parseDpqlExpressionWithInfo(text, expressions, use_fields);
        list<hash<DpqlDiagnostic>> diags = result.diagnostics ?? ();
        if (use_fields && result.success) {
            list<hash<DpqlDiagnostic>> vdiags = validateParsedExpression(result.expression, use_fields);
            if (vdiags) {
                diags += vdiags;
            }
        }
        bool has_errors = (select diags, $1.severity == "error") ? True : False;

        hash<auto> rv = {
            "success": result.success && !has_errors,
            "diagnostics": diags,
            "expression": result.expression,
        };
        if (!result.expression) {
            return rv;
        }
        # strip the optional type so eval/push-down APIs accept the value
        hash<DataProviderExpression> exp = result.expression;

        # 2. server-side push-down classification (only meaningful in a search context):
        # the expression can be pushed down only if every operator it uses is in the
        # provider's server-supported expression set (the same basis the search-context
        # validator uses); operators outside that set would be evaluated client-side
        bool fully_pushdownable = False;
        if (search_context && exists provider_expressions) {
            hash<string, hash<DataProviderExpressionInfo>> server_exprs = provider_expressions;
            fully_pushdownable = allOperatorsServerSupported(exp, server_exprs);
            rv.pushdown = {
                "fully_pushdownable": fully_pushdownable,
            };
        }

        # 3. in-memory dry-run evaluation against a sample record
        *hash<auto> rec = args.record;
        if (!exists rec && provider && use_fields) {
            try {
                rec = provider.getExampleRecordData();
            } catch (hash<ExceptionInfo> ex) {
                if (dp_is_ended_error(ex.err)) {
                    rethrow;
                }
                # no example record available for this provider; skip the dry run
            }
        }
        if (exists rec) {
            try {
                auto eval_result = AbstractDataProvider::evalGenericExpression(rec, exp, template_context);
                rv.evaluation = {
                    "executed": True,
                    "record": rec,
                    "result": eval_result,
                };
            } catch (hash<ExceptionInfo> ex) {
                # the end of the work of the thread says nothing about the expression; a stack that is too small for the
                # nesting of the expression is an error of the expression, as in DpqlParser::isWorkEnded()
                if (ex.err != "STACK-LIMIT-EXCEEDED" && dp_is_ended_error(ex.err)) {
                    rethrow;
                }
                rv.evaluation = {
                    "executed": False,
                    "record": rec,
                    "error": {"err": ex.err, "desc": ex.desc},
                };
                # A local evaluation failure is only a real problem when the expression
                # would be evaluated client-side at runtime.  If it is fully pushed down
                # to the provider, the server executes it and the absence of a local
                # implementation is expected, not an error.
                if (!fully_pushdownable) {
                    diags += <DpqlDiagnostic>{
                        "severity": "error",
                        "code": "DPQL-E100",
                        "message": sprintf("The search condition could not be checked here: %s", ex.desc),
                        "line": 1,
                        "column": 1,
                        "end_line": 1,
                        "end_column": 1,
                    };
                    rv.diagnostics = diags;
                    rv.success = False;
                }
            }
        }

        return rv;
    }

    #! Returns @ref True "True" if every operator in the expression tree is in the
    #! provider's server-supported expression set
    private bool allOperatorsServerSupported(hash<DataProviderExpression> exp,
            hash<string, hash<DataProviderExpressionInfo>> server_expressions) {
        if (!server_expressions.hasKey(exp.exp) || !server_expressions{exp.exp}.supports_pushdown) {
            return False;
        }
        foreach auto arg in (exp.args) {
            if (arg instanceof hash<DataProviderExpression>
                    && !allOperatorsServerSupported(cast<hash<DataProviderExpression>>(arg), server_expressions)) {
                return False;
            }
        }
        return True;
    }

    private hash<auto> handleCompletions(*hash<auto> args) {
        string text = getRequiredStringArg(args, "text");
        int position = getRequiredIntArg(args, "position");
        *hash<string, AbstractDataField> use_fields = getFieldsOverride(args) ?? fields;
        if (!use_fields) {
            throw "NO-CONTEXT", "Context must be set before completion";
        }
        if (exists args.template_context && args.template_context.typeCode() != NT_HASH) {
            throw "INVALID-PARAMETER", sprintf("Parameter 'template_context' must be a hash, got %s",
                args.template_context.type());
        }
        list<hash<DpqlCompletionItem>> items = args.kind == "query"
            ? DataProvider::getDpqlQueryCompletions(text, position, use_fields, expressions, args.template_context)
            : DataProvider::getDpqlCompletionsWithSearchContext(text, position, use_fields, expressions,
                args.template_context, search_context ? provider_expressions : NOTHING);
        return {
            "completions": items,
        };
    }

    private hash<auto> handleFormat(*hash<auto> args) {
        string text = getRequiredStringArg(args, "text");
        if (args.kind == "query") {
            hash<DpqlQueryParseResult> parsed = DataProvider::parseDpqlQueryWithInfo(text, expressions);
            return {"success": parsed.success, "formatted": parsed.success
                ? DataProvider::serializeDpqlQuery(parsed.query, expressions) : text};
        }
        hash<DpqlParseResult> result = DataProvider::parseDpqlExpressionWithInfo(text, expressions);
        string formatted;
        if (result.success && result.expression) {
            formatted = DataProvider::serializeDpqlExpression(result.expression, expressions);
        } else {
            formatted = text;
        }
        return {
            "formatted": formatted,
            "success": result.success,
        };
    }

    private hash<auto> handleSerialize(*hash<auto> args) {
        if (args.kind == "query") {
            if (!exists args.query) {
                throw "MISSING-PARAMETER", "Missing 'query' parameter";
            }
            hash<DataProviderQuery> query;
            try {
                hash<auto> raw = args.query;
                foreach string key in (("where_cond", "having")) {
                    if (raw{key}.typeCode() == NT_HASH) {
                        raw{key} = DataProvider::deserializeExpressionFromJson(raw{key});
                    }
                }
                # The output expression is declared auto, so a cast alone loses field references.
                if (raw.output) {
                    for (int i = 0; i < raw.output.size(); ++i) {
                        if (exists raw.output[i].aggregate) {
                            raw.output[i].aggregate = cast<enum<DataProviderAggregate>>(raw.output[i].aggregate);
                        }
                        if (exists raw.output[i].expression) {
                            raw.output[i].expression =
                                DataProvider::deserializeExpressionArgFromJson(raw.output[i].expression);
                        } else if (raw.output[i].hasKey("expression")
                                && raw.output[i].aggregate != DataProviderAggregate::Count) {
                            # JSON null is decoded as NOTHING. Only count() omits its operand.
                            raw.output[i].expression = NULL;
                        }
                    }
                }
                query = cast<hash<DataProviderQuery>>(raw);
            } catch (hash<ExceptionInfo> ex) {
                throw "INVALID-PARAMETER", sprintf("Invalid 'query' value: %s", ex.desc);
            }
            return {"dpql": DataProvider::serializeDpqlQuery(query, expressions)};
        }
        if (!args || !args.expression) {
            throw "MISSING-PARAMETER", "Missing 'expression' parameter";
        }
        hash<DataProviderExpression> dp_exp;
        try {
            dp_exp = DataProvider::deserializeExpressionFromJson(args.expression);
        } catch (hash<ExceptionInfo> ex) {
            throw dp_is_ended_error(ex.err) ? ex.err : "INVALID-PARAMETER",
                sprintf("Invalid 'expression' value: %s", ex.desc);
        }
        string dpql = DataProvider::serializeDpqlExpression(dp_exp, expressions);
        return {
            "dpql": dpql,
        };
    }

    private hash<auto> handleSignatureHelp(*hash<auto> args) {
        string text = getRequiredStringArg(args, "text");
        int position = getRequiredIntArg(args, "position");
        *hash<DpqlSignatureHelp> help = args.kind == "query"
            ? DataProvider::getDpqlQuerySignatureHelp(text, position, expressions)
            : DataProvider::getDpqlSignatureHelp(text, position, expressions);
        if (!help) {
            return {
                "signature": NOTHING,
            };
        }
        return {
            "signature": help,
        };
    }

    private string getRequiredStringArg(*hash<auto> args, string name) {
        if (!args || !exists args{name}) {
            throw "MISSING-PARAMETER", sprintf("Missing '%s' parameter", name);
        }
        if (args{name}.typeCode() != NT_STRING) {
            throw "INVALID-PARAMETER", sprintf("Parameter '%s' must be a string", name);
        }
        return args{name};
    }

    private int getRequiredIntArg(*hash<auto> args, string name) {
        if (!args || !exists args{name}) {
            throw "MISSING-PARAMETER", sprintf("Missing '%s' parameter", name);
        }
        if (!args{name}.intp()) {
            throw "INVALID-PARAMETER", sprintf("Parameter '%s' must be an integer", name);
        }
        return args{name};
    }

    private list<hash<auto>> formatTokens(list<hash<DpqlTokenInfo>> tokens) {
        if (token_format == "dpql") {
            return tokens;
        }
        list<hash<DpqlTokenInfo>> emitted = map $1, tokens, shouldEmitToken($1);
        list<string> types = getSpanTypes(emitted);
        return map toTokenSpan($1, types[$#]), emitted;
    }

    #! Returns the span type of each token: by its token type, and for a word by where it is
    /** A word (@ref DPQL_TOK_IDENTIFIER) is typed as the parser reads it:
        - after a dot or in a key accessor (<tt>\@a[*].b</tt>, <tt>\@x{map}</tt>): \c field, as are the string and
          number keys of a key accessor (<tt>\@x{&quot;k&quot;, 2}</tt>)
        - after an operand: \c operator for \c between, \c in, \c and, \c not before \c in or \c between, and an
          infix comparison operator of the expressions (ex: \c like)
        - in a value position: \c operator for a prefix operator (ex: \c map, \c count, \c first), \c identifier for
          the name of a function call (ex: \c upr), and \c string for an unquoted value (ex: \c omq in
          <tt>\@domain == omq</tt>)

        @param tokens the tokens, without whitespace

        @return the span type of each token

        @since DataProvider 3.10.2
    */
    private list<string> getSpanTypes(list<hash<DpqlTokenInfo>> tokens) {
        hash<string, hash<DataProviderExpressionInfo>> expmap = expressions ?? DataProviderGenericExpressions;
        # the expression names by lowercase DPQL symbol, as the parser resolves a word
        hash<string, string> symbols;
        foreach hash<auto> i in (expmap.pairIterator()) {
            string sym = i.value.symbol;
            if (sym) {
                symbols{regex_subst(sym, "\\(\\)$", "").lwr()} = i.key;
            }
        }

        list<string> types = ();
        # True after a complete operand, where a word is an infix operator
        bool after_operand = False;
        # the open parentheses, brackets and braces; a brace is always a key accessor (a hash literal is one token)
        list<int> open = ();
        for (int i = 0; i < tokens.size(); ++i) {
            hash<DpqlTokenInfo> tok = tokens[i];
            string type = mapTokenType(tok.type);
            bool in_key_accessor = open && open.last() == DPQL_TOK_LBRACE;
            switch (tok.type) {
                case DPQL_TOK_IDENTIFIER: {
                    string word = tok.value.lwr();
                    *string name = symbols{word} ?? (expmap{tok.value} ? tok.value : NOTHING);
                    *hash<DpqlTokenInfo> next = tokens[i + 1];
                    if (in_key_accessor || (i && tokens[i - 1].type == DPQL_TOK_DOT)) {
                        # a member or key name
                        type = "field";
                        after_operand = True;
                    } else if (after_operand) {
                        if (word == "between" || word == "in" || word == "and"
                                || (word == "not" && next.type == DPQL_TOK_IDENTIFIER
                                    && (next.value.lwr() == "in" || next.value.lwr() == "between"))) {
                            type = "operator";
                            # "not" is followed by the operator it negates
                            after_operand = word == "not";
                        } else if (name && expmap{name}.type == DET_Operator && inlist("Comparison", expmap{name}.groups)
                                && expmap{name}.args.size() >= 2) {
                            # an infix comparison operator such as "like"
                            type = "operator";
                            after_operand = False;
                        } else {
                            after_operand = False;
                        }
                    } else if (word == DP_OP_EXISTS
                            && (next.type == DPQL_TOK_FIELD || next.type == DPQL_TOK_LPAREN)) {
                        # exists followed by its field reference, as the parser reads it
                        type = "operator";
                    } else if (DpqlPrefixOperatorSpecs{name ?? word}) {
                        # a prefix operator such as map, also with a parenthesized first argument
                        type = "operator";
                    } else if (next.type == DPQL_TOK_LPAREN) {
                        # the name of a function call
                        type = "identifier";
                    } else {
                        # an unquoted value
                        type = "string";
                        after_operand = True;
                    }
                    break;
                }

                case DPQL_TOK_STRING:
                case DPQL_TOK_NUMBER:
                    if (in_key_accessor) {
                        type = "field";
                    }
                    after_operand = True;
                    break;

                case DPQL_TOK_LPAREN:
                case DPQL_TOK_LBRACKET:
                case DPQL_TOK_LBRACE:
                    push open, tok.type;
                    after_operand = False;
                    break;

                case DPQL_TOK_RPAREN:
                case DPQL_TOK_RBRACKET:
                case DPQL_TOK_RBRACE:
                    pop open;
                    after_operand = True;
                    break;

                case DPQL_TOK_FIELD:
                case DPQL_TOK_BOOLEAN:
                case DPQL_TOK_NULL:
                case DPQL_TOK_DATE:
                case DPQL_TOK_BINARY:
                case DPQL_TOK_LIST:
                case DPQL_TOK_HASH:
                case DPQL_TOK_REGEX:
                case DPQL_TOK_TEMPLATE:
                    after_operand = True;
                    break;

                default:
                    # operators, commas, dots, the range and the wildcard are followed by a value
                    after_operand = False;
                    break;
            }
            push types, type;
        }
        return types;
    }

    private bool shouldEmitToken(hash<DpqlTokenInfo> tok) {
        if (tok.type == DPQL_TOK_WHITESPACE || tok.type == DPQL_TOK_NEWLINE || tok.type == DPQL_TOK_EOF) {
            return False;
        }
        return True;
    }

    private hash<auto> toTokenSpan(hash<DpqlTokenInfo> tok, string type) {
        return {
            "type": type,
            "start": {
                "row": tok.line - 1,
                "column": tok.column - 1,
            },
            "end": {
                "row": tok.end_line - 1,
                "column": tok.end_column - 1,
            },
            "text": tok.value,
        };
    }

    private string mapTokenType(int tok_type) {
        switch (tok_type) {
            case DPQL_TOK_FIELD: return "field";
            case DPQL_TOK_STRING: return "string";
            case DPQL_TOK_NUMBER: return "number";
            case DPQL_TOK_BOOLEAN: return "keyword";
            case DPQL_TOK_NULL: return "keyword";
            case DPQL_TOK_IDENTIFIER: return "identifier";
            case DPQL_TOK_DATE: return "constant";
            case DPQL_TOK_BINARY: return "constant";
            case DPQL_TOK_LIST: return "constant";
            case DPQL_TOK_HASH: return "constant";
            case DPQL_TOK_OP_EQ: return "operator";
            case DPQL_TOK_OP_NE: return "operator";
            case DPQL_TOK_OP_STRICT_EQ: return "operator";
            case DPQL_TOK_OP_STRICT_NE: return "operator";
            case DPQL_TOK_OP_LT: return "operator";
            case DPQL_TOK_OP_LE: return "operator";
            case DPQL_TOK_OP_GT: return "operator";
            case DPQL_TOK_OP_GE: return "operator";
            case DPQL_TOK_OP_AND: return "operator";
            case DPQL_TOK_OP_OR: return "operator";
            case DPQL_TOK_OP_NOT: return "operator";
            case DPQL_TOK_OP_REGEX: return "operator";
            case DPQL_TOK_OP_NMATCH: return "operator";
            case DPQL_TOK_OP_PLUS: return "operator";
            case DPQL_TOK_OP_MINUS: return "operator";
            case DPQL_TOK_OP_MULTIPLY: return "operator";
            case DPQL_TOK_OP_DIVIDE: return "operator";
            case DPQL_TOK_OP_MOD: return "operator";
            case DPQL_TOK_RANGE: return "operator";
            # the * of the wildcard accessors [*] and {*}
            case DPQL_TOK_WILDCARD: return "operator";
            case DPQL_TOK_REGEX: return "string";
            case DPQL_TOK_LPAREN: return "punctuation";
            case DPQL_TOK_RPAREN: return "punctuation";
            case DPQL_TOK_COMMA: return "punctuation";
            case DPQL_TOK_LBRACKET: return "punctuation";
            case DPQL_TOK_RBRACKET: return "punctuation";
            case DPQL_TOK_LBRACE: return "punctuation";
            case DPQL_TOK_RBRACE: return "punctuation";
            case DPQL_TOK_DOT: return "punctuation";
            case DPQL_TOK_TEMPLATE: return "variable";
            case DPQL_TOK_ERROR: return "error";
        }
        return "identifier";
    }

    private auto formatFields(*hash<string, AbstractDataField> field_map) {
        if (field_format == "list") {
            return getFieldInfoList(field_map);
        }
        return getFieldInfoMap(field_map);
    }

    private *hash<string, AbstractDataField> getFieldsOverride(*hash<auto> args) {
        if (!args || !args.fields) {
            return NOTHING;
        }
        if (args.fields.typeCode() != NT_HASH) {
            throw "INVALID-PARAMETER", "Parameter 'fields' must be a hash";
        }
        if (args.fields.values()) {
            auto first = args.fields.values()[0];
            if (first instanceof AbstractDataField) {
                return cast<hash<string, AbstractDataField>>(args.fields);
            }
        }
        return convertToDataFields(args.fields);
    }

    private hash<string, AbstractDataField> convertToDataFields(hash<auto> fields_info) {
        hash<string, AbstractDataField> result;
        foreach string name in (keys fields_info) {
            hash<auto> info = fields_info{name};
            AbstractDataProviderType type = DpqlActionSession::getOverrideType(name,
                info.type ?? info."type.name" ?? "any");
            result{name} = new QoreDataField(name, info.desc ?? info.short_desc, type);
        }
        return result;
    }

    #! Returns the type of a field that the caller describes
    /** @param name the name of the field
        @param type the description or the name of the type

        @throw TYPE-ARG-ERROR the description is shortened, and it has no path of a registered type
    */
    private:internal static AbstractDataProviderType getOverrideType(string name, auto type) {
        try {
            return Priv::get_data_type(type);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "TYPE-ARG-ERROR" || type.typeCode() != NT_HASH || !type.shortened) {
                rethrow;
            }
            rethrow ex.err, sprintf("the type of field %s cannot be made from its description in \"fields\", which is "
                "shortened; leave the field out of \"fields\", or set the context with the provider and do not give "
                "\"fields\"", AbstractDataProvider::getErrorName(name));
        }
    }

    #! Returns the description of a field, with a shortened description of a type that needs too many descriptions
    /** @param field the field
        @param left the number of type descriptions that can still be made for the answer; those made for the field are
        taken off, also if its type is shortened.  The field can have half of them, so that a large type leaves some for
        the fields after it, and always one, so that a type that refers to no other type is described completely
    */
    private:internal static hash<DataFieldInfo> getFieldInfo(AbstractDataField field, reference<int> left) {
        int allowed = max(left / 2, 1);
        *int outer = Priv::ileft;
        Priv::ileft = allowed;
        on_exit {
            # negative if a description was refused
            left -= allowed - max(Priv::ileft, 0);
            Priv::ileft = outer;
        }
        try {
            return field.getInfo();
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != Priv::TypeInfoLimitError) {
                rethrow;
            }
        }
        return field.getLocalInfo() + <DataFieldInfo>{
            "type": Priv::get_shortened_info(field.getType()),
        };
    }

    #! Returns the description of a field; an error, except the denial of a sandbox or policy, names the field
    private static hash<auto> getNamedFieldInfo(string name, AbstractDataField field, reference<int> left) {
        try {
            return DpqlActionSession::getFieldInfo(field, \left);
        } catch (hash<ExceptionInfo> ex) {
            if (!dp_is_sandbox_denial_error(ex.err)) {
                *string desc = DpqlActionSession::getFieldErrorText(ex.desc, name);
                if (desc) {
                    rethrow ex.err, desc, ex.arg;
                }
            }
            rethrow;
        }
    }

    #! Returns the description of an error as text with the name of the field
    /** @param desc the description of the error, which is not always a string
        @param name the name of the field

        @return the text, or @ref nothing if the description cannot be written as valid text
    */
    private static *string getFieldErrorText(auto desc, string name) {
        return Priv::get_error_text(desc, "field " + AbstractDataProvider::getErrorName(name),
            "the field cannot be described");
    }

    private list<hash<auto>> getFieldInfoList(*hash<string, AbstractDataField> field_map) {
        if (!field_map) {
            return ();
        }

        list<hash<auto>> info = ();
        int left = MaxAnswerTypes;
        foreach hash<auto> i in (field_map.pairIterator()) {
            info += getNamedFieldInfo(i.key, i.value, \left);
        }
        return info;
    }

    private hash<string, hash<auto>> getFieldInfoMap(*hash<string, AbstractDataField> field_map) {
        if (!field_map) {
            return {};
        }
        hash<string, hash<auto>> info = {};
        int left = MaxAnswerTypes;
        foreach hash<auto> i in (field_map.pairIterator()) {
            info{i.key} = getNamedFieldInfo(i.key, i.value, \left);
        }
        return info;
    }

    #! Returns expression info with type names instead of objects
    private *hash<auto> getExpressionInfo(*hash<string, hash<DataProviderExpressionInfo>> exp_map) {
        if (!exp_map) {
            return;
        }
        hash<auto> info = {"expressions": exp_map};
        return DataProvider::getInfoAsData(info).expressions;
    }

    #! Parses a provider spec and returns a data provider
    private AbstractDataProvider getProviderFromSpec(string spec, *string subtype) {
        # the brackets are checked before anything is taken out of the spec: the errors below give the name, which
        # must hold no text of the options (qore#9695)
        if (exists (*string bad = dp_option_string_bracket_error(spec))) {
            throw "CONTEXT-ERROR", sprintf("the option string of %s cannot be parsed: it must be one option string in "
                "balanced curly brackets after the name, followed by nothing or a \"/\" path whose only curly "
                "brackets are path parameters such as \"{id}\" (ex: \"swagger{schema=pets.json}/pets/{id}/get\")",
                bad.val() ? sprintf("data provider %y", bad) : "a data provider");
        }
        # the option string, if any, with its brackets; a "{" after the first "/" starts a path parameter
        hash<auto> split = dp_split_option_string(spec);
        string name = split.name;
        *string dp_opts = split.opts;

        if (name =~ /^@/) {
            splice name, 0, 1;
            name =~ s/\/+$//;
            list<string> path = name.split("/");
            if (path.size() < 2) {
                # the name without its options, which can hold a secret (qore#9695)
                throw "CONTEXT-ERROR", sprintf("app action %y is incomplete; expecting @app/action", "@" + name);
            }
            return getProviderForAppAction(path[0], path[1], dp_opts);
        }

        list<string> path = name.split("/");
        AbstractDataProvider prov = getProvider((shift path) + (dp_opts ?? ""), subtype);
        map prov = prov.getChildProviderEx($1), path;
        return prov;
    }

    #! Returns a data provider for an app action spec
    private AbstractDataProvider getProviderForAppAction(string app_name, string action_name, *string opts) {
        *hash<string, hash<DataProviderActionInfo>> actions = DataProviderActionCatalog::getActionHash(app_name);
        *hash<DataProviderActionInfo> action = actions{action_name};
        bool sandbox_discovery_skipped = False;
        if (!action) {
            # when no provider index is configured and no sandbox governs the caller, load the known factory modules
            # for the session's code (also if it is restricted by parse options without a sandbox; qore#6337,
            # qore#8930); sandboxed callers never trigger bulk factory discovery on a miss (qore#9002)
            if (DataProviderModuleLoader::loadKnownFactoriesIfNoIndex()) {
                actions = DataProviderActionCatalog::getActionHash(app_name);
                action = actions{action_name};
            } else if (!DataProviderModuleLoader::hasProviderIndexDir()) {
                sandbox_discovery_skipped = True;
            }
        }
        if (!actions) {
            if (sandbox_discovery_skipped) {
                throw "CONTEXT-ERROR", sprintf("Application %y is unknown: its module is not loaded and "
                    "sandboxed code does not load data provider modules on demand without a configured provider "
                    "index", app_name);
            }
            throw "CONTEXT-ERROR", sprintf("Application %y is unknown", app_name);
        }
        if (!action) {
            throw "CONTEXT-ERROR", sprintf("Application %y does not provide action %y", app_name, action_name);
        }
        *hash<auto> options;
        if (opts) {
            # literal values and inline data only: an option string of DPQL text runs no %EVAL= and reads no file or
            # URL of a placeholder; the error shows the fixed text of a LITERAL-VALUE-ERROR only, as any other error
            # of the parser can quote the option string, which can hold a secret (qore#9695)
            auto parsed;
            try {
                parsed = parse_to_qore_literal_value(opts);
            } catch (hash<ExceptionInfo> ex) {
                throw dp_is_ended_error(ex.err) ? ex.err : "PARSE-ERROR", sprintf(
                    "the option string for @%s/%s cannot be parsed%s", app_name, action_name,
                    ex.err == "LITERAL-VALUE-ERROR" ? ": " + ex.desc : "");
            }
            # checked before the value is assigned to the hash
            if (exists parsed && parsed.typeCode() != NT_HASH) {
                throw "CONTEXT-ERROR", sprintf("option string for @%s/%s does not parse to type \"hash\"; got "
                    "type %y instead", app_name, action_name, parsed.type());
            }
            options = parsed;
        }
        if (!options) {
            options = {};
        }
        hash<DataProviderAppInfo> app = DataProviderActionCatalog::getAppEx(app_name);

        string connection;
        object conn;
        if (app.scheme.val()) {
            connection = options.connection;
            if (!connection) {
                throw "CONTEXT-ERROR", sprintf("app %y action %y: missing required option %y", app.name,
                    action.action, "connection");
            }
            remove options.connection;
            try {
                loadConnectionProvider();
                conn = resolveConnection(connection);
            } catch (hash<ExceptionInfo> ex) {
                if (DpqlActionSession::isSandboxDenialError(ex.err) || dp_is_ended_error(ex.err)) {
                    rethrow;
                }
                rethrow "CONTEXT-ERROR", sprintf("unable to resolve connection %y: %s: %s", connection, ex.err,
                    ex.desc);
            }
            hash<auto> scheme_info;
            try {
                scheme_info = resolveConnectionScheme(app.scheme);
            } catch (hash<ExceptionInfo> ex) {
                if (DpqlActionSession::isSandboxDenialError(ex.err) || dp_is_ended_error(ex.err)) {
                    rethrow;
                }
                rethrow "CONTEXT-ERROR", sprintf("ConnectionProvider module is required for scheme %y: %s: %s",
                    app.scheme, ex.err, ex.desc);
            }
            if (!scheme_info.schemes{string scheme = conn.getType()}) {
                throw "CONTEXT-ERROR", sprintf("app %y action %y: connection %y has scheme %y; expecting %y",
                    app.name, action.action, connection, scheme, keys scheme_info.schemes);
            }
            if (!conn.hasDataProvider()) {
                throw "CONTEXT-ERROR", sprintf("connection %y has no data provider but should be valid for "
                    "app %y action %y", connection, app.name, action.action);
            }
        }

        foreach hash<auto> i in (action.path_vars.pairIterator()) {
            if (!options{i.key}.val()) {
                throw "CONTEXT-ERROR", sprintf("app %y action %y: required option %y is missing in \"options\"",
                    app.name, action.action, i.key);
            }
        }

        AbstractDataProvider prov;
        try {
            if (conn) {
                prov = conn.getDataProvider(action.subtype);
            } else if (action.cls) {
                prov = DataProviderActionCatalog::getDataProviderForAction(action, \options);
            }

            DataProviderDataContextHelper dch(options);
            foreach string seg in (action.path[1..].split("/")) {
                if (*string var = (seg =~ x/^\{([^\}]+)\}$/)[0]) {
                    seg = remove options{var};
                }
                prov = prov.getChildProviderEx(seg);
            }
        } catch (hash<ExceptionInfo> ex) {
            if (DpqlActionSession::isSandboxDenialError(ex.err) || dp_is_ended_error(ex.err)) {
                rethrow;
            }
            rethrow "CONTEXT-ERROR", sprintf("error acquiring data provider for app %y action: %y: %s: %s", app.name,
                action.action, ex.err, ex.desc);
        }
        return prov;
    }

    #! Loads the ConnectionProvider module for the resolution of the connection and its scheme of an app action
    /** This module cannot import ConnectionProvider, which imports it, so the connection and its scheme are resolved
        with the functions of ConnectionProvider, which is loaded here if nothing loaded it before (qore#8620).  It
        is loaded with DataProviderModuleLoader::loadModule(), which works for code that is restricted from loading
        modules itself (qore#6337); a sandbox denial of the load is raised unchanged by the callers, as any other
        denial (qore#8594)

        @throw any exception raised by loading the module
    */
    private loadConnectionProvider() {
        DataProviderModuleLoader::loadModule("ConnectionProvider");
    }

    #! Resolves a connection object by name for app-action context resolution
    /** @note Internal test/subclass seam (not part of the public API); overridden in unit tests to exercise
        the connection-resolution catch guard without requiring a live connection registry.
    */
    private object resolveConnection(string connection) {
        return call_function("get_connection", connection);
    }

    #! Resolves connection scheme metadata by scheme name for app-action context resolution
    /** @note Internal test/subclass seam (not part of the public API); overridden in unit tests to exercise
        the scheme-resolution catch guard without requiring a registered connection scheme.
    */
    private hash<auto> resolveConnectionScheme(string scheme) {
        return call_static_method("ConnectionSchemeCache", "getSchemeEx", scheme);
    }

    #! Returns @ref True "True" if \a err is a typed sandbox or security policy denial exception code (qore#8594)
    /** Takes \c auto because \c hash<ExceptionInfo>.err is \c auto; a \c string parameter would raise
        \c RUNTIME-TYPE-ERROR if a provider throws a non-string error value.  Returning @ref False "False" for
        non-string values also avoids implicit string conversion on lookup/regex matching.
    */
    private static bool isSandboxDenialError(auto err) {
        return dp_is_sandbox_denial_error(err);
    }

    #! Returns a data provider for a connection or factory string
    private AbstractDataProvider getProvider(string name, *string subtype) {
        if (name =~ /{([^}]*)}/) {
            return DataProvider::getFactoryObjectFromStringUseEnv(name);
        }

        *AbstractDataProvider dp = DataProvider::tryLoadProviderForConnectionFromEnv(name, subtype, logger);
        if (dp) {
            return dp;
        }

        throw "CONTEXT-ERROR", sprintf("no connection or datasource connection %y exists in any known data provider",
            name);
    }

    #! Returns record type based on the requested record type
    private *hash<string, AbstractDataField> getRecordType(AbstractDataProvider prov, string rtype,
            *hash<auto> options, *hash<auto> record_options) {
        switch (rtype) {
            case "record":
                if (options || record_options) {
                    return prov.getRecordTypeWithOptions(options, record_options);
                }
                return prov.getRecordType(NOTHING);

            case "create":
                if (options || record_options) {
                    return prov.getCreateRecordTypeWithOptions(options, record_options);
                }
                return prov.getCreateRecordType(NOTHING);

            case "update":
                if (options || record_options) {
                    return prov.getUpdateRecordTypeWithOptions(options, record_options);
                }
                return prov.getUpdateRecordType(NOTHING);
        }

        return prov.getRecordType(NOTHING);
    }
}

} # namespace DataProvider
