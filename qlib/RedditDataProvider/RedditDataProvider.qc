# Copyright 2026 Qore Technologies, s.r.o. SPDX-License-Identifier: MIT

public namespace RedditDataProvider {

#! Root of the Reddit provider tree
public class RedditDataProvider inherits AbstractDataProvider {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "reddit",
            "desc": "Read, publish and moderate Reddit contributions",
            "type": "RedditDataProvider",
            "supports_children": True,
            "children_can_support_apis": True,
            "constructor_options": {
                "connection": <DataProviderOptionInfo>{
                    "display_name": "Reddit connection",
                    "short_desc": "A Reddit REST connection",
                    "desc": "The Reddit OAuth2 connection used for API requests",
                    "type": AbstractDataProviderType::get(new Type("RedditDataProvider::RedditRestConnection")),
                },
            },
        };
    }

    private {
        RestClientIo::RestClientIo client;
    }

    constructor(*hash<auto> options) {
        hash<auto> opts = checkOptions("CONSTRUCTOR-ERROR", ProviderInfo.constructor_options, options);
        client = opts.connection.getAsync();
    }

    constructor(RedditRestConnection conn) {
        client = conn.getAsync();
    }

    constructor(RestClientIo::RestClientIo client) {
        self.client = client;
    }

    string getName() {
        return ProviderInfo.name;
    }

    *string getDesc() {
        return ProviderInfo.desc;
    }

    #! Sets the logger of the data provider and of its REST client
    /** The REST client gets the logger only if the calling code may give it to it (see
        @ref Logger::LoggerWrapper::mayGiveLoggerTo() "LoggerWrapper::mayGiveLoggerTo()"), and keeps its logger
        otherwise

        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change the logger
        of a data provider that its sandbox did not create (see
        @ref Logger::LoggerWrapper::setLogger() "LoggerWrapper::setLogger()")
    */
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (client,));
    }

    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    private *list<string> getChildProviderNamesImpl() {
        return keys RedditActions;
    }

    private *AbstractDataProvider getChildProviderImpl(string name) {
        if (exists RedditActions{name}) {
            return new RedditActionProvider(client, name);
        }
    }
}

#! A single Reddit API operation
public class RedditActionProvider inherits AbstractDataProvider {
    private {
        RestClientIo::RestClientIo client;
        string name;
        hash<auto> spec;
        HashDataType input;
    }

    constructor(RestClientIo::RestClientIo client, string name) {
        self.client = client;
        self.name = name;
        spec = RedditActions{name};
        input = new HashDataType("Reddit-" + name).addQoreFields(spec.fields);
    }

    string getName() {
        return name;
    }

    *string getDesc() {
        return spec.desc;
    }

    #! Sets the logger of the data provider and of its REST client
    /** The REST client gets the logger only if the calling code may give it to it (see
        @ref Logger::LoggerWrapper::mayGiveLoggerTo() "LoggerWrapper::mayGiveLoggerTo()"), and keeps its logger
        otherwise

        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change the logger
        of a data provider that its sandbox did not create (see
        @ref Logger::LoggerWrapper::setLogger() "LoggerWrapper::setLogger()")
    */
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (client,));
    }

    private hash<DataProviderInfo> getStaticInfoImpl() {
        return <DataProviderInfo>{
            "name": name,
            "desc": spec.desc,
            "type": "RedditActionProvider",
            "supports_request": True,
        };
    }

    private *AbstractDataProviderType getRequestTypeImpl() {
        return input;
    }

    private *AbstractDataProviderType getResponseTypeImpl() {
        return spec.output;
    }

    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        hash<auto> result = request(req ?? {});
        # doRequest() validates the input only. Reject partial data before it
        # reaches callers and keep server-supplied values out of the error.
        try {
            return spec.output.acceptsValue(result);
        } catch (hash<ExceptionInfo> ex) {
            throw "REDDIT-RESPONSE-ERROR", "Invalid response for " + name;
        }
    }

    private checkErrors(auto body) {
        if (body.typeCode() == NT_HASH && (body.error || body.json.errors || body.errors)) {
            throw "REDDIT-API-ERROR", "Reddit rejected the " + name + " request";
        }
    }

    private hash<auto> request(hash<auto> args) {
        if (exists spec.fields.subreddit && args.subreddit !~ /\A[A-Za-z0-9_]+\z/) {
            throw "REDDIT-INPUT-ERROR", "Expected one subreddit name without r/";
        }
        if (exists spec.fields.id && (args.id !~ /\At[13]_[a-z0-9]+\z/
                || (name == "get-post" && args.id !~ /^t3_/) || (name == "get-comment" && args.id !~ /^t1_/))) {
            throw "REDDIT-INPUT-ERROR", "Expected one Reddit fullname of the requested kind";
        }
        foreach string key in ("q", "title", "text") {
            if (exists spec.fields{key} && args{key} !~ /\S/) {
                throw "REDDIT-INPUT-ERROR", key + " must contain text";
            }
        }
        if (exists args.limit && (args.limit < 1 || args.limit > 100)) {
            throw "REDDIT-INPUT-ERROR", "Limit must be between 1 and 100";
        }
        if (spec.write) {
            return publish(args);
        }

        string path;
        hash<auto!> query = {"raw_json": 1};
        switch (name) {
            case "get-post":
            case "get-comment":
                path = "/api/info";
                query.id = args.id;
                break;
            case "get-subreddit":
                path = "/r/" + args.subreddit + "/about";
                break;
            case "list-post-flair":
                path = "/r/" + args.subreddit + "/api/link_flair_v2";
                break;
            case "list-new-posts":
                path = "/r/" + args.subreddit + "/new";
                break;
            case "search-posts":
                path = "/search";
                query.type = "link";
                query.q = args.q;
                break;
            case "search-subreddits":
                path = "/subreddits/search";
                query.q = args.q;
                break;
            case "list-inbox":
                path = "/message/inbox";
                break;
            default:
                throw "REDDIT-INPUT-ERROR", "Unknown Reddit action";
        }
        foreach string key in ("limit", "after") {
            if (exists spec.fields{key} && exists args{key}) {
                query{key} = args{key};
            }
        }
        auto body = client.restGet(path + "?" + mime_get_form_urlencoded_string(query)).body;
        checkErrors(body);
        if (name == "list-post-flair") {
            if (body.typeCode() != NT_LIST) {
                throw "REDDIT-RESPONSE-ERROR", "Expected a list of flair templates";
            }
            foreach auto template in (body) {
                if (template.typeCode() != NT_HASH || !template.id.val()) {
                    throw "REDDIT-RESPONSE-ERROR", "Invalid flair template";
                }
            }
            return {"templates": body};
        }
        if (body.typeCode() != NT_HASH || body.data.typeCode() != NT_HASH) {
            throw "REDDIT-RESPONSE-ERROR", "Expected Reddit data";
        }
        hash<auto> result = body.data;
        if (name == "get-subreddit") {
            if (!result.display_name.val()) {
                throw "REDDIT-RESPONSE-ERROR", "Expected a subreddit name";
            }
            return result;
        }
        if (result.children.typeCode() != NT_LIST) {
            throw "REDDIT-RESPONSE-ERROR", "Expected a Reddit listing";
        }
        list<auto> items = ();
        foreach auto child in (result.children) {
            if (child.typeCode() != NT_HASH || child.data.typeCode() != NT_HASH) {
                throw "REDDIT-RESPONSE-ERROR", "Invalid listing item";
            }
            hash<auto> item = child.data;
            if (name == "get-post" || name == "get-comment") {
                if (item.name == args.id && item.body != "[deleted]" && item.selftext != "[deleted]"
                        && item.removed_by_category != "deleted") {
                    return {"found": True, "record": item};
                }
            } else {
                push items, item;
            }
        }
        if (name == "get-post" || name == "get-comment") {
            return {"found": False};
        }
        return {"items": items, "after": result.after, "before": result.before};
    }

    private hash<auto> publish(hash<auto> args) {
        hash<auto> form;
        string path;
        switch (name) {
            case "submit-text-post":
                path = "/api/submit";
                form = {"api_type": "json", "kind": "self", "sr": args.subreddit, "title": args.title,
                    "text": args.text};
                break;
            case "reply":
                path = "/api/comment";
                form = {"api_type": "json", "thing_id": args.id, "text": args.text};
                break;
            case "approve":
                path = "/api/approve";
                form = {"id": args.id};
                break;
            default:
                throw "REDDIT-INPUT-ERROR", "Unknown Reddit action";
        }
        auto body = client.restDoRawRequest("POST", path, mime_get_form_urlencoded_string(form),
            {"Content-Type": MimeTypeFormUrlEncoded, "Accept": MimeTypeJson}).body;
        if (body.typeCode() != NT_HASH) {
            throw "REDDIT-RESPONSE-ERROR", "Expected a Reddit response object";
        }
        checkErrors(body);
        if (name == "approve") {
            if (body) {
                throw "REDDIT-RESPONSE-ERROR", "Unexpected approval response";
            }
            return {"id": args.id};
        }
        auto record = name == "reply" ? body.json.data.things[0].data : body.json.data;
        if ((name == "reply" && record.name !~ /\At1_[a-z0-9]+\z/)
                || (name == "submit-text-post" && record.name !~ /\At3_[a-z0-9]+\z/)) {
            throw "REDDIT-RESPONSE-ERROR", "Expected the fullname of the published contribution";
        }
        return {"name": record.name, "url": record.url};
    }
}
}
