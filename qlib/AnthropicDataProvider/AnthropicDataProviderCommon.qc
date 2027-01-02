# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AnthropicDataProvider module definition

/* AnthropicDataProviderCommon.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the AnthropicDataProvider module
public namespace AnthropicDataProvider {
#! Conversation context store for persisting message context
/** Implementations must return and accept a hash compatible with:
        - \c messages (list, required) - message history
        - \c system (string, optional) - system prompt
        - \c metadata (hash, optional)
    The returned hash is used to prepend previous messages for multi-turn conversations.

    @par Example: subclass implementation
    @code{.py}
class MyContextStore inherits AnthropicConversationContextStore {
    *hash<auto> loadContext(string key) {
        return get_from_store(key);
    }

    nothing saveContext(string key, hash<auto> ctxt) {
        save_to_store(key, ctxt);
    }
}
    @endcode

    @par Example: callback-based store
    @code{.py}
AnthropicConversationContextStoreCallbacks store(
    *hash<auto> sub (string key) { return get_from_store(key); },
    nothing sub (string key, hash<auto> ctxt) { save_to_store(key, ctxt); }
);
    @endcode
*/
public class AnthropicConversationContextStore {
    #! Loads conversation context for the given key
    /** @param key an opaque identifier for the conversation (for example user id, session id, or workflow id)

        @return a context hash or @ref nothing if no context is available

        @note the returned hash should include at least \c messages
    */
    abstract *hash<auto> loadContext(string key);

    #! Saves conversation context for the given key
    /** @param key an opaque identifier for the conversation
        @param ctxt the context hash to persist (see class description for supported keys)

        @return nothing
    */
    abstract nothing saveContext(string key, hash<auto> ctxt);
}

#! Conversation context store with callbacks
public class AnthropicConversationContextStoreCallbacks inherits AnthropicConversationContextStore {
    private {
        *code<*hash<auto>(string)> load_cb;
        *code<nothing(string, hash<auto>)> save_cb;
    }

    #! Creates the callback store
    constructor(code<*hash<auto>(string)> load_cb, code<nothing(string, hash<auto>)> save_cb) {
        self.load_cb = load_cb;
        self.save_cb = save_cb;
    }

    #! Loads conversation context for the given key
    *hash<auto> loadContext(string key) {
        if (load_cb) {
            return load_cb(key);
        }
        return;
    }

    #! Saves conversation context for the given key
    nothing saveContext(string key, hash<auto> ctxt) {
        if (save_cb) {
            save_cb(key, ctxt);
        }
    }
}

#! The Anthropic data provider common base class
/** Uses RestClientIo for async-capable multiplexed HTTP connections.
*/
public class AnthropicDataProviderCommon inherits DataProvider::AbstractDataProvider {
    public {
        #! The default Anthropic URL
        const DefaultAnthropicUrl = "https://api.anthropic.com/";

        #! The default Anthropic API version
        const DefaultAnthropicApiVersion = "v1";

        #! Constructor options
        const ConstructorOptions = {
            "apikey": <DataProviderOptionInfo>{
                "display_name": "Anthropic API key",
                "short_desc": "The API key required to communicate with Anthropic servers",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The Anthropic API key used for authentication; sent as the `x-api-key` header",
                "sensitive": True,
            },
            "restclient": <DataProviderOptionInfo>{
                "display_name": "REST client",
                "short_desc": "The REST client object to use",
                "type": AbstractDataProviderType::get(
                    new Type("RestClientIo::RestClientIo"), NOTHING, {
                        DTT_ClientOnly: True,
                    }),
                "desc": "The REST client object to use",
            },
            "restclient_options": <DataProviderOptionInfo>{
                "display_name": "REST client options",
                "short_desc": "The options to use when creating a REST client",
                "type": AbstractDataProviderType::get(AutoHashType, NOTHING, {
                    DTT_ClientOnly: True,
                }),
                "desc": "Options to the RestClientIo constructor; only used if a RestClientIo object is created for "
                    "a call",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
            "api": <DataProviderOptionInfo>{
                "display_name": "API version",
                "short_desc": "The API version to use",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The API version to use",
                "default_value": DefaultAnthropicApiVersion,
            },
            "conversation_context_store": <DataProviderOptionInfo>{
                "display_name": "Conversation context store",
                "short_desc": "Optional store for persisting message conversation context",
                "type": AbstractDataProviderType::get(
                    new Type("AnthropicConversationContextStore"), NOTHING, {
                        DTT_ClientOnly: True,
                    }),
                "desc": "Optional conversation context store used to load and save conversation state",
            },
        };

        #! IO errors for REST retries
        const RetrySet = {
            "SOCKET-SSL-ERROR": True,
            "SOCKET-CLOSED": True,
        };

        #! Max retries
        const MaxIoRetries = 5;
    }

    private {
        #! The REST client object for API calls (async-capable)
        *RestClientIo::RestClientIo rest;

        #! Optional conversation context store
        *AnthropicConversationContextStore conversation_context_store;
    }

    #! Creates the object from a RestClientIo client
    constructor(RestClientIo::RestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (copts.restclient) {
            rest = copts.restclient;
        }
        if (copts.conversation_context_store) {
            conversation_context_store = copts.conversation_context_store;
        }

        if (!rest) {
            if (!copts.apikey) {
                throw "CONSTRUCTOR-ERROR", "missing 'apikey' argument for Anthropic API communication";
            }
            hash<auto> opts;
            opts += copts.restclient_options + {
                "api": copts.api,
                "apikey": copts.apikey,
            };
            rest = new AnthropicRestClient::AnthropicRestClientIo(opts);
        }
    }

    #! Sets the conversation context store
    /**
        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change
        the conversation context store of an object that its sandbox did not create (see
        @ref Qore::SandboxManager::checkObjectOwnedByCaller() "SandboxManager::checkObjectOwnedByCaller()")
    */
    setConversationContextStore(*AnthropicConversationContextStore store) {
        # the state can be shared with other owners (issue 7035)
        SandboxManager::checkObjectOwnedByCaller(self, "change the conversation context store of");
        conversation_context_store = store;
    }

    #! Returns the conversation context store
    *AnthropicConversationContextStore getConversationContextStore() {
        return conversation_context_store;
    }

    #! Returns the REST client object
    *RestClientIo::RestClientIo getRestClient() {
        return rest;
    }

    #! Sets the logger of the data provider and of its REST client
    /** The REST client gets the logger only if the calling code may give it to it (see
        @ref Logger::LoggerWrapper::mayGiveLoggerTo() "LoggerWrapper::mayGiveLoggerTo()"), and keeps its logger
        otherwise; a client that was given to the data provider gets the logger too, for all of its users

        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change the logger
        of a data provider that its sandbox did not create (see
        @ref Logger::LoggerWrapper::setLogger() "LoggerWrapper::setLogger()")
    */
    setLogger(*LoggerInterface logger) {
        # the owner check, then the REST client (read once here), which gets the logger only if the caller may give it
        # to it, and the logger of the provider, which its child providers get: all or nothing
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }

    #! Returns information on supported reference data
    /** @return a hash of supported reference data; keys in the hash returned are supported in calls to
        \c getReferenceData()

        @since DataProvider 3.0
    */
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "models": True,
            "skills": True,
            "files": True,
        };
    }

    #! Returns reference data of the given kind if available
    /** @param type the unique type name of the reference data
        @param action_opts an optional hash of action options when called when working with an app action

        @return a list of allowed values for this data

        @since DataProvider 3.0
    */
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        switch (type) {
            case "models": return getReferenceModels();
            case "skills": return getReferenceSkills();
            case "files": return getReferenceFiles();
        }
    }

    #! Returns available models
    private *list<hash<AllowedValueInfo>> getReferenceModels() {
        list<hash<AllowedValueInfo>> rv;
        try {
            foreach hash<auto> model in (doRestCommand("GET", "models").body."data") {
                string desc = model.display_name ?? model.id;
                rv += <AllowedValueInfo>{
                    "display_name": model.display_name ?? model.id,
                    "short_desc": desc,
                    "desc": desc,
                    "value": model.id,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::ERROR, "getReferenceModels: %s", log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available skills (both Anthropic-provided and custom)
    /** Values are encoded as \c "{type}/{skill_id}" strings (e.g. \c "anthropic/pptx",
        \c "custom/skill_abc123").
    */
    private *list<hash<AllowedValueInfo>> getReferenceSkills() {
        list<hash<AllowedValueInfo>> rv;
        try {
            # fetch Anthropic-provided skills
            foreach hash<auto> skill in (doRestCommand("GET", "skills?source=anthropic", NOTHING,
                    SkillsBetaHeader).body."data") {
                rv += <AllowedValueInfo>{
                    "display_name": skill.display_title ?? skill.id,
                    "short_desc": skill.display_title ?? skill.id,
                    "value": "anthropic/" + skill.id,
                };
            }
            # fetch custom skills
            foreach hash<auto> skill in (doRestCommand("GET", "skills?source=custom", NOTHING,
                    SkillsBetaHeader).body."data") {
                rv += <AllowedValueInfo>{
                    "display_name": skill.display_title ?? skill.id,
                    "short_desc": skill.display_title ?? skill.id,
                    "value": "custom/" + skill.id,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::ERROR, "getReferenceSkills: %s", log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available files
    private *list<hash<AllowedValueInfo>> getReferenceFiles() {
        list<hash<AllowedValueInfo>> rv;
        try {
            foreach hash<auto> file in (doRestCommand("GET", "files", NOTHING,
                    FilesBetaHeader).body."data") {
                string display = file.filename ?? file.id;
                rv += <AllowedValueInfo>{
                    "display_name": display,
                    "short_desc": display,
                    "value": file.id,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::ERROR, "getReferenceFiles: %s", log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Makes a REST call and returns the response; handles rate limit and I/O errors
    private hash<auto> doRestCommand(string method, string path, auto body, *hash<auto> hdr) {
        int retries = 0;
        while (True) {
            try {
                if (isDebugEnabled()) {
                    debug("REST %y %y body: %s", method, http_mask_url(path), http_get_value_summary(body));
                }
                switch (method.upr()) {
                    case "GET":
                        return rest.restGet(path, hdr);
                    case "POST":
                        return rest.restPost(path, body, hdr);
                    case "PUT":
                        return rest.restPut(path, body, hdr);
                    case "PATCH":
                        return rest.restPatch(path, body, hdr);
                    case "DELETE":
                        return rest.restDel(path, body, hdr);
                    default:
                        return rest.restDoRequest(method, path, body, hdr);
                }
            } catch (hash<ExceptionInfo> ex) {
                bool read_only = method == "POST" && path == "messages/count_tokens";
                if (retry(ex, \retries, method, read_only)) {
                    continue;
                }
                rethrow ex.err, sprintf("%s (request path: %y)", ex.desc,
                    get_exception_arg_hash(ex.arg).request_path ?? path), ex.arg;
            }
        }
    }

    #! Returns True if the error indicates that the operation should be retried
    private bool retry(hash<ExceptionInfo> ex, reference<int> retries, string method,
            bool read_only = False) {
        # nothing is retried while retries are suppressed (see DataProviderRetryUtil::runWithoutRetries())
        if (DataProviderRetryUtil::retriesSuppressed()
                || !RestClientIo::RestClientIo::canRepeatRequest(method, ex, read_only)) {
            return False;
        }
        # retry on I/O errors
        if (DataProviderRetryUtil::isRetriableTransportError(ex, RetrySet)) {
            if (++retries == MaxIoRetries) {
                LoggerWrapper::error("Maximum retries exceeded (%d)", retries);
                return False;
            }
            warn("Technical error making REST call: %s; retrying", log_get_masked_exception_summary(ex));
            return True;
        }
        # retry on rate limit (429)
        if (ex.err == "REST-RESPONSE-ERROR" && ex.arg.status_code == 429) {
            if (++retries == MaxIoRetries) {
                LoggerWrapper::error("Maximum retries exceeded (%d)", retries);
                return False;
            }
            # use retry-after header if available
            *string retry_after = ex.arg.headers."retry-after";
            int wait_secs = retry_after.val() ? retry_after.toInt() : (1 << retries);
            warn("Rate limited (429); waiting %d second(s) before retry %d", wait_secs, retries);
            sleep(wait_secs);
            return True;
        }
        return False;
    }

    #! Keep a resource ID inside one URL path segment
    private static string resourceId(string id) {
        if (!trim(id) || id == "." || id == ".." || id =~ /[\s\/\\?#%]/) {
            throw "INVALID-REQUEST", "Expected a single nonempty Anthropic resource ID";
        }
        return encode_url(id, True);
    }

    #! Uploads a skill via multipart/form-data with a generated SKILL.md file
    /** @param method the HTTP method (POST for both a skill and a new version)
        @param path the API path (e.g. "skills" or "skills/{id}")
        @param skill_md the SKILL.md file content
        @param display_title the display title for the skill
        @param skill_name the directory name used for the uploaded SKILL.md file

        @return a hash with the response body

        @throw PART-ERROR the skill name contains a NUL, CR or LF character
    */
    private hash<auto> doMultipartSkillUpload(string method, string path, string skill_md,
            *string display_title, string skill_name) {
        # secret URL path segments of the client are masked in every exception that leaves this method, which sends
        # its request through the connection manager rather than through the request methods of the client
        # (qore#8799)
        on_error {
            *hash<auto> mex = rest
                ? MaskingLoggerWrapper::maskHandledException($1, auto sub (hash<ExceptionInfo> ex) {
                    return rest.maskDiagnosticException(ex);
                })
                : NOTHING;
            if (exists mex) {
                # the exceptions chained to it are masked too (qoretechnologies/qore#8755)
                set_masked_chain(mex.next);
                rethrow mex.err, mex.desc, mex.arg;
            }
        }
        # the part headers are written by the Mime module, which refuses a filename with a NUL, CR or LF character
        # (PART-ERROR) and escapes it, so a skill name cannot add a part header or a parameter (qore#9094)
        # SKILL.md file — filename must include skill name as directory prefix
        string filename = skill_name + "/SKILL.md";
        Mime::MultiPartFormDataMessage mpmsg();
        # A skill version accepts only files.
        if (exists display_title) {
            mpmsg.addPart(display_title, "display_title");
        }
        mpmsg.addPart(skill_md, "files[]", filename, "text/markdown");
        hash<MessageInfo> mh = mpmsg.getMsgAndHeaders();
        binary msg = mh.body;

        # build headers
        hash<auto> hdr = map {$1.key.lwr(): $1.value}, rest.getDefaultHeaders().pairIterator();
        hdr += SkillsBetaHeader;
        hdr."content-type" = mh.hdr."Content-Type";

        # build full path with API version prefix (e.g. /v1/skills)
        *string base = rest.getConnectionPath();
        string full_path;
        if (base.val() && base != "/") {
            base =~ s/\/+$//;
            if (base !~ /^\//) {
                base = "/" + base;
            }
            full_path = base + "/" + path;
        } else {
            full_path = "/" + path;
        }
        int retries = 0;
        while (True) {
            try {
                # the names that the client declared sensitive are given with the request, as the manager can be
                # shared with other clients
                hash<auto> raw = rest.getConnectionManager().request(rest.getUrl(),
                    method, full_path, hdr, msg, NOTHING, True,
                    rest.limitRequestOptions(<HttpClientIo::HttpClientRequestOptions>{
                        "sensitive_headers": rest.getSensitiveHeaders(),
                    }));
                # parse response
                int status = raw.status_code;
                if (status >= 400) {
                    throw "ANTHROPIC-SKILL-ERROR", sprintf("HTTP %d: %s", status, raw.body);
                }
                return {"body": parse_json(raw.body, json_peer_parse_options())};
            } catch (hash<ExceptionInfo> ex) {
                if (retry(ex, \retries, method)) {
                    continue;
                }
                rethrow;
            }
        }
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_CLIENT;
    }

    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        return rest
            ? rest.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True) : False;
    }
}
}
