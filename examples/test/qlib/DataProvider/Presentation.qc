# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.
#
# Permission is hereby granted, free of charge, to any person obtaining a
# copy of this software and associated documentation files (the "Software"),
# to deal in the Software without restriction, including without limitation
# the rights to use, copy, modify, merge, publish, distribute, sublicense,
# and/or sell copies of the Software, and to permit persons to whom the
# Software is furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
# FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
# DEALINGS IN THE SOFTWARE.

#! Fixture proving that presentation extraction does not resolve a dynamic/contextual type
class StaticPresentationDataField inherits QoreDataField {
    constructor(hash<auto> info) : QoreDataField(info) {
    }

    AbstractDataProviderType getType() {
        throw "DYNAMIC-TYPE-RESOLUTION-ERROR",
            "presentation extraction must not resolve dynamic types";
    }

    AbstractDataProviderType getDeclaredType() {
        return QoreDataField::getType();
    }
}

class PresentationBase inherits QUnit::Test {
    private {
        int part;
        const App = "メール";
        const Action = "送信";
        const Option = "宛先";
        const PathVar = "アカウント";
        const AllowedValue = "doručit";
        const CatalogApp = "処理元";
        const Domain = "test.data-provider.presentation";

        #! An option of an action of the app that describes its validation pattern
        const PatternOption = "jazyk";
        #! An option of an action of the app whose type has a field that describes its validation pattern
        const NestedPatternOption = "měna";
        const PatternDesc = "dvoupísmenný kód jazyka, například cs";
        const NestedPatternDesc = "třípísmenný kód měny, například CZK";

        #! The fixture module that registers an app whose options describe their validation patterns
        const PatternOwnerModule = "PresentationPatternOwner";
        const PatternOwnerApp = "QoreTestPatternProvider";
        const PatternOwnerAction = "set-language";
        const PatternOwnerDesc = "a two-letter language code, such as en";
        const PatternOwnerNestedDesc = "a three-letter currency code, such as EUR";

        #! The fixture module that registers an app whose descriptions contain documentation commands
        const MarkupOwnerModule = "PresentationMarkupOwner";
        const MarkupOwnerApp = "QoreTestMarkupProvider";

        #! The fixture module that registers an app whose three options reach one nested type
        const RekeyOwnerModule = "PresentationRekeyOwner";
        const RekeyOwnerApp = "QoreTestRekeyProvider";
        const RekeyOwnerAction = "send";
        const RekeyOwnerOptions = ("sender", "recipient", "courier");

        #! The fixture module that registers an app whose two options give one nested type two texts
        const RekeyConflictOwnerModule = "PresentationRekeyConflictOwner";
        const RekeyConflictOwnerApp = "QoreTestRekeyConflictProvider";
    }

    constructor(string name, int part) : Test(name, "1.0") {
        self.part = part;
        addPartCase(1, "technical identities produce stable catalog keys",
            \stableIdentityTest());
        addPartCase(1, "catalog projection is locale-aware and identity-safe",
            \localizedProjectionTest());
        addPartCase(1, "mirrored actions use explicit source-app presentation identity",
            \presentationCatalogAppTest());
        addPartCase(1, "catalog projection preserves literal braces",
            \literalPresentationTest());
        addPartCase(1, "owner fragments reject order-dependent conflicts",
            \ownerFragmentConflictTest());
        addPartCase(1, "catalog search paths shadow repeated owner layers",
            \catalogSearchPathShadowingTest());
        addPartCase(1, "composable catalog files are parsed exactly once",
            \catalogParseCountTest());
        addPartCase(1, "large provider catalogs share a bounded loader policy",
            \largeCatalogTest());
        addPartCase(1, "a discovery index is reused across catalogs",
            \catalogDiscoveryIndexTest());
        addPartCase(1, "domain catalogs share parsed catalog files",
            \domainCatalogBuilderTest());
        addPartCase(1, "requested locales resolving to the same catalog files share one load",
            \requestedLocaleCatalogTest());
        addPartCase(1, "catalog conflicts name the conflicting files",
            \catalogConflictReportTest());
        addPartCase(1, "source catalogs cover provider presentation metadata",
            \sourceCatalogTest());
        addPartCase(1, "source catalogs recursively cover nested option types",
            \nestedSourceCatalogTest());
        addPartCase(1, "source catalogs cover the type of the other fields of a hash",
            \otherFieldTypeSourceCatalogTest());
        addPartCase(1, "a nested type's texts have one identity whatever option or path reaches them",
            \actionScopedTypeIdentityTest());
        addPartCase(1, "a nested type's texts have one message per action",
            \actionScopedTypeMessageTest());
        addPartCase(1, "two options of one action cannot give one type identity two texts",
            \actionScopedTypeConflictTest());
        addPartCase(1, "message ids are described in clear text",
            \describeMessageIdTest());
        addPartCase(1, "a type's schema identity is part of its presentation identity",
            \schemaIdentityTest());
        addPartCase(1, "validation pattern descriptions are extracted and delivered translated",
            \validationPatternPresentationTest());
        addPartCase(1, "qore-data-provider-i18n extracts validation pattern descriptions",
            \validationPatternExtractionToolTest());
        addPartCase(1, "qore-data-provider-i18n rejects documentation commands in source texts",
            \markupExtractionToolTest());
        addPartCase(1, "qore-data-provider-i18n re-keys nested type texts to their per-action ids",
            \rekeySourceTreeToolTest());
        addPartCase(1, "qore-data-provider-i18n re-keys committed catalogs as it re-keys to extracted ones",
            \mechanicalRekeyToolTest());
        addPartCase(1, "qore-data-provider-i18n carries the translations of a renamed type from its action",
            \rekeyRenamedTypeToolTest());
        addPartCase(1, "qore-data-provider-i18n carries the translations of a type whose class changed",
            \rekeyChangedTypeClassToolTest(), (False,));
        addPartCase(1, "qore-data-provider-i18n carries the translations of a schema type whose identity named its class",
            \rekeyChangedTypeClassToolTest(), (True,));
        addPartCase(1, "qore-data-provider-i18n re-keys only the catalogs of the owners it is given",
            \rekeySelectedOwnerToolTest());
        addPartCase(1, "qore-data-provider-i18n re-keys nothing when texts conflict",
            \rekeyConflictToolTest());
        addPartCase(1, "qore-data-provider-i18n refuses re-key requests it does not support",
            \rekeyUsageToolTest());
        addPartCase(1, "qore-data-provider-i18n reports missing translations of standard and partial locales apart",
            \rekeyStandardAndPartialLocalesToolTest());
        addPartCase(1, "producer locale validation is metadata-only and comprehensive",
            \sourceLocaleInspectionTest());
        addPartCase(1, "the checked-in Qore source catalog is synchronized",
            \sourceCatalogSyncTest());
        addPartCase(1, "the checked-in provider locale projects exact identities",
            \checkedInLocaleCatalogTest());
        addPartCase(1, "missing translations never claim source prose is localized",
            \missingTranslationTest());
        addPartCase(1, "catalog discovery builds multilingual embedding context",
            \multilingualEmbeddingTest());
        addPartCase(1, "catalog checks reject stale translations without rejecting cognates",
            \sourceCatalogTranslationCheckTest());
        addPartCase(2, "all provider catalogs validate recursively", \catalogTreeTest());
        addPartCase(3, "source catalogs require every standard locale and every message", \sourceCatalogTreeTest());
        set_return_value(main());
    }

    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    private hash<auto> app() {
        return {
            "name": App,
            "display_name": "Poštovní služba",
            "short_desc": "Zpracovává poštu",
            "desc": "Poskytuje poštovní operace.",
            "presentation_catalog_domain": Domain,
            "presentation_source_locale": "cs-CZ",
        };
    }

    private hash<auto> action() {
        return {
            "app": App,
            "action": Action,
            "display_name": "Odeslat zprávu",
            "short_desc": "Odešle jednu zprávu",
            "desc": "Odešle zprávu přes vybraný účet.",
        };
    }

    private hash<auto> option() {
        return {
            "display_name": "Příjemce",
            "short_desc": "Adresa příjemce",
            "desc": "Technická adresa cílového příjemce.",
        };
    }

    private hash<auto> messages() {
        return {
            DataProviderPresentation::appMessageId(App, "display_name"):
                {"source": "Poštovní služba", "message": "メールサービス"},
            DataProviderPresentation::appMessageId(App, "short_desc"):
                {"source": "Zpracovává poštu", "message": "メールを処理します"},
            DataProviderPresentation::appMessageId(App, "desc"):
                {"source": "Poskytuje poštovní operace.", "message": "メール操作を提供します。"},
            DataProviderPresentation::actionMessageId(App, Action,
                "display_name"):
                {"source": "Odeslat zprávu", "message": "メッセージを送信"},
            DataProviderPresentation::actionMessageId(App, Action,
                "short_desc"):
                {"source": "Odešle jednu zprávu", "message": "1件のメッセージを送信します"},
            DataProviderPresentation::actionMessageId(App, Action, "desc"):
                {"source": "Odešle zprávu přes vybraný účet.",
                    "message": "選択したアカウントでメッセージを送信します。"},
            DataProviderPresentation::optionMessageId(App, Action, Option,
                "display_name"):
                {"source": "Příjemce", "message": "受信者"},
            DataProviderPresentation::optionMessageId(App, Action, Option,
                "short_desc"):
                {"source": "Adresa příjemce", "message": "受信者のアドレス"},
            DataProviderPresentation::optionMessageId(App, Action, Option,
                "desc"):
                {"source": "Technická adresa cílového příjemce.",
                    "message": "対象受信者の技術アドレス。"},
            DataProviderPresentation::allowedValueMessageId(App, Action,
                Option, AllowedValue, "display_name"):
                {"source": "Doručit", "message": "配信する"},
            DataProviderPresentation::allowedValueMessageId(App, Action,
                Option, AllowedValue, "short_desc"):
                {"source": "Doručí zprávu", "message": "メッセージを配信します"},
            DataProviderPresentation::allowedValueMessageId(App, Action,
                Option, AllowedValue, "desc"):
                {"source": "Zpráva bude doručena.", "message": "メッセージが配信されます。"},
        };
    }

    private sourceLocaleInspectionTest() {
        assertEq((), DataProviderPresentation::inspectSourceLocales(app(),
                (action(),)),
            "actions inherit a valid app source locale");

        hash<auto> missing_app = app();
        remove missing_app.presentation_source_locale;
        list<hash<auto>> missing =
            DataProviderPresentation::inspectSourceLocales(missing_app,
                (action(),));
        assertEq(2, missing.size(),
            "missing app metadata reports both affected presentations");
        assertEq(("app", "action"), map $1.scope, missing,
            "issues retain deterministic app-before-action order");
        assertEq(("source_locale_required", "source_locale_required"),
            map $1.reason, missing,
            "missing locale issues use stable reason codes");
        assertEq(Action, missing[1].action,
            "the action issue preserves its exact technical identity");

        hash<auto> invalid_app = app()
            + {"presentation_source_locale": "not a locale!"};
        hash<auto> explicit_action = action()
            + {"presentation_source_locale": "ja"};
        list<hash<auto>> invalid =
            DataProviderPresentation::inspectSourceLocales(invalid_app,
                (explicit_action,));
        assertEq(1, invalid.size(),
            "a valid action override is independent of an invalid app locale");
        assertEq("app", invalid[0].scope);
        assertEq("invalid_source_locale", invalid[0].reason);
        assertTrue(invalid[0].error.val(),
            "invalid locale diagnostics retain the structured exception code");

        hash<auto> invalid_action = action()
            + {"presentation_source_locale": "cs_looks_localized"};
        list<hash<auto>> action_issue =
            DataProviderPresentation::inspectSourceLocales(app(),
                (invalid_action,), False);
        assertEq(1, action_issue.size());
        assertEq("action", action_issue[0].scope);
        assertEq("invalid_source_locale", action_issue[0].reason,
            "locale validity never depends on lexical resemblance");
    }

    private string writeCatalog() {
        string root = make_tmp_dir("data-provider-presentation-");
        mkdir(root + DirSep + Domain);
        File file();
        file.open2(root + DirSep + Domain + DirSep + "ja.json", O_CREAT
            | O_WRONLY | O_TRUNC);
        file.write(make_json({
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ja": {"messages": messages()}},
        }));
        file.close();
        return root;
    }

    private hash<auto> arabicMessages() {
        return {
            DataProviderPresentation::appMessageId(App, "display_name"):
                {"source": "Poštovní služba", "message": "خدمة البريد"},
            DataProviderPresentation::appMessageId(App, "short_desc"):
                {"source": "Zpracovává poštu", "message": "تعالج البريد"},
            DataProviderPresentation::appMessageId(App, "desc"):
                {"source": "Poskytuje poštovní operace.",
                    "message": "توفر عمليات البريد."},
            DataProviderPresentation::actionMessageId(App, Action,
                "display_name"):
                {"source": "Odeslat zprávu", "message": "إرسال رسالة"},
            DataProviderPresentation::actionMessageId(App, Action,
                "short_desc"):
                {"source": "Odešle jednu zprávu",
                    "message": "ترسل رسالة واحدة"},
            DataProviderPresentation::actionMessageId(App, Action, "desc"):
                {"source": "Odešle zprávu přes vybraný účet.",
                    "message": "ترسل رسالة عبر الحساب المحدد."},
        };
    }

    private writeJson(string path, hash<auto> value) {
        File file();
        file.open2(path, O_CREAT | O_WRONLY | O_TRUNC);
        file.write(make_json(value));
        file.close();
    }

    private string sourceRoot() {
        string path = normalize_dir(dirname(get_script_path()));
        while (path.val()) {
            if (is_file(path + DirSep + "CMakeLists.txt")
                    && is_dir(path + DirSep + "qlib/DataProvider")) {
                return path;
            }
            string parent = dirname(path);
            if (parent == path) {
                break;
            }
            path = parent;
        }
        throw "TEST-ERROR", sprintf(
            "cannot locate the Qore source root above %y", get_script_path());
    }

    stableIdentityTest() {
        assertTrue(inlist("histogram", map $1.action,
                DataProviderActionCatalog::getActionsNoInit("Qore")),
            "the no-init action view exposes already-registered metadata");
        string domain = DataProviderPresentation::defaultCatalogDomain(App);
        assertTrue(regex(domain, "^data-provider\\.[A-Za-z0-9_-]+$"),
            "a non-Latin app has a path-safe catalog domain");
        assertEq(domain,
            DataProviderPresentation::defaultCatalogDomain(App),
            "catalog domain generation is deterministic");
        assertNeq(DataProviderPresentation::actionMessageId(App, Action,
                "display_name"),
            DataProviderPresentation::actionMessageId(App, Action + "。",
                "display_name"),
            "distinct Unicode technical identities cannot collide");
        assertNeq(DataProviderPresentation::allowedValueMessageId(App,
                Action, Option, 1, "display_name"),
            DataProviderPresentation::allowedValueMessageId(App, Action,
                Option, "1", "display_name"),
            "allowed-value identities include the exact scalar type");
        assertNeq(DataProviderPresentation::allowedValueMessageId(App,
                Action, Option, "GET", "display_name"),
            DataProviderPresentation::allowedValueMessageId(App, Action,
                Option, "PUT", "display_name"),
            "distinct allowed values cannot share a catalog identity");
        assertEq(NOTHING,
            DataProviderPresentation::allowedValueMessageId(App, Action,
                Option, {"complex": True}, "display_name"),
            "complex values do not acquire an unstable presentation id");
        assertThrows("DATA-PROVIDER-PRESENTATION-ERROR", sub () {
            DataProviderPresentation::appMessageId(App, "label");
        });
    }

    localizedProjectionTest() {
        string root = writeCatalog();
        on_exit remove_tree(root);
        DataProviderPresentationCatalog catalog(Domain, "ja-JP",
            {"search_path": (root,)});
        hash<auto> localized_app = catalog.projectApp(app());
        hash<auto> formats = {"default": {"plain": {"content": "body", "selector": "format",
            "selector_value": "Text", "eligible_when": {"option": "save", "equals": True}}}};
        hash<auto> localized_action = catalog.projectAction(app(), action() + {"message_formats": formats});
        assertEq(formats, localized_action.message_formats);
        hash<auto> localized_option = catalog.projectOption(app(), action(),
            Option, option());
        hash<auto> localized_value = catalog.projectAllowedValue(app(),
            action(), Option, {
                "value": AllowedValue,
                "display_name": "Doručit",
                "short_desc": "Doručí zprávu",
                "desc": "Zpráva bude doručena.",
            });

        assertEq(App, localized_app.name,
            "app technical identity is unchanged");
        assertEq(Action, localized_action.action,
            "action technical identity is unchanged");
        assertEq("メールサービス", localized_app.display_name);
        assertEq("メッセージを送信", localized_action.display_name);
        assertEq("受信者", localized_option.display_name);
        assertEq(AllowedValue, localized_value.value,
            "allowed-value technical identity is unchanged");
        assertEq("配信する", localized_value.display_name,
            "allowed-value presentation uses the locale catalog");
        assertEq("ja-JP", localized_action.presentation_language);
        assertEq("cs-CZ",
            localized_action.producer_presentation.language);
        assertEq("Odeslat zprávu",
            localized_action.producer_presentation.display_name);
        assertFalse(exists localized_action.presentation_incomplete,
            "complete locale projection is marked complete");

        hash<auto> changed_action = action() + {
            "display_name": "Nový název akce",
        };
        hash<auto> stale_projection = catalog.projectAction(app(),
            changed_action);
        assertEq(Action, stale_projection.display_name,
            "a translation with superseded source uses technical identity");
        assertTrue(stale_projection.presentation_incomplete,
            "a translation with superseded source is marked incomplete");
        assertEq("Nový název akce",
            stale_projection.producer_presentation.display_name,
            "current producer presentation remains separately available");

        DataProviderPresentationCatalog source_catalog(Domain, "cs",
            {"search_path": (root,)});
        hash<auto> source_action = source_catalog.projectAction(app(),
            action());
        assertEq("Odeslat zprávu", source_action.display_name,
            "a source-language regional fallback uses producer text");
        assertEq("cs-CZ", source_action.presentation_language);
    }

    presentationCatalogAppTest() {
        hash<auto> executable_app = app() + {
            "presentation_source_locale": "ja",
        };
        hash<auto> mirrored_action = action() + {
            "presentation_catalog_app": CatalogApp,
            "presentation_catalog_domain": Domain,
            "presentation_source_locale": "cs-CZ",
            "options": {
                Option: option() + {
                    "allowed_values": ({
                        "value": AllowedValue,
                        "display_name": "Doručit",
                    },),
                },
            },
        };
        string action_id = DataProviderPresentation::actionMessageId(
            CatalogApp, Action, "display_name");
        string action_short_id = DataProviderPresentation::actionMessageId(
            CatalogApp, Action, "short_desc");
        string action_desc_id = DataProviderPresentation::actionMessageId(
            CatalogApp, Action, "desc");
        string option_id = DataProviderPresentation::optionMessageId(
            CatalogApp, Action, Option, "display_name");
        string value_id = DataProviderPresentation::allowedValueMessageId(
            CatalogApp, Action, Option, AllowedValue, "display_name");
        hash<auto> alias_messages = {
            action_id: {
                "source": "Odeslat zprávu",
                "message": "転送されたメッセージを送信",
            },
            action_short_id: {
                "source": "Odešle jednu zprávu",
                "message": "転送されたメッセージを1件送信します",
            },
            action_desc_id: {
                "source": "Odešle zprávu přes vybraný účet.",
                "message": "選択したアカウントで転送されたメッセージを送信します。",
            },
            option_id: {
                "source": "Příjemce",
                "message": "転送先",
            },
            value_id: {
                "source": "Doručit",
                "message": "転送する",
            },
        };

        string root = make_tmp_dir("data-provider-presentation-alias-");
        on_exit remove_tree(root);
        mkdir(root + DirSep + Domain);
        writeJson(root + DirSep + Domain + DirSep + "ja.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ja": {"messages": alias_messages}},
        });

        DataProviderPresentationCatalog catalog(Domain, "ja",
            {"search_path": (root,)});
        hash<auto> projected_action = catalog.projectAction(executable_app,
            mirrored_action);
        hash<auto> projected_option = catalog.projectOption(executable_app,
            mirrored_action, Option, option());
        hash<auto> projected_value = catalog.projectAllowedValue(executable_app,
            mirrored_action, Option, {
                "value": AllowedValue,
                "display_name": "Doručit",
            });
        assertEq(App, projected_action.app,
            "catalog provenance cannot change the executable app identity");
        assertEq(Action, projected_action.action,
            "catalog provenance cannot change the executable action identity");
        assertEq("転送されたメッセージを送信",
            projected_action.display_name,
            "action presentation uses the explicit source-app identity");
        assertEq("cs-CZ", projected_action.producer_presentation.language,
            "action presentation uses the explicit source producer locale");
        assertEq("転送先", projected_option.display_name,
            "option presentation uses the explicit source-app identity");
        assertEq(AllowedValue, projected_value.value,
            "localized allowed values preserve the exact executable scalar");
        assertEq("転送する", projected_value.display_name,
            "allowed-value presentation uses the source-app identity");
        assertFalse(exists projected_action.presentation_incomplete,
            "the complete aliased projection is not marked incomplete");

        hash<string, hash<auto>> catalogs =
            DataProviderPresentation::buildSourceCatalogs(executable_app,
                (mirrored_action,));
        hash<auto> source_messages = catalogs{Domain}.locales.root.messages;
        assertTrue(exists source_messages{action_id},
            "source extraction emits the declared source-app action ID");
        assertTrue(exists source_messages{option_id},
            "source extraction emits the declared source-app option ID");
        assertTrue(exists source_messages{value_id},
            "source extraction emits the declared source-app value ID");
        assertFalse(exists source_messages{
                DataProviderPresentation::actionMessageId(App, Action,
                    "display_name")},
            "source extraction does not duplicate the executable app ID");

        DataProviderPresentationEmbeddingCatalog embedding(executable_app, {
            "search_path": (root,),
        });
        list<hash<auto>> documents =
            embedding.projectActionDocuments(mirrored_action);
        assertEq(2, documents.size(),
            "the aliased action contributes one translated locale document");
        assertEq("cs-CZ", documents[0].embedding_language,
            "canonical embedding language follows source presentation provenance");
        assertEq("ja", documents[1].embedding_language);
        assertTrue(documents[1].embedding_text.find(
                "転送されたメッセージを送信") >= 0,
            "embedding projection uses the same source-app provenance");
        assertTrue(documents[1].embedding_text.find(App) >= 0,
            "embedding routing retains the executable app identity");
    }

    literalPresentationTest() {
        const string Source = "Send {id: 123} to /users/{id}.";
        const string Translation = "{id: 123} を /users/{id} に送信します。";
        string root = make_tmp_dir("data-provider-presentation-literal-");
        on_exit remove_tree(root);
        mkdir(root + DirSep + Domain);
        string id = DataProviderPresentation::actionMessageId(App, Action,
            "desc");
        File file();
        file.open2(root + DirSep + Domain + DirSep + "ja.json", O_CREAT
            | O_WRONLY | O_TRUNC);
        file.write(make_json({
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ja": {"messages": {
                id: {"source": Source, "message": Translation},
            }}},
        }));
        file.close();

        DataProviderPresentationCatalog catalog(Domain, "ja",
            {"search_path": (root,)});
        hash<auto> source_action = action() + {"desc": Source};
        hash<auto> projected = catalog.projectAction(app(), source_action);
        assertEq(Translation, projected.desc,
            "provider prose treats JSON and path braces as literal text");
        assertEq(Source, projected.producer_presentation.desc,
            "literal producer prose is retained without escaping");
    }

    largeCatalogTest() {
        string root = make_tmp_dir("data-provider-presentation-large-");
        on_exit remove_tree(root);
        mkdir(root + DirSep + Domain);
        string path = root + DirSep + Domain + DirSep + "de.json";
        string id = DataProviderPresentation::actionMessageId(App, Action, "desc");
        # Two copies of an 8 MiB string plus JSON metadata exceed the generic loader's 16 MiB bound.
        string source = strmul("help", 2 * 1024 * 1024);
        hash<auto> messages = {id: {"source": source, "message": source}};
        writeJson(path, {"schema_version": I18n::get_catalog_schema_version(),
            "locales": {"de": {"messages": messages}}});
        # The general-purpose native loader retains its size bound.
        assertThrows("I18N-CATALOG-ERROR", sub () { I18n::load_native_catalog(path); });
        hash<auto> opts = {"search_path": (root,)};
        DataProviderPresentationCatalog catalog(Domain, "de", opts);
        assertEq(source.size(), catalog.lookupSourceMessage(id, source).size(),
            "provider projection accepts large schema catalogs within its explicit bound");
        auto inspection = DataProviderPresentation::inspectTranslationCatalogs(Domain, messages, opts);
        assertEq((), inspection.issues,
            "strict provider validation uses the same size bound as projection");
        auto catalogs = DataProviderPresentationCatalog::buildDomainCatalogs(Domain, ("de", "de-DE"), opts);
        assertEq(2, catalogs.size());
        assertEq(source.size(), catalogs[1].lookupSourceMessage(id, source).size(),
            "shared locale catalog construction accepts the same large file");
    }

    ownerFragmentConflictTest() {
        string root = make_tmp_dir("data-provider-presentation-fragments-");
        on_exit remove_tree(root);
        string root_dir = root + DirSep + Domain + DirSep + "root";
        mkdir(root + DirSep + Domain);
        mkdir(root_dir);
        string id = DataProviderPresentation::actionMessageId(App, Action,
            "display_name");
        hash<auto> entry = {
            "source": "Odeslat zprávu",
            "message": "Odeslat zprávu",
        };
        writeJson(root_dir + DirSep + "OwnerOne.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"root": {"messages": {id: entry}}},
        });
        writeJson(root_dir + DirSep + "OwnerTwo.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"root": {"messages": {id: entry}}},
        });

        DataProviderPresentationCatalog identical(Domain, "root",
            {"search_path": (root,)});
        assertEq("Odeslat zprávu",
            identical.projectAction(app(), action()).display_name,
            "structurally identical shared-domain contributions remain composable");

        writeJson(root_dir + DirSep + "OwnerTwo.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"root": {"messages": {
                id: {"source": "Jiný název", "message": "Jiný název"},
            }}},
        });
        assertThrows("DATA-PROVIDER-PRESENTATION-CATALOG-ERROR", sub () {
            DataProviderPresentationCatalog conflicting(Domain, "root",
                {"search_path": (root,)});
        }, NOTHING, "conflicting root owner fragments cannot depend on load order");
        assertThrows("DATA-PROVIDER-PRESENTATION-CATALOG-ERROR", sub () {
            DataProviderPresentationEmbeddingCatalog embedding(app(), {
                "search_path": (root,),
            });
            embedding.projectAction(action());
        }, NOTHING, "embedding population validates root owner fragments");

        unlink(root_dir + DirSep + "OwnerTwo.json");
        string ja_dir = root + DirSep + Domain + DirSep + "ja";
        mkdir(ja_dir);
        writeJson(ja_dir + DirSep + "OwnerOne.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ja": {"messages": {
                id: {"source": "Odeslat zprávu", "message": "メッセージを送信"},
            }}},
        });
        writeJson(ja_dir + DirSep + "OwnerTwo.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ja": {"messages": {
                id: {"source": "Odeslat zprávu", "message": "別の翻訳"},
            }}},
        });
        assertThrows("DATA-PROVIDER-PRESENTATION-CATALOG-ERROR", sub () {
            DataProviderPresentationCatalog conflicting(Domain, "ja",
                {"search_path": (root,)});
        }, NOTHING, "conflicting translated owner fragments cannot depend on load order");
    }

    catalogSearchPathShadowingTest() {
        string low = make_tmp_dir("data-provider-presentation-low-");
        on_exit remove_tree(low);
        string high = make_tmp_dir("data-provider-presentation-high-");
        on_exit remove_tree(high);
        string id = DataProviderPresentation::actionMessageId(App, Action,
            "display_name");

        mkdir(low + DirSep + Domain);
        mkdir(low + DirSep + Domain + DirSep + "ja");
        mkdir(high + DirSep + Domain);
        mkdir(high + DirSep + Domain + DirSep + "ja");
        writeJson(low + DirSep + Domain + DirSep + "ja"
                + DirSep + "OwnerOne.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ja": {"messages": {
                id: {"source": "Odeslat zprávu", "message": "古い翻訳"},
            }}},
        });
        writeJson(high + DirSep + Domain + DirSep + "ja"
                + DirSep + "OwnerOne.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ja": {"messages": {
                id: {"source": "Odeslat zprávu", "message": "新しい翻訳"},
            }}},
        });

        DataProviderPresentationCatalog owner_catalog(Domain, "ja", {
            "search_path": (low, high),
        });
        assertEq("新しい翻訳",
            owner_catalog.projectAction(app(), action()).display_name,
            "the highest-precedence installation of one owner is effective");

        writeJson(low + DirSep + Domain + DirSep + "ja.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ja": {"messages": {
                id: {"source": "Odeslat zprávu", "message": "古い直接翻訳"},
            }}},
        });
        writeJson(high + DirSep + Domain + ".ja.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ja": {"messages": {
                id: {"source": "Odeslat zprávu", "message": "新しい直接翻訳"},
            }}},
        });
        unlink(low + DirSep + Domain + DirSep + "ja"
            + DirSep + "OwnerOne.json");
        unlink(high + DirSep + Domain + DirSep + "ja"
            + DirSep + "OwnerOne.json");

        DataProviderPresentationCatalog direct_catalog(Domain, "ja", {
            "search_path": (low, high),
        });
        assertEq("新しい直接翻訳",
            direct_catalog.projectAction(app(), action()).display_name,
            "flat and nested direct layouts share one precedence layer");
    }

    catalogParseCountTest() {
        string root = make_tmp_dir("data-provider-presentation-parse-count-");
        on_exit remove_tree(root);
        mkdir(root + DirSep + Domain);
        string ja_dir = root + DirSep + Domain + DirSep + "ja";
        mkdir(ja_dir);
        string app_id = DataProviderPresentation::appMessageId(App,
            "display_name");
        string action_id = DataProviderPresentation::actionMessageId(App,
            Action, "display_name");
        string option_id = DataProviderPresentation::optionMessageId(App,
            Action, Option, "display_name");
        writeJson(root + DirSep + Domain + DirSep + "root.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"root": {"messages": {
                app_id: {"source": "Poštovní služba",
                    "message": "Poštovní služba"},
            }}},
        });
        # Distinct owners contribute disjoint ids for the same locale, so the
        # catalog composes more than one file per locale layer.
        writeJson(root + DirSep + Domain + DirSep + "ja.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ja": {"messages": {
                app_id: messages(){app_id},
            }}},
        });
        writeJson(ja_dir + DirSep + "OwnerOne.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ja": {"messages": {
                action_id: messages(){action_id},
            }}},
        });
        writeJson(ja_dir + DirSep + "OwnerTwo.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ja": {"messages": {
                option_id: messages(){option_id},
            }}},
        });

        hash<auto> discovery_opts = {"search_path": (root,)};
        list<string> files = I18n::discover_catalog_files(Domain, "ja",
            discovery_opts);
        assertEq(4, files.size(),
            "the catalog under test composes four independent files");

        int before = I18n::get_catalog_file_parse_count();
        DataProviderPresentationCatalog catalog(Domain, "ja",
            discovery_opts);
        assertEq(files.size(),
            I18n::get_catalog_file_parse_count() - before,
            "collision validation and catalog construction share one parse "
                "per discovered file");

        # Without a per-file counter the assertion above could also be
        # satisfied by a single increment per catalog, so prove the counter
        # itself is per file.
        before = I18n::get_catalog_file_parse_count();
        foreach string path in (files) {
            I18n::load_native_catalog(path);
        }
        assertEq(files.size(),
            I18n::get_catalog_file_parse_count() - before,
            "each native catalog file load is counted exactly once");

        # Every parsed layer must still reach the composed catalog.
        assertEq("メールサービス", catalog.projectApp(app()).display_name,
            "the direct locale layer is composed");
        assertEq("メッセージを送信",
            catalog.projectAction(app(), action()).display_name,
            "the first owner fragment is composed");
        assertEq("受信者", catalog.projectOption(app(), action(), Option,
                option()).display_name,
            "the second owner fragment is composed");

        before = I18n::get_catalog_file_parse_count();
        DataProviderPresentationCatalog empty(Domain, "ja",
            {"search_path": ()});
        assertEq(0, I18n::get_catalog_file_parse_count() - before,
            "a catalog with no discovered files parses nothing");
        assertEq(Action,
            empty.projectAction(app(), action()).display_name,
            "an empty catalog falls back to the exact technical identity");
    }

    catalogDiscoveryIndexTest() {
        string root = make_tmp_dir("data-provider-presentation-index-");
        on_exit remove_tree(root);
        mkdir(root + DirSep + Domain);
        writeJson(root + DirSep + Domain + DirSep + "ja.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ja": {"messages": messages()}},
        });
        writeJson(root + DirSep + Domain + DirSep + "ar-EG.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ar-EG": {"messages": arabicMessages()}},
        });

        hash<auto> discovery_opts = {"search_path": (root,)};
        list<string> locales = ("ja", "ar-EG", "sk");
        I18n::CatalogDiscoveryIndex discovery_index();
        foreach string locale in (locales) {
            DataProviderPresentationCatalog direct(Domain, locale,
                discovery_opts);
            DataProviderPresentationCatalog indexed(Domain, locale,
                discovery_opts, discovery_index);
            assertEq(direct.projectAction(app(), action()),
                indexed.projectAction(app(), action()),
                sprintf("an indexed %y catalog projects identical "
                    "presentation", locale));
        }

        int scans = discovery_index.getDirectoryScanCount();
        assertGt(0, scans, "building the catalogs read catalog directories");
        foreach string locale in (locales) {
            DataProviderPresentationCatalog repeated(Domain, locale,
                discovery_opts, discovery_index);
            assertEq(locale == "ar-EG" ? "ar-EG" : locale,
                repeated.getLocale(),
                "a repeated catalog keeps its requested locale");
        }
        assertEq(scans, discovery_index.getDirectoryScanCount(),
            "rebuilding the same catalogs reads no catalog directory again");

        # embedding population builds one catalog per discovered locale and
        # must reuse one index for the whole population
        DataProviderPresentationEmbeddingCatalog embedding(app(),
            discovery_opts);
        hash<auto> document = embedding.projectAction(action());
        assertEq("mul", document.embedding_language,
            "the population still discovers every installed locale");
        assertTrue(document.embedding_text.find("メッセージを送信") >= 0,
            "the population still projects translated presentation");
    }

    domainCatalogBuilderTest() {
        string root = make_tmp_dir("data-provider-presentation-builder-");
        on_exit remove_tree(root);
        string domain_dir = root + DirSep + Domain;
        mkdir(domain_dir);
        mkdir(domain_dir + DirSep + "ja");
        string display_id = DataProviderPresentation::actionMessageId(App,
            Action, "display_name");
        string desc_id = DataProviderPresentation::actionMessageId(App,
            Action, "desc");
        writeJson(domain_dir + DirSep + "root.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"root": {"messages": {
                display_id: {"source": "Odeslat zprávu",
                    "message": "Odeslat zprávu"},
            }}},
        });
        writeJson(domain_dir + DirSep + "ja.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ja": {"messages": {
                display_id: {"source": "Odeslat zprávu",
                    "message": "メッセージを送信"},
            }}},
        });
        writeJson(domain_dir + DirSep + "ja" + DirSep + "OwnerOne.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ja": {"messages": {
                desc_id: {"source": "Odešle zprávu přes vybraný účet.",
                    "message": "メッセージを送信します。"},
            }}},
        });
        writeJson(domain_dir + DirSep + "pt.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"pt": {"messages": {
                display_id: {"source": "Odeslat zprávu",
                    "message": "Enviar mensagem"},
            }}},
        });
        writeJson(domain_dir + DirSep + "pt-BR.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"pt-BR": {"messages": {
                desc_id: {"source": "Odešle zprávu přes vybraný účet.",
                    "message": "Envia a mensagem."},
            }}},
        });

        hash<auto> discovery_opts = {"search_path": (root,)};
        # sk has no catalog, ja is requested twice, and pt_BR is not canonical
        list<string> locales = ("root", "ja", "pt", "pt_BR", "sk", "ja");
        list<string> canonical = ("root", "ja", "pt", "pt-BR", "sk", "ja");

        list<DataProviderPresentationCatalog> direct = ();
        int before = I18n::get_catalog_file_parse_count();
        foreach string locale in (locales) {
            direct += new DataProviderPresentationCatalog(Domain, locale,
                discovery_opts);
        }
        int direct_parses = I18n::get_catalog_file_parse_count() - before;

        before = I18n::get_catalog_file_parse_count();
        list<DataProviderPresentationCatalog> built =
            DataProviderPresentationCatalog::buildDomainCatalogs(Domain,
                locales, discovery_opts);
        int built_parses = I18n::get_catalog_file_parse_count() - before;

        assertEq(5, built_parses, "each of the five catalog files is parsed "
            "once although root.json, pt.json, and the ja files are shared");
        assertEq(13, direct_parses, "building each catalog separately parses "
            "the shared files again for every locale");
        assertEq(canonical, (map $1.getLocale(), built),
            "one catalog per requested locale in request order");
        foreach DataProviderPresentationCatalog catalog in (built) {
            assertEq(direct[$#].projectAction(app(), action()),
                catalog.projectAction(app(), action()),
                sprintf("the %y catalog projects the same presentation as its "
                    "separately built catalog", canonical[$#]));
        }
        assertEq("メッセージを送信", built[1].projectAction(app(),
            action()).display_name, "the direct locale catalog is composed");
        assertEq("メッセージを送信します。", built[1].projectAction(app(),
            action()).desc, "owner fragments are composed");
        hash<auto> pt_br = built[3].projectAction(app(), action());
        assertEq("Enviar mensagem", pt_br.display_name,
            "a regional catalog falls back to its shared base-language file");
        assertEq("Envia a mensagem.", pt_br.desc,
            "a regional catalog composes its own file");

        # the streaming form hands over the same catalogs in request order with
        # the same single parse of every file
        list<string> streamed_locales = ();
        list<hash<auto>> streamed_projections = ();
        before = I18n::get_catalog_file_parse_count();
        DataProviderPresentationCatalog::forEachDomainCatalog(Domain, locales,
            sub (DataProviderPresentationCatalog catalog) {
                streamed_locales += catalog.getLocale();
                streamed_projections += catalog.projectAction(app(), action());
            }, discovery_opts);
        assertEq(5, I18n::get_catalog_file_parse_count() - before,
            "streaming parses each catalog file once");
        assertEq(canonical, streamed_locales,
            "streaming visits the requested locales in order");
        assertEq((map $1.projectAction(app(), action()), built),
            streamed_projections,
            "streamed catalogs project the same presentation");

        # an exception thrown by the consumer stops the build
        int consumed = 0;
        assertThrows("CONSUMER-ERROR", sub () {
            DataProviderPresentationCatalog::forEachDomainCatalog(Domain,
                locales, sub (DataProviderPresentationCatalog catalog) {
                    if (++consumed == 2) {
                        throw "CONSUMER-ERROR", catalog.getLocale();
                    }
                }, discovery_opts);
        }, NOTHING, "a consumer exception is propagated");
        assertEq(2, consumed, "no catalog is built after the consumer fails");

        # a caller-supplied index serves every discovery of the call
        I18n::CatalogDiscoveryIndex discovery_index();
        DataProviderPresentationCatalog::buildDomainCatalogs(Domain, locales,
            discovery_opts, discovery_index);
        int scans = discovery_index.getDirectoryScanCount();
        assertGt(0, scans, "the build read catalog directories");
        DataProviderPresentationCatalog::buildDomainCatalogs(Domain, locales,
            discovery_opts, discovery_index);
        assertEq(scans, discovery_index.getDirectoryScanCount(),
            "a repeated build through the same index reads no directory "
                "again");

        assertEq((), DataProviderPresentationCatalog::buildDomainCatalogs(
            Domain, (), discovery_opts), "no locales build no catalogs");
        assertThrows("I18N-LOCALE-ERROR",
            \DataProviderPresentationCatalog::buildDomainCatalogs(),
            (Domain, ("ja", "not a locale!"), discovery_opts),
            "an invalid locale is rejected");
    }

    requestedLocaleCatalogTest() {
        string root = make_tmp_dir("data-provider-presentation-requested-");
        on_exit remove_tree(root);
        string domain_dir = root + DirSep + Domain;
        mkdir(domain_dir);
        mkdir(domain_dir + DirSep + "es");
        string display_id = DataProviderPresentation::actionMessageId(App,
            Action, "display_name");
        string desc_id = DataProviderPresentation::actionMessageId(App,
            Action, "desc");
        writeJson(domain_dir + DirSep + "root.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"root": {"messages": {
                display_id: {"source": "Odeslat zprávu",
                    "message": "Odeslat zprávu"},
            }}},
        });
        writeJson(domain_dir + DirSep + "es.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"es": {"messages": {
                display_id: {"source": "Odeslat zprávu",
                    "message": "Enviar mensaje"},
            }}},
        });
        writeJson(domain_dir + DirSep + "es" + DirSep + "OwnerOne.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"es": {"messages": {
                desc_id: {"source": "Odešle zprávu přes vybraný účet.",
                    "message": "Envía el mensaje."},
            }}},
        });
        writeJson(domain_dir + DirSep + "pt.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"pt": {"messages": {
                display_id: {"source": "Odeslat zprávu",
                    "message": "Enviar mensagem"},
            }}},
        });
        writeJson(domain_dir + DirSep + "pt-BR.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"pt-BR": {"messages": {
                desc_id: {"source": "Odešle zprávu přes vybraný účet.",
                    "message": "Envia a mensagem."},
            }}},
        });
        hash<auto> discovery_opts = {"search_path": (root,)};

        # the regional variants of es have no layer of their own
        list<string> es_files =
            DataProviderPresentationCatalog::getEffectiveCatalogFiles(Domain,
                "es", discovery_opts);
        assertEq(3, es_files.size(), "root.json, es.json, and the es owner "
            "fragment");
        foreach string locale in (("es-ES", "es_MX", "es-MX")) {
            assertEq(es_files,
                DataProviderPresentationCatalog::getEffectiveCatalogFiles(
                    Domain, locale, discovery_opts),
                sprintf("%y resolves to the es files", locale));
        }
        list<string> pt_br_files =
            DataProviderPresentationCatalog::getEffectiveCatalogFiles(Domain,
                "pt-BR", discovery_opts);
        list<string> pt_files =
            DataProviderPresentationCatalog::getEffectiveCatalogFiles(Domain,
                "pt", discovery_opts);
        assertEq(3, pt_br_files.size(), "pt-BR adds its own layer to pt");
        assertEq(pt_files, pt_br_files[0..1], "pt-BR falls back to the pt "
            "layers first");
        assertEq((), DataProviderPresentationCatalog::getEffectiveCatalogFiles(
            "test.data-provider.presentation.missing", "es", discovery_opts),
            "a domain without a catalog has no files");

        # the es files are parsed once for all three locales
        int before = I18n::get_catalog_file_parse_count();
        DataProviderPresentationCatalog es(Domain, "es", discovery_opts);
        assertEq(3, I18n::get_catalog_file_parse_count() - before,
            "the es catalog parses its three files");
        assertEq(Domain, es.getDomain());
        assertEq(es_files, es.getCatalogFiles());
        before = I18n::get_catalog_file_parse_count();
        DataProviderPresentationCatalog es_es = es.forRequestedLocale("es-ES");
        DataProviderPresentationCatalog es_mx = es.forRequestedLocale("es_MX");
        assertEq(0, I18n::get_catalog_file_parse_count() - before,
            "catalogs for other requested locales parse no file");
        assertEq("es-ES", es_es.getLocale());
        assertEq("es-MX", es_mx.getLocale(), "the requested locale is "
            "canonicalized");
        assertEq(es_files, es_mx.getCatalogFiles());
        assertEq(Domain, es_mx.getDomain());
        assertTrue(es.forRequestedLocale("es") == es,
            "the catalog's own locale returns the catalog");
        assertTrue(es_mx.forRequestedLocale("es-MX") == es_mx);

        # a derived catalog projects exactly as a catalog constructed for its
        # locale, including the locale it reports
        foreach DataProviderPresentationCatalog derived in ((es_es, es_mx)) {
            DataProviderPresentationCatalog constructed(Domain,
                derived.getLocale(), discovery_opts);
            hash<auto> projected = derived.projectAction(app(), action());
            assertEq(constructed.projectAction(app(), action()), projected,
                derived.getLocale());
            assertEq(constructed.projectApp(app()), derived.projectApp(app()),
                derived.getLocale());
            assertEq(derived.getLocale(), projected.presentation_language);
            assertEq("Enviar mensaje", projected.display_name);
            assertEq("Envía el mensaje.", projected.desc);
        }
        # a derived catalog derives further catalogs from the same messages
        before = I18n::get_catalog_file_parse_count();
        assertEq("es-419", es_mx.forRequestedLocale("es-419").getLocale());
        assertEq(0, I18n::get_catalog_file_parse_count() - before);

        # a locale resolving to other files is rejected without parsing any
        # file
        before = I18n::get_catalog_file_parse_count();
        *hash<ExceptionInfo> ex = catchException(sub () {
            es.forRequestedLocale("pt");
        });
        assertEq("DATA-PROVIDER-PRESENTATION-CATALOG-MISMATCH", ex.err);
        assertEq({
            "locale": "pt",
            "files": pt_files,
            "catalog_files": es_files,
        }, ex.arg);
        DataProviderPresentationCatalog pt(Domain, "pt", discovery_opts);
        before = I18n::get_catalog_file_parse_count();
        ex = catchException(sub () {
            pt.forRequestedLocale("pt-BR");
        });
        assertEq("DATA-PROVIDER-PRESENTATION-CATALOG-MISMATCH", ex.err,
            "a regional locale with a layer of its own is rejected");
        assertEq(pt_br_files, ex.arg.files);
        assertEq(0, I18n::get_catalog_file_parse_count() - before,
            "a rejected locale parses no file");
        assertThrows("I18N-LOCALE-ERROR", \es.forRequestedLocale(),
            ("not a locale!",), "an invalid locale is rejected");
        assertThrows("I18N-LOCALE-ERROR",
            \DataProviderPresentationCatalog::getEffectiveCatalogFiles(),
            (Domain, "not a locale!", discovery_opts));

        # locales without any layer of their own share the root catalog
        DataProviderPresentationCatalog root_catalog(Domain, "root",
            discovery_opts);
        DataProviderPresentationCatalog sk = root_catalog.forRequestedLocale(
            "sk");
        assertEq("sk", sk.getLocale());
        DataProviderPresentationCatalog constructed_sk(Domain, "sk",
            discovery_opts);
        assertEq(constructed_sk.projectAction(app(), action()),
            sk.projectAction(app(), action()), "a locale without a catalog "
            "projects as its constructed catalog");

        # catalogs built for several locales at once derive catalogs too
        list<DataProviderPresentationCatalog> built =
            DataProviderPresentationCatalog::buildDomainCatalogs(Domain,
                ("es", "pt-BR"), discovery_opts);
        assertEq(es_files, built[0].getCatalogFiles());
        assertEq(pt_br_files, built[1].getCatalogFiles());
        assertEq(Domain, built[1].getDomain());
        before = I18n::get_catalog_file_parse_count();
        assertEq(es_es.projectAction(app(), action()),
            built[0].forRequestedLocale("es-ES").projectAction(app(),
                action()));
        assertEq(0, I18n::get_catalog_file_parse_count() - before);

        # the derived catalog's discovery reuses a caller-supplied index
        I18n::CatalogDiscoveryIndex discovery_index();
        DataProviderPresentationCatalog::getEffectiveCatalogFiles(Domain,
            "es-AR", discovery_opts, discovery_index);
        int scans = discovery_index.getDirectoryScanCount();
        assertGt(0, scans);
        es.forRequestedLocale("es-AR", discovery_index);
        assertEq(scans, discovery_index.getDirectoryScanCount(),
            "the derived catalog read no catalog directory again");
    }

    catalogConflictReportTest() {
        string root = make_tmp_dir("data-provider-presentation-conflict-");
        on_exit remove_tree(root);
        string domain_dir = root + DirSep + Domain;
        string ja_dir = domain_dir + DirSep + "ja";
        mkdir(domain_dir);
        mkdir(ja_dir);
        string id = DataProviderPresentation::actionMessageId(App, Action,
            "display_name");
        writeJson(domain_dir + DirSep + "root.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"root": {"messages": {
                id: {"source": "Odeslat zprávu", "message": "Odeslat zprávu"},
            }}},
        });
        string owner_one = ja_dir + DirSep + "OwnerOne.json";
        string owner_two = ja_dir + DirSep + "OwnerTwo.json";
        writeJson(owner_one, {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ja": {"messages": {
                id: {"source": "Odeslat zprávu", "message": "メッセージを送信"},
            }}},
        });
        writeJson(owner_two, {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ja": {"messages": {
                id: {"source": "Odeslat zprávu", "message": "別の翻訳"},
            }}},
        });
        hash<auto> discovery_opts = {"search_path": (root,)};
        string desc = sprintf("provider catalog files %y and %y conflict for "
            "locale %y message id %y", owner_one, owner_two, "ja", id);
        hash<auto> arg = {
            "locale": "ja",
            "id": id,
            "files": (owner_one, owner_two),
        };

        *hash<ExceptionInfo> ex = catchException(sub () {
            DataProviderPresentationCatalog catalog(Domain, "ja",
                discovery_opts);
        });
        assertEq("DATA-PROVIDER-PRESENTATION-CATALOG-ERROR", ex.err);
        assertEq(desc, ex.desc);
        assertEq(arg, ex.arg);

        ex = catchException(sub () {
            DataProviderPresentationCatalog::buildDomainCatalogs(Domain,
                ("root", "ja"), discovery_opts);
        });
        assertEq("DATA-PROVIDER-PRESENTATION-CATALOG-ERROR", ex.err,
            "the domain builder rejects the same conflict");
        assertEq(desc, ex.desc);
        assertEq(arg, ex.arg);

        # root and ja define the same id for different locales, which is not a
        # conflict
        unlink(owner_two);
        list<DataProviderPresentationCatalog> catalogs =
            DataProviderPresentationCatalog::buildDomainCatalogs(Domain,
                ("root", "ja"), discovery_opts);
        assertEq("メッセージを送信",
            catalogs[1].projectAction(app(), action()).display_name);

        # one file can collide with itself through locale keys that name the
        # same locale
        string direct = domain_dir + DirSep + "pt-BR.json";
        writeJson(direct, {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {
                "pt_BR": {"messages": {
                    id: {"source": "Odeslat zprávu", "message": "Enviar"},
                }},
                "pt-BR": {"messages": {
                    id: {"source": "Odeslat zprávu", "message": "Mandar"},
                }},
            },
        });
        ex = catchException(sub () {
            DataProviderPresentationCatalog catalog(Domain, "pt-BR",
                discovery_opts);
        });
        assertEq("DATA-PROVIDER-PRESENTATION-CATALOG-ERROR", ex.err);
        assertEq(sprintf("provider catalog file %y defines locale %y message "
            "id %y more than once with different content", direct, "pt-BR",
            id), ex.desc);
        assertEq({"locale": "pt-BR", "id": id, "files": (direct, direct)},
            ex.arg);
    }

    private *hash<ExceptionInfo> catchException(code c) {
        try {
            c();
        } catch (hash<ExceptionInfo> ex) {
            return ex;
        }
    }

    sourceCatalogTest() {
        hash<DataProviderPathVarInfo> path_var =
            <DataProviderPathVarInfo>{
                "display_name": "Účet",
                "short_desc": "Cílový účet",
                "desc": "Technický identifikátor cílového účtu.",
                "example_value": "primary",
            };
        hash<auto> source_action = action() + {
            "path_vars": {
                PathVar: path_var,
            },
            "options": {
                Option: option() + {
                    "allowed_values": ({
                        "value": AllowedValue,
                        "display_name": "Doručit",
                        "short_desc": "Doručí zprávu",
                        "desc": "Zpráva bude doručena.",
                    },),
                },
            },
        };
        hash<string, hash<auto>> catalogs =
            DataProviderPresentation::buildSourceCatalogs(app(),
                (source_action,));
        assertEq((Domain,), sort(keys catalogs),
            "the app-owned catalog domain contains the action metadata");
        hash<auto> source_messages =
            catalogs{Domain}.locales.root.messages;
        assertEq("Poštovní služba",
            source_messages{
                DataProviderPresentation::appMessageId(App,
                    "display_name")}.source,
            "the root catalog preserves app source text");
        assertEq("Odeslat zprávu",
            source_messages{
                DataProviderPresentation::actionMessageId(App, Action,
                    "display_name")}.source,
            "the root catalog preserves action source text");
        assertEq("Příjemce",
            source_messages{
                DataProviderPresentation::optionMessageId(App, Action,
                    Option, "display_name")}.source,
            "the root catalog preserves option source text");
        assertEq("Účet",
            source_messages{
                DataProviderPresentation::optionMessageId(App, Action,
                    PathVar, "display_name")}.source,
            "typed path variables contribute presentation without requiring action-option members");
        assertEq("Doručit",
            source_messages{
                DataProviderPresentation::allowedValueMessageId(App,
                    Action, Option, AllowedValue,
                    "display_name")}.source,
            "the root catalog preserves static allowed-value source text");

        hash<string, hash<auto>> action_only_catalogs =
            DataProviderPresentation::buildSourceCatalogs(app(),
                (source_action,), False);
        hash<auto> action_only_messages =
            action_only_catalogs{Domain}.locales.root.messages;
        assertFalse(exists action_only_messages{
                DataProviderPresentation::appMessageId(App,
                    "display_name")},
            "an action-only module does not duplicate app-owned presentation");
        assertTrue(exists action_only_messages{
                DataProviderPresentation::actionMessageId(App, Action,
                    "display_name")},
            "an action-only module retains its action presentation");

        assertThrows("DATA-PROVIDER-PRESENTATION-CATALOG-ERROR", sub () {
            DataProviderPresentation::buildSourceCatalogs(app(),
                (source_action + {"app": "別のアプリ"},));
        }, NOTHING, "source extraction rejects cross-app action metadata");
    }

    #! A hash keyed by names that its user chooses describes its values with the type of its other fields
    otherFieldTypeSourceCatalogTest() {
        HashDataType entry("KeyedEntry");
        entry.addField(new QoreDataField(<auto>{
            "name": "alias",
            "display_name": "Alias",
            "short_desc": "Alias záznamu",
            "desc": "Jeden alias záznamu.",
            "type": new QoreStringDataType(),
        }));
        # the option's values are keyed by names, and their values by names again
        HashDataType by_value(AutoHashType, "EntriesByValue");
        by_value.setDefaultOtherFieldType(entry);
        HashDataType by_kind(AutoHashOrNothingType, "EntriesByKind");
        by_kind.setDefaultOtherFieldType(by_value);
        hash<auto> source_action = action() + {
            "options": {
                Option: option() + {"type": by_kind},
            },
        };
        hash<auto> source_messages =
            DataProviderPresentation::buildSourceCatalogs(app(),
                (source_action,)){Domain}.locales.root.messages;
        assertEq("Alias záznamu", source_messages{
                DataProviderPresentation::nestedFieldMessageId(App, Action,
                    Option, ("alias",), "short_desc")}.source,
            "a field of the type of a hash's other fields is extracted under the option");
        assertEq("Alias", source_messages{
                DataProviderPresentation::nestedFieldMessageId(App, Action,
                    Option, ("alias",), "display_name")}.source);

        # a recursive type of other fields ends
        HashDataType tree(AutoHashType, "Tree");
        tree.setDefaultOtherFieldType(tree);
        source_action.options{Option}.type = tree;
        assertEq("hash", DataProviderPresentation::buildSourceCatalogs(app(), (source_action,)).type());
    }

    nestedSourceCatalogTest() {
        QoreDataField choice(<auto>{
            "name": "mode",
            "display_name": "Režim",
            "short_desc": "Režim zpracování",
            "desc": "Určuje režim zpracování.",
            "type": new QoreStringDataType(),
            "allowed_values": (<AllowedValueInfo>{
                "value": "fast",
                "display_name": "Rychlý",
                "short_desc": "Rychlé zpracování",
                "desc": "Použije rychlý režim.",
            },),
        });
        StaticPresentationDataField dynamic_leaf(<auto>{
            "name": "dynamic_leaf",
            "display_name": "Statický popisek",
            "short_desc": "Popisek bez dynamického typu",
            "desc": "Katalog čte deklarovaný typ bez kontextu.",
            "type": new QoreStringDataType(),
        });
        HashDataType item("NestedItem", {
            "mode": choice,
            "dynamic_leaf": dynamic_leaf,
        });
        ListDataType items(item);
        QoreDataField items_field(<auto>{
            "name": "items",
            "display_name": "Položky",
            "short_desc": "Položky požadavku",
            "desc": "Položky, které se zpracují.",
            "type": items,
        });
        HashDataType body("NestedBody", {"items": items_field});
        string body_identity
            = DataProviderPresentation::typePresentationIdentity(body);
        string item_identity
            = DataProviderPresentation::actionTypePresentationIdentity(Action, item);
        # The same branch is deliberately present twice. Identical union paths
        # must coalesce rather than acquire order-dependent branch ids.
        QoreUnionDataType union((body, body));
        hash<auto> source_action = action() + {
            "options": {
                Option: option() + {"type": union},
            },
        };
        hash<auto> source_messages =
            DataProviderPresentation::buildSourceCatalogs(app(),
                (source_action,)){Domain}.locales.root.messages;
        assertEq("Položky", source_messages{
                DataProviderPresentation::nestedFieldMessageId(App, Action,
                    Option, ("items",), "display_name",
                    (body_identity,))}.source,
            "a field nested directly in an option type is extracted");
        assertEq("Režim zpracování", source_messages{
                DataProviderPresentation::typeFieldMessageId(App,
                    item_identity, "mode", "short_desc")}.source,
            "fields in reusable deeper types use an action-scoped id");
        assertEq("Rychlý", source_messages{
                DataProviderPresentation::typeAllowedValueMessageId(App,
                    item_identity, "mode", "fast",
                    "display_name")}.source,
            "allowed values on nested fields are extracted");
        assertEq("Statický popisek", source_messages{
                DataProviderPresentation::typeFieldMessageId(App,
                    item_identity, "dynamic_leaf",
                    "display_name")}.source,
            "catalog extraction uses the declared type without resolving a dynamic type");

        string nested_id = DataProviderPresentation::nestedFieldMessageId(
            App, Action, Option, ("items",), "display_name",
            (body_identity,));
        string type_id = DataProviderPresentation::typeFieldMessageId(App,
            item_identity, "mode", "short_desc");
        string value_id =
            DataProviderPresentation::typeAllowedValueMessageId(App,
                item_identity, "mode", "fast",
                "display_name");
        string root = make_tmp_dir("data-provider-nested-presentation-");
        on_exit remove_tree(root);
        mkdir(root + DirSep + Domain);
        writeJson(root + DirSep + Domain + DirSep + "ja.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ja": {"messages": {
                nested_id: {
                    "source": "Položky",
                    "message": "項目",
                },
                type_id: {
                    "source": "Režim zpracování",
                    "message": "処理モード",
                },
                value_id: {
                    "source": "Rychlý",
                    "message": "高速",
                },
            }}},
        });
        DataProviderPresentationCatalog nested_catalog(Domain, "ja", {
            "search_path": (root,),
        });
        hash<auto> projected_nested = nested_catalog.projectNestedField(
            app(), source_action, Option, ("items",),
            (body_identity,),
            items_field.getPresentationInfo());
        assertEq("項目", projected_nested.display_name,
            "a translated first-layer nested field is projected");
        hash<auto> projected_type = nested_catalog.projectTypeField(app(),
            source_action, item_identity, "mode",
            choice.getPresentationInfo());
        assertEq("処理モード", projected_type.short_desc,
            "a translated reusable-type field is projected");
        hash<auto> projected_value = nested_catalog.projectTypeAllowedValue(
            app(), source_action, item_identity, "mode",
            choice.getAllowedValues()[0], False);
        assertEq("高速", projected_value.display_name,
            "a translated nested allowed value is projected");
        assertEq(DataProviderPresentation::optionMessageId(App, Action,
                Option, "display_name"),
            "app.44Oh44O844Or.action.6YCB5L-h.option.5a6b5YWI.display_name",
            "existing top-level option ids remain unchanged");

        HashDataType recursive("RecursivePresentationType");
        recursive.addField(new QoreDataField("self", "Rekurzivní větev",
            recursive));
        source_action.options{Option}.type = recursive;
        source_messages = DataProviderPresentation::buildSourceCatalogs(
            app(), (source_action,)){Domain}.locales.root.messages;
        assertTrue(exists source_messages{
                DataProviderPresentation::nestedFieldMessageId(App, Action,
                    Option, ("self",), "display_name")},
            "the field closing a recursive edge remains visible");
        assertFalse(exists source_messages{
                DataProviderPresentation::nestedFieldMessageId(App, Action,
                    Option, ("self", "self"), "display_name")},
            "path-local cycle detection stops the recursive edge");

        HashDataType deep_left_child("DeepUnionChild", {
            "value": new QoreDataField(<auto>{
                "name": "value",
                "display_name": "Hodnota vlevo",
                "type": new QoreStringDataType(),
            }),
        });
        HashDataType deep_right_child("DeepUnionChild", {
            "value": new QoreDataField(<auto>{
                "name": "value",
                "display_name": "Hodnota vpravo",
                "type": new QoreStringDataType(),
            }),
        });
        HashDataType deep_left_branch("DeepUnionLeft", {
            "child": new QoreDataField("child", "Levý potomek",
                deep_left_child),
        });
        HashDataType deep_right_branch("DeepUnionRight", {
            "child": new QoreDataField("child", "Pravý potomek",
                deep_right_child),
        });
        HashDataType deep_union_container("DeepUnionContainer", {
            "branch": new QoreDataField("branch", "Větev",
                new QoreUnionDataType((deep_left_branch,
                    deep_right_branch))),
        });
        source_action.options{Option}.type = deep_union_container;
        assertEq(DataProviderPresentation::actionTypePresentationIdentity(Action,
                deep_left_child),
            DataProviderPresentation::actionTypePresentationIdentity(Action,
                deep_right_child),
            "equal-named and equal-shaped types below one action share one identity, whatever the path");
        assertThrows("DATA-PROVIDER-PRESENTATION-CATALOG-ERROR",
            "conflicting source strings", sub () {
                DataProviderPresentation::buildSourceCatalogs(app(),
                    (source_action,));
            }, NOTHING,
            "deeper union branches with different texts for one identity are refused");
        # distinct technical paths give the branches distinct identities
        deep_left_child.setPath("request/branch/left/child");
        deep_right_child.setPath("request/branch/right/child");
        source_messages = DataProviderPresentation::buildSourceCatalogs(
            app(), (source_action,)){Domain}.locales.root.messages;
        string deep_left_identity
            = DataProviderPresentation::actionTypePresentationIdentity(Action,
                deep_left_child);
        string deep_right_identity
            = DataProviderPresentation::actionTypePresentationIdentity(Action,
                deep_right_child);
        assertNeq(deep_left_identity, deep_right_identity,
            "deeper union branches at distinct technical paths have distinct identities");
        assertEq("Hodnota vlevo", source_messages{
                DataProviderPresentation::typeFieldMessageId(App,
                    deep_left_identity, "value", "display_name")}.source,
            "a deeper left union branch keeps its descendant presentation");
        assertEq("Hodnota vpravo", source_messages{
                DataProviderPresentation::typeFieldMessageId(App,
                    deep_right_identity, "value", "display_name")}.source,
            "a deeper right union branch keeps its descendant presentation");

        HashDataType conflicting_left("ConflictingReusable", {
            "mode": new QoreDataField("mode", "První režim",
                new QoreStringDataType()),
        });
        HashDataType conflicting_right("ConflictingReusable", {
            "mode": new QoreDataField("mode", "Druhý režim",
                new QoreStringDataType()),
        });
        HashDataType left("ConflictBranch", {
            "child": new QoreDataField("child", "Potomek",
                conflicting_left),
        });
        HashDataType right("ConflictBranch", {
            "child": new QoreDataField("child", "Potomek",
                conflicting_right),
        });
        source_action.options{Option}.type = new QoreUnionDataType(
            (left, right));
        assertNeq(conflicting_left.uniqueHash(),
            conflicting_right.uniqueHash(),
            "conflict fixtures are distinct concrete type objects");
        assertEq(DataProviderPresentation::actionTypePresentationIdentity(
                Action, conflicting_left),
            DataProviderPresentation::actionTypePresentationIdentity(
                Action, conflicting_right),
            "equal technical types below one action deliberately claim the same presentation identity");
        assertThrows("DATA-PROVIDER-PRESENTATION-CATALOG-ERROR",
            "conflicting source strings", sub () {
                DataProviderPresentation::buildSourceCatalogs(app(),
                    (source_action,));
            }, NOTHING,
            "distinct types sharing one stable identity cannot hide conflicting presentation");

        conflicting_left.setPath("request/left/child");
        conflicting_right.setPath("request/right/child");
        assertNeq(DataProviderPresentation::typePresentationIdentity(
                conflicting_left),
            DataProviderPresentation::typePresentationIdentity(
                conflicting_right),
            "equal-shaped anonymous types at distinct technical schema paths have distinct identities");
        assertTrue(DataProviderPresentation::buildSourceCatalogs(app(),
                (source_action,)).hasKey(Domain),
            "technical schema paths disambiguate equal-shaped anonymous types without presentation text");
    }

    #! A validation pattern description is producer prose: it is extracted and delivered like a description
    #! Returns an address type for the action-scoped type identity tests
    private static HashDataType addressType(string city) {
        return new HashDataType("PresentationAddress", {
            "city": new QoreDataField(<auto>{
                "name": "city",
                "display_name": city,
                "short_desc": "Město adresy",
                "type": new QoreStringDataType(),
            }),
        });
    }

    #! Returns an action whose two options, and two paths within the first, reach the given address type
    private hash<auto> addressAction(HashDataType address, *HashDataType recipient_address) {
        return action() + {
            "options": {
                "odesílatel": option() + {"type": new HashDataType("PresentationSender", {
                    "home": new QoreDataField("home", "Domov", address),
                    "office": new QoreDataField("office", "Kancelář", address),
                })},
                "příjemce": option() + {"type": new HashDataType("PresentationRecipient", {
                    "home": new QoreDataField("home", "Domov", recipient_address ?? address),
                })},
            },
        };
    }

    #! The texts of a type below the options of an action are identified by the action, the type and its shape
    /** A schema component reached by several options, or by several paths, of one action is identified once: its
        identity does not include the option or the path.
    */
    actionScopedTypeIdentityTest() {
        HashDataType address = addressType("Město");
        hash<auto> messages = DataProviderPresentation::buildSourceCatalogs(app(),
            (addressAction(address),)){Domain}.locales.root.messages;
        string city_id = DataProviderPresentation::typeFieldMessageId(App,
            DataProviderPresentation::actionTypePresentationIdentity(Action, address), "city", "display_name");
        assertEq("Město", messages{city_id}.source,
            "the type's text is identified by the action and the type, not by an option or a path");
        assertEq((city_id,), (select keys messages, messages{$1}.source == "Město"),
            "no option or path makes another message for the same text of the same type");
    }

    #! A type's texts have one message in each action that reaches the type
    actionScopedTypeMessageTest() {
        HashDataType address = addressType("Město");
        hash<auto> source_action = addressAction(address);
        hash<auto> messages = DataProviderPresentation::buildSourceCatalogs(app(),
            (source_action, source_action + {"action": "přijmout"})){Domain}.locales.root.messages;
        string identity = DataProviderPresentation::actionTypePresentationIdentity(Action, address);
        string other_identity = DataProviderPresentation::actionTypePresentationIdentity("přijmout", address);
        assertNeq(identity, other_identity, "the identity of a type is scoped to its action");
        assertEq(sort((
                DataProviderPresentation::typeFieldMessageId(App, identity, "city", "display_name"),
                DataProviderPresentation::typeFieldMessageId(App, identity, "city", "short_desc"),
                DataProviderPresentation::typeFieldMessageId(App, other_identity, "city", "display_name"),
                DataProviderPresentation::typeFieldMessageId(App, other_identity, "city", "short_desc"),
            )), sort(select keys messages, messages{$1}.source =~ /^Město/),
            "each of the type's two texts has one message in each of the two actions");
    }

    #! Two distinct types of one action with the same identity must carry the same texts
    actionScopedTypeConflictTest() {
        HashDataType address = addressType("Město");
        HashDataType other_address = addressType("Obec");
        assertEq(DataProviderPresentation::actionTypePresentationIdentity(Action, address),
            DataProviderPresentation::actionTypePresentationIdentity(Action, other_address),
            "two type objects with the same name and shape have the same identity");
        assertThrows("DATA-PROVIDER-PRESENTATION-CATALOG-ERROR", "conflicting source strings", sub () {
            DataProviderPresentation::buildSourceCatalogs(app(), (addressAction(address, other_address),));
        }, NOTHING, "two options of one action cannot give one type identity two texts");

        *string desc;
        try {
            DataProviderPresentation::buildSourceCatalogs(app(), (addressAction(address, other_address),));
        } catch (hash<ExceptionInfo> ex) {
            desc = ex.desc;
        }
        assertRegex("type \"action " + Action + ": HashDataType:PresentationAddress#[0-9a-f]{64}\", "
                "field \"city\", display_name\\)", desc ?? "",
            "the conflict names the action, the type, the field, and the member in clear text");
        assertRegex("\"Město\" and \"Obec\"", desc ?? "", "the conflict names both texts");
        assertRegex("give types that need different texts different names, paths or schema identities$", desc ?? "",
            "the conflict says how to resolve it");
    }

    schemaIdentityTest() {
        HashDataType chunk_span = addressType("Město");
        HashDataType block_span = addressType("Obec");
        assertEq(DataProviderPresentation::typePresentationIdentity(chunk_span),
            DataProviderPresentation::typePresentationIdentity(block_span),
            "types with the same name and fields and no schema identity have one presentation identity");
        chunk_span.setSchemaIdentity("#/components/schemas/ChunkSpan");
        block_span.setSchemaIdentity("#/components/schemas/BlockSpan");
        assertEq("#/components/schemas/ChunkSpan", chunk_span.getSchemaIdentity());
        assertNeq(DataProviderPresentation::typePresentationIdentity(chunk_span),
            DataProviderPresentation::typePresentationIdentity(block_span),
            "types built from different schemas have different presentation identities");
        assertEq("#/components/schemas/ChunkSpan", chunk_span.getOrNothingType().getSchemaIdentity(),
            "the \"or nothing\" type of a type has its schema identity");
        HashDataType same_schema = addressType("Jiné město");
        same_schema.setSchemaIdentity("#/components/schemas/ChunkSpan");
        assertEq(DataProviderPresentation::typePresentationIdentity(chunk_span),
            DataProviderPresentation::typePresentationIdentity(same_schema),
            "the presentation identity does not depend on the texts of the type");
        same_schema.setSchemaIdentity();
        assertNeq(DataProviderPresentation::typePresentationIdentity(chunk_span),
            DataProviderPresentation::typePresentationIdentity(same_schema),
            "a cleared schema identity is no longer part of the presentation identity");
        assertEq(DataProviderPresentation::typePresentationIdentity(block_span.copyWithConstraints()),
            DataProviderPresentation::typePresentationIdentity(block_span),
            "a type and the type itself returned for no constraints have one identity");

        # two options reach the two types: each has its own messages, and no conflict is reported
        hash<string, hash<auto>> catalogs = DataProviderPresentation::buildSourceCatalogs(app(),
            (addressAction(chunk_span, block_span),));
        hash<auto> messages = catalogs{Domain}.locales.root.messages;
        assertEq("Město", messages{DataProviderPresentation::typeFieldMessageId(App,
            DataProviderPresentation::actionTypePresentationIdentity(Action, chunk_span), "city",
            "display_name")}.source);
        assertEq("Obec", messages{DataProviderPresentation::typeFieldMessageId(App,
            DataProviderPresentation::actionTypePresentationIdentity(Action, block_span), "city",
            "display_name")}.source);
    }

    describeMessageIdTest() {
        assertEq("app \"Mail\", action \"send\", option \"to\", field \"address\", display_name",
            DataProviderPresentation::describeMessageId(DataProviderPresentation::nestedFieldMessageId("Mail", "send",
                "to", ("address",), "display_name")),
            "each identity of a nested option field id is decoded");
        HashDataType address = addressType("Město");
        string identity = DataProviderPresentation::actionTypePresentationIdentity(Action, address);
        assertRegex("^app \"" + App + "\", type \"action " + Action
                + ": HashDataType:PresentationAddress#[0-9a-f]{64}\", field \"city\", short_desc$",
            DataProviderPresentation::describeMessageId(DataProviderPresentation::typeFieldMessageId(App, identity,
                "city", "short_desc")),
            "a type field id names the action and the type of its action-scoped identity");
        assertRegex("^app \"" + App + "\", type \"action " + Action
                + ": HashDataType:PresentationAddress#[0-9a-f]{64}\", field \"city\", allowed-value \"string:Brno\", "
                "display_name$",
            DataProviderPresentation::describeMessageId(DataProviderPresentation::typeAllowedValueMessageId(App,
                identity, "city", "Brno", "display_name")),
            "an allowed value id gives the type-qualified value");
        assertEq("app \"!!\", display_name", DataProviderPresentation::describeMessageId("app.!!.display_name"),
            "a segment that does not decode is shown as it is");
        assertEq("display_name", DataProviderPresentation::describeMessageId("display_name"),
            "an id without identities is shown as it is");
    }

    validationPatternPresentationTest() {
        hash<auto> pattern_option = {
            "display_name": "Jazyk",
            "short_desc": "Jazyk zprávy",
            "validation_regex": "^[a-z]{2}$",
            "validation_regex_desc": PatternDesc,
        };
        # a field of an option type has the description in its attributes
        QoreDataField code(<auto>{
            "name": "code",
            "display_name": "Kód",
            "type": new QoreStringDataType(),
        });
        code.setAttributes({
            "validation_regex": "^[A-Z]{3}$",
            "validation_regex_desc": NestedPatternDesc,
        });
        hash<auto> source_action = action() + {
            "options": {
                PatternOption: pattern_option,
                NestedPatternOption: {
                    "display_name": "Měna",
                    "type": new HashDataType("PatternCurrency", {"code": code}),
                },
            },
        };
        hash<auto> source_messages = DataProviderPresentation::buildSourceCatalogs(app(),
            (source_action,)){Domain}.locales.root.messages;

        # each description is found by its text, so that a description that is not extracted fails as such
        list<string> ids = map $1.key, source_messages.pairIterator(), $1.value.source == PatternDesc;
        assertEq(1, ids.size(), "an option's validation pattern description is extracted");
        string option_id = DataProviderPresentation::optionMessageId(App, Action, PatternOption,
            "validation_regex_desc");
        assertEq(option_id, ids[0], "an option's description has the option's message id for the member");
        ids = map $1.key, source_messages.pairIterator(), $1.value.source == NestedPatternDesc;
        assertEq(1, ids.size(), "the validation pattern description of a field of an option type is extracted");
        string nested_id = DataProviderPresentation::nestedFieldMessageId(App, Action, NestedPatternOption,
            ("code",), "validation_regex_desc");
        assertEq(nested_id, ids[0], "a field's description has the field's message id for the member");
        assertEq(0, (map $1, source_messages.iterator(), $1.source == "^[a-z]{2}$"
                || $1.source == "^[A-Z]{3}$").size(),
            "a validation pattern is technical and is not extracted");
        assertEq(NestedPatternDesc, code.getPresentationInfo().validation_regex_desc,
            "a field's static presentation includes its validation pattern description");

        string root = make_tmp_dir("data-provider-pattern-presentation-");
        on_exit remove_tree(root);
        mkdir(root + DirSep + Domain);
        writeJson(root + DirSep + Domain + DirSep + "ja.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ja": {"messages": {
                DataProviderPresentation::optionMessageId(App, Action, PatternOption, "display_name"):
                    {"source": "Jazyk", "message": "言語"},
                DataProviderPresentation::optionMessageId(App, Action, PatternOption, "short_desc"):
                    {"source": "Jazyk zprávy", "message": "メッセージの言語"},
                option_id: {"source": PatternDesc, "message": "2文字の言語コード（例：cs）"},
                DataProviderPresentation::nestedFieldMessageId(App, Action, NestedPatternOption, ("code",),
                    "display_name"): {"source": "Kód", "message": "コード"},
                nested_id: {"source": NestedPatternDesc, "message": "3文字の通貨コード（例：CZK）"},
            }}},
        });

        DataProviderPresentationCatalog ja(Domain, "ja", {"search_path": (root,)});
        hash<auto> projected = ja.projectOption(app(), source_action, PatternOption, pattern_option);
        assertEq("2文字の言語コード（例：cs）", projected.validation_regex_desc,
            "a translated validation pattern description is delivered in the requested locale");
        assertEq(PatternDesc, projected.producer_presentation.validation_regex_desc,
            "the producer's description remains available separately");
        assertEq("^[a-z]{2}$", projected.validation_regex, "the pattern itself is unchanged");
        assertFalse(exists projected.presentation_incomplete,
            "an option whose presentation is all translated is complete");
        hash<auto> projected_field = ja.projectNestedField(app(), source_action, NestedPatternOption, ("code",),
            (), code.getPresentationInfo());
        assertEq("3文字の通貨コード（例：CZK）", projected_field.validation_regex_desc,
            "a field's translated validation pattern description is delivered in the requested locale");
        assertFalse(exists projected_field.presentation_incomplete,
            "a field whose presentation is all translated is complete");
        assertFalse(ja.projectOption(app(), source_action, Option, option()).hasKey("validation_regex_desc"),
            "an option without a description is projected without one");

        hash<auto> stale = ja.projectOption(app(), source_action, PatternOption,
            pattern_option + {"validation_regex_desc": "kód jazyka podle ISO 639-1"});
        assertEq("", stale.validation_regex_desc,
            "a translation of a superseded description is not delivered");
        assertTrue(stale.presentation_incomplete, "a superseded translation leaves the option incomplete");

        DataProviderPresentationCatalog sk(Domain, "sk", {"search_path": (root,)});
        hash<auto> untranslated = sk.projectOption(app(), source_action, PatternOption, pattern_option);
        assertEq("", untranslated.validation_regex_desc,
            "a description is not presented as localized in a locale that has no translation of it");
        assertTrue(untranslated.presentation_incomplete, "an untranslated description leaves the option incomplete");
        assertEq(PatternDesc, untranslated.producer_presentation.validation_regex_desc,
            "the producer's untranslated description remains available separately");

        DataProviderPresentationCatalog cs(Domain, "cs", {"search_path": (root,)});
        assertEq(PatternDesc, cs.projectOption(app(), source_action, PatternOption,
                pattern_option).validation_regex_desc,
            "the producer's locale is presented the producer's description");

        # typed records declare only some presentation members; projecting them reads only the members they have
        hash<auto> typed_value = sk.projectAllowedValue(app(), source_action, Option, <AllowedValueInfo>{
            "value": {"opaque": True},
            "display_name": "Složitá hodnota",
            "desc": "Hodnota bez stabilní identity.",
        });
        assertEq("", typed_value.display_name, "a typed complex allowed value is projected without its prose");
        assertFalse(typed_value.hasKey("validation_regex_desc"),
            "a typed allowed value is projected without members that its hashdecl does not declare");
        hash<auto> typed_path_var = ja.projectOption(app(), source_action, PathVar, <DataProviderPathVarInfo>{
            "display_name": "Účet",
            "desc": "Technický identifikátor cílového účtu.",
        });
        assertTrue(typed_path_var.presentation_incomplete, "a typed path variable without translations is projected");
    }

    #! The tool writes the validation pattern descriptions of a provider module into its root catalog
    validationPatternExtractionToolTest() {
        string root = sourceRoot();
        string output = make_tmp_dir("data-provider-i18n-pattern-");
        on_exit remove_tree(output);
        assertEq(0, runOwnerExtraction(root, output, PatternOwnerModule),
            "the tool extracts the catalog of the owner module");
        string path = output + DirSep + DataProviderPresentation::defaultCatalogDomain(PatternOwnerApp)
            + DirSep + "root.json";
        hash<auto> messages = parse_json(ReadOnlyFile::readTextFile(path)).locales.root.messages;

        list<string> ids = map $1.key, messages.pairIterator(), $1.value.source == PatternOwnerDesc;
        assertEq(1, ids.size(), "an option's validation pattern description is in the generated root catalog");
        assertEq(DataProviderPresentation::optionMessageId(PatternOwnerApp, PatternOwnerAction, "language",
                "validation_regex_desc"), ids[0],
            "an option's description has the option's message id for the member");
        ids = map $1.key, messages.pairIterator(), $1.value.source == PatternOwnerNestedDesc;
        assertEq(1, ids.size(),
            "the validation pattern description of a field of an option type is in the generated root catalog");
        assertEq(DataProviderPresentation::nestedFieldMessageId(PatternOwnerApp, PatternOwnerAction, "currency",
                ("code",), "validation_regex_desc"), ids[0],
            "a field's description has the field's message id for the member");
    }

    #! The tool refuses to write a catalog whose source texts contain documentation commands
    markupExtractionToolTest() {
        string root = sourceRoot();
        string output = make_tmp_dir("data-provider-i18n-markup-");
        on_exit remove_tree(output);
        string out;
        assertEq(1, runI18nTool(root, sprintf("-o %s --owner %s", shellQuote(output), shellQuote(MarkupOwnerModule)),
                \out), "the tool rejects source texts with documentation commands");
        assertGt(-1, out.find("DATA-PROVIDER-I18N-ERROR"), "the tool reports the error: " + out);
        string domain = DataProviderPresentation::defaultCatalogDomain(MarkupOwnerApp);
        assertGt(-1, out.find(sprintf("%s %s (@ref)", domain,
                DataProviderPresentation::actionMessageId(MarkupOwnerApp, "upload", "desc"))),
            "the tool names the action description and its command: " + out);
        assertGt(-1, out.find(sprintf("%s %s (\\c)", domain,
                DataProviderPresentation::optionMessageId(MarkupOwnerApp, "upload", "name", "desc"))),
            "the tool names the option description and its command: " + out);
        assertEq(-1, out.find(DataProviderPresentation::appMessageId(MarkupOwnerApp, "desc")),
            "a command in a Markdown code span is literal text: " + out);
        assertFalse(is_file(output + DirSep + domain + DirSep + "root.json"), "no catalog is written");
    }

    #! The tool re-keys the nested type texts of a catalog from their per-option ids to their per-action ids
    rekeySourceTreeToolTest() {
        string root = sourceRoot();
        string work = make_tmp_dir("data-provider-i18n-rekey-");
        on_exit remove_tree(work);
        hash<auto> fx = rekeyFixture(root, work);

        # the old root does not have one text that the extraction has: it is reported as a new text
        string new_text = DataProviderPresentation::actionMessageId(RekeyOwnerApp, RekeyOwnerAction, "desc");
        assertTrue(exists fx.old_messages{new_text}, "the fixture has an action description");
        hash<auto> old_messages = fx.old_messages - new_text;
        hash<auto> cs = fx.cs - new_text;
        string tree = join_paths(work, "tree");
        writeRekeyTree(tree, fx, old_messages, {"cs": cs, "de": fx.de});
        hash<string, string> before = readRekeyTree(tree);
        string report = "(?m)^REKEY: .*root\\.json: 32 -> 27 message\\(s\\); translations carried 28, matched by "
            "type 2, variants 3, reused by text 3, missing 21 in standard locales, 0 in partial locales; new texts 1$";

        string out;
        assertEq(0, runI18nTool(root, sprintf("--rekey-source-tree --dry-run -o %s --owner %s", shellQuote(tree),
                RekeyOwnerModule), \out), "a dry run without conflicts succeeds: " + out);
        assertRegex(report, out, "a dry run reports the counts of the domain");
        assertRegex("(?m)^surveyed 1 domain\\(s\\), 1 re-keyed; 32 -> 27 message\\(s\\); 0 conflict\\(s\\); "
            "translations carried 28, matched by type 2, variants 3, reused by text 3, missing 21 in standard locales, 0 in partial locales; new texts 1 "
            "\\(dry run: nothing written\\)$", out, "a dry run reports the totals");
        assertEq(before, readRekeyTree(tree), "a dry run writes nothing");

        assertEq(0, runI18nTool(root, sprintf("--rekey-source-tree -o %s --owner %s", shellQuote(tree),
                RekeyOwnerModule), \out), "re-keying succeeds: " + out);
        assertRegex(report, out, "re-keying reports the counts of the domain");
        assertRegex("(?m)^re-keyed 1 domain\\(s\\), 1 re-keyed; ", out, "re-keying reports the totals");

        string dir = join_paths(tree, fx.domain);
        hash<auto> root_catalog = parse_json(ReadOnlyFile::readTextFile(join_paths(dir, "root.json")));
        assertEq(fx.root_catalog, root_catalog, "the re-keyed root is the extracted catalog");

        hash<auto> cs_messages = parse_json(ReadOnlyFile::readTextFile(join_paths(dir, "cs.json"))).locales.cs
            .messages;
        assertEq(sort(keys (fx.root_catalog.locales.root.messages - new_text)), sort(keys cs_messages),
            "every text with a translation keeps it, and no translation has an old id");
        assertEq({"source": "City", "message": "Město"}, cs_messages{fx.city},
            "the translation that every option gave a text is kept for its one id");
        assertEq("Obec adresy", cs_messages{fx.city_desc}.message,
            "of the translations that the options gave a text, the most frequent one is kept");
        assertEq("Třída", cs_messages{fx.street}.message,
            "of translations given equally often, the one first in the file is kept");
        assertEq({"source": "Sender", "message": "Sender (cs)"},
            cs_messages{DataProviderPresentation::optionMessageId(RekeyOwnerApp, RekeyOwnerAction, "sender",
                "short_desc")},
            "a text whose id does not change keeps its translation");

        hash<auto> de_messages = parse_json(ReadOnlyFile::readTextFile(join_paths(dir, "de.json"))).locales.de
            .messages;
        list<string> address_ids = map DataProviderPresentation::nestedFieldMessageId(RekeyOwnerApp, RekeyOwnerAction,
            $1, ("address",), "short_desc"), RekeyOwnerOptions;
        assertEq((DataProviderPresentation::appMessageId(RekeyOwnerApp, "display_name"), fx.city, fx.street,
                fx.city_desc) + address_ids, keys de_messages,
            "a locale keeps exactly the translations it can carry, match or reuse, each where the translation it "
            "comes from was in the file, and those reused after them in the order of the root");
        assertEq("Stadt", de_messages{fx.city}.message, "the translation that one option gave a text is kept");
        assertEq({"source": "Street", "message": "Straße"}, de_messages{fx.street},
            "a text takes the translation of the same text of the same field of the type with another shape");
        assertEq("Stadt der Adresse", de_messages{fx.city_desc}.message,
            "of the translations of the type with another shape given equally often, the first one is kept");
        assertEq(("Adresse", "Adresse", "Adresse"), (map de_messages{$1}.message, address_ids),
            "a text without a translation takes the one translation of the same text of the same field and member");

        hash<string, string> rekeyed = readRekeyTree(tree);
        assertEq(0, runI18nTool(root, sprintf("--rekey-source-tree -o %s --owner %s", shellQuote(tree),
                RekeyOwnerModule), \out), "re-keying a re-keyed tree succeeds: " + out);
        assertRegex("(?m)^re-keyed 1 domain\\(s\\), 0 re-keyed; 27 -> 27 message\\(s\\); 0 conflict\\(s\\); ", out,
            "a re-keyed tree has nothing more to re-key");
        assertEq(rekeyed, readRekeyTree(tree), "re-keying a re-keyed tree writes nothing");

        assertEq(0, runI18nTool(root, sprintf("--check-source-tree -o %s --owner %s", shellQuote(tree),
                RekeyOwnerModule), \out), "the re-keyed tree passes the source-tree check: " + out);
    }

    #! The tool carries the texts of a type that has a new name with the translations that its action gives them
    /** A property type that took the name of the schema it refers to keeps its texts, but its message ids name the
        new type.  A locale can translate one text of one field in two ways in a domain, and then only the action
        that the type is in says which translation the type had.
    */
    rekeyRenamedTypeToolTest() {
        string root = sourceRoot();
        string work = make_tmp_dir("data-provider-i18n-rekey-renamed-");
        on_exit remove_tree(work);
        hash<auto> fx = rekeyFixture(root, work);
        hash<auto> messages = fx.root_catalog.locales.root.messages;

        # the old root has the texts of the address type under the old name of the type
        hash<auto> old_messages = map {($1.key.split(".")[2] == "type" ? renamedTypeMessageId($1.key)
            : $1.key): $1.value}, messages.pairIterator();
        # every text but those of the type keeps its id and its translation
        hash<auto> cs = map {$1.key: {"source": $1.value.source, "message": $1.value.source + " (cs)"}},
            messages.pairIterator(), $1.key.split(".")[2] != "type";
        cs{renamedTypeMessageId(fx.street)} = {"source": "Street", "message": "Ulice"};
        cs{renamedTypeMessageId(fx.city)} = {"source": "City", "message": "Město"};
        cs{renamedTypeMessageId(fx.city_desc)} = {"source": "The city of the address", "message": "Město adresy"};
        # another action translates the same text of the same field otherwise
        cs{otherActionMessageId(renamedTypeMessageId(fx.street))} = {"source": "Street", "message": "Třída"};
        string tree = join_paths(work, "tree");
        writeRekeyTree(tree, fx, old_messages, {"cs": cs});

        string out;
        assertEq(0, runI18nTool(root, sprintf("--rekey-source-tree -o %s --owner %s", shellQuote(tree),
                RekeyOwnerModule), \out), "re-keying succeeds: " + out);
        assertRegex("(?m)^REKEY: .*root\\.json: 27 -> 27 message\\(s\\); translations carried 24, matched by type 0, "
            "variants 0, reused by text 3, missing 0 in standard locales, 0 in partial locales; new texts 0$", out,
            "every translation of the renamed type is reused: " + out);
        hash<auto> cs_messages = parse_json(ReadOnlyFile::readTextFile(join_paths(tree, fx.domain, "cs.json")))
            .locales.cs.messages;
        assertEq({"source": "Street", "message": "Ulice"}, cs_messages{fx.street},
            "a text that the domain translates in two ways takes the translation that its action gives it");
        assertEq("Město", cs_messages{fx.city}.message, "a text that the domain translates in one way takes it");
        assertEq("Město adresy", cs_messages{fx.city_desc}.message);
        assertEq(0, runI18nTool(root, sprintf("--check-source-tree -o %s --owner %s", shellQuote(tree),
                RekeyOwnerModule), \out), "the re-keyed tree passes the source-tree check: " + out);
    }

    #! Re-keying carries every translation of a type whose message ids named the class that implemented it
    /** The presentation identity of a type with a path or a schema identity named the class implementing the type,
        so replacing the class (as Swagger and OpenApi3 did, building request types as schema hash types) gave every
        text of the type a new message id although no text changed.  Catalogs with those ids are re-keyed once: the
        old id of each text differs from the new one only in its type identity, and the translation is carried for
        the same text of the same field of the same action.
    */
    rekeyChangedTypeClassToolTest(bool schema_identity) {
        string root = sourceRoot();
        string work = make_tmp_dir("data-provider-i18n-rekey-class-");
        on_exit remove_tree(work);
        # with a schema identity, the type's new identity names no class, while its old one did
        if (schema_identity) {
            setenv("QORE_TEST_REKEY_SCHEMA_IDENTITY", "#/components/schemas/RekeyAddress");
        }
        on_exit unsetenv("QORE_TEST_REKEY_SCHEMA_IDENTITY");
        hash<auto> fx = rekeyFixture(root, work);
        assertEq(schema_identity, parse_base64_url_string_to_string(fx.city.split(".")[3]) !~ /DataType:RekeyAddress#/,
            "the identity of a schema type names no class");
        hash<auto> messages = fx.root_catalog.locales.root.messages;

        # the old root has the texts of the address type under an identity naming another class
        hash<auto> old_messages = map {($1.key.split(".")[2] == "type" ? changedClassMessageId($1.key)
            : $1.key): $1.value}, messages.pairIterator();
        assertEq(messages.size(), old_messages.size());
        # every text is translated; those of the type under their old ids
        hash<auto> cs = map {$1.key: {"source": $1.value.source, "message": $1.value.source + " (cs)"}},
            old_messages.pairIterator();
        # another type of the same action translates the same text of the same field otherwise, so the text alone
        # does not tell which translation is the type's
        cs{unrelatedTypeMessageId(changedClassMessageId(fx.street))} = {"source": "Street", "message": "Třída"};
        string tree = join_paths(work, "tree");
        writeRekeyTree(tree, fx, old_messages, {"cs": cs});

        string out;
        assertEq(0, runI18nTool(root, sprintf("--rekey-source-tree -o %s --owner %s", shellQuote(tree),
                RekeyOwnerModule), \out), "re-keying succeeds: " + out);
        assertRegex("(?m)^REKEY: .*root\\.json: 27 -> 27 message\\(s\\); translations carried 24, matched by type 3, "
            "variants 0, reused by text 0, missing 0 in standard locales, 0 in partial locales; new texts 0$", out,
            "every translation of the type is carried as that of the same type: " + out);
        hash<auto> cs_messages = parse_json(ReadOnlyFile::readTextFile(join_paths(tree, fx.domain, "cs.json")))
            .locales.cs.messages;
        assertEq(messages.size(), cs_messages.size(), "no translation is dropped");
        assertEq({"source": "Street", "message": "Street (cs)"}, cs_messages{fx.street});
        assertEq({"source": "City", "message": "City (cs)"}, cs_messages{fx.city});
        assertEq("The city of the address (cs)", cs_messages{fx.city_desc}.message);
        assertEq(0, runI18nTool(root, sprintf("--check-source-tree -o %s --owner %s", shellQuote(tree),
                RekeyOwnerModule), \out), "the re-keyed tree passes the source-tree check: " + out);
    }

    #! The tool re-keys only the catalogs of the owners that --owner and --module name, and loads only those owners
    /** It loaded and extracted every owner below the output and re-keyed every catalog, whatever --owner and --module
        named: re-keying two apps of the Qore tree loaded its 264 provider modules and re-keyed its 285 catalogs.  A
        selected catalog is re-keyed from its owner's extraction and the translations beside it alone, so it is
        re-keyed exactly as a re-key of the whole tree re-keys it.
    */
    rekeySelectedOwnerToolTest() {
        string root = sourceRoot();
        string work = make_tmp_dir("data-provider-i18n-rekey-selected-");
        on_exit remove_tree(work);
        hash<auto> fx = rekeyFixture(root, work);
        string extracted = join_paths(work, "pattern-catalog");
        mkdir(extracted);
        assertEq(0, runOwnerExtraction(root, extracted, PatternOwnerModule), "the tool extracts the pattern catalog");
        string pattern_domain = DataProviderPresentation::defaultCatalogDomain(PatternOwnerApp);
        hash<auto> pattern_catalog = parse_json(ReadOnlyFile::readTextFile(join_paths(extracted, pattern_domain,
            "root.json")));
        # a message of an action that the owner no longer has: re-keying the pattern owner's root drops it
        hash<auto> stale_pattern_catalog = pattern_catalog;
        stale_pattern_catalog.locales.root.messages{DataProviderPresentation::actionMessageId(PatternOwnerApp,
            "removed-action", "display_name")} = {"source": "Removed", "message": "Removed"};

        # a canonical tree with the catalogs of both owners, each beside the source of its module
        code<string(string)> make_tree = string sub (string name) {
            string lib = join_paths(work, name, "qlib");
            foreach list<string> owner in (((RekeyOwnerModule, fx.domain), (PatternOwnerModule, pattern_domain))) {
                string dir = join_paths(lib, owner[0] + ".i18n", owner[1]);
                mkdir_ex(dir, 0755, True);
                File module();
                module.open2(join_paths(lib, owner[0] + ".qm"), O_CREAT | O_WRONLY | O_TRUNC);
                module.write(ReadOnlyFile::readTextFile(join_paths(get_script_dir(), owner[0] + ".qm")));
                module.close();
                if (owner[0] == RekeyOwnerModule) {
                    writeJson(join_paths(dir, "root.json"), {
                        "schema_version": fx.root_catalog.schema_version,
                        "locales": {"root": {"messages": fx.old_messages}},
                    });
                    writeJson(join_paths(dir, "cs.json"), {
                        "schema_version": fx.root_catalog.schema_version,
                        "locales": {"cs": {"messages": fx.cs}},
                    });
                } else {
                    writeJson(join_paths(dir, "root.json"), stale_pattern_catalog);
                }
            }
            return join_paths(work, name);
        };
        string rekey_root = join_paths("qlib", RekeyOwnerModule + ".i18n", fx.domain, "root.json");
        string pattern_root = join_paths("qlib", PatternOwnerModule + ".i18n", pattern_domain, "root.json");

        string selected = make_tree("selected");
        hash<string, string> before = readTreeFiles(selected);
        string out;
        assertEq(0, runI18nTool(root, sprintf("--rekey-source-tree -v -o %s --owner %s", shellQuote(selected),
            RekeyOwnerModule), \out), "re-keying one owner succeeds: " + out);
        assertRegex("(?m)^loading provider module " + RekeyOwnerModule + "$", out, "the selected owner is loaded");
        assertFalse(regex(out, "(?m)^loading provider module " + PatternOwnerModule + "$"),
            "the other owner is not loaded: " + out);
        assertRegex("(?m)^re-keyed 1 domain\\(s\\), 1 re-keyed; ", out, "one catalog is re-keyed");
        hash<string, string> after_owner = readTreeFiles(selected);
        assertEq(before{pattern_root}, after_owner{pattern_root}, "the other owner's catalog is left as it is");
        assertEq(fx.root_catalog, parse_json(after_owner{rekey_root}), "the selected owner's catalog is re-keyed");

        assertEq(0, runI18nTool(root, sprintf("--rekey-source-tree -v -o %s -m %s", shellQuote(selected),
            PatternOwnerModule), \out), "re-keying the catalog of a module succeeds: " + out);
        assertRegex("(?m)^loading provider module " + PatternOwnerModule + "$", out, "the selected module is loaded");
        assertFalse(regex(out, "(?m)^loading provider module " + RekeyOwnerModule + "$"),
            "the other owner is not loaded: " + out);
        hash<string, string> after_module = readTreeFiles(selected);
        # the generator record of a catalog directory is written with its catalogs (I18nGeneratorRecord.qc)
        string rekey_record = join_paths("qlib", RekeyOwnerModule + ".i18n", ".qore-generator.json");
        string pattern_record = join_paths("qlib", PatternOwnerModule + ".i18n", ".qore-generator.json");
        assertTrue(exists after_owner{rekey_record}, "re-keying records the Qore in the selected owner's directory");
        assertFalse(exists after_owner{pattern_record}, "re-keying records nothing in the other owner's directory");
        assertTrue(exists after_module{pattern_record}, "re-keying records the Qore in the module's directory");
        assertEq(after_owner - pattern_root, after_module - (pattern_root, pattern_record),
            "the files of the other owner are left as they are");
        assertEq(pattern_catalog, parse_json(after_module{pattern_root}), "the module's catalog is re-keyed");

        assertThrows("TEST-ERROR", "no source-owned provider root catalogs of owner module",
            sub () {
                if (runI18nTool(root, sprintf("--rekey-source-tree -o %s --owner NoSuchOwner",
                        shellQuote(selected)), \out)) {
                    throw "TEST-ERROR", out;
                }
            });

        # a connection catalog also has the messages of other modules' schemes that keep its owner's options, so it
        # is extracted with every owner of the tree loaded
        string connection_owner = "ConnectionPresentationFixture";
        string connection_extracted = join_paths(work, "connection-catalog");
        mkdir(connection_extracted);
        assertEq(0, runI18nTool(root, sprintf("-o %s --owner %s", shellQuote(connection_extracted),
            connection_owner), \out), "the tool extracts the connection catalog: " + out);
        string connection_domain = ConnectionPresentation::domain(connection_owner);
        string connection_lib = join_paths(selected, "qlib");
        mkdir_ex(join_paths(connection_lib, connection_owner + ".i18n", connection_domain), 0755, True);
        File connection_module();
        connection_module.open2(join_paths(connection_lib, connection_owner + ".qm"), O_CREAT | O_WRONLY | O_TRUNC);
        connection_module.write(ReadOnlyFile::readTextFile(join_paths(get_script_dir(), connection_owner + ".qm")));
        connection_module.close();
        writeJson(join_paths(connection_lib, connection_owner + ".i18n", connection_domain, "root.json"),
            parse_json(ReadOnlyFile::readTextFile(join_paths(connection_extracted, connection_domain, "root.json"))));
        hash<string, string> before_connection = readTreeFiles(selected);
        assertEq(0, runI18nTool(root, sprintf("--rekey-source-tree -v -o %s --owner %s", shellQuote(selected),
            connection_owner), \out), "re-keying a connection catalog succeeds: " + out);
        foreach string module_name in ((connection_owner, RekeyOwnerModule, PatternOwnerModule)) {
            assertRegex("(?m)^loading provider module " + module_name + "$", out,
                sprintf("%s is loaded to extract the connection catalog", module_name));
        }
        assertRegex("(?m)^re-keyed 1 domain\\(s\\), 0 re-keyed; ", out, "only the connection catalog is re-keyed");
        assertEq(before_connection, readTreeFiles(selected), "the up-to-date connection catalog is left as it is");
        remove_tree(join_paths(connection_lib, connection_owner + ".i18n"));
        unlink(join_paths(connection_lib, connection_owner + ".qm"));

        # the whole tree, re-keyed at once, has the same files
        string full = make_tree("full");
        assertEq(0, runI18nTool(root, sprintf("--rekey-source-tree -v -o %s", shellQuote(full)), \out),
            "re-keying the whole tree succeeds: " + out);
        assertRegex("(?m)^loading provider module " + PatternOwnerModule + "$", out);
        assertRegex("(?m)^loading provider module " + RekeyOwnerModule + "$", out);
        assertRegex("(?m)^re-keyed 2 domain\\(s\\), 2 re-keyed; ", out, "both catalogs are re-keyed");
        assertEq(readTreeFiles(full), after_module,
            "re-keying the owners one at a time gives the files that re-keying the whole tree gives");
    }

    #! Re-keying the committed roots gives the same catalogs as re-keying to the extracted roots
    mechanicalRekeyToolTest() {
        string root = sourceRoot();
        string work = make_tmp_dir("data-provider-i18n-rekey-mechanical-");
        on_exit remove_tree(work);
        hash<auto> fx = rekeyFixture(root, work);

        string extracted = join_paths(work, "extracted");
        string mechanical = join_paths(work, "mechanical");
        writeRekeyTree(extracted, fx, fx.old_messages, {"cs": fx.cs, "de": fx.de});
        writeRekeyTree(mechanical, fx, fx.old_messages, {"cs": fx.cs, "de": fx.de});
        string report = "(?m)^REKEY: .*root\\.json: 33 -> 27 message\\(s\\); translations carried 29, matched by "
            "type 2, variants 3, reused by text 3, missing 20 in standard locales, 0 in partial locales; new texts 0$";

        string out;
        assertEq(0, runI18nTool(root, sprintf("--rekey-source-tree -o %s --owner %s", shellQuote(extracted),
                RekeyOwnerModule), \out), "re-keying to the extracted roots succeeds: " + out);
        assertRegex(report, out, "re-keying to the extracted roots reports the counts");
        # no owner module is loaded: the tree is not one the tool could infer an owner for
        assertEq(0, runI18nTool(root, sprintf("--rekey-source-tree --mechanical -o %s", shellQuote(mechanical)),
            \out), "re-keying the committed roots succeeds without the owner module: " + out);
        assertRegex(report, out, "re-keying the committed roots reports the same counts");
        assertEq(readRekeyTree(extracted), readRekeyTree(mechanical),
            "re-keying the committed roots writes the same files as re-keying to the extracted roots");
        assertEq(fx.root_catalog,
            parse_json(ReadOnlyFile::readTextFile(join_paths(mechanical, fx.domain, "root.json"))),
            "the committed root re-keyed is the extracted catalog");
    }

    #! The tool reports the translations missing in the standard locales apart from those in partial locales
    /** A non-standard locale is partial by design, so its untranslated texts are not reported as missing in the
        standard locales that \c --require-standard-locales requires: a lossless re-key of a tree whose standard
        locales are complete reports nothing missing in them.
    */
    rekeyStandardAndPartialLocalesToolTest() {
        string root = sourceRoot();
        string work = make_tmp_dir("data-provider-i18n-rekey-partial-");
        on_exit remove_tree(work);
        hash<auto> fx = rekeyFixture(root, work);
        assertTrue(inlist("cs", DataProviderPresentation::StandardTranslationLocales), "cs is a standard locale");
        assertFalse(inlist("pt", DataProviderPresentation::StandardTranslationLocales),
            "pt is not a standard locale");

        # every text translated in the standard locale; one text translated in the partial locale
        hash<auto> cs = map {$1.key: {"source": $1.value.source, "message": $1.value.source + " (cs)"}},
            fx.old_messages.pairIterator();
        string app_id = DataProviderPresentation::appMessageId(RekeyOwnerApp, "display_name");
        hash<auto> pt = {app_id: {"source": fx.old_messages{app_id}.source, "message": "Fornecedor Rekey"}};
        string tree = join_paths(work, "tree");
        writeRekeyTree(tree, fx, fx.old_messages, {"cs": cs, "pt": pt});

        string out;
        assertEq(0, runI18nTool(root, sprintf("--rekey-source-tree -o %s --owner %s", shellQuote(tree),
                RekeyOwnerModule), \out), "re-keying succeeds: " + out);
        assertRegex("(?m)^REKEY: .*root\\.json: 33 -> 27 message\\(s\\); translations carried 28, matched by "
            "type 0, variants 0, reused by text 0, missing 0 in standard locales, 26 in partial locales; "
            "new texts 0$", out, "the domain reports the missing translations of each kind of locale apart");
        assertRegex("(?m)^re-keyed 1 domain\\(s\\), 1 re-keyed; 33 -> 27 message\\(s\\); 0 conflict\\(s\\); "
            "translations carried 28, matched by type 0, variants 0, reused by text 0, missing 0 in standard "
            "locales, 26 in partial locales \\(pt: partial by design\\); new texts 0$", out,
            "the totals report the missing translations of each kind of locale apart and name the partial locales");

        # re-keying the re-keyed tree loses nothing: nothing is missing in the standard locale
        hash<string, string> rekeyed = readRekeyTree(tree);
        assertEq(0, runI18nTool(root, sprintf("--rekey-source-tree -o %s --owner %s", shellQuote(tree),
                RekeyOwnerModule), \out), "re-keying the re-keyed tree succeeds: " + out);
        assertRegex("(?m)^re-keyed 1 domain\\(s\\), 0 re-keyed; 27 -> 27 message\\(s\\); 0 conflict\\(s\\); "
            "translations carried 28, matched by type 0, variants 0, reused by text 0, missing 0 in standard "
            "locales, 26 in partial locales \\(pt: partial by design\\); new texts 0$", out,
            "a lossless re-key reports nothing missing in the standard locales");
        assertEq(rekeyed, readRekeyTree(tree), "re-keying the re-keyed tree writes nothing");

        # a translation missing in the standard locale is reported as missing there
        string untranslated = join_paths(work, "untranslated");
        writeRekeyTree(untranslated, fx, fx.old_messages, {"cs": cs - app_id, "pt": pt});
        assertEq(0, runI18nTool(root, sprintf("--rekey-source-tree --dry-run -o %s --owner %s",
                shellQuote(untranslated), RekeyOwnerModule), \out), "the dry run succeeds: " + out);
        assertRegex("(?m)^surveyed 1 domain\\(s\\), 1 re-keyed; 33 -> 27 message\\(s\\); 0 conflict\\(s\\); "
            "translations carried 27, matched by type 0, variants 0, reused by text 0, missing 1 in standard "
            "locales, 26 in partial locales \\(pt: partial by design\\); new texts 0 \\(dry run: nothing written\\)$",
            out, "a translation missing in a standard locale is reported as missing in the standard locales");

        # without partial locales, no partial locale is named
        string standard_only = join_paths(work, "standard-only");
        writeRekeyTree(standard_only, fx, fx.old_messages, {"cs": cs});
        assertEq(0, runI18nTool(root, sprintf("--rekey-source-tree --dry-run -o %s --owner %s",
                shellQuote(standard_only), RekeyOwnerModule), \out), "the dry run succeeds: " + out);
        assertRegex("(?m)^surveyed .*missing 0 in standard locales, 0 in partial locales; new texts 0 "
            "\\(dry run: nothing written\\)$", out, "a tree without partial locales names none");
    }

    #! A conflict makes re-keying write nothing in any domain
    rekeyConflictToolTest() {
        string root = sourceRoot();
        string work = make_tmp_dir("data-provider-i18n-rekey-conflict-");
        on_exit remove_tree(work);
        hash<auto> fx = rekeyFixture(root, work);

        # a second domain whose committed root gave one option's address city another text
        string tree = join_paths(work, "tree");
        writeRekeyTree(tree, fx, fx.old_messages, {"cs": fx.cs});
        string town_id = occurrenceMessageId(fx.city, "courier");
        hash<auto> conflicting = fx.old_messages;
        conflicting{town_id} = {"source": "Town", "message": "Town"};
        string other_domain = DataProviderPresentation::defaultCatalogDomain("QoreTestRekeyCopy");
        writeRekeyTree(tree, fx + {"domain": other_domain}, conflicting, {"cs": fx.cs});
        hash<string, string> before = readRekeyTree(tree);

        string out;
        foreach bool dry_run in ((True, False)) {
            assertEq(2, runI18nTool(root, sprintf("--rekey-source-tree --mechanical%s -o %s",
                    dry_run ? " --dry-run" : "", shellQuote(tree)), \out),
                "a conflict fails re-keying with status 2: " + out);
            assertRegex("(?m)^CONFLICT: .*" + other_domain + "/root\\.json: 33 message\\(s\\) before; "
                "1 conflict\\(s\\):$", out, "the conflict is reported for its domain");
            assertRegex("(?m)\\(app \"" + RekeyOwnerApp + "\", type \"action send: HashDataType:RekeyAddress#[0-9a-f]{64}\", "
                "field \"city\", display_name\\): \"City\" and \"Town\"$", out,
                "the conflict is reported once for its id, in clear text, with both texts");
            assertRegex("(?m)^REKEY: .*" + fx.domain + "/root\\.json: 33 -> 27 message\\(s\\)", out,
                "the domain without a conflict is still reported");
            assertRegex(dry_run ? "\\(dry run: nothing written\\)$" : "\\(conflicts: nothing written\\)$",
                trim(out), "the totals say that nothing was written");
            assertEq(before, readRekeyTree(tree), "a conflict in one domain writes nothing in any domain");
        }

        # an owner module whose extraction is refused for conflicting texts
        string refused = join_paths(work, "refused");
        string refused_domain = DataProviderPresentation::defaultCatalogDomain(RekeyConflictOwnerApp);
        string app_id = DataProviderPresentation::appMessageId(RekeyConflictOwnerApp, "display_name");
        writeRekeyTree(refused, fx + {"domain": refused_domain},
            {app_id: {"source": "Rekey Conflict Provider", "message": "Rekey Conflict Provider"}},
            {"cs": {app_id: {"source": "Rekey Conflict Provider", "message": "Poskytovatel"}}});
        before = readRekeyTree(refused);
        assertEq(2, runI18nTool(root, sprintf("--rekey-source-tree -o %s --owner %s", shellQuote(refused),
                RekeyConflictOwnerModule), \out), "a refused extraction fails re-keying with status 2: " + out);
        assertRegex("(?m)^CONFLICT: .*" + refused_domain + "/root\\.json: 1 message\\(s\\) before; "
            "1 conflict\\(s\\):$", out, "the refused extraction is reported for the owner's domain");
        assertRegex("type \"action send: HashDataType:RekeyAddress#[0-9a-f]{64}\", field \"city\", short_desc\\) has "
            "conflicting source strings \"The city of the sender\" and \"The city of the recipient\"", out,
            "the refused extraction names the type, the field, the member, and both texts");
        assertEq(before, readRekeyTree(refused), "a refused extraction writes nothing");
    }

    #! Re-keying refuses options it does not support and catalog layouts it cannot rewrite
    rekeyUsageToolTest() {
        string root = sourceRoot();
        string work = make_tmp_dir("data-provider-i18n-rekey-usage-");
        on_exit remove_tree(work);
        hash<auto> fx = rekeyFixture(root, work);
        string tree = join_paths(work, "tree");
        writeRekeyTree(tree, fx, fx.old_messages, {"cs": fx.cs});
        hash<string, string> before = readRekeyTree(tree);

        string out;
        foreach string option in (("--mechanical", "--dry-run")) {
            assertNeq(0, runI18nTool(root, sprintf("%s -o %s", option, shellQuote(tree)), \out),
                option + " alone is refused");
            assertRegex("--mechanical and --dry-run require --rekey-source-tree", out,
                option + " alone says what it requires");
        }
        foreach string option in (("--check", "--check-source-tree", "--update-source-tree", "-a QoreTestRekeyProvider")) {
            assertNeq(0, runI18nTool(root, sprintf("--rekey-source-tree %s -o %s", option, shellQuote(tree)), \out),
                "--rekey-source-tree with " + option + " is refused");
            assertRegex("--rekey-source-tree cannot be combined with a check mode, --update-source-tree or --app", out,
                "--rekey-source-tree with " + option + " says what it cannot be combined with");
        }
        foreach string option in (("--module " + RekeyOwnerModule, "--owner " + RekeyOwnerModule)) {
            assertNeq(0, runI18nTool(root, sprintf("--rekey-source-tree --mechanical %s -o %s", option,
                    shellQuote(tree)), \out), "--mechanical with " + option + " is refused");
            assertRegex("--mechanical loads no modules and cannot be combined with --module or --owner", out,
                "--mechanical with " + option + " says that it loads no modules");
        }
        assertEq(before, readRekeyTree(tree), "a refused request writes nothing");

        # a root catalog of fragments below <domain>/root/
        string fragments = join_paths(work, "fragments");
        string fragment_dir = join_paths(fragments, fx.domain, "root");
        mkdir_ex(fragment_dir, 0755, True);
        writeJson(join_paths(fragment_dir, "part.json"), fx.root_catalog);
        assertNeq(0, runI18nTool(root, sprintf("--rekey-source-tree --mechanical -o %s", shellQuote(fragments)),
            \out), "a root catalog of fragments is refused");
        assertRegex("is not in the <domain>/root\\.json layout that re-keying supports", out,
            "the refusal names the supported layout");

        # ids that are not those of a type reached through an option are left as they are
        string other_ids = join_paths(work, "other-ids");
        hash<auto> messages = fx.root_catalog.locales.root.messages + {
            "app." + identitySegment(RekeyOwnerApp) + ".type.not+base64.field." + identitySegment("city")
                + ".display_name": {"source": "City", "message": "City"},
            changeTypeIdentity(fx.city, string sub (string identity) { return "HashDataType:Other:option:x"; }): {
                "source": "City",
                "message": "City",
            },
        };
        hash<auto> cs = map {$1.key: $1.value}, fx.cs.pairIterator(), $1.key.split(".")[2] != "type";
        writeRekeyTree(other_ids, fx, messages, {"cs": cs});
        before = readRekeyTree(other_ids);
        assertEq(0, runI18nTool(root, sprintf("--rekey-source-tree --mechanical -o %s", shellQuote(other_ids)), \out),
            "re-keying a tree with other ids succeeds: " + out);
        assertRegex("(?m)^re-keyed 1 domain\\(s\\), 0 re-keyed; 29 -> 29 message\\(s\\); 0 conflict\\(s\\); ", out,
            "ids already per action, ids that do not decode, and identities without an action are not re-keyed");
        assertEq(before, readRekeyTree(other_ids), "a tree with nothing to re-key is not written");

        string empty = join_paths(work, "empty");
        mkdir(empty);
        assertNeq(0, runI18nTool(root, sprintf("--rekey-source-tree --mechanical -o %s", shellQuote(empty)), \out),
            "a tree without root catalogs is refused");
        assertRegex("no source-owned provider root catalogs found", out, "the refusal says what is missing");
    }

    #! Returns the catalogs of the re-key fixture: extracted, and as they were with the identities per option
    /** @return a hash with these keys:
        - \c domain: the catalog domain of the fixture app
        - \c root_catalog: the extracted root catalog
        - \c city, \c city_desc, \c street: the ids of the address type's texts
        - \c old_messages: the root messages with the address type's texts once for each option
        - \c cs, \c de: translations with the old ids
    */
    private hash<auto> rekeyFixture(string root, string work) {
        string extracted = join_paths(work, "extracted-catalog");
        mkdir(extracted);
        assertEq(0, runOwnerExtraction(root, extracted, RekeyOwnerModule), "the tool extracts the fixture catalog");
        string domain = DataProviderPresentation::defaultCatalogDomain(RekeyOwnerApp);
        hash<auto> root_catalog = parse_json(ReadOnlyFile::readTextFile(join_paths(extracted, domain,
            "root.json")));
        hash<auto> messages = root_catalog.locales.root.messages;
        string city = rekeyTypeMessageId(messages, "City");
        string city_desc = rekeyTypeMessageId(messages, "The city of the address");
        string street = rekeyTypeMessageId(messages, "Street");
        assertEq(27, messages.size(), "the fixture catalog has each text of the address type once");

        hash<auto> old_messages = {};
        foreach hash<auto> entry in (messages.pairIterator()) {
            if (entry.key.split(".")[2] != "type") {
                old_messages{entry.key} = entry.value;
                continue;
            }
            map old_messages{occurrenceMessageId(entry.key, $1)} = entry.value, RekeyOwnerOptions;
        }
        assertEq(33, old_messages.size(), "the old catalog has each text of the address type once for each option");

        hash<auto> cs = {};
        foreach hash<auto> entry in (old_messages.pairIterator()) {
            if (entry.key.split(".")[2] != "type") {
                cs{entry.key} = {"source": entry.value.source, "message": entry.value.source + " (cs)"};
            }
        }
        map cs{occurrenceMessageId(city, $1)} = {"source": "City", "message": "Město"}, RekeyOwnerOptions;
        cs{occurrenceMessageId(city_desc, "sender")} = {"source": "The city of the address", "message": "Město adresy"};
        cs{occurrenceMessageId(city_desc, "recipient")} = {"source": "The city of the address",
            "message": "Obec adresy"};
        cs{occurrenceMessageId(city_desc, "courier")} = {"source": "The city of the address",
            "message": "Obec adresy"};
        # two translations of one text given equally often: the first one in the file is kept
        cs{occurrenceMessageId(street, "recipient")} = {"source": "Street", "message": "Třída"};
        cs{occurrenceMessageId(street, "sender")} = {"source": "Street", "message": "Ulice"};
        # the translation of a text that has changed since is not carried
        cs{occurrenceMessageId(street, "courier")} = {"source": "Road", "message": "Silnice"};

        hash<auto> de = {
            DataProviderPresentation::appMessageId(RekeyOwnerApp, "display_name"): {
                "source": "Rekey Provider",
                "message": "Rekey-Anbieter",
            },
            occurrenceMessageId(city, "courier"): {"source": "City", "message": "Stadt"},
            # the same texts of the same fields and members of the type with another shape: the translation given
            # most often, the first one in the file for a tie, is kept
            occurrenceMessageId(otherShapeMessageId(street), "sender"): {"source": "Street", "message": "Straße"},
            occurrenceMessageId(otherShapeMessageId(city_desc), "sender"): {
                "source": "The city of the address",
                "message": "Stadt der Adresse",
            },
            occurrenceMessageId(otherShapeMessageId(city_desc), "recipient"): {
                "source": "The city of the address",
                "message": "Ort der Adresse",
            },
            # the same text of the same field and member elsewhere, once: it is reused for every message with it
            DataProviderPresentation::nestedFieldMessageId(RekeyOwnerApp, RekeyOwnerAction, "returnee", ("address",),
                "short_desc"): {"source": "Address", "message": "Adresse"},
        };
        return {
            "domain": domain,
            "root_catalog": root_catalog,
            "city": city,
            "city_desc": city_desc,
            "street": street,
            "old_messages": old_messages,
            "cs": cs,
            "de": de,
        };
    }

    #! Returns the one id of a text of a type below the options in a catalog
    private string rekeyTypeMessageId(hash<auto> messages, string source) {
        list<string> ids = select keys messages, messages{$1}.source == source && $1.split(".")[2] == "type";
        assertEq(1, ids.size(), sprintf("the catalog has one message for %y", source));
        return ids[0];
    }

    #! Returns the id that a text of the fixture's address type had for one option with the identities per option
    private static string occurrenceMessageId(string id, string option) {
        return changeTypeIdentity(id, string sub (string identity) {
            return identity + ":option:" + identitySegment(option) + ":field:" + identitySegment("address");
        });
    }

    #! Returns the id of a text of a type with another shape
    private static string otherShapeMessageId(string id) {
        return changeTypeIdentity(id, string sub (string identity) {
            return regex_subst(identity, "#[0-9a-f]{64}$", "#" + strmul("0", 64));
        });
    }

    #! Returns the id of a text of the fixture's address type under an earlier name of the type
    private static string renamedTypeMessageId(string id) {
        return changeTypeIdentity(id, string sub (string identity) {
            return regex_subst(identity, ":RekeyAddress#[0-9a-f]{64}$", ":rekeyAddress#" + strmul("1", 64));
        });
    }

    #! Returns the id of a text of the fixture's address type under an identity naming another implementing class
    private static string changedClassMessageId(string id) {
        return changeTypeIdentity(id, string sub (string identity) {
            return regex_subst(identity, "^(action:[A-Za-z0-9_-]+:)(?:[A-Za-z]+DataType:)?RekeyAddress#[0-9a-f]{64}$",
                "$1SchemaHashDataType:RekeyAddress#" + strmul("2", 64));
        });
    }

    #! Returns the id of a text of another type of the same action, of another name
    private static string unrelatedTypeMessageId(string id) {
        return changeTypeIdentity(id, string sub (string identity) {
            return regex_subst(identity, ":RekeyAddress#[0-9a-f]{64}$", ":RekeyParcel#" + strmul("3", 64));
        });
    }

    #! Returns the id of a text of a type in another action of the fixture's app
    private static string otherActionMessageId(string id) {
        return changeTypeIdentity(id, string sub (string identity) {
            return regex_subst(identity, "^action:[A-Za-z0-9_-]+:", "action:" + identitySegment("deliver") + ":");
        });
    }

    #! Returns a type message id with its type identity changed
    private static string changeTypeIdentity(string id, code<string(string)> change) {
        list<string> parts = id.split(".");
        parts[3] = identitySegment(change(parse_base64_url_string_to_string(parts[3])));
        return parts.join(".");
    }

    private static string identitySegment(string identity) {
        return convert_encoding(identity, "UTF-8").toBase64Url();
    }

    #! Writes a catalog domain with the given root messages and translations below a source tree
    private writeRekeyTree(string tree, hash<auto> fx, hash<auto> root_messages, hash<string, hash<auto>> locales) {
        string dir = join_paths(tree, fx.domain);
        mkdir_ex(dir, 0755, True);
        writeJson(join_paths(dir, "root.json"), {
            "schema_version": fx.root_catalog.schema_version,
            "locales": {"root": {"messages": root_messages}},
        });
        foreach hash<auto> entry in (locales.pairIterator()) {
            writeJson(join_paths(dir, entry.key + ".json"), {
                "schema_version": fx.root_catalog.schema_version,
                "locales": {entry.key: {"messages": entry.value}},
            });
        }
    }

    #! Returns the contents of the files below a tree, by path below the tree
    private static hash<string, string> readTreeFiles(string tree, string path = "") {
        hash<string, string> rv = {};
        Dir dir();
        if (!dir.chdir(join_paths(tree, path))) {
            throw "TEST-ERROR", sprintf("cannot read %y", join_paths(tree, path));
        }
        foreach string file in (dir.listFiles()) {
            string rel = path.val() ? join_paths(path, file) : file;
            rv{rel} = ReadOnlyFile::readTextFile(join_paths(tree, rel));
        }
        foreach string child in (dir.listDirs()) {
            rv += readTreeFiles(tree, path.val() ? join_paths(path, child) : child);
        }
        return rv;
    }

    #! Returns the contents of the catalog files of the domains below a source tree, by path below the tree
    private static hash<string, string> readRekeyTree(string tree) {
        hash<string, string> rv = {};
        Dir dir();
        if (!dir.chdir(tree)) {
            throw "TEST-ERROR", sprintf("cannot read %y", tree);
        }
        foreach string domain in (sort(dir.listDirs())) {
            foreach string file in (sort(glob(join_paths(tree, domain, "*.json")))) {
                rv{domain + DirSep + basename(file)} = ReadOnlyFile::readTextFile(file);
            }
        }
        return rv;
    }

    #! Runs the tool to extract the catalogs of one owner module into a directory
    /** @return the exit status of the tool (see runI18nTool())
    */
    private int runOwnerExtraction(string root, string output, string owner) {
        string out;
        return runI18nTool(root, sprintf("-o %s --owner %s", shellQuote(output), shellQuote(owner)), \out);
    }

    #! Runs the tool with the fixture modules of this test in the module path
    /** The tool is run by the built qore when there is one, as for the other cases that run the tool, and
        otherwise by the qore that runs this test, which loads the same source-tree modules.

        @param root the source tree
        @param args the arguments after \c -C, quoted for the shell
        @param output the standard output and standard error of the tool

        @return the exit status of the tool
    */
    private int runI18nTool(string root, string args, reference<string> output) {
        # the qore under test runs the tool; the binary modules come from its build tree when it has one
        *string build = QoreBuildTree::build_dir();
        bool built = exists build;
        list<string> module_path = (root + DirSep + "qlib", get_script_dir());
        if (built) {
            module_path += (build + DirSep + "modules/i18n", build + DirSep + "modules/json");
        }
        if (exists ENV.QORE_MODULE_DIR) {
            module_path += ENV.QORE_MODULE_DIR;
        }
        string mode_dir = make_tmp_dir("data-provider-i18n-mode-");
        on_exit remove_tree(mode_dir);
        string mode_path = mode_dir + DirSep + "exec-mode.txt";
        string env = sprintf("QORE_MODULE_DIR=%s QORE_TEST_EXEC_MODE_FILE=%s",
            shellQuote(module_path.join(PathSep)), shellQuote(mode_path));
        if (built) {
            env += " LD_LIBRARY_PATH=" + shellQuote(ENV.LD_LIBRARY_PATH ?? build);
        }
        int rc;
        output = backquote(sprintf("%s %s %s -l I18nExecModeProbe %s -C %s 2>&1", env,
            shellQuote(QoreBuildTree::qore_executable()), childInterpreterOpts(),
            shellQuote(root + DirSep + "bin/qore-data-provider-i18n"), args), \rc);
        assertChildExecMode(mode_path);
        return rc;
    }

    sourceCatalogSyncTest() {
        string root = sourceRoot();
        string qore_bin = qoreUnderTest();

        list<string> module_path = (
            buildDir() + DirSep + "modules/i18n",
            buildDir() + DirSep + "modules/json",
            root + DirSep + "qlib",
            get_script_dir(),
        );
        if (exists ENV.QORE_MODULE_DIR) {
            module_path += ENV.QORE_MODULE_DIR;
        }
        string local_env = sprintf("QORE_MODULE_DIR=%s LD_LIBRARY_PATH=%s",
            shellQuote(module_path.join(PathSep)),
            shellQuote(ENV.LD_LIBRARY_PATH ?? buildDir()));

        string mode_dir = make_tmp_dir("data-provider-i18n-sync-mode-");
        on_exit remove_tree(mode_dir);
        string mode_path = mode_dir + DirSep + "exec-mode.txt";
        assertEq(0, system(sprintf("%s QORE_TEST_EXEC_MODE_FILE=%s %s %s -l I18nExecModeProbe %s --help >/dev/null",
            local_env, shellQuote(mode_path), shellQuote(qore_bin), childInterpreterOpts(),
            shellQuote(root + DirSep + "bin/qore-data-provider-i18n"))),
            "qore-data-provider-i18n accepts default color handling");
        assertChildExecMode(mode_path);

        assertEq(0, runQuietI18nTool(root, qore_bin, (
            buildDir() + DirSep + "modules/i18n",
            buildDir() + DirSep + "modules/json",
            root + DirSep + "qlib",
        ), sprintf("-C --check -o %s -a Qore", shellQuote(root + DirSep + "qlib/DataProvider/i18n"))),
            "qore-data-provider-i18n --check accepts the source catalog");
    }

    catalogTreeTest() {
        string root = sourceRoot();
        assertEq(0, runCatalogTreeCheck(root, qoreUnderTest(),
                root + DirSep + "qlib"),
            "recursive catalog validation covers every Qore provider without an app or locale list");
    }

    sourceCatalogTreeTest() {
        string root = sourceRoot();
        string qore_bin = qoreUnderTest();
        # Early CI checks the entire source tree once. Exercise both strict flags in each interpreter
        # with a connection and a provider, changing only temporary copies of their catalogs.
        string tree = make_tmp_dir("presentation-source-");
        on_exit remove_tree(tree);
        string qlib = join_paths(tree, "qlib");
        mkdir(qlib);
        foreach string owner in (("A2aClient", "A2aClientDataProvider")) {
            string src = join_paths(root, "qlib", owner);
            string dst = join_paths(qlib, owner);
            mkdir(dst);
            copy_file(join_paths(src, owner + ".qm"), join_paths(dst, owner + ".qm"));
            mkdir(join_paths(dst, "i18n"));
            foreach string domain in (glob(join_paths(src, "i18n", "*", "root.json"))) {
                string target = join_paths(dst, "i18n", basename(dirname(domain)));
                mkdir(target);
                foreach string file in (glob(join_paths(dirname(domain), "*.json"))) {
                    copy_file(file, join_paths(target, basename(file)));
                }
            }
        }
        assertEq(0, runSourceCatalogTreeCheck(root, qore_bin, tree, (), True, True),
            "complete source catalogs pass both strict checks");

        string path = glob(join_paths(qlib, "A2aClientDataProvider", "i18n", "*", "de.json")).first();
        hash<auto> catalog = parse_json(ReadOnlyFile::readTextFile(path));
        unlink(path);
        assertEq(2, runSourceCatalogTreeCheck(root, qore_bin, tree, (), True, True),
            "a missing standard locale is rejected");

        string id = catalog.locales.de.messages.firstKey();
        remove catalog.locales.de.messages{id};
        writeJson(path, catalog);
        assertEq(2, runSourceCatalogTreeCheck(root, qore_bin, tree, (), True, True),
            "a present locale missing one message is rejected");
    }

    sourceCatalogTranslationCheckTest() {
        string root = sourceRoot();
        string qore_bin = qoreUnderTest();

        hash<auto> qore_app = DataProviderActionCatalog::getAppEx("Qore");
        hash<string, hash<auto>> catalogs =
            DataProviderPresentation::buildSourceCatalogs(qore_app,
                DataProviderActionCatalog::getActions("Qore", False));
        string domain = DataProviderPresentation::appCatalogDomain(qore_app);
        string output = make_tmp_dir("data-provider-i18n-check-");
        on_exit remove_tree(output);
        mkdir(output + DirSep + domain);
        writeJson(output + DirSep + domain + DirSep + "root.json",
            catalogs{domain});
        hash<auto> stale_root = catalogs{domain};
        stale_root.locales.root.messages{
            DataProviderPresentation::appMessageId("Qore",
                "display_name")}.source = "outdated";
        writeJson(output + DirSep + domain + DirSep + "root.json",
            stale_root);
        assertEq(0, runSourceCatalogTreeUpdate(root, qore_bin, output,
                ("DataProvider",)),
            "source-tree update deterministically repairs every owned root catalog");
        assertEq(catalogs{domain}, parse_json(ReadOnlyFile::readTextFile(
                output + DirSep + domain + DirSep + "root.json")),
            "source-tree update writes the complete generated catalog");

        stale_root.locales.root.messages{
            DataProviderPresentation::appMessageId("Qore",
                "display_name")}.source = "still-outdated";
        writeJson(output + DirSep + domain + DirSep + "root.json",
            stale_root);
        string duplicate_dir = output + DirSep + "duplicate";
        mkdir(duplicate_dir);
        mkdir(duplicate_dir + DirSep + domain);
        writeJson(duplicate_dir + DirSep + domain + DirSep + "root.json",
            catalogs{domain});
        assertEq(1, runSourceCatalogTreeUpdate(root, qore_bin, output,
                ("DataProvider",)),
            "source-tree update rejects a duplicate before writing any root");
        assertEq("still-outdated", parse_json(ReadOnlyFile::readTextFile(
                output + DirSep + domain + DirSep + "root.json"))
                .locales.root.messages{
                    DataProviderPresentation::appMessageId("Qore",
                        "display_name")}.source,
            "a failed source-tree preflight leaves every existing root untouched");
        remove_tree(duplicate_dir);
        assertEq(0, runSourceCatalogTreeUpdate(root, qore_bin, output,
                ("DataProvider",)),
            "source-tree update succeeds after the duplicate is removed");
        assertEq(1, runSourceCatalogTreeCheck(root, qore_bin, output, ()),
            "a noncanonical source tree requires an explicit technical owner module");
        assertEq(0, runSourceCatalogTreeCheck(root, qore_bin, output,
                ("DataProvider",)),
            "an explicit technical owner validates a noncanonical source tree without app or locale lists");
        assertEq(0, runOwnerCatalogCheck(root, qore_bin, output,
                "DataProvider", ("WebSocketClient",)),
            "owner-scoped verification ignores ambient modules");

        string uncataloged_owner = "PresentationUncatalogedOwner";
        string uncataloged_owner_dir = output + DirSep
            + uncataloged_owner;
        mkdir(uncataloged_owner_dir);
        copy_file(get_script_dir() + DirSep + uncataloged_owner + ".qm",
            uncataloged_owner_dir + DirSep + uncataloged_owner + ".qm");
        assertEq(2, runSourceCatalogTreeCheck(root, qore_bin, output,
                ("DataProvider",)),
            "source-tree verification discovers an owner before its first catalog exists");
        remove_tree(uncataloged_owner_dir);

        string unlocalized_owner = "PresentationUnlocalizedOwner";
        string unlocalized_owner_dir = output + DirSep
            + unlocalized_owner;
        mkdir(unlocalized_owner_dir);
        copy_file(get_script_dir() + DirSep + unlocalized_owner + ".qm",
            unlocalized_owner_dir + DirSep + unlocalized_owner + ".qm");
        assertEq(1, runSourceCatalogTreeCheck(root, qore_bin, output,
                ("DataProvider",)),
            "source-tree verification rejects provider prose without a producer locale");
        remove_tree(unlocalized_owner_dir);

        string orphan_domain =
            DataProviderPresentation::defaultCatalogDomain("RemovedApp");
        mkdir(output + DirSep + orphan_domain);
        writeJson(output + DirSep + orphan_domain + DirSep + "root.json",
            catalogs{domain});
        assertEq(0, runCatalogCheck(root, qore_bin, output),
            "an app-scoped check does not classify unrelated catalogs as orphans");
        assertEq(2, runOwnerCatalogCheck(root, qore_bin, output,
                "DataProvider", ()),
            "a complete owner-scoped check rejects orphaned catalog domains");
        remove_tree(output + DirSep + orphan_domain);

        string id = DataProviderPresentation::appMessageId("Qore",
            "display_name");
        string source = catalogs{domain}.locales.root.messages{id}.source;
        writeJson(output + DirSep + domain + DirSep + "cs.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"cs": {"messages": {
                id: {"source": "outdated", "message": "Qore"},
            }}},
        });
        assertEq(2, runCatalogCheck(root, qore_bin, output),
            "a stale producer source fails catalog verification");
        assertEq(2, runCatalogTreeCheck(root, qore_bin, output),
            "catalog-tree verification detects stale producer source");
        assertEq(2, runSourceCatalogTreeCheck(root, qore_bin, output,
                ("DataProvider",)),
            "source-tree verification detects stale producer source");

        writeJson(output + DirSep + domain + DirSep + "cs.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"cs": {"messages": {
                id: {"source": source, "message": source},
            }}},
        });
        assertEq(0, runCatalogCheck(root, qore_bin, output),
            "an identical translated brand or cognate remains valid");
        assertEq(0, runCatalogTreeCheck(root, qore_bin, output),
            "catalog-tree verification accepts identical brands and cognates");
        assertEq(0, runSourceCatalogTreeCheck(root, qore_bin, output,
                ("DataProvider",)),
            "source-tree verification accepts identical brands and cognates");

        # a translation with a documentation command fails every check
        writeJson(output + DirSep + domain + DirSep + "cs.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"cs": {"messages": {
                id: {"source": source, "message": source + " (@ref Qore::Program \"Program\")"},
            }}},
        });
        assertEq(({"locale": "cs", "message_id": id, "reason": "translation message contains the documentation "
                "command \"@ref\", which a user interface shows verbatim"},),
            map $1 - "path", DataProviderPresentation::inspectTranslationCatalogs(domain,
                catalogs{domain}.locales.root.messages, {"search_path": (output,)}).issues,
            "translation inspection reports a documentation command in a translated message");
        assertEq(2, runCatalogCheck(root, qore_bin, output),
            "catalog verification rejects a documentation command in a translation");
        assertEq(2, runCatalogTreeCheck(root, qore_bin, output),
            "catalog-tree verification rejects a documentation command in a translation");
        assertEq(2, runSourceCatalogTreeCheck(root, qore_bin, output,
                ("DataProvider",)),
            "source-tree verification rejects a documentation command in a translation");
        writeJson(output + DirSep + domain + DirSep + "cs.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"cs": {"messages": {
                id: {"source": source, "message": source},
            }}},
        });
        # catalog-tree verification loads no module and checks the source texts of the root catalogs; the message
        # changed has no translation
        string untranslated_id = (select keys catalogs{domain}.locales.root.messages, $1 != id)[0];
        hash<auto> markup_root = catalogs{domain};
        markup_root.locales.root.messages{untranslated_id}.source += " (@see Qore::Program)";
        writeJson(output + DirSep + domain + DirSep + "root.json", markup_root);
        assertEq(2, runCatalogTreeCheck(root, qore_bin, output),
            "catalog-tree verification rejects a documentation command in a root catalog");
        writeJson(output + DirSep + domain + DirSep + "root.json", catalogs{domain});
        assertEq(0, runCatalogTreeCheck(root, qore_bin, output),
            "catalog-tree verification accepts the root catalog without the command");
        hash<auto> inspection =
            DataProviderPresentation::inspectTranslationCatalogs(domain,
                catalogs{domain}.locales.root.messages,
                {"search_path": (output,)});
        assertEq((id,),
            inspection.translation_message_ids_by_locale.cs,
            "translation inspection reports exact source-bound identities by locale");
        assertEq(2, runCatalogTreeCheck(root, qore_bin, output, False,
                True),
            "complete-locale verification rejects missing message identities");
        assertEq(2, runSourceCatalogTreeCheck(root, qore_bin, output,
                ("DataProvider",), False, True),
            "source-tree complete-locale verification rejects missing identities");

        hash<string, hash<auto>> complete_messages;
        foreach hash<auto> entry in (
                catalogs{domain}.locales.root.messages.pairIterator()) {
            complete_messages{entry.key} = {
                "source": entry.value.source,
                "message": entry.value.source,
            };
        }
        writeJson(output + DirSep + domain + DirSep + "cs.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"cs": {"messages": complete_messages}},
        });
        assertEq(0, runCatalogTreeCheck(root, qore_bin, output, False,
                True),
            "complete-locale verification accepts source-identical brands and cognates");
        assertEq(0, runSourceCatalogTreeCheck(root, qore_bin, output,
                ("DataProvider",), False, True),
            "source-tree completeness accepts source-identical translations");
        assertEq(2, runCatalogTreeCheck(root, qore_bin, output, True),
            "catalog-tree verification detects missing standard locale files");

        string fragment_output = make_tmp_dir(
            "data-provider-i18n-fragment-check-");
        on_exit remove_tree(fragment_output);
        string fragment_domain = fragment_output + DirSep + domain;
        mkdir(fragment_domain);
        mkdir(fragment_domain + DirSep + "root");
        writeJson(fragment_domain + DirSep + "root" + DirSep
                + "OwnerOne.json", catalogs{domain});
        writeJson(fragment_domain + DirSep + "root" + DirSep
                + "OwnerTwo.json", catalogs{domain});
        mkdir(fragment_domain + DirSep + "cs");
        string fragment_translation = fragment_domain + DirSep + "cs"
            + DirSep + "OwnerOne.json";
        writeJson(fragment_translation, {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"cs": {"messages": {
                id: {"source": source, "message": source},
            }}},
        });
        assertEq(0, runCatalogTreeCheck(root, qore_bin, fragment_output),
            "catalog-tree verification composes owner-qualified root and translation fragments");
        writeJson(fragment_translation, {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"cs": {"messages": {
                id: {"source": "outdated", "message": source},
            }}},
        });
        assertEq(2, runCatalogTreeCheck(root, qore_bin, fragment_output),
            "catalog-tree verification rejects stale owner-qualified translations");
        writeJson(fragment_translation, {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"cs": {"messages": {
                id: {"source": source, "message": source},
            }}},
        });
        hash<auto> conflicting_root = catalogs{domain};
        conflicting_root.locales.root.messages{id}.source = "conflicting";
        writeJson(fragment_domain + DirSep + "root" + DirSep
                + "OwnerTwo.json", conflicting_root);
        assertEq(2, runCatalogTreeCheck(root, qore_bin, fragment_output),
            "catalog-tree verification rejects conflicting root owner fragments");

        string split_output = make_tmp_dir(
            "data-provider-i18n-split-domain-check-");
        on_exit remove_tree(split_output);
        list<string> split_ids = sort(keys
            catalogs{domain}.locales.root.messages);
        hash<auto> first_root = {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"root": {"messages": {
                split_ids[0]: catalogs{domain}.locales.root.messages
                    {split_ids[0]},
            }}},
        };
        hash<auto> second_root = {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"root": {"messages": {
                split_ids[1]: catalogs{domain}.locales.root.messages
                    {split_ids[1]},
            }}},
        };
        string first_search_root = split_output + DirSep
            + "OwnerOne/i18n";
        string second_search_root = split_output + DirSep
            + "OwnerTwo/i18n";
        mkdir_ex(first_search_root + DirSep + domain, 0755, True);
        mkdir_ex(second_search_root + DirSep + domain, 0755, True);
        writeJson(first_search_root + DirSep + domain + DirSep
                + "root.json", first_root);
        writeJson(second_search_root + DirSep + domain + DirSep
                + "root.json", second_root);
        writeJson(first_search_root + DirSep + domain + DirSep + "cs.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"cs": {"messages": {
                split_ids[0]: {
                    "source": first_root.locales.root.messages
                        {split_ids[0]}.source,
                    "message": first_root.locales.root.messages
                        {split_ids[0]}.source,
                },
            }}},
        });
        writeJson(second_search_root + DirSep + domain + DirSep + "cs.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"cs": {"messages": {
                split_ids[1]: {
                    "source": second_root.locales.root.messages
                        {split_ids[1]}.source,
                    "message": second_root.locales.root.messages
                        {split_ids[1]}.source,
                },
            }}},
        });
        assertEq(0, runCatalogTreeCheck(root, qore_bin, split_output,
                False, True),
            "complete-locale verification merges disjoint translations from "
                "every source owner of one domain");

        writeJson(output + DirSep + domain + DirSep + "cs.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"cs": {"messages": {
                "removed.message": {
                    "source": "Removed", "message": "Odstraněno",
                },
            }}},
        });
        assertEq(2, runCatalogCheck(root, qore_bin, output),
            "a translation for a removed message id fails verification");
        assertEq(2, runSourceCatalogTreeCheck(root, qore_bin, output,
                ("DataProvider",)),
            "source-tree verification rejects removed message ids");
    }

    #! Returns the build tree of the qore under test; skips the test case if the qore does not run from one
    private string buildDir() {
        *string dir = QoreBuildTree::build_dir();
        if (!dir) {
            testSkip(QoreBuildTree::no_build_dir_message());
        }
        return dir;
    }

    #! Returns the qore under test, which runs the tool with the binary modules of its build tree
    private string qoreUnderTest() {
        buildDir();
        return QoreBuildTree::qore_executable();
    }

    #! Returns the shell-quoted interpreter options forwarded to child qore-data-provider-i18n runs
    private string childInterpreterOpts() {
        return TestInterpreter::quoted_child_interpreter_options(get_script_path(), ("-b",));
    }

    #! Verifies that a child qore-data-provider-i18n process ran in the forwarded execution mode
    private assertChildExecMode(string mode_path) {
        assertTrue(is_file(mode_path), "qore-data-provider-i18n child must report its active exec mode");
        string expected_mode = string(TestInterpreter::expected_exec_mode(get_script_path()));
        string actual_mode = trim(ReadOnlyFile::readTextFile(mode_path));
        assertEq(expected_mode, actual_mode,
            sprintf("qore-data-provider-i18n child exec mode must match requested mode (expected=%s actual=%y)",
                expected_mode, actual_mode));
    }

    #! runs a command; its output, which is not checked, is shown only with verbosity 3
    private int runQuiet(string command) {
        return system(m_options.verbose > 2 ? command : command + " >/dev/null 2>&1");
    }

    #! runs bin/qore-data-provider-i18n quietly with forwarded interpreter options and asserts its active ExecMode
    private int runQuietI18nTool(string root, string qore_bin, list<string> module_path, string tool_args) {
        list<string> path = module_path;
        if (!inlist(get_script_dir(), path)) {
            path += get_script_dir();
        }
        if (exists ENV.QORE_MODULE_DIR) {
            path += ENV.QORE_MODULE_DIR;
        }
        string mode_dir = make_tmp_dir("data-provider-i18n-mode-");
        on_exit remove_tree(mode_dir);
        string mode_path = mode_dir + DirSep + "exec-mode.txt";
        int rc = runQuiet(sprintf(
            "QORE_MODULE_DIR=%s LD_LIBRARY_PATH=%s QORE_TEST_EXEC_MODE_FILE=%s %s %s -l I18nExecModeProbe %s %s",
            shellQuote(path.join(PathSep)),
            shellQuote(ENV.LD_LIBRARY_PATH ?? buildDir()),
            shellQuote(mode_path),
            shellQuote(qore_bin),
            childInterpreterOpts(),
            shellQuote(root + DirSep + "bin/qore-data-provider-i18n"),
            tool_args));
        assertChildExecMode(mode_path);
        return rc;
    }

    private int runCatalogCheck(string root, string qore_bin,
            string output) {
        return runQuietI18nTool(root, qore_bin, (
            buildDir() + DirSep + "modules/i18n",
            buildDir() + DirSep + "modules/json",
            root + DirSep + "qlib",
        ), sprintf("-C --check -o %s -a Qore", shellQuote(output)));
    }

    private int runCatalogTreeCheck(string root, string qore_bin,
            string output, bool require_standard_locales = False,
            bool require_complete_locales = False) {
        return runQuietI18nTool(root, qore_bin, (
            buildDir() + DirSep + "modules/i18n",
            buildDir() + DirSep + "modules/json",
            root + DirSep + "qlib",
        ), sprintf("-C --check-tree -o %s %s %s", shellQuote(output),
            require_standard_locales ? "--require-standard-locales" : "",
            require_complete_locales ? "--require-complete-locales" : ""));
    }

    private int runOwnerCatalogCheck(string root, string qore_bin,
            string output, string owner, list<string> modules) {
        list<string> module_args = map "--module " + shellQuote($1), modules;
        return runQuietI18nTool(root, qore_bin, (
            buildDir() + DirSep + "modules/i18n",
            buildDir() + DirSep + "modules/json",
            root + DirSep + "qlib",
        ), sprintf("-C --check -o %s --owner %s %s", shellQuote(output),
            shellQuote(owner), module_args.join(" ")));
    }

    private int runSourceCatalogTreeCheck(string root, string qore_bin,
            string output, list<string> modules,
            bool require_standard_locales = False,
            bool require_complete_locales = False) {
        list<string> owner_args = map "--owner " + shellQuote($1), modules;
        return runQuietI18nTool(root, qore_bin, (
            root + DirSep + "qlib",
            output,
            buildDir() + DirSep + "modules/i18n",
            buildDir() + DirSep + "modules/json",
        ), sprintf("-C --check-source-tree -o %s %s %s %s", shellQuote(output),
            owner_args.join(" "),
            require_standard_locales ? "--require-standard-locales" : "",
            require_complete_locales ? "--require-complete-locales" : ""));
    }

    private int runSourceCatalogTreeUpdate(string root, string qore_bin,
            string output, list<string> modules) {
        list<string> owner_args = map "--owner " + shellQuote($1), modules;
        return runQuietI18nTool(root, qore_bin, (
            root + DirSep + "qlib",
            output,
            buildDir() + DirSep + "modules/i18n",
            buildDir() + DirSep + "modules/json",
        ), sprintf("-C --update-source-tree -o %s %s", shellQuote(output),
            owner_args.join(" ")));
    }

    checkedInLocaleCatalogTest() {
        string catalog_root = sourceRoot() + DirSep
            + "qlib/DataProvider/i18n";
        hash<auto> qore_app = DataProviderActionCatalog::getAppEx("Qore");
        hash<auto> histogram;
        foreach hash<auto> candidate in (
                DataProviderActionCatalog::getActions("Qore", False)) {
            if (candidate.action == "histogram") {
                histogram = candidate;
                break;
            }
        }
        assertTrue(histogram.toBool(),
            "the built-in histogram action is registered");

        DataProviderPresentationCatalog catalog(
            DataProviderPresentation::defaultCatalogDomain("Qore"), "ja", {
                "search_path": (catalog_root,),
            });
        hash<auto> action = catalog.projectAction(qore_app, histogram);
        assertEq("値の範囲を集計", action.display_name,
            "the provider action uses its source-owned Japanese catalog");
        assertEq("histogram", action.action,
            "localized action presentation preserves technical identity");
        assertFalse(exists action.presentation_incomplete,
            "the checked-in Japanese action presentation is complete");

        foreach hash<auto> option_entry in (
                histogram.options.pairIterator()) {
            hash<auto> projected_option = catalog.projectOption(qore_app,
                histogram, option_entry.key, option_entry.value);
            assertFalse(exists projected_option.presentation_incomplete,
                sprintf("the checked-in Japanese %s option presentation is complete",
                    option_entry.key));
        }

        hash<auto> option = catalog.projectOption(qore_app, histogram,
            "bin_method", histogram.options.bin_method);
        assertEq("ビン分割方法", option.display_name,
            "the provider option uses its source-owned Japanese catalog");
        hash<auto> allowed_value = catalog.projectAllowedValue(qore_app,
            histogram, "bin_method",
            histogram.options.bin_method.allowed_values[0]);
        assertEq(histogram.options.bin_method.allowed_values[0].value,
            allowed_value.value,
            "localized allowed-value presentation preserves its exact value");
        assertTrue(inlist(allowed_value.display_name,
                ("均等（等幅ビン）", "分位（等頻度ビン）")),
            "the allowed value uses its source-owned Japanese catalog");

        DataProviderPresentationCatalog portuguese_catalog(
            DataProviderPresentation::defaultCatalogDomain("Qore"),
            "pt-BR", {"search_path": (catalog_root,)});
        hash<auto> portuguese_action = portuguese_catalog.projectAction(
            qore_app, histogram);
        assertEq("Contar intervalos de valores",
            portuguese_action.display_name,
            "a regional request uses a provider-owned base-locale catalog");
        assertEq("pt-BR", portuguese_action.presentation_language,
            "the provider projection preserves the requested locale");
        assertTrue(portuguese_action.presentation_incomplete,
            "a deliberately partial provider locale reports incompleteness");
    }

    missingTranslationTest() {
        string root = writeCatalog();
        on_exit remove_tree(root);
        DataProviderPresentationCatalog catalog(Domain, "sk",
            {"search_path": (root,)});
        hash<auto> projected = catalog.projectAction(app(), action());
        assertEq(Action, projected.display_name,
            "missing display text falls back to exact technical identity");
        assertEq("", projected.short_desc,
            "source prose is withheld from a different requested language");
        assertEq("", projected.desc,
            "a cognate language does not authorize source-prose reuse");
        assertTrue(projected.presentation_incomplete);
        assertEq("sk", projected.presentation_language);
        assertEq("Odeslat zprávu",
            projected.producer_presentation.display_name,
            "opaque producer presentation remains available separately");

        hash<auto> complex = catalog.projectAllowedValue(app(), action(),
            Option, {
                "value": {"opaque": True},
                "display_name": "Složitá hodnota",
                "short_desc": "Popis složité hodnoty",
                "desc": "Dlouhý popis složité hodnoty.",
            });
        assertEq({"opaque": True}, complex.value,
            "complex allowed-value identity is unchanged");
        assertEq("", complex.display_name,
            "complex values without stable catalog ids do not leak source prose");
        assertTrue(complex.presentation_incomplete,
            "untranslatable complex values are marked incomplete");
    }

    multilingualEmbeddingTest() {
        string root = make_tmp_dir("data-provider-presentation-embedding-");
        on_exit remove_tree(root);
        mkdir(root + DirSep + Domain);
        hash<string, hash<auto>> source_catalogs =
            DataProviderPresentation::buildSourceCatalogs(app(), (action(),));
        writeJson(root + DirSep + Domain + DirSep + "root.json",
            source_catalogs{Domain});
        mkdir(root + DirSep + Domain + DirSep + "ja");
        writeJson(root + DirSep + Domain + DirSep + "ja"
                + DirSep + "PresentationTest.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ja": {"messages": messages()}},
        });
        writeJson(root + DirSep + Domain + ".ar-EG.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"ar-EG": {"messages": arabicMessages()}},
        });

        hash<auto> opts = {"search_path": (root,)};
        assertEq(("root", "ar-EG", "ja"),
            DataProviderPresentation::discoverCatalogLocales(Domain, opts),
            "locale discovery uses both native layouts without a locale list");

        DataProviderPresentationEmbeddingCatalog embedding(app(), opts);
        hash<auto> info = embedding.projectAction(action());
        assertEq("mul", info.embedding_language,
            "distinct source-owned translations mark the document multilingual");
        foreach string expected in ((App, Action, "Poštovní služba",
                "Odeslat zprávu", "メールサービス", "メッセージを送信",
                "خدمة البريد", "إرسال رسالة")) {
            assertTrue(info.embedding_text.find(expected) >= 0,
                sprintf("the embedding document contains %y", expected));
        }

        list<hash<auto>> documents =
            embedding.projectActionDocuments(action());
        assertEq(("cs-CZ", "ar-EG", "ja"),
            map $1.embedding_language, documents,
            "locale embedding documents keep producer-first deterministic order");
        hash<string, hash<auto>> documents_by_language;
        foreach hash<auto> document in (documents) {
            documents_by_language{document.embedding_language} = document;
            assertTrue(document.embedding_text.find(App) >= 0
                    && document.embedding_text.find(Action) >= 0,
                "every locale document retains exact provider identities");
        }
        assertTrue(documents_by_language{"cs-CZ"}.embedding_text.find(
                "Poštovní služba") >= 0
                && documents_by_language{"cs-CZ"}.embedding_text.find(
                    "メールサービス") < 0,
            "the producer document does not absorb translated presentation");
        assertTrue(documents_by_language.ja.embedding_text.find(
                "メールサービス") >= 0
                && documents_by_language.ja.embedding_text.find(
                    "خدمة البريد") < 0,
            "the Japanese document contains only Japanese presentation");
        assertTrue(documents_by_language{"ar-EG"}.embedding_text.find(
                "خدمة البريد") >= 0
                && documents_by_language{"ar-EG"}.embedding_text.find(
                    "Poštovní služba") < 0,
            "the Arabic document contains only Arabic presentation");

        hash<auto> bounded = embedding.projectAction(action(), 0);
        assertEq(-1, bounded.embedding_text.find(
                "Odešle zprávu přes vybraný účet."),
            "zero description characters omits producer long descriptions");
        assertTrue(bounded.embedding_text.find("Odešle jednu zprávu") >= 0,
            "bounding long descriptions preserves short descriptions");

        string root_only = make_tmp_dir(
            "data-provider-presentation-embedding-root-");
        on_exit remove_tree(root_only);
        mkdir(root_only + DirSep + Domain);
        writeJson(root_only + DirSep + Domain + DirSep + "root.json",
            source_catalogs{Domain});
        writeJson(root_only + DirSep + Domain + DirSep + "sk.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"sk": {"messages": {}}},
        });
        DataProviderPresentationEmbeddingCatalog source_embedding(app(), {
            "search_path": (root_only,),
        });
        hash<auto> source_info = source_embedding.projectAction(action());
        assertEq("cs-CZ", source_info.embedding_language,
            "a catalog without usable translations declares its producer "
                "language");
        assertEq(-1, source_info.embedding_text.find("メールサービス"),
            "a source-only catalog does not invent translated text");
        assertEq(("cs-CZ",), map $1.embedding_language,
            source_embedding.projectActionDocuments(action()),
            "an empty locale catalog does not create a redundant vector");

        writeJson(root_only + DirSep + Domain + DirSep + "sk.json", {
            "schema_version": I18n::get_catalog_schema_version(),
            "locales": {"sk": {"messages": {
                DataProviderPresentation::actionMessageId(App, Action,
                    "short_desc"): {
                    "source": "Odešle jednu zprávu",
                    "message": "Odešle jednu zprávu",
                },
            }}},
        });
        DataProviderPresentationEmbeddingCatalog cognate_embedding(app(), {
            "search_path": (root_only,),
        });
        list<hash<auto>> cognate_documents =
            cognate_embedding.projectActionDocuments(action());
        assertEq(("cs-CZ", "sk"), map $1.embedding_language,
            cognate_documents,
            "an explicitly translated cognate keeps its own locale vector");
        assertTrue(cognate_documents[1].embedding_text.find(
                "Odešle jednu zprávu") >= 0,
            "identical cognate text is retained without lexical rejection");

        assertThrows("DATA-PROVIDER-PRESENTATION-EMBEDDING-ERROR", sub () {
            embedding.projectAction(action(), -1);
        }, NOTHING, "negative description bounds are rejected");
        assertThrows("DATA-PROVIDER-PRESENTATION-EMBEDDING-ERROR", sub () {
            embedding.projectAction(action() + {"app": "別のアプリ"});
        }, NOTHING, "cross-app action records are rejected");
    }

    private string shellQuote(string value) {
        return "'" + replace(value, "'", "'\"'\"'") + "'";
    }
}
