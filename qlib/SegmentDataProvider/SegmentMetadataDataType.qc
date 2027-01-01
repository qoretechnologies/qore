# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore SegmentDataProvider module definition

/*  SegmentMetadataDataType.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the SegmentDataProvider module
public namespace SegmentDataProvider {

#! Segment integration logo URLs (default, mark, alt)
public class SegmentLogosDataType inherits HashDataType {
    public {
        #! Field definitions for Segment logos
        const Fields = {
            "default": {
                "type": StringOrNothingType,
                "display_name": "Default logo",
                "short_desc": "Default logo URL",
                "desc": "URL of the default logo image",
            },
            "mark": {
                "type": StringOrNothingType,
                "display_name": "Mark logo",
                "short_desc": "Mark logo URL",
                "desc": "URL of the mark (icon-only) logo image",
            },
            "alt": {
                "type": StringOrNothingType,
                "display_name": "Alt logo",
                "short_desc": "Alternative logo URL",
                "desc": "URL of the alternative logo image",
            },
        };
    }

    #! Creates the type
    constructor(*Type base_type) : HashDataType(base_type ?? AutoHashType) {
        addQoreFields(Fields);
    }
}

#! Segment metadata type for sources, destinations, and warehouses
public class SegmentMetadataDataType inherits HashDataType {
    public {
        #! Field definitions for Segment metadata
        const Fields = {
            "id": {
                "type": StringOrNothingType,
                "display_name": "Catalog ID",
                "short_desc": "Catalog ID",
                "desc": "The catalog ID of the integration (e.g., `catalog/sources/javascript`)",
            },
            "slug": {
                "type": StringOrNothingType,
                "display_name": "Slug",
                "short_desc": "Integration slug",
                "desc": "The URL-friendly slug of the integration type",
            },
            "name": {
                "type": StringOrNothingType,
                "display_name": "Name",
                "short_desc": "Integration name",
                "desc": "The human-readable name of the integration type",
            },
            "categories": {
                "type": new SoftListDataType(AbstractDataProviderTypeMap."string", True),
                "display_name": "Categories",
                "short_desc": "Integration categories",
                "desc": "The categories this integration belongs to (e.g., `Analytics`, `Advertising`)",
            },
            "description": {
                "type": StringOrNothingType,
                "display_name": "Description",
                "short_desc": "Integration description",
                "desc": "A description of the integration type",
            },
            "logos": {
                "type": new SegmentLogosDataType(AutoHashOrNothingType),
                "display_name": "Logos",
                "short_desc": "Integration logos",
                "desc": "Logo URLs for the integration (contains `default`, `mark`, and `alt` keys)",
            },
            "options": {
                "type": new ListDataType("SegmentOptions", AutoHashType, True),
                "display_name": "Integration configuration options",
                "short_desc": "Integration configuration options",
                "desc": "Integration configuration options",
            },
            "components": {
                "type": new ListDataType("SegmentComponents", AutoHashType, True),
                "display_name": "Destination components",
                "short_desc": "Destination components",
                "desc": "Destination components",
            },
            "actions": {
                "type": new ListDataType("SegmentActions", AutoHashType, True),
                "display_name": "Destination actions",
                "short_desc": "Destination actions",
                "desc": "Destination actions",
            },
            "presets": {
                "type": new ListDataType("SegmentPresets", AutoHashType, True),
                "display_name": "Subscription presets",
                "short_desc": "Subscription presets",
                "desc": "Subscription presets",
            },
            "contacts": {
                "type": new ListDataType("SegmentContacts", AutoHashType, True),
                "display_name": "Integration contacts",
                "short_desc": "Integration contacts",
                "desc": "Integration contacts",
            },
            "previousNames": {
                "type": new ListDataType("SegmentPreviousNames", StringType, True),
                "display_name": "Previous destination names",
                "short_desc": "Previous destination names",
                "desc": "Previous destination names",
            },
            "supportedRegions": {
                "type": new ListDataType("SegmentSupportedRegions", StringType, True),
                "display_name": "Supported regions",
                "short_desc": "Supported regions",
                "desc": "Supported regions",
            },
            "regionEndpoints": {
                "type": new ListDataType("SegmentRegionEndpoints", StringType, True),
                "display_name": "Regional endpoints",
                "short_desc": "Regional endpoints",
                "desc": "Regional endpoints",
            },
            "supportedFeatures": {
                "type": AutoHashOrNothingType,
                "display_name": "Supported destination features",
                "short_desc": "Supported destination features",
                "desc": "Supported destination features",
            },
            "supportedMethods": {
                "type": AutoHashOrNothingType,
                "display_name": "Supported destination methods",
                "short_desc": "Supported destination methods",
                "desc": "Supported destination methods",
            },
            "supportedPlatforms": {
                "type": AutoHashOrNothingType,
                "display_name": "Supported destination platforms",
                "short_desc": "Supported destination platforms",
                "desc": "Supported destination platforms",
            },
            "partnerOwned": {
                "type": BoolOrNothingType,
                "display_name": "Managed by a partner",
                "short_desc": "Managed by a partner",
                "desc": "Managed by a partner",
            },
            "isCloudEventSource": {
                "type": BoolOrNothingType,
                "display_name": "Cloud event source",
                "short_desc": "Cloud event source",
                "desc": "Cloud event source",
            },
            "status": {
                "type": StringOrNothingType,
                "display_name": "Integration status",
                "short_desc": "Integration status",
                "desc": "Integration status",
            },
            "website": {
                "type": StringOrNothingType,
                "display_name": "Integration website",
                "short_desc": "Integration website",
                "desc": "Integration website",
            },
            "multiInstanceSupportedVersion": {
                "type": StringOrNothingType,
                "display_name": "Version supporting multiple instances",
                "short_desc": "Version supporting multiple instances",
                "desc": "Version supporting multiple instances",
            },
        };
    }

    #! Creates the type
    constructor(*Type base_type) : HashDataType(base_type ?? AutoHashType) {
        addQoreFields(Fields);
    }
}

#! Segment label item type for label key-value pairs on resources
public class SegmentLabelItemDataType inherits HashDataType {
    public {
        #! Field definitions for Segment label items
        const Fields = {
            "key": {
                "type": StringOrNothingType,
                "display_name": "Key",
                "short_desc": "Label key",
                "desc": "The key of the label",
            },
            "value": {
                "type": StringOrNothingType,
                "display_name": "Value",
                "short_desc": "Label value",
                "desc": "The value of the label",
            },
            "description": {
                "type": StringOrNothingType,
                "display_name": "Label description",
                "short_desc": "Label description",
                "desc": "Label description",
            },
        };
    }

    #! Creates the type
    constructor(*Type base_type) : HashDataType(base_type ?? AutoHashType) {
        addQoreFields(Fields);
    }
}

} # namespace SegmentDataProvider
