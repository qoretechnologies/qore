# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore UnstructuredDataProvider class definitions

/* UnstructuredDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace UnstructuredDataProvider {
#! Partition options shared by every Unstructured partitioning action
/** The endpoint options are sent as form fields of <tt>POST /general/v0/general</tt>.
    @c expand_text_ligatures controls local processing of the response.
*/
public const UnstructuredPartitionOptionFields = {
    "expand_text_ligatures": {
        "display_name": "Expand text ligatures",
        "short_desc": "Expand alphabetic presentation ligatures in element text",
        "desc": "Expand typographic ligatures such as `ﬁ` to their letters (`fi`) in each element's `text`. "
            "Use this for searchable prose. The default preserves the original text. "
            "Element IDs, metadata and source documents are always preserved.",
        "type": AbstractDataProviderTypeMap."*softbool",
    },
    "strategy": {
        "display_name": "Strategy",
        "short_desc": "Partitioning strategy",
        "desc": "Hosted Transform accepts auto (balanced) or hi_res (best). Self-hosted choices follow.\n\n"
            "- `auto` — let Unstructured choose based on the document\n"
            "- `fast` — text extraction only; fastest and cheapest, but no OCR\n"
            "- `hi_res` — layout-model inference; needed for accurate tables and "
            "element types (the API default)\n"
            "- `ocr_only` — OCR the whole document; for scans with no text layer\n"
            "- `od_only` — object detection only\n"
            "- `vlm` — use a vision language model; see `vlm_model_provider` and `vlm_model`",
        "type": AbstractDataProviderTypeMap."*softstring",
        "allowed_values": (
            <AllowedValueInfo>{"value": "auto", "display_name": "Auto"},
            <AllowedValueInfo>{"value": "fast", "display_name": "Fast"},
            <AllowedValueInfo>{"value": "hi_res", "display_name": "Hi-res"},
            <AllowedValueInfo>{"value": "ocr_only", "display_name": "OCR only"},
            <AllowedValueInfo>{"value": "od_only", "display_name": "Object detection only"},
            <AllowedValueInfo>{"value": "vlm", "display_name": "Vision language model"},
        ),
        "preselected": True,
    },
    "content_type": {
        "display_name": "Content type",
        "short_desc": "MIME type hint for the document",
        "desc": "MIME type of the document content, in `type/subtype` form.\n\n"
            "Unstructured uses this to decide how to parse the input, so setting it matters "
            "for any text format that carries structure.  Content submitted as `text/plain` "
            "is not parsed for markup: HTML returns as a single element holding the raw "
            "markup, and Markdown keeps its `#` and `-` markers in the element text.",
        "type": AbstractDataProviderTypeMap."*softstring",
        "example_value": "text/markdown",
        "preselected": True,
    },
    "chunking_strategy": {
        "display_name": "Chunking strategy",
        "short_desc": "Server-side chunking strategy",
        "desc": "Groups the partitioned elements into chunks server-side, returning "
            "`CompositeElement` chunks instead of the raw element tree.\n\n"
            "- `basic` — fill each chunk up to the size limits\n"
            "- `by_title` — start a new chunk at each section heading\n"
            "- `by_page` — start a new chunk at each page boundary\n"
            "- `by_similarity` — group topically similar elements; see `similarity_threshold`\n\n"
            "When unset, no chunking is performed and the other chunking options are ignored.",
        "type": AbstractDataProviderTypeMap."*softstring",
        "allowed_values": (
            <AllowedValueInfo>{"value": "basic", "display_name": "Basic"},
            <AllowedValueInfo>{"value": "by_title", "display_name": "By title"},
            <AllowedValueInfo>{"value": "by_page", "display_name": "By page"},
            <AllowedValueInfo>{"value": "by_similarity", "display_name": "By similarity"},
        ),
        "preselected": True,
    },
    "languages": {
        "display_name": "Languages",
        "short_desc": "Document language hints (ISO codes)",
        "desc": "List of ISO 639 language codes present in the document, used to guide "
            "partitioning and OCR.",
        "type": AbstractDataProviderTypeMap."*softlist",
        "example_value": ("eng",),
    },
    "coordinates": {
        "display_name": "Coordinates",
        "short_desc": "Include layout coordinates in each element",
        "desc": "When `True`, each element includes its bounding box in "
            "`metadata.coordinates`.",
        "type": AbstractDataProviderTypeMap."*softbool",
    },
    "extract_image_block_types": {
        "display_name": "Extract image block types",
        "short_desc": "Element types to return as base64 images",
        "desc": "Element types to extract as images, returned base64-encoded in "
            "`metadata.image_base64`.\n\n"
            "Use it to keep figures and tables that carry meaning no text extraction can "
            "recover — charts, diagrams, scanned tables — alongside the text.",
        "type": AbstractDataProviderTypeMap."*softlist",
        "example_value": ("Image", "Table"),
    },
    "include_page_breaks": {
        "display_name": "Include page breaks",
        "short_desc": "Emit an element at each page boundary",
        "desc": "When `True`, a `PageBreak` element is emitted at each page boundary.",
        "type": AbstractDataProviderTypeMap."*softbool",
    },
    "starting_page_number": {
        "display_name": "Starting page number",
        "short_desc": "Page number to assign to the first page",
        "desc": "Page number to assign to the first page of the submitted document.  Set it "
            "when submitting a slice of a larger document so that `metadata.page_number` "
            "stays correct.",
        "type": AbstractDataProviderTypeMap."*softint",
    },
    "unique_element_ids": {
        "display_name": "Unique element IDs",
        "short_desc": "Assign a unique ID to every element",
        "desc": "When `True`, every element gets a UUID.  By default the ID is a hash of the "
            "element's text, so identical text produces identical IDs.",
        "type": AbstractDataProviderTypeMap."*softbool",
    },
    "pdf_infer_table_structure": {
        "display_name": "Infer PDF table structure",
        "short_desc": "Reconstruct table structure in PDFs",
        "desc": "When `True` (the API default), `Table` elements from PDFs carry an HTML "
            "rendering of the table in `metadata.text_as_html`.  Requires the `hi_res` "
            "strategy.",
        "type": AbstractDataProviderTypeMap."*softbool",
    },
    "skip_infer_table_types": {
        "display_name": "Skip table inference for",
        "short_desc": "Document types to skip table extraction for",
        "desc": "Document types to skip table extraction for, for example `pdf`, `jpg` or "
            "`heic`.",
        "type": AbstractDataProviderTypeMap."*softlist",
    },
    "hi_res_model_name": {
        "display_name": "Hi-res model name",
        "short_desc": "Layout model to use with the hi_res strategy",
        "desc": "Name of the layout inference model used when `strategy` is `hi_res`.",
        "type": AbstractDataProviderTypeMap."*softstring",
        "example_value": "yolox",
    },
    "vlm_model_provider": {
        "display_name": "VLM provider",
        "short_desc": "Vision language model provider",
        "desc": "Provider of the vision language model used when `strategy` is `vlm`.",
        "type": AbstractDataProviderTypeMap."*softstring",
        "allowed_values": (
            <AllowedValueInfo>{"value": "openai", "display_name": "OpenAI"},
            <AllowedValueInfo>{"value": "anthropic", "display_name": "Anthropic"},
            <AllowedValueInfo>{"value": "bedrock", "display_name": "AWS Bedrock"},
            <AllowedValueInfo>{"value": "anthropic_bedrock", "display_name": "Anthropic on Bedrock"},
            <AllowedValueInfo>{"value": "vertexai", "display_name": "Google Vertex AI"},
            <AllowedValueInfo>{"value": "google", "display_name": "Google"},
            <AllowedValueInfo>{"value": "azure_openai", "display_name": "Azure OpenAI"},
        ),
    },
    "vlm_model": {
        "display_name": "VLM model",
        "short_desc": "Vision language model to use",
        "desc": "Vision language model to use when `strategy` is `vlm`; must be available from "
            "`vlm_model_provider`.",
        "type": AbstractDataProviderTypeMap."*softstring",
        "example_value": "gpt-4o",
    },
    "xml_keep_tags": {
        "display_name": "Keep XML tags",
        "short_desc": "Retain XML tags in extracted text",
        "desc": "When `True`, XML tags are retained in the extracted text instead of being "
            "stripped.",
        "type": AbstractDataProviderTypeMap."*softbool",
    },
    "include_slide_notes": {
        "display_name": "Include slide notes",
        "short_desc": "Include presenter notes from presentations",
        "desc": "When `True` (the API default), presenter notes in PPTX documents are "
            "partitioned along with the slides.",
        "type": AbstractDataProviderTypeMap."*softbool",
    },
    "encoding": {
        "display_name": "Text encoding",
        "short_desc": "Character encoding used to decode the input",
        "desc": "Character encoding used to decode the document text; defaults to `utf-8`.",
        "type": AbstractDataProviderTypeMap."*softstring",
        "example_value": "utf-8",
    },
    "max_characters": {
        "display_name": "Maximum chunk size",
        "short_desc": "Hard character limit per chunk",
        "desc": "Hard maximum number of characters in a chunk; a larger element is split.  "
            "Applies only when `chunking_strategy` is set.",
        "type": AbstractDataProviderTypeMap."*softint",
        "example_value": 500,
    },
    "new_after_n_chars": {
        "display_name": "Soft chunk size",
        "short_desc": "Soft character limit per chunk",
        "desc": "Soft maximum: a chunk is closed once it reaches this length, without "
            "splitting the element that crosses it.  Applies only when `chunking_strategy` "
            "is set.",
        "type": AbstractDataProviderTypeMap."*softint",
        "example_value": 1500,
    },
    "combine_under_n_chars": {
        "display_name": "Combine under N characters",
        "short_desc": "Merge chunks smaller than this",
        "desc": "Consecutive chunks are combined until they reach this length, so that a "
            "short section does not become a chunk of its own.  Applies only when "
            "`chunking_strategy` is set.",
        "type": AbstractDataProviderTypeMap."*softint",
        "example_value": 500,
    },
    "overlap": {
        "display_name": "Chunk overlap",
        "short_desc": "Characters carried over between chunks",
        "desc": "Number of characters drawn from the end of one chunk and prefixed to the "
            "next, so that context is not lost at a chunk boundary.  By default this applies "
            "only to chunks produced by splitting an oversized element; see `overlap_all`.",
        "type": AbstractDataProviderTypeMap."*softint",
        "example_value": 0,
    },
    "overlap_all": {
        "display_name": "Overlap all chunks",
        "short_desc": "Apply the overlap between every pair of chunks",
        "desc": "When `True`, `overlap` is applied between every pair of adjacent chunks, not "
            "only those produced by splitting an oversized element.",
        "type": AbstractDataProviderTypeMap."*softbool",
    },
    "multipage_sections": {
        "display_name": "Multipage sections",
        "short_desc": "Allow a chunk to span pages",
        "desc": "When `True` (the API default), a chunk may span more than one page.",
        "type": AbstractDataProviderTypeMap."*softbool",
    },
    "include_orig_elements": {
        "display_name": "Include original elements",
        "short_desc": "Return the elements each chunk was built from",
        "desc": "When `True` (the API default), each chunk carries the elements it was "
            "assembled from in `metadata.orig_elements`.",
        "type": AbstractDataProviderTypeMap."*softbool",
    },
    "similarity_threshold": {
        "display_name": "Similarity threshold",
        "short_desc": "Minimum similarity for by_similarity chunking",
        "desc": "Value between `0.0` and `1.0` giving the minimum similarity two elements "
            "must have to land in the same chunk.  Applies only when `chunking_strategy` is "
            "`by_similarity`.",
        "type": AbstractDataProviderTypeMap."*softfloat",
        "example_value": 0.5,
    },
    "skip_table_chunking": {
        "display_name": "Skip table chunking",
        "short_desc": "Leave table elements unchunked",
        "desc": "When `True`, `Table` elements are returned whole instead of being chunked.",
        "type": AbstractDataProviderTypeMap."*softbool",
    },
};

public class UnstructuredDataProviderCommon inherits DataProvider::AbstractDataProvider {
    public {
        const ConstructorOptions = {
            "apikey": <DataProviderOptionInfo>{
                "display_name": "API key",
                "short_desc": "Unstructured.io API key",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "Unstructured.io API key (sent as `unstructured-api-key` header).",
                "required": True,
                "sensitive": True,
            },
            "url": <DataProviderOptionInfo>{
                "display_name": "Server URL",
                "short_desc": "Unstructured.io REST API URL",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "URL of the Unstructured.io REST API.",
                "default_value": UnstructuredRestClient::UnstructuredRestClientBase::DefaultUrl,
            },
            "restclient": <DataProviderOptionInfo>{
                "display_name": "REST client",
                "short_desc": "The REST client object to use",
                "type": AbstractDataProviderType::get(
                    new Type("UnstructuredRestClient::UnstructuredRestClientIo"),
                    NOTHING, {DTT_ClientOnly: True}),
                "desc": "The Unstructured REST client to use",
            },
            "platform_url": <DataProviderOptionInfo>{
                "display_name": "Platform API URL",
                "short_desc": "Overrides the derived Unstructured Platform API URL",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "URL of the Unstructured Platform API, which manages connectors, workflows "
                    "and jobs.  Derived from `url` unless set here.",
            },
            "platformclient": <DataProviderOptionInfo>{
                "display_name": "Platform REST client",
                "short_desc": "The Platform API REST client object to use",
                "type": AbstractDataProviderType::get(
                    new Type("UnstructuredRestClient::UnstructuredPlatformRestClientIo"),
                    NOTHING, {DTT_ClientOnly: True}),
                "desc": "The Unstructured Platform API REST client to use",
            },
            "tls_options": <DataProviderOptionInfo>{
                "display_name": "TLS options",
                "short_desc": "The TLS client options of the REST clients that the data provider creates",
                "type": AbstractDataProviderTypeMap."*hash",
                "desc": "The TLS client options of the REST clients that the data provider creates: "
                    "`ssl_verify_cert`, `ssl_verify_mode`, `accept_all_certs`, `ssl_ca_file`, `ssl_ca_path`, "
                    "`ssl_trust_store`, `ssl_pinned_cert`, `ssl_cert_path`, `ssl_cert_data`, `ssl_cert_der`, "
                    "`ssl_key_path`, `ssl_key_data`, `ssl_key_der` and `ssl_key_password` (see "
                    "`HttpClientIo::HttpClientTlsOptions`); other keys are ignored, and an option with a value of "
                    "the wrong type raises `HTTPCLIENT-OPTION-ERROR`, which names the option but not its value.  "
                    "The settings apply to the origin of the partition API URL (`url`, or the URL of a given "
                    "`restclient`): the partition client takes them when no `restclient` is given, and the Platform "
                    "API client, when no `platformclient` is given, takes them for a Platform API URL of that origin, "
                    "and the trust options only for another origin, whose server it verifies; a request to another "
                    "origin (ex: a redirect) verifies its server with the trust options only; without a verification "
                    "setting, the server's TLS certificate and host name are verified as the process-wide TLS "
                    "verification mode says, which verifies them by default",
                "sensitive": True,
            },
        };
    }

    private {
        # Compatibility decompositions of ligatures in Unicode's Alphabetic Presentation Forms block.
        const Ligatures = {
            "ﬀ": "ff", "ﬁ": "fi", "ﬂ": "fl", "ﬃ": "ffi", "ﬄ": "ffl", "ﬅ": "st", "ﬆ": "st",
            "ﬓ": "մն", "ﬔ": "մե", "ﬕ": "մի", "ﬖ": "վն", "ﬗ": "մխ", "ﭏ": "אל",
        };

        *UnstructuredRestClient::UnstructuredRestClientIo rest;

        #! The Platform API client, built on demand from the same credentials
        *UnstructuredRestClient::UnstructuredPlatformRestClientIo platform_rest;

        #! Options to build the Platform API client from, when one was not supplied
        *hash<auto> platform_opts;
    }

    private:internal {
        #! The TLS client options of the \c tls_options option for the Platform API client, checked
        *hash<auto> platform_tls;
    }

    constructor(UnstructuredRestClient::UnstructuredRestClientIo rest) {
        self.rest = rest;
    }

    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (copts.restclient) {
            rest = copts.restclient;
        } else {
            if (!copts.apikey.val()) {
                throw "CONSTRUCTOR-ERROR",
                    "missing required 'apikey' argument for Unstructured API "
                    "communication";
            }
            # the TLS client options of the tls_options option; the server's TLS certificate and host name are
            # verified unless they opt out (qore#9130)
            rest = new UnstructuredRestClient::UnstructuredRestClientIo({
                "url": copts.url,
                "apikey": copts.apikey,
            } + HttpClientIo::http_client_tls_client_options(copts.tls_options));
        }
        if (copts.platformclient) {
            platform_rest = copts.platformclient;
        } else if (copts.apikey.val()) {
            # When building from a caller-supplied restclient without an explicit url option,
            # take the URL from the restclient rather than the hosted default filled in by
            # checkOptions() so self-hosted credentials are never routed to the hosted Platform API.
            *string eff_url = (copts.restclient && !options.url.val()) ? rest.getUrl() : copts.url;
            platform_opts = {
                "apikey": copts.apikey,
                "url": eff_url,
                "platform_url": copts.platform_url,
            };
            # the TLS client options of the tls_options option, which apply to the origin of the partition API
            # (qore#9130)
            platform_tls = HttpClientIo::http_client_tls_client_options(copts.tls_options);
        }
    }

    #! Formats the partition result for both file and text requests
    private static hash<auto> partitionResult(hash<auto> result, *bool expand_text_ligatures) {
        list<hash<auto>> elt_list = result.elements;
        if (expand_text_ligatures) {
            foreach hash<auto> element in (\elt_list) {
                if (element.text.typeCode() == NT_STRING && element.text =~ /[ﬀ-ﬆﬓ-ﬗﭏ]/) {
                    foreach hash<auto> pair in (Ligatures.pairIterator()) {
                        element.text = replace(element.text, pair.key, pair.value);
                    }
                }
            }
        }
        return {"elt_list": elt_list, "page_count": result.page_count};
    }

    #! Returns the Platform API client, building it on first use
    /** @throw PLATFORM-CLIENT-ERROR the provider was built from a partition client alone, so there are
        no credentials to build a Platform API client from; supply \c platformclient or \c apikey
    */
    UnstructuredRestClient::UnstructuredPlatformRestClientIo getPlatformClient() {
        if (!platform_rest) {
            if (!platform_opts) {
                throw "PLATFORM-CLIENT-ERROR", "this data provider was created from a partition API "
                    "client alone, which carries no credentials for the Unstructured Platform API; "
                    "create it from a connection, or pass 'apikey' or 'platformclient'";
            }
            # the options may be narrowed (ex: hash<string, string>), and TLS options of other types are added
            hash<auto!> opts = platform_opts;
            if (platform_tls) {
                # the TLS client options of the tls_options option apply to the origin of the partition API: a
                # Platform API URL of another origin takes the trust options only, and its server is verified without
                # the verification opt-out, the pin and the client certificate (qore#9124, qore#9130)
                # the URL of the partition API that the Platform API URL is derived from (see the constructor)
                string partition_url = platform_opts.url ?? "";
                string platform_url = UnstructuredRestClient::UnstructuredPlatformRestClientIo::getPlatformOptions(
                    platform_opts).url;
                opts += HttpRedirectFollower::isSameOrigin(partition_url, platform_url)
                    ? platform_tls
                    : RestClient::rest_tls_options_for_url(platform_tls, partition_url, platform_url);
            }
            UnstructuredRestClient::UnstructuredPlatformRestClientIo p =
                new UnstructuredRestClient::UnstructuredPlatformRestClientIo(opts);
            platform_rest = p;
            syncLazyClientLogger(p, rest, True);
            return p;
        }
        return platform_rest;
    }

    #! Sets the logger of the data provider and of its REST clients
    /** Each REST client gets the logger only if the calling code may give it to it (see
        @ref Logger::LoggerWrapper::mayGiveLoggerTo() "LoggerWrapper::mayGiveLoggerTo()"), and keeps its logger
        otherwise

        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change the logger
        of a data provider that its sandbox did not create (see
        @ref Logger::LoggerWrapper::setLogger() "LoggerWrapper::setLogger()")
    */
    setLogger(*LoggerInterface logger) {
        *UnstructuredRestClient::UnstructuredPlatformRestClientIo cur_platform = platform_rest;
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest, cur_platform,));
        if (*UnstructuredRestClient::UnstructuredPlatformRestClientIo after_platform = platform_rest) {
            if (after_platform !== cur_platform) {
                syncLazyClientLogger(after_platform);
            }
        }
    }

    #! Resolves a local document and the common timing options for both Transform actions
    private hash<auto> transformRequest(hash<auto> req, bool parse) {
        string id_field = parse ? "file_id" : "parse_id";
        int sources = (exists req.file_data ? 1 : 0) + (req.file_path.val() ? 1 : 0)
            + (req{id_field}.val() ? 1 : 0);
        if (sources != 1) {
            throw "UNSTRUCTURED-EXTRACT-ERROR", sprintf("give exactly one of 'file_data', 'file_path' and "
                "'%s'; %d given", id_field, sources);
        }
        hash<auto!> request = req - ("file_path", "max_wait", "poll_interval");
        if (req.file_path.val()) {
            # the path is the caller's input: refused before it is read or anything is sent (qore#7806)
            check_caller_file_access("the 'file_path' field of the Transform request");
            *hash<StatInfo> info = hstat(req.file_path);
            # only a regular file is read: a FIFO or a device could block or never end
            if (info && info.type != "REGULAR") {
                throw "UNSTRUCTURED-EXTRACT-ERROR", sprintf("%y is not a regular file (type: %s); give the path of "
                    "a document file", req.file_path, info.type);
            }
            if (info && info.size > UnstructuredRestClient::UnstructuredRestClientIo::ExtractMaxFileSize) {
                throw "UNSTRUCTURED-EXTRACT-ERROR", sprintf("%y is %d bytes long; the Transform API accepts at most %d",
                    req.file_path, info.size, UnstructuredRestClient::UnstructuredRestClientIo::ExtractMaxFileSize);
            }
            request.file_data = ReadOnlyFile::readBinaryFile(req.file_path);
            if (!request.filename.val()) {
                request.filename = basename(req.file_path);
            }
        }
        hash<auto!> options;
        if (exists req.max_wait) {
            options.max_wait = UnstructuredExtractDataProvider::getTimeout("max_wait", req.max_wait);
        }
        if (exists req.poll_interval) {
            options.poll_interval = UnstructuredExtractDataProvider::getTimeout("poll_interval", req.poll_interval);
        }
        if (parse) {
            hash<auto> result = rest.parseData(request, options);
            hash<auto!> rv = UnstructuredExtractDataProvider::getResponse(result);
            rv += result{"elements", "markdown", "source", "degraded_pages"};
            rv.job_id = result.job_id ?? result.id;
            rv.expires_at = result.source.expires_at;
            rv.page_count = result.metadata.page_count ?? result.page_count;
            return rv;
        }
        return UnstructuredExtractDataProvider::getResponse(rest.extractData(request, options));
    }

    #! Sets the Platform API client
    /** The client makes the requests of every user of the provider, so code that is sandboxed, or that acts for
        sandboxed code, sets it only for a provider that its sandbox created.

        @param platform_rest the new client

        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create the provider
        @throw SHARED-OBJECT-ERROR the provider is shared (see @ref Qore::SandboxManager::shareObject()
        "SandboxManager::shareObject()"), and the caller may not change it

        @note The client is not compared with the mark of a sign-in: a provider that has one gets only a client of the
        same sign-in (see @ref DataProvider::AbstractDataProvider::setConnectionSignIn()).
    */
    setPlatformClient(UnstructuredRestClient::UnstructuredPlatformRestClientIo platform_rest) {
        SandboxManager::checkObjectOwnedByCaller(self, "change the Platform API client of");
        self.platform_rest = platform_rest;
    }
}

public class UnstructuredDataProvider inherits UnstructuredDataProviderCommon {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "unstructured",
            "type": "UnstructuredDataProvider",
            "supports_children": True,
            "constructor_options": ConstructorOptions,
            "children_can_support_apis": True,
            "children_can_support_observers": True,
        };
    }

    private:internal {
        #! the process-wide registry of child data providers; private:internal, so that only this class
        #! changes it (qore#6744)
        static hash<string, Reflection::Class> childMap = {
            "partition-text":
                Class::forName("UnstructuredDataProvider::UnstructuredPartitionTextDataProvider"),
            "partition-file":
                Class::forName("UnstructuredDataProvider::UnstructuredPartitionFileDataProvider"),
            "parse":
                Class::forName("UnstructuredDataProvider::UnstructuredParseDataProvider"),
            "extract":
                Class::forName("UnstructuredDataProvider::UnstructuredExtractDataProvider"),
        };
    }

    private {
    }

    constructor(UnstructuredRestClient::UnstructuredRestClientIo rest)
            : UnstructuredDataProviderCommon(rest) {}
    constructor(*hash<auto> options) : UnstructuredDataProviderCommon(options) {}

    string getName() { return ProviderInfo.name; }

    *list<hash<DataProviderSummaryInfo>> getChildProviderSummaryInfo() {
        return (map $1.getConstant("ProviderSummaryInfo").getValue(), childMap.iterator())
            + cast<hash<DataProviderSummaryInfo>>(UnstructuredPlatformDataProvider::ProviderInfo{
                AbstractDataProvider::DataProviderSummaryInfoKeys
            });
    }
    private *list<string> getChildProviderNamesImpl() {
        return (keys childMap) + UnstructuredPlatformDataProvider::ProviderName;
    }
    private *AbstractDataProvider getChildProviderImpl(string name) {
        if (name == UnstructuredPlatformDataProvider::ProviderName) {
            return new UnstructuredPlatformDataProvider(getPlatformClient());
        }
        *Class cls = childMap{name};
        return cls ? cls.newObject(rest) : NOTHING;
    }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

public class UnstructuredDataProviderFactory inherits AbstractDataProviderFactory {
    private {
        static Class cls = new Class("UnstructuredDataProvider");
        const FactoryInfo = <DataProviderFactoryInfo>{
            "name": "unstructured",
            "desc": "Unstructured.io data provider factory",
            "children_can_support_apis": True,
        };
    }
    private hash<DataProviderFactoryInfo> getInfoImpl() { return FactoryInfo; }
    private hash<DataProviderInfo> getProviderInfoImpl() { return UnstructuredDataProvider::ProviderInfo; }
    private Class getClassImpl() { return cls; }
}

public class UnstructuredPartitionTextRequestDataType inherits HashDataType {
    public {
        const Fields = {
            "text": {
                "display_name": "Text",
                "short_desc": "Document text content to partition",
                "desc": "Raw text content of the document to partition.\n\n"
                    "Set `content_type` when the text carries structure — Markdown, HTML or "
                    "CSV — otherwise it is submitted as plain text and its markup is not "
                    "parsed.",
                "type": AbstractDataProviderTypeMap."string",
                "required": True,
                "example_value": "Section One\n\nHello world, this is a test document.",
            },
        } + UnstructuredPartitionOptionFields;
    }

    constructor() : HashDataType("UnstructuredPartitionTextRequest") {
        addQoreFields(Fields);
    }
}

public class UnstructuredPartitionFileRequestDataType inherits HashDataType {
    public {
        const Fields = {
            "file_data": {
                "display_name": "File data",
                "short_desc": "Document content to partition",
                "desc": "Raw content of the document to partition — a PDF, DOCX, PPTX, XLSX, "
                    "image, email or any other format Unstructured supports.\n\n"
                    "Mutually exclusive with `file_path`; exactly one of the two is required.",
                "type": AbstractDataProviderTypeMap."*binary",
                "attr": {
                    "exclusive_with": ("file_path",),
                },
            },
            "file_path": {
                "display_name": "File path",
                "short_desc": "Local path of the document to partition",
                "desc": "Local path of the document to read and partition.\n\n"
                    "Mutually exclusive with `file_data`; exactly one of the two is required.",
                "type": AbstractDataProviderTypeMap."*string",
                "example_value": "/tmp/report.pdf",
                "attr": {
                    "exclusive_with": ("file_data",),
                },
            },
            "filename": {
                "display_name": "File name",
                "short_desc": "Name to report for the document",
                "desc": "Name reported to Unstructured for the document and returned in "
                    "`metadata.filename`.  Defaults to the base name of `file_path`, or to "
                    "`document` when `file_data` is used.",
                "type": AbstractDataProviderTypeMap."*string",
                "example_value": "report.pdf",
            },
        } + UnstructuredPartitionOptionFields;
    }

    constructor() : HashDataType("UnstructuredPartitionFileRequest") {
        addQoreFields(Fields);
    }
}

public class UnstructuredElementMetadataDataType inherits HashDataType {
    private {
        const Fields = {
            "filename": {
                "display_name": "File name",
                "short_desc": "Name of the source document",
                "desc": "Name of the source document the element came from.",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "filetype": {
                "display_name": "File type",
                "short_desc": "MIME type of the source document",
                "desc": "MIME type Unstructured detected for the source document, "
                    "for example `application/pdf`.",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "languages": {
                "display_name": "Languages",
                "short_desc": "Languages detected in the element",
                "desc": "ISO 639 language codes detected in the element's text.",
                "type": AbstractDataProviderTypeMap."*softlist",
            },
            "page_number": {
                "display_name": "Page number",
                "short_desc": "1-based page the element appears on",
                "desc": "1-based page the element appears on; present for paginated formats "
                    "such as PDF, DOCX and PPTX.",
                "type": AbstractDataProviderTypeMap."*int",
            },
            "parent_id": {
                "display_name": "Parent element ID",
                "short_desc": "ID of the element this one is nested under",
                "desc": "`element_id` of the element this one is nested under, normally the "
                    "`Title` that heads the section.  Use it to rebuild the document "
                    "hierarchy from the flat element list.",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "category_depth": {
                "display_name": "Category depth",
                "short_desc": "Nesting depth of the element's category",
                "desc": "Nesting depth of the element within its category; `0` is the "
                    "outermost heading or list level.",
                "type": AbstractDataProviderTypeMap."*int",
            },
            "text_as_html": {
                "display_name": "Text as HTML",
                "short_desc": "HTML rendering of a table element",
                "desc": "HTML rendering of a `Table` element, preserving its row and column "
                    "structure.  Returned when the table structure was inferred; see "
                    "`pdf_infer_table_structure`.",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "image_base64": {
                "display_name": "Image data",
                "short_desc": "Base64-encoded image extracted from the element",
                "desc": "Base64-encoded image data for the element, returned only for the "
                    "element types named in `extract_image_block_types`.",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "image_mime_type": {
                "display_name": "Image MIME type",
                "short_desc": "MIME type of the extracted image",
                "desc": "MIME type of the data in `image_base64`.",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "coordinates": {
                "display_name": "Coordinates",
                "short_desc": "Layout coordinates of the element on the page",
                "desc": "Layout coordinates of the element, returned when the `coordinates` "
                    "option is enabled.  Carries the bounding-box `points` and the "
                    "`system`, `layout_width` and `layout_height` they are expressed in.",
                "type": AbstractDataProviderTypeMap."*hash",
            },
            "links": {
                "display_name": "Links",
                "short_desc": "Hyperlinks found in the element",
                "desc": "Hyperlinks found in the element's text.",
                "type": AbstractDataProviderTypeMap."*softlist",
            },
            "emphasized_text_contents": {
                "display_name": "Emphasized text",
                "short_desc": "Emphasized runs of text in the element",
                "desc": "Runs of text that carry emphasis (bold, italic) in the source "
                    "document.",
                "type": AbstractDataProviderTypeMap."*softlist",
            },
            "emphasized_text_tags": {
                "display_name": "Emphasis tags",
                "short_desc": "Emphasis markers for the emphasized text runs",
                "desc": "Emphasis markers corresponding to `emphasized_text_contents`, for "
                    "example `b` and `i`.",
                "type": AbstractDataProviderTypeMap."*softlist",
            },
            "orig_elements": {
                "display_name": "Original elements",
                "short_desc": "Compressed elements a chunk was built from",
                "desc": "The elements consolidated to form a `CompositeElement` chunk, as a "
                    "compressed base64 string.  Returned only when a chunking strategy is "
                    "used with `include_orig_elements` enabled.",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "url": {
                "display_name": "Source URL",
                "short_desc": "URL the source document was retrieved from",
                "desc": "URL the source document was retrieved from, when applicable.",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "last_modified": {
                "display_name": "Last modified",
                "short_desc": "Last modification timestamp of the source document",
                "desc": "Last modification timestamp reported for the source document.",
                "type": AbstractDataProviderTypeMap."*date",
            },
        };
    }

    constructor() : HashDataType("UnstructuredElementMetadata") {
        addQoreFields(Fields);
        # Unstructured's Element schema declares additionalProperties, and the metadata keys
        # returned depend on the source format and the options used, so unknown keys are kept
        setDefaultOtherFieldType(AbstractDataProviderTypeMap."any");
    }
}

public class UnstructuredElementDataType inherits HashDataType {
    private {
        const Fields = {
            "type": {
                "display_name": "Type",
                "short_desc": "The element's structural type",
                "desc": "Element type assigned by Unstructured, such as `Title`, "
                    "`NarrativeText`, `ListItem`, `Table`, `Image` or `CompositeElement` "
                    "(returned when a chunking strategy is used).",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "text": {
                "display_name": "Text",
                "short_desc": "The element's text content",
                "desc": "Element text content.",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "element_id": {
                "display_name": "Element ID",
                "short_desc": "Unstructured-assigned element ID",
                "desc": "Unstructured-assigned element ID; stable for the same content unless "
                    "`unique_element_ids` is set.",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "metadata": {
                "display_name": "Metadata",
                "short_desc": "Per-element metadata",
                "desc": "Per-element metadata; see "
                    "`UnstructuredElementMetadataDataType`.",
                "type": new UnstructuredElementMetadataDataType(),
            },
        };
    }

    constructor() : HashDataType("UnstructuredElement") {
        addQoreFields(Fields);
    }
}

public class UnstructuredPartitionResponseDataType inherits HashDataType {
    private {
        const Fields = {
            "page_count": {
                "display_name": "Page count",
                "short_desc": "Number of pages reported by the service, when available",
                "type": AbstractDataProviderTypeMap."*int",
            },
            "elt_list": {
                "display_name": "Elements",
                "short_desc": "The typed elements the document was partitioned into",
                "desc": "List of typed elements returned by Unstructured.io, in document order.\n\n"
                    "When a chunking strategy is used, the elements are `CompositeElement` "
                    "chunks rather than the raw element tree.",
                "type": new ListDataType("UnstructuredElementList",
                    new UnstructuredElementDataType(), True),
            },
        };
    }

    constructor() : HashDataType("UnstructuredPartitionResponse") {
        addQoreFields(Fields);
    }
}

public class UnstructuredPartitionTextDataProvider inherits UnstructuredDataProviderCommon {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "partition-text",
            "type": "UnstructuredPartitionTextDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_request": True,
        };
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
        static UnstructuredPartitionTextRequestDataType RequestType =
            new UnstructuredPartitionTextRequestDataType();
        static UnstructuredPartitionResponseDataType ResponseType =
            new UnstructuredPartitionResponseDataType();
    }

    constructor(UnstructuredRestClient::UnstructuredRestClientIo rest)
            : UnstructuredDataProviderCommon(rest) {}
    constructor(*hash<auto> options) : UnstructuredDataProviderCommon(options) {}

    string getName() { return ProviderInfo.name; }
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() { return RequestType; }
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() { return ResponseType; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string text = req.text;
        hash<auto> opts = req - ("text", "expand_text_ligatures");
        hash<auto> result = rest.partitionTextWithInfo(text, opts);
        return partitionResult(result, req.expand_text_ligatures);
    }
}

#! Partitions a document file into a typed element tree
/** This is the action to use for PDFs, Office documents, images, emails and every other binary
    format Unstructured supports; @ref UnstructuredPartitionTextDataProvider is for content
    already held as text.
*/
public class UnstructuredPartitionFileDataProvider inherits UnstructuredDataProviderCommon {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "partition-file",
            "type": "UnstructuredPartitionFileDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_request": True,
        };
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
        static UnstructuredPartitionFileRequestDataType RequestType =
            new UnstructuredPartitionFileRequestDataType();
        static UnstructuredPartitionResponseDataType ResponseType =
            new UnstructuredPartitionResponseDataType();

        #! File name reported when the content is supplied inline with no name
        const DefaultFilename = "document";
    }

    constructor(UnstructuredRestClient::UnstructuredRestClientIo rest)
            : UnstructuredDataProviderCommon(rest) {}
    constructor(*hash<auto> options) : UnstructuredDataProviderCommon(options) {}

    string getName() { return ProviderInfo.name; }
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() { return RequestType; }
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() { return ResponseType; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    #! Partitions the document and returns its element list
    /** @throw PARTITION-FILE-ERROR neither or both of \c file_data and \c file_path were given
        @throw PERMISSION-DENIED \c file_path was given by code restricted from the file system (see
        @ref Util::check_caller_file_access() "check_caller_file_access()")

        @throw REST-RESPONSE-ERROR the server rejected the request
    */
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        if (exists req.file_data && req.file_path.val()) {
            throw "PARTITION-FILE-ERROR", "'file_data' and 'file_path' are mutually exclusive; "
                "give exactly one of them";
        }
        if (req.file_path.val()) {
            # the path is the caller's input: refused before it is read or anything is sent (qore#7806)
            check_caller_file_access("the 'file_path' field of the partition-file request");
        }

        data body;
        *string filename = req.filename;
        if (exists req.file_data) {
            body = req.file_data;
            if (!filename.val()) {
                filename = DefaultFilename;
            }
        } else if (req.file_path.val()) {
            body = ReadOnlyFile::readBinaryFile(req.file_path);
            if (!filename.val()) {
                filename = basename(req.file_path);
            }
        } else {
            throw "PARTITION-FILE-ERROR", "one of 'file_data' or 'file_path' is required";
        }

        # NOTE the content type is both the multipart part's type and Unstructured's own
        # "content_type" hint, so it stays in the options as well
        string content_type = req.content_type ?? MimeTypeUnknown;
        hash<auto> opts = req - ("file_data", "file_path", "filename", "expand_text_ligatures");
        hash<auto> result = rest.partitionWithInfo(filename, content_type, body, opts);
        return partitionResult(result, req.expand_text_ligatures);
    }
}

#! The request type of the extract action
/** @since %UnstructuredDataProvider 1.0
*/
public class UnstructuredExtractRequestDataType inherits HashDataType {
    public {
        const Fields = {
            "schema": {
                "display_name": "Schema",
                "short_desc": "JSON Schema of the data to extract",
                "desc": "The JSON Schema that describes the data to extract, given as an object or as a JSON "
                    "string.\n\n"
                    "Its root is an object whose `properties` name the fields to extract, for example:\n"
                    "```json\n"
                    "{\"type\": \"object\", \"properties\": {\"invoice_number\": {\"type\": \"string\"}, "
                    "\"total\": {\"type\": \"number\"}}}\n"
                    "```\n\n"
                    "Unstructured requires every property of every object and allows no others, so a value "
                    "that the document does not hold should be allowed to be `null`.",
                "type": AbstractDataProviderTypeMap."auto",
                "required": True,
                "example_value": {
                    "type": "object",
                    "properties": {
                        "invoice_number": {"type": "string"},
                        "total": {"type": "number"},
                    },
                },
            },
            "file_data": {
                "display_name": "File data",
                "short_desc": "Content of the document to extract data from",
                "desc": "Content of the document to extract data from: a PDF, DOCX or PPTX document, or a BMP, "
                    "HEIC, JPEG, PNG or TIFF image of up to 100 MB.\n\n"
                    "Give exactly one of `file_data`, `file_path` and `parse_id`.",
                "type": AbstractDataProviderTypeMap."*binary",
                "attr": {
                    "exclusive_with": ("file_path", "parse_id"),
                },
            },
            "file_path": {
                "display_name": "File path",
                "short_desc": "Local path of the document to extract data from",
                "desc": "Local path of the document to read and extract data from.\n\n"
                    "Give exactly one of `file_data`, `file_path` and `parse_id`.  Code that may not use the "
                    "file system cannot give a path.",
                "type": AbstractDataProviderTypeMap."*string",
                "example_value": "/tmp/invoice.pdf",
                "attr": {
                    "exclusive_with": ("file_data", "parse_id"),
                },
            },
            "filename": {
                "display_name": "File name",
                "short_desc": "Name of the document, whose extension gives its type",
                "desc": "Name of the document; Unstructured tells the document's type from its extension.  "
                    "Defaults to the base name of `file_path`; for `file_data` without a name, PDF, PNG, JPEG, BMP "
                    "and TIFF content is recognized.",
                "type": AbstractDataProviderTypeMap."*string",
                "example_value": "invoice.pdf",
            },
            "parse_id": {
                "display_name": "Parse ID",
                "short_desc": "ID of a completed parse to extract data from",
                "desc": "ID of a completed Unstructured parse to extract data from, instead of a document.\n\n"
                    "Give exactly one of `file_data`, `file_path` and `parse_id`.",
                "type": AbstractDataProviderTypeMap."*string",
                "attr": {
                    "exclusive_with": ("file_data", "file_path"),
                },
            },
            "prompt": {
                "display_name": "Prompt",
                "short_desc": "Instructions for the extraction",
                "desc": "Instructions that guide the extraction, for example how to treat values that the "
                    "document gives in more than one place.",
                "type": AbstractDataProviderTypeMap."*string",
                "example_value": "Use the total that includes tax.",
            },
            "profile": {
                "display_name": "Profile",
                "short_desc": "Extraction profile",
                "desc": "The extraction profile; `balanced` is the default.  Not used with `parse_id`.",
                "type": AbstractDataProviderTypeMap."*string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "balanced",
                        "display_name": "Balanced",
                        "short_desc": "Balance speed, cost and accuracy",
                    },
                    <AllowedValueInfo>{
                        "value": "best",
                        "display_name": "Best",
                        "short_desc": "Favor accuracy",
                    },
                ),
            },
            "max_wait": {
                "display_name": "Maximum wait",
                "short_desc": "Maximum time to wait for the result, in seconds",
                "desc": "The maximum time to wait for the result, in seconds.\n\n"
                    "An extraction that takes longer continues on Unstructured's side, and the action fails "
                    "with an error that gives the job's ID and location.",
                "type": AbstractDataProviderTypeMap."*softfloat",
                "default_value": 900.0,
            },
            "poll_interval": {
                "display_name": "Poll interval",
                "short_desc": "Time between checks of a running extraction, in seconds",
                "desc": "The time between checks of an extraction that Unstructured continues in the "
                    "background, in seconds.",
                "type": AbstractDataProviderTypeMap."*softfloat",
                "default_value": 5.0,
            },
        };
    }

    constructor() : HashDataType("UnstructuredExtractRequest") {
        addQoreFields(Fields);
    }
}

#! The type of one document's extracted data
/** @since %UnstructuredDataProvider 1.0
*/
public class UnstructuredExtractedDocumentDataType inherits HashDataType {
    public {
        const Fields = {
            "data": {
                "display_name": "Data",
                "short_desc": "The data extracted from the document",
                "desc": "The data extracted from the document, matching the schema.",
                "type": AbstractDataProviderTypeMap."*hash",
            },
            "field_metadata": {
                "display_name": "Field metadata",
                "short_desc": "Where in the document each value was found",
                "desc": "The citations of the extracted values, keyed by the JSON Pointer of each value (for "
                    "example `/total`); each gives the document elements that the value was found in.",
                "type": AbstractDataProviderTypeMap."*hash",
            },
        };
    }

    constructor() : HashDataType("UnstructuredExtractedDocument") {
        addQoreFields(Fields);
    }
}

#! The type of a warning of an extraction
/** @since %UnstructuredDataProvider 1.0
*/
public class UnstructuredExtractWarningDataType inherits HashDataType {
    public {
        const Fields = {
            "code": {
                "display_name": "Code",
                "short_desc": "Warning code",
                "desc": "The code of the warning.",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "message": {
                "display_name": "Message",
                "short_desc": "Warning message",
                "desc": "The text of the warning.",
                "type": AbstractDataProviderTypeMap."*string",
            },
        };
    }

    constructor() : HashDataType("UnstructuredExtractWarning") {
        addQoreFields(Fields);
        setDefaultOtherFieldType(AbstractDataProviderTypeMap."any");
    }
}

#! The type of a page that could not be processed in an extraction
/** @since %UnstructuredDataProvider 1.0
*/
public class UnstructuredExtractFailedPageDataType inherits HashDataType {
    public {
        const Fields = {
            "page": {
                "display_name": "Page",
                "short_desc": "Number of the page",
                "desc": "The number of the page that could not be processed.",
                "type": AbstractDataProviderTypeMap."*int",
            },
            "code": {
                "display_name": "Code",
                "short_desc": "Error code",
                "desc": "The code of the error that the page failed with.",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "message": {
                "display_name": "Message",
                "short_desc": "Error message",
                "desc": "The text of the error that the page failed with.",
                "type": AbstractDataProviderTypeMap."*string",
            },
        };
    }

    constructor() : HashDataType("UnstructuredExtractFailedPage") {
        addQoreFields(Fields);
        setDefaultOtherFieldType(AbstractDataProviderTypeMap."any");
    }
}

#! The response type of the extract action
/** @since %UnstructuredDataProvider 1.0
*/
public class UnstructuredExtractResponseDataType inherits HashDataType {
    public {
        const Fields = {
            "data": {
                "display_name": "Data",
                "short_desc": "The data extracted from the document",
                "desc": "The data extracted from the document, matching the schema.  When Unstructured returns "
                    "more than one document, this is the first one's; see `documents`.",
                "type": AbstractDataProviderTypeMap."*hash",
            },
            "field_metadata": {
                "display_name": "Field metadata",
                "short_desc": "Where in the document each value was found",
                "desc": "The citations of the values in `data`, keyed by the JSON Pointer of each value (for "
                    "example `/total`); each gives the document elements that the value was found in.",
                "type": AbstractDataProviderTypeMap."*hash",
            },
            "documents": {
                "display_name": "Documents",
                "short_desc": "The data extracted for each document",
                "desc": "The data and field metadata of every document that Unstructured returned, in order; "
                    "the first one is also in `data` and `field_metadata`.",
                "type": new ListDataType("UnstructuredExtractedDocumentList",
                    new UnstructuredExtractedDocumentDataType(), True),
            },
            "status": {
                "display_name": "Status",
                "short_desc": "Status of the extraction",
                "desc": "The status of the extraction: `completed`, or `completed_with_warnings` when "
                    "`warnings` or `failed_pages` say what was not processed.",
                "type": AbstractDataProviderTypeMap."string",
            },
            "warnings": {
                "display_name": "Warnings",
                "short_desc": "Warnings about the extraction",
                "desc": "The warnings that Unstructured returned about the extraction, if any.",
                "type": new ListDataType("UnstructuredExtractWarningList",
                    new UnstructuredExtractWarningDataType(), True),
            },
            "failed_pages": {
                "display_name": "Failed pages",
                "short_desc": "Pages that could not be processed",
                "desc": "The pages of the document that could not be processed, if any.",
                "type": new ListDataType("UnstructuredExtractFailedPageList",
                    new UnstructuredExtractFailedPageDataType(), True),
            },
            "id": {
                "display_name": "Job ID",
                "short_desc": "ID of the extraction job",
                "desc": "The ID of the extraction job at Unstructured.",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "page_count": {
                "display_name": "Page count",
                "short_desc": "Number of pages in the document",
                "desc": "The number of pages in the document, when Unstructured reports it.",
                "type": AbstractDataProviderTypeMap."*int",
            },
        };
    }

    constructor() : HashDataType("UnstructuredExtractResponse") {
        addQoreFields(Fields);
    }
}

#! Extracts structured data that matches a JSON Schema from a document
/** Uses the extract API of Unstructured's Transform API; see
    @ref UnstructuredRestClient::UnstructuredRestClientIo::extractData() "UnstructuredRestClientIo::extractData()".

    @since %UnstructuredDataProvider 1.0
*/
public class UnstructuredExtractDataProvider inherits UnstructuredDataProviderCommon {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "extract",
            "type": "UnstructuredExtractDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_request": True,
        };
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
        static UnstructuredExtractRequestDataType RequestType = new UnstructuredExtractRequestDataType();
        static UnstructuredExtractResponseDataType ResponseType = new UnstructuredExtractResponseDataType();
    }

    constructor(UnstructuredRestClient::UnstructuredRestClientIo rest)
            : UnstructuredDataProviderCommon(rest) {}
    constructor(*hash<auto> options) : UnstructuredDataProviderCommon(options) {}

    string getName() { return ProviderInfo.name; }
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() { return RequestType; }
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() { return ResponseType; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    #! Extracts the data and returns it
    /** @throw UNSTRUCTURED-EXTRACT-ERROR not exactly one of \c file_data, \c file_path and \c parse_id was given,
        \c file_path is not a regular file, or the request is otherwise invalid; see
        @ref UnstructuredRestClient::UnstructuredRestClientIo::extractData() "UnstructuredRestClientIo::extractData()"
        for this and the other errors
        @throw PERMISSION-DENIED \c file_path was given by code restricted from the file system (see
        @ref Util::check_caller_file_access() "check_caller_file_access()")
    */
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        return transformRequest(req, False);
    }

    #! Returns the response of the action from the result envelope of an extraction
    /** @param result the result envelope returned by
        @ref UnstructuredRestClient::UnstructuredRestClientIo::extractData() "UnstructuredRestClientIo::extractData()"

        @return the response, as @ref UnstructuredExtractResponseDataType describes it
    */
    static hash<auto> getResponse(hash<auto> result) {
        list<hash<auto>> documents = map ("data": $1.data, "field_metadata": $1.field_metadata),
            result.extracted_data ?? (), $1.typeCode() == NT_HASH;
        hash<auto!> rv = {
            "status": result.status ?? "completed",
            "documents": documents,
        };
        if (documents) {
            rv += documents[0];
        }
        if (result.warnings) {
            rv.warnings = result.warnings;
        }
        if (result.failed_pages) {
            rv.failed_pages = result.failed_pages;
        }
        if (result.id.val()) {
            rv.id = result.id;
        }
        if (result.metadata.typeCode() == NT_HASH && result.metadata.page_count.typeCode() == NT_INT) {
            rv.page_count = result.metadata.page_count;
        }
        return rv;
    }

    #! Returns a time in seconds given as an option as a timeout
    static int getTimeout(string option, softfloat seconds) {
        int ms = int(seconds * 1000);
        if (ms <= 0) {
            throw "UNSTRUCTURED-EXTRACT-ERROR", sprintf("'%s' must be a positive number of seconds; got %y", option,
                seconds);
        }
        return ms;
    }
}

#! Transform parse inputs
public class UnstructuredParseRequestDataType inherits HashDataType {
    public {
        const Fields = (UnstructuredExtractRequestDataType::Fields - ("parse_id", "schema")) + {
            "schema": UnstructuredExtractRequestDataType::Fields.schema + {"required": False},
            "file_data": UnstructuredExtractRequestDataType::Fields.file_data + {
                "short_desc": "Document content to parse",
                "desc": "Give exactly one of `file_data`, `file_path` or `file_id`.",
                "attr": {
                    "exclusive_with": ("file_path", "file_id"),
                },
            },
            "file_path": UnstructuredExtractRequestDataType::Fields.file_path + {
                "short_desc": "Path of the document to parse",
                "desc": "Local path of a regular document file. Requires permission to read files.",
                "attr": {
                    "exclusive_with": ("file_data", "file_id"),
                },
            },
            "profile": UnstructuredExtractRequestDataType::Fields.profile + {
                "short_desc": "Parse profile",
                "desc": "Choose balanced (default) or best.",
            },
            "file_id": {
                "display_name": "File id",
                "short_desc": "ID of a previously uploaded file",
                "type": AbstractDataProviderTypeMap."*string",
                "attr": {
                    "exclusive_with": ("file_data", "file_path"),
                },
            },
            "output": {
                "display_name": "Output",
                "short_desc": "markdown (default) or elements",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "markdown", "display_name": "Markdown"},
                    <AllowedValueInfo>{"value": "elements", "display_name": "Elements"},
                ),
                "type": AbstractDataProviderTypeMap."*string",
            },
            "include": {
                "display_name": "Include",
                "short_desc": "Include coordinates or table_html with elements",
                "type": AbstractDataProviderTypeMap."*list",
            },
            "advanced_options": {
                "display_name": "Advanced options",
                "short_desc": "Additional Transform parsing options",
                "type": AbstractDataProviderTypeMap."*hash",
            },
        };
    }

    constructor() : HashDataType("UnstructuredParseRequest") {
        addQoreFields(Fields);
    }
}

#! Transform parse result, with optional extraction fields
public class UnstructuredParseResponseDataType inherits HashDataType {
    constructor() : HashDataType("UnstructuredParseResponse") {
        addQoreFields(UnstructuredExtractResponseDataType::Fields + {
            "id": {
                "display_name": "Parse result ID",
                "short_desc": "ID of the parse result, or the job ID if the result has no separate ID",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "markdown": {
                "display_name": "Markdown",
                "short_desc": "Document as Markdown",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "elements": {
                "display_name": "Elements",
                "short_desc": "Parsed document elements",
                "type": new ListDataType("UnstructuredElementList", new UnstructuredElementDataType(), True),
            },
            "source": {
                "display_name": "Source",
                "short_desc": "Uploaded file details and expiration",
                "type": AbstractDataProviderTypeMap."*hash",
            },
            "expires_at": {
                "display_name": "Expires at",
                "short_desc": "Source expiration time",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "job_id": {
                "display_name": "Job ID",
                "short_desc": "Transform job ID",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "degraded_pages": {
                "display_name": "Degraded pages",
                "short_desc": "Pages parsed at reduced quality",
                "type": AbstractDataProviderTypeMap."*list",
            },
        });
    }
}

#! Parses a document with Transform
public class UnstructuredParseDataProvider inherits UnstructuredDataProviderCommon {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "parse",
            "type": "UnstructuredParseDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_request": True,
        };
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
        static UnstructuredParseRequestDataType RequestType = new UnstructuredParseRequestDataType();
        static UnstructuredParseResponseDataType ResponseType = new UnstructuredParseResponseDataType();
    }

    constructor(UnstructuredRestClient::UnstructuredRestClientIo rest)
            : UnstructuredDataProviderCommon(rest) {}
    constructor(*hash<auto> options) : UnstructuredDataProviderCommon(options) {}

    string getName() { return ProviderInfo.name; }
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() { return RequestType; }
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() { return ResponseType; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        return transformRequest(req, True);
    }
}
}
