# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AbstractDataField class definition

/* AbstractDataField.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the DataProvider module
public namespace DataProvider {
#! describes a data type
public hashdecl DataFieldInfo {
    #! the name of the field
    string name;

    #! The display name of the field
    string display_name;

    #! The short description of the field in plain text
    *string short_desc;

    #! the description of the field, if available, with markdown formatting
    *string desc;

    #! the default value for the field
    auto default_value;

    #! Any example value for the field
    auto example_value;

    #! The value that the remote system assumes when the field is not given, if it documents one
    /** This value is an annotation to show beside the field, such as the \c default of a REST API schema; it is
        never applied: it is not the field's @ref default_value, a user interface does not pre-fill it, and it is
        never sent; it is not translated

        @see @ref dataprovider_remote_default_values

        @since DataProvider 3.11
    */
    auto remote_default_value;

    #! for enum fields; allowed values
    /** A field whose type is optional also accepts no value and @ref null, which are not among its allowed values
    */
    *list<hash<AllowedValueInfo>> allowed_values;

    #! Does the field accept values not defined in allowed_values too?
    *bool allowed_values_creatable;

    #! for enum fields; allowed values for elements for list types
    *list<hash<AllowedValueInfo>> element_allowed_values;

    #! Do elements of the field for list types accept values not defined in element_allowed_values too?
    *bool element_allowed_values_creatable;

    #! Type info
    hash<DataTypeInfo> type;

    #! Unique field identifier
    string unique_key;

    #! User-defined attributes set on the field
    /** The name \c qore_optional_member is reserved.  The description of a type gives this attribute with the value
        @ref True to a mandatory field without a default value that can be missing in a value, as a member of a
        @ref hashdecl "hashdecl" can be; the type restored from the description accepts a value without the field.
        Any other value has no meaning.  An attribute of this name that is set on a field has no meaning either, and is
        not in the descriptions of the field and of its type
    */
    *hash<auto> attr;
}

#! describes a data type based on a hashdecl
public class AbstractDataField inherits Qore::Serializable {
    public {
        #! The width a derived short description is capped at, in display columns
        /** A short description is a <b>one-line summary</b> shown beside a field, so it has to fit on one line.
            @ref getShortDescription() takes the first sentence of a long description, and a first sentence
            is very often longer than a line: an API's own parameter documentation regularly opens with a
            sentence of 150 characters or more, and every one of those became a short description that no
            user interface could show.

            The cap therefore applies by default rather than on request.  Nothing is lost by it - the whole
            text remains available as the long description - and a caller that really wants an uncapped
            summary passes \c 0.

            @since DataProvider 3.6
        */
        const ShortDescriptionMaxLength = 80;

        #! The number of element values that are tried as the example value of a field whose values are no lists
        const MaxExampleChoices = 10;

        #! Marks a short description that was cut short, so that a reader knows to look at the long one
        /** @since DataProvider 3.6
        */
        const ShortDescriptionEllipsis = "…";

        #! Abbreviations whose full stop does not end a sentence
        /** @ref getShortDescription() takes the first sentence of a long description, and a full stop that
            ends one of these does not end a sentence.  Xero documents an argument as
            <tt>&quot;e.g. includeArchived=true - Contacts with a status of ARCHIVED will be included&quot;</tt>,
            whose first "sentence" is otherwise the single letter \c "e".

            Compared case-insensitively.

            @since DataProvider 3.6
        */
        const SentenceAbbreviations = (
            "e.g.", "i.e.", "etc.", "vs.", "cf.", "approx.", "resp.", "no.", "fig.", "ca.", "al.",
            "inc.", "ltd.", "co.", "st.", "dr.", "mr.", "mrs.", "ms.", "prof.",
        );

        #! Maximum length in characters of an all upper-case word assumed to be an acronym
        /** All upper-case words no longer than this are not case-folded when converting a technical name to a
            display name with @ref getDisplayName(), so that short acronyms are preserved
            (ex: \c "CUSTOMER_ID" -> \c "Customer ID"); this rule is script-independent, so short acronyms in
            other scripts are preserved as well (ex: Ukrainian \c "ПІБ", Greek \c "ΑΦΜ")

            @see Acronyms

            @since DataProvider 3.6
        */
        const AcronymMaxLength = 3;

        #! Common short words and abbreviations that are case-folded despite being no longer than @ref AcronymMaxLength
        /** Used by @ref getDisplayName() to case-fold upper-case words that are ordinary words or abbreviations
            rather than acronyms (ex: \c "MAX_RETRIES" -> \c "Max Retries"); keys must be in upper case

            @note This list is necessarily language-specific; use the \c extra_acronyms argument to
            @ref getDisplayName() to override the classification of any word in any language

            @since DataProvider 3.6
        */
        const NonAcronyms = map {$1: True}, (
            "ADD", "AGE", "ALL", "AMT", "ANY", "ARE", "AVG", "BAD", "BIG", "BOX", "BUY", "CAN", "CNT", "COL",
            "CUT", "DAY", "DID", "DIR", "DOC", "DUE", "END", "ERR", "FEE", "FEW", "FIT", "FIX", "GET", "GOT",
            "HAD", "HAS", "HER", "HIM", "HIS", "HOT", "HOW", "IDX", "ITS", "JOB", "KEY", "LEN", "LET", "LOG",
            "LOT", "LOW", "MAP", "MAX", "MAY", "MEN", "MIN", "NET", "NEW", "NOT", "NOW", "NUM", "OLD", "ONE",
            "OUR", "OUT", "OWN", "PAY", "PCT", "PUT", "QTY", "RAW", "REF", "ROW", "RUN", "SEE", "SEQ", "SET",
            "SHE", "SRC", "SUB", "SUM", "TAG", "TAX", "TOP", "TRY", "TWO", "USE", "VAL", "WAS", "WAY", "WEB",
            "WHO", "WHY", "WIN", "YES", "YET", "YOU", "ZIP",
        );

        #! Well-known acronyms longer than @ref AcronymMaxLength that are never case-folded
        /** Used by @ref getDisplayName() to preserve acronyms that would otherwise be case-folded due to their
            length (ex: \c "HTTP_SERVER" -> \c "HTTP Server"); keys must be in upper case

            Acronyms specific to a particular domain or language can be added by passing the \c extra_acronyms
            argument to @ref getDisplayName()

            @since DataProvider 3.6
        */
        const Acronyms = map {$1: True}, (
            # data formats and encodings
            "ASCII", "EBCDIC", "HTML", "JSON", "MIME", "TOML", "UTF8", "XHTML", "XSLT", "YAML",
            # protocols and standards
            "AMQP", "CIDR", "FTPS", "GRPC", "HTTP", "HTTPS", "IMAP", "IPV4", "IPV6", "LDAP", "LDAPS", "MQTT",
            "OAUTH", "OAUTH2", "OIDC", "POP3", "REST", "SAML", "SFTP", "SMTP", "SOAP", "WSDL",
            # identifiers and database terms
            "GUID", "JDBC", "ODBC", "RDBMS", "UUID",
            # business and finance
            "EDIFACT", "EORI", "IBAN", "IDOC", "ISBN", "ISIN", "SEPA", "SWIFT",
        );

        #! Words that are never acronyms and are not capitalized in the middle of a display name
        /** English function words are short enough to be mistaken for acronyms by the
            @ref AcronymMaxLength rule (ex: \c "CREATED_AT" would otherwise yield \c "Created AT"), and
            conventional English title case leaves them in lower case unless they begin or end the name
            (ex: \c "wait_for_active_shards" -> \c "Wait for Active Shards", but \c "created_at" ->
            \c "Created At", where \c "at" ends the name)

            Compared in lower case.

            @note This list is English-specific and is the one used when @ref getDisplayName() is called
            without a language; with one, that language's function words are used instead.  Use the
            \c extra_acronyms argument to @ref getDisplayName() to override the classification of any word

            @since DataProvider 3.8
        */
        const FunctionWords = map {$1: True}, (
            "a", "an", "and", "as", "at", "but", "by", "for", "from", "if", "in", "into", "is", "nor",
            "of", "off", "on", "or", "per", "the", "to", "via", "vs", "with",
        );

        #! Capitalization convention that capitalizes every word but a function word in the middle
        /** Value returned by @ref Qore::I18n::get_capitalization_style "I18n::get_capitalization_style()" for languages using title case

            @since DataProvider 3.8
        */
        const TitleCaseStyle = "title";

        #! Capitalization convention that capitalizes the first word of a display name only
        /** @since DataProvider 3.8
        */
        const SentenceCaseStyle = "sentence";

        #! Capitalization convention that changes no case at all
        /** @since DataProvider 3.8
        */
        const PreserveCaseStyle = "preserve";

        #! Canonical renderings for acronyms, initialisms, and irregularly capitalized proper nouns
        /** Used by @ref getDisplayName() to render a word in its conventional form regardless of the case
            it is written in in the technical name, so that lower-case and upper-case technical names produce
            the same display name (ex: \c "api_key" and \c "API_KEY" both yield \c "API key")

            Keys must be in lower case; values give the canonical rendering, which may be mixed case
            (ex: \c "saas" -> \c "SaaS", \c "ipv4" -> \c "IPv4", \c "paypal" -> \c "PayPal")

            This table supersedes @ref Acronyms, which is still honored for words with no entry here

            @note Renderings must not contain word separators (space, \c ".", \c "-", or \c "/"), because
            @ref getNameFromDisplayName() would otherwise not recover the original technical name; use
            \c "UTF8" rather than \c "UTF-8" and \c "IO" rather than \c "I/O"

            @note This list covers terms in general technical and business use; domain-, vendor-, or
            language-specific terms can be supplied with the \c extra_acronyms argument to
            @ref getDisplayName()

            @since DataProvider 3.8
        */
        const WordRenderings = {
            # network, transport, and protocols
            "api": "API", "url": "URL", "uri": "URI", "urn": "URN", "http": "HTTP", "https": "HTTPS",
            "ftp": "FTP", "ftps": "FTPS", "sftp": "SFTP", "smtp": "SMTP", "imap": "IMAP", "pop3": "POP3",
            "ssh": "SSH", "ssl": "SSL", "tls": "TLS", "mtls": "mTLS", "tcp": "TCP", "udp": "UDP",
            "ip": "IP", "ipv4": "IPv4", "ipv6": "IPv6", "dns": "DNS", "dhcp": "DHCP", "cidr": "CIDR",
            "nat": "NAT", "vpn": "VPN", "cdn": "CDN", "mtu": "MTU", "qos": "QoS", "ws": "WS",
            "wss": "WSS", "sse": "SSE", "rpc": "RPC", "grpc": "gRPC", "rest": "REST", "soap": "SOAP",
            "wsdl": "WSDL", "graphql": "GraphQL", "mqtt": "MQTT", "amqp": "AMQP", "smpp": "SMPP",
            "sip": "SIP", "rtp": "RTP", "srt": "SRT", "quic": "QUIC", "h2": "H2", "h3": "H3",
            # data formats, encodings, and markup
            "json": "JSON", "jsonl": "JSONL", "ndjson": "NDJSON", "xml": "XML", "xhtml": "XHTML",
            "html": "HTML", "yaml": "YAML", "toml": "TOML", "csv": "CSV", "tsv": "TSV", "pdf": "PDF",
            "sql": "SQL", "utf8": "UTF8", "utf16": "UTF16", "ascii": "ASCII", "ebcdic": "EBCDIC",
            "mime": "MIME", "xslt": "XSLT", "xsd": "XSD", "xpath": "XPath", "css": "CSS", "svg": "SVG",
            "png": "PNG", "jpeg": "JPEG", "gif": "GIF", "webp": "WebP", "mp3": "MP3", "mp4": "MP4",
            "zip": "ZIP", "gzip": "GZip", "bmp": "BMP", "tiff": "TIFF", "eml": "EML", "ics": "ICS",
            # security, identity, and authorization
            "oauth": "OAuth", "oauth2": "OAuth2", "oidc": "OIDC", "saml": "SAML", "jwt": "JWT",
            "jwk": "JWK", "sso": "SSO", "mfa": "MFA", "2fa": "2FA", "otp": "OTP", "totp": "TOTP",
            "acl": "ACL", "rbac": "RBAC", "abac": "ABAC", "ldap": "LDAP", "ldaps": "LDAPS",
            "sasl": "SASL", "gssapi": "GSSAPI", "hmac": "HMAC", "aes": "AES", "rsa": "RSA",
            "cn": "CN", "dn": "DN", "ou": "OU",
            "ecdsa": "ECDSA", "sha": "SHA", "md5": "MD5", "pki": "PKI", "csr": "CSR", "crl": "CRL",
            "cors": "CORS", "csrf": "CSRF", "xss": "XSS", "waf": "WAF", "iam": "IAM",
            # identifiers and reference numbers
            "id": "ID", "ids": "IDs", "uuid": "UUID", "guid": "GUID", "urid": "URID", "sku": "SKU", "upc": "UPC",
            "ean": "EAN", "isbn": "ISBN", "issn": "ISSN", "isin": "ISIN", "iban": "IBAN", "bic": "BIC",
            "swift": "SWIFT", "eori": "EORI", "vat": "VAT", "ein": "EIN", "ssn": "SSN", "tin": "TIN",
            "duns": "DUNS", "lei": "LEI", "imei": "IMEI", "vin": "VIN", "msisdn": "MSISDN",
            # platform, infrastructure, and computing
            "aws": "AWS", "gcp": "GCP", "cpu": "CPU", "gpu": "GPU", "tpu": "TPU", "npu": "NPU",
            "ram": "RAM", "rom": "ROM", "ssd": "SSD", "hdd": "HDD", "os": "OS", "io": "IO",
            "sdk": "SDK", "cli": "CLI", "gui": "GUI", "tui": "TUI", "ui": "UI",
            "ux": "UX", "db": "DB", "orm": "ORM", "crud": "CRUD", "jdbc": "JDBC", "odbc": "ODBC",
            "rdbms": "RDBMS", "oltp": "OLTP", "olap": "OLAP", "etl": "ETL", "elt": "ELT",
            "vm": "VM", "k8s": "K8s", "ci": "CI", "cd": "CD", "iac": "IaC", "dr": "DR",
            "saas": "SaaS", "paas": "PaaS", "iaas": "IaaS", "faas": "FaaS", "utc": "UTC",
            "gmt": "GMT", "tz": "TZ", "dst": "DST", "i18n": "i18n", "l10n": "l10n", "a11y": "a11y",
            "ttl": "TTL", "fifo": "FIFO", "lifo": "LIFO", "lru": "LRU", "sla": "SLA",
            "slo": "SLO", "sli": "SLI", "rto": "RTO", "rpo": "RPO", "eof": "EOF", "eol": "EOL",
            # artificial intelligence and data science
            "ai": "AI", "ml": "ML", "llm": "LLM", "nlp": "NLP", "nlu": "NLU", "ocr": "OCR",
            "asr": "ASR", "tts": "TTS", "stt": "STT", "rag": "RAG", "cnn": "CNN", "rnn": "RNN",
            "gan": "GAN", "svm": "SVM", "knn": "KNN", "pca": "PCA", "mcp": "MCP", "onnx": "ONNX",
            # media and presentation
            "qr": "QR", "rgb": "RGB", "rgba": "RGBA", "cmyk": "CMYK", "dpi": "DPI", "ppi": "PPI",
            "fps": "FPS", "hdr": "HDR", "sdr": "SDR", "hd": "HD", "uhd": "UHD",
            # business, finance, and accounting
            "erp": "ERP", "crm": "CRM", "scm": "SCM", "plm": "PLM", "cms": "CMS", "hcm": "HCM",
            "hr": "HR", "kpi": "KPI", "okr": "OKR", "roi": "ROI", "tco": "TCO", "npv": "NPV",
            "irr": "IRR", "capex": "CapEx", "opex": "OpEx", "cogs": "COGS", "ebit": "EBIT",
            "ebitda": "EBITDA", "gaap": "GAAP", "ifrs": "IFRS", "gl": "GL", "ap": "AP", "ar": "AR",
            "po": "PO", "so": "SO", "pr": "PR", "rma": "RMA", "asn": "ASN", "bom": "BOM", "moq": "MOQ",
            "eta": "ETA", "etd": "ETD", "fob": "FOB", "cif": "CIF", "ddp": "DDP", "lcl": "LCL",
            "fcl": "FCL", "b2b": "B2B", "b2c": "B2C", "d2c": "D2C", "poc": "PoC", "mvp": "MVP",
            "sow": "SOW", "rfp": "RFP", "rfq": "RFQ", "rfi": "RFI", "nda": "NDA", "eula": "EULA",
            "faq": "FAQ", "toc": "ToC", "yoy": "YoY", "qoq": "QoQ", "mom": "MoM", "ytd": "YTD",
            "mtd": "MTD", "qtd": "QTD", "arr": "ARR", "mrr": "MRR", "cac": "CAC", "ltv": "LTV",
            "arpu": "ARPU", "cpc": "CPC", "cpm": "CPM", "ctr": "CTR", "seo": "SEO", "sem": "SEM",
            "ach": "ACH", "sepa": "SEPA", "edi": "EDI", "edifact": "EDIFACT", "idoc": "IDoc",
            "pos": "POS", "atm": "ATM", "kyc": "KYC", "aml": "AML", "pci": "PCI", "dso": "DSO",
            # regulatory, legal, and standards bodies
            "gdpr": "GDPR", "ccpa": "CCPA", "hipaa": "HIPAA", "ferpa": "FERPA", "sox": "SOX",
            "pii": "PII", "phi": "PHI", "iso": "ISO", "ansi": "ANSI", "ieee": "IEEE", "ietf": "IETF",
            "rfc": "RFC", "w3c": "W3C", "nist": "NIST", "osha": "OSHA", "epa": "EPA", "fda": "FDA",
            "fcc": "FCC", "sec": "SEC", "irs": "IRS", "doe": "DOE", "dod": "DOD", "dot": "DOT",
            "eu": "EU", "un": "UN", "wto": "WTO", "elf": "ELF",
            # healthcare and life sciences
            "ehr": "EHR", "emr": "EMR", "hl7": "HL7", "fhir": "FHIR", "icd": "ICD", "cpt": "CPT",
            "npi": "NPI", "ndc": "NDC", "lims": "LIMS", "gxp": "GxP", "gmp": "GMP",
            # brands and products with irregular capitalization
            "paypal": "PayPal", "ebay": "eBay", "ios": "iOS", "macos": "macOS", "iphone": "iPhone",
            "ipad": "iPad", "javascript": "JavaScript", "typescript": "TypeScript", "nodejs": "NodeJS",
            "mysql": "MySQL", "postgresql": "PostgreSQL", "sqlite": "SQLite", "mongodb": "MongoDB",
            "mariadb": "MariaDB", "dynamodb": "DynamoDB", "github": "GitHub", "gitlab": "GitLab",
            "bitbucket": "Bitbucket", "openai": "OpenAI", "youtube": "YouTube", "linkedin": "LinkedIn",
            "whatsapp": "WhatsApp", "docusign": "DocuSign", "quickbooks": "QuickBooks",
            "salesforce": "Salesforce", "servicenow": "ServiceNow", "hubspot": "HubSpot",
            "woocommerce": "WooCommerce", "bigcommerce": "BigCommerce", "shopify": "Shopify",
            "tiktok": "TikTok", "npm": "npm", "php": "PHP", "dotnet": "dotNET", "jquery": "jQuery",
            "graphviz": "GraphViz", "powershell": "PowerShell", "sharepoint": "SharePoint",
            "onedrive": "OneDrive", "dropbox": "Dropbox", "mailchimp": "Mailchimp", "sendgrid": "SendGrid",
            "netsuite": "NetSuite", "workday": "Workday", "sapui5": "SAPUI5", "sap": "SAP",
            "aftership": "AfterShip", "baselinker": "BaseLinker", "clickfunnels": "ClickFunnels",
        };
    }

    private:internal {
        #! True if the tenant of an isolation domain owns the field: it was created for code that the sandbox of an isolation domain governs
        /** Such a field is not a shared object and cannot be frozen; only its tenant changes it (qore#8966); set by
            the constructor and by copy(); see checkChange(), freeze() and
            DataProviderSandboxState::takeForCallerTenant()
        */
        transient bool tenant_owned = False;

        #! The build that created the field, if only that build changes it
        /** Set by the constructor and by copy(); see checkChange() and
            DataProviderSandboxState::runImmutableTypeBuild()
        */
        transient *int immutable_build;
    }

    private {
        #! True if the field was created by code that is not restricted and that no isolation domain governs, such as the initialization of a module
        /** Such a field can be shared by every Program of the process, so sandboxed code cannot change it
            (qore#6843); see checkChange().  A field that the tenant of an isolation domain owns is not shared (see
            \c tenant_owned)
        */
        transient bool shared_object = SandboxManager::createsSharedObjects();

        #! True once freeze() has frozen the field and its type; see freeze()
        transient bool frozen;
    }

    #! Creates the field; a subclass's constructor calls it first
    /** Gives the field to the tenant of the calling code if the sandbox of one isolation domain governs that code
        (qore#8966; see initTenantOwnership())

        @since DataProvider 3.15
    */
    constructor() {
        initTenantOwnership();
    }

    private {
        #! the default value for the field, if any
        auto default_value;

        #! the value that the remote system assumes when the field is not given, if any; never applied
        auto remote_default_value;

        #! for enum fields; raw allowed values
        list<hash<AllowedValueInfo>> allowed_values;

        #! Does the field accept values not defined in allowed_values too?
        *bool allowed_values_creatable;

        #! for enum fields; allowed values for elements for list types
        *list<hash<AllowedValueInfo>> element_allowed_values;

        #! Do elements of the field for list types accept values not defined in element_allowed_values too?
        *bool element_allowed_values_creatable;

        #! for enum fields; allowed values
        /** only supported for types that convert to a string
        */
        hash<string, bool> allowed_values_map;

        #! for enum fields; allowed values for elements for list types
        /** only supported for types that convert to a string
        */
        hash<string, bool> element_allowed_values_map;

        #! User-defined custom attributes set on the field
        hash<auto> attr;
    }

    #! returns True if this field's type can be assigned from values of the argument type
    bool isAssignableFrom(AbstractDataProviderType t) {
        return getType().isAssignableFrom(t);
    }

    #! returns True if this field's type can be assigned from values of the argument type
    bool isAssignableFrom(Type t) {
        return getType().isAssignableFrom(t);
    }

    #! returns True if this field's type is a list
    bool isList() {
        return getType().isList();
    }

    #! returns True if the field's type must have a value
    bool isMandatory() {
        return getType().isMandatory();
    }

    #! returns the value of the given option on the field's type
    auto getOptionValue(string opt) {
        return getType().getOptionValue(opt);
    }

    #! returns options set on the field's type
    *hash<auto> getOptions() {
        return getType().getOptions();
    }

    #! returns supported options on the field's type
    *hash<string, hash<DataProviderTypeOptionInfo>> getSupportedOptions() {
        return getType().getSupportedOptions();
    }

    #! Raises an exception if restricted code changes a field that is shared by every Program of the process
    /** A field that trusted code creates (Qore::SandboxManager::createsSharedObjects(): also code that a trusted,
        governed, sandbox governs) may be shared by every Program of the process, so it cannot be changed by code that
        is restricted or acts for restricted code; trusted code changes it, and a field that restricted code creates
        can be changed by it (qore#6843, qore#7737, qore#7879)

        @throw SANDBOX-REGISTRATION-ERROR the field is shared, and code that is restricted or acts for restricted code
        changes it

        @since DataProvider 3.12
    */
    #! Marks the field and its type as shared by every Program of the process; see
    #! AbstractDataProviderType::freeze()
    /** Code that may share objects (see @ref Qore::SandboxManager::canShareObjects() "SandboxManager::canShareObjects()")
        also marks the field as a shared object (see
        @ref Qore::SandboxManager::shareObject() "SandboxManager::shareObject()").  A field frozen by code that may
        not share objects is marked then, with its type, when code that may share objects freezes it again
        (qore#7735).  A field that belongs to the tenant of an isolation domain cannot be frozen (qore#8966).

        @throw DATA-PROVIDER-REGISTRATION-DENIED the field belongs to the tenant of an isolation domain, or its type
        cannot be marked as a shared object

        @since DataProvider 3.12
    */
    freeze() {
        # a field that the tenant of an isolation domain owns is not shared by every Program (qore#8966)
        if (tenant_owned) {
            Priv::refuse_tenant_owned_share("field", getName());
        }
        bool can_share = SandboxManager::canShareObjects();
        if (frozen) {
            if (SandboxManager::isSharedObject(self)) {
                # the process-wide type cache gets the field's type: what it holds must be shared objects (qore#7740)
                if (Priv::_freeze_requires_marking) {
                    AbstractDataProviderType type = getType();
                    type.freeze();
                    if (!SandboxManager::isSharedObject(type)) {
                        Priv::refuse_unmarked_member("data type", type.getName());
                    }
                }
                return;
            }
            # a field frozen where it could not be marked as a shared object is marked, with its type, when code that
            # may share objects freezes it again (qore#7735)
            if (!can_share) {
                return;
            }
        } else if (SandboxManager::isSharedObject(self)) {
            # a field that is a shared object before it is frozen (one that a publication marked: see
            # SandboxManager::freezePublishedObjects()) is frozen in its update scope, as its reader can be
            # restricted, and its type is frozen as well (qore#9085)
            SandboxManager::updateSharedObject(self, sub () {
                frozen = True;
                shared_object = True;
            });
        } else {
            # a field that a process-wide registration accepted before it was frozen (with the graph of another value)
            # and that is not shared gets no update scope: code that a sandbox governs sets the flags with the checks
            # of a registered object, which allow plain data; code under an isolation domain, which they refuse any
            # change, cannot set them (qore#8934)
            if (!Priv::write_unshared_cache(self, sub () {
                frozen = True;
                shared_object = True;
            })) {
                # the flag guards the field against changes (checkChange()): a field that already has it is left as it
                # is; one that does not cannot be frozen here
                if (!shared_object) {
                    throw "SANDBOX-REGISTRATION-ERROR", sprintf("a data field of class '%s' that a process-wide "
                        "registration accepted and that is not shared cannot be frozen by code that a sandbox with an "
                        "isolation domain governs, which cannot change it; freeze it with other code (qore#8934)",
                        self.className());
                }
                return;
            }
        }
        # marked before its type, so that a type that holds the field is not frozen again through it; a field frozen
        # where it could not be marked is marked, with its type, when code that may share objects freezes it again
        # (qore#7735)
        if (can_share) {
            # not vouched for: a registry that freezes the field checks what it holds then, also below its root
            # (qore#8992)
            SandboxManager::shareObject(self, False);
        }
        AbstractDataProviderType type = getType();
        type.freeze();
        # a field that is a shared object has a type that is a shared object (qore#7740)
        if (can_share && !SandboxManager::isSharedObject(type)) {
            Priv::refuse_unmarked_member("data type", type.getName());
        }
    }

    #! Freezes the field as freeze() does, unless the tenant of the calling code owns it
    /** For a field that the calling code keeps in a cache of its own, such as a cache of its %Program or of a schema
        that it owns: a field that belongs to the tenant of an isolation domain cannot be frozen (see freeze()); one
        that belongs to the tenant of the calling code (see createsTenantTypes()) is left as it is, as only that
        tenant and code that no sandbox governs change it (qore#8966).  Every other field is frozen.  Code that keeps
        the field for other callers, such as in a process-wide cache, uses freeze(), which refuses a field of a tenant.

        @return @ref True if the field was frozen, @ref False if it belongs to the tenant of the calling code

        @throw DATA-PROVIDER-REGISTRATION-DENIED the field belongs to the tenant of an isolation domain that is not the
        tenant of the calling code, or it cannot be marked as a shared object; see freeze()

        @since DataProvider 3.15
    */
    bool freezeForCaller() {
        if (tenant_owned && DataProviderSandboxState::callerHasTenant()
            && SandboxManager::isObjectOwnedByCaller(self)) {
            return False;
        }
        freeze();
        return True;
    }

    #! Makes a copy of the field that belongs to the code that makes it
    /** A copy is a new field: it is shared only if code that no sandbox governs makes it, as for a field that such
        code creates, whatever the field copied was (qore#6843).  A copy that code governed by the sandbox of an
        isolation domain makes of a field of that tenant belongs to the tenant, as a new field does (qore#8966); a
        copy of a field that no tenant owns is classified as the copy of code that no isolation domain governs is.
        The copy has the type of the field copied.

        @since DataProvider 3.12
    */
    copy() {
        shared_object = SandboxManager::createsSharedObjects();
        frozen = False;
        tenant_owned = False;
        remove immutable_build;
        initTenantOwnership();
    }

    #! Gives the new field to the tenant of the calling code if the sandbox of one isolation domain governs that code
    /** Called by the constructor and by copy(), before the field can be changed; not in the initialization of a
        member, which a copy and a deserialization run again where the object is not available (qore#8966)
    */
    private:internal initTenantOwnership() {
        # no call where no tenant build scope is open on the current thread (the cost of the common path)
        if (Priv::_tenant_build_scope) {
            if (DataProviderSandboxState::takeForCallerTenant(self)) {
                tenant_owned = True;
                shared_object = False;
            } else if (*int id = DataProviderSandboxState::getImmutableBuildId()) {
                immutable_build = id;
                shared_object = False;
            }
        }
    }

    #! Raises an exception if the caller cannot change this field, because it is shared by every Program of the process or another tenant owns it
    /** Decides as AbstractDataProviderType::checkChange() does (qore#7879, qore#7745, qore#8966)

        @throw SANDBOX-REGISTRATION-ERROR the field is shared, and the caller is restricted or acts for restricted
        code, or a sandbox with an isolation domain (or a mixed or unresolvable one) governs it and did not create the
        field; or only the build that created the field changes it
        @throw SANDBOX-OBJECT-ACCESS-ERROR the tenant of an isolation domain owns the field, and the caller's sandbox
        does not own it
    */
    private checkChange() {
        if (immutable_build && !DataProviderSandboxState::isInImmutableBuild(immutable_build)) {
            DataProviderSandboxState::refuseImmutableChange(sprintf("change data field %y", getName()));
        }
        if (shared_object || SandboxManager::isSharedObject(self)) {
            if (!DataProviderSandboxState::mayChangeShared(self)) {
                DataProviderSandboxState::refuseSharedChange(sprintf("change data field %y", getName()));
            }
        } else if (tenant_owned) {
            DataProviderSandboxState::checkTenantChange(self, sprintf("change data field %y", getName()));
        }
    }

    #! Refuses a value that a field that is a shared object would hold, if it reaches an object that is not frozen
    /** A field that is a shared object is held by a type that a registry, such as the process-wide type cache,
        publishes: every caller of the registry would share an object that the value reaches (qore#8992).  Called
        before the change, which a refusal therefore leaves undone.

        @throw SANDBOX-REGISTRATION-ERROR the field is a shared object, and the value reaches an object that is not
        frozen

        @since DataProvider 3.28
    */
    private checkSharedValue(auto value) {
        if (SandboxManager::isSharedObject(self)) {
            # a list, so that a value that is an object is below the root of the check and a leaf if it passed one
            SandboxManager::checkPublishedObjects((value,));
        }
    }

    #! sets the given option on the field's type
    /** @param opt the option to set
        @param value the value to set

        @throw TYPE-OPTION-ERROR invalid option or invalid option type
    */
    AbstractDataField setOption(string opt, auto value) {
        checkChange();
        getType().setOption(opt, value);
        return self;
    }

    #! sets the given options on the field's type
    /** @param options a hash of options, if any options match supported options for this type, they are set

        @throw TYPE-OPTION-ERROR option value has an invalid type
    */
    AbstractDataField setOptions(hash<auto> options) {
        checkChange();
        getType().setOptions(options);
        return self;
    }

    #! returns the type name
    string getTypeName() {
        return getType().getName();
    }

    #! Sets allowed values for enum types
    /** @param allowed_values raw values or AllowedValueInfo records
        @param allowed_values_creatable whether values outside the allowed values are accepted
        @return this field
        @throw TYPE-VALUE-ERROR an allowed value cannot be converted to the field's type, or a string allowed value
        contains a NUL character, which cannot be a key of the set of allowed values
        @throw SANDBOX-REGISTRATION-ERROR the field is a shared object (held by a type that a registry such as the
        process-wide type cache publishes), and the value that it would hold reaches an object that is not frozen; the
        field is not changed (DataProvider 3.28, qore#8992)
        @note A refused list leaves the previous allowed values unchanged.
    */
    AbstractDataField setAllowedValues(list<auto> allowed_values, *bool allowed_values_creatable) {
        checkChange();
        AbstractDataProviderType type = getType();
        list<hash<AllowedValueInfo>> resolved;
        if (allowed_values[0] instanceof hash<AllowedValueInfo>) {
            resolved = allowed_values;
        } else if (allowed_values[0].typeCode() == NT_HASH && allowed_values[0].hasKey("value")
            && type.getBaseTypeCode() != NT_HASH) {
            resolved = map cast<hash<AllowedValueInfo>>($1), allowed_values;
        } else {
            resolved = map <AllowedValueInfo>{
                "display_name": ($1.typeCode() == NT_FLOAT || $1.typeCode() == NT_NUMBER)
                    ? (AbstractDataProviderType::getNumericEnumKey($1) ?? $1.toString())
                    : $1.toString(),
                "value": $1,
            }, allowed_values;
        }
        on_error rethrow $1.err, sprintf("%s (allowed_values: %s)", $1.desc,
            AbstractDataProviderType::formatConstraintValue(allowed_values));
        # check that the value can be assigned to the type
        map resolved[$#].value = DataProviderAllowedValueKeys::acceptChoiceValue(type, $1.value), resolved.iterator();
        if (!allowed_values_creatable) {
            DataProviderAllowedValueKeys::check(resolved);
        }
        checkSharedValue(resolved);
        self.allowed_values = resolved;
        if (allowed_values_creatable) {
            self.allowed_values_creatable = True;
        } else {
            # NOTE: requires that values can be converted to a string hash key to simulate a set
            allowed_values_map = DataProviderAllowedValueKeys::buildMap(self.allowed_values);
        }
        return self;
    }

    #! Sets the choices allowed for each list element
    /** @param element_allowed_values raw values or AllowedValueInfo records; an empty list clears choices
        @param element_allowed_values_creatable whether values outside the choices are accepted
        @return this field
        @throw TYPE-VALUE-ERROR a choice cannot be converted to the list element type, or a string choice contains a
        NUL character, which cannot be a key of the set of choices
        @note Failed conversion leaves the previous choices and membership rules unchanged.
        @par Example
        A currency list with choices <tt>(&quot;EUR&quot;</tt>, "USD") accepts <tt>(&quot;EUR&quot;</tt>, "EUR") and rejects <tt>(&quot;GBP&quot;,)</tt>.

        @throw SANDBOX-REGISTRATION-ERROR the field is a shared object (held by a type that a registry such as the
        process-wide type cache publishes), and the value that it would hold reaches an object that is not frozen; the
        field is not changed (DataProvider 3.28, qore#8992)
    */
    AbstractDataField setElementAllowedValues(list<auto> element_allowed_values,
            *bool element_allowed_values_creatable) {
        checkChange();
        AbstractDataProviderType type = getType();
        *AbstractDataProviderType et = type.getElementType();
        list<hash<AllowedValueInfo>> resolved;
        if (element_allowed_values[0] instanceof hash<AllowedValueInfo>) {
            resolved = element_allowed_values;
        } else if (element_allowed_values[0].typeCode() == NT_HASH && element_allowed_values[0].hasKey("value")
            && (!et || et.getBaseTypeCode() != NT_HASH)) {
            resolved = map cast<hash<AllowedValueInfo>>($1), element_allowed_values;
        } else {
            resolved = map <AllowedValueInfo>{
                "display_name": ($1.typeCode() == NT_FLOAT || $1.typeCode() == NT_NUMBER)
                    ? (AbstractDataProviderType::getNumericEnumKey($1) ?? $1.toString())
                    : $1.toString(),
                "value": $1,
            }, element_allowed_values;
        }
        on_error rethrow $1.err, sprintf("%s (element_allowed_values: %s)", $1.desc,
            AbstractDataProviderType::formatConstraintValue(element_allowed_values));
        if (et) {
            # check that the value can be assigned to the type
            map resolved[$#].value = DataProviderAllowedValueKeys::acceptChoiceValue(et, $1.value), resolved.iterator();
        }
        *hash<string, bool> membership;
        if (!element_allowed_values_creatable && resolved) {
            bool hashable = True;
            foreach hash<AllowedValueInfo> choice in (resolved) {
                if (!choice.value.strp()) {
                    hashable = False;
                    break;
                }
            }
            if (hashable) {
                DataProviderAllowedValueKeys::check(resolved);
                membership = DataProviderAllowedValueKeys::buildMap(resolved);
            }
        }
        checkSharedValue(resolved);
        self.element_allowed_values = resolved;
        self.element_allowed_values_creatable = element_allowed_values_creatable ?? False;
        if (membership) {
            element_allowed_values_map = membership;
        } else {
            remove element_allowed_values_map;
        }
        return self;
    }

    #! sets the default value for the field
    /** @throw SANDBOX-REGISTRATION-ERROR the field is a shared object (held by a type that a registry such as the
        process-wide type cache publishes), and the value that it would hold reaches an object that is not frozen; the
        field is not changed (DataProvider 3.28, qore#8992)
    */
    AbstractDataField setDefaultValue(auto default_value) {
        checkChange();
        # check that the value can be assigned to the type
        auto value = getType().acceptsValue(default_value);
        # the value that is stored is checked: the type can convert the value (qore#8992)
        checkSharedValue(value);
        self.default_value = value;
        return self;
    }

    #! Sets the value that the remote system assumes when the field is not given
    /** The value is an annotation only (see @ref dataprovider_remote_default_values): it is never used as the
        field's value, so it does not change what @ref getDefaultValue() or @ref acceptsValue() return

        @param value the value that the remote system documents as its default; it is converted by the field's type;
        a value that the type does not accept, and no value, clear it, since a value that the field cannot have
        describes nothing that can be shown beside it

        @return the field

        @throw SANDBOX-REGISTRATION-ERROR the field is a shared object (held by a type that a registry such as the
        process-wide type cache publishes), and the value that it would hold reaches an object that is not frozen; the
        field is not changed (DataProvider 3.28, qore#8992)

        @since DataProvider 3.11
    */
    AbstractDataField setRemoteDefaultValue(auto value) {
        checkChange();
        auto converted;
        if (exists value) {
            try {
                converted = getType().acceptsValue(value);
            } catch (hash<ExceptionInfo> ex) {
                # a documented default that the field cannot have is not shown
            }
        }
        # the value that is stored is checked, before the field is changed (qore#8992)
        checkSharedValue(converted);
        remote_default_value = converted;
        return self;
    }

    #! Returns the value that the remote system assumes when the field is not given, if it documents one
    /** @return the value that the remote system assumes when the field is not given, or @ref nothing; this value is
        never applied (see @ref dataprovider_remote_default_values)

        @since DataProvider 3.11
    */
    auto getRemoteDefaultValue() {
        return remote_default_value;
    }

    #! get default value, if any
    auto getDefaultValue() {
        return default_value ?? getType().getDefaultValue();
    }

    #! Get allowed values
    *list<hash<AllowedValueInfo>> getAllowedValues() {
        return allowed_values;
    }

    #! Get allowed values
    *hash<string, bool> getAllowedValueMap() {
        return allowed_values_map;
    }

    #! Get the "allowed values creatable" flag
    bool getAllowedValuesCreatable() {
        return allowed_values_creatable ?? False;
    }

    #! Get element allowed values
    *list<hash<AllowedValueInfo>> getElementAllowedValues() {
        return element_allowed_values;
    }

    #! Get allowed values
    *hash<string, bool> getElementAllowedValueMap() {
        return element_allowed_values_map;
    }

    #! Get the "element allowed values creatable" flag
    bool getElementAllowedValuesCreatable() {
        return element_allowed_values_creatable ?? False;
    }

    #! returns True if the field's type is not a wildcard type
    bool hasType() {
        return getType().hasType();
    }

    #! returns the value if the value can be assigned to the type
    /** @param value the value to assign to the type

        @return the value to be assigned; can be converted by the type
    */
    auto acceptsValue(auto value) {
        # do not reference default_value directly here in case it's provided with code
        if (!exists value && exists (auto dv = getDefaultValue())) {
            return dv;
        }
        return acceptsValueTyped(value);
    }

    #! Returns the value if it can be assigned to the field, without substituting field or record-type defaults
    /** Used when updating existing records so that a key present with @ref nothing or @ref NULL sets the field to
        empty instead of applying any field, type, or nested-record default value; mandatory fields raise the error of
        their type.

        @param value the value to validate and convert

        @return the validated/converted value

        @throw TYPE-VALUE-ERROR the value cannot be assigned to the field's type
        @throw FIELD-VALUE-ERROR the value is not in the field's allowed values

        @since DataProvider 3.77
    */
    auto acceptsValueWithoutDefault(auto value) {
        try {
            if (!exists value || value.typeCode() == NT_NULL) {
                AbstractDataProviderType t = getType();
                if (t.isOrNothingType()) {
                    # Do not substitute field, type, or nested-record defaults, and treat NULL identically to NOTHING
                    # even on optional HashDataType fields with mandatory subfields
                    return;
                }
                if (value.typeCode() == NT_NULL && t.getAcceptTypeHash()."null") {
                    return NULL;
                }
                throw "TYPE-VALUE-ERROR", sprintf("type %y does not accept values of type %y", t.getName(),
                    value.type());
            }
        } catch (hash<ExceptionInfo> ex) {
            rethrow ex.err, sprintf("%s (while setting field %y)", ex.desc, getName()), ex.arg;
        }
        return acceptsValueTyped(value);
    }

    #! Validates and converts a value using the field's type and allowed-value constraints
    private auto acceptsValueTyped(auto value) {
        if (allowed_values || element_allowed_values) {
            return acceptsRestrictedValue(value);
        }
        try {
            return getType().acceptsValue(value);
        } catch (hash<ExceptionInfo> ex) {
            rethrow ex.err, sprintf("%s (while setting field %y)", ex.desc, getName()), ex.arg;
        }
    }

    #! Validates and converts a value of a field that has allowed values or allowed values for elements
    private auto acceptsRestrictedValue(auto value) {
        try {
            auto orig = value;
            # first do any value / type filtering / conversions
            AbstractDataProviderType ftype = getType();
            value = ftype.acceptsValue(value);
            int vtc = Qore::type(value) == Type::Object ? NT_OBJECT : value.typeCode();
            # no value, or null, which the type of an optional field accepts, is not one of its choices
            if (allowed_values && !allowed_values_creatable && exists value
                    && !(vtc == NT_NULL && (ftype.isOrNothingType() || ftype.getAcceptTypeHash()."null"))) {
                # only a number can differ from the value that was given
                auto check_value = value instanceof int || value instanceof number
                    ? DataProviderAllowedValueKeys::getCheckValue(orig, value,
                        DataProviderAllowedValueKeys::resolveNumberFormat(ftype, orig, value))
                    : value;
                if (!DataProviderAllowedValueKeys::contains(allowed_values_map, check_value)) {
                    throw "FIELD-VALUE-ERROR", sprintf("field %y does not accept value %s; allowed values: %s",
                        getName(),
                        AbstractDataProviderType::formatConstraintValue(check_value != value ? orig : value),
                        AbstractDataProviderType::formatConstraintValue(map $1.value, allowed_values));
                }
            }
            if (element_allowed_values_map) {
                *AbstractDataProviderType etype = ftype.getElementType();
                int otc = Qore::type(orig) == Type::Object ? NT_OBJECT : orig.typeCode();
                bool pair_list = otc == NT_LIST && vtc == NT_LIST
                    && orig.size() == value.size();
                bool pair_scalar = otc != NT_LIST && vtc == NT_LIST && value.size() == 1;
                foreach auto v in (value) {
                    bool paired = pair_list || pair_scalar;
                    auto orig_elem = pair_list ? orig[$#] : (pair_scalar ? orig : v);
                    *string elem_fmt = (paired && etype)
                        ? DataProviderAllowedValueKeys::resolveNumberFormat(etype, orig_elem, v)
                        : NOTHING;
                    auto check_elem = paired
                        ? DataProviderAllowedValueKeys::getCheckValue(orig_elem, v, elem_fmt)
                        : v;
                    if (!DataProviderAllowedValueKeys::contains(element_allowed_values_map, check_elem)) {
                        throw "FIELD-VALUE-ERROR", sprintf("field %y does not accept value %s; allowed "
                            "values for elements: %s", getName(),
                            AbstractDataProviderType::formatConstraintValue(
                                (paired && check_elem != v) ? orig_elem : v),
                            AbstractDataProviderType::formatConstraintValue(map $1.value, element_allowed_values));
                    }
                }
            } else if (element_allowed_values && !element_allowed_values_creatable) {
                list<auto> choices = map $1.value, element_allowed_values;
                foreach auto v in (value) {
                    if (!inlist(v, choices)) {
                        throw "FIELD-VALUE-ERROR", sprintf("field %y does not accept value %s; allowed "
                            "values for elements: %s", getName(),
                            AbstractDataProviderType::formatConstraintValue(v),
                            AbstractDataProviderType::formatConstraintValue(choices));
                    }
                }
            }
            return value;
        } catch (hash<ExceptionInfo> ex) {
            rethrow ex.err, sprintf("%s (while setting field %y)", ex.desc, getName()), ex.arg;
        }
    }

    #! returns information about the field as an input field
    /** the \c default_value and \c example_value keys are not returned, and the \c type key returns only input
        information
    */
    hash<DataFieldInfo> getInputInfo() {
        on_error rethrow $1.err, Priv::get_read_error_desc($1, "field", getType().getName(), getName());
        return <DataFieldInfo>{
            "name": getName(),
            "display_name": getDisplayName(),
            "short_desc": getShortDescription(),
            "desc": getDescription(),
            "type": getType().getInfo(),
            # a field in a type graph description has no unique key, so the description is always the same
            "unique_key": tgraph ? "" : get_object_unique_hash(self),
            "attr": attr.hasKey(Priv::OptionalMember) ? Priv::get_described_attributes(attr) : attr,
        };
    }

    #! returns information about the field
    hash<DataFieldInfo> getInfo() {
        on_error rethrow $1.err, Priv::get_read_error_desc($1, "field", getType().getName(), getName());
        return getLocalInfo() + <DataFieldInfo>{
            "type": getType().getInfo(),
        };
    }

    #! Returns information about the field without calling AbstractDataProviderType::getInfo() on the type
    hash<DataFieldInfo> getLocalInfo() {
        on_error rethrow $1.err, Priv::get_read_error_desc($1, "field", getType().getName(), getName());
        return <DataFieldInfo>{
            "name": getName(),
            "display_name": getDisplayName(),
            "short_desc": getShortDescription(),
            "desc": getDescription(),
            "default_value": getDefaultValue(),
            "example_value": getExampleValue(),
            "remote_default_value": remote_default_value,
            "allowed_values": allowed_values,
            "allowed_values_creatable": allowed_values_creatable ?? False,
            "element_allowed_values": element_allowed_values,
            "element_allowed_values_creatable": element_allowed_values_creatable ?? False,
            # a field in a type graph description has no unique key, so the description is always the same
            "unique_key": tgraph ? "" : get_object_unique_hash(self),
            "attr": attr.hasKey(Priv::OptionalMember) ? Priv::get_described_attributes(attr) : attr,
        };
    }

    #! Returns only static presentation metadata without resolving dynamic type, default, or example callbacks
    /** Catalog extraction must be deterministic and connection-free. Unlike @ref getLocalInfo(), this method does
        not call @ref getType(), @ref getDefaultValue() or @ref getExampleValue(), nor any other method that a subclass
        can declare.

        @return static name, descriptive fields, declared allowed-value metadata, and the description in plain words
        of the values that the field's validation pattern accepts if its \c validation_regex_desc attribute has one
        (see @ref DataProvider::ActionOptionBaseInfo::validation_regex_desc "validation_regex_desc")

        @since DataProvider 3.8
        @since DataProvider 3.11 the description of the field's validation pattern is included
    */
    hash<auto> getPresentationInfo() {
        hash<auto> rv = {
            "name": getName(),
            "display_name": getDisplayName(),
            "short_desc": getShortDescription(),
            "desc": getDescription(),
            "allowed_values": allowed_values,
            "element_allowed_values": element_allowed_values,
        };
        # attributes are free-form; only a non-empty string is a description
        auto validation_regex_desc = getAttributes().validation_regex_desc;
        if (validation_regex_desc.typeCode() == NT_STRING && validation_regex_desc.val()) {
            rv.validation_regex_desc = validation_regex_desc;
        }
        return rv;
    }

    #! Returns the statically declared type without resolving a context-dependent dynamic type
    /** The default implementation is identical to @ref getType(). Fields supporting dynamic types must override
        this method to return their fallback declaration without executing producer callbacks.

        @return the field's statically declared fallback type

        @since DataProvider 3.8
    */
    AbstractDataProviderType getDeclaredType() {
        return getType();
    }

    #! returns information about the field
    hash<DataFieldInfo> getConfigInfo() {
        on_error rethrow $1.err, Priv::get_read_error_desc($1, "field", getType().getName(), getName());
        return getLocalInfo() + <DataFieldInfo>{
            "type": getType().getConfigInfo(),
        };
    }

    #! returns a field with a "soft" type equivalent to the current type
    /** The base class method returns the same field; this method must be overridden in child classes to return a
        field with a usable "soft" type

        @return a field with a "soft" type equivalent to the current type
    */
    AbstractDataField getSoftType() {
        return self;
    }

    #! returns a field with an "or nothing" type equivalent to the current type
    /** The base class method returns the same field; this method must be overridden in child classes to return a
        field with a usable "or nothing" type

        @return a field with an "or nothing" type equivalent to the current type
    */
    AbstractDataField getOrNothingType() {
        return self;
    }

    #! Returns a mandatory (i.e. not "or nothing") field equivalent to the current field
    /** The base class method returns the same type; this method must be overridden in child classes to return a
        usable mandatory field

        @return a mandatory (i.e. not "or nothing") field equivalent to the current field

        @since DataProvider 3.0
    */
    AbstractDataField getMandatoryType() {
        return self;
    }

    #! Returns a copy of this field published under a different name
    /** The base class method throws an exception; it must be overridden in child classes that can carry a
        name independent of their source.

        A field is often shared — schema-derived fields in particular are cached and handed out to every
        caller — so renaming returns a copy and never modifies the field it was called on.

        @param new_name the name for the returned field
        @param new_display_name the display name for the returned field; if not present, the display name is
        re-derived from \a new_name when the current display name was itself derived from the current name,
        and is otherwise preserved

        @return a copy of this field with the new name

        @throw FIELD-RENAME-ERROR this field type does not support renaming

        @since DataProvider 3.8
    */
    AbstractDataField getRenamedField(string new_name, *string new_display_name) {
        throw "FIELD-RENAME-ERROR", sprintf("field %y of class %y cannot be renamed to %y; class %y does not "
            "implement getRenamedField()", getName(), self.className(), new_name, self.className());
    }

    #! Returns the display name of the field
    string getDisplayName() {
        return AbstractDataField::getDisplayName(getName());
    }

    #! Returns the short description, if any
    *string getShortDescription() {
        return AbstractDataField::getShortDescription(getDescription());
    }

    #! Returns custom attributes set on the field
    *hash<auto> getAttributes() {
        return attr;
    }

    #! Sets custom attributes
    /** @throw SANDBOX-REGISTRATION-ERROR the field is a shared object (held by a type that a registry such as the
        process-wide type cache publishes), and the value that it would hold reaches an object that is not frozen; the
        field is not changed (DataProvider 3.28, qore#8992)
    */
    AbstractDataField setAttributes(hash<auto> attr) {
        checkChange();
        checkSharedValue(attr);
        self.attr += attr;
        return self;
    }

    #! Replaces all custom attributes
    /** @throw SANDBOX-REGISTRATION-ERROR the field is a shared object (held by a type that a registry such as the
        process-wide type cache publishes), and the value that it would hold reaches an object that is not frozen; the
        field is not changed (DataProvider 3.28, qore#8992)
    */
    replaceAttributes(*hash<auto> attr) {
        checkChange();
        checkSharedValue(attr);
        remove self.attr;
        if (attr) {
            self.attr += attr;
        }
    }

    #! Returns any example value for the field, otherwise return example data from the type
    /** @param emap a hash to ensure that examples are only produced once
        @param fname any field context for the value

        @return if a default value exists, it is returned first, then the first allowed value, if any, then a list with
        the first element value for a list field, then the example value for the type, if any; if the values are no
        lists and are limited to the element values, the first of up to @ref MaxExampleChoices element values that the
        field accepts is returned instead, if any; an example value that the field does not accept is never returned

        @since DataProvider 3.0
    */
    auto getExampleValue(*hash<string, bool> emap, *string fname) {
        auto rv = getDefaultValue();
        if (exists rv) {
            return rv;
        }
        # a generated example ignores the field's allowed values, so it would not be accepted by the field
        if (allowed_values) {
            return allowed_values[0].value;
        }
        # a field without a type also takes a list
        if (element_allowed_values && (isList() || !getType().hasType())) {
            return (element_allowed_values[0].value,);
        }
        # the field also compares a value that is no list with the element values, so it can refuse the type's example
        if (element_allowed_values && !element_allowed_values_creatable) {
            foreach hash<AllowedValueInfo> choice in (element_allowed_values) {
                # the text of each error has all the element values
                if ($# == MaxExampleChoices) {
                    break;
                }
                try {
                    return acceptsValue(choice.value);
                } catch (hash<ExceptionInfo> ex) {
                    # the next one can be accepted
                }
            }
            return;
        }
        return getType().getExampleValue(emap, getDisplayName());
    }

    #! Converts a long description into a short description
    /** Takes the first sentence of the long description, renders any markdown code spans as plain text, and
        caps the result at @ref ShortDescriptionMaxLength characters, cutting on a word boundary and marking
        the elision with @ref ShortDescriptionEllipsis.

        @param desc the long description, which may carry markdown
        @param maxlen the length to cap the result at; defaults to @ref ShortDescriptionMaxLength, and
        \c 0 or a negative value means no cap at all

        @return the short description in plain text, or @ref nothing if \a desc is @ref nothing

        @note The cap applies by default.  A short description is a one-line summary, and a long
        description's first sentence is very often longer than a line - most of an API's own parameter
        documentation is - so leaving it uncapped produced summaries no user interface could show.
    */
    static *string getShortDescription(*string desc, *int maxlen = ShortDescriptionMaxLength) {
        if (!exists desc) {
            return;
        }
        # convert backquotes to single quotes
        desc =~ s/`/'/g;

        # a short description is plain text, so markdown emphasis is rendered away rather than shown:
        # GitLab marks a deprecated argument as "_(Deprecated)_ Disable email notifications".  Only
        # emphasis is matched - an underscore inside a word belongs to an identifier such as
        # "shipping_option_code" and is left exactly as it is
        desc =~ s/\*\*([^*]+)\*\*/$1/g;
        desc =~ s/(^|[[:space:]])_([^_]+)_(?=[[:space:][:punct:]]|$)/$1$2/g;

        # Most field descriptions contain no quotes. Only scan character by character when a
        # quoted span could hide punctuation, after backquotes have been converted above.
        string masked = desc =~ /['"]/ ? AbstractDataField::maskQuotedSpans(desc) : desc;

        # end after the first sentence or newline, if any
        int end = AbstractDataField::findSentenceEnd(masked);
        if (end >= 0) {
            splice desc, end;
        }
        trim desc;

        if (maxlen > 0 && char_width(desc) > maxlen) {
            desc = AbstractDataField::truncateShortDescription(desc,
                maxlen);
        }

        return desc;
    }

    #! Masks quoted spans for sentence detection while preserving character offsets
    private static string maskQuotedSpans(string desc) {
        # Mask complete quoted spans without changing character offsets. Replacing their contents with
        # numbered markers can alter ordinary words (a quoted "k" also occurs in "tokens"), and quoted
        # digits can overwrite the markers themselves. Keep the original text for the final slice.
        string masked = "";
        int offset = 0;
        int newline = desc.find("\n");
        int limit = newline >= 0 ? newline : desc.length();
        for (int i = 0; i < limit; ++i) {
            string quote = desc.substr(i, 1);
            if (quote != "'" && quote != "\"") {
                continue;
            }
            if (quote == "'" && i && desc.substr(i - 1, 1) =~ /[[:alnum:]]/) {
                continue;
            }
            int close = desc.find(quote, i + 1);
            if (close < 0 || close >= limit) {
                continue;
            }
            string span = desc.substr(i, close - i + 1);
            span =~ s/./ /g;
            masked += desc.substr(offset, i - offset) + span;
            offset = close + 1;
            i = close;
        }
        return masked + desc.substr(offset);
    }

    #! Truncates plain presentation text on a safe display boundary
    /** The result is measured in terminal display columns rather than code
        points, so wide scripts obey the same visual limit as Latin text.
        Balanced brace, bracket, parenthesis, and quoted groups are atomic:
        a placeholder such as <tt>{name}</tt> is either present in full or
        omitted in full.

        @param desc plain presentation text
        @param max_width maximum display width including the ellipsis

        @return the safely truncated presentation text
    */
    private static string truncateShortDescription(string desc,
            int max_width) {
        int content_width = max_width
            - char_width(ShortDescriptionEllipsis);
        if (content_width <= 0) {
            return ShortDescriptionEllipsis;
        }

        int pos = 0;
        int width = 0;
        int safe_pos = 0;
        int word_boundary = -1;
        list<string> closers = ();
        while (pos < desc.length()) {
            string ch = desc.substr(pos, 1);
            int ch_width = char_width(ch);
            if (width + ch_width > content_width) {
                break;
            }

            string closer = closers ? closers[-1] : "";
            if (closer.val() && ch == closer) {
                splice closers, closers.size() - 1;
            } else if (closer != "'" && closer != "\"") {
                switch (ch) {
                    case "{":
                        closers += "}";
                        break;
                    case "[":
                        closers += "]";
                        break;
                    case "(":
                        closers += ")";
                        break;
                    case "'":
                    case "\"": {
                        string previous = pos
                            ? desc.substr(pos - 1, 1) : "";
                        if (!previous.val()
                                || previous =~ /[[:space:][:punct:]]/) {
                            closers += ch;
                        }
                        break;
                    }
                }
            }

            width += ch_width;
            ++pos;
            if (!closers) {
                safe_pos = pos;
                if (ch =~ /[[:space:]]/) {
                    word_boundary = pos - 1;
                }
            }
        }

        int cut_pos = word_boundary > 0 ? word_boundary : safe_pos;
        string cut = desc.substr(0, cut_pos);
        trim cut;
        return cut.val() ? cut + ShortDescriptionEllipsis
            : ShortDescriptionEllipsis;
    }

    #! Returns the offset of the end of the first sentence, or -1 where the text is a single sentence
    /** A newline or a semicolon always ends one.  A full stop ends one only where it is really sentence
        punctuation: one that is not followed by whitespace is a decimal point, a domain name or a file
        extension, and one that ends a @ref SentenceAbbreviations "known abbreviation" is not a sentence end
        either.

        @param desc the description to scan

        @return the offset of the terminator, or \c -1 where there is none

        @since DataProvider 3.6
    */
    private static int findSentenceEnd(string desc) {
        int rv = -1;
        foreach string t in (("\n", ";")) {
            int p = desc.find(t);
            if (p >= 0 && (rv < 0 || p < rv)) {
                rv = p;
            }
        }
        int pos = 0;
        while (True) {
            int dot = desc.find(".", pos);
            if (dot < 0 || (rv >= 0 && dot > rv)) {
                break;
            }
            string next = desc.substr(dot + 1, 1);
            if ((next.val() && next !~ /^[[:space:]]/) || AbstractDataField::endsAbbreviation(desc, dot)) {
                pos = dot + 1;
                continue;
            }
            if (rv < 0 || dot < rv) {
                rv = dot;
            }
            break;
        }
        return rv;
    }

    #! Returns @ref True if the full stop at the given offset ends a known abbreviation
    /** @param desc the description
        @param dot the offset of the full stop

        @see @ref SentenceAbbreviations

        @since DataProvider 3.6
    */
    private static bool endsAbbreviation(string desc, int dot) {
        foreach string a in (SentenceAbbreviations) {
            int start = dot + 1 - a.length();
            if (start < 0 || desc.substr(start, a.length()).lwr() != a.lwr()) {
                continue;
            }
            # the abbreviation has to be a word of its own: without this, "st." matches the end of
            # "request." and every sentence ending in one of those words stops being a sentence
            if (start > 0 && desc.substr(start - 1, 1) =~ /[[:alnum:]]/) {
                continue;
            }
            return True;
        }
        return False;
    }

    #! Converts a technical name into a display name
    /** Word breaks are taken from dashes, underscores, dots, spaces, and case transitions, and the display name
        is a label in sentence case: its first word is capitalized and the others are written in lower case;
        acronyms are preserved (ex: \c "getUserURL" -> \c "Get user URL", \c "createTPSReports" ->
        \c "Create TPS reports")

        Words in all upper case are case-folded to an initial capital followed by lower case, so that technical
        names in upper case produce readable display names (ex: \c "PAYMENT-DISPUTE-28" ->
        \c "Payment dispute 28"); acronyms are excluded from case folding and are recognized as follows, in
        order of precedence:
        - words classified explicitly with the \c extra_acronyms argument
        - words listed in @ref Acronyms (ex: \c "HTTP_SERVER" -> \c "HTTP server")
        - words no longer than @ref AcronymMaxLength characters that are neither listed in @ref NonAcronyms
          nor in @ref FunctionWords (ex: \c "CUSTOMER_ID" -> \c "Customer ID", but \c "MAX_RETRIES" ->
          \c "Max retries" and \c "CREATED_AT" -> \c "Created at")

        Each resulting word is then rendered as follows, in order of precedence:
        - a word classified explicitly with the \c extra_acronyms argument keeps the case it was given by
          the rules above
        - a word listed in @ref FunctionWords is written in lower case unless it begins the display name
          (ex: \c "wait_for_active_shards" -> \c "Wait for active shards")
        - a word listed in @ref WordRenderings is written in its canonical form, whatever case it is written
          in in the technical name, so that lower-case, upper-case, and camel-case technical names all
          produce the same display name (ex: \c "api_key", \c "API_KEY", and \c "apiKey" all yield
          \c "API key", and \c "saas_provider" yields \c "SaaS provider")
        - the first word has its initial letter capitalized and the rest of the word left unchanged; any other
          word is written in lower case unless it keeps a capital after its first letter, so that acronyms
          preserved by the case-folding rules above keep their case (ex: \c "TPS", \c "URLs")

        Words in caseless scripts (ex: Chinese, Japanese, Korean, Arabic, Hebrew, Thai, Devanagari) are
        always left unchanged

        Consecutive word separators produce a single word break, and a name consisting only of separators
        has no words and therefore no display name

        @param name the technical name to convert
        @param extra_acronyms optional explicit acronym classification for domain- or language-specific words;
        keys must be in upper case, a @ref True "True" value marks the word as an acronym to be preserved, and
        a @ref False "False" value marks it as an ordinary word to be case-folded

        @param locale optional BCP 47 language whose capitalization convention and case mappings are
        applied; without it the display name is rendered in English.  A language whose title convention is
        title case (English) still renders a label in sentence case, as labels are not titles.  Note that a
        provider's presentation source locale, not the locale of whoever is reading, is the one that
        applies to metadata: readers are served translations from the presentation catalogs

        @return the display name corresponding to the technical name

        @note Without \a locale, case conversions use the locale-independent Unicode case mappings, with the
        exception that the final form of the Greek sigma is used at the end of a word; language-specific
        mappings (ex: the Turkish dotted and dotless \c i) are applied only when \a locale is given

        @note Without \a locale the English @ref FunctionWords and sentence case are applied whatever language
        the technical name is in; give \a locale to render with
        that language's own capitalization convention and function words.  The \c extra_acronyms argument
        overrides the classification of any word in either case

        @since DataProvider 3.6 words in upper case are case-folded, and case handling is Unicode-aware in all
        scripts

        @since DataProvider 3.8 words listed in @ref WordRenderings are written in their canonical form
        regardless of the case they are written in in the technical name, function words listed in
        @ref FunctionWords are no longer treated as acronyms and are written in lower case in the middle of a
        display name, and consecutive word separators produce a single word break

        @since DataProvider 3.8 \a locale renders the display name according to a language's own
        conventions

        @since DataProvider 3.13 a display name is in sentence case in English and without a locale, and a word
        written with a capital after its first letter keeps its case in sentence case
    */
    static string getDisplayName(string name, *hash<string, bool> extra_acronyms, *string locale) {
        # the capitalization convention and the function words are properties of the language, so they are
        # resolved once per call rather than per word; without a locale the English rules are used
        # a display name is a label, not a title: labels are written in sentence case, so a language whose
        # title convention is title case (English, and the default without a locale) renders a label in
        # sentence case; a language that preserves case (ex: Japanese) keeps its own convention
        string style = SentenceCaseStyle;
        *hash<string, bool> function_words;
        if (locale.val()) {
            style = I18n::get_capitalization_style(locale);
            if (style == TitleCaseStyle) {
                style = SentenceCaseStyle;
            }
            function_words = map {$1: True}, I18n::get_function_words(locale);
        }
        # convert dashes and underscores to spaces
        name =~ s/[-_]/ /g;
        # case-fold all upper-case words that are not acronyms; this must be done before word breaks are
        # detected below, as case transitions carry no information in an all upper-case word
        if (name =~ /\p{Lu}/) {
            name = AbstractDataField::foldUpperCaseWords(name, extra_acronyms, function_words, locale);
        } else if (name.val() && name !~ /[. ]/) {
            # Without upper-case letters or separators there is exactly one word. Still apply the
            # caller's acronym overrides, canonical spelling and locale rules.
            return AbstractDataField::renderWord(name, True, True, extra_acronyms, style, function_words, locale);
        }
        list<string> words = AbstractDataField::splitWords(name);
        list<string> rv = ();
        for (int i = 0, int e = words.size(); i < e; ++i) {
            rv += AbstractDataField::renderWord(words[i], !i, i == (e - 1), extra_acronyms, style,
                function_words, locale);
        }
        return rv.join(" ");
    }

    #! Splits a technical name into words on separators and case transitions
    /** @param name the technical name with dashes and underscores already converted to spaces and
        upper-case non-acronym words already case-folded

        @return the list of words in the name; empty words arising from consecutive separators are omitted

        @since DataProvider 3.8
    */
    private static list<string> splitWords(string name) {
        list<string> words = ();
        string word = "";
        for (int i = 0, int e = name.length(); i < e; ++i) {
            string c = name[i];
            # word separators must match those handled in foldUpperCaseWords()
            if (c == "." || c == " ") {
                if (word.val()) {
                    words += word;
                    word = "";
                }
                continue;
            }
            if (word.val() && i > 1 && c =~ /\p{Lu}/ && word =~ /\p{Ll}$/) {
                # an upper-case letter after a lower-case letter starts a new word
                # (ex: "getUser" -> "get" + "User")
                words += word;
                word = c;
                continue;
            }
            if (i > 1 && c =~ /\p{Ll}/ && word =~ /^\p{Lu}{2,}\p{Ll}$/) {
                # a run of upper-case letters followed by two lower-case letters breaks before the last
                # upper-case letter, which begins the following word (ex: "XMLHttp" -> "XML" + "Http");
                # a single trailing lower-case letter is a plural suffix instead (ex: "URLs")
                words += word.substr(0, word.length() - 2);
                word = word.substr(word.length() - 2);
            }
            word += c;
        }
        if (word.val()) {
            words += word;
        }
        return words;
    }

    #! Renders a single word of a display name in its conventional form
    /** @param word the word to render
        @param first @ref True "True" if the word begins the display name
        @param last @ref True "True" if the word ends the display name
        @param extra_acronyms optional explicit acronym classification as documented in @ref getDisplayName()
        @param style the capitalization convention of the language, one of @ref TitleCaseStyle,
        @ref SentenceCaseStyle or @ref PreserveCaseStyle
        @param function_words the function words of the language, or @ref nothing for @ref FunctionWords
        @param locale the language to case for, or @ref nothing for the locale-independent mappings

        @return the word in its canonical rendering if it has one, in lower case if it is a function word
        that the convention leaves in lower case, and otherwise capitalized as the convention requires

        @since DataProvider 3.8
    */
    private static string renderWord(string word, bool first, bool last, *hash<string, bool> extra_acronyms,
            string style, *hash<string, bool> function_words, *string locale) {
        string key = AbstractDataField::lowerCase(word, locale);
        # a language with no capitalization convention for display text (ex: Japanese) renders every word as
        # it is written; only the canonical vocabulary, which is spelling rather than case, still applies
        if (style == PreserveCaseStyle) {
            return WordRenderings{key} ?? word;
        }
        # an explicit classification by the caller takes precedence over all other rules; the word was
        # already preserved or case-folded accordingly when upper-case words were folded
        if (exists extra_acronyms{AbstractDataField::upperCase(word, locale)}) {
            return AbstractDataField::capitalizeWord(word, locale);
        }
        # function words are never acronyms; title case leaves them in lower case unless they begin or end
        # the display name, while sentence case capitalizes them only at the beginning
        if ((function_words ?? FunctionWords){key}) {
            return (first || (last && style == TitleCaseStyle))
                ? AbstractDataField::capitalizeWord(word, locale) : key;
        }
        # a canonical rendering applies regardless of the case the word is written in, so that lower-case
        # and upper-case technical names produce the same display name
        *string canonical = WordRenderings{key};
        if (exists canonical) {
            return canonical;
        }
        # sentence case capitalizes the first word of the display name only; a word that keeps a capital after its
        # first letter (an acronym preserved when upper-case words were folded, ex: "TPS", "URLs") keeps its case
        if (style == SentenceCaseStyle && !first) {
            return (word.length() > 1 && word.substr(1) =~ /\p{Lu}/) ? word : key;
        }
        return AbstractDataField::capitalizeWord(word, locale);
    }

    #! Capitalizes the initial letter of a word and leaves the rest of the word unchanged
    /** The remainder of the word is left as it is, so that acronyms preserved when upper-case words were
        case-folded keep their case (ex: \c "TPS" and \c "URLs")

        @param word the word to capitalize
        @param locale the language to case for, or @ref nothing for the locale-independent mapping

        @return the word with its initial letter capitalized

        @since DataProvider 3.8
    */
    private static string capitalizeWord(string word, *string locale) {
        if (!word.val()) {
            return word;
        }
        # note that I18n::capitalize() cannot be used here: it lower-cases the remainder of the word
        # (ex: "TPS" -> "Tps"), which would destroy the acronyms this function exists to preserve
        return AbstractDataField::upperCase(word[0], locale) + word.substr(1);
    }

    #! Converts a string to upper case, honoring the language when one was requested
    /** Qore's \c upr() and \c lwr() apply the locale-independent Unicode mappings.  Those are right nearly
        everywhere and wrong where a language cases a letter differently, most visibly in Turkish and Azeri,
        which case the dotted and dotless I as distinct letters.  Without a language the locale-independent
        mapping is used, so a caller that does not ask for one gets exactly the previous result.

        @param str the string to convert
        @param locale the BCP 47 language to case for, or @ref nothing for the locale-independent mapping

        @return the string in upper case

        @since DataProvider 3.8
    */
    private static string upperCase(string str, *string locale) {
        return locale.val() ? I18n::to_upper(str, locale) : str.upr();
    }

    #! Converts a string to lower case, honoring the language when one was requested
    /** @param str the string to convert
        @param locale the BCP 47 language to case for, or @ref nothing for the locale-independent mapping

        @return the string in lower case

        @see @ref upperCase() for why the language matters

        @since DataProvider 3.8
    */
    private static string lowerCase(string str, *string locale) {
        return locale.val() ? I18n::to_lower(str, locale) : str.lwr();
    }

    #! Case-folds all upper-case words in a technical name that are not acronyms
    /** @param name the technical name with dashes and underscores already converted to spaces
        @param extra_acronyms optional explicit acronym classification as documented in @ref getDisplayName()
        @param function_words the function words of the language, or @ref nothing for @ref FunctionWords
        @param locale the language to case for, or @ref nothing for the locale-independent mappings

        @return the name with all upper-case non-acronym words converted to an initial capital followed by
        lower case; all other characters are returned unchanged

        @since DataProvider 3.6
    */
    private static string foldUpperCaseWords(string name, *hash<string, bool> extra_acronyms,
            *hash<string, bool> function_words, *string locale) {
        string rv = "";
        string word = "";
        for (int i = 0, int e = name.length(); i < e; ++i) {
            string c = name[i];
            # word separators must match those handled in getDisplayName()
            if (c == " " || c == ".") {
                rv += AbstractDataField::foldUpperCaseWord(word, extra_acronyms, function_words, locale) + c;
                word = "";
                continue;
            }
            word += c;
        }
        return rv + AbstractDataField::foldUpperCaseWord(word, extra_acronyms, function_words, locale);
    }

    #! Case-folds a single word if it is in all upper case and is not an acronym
    /** @param word the word to case-fold
        @param extra_acronyms optional explicit acronym classification as documented in @ref getDisplayName()
        @param function_words the function words of the language, or @ref nothing for @ref FunctionWords
        @param locale the language to case for, or @ref nothing for the locale-independent mappings

        @return the word converted to an initial capital followed by lower case, if it is an all upper-case
        non-acronym word, otherwise the word unchanged

        @since DataProvider 3.6
    */
    private static string foldUpperCaseWord(string word, *hash<string, bool> extra_acronyms,
            *hash<string, bool> function_words, *string locale) {
        # words with no upper-case letter (ex: camelCase words, digits, and words in caseless scripts such as
        # Chinese, Japanese, Arabic, and Hebrew) and words with a lower-case letter that carries case
        # information are left unchanged
        if (word !~ /\p{Lu}/ || AbstractDataField::hasCasedLowerCase(word)) {
            return word;
        }
        # an explicit classification by the caller takes precedence over all other rules
        *bool acronym = extra_acronyms{word};
        if (!exists acronym) {
            # short words and well-known acronyms are assumed to be acronyms and are left unchanged
            acronym = (word.length() <= AcronymMaxLength && !NonAcronyms{word}
                && !(function_words ?? FunctionWords){AbstractDataField::lowerCase(word, locale)})
                || Acronyms{word};
        }
        if (acronym) {
            return word;
        }
        # the first upper-case letter keeps its case; all other letters are converted to lower case
        string rv = "";
        bool first = True;
        for (int i = 0, int e = word.length(); i < e; ++i) {
            string c = word[i];
            if (first && c =~ /\p{Lu}/) {
                first = False;
                rv += c;
                continue;
            }
            rv += AbstractDataField::lowerCase(c, locale);
        }
        # Unicode case mappings always produce the medial form of the Greek sigma; use the final form at the
        # end of the word
        rv =~ s/σ$/ς/;
        return rv;
    }

    #! Returns @ref True "True" if a word contains a lower-case letter that carries case information
    /** A lower-case letter says something about the case a word was written in only if it has a
        single-character upper-case form.  Letters that upper-case to a sequence (ex: the German sharp s,
        \c "ß" -> \c "SS", and the typographic ligatures) or that have no upper-case form at all are the only
        form they have, so a word in upper case that contains one (ex: \c "STRAßE", produced by upper-casing
        \c "Straße") is still a word in upper case and must be case-folded like any other

        @param word the word to inspect

        @return @ref True "True" if the word contains a lower-case letter with a single-character upper-case
        form, @ref False "False" otherwise

        @since DataProvider 3.8
    */
    private static bool hasCasedLowerCase(string word) {
        # almost all words in upper case have no lower-case letter at all; check that first
        if (word !~ /\p{Ll}/) {
            return False;
        }
        for (int i = 0, int e = word.length(); i < e; ++i) {
            string c = word[i];
            if (c !~ /\p{Ll}/) {
                continue;
            }
            string upper = c.upr();
            if (upper.length() == c.length() && upper != c) {
                return True;
            }
        }
        return False;
    }

    #! Converts a display name into a technical name
    /** @param display_name the display name to convert

        @return the technical name corresponding to the display name

        @since DataProvider 3.6 display names in all scripts are converted to lower case; previously only
        Latin-script display names were converted
    */
    static string getNameFromDisplayName(string display_name) {
        # convert the name to all lower case
        string name = display_name.lwr();
        # convert spaces to dashes
        name =~ s/\s+/-/g;
        # remove all punctuation and special characters
        name =~ s/[!@#\$%\^&*\(\)_=\+\{\}\[\]|\\;':",\.\/<>\?`~]//g;
        return name;
    }

    #! returns the name of the field
    abstract string getName();

    #! returns the description, if any
    abstract *string getDescription();

    #! returns the type of the field
    abstract AbstractDataProviderType getType();
}
}

# Private namespace
namespace Priv {
#! The attribute that the description of a type gives a mandatory field that can be missing in a value
/** See @ref DataProvider::DataFieldInfo::attr "DataFieldInfo::attr"
*/
const string OptionalMember = "qore_optional_member";

#! Returns the attributes of a field without the one that only the description of a type gives
/** @return the attributes, or @ref nothing if there are no others
*/
*hash<auto> sub get_described_attributes(hash<auto> attr) {
    hash<auto> rv = attr - OptionalMember;
    return rv ? rv : NOTHING;
}

#! Returns the attributes that the description of a type gives a mandatory field that can be missing in a value
hash<auto> sub get_optional_member_attributes(*hash<auto> attr) {
    hash<auto> rv = attr ?? {};
    rv{OptionalMember} = True;
    return rv;
}

# allowed values are kept as a set of hash keys, which cannot contain a NUL character
class DataProviderAllowedValueKeys {
    # refuses a choice that is a string with a NUL character, which cannot be a key of the set
    static check(list<hash<AllowedValueInfo>> choices) {
        foreach hash<AllowedValueInfo> choice in (choices) {
            if (choice.value.typeCode() == NT_STRING && choice.value.contains(chr(0))) {
                throw "TYPE-VALUE-ERROR", sprintf("allowed value \"%s\" contains a NUL character",
                    replace(choice.value, chr(0), "\\x00"));
            }
        }
    }

    #! Converts a choice value without introducing binary-double noise when widening float to number
    static auto acceptChoiceValue(AbstractDataProviderType type, auto value) {
        auto rv = type.acceptsValue(value);
        if (value.typeCode() == NT_FLOAT && !value.nanp() && !value.infp() && rv.typeCode() == NT_NUMBER) {
            return type.acceptsValue(number(value.toStringRoundTrip()));
        }
        return rv;
    }

    private {
        const PosInf = number("@inf@");
        const NegInf = number("-@inf@");
        const NotANumber = number("@nan@");
    }

    # Resolves number.format from a direct type or the matched alternative of a (possibly nested) union
    # when a string input was converted to an integer
    static *string resolveNumberFormat(AbstractDataProviderType type, auto orig, auto value, int depth = 0) {
        *string fmt = type.getOptionValue("number.format");
        if (fmt.val()) {
            return fmt;
        }
        if (depth >= 32
                || Qore::type(orig) == Type::Object || orig.typeCode() != NT_STRING
                || Qore::type(value) == Type::Object || value.typeCode() != NT_INT
                || !(type instanceof QoreUnionDataType)) {
            return NOTHING;
        }
        foreach AbstractDataProviderType alt in (cast<QoreUnionDataType>(type).getUnionTypes()) {
            try {
                auto rv = alt.acceptsValue(orig);
                if (Qore::type(rv) != Type::Object && rv.typeCode() == NT_INT && rv === value) {
                    return resolveNumberFormat(alt, orig, value, depth + 1);
                }
            } catch (hash<ExceptionInfo> ex) {
                if ((Priv::check_budget && Priv::check_budget.isUsedUp())
                        || AbstractDataProviderType::isAlternativeCheckFailure(ex.err)) {
                    rethrow;
                }
                continue;
            }
        }
        return NOTHING;
    }

    # Single canonical check for float->number widening and outside-int64 inputs (plain/formatted strings,
    # floats, numbers, NaN, and +/-Inf) across all enum, allowed-value, and numeric-bound constraints
    static auto getCheckValue(auto orig, auto value, *string number_format) {
        int otc = Qore::type(orig) == Type::Object ? NT_OBJECT : orig.typeCode();
        int vtc = Qore::type(value) == Type::Object ? NT_OBJECT : value.typeCode();
        if (otc == NT_FLOAT && vtc == NT_NUMBER) {
            return orig;
        }
        if (vtc == NT_INT) {
            # NaN, INF, and signed int64 overflow map to non-finite numbers preserving sign so every
            # constraint (enum, allowed_values, minimum/maximum/exclusive_*, multiple_of) rejects them
            if (otc == NT_FLOAT) {
                if (orig.nanp()) {
                    return NotANumber;
                }
                if (orig.infp()) {
                    return orig < 0 ? NegInf : PosInf;
                }
                # Exact IEEE-754 double bounds: -2^63 (-9223372036854775808.0) is exact and INSIDE int64;
                # +2^63 (9223372036854775808.0) is exact and strictly above MAXINT (2^63 - 1).
                if (orig < -9223372036854775808.0) {
                    return NegInf;
                }
                if (orig >= 9223372036854775808.0) {
                    return PosInf;
                }
            } else if (otc == NT_NUMBER) {
                if (orig.nanp()) {
                    return NotANumber;
                }
                if (orig.infp()) {
                    return orig < 0n ? NegInf : PosInf;
                }
                if (orig < -9223372036854775808n) {
                    return NegInf;
                }
                if (orig > 9223372036854775807n) {
                    return PosInf;
                }
            } else if (otc == NT_STRING) {
                if (number_format.val()) {
                    try {
                        number n = parse_number(orig, number_format);
                        if (n.nanp()) {
                            return NotANumber;
                        }
                        if (n.infp()) {
                            return n < 0n ? NegInf : PosInf;
                        }
                        if (n < -9223372036854775808n) {
                            return NegInf;
                        }
                        if (n > 9223372036854775807n) {
                            return PosInf;
                        }
                    } catch () {
                        return orig =~ /^\s*-/ ? NegInf : PosInf;
                    }
                } else {
                    string trimmed = trim(orig);
                    if (trimmed.val()) {
                        if (trimmed =~ /^[+-]?0*[1-9][0-9]{19,}\z/) {
                            return trimmed[0] == "-" ? NegInf : PosInf;
                        }
                        if (trimmed =~ /^[+-]?(?:[0-9]+(?:\.[0-9]*)?|\.[0-9]+)(?:[eE][+-]?[0-9]+)?\z/) {
                            try {
                                number n = number(trimmed);
                                if (n.nanp()) {
                                    return NotANumber;
                                }
                                if (n.infp()) {
                                    return n < 0n ? NegInf : PosInf;
                                }
                                if (n < -9223372036854775808n) {
                                    return NegInf;
                                }
                                if (n > 9223372036854775807n) {
                                    return PosInf;
                                }
                            } catch () {
                                return trimmed[0] == "-" ? NegInf : PosInf;
                            }
                        }
                    }
                }
            }
        }
        return value;
    }

    # builds a lookup set keyed by canonical scalar keys
    static hash<string, bool> buildMap(list<hash<AllowedValueInfo>> choices) {
        hash<string, bool> rv = {};
        foreach hash<AllowedValueInfo> choice in (choices) {
            if (exists (*string k = AbstractDataProviderType::getEnumValueKey(choice.value))) {
                rv{k} = True;
            }
        }
        return rv;
    }

    # returns True if the value is in the set; a string with a NUL character is in none
    static bool contains(*hash<string, bool> set, auto value) {
        if (value.typeCode() == NT_STRING && value.contains(chr(0))) {
            return False;
        }
        *string k = AbstractDataProviderType::getEnumValueKey(value);
        return exists k ? (set{k} ?? False) : False;
    }
}
}
