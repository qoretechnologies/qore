# -*- mode: qore; indent-tabs-mode: nil -*-

/*  DocumentOcrEngine.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! @see DocumentOcrEngine
public namespace QoreOcrUtils {

#! Result from processing any document
public hashdecl DocumentOcrResult {
    #! The extracted text from the entire document
    string text;
    #! Detected input format (e.g., "PDF", "PNG", "JPEG", "TIFF", "SVG")
    string detected_format;
    #! Number of pages (1 for single images, N for PDFs and multi-page TIFFs)
    int page_count;
    #! Number of pages that required OCR
    int ocr_page_count;
    #! Mean page confidence (digital text 1.0, recognized text uses the OCR score, unreadable PDF pages 0.0)
    float avg_confidence;
    #! Per-page details
    list<hash<PdfPageOcrResult>> pages;
}

#! Universal document text extraction engine
/** Accepts any supported file format and extracts text automatically.  The
    engine detects the file type and applies the best extraction strategy:

    - \b PDF documents: extracts the digital text layer from each page; pages
      with little or no text (scanned pages) are rasterized and OCR'd
    - \b Images (PNG, JPEG, TIFF, BMP, GIF, WebP, etc.): runs OCR directly
      via Tesseract
    - \b Multi-page TIFF: processes each page separately, returning per-page
      results
    - \b Other formats (WebP, HEIC, etc.): converts to PNG via ImageMagick, then OCR's

    SVG files are recognized but refused, because their data can name other files; convert them to PNG first, for
    example with the \c svg/to-png action of the \c cairo module.

    The engine uses optional modules for maximum format coverage:
    - \c ocr (Tesseract) — required for any OCR (native mode)
    - \c pdf — required for PDF processing
    - \c imagemagick — enables additional image formats, and multi-page TIFF files with an HTTP service

    @par Example: Process any document
    @code{.py}
%modern
%requires QoreOcrUtils

DocumentOcrEngine engine(<DocumentOcrConfig>{"language": "eng"});

# Works with any format
hash<DocumentOcrResult> result = engine.processDocument(
    ReadOnlyFile::readBinaryFile("invoice.pdf"));
printf("Text: %s\n", result.text);

result = engine.processDocument(
    ReadOnlyFile::readBinaryFile("scan.tiff"));
printf("Text: %s\n", result.text);
    @endcode
*/
public class DocumentOcrEngine {
    private {
        #! What ImageMagick raises for data that it cannot read
        const UnknownFormatErrors = ("IMAGEMAGICK-FORMAT-ERROR", "IMAGEMAGICK-ERROR");

        #! Reusable OCR engine (created once, used for all images)
        OcrEngine ocr;
        #! OCR mode for PdfOcrEngine
        string ocr_mode;
        #! OCR URL for HTTP mode
        *string ocr_url;
        #! OCR API key for HTTP mode
        *string ocr_api_key;
        #! OCR language
        string language;
        #! Tessdata path
        string datapath;
        #! DPI for PDF rasterization
        int dpi;
        #! The most pages of a document
        int max_pages;
        #! Scanned page threshold for PDFs
        int scanned_threshold;
        #! Page separator
        string page_separator;
    }

    #! Creates a DocumentOcrEngine
    /** @param config optional configuration hash

        @throw OCR-CONFIG-ERROR an option is not valid; see @ref DocumentOcrConfig

        @see DocumentOcrConfig
    */
    constructor(*hash<DocumentOcrConfig> config) {
        language = config.language ?? "eng";
        datapath = config.datapath ?? "";
        dpi = getDpi(config.dpi);
        max_pages = getMaxPages(config.max_pages);
        scanned_threshold = config.scanned_threshold ?? 50;
        page_separator = config.page_separator ?? "\n\n--- Page Break ---\n\n";
        ocr_mode = config.ocr_mode ?? "native";
        ocr_url = config.ocr_url;
        ocr_api_key = config.ocr_api_key;

        # Create a single OcrEngine reused for all images
        hash<OcrConfig> ocr_config(<OcrConfig>{
            "mode": ocr_mode,
            "language": language,
            "datapath": datapath,
        });
        if (ocr_mode == "http") {
            ocr_config.url = ocr_url;
            ocr_config.api_key = ocr_api_key;
        }
        ocr = new OcrEngine(ocr_config);
    }

    #! Processes any supported document and extracts text
    /** Automatically detects the file format and applies the appropriate
        extraction strategy.

        @param data binary file data (PDF, image, SVG, etc.)
        @param mime_type optional MIME type hint (e.g., \c "application/pdf",
            \c "image/tiff"); if not provided, format is detected from content
        @return a @ref DocumentOcrResult hash

        @throw OCR-ERROR if the format is not supported or OCR fails
        @throw OCR-FORMAT-ERROR if the format is not known or cannot be converted
        @throw OCR-LIMIT-ERROR the document is too large; see @ref qoreocrutilslimits
        @throw OCR-DEPENDENCY-ERROR if required modules are not available
    */
    hash<DocumentOcrResult> processDocument(binary data, *string mime_type) {
        string format = detectFormat(data, mime_type);

        switch (format) {
            case "PDF":
                return processPdf(data);
            case "TIFF":
                return processTiff(data);
            default:
                return processImage(data, format);
        }
    }

    #! Detects the file format from content or MIME type
    /** @param data binary file data
        @param mime_type optional MIME type hint
        @return detected format string (e.g., "PDF", "PNG", "JPEG", "SVG", "TIFF")

        @throw OCR-FORMAT-ERROR the file format cannot be detected from \a data or \a mime_type
    */
    string detectFormat(binary data, *string mime_type) {
        # Check MIME type hint first
        if (mime_type.val()) {
            if (mime_type == "application/pdf") {
                return "PDF";
            }
            if (mime_type == "image/svg+xml") {
                return "SVG";
            }
            if (mime_type =~ /^image\//) {
                string fmt = (mime_type =~ x/image\/([\w+-]+)/)[0] ?? "PNG";
                return fmt.upr();
            }
        }

        # Detect from magic bytes
        if (data.size() >= 4) {
            if (data.substr(0, 4) == <25504446>) {
                return "PDF";
            }
            if (data.substr(0, 4) == <89504E47>) {
                return "PNG";
            }
            if (data.substr(0, 3) == <FFD8FF>) {
                return "JPEG";
            }
            # the last two are BigTIFF
            if (inlist(data.substr(0, 4), (<49492A00>, <4D4D002A>, <49492B00>, <4D4D002B>))) {
                return "TIFF";
            }
            if (data.substr(0, 4) == <47494638>) {
                return "GIF";
            }
            if (data.substr(0, 2) == <424D>) {
                return "BMP";
            }
            if (data.size() >= 12 && data.substr(0, 4) == <52494646>
                    && data.substr(8, 4) == <57454250>) {
                return "WEBP";
            }
            if (data.size() >= 5) {
                # the first bytes of any data, which need not be text (and can end inside a character), are read as
                # ISO-8859-1, where every byte is a character, so that the markup tests can match them (qore#6554)
                string head = binary_to_string(data.substr(0, min(200, data.size())), "ISO-8859-1");
                if (head =~ /<svg\b/i || head =~ /<!DOCTYPE\s+svg/i) {
                    return "SVG";
                }
            }
        }

        # Try ImageMagick for format detection as last resort
%ifndef NoImageMagick
        try {
            *string format = loadImage(data).getInfo().format;
            if (format.val()) {
                return format.upr();
            }
        } catch (hash<ExceptionInfo> ex) {
            # only an unknown format is reported below: a limit, for example, is reported as it is
            if (!inlist(ex.err, UnknownFormatErrors)) {
                rethrow;
            }
        }
%endif

        throw "OCR-FORMAT-ERROR",
            sprintf("cannot detect file format from %d bytes of data; "
                "provide a mime_type hint or use a supported format "
                "(PDF, PNG, JPEG, TIFF, BMP, GIF, WebP)", data.size());
    }

    #! Processes a PDF document
    private hash<DocumentOcrResult> processPdf(binary data) {
        PdfOcrEngine pdf_engine(<PdfOcrConfig>{
            "language": language,
            "datapath": datapath,
            "ocr_mode": ocr_mode,
            "ocr_url": ocr_url,
            "ocr_api_key": ocr_api_key,
            "dpi": dpi,
            "max_pages": max_pages,
            "scanned_threshold": scanned_threshold,
            "page_separator": page_separator,
        });

        hash<PdfOcrResult> pdf_result = pdf_engine.processPdf(data);

        float total_conf = 0.0;
        foreach hash<PdfPageOcrResult> page in (pdf_result.pages) {
            total_conf += page.confidence;
        }

        return <DocumentOcrResult>{
            "text": pdf_result.text,
            "detected_format": "PDF",
            "page_count": pdf_result.total_pages,
            "ocr_page_count": pdf_result.ocr_page_count,
            "avg_confidence": pdf_result.total_pages ? total_conf / pdf_result.total_pages : 0.0,
            "pages": pdf_result.pages,
        };
    }

    #! Processes a TIFF image, page by page
    /** Tesseract reads the pages itself; for an HTTP service, ImageMagick makes an image of each of them
    */
    private hash<DocumentOcrResult> processTiff(binary data) {
%ifndef NoOcr
        # this decodes nothing, so it is also done for an HTTP service
        int native_count = max(getNativePageCount(data), 1);
        checkPageCount(native_count, max_pages);
%endif
        if (ocr_mode == "native") {
            int count = max(getNativePageCount(data), 1);
            return ocrPages(count, hash<OcrResult> sub (int page) { return ocr.extractText(data, page); });
        }
%ifndef NoImageMagick
        ImageMagick::MagickImage img = loadImage(data);
        int count = img.getInfo().number_images;
        checkPageCount(count, max_pages);
        if (count > 1) {
            return ocrPages(count, hash<OcrResult> sub (int page) {
                img.setIteratorIndex(page);
                return ocr.extractText(img.toData("PNG"));
            });
        }
%endif
        # one page, or no ImageMagick: the service gets the file as it is
        return ocrSingleImage(data, "TIFF");
    }

    #! Returns the number of pages that Tesseract finds in a TIFF file
    private static int getNativePageCount(binary data) {
%ifndef NoOcr
        return Ocr::TesseractEngine::getPageCount(data);
%else
        # the constructor refuses the native mode without the ocr module
        @assert(False);
        return 0;
%endif
    }

    #! Runs OCR on each page of a TIFF file
    private hash<DocumentOcrResult> ocrPages(int count, code<hash<OcrResult>(int)> read_page) {
        list<hash<PdfPageOcrResult>> pages = ();
        list<string> all_text = ();
        float total_conf = 0.0;
        for (int i = 0; i < count; ++i) {
            hash<OcrResult> ocr_result = read_page(i);
            push pages, <PdfPageOcrResult>{
                "page_index": i,
                "text": ocr_result.text,
                "status": trim(ocr_result.text).val() ? "ocr" : "unreadable",
                "error": trim(ocr_result.text).val() ? NOTHING : "OCR-NO-TEXT",
                "ocr_used": True,
                "confidence": ocr_result.confidence,
            };
            push all_text, ocr_result.text;
            total_conf += ocr_result.confidence;
        }
        return <DocumentOcrResult>{
            "text": all_text.join(page_separator),
            "detected_format": "TIFF",
            "page_count": count,
            "ocr_page_count": count,
            "avg_confidence": total_conf / count,
            "pages": pages,
        };
    }

    #! Processes a raster image
    private hash<DocumentOcrResult> processImage(binary data, string format) {
        # Formats Tesseract reads natively
        list<string> native_formats = ("PNG", "JPEG", "TIFF", "BMP", "GIF", "PNM", "PBM");
        binary ocr_data;

        if (inlist(format, native_formats)) {
            ocr_data = data;
        } else {
            # Convert to PNG via ImageMagick (handles WebP, HEIC, etc.)
            ocr_data = convertToPng(data);
        }

        return ocrSingleImage(ocr_data, format);
    }

    #! Runs OCR on a single image and returns a DocumentOcrResult
    private hash<DocumentOcrResult> ocrSingleImage(binary image_data, string format) {
        hash<OcrResult> result = ocr.extractText(image_data);

        return <DocumentOcrResult>{
            "text": result.text,
            "detected_format": format,
            "page_count": 1,
            "ocr_page_count": 1,
            "avg_confidence": result.confidence,
            "pages": (
                <PdfPageOcrResult>{
                    "page_index": 0,
                    "text": result.text,
                    "status": trim(result.text).val() ? "ocr" : "unreadable",
                    "error": trim(result.text).val() ? NOTHING : "OCR-NO-TEXT",
                    "ocr_used": True,
                    "confidence": result.confidence,
                },
            ),
        };
    }

    #! Converts any image format to PNG via ImageMagick
    /** @throw OCR-DEPENDENCY-ERROR if imagemagick module is not available
        @throw OCR-FORMAT-ERROR if the format cannot be converted
    */
    private binary convertToPng(binary data) {
%ifndef NoImageMagick
        try {
            return loadImage(data).toData("PNG");
        } catch (hash<ExceptionInfo> ex) {
            # a limit, for example, is reported as it is
            if (!inlist(ex.err, UnknownFormatErrors)) {
                rethrow;
            }
            throw "OCR-FORMAT-ERROR",
                sprintf("failed to convert image to PNG: %s", ex.desc);
        }
%else
        throw "OCR-DEPENDENCY-ERROR",
            "the imagemagick module is required to convert this image format; "
            "install the imagemagick module, version 1.1 or later";
%endif
    }

%ifndef NoImageMagick
    #! Reads an image with ImageMagick
    /** A document comes from somebody else, so only formats are read whose data cannot name other files, whoever calls
        this

        @throw OCR-LIMIT-ERROR the image is too large
    */
    private static ImageMagick::MagickImage loadImage(binary data) {
        try {
            return ImageMagick::MagickImage::loadUntrustedData(data);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "IMAGEMAGICK-LIMIT-ERROR") {
                throw "OCR-LIMIT-ERROR", ex.desc, ex.arg;
            }
            rethrow;
        }
    }
%endif
}

#! Configuration for DocumentOcrEngine
public hashdecl DocumentOcrConfig {
    #! OCR language code(s) for Tesseract; default "eng"
    string language = "eng";
    #! Path to tessdata directory (empty = system default)
    string datapath = "";
    #! OCR mode: "native" for local Tesseract, "http" for HTTP OCR service;
    #! default "native"
    string ocr_mode = "native";
    #! HTTP OCR service URL (required when ocr_mode is "http")
    *string ocr_url;
    #! HTTP OCR service API key
    *string ocr_api_key;
    #! DPI for rasterizing scanned PDF pages, from 1 to 600; default 300
    int dpi = 300;
    #! The most pages of a PDF or TIFF document, from 1 to 65,535; default 1,000
    /** @since QoreOcrUtils 1.2
    */
    int max_pages = 1000;
    #! Minimum characters for a PDF page to be considered digital; default 50
    int scanned_threshold = 50;
    #! Text inserted between pages; default includes page break marker
    string page_separator = "\n\n--- Page Break ---\n\n";
}

} # namespace QoreOcrUtils
