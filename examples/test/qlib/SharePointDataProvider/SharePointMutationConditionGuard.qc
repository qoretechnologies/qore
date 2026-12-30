# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The cases of the SharePointMutationConditionGuard-<n>.qtest tests: each runs one part of them, so that each takes a
# short time, and together they run every case (see addPartCase()); the common table takes most of the time, so its
# conditions are divided among several parts

class StandInSharePointHandler inherits AbstractHttpRequestHandler {
    public {
        list<hash<auto>> item_gets = ();
        list<hash<auto>> column_gets = ();
        list<hash<auto>> mutations = ();
        #! The items of the list; the default is two items
        *list<hash<auto>> items;
        #! More columns of the list
        list<hash<auto>> columns = ();
        #! Answer a request for item 1 with another item
        bool wrong_id = False;
    }

    reset() {
        item_gets = ();
        column_gets = ();
        mutations = ();
    }

    hash<HttpResponseInfo> handleRequest(hash<auto> cx, hash<auto> hdr, *data body) {
%ifdef NoJson
        return <HttpResponseInfo>{"code": 500, "body": "no json"};
%else
        string path_only = hdr.path;
        *string query_str;
        int qpos = path_only.find("?");
        if (qpos >= 0) {
            query_str = path_only.substr(qpos + 1);
            path_only = path_only.substr(0, qpos);
        }

        if (hdr.method == "GET") {
            if (path_only =~ /\/columns$/) {
                push column_gets, {"path": path_only};
                return <HttpResponseInfo>{
                    "code": 200,
                    "hdr": {"Content-Type": MimeTypeJson},
                    "body": make_json({
                        "value": (
                            {"name": "Title", "displayName": "Title", "text": {}},
                            {"name": "Note", "displayName": "Note", "text": {}},
                            {"name": "Person", "displayName": "Person", "personOrGroup": {}},
                            {"name": "Count", "displayName": "Count", "number": {}},
                            {"name": "Active", "displayName": "Active", "boolean": {}},
                            {"name": "DueDate", "displayName": "Due Date", "dateTime": {}},
                            {"name": "Tags", "displayName": "Tags",
                                "choice": {"choices": (), "displayAs": "checkBoxes"}},
                            {"name": "Link", "displayName": "Link", "hyperlinkOrPicture": {}},
                        ) + columns,
                    }),
                };
            }
            if (*list<*string> m = (path_only =~ x/\/items\/([0-9]+)$/)) {
                push item_gets, {"path": path_only, "query": query_str};
                if (m[0] != "1") {
                    return <HttpResponseInfo>{"code": 404, "body": "not found: " + path_only};
                }
                return <HttpResponseInfo>{
                    "code": 200,
                    "hdr": {"Content-Type": MimeTypeJson},
                    "body": make_json({"id": wrong_id ? "2" : "1", "fields": {"Title": "Alpha"}}),
                };
            }
            if (path_only =~ /\/items$/) {
                push item_gets, {"path": path_only, "query": query_str};
                list<hash<auto>> all_items = (
                    {
                        "id": "1",
                        "createdDateTime": "2026-01-10T08:00:00Z",
                        "lastModifiedDateTime": "2026-01-11T08:00:00Z",
                        "webUrl": "https://example.sharepoint.com/items/1",
                        "fields": {
                            "Title": "Alpha",
                            "Count": 10,
                            "Active": True,
                            "DueDate": "2026-01-15T10:00:00Z",
                            "Tags": ("a", "b"),
                            "Link": {"Url": "https://example.com", "Description": "Home"},
                        },
                    },
                    {
                        "id": "2",
                        "createdDateTime": "2026-01-12T08:00:00Z",
                        "lastModifiedDateTime": "2026-01-13T08:00:00Z",
                        "webUrl": "https://example.sharepoint.com/items/2",
                        "fields": {
                            "Count": 20,
                            "Active": False,
                            "DueDate": "2026-01-20T10:00:00Z",
                            "Tags": ("c",),
                            "Link": {"Url": "https://other.com", "Description": "Other"},
                        },
                    },
                );
                # the service evaluates the filter
                if (items) {
                    all_items = items;
                }
                list<hash<auto>> out_items = all_items;
                if (query_str.val()) {
                    hash<auto> qp = parse_uri_query("?" + query_str).params ?? {};
                    if (qp."$filter".val()) {
                        # equality with a literal is supported; any other filter is refused as the service does
                        foreach string part in (qp."$filter".split(" and ")) {
                            *list<*string> m = (part =~
                                x/^(?:fields\/([A-Za-z_]+)|id) eq ('.*'|null|-?[0-9.]+(?:e[-+][0-9]+)?|true|false)$/);
                            if (!m) {
                                return <HttpResponseInfo>{"code": 400, "body": "invalid filter"};
                            }
                            string literal = m[1];
                            auto target = literal == "null" ? NOTHING
                                : (literal =~ /^'/ ? literal.substr(1, -1) : parse_json(literal));
                            out_items = select out_items, (m[0] ? $1.fields{m[0]} : $1.id) === target;
                        }
                    }
                }
                return <HttpResponseInfo>{
                    "code": 200,
                    "hdr": {"Content-Type": MimeTypeJson},
                    "body": make_json({"value": out_items}),
                };
            }
        } else if (hdr.method == "PATCH" || hdr.method == "DELETE") {
            push mutations, {"method": hdr.method, "path": path_only};
            return <HttpResponseInfo>{
                "code": 200,
                "hdr": {"Content-Type": MimeTypeJson},
                "body": make_json({"id": "1"}),
            };
        }
        return <HttpResponseInfo>{"code": 404, "body": "not found: " + path_only};
%endif
    }
}

#! Gives conditions to the implementation that the public methods refuse, such as expressions
class DirectProvider inherits SharePointRecordTableDataProvider {
    constructor(RestClientIo rest) : SharePointRecordTableDataProvider(rest, "Tasks", "root", "list1") {
    }

    int deleteDirect(hash<auto> cond, *hash<auto> options) {
        return deleteRecordsImpl(cond, options);
    }
}

public class SharePointMutationConditionGuardBase inherits QUnit::Test {
    private {
        #! Errors of the check and of the types of the fields
        const RefusedErrors = "WHERE-ERROR|TYPE-VALUE-ERROR|INVALID-FIELD|FIELD-VALUE-ERROR|RUNTIME-TYPE-ERROR";

        HttpServer server;
        StandInSharePointHandler handler;
        string url;

        #! the part of the cases that this test runs (see addPartCase())
        int part;
    }

    #! Runs the cases of one part
    /** @param name the name of the test
        @param part the part of the cases to run (see addPartCase())
    */
    constructor(string name, int part) : Test(name, "1.0") {
        self.part = part;
        addPartCase(1, "refused mutation conditions send 0 item GETs and 0 mutations", \testRefusedConditions());
        addPartCase(1, "value-kind matrix and single-evaluation template references", \testValueKindMatrix());
        addPartCase(1, "the item is compared if it is read by its ID", \testItemId());
        addPartCase(1, "conditions given to the service", \testServiceCondition());
        addPartCase(1, "search options", \testSearchOptions());
        addPartCase(1, "columns and metadata of the item", \testColumns());
        addPartCase(1, "boolean values", \testBoolean());
        addPartCase(1, "values that cannot be read as the type of the field", \testUnreadable());
        addPartCase(1, "keys inside logical operators", \testLogicalOperators());
        addPartCase(1, "no value in an error", \testMarker());
        # every third condition of the table for an update, and every second one for a delete
        addPartCase(2, "the common table: update, part 1 of 3", \testCommonTable(), ("update", 1, 3));
        addPartCase(3, "the common table: update, part 2 of 3", \testCommonTable(), ("update", 2, 3));
        addPartCase(4, "the common table: update, part 3 of 3", \testCommonTable(), ("update", 3, 3));
        addPartCase(5, "the common table: delete, part 1 of 2", \testCommonTable(), ("delete", 1, 2));
        addPartCase(6, "the common table: delete, part 2 of 2", \testCommonTable(), ("delete", 2, 2));
        set_return_value(main());
    }

    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    globalSetUp() {
%ifdef NoJson
        return;
%endif
        handler = new StandInSharePointHandler();
        Logger logger("test", LoggerLevel::getLevelInfo());
        hash<HttpServerOptionInfo> http_opts = <HttpServerOptionInfo>{
            "logger": logger,
            "debug": True,
        };
        server = new HttpServer(http_opts);
        server.setHandler("standin", "", NOTHING, handler);
        server.setDefaultHandler("standin", handler);
        int port = server.addListener(<HttpListenerOptionInfo>{"service": 0, "node": "127.0.0.1"}).port;
        url = sprintf("http://127.0.0.1:%d", port);
    }

    globalTearDown() {
        if (server) {
            server.stop();
            delete server;
        }
    }

    private SharePointRecordTableDataProvider makeProvider() {
        RestClientIo rest({"url": url, "data": "json", "validator": NOTHING});
        return new SharePointRecordTableDataProvider(rest, "Tasks", "root", "list1");
    }

    testRefusedConditions() {
%ifdef NoJson
        testSkip("no json module");
%endif
        SharePointRecordTableDataProvider p = makeProvider();

        int cb_calls = 0;
        hash<string, auto> tmpl_vals = {
            "empty_hash": {},
            "dotted_hash": {"Url.x": NOTHING},
            "unknown_hash": {"bogus": NOTHING},
            "scalar_hash": {"x": NOTHING},
            "list_val": ("Alpha",),
        };
        AbstractDataProvider::clearTemplateCallbacks();
        AbstractDataProvider::setTemplateCallbacks(auto sub (string ctx, string val, *hash<auto> tc) {
            ++cb_calls;
            return tmpl_vals{val};
        });
        on_exit AbstractDataProvider::clearTemplateCallbacks();

        list<hash<auto>> refused = (
            {"label": "top-level dotted NOTHING", "cond": {"Title.sub": NOTHING}},
            {"label": "top-level dotted value", "cond": {"Title.sub": "Alpha"}},
            {"label": "hash-col dotted NOTHING", "cond": {"Link.Url": NOTHING}},
            {"label": "hash-col dotted value", "cond": {"Link.Url": "https://example.com"}},
            {"label": "nested dotted NOTHING", "cond": {"Link": {"Url.x": NOTHING}}},
            {"label": "nested dotted value", "cond": {"Link": {"Url.x": "https://example.com"}}},
            {"label": "unknown top-level field", "cond": {"NoSuchCol": NOTHING}},
            {"label": "unknown nested key on Link", "cond": {"Link": {"bogus": NOTHING}}},
            {"label": "unknown nested key value on Link", "cond": {"Link": {"bogus": "x"}}},
            {"label": "nested hash on scalar Title NOTHING", "cond": {"Title": {"x": NOTHING}}},
            {"label": "nested hash on scalar Title value", "cond": {"Title": {"x": "Alpha"}}},
            {"label": "nested hash on list Tags", "cond": {"Tags": {"x": NOTHING}}},
            {"label": "empty hash on scalar Title", "cond": {"Title": {}}},
            {"label": "empty hash on hash Link", "cond": {"Link": {}}},
            {"label": "operator inside nested hash", "cond": {"Link": {"Url": dp_op_eq("https://example.com")}}},
            {"label": "list on scalar Title", "cond": {"Title": ("Alpha",)}},
            {"label": "list on number Count", "cond": {"Count": (10,)}},
            {"label": "typed tmpl -> empty hash", "expect_cb": 1,
                "cond": {"Link": <DataProviderTemplateReference>{
                    "tmpl_context": "static", "tmpl_value": "empty_hash", "raw": "$static:empty_hash"}}},
            {"label": "untyped tmpl -> empty hash", "expect_cb": 1,
                "cond": {"Title": {
                    "tmpl_context": "static", "tmpl_value": "empty_hash", "raw": "$static:empty_hash"}}},
            {"label": "typed tmpl -> dotted hash", "expect_cb": 1,
                "cond": {"Link": <DataProviderTemplateReference>{
                    "tmpl_context": "static", "tmpl_value": "dotted_hash", "raw": "$static:dotted_hash"}}},
            {"label": "untyped tmpl -> unknown key hash", "expect_cb": 1,
                "cond": {"Link": {
                    "tmpl_context": "static", "tmpl_value": "unknown_hash", "raw": "$static:unknown_hash"}}},
            {"label": "typed tmpl -> hash on scalar col", "expect_cb": 1,
                "cond": {"Title": <DataProviderTemplateReference>{
                    "tmpl_context": "static", "tmpl_value": "scalar_hash", "raw": "$static:scalar_hash"}}},
            {"label": "typed tmpl -> NOTHING", "expect_cb": 1,
                "cond": {"Title": <DataProviderTemplateReference>{
                    "tmpl_context": "static", "tmpl_value": "none_val", "raw": "$static:none_val"}}},
            {"label": "untyped tmpl -> list on scalar col", "expect_cb": 1,
                "cond": {"Title": {
                    "tmpl_context": "static", "tmpl_value": "list_val", "raw": "$static:list_val"}}},
        );

        foreach hash<auto> rc in (refused) {
            handler.reset();
            cb_calls = 0;
            assertThrows("UPDATE-RECORDS-ERROR", RefusedErrors, sub () {
                p.updateRecords({"Title": "Updated"}, rc.cond);
            }, NOTHING, "update refused: " + rc.label);
            assertEq(0, handler.item_gets.size(), "update 0 item GETs: " + rc.label);
            assertEq(0, handler.mutations.size(), "update 0 mutations: " + rc.label);
            if (rc.expect_cb) {
                assertEq(rc.expect_cb, cb_calls, "update tmpl callback evaluated once: " + rc.label);
            }

            handler.reset();
            cb_calls = 0;
            assertThrows("DELETE-RECORDS-ERROR", RefusedErrors, sub () {
                p.deleteRecords(rc.cond);
            }, NOTHING, "delete refused: " + rc.label);
            assertEq(0, handler.item_gets.size(), "delete 0 item GETs: " + rc.label);
            assertEq(0, handler.mutations.size(), "delete 0 mutations: " + rc.label);
            if (rc.expect_cb) {
                assertEq(rc.expect_cb, cb_calls, "delete tmpl callback evaluated once: " + rc.label);
            }
        }
    }

    testValueKindMatrix() {
%ifdef NoJson
        testSkip("no json module");
%endif
        SharePointRecordTableDataProvider p = makeProvider();

        int cb_calls = 0;
        hash<string, auto> tmpl_vals = {
            "title_hit": "Alpha",
            "title_miss": "Nope",
            "tags_hit": ("a", "b"),
            "link_hit": {"Url": "https://example.com"},
            "url_hit": "https://example.com",
        };
        AbstractDataProvider::clearTemplateCallbacks();
        AbstractDataProvider::setTemplateCallbacks(auto sub (string ctx, string val, *hash<auto> tc) {
            ++cb_calls;
            return tmpl_vals{val};
        });
        on_exit AbstractDataProvider::clearTemplateCallbacks();

        list<hash<auto>> rows = (
            {"label": "plain fits", "cond": {"Title": "Alpha"}, "expect": 1},
            {"label": "plain miss", "cond": {"Title": "Nope"}, "expect": 0},
            {"label": "NOTHING fits missing", "cond": {"Title": NOTHING}, "expect": 1},
            {"label": "NOTHING miss present", "cond": {"Count": NOTHING}, "expect": 0},
            {"label": "NULL fits missing (coerced to NOTHING)", "cond": {"Title": NULL}, "expect": 1},
            {"label": "NULL miss present", "cond": {"Count": NULL}, "expect": 0},
            {"label": "list fits on checkbox col", "cond": {"Tags": ("a", "b")}, "expect": 1},
            {"label": "list miss on checkbox col", "cond": {"Tags": ("z",)}, "expect": 0},
            {"label": "nested hash fits on Link", "cond": {"Link": {"Url": "https://example.com"}}, "expect": 1},
            {"label": "nested hash miss on Link", "cond": {"Link": {"Url": "https://none.com"}}, "expect": 0},
            {"label": "operator fits at top level", "cond": {"Title": dp_op_eq("Alpha")}, "expect": 1},
            {"label": "operator miss at top level", "cond": {"Title": dp_op_eq("Nope")}, "expect": 0},
            {"label": "typed tmpl -> scalar fits", "expect_cb": 1,
                "cond": {"Title": <DataProviderTemplateReference>{
                    "tmpl_context": "static", "tmpl_value": "title_hit", "raw": "$static:title_hit"}},
                "expect": 1},
            {"label": "untyped tmpl -> scalar miss", "expect_cb": 1,
                "cond": {"Title": {
                    "tmpl_context": "static", "tmpl_value": "title_miss", "raw": "$static:title_miss"}},
                "expect": 0},
            {"label": "typed tmpl -> list fits on checkbox col", "expect_cb": 1,
                "cond": {"Tags": <DataProviderTemplateReference>{
                    "tmpl_context": "static", "tmpl_value": "tags_hit", "raw": "$static:tags_hit"}},
                "expect": 1},
            {"label": "typed tmpl -> nested hash fits on Link", "expect_cb": 1,
                "cond": {"Link": <DataProviderTemplateReference>{
                    "tmpl_context": "static", "tmpl_value": "link_hit", "raw": "$static:link_hit"}},
                "expect": 1},
            {"label": "untyped tmpl inside nested Link.Url fits", "expect_cb": 1,
                "cond": {"Link": {"Url": {
                    "tmpl_context": "static", "tmpl_value": "url_hit", "raw": "$static:url_hit"}}},
                "expect": 1},
            {"label": "date miss against ISO string", "cond": {"DueDate": 2026-01-16T10:00:00Z}, "expect": 0},
            {"label": "date fits ISO string", "cond": {"DueDate": 2026-01-15T10:00:00Z}, "expect": 1},
            {"label": "number fits", "cond": {"Count": 10}, "expect": 1},
            {"label": "number miss", "cond": {"Count": 99}, "expect": 0},
        );

        foreach hash<auto> row in (rows) {
            handler.reset();
            cb_calls = 0;
            assertEq(row.expect, p.updateRecords({"Title": "Updated"}, row.cond),
                "SharePoint update: " + row.label);
            assertEq(row.expect, handler.mutations.size(),
                "SharePoint update mutations: " + row.label);
            if (row.expect_cb) {
                assertEq(row.expect_cb, cb_calls, "SharePoint update cb evaluated once: " + row.label);
            }

            handler.reset();
            cb_calls = 0;
            assertEq(row.expect, p.deleteRecords(row.cond),
                "SharePoint delete: " + row.label);
            assertEq(row.expect, handler.mutations.size(),
                "SharePoint delete mutations: " + row.label);
            if (row.expect_cb) {
                assertEq(row.expect_cb, cb_calls, "SharePoint delete cb evaluated once: " + row.label);
            }
        }
    }
    #! Returns one item with all kinds of columns
    private static hash<auto> getItem() {
        return {
            "id": "1",
            "createdDateTime": "2026-01-10T08:00:00Z",
            "lastModifiedDateTime": "2026-01-11T08:00:00Z",
            "webUrl": "https://example.sharepoint.com/items/1",
            "fields": {
                "Title": "Alpha",
                "Count": 10,
                "Active": True,
                "Person": "7",
                "DueDate": "2026-01-15T10:00:00Z",
                "Tags": ("a", "b"),
                "Link": {"Url": "https://example.com", "Description": "Home"},
            },
        };
    }

    #! Checks one part of the conditions of the common table
    testCommonTable(string table_call, int table_part, int table_parts) {
%ifdef NoJson
        testSkip("no json module");
%endif
        SharePointRecordTableDataProvider p = makeProvider();
        handler.items = (getItem(),);
        on_exit remove handler.items;
        hash<ConditionData> data = <ConditionData>{
            "text": <ConditionField>{"name": "Title", "hit": "Alpha", "low": "Aa", "high": "Zz",
                "wrong": (5, 0, True, False, 2026-01-15T10:00:00Z)},
            "number": <ConditionField>{"name": "Count", "hit": 10, "low": 9, "high": 11, "text": "10",
                "wrong": ("abc", True, 2026-01-15T10:00:00Z)},
            "date": <ConditionField>{"name": "DueDate", "hit": 2026-01-15T10:00:00Z, "low": 2026-01-15T09:59:59Z,
                "high": 2026-01-15T10:00:01Z, "text": "2026-01-15T10:00:00Z",
                "wrong": ("abc", "2026-02-30", 5, True)},
            "unset": "Note",
            "hash_name": "Link",
            "hash_key": "Url",
            "hash_hit": "https://example.com",
            "hash_miss": "https://none.com",
            "hash_typed": False,
            "list_name": "Tags",
            "list_hit": ("a", "b"),
        };
        code requests = hash<auto> sub () {
            hash<auto> rv = {"reads": handler.item_gets.size(), "changes": handler.mutations.size()};
            handler.reset();
            return rv;
        };
        ConditionTable::check(self, table_call, data, int sub (hash<auto> cond) {
            return table_call == "update"
                ? p.updateRecords({"Title": "x"}, cond)
                : p.deleteRecords(cond);
        }, requests, table_part, table_parts);
    }

    testItemId() {
%ifdef NoJson
        testSkip("no json module");
%endif
        SharePointRecordTableDataProvider p = makeProvider();
        on_exit handler.wrong_id = False;
        # only the requests of this case are counted
        handler.reset();
        assertEq(1, p.deleteRecords({"id": "1"}));
        assertEq(("DELETE",), (map $1.method, handler.mutations));
        assertEq(("/items/1",), (map $1.path.substr(-8), handler.item_gets));
        # the item is not there
        handler.reset();
        assertEq(0, p.deleteRecords({"id": "3"}));
        assertEq(0, handler.mutations.size());
        # an answer with another item is not changed
        handler.wrong_id = True;
        handler.reset();
        assertEq(0, p.deleteRecords({"id": "1"}));
        assertEq(0, p.updateRecords({"Title": "x"}, {"id": "1"}));
        assertEq(2, handler.item_gets.size());
        assertEq(0, handler.mutations.size());
        # with another column, both are compared
        handler.wrong_id = False;
        handler.reset();
        handler.items = (getItem(),);
        on_exit remove handler.items;
        assertEq(0, p.deleteRecords({"id": dp_op_eq("1"), "Title": dp_op_eq("Beta")}));
        assertEq(0, p.deleteRecords({"id": dp_op_eq("2"), "Title": dp_op_eq("Alpha")}));
        assertEq(0, handler.mutations.size());
        assertEq(1, p.deleteRecords({"id": dp_op_eq("1"), "Title": dp_op_eq("Alpha")}));
    }

    testServiceCondition() {
%ifdef NoJson
        testSkip("no json module");
%endif
        SharePointRecordTableDataProvider p = makeProvider();
        *string value;
        AbstractDataProvider::clearTemplateCallbacks();
        AbstractDataProvider::setTemplateCallbacks(auto sub (string ctx, string val, *hash<auto> tc) {
            return value;
        });
        on_exit AbstractDataProvider::clearTemplateCallbacks();
        hash<auto> ref = {"tmpl_context": "static", "tmpl_value": "v", "raw": "$static:v"};
        code get_filter = *string sub (hash<auto> cond) {
            handler.reset();
            p.deleteRecords(cond);
            return parse_uri_query("?" + handler.item_gets[0].query).params."$filter";
        };
        assertEq("fields/Title eq 'Alpha' and id eq '1'", get_filter({"Title": "Alpha", "id": "1"}));
        # the value of a template reference is given in the type of the column
        value = "10";
        assertEq("fields/Count eq 10", get_filter({"Count": ref}));
        assertEq(1, handler.mutations.size());
        assertEq("fields/Title eq '10'", get_filter({"Title": ref}));
        # a number has all its digits; the service and the module find the same item
        handler.columns = ({"name": "Price", "displayName": "Price", "number": {}},);
        on_exit handler.columns = ();
        handler.items = map getItem() + {"id": string($# + 1), "fields": {"Price": $1}},
            (123456789.12, 123456789.13);
        p = makeProvider();
        foreach float price in (123456789.12, 123456789.13) {
            assertEq("fields/Price eq " + sprintf("%.2f", price), get_filter({"Price": price}));
            assertEq(1, handler.mutations.size());
            handler.reset();
            assertEq(1, p.updateRecords({"Title": "x"}, {"Price": price}));
            assertEq(1, handler.mutations.size());
        }
        # neighbouring whole numbers above 2^53
        foreach auto price in ((100000000000000016.0, 100000000000000032.0, 9007199254740993, 1234567890123456.12n,
                1234567890123456.13n)) {
            string digits = price.typeCode() == NT_FLOAT ? sprintf("%.0f", price) : price.toString();
            assertEq("fields/Price eq " + digits, get_filter({"Price": price}));
            assertEq(0, handler.mutations.size());
            handler.reset();
            assertEq(0, p.updateRecords({"Title": "x"}, {"Price": price}));
            assertEq("fields/Price eq " + digits,
                parse_uri_query("?" + handler.item_gets[0].query).params."$filter");
            # an operator is evaluated locally
            assertEq(0, p.updateRecords({"Title": "x"}, {"Price": dp_op_eq(price)}));
            assertEq(0, p.deleteRecords({"Price": dp_op_eq(price)}));
        }
        string filter = get_filter({"Price": 1.0 / 3});
        assertEq(1.0 / 3, regex_extract(filter, "^fields/Price eq ([0-9.]+)$")[0].toFloat());
        assertEq(0, handler.mutations.size());
        remove handler.items;
        # dates, operators, lists and nested hashes are compared locally
        value = "2026-01-15T10:00:00Z";
        assertNothing(get_filter({"DueDate": ref}));
        assertEq(1, handler.mutations.size());
        assertNothing(get_filter({"Title": dp_op_eq("Alpha")}));
        assertNothing(get_filter({"Tags": ("a", "b")}));
        assertNothing(get_filter({"Title": "Alpha", "Link": {"Url": "https://example.com"}}));
        assertEq(1, handler.mutations.size());
        # a column with the ID of a person holds the number as text
        handler.items = (getItem(),);
        on_exit remove handler.items;
        assertEq(1, p.deleteRecords({"Person": dp_op_eq(7)}));
        assertEq(0, p.deleteRecords({"Person": dp_op_eq(8)}));
        # a hyperlink column has two keys
        foreach hash<auto> c in (({"Link": {"bogus": NOTHING}}, {"Link": {"Url": {"x": NOTHING}}})) {
            handler.reset();
            assertThrows("DELETE-RECORDS-ERROR", "WHERE-ERROR: field \"Link\\.", sub () { p.deleteRecords(c); });
            assertEq(0, handler.item_gets.size() + handler.mutations.size());
        }
    }

    #! The limits apply to the items that fit the condition, whether the service or the module compares it
    testSearchOptions() {
%ifdef NoJson
        testSkip("no json module");
%endif
        SharePointRecordTableDataProvider p = makeProvider();
        handler.items = map getItem() + {"id": string($1), "fields": {"Title": $1 == 1 ? "Beta" : "Alpha"}}, (1, 2, 3);
        on_exit remove handler.items;
        code get_changed = list<string> sub (hash<auto> cond, hash<auto> options) {
            handler.reset();
            int deleted = p.deleteRecords(cond, options);
            list<string> rv = map (cast<string>($1.path) =~ x/items\/([0-9]+)/)[0], handler.mutations;
            assertEq(rv.size(), deleted);
            handler.reset();
            assertEq(deleted, p.updateRecords({"Title": "x"}, cond, options));
            assertEq(rv, (map (cast<string>($1.path) =~ x/items\/([0-9]+)/)[0], handler.mutations));
            return rv;
        };
        foreach hash<auto> cond in (({"Title": "Alpha"}, {"Title": dp_op_eq("Alpha")})) {
            assertEq(("2", "3"), get_changed(cond, {}));
            assertEq(("2",), get_changed(cond, {"limit": 1}));
            assertEq((), get_changed(cond, {"limit": 0}));
            assertEq(("3",), get_changed(cond, {"offset": 1}));
            assertEq(("3",), get_changed(cond, {"offset": 1, "limit": 1}));
            assertEq(("2", "3"), get_changed(cond, {"columns": ("Title",)}));
            assertEq(("2", "3"), get_changed(cond, {"max_records": 2}));
            handler.reset();
            assertThrows("MAX-RECORDS-EXCEEDED", sub () { p.deleteRecords(cond, {"max_records": 1}); });
            assertEq(0, handler.mutations.size());
        }
        foreach hash<auto> cond in (({"Title": "None"}, {"Title": dp_op_eq("None")})) {
            assertEq((), get_changed(cond, {}));
            handler.reset();
            assertThrows("DELETE-RECORDS-ERROR", "NO-DATA", sub () {
                p.deleteRecords(cond, {"requires_result": True});
            });
            assertEq(0, handler.mutations.size());
        }
        # a search
        AbstractDataProviderRecordIterator i = p.searchRecords({"Title": dp_op_eq("Alpha")}, {"limit": 1});
        assertTrue(i.next());
        assertEq("2", i.getValue().id);
        assertFalse(i.next());
    }

    testColumns() {
%ifdef NoJson
        testSkip("no json module");
%endif
        handler.columns = (
            {"name": "_Flag", "displayName": "Flag", "text": {}},
            {"name": "webUrl", "displayName": "Address", "text": {}},
        );
        hash<auto> item = getItem();
        item.fields += {"_Flag": "set", "_Internal": "x", "id": "99", "webUrl": "a column", "createdDateTime": "now"};
        handler.items = (item,);
        on_exit {
            handler.columns = ();
            remove handler.items;
        }
        SharePointRecordTableDataProvider p = makeProvider();
        list<hash<auto>> cases = (
            # a declared column with an underscore has a value
            {"c": {"_Flag": dp_op_eq(NOTHING)}, "n": 0},
            {"c": {"_Flag": NOTHING}, "n": 0},
            {"c": {"_Flag": dp_op_ne("set")}, "n": 0},
            {"c": {"_Flag": dp_op_eq("set")}, "n": 1},
            {"c": {"_Flag": "set"}, "n": 1},
            # the metadata of the item is not replaced by columns with the same names and is not a column
            {"c": {"webUrl": item.webUrl}, "n": 1},
            {"c": {"webUrl": NOTHING}, "n": 0},
            {"c": {"webUrl": "a column"}, "n": 0},
            {"c": {"webUrl": dp_op_eq("a column")}, "n": 0},
            {"c": {"createdDateTime": NOTHING}, "n": 0},
            {"c": {"createdDateTime": 2026-01-10T08:00:00Z}, "n": 1},
            {"c": {"id": dp_op_eq("99")}, "n": 0},
            {"c": {"id": dp_op_eq("1")}, "n": 1},
            {"c": {"id": dp_op_ne("1")}, "n": 0},
        );
        foreach hash<auto> i in (cases) {
            string label = sprintf("%y", i.c);
            handler.reset();
            assertEq(i.n, p.deleteRecords(i.c), label);
            assertEq(i.n, p.updateRecords({"Title": "x"}, i.c), label);
            # only the item's own ID is written to
            assertEq(i.n ? ("/items/1", "/items/1/fields") : (),
                (map $1.path.substr($1.path.find("/items/")), handler.mutations), label);
            if (!i.c.hasKey("_Flag")) {
                assertEq((), (select handler.item_gets, ($1.query ?? "").find("filter") >= 0), label);
            }
        }
        handler.reset();
        assertThrows("DELETE-RECORDS-ERROR", "INVALID-FIELD", sub () { p.deleteRecords({"_Internal": NOTHING}); });
        assertEq(0, handler.item_gets.size() + handler.mutations.size());
        # a search gives the same values
        *hash<auto> rec = p.searchFirstRecord({"_Flag": "set"});
        assertEq({"id": "1", "webUrl": item.webUrl, "_Flag": "set"}, rec{"id", "webUrl", "_Flag"});
        assertFalse(rec.hasKey("_Internal"));
    }

    testBoolean() {
%ifdef NoJson
        testSkip("no json module");
%endif
        SharePointRecordTableDataProvider p = makeProvider();
        on_exit remove handler.items;
        # the first item fits, the second one has a value that is not a boolean
        foreach auto val in ((5, 2.5, "yes")) {
            handler.items = (getItem(), getItem() + {"id": "2", "fields": {"Active": val}});
            foreach hash<auto> cond in (({"Active": dp_op_ne(False)}, {"Active": dp_op_eq(True)},
                    {"Active": dp_op_eq("true")})) {
                handler.reset();
                assertThrows("DELETE-RECORDS-ERROR", "WHERE-ERROR: field \"Active\"", sub () {
                    p.deleteRecords(cond);
                });
                assertEq(0, handler.mutations.size(), sprintf("%y, %y", val, cond));
            }
        }
        handler.items = (getItem(), getItem() + {"id": "2", "fields": {"Active": 0}});
        assertEq(1, p.deleteRecords({"Active": dp_op_ne(True)}));
        assertEq(1, p.deleteRecords({"Active": dp_op_eq("true")}));
    }

    testUnreadable() {
%ifdef NoJson
        testSkip("no json module");
%endif
        SharePointRecordTableDataProvider p = makeProvider();
        # the first item can be compared, but it must not be changed either
        hash<auto> item = getItem() + {"id": "2"};
        item.fields += {"Count": "abc", "DueDate": "soon"};
        handler.items = (getItem(), item);
        on_exit remove handler.items;
        handler.reset();
        code changes = int sub () { return handler.mutations.size(); };
        code del = int sub (hash<auto> cond) { return p.deleteRecords(cond); };
        code upd = int sub (hash<auto> cond) { return p.updateRecords({"Title": "x"}, cond); };
        ConditionTable::checkUnreadable(self, "DELETE-RECORDS-ERROR", "Count", 10, 11, del, changes);
        ConditionTable::checkUnreadable(self, "UPDATE-RECORDS-ERROR", "Count", 10, 11, upd, changes);
        ConditionTable::checkUnreadable(self, "DELETE-RECORDS-ERROR", "DueDate", 2026-01-15T10:00:00Z,
            2026-02-01T00:00:00Z, del, changes);
        ConditionTable::checkUnreadable(self, "UPDATE-RECORDS-ERROR", "DueDate", 2026-01-15T10:00:00Z,
            2026-02-01T00:00:00Z, upd, changes);
    }

    testLogicalOperators() {
%ifdef NoJson
        testSkip("no json module");
%endif
        DirectProvider p(new RestClientIo({"url": url, "data": "json", "validator": NOTHING}));
        handler.items = (getItem(),);
        on_exit remove handler.items;
        foreach string dpql in ("@Title == 'Alpha' && @Link.bogus != 'x'", "@Title == 'x' || !(@Link.bogus == 'x')",
                "!(@Link.Url.x == 'x')", "@Title == 'Alpha' && @NoSuchCol != 'x'")  {
            handler.reset();
            assertThrows("WHERE-ERROR", "field", sub () {
                p.deleteDirect(DataProvider::parseDpqlExpression(dpql));
            }, NOTHING, dpql);
            assertEq(0, handler.item_gets.size() + handler.mutations.size(), dpql);
        }
        assertEq(1, p.deleteDirect(DataProvider::parseDpqlExpression("@Title == 'x' || @Link.Url != 'x'")));
    }

    testMarker() {
%ifdef NoJson
        testSkip("no json module");
%endif
        SharePointRecordTableDataProvider p = makeProvider();
        hash<auto> item = getItem();
        item.fields += {"Title": ConditionTable::Marker, "Count": ConditionTable::Marker,
            "DueDate": ConditionTable::Marker};
        handler.items = (item,);
        on_exit remove handler.items;
        ConditionTable::checkMarker(self, "delete", <ConditionData>{
            "text": <ConditionField>{"name": "Title"},
            "number": <ConditionField>{"name": "Count"},
            "date": <ConditionField>{"name": "DueDate"},
        }, int sub (hash<auto> cond) { return p.deleteRecords(cond); });
    }
}
