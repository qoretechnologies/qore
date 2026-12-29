# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore QoreDocumentOcrProcessor class definition

/** QoreDocumentOcrProcessor.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the DataProviderML module
public namespace DataProviderML {
#! Pipeline processor that extracts text from any document format
/** Accepts PDF documents and images (PNG, JPEG, TIFF, BMP, GIF, WebP, HEIC, AVIF,
    ICO). Automatically detects the format and applies the best text extraction
    strategy — digital text extraction for PDFs, OCR for images and scanned pages.

    The returned record includes \c document_page_results with a @ref QoreOcrUtils::PdfPageOcrResult for
    each page. \c document_review_pages lists the zero-based indexes of partial and unreadable pages.
    For a PDF, \c document_confidence is the arithmetic mean across all pages. Digital text scores 1.0,
    OCR text uses the recognition score, and blank, partial, or unreadable pages score 0.0.

    @par Example:
    @code{.py}
QoreDocumentOcrProcessor proc({
    "document_field": "file_data",
    "language": "eng",
});
    @endcode

*/
public class QoreDocumentOcrProcessor inherits AbstractDataProviderMLProcessor {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "QoreDocumentOcrProcessor",
            "supports_pipeline_processor": True,
            "processor_capabilities": DPC_TRANSFORM,
            "pipeline_processor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = {
            "document_field": <DataProviderOptionInfo>{
                "display_name": "Document field",
                "short_desc": "Which field contains the document binary data",
                "desc": "The name of the field in each record containing the document "
                    "as binary data. Supported formats: PDF, PNG, JPEG, TIFF, BMP, GIF, "
                    "WebP, HEIC, AVIF, and ICO.",
                "type": AbstractDataProviderTypeMap."string",
                "required": True,
                "input_field_names": True,
            },
            "mime_type_field": <DataProviderOptionInfo>{
                "display_name": "MIME type field",
                "short_desc": "Optional field with the document MIME type",
                "desc": "The name of an optional field containing the document's MIME type "
                    "(e.g., `application/pdf`, `image/tiff`). If provided, helps with "
                    "format detection. If not provided, the format is detected from the "
                    "file content automatically.",
                "type": AbstractDataProviderTypeMap."string",
                "required": False,
                "input_field_names": True,
            },
            "language": <DataProviderOptionInfo>{
                "display_name": "OCR language",
                "short_desc": "Language for OCR text recognition",
                "desc": "Tesseract language code(s) for OCR. Use `+` to combine "
                    "languages (e.g., `eng+deu` for English and German). Default: `eng`.",
                "type": AbstractDataProviderTypeMap."string",
                "required": False,
                "default_value": "eng",
            },
            "dpi": <DataProviderOptionInfo>{
                "display_name": "Scan resolution (DPI)",
                "short_desc": "Resolution for rasterizing scanned PDF pages",
                "desc": "Resolution in dots per inch for rasterizing scanned PDF pages "
                    "before OCR. Higher values improve accuracy but use more memory.\n\n"
                    "- `150` — fast, good for large clear text\n"
                    "- `300` — recommended for most documents (default)\n"
                    "- `600` — best for small text or poor quality scans",
                "type": AbstractDataProviderTypeMap."int",
                "required": False,
                "default_value": 300,
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": 150,
                        "display_name": "Fast (150 DPI)",
                        "desc": "Lower quality, faster — good for large, clear text",
                    },
                    <AllowedValueInfo>{
                        "value": 300,
                        "display_name": "Standard (300 DPI)",
                        "desc": "Recommended for most documents",
                    },
                    <AllowedValueInfo>{
                        "value": 600,
                        "display_name": "High quality (600 DPI)",
                        "desc": "Best for small text or poor scans — slower",
                    },
                ),
                "allowed_values_creatable": True,
            },
            "scanned_threshold": <DataProviderOptionInfo>{
                "display_name": "Scanned page threshold",
                "short_desc": "Minimum characters for a PDF page to be considered digital",
                "desc": "If a PDF page has fewer than this many characters of extractable "
                    "text, it is treated as scanned and OCR is applied. Default: `50`.",
                "type": AbstractDataProviderTypeMap."int",
                "required": False,
                "default_value": 50,
            },
            "max_pages": <DataProviderOptionInfo>{
                "display_name": "Page limit",
                "short_desc": "The most pages that a document can have",
                "desc": "A PDF or TIFF document with more pages is refused with an error before any page is "
                    "read. From 1 to 65,535. Default: `1000`.",
                "type": AbstractDataProviderTypeMap."int",
                "required": False,
                "default_value": 1000,
            },
        };
    }

    private {
        #! Document field name
        string document_field;

        #! MIME type field name
        *string mime_type_field;

        #! Document OCR engine
        QoreOcrUtils::DocumentOcrEngine engine;

        #! Whether configured
        bool configured = False;
    }

    #! Creates the object with no options (for data provider navigation)
    constructor() {
    }

    #! Creates the object with the given options
    constructor(hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        checkFieldPathOptions(options, copts);
        document_field = copts.document_field;
        if (!document_field.val()) {
            throw "CONSTRUCTOR-ERROR", "document_field option is required";
        }
        mime_type_field = copts.mime_type_field;

        engine = new QoreOcrUtils::DocumentOcrEngine(<QoreOcrUtils::DocumentOcrConfig>{
            "language": copts.language ?? "eng",
            "dpi": copts.dpi ?? 300,
            "scanned_threshold": copts.scanned_threshold ?? 50,
            "max_pages": copts.max_pages ?? 1000,
        });

        configured = True;
    }

    #! Returns the name of this data provider
    string getName() {
        return "document-ocr";
    }

    #! Returns the data provider description
    *string getDesc() {
        return "Extracts text from any document — PDFs, images, scanned pages, and more. "
            "Automatically detects the file format and uses the best strategy: digital "
            "text extraction for PDFs, OCR for images and scanned pages. Handles any "
            "format your users might upload.";
    }

    #! Returns data provider static info
    hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Processes a single record
    private *auto processRecordImpl(auto record) {
        if (!configured) {
            throw "PROCESSOR-ERROR",
                "QoreDocumentOcrProcessor: not configured; provide constructor options";
        }

        hash<auto> result = {} + record;

        binary doc_data = DataProvider::AbstractDataProvider::getFieldValue(
            record, document_field);

        *string mime_type;
        if (mime_type_field.val()) {
            mime_type = DataProvider::AbstractDataProvider::getFieldValue(
                record, mime_type_field).toString();
        }

        hash<QoreOcrUtils::DocumentOcrResult> ocr_result =
            engine.processDocument(doc_data, mime_type);

        result.document_text = ocr_result.text;
        result.document_format = ocr_result.detected_format;
        result.document_pages = ocr_result.page_count;
        result.document_ocr_pages = ocr_result.ocr_page_count;
        result.document_confidence = ocr_result.avg_confidence;
        result.document_page_results = ocr_result.pages;
        result.document_review_pages = reviewPages(ocr_result);

        return result;
    }

    private static list<int> reviewPages(hash<QoreOcrUtils::DocumentOcrResult> result) {
        list<int> review = ();
        foreach hash<QoreOcrUtils::PdfPageOcrResult> page in (result.pages) {
            if (page.status == "unreadable" || page.status == "partial") {
                push review, page.page_index;
            }
        }
        return review;
    }

    #! Processes records in bulk hash-of-lists format without row materialization when possible
    private *hash<auto> processRecordsBulkImpl(hash<auto> records) {
        updatePendingOutputShape(DataProvider::DataProviderShape::HashOfLists);
        *auto result = processRecordsShapeImpl(records, DataProvider::DataProviderShape::HashOfLists);
        return exists result ? cast<hash>(result) : NOTHING;
    }

    #! Processes an explicitly negotiated pipeline shape without row materialization when possible
    private *auto processRecordsShapeImpl(auto records, DataProvider::DataProviderShape shape) {
        if (!configured) {
            throw "PROCESSOR-ERROR",
                "QoreDocumentOcrProcessor: not configured; provide constructor options";
        }

        updatePendingOutputShape(shape);
        if (shape == DataProvider::DataProviderShape::RowRecords) {
            return processRecordImpl(records);
        }

        if (!DataProvider::AbstractDataProvider::isPlainFieldPath(document_field)
            || (mime_type_field.val() && !DataProvider::AbstractDataProvider::isPlainFieldPath(mime_type_field))) {
            return processShapeRowsFallback(records, shape);
        }

        int count = DataProvider::AbstractDataProcessor::shapeRecordCount(records, shape);
        if (!count) {
            return;
        }

        list<auto> documents = AbstractDataProviderMLProcessor::getShapeFieldValues(
            records, shape, document_field, count);
        *list<string> mime_types;
        if (mime_type_field.val()) {
            mime_types = AbstractDataProviderMLProcessor::getShapeFieldStringValues(
                records, shape, mime_type_field, count);
        }

        list<string> texts;
        list<string> formats;
        list<int> pages;
        list<int> ocr_pages;
        list<float> confidences;
        list<auto> page_results;
        list<auto> review_pages;
        for (int row = 0; row < count; ++row) {
            binary doc_data = documents[row];
            *string mime_type = mime_types ? mime_types[row] : NOTHING;
            hash<QoreOcrUtils::DocumentOcrResult> ocr_result =
                engine.processDocument(doc_data, mime_type);
            push texts, ocr_result.text;
            push formats, ocr_result.detected_format;
            push pages, ocr_result.page_count;
            push ocr_pages, ocr_result.ocr_page_count;
            push confidences, ocr_result.avg_confidence;
            push page_results, ocr_result.pages;
            push review_pages, reviewPages(ocr_result);
        }

        return DataProvider::AbstractDataProcessor::appendShapeColumns(records, shape, {
            "document_text": texts,
            "document_format": formats,
            "document_pages": pages,
            "document_ocr_pages": ocr_pages,
            "document_confidence": confidences,
            "document_page_results": page_results,
            "document_review_pages": review_pages,
        });
    }

    #! Uses the row-oriented implementation when a column fast path is not safe
    private *auto processShapeRowsFallback(auto records, DataProvider::DataProviderShape shape) {
        list<auto> rows = DataProvider::AbstractDataProcessor::convertShape(
            records, shape, DataProvider::DataProviderShape::RowRecords);
        *list<auto> results;
        foreach auto row in (rows) {
            *auto row_result = processRecordImpl(row);
            if (exists row_result) {
                if (row_result.typeCode() == NT_LIST) {
                    results += row_result;
                } else {
                    push results, row_result;
                }
            }
        }
        if (!results) {
            return;
        }
        hash<auto> bulk = DataProvider::AbstractDataProcessor::recordsToHashList(results);
        return AbstractDataProviderMLProcessor::convertBulkOutputShape(bulk, shape);
    }

    #! Supports shaped bulk API
    private bool supportsBulkApiImpl() {
        return True;
    }

    #! Returns the processor capability bitfield
    private int getProcessorCapabilitiesImpl() {
        return DPC_TRANSFORM;
    }

    #! Returns NOTHING — output type is dynamic
    private *DataProvider::AbstractDataProviderType getPipelineProcessorOutputTypeImpl() {
        return NOTHING;
    }
}
}
