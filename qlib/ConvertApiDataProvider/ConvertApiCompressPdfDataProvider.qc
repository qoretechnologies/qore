# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ConvertApiCompressPdfDataProvider.qc ConvertAPI compress-pdf action data provider

/*  ConvertApiCompressPdfDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Request type for the compress-pdf action
public class ConvertApiCompressPdfRequestDataType inherits HashDataType {
    public {
        #! Field definitions
        const Fields = ConvertApiSingleSourceFields + {
            "Preset": {
                "type": StringOrNothingType,
                "display_name": "Preset",
                "short_desc": "The compression preset",
                "desc": "The compression preset; when a preset other than `none` is given, the other compression "
                    "parameters are ignored",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "none", "display_name": "Not set (advanced parameters)"},
                    <AllowedValueInfo>{"value": "lossless", "display_name": "Lossless"},
                    <AllowedValueInfo>{"value": "text", "display_name": "Text (20 DPI images)"},
                    <AllowedValueInfo>{"value": "archive", "display_name": "Archive (40 DPI images)"},
                    <AllowedValueInfo>{"value": "web", "display_name": "Web (96 DPI images)"},
                    <AllowedValueInfo>{"value": "ebook", "display_name": "Ebook (150 DPI images)"},
                    <AllowedValueInfo>{"value": "printer", "display_name": "Printer (300 DPI images)"},
                ),
                "example_value": "web",
            },
            "Password": {
                "type": StringOrNothingType,
                "display_name": "Open password",
                "short_desc": "The password to open a protected PDF",
                "desc": "The password to open a protected PDF",
                "sensitive": True,
            },
            "ImageResolution": {
                "type": SoftIntOrNothingType,
                "display_name": "Image resolution",
                "short_desc": "The maximum image resolution in DPI",
                "desc": "The maximum resolution of the images in DPI, from `10` to `800`; the default is `150`",
                "example_value": 96,
            },
            "ImageQuality": {
                "type": SoftIntOrNothingType,
                "display_name": "Image quality",
                "short_desc": "The image quality in percent",
                "desc": "The quality of the images in percent, from `10` to `100`; the default is `80`",
                "example_value": 60,
            },
            "RemoveForms": {
                "type": SoftBoolOrNothingType,
                "display_name": "Remove forms",
                "short_desc": "Remove the forms of the PDF",
                "desc": "Set to `True` to remove the forms of the PDF",
            },
            "RemoveDuplicates": {
                "type": SoftBoolOrNothingType,
                "display_name": "Remove duplicates",
                "short_desc": "Remove duplicate fonts and color profiles",
                "desc": "Set to `False` to keep duplicate fonts and color profiles; they are removed by default",
            },
            "RemovePieceInformation": {
                "type": SoftBoolOrNothingType,
                "display_name": "Remove piece information",
                "short_desc": "Remove the private data of editing applications",
                "desc": "Set to `False` to keep the piece information dictionaries, the private data of applications "
                    "such as Adobe Illustrator or Photoshop; they are removed by default",
            },
            "RemoveEmbeddedFiles": {
                "type": SoftBoolOrNothingType,
                "display_name": "Remove embedded files",
                "short_desc": "Remove embedded files and attachments",
                "desc": "Set to `False` to keep the embedded files and attachments; they are removed by default",
            },
            "RemoveStructureInformation": {
                "type": SoftBoolOrNothingType,
                "display_name": "Remove structure information",
                "short_desc": "Remove the structure information of the document",
                "desc": "Set to `False` to keep the structure information of the document; it is removed by default",
            },
            "RemoveMetadata": {
                "type": SoftBoolOrNothingType,
                "display_name": "Remove metadata",
                "short_desc": "Remove the XMP metadata",
                "desc": "Set to `False` to keep the XMP metadata of the document; it is removed by default",
            },
            "RemoveUnusedResources": {
                "type": SoftBoolOrNothingType,
                "display_name": "Remove unused resources",
                "short_desc": "Remove unused fonts, images and patterns",
                "desc": "Set to `False` to keep unused resources such as fonts, images and patterns; they are "
                    "removed by default",
            },
            "UnembedBaseFonts": {
                "type": SoftBoolOrNothingType,
                "display_name": "Unembed base fonts",
                "short_desc": "Remove the embedded base fonts",
                "desc": "Set to `True` to remove the embedded base fonts from the PDF",
            },
            "SubsetEmbeddedFonts": {
                "type": SoftBoolOrNothingType,
                "display_name": "Subset embedded fonts",
                "short_desc": "Keep only the characters of the fonts that are used",
                "desc": "Set to `True` to keep only the characters of the embedded fonts that the document uses",
            },
            "Optimize": {
                "type": SoftBoolOrNothingType,
                "display_name": "Optimize content",
                "short_desc": "Optimize the page content streams",
                "desc": "Set to `False` to leave the page content streams as they are; they are optimized by default",
            },
            "Linearize": {
                "type": SoftBoolOrNothingType,
                "display_name": "Linearize",
                "short_desc": "Optimize the PDF for fast web view",
                "desc": "Set to `True` to linearize the PDF, which optimizes it for fast web view",
            },
            "PreservePdfa": {
                "type": SoftBoolOrNothingType,
                "display_name": "Preserve PDF/A",
                "short_desc": "Keep the PDF/A conformance of the file",
                "desc": "Set to `True` to keep the PDF/A conformance of the PDF",
            },
        } + ConvertApiOutputFields;
    }

    #! Creates the type
    constructor() : HashDataType("ConvertApiCompressPdfRequest") {
        addQoreFields(Fields);
    }
}

#! ConvertAPI compress-pdf action data provider
/** Uses the <tt>pdf</tt> to <tt>compress</tt> converter.
*/
public class ConvertApiCompressPdfDataProvider inherits ConvertApiConversionDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "compress-pdf",
            "desc": "Compresses a PDF to reduce its size",
            "type": "ConvertApiCompressPdfDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! The request type
        const ConvertApiCompressPdfRequestDataType RequestType = new ConvertApiCompressPdfRequestDataType();
    }

    #! Creates the object with a REST client
    constructor(ConvertApiRestClient::ConvertApiRestClientIo rest) : ConvertApiConversionDataProviderBase(rest) {
    }

    #! Returns the provider name
    string getName() {
        return "compress-pdf";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Compresses a PDF to reduce its size";
    }

    #! Returns the request type
    private *AbstractDataProviderType getRequestTypeImpl() {
        return RequestType;
    }

    #! Returns the source and destination formats
    private hash<auto> getFormats(hash<auto> req) {
        return {"from": "pdf", "to": "compress"};
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace ConvertApiDataProvider
