# -*- mode: qore; indent-tabs-mode: nil -*-

/*  OcrEngine.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! @see OcrEngine
public namespace QoreOcrUtils {

#! Configuration for OcrEngine
public hashdecl OcrConfig {
    #! Mode: "native" for Tesseract binary module, "http" for HTTP endpoint
    string mode;
    #! Language code(s) for native mode (e.g., "eng", "deu+fra")
    string language = "eng";
    #! Tessdata directory path for native mode (empty = system default)
    string datapath = "";
    #! HTTP mode: base URL of the OCR service
    *string url;
    #! HTTP mode: optional Bearer token
    *string api_key;
    #! HTTP connect timeout in milliseconds; default 10000
    int connect_timeout_ms = 10000;
    #! HTTP request timeout in milliseconds; default 120000
    int timeout_ms = 120000;
    #! HTTP mode: the TLS options of the HTTP client
    /** The server's TLS certificate and host name are verified by default, with the system's CA certificates;
        these options give a private CA (\c ssl_trust_store, \c ssl_ca_file or \c ssl_ca_path), the certificate
        pinned for the server (\c ssl_pinned_cert), the client certificate and its key (\c ssl_cert_path,
        \c ssl_cert_data, \c ssl_key_path, \c ssl_key_data, \c ssl_key_password; see
        @ref HttpClientIo::HttpClientTlsOptions "HttpClientTlsOptions") or the explicit opt-out
        (\c ssl_verify_cert @ref False "False", \c accept_all_certs @ref True "True" or \c ssl_verify_mode
        \c SSL_VERIFY_NONE); other keys are ignored; see
        @ref RestClient::rest_service_tls_options() "rest_service_tls_options()"
    */
    *hash<auto> tls_options;
}

#! OCR extraction result
public hashdecl OcrResult {
    #! Extracted text
    string text;
    #! Overall confidence score (0.0 to 1.0)
    float confidence;
    #! Block-level results (native mode only)
    *list<hash<auto>> blocks;
}

#! Dual-mode OCR abstraction (native Tesseract + HTTP)
/** Provides a unified interface for OCR text extraction from images.

    @par Example: Native mode
    @code{.py}
OcrEngine engine(<OcrConfig>{"mode": "native", "language": "eng"});
hash<OcrResult> result = engine.extractText(image_data);
    @endcode

    @par Example: HTTP mode
    @code{.py}
OcrEngine engine(<OcrConfig>{"mode": "http", "url": "http://ocr-service:8080"});
hash<OcrResult> result = engine.extractText(image_data);
    @endcode
*/
public class OcrEngine inherits HttpClientIo::AbstractOwnedObjects {
    private {
        #! Backend mode
        string mode;
%ifndef NoOcr
        #! Native Tesseract engine
        *Ocr::TesseractEngine native_engine;
%endif
        #! HTTP configuration
        *string url;
        *string api_key;
        int connect_timeout_ms;
        int timeout_ms;
        #! HTTP mode: the TLS options of the HTTP client
        *hash<auto> tls_options;
        #! REST client (lazy-initialized)
        *RestClientIo::RestClientIo rest_client;
        #! Mutex for thread-safe lazy initialization
        Mutex rest_mutex();
    }

    #! Creates an OcrEngine with the given configuration
    /** @param config an @ref OcrConfig hash

        @throw OCR-CONFIG-ERROR if mode is invalid or required parameters missing
        @throw OCR-DEPENDENCY-ERROR if required module is not available
    */
    constructor(hash<OcrConfig> config) {
        mode = config.mode;
        if (mode != "native" && mode != "http") {
            throw "OCR-CONFIG-ERROR",
                sprintf("invalid mode %y; expected \"native\" or \"http\"", mode);
        }

        if (mode == "native") {
%ifdef NoOcr
            throw "OCR-DEPENDENCY-ERROR",
                "ocr module is required for native mode but is not available";
%endif
%ifndef NoOcr
            if (config.datapath.val()) {
                # the data directory is the creator's input (qore#7806)
                check_creator_file_access("the 'datapath' option");
            }
            native_engine = new Ocr::TesseractEngine(config.datapath, config.language);
%endif
        } else if (mode == "http") {
            if (!config.url.val()) {
                throw "OCR-CONFIG-ERROR", "url is required for HTTP mode";
            }
            url = config.url;
            api_key = config.api_key;
            connect_timeout_ms = config.connect_timeout_ms;
            timeout_ms = config.timeout_ms;
            tls_options = config.tls_options;
        }
    }

    #! Extracts text from image binary data
    /** @param image_data raw image bytes (PNG, JPEG, TIFF, BMP, GIF)
        @param page the page of a TIFF file, starting with 0; only the native mode has pages
        @return an @ref OcrResult hash with text, confidence, and optional blocks

        @throw OCR-ERROR if extraction fails
        @throw OCR-LIMIT-ERROR the image is too large; see @ref qoreocrutilslimits
    */
    hash<OcrResult> extractText(binary image_data, int page = 0) {
        if (mode == "native") {
            return extractTextNative(image_data, page);
        }
        if (page) {
            throw "OCR-ERROR", sprintf("only the native mode can read page %d of a file", page);
        }
        if (mode == "http") {
            return extractTextHttp(image_data);
        }
        throw "OCR-ERROR", sprintf("unsupported mode %y", mode);
    }

    #! Extracts text via native Tesseract
    private hash<OcrResult> extractTextNative(binary image_data, int page) {
%ifndef NoOcr
        hash<auto> meta = native_engine.extractTextWithMetadata(image_data, page);
        return <OcrResult>{
            "text": meta.text,
            "confidence": meta.confidence.toFloat(),
            "blocks": meta.blocks,
        };
%else
        throw "OCR-ERROR", "ocr module not available";
%endif
    }

    #! Extracts text via HTTP OCR endpoint
    private hash<OcrResult> extractTextHttp(binary image_data) {
        ensureRestClient();

        # Send image as base64 in JSON body
        hash<auto> body = {
            "image": make_base64_string(image_data),
        };

        *hash<auto> hdr;
        if (api_key.val()) {
            hdr."Authorization" = "Bearer " + api_key;
        }

        hash<auto> resp;
        try {
            resp = rest_client.restPost("/ocr", body, hdr);
        } catch (hash<ExceptionInfo> ex) {
            throw "OCR-ERROR", sprintf("HTTP OCR request failed: %s", ex.desc), ex;
        }

        return <OcrResult>{
            "text": resp.body.text ?? "",
            "confidence": (resp.body.confidence ?? 0).toFloat(),
        };
    }

    #! Ensures the REST client is initialized
    private ensureRestClient() {
        if (!rest_client) {
            rest_mutex.lock();
            on_exit rest_mutex.unlock();
            if (!rest_client) {
                # made for the owner of this object, not for the caller that needs it first (qore#9899)
                makeForOwner("rest_client");
            }
        }
    }

    #! Makes the REST client; see @ref HttpClientIo::AbstractOwnedObjects
    private nothing makeOwned(string what) {
        # the TLS client options of tls_options, with the client certificate (qore#9124); the server's TLS
        # certificate and host name are verified unless they opt out
        rest_client = new RestClientIo::RestClientIo(RestClient::rest_service_tls_options({
            "url": url,
            "connect_timeout": connect_timeout_ms,
            "timeout": timeout_ms,
            "data": "json",
        } + HttpClientIo::http_client_tls_client_options(tls_options)));
    }
}

} # namespace QoreOcrUtils
