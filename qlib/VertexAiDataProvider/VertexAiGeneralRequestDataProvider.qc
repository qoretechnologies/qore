# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore VertexAiGeneralRequestDataProvider class

/* VertexAiGeneralRequestDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Signs the requests of a general data provider for REST connections, where the caller gives the address
/** The description and the types are those of the general data provider.  Each request goes to the server of the
    client, which refuses the address of another one; it gets the access token and the quota project as the requests of
    @ref VertexAiGenerateContentDataProvider do, unless its own headers have them, or the client signs in by itself.
    If neither the connection nor the server has a login, the request is sent as it is, ex: to a gateway that signs in.

    @since VertexAiDataProvider 1.2
*/
public class VertexAiGeneralRequestDataProvider inherits VertexAiDataProviderCommon {
    private:internal {
        #! Makes the requests; it gets them with a login, so a derived class cannot replace that of another object
        DataProvider::AbstractDataProvider provider;
    }

    private {
        #! The description of the general data provider
        hash<DataProviderInfo> info;

        #! The errors that end the calling code or that its own limits cause: they say nothing about a login
        const CallerEndErrors = {
            "THREAD-CANCELLED": True,
            "PROGRAM-INTERRUPTED": True,
            "SANDBOX-TIMEOUT": True,
            "SANDBOX-MEMORY-LIMIT": True,
            "STACK-LIMIT-EXCEEDED": True,
        };
    }

    #! Returns @ref True if an error of the metadata server says that its token cannot be read for the moment
    /** @param ex the exception of
        @ref GcpAuth::getAccessTokenInfoFromMetadataServer() "getAccessTokenInfoFromMetadataServer()"

        @return @ref True if the server has answered that it is busy or has an error.  Without an answer there is no
        metadata server, and an answer such as 404 means that the machine has no service account

        @since VertexAiDataProvider 1.3
    */
    static bool isPassingError(hash<ExceptionInfo> ex) {
        *int status = ex.arg.typeCode() == NT_HASH ? ex.arg.status_code : NOTHING;
        return status == 408 || status == 429 || status >= 500;
    }

    #! Creates the object
    /** @param provider the general data provider, which uses \a rest

        See @ref VertexAiDataProviderCommon for the other arguments
    */
    constructor(DataProvider::AbstractDataProvider provider, RestClientIo::RestClientIo rest, *string project_id,
            *string region, *string sa_json_path, *list<string> scopes, *string sa_json,
            *hash<string, string> model_locations, *string quota_project_id)
            : VertexAiDataProviderCommon(rest, project_id, region,
                sa_json_path, scopes, sa_json, model_locations, quota_project_id) {
        self.provider = provider;
        info = provider.getInfo();
    }

    string getName() {
        return info.name;
    }

    #! Sets the logger of the data provider, of its REST client, and of the general data provider
    /** As @ref VertexAiDataProviderCommon::setLogger(), also for the general data provider: all or nothing

        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change the logger
        of a data provider that its sandbox did not create (see
        @ref Logger::LoggerWrapper::setLogger() "LoggerWrapper::setLogger()")
    */
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (getOwnRestClient(), provider));
    }

    setDebugCollector(*AbstractDebugInfoCollector collector) {
        VertexAiDataProviderCommon::setDebugCollector(collector);
        provider.setDebugCollector(collector);
    }

    #! Makes the request with the access token and the quota project
    /** The general data provider checks the request.  The login is that of the connection: getAuthHeader() of a derived
        class is not called
    */
    auto doRequest(auto req, *hash<auto> request_options) {
        if (req.typeCode() != NT_HASH || (req.hdr && req.hdr.typeCode() != NT_HASH)) {
            return provider.doRequest(req, request_options);
        }
        # the names of the headers in the request; their case is not significant
        *hash<string, bool> given = map {$1.lwr(): True}, keys req.hdr;
        if (given.authorization || hasOwnLogin() || !hasCredentials()) {
            return provider.doRequest(req, request_options);
        }

        hash<auto> hdr = {};
        foreach hash<auto> i in (getRequestAuthHeader(VertexAiModuleAccess::get()).pairIterator()) {
            if (!given{i.key.lwr()}) {
                hdr{i.key} = i.value;
            }
        }
        if (req.hdr) {
            hdr += req.hdr;
        }
        auto rv = provider.doRequest({} + req + {"hdr": hdr}, request_options);
        # the answer of a general data provider can have the headers of the request
        if (rv.typeCode() == NT_HASH && rv."request-headers") {
            rv = {} + rv + {"request-headers": RestClient::RestDiagnostics::headers(rv."request-headers")};
        }
        return rv;
    }

    #! Returns @ref True if the client signs its requests by itself
    /** This is the case with a token, a user name, OAuth2, Kerberos, or an \c Authorization header.  A client with
        other headers of its own, for example with the key of a gateway, has no use for the access token either, unless
        the key of a service account is given.
    */
    private bool hasOwnLogin() {
        RestClientIo::RestClientIo rest = getRestClient();
        hash<auto> login = rest.getOAuth2Options();
        if (login.token.val() || login.username.val() || (login.oauth2_grant_type ?? "none") != "none") {
            return True;
        }
        foreach string name in (keys rest.getDefaultHeaders()) {
            if (name.lwr() == "authorization") {
                return True;
            }
        }
        hash<auto> opts = rest.getConstructorOptions();
        return opts.negotiate_auth || (opts.headers && !sa_json.val() && !sa_json_path.val());
    }

    #! Returns @ref True if there are credentials for the access token: of the connection, or of the server
    private bool hasCredentials() {
        if (sa_json.val() || sa_json_path.val() || GcpAuth::resolveCredentialLocation().val()) {
            return True;
        }
        # a server in Google Cloud has its login from the metadata server; the token is cached
        try {
            GcpAuth::getAccessTokenInfoFromMetadataServer(scopes, NOTHING, token_tls);
        } catch (hash<ExceptionInfo> ex) {
            if (CallerEndErrors{ex.err}) {
                rethrow;
            }
            if (isPassingError(ex)) {
                rethrow ex.err, sprintf("the login of the server cannot be read from Google Cloud's metadata server "
                    "for the moment, so the request is not sent: %s", ex.desc), ex.arg;
            }
            # any other error, also one of a network policy, means that there is no login
            return False;
        }
        return True;
    }

    #! It uses the REST client of its parent, which has the general API call already
    private bool hasGenericApiCallChildImpl() {
        return False;
    }

    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() {
        return provider.getRequestType();
    }

    private *DataProvider::AbstractDataProviderType getRequestTypeWithDataImpl(auto req) {
        return provider.getRequestTypeWithData(req);
    }

    private *DataProvider::AbstractDataProviderType getRequestTypeWithOptionsImpl(*hash<auto> options) {
        return provider.getRequestTypeWithOptions(options);
    }

    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() {
        return provider.getResponseType();
    }

    private hash<DataProviderInfo> getStaticInfoImpl() {
        return info;
    }
}
}
