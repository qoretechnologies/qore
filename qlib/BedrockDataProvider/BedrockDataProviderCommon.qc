# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore BedrockDataProvider common base class

/* BedrockDataProviderCommon.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the BedrockDataProvider module
public namespace BedrockDataProvider {
#! Routes Bedrock control-plane and runtime paths to their regional endpoints
/** Both endpoints use the same SigV4 service name.  A single routing client lets schema-derived runtime actions use
    control-plane reference-data listings without leaking endpoint selection into action implementations.

    The control-plane client shares the connection manager of the runtime client unless the runtime's requests are
    checked with a pinned certificate (\c ssl_pinned_cert of the client or of its shared connection manager) or the
    runtime's manager does not verify its server (\c accept_all_certs, or a \c ssl_verify_mode without
    \c SSL_VERIFY_PEER) or presents a client certificate (\c client_cert, \c client_pk): the pin, the opt-out and the
    client certificate are given for the runtime server, so a control-plane endpoint of another origin gets a
    connection manager of its own
    (@ref HttpClientIo::HttpClientConnectionManager::copyForOtherOrigin() "copyForOtherOrigin()"), with the proxy,
    timeouts, limits, redirect and other settings of the runtime's manager, and its TLS options without the pin,
    without a verification opt-out and without the client certificate (see
    @ref RestClient::rest_tls_options_for_url() "rest_tls_options_for_url()");
    when the runtime's manager has no trust option, the control plane is verified with the trust options of the
    client (see @ref RestClientIo::RestClientIo::getTlsOptionsForUrl() "getTlsOptionsForUrl()"), and always verified,
    whatever the process-wide TLS verification mode (qore#8723, qore#9124).

    The control-plane client signs its requests with the credentials that the runtime client resolved, also the
    temporary credentials of a role that it assumed (\c aws_role_arn): it makes no credential exchange of its own.

    The control-plane client is created once, with the router, by the code that creates the router; the choice between
    a copy of the runtime's manager and the runtime's manager itself is made then.  Code that may not copy the
    runtime's manager (code that a sandbox restricts and that does not own it, code restricted from the \c NETWORK
    functional domain, or code for which the manager is bound to the runtime's target) does not get a copy: the
    control-plane client of a router that it creates uses the runtime's
    manager, which checks the control-plane requests with the runtime's pin and binding, when it pins a certificate; a
    runtime's manager that does not verify its server or that presents a client certificate is not used for the
    control plane, and the router is not created (\c PERMISSION-DENIED).  @ref close() closes the idle connections of
    the control plane's own manager without shutting it down, so the control plane stays usable.  The logger and the
    URL path mask set on the router (setLogger(), setUrlPathMask()) are set on the control-plane client too.
*/
public class BedrockEndpointRestClientIo inherits AwsRestClient::AwsRestClientIo {
    public {
        #! The options of the runtime client with which the control-plane client would resolve credentials itself
        const ControlCredentialOptions = ("aws_keyid", "aws_secret", "aws_token", "aws_role_arn",
            "aws_role_session_name", "aws_external_id", "aws_sts_endpoint", "aws_sts_region", "aws_duration_seconds");
    }

    private {
        #! Control-plane client, which shares this client's connection manager unless the manager pins the runtime's
        #! certificate
        *AwsRestClient::AwsRestClientIo control;

        #! The connection manager of the control-plane client when it does not share this client's manager
        *HttpClientIo::HttpClientConnectionManager control_mgr;

        #! Retains the supplied manager's owner for this router and every child action using it
        *AwsRestClient::AwsRestClientIo source_client;
    }

    #! Creates a routing client
    /** @param opts AWS REST client options for the runtime endpoint
        @param shared_mgr optional shared connection manager
        @param source_client optional client owning the shared manager; retained for this router's lifetime

        @throw AWSRESTCLIENT-ERROR for invalid AWS client options
    */
    constructor(hash<auto> opts, *HttpClientIo::HttpClientConnectionManager shared_mgr,
            *AwsRestClient::AwsRestClientIo source_client)
            : AwsRestClient::AwsRestClientIo(opts + (source_client ? {"url_path_mask_source": source_client} : {}),
                shared_mgr) {
        self.source_client = source_client;
        string control_url = opts.bedrock_control_url
            ?? BedrockRestClient::BedrockRestConnection::getControlPlaneUrl(getUrl());
        if (control_url != getUrl()) {
            # the control plane signs its requests with the credentials of the runtime client, which resolved them
            # (from the environment, the instance metadata or an STS AssumeRole exchange made with the TLS options of
            # a credential exchange of the runtime client); the control-plane client makes no credential exchange of
            # its own, which would not have the runtime's TLS options (qore#8723)
            hash<auto> creds = {"aws_keyid": aws_keyid, "aws_secret": aws_secret};
            if (aws_token.val()) {
                creds.aws_token = aws_token;
            }
            # the control-plane client masks as this client does, from before it sends a request (qore#8810)
            createControl(opts - ("bedrock_control_url", "url_path_mask_source") - RestClient::ServiceTlsOptions
                - ControlCredentialOptions + creds + {"url": control_url, "url_path_mask_source": self});
        }
    }

    #! Lowers the highest maximum size of a response body of this client and of its control-plane client
    /** See @ref RestClientIo::RestClientIo::limitMaxResponseBodySize()

        @param limit the limit in bytes, which must be positive

        @throw HTTPCLIENT-OPTION-ERROR \a limit is not positive

        @since BedrockDataProvider 1.13
    */
    limitMaxResponseBodySize(int limit) {
        AwsRestClient::AwsRestClientIo::limitMaxResponseBodySize(limit);
        # the control-plane client is made after the constructor of the parent class, with the limit of this client
        if (control) {
            control.limitMaxResponseBodySize(limit);
        }
    }

    #! Closes all connections of this client and the idle connections of its control-plane client
    /** As with @ref RestClientIo::RestClientIo::close() "RestClientIo::close()", the connections of a shared
        connection manager given to the constructor are not closed; the idle connections of the control plane's own
        connection manager (see @ref BedrockDataProvider::BedrockEndpointRestClientIo "BedrockEndpointRestClientIo")
        are, without shutting that manager down, so that the control plane stays usable; code that may not change the
        state of that manager (code that a sandbox restricts and that does not own it) does not close them
    */
    close() {
        on_exit {
            if (control_mgr) {
                try {
                    control_mgr.closeIdleConnections();
                } catch (hash<ExceptionInfo> ex) {
                    # code that may not change the state of the manager does not close its connections, as
                    # RestClientIo::close() does not close a shared manager
                    if (ex.err != "PERMISSION-DENIED") {
                        rethrow;
                    }
                }
            }
        }
        AwsRestClient::AwsRestClientIo::close();
    }

    #! Sets the logger of this client and of its control-plane client
    /** The logger is set on the control-plane client first: the router and its control-plane client are created by
        the same code, so a caller that may not set it is refused before anything is changed.  The two are not set
        atomically: concurrent calls can leave the router and its control-plane client with the loggers of different
        calls

        @copydoc RestClientIo::RestClientIo::setLogger()
    */
    setLogger(*LoggerInterface logger) {
        if (control) {
            Logger::LoggerWrapper::setLoggerOf(control, logger, self);
        }
        AwsRestClient::AwsRestClientIo::setLogger(logger);
    }

    #! Sets the URL path mask of this client and of its control-plane client
    /** The mask is set on the control-plane client first: the router and its control-plane client are created by the
        same code, so a caller that may not set it is refused before anything is changed.  The two are not set
        atomically: concurrent calls can leave the router and its control-plane client with the masks of different
        calls; the exceptions of the control-plane requests are masked with the router's mask too (see
        @ref RestClientIo::RestClientIo::maskDiagnosticException() "maskDiagnosticException()")

        @copydoc RestClientIo::RestClientIo::setUrlPathMask()
    */
    setUrlPathMask(*code<string(string)> mask) {
        if (control) {
            # with host authority where the host changes this client (qore#10247)
            setHeldUrlPathMask(control, mask);
        }
        AwsRestClient::AwsRestClientIo::setUrlPathMask(mask);
    }

    #! Returns a copy of this client for another URL, whose control-plane client has the URL path mask of this client
    /** @copydoc RestClientIo::RestClientIo::copyWithUrl()
    */
    RestClient::AbstractRestClient copyWithUrl(string new_url) {
        RestClient::AbstractRestClient copy = AwsRestClient::AwsRestClientIo::copyWithUrl(new_url);
        # the copy has the mask of this client (RestClientIo::copyWithUrl()), which its control-plane client gets
        # too; the exceptions of its control-plane requests are masked with the copy's mask in any case
        if (copy instanceof BedrockEndpointRestClientIo) {
            cast<BedrockEndpointRestClientIo>(copy).inheritControlUrlPathMask();
        }
        return copy;
    }

    #! Gives the control-plane client of a copy of this client the URL path mask of the copy
    /** The mask is given with @ref RestClientIo::RestClientIo::inheritUrlPathMaskFrom() "inheritUrlPathMaskFrom()",
        the mechanism of the clients derived from a client, so that the mask is never given out (qore#8810): on the
        connection manager of the copy, which the control-plane client shares unless it has a manager of its own, the
        registration of the copy's mask is copied with no caller check; nothing is done if the copy has no mask.

        Code that may not change the mask of the control-plane client or register the mask with the control plane's
        own connection manager (code that a sandbox restricts and that does not own them, which copies a client lent
        to it) leaves the control-plane client without it: its exceptions are masked by the router.  That this is
        safe rests on two assumptions:
        - in the cases refused, the control plane's manager is the shared manager of the host, with which the mask
          of the copied client is registered already (RestClientIo::copyWithUrl() registers it for the copy without
          a caller check), so that the manager masks what it logs
        - the control-plane client (an AWS REST client) logs no request paths itself, at the client level, where
          only its own mask would apply
    */
    private:internal inheritControlUrlPathMask() {
        if (!control) {
            return;
        }
        try {
            # with host authority where the host copies this client (qore#10247)
            inheritHeldUrlPathMask(control);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "PERMISSION-DENIED" && ex.err != "SANDBOX-OBJECT-ACCESS-ERROR") {
                rethrow;
            }
        }
    }

    #! Sends a request to the endpoint owning its path
    /** @param method HTTP method
        @param path request path
        @param body request body
        @param hdr optional request headers
        @return the REST response
    */
    hash<RestClient::RestResponseInfo> restDoRequest(string method, string path, auto body,
            *hash<auto> hdr) {
        *AwsRestClient::AwsRestClientIo c = getControl(path);
        if (!c) {
            return AwsRestClient::AwsRestClientIo::restDoRequest(method, path, body, hdr);
        }
        # the exceptions of the control plane are masked with the URL path mask of the router
        on_error {
            *hash<auto> mex = MaskingLoggerWrapper::maskHandledException($1, auto sub (hash<ExceptionInfo> ex) {
                return maskDiagnosticException(ex);
            });
            if (exists mex) {
                # the exceptions chained to it are masked too (qoretechnologies/qore#8755)
                set_masked_chain(mex.next);
                rethrow mex.err, mex.desc, mex.arg;
            }
        }
        *hash<auto> call_opts = getPendingCallOptions();
        return call_opts
            ? c.restDoRequestWithOptions(method, path, body, hdr, call_opts)
            : c.restDoRequest(method, path, body, hdr);
    }

    #! Sends a pre-serialized request to the endpoint owning its path
    /** @param method HTTP method
        @param path request path
        @param body pre-serialized request body
        @param hdr optional request headers
        @return the REST response
    */
    hash<RestClient::RestResponseInfo> restDoRawRequest(string method, string path, *data body,
            *hash<auto> hdr) {
        *AwsRestClient::AwsRestClientIo c = getControl(path);
        if (!c) {
            return AwsRestClient::AwsRestClientIo::restDoEncodedRawRequest(method, path, body, hdr);
        }
        # the exceptions of the control plane are masked with the URL path mask of the router
        on_error {
            *hash<auto> mex = MaskingLoggerWrapper::maskHandledException($1, auto sub (hash<ExceptionInfo> ex) {
                return maskDiagnosticException(ex);
            });
            if (exists mex) {
                # the exceptions chained to it are masked too (qoretechnologies/qore#8755)
                set_masked_chain(mex.next);
                rethrow mex.err, mex.desc, mex.arg;
            }
        }
        return c.restDoEncodedRawRequest(method, path, body, hdr);
    }

    #! Routes an explicit target to the endpoint owning its path
    /** @copydoc RestClient::AbstractRestClient::restDoRequestTarget() */
    hash<RestClient::RestResponseInfo> restDoRequestTarget(string method,
            hash<RestClient::RestRequestTarget> target, auto body, *hash<auto> hdr) {
        *AwsRestClient::AwsRestClientIo c = getControl(target.path);
        if (!c) {
            return AwsRestClient::AwsRestClientIo::restDoRequestTarget(method, target, body, hdr);
        }
        # the exceptions of the control plane are masked with the URL path mask of the router
        on_error {
            *hash<auto> mex = MaskingLoggerWrapper::maskHandledException($1, auto sub (hash<ExceptionInfo> ex) {
                return maskDiagnosticException(ex);
            });
            if (exists mex) {
                # the exceptions chained to it are masked too (qoretechnologies/qore#8755)
                set_masked_chain(mex.next);
                rethrow mex.err, mex.desc, mex.arg;
            }
        }
        return c.restDoRequestTarget(method, target, body, hdr);
    }

    #! Routes an explicit schema target while preserving SigV4 encoded-path handling
    /** @copydoc RestClient::AbstractRestClient::restDoRawRequestTarget() */
    hash<RestClient::RestResponseInfo> restDoRawRequestTarget(string method,
            hash<RestClient::RestRequestTarget> target, *data body, *hash<auto> hdr) {
        *AwsRestClient::AwsRestClientIo c = getControl(target.path);
        if (!c) {
            return AwsRestClient::AwsRestClientIo::restDoEncodedRawRequestTarget(method, target, body, hdr);
        }
        # the exceptions of the control plane are masked with the URL path mask of the router
        on_error {
            *hash<auto> mex = MaskingLoggerWrapper::maskHandledException($1, auto sub (hash<ExceptionInfo> ex) {
                return maskDiagnosticException(ex);
            });
            if (exists mex) {
                # the exceptions chained to it are masked too (qoretechnologies/qore#8755)
                set_masked_chain(mex.next);
                rethrow mex.err, mex.desc, mex.arg;
            }
        }
        return c.restDoEncodedRawRequestTarget(method, target, body, hdr);
    }

    #! Returns the control-plane client for a path of the control plane, or @ref nothing for a runtime path
    private:internal *AwsRestClient::AwsRestClientIo getControl(string path) {
        return BedrockEndpointRestClientIo::isRuntimePath(path) ? NOTHING : control;
    }

    #! Creates the control-plane client in the constructor
    /** @param control_opts the options of the control-plane client, without its TLS options
    */
    private:internal createControl(hash<auto> control_opts) {
        # the TLS options of the control-plane endpoint: a certificate pinned for the runtime server is not given to
        # a control-plane endpoint of another origin, nor is a verification opt-out (qore#8723, qore#9124)
        hash<auto> tls_opts = getTlsOptionsForUrl(control_opts.url);
        HttpClientIo::HttpClientConnectionManager mgr = getConnectionManager();
        hash<auto> mgr_tls = mgr.getTlsOptions();
        # a manager that does not verify its server does so for the runtime's origin only, and presents its client
        # certificate to the runtime's origin only (qore#9124)
        bool mgr_opt_out = mgr.hasTlsVerificationOptOut();
        bool mgr_cert = mgr.hasClientCertificate();
        if (!mgr.hasOriginBoundTlsOptions()
                || HttpUtil::HttpRedirectFollower::isSameOrigin(getUrl(), control_opts.url)) {
            control_mgr = NOTHING;
            control = new AwsRestClient::AwsRestClientIo(control_opts + tls_opts, mgr);
            return;
        }
        # the manager checks every server with its pin, does not verify its server, or presents a client certificate
        # to every server, so the control-plane client of another origin gets a manager of its own: a copy of the
        # runtime's manager for another origin, with its proxy, timeouts, limits and other settings, whose TLS
        # options are those of the runtime's manager for another origin, without its client certificate; the trust
        # options of the client apply when the manager has none
        if (!mgr_tls{RestClient::ServiceTlsTrustOptions}.empty()) {
            tls_opts -= RestClient::ServiceTlsTrustOptions;
        }
        try {
            control_mgr = mgr.copyForOtherOrigin(RestClient::rest_tls_options_for_url(tls_opts + mgr_tls, getUrl(),
                control_opts.url));
        } catch (hash<ExceptionInfo> ex) {
            # a manager that does not verify its server, or that presents a client certificate, is not used for the
            # control plane (qore#9124)
            if (ex.err != "PERMISSION-DENIED" || mgr_opt_out || mgr_cert) {
                rethrow;
            }
            # the code that creates the router may not copy the runtime's manager (code that a sandbox restricts and
            # that does not own it, code restricted from the network, or code for which the manager is bound to the
            # runtime's target): the control plane uses the runtime's manager, as the code may use it, which checks
            # the control-plane server with the pin and the binding of the runtime (fail closed)
            control_mgr = NOTHING;
            control = new AwsRestClient::AwsRestClientIo(control_opts, mgr);
            return;
        }
        # the TLS settings are those of the manager
        control = new AwsRestClient::AwsRestClientIo(control_opts, control_mgr);
    }

    #! Returns true for paths belonging to the Bedrock Runtime service
    private static bool isRuntimePath(string path) {
        return path =~ /^\/?(?:async-invoke(?:\/|\?|$)|guardrail\/|guardrail-checks\/|model\/)/;
    }

    #! Preserves the supplied manager's owner when the router is copied
    private RestClient::AbstractRestClient copySelf(hash<auto> opts) {
        return new BedrockEndpointRestClientIo(opts, getConnectionManager(), source_client);
    }
}

#! The Bedrock data provider common base class
/** Wraps an @ref AwsRestClient::AwsRestClientIo configured for the
    \c bedrock-runtime service so subproviders can issue signed REST calls
    against \c bedrock-runtime.\{region\}.amazonaws.com without
    re-implementing SigV4.
*/
public class BedrockDataProviderCommon inherits DataProvider::AbstractDataProvider {
    public {
        #! Default Bedrock runtime hostname pattern
        const DefaultRuntimeHostPattern = "bedrock-runtime.%s.amazonaws.com";

        #! Constructor options
        const ConstructorOptions = {
            "aws_region": <DataProviderOptionInfo>{
                "display_name": "AWS region",
                "short_desc": "The AWS region for Bedrock runtime calls",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The AWS region for Bedrock runtime calls (e.g. `us-east-1`)",
            },
            "aws_keyid": <DataProviderOptionInfo>{
                "display_name": "AWS access key ID",
                "short_desc": "AWS access key ID for SigV4 signing",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "AWS access key ID for SigV4 signing; omit to use the "
                    "standard AWS credential chain (env vars / ECS task-role / "
                    "IMDSv2 / STS AssumeRole)",
            },
            "aws_secret": <DataProviderOptionInfo>{
                "display_name": "AWS secret access key",
                "short_desc": "AWS secret access key for SigV4 signing",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "AWS secret access key for SigV4 signing",
                "sensitive": True,
            },
            "aws_token": <DataProviderOptionInfo>{
                "display_name": "AWS session token",
                "short_desc": "STS-issued temporary session token",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "STS-issued temporary session token (when using "
                    "temporary credentials)",
                "sensitive": True,
            },
            "aws_role_arn": <DataProviderOptionInfo>{
                "display_name": "STS role ARN",
                "short_desc": "Optional STS AssumeRole ARN",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "Optional STS AssumeRole ARN — when set, the data "
                    "provider performs an AssumeRole call with the base "
                    "credentials and uses the returned temporary credentials",
            },
            "aws_role_session_name": <DataProviderOptionInfo>{
                "display_name": "STS role session name",
                "short_desc": "Optional name for the assumed-role session",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "Session name sent to AWS STS when `aws_role_arn` is set.",
                "default_value": "qore-sdk-session",
            },
            "aws_external_id": <DataProviderOptionInfo>{
                "display_name": "STS external ID",
                "short_desc": "Optional external ID required by the role",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "External ID sent to AWS STS when the target role requires one.",
                "sensitive": True,
            },
            "aws_sts_endpoint": <DataProviderOptionInfo>{
                "display_name": "STS endpoint",
                "short_desc": "Optional AWS STS endpoint override",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "Optional AWS STS endpoint override for tests or private AWS-compatible environments.",
            },
            "aws_sts_region": <DataProviderOptionInfo>{
                "display_name": "STS region",
                "short_desc": "Optional AWS STS region",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "AWS region used for STS AssumeRole signing and endpoint selection (defaults to `us-east-1`).",
            },
            "aws_duration_seconds": <DataProviderOptionInfo>{
                "display_name": "STS session duration",
                "short_desc": "STS AssumeRole session duration in seconds",
                "type": AbstractDataProviderTypeMap."*int",
                "desc": "Session duration in seconds requested from AWS STS AssumeRole (900 to 43200; default 3600).",
            },
            "aws_imds_disabled": <DataProviderOptionInfo>{
                "display_name": "Disable instance metadata",
                "short_desc": "Disable ECS and EC2 instance-role credential lookup",
                "type": AbstractDataProviderTypeMap."*bool",
                "desc": "Set to `True` to disable ECS task-role and EC2 IMDSv2 credential lookup.",
                "default_value": False,
            },
            "aws_imds_url": <DataProviderOptionInfo>{
                "display_name": "Instance metadata endpoint",
                "short_desc": "Optional EC2 instance metadata endpoint override",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "Optional IMDSv2 endpoint override for tests or private environments.",
            },
            "aws_imds_timeout": <DataProviderOptionInfo>{
                "display_name": "Instance metadata timeout",
                "short_desc": "Credential metadata timeout in milliseconds",
                "type": AbstractDataProviderTypeMap."*int",
                "desc": "Connection and response timeout for ECS and IMDS credential requests, in milliseconds.",
            },
            "runtime_url": <DataProviderOptionInfo>{
                "display_name": "Runtime endpoint",
                "short_desc": "Optional Bedrock Runtime endpoint override",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "Optional Bedrock Runtime endpoint override for private or AWS-compatible environments.",
            },
            "control_url": <DataProviderOptionInfo>{
                "display_name": "Control-plane endpoint",
                "short_desc": "Optional Bedrock control-plane endpoint override",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "Optional Bedrock control-plane endpoint override for private or AWS-compatible environments.",
            },
            "restclient": <DataProviderOptionInfo>{
                "display_name": "REST client",
                "short_desc": "Pre-built AwsRestClientIo to use",
                "type": AbstractDataProviderType::get(
                    new Type("AwsRestClient::AwsRestClientIo"), NOTHING, {
                        DTT_ClientOnly: True,
                    }),
                "desc": "A pre-built AwsRestClientIo to use; when provided, "
                    "the credential options above are ignored",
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
                    "The settings apply to the origin of the runtime URL: the control-plane client, a request to "
                    "another origin (ex: a redirect) and the credential requests verify their server with the trust "
                    "options only; without a verification setting, the server's TLS certificate and host name are "
                    "verified "
                    "as the process-wide TLS verification mode says, which verifies them by default",
                "sensitive": True,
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
        *AwsRestClient::AwsRestClientIo rest;
    }

    #! Creates the object from a pre-built AwsRestClientIo
    /** @param rest AWS client whose credentials and connection manager are retained

        @throw AWSRESTCLIENT-ERROR if a routing client cannot be constructed from the supplied options
    */
    constructor(AwsRestClient::AwsRestClientIo rest) {
        if (rest instanceof BedrockEndpointRestClientIo) {
            self.rest = rest;
        } else {
            hash<auto> opts = rest.getConstructorOptions();
            # the object created for restricted calling code holds the logger in a RestrictedLogger (A2;
            # update_options is kept for borrowers)
            opts = Logger::LoggerWrapper::restrictLogger(opts);
            self.rest = new BedrockEndpointRestClientIo(opts, rest.getConnectionManager(), rest);
        }
    }

    #! Creates the object from constructor options
    /** @param options provider and AWS authentication options

        @throw CONSTRUCTOR-ERROR if the options are invalid or omit both <tt>aws_region</tt> and <tt>restclient</tt>
        @throw AWSRESTCLIENT-ERROR if the AWS client options are invalid
    */
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (copts.restclient) {
            AwsRestClient::AwsRestClientIo supplied = copts.restclient;
            if (supplied instanceof BedrockEndpointRestClientIo) {
                rest = supplied;
            } else {
                hash<auto> ropts = supplied.getConstructorOptions();
                # the object created for restricted calling code holds the logger in a RestrictedLogger (A2;
                # update_options is kept for borrowers)
                ropts = Logger::LoggerWrapper::restrictLogger(ropts);
                rest = new BedrockEndpointRestClientIo(ropts, supplied.getConnectionManager(), supplied);
            }
            return;
        }
        if (!copts.aws_region.val()) {
            throw "CONSTRUCTOR-ERROR",
                "BedrockDataProvider requires 'aws_region' when no 'restclient' is supplied";
        }
        # the region builds the host that the signed requests go to
        AwsRestClient::AwsRestClientBase::checkRegionName(copts.aws_region);
        # the options have values of different types (ex: aws_imds_disabled, the TLS options), so the hash must
        # not take the narrow type of the literal
        hash<auto!> opts = {
            "url": copts.runtime_url
                ?? "https://" + sprintf(DefaultRuntimeHostPattern, copts.aws_region),
            "aws_region": copts.aws_region,
            "aws_service": "bedrock",
        };
        foreach string key in (BedrockRestClient::BedrockAwsCredentialOptions) {
            if (exists copts{key}) {
                opts{key} = copts{key};
            }
        }
        if (copts.control_url.val()) {
            opts.bedrock_control_url = copts.control_url;
        }
        # the TLS client options of the tls_options option; the server's TLS certificate and host name are verified
        # unless they opt out; the control-plane client takes them for its origin (qore#9130)
        rest = new BedrockEndpointRestClientIo(opts + HttpClientIo::http_client_tls_client_options(copts.tls_options));
    }

    #! Returns the REST client
    /** @return the routing AWS REST client used by this provider */
    *AwsRestClient::AwsRestClientIo getRestClient() {
        return rest;
    }

    #! Accepts a LoggerInterface object for logging (or clears it)
    /** @param logger logger to use, or @ref nothing to clear logging */
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }

    #! Makes a REST call against the Bedrock runtime with retry on transient errors
    private hash<auto> doRestCommand(string method, string path, auto body, *hash<auto> hdr) {
        int retries = 0;
        while (True) {
            try {
                # Curated providers already encode the model ID as a URI segment, just like schema actions.
                return rest.restDoRawRequest(method.upr(), path, exists body ? binary(make_json(body)) : NOTHING,
                    {"Content-Type": MimeTypeJson, "Accept": MimeTypeJson} + (hdr ?? {}));
            } catch (hash<ExceptionInfo> ex) {
                if (DataProviderRetryUtil::isRetriableTransportError(ex, RetrySet)
                        && RestClientIo::RestClientIo::canRepeatRequest(method, ex) && ++retries < MaxIoRetries) {
                    warn("Bedrock transient error: %s; retrying", log_get_masked_exception_summary(ex));
                    continue;
                }
                if (ex.err == "REST-RESPONSE-ERROR" && ex.arg.status_code == 429
                        && RestClientIo::RestClientIo::canRepeatRequest(method, ex)
                        && !DataProviderRetryUtil::retriesSuppressed() && ++retries < MaxIoRetries) {
                    int wait_secs = 1 << retries;
                    warn("Bedrock rate-limited; waiting %ds before retry %d", wait_secs, retries);
                    sleep(wait_secs);
                    continue;
                }
                rethrow ex.err,
                    sprintf("%s (path: %y)", ex.desc, get_exception_arg_hash(ex.arg).request_path ?? path),
                    ex.arg;
            }
        }
    }
}
}
