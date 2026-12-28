#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# The check of ActionRequestFields.qtest for the applications of the given modules
#
# usage: ActionRequestFieldsCheck.q MODULE...
#
# Prints one line of JSON for each application that the modules register: the number of actions that fit their data
# provider ("checked"), the actions whose request type has no fields ("without"), the actions whose data provider does
# not fit the options of the form ("differences": action -> texts), the errors of the actions whose data provider
# cannot be created ("errors": error -> actions), and the protocol that a connection of the application uses
# ("protocol"; none for an application without connections, or if the connection cannot be created).
#
# Every action is checked: requests, searches, and triggers.  The data provider of an action is created as an
# application does it: from a connection of the type that the application is registered with, or from the class of the
# action, and then along the path of the action.  The connection has invented options and the address of this host, or
# the application's own address if its data provider accepts no other (see Hosts).  The code that creates it runs with
# a sandbox that denies the network connections of Qore's own APIs, so that a provider that connects to a service by
# itself fails and is reported with this error.

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%requires DataProvider
%requires ConnectionProvider
%requires json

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

        #! The hosts of schemes whose data providers accept no other host
        /** Nothing is sent to them: the data providers make no request when they are created, and the sandbox denies
            all connections
        */
        const Hosts = {
            "assemblyai": "api.assemblyai.com",
            "bfl": "api.bfl.ai",
        };

        #! The logins of schemes that take them from the address
        const Logins = {
            "imap": "test:test@",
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
        list<string> without = ();
        hash<string, list<string>> differences = {};
        hash<string, list<string>> errors = {};
        foreach hash<DataProviderActionInfo> action in (DataProviderActionCatalog::getActions(app.name) ?? ()) {
            # a pipeline processor has no data provider of a connection
            if (action.action_code == DPAT_PIPELINE_PROCESSOR) {
                continue;
            }
            try {
                hash<auto> result = SandboxManager::callGoverned(\ActionRequestFieldsCheck::checkAction(), locked,
                    (app, action, credentials));
                if (result.without) {
                    without += action.action;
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
            "checked": checked,
            "without": without,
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

    #! Creates the data provider of the action and compares it with the form
    /** @return a hash with the differences, if any ("differences"), or with True as the value of "without" for a
        request whose type has no fields
    */
    private static hash<auto> checkAction(hash<DataProviderAppInfo> app, hash<DataProviderActionInfo> action,
            list<string> credentials) {
        AbstractDataProvider prov = getProvider(app, action, credentials);
        switch (action.action_code) {
            case DPAT_API: {
                if (!prov.supportsRequest()) {
                    return {"differences": ("no requests",)};
                }
                *AbstractDataProviderType type = prov.getRequestTypeWithOptions();
                if (!type) {
                    break;
                }
                if (type.getFields()) {
                    # a form without options shows no fields, unless the application asks the data provider for them
                    return action.options || !action.data_dependent_options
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
                break;
        }
        return {};
    }

    #! Creates the data provider of the action as an application does it
    /** The connection must have the type that the application is registered with, and a data provider
    */
    private static AbstractDataProvider getProvider(hash<DataProviderAppInfo> app,
            hash<DataProviderActionInfo> action, list<string> credentials) {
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
            prov = conn.getDataProvider(action.subtype);
        } else {
            if (action.cls_mod) {
                load_module(action.cls_mod);
            }
            hash<auto> opts = map {$1.key: $1.value.example_value ?? "test"}, action.options.pairIterator(),
                $1.value.loc == "constructor" && $1.value.required && !exists $1.value.default_value;
            prov = opts ? Class::forName(action.cls).newObject(opts) : Class::forName(action.cls).newObject();
        }
        foreach string segment in (action.path[1..].split("/")) {
            if (*string name = (segment =~ x/^\{([^\}]+)\}$/)[0]) {
                # an option in the path has a name that the data provider gives, unless it accepts any
                *hash<auto> option = action.path_vars{name} ?? action.options{name};
                segment = (option.example_value ?? option.allowed_values[0].value ?? prov.getChildProviderNames()[0]
                    ?? "x").toString();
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
