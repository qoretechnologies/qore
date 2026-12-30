# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file PdfCoConvertFromPdfDataProvider.qc PDF.co convert from PDF action data provider

/*  PdfCoConvertFromPdfDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the PdfCoDataProvider module
public namespace PdfCoDataProvider {

#! Request type for converting PDF to other formats
public class PdfCoConvertFromPdfRequestDataType inherits HashDataType {
    public {
        const Fields = {
            "file": {
                "type": FileOrNothingDataType,
                "display_name": "File",
                "short_desc": "File to process",
                "desc": "File to process. Provide either this or a source URL.",
                "required_groups": ("source",),
                "preselected": True,
            },
            "url": {
                "type": UriOrNothingType,
                "display_name": "Source URL",
                "short_desc": "URL to the source PDF file",
                "desc": "URL to the source PDF file",
                "required_groups": ("source",),
            },
            "output_format": {
                "type": StringType,
                "display_name": "Output format",
                "short_desc": "Output format for conversion",
                "desc": "Output format for conversion",
                "required": True,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "csv", "display_name": "CSV", "desc": "Convert to CSV format"},
                    <AllowedValueInfo>{"value": "json", "display_name": "JSON", "desc": "Convert to JSON format"},
                    <AllowedValueInfo>{
                        "value": "json-ai", "display_name": "JSON (AI)",
                        "desc": "Convert to JSON format using AI",
                    },
                    <AllowedValueInfo>{"value": "text", "display_name": "Text", "desc": "Convert to plain text format"},
                    <AllowedValueInfo>{"value": "xls", "display_name": "XLS", "desc": "Convert to XLS format"},
                    <AllowedValueInfo>{"value": "xlsx", "display_name": "XLSX", "desc": "Convert to XLSX format"},
                    <AllowedValueInfo>{"value": "xml", "display_name": "XML", "desc": "Convert to XML format"},
                    <AllowedValueInfo>{"value": "html", "display_name": "HTML", "desc": "Convert to HTML format"},
                    <AllowedValueInfo>{"value": "jpg", "display_name": "JPEG", "desc": "Convert to JPG format"},
                    <AllowedValueInfo>{"value": "png", "display_name": "PNG", "desc": "Convert to PNG format"},
                    <AllowedValueInfo>{"value": "tiff", "display_name": "TIFF", "desc": "Convert to TIFF format"},
                ),
            },
            "pages": {
                "type": StringOrNothingType,
                "display_name": "Pages",
                "short_desc": "Page indices for conversion",
                "desc": "Page indices as comma-separated values or ranges (e.g., `0, 2-5, 7-`)",
            },
            "password": {
                "type": StringOrNothingType,
                "display_name": "Password",
                "short_desc": "PDF file password",
                "desc": "PDF file password if the document is protected",
                "sensitive": True,
            },
            "async": {
                "type": SoftBoolOrNothingType,
                "display_name": "Async",
                "short_desc": "Run as a background job",
                "desc": "Set to `True` to run as a background job and receive a `jobId`",
            },
            "name": {
                "type": StringOrNothingType,
                "display_name": "Output filename",
                "short_desc": "Output filename",
                "desc": "Output filename",
            },
            "expiration": {
                "type": SoftIntOrNothingType,
                "display_name": "Expiration",
                "short_desc": "Output link expiration time in minutes",
                "desc": "Output link expiration time in minutes (default: `60`)",
            },
            "inline": {
                "type": SoftBoolOrNothingType,
                "display_name": "Inline",
                "short_desc": "Return results directly in the response body",
                "desc": "Set to `True` to return results directly in the response body",
            },
            "unwrap": {
                "type": SoftBoolOrNothingType,
                "display_name": "Unwrap",
                "short_desc": "Unwrap lines inside table cells",
                "desc": "Set to `True` to unwrap lines inside table cells",
            },
            "rect": {
                "type": StringOrNothingType,
                "display_name": "Extraction area",
                "short_desc": "Extraction area coordinates",
                "desc": "Extraction area coordinates",
            },
            "lang": {
                "type": StringOrNothingType,
                "display_name": "OCR language",
                "short_desc": "OCR language code",
                "desc": "OCR language code (default: `eng`)",
            },
            "lineGrouping": {
                "type": StringOrNothingType,
                "display_name": "Line grouping",
                "short_desc": "Line grouping mode",
                "desc": "Line grouping mode for text extraction",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "1", "display_name": "Default",
                        "desc": "Default line grouping",
                    },
                    <AllowedValueInfo>{
                        "value": "2", "display_name": "Alternative",
                        "desc": "Alternative line grouping",
                    },
                    <AllowedValueInfo>{
                        "value": "3", "display_name": "Advanced",
                        "desc": "Advanced line grouping",
                    },
                ),
            },
            "outputDataFormat": {
                "type": StringOrNothingType,
                "display_name": "Output data format",
                "short_desc": "Set to base64 to receive base64-encoded output content",
                "desc": "Set to `base64` to receive the converted output as base64-encoded "
                    "content in the response instead of as a URL",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "base64", "display_name": "Base64",
                        "desc": "Return the converted output as base64-encoded content",
                    },
                ),
            },
        } + PdfCoRemoteSourceFields;
    }

    constructor() {
        addQoreFields(Fields);
    }
}

#! PDF.co convert from PDF action data provider
public class PdfCoConvertFromPdfDataProvider inherits PdfCoDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "convert-from-pdf",
            "desc": "Converts PDF pages to CSV, XML, JSON, XLS, XLSX, plain text, JPG, PNG, or TIFF",
            "type": "PdfCoConvertFromPdfDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;
    }

    #! Creates the object with a REST client
    constructor(PdfCoRestClient::PdfCoRestClientIo rest) : PdfCoDataProviderBase(rest) {
    }

    #! Returns the provider name
    string getName() {
        return "convert-from-pdf";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Converts PDF pages to CSV, XML, JSON, XLS, XLSX, plain text, JPG, PNG, or TIFF";
    }

    #! Returns the request type
    private *AbstractDataProviderType getRequestTypeImpl() {
        return new PdfCoConvertFromPdfRequestDataType();
    }

    #! Returns the response type
    private *AbstractDataProviderType getResponseTypeImpl() {
        return new PdfCoUrlResponseDataType();
    }

    #! Performs the request
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        req = uploadFileIfNeeded(req);
        string output_format = remove req.output_format;
        *string path = ConvertFromPdfFormatMap{output_format};
        if (!path) {
            throw "PDFCO-ERROR", sprintf("unsupported output format: %y; supported formats: %y",
                output_format, keys ConvertFromPdfFormatMap);
        }
        return doConversion(path, req);
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace PdfCoDataProvider
