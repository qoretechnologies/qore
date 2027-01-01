#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# The check of ActionRequestFields.qtest for the applications of the given modules
#
# usage: ActionRequestFieldsCheck.q MODULE...
#
# Prints one line of JSON for each application that the modules register:
# - "actions": the names of all actions
# - "checked": the number of actions whose form was compared with their data provider and fits it
# - "without": the actions whose form has fields for a request type without fields, or without a request type
# - "no_input": the actions whose data provider has no request type, and whose form has no fields for a request
# - "dynamic": the actions whose form is given by the data provider itself, so that there is nothing to compare
# - "differences": the actions whose data provider does not fit the options of the form: action -> texts
#   (or that require an option of a group, of which only one has to be given)
# - "errors": the errors of the actions whose data provider cannot be created: error -> actions
# - "protocol": the protocol that a connection of the application uses; none for an application without connections, or
#   if the connection cannot be created
#
# Every action is checked: requests, searches, and triggers.  The data provider of an action is created as an
# application does it: from a connection of the type that the application is registered with, or from the class of the
# action, and then along the path of the action.  The connection has invented options and the address of this host, or
# the application's own address if its data provider accepts no other (see Hosts).  The code that creates it runs with
# a sandbox that denies the network connections of Qore's own APIs, so that a provider that connects to a service by
# itself fails and is reported with this error.
#
# The values of the form of a trigger are the context of the thread that creates its data provider and starts it: each
# option is given two values, and a trigger whose data provider is the same with both ignores the option.

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%requires DataProvider
%requires ConnectionProvider
%requires json
%requires RestSchemaActions
%requires reflection

%exec-class ActionRequestFieldsCheck

class ActionRequestFieldsCheck {
    public {
        #! Sets of credential options that schemes need without declaring them as required
        /** The first set that a data provider can be created with is used for all actions of an application.  A client
            for AWS can be created without its key; its first use fails then.
        */
        const CredentialOptions = (
            ("aws_keyid", "aws_secret", "aws_region"),
            ("token", "apikey", "api_key"),
            ("oauth2_client_id", "oauth2_client_secret"),
        );

        #! An address where nothing answers
        const NoServer = "127.0.0.1:1";

        #! The value of a required option without an example
        /** It is the path of a file for some actions, and must not depend on the current directory: "test", for example,
            exists in the root of the repository
        */
        const NoValue = "/no-such-directory/no-such-file";

        #! The hosts of schemes whose data providers accept no other host
        /** Nothing is sent to them: the data providers make no request when they are created, and the sandbox denies
            all connections
        */
        const Hosts = {
            "assemblyai": "api.assemblyai.com",
            "bfl": "api.bfl.ai",
        };

        #! Values for options of triggers that accept only some values without giving a list of them
        /** A refused value would hide the effect of all other options of the trigger
        */
        const TriggerValues = {
            "FTP": {
                # the encoding must be known, and the directory must exist
                "ftp-file-event": {
                    "encoding": ("utf-8", "iso-8859-1"),
                    "local_dir": ("/tmp", "/var/tmp"),
                    "sort_type": ("name", "date"),
                },
            },
            "Filesystem": {
                "file-received": {"sort_type": ("name", "date")},
            },
        };

        #! The logins of schemes that take them from the address
        const Logins = {
            "imap": "test:test@",
        };

        #! How often a trigger is described again to find out if an option has an effect
        const DescriptionRounds = 3;

        #! Applications whose triggers are started, with a stand-in for the webhooks of an application
        /** The triggers of the others are only created, as their start begins to ask the service.  These read their
            form when they start, or say then that they cannot be used
        */
        const StartedTriggers = {
            "A2A": True,
            "JotForm": True,
            "Mailgun": True,
            "ShipStation": True,
        };

        #! The attributes of a data provider for the actions with records and messages
        const RecordAttributes = {
            DPAT_CREATE: "supports_create",
            DPAT_DELETE: "supports_delete",
            DPAT_SEND_MESSAGE: "supports_messages",
            DPAT_UPDATE: "supports_update",
            DPAT_UPSERT: "supports_upsert",
        };

        #! Options that data providers need for a host of one's own although they are not required
        const HostOptions = {
            "platform_url": True,
        };
    }

    private {
        #! the program whose sandbox denies all connections
        Program locked;
    }

    constructor() {
        SandboxManager sandbox();
        sandbox.setEnforcementLevel(QSEL_CODE_SAFETY);
        sandbox.setFilesystemDefaultPolicy(True);
        sandbox.setUncontrolledApiPolicy(True);
        sandbox.setNetworkDefaultPolicy(False);
        locked = new Program(PO_NEW_STYLE);
        locked.setSandboxManager(sandbox);

        # nothing is checked without the lock
        try {
            SandboxManager::callGoverned(\ActionRequestFieldsCheck::connectTest(), locked);
            throw "CHECK-ERROR", "the network lock does not work";
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "NETWORK-ACCESS-DENIED") {
                rethrow;
            }
        }

        # a trigger that is started registers its webhook with the service, which is denied
        DataProviderWebhook::registerWebhookApis(
            hash<auto> sub (hash<auto> config) { return {"url": "https://hooks.example.invalid/1", "ctx": 1}; },
            sub (hash<auto> info) {}
        );

        hash<string, bool> done = map {$1.name: True}, DataProviderActionCatalog::getAllApps() ?? ();
        # REST connections load this module when their data provider is made; a module that is loaded under the lock has
        # its restrictions, and the action of this module could not be checked
        load_module("RestClientDataProvider");
        foreach string mod in (ARGV) {
            load_module(mod);
            foreach hash<DataProviderAppInfo> app in (DataProviderActionCatalog::getAllApps() ?? ()) {
                if (!done{app.name}) {
                    done{app.name} = True;
                    checkApp(app);
                }
            }
        }
    }

    #! Tries to connect to a port of this host
    private static connectTest() {
        Socket sock();
        sock.connect(NoServer, 1s);
    }

    #! Checks all actions of an application
    private checkApp(hash<DataProviderAppInfo> app) {
        list<string> credentials = ();
        if (app.scheme) {
            credentials = SandboxManager::callGoverned(\ActionRequestFieldsCheck::findCredentials(), locked,
                app.scheme);
        }
        *string protocol;
        if (app.scheme) {
            try {
                protocol = SandboxManager::callGoverned(\ActionRequestFieldsCheck::getProtocol(), locked,
                    (app.scheme, credentials));
            } catch (hash<ExceptionInfo> ex) {
                # the actions are reported with the error
            }
        }
        int checked = 0;
        list<string> actions = ();
        list<string> without = ();
        list<string> no_input = ();
        list<string> dynamic = ();
        hash<string, list<string>> differences = {};
        hash<string, list<string>> errors = {};
        foreach hash<DataProviderActionInfo> action in (DataProviderActionCatalog::getActions(app.name) ?? ()) {
            # a pipeline processor has no data provider of a connection
            if (action.action_code == DPAT_PIPELINE_PROCESSOR) {
                continue;
            }
            actions += action.action;
            try {
                hash<auto> result = SandboxManager::callGoverned(\ActionRequestFieldsCheck::checkAction(), locked,
                    (app, action, credentials));
                if (result.trigger) {
                    result = {"differences": getTriggerDifferences(app, action, credentials)};
                }
                list<string> grouped = getGroupDifferences(action);
                if (grouped) {
                    differences{action.action} = (result.differences ?? ()) + grouped;
                } else if (result.without) {
                    without += action.action;
                } else if (result.no_input) {
                    no_input += action.action;
                } else if (result.dynamic) {
                    dynamic += action.action;
                } else if (result.differences) {
                    differences{action.action} = result.differences;
                } else {
                    ++checked;
                }
            } catch (hash<ExceptionInfo> ex) {
                errors{ex.err} += (action.action,);
            }
        }
        printf("%s\n", make_json({
            "app": app.name,
            "actions": actions,
            "checked": checked,
            "without": without,
            "no_input": no_input,
            "dynamic": dynamic,
            "differences": differences,
            "errors": errors,
            "protocol": protocol,
        }));
    }

    #! Returns the options of the form that are a part of the request
    /** The options in the path and for the constructor are none, and the option "data" is the whole request of a type
        without fields
    */
    private static list<string> getRequestOptions(hash<DataProviderActionInfo> action) {
        hash<string, bool> path_options = map {$1: True}, (action.path =~ x/\{([^\}]+)\}/g) ?? ();
        return map $1.key, action.options.pairIterator(),
            !path_options{$1.key} && $1.value.loc != "constructor" && $1.key != "data";
    }

    #! Returns the options of the form that the request type refuses, and the fields that it requires without an option
    private static list<string> getDifferences(hash<DataProviderActionInfo> action, AbstractDataProviderType type) {
        list<string> rv = ();
        hash<string, AbstractDataField> fields = type.getFields();
        # a request type that depends on the value of an option is the one for no value here
        if (!action.data_dependent_options && type instanceof HashDataType
            && !cast<HashDataType>(type).getDefaultOtherFieldType()) {
            rv += map "refuses " + $1, getRequestOptions(action), !fields{$1};
        }
        rv += map "requires " + $1.key, fields.pairIterator(), !action.options{$1.key}
            && ($1.value.isMandatory() || $1.value.getAttributes().required) && !exists $1.value.getDefaultValue();
        return rv;
    }

    #! Returns the options of the form that are required and belong to a group, of which only one has to be given
    private static list<string> getGroupDifferences(hash<DataProviderActionInfo> action) {
        return map "requires in a group " + $1.key, action.options.pairIterator(),
            $1.value.required && $1.value.required_groups;
    }

    #! Returns the options of the form that a search refuses, and the search options that it requires without an option
    /** An application gives all options of the form to the search as search options: none is a condition.  The form of
        an action without options has the search options that the application is registered with; if it depends on the
        values, the data provider adds its own
    */
    private static list<string> getSearchDifferences(hash<DataProviderActionInfo> action,
            *hash<string, hash<DataProviderOptionInfo>> search_options) {
        *hash<auto> form = action.options ?? action.data_provider_info.search_options;
        list<string> rv = map "refuses " + $1, (action.options ? getRequestOptions(action) : keys form) ?? (),
            !search_options{$1};
        rv += map "condition " + $1.key, action.options.pairIterator(), $1.value.loc == "where";
        rv += map "requires " + $1.key, search_options.pairIterator(), $1.value.required && !form{$1.key}
            && !exists $1.value.default_value && (action.options || !action.data_dependent_options);
        return rv;
    }

    #! Returns the options of the form that the records or messages of the data provider refuse
    /** A form with a choice of tables offers all tables of the application: one of them must have the operation
    */
    private static hash<auto> getRecordResult(hash<DataProviderAppInfo> app, hash<DataProviderActionInfo> action,
            list<string> credentials, AbstractDataProvider prov) {
        hash<auto> info = prov.getInfo();
        string attribute = RecordAttributes{action.action_code};
        if (!info{attribute}) {
            bool found;
            if (*string parent = (action.path =~ x/^(.*)\/\{[^\}]+\}$/)[0]) {
                AbstractDataProvider tables = getProvider(app,
                    cast<hash<DataProviderActionInfo>>(action + {"path": parent.val() ? parent : "/"}), credentials);
                foreach string table in (tables.getChildProviderNames() ?? ()) {
                    prov = tables.getChildProviderEx(table);
                    info = prov.getInfo();
                    if (info{attribute}) {
                        found = True;
                        break;
                    }
                }
            }
            if (!found) {
                return {"differences": (attribute + " is not set",)};
            }
        }
        list<string> options = getRequestOptions(action);
        if (!options) {
            # the form has the fields that the data provider gives, or only options of the data provider itself
            return action.data_dependent_options ? {"dynamic": True} : {};
        }
        hash<string, bool> names = {};
        if (action.action_code == DPAT_SEND_MESSAGE) {
            foreach hash<auto> i in (prov.getMessageTypes().pairIterator()) {
                names += map {$1: True}, keys i.value.type.getFields();
            }
        } else {
            names = map {$1: True}, keys (prov.getRecordType() ?? {});
            names += map {$1: True}, keys (info.create_options ?? {});
            names += map {$1: True}, keys (info.upsert_options ?? {});
            names += map {$1: True}, keys (info.search_options ?? {});
        }
        return {"differences": (map "refuses " + $1, options, !names{$1}) ?? ()};
    }

    #! Returns two values for an option of a trigger
    private static list<auto> getTriggerValues(string name, hash<ActionOptionInfo> option) {
        if (option.allowed_values.size() > 1) {
            return (option.allowed_values[0].value, option.allowed_values[1].value);
        }
        *softlist<auto> types = option.type;
        int code = types[0] instanceof AbstractDataProviderType
            ? cast<AbstractDataProviderType>(types[0]).getBaseTypeCode() : NT_STRING;
        switch (code) {
            case NT_INT: return (1000003, 1000033);
            case NT_FLOAT: return (1000003.5, 1000033.5);
            case NT_NUMBER: return (1000003.5n, 1000033.5n);
            case NT_BOOLEAN: return (True, False);
            case NT_DATE: return (2031-07-19Z, 2032-08-20Z);
            case NT_LIST: return (("first-value",), ("second-value",));
            case NT_HASH: return ({"first-value": "x"}, {"second-value": "x"});
        }
        return ("first-value", "second-value");
    }

    #! Returns two values for each option in the form of a trigger, except those in its path
    private static hash<string, list<auto>> getFormValues(hash<DataProviderAppInfo> app,
            hash<DataProviderActionInfo> action) {
        list<string> path_options = (action.path =~ x/\{([^\}]+)\}/g) ?? ();
        hash<string, list<auto>> rv = {};
        foreach hash<auto> i in (action.options.pairIterator()) {
            if (!inlist(i.key, path_options)) {
                rv{i.key} = TriggerValues{app.name}{action.action}{i.key} ?? getTriggerValues(i.key, i.value);
            }
        }
        return rv;
    }

    #! Creates the data provider of a trigger with the values of its form, and starts it if it is one of StartedTriggers
    private static AbstractDataProvider getTrigger(hash<DataProviderAppInfo> app, hash<DataProviderActionInfo> action,
            list<string> credentials, hash<auto> values) {
        DataProviderDataContextHelper dch(values);
        AbstractDataProvider prov = getProvider(app, action, credentials, values);
        if (StartedTriggers{app.name} && prov instanceof DelayedObservable) {
            try {
                cast<DelayedObservable>(prov).observersReady();
            } catch (hash<ExceptionInfo> ex) {
                # the request to the service is denied
                if (ex.err != "NETWORK-ACCESS-DENIED") {
                    rethrow;
                }
            }
        }
        return prov;
    }

    #! Returns a description of the data provider of a trigger with all its members, line by line
    /** The members are read without the sandbox, which hides them.  An error describes a trigger, too: the text says
        which value is refused.

        So the check shows that the value of an option reaches the data provider, not that the trigger uses it for
        the right thing; the test of the module has to show this
    */
    private hash<string, bool> describeTrigger(hash<DataProviderAppInfo> app, hash<DataProviderActionInfo> action,
            list<string> credentials, hash<auto> values) {
        string text;
        try {
            object prov = SandboxManager::callGoverned(\ActionRequestFieldsCheck::getTrigger(), locked,
                (app, action, credentials, values));
            # without the addresses of the objects in memory, which are used again for others
            text = regex_subst(sprintf("%N", prov), "0x[0-9a-f]+", "", RE_Global);
        } catch (hash<ExceptionInfo> ex) {
            text = sprintf("%s: %s", ex.err, ex.desc);
        }
        return map {$1: True}, text.split("\n");
    }

    #! Returns the options of the form that the trigger ignores
    /** The data provider of the trigger is described with another value of one option, and then again with the first
        values and with the other value, several times: only a line that each description with the first values has and
        no other one is an effect of the option, not a line with a time or a random value, for example

        @throw any error of the trigger for all values, ex: the trigger cannot be used
    */
    private list<string> getTriggerDifferences(hash<DataProviderAppInfo> app, hash<DataProviderActionInfo> action,
            list<string> credentials) {
        hash<string, list<auto>> values = getFormValues(app, action);
        hash<auto> form = {};
        map form{$1.key} = $1.value[0], values.pairIterator();
        hash<string, bool> description = describeTrigger(app, action, credentials, form);
        list<string> rv = ();
        foreach string name in (keys values) {
            list<string> effect = keys description;
            for (int i = 0; effect && i < DescriptionRounds; ++i) {
                hash<string, bool> other = describeTrigger(app, action, credentials, form + {name: values{name}[1]});
                effect = (map $1, effect, !other{$1}) ?? ();
                if (effect) {
                    hash<string, bool> again = describeTrigger(app, action, credentials, form);
                    effect = (map $1, effect, again{$1}) ?? ();
                    description = map {$1: True}, keys description, again{$1};
                }
            }
            if (!effect) {
                rv += "ignores " + name;
            }
        }
        if (rv.size() == values.size()) {
            # the error of a trigger that cannot be used with any value, if there is one
            SandboxManager::callGoverned(\ActionRequestFieldsCheck::getTrigger(), locked,
                (app, action, credentials, form));
        }
        return rv;
    }

    #! Creates the data provider of the action and compares it with the form
    /** @return a hash with the differences, if any ("differences"), or with True as the value of "without" for a form
        with fields for a request type that has none, of "no_input" for a request without input, of "dynamic" for a
        form that the data provider gives, or of "trigger" for a trigger whose options have to be checked
    */
    private static hash<auto> checkAction(hash<DataProviderAppInfo> app, hash<DataProviderActionInfo> action,
            list<string> credentials) {
        # a trigger may need the values of its form
        hash<auto> form = {};
        if (action.action_code == DPAT_EVENT) {
            map form{$1.key} = $1.value[0], getFormValues(app, action).pairIterator();
        }
        DataProviderDataContextHelper dch(form);
        *RestSchemaActionSet manifest;
        list<string> connection = ();
        AbstractDataProvider prov = getProvider(app, action, credentials, form, \connection, \manifest);
        switch (action.action_code) {
            case DPAT_API: {
                if (!prov.supportsRequest()) {
                    return {"differences": ("no requests",)};
                }
                *AbstractDataProviderType type = prov.getRequestTypeWithOptions();
                if (!type) {
                    # an application gives such a request only the option "data"
                    return getRequestOptions(action) ? {"without": True} : {"no_input": True};
                }
                if (type.getFields()) {
                    # an application makes the form from the request type if the action declares no options, so there
                    # is nothing to compare; an action with an empty list of options has a form without fields, unless
                    # the application asks the data provider for them
                    return action.options || (action.hasKey("options") && !action.data_dependent_options)
                        ? {"differences": getDifferences(action, type)} : {};
                }
                return getRequestOptions(action) ? {"without": True} : {};
            }

            case DPAT_FIND:
            case DPAT_FIND_SINGLE:
                return {"differences": getSearchDifferences(action, prov.getInfo().search_options)};

            case DPAT_EVENT:
                if (!prov.supportsObservable()) {
                    return {"differences": ("no events",)};
                }
                list<string> differences = getEventDifferences(app, action, prov, connection, manifest);
                if (differences) {
                    return {"differences": differences};
                }
                # the options of a trigger that is a request as well are the request
                if (prov.supportsRequest() && (*AbstractDataProviderType type = prov.getRequestTypeWithOptions())) {
                    return {"differences": getDifferences(action, type)};
                }
                return {"trigger": True};
        }
        return getRecordResult(app, action, credentials, prov);
    }

    #! Checks the other direction as well: the form must offer each option of the event, even an optional one
    private static list<string> getEventDifferences(hash<DataProviderAppInfo> app, hash<DataProviderActionInfo> action,
            AbstractDataProvider prov, list<string> connection, *RestSchemaActionSet manifest) {
        list<string> rv = ();
        *hash<string, bool> supported = prov.getSupportedReferenceData();
        foreach hash<auto> field in (action.options.pairIterator()) {
            if (*string name = field.value.ref_data) {
                if (!supported{name}) {
                    rv += sprintf("missing reference data %s for event option %s", name, field.key);
                }
                if (manifest && (*hash<RestSchemaReferenceDataInfo> rd = manifest.getReferenceDataDecl(name))) {
                    *ClassConstant aliases = Class::getClass(prov).tryGetConstant("ReferenceDataOptionMap");
                    *hash<auto> names = aliases ? aliases.getValue() : NOTHING;
                    foreach hash<auto> arg in (rd.options_from.pairIterator()) {
                        string option = names{arg.value} ?? arg.value;
                        if (!action.options.hasKey(option)) {
                            rv += sprintf("reference data %s needs missing option %s", name, option);
                        }
                    }
                }
            }
        }
        foreach hash<auto> i in ((prov.getInfo().constructor_options - connection).pairIterator()) {
            # The parent selects the event type from the path.
            if (i.key == "event_type" && ((app.name == "Linear" && action.action =~ /^issue-(created|updated)$/)
                    || (app.name == "Wave" && action.action == "invoice-created"))) {
                continue;
            }
            # Mailgun's action names the override of the connection's domain api_domain.
            bool domain = app.name == "Mailgun" && i.key == "domain";
            string name = domain ? "api_domain" : i.key;
            if (!action.options.hasKey(name)) {
                rv += "missing event option " + name;
                continue;
            }
            hash<ActionOptionInfo> option = action.options{name};
            # These providers also construct a template without a bucket or form. Starting the watch needs it.
            bool form_id = (app.name == "JotForm" && name == "formID")
                || (app.name == "Tally" && name == "form_id");
            bool required = domain || form_id || (app.name == "AmazonS3" && name == "bucket") || i.value.required;
            if (option.required != required) {
                rv += "wrong required flag for event option " + name;
            }
            # The forms take a non-null form ID or domain. Tally offers strict values for its soft options.
            string expected = i.value.type[0].getName();
            if ((domain || form_id) && expected == "*string") {
                expected = "string";
            } else if (app.name == "Tally" && (name == "include_partial" || name == "poll_interval")) {
                expected =~ s/soft//;
            }
            if (option.type.getName() != expected) {
                rv += sprintf("event option %s has type %s, expected %s", name, option.type.getName(), expected);
            }
        }
        return rv;
    }

    #! Returns the values of a form that a connection gets to make the data provider of a trigger with a subtype
    /** An application passes the values of the options that both the form and the subtype of the connection have; all
        other triggers read their options from the context when they are made
    */
    private static *hash<auto> getSubtypeOptions(AbstractConnection conn, hash<DataProviderActionInfo> action,
            *hash<auto> values) {
        if (action.action_code != DPAT_EVENT || !action.subtype) {
            return NOTHING;
        }
        *hash<auto> known = conn.getDataProviderSubtypes(){action.subtype};
        return map {$1.key: $1.value}, values.pairIterator(), known.hasKey($1.key) && action.options.hasKey($1.key);
    }

    #! Creates the data provider of the action as an application does it
    /** The connection must have the type that the application is registered with, and a data provider

        @param values the values of the form, only for a trigger
        @param connection receives the connection option names for the event check
        @param manifest receives the nearest action set on the path for the same check
    */
    private static AbstractDataProvider getProvider(hash<DataProviderAppInfo> app,
            hash<DataProviderActionInfo> action, list<string> credentials, *hash<auto> values,
            *reference<list<string>> connection, *reference<*RestSchemaActionSet> manifest) {
        AbstractDataProvider prov;
        if (app.scheme) {
            AbstractConnection conn = createConnection(app.scheme, credentials);
            if (!ConnectionSchemeCache::getSchemeEx(app.scheme).schemes{conn.getType()}) {
                throw "WRONG-CONNECTION-TYPE", sprintf("a connection made for %y has type %y", app.scheme,
                    conn.getType());
            }
            if (!conn.hasDataProvider()) {
                throw "NO-DATA-PROVIDER", sprintf("connections of type %y have no data provider", conn.getType());
            }
            prov = conn.getDataProvider(action.subtype, getSubtypeOptions(conn, action, values));
        } else {
            if (action.cls_mod) {
                load_module(action.cls_mod);
            }
            hash<auto> opts = map {$1.key: $1.value.example_value ?? NoValue}, action.options.pairIterator(),
                $1.value.loc == "constructor" && $1.value.required && !exists $1.value.default_value;
            prov = opts ? Class::forName(action.cls).newObject(opts) : Class::forName(action.cls).newObject();
        }
        if (exists connection && app.scheme && action.action_code == DPAT_EVENT) {
            connection = keys prov.getInfo().constructor_options ?? ();
        }
        foreach string segment in (action.path[1..].split("/")) {
            if (*string name = (segment =~ x/^\{([^\}]+)\}$/)[0]) {
                # an option in the path has a name that the data provider gives, unless it accepts any
                *hash<auto> option = action.path_vars{name} ?? action.options{name};
                segment = (option.example_value ?? option.allowed_values[0].value ?? prov.getChildProviderNames()[0]
                    ?? "x").toString();
            }
            # A schema action set may itself be a child, e.g. Unstructured's platform.
            if (exists connection && action.action_code == DPAT_EVENT
                    && prov instanceof RestSchemaActionSetDataProvider) {
                manifest = cast<RestSchemaActionSetDataProvider>(prov).getActionSet();
            }
            prov = prov.getChildProviderEx(segment);
        }
        return prov;
    }

    #! Returns the credential options that a data provider of the scheme can be created with
    private static list<string> findCredentials(string scheme) {
        hash<auto> options = ConnectionSchemeCache::getSchemeEx(scheme).options;
        foreach list<string> credentials in (CredentialOptions) {
            if (!options{credentials}) {
                continue;
            }
            try {
                createConnection(scheme, credentials).getDataProvider();
                return credentials;
            } catch () {
                # the actions are checked without credentials if there is no such set
            }
        }
        return ();
    }

    #! Returns the protocol of the address that a connection of the scheme uses, ex: \c "https"
    /** A connection that has its address itself gets none, as in an application: \c "x" stands for it
    */
    private static *string getProtocol(string scheme, list<string> credentials) {
        AbstractConnection conn = createConnection(scheme, credentials,
            ConnectionSchemeCache::getSchemeEx(scheme).auto_url ? "x" : NOTHING);
        return ((conn.real_url ?? conn.url) =~ x/^([^:]+):/)[0];
    }

    #! Creates a connection with invented options
    private static AbstractConnection createConnection(string scheme, list<string> credentials, *string host) {
        hash<ConnectionSchemeInfo> info = ConnectionSchemeCache::getSchemeEx(scheme);
        hash<string, bool> names = map {$1: True}, credentials;
        # the first of the alternative groups of required options
        names += map {trim($1): True}, ((info.required_options ?? "").split("|")[0] ?? "").split(",");
        hash<auto> opts = map {$1.key: getValue($1.key, $1.value)}, info.options.pairIterator(),
            ($1.value.required || names{$1.key} || HostOptions{$1.key}) && !exists $1.value.default_value;
        return info.cls.newObject({
            "name": "test",
            "desc": "test",
            "url": sprintf("%s://%s%s", scheme, Logins{scheme}, host ?? Hosts{scheme} ?? NoServer),
            "opts": opts,
        });
    }

    #! Returns an invented value for a connection option
    private static auto getValue(string name, hash<ConnectionOptionInfo> option) {
        if (option.allowed_values) {
            return option.allowed_values[0].value;
        }
        switch (option.type) {
            case /int/: return 1;
            case /bool/: return True;
            case /hash/: return {};
            case /list/: return ();
        }
        return name =~ /_url$/ ? "https://" + NoServer : "test";
    }
}
