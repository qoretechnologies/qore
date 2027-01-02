# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file DataProviderPresentation.qc language-independent data-provider presentation localization

/* DataProviderPresentation.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace DataProvider {

#! Stable presentation identity and native-catalog utilities
/** Presentation message ids are derived only from exact technical identifiers.  They never depend on an English
    label, tokenization, case folding, or natural-language matching.

    @since %DataProvider 3.7
*/
public class DataProviderPresentation {
    public {
        const CatalogDomainPrefix = "data-provider.";
        const UnknownLocale = "und";
        const RootLocale = "root";
        #! Maximum size of one provider catalog file, in bytes
        /** Large static API schemas can exceed the native i18n loader's general-purpose 16 MiB default.
            Provider extraction, validation, and projection share this bounded 64 MiB limit.
            @since %DataProvider 3.11
        */
        const MaxCatalogFileBytes = 64 * 1024 * 1024;
        #! Translation locales required for the standard provider catalog set
        /** This policy is shared by Qore and independently released provider
            modules so their CI checks cannot silently diverge. Locale tags are
            canonical BCP 47 identities; they never encode language-specific
            matching or fallback behavior.

            @since %DataProvider 3.7
        */
        const StandardTranslationLocales = ("cs", "de", "es", "fr", "it",
            "ja", "ko", "pl", "sk", "uk", "zh-Hant", "zh-TW");

        #! The members of provider presentation records whose text is translated
        /** These are the producer-owned texts that a user interface shows to a person: the label
            (\c display_name), the short and the long description (\c short_desc and \c desc), and the description in
            plain words of the values that a validation pattern accepts (\c validation_regex_desc of an option or of
            a field).  Each is extracted to the source catalogs by @ref buildSourceCatalogs(), has a message ID
            built from the exact technical identity of its record and the member name, and is projected for a
            requested locale by @ref DataProvider::DataProviderPresentationCatalog "DataProviderPresentationCatalog".
            A member that a record does not have is ignored.

            Other members, such as a validation pattern itself or an example value, are technical values and are
            never translated.

            @since %DataProvider 3.11
        */
        const PresentationFields = ("display_name", "short_desc", "desc", "validation_regex_desc");

        #! The members of the messages of an action option that are presentation text
        /** A message (@ref Util::UiMessageInfo "UiMessageInfo") is translated if it has a \c presentation_id; see
            @ref optionUiMessageId()

            @since %DataProvider 3.76
        */
        const UiMessagePresentationFields = ("title", "content");

        #! The documentation (Doxygen) commands that are not allowed in presentation texts
        /** A presentation text is shown as plain text or Markdown by a user interface, which shows a documentation
            command such as <tt>\@ref Class "Class"</tt> verbatim.  @ref findDocumentationMarkup() finds these
            commands, written with \c \@ or with a backslash, in a text.

            @since %DataProvider 3.13
        */
        const DocumentationMarkupCommands = ("ref", "see", "sa", "a", "c", "p", "b", "e", "em", "arg", "li",
            "code", "endcode", "verbatim", "endverbatim", "htmlonly", "endhtmlonly", "note", "since", "deprecated",
            "param", "return", "returns", "retval", "throw", "throws", "exception", "link", "endlink", "brief",
            "details", "par", "parblock", "endparblock", "warning", "remark", "remarks", "pre", "post", "todo",
            "attention", "anchor", "copydoc", "internal", "section", "subsection", "image");
    }

    private {
        #! A documentation command: not after a word, and followed by a space or the end (or \c \@code by a brace)
        const DocumentationMarkupPattern = "(?<![\\w@\\\\])([@\\\\](?:" + DocumentationMarkupCommands.join("|")
            + ")(?=\\s|$)|@code(?=\\{))";
    }

    #! Returns the first documentation command in a presentation text, if any
    /** The texts of the provider presentation (labels and descriptions; see @ref PresentationFields) are shown to a
        person as plain text or Markdown, so they must not contain the commands of the documentation of the source
        (see @ref DocumentationMarkupCommands), which would be shown verbatim; ex: write
        <tt>"the `FileDataType` structure"</tt>, not <tt>"the \@ref DataProvider::FileDataType "FileDataType"
        structure"</tt>.

        A command is found when it is written with \c \@ or with a backslash after a space, a punctuation character
        or the start of the text and is followed by a space or the end of the text (\c \@code also by a brace, as in
        <tt>\@code{.py}</tt>), as a documentation command is written.  So an e-mail address
        (<tt>"user\@example.com"</tt>), a field reference (<tt>"exists \@a.b"</tt>, <tt>"\@b[0]"</tt>), a name such
        as <tt>"\@type"</tt>, an escape such as <tt>"\\n"</tt> and a regular expression such as
        <tt>"\\p{L}"</tt> are not commands.  Text in a Markdown code span (between backquotes) is literal and is
        not searched.

        @param text the presentation text

        @return the first documentation command found in the text, ex: <tt>"\@ref"</tt>, or @ref nothing if there is
        none

        @since %DataProvider 3.13
    */
    static *string findDocumentationMarkup(string text) {
        # Markdown code spans are literal text
        text =~ s/`[^`]*`/ /g;
        return regex_extract(text, DocumentationMarkupPattern)[0];
    }

    #! Returns the default catalog domain for an exact app identifier
    /** The UTF-8 app identifier is base64url encoded so all scripts have a reversible, path-safe representation.  A
        SHA-256 digest is used only when the encoded domain would exceed the native catalog domain bound.

        @param app exact technical app identifier
        @return native i18n catalog domain

        @throw DATA-PROVIDER-PRESENTATION-ERROR if \a app is empty
    */
    static string defaultCatalogDomain(string app) {
        string segment = identitySegment(app);
        string domain = CatalogDomainPrefix + segment;
        if (domain.size() <= 128) {
            return domain;
        }
        return CatalogDomainPrefix + digest("sha256",
            convert_encoding(app, "UTF-8")).toHex();
    }

    #! Resolves an app catalog domain
    /** @param app provider application metadata
        @return the explicit catalog domain, or a domain derived from the exact app identifier

        @throw DATA-PROVIDER-PRESENTATION-ERROR if no explicit domain exists and the app identity is empty
    */
    static string appCatalogDomain(hash<auto> app) {
        *string explicit = app.presentation_catalog_domain;
        return explicit.val() ? explicit : defaultCatalogDomain(app.name);
    }

    #! Resolves an action catalog domain, including an action-level override
    /** @param app provider application metadata
        @param action provider action metadata
        @return the action override, app domain, or a domain derived from the exact app identifier

        @throw DATA-PROVIDER-PRESENTATION-ERROR if no explicit domain exists and the app identity is empty
    */
    static string actionCatalogDomain(hash<auto> app, hash<auto> action) {
        *string explicit = action.presentation_catalog_domain;
        return explicit.val() ? explicit : appCatalogDomain(app);
    }

    #! Resolves the source-app identity used for action presentation message IDs
    /** This identity affects catalog lookup only.  The action's @c app member
        remains its exact executable application identity.

        @param app provider application metadata
        @param action provider action metadata
        @return the action-level source-app override, or the executable app
            identity

        @throw DATA-PROVIDER-PRESENTATION-ERROR if the selected identity is
            empty

        @par Example
        A remote projection of a locally owned action can retain executable
        app @c WarehouseRemote while using @c Warehouse action message IDs.

        @note Authorization, routing, and execution must use @c action.app;
            this value is presentation provenance only.
    */
    static string actionCatalogApp(hash<auto> app, hash<auto> action) {
        *string explicit = action.presentation_catalog_app;
        string catalog_app = explicit.val() ? explicit : app.name.toString();
        # Reuse the stable identity validation boundary without exposing an
        # encoded segment as part of this API.
        appMessageId(catalog_app, "display_name");
        return catalog_app;
    }

    #! Resolves the producer locale for an app without assuming a source language
    /** @param app provider application metadata
        @return canonical producer BCP 47 locale, or \c und when it is not declared

        @throw I18N-LOCALE-ERROR if a declared source locale is invalid
    */
    static string appSourceLocale(hash<auto> app) {
        return normalizeOptionalLocale(app.presentation_source_locale);
    }

    #! Resolves the producer locale for an action, including an action-level override
    /** @param app provider application metadata
        @param action provider action metadata
        @return canonical action or app producer locale, or \c und when neither is declared

        @throw I18N-LOCALE-ERROR if a declared source locale is invalid
    */
    static string actionSourceLocale(hash<auto> app, hash<auto> action) {
        *string explicit = action.presentation_source_locale;
        return explicit.val() ? normalizeOptionalLocale(explicit)
            : appSourceLocale(app);
    }

    #! Reports missing or invalid producer presentation locales
    /** This is the shared validation boundary used by source-catalog checks
        and runtime provider-index consumers.  Stable issue codes and exact
        technical identities let callers fail comprehensively without parsing
        localized exception prose.

        @param app provider application metadata
        @param actions registered action metadata for @p app
        @param include_app if @ref True "True", validate the app presentation
            as well as every action
        @return ordered issues containing @c scope, @c app, optional
            @c action, and stable @c reason; an empty list means that every
            requested presentation has a valid, non-@c und BCP-47 locale

        @par Example
        An English application with actions inheriting its declared @c en
        locale returns no issues.  An undeclared application and action return
        @c source_locale_required issues for both exact identities.

        @note This method never infers a locale from presentation text,
            identifiers, scripts, or cognates.
    */
    static list<hash<auto>> inspectSourceLocales(hash<auto> app,
            list<hash<auto>> actions, bool include_app = True) {
        list<hash<auto>> issues = ();
        if (include_app) {
            try {
                string locale = appSourceLocale(app);
                if (locale == UnknownLocale) {
                    issues += {
                        "scope": "app",
                        "app": app.name,
                        "reason": "source_locale_required",
                    };
                }
            } catch (hash<ExceptionInfo> ex) {
                issues += {
                    "scope": "app",
                    "app": app.name,
                    "reason": "invalid_source_locale",
                    "error": ex.err,
                    "detail": ex.desc,
                };
            }
        }

        foreach hash<auto> action in (actions) {
            try {
                string locale = actionSourceLocale(app, action);
                if (locale == UnknownLocale) {
                    issues += {
                        "scope": "action",
                        "app": app.name,
                        "action": action.action,
                        "reason": "source_locale_required",
                    };
                }
            } catch (hash<ExceptionInfo> ex) {
                issues += {
                    "scope": "action",
                    "app": app.name,
                    "action": action.action,
                    "reason": "invalid_source_locale",
                    "error": ex.err,
                    "detail": ex.desc,
                };
            }
        }
        return issues;
    }

    #! Returns a stable app presentation message id
    /** @param app exact technical app identifier
        @param field presentation field name; one of @ref PresentationFields
        @return stable symbolic message id

        @throw DATA-PROVIDER-PRESENTATION-ERROR if an identity is empty or \a field is unsupported
    */
    static string appMessageId(string app, string field) {
        checkPresentationField(field);
        return "app." + identitySegment(app) + "." + field;
    }

    #! Returns a stable action presentation message id
    /** @param app exact technical app identifier
        @param action exact technical action identifier
        @param field presentation field name; one of @ref PresentationFields
        @return stable symbolic message id

        @throw DATA-PROVIDER-PRESENTATION-ERROR if an identity is empty or \a field is unsupported
    */
    static string actionMessageId(string app, string action, string field) {
        checkPresentationField(field);
        return "app." + identitySegment(app) + ".action."
            + identitySegment(action) + "." + field;
    }

    #! Returns a stable action-option presentation message id
    /** @param app exact technical app identifier
        @param action exact technical action identifier
        @param option exact technical option identifier
        @param field presentation field name; one of @ref PresentationFields
        @return stable symbolic message id

        @throw DATA-PROVIDER-PRESENTATION-ERROR if an identity is empty or \a field is unsupported
    */
    static string optionMessageId(string app, string action, string option,
            string field) {
        checkPresentationField(field);
        return "app." + identitySegment(app) + ".action."
            + identitySegment(action) + ".option."
            + identitySegment(option) + "." + field;
    }

    #! Returns a stable presentation message id for a text of a message that a form shows with an action option
    /** @param app exact technical app identifier
        @param action exact technical action identifier
        @param option exact technical option identifier
        @param presentation_id the \c presentation_id of the message (@ref Util::UiMessageInfo "UiMessageInfo"),
            unique among the messages of the option
        @param field one of @ref UiMessagePresentationFields
        @return stable symbolic message id

        @throw DATA-PROVIDER-PRESENTATION-ERROR if an identity is empty or \a field is unsupported

        @since %DataProvider 3.76
    */
    static string optionUiMessageId(string app, string action, string option,
            string presentation_id, string field) {
        if (!inlist(field, UiMessagePresentationFields)) {
            throw "DATA-PROVIDER-PRESENTATION-ERROR",
                sprintf("unsupported presentation field %y of a message", field);
        }
        return "app." + identitySegment(app) + ".action."
            + identitySegment(action) + ".option."
            + identitySegment(option) + ".message."
            + identitySegment(presentation_id) + "." + field;
    }

    #! Returns a stable presentation message id for a field nested in an action option's type
    /** Every field name is an exact technical identity. Repeated \c field segments describe the semantic data path;
        lists do not add a segment, while each union contributes the stable technical identity of its alternative.
        This lets repeated appearances of the same union branch coalesce while distinct branch semantics remain
        translatable and preserves every existing top-level option id.

        @param app exact technical app identifier
        @param action exact technical action identifier
        @param option exact technical option identifier
        @param field_path non-empty exact technical field path
        @param field presentation field name; one of @ref PresentationFields
        @param union_path ordered stable technical identities of union alternatives crossed on the way to the field;
            omitted when the path crosses no union
        @return stable symbolic message id

        @throw DATA-PROVIDER-PRESENTATION-ERROR if an identity is empty or \a field is unsupported

        @since %DataProvider 3.8
    */
    static string nestedFieldMessageId(string app, string action,
            string option, list<string> field_path, string field,
            list<string> union_path = ()) {
        checkPresentationField(field);
        if (!field_path) {
            throw "DATA-PROVIDER-PRESENTATION-ERROR",
                "a nested option field path cannot be empty";
        }
        string rv = "app." + identitySegment(app) + ".action."
            + identitySegment(action) + ".option."
            + identitySegment(option);
        foreach string union_type in (union_path) {
            rv += ".union." + identitySegment(union_type);
        }
        foreach string field_name in (field_path) {
            rv += ".field." + identitySegment(field_name);
        }
        return rv + "." + field;
    }

    #! Returns a stable allowed-value message id for a field nested in an action option's type
    /** @param app exact technical app identifier
        @param action exact technical action identifier
        @param option exact technical option identifier
        @param field_path non-empty exact technical field path
        @param value exact technical allowed value
        @param field presentation field name; one of @ref PresentationFields
        @param element_value if @ref True, identify an \c element_allowed_values entry; otherwise identify an
            \c allowed_values entry
        @param union_path ordered stable technical identities of union alternatives crossed on the way to the field
        @return stable symbolic message id, or @ref nothing for a complex value

        @throw DATA-PROVIDER-PRESENTATION-ERROR if an identity is empty or \a field is unsupported

        @since %DataProvider 3.8
    */
    static *string nestedAllowedValueMessageId(string app, string action,
            string option, list<string> field_path, auto value, string field,
            bool element_value = False, list<string> union_path = ()) {
        *string value_identity = scalarValueIdentity(value);
        if (!value_identity) {
            return NOTHING;
        }
        string field_id = nestedFieldMessageId(app, action, option,
            field_path, field, union_path);
        # Replace the presentation-field suffix with the allowed-value path.
        return field_id.substr(0, field_id.length() - field.length())
            + (element_value ? "element-allowed-value." : "allowed-value.")
            + identitySegment(value_identity) + "." + field;
    }

    #! Returns the stable presentation identity for a provider type
    /** The identity combines the type's technical name with a deterministic digest of the type's path in the type
        cache and the identity of the schema it was built from (see
        @ref DataProvider::AbstractDataProviderType::getSchemaIdentity() "getSchemaIdentity()"), when available, and
        the immediate technical field/type shape.  Presentation text is deliberately excluded, so changing a label does
        not change its message ID.

        The class that implements a type is not part of the identity of a type that has a path or a schema identity:
        those identify what the type describes, while the class is an implementation detail, and replacing it (for
        example building a REST schema type as a specialized hash type) must not move its texts to new message IDs.
        Provider type names can intentionally expose only their underlying Qore type (for example several generated
        types can all be named \c hash<auto> or \c *data), so a type with neither a path nor a schema identity is
        still identified by its class with its name.  The same rule names the field and element types in the shape.
        Distinct objects with the same complete technical identity are still compared for conflicting source text
        during extraction.

        @param type provider type to identify
        @return stable type-name and technical-shape identity

        @since %DataProvider 3.8
    */
    static string typePresentationIdentity(AbstractDataProviderType type) {
        string base_identity = DataProviderPresentation::typeShapeName(type);
        list<string> technical_shape = (base_identity,);
        if (*string type_path = type.getPath()) {
            technical_shape += "path:" + identitySegment(type_path);
        }
        if (*string schema_identity = type.getSchemaIdentity()) {
            technical_shape += "schema:" + identitySegment(schema_identity);
        }
        if (*hash<string, AbstractDataField> fields = type.getFields()) {
            foreach string field_name in (sort(keys fields)) {
                AbstractDataProviderType field_type
                    = fields{field_name}.getDeclaredType();
                technical_shape += sprintf("field:%s:%s",
                    identitySegment(field_name), identitySegment(DataProviderPresentation::typeShapeName(field_type)));
            }
        }
        if (*AbstractDataProviderType element_type = type.getElementType()) {
            technical_shape += "element:" + identitySegment(DataProviderPresentation::typeShapeName(element_type));
        }
        return base_identity + "#" + digest("sha256",
            technical_shape.join("|")).toHex();
    }

    #! Returns the name of a type in its presentation identity
    /** A type with a path or a schema identity is named by its name alone; a type with neither is named by its class
        and its name, as its name may only be that of its underlying Qore type; see typePresentationIdentity()

        @param type provider type to name
        @return the name of the type in a presentation identity

        @since %DataProvider 3.11
    */
    private static string typeShapeName(AbstractDataProviderType type) {
        if (type.getPath() || type.getSchemaIdentity()) {
            return type.getName();
        }
        return type.className() + ":" + type.getName();
    }

    #! Returns the stable presentation identity of a type reached below the options of an action
    /** Type names and shapes are not globally semantic: two actions can legitimately use equal-shaped anonymous
        objects for unrelated concepts.  Scoping the identity to the exact technical action keeps those objects from
        sharing translations, while within one action a type's presentation is identified once, whichever option or
        path reaches it, so that the catalog holds each text of a schema component once per action.  Distinct type
        objects with the same identity in one action must carry the same presentation: conflicting source text is a
        hard extraction error (give such types distinct names, technical paths or schema identities).

        @param action exact technical action identifier
        @param type provider type to identify
        @return stable action and provider-type identity

        @throw DATA-PROVIDER-PRESENTATION-ERROR if \a action is empty

        @since %DataProvider 3.8
    */
    static string actionTypePresentationIdentity(string action,
            AbstractDataProviderType type) {
        return "action:" + identitySegment(action) + ":"
            + typePresentationIdentity(type);
    }

    #! Returns a stable presentation message id for a field of a type reached below the options of an action
    /** Below the first field layer of an option, the fields of a type are identified by the type's action-scoped
        identity (see @ref actionTypePresentationIdentity()): traversal visits each type once per action for all
        options that have the same types above their first field layer, keeping work proportional to distinct schema
        objects rather than to the potentially exponential number of paths through a shared type DAG, and gives one
        message to a text that several options reach.  The messages do not depend on the order of the options.

        @param app exact technical app identifier
        @param type_identity stable identity returned by @ref actionTypePresentationIdentity()
        @param field_name exact technical field identifier
        @param field presentation field name; one of @ref PresentationFields
        @return stable symbolic message id

        @throw DATA-PROVIDER-PRESENTATION-ERROR if an identity is empty or \a field is unsupported

        @since %DataProvider 3.8
    */
    static string typeFieldMessageId(string app, string type_identity,
            string field_name, string field) {
        checkPresentationField(field);
        return "app." + identitySegment(app) + ".type."
            + identitySegment(type_identity) + ".field."
            + identitySegment(field_name) + "." + field;
    }

    #! Returns a stable allowed-value message id for a field of a type reached below the options of an action
    /** @param app exact technical app identifier
        @param type_identity stable identity returned by @ref actionTypePresentationIdentity()
        @param field_name exact technical field identifier
        @param value exact technical allowed value
        @param field presentation field name; one of @ref PresentationFields
        @param element_value if @ref True, identify an \c element_allowed_values entry; otherwise identify an
            \c allowed_values entry
        @return stable symbolic message id, or @ref nothing for a complex value

        @throw DATA-PROVIDER-PRESENTATION-ERROR if an identity is empty or \a field is unsupported

        @since %DataProvider 3.8
    */
    static *string typeAllowedValueMessageId(string app,
            string type_identity, string field_name, auto value,
            string field, bool element_value = False) {
        *string value_identity = scalarValueIdentity(value);
        if (!value_identity) {
            return NOTHING;
        }
        string field_id = typeFieldMessageId(app, type_identity,
            field_name, field);
        return field_id.substr(0, field_id.length() - field.length())
            + (element_value ? "element-allowed-value." : "allowed-value.")
            + identitySegment(value_identity) + "." + field;
    }

    #! Returns a stable presentation identity for a scalar technical value
    /** The type prefix prevents collisions such as integer \c 1 versus string \c "1". Complex values return
        @ref nothing because they have no general, source-independent technical identity; providers should expose a
        scalar value when its label is intended for catalog translation.

        @param value exact technical scalar value
        @return type-qualified scalar identity, or @ref nothing for a complex value
    */
    static *string scalarValueIdentity(auto value) {
        switch (value.typeCode()) {
            case NT_STRING:
                return "string:" + value.toString();
            case NT_INT:
                return "int:" + value.toString();
            case NT_FLOAT:
                return "float:" + value.toString();
            case NT_NUMBER:
                return "number:" + value.toString();
            case NT_BOOLEAN:
                return value ? "bool:true" : "bool:false";
            case NT_DATE:
                return "date:" + value.toString();
            case NT_BINARY:
                return "binary:" + value.toBase64Url();
            case NT_NULL:
                return "null";
            case NT_NOTHING:
                return "nothing";
        }
        return NOTHING;
    }

    #! Returns a stable allowed-value presentation message id when the value has a scalar technical identity
    /** @param app exact technical app identifier
        @param action exact technical action identifier
        @param option exact technical option identifier
        @param value exact technical allowed value
        @param field presentation field name; one of @ref PresentationFields
        @return stable symbolic message id, or @ref nothing for a complex value

        @throw DATA-PROVIDER-PRESENTATION-ERROR if an identity is empty or \a field is unsupported
    */
    static *string allowedValueMessageId(string app, string action,
            string option, auto value, string field) {
        checkPresentationField(field);
        *string value_identity = scalarValueIdentity(value);
        if (!value_identity) {
            return NOTHING;
        }
        return "app." + identitySegment(app) + ".action."
            + identitySegment(action) + ".option."
            + identitySegment(option) + ".allowed-value."
            + identitySegment(value_identity) + "." + field;
    }

    #! Builds root native catalogs for one provider app and its actions
    /** The returned hash is keyed by catalog domain. Every message id is
        derived from an exact source-owned technical identity and every source
        string remains producer-owned. Action-level catalog-domain and
        source-app overrides are honored without changing executable identity.

        The members of @ref PresentationFields are extracted from the app, its
        actions, their options and path variables, the allowed values of the
        options, and the fields reachable through the options' types, with
        their allowed values. The members of @ref UiMessagePresentationFields
        are extracted from the messages of the options that have a
        \c presentation_id. The Qore app also owns the built-in expression registry texts,
        including the metadata of optional operators.

        @param app provider app metadata
        @param actions provider action metadata
        @param include_app include app-level presentation messages; set to \c False for an action-only module
            contributing to an app owned by another module
        @return domain to native root catalog map

        @throw DATA-PROVIDER-PRESENTATION-CATALOG-ERROR if an action belongs to another app or two source strings
            conflict for one stable message id
        @throw DATA-PROVIDER-PRESENTATION-ERROR if a required technical identity is empty
    */
    static hash<string, hash<auto>> buildSourceCatalogs(hash<auto> app,
            list<hash<auto>> actions, bool include_app = True) {
        hash<string, hash<auto>> domain_messages = {};
        # domain -> action scope -> type, with the types above the first field layer of the option -> seen
        #
        # Repeated paths to the same type are bounded, while distinct objects
        # claiming the same stable presentation identity are still traversed so
        # addRecordMessages() can reject conflicting source text.
        hash<string, hash<string, hash<string, bool>>> domain_type_seen = {};
        # domain -> action scope -> type whose own messages are there already; they are the same below each option
        hash<string, hash<string, hash<string, bool>>> domain_type_texts = {};
        # the members of hashdecls have new type objects at each reference; they are recognized in all options and
        # actions
        bool first_identity = Priv::open_type_identities();
        on_exit if (first_identity) {
            remove Priv::type_identities;
        }
        string app_domain = appCatalogDomain(app);
        if (include_app) {
            addRecordMessages(\domain_messages{app_domain}, app,
                *string sub (string field) {
                    return appMessageId(app.name, field);
                });
        }
        if (include_app) {
            ConnectionPresentation::addAppMessages(\domain_messages{app_domain}, app);
            if (app.name == QoreApp::AppName) {
                # Read producer definitions, independent of the optional modules available to this process.
                hash<auto> implementations = AbstractDataProvider::GenericExpressionImplementations
                    + YamlExpressionImplementations + JsonExpressionImplementations + DpXmlExpressionDefinitions;
                hash<auto> messages = {};
                dp_expression_texts(cast<hash<string, hash<DataProviderExpressionInfo>>>(
                    map {$1.key: $1.value."exp"}, implementations.pairIterator()),
                    string sub (string id, string source) {
                        messages{id} = {"source": source, "message": source};
                        return source;
                    });
                domain_messages{app_domain} += messages;
            }
        }
        foreach hash<auto> action in (actions) {
            if (action.app.toString() != app.name.toString()) {
                throw "DATA-PROVIDER-PRESENTATION-CATALOG-ERROR",
                    sprintf("action %y belongs to app %y, not %y",
                        action.action, action.app, app.name);
            }
            if (action.get_options) {
                action = DataProviderActionCatalog::resolveActionOptions(cast<hash<DataProviderActionInfo>>(action));
            }
            string domain = actionCatalogDomain(app, action);
            string catalog_app = actionCatalogApp(app, action);
            addRecordMessages(\domain_messages{domain}, action,
                *string sub (string field) {
                    return actionMessageId(catalog_app, action.action, field);
                });
            addOptionMapMessages(\domain_messages{domain}, catalog_app,
                action, action.path_vars, \domain_type_seen{domain}, \domain_type_texts{domain});
            addOptionMapMessages(\domain_messages{domain}, catalog_app,
                action, action.options, \domain_type_seen{domain}, \domain_type_texts{domain});
        }

        hash<string, hash<auto>> rv = {};
        foreach hash<auto> entry in (domain_messages.pairIterator()) {
            rv{entry.key} = {
                "schema_version": I18n::get_catalog_schema_version(),
                "locales": {
                    RootLocale: {
                        "messages": entry.value,
                    },
                },
            };
        }
        return rv;
    }

    #! Returns @ref True when two locale tags identify the same base language
    /** This uses ICU-canonicalized BCP 47 fallback chains and has no language-name or language-pair allowlist.

        @param requested requested presentation locale
        @param source producer source locale
        @return @ref True when both locales resolve to the same base language

        @throw I18N-LOCALE-ERROR if a non-placeholder locale is invalid
    */
    static bool sourceLocaleMatches(string requested, string source) {
        if (requested == RootLocale) {
            return True;
        }
        if (!source.val() || source == UnknownLocale) {
            return False;
        }
        return baseLocale(requested) == baseLocale(source);
    }

    #! Discovers every native locale file available for one catalog domain
    /** Both supported native layouts are inspected: @c domain/locale.json and
        @c domain.locale.json. Locale identities come from the catalog files
        themselves; no language list or language-family heuristic is used.

        @param domain native catalog domain
        @param discovery_opts options accepted by
            @ref Qore::I18n::get_catalog_search_path "I18n::get_catalog_search_path()"
        @return canonical locale tags in stable order, with @c root first when
            it is present

        @throw I18N-CATALOG-ERROR if @p domain, discovery options, or a locale
            filename is invalid
        @throw I18N-LOCALE-ERROR if a locale filename is not a valid BCP-47 tag

        @par Example
        If @c data-provider.UW9yZQ contains @c root.json, @c ja.json, and
        @c pt.json, this method returns @c root, @c ja, and @c pt without the
        caller naming those languages.
        @note Only regular JSON files in the native catalog search path are
            considered. Locale filenames must already use their canonical
            BCP-47 spelling so subsequent native discovery resolves the same
            file.

        @since %DataProvider 3.7

        @throw PERMISSION-DENIED the discovery options name a catalog search path (\c search_path or \c override_path)
            and the calling code is restricted from the file system (see @ref sandbox_caller_domains,
            <a href="https://github.com/qoretechnologies/qore/issues/6980">issue 6980</a>)
    */
    static list<string> discoverCatalogLocales(string domain,
            *hash<auto> discovery_opts = NOTHING) {
        check_catalog_search_path(discovery_opts);
        # Reuse the native domain-validation authority without performing any
        # filesystem access.
        list<string> unused = I18n::discover_catalog_files(domain,
            RootLocale, {"search_path": ()});
        hash<string, bool> locales = {};
        foreach string search_root in (
                I18n::get_catalog_search_path(discovery_opts)) {
            string nested_dir = search_root + DirSep + domain;
            foreach string file in (glob(nested_dir + DirSep + "*.json")) {
                if (!is_file(file)) {
                    continue;
                }
                string name = basename(file);
                addDiscoveredCatalogLocale(\locales,
                    name.substr(0, name.length() - 5), file);
            }

            # Installed source catalogs can contain independently composable
            # owner fragments at domain/locale/owner.json.
            foreach string file in (glob(nested_dir + DirSep + "*"
                    + DirSep + "*.json")) {
                if (!is_file(file)) {
                    continue;
                }
                addDiscoveredCatalogLocale(\locales,
                    basename(dirname(file)), file);
            }

            string flat_prefix = domain + ".";
            foreach string file in (glob(search_root + DirSep
                    + flat_prefix + "*.json")) {
                if (!is_file(file)) {
                    continue;
                }
                string name = basename(file);
                addDiscoveredCatalogLocale(\locales,
                    name.substr(flat_prefix.length(),
                        name.length() - flat_prefix.length() - 5), file);
            }
        }
        list<string> rv = ();
        if (locales{RootLocale}) {
            rv += RootLocale;
        }
        foreach string locale in (sort(keys locales)) {
            if (locale != RootLocale) {
                rv += locale;
            }
        }
        return rv;
    }

    #! Inspects source-owned translations against a generated root catalog
    /** Every native translation file for \a domain in the configured search
        path is schema-validated and checked against the current producer
        messages. Partial catalogs and translations identical to their source
        are valid. This method does not infer a language from translated text
        and does not contain a locale or language-pair allowlist.  A translated
        message that contains a documentation command (see
        @ref findDocumentationMarkup()) is an issue, as a user interface shows
        it verbatim.

        @param domain native catalog domain
        @param root_messages generated root-catalog message map
        @param discovery_opts options accepted by
            @ref Qore::I18n::get_catalog_search_path "I18n::get_catalog_search_path()"
        @return a hash with \c translation_count, an \c issues list, and
            \c translation_message_ids_by_locale; each issue contains
            \c path, \c locale, \c message_id (empty for a file-level issue),
            and \c reason, while the message-id map contains the sorted union
            of exact identities supplied by each discovered translation locale

        @throw I18N-CATALOG-ERROR if a catalog is malformed or its filename is
            invalid
        @throw I18N-LOCALE-ERROR if a locale filename is not a valid BCP-47
            tag

        @par Example
        @code{.qore}
        %requires json
        hash<auto> result =
            DataProviderPresentation::inspectTranslationCatalogs(
                domain, generated.locales.root.messages,
                {"search_path": (catalog_root,)});
        if (result.issues) {
            throw "STALE-CATALOG", make_json(result.issues);
        }
        @endcode

        @note The complete search path is inspected rather than only the
            effective locale fallback, so shadowed stale source-owned files
            are also reported.

        @since %DataProvider 3.7

        @throw PERMISSION-DENIED the discovery options name a catalog search path (\c search_path or \c override_path)
            and the calling code is restricted from the file system (see @ref sandbox_caller_domains,
            <a href="https://github.com/qoretechnologies/qore/issues/6980">issue 6980</a>)
    */
    static hash<auto> inspectTranslationCatalogs(string domain,
            hash<auto> root_messages,
            *hash<auto> discovery_opts = NOTHING) {
        check_catalog_search_path(discovery_opts);
        int translation_count = 0;
        list<hash<auto>> issues = ();
        hash<string, hash<string, bool>> message_ids_by_locale;
        list<string> search_path =
            I18n::get_catalog_search_path(discovery_opts);
        foreach string locale in (
                discoverCatalogLocales(domain, discovery_opts)) {
            if (locale == RootLocale) {
                continue;
            }
            message_ids_by_locale{locale} = {};
            foreach string search_root in (search_path) {
                list<string> paths = (
                    search_root + DirSep + domain + DirSep + locale
                        + ".json",
                    search_root + DirSep + domain + "." + locale
                        + ".json"
                );
                *list<string> fragments = glob(search_root + DirSep
                    + domain + DirSep + locale + DirSep + "*.json");
                if (fragments) {
                    paths += sort(fragments);
                }
                foreach string path in (paths) {
                    if (!is_file(path)) {
                        continue;
                    }
                    # Parse once, then validate the in-memory native catalog.
                    # Provider prose is opaque: braces are literal rather
                    # than format placeholders. Exact-locale enumeration is
                    # intentional: native discovery also returns root and
                    # parent-locale fallbacks, which are not translations for
                    # the locale currently being inspected.
                    hash<auto> catalog = I18n::load_native_catalog(path, MaxCatalogFileBytes);
                    I18n::MessageCatalog validated(catalog,
                        {"literal_messages": True});
                    if (sort((keys catalog.locales) ?? ()) != (locale,)) {
                        issues += translationCatalogIssue(path, locale, "",
                            sprintf("catalog must contain only locale %y",
                                locale));
                        continue;
                    }
                    foreach hash<auto> entry in (
                            catalog.locales{locale}.messages.pairIterator()) {
                        ++translation_count;
                        message_ids_by_locale{locale}{entry.key} = True;
                        string reason = translationEntryProblem(entry.key,
                            entry.value, root_messages);
                        if (reason.val()) {
                            issues += translationCatalogIssue(path, locale,
                                entry.key, reason);
                        }
                    }
                }
            }
        }
        hash<string, list<string>> translation_message_ids_by_locale;
        foreach string locale in (sort(keys (message_ids_by_locale ?? {}))) {
            translation_message_ids_by_locale{locale} =
                sort(keys message_ids_by_locale{locale});
        }
        return {
            "translation_count": translation_count,
            "issues": issues,
            "translation_message_ids_by_locale":
                translation_message_ids_by_locale,
        };
    }

    #! Returns a message id with its technical identities decoded, for diagnostics
    /** Each technical identity of a message id is base64url-encoded so that an id is a stable symbolic key; this
        decodes them so that a person can read which app, action, option, type, field and member an id stands for.

        @par Example:
        @code{.py}
# app "Mail", action "send", option "to", field "address", display_name
string desc = DataProviderPresentation::describeMessageId(
    DataProviderPresentation::nestedFieldMessageId("Mail", "send", "to", ("address",), "display_name"));
        @endcode

        @param id a message id
        @return the components of the id separated by \c ", ", with each identity decoded and quoted; a segment that
        does not decode is shown as it is

        @since %DataProvider 3.11
    */
    static string describeMessageId(string id) {
        list<string> parts = id.split(".");
        list<string> rv = ();
        int i = 0;
        while (i < parts.size()) {
            string part = parts[i];
            if (i + 1 < parts.size()
                    && inlist(part, ("app", "action", "option", "union", "field", "type", "message",
                        "allowed-value", "element-allowed-value", "expression", "expression-group"))) {
                # a segment that does not decode is shown as it is
                string value = parts[i + 1];
                try {
                    string decoded = parse_base64_url_string_to_string(value);
                    # the action-scoped identity of a type names the action with a segment too
                    *list<*string> action = part == "type"
                        ? regex_extract(decoded, "^action:([A-Za-z0-9_-]+):")
                        : NOTHING;
                    value = action
                        ? "action " + parse_base64_url_string_to_string(action[0]) + ": "
                            + decoded.substr(8 + action[0].length())
                        : decoded;
                } catch (hash<ExceptionInfo> ex) {
                }
                rv += sprintf("%s %y", part, value);
                i += 2;
                continue;
            }
            rv += part;
            ++i;
        }
        return rv.join(", ");
    }

    private static string identitySegment(string identity) {
        if (!identity.val()) {
            throw "DATA-PROVIDER-PRESENTATION-ERROR",
                "technical presentation identities cannot be empty";
        }
        return convert_encoding(identity, "UTF-8").toBase64Url();
    }

    private static checkPresentationField(string field) {
        if (!inlist(field, PresentationFields)) {
            throw "DATA-PROVIDER-PRESENTATION-ERROR",
                sprintf("unsupported presentation field %y", field);
        }
    }

    private static string normalizeOptionalLocale(auto locale) {
        if (locale.typeCode() != NT_STRING || !locale.toString().val()) {
            return UnknownLocale;
        }
        return I18n::canonicalize_locale(locale.toString());
    }

    private static string baseLocale(string locale) {
        list<string> chain = I18n::get_locale_fallback_chain(
            I18n::canonicalize_locale(locale));
        return chain.size() > 1 ? chain[chain.size() - 2] : chain[0];
    }

    private static addDiscoveredCatalogLocale(
            reference<hash<string, bool>> locales, string raw_locale,
            string file) {
        if (raw_locale == RootLocale) {
            locales{RootLocale} = True;
            return;
        }
        string locale = I18n::canonicalize_locale(raw_locale);
        if (locale != raw_locale) {
            throw "I18N-CATALOG-ERROR", sprintf(
                "catalog locale filename %y is not canonical; use %y",
                file, locale + ".json");
        }
        locales{locale} = True;
    }

    private static hash<auto> translationCatalogIssue(string path,
            string locale, string message_id, string reason) {
        return {
            "path": path,
            "locale": locale,
            "message_id": message_id,
            "reason": reason,
        };
    }

    private static string translationEntryProblem(string id, auto entry,
            hash<auto> root_messages) {
        if (!exists root_messages{id}) {
            return "message id is not present in the generated root catalog";
        }
        if (entry.typeCode() != NT_HASH) {
            return "provider translations must carry their producer source";
        }
        if (entry.source.typeCode() != NT_STRING) {
            return "translation source must be a string";
        }
        if (entry.source != root_messages{id}.source) {
            return "translation source no longer matches provider metadata";
        }
        if (entry.message.typeCode() != NT_STRING || !entry.message.val()) {
            return "translation message must be a non-empty string";
        }
        if (*string markup = findDocumentationMarkup(entry.message)) {
            return sprintf("translation message contains the documentation command %y, which a user interface shows "
                "verbatim", markup);
        }
        return "";
    }

    private static addOptionMapMessages(reference<hash<auto>> messages,
            string catalog_app, hash<auto> action, auto option_map,
            reference<hash<string, hash<string, bool>>> type_seen,
            reference<hash<string, hash<string, bool>>> type_texts) {
        if (option_map.typeCode() != NT_HASH) {
            return;
        }
        foreach hash<auto> option_entry in (
                option_map.pairIterator()) {
            if (option_entry.value.typeCode() != NT_HASH) {
                continue;
            }
            string option_name = option_entry.key;
            # Erase a provider-owned option hashdecl into an open hash before
            # probing optional presentation members.  Path variables and
            # action options use different hashdecls, and direct dynamic
            # access to a member absent from either declaration raises
            # INVALID-MEMBER.
            hash<auto!> option = {};
            foreach hash<auto> field in (
                    option_entry.value.pairIterator()) {
                option{field.key} = field.value;
            }
            addRecordMessages(\messages, option,
                *string sub (string field) {
                    return optionMessageId(catalog_app, action.action,
                        option_name, field);
                });
            if (option.messages.typeCode() == NT_LIST) {
                foreach hash<auto> message in (option.messages) {
                    # a message without an identity is shown in the language of its producer
                    if (!message.presentation_id.val()) {
                        continue;
                    }
                    string presentation_id = message.presentation_id;
                    addRecordMessages(\messages, message,
                        *string sub (string field) {
                            return optionUiMessageId(catalog_app, action.action,
                                option_name, presentation_id, field);
                        }, UiMessagePresentationFields);
                }
            }
            foreach string allowed_values_key in (
                    ("allowed_values", "element_allowed_values")) {
                if (option{allowed_values_key}.typeCode() != NT_LIST) {
                    continue;
                }
                foreach auto allowed_value in (
                        option{allowed_values_key}) {
                    if (allowed_value.typeCode() != NT_HASH
                            || !exists allowed_value.value) {
                        continue;
                    }
                    hash<auto> value = allowed_value;
                    addRecordMessages(\messages, value,
                        *string sub (string field) {
                            return allowedValueMessageId(catalog_app,
                                action.action, option_name, value.value,
                                field);
                        });
                }
            }
            if (option.type instanceof AbstractDataProviderType) {
                addTypeMessages(\messages, catalog_app, action.action,
                    option_name, option.type, (), (), {}, NOTHING, \type_seen, \type_texts);
            } else if (option.type.typeCode() == NT_LIST) {
                # DataProviderOptionInfo supports a list of alternative types.
                # ActionOptionInfo normally contains one type, but accepting
                # both shapes keeps extraction at the canonical metadata
                # boundary rather than in each producer.
                foreach auto option_type in (option.type) {
                    if (option_type instanceof AbstractDataProviderType) {
                        addTypeMessages(\messages, catalog_app,
                            action.action, option_name, option_type, (), (),
                            {}, NOTHING, \type_seen, \type_texts);
                    }
                }
            }
        }
    }

    #! Adds presentation reachable through one option type
    /** \a type_path is passed by value deliberately and cuts a genuinely recursive root edge. Below the first
        field layer, \a type_seen makes traversal proportional to distinct types rather than paths through the type
        DAG: each type is visited once per action for each \a option_types, as \a type_path cuts other types below
        other options, and its fields are identified by its action-scoped identity
        (@ref actionTypePresentationIdentity()). Distinct objects sharing a stable presentation identity are compared
        so conflicting source text remains a hard extraction error.

        The member of a @ref hashdecl "hashdecl" has a new type object at each reference: the types that only the same
        hashdecl describes are the same type here. The caller has opened the identities of types
        (Priv::open_type_identities()).

        The messages of a type's own fields do not depend on the option below the first field layer: \a type_texts has
        the types whose fields have been asked for their texts, which happens once per action; another visit only goes
        on to the types below. A field must give the same texts each time that it is asked in one call.

        @param messages destination for the extracted messages
        @param catalog_app name of the application in the catalog
        @param action name of the action being visited
        @param option name of the option whose type is being visited
        @param type current type in the traversal
        @param field_path field names from the option to the current type
        @param union_path identities of the union alternatives on the current path
        @param type_path identities on the active path used to cut recursion
        @param option_types the types of the option above the first field layer, or @ref nothing in that part of the
        option, where the messages are identified by the option
        @param type_seen identities visited for each set of option types
        @param type_texts identities whose own field texts have already been extracted for each action
    */
    private static addTypeMessages(reference<hash<auto>> messages,
            string catalog_app, string action, string option,
            AbstractDataProviderType type, list<string> field_path,
            list<string> union_path, hash<string, bool> type_path,
            *string option_types,
            reference<hash<string, hash<string, bool>>> type_seen,
            reference<hash<string, hash<string, bool>>> type_texts) {
        bool option_scoped = !exists option_types;
        string type_identity = Priv::get_described_identity(type);
        if (type_path{type_identity}) {
            return;
        }
        type_path{type_identity} = True;

        if (type instanceof QoreUnionDataType) {
            foreach AbstractDataProviderType alternative in (
                    cast<QoreUnionDataType>(type).getUnionTypes()) {
                # the path of alternatives is only a part of the messages that are identified by the option
                addTypeMessages(\messages, catalog_app, action, option,
                    alternative, field_path,
                    option_scoped ? union_path + (typePresentationIdentity(alternative),) : union_path,
                    type_path, option_types, \type_seen, \type_texts);
            }
            return;
        }

        bool add_texts = True;
        if (!option_scoped) {
            # a type is visited once per action for each option_types: what type_path cuts below one option can be
            # reached below another
            string seen_key = identitySegment(catalog_app) + ":"
                + identitySegment(action);
            string seen_identity = option_types + ">" + type_identity;
            if (type_seen{seen_key}{seen_identity}) {
                return;
            }
            type_seen{seen_key}{seen_identity} = True;
            if (type_texts{seen_key}{type_identity}) {
                add_texts = False;
            } else {
                type_texts{seen_key}{type_identity} = True;
            }
        }
        # used only with add_texts
        string presentation_type = "";
        if (add_texts) {
            presentation_type = option_scoped
                ? typePresentationIdentity(type)
                : actionTypePresentationIdentity(action, type);
        }

        if (*hash<string, AbstractDataField> fields = type.getFields()) {
            string nested_option_types = option_types ?? (foldl $1 + "," + $2, keys type_path);
            foreach string field_name in (sort(keys fields)) {
                AbstractDataField data_field = fields{field_name};
                list<string> nested_path = field_path + (field_name,);
                if (add_texts) {
                    hash<auto> field_info = data_field.getPresentationInfo();
                    addRecordMessages(\messages, field_info,
                        *string sub (string presentation_field) {
                            return option_scoped
                                ? nestedFieldMessageId(catalog_app, action,
                                    option, nested_path, presentation_field,
                                    union_path)
                                : typeFieldMessageId(catalog_app,
                                    presentation_type, field_name,
                                    presentation_field);
                        });
                    foreach string values_key in (
                            ("allowed_values", "element_allowed_values")) {
                        if (field_info{values_key}.typeCode() != NT_LIST) {
                            continue;
                        }
                        bool element_value = values_key ==
                            "element_allowed_values";
                        foreach auto allowed_value in (field_info{values_key}) {
                            if (allowed_value.typeCode() != NT_HASH
                                    || !exists allowed_value.value) {
                                continue;
                            }
                            hash<auto> value = allowed_value;
                            addRecordMessages(\messages, value,
                                *string sub (string presentation_field) {
                                    return option_scoped
                                        ? nestedAllowedValueMessageId(catalog_app,
                                            action, option, nested_path,
                                            value.value, presentation_field,
                                            element_value, union_path)
                                        : typeAllowedValueMessageId(catalog_app,
                                            presentation_type, field_name,
                                            value.value, presentation_field,
                                            element_value);
                                });
                        }
                    }
                }
                addTypeMessages(\messages, catalog_app, action, option,
                    data_field.getDeclaredType(), nested_path, union_path,
                    type_path, nested_option_types, \type_seen, \type_texts);
            }
        }
        if (*AbstractDataProviderType element_type = type.getElementType()) {
            addTypeMessages(\messages, catalog_app, action, option,
                element_type, field_path, union_path, type_path,
                option_types, \type_seen, \type_texts);
        }
        # a hash keyed by names its user chooses describes its values with the type of its other fields, whose
        # presentation is reached like an element type's
        if (type instanceof HashDataType) {
            if (*AbstractDataProviderType other_type
                    = cast<HashDataType>(type).getDefaultOtherFieldType()) {
                addTypeMessages(\messages, catalog_app, action, option,
                    other_type, field_path, union_path, type_path,
                    option_types, \type_seen, \type_texts);
            }
        }
    }

    private static addRecordMessages(reference<hash<auto>> messages,
            hash<auto> record, code<*string(string)> id_builder,
            list<string> fields = PresentationFields) {
        # Keep optional presentation-field discovery independent of the
        # producer's hashdecl.  Some valid records intentionally declare only
        # a subset of these fields.
        hash<auto!> presentation = {};
        foreach hash<auto> entry in (record.pairIterator()) {
            presentation{entry.key} = entry.value;
        }
        foreach string field in (fields) {
            if (presentation{field}.typeCode() != NT_STRING
                    || !presentation{field}.toString().val()) {
                continue;
            }
            *string id = id_builder(field);
            if (!id) {
                continue;
            }
            string source = presentation{field}.toString();
            if (exists messages{id}) {
                string existing = messages{id}.source.toString();
                if (existing != source) {
                    throw "DATA-PROVIDER-PRESENTATION-CATALOG-ERROR",
                        sprintf("message id %y (%s) has conflicting source strings "
                            "%y and %y%s", id, describeMessageId(id), existing, source,
                            id.split(".")[2] == "type"
                                ? "; the types with this name and shape reached below the options of the action "
                                    "have one text for each field: give types that need different texts different "
                                    "names, paths or schema identities"
                                : "");
                }
                continue;
            }
            messages{id} = {
                "source": source,
                "message": source,
            };
        }
    }
}

# Extraction and projection use the same traversal. Arguments are positional, and an allowed value is identified
# by its typed value, so reordering choices cannot change their translations.
hash<string, hash<DataProviderExpressionInfo>> sub dp_expression_texts(
        hash<string, hash<DataProviderExpressionInfo>> expressions, code<string(string, string)> text) {
    string prefix = "app." + convert_encoding(QoreApp::AppName, "UTF-8").toBase64Url() + ".";
    foreach string name in (keys expressions) {
        string id = prefix + "expression." + convert_encoding(name, "UTF-8").toBase64Url();
        hash<DataProviderExpressionInfo> exp = expressions{name};
        foreach string field in (("display_name", "short_desc", "desc")) {
            if (exp{field}.val()) {
                exp{field} = text(id + "." + field, exp{field});
            }
        }
        for (int i = 0; i < exp.groups.size(); ++i) {
            string group = exp.groups[i];
            exp.groups[i] = text(prefix + "expression-group." + convert_encoding(group, "UTF-8").toBase64Url(), group);
        }
        for (int i = 0; i < exp.arg_info.size(); ++i) {
            hash<DataProviderArgInfo> arg = exp.arg_info[i];
            string arg_id = id + ".arg." + i;
            foreach string field in (("display_name", "short_desc", "desc", "label_before", "label_after")) {
                if (arg{field}.val()) {
                    arg{field} = text(arg_id + "." + field, arg{field});
                }
            }
            foreach string kind in (("allowed_values", "element_allowed_values")) {
                for (int j = 0; j < arg{kind}.size(); ++j) {
                    hash<Util::AllowedValueInfo> choice = arg{kind}[j];
                    *string key = DataProviderPresentation::scalarValueIdentity(choice.value);
                    if (!key) {
                        continue;
                    }
                    string value_id = arg_id + (kind == "allowed_values" ? ".allowed-value."
                        : ".element-allowed-value.") + convert_encoding(key, "UTF-8").toBase64Url();
                    foreach string field in (("display_name", "short_desc", "desc")) {
                        if (choice{field}.val()) {
                            choice{field} = text(value_id + "." + field, choice{field});
                        }
                    }
                    arg{kind}[j] = choice;
                }
            }
            exp.arg_info[i] = arg;
        }
        expressions{name} = exp;
    }
    return expressions;
}

#! One immutable locale-aware view of a source-owned provider catalog
/** Construct one instance per catalog domain and requested locale, then reuse it while projecting app, action, and
    option records. This keeps catalog discovery and JSON parsing out of per-record hot paths.

    @since %DataProvider 3.7
*/
public class DataProviderPresentationCatalog {
    private {
        #! the native catalog domain
        string domain;
        #! the canonical requested locale
        string locale;
        #! the effective catalog files composed into @ref catalog, in load order
        list<string> files;
        #! the catalog discovery options the catalog was built with
        *hash<auto> discovery_opts;
        #! the composed message catalog; it depends only on @ref files
        I18n::MessageCatalog catalog;
    }

    #! Selects the effective copy of each logical provider catalog layer
    /** A module owner can be installed below more than one native catalog
        search root during upgrades or development.  Such copies are the same
        logical contribution, not independent owners.  Native catalog search
        paths are ordered from low to high precedence, so retain only the last
        direct locale catalog and the last @c owner.json fragment for each
        locale.  Distinct owner filenames remain independent contributions and
        are still checked for collisions by
        @ref composeCatalog().

        The nested @c domain/locale.json and flat @c domain.locale.json layouts
        are alternative representations of the same direct locale layer.
    */
    private static list<string> selectEffectiveComposableCatalogFiles(
            string domain, list<string> files) {
        hash<string, string> effective;
        foreach string path in (files) {
            effective{composableCatalogFileIdentity(domain, path)} = path;
        }

        hash<string, bool> emitted;
        list<string> rv = ();
        foreach string path in (files) {
            string identity = composableCatalogFileIdentity(domain, path);
            if (!emitted{identity} && effective{identity} == path) {
                emitted{identity} = True;
                rv += path;
            }
        }
        return rv;
    }

    private static string composableCatalogFileIdentity(string domain,
            string path) {
        string name = basename(path);
        string parent = basename(dirname(path));
        if (parent == domain) {
            # domain/locale.json
            return "direct\x1f" + name.substr(0, name.length() - 5);
        }

        if (basename(dirname(dirname(path))) == domain) {
            # domain/locale/owner.json
            return "owner\x1f" + parent + "\x1f" + name;
        }

        # domain.locale.json; discovery has already validated the domain and
        # filename, so the suffix arithmetic is bounded.
        string prefix = domain + ".";
        return "direct\x1f" + name.substr(prefix.length(),
            name.length() - prefix.length() - 5);
    }

    #! Composes provider catalog layers, rejecting order-dependent message collisions
    /** Generic native catalogs intentionally use later-file precedence. Source-
        owned provider fragments have a stricter contract: independently owned
        contributions to one app domain must be disjoint or exactly identical.
        This check keeps catalog search-path and filename order from selecting
        user-facing provider presentation.

        The check is performed by
        @ref Qore::I18n::MessageCatalog "I18n::MessageCatalog" while it composes
        the layers (its @c disjoint_layers option), which also remains the
        schema and placeholder-validation authority. Layers for different
        locales, such as @c root.json and @c ja.json, cannot collide, so the
        check costs no separate pass over the messages.

        @param files effective catalog file paths in load order
        @param native_catalogs the parsed catalog for each entry of \a files,
            in the same order

        @throw DATA-PROVIDER-PRESENTATION-CATALOG-ERROR if two files define the
            same locale and message id differently
    */
    private static I18n::MessageCatalog composeCatalog(list<string> files,
            list<hash<auto>> native_catalogs) {
        if (!files) {
            return new I18n::MessageCatalog({
                "schema_version": I18n::get_catalog_schema_version(),
                "locales": {"root": {"messages": {}}},
            }, {"literal_messages": True});
        }
        try {
            return new I18n::MessageCatalog(native_catalogs, {
                "literal_messages": True,
                "disjoint_layers": True,
            });
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "I18N-CATALOG-CONFLICT") {
                rethrow;
            }
            string first = files[ex.arg.layers[0]];
            string second = files[ex.arg.layers[1]];
            string desc = first == second
                ? sprintf("provider catalog file %y defines locale %y "
                    "message id %y more than once with different content",
                    first, ex.arg.locale, ex.arg.id)
                : sprintf("provider catalog files %y and %y conflict for "
                    "locale %y message id %y", first, second, ex.arg.locale,
                    ex.arg.id);
            throw "DATA-PROVIDER-PRESENTATION-CATALOG-ERROR", desc, {
                "locale": ex.arg.locale,
                "id": ex.arg.id,
                "files": (first, second),
            };
        }
    }

    #! Returns the canonical form of a requested projection locale
    private static string canonicalRequestedLocale(string requested_locale) {
        return requested_locale == DataProviderPresentation::RootLocale
            ? requested_locale : I18n::canonicalize_locale(requested_locale);
    }

    #! Returns the effective catalog files for one domain and canonical locale
    private static list<string> discoverEffectiveCatalogFiles(string domain,
            string locale, *hash<auto> discovery_opts,
            *I18n::CatalogDiscoveryIndex discovery_index) {
        list<string> files = discovery_index
            ? discovery_index.discover(domain, locale, discovery_opts)
            : I18n::discover_catalog_files(domain, locale, discovery_opts);
        return files
            ? selectEffectiveComposableCatalogFiles(domain, files)
            : files;
    }

    #! Creates a projection catalog
    /** @param domain native i18n catalog domain
        @param requested_locale requested BCP 47 locale or \c root for producer-source presentation
        @param discovery_opts options passed to @ref Qore::I18n::discover_catalog_files "I18n::discover_catalog_files()"
        @param discovery_index optional discovery index reused by every catalog
            built for one operation; catalog discovery for many domains and
            locales otherwise re-reads the same catalog directories for each
            catalog

        @throw I18N-CATALOG-ERROR if catalog discovery or parsing fails
        @throw I18N-LOCALE-ERROR if \a requested_locale is invalid
        @throw DATA-PROVIDER-PRESENTATION-CATALOG-ERROR if discovered owner
            fragments conflict for the same locale and message id

        @par Example
        A design client can project one provider action without changing its exact technical identity:
        @code{.py}
        DataProviderPresentationCatalog catalog("data-provider.UW9yZQ", "pt-BR");
        hash<auto> localized = catalog.projectAction(app, action);
        @endcode

        @note A discovery index reports the catalog tree as it was when the
            index first read each directory, so it must be created for one
            operation and discarded with it; see
            \c I18n::CatalogDiscoveryIndex.

        @note To build catalogs for several locales of one domain, use
            @ref buildDomainCatalogs(), which parses the files the locales
            share, such as @c root.json, only once.

        @throw PERMISSION-DENIED the discovery options name a catalog search path (\c search_path or \c override_path)
            and the calling code is restricted from the file system (see @ref sandbox_caller_domains,
            <a href="https://github.com/qoretechnologies/qore/issues/6980">issue 6980</a>)
    */
    constructor(string domain, string requested_locale,
            *hash<auto> discovery_opts = NOTHING,
            *I18n::CatalogDiscoveryIndex discovery_index = NOTHING) {
        check_catalog_search_path(discovery_opts);
        self.domain = domain;
        self.discovery_opts = discovery_opts;
        locale = canonicalRequestedLocale(requested_locale);
        files = discoverEffectiveCatalogFiles(domain, locale, discovery_opts,
            discovery_index);
        list<hash<auto>> native_catalogs = ();
        foreach string path in (files) {
            native_catalogs += I18n::load_native_catalog(path, DataProviderPresentation::MaxCatalogFileBytes);
        }
        catalog = composeCatalog(files, native_catalogs);
    }

    #! Looks up a translation only when its recorded producer source still matches
    /** @param id exact technical message identity
        @param source current producer text
        @return translated text, or NOTHING when untranslated or stale
        @throw I18N-CATALOG-ERROR for invalid catalog data
        @note Root fallback is deliberately excluded from a non-source-locale projection.
    */
    *string lookupSourceMessage(string id, string source) {
        *string message_locale = catalog.getMessageLocale(id, locale);
        if (message_locale.val() && message_locale != DataProviderPresentation::RootLocale
                && catalog.getMessageSource(id, locale) == source) {
            return catalog.tc(id, source, locale);
        }
        return NOTHING;
    }

    #! Creates a projection catalog from an already composed message catalog
    private:internal constructor(string domain, string locale,
            list<string> files, *hash<auto> discovery_opts,
            I18n::MessageCatalog catalog) {
        self.domain = domain;
        self.locale = locale;
        self.files = files;
        self.discovery_opts = discovery_opts;
        self.catalog = catalog;
    }

    #! Returns the effective catalog files of one domain for a requested locale
    /** These are the files a catalog for \a requested_locale is composed from,
        in load order: the provider's @c root layer, then its base-language and
        regional layers, with each owner layer installed in more than one
        catalog search root counted once.  Requested locales that resolve to the
        same files are presented from the same composed messages, so a caller
        that caches catalogs can key the composed catalog by these files and
        derive each requested locale's catalog from it with
        @ref forRequestedLocale() instead of loading the same files again.

        @param domain native i18n catalog domain
        @param requested_locale requested BCP 47 locale or \c root for
            producer-source presentation
        @param discovery_opts options passed to @ref Qore::I18n::discover_catalog_files "I18n::discover_catalog_files()"
        @param discovery_index optional discovery index reused for one
            operation; see the constructor

        @return the effective catalog file paths in load order; an empty list
            if the domain has no catalog for the locale

        @throw I18N-CATALOG-ERROR if catalog discovery fails
        @throw I18N-LOCALE-ERROR if \a requested_locale is invalid

        @par Example
        With only @c root and @c es catalogs installed, @c es-ES, @c es, and
        @c es-MX resolve to the same files:
        @code{.py}
        list<string> files = DataProviderPresentationCatalog::getEffectiveCatalogFiles("data-provider.UW9yZQ",
            "es-MX");
        @endcode

        @since %DataProvider 3.9

        @throw PERMISSION-DENIED the discovery options name a catalog search path (\c search_path or \c override_path)
            and the calling code is restricted from the file system (see @ref sandbox_caller_domains,
            <a href="https://github.com/qoretechnologies/qore/issues/6980">issue 6980</a>)
    */
    static list<string> getEffectiveCatalogFiles(string domain,
            string requested_locale, *hash<auto> discovery_opts = NOTHING,
            *I18n::CatalogDiscoveryIndex discovery_index = NOTHING) {
        check_catalog_search_path(discovery_opts);
        return discoverEffectiveCatalogFiles(domain,
            canonicalRequestedLocale(requested_locale), discovery_opts,
            discovery_index);
    }

    #! Returns the catalog for another requested locale that resolves to the same catalog files
    /** The returned catalog shares this catalog's composed messages, so no
        catalog file is parsed or composed again; it projects exactly as a
        catalog constructed for \a requested_locale with this catalog's domain
        and discovery options, including the locale it reports as
        @c presentation_language.  The files of \a requested_locale are
        discovered with this catalog's discovery options and must be this
        catalog's files (see @ref getEffectiveCatalogFiles()); a locale with a
        catalog layer of its own is rejected, as its messages are not in this
        catalog.

        @param requested_locale requested BCP 47 locale or \c root for
            producer-source presentation
        @param discovery_index optional discovery index reused for one
            operation; see the constructor

        @return this catalog if \a requested_locale is its locale, otherwise a
            new catalog for \a requested_locale sharing this catalog's messages

        @throw I18N-CATALOG-ERROR if catalog discovery fails
        @throw I18N-LOCALE-ERROR if \a requested_locale is invalid
        @throw DATA-PROVIDER-PRESENTATION-CATALOG-MISMATCH if \a requested_locale
            does not resolve to this catalog's files; the exception argument
            has the \c locale, its \c files, and this catalog's
            \c catalog_files

        @par Example
        @code{.py}
        DataProviderPresentationCatalog es("data-provider.UW9yZQ", "es");
        # no es-MX catalog is installed, so es-MX shares the es messages
        DataProviderPresentationCatalog es_mx = es.forRequestedLocale("es-MX");
        @endcode

        @since %DataProvider 3.9
    */
    DataProviderPresentationCatalog forRequestedLocale(string requested_locale,
            *I18n::CatalogDiscoveryIndex discovery_index = NOTHING) {
        string requested = canonicalRequestedLocale(requested_locale);
        if (requested == locale) {
            return self;
        }
        list<string> requested_files = discoverEffectiveCatalogFiles(domain,
            requested, discovery_opts, discovery_index);
        if (requested_files != files) {
            throw "DATA-PROVIDER-PRESENTATION-CATALOG-MISMATCH", sprintf("locale %y of catalog domain %y resolves "
                "to catalog files %y, not to the files %y of the %y catalog", requested, domain,
                requested_files, files, locale), {
                "locale": requested,
                "files": requested_files,
                "catalog_files": files,
            };
        }
        return new DataProviderPresentationCatalog(domain, requested, files,
            discovery_opts, catalog);
    }

    #! Returns the effective catalog files this catalog is composed from, in load order
    /** @return the catalog file paths; an empty list if the domain has no
            catalog for the locale

        @see getEffectiveCatalogFiles()

        @since %DataProvider 3.9
    */
    list<string> getCatalogFiles() {
        return files;
    }

    #! Returns the native catalog domain of this catalog
    /** @return the native i18n catalog domain the catalog was built for

        @since %DataProvider 3.9
    */
    string getDomain() {
        return domain;
    }

    #! Creates the projection catalogs for several locales of one domain
    /** The result is the same as constructing one
        DataProviderPresentationCatalog per locale, but every catalog file is
        parsed at most once for the call: the catalogs of all locales of a
        domain share its @c root.json, and regional locales such as @c pt-BR
        also share their base-language file. A parsed file is released as soon
        as the last catalog that uses it has been built, and nothing but the
        returned catalogs is retained after the call.

        @param domain native i18n catalog domain
        @param requested_locales requested BCP 47 locales or \c root for
            producer-source presentation
        @param discovery_opts options passed to @ref Qore::I18n::discover_catalog_files "I18n::discover_catalog_files()"
        @param discovery_index optional discovery index reused by every catalog
            built for one operation; if not given, one is created for this
            call

        @return one catalog for each entry of \a requested_locales, in the
            same order

        @throw I18N-CATALOG-ERROR if catalog discovery or parsing fails
        @throw I18N-LOCALE-ERROR if a requested locale is invalid
        @throw DATA-PROVIDER-PRESENTATION-CATALOG-ERROR if discovered owner
            fragments conflict for the same locale and message id

        @par Example
        @code{.py}
        list<DataProviderPresentationCatalog> catalogs =
            DataProviderPresentationCatalog::buildDomainCatalogs("data-provider.UW9yZQ",
                DataProviderPresentation::discoverCatalogLocales("data-provider.UW9yZQ"));
        @endcode

        @note All returned catalogs are held at once; a caller that uses each
            catalog only briefly, for example to validate a domain, holds one
            at a time with @ref forEachDomainCatalog()

        @since %DataProvider 3.7

        @throw PERMISSION-DENIED the discovery options name a catalog search path (\c search_path or \c override_path)
            and the calling code is restricted from the file system (see @ref sandbox_caller_domains,
            <a href="https://github.com/qoretechnologies/qore/issues/6980">issue 6980</a>)
    */
    static list<DataProviderPresentationCatalog> buildDomainCatalogs(
            string domain, list<string> requested_locales,
            *hash<auto> discovery_opts = NOTHING,
            *I18n::CatalogDiscoveryIndex discovery_index = NOTHING) {
        check_catalog_search_path(discovery_opts);
        list<DataProviderPresentationCatalog> rv = ();
        forEachDomainCatalog(domain, requested_locales,
            sub (DataProviderPresentationCatalog catalog) {
                rv += catalog;
            }, discovery_opts, discovery_index);
        return rv;
    }

    #! Builds the projection catalogs for several locales of one domain one at a time
    /** Each catalog is built exactly as by @ref buildDomainCatalogs(), with
        every catalog file parsed at most once for the call, but is passed to
        \a consumer as soon as it is built instead of being collected. A
        catalog that \a consumer does not retain is released before the next
        one is built, so at most the shared parsed files and one catalog are
        held at a time.

        @param domain native i18n catalog domain
        @param requested_locales requested BCP 47 locales or \c root for
            producer-source presentation
        @param consumer called with each catalog in the order of
            \a requested_locales; an exception it throws stops the build and
            is propagated
        @param discovery_opts options passed to @ref Qore::I18n::discover_catalog_files "I18n::discover_catalog_files()"
        @param discovery_index optional discovery index reused by every catalog
            built for one operation; if not given, one is created for this
            call

        @throw I18N-CATALOG-ERROR if catalog discovery or parsing fails
        @throw I18N-LOCALE-ERROR if a requested locale is invalid
        @throw DATA-PROVIDER-PRESENTATION-CATALOG-ERROR if discovered owner
            fragments conflict for the same locale and message id

        @par Example
        Rejecting conflicting provider catalogs of every installed locale
        without holding all of them at once:
        @code{.py}
        string domain = "data-provider.UW9yZQ";
        DataProviderPresentationCatalog::forEachDomainCatalog(domain,
            DataProviderPresentation::discoverCatalogLocales(domain),
            sub (DataProviderPresentationCatalog catalog) {
                printf("%s: valid\n", catalog.getLocale());
            });
        @endcode

        @since %DataProvider 3.7

        @throw PERMISSION-DENIED the discovery options name a catalog search path (\c search_path or \c override_path)
            and the calling code is restricted from the file system (see @ref sandbox_caller_domains,
            <a href="https://github.com/qoretechnologies/qore/issues/6980">issue 6980</a>)
    */
    static forEachDomainCatalog(string domain, list<string> requested_locales,
            code<nothing(DataProviderPresentationCatalog)> consumer,
            *hash<auto> discovery_opts = NOTHING,
            *I18n::CatalogDiscoveryIndex discovery_index = NOTHING) {
        check_catalog_search_path(discovery_opts);
        if (!discovery_index) {
            discovery_index = new I18n::CatalogDiscoveryIndex();
        }

        # Discover every locale first so that each file's remaining uses are
        # known before any of them is parsed.
        list<string> locales = ();
        list<list<string>> files_by_locale = ();
        hash<string, int> remaining_uses = {};
        foreach string requested_locale in (requested_locales) {
            string locale = canonicalRequestedLocale(requested_locale);
            list<string> files = discoverEffectiveCatalogFiles(domain, locale,
                discovery_opts, discovery_index);
            locales += locale;
            files_by_locale += (files,);
            foreach string path in (files) {
                remaining_uses{path} = (remaining_uses{path} ?? 0) + 1;
            }
        }

        hash<string, hash<auto>> parsed = {};
        foreach string locale in (locales) {
            list<string> files = files_by_locale[$#];
            list<hash<auto>> native_catalogs = ();
            foreach string path in (files) {
                hash<auto> native_catalog = parsed{path}
                    ?? I18n::load_native_catalog(path, DataProviderPresentation::MaxCatalogFileBytes);
                native_catalogs += native_catalog;
                if (--remaining_uses{path}) {
                    parsed{path} = native_catalog;
                } else {
                    remove parsed{path};
                }
            }
            consumer(new DataProviderPresentationCatalog(domain, locale,
                files, discovery_opts, composeCatalog(files,
                    native_catalogs)));
        }
    }

    #! Returns the exact locale represented by this projection catalog
    /** @return canonical requested BCP-47 locale or \c root
        @throw no exceptions are expected
    */
    string getLocale() {
        return locale;
    }

    #! Projects localized app presentation while preserving technical identity
    /** @param app provider application metadata
        @return localized presentation plus unchanged app identity and producer provenance

        @throw I18N-LOCALE-ERROR if the producer source locale is invalid
    */
    hash<auto> projectApp(hash<auto> app) {
        hash<auto> rv = project(app, app.name, DataProviderPresentation::appSourceLocale(
            app), string sub (string field) {
                return DataProviderPresentation::appMessageId(app.name,
                    field);
            });
        if (app.connection_options.typeCode() == NT_HASH) {
            ConnectionPresentationCatalog connections(locale, discovery_opts);
            rv.connection_options = connections.projectOptions(ConnectionPresentation::appOptions(app));
        }
        return rv;
    }

    #! Projects localized action presentation while preserving technical identity
    /** @param app provider application metadata
        @param action provider action metadata
        @return localized presentation plus unchanged action identity and producer provenance

        @throw I18N-LOCALE-ERROR if the producer source locale is invalid
    */
    hash<auto> projectAction(hash<auto> app, hash<auto> action) {
        string catalog_app =
            DataProviderPresentation::actionCatalogApp(app, action);
        return project(action, action.action,
            DataProviderPresentation::actionSourceLocale(app, action),
            string sub (string field) {
                return DataProviderPresentation::actionMessageId(catalog_app,
                    action.action, field);
            });
    }

    #! Projects localized action-option presentation while preserving option identity
    /** The \c title and \c content of the option's messages that have a \c presentation_id are projected in the same
        way, and each of these messages has its own producer provenance; the option is marked with
        \c presentation_incomplete if a message has no translation.  A message without a \c presentation_id keeps its
        text, and its \c presentation_language is the language of its producer.

        @param app provider application metadata
        @param action provider action metadata
        @param option_name exact technical option identifier
        @param option provider option metadata
        @return localized presentation plus unchanged option identity and producer provenance

        @throw DATA-PROVIDER-PRESENTATION-ERROR if \a option_name is empty
        @throw I18N-LOCALE-ERROR if the producer source locale is invalid
    */
    hash<auto> projectOption(hash<auto> app, hash<auto> action,
            string option_name, hash<auto> option) {
        string catalog_app =
            DataProviderPresentation::actionCatalogApp(app, action);
        string source_locale = DataProviderPresentation::actionSourceLocale(app, action);
        hash<auto> rv = project(option, option_name, source_locale,
            string sub (string field) {
                return DataProviderPresentation::optionMessageId(catalog_app,
                    action.action, option_name, field);
            });
        # read from the open copy, as a typed option can have no member for messages
        if (rv.messages.typeCode() != NT_LIST) {
            return rv;
        }
        list<hash<auto>> messages = ();
        foreach hash<auto> message in (rv.messages) {
            if (!message.presentation_id.val()) {
                hash<auto!> unidentified = {};
                foreach hash<auto> entry in (message.pairIterator()) {
                    unidentified{entry.key} = entry.value;
                }
                unidentified.presentation_language = source_locale;
                push messages, unidentified;
                continue;
            }
            string presentation_id = message.presentation_id;
            hash<auto> projected = project(message, presentation_id, source_locale,
                string sub (string field) {
                    return DataProviderPresentation::optionUiMessageId(catalog_app, action.action, option_name,
                        presentation_id, field);
                }, DataProviderPresentation::UiMessagePresentationFields);
            if (projected.presentation_incomplete) {
                rv.presentation_incomplete = True;
            }
            push messages, projected;
        }
        rv.messages = messages;
        return rv;
    }

    #! Projects a localized field nested directly below an action option
    /** The caller supplies the same exact technical field and union paths used during source extraction.

        @param app provider application metadata
        @param action provider action metadata
        @param option_name exact technical option identifier
        @param field_path non-empty exact technical field path
        @param union_path ordered stable technical union-alternative identities
        @param field_info static field presentation metadata
        @return a copy with available localized presentation fields

        @throw DATA-PROVIDER-PRESENTATION-ERROR if \a field_path is empty

        @since %DataProvider 3.8
    */
    hash<auto> projectNestedField(hash<auto> app, hash<auto> action,
            string option_name, list<string> field_path,
            list<string> union_path, hash<auto> field_info) {
        if (!field_path) {
            throw "DATA-PROVIDER-PRESENTATION-ERROR",
                "a nested option field path cannot be empty";
        }
        string catalog_app =
            DataProviderPresentation::actionCatalogApp(app, action);
        return project(field_info, field_path.last(),
            DataProviderPresentation::actionSourceLocale(app, action),
            string sub (string field) {
                return DataProviderPresentation::nestedFieldMessageId(
                    catalog_app, action.action, option_name, field_path,
                    field, union_path);
            });
    }

    #! Projects a localized field of a type reached below the options of an action
    /** @param app provider application metadata
        @param action provider action metadata
        @param type_identity stable identity returned by
            @ref DataProviderPresentation::actionTypePresentationIdentity()
        @param field_name exact technical field identifier
        @param field_info static field presentation metadata
        @return a copy with available localized presentation fields

        @since %DataProvider 3.8
    */
    hash<auto> projectTypeField(hash<auto> app, hash<auto> action,
            string type_identity, string field_name,
            hash<auto> field_info) {
        string catalog_app =
            DataProviderPresentation::actionCatalogApp(app, action);
        return project(field_info, field_name,
            DataProviderPresentation::actionSourceLocale(app, action),
            string sub (string field) {
                return DataProviderPresentation::typeFieldMessageId(
                    catalog_app, type_identity, field_name, field);
            });
    }

    #! Projects localized allowed-value presentation without changing its technical value
    /** @param app provider application metadata
        @param action provider action metadata
        @param option_name exact technical option identifier
        @param allowed_value provider allowed-value metadata
        @return localized presentation plus the unchanged exact allowed value and producer provenance

        @throw DATA-PROVIDER-PRESENTATION-ERROR if \a option_name is empty
        @throw I18N-LOCALE-ERROR if the producer source locale is invalid
    */
    hash<auto> projectAllowedValue(hash<auto> app, hash<auto> action,
            string option_name, hash<auto> allowed_value) {
        if (!exists allowed_value.value) {
            return allowed_value;
        }
        *string value_identity =
            DataProviderPresentation::scalarValueIdentity(
                allowed_value.value);
        string source_locale =
            DataProviderPresentation::actionSourceLocale(app, action);
        if (!value_identity) {
            return projectUntranslatableValue(allowed_value, source_locale);
        }
        string catalog_app =
            DataProviderPresentation::actionCatalogApp(app, action);
        return project(allowed_value, allowed_value.value.toString(),
            source_locale,
            string sub (string field) {
                return DataProviderPresentation::allowedValueMessageId(
                    catalog_app, action.action, option_name,
                    allowed_value.value, field);
            });
    }

    #! Projects an allowed value on a field nested directly below an action option
    /** @param app provider application metadata
        @param action provider action metadata
        @param option_name exact technical option identifier
        @param field_path non-empty exact technical field path
        @param union_path ordered stable technical union-alternative identities
        @param allowed_value allowed-value metadata to project
        @param element_value if @ref True, use the element-allowed-value identity
        @return a copy with available localized presentation fields; complex technical values preserve producer text

        @since %DataProvider 3.8
    */
    hash<auto> projectNestedAllowedValue(hash<auto> app,
            hash<auto> action, string option_name,
            list<string> field_path, list<string> union_path,
            hash<auto> allowed_value, bool element_value = False) {
        if (!exists allowed_value.value) {
            return allowed_value;
        }
        *string value_identity =
            DataProviderPresentation::scalarValueIdentity(
                allowed_value.value);
        string source_locale =
            DataProviderPresentation::actionSourceLocale(app, action);
        if (!value_identity) {
            return projectUntranslatableValue(allowed_value, source_locale);
        }
        string catalog_app =
            DataProviderPresentation::actionCatalogApp(app, action);
        return project(allowed_value, allowed_value.value.toString(),
            source_locale, string sub (string field) {
                return DataProviderPresentation::nestedAllowedValueMessageId(
                    catalog_app, action.action, option_name, field_path,
                    allowed_value.value, field, element_value, union_path);
            });
    }

    #! Projects an allowed value on a field of a type reached below the options of an action
    /** @param app provider application metadata
        @param action provider action metadata
        @param type_identity stable identity returned by
            @ref DataProviderPresentation::actionTypePresentationIdentity()
        @param field_name exact technical field identifier
        @param allowed_value allowed-value metadata to project
        @param element_value if @ref True, use the element-allowed-value identity
        @return a copy with available localized presentation fields; complex technical values preserve producer text

        @since %DataProvider 3.8
    */
    hash<auto> projectTypeAllowedValue(hash<auto> app, hash<auto> action,
            string type_identity, string field_name,
            hash<auto> allowed_value, bool element_value = False) {
        if (!exists allowed_value.value) {
            return allowed_value;
        }
        *string value_identity =
            DataProviderPresentation::scalarValueIdentity(
                allowed_value.value);
        string source_locale =
            DataProviderPresentation::actionSourceLocale(app, action);
        if (!value_identity) {
            return projectUntranslatableValue(allowed_value, source_locale);
        }
        string catalog_app =
            DataProviderPresentation::actionCatalogApp(app, action);
        return project(allowed_value, allowed_value.value.toString(),
            source_locale, string sub (string field) {
                return DataProviderPresentation::typeAllowedValueMessageId(
                    catalog_app, type_identity, field_name,
                    allowed_value.value, field, element_value);
            });
    }

    private hash<auto> projectUntranslatableValue(hash<auto> source,
            string source_locale) {
        hash<auto!> rv = {};
        foreach hash<auto> entry in (source.pairIterator()) {
            rv{entry.key} = entry.value;
        }
        if (locale == DataProviderPresentation::RootLocale) {
            return rv;
        }
        hash<auto!> producer = {};
        # read the members from the open copy: a typed record has only the members of its hashdecl
        foreach string field in (DataProviderPresentation::PresentationFields) {
            if (rv{field}.typeCode() == NT_STRING) {
                producer{field} = rv{field};
                rv{field} = "";
            }
        }
        if (producer) {
            producer.language = source_locale;
            rv.producer_presentation = producer;
        }
        rv.presentation_language = locale;
        rv.presentation_incomplete = True;
        return rv;
    }

    private hash<auto> project(hash<auto> source, string technical_identity,
            string source_locale, code<*string(string)> id_builder,
            list<string> fields = DataProviderPresentation::PresentationFields) {
        # Copy into an open hash so typed provider records and uniform
        # producer hashes can carry projection metadata without weakening
        # their authoritative source types.
        hash<auto!> rv = {};
        foreach hash<auto> entry in (source.pairIterator()) {
            rv{entry.key} = entry.value;
        }
        hash<auto!> producer = {};
        bool incomplete;
        bool use_source = DataProviderPresentation::sourceLocaleMatches(
            locale, source_locale);

        # read the members from the open copy: a typed record has only the members of its hashdecl, and each
        # iteration replaces only the member that it has read
        foreach string field in (fields) {
            if (rv{field}.typeCode() != NT_STRING) {
                continue;
            }
            string source_text = rv{field}.toString();
            producer{field} = source_text;
            if (!source_text.val()) {
                rv{field} = "";
                continue;
            }
            if (use_source) {
                rv{field} = source_text;
                continue;
            }
            *string id = id_builder(field);
            if (!id) {
                rv{field} = field == "display_name" ? technical_identity : "";
                incomplete = True;
                continue;
            }
            *string message_locale = catalog.getMessageLocale(id, locale);
            if (message_locale.val()
                    && message_locale != DataProviderPresentation::RootLocale
                    && catalog.getMessageSource(id, locale) == source_text) {
                rv{field} = catalog.tc(id, source_text, locale);
                continue;
            }
            rv{field} = field == "display_name" ? technical_identity : "";
            incomplete = True;
        }
        if (producer) {
            producer.language = source_locale;
            rv.producer_presentation = producer;
        }
        rv.presentation_language = use_source ? source_locale : locale;
        if (incomplete) {
            rv.presentation_incomplete = True;
        } else {
            delete rv.presentation_incomplete;
        }
        return rv;
    }
}

#! Cached multilingual embedding projection for one provider application
/** This class discovers every locale shipped by a provider and constructs at
    most one immutable @ref DataProviderPresentationCatalog per catalog domain
    and locale. Canonical provider metadata remains separate; returned text is
    suitable only for semantic retrieval documents.

    @since %DataProvider 3.7
*/
public class DataProviderPresentationEmbeddingCatalog {
    private {
        hash<auto> app;
        *hash<auto> discovery_opts;
        Mutex cache_lock();
        hash<string, list<DataProviderPresentationCatalog>> catalog_cache;
    }

    #! Creates a cached application embedding projector
    /** @param app registered provider application metadata
        @param discovery_opts native catalog discovery options

        @throw DATA-PROVIDER-PRESENTATION-ERROR if the app identity is empty
        @throw I18N-CATALOG-ERROR if discovery options are invalid

        @par Example
        @code{.py}
        DataProviderPresentationEmbeddingCatalog embedding(app);
        hash<auto> info = embedding.projectAction(action);
        @endcode

        @throw PERMISSION-DENIED the discovery options name a catalog search path (\c search_path or \c override_path)
            and the calling code is restricted from the file system (see @ref sandbox_caller_domains,
            <a href="https://github.com/qoretechnologies/qore/issues/6980">issue 6980</a>)
    */
    constructor(hash<auto> app, *hash<auto> discovery_opts = NOTHING) {
        check_catalog_search_path(discovery_opts);
        # Validate the identity before retaining the record.
        DataProviderPresentation::appCatalogDomain(app);
        self.app = app;
        self.discovery_opts = discovery_opts;
    }

    #! Builds a bounded multilingual embedding document for one action
    /** The document contains exact app/action identities, producer app/action
        presentation, and every requested-locale app/action presentation found
        in source-owned catalogs. It is the compatibility combination of
        @ref projectActionDocuments(). It never reconstructs, classifies,
        tokenizes, or translates producer prose.

        @param action registered provider action metadata
        @param max_description_chars maximum Unicode characters retained from
            each long @c desc field; @c 0 omits long descriptions
        @return a hash containing @c embedding_text and
            @c embedding_language; the latter is @c mul when at least one
            additional locale document contributes presentation, otherwise it
            is the declared producer locale or @c und

        @throw DATA-PROVIDER-PRESENTATION-ERROR if an exact identity is empty
        @throw DATA-PROVIDER-PRESENTATION-EMBEDDING-ERROR if
            @p max_description_chars is negative or @p action belongs to a
            different app
        @throw I18N-CATALOG-ERROR if a discovered catalog is invalid
        @throw I18N-LOCALE-ERROR if a declared or discovered locale is invalid
        @throw DATA-PROVIDER-PRESENTATION-CATALOG-ERROR if discovered owner
            fragments conflict for the same locale and message id

        @par Example
        A Qore @c histogram record with Japanese and Portuguese catalogs keeps
        @c Qore and @c histogram in the document alongside all three producer
        and translated descriptions while returning @c mul.
        @note The result contains retrieval context only. Routing,
            authorization, schema selection, and execution must continue to use
            the original exact @p action record.
    */
    hash<auto> projectAction(hash<auto> action,
            int max_description_chars = 200) {
        list<hash<auto>> documents = projectActionDocuments(action,
            max_description_chars);
        list<string> lines = ();
        hash<string, bool> seen;
        foreach hash<auto> document in (documents) {
            foreach string line in (
                    document.embedding_text.toString().split("\n", False)) {
                if (line.val() && !seen{line}) {
                    seen{line} = True;
                    lines += line;
                }
            }
        }
        return {
            "embedding_text": lines.join("\n"),
            "embedding_language": documents.size() > 1 ? "mul"
                : documents[0].embedding_language,
        };
    }

    #! Builds one bounded embedding document per source-owned locale
    /** The first document contains the producer presentation and exact
        app/action identities. Each additional document contains the same
        identities plus presentation contributed by exactly one discovered
        locale. Empty locale catalogs and producer-locale aliases do not create
        redundant documents.

        This representation avoids semantic dilution as more translations are
        installed while keeping @ref projectAction() as the backwards-
        compatible combined multilingual projection.

        @param action registered provider action metadata
        @param max_description_chars maximum Unicode characters retained from
            each long @c desc field; @c 0 omits long descriptions
        @return ordered embedding documents with @c embedding_text and exact
            BCP-47 @c embedding_language; producer presentation is first

        @throw DATA-PROVIDER-PRESENTATION-ERROR if an exact identity is empty
        @throw DATA-PROVIDER-PRESENTATION-EMBEDDING-ERROR if
            @p max_description_chars is negative or @p action belongs to a
            different app
        @throw I18N-CATALOG-ERROR if a discovered catalog is invalid
        @throw I18N-LOCALE-ERROR if a declared or discovered locale is invalid
        @throw DATA-PROVIDER-PRESENTATION-CATALOG-ERROR if discovered owner
            fragments conflict for the same locale and message id

        @par Example
        A Czech producer action with Japanese and Arabic catalogs returns three
        documents. Indexers can store the locale documents separately and map
        every hit back to the same exact provider action identity.
        @note The result contains retrieval context only. Routing,
            authorization, schema selection, and execution must continue to use
            the original exact @p action record.
    */
    list<hash<auto>> projectActionDocuments(hash<auto> action,
            int max_description_chars = 200) {
        if (max_description_chars < 0) {
            throw "DATA-PROVIDER-PRESENTATION-EMBEDDING-ERROR",
                "max_description_chars cannot be negative";
        }
        if (action.app.toString() != app.name.toString()) {
            throw "DATA-PROVIDER-PRESENTATION-EMBEDDING-ERROR", sprintf(
                "action %y belongs to app %y, not %y", action.action,
                action.app, app.name);
        }
        # Validate the exact action identity even when no locale catalog is
        # installed.
        DataProviderPresentation::actionMessageId(
            DataProviderPresentation::actionCatalogApp(app, action),
            action.action, "display_name");

        list<hash<auto>> rv = ();
        list<string> lines = ();
        hash<string, bool> seen;
        addEmbeddingIdentity(\lines, \seen, app.name);
        addEmbeddingPresentation(\lines, \seen, app,
            max_description_chars);
        addEmbeddingIdentity(\lines, \seen, action.action);
        addEmbeddingPresentation(\lines, \seen, action,
            max_description_chars);
        string source_locale =
            DataProviderPresentation::actionSourceLocale(app, action);
        rv += {
            "embedding_text": lines.join("\n"),
            "embedding_language": source_locale,
        };

        string domain = DataProviderPresentation::actionCatalogDomain(app,
            action);
        foreach DataProviderPresentationCatalog catalog in (
                getCatalogs(domain)) {
            if (DataProviderPresentation::sourceLocaleMatches(
                    catalog.getLocale(), source_locale)) {
                continue;
            }
            lines = ();
            seen = {};
            addEmbeddingIdentity(\lines, \seen, app.name);
            addEmbeddingIdentity(\lines, \seen, action.action);
            hash<auto> localized_app = catalog.projectApp(app);
            hash<auto> localized_action = catalog.projectAction(app, action);
            bool app_text = addEmbeddingPresentation(\lines, \seen,
                localized_app, max_description_chars);
            bool action_text = addEmbeddingPresentation(\lines, \seen,
                localized_action, max_description_chars);
            if (!app_text && !action_text) {
                continue;
            }
            rv += {
                "embedding_text": lines.join("\n"),
                "embedding_language": catalog.getLocale(),
            };
        }
        return rv;
    }

    private list<DataProviderPresentationCatalog> getCatalogs(string domain) {
        cache_lock.lock();
        on_exit cache_lock.unlock();
        if (exists catalog_cache{domain}) {
            return catalog_cache{domain};
        }
        list<DataProviderPresentationCatalog> catalogs = ();
        # Every locale of one domain resolves against the same catalog
        # directories and shares its root catalog; building them together
        # reads each directory and parses each file once. Nothing is retained
        # after the call, so a later population sees catalogs installed in the
        # meantime.
        foreach DataProviderPresentationCatalog catalog in (
                DataProviderPresentationCatalog::buildDomainCatalogs(domain,
                    DataProviderPresentation::discoverCatalogLocales(domain,
                        discovery_opts), discovery_opts)) {
            # Root source text is already present in the canonical provider
            # metadata and must not be duplicated in the embedding document.
            # Its catalog is built anyway so owner-fragment conflicts fail
            # population instead of remaining dependent on a later request.
            if (catalog.getLocale() != DataProviderPresentation::RootLocale) {
                catalogs += catalog;
            }
        }
        catalog_cache{domain} = catalogs;
        return catalogs;
    }

    private static addEmbeddingIdentity(reference<list<string>> lines,
            reference<hash<string, bool>> seen, auto value) {
        if (value.typeCode() != NT_STRING) {
            return;
        }
        string text = value.toString();
        if (text.val() && !seen{text}) {
            seen{text} = True;
            lines += text;
        }
    }

    private static bool addEmbeddingPresentation(
            reference<list<string>> lines,
            reference<hash<string, bool>> seen, hash<auto> record,
            int max_description_chars) {
        bool added = False;
        foreach string field in (("display_name", "short_desc", "desc")) {
            if (record{field}.typeCode() != NT_STRING) {
                continue;
            }
            string text = record{field}.toString();
            if (field == "desc") {
                if (!max_description_chars) {
                    continue;
                }
                if (text.length() > max_description_chars) {
                    text = text.substr(0, max_description_chars);
                }
            }
            if (text.val() && !seen{text}) {
                seen{text} = True;
                lines += text;
                added = True;
            }
        }
        return added;
    }
}
}
