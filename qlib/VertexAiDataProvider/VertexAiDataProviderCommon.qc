# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore VertexAiDataProvider common base class

/* VertexAiDataProviderCommon.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the VertexAiDataProvider module
public namespace VertexAiDataProvider {
#! Common base for Vertex AI data providers
/** Resolves a GCP access token via @ref gcpauthintro "GcpAuth" before
    every request so cached tokens are refreshed automatically when within
    the safety window.
*/
public class VertexAiDataProviderCommon inherits DataProvider::AbstractDataProvider {
    public {
        const DefaultRegion = "us-central1";
        const DefaultScopes = ("https://www.googleapis.com/auth/cloud-platform",);

        const ConstructorOptions = {
            "gcp_project_id": <DataProviderOptionInfo>{
                "display_name": "GCP project ID",
                "short_desc": "GCP project owning the Vertex AI workload",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "GCP project ID (required); with a `restclient`, only the requests to Vertex AI need it",
            },
            "gcp_region": <DataProviderOptionInfo>{
                "display_name": "GCP region",
                "short_desc": "Vertex AI region",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "Vertex AI region (e.g. `us-central1`, `europe-west4`); "
                    "the URL is built as "
                    "`https://{region}-aiplatform.googleapis.com`",
                "default_value": DefaultRegion,
            },
            "gcp_sa_json": <DataProviderOptionInfo>{
                "display_name": "Service-account key",
                "short_desc": "The text of the service account's JSON key file",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "The key of a GCP service account: the whole text of the JSON key file that Google Cloud "
                    "creates for the service account, pasted here.\n\nIf this option is set, then "
                    "`gcp_sa_json_path` is ignored",
                "sensitive": True,
            },
            "gcp_sa_json_path": <DataProviderOptionInfo>{
                "display_name": "Service-account JSON location",
                "short_desc": "Location of a GCP service-account JSON key file",
                "type": AbstractDataProviderType::get(StringOrNothingType, NOTHING, {
                    DTT_FromLocation: True,
                }),
                "desc": "Location of a GCP service-account JSON key file, read via "
                    "the `FileLocationHandler` module "
                    "(a bare path or any registered scheme: `file://`, `http(s)://`, "
                    "`sftp://`, ...); ignored if `gcp_sa_json` is set; without both, Application Default Credentials "
                    "resolution runs (`GOOGLE_APPLICATION_CREDENTIALS` env var, "
                    "`~/.config/gcloud/application_default_credentials.json`, or the "
                    "GCE/GKE/Cloud-Run metadata server)",
                "sensitive": True,
            },
            "gcp_model_locations": <DataProviderOptionInfo>{
                "display_name": "Model locations",
                "short_desc": "The location each listed model must be processed in",
                "type": AbstractDataProviderTypeMap."*hash",
                "desc": "Model names mapped to the Vertex AI location their requests must be processed in; a request "
                    "for a listed model is refused unless its location is `gcp_region`. This is not checked for "
                    "requests with an address of your own",
            },
            "gcp_quota_project_id": <DataProviderOptionInfo>{
                "display_name": "GCP quota project ID",
                "short_desc": "Billing/quota project for the x-goog-user-project header",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "GCP billing/quota project; when set it is sent as the `x-goog-user-project` header",
            },
            "gcp_scopes": <DataProviderOptionInfo>{
                "display_name": "GCP OAuth2 scopes",
                "short_desc": "OAuth2 scopes to request",
                "type": AbstractDataProviderType::get(SoftAutoListOrNothingType),
                "desc": "OAuth2 scopes to request; default is "
                    "`https://www.googleapis.com/auth/cloud-platform`",
            },
            "restclient": <DataProviderOptionInfo>{
                "display_name": "REST client",
                "short_desc": "Pre-built RestClientIo to use",
                "type": AbstractDataProviderType::get(
                    new Type("RestClientIo::RestClientIo"), NOTHING, {
                        DTT_ClientOnly: True,
                    }),
                "desc": "Pre-built RestClientIo; when provided, the GCP "
                    "options are ignored; the token exchange takes its trust options and its setting that "
                    "turns TLS verification on",
            },
            "tls_options": <DataProviderOptionInfo>{
                "display_name": "TLS options",
                "short_desc": "The TLS client options of the REST client that the data provider creates",
                "type": AbstractDataProviderTypeMap."*hash",
                "desc": "The TLS client options of the REST client that the data provider creates when no `restclient` "
                    "is given: "
                    "`ssl_verify_cert`, `ssl_verify_mode`, `accept_all_certs`, `ssl_ca_file`, `ssl_ca_path`, "
                    "`ssl_trust_store`, `ssl_pinned_cert`, `ssl_cert_path`, `ssl_cert_data`, `ssl_cert_der`, "
                    "`ssl_key_path`, `ssl_key_data`, `ssl_key_der` and `ssl_key_password` (see "
                    "`HttpClientIo::HttpClientTlsOptions`); other keys are ignored, and an option with a value of "
                    "the wrong type raises `HTTPCLIENT-OPTION-ERROR`, which names the option but not its value.  "
                    "The settings apply to the origin of the client's URL: the token requests of the service account "
                    "and a request to another origin (ex: a redirect) verify their server with the trust options only; "
                    "without a verification setting, the server's TLS certificate and host name are verified "
                    "as the process-wide TLS verification mode says, which verifies them by default",
                "sensitive": True,
            },
        };
    }

    private {
        #! The project, if the connection has one; every request to Vertex AI needs it
        *string project_id;
        string region = DefaultRegion;
        #! The key of a service account; the location is not used then
        *string sa_json;
        *string sa_json_path;
        list<string> scopes;
        #! Model name to the location that its requests must be processed in
        hash<string, string> model_locations = {};
        #! The project that quota and billing are attributed to, if it is not the one of the key
        *string quota_project_id;
        #! The TLS options of the token exchange: the credential TLS options of the REST client
        *hash<auto> token_tls;
    }

    private:internal {
        #! the REST client that makes the requests
        /** A derived class gets it with getRestClient(), but cannot replace the one of another object, which gets the
            requests with a login
        */
        *RestClientIo::RestClientIo rest;

        #! the permission to replace the references in the credential location, if there is one
        transient *EnvReferenceProof env_proof;
    }

    constructor(RestClientIo::RestClientIo rest, *string project_id,
            *string region, *string sa_json_path, *list<string> scopes, *string sa_json,
            *hash<string, string> model_locations, *string quota_project_id) {
        self.rest = rest;
        # with the pin of the client's connection manager, also of a shared one, which turns verification on
        # (qore#8723)
        token_tls = rest.getCredentialTlsOptions();
        self.project_id = project_id;
        if (region.val()) {
            self.region = region;
        }
        # the code that creates the object may hand on the permission to replace the references in the location
        env_proof = EnvReferenceProof::takeGranted(sa_json_path);
        # a reference to an environment variable is refused for the code that creates the object; the location is not
        # used with a key
        if (!sa_json.val() && sa_json_path.val() && !env_proof) {
            FileLocationHandler::checkEnvironmentReferences(sa_json_path);
        }
        self.sa_json_path = sa_json_path;
        self.sa_json = sa_json;
        self.scopes = scopes ?? DefaultScopes;
        self.model_locations = model_locations ?? {};
        self.quota_project_id = quota_project_id;
    }

    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        # the client of a connection without a project can be used for its other requests; those to Vertex AI are
        # refused
        if (!copts.gcp_project_id.val() && !copts.restclient) {
            throw "CONSTRUCTOR-ERROR",
                "VertexAiDataProvider requires 'gcp_project_id'";
        }
        project_id = copts.gcp_project_id;
        region = copts.gcp_region ?? DefaultRegion;
        model_locations = VertexAiRestClient::checkLocationOptions(copts, region);
        quota_project_id = copts.gcp_quota_project_id;
        sa_json = VertexAiRestClient::getServiceAccountKey(copts);
        # the code that creates the object may hand on the permission to replace the references in the location
        env_proof = EnvReferenceProof::takeGranted(copts.gcp_sa_json_path);
        # a reference to an environment variable is refused for the code that creates the object; the location is not
        # used with a key
        if (!sa_json.val() && copts.gcp_sa_json_path.val() && !env_proof) {
            FileLocationHandler::checkEnvironmentReferences(copts.gcp_sa_json_path);
        }
        sa_json_path = copts.gcp_sa_json_path;
        list<auto> raw_scopes = copts.gcp_scopes ?? DefaultScopes;
        scopes = ();
        foreach auto s in (raw_scopes) {
            push scopes, s;
        }
        if (copts.restclient) {
            rest = copts.restclient;
        } else {
            string url = VertexAiRestClient::vertexApiUrl(region);
            # the TLS client options of the tls_options option; the server's TLS certificate and host name are
            # verified unless they opt out, with the system's CA certificates without trust options (qore#9130)
            rest = new RestClientIo::RestClientIo(RestClient::rest_service_tls_options({"url": url, "data": "json"}
                + HttpClientIo::http_client_tls_client_options(copts.tls_options)));
        }
        # with the pin of the client's connection manager, also of a shared one, which turns verification on
        # (qore#8723)
        token_tls = rest.getCredentialTlsOptions();
    }

    #! Returns the REST client that makes the requests
    *RestClientIo::RestClientIo getRestClient() {
        return rest;
    }

    #! Returns the client that the object uses, also if a derived class overrides getRestClient()
    final private *RestClientIo::RestClientIo getOwnRestClient() {
        return rest;
    }

    #! Returns the REST client for the action "Make an API call"
    /** The client is a member for internal use only, which the default implementation does not find
    */
    private *object getRestClientForGenericCallImpl() {
        return rest;
    }

    #! Hands the permission for the credential location on to a child provider that the calling code creates
    /** @return an object to keep in a local variable until the child was created, or nothing
    */
    private *EnvReferenceGrant grantEnvReferences() {
        *hash<ImmediateCallerInfo> caller = env_proof ? SandboxManager::getImmediateCaller() : NOTHING;
        return caller && !caller.restricted ? env_proof.grant() : NOTHING;
    }

    #! Returns the GCP project ID, or @ref nothing if the connection has none
    *string getProjectId() { return project_id; }
    string getRegion()    { return region; }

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

    #! Returns the Authorization header with a fresh GCP access token, and the header with the quota project, if any
    /** The host's permission for the credential location is not used if code that a sandbox governs calls the method.
        A request that such code makes through a data provider of the host has it if the \c DataProvider module calls
        the implementation (\c doRequestImpl()); a class that implements the public method calls getRequestAuthHeader()

        @throw VERTEX-AI-CONFIG-ERROR the address of the client is not one with HTTPS
    */
    private hash<auto> getAuthHeader() {
        *hash<ImmediateCallerInfo> caller = env_proof ? SandboxManager::getImmediateCaller() : NOTHING;
        return getAuthHeaderIntern(caller && !caller.restricted ? True : False);
    }

    #! Returns the headers of getAuthHeader() for a request that the code of this module sends with them
    /** Reserved for the code of this module, which gives no header to the code that calls it: the permission is used
        for whichever code makes the request

        @throw PERMISSION-DENIED the object is not the token of @ref VertexAiModuleAccess
        @throw VERTEX-AI-CONFIG-ERROR the address of the client is not one with HTTPS
    */
    final private hash<auto> getRequestAuthHeader(object access) {
        VertexAiModuleAccess::check(access);
        return getAuthHeaderIntern(exists env_proof);
    }

    private:internal hash<auto> getAuthHeaderIntern(bool permitted) {
        VertexAiRestClient::checkTokenUrl(rest.getUrl());
        # the token exchange carries credentials to another server: it takes the credential TLS options of the REST
        # client, also of a client object given by the caller (qore#8724), and its proxy
        *hash<auto> proxy = rest.getCredentialProxyOptions();
        string token = sa_json.val()
            ? GcpAuth::getAccessTokenInfoFromServiceAccountKey(sa_json, scopes, proxy, token_tls).access_token
            : (permitted
                ? env_proof.readWith(sa_json_path, string sub (string location) {
                    return GcpAuth::getAccessToken(location, scopes, proxy, token_tls);
                })
                : GcpAuth::getAccessToken(sa_json_path, scopes, proxy, token_tls));
        return VertexAiRestClient::vertexAuthHeaders(token, quota_project_id);
    }

    #! Returns the Vertex AI path for the given publisher model + action suffix
    /** @param publisher e.g. \c "google", \c "anthropic", \c "meta"
        @param model the model name (e.g. \c "gemini-3.5-flash-lite",
            \c "text-embedding-005")
        @param suffix the action suffix (e.g. \c "generateContent",
            \c "predict")

        @throw VERTEX-AI-CONFIG-ERROR there is no project, or the model must be processed in another location
    */
    private string getVertexPath(string publisher, string model, string suffix) {
        if (!project_id.val()) {
            throw "VERTEX-AI-CONFIG-ERROR", "requests to Vertex AI need the project: set the option gcp_project_id of "
                "the connection to the ID of the GCP project";
        }
        VertexAiRestClient::checkModelLocation(model_locations, model, region);
        return sprintf(
            "/v1/projects/%s/locations/%s/publishers/%s/models/%s:%s",
            encode_url(project_id, True),
            encode_url(region, True),
            encode_url(publisher, True),
            encode_url(model, True),
            suffix);
    }
}

#! The access of this module's code to the headers with a login for the requests that it sends
/** Not exported: only the code of this module can name it, and so get its token
*/
class VertexAiModuleAccess {
    private:internal {
        #! the token
        static object token = new Mutex();
    }

    #! Raises an exception if the given object is not the token
    /** @throw PERMISSION-DENIED the object is not the token
    */
    static check(object access) {
        if (access !== token) {
            throw "PERMISSION-DENIED", "this method of a Vertex AI data provider is reserved for the code of the "
                "VertexAiDataProvider module";
        }
    }

    #! Returns the token, for a call of a method that only takes it and does not give it to other code
    static object get() {
        return token;
    }
}
}
