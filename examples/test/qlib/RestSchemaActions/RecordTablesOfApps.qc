# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# The code of the RecordTablesOfApps-<n>.qtest tests: each checks the record tables of some of the applications that
# have them, so that a test loads only a few of the large API descriptions

#! The requests of all clients of a test, as an application can create further clients for other hosts
class RecordTablesLog {
    public {
        #! The method and path of each request
        list<string> requests = ();
    }
}

#! A client without a network connection; each listing is empty, and each write is confirmed without a record
class RecordTablesClient inherits RestClientIo::RestClientIo {
    public {
        static RecordTablesLog log = new RecordTablesLog();
    }

    constructor(hash<auto> opts, *HttpClientIo::HttpClientConnectionManager mgr) : RestClientIo(opts, mgr) {
    }

    hash<RestClient::RestResponseInfo> restDoRawRequestTarget(string method,
            hash<RestClient::RestRequestTarget> target, *data body, *hash<auto> hdr) {
        return restDoRawRequest(method, target.path, body, hdr);
    }

    hash<RestClient::RestResponseInfo> restDoRawRequest(string method, string path, *data body, *hash<auto> hdr) {
        RecordTablesClient::log.requests += method + " " + path;
        return <RestClient::RestResponseInfo>{
            "status_code": 200,
            # Pinecone looks up the host of an index before it reads the data in the index
            "body": path =~ /^\/indexes\/[^\/?]+$/ ? {"name": "x", "host": "x.svc.pinecone.io"} : NOTHING,
            "headers": {},
        };
    }
}

#! Uses each record table of an application like a program that knows only the DataProvider API
/** Such a program reads the options of a table, converts the values it was given to the types of the options, and then
    searches the table or creates a record in it.
*/
class RecordTablesOfAppsBase inherits QUnit::Test {
    private {
        #! Texts for the fields of the different kinds: the first one that a type accepts is used
        const SampleTexts = ("x", "0b6e1f0a-5d1c-4c53-9a0e-6f2d1c3b4a59", "user@example.com", "https://example.com",
            "2026-12-28", "2026-12-28T10:00:00Z", "aaaaaaaaaaaaaaaaaaaaaaaa", "pro_01gsz4t5hdjse780zja8vvr7jg");
    }

    constructor(string name) : Test(name, "1.0") {
    }

    #! Checks all record tables of an application
    /** @param action_sets the action set or sets of the application
        @param tables the declarations of the tables
        @param records values for new records, for the tables that need more than the required fields; keys are table
        names
        @param headers values for the headers that the connection sends, if the application takes only some
    */
    private checkTables(softlist<RestSchemaActionSet> action_sets, list<hash<RestSchemaRecordTableInfo>> tables,
            *hash<string, hash<auto>> records, *hash<string, string> headers) {
        RestSchemaTablesDataProvider container("tables", action_sets, tables, getClient(action_sets, headers));
        # each provider with a client also has the child for any call of the API
        assertEq((map $1.name, tables), (select container.getChildProviderNames(),
            $1 != AbstractDataProvider::GenericApiCallChildName));
        list<string> bad = ();
        foreach hash<RestSchemaRecordTableInfo> table in (tables) {
            AbstractDataProvider prov = container.getChildProviderEx(table.name);
            foreach hash<auto> i in ({
                "search": sub () { searchTable(prov, table); },
                "create": sub () { createRecord(prov, table, records{table.name}); },
            }.pairIterator()) {
                try {
                    i.value();
                } catch (hash<ExceptionInfo> ex) {
                    bad += sprintf("%s: %s: %s: %s", table.name, i.key, ex.err, ex.desc);
                }
            }
        }
        assertEq((), bad);
    }

    #! Searches a table and expects a request and no records
    private searchTable(AbstractDataProvider prov, hash<RestSchemaRecordTableInfo> table) {
        *hash<string, hash<DataProviderOptionInfo>> opts = prov.getSearchOptions();
        assertEq(sort(keys prov.getInfo().search_options), sort(keys opts), table.name + " search options");
        RecordTablesClient::log.requests = ();
        list<hash<auto>> found = map $1, prov.searchRecords(NOTHING, getOptionValues(opts, table.scope_options)
            + {"limit": 1});
        assertEq((), found, table.name + " records");
        assertGt(0, RecordTablesClient::log.requests.size(), table.name + " search requests");
    }

    #! Creates a record in a table that supports it and expects a request that writes
    private createRecord(AbstractDataProvider prov, hash<RestSchemaRecordTableInfo> table, *hash<auto> values) {
        *hash<string, hash<DataProviderOptionInfo>> opts = prov.getCreateOptions();
        assertEq(sort(keys prov.getInfo().create_options), sort(keys opts), table.name + " create options");
        assertEq(table.create_action.val().toBool(), prov.supportsCreate(), table.name + " supports create");
        if (!table.create_action.val()) {
            return;
        }
        hash<auto> options = getOptionValues(opts, table.create_scope_options ?? table.scope_options);
        *hash<string, AbstractDataField> fields = prov.getCreateRecordType(options);
        hash<auto> rec = getRequiredValues(fields) + values;
        RecordTablesClient::log.requests = ();
        prov.createRecord(rec, options);
        assertEq(1, (select RecordTablesClient::log.requests, $1 !~ /^GET /).size(), table.name + " create requests");
    }

    #! Returns a client that sends the headers that the actions take from the connection
    private RestClientIo::RestClientIo getClient(list<RestSchemaActionSet> action_sets,
            *hash<string, string> headers) {
        hash<string, string> sent = {};
        foreach RestSchemaActionSet action_set in (action_sets) {
            foreach string action in (action_set.getActionNames()) {
                map sent{$1.wire_name} = headers{$1.wire_name} ?? "x",
                    action_set.getOperationEx(action).getConnectionHeaders();
            }
        }
        return new RecordTablesClient({"url": "https://api.example.com", "headers": sent});
    }

    #! Returns values for the required options and for those with the given names
    private hash<auto> getOptionValues(*hash<string, hash<DataProviderOptionInfo>> opts, *softlist<string> names) {
        *hash<string, bool> wanted = map {$1: True}, names;
        hash<auto!> rv = {};
        foreach hash<auto> i in (opts.pairIterator()) {
            if (i.value.required || wanted{i.key}) {
                AbstractDataProviderType type = i.value.type[0];
                rv{i.key} = type.acceptsValue(i.value.allowed_values ? i.value.allowed_values[0].value
                    : getValue(type));
            }
        }
        return rv;
    }

    #! Returns values for the required fields of a type
    /** A field that the API requires and that can be null has a type that takes no value, too: only its attribute says
        that it is required.
    */
    private hash<auto> getRequiredValues(*hash<string, AbstractDataField> fields) {
        hash<auto!> rv = {};
        foreach hash<auto> i in (fields.pairIterator()) {
            AbstractDataField field = i.value;
            if (!field.isMandatory() && !field.getAttributes().required) {
                continue;
            }
            *list<hash<AllowedValueInfo>> allowed = field.getAllowedValues();
            rv{i.key} = allowed ? allowed[0].value : getValue(field.getType());
        }
        return rv;
    }

    #! Returns a value of a type
    private auto getValue(AbstractDataProviderType type) {
        switch (type.getBaseTypeCode()) {
            case NT_BOOLEAN:
                return True;
            case NT_INT:
                return 1;
            case NT_FLOAT:
                return 1.5;
            case NT_NUMBER:
                return 1.5n;
            case NT_DATE:
                return 2026-12-28Z;
            case NT_HASH:
                return getRequiredValues(type.getFields());
            case NT_LIST: {
                *AbstractDataProviderType element = type.getElementType();
                return (element ? getValue(element) : "x",);
            }
        }
        foreach string text in (SampleTexts) {
            try {
                type.acceptsValue(text);
                return text;
            } catch (hash<ExceptionInfo> ex) {
                # the type is for another kind of text
            }
        }
        return "x";
    }
}
