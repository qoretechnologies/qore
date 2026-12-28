#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# The check of ActionRequestFields.qtest for the applications of the given modules
#
# usage: ActionRequestFieldsCheck.q MODULE...
#
# Prints one line of JSON for each application that the modules register: the number of actions whose request type has
# fields ("checked"), the actions whose request type has none ("without"), the actions whose request type does not fit
# the options of the form ("differences": action -> texts), and the errors of the actions that could not be checked
# ("errors": error -> actions).
#
# The data provider of an action is created from a connection with invented options and the address of this host, or the
# application's own address if its data provider accepts no other (see Hosts).  The code that creates it runs with a
# sandbox that denies the network connections of Qore's own APIs, so that a provider that connects to a service by
# itself fails and is reported as not checked.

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

    #! Checks all request actions of an application that have options
    private checkApp(hash<DataProviderAppInfo> app) {
        list<string> credentials = ();
        if (app.scheme) {
            credentials = SandboxManager::callGoverned(\ActionRequestFieldsCheck::findCredentials(), locked,
                app.scheme);
        }
        int checked = 0;
        list<string> without = ();
        hash<string, list<string>> differences = {};
        hash<string, list<string>> errors = {};
        foreach hash<DataProviderActionInfo> action in (DataProviderActionCatalog::getActions(app.name) ?? ()) {
            if (action.action_code != DPAT_API || !action.options) {
                continue;
            }
            try {
                *AbstractDataProviderType type = SandboxManager::callGoverned(
                    \ActionRequestFieldsCheck::getRequestType(), locked, (app, action, credentials));
                if (!type) {
                    continue;
                }
                if (!type.getFields()) {
                    without += action.action;
                    continue;
                }
                ++checked;
                if (list<string> texts = getDifferences(action, type)) {
                    differences{action.action} = texts;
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

    #! Returns the request type of the action, or NOTHING if its form has no option for the request
    private static *AbstractDataProviderType getRequestType(hash<DataProviderAppInfo> app,
            hash<DataProviderActionInfo> action, list<string> credentials) {
        if (!getRequestOptions(action)) {
            return;
        }
        AbstractDataProvider prov;
        if (app.scheme) {
            prov = createConnection(app.scheme, credentials).getDataProvider(action.subtype);
        } else {
            if (action.cls_mod) {
                load_module(action.cls_mod);
            }
            prov = Class::forName(action.cls).newObject();
        }
        foreach string segment in (action.path[1..].split("/")) {
            if (*string name = (segment =~ x/^\{([^\}]+)\}$/)[0]) {
                segment = (action.options{name}.example_value ?? "x").toString();
            }
            prov = prov.getChildProviderEx(segment);
        }
        return prov.getRequestTypeWithOptions();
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

    #! Creates a connection with invented options
    private static AbstractConnection createConnection(string scheme, list<string> credentials) {
        hash<ConnectionSchemeInfo> info = ConnectionSchemeCache::getSchemeEx(scheme);
        hash<string, bool> names = map {$1: True}, credentials;
        # the first of the alternative groups of required options
        names += map {trim($1): True}, ((info.required_options ?? "").split("|")[0] ?? "").split(",");
        hash<auto> opts = map {$1.key: getValue($1.key, $1.value)}, info.options.pairIterator(),
            ($1.value.required || names{$1.key} || HostOptions{$1.key}) && !exists $1.value.default_value;
        return info.cls.newObject({
            "name": "test",
            "desc": "test",
            "url": sprintf("%s://%s", scheme, Hosts{scheme} ?? NoServer),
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
