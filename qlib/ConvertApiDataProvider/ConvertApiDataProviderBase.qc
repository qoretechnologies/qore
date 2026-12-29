# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ConvertApiDataProviderBase.qc ConvertAPI data provider base class

/*  ConvertApiDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ConvertApiDataProvider module
public namespace ConvertApiDataProvider {

#! Base class for ConvertAPI data providers
public class ConvertApiDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Supported request methods, mapped to @ref True if the request body is sent
        const RequestMethods = {
            "GET": False,
            "POST": True,
        };

        #! Base constructor options for ConvertAPI data providers
        const BaseConstructorOptions = {
            "convertapirestclient": <DataProviderOptionInfo>{
                "display_name": "ConvertAPI REST client",
                "short_desc": "The ConvertApiRestClientIo object",
                "type": AbstractDataProviderType::get(
                    new Type("ConvertApiRestClient::ConvertApiRestClientIo")),
                "desc": "The `ConvertApiRestClientIo` object to use for API calls",
            },
            "convertapirestclient_options": <DataProviderOptionInfo>{
                "display_name": "ConvertAPI REST client options",
                "short_desc": "Options for creating a ConvertApiRestClientIo",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for creating a `ConvertApiRestClientIo` object if one is not provided "
                    "directly",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
        };
    }

    private {
        #! The REST client object for API calls
        ConvertApiRestClient::ConvertApiRestClientIo rest;

        #! The connection object, if applicable
        *ConvertApiRestClient::ConvertApiRestConnection conn;
    }

    private:internal {
        #! Converter list cache: server (see getServerKey()) -> {"timestamp": date, "converters": list}
        static hash<string, hash<auto>> converter_cache = {};

        #! Converter information cache: server (see getServerKey()), source and destination format ->
        #! {"timestamp": date, "converter": hash}
        static hash<string, hash<auto>> converter_info_cache = {};

        #! Converter list and information cache lock
        static Mutex converter_lock();

        #! Held while the token of the REST client is renewed for a reader (see readInfo())
        transient Mutex renew_lock();

        #! The part of the server key that is fixed for the REST client, once it is made (see getServerKey())
        transient *string client_key;

        #! The converter lists read with the provider's own client for the provider only (see ConvertApiInfoReader)
        /** The keys are those of @ref converter_cache
        */
        transient hash<string, hash<auto>> own_converters = {};

        #! The converter information read with the provider's own client for the provider only
        /** The keys are those of @ref converter_info_cache
        */
        transient hash<string, hash<auto>> own_converter_info = {};
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with a REST client
    constructor(ConvertApiRestClient::ConvertApiRestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object with a connection
    constructor(ConvertApiRestClient::ConvertApiRestConnection conn) {
        self.conn = conn;
        rest = conn.getAsync();
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.convertapirestclient) {
            rest = copts.convertapirestclient;
        } else {
            rest = new ConvertApiRestClient::ConvertApiRestClientIo(copts.convertapirestclient_options ?? {});
        }
    }

    #! Returns the REST client
    ConvertApiRestClient::ConvertApiRestClientIo getRestClient() {
        return rest;
    }

    private:internal {
        #! The program of the code that created the provider (qore#7945)
        /** A copy keeps the owner of the provider that it copies, and a deserialized provider is owned by the code that
            deserializes it; lending the provider lends its connection and credentials with it (see
            @ref sandbox_lent_ownership)
        */
        transient *int secret_owner = SandboxManager::getCallerProgramId();
    }

    #! Returns the connection, if any
    *ConvertApiRestClient::ConvertApiRestConnection getConnection() {
        return conn;
    }

    #! Sets the logger for the data provider and its REST client
    /** The data provider logs the errors that it handles itself, such as a converter list or description that cannot
        be read, and the REST client logs its requests
    */
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }

    #! Returns the supported reference data types for this provider
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "source_formats": True,
            "destination_formats": True,
        };
    }

    #! Returns reference data of the given kind if available
    /** @param type the unique type name of the reference data
        @param action_opts an optional hash of action options when working with an app action

        @return a list of allowed values for this data
    */
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        switch (type) {
            case "source_formats":
                return getReferenceSourceFormats();
            case "destination_formats":
                return getReferenceDestinationFormats(action_opts.from);
        }
    }

    #! Returns the converters supported by ConvertAPI
    /** The list is read from the \c info endpoint and cached for @ref ConverterCacheTtl.

        @return a list of converter hashes as returned by the \c info endpoint; each converter has the keys
        \c Name, \c Title, \c Description, \c SourceFileFormats, \c DestinationFileFormats and
        \c ConverterParameterGroups, among others
    */
    list<auto> getConverters() {
        # the mode is read once: the list is read as the key says, whatever the mode is then
        bool strict = get_global_tls_verify_mode() == TlsVerifyMode::Strict;
        *string connection_path = rest.getConnectionPath();
        string key = getServerKey(strict, connection_path);
        {
            AutoLock al(converter_lock);
            *hash<auto> entry = ConvertApiDataProviderBase::getValidEntry(converter_cache{key})
                ?? ConvertApiDataProviderBase::getValidEntry(own_converters{key});
            if (entry) {
                return entry.converters;
            }
        }
        ConvertApiInfoReader reader(rest, strict, connection_path, self.logger);
        list<auto> converters = readInfo(reader, "info") ?? ();
        hash<auto> entry = {
            "timestamp": now_us(),
            "converters": converters,
        };
        if (!reader.isKeyValid(rest)) {
            return converters;
        }
        AutoLock al(converter_lock);
        if (reader.shared) {
            converter_cache{key} = entry;
        } else {
            own_converters{key} = entry;
        }
        return converters;
    }

    #! Returns the information about a converter
    /** @param from the source format
        @param to the destination format

        @return the converter hash as returned by the \c info endpoint

        @throw CONVERTAPI-UNKNOWN-CONVERTER no converter exists for the given formats
    */
    hash<auto> getConverterInfo(string from, string to) {
        return ConvertApiDataProviderBase::readConverterInfo(from, to, \doGetAny());
    }

    #! Returns the information about a converter that is read with the given code
    /** @param from the source format
        @param to the destination format
        @param get returns the response body for a path

        @return the converter hash as returned by the \c info endpoint

        @throw CONVERTAPI-UNKNOWN-CONVERTER no converter exists for the given formats
    */
    private:internal static hash<auto> readConverterInfo(string from, string to, code<auto(string)> get) {
        string path = sprintf("info/%s/to/%s", ConvertApiDataProviderBase::checkFormat(from),
            ConvertApiDataProviderBase::checkFormat(to));
        *list<auto> rv;
        try {
            rv = get(path);
        } catch (hash<ExceptionInfo> ex) {
            if (get_exception_arg_hash(ex.arg).status_code == 404) {
                throw "CONVERTAPI-UNKNOWN-CONVERTER", sprintf("no converter from %y to %y", from, to), ex.arg;
            }
            rethrow;
        }
        if (!rv || rv[0].typeCode() != NT_HASH) {
            throw "CONVERTAPI-UNKNOWN-CONVERTER", sprintf("no converter from %y to %y", from, to);
        }
        return rv[0];
    }

    #! Returns the information about a converter, which is cached
    /** The information is read with getConverterInfo() and cached for @ref ConverterCacheTtl, as the options and the
        request type of the \c convert-file action are built from it whenever the formats are given; an unknown
        converter is not cached

        @param from the source format
        @param to the destination format

        @return the converter hash as returned by the \c info endpoint

        @throw CONVERTAPI-UNKNOWN-CONVERTER no converter exists for the given formats
    */
    hash<auto> getCachedConverterInfo(string from, string to) {
        # the mode is read once: the information is read as the key says, whatever the mode is then
        bool strict = get_global_tls_verify_mode() == TlsVerifyMode::Strict;
        *string connection_path = rest.getConnectionPath();
        string key = ConvertApiDataProviderBase::getConverterInfoCacheKey(getServerKey(strict, connection_path), from,
            to);
        if (*hash<auto> converter = getConverterInfoForKey(key)) {
            return converter;
        }
        ConvertApiInfoReader reader(rest, strict, connection_path, self.logger);
        hash<auto> converter = ConvertApiDataProviderBase::readConverterInfo(from, to, auto sub (string path) {
            return readInfo(reader, path);
        });
        hash<auto> entry = {
            "timestamp": now_us(),
            "converter": converter,
        };
        if (!reader.isKeyValid(rest)) {
            return converter;
        }
        AutoLock al(converter_lock);
        if (reader.shared) {
            converter_info_cache{key} = entry;
        } else {
            own_converter_info{key} = entry;
        }
        return converter;
    }

    #! Returns the information about a converter if it is cached, without a request
    /** @param from the source format
        @param to the destination format

        @return the converter hash as returned by the \c info endpoint, or @ref nothing if it is not cached (see
        getCachedConverterInfo())
    */
    *hash<auto> getConverterInfoFromCache(string from, string to) {
        return getConverterInfoForKey(ConvertApiDataProviderBase::getConverterInfoCacheKey(
            getServerKey(get_global_tls_verify_mode() == TlsVerifyMode::Strict, rest.getConnectionPath()), from, to));
    }

    #! Reads a path of the \c info endpoint for the converter caches
    /** If the server refuses the token that a reader with a client of its own has taken from the provider's client,
        the login of that client can have expired.  Only the provider's client renews it, as it keeps the login: it
        makes the same request once, which renews the token in the client's own way, and the reader then asks again
        with the new token.

        Nothing of the answer to the request of the provider's client is used, neither its body nor its error, as that
        client may not verify the server; only the number of the HTTP status is written to the debug log.  A reader
        asks again only once, and only if the token has changed.
    */
    private:internal auto readInfo(ConvertApiInfoReader reader, string path) {
        try {
            return doRestRequest("GET", path, NOTHING, NOTHING, reader);
        } catch (hash<ExceptionInfo> ex) {
            if (!reader.canRenew() || get_exception_arg_hash(ex.arg).status_code != 401) {
                rethrow;
            }
            # one thread at a time, as a service can accept a refresh token only once
            AutoLock al(renew_lock);
            if (!reader.hasNewToken(rest)) {
                try {
                    rest.restGet(path);
                } catch (hash<ExceptionInfo> ex1) {
                    # the code of the exception can be a text of the server too, which may not be verified
                    if (self.logger) {
                        int status = get_exception_arg_hash(ex1.arg).status_code.toInt();
                        self.logger.debug("ConvertAPI: the request that renews the token failed%s",
                            status ? sprintf("; HTTP status: %d", status) : "");
                    }
                }
                if (!reader.hasNewToken(rest)) {
                    rethrow;
                }
            }
        }
        reader.takeCredentials(rest);
        return doRestRequest("GET", path, NOTHING, NOTHING, reader);
    }

    #! Returns the information about a converter that is cached for the given key, if any
    private:internal *hash<auto> getConverterInfoForKey(string key) {
        AutoLock al(converter_lock);
        *hash<auto> entry = ConvertApiDataProviderBase::getValidEntry(converter_info_cache{key})
            ?? ConvertApiDataProviderBase::getValidEntry(own_converter_info{key});
        return entry.converter;
    }

    #! Returns the given cache entry if it is not older than @ref ConverterCacheTtl
    private:internal static *hash<auto> getValidEntry(*hash<auto> entry) {
        if (entry && (entry.timestamp + ConverterCacheTtl) > now_us()) {
            return entry;
        }
    }

    #! Returns the key of a converter in the converter information cache
    private static string getConverterInfoCacheKey(string server, string from, string to) {
        return sprintf("%s %s %s", server, from.lwr(), to.lwr());
    }

    #! Returns the key of the server of the REST client in the converter caches
    /** The caches are shared by all clients of the process, so the key is made of the URL and of everything that
        decides which server answers a request to it: the TLS options of the connection manager, the process-wide TLS
        verification mode, the connection path, the client certificate and the proxy.  The mode and the connection path
        can change at any time and are read for each key; the rest is set when the client is created, so its digest is
        made once for the provider.

        @param strict @ref True if the process-wide mode is @ref Qore::TlsVerifyMode "TlsVerifyMode::Strict"
        @param connection_path the connection path of the REST client, if any
    */
    private:internal string getServerKey(bool strict, *string connection_path) {
        # threads that make the digest at the same time make the same one
        string key = client_key ?? (client_key = getClientKey());
        return (strict ? "strict " : "tolerant ") + key + " " + (connection_path ?? "");
    }

    #! Returns the digest of the URL and of the options of the REST client that decide which server answers it
    /** It is a digest, as the values can hold credentials.
    */
    private:internal string getClientKey() {
        HttpClientIo::HttpClientConnectionManager mgr = rest.getConnectionManager();
        hash<auto> opts = rest.getConstructorOptions();
        hash<auto> parts = mgr.getTlsOptions() + opts{"ssl_cert_path", "ssl_cert_data", "ssl_cert_der", "proxy"} + {
            "url": rest.getUrl(),
            # a shared connection manager can have a proxy that the options of the client do not give
            "manager": !opts.proxy.val() && mgr.hasOtherProxy() ? mgr.uniqueHash() : "",
            # a shared connection manager can have a client certificate that the options of the client do not give
            "certificate": !opts{"ssl_cert_path", "ssl_cert_data", "ssl_cert_der"}
                && (mgr.hasClientCertificate() || mgr.hasBoundTlsCredentials()) ? mgr.uniqueHash() : "",
        };
        string text = "";
        foreach hash<auto> i in (parts.pairIterator()) {
            string value;
            if (i.value instanceof SSLTrustStore) {
                value = i.value.getId();
            } else if (i.value instanceof SSLCertificate) {
                value = SHA256(i.value.getDER());
            } else if (i.value.typeCode() == NT_BINARY) {
                value = SHA256(i.value);
            } else {
                value = sprintf("%y", i.value);
            }
            text += sprintf("%s:%d:%s;", i.key, value.size(), value);
        }
        return SHA256(text);
    }

    #! Returns a readable label for a source format
    /** @param fmt the format
        @param extension @ref True if the format is a file name extension

        @return the format in upper case for a file name extension (ex: \c "DOCX"), otherwise in title case, with
        hyphens as spaces (ex: \c "Images" for \c images)
    */
    static string getFormatLabel(string fmt, bool extension) {
        if (extension) {
            return fmt.upr();
        }
        return (foldl $1 + " " + $2, (map $1.substr(0, 1).upr() + $1.substr(1), fmt.split("-")));
    }

    #! Returns a readable label for a destination format of a converter
    /** @param converter the converter, as returned by the \c info endpoint
        @param to one of its destination formats

        @return the converter title without its \c " API" suffix, for example \c "Delete PDF Pages" for \c pdf to
        \c delete-pages, or, for a converter with several destination formats or without a title, the label of the
        format (see getFormatLabel())
    */
    static string getDestinationLabel(hash<auto> converter, string to) {
        if (converter.Title.val() && converter.DestinationFileFormats.size() == 1) {
            return regex_subst(converter.Title, " API$", "");
        }
        return ConvertApiDataProviderBase::getFormatLabel(to,
            inlist(to.lwr(), (map $1.lwr(), converter.DestinationExtensions ?? ())));
    }

    #! Returns the source formats as reference data
    private *list<hash<AllowedValueInfo>> getReferenceSourceFormats() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            # source format -> list of destination formats
            hash<auto> formats = {};
            # the file name extensions of the source formats
            hash<string, bool> extensions = {};
            foreach hash<auto> converter in (getConverters()) {
                foreach string from in (converter.SourceFileFormats) {
                    if (!formats{from}) {
                        formats{from} = ();
                    }
                    formats{from} += converter.DestinationFileFormats;
                }
                map extensions{$1.lwr()} = True, converter.SourceExtensions;
            }
            foreach string from in (sort(keys formats)) {
                string label = ConvertApiDataProviderBase::getFormatLabel(from, extensions{from.lwr()} ?? False);
                rv += <AllowedValueInfo>{
                    "display_name": label,
                    "short_desc": sprintf("Convert from %s", label),
                    "desc": sprintf("Convert from `%s` to: %s", from, (foldl $1 + ", " + $2,
                        (map sprintf("`%s`", $1), sort(formats{from})))),
                    "value": from,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            # no source formats are offered; the error is logged, so that the empty list can be diagnosed
            logCaughtError("%s (%s): the converters cannot be read, so no source formats are offered: %s",
                getName(), self.className(), log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns the destination formats for the given source format as reference data
    /** @param from the source format; if not set, no value is returned
    */
    private *list<hash<AllowedValueInfo>> getReferenceDestinationFormats(*string from) {
        if (!from.val()) {
            return;
        }
        list<hash<AllowedValueInfo>> rv = ();
        try {
            *list<auto> converters = doGetAny(sprintf("info/%s/to/*",
                ConvertApiDataProviderBase::checkFormat(from)));
            foreach hash<auto> converter in (converters) {
                foreach string to in (converter.DestinationFileFormats) {
                    rv += <AllowedValueInfo>{
                        "display_name": ConvertApiDataProviderBase::getDestinationLabel(converter, to),
                        "short_desc": converter.Title ?? sprintf("%s to %s", from.upr(), to.upr()),
                        "desc": trim(converter.Description ?? converter.Title ?? ""),
                        "value": to,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # no destination formats are offered; the error is logged, so that the empty list can be diagnosed
            logCaughtError("%s (%s): the converters of the selected source format cannot be read, so no destination "
                "formats are offered: %s", getName(), self.className(), log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Converts a file with the given converter
    /** @param from the source format (ex: \c "docx")
        @param to the destination format (ex: \c "pdf")
        @param req the common request fields: \c file, \c url, \c files, \c urls, \c store_file, \c file_name,
        \c timeout and \c parameters (see @ref ConvertApiCommonFields)
        @param converter_params other converter parameters with their ConvertAPI names
        @param url_param if set, the \c url request field is sent as a parameter with this name and a URL value
        instead of as the \c File parameter (for example \c "Url" for the \c html to \c pdf converter, which
        renders the web page)
        @param input_in_parameters @ref True if the converter takes its input in a converter parameter instead of a
        source file (such as \c data to \c qrcode, which takes \c Data), so that a request without a source file or
        URL is valid

        @return the conversion result: \c ConversionCost and \c Files; the \c FileData of each file is decoded to
        a binary value

        The request is sent with a transport deadline that covers its conversion timeout (see
        getConversionRequestTimeout()), not with the client's request timeout alone.

        @throw CONVERTAPI-ERROR invalid request
        @throw CONVERTAPI-API-ERROR ConvertAPI returned an error
    */
    hash<auto> convert(string from, string to, hash<auto> req, *hash<auto> converter_params, *string url_param,
            *bool input_in_parameters) {
        list<hash<auto>> params = ConvertApiDataProviderBase::makeParameters(req, converter_params, url_param,
            input_in_parameters);
        string path = sprintf("convert/%s/to/%s", ConvertApiDataProviderBase::checkFormat(from),
            ConvertApiDataProviderBase::checkFormat(to));
        # Validate outside the retry loop: a missing file is not grounds for another charge.
        hash<auto> response = doRestRequest("POST", path, {"Parameters": params},
            getConversionRequestTimeout(req.timeout), NOTHING, True);
        return ConvertApiDataProviderBase::processResult(response.body.typeCode() == NT_HASH ? response.body : {},
            response.status_code);
    }

    #! Returns the transport deadline of a conversion request in milliseconds
    /** The deadline is the conversion timeout (@ref DefaultConversionTimeout if the request gives none) plus
        @ref ConversionTransferAllowance for sending the request and receiving the result, or the client's own request
        timeout if that is longer.  A conversion can run for up to 1200 seconds, much longer than the default request
        timeout of the client, and a request that timed out would be sent again by the transport retries.

        @param conversion_timeout the conversion timeout of the request in seconds, if any

        @return the deadline in milliseconds
    */
    private int getConversionRequestTimeout(*softint conversion_timeout) {
        int seconds = (conversion_timeout > 0 ? conversion_timeout : DefaultConversionTimeout)
            + ConversionTransferAllowance;
        return max(rest.getTimeout(), seconds * 1000);
    }

    #! Returns @ref True if the request gives a source file or URL in its \c file, \c url, \c files or \c urls field
    static bool hasInput(hash<auto> req) {
        return req.file || req.url.val() || req.files || req.urls;
    }

    #! Returns @ref True unless the converter is known to take no source file
    /** A few converters, such as \c data to \c qrcode, take their input in a converter parameter (\c Data) instead
        of a \c File or \c Files parameter.  The converters are read from the cached list of the \c info endpoint
        (see getConverters()).

        @param from the source format
        @param to the destination format

        @return @ref False if the converter's parameters are known and include neither \c File nor \c Files, otherwise
        @ref True
    */
    bool takesFileInput(string from, string to) {
        foreach hash<auto> converter in (getConverters()) {
            if (!inlist(from.lwr(), (map $1.lwr(), converter.SourceFileFormats))
                || !inlist(to.lwr(), (map $1.lwr(), converter.DestinationFileFormats))) {
                continue;
            }
            if (!converter.ConverterParameterGroups) {
                return True;
            }
            foreach hash<auto> group in (converter.ConverterParameterGroups) {
                foreach hash<auto> param in (group.ConverterParameters) {
                    if (param.Name == "File" || param.Name == "Files") {
                        return True;
                    }
                }
            }
            return False;
        }
        return True;
    }

    #! Returns the ConvertAPI \c Parameters list for a request
    /** @param req the common request fields (see @ref ConvertApiCommonFields)
        @param converter_params other converter parameters with their ConvertAPI names
        @param url_param if set, the \c url field is sent as a parameter with this name and a URL value
        @param input_in_parameters @ref True if the converter takes its input in a converter parameter, so that the
        request does not need a source file or URL

        @return the list of ConvertAPI parameter hashes

        @throw CONVERTAPI-ERROR invalid request
    */
    static list<hash<auto>> makeParameters(hash<auto> req, *hash<auto> converter_params, *string url_param,
            *bool input_in_parameters) {
        # the request must give an input (the fields of the "source" group), unless the converter takes it in a
        # converter parameter: a single input either as a file or as a URL, or several in files and urls; no converter
        # takes both a single input and several; this is checked here, before a request is made, as the request types
        # do not enforce the required group and the exclusive fields that their options declare
        if (!input_in_parameters && !ConvertApiDataProviderBase::hasInput(req)) {
            throw "CONVERTAPI-ERROR", "no input: give 'file' or 'url', or 'files' or 'urls' for converters that "
                "take several files";
        }
        if (req.file && req.url.val()) {
            throw "CONVERTAPI-ERROR", "give either 'file' or 'url', not both";
        }
        if ((req.file || req.url.val()) && (req.files || req.urls)) {
            throw "CONVERTAPI-ERROR", "give a single input in 'file' or 'url', or several in 'files' and 'urls', not "
                "both";
        }
        list<hash<auto>> params = ();
        # the main input
        if (req.file) {
            params += {"Name": "File", "FileValue": ConvertApiDataProviderBase::makeFileValue(req.file)};
        }
        if (req.url.val()) {
            if (url_param) {
                params += {"Name": url_param, "Value": req.url};
            } else {
                params += {"Name": "File", "FileValue": {"Url": req.url}};
            }
        }
        list<hash<auto>> file_values = ();
        foreach auto file in (req.files) {
            file_values += ConvertApiDataProviderBase::makeFileValue(file);
        }
        foreach auto url in (req.urls) {
            file_values += {"Url": string(url)};
        }
        if (file_values) {
            params += {"Name": "Files", "FileValues": file_values};
        }
        # the output is always given explicitly, so that the result does not depend on the account defaults
        params += {"Name": "StoreFile", "Value": req.store_file ? True : False};
        if (req.file_name.val()) {
            params += {"Name": "FileName", "Value": req.file_name};
        }
        if (exists req.timeout) {
            params += {"Name": "Timeout", "Value": int(req.timeout)};
        }
        # the converter parameters; parameters given in their own fields take precedence over the same parameters
        # in the "parameters" hash
        # the parameters may be narrowed, so they are combined in an "auto!" local
        hash<auto!> other = {};
        if (req.parameters) {
            other += req.parameters;
        }
        if (converter_params) {
            other += converter_params;
        }
        foreach string name in (keys other) {
            if (!exists other{name}) {
                continue;
            }
            # the source is given only in the source fields, so that a parameter cannot conflict with them; the html
            # converters take the "url" field as their Url parameter
            if (name =~ /^(File|Files|Url|StoreFile|FileName|Timeout|Secret|Token)$/i) {
                throw "CONVERTAPI-ERROR", sprintf("parameter %y cannot be given as a converter parameter; use "
                    "the request field for it instead", name);
            }
            params += ConvertApiDataProviderBase::makeParameter(name, other{name});
        }
        return params;
    }

    #! Returns a ConvertAPI parameter hash for a converter parameter value
    /** @param name the ConvertAPI parameter name
        @param val the value; a file hash (with \c name and \c content keys) is sent as a file, and a list of file
        hashes as a list of files

        @return a ConvertAPI parameter hash
    */
    static hash<auto> makeParameter(string name, auto val) {
        if (ConvertApiDataProviderBase::isFile(val)) {
            return {"Name": name, "FileValue": ConvertApiDataProviderBase::makeFileValue(val)};
        }
        if (val.typeCode() == NT_LIST && val && ConvertApiDataProviderBase::isFile(val[0])) {
            return {"Name": name, "FileValues": (map ConvertApiDataProviderBase::makeFileValue($1), val)};
        }
        return {"Name": name, "Value": val};
    }

    #! Returns @ref True if the value is a file hash with \c name and \c content keys
    static bool isFile(auto val) {
        return val.typeCode() == NT_HASH && val.hasKey("name") && val.hasKey("content");
    }

    #! Returns a ConvertAPI file value for a file hash
    /** @param file a file hash with \c name and \c content keys (see @ref DataProvider::FileDataType); the
        content can be binary data, a base64-encoded string, a base64 \c data: URI, or text

        @return a ConvertAPI file value with \c Name and \c Data keys

        @throw CONVERTAPI-ERROR the file has no name or content
    */
    static hash<auto> makeFileValue(auto file) {
        if (!ConvertApiDataProviderBase::isFile(file) || !file.name.val()) {
            throw "CONVERTAPI-ERROR", sprintf("invalid file value: expecting a hash with 'name' and 'content' keys; "
                "got type %y", file.fullType());
        }
        if (!exists file.content || !file.content.size()) {
            throw "CONVERTAPI-ERROR", sprintf("file %y has no content", file.name);
        }
        string data;
        switch (file.content.typeCode()) {
            case NT_BINARY:
                data = make_base64_string(file.content);
                break;
            case NT_STRING: {
                *string b64 = (file.content =~ x/^data:[^;]+;base64,(.*)$/s)[0];
                if (b64.val()) {
                    data = b64;
                } else if (file.content =~ /^[A-Z0-9+\/]+(=*)?$/i) {
                    data = file.content;
                } else {
                    data = make_base64_string(file.content);
                }
                break;
            }
            default:
                throw "CONVERTAPI-ERROR", sprintf("file %y content has type %y; expecting \"binary\" or "
                    "\"string\"", file.name, file.content.type());
        }
        return {
            "Name": file.name,
            "Data": data,
        };
    }

    #! Processes a conversion result: decodes the \c FileData of each output file to binary data
    /** @param body the response body of a conversion request

        @param status the HTTP status of the conversion
        @return the processed result
        @throw CONVERTAPI-API-ERROR the response has no files or a file has neither data nor a download URL
    */
    static hash<auto> processResult(hash<auto> body, int status = 200) {
        int count = body.Files.typeCode() == NT_LIST ? body.Files.size() : 0;
        if (!count) {
            ConvertApiDataProviderBase::missingResult(status, count);
        }
        # the response may be narrowed, so the result is built in "auto!" locals
        hash<auto!> rv = body;
        list<auto> files = ();
        foreach auto file in (body.Files) {
            if (file.typeCode() != NT_HASH) {
                ConvertApiDataProviderBase::missingResult(status, count);
            }
            hash<auto!> f = file;
            bool empty_file = f.FileSize === 0 && f.FileData === "";
            if (empty_file) {
                f.FileData = binary();
            } else if (f.FileData.typeCode() == NT_STRING) {
                try {
                    f.FileData = parse_base64_string(f.FileData);
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.err != "BASE64-PARSE-ERROR") {
                        rethrow;
                    }
                    # A decoder error can include the response data.
                    remove f.FileData;
                }
            }
            if (f.FileData.typeCode() != NT_BINARY || (!empty_file && !f.FileData.size())) {
                remove f.FileData;
                auto url = f.Url ?? f.FileUrl;
                if (url.typeCode() != NT_STRING || url !~ /^https?:\/\/[^\/\s?#]+(?:[\/?#][^\s]*)?$/i) {
                    ConvertApiDataProviderBase::missingResult(status, count);
                }
                f.Url = url;
            }
            files += f;
        }
        rv.Files = files;
        return rv;
    }

    private static missingResult(int status, int count) {
        throw "CONVERTAPI-API-ERROR", sprintf("HTTP %d returned no usable file result (file count %d). The conversion "
            "may have completed and you may have been charged.", status, count),
            {"status_code": status, "file_count": count};
    }

    #! Checks a source or destination format before it is used in a URL path
    /** @param fmt the format, ex: \c "docx", \c "pdf" or \c "delete-pages"

        @return the format in lower case

        @throw CONVERTAPI-ERROR the format contains invalid characters, or is the \c * wildcard, which would select
        an arbitrary converter
    */
    static string checkFormat(string fmt) {
        if (fmt !~ /^[a-z0-9][a-z0-9\-_.]*$/i) {
            throw "CONVERTAPI-ERROR", sprintf("invalid format %y; expecting a format name such as \"docx\" or "
                "\"pdf\"", fmt);
        }
        return fmt.lwr();
    }

    #! Makes a POST request to the ConvertAPI API
    /** @param path the API path
        @param body the request body
        @param timeout_ms a transport deadline for this request only, in milliseconds; if not given, the client's
        request timeout applies
        @return the response body

        @throw CONVERTAPI-API-ERROR if the response indicates an error
    */
    hash<auto> doPost(string path, *hash<auto> body, *int timeout_ms) {
        auto rv = doRestRequest("POST", path, body, timeout_ms);
        return rv.typeCode() == NT_HASH ? rv : {};
    }

    #! Makes a GET request to the ConvertAPI API and returns a hash response
    /** @param path the API path
        @return the response body

        @throw CONVERTAPI-API-ERROR if the response indicates an error
    */
    hash<auto> doGet(string path) {
        auto rv = doRestRequest("GET", path);
        return rv.typeCode() == NT_HASH ? rv : {};
    }

    #! Makes a GET request to the ConvertAPI API and returns the response body of any type
    /** The \c info endpoints return lists.

        @param path the API path
        @return the response body

        @throw CONVERTAPI-API-ERROR if the response indicates an error
    */
    auto doGetAny(string path) {
        return doRestRequest("GET", path);
    }

    #! Makes a REST request with retry handling
    /** @param method the HTTP method
        @param path the API path
        @param body optional request body
        @param timeout_ms a transport deadline for this request only, in milliseconds; if not given, the client's
        request timeout applies; the client's own timeout is not changed
        @param reader the reader of what is cached, with the client for the request; if not given, the provider's own
        client is used
        @param full_response return the response with its HTTP status for conversion result validation
        @return the full response or its body

        @throw CONVERTAPI-API-ERROR if the response indicates an error
    */
    private auto doRestRequest(string method, string path, auto body = NOTHING, *int timeout_ms,
            *ConvertApiInfoReader reader, bool full_response = False) {
        RestClientIo::RestClientIo request_client = reader ? reader.client : rest;
        int retries = 0;
        while (True) {
            try {
                *bool send_body = RequestMethods{method};
                if (!exists send_body) {
                    throw "CONVERTAPI-ERROR", sprintf("unsupported HTTP method: %s", method);
                }
                auto response = timeout_ms
                    ? request_client.restDoRequestWithTimeout(method, path, send_body ? body : NOTHING, NOTHING,
                        timeout_ms)
                    : request_client.restDoRequest(method, path, send_body ? body : NOTHING);
                if (reader) {
                    reader.checkResponse(response);
                }
                return full_response ? response : response.body;
            } catch (hash<ExceptionInfo> ex) {
                if (retryRequest(ex, \retries, method)) {
                    continue;
                }
                ConvertApiDataProviderBase::checkError(ex);
                rethrow;
            }
        }
    }

    #! Checks if a request should be retried
    /** Requests are retried after the transport errors of @ref isRetriableTransportError() and after a throttling
        response, HTTP 503 (with which ConvertAPI throttles) or HTTP 429, after the delay that the server asks for (see
        @ref getRetryAfterWait()).  Both waits are made with
        \c DataProviderRetryUtil::waitTransportRetry(), whose unit is one second unless a process shortens it with
        \c DataProviderRetryUtil::setTransportRetryDelayUnit(), for example to test a retry without waiting
    */
    private bool retryRequest(hash<ExceptionInfo> ex, reference<int> retries, string method) {
        if (retries >= MaxRetries || DataProviderRetryUtil::retriesSuppressed()) {
            return False;
        }
        if (ConvertApiDataProviderBase::isRetriableTransportError(ex, method)) {
            ++retries;
            DataProviderRetryUtil::waitTransportRetry(pow(2, retries));
            return True;
        }
        # Retry on throttling responses: ConvertAPI throttles with HTTP 503 and a Retry-After header (see
        # https://www.convertapi.com/docs/throttle-and-fallback), other services with HTTP 429.  The server refused the
        # request, so it can be sent again, also a conversion (a POST request), which is not sent again after a
        # transport error, as that does not show whether it was performed
        if (ex.err == "REST-RESPONSE-ERROR" && (ex.arg.status_code == 503 || ex.arg.status_code == 429)) {
            *int wait_secs = ConvertApiDataProviderBase::getRetryAfterWait(ex.arg.headers."retry-after");
            if (!exists wait_secs) {
                return False;
            }
            ++retries;
            DataProviderRetryUtil::waitTransportRetry(wait_secs);
            return True;
        }
        return False;
    }

    #! Returns @ref True if a request that failed with the given transport error is to be sent again
    /** A conversion (a \c POST request) is not sent again after a transport error: the connection can fail after
        ConvertAPI performed the conversion, which would then be charged again.  The HTTP client already sends a
        request again when that is safe, for example when it was not submitted (see
        \c HttpClientIo::HttpClientConnectionManager::resendRequest()).  Other requests are retried after the
        transport errors of @ref RetrySet (see \c DataProviderRetryUtil::isRetriableTransportError()).

        @param ex the exception raised by the request
        @param method the HTTP method of the request

        @return @ref True if the request is to be sent again
    */
    static bool isRetriableTransportError(hash<auto> ex, string method) {
        return method != "POST" && DataProviderRetryUtil::isRetriableTransportError(ex, RetrySet);
    }

    #! Returns how long to wait before a throttled request is sent again, in seconds
    /** @param retry_after the value of the \c Retry-After header of the throttling response (HTTP 503 or 429), if any

        @return the delay in seconds that the header gives (at least 1), @ref DefaultRetryAfter if there is no
        header, or @ref NOTHING if the request is not to be sent again: the server asks for a longer wait than
        @ref MaxRetryAfter, or gives the time in another form than a number of seconds, so a retry could come before
        the server permits it
    */
    static *int getRetryAfterWait(*string retry_after) {
        if (!retry_after.val()) {
            return DefaultRetryAfter;
        }
        if (retry_after !~ /^\s*[0-9]+\s*$/) {
            return;
        }
        int wait_secs = retry_after.toInt();
        if (wait_secs > MaxRetryAfter) {
            return;
        }
        return wait_secs < 1 ? 1 : wait_secs;
    }

    #! Raises a ConvertAPI error response as a \c CONVERTAPI-API-ERROR exception
    /** ConvertAPI reports errors with an HTTP error status and a body with \c Code and \c Message keys, for
        example <tt>{"Code": 4011, "Message": "Unauthorized. Invalid or missing API credentials."}</tt>.

        @param ex the exception raised by the REST client

        @throw CONVERTAPI-API-ERROR the exception is a ConvertAPI error response; the exception argument is the
        argument of the original exception (with \c status_code and \c body keys)
    */
    static checkError(hash<ExceptionInfo> ex) {
        if (ex.err == "REST-RESPONSE-ERROR" && ex.arg.body.typeCode() == NT_HASH && ex.arg.body.Message) {
            throw "CONVERTAPI-API-ERROR", sprintf("%s (code %y, HTTP status %y)", ex.arg.body.Message,
                ex.arg.body.Code, ex.arg.status_code), ex.arg;
        }
    }
}

#! The client that reads what @ref ConvertApiDataProviderBase caches for the process
/** What is cached for the strict process-wide TLS verification mode must come from a verified server.  The mode applies
    to new connections only, so the provider's own client can have a connection that was opened in the tolerant mode,
    and the mode can change before a connection is opened.  If neither the options of the client nor those of its
    connection manager set the verification themselves, what is read for the strict mode is therefore read on a new
    connection that verifies the server whatever the mode is, with a client that sends the current default headers (and
    so the current credential) of the provider's own client and has its connection path and timeouts.

    Otherwise the provider's own client is used, also for the strict mode, and the server is verified as its options
    say: not at all with \c accept_all_certs, which a connection manager follows also if it has a verification mode.
    These options do not change and are part of the key, so the answer is given only to clients with the same options.
    In the same way, an answer that is cached for the tolerant mode is given only to clients in that mode.

    The client of the reader has no login data: no token, refresh token, grant, client secret, user name or signer, and
    no code that stores a login.  It therefore cannot log in or renew a token, whatever the service answers and however
    long the request takes; only the provider's client does, as another client would leave it with a refresh token that
    has been used.  Its options are those of @ref ReaderOptions; each other option of the provider's client is in
    @ref CoveredOptions, or it makes the reader use the provider's client, and the answers are then for the provider
    only.
*/
class ConvertApiInfoReader {
    public {
        #! The options of the provider's client that the client of the reader is created with
        const ReaderOptions = {
            "data": True,
            "encoding": True,
            "send_encoding": True,
            "content_encoding": True,
            "no_charset": True,
            "assume_encoding": True,
            "pre_encoded_urls": True,
            "encode_chars": True,
            "request_max_redirects": True,
            "redacted_headers": True,
            "redacted_value_headers": True,
        };

        #! The options of the provider's client that the client of the reader does not need
        const CoveredOptions = {
            # given as the client has them now; "default_path" is the connection path if the URL has none
            "url": True,
            "default_path": True,
            "headers": True,
            "cookie": True,
            "sensitive_headers": True,
            "logger": True,
            # the connection manager, a copy of that of the client, has them, also the proxy and the client certificate
            "protocol": True,
            "http_version": True,
            "connect_timeout": True,
            "timeout": True,
            "io_timeout": True,
            "enable_http3": True,
            "allow_get_body": True,
            "encoding_passthru": True,
            "proxy": True,
            "max_connections_per_host": True,
            "max_streams_per_connection": True,
            "max_redirects": True,
            "max_response_body_size": True,
            "redirect_passthru": True,
            "enable_cookies": True,
            "ssl_verify_mode": True,
            "ssl_verify_cert": True,
            "accept_all_certs": True,
            "ssl_trust_store": True,
            "ssl_ca_file": True,
            "ssl_ca_path": True,
            "ssl_pinned_cert": True,
            "ssl_cert_path": True,
            "ssl_cert_data": True,
            "ssl_cert_der": True,
            "ssl_key_path": True,
            "ssl_key_data": True,
            "ssl_key_der": True,
            "ssl_key_password": True,
            # the login: the current credential is in the default headers
            "apikey": True,
            "region": True,
            "token": True,
            "token_type": True,
            "token_api_key_header": True,
            "oauth2_grant_type": True,
            "oauth2_client_id": True,
            "oauth2_client_secret": True,
            "oauth2_sealed_credentials": True,
            "oauth2_client_assertion_type": True,
            "oauth2_client_assertion": True,
            "oauth2_client_assertion_provider": True,
            "oauth2_token_url": True,
            "oauth2_alt_token_url": True,
            "oauth2_scopes": True,
            "oauth2_scope_separator_char": True,
            "oauth2_auth_args": True,
            "oauth2_token_args": True,
            "oauth2_auth_url": True,
            "oauth2_redirect_url": True,
            "oauth2_auto_refresh": True,
            "oauth2_token_use_basic_auth": True,
            "oauth2_token_auth_secret_only": True,
            "oauth2_token_expiry": True,
            "oauth2_token_expiry_hint": True,
            "oauth2_refresh_token": True,
            "oauth2_pkce": True,
            "oauth2_alt_url_subst": True,
            "oauth2_redirect_passthrough_state": True,
            "oauth2_app": True,
            "custom_token_auth": True,
            "custom_token_location": True,
            "custom_token_method": True,
            "custom_token_path": True,
            "skip_login": True,
            "update_options": True,
            # not possible with the Authorization header that a ConvertAPI client always has
            "negotiate_auth": True,
            "negotiate_service_principal": True,
            "negotiate_keytab": True,
            "negotiate_credential_cache": True,
            "negotiate_preemptive": True,
            "negotiate_delegation_mode": True,
            # an error or an answer that cannot be read is never cached
            "error_passthru": True,
            "allow_any_response": True,
            # for pings only
            "ping_method": True,
            "ping_path": True,
            "ping_headers": True,
            "ping_body": True,
            "disable_automatic_pings": True,
        };

        #! The client for the requests
        RestClientIo::RestClientIo client;

        #! @ref True if other providers can get the answers; otherwise they are for the provider only
        bool shared = True;

        #! @ref True if @ref client is a client of the reader, which verifies the server
        bool verifies = False;
    }

    private {
        #! The connection path that the key of the answers is made with
        *string connection_path;

        #! The token of the provider's client whose header the client of the reader has
        *string token;

        #! @ref True if the provider's client can renew its token
        bool has_login = False;

        #! @ref True if the URL of the client is not an \c http URL
        bool secure;
    }

    #! Creates the object
    /** @param rest the client of the provider
        @param strict @ref True to read for the strict process-wide TLS verification mode
        @param connection_path the connection path that the key of the answers is made with, if any
        @param logger the logger of the provider, if any
    */
    constructor(ConvertApiRestClient::ConvertApiRestClientIo rest, bool strict, *string connection_path,
            *LoggerInterface logger) {
        self.connection_path = connection_path;
        client = rest;
        secure = rest.getUrl() !~ /^http:/i;
        HttpClientIo::HttpClientConnectionManager mgr = rest.getConnectionManager();
        hash<auto!> tls = mgr.getTlsOptions();
        if (!strict || exists tls.ssl_verify_mode || tls.accept_all_certs) {
            return;
        }
        hash<auto> opts = rest.getConstructorOptions();
        has_login = (opts.oauth2_grant_type.val() && opts.oauth2_grant_type != "none")
            || opts.custom_token_auth.val();
        hash<UrlInfo> url_info = parse_url(rest.getUrl());
        # the copy of a connection manager does not have a client certificate that is bound to the server, and user
        # information in the URL is a login
        if (mgr.hasBoundTlsCredentials() || exists url_info.username || exists url_info.password
            || !ConvertApiInfoReader::canReadWith(opts, has_login)) {
            shared = False;
            return;
        }
        tls.ssl_verify_mode = SSL_VERIFY_PEER;
        # closed with the reader, as nothing else refers to it
        HttpClientIo::HttpClientConnectionManager verifying;
        try {
            verifying = mgr.copyWithTlsOptions(tls);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "PERMISSION-DENIED") {
                rethrow;
            }
            # code that was lent the client may not copy its connection manager
            shared = False;
            return;
        }
        client = new RestClientIo::RestClientIo(opts{keys ReaderOptions} + {
            "url": rest.getUrl(),
            "url_path_mask_source": rest,
            # so that a redirect to another server does not get them, as with the provider's client
            "sensitive_headers": rest.getSensitiveHeaders(),
            "logger": logger ?? opts.logger,
        }, verifying);
        verifies = True;
        # the settings that the client has now, which can differ from those that it was created with
        takeCredentials(rest);
        client.setConnectionPath(connection_path);
        client.setConnectTimeout(rest.getConnectTimeout());
        client.setTimeout(rest.getTimeout());
    }

    #! Returns @ref True if a client without the login data can read with the given options of the provider's client
    /** @param opts the options
        @param has_login @ref True if the provider's client can renew its token

        @return @ref False if an option is set that is not known here, so that it is not ignored, or if there is a user
        name that is not that of a login for a token, as the service can ask for another form of the credentials
    */
    private:internal static bool canReadWith(hash<auto> opts, bool has_login) {
        foreach hash<auto> i in (opts.pairIterator()) {
            if (exists i.value && !ReaderOptions{i.key} && !CoveredOptions{i.key}
                && !(has_login && (i.key == "username" || i.key == "password"))) {
                return False;
            }
        }
        return True;
    }

    #! Gives the client of the reader the default headers that the provider's client has now, with its credential
    takeCredentials(ConvertApiRestClient::ConvertApiRestClientIo rest) {
        # the token is read first: if it is renewed in between, the reader only asks once more
        token = rest.getToken();
        client.replaceDefaultHeaders(rest.getDefaultHeaders());
    }

    #! Checks the way that an answer came
    /** An answer that came through a redirect to an \c http URL is not from a server that TLS identifies, also if the
        last redirect leads to an \c https URL again: it is not given to other providers.
    */
    checkResponse(hash<RestClient::RestResponseInfo> response) {
        if (secure && ((response.effective_url.val() && response.effective_url !~ /^https:/i)
            || (map True, response.redirects, $1.target_url !~ /^https:/i))) {
            shared = False;
        }
    }

    #! Returns @ref True if a token that is refused can be renewed: not an API key, nor that of the provider's client
    bool canRenew() {
        return verifies && has_login;
    }

    #! Returns @ref True if the provider's client has another token than the client of the reader
    bool hasNewToken(ConvertApiRestClient::ConvertApiRestClientIo rest) {
        return rest.getToken() !== token;
    }

    #! Returns @ref True if the answers belong to the key that was made with the connection path
    /** The provider's client reads with the path that it has at the time of the request
    */
    bool isKeyValid(ConvertApiRestClient::ConvertApiRestClientIo rest) {
        return verifies || rest.getConnectionPath() === connection_path;
    }
}

} # namespace ConvertApiDataProvider
