# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file UrlDownloader.qc downloads URLs to files

/*  UrlDownloader.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Main namespace for the UrlDownloader module
public namespace UrlDownloader {
#! Downloads URLs to files or to an output stream
/** Downloads are made one at a time in the calling thread; connections to HTTP servers are kept open and reused by
    the following downloads from the same server.  A download in progress can be cancelled from another thread with
    @ref cancel().

    @par Example:
    @code{.py}
UrlDownloader dl(<UrlDownloadOptions>{"output_dir": "downloads", "clobber": False});
foreach string url in (urls) {
    hash<UrlDownloadResult> res = dl.download(url);
    printf("%s: %d bytes\n", res.file, res.size);
}
    @endcode
*/
public class UrlDownloader inherits HttpClientIo::AbstractOwnedObjects {
    public {
        #! the \c Accept-Encoding value sent when the \c compressed option is set
        const AcceptEncoding = "gzip, deflate, br, zstd";

        #! the file name used when a URL has no file name
        const DefaultFileName = "index.html";

        #! the maximum size of the data read from a location at once
        const ReadChunkSize = 65536;
    }

    private:internal {
        #! the options
        hash<UrlDownloadOptions> opts;

        #! the client certificate and key, if any
        *SSLCertificate client_cert;
        *SSLPrivateKey client_key;

        #! the connection manager options of the TLS client options of HttpClientIo::HttpClientTlsOptions (qore#9130)
        hash<auto> tls_mgr_opts = {};

        #! True if the code that created the downloader is restricted from the file system (qore#6980): its downloads
        #! cannot write files (the \c output and \c output_dir options, or the default output file)
        bool creator_fs_restricted;

        #! the connection managers; closed with the downloader
        DownloadManagers mgrs();

        #! protects the members below
        Mutex m();

        #! the ID of the thread running a download, if any
        *int tid;

        #! the stream of the download in progress, if any
        *HttpClientResponseStream stream;

        #! the cancellation scope of the download in progress, if any; cancel() requests it
        *CancellationScope scope;

        #! True once cancel() has been called
        bool cancelled = False;
    }

    #! Creates the object
    /** @param opts the options for downloads

        @throw DOWNLOAD-ERROR an option is invalid; a TLS client option (see @ref urldownloadertls) is named, but not
        its value
        @throw DOWNLOAD-IO-ERROR the client certificate or key cannot be read
        @throw PERMISSION-DENIED the \c client_cert, \c ssl_cert_path or \c ssl_key_path option is given and the
        calling code is restricted from the
        @ref Qore::DOM_FILESYSTEM "FILESYSTEM" functional domain (see @ref Util::check_creator_file_access()), or
        the \c ca_file, \c ca_path, \c ssl_ca_file or \c ssl_ca_path option is given and the calling code is
        restricted from it (see @ref Qore::SandboxManager::isLentToRestricted()
        "SandboxManager::isLentToRestricted()"), as an
        @ref HttpClientIo::HttpClientConnectionManager "HttpClientConnectionManager" that is created with CA
        certificate locations refuses it
        @note The paths of the options are the creator's: a downloader whose creator is restricted from the file system
        writes no files (only the \c "-" output to a stream), also for the code that it is lent to, and the
        downloader of a creator that may use the file system writes its files for any code that it is lent to
        @note The client creates its @ref HttpClientIo::HttpClientConnectionManager "connection manager" the first
        time it downloads from a target (and for each proxy), for the code that created the downloader (see
        @ref HttpClientIo::AbstractOwnedObjects "AbstractOwnedObjects"), so that it does not end with the code that
        downloads first (qore#9899).  It has no @ref HttpClientIo::HttpClientCreatorProof "creator proof" (qore#7262,
        qore#7295), so code that lends a downloader to restricted code lends the connections of its manager to any
        target that the network policy of that code's sandbox allows.  To lend a client of a fixed target to
        restricted code, lend a connection object of the ConnectionProvider module, or a RestClientIo (that is not
        given a shared connection manager), WebSocketClient, JsonRpcClientIo, YamlRpcClientIo, McpClient or A2aClient
        client, whose managers stay bound to the target of the client for the borrower
    */
    constructor(*hash<UrlDownloadOptions> opts) {
        self.opts = opts ?? <UrlDownloadOptions>{};
        if (exists self.opts.http_version && !UrlDownloader::getProtocol(self.opts.http_version)) {
            throw "DOWNLOAD-ERROR", sprintf("unsupported HTTP version %y; expecting \"1.1\", \"2\", or \"3\"",
                self.opts.http_version);
        }
        if (self.opts.max_redirects < 0) {
            throw "DOWNLOAD-ERROR", sprintf("invalid maximum number of redirects %d", self.opts.max_redirects);
        }
        if (self.opts.client_key && !self.opts.client_cert) {
            throw "DOWNLOAD-ERROR", "a client key requires a client certificate";
        }
        # the TLS client options by their standard names, checked (qore#9130)
        hash<auto> tls = HttpClientIo::http_client_tls_client_options(self.opts, True, "DOWNLOAD-ERROR");
        # the client certificate is given by the options of one kind only: any of client_cert and client_key with
        # any of the ssl_cert_* and ssl_key_* options is refused, as the key or certificate of a mixed pair would be
        # dropped (qore#9130)
        list<string> cert_opts = ("ssl_cert_path", "ssl_cert_data", "ssl_cert_der", "ssl_key_path", "ssl_key_data",
            "ssl_key_der", "ssl_key_password");
        foreach hash<auto> i in ({"ca_file": ("ssl_ca_file",), "ca_path": ("ssl_ca_path",),
                "client_cert": cert_opts, "client_key": cert_opts}.pairIterator()) {
            if (!self.opts{i.key}) {
                continue;
            }
            foreach string opt in (i.value) {
                if (exists tls{opt}) {
                    throw "DOWNLOAD-ERROR", sprintf("the %y and %y options cannot be given together", i.key, opt);
                }
            }
        }
        # the CA certificate locations are refused to code restricted from the file system when the downloader is
        # created, with the check that a connection manager makes when it is created (as for OneRecordClient), not
        # only when the first download creates one (qore#9130)
        foreach string opt in (("ca_file", "ca_path", "ssl_ca_file", "ssl_ca_path")) {
            if (self.opts{opt} && SandboxManager::isLentToRestricted(DOM_FILESYSTEM)) {
                throw "PERMISSION-DENIED", sprintf("the %s option cannot be used: the calling code may not give an "
                    "HTTP client connection manager CA certificate locations, as it is restricted from the "
                    "FILESYSTEM functional domain", opt);
            }
        }
        if (tls.ssl_cert_path || tls.ssl_key_path) {
            check_creator_file_access("the ssl_cert_path and ssl_key_path options");
        }
        # the paths of the options are the creator's (qore#6980)
        creator_fs_restricted = SandboxManager::isCallerRestricted(DOM_FILESYSTEM);
        if (self.opts.client_cert) {
            check_creator_file_access("the client_cert and client_key options");
            try {
                string cert_pem = ReadOnlyFile::readTextFile(self.opts.client_cert);
                client_cert = new SSLCertificate(cert_pem);
                client_key = new SSLPrivateKey(self.opts.client_key
                    ? ReadOnlyFile::readTextFile(self.opts.client_key)
                    : cert_pem);
            } catch (hash<ExceptionInfo> ex) {
                throw "DOWNLOAD-IO-ERROR", sprintf("cannot load the client certificate: %s: %s", ex.err, ex.desc);
            }
        }
        if (tls) {
            # the client certificate and key are read now; an error names the option, not the location (qore#9124)
            try {
                tls_mgr_opts = ConnectionProvider::HttpConnection::getAsyncTlsManagerOptions(tls);
            } catch (hash<ExceptionInfo> ex) {
                throw "DOWNLOAD-IO-ERROR", sprintf("cannot load the client certificate: %s: %s", ex.err, ex.desc);
            }
        }
    }

    #! Creates a downloader with the options of the original and connections of its own
    /** The code that makes the copy owns it (see @ref HttpClientIo::AbstractOwnedObjects "AbstractOwnedObjects").  A
        download that the original makes at the time is not a download of the copy; the copy of a cancelled downloader
        is cancelled

        @since UrlDownloader 1.3
    */
    copy() {
        mgrs = new DownloadManagers();
        m = new Mutex();
        remove tid;
        remove stream;
        remove scope;
    }

    #! Downloads a URL
    /** A stream given with \a output is not closed

        @param url the URL to download: an \c http, \c https, \c ftp, or \c ftps URL, a URL with a scheme supported
        by @ref FileLocationHandler::FileLocationHandler "FileLocationHandler" (see @ref getSupportedSchemes()), or
        the name of a connection of a supported type, optionally followed by a path (\c "name/path"); for local
        \c file:// URLs, environment variables (\c $VAR, \c ${VAR}, <tt>\$(VAR)</tt>) in the path are substituted via
        @ref Util::substitute_env_vars(), where an undefined variable becomes an empty string and \c $ has no escape
        syntax
        @param listener receives the events of the download, if any
        @param output the stream to write the data to when the \c output option is \c "-"

        @return the result of the download

        @throw DOWNLOAD-* one of the error codes in @ref UrlDownloadErrors, with a @ref UrlDownloadResult hash as
        the exception argument, whose URLs have any password masked and whose \c cause key has the original
        exception: \c PERMISSION-DENIED for an output file of a downloader whose creator is restricted from the file
        system, and for a local file (a \c file:// URL) that the calling code may not read, also when a connection
        name gives it (the URL of a connection that the caller names is the caller's input)

        @throw DOWNLOAD-ERROR also for an \c ftp or \c ftps URL of code restricted from the network (see
            @ref sandbox_caller_domains, <a href="https://github.com/qoretechnologies/qore/issues/6943">issue 6943</a>)
    */
    hash<UrlDownloadResult> download(string url, *UrlDownloadListener listener, *OutputStream output) {
        hash<UrlDownloadResult> res(<UrlDownloadResult>{"url": url});
        int start = clock_getmicros();
        # the download runs in a scope of its own: cancel() requests only it, and its release withdraws only that
        # request, so a cancellation of the thread by anyone else stays pending; it is created before anything is
        # recorded, so that a download that cannot start leaves the object as it was
        *CancellationScope dl_scope;
        try {
            dl_scope = new CancellationScope(NOTHING, "download cancelled");
        } catch (hash<ExceptionInfo> ex) {
            res.cause = ex;
            throw "DOWNLOAD-ERROR", sprintf("%s: the download cannot start: %s: %s",
                mask_diagnostic_url(url), ex.err, ex.desc), getExceptionArg(res);
        }
        {
            AutoLock al(m);
            if (cancelled) {
                throw "DOWNLOAD-CANCELLED", sprintf("%s: the download was cancelled",
                    mask_diagnostic_url(url)), getExceptionArg(res);
            }
            if (tid) {
                throw "DOWNLOAD-ERROR", "a download is already in progress", getExceptionArg(res);
            }
            tid = gettid();
            scope = dl_scope;
        }

        # the output of the download
        DownloadTarget target();
        *hash<ExceptionInfo> err;
        try {
            downloadIntern(url, listener, output, \res, target);
            res.complete = True;
        } catch (hash<ExceptionInfo> ex) {
            err = ex;
        }
        # a cancellation is for this download only: its scope is released, with cancellation deferred, as acquiring
        # the lock is a cancellation point
        defer_thread_cancel(sub () {
            AutoLock al(m);
            remove tid;
            remove stream;
            remove scope;
        });
        dl_scope.release();
        res.elapsed_us = clock_getmicros() - start;

        # the output is closed and moved to its final name, or its partial data is kept or removed
        try {
            target.finish(res.complete || target.isComplete(), keepPartialData(err), \res);
        } catch (hash<ExceptionInfo> ex) {
            if (!err) {
                res.complete = False;
                err = ex;
            }
        }
        if (err) {
            string code = get_download_error_code(err);
            if (code == "DOWNLOAD-CANCELLED") {
                err.desc = "the download was cancelled";
            }
            res.cause = err;
            throw code, sprintf("%s: %s", mask_diagnostic_url(url), err.desc), getExceptionArg(res);
        }
        return res;
    }

    #! Cancels a download in progress, and all further downloads
    /** Can be called from any thread, for example from a signal handler; the download in progress fails with
        \c DOWNLOAD-CANCELLED, and so do all further calls to @ref download()

        @note This method needs no functional domain: also code that may not control threads (see
        @ref Qore::PO_NO_THREAD_CONTROL "PO_NO_THREAD_CONTROL") can call it, as it cancels only the downloads of this
        object, through the @ref cancel_scopes "cancellation scope" that each download creates for itself; any other
        cancellation request of the downloading thread stays pending
    */
    cancel() {
        AutoLock al(m);
        if (cancelled) {
            return;
        }
        cancelled = True;
        if (stream) {
            stream.cancel();
        }
        if (scope && tid != gettid()) {
            scope.cancel("download cancelled");
        }
    }

    #! Returns @ref True "True" if @ref cancel() has been called
    bool isCancelled() {
        return cancelled;
    }

    #! Returns the name of the file for a URL, or @ref NOTHING if it has none
    /** Only the last path component of the URL path is used, so the name can never select a file outside of the
        output directory; percent-encoded characters are decoded

        @param url the URL

        @return the file name, or @ref NOTHING if the URL path ends with a \c "/" or has no usable name
    */
    static *string getFileNameFromUrl(string url) {
        *string path = parse_url(url).path;
        # the query and fragment are not part of the name
        path =~ s/[?#].*$//s;
        if (!path || path =~ /\/$/) {
            return;
        }
        return UrlDownloader::getSafeFileName(decode_url(path));
    }

    #! Returns the last path component of a name, or @ref NOTHING if it has no usable name
    /** Directories are ignored, with both \c "/" and \c "\" separators, so the name can never select a file outside
        of a directory; control characters are not allowed

        @param name the name, for example from a URL or from a \c Content-Disposition header

        @return the file name, or @ref NOTHING if the name has no usable last component
    */
    static *string getSafeFileName(*string name) {
        if (!name) {
            return;
        }
        string fn = basename(replace(name, "\\", "/"));
        if (fn == "" || fn == "." || fn == ".." || fn =~ /[\x00-\x1f\x7f]/) {
            return;
        }
        return fn;
    }

    #! Returns the HttpClientIo protocol for an HTTP version option, or @ref NOTHING if it is not supported
    static *string getProtocol(string http_version) {
        switch (http_version) {
            case "1.1": return "h1";
            case "2": return "h2";
            case "3": return "h3";
        }
    }

    #! Makes a download
    private:internal downloadIntern(string url, *UrlDownloadListener listener, *OutputStream output,
            reference<hash<UrlDownloadResult>> res, DownloadTarget target) {
        if (url !~ /^[a-z][a-z0-9+.-]*:\/\//i) {
            url = UrlDownloader::getConnectionUrl(url);
        }
        string scheme = (url =~ x/^([a-z][a-z0-9+.-]*):/i)[0].lwr();
        if (opts.output == "-" && !output) {
            throw "DOWNLOAD-ERROR", "no output stream given for output \"-\"";
        }
        # any other output is a file that the download writes: refused to a downloader whose creator is restricted
        # from the file system (qore#6980), before any file is looked at
        if (opts.output != "-" && creator_fs_restricted) {
            throw "PERMISSION-DENIED", "the output file of the download cannot be used: the code that created the "
                "downloader is restricted from the FILESYSTEM functional domain; use the \"-\" output with a stream";
        }
        # a named output file that exists is not downloaded at all
        if (opts.output && opts.output != "-" && !opts.clobber && is_file(opts.output)) {
            throw "DOWNLOAD-FILE-EXISTS", sprintf("%y already exists", opts.output);
        }
        switch (scheme) {
            case "http":
            case "https":
                downloadHttp(url, UrlDownloader::parseNetworkUrl(url), listener, output, \res, target);
                break;
            case "ftp":
            case "ftps":
                downloadFtp(url, UrlDownloader::parseNetworkUrl(url), listener, output, \res, target);
                break;
            default:
                if (!FileLocationHandler::isSchemeSupported(scheme)) {
                    throw "DOWNLOAD-URL-ERROR", sprintf("unsupported URL scheme %y; expecting one of: %s", scheme,
                        (sort(UrlDownloader::getSupportedSchemes())).join(", "));
                }
                downloadLocation(url, scheme, listener, output, \res, target);
                break;
        }
    }

    #! Returns the URL schemes that can be downloaded
    /** @return \c http, \c https, \c ftp, \c ftps, and the schemes supported by
        @ref FileLocationHandler::FileLocationHandler "FileLocationHandler", such as \c file, \c data, \c sftp, and
        \c conn; modules can register further schemes with FileLocationHandler
    */
    static list<string> getSupportedSchemes() {
        hash<string, bool> schemes = map {$1: True}, ("http", "https", "ftp", "ftps");
        schemes += map {$1: True}, FileLocationHandler::getSupportedSchemes();
        return keys schemes;
    }

    #! Returns the parsed URL of a download over the network, which must have a host
    private:internal static hash<UrlInfo> parseNetworkUrl(string url) {
        hash<UrlInfo> info;
        try {
            info = parse_url(url);
        } catch (hash<ExceptionInfo> ex) {
            throw "DOWNLOAD-URL-ERROR", ex.desc;
        }
        if (!info.host) {
            throw "DOWNLOAD-URL-ERROR", sprintf("URL %y has no host", mask_diagnostic_url(url));
        }
        return info;
    }

    #! Makes a download with FileLocationHandler, for a scheme other than http, https, ftp, and ftps
    /** The data is read from the stream of the location as it is received; the total size is known for \c file
        locations only.  The \c max_time option is checked between reads, and the other network options do not
        apply
    */
    private:internal downloadLocation(string url, string scheme, *UrlDownloadListener listener,
            *OutputStream output, reference<hash<UrlDownloadResult>> res, DownloadTarget target) {
        int deadline = opts.max_time ? clock_getmillis() + opts.max_time : 0;
        res.effective_url = url;
        res.protocol = scheme;
        # the path of the location, if it has one
        *string path;
        try {
            path = parse_url(url).path;
        } catch (hash<ExceptionInfo> ex) {
            # a location such as data://... has no path
        }
        # the location is the caller's input, also for a downloader that the host lent: refused to a caller restricted
        # from a domain of its scheme's handler before anything about it is read (qore#6980)
        FileLocationHandler::checkCallerLocation(url);
        InputStream is = FileLocationHandler::getBinaryStreamFromLocation(url);
        if (scheme == "file" && path) {
            string used = substitute_env_vars(path);
            try {
                res.total = hstat(used).size;
            } catch (hash<ExceptionInfo> ex) {
                if (*hash<auto> e = get_expanded_path_error(path, used, ex)) {
                    throw e.err, e.desc, e.arg;
                }
                rethrow;
            }
        }
        if (opts.output == "-") {
            target.setStream(output);
        } else {
            string name = opts.output ?? getOutputPath(UrlDownloader::getSafeFileName(path) ?? DefaultFileName);
            if (!opts.clobber && is_file(name)) {
                throw "DOWNLOAD-FILE-EXISTS", sprintf("%y already exists", name);
            }
            target.open(name, opts.part_file);
        }
        res.status_code = 0;
        if (listener) {
            listener.started(<UrlDownloadStartInfo>{
                "url": url,
                "effective_url": url,
                "file": target.getFileName(),
                "total": res.total,
                "status_code": 0,
                "protocol": scheme,
            });
        }
        while (*binary chunk = is.read(ReadChunkSize)) {
            target.write(chunk);
            res.size += chunk.size();
            res.received = res.size;
            if (listener) {
                listener.progress(res.received, res.total);
            }
            if (deadline) {
                getWait(opts.read_timeout, deadline);
            }
        }
        if (exists res.total && res.received < res.total) {
            throw "DOWNLOAD-IO-ERROR", sprintf("the transfer ended after %d of %d bytes", res.received, res.total);
        }
    }

    #! Makes an HTTP download
    private:internal downloadHttp(string url, hash<UrlInfo> info, *UrlDownloadListener listener,
            *OutputStream output, reference<hash<UrlDownloadResult>> res, DownloadTarget target) {
        int deadline = opts.max_time ? clock_getmillis() + opts.max_time : 0;
        hash<string, string> hdrs = {
            "User-Agent": opts.user_agent,
            "Accept": "*/*",
        };
        if (opts.compressed) {
            hdrs."Accept-Encoding" = AcceptEncoding;
        }
        if (opts.user) {
            hdrs.Authorization = "Basic " + make_base64_string(opts.user);
        } else if (exists info.username) {
            # the user information of a URL is percent-decoded with the rules of HTTPClient (qore#9200)
            hdrs.Authorization = "Basic " + make_base64_string(sprintf("%s:%s", decode_url_userinfo(info.username),
                decode_url_userinfo(info.password, True) ?? ""));
        }
        if (opts.headers) {
            hdrs += opts.headers;
        }

        HttpClientConnectionManager mgr = getManager(url);
        # the URL without user information
        string req_url = UrlDownloader::getUrlWithoutUserInfo(url, info);
        HttpClientResponseStream s = mgr.openStream(req_url, hdrs, <HttpClientOpenStreamOptions>{
            "decode": opts.compressed,
            "timeout": getWait(opts.read_timeout, deadline),
        });
        {
            AutoLock al(m);
            if (cancelled) {
                s.cancel();
                throw "DOWNLOAD-CANCELLED", "the download was cancelled";
            }
            stream = s;
        }
        res.effective_url = s.getEffectiveUrl();
        res.status_code = s.getStatusCode();
        res.status_message = s.getStatusMessage();
        res.protocol = s.getProtocol() ?? "h1";
        res.content_type = s.getHeaderValue("content-type");
        res.redirects = s.getRedirects();
        res.total = s.getContentLength();
        if (listener) {
            foreach hash<HttpRedirectInfo> r in (res.redirects) {
                listener.redirected(r);
            }
        }

        bool error_response = res.status_code >= 400;
        if (error_response && opts.fail_on_error && !opts.keep_error_body) {
            s.cancel();
            throwHttpError(res);
        }

        # the output file
        if (opts.output == "-") {
            target.setStream(output);
        } else {
            *string name = opts.output;
            if (!name) {
                if (opts.content_disposition) {
                    if (*string cd = s.getHeaderValue("content-disposition")) {
                        name = UrlDownloader::getSafeFileName(mime_get_content_disposition_filename(cd));
                    }
                }
                if (!name) {
                    name = UrlDownloader::getFileNameFromUrl(url) ?? DefaultFileName;
                }
                name = getOutputPath(name);
            }
            if (!opts.clobber && is_file(name)) {
                s.cancel();
                throw "DOWNLOAD-FILE-EXISTS", sprintf("%y already exists", name);
            }
            target.open(name, opts.part_file);
        }

        if (listener) {
            listener.started(<UrlDownloadStartInfo>{
                "url": url,
                "effective_url": res.effective_url,
                "file": target.getFileName(),
                "total": res.total,
                "status_code": res.status_code,
                "protocol": res.protocol,
                "content_type": res.content_type,
            });
        }

        while (*binary chunk = s.read(getWait(opts.read_timeout, deadline))) {
            target.write(chunk);
            res.size += chunk.size();
            res.received = s.getReceivedSize();
            if (listener) {
                listener.progress(res.received, res.total);
            }
        }
        res.received = s.getReceivedSize();
        if (exists res.total && res.received < res.total) {
            throw "DOWNLOAD-NETWORK-ERROR", sprintf("the response body ended after %d of %d bytes", res.received,
                res.total);
        }
        if (error_response && opts.fail_on_error) {
            # the error body is kept like a complete download
            target.setComplete();
            throwHttpError(res);
        }
    }

    #! Gives an FTPS client the TLS options of the downloader; see @ref urldownloadertls (qore#10268)
    /** The verification is that of an HTTPS download; see makeOwned()

        @throw DOWNLOAD-ERROR a certificate is pinned, a client certificate or key option is given, more than one
        source of CA certificates is given, or the CA certificates cannot be read
    */
    private:internal setFtpTlsOptions(FtpClient fc) {
        # the FTP client cannot pin a certificate: the server would be verified in another way than asked for
        if (exists tls_mgr_opts.ssl_pinned_cert) {
            throw "DOWNLOAD-ERROR", "the ssl_pinned_cert option cannot be used for an FTPS download";
        }
        # FtpClient has no client-certificate API: refuse any client certificate or key option rather than silently
        # omitting client authentication on FTPS
        foreach string opt in (("client_cert", "client_key", "ssl_cert_path", "ssl_cert_data", "ssl_key_path",
                "ssl_key_data", "ssl_key_password")) {
            if (opts{opt}.val()) {
                throw "DOWNLOAD-ERROR", sprintf("the %s option cannot be used for an FTPS download", opt);
            }
        }
        foreach string opt in (("ssl_cert_der", "ssl_key_der")) {
            if (exists opts{opt} && HttpClientIo::http_client_bool_option(opt, opts{opt}, "DOWNLOAD-ERROR")) {
                throw "DOWNLOAD-ERROR", sprintf("the %s option cannot be used for an FTPS download", opt);
            }
        }
        bool verify;
        if (tls_mgr_opts.accept_all_certs) {
            verify = False;
        } else if (exists tls_mgr_opts.ssl_verify_mode) {
            verify = tls_mgr_opts.ssl_verify_mode != SSL_VERIFY_NONE;
        } else {
            verify = opts.verify;
        }
        fc.setSslVerifyCert(verify);
        if (!verify) {
            return;
        }
        # the CA certificates are used if the server is verified, as for HTTPS
        *string ca_file = tls_mgr_opts.ssl_ca_file ?? opts.ca_file;
        *string ca_path = tls_mgr_opts.ssl_ca_path ?? opts.ca_path;
        *SSLTrustStore store = tls_mgr_opts.ssl_trust_store;
        if ((ca_file.val() ? 1 : 0) + (ca_path.val() ? 1 : 0) + (store ? 1 : 0) > 1) {
            throw "DOWNLOAD-ERROR", "an FTPS download takes its CA certificates from a file, a directory, or a trust "
                "store; more than one of them is given";
        }
        if (!store && (ca_file.val() || ca_path.val())) {
            store = getCaTrustStore(ca_file, ca_path);
        }
        if (store) {
            fc.setSslTrustStore(store);
        }
    }

    #! Reads the CA certificates of an FTPS download
    /** The file-system policy of the caller applies, as for an HTTPS download.  The locations are the creator's: code
        that the downloader was lent to gets neither the location nor the reason of an error
    */
    private:internal SSLTrustStore getCaTrustStore(*string ca_file, *string ca_path) {
        try {
            return ca_file.val() ? SSLTrustStore::fromFile(ca_file) : SSLTrustStore::fromDirectory(ca_path);
        } catch (hash<ExceptionInfo> ex) {
            if (SandboxManager::isObjectOwnedByCaller(self)) {
                throw "DOWNLOAD-ERROR", sprintf("cannot read the CA certificates: %s: %s", ex.err, ex.desc);
            }
            throw "DOWNLOAD-ERROR", "cannot read the CA certificates; the owner of the downloader gets the reason "
                "with a download of its own";
        }
    }

    #! Makes an FTP download
    private:internal downloadFtp(string url, hash<UrlInfo> info, *UrlDownloadListener listener,
            *OutputStream output, reference<hash<UrlDownloadResult>> res, DownloadTarget target) {
        int deadline = opts.max_time ? clock_getmillis() + opts.max_time : 0;
        string path = decode_url(info.path ?? "");
        if (!path || path =~ /\/$/) {
            throw "DOWNLOAD-URL-ERROR", sprintf("URL %y does not name a file", mask_diagnostic_url(url));
        }
        # the server is the caller's input; the FtpClient of the module judges the module's access (qore#6943)
        check_caller_domain_access(DOM_NETWORK, sprintf("downloading %y", mask_diagnostic_url(url)));
        FtpClient fc(UrlDownloader::getUrlWithoutUserInfo(url, info));
        if (info.protocol.lwr() == "ftps") {
            setFtpTlsOptions(fc);
        }
        if (opts.user) {
            (*string user, *string pass) = (opts.user =~ x/^([^:]*):?(.*)$/s);
            fc.setUserName(user ?? "");
            fc.setPassword(pass ?? "");
        } else if (exists info.username) {
            fc.setUserName(decode_url_userinfo(info.username, False, "FTP-URL-ERROR"));
            fc.setPassword(decode_url_userinfo(info.password, True, "FTP-URL-ERROR") ?? "");
        }
        fc.setTimeout(getWait(min(opts.connect_timeout, opts.read_timeout), deadline));
        try {
            fc.connect();
        } catch (hash<ExceptionInfo> ex) {
            # 530: not logged in (RFC 959)
            if (ex.desc =~ /\b530\b/) {
                throw "DOWNLOAD-AUTH-ERROR", ex.desc;
            }
            rethrow;
        }
        on_exit {
            try {
                fc.disconnect();
            } catch () {
                # the connection is closed in any case
            }
        }
        fc.setTimeout(getWait(opts.read_timeout, deadline));
        res.effective_url = res.url;
        res.protocol = info.protocol.lwr();
        try {
            res.total = fc.size(path);
        } catch (hash<ExceptionInfo> ex) {
            # the SIZE command is optional
        }

        if (opts.output == "-") {
            target.setStream(output);
        } else {
            string name = opts.output ?? getOutputPath(UrlDownloader::getSafeFileName(path) ?? DefaultFileName);
            if (!opts.clobber && is_file(name)) {
                throw "DOWNLOAD-FILE-EXISTS", sprintf("%y already exists", name);
            }
            target.open(name, opts.part_file);
        }
        res.status_code = 226;
        if (listener) {
            listener.started(<UrlDownloadStartInfo>{
                "url": url,
                "effective_url": res.url,
                "file": target.getFileName(),
                "total": res.total,
                "status_code": 226,
                "protocol": res.protocol,
            });
        }
        DownloadProgressOutputStream os(target, res.total, listener);
        on_exit {
            res.size = res.received = os.getSize();
        }
        try {
            fc.get(path, os);
        } catch (hash<ExceptionInfo> ex) {
            # an error reply to the transfer command, such as 550 for a file that does not exist
            if (ex.err == "FTP-GET-ERROR" && ex.desc =~ /RETR failed: [45][0-9][0-9]/) {
                res.status_code = (ex.desc =~ x/RETR failed: ([45][0-9][0-9])/)[0].toInt();
                throw "DOWNLOAD-SERVER-ERROR", ex.desc;
            }
            rethrow;
        }
        res.size = res.received = os.getSize();
        if (exists res.total && res.received < res.total) {
            throw "DOWNLOAD-NETWORK-ERROR", sprintf("the transfer ended after %d of %d bytes", res.received,
                res.total);
        }
    }

    #! Returns the path of a file with a name from a URL or from a server in the output directory
    /** The output directory is created with any missing parent directories if it does not exist
    */
    private:internal string getOutputPath(string name) {
        if (!opts.output_dir) {
            return name;
        }
        if (!is_dir(opts.output_dir) && mkdir(opts.output_dir, 0777, True)) {
            throw "DOWNLOAD-IO-ERROR", sprintf("cannot create the output directory %y: %s", opts.output_dir,
                strerror());
        }
        return opts.output_dir + (opts.output_dir =~ /\/$/ ? "" : DirSep) + name;
    }

    #! Throws the error for an HTTP error response
    private:internal static throwHttpError(hash<UrlDownloadResult> res) {
        string code = (res.status_code == 401 || res.status_code == 407)
            ? "DOWNLOAD-AUTH-ERROR"
            : "DOWNLOAD-SERVER-ERROR";
        throw code, sprintf("the server returned HTTP %d%s", res.status_code,
            res.status_message ? " " + res.status_message : "");
    }

    #! Returns True if the partial data of a failed download is kept, so it can be resumed
    private:internal bool keepPartialData(*hash<ExceptionInfo> err) {
        if (!err) {
            return True;
        }
        string code = get_download_error_code(err);
        if (code == "DOWNLOAD-SERVER-ERROR" || code == "DOWNLOAD-AUTH-ERROR") {
            return False;
        }
        return code == "DOWNLOAD-NETWORK-ERROR" || code == "DOWNLOAD-TIMEOUT" || code == "DOWNLOAD-CANCELLED"
            || code == "DOWNLOAD-PROTOCOL-ERROR";
    }

    #! Returns the time to wait for data, limited by the deadline of the download
    private:internal timeout getWait(timeout wait, int deadline) {
        if (!deadline) {
            return wait;
        }
        int left = deadline - clock_getmillis();
        if (left <= 0) {
            throw "DOWNLOAD-TIMEOUT", sprintf("the maximum time of %d ms was exceeded", opts.max_time);
        }
        return min(wait, left);
    }

    #! Returns the connection manager for a URL
    private:internal HttpClientConnectionManager getManager(string url) {
        string proxy = opts.proxy ?? (opts.env_proxy ? get_proxy_url_from_environment(url) : NOTHING) ?? "";
        # for the owner of the downloader, or the manager ends with the sandbox of the first caller (qore#9899); only
        # one thread downloads at a time
        if (!mgrs.mgrs{proxy}) {
            makeForOwner(proxy);
        }
        return mgrs.mgrs{proxy};
    }

    #! Makes the connection manager for a proxy; see @ref HttpClientIo::AbstractOwnedObjects
    /** @param proxy the URL of the proxy, empty for none
    */
    private nothing makeOwned(string proxy) {
        hash<HttpClientConnectionManagerOptions> mopts({
            "connect_timeout": opts.connect_timeout,
            "request_timeout": opts.read_timeout,
            "max_redirects": opts.max_redirects,
            "protocol": exists opts.http_version ? UrlDownloader::getProtocol(opts.http_version) : "auto",
            "ssl_ca_file": opts.ca_file,
            "ssl_ca_path": opts.ca_path,
            "client_cert": client_cert,
            "client_pk": client_key,
            "enable_cookies": True,
        });
        if (opts.verify) {
            mopts.ssl_verify_mode = SSL_VERIFY_PEER;
        } else {
            mopts.ssl_verify_mode = SSL_VERIFY_NONE;
            mopts.accept_all_certs = True;
        }
        # the TLS client options by their standard names: ssl_verify_mode or ssl_verify_cert replaces the
        # verification mode of the verify option, and a true accept_all_certs accepts any certificate; a false
        # accept_all_certs is not in tls_mgr_opts (http_client_tls_manager_options()), so it overrides nothing
        # (qore#9130)
        if (exists tls_mgr_opts.ssl_verify_mode || exists tls_mgr_opts.accept_all_certs) {
            mopts.accept_all_certs = False;
        }
        mopts += tls_mgr_opts;
        if (proxy.val()) {
            mopts.proxy_url = proxy;
        }
        mgrs.mgrs{proxy} = new HttpClientConnectionManager(mopts);
    }

    #! Returns the URL for a connection name, optionally followed by a path
    private:internal static string getConnectionUrl(string name) {
        (*string conn_name, *string path) = (name =~ x/^([^\/]+)(\/.*)?$/);
        if (!conn_name) {
            throw "DOWNLOAD-URL-ERROR", sprintf("%y is not a URL or a connection name",
                mask_diagnostic_url(name));
        }
        AbstractConnection conn;
        try {
            conn = get_connection(conn_name);
        } catch (hash<ExceptionInfo> ex) {
            # the error of get_connection() gives the name, part of a URL that parse_url() refuses
            if (!parseURL(name)) {
                throw "DOWNLOAD-URL-ERROR", "\"<masked>\" is not a URL, and no connection with this name can be found";
            }
            throw "DOWNLOAD-URL-ERROR", sprintf("%y is not a URL, and no connection with this name can be found: "
                "%s", mask_diagnostic_url(name), ex.desc);
        }
        if (conn instanceof FilesystemConnection) {
            # the files of a directory have no URL that a server could be asked for
            return sprintf("conn://%s%s", conn_name, path ?? "");
        }
        string url = conn.getRealUrl(conn.url, conn.getConnectionSchemeInfo(), "");
        if (path) {
            url =~ s/\/+$//;
            url += path;
        }
        return url;
    }

    #! Returns the result of a download for the argument of its exception: its URLs have any password masked
    /** The URLs are the caller's, and the argument of an exception is given in logs as its message is (qore#8912)
    */
    private:internal static hash<UrlDownloadResult> getExceptionArg(hash<UrlDownloadResult> res) {
        res.url = mask_diagnostic_url(res.url);
        if (exists res.effective_url) {
            res.effective_url = mask_diagnostic_url(res.effective_url);
        }
        return res;
    }

    #! Returns a URL without its user information
    /** The user information is removed as @ref Qore::parse_url() "parse_url()" read it in \a info, which the user
        name and the password of the request are taken from: it ends at the last \c "@" before the end of the
        authority, so a raw \c "@" in the user name or the password is removed with it (qore#8827)

        @throw DOWNLOAD-URL-ERROR the user information is not found where the parser read it; the message gives no
        form of the URL
    */
    private:internal static string getUrlWithoutUserInfo(string url, hash<UrlInfo> info) {
        if (!exists info.username && !exists info.password) {
            return url;
        }
        # a URL that is not valid in its encoding cannot be processed; it is not given, as it can hold credentials (qore#6553)
        *list<*string> parts;
        try {
            parts = (url =~ x/^([A-Za-z][A-Za-z0-9+.-]*:\/\/)(.*)$/s);
        } catch () {
            return sprintf("<URL of %d bytes not valid in its encoding>", url.size());
        }
        # parse_url() returns the user name and the password as given in the URL (it does not decode them)
        string user_info = (info.username ?? "") + (exists info.password ? ":" + info.password : "") + "@";
        if (!parts || !parts[1].startsWith(user_info)) {
            throw "DOWNLOAD-URL-ERROR", "the user information of the URL is not where the URL parser read it";
        }
        return parts[0] + parts[1].substr(user_info.length());
    }
}

#! The output of a download: a file, written through a .part file if enabled, or an output stream
class DownloadTarget {
    private:internal {
        #! the final file name
        *string file;
        #! the file written
        *string write_file;
        #! the output
        *OutputStream out;
        #! True if the output is a file
        bool is_file = False;
        #! True if the data is complete although the download failed
        bool complete = False;
    }

    #! Marks the data as complete, so it is kept under the final name also if the download fails
    setComplete() {
        complete = True;
    }

    #! Returns True if the data has been marked as complete with setComplete()
    bool isComplete() {
        return complete;
    }

    #! Writes the data to the given stream
    setStream(OutputStream out) {
        self.out = out;
    }

    #! Opens the file for the data
    /** @param file the final file name
        @param part_file True to write to a .part file that is renamed when the download is complete
    */
    open(string file, bool part_file) {
        self.file = file;
        write_file = part_file ? file + ".part" : file;
        try {
            out = new FileOutputStream(write_file);
        } catch (hash<ExceptionInfo> ex) {
            throw "DOWNLOAD-IO-ERROR", ex.desc;
        }
        is_file = True;
    }

    #! Returns the final file name, or NOTHING if the data is written to a stream
    *string getFileName() {
        return file;
    }

    #! Writes data
    write(binary data) {
        try {
            out.write(data);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED") {
                rethrow;
            }
            throw "DOWNLOAD-IO-ERROR", sprintf("cannot write to %y: %s", write_file ?? "the output", ex.desc);
        }
    }

    #! Closes the output and moves a complete file to its final name, or keeps or removes an incomplete file
    /** @param complete True if the download is complete
        @param keep True to keep the data of an incomplete download
        @param res the result, which is updated with the file names
    */
    finish(bool complete, bool keep, reference<hash<UrlDownloadResult>> res) {
        if (!out) {
            return;
        }
        # a stream given by the caller is not closed
        if (!is_file) {
            return;
        }
        try {
            out.close();
        } catch (hash<ExceptionInfo> ex) {
            if (complete) {
                removeFile();
                throw "DOWNLOAD-IO-ERROR", sprintf("cannot write to %y: %s", write_file, ex.desc);
            }
        }
        if (complete) {
            if (write_file != file) {
                try {
                    rename(write_file, file);
                } catch (hash<ExceptionInfo> ex) {
                    removeFile();
                    throw "DOWNLOAD-IO-ERROR", sprintf("cannot rename %y to %y: %s", write_file, file, ex.desc);
                }
            }
            res.file = file;
            return;
        }
        if (keep && hstat(write_file).size > 0) {
            if (write_file != file) {
                res.part_file = write_file;
            } else {
                res.file = file;
            }
            return;
        }
        removeFile();
    }

    #! Removes the file written
    private:internal removeFile() {
        try {
            unlink(write_file);
        } catch () {
            # there is nothing left to do if the file cannot be removed
        }
    }
}

#! The connection managers of a downloader; closes them when it is destroyed
/** An object of its own, so that a copy of the downloader whose creation fails does not close those of the original
*/
class DownloadManagers {
    public {
        #! the connection managers by proxy URL ("" for none)
        hash<string, HttpClientConnectionManager> mgrs = {};
    }

    destructor() {
        foreach HttpClientConnectionManager mgr in (mgrs.iterator()) {
            try {
                mgr.closeAll();
            } catch (hash<ExceptionInfo> ex) {
                # a downloader that restricted code which does not own a connection manager deletes does not close its
                # connections (qore#7828): the manager closes them when it is deleted
                if (ex.err != "PERMISSION-DENIED") {
                    rethrow;
                }
            }
        }
    }
}

#! Writes the data of an FTP transfer to a download target and reports the progress
/** FtpClient writes a stream implemented in Qore in the thread that calls FtpClient::get()
*/
class DownloadProgressOutputStream inherits OutputStream {
    private:internal {
        #! the target of the data
        DownloadTarget target;
        #! the total size, if known
        *int total;
        #! receives the progress, if any
        *UrlDownloadListener listener;
        #! the number of bytes written
        int size = 0;
    }

    constructor(DownloadTarget target, *int total, *UrlDownloadListener listener) {
        self.target = target;
        self.total = total;
        self.listener = listener;
    }

    #! Writes data
    write(binary data) {
        target.write(data);
        size += data.size();
        if (listener) {
            listener.progress(size, total);
        }
    }

    #! The target is closed by the downloader
    close() {
    }

    #! Returns the number of bytes written
    int getSize() {
        return size;
    }
}
}
